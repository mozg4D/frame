#!/usr/bin/env node
/**
 * Read-only, dependency-free native/Slang ABI and source-contract verifier.
 * Run: node tests/pro-shader-layout-contract.mjs [--mutation-test]
 * Output: one JSON object per line; exit 0 only when every check passes.
 *
 * This is a deliberately bounded source parser, NOT compiler reflection. Unknown
 * ABI syntax fails closed. It models the standard-layout scalar C++ declarations
 * used here, DXIL StructuredBuffer scalar alignment, and HLSL cbuffer row packing.
 * Field offsets, live byte extent, padded cbuffer extent, C++ sizeof/alignment and
 * descriptor stride are separate quantities. In particular UiPush has 20 live
 * bytes and a 32-byte rounded cbuffer extent; its root has 64 bytes of capacity.
 *
 * Packing references:
 * https://microsoft.github.io/hlsl-specs/specs/9-Resources.html#ConstantBufferLayout
 * https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/dx-graphics-hlsl-packing-rules
 * No source files, generated files, build products, or external dependencies are
 * written. Mutation witnesses operate exclusively on in-memory source copies.
 */
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { createHash } from 'node:crypto';
import { execFileSync } from 'node:child_process';
import assert from 'node:assert/strict';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const args = new Set(process.argv.slice(2));
const up = (n, a) => Math.ceil(n / a) * a;
const esc = s => s.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
const lineAt = (s, i) => s.slice(0, i).split('\n').length;
const where = (file, s, i) => `${file}:${lineAt(s, i)}`;

function insist(condition, message) {
  if (!condition) throw new Error(message);
}

function walk(dir) {
  return fs.readdirSync(path.join(root, dir), { withFileTypes: true })
    .sort((a, b) => a.name.localeCompare(b.name, 'en'))
    .flatMap(e => e.isDirectory() ? walk(`${dir}/${e.name}`) : e.isFile() ? [`${dir}/${e.name}`] : []);
}

// Preserve byte positions and newlines, and do not mistake comment markers in
// quoted paths, raw strings, or character literals for comments.
function lexical(source, hideStrings = false) {
  let out = '', i = 0;
  const blank = s => s.replace(/[^\n]/g, ' ');
  while (i < source.length) {
    let end = i;
    if (source.startsWith('//', i)) {
      end = source.indexOf('\n', i);
      if (end < 0) end = source.length;
      out += blank(source.slice(i, end)); i = end; continue;
    }
    if (source.startsWith('/*', i)) {
      end = source.indexOf('*/', i + 2);
      insist(end >= 0, `unterminated block comment at offset ${i}`);
      end += 2; out += blank(source.slice(i, end)); i = end; continue;
    }
    const raw = /^R"([^\s()\\]{0,16})\(/.exec(source.slice(i, i + 20));
    if (raw) {
      const terminator = `)${raw[1]}"`;
      end = source.indexOf(terminator, i + raw[0].length);
      insist(end >= 0, `unterminated raw string at offset ${i}`);
      end += terminator.length;
    } else if (source[i] === '"' || source[i] === "'") {
      // A digit separator in a numeric literal is not a character literal.
      if (source[i] === "'" && /[0-9a-f]/i.test(source[i - 1] ?? '') && /[0-9a-f]/i.test(source[i + 1] ?? '')) {
        out += source[i++]; continue;
      }
      const q = source[i]; end = i + 1;
      while (end < source.length && source[end] !== q) end += source[end] === '\\' ? 2 : 1;
      insist(end < source.length, `unterminated string at offset ${i}`); ++end;
    }
    if (end > i) { out += hideStrings ? blank(source.slice(i, end)) : source.slice(i, end); i = end; }
    else out += source[i++];
  }
  return out;
}

function closeAt(code, start, open = '{', close = '}') {
  insist(code[start] === open, `expected ${open} at ${start}`);
  let depth = 1;
  for (let i = start + 1; i < code.length; ++i) {
    if (code[i] === open) ++depth;
    if (code[i] === close && --depth === 0) return i;
  }
  throw new Error(`unbalanced ${open} at ${start}`);
}

function splitTop(s, separator = ',') {
  const parts = []; let start = 0, b = 0, p = 0, a = 0;
  for (let i = 0; i < s.length; ++i) {
    if (s[i] === separator && !b && !p && !a) { parts.push(s.slice(start, i).trim()); start = i + 1; }
    if (s[i] === '{') ++b; if (s[i] === '}') --b;
    if (s[i] === '(') ++p; if (s[i] === ')') --p;
    if (s[i] === '[') ++a; if (s[i] === ']') --a;
  }
  parts.push(s.slice(start).trim()); return parts;
}

class Sources {
  constructor(texts) { this.texts = texts; this.cache = new Map(); }
  get(file) {
    insist(this.texts.has(file), `missing input ${file}`);
    if (!this.cache.has(file)) {
      const text = this.texts.get(file);
      this.cache.set(file, { text, code: lexical(text), mask: lexical(text, true) });
    }
    return this.cache.get(file);
  }
  files(prefix) { return [...this.texts.keys()].filter(f => f.startsWith(prefix)).sort(); }
}

function parseStruct(db, file, name) {
  const s = db.get(file);
  const re = new RegExp(`\\bstruct\\s+(?:alignas\\s*\\(\\s*(\\d+)\\s*\\)\\s+)?${esc(name)}\\s*\\{`, 'g');
  const matches = [...s.mask.matchAll(re)];
  insist(matches.length === 1, `${file}: expected one supported definition of ${name}, found ${matches.length}`);
  const m = matches[0], start = m.index + m[0].length - 1, end = closeAt(s.mask, start);
  const body = s.code.slice(start + 1, end), mask = s.mask.slice(start + 1, end);
  insist(!/^\s*#/m.test(body) && !/\b(virtual|union|alignas\s*\([^0-9])\b/.test(body), `${file}:${name}: unsupported conditional/ABI construct`);
  const fields = []; let from = 0;
  for (let i = 0; i < mask.length; ++i) {
    if (mask[i] === '{') {
      const prefix = mask.slice(from, i).trim().replace(/^alignas\s*\(\d+\)\s*/, '');
      const endBody = closeAt(mask, i);
      if (prefix.includes('(') && !prefix.includes('=')) {
        // Inline non-virtual methods in Vec*f/Mat4f do not contribute storage.
        insist(!/\bvirtual\b/.test(prefix), `${name}: virtual ABI is unsupported`);
        from = endBody + 1;
      }
      i = endBody; continue;
    }
    if (mask[i] !== ';') continue;
    const rawDeclaration = body.slice(from, i);
    const declaration = rawDeclaration.trim();
    const declarationOffset = start + 1 + from + Math.max(0, rawDeclaration.search(/\S/));
    from = i + 1;
    if (!declaration) continue;
    if (/^static\b/.test(declaration)) continue;
    const d = /^(?:(row_major|column_major)\s+)?(?:alignas\s*\(\s*(\d+)\s*\)\s+)?([\w:]+)\s+([\s\S]+)$/.exec(declaration);
    insist(d, `${where(file, s.text, declarationOffset)}: unparsed member in ${name}: ${declaration}`);
    for (const item of splitTop(d[4])) {
      const member = /^(\w+)\s*((?:\[\s*\d+\s*\]\s*)*)(?:=\s*[\s\S]*|\{[\s\S]*\})?$/.exec(item);
      insist(member, `${where(file, s.text, declarationOffset)}: unsupported member ${name}.${item}`);
      const dims = [...member[2].matchAll(/\[\s*(\d+)\s*\]/g)].map(x => +x[1]);
      insist(dims.every(n => n > 0 && n < 100000), `${name}: unsupported array extent`);
      fields.push({ name: member[1], type: d[3], dims, align: +(d[2] ?? 0), major: d[1], ref: where(file, s.text, declarationOffset) });
    }
  }
  insist(!body.slice(from).trim(), `${file}:${name}: trailing unparsed declaration`);
  insist(fields.length > 0 && new Set(fields.map(f => f.name)).size === fields.length, `${file}:${name}: missing/duplicate fields`);
  return { name, file, fields, align: +(m[1] ?? 0), ref: where(file, s.text, m.index) };
}

const scalarTypes = {
  float: [4, 'float'], double: [8, 'float'], uint: [4, 'uint'], int: [4, 'int'],
  'std::uint8_t': [1, 'uint'], 'std::uint16_t': [2, 'uint'], 'std::uint32_t': [4, 'uint'], 'std::uint64_t': [8, 'uint'],
  'std::int8_t': [1, 'int'], 'std::int16_t': [2, 'int'], 'std::int32_t': [4, 'int'], 'std::int64_t': [8, 'int'],
};

function layoutEngine(db) {
  const typeSource = db.get('native/src/core/types.hpp').code;
  const aliases = new Map([...typeSource.matchAll(/\busing\s+(\w+)\s*=\s*([\w:]+)\s*;/g)].map(m => [m[1], m[2]]));
  const cache = new Map();
  function typeLayout(type, mode, major = 'column_major', stack = []) {
    if (aliases.has(type) && mode === 'cpp') {
      insist(!stack.includes(type), `recursive alias ${type}`);
      return typeLayout(aliases.get(type), mode, major, [...stack, type]);
    }
    if (scalarTypes[type]) {
      const [size, kind] = scalarTypes[type];
      return { size, live: size, align: size, cells: [{ offset: 0, size, kind }], aggregate: false };
    }
    const vector = /^(float|uint|int)([1-4])(?:x([1-4]))?$/.exec(type);
    if (mode !== 'cpp' && vector) {
      const [width, kind] = scalarTypes[vector[1]], rows = +vector[2], cols = +(vector[3] ?? 1);
      if (!vector[3]) {
        const size = width * rows;
        return { size, live: size, align: width, aggregate: false, cells: Array.from({ length: rows }, (_, i) => ({ offset: width * i, size: width, kind })) };
      }
      const vectors = major === 'row_major' ? rows : cols, lanes = major === 'row_major' ? cols : rows;
      const stride = mode === 'cbuffer' ? up(lanes * width, 16) : lanes * width;
      const live = (vectors - 1) * stride + lanes * width;
      return { size: live, live, align: mode === 'cbuffer' ? 16 : width, aggregate: true,
        cells: Array.from({ length: vectors * lanes }, (_, i) => ({ offset: Math.floor(i / lanes) * stride + i % lanes * width, size: width, kind })) };
    }
    if (mode === 'cpp' && ['Vec2f', 'Vec3f', 'Vec4f', 'Mat4f', 'Float3x4', 'BoundingSphere4f'].includes(type)) {
      if (!cache.has(type)) cache.set(type, structLayout(parseStruct(db, 'native/src/core/math.hpp', type), 'cpp'));
      return cache.get(type);
    }
    throw new Error(`unsupported ${mode} ABI type ${type}; add an explicit, tested layout rule`);
  }
  function structLayout(def, mode) {
    let cursor = 0, align = mode === 'cbuffer' ? 16 : 1;
    const fields = [], cells = [];
    for (const field of def.fields) {
      let t = typeLayout(field.type, mode, field.major);
      for (const count of [...field.dims].reverse()) {
        const stride = up(t.size, mode === 'cbuffer' ? 16 : t.align);
        const entries = [];
        for (let i = 0; i < count; ++i) for (const c of t.cells) entries.push({ ...c, offset: i * stride + c.offset });
        const size = mode === 'cbuffer' ? (count - 1) * stride + t.size : count * stride;
        t = { size, live: size, align: mode === 'cbuffer' ? 16 : t.align, aggregate: true, cells: entries, stride };
      }
      let fa = Math.max(t.align, field.align);
      insist((fa & (fa - 1)) === 0 && fa > 0, `${def.name}.${field.name}: invalid alignment ${fa}`);
      cursor = up(cursor, fa);
      if (mode === 'cbuffer' && !t.aggregate && Math.floor(cursor / 16) !== Math.floor((cursor + t.size - 1) / 16)) cursor = up(cursor, 16);
      const f = { ...field, offset: cursor, size: t.size, cells: t.cells.map(c => ({ ...c, offset: c.offset + cursor })) };
      fields.push(f); cells.push(...f.cells); cursor += t.size; align = Math.max(align, fa);
    }
    align = Math.max(align, def.align);
    insist((align & (align - 1)) === 0, `${def.name}: invalid struct alignment`);
    return { ...def, fields, cells, align, live: cursor, size: up(cursor, align), mode };
  }
  return { typeLayout, structLayout };
}

// Only semantic aliases are specified here. No expected byte offsets or sizes are
// used for C++/Slang pairs: both are calculated from the actual source fields.
const pairs = [
  ['common', 'FrameConstants', 'render/visbuf_renderer.cpp', 'GpuFrameConstants', 'cbuffer'],
  ['common', 'GpuSceneLight', 'scene/scene_store.hpp', 'GpuSceneLight'],
  ['common', 'GpuInstanceData', 'scene/scene_store.hpp', 'GpuInstanceData'],
  ['common', 'GpuMeshDesc', 'geometry/canonical_mesh.hpp', 'GpuMeshDesc'],
  ['common', 'GpuMaterial', 'scene/material.hpp', 'GpuMaterial'],
  ['common', 'GpuVertex', 'geometry/canonical_mesh.hpp', 'GpuVertex'],
  ['common', 'GpuMeshlet', 'geometry/canonical_mesh.hpp', 'GpuMeshlet'],
  ['common', 'PickResult', 'render/visbuf_renderer.hpp', 'PickResultCpu'],
  ['common', 'UiQuad', 'ui/ui_renderer.hpp', 'GpuUiQuad'],
  ['dxr_pathtrace', 'DxrMeshDesc', 'render/dxr_accel.hpp', 'DxrMeshDesc'],
  ['dxr_pathtrace', 'PathTracePush', 'render/dxr_pathtracer.cpp', 'PathTracePush', 'push'],
  ['dxr_resolve', 'ResolvePush', 'render/dxr_pathtracer.cpp', 'ResolvePush', 'push'],
  ['dxr_tlas_build', 'TlasBuildPush', 'render/dxr_accel.cpp', 'TlasBuildPush', 'push'],
  ...['GpuBvhNode', 'GpuBvhTri', 'GpuQuadVertTopo', 'GpuQuadVertHard', 'GpuQuadSeg'].map(n => ['quad_patch_gpu', n, 'geometry/quad_spline_patch.hpp', n]),
  ['quad_patch_gpu', 'QuadPatchPush', 'render/gpu_quad_patch.cpp', 'QuadPatchPushConstants', 'push'],
  ...[['cull_instances', 'Cull'], ['hiz_build', 'Hiz'], ['line_overlay', 'LineMesh'], ['marquee', 'Marquee'], ['pick', 'Pick'], ['visbuf_mesh', 'VisMesh'], ['visbuf_shade', 'WboitComposite']]
    .map(([f, n]) => [f, `${n}Push`, 'render/visbuf_renderer.cpp', `${n}PushConstants`, 'push']),
  ['line_overlay', 'LineMeshPush', 'render/visbuf_renderer.cpp', 'WorldLinePushConstants', 'push'],
  ['spline_rmf_ribbon', 'RmfPush', 'render/gpu_spline_patch.cpp', 'RmfPushConstants', 'push'],
  ['ui_sdf', 'UiPush', 'ui/ui_renderer.cpp', 'UiPushConstants', 'push'],
];

function semanticGroups(cpp, slang) {
  const rename = cpp.name === 'LineMeshPushConstants' ? ['drawMeshletsSrv', 'countersSrv', 'passIndex', 'flags']
    : cpp.name === 'WorldLinePushConstants' ? ['lineVertsSrv', 'vertexCount', 'pad0', 'pad1'] : null;
  let cf = cpp.fields.map(f => ({ name: f.name, offset: f.offset, size: f.size, cells: f.cells }));
  const sf = slang.fields.map((f, i) => ({ name: rename ? (insist(f.name === `p${i}`, 'line push alias order changed'), rename[i]) : f.name, offset: f.offset, size: f.size, cells: f.cells }));
  if (cpp.name === 'GpuInstanceData') {
    const first = cpp.fields[0];
    insist(first.name === 'localToGpuOrigin' && first.type === 'Float3x4' && !first.dims.length, 'GpuInstanceData: unsupported affine representation');
    cf = [0, 1, 2].map(i => ({ name: `r${i}`, offset: first.offset + i * 16, size: 16, cells: first.cells.slice(i * 4, i * 4 + 4) })).concat(cf.slice(1));
  }
  const regroup = cpp.name === 'GpuBvhNode' ? [['bmin', 'bminX', 'bminY', 'bminZ'], ['bmax', 'bmaxX', 'bmaxY', 'bmaxZ']]
    : cpp.name === 'GpuBvhTri' ? [['aNx', 'ax', 'ay', 'az', 'nx'], ['bNy', 'bx', 'by', 'bz', 'ny'], ['cNz', 'cx', 'cy', 'cz', 'nz']] : [];
  for (const [name, ...members] of regroup) {
    const index = cf.findIndex(f => f.name === members[0]);
    const group = cf.slice(index, index + members.length);
    insist(index >= 0 && group.map(f => f.name).join() === members.join(), `${cpp.name}.${name}: alias field order changed`);
    cf.splice(index, members.length, { name, offset: group[0].offset, size: group.reduce((n, f) => n + f.size, 0), cells: group.flatMap(f => f.cells) });
  }
  return [cf, sf];
}

function compareLayouts(cpp, slang, push) {
  for (const f of cpp.fields.filter(f => f.type === 'Mat4f')) {
    const other = slang.fields.find(s => s.name === f.name);
    insist(other?.type === 'float4x4' && other.major !== 'row_major', `${cpp.name}.${f.name}: C++ Mat4f requires column-major shader storage`);
  }
  const [a, b] = semanticGroups(cpp, slang);
  assert.deepEqual(a, b, `${cpp.ref} <-> ${slang.ref}: field order/type/offset mismatch`);
  assert.deepEqual(cpp.cells, slang.cells, `${cpp.name}: scalar lane layout mismatch`);
  assert.equal(cpp.size, push ? slang.live : slang.size, `${cpp.name}: sizeof/stride mismatch`);
}

function selfTests() {
  const texts = new Map([['native/src/core/types.hpp', 'using u32 = std::uint32_t; using f32 = float;']]);
  const db = new Sources(texts), engine = layoutEngine(db);
  let n = 0;
  function lay(body, mode) {
    const file = `fixture${n++}`; texts.set(file, `struct Sample { ${body} };`);
    return engine.structLayout(parseStruct(db, file, 'Sample'), mode);
  }
  assert.deepEqual(lay('float3 a; float b; float2 c;', 'cbuffer').fields.map(f => f.offset), [0, 12, 16]);
  assert.deepEqual(lay('float3 a; float2 b;', 'cbuffer').fields.map(f => f.offset), [0, 16]);
  assert.deepEqual(lay('float3 a; float2 b;', 'structured').fields.map(f => f.offset), [0, 12]);
  assert.equal(lay('float a[3];', 'cbuffer').size, 48);
  assert.equal(lay('float a[3];', 'cpp').size, 12);
  assert.deepEqual(lay('float2 a[2]; float b;', 'cbuffer').fields.map(f => f.offset), [0, 24]);
  assert.equal(lay('float2x3 a;', 'cbuffer').size, 48);
  assert.equal(lay('row_major float2x3 a;', 'cbuffer').size, 32);
  assert.equal(lay('float2x3 a;', 'structured').size, 24);
  assert.equal(lay('u32 a, b = 1; f32 c{0};', 'cpp').size, 12);
  assert.throws(() => lay('Thing* p;', 'cpp'), /unsupported|unparsed/);
  assert.throws(() => lay('uint flags : 2;', 'structured'), /unsupported/);
  assert.throws(() => lay('float a[COUNT];', 'cpp'), /unsupported/);
  assert.throws(() => lay('Bogus value;', 'cpp'), /unsupported/);
  assert.equal(lexical('"// not a comment"; /*\ncomment*/\n').split('\n').length, 3);
  return { packingAndParserWitnesses: 15 };
}

function calls(db, file, name) {
  const s = db.get(file), out = [];
  for (const m of s.mask.matchAll(new RegExp(`\\b${esc(name)}\\s*\\(`, 'g'))) {
    const begin = m.index + m[0].length - 1, end = closeAt(s.mask, begin, '(', ')');
    out.push({ args: splitTop(s.code.slice(begin + 1, end)), index: m.index, ref: where(file, s.text, m.index) });
  }
  return out;
}

function functionBody(db, file, name) {
  const s = db.get(file);
  const m = new RegExp(`\\b${esc(name)}\\s*\\([^;{}]*\\)\\s*\\{`).exec(s.mask);
  insist(m, `${file}: missing function ${name}`);
  const begin = m.index + m[0].length - 1, end = closeAt(s.mask, begin);
  return { code: s.code.slice(begin + 1, end), ref: where(file, s.text, m.index), start: begin + 1 };
}

function rootSignature(db) {
  const file = 'native/src/gpu/dx12_context.cpp';
  const { code, ref } = functionBody(db, file, 'Dx12Context::createGlobalRootSignature');
  const roots = [], samplers = [];
  const count = /D3D12_ROOT_PARAMETER1\s+params\[(\d+)\]\s*\{\s*\}/.exec(code);
  insist(count, `${ref}: unsupported root-parameter initialization`);
  for (let i = 0; i < +count[1]; ++i) {
    const assignments = [...code.matchAll(new RegExp(`params\\[${i}\\]\\.([\\w.]+)\\s*=\\s*([^;]+);`, 'g'))];
    const a = Object.fromEntries(assignments.map(m => [m[1], m[2].trim()]));
    insist(new Set(assignments.map(m => m[1])).size === assignments.length, `${ref}: ambiguous root assignments`);
    const isConstants = a.ParameterType === 'D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS';
    const kind = isConstants || a.ParameterType === 'D3D12_ROOT_PARAMETER_TYPE_CBV' ? 'b'
      : a.ParameterType === 'D3D12_ROOT_PARAMETER_TYPE_SRV' ? 't'
      : a.ParameterType === 'D3D12_ROOT_PARAMETER_TYPE_UAV' ? 'u' : null;
    insist(kind, `${ref}: unsupported root type ${a.ParameterType}; descriptor tables require an explicit range parser`);
    const p = isConstants ? 'Constants' : 'Descriptor';
    const number = a[`${p}.ShaderRegister`], space = a[`${p}.RegisterSpace`];
    insist(/^\d+$/.test(number) && /^\d+$/.test(space), `${ref}: unresolved root register/space`);
    insist(a.ShaderVisibility === 'D3D12_SHADER_VISIBILITY_ALL', `${ref}: stage-specific visibility needs entry-level validation`);
    const dwords = isConstants ? a['Constants.Num32BitValues'] : null;
    insist(!isConstants || /^\d+$/.test(dwords), `${ref}: unresolved root constant capacity`);
    roots.push({ parameter: i, kind, number: +number, space: +space, dwords: dwords === null ? null : +dwords });
  }
  const samplerCount = /D3D12_STATIC_SAMPLER_DESC\s+samplers\[(\d+)\]\s*\{\s*\}/.exec(code);
  insist(samplerCount && /s\.ShaderRegister\s*=\s*reg\s*;/.test(code), `${ref}: unsupported static sampler setup`);
  const spaceMatch = /s\.RegisterSpace\s*=\s*(\d+)\s*;/.exec(code);
  insist(spaceMatch && /s\.ShaderVisibility\s*=\s*D3D12_SHADER_VISIBILITY_ALL/.test(code), `${ref}: unsupported sampler space/visibility`);
  for (const m of code.matchAll(/fillSampler\s*\(\s*samplers\[(\d+)\]\s*,\s*(\d+)\s*,\s*(\w+)\s*,\s*(\w+)\s*\)/g)) {
    samplers.push({ index: +m[1], kind: 's', number: +m[2], space: +spaceMatch[1], filter: m[3], address: m[4] });
  }
  insist(samplers.length === +samplerCount[1] && samplers.every((s, i) => s.index === i), `${ref}: not every sampler initialized exactly once`);
  insist(/NumParameters\s*=\s*_countof\(params\)/.test(code) && /NumStaticSamplers\s*=\s*_countof\(samplers\)/.test(code), `${ref}: root/sampler count not linked to arrays`);
  insist(/pParameters\s*=\s*params\s*;/.test(code) && /pStaticSamplers\s*=\s*samplers\s*;/.test(code), `${ref}: root arrays not published`);
  const flags = /desc\.Desc_1_1\.Flags\s*=\s*([^;]+);/.exec(code)?.[1];
  insist(flags, `${ref}: missing root flags`);
  const keys = [...roots, ...samplers].map(r => `${r.kind}${r.number}:space${r.space}`);
  insist(new Set(keys).size === keys.length, `${ref}: overlapping root registers`);
  return { ref, roots, samplers, directlyIndexed: flags.includes('D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED') };
}

function includes(db, file) {
  const s = db.get(file);
  // The directive itself must be code, not a quoted/raw string containing source.
  return [...s.code.matchAll(/^\s*#\s*include\s*([<"])([^>"\n]+)[>"]/gm)].filter(m => {
    const hash = m.index + m[0].indexOf('#'); return s.mask[hash] === '#';
  }).map(m => ({ name: m[2].replace(/\\/g, '/'), local: m[1] === '"', ref: where(file, s.text, m.index + m[0].indexOf('#')) }));
}

function shaderClosure(db, file, found = new Set()) {
  if (found.has(file)) return found;
  found.add(file);
  for (const inc of includes(db, file)) {
    insist(inc.local, `${inc.ref}: unsupported system shader include`);
    const relative = path.posix.normalize(path.posix.join(path.posix.dirname(file), inc.name));
    const target = db.texts.has(relative) ? relative : path.posix.normalize(`native/shaders/${inc.name}`);
    insist(target.startsWith('native/shaders/'), `${inc.ref}: shader include escapes shader directory`);
    shaderClosure(db, target, found);
  }
  return found;
}

function shaderBindings(db, file) {
  const bindings = [];
  for (const inc of shaderClosure(db, file)) {
    const s = db.get(inc);
    const allRegisters = [...s.code.matchAll(/\bregister\s*\(/g)];
    const re = /\b(ConstantBuffer\s*<\s*\w+\s*>|SamplerState|SamplerComparisonState|(?:RW)?(?:StructuredBuffer|Buffer|Texture\w*)\s*<[^;>]+>)\s+(\w+)\s*(\[\s*\d+\s*\])?\s*:\s*register\s*\(\s*([tubs])(\d+)\s*(?:,\s*space(\d+)\s*)?\)\s*;/g;
    const matches = [...s.code.matchAll(re)];
    insist(matches.length === allRegisters.length, `${inc}: unsupported register declaration; no bindings may be silently skipped`);
    for (const m of matches) bindings.push({ declaration: m[1].replace(/\s/g, ''), name: m[2], count: m[3] ? +m[3].replace(/\D/g, '') : 1,
      kind: m[4], number: +m[5], space: +(m[6] ?? 0), file: inc, ref: where(inc, s.text, m.index) });
    // Explicit bindings only. Newly introduced global unbound resources must not
    // silently acquire compiler-assigned registers absent from the root signature.
    const globals = s.mask.split(''); let depth = 0;
    for (let i = 0; i < globals.length; ++i) {
      const ch = globals[i]; if (ch === '{') ++depth;
      if (depth && ch !== '\n' && ch !== '{' && ch !== '}') globals[i] = ' ';
      if (ch === '}') --depth;
    }
    const top = globals.join('');
    for (const m of top.matchAll(/\b(?:ConstantBuffer|SamplerState|SamplerComparisonState|StructuredBuffer|RWStructuredBuffer|Texture\w*|RWTexture\w*)\b[^;{}]*;/g)) {
      insist(/\bregister\s*\(/.test(m[0]), `${where(inc, s.text, m.index)}: unbound global resource`);
    }
  }
  return bindings;
}

function scopeAt(mask, position) {
  const stack = [];
  for (let i = 0; i < position; ++i) {
    if (mask[i] === '{') stack.push(i);
    if (mask[i] === '}') stack.pop();
  }
  return stack;
}

function verify(db) {
  const records = [], layouts = new Map();
  const check = (id, fn) => {
    try { records.push({ id, status: 'PASS', ...fn() }); }
    catch (e) { records.push({ id, status: 'FAIL', message: e.message }); }
  };
  const engine = layoutEngine(db);
  check('parser.self-tests', selfTests);
  check('cpp.scalar-and-helper-abi', () => {
    for (const [type, names] of [['Vec2f', ['x', 'y']], ['Vec3f', ['x', 'y', 'z']], ['Vec4f', ['x', 'y', 'z', 'w']], ['BoundingSphere4f', ['x', 'y', 'z', 'r']], ['Float3x4', ['r0', 'r1', 'r2']], ['Mat4f', ['m']]]) {
      const def = parseStruct(db, 'native/src/core/math.hpp', type);
      assert.deepEqual(def.fields.map(f => f.name), names, `${type}: semantic component order changed`);
      const l = engine.typeLayout(type, 'cpp');
      insist(l.cells.every(c => c.kind === 'float' && c.size === 4), `${type}: expected Float32 lanes`);
      if (type === 'Mat4f') assert.deepEqual(def.fields[0].dims, [16], 'Mat4f: column-major 4x4 storage');
      if (type === 'Float3x4') insist(def.fields.every(f => f.type === 'Vec4f'), 'Float3x4: rows must be float4');
    }
    const files = [...new Set(pairs.map(p => `native/src/${p[2]}`)), 'native/src/core/math.hpp'];
    for (const file of files) insist(!/^\s*#\s*pragma\s+pack\b/m.test(db.get(file).code), `${file}: #pragma pack needs explicit ABI modeling`);
    return { helpers: 6, scalarAliases: ['u32', 'f32'], matrixStorage: 'column-major' };
  });
  for (const [shader, sn, cpuFile, cn, kind = 'structured'] of pairs) {
    check(`layout.${sn}.${cn}`, () => {
      const cpp = engine.structLayout(parseStruct(db, `native/src/${cpuFile}`, cn), 'cpp');
      const slang = engine.structLayout(parseStruct(db, `native/shaders/${shader}.slang`, sn), kind === 'structured' ? 'structured' : 'cbuffer');
      compareLayouts(cpp, slang, kind === 'push');
      layouts.set(`${cpp.file}:${cn}`, { cpp, slang, kind });
      const staticAssert = new RegExp(`static_assert\\s*\\(\\s*sizeof\\s*\\(\\s*${esc(cn)}\\s*\\)\\s*==\\s*(\\d+)\\s*\\)`, 'g');
      for (const m of db.get(cpp.file).code.matchAll(staticAssert)) assert.equal(cpp.size, +m[1], `${cpp.ref}: static_assert disagrees with derived size`);
      return { packing: kind, cpp: cpp.ref, slang: slang.ref, cppBytes: cpp.size, cppAlign: cpp.align,
        shaderLiveBytes: slang.live, shaderBytes: slang.size,
        fields: slang.fields.map(f => `${f.name}@${f.offset}+${f.size}`).join(' ') };
    });
  }
  for (const [name, buffer, expectedNames] of [['DrawMeshlet', 'drawMeshletsBuf_', ['instanceIdx', 'localMeshlet']], ['LargeMeshItem', 'largeItemsBuf_', ['instanceIdx', 'mlStart', 'mlCount', 'pad']]]) {
    check(`layout.${name}.gpu-only-stride`, () => {
      const shader = engine.structLayout(parseStruct(db, 'native/shaders/common.slang', name), 'structured');
      assert.deepEqual(shader.fields.map(f => f.name), expectedNames, `${name}: GPU record field order`);
      insist(shader.fields.every(f => f.type === 'uint' && !f.dims.length), `${name}: GPU record fields must be uint scalars`);
      const file = 'native/src/render/visbuf_renderer.cpp', refs = [];
      for (const method of ['createBufferSrv', 'createBufferUav']) {
        const found = calls(db, file, method).filter(c => c.args[0] === buffer);
        insist(found.length === 1, `${file}: missing or ambiguous ${method} for ${buffer}`);
        assert.equal(+found[0].args[2], shader.size, `${found[0].ref}: stride differs from ${name}`);
        assert.equal(found[0].args[3], 'false', `${name}: must remain structured, not raw`); refs.push(found[0].ref);
      }
      const alloc = new RegExp(`${esc(buffer)}\\s*=\\s*ctx_->createBuffer\\(\\s*static_cast<u64>\\([^)]*\\)\\s*\\*\\s*(\\d+)ull`).exec(db.get(file).code);
      insist(alloc && +alloc[1] === shader.size, `${file}: ${buffer} allocation stride differs from shader`);
      return { cpuRepresentation: 'GPU-only record; C++ allocates/addresses stride, no C++ field struct exists', shader: shader.ref, stride: shader.size, descriptors: refs, fields: shader.fields.map(f => `${f.name}@${f.offset}+${f.size}`).join(' ') };
    });
  }
  check('descriptors.structured-strides', () => {
    const getLayout = name => {
      const l = [...layouts.values()].find(l => l.cpp.name === name && l.kind === 'structured');
      insist(l, `${name}: no verified StructuredBuffer layout`); return l;
    };
    const strideValue = expression => {
      const expressionNoSpace = expression.replace(/\s/g, '');
      if (/^\d+u?$/.test(expressionNoSpace)) return parseInt(expressionNoSpace, 10);
      const m = /^sizeof\((?:cad::)?(\w+)\)$/.exec(expressionNoSpace);
      insist(m, `unresolved descriptor stride ${expression}`); return getLayout(m[1]).cpp.size;
    };
    const verified = [];
    for (const [file, buffer, type, method, count] of [
      ['render/visbuf_renderer.cpp', 'instancesBuf_', 'GpuInstanceData', 'createBufferSrv', 1],
      ['render/visbuf_renderer.cpp', 'lightsBuf_', 'GpuSceneLight', 'createBufferSrv', 1],
      ['render/visbuf_renderer.cpp', 'pickResultBuf_', 'PickResultCpu', 'createBufferUav', 1],
      ['render/material_system.cpp', 'materialsBuf_', 'GpuMaterial', 'createBufferSrv', 2],
      ['ui/ui_renderer.cpp', 'quadBuffers_[i]', 'GpuUiQuad', 'createBufferSrv', 1],
    ]) {
      const found = calls(db, `native/src/${file}`, method).filter(c => c.args[0] === buffer);
      assert.equal(found.length, count, `${file}:${buffer}: descriptor creation coverage changed`);
      for (const c of found) {
        assert.equal(strideValue(c.args[2]), getLayout(type).slang.size, `${c.ref}: wrong structured stride for ${type}`);
        assert.equal(c.args[3], 'false', `${c.ref}: structured buffer incorrectly declared raw`);
        verified.push(`${type}@${c.ref}`);
      }
    }
    for (const [file, bindings] of [
      ['render/visbuf_renderer.cpp', [['meshesBuf_', 'allDescs', 'GpuMeshDesc'], ['verticesBuf_', 'allVerts', 'GpuVertex'], ['meshletsBuf_', 'allMeshlets', 'GpuMeshlet']]],
      ['render/dxr_accel.cpp', [['rtMeshDescsBuf_', 'rtDescs', 'DxrMeshDesc']]],
    ]) {
      const full = `native/src/${file}`, code = db.get(full).code;
      const anchor = /auto\s+makeAndUpload\s*=\s*\[&\]\s*<typename T>\s*\(gpu::GpuBuffer& buf, const std::vector<T>& vec, const wchar_t\* name\)\s*\{/.exec(code);
      insist(anchor, `${full}: unmodeled generic descriptor helper`);
      const begin = anchor.index + anchor[0].length - 1, end = closeAt(db.get(full).mask, begin);
      const body = code.slice(begin + 1, end).replace(/\s/g, '');
      insist(body.includes('createBufferSrv(buf,count,sizeof(T),false)'), `${full}: helper does not use source type stride`);
      insist(body.includes('createBuffer(static_cast<u64>(count)*sizeof(T),') && body.includes('vec.size()*sizeof(T)'), `${full}: generic allocation/upload byte count differs from source type`);
      for (const [buffer, vector, type] of bindings) {
        insist(new RegExp(`std::vector<${type}>\\s+${vector}\\b`).test(code), `${full}: vector ${vector} is no longer ${type}`);
        const found = calls(db, full, 'makeAndUpload').filter(c => c.args[0] === buffer);
        insist(found.length === 1 && found[0].args[1] === vector, `${full}: missing/changed ${buffer} upload`);
        getLayout(type); verified.push(`${type}@${found[0].ref}`);
      }
    }
    const quadFile = 'native/src/render/gpu_quad_patch.cpp';
    const helper = functionBody(db, quadFile, 'Dx12QuadPatchSolver::ensureDefaultBuf').code.replace(/\s/g, '');
    insist(helper.includes('createBufferSrv(buf,cap,stride,false)') && helper.includes('createBufferUav(buf,cap,stride,false)'), 'QuadPatch stride not forwarded to descriptors');
    insist(helper.includes('createBuffer(static_cast<u64>(cap)*stride,'), 'QuadPatch allocation byte stride differs');
    for (const [buffer, type] of [['bvhNodesBuf_', 'GpuBvhNode'], ['bvhTrisBuf_', 'GpuBvhTri'], ['vertTopoBuf_', 'GpuQuadVertTopo'], ['vertHardBuf_', 'GpuQuadVertHard'], ['segsBuf_', 'GpuQuadSeg']]) {
      const found = calls(db, quadFile, 'ensureDefaultBuf').filter(c => c.args[0] === buffer);
      insist(found.length === 1 && found[0].args[5] === 'true', `${quadFile}: missing ${type} SRV`);
      assert.equal(strideValue(found[0].args[3]), getLayout(type).slang.size, `${found[0].ref}: ${type} descriptor stride`);
      verified.push(`${type}@${found[0].ref}`);
    }
    for (const [method, v] of [['createBufferSrv', 'srv'], ['createBufferUav', 'uav']]) {
      const body = functionBody(db, 'native/src/gpu/dx12_context.cpp', `Dx12Context::${method}`).code.replace(/\s/g, '');
      insist(body.includes(`${v}.Buffer.StructureByteStride=byteStride;`) && body.includes(`${v}.Format=DXGI_FORMAT_UNKNOWN;`), `${method}: structured descriptor must forward byteStride with UNKNOWN format`);
    }
    return { sites: verified.length, typedRecords: [...new Set(verified.map(v => v.split('@')[0]))].sort(), verified };
  });
  let signature;
  check('root-signature.global', () => {
    signature = rootSignature(db);
    insist(signature.directlyIndexed, `${signature.ref}: ResourceDescriptorHeap requires directly-indexed root flag`);
    insist(signature.roots.some(r => r.parameter === 0 && r.kind === 'b' && r.number === 0 && r.space === 0 && r.dwords === 16), 'global b0 contract must reserve 16 DWORDs');
    insist(signature.roots.some(r => r.parameter === 1 && r.kind === 'b' && r.number === 1 && r.space === 0 && r.dwords === null), 'global b1 contract must be a root CBV');
    return signature;
  });
  const topShaders = db.files('native/shaders/').filter(f => /^native\/shaders\/[^/]+\.slang$/.test(f));
  for (const file of topShaders) check(`bindings.${path.basename(file)}`, () => {
    insist(signature, 'root signature could not be parsed');
    const bindings = shaderBindings(db, file), keys = [];
    for (const b of bindings) {
      for (let i = 0; i < b.count; ++i) {
        const key = `${b.kind}${b.number + i}:space${b.space}`;
        insist(!keys.includes(key), `${b.ref}: duplicate shader binding ${key}`); keys.push(key);
        const root = [...signature.roots, ...signature.samplers].find(r => r.kind === b.kind && r.number === b.number + i && r.space === b.space);
        insist(root, `${b.ref}: ${key} has no matching root parameter/static sampler`);
        if (b.declaration.startsWith('ConstantBuffer')) {
          insist(b.kind === 'b', `${b.ref}: ConstantBuffer bound to wrong register class`);
          const type = /<(\w+)>/.exec(b.declaration)[1];
          const l = engine.structLayout(parseStruct(db, b.file, type), 'cbuffer');
          if (root.dwords !== null) {
            insist([...layouts.values()].some(p => p.kind === 'push' && p.slang.file === b.file && p.slang.name === type), `${b.ref}: live push type ${type} has no verified CPU counterpart`);
            insist(l.live <= root.dwords * 4, `${b.ref}: ${type} needs ${l.live / 4} DWORDs, root has ${root.dwords}`);
          }
          else insist(type === 'FrameConstants', `${b.ref}: unmodeled CBV payload ${type}`);
        } else insist(b.declaration.startsWith('Sampler') ? b.kind === 's' : true, `${b.ref}: sampler register class mismatch`);
      }
    }
    for (const included of shaderClosure(db, file)) if (db.get(included).mask.includes('ResourceDescriptorHeap')) insist(signature.directlyIndexed, `${included}: unbound resource heap`);
    return { bindings: keys, descriptorTables: 0, resources: 'SM6.6 directly indexed heap' };
  });
  for (const file of [...new Set(pairs.filter(p => p[4] === 'push').map(p => `native/src/${p[2]}`))]) {
    check(`uploads.${path.basename(file)}`, () => {
      insist(signature, 'root signature unavailable');
      const s = db.get(file), payloads = [...layouts.values()].filter(l => l.cpp.file === file && l.kind === 'push');
      const names = payloads.map(l => l.cpp.name);
      insist(names.length, `${file}: no parsed push payloads`);
      const declarations = [...s.mask.matchAll(new RegExp(`\\b(${names.map(esc).join('|')})\\s+(\\w+)\\s*(?=[{;=])`, 'g'))];
      const found = [...calls(db, file, 'SetComputeRoot32BitConstants'), ...calls(db, file, 'SetGraphicsRoot32BitConstants')].sort((a, b) => a.index - b.index);
      insist(found.length, `${file}: no root-constant uploads found`);
      const covered = new Set();
      for (const call of found) {
        assert.equal(call.args.length, 4, `${call.ref}: root upload arity`);
        const [parameter, count, pointer, offset] = call.args;
        insist(/^&\w+$/.test(pointer), `${call.ref}: unsupported payload pointer ${pointer}`);
        const variable = pointer.slice(1), callScope = scopeAt(s.mask, call.index);
        const decl = declarations.filter(d => d[2] === variable && d.index < call.index).filter(d => {
          const scope = scopeAt(s.mask, d.index); return scope.every((v, i) => v === callScope[i]);
        }).at(-1);
        insist(decl, `${call.ref}: cannot resolve local payload ${variable}`);
        const l = payloads.find(l => l.cpp.name === decl[1]); covered.add(l.cpp.name);
        const root = signature.roots.find(r => r.parameter === +parameter && r.dwords !== null);
        insist(root && +offset === 0, `${call.ref}: wrong root parameter or upload destination offset`);
        const expr = count.replace(/\s/g, '');
        const words = /^\d+u?$/.test(expr) ? parseInt(expr, 10)
          : expr === `sizeof(${variable})/4` || expr === `sizeof(${l.cpp.name})/4` ? l.cpp.size / 4 : NaN;
        insist(Number.isInteger(words), `${call.ref}: unsupported DWORD count ${count}`);
        assert.equal(words * 4, l.cpp.size, `${call.ref}: truncated/overreading CPU push upload`);
        insist(words <= root.dwords && words * 4 >= l.slang.live, `${call.ref}: push upload/root capacity mismatch`);
      }
      assert.deepEqual([...covered].sort(), names.sort(), `${file}: every declared push variant must be uploaded`);
      insist(/globalRootSignature\s*\(\s*\)/.test(s.mask), `${file}: not using checked global root signature`);
      return { calls: found.length, payloads: [...covered].sort(), rootParameter: 0, destinationDword: 0 };
    });
  }
  check('uploads.frame-cbv', () => {
    insist(signature, 'root signature unavailable');
    const root = signature.roots.find(r => r.kind === 'b' && r.number === 1 && r.space === 0 && r.dwords === null);
    insist(root, 'FrameConstants CBV missing from root');
    let cbvs = 0;
    for (const file of db.files('native/src/').filter(f => /^native\/src\/(render|ui)\/.*\.cpp$/.test(f))) {
      for (const call of [...calls(db, file, 'SetComputeRootConstantBufferView'), ...calls(db, file, 'SetGraphicsRootConstantBufferView')]) {
        assert.equal(+call.args[0], root.parameter, `${call.ref}: FrameConstants bound to wrong root index`);
        insist(/^(?:cbAlloc\.gpu|cbMoving\.gpu|visBuf\.lastFrameConstantsGpu\(\)|lastFrameConstantsGpu_)$/.test(call.args[1]), `${call.ref}: unmodeled frame CBV source`);
        ++cbvs;
      }
    }
    const allocations = calls(db, 'native/src/render/visbuf_renderer.cpp', 'allocFrameUpload').filter(c => c.args[1] === 'sizeof(GpuFrameConstants)');
    insist(cbvs > 0 && allocations.length > 0, 'FrameConstants uploads/allocations not found');
    for (const a of allocations) assert.equal(+a.args[2], 256, `${a.ref}: DX12 CBV upload alignment`);
    return { cbvBindings: cbvs, frameAllocations: allocations.length, rootParameter: root.parameter, uploadAlignment: 256 };
  });
  verifyPortable(db, check);
  verifyAgility(db, check);
  verifyInventory(db, check);
  return records;
}

function verifyPortable(db, check) {
  check('portable-core.header-hygiene', () => {
    const files = db.files('native/src/').filter(f => /^native\/src\/(core|scene|geometry|io|editor)\//.test(f));
    insist(files.length > 0, 'portable module inventory is empty');
    let includeCount = 0;
    const violations = [];
    for (const file of files) {
      const source = db.get(file), incs = includes(db, file);
      const rawDirectives = [...source.mask.matchAll(/^\s*#\s*include\b/gm)];
      if (incs.length !== rawDirectives.length) violations.push(`${file}: unparsed/macro include (cannot certify hygiene)`);
      for (const inc of incs) {
        ++includeCount;
        const n = inc.name.toLowerCase();
        const banned = /(^|\/)(?:windows\.h|d3d12[^/]*\.h|dxgi[^/]*\.h|wrl(?:\.h|\/.*\.h))$/.test(n);
        const candidates = [path.posix.normalize(path.posix.join(path.posix.dirname(file), inc.name)), path.posix.normalize(`native/src/${inc.name}`), path.posix.normalize(inc.name)];
        const crossing = candidates.some(p => /^native\/src\/(gpu|render|ui)\//i.test(p));
        if (banned || crossing) violations.push(`${inc.ref}: ${inc.name}`);
      }
    }
    insist(!violations.length, `portable boundary violations:\n${violations.join('\n')}`);
    return { modules: ['core', 'scene', 'geometry', 'io', 'editor'], files: files.length, includes: includeCount, forbiddenIncludes: 0, conditionalIncludes: 'checked even in inactive #if branches' };
  });
}

function verifyAgility(db, check) {
  check('agility.exports-and-entrypoints', () => {
    const file = 'native/src/gpu/dx12_context.hpp', s = db.get(file);
    const logical = s.code.replace(/\\\r?\n/g, match => ' '.repeat(match.length));
    const m = /^\s*#\s*define\s+FRAME_EXPORT_DX12_AGILITY_SDK\(\)[^\n]*/m.exec(logical);
    insist(m, `${file}: missing export macro`);
    insist(/extern\s+"C"\s*\{/.test(m[0]), `${file}: Agility exports need C linkage`);
    insist(/__declspec\(dllexport\)\s+extern\s+const\s+UINT\s+D3D12SDKVersion\s*=\s*621\s*;/.test(m[0]), `${file}: SDK export must be UINT 621 with dllexport`);
    const pathExport = /__declspec\(dllexport\)\s+extern\s+const\s+char\s*\*\s*D3D12SDKPath\s*=\s*("(?:\\.|[^"\\])*")\s*;/.exec(m[0]);
    insist(pathExport && JSON.parse(pathExport[1]) === '.\\D3D12\\', `${file}: incorrect exported SDK path`);
    const refs = [];
    for (const main of ['native/src/app_frame/main.cpp', 'native/src/tests/main_tests.cpp']) {
      const entry = db.get(main);
      const invocations = [...entry.mask.matchAll(/\bFRAME_EXPORT_DX12_AGILITY_SDK\s*\(\s*\)/g)];
      insist(invocations.length === 1, `${main}: expected exactly one export macro invocation`);
      insist(scopeAt(entry.mask, invocations[0].index).length === 0, `${main}: export macro must be at global scope`);
      insist(!/^\s*#\s*(?:define|undef)\s+FRAME_EXPORT_DX12_AGILITY_SDK\b/m.test(entry.mask), `${main}: export macro overridden`);
      refs.push(where(main, entry.text, invocations[0].index));
    }
    return { version: 621, sdkPath: '.\\D3D12\\', macro: where(file, s.text, m.index + m[0].indexOf('#')), invocations: refs };
  });
}

function cmakeCalls(db, name) {
  const file = 'native/CMakeLists.txt', text = db.get(file).text;
  const code = text.replace(/#[^\n]*/g, match => ' '.repeat(match.length));
  const out = [];
  for (const m of code.matchAll(new RegExp(`\\b${name}\\s*\\(([^)]*)\\)`, 'g'))) {
    const tokens = [...m[1].matchAll(/"([^"\n]*)"|([^\s]+)/g)].map(t => t[1] ?? t[2]);
    const get = key => { const i = tokens.indexOf(key); return i >= 0 ? tokens[i + 1] : undefined; };
    const source = get('SOURCE')?.replace('${CMAKE_CURRENT_SOURCE_DIR}/', 'native/');
    const entry = get('ENTRY'), output = get('OUTPUT_NAME'), profile = get('PROFILE'), stage = get('STAGE');
    insist(source && entry && output && (profile || stage), `${where(file, text, m.index)}: unparsed shader build call`);
    insist(!/[${}]/.test(source), `unresolved shader source ${source}`);
    out.push({ source, entry, output, profile, stage, ref: where(file, text, m.index) });
  }
  return out;
}

function shaderEntries(db, file) {
  const code = db.get(file).code, out = [];
  for (const m of code.matchAll(/\[shader\s*\(\s*"(\w+)"\s*\)\s*\]/g)) {
    let pos = m.index + m[0].length;
    while (/\s/.test(code[pos] ?? '') && pos < code.length) ++pos;
    while (code[pos] === '[') {
      pos = closeAt(db.get(file).mask, pos, '[', ']') + 1;
      while (/\s/.test(code[pos] ?? '') && pos < code.length) ++pos;
    }
    const fn = /^(?:[\w:<>]+\s+)+(\w+)\s*\(/.exec(code.slice(pos));
    insist(fn, `${file}:${lineAt(code, pos)}: cannot parse shader entry after attribute`);
    out.push({ entry: fn[1], stage: m[1], ref: where(file, code, pos) });
  }
  return out;
}

function runtimeLoads(db, file) {
  const s = db.get(file), found = [];
  for (const method of ['loadShaderBinary', 'makeComputePso', 'makePso']) {
    for (const call of calls(db, file, method)) {
      const arg = call.args[0] ?? '';
      const literal = /"([\w-]+\.dxil)"/.exec(arg);
      if (literal) found.push({ output: literal[1].slice(0, -5), file, ref: call.ref });
      else if (method === 'loadShaderBinary') {
        insist(/^shaderDir\s*\/\s*dxilName$/.test(arg), `${call.ref}: unsupported dynamic shader load ${arg}`);
        const prefix = s.code.slice(Math.max(0, call.index - 280), call.index);
        insist(/auto\s+make(?:Compute)?Pso\s*=\s*\[/.test(prefix), `${call.ref}: unaccounted dynamic loader`);
      }
    }
  }
  const literals = [...s.code.matchAll(/"([\w-]+)\.dxil"/g)];
  for (const literal of literals) insist(found.some(x => x.output === literal[1]), `${where(file, s.text, literal.index)}: DXIL name is not an accounted load`);
  return found;
}

function verifyInventory(db, check) {
  check('shaders.matrix-compile-convention', () => {
    const file = 'native/cmake/CompileSlang.cmake', code = db.get(file).text.replace(/#[^\n]*/g, '');
    const dxil = /function\(frame_add_slang_shader\)([\s\S]*?)endfunction\(\)/.exec(code)?.[1];
    insist(dxil && /-target\s+dxil/.test(dxil) && /-matrix-layout-column-major/.test(dxil), `${file}: DXIL matrix-layout flag missing`);
    insist(!/-matrix-layout-row-major|-no-legacy-cbuf-layout|-force-(?:gl|scalar|c)-layout/.test(dxil), `${file}: unsupported packing override`);
    insist(/-I\s+"\$\{CMAKE_CURRENT_SOURCE_DIR\}\/shaders"/.test(dxil), `${file}: shader include search path differs from parser`);
    insist(/-profile\s+"\$\{ARG_PROFILE\}"/.test(dxil) && /-entry\s+"\$\{ARG_ENTRY\}"/.test(dxil), `${file}: compilation does not use requested entry/profile`);
    return { source: `${file}:${lineAt(db.get(file).text, db.get(file).text.indexOf('-matrix-layout-column-major'))}`, layout: 'column-major', target: 'DXIL' };
  });
  check('shaders.compile-load-inventory', () => {
    const compiled = cmakeCalls(db, 'frame_add_slang_shader'), wgsl = cmakeCalls(db, 'frame_add_slang_wgsl_shader');
    insist(compiled.length && wgsl.length, 'shader build inventory must not be empty');
    assert.equal(new Set(compiled.map(x => x.output)).size, compiled.length, 'duplicate DXIL output names');
    assert.equal(new Set(wgsl.map(x => x.output)).size, wgsl.length, 'duplicate WGSL output names');
    const stage = { cs: 'compute', vs: 'vertex', ps: 'pixel', ms: 'mesh' };
    for (const c of [...compiled, ...wgsl]) {
      const entries = shaderEntries(db, c.source);
      const e = entries.find(e => e.entry === c.entry);
      insist(e, `${c.ref}: missing [shader] entry ${c.source}:${c.entry}`);
      if (c.profile) insist(/^(cs|vs|ps|ms)_6_6$/.test(c.profile) && stage[c.profile.slice(0, 2)] === e.stage, `${c.ref}: entry/profile mismatch`);
      else assert.equal(c.stage, e.stage, `${c.ref}: WGSL stage mismatch`);
    }
    const runtime = compiled.filter(c => !c.source.includes('/shared/'));
    const consumers = db.files('native/src/').filter(f => /^native\/src\/(render|ui)\/.*\.cpp$/.test(f));
    const loads = consumers.flatMap(f => runtimeLoads(db, f));
    assert.deepEqual([...new Set(loads.map(l => l.output))].sort(), runtime.map(c => c.output).sort(), 'compiled runtime DXIL <-> renderer/UI loads differ');
    for (const file of new Set(loads.map(l => l.file))) {
      const code = db.get(file).code;
      insist(/globalRootSignature\s*\(\s*\)/.test(code), `${file}: loader does not acquire verified global root signature`);
      const assignments = [...code.matchAll(/(?:\.pRootSignature|\.RootSig)\s*=\s*([^;]+);/g)];
      insist(assignments.length > 0, `${file}: no root-signature PSO assignment found`);
      for (const a of assignments) insist(/^(?:rootSig|ctx\.globalRootSignature\(\))$/.test(a[1].trim()), `${file}: unchecked PSO root ${a[1]}`);
      if (assignments.some(a => a[1].trim() === 'rootSig')) insist(/auto\s*\*\s*rootSig\s*=\s*ctx_->globalRootSignature\(\)/.test(code), `${file}: rootSig does not alias global signature`);
    }
    const top = db.files('native/shaders/').filter(f => /^native\/shaders\/[^/]+\.slang$/.test(f));
    const includeOnly = [];
    for (const file of top) {
      const entries = shaderEntries(db, file), builds = runtime.filter(c => c.source === file);
      assert.deepEqual(builds.map(c => c.entry).sort(), entries.map(e => e.entry).sort(), `${file}: compiled/missing/orphan entry`);
      if (!entries.length) {
        insist(runtime.some(c => shaderClosure(db, c.source).has(file)), `${file}: orphan include-only shader`);
        includeOnly.push(path.basename(file));
      }
    }
    const shared = compiled.filter(c => c.source.includes('/shared/'));
    const tests = db.get('native/src/tests/main_tests.cpp').code;
    for (const c of [...shared, ...wgsl]) {
      const extension = c.profile ? 'dxil' : 'wgsl';
      insist(tests.includes(`"${c.output}.${extension}"`), `${c.ref}: compile-only shared artifact has no native-test inventory`);
      insist(wgsl.some(w => w.source === c.source && w.entry === c.entry) && shared.some(d => d.source === c.source && d.entry === c.entry), `${c.ref}: shared entry must compile for both DXIL and WGSL`);
    }
    const reachable = new Set([...compiled, ...wgsl].flatMap(c => [...shaderClosure(db, c.source)]));
    for (const file of db.files('native/shaders/')) if (file.endsWith('.slang')) insist(reachable.has(file), `${file}: shader not compiled or included by a compiled entry`);
    return { topLevelShaders: top.length, runtimeEntries: runtime.length, runtimeConsumers: [...new Set(loads.map(l => l.file))].sort(),
      includeOnly, sharedDxil: shared.map(c => c.output), sharedWgsl: wgsl.map(c => c.output),
      outputs: runtime.map(c => `${c.output}=${path.basename(c.source)}:${c.entry}`).join(' ') };
  });
}

function mutationTests(original, baseline) {
  const results = [];
  const baselineFailures = new Set(baseline.filter(r => r.status === 'FAIL').map(r => r.id));
  const mutations = [
    ['same-size field reorder', 'native/shaders/common.slang', 'uint   meshIndex;\n    uint   colorRgba8;', 'uint   colorRgba8;\n    uint   meshIndex;', 'layout.GpuInstanceData.GpuInstanceData'],
    ['same-size scalar type', 'native/shaders/common.slang', 'uint   octNormal;', 'float  octNormal;', 'layout.GpuVertex.GpuVertex'],
    ['cbuffer vector to array', 'native/shaders/common.slang', 'uint4    counts;', 'uint     counts[4];', 'layout.FrameConstants.GpuFrameConstants'],
    ['field matrix major override', 'native/shaders/common.slang', 'float4x4 viewProjCameraRel;', 'row_major float4x4 viewProjCameraRel;', 'layout.FrameConstants.GpuFrameConstants'],
    ['C++ struct tail alignment', 'native/src/geometry/canonical_mesh.hpp', 'struct GpuMeshDesc {', 'struct alignas(32) GpuMeshDesc {', 'layout.GpuMeshDesc.GpuMeshDesc'],
    ['GPU-only descriptor stride', 'native/src/render/visbuf_renderer.cpp', 'createBufferSrv(drawMeshletsBuf_, kMaxDrawMeshlets, 8, false)', 'createBufferSrv(drawMeshletsBuf_, kMaxDrawMeshlets, 16, false)', 'layout.DrawMeshlet.gpu-only-stride'],
    ['instance descriptor stride', 'native/src/render/visbuf_renderer.cpp', 'createBufferSrv(instancesBuf_, instanceCapacity_, sizeof(GpuInstanceData), false)', 'createBufferSrv(instancesBuf_, instanceCapacity_, 16, false)', 'descriptors.structured-strides'],
    ['UI descriptor stride', 'native/src/ui/ui_renderer.cpp', 'createBufferSrv(quadBuffers_[i], kMaxQuads, sizeof(GpuUiQuad), false)', 'createBufferSrv(quadBuffers_[i], kMaxQuads, 16, false)', 'descriptors.structured-strides'],
    ['root capacity', 'native/src/gpu/dx12_context.cpp', 'Constants.Num32BitValues = 16;', 'Constants.Num32BitValues = 4;', 'root-signature.global'],
    ['register space', 'native/shaders/pick.slang', 'register(b0)', 'register(b0, space2)', 'bindings.pick.slang'],
    ['uncovered SRV', 'native/shaders/pick.slang', '#include "common.slang"', '#include "common.slang"\nStructuredBuffer<uint> rogue : register(t9, space4);', 'bindings.pick.slang'],
    ['uncovered UAV', 'native/shaders/pick.slang', '#include "common.slang"', '#include "common.slang"\nRWStructuredBuffer<uint> rogue : register(u2);', 'bindings.pick.slang'],
    ['unverified live push type', 'native/shaders/pick.slang', 'ConstantBuffer<PickPush>', 'struct ChangedPush { uint cursorX; uint cursorY; uint pickResultUav; uint pad; };\nConstantBuffer<ChangedPush>', 'bindings.pick.slang'],
    ['sampler register', 'native/shaders/common.slang', 'register(s3)', 'register(s9)', 'bindings.common.slang'],
    ['removed direct-heap flag', 'native/src/gpu/dx12_context.cpp', 'desc.Desc_1_1.Flags             = D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED;', 'desc.Desc_1_1.Flags             = D3D12_ROOT_SIGNATURE_FLAG_NONE;', 'root-signature.global'],
    ['truncated UI root upload', 'native/src/ui/ui_renderer.cpp', 'sizeof(push) / 4, &push', '4, &push', 'uploads.ui_renderer.cpp'],
    ['wrong frame CBV parameter', 'native/src/render/dxr_pathtracer.cpp', 'SetComputeRootConstantBufferView(1,', 'SetComputeRootConstantBufferView(0,', 'uploads.frame-cbv'],
    ['Windows include under #if', 'native/src/core/types.hpp', '#pragma once', '#pragma once\n#if defined(_WIN32)\n#include <windows.h>\n#endif', 'portable-core.header-hygiene'],
    ['relative module boundary', 'native/src/core/types.hpp', '#pragma once', '#pragma once\n#include "../render/dxr_accel.hpp"', 'portable-core.header-hygiene'],
    ['Agility version', 'native/src/gpu/dx12_context.hpp', 'D3D12SDKVersion = 621;', 'D3D12SDKVersion = 620;', 'agility.exports-and-entrypoints'],
    ['missing executable export', 'native/src/app_frame/main.cpp', 'FRAME_EXPORT_DX12_AGILITY_SDK()', '/* removed entry export */', 'agility.exports-and-entrypoints'],
    ['missing shader entry', 'native/CMakeLists.txt', 'ENTRY csPick PROFILE', 'ENTRY csPickMissing PROFILE', 'shaders.compile-load-inventory'],
    ['unbuilt loader name', 'native/src/ui/ui_renderer.cpp', '"ui_vs.dxil"', '"ui_vs_missing.dxil"', 'shaders.compile-load-inventory'],
    ['matrix convention', 'native/cmake/CompileSlang.cmake', '-matrix-layout-column-major', '-matrix-layout-row-major', 'shaders.matrix-compile-convention'],
  ];
  for (const [name, file, before, after, expected] of mutations) {
    try {
      insist(!baselineFailures.has(expected), `${expected} already fails on baseline; mutation witness is inconclusive`);
      const source = original.get(file);
      insist(source.includes(before), `mutation anchor not found in ${file}`);
      const changed = new Map(original); changed.set(file, source.replace(before, after));
      const result = verify(new Sources(changed)).find(r => r.id === expected);
      insist(result?.status === 'FAIL', `mutation escaped check ${expected}`);
      results.push({ id: `mutation.${name}`, status: 'PASS', rejectedBy: expected });
    } catch (e) { results.push({ id: `mutation.${name}`, status: 'FAIL', message: e.message }); }
  }
  return results;
}

try {
  for (const arg of args) insist(arg === '--mutation-test', `unknown argument ${arg}`);
  const files = [...walk('native/src').filter(f => /\.(?:cpp|hpp|h|inl|ipp|tpp)$/.test(f)), ...walk('native/shaders').filter(f => f.endsWith('.slang')),
    'native/CMakeLists.txt', 'native/cmake/CompileSlang.cmake'];
  const texts = new Map(files.sort().map(f => [f, fs.readFileSync(path.join(root, f), 'utf8')]));
  const hash = createHash('sha256');
  for (const [file, text] of texts) hash.update(file).update('\0').update(text).update('\0');
  let revision = 'unavailable';
  try { revision = execFileSync('git', ['rev-parse', 'HEAD'], { cwd: root, encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'] }).trim(); } catch { /* source archives are supported */ }
  console.log(JSON.stringify({ kind: 'suite', name: 'pro-shader-layout-contract', schemaVersion: 1, mode: 'read-only static source analysis', revision,
    sourceFiles: texts.size, sourceSha256: hash.digest('hex'), hardwareExecuted: false }));
  const records = verify(new Sources(texts));
  if (args.has('--mutation-test')) records.push(...mutationTests(texts, records));
  for (const r of records) console.log(JSON.stringify({ kind: 'check', ...r }));
  const failed = records.filter(r => r.status === 'FAIL');
  console.log(JSON.stringify({ kind: 'summary', checks: records.length, passed: records.length - failed.length, failed: failed.length, status: failed.length ? 'FAIL' : 'PASS',
    limitations: ['Source parser, not MSVC/Slang reflection or PSO creation', 'No Windows, DX12, GPU, input, image or timing qualification', 'Unknown ABI/binding syntax is a failure, never an implicit pass'] }));
  process.exitCode = failed.length ? 1 : 0;
} catch (e) {
  console.log(JSON.stringify({ kind: 'fatal', status: 'FAIL', message: e.message }));
  process.exitCode = 1;
}
