#!/usr/bin/env node
// Single source of truth generator & drift verifier for Slang -> WebGPU WGSL blocks in index.html.
// Compiles shared math helper blocks (wgsl_sync_exports.slang) and full multi-entry compute
// shader modules (Unite, NormalMap, FastPatch) via Slang -> WGSL.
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
    id: 'pathtracer-common',
    entry: 'csSyncPtCommon',
    sources: ['shared/frame_pbr.slang', 'shared/frame_studio.h', 'shared/wgsl_sync_exports.slang'],
    wrap(decls) {
      const lum = findByPrefix(decls, 'fn', 'frameLuminance').name;
      return `fn luminance(c: vec3f) -> f32 { return ${lum}(c); }`;
    },
  },
  {
    id: 'pathtracer-viewport-triplanar',
    entry: 'csSyncPtViewport',
    sources: ['shared/frame_sampling.h', 'shared/frame_viewport_math.slang', 'shared/frame_color.h', 'shared/wgsl_sync_exports.slang'],
    wrap(decls) {
      const r2 = findByPrefix(decls, 'fn', 'frameBlueR2').name;
      const cw = findByPrefix(decls, 'fn', 'frameCubeWeights').name;
      const uv = findByPrefix(decls, 'fn', 'frameCubeAxisUV').name;
      const du = findByPrefix(decls, 'fn', 'frameCubeAxisUVDeriv').name;
      const mc = findByPrefix(decls, 'fn', 'frameMapChannel').name;
      const pn = findByPrefix(decls, 'fn', 'framePerturbWorldNormal').name;
      return [
        `fn cubeWeights(n: vec3f) -> vec3f { return ${cw}(n); }`,
        `fn blueR2(p: vec2u, sampleIdx: u32, salt: u32) -> vec2f { return ${r2}(p, sampleIdx, salt); }`,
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
    dedupeFrom: 'pathtracer-common',
    sources: ['shared/frame_pbr.slang', 'shared/frame_studio.h', 'shared/wgsl_sync_exports.slang'],
    wrap(decls) {
      const d2e = findByPrefix(decls, 'fn', 'frameDirToEquirect').name;
      const e2d = findByPrefix(decls, 'fn', 'frameEquirectToDir').name;
      const df0 = findByPrefix(decls, 'fn', 'frameDielectricF0').name;
      const fs = findByPrefix(decls, 'fn', 'fresnelSchlick').name;
      const sf = findByPrefix(decls, 'fn', 'frameSurfaceFresnel').name;
      const gd = findByPrefix(decls, 'fn', 'ggxD').name;
      const g1 = findByPrefix(decls, 'fn', 'ggxG1').name;
      const g2 = findByPrefix(decls, 'fn', 'ggxG2').name;
      const ms = findByPrefix(decls, 'fn', 'ggxMultiScatterScale').name;
      const bfFn = findByPrefix(decls, 'fn', 'frameEvalBrdfFront').name;
      const bfSt = findByPrefix(decls, 'struct', 'FrameBrdfFront');
      const bfFields = parseStructFields(bfSt.text);
      if (bfFields.length !== 2) throw new Error(`Unexpected FrameBrdfFront fields: ${JSON.stringify(bfFields)}`);
      const gf = findByPrefix(decls, 'fn', 'evalSmartGlassFresnel').name;
      const ga = findByPrefix(decls, 'fn', 'evalSmartGlassAbsorption').name;
      const gtFn = findByPrefix(decls, 'fn', 'frameEvalSmartGlassTransmit').name;
      const gtSt = findByPrefix(decls, 'struct', 'FrameSmartGlassTransmit');
      const gtFields = parseStructFields(gtSt.text);
      if (gtFields.length !== 4) throw new Error(`Unexpected FrameSmartGlassTransmit fields: ${JSON.stringify(gtFields)}`);
      const sssFn = findByPrefix(decls, 'fn', 'evalSmartSssSlab').name;
      const sssSt = findByPrefix(decls, 'struct', 'SmartSssResult');
      const sssFields = parseStructFields(sssSt.text);
      if (sssFields.length !== 2) throw new Error(`Unexpected SmartSssResult fields: ${JSON.stringify(sssFields)}`);
      const ssa = findByPrefix(decls, 'fn', 'frameSssStepAlbedo').name;
      const ssf = findByPrefix(decls, 'fn', 'frameSssSampleFreeFlight').name;
      const onbFn = findByPrefix(decls, 'fn', 'frameMakeOnb').name;
      const onbSt = findByPrefix(decls, 'struct', 'FrameOnb');
      const onbFields = parseStructFields(onbSt.text);
      if (onbFields.length !== 3) throw new Error(`Unexpected FrameOnb fields: ${JSON.stringify(onbFields)}`);
      const vndf = findByPrefix(decls, 'fn', 'frameSampleGgxVndfLocal').name;
      const cosH = findByPrefix(decls, 'fn', 'frameSampleCosineHemisphereLocal').name;
      const sph = findByPrefix(decls, 'fn', 'frameSampleUniformSphere').name;
      const cone = findByPrefix(decls, 'fn', 'frameSampleUniformCone').name;
      const oct = findByPrefix(decls, 'fn', 'frameUnpackOctNormal16').name;
      const off = findByPrefix(decls, 'fn', 'frameOffsetRay').name;
      return [
        `fn offsetRay(p: vec3f, n: vec3f) -> vec3f { return ${off}(p, n, 1.0); }`,
        `fn decodeOct(bits: u32) -> vec3f { return ${oct}(bits); }`,
        `fn makeONB(n: vec3f) -> mat3x3f { let o = ${onbFn}(n); return mat3x3f(o.${onbFields[0].name}, o.${onbFields[1].name}, o.${onbFields[2].name}); }`,
        `fn sampleGGXVNDF(ve: vec3f, alpha: f32, u: vec2f) -> vec3f { return ${vndf}(ve, alpha, u.x, u.y); }`,
        `fn sampleCosHemisphere(u: vec2f) -> vec3f { return ${cosH}(u.x, u.y); }`,
        `fn sampleUniformSphere(u: vec2f) -> vec3f { return ${sph}(u.x, u.y); }`,
        `fn sampleUniformCone(axis: vec3f, cosHalfAngle: f32, u: vec2f) -> vec3f { return ${cone}(axis, cosHalfAngle, u.x, u.y); }`,
        `fn dirToEquirect(d: vec3f) -> vec2f { return ${d2e}(d); }`,
        `fn equirectToDir(uv: vec2f) -> vec3f { return ${e2d}(uv); }`,
        `fn dielectricF0(base: vec3f, metal: f32, ior: f32) -> vec3f { return ${df0}(base, metal, ior); }`,
        `fn fresnelSchlick(cosT: f32, f0: vec3f) -> vec3f { return ${fs}(cosT, f0); }`,
        `fn evalSurfaceFresnel(cosT: f32, f0: vec3f, base: vec3f, metal: f32, ior: f32, transmission: f32, frontFace: bool, isClosed: bool) -> vec3f { return ${sf}(cosT, f0, base, metal, ior, transmission, frontFace, isClosed); }`,
        `fn ggxD(nh: f32, a2: f32) -> f32 { return ${gd}(nh, a2); }`,
        `fn ggxG1(cosT: f32, a2: f32) -> f32 { return ${g1}(cosT, a2); }`,
        `fn ggxG2(nv: f32, nl: f32, a2: f32) -> f32 { return ${g2}(nv, nl, a2); }`,
        `fn ggxMultiScatterScale(f0: vec3f, rough: f32, nv: f32) -> vec3f { return ${ms}(f0, rough, nv); }`,
        `struct BrdfFront { value: vec3f, pdfSpec: f32 };`,
        `fn evalBrdfFront(base: vec3f, rough: f32, metal: f32, ior: f32, transmission: f32, frontFace: bool, isClosed: bool, frontDiffScale: f32, N: vec3f, V: vec3f, L: vec3f) -> BrdfFront { let r = ${bfFn}(base, rough, metal, ior, transmission, frontFace, isClosed, frontDiffScale, N, V, L); return BrdfFront(r.${bfFields[0].name}, r.${bfFields[1].name}); }`,
        `fn evalSmartGlassFresnel(cosT: f32, ior: f32, frontFace: bool, isClosed: bool) -> f32 { return ${gf}(cosT, ior, frontFace, isClosed); }`,
        `fn evalSmartGlassAbsorption(baseColor: vec3f, distanceMm: f32, absorptionScale: f32) -> vec3f { return ${ga}(baseColor, distanceMm, absorptionScale); }`,
        `struct SmartGlassTransmit { dir: vec3f, tint: vec3f, isTir: bool, togglesInside: bool };`,
        `fn evalSmartGlassTransmit(V: vec3f, H: vec3f, shadingN: vec3f, geoN: vec3f, baseColor: vec3f, rough: f32, ior: f32, frontFace: bool, isClosed: bool) -> SmartGlassTransmit { let r = ${gtFn}(V, H, shadingN, geoN, baseColor, rough, ior, frontFace, isClosed); return SmartGlassTransmit(r.${gtFields[0].name}, r.${gtFields[1].name}, r.${gtFields[2].name}, r.${gtFields[3].name}); }`,
        `struct SmartSssSlab { thinWeight: f32, thinTint: vec3f };`,
        `fn evalSmartSssSlab(baseColor: vec3f, sss: f32, metal: f32, wallDistMm: f32, sssRadiusMm: f32, isThinOrOpen: bool) -> SmartSssSlab { let r = ${sssFn}(baseColor, sss, metal, wallDistMm, sssRadiusMm, isThinOrOpen); return SmartSssSlab(r.${sssFields[0].name}, r.${sssFields[1].name}); }`,
        `fn sssStepAlbedo(baseColor: vec3f) -> vec3f { return ${ssa}(baseColor); }`,
        `fn sssSampleFreeFlight(u: f32, mfp: f32) -> f32 { return ${ssf}(u, mfp); }`,
      ].join('\n');
    },
  },
  {
    id: 'pathtracer-atrous',
    entry: 'csSyncPtAtrous',
    dedupeFrom: 'pathtracer-common',
    sources: ['shared/frame_pbr.slang', 'shared/frame_studio.h', 'shared/wgsl_sync_exports.slang'],
    wrap(decls) {
      const bw = findByPrefix(decls, 'fn', 'frameAtrousBSplineWeight').name;
      const ew = findByPrefix(decls, 'fn', 'frameAtrousEdgeWeight').name;
      return [
        `fn atrousBSplineWeight(dx: i32, dy: i32) -> f32 { return ${bw}(dx, dy); }`,
        `fn atrousEdgeWeight(planeRatio: f32, cNorm: vec3f, sNorm: vec3f, phiNormal: f32, cRough: f32, sRough: f32, roughScale: f32, cLum: f32, sLum: f32, phiLuma: f32) -> f32 { return ${ew}(planeRatio, cNorm, sNorm, phiNormal, cRough, sRough, roughScale, cLum, sLum, phiLuma); }`,
      ].join('\n');
    },
  },
  {
    id: 'pathtracer-tonemap',
    entry: 'csSyncPtTonemap',
    dedupeFrom: 'pathtracer-common',
    sources: ['shared/frame_pbr.slang', 'shared/frame_studio.h', 'shared/frame_viewport_math.slang', 'shared/frame_color.h', 'shared/wgsl_sync_exports.slang'],
    wrap(decls) {
      const tm = findByPrefix(decls, 'fn', 'agxToneMap').name;
      const sr = findByPrefix(decls, 'fn', 'frameLinearToSRGB').name;
      const di = findByPrefix(decls, 'fn', 'frameApplyDisplayDither8').name;
      return [
        `fn agxTonemap(color: vec3f) -> vec3f { return ${tm}(color); }`,
        `fn linearToSRGB(c: vec3f) -> vec3f { return ${sr}(c); }`,
        `fn applyDisplayDither8(col: vec3f, px: vec2u) -> vec3f { return ${di}(col, px); }`,
      ].join('\n');
    },
  },
  {
    id: 'viewport-material-triplanar',
    entry: 'csSyncVpMaterial',
    sources: ['shared/frame_viewport_math.slang', 'shared/frame_color.h', 'shared/wgsl_sync_exports.slang'],
    wrap(decls) {
      const cw = findByPrefix(decls, 'fn', 'frameCubeWeights').name;
      const uv = findByPrefix(decls, 'fn', 'frameCubeAxisUV').name;
      const mc = findByPrefix(decls, 'fn', 'frameMapChannel').name;
      const pn = findByPrefix(decls, 'fn', 'framePerturbWorldNormal').name;
      return [
        `fn cubeWeights(n: vec3f) -> vec3f { return ${cw}(n); }`,
        `fn cubeAxisUV(p: vec3f, n: vec3f, axis: u32) -> vec2f { return ${uv}(p, n, axis); }`,
        `fn mapChannel(sample: vec4f, ch: f32) -> f32 { return ${mc}(sample, u32(ch)); }`,
        `fn framePerturbNormal(n: vec3f, p1: vec3f, p2: vec3f, u1: vec2f, u2: vec2f, q: vec3f, strength: f32) -> vec3f { return ${pn}(n, p1, p2, u1, u2, q, strength); }`,
      ].join('\n');
    },
  },
  {
    id: 'viewport-env-shade',
    entry: 'csSyncVpEnvShade',
    sources: ['shared/frame_pbr.slang', 'shared/frame_studio.h', 'shared/frame_viewport_math.slang', 'shared/frame_color.h', 'shared/wgsl_sync_exports.slang'],
    wrap(decls) {
      const df0 = findByPrefix(decls, 'fn', 'frameDielectricF0').name;
      const eb = findByPrefix(decls, 'fn', 'frameViewportEnvBrdf').name;
      const gs = findByPrefix(decls, 'fn', 'frameStudioGlassSpecular').name;
      const ign = findByPrefix(decls, 'fn', 'frameIgn').name;
      const di = findByPrefix(decls, 'fn', 'frameApplyDisplayDither8').name;
      return [
        `fn frameDielectricF0(base: vec3f, metal: f32, ior: f32) -> vec3f { return ${df0}(base, metal, ior); }`,
        `fn frameViewportEnvBrdf(f0: vec3f, rough: f32, nv: f32) -> vec3f { return ${eb}(f0, rough, nv); }`,
        `fn frameStudioGlassSpecular(specLin: vec3f, ao: f32) -> vec3f { return ${gs}(specLin, ao); }`,
        `fn frameIgn(px: vec2u, frameIdx: u32) -> f32 { return ${ign}(px, frameIdx); }`,
        `fn frameApplyDisplayDither8(col: vec3f, px: vec2u) -> vec3f { return ${di}(col, px); }`,
      ].join('\n');
    },
  },
  {
    id: 'viewport-env-bake',
    entry: 'csSyncVpEnvBake',
    sources: ['shared/frame_viewport_math.slang', 'shared/frame_color.h', 'shared/wgsl_sync_exports.slang'],
    wrap(decls) {
      const sh = findByPrefix(decls, 'fn', 'frameStudioHorizon').name;
      const dl = findByPrefix(decls, 'fn', 'frameStudioDiffuseLobe').name;
      const sl = findByPrefix(decls, 'fn', 'frameStudioSpecularLobe').name;
      return [
        `fn frameStudioHorizon(ny: f32, rough: f32, isDiffuse: bool, sss: f32) -> f32 { return ${sh}(ny, rough, isDiffuse, sss); }`,
        `fn frameStudioDiffuseLobe(cosine: f32, sss: f32) -> f32 { return ${dl}(cosine, sss); }`,
        `fn frameStudioSpecularLobe(cosine: f32, sharpness: f32, rough: f32) -> f32 { return ${sl}(cosine, sharpness, rough); }`,
      ].join('\n');
    },
  },
  {
    id: 'viewport-wire-stroke',
    entry: 'csSyncVpWire',
    sources: ['shared/frame_pbr.slang', 'shared/frame_studio.h', 'shared/frame_viewport_math.slang', 'shared/frame_color.h', 'shared/wgsl_sync_exports.slang'],
    wrap(decls) {
      const mw = findByPrefix(decls, 'fn', 'frameModulateWireStroke').name;
      const ws = findByPrefix(decls, 'fn', 'frameWireStrokeStrength').name;
      const vn = findByPrefix(decls, 'fn', 'frameVisibleNormal').name;
      const lum = findByPrefix(decls, 'fn', 'frameLuminance').name;
      const oct = findByPrefix(decls, 'fn', 'frameDecodeOctNormal').name;
      return [
        `fn frameLuminance(c: vec3f) -> f32 { return ${lum}(c); }`,
        `fn frameVisibleNormal(n: vec3f, toEye: vec3f) -> vec3f { return ${vn}(n, toEye); }`,
        `fn frameWireStrokeStrength(distPx: vec3f, frequency: f32) -> f32 { return ${ws}(distPx, frequency); }`,
        `fn frameModulateWireStroke(col: vec3f, distPx: vec3f, frequency: f32, lightWire: bool, luma: f32) -> vec3f { return ${mw}(col, distPx, frequency, lightWire, luma); }`,
        `fn decodeOct(e: vec2f) -> vec3f { return ${oct}(e); }`,
      ].join('\n');
    },
  },
  {
    id: 'viewport-line-visibility',
    entry: 'csSyncVpLineVis',
    sources: ['shared/frame_viewport_math.slang', 'shared/frame_color.h', 'shared/wgsl_sync_exports.slang'],
    wrap(decls) {
      const inc = findByPrefix(decls, 'fn', 'frameLineIncidentTriangle').name;
      const ep = findByPrefix(decls, 'fn', 'frameLineEndpointsOnPlane').name;
      const ps = findByPrefix(decls, 'fn', 'frameLinePlaneSide').name;
      return [
        `fn frameLineIncidentTriangle(x: vec3f, y: vec3f, z: vec3f, a: vec3f, b: vec3f, fan: bool) -> bool { return ${inc}(x, y, z, a, b, fan); }`,
        `fn frameLineEndpointsOnPlane(plane: vec4f, a: vec3f, b: vec3f) -> bool { return ${ep}(plane, a, b); }`,
        `fn frameLinePlaneSide(plane: vec4f, p: vec3f, camSide: f32) -> i32 { return ${ps}(plane, p, camSide); }`,
      ].join('\n');
    },
  },
  {
    id: 'viewport-oct-normal',
    entry: 'csSyncOctNormal',
    sources: ['shared/frame_pbr.slang', 'shared/frame_studio.h', 'shared/wgsl_sync_exports.slang'],
    wrap(decls) {
      const pk = findByPrefix(decls, 'fn', 'framePackOctNormal16').name;
      const up = findByPrefix(decls, 'fn', 'frameUnpackOctNormal16').name;
      const dc = findByPrefix(decls, 'fn', 'frameDecodeOctNormal').name;
      return [
        `fn framePackOctNormal16(n: vec3f) -> u32 { return ${pk}(n); }`,
        `fn frameUnpackOctNormal16(packed: u32) -> vec3f { return ${up}(packed); }`,
        `fn frameDecodeOctNormal(o: vec2f) -> vec3f { return ${dc}(o); }`,
      ].join('\n');
    },
  },
  {
    id: 'ui-sdf-lcd',
    entry: 'csSyncUiSdf',
    sources: ['shared/frame_ui_math.slang', 'shared/frame_color.h', 'shared/wgsl_sync_exports.slang'],
    wrap(decls) {
      const paintSt = findByPrefix(decls, 'struct', 'FrameUiPaint');
      const paintFields = parseStructFields(paintSt.text);
      if (paintFields.length !== 2) throw new Error(`Unexpected FrameUiPaint fields: ${JSON.stringify(paintFields)}`);
      const om = findByPrefix(decls, 'fn', 'frameUiOrderedMask').name;
      const em = findByPrefix(decls, 'fn', 'frameUiEdgeMask').name;
      const px = findByPrefix(decls, 'fn', 'frameUiPixel').name;
      const sdf = findByPrefix(decls, 'fn', 'frameUiRoundedBoxSdf').name;
      const box = findByPrefix(decls, 'fn', 'frameUiRoundedBoxComposite').name;
      const hg = findByPrefix(decls, 'fn', 'frameUiHslGrad').name;
      const ck = findByPrefix(decls, 'fn', 'frameUiChecker').name;
      const sp = findByPrefix(decls, 'fn', 'frameUiMaterialSphere').name;
      return [
        `struct Paint { source: vec4f, coverage: vec4f };`,
        `fn ordered(rgb: vec3f, gray: f32, stripes: u32) -> vec3f { return ${om}(rgb, gray, stripes); }`,
        `fn edge(gray: f32, dx: f32, stripes: u32) -> vec3f { return ${em}(gray, dx, stripes); }`,
        `fn ink(rgb: vec3f, mask: vec3f, a: f32) -> Paint { let p = ${px}(rgb, mask, a); return Paint(p.${paintFields[0].name}, p.${paintFields[1].name}); }`,
        `fn roundedBoxComposite(delta: vec2f, halfSize: vec2f, radius: f32, borderWidth: f32, fill: vec4f, border: vec4f, stripes: u32) -> Paint { let p = ${box}(${sdf}(delta, halfSize, radius), borderWidth, fill, border, stripes); return Paint(p.${paintFields[0].name}, p.${paintFields[1].name}); }`,
        `fn uiHslGrad(t: f32, h: f32, s: f32, l: f32, axis: i32, alpha: f32) -> vec4f { return ${hg}(t, h, s, l, axis, alpha); }`,
        `fn uiChecker(relPx: vec2f, cellPx: f32, cellA: vec4f, cellB: vec4f) -> vec4f { return ${ck}(relPx, cellPx, cellA, cellB); }`,
        `fn uiMaterialSphere(uv: vec2f, sizePx: vec2f, hsla: vec4f, packedPbr: u32, ior: f32, darkBg: bool, hasAlbedo: bool, albedoRgb: vec3f) -> vec4f { return ${sp}(uv, sizePx, hsla, packedPbr, ior, darkBg, hasAlbedo, albedoRgb); }`,
      ].join('\n');
    },
  },
  {
    id: 'normal-map',
    kind: 'module',
    scriptId: 'frame-normal-map-kernel',
    slangFile: 'shared/frame_normal_map.slang',
    entries: ['prepare', 'morphology', 'seed', 'distance', 'bevel', 'downsample', 'normal'],
    autoEntries: true,
    sources: ['shared/frame_normal_map.slang'],
  },
  {
    id: 'fast-patch',
    kind: 'module',
    scriptId: 'frame-fast-patch-wgsl',
    slangFile: 'shared/frame_fast_patch.slang',
    entries: ['prepEdges', 'prepCells', 'evalAliases', 'organicEval', 'incidentNormals'],
    perEntry: true,
    sectionMarkers: [
      { entry: 'prepEdges', header: '// === EDGES ===' },
      { header: '// === RIBBON ===' },
      { entry: 'prepCells', header: '// === PREP ===' },
      { header: '// === GRID ===' },
      { entry: 'evalAliases', header: '// === EVAL ===' },
      { entry: 'organicEval', header: '// === ORGANIC ===' },
      { entry: 'incidentNormals', header: '// === INCIDENT NORMALS ===' },
    ],
    sources: [
      'shared/frame_pbr.slang',
      'shared/frame_studio.h',
      'shared/frame_patch_math.slang',
      'shared/frame_fast_patch_core.slang',
      'shared/frame_fast_patch.slang',
    ],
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
    ? [
        target.id,
        'module',
        target.scriptId,
        target.slangFile,
        target.entries.join(','),
        target.perEntry ? 'perEntry' : 'shared',
        target.sectionMarkers ? JSON.stringify(target.sectionMarkers) : '',
      ]
    : [target.id, target.entry, target.wrap.toString()];
  for (const rel of target.sources) {
    parts.push(rel, readFileSync(join(SHADERS_DIR, rel), 'utf8').replace(/\r\n/g, '\n'));
  }
  return sha16(parts.join('\n---FRAME-SLANG-SYNC---\n'));
}

function dedupeModuleDecls(raw, expectedEntries, label) {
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
          throw new Error(`Conflicting duplicate struct ${d.name} in ${label}`);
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
          throw new Error(`Binding collision on group ${bindM[2]} binding ${bindM[1]} in ${label}: ${seenBindings.get(bKey)} vs ${d.name}`);
        }
        seenBindings.set(bKey, d.name);
      }
      if (seenVars.has(d.name)) {
        if (seenVars.get(d.name) !== compact) {
          throw new Error(`Conflicting duplicate var ${d.name} in ${label}`);
        }
        continue;
      }
      seenVars.set(d.name, compact);
      kept.push(compact);
    } else if (d.kind === 'fn') {
      if (d.isCompute) {
        if (foundEntries.has(d.name)) {
          throw new Error(`Duplicate @compute entry point ${d.name} in ${label}`);
        }
        foundEntries.add(d.name);
        kept.push(compact);
      } else {
        const sig = fnTypeSig(compact);
        if (seenFns.has(d.name)) {
          if (seenFns.get(d.name) !== sig) {
            throw new Error(`Conflicting helper signature for ${d.name} in ${label}: ${sig} vs ${seenFns.get(d.name)}`);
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

  for (const e of expectedEntries) {
    if (!foundEntries.has(e)) {
      throw new Error(`Missing expected @compute entry point "${e}" in ${label}`);
    }
  }

  const body = kept.join('\n\n').trim();
  checkWgslHygiene(body, label);
  return body;
}

function compileModuleTargetWgsl(slangc, target) {
  if (target.perEntry) {
    const byEntry = new Map();
    for (const e of target.entries) {
      const args = [join(SHADERS_DIR, target.slangFile), '-target', 'wgsl', '-I', SHADERS_DIR, '-entry', e, '-stage', 'compute'];
      const raw = execFileSync(slangc, args, { encoding: 'utf8', maxBuffer: 16 * 1024 * 1024 });
      byEntry.set(e, dedupeModuleDecls(raw, [e], `${target.id}:${e}`));
    }
    const sections = [];
    if (target.sectionMarkers) {
      for (const sec of target.sectionMarkers) {
        sections.push(sec.header);
        if (sec.entry) {
          const code = byEntry.get(sec.entry);
          if (!code) throw new Error(`Missing compiled entry "${sec.entry}" for section "${sec.header}" in ${target.id}`);
          sections.push(code);
        }
      }
    } else {
      for (const e of target.entries) {
        sections.push(`// === ${e} ===`);
        sections.push(byEntry.get(e));
      }
    }
    const body = sections.join('\n\n').trim();
    checkWgslHygiene(body, target.id);
    return { body, emittedFnSigs: new Map(), emittedStructs: new Map() };
  }

  const args = [join(SHADERS_DIR, target.slangFile), '-target', 'wgsl', '-I', SHADERS_DIR];
  if (!target.autoEntries) {
    for (const e of target.entries) args.push('-entry', e, '-stage', 'compute');
  }
  const raw = execFileSync(slangc, args, { encoding: 'utf8', maxBuffer: 16 * 1024 * 1024 });
  const body = dedupeModuleDecls(raw, target.entries, target.id);
  return { body, emittedFnSigs: new Map(), emittedStructs: new Map() };
}

function compileTargetWgsl(slangc, target, prior) {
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
  const emittedStructs = new Map();
  const priorFnSigs = prior?.emittedFnSigs || null;
  const priorStructs = prior?.emittedStructs || null;
  const structFieldRenames = new Map();
  let wrappers = target.wrap(allDecls);
  // Slang can emit unused helpers such as generated struct constructors.
  // Follow calls from the public wrappers, preserving the original declaration order.
  const helpers = new Map(allDecls.filter(d => d.kind === 'fn').map(d => [d.name, d.text]));
  const used = new Set();
  function visitCalls(source) {
    for (const [, name] of source.matchAll(/\b([A-Za-z_]\w*)\s*\(/g)) {
      if (!helpers.has(name) || used.has(name)) continue;
      used.add(name);
      visitCalls(helpers.get(name));
    }
  }
  visitCalls(wrappers);
  const otherStructFieldNames = new Set();
  for (const d of allDecls) {
    if (d.kind !== 'struct' || /^Sync/.test(d.name)) continue;
    if (priorStructs && priorStructs.has(d.name)) continue;
    for (const f of parseStructFields(d.text)) otherStructFieldNames.add(f.name);
  }
  for (const d of allDecls) {
    if (d.kind === 'var') continue;
    if (d.kind === 'struct' && /^Sync/.test(d.name)) continue;
    if (d.kind === 'fn' && !used.has(d.name)) continue;
    if (d.kind === 'struct' && priorStructs && priorStructs.has(d.name)) {
      const got = parseStructFields(d.text);
      const exp = priorStructs.get(d.name);
      const sameLayout = got.length === exp.length && got.every((f, i) =>
        f.type === exp[i].type && f.name.replace(/_\d+$/, '') === exp[i].name.replace(/_\d+$/, '')
      );
      if (!sameLayout) {
        throw new Error(`Deduplicated struct mismatch for ${d.name} in ${target.id}: ${JSON.stringify(got)} vs ${JSON.stringify(exp)}`);
      }
      for (let i = 0; i < got.length; i++) {
        if (got[i].name !== exp[i].name) {
          if (otherStructFieldNames.has(got[i].name)) {
            throw new Error(`Ambiguous deduplicated struct field rename ${got[i].name} -> ${exp[i].name} in ${target.id}`);
          }
          structFieldRenames.set(got[i].name, exp[i].name);
        }
      }
      continue;
    }
    if (d.kind === 'fn' && priorFnSigs && priorFnSigs.has(d.name)) {
      const got = fnTypeSig(d.text);
      const exp = priorFnSigs.get(d.name);
      if (got !== exp) {
        throw new Error(`Deduplicated helper signature mismatch for ${d.name} in ${target.id}: ${got} vs ${exp}`);
      }
      continue;
    }
    if (d.kind === 'struct') emittedStructs.set(d.name, parseStructFields(d.text));
    if (d.kind === 'fn') emittedFnSigs.set(d.name, fnTypeSig(d.text));
    kept.push(compactWgslDecl(d.text));
  }

  let body = [...kept, wrappers].join('\n\n').trim();
  if (structFieldRenames.size > 0) {
    const pattern = new RegExp(`\\.(${[...structFieldRenames.keys()].join('|')})\\b`, 'g');
    body = body.replace(pattern, (_, name) => '.' + structFieldRenames.get(name));
  }
  checkWgslHygiene(body, target.id);
  return { body, emittedFnSigs, emittedStructs };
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
  const emittedByTarget = new Map();
  const blocks = [];
  const drifts = [];

  for (const target of TARGETS) {
    const slangHash = computeTargetSourceHash(target);
    const existing = extractMarkedBlock(nextHtml, target, { allowBootstrap: write });
    checkWgslHygiene(existing.body, target.id);

    if (slangc) {
      const prior = target.dedupeFrom ? emittedByTarget.get(target.dedupeFrom) : null;
      const { body, emittedFnSigs, emittedStructs } = compileTargetWgsl(slangc, target, prior);
      emittedByTarget.set(target.id, { emittedFnSigs, emittedStructs });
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
