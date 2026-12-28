import assert from 'node:assert/strict';

const REGEX_KEYWORDS = new Set([
  'return', 'throw', 'case', 'delete', 'void', 'typeof',
  'yield', 'await', 'in', 'instanceof', 'of', 'else', 'do',
]);
const COND_KEYWORDS = new Set(['if', 'while', 'for', 'with']);

const MULTI_PUNCT = [
  '>>>=', '===', '!==', '**=', '<<=', '>>=', '&&=', '||=', '??=', '...',
  '=>', '<=', '>=', '==', '!=', '&&', '||', '??', '?.', '++', '--', '**',
  '<<', '>>>', '>>', '+=', '-=', '*=', '/=', '%=', '&=', '|=', '^=', '->', '::',
];

function escapeRegex(text) {
  return text.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
}

function skipString(source, start) {
  const quote = source[start];
  let i = start + 1;
  while (i < source.length) {
    if (source[i] === '\\') { i += 2; continue; }
    if (source[i] === quote) return i + 1;
    i++;
  }
  return source.length;
}

function skipRegex(source, start) {
  let i = start + 1;
  let inClass = false;
  while (i < source.length) {
    const c = source[i];
    if (c === '\\') { i += 2; continue; }
    if (c === '[') inClass = true;
    else if (c === ']') inClass = false;
    else if (c === '/' && !inClass) {
      i++;
      while (i < source.length && /[a-z]/i.test(source[i])) i++;
      return i;
    } else if (c === '\n' || c === '\r') break;
    i++;
  }
  return start + 1;
}

function skipTemplateChunk(source, start, templateBraces) {
  let i = start + 1;
  while (i < source.length) {
    if (source[i] === '\\') { i += 2; continue; }
    if (source[i] === '`') return { index: i + 1, ended: true };
    if (source[i] === '$' && source[i + 1] === '{') {
      templateBraces.push(0);
      return { index: i + 2, ended: false };
    }
    i++;
  }
  return { index: source.length, ended: true };
}

// General JS lexical stepper from `startAt`, invoking `onToken(type, index, end, depth)`
// at top/nested tokens outside strings, template text, comments, and regex literals.
function walkJS(source, startAt, onToken) {
  const n = source.length;
  let i = startAt;
  const stack = [];
  const parenCond = [];
  const templateBraces = [];
  let lastTok = 'op';
  let lastWord = '';

  while (i < n) {
    const c = source[i];
    const next = source[i + 1];

    if (/\s/.test(c)) { i++; continue; }
    if (c === '/' && next === '/') {
      const nl = source.indexOf('\n', i + 2);
      i = nl < 0 ? n : nl + 1;
      continue;
    }
    if (c === '/' && next === '*') {
      const end = source.indexOf('*/', i + 2);
      i = end < 0 ? n : end + 2;
      continue;
    }
    if (c === "'" || c === '"') {
      const end = skipString(source, i);
      const stop = onToken('string', i, end, stack.length);
      if (stop !== undefined) return stop;
      i = end;
      lastTok = 'val';
      lastWord = '';
      continue;
    }
    if (c === '`' || (c === '}' && templateBraces.length && templateBraces[templateBraces.length - 1] === 0)) {
      if (c === '}') templateBraces.pop();
      const res = skipTemplateChunk(source, i, templateBraces);
      if (res.ended) {
        const stop = onToken('template', i, res.index, stack.length);
        if (stop !== undefined) return stop;
        lastTok = 'val';
      } else {
        lastTok = 'op';
      }
      lastWord = '';
      i = res.index;
      continue;
    }
    if (c === '/' && (lastTok === 'op' || lastTok === 'kw')) {
      const end = skipRegex(source, i);
      const stop = onToken('regex', i, end, stack.length);
      if (stop !== undefined) return stop;
      i = end;
      lastTok = 'val';
      lastWord = '';
      continue;
    }
    if (/[A-Za-z_$]/.test(c)) {
      let j = i + 1;
      while (j < n && /[A-Za-z0-9_$]/.test(source[j])) j++;
      const word = source.slice(i, j);
      const stop = onToken('word', i, j, stack.length, word);
      if (stop !== undefined) return stop;
      lastTok = REGEX_KEYWORDS.has(word) ? 'kw' : 'val';
      lastWord = word;
      i = j;
      continue;
    }
    if (/[0-9]/.test(c) || (c === '.' && /[0-9]/.test(next))) {
      let j = i + 1;
      while (j < n && /[0-9a-fA-FxXoObBeE._n]/.test(source[j])) {
        if ((source[j] === 'e' || source[j] === 'E') && (source[j + 1] === '+' || source[j + 1] === '-')) { j += 2; continue; }
        j++;
      }
      const stop = onToken('number', i, j, stack.length);
      if (stop !== undefined) return stop;
      lastTok = 'val';
      lastWord = '';
      i = j;
      continue;
    }
    if (c === '(' || c === '[' || c === '{') {
      if (c === '{' && templateBraces.length) templateBraces[templateBraces.length - 1]++;
      if (c === '(') parenCond.push(COND_KEYWORDS.has(lastWord));
      const depthBefore = stack.length;
      stack.push(c);
      const stop = onToken('open', i, i + 1, depthBefore, c);
      if (stop !== undefined) return stop;
      lastTok = 'op';
      lastWord = '';
      i++;
      continue;
    }
    if (c === ')' || c === ']' || c === '}') {
      if (c === '}' && templateBraces.length) templateBraces[templateBraces.length - 1]--;
      const wasCond = c === ')' ? !!parenCond.pop() : false;
      const unmatched = stack.length === 0;
      if (!unmatched) stack.pop();
      const stop = onToken(unmatched ? 'outer-close' : 'close', i, i + 1, stack.length, c);
      if (stop !== undefined) return stop;
      lastTok = c === '}' || wasCond ? 'op' : 'val';
      lastWord = '';
      i++;
      continue;
    }
    if ((c === '+' && next === '+') || (c === '-' && next === '-')) {
      const stop = onToken('punct', i, i + 2, stack.length, c + next);
      if (stop !== undefined) return stop;
      lastWord = '';
      i += 2;
      continue;
    }
    const stop = onToken('punct', i, i + 1, stack.length, c);
    if (stop !== undefined) return stop;
    lastTok = 'op';
    lastWord = '';
    i++;
  }
  return undefined;
}

export function scanBalanced(source, openAt) {
  const opener = source[openAt];
  assert.ok(opener === '{' || opener === '(' || opener === '[', `Expected opener at ${openAt}, got ${JSON.stringify(opener)}`);
  const expectedClose = opener === '{' ? '}' : opener === '(' ? ')' : ']';
  const end = walkJS(source, openAt, (type, _i, tokenEnd, depth, val) => {
    if (type === 'close' && depth === 0) {
      assert.equal(val, expectedClose, `Mismatched delimiter ${opener} .. ${val}`);
      return tokenEnd;
    }
  });
  assert.ok(end !== undefined, `Unclosed ${opener} starting at ${openAt}`);
  return end;
}

function tokenizeSnippet(snippet) {
  const tokens = [];
  const n = snippet.length;
  let i = 0;
  let lastTok = 'op';
  let lastWord = '';
  const parenCond = [];

  while (i < n) {
    const c = snippet[i];
    const next = snippet[i + 1];
    if (/\s/.test(c)) { i++; continue; }
    if (c === '/' && next === '/') {
      let j = snippet.indexOf('\n', i + 2);
      if (j < 0) j = n;
      const body = snippet.slice(i + 2, j).trim();
      const words = body ? body.split(/\s+/).map(escapeRegex).join('[ \\t]+') : '';
      tokens.push({ kind: 'comment', raw: '//', pattern: '\\/\\/[ \\t]*' + words });
      i = j;
      continue;
    }
    if (c === '/' && next === '*') {
      let j = snippet.indexOf('*/', i + 2);
      j = j < 0 ? n : j + 2;
      const body = snippet.slice(i, j).trim().split(/\s+/).map(escapeRegex).join('\\s+');
      tokens.push({ kind: 'comment', raw: '/*', pattern: body });
      i = j;
      continue;
    }
    if (c === "'" || c === '"') {
      const j = skipString(snippet, i);
      const raw = snippet.slice(i, j);
      tokens.push({ kind: 'str', raw, pattern: escapeRegex(raw) });
      lastTok = 'val';
      lastWord = '';
      i = j;
      continue;
    }
    if (c === '`') {
      let j = i + 1;
      let hasInterp = false;
      while (j < n) {
        if (snippet[j] === '\\') { j += 2; continue; }
        if (snippet[j] === '$' && snippet[j + 1] === '{') { hasInterp = true; break; }
        if (snippet[j] === '`') { j++; break; }
        j++;
      }
      if (!hasInterp && j <= n && snippet[j - 1] === '`') {
        const raw = snippet.slice(i, j);
        tokens.push({ kind: 'str', raw, pattern: escapeRegex(raw) });
        lastTok = 'val';
        lastWord = '';
        i = j;
        continue;
      }
      tokens.push({ kind: 'punct', raw: '`', pattern: '`' });
      i++;
      continue;
    }
    if (c === '/' && (lastTok === 'op' || lastTok === 'kw')) {
      const j = skipRegex(snippet, i);
      if (j > i + 1) {
        const raw = snippet.slice(i, j);
        tokens.push({ kind: 'regex', raw, pattern: escapeRegex(raw) });
        lastTok = 'val';
        lastWord = '';
        i = j;
        continue;
      }
    }
    if (/[A-Za-z_$]/.test(c)) {
      let j = i + 1;
      while (j < n && /[A-Za-z0-9_$]/.test(snippet[j])) j++;
      const word = snippet.slice(i, j);
      tokens.push({ kind: 'word', raw: word, pattern: escapeRegex(word) });
      lastTok = REGEX_KEYWORDS.has(word) ? 'kw' : 'val';
      lastWord = word;
      i = j;
      continue;
    }
    if (/[0-9]/.test(c) || (c === '.' && /[0-9]/.test(next))) {
      let j = i + 1;
      while (j < n && /[0-9a-fA-FxXoObBeE._n]/.test(snippet[j])) {
        if ((snippet[j] === 'e' || snippet[j] === 'E') && (snippet[j + 1] === '+' || snippet[j + 1] === '-')) { j += 2; continue; }
        j++;
      }
      const raw = snippet.slice(i, j);
      const pattern = raw.startsWith('.')
        ? '0?\\.' + escapeRegex(raw.slice(1)).replace(/_/g, '_?')
        : escapeRegex(raw).replace(/_/g, '_?');
      tokens.push({ kind: 'word', raw, pattern });
      lastTok = 'val';
      lastWord = '';
      i = j;
      continue;
    }
    const multi = MULTI_PUNCT.find(p => snippet.startsWith(p, i));
    if (multi) {
      tokens.push({ kind: 'punct', raw: multi, pattern: escapeRegex(multi) });
      if (multi !== '++' && multi !== '--') lastTok = 'op';
      lastWord = '';
      i += multi.length;
      continue;
    }
    if (c === '(') parenCond.push(COND_KEYWORDS.has(lastWord));
    const wasCond = c === ')' ? !!parenCond.pop() : false;
    tokens.push({ kind: 'punct', raw: c, pattern: escapeRegex(c) });
    lastTok = c === '}' || wasCond || (c !== ')' && c !== ']') ? 'op' : 'val';
    lastWord = '';
    i++;
  }
  return tokens;
}

const REGEX_CACHE = new Map();
const EXTRACT_CACHE = new Map();
function cacheGet(map, key) {
  return map.get(key);
}
function cacheSet(map, key, val, limit = 256) {
  if (map.size >= limit) map.delete(map.keys().next().value);
  map.set(key, val);
  return val;
}

export function codeRegex(snippet, flags = '') {
  const cacheKey = flags + '\0' + snippet;
  if (!flags.includes('g') && REGEX_CACHE.has(cacheKey)) return REGEX_CACHE.get(cacheKey);
  const tokens = tokenizeSnippet(snippet);
  assert.ok(tokens.length > 0, 'Empty code snippet');
  let pattern = tokens[0].pattern;
  for (let i = 1; i < tokens.length; i++) {
    const prev = tokens[i - 1];
    const curr = tokens[i];
    const bothWords = prev.kind === 'word' && curr.kind === 'word';
    const signClash = (prev.raw === '+' && curr.raw === '+') || (prev.raw === '-' && curr.raw === '-');
    if (bothWords || signClash) {
      pattern += '\\s+';
    } else if ((curr.raw === ')' || curr.raw === ']' || curr.raw === '}') && prev.raw !== '(' && prev.raw !== '[' && prev.raw !== '{' && prev.raw !== ',') {
      pattern += ',?\\s*';
    } else {
      pattern += '\\s*';
    }
    pattern += curr.pattern;
  }
  const compiled = new RegExp(pattern, flags);
  if (!flags.includes('g')) cacheSet(REGEX_CACHE, cacheKey, compiled, 512);
  return compiled;
}

export function findCode(source, snippet, fromIndex = 0) {
  let patternSrc = cacheGet(REGEX_CACHE, 'src\0' + snippet);
  if (!patternSrc) patternSrc = cacheSet(REGEX_CACHE, 'src\0' + snippet, codeRegex(snippet).source, 512);
  const re = new RegExp(patternSrc, 'g');
  re.lastIndex = Math.max(0, fromIndex);
  const m = re.exec(source);
  return m ? { start: m.index, end: m.index + m[0].length, match: m[0] } : null;
}

export function hasCode(source, snippet, fromIndex = 0) {
  return findCode(source, snippet, fromIndex) !== null;
}

export function countCode(source, snippet) {
  const re = codeRegex(snippet, 'g');
  let count = 0;
  while (re.exec(source)) count++;
  return count;
}

export function replaceCode(source, snippet, replacement, { all = false, optional = false } = {}) {
  const re = codeRegex(snippet, all ? 'g' : '');
  const updated = source.replace(re, () => replacement);
  if (!optional) assert.notEqual(updated, source, `Code snippet not found for replacement: ${snippet}`);
  return updated;
}

export function extractScript(html, id = 'main') {
  if (id === 'main') {
    for (const m of html.matchAll(/<script([^>]*)>([\s\S]*?)<\/script>/g)) {
      const attrs = m[1];
      if (!/\bid\s*=/.test(attrs) && !/\btype\s*=\s*["'](?:text\/plain|application\/)/.test(attrs)) {
        return m[2];
      }
    }
    assert.fail('Main executable <script> block not found');
  }
  const tag = new RegExp(`<script\\b[^>]*\\bid=["']${escapeRegex(id)}["'][^>]*>([\\s\\S]*?)<\\/script>`).exec(html);
  assert.ok(tag, `Embedded <script id="${id}"> not found`);
  return tag[1];
}

export function extractBetween(source, startSnippet, endSnippet, fromIndex = 0) {
  const a = findCode(source, startSnippet, fromIndex);
  assert.ok(a, `Missing start anchor: ${startSnippet}`);
  const b = findCode(source, endSnippet, a.end);
  assert.ok(b, `Missing end anchor: ${endSnippet} (after ${startSnippet})`);
  return source.slice(a.start, b.start);
}

function skipWSAndComments(source, index) {
  let i = index;
  const n = source.length;
  while (i < n) {
    if (/\s/.test(source[i])) { i++; continue; }
    if (source[i] === '/' && source[i + 1] === '/') {
      const nl = source.indexOf('\n', i + 2);
      i = nl < 0 ? n : nl + 1;
      continue;
    }
    if (source[i] === '/' && source[i + 1] === '*') {
      const end = source.indexOf('*/', i + 2);
      i = end < 0 ? n : end + 2;
      continue;
    }
    break;
  }
  return i;
}

function readWord(source, index) {
  const m = /^[A-Za-z_$][A-Za-z0-9_$]*/.exec(source.slice(index));
  return m ? m[0] : '';
}

function scanSingleStatementEnd(source, startAt) {
  let i = skipWSAndComments(source, startAt);
  if (i >= source.length) return source.length;
  if (source[i] === ';') return i + 1;
  if (source[i] === '{') return scanBalanced(source, i);

  let word = readWord(source, i);
  while (word === 'export' || word === 'default' || word === 'async') {
    const next = skipWSAndComments(source, i + word.length);
    const nextWord = readWord(source, next);
    if (!nextWord) break;
    i = next;
    word = nextWord;
  }

  if (word === 'function') {
    const parenAt = walkJS(source, i + word.length, (type, tokStart, _e, depth, val) => {
      if (depth === 0 && type === 'open' && val === '(') return tokStart;
    });
    assert.ok(parenAt !== undefined, 'Expected ( in function declaration');
    const bodyAt = skipWSAndComments(source, scanBalanced(source, parenAt));
    return scanBalanced(source, bodyAt);
  }
  if (word === 'class') {
    const braceAt = walkJS(source, i + word.length, (type, tokStart, _e, depth, val) => {
      if (depth === 0 && type === 'open' && val === '{') return tokStart;
    });
    assert.ok(braceAt !== undefined, 'Expected { in class declaration');
    return scanBalanced(source, braceAt);
  }
  if (word === 'for' || word === 'while' || word === 'with' || word === 'switch') {
    const parenAt = walkJS(source, i + word.length, (type, tokStart, _e, depth, val) => {
      if (depth === 0 && type === 'open' && val === '(') return tokStart;
    });
    assert.ok(parenAt !== undefined, `Expected ( after ${word}`);
    const bodyAt = skipWSAndComments(source, scanBalanced(source, parenAt));
    return source[bodyAt] === '{' ? scanBalanced(source, bodyAt) : scanSingleStatementEnd(source, bodyAt);
  }
  if (word === 'if') {
    const parenAt = skipWSAndComments(source, i + word.length);
    const thenAt = skipWSAndComments(source, scanBalanced(source, parenAt));
    let end = source[thenAt] === '{' ? scanBalanced(source, thenAt) : scanSingleStatementEnd(source, thenAt);
    const afterThen = skipWSAndComments(source, end);
    if (readWord(source, afterThen) === 'else') {
      const elseBody = skipWSAndComments(source, afterThen + 4);
      end = source[elseBody] === '{' ? scanBalanced(source, elseBody) : scanSingleStatementEnd(source, elseBody);
    }
    return end;
  }
  if (word === 'try') {
    let end = scanBalanced(source, skipWSAndComments(source, i + 3));
    let next = skipWSAndComments(source, end);
    if (readWord(source, next) === 'catch') {
      next = skipWSAndComments(source, next + 5);
      if (source[next] === '(') next = skipWSAndComments(source, scanBalanced(source, next));
      end = scanBalanced(source, next);
      next = skipWSAndComments(source, end);
    }
    if (readWord(source, next) === 'finally') {
      end = scanBalanced(source, skipWSAndComments(source, next + 7));
    }
    return end;
  }

  const end = walkJS(source, i, (type, _s, tokEnd, depth, val) => {
    if (depth === 0 && type === 'punct' && val === ';') return tokEnd;
  });
  return end ?? source.length;
}

export function extractStatement(source, anchor, fromIndex = 0) {
  const hit = findCode(source, anchor, fromIndex);
  assert.ok(hit, `Missing statement anchor: ${anchor}`);
  const end = scanSingleStatementEnd(source, hit.start);
  assert.ok(end > hit.start, `Failed to scan statement at: ${anchor}`);
  return source.slice(hit.start, end);
}

export function extractFunction(source, name, fromIndex = 0) {
  const memoKey = fromIndex === 0 && source.length > 65536 ? `${source.length}:${source.charCodeAt(source.length >> 1)}:${name}` : null;
  if (memoKey && EXTRACT_CACHE.has(memoKey) && EXTRACT_CACHE.get(memoKey).src === source) {
    return EXTRACT_CACHE.get(memoKey).val;
  }
  const pattern = new RegExp(`\\bfunction\\s+${escapeRegex(name)}\\s*\\(`, 'g');
  pattern.lastIndex = Math.max(0, fromIndex);
  let m;
  while ((m = pattern.exec(source))) {
    const lineStart = source.lastIndexOf('\n', m.index) + 1;
    if (source.slice(lineStart, m.index).includes('//')) continue;
    let declStart = m.index;
    const prefix = source.slice(Math.max(0, m.index - 24), m.index);
    const modMatch = /((?:export\s+)?(?:async\s+)?)$/.exec(prefix);
    if (modMatch && modMatch[1]) {
      const candidate = m.index - modMatch[1].length;
      if (candidate === 0 || !/[A-Za-z0-9_$]/.test(source[candidate - 1])) declStart = candidate;
    }
    const parenOpen = source.indexOf('(', m.index);
    const parenClose = scanBalanced(source, parenOpen);
    let bodyOpen = parenClose;
    while (bodyOpen < source.length && /\s/.test(source[bodyOpen])) bodyOpen++;
    if (source[bodyOpen] !== '{') continue;
    const bodyClose = scanBalanced(source, bodyOpen);
    const result = source.slice(declStart, bodyClose);
    if (memoKey) cacheSet(EXTRACT_CACHE, memoKey, { src: source, val: result }, 64);
    return result;
  }
  assert.fail(`Function declaration not found: ${name}`);
}

export function extractValue(source, anchor, fromIndex = 0) {
  const query = /[=:]\s*$/.test(anchor) ? anchor : `const ${anchor} =`;
  const hit = findCode(source, query, fromIndex);
  assert.ok(hit, `Missing value anchor: ${anchor}`);
  let valStart = hit.end;
  while (valStart < source.length && /\s/.test(source[valStart])) valStart++;
  const end = walkJS(source, valStart, (type, tokStart, _tokEnd, depth, val) => {
    if (type === 'outer-close') return tokStart;
    if (depth === 0 && type === 'punct' && (val === ',' || val === ';')) return tokStart;
  });
  const finalEnd = end ?? source.length;
  assert.ok(finalEnd > valStart, `Empty value at: ${anchor}`);
  return source.slice(valStart, finalEnd).trim();
}

export function extractEntry(source, anchor, fromIndex = 0) {
  const hit = findCode(source, anchor, fromIndex);
  assert.ok(hit, `Missing entry anchor: ${anchor}`);
  const end = walkJS(source, hit.start, (type, tokStart, _tokEnd, depth, val) => {
    if (type === 'outer-close') return tokStart;
    if (depth === 0 && type === 'punct' && (val === ',' || val === ';')) return tokStart;
  });
  const finalEnd = end ?? source.length;
  return source.slice(hit.start, finalEnd).trim();
}

// Synchronous public schema projection generated from the portable catalogue.
export function extractCommandCatalog(html) {
  return Function(extractStatement(html,'const Admission=') + extractStatement(html,'const commandCatalog=') +
    ';return {catalog:commandCatalog,flags:Admission};')();
}
