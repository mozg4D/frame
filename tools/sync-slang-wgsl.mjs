#!/usr/bin/env node
// Single source of truth generator & drift verifier for Slang -> WebGPU WGSL blocks in index.html.
// Compiles both shared math helper blocks (wgsl_sync_exports.slang) and full multi-entry Unite
// compute shader modules (native/shaders/shared/frame_unite_*.slang) via Slang -> WGSL.
// Usage:
//   node tools/sync-slang-wgsl.mjs --write   # Recompile via slangc and update index.html blocks
//   node tools/sync-slang-wgsl.mjs --check   # Verify zero drift (source + body hashes always; live slangc when present)

import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const ROOT = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const HTML_PATH = join(ROOT, 'index.html');
const SHADERS_DIR = join(ROOT, 'native', 'shaders');
const EXPORTS_SLANG = join(SHADERS_DIR, 'shared', 'wgsl_sync_exports.slang');

function findSlangc() {
  const candidates = [
    process.env.FRAME_SLANGC,
    join(ROOT, 'native', '.toolchain', 'slang', 'bin', process.platform === 'win32' ? 'slangc.exe' : 'slangc'),
  ].filter(Boolean);
  for (const p of candidates) {
    if (existsSync(p)) return p;
  }
  return null;
}

function sha16(text) {
  return createHash('sha256').update(text.replace(/\r\n/g, '\n'), 'utf8').digest('hex').slice(0, 16);
}

function splitTopLevelDecls(wgsl) {
  const src = wgsl.replace(/\r\n/g, '\n');
  const decls = [];
  let i = 0;
  const n = src.length;
  const skipWs = () => {
    while (i < n) {
      if (/\s/.test(src[i])) { i++; continue; }
      if (src[i] === '/' && src[i + 1] === '/') {
        while (i < n && src[i] !== '\n') i++;
        continue;
      }
      if (src[i] === '/' && src[i + 1] === '*') {
        i += 2;
        while (i + 1 < n && !(src[i] === '*' && src[i + 1] === '/')) i++;
        i += 2;
        continue;
      }
      break;
    }
  };
  while (i < n) {
    skipWs();
    if (i >= n) break;
    const start = i;
    let depth = 0;
    let sawBrace = false;
    while (i < n) {
      const ch = src[i];
      if (ch === '/' && src[i + 1] === '/') {
        while (i < n && src[i] !== '\n') i++;
        continue;
      }
      if (ch === '/' && src[i + 1] === '*') {
        i += 2;
        while (i + 1 < n && !(src[i] === '*' && src[i + 1] === '/')) i++;
        i += 2;
        continue;
      }
      if (ch === '{') {
        depth++;
        sawBrace = true;
      } else if (ch === '}') {
        depth--;
        if (depth === 0 && sawBrace) {
          i++;
          // struct declarations end with ';'
          while (i < n && /[ \t]/.test(src[i])) i++;
          if (i < n && src[i] === ';') i++;
          break;
        }
      } else if (ch === ';' && depth === 0 && !sawBrace) {
        i++;
        break;
      }
      i++;
    }
    const text = src.slice(start, i).trim();
    if (!text) continue;
    const isCompute = /@compute\b/.test(text);
    let kind = 'other';
    let name = '';
    const fnMatch = text.match(/\bfn\s+([A-Za-z_][A-Za-z0-9_]*)\s*\(/);
    const stMatch = text.match(/^\s*struct\s+([A-Za-z_][A-Za-z0-9_]*)\b/);
    const varMatch = text.match(/\bvar\s*(?:<[^>]+>)?\s*([A-Za-z_][A-Za-z0-9_]*)\b/);
    if (stMatch) {
      kind = 'struct';
      name = stMatch[1];
    } else if (fnMatch) {
      kind = 'fn';
      name = fnMatch[1];
    } else if (varMatch) {
      kind = 'var';
      name = varMatch[1];
    }
    decls.push({ kind, name, text, isCompute });
  }
  return decls;
}

function parseStructFields(structText) {
  const bi = structText.indexOf('{');
  const ei = structText.lastIndexOf('}');
  if (bi < 0 || ei < 0) return [];
  const inner = structText.slice(bi + 1, ei);
  const fields = [];
  for (const rawLine of inner.split('\n')) {
    const m = rawLine.match(/\b([A-Za-z_][A-Za-z0-9_]*)\s*:\s*([^,;]+)/);
    if (m) fields.push({ name: m[1], type: m[2].trim() });
  }
  return fields;
}

function fnTypeSig(fnText) {
  const m = fnText.match(/\bfn\s+[A-Za-z_][A-Za-z0-9_]*\s*\(([^)]*)\)\s*(?:->\s*([^{]+))?/);
  if (!m) return '';
  const params = m[1].split(',').map(p => (p.split(':')[1] || '').trim().replace(/\s+/g, ' ')).filter(Boolean);
  const ret = (m[2] || 'void').trim().replace(/\s+/g, ' ');
  return `(${params.join(',')})->${ret}`;
}

function compactWgslDecl(text) {
  return text.replace(/[ \t]+$/gm, '').replace(/\n{3,}/g, '\n\n').trim();
}

function findByPrefix(decls, kind, prefix) {
  const matches = decls.filter(d => d.kind === kind && new RegExp(`^${prefix}_\\d+$`).test(d.name));
  if (matches.length !== 1) {
    throw new Error(`Expected exactly 1 ${kind} matching ${prefix}_<n>, found ${matches.map(m => m.name).join(', ') || 'none'}`);
  }
  return matches[0];
}

const TARGETS = [
  {
    id: 'pathtracer-viewport-triplanar',
    entry: 'csSyncPtViewport',
    sources: ['shared/frame_viewport_math.slang', 'shared/wgsl_sync_exports.slang'],
    wrap(decls) {
      const cw = findByPrefix(decls, 'fn', 'frameCubeWeights').name;
      const uv = findByPrefix(decls, 'fn', 'frameCubeAxisUV').name;
      const du = findByPrefix(decls, 'fn', 'frameCubeAxisUVDeriv').name;
      const mc = findByPrefix(decls, 'fn', 'frameMapChannel').name;
      const pn = findByPrefix(decls, 'fn', 'framePerturbWorldNormal').name;
      return [
        `fn cubeWeights(n: vec3f) -> vec3f { return ${cw}(n); }`,
        `fn cubeAxisDelta(p: vec3f, n: vec3f, axis: u32) -> vec2f { return ${du}(p, n, axis); }`,
        `fn cubeAxisUV(p: vec3f, n: vec3f, axis: u32) -> vec2f { return ${uv}(p, n, axis); }`,
        `fn mapChannel(s: vec4f, ch: f32) -> f32 { return ${mc}(s, u32(ch)); }`,
        `fn perturbHitNormal(n: vec3f, e1: vec3f, e2: vec3f, uv1: vec2f, uv2: vec2f, q: vec3f, strength: f32) -> vec3f { return ${pn}(n, e1, e2, uv1, uv2, q, strength); }`,
      ].join('\n');
    },
  },
  {
    id: 'pathtracer-pbr-brdf',
    entry: 'csSyncPtBrdf',
    sources: ['shared/frame_pbr.slang', 'shared/wgsl_sync_exports.slang'],
    wrap(decls) {
      const d2e = findByPrefix(decls, 'fn', 'frameDirToEquirect').name;
      const e2d = findByPrefix(decls, 'fn', 'frameEquirectToDir').name;
      const fs = findByPrefix(decls, 'fn', 'fresnelSchlick').name;
      const fd = findByPrefix(decls, 'fn', 'fresnelDielectric').name;
      const gd = findByPrefix(decls, 'fn', 'ggxD').name;
      const gl = findByPrefix(decls, 'fn', 'ggxLambda').name;
      const g1 = findByPrefix(decls, 'fn', 'ggxG1').name;
      const g2 = findByPrefix(decls, 'fn', 'ggxG2').name;
      const ms = findByPrefix(decls, 'fn', 'ggxMultiScatterScale').name;
      const gf = findByPrefix(decls, 'fn', 'evalSmartGlassFresnel').name;
      const sssFn = findByPrefix(decls, 'fn', 'evalSmartSssSlab').name;
      const sssSt = findByPrefix(decls, 'struct', 'SmartSssResult');
      const sssFields = parseStructFields(sssSt.text);
      if (sssFields.length !== 2) throw new Error(`Unexpected SmartSssResult fields: ${JSON.stringify(sssFields)}`);
      return [
        `fn dirToEquirect(d: vec3f) -> vec2f { return ${d2e}(d); }`,
        `fn equirectToDir(uv: vec2f) -> vec3f { return ${e2d}(uv); }`,
        `fn fresnelSchlick(cosT: f32, f0: vec3f) -> vec3f { return ${fs}(cosT, f0); }`,
        `fn fresnelDielectric(cosI_in: f32, etaI: f32, etaT: f32) -> f32 { return ${fd}(cosI_in, etaI, etaT); }`,
        `fn ggxD(nh: f32, a2: f32) -> f32 { return ${gd}(nh, a2); }`,
        `fn ggxLambda(cosT: f32, a2: f32) -> f32 { return ${gl}(cosT, a2); }`,
        `fn ggxG1(cosT: f32, a2: f32) -> f32 { return ${g1}(cosT, a2); }`,
        `fn ggxG2(nv: f32, nl: f32, a2: f32) -> f32 { return ${g2}(nv, nl, a2); }`,
        `fn ggxMultiScatterScale(f0: vec3f, rough: f32, nv: f32) -> vec3f { return ${ms}(f0, rough, nv); }`,
        `fn evalSmartGlassFresnel(cosT: f32, ior: f32, frontFace: bool, isClosed: bool) -> f32 { return ${gf}(cosT, ior, frontFace, isClosed); }`,
        `struct SmartSssSlab { thinWeight: f32, thinTint: vec3f };`,
        `fn evalSmartSssSlab(baseColor: vec3f, sss: f32, metal: f32, wallDistMm: f32, sssRadiusMm: f32, isThinOrOpen: bool) -> SmartSssSlab { let r = ${sssFn}(baseColor, sss, metal, wallDistMm, sssRadiusMm, isThinOrOpen); return SmartSssSlab(r.${sssFields[0].name}, r.${sssFields[1].name}); }`,
      ].join('\n');
    },
  },
  {
    id: 'pathtracer-tonemap',
    entry: 'csSyncPtTonemap',
    sources: ['shared/frame_pbr.slang', 'shared/wgsl_sync_exports.slang'],
    wrap(decls) {
      const ac = findByPrefix(decls, 'fn', 'agxDefaultContrast').name;
      const tm = findByPrefix(decls, 'fn', 'agxToneMap').name;
      const sr = findByPrefix(decls, 'fn', 'frameLinearToSRGB').name;
      return [
        `fn agxDefaultContrast(x: vec3f) -> vec3f { return ${ac}(x); }`,
        `fn agxTonemap(color: vec3f) -> vec3f { return ${tm}(color); }`,
        `fn linearToSRGB(c: vec3f) -> vec3f { return ${sr}(c); }`,
      ].join('\n');
    },
  },
  {
    id: 'viewport-material-triplanar',
    entry: 'csSyncVpMaterial',
    sources: ['shared/frame_viewport_math.slang', 'shared/wgsl_sync_exports.slang'],
    wrap(decls) {
      const cw = findByPrefix(decls, 'fn', 'frameCubeWeights').name;
      const uv = findByPrefix(decls, 'fn', 'frameCubeAxisUV').name;
      const mc = findByPrefix(decls, 'fn', 'frameMapChannel').name;
      return [
        `fn cubeWeights(n: vec3f) -> vec3f { return ${cw}(n); }`,
        `fn cubeAxisUV(p: vec3f, n: vec3f, axis: u32) -> vec2f { return ${uv}(p, n, axis); }`,
        `fn mapChannel(sample: vec4f, ch: f32) -> f32 { return ${mc}(sample, u32(ch)); }`,
      ].join('\n');
    },
  },
  {
    id: 'viewport-wire-stroke',
    entry: 'csSyncVpWire',
    sources: ['shared/frame_viewport_math.slang', 'shared/wgsl_sync_exports.slang'],
    wrap(decls) {
      const mw = findByPrefix(decls, 'fn', 'frameModulateWireStroke').name;
      return `fn frameModulateWireStroke(col: vec3f, distPx: vec3f, frequency: f32, lightWire: bool, luma: f32) -> vec3f { return ${mw}(col, distPx, frequency, lightWire, luma); }`;
    },
  },
  {
    id: 'fast-patch-common',
    entry: 'csSyncPatchCommon',
    sources: ['shared/frame_patch_math.slang', 'shared/wgsl_sync_exports.slang'],
    wrap(decls) {
      const su = findByPrefix(decls, 'fn', 'fpSafeUnit').name;
      const sn = findByPrefix(decls, 'fn', 'fpSafeNorm').name;
      const s5 = findByPrefix(decls, 'fn', 'fpS5').name;
      const be = findByPrefix(decls, 'fn', 'fpBezEval').name;
      const bd = findByPrefix(decls, 'fn', 'fpBezDeriv').name;
      const bt = findByPrefix(decls, 'fn', 'fpBezTangent').name;
      const he = findByPrefix(decls, 'fn', 'fpHermiteEval').name;
      const sp = findByPrefix(decls, 'fn', 'fpIdealSpeed').name;
      return [
        `fn safeUnit(v: vec3f) -> vec3f { return ${su}(v); }`,
        `fn safeNorm(v: vec3f) -> vec3f { return ${sn}(v); }`,
        `fn s5(t: f32) -> f32 { return ${s5}(t); }`,
        `fn bezEval(p0: vec3f, p1: vec3f, p2: vec3f, p3: vec3f, t: f32) -> vec3f { return ${be}(p0, p1, p2, p3, t); }`,
        `fn bezDeriv(p0: vec3f, p1: vec3f, p2: vec3f, p3: vec3f, t: f32) -> vec3f { return ${bd}(p0, p1, p2, p3, t); }`,
        `fn bezTangent(p0: vec3f, p1: vec3f, p2: vec3f, p3: vec3f, t: f32) -> vec3f { return ${bt}(p0, p1, p2, p3, t); }`,
        `fn hermiteEval(A: vec3f, B: vec3f, dA: vec3f, dB: vec3f, s: f32) -> vec3f { return ${he}(A, B, dA, dB, s); }`,
        `fn idealSpeed(chord: vec3f, dir: vec3f) -> f32 { return ${sp}(chord, dir); }`,
      ].join('\n');
    },
  },
  {
    id: 'fast-patch-organic',
    entry: 'csSyncPatchOrganic',
    dedupeFrom: 'fast-patch-common',
    sources: ['shared/frame_patch_math.slang', 'shared/wgsl_sync_exports.slang'],
    wrap(decls) {
      const cubSt = findByPrefix(decls, 'struct', 'FpCubic');
      const cubFields = parseStructFields(cubSt.text);
      const cdSt = findByPrefix(decls, 'struct', 'FpOrgEdgeCD');
      const cdFields = parseStructFields(cdSt.text);
      const qcSt = findByPrefix(decls, 'struct', 'FpOrgQuadCore');
      const qcFields = parseStructFields(qcSt.text);
      if (cubFields.length !== 4 || cdFields.length !== 2 || qcFields.length !== 3) {
        throw new Error(`Unexpected FastPatch struct fields`);
      }
      const sd = findByPrefix(decls, 'fn', 'fpSampleOrgDensity').name;
      const sh = findByPrefix(decls, 'fn', 'fpOrgShiftEdge').name;
      const b0 = findByPrefix(decls, 'fn', 'fpOrgLoadB0').name;
      const b3 = findByPrefix(decls, 'fn', 'fpOrgLoadB3').name;
      const cdq = findByPrefix(decls, 'fn', 'fpOrgEdgeCDQuad').name;
      const cd = findByPrefix(decls, 'fn', 'fpOrgEdgeCD').name;
      const lag = findByPrefix(decls, 'fn', 'fpLagrange5').name;
      const sn = findByPrefix(decls, 'fn', 'fpOrgSectionNormal').name;
      const ss = findByPrefix(decls, 'fn', 'fpOrgSurfaceShift').name;
      const tri = findByPrefix(decls, 'fn', 'fpEvalOrgTriPosRaw').name;
      const quad = findByPrefix(decls, 'fn', 'fpEvalOrgQuadCore').name;
      return [
        `struct OrgEdgeCD { d0: vec3f, d1: vec3f };`,
        `struct OrgQuadCore { pos: vec3f, du: vec3f, dv: vec3f };`,
        `fn toFpCubic(c: array<vec3f, 4>) -> ${cubSt.name} { return ${cubSt.name}(c[0], c[1], c[2], c[3]); }`,
        `fn fromFpCubic(c: ${cubSt.name}) -> array<vec3f, 4> { return array<vec3f, 4>(c.${cubFields[0].name}, c.${cubFields[1].name}, c.${cubFields[2].name}, c.${cubFields[3].name}); }`,
        `fn toFpEdgeCD(cd: OrgEdgeCD) -> ${cdSt.name} { return ${cdSt.name}(cd.d0, cd.d1); }`,
        `fn fromFpEdgeCD(cd: ${cdSt.name}) -> OrgEdgeCD { return OrgEdgeCD(cd.${cdFields[0].name}, cd.${cdFields[1].name}); }`,
        `fn orgSampleDensity(d0: vec4f, d1: vec4f, d2: vec4f, d3: vec4f, fraction: f32, reversed: bool) -> f32 { return ${sd}(d0, d1, d2, d3, fraction, reversed); }`,
        `fn orgShiftEdge(c: array<vec3f, 4>, refP: vec3f) -> array<vec3f, 4> { return fromFpCubic(${sh}(toFpCubic(c), refP)); }`,
        `fn orgLoadB0(cPrev: array<vec3f, 4>, cCur: array<vec3f, 4>) -> vec3f { return ${b0}(toFpCubic(cPrev), toFpCubic(cCur)); }`,
        `fn orgLoadB3(cCur: array<vec3f, 4>, cNext: array<vec3f, 4>) -> vec3f { return ${b3}(toFpCubic(cCur), toFpCubic(cNext)); }`,
        `fn orgEdgeCDQuad(cPrev: array<vec3f, 4>, cCur: array<vec3f, 4>, cNext: array<vec3f, 4>, cOpp: array<vec3f, 4>) -> OrgEdgeCD { return fromFpEdgeCD(${cdq}(toFpCubic(cPrev), toFpCubic(cCur), toFpCubic(cNext), toFpCubic(cOpp))); }`,
        `fn orgEdgeCD(cPrev: array<vec3f, 4>, cCur: array<vec3f, 4>, cNext: array<vec3f, 4>) -> OrgEdgeCD { return fromFpEdgeCD(${cd}(toFpCubic(cPrev), toFpCubic(cCur), toFpCubic(cNext))); }`,
        `fn orgLagrange5(p0: vec3f, p1: vec3f, p2: vec3f, p3: vec3f, p4: vec3f, t: f32) -> vec3f { return ${lag}(p0, p1, p2, p3, p4, t); }`,
        `fn orgSectionNormal(a: array<vec3f, 4>, b: array<vec3f, 4>, t: f32) -> vec3f { return ${sn}(toFpCubic(a), toFpCubic(b), t); }`,
        `fn orgSurfaceShift(a: array<vec3f, 4>, b: array<vec3f, 4>, t: f32) -> f32 { return ${ss}(toFpCubic(a), toFpCubic(b), t); }`,
        `fn evalOrgTriPosRaw(c0: array<vec3f, 4>, c1: array<vec3f, 4>, c2: array<vec3f, 4>, cd0: OrgEdgeCD, cd1: OrgEdgeCD, cd2: OrgEdgeCD, w1: f32, w2: f32) -> vec3f { return ${tri}(toFpCubic(c0), toFpCubic(c1), toFpCubic(c2), toFpEdgeCD(cd0), toFpEdgeCD(cd1), toFpEdgeCD(cd2), w1, w2); }`,
        `fn evalOrgQuadCore(c0: array<vec3f, 4>, c1: array<vec3f, 4>, c2: array<vec3f, 4>, c3: array<vec3f, 4>, uIn: f32, vIn: f32) -> OrgQuadCore { let r = ${quad}(toFpCubic(c0), toFpCubic(c1), toFpCubic(c2), toFpCubic(c3), uIn, vIn); return OrgQuadCore(r.${qcFields[0].name}, r.${qcFields[1].name}, r.${qcFields[2].name}); }`,
      ].join('\n');
    },
  },
  {
    id: 'unite-raster',
    kind: 'module',
    scriptId: 'frame-unite-wgsl',
    slangFile: 'shared/frame_unite_raster.slang',
    entries: ['small', 'large', 'scan', 'pack'],
    sources: ['shared/frame_unite_raster.slang'],
  },
  {
    id: 'unite-filter',
    kind: 'module',
    scriptId: 'frame-unite-filter',
    slangFile: 'shared/frame_unite_filter.slang',
    entries: ['seed', 'extend', 'blurX', 'blurY', 'blurZ'],
    sources: ['shared/frame_unite_filter.slang'],
  },
  {
    id: 'unite-restore',
    kind: 'module',
    scriptId: 'frame-unite-restore-wgsl',
    slangFile: 'shared/frame_unite_restore.slang',
    entries: ['restore'],
    sources: ['shared/frame_unite_restore.slang'],
  },
  {
    id: 'unite-qef',
    kind: 'module',
    scriptId: 'frame-unite-qef-wgsl',
    slangFile: 'shared/frame_unite_qef.slang',
    entries: ['solveQef'],
    sources: ['shared/frame_unite_qef.slang'],
  },
  {
    id: 'unite-relax',
    kind: 'module',
    scriptId: 'frame-unite-relax-wgsl',
    slangFile: 'shared/frame_unite_relax.slang',
    entries: ['relaxInit', 'relaxPrepare', 'relaxPropose', 'relaxProject', 'relaxValidateVerts', 'relaxValidateTris'],
    sources: ['shared/frame_unite_relax.slang'],
  },
];

function computeTargetSourceHash(target) {
  const parts = target.kind === 'module'
    ? [target.id, 'module', target.scriptId, target.slangFile, target.entries.join(',')]
    : [target.id, target.entry, target.wrap.toString()];
  for (const rel of target.sources) {
    parts.push(rel, readFileSync(join(SHADERS_DIR, rel), 'utf8').replace(/\r\n/g, '\n'));
  }
  return sha16(parts.join('\n---FRAME-SLANG-SYNC---\n'));
}

function compileModuleTargetWgsl(slangc, target) {
  const args = [join(SHADERS_DIR, target.slangFile), '-target', 'wgsl', '-I', SHADERS_DIR];
  for (const e of target.entries) args.push('-entry', e, '-stage', 'compute');
  const raw = execFileSync(slangc, args, { encoding: 'utf8', maxBuffer: 16 * 1024 * 1024 });

  const allDecls = splitTopLevelDecls(raw);
  const kept = [];
  const seenStructs = new Map();
  const seenVars = new Map();
  const seenBindings = new Map();
  const seenFns = new Map();
  const foundEntries = new Set();

  for (const d of allDecls) {
    const compact = compactWgslDecl(d.text);
    if (d.kind === 'struct') {
      if (seenStructs.has(d.name)) {
        if (seenStructs.get(d.name) !== compact) {
          throw new Error(`Conflicting duplicate struct ${d.name} in ${target.id}`);
        }
        continue;
      }
      seenStructs.set(d.name, compact);
      kept.push(compact);
    } else if (d.kind === 'var') {
      const bindM = compact.match(/@binding\((\d+)\)\s*@group\((\d+)\)/);
      if (bindM) {
        const bKey = `${bindM[2]}:${bindM[1]}`;
        if (seenBindings.has(bKey) && seenBindings.get(bKey) !== d.name) {
          throw new Error(`Binding collision on group ${bindM[2]} binding ${bindM[1]} in ${target.id}: ${seenBindings.get(bKey)} vs ${d.name}`);
        }
        seenBindings.set(bKey, d.name);
      }
      if (seenVars.has(d.name)) {
        if (seenVars.get(d.name) !== compact) {
          throw new Error(`Conflicting duplicate var ${d.name} in ${target.id}`);
        }
        continue;
      }
      seenVars.set(d.name, compact);
      kept.push(compact);
    } else if (d.kind === 'fn') {
      if (d.isCompute) {
        if (foundEntries.has(d.name)) {
          throw new Error(`Duplicate @compute entry point ${d.name} in ${target.id}`);
        }
        foundEntries.add(d.name);
        kept.push(compact);
      } else {
        const sig = fnTypeSig(compact);
        if (seenFns.has(d.name)) {
          if (seenFns.get(d.name) !== sig) {
            throw new Error(`Conflicting helper signature for ${d.name} in ${target.id}: ${sig} vs ${seenFns.get(d.name)}`);
          }
          continue;
        }
        seenFns.set(d.name, sig);
        kept.push(compact);
      }
    } else {
      kept.push(compact);
    }
  }

  for (const e of target.entries) {
    if (!foundEntries.has(e)) {
      throw new Error(`Missing expected @compute entry point "${e}" in ${target.id}`);
    }
  }

  const body = kept.join('\n\n').trim();
  checkWgslHygiene(body, target.id);
  return { body, emittedFnSigs: new Map() };
}

function compileTargetWgsl(slangc, target, priorFnSigs) {
  if (target.kind === 'module') return compileModuleTargetWgsl(slangc, target);
  const raw = execFileSync(slangc, [
    EXPORTS_SLANG,
    '-target', 'wgsl',
    '-stage', 'compute',
    '-entry', target.entry,
    '-I', SHADERS_DIR,
  ], { encoding: 'utf8', maxBuffer: 16 * 1024 * 1024 });

  const allDecls = splitTopLevelDecls(raw);
  const kept = [];
  const emittedFnSigs = new Map();
  for (const d of allDecls) {
    if (d.kind === 'var') continue;
    if (d.kind === 'struct' && /^Sync/.test(d.name)) continue;
    if (d.kind === 'fn' && (d.isCompute || /^csSync/.test(d.name))) continue;
    if (d.kind === 'fn' && priorFnSigs && priorFnSigs.has(d.name)) {
      const got = fnTypeSig(d.text);
      const exp = priorFnSigs.get(d.name);
      if (got !== exp) {
        throw new Error(`Deduplicated helper signature mismatch for ${d.name} in ${target.id}: ${got} vs ${exp}`);
      }
      continue;
    }
    if (d.kind === 'fn') emittedFnSigs.set(d.name, fnTypeSig(d.text));
    kept.push(compactWgslDecl(d.text));
  }

  const wrappers = target.wrap(allDecls);
  const body = [...kept, wrappers].join('\n\n').trim();
  checkWgslHygiene(body, target.id);
  return { body, emittedFnSigs };
}

function checkWgslHygiene(body, label) {
  if (body.includes('`') || body.includes('${')) {
    throw new Error(`Generated WGSL for ${label} contains JS template literal syntax`);
  }
  if (/<\/script/i.test(body)) {
    throw new Error(`Generated WGSL for ${label} contains closing script tag`);
  }
  let depth = 0;
  for (const ch of body) {
    if (ch === '{') depth++;
    else if (ch === '}') depth--;
    if (depth < 0) throw new Error(`Generated WGSL for ${label} has negative brace depth`);
  }
  if (depth !== 0) throw new Error(`Generated WGSL for ${label} has unbalanced braces (${depth})`);
}

function extractMarkedBlock(src, target, { allowBootstrap = false } = {}) {
  const id = typeof target === 'string' ? target : target.id;
  const beginRe = new RegExp(`// BEGIN GENERATED SLANG WGSL \\(${id}(?: \\| slang=([0-9a-f]{16}) \\| wgsl=([0-9a-f]{16}))?\\)`);
  const endMarker = `// END GENERATED SLANG WGSL (${id})`;
  const m = beginRe.exec(src);
  if (!m) {
    if (allowBootstrap && target && typeof target === 'object' && target.scriptId) {
      const openTag = `<script id="${target.scriptId}" type="text/plain">`;
      const oi = src.indexOf(openTag);
      if (oi < 0) throw new Error(`Missing <script id="${target.scriptId}"> in index.html`);
      const afterOpen = src.indexOf('\n', oi);
      const innerStart = afterOpen >= 0 ? afterOpen + 1 : oi + openTag.length;
      const closeIdx = src.indexOf('</script>', innerStart);
      if (closeIdx < 0) throw new Error(`Missing closing </script> for "${target.scriptId}" in index.html`);
      let innerEnd = closeIdx;
      while (innerEnd > innerStart && (src[innerEnd - 1] === '\n' || src[innerEnd - 1] === '\r')) innerEnd--;
      return {
        start: innerStart,
        end: innerEnd,
        slangHash: null,
        wgslHash: null,
        body: src.slice(innerStart, innerEnd).replace(/\r\n/g, '\n').trim(),
      };
    }
    throw new Error(`Missing BEGIN marker for Slang WGSL block "${id}" in index.html`);
  }
  const bi = m.index;
  const lineEnd = src.indexOf('\n', bi);
  const bodyStart = lineEnd >= 0 ? lineEnd + 1 : bi + m[0].length;
  const ei = src.indexOf(endMarker, bodyStart);
  if (ei < 0) throw new Error(`Missing END marker for Slang WGSL block "${id}" in index.html`);
  const rawBody = src.slice(bodyStart, ei).replace(/\r\n/g, '\n').trim();
  return {
    start: bi,
    end: ei + endMarker.length,
    slangHash: m[1] || null,
    wgslHash: m[2] || null,
    body: rawBody,
  };
}

function renderMarkedBlock(id, slangHash, body, eol) {
  const wgslHash = sha16(body);
  const begin = `// BEGIN GENERATED SLANG WGSL (${id} | slang=${slangHash} | wgsl=${wgslHash})`;
  const end = `// END GENERATED SLANG WGSL (${id})`;
  return [begin, body.replace(/\r?\n/g, eol), end].join(eol);
}

export function syncSlangWgsl({ write = false, requireCompiler = false } = {}) {
  const slangc = findSlangc();
  if ((write || requireCompiler) && !slangc) {
    throw new Error('slangc compiler not found; expected native/.toolchain/slang/bin/slangc(.exe) or FRAME_SLANGC');
  }
  const htmlRaw = readFileSync(HTML_PATH, 'utf8');
  const eol = htmlRaw.includes('\r\n') ? '\r\n' : '\n';
  let nextHtml = htmlRaw;
  const fnSigsByTarget = new Map();
  const blocks = [];
  const drifts = [];

  for (const target of TARGETS) {
    const slangHash = computeTargetSourceHash(target);
    const existing = extractMarkedBlock(nextHtml, target, { allowBootstrap: write });
    checkWgslHygiene(existing.body, target.id);

    if (slangc) {
      const priorSigs = target.dedupeFrom ? fnSigsByTarget.get(target.dedupeFrom) : null;
      const { body, emittedFnSigs } = compileTargetWgsl(slangc, target, priorSigs);
      fnSigsByTarget.set(target.id, emittedFnSigs);
      const rendered = renderMarkedBlock(target.id, slangHash, body, eol);
      const currentSlice = nextHtml.slice(existing.start, existing.end);
      const drifted = currentSlice !== rendered;
      if (drifted) {
        if (write) {
          nextHtml = nextHtml.slice(0, existing.start) + rendered + nextHtml.slice(existing.end);
        } else {
          drifts.push({ id: target.id, reason: 'compiled-wgsl-mismatch', expectedSlang: slangHash, foundSlang: existing.slangHash });
        }
      }
      blocks.push({ id: target.id, bytes: body.length, slangHash, wgslHash: sha16(body), drifted, verifiedBy: 'slangc-live' });
    } else {
      const actualWgslHash = sha16(existing.body);
      const slangMismatch = existing.slangHash !== slangHash;
      const wgslMismatch = existing.wgslHash !== actualWgslHash;
      if (slangMismatch || wgslMismatch) {
        drifts.push({
          id: target.id,
          reason: slangMismatch ? 'slang-source-hash-mismatch' : 'wgsl-body-hash-mismatch',
          expectedSlang: slangHash,
          foundSlang: existing.slangHash,
          expectedWgsl: actualWgslHash,
          foundWgsl: existing.wgslHash,
        });
      }
      blocks.push({ id: target.id, bytes: existing.body.length, slangHash, wgslHash: actualWgslHash, drifted: slangMismatch || wgslMismatch, verifiedBy: 'sha256-digest' });
    }
  }

  const htmlChanged = nextHtml !== htmlRaw;
  if (write && htmlChanged) {
    writeFileSync(HTML_PATH, nextHtml, 'utf8');
  }

  return {
    ok: write ? true : drifts.length === 0,
    compiler: slangc ? 'slangc' : 'digest-only',
    blockCount: blocks.length,
    totalWgslBytes: blocks.reduce((s, b) => s + b.bytes, 0),
    htmlChanged,
    drifts,
    blocks,
  };
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const write = process.argv.includes('--write');
  const requireCompiler = process.argv.includes('--require-compiler');
  const res = syncSlangWgsl({ write, requireCompiler });
  if (!res.ok) {
    console.error('FAIL slang-wgsl sync check:', JSON.stringify(res, null, 2));
    process.exit(1);
  }
  console.log(
    `${write ? 'SYNCED' : 'PASS'} slang-wgsl (${res.blockCount} blocks, ${res.totalWgslBytes} B WGSL, mode=${res.compiler})`
  );
}
