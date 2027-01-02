#!/usr/bin/env node
// Single source of truth syncer & drift verifier for the shared Scene Control runtime.
// Reads native/src/ui/scene_control_runtime.js (also compiled into WebView2 by
// native/cmake/pack_programs.py) and syncs the 4 runtime sections in index.html.
// Usage:
//   node tools/sync-scene-control.mjs --check   # Verify zero drift against index.html
//   node tools/sync-scene-control.mjs --write   # Sync all 4 sections into index.html

import { createHash } from 'node:crypto';
import { readFileSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const ROOT = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const HTML_PATH = join(ROOT, 'index.html');
const RUNTIME_PATH = join(ROOT, 'native', 'src', 'ui', 'scene_control_runtime.js');

const SECTIONS = [
  {
    id: 'copy-json',
    required: ['function frameCopyJson('],
    legacyStart: 'function frameCopyJson(',
    legacyEnd: 'const FrameParameters=',
  },
  {
    id: 'control-command',
    required: ['function runControlCommand('],
    legacyStart: 'function runControlCommand(',
    legacyEnd: 'const FrameSceneControl=',
  },
  {
    id: 'control-surfaces',
    required: ['function createControlSurfaces('],
    legacyStart: 'function createControlSurfaces(',
    legacyEnd: ' const {entries,makeDefaultConfig,',
  },
  {
    id: 'program-runtime',
    required: [
      'function frameProgramKey(',
      'function createSceneProgramRuntime(',
      'function createSceneProgramPlans(',
    ],
    legacyStart: 'function frameProgramKey(',
    legacyEnd: 'function frameProgramSnapshot(',
  },
];

function sha16(text) {
  return createHash('sha256').update(text.replace(/\r\n/g, '\n'), 'utf8').digest('hex').slice(0, 16);
}

function checkHygiene(section, body) {
  if (/<\/script/i.test(body)) {
    throw new Error(`Scene Control section "${section.id}" contains closing script tag`);
  }
  if (body.includes(')PROGRAM"')) {
    throw new Error(`Scene Control section "${section.id}" contains C++ raw string terminator )PROGRAM"`);
  }
  for (const needle of section.required) {
    if (!body.includes(needle)) {
      throw new Error(`Scene Control section "${section.id}" is missing required anchor: ${needle}`);
    }
  }
}

export function parseRuntimeSections(raw, sourceLabel = 'native/src/ui/scene_control_runtime.js') {
  const src = raw.replace(/\r\n/g, '\n');
  const sectionRe = /^\/\/ === SECTION: ([a-z-]+) ===\n([\s\S]*?)\n\/\/ === END SECTION: \1 ===$/gm;
  const found = new Map();
  let cursor = 0;
  let match;
  while ((match = sectionRe.exec(src)) !== null) {
    const gap = src.slice(cursor, match.index);
    for (const line of gap.split('\n')) {
      const trimmed = line.trim();
      if (trimmed && !trimmed.startsWith('//')) {
        throw new Error(`Unexpected code outside Scene Control sections in ${sourceLabel}: ${trimmed}`);
      }
    }
    const name = match[1];
    if (found.has(name)) {
      throw new Error(`Duplicate Scene Control section "${name}" in ${sourceLabel}`);
    }
    found.set(name, match[2]);
    cursor = match.index + match[0].length;
  }
  for (const line of src.slice(cursor).split('\n')) {
    const trimmed = line.trim();
    if (trimmed && !trimmed.startsWith('//')) {
      throw new Error(`Unexpected trailing code outside Scene Control sections in ${sourceLabel}: ${trimmed}`);
    }
  }
  const expectedIds = SECTIONS.map(s => s.id);
  const foundIds = [...found.keys()];
  if (foundIds.length !== expectedIds.length || foundIds.some((id, i) => id !== expectedIds[i])) {
    throw new Error(
      `Expected Scene Control sections [${expectedIds.join(', ')}] in ${sourceLabel}, found [${foundIds.join(', ')}]`
    );
  }
  for (const section of SECTIONS) {
    checkHygiene(section, found.get(section.id));
  }
  return found;
}

function findMainRuntimeScript(html) {
  const re = /<script\b[^>]*>([\s\S]*?)<\/script>/g;
  const matches = [];
  let m;
  while ((m = re.exec(html)) !== null) {
    if (m[1].includes('function createSceneProgramRuntime(')) {
      const bodyOffset = m.index + m[0].indexOf('>') + 1;
      matches.push({ start: bodyOffset, body: m[1] });
    }
  }
  if (matches.length !== 1) {
    throw new Error(`Expected exactly 1 main Scene Control <script> in index.html, found ${matches.length}`);
  }
  return matches[0];
}

function countOccurrences(text, needle) {
  let count = 0;
  let pos = 0;
  while ((pos = text.indexOf(needle, pos)) !== -1) {
    count++;
    pos += needle.length;
  }
  return count;
}

function locateSectionInHtml(html, section, mainScript, { requireMarkers = false } = {}) {
  const beginMarker = `// BEGIN GENERATED SCENE CONTROL (${section.id})`;
  const endMarker = `// END GENERATED SCENE CONTROL (${section.id})`;
  const beginCount = countOccurrences(html, beginMarker);
  const endCount = countOccurrences(html, endMarker);
  if (beginCount > 1 || endCount > 1 || beginCount !== endCount) {
    throw new Error(
      `Malformed Scene Control markers for "${section.id}" (begin=${beginCount}, end=${endCount})`
    );
  }
  if (beginCount === 1) {
    const bi = html.indexOf(beginMarker);
    const ei = html.indexOf(endMarker, bi + beginMarker.length);
    if (ei < 0) {
      throw new Error(`END marker precedes BEGIN marker for Scene Control section "${section.id}"`);
    }
    const lineEnd = html.indexOf('\n', bi);
    if (lineEnd < 0 || lineEnd > ei) {
      throw new Error(`Missing newline after BEGIN marker for Scene Control section "${section.id}"`);
    }
    const bodyStart = lineEnd + 1;
    let bodyEnd = ei;
    if (bodyEnd > bodyStart && html[bodyEnd - 1] === '\n') bodyEnd--;
    if (bodyEnd > bodyStart && html[bodyEnd - 1] === '\r') bodyEnd--;
    const body = html.slice(bodyStart, bodyEnd).replace(/\r\n/g, '\n');
    return {
      marked: true,
      replaceStart: bi,
      replaceEnd: ei + endMarker.length,
      body,
    };
  }

  if (requireMarkers) {
    throw new Error(`Missing BEGIN/END GENERATED SCENE CONTROL markers for "${section.id}" in index.html`);
  }

  const s = mainScript.body;
  const startHits = countOccurrences(s, section.legacyStart);
  const endHits = countOccurrences(s, section.legacyEnd);
  if (startHits !== 1 || endHits !== 1) {
    throw new Error(
      `Expected unique legacy anchors for "${section.id}" (start=${startHits}, end=${endHits})`
    );
  }
  const relStart = s.indexOf(section.legacyStart);
  const relEnd = s.indexOf(section.legacyEnd);
  if (relEnd <= relStart) {
    throw new Error(`Legacy end anchor precedes start anchor for "${section.id}"`);
  }
  const absStart = mainScript.start + relStart;
  let bodyEnd = mainScript.start + relEnd;
  while (bodyEnd > absStart && (html[bodyEnd - 1] === '\n' || html[bodyEnd - 1] === '\r')) {
    bodyEnd--;
  }
  let replaceStart = absStart;
  while (replaceStart > 0 && (html[replaceStart - 1] === ' ' || html[replaceStart - 1] === '\t')) {
    replaceStart--;
  }
  const body = html.slice(absStart, bodyEnd).replace(/\r\n/g, '\n');
  return {
    marked: false,
    replaceStart,
    replaceEnd: bodyEnd,
    body,
  };
}

function renderMarkedSection(id, body, eol) {
  return [
    `// BEGIN GENERATED SCENE CONTROL (${id})`,
    body.replace(/\r?\n/g, eol),
    `// END GENERATED SCENE CONTROL (${id})`,
  ].join(eol);
}

function firstDiffLine(expected, actual) {
  const a = expected.split('\n');
  const b = actual.split('\n');
  const limit = Math.max(a.length, b.length);
  for (let i = 0; i < limit; i++) {
    if (a[i] !== b[i]) {
      return { line: i + 1, expected: a[i] ?? null, actual: b[i] ?? null };
    }
  }
  return null;
}

export function syncSceneControl({
  write = false,
  requireMarkers = false,
  htmlPath = HTML_PATH,
  runtimePath = RUNTIME_PATH,
} = {}) {
  const runtimeRaw = readFileSync(runtimePath, 'utf8');
  const runtimeSections = parseRuntimeSections(runtimeRaw, runtimePath);
  const htmlRaw = readFileSync(htmlPath, 'utf8');
  const eol = htmlRaw.includes('\r\n') ? '\r\n' : '\n';
  const mainScript = findMainRuntimeScript(htmlRaw);

  const located = SECTIONS.map(section => ({
    section,
    expected: runtimeSections.get(section.id),
    loc: locateSectionInHtml(htmlRaw, section, mainScript, { requireMarkers }),
  }));

  const markedCount = located.filter(item => item.loc.marked).length;
  if (markedCount !== 0 && markedCount !== SECTIONS.length) {
    throw new Error(
      `Inconsistent Scene Control markers in ${htmlPath}: ${markedCount}/${SECTIONS.length} sections marked`
    );
  }
  for (let i = 1; i < located.length; i++) {
    if (located[i].loc.replaceStart < located[i - 1].loc.replaceEnd) {
      throw new Error(
        `Overlapping or out-of-order Scene Control sections: ${located[i - 1].section.id} and ${located[i].section.id}`
      );
    }
  }

  const blocks = [];
  const drifts = [];
  let nextHtml = htmlRaw;

  for (const { section, expected, loc } of located) {
    const bodyMatch = loc.body === expected;
    const expectedHash = sha16(expected);
    const foundHash = sha16(loc.body);
    if (!bodyMatch) {
      drifts.push({
        id: section.id,
        reason: 'body-mismatch',
        expectedHash,
        foundHash,
        firstDiff: firstDiffLine(expected, loc.body),
      });
    }
    blocks.push({
      id: section.id,
      bytes: Buffer.byteLength(expected, 'utf8'),
      hash: expectedHash,
      marked: loc.marked,
      drifted: !bodyMatch,
    });
  }

  if (write) {
    for (let i = located.length - 1; i >= 0; i--) {
      const { section, expected, loc } = located[i];
      const rendered = renderMarkedSection(section.id, expected, eol);
      nextHtml = nextHtml.slice(0, loc.replaceStart) + rendered + nextHtml.slice(loc.replaceEnd);
    }
    if (nextHtml !== htmlRaw) {
      writeFileSync(htmlPath, nextHtml, 'utf8');
    }
  }

  const htmlChanged = nextHtml !== htmlRaw;
  return {
    ok: write ? true : drifts.length === 0,
    sectionCount: blocks.length,
    totalBytes: blocks.reduce((sum, b) => sum + b.bytes, 0),
    markers: write || markedCount === SECTIONS.length ? 'generated-markers' : 'legacy-anchors',
    htmlChanged,
    drifts,
    blocks,
  };
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const args = process.argv.slice(2);
  const write = args.includes('--write');
  const requireMarkers = args.includes('--require-markers');
  const htmlIdx = args.indexOf('--html');
  const htmlPath = htmlIdx >= 0 && args[htmlIdx + 1] ? resolve(args[htmlIdx + 1]) : HTML_PATH;
  const res = syncSceneControl({ write, requireMarkers, htmlPath });
  if (!res.ok) {
    console.error('FAIL scene-control sync check:', JSON.stringify(res, null, 2));
    process.exit(1);
  }
  console.log(
    `${write ? 'SYNCED' : 'PASS'} scene-control (${res.sectionCount} sections, ${res.totalBytes} B JS, markers=${res.markers})`
  );
}
