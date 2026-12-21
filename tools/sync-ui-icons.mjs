#!/usr/bin/env node
// Single source of truth generator & drift verifier for Frame UI SVG icons and object-family palette.
// Reads tools/ui-icons.json and syncs both index.html and native/src/ui/svg_icons.hpp.
// Usage:
//   node tools/sync-ui-icons.mjs --write   # Regenerate synced blocks in index.html & svg_icons.hpp
//   node tools/sync-ui-icons.mjs --check   # Verify zero drift (also checks plugins/*/icon.svg parity)

import { readFileSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const ROOT = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const CATALOG_PATH = join(ROOT, 'tools', 'ui-icons.json');
const HTML_PATH = join(ROOT, 'index.html');
const HPP_PATH = join(ROOT, 'native', 'src', 'ui', 'svg_icons.hpp');

const PALETTE_BEGIN = '// BEGIN GENERATED UI PALETTE (tools/sync-ui-icons.mjs)';
const PALETTE_END = '// END GENERATED UI PALETTE';
const ICONS_BEGIN = '// BEGIN GENERATED UI ICONS (tools/sync-ui-icons.mjs)';
const ICONS_END = '// END GENERATED UI ICONS';

const PLUGIN_ICON_DIRS = {
  Plugin3dPrinter: '3d-printer',
  PluginAtomic: 'atomic',
  PluginMill: 'mill',
  PluginThermal: 'thermal',
  PluginStructural: 'structural',
  PluginCircuit: 'circuit',
  PluginCfd: 'cfd',
  PluginMagneto: 'magneto',
  PluginCut: 'cut',
  PluginRf: 'rf',
  PluginOptics: 'optics',
};

const PALETTE_CPP_NAMES = [
  ['group', 'kGroup'],
  ['asset', 'kAsset'],
  ['camera', 'kCamera'],
  ['target', 'kTarget'],
  ['light', 'kLight'],
  ['plugin', 'kPlugin'],
  ['curve', 'kCurve'],
  ['operation', 'kOperation'],
  ['patch', 'kPatch'],
  ['primitive', 'kPrimitive'],
  ['mesh', 'kMesh'],
  ['distribution', 'kDistribution'],
];

function hexToRgbaCall(hex) {
  const m = /^#([0-9a-f]{2})([0-9a-f]{2})([0-9a-f]{2})$/i.exec(hex);
  if (!m) throw new Error(`Invalid 6-digit palette hex: ${hex}`);
  return `packRgba8(0x${m[1].toUpperCase()}, 0x${m[2].toUpperCase()}, 0x${m[3].toUpperCase()}, 255)`;
}

function renderHtmlPaletteBlock(catalog, eol) {
  const entries = Object.entries(catalog.palette)
    .map(([k, v]) => `    ${JSON.stringify(k)}: ${JSON.stringify(v)}`)
    .join(',' + eol);
  return [
    PALETTE_BEGIN,
    'const frameObjectPalette = Object.freeze({',
    entries,
    '  });',
    PALETTE_END,
  ].join(eol);
}

function renderHtmlSvgLiteral(icon) {
  let svg = icon.svg;
  if (icon.htmlAriaHidden && !svg.includes('aria-hidden=')) {
    svg = svg.replace('<svg ', '<svg aria-hidden="true" ');
  }
  svg = svg.replaceAll('{currentColor}', 'currentColor');
  const usesPalette = /\{palette\.(\w+)\}/.test(svg);
  if (usesPalette) {
    const templ = svg.replace(/\{palette\.(\w+)\}/g, '${frameObjectPalette.$1}');
    return '`' + templ + '`';
  }
  return JSON.stringify(svg);
}

function renderHtmlIconsBlock(catalog, eol) {
  const htmlIcons = catalog.icons
    .filter(x => typeof x.htmlKey === 'string' && x.htmlKey.length > 0)
    .sort((a, b) => (a.htmlOrder ?? 9999) - (b.htmlOrder ?? 9999));

  const lines = [ICONS_BEGIN, 'const icons = {'];
  htmlIcons.forEach((icon, idx) => {
    const key = /^[A-Za-z_][A-Za-z0-9_]*$/.test(icon.htmlKey) ? JSON.stringify(icon.htmlKey) : JSON.stringify(icon.htmlKey);
    const comma = idx + 1 < htmlIcons.length ? ',' : '';
    lines.push(`  ${key}: ${renderHtmlSvgLiteral(icon)}${comma}`);
  });
  lines.push('};', ICONS_END);
  return lines.join(eol);
}

function renderCppPaletteBlock(catalog, eol) {
  const lines = [PALETTE_BEGIN];
  for (const [key, cppName] of PALETTE_CPP_NAMES) {
    const hex = catalog.palette[key];
    if (!hex) throw new Error(`Missing palette key "${key}" in ui-icons.json`);
    lines.push(`inline constexpr u32 ${cppName.padEnd(13)} = ${hexToRgbaCall(hex)}; // ${hex}`);
  }
  lines.push(PALETTE_END);
  return lines.join(eol);
}

function resolveCppSvg(icon, catalog) {
  let svg = icon.svg.replaceAll('{currentColor}', catalog.currentColor || '#d6d6d6');
  svg = svg.replace(/\{palette\.(\w+)\}/g, (_, k) => {
    const v = catalog.palette[k];
    if (!v) throw new Error(`Unknown palette token {palette.${k}} in ${icon.cppId}`);
    return v;
  });
  return svg;
}

function renderCppIconsBlock(catalog, eol) {
  const lines = [ICONS_BEGIN, 'enum class IconId : u16 {'];
  let lastSec = null;
  catalog.icons.forEach((icon, idx) => {
    if (icon.section && icon.section !== lastSec) {
      if (lastSec !== null) lines.push('');
      lines.push(`    // ${icon.section}`);
      lastSec = icon.section;
    }
    lines.push(`    ${icon.cppId}${idx === 0 ? ' = 0' : ''},`);
  });
  lines.push('', '    Count', '};', '', 'struct SvgIconSpec {', '    IconId      id;', '    u16         widthDip;', '    u16         heightDip;', '    const char* svgXml;', '};', '', '// Generated from tools/ui-icons.json (single source shared with index.html).', 'inline const SvgIconSpec& getSvgIconSpec(IconId id) {', '    static const std::array<SvgIconSpec, static_cast<size_t>(IconId::Count)> kSpecs = {{');
  lastSec = null;
  for (const icon of catalog.icons) {
    if (icon.section && icon.section !== lastSec) {
      if (lastSec !== null) lines.push('');
      lines.push(`        // ${icon.section}`);
      lastSec = icon.section;
    }
    const svg = resolveCppSvg(icon, catalog);
    lines.push(`        {IconId::${icon.cppId}, ${icon.width}, ${icon.height},`);
    lines.push(`         R"SVG(${svg})SVG"},`);
  }
  lines.push('    }};', '    const size_t idx = static_cast<size_t>(id);', '    return kSpecs[idx < kSpecs.size() ? idx : 0];', '}', ICONS_END);
  return lines.join(eol);
}

function replaceBlock(src, beginMarker, endMarker, replacement, fileLabel) {
  const bi = src.indexOf(beginMarker);
  const ei = src.indexOf(endMarker);
  if (bi < 0 || ei < 0 || ei < bi) {
    throw new Error(`Missing sync markers (${beginMarker} .. ${endMarker}) in ${fileLabel}`);
  }
  return src.slice(0, bi) + replacement + src.slice(ei + endMarker.length);
}

function normalizePluginSvg(svg) {
  return svg
    .replace(/\r?\n/g, '')
    .replace(/>\s+</g, '><')
    .replace(/\s+/g, ' ')
    .replace(/ width="32" height="32"/g, '')
    .replace(/ viewBox="0 0 32 32"/g, '')
    .trim();
}

export function syncUiIcons({ write = false } = {}) {
  const catalog = JSON.parse(readFileSync(CATALOG_PATH, 'utf8'));
  const htmlRaw = readFileSync(HTML_PATH, 'utf8');
  const hppRaw = readFileSync(HPP_PATH, 'utf8');
  const htmlEol = htmlRaw.includes('\r\n') ? '\r\n' : '\n';
  const hppEol = hppRaw.includes('\r\n') ? '\r\n' : '\n';

  let nextHtml = replaceBlock(htmlRaw, PALETTE_BEGIN, PALETTE_END, renderHtmlPaletteBlock(catalog, htmlEol), 'index.html');
  nextHtml = replaceBlock(nextHtml, ICONS_BEGIN, ICONS_END, renderHtmlIconsBlock(catalog, htmlEol), 'index.html');

  let nextHpp = replaceBlock(hppRaw, PALETTE_BEGIN, PALETTE_END, renderCppPaletteBlock(catalog, hppEol), 'native/src/ui/svg_icons.hpp');
  nextHpp = replaceBlock(nextHpp, ICONS_BEGIN, ICONS_END, renderCppIconsBlock(catalog, hppEol), 'native/src/ui/svg_icons.hpp');

  const htmlDrifted = nextHtml !== htmlRaw;
  const hppDrifted = nextHpp !== hppRaw;

  const pluginMismatches = [];
  for (const [cppId, dir] of Object.entries(PLUGIN_ICON_DIRS)) {
    const icon = catalog.icons.find(x => x.cppId === cppId);
    const disk = readFileSync(join(ROOT, 'plugins', dir, 'icon.svg'), 'utf8');
    if (!icon || normalizePluginSvg(disk) !== normalizePluginSvg(icon.svg)) {
      pluginMismatches.push(`${cppId} <-> plugins/${dir}/icon.svg`);
    }
  }

  if (write) {
    if (htmlDrifted) writeFileSync(HTML_PATH, nextHtml, 'utf8');
    if (hppDrifted) writeFileSync(HPP_PATH, nextHpp, 'utf8');
  }

  return {
    totalIcons: catalog.icons.length,
    htmlIcons: catalog.icons.filter(x => x.htmlKey).length,
    pluginIconsChecked: Object.keys(PLUGIN_ICON_DIRS).length,
    htmlDrifted,
    hppDrifted,
    pluginMismatches,
    ok: (!htmlDrifted && !hppDrifted && pluginMismatches.length === 0) || (write && pluginMismatches.length === 0),
  };
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const write = process.argv.includes('--write');
  const res = syncUiIcons({ write });
  if (!res.ok) {
    console.error('FAIL ui-icons sync check:', JSON.stringify(res, null, 2));
    process.exit(1);
  }
  console.log(
    `${write ? 'SYNCED' : 'PASS'} ui-icons (${res.totalIcons} C++ icons, ${res.htmlIcons} HTML icons, ${res.pluginIconsChecked} plugin SVGs verified)`
  );
}
