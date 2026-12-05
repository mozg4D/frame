// Frame Optics plugin: GPU nonsequential spectral ray tracer, conservative
// 5-channel power ledger, custom Target masks, and 3D Tricubic B-Spline SDF
// freeform optics synthesis from empty space.

export const MASK_RECORD_KEY = '0b71c500000000000000000000000001';
export const ROLES = Object.freeze(['source', 'target', 'screen']);
export const fail = (code, message) => Object.assign(new Error(message), {code});
export const roleOf = n => ROLES.find(r => n?.type === 'optics_' + r) || null;
export const isOptics = n => n?.type === 'optics' || !!roleOf(n);

const clamp = (v, lo, hi) => (v < lo ? lo : v > hi ? hi : v);
const fmtNum = (v, d = 2) => {
  if (!Number.isFinite(v)) return '—';
  const a = Math.abs(v);
  if (a === 0) return '0';
  if (a >= 1000) return v.toFixed(0);
  if (a >= 100) return v.toFixed(1);
  if (a >= 1) return v.toFixed(d);
  if (a >= 0.01) return v.toFixed(3);
  return v.toExponential(2);
};

// ---------- Optical Material Catalogue & Spectral Dispersion ----------
// Refractive index formulas in micrometres (valid across visible/near-UV/near-IR).
// kind: 0 = dielectric, 1 = mirror, 2 = blocker/absorber
// coating: 0 = None (Fresnel), 1 = AR MgF2 (550nm), 2 = AR Broadband (<=0.5%), 3 = Beamsplitter 50/50

export const MATERIAL_PRESETS = Object.freeze({
  'PMMA':               {kind: 0, model: 'cauchy', A: 1.4778, B: 0.00482, alpha: 0.2,  refl: 0,    rough: 0,    color: [0.66, 0.90, 0.98]},
  'Polycarbonate':      {kind: 0, model: 'cauchy', A: 1.5562, B: 0.01015, alpha: 0.5,  refl: 0,    rough: 0,    color: [0.60, 0.85, 0.96]},
  'Glass N-BK7':        {kind: 0, model: 'sellmeier', B1: 1.03961212, C1: 0.00600069867, B2: 0.231792344, C2: 0.0200179144, B3: 1.01046945, C3: 103.560653, alpha: 0.1, refl: 0, rough: 0, color: [0.72, 0.93, 0.99]},
  'Fused Silica':       {kind: 0, model: 'sellmeier', B1: 0.6961663,  C1: 0.004679148,   B2: 0.4079426,   C2: 0.013512063,  B3: 0.8974794,  C3: 97.934003,  alpha: 0.02, refl: 0, rough: 0, color: [0.78, 0.95, 1.00]},
  'Glass N-SF11':       {kind: 0, model: 'sellmeier', B1: 1.73759695, C1: 0.013188707,   B2: 0.313747346, C2: 0.0623068142, B3: 1.89878101, C3: 155.23629,  alpha: 0.3, refl: 0, rough: 0, color: [0.58, 0.80, 0.95]},
  'Sapphire':           {kind: 0, model: 'cauchy', A: 1.7545, B: 0.00466, alpha: 0.05, refl: 0,    rough: 0,    color: [0.62, 0.84, 0.99]},
  'Water':              {kind: 0, model: 'cauchy', A: 1.3240, B: 0.00310, alpha: 0.05, refl: 0,    rough: 0,    color: [0.46, 0.82, 0.96]},
  'Mirror (Al)':        {kind: 1, model: 'mirror', refl: 0.91, alpha: 0,  rough: 0,    color: [0.85, 0.89, 0.94]},
  'Mirror (Ag)':        {kind: 1, model: 'mirror', refl: 0.97, alpha: 0,  rough: 0,    color: [0.92, 0.94, 0.96]},
  'Mirror (Ideal)':     {kind: 1, model: 'mirror', refl: 1.00, alpha: 0,  rough: 0,    color: [0.95, 0.97, 1.00]},
  'Blocker (Ideal)':    {kind: 2, model: 'blocker', refl: 0.00, alpha: 0, rough: 1.0,  color: [0.14, 0.15, 0.18]},
  'Blocker (Anodized)': {kind: 2, model: 'blocker', refl: 0.04, alpha: 0, rough: 0.85, color: [0.22, 0.24, 0.28]},
  'Custom Dielectric':  {kind: 0, model: 'custom',  refl: 0,    alpha: 0, rough: 0,    color: [0.65, 0.88, 0.96]},
  'Custom Mirror':      {kind: 1, model: 'custom',  refl: 0.95, alpha: 0, rough: 0,    color: [0.88, 0.90, 0.94]}
});

export const COATING_IDS = Object.freeze({
  'None': 0,
  'AR MgF2': 1,
  'AR Broadband': 2,
  'Beamsplitter 50/50': 3
});

// Evaluate Cauchy (A, B) coefficients from preset or custom (nd, Vd) so GPU shader
// computes accurate dispersion n(lambda_nm) = A + B / lambda_um^2 for any wavelength.
export function resolveMaterialSpec(params) {
  const name = params?.Material || 'PMMA';
  const base = MATERIAL_PRESETS[name] || MATERIAL_PRESETS['PMMA'];
  const roughPct = Number.isFinite(params?.Roughness) ? clamp(params.Roughness, 0, 100) : base.rough * 100;
  const roughness = base.kind === 2 && name === 'Blocker (Anodized)' ? Math.max(0.5, roughPct / 100) : roughPct / 100;
  const coating = base.kind === 0 ? (COATING_IDS[params?.Coating] ?? 0) : 0;
  if (base.kind === 1) {
    const refl = name === 'Custom Mirror' && Number.isFinite(params?.Reflectance)
      ? clamp(params.Reflectance / 100, 0, 1) : base.refl;
    return {name, kind: 1, A: 1, B: 0, alphaPerMm: 0, reflectance: refl, coating: 0, roughness, color: base.color};
  }
  if (base.kind === 2) {
    return {name, kind: 2, A: 1, B: 0, alphaPerMm: 0, reflectance: base.refl, coating: 0, roughness, color: base.color};
  }
  let A = 1.48, B = 0.0048, alphaPerM = base.alpha || 0;
  if (name === 'Custom Dielectric') {
    const nd = clamp(Number.isFinite(params?.IOR) ? params.IOR : 1.5, 1.0, 4.0);
    const vd = clamp(Number.isFinite(params?.['Abbe Vd']) ? params['Abbe Vd'] : 55, 5, 150);
    const invF2 = 1 / (0.48613 * 0.48613), invC2 = 1 / (0.65627 * 0.65627), invD2 = 1 / (0.58756 * 0.58756);
    B = ((nd - 1) / vd) / (invF2 - invC2);
    A = nd - B * invD2;
    alphaPerM = Math.max(0, Number.isFinite(params?.Absorption) ? params.Absorption : 0);
  } else if (base.model === 'sellmeier') {
    // Fit exact Cauchy (A, B) at F (486.13nm) and C (656.27nm) anchored at d (587.56nm)
    const evalSellmeier = um => {
      const l2 = um * um;
      return Math.sqrt(Math.max(1, 1 + (base.B1 * l2) / (l2 - base.C1) + (base.B2 * l2) / (l2 - base.C2) + (base.B3 * l2) / (l2 - base.C3)));
    };
    const nF = evalSellmeier(0.48613), nC = evalSellmeier(0.65627), nd = evalSellmeier(0.58756);
    const invF2 = 1 / (0.48613 * 0.48613), invC2 = 1 / (0.65627 * 0.65627), invD2 = 1 / (0.58756 * 0.58756);
    B = (nF - nC) / (invF2 - invC2);
    A = nd - B * invD2;
  } else {
    A = base.A; B = base.B;
  }
  return {name, kind: 0, A, B, alphaPerMm: alphaPerM * 1e-3, reflectance: 0, coating, roughness, color: base.color};
}

export function refractiveIndexAt(spec, wavelengthNm) {
  if (!spec || spec.kind !== 0) return 1.0;
  const um = clamp(wavelengthNm, 200, 2000) * 1e-3;
  return Math.max(1.0, spec.A + spec.B / (um * um));
}

// Reference unpolarized Fresnel & Snell law (exported for independent CPU physics tests)
export function evalDielectricInterface(dir, normal, n1, n2, coating = 0, wavelengthNm = 550) {
  const cosI = -(dir[0] * normal[0] + dir[1] * normal[1] + dir[2] * normal[2]);
  if (cosI <= 0) throw fail('INVALID_INTERFACE', 'Incident direction must oppose interface normal.');
  const eta = n1 / n2;
  const sin2T = eta * eta * Math.max(0, 1 - cosI * cosI);
  const refl = [dir[0] + 2 * cosI * normal[0], dir[1] + 2 * cosI * normal[1], dir[2] + 2 * cosI * normal[2]];
  if (sin2T >= 1 - 1e-12) {
    return {tir: true, reflectance: 1, transmittance: 0, reflected: refl, transmitted: null};
  }
  const cosT = Math.sqrt(Math.max(0, 1 - sin2T));
  const rs = (n1 * cosI - n2 * cosT) / (n1 * cosI + n2 * cosT);
  const rp = (n1 * cosT - n2 * cosI) / (n1 * cosT + n2 * cosI);
  let R = clamp(0.5 * (rs * rs + rp * rp), 0, 1);
  if (coating === 1) {
    // Single-layer quarter-wave MgF2 (n_c = 1.38) at 550nm
    const nc = 1.38;
    const r01 = (n1 - nc) / (n1 + nc), r12 = (nc - n2) / (nc + n2);
    const phi = Math.PI * (550 / clamp(wavelengthNm, 200, 2000)) * Math.sqrt(Math.max(0.01, 1 - (n1 / nc) * (n1 / nc) * Math.max(0, 1 - cosI * cosI)));
    const cosp = Math.cos(phi);
    const rAr = (r01 * r01 + r12 * r12 + 2 * r01 * r12 * cosp) / (1 + r01 * r01 * r12 * r12 + 2 * r01 * r12 * cosp);
    R = Math.min(R, clamp(rAr + (1 - cosI) * (1 - cosI) * R * 0.5, 0, 1));
  } else if (coating === 2) {
    R = Math.min(R, 0.005);
  } else if (coating === 3) {
    R = 0.5;
  }
  const k = eta * cosI - cosT;
  const trans = [eta * dir[0] + k * normal[0], eta * dir[1] + k * normal[1], eta * dir[2] + k * normal[2]];
  const tLen = Math.hypot(trans[0], trans[1], trans[2]) || 1;
  return {tir: false, reflectance: R, transmittance: 1 - R, reflected: refl, transmitted: [trans[0] / tLen, trans[1] / tLen, trans[2] / tLen]};
}

// Spectral bins for source emission
export function spectrumBins(params) {
  const mode = params?.Spectrum || 'Monochromatic';
  if (mode === 'RGB') {
    return [
      {nm: 450, weight: 1 / 3},
      {nm: 540, weight: 1 / 3},
      {nm: 630, weight: 1 / 3}
    ];
  }
  if (mode === 'White LED') {
    const raw = [
      {nm: 450, w: 0.22},
      {nm: 485, w: 0.08},
      {nm: 525, w: 0.16},
      {nm: 560, w: 0.20},
      {nm: 595, w: 0.18},
      {nm: 630, w: 0.11},
      {nm: 665, w: 0.05}
    ];
    const sum = raw.reduce((s, r) => s + r.w, 0);
    return raw.map(r => ({nm: r.nm, weight: r.w / sum}));
  }
  const nm = clamp(Number.isFinite(params?.Wavelength) ? params.Wavelength : 550, 200, 2000);
  return [{nm, weight: 1}];
}

// Approximate perceptual sRGB color for visible wavelength in nm
export function wavelengthToRGB(nm) {
  let r = 0, g = 0, b = 0;
  if (nm >= 380 && nm < 440) { r = -(nm - 440) / 60; b = 1; }
  else if (nm >= 440 && nm < 490) { g = (nm - 440) / 50; b = 1; }
  else if (nm >= 490 && nm < 510) { g = 1; b = -(nm - 510) / 20; }
  else if (nm >= 510 && nm < 580) { r = (nm - 510) / 70; g = 1; }
  else if (nm >= 580 && nm < 645) { r = 1; g = -(nm - 645) / 65; }
  else if (nm >= 645 && nm <= 780) { r = 1; }
  else if (nm < 380) { r = 0.55; b = 0.9; }
  else { r = 0.75; g = 0.12; b = 0.12; }
  let factor = 1;
  if (nm >= 380 && nm < 420) factor = 0.3 + 0.7 * (nm - 380) / 40;
  else if (nm > 700 && nm <= 780) factor = 0.3 + 0.7 * (780 - nm) / 80;
  return [clamp(r * factor, 0, 1), clamp(g * factor, 0, 1), clamp(b * factor, 0, 1)];
}

// ---------- Authoring Validation, Helpers & Custom Target Masks ----------

export function validateRelations(nodes, n, params) {
  if (!isOptics(n)) return null;
  const find = h => nodes.find(q => q.nativeHash === h);
  if (n.type === 'optics') return {};
  if (typeof params.Optics !== 'string' || (params.Optics && find(params.Optics)?.type !== 'optics')) {
    throw fail('INVALID_ARGUMENT', 'Optics must reference an existing native Optics object.');
  }
  if (n.type === 'optics_target' && params.Source) {
    const src = find(params.Source);
    if (typeof params.Source !== 'string' || src?.type !== 'optics_source' || (params.Optics && src.params.Optics && src.params.Optics !== params.Optics)) {
      throw fail('INVALID_ARGUMENT', 'Source must reference a Source in the same Optics task.');
    }
  }
  if (n.type === 'optics_source' && params.Optics !== n.params.Optics &&
      nodes.some(q => q.type === 'optics_target' && q.params.Source === n.nativeHash && q.params.Optics !== params.Optics)) {
    throw fail('OPTICS_LINKED_PLANE', 'Clear incoming Target links before moving this Source to another task.');
  }
  return {};
}

// Native per-type helper descriptors (edge picking, axisLines, shared bounds across all 4 views)
export function helperGeometry() {
  const pushLine = (arr, a, b) => arr.push(a[0], a[1], a[2], b[0], b[1], b[2]);
  // Optics owner: compact sleek 12mm lens-origin glyph (unobtrusive, easy to pick)
  const oLines = [];
  const segs = 12;
  for (let i = 0; i < segs; i++) {
    const t0 = -1 + 2 * (i / segs), t1 = -1 + 2 * ((i + 1) / segs);
    const y0 = t0 * 8, y1 = t1 * 8;
    const z0 = 2.6 * (1 - t0 * t0), z1 = 2.6 * (1 - t1 * t1);
    pushLine(oLines, [0, y0, z0], [0, y1, z1]);
    pushLine(oLines, [0, y0, -z0], [0, y1, -z1]);
  }
  pushLine(oLines, [-6, 0, 0], [6, 0, 0]);
  pushLine(oLines, [0, 0, -6], [0, 0, 8]);
  pushLine(oLines, [0, 0, 8], [1.6, 0, 5.8]);
  pushLine(oLines, [0, 0, 8], [-1.6, 0, 5.8]);

  // Plane frame helper (100x100mm local XY at Z=0, +Z arrow)
  const makePlane = (arrowLen, withCone = false) => {
    const out = [];
    const p = [[-50, -50, 0], [50, -50, 0], [50, 50, 0], [-50, 50, 0]];
    for (let i = 0; i < 4; i++) pushLine(out, p[i], p[(i + 1) % 4]);
    pushLine(out, [0, 0, 0], [0, 0, arrowLen]);
    pushLine(out, [0, 0, arrowLen], [3, 0, arrowLen - 4]);
    pushLine(out, [0, 0, arrowLen], [-3, 0, arrowLen - 4]);
    if (withCone) {
      pushLine(out, [-12, 0, 0], [-20, 0, 12]);
      pushLine(out, [12, 0, 0], [20, 0, 12]);
      pushLine(out, [0, -12, 0], [0, -20, 12]);
      pushLine(out, [0, 12, 0], [0, 20, 12]);
    }
    return {lines: new Float32Array(out), bounds: {min: [-50, -50, 0], max: [50, 50, arrowLen]}, pivot: [0, 0, 0]};
  };

  return {
    owner: {lines: new Float32Array(oLines), bounds: {min: [-6, -8, -6], max: [6, 8, 8]}, pivot: [0, 0, 0]},
    source: makePlane(14, true),
    target: makePlane(10, false),
    screen: makePlane(8, false)
  };
}

// Binary codec for custom Target mask stored in native HASH pluginRecords (type 0: Uint8Array)
export function encodeMaskRecord(width, height, pixels) {
  const w = Math.floor(width), h = Math.floor(height);
  if (!Number.isInteger(w) || !Number.isInteger(h) || w < 8 || w > 128 || h < 8 || h > 128) {
    throw fail('INVALID_ARGUMENT', 'Mask dimensions must be integers in [8, 128].');
  }
  if (!pixels || pixels.length !== w * h) {
    throw fail('INVALID_ARGUMENT', 'Mask pixel length must equal width * height.');
  }
  const out = new Uint8Array(4 + w * h);
  out[0] = w & 0xff; out[1] = (w >> 8) & 0xff;
  out[2] = h & 0xff; out[3] = (h >> 8) & 0xff;
  let maxVal = 0;
  for (let i = 0; i < w * h; i++) if (pixels[i] > maxVal) maxVal = pixels[i];
  const scale = maxVal > 0 && maxVal <= 1.0001 ? 255 : 1;
  for (let i = 0; i < w * h; i++) {
    const v = Number(pixels[i]);
    if (!Number.isFinite(v) || v < 0) throw fail('INVALID_ARGUMENT', 'Mask pixels must be finite nonnegative numbers.');
    out[4 + i] = clamp(Math.round(v * scale), 0, 255);
  }
  return out;
}

export function decodeMaskRecord(rec) {
  if (!rec || rec.type !== 0 || !rec.value || rec.value.length < 4) return null;
  const b = rec.value;
  const w = (b[0] | (b[1] << 8)) >>> 0;
  const h = (b[2] | (b[3] << 8)) >>> 0;
  if (w < 8 || w > 128 || h < 8 || h > 128 || b.length !== 4 + w * h) return null;
  const data = new Float32Array(w * h);
  let sum = 0;
  for (let i = 0; i < w * h; i++) {
    const v = b[4 + i] / 255;
    data[i] = v;
    sum += v;
  }
  return {width: w, height: h, data, sum};
}

// Built-in preset masks (for API convenience & tests)
export function generatePresetMask(preset, size = 64) {
  const s = clamp(Math.round(size), 16, 128);
  const px = new Uint8Array(s * s);
  for (let y = 0; y < s; y++) {
    const v = (y + 0.5) / s * 2 - 1; // -1 bottom, +1 top
    for (let x = 0; x < s; x++) {
      const u = (x + 0.5) / s * 2 - 1;
      let val = 0;
      if (preset === 'cross') {
        val = (Math.abs(u) < 0.22 && Math.abs(v) < 0.78) || (Math.abs(v) < 0.22 && Math.abs(u) < 0.78) ? 255 : 0;
      } else if (preset === 'arrow') {
        const shaft = Math.abs(u) < 0.16 && v > -0.75 && v < 0.15;
        const head = v >= 0.10 && v < 0.78 && Math.abs(u) < (0.78 - v) * 0.85;
        val = (shaft || head) ? 255 : 0;
      } else if (preset === 'ece-lowbeam') {
        // Asymmetric European ECE low-beam cutoff: flat at v=0 on left (u<0), rises 15 deg on right (u>0)
        const cutY = u <= 0 ? 0.0 : Math.min(0.32, u * Math.tan(15 * Math.PI / 180));
        if (v < cutY) {
          const dy = cutY - v;
          const hot = Math.exp(-((u - 0.08) * (u - 0.08) / 0.14 + (dy - 0.12) * (dy - 0.12) / 0.05));
          const spread = Math.exp(-(u * u / 0.85 + dy * dy / 0.45));
          const edge = clamp(dy / 0.04, 0, 1);
          val = Math.round(clamp((0.45 * spread + 0.75 * hot) * edge, 0, 1) * 255);
        }
      } else if (preset === 'smile') {
        const eyeL = Math.hypot(u + 0.34, v - 0.28) < 0.14;
        const eyeR = Math.hypot(u - 0.34, v - 0.28) < 0.14;
        const rM = Math.hypot(u, v + 0.05);
        const mouth = v < -0.10 && Math.abs(rM - 0.48) < 0.10;
        val = (eyeL || eyeR || mouth) ? 255 : 0;
      } else if (preset === 'grid') {
        const gx = Math.abs(((u + 1) * 2) % 1 - 0.5) < 0.16;
        const gy = Math.abs(((v + 1) * 2) % 1 - 0.5) < 0.16;
        val = (gx || gy) && Math.abs(u) < 0.9 && Math.abs(v) < 0.9 ? 255 : 0;
      } else {
        throw fail('INVALID_ARGUMENT', 'Unknown mask preset.');
      }
      px[y * s + x] = val;
    }
  }
  return {width: s, height: s, pixels: px};
}

// Build normalized desired density map (width x height, values in [0, 1]) for any Target Goal
export function buildGoalDensity(targetParams, customMask, size = 64) {
  const goal = targetParams?.Goal || 'Uniform';
  if (goal === 'Mask') {
    if (!customMask || customMask.sum <= 0) return null;
    // Resample customMask cleanly to size x size
    const out = new Float32Array(size * size);
    const mw = customMask.width, mh = customMask.height;
    let maxV = 0;
    for (let y = 0; y < size; y++) {
      const sy = clamp((y + 0.5) / size * mh - 0.5, 0, mh - 1);
      const y0 = Math.floor(sy), y1 = Math.min(mh - 1, y0 + 1), fy = sy - y0;
      for (let x = 0; x < size; x++) {
        const sx = clamp((x + 0.5) / size * mw - 0.5, 0, mw - 1);
        const x0 = Math.floor(sx), x1 = Math.min(mw - 1, x0 + 1), fx = sx - x0;
        const v00 = customMask.data[y0 * mw + x0], v10 = customMask.data[y0 * mw + x1];
        const v01 = customMask.data[y1 * mw + x0], v11 = customMask.data[y1 * mw + x1];
        const val = (v00 * (1 - fx) + v10 * fx) * (1 - fy) + (v01 * (1 - fx) + v11 * fx) * fy;
        out[y * size + x] = val;
        if (val > maxV) maxV = val;
      }
    }
    if (maxV > 0) for (let i = 0; i < out.length; i++) out[i] /= maxV;
    return {size, data: out};
  }
  const out = new Float32Array(size * size);
  const cutoffFrac = clamp((targetParams?.['Cutoff level'] ?? 50) / 100, 0.05, 0.95);
  const spotR = clamp((targetParams?.['Spot radius'] ?? 20) / 100, 0.01, 0.90);
  for (let y = 0; y < size; y++) {
    const vn = (y + 0.5) / size; // 0 bottom .. 1 top
    const v = vn * 2 - 1;        // -1 .. +1
    for (let x = 0; x < size; x++) {
      const u = (x + 0.5) / size * 2 - 1;
      let val = 1;
      if (goal === 'Uniform' || goal === 'Point-to-Point') {
        val = (Math.abs(u) <= 0.92 && Math.abs(v) <= 0.92) ? 1.0 : 0.0;
      } else if (goal === 'Spot') {
        const r = Math.hypot(u, v);
        val = Math.exp(-0.5 * (r / Math.max(0.03, spotR * 0.55)) ** 2);
        if (val < 0.01) val = 0;
      } else if (goal === 'Ring') {
        const r = Math.hypot(u, v);
        const dr = r - spotR;
        val = Math.exp(-0.5 * (dr / Math.max(0.04, spotR * 0.28)) ** 2);
        if (val < 0.01) val = 0;
      } else if (goal === 'Cutoff') {
        // Headlamp low-beam road pattern: bright road illumination below cutoff, strict zero above
        if (vn < cutoffFrac) {
          const dy = (cutoffFrac - vn) / Math.max(0.1, cutoffFrac);
          const hot = Math.exp(-((u * u) / 0.22 + ((dy - 0.18) ** 2) / 0.09));
          const road = Math.exp(-((u * u) / 0.95 + (dy * dy) / 0.75));
          const sharpEdge = clamp((cutoffFrac - vn) / 0.025, 0, 1);
          val = clamp((0.42 * road + 0.78 * hot) * sharpEdge, 0, 1);
        } else {
          val = 0;
        }
      }
      out[y * size + x] = val;
    }
  }
  return {size, data: out};
}

// ---------- Conservative 5-Channel Power Ledger ----------

export function summarizePowerLedger(sources, terminals, tolerance = {absoluteWatts: 1e-5, relative: 1e-4}) {
  const ch = ['usefulWatts', 'unwantedWatts', 'absorbedWatts', 'escapedWatts', 'unresolvedWatts'];
  const nonnegative = (value, label) => {
    if (!Number.isFinite(value) || value < 0) throw fail('OPTICS_LEDGER_INVALID', label + ' must be finite and nonnegative.');
    return value;
  };
  const finite = value => {
    if (!Number.isFinite(value)) throw fail('OPTICS_LEDGER_OVERFLOW', 'Power ledger arithmetic exceeds the finite numeric range.');
    return value;
  };
  if (!Array.isArray(sources) || !Array.isArray(terminals) || sources.length !== terminals.length)
    throw fail('OPTICS_LEDGER_INVALID', 'Expected one terminal aggregate per source.');
  const absoluteWatts = nonnegative(tolerance?.absoluteWatts, 'Absolute tolerance');
  const relative = nonnegative(tolerance?.relative, 'Relative tolerance');
  const perSource = [];
  const tot = {emittedWatts: 0, usefulWatts: 0, unwantedWatts: 0, absorbedWatts: 0, escapedWatts: 0, unresolvedWatts: 0};
  for (let i = 0; i < sources.length; i++) {
    const s = sources[i], t = terminals[i];
    if (!s || !t || typeof s.hash !== 'string' || t.sourceHash !== s.hash)
      throw fail('OPTICS_LEDGER_INVALID', 'Terminal aggregate must match its source.');
    const emitted = nonnegative(s.emittedWatts, 'Emitted power');
    const accounted = ch.reduce((acc, k) => finite(acc + nonnegative(t[k], k)), 0);
    const residual = emitted - accounted;
    const tolW = finite(absoluteWatts + relative * emitted);
    const balanced = (emitted > 0 || accounted === 0) && Math.abs(residual) <= tolW;
    perSource.push({
      sourceHash: s.hash,
      emittedWatts: emitted,
      usefulWatts: t.usefulWatts,
      unwantedWatts: t.unwantedWatts,
      absorbedWatts: t.absorbedWatts,
      escapedWatts: t.escapedWatts,
      unresolvedWatts: t.unresolvedWatts,
      accountedWatts: accounted,
      residualWatts: residual,
      toleranceWatts: tolW,
      efficiency: emitted > 0 ? finite(t.usefulWatts / emitted) : null,
      unresolvedFraction: emitted > 0 ? finite(t.unresolvedWatts / emitted) : null,
      balanced
    });
    tot.emittedWatts = finite(tot.emittedWatts + emitted);
    for (const k of ch) tot[k] = finite(tot[k] + t[k]);
  }
  const accounted = ch.reduce((acc, k) => finite(acc + tot[k]), 0);
  const residual = tot.emittedWatts - accounted;
  const tolW = finite(absoluteWatts + relative * tot.emittedWatts);
  const totBalanced = (tot.emittedWatts > 0 || accounted === 0) && Math.abs(residual) <= tolW;
  return {
    sourceCount: perSource.length,
    sources: perSource,
    totals: {
      ...tot,
      accountedWatts: accounted,
      residualWatts: residual,
      toleranceWatts: tolW,
      efficiency: tot.emittedWatts > 0 ? finite(tot.usefulWatts / tot.emittedWatts) : null,
      unresolvedFraction: tot.emittedWatts > 0 ? finite(tot.unresolvedWatts / tot.emittedWatts) : null,
      balanced: totBalanced
    },
    balanced: totBalanced && perSource.every(r => r.balanced)
  };
}

// ---------- Tricubic B-Spline 3D SDF Math (CPU Reference + Surface Extraction + Moldable Filter) ----------

export function cubicBSplineWeights(t) {
  const om = 1 - t, t2 = t * t, t3 = t2 * t;
  const w0 = (om * om * om) / 6;
  const w1 = (3 * t3 - 6 * t2 + 4) / 6;
  const w2 = (-3 * t3 + 3 * t2 + 3 * t + 1) / 6;
  const w3 = t3 / 6;
  const d0 = -0.5 * om * om;
  const d1 = 1.5 * t2 - 2 * t;
  const d2 = -1.5 * t2 + t + 0.5;
  const d3 = 0.5 * t2;
  return {w: [w0, w1, w2, w3], d: [d0, d1, d2, d3]};
}

export function evalTricubicSDF(grid, nx, ny, nz, ux, uy, uz) {
  const cx = clamp(ux, 1.0001, nx - 2.0001);
  const cy = clamp(uy, 1.0001, ny - 2.0001);
  const cz = clamp(uz, 1.0001, nz - 2.0001);
  const ix = Math.floor(cx), iy = Math.floor(cy), iz = Math.floor(cz);
  const bx = cubicBSplineWeights(cx - ix);
  const by = cubicBSplineWeights(cy - iy);
  const bz = cubicBSplineWeights(cz - iz);
  let val = 0, gx = 0, gy = 0, gz = 0;
  for (let c = 0; c < 4; c++) {
    const zBase = (iz - 1 + c) * ny;
    const wz = bz.w[c], dz = bz.d[c];
    for (let b = 0; b < 4; b++) {
      const yzBase = (zBase + (iy - 1 + b)) * nx;
      const wy = by.w[b], dy = by.d[b];
      const wyz = wy * wz, dyz = dy * wz, wydz = wy * dz;
      for (let a = 0; a < 4; a++) {
        const v = grid[yzBase + (ix - 1 + a)];
        const wx = bx.w[a], dx = bx.d[a];
        val += v * wx * wyz;
        gx += v * dx * wyz;
        gy += v * wx * dyz;
        gz += v * wx * wydz;
      }
    }
  }
  return {val, gx, gy, gz};
}

// Enforce zero-undercut moldability along axis ('+Z', '+Y', '+X') on a 3D SDF grid.
// Guarantees every column along the pull axis has at most one connected solid interval (phi <= 0).
export function applyMoldableProjection(grid, nx, ny, nz, axis) {
  const ax = axis === 'Moldable +X' ? 0 : axis === 'Moldable +Y' ? 1 : axis === 'Moldable +Z' ? 2 : -1;
  if (ax < 0) return;
  const dims = [nx, ny, nz];
  const nPull = dims[ax];
  const a1 = (ax + 1) % 3, a2 = (ax + 2) % 3;
  const n1 = dims[a1], n2 = dims[a2];
  const idx = (i0, i1, i2) => {
    const c = [0, 0, 0];
    c[ax] = i0; c[a1] = i1; c[a2] = i2;
    return c[0] + nx * (c[1] + ny * c[2]);
  };
  const col = new Float32Array(nPull);
  for (let j = 0; j < n2; j++) {
    for (let i = 0; i < n1; i++) {
      let minV = Infinity, minK = Math.floor(nPull / 2);
      for (let k = 0; k < nPull; k++) {
        const v = grid[idx(k, i, j)];
        col[k] = v;
        if (v < minV) { minV = v; minK = k; }
      }
      if (minV >= 0) continue; // entirely air column
      // Enforce monotone non-decreasing outward from deepest core minK in both pull directions
      for (let k = minK - 1; k >= 0; k--) if (col[k] < col[k + 1]) col[k] = col[k + 1];
      for (let k = minK + 1; k < nPull; k++) if (col[k] < col[k - 1]) col[k] = col[k - 1];
      for (let k = 0; k < nPull; k++) grid[idx(k, i, j)] = col[k];
    }
  }
}

// Enforce minimum solid thickness (in voxels) by eroding sub-threshold slivers or thickening weak cores
export function enforceMinThickness(grid, domainSdf, nx, ny, nz, minThickVox) {
  if (!(minThickVox > 0.5)) return;
  const r = Math.max(1, Math.round(minThickVox * 0.5));
  const half = minThickVox * 0.5;
  // Simple morphological opening-style protection: if a solid voxel is never deeper than -0.35*minThick
  // in its r-neighborhood, nudge it slightly toward air so ultra-thin non-manufacturable films vanish.
  const copy = grid.slice();
  for (let z = 1; z < nz - 1; z++) {
    for (let y = 1; y < ny - 1; y++) {
      for (let x = 1; x < nx - 1; x++) {
        const id = x + nx * (y + ny * z);
        if (copy[id] >= 0) continue;
        // Find minimum phi (deepest interior) within +-r along X, Y, Z
        let deepest = copy[id];
        const x0 = Math.max(1, x - r), x1 = Math.min(nx - 2, x + r);
        const y0 = Math.max(1, y - r), y1 = Math.min(ny - 2, y + r);
        const z0 = Math.max(1, z - r), z1 = Math.min(nz - 2, z + r);
        for (let k = z0; k <= z1; k++) { const v = copy[x + nx * (y + ny * k)]; if (v < deepest) deepest = v; }
        for (let j = y0; j <= y1; j++) { const v = copy[x + nx * (j + ny * z)]; if (v < deepest) deepest = v; }
        for (let i = x0; i <= x1; i++) { const v = copy[i + nx * (y + ny * z)]; if (v < deepest) deepest = v; }
        if (deepest > -half * 0.55) {
          // Thin film below min thickness: gently push toward positive (erode)
          grid[id] = Math.min(1.5, copy[id] + 0.12);
        }
        if (domainSdf && grid[id] < domainSdf[id]) grid[id] = domainSdf[id];
      }
    }
  }
}

// Fast 2D Recursive Quantile / Sliced Optimal Transport assignment in O(M log M).
// Matches N landing points (px, py) to N target distribution samples (tx, ty) bijectively
// so rays smoothly cover the exact Target density (Uniform, Cutoff, Spot, Ring, Custom Mask!).
export function matchOptimalTransport2D(rayPts, targetPts, angleSeed = 0) {
  const n = targetPts.length >>> 1;
  if (rayPts.length !== n * 2) throw fail('INVALID_ARGUMENT', 'OT point arrays must have matching length.');
  const rIdx = new Int32Array(n), tIdx = new Int32Array(n);
  for (let i = 0; i < n; i++) { rIdx[i] = i; tIdx[i] = i; }
  const out = new Int32Array(n);

  // Recursive binary KD-quantile partition alternating perpendicular angles
  const stack = [[0, n, angleSeed]];
  const keyR = new Float32Array(n), keyT = new Float32Array(n);
  const subR = [], subT = [];

  while (stack.length) {
    const [lo, hi, depth] = stack.pop();
    const len = hi - lo;
    if (len <= 1) {
      if (len === 1) out[rIdx[lo]] = tIdx[lo];
      continue;
    }
    const theta = (depth * 1.57079632679 + (depth >> 1) * 0.3926990817) % Math.PI;
    const cx = Math.cos(theta), cy = Math.sin(theta);
    subR.length = len; subT.length = len;
    for (let i = 0; i < len; i++) {
      const ri = rIdx[lo + i], ti = tIdx[lo + i];
      keyR[ri] = rayPts[2 * ri] * cx + rayPts[2 * ri + 1] * cy;
      keyT[ti] = targetPts[2 * ti] * cx + targetPts[2 * ti + 1] * cy;
      subR[i] = ri; subT[i] = ti;
    }
    subR.sort((a, b) => keyR[a] - keyR[b]);
    subT.sort((a, b) => keyT[a] - keyT[b]);
    for (let i = 0; i < len; i++) { rIdx[lo + i] = subR[i]; tIdx[lo + i] = subT[i]; }
    if (len <= 4) {
      for (let i = 0; i < len; i++) out[rIdx[lo + i]] = tIdx[lo + i];
    } else {
      const mid = lo + (len >> 1);
      stack.push([lo, mid, depth + 1], [mid, hi, depth + 1]);
    }
  }
  return out;
}

// Sample N deterministic low-discrepancy 2D points in [-1, 1]^2 proportional to density map
export function sampleDensityPoints2D(density, count) {
  const {size, data} = density;
  const rowCdf = new Float64Array(size);
  const cellCdf = new Float64Array(size * size);
  let total = 0;
  for (let y = 0; y < size; y++) {
    let rowSum = 0;
    for (let x = 0; x < size; x++) {
      rowSum += Math.max(0, data[y * size + x]);
      cellCdf[y * size + x] = rowSum;
    }
    total += rowSum;
    rowCdf[y] = total;
  }
  if (total <= 0) throw fail('MASK_EMPTY', 'Target goal mask has zero bright area.');
  const pts = new Float32Array(count * 2);
  // R2 golden-ratio quasirandom sequence for ultra-uniform coverage
  const g = 1.324717957244746;
  const a1 = 1 / g, a2 = 1 / (g * g);
  for (let i = 0; i < count; i++) {
    const u1 = ((0.5 + a1 * (i + 1)) % 1) * total;
    const u2 = (0.5 + a2 * (i + 1)) % 1;
    // Binary search row
    let lo = 0, hi = size - 1;
    while (lo < hi) { const m = (lo + hi) >> 1; if (rowCdf[m] < u1) lo = m + 1; else hi = m; }
    const y = lo;
    const rowPrev = y > 0 ? rowCdf[y - 1] : 0;
    const rowTot = rowCdf[y] - rowPrev;
    const targetX = u2 * rowTot;
    let lx = 0, hx = size - 1;
    const base = y * size;
    while (lx < hx) { const m = (lx + hx) >> 1; if (cellCdf[base + m] < targetX) lx = m + 1; else hx = m; }
    const x = lx;
    const cellPrev = x > 0 ? cellCdf[base + x - 1] : 0;
    const cellW = Math.max(1e-12, cellCdf[base + x] - cellPrev);
    const fx = clamp((targetX - cellPrev) / cellW, 0, 1);
    const fy = clamp((u1 - rowPrev) / Math.max(1e-12, rowTot), 0, 1);
    pts[2 * i] = ((x + fx) / size) * 2 - 1;
    pts[2 * i + 1] = ((y + fy) / size) * 2 - 1;
  }
  return pts;
}

// Smooth watertight Surface Nets + exact Newton projection onto the tricubic B-spline isosurface phi=0
export function extractSmoothSDFMesh(grid, nx, ny, nz, boxMin, pitch, supersample = 1) {
  const s = supersample > 1 ? Math.min(2, supersample) : 1;
  const sx = Math.max(8, Math.round((nx - 3) * s)) + 2;
  const sy = Math.max(8, Math.round((ny - 3) * s)) + 2;
  const sz = Math.max(8, Math.round((nz - 3) * s)) + 2;
  const stepX = (nx - 3) / (sx - 2), stepY = (ny - 3) / (sy - 2), stepZ = (nz - 3) / (sz - 2);
  const fIdx = (x, y, z) => x + sx * (y + sy * z);
  const field = new Float32Array(sx * sy * sz);
  field.fill(2.0); // 1-cell positive padding guarantees closed watertight manifold!
  for (let z = 1; z < sz - 1; z++) {
    const uz = 1.5 + (z - 0.5) * stepZ;
    for (let y = 1; y < sy - 1; y++) {
      const uy = 1.5 + (y - 0.5) * stepY;
      for (let x = 1; x < sx - 1; x++) {
        const ux = 1.5 + (x - 0.5) * stepX;
        field[fIdx(x, y, z)] = evalTricubicSDF(grid, nx, ny, nz, ux, uy, uz).val;
      }
    }
  }

  const vMap = new Int32Array((sx - 1) * (sy - 1) * (sz - 1)).fill(-1);
  const vIdx = (x, y, z) => x + (sx - 1) * (y + (sy - 1) * z);
  const verts = [], normals = [];
  const edges = [
    [0,1],[2,3],[4,5],[6,7],
    [0,2],[1,3],[4,6],[5,7],
    [0,4],[1,5],[2,6],[3,7]
  ];
  const corner = [[0,0,0],[1,0,0],[0,1,0],[1,1,0],[0,0,1],[1,0,1],[0,1,1],[1,1,1]];
  const vals = new Float32Array(8);

  for (let z = 0; z < sz - 1; z++) {
    for (let y = 0; y < sy - 1; y++) {
      for (let x = 0; x < sx - 1; x++) {
        let neg = 0;
        for (let c = 0; c < 8; c++) {
          const v = field[fIdx(x + corner[c][0], y + corner[c][1], z + corner[c][2])];
          vals[c] = v;
          if (v <= 0) neg++;
        }
        if (neg === 0 || neg === 8) continue;
        // Edge zero-crossing centroid in sample-grid space
        let px = 0, py = 0, pz = 0, cnt = 0;
        for (let e = 0; e < 12; e++) {
          const a = edges[e][0], b = edges[e][1];
          const va = vals[a], vb = vals[b];
          if ((va <= 0) === (vb <= 0)) continue;
          const t = clamp(va / (va - vb), 0, 1);
          px += x + corner[a][0] + (corner[b][0] - corner[a][0]) * t;
          py += y + corner[a][1] + (corner[b][1] - corner[a][1]) * t;
          pz += z + corner[a][2] + (corner[b][2] - corner[a][2]) * t;
          cnt++;
        }
        if (!cnt) continue;
        let ux = 1.5 + (px / cnt - 0.5) * stepX;
        let uy = 1.5 + (py / cnt - 0.5) * stepY;
        let uz = 1.5 + (pz / cnt - 0.5) * stepZ;
        // 3 Newton steps onto exact C^2 tricubic isosurface phi(u) = 0
        let ev = evalTricubicSDF(grid, nx, ny, nz, ux, uy, uz);
        for (let it = 0; it < 3; it++) {
          const g2 = ev.gx * ev.gx + ev.gy * ev.gy + ev.gz * ev.gz;
          if (g2 < 1e-10) break;
          const step = clamp(ev.val / g2, -0.45, 0.45);
          ux = clamp(ux - step * ev.gx, 1.2, nx - 2.2);
          uy = clamp(uy - step * ev.gy, 1.2, ny - 2.2);
          uz = clamp(uz - step * ev.gz, 1.2, nz - 2.2);
          ev = evalTricubicSDF(grid, nx, ny, nz, ux, uy, uz);
        }
        const gLen = Math.hypot(ev.gx, ev.gy, ev.gz) || 1;
        vMap[vIdx(x, y, z)] = verts.length / 3;
        verts.push(boxMin[0] + ux * pitch, boxMin[1] + uy * pitch, boxMin[2] + uz * pitch);
        normals.push(ev.gx / gLen, ev.gy / gLen, ev.gz / gLen);
      }
    }
  }

  const quads = [];
  const addQuad = (a, b, c, d, flip) => {
    if (a < 0 || b < 0 || c < 0 || d < 0) return;
    if (flip) quads.push([a, d, c, b]); else quads.push([a, b, c, d]);
  };
  for (let z = 0; z < sz - 1; z++) {
    for (let y = 0; y < sy - 1; y++) {
      for (let x = 0; x < sx - 1; x++) {
        const s0 = field[fIdx(x, y, z)] <= 0 ? 1 : 0;
        if (y >= 1 && z >= 1) {
          const s1 = field[fIdx(x + 1, y, z)] <= 0 ? 1 : 0;
          if (s0 !== s1) addQuad(vMap[vIdx(x, y - 1, z - 1)], vMap[vIdx(x, y, z - 1)], vMap[vIdx(x, y, z)], vMap[vIdx(x, y - 1, z)], s0 === 0);
        }
        if (x >= 1 && z >= 1) {
          const s1 = field[fIdx(x, y + 1, z)] <= 0 ? 1 : 0;
          if (s0 !== s1) addQuad(vMap[vIdx(x - 1, y, z - 1)], vMap[vIdx(x - 1, y, z)], vMap[vIdx(x, y, z)], vMap[vIdx(x, y, z - 1)], s0 === 0);
        }
        if (x >= 1 && y >= 1) {
          const s1 = field[fIdx(x, y, z + 1)] <= 0 ? 1 : 0;
          if (s0 !== s1) addQuad(vMap[vIdx(x - 1, y - 1, z)], vMap[vIdx(x, y - 1, z)], vMap[vIdx(x, y, z)], vMap[vIdx(x - 1, y, z)], s0 === 0);
        }
      }
    }
  }
  if (!quads.length) return null;

  const outVerts = new Float32Array(verts);
  const outNormals = new Float32Array(normals);
  const outIndices = new Uint32Array(quads.length * 6);
  for (let i = 0; i < quads.length; i++) {
    const [a, b, c, d] = quads[i];
    outIndices[6 * i] = a; outIndices[6 * i + 1] = b; outIndices[6 * i + 2] = c;
    outIndices[6 * i + 3] = a; outIndices[6 * i + 4] = c; outIndices[6 * i + 5] = d;
  }
  // Ensure positive outward winding (signed volume > 0)
  let vol = 0;
  for (let i = 0; i < outIndices.length; i += 3) {
    const ia = 3 * outIndices[i], ib = 3 * outIndices[i + 1], ic = 3 * outIndices[i + 2];
    vol += outVerts[ia] * (outVerts[ib + 1] * outVerts[ic + 2] - outVerts[ib + 2] * outVerts[ic + 1]) +
           outVerts[ia + 1] * (outVerts[ib + 2] * outVerts[ic] - outVerts[ib] * outVerts[ic + 2]) +
           outVerts[ia + 2] * (outVerts[ib] * outVerts[ic + 1] - outVerts[ib + 1] * outVerts[ic]);
  }
  if (vol < 0) {
    for (let i = 0; i < outIndices.length; i += 3) {
      const t = outIndices[i + 1]; outIndices[i + 1] = outIndices[i + 2]; outIndices[i + 2] = t;
    }
  }
  return {vertices: outVerts, normals: outNormals, indices: outIndices, vertexCount: outVerts.length / 3, triangleCount: outIndices.length / 3, volumeMm3: Math.abs(vol) / 6};
}

// ---------- Fast SAH-Binned BVH2 Builder + Crease-Aware Smooth Normals ----------

function computeSmoothTriangleNormals(verts, indices, creaseAngleDeg = 44) {
  const vCount = verts.length / 3, triCount = indices.length / 3;
  const cosCrease = Math.cos(clamp(creaseAngleDeg, 0, 180) * Math.PI / 180);
  const faceN = new Float32Array(triCount * 3);
  const vertAcc = new Float32Array(vCount * 3);
  for (let t = 0; t < triCount; t++) {
    const i0 = indices[3 * t], i1 = indices[3 * t + 1], i2 = indices[3 * t + 2];
    const ax = verts[3 * i0], ay = verts[3 * i0 + 1], az = verts[3 * i0 + 2];
    const e1x = verts[3 * i1] - ax, e1y = verts[3 * i1 + 1] - ay, e1z = verts[3 * i1 + 2] - az;
    const e2x = verts[3 * i2] - ax, e2y = verts[3 * i2 + 1] - ay, e2z = verts[3 * i2 + 2] - az;
    const nx = e1y * e2z - e1z * e2y, ny = e1z * e2x - e1x * e2z, nz = e1x * e2y - e1y * e2x;
    const len = Math.hypot(nx, ny, nz);
    if (len > 1e-20) {
      const ux = nx / len, uy = ny / len, uz = nz / len;
      faceN[3 * t] = ux; faceN[3 * t + 1] = uy; faceN[3 * t + 2] = uz;
      // Area-weighted accumulation into vertex normals
      vertAcc[3 * i0] += nx; vertAcc[3 * i0 + 1] += ny; vertAcc[3 * i0 + 2] += nz;
      vertAcc[3 * i1] += nx; vertAcc[3 * i1 + 1] += ny; vertAcc[3 * i1 + 2] += nz;
      vertAcc[3 * i2] += nx; vertAcc[3 * i2 + 1] += ny; vertAcc[3 * i2 + 2] += nz;
    } else {
      faceN[3 * t + 2] = 1;
    }
  }
  for (let v = 0; v < vCount; v++) {
    const len = Math.hypot(vertAcc[3 * v], vertAcc[3 * v + 1], vertAcc[3 * v + 2]);
    if (len > 1e-20) { vertAcc[3 * v] /= len; vertAcc[3 * v + 1] /= len; vertAcc[3 * v + 2] /= len; }
    else { vertAcc[3 * v + 2] = 1; }
  }
  // Per-corner normal: use smooth vertex normal if within crease angle of face normal, else crisp face normal
  const out = new Float32Array(triCount * 9);
  for (let t = 0; t < triCount; t++) {
    const fx = faceN[3 * t], fy = faceN[3 * t + 1], fz = faceN[3 * t + 2];
    for (let c = 0; c < 3; c++) {
      const vi = indices[3 * t + c];
      const vx = vertAcc[3 * vi], vy = vertAcc[3 * vi + 1], vz = vertAcc[3 * vi + 2];
      const dot = vx * fx + vy * fy + vz * fz;
      const base = t * 9 + c * 3;
      if (dot >= cosCrease) { out[base] = vx; out[base + 1] = vy; out[base + 2] = vz; }
      else { out[base] = fx; out[base + 1] = fy; out[base + 2] = fz; }
    }
  }
  return out;
}

// Build compact flat SAH BVH2 from triangle soup [{v0, e1, e2, n0, n1, n2, matId, flags, priority}]
// Output GPU layouts:
//   nodes: 8 f32 per node -> [minX, minY, minZ, leftOrFirst(u32-as-f32), maxX, maxY, maxZ, countOrRight(u32-as-f32)]
//     Leaf if count > 0 (stored in w2 as (count << 1) | 1), inner if (w2 & 1) == 0 (rightChild = w2 >> 1, leftChild = w1).
//   tris:  24 f32 (6 vec4f) per tri -> [v0, matId], [e1, flags], [e2, priority], [n0, 0], [n1, 0], [n2, 0]
export function buildOpticalBVH(triData, triCount) {
  if (!triCount) {
    return {nodes: new Float32Array(8), tris: new Float32Array(24), nodeCount: 0, triCount: 0};
  }
  const order = new Uint32Array(triCount);
  const bMin = new Float32Array(triCount * 3), bMax = new Float32Array(triCount * 3), cent = new Float32Array(triCount * 3);
  for (let i = 0; i < triCount; i++) {
    order[i] = i;
    const o = i * 24;
    const x0 = triData[o], y0 = triData[o + 1], z0 = triData[o + 2];
    const x1 = x0 + triData[o + 4], y1 = y0 + triData[o + 5], z1 = z0 + triData[o + 6];
    const x2 = x0 + triData[o + 8], y2 = y0 + triData[o + 9], z2 = z0 + triData[o + 10];
    bMin[3 * i] = Math.min(x0, x1, x2); bMin[3 * i + 1] = Math.min(y0, y1, y2); bMin[3 * i + 2] = Math.min(z0, z1, z2);
    bMax[3 * i] = Math.max(x0, x1, x2); bMax[3 * i + 1] = Math.max(y0, y1, y2); bMax[3 * i + 2] = Math.max(z0, z1, z2);
    cent[3 * i] = (bMin[3 * i] + bMax[3 * i]) * 0.5;
    cent[3 * i + 1] = (bMin[3 * i + 1] + bMax[3 * i + 1]) * 0.5;
    cent[3 * i + 2] = (bMin[3 * i + 2] + bMax[3 * i + 2]) * 0.5;
  }

  const maxNodes = Math.max(2, triCount * 2);
  const nodeBuf = new ArrayBuffer(maxNodes * 32);
  const nodeF = new Float32Array(nodeBuf), nodeU = new Uint32Array(nodeBuf);
  let nodeCount = 0;

  const BINS = 12;
  const binCount = new Int32Array(BINS);
  const binMin = new Float32Array(BINS * 3), binMax = new Float32Array(BINS * 3);
  const leftArea = new Float32Array(BINS), leftCnt = new Int32Array(BINS);

  const area = (x0, y0, z0, x1, y1, z1) => {
    const dx = Math.max(0, x1 - x0), dy = Math.max(0, y1 - y0), dz = Math.max(0, z1 - z0);
    return dx * dy + dy * dz + dz * dx;
  };

  function build(start, count) {
    const myIdx = nodeCount++;
    let minX = Infinity, minY = Infinity, minZ = Infinity, maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity;
    let cMinX = Infinity, cMinY = Infinity, cMinZ = Infinity, cMaxX = -Infinity, cMaxY = -Infinity, cMaxZ = -Infinity;
    for (let i = start; i < start + count; i++) {
      const t = order[i];
      if (bMin[3 * t] < minX) minX = bMin[3 * t]; if (bMin[3 * t + 1] < minY) minY = bMin[3 * t + 1]; if (bMin[3 * t + 2] < minZ) minZ = bMin[3 * t + 2];
      if (bMax[3 * t] > maxX) maxX = bMax[3 * t]; if (bMax[3 * t + 1] > maxY) maxY = bMax[3 * t + 1]; if (bMax[3 * t + 2] > maxZ) maxZ = bMax[3 * t + 2];
      const cx = cent[3 * t], cy = cent[3 * t + 1], cz = cent[3 * t + 2];
      if (cx < cMinX) cMinX = cx; if (cy < cMinY) cMinY = cy; if (cz < cMinZ) cMinZ = cz;
      if (cx > cMaxX) cMaxX = cx; if (cy > cMaxY) cMaxY = cy; if (cz > cMaxZ) cMaxZ = cz;
    }
    const pad = 1e-4;
    nodeF[myIdx * 8] = minX - pad; nodeF[myIdx * 8 + 1] = minY - pad; nodeF[myIdx * 8 + 2] = minZ - pad;
    nodeF[myIdx * 8 + 4] = maxX + pad; nodeF[myIdx * 8 + 5] = maxY + pad; nodeF[myIdx * 8 + 6] = maxZ + pad;

    if (count <= 4) {
      nodeU[myIdx * 8 + 3] = start;
      nodeU[myIdx * 8 + 7] = (count << 1) | 1;
      return myIdx;
    }

    const parentArea = Math.max(1e-12, area(minX, minY, minZ, maxX, maxY, maxZ));
    let bestCost = count; // leaf cost = count
    let bestAxis = -1, bestPos = 0;
    const cMin = [cMinX, cMinY, cMinZ], cMax = [cMaxX, cMaxY, cMaxZ];

    for (let ax = 0; ax < 3; ax++) {
      const span = cMax[ax] - cMin[ax];
      if (span < 1e-6) continue;
      binCount.fill(0);
      for (let b = 0; b < BINS; b++) {
        binMin[3 * b] = binMin[3 * b + 1] = binMin[3 * b + 2] = Infinity;
        binMax[3 * b] = binMax[3 * b + 1] = binMax[3 * b + 2] = -Infinity;
      }
      const scale = BINS / span;
      for (let i = start; i < start + count; i++) {
        const t = order[i];
        const b = Math.min(BINS - 1, Math.floor((cent[3 * t + ax] - cMin[ax]) * scale));
        binCount[b]++;
        if (bMin[3 * t] < binMin[3 * b]) binMin[3 * b] = bMin[3 * t];
        if (bMin[3 * t + 1] < binMin[3 * b + 1]) binMin[3 * b + 1] = bMin[3 * t + 1];
        if (bMin[3 * t + 2] < binMin[3 * b + 2]) binMin[3 * b + 2] = bMin[3 * t + 2];
        if (bMax[3 * t] > binMax[3 * b]) binMax[3 * b] = bMax[3 * t];
        if (bMax[3 * t + 1] > binMax[3 * b + 1]) binMax[3 * b + 1] = bMax[3 * t + 1];
        if (bMax[3 * t + 2] > binMax[3 * b + 2]) binMax[3 * b + 2] = bMax[3 * t + 2];
      }
      let lMinX = Infinity, lMinY = Infinity, lMinZ = Infinity, lMaxX = -Infinity, lMaxY = -Infinity, lMaxZ = -Infinity, lN = 0;
      for (let b = 0; b < BINS - 1; b++) {
        lN += binCount[b];
        if (binCount[b]) {
          if (binMin[3 * b] < lMinX) lMinX = binMin[3 * b]; if (binMin[3 * b + 1] < lMinY) lMinY = binMin[3 * b + 1]; if (binMin[3 * b + 2] < lMinZ) lMinZ = binMin[3 * b + 2];
          if (binMax[3 * b] > lMaxX) lMaxX = binMax[3 * b]; if (binMax[3 * b + 1] > lMaxY) lMaxY = binMax[3 * b + 1]; if (binMax[3 * b + 2] > lMaxZ) lMaxZ = binMax[3 * b + 2];
        }
        leftCnt[b] = lN;
        leftArea[b] = lN ? area(lMinX, lMinY, lMinZ, lMaxX, lMaxY, lMaxZ) : 0;
      }
      let rMinX = Infinity, rMinY = Infinity, rMinZ = Infinity, rMaxX = -Infinity, rMaxY = -Infinity, rMaxZ = -Infinity, rN = 0;
      for (let b = BINS - 1; b > 0; b--) {
        rN += binCount[b];
        if (binCount[b]) {
          if (binMin[3 * b] < rMinX) rMinX = binMin[3 * b]; if (binMin[3 * b + 1] < rMinY) rMinY = binMin[3 * b + 1]; if (binMin[3 * b + 2] < rMinZ) rMinZ = binMin[3 * b + 2];
          if (binMax[3 * b] > rMaxX) rMaxX = binMax[3 * b]; if (binMax[3 * b + 1] > rMaxY) rMaxY = binMax[3 * b + 1]; if (binMax[3 * b + 2] > rMaxZ) rMaxZ = binMax[3 * b + 2];
        }
        const ln = leftCnt[b - 1];
        if (ln === 0 || rN === 0) continue;
        const cost = 0.5 + (leftArea[b - 1] * ln + area(rMinX, rMinY, rMinZ, rMaxX, rMaxY, rMaxZ) * rN) / parentArea;
        if (cost < bestCost) {
          bestCost = cost; bestAxis = ax; bestPos = cMin[ax] + (b / BINS) * span;
        }
      }
    }

    let mid = start;
    if (bestAxis >= 0) {
      let i = start, j = start + count - 1;
      while (i <= j) {
        if (cent[3 * order[i] + bestAxis] < bestPos) i++;
        else { const tmp = order[i]; order[i] = order[j]; order[j] = tmp; j--; }
      }
      mid = i;
    }
    if (mid <= start || mid >= start + count) {
      if (count <= 8) {
        nodeU[myIdx * 8 + 3] = start;
        nodeU[myIdx * 8 + 7] = (count << 1) | 1;
        return myIdx;
      }
      mid = start + (count >> 1);
    }
    const left = build(start, mid - start);
    const right = build(mid, start + count - mid);
    nodeU[myIdx * 8 + 3] = left;
    nodeU[myIdx * 8 + 7] = (right << 1);
    return myIdx;
  }

  build(0, triCount);
  const packedTris = new Float32Array(triCount * 24);
  for (let i = 0; i < triCount; i++) {
    packedTris.set(triData.subarray(order[i] * 24, order[i] * 24 + 24), i * 24);
  }
  return {nodes: new Float32Array(nodeBuf, 0, nodeCount * 8), tris: packedTris, nodeCount, triCount};
}

// ---------- GPU WGSL Kernels ----------

// 1. Extract canonical Frame vertices/indices into flat world-transformed positions (supports both buffer & paged texture!)
function extractMeshWGSL(storage) {
  const tex = storage === 'texture';
  const readHelpers = tex
    ? `fn scalar(t:texture_2d_array<u32>,i:u32)->u32{let d=textureDimensions(t);return textureLoad(t,vec2i(vec2u(i%d.x,(i/d.x)%d.y)),i32(i/(d.x*d.y)),0).x;}
       fn idx(i:u32)->u32{return scalar(indices,i);}
       fn val(i:u32)->f32{return bitcast<f32>(scalar(positions,i));}`
    : `fn idx(i:u32)->u32{return indices[i];}
       fn val(i:u32)->f32{return positions[i];}`;
  return `
struct ExtractCfg { matrix: mat4x4f, counts: vec4u }; // counts: (vertexCount, indexCount, 0, 0)
@group(0) @binding(0) var<uniform> cfg: ExtractCfg;
@group(0) @binding(1) var ${tex ? 'positions: texture_2d_array<u32>' : '<storage,read> positions: array<f32>'};
@group(0) @binding(2) var ${tex ? 'indices: texture_2d_array<u32>' : '<storage,read> indices: array<u32>'};
@group(0) @binding(3) var<storage,read_write> outPos: array<f32>;
@group(0) @binding(4) var<storage,read_write> outIdx: array<u32>;
${readHelpers}
@compute @workgroup_size(64)
fn extractVerts(@builtin(global_invocation_id) gid: vec3u) {
  let v = gid.x;
  if (v >= cfg.counts.x) { return; }
  let p = vec3f(val(3u * v), val(3u * v + 1u), val(3u * v + 2u));
  let w = (cfg.matrix * vec4f(p, 1.0)).xyz;
  outPos[3u * v] = w.x;
  outPos[3u * v + 1u] = w.y;
  outPos[3u * v + 2u] = w.z;
}
@compute @workgroup_size(64)
fn extractIdx(@builtin(global_invocation_id) gid: vec3u) {
  let i = gid.x;
  if (i >= cfg.counts.y) { return; }
  outIdx[i] = idx(i);
}
`;
}

// 2. GPU 3-Axis Ray-Parity Voxelizer for arbitrary Optimize Space / Obstacle meshes
function voxelizeWGSL(storage) {
  const tex = storage === 'texture';
  const readHelpers = tex
    ? `fn scalar(t:texture_2d_array<u32>,i:u32)->u32{let d=textureDimensions(t);return textureLoad(t,vec2i(vec2u(i%d.x,(i/d.x)%d.y)),i32(i/(d.x*d.y)),0).x;}
       fn idx(i:u32)->u32{return scalar(indices,i);}
       fn val(i:u32)->f32{return bitcast<f32>(scalar(positions,i));}`
    : `fn idx(i:u32)->u32{return indices[i];}
       fn val(i:u32)->f32{return positions[i];}`;
  return `
struct VoxCfg { matrix: mat4x4f, originPitch: vec4f, dims: vec4u }; // dims: (nx, ny, nz, triCount)
@group(0) @binding(0) var<uniform> cfg: VoxCfg;
@group(0) @binding(1) var ${tex ? 'positions: texture_2d_array<u32>' : '<storage,read> positions: array<f32>'};
@group(0) @binding(2) var ${tex ? 'indices: texture_2d_array<u32>' : '<storage,read> indices: array<u32>'};
@group(0) @binding(3) var<storage,read_write> parity: array<atomic<u32>>;
${readHelpers}
fn loadV(vi: u32) -> vec3f {
  let p = vec3f(val(3u * vi), val(3u * vi + 1u), val(3u * vi + 2u));
  return ((cfg.matrix * vec4f(p, 1.0)).xyz - cfg.originPitch.xyz) / cfg.originPitch.w;
}
fn edgeFn(ax: f32, ay: f32, bx: f32, by: f32, px: f32, py: f32) -> f32 {
  return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}
@compute @workgroup_size(64)
fn voxelize(@builtin(global_invocation_id) gid: vec3u) {
  let t = gid.x;
  if (t >= cfg.dims.w) { return; }
  let a = loadV(idx(3u * t));
  let b = loadV(idx(3u * t + 1u));
  let c = loadV(idx(3u * t + 2u));
  let nx = i32(cfg.dims.x); let ny = i32(cfg.dims.y); let nz = i32(cfg.dims.z);
  // Cast +Z parity rays through cell centers (x + 0.5, y + 0.5)
  let areaZ = edgeFn(a.x, a.y, b.x, b.y, c.x, c.y);
  if (abs(areaZ) > 1e-8) {
    let x0 = max(0, i32(floor(min(a.x, min(b.x, c.x)) - 0.5)));
    let x1 = min(nx - 1, i32(ceil(max(a.x, max(b.x, c.x)) + 0.5)));
    let y0 = max(0, i32(floor(min(a.y, min(b.y, c.y)) - 0.5)));
    let y1 = min(ny - 1, i32(ceil(max(a.y, max(b.y, c.y)) + 0.5)));
    for (var y = y0; y <= y1; y++) {
      let py = f32(y) + 0.50031;
      for (var x = x0; x <= x1; x++) {
        let px = f32(x) + 0.50017;
        let w0 = edgeFn(b.x, b.y, c.x, c.y, px, py) / areaZ;
        let w1 = edgeFn(c.x, c.y, a.x, a.y, px, py) / areaZ;
        let w2 = 1.0 - w0 - w1;
        if (w0 >= 0.0 && w1 >= 0.0 && w2 >= 0.0) {
          let zHit = w0 * a.z + w1 * b.z + w2 * c.z;
          let zStart = max(0, i32(ceil(zHit - 0.5)));
          for (var z = zStart; z < nz; z++) {
            atomicXor(&parity[u32(x + nx * (y + ny * z))], 1u);
          }
        }
      }
    }
  }
}
`;
}

// 3. Direct Non-Sequential GPU Ray Tracer (BVH2 + Smooth Normals + Media Stack + Exact Conservation)
const RAYTRACE_WGSL = `
struct RtCfg {
  counts: vec4u,   // x=totalRays, y=maxBounces, z=nodeCount, w=visRayCap
  dims: vec4u,     // x=sourceCount, y=targetCount, z=matCount, w=targetRes
  offsets: vec4u,  // x=targetOff(vec4), y=matOff(vec4), z=maskOff(vec4), w=ledgerOff(u32)
  scales: vec4f,   // x=wattScale, y=specBinsOff(vec4), z=specHistOff(u32), w=seedOffset
};
@group(0) @binding(0) var<uniform> cfg: RtCfg;
@group(0) @binding(1) var<storage, read> bvhNodes: array<vec4f>;
@group(0) @binding(2) var<storage, read> bvhTris: array<vec4f>;
@group(0) @binding(3) var<storage, read> sceneBlob: array<vec4f>;
@group(0) @binding(4) var<storage, read_write> accum: array<atomic<u32>>;
@group(0) @binding(5) var<storage, read_write> visSegs: array<vec4f>;

// SceneBlob layout (all vec4f):
// Sources (5 vec4f each, at offset 0):
//   [0]: origin.xyz, powerW
//   [1]: axisX.xyz (half-width vector, length=50*sx), distKind (0=Lamb, 1=Cone, 2=Coll)
//   [2]: axisY.xyz (half-height vector), cosCone
//   [3]: axisZ.xyz (unit forward), rayStart
//   [4]: rayCount, specBinStart, specBinCount, 0
// Targets (5 vec4f each, at cfg.offsets.x):
//   [0]: origin.xyz, hasMask (0 or 1)
//   [1]: invU.xyz (maps delta to [-1,1]), goalKind
//   [2]: invV.xyz (maps delta to [-1,1]), maskSize
//   [3]: normal.xyz, maskDataOffset (in floats inside sceneBlob -> vec4 index * 4)
//   [4]: accumOffsetU32, pixelAreaM2, cutoffFrac, spotR
// Materials (2 vec4f each, at cfg.offsets.y):
//   [0]: kind (0=diel, 1=mirror, 2=blocker), A, B, alphaPerMm
//   [1]: reflectance, coating, roughness, priority
// SpecBins (1 vec4f each, at u32(cfg.scales.y)):
//   [0]: wavelengthNm, weight, cdfEnd, rgbPacked

fn hashU32(xIn: u32) -> u32 {
  var x = xIn;
  x ^= x >> 16u;
  x *= 0x7feb352du;
  x ^= x >> 15u;
  x *= 0x846ca68bu;
  x ^= x >> 16u;
  return x;
}
fn randF(state: ptr<function, u32>) -> f32 {
  *state = hashU32(*state + 0x9e3779b9u);
  return f32(*state & 0x00ffffffu) / 16777216.0;
}
fn r2Seq(i: u32) -> vec2f {
  let fi = f32(i + 1u);
  return vec2f(fract(0.5 + 0.7548776662 * fi), fract(0.5 + 0.5698402910 * fi));
}
fn waveRGB(nm: f32) -> vec3f {
  var c = vec3f(0.0);
  if (nm >= 380.0 && nm < 440.0) { c = vec3f(-(nm - 440.0) / 60.0, 0.0, 1.0); }
  else if (nm >= 440.0 && nm < 490.0) { c = vec3f(0.0, (nm - 440.0) / 50.0, 1.0); }
  else if (nm >= 490.0 && nm < 510.0) { c = vec3f(0.0, 1.0, -(nm - 510.0) / 20.0); }
  else if (nm >= 510.0 && nm < 580.0) { c = vec3f((nm - 510.0) / 70.0, 1.0, 0.0); }
  else if (nm >= 580.0 && nm < 645.0) { c = vec3f(1.0, -(nm - 645.0) / 65.0, 0.0); }
  else if (nm >= 645.0 && nm <= 780.0) { c = vec3f(1.0, 0.0, 0.0); }
  else if (nm < 380.0) { c = vec3f(0.55, 0.0, 0.9); }
  else { c = vec3f(0.75, 0.12, 0.12); }
  var f = 1.0;
  if (nm >= 380.0 && nm < 420.0) { f = 0.3 + 0.7 * (nm - 380.0) / 40.0; }
  else if (nm > 700.0 && nm <= 780.0) { f = 0.3 + 0.7 * (780.0 - nm) / 80.0; }
  return clamp(c * f, vec3f(0.0), vec3f(1.0));
}

fn matIOR(matId: u32, nm: f32) -> f32 {
  let m0 = sceneBlob[cfg.offsets.y + matId * 2u];
  if (u32(m0.x + 0.5) != 0u) { return 1.0; }
  let um = clamp(nm, 200.0, 2000.0) * 0.001;
  return max(1.0, m0.y + m0.z / (um * um));
}

fn sampleMaskWeight(tIdx: u32, u: f32, v: f32) -> f32 {
  let base = cfg.offsets.x + tIdx * 5u;
  let t0 = sceneBlob[base];
  let t2 = sceneBlob[base + 2u];
  let t3 = sceneBlob[base + 3u];
  if (t0.w < 0.5) { return 1.0; }
  let ms = u32(t2.w + 0.5);
  let ix = min(ms - 1u, u32(clamp((u * 0.5 + 0.5) * f32(ms), 0.0, f32(ms - 1u))));
  let iy = min(ms - 1u, u32(clamp((v * 0.5 + 0.5) * f32(ms), 0.0, f32(ms - 1u))));
  let flat = u32(t3.w + 0.5) + iy * ms + ix;
  let vec = sceneBlob[cfg.offsets.z + (flat >> 2u)];
  let comp = flat & 3u;
  if (comp == 0u) { return vec.x; }
  if (comp == 1u) { return vec.y; }
  if (comp == 2u) { return vec.z; }
  return vec.w;
}

struct Hit {
  t: f32,
  triIdx: u32,
  u: f32,
  v: f32,
  hitType: u32, // 0=none, 1=mesh, 2=target
  targetIdx: u32,
  tu: f32,
  tv: f32,
};

fn intersectAABB(ro: vec3f, invD: vec3f, bmin: vec3f, bmax: vec3f, tMax: f32) -> f32 {
  let t0 = (bmin - ro) * invD;
  let t1 = (bmax - ro) * invD;
  let tmin = max(max(min(t0.x, t1.x), min(t0.y, t1.y)), max(min(t0.z, t1.z), 1e-4));
  let tmax = min(min(max(t0.x, t1.x), max(t0.y, t1.y)), min(max(t0.z, t1.z), tMax));
  return select(1e30, tmin, tmax >= tmin);
}

fn traceClosest(ro: vec3f, rd: vec3f) -> Hit {
  var best: Hit;
  best.t = 1e29;
  best.hitType = 0u;
  let invD = vec3f(
    select(1.0 / rd.x, 1e20, abs(rd.x) < 1e-12),
    select(1.0 / rd.y, 1e20, abs(rd.y) < 1e-12),
    select(1.0 / rd.z, 1e20, abs(rd.z) < 1e-12)
  );
  // 1. BVH traversal over all optical/blocker/avoid meshes
  if (cfg.counts.z > 0u) {
    var stack: array<u32, 32>;
    var sp = 0u;
    stack[0] = 0u;
    sp = 1u;
    while (sp > 0u) {
      sp -= 1u;
      let ni = stack[sp];
      let n0 = bvhNodes[ni * 2u];
      let n1 = bvhNodes[ni * 2u + 1u];
      if (intersectAABB(ro, invD, n0.xyz, n1.xyz, best.t) >= best.t) { continue; }
      let w1 = bitcast<u32>(n0.w);
      let w2 = bitcast<u32>(n1.w);
      if ((w2 & 1u) != 0u) {
        let count = w2 >> 1u;
        for (var i = 0u; i < count; i++) {
          let ti = w1 + i;
          let base = ti * 6u;
          let v0 = bvhTris[base].xyz;
          let e1 = bvhTris[base + 1u].xyz;
          let e2 = bvhTris[base + 2u].xyz;
          let pvec = cross(rd, e2);
          let det = dot(e1, pvec);
          if (abs(det) < 1e-10) { continue; }
          let invDet = 1.0 / det;
          let tvec = ro - v0;
          let u = dot(tvec, pvec) * invDet;
          if (u < -1e-6 || u > 1.000001) { continue; }
          let qvec = cross(tvec, e1);
          let v = dot(rd, qvec) * invDet;
          if (v < -1e-6 || u + v > 1.000001) { continue; }
          let t = dot(e2, qvec) * invDet;
          if (t > 1e-4 && t < best.t) {
            best.t = t;
            best.triIdx = ti;
            best.u = clamp(u, 0.0, 1.0);
            best.v = clamp(v, 0.0, 1.0 - best.u);
            best.hitType = 1u;
          }
        }
      } else {
        let left = w1;
        let right = w2 >> 1u;
        let dl = intersectAABB(ro, invD, bvhNodes[left * 2u].xyz, bvhNodes[left * 2u + 1u].xyz, best.t);
        let dr = intersectAABB(ro, invD, bvhNodes[right * 2u].xyz, bvhNodes[right * 2u + 1u].xyz, best.t);
        if (dl < dr) {
          if (dr < best.t && sp < 31u) { stack[sp] = right; sp += 1u; }
          if (dl < best.t && sp < 31u) { stack[sp] = left; sp += 1u; }
        } else {
          if (dl < best.t && sp < 31u) { stack[sp] = left; sp += 1u; }
          if (dr < best.t && sp < 31u) { stack[sp] = right; sp += 1u; }
        }
      }
    }
  }
  // 2. Analytic intersection against all Target planes (non-double-counted closest hit)
  for (var ti = 0u; ti < cfg.dims.y; ti++) {
    let base = cfg.offsets.x + ti * 5u;
    let orig = sceneBlob[base].xyz;
    let invU = sceneBlob[base + 1u].xyz;
    let invV = sceneBlob[base + 2u].xyz;
    let norm = sceneBlob[base + 3u].xyz;
    let denom = dot(rd, norm);
    if (abs(denom) < 1e-7) { continue; }
    let t = dot(orig - ro, norm) / denom;
    if (t > 1e-4 && t < best.t) {
      let delta = (ro + rd * t) - orig;
      let tu = dot(delta, invU);
      let tv = dot(delta, invV);
      if (abs(tu) <= 1.0 && abs(tv) <= 1.0) {
        best.t = t;
        best.hitType = 2u;
        best.targetIdx = ti;
        best.tu = tu;
        best.tv = tv;
      }
    }
  }
  return best;
}

fn perturbNormal(n: vec3f, rough: f32, rng: ptr<function, u32>) -> vec3f {
  if (rough <= 1e-4) { return n; }
  let r1 = randF(rng);
  let r2 = randF(rng);
  let alpha = rough * rough;
  let phi = 6.2831853 * r1;
  let cosTheta = sqrt(clamp((1.0 - r2) / (1.0 + (alpha * alpha - 1.0) * r2), 0.0, 1.0));
  let sinTheta = sqrt(max(0.0, 1.0 - cosTheta * cosTheta));
  let up = select(vec3f(1.0, 0.0, 0.0), vec3f(0.0, 1.0, 0.0), abs(n.y) < 0.9);
  let t1 = normalize(cross(up, n));
  let t2 = cross(n, t1);
  return normalize(t1 * (cos(phi) * sinTheta) + t2 * (sin(phi) * sinTheta) + n * cosTheta);
}

struct RayItem {
  ro: vec3f,
  rd: vec3f,
  uPower: u32,
  depth: u32,
  medMat: u32, // 0xffffffff = air
  medPrio: u32,
  medPrevMat: u32,
  medPrevPrio: u32,
};

@compute @workgroup_size(64)
fn traceRays(@builtin(global_invocation_id) gid: vec3u) {
  let rid = gid.x;
  if (rid >= cfg.counts.x) { return; }

  // Locate owning source
  var srcIdx = 0u;
  var localRay = 0u;
  var foundSrc = false;
  for (var si = 0u; si < cfg.dims.x; si++) {
    let s4 = sceneBlob[si * 5u + 4u];
    let rStart = u32(sceneBlob[si * 5u + 3u].w + 0.5);
    let rCount = u32(s4.x + 0.5);
    if (rid >= rStart && rid < rStart + rCount) {
      srcIdx = si;
      localRay = rid - rStart;
      foundSrc = true;
      break;
    }
  }
  if (!foundSrc) { return; }

  let s0 = sceneBlob[srcIdx * 5u];
  let s1 = sceneBlob[srcIdx * 5u + 1u];
  let s2 = sceneBlob[srcIdx * 5u + 2u];
  let s3 = sceneBlob[srcIdx * 5u + 3u];
  let s4 = sceneBlob[srcIdx * 5u + 4u];
  let rCount = max(1u, u32(s4.x + 0.5));
  let powerRay = s0.w / f32(rCount);
  let uInit = u32(round(powerRay * cfg.scales.x));
  let ledgerBase = cfg.offsets.w + srcIdx * 6u;
  atomicAdd(&accum[ledgerBase + 5u], uInit); // exact emitted quanta!
  if (uInit == 0u) { return; }

  var rng = hashU32(rid * 747796405u + u32(cfg.scales.w) * 2891336453u + 12345u);
  let binStart = u32(s4.y + 0.5);
  let binCount = max(1u, u32(s4.z + 0.5));
  // Stratified wavelength selection
  let specU = fract((f32(localRay) + 0.5) / f32(rCount) * f32(binCount) + randF(&rng) * 0.001);
  var binIdx = binStart;
  for (var bi = 0u; bi < binCount; bi++) {
    let bVec = sceneBlob[u32(cfg.scales.y) + binStart + bi];
    binIdx = binStart + bi;
    if (specU <= bVec.z) { break; }
  }
  let nm = sceneBlob[u32(cfg.scales.y) + binIdx].x;
  let rgb = waveRGB(nm);
  let specHistBase = u32(cfg.scales.z);

  // Stratified quasi-Monte-Carlo emission over area & solid angle
  let uv = r2Seq(localRay) * 2.0 - vec2f(1.0);
  let startPos = s0.xyz + s1.xyz * uv.x + s2.xyz * uv.y;
  let dirU = vec2f(randF(&rng), randF(&rng));
  let axX = normalize(s1.xyz);
  let axY = normalize(s2.xyz);
  let axZ = normalize(s3.xyz);
  let distKind = u32(s1.w + 0.5);
  var startDir = axZ;
  if (distKind == 0u) {
    // Cosine-weighted Lambertian hemisphere
    let r = sqrt(dirU.x);
    let phi = 6.2831853 * dirU.y;
    let z = sqrt(max(0.0, 1.0 - dirU.x));
    startDir = normalize(axX * (r * cos(phi)) + axY * (r * sin(phi)) + axZ * z);
  } else if (distKind == 1u) {
    // Uniform solid-angle cone
    let cosMax = s2.w;
    let cosT = 1.0 - dirU.x * (1.0 - cosMax);
    let sinT = sqrt(max(0.0, 1.0 - cosT * cosT));
    let phi = 6.2831853 * dirU.y;
    startDir = normalize(axX * (sinT * cos(phi)) + axY * (sinT * sin(phi)) + axZ * cosT);
  }

  let recordVis = rid < cfg.counts.w;
  let segStride = cfg.counts.y + 1u;
  var segWritten = 0u;

  var queue: array<RayItem, 4>;
  var qLen = 1u;
  queue[0] = RayItem(startPos, startDir, uInit, 0u, 0xffffffffu, 0u, 0xffffffffu, 0u);

  var uUseful = 0u;
  var uUnwanted = 0u;
  var uAbsorbed = 0u;
  var uEscaped = 0u;
  var uUnresolved = 0u;

  while (qLen > 0u) {
    qLen -= 1u;
    var item = queue[qLen];
    let isPrimary = qLen == 0u;

    loop {
      if (item.uPower == 0u) { break; }
      if (item.depth >= cfg.counts.y) {
        uUnresolved += item.uPower;
        break;
      }

      let hit = traceClosest(item.ro, item.rd);
      if (hit.hitType == 0u) {
        if (recordVis && isPrimary && segWritten < segStride) {
          let endPt = item.ro + item.rd * 160.0;
          let sIdx = (rid * segStride + segWritten) * 2u;
          visSegs[sIdx] = vec4f(item.ro, nm);
          visSegs[sIdx + 1u] = vec4f(endPt, 3.0); // status 3 = escaped
          segWritten += 1u;
        }
        uEscaped += item.uPower;
        break;
      }

      let hitPos = item.ro + item.rd * hit.t;

      // Beer-Lambert volumetric attenuation inside current dielectric medium
      if (item.medMat != 0xffffffffu) {
        let curM0 = sceneBlob[cfg.offsets.y + item.medMat * 2u];
        if (curM0.w > 0.0) {
          let atten = exp(-curM0.w * hit.t);
          let uKeep = u32(round(f32(item.uPower) * atten));
          uAbsorbed += item.uPower - uKeep;
          item.uPower = uKeep;
          if (item.uPower == 0u) { break; }
        }
      }

      if (hit.hitType == 2u) {
        // Target plane hit -> deposit power, RGB & check goal mask
        let tBase = cfg.offsets.x + hit.targetIdx * 5u;
        let t4 = sceneBlob[tBase + 4u];
        let tRes = cfg.dims.w;
        let px = min(tRes - 1u, u32(clamp((hit.tu * 0.5 + 0.5) * f32(tRes), 0.0, f32(tRes - 1u))));
        let py = min(tRes - 1u, u32(clamp((hit.tv * 0.5 + 0.5) * f32(tRes), 0.0, f32(tRes - 1u))));
        let cellOff = u32(t4.x + 0.5) + (py * tRes + px) * 4u;
        atomicAdd(&accum[cellOff], item.uPower);
        atomicAdd(&accum[cellOff + 1u], u32(round(f32(item.uPower) * rgb.r)));
        atomicAdd(&accum[cellOff + 2u], u32(round(f32(item.uPower) * rgb.g)));
        atomicAdd(&accum[cellOff + 3u], u32(round(f32(item.uPower) * rgb.b)));

        let mw = sampleMaskWeight(hit.targetIdx, hit.tu, hit.tv);
        let isUseful = mw > 0.05;
        if (isUseful) {
          uUseful += item.uPower;
          atomicAdd(&accum[specHistBase + binIdx * 2u], item.uPower);
        } else {
          uUnwanted += item.uPower;
        }
        if (recordVis && isPrimary && segWritten < segStride) {
          let sIdx = (rid * segStride + segWritten) * 2u;
          visSegs[sIdx] = vec4f(item.ro, nm);
          visSegs[sIdx + 1u] = vec4f(hitPos, select(2.0, 1.0, isUseful)); // 1=useful, 2=unwanted
          segWritten += 1u;
        }
        break;
      }

      // Mesh hit
      let tBase = hit.triIdx * 6u;
      let matId = bitcast<u32>(bvhTris[tBase].w);
      let triFlags = bitcast<u32>(bvhTris[tBase + 1u].w);
      let triPrio = bitcast<u32>(bvhTris[tBase + 2u].w);
      let e1 = bvhTris[tBase + 1u].xyz;
      let e2 = bvhTris[tBase + 2u].xyz;
      let geoN = normalize(cross(e1, e2));
      let n0 = bvhTris[tBase + 3u].xyz;
      let n1 = bvhTris[tBase + 4u].xyz;
      let n2 = bvhTris[tBase + 5u].xyz;
      var shN = normalize(n0 * (1.0 - hit.u - hit.v) + n1 * hit.u + n2 * hit.v);
      if (dot(shN, geoN) < 0.0) { shN = -shN; }

      let entering = dot(item.rd, geoN) < 0.0;
      let outGeoN = select(-geoN, geoN, entering);
      var faceN = select(-shN, shN, entering);
      if (dot(item.rd, faceN) >= -1e-4) { faceN = outGeoN; }

      if (recordVis && isPrimary && segWritten < segStride) {
        let sIdx = (rid * segStride + segWritten) * 2u;
        visSegs[sIdx] = vec4f(item.ro, nm);
        visSegs[sIdx + 1u] = vec4f(hitPos, select(4.0, 2.0, (triFlags & 1u) != 0u)); // 2=avoid, 4=internal/bounce
        segWritten += 1u;
      }

      // Avoid surface flag (bit 0) -> unwanted power, terminate
      if ((triFlags & 1u) != 0u) {
        uUnwanted += item.uPower;
        break;
      }

      let m0 = sceneBlob[cfg.offsets.y + matId * 2u];
      let m1 = sceneBlob[cfg.offsets.y + matId * 2u + 1u];
      let matKind = u32(m0.x + 0.5);
      let rough = m1.z;

      if (matKind == 2u) {
        // Blocker / Absorber
        let rFrac = m1.x;
        let uRefl = u32(round(f32(item.uPower) * rFrac));
        uAbsorbed += item.uPower - uRefl;
        if (uRefl == 0u) { break; }
        item.uPower = uRefl;
        // Diffuse Lambertian stray bounce for anodized blocker
        let b1 = randF(&rng); let b2 = randF(&rng);
        let rr = sqrt(b1); let phi = 6.2831853 * b2; let zz = sqrt(max(0.0, 1.0 - b1));
        let up = select(vec3f(1.0, 0.0, 0.0), vec3f(0.0, 1.0, 0.0), abs(faceN.y) < 0.9);
        let t1 = normalize(cross(up, faceN)); let t2 = cross(faceN, t1);
        item.rd = normalize(t1 * (rr * cos(phi)) + t2 * (rr * sin(phi)) + faceN * zz);
        item.ro = hitPos + outGeoN * 2e-3;
        item.depth += 1u;
        continue;
      }

      if (matKind == 1u) {
        // Mirror
        let rFrac = m1.x;
        let uRefl = u32(round(f32(item.uPower) * rFrac));
        uAbsorbed += item.uPower - uRefl;
        if (uRefl == 0u) { break; }
        let mN = perturbNormal(faceN, rough, &rng);
        var rDir = reflect(item.rd, mN);
        if (dot(rDir, outGeoN) <= 1e-4) { rDir = reflect(item.rd, outGeoN); }
        item.uPower = uRefl;
        item.rd = normalize(rDir);
        item.ro = hitPos + outGeoN * 2e-3;
        item.depth += 1u;
        continue;
      }

      // Dielectric interface with 2-level priority media stack (handles cemented doublets & nested media)
      let nCur = select(1.0, matIOR(item.medMat, nm), item.medMat != 0xffffffffu);
      var nextMat = item.medMat;
      var nextPrio = item.medPrio;
      var nextPrevMat = item.medPrevMat;
      var nextPrevPrio = item.medPrevPrio;
      if (entering) {
        if (item.medMat == 0xffffffffu || triPrio >= item.medPrio) {
          nextPrevMat = item.medMat;
          nextPrevPrio = item.medPrio;
          nextMat = matId;
          nextPrio = triPrio;
        }
      } else {
        if (item.medMat == matId) {
          nextMat = item.medPrevMat;
          nextPrio = item.medPrevPrio;
          nextPrevMat = 0xffffffffu;
          nextPrevPrio = 0u;
        }
      }
      let nNext = select(1.0, matIOR(nextMat, nm), nextMat != 0xffffffffu);
      let mN = perturbNormal(faceN, rough, &rng);
      var cosI = -dot(item.rd, mN);
      var useN = mN;
      if (cosI <= 1e-5) { useN = faceN; cosI = max(1e-5, -dot(item.rd, faceN)); }
      let eta = nCur / nNext;
      let sin2T = eta * eta * max(0.0, 1.0 - cosI * cosI);
      var rDir = reflect(item.rd, useN);
      if (dot(rDir, outGeoN) <= 1e-4) { rDir = reflect(item.rd, outGeoN); }
      rDir = normalize(rDir);

      if (sin2T >= 1.0 - 1e-7) {
        // Total Internal Reflection (TIR) - 100% power reflected!
        item.ro = hitPos + outGeoN * 2e-3;
        item.rd = rDir;
        item.depth += 1u;
        continue;
      }

      let cosT = sqrt(max(0.0, 1.0 - sin2T));
      let rs = (nCur * cosI - nNext * cosT) / (nCur * cosI + nNext * cosT);
      let rp = (nCur * cosT - nNext * cosI) / (nCur * cosT + nNext * cosI);
      var R = clamp(0.5 * (rs * rs + rp * rp), 0.0, 1.0);
      let coat = u32(m1.y + 0.5);
      if (coat == 1u) {
        let nc = 1.38;
        let r01 = (nCur - nc) / (nCur + nc);
        let r12 = (nc - nNext) / (nc + nNext);
        let phi = 3.14159265 * (550.0 / clamp(nm, 200.0, 2000.0)) * sqrt(max(0.01, 1.0 - (nCur / nc) * (nCur / nc) * max(0.0, 1.0 - cosI * cosI)));
        let cp = cos(phi);
        let rAr = (r01 * r01 + r12 * r12 + 2.0 * r01 * r12 * cp) / (1.0 + r01 * r01 * r12 * r12 + 2.0 * r01 * r12 * cp);
        R = min(R, clamp(rAr + (1.0 - cosI) * (1.0 - cosI) * R * 0.5, 0.0, 1.0));
      } else if (coat == 2u) {
        R = min(R, 0.005);
      } else if (coat == 3u) {
        R = 0.5;
      }

      var tDir = normalize(eta * item.rd + (eta * cosI - cosT) * useN);
      if (dot(tDir, outGeoN) >= -1e-4) {
        tDir = normalize(eta * item.rd + (eta * max(1e-5, -dot(item.rd, outGeoN)) - cosT) * outGeoN);
      }

      let uRefl = u32(round(f32(item.uPower) * R));
      let uTrans = item.uPower - uRefl;

      // Follow higher-power branch on primary path; queue secondary branch if significant
      if (uTrans >= uRefl) {
        if (uRefl > 0u) {
          if (qLen < 4u && item.depth + 1u < cfg.counts.y) {
            queue[qLen] = RayItem(hitPos + outGeoN * 2e-3, rDir, uRefl, item.depth + 1u, item.medMat, item.medPrio, item.medPrevMat, item.medPrevPrio);
            qLen += 1u;
          } else {
            uUnresolved += uRefl;
          }
        }
        item.uPower = uTrans;
        item.ro = hitPos - outGeoN * 2e-3;
        item.rd = tDir;
        item.medMat = nextMat;
        item.medPrio = nextPrio;
        item.medPrevMat = nextPrevMat;
        item.medPrevPrio = nextPrevPrio;
        item.depth += 1u;
      } else {
        if (uTrans > 0u) {
          if (qLen < 4u && item.depth + 1u < cfg.counts.y) {
            queue[qLen] = RayItem(hitPos - outGeoN * 2e-3, tDir, uTrans, item.depth + 1u, nextMat, nextPrio, nextPrevMat, nextPrevPrio);
            qLen += 1u;
          } else {
            uUnresolved += uTrans;
          }
        }
        item.uPower = uRefl;
        item.ro = hitPos + outGeoN * 2e-3;
        item.rd = rDir;
        item.depth += 1u;
      }
    }
  }

  // Exact conserved deposition into per-source 5-channel ledger
  if (uUseful > 0u)     { atomicAdd(&accum[ledgerBase + 0u], uUseful); }
  if (uUnwanted > 0u)   { atomicAdd(&accum[ledgerBase + 1u], uUnwanted); }
  if (uAbsorbed > 0u)   { atomicAdd(&accum[ledgerBase + 2u], uAbsorbed); }
  if (uEscaped > 0u)    { atomicAdd(&accum[ledgerBase + 3u], uEscaped); }
  if (uUnresolved > 0u) { atomicAdd(&accum[ledgerBase + 4u], uUnresolved); }
  atomicAdd(&accum[specHistBase + binIdx * 2u + 1u], uInit);
}
`;

// 4. Differentiable 3D Tricubic B-Spline SDF Forward + Exact Reverse-Mode Adjoint Kernel
const OPT_SDF_ADJOINT_WGSL = `
struct OptCfg {
  dims: vec4u,       // x=nx, y=ny, z=nz, w=rayCount
  boxOrigin: vec4f,  // xyz=boxMin, w=pitchMm
  optMat: vec4f,     // x=ior, y=isMirror (0 or 1), z=maxBounces, w=gradScale
  targetInfo: vec4f, // x=targetOff(vec4), y=targetCount, z=bvhNodeCount, w=bvhTriOff(vec4)
  lossCfg: vec4f,    // x=targetScale, y=missWeight, z=avoidWeight, w=bvhNodeOff(vec4)
};
@group(0) @binding(0) var<uniform> cfg: OptCfg;
@group(0) @binding(1) var<storage, read> sdfGrid: array<f32>;
@group(0) @binding(2) var<storage, read> rayGoals: array<vec4f>;   // 3 vec4f/ray: (ro, weight), (rd, nm), (goalPt, targetIdx)
@group(0) @binding(3) var<storage, read> fixedBlob: array<vec4f>;  // targets (4 vec4f each) + fixed BVH nodes + fixed BVH tris
@group(0) @binding(4) var<storage, read_write> gradAccum: array<atomic<i32>>; // nx*ny*nz + 4 stats ints at end
@group(0) @binding(5) var<storage, read_write> rayHits: array<vec4f>; // (u, v, status, loss) per ray for OT matching

fn bsplineW(t: f32) -> vec4f {
  let om = 1.0 - t; let t2 = t * t; let t3 = t2 * t;
  return vec4f((om * om * om) / 6.0, (3.0 * t3 - 6.0 * t2 + 4.0) / 6.0, (-3.0 * t3 + 3.0 * t2 + 3.0 * t + 1.0) / 6.0, t3 / 6.0);
}
fn bsplineD(t: f32) -> vec4f {
  let om = 1.0 - t; let t2 = t * t;
  return vec4f(-0.5 * om * om, 1.5 * t2 - 2.0 * t, -1.5 * t2 + t + 0.5, 0.5 * t2);
}

struct SdfSample { val: f32, grad: vec3f };

fn evalSdfGrid(uIn: vec3f) -> SdfSample {
  let nx = cfg.dims.x; let ny = cfg.dims.y; let nz = cfg.dims.z;
  let u = clamp(uIn, vec3f(1.001), vec3f(f32(nx) - 2.001, f32(ny) - 2.001, f32(nz) - 2.001));
  let iv = vec3u(u32(floor(u.x)), u32(floor(u.y)), u32(floor(u.z)));
  let f = u - vec3f(f32(iv.x), f32(iv.y), f32(iv.z));
  let wx = bsplineW(f.x); let wy = bsplineW(f.y); let wz = bsplineW(f.z);
  let dx = bsplineD(f.x); let dy = bsplineD(f.y); let dz = bsplineD(f.z);
  var val = 0.0;
  var g = vec3f(0.0);
  for (var c = 0u; c < 4u; c++) {
    let zBase = (iv.z - 1u + c) * ny;
    let wzc = wz[c]; let dzc = dz[c];
    for (var b = 0u; b < 4u; b++) {
      let yzBase = (zBase + (iv.y - 1u + b)) * nx;
      let wyb = wy[b]; let dyb = dy[b];
      let wyz = wyb * wzc; let dyz = dyb * wzc; let wydz = wyb * dzc;
      for (var a = 0u; a < 4u; a++) {
        let v = sdfGrid[yzBase + (iv.x - 1u + a)];
        let wxa = wx[a]; let dxa = dx[a];
        val += v * wxa * wyz;
        g.x += v * dxa * wyz;
        g.y += v * wxa * dyz;
        g.z += v * wxa * wydz;
      }
    }
  }
  return SdfSample(val, g);
}

fn scatterSdfGrad(uIn: vec3f, dVal: f32, dGradVoxel: vec3f) {
  let nx = cfg.dims.x; let ny = cfg.dims.y; let nz = cfg.dims.z;
  let u = clamp(uIn, vec3f(1.001), vec3f(f32(nx) - 2.001, f32(ny) - 2.001, f32(nz) - 2.001));
  let iv = vec3u(u32(floor(u.x)), u32(floor(u.y)), u32(floor(u.z)));
  let f = u - vec3f(f32(iv.x), f32(iv.y), f32(iv.z));
  let wx = bsplineW(f.x); let wy = bsplineW(f.y); let wz = bsplineW(f.z);
  let dx = bsplineD(f.x); let dy = bsplineD(f.y); let dz = bsplineD(f.z);
  let scale = cfg.optMat.w;
  for (var c = 0u; c < 4u; c++) {
    let zBase = (iv.z - 1u + c) * ny;
    let wzc = wz[c]; let dzc = dz[c];
    for (var b = 0u; b < 4u; b++) {
      let yzBase = (zBase + (iv.y - 1u + b)) * nx;
      let wyb = wy[b]; let dyb = dy[b];
      let wyz = wyb * wzc; let dyz = dyb * wzc; let wydz = wyb * dzc;
      for (var a = 0u; a < 4u; a++) {
        let wxa = wx[a]; let dxa = dx[a];
        let contrib = dVal * wxa * wyz + dGradVoxel.x * dxa * wyz + dGradVoxel.y * wxa * dyz + dGradVoxel.z * wxa * wydz;
        let q = i32(round(clamp(contrib, -2.5, 2.5) * scale));
        if (q != 0) {
          atomicAdd(&gradAccum[yzBase + (iv.x - 1u + a)], q);
        }
      }
    }
  }
}

fn intersectBox(ro: vec3f, rd: vec3f, bmin: vec3f, bmax: vec3f) -> vec2f {
  let inv = vec3f(
    select(1.0 / rd.x, 1e20, abs(rd.x) < 1e-12),
    select(1.0 / rd.y, 1e20, abs(rd.y) < 1e-12),
    select(1.0 / rd.z, 1e20, abs(rd.z) < 1e-12)
  );
  let t0 = (bmin - ro) * inv;
  let t1 = (bmax - ro) * inv;
  let tNear = max(max(min(t0.x, t1.x), min(t0.y, t1.y)), min(t0.z, t1.z));
  let tFar  = min(min(max(t0.x, t1.x), max(t0.y, t1.y)), max(t0.z, t1.z));
  return vec2f(tNear, tFar);
}

// Trace fixed blockers/avoid BVH inside fixedBlob
struct FixedHit { t: f32, flags: u32, hitPos: vec3f };
fn traceFixed(ro: vec3f, rd: vec3f, tMax: f32) -> FixedHit {
  var best = FixedHit(tMax, 0u, vec3f(0.0));
  let nCount = u32(cfg.targetInfo.z + 0.5);
  if (nCount == 0u) { return best; }
  let nodeOff = u32(cfg.lossCfg.w + 0.5);
  let triOff = u32(cfg.targetInfo.w + 0.5);
  let inv = vec3f(
    select(1.0 / rd.x, 1e20, abs(rd.x) < 1e-12),
    select(1.0 / rd.y, 1e20, abs(rd.y) < 1e-12),
    select(1.0 / rd.z, 1e20, abs(rd.z) < 1e-12)
  );
  var stack: array<u32, 24>;
  var sp = 1u; stack[0] = 0u;
  while (sp > 0u) {
    sp -= 1u;
    let ni = stack[sp];
    let n0 = fixedBlob[nodeOff + ni * 2u];
    let n1 = fixedBlob[nodeOff + ni * 2u + 1u];
    let ta = (n0.xyz - ro) * inv; let tb = (n1.xyz - ro) * inv;
    let tn = max(max(min(ta.x, tb.x), min(ta.y, tb.y)), max(min(ta.z, tb.z), 1e-3));
    let tf = min(min(max(ta.x, tb.x), max(ta.y, tb.y)), min(max(ta.z, tb.z), best.t));
    if (tf < tn) { continue; }
    let w1 = bitcast<u32>(n0.w);
    let w2 = bitcast<u32>(n1.w);
    if ((w2 & 1u) != 0u) {
      let cnt = w2 >> 1u;
      for (var i = 0u; i < cnt; i++) {
        let base = triOff + (w1 + i) * 3u;
        let v0 = fixedBlob[base].xyz;
        let e1 = fixedBlob[base + 1u].xyz;
        let e2 = fixedBlob[base + 2u].xyz;
        let pvec = cross(rd, e2);
        let det = dot(e1, pvec);
        if (abs(det) < 1e-9) { continue; }
        let invDet = 1.0 / det;
        let tvec = ro - v0;
        let u = dot(tvec, pvec) * invDet;
        if (u < 0.0 || u > 1.0) { continue; }
        let qvec = cross(tvec, e1);
        let v = dot(rd, qvec) * invDet;
        if (v < 0.0 || u + v > 1.0) { continue; }
        let t = dot(e2, qvec) * invDet;
        if (t > 1e-3 && t < best.t) {
          best.t = t;
          best.flags = bitcast<u32>(fixedBlob[base].w); // 1=avoid, 2=blocker
          best.hitPos = ro + rd * t;
        }
      }
    } else {
      if (sp < 22u) { stack[sp] = w2 >> 1u; sp += 1u; stack[sp] = w1; sp += 1u; }
    }
  }
  return best;
}

struct BounceRec {
  ro: vec3f,
  rd: vec3f,
  t: f32,
  uHit: vec3f,
  gradVox: vec3f,
  orientSign: f32,
  eta: f32,
  isRefl: u32,
};

@compute @workgroup_size(64)
fn optAdjoint(@builtin(global_invocation_id) gid: vec3u) {
  let rid = gid.x;
  if (rid >= cfg.dims.w) { return; }

  let g0 = rayGoals[rid * 3u];
  let g1 = rayGoals[rid * 3u + 1u];
  let g2 = rayGoals[rid * 3u + 2u];
  let weight = g0.w;
  if (weight <= 0.0) { return; }
  let goalPt = g2.xyz;
  let targetIdx = u32(g2.w + 0.5);

  let pitch = cfg.boxOrigin.w;
  let invPitch = 1.0 / pitch;
  let gridMin = vec3f(1.5);
  let gridMax = vec3f(f32(cfg.dims.x) - 2.5, f32(cfg.dims.y) - 2.5, f32(cfg.dims.z) - 2.5);
  let isMirror = cfg.optMat.y > 0.5;
  let iorMat = cfg.optMat.x;
  let maxB = min(6u, u32(cfg.optMat.z + 0.5));

  var ro = g0.xyz;
  var rd = normalize(g1.xyz);
  var recs: array<BounceRec, 6>;
  var nRec = 0u;
  var hitAvoid = false;
  var hitBlocker = false;

  // Forward ray trace through tricubic SDF + fixed obstacles
  for (var b = 0u; b < maxB; b++) {
    let roG = (ro - cfg.boxOrigin.xyz) * invPitch;
    let span = intersectBox(roG, rd, gridMin, gridMax);
    var tHit = 1e29;
    var hitU = vec3f(0.0);
    var hitSdf = SdfSample(0.0, vec3f(0.0, 0.0, 1.0));

    if (span.y > max(0.08, span.x)) {
      var t = max(0.08, span.x);
      let tEnd = span.y;
      var prevT = t;
      var prevV = evalSdfGrid(roG + rd * t).val;
      for (var step = 0u; step < 140u; step++) {
        let dt = clamp(abs(prevV) * 0.62, 0.14, 0.90);
        let nextT = min(tEnd, t + dt);
        let cur = evalSdfGrid(roG + rd * nextT);
        if ((prevV <= 0.0 && cur.val > 0.0) || (prevV > 0.0 && cur.val <= 0.0)) {
          // Refine exact zero-crossing on [t, nextT]
          var a = t; var bT = nextT; var va = prevV;
          for (var it = 0u; it < 6u; it++) {
            let m = 0.5 * (a + bT);
            let vm = evalSdfGrid(roG + rd * m).val;
            if ((va <= 0.0) == (vm <= 0.0)) { a = m; va = vm; } else { bT = m; }
          }
          let tZero = 0.5 * (a + bT);
          hitU = roG + rd * tZero;
          hitSdf = evalSdfGrid(hitU);
          tHit = tZero * pitch;
          break;
        }
        if (nextT >= tEnd - 1e-4) { break; }
        prevT = t;
        t = nextT;
        prevV = cur.val;
      }
    }

    // Check fixed blockers/avoid closer than SDF hit
    let fh = traceFixed(ro, rd, tHit);
    if (fh.flags != 0u && fh.t < tHit) {
      if (fh.flags == 1u) { hitAvoid = true; } else { hitBlocker = true; }
      break;
    }

    if (tHit >= 1e28) { break; }

    let xHit = ro + rd * tHit;
    let gLen = max(1e-6, length(hitSdf.grad));
    let nOut = hitSdf.grad / gLen;
    let entering = dot(rd, nOut) < 0.0;
    let orientSign = select(-1.0, 1.0, entering);
    let m = nOut * orientSign;
    let c = max(1e-4, -dot(rd, m));

    var nextDir: vec3f;
    var eta = 1.0;
    var isRefl = 0u;

    if (isMirror) {
      isRefl = 1u;
      nextDir = normalize(rd + 2.0 * c * m);
    } else {
      eta = select(iorMat, 1.0 / iorMat, entering);
      let k2 = 1.0 - eta * eta * max(0.0, 1.0 - c * c);
      if (k2 <= 0.0025) {
        isRefl = 1u;
        nextDir = normalize(rd + 2.0 * c * m);
      } else {
        let kt = sqrt(k2);
        nextDir = normalize(eta * rd + (eta * c - kt) * m);
      }
    }

    recs[nRec] = BounceRec(ro, rd, tHit, hitU, hitSdf.grad, orientSign, eta, isRefl);
    nRec += 1u;
    ro = xHit;
    rd = nextDir;
  }

  // Evaluate terminal Target intersection & loss
  let tOff = u32(cfg.targetInfo.x + 0.5) + targetIdx * 4u;
  let tOrig = fixedBlob[tOff].xyz;
  let tInvU = fixedBlob[tOff + 1u].xyz;
  let tInvV = fixedBlob[tOff + 2u].xyz;
  let tNorm = fixedBlob[tOff + 3u].xyz;
  let tScale = max(1.0, cfg.lossCfg.x);
  let invS2 = 1.0 / (tScale * tScale);

  let denom = dot(rd, tNorm);
  var hitTarget = false;
  var tTarg = 0.0;
  var hitPt = ro;
  var hu = 0.0; var hv = 0.0;
  if (!hitAvoid && !hitBlocker && abs(denom) > 1e-5) {
    tTarg = dot(tOrig - ro, tNorm) / denom;
    if (tTarg > 1e-3) {
      hitPt = ro + rd * tTarg;
      let delta = hitPt - tOrig;
      hu = dot(delta, tInvU);
      hv = dot(delta, tInvV);
      if (abs(hu) <= 1.25 && abs(hv) <= 1.25) { hitTarget = true; }
    }
  }

  var dRo = vec3f(0.0);
  var dRd = vec3f(0.0);
  var lossVal = 0.0;
  var status = 0.0; // 1=inside target, 0=missed, -1=avoid/blocked

  if (hitTarget) {
    let diff = hitPt - goalPt;
    lossVal = 0.5 * dot(diff, diff) * invS2;
    let dP = diff * invS2 * weight;
    // Implicit plane intersection adjoint: p = ro + t * rd, (p - tOrig) . tNorm = 0
    let kPlane = dot(dP, rd) / select(denom, select(-1e-3, 1e-3, denom >= 0.0), abs(denom) < 1e-3);
    dRo = dP - kPlane * tNorm;
    dRd = dRo * tTarg;
    status = select(0.5, 1.0, abs(hu) <= 1.0 && abs(hv) <= 1.0);
  } else {
    // Smooth global pull even on 0-hit startup, blockers, or Avoid hits!
    let wMult = select(cfg.lossCfg.y, cfg.lossCfg.z, hitAvoid) * weight;
    let toGoal = goalPt - ro;
    let distG = max(1.0, length(toGoal));
    let vHat = toGoal / distG;
    let align = dot(rd, vHat);
    lossVal = (1.0 - align) * select(cfg.lossCfg.y, cfg.lossCfg.z, hitAvoid);
    // d(1 - rd . vHat)/d(rd) = -vHat
    dRd = -vHat * wMult;
    // d(1 - rd . vHat)/d(ro) = (rd - align * vHat) / distG
    dRo = (rd - align * vHat) * (wMult / distG);
    // Store projected landing point for OT matching even when ray is still far from Target
    let proj = ro + rd * distG - tOrig;
    hu = clamp(dot(proj, tInvU), -3.0, 3.0);
    hv = clamp(dot(proj, tInvV), -3.0, 3.0);
    status = select(0.0, -1.0, hitAvoid || hitBlocker);
  }

  rayHits[rid] = vec4f(hu, hv, status, lossVal);
  let statsBase = cfg.dims.x * cfg.dims.y * cfg.dims.z;
  atomicAdd(&gradAccum[statsBase + 0u], i32(round(clamp(lossVal, 0.0, 100.0) * 1000.0)));
  if (status >= 0.99) { atomicAdd(&gradAccum[statsBase + 1u], 1); }
  if (hitAvoid)       { atomicAdd(&gradAccum[statsBase + 2u], 1); }
  if (nRec > 0u)      { atomicAdd(&gradAccum[statsBase + 3u], 1); }

  // Reverse-mode chain rule through every SDF bounce back to control vertices
  var k = i32(nRec) - 1;
  while (k >= 0) {
    let rec = recs[u32(k)];
    let gLen = max(1e-5, length(rec.gradVox));
    let nOut = rec.gradVox / gLen;
    let m = nOut * rec.orientSign;
    let c = max(1e-4, -dot(rec.rd, m));

    // 1. Backprop through reflection / refraction
    var dRdPrev = vec3f(0.0);
    var dM = vec3f(0.0);
    if (rec.isRefl != 0u) {
      let dC = 2.0 * dot(dRd, m);
      dRdPrev = dRd - dC * m;
      dM = 2.0 * c * dRd - dC * rec.rd;
    } else {
      let eta = rec.eta;
      let kt = sqrt(max(0.0025, 1.0 - eta * eta * max(0.0, 1.0 - c * c)));
      let alpha = eta * c - kt;
      let dAlpha = dot(dRd, m);
      let dAlphaDc = eta - (eta * eta * c) / kt;
      let dC = dAlpha * dAlphaDc;
      dRdPrev = eta * dRd - dC * m;
      dM = alpha * dRd - dC * rec.rd;
    }

    // 2. Backprop through normal orientation & normalization (voxel-space gradient)
    let dN = dM * rec.orientSign;
    let dGradVox = (dN - dot(dN, nOut) * nOut) / gLen;

    // 3. Backprop through implicit surface hit x = ro + t * rd, phi(x) = 0
    // gWorld = gradVox / pitch
    let gWorld = rec.gradVox * invPitch;
    let rawDen = dot(rec.rd, gWorld);
    let safeDen = select(rawDen, select(-0.08 * gLen * invPitch, 0.08 * gLen * invPitch, rawDen >= 0.0), abs(rawDen) < 0.08 * gLen * invPitch);
    let dT = dot(dRo, rec.rd);
    let ratio = dT / safeDen;
    let dPhi = -ratio;

    // 4. Scatter exact analytical gradients to the 64 cubic B-spline control vertices
    scatterSdfGrad(rec.uHit, dPhi, dGradVox);

    // 5. Propagate ray adjoints to previous segment
    let nextDRo = dRo - ratio * gWorld;
    let nextDRd = dRdPrev + nextDRo * rec.t;
    // Stability clamp across multi-bounce chains
    let rNorm = length(nextDRd);
    dRd = select(nextDRd, nextDRd * (10.0 / rNorm), rNorm > 10.0);
    let oNorm = length(nextDRo);
    dRo = select(nextDRo, nextDRo * (10.0 / oNorm), oNorm > 10.0);
    k -= 1;
  }
}
`;

// 5. GPU Adam + Laplacian Smoothness + Eikonal Regularization + Domain Containment Step
const OPT_SDF_STEP_WGSL = `
struct StepCfg {
  dims: vec4u,   // nx, ny, nz, iter
  hyper: vec4f,  // lr, smoothWeight, eikonalWeight, invGradNorm
  adam: vec4f,   // beta1, beta2, bc1 (1 - beta1^t), bc2 (1 - beta2^t)
};
@group(0) @binding(0) var<uniform> cfg: StepCfg;
@group(0) @binding(1) var<storage, read> sdfIn: array<f32>;
@group(0) @binding(2) var<storage, read_write> sdfOut: array<f32>;
@group(0) @binding(3) var<storage, read> domainSdf: array<f32>;
@group(0) @binding(4) var<storage, read> gradAccum: array<i32>;
@group(0) @binding(5) var<storage, read_write> adamM: array<f32>;
@group(0) @binding(6) var<storage, read_write> adamV: array<f32>;

@compute @workgroup_size(64)
fn stepSdf(@builtin(global_invocation_id) gid: vec3u) {
  let idx = gid.x;
  let nx = cfg.dims.x; let ny = cfg.dims.y; let nz = cfg.dims.z;
  let total = nx * ny * nz;
  if (idx >= total) { return; }
  let x = idx % nx;
  let y = (idx / nx) % ny;
  let z = idx / (nx * ny);
  let dom = domainSdf[idx];
  if (x < 2u || x >= nx - 2u || y < 2u || y >= ny - 2u || z < 2u || z >= nz - 2u) {
    sdfOut[idx] = max(dom, 2.0);
    return;
  }
  let cur = sdfIn[idx];
  let gData = f32(gradAccum[idx]) * cfg.hyper.w;

  // Race-free discrete 6-neighbor Laplacian smoothness regularizer
  let xm = sdfIn[idx - 1u]; let xp = sdfIn[idx + 1u];
  let ym = sdfIn[idx - nx]; let yp = sdfIn[idx + nx];
  let zm = sdfIn[idx - nx * ny]; let zp = sdfIn[idx + nx * ny];
  let lap = (xm + xp + ym + yp + zm + zp) / 6.0 - cur;
  let gSmooth = -lap * cfg.hyper.y;

  // Eikonal regularization (|grad phi| -> 1 near surface so SDF never flattens or explodes)
  let gx = 0.5 * (xp - xm);
  let gy = 0.5 * (yp - ym);
  let gz = 0.5 * (zp - zm);
  let gMag = sqrt(gx * gx + gy * gy + gz * gz + 1e-6);
  let nearSurf = exp(-0.18 * cur * cur);
  let gEik = (cur - cur / max(0.3, gMag)) * cfg.hyper.z * nearSurf;

  let g = clamp(gData + gSmooth + gEik, -4.0, 4.0);
  let m = cfg.adam.x * adamM[idx] + (1.0 - cfg.adam.x) * g;
  let v = cfg.adam.y * adamV[idx] + (1.0 - cfg.adam.y) * g * g;
  adamM[idx] = m;
  adamV[idx] = v;
  let mHat = m / max(1e-6, cfg.adam.z);
  let vHat = v / max(1e-6, cfg.adam.w);
  var next = cur - cfg.hyper.x * mHat / (sqrt(vHat) + 1e-5);
  // Strict containment inside Optimize Space and outside fixed obstacles
  next = max(next, dom);
  sdfOut[idx] = clamp(next, -8.0, 8.0);
}
`;

// 6. Unified Viewport Render Shader (ONE shared frameCameraRelative(camera.rotation) * vec4f projection!)
// Renders 3D colored rays, translucent sculpted optical preview mesh, and Target/Screen irradiance maps.
const shader = `
struct Camera { rotation: mat4x4f, centerScale: vec4f, viewport: vec4f, clip: vec4f, frame: vec4f, modes: vec4f };
struct DrawCfg { matrix: mat4x4f, params: vec4f, color: vec4f };
@group(0) @binding(0) var<uniform> camera: Camera;
@group(1) @binding(0) var<uniform> drawCfg: DrawCfg;
@group(1) @binding(1) var mapTex: texture_2d<f32>;
@group(1) @binding(2) var mapSampler: sampler;

override orthographic: bool = false;

fn projectWorld(world: vec3f) -> vec4f {
  let p = frameCameraRelative(camera.rotation) * vec4f((world - camera.centerScale.xyz) * camera.centerScale.w, 1.0);
  let xy = p.xy + camera.viewport.zw;
  let depth = -p.z;
  if (orthographic) {
    return vec4f(xy.x * camera.viewport.y / camera.viewport.x, xy.y * camera.viewport.y, (depth - camera.clip.x) / (camera.clip.y - camera.clip.x), 1.0);
  }
  return vec4f(xy.x * camera.clip.w / camera.viewport.x, xy.y * camera.clip.w, (camera.clip.y * depth - camera.clip.x * camera.clip.y) / (camera.clip.y - camera.clip.x), depth);
}

// --- 3D Ray lines ---
struct RayVOut { @builtin(position) position: vec4f, @location(0) color: vec4f };
@vertex fn vsRay(@location(0) pos: vec3f, @location(1) color: vec4f) -> RayVOut {
  return RayVOut(projectWorld(pos), color);
}
@fragment fn fsRay(in: RayVOut) -> @location(0) vec4f {
  return in.color;
}

// --- Translucent Fresnel-shaded Sculpted Optic Preview Mesh ---
struct MeshVOut { @builtin(position) position: vec4f, @location(0) vNormal: vec3f };
@vertex fn vsMesh(@location(0) pos: vec3f, @location(1) normal: vec3f) -> MeshVOut {
  let world = (drawCfg.matrix * vec4f(pos, 1.0)).xyz;
  let vn = (camera.rotation * vec4f(normal, 0.0)).xyz;
  return MeshVOut(projectWorld(world), vn);
}
@fragment fn fsMesh(in: MeshVOut) -> @location(0) vec4f {
  let n = normalize(in.vNormal);
  let ndv = abs(n.z);
  let fresnel = pow(clamp(1.0 - ndv, 0.0, 1.0), 2.2);
  let key = 0.35 + 0.65 * abs(dot(n, normalize(vec3f(0.35, 0.58, 0.74))));
  let base = drawCfg.color.rgb * key + vec3f(0.85, 0.96, 1.0) * fresnel * 0.45;
  let alpha = clamp(drawCfg.color.a + fresnel * 0.32, 0.15, 0.92);
  return vec4f(base, alpha);
}

// --- Target / Screen Irradiance / Color / Goal Textured Quad ---
struct QuadVOut { @builtin(position) position: vec4f, @location(0) uv: vec2f };
@vertex fn vsPlane(@builtin(vertex_index) vid: u32) -> QuadVOut {
  var corners = array<vec2f, 6>(
    vec2f(-50.0, -50.0), vec2f(50.0, -50.0), vec2f(50.0, 50.0),
    vec2f(-50.0, -50.0), vec2f(50.0, 50.0), vec2f(-50.0, 50.0)
  );
  let c = corners[vid];
  let world = (drawCfg.matrix * vec4f(c.x, c.y, 0.0, 1.0)).xyz;
  return QuadVOut(projectWorld(world), c * 0.01 + vec2f(0.5));
}
@fragment fn fsPlane(in: QuadVOut) -> @location(0) vec4f {
  let s = textureSample(mapTex, mapSampler, in.uv);
  if (s.a < 0.01) { discard; }
  return vec4f(s.rgb, s.a * drawCfg.params.x);
}
`;

// Scientific inferno-cyan optical irradiance palette
function irradianceColor(tIn) {
  const t = clamp(tIn, 0, 1);
  const stops = [
    [0.00, 0.04, 0.05, 0.14],
    [0.20, 0.14, 0.10, 0.44],
    [0.45, 0.56, 0.14, 0.48],
    [0.70, 0.92, 0.38, 0.16],
    [0.88, 0.99, 0.78, 0.22],
    [1.00, 1.00, 0.99, 0.94]
  ];
  for (let i = 0; i < stops.length - 1; i++) {
    const a = stops[i], b = stops[i + 1];
    if (t <= b[0]) {
      const f = (t - a[0]) / Math.max(1e-6, b[0] - a[0]);
      return [a[1] + (b[1] - a[1]) * f, a[2] + (b[2] - a[2]) * f, a[3] + (b[3] - a[3]) * f];
    }
  }
  return [1, 0.99, 0.94];
}

// ---------- Fast GPU Helper Functions ----------

function mat4Point(m, x, y, z) {
  return [
    m[0] * x + m[4] * y + m[8] * z + m[12],
    m[1] * x + m[5] * y + m[9] * z + m[13],
    m[2] * x + m[6] * y + m[10] * z + m[14]
  ];
}
function mat4Dir(m, x, y, z) {
  return [
    m[0] * x + m[4] * y + m[8] * z,
    m[1] * x + m[5] * y + m[9] * z,
    m[2] * x + m[6] * y + m[10] * z
  ];
}
function vNorm(v) {
  const l = Math.hypot(v[0], v[1], v[2]) || 1;
  return [v[0] / l, v[1] / l, v[2] / l];
}
function vCross(a, b) {
  return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
}
function vDot(a, b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// Compute approximate Euclidean SDF (signed distance in voxels) from binary occupancy via 2-pass Chamfer 3D EDT
export function computeSignedDistanceFromOccupancy(occ, nx, ny, nz) {
  const n = nx * ny * nz;
  const BIG = 1e6;
  const distOut = new Float32Array(n);
  const distIn = new Float32Array(n);
  for (let i = 0; i < n; i++) {
    if (occ[i]) { distOut[i] = 0; distIn[i] = BIG; }
    else { distOut[i] = BIG; distIn[i] = 0; }
  }
  const sweep = d => {
    const strideY = nx, strideZ = nx * ny;
    // Forward pass
    for (let z = 0; z < nz; z++) {
      for (let y = 0; y < ny; y++) {
        for (let x = 0; x < nx; x++) {
          const i = x + nx * (y + ny * z);
          let v = d[i];
          if (x > 0) v = Math.min(v, d[i - 1] + 1);
          if (y > 0) v = Math.min(v, d[i - strideY] + 1);
          if (z > 0) v = Math.min(v, d[i - strideZ] + 1);
          if (x > 0 && y > 0) v = Math.min(v, d[i - 1 - strideY] + 1.4142);
          if (x > 0 && z > 0) v = Math.min(v, d[i - 1 - strideZ] + 1.4142);
          if (y > 0 && z > 0) v = Math.min(v, d[i - strideY - strideZ] + 1.4142);
          d[i] = v;
        }
      }
    }
    // Backward pass
    for (let z = nz - 1; z >= 0; z--) {
      for (let y = ny - 1; y >= 0; y--) {
        for (let x = nx - 1; x >= 0; x--) {
          const i = x + nx * (y + ny * z);
          let v = d[i];
          if (x + 1 < nx) v = Math.min(v, d[i + 1] + 1);
          if (y + 1 < ny) v = Math.min(v, d[i + strideY] + 1);
          if (z + 1 < nz) v = Math.min(v, d[i + strideZ] + 1);
          if (x + 1 < nx && y + 1 < ny) v = Math.min(v, d[i + 1 + strideY] + 1.4142);
          if (x + 1 < nx && z + 1 < nz) v = Math.min(v, d[i + 1 + strideZ] + 1.4142);
          if (y + 1 < ny && z + 1 < nz) v = Math.min(v, d[i + strideY + strideZ] + 1.4142);
          d[i] = v;
        }
      }
    }
  };
  sweep(distOut);
  sweep(distIn);
  const sdf = new Float32Array(n);
  for (let i = 0; i < n; i++) {
    sdf[i] = occ[i] ? -(distIn[i] - 0.5) : (distOut[i] - 0.5);
  }
  return sdf;
}

// Compute Target quality metrics (uniformity, spot RMS, cutoff contrast, mask correlation)
export function evaluateTargetMetrics(wattsGrid, res, pixelAreaM2, targetParams, goalDensity) {
  let sumW = 0, peakIrr = 0, sumX = 0, sumY = 0;
  let usefulW = 0, unwantedW = 0;
  const irr = new Float32Array(res * res);
  const invA = 1 / Math.max(1e-12, pixelAreaM2);
  for (let y = 0; y < res; y++) {
    const v = ((y + 0.5) / res) * 2 - 1;
    for (let x = 0; x < res; x++) {
      const u = ((x + 0.5) / res) * 2 - 1;
      const w = wattsGrid[y * res + x];
      const e = w * invA;
      irr[y * res + x] = e;
      sumW += w;
      if (e > peakIrr) peakIrr = e;
      sumX += w * u;
      sumY += w * v;
    }
  }
  const avgIrr = sumW / Math.max(1e-12, pixelAreaM2 * res * res);
  const meanX = sumW > 0 ? sumX / sumW : 0;
  const meanY = sumW > 0 ? sumY / sumW : 0;
  let varR = 0;
  if (sumW > 0) {
    for (let y = 0; y < res; y++) {
      const v = ((y + 0.5) / res) * 2 - 1;
      for (let x = 0; x < res; x++) {
        const u = ((x + 0.5) / res) * 2 - 1;
        const w = wattsGrid[y * res + x];
        varR += w * ((u - meanX) ** 2 + (v - meanY) ** 2);
      }
    }
  }
  const rmsNorm = sumW > 0 ? Math.sqrt(varR / sumW) : null;

  // Normalized correlation (cosine similarity) against desired Goal density map
  let matchPct = null, cutoffRatio = null;
  if (goalDensity && sumW > 0) {
    const gs = goalDensity.size, gd = goalDensity.data;
    let dotAB = 0, normA = 0, normB = 0;
    for (let y = 0; y < res; y++) {
      const gy = Math.min(gs - 1, Math.floor((y + 0.5) / res * gs));
      for (let x = 0; x < res; x++) {
        const gx = Math.min(gs - 1, Math.floor((x + 0.5) / res * gs));
        const a = wattsGrid[y * res + x];
        const b = gd[gy * gs + gx];
        dotAB += a * b;
        normA += a * a;
        normB += b * b;
        if (b > 0.05) usefulW += a; else unwantedW += a;
      }
    }
    if (normA > 0 && normB > 0) matchPct = clamp((dotAB / Math.sqrt(normA * normB)) * 100, 0, 100);
    if (targetParams?.Goal === 'Cutoff') {
      cutoffRatio = unwantedW > 1e-12 ? usefulW / unwantedW : (usefulW > 0 ? 999 : 0);
    }
  }
  return {totalWatts: sumW, usefulWatts: usefulW, unwantedWatts: unwantedW, peakIrradiance: peakIrr, avgIrradiance: avgIrr, rmsNorm, matchPct, cutoffRatio, irr};
}

// ---------- GPU Compute Pipeline Cache ----------

async function getComputePipelines(device, cache) {
  if (cache.has(device)) return cache.get(device);
  const p = (async () => {
    const checkMod = async (label, code) => {
      const mod = device.createShaderModule({label, code});
      const info = await mod.getCompilationInfo();
      const errs = info.messages.filter(m => m.type === 'error');
      if (errs.length) throw fail('SHADER_COMPILE', label + ': ' + errs.map(e => e.message).join('; '));
      return mod;
    };

    const extract = {};
    const vox = {};
    for (const storage of ['buffer', 'texture']) {
      const tex = storage === 'texture';
      const eMod = await checkMod('Optics extract ' + storage, extractMeshWGSL(storage));
      const eLayout = device.createBindGroupLayout({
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
      const ePL = device.createPipelineLayout({bindGroupLayouts: [eLayout]});
      extract[storage] = {
        layout: eLayout,
        verts: await device.createComputePipelineAsync({label: 'Optics extractVerts ' + storage, layout: ePL, compute: {module: eMod, entryPoint: 'extractVerts'}}),
        idx: await device.createComputePipelineAsync({label: 'Optics extractIdx ' + storage, layout: ePL, compute: {module: eMod, entryPoint: 'extractIdx'}})
      };

      const vMod = await checkMod('Optics vox ' + storage, voxelizeWGSL(storage));
      const vLayout = device.createBindGroupLayout({
        entries: [
          {binding: 0, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'uniform'}},
          tex ? {binding: 1, visibility: GPUShaderStage.COMPUTE, texture: {sampleType: 'uint', viewDimension: '2d-array'}}
              : {binding: 1, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
          tex ? {binding: 2, visibility: GPUShaderStage.COMPUTE, texture: {sampleType: 'uint', viewDimension: '2d-array'}}
              : {binding: 2, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
          {binding: 3, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}}
        ]
      });
      vox[storage] = {
        layout: vLayout,
        pipe: await device.createComputePipelineAsync({label: 'Optics vox ' + storage, layout: device.createPipelineLayout({bindGroupLayouts: [vLayout]}), compute: {module: vMod, entryPoint: 'voxelize'}})
      };
    }

    const rtMod = await checkMod('Optics raytrace', RAYTRACE_WGSL);
    const rtLayout = device.createBindGroupLayout({
      entries: [
        {binding: 0, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'uniform'}},
        {binding: 1, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
        {binding: 2, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
        {binding: 3, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
        {binding: 4, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}},
        {binding: 5, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}}
      ]
    });
    const rtPipe = await device.createComputePipelineAsync({
      label: 'Optics traceRays',
      layout: device.createPipelineLayout({bindGroupLayouts: [rtLayout]}),
      compute: {module: rtMod, entryPoint: 'traceRays'}
    });

    const optMod = await checkMod('Optics SDF adjoint', OPT_SDF_ADJOINT_WGSL);
    const optLayout = device.createBindGroupLayout({
      entries: [
        {binding: 0, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'uniform'}},
        {binding: 1, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
        {binding: 2, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
        {binding: 3, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
        {binding: 4, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}},
        {binding: 5, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}}
      ]
    });
    const optPipe = await device.createComputePipelineAsync({
      label: 'Optics optAdjoint',
      layout: device.createPipelineLayout({bindGroupLayouts: [optLayout]}),
      compute: {module: optMod, entryPoint: 'optAdjoint'}
    });

    const stepMod = await checkMod('Optics SDF step', OPT_SDF_STEP_WGSL);
    const stepLayout = device.createBindGroupLayout({
      entries: [
        {binding: 0, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'uniform'}},
        {binding: 1, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
        {binding: 2, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}},
        {binding: 3, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
        {binding: 4, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'read-only-storage'}},
        {binding: 5, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}},
        {binding: 6, visibility: GPUShaderStage.COMPUTE, buffer: {type: 'storage'}}
      ]
    });
    const stepPipe = await device.createComputePipelineAsync({
      label: 'Optics stepSdf',
      layout: device.createPipelineLayout({bindGroupLayouts: [stepLayout]}),
      compute: {module: stepMod, entryPoint: 'stepSdf'}
    });

    return {extract, vox, rt: {layout: rtLayout, pipe: rtPipe}, opt: {layout: optLayout, pipe: optPipe}, step: {layout: stepLayout, pipe: stepPipe}};
  })();
  cache.set(device, p);
  device.lost.then(() => cache.delete(device));
  return p;
}

// Bounded temporary GPU readback of a single participating occurrence (buffer or paged texture) into world coordinates
async function readOccurrenceWorldMesh(device, occ, pipes, assertFresh) {
  const vCount = occ.vertexCount | 0, tCount = occ.triangleCount | 0, iCount = tCount * 3;
  if (!vCount || !tCount) return null;
  if (tCount > 2_000_000) throw fail('MESH_TOO_LARGE', 'Participating optical mesh exceeds 2M triangles.');
  const pSet = pipes.extract[occ.storage === 'texture' ? 'texture' : 'buffer'];
  const posBytes = vCount * 12, idxBytes = iCount * 4;
  const cfgBuf = device.createBuffer({size: 80, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST});
  const outPos = device.createBuffer({size: posBytes, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC});
  const outIdx = device.createBuffer({size: idxBytes, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC});
  const readPos = device.createBuffer({size: posBytes, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST});
  const readIdx = device.createBuffer({size: idxBytes, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST});
  try {
    const cfgData = new ArrayBuffer(80);
    new Float32Array(cfgData, 0, 16).set(occ.worldMatrix || occ.matrix);
    new Uint32Array(cfgData, 64, 4).set([vCount, iCount, 0, 0]);
    device.queue.writeBuffer(cfgBuf, 0, cfgData);
    const posRes = occ.storage === 'texture' ? occ.positions.createView({dimension: '2d-array'}) : {buffer: occ.positions};
    const idxRes = occ.storage === 'texture' ? occ.indices.createView({dimension: '2d-array'}) : {buffer: occ.indices};
    const bg = device.createBindGroup({
      layout: pSet.layout,
      entries: [
        {binding: 0, resource: {buffer: cfgBuf}},
        {binding: 1, resource: posRes},
        {binding: 2, resource: idxRes},
        {binding: 3, resource: {buffer: outPos}},
        {binding: 4, resource: {buffer: outIdx}}
      ]
    });
    const enc = device.createCommandEncoder();
    const pass = enc.beginComputePass();
    pass.setPipeline(pSet.verts); pass.setBindGroup(0, bg); pass.dispatchWorkgroups(Math.ceil(vCount / 64));
    pass.setPipeline(pSet.idx);   pass.setBindGroup(0, bg); pass.dispatchWorkgroups(Math.ceil(iCount / 64));
    pass.end();
    enc.copyBufferToBuffer(outPos, 0, readPos, 0, posBytes);
    enc.copyBufferToBuffer(outIdx, 0, readIdx, 0, idxBytes);
    device.queue.submit([enc.finish()]);
    await Promise.all([readPos.mapAsync(GPUMapMode.READ), readIdx.mapAsync(GPUMapMode.READ)]);
    assertFresh?.();
    const verts = new Float32Array(readPos.getMappedRange()).slice();
    const indices = new Uint32Array(readIdx.getMappedRange()).slice();
    readPos.unmap(); readIdx.unmap();
    return {verts, indices};
  } finally {
    cfgBuf.destroy(); outPos.destroy(); outIdx.destroy(); readPos.destroy(); readIdx.destroy();
  }
}

// GPU voxelize an occurrence into an existing parity Uint8Array
async function voxelizeOccurrenceInto(device, occ, origin, pitch, nx, ny, nz, pipes, outOcc, assertFresh) {
  const tCount = occ.triangleCount | 0;
  if (!tCount) return;
  const n = nx * ny * nz;
  const pSet = pipes.vox[occ.storage === 'texture' ? 'texture' : 'buffer'];
  const cfgBuf = device.createBuffer({size: 96, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST});
  const parityBuf = device.createBuffer({size: n * 4, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC | GPUBufferUsage.COPY_DST});
  const readBuf = device.createBuffer({size: n * 4, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST});
  try {
    const cfgData = new ArrayBuffer(96);
    new Float32Array(cfgData, 0, 16).set(occ.worldMatrix || occ.matrix);
    new Float32Array(cfgData, 64, 4).set([origin[0], origin[1], origin[2], pitch]);
    new Uint32Array(cfgData, 80, 4).set([nx, ny, nz, tCount]);
    device.queue.writeBuffer(cfgBuf, 0, cfgData);
    const posRes = occ.storage === 'texture' ? occ.positions.createView({dimension: '2d-array'}) : {buffer: occ.positions};
    const idxRes = occ.storage === 'texture' ? occ.indices.createView({dimension: '2d-array'}) : {buffer: occ.indices};
    const bg = device.createBindGroup({
      layout: pSet.layout,
      entries: [
        {binding: 0, resource: {buffer: cfgBuf}},
        {binding: 1, resource: posRes},
        {binding: 2, resource: idxRes},
        {binding: 3, resource: {buffer: parityBuf}}
      ]
    });
    const enc = device.createCommandEncoder();
    const pass = enc.beginComputePass();
    pass.setPipeline(pSet.pipe); pass.setBindGroup(0, bg); pass.dispatchWorkgroups(Math.ceil(tCount / 64));
    pass.end();
    enc.copyBufferToBuffer(parityBuf, 0, readBuf, 0, n * 4);
    device.queue.submit([enc.finish()]);
    await readBuf.mapAsync(GPUMapMode.READ);
    assertFresh?.();
    const raw = new Uint32Array(readBuf.getMappedRange());
    for (let i = 0; i < n; i++) if (raw[i] & 1) outOcc[i] = 1;
    readBuf.unmap();
  } finally {
    cfgBuf.destroy(); parityBuf.destroy(); readBuf.destroy();
  }
}

// ---------- Plugin Activation ----------

const emptySchema = {type: 'object', properties: {}, additionalProperties: false};

export async function activate(context) {
  if (context.version !== 1) throw fail('API_VERSION', 'Unsupported Frame plugin API.');
  const D = context.document, M = context.math;
  const states = new Map();       // ownerHash -> runtime state (results, GPU vis buffers, optimization preview)
  const archives = new Map();     // ownerHash -> animation frame summary archive
  const viewCtrls = new Map();    // ownerHash -> transient display settings (rays, map mode, ray color, ray count)
  const computePipeCache = new WeakMap();
  let renderState = null;

  const findNode = hash => D.nodes.find(q => q.nativeHash === hash) || null;
  const findAny = hash => { const n = findNode(hash); if (!isOptics(n)) throw fail('INVALID_OWNER', 'Select an Optics object.'); return n; };
  const findOwner = hash => { const n = findAny(hash); if (n.type !== 'optics') throw fail('INVALID_OWNER', 'Select an Optics owner.'); return n; };

  const resolveOwnerHash = n => {
    if (!n) return null;
    if (n.type === 'optics') return n.nativeHash;
    if (n.params?.Optics && findNode(n.params.Optics)?.type === 'optics') return n.params.Optics;
    const owners = D.nodes.filter(q => q.type === 'optics');
    return owners.length === 1 ? owners[0].nativeHash : null;
  };

  const getViewCtrl = hash => {
    let vc = viewCtrls.get(hash);
    if (!vc) {
      vc = {showRays: true, showMap: true, showPreview: true, mapMode: 'Irradiance', rayColor: 'Spectrum', rayLimit: 512};
      viewCtrls.set(hash, vc);
    }
    return vc;
  };

  const membersOf = (ownerHash, role) => D.nodes.filter(q =>
    q.type === 'optics_' + role &&
    q.enabled !== false &&
    (q.params.Optics === ownerHash || (!q.params.Optics && resolveOwnerHash(q) === ownerHash))
  );

  // Release all GPU buffers owned by one Optics owner
  const releaseOwnerGPU = st => {
    if (!st) return;
    st.rayVertBuf?.destroy(); st.rayVertBuf = null; st.rayVertCount = 0;
    st.previewVertBuf?.destroy(); st.previewVertBuf = null; st.previewIdxBuf?.destroy(); st.previewIdxBuf = null;
    st.previewUniformBuf?.destroy(); st.previewUniformBuf = null; st.previewBG = null;
    if (st.targetTexs) {
      for (const t of st.targetTexs.values()) { t.tex?.destroy(); t.uniformBuf?.destroy(); }
      st.targetTexs.clear();
    }
    if (st.screenTexs) {
      for (const t of st.screenTexs.values()) { t.tex?.destroy(); t.uniformBuf?.destroy(); }
      st.screenTexs.clear();
    }
  };

  const retireOwner = hash => {
    const st = states.get(hash);
    if (st?.job && ['queued', 'solving'].includes(st.job.state)) {
      st.job.cancelled = true;
    }
    releaseOwnerGPU(st);
    states.delete(hash);
    archives.delete(hash);
    viewCtrls.delete(hash);
  };

  const releaseRenderer = () => {
    if (!renderState) return;
    renderState.retired = true;
    renderState.dummyTex?.destroy();
    renderState = null;
  };

  // Build unified viewport render pipelines (ONE shader module using context.viewport.cameraWGSL + shader)
  const ensureRenderPipelines = (device, format) => {
    if (renderState && renderState.device === device && renderState.format === format) {
      return renderState.ready ? renderState : null;
    }
    releaseRenderer();
    const s = renderState = {
      device, format, ready: false, retired: false,
      camGroups: new WeakMap(), rayPipes: [], meshPipes: [], planePipes: []
    };
    const stage = GPUShaderStage.VERTEX | GPUShaderStage.FRAGMENT;
    s.camLayout = device.createBindGroupLayout({entries: [{binding: 0, visibility: stage, buffer: {type: 'uniform'}}]});
    s.drawLayout = device.createBindGroupLayout({
      entries: [
        {binding: 0, visibility: stage, buffer: {type: 'uniform'}},
        {binding: 1, visibility: GPUShaderStage.FRAGMENT, texture: {sampleType: 'float'}},
        {binding: 2, visibility: GPUShaderStage.FRAGMENT, sampler: {type: 'filtering'}}
      ]
    });
    s.sampler = device.createSampler({magFilter: 'linear', minFilter: 'linear', addressModeU: 'clamp-to-edge', addressModeV: 'clamp-to-edge'});
    s.dummyTex = device.createTexture({size: [1, 1, 1], format: 'rgba8unorm', usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST});
    device.queue.writeTexture({texture: s.dummyTex}, new Uint8Array([255, 255, 255, 255]), {bytesPerRow: 4}, [1, 1, 1]);
    s.dummyView = s.dummyTex.createView();

    const module = device.createShaderModule({label: 'Optics viewport', code: context.viewport.cameraWGSL + shader});
    const rayPL = device.createPipelineLayout({bindGroupLayouts: [s.camLayout]});
    const drawPL = device.createPipelineLayout({bindGroupLayouts: [s.camLayout, s.drawLayout]});
    const blendAlpha = {color: {srcFactor: 'src-alpha', dstFactor: 'one-minus-src-alpha'}, alpha: {srcFactor: 'one', dstFactor: 'one-minus-src-alpha'}};

    s.pending = (async () => {
      const info = await module.getCompilationInfo();
      const errs = info.messages.filter(m => m.type === 'error');
      if (errs.length) throw Error(errs.map(e => e.message).join('; '));
      for (let i = 0; i < 2; i++) {
        const orthographic = i === 1;
        s.rayPipes[i] = await device.createRenderPipelineAsync({
          label: 'Optics rays', layout: rayPL,
          vertex: {module, entryPoint: 'vsRay', constants: {orthographic}, buffers: [{arrayStride: 28, attributes: [{shaderLocation: 0, offset: 0, format: 'float32x3'}, {shaderLocation: 1, offset: 12, format: 'float32x4'}]}]},
          fragment: {module, entryPoint: 'fsRay', targets: [{format, blend: blendAlpha}]},
          primitive: {topology: 'line-list'},
          depthStencil: {format: 'depth24plus', depthWriteEnabled: false, depthCompare: 'less-equal'}
        });
        s.meshPipes[i] = await device.createRenderPipelineAsync({
          label: 'Optics preview mesh', layout: drawPL,
          vertex: {module, entryPoint: 'vsMesh', constants: {orthographic}, buffers: [{arrayStride: 24, attributes: [{shaderLocation: 0, offset: 0, format: 'float32x3'}, {shaderLocation: 1, offset: 12, format: 'float32x3'}]}]},
          fragment: {module, entryPoint: 'fsMesh', targets: [{format, blend: blendAlpha}]},
          primitive: {topology: 'triangle-list', cullMode: 'none'},
          depthStencil: {format: 'depth24plus', depthWriteEnabled: false, depthCompare: 'less-equal'}
        });
        s.planePipes[i] = await device.createRenderPipelineAsync({
          label: 'Optics plane map', layout: drawPL,
          vertex: {module, entryPoint: 'vsPlane', constants: {orthographic}},
          fragment: {module, entryPoint: 'fsPlane', targets: [{format, blend: blendAlpha}]},
          primitive: {topology: 'triangle-list', cullMode: 'none'},
          depthStencil: {format: 'depth24plus', depthWriteEnabled: false, depthCompare: 'less-equal'}
        });
      }
      if (!s.retired) { s.ready = true; context.requestDraw?.(); }
    })().catch(e => console.error('Optics viewport pipelines failed:', e));
    device.lost.then(() => { if (renderState === s) releaseRenderer(); });
    return null;
  };

  // Upload RGBA8 texture for Target / Screen plane visualization
  const uploadTargetTexture = (device, st, targetHash, res, rgba, worldMatrix, opacity = 0.92) => {
    st.targetTexs ??= new Map();
    let rec = st.targetTexs.get(targetHash);
    if (!rec || rec.res !== res || st.device !== device) {
      rec?.tex?.destroy(); rec?.uniformBuf?.destroy();
      const tex = device.createTexture({label: 'Optics target map', size: [res, res, 1], format: 'rgba8unorm', usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST});
      const uniformBuf = device.createBuffer({size: 96, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST});
      rec = {res, tex, view: tex.createView(), uniformBuf, bg: null};
      st.targetTexs.set(targetHash, rec);
    }
    device.queue.writeTexture({texture: rec.tex}, rgba, {bytesPerRow: res * 4}, [res, res, 1]);
    const u = new Float32Array(24);
    u.set(worldMatrix, 0);
    u[16] = opacity;
    device.queue.writeBuffer(rec.uniformBuf, 0, u);
  };

  // Build RGBA8 pixels for a Target based on active mapMode ('Irradiance' | 'Log' | 'Color' | 'Goal')
  const rebuildTargetMaps = ownerHash => {
    const st = states.get(ownerHash);
    if (!st?.device) return;
    const vc = getViewCtrl(ownerHash);
    const mode = vc.mapMode;
    const targets = membersOf(ownerHash, 'target');
    for (const tNode of targets) {
      const tRes = st.result?.targets?.find(t => t.hash === tNode.nativeHash);
      const wm = D.world(tNode.nativeHash);
      if (mode === 'Goal' || !tRes) {
        const mask = decodeMaskRecord(D.records(tNode.nativeHash)[MASK_RECORD_KEY]);
        const gd = buildGoalDensity(tNode.params, mask, 64);
        if (!gd) continue;
        const rgba = new Uint8Array(64 * 64 * 4);
        for (let i = 0; i < 64 * 64; i++) {
          const v = gd.data[i];
          rgba[4 * i] = Math.round(v * 70 + 18);
          rgba[4 * i + 1] = Math.round(v * 230 + 20);
          rgba[4 * i + 2] = Math.round(v * 185 + 25);
          rgba[4 * i + 3] = v > 0.02 ? Math.round(clamp(0.28 + v * 0.62, 0, 0.92) * 255) : 32;
        }
        uploadTargetTexture(st.device, st, tNode.nativeHash, 64, rgba, wm, 0.85);
        continue;
      }
      const res = tRes.res;
      const rgba = new Uint8Array(res * res * 4);
      const peak = Math.max(1e-12, tRes.metrics.peakIrradiance);
      const peakW = Math.max(1e-12, tRes.peakPixelW);
      for (let i = 0; i < res * res; i++) {
        const w = tRes.watts[i];
        if (mode === 'Color') {
          const scale = 1 / peakW;
          const r = Math.pow(clamp(tRes.rgb[3 * i] * scale, 0, 1), 0.45);
          const g = Math.pow(clamp(tRes.rgb[3 * i + 1] * scale, 0, 1), 0.45);
          const b = Math.pow(clamp(tRes.rgb[3 * i + 2] * scale, 0, 1), 0.45);
          rgba[4 * i] = Math.round(r * 255);
          rgba[4 * i + 1] = Math.round(g * 255);
          rgba[4 * i + 2] = Math.round(b * 255);
          rgba[4 * i + 3] = w > 0 ? Math.round(clamp(0.25 + 0.75 * Math.pow(w / peakW, 0.35), 0, 0.96) * 255) : 40;
        } else {
          const norm = tRes.metrics.irr[i] / peak;
          const tVal = mode === 'Log'
            ? (norm > 0 ? clamp((Math.log10(norm) + 4) / 4, 0, 1) : 0)
            : Math.pow(clamp(norm, 0, 1), 0.65);
          const c = irradianceColor(tVal);
          rgba[4 * i] = Math.round(c[0] * 255);
          rgba[4 * i + 1] = Math.round(c[1] * 255);
          rgba[4 * i + 2] = Math.round(c[2] * 255);
          rgba[4 * i + 3] = norm > 1e-5 ? Math.round(clamp(0.32 + 0.64 * tVal, 0, 0.96) * 255) : 45;
        }
      }
      uploadTargetTexture(st.device, st, tNode.nativeHash, res, rgba, wm, 0.92);
    }
  };

  // Rebuild 3D ray vertex buffer from cached representative GPU segments (respects rayColor & rayLimit)
  const rebuildRayBuffer = ownerHash => {
    const st = states.get(ownerHash);
    if (!st?.device || !st.visSegData) return;
    const vc = getViewCtrl(ownerHash);
    const data = st.visSegData;
    const segStride = st.visSegStride || 1;
    const maxRays = Math.min(st.visRayCount || 0, Math.round(vc.rayLimit));
    const verts = [];
    for (let r = 0; r < maxRays; r++) {
      for (let s = 0; s < segStride; s++) {
        const o = (r * segStride + s) * 8;
        const stCode = data[o + 7];
        if (stCode === 0) break;
        const x0 = data[o], y0 = data[o + 1], z0 = data[o + 2], nm = data[o + 3];
        const x1 = data[o + 4], y1 = data[o + 5], z1 = data[o + 6];
        let cr, cg, cb, ca = 0.62;
        if (vc.rayColor === 'Status') {
          if (stCode === 1) { cr = 0.22; cg = 0.95; cb = 0.56; ca = 0.78; }      // useful target hit
          else if (stCode === 2) { cr = 0.98; cg = 0.28; cb = 0.22; ca = 0.78; } // unwanted/avoid
          else if (stCode === 3) { cr = 0.45; cg = 0.52; cb = 0.64; ca = 0.28; } // escaped
          else { cr = 0.42; cg = 0.85; cb = 1.00; ca = 0.65; }                   // optical bounce
        } else {
          const rgb = wavelengthToRGB(nm || 550);
          cr = rgb[0]; cg = rgb[1]; cb = rgb[2];
          ca = stCode === 3 ? 0.24 : stCode === 1 ? 0.78 : 0.62;
        }
        verts.push(x0, y0, z0, cr, cg, cb, ca, x1, y1, z1, cr, cg, cb, ca);
      }
    }
    st.rayVertBuf?.destroy();
    if (!verts.length) { st.rayVertBuf = null; st.rayVertCount = 0; return; }
    const arr = new Float32Array(verts);
    st.rayVertBuf = st.device.createBuffer({label: 'Optics 3D rays', size: arr.byteLength, usage: GPUBufferUsage.VERTEX | GPUBufferUsage.COPY_DST});
    st.device.queue.writeBuffer(st.rayVertBuf, 0, arr);
    st.rayVertCount = arr.length / 7;
  };

  // Upload translucent sculpted mesh preview onto GPU
  const uploadPreviewMesh = (device, st, mesh, isMirror) => {
    st.previewVertBuf?.destroy(); st.previewIdxBuf?.destroy(); st.previewUniformBuf?.destroy();
    st.previewBG = null;
    if (!mesh || !mesh.triangleCount) { st.previewVertBuf = null; st.previewIdxBuf = null; st.previewIdxCount = 0; return; }
    const inter = new Float32Array(mesh.vertexCount * 6);
    for (let i = 0; i < mesh.vertexCount; i++) {
      inter[6 * i] = mesh.vertices[3 * i]; inter[6 * i + 1] = mesh.vertices[3 * i + 1]; inter[6 * i + 2] = mesh.vertices[3 * i + 2];
      inter[6 * i + 3] = mesh.normals[3 * i]; inter[6 * i + 4] = mesh.normals[3 * i + 1]; inter[6 * i + 5] = mesh.normals[3 * i + 2];
    }
    st.previewVertBuf = device.createBuffer({label: 'Optics preview verts', size: inter.byteLength, usage: GPUBufferUsage.VERTEX | GPUBufferUsage.COPY_DST});
    device.queue.writeBuffer(st.previewVertBuf, 0, inter);
    st.previewIdxBuf = device.createBuffer({label: 'Optics preview idx', size: mesh.indices.byteLength, usage: GPUBufferUsage.INDEX | GPUBufferUsage.COPY_DST});
    device.queue.writeBuffer(st.previewIdxBuf, 0, mesh.indices);
    st.previewIdxCount = mesh.indices.length;
    st.previewUniformBuf = device.createBuffer({size: 96, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST});
    const u = new Float32Array(24);
    u[0] = u[5] = u[10] = u[15] = 1; // already in world coordinates
    u[20] = isMirror ? 0.88 : 0.48; u[21] = isMirror ? 0.92 : 0.86; u[22] = isMirror ? 0.96 : 0.98; u[23] = isMirror ? 0.68 : 0.34;
    device.queue.writeBuffer(st.previewUniformBuf, 0, u);
  };

  // Live Screen cross-section binning from cached 3D ray segments (instant 60fps when moving Screen!)
  const updateScreenMap = (device, st, screenNode) => {
    if (!st?.visSegData) return null;
    const res = 64;
    const wm = D.world(screenNode.nativeHash);
    const orig = [wm[12], wm[13], wm[14]];
    const axX = mat4Dir(wm, 50, 0, 0), axY = mat4Dir(wm, 0, 50, 0);
    const lenX2 = vDot(axX, axX) || 1, lenY2 = vDot(axY, axY) || 1;
    const invU = [axX[0] / lenX2, axX[1] / lenX2, axX[2] / lenX2];
    const invV = [axY[0] / lenY2, axY[1] / lenY2, axY[2] / lenY2];
    const norm = vNorm(vCross(axX, axY));
    const bins = new Float32Array(res * res);
    const data = st.visSegData, stride = st.visSegStride || 1, count = st.visRayCount || 0;
    let hits = 0, peak = 0;
    for (let r = 0; r < count; r++) {
      for (let s = 0; s < stride; s++) {
        const o = (r * stride + s) * 8;
        if (data[o + 7] === 0) break;
        const p0 = [data[o], data[o + 1], data[o + 2]];
        const p1 = [data[o + 4], data[o + 5], data[o + 6]];
        const d = [p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]];
        const den = vDot(d, norm);
        if (Math.abs(den) < 1e-7) continue;
        const t = vDot([orig[0] - p0[0], orig[1] - p0[1], orig[2] - p0[2]], norm) / den;
        if (t < 0 || t > 1) continue;
        const delta = [p0[0] + d[0] * t - orig[0], p0[1] + d[1] * t - orig[1], p0[2] + d[2] * t - orig[2]];
        const u = vDot(delta, invU), v = vDot(delta, invV);
        if (Math.abs(u) <= 1 && Math.abs(v) <= 1) {
          const px = clamp(Math.floor((u * 0.5 + 0.5) * res), 0, res - 1);
          const py = clamp(Math.floor((v * 0.5 + 0.5) * res), 0, res - 1);
          // Soft 3x3 splat so cross-section looks crisp
          for (let dy = -1; dy <= 1; dy++) for (let dx = -1; dx <= 1; dx++) {
            const qx = px + dx, qy = py + dy;
            if (qx >= 0 && qx < res && qy >= 0 && qy < res) {
              const w = (dx === 0 && dy === 0) ? 1 : (dx === 0 || dy === 0) ? 0.45 : 0.2;
              bins[qy * res + qx] += w;
              if (bins[qy * res + qx] > peak) peak = bins[qy * res + qx];
            }
          }
          hits++;
        }
      }
    }
    st.screenTexs ??= new Map();
    let rec = st.screenTexs.get(screenNode.nativeHash);
    if (!rec || st.device !== device) {
      rec?.tex?.destroy(); rec?.uniformBuf?.destroy();
      const tex = device.createTexture({label: 'Optics screen', size: [res, res, 1], format: 'rgba8unorm', usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST});
      const uniformBuf = device.createBuffer({size: 96, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST});
      rec = {res, tex, view: tex.createView(), uniformBuf, bg: null};
      st.screenTexs.set(screenNode.nativeHash, rec);
    }
    const rgba = new Uint8Array(res * res * 4);
    if (peak > 0) {
      for (let i = 0; i < res * res; i++) {
        const val = Math.pow(bins[i] / peak, 0.55);
        if (val > 0.01) {
          const c = irradianceColor(val);
          rgba[4 * i] = Math.round(c[0] * 255); rgba[4 * i + 1] = Math.round(c[1] * 255); rgba[4 * i + 2] = Math.round(c[2] * 255);
          rgba[4 * i + 3] = Math.round(clamp(0.18 + 0.78 * val, 0, 0.95) * 255);
        }
      }
    }
    device.queue.writeTexture({texture: rec.tex}, rgba, {bytesPerRow: res * 4}, [res, res, 1]);
    const u = new Float32Array(24);
    u.set(wm, 0); u[16] = 0.9;
    device.queue.writeBuffer(rec.uniformBuf, 0, u);
    return {hits, peak};
  };

  // ---------- Core Direct GPU Solve (also used to independently verify optimized meshes!) ----------

  async function executeDirectSolve(ownerHash, {injectedMesh = null, injectedMatParams = null, ignoreOptimizeSpaces = false, totalRaysOverride = null, seedOffset = 0, assertFresh}) {
    const owner = findOwner(ownerHash);
    const device = context.device;
    if (!device) throw fail('NO_GPU_DEVICE', 'Shared WebGPU device is unavailable.');
    const sources = membersOf(ownerHash, 'source');
    const targets = membersOf(ownerHash, 'target');
    if (!sources.length) throw fail('NO_SOURCE', 'Add at least one enabled Source plane.');

    const snap = context.scene.capture(ownerHash, ['Rays', 'Max bounces'], {includeHidden: true, includeTags: true});
    const pipes = await getComputePipelines(device, computePipeCache);
    assertFresh?.();

    // Collect materials and geometry occurrences
    const matList = [];
    const matKeyMap = new Map();
    const internMat = params => {
      const spec = resolveMaterialSpec(params);
      const key = JSON.stringify([spec.kind, spec.A.toFixed(6), spec.B.toFixed(6), spec.alphaPerMm.toFixed(6), spec.reflectance.toFixed(4), spec.coating, spec.roughness.toFixed(4)]);
      if (matKeyMap.has(key)) return matKeyMap.get(key);
      const id = matList.length;
      matList.push(spec);
      matKeyMap.set(key, id);
      return id;
    };

    const triChunks = [];
    let totalTris = 0;
    let prioCounter = 1;

    for (const occ of snap.meshes) {
      const nTags = occ.tags?.nearest || {};
      const hasOptSpace = !!nTags.optics_optimize_space;
      const matTag = nTags.optics_material;
      const avoidTag = nTags.optics_avoid;
      if (ignoreOptimizeSpaces && hasOptSpace && !matTag && !avoidTag) continue;
      if (!matTag && !avoidTag) continue;

      const meshData = await readOccurrenceWorldMesh(device, occ, pipes, assertFresh);
      if (!meshData) continue;
      const node = findNode(occ.hash);
      const crease = Number.isFinite(node?.params?.['Crease angle']) ? node.params['Crease angle'] : 44;
      const smoothN = computeSmoothTriangleNormals(meshData.verts, meshData.indices, crease);
      const matId = matTag ? internMat(matTag.params) : internMat({Material: 'Blocker (Ideal)'});
      const flags = avoidTag ? 1 : 0;
      const prio = prioCounter++;
      const tCount = meshData.indices.length / 3;
      const chunk = new Float32Array(tCount * 24);
      const chunkU = new Uint32Array(chunk.buffer);
      for (let t = 0; t < tCount; t++) {
        const i0 = meshData.indices[3 * t], i1 = meshData.indices[3 * t + 1], i2 = meshData.indices[3 * t + 2];
        const x0 = meshData.verts[3 * i0], y0 = meshData.verts[3 * i0 + 1], z0 = meshData.verts[3 * i0 + 2];
        const o = t * 24;
        chunk[o] = x0; chunk[o + 1] = y0; chunk[o + 2] = z0; chunkU[o + 3] = matId;
        chunk[o + 4] = meshData.verts[3 * i1] - x0; chunk[o + 5] = meshData.verts[3 * i1 + 1] - y0; chunk[o + 6] = meshData.verts[3 * i1 + 2] - z0; chunkU[o + 7] = flags;
        chunk[o + 8] = meshData.verts[3 * i2] - x0; chunk[o + 9] = meshData.verts[3 * i2 + 1] - y0; chunk[o + 10] = meshData.verts[3 * i2 + 2] - z0; chunkU[o + 11] = prio;
        for (let c = 0; c < 3; c++) {
          chunk[o + 12 + c * 4] = smoothN[t * 9 + c * 3];
          chunk[o + 13 + c * 4] = smoothN[t * 9 + c * 3 + 1];
          chunk[o + 14 + c * 4] = smoothN[t * 9 + c * 3 + 2];
        }
      }
      triChunks.push(chunk);
      totalTris += tCount;
    }

    // Optional injected extracted optical mesh (for mandatory independent verification after Optimize!)
    if (injectedMesh && injectedMesh.triangleCount > 0) {
      const matId = internMat(injectedMatParams || {Material: 'PMMA'});
      const prio = prioCounter++;
      const tCount = injectedMesh.triangleCount;
      const smoothN = computeSmoothTriangleNormals(injectedMesh.vertices, injectedMesh.indices, 65);
      const chunk = new Float32Array(tCount * 24);
      const chunkU = new Uint32Array(chunk.buffer);
      for (let t = 0; t < tCount; t++) {
        const i0 = injectedMesh.indices[3 * t], i1 = injectedMesh.indices[3 * t + 1], i2 = injectedMesh.indices[3 * t + 2];
        const x0 = injectedMesh.vertices[3 * i0], y0 = injectedMesh.vertices[3 * i0 + 1], z0 = injectedMesh.vertices[3 * i0 + 2];
        const o = t * 24;
        chunk[o] = x0; chunk[o + 1] = y0; chunk[o + 2] = z0; chunkU[o + 3] = matId;
        chunk[o + 4] = injectedMesh.vertices[3 * i1] - x0; chunk[o + 5] = injectedMesh.vertices[3 * i1 + 1] - y0; chunk[o + 6] = injectedMesh.vertices[3 * i1 + 2] - z0; chunkU[o + 7] = 0;
        chunk[o + 8] = injectedMesh.vertices[3 * i2] - x0; chunk[o + 9] = injectedMesh.vertices[3 * i2 + 1] - y0; chunk[o + 10] = injectedMesh.vertices[3 * i2 + 2] - z0; chunkU[o + 11] = prio;
        for (let c = 0; c < 3; c++) {
          chunk[o + 12 + c * 4] = smoothN[t * 9 + c * 3];
          chunk[o + 13 + c * 4] = smoothN[t * 9 + c * 3 + 1];
          chunk[o + 14 + c * 4] = smoothN[t * 9 + c * 3 + 2];
        }
      }
      triChunks.push(chunk);
      totalTris += tCount;
    }

    if (!matList.length) internMat({Material: 'PMMA'});
    const allTris = new Float32Array(totalTris * 24);
    let cursor = 0;
    for (const ch of triChunks) { allTris.set(ch, cursor); cursor += ch.length; }
    const bvh = buildOpticalBVH(allTris, totalTris);

    // Pack sources, targets, materials, masks & spectral bins into one flat sceneBlob
    const totalRays = Math.max(256, Math.round(totalRaysOverride ?? owner.params.Rays ?? 16384));
    const maxBounces = clamp(Math.round(owner.params['Max bounces'] ?? 10), 1, 32);
    const raysPerSource = Math.max(64, Math.floor(totalRays / sources.length));
    const actualTotalRays = raysPerSource * sources.length;
    const targetRes = targets.length ? clamp(Math.round(targets[0].params.Resolution ?? 128), 16, 256) : 64;

    let totalEmittedW = 0;
    const srcMeta = [], allSpecBins = [];
    for (let i = 0; i < sources.length; i++) {
      const s = sources[i];
      const wm = D.world(s.nativeHash);
      const bins = spectrumBins(s.params);
      const binStart = allSpecBins.length;
      let cdf = 0;
      for (const b of bins) {
        cdf += b.weight;
        allSpecBins.push({nm: b.nm, weight: b.weight, cdf: Math.min(1, cdf)});
      }
      const pW = Math.max(0, Number(s.params.Power) || 0);
      totalEmittedW += pW;
      srcMeta.push({
        hash: s.nativeHash,
        name: s.name,
        emittedWatts: pW,
        wm,
        rayStart: i * raysPerSource,
        rayCount: raysPerSource,
        binStart,
        binCount: bins.length,
        distKind: s.params.Distribution === 'Cone' ? 1 : s.params.Distribution === 'Collimated' ? 2 : 0,
        cosCone: Math.cos(clamp(Number(s.params['Cone angle']) || 30, 0.1, 89.9) * Math.PI / 180)
      });
    }

    const maskFloats = [];
    const targMeta = [];
    let accumCursorU32 = 0;
    for (let i = 0; i < targets.length; i++) {
      const t = targets[i];
      const wm = D.world(t.nativeHash);
      const axX = mat4Dir(wm, 50, 0, 0), axY = mat4Dir(wm, 0, 50, 0);
      const areaM2 = (4 * Math.hypot(...vCross(axX, axY))) * 1e-6;
      const customMask = decodeMaskRecord(D.records(t.nativeHash)[MASK_RECORD_KEY]);
      const goalDensity = buildGoalDensity(t.params, customMask, 64);
      const hasMask = !!goalDensity && (t.params.Goal === 'Cutoff' || t.params.Goal === 'Mask');
      const maskOff = maskFloats.length;
      if (hasMask) {
        for (let k = 0; k < goalDensity.data.length; k++) maskFloats.push(goalDensity.data[k]);
      }
      targMeta.push({
        hash: t.nativeHash,
        name: t.name,
        wm, axX, axY, areaM2,
        pixelAreaM2: areaM2 / (targetRes * targetRes),
        accumOffU32: accumCursorU32,
        goalDensity,
        hasMask,
        maskOff,
        maskSize: goalDensity ? goalDensity.size : 0,
        params: {...t.params}
      });
      accumCursorU32 += targetRes * targetRes * 4;
    }

    const ledgerOffU32 = accumCursorU32;
    accumCursorU32 += sources.length * 6;
    const specHistOffU32 = accumCursorU32;
    accumCursorU32 += Math.max(1, allSpecBins.length) * 2;

    const targetOffV4 = sources.length * 5;
    const matOffV4 = targetOffV4 + targets.length * 5;
    const specBinOffV4 = matOffV4 + matList.length * 2;
    const maskOffV4 = specBinOffV4 + Math.max(1, allSpecBins.length);
    const maskVec4Count = Math.max(1, Math.ceil(maskFloats.length / 4));
    const blob = new Float32Array((maskOffV4 + maskVec4Count) * 4);

    for (let i = 0; i < srcMeta.length; i++) {
      const s = srcMeta[i], wm = s.wm, o = i * 20;
      const axX = mat4Dir(wm, 50, 0, 0), axY = mat4Dir(wm, 0, 50, 0), axZ = vNorm(mat4Dir(wm, 0, 0, 1));
      blob.set([wm[12], wm[13], wm[14], s.emittedWatts], o);
      blob.set([axX[0], axX[1], axX[2], s.distKind], o + 4);
      blob.set([axY[0], axY[1], axY[2], s.cosCone], o + 8);
      blob.set([axZ[0], axZ[1], axZ[2], s.rayStart], o + 12);
      blob.set([s.rayCount, s.binStart, s.binCount, 0], o + 16);
    }
    for (let i = 0; i < targMeta.length; i++) {
      const t = targMeta[i], wm = t.wm, o = (targetOffV4 + i * 5) * 4;
      const lenX2 = vDot(t.axX, t.axX) || 1, lenY2 = vDot(t.axY, t.axY) || 1;
      const invU = [t.axX[0] / lenX2, t.axX[1] / lenX2, t.axX[2] / lenX2];
      const invV = [t.axY[0] / lenY2, t.axY[1] / lenY2, t.axY[2] / lenY2];
      const norm = vNorm(vCross(t.axX, t.axY));
      blob.set([wm[12], wm[13], wm[14], t.hasMask ? 1 : 0], o);
      blob.set([invU[0], invU[1], invU[2], 0], o + 4);
      blob.set([invV[0], invV[1], invV[2], t.maskSize], o + 8);
      blob.set([norm[0], norm[1], norm[2], t.maskOff], o + 12);
      blob.set([t.accumOffU32, t.pixelAreaM2, (t.params['Cutoff level'] ?? 50) / 100, (t.params['Spot radius'] ?? 20) / 100], o + 16);
    }
    for (let i = 0; i < matList.length; i++) {
      const m = matList[i], o = (matOffV4 + i * 2) * 4;
      blob.set([m.kind, m.A, m.B, m.alphaPerMm], o);
      blob.set([m.reflectance, m.coating, m.roughness, i + 1], o + 4);
    }
    for (let i = 0; i < allSpecBins.length; i++) {
      const b = allSpecBins[i], o = (specBinOffV4 + i) * 4;
      blob.set([b.nm, b.weight, b.cdf, 0], o);
    }
    for (let i = 0; i < maskFloats.length; i++) blob[maskOffV4 * 4 + i] = maskFloats[i];

    // Exact integer watt scale that fits comfortably in u32 without overflow
    const wattScale = totalEmittedW > 0 ? Math.min(1e9, Math.floor(1.5e9 / totalEmittedW)) : 1e6;
    const visRayCap = Math.min(actualTotalRays, 1024);
    const segStride = maxBounces + 1;

    const cfgData = new ArrayBuffer(64);
    new Uint32Array(cfgData, 0, 12).set([
      actualTotalRays, maxBounces, bvh.nodeCount, visRayCap,
      sources.length, targets.length, matList.length, targetRes,
      targetOffV4, matOffV4, maskOffV4, ledgerOffU32
    ]);
    new Float32Array(cfgData, 48, 4).set([wattScale, specBinOffV4, specHistOffU32, seedOffset]);

    const cfgBuf = device.createBuffer({size: 64, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST});
    const nodeBuf = device.createBuffer({size: Math.max(32, bvh.nodes.byteLength), usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST});
    const triBuf = device.createBuffer({size: Math.max(96, bvh.tris.byteLength), usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST});
    const blobBuf = device.createBuffer({size: Math.max(16, blob.byteLength), usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST});
    const accumBytes = Math.max(16, accumCursorU32 * 4);
    const accumBuf = device.createBuffer({size: accumBytes, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC | GPUBufferUsage.COPY_DST});
    const visBytes = Math.max(32, visRayCap * segStride * 32);
    const visBuf = device.createBuffer({size: visBytes, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC | GPUBufferUsage.COPY_DST});
    const readAccum = device.createBuffer({size: accumBytes, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST});
    const readVis = device.createBuffer({size: visBytes, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST});

    try {
      device.queue.writeBuffer(cfgBuf, 0, cfgData);
      device.queue.writeBuffer(nodeBuf, 0, bvh.nodes);
      device.queue.writeBuffer(triBuf, 0, bvh.tris);
      device.queue.writeBuffer(blobBuf, 0, blob);
      const bg = device.createBindGroup({
        layout: pipes.rt.layout,
        entries: [
          {binding: 0, resource: {buffer: cfgBuf}},
          {binding: 1, resource: {buffer: nodeBuf}},
          {binding: 2, resource: {buffer: triBuf}},
          {binding: 3, resource: {buffer: blobBuf}},
          {binding: 4, resource: {buffer: accumBuf}},
          {binding: 5, resource: {buffer: visBuf}}
        ]
      });
      const enc = device.createCommandEncoder();
      const pass = enc.beginComputePass();
      pass.setPipeline(pipes.rt.pipe);
      pass.setBindGroup(0, bg);
      pass.dispatchWorkgroups(Math.ceil(actualTotalRays / 64));
      pass.end();
      enc.copyBufferToBuffer(accumBuf, 0, readAccum, 0, accumBytes);
      enc.copyBufferToBuffer(visBuf, 0, readVis, 0, visBytes);
      device.queue.submit([enc.finish()]);
      await Promise.all([readAccum.mapAsync(GPUMapMode.READ), readVis.mapAsync(GPUMapMode.READ)]);
      assertFresh?.();

      const accU = new Uint32Array(readAccum.getMappedRange()).slice();
      const visData = new Float32Array(readVis.getMappedRange()).slice();
      readAccum.unmap(); readVis.unmap();

      const invScale = 1 / wattScale;
      const ledgerSources = [], ledgerTerms = [];
      for (let i = 0; i < srcMeta.length; i++) {
        const b = ledgerOffU32 + i * 6;
        const uEmit = accU[b + 5];
        ledgerSources.push({hash: srcMeta[i].hash, emittedWatts: uEmit * invScale});
        ledgerTerms.push({
          sourceHash: srcMeta[i].hash,
          usefulWatts: accU[b] * invScale,
          unwantedWatts: accU[b + 1] * invScale,
          absorbedWatts: accU[b + 2] * invScale,
          escapedWatts: accU[b + 3] * invScale,
          unresolvedWatts: accU[b + 4] * invScale
        });
      }
      const ledger = summarizePowerLedger(ledgerSources, ledgerTerms);

      // Spectral efficiency curve data
      const specByNm = new Map();
      for (let i = 0; i < allSpecBins.length; i++) {
        const nm = Math.round(allSpecBins[i].nm);
        const cur = specByNm.get(nm) || {useful: 0, emitted: 0};
        cur.useful += accU[specHistOffU32 + i * 2] * invScale;
        cur.emitted += accU[specHistOffU32 + i * 2 + 1] * invScale;
        specByNm.set(nm, cur);
      }
      const spectrum = [...specByNm.entries()].sort((a, b) => a[0] - b[0]).map(([nm, v]) => ({
        nm, usefulWatts: v.useful, emittedWatts: v.emitted, efficiencyPct: v.emitted > 0 ? (v.useful / v.emitted) * 100 : 0
      }));

      // Per-Target maps & metrics
      const targetResults = [];
      for (const t of targMeta) {
        const nPx = targetRes * targetRes;
        const watts = new Float32Array(nPx), rgb = new Float32Array(nPx * 3);
        let peakPixelW = 0;
        for (let p = 0; p < nPx; p++) {
          const o = t.accumOffU32 + p * 4;
          const w = accU[o] * invScale;
          watts[p] = w;
          if (w > peakPixelW) peakPixelW = w;
          rgb[3 * p] = accU[o + 1] * invScale;
          rgb[3 * p + 1] = accU[o + 2] * invScale;
          rgb[3 * p + 2] = accU[o + 3] * invScale;
        }
        const metrics = evaluateTargetMetrics(watts, targetRes, t.pixelAreaM2, t.params, t.goalDensity);
        // Horizontal and vertical center-slice irradiance profiles for Curves!
        const midY = targetRes >> 1, midX = targetRes >> 1;
        const halfW = Math.hypot(...t.axX), halfH = Math.hypot(...t.axY);
        const profX = [], profY = [];
        for (let k = 0; k < targetRes; k++) {
          const frac = ((k + 0.5) / targetRes) * 2 - 1;
          profX.push({x: frac * halfW, irr: metrics.irr[midY * targetRes + k]});
          profY.push({x: frac * halfH, irr: metrics.irr[k * targetRes + midX]});
        }
        targetResults.push({
          hash: t.hash, name: t.name, res: targetRes, areaM2: t.areaM2,
          watts, rgb, peakPixelW, metrics, profX, profY
        });
      }

      return {
        signature: snap.signature,
        rays: actualTotalRays,
        triangles: totalTris,
        ledger,
        spectrum,
        targets: targetResults,
        visSegData: visData,
        visRayCount: visRayCap,
        visSegStride: segStride,
        verifiedFromActualMesh: true
      };
    } finally {
      cfgBuf.destroy(); nodeBuf.destroy(); triBuf.destroy(); blobBuf.destroy();
      accumBuf.destroy(); visBuf.destroy(); readAccum.destroy(); readVis.destroy();
    }
  }

  // ---------- 3D Tricubic SDF Freeform Optics Optimizer ("Optics from Empty Space") ----------

  async function executeOptimize(ownerHash, job) {
    const owner = findOwner(ownerHash);
    const device = context.device;
    if (!device) throw fail('NO_GPU_DEVICE', 'Shared WebGPU device is unavailable.');
    const sources = membersOf(ownerHash, 'source');
    const targets = membersOf(ownerHash, 'target');
    if (!sources.length) throw fail('NO_SOURCE', 'Add at least one Source before Optimize.');
    if (!targets.length) throw fail('NO_TARGET', 'Add at least one Target before Optimize.');

    const snap = context.scene.capture(ownerHash, ['Rays', 'Max bounces', 'Grid size', 'Iterations'], {includeHidden: true, includeTags: true});
    const optSpaces = snap.meshes.filter(m => m.tags?.nearest?.optics_optimize_space);
    if (!optSpaces.length) throw fail('NO_OPTIMIZE_SPACE', 'Tag at least one 3D object with Optimize Space.');

    const optTag = optSpaces[0].tags.nearest.optics_optimize_space.params;
    const optMatSpec = resolveMaterialSpec({Material: optTag.Material || 'PMMA'});
    const isMirror = optMatSpec.kind === 1;
    const shapeMode = optTag.Shape || 'Free 3D';
    const minThickMm = clamp(Number(optTag['Min thickness']) || 1.5, 0.2, 50);
    const smoothPct = clamp(Number(optTag.Smoothness) ?? 50, 0, 100);
    const maxIters = clamp(Math.round(owner.params.Iterations ?? 100), 10, 400);
    const gridMax = clamp(Math.round(owner.params['Grid size'] ?? 44), 16, 72);

    const primaryTarget = targets[0];
    const customMask = decodeMaskRecord(D.records(primaryTarget.nativeHash)[MASK_RECORD_KEY]);
    if (primaryTarget.params.Goal === 'Mask' && (!customMask || customMask.sum <= 0)) {
      throw fail('MASK_REQUIRED', 'Load or set a Target mask image before Optimize.');
    }
    const goalDensity = buildGoalDensity(primaryTarget.params, customMask, 64);
    if (!goalDensity) throw fail('MASK_REQUIRED', 'Target goal has no lit area.');

    const assertFresh = () => {
      if (job.cancelled) throw fail('CANCELLED', 'Optimization cancelled.');
      if (context.device !== device) throw fail('DEVICE_LOST', 'WebGPU device changed.');
      const curSig = context.scene.signature(ownerHash, ['Rays', 'Max bounces', 'Grid size', 'Iterations'], {includeHidden: true, includeTags: true});
      if (curSig !== snap.signature) throw fail('STALE_SCENE', 'Scene changed during optimization.');
    };

    const pipes = await getComputePipelines(device, computePipeCache);
    assertFresh();

    // 1. Compute combined world AABB of all Optimize Space geometries
    let bMin = [Infinity, Infinity, Infinity], bMax = [-Infinity, -Infinity, -Infinity];
    for (const occ of optSpaces) {
      const m = await readOccurrenceWorldMesh(device, occ, pipes, assertFresh);
      if (!m) continue;
      for (let i = 0; i < m.verts.length; i += 3) {
        if (m.verts[i] < bMin[0]) bMin[0] = m.verts[i]; if (m.verts[i] > bMax[0]) bMax[0] = m.verts[i];
        if (m.verts[i + 1] < bMin[1]) bMin[1] = m.verts[i + 1]; if (m.verts[i + 1] > bMax[1]) bMax[1] = m.verts[i + 1];
        if (m.verts[i + 2] < bMin[2]) bMin[2] = m.verts[i + 2]; if (m.verts[i + 2] > bMax[2]) bMax[2] = m.verts[i + 2];
      }
    }
    const ext = [Math.max(1, bMax[0] - bMin[0]), Math.max(1, bMax[1] - bMin[1]), Math.max(1, bMax[2] - bMin[2])];
    const maxExt = Math.max(ext[0], ext[1], ext[2]);
    const innerCells = Math.max(12, gridMax - 4);
    const pitch = maxExt / innerCells;
    const nx = Math.max(12, Math.ceil(ext[0] / pitch) + 4);
    const ny = Math.max(12, Math.ceil(ext[1] / pitch) + 4);
    const nz = Math.max(12, Math.ceil(ext[2] / pitch) + 4);
    const boxOrigin = [bMin[0] - 2 * pitch, bMin[1] - 2 * pitch, bMin[2] - 2 * pitch];
    const gridCount = nx * ny * nz;

    // 2. GPU voxelize Optimize Space & Fixed Obstacles to compute domain containment SDF
    const domOcc = new Uint8Array(gridCount);
    for (const occ of optSpaces) {
      await voxelizeOccurrenceInto(device, occ, boxOrigin, pitch, nx, ny, nz, pipes, domOcc, assertFresh);
    }
    let domCount = 0;
    for (let i = 0; i < gridCount; i++) domCount += domOcc[i];
    if (domCount < 8) {
      // Fallback: fill interior box if Optimize Space was a thin open sheet
      for (let z = 2; z < nz - 2; z++) for (let y = 2; y < ny - 2; y++) for (let x = 2; x < nx - 2; x++) {
        domOcc[x + nx * (y + ny * z)] = 1;
      }
    }

    // Subtract fixed blockers/avoid from allowed Optimize Space
    const fixedOcc = new Uint8Array(gridCount);
    const fixedTriChunks = [];
    let fixedTriCount = 0;
    for (const occ of snap.meshes) {
      const nTags = occ.tags?.nearest || {};
      if (nTags.optics_optimize_space && !nTags.optics_avoid && !nTags.optics_material) continue;
      if (!nTags.optics_avoid && !nTags.optics_material) continue;
      const isAvoid = !!nTags.optics_avoid;
      const isBlocker = nTags.optics_material && resolveMaterialSpec(nTags.optics_material.params).kind === 2;
      if (isAvoid || isBlocker) {
        await voxelizeOccurrenceInto(device, occ, boxOrigin, pitch, nx, ny, nz, pipes, fixedOcc, assertFresh);
        const m = await readOccurrenceWorldMesh(device, occ, pipes, assertFresh);
        if (m) {
          const tc = m.indices.length / 3;
          const ch = new Float32Array(tc * 24);
          const chU = new Uint32Array(ch.buffer);
          for (let t = 0; t < tc; t++) {
            const i0 = m.indices[3 * t], i1 = m.indices[3 * t + 1], i2 = m.indices[3 * t + 2];
            const x0 = m.verts[3 * i0], y0 = m.verts[3 * i0 + 1], z0 = m.verts[3 * i0 + 2];
            const o = t * 24;
            ch[o] = x0; ch[o + 1] = y0; ch[o + 2] = z0; chU[o + 3] = isAvoid ? 1 : 2;
            ch[o + 4] = m.verts[3 * i1] - x0; ch[o + 5] = m.verts[3 * i1 + 1] - y0; ch[o + 6] = m.verts[3 * i1 + 2] - z0;
            ch[o + 8] = m.verts[3 * i2] - x0; ch[o + 9] = m.verts[3 * i2 + 1] - y0; ch[o + 10] = m.verts[3 * i2 + 2] - z0;
          }
          fixedTriChunks.push(ch);
          fixedTriCount += tc;
        }
      }
    }
    for (let i = 0; i < gridCount; i++) if (fixedOcc[i]) domOcc[i] = 0;
    const domainSdf = computeSignedDistanceFromOccupancy(domOcc, nx, ny, nz);

    // 3. Smart Auto-Seed from Empty Space (Bidirectional Source <-> Target orientation!)
    const boxCenter = [(bMin[0] + bMax[0]) * 0.5, (bMin[1] + bMax[1]) * 0.5, (bMin[2] + bMax[2]) * 0.5];
    const s0wm = D.world(sources[0].nativeHash);
    const t0wm = D.world(primaryTarget.nativeHash);
    const srcPos = [s0wm[12], s0wm[13], s0wm[14]];
    const targPos = [t0wm[12], t0wm[13], t0wm[14]];
    const dIn = vNorm([boxCenter[0] - srcPos[0], boxCenter[1] - srcPos[1], boxCenter[2] - srcPos[2]]);
    const dOut = vNorm([targPos[0] - boxCenter[0], targPos[1] - boxCenter[1], targPos[2] - boxCenter[2]]);
    const turnCos = vDot(dIn, dOut);

    const sdfInit = new Float32Array(gridCount);
    if (isMirror) {
      // Bidirectional half-vector reflector slab inside Optimize Space facing halfway between -dIn and dOut!
      const rawBis = [dOut[0] - dIn[0], dOut[1] - dIn[1], dOut[2] - dIn[2]];
      const bisLen = Math.hypot(...rawBis);
      const nMirror = bisLen > 1e-4 ? [rawBis[0] / bisLen, rawBis[1] / bisLen, rawBis[2] / bisLen] : [-dIn[0], -dIn[1], -dIn[2]];
      const slabThickVox = Math.max(2.5, (minThickMm / pitch) * 1.5);
      for (let z = 0; z < nz; z++) for (let y = 0; y < ny; y++) for (let x = 0; x < nx; x++) {
        const i = x + nx * (y + ny * z);
        const wx = boxOrigin[0] + x * pitch - boxCenter[0];
        const wy = boxOrigin[1] + y * pitch - boxCenter[1];
        const wz = boxOrigin[2] + z * pitch - boxCenter[2];
        // Plane passes through boxCenter; solid sits directly behind the reflecting face
        const signedMm = wx * nMirror[0] + wy * nMirror[1] + wz * nMirror[2];
        const dVox = signedMm / pitch;
        // Solid for -slabThickVox <= dVox <= 0
        const slab = Math.max(dVox, -(dVox + slabThickVox));
        sdfInit[i] = Math.max(slab, domainSdf[i] + 0.8);
      }
    } else if (turnCos < 0.65) {
      // Sharp bend (>50 deg) in dielectric -> seed a smooth TIR prism angled along the reflection bisector!
      const rawBis = [dOut[0] - dIn[0], dOut[1] - dIn[1], dOut[2] - dIn[2]];
      const nTir = vNorm(Math.hypot(...rawBis) > 1e-4 ? rawBis : [0, 1, 0]);
      for (let z = 0; z < nz; z++) for (let y = 0; y < ny; y++) for (let x = 0; x < nx; x++) {
        const i = x + nx * (y + ny * z);
        const wx = boxOrigin[0] + x * pitch - boxCenter[0];
        const wy = boxOrigin[1] + y * pitch - boxCenter[1];
        const wz = boxOrigin[2] + z * pitch - boxCenter[2];
        const dPlane = (wx * nTir[0] + wy * nTir[1] + wz * nTir[2]) / pitch;
        // Cut off half behind the TIR plane so light enters front face, hits TIR diagonal, exits toward Target!
        sdfInit[i] = Math.max(domainSdf[i] + 1.0, -dPlane - 0.5);
      }
    } else {
      // Standard dielectric illumination / focusing / shaping -> centered smooth slab (~62% thickness along ray axis)
      // inside Optimize Space so BOTH entry and exit faces can freely bow outward or carve inward!
      const halfThickMm = Math.max(minThickMm * 1.5, Math.min(ext[0], ext[1], ext[2]) * 0.32);
      const inset = clamp(Math.min(nx, ny, nz) * 0.05, 0.8, 1.8);
      for (let z = 0; z < nz; z++) for (let y = 0; y < ny; y++) for (let x = 0; x < nx; x++) {
        const i = x + nx * (y + ny * z);
        const wx = boxOrigin[0] + x * pitch - boxCenter[0];
        const wy = boxOrigin[1] + y * pitch - boxCenter[1];
        const wz = boxOrigin[2] + z * pitch - boxCenter[2];
        const alongRay = Math.abs(wx * dIn[0] + wy * dIn[1] + wz * dIn[2]);
        const slab = (alongRay - halfThickMm) / pitch;
        sdfInit[i] = clamp(Math.max(domainSdf[i] + inset, slab), -6, 6);
      }
    }
    applyMoldableProjection(sdfInit, nx, ny, nz, shapeMode);

    // 4. Build optimization ray bundle + initial Optimal Transport goal pairing
    const optRayCount = 4096;
    const raysPerSrc = Math.max(256, Math.floor(optRayCount / sources.length));
    const actualOptRays = raysPerSrc * sources.length;
    const isPointToPoint = primaryTarget.params.Goal === 'Point-to-Point';
    const invertMap = primaryTarget.params.Mapping === 'Inverted';

    const tAxX = mat4Dir(t0wm, 50, 0, 0), tAxY = mat4Dir(t0wm, 0, 50, 0);
    const tOrig = [t0wm[12], t0wm[13], t0wm[14]];
    const tLenX2 = vDot(tAxX, tAxX) || 1, tLenY2 = vDot(tAxY, tAxY) || 1;
    const tInvU = [tAxX[0] / tLenX2, tAxX[1] / tLenX2, tAxX[2] / tLenX2];
    const tInvV = [tAxY[0] / tLenY2, tAxY[1] / tLenY2, tAxY[2] / tLenY2];
    const tNorm = vNorm(vCross(tAxX, tAxY));
    const targetScale = Math.max(10, Math.hypot(...tAxX), Math.hypot(...tAxY));

    const targetSampleUV = isPointToPoint ? null : sampleDensityPoints2D(goalDensity, actualOptRays);

    // Generate deterministic stratified source rays (golden R2 + low-discrepancy solid angle)
    const rayGoalsData = new Float32Array(actualOptRays * 12); // 3 vec4f per ray
    const initRayUV = new Float32Array(actualOptRays * 2);
    const g = 1.324717957244746, a1 = 1 / g, a2 = 1 / (g * g);
    const g3 = 1.2207440846057595, b1 = 1 / g3, b2 = 1 / (g3 * g3);
    let rCursor = 0;
    for (const s of sources) {
      const swm = D.world(s.nativeHash);
      const sOrig = [swm[12], swm[13], swm[14]];
      const sAxX = mat4Dir(swm, 50, 0, 0), sAxY = mat4Dir(swm, 0, 50, 0), sAxZ = vNorm(mat4Dir(swm, 0, 0, 1));
      const uX = vNorm(sAxX), uY = vNorm(sAxY);
      const dKind = s.params.Distribution === 'Cone' ? 1 : s.params.Distribution === 'Collimated' ? 2 : 0;
      const cosMax = Math.cos(clamp(Number(s.params['Cone angle']) || 30, 0.1, 89.9) * Math.PI / 180);
      const nm = clamp(Number(s.params.Wavelength) || 550, 200, 2000);
      const wRay = Math.max(0.01, Number(s.params.Power) || 1) / raysPerSrc;

      for (let i = 0; i < raysPerSrc; i++) {
        const u = ((0.5 + a1 * (i + 1)) % 1) * 2 - 1;
        const v = ((0.5 + a2 * (i + 1)) % 1) * 2 - 1;
        const ro = [sOrig[0] + sAxX[0] * u + sAxY[0] * v, sOrig[1] + sAxX[1] * u + sAxY[1] * v, sOrig[2] + sAxX[2] * u + sAxY[2] * v];
        const r1 = (0.5 + b1 * (i + 1)) % 1, r2 = (0.5 + b2 * (i + 1)) % 1;
        let rd = sAxZ;
        if (dKind === 0) {
          const rad = Math.sqrt(r1), phi = 6.2831853 * r2, z = Math.sqrt(Math.max(0, 1 - r1));
          rd = vNorm([uX[0] * rad * Math.cos(phi) + uY[0] * rad * Math.sin(phi) + sAxZ[0] * z,
                      uX[1] * rad * Math.cos(phi) + uY[1] * rad * Math.sin(phi) + sAxZ[1] * z,
                      uX[2] * rad * Math.cos(phi) + uY[2] * rad * Math.sin(phi) + sAxZ[2] * z]);
        } else if (dKind === 1) {
          const cosT = 1 - r1 * (1 - cosMax), sinT = Math.sqrt(Math.max(0, 1 - cosT * cosT)), phi = 6.2831853 * r2;
          rd = vNorm([uX[0] * sinT * Math.cos(phi) + uY[0] * sinT * Math.sin(phi) + sAxZ[0] * cosT,
                      uX[1] * sinT * Math.cos(phi) + uY[1] * sinT * Math.sin(phi) + sAxZ[1] * cosT,
                      uX[2] * sinT * Math.cos(phi) + uY[2] * sinT * Math.sin(phi) + sAxZ[2] * cosT]);
        }
        const o = rCursor * 12;
        rayGoalsData[o] = ro[0]; rayGoalsData[o + 1] = ro[1]; rayGoalsData[o + 2] = ro[2]; rayGoalsData[o + 3] = wRay * actualOptRays;
        rayGoalsData[o + 4] = rd[0]; rayGoalsData[o + 5] = rd[1]; rayGoalsData[o + 6] = rd[2]; rayGoalsData[o + 7] = nm;
        // Initial target UV pairing
        let gu, gv;
        if (isPointToPoint) {
          gu = (invertMap ? -u : u) * 0.85;
          gv = (invertMap ? -v : v) * 0.85;
        } else {
          // Project straight ray onto Target plane for initial spatial pairing
          const den = vDot(rd, tNorm);
          if (Math.abs(den) > 1e-4) {
            const tt = vDot([tOrig[0] - ro[0], tOrig[1] - ro[1], tOrig[2] - ro[2]], tNorm) / den;
            const d = [ro[0] + rd[0] * Math.max(10, tt) - tOrig[0], ro[1] + rd[1] * Math.max(10, tt) - tOrig[1], ro[2] + rd[2] * Math.max(10, tt) - tOrig[2]];
            initRayUV[2 * rCursor] = clamp(vDot(d, tInvU), -3, 3);
            initRayUV[2 * rCursor + 1] = clamp(vDot(d, tInvV), -3, 3);
          } else {
            initRayUV[2 * rCursor] = u; initRayUV[2 * rCursor + 1] = v;
          }
          gu = targetSampleUV[2 * rCursor];
          gv = targetSampleUV[2 * rCursor + 1];
        }
        rayGoalsData[o + 8] = tOrig[0] + tAxX[0] * gu + tAxY[0] * gv;
        rayGoalsData[o + 9] = tOrig[1] + tAxX[1] * gu + tAxY[1] * gv;
        rayGoalsData[o + 10] = tOrig[2] + tAxX[2] * gu + tAxY[2] * gv;
        rayGoalsData[o + 11] = 0; // primary target index
        rCursor++;
      }
    }

    // Initial OT match before iteration 1 so nearby rays go to nearby target points!
    if (!isPointToPoint) {
      const perm = matchOptimalTransport2D(initRayUV, targetSampleUV, 0);
      for (let i = 0; i < actualOptRays; i++) {
        const ti = perm[i];
        const gu = targetSampleUV[2 * ti], gv = targetSampleUV[2 * ti + 1];
        const o = i * 12;
        rayGoalsData[o + 8] = tOrig[0] + tAxX[0] * gu + tAxY[0] * gv;
        rayGoalsData[o + 9] = tOrig[1] + tAxX[1] * gu + tAxY[1] * gv;
        rayGoalsData[o + 10] = tOrig[2] + tAxX[2] * gu + tAxY[2] * gv;
      }
    }

    // Build fixedBlob: target descriptor (4 vec4f) + optional fixed BVH (nodes + compact 3-vec4f tris)
    let fixedBvh = {nodes: new Float32Array(0), tris: new Float32Array(0), nodeCount: 0, triCount: 0};
    if (fixedTriCount > 0) {
      const fAll = new Float32Array(fixedTriCount * 24);
      let fc = 0; for (const ch of fixedTriChunks) { fAll.set(ch, fc); fc += ch.length; }
      fixedBvh = buildOpticalBVH(fAll, fixedTriCount);
    }
    const bvhNodeOffV4 = 4;
    const bvhTriOffV4 = bvhNodeOffV4 + fixedBvh.nodeCount * 2;
    const fixedBlob = new Float32Array((bvhTriOffV4 + Math.max(1, fixedBvh.triCount) * 3) * 4);
    fixedBlob.set([tOrig[0], tOrig[1], tOrig[2], 0], 0);
    fixedBlob.set([tInvU[0], tInvU[1], tInvU[2], 0], 4);
    fixedBlob.set([tInvV[0], tInvV[1], tInvV[2], 0], 8);
    fixedBlob.set([tNorm[0], tNorm[1], tNorm[2], 0], 12);
    if (fixedBvh.nodeCount > 0) {
      fixedBlob.set(fixedBvh.nodes, bvhNodeOffV4 * 4);
      for (let t = 0; t < fixedBvh.triCount; t++) {
        const srcO = t * 24, dstO = (bvhTriOffV4 + t * 3) * 4;
        fixedBlob.set(fixedBvh.tris.subarray(srcO, srcO + 12), dstO);
      }
    }

    // Allocate GPU buffers for the 3D SDF optimization loop
    const optCfgBuf = device.createBuffer({size: 80, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST});
    const stepCfgBuf = device.createBuffer({size: 48, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST});
    const sdfBuf = device.createBuffer({size: gridCount * 4, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC | GPUBufferUsage.COPY_DST});
    const sdfOutBuf = device.createBuffer({size: gridCount * 4, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC | GPUBufferUsage.COPY_DST});
    const domBuf = device.createBuffer({size: gridCount * 4, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST});
    const goalBuf = device.createBuffer({size: rayGoalsData.byteLength, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST});
    const fixedBuf = device.createBuffer({size: fixedBlob.byteLength, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST});
    const gradBytes = (gridCount + 4) * 4;
    const gradBuf = device.createBuffer({size: gradBytes, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC | GPUBufferUsage.COPY_DST});
    const adamMBuf = device.createBuffer({size: gridCount * 4, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST});
    const adamVBuf = device.createBuffer({size: gridCount * 4, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST});
    const hitBytes = actualOptRays * 16;
    const hitBuf = device.createBuffer({size: hitBytes, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC});
    const readStats = device.createBuffer({size: 16, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST});
    const readHits = device.createBuffer({size: hitBytes, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST});
    const readSdf = device.createBuffer({size: gridCount * 4, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST});

    const gradScale = 16384;
    const baseIor = refractiveIndexAt(optMatSpec, clamp(Number(sources[0].params.Wavelength) || 550, 200, 2000));
    const history = [];
    let bestLoss = Infinity;
    let bestSdf = sdfInit.slice();

    try {
      device.queue.writeBuffer(sdfBuf, 0, sdfInit);
      device.queue.writeBuffer(domBuf, 0, domainSdf);
      device.queue.writeBuffer(goalBuf, 0, rayGoalsData);
      device.queue.writeBuffer(fixedBuf, 0, fixedBlob);

      const optCfg = new ArrayBuffer(80);
      new Uint32Array(optCfg, 0, 4).set([nx, ny, nz, actualOptRays]);
      new Float32Array(optCfg, 16, 4).set([boxOrigin[0], boxOrigin[1], boxOrigin[2], pitch]);
      new Float32Array(optCfg, 32, 4).set([baseIor, isMirror ? 1 : 0, Math.min(6, owner.params['Max bounces'] || 6), gradScale]);
      new Float32Array(optCfg, 48, 4).set([0, 1, fixedBvh.nodeCount, bvhTriOffV4]);
      new Float32Array(optCfg, 64, 4).set([targetScale, 1.8, 4.5, bvhNodeOffV4]);
      device.queue.writeBuffer(optCfgBuf, 0, optCfg);

      const optBG = device.createBindGroup({
        layout: pipes.opt.layout,
        entries: [
          {binding: 0, resource: {buffer: optCfgBuf}},
          {binding: 1, resource: {buffer: sdfBuf}},
          {binding: 2, resource: {buffer: goalBuf}},
          {binding: 3, resource: {buffer: fixedBuf}},
          {binding: 4, resource: {buffer: gradBuf}},
          {binding: 5, resource: {buffer: hitBuf}}
        ]
      });
      const stepBG = device.createBindGroup({
        layout: pipes.step.layout,
        entries: [
          {binding: 0, resource: {buffer: stepCfgBuf}},
          {binding: 1, resource: {buffer: sdfBuf}},
          {binding: 2, resource: {buffer: sdfOutBuf}},
          {binding: 3, resource: {buffer: domBuf}},
          {binding: 4, resource: {buffer: gradBuf}},
          {binding: 5, resource: {buffer: adamMBuf}},
          {binding: 6, resource: {buffer: adamVBuf}}
        ]
      });

      const smoothW = 0.012 + (smoothPct / 100) * 0.065;
      const eikW = 0.06;
      const beta1 = 0.85, beta2 = 0.99;
      let st = states.get(ownerHash);
      if (!st) states.set(ownerHash, st = {device});

      for (let iter = 1; iter <= maxIters; iter++) {
        assertFresh();
        // Cosine learning rate decay for fast initial sculpting and crisp final convergence
        const lr = 0.18 * (0.12 + 0.88 * 0.5 * (1 + Math.cos(Math.PI * (iter - 1) / maxIters)));
        const bc1 = 1 - Math.pow(beta1, iter), bc2 = 1 - Math.pow(beta2, iter);
        const sCfg = new ArrayBuffer(48);
        new Uint32Array(sCfg, 0, 4).set([nx, ny, nz, iter]);
        new Float32Array(sCfg, 16, 4).set([lr, smoothW, eikW, 1 / (gradScale * 8.0)]);
        new Float32Array(sCfg, 32, 4).set([beta1, beta2, bc1, bc2]);
        device.queue.writeBuffer(stepCfgBuf, 0, sCfg);

        const needReadStats = (iter === 1 || iter === maxIters || iter % 5 === 0);
        const needOtRematch = !isPointToPoint && (iter % 10 === 0 && iter < maxIters - 6);
        const needMoldSync = (shapeMode !== 'Free 3D' && iter % 4 === 0) || iter === maxIters || (iter % 10 === 0);

        const enc = device.createCommandEncoder();
        enc.clearBuffer(gradBuf, 0, gradBytes);
        const p1 = enc.beginComputePass();
        p1.setPipeline(pipes.opt.pipe);
        p1.setBindGroup(0, optBG);
        p1.dispatchWorkgroups(Math.ceil(actualOptRays / 64));
        p1.end();

        const p2 = enc.beginComputePass();
        p2.setPipeline(pipes.step.pipe);
        p2.setBindGroup(0, stepBG);
        p2.dispatchWorkgroups(Math.ceil(gridCount / 64));
        p2.end();
        enc.copyBufferToBuffer(sdfOutBuf, 0, sdfBuf, 0, gridCount * 4);

        if (needReadStats) enc.copyBufferToBuffer(gradBuf, gridCount * 4, readStats, 0, 16);
        if (needOtRematch) enc.copyBufferToBuffer(hitBuf, 0, readHits, 0, hitBytes);
        if (needMoldSync) enc.copyBufferToBuffer(sdfBuf, 0, readSdf, 0, gridCount * 4);
        device.queue.submit([enc.finish()]);

        if (needReadStats || needOtRematch || needMoldSync) {
          const maps = [];
          if (needReadStats) maps.push(readStats.mapAsync(GPUMapMode.READ));
          if (needOtRematch) maps.push(readHits.mapAsync(GPUMapMode.READ));
          if (needMoldSync) maps.push(readSdf.mapAsync(GPUMapMode.READ));
          await Promise.all(maps);
          assertFresh();

          let meanLoss = null, hitFrac = null;
          if (needReadStats) {
            const sI = new Int32Array(readStats.getMappedRange());
            meanLoss = (sI[0] / 1000) / actualOptRays;
            hitFrac = sI[1] / actualOptRays;
            readStats.unmap();
            history.push({iter, loss: meanLoss, hitPct: hitFrac * 100});
            job.progress = `${iter}/${maxIters} · ${Math.round(hitFrac * 100)}%`;
            context.requestAttributes?.();
          }

          if (needOtRematch) {
            const hF = new Float32Array(readHits.getMappedRange());
            const curUV = new Float32Array(actualOptRays * 2);
            for (let i = 0; i < actualOptRays; i++) {
              curUV[2 * i] = hF[4 * i];
              curUV[2 * i + 1] = hF[4 * i + 1];
            }
            readHits.unmap();
            const perm = matchOptimalTransport2D(curUV, targetSampleUV, iter);
            for (let i = 0; i < actualOptRays; i++) {
              const ti = perm[i];
              const gu = targetSampleUV[2 * ti], gv = targetSampleUV[2 * ti + 1];
              const o = i * 12;
              rayGoalsData[o + 8] = tOrig[0] + tAxX[0] * gu + tAxY[0] * gv;
              rayGoalsData[o + 9] = tOrig[1] + tAxX[1] * gu + tAxY[1] * gv;
              rayGoalsData[o + 10] = tOrig[2] + tAxX[2] * gu + tAxY[2] * gv;
            }
            device.queue.writeBuffer(goalBuf, 0, rayGoalsData);
          }

          if (needMoldSync) {
            const curSdf = new Float32Array(readSdf.getMappedRange()).slice();
            readSdf.unmap();
            let modified = false;
            if (shapeMode !== 'Free 3D') {
              applyMoldableProjection(curSdf, nx, ny, nz, shapeMode);
              modified = true;
            }
            if (iter % 12 === 0 || iter === maxIters) {
              enforceMinThickness(curSdf, domainSdf, nx, ny, nz, minThickMm / pitch);
              modified = true;
            }
            if (modified) device.queue.writeBuffer(sdfBuf, 0, curSdf);

            // Track best SDF candidate
            if (meanLoss !== null && meanLoss < bestLoss) {
              bestLoss = meanLoss;
              bestSdf = curSdf.slice();
            }

            // Live visual evolution preview directly inside viewport!
            if (iter % 15 === 0 && iter < maxIters) {
              const liveMesh = extractSmoothSDFMesh(curSdf, nx, ny, nz, boxOrigin, pitch, 1);
              if (liveMesh) {
                st.device = device;
                uploadPreviewMesh(device, st, liveMesh, isMirror);
                // Quick live ray & target heatmap preview
                try {
                  const quickRes = await executeDirectSolve(ownerHash, {
                    injectedMesh: liveMesh,
                    injectedMatParams: {Material: optTag.Material || 'PMMA'},
                    ignoreOptimizeSpaces: true,
                    totalRaysOverride: 2048,
                    seedOffset: iter,
                    assertFresh
                  });
                  st.result = quickRes;
                  st.visSegData = quickRes.visSegData;
                  st.visRayCount = quickRes.visRayCount;
                  st.visSegStride = quickRes.visSegStride;
                  rebuildRayBuffer(ownerHash);
                  rebuildTargetMaps(ownerHash);
                } catch {}
                context.requestDraw?.();
              }
            }
          }
        }
      }

      // Extract final high-resolution smooth watertight optical mesh from best SDF
      job.progress = 'Extracting mesh...';
      context.requestAttributes?.();
      const finalMesh = extractSmoothSDFMesh(bestSdf, nx, ny, nz, boxOrigin, pitch, nx <= 40 ? 2 : 1);
      if (!finalMesh || !finalMesh.triangleCount) {
        throw fail('EMPTY_RESULT_MESH', 'Optimization produced no solid optical geometry.');
      }

      // MANDATORY INDEPENDENT CERTIFICATION: fresh full-ray direct Solve on actual extracted triangles!
      job.progress = 'Verifying mesh...';
      context.requestAttributes?.();
      const verified = await executeDirectSolve(ownerHash, {
        injectedMesh: finalMesh,
        injectedMatParams: {Material: optTag.Material || 'PMMA'},
        ignoreOptimizeSpaces: true,
        seedOffset: 777,
        assertFresh
      });

      return {
        mesh: finalMesh,
        materialName: optTag.Material || 'PMMA',
        isMirror,
        shapeMode,
        gridDims: [nx, ny, nz],
        pitchMm: pitch,
        history,
        verified
      };
    } finally {
      optCfgBuf.destroy(); stepCfgBuf.destroy(); sdfBuf.destroy(); sdfOutBuf.destroy(); domBuf.destroy();
      goalBuf.destroy(); fixedBuf.destroy(); gradBuf.destroy(); adamMBuf.destroy();
      adamVBuf.destroy(); hitBuf.destroy(); readStats.destroy(); readHits.destroy(); readSdf.destroy();
    }
  }

  // ---------- Job Runner (Solve Frame, Solve Animation, Optimize, Stop) ----------

  function startJob(ownerHash, kind, fn) {
    findOwner(ownerHash);
    let st = states.get(ownerHash);
    if (!st) states.set(ownerHash, st = {device: context.device});
    if (st.job && ['queued', 'solving'].includes(st.job.state)) {
      throw fail('BUSY', 'Another Optics calculation is already running.');
    }
    const job = {
      id: ownerHash + ':' + Date.now() + ':' + Math.random().toString(36).slice(2, 6),
      kind, state: 'solving', progress: 'Starting...', cancelled: false, error: null, done: null
    };
    st.job = job;
    context.requestAttributes?.();

    job.done = (async () => {
      try {
        const res = await fn(job, st);
        if (job.cancelled) { job.state = 'cancelled'; return null; }
        job.state = 'completed';
        job.progress = '';
        st.seriesCache?.clear();
        context.requestAttributes?.();
        context.requestDraw?.();
        return res;
      } catch (err) {
        if (job.cancelled || err?.code === 'CANCELLED') {
          job.state = 'cancelled';
          job.progress = '';
        } else {
          job.state = 'failed';
          job.error = err;
          job.progress = '';
        }
        context.requestAttributes?.();
        throw err;
      }
    })();

    // Prevent unhandled rejection when triggered asynchronously via UI button
    job.done.catch(() => {});
    return job;
  }

  function runSolveFrame(ownerHash) {
    const job = startJob(ownerHash, 'solve-frame', async (j, st) => {
      const device = context.device;
      const snapSig = context.scene.signature(ownerHash, ['Rays', 'Max bounces'], {includeHidden: true, includeTags: true});
      const assertFresh = () => {
        if (j.cancelled) throw fail('CANCELLED', 'Solve cancelled.');
        if (context.device !== device) throw fail('DEVICE_LOST', 'WebGPU device changed.');
        if (context.scene.signature(ownerHash, ['Rays', 'Max bounces'], {includeHidden: true, includeTags: true}) !== snapSig) {
          throw fail('STALE_SCENE', 'Scene changed during solve.');
        }
      };
      j.progress = 'Tracing rays...';
      context.requestAttributes?.();
      const res = await executeDirectSolve(ownerHash, {assertFresh});
      st.device = device;
      st.result = res;
      st.visSegData = res.visSegData;
      st.visRayCount = res.visRayCount;
      st.visSegStride = res.visSegStride;
      st.optimized = null;
      st.previewVertBuf?.destroy(); st.previewVertBuf = null; st.previewIdxBuf?.destroy(); st.previewIdxBuf = null;
      rebuildRayBuffer(ownerHash);
      rebuildTargetMaps(ownerHash);
      for (const sc of membersOf(ownerHash, 'screen')) updateScreenMap(device, st, sc);
      return summarizeResult(ownerHash, res);
    });
    return {jobId: job.id, kind: job.kind, state: job.state, done: job.done};
  }

  function runSolveAnimation(ownerHash, {firstFrame, lastFrame} = {}) {
    const tl = context.animation.timeline();
    const totalFrames = Number.isInteger(tl.total) ? tl.total : (Number.isInteger(tl.endFrame) ? tl.endFrame : 120);
    const startF = Number.isInteger(firstFrame) ? clamp(firstFrame, 0, totalFrames) : 0;
    const endF = Number.isInteger(lastFrame) ? clamp(lastFrame, startF, totalFrames) : totalFrames;
    const origFrame = tl.frame ?? 0;
    D.pause?.();
    const job = startJob(ownerHash, 'solve-animation', async (j, st) => {
      // Yield once so plugins.command returns the job handle BEFORE any native animation.seek!
      await new Promise(r => setTimeout(r, 0));
      const arch = {version: Date.now(), frames: new Map(), seriesCache: new Map()};
      archives.set(ownerHash, arch);
      let prevFrame = origFrame;
      try {
        for (let f = startF; f <= endF; f++) {
          if (j.cancelled) throw fail('CANCELLED', 'Animation sweep cancelled.');
          j.progress = `Frame ${f}/${endF}`;
          context.requestAttributes?.();
          if (f !== prevFrame) {
            await context.animation.seek(f, prevFrame, () => !j.cancelled);
            prevFrame = f;
          }
          const res = await executeDirectSolve(ownerHash, {
            assertFresh: () => { if (j.cancelled) throw fail('CANCELLED', 'Animation sweep cancelled.'); }
          });
          st.device = context.device;
          st.result = res;
          st.visSegData = res.visSegData; st.visRayCount = res.visRayCount; st.visSegStride = res.visSegStride;
          const t0 = res.targets[0];
          arch.frames.set(f, {
            frame: f,
            efficiencyPct: (res.ledger.totals.efficiency ?? 0) * 100,
            usefulWatts: res.ledger.totals.usefulWatts,
            unwantedWatts: res.ledger.totals.unwantedWatts,
            peakIrr: t0?.metrics.peakIrradiance ?? 0,
            matchPct: t0?.metrics.matchPct ?? 0
          });
          arch.seriesCache.clear();
          rebuildRayBuffer(ownerHash);
          rebuildTargetMaps(ownerHash);
          context.requestDraw?.();
        }
        return {frames: arch.frames.size, startFrame: startF, endFrame: endF};
      } finally {
        if (prevFrame !== origFrame) {
          try { await context.animation.seek(origFrame, prevFrame); } catch {}
        }
      }
    });
    return {jobId: job.id, kind: job.kind, state: job.state, done: job.done};
  }

  function runOptimize(ownerHash) {
    const job = startJob(ownerHash, 'optimize', async (j, st) => {
      const opt = await executeOptimize(ownerHash, j);
      st.device = context.device;
      st.optimized = opt;
      st.result = opt.verified;
      st.visSegData = opt.verified.visSegData;
      st.visRayCount = opt.verified.visRayCount;
      st.visSegStride = opt.verified.visSegStride;
      getViewCtrl(ownerHash).showPreview = true;
      uploadPreviewMesh(context.device, st, opt.mesh, opt.isMirror);
      rebuildRayBuffer(ownerHash);
      rebuildTargetMaps(ownerHash);
      for (const sc of membersOf(ownerHash, 'screen')) updateScreenMap(context.device, st, sc);
      return summarizeResult(ownerHash, opt.verified, opt);
    });
    return {jobId: job.id, kind: job.kind, state: job.state, done: job.done};
  }

  // ---------- Summaries, Status & Curves Series ----------

  function summarizeResult(ownerHash, res, opt = null) {
    const t0 = res.targets[0] || null;
    return {
      hash: ownerHash,
      rays: res.rays,
      triangles: res.triangles,
      verifiedFromActualMesh: res.verifiedFromActualMesh,
      ledger: {
        balanced: res.ledger.balanced,
        sourceCount: res.ledger.sourceCount,
        totals: res.ledger.totals,
        sources: res.ledger.sources
      },
      spectrum: res.spectrum,
      targets: res.targets.map(t => ({
        hash: t.hash, name: t.name, res: t.res, areaM2: t.areaM2,
        totalWatts: t.metrics.totalWatts,
        usefulWatts: t.metrics.usefulWatts,
        unwantedWatts: t.metrics.unwantedWatts,
        peakIrradiance: t.metrics.peakIrradiance,
        avgIrradiance: t.metrics.avgIrradiance,
        rmsNorm: t.metrics.rmsNorm,
        matchPct: t.metrics.matchPct,
        cutoffRatio: t.metrics.cutoffRatio
      })),
      primaryTarget: t0 ? {
        hash: t0.hash,
        peakIrradiance: t0.metrics.peakIrradiance,
        avgIrradiance: t0.metrics.avgIrradiance,
        matchPct: t0.metrics.matchPct,
        cutoffRatio: t0.metrics.cutoffRatio
      } : null,
      optimized: opt ? {
        material: opt.materialName,
        shapeMode: opt.shapeMode,
        gridDims: opt.gridDims,
        pitchMm: opt.pitchMm,
        vertices: opt.mesh.vertexCount,
        triangles: opt.mesh.triangleCount,
        volumeMm3: opt.mesh.volumeMm3,
        iterations: opt.history.length,
        initialLoss: opt.history[0]?.loss ?? null,
        finalLoss: opt.history.at(-1)?.loss ?? null,
        history: opt.history
      } : null
    };
  }

  function inspectNode(hash) {
    const n = findAny(hash), issues = [];
    if (n.type !== 'optics') {
      try { validateRelations(D.nodes, n, n.params); } catch (e) { issues.push({code: e.code, message: e.message}); }
      if (!resolveOwnerHash(n)) issues.push({code: 'OWNER_UNASSIGNED', message: 'Assign this helper to an Optics owner.'});
    }
    const oh = resolveOwnerHash(n);
    const st = oh ? states.get(oh) : null;
    const mask = n.type === 'optics_target' ? decodeMaskRecord(D.records(hash)[MASK_RECORD_KEY]) : null;
    return {
      hash,
      type: n.type,
      ownerHash: oh,
      state: st?.job?.state || (st?.result ? 'ready' : 'idle'),
      hasResult: !!st?.result,
      hasOptimized: !!st?.optimized,
      parameters: {...n.params},
      ...(n.type === 'optics' ? {
        sources: membersOf(hash, 'source').map(q => q.nativeHash),
        targets: membersOf(hash, 'target').map(q => q.nativeHash),
        screens: membersOf(hash, 'screen').map(q => q.nativeHash),
        animationFrames: archives.get(hash)?.frames.size || 0
      } : {}),
      ...(n.type === 'optics_target' ? {hasCustomMask: !!(mask && mask.sum > 0), maskSize: mask ? [mask.width, mask.height] : null} : {}),
      results: st?.result ? summarizeResult(oh, st.result, st.optimized) : null,
      issues
    };
  }

  // ---------- Create Helpers & Mask Upload ----------

  const createHelper = async (ownerHash, role) => {
    findOwner(ownerHash);
    if (!ROLES.includes(role)) throw fail('INVALID_ARGUMENT', 'Choose source, target or screen.');
    let created;
    D.transaction(() => {
      created = D.create('optics_' + role, ownerHash, role[0].toUpperCase() + role.slice(1));
      created.params.Optics = ownerHash;
      const frame = M.I();
      frame[12] = 0; frame[13] = 0;
      frame[14] = role === 'source' ? -75 : role === 'target' ? 75 : 0;
      created.creationFrame = Array.from(M.pack(frame));
      D.select(created.nativeHash, 'objects');
    });
    await context.editor.selectOwner(created.nativeHash);
    return inspectNode(created.nativeHash);
  };

  async function setTargetMask(targetHash, args) {
    const n = findAny(targetHash);
    if (n.type !== 'optics_target') throw fail('INVALID_OWNER', 'Mask applies only to an Optics Target.');
    let w, h, px;
    if (args.preset) {
      const m = generatePresetMask(args.preset, args.size || 64);
      w = m.width; h = m.height; px = m.pixels;
    } else if (args.dataUrl) {
      if (typeof document === 'undefined') throw fail('UNSUPPORTED', 'Canvas decoding unavailable in headless Node.');
      const img = new Image();
      await new Promise((res, rej) => { img.onload = res; img.onerror = () => rej(fail('INVALID_ARGUMENT', 'Invalid image data URL.')); img.src = args.dataUrl; });
      const size = clamp(Math.round(args.size || 64), 16, 128);
      const canvas = document.createElement('canvas');
      canvas.width = size; canvas.height = size;
      const ctx = canvas.getContext('2d');
      ctx.fillStyle = '#000'; ctx.fillRect(0, 0, size, size);
      ctx.drawImage(img, 0, 0, size, size);
      const id = ctx.getImageData(0, 0, size, size).data;
      w = size; h = size; px = new Uint8Array(size * size);
      // Flip Y so top of image maps to +Y (+V) of Target plane
      for (let y = 0; y < size; y++) {
        const sy = size - 1 - y;
        for (let x = 0; x < size; x++) {
          const o = (sy * size + x) * 4;
          const lum = (0.2126 * id[o] + 0.7152 * id[o + 1] + 0.0722 * id[o + 2]) * (id[o + 3] / 255);
          px[y * size + x] = clamp(Math.round(lum), 0, 255);
        }
      }
    } else if (args.width && args.height && Array.isArray(args.pixels)) {
      w = args.width; h = args.height; px = args.pixels;
    } else {
      throw fail('INVALID_ARGUMENT', 'Provide preset, dataUrl, or {width, height, pixels}.');
    }
    const encoded = encodeMaskRecord(w, h, px);
    D.transaction(() => {
      D.setRecord(targetHash, MASK_RECORD_KEY, 0, encoded);
      n.params.Goal = 'Mask';
    });
    const oh = resolveOwnerHash(n);
    if (oh) { rebuildTargetMaps(oh); context.requestDraw?.(); }
    context.requestAttributes?.();
    return {hash: targetHash, width: w, height: h, bytes: encoded.length};
  }

  function loadMaskFilePicker(targetHash) {
    const n = findAny(targetHash);
    if (n.type !== 'optics_target') throw fail('INVALID_OWNER', 'Select an Optics Target.');
    if (typeof document === 'undefined') throw fail('UNSUPPORTED', 'File picker unavailable outside browser.');
    const input = document.createElement('input');
    input.type = 'file';
    input.accept = 'image/png,image/jpeg,image/webp,image/svg+xml,image/*';
    input.onchange = () => {
      const file = input.files?.[0];
      if (!file) return;
      const reader = new FileReader();
      reader.onload = () => {
        if (typeof reader.result === 'string') {
          setTargetMask(targetHash, {dataUrl: reader.result, size: 96}).catch(e => console.error('Optics mask load failed:', e));
        }
      };
      reader.readAsDataURL(file);
    };
    input.click();
    return {opened: true};
  }

  function setDisplay(hash, args = {}) {
    const oh = resolveOwnerHash(findAny(hash));
    if (!oh) throw fail('OWNER_UNASSIGNED', 'No Optics owner found.');
    const vc = getViewCtrl(oh);
    if (typeof args.showRays === 'boolean') vc.showRays = args.showRays;
    if (typeof args.showMap === 'boolean') vc.showMap = args.showMap;
    if (typeof args.showPreview === 'boolean') vc.showPreview = args.showPreview;
    if (args.mapMode) vc.mapMode = args.mapMode;
    if (args.rayColor) vc.rayColor = args.rayColor;
    if (Number.isInteger(args.rayLimit)) vc.rayLimit = clamp(args.rayLimit, 16, 1024);
    let st = states.get(oh);
    if (!st && vc.mapMode === 'Goal' && context.device) {
      states.set(oh, st = {device: context.device});
    }
    rebuildRayBuffer(oh);
    rebuildTargetMaps(oh);
    context.requestAttributes?.();
    context.requestDraw?.();
    return {...vc};
  }

  // ---------- Register Operations (frameAI / plugins.command) ----------

  context.operations.register([
    {id: 'status', description: 'Read Optics solver status, members, and compact verified measurements.', inputSchema: emptySchema, readOnly: true, run: inspectNode},
    {id: 'inspect', description: 'Inspect Optics node parameters, links, custom mask presence and diagnostics.', inputSchema: emptySchema, readOnly: true, run: inspectNode},
    {id: 'results', description: 'Return full verified power ledger, spectral efficiency, Target irradiance metrics and optimization history.', inputSchema: emptySchema, readOnly: true, run: hash => {
      const oh = resolveOwnerHash(findAny(hash));
      const st = oh ? states.get(oh) : null;
      if (!st?.result) throw fail('NO_RESULT', 'Run solve or optimize first.');
      return summarizeResult(oh, st.result, st.optimized);
    }},
    {id: 'add-source', description: 'Add a native Source plane linked to this Optics task.', inputSchema: emptySchema, readOnly: false, run: h => createHelper(h, 'source')},
    {id: 'add-target', description: 'Add a native Target plane linked to this Optics task.', inputSchema: emptySchema, readOnly: false, run: h => createHelper(h, 'target')},
    {id: 'add-screen', description: 'Add a live rotatable Screen cross-section plane linked to this Optics task.', inputSchema: emptySchema, readOnly: false, run: h => createHelper(h, 'screen')},
    {id: 'solve', description: 'Run direct nonsequential GPU spectral ray tracing with exact 5-channel power ledger.', inputSchema: {type: 'object', properties: {wait: {type: 'boolean'}}, additionalProperties: false}, readOnly: true, run: async (hash, args = {}) => {
      const handle = runSolveFrame(hash);
      return args.wait ? await handle.done : {jobId: handle.jobId, kind: handle.kind, state: handle.state};
    }},
    {id: 'solve-animation', description: 'Sweep timeline frames with GPU ray tracing and archive Curves series (returns job handle immediately).', inputSchema: {type: 'object', properties: {firstFrame: {type: 'integer', minimum: 0}, lastFrame: {type: 'integer', minimum: 0}}, additionalProperties: false}, readOnly: true, run: (hash, args = {}) => {
      const handle = runSolveAnimation(hash, args);
      return {jobId: handle.jobId, kind: handle.kind, state: handle.state};
    }},
    {id: 'optimize', description: 'Synthesize smooth 3D freeform optics inside Optimize Space via GPU Tricubic SDF adjoint + Optimal Transport, then verify on actual extracted mesh.', inputSchema: {type: 'object', properties: {wait: {type: 'boolean'}}, additionalProperties: false}, readOnly: true, run: async (hash, args = {}) => {
      const handle = runOptimize(hash);
      return args.wait ? await handle.done : {jobId: handle.jobId, kind: handle.kind, state: handle.state};
    }},
    {id: 'stop', description: 'Cancel an active Optics solve or optimization job.', inputSchema: emptySchema, readOnly: true, run: hash => {
      const oh = resolveOwnerHash(findAny(hash));
      const st = oh ? states.get(oh) : null;
      if (st?.job && ['queued', 'solving'].includes(st.job.state)) {
        st.job.cancelled = true;
        st.job.state = 'cancelled';
        st.job.progress = '';
        context.requestAttributes?.();
        return {stopped: true};
      }
      return {stopped: false};
    }},
    {id: 'result-to-object', description: 'Publish the verified optimized optical mesh as a native Frame polygon object with Material tag in one Undo.', inputSchema: {type: 'object', properties: {name: {type: 'string'}}, additionalProperties: false}, readOnly: false, run: async (hash, args = {}) => {
      const owner = findOwner(hash);
      const st = states.get(hash);
      if (!st?.optimized?.mesh) throw fail('NO_OPTIMIZED_MESH', 'Run Optimize before publishing Result to Object.');
      const opt = st.optimized;
      const published = await D.createMesh({
        name: args.name || `${owner.name} Optic (${opt.materialName})`,
        vertices: opt.mesh.vertices,
        indices: opt.mesh.indices,
        creaseAngle: 65
      });
      const createdNode = findNode(published.hash);
      if (createdNode) {
        const uid = context.hash?.newId ? context.hash.newId() : '0b71c5' + Math.random().toString(16).slice(2).padEnd(26, '0').slice(0, 26);
        D.transaction(() => {
          createdNode.tags.push({
            kind: 'optics_material',
            uid,
            enabled: true,
            params: {Material: opt.materialName, IOR: 1.5, 'Abbe Vd': 55, Absorption: 0, Reflectance: 95, Coating: 'None', Roughness: 0}
          });
        });
      }
      // Hide translucent preview now that actual native mesh exists in scene
      getViewCtrl(hash).showPreview = false;
      context.requestAttributes?.();
      context.requestDraw?.();
      return {...published, material: opt.materialName, volumeMm3: opt.mesh.volumeMm3};
    }},
    {id: 'set-mask', description: 'Set a custom Target mask from a preset, image dataUrl, or grayscale pixel array (persisted in HASH).', inputSchema: {type: 'object', properties: {preset: {type: 'string', enum: ['cross', 'arrow', 'ece-lowbeam', 'smile', 'grid']}, dataUrl: {type: 'string'}, width: {type: 'integer', minimum: 8, maximum: 128}, height: {type: 'integer', minimum: 8, maximum: 128}, size: {type: 'integer', minimum: 16, maximum: 128}, pixels: {type: 'array', items: {type: 'number'}}}, additionalProperties: false}, readOnly: false, run: setTargetMask},
    {id: 'load-mask', description: 'Open browser file picker to load an arbitrary PNG/JPG/SVG mask image onto Target.', inputSchema: emptySchema, readOnly: false, run: loadMaskFilePicker},
    {id: 'clear-mask', description: 'Clear custom Target mask record.', inputSchema: emptySchema, readOnly: false, run: hash => {
      const n = findAny(hash);
      if (n.type !== 'optics_target') throw fail('INVALID_OWNER', 'Select an Optics Target.');
      D.transaction(() => { D.setRecord(hash, MASK_RECORD_KEY, 0, []); });
      const oh = resolveOwnerHash(n);
      if (oh) { rebuildTargetMaps(oh); context.requestDraw?.(); }
      context.requestAttributes?.();
      return {cleared: true};
    }},
    {id: 'display', description: 'Configure transient viewport display switches (rays, target map mode, ray color, preview).', inputSchema: {type: 'object', properties: {showRays: {type: 'boolean'}, showMap: {type: 'boolean'}, showPreview: {type: 'boolean'}, mapMode: {type: 'string', enum: ['Irradiance', 'Log', 'Color', 'Goal']}, rayColor: {type: 'string', enum: ['Spectrum', 'Status']}, rayLimit: {type: 'integer', minimum: 16, maximum: 1024}}, additionalProperties: false}, readOnly: true, run: (hash, args = {}) => setDisplay(hash, args)},
    {id: 'toggle-rays', description: 'Toggle 3D ray path display.', inputSchema: emptySchema, readOnly: true, run: hash => { const oh = resolveOwnerHash(findAny(hash)); return setDisplay(hash, {showRays: !getViewCtrl(oh).showRays}); }},
    {id: 'toggle-preview', description: 'Toggle translucent optimized optic preview.', inputSchema: emptySchema, readOnly: true, run: hash => { const oh = resolveOwnerHash(findAny(hash)); return setDisplay(hash, {showPreview: !getViewCtrl(oh).showPreview}); }},
    {id: 'map-irradiance', description: 'Show linear irradiance heatmap on Targets.', inputSchema: emptySchema, readOnly: true, run: hash => setDisplay(hash, {showMap: true, mapMode: 'Irradiance'})},
    {id: 'map-log', description: 'Show logarithmic irradiance heatmap on Targets.', inputSchema: emptySchema, readOnly: true, run: hash => setDisplay(hash, {showMap: true, mapMode: 'Log'})},
    {id: 'map-color', description: 'Show spectral RGB projection on Targets.', inputSchema: emptySchema, readOnly: true, run: hash => setDisplay(hash, {showMap: true, mapMode: 'Color'})},
    {id: 'map-goal', description: 'Show desired Goal / custom Mask overlay on Targets.', inputSchema: emptySchema, readOnly: true, run: hash => setDisplay(hash, {showMap: true, mapMode: 'Goal'})},
    {id: 'toggle-ray-color', description: 'Switch 3D ray coloring between Spectrum and Status.', inputSchema: emptySchema, readOnly: true, run: hash => { const oh = resolveOwnerHash(findAny(hash)); return setDisplay(hash, {rayColor: getViewCtrl(oh).rayColor === 'Status' ? 'Spectrum' : 'Status'}); }}
  ]);

  // ---------- Editor Hooks (Validation, Surface Styles, Document Invalidation, Offline Flush) ----------

  const helpers = helperGeometry();
  const helperForType = t => t === 'optics' ? helpers.owner : t === 'optics_source' ? helpers.source : t === 'optics_target' ? helpers.target : helpers.screen;

  context.editor.register({
    parameters: (n, changes) => validateRelations(D.nodes, n, {...n.params, ...changes}),
    bounds: hash => {
      const n = findNode(hash);
      return isOptics(n) ? helperForType(n.type).bounds : null;
    },
    surfaceStyle: hash => {
      const n = findNode(hash);
      if (!n?.tags?.length) return null;
      const avoid = n.tags.find(t => t.kind === 'optics_avoid' && t.enabled !== false);
      if (avoid) return {color: [0.88, 0.34, 0.28], roughness: 0.7};
      const optSp = n.tags.find(t => t.kind === 'optics_optimize_space' && t.enabled !== false);
      if (optSp) return {color: [0.42, 0.78, 0.86], roughness: 0.35};
      const mat = n.tags.find(t => t.kind === 'optics_material' && t.enabled !== false);
      if (mat) {
        const spec = resolveMaterialSpec(mat.params);
        return {color: spec.color, roughness: spec.kind === 1 ? 0.12 : spec.kind === 2 ? 0.9 : 0.18, metalness: spec.kind === 1 ? 0.85 : 0};
      }
      return null;
    },
    documentChanged: () => {
      // Live Screen update when moving a Screen without invalidating Solve!
      for (const [oh, st] of states) {
        if (!findNode(oh)) { retireOwner(oh); continue; }
        if (st.visSegData && st.device) {
          for (const sc of membersOf(oh, 'screen')) updateScreenMap(st.device, st, sc);
        }
        // Keep Target goal overlay matrices synced when moving Targets
        if (st.device && st.targetTexs?.size) {
          for (const tNode of membersOf(oh, 'target')) {
            const rec = st.targetTexs.get(tNode.nativeHash);
            if (rec) {
              const u = new Float32Array(24);
              u.set(D.world(tNode.nativeHash), 0); u[16] = 0.92;
              st.device.queue.writeBuffer(rec.uniformBuf, 0, u);
            }
          }
        }
      }
    },
    flush: async (options = {}) => {
      if (!options?.output) return;
      for (const st of states.values()) {
        if (st.job && ['queued', 'solving'].includes(st.job.state) && st.job.kind !== 'solve-animation') {
          try { await st.job.done; } catch {}
        }
      }
    }
  });

  // ---------- Attributes UI & Clickable Curves Series ----------

  const buildSeries = (oh, key, builder) => {
    const st = states.get(oh);
    if (!st) return null;
    st.seriesCache ??= new Map();
    if (st.seriesCache.has(key)) return st.seriesCache.get(key);
    const val = builder(st);
    if (val) st.seriesCache.set(key, val);
    return val;
  };

  context.attributes.register(hash => {
    const n = findAny(hash);

    if (n.type === 'optics_source') {
      return {
        hiddenFields: [
          'Optics',
          ...(n.params.Distribution === 'Cone' ? [] : ['Cone angle']),
          ...(n.params.Spectrum === 'Monochromatic' ? [] : ['Wavelength'])
        ],
        units: {Power: 'W', 'Cone angle': 'deg', Wavelength: 'nm'}
      };
    }

    if (n.type === 'optics_target') {
      const g = n.params.Goal;
      const mask = decodeMaskRecord(D.records(hash)[MASK_RECORD_KEY]);
      const hasMask = !!(mask && mask.sum > 0);
      const oh = resolveOwnerHash(n), st = oh ? states.get(oh) : null;
      const tRes = st?.result?.targets?.find(t => t.hash === hash) || null;
      return {
        hiddenFields: [
          'Optics',
          ...(g === 'Point-to-Point' ? [] : ['Source', 'Mapping']),
          ...(g === 'Cutoff' ? [] : ['Cutoff level']),
          ...(g === 'Spot' || g === 'Ring' ? [] : ['Spot radius'])
        ],
        units: {'Cutoff level': '%', 'Spot radius': '%'},
        actions: [
          {id: 'load-mask', row: 'Mask', label: hasMask ? 'Replace Mask' : 'Load Mask', hidden: g !== 'Mask'},
          {id: 'clear-mask', row: 'Mask', label: 'Clear', hidden: g !== 'Mask' || !hasMask}
        ],
        readouts: [
          {id: 't-mask', label: 'Mask', columns: [''], values: g === 'Mask' ? [hasMask ? `${mask.width}×${mask.height}` : 'None'] : null},
          {id: 't-power', label: 'Received (W)', columns: ['Useful', 'Total'], values: tRes ? [fmtNum(tRes.metrics.usefulWatts), fmtNum(tRes.metrics.totalWatts)] : null},
          {id: 't-irr', label: 'Irradiance (W/m²)', columns: ['Peak', 'Avg'], values: tRes ? [fmtNum(tRes.metrics.peakIrradiance), fmtNum(tRes.metrics.avgIrradiance)] : null,
            series: () => oh ? buildSeries(oh, 'prof-' + hash, s => {
              const tr = s.result?.targets?.find(t => t.hash === hash);
              if (!tr?.profX?.length) return null;
              return {labels: [`${n.name} X`, `${n.name} Y`], unit: 'W/m²', xLabel: 'Position', xUnit: 'mm', samples: tr.profX.map((p, i) => ({x: p.x, values: [p.irr, tr.profY[i]?.irr ?? 0]}))};
            }) : null},
          {id: 't-match', label: 'Goal match (%)', columns: [''], values: tRes && tRes.metrics.matchPct !== null ? [fmtNum(tRes.metrics.matchPct, 1)] : null}
        ]
      };
    }

    if (n.type === 'optics_screen') {
      return {hiddenFields: ['Optics']};
    }

    // Owner 'optics'
    const st = states.get(hash), job = st?.job, vc = getViewCtrl(hash);
    const busy = !!(job && ['queued', 'solving'].includes(job.state));
    const errCode = job?.state === 'failed' ? job.error?.code : null;
    const errText = errCode === 'NO_SOURCE' ? 'Add Source'
      : errCode === 'NO_TARGET' ? 'Add Target'
      : errCode === 'NO_OPTIMIZE_SPACE' ? 'Tag Opt Space'
      : errCode === 'MASK_REQUIRED' ? 'Load Mask'
      : errCode ? 'Failed' : '';

    const res = st?.result || null, opt = st?.optimized || null;
    const t0 = res?.targets?.[0] || null;
    const arch = archives.get(hash);

    const readouts = [
      {id: 'opt-eff', label: 'Efficiency (%)', columns: [''],
        values: res && res.ledger.totals.efficiency !== null ? [fmtNum(res.ledger.totals.efficiency * 100, 1)] : null,
        series: () => buildSeries(hash, 'spec-eff', s => {
          if (s.result?.spectrum?.length > 1) {
            return {labels: ['Efficiency'], unit: '%', xLabel: 'Wavelength', xUnit: 'nm', samples: s.result.spectrum.map(b => ({x: b.nm, values: [b.efficiencyPct]}))};
          }
          if (s.optimized?.history?.length > 1) {
            return {labels: ['Target Hit %'], unit: '%', xLabel: 'Iteration', xUnit: '', samples: s.optimized.history.map(h => ({x: h.iter, values: [h.hitPct]}))};
          }
          return null;
        })},
      {id: 'opt-power', label: 'Power (W)', columns: ['Useful', 'Unwanted'],
        values: res ? [fmtNum(res.ledger.totals.usefulWatts), fmtNum(res.ledger.totals.unwantedWatts)] : null},
      {id: 'opt-irr', label: 'Target (W/m²)', columns: ['Peak', 'Avg'],
        values: t0 ? [fmtNum(t0.metrics.peakIrradiance), fmtNum(t0.metrics.avgIrradiance)] : null,
        series: () => buildSeries(hash, 't0-prof', s => {
          const tr = s.result?.targets?.[0];
          if (!tr?.profX?.length) return null;
          return {labels: ['Horizontal', 'Vertical'], unit: 'W/m²', xLabel: 'Position', xUnit: 'mm', samples: tr.profX.map((p, i) => ({x: p.x, values: [p.irr, tr.profY[i]?.irr ?? 0]}))};
        })},
      {id: 'opt-match', label: 'Goal match (%)', columns: [''],
        values: t0 && t0.metrics.matchPct !== null ? [fmtNum(t0.metrics.matchPct, 1)] : null,
        series: () => buildSeries(hash, 'opt-loss', s => {
          if (!s.optimized?.history?.length) return null;
          return {labels: ['Loss'], unit: '', xLabel: 'Iteration', xUnit: '', samples: s.optimized.history.map(h => ({x: h.iter, values: [h.loss]}))};
        })},
      {id: 'opt-cut', label: 'Cutoff contrast', columns: [''],
        values: t0 && t0.metrics.cutoffRatio !== null ? [fmtNum(t0.metrics.cutoffRatio, 1) + ':1'] : null},
      {id: 'opt-bal', label: 'Power ledger', columns: [''],
        values: res ? [res.ledger.balanced ? `Balanced (${fmtNum(res.ledger.totals.unresolvedWatts)} W unres.)` : 'Imbalanced'] : null},
      {id: 'opt-anim', label: 'Anim Efficiency', columns: [''],
        values: arch && arch.frames.size > 1 ? [`${arch.frames.size} frames`] : null,
        series: () => {
          if (!arch || arch.frames.size < 2) return null;
          const samples = [...arch.frames.values()].sort((a, b) => a.frame - b.frame).map(r => ({frame: r.frame, values: [r.efficiencyPct]}));
          return {labels: ['Efficiency'], unit: '%', samples};
        }}
    ];

    return {
      actions: [
        {id: 'solve',            row: 'Solve',   label: 'Frame',            cancel: 'stop', busy: busy && job.kind === 'solve-frame',     disabled: busy && job.kind !== 'solve-frame',     progress: job?.kind === 'solve-frame' ? (busy ? job.progress : errText) : ''},
        {id: 'solve-animation',  row: 'Solve',   label: 'Animation',        cancel: 'stop', busy: busy && job.kind === 'solve-animation', disabled: busy && job.kind !== 'solve-animation', progress: job?.kind === 'solve-animation' ? (busy ? job.progress : errText) : ''},
        {id: 'optimize',         row: 'Solve',   label: 'Optimize',         cancel: 'stop', busy: busy && job.kind === 'optimize',        disabled: busy && job.kind !== 'optimize',        progress: job?.kind === 'optimize' ? (busy ? job.progress : errText) : ''},
        {id: 'result-to-object', row: 'Solve',   label: 'Result to Object', hidden: !opt, disabled: busy},
        {id: 'add-source',       row: 'Add',     label: 'Source',           disabled: busy},
        {id: 'add-target',       row: 'Add',     label: 'Target',           disabled: busy},
        {id: 'add-screen',       row: 'Add',     label: 'Screen',           disabled: busy},
        {id: 'toggle-rays',      row: 'Display', label: 'Rays',             hidden: !res, active: vc.showRays},
        {id: 'toggle-preview',   row: 'Display', label: 'Optic',            hidden: !opt, active: vc.showPreview},
        {id: 'map-irradiance',   row: 'Display', label: 'Irradiance',       hidden: !res, active: vc.showMap && vc.mapMode === 'Irradiance'},
        {id: 'map-log',          row: 'Display', label: 'Log',              hidden: !res, active: vc.showMap && vc.mapMode === 'Log'},
        {id: 'map-color',        row: 'Display', label: 'Color',            hidden: !res, active: vc.showMap && vc.mapMode === 'Color'},
        {id: 'map-goal',         row: 'Display', label: 'Goal',             hidden: !membersOf(hash, 'target').length, active: vc.showMap && vc.mapMode === 'Goal'},
        {id: 'toggle-ray-color', row: 'Display', label: vc.rayColor === 'Status' ? 'By Status' : 'By Spectrum', hidden: !res, active: vc.rayColor === 'Status'}
      ],
      numbers: [
        {
          id: 'opt-ray-limit', label: 'Shown rays', visible: !!res && vc.showRays,
          value: vc.rayLimit, min: 16, max: 1024, step: 16,
          set: v => { vc.rayLimit = clamp(Math.round(v), 16, 1024); rebuildRayBuffer(hash); context.requestDraw?.(); }
        }
      ],
      readouts
    };
  });

  // ---------- Viewport Registration (Native Per-Type Helpers + Live Rays/Maps/Optic Preview) ----------

  await context.viewport.register({
    ...helpers.owner,
    helpers: {
      optics_source: helpers.source,
      optics_target: helpers.target,
      optics_screen: helpers.screen
    },
    renderKind: 'overlay',
    renderStage: 'overlay',
    enabledAffectsVisibility: false,
    surfaceWarnings: false,
    color: [0.56, 0.80, 0.84, 1],
    selectedColor: [0.80, 0.96, 1.00, 1],
    colorFor: (hash, _p, selected) => {
      const n = findNode(hash);
      if (n?.type === 'optics_source') return selected ? [1.0, 0.92, 0.50, 1] : [0.96, 0.78, 0.24, 1];
      if (n?.type === 'optics_target') return selected ? [0.55, 1.0, 0.76, 1] : [0.24, 0.84, 0.56, 1];
      if (n?.type === 'optics_screen') return selected ? [0.74, 0.80, 1.0, 1] : [0.46, 0.56, 0.94, 1];
      return selected ? [0.80, 0.96, 1.0, 1] : [0.56, 0.80, 0.84, 1];
    },
    surfaceProbe: (hash, hit) => {
      const n = findNode(hash);
      if (!n || n.type !== 'optics') return null;
      if (!hit) return true;
      const targetNode = findNode(hit.hash);
      if (!targetNode?.tags?.length) return null;
      const mat = targetNode.tags.find(t => t.kind === 'optics_material' && t.enabled !== false);
      if (mat) {
        const spec = resolveMaterialSpec(mat.params);
        if (spec.kind === 0) return {text: `${spec.name} · n=${fmtNum(refractiveIndexAt(spec, 550), 3)}`};
        if (spec.kind === 1) return {text: `${spec.name} · R=${Math.round(spec.reflectance * 100)}%`};
        return {text: `${spec.name} · Absorber`};
      }
      const optSp = targetNode.tags.find(t => t.kind === 'optics_optimize_space' && t.enabled !== false);
      if (optSp) return {text: `Optimize Space (${optSp.params.Material}, ${optSp.params.Shape})`};
      const avoid = targetNode.tags.find(t => t.kind === 'optics_avoid' && t.enabled !== false);
      if (avoid) return {text: 'Optics Avoid Zone'};
      return null;
    },
    settings: () => [0, 0, 0, 0],
    shader: 'fn pluginSurface(local:vec3f,normal:vec3f,build:vec3f,settings:vec4f)->vec4f{discard;return vec4f(0.0);}',
    render: ({pass, camera, orthographic, hash, device, format}) => {
      const n = findNode(hash);
      if (!n || n.type !== 'optics') return;
      const st = states.get(hash);
      if (!st || st.device !== device) return;
      const pipes = ensureRenderPipelines(device, format);
      if (!pipes) return;
      const vc = getViewCtrl(hash);
      const pi = orthographic ? 1 : 0;

      let camBG = pipes.camGroups.get(camera);
      if (!camBG) {
        camBG = device.createBindGroup({layout: pipes.camLayout, entries: [{binding: 0, resource: {buffer: camera}}]});
        pipes.camGroups.set(camera, camBG);
      }

      // 1. Translucent Fresnel-shaded Sculpted Optic Preview (live during & after Optimize)
      if (vc.showPreview && st.previewVertBuf && st.previewIdxBuf && st.previewIdxCount > 0) {
        if (!st.previewBG) {
          st.previewBG = device.createBindGroup({
            layout: pipes.drawLayout,
            entries: [
              {binding: 0, resource: {buffer: st.previewUniformBuf}},
              {binding: 1, resource: pipes.dummyView},
              {binding: 2, resource: pipes.sampler}
            ]
          });
        }
        pass.setPipeline(pipes.meshPipes[pi]);
        pass.setBindGroup(0, camBG);
        pass.setBindGroup(1, st.previewBG);
        pass.setVertexBuffer(0, st.previewVertBuf);
        pass.setIndexBuffer(st.previewIdxBuf, 'uint32');
        pass.drawIndexed(st.previewIdxCount);
      }

      // 2. Target Irradiance / RGB / Goal Plane Maps
      if (vc.showMap && st.targetTexs?.size) {
        pass.setPipeline(pipes.planePipes[pi]);
        pass.setBindGroup(0, camBG);
        for (const [th, rec] of st.targetTexs) {
          if (!findNode(th)) continue;
          if (!rec.bg) {
            rec.bg = device.createBindGroup({
              layout: pipes.drawLayout,
              entries: [
                {binding: 0, resource: {buffer: rec.uniformBuf}},
                {binding: 1, resource: rec.view},
                {binding: 2, resource: pipes.sampler}
              ]
            });
          }
          pass.setBindGroup(1, rec.bg);
          pass.draw(6);
        }
      }

      // 3. Live Screen Cross-Section Plane Maps
      if (st.screenTexs?.size) {
        pass.setPipeline(pipes.planePipes[pi]);
        pass.setBindGroup(0, camBG);
        for (const [sh, rec] of st.screenTexs) {
          if (!findNode(sh)) continue;
          if (!rec.bg) {
            rec.bg = device.createBindGroup({
              layout: pipes.drawLayout,
              entries: [
                {binding: 0, resource: {buffer: rec.uniformBuf}},
                {binding: 1, resource: rec.view},
                {binding: 2, resource: pipes.sampler}
              ]
            });
          }
          pass.setBindGroup(1, rec.bg);
          pass.draw(6);
        }
      }

      // 4. 3D Optical Ray Paths
      if (vc.showRays && st.rayVertBuf && st.rayVertCount > 0) {
        pass.setPipeline(pipes.rayPipes[pi]);
        pass.setBindGroup(0, camBG);
        pass.setVertexBuffer(0, st.rayVertBuf);
        pass.draw(st.rayVertCount);
      }
    },
    retire: hash => {
      retireOwner(hash);
      if (!D.nodes.some(isOptics)) releaseRenderer();
    }
  });
}
