#!/usr/bin/env node
// W3C: execute the shipped HTML's CPU contracts without a DOM, browser or GPU.
// Rendering/transport adapters are explicit test doubles, never acceptance of pixels.
// This audit deliberately exits nonzero for reproduced contract defects. An issue
// label does not waive an assertion. It writes no files and needs no npm packages.
import assert from 'node:assert/strict';
import vm from 'node:vm';
import {readFile} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import {textureHistoryFixture} from './materials-uv-cpu.mjs';
import {loadActualBrowserFrameWasmCore,freshBrowserCore} from './wasm-browser-core.mjs';
import {printSuiteResult} from './test-policy.mjs';
import {
  extractBetween,
  extractCommandCatalog,
  extractEntry,
  extractFunction,
  extractScript,
  extractStatement,
  extractValue,
  findCode,
  hasCode,
} from './source-extract.mjs';

const html = await readFile(new URL('../index.html', import.meta.url), 'utf8');
const frameWasm = await loadActualBrowserFrameWasmCore();
const agents = await readFile(new URL('../AGENTS.md', import.meta.url), 'utf8');
const sha = value => createHash('sha256').update(value).digest('hex');
const plain = value => JSON.parse(JSON.stringify(value));
const checks = [];
let currentSection = '';
function check(name, run, issue = null) {
  checks.push({section: currentSection, name, run, issue});
}
function bug(issue, name, run) { check(name, run, issue); }
function section(name, register) {
  currentSection = name;
  register();
}
function take(start, end, source = html) {
  return extractBetween(source, start, end);
}
function line(start, source = html) {
  return extractStatement(source, start) + '\n';
}
function script(id) {
  return extractScript(html, id);
}
function load(code, globals = {}) {
  const context = vm.createContext({console, performance, TextEncoder, TextDecoder,
    structuredClone, frameWasm, FrameWasmCore: frameWasm, ...globals});
  vm.runInContext(code, context, {filename: 'index.html:w3c-extract', timeout: 2000});
  return context;
}
function run(context, code, timeout = 2000) {
  return vm.runInContext(code, context, {filename: 'w3c-contract', timeout});
}
function numericChecks() {
  // BEGIN NUMERIC CHECKS
  const numbers = take('function numericExpressionValue(source){', '\nconst PAL =');
  const numberContext = load(numbers);
  const parse = text => numberContext.numericExpressionValue(text);
  const format = (...args) => numberContext.compactNumberText(...args);
  const tolerance = values => numberContext.numericRoundoffTolerance(values);
  const bindings = take('function bindNumber(input,o){', '\nfunction numberOptions(');
  const units = [1e-6, 1e-3, 1, 10, 100, 1000, 1e6];

  // Event delivery and authored storage are doubles; all parsing, formatting,
  // stepping, transaction decisions and global cancellation handlers are shipped.
  function binding(initial, options = {}, unit = 2) {
    let value = initial, sets = 0, commits = 0, restores = 0, text = '';
    const listeners = new Map(), captures = new Set(), calls = [];
    const globalEvents = {document: new Map(), window: new Map()};
    const noop = () => {};
    const classes = {add: noop, remove: noop, toggle: noop};
    const document = {activeElement: null, hidden: false, body: {classList: classes}};
    const input = {dataset: {}, style: {}, classList: classes, disabled: false,
      selectionStart: 0, selectionEnd: 0, placeholder: '',
      closest: selector => selector === 'input[data-numeric]' ? input : null,
      contains: candidate => candidate === input,
      addEventListener: (name, fn) => listeners.set(name, fn),
      setPointerCapture: id => captures.add(id),
      hasPointerCapture: id => captures.has(id),
      releasePointerCapture: id => captures.delete(id), select: noop};
    Object.defineProperty(input, 'value', {get: () => text, set: v => {
      text = String(v); input.selectionStart = input.selectionEnd = text.length;
    }});
    const event = data => ({target: input, currentTarget: document,
      preventDefault: noop, stopPropagation: noop, stopImmediatePropagation: noop,
      ...data});
    const fire = (name, data = {}) => listeners.get(name)?.(event(data));
    input.focus = () => {
      if (document.activeElement === input) return;
      document.activeElement?.blur(); document.activeElement = input; fire('focus');
    };
    input.blur = () => {
      if (document.activeElement !== input) return;
      document.activeElement = null; fire('blur');
    };
    const on = (scope, name, fn) => {
      const callbacks = globalEvents[scope].get(name) || [];
      callbacks.push(fn); globalEvents[scope].set(name, callbacks);
    };
    const context = load(numbers + '\n' + bindings, {
      document, FrameDock:{invalidate:noop}, unitMillimeters: units, displayUnitIndex: unit,
      numericSession: null, framePointerLock: null, input,
      FrameWasmCore: frameWasm,
      cancelNumericDrag: e => context.input._scrubCancel(e),
      finishNumericDrag: e => context.input._scrubEnd(e),
      FrameViewWindows: {onDocument: (name, fn) => on('document', name, fn),
        onWindow: (name, fn) => on('window', name, fn)},
      frameUnlockPointer: noop, frameEdgePointer: noop,
      resumeAttributesAfterNumber: noop, getSelection: () => null,
      snapshot: () => value,
      restore: before => { value = before; restores++; calls.push('restore'); },
      checkpoint: before => { if (!Object.is(value, before)) commits++; calls.push('checkpoint'); },
      fileOperationError: error => { throw error; }
    });
    context.bindNumber(input, {get: () => value,
      set: next => { value = next; sets++; }, ...options});
    return {input, context, document, captures, fire,
      type: next => { input.value = next; fire('input'); },
      counts: () => ({sets, commits, restores}), value: () => value,
      emit: (scope, name, data = {}) => {
        for (const fn of globalEvents[scope].get(name) || []) fn(event(data));
      },
      drag: (id = 7, dx = 12, dy = 0) => {
        run(context, 'numericDragInput=input;');
        input._scrubStart(event({pointerId: id, clientX: 0, clientY: 0}));
        input._scrubMove(event({pointerId: id, clientX: dx, clientY: dy, buttons: 1}));
      }};
  }

  check('Finite parser executes arithmetic precedence, functions and normalized Unicode', () => {
    const cases = [['2*(3+4)', 14], ['2^3^2', 512], ['-2^2', -4],
      ['2**-3', .125], ['=sqrt(81)+abs(-1)', 10], ['min(3,2,1)', 1],
      ['clamp(7,0,4)', 4], ['hypot(3,4)', 5], ['rad(180)', Math.PI],
      ['deg(pi)', 180], ['cos(0)', 1], ['log10(100)', 2],
      ['１２３', 123], ['−１２', -12], ['７–２', 5], ['７—２', 5],
      ['１．５ｅ２', 150], ['１，５', 1.5], ['+0,125e2', 12.5],
      ['1\u00a0+\u00a02', 3], ['1e-310', 1e-310], ['5e-324', Number.MIN_VALUE]];
    for (const [source, expected] of cases) assert.equal(parse(source), expected, source);
    assert.ok(Object.is(parse('−0'), -0));
  });
  check('Invalid/incomplete/injected text and nonfinite final results are rejected', () => {
    for (const source of ['', ' ', '1+', '-', '2**', '1e-', '1.2.3', '()',
      '(1+2', '1+2)', '1 2', '1/0', '0/0', '1e309', '1e308*10',
      'sqrt(-1)', 'log(0)', 'NaN', 'Infinity', '1;2', 'process.exit()',
      'globalThis', 'constructor(1)', 'toString()', '1\0+2', '1mm']) {
      assert.equal(parse(source), null, JSON.stringify(source));
    }
  });
  check('Parser accepts deep expressions, rejects overflow and returns finite-or-null under fuzz', () => {
    numberContext.longText = '1'.repeat(4097);
    numberContext.deepText = '('.repeat(32768) + '−2^2' + ')'.repeat(32768);
    assert.equal(run(numberContext, 'numericExpressionValue(longText)'), null);
    assert.equal(run(numberContext, 'numericExpressionValue(deepText)'), -4);
    const outcome = run(numberContext, `(() => {
      let state=0x5a17, count=0;
      const alphabet='0123456789.+-*/^%(),=eπ_';
      for(let n=0;n<2000;n++){
        let source='';
        for(let i=0;i<64;i++){state=(Math.imul(state,1664525)+1013904223)>>>0;source+=alphabet[state%alphabet.length];}
        const value=numericExpressionValue(source);
        if(value!==null&&!Number.isFinite(value))throw Error('Nonfinite parser output');
        count++;
      }
      return count;
    })()`);
    assert.equal(outcome, 2000);
  });
  bug('W3C-N1', 'Unicode Arabic-Indic and Persian digits are accepted like native numeric input', () => {
    const values = ['١٢٣', '۱۲۳', '−١٢+۳'].map(parse);
    assert.deepEqual(values, [123, 123, -9], 'Unicode decimal digits must normalize, not be discarded');
  });
  bug('W3C-N2', 'Optional expression prefix preserves scalar decimal-comma normalization', () => {
    assert.equal(parse('1,5'), 1.5);
    assert.equal(parse('=1,5'), 1.5, 'Leading = must not disable scalar decimal comma');
  });
  bug('W3C-N3', 'Long numeric input preserves whitespace, Unicode and the complete expression', () => {
    numberContext.padded = ' '.repeat(65535) + '＝−٣,٥ｅ＋２';
    assert.equal(run(numberContext, 'numericExpressionValue(padded)'), -350);
    assert.equal(parse('1+'.repeat(32768) + '1'), 32769);
    assert.equal(parse('1+'.repeat(32768)), null);
  });
  check('Display zero tolerance is exactly scale relative and never changes scalars', () => {
    for (const scale of [Number.MIN_VALUE, 1e-30, 1e-12, 1, 1e12, 1e100]) {
      const eps = tolerance([scale, -2 * scale, NaN, Infinity]);
      assert.equal(eps, Number.EPSILON * 16 * (2 * scale));
      if (eps) {
        assert.equal(format(eps, 8, eps), '0');
        assert.notEqual(format(eps * 1.01, 8, eps), '0');
      }
      assert.notEqual(format(scale), '0');
      assert.notEqual(format(-scale), '0');
    }
    assert.equal(tolerance([0, -0, NaN, Infinity]), 0);
    assert.equal(format(-0), '0');
    for (const value of [NaN, Infinity, -Infinity]) assert.equal(format(value), '');
  });
  check('HUD tolerance uses one revolution/selection size and converts every display unit', () => {
    const source = extractStatement(html, "for(const [i,id]of ['px','rx','sx','py','ry','sy','pz','rz','sz'].entries()){$(id).ariaLabel=");
    for (let unit = 0; unit < units.length; unit++) {
      const fields = {}, state = {position: [2e-13, 0, 0], size: [1200, 2400, 1e-6], rotation: [2e-13, 0, 90]};
      load(numbers + source, {window: {frameEngine: {transformState: state}},
        bindNumber: (field, options) => { fields[field.id] = options; },
        $: id => ({id}), current: () => null, selected: [], node: () => null,
        unitMillimeters: units, displayUnitIndex: unit});
      assert.equal(fields.px.zeroTolerance(), 2400 * Number.EPSILON * 16 / units[unit]);
      assert.equal(fields.rx.zeroTolerance(), 360 * Number.EPSILON * 16);
      assert.equal(format(fields.px.get(), 8, fields.px.zeroTolerance()), '0');
      assert.notEqual(format(fields.sz.get(), 8, fields.sz.zeroTolerance()), '0');
      assert.equal(fields.sx.get(), 1200 / units[unit]);
    }
  });
  check('Focus/Enter/blur/Escape without input preserve exact authored values and no history', () => {
    for (const deferText of [false, true]) for (const initial of [2e-13, -2e-13, 1.234567891234567]) {
      const x = binding(initial, {deferText, zeroTolerance: () => 1e-12});
      x.input.focus(); x.fire('keydown', {key: 'Enter'});
      x.input.focus(); x.input.blur();
      assert.equal(x.value(), initial);
      assert.deepEqual(x.counts(), {sets: 0, commits: 0, restores: 0});
      x.input.focus(); x.fire('keydown', {key: 'Escape'});
      assert.equal(x.value(), initial); assert.equal(x.counts().sets, 0);
      assert.equal(x.counts().commits, 0);
    }
  });
  check('Explicit zero edits displayed-zero data; invalid text restores last valid scalar', () => {
    for (const deferText of [false, true]) {
      const x = binding(2e-13, {deferText, zeroTolerance: () => 1e-12});
      assert.equal(x.input.value, '0');
      x.input.focus(); x.type('0'); x.fire('keydown', {key: 'Enter'});
      assert.equal(x.value(), 0); assert.equal(x.counts().commits, 1);
      for (const invalid of ['', '1+', '1/0', 'NaN']) {
        x.input.focus(); x.type(invalid); x.input.blur();
        assert.equal(x.value(), 0); assert.equal(x.counts().commits, 1);
      }
    }
    const live = binding(7);
    live.input.focus(); live.type('12'); live.type('12+'); live.input.blur();
    assert.equal(live.value(), 12); assert.equal(live.input.value, '12');
  });
  check('Cloner/Tree binding is deferred, and composition never applies a partial value', () => {
    assert.ok(hasCode(line("for(const input of all('input:not([data-textfield]):not([data-plugin-number])',content))"),
      "deferText:!tag&&['cloner','tree'].includes(n.type)"));
    for (const finish of ['Enter', 'blur']) {
      const x = binding(7, {deferText: true});
      x.input.focus(); x.type('2+3'); assert.equal(x.value(), 7);
      if (finish === 'Enter') x.fire('keydown', {key: finish}); else x.input.blur();
      assert.equal(x.value(), 5); assert.equal(x.counts().commits, 1);
    }
    const x = binding(7);
    x.input.focus(); x.input.value = '１２'; x.fire('input', {isComposing: true});
    x.fire('keydown', {key: 'Enter', isComposing: true});
    assert.equal(x.value(), 7); assert.equal(x.document.activeElement, x.input);
    x.fire('input'); x.input.blur(); assert.equal(x.value(), 12);
  });
  check('Active field refresh preserves the typed expression and caret', () => {
    const x = binding(7, {deferText: true});
    x.input.focus(); x.type('123+456'); x.input.selectionStart = x.input.selectionEnd = 3;
    x.input._sync(); assert.equal(x.input.value, '123+456'); assert.equal(x.input.selectionStart, 3);
    const source = take('function renderAttributes(){', '\nfunction syncHUD()');
    const owner = {}, input = {}, context = load(source, {selectedTag: null, FrameEdit:{active:()=>false},
      node: () => null, current: () => owner, $: () => ({contains: value => value === input}),
      numericSession: {input}, attributesNumberOwner: owner, attributesNumberTag: null,
      attributesRefreshPending: false});
    context.renderAttributes();
    assert.equal(context.attributesRefreshPending, true);
  });
  check('Arrow modifiers and repeated keys step exact data and remain owned by the field', () => {
    const initial = 1.234567891234567, x = binding(initial);
    let prevented = 0, stopped = 0;
    const callbacks = {preventDefault: () => prevented++, stopPropagation: () => stopped++};
    x.input.focus();
    x.fire('keydown', {key: 'ArrowUp', shiftKey: true, ...callbacks});
    x.fire('keydown', {key: 'ArrowDown', altKey: true, ...callbacks});
    x.fire('keydown', {key: 'ArrowUp', repeat: true, ...callbacks});
    assert.equal(x.value(), initial + 10 - .1 + 1);
    assert.equal(prevented, 3); assert.equal(stopped, 3);
    x.input.blur(); assert.equal(x.counts().commits, 1);
    const typed = binding(2, {deferText: true});
    typed.input.focus(); typed.type('2+3'); typed.fire('keydown', {key: 'ArrowDown'});
    assert.equal(typed.value(), 4); typed.input.blur(); assert.equal(typed.value(), 4);
  });
  check('Every vertical wheel adjustment closes one transaction without rounded-value feedback', () => {
    const initial = 1.234567891234567, x = binding(initial, {stepFixed: .1});
    x.input.focus();
    for (let i = 0; i < 3; i++) {
      x.input._stepWheel({deltaY: -1});
      assert.equal(x.context.numericSession, null); assert.equal(x.counts().commits, i + 1);
    }
    let expected = initial; for (let i = 0; i < 3; i++) expected += .1;
    assert.equal(x.value(), expected); x.input.blur(); assert.equal(x.counts().commits, 3);
  });
  check('Scrub uses precise base, diagonal direction, one commit and matching pointer only', () => {
    const x = binding(1.234567891234567, {diagonal: true, stepFixed: .1});
    x.drag(7, 12, 0); assert.equal(x.counts().commits, 0);
    assert.equal(x.input._scrubEnd({pointerId: 99}), false); assert.ok(x.captures.has(7));
    assert.equal(x.input._scrubEnd({pointerId: 7}), true);
    assert.equal(x.value(), 1.234567891234567 + .1); assert.equal(x.counts().commits, 1);
    assert.equal(x.captures.size, 0); assert.equal(x.input._scrubEnd({pointerId: 7}), false);
    const noMotion = binding(2e-13, {zeroTolerance: () => 1e-12});
    noMotion.drag(7, 1, 0); noMotion.input._scrubEnd({pointerId: 7});
    assert.equal(noMotion.value(), 2e-13); assert.equal(noMotion.counts().sets, 0);
    assert.equal(noMotion.counts().commits, 0);
  });
  check('Escape and pointercancel roll numeric scrub back and release pointer capture', () => {
    for (const route of ['Escape', 'pointercancel']) {
      const x = binding(5, {stepFixed: .1}); x.drag();
      assert.equal(x.value(), 5.2);
      x.emit('document', route === 'Escape' ? 'keydown' : route, {key: route, pointerId: 7});
      assert.equal(x.value(), 5); assert.equal(x.counts().commits, 0);
      assert.equal(x.counts().restores, 1); assert.equal(x.captures.size, 0);
      x.input._scrubMove({pointerId: 7, clientX: 120, clientY: 0});
      assert.equal(x.value(), 5, 'Cancelled scrub cannot replay a queued move');
    }
    // Unexpected lostpointercapture mid-drag must revert (cancelNumericDrag), not commit!
    const lc = binding(5, {stepFixed: .1}); lc.drag(7, 12, 0);
    assert.equal(lc.value(), 5.2);
    lc.fire('lostpointercapture', {pointerId: 7});
    assert.equal(lc.value(), 5, 'lostpointercapture mid-scrub must revert value');
    assert.equal(lc.counts().commits, 0, 'lostpointercapture mid-scrub must not commit or clear Redo');
    assert.equal(lc.counts().restores, 1);
    assert.equal(lc.captures.size, 0);
    // Normal pointerup followed by lostpointercapture commits exactly once
    const ok = binding(5, {stepFixed: .1}); ok.drag(7, 12, 0);
    ok.input._scrubEnd({pointerId: 7});
    run(ok.context, 'numericDragInput=null;');
    ok.fire('lostpointercapture', {pointerId: 7});
    assert.equal(ok.value(), 5.2);
    assert.equal(ok.counts().commits, 1);
    assert.equal(ok.counts().restores, 0);
  });
  bug('W3C-N4', 'Finite typed length cannot overflow canonical value during unit conversion', () => {
    // Include the actual primitive descriptor and parameter mutation gate: some
    // built-ins have no fieldOptions, so this is not just a permissive fake setter.
    const gate = load(line('const approximation =') + '\nconst definitions={\n' + extractEntry(html, 'gear:') + '\n};\n' +
      line('function owner(n){') + '\nconst FramePlugins={owner};\n' +
      take('const FrameParameters=(()=>{', 'const FrameFields=(()=>{') +
      line('function parameterPatch(n,changes={})'), {
      types: new Map(), FrameAuthorData: {error: message => { throw Error(message); }}
    });
    const owner = {type: 'gear', params: {module: 5}};
    const x = binding(5, {length: true, stepFixed: .1,
      get: () => owner.params.module,
      set: next => Object.assign(owner.params, gate.parameterPatch(owner, {module: next}))}, 6);
    x.input.focus(); x.type('1e308'); x.input.blur();
    assert.ok(Number.isFinite(owner.params.module), 'Canonical gear parameter received Infinity from finite display input');
    assert.equal(owner.params.module, 5, 'Invalid converted value must retain last valid data');
  });
  bug('W3C-N4', 'Finite wheel arithmetic cannot publish Infinity to a numeric setter', () => {
    const x = binding(1.79e308); x.input._stepWheel({deltaY: -1});
    assert.ok(Number.isFinite(x.value()), 'stepFor + apply must reject overflowing arithmetic');
    assert.equal(x.value(), 1.79e308); assert.equal(x.counts().commits, 0);
  });
  bug('W3C-N5', 'Window blur cancels a held numeric scrub instead of committing it', () => {
    const x = binding(5, {stepFixed: .1}); x.drag(); x.emit('window', 'blur');
    assert.equal(x.value(), 5, 'Blur must restore the gesture-start value');
    assert.equal(x.counts().commits, 0); assert.equal(x.captures.size, 0);
  });
  bug('W3C-N5', 'Hidden document cancels a held numeric scrub instead of committing it', () => {
    const x = binding(5, {stepFixed: .1}); x.drag();
    x.document.hidden = true; x.emit('document', 'visibilitychange');
    assert.equal(x.value(), 5, 'Visibility cleanup must restore the gesture-start value');
    assert.equal(x.counts().commits, 0); assert.equal(x.captures.size, 0);
  });
  bug('W3C-N6', 'Length bounds remain canonical when editing in metres instead of millimetres', () => {
    const context = load(take('function numberOptions(', '\nfunction frameTargetRows'), {
      framePolygonCreaseType: () => false, FramePlants: {options: {}},
      FrameParameters: {options: (_, key) => key === 'module' ? {minimum: Number.MIN_VALUE} :
        {integer: true, minimum: 4, maximum: 200000}}
    });
    const options = context.numberOptions('gear', 'module');
    assert.equal(options.length, true);
    const x = binding(.01, options, 5);
    x.input.focus(); x.type('1e-5'); x.input.blur();
    assert.equal(x.value(), .01, '0.00001 m is the valid 0.01 mm module, not 10 mm');
    x.input.focus(); x.type('1e-6'); x.input.blur();
    assert.equal(x.value(), .001);
    x.input.focus(); x.type('0'); x.input.blur();
    assert.equal(x.value(), .001, 'zero must not create a degenerate module');
    const gear = binding(8, context.numberOptions('gear', 'teeth'));
    gear.input.focus(); gear.type('1003'); gear.input.blur();
    assert.equal(gear.value(), 1003);
    gear.input.focus(); gear.type('1e15'); gear.input.blur();
    assert.equal(gear.value(), 1003, 'a rejected edit must not clamp to the maximum allocation');
  });
  check('Display-unit controls only refresh labels; Rescale buttons send exact factors', async () => {
    const elements = new Map(), scaled = [], calls = [];
    const context = load(take("const units=['nm','µm','mm','cm','dm','m','km'];", '\n\nconst FRAME_FPS='), {
      displayUnitIndex: 2, numericSession: null,
      $: id => { if (!elements.has(id)) elements.set(id, {}); return elements.get(id); },
      window: {frameEngine: {rescaleScene: async factor => scaled.push(factor)}},
      renderAttributes: () => calls.push('attributes'), syncHUD: () => calls.push('hud'),
      fileOperationError: error => { throw error; }
    });
    elements.get('dP').onclick(); assert.equal(context.displayUnitIndex, 3);
    assert.equal(elements.get('dV').textContent, 'cm'); assert.deepEqual(scaled, []);
    elements.get('dM').onclick(); assert.equal(context.displayUnitIndex, 2);
    elements.get('rP').onclick(); elements.get('rM').onclick();
    assert.deepEqual(scaled, [10, .1]); assert.equal(calls.length, 4);
  });

  function rescaleFixture(selectedIds, customObjects = null, customLocals = null, customPivots = null) {
    const context = load(take('const FM=(()=>{', '\n    const CAMERA_RELATIVE_WGSL='));
    const FM = run(context, 'FM');
    const objects = customObjects || [
      {hash: 'a', parent: null}, {hash: 'b', parent: 'a'}, {hash: 'c', parent: null}
    ];
    const locals = customLocals || new Map(objects.map(o => [o.hash, FM.I()]));
    if (!customLocals) {
      locals.get('a').set([10, 20, 30], 12); locals.get('a')[4] = .25;
      locals.get('b').set([2, -3, 4], 12); locals.get('c').set([-10, 5, 3], 12);
    }
    const pivots = customPivots || new Map(objects.map(o => [o.hash, FM.translation([1, 2, 3])]));
    const writes = [], frozen = [], commits = [];
    const byHash = new Map(objects.map(o => [o.hash, o]));
    const structuralParent = hash => byHash.get(hash)?.parent ?? null;
    const txParent = hash => {
      const p = structuralParent(hash);
      return p && byHash.get(p)?.type !== 'cloner' ? p : null;
    };
    const world = hash => txParent(hash) ? FM.mul(world(txParent(hash)), locals.get(hash)) : locals.get(hash).slice();
    const before = () => ({worlds: new Map(objects.map(o => [o.hash, world(o.hash)]))});
    let pivotCalls = 0;
    const pivotCallHashes = [];
    Object.assign(context, {selected: new Set(selectedIds), scene: {meshes: []},
      editDrag: null, editFinishing: false, node: id => ({nativeHash: id}),
      FrameWasmCore: frameWasm,
      poseObjects: () => objects, frameNodeByHash: h => ({type: byHash.get(h)?.type || 'mesh', params: {}}),
      objectReference: () => null, snapshotFrames: before, freezePivots: roots => frozen.push(...roots),
      objectWorld: world, objectLocal: hash => locals.get(hash).slice(),
      objectPivot: hash => { pivotCalls++; pivotCallHashes.push(hash); return pivots.get(hash); }, transformParent: txParent,
      putFrame: (hash, field, matrix) => { assert.equal(field, 'matrix'); locals.set(hash, matrix); writes.push(hash); },
      syncPoseWorld: () => {}, syncReplicas: () => {}, objectBoundsUnion: () => ({}),
      commitFrames: snapshot => { commits.push(snapshot); return true; },
      notifyTransformUI: () => {}, draw: () => {}, selectionBox: {}}
    );
    run(context, take('async function rescaleScene(factor){', '\n    function autoPivot()'));
    return {context, FM, world, before: before(), locals, pivots, writes, frozen, commits,
      pivotCalls: () => pivotCalls, pivotCallHashes: () => pivotCallHashes.slice()};
  }
  check('Rescale selected roots acts about fixed pivots once and preserves descendant affine shape', async () => {
    const f = rescaleFixture(['a', 'b']);
    const a = Array.from(f.before.worlds.get('a')), localB = Array.from(f.locals.get('b'));
    const c = Array.from(f.before.worlds.get('c'));
    const pivot = f.context.objectWorld('a');
    const FM = f.FM, fixed = FM.point(pivot, [1, 2, 3]);
    await f.context.rescaleScene(10);
    assert.deepEqual(f.writes, ['a']); assert.deepEqual(f.frozen, ['a']); assert.equal(f.commits.length, 1);
    assert.deepEqual(Array.from(f.locals.get('b')), localB);
    assert.deepEqual(Array.from(f.world('c')), c);
    assert.deepEqual(Array.from(FM.point(f.world('a'), [1, 2, 3])), Array.from(fixed));
    assert.equal(f.world('a')[4], 2.5, 'Shear must be scaled, not decomposed away');
    await f.context.rescaleScene(.1);
    for (let i = 0; i < 16; i++) assert.ok(Math.abs(f.world('a')[i] - a[i]) <= 1e-12);
    assert.deepEqual([...f.context.selected], ['a', 'b']); assert.equal(f.commits.length, 2);
  });
  check('Empty-selection Rescale scales all roots about world zero and keeps selection empty', async () => {
    const f = rescaleFixture([]);
    await f.context.rescaleScene(10);
    assert.deepEqual(f.writes, ['a', 'c']); assert.equal(f.context.selected.size, 0);
    assert.equal(f.context.selectionBox, null); assert.equal(f.commits.length, 1);
    for (const hash of ['a', 'b', 'c']) {
      const before = f.before.worlds.get(hash), after = f.world(hash);
      for (const i of [0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14]) assert.equal(after[i], before[i] * 10);
    }
    await f.context.rescaleScene(.1); assert.equal(f.context.selected.size, 0);
    for (const hash of ['a', 'b', 'c']) for (let i = 0; i < 16; i++) {
      assert.ok(Math.abs(f.world(hash)[i] - f.before.worlds.get(hash)[i]) <= 1e-12);
    }
    for (const invalid of [0, -1, 1, NaN, Infinity]) await f.context.rescaleScene(invalid);
    assert.equal(f.commits.length, 2);
  });
  check('Rescale obeys Cloner transform boundaries, nested Cloners, shear, pivots and descendant overflow', async () => {
    const objs = [{hash: 'G', parent: null, type: 'group'}, {hash: 'C', parent: 'G', type: 'cloner'}, {hash: 'D', parent: 'C', type: 'mesh'}];
    const mk = () => {
      const FM = run(load(take('const FM=(()=>{', '\n    const CAMERA_RELATIVE_WGSL=')), 'FM');
      const locals = new Map([['G', FM.I()], ['C', FM.I()], ['D', FM.translation([50, 0, 0])]]);
      const pivots = new Map([['G', FM.I()], ['C', FM.I()], ['D', FM.I()]]);
      return {locals, pivots, FM};
    };
    for (const [sel, wantG, wantC, wantD, wantDX] of [
      [[], 10, 10, 10, 500], [['G'], 10, 10, 1, 50], [['C'], 1, 10, 1, 50], [['D'], 1, 1, 10, 50],
      [['G', 'C'], 10, 10, 1, 50], [['C', 'D'], 1, 10, 10, 50], [['G', 'D'], 10, 10, 10, 50], [['G', 'C', 'D'], 10, 10, 10, 50]
    ]) {
      const {locals, pivots} = mk();
      const f = rescaleFixture(sel, objs, locals, pivots);
      await f.context.rescaleScene(10);
      assert.equal(f.world('G')[0], wantG, `R sel=${sel} G`);
      assert.equal(f.world('C')[0], wantC, `R sel=${sel} C`);
      assert.equal(f.world('D')[0], wantD, `R sel=${sel} D`);
      assert.equal(f.world('D')[12], wantDX, `R sel=${sel} D.x`);
    }
    // Nested Cloners + mirrored/sheared G + nonzero pivot on D (R11 + R12)
    {
      const nObjs = [
        {hash: 'G', parent: null, type: 'group'}, {hash: 'C1', parent: 'G', type: 'cloner'},
        {hash: 'G2', parent: 'C1', type: 'group'}, {hash: 'C2', parent: 'G2', type: 'cloner'},
        {hash: 'D2', parent: 'C2', type: 'mesh'}, {hash: 'E2', parent: 'D2', type: 'mesh'}
      ];
      const {FM} = mk();
      const gMat = FM.I(); gMat[0] = -2; gMat[4] = 1; gMat[5] = 3; gMat.set([100, 200, 0], 12);
      const locals = new Map([['G', gMat], ['C1', FM.I()], ['G2', FM.I()], ['C2', FM.I()], ['D2', FM.translation([50, 0, 0])], ['E2', FM.I()]]);
      const pivots = new Map([['G', FM.I()], ['C1', FM.translation([3, 4, 0])], ['G2', FM.I()], ['C2', FM.I()], ['D2', FM.translation([10, -5, 2])], ['E2', FM.I()]]);
      const f = rescaleFixture(['G', 'G2', 'E2'], nObjs, locals, pivots);
      await f.context.rescaleScene(10);
      assert.deepEqual(f.writes.sort(), ['E2', 'G', 'G2']);
      assert.equal(f.world('G')[0], -20);
      assert.equal(f.world('G2')[0], 10);
      assert.equal(f.world('D2')[0], 1);
      assert.equal(f.world('E2')[0], 10);
    }
    // Invalid descendant overflow (R15a) & unselected huge parent (R15b) reject with 0 writes/commits
    {
      const {FM} = mk();
      const pObjs = [{hash: 'P', parent: null, type: 'group'}, {hash: 'K', parent: 'P', type: 'mesh'}];
      const pA = FM.I(); pA[0] = pA[5] = pA[10] = 1e155;
      const kA = FM.I(); kA[0] = kA[5] = kA[10] = 1e153;
      const fA = rescaleFixture(['P'], pObjs, new Map([['P', pA], ['K', kA]]), new Map([['P', FM.I()], ['K', FM.I()]]));
      await fA.context.rescaleScene(10);
      assert.equal(fA.writes.length, 0); assert.equal(fA.frozen.length, 0); assert.equal(fA.commits.length, 0);
      const pB = FM.I(); pB[0] = pB[5] = pB[10] = 1e308;
      const kB = FM.I(); kB[0] = kB[5] = kB[10] = 0.5;
      const fB = rescaleFixture(['K'], pObjs, new Map([['P', pB], ['K', kB]]), new Map([['P', FM.I()], ['K', FM.I()]]));
      await fB.context.rescaleScene(10);
      assert.equal(fB.writes.length, 0); assert.equal(fB.frozen.length, 0); assert.equal(fB.commits.length, 0);
      // R15c: unselected intermediate X between selected A and B must still expand unselected sibling Y (scale 1e153)
      const cObjs = [
        {hash: 'A', parent: null, type: 'group'},
        {hash: 'X', parent: 'A', type: 'group'},
        {hash: 'B', parent: 'X', type: 'group'},
        {hash: 'Y', parent: 'X', type: 'group'},
      ];
      const aM = FM.I(); aM[0] = 1e155;
      const yM = FM.I(); yM[0] = 1e153;
      const fC = rescaleFixture(['A', 'B'], cObjs,
        new Map([['A', aM], ['X', FM.I()], ['B', FM.I()], ['Y', yM]]),
        new Map(cObjs.map(o => [o.hash, FM.I()])));
      await fC.context.rescaleScene(10);
      assert.equal(fC.writes.length, 0); assert.equal(fC.frozen.length, 0); assert.equal(fC.commits.length, 0);
    }
    // Pivot lookup work: 0 objectPivot calls on whole-scene rescale; chosen.size only on selected leaf under deep groups
    {
      const {FM} = mk();
      const chainObjs = [
        {hash: 'G0', parent: null, type: 'group'},
        {hash: 'G1', parent: 'G0', type: 'group'},
        {hash: 'G2', parent: 'G1', type: 'group'},
        {hash: 'L', parent: 'G2', type: 'mesh'},
        {hash: 'U', parent: null, type: 'mesh'},
      ];
      const chainLocals = new Map(chainObjs.map(o => [o.hash, FM.I()]));
      const chainPivots = new Map(chainObjs.map(o => [o.hash, FM.I()]));
      const fAll = rescaleFixture([], chainObjs, chainLocals, chainPivots);
      await fAll.context.rescaleScene(10);
      assert.equal(fAll.pivotCalls(), 0, 'empty-selection rescale must not call objectPivot');
      const fLeaf = rescaleFixture(['L'], chainObjs, chainLocals, chainPivots);
      await fLeaf.context.rescaleScene(10);
      assert.deepEqual(fLeaf.pivotCallHashes(), ['L'], 'selected-leaf rescale must call objectPivot only for chosen owners');
    }
  });
  // END NUMERIC CHECKS
}

function affineChecks() {
  // BEGIN AFFINE CHECKS
  const fmSource = take('    const FM=', '\n    const CAMERA_RELATIVE_WGSL=');
  const FM = run(load(fmSource), 'FM');
  const near = (a, b, message = 'affine values agree', tolerance = 2e-9) => {
    assert.equal(a.length, b.length, message);
    for (let i = 0; i < a.length; i++) {
      assert.ok(Number.isFinite(a[i]) && Number.isFinite(b[i]) &&
        Math.abs(a[i] - b[i]) <= tolerance * Math.max(1, Math.abs(a[i]), Math.abs(b[i])),
      `${message}: [${i}] ${a[i]} versus ${b[i]}`);
    }
  };
  const orthonormal = matrix => {
    const axes = [0, 4, 8].map(i => Array.from(matrix.slice(i, i + 3)));
    for (let i = 0; i < 3; i++) for (let j = 0; j < 3; j++) {
      assert.ok(Math.abs(FM.dot(axes[i], axes[j]) - (i === j ? 1 : 0)) < 1e-9,
        `orthonormal basis: column ${i} dot ${j} = ${FM.dot(axes[i], axes[j])}`);
    }
    assert.ok(Math.abs(FM.determinant(matrix) - 1) < 1e-9, 'basis is a proper rotation');
  };
  let seed = 0x3caff1;
  const random = () => ((seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0) / 2 ** 32);
  const affine = (reflect = false) => {
    const scale = FM.I();
    for (let i = 0; i < 3; i++) scale[i * 5] = .25 + 4 * random();
    if (reflect) scale[0] *= -1;
    const skew = FM.I(); skew[4] = random() * 2 - 1;
    return FM.mul(FM.translation([random() * 200 - 100, random() * 20, -random() * 50]),
      FM.mul(FM.rotation([.3, .7, .2], random() * Math.PI * 2), FM.mul(skew, scale)));
  };
  check('Float64 matrix pack/unpack retains every authored scalar, including signed zero', () => {
    const value = affine(true); value[12] = -0; value[13] = 1e-20; value[14] = 1e15 + .125;
    const packed = FM.pack(value), decoded = FM.unpack(packed);
    assert.equal(packed.BYTES_PER_ELEMENT, 8);
    assert.equal(packed.length, 12);
    assert.ok(Array.from(value).every((v, i) => Object.is(v, decoded[i])));
  });
  check('128 finite sheared/reflected matrices invert and transform points without dropping shear', () => {
    for (let i = 0; i < 128; i++) {
      const m = affine(i % 2 === 0), inverse = FM.inv(m), point = [random(), random(), random()];
      near(FM.mul(inverse, m), FM.I());
      near(FM.point(inverse, FM.point(m, point)), point);
      const packed = FM.unpack(FM.pack(m));
      assert.deepEqual(Array.from(packed), Array.from(m));
    }
  });
  check('Polar basis stays orthonormal and retains affine stretch/reflection in 64 ordinary cases', () => {
    for (let i = 0; i < 64; i++) {
      const m = affine(i % 2 === 0), original = Array.from(m), rotation = FM.rigid(m);
      orthonormal(rotation);
      near(FM.mul(rotation, FM.mul(FM.inv(rotation), m)), m);
      assert.deepEqual(Array.from(m), original, 'basis extraction cannot mutate authored frame');
      assert.deepEqual(Array.from(rotation.slice(12, 15)), original.slice(12, 15));
    }
  });
  check('Singular affine inverse rejects before returning NaN/Inf', () => {
    const zero = FM.I(); zero[0] = 0;
    assert.throws(() => FM.inv(zero), /Singular transformation/);
    const invalid = FM.I(); invalid[5] = Infinity;
    assert.throws(() => FM.inv(invalid), /Singular transformation/);
  });
  bug('W3C-A2', 'Polar decomposition must return a unit basis for finite invertible anisotropy 1e12', () => {
    const matrix = FM.I(); matrix[0] = 1e-12;
    assert.ok(FM.determinant(matrix) > 0);
    orthonormal(FM.rigid(matrix));
  });

  // Locals, owner metadata and evaluated-world frames are adapters. Relative
  // composition, Cloner parent policy and nested Instance/pivot code are shipped.
  function relativeFixture() {
    const locals = new Map(), parents = new Map(), types = new Map(), pivots = new Map(), refs = new Map();
    const overrides = new Map(), constraints = new Map(), calls = [];
    const objects = [], nativeValue = (hash, field) => field === 'parent' ?
      (parents.get(hash) ? [parents.get(hash)] : undefined) :
      field === 'matrix' && locals.has(hash) ? FM.pack(locals.get(hash)) : undefined;
    const parent = hash => types.get(parents.get(hash)) === 'cloner' ? null : parents.get(hash);
    const world = hash => overrides.get(hash) || (parent(hash) ?
      FM.mul(world(parent(hash)), locals.get(hash)) : locals.get(hash)) || FM.I();
    const context = load(fmSource + line('    function objectLocal(') + line('    function transformParent(') +
      take('    function objectRelativeFrame(', '    function splineInFrame(') +
      take('    function splineOccurrenceInFrame(', '    function instanceCreationFrame('), {
      nativeValue, poseObjects: () => objects, poseRecordCache: {}, poseConstraints: constraints,
      frameNodeByHash: hash => ({type: types.get(hash)}),
      objectWorld: hash => { calls.push(hash); return world(hash); },
      objectPivot: hash => pivots.get(hash) || FM.I(), objectReference: ref => refs.get(ref)
    });
    const add = (hash, p = null, matrix = FM.I(), type = 'group') => {
      locals.set(hash, matrix); parents.set(hash, p); types.set(hash, type);
      objects.push({hash, parent: p, spline: {type}}); context.poseRecordCache = {};
      return hash;
    };
    return {locals, parents, types, pivots, refs, overrides, constraints, calls, add, world, context,
      relative: run(context, 'objectRelativeFrame'), occurrence: run(context, 'objectRelativeFrame'),
      occurrencePivot: run(context, 'splineOccurrencePivot')};
  }
  check('Relative frames match full affine world mapping on both sides of the LCA', () => {
    const f = relativeFixture();
    f.add('common', null, affine(true)); f.add('a', 'common', affine()); f.add('b', 'common', affine(true));
    f.add('source', 'a', affine()); f.add('target', 'b', affine());
    for (const [source, target] of [['source', 'target'], ['a', 'source'], ['source', 'a'],
      ['common', 'source'], ['source', null], [null, 'target'], ['source', 'source']]) {
      near(f.relative(source, target), FM.mul(FM.inv(f.world(target)), f.world(source)), `${source} -> ${target}`);
    }
  });
  check('Shared huge affine ancestors and their constraints cancel exactly, without world reads', () => {
    const f = relativeFixture();
    f.add('common'); f.add('left', 'common', FM.translation([.125, .25, .5]));
    f.add('right', 'common', FM.translation([.0625, -.5, .25]));
    const baseline = Array.from(f.relative('left', 'right'));
    for (let i = 0; i < 32; i++) {
      const root = affine(i % 2 === 0); root[12] = 1e15 + i;
      f.locals.set('common', root); f.constraints.set('common', {nativeHash: 'unrelated'});
      assert.deepEqual(Array.from(f.relative('left', 'right')), baseline);
    }
    assert.deepEqual(f.calls, [], 'a shared constrained ancestor cannot introduce world-rounding drift');
  });
  check('Unique Target/Camera paths use evaluated world frames; common Camera paths cancel', () => {
    for (const uniqueType of ['targetConstraint', 'render']) {
      const f = relativeFixture(); f.add('root'); f.add('left', 'root'); f.add('right', 'root');
      if (uniqueType === 'render') f.types.set('left', 'render'); else f.constraints.set('left', {});
      f.overrides.set('left', affine(true));
      near(f.relative('left', 'right'), FM.mul(FM.inv(f.world('right')), f.world('left')));
      assert.deepEqual(f.calls.sort(), ['left', 'right']);
      f.constraints.clear(); f.types.set('left', 'group'); f.types.set('root', 'render'); f.calls.length = 0;
      near(f.relative('left', 'right'), FM.I()); assert.deepEqual(f.calls, []);
    }
  });
  check('Cloner children remain independent authored-world links under the real parent policy', () => {
    const f = relativeFixture(); f.add('root', null, affine()); f.add('cloner', 'root', affine(), 'cloner');
    f.add('source', 'cloner', FM.translation([7, 8, 9])); f.add('target', 'root', affine());
    assert.equal(run(f.context, 'transformParent("source")'), null);
    near(f.relative('source', 'target'), FM.mul(FM.inv(f.world('target')), f.locals.get('source')));
  });
  check('Two nested Instances cancel each referenced pivot without losing affine shear', () => {
    const f = relativeFixture(); f.add('root'); f.add('family', 'root', affine());
    f.add('stock', 'root', affine(true)); f.add('source', 'family', affine());
    f.add('target', 'root', affine()); f.add('outer', 'target', affine(), 'instance');
    f.add('inner', 'stock', affine(true), 'instance');
    f.pivots.set('family', FM.translation([3, -2, 1])); f.pivots.set('stock', FM.translation([-4, 5, 6]));
    f.pivots.set('source', FM.translation([.1, .2, .3]));
    f.refs.set('familyRef', {nativeHash: 'family'}); f.refs.set('stockRef', {nativeHash: 'stock'});
    const chain = [{nativeHash: 'outer', params: {object: 'stockRef'}},
      {nativeHash: 'inner', params: {object: 'familyRef'}}];
    let expected = f.world('source');
    for (let i = chain.length - 1; i >= 0; i--) {
      const item = chain[i], ref = f.refs.get(item.params.object).nativeHash;
      expected = FM.mul(FM.mul(f.world(item.nativeHash), FM.inv(FM.mul(f.world(ref), f.pivots.get(ref)))), expected);
    }
    expected = FM.mul(FM.inv(f.world('target')), expected);
    near(f.occurrence('source', 'target', chain), expected);
    near(f.occurrencePivot('source', 'target', chain), FM.rigid(FM.mul(expected, f.pivots.get('source'))));
    assert.throws(() => f.occurrence('source', 'target', [{nativeHash: 'outer', params: {object: 'absent'}}]),
      /Instance source is missing/);
  });

  function pivotFixture() {
    const records = new Map(), objects = [], nodes = new Map(), events = [];
    const env = {scene: {records, meshes: []}, poseRecordCache: null, poseWorlds: new Map(),
      poseConstraints: new Map(), objectSelection: [], splineDisplays: new Map(), splineLoadBatch: false,
      splineLoadFinalizing: false, poseEpoch: 0, selectionScope: 'objects', selectionBox: null,
      componentPivot: null, displayUnitIndex: 0, rescaleUnitIndex: 0,
      cameraNavigationRevisions: new Map(), metaUndo: [], metaRedo: ['existing-redo'],
      frameWasm, FrameWasmCore: frameWasm, pivotEditing: false,
      FrameHash: {address: (h, f) => `${h}:${f}`, T: {float64: 1, ids: 2}},
      FrameSpline: {K: () => ({primitivePivot: () => null})},
      frameNodeByHash: h => nodes.get(h), frameLoadNodes: () => null,
      nativeObjects: () => objects, nativePut: (map, h, field, type, value) => map.set(`${h}:${field}`, {value}),
      localMeshBox: m => ({min: m.min, max: m.max}), pluginHelper: () => null,
      nodeBounds: () => ({center: [0, 0, 0]}), objectOccurrenceTransform: () => null,
      transformPoseScope: () => null, objectBoundsUnion: () => null,
      notifyTransformUI: () => events.push('notify'), notifyProgramTransform() {}, retainObjectPose: () => false, draw() {},
      measureMetadataBytes: () => 256,
      commitHostMetadataLease: (kind, action) => { env.metaRedo.length = 0; env.metaUndo.push(action); return env.metaUndo.length; },
      releaseMetadataAction() {}, reportUndo() {}, syncReplicas: () => false,
      document: {getElementById: () => ({textContent: ''})}, units: ['mm'],
      window: {dispatchEvent() {}}, CustomEvent: class { constructor(type, options) { this.type = type; this.detail = options?.detail; } }
    };
    const context = load(fmSource + take('    function nativeValue(', '    function poseSplineLoadMesh(') +
      line('    function objectDescendants(') + line('    function selectedRoots(') +
      take('function frameSelectionRoots(', 'function treeOrder(') +
      take('    function objectPivot(', '    function selectionFrame(') +
      take('    function freezeObjectFrames(', '    function poseRay(') +
      '\nfunction syncPoseWorld(){poseWorlds.clear();poseEpoch++;}', env);
    const add = (hash, type = 'mesh', parent = null, matrix = null, bounds = null) => {
      nodes.set(hash, {nativeHash: hash, type, params: {}});
      objects.push({hash, parent, spline: {type}}); context.poseRecordCache = null;
      if (parent) records.set(`${hash}:parent`, {value: [parent]});
      if (matrix) records.set(`${hash}:matrix`, {value: FM.pack(matrix)});
      if (bounds) context.scene.meshes.push({hashId: hash, min: [...bounds[0]], max: [...bounds[1]]});
      return hash;
    };
    return {context, records, objects, nodes, events, add,
      api: run(context, '({objectPivot,freezePivots,freezeAncestorPivots,objectWorld,objectLocal,' +
        'objectTransformSnapshot,snapshotFrames,applyObjectDelta,commitFrames,restoreFrames,selectedRoots,putFrame})')};
  }
  check('Polygon default pivot uses its own local geometry; Group/Target retain origin', () => {
    const f = pivotFixture(); f.add('parent', 'mesh', null, FM.translation([100, 0, 0]), [[1, 2, 3], [5, 6, 7]]);
    f.add('descendant', 'mesh', 'parent', null, [[1000, 2000, 3000], [5000, 6000, 7000]]);
    near(f.api.objectPivot('parent').slice(12, 15), [3, 4, 5]);
    for (const type of ['group', 'target', 'instance', 'cloner', 'symmetry']) {
      f.add(type, type, null, null, [[10, 20, 30], [40, 50, 60]]);
      near(f.api.objectPivot(type), FM.I());
    }
  });
  check('Extrude defaults to generated local minimum, empty output to origin, explicit pivot wins', () => {
    const f = pivotFixture(); f.add('extrude', 'extrude', null, null, [[-7, 2, 9], [10, 20, 30]]);
    near(f.api.objectPivot('extrude').slice(12, 15), [-7, 2, 9]);
    f.api.putFrame('extrude', 'pivot', FM.translation([40, 50, 60]));
    near(f.api.objectPivot('extrude').slice(12, 15), [40, 50, 60]);
    f.add('empty', 'extrude'); near(f.api.objectPivot('empty'), FM.I());
  });
  check('Geometry-dependent ancestor pivot freezes before child geometry changes, once only', () => {
    const f = pivotFixture(); f.add('group', 'group');
    f.add('parent', 'extrude', 'group', null, [[-4, 2, 3], [6, 7, 8]]); f.add('child', 'spline', 'parent');
    f.api.freezeAncestorPivots(['child']);
    assert.ok(f.records.has('parent:pivot')); assert.ok(!f.records.has('group:pivot'));
    f.context.scene.meshes[0].min[0] = -99;
    f.api.freezeAncestorPivots(['child']);
    near(f.api.objectPivot('parent').slice(12, 15), [-4, 2, 3]);
  });
  check('Loading and finalizing do not freeze incomplete default ancestor pivots', () => {
    for (const flag of ['splineLoadBatch', 'splineLoadFinalizing']) {
      const f = pivotFixture(); f.add('parent', 'extrude', null, null, [[-4, 2, 3], [6, 7, 8]]);
      f.add('child', 'spline', 'parent'); f.context[flag] = true;
      f.api.freezeAncestorPivots(['child']); assert.ok(!f.records.has('parent:pivot'));
    }
  });
  check('Parent plus child selection applies world delta once and retains descendant shear', () => {
    const f = pivotFixture(), root = affine(true), child = affine();
    const P = '1'.repeat(32), C = '2'.repeat(32);
    f.add(P, 'group', null, root); f.add(C, 'mesh', P, child, [[0, 0, 0], [1, 2, 3]]);
    f.context.objectSelection = [P, C];
    assert.deepEqual(Array.from(f.api.selectedRoots()), [P]);
    const before = f.api.objectTransformSnapshot([P]), delta = FM.mul(FM.translation([5, 7, 9]), FM.rotation([1, 2, 3], .37));
    f.api.applyObjectDelta(delta, before, [P], false);
    near(f.api.objectWorld(P), FM.mul(delta, root));
    near(f.api.objectWorld(C), FM.mul(delta, FM.mul(root, child)));
    assert.deepEqual(Array.from(f.api.objectLocal(C)), Array.from(child));
    assert.equal(f.api.commitFrames(before), true); assert.equal(f.context.metaUndo.length, 1);
    assert.ok(f.context.metaUndo[0].transformBatch instanceof Uint8Array);
    assert.deepEqual(Array.from(f.context.metaRedo), []);
  });
  check('Pivot editing moves neither world frame nor mesh bounds, and cancel restores absence of pivot', () => {
    const f = pivotFixture(), matrix = affine(true);
    f.add('mesh', 'mesh', null, matrix, [[1, 2, 3], [5, 6, 7]]);
    const before = f.api.snapshotFrames(), bounds = plain(f.context.scene.meshes);
    f.api.applyObjectDelta(FM.translation([5, -7, 11]), before, ['mesh'], true);
    assert.deepEqual(Array.from(f.api.objectWorld('mesh')), Array.from(matrix));
    assert.deepEqual(plain(f.context.scene.meshes), bounds);
    near(FM.point(FM.mul(matrix, f.api.objectPivot('mesh')), [0, 0, 0]),
      FM.add(FM.point(matrix, [3, 4, 5]), [5, -7, 11]));
    f.api.restoreFrames(before, false);
    assert.ok(!f.records.has('mesh:pivot'));
    assert.equal(f.context.metaUndo.length, 0);
    assert.deepEqual(Array.from(f.context.metaRedo), ['existing-redo']);
  });
  function quantizedGestureFixture() {
    const f = pivotFixture(); f.add('mesh', 'mesh', null, null, [[1, 2, 3], [5, 6, 7]]);
    const gesture = {id: 1, scope: 'objects', kind: 'move', roots: ['mesh'],
      before: f.api.snapshotFrames(), frame: FM.translation([3, 4, 5]),
      pivot: [3, 4, 5], hit: [3, 4, 5], normal: [0, 0, 1], axes: [[1, 0, 0]],
      camera: [], startX: 0, startY: 0, moved: false, ctrl: false, editPivot: false};
    Object.assign(f.context, {gizmoSession: gesture, gizmoRAF: 0, pivotKey: null,
      quantize: true, snapping: false, captureCamera: () => [], restoreCamera() {},
      pointerWorld: () => [3.1, 4, 5], quantStepForView: () => 1,
      pathTracerPreemptForInput() {}, deferHoverMaps() {}, releaseSnapTargets() {}, renderer: null,
      releaseEvent: {pointerId: 1, clientX: 8, clientY: 0}, gesture});
    run(f.context, take('    function constrainMove(', '    function gizmoPointerDown(') +
      take('    async function completeGizmo(', '    function bindViewGizmo('));
    return f;
  }
  check('Cancelled quantized object gesture restores implicit pivot and preserves Redo', async () => {
    const f = quantizedGestureFixture();
    run(f.context, 'applyGizmoEvent(gesture,releaseEvent)');
    near(f.context.gesture.delta, FM.I());
    await run(f.context, 'completeGizmo(gesture,releaseEvent,true)');
    assert.ok(!f.records.has('mesh:pivot'));
    assert.equal(f.context.metaUndo.length, 0);
    assert.deepEqual(Array.from(f.context.metaRedo), ['existing-redo']);
  });
  bug('W3C-A1', 'Completed quantized identity gesture must not author a pivot, add Undo or erase Redo', async () => {
    const f = quantizedGestureFixture();
    await run(f.context, 'completeGizmo(gesture,releaseEvent,false)');
    assert.equal(f.context.gesture.moved, true, '8px pointer travel crosses the gesture threshold');
    near(f.context.gesture.delta, FM.I(), '0.1 world units round to zero at a grid step of 1');
    assert.deepEqual({undo: f.context.metaUndo.length, redo: Array.from(f.context.metaRedo),
      wrotePivot: f.records.has('mesh:pivot')},
    {undo: 0, redo: ['existing-redo'], wrotePivot: false});
  });
  check('Batch reparent loop preserves full world frames when new parent and child both move', () => {
    const f = pivotFixture(); f.add('a', 'group', null, affine(true)); f.add('b', 'group', null, affine());
    f.add('p', 'group', 'a', affine()); f.add('c', 'mesh', 'a', affine(true));
    const worlds = new Map(['a', 'b', 'p', 'c'].map(h => [h, f.api.objectWorld(h)]));
    f.records.set('p:parent', {value: ['b']}); f.records.set('c:parent', {value: ['p']});
    f.objects.find(o => o.hash === 'p').parent = 'b'; f.objects.find(o => o.hash === 'c').parent = 'p';
    f.context.poseRecordCache = null; f.context.poseWorlds.clear();
    f.context.moved = [f.objects.find(o => o.hash === 'c'), f.objects.find(o => o.hash === 'p')];
    f.context.byHash = new Map(f.objects.map(o => [o.hash, o])); f.context.worlds = worlds;
    run(f.context, take('        const depth=o=>{let p=o.parent;', '\n        syncPoseWorld();if(before)'));
    f.context.poseWorlds.clear(); near(f.api.objectWorld('p'), worlds.get('p')); near(f.api.objectWorld('c'), worlds.get('c'));
    assert.deepEqual(Array.from(f.context.moved, o => o.hash), ['p', 'c']);
  });
  check('Perspective creation compensates its authored plane in ordinary pivot metadata', () => {
    const rotation = FM.rotation([.3, .7, .4], .71), saved = [1, 2, 3], restored = [];
    const context = load(fmSource + take('    function splinePlacement(', '    function splinePlanePoint('), {
      FrameWasmCore: frameWasm, activeView: 0, viewIndex: 0, frameViewKind: index => index === 100 ? 0 : index,
      captureCamera: () => saved.slice(), restoreCamera: value => restored.push([...value]),
      inverseView: vector => FM.point(rotation, vector, 0)
    });
    for (const activeView of [0, 100]) for (const drawingPlane of [false, true]) {
      context.activeView = activeView; context.drawingPlane = drawingPlane;
      const result = run(context, 'splinePlacement(drawingPlane)');
      near(FM.mul(FM.unpack(result.frame), FM.unpack(result.pivot)), FM.I());
    }
    for (const activeView of [1, 2, 3]) {
      context.activeView = activeView;
      near(FM.unpack(run(context, 'splinePlacement().pivot')), FM.I());
    }
    assert.ok(restored.length > 0); assert.ok(restored.every(camera => JSON.stringify(camera) === JSON.stringify(saved)));
  });
  check('Surface/cage publication freezes ancestors before replacing their geometry', () => {
    for (const [name, publication] of [
      ['installSplineSurface', 'uploadAndCompute('],
      ['installFastPatch', 'compileFastPatchTopology('],
      ['setSplineDisplay', 'splineDisplays']
    ]) {
      const body = extractFunction(html, name);
      assert.ok(hasCode(body, 'freezeAncestorPivots('), `${name} freezes ancestor pivots`);
      const publish = findCode(body, publication, body.indexOf('{'));
      const freeze = findCode(body, 'freezeAncestorPivots(');
      assert.ok(!publish || (freeze && freeze.start < publish.start), `${name} freezes before publication`);
    }
  });
  // END AFFINE CHECKS
}

function historyChecks() {
  // BEGIN HISTORY CHECKS
  const MiB = 1024 * 1024;
  const budgetSource = html.slice(html.indexOf('const frameHistoryBudget = '), html.indexOf('window.frameUIUndoBytes='));
  assert.ok(budgetSource.includes('uiSlot'), 'Adaptive history budget declaration exists');
  const historyBudget = (deviceMemory, jsHeapSizeLimit) => vm.runInNewContext(budgetSource + ';frameHistoryBudget',
    {navigator: {deviceMemory}, performance: {memory: jsHeapSizeLimit === undefined ? undefined : {jsHeapSizeLimit}}});
  const desktop = historyBudget(undefined, undefined);
  const budgetExpression = extractValue(html, 'RAM_UNDO_LIMIT=');
  assert.ok(budgetExpression, 'History budget declaration exists');
  const budget = vm.runInNewContext(budgetExpression, {frameHistoryBudget: desktop});
  const no = () => {};
  const retireMetadata = line('    const morphStates=') + line('function releaseMorphState(') + line('    function releaseMetadataAction(');
  async function uiFixture() {
    const frameWasm = await freshBrowserCore();
    // The existing fixture executes the actual binary HASH codec, snapshot,
    // checkpoint, restore and session-driven lease helpers; only DOM/native transports are inert.
    const e = textureHistoryFixture(html);
    const sess = frameWasm.editorSession();
    frameWasm.editorSessionHistory(sess,0, {
      totalLimit: desktop.bytes, uiLimit: desktop.uiBytes, uiSlot: desktop.uiSlot,
      hysteresisDenom: 0, exactHostLeaseBytes: true
    });
    const leases = e.frameHostLeases;
    Object.assign(e, {frameWasm, FrameWasmCore: frameWasm, stagedGpuRecord: null, activeGpuLeaseId: 0,
      undoBytes: 0, undoReservedBytes: 0, RAM_UNDO_LIMIT: budget, frameHistoryBudget: desktop,
      disposed: [], collected: 0, frames: [], evaluations: [], frameLastHistorySerial: 0});
    e.FramePluginRecords.bytes = () => 0;
    e.FramePluginRecords.collect = () => e.collected++;
    e.disposeMesh = mesh => e.disposed.push(mesh);
    e.discardRecord = record => { record.discarded = true; };
    e.window.frameEngine.uiFrames = () => structuredClone(e.frames);
    e.window.frameEngine.restoreUIFrames = values => {
      for (const row of values || []) {
        const index = e.frames.findIndex(f => f.hash === row.hash);
        if (index >= 0) e.frames[index] = structuredClone(row);
      }
    };
    e.window.frameEngine.undoReservedBytesValue = () => e.undoReservedBytes;
    e.frameEvaluateAnimation = frame => e.evaluations.push(frame);
    run(e, retireMetadata +
      take('    let replayingHistoryGroup=', '    function prepareObjectCopyArchive(') +
      line('    function releaseRedo('));
    e.window.frameEngine.releaseHostLeases = ids => e.releaseHostLeases(ids);
    e.frameApplySessionEvictions = evicted => {
      if (!evicted?.length) return;
      e.releaseHostLeases(evicted);
      e.FramePluginRecords.collect();
    };
    e.frameSessionHistory = (op, opts) => {
      const res = frameWasm.editorSessionHistory(sess, op, opts);
      e.frameApplySessionEvictions(res.evicted);
      if (op === 2) e.frameLastHistorySerial = res.lastSerial;
      else if (op === 3 && res.leaseId) e.frameLastHistorySerial = res.leaseId;
      return res;
    };
    e.window.frameUIUndoBytes = () => e.frameRetainedUiBytes() + e.FramePluginRecords.bytes();
    e.frameTrimHistory = transfer => {
      const actualUi = e.frameRetainedUiBytes(), pluginBytes = e.FramePluginRecords.bytes();
      const extBytes = Math.max(pluginBytes, (e.window.frameUIUndoBytes?.() ?? 0) - actualUi);
      const reservedBytes = e.undoReservedBytes;
      const st = e.frameSessionHistory(2);
      const keepUndo = transfer && !transfer.back ? 1 : 0;
      const keepRedo = transfer?.back ? Math.max(1, st?.keepRedoUiEntryCount || 0) : 0;
      e.frameSessionHistory(10, {keepUndo, keepRedo, externalBytes: extBytes, reservedBytes});
    };
    e.reportUndo = (pending = []) => e.syncHistoryBudget(pending);
    e.branchRows = bk => e.frameSessionHistory(22, {branchKind: bk}).rows;
    e.uiIds = bk => e.branchRows(bk).filter(r => r.kind === 1).map(r => r.leaseId);
    e.metaLeases = bk => e.branchRows(bk).filter(r => r.kind >= 2 && r.kind <= 4).map(r => leases.get(r.leaseId)?.metadata).filter(Boolean);
    e.sess = sess;
    return e;
  }
  check('History budget adapts to device memory: 1 GiB desktop, 512 MiB mid, 256 MiB low', () => {
    assert.deepEqual({...desktop}, {bytes: 1024 * MiB, uiBytes: 256 * MiB, uiSlot: 192});
    assert.deepEqual({...historyBudget(8, 4096 * MiB)}, {...desktop});
    assert.deepEqual({...historyBudget(4, undefined)}, {bytes: 512 * MiB, uiBytes: 128 * MiB, uiSlot: 192});
    assert.deepEqual({...historyBudget(undefined, 1536 * MiB)}, {bytes: 512 * MiB, uiBytes: 128 * MiB, uiSlot: 192});
    assert.deepEqual({...historyBudget(2, 4096 * MiB)}, {bytes: 256 * MiB, uiBytes: 64 * MiB, uiSlot: 192});
    assert.deepEqual({...historyBudget(8, 768 * MiB)}, {bytes: 256 * MiB, uiBytes: 64 * MiB, uiSlot: 192});
  });
  check('History constants follow the budget overall, for UI snapshots and metadata actions', async () => {
    assert.equal(budget, desktop.bytes);
    const e = await uiFixture();
    const pushUi = byteLength => {
      const sz = byteLength + desktop.uiSlot;
      const id = e.frameSessionHistory(3, {kind: 1, approxBytes: sz, uiBytes: sz, flags: 2, label: 'UI'}).leaseId;
      if (id) e.frameHostLeases.set(id, {id, kind: 1, uiSnapshot: {byteLength}, bytes: sz, uiBytes: sz});
      e.frameTrimHistory();
      return id;
    };
    const a = pushUi(128 * MiB - desktop.uiSlot), b = pushUi(128 * MiB - desktop.uiSlot);
    assert.equal(e.uiIds(1).length, 2, 'The exact UI snapshot boundary remains usable');
    const last = pushUi(1);
    assert.deepEqual(e.uiIds(1), [b, last]);
    assert.ok(a > 0);
    for (let i = 0; i < 1501; i++) {
      const action = {before: {x: i}};
      const bytes = e.measureMetadataBytes(action);
      e.commitHostMetadataLease(2, action, bytes, 'Transform');
      e.syncHistoryBudget();
    }
    assert.equal(e.metaLeases(1).length, 1501);
    assert.deepEqual(e.uiIds(1), [b, last]);
    assert.equal(e.frameSessionHistory(2).undoDepth, 1503);
    assert.ok(e.undoBytes > 1501 * 256);
  });
  check('Deep metadata charges nested rows and each shared buffer exactly once', async () => {
    const e = await uiFixture();
    let payload = run(e, '(() => {const data=new Uint8Array(30000); return {a:data,b:data.subarray(2),c:new Map([[data,new Set([data])]])};})()');
    const data = payload.a;
    const action = {before: payload};
    const b1 = e.measureMetadataBytes(action);
    e.commitHostMetadataLease(2, action, b1, 'Transform');
    const first = e.undoBytes;
    assert.ok(first >= data.byteLength && first < data.byteLength + 1024);
    for (let i = 0; i < 50000; i++) payload = {p: payload};
    action.before = payload;
    e.syncHistoryBudget([action]);
    assert.equal(e.undoBytes, first + 50000 * 66);
    e.releaseMetadataAction(action);
    assert.equal(e.undoBytes, 0);
  });
  check('UI trimming counts Redo snapshots, plugin leases and pending GPU reservations', async () => {
    const e = await uiFixture(), s = budget / (256 * MiB);
    e.undoBytes = 200 * s * MiB;
    e.undoReservedBytes = 16 * s * MiB;
    e.FramePluginRecords.bytes = () => 8 * s * MiB;
    const pushUi = byteLength => {
      const sz = byteLength + desktop.uiSlot;
      const id = e.frameSessionHistory(3, {kind: 1, approxBytes: sz, uiBytes: sz, flags: 2, label: 'UI'}).leaseId;
      e.frameHostLeases.set(id, {id, kind: 1, uiSnapshot: {byteLength}, bytes: sz, uiBytes: sz});
      return id;
    };
    // Seed 200*s MiB metadata plus 3 UI entries (one moved to Redo) -> over budget by 24*s MiB -> retires oldest UI
    const mId = e.frameSessionHistory(3, {kind: 2, approxBytes: 200 * s * MiB, uiBytes: 0, flags: 2, label: 'Transform'}).leaseId;
    e.frameHostLeases.set(mId, {id: mId, kind: 2, metadata: {metadataBytes: 200 * s * MiB}, bytes: 200 * s * MiB, uiBytes: 0});
    const a = pushUi(24 * s * MiB - desktop.uiSlot);
    const b = pushUi(16 * s * MiB - desktop.uiSlot);
    const c = pushUi(16 * s * MiB - desktop.uiSlot);
    // Transfer c to Redo
    let st = e.frameSessionHistory(12, {isUndo: true});
    while (st.kind === 2) st = e.frameSessionHistory(13, {hostOk: true});
    // Evict a by setting external+reserved and trimming
    e.frameSessionHistory(5, {fromUndo: true, leaseId: mId});
    e.undoBytes = 200 * s * MiB;
    // Account the 200*s MiB as reserved/non-evictable host bytes alongside the 16*s MiB GPU reservation
    e.undoReservedBytes = 216 * s * MiB;
    e.frameTrimHistory();
    assert.deepEqual(e.uiIds(1), [b]);
    assert.deepEqual(e.uiIds(0), [c]);
    assert.equal(e.window.frameUIUndoBytes(), 40 * s * MiB);
    assert.equal(e.undoReservedBytes + e.window.frameUIUndoBytes(), budget);
    assert.ok(a > 0);
  });
  check('UI byte pressure retires a whole mixed entry and keeps newer steps', async () => {
    const e = await uiFixture();
    e.frameSessionHistory(17, {calls: 4, extraReserve: 0});
    const a = e.frameSessionHistory(3, {kind: 1, approxBytes: desktop.uiBytes, uiBytes: desktop.uiBytes, flags: 2, label: 'UI'}).leaseId;
    const b = e.frameSessionHistory(3, {kind: 3, approxBytes: 32, uiBytes: 0, flags: 2, label: 'Position'}).leaseId;
    const c = e.frameSessionHistory(3, {kind: 5, approxBytes: 64, uiBytes: 0, flags: 2, label: 'Geometry'}).leaseId;
    const d = e.frameSessionHistory(3, {kind: 5, approxBytes: 0, uiBytes: 0, flags: 3, label: 'Geometry'}).leaseId;
    e.frameSessionHistory(18);
    const archived = {sequence: c, bytes: 64, ram: [{}]}, gpu = {sequence: d};
    const newer = {metadataBytes: 8};
    e.frameHostLeases.set(a, {id: a, kind: 1, uiSnapshot: {byteLength: desktop.uiBytes - desktop.uiSlot}, bytes: desktop.uiBytes, uiBytes: desktop.uiBytes});
    e.frameHostLeases.set(b, {id: b, kind: 3, metadata: {sequence: b, metadataBytes: 32}, bytes: 32, uiBytes: 0});
    e.frameHostLeases.set(c, {id: c, kind: 5, geometry: archived, bytes: 64, uiBytes: 0});
    e.frameHostLeases.set(d, {id: d, kind: 5, geometry: gpu, bytes: 0, uiBytes: 0});
    e.activeGpuLeaseId = d;
    e.undoBytes = 104;
    const nextSz = desktop.uiSlot + 1;
    const next = e.frameSessionHistory(3, {kind: 1, approxBytes: nextSz, uiBytes: nextSz, flags: 2, label: 'UI'}).leaseId;
    e.frameHostLeases.set(next, {id: next, kind: 1, uiSnapshot: {byteLength: 1}, bytes: nextSz, uiBytes: nextSz});
    const last = e.frameSessionHistory(3, {kind: 2, approxBytes: 8, uiBytes: 0, flags: 2, label: 'Transform'}).leaseId;
    newer.sequence = last;
    e.frameHostLeases.set(last, {id: last, kind: 2, metadata: newer, bytes: 8, uiBytes: 0});
    e.frameTrimHistory();
    assert.deepEqual(e.uiIds(1), [next]);
    assert.equal(e.frameSessionHistory(2).undoDepth, 2);
    assert.deepEqual(e.metaLeases(1), [newer]);
    assert.equal(e.frameHostLeases.has(c), false);
    assert.equal(archived.discarded, true);
    assert.equal(gpu.discarded, true);
    assert.equal(e.undoBytes, 8);
    assert.equal(e.window.frameUIUndoBytes(), desktop.uiSlot + 1);
  });
  check('Redo eviction releases both metadata and archived geometry charges exactly once', async () => {
    const e = await uiFixture();
    const firstSz = desktop.uiSlot + 1;
    const first = e.frameSessionHistory(3, {kind: 1, approxBytes: firstSz, uiBytes: firstSz, flags: 2, label: 'UI'}).leaseId;
    e.frameHostLeases.set(first, {id: first, kind: 1, uiSnapshot: {byteLength: 1}, bytes: firstSz, uiBytes: firstSz});
    e.frameSessionHistory(17, {calls: 2, extraReserve: 0});
    const geo = e.frameSessionHistory(3, {kind: 5, approxBytes: 544, uiBytes: 0, flags: 2, label: 'Geometry'}).leaseId;
    const lastSz = desktop.uiBytes - firstSz;
    const last = e.frameSessionHistory(3, {kind: 1, approxBytes: lastSz, uiBytes: lastSz, flags: 2, label: 'UI'}).leaseId;
    e.frameSessionHistory(18);
    const geometry = {bytes: 512, ram: [{}]}, action = {sequence: geo, metadataBytes: 32};
    e.frameHostLeases.set(geo, {id: geo, kind: 5, metadata: action, geometry, bytes: 544, uiBytes: 0});
    e.frameHostLeases.set(last, {id: last, kind: 1, uiSnapshot: {byteLength: lastSz - desktop.uiSlot}, bytes: lastSz, uiBytes: lastSz});
    e.undoBytes = 544;
    for (let i = 0; i < 2; i++) {
      let st = e.frameSessionHistory(12, {isUndo: true});
      while (st.kind === 2) st = e.frameSessionHistory(13, {hostOk: true});
    }
    e.FramePluginRecords.bytes = () => 1;
    e.frameTrimHistory();
    assert.deepEqual(e.uiIds(0), [first]);
    assert.equal(e.frameSessionHistory(2).redoDepth, 1);
    assert.equal(e.frameHostLeases.has(geo), false);
    assert.equal(geometry.discarded, true);
    assert.equal(action.metadataBytes, 0);
    assert.equal(e.undoBytes, 0);
  });
  check('UI reservation evicts old geometry first and releases the retired RAM reference', async () => {
    const s = budget / (256 * MiB), e = await uiFixture(), old = {bytes: 32 * s * MiB, ram: [{}]};
    const oldId = e.frameSessionHistory(3, {kind: 5, approxBytes: 32 * s * MiB, uiBytes: 0, flags: 2, label: 'Geometry'}).leaseId;
    e.frameHostLeases.set(oldId, {id: oldId, kind: 5, geometry: old, bytes: 32 * s * MiB, uiBytes: 0});
    e.undoBytes = 240 * s * MiB;
    e.undoReservedBytes = 216 * s * MiB; // 208 MiB other + 8 MiB reserved
    const ok = e.reserveArchiveBytes(16 * s * MiB);
    assert.equal(ok, true);
    assert.equal(e.undoBytes, 208 * s * MiB);
    assert.equal(e.frameHostLeases.has(oldId), false);
    assert.equal(old.discarded, true);
  });
  check('Native metadata retirement releases archives and only detached held meshes', async () => {
    const e = await uiFixture(), live = {hashId:'A'}, detached = {hashId:'B'}, replaced = {hashId:'A'};
    e.scene.meshes = [live]; e.undoBytes = 48;
    const states = run(e, 'morphStates'), released = [];
    e.releaseGPU = item => released.push(item);
    for (const mesh of [live, detached]) states.set(mesh.hashId, {mesh, buffers:[mesh.hashId]});
    const action = {archive: [{}], archiveBytes: 48, held: [live, detached, replaced]};
    e.releaseMetadataAction(action);
    assert.equal(e.undoBytes, 0);
    assert.equal(action.archive, null); assert.equal(action.held, null);
    assert.deepEqual(e.disposed, [detached, replaced]);
    assert.deepEqual([...states.keys()], ['A']);
    e.releaseMetadataAction(action);
    assert.deepEqual(released, ['B']);
    assert.equal(e.undoBytes, 0, 'Idempotent retirement does not underflow accounting');
  });
  bug('W3C-H3', 'RAM admission must charge retained affine TransformBatch history payloads', async () => {
    const e = await uiFixture(), owner = e.object(1, 0);
    run(e, take('    const FM=', '\n    const CAMERA_RELATIVE_WGSL=') +
      line('    function snapshotFrames(') + line('    function commitFrames('));
    const FM = run(e, 'FM');
    Object.assign(e, {poseRecordCache: null, cameraNavigationRevisions: new Map(), liveBatchOverridden: new Set(),
      componentPivot: null, displayUnitIndex: 2, rescaleUnitIndex: 2, notifyTransformUI: no, notifyProgramTransform: no,
      poseObjects: () => [{hash: owner.nativeHash, parent: null}],
      objectWorld: hash => FM.unpack(e.nativeValue(hash, 'matrix'))});
    const address = e.FrameHash.address(owner.nativeHash, 'matrix');
    e.scene.records.set(address, {value: FM.pack(FM.I())});
    const before = e.snapshotFrames();
    e.scene.records.get(address).value[9] = 4;
    assert.equal(e.commitFrames(before), true);
    const action = e.metaLeases(1)[0];
    assert.ok(action.transformBatch instanceof Uint8Array && action.transformBatch.byteLength > 0,
      'Transform commits store immutable compact FTB\\x01 binary batches instead of whole-scene snapshots');
    assert.equal(action.before, undefined);
    assert.equal(action.after, undefined);
    const typedBytes = action.transformBatch.byteLength;
    assert.ok(e.frameSessionHistory(2).historyBytes >= typedBytes && e.undoBytes >= typedBytes,
      'W3C-H3: retained affine metadata consumes RAM in SceneStore');
  });
  check('A UI edit clears both Redo branches and releases their retained geometry', async () => {
    const e = await uiFixture(); e.object(1, 0).name = 'before';
    e.commit(() => { e.nodes[0].name = 'one'; });
    const record = {bytes: 24, ram: [{}]};
    const gId = e.frameSessionHistory(3, {kind: 5, approxBytes: 24, uiBytes: 0, flags: 2, label: 'Geometry'}).leaseId;
    e.frameHostLeases.set(gId, {id: gId, kind: 5, geometry: record, bytes: 24, uiBytes: 0});
    e.undoBytes = 24;
    // Undo both so Redo holds Geometry + UI
    for (let i = 0; i < 2; i++) {
      let st = e.frameSessionHistory(12, {isUndo: true});
      while (st.kind === 2) st = e.frameSessionHistory(13, {hostOk: true});
    }
    assert.equal(e.frameSessionHistory(2).redoDepth, 2);
    e.commit(() => { e.nodes[0].name = 'two'; });
    assert.equal(e.frameSessionHistory(2).redoDepth, 0);
    assert.equal(e.frameHostLeases.has(gId), false);
    assert.equal(e.undoBytes, 0);
    assert.equal(record.discarded, true);
  });
  check('A no-op UI checkpoint preserves both Redo branches and sequence counters', async () => {
    const e = await uiFixture(); e.object(1, 0).name = 'before';
    e.commit(() => { e.nodes[0].name = 'one'; });
    await e.frameUndoUI(true);
    const oldRedo = e.uiIds(0)[0];
    const sequence = e.frameSessionHistory(2).lastSerial;
    e.commit(() => { e.nodes[0].name = 'before'; });
    assert.equal(e.undoDepth(), 0);
    assert.deepEqual(e.uiIds(0), [oldRedo]);
    assert.equal(e.frameSessionHistory(2).lastSerial, sequence);
  });
  check('Navigation-only native frames do not create a UI checkpoint', async () => {
    const e = await uiFixture(); const camera = e.object(1, 0, 'render');
    e.frames = [{hash: camera.nativeHash, navigation: 1, matrix: [1, 2, 3]}];
    const before = e.snapshot();
    e.frames[0].matrix = [7, 8, 9]; e.frames[0].navigation++;
    e.checkpoint(before);
    assert.equal(e.undoDepth(), 0);
  });
  check('Unrelated UI Undo/Redo preserves the live playhead and evaluates at that frame', async () => {
    const e = await uiFixture(); e.object(1, 0).name = 'before';
    e.timelineFrame = 12;
    e.commit(() => { e.nodes[0].name = 'after'; });
    e.timelineFrame = 87;
    await e.frameUndoUI(true);
    assert.equal(e.timelineFrame, 87); assert.equal(e.nodes[0].name, 'before');
    e.timelineFrame = 91;
    await e.frameUndoUI(false);
    assert.equal(e.timelineFrame, 91); assert.equal(e.nodes[0].name, 'after');
    assert.deepEqual(e.evaluations, [87, 91]);
  });
  check('An authored timeline edit restores frame/total while unrelated edits do not', async () => {
    const e = await uiFixture(); e.object(1, 0);
    e.timelineFrame = 15; e.timelineTotal = 120;
    e.commit(() => { e.timelineFrame = 70; e.timelineTotal = 80; });
    const saved = e.FrameHash.openSnapshot(e.frameHostLeases.get(e.uiIds(1)[0]).uiSnapshot);
    assert.equal(saved.timeline.restoreFrame, true); assert.equal(saved.timeline.restoreTotal, true);
    e.timelineFrame = 79;
    await e.frameUndoUI(true);
    assert.equal(e.timelineFrame, 15); assert.equal(e.timelineTotal, 120);
    await e.frameUndoUI(false);
    assert.equal(e.timelineFrame, 79); assert.equal(e.timelineTotal, 80);
  });
  check('Unrelated UI history preserves camera navigation through Undo and Redo', async () => {
    const e = await uiFixture(), camera = e.object(1, 0, 'render'), mesh = e.object(2, 0);
    camera.name = 'Camera'; mesh.name = 'before';
    e.frames = [{hash: camera.nativeHash, matrix: [1, 0, 0, 1], navigation: 0}];
    e.commit(() => { mesh.name = 'after'; });
    e.frames[0].matrix = [4, 5, 6, 1]; e.frames[0].navigation = 1;
    await e.frameUndoUI(true);
    assert.deepEqual(e.frames[0].matrix, [4, 5, 6, 1]);
    e.frames[0].matrix = [7, 8, 9, 1]; e.frames[0].navigation = 2;
    await e.frameUndoUI(false);
    assert.deepEqual(e.frames[0].matrix, [7, 8, 9, 1]);
  });
  check('Authored camera transform history restores the camera instead of preserving it', async () => {
    const e = await uiFixture(), camera = e.object(1, 0, 'render');
    e.frames = [{hash: camera.nativeHash, matrix: [1, 2, 3], navigation: 0}];
    e.commit(() => { camera.name = 'authored'; e.frames[0].matrix = [9, 8, 7]; });
    await e.frameUndoUI(true);
    assert.deepEqual(e.frames[0].matrix, [1, 2, 3]);
    await e.frameUndoUI(false);
    assert.deepEqual(e.frames[0].matrix, [9, 8, 7]);
  });
  check('History validates author data before moving either UI stack', async () => {
    const e = await uiFixture(); e.object(1, 0).name = 'before';
    e.commit(() => { e.nodes[0].name = 'after'; });
    const id = e.uiIds(1)[0], target = e.frameHostLeases.get(id).uiSnapshot;
    e.FrameAuthorData.preflightHistory = () => { throw Error('reservation preflight'); };
    await assert.rejects(e.frameUndoUI(true), /reservation preflight/);
    assert.equal(e.frameHostLeases.get(id).uiSnapshot, target);
    assert.equal(e.redoDepth(), 0);
    assert.deepEqual(e.uiIds(1), [id]);
    assert.equal(e.nodes[0].name, 'after');
  });
  check('UI restore returns component identity, pivot and mode through the native boundary', async () => {
    const e = await uiFixture(), owner = e.object(1, 0), calls = [];
    e.window.frameEngine.restoreComponents = value => calls.push(plain(value));
    const before = e.FrameHash.openSnapshot(e.snapshot());
    before.nativeComponents = {mode: 'vertex', area: 'viewport', pivot: [1, 2, 3],
      rows: [{hash: owner.nativeHash, vertices: [0, 7]}]};
    const snap = e.FrameHash.snapshot(before);
    const id = e.frameSessionHistory(3, {kind: 1, approxBytes: snap.byteLength + 192, uiBytes: snap.byteLength + 192, flags: 2, label: 'UI'}).leaseId;
    e.frameHostLeases.set(id, {id, kind: 1, uiSnapshot: snap, bytes: snap.byteLength + 192, uiBytes: snap.byteLength + 192});
    await e.frameUndoUI(true);
    assert.deepEqual(calls, [before.nativeComponents]);
    assert.equal(e.frameUITransaction, 0);
  });

  async function memoryFixture() {
    const frameWasm = await freshBrowserCore();
    const released = [], stats = {copies: 0, submits: 0, restored: 0, draws: 0};
    const sess = frameWasm.editorSession();
    frameWasm.editorSessionHistory(sess,0, {
      totalLimit: budget, uiLimit: desktop.uiBytes, uiSlot: desktop.uiSlot,
      hysteresisDenom: 0, exactHostLeaseBytes: true
    });
    const leases = new Map();
    const buffer = size => ({size, bytes: new Uint8Array(size), destroyed: false,
      async mapAsync() {}, getMappedRange() { return this.bytes.buffer; }, unmap() {}});
    const device = {
      pushErrorScope: no, popErrorScope: async () => null,
      queue: {submit() { stats.submits++; }, onSubmittedWorkDone: async () => {}},
      createCommandEncoder() { return {copyBufferToBuffer(a, from, b, to, n) {
        b.bytes.set(a.bytes.subarray(from, from + n), to); stats.copies++;
      }, finish: () => ({})}; }
    };
    const gpu = {device};
    let e;
    const globals = {frameWasm, FrameWasmCore:frameWasm, RAM_UNDO_LIMIT: budget, frameHistoryBudget: desktop,
      window: {frameUIUndoBytes: () => 0}, renderer: gpu, scene: {meshes: []},
      frameHostLeases: leases, frameBatchContext: null, stagedGpuRecord: null, activeGpuLeaseId: 0,
      undoBytes: 0, undoReservedBytes: 0, activity: 0, archiveTask: null, capturingRedo: false,
      FramePluginRecords: {bytes: () => 0}, frameRetainedUiBytes: () => 0, frameTrimHistory: no,
      frameSessionHistory: (op, opts) => {
        const res = frameWasm.editorSessionHistory(sess, op, opts);
        if (res.evicted?.length) e.releaseHostLeases(res.evicted);
        return res;
      },
      makeGPUBuffer: (_, desc) => buffer(desc.size), GPUBufferUsage: {MAP_READ: 1, COPY_DST: 2},
      GPUMapMode: {READ: 1}, setTimeout, checkSession: value => assert.equal(value, gpu),
      isIdle: () => true, reportUndo: no, disposeMesh: no,
      releaseGPU: value => { if (value) { assert.equal(value.destroyed, false); value.destroyed = true; released.push(value); } },
      duplicateResource: (_, value) => buffer(value.size),
      copyResource: (encoder, a, b) => encoder.copyBufferToBuffer(a, 0, b, 0, a.size),
      nativeReadGPU: async (_, value) => value.bytes.slice(),
      released, stats, buffer,
    };
    e = load(retireMetadata +
      take('    let replayingHistoryGroup=', '    function prepareObjectCopyArchive(') +
      line('    function releaseRedo(') +
      take('    async function archiveRedoRecord(', '    let historySerial=') +
      take('    function retireGPUHistory(', '    function restoreRecord('), globals);
    e.record = (size = 16) => ({gpu, bytes: size, buffers: [{size, buffer: buffer(size)}]});
    e.installGpuLease = record => {
      const id = e.frameSessionHistory(3, {kind: 5, approxBytes: 0, uiBytes: 0, flags: 3, label: 'Geometry'}).leaseId;
      record.sequence = id;
      leases.set(id, {id, kind: 5, geometry: record, bytes: 0, uiBytes: 0});
      e.activeGpuLeaseId = id;
      return id;
    };
    e.sess = sess;
    return e;
  }
  check('Oversized geometry snapshots remain GPU-owned without allocating RAM', async () => {
    const e = await memoryFixture(), record = e.record();
    record.bytes = budget + 1; e.installGpuLease(record);
    assert.equal(await e.archiveUndo(false), false);
    assert.equal(e.activeGpuRecord(), record); assert.equal(record.ramBlocked, true);
    assert.equal(record.ram, undefined); assert.equal(e.undoReservedBytes, 0);
    assert.equal(e.stats.copies, 0); assert.equal(e.released.length, 0);
  });
  check('Geometry offload reserves bytes before awaiting readback and publishes exact bytes', async () => {
    const e = await memoryFixture(), record = e.record(16);
    record.buffers[0].buffer.bytes.set(Array.from({length: 16}, (_, i) => i * 7));
    const expected = [...record.buffers[0].buffer.bytes];
    let resume;
    const staging = e.buffer(1024 * 1024);
    staging.mapAsync = () => new Promise(resolve => { resume = resolve; });
    e.renderer.undoReadback = staging;
    const leaseId = e.installGpuLease(record);
    const pending = e.archiveUndo(false);
    assert.equal(e.undoReservedBytes, 16); assert.equal(record.reserved, true);
    assert.equal(e.undoBytes, 0);
    assert.equal(e.reserveArchiveBytes(budget - 16), true);
    assert.equal(e.reserveArchiveBytes(budget - 15), false);
    resume(); await pending;
    assert.equal(e.undoReservedBytes, 0); assert.equal(e.undoBytes, 16);
    assert.equal(e.activeGpuRecord(), null); assert.equal(e.frameHostLeases.get(leaseId).geometry, record);
    assert.deepEqual([...record.ram[0]], expected);
    assert.equal(record.buffers[0].buffer, null); assert.equal(e.released.length, 1);
  });
  check('Interrupted geometry offload retains its reservation and cancellation releases it once', async () => {
    const e = await memoryFixture(), record = e.record(16); let idleCalls = 0;
    e.isIdle = () => ++idleCalls === 1;
    e.installGpuLease(record);
    assert.equal(await e.archiveUndo(true), false);
    assert.equal(e.undoReservedBytes, 16); assert.equal(record.reserved, true);
    assert.equal(e.undoBytes, 0);
    e.discardRecord(record); e.discardRecord(record);
    assert.equal(e.undoReservedBytes, 0); assert.equal(e.activeGpuRecord(), null);
    assert.equal(record.ram, null); assert.equal(e.released.length, 1);
  });
  check('Offload with no room keeps GPU ownership and does not over-allocate', async () => {
    const e = await memoryFixture(), record = e.record(16);
    e.installGpuLease(record); e.undoReservedBytes = budget - 8;
    await assert.rejects(e.archiveUndo(false), /reservation exceeds its budget/);
    assert.equal(e.activeGpuRecord(), record); assert.equal(record.ram, undefined);
    assert.equal(e.undoReservedBytes, budget - 8); assert.equal(e.released.length, 0);
  });
  check('Redo branch release retires archives, geometry and UI Redo together', async () => {
    const e = await memoryFixture(), record = e.record(16), detached = {};
    record.ram = [new Uint8Array(16)];
    const gId = e.frameSessionHistory(3, {kind: 5, approxBytes: 16, uiBytes: 0, flags: 2, label: 'Geometry'}).leaseId;
    e.frameHostLeases.set(gId, {id: gId, kind: 5, geometry: record, bytes: 16, uiBytes: 0});
    const mId = e.frameSessionHistory(3, {kind: 4, approxBytes: 32, uiBytes: 0, flags: 2, label: 'Copy'}).leaseId;
    e.frameHostLeases.set(mId, {id: mId, kind: 4, metadata: {archive: [{}], archiveBytes: 32, held: [detached]}, bytes: 32, uiBytes: 0});
    const uId = e.frameSessionHistory(3, {kind: 1, approxBytes: 256, uiBytes: 256, flags: 2, label: 'UI'}).leaseId;
    e.frameHostLeases.set(uId, {id: uId, kind: 1, uiSnapshot: new Uint8Array(64), bytes: 256, uiBytes: 256});
    e.undoBytes = 48;
    for (let i = 0; i < 3; i++) {
      let st = e.frameSessionHistory(12, {isUndo: true});
      while (st.kind === 2) st = e.frameSessionHistory(13, {hostOk: true});
    }
    const disposed = []; e.disposeMesh = mesh => disposed.push(mesh);
    e.releaseRedo();
    assert.equal(e.undoBytes, 0); assert.equal(e.frameSessionHistory(2).redoDepth, 0);
    assert.equal(e.frameHostLeases.size, 0); assert.equal(record.ram, null);
    assert.deepEqual(disposed, [detached]);
  });
  bug('W3C-H2', 'Pending Redo readback must reserve RAM before admitting another UI snapshot', async () => {
    const e = await memoryFixture(), record = e.record(16); let resume, uiBytes = 0;
    const copyId = e.frameSessionHistory(3, {kind: 4, approxBytes: budget - 16, uiBytes: 0, flags: 2, label: 'Copy'}).leaseId;
    e.frameHostLeases.set(copyId, {id: copyId, kind: 4, metadata: {copy: true, archive: [{}], archiveBytes: budget - 16}, bytes: budget - 16, uiBytes: 0});
    e.undoBytes = budget - 16;
    e.window.frameUIUndoBytes = () => uiBytes;
    e.nativeReadGPU = () => new Promise(resolve => { resume = () => resolve(new Uint8Array(16)); });
    const pending = e.archiveRedoRecord(record, copyId);
    const fits = e.frameSessionHistory(11, {isUndo: true, incomingUiBytes: 16, fixedBytes: e.undoBytes + e.undoReservedBytes}).value;
    if (fits) uiBytes = 16;
    resume(); await pending;
    assert.ok(e.undoBytes + e.undoReservedBytes + uiBytes <= budget,
      'W3C-H2: an unreserved Redo readback plus admitted UI exceeds the history cap');
  });
  function installEndTransform(e) {
    Object.assign(e, {editFinishing: false, editDrag: null, FrameMorph: {tagOf: () => null,
      cancelTopology: no, afterEdit: no}, frameNodeByHash: () => null,
      restoreFrames: no, restoreTopologyRecord: async () => {}, restoreRecord: () => e.stats.restored++,
      flushTransform: no, weldMovedVertex: async () => false, readBounds: async () => {},
      invalidateCreases: no, transformPreservesAngles: () => true, syncReplicas: no,
      refreshSelectionBounds: async () => {}, notifyTransformUI: no,
      draw: async () => e.stats.draws++, touchActivity: no, deferHoverMaps: no,
      snapshotFrames: () => ({})});
    run(e, line('    function hasTransform(') + line('    function releaseTransformSources(') +
      take('    async function endTransform(s){', "    FrameViewWindows.onWindow('keydown',event=>"));
  }
  async function cancelledPolygonGesture(cancel, seedRedo = true) {
    const e = await memoryFixture(); installEndTransform(e);
    const mesh = {hashId: 'mesh', positions: e.buffer(16), normals: e.buffer(16),
      renderIndices: e.buffer(16), normalCount: 0};
    if (seedRedo) {
      const uId = e.frameSessionHistory(3, {kind: 1, approxBytes: 256, uiBytes: 256, flags: 2, label: 'UI'}).leaseId;
      e.frameHostLeases.set(uId, {id: uId, kind: 1, uiSnapshot: new Uint8Array(64), bytes: 256, uiBytes: 256});
      const mId = e.frameSessionHistory(3, {kind: 2, approxBytes: 256, uiBytes: 0, flags: 2, label: 'Transform'}).leaseId;
      e.frameHostLeases.set(mId, {id: mId, kind: 2, metadata: {sequence: mId}, bytes: 256, uiBytes: 0});
      for (let i = 0; i < 2; i++) {
        let st = e.frameSessionHistory(12, {isUndo: true});
        while (st.kind === 2) st = e.frameSessionHistory(13, {hostOk: true});
      }
    }
    const s = {gpu: e.renderer, mesh, meshes: [mesh], kind: 'move', startX: 0,
      startY: 0, x: 10, y: 0, cancel};
    s.record = await e.captureUndo([mesh]);
    // Preparation happens after motion. An accepted no-op returns to its start;
    // it is not a click that never admitted a geometry transaction.
    if (!cancel) s.x = 0;
    e.editDrag = s;
    await e.endTransform(s);
    return e;
  }
  check('Cancelled and zero-delta prepared polygon gestures discard their GPU Undo entry', async () => {
    for (const cancel of [true, false]) {
      const e = await cancelledPolygonGesture(cancel, false);
      assert.equal(e.activeGpuRecord(), null); assert.equal(e.stagedGpuRecord, null);
      assert.equal(e.frameSessionHistory(2).undoDepth, 0); assert.equal(e.stats.restored, 1);
      assert.equal(e.released.length, 3); assert.equal(e.editDrag, null);
      assert.equal(e.editFinishing, false);
    }
  });
  for (const cancel of [true, false]) bug('W3C-H1',
    (cancel ? 'Cancelled' : 'Zero-delta') + ' prepared polygon gesture must retain preexisting Redo', async () => {
      const e = await cancelledPolygonGesture(cancel);
      assert.equal(e.frameSessionHistory(2).redoDepth, 2,
        'W3C-H1: captureUndo clears both Redo branches before gesture acceptance');
    });

  function admissionFixture() {
    const events = [], e = load(
      take('    let historySerial=', '    async function undoEdit(){') +
      'let tail=Promise.resolve();const documentationAdmissions=[];' +
      take('      function enqueueCommand(', '      async function settleDocument('), {
      FrameWasmCore: frameWasm, commandCatalog: {'edit.history': [8]},
      api: {}, heldPointers: new Set(), boxDrag: null, drag: null, numericSession: null, treeGesture: null,
      scene: {}, objectActionQueue: Promise.resolve(), polygonClick: Promise.resolve(),
      selectionPending: Promise.resolve(), selectionQueue: Promise.resolve(), editSerial: Promise.resolve(),
      gizmoSession: null, polygonTools: {mode: 'lineCut'}, renderAttributes: no,
      endPolygonTool: () => events.push('end tool'),
      undoEdit: async () => events.push('undo'), redoEdit: async () => events.push('redo'),
    });
    e.events = events;
    return e;
  }
  check('History admission waits for pointer work and final selection, then preserves FIFO order', async () => {
    const e = admissionFixture(); let releasePointer, releaseSelection;
    e.polygonClick = new Promise(resolve => { releasePointer = resolve; });
    const first = e.requestHistory(true), second = e.requestHistory(false);
    e.selectionQueue = new Promise(resolve => { releaseSelection = resolve; });
    await Promise.resolve(); assert.deepEqual(e.events, []);
    releasePointer(); await Promise.resolve(); await Promise.resolve();
    assert.deepEqual(e.events, [], 'Selection settlement is still pending');
    releaseSelection(); await Promise.all([first, second]);
    assert.deepEqual(e.events, ['end tool', 'undo', 'end tool', 'redo']);
    assert.equal(run(e, 'historyRequests'), 0);
  });
  check('History request from a retired document cannot touch its replacement', async () => {
    const e = admissionFixture(); let release;
    e.objectActionQueue = new Promise(resolve => { release = resolve; });
    const task = e.requestHistory(true); e.scene = {};
    release(); await task;
    assert.deepEqual(e.events, []); assert.equal(run(e, 'historyRequests'), 0);
  });
  check('A rejected admission does not poison later history requests', async () => {
    const e = admissionFixture(); let reject;
    e.objectActionQueue = new Promise((_, no) => { reject = no; });
    const task = e.requestHistory(true);
    reject(Error('copy preparation failed'));
    await assert.rejects(task, /copy preparation failed/);
    e.objectActionQueue = Promise.resolve();
    await e.requestHistory(false);
    assert.deepEqual(e.events, ['end tool', 'redo']);
    assert.equal(run(e, 'historyRequests'), 0);
  });
  check('History checks for an active Browser gesture after the preceding command settles', async () => {
    const e = admissionFixture();
    const prior = e.enqueueCommand(() => { e.treeGesture = {}; });
    await assert.rejects(e.requestHistory(true), {code: 'BUSY'});
    await prior;
    assert.deepEqual(e.events, []);
    e.treeGesture = null;
    await e.requestHistory(true);
    assert.deepEqual(e.events, ['end tool', 'undo']);
  });
  check('History joins the API queue without blocking an earlier settlement or releasing another ticket', async () => {
    const e = admissionFixture();
    const first = e.enqueueCommand(async () => {
      await run(e, 'historySerial');
      e.events.push('first');
    });
    e.undoEdit = async () => {
      assert.equal(frameWasm.openCommand(8, 1, false, false, false), 0);
      e.events.push('undo');
    };
    const key = e.requestHistory(true), last = e.enqueueCommand(() => e.events.push('last'));
    await Promise.all([first, key, last]);
    assert.deepEqual(e.events, ['first', 'end tool', 'undo', 'last']);
    const ticket = frameWasm.openCommand(8, 1, false, false, false);
    assert.ok(ticket);
    try {
      await assert.rejects(e.requestHistory(false), {code: 'BUSY'});
      assert.equal(frameWasm.openCommand(8, 1, false, false, false), 0);
      await e.requestHistory(false, true);
      assert.equal(frameWasm.commandStep(ticket, true), 2);
    } finally {
      frameWasm.closeCommand(ticket);
    }
    assert.equal(e.events.filter(x => x === 'redo').length, 1);
    assert.equal(run(e, 'historyRequests'), 0);
  });
  check('Chronological arbitration interleaves UI, metadata and geometry in every ordering', async () => {
    const permutations = [['ui','meta','geometry'],['ui','geometry','meta'],
      ['meta','ui','geometry'],['meta','geometry','ui'],
      ['geometry','ui','meta'],['geometry','meta','ui']];
    for (const order of permutations) {
      const frameWasm = await freshBrowserCore();
      const sess = frameWasm.editorSession();
      const leases = new Map();
      const hist = (op, opts) => frameWasm.editorSessionHistory(sess, op, opts);
      hist(0, {totalLimit: budget, uiLimit: desktop.uiBytes, uiSlot: desktop.uiSlot, hysteresisDenom: 0, exactHostLeaseBytes: true});
      const kindMap = {ui: 1, meta: 2, geometry: 5};
      const labelMap = {ui: 'UI', meta: 'Transform', geometry: 'Geometry'};
      const seq = Object.fromEntries(order.map(kind => [kind, hist(3, {kind: kindMap[kind], approxBytes: 0, uiBytes: 0, flags: kind === 'geometry' ? 3 : 2, label: labelMap[kind]}).leaseId]));
      const trace = [];
      const renderer = {}, source = {sequence: seq.geometry, gpu: renderer, states: [], pose: 0};
      leases.set(seq.ui, {id: seq.ui, kind: 1, uiSnapshot: new Uint8Array(8), bytes: 0, uiBytes: 0});
      leases.set(seq.meta, {id: seq.meta, kind: 2, metadata: {sequence: seq.meta, before: 'old', after: 'new'}, bytes: 0, uiBytes: 0});
      leases.set(seq.geometry, {id: seq.geometry, kind: 5, geometry: source, bytes: 0, uiBytes: 0});
      let fail = '', pose = 1;
      const e = load(line('    function projectGroupLeases(') +
        take('    async function undoEdit(){', '    function reportUndo('), {
        FrameWasmCore: frameWasm, frameHostLeases: leases, frameSessionHistory: hist,
        syncHostReservations: no, frameHistoryPins: new Set(), frameRetainedUiBytes: () => 0,
        FramePluginRecords: {bytes: () => 0}, RAM_UNDO_LIMIT: budget, undoBytes: 0, undoReservedBytes: 0,
        selectionQueue: Promise.resolve(), activeGpuLeaseId: seq.geometry,
        activeGpuRecord: () => e.activeGpuLeaseId ? leases.get(e.activeGpuLeaseId)?.geometry || null : null,
        editDrag: null, gizmoSession: null, editFinishing: false, undoBusy: false, nativeIOBusy: false,
        button: {disabled: false}, coreNumeric: null, lazyTask: null, renderer,
        FrameAuthorData: {reset: no}, archiveTask: null, appearanceRestorePin: null, window: {},
        frameApplyUiLease: async (lease, back) => { trace.push((back ? '-' : '+') + 'ui'); return {leaseId: lease.id, approxBytes: 0, uiBytes: 0, kind: 1, flags: 2}; },
        restoreFrames: snapshot => { if (snapshot === 'old' || snapshot === 'new') trace.push((snapshot === 'old' ? '-' : '+') + 'meta'); },
        snapshotFrames: () => ({}),
        measureMetadataBytes: () => 0,
        snapshotForRedo: async () => ({gpu: renderer, buffers: [], states: [], pose}),
        archiveRedoRecord: async () => { if (fail === 'read') throw Error('read failed'); },
        restoreRecord: record => {
          pose = record.pose;
          if (!fail) trace.push((pose ? '+' : '-') + 'geometry');
          if (fail === 'write' && !pose) throw Error('write failed');
          if (fail === 'redo' && pose) throw Error('redo failed');
        },
        restoreGeometryMorphs: async () => {}, releaseMetadataAction: no,
        discardRecord: record => { if (leases.get(e.activeGpuLeaseId)?.geometry === record) e.activeGpuLeaseId = 0; },
        notifyTransformUI: no, readBounds: async () => {}, syncReplicas: no, refreshSelectionBounds: async () => {},
        draw: async () => {}, reportUndo: () => true, touchActivity: no, editError: no, frameTrimHistory: no
      });
      try {
        if (order.at(-1) === 'geometry') {
          const status = hist(2);
          for (fail of ['read', 'write']) {
            await assert.rejects(e.undoEdit(), new RegExp(fail + ' failed'));
            assert.deepEqual(hist(2), status);
            assert.equal(pose, 1);
            assert.equal(e.activeGpuRecord(), source);
            assert.equal(e.undoBusy, false);
            assert.equal(hist(2).redoDepth, 0);
          }
          fail = '';
        }
        for (let i = 0; i < 3; i++) await e.undoEdit();
        assert.deepEqual(trace, [...order].reverse().map(kind => '-' + kind));
        if (order[0] === 'geometry') {
          const status = hist(2), next = leases.get(seq.geometry).geometry;
          fail = 'redo';
          await assert.rejects(e.redoEdit(), /redo failed/);
          assert.deepEqual(hist(2), status);
          assert.equal(pose, 0);
          assert.equal(leases.get(seq.geometry).geometry, next);
          assert.equal(e.undoBusy, false);
          fail = '';
        }
        for (let i = 0; i < 3; i++) await e.redoEdit();
        assert.deepEqual(trace.slice(3), order.map(kind => '+' + kind));
        assert.equal(e.undoBusy, false);
      } finally { frameWasm.editorSessionHistory(sess,8); }
    }
  });
  check('Static history wiring uses shared admission and in-memory typed snapshots without disk archives', () => {
    const api = take('const api={publishPluginMesh', 'pluginHistoryRecords:');
    assert.ok(hasCode(api, 'undoEdit:()=>requestHistory(true)'));
    assert.ok(take('pluginHistoryRecords:', 'pluginProject:').includes('frameSessionHistory(5'));
    assert.ok(line('    function releaseHostLease(').includes('releaseMetadataAction'));
    const memory = take('async function archiveRedoRecord(', 'function restoreRecord(');
    assert.doesNotMatch(memory, /indexedDB|localStorage|showSaveFilePicker|FileSystem|writeFile/);
    assert.ok(memory.includes('undoReservedBytes'));
  });
  check('Copy replay preserves live cameras, saved primary and poses for archived and held resources', async () => {
    const state = id => ({objects: [{hash: id}], selection: ['other', id], primary: id, frames: {id}});
    for (const held of [false, true]) {
      const created = held ? [{hashId: 'after', vertexCount: 1, count: 3}] : [];
      const action = {before: state('before'), after: state('after'), created, archive: held ? null : []};
      const trace = [], e = load(take('async function undoObjectCopy(', 'let capturingRedo='), {
        renderer: {}, scene: {meshes: [...created]}, poseObjects: () => [],
        FrameAuthorData: {history: no, restoreObjects: no, restoreRoot: no, root: no},
        reserveArchiveBytes: () => false, restoreStructure: (...args) => trace.push(args),
        restoreFrames: (...args) => trace.push(args)
      });
      await e.undoObjectCopy(action);
      assert.equal(e.scene.meshes.length, 0);
      await e.redoObjectCopy(action);
      assert.deepEqual(Array.from(e.scene.meshes), created);
      assert.deepEqual(trace, [action.before, action.after].flatMap(s => [
        [s.objects, s.selection, true, false, s.primary, null], [s.frames, true, true]
      ]));
    }
  });
  // END HISTORY CHECKS
}

function gestureRenderChecks() {
  // BEGIN GESTURE RENDER CHECKS
  const nativeFunction = (name, next) => take(`    function ${name}(`, `    function ${next}(`);

  check('Q/S options remain mutually exclusive for every Boolean API transition', () => {
    const buttons = new Map(), c = load(nativeFunction('setTransformOptions', 'quantStepForView'), {
      coordinateMode: 'object', pivotEditing: false, quantize: false, snapping: false,
      uvEditing: false, insertMarker: {hidden: false}, measurementCache: {}, document: {getElementById(id) {
        if (!buttons.has(id)) buttons.set(id, {classList: {toggle(_name, on) {this.on = on;}}});
        return buttons.get(id);
      }}, notifyTransformUI() {}, draw() {}, frameDrawCurves() {},
    });
    for (const q of [undefined, false, true]) for (const s of [undefined, false, true]) {
      for (const initial of [[false, false], [true, false], [false, true]]) {
        [c.quantize, c.snapping] = initial; c.options = {quantize: q, snap: s};
        c.insertMarker.hidden = false;
        run(c, 'setTransformOptions(options)');
        if (initial[1] && !c.snapping) assert.equal(c.insertMarker.hidden, true);
        assert.ok(!(c.quantize && c.snapping), `both options active: ${JSON.stringify(c.options)}`);
        if (s === true && q !== true) assert.equal(c.snapping, true);
        else if (q === true && s !== true) assert.equal(c.quantize, true);
        assert.equal(buttons.get('btnQuant').ariaPressed, String(c.quantize));
        assert.equal(buttons.get('btnSnap').ariaPressed, String(c.snapping));
      }
    }
    const api = line('const runViewSet =');
    const {properties}=extractCommandCatalog(html).catalog['view.set'][2];
    assert.equal(properties.snap.type,'boolean');
    assert.equal(properties.quantize.type,'boolean');
    assert.ok(hasCode(api, 'publishTransformOptions(a)'));
  });

  check('Gizmo triangle picking clips to its view and resolves authored reverse draw order', () => {
    const c = load(line('function framePointInTriangle(') + line('    function gizmoHit('), {lastGizmoState: null});
    const triangle = [[0, 0], [20, 0], [0, 20]], a = {name: 'move', triangles: [triangle]}, b = {name: 'scale', triangles: [triangle]};
    c.state = {rect: {left: 0, top: 0, right: 20, bottom: 20}, shapes: [a, b]};
    assert.equal(run(c, 'gizmoHit(2,2,state)'), b);
    for (const [x, y] of [[-1, 2], [2, -1], [20, 0], [0, 20], [19, 19]]) {
      c.x = x; c.y = y; assert.equal(run(c, 'gizmoHit(x,y,state)'), null);
    }
  });

  function overlayFixture() {
    const listeners = new Map(), forwarded = [], activated = [];
    const svg = {dataset: {}, classList: {add() {}}, setAttribute() {}, addEventListener(type, handler) {
      const list = listeners.get(type) || []; list.push(handler); listeners.set(type, list);
    }};
    const c = load(take('    function createViewGizmo(', '    for(let i=0;i<4;i++)createViewGizmo(i);'), {
      gizmoViews: new Map(), svgNS: 'svg', document: {createElementNS: () => svg}, handles: {append() {}},
      frameViewNames: ['Perspective', 'Top', 'Right', 'Front'], frameViewKind: () => 0,
      bindViewGizmo() {}, polygonClickGesture: null, pivotEditing: false, selectionScope: 'components', elementMode: 'vertex',
      selectionBox: {min: [0, 0, 0], max: [10, 0, 0], center: [5, 0, 0]},
      hitSpline: () => ({vertex: 'v1'}), worldScreen: () => [0, 0],
      activateFrameView(i) {activated.push(i); return true;}, canvas: {dispatchEvent(e) {forwarded.push(e);}},
      PointerEvent: class {constructor(type, event) {Object.assign(this, event, {type});}},
      MouseEvent: class {}, WheelEvent: class {constructor(type, event) {Object.assign(this, event, {type});}},
    });
    run(c, 'createViewGizmo(5)');
    const press = (part, button = 0, altKey = false) => {
      const e = {button, altKey, clientX: 0, clientY: 0, target: {closest: () => ({dataset: {part}})},
        preventDefault() {this.prevented = true;}, stopImmediatePropagation() {this.stopped = true;}};
      for (const fn of listeners.get('pointerdown')) fn(e);
      return e;
    };
    return {c, listeners, forwarded, activated, press};
  }
  check('Uniform scale beats a nearby spline control; Move and navigation pass through overlays', () => {
    const f = overlayFixture();
    assert.equal(f.press('scale').stopped, undefined);
    assert.equal(f.forwarded.length, 0);
    for (const args of [['move'], ['rotate0'], ['scale', 1], ['scale', 2], ['scale', 0, true]]) assert.equal(f.press(...args).stopped, true);
    assert.equal(f.forwarded.length, 5);
    assert.deepEqual(f.activated, [5, 5, 5, 5, 5]);
  });
  bug('W3C-G1', 'Explicit axis Scale must beat an overlapping active spline control', () => {
    const f = overlayFixture();
    const stolen = ['scale0', 'scale1', 'scale2'].filter(part => f.press(part).stopped);
    assert.deepEqual(stolen, [], `capture handler forwarded axis Scale to canvas: ${stolen.join(', ')}`);
    for (const part of ['scale0', 'scale1', 'scale2']) {
      f.c.pivotEditing = false;
      assert.equal(f.press(part, 0, true).stopped, undefined, 'Alt on an axis stays with Skew');
      f.c.pivotEditing = true;
      assert.equal(f.press(part, 0, true).stopped, true, 'Pivot Edit sends Alt to the marquee');
    }
  });

  function controlFixture() {
    const data = {vertices: {a: [0, 0, 0]}, segments: {}, freeHandles: {}};
    const display = {selection: new Set(['a']), data, incident: new Map([['a', []]])};
    const c = load(line('    function singleSelectedControl('), {
      FramePlugins: {dispatch: () => null}, motionState: () => null,
      selectionScope: 'components', elementMode: 'vertex',
      selectionBox: {min: [0, 0, 0], max: [0, 0, 0]},
      splineDisplays: new Map([['spline', display]]), splineComponentHash: () => 'spline',
    });
    return {c, data, display, single: () => run(c, 'singleSelectedControl()')};
  }
  check('Hard vertex versus tangent-bearing vertex eligibility responds to live tangent edits', () => {
    const f = controlFixture(); assert.equal(f.single(), true);
    f.data.segments.e = {a: 'a', b: 'b', ha: [1, 0, 0], hb: [0, 0, 0]};
    f.display.incident.set('a', ['e']); assert.equal(f.single(), false);
    f.data.segments.e.ha = [0, 0, 0]; assert.equal(f.single(), true);
    f.data.freeHandles.a = {in: [-2, 0, 0], out: [2, 0, 0]}; assert.equal(f.single(), false);
    delete f.data.freeHandles.a; assert.equal(f.single(), true);
    f.c.selectionScope = 'objects'; assert.equal(f.single(), false);
    const draw = nativeFunction('drawGizmo', 'pointerWorld');
    assert.equal((draw.match(/const\s+singleControl\s*=\s*singleSelectedControl\s*\(\s*\)/g) || []).length, 1);
    assert.ok(hasCode(draw, "pivotEditing&&part.startsWith('scale')"));
    assert.ok(hasCode(draw, "singleControl&&(part.startsWith('scale')"));
    assert.ok(hasCode(draw, 'signsPerView?.get(i)'));
  });
  bug('W3C-G2', 'Two distinct tiny selected vertices must not be classified as a lone hard vertex', () => {
    const f = controlFixture();
    f.c.frameWasm = frameWasm;
    run(f.c, script('frame-spline-kernel') + '\nthis.kernel=FrameSplineKernel();\n' +
      line('  function componentEdges(') + line('  function editPlan(') + line('  function selectedControls('));
    const k = f.c.kernel, data = k.createSplineData(), q = k.addSplineSequence(data), r = k.addSplineSequence(data);
    const a = k.addSplineVertex(data, [0, 0, 0]), b = k.addSplineVertex(data, [1e-9, 0, 0]);
    const c = k.addSplineVertex(data, [0, 1, 0]), d = k.addSplineVertex(data, [1, 1, 0]);
    const first = k.addSplineSegment(data, q, a, c), second = k.addSplineSegment(data, r, b, d);
    const validation = k.validateSpline(data);
    assert.equal(validation.ok, true, JSON.stringify(validation));
    assert.deepEqual(plain(validation.errors), []); assert.deepEqual(plain(validation.warnings), []);
    f.display.data = data; f.display.selection = new Set([a, b]);
    f.display.incident = new Map([[a, [first]], [b, [second]], [c, [first]], [d, [second]]]);
    f.c.data = data; f.c.keys = f.display.selection;
    const points = run(f.c, 'selectedControls(data,keys)');
    assert.equal(points.length, 2, 'real editPlan must retain two independently selectable endpoint IDs');
    f.c.selectionBox = {min: [0, 1, 2].map(axis => Math.min(...points.map(p => p[axis]))),
      max: [0, 1, 2].map(axis => Math.max(...points.map(p => p[axis])))};
    assert.deepEqual(plain(f.c.selectionBox), {min: [0, 0, 0], max: [1e-9, 0, 0]});
    assert.equal(f.single(), false, 'selection cardinality is two; a fixed 1e-8 mm bbox test returns true');
  });

  check('Selection clearing removes SVG contents and hit caches in every main and detached view', () => {
    const overlays = Array.from({length: 8}, () => ({style: {display: 'block'}, children: ['stale'], replaceChildren() {this.children = [];}}));
    const c = load(line('    function hideGizmo(') + nativeFunction('updateHandles', 'inverseView'), {
      auxiliaryState: () => null, currentSelectionMeshes: () => [], selectionScope: 'objects', objectSelection: [],
      selectionSignature: '', preserveSelectionTags: false, selectedMesh: null, selectionBox: null,
      splineComponentHash: () => null, FramePlugins: {dispatch: () => null}, button: {disabled: false},
      handles: {}, scene: {meshes: []}, window: {FrameSpline: {}, dispatchEvent() {}}, CustomEvent: class {},
      lastGizmoState: {view: 7}, gizmoViewStates: new Map(overlays.map((x, i) => [i, {}])),
      gizmoViews: new Map(overlays.map((x, i) => [i, x])), drawGizmo() {throw Error('Empty selection tried to draw');},
    });
    for (let i = 0; i < 3; i++) run(c, 'updateHandles()');
    assert.equal(c.lastGizmoState, null); assert.equal(c.gizmoViewStates.size, 0);
    assert.ok(overlays.every(x => x.style.display === 'none' && x.children.length === 0));
  });

  const pointerSource = take('let framePointerLock=null,framePointerLockBlocked=false', 'function bindNumber(input,o){');
  function pointerFixture() {
    const handlers = new Map(), windowHandlers = new Map(), events = []; let requests = 0, exits = 0, captured = true;
    const doc = {hidden: false, pointerLockElement: null, defaultView: {innerWidth: 1600, innerHeight: 900, devicePixelRatio: 1,
      screen: {availLeft: -1600, availTop: -100, availWidth: 1600, availHeight: 900}},
      exitPointerLock() {this.pointerLockElement = null; exits++;}};
    const el = {id: 'frame-engine-canvas', ownerDocument: doc, dispatchEvent(e) {events.push(e);},
      hasPointerCapture: () => captured, releasePointerCapture() {captured = false;},
      requestPointerLock(options) {assert.equal(options, undefined); requests++;}};
    const c = load(pointerSource, {FrameViewWindows: {inputDocument: doc,
      onDocument(type, fn) {const list = handlers.get(type) || []; list.push(fn); handlers.set(type, list);},
      onWindow(type, fn) {windowHandlers.set(type, fn);}},
      PointerEvent: class {constructor(type, init) {Object.assign(this, {type, isTrusted: false}, init);}}, el,
    });
    const base = {isTrusted: true, pointerId: 7, buttons: 1, clientX: 1498, clientY: 300, screenX: -2, screenY: 300};
    const edge = (extra = {}) => {c.event = {...base, ...extra}; run(c, 'frameEdgePointer(event,el)');};
    const fire = (type, extra = {}) => {const e = {...base, type, currentTarget: doc, movementX: 0, movementY: 0, timeStamp: 1,
      stopImmediatePropagation() {this.stopped = true;}, preventDefault() {}, ...extra};
      for (const fn of handlers.get(type) || []) fn(e); return e;};
    return {c, doc, el, events, edge, fire, windowHandlers, get: () => run(c, 'framePointerLock'), count: () => ({requests, exits, captured})};
  }
  check('Pointer lock starts at an edge of the held screen and preserves platform acceleration', () => {
    const f = pointerFixture();
    for (const e of [{screenX: -800}, {buttons: 0}, {isTrusted: false}]) f.edge(e);
    assert.equal(f.count().requests, 0); f.edge(); assert.equal(f.count().requests, 1);
    f.edge(); assert.equal(f.count().requests, 1);
    assert.doesNotMatch(pointerSource, /unadjustedMovement|createElementNS|frame-navigation-cursor/);
  });
  check('Pending lock preserves motion, delayed acquisition uses its native owner, and one coalesced warp is removed', () => {
    const f = pointerFixture(); f.edge(); f.fire('pointermove', {clientX: 1490, clientY: 305});
    assert.deepEqual([f.get().x, f.get().y], [1490, 305]);
    f.doc.pointerLockElement = f.el;
    const samples = [{movementX: 8, movementY: -4}, {movementX: -690, movementY: 145}, {movementX: 11, movementY: 2}];
    f.fire('pointermove', {timeStamp: 2, getCoalescedEvents: () => samples});
    f.fire('mousemove', {timeStamp: 2, movementX: -671, movementY: 143});
    assert.deepEqual([f.get().x, f.get().y], [1509, 303]); assert.equal(f.get().pending, false);
    f.fire('pointerlockchange'); f.fire('mousemove', {movementX: -690, movementY: 145});
    assert.deepEqual([f.get().x, f.get().y], [819, 448], 'later large movement must not be filtered');
    assert.equal(f.count().exits, 0);
  });
  for (const reason of ['pointerup', 'pointercancel', 'blur', 'hidden', 'Escape']) check(`Pointer lock ${reason} clears capture and rejects delayed acquisition`, () => {
    const f = pointerFixture(); f.edge();
    if (reason === 'blur') f.windowHandlers.get('blur')();
    else if (reason === 'hidden') {f.doc.hidden = true; f.fire('visibilitychange');}
    else if (reason === 'Escape') f.fire('keydown', {key: 'Escape'});
    else f.fire(reason, {buttons: 0});
    assert.equal(f.get(), null); assert.equal(f.count().captured, false);
    f.doc.pointerLockElement = f.el; f.fire('pointerlockchange');
    assert.equal(f.doc.pointerLockElement, null); assert.equal(f.count().exits, 1);
    assert.equal(f.events.filter(e => ['pointerup', 'pointercancel'].includes(e.type)).length, 1);
  });

  function weldFixture(kind = 'move') {
    // Both cage transformation and topology welding below are production code.
    // Only rendering, Morph notification and history publication are adapters.
    const c = load(script('frame-spline-kernel') + '\nthis.kernel=FrameSplineKernel();\n' +
      take('  function tangentBase(', '  function connected(') + line('  function finishTransform(') +
      take('    async function completeGizmo(', '    function bindViewGizmo('), {
      handleScale: .5 / .5522847498307936, cellCache: new WeakMap(), transformEdit: null,
      frameWasm,
      preview() {}, request() {}, refresh() {}, finishTopology() {}, checkpoint() {},
      FrameMorph: {afterEdit() {}, tagOf: () => null}, window: {frameEngine: {}},
      gizmoRAF: 0, pivotKey: null, componentPivot: null, notifyTransformUI() {}, deferHoverMaps() {},
      releaseSnapTargets() {}, renderer: null,
    });
    c.K = () => c.kernel;
    const k = c.kernel, data = k.createSplineData(), q = k.addSplineSequence(data), r = k.addSplineSequence(data);
    const a = k.addSplineVertex(data, [1, 0, 0]), b = k.addSplineVertex(data, [1, 2, 0]);
    const target = k.addSplineVertex(data, kind === 'rotate' ? [0, 1, 0] : [2, 0, 0]), d = k.addSplineVertex(data, [3, 3, 0]);
    const edge = k.addSplineSegment(data, q, a, b, [0, 1, 0], [0, -1, 0]);
    k.addSplineSegment(data, r, target, d);
    const n = {nativeHash: 'spline', splineData: structuredClone(data)};
    const t = {n, data, originalData: data, originalSelection: new Set([a]), before: {},
      plan: {vertices: new Set([a]), handles: [], free: [], segments: new Set([edge])}};
    c.edit = {hash: 'spline', selection: new Set([a])}; c.t = t;
    c.FrameSpline = {finishTransform: c.finishTransform};
    const g = {scope: 'spline', kind, spline: t, before: {componentPivot: null}, moved: true, viewDrag: true};
    c.g = c.gizmoSession = g;
    const matrix = kind === 'rotate' ? [0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1] :
      kind === 'scale' ? [2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1] :
        [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 1];
    c.matrix = matrix;
    return {c, a, target, n, data, t, apply: () => run(c, 'applyTransform(t,matrix)'), finish: cancel => run(c, `completeGizmo(g,{},${!!cancel})`)};
  }
  check('Completed single-vertex spline Move welds at the stationary destination', async () => {
    const f = weldFixture(); f.apply(); const target = f.n.splineData.vertices[f.target].slice();
    await f.finish(false);
    assert.equal(Object.keys(f.n.splineData.vertices).length, 3);
    assert.deepEqual(plain(f.n.splineData.vertices[f.target]), plain(target));
    assert.deepEqual([...f.c.edit.selection], [f.target]);
  });
  for (const kind of ['rotate', 'scale']) bug('W3C-G3', `Completed spline ${kind} about a relocated pivot must not auto-weld`, async () => {
    const f = weldFixture(kind); f.apply();
    assert.deepEqual(plain(f.n.splineData.vertices[f.a]), plain(f.n.splineData.vertices[f.target]), 'transformed point lands on independent stationary point');
    await f.finish(false);
    assert.equal(Object.keys(f.n.splineData.vertices).length, 4, `${kind} completion erased an independent vertex; only Move may weld`);
  });
  check('Cancelled and untouched spline transforms preserve coincident independent topology', async () => {
    const cancelled = weldFixture(); cancelled.apply(); await cancelled.finish(true);
    assert.deepEqual(plain(cancelled.n.splineData), plain(cancelled.data));
    const untouched = weldFixture(); await untouched.finish(false);
    assert.deepEqual(plain(untouched.n.splineData), plain(untouched.data));
    const multi = weldFixture(); multi.t.plan.vertices.add(multi.target); multi.apply(); await multi.finish(false);
    assert.equal(Object.keys(multi.n.splineData.vertices).length, 4);
  });

  check('All nine Surface/Lines combinations preserve legacy HASH indices and finite camera validation', () => {
    const c = load(take('const frameShadingStates={', 'function frameSyncShadingControls(') +
      line('    const viewShadingNames=') + line('    function validNativeCamera('), {FrameWasmCore: frameWasm});
    const expected = ['solid', 'wireframe', 'solid-wire', 'isoparms', 'solid-isoparms', 'off', 'render', 'render-wire', 'render-isoparms'];
    assert.deepEqual(plain(run(c, 'viewShadingNames')), expected);
    const seen = new Set();
    for (const surface of ['solid', 'render', 'off']) for (const lines of ['wire', 'isoparms', 'off']) {
      c.surface = surface; c.lines = lines;
      const mode = run(c, 'frameShadingMode(surface,lines)'); seen.add(mode);
      assert.deepEqual(plain(run(c, 'frameShadingStates[frameShadingMode(surface,lines)]')), [surface, lines]);
    }
    assert.equal(seen.size, 9);
    const camera = new Array(27).fill(0); for (const i of [2, 11, 14, 17, 20]) camera[i] = 1;
    for (let shading = 0; shading < 9; shading++) {camera.fill(shading, 23); c.camera = camera; assert.equal(run(c, 'validNativeCamera(camera)'), true);}
    for (const invalid of [-1, 9, NaN, Infinity, .5]) {camera[26] = invalid; c.camera = camera; assert.equal(run(c, 'validNativeCamera(camera)'), false);}
  });
  check('Material specialization separates plain/classified, mapped, transparent and projection variants', async () => {
    const descriptors = [], state = {pipelines: new Map(), pending: new Map(), module: {}, layout: {}};
    const r = {surfaceTargets: [{format: 'bgra8unorm'}], wireTargets: [{format: 'bgra8unorm'}, {format: 'r32uint'}, {format: 'rgba32float'}],
      device: {createRenderPipelineAsync(descriptor) {descriptors.push(descriptor); return Promise.resolve({descriptor});}}};
    const c = load(nativeFunction('requestMaterialPipeline', 'materialOverlayPipeline') + line('    function materialOITTargets('), {
      renderer: r, r, state, draw() {}, editError(e) {throw e;}, frameViewKind: () => 0, viewIndex: 0,
    });
    for (const orthographic of [false, true]) for (const classified of [false, true]) for (const mapped of [false, true]) {
      for (const transparent of [false, true]) for (const wire of [false, true]) {
        c.options = {orthographic, classified, mapped, transparent, wire, uv: true, grouped: true, materialWireOverlay: wire && classified && !transparent};
        const p = await run(c, 'requestMaterialPipeline(r,state,options,true)');
        assert.equal(run(c, 'requestMaterialPipeline(r,state,options)'), p);
        const {vertex, fragment, depthStencil} = p.descriptor;
        assert.deepEqual(plain(vertex.constants), plain(fragment.constants));
        assert.equal(fragment.constants.plainSurfaceWire, !classified);
        assert.equal(fragment.constants.posed, true); assert.equal(depthStencil.depthWriteEnabled, !transparent);
      }
    }
    assert.equal(descriptors.length, 32);
    assert.equal(state.pending.size, 0);
  });
  check('Plain surface wire uses fragment reciprocal W, physical derivatives and no cage-mask reads', () => {
    const plainRead = take('fn surfaceWireEdges(', 'fn polygonWireLayer('), shader = take('fn polygonWireLayer(', 'struct WireSurfaceOutput');
    assert.ok(plainRead.indexOf('if(plainSurfaceWire){return 0u;}') < plainRead.indexOf('splineWireEdges['));
    assert.match(shader, /screen=bary\*reciprocalW/); assert.match(shader, /dpdx\(screen\)/); assert.match(shader, /dpdy\(screen\)/);
    assert.match(take('@fragment fn wireSurfaceFS(', '`'), /input\.triangleID\s*,\s*fragmentSurfacePlane\s*\(\s*input\.viewPosition\s*\)/);
    assert.ok(hasCode(extractFunction(html, 'classifiedSurfaceWire'), 'mesh.parts.some'));
    const lines = extractFunction(html, 'drawNativeSurfaceLines');
    assert.ok(hasCode(lines, '!classifiedSurfaceWire(mesh)'));
  });

  function backgroundFixture() {
    const allocations = [], passes = [], renders = []; let next = 0;
    const create = desc => {const resource = {id: ++next, desc, destroyed: 0, createView() {return {resource: this};}}; allocations.push(resource); return resource;};
    const release = value => {if (value) value.destroyed++;};
    const scene = {meshes: Array.from({length: 8}, (_, i) => ({hashId: String(i), version: 1, frameVisible: true,
      boundsMin: [i * 100, 0, 0], boundsMax: [i * 100 + 1, 1, 1], buffers: []})), boundsMin: [0, 0, 0], boundsMax: [701, 1, 1], center: [0, 0, 0], scale: 1};
    const r = {format: 'bgra8unorm', backgroundPipeline: {getBindGroupLayout: () => ({})}, backgroundWirePipeline: {getBindGroupLayout: () => ({})},
      device: {createTexture: create, createBindGroup: descriptor => ({descriptor})}};
    const encoder = {beginRenderPass(descriptor) {passes.push(descriptor); return {end() {}};}};
    const c = load(line('    function makeWireIDTarget(') + line('    function makeWirePlaneTarget(') +
      nativeFunction('expandTransformTouching', 'restoreTransformBackground') + line('    function clearTransformBackgrounds('), {
      r, scene, encoder, viewIndex: 0, frameNavigation: null, shadingMode: 'solid-wire',
      moving: new Set([scene.meshes[0]]), movingMeshes() {return c.moving;}, materialTransparent: m => !!m.transparent,
      ensureTransformBackground() {}, polygonWire: () => ['solid-wire', 'solid-isoparms', 'render-wire', 'render-isoparms'].includes(c.shadingMode),
      releaseGPU: release, GPUTextureUsage: {RENDER_ATTACHMENT: 1, TEXTURE_BINDING: 2, COPY_SRC: 4},
      gpuAllocations: new Map(), allocatedBytes: 0, gpuAllocationPeak: 0, appearanceRevision: 1,
      camera: [0, 0, 1], captureCamera() {return c.camera;}, clippingPlanes: () => [.1, 1000],
      encodeWireRaster: () => null, frameViewportClear: {}, frameCount: 1,
      renderGeometry(_r, _pass, _w, _h, include) {const rows = scene.meshes.filter(include); renders.push(rows); return rows.length;},
    });
    return {c, r, scene, allocations, renders, passes, create, release,
      build(width = 100, height = 80) {c.width = width; c.height = height; return run(c, 'transformBackground(r,encoder,width,height)');}};
  }
  check('Transform background reuses stationary geometry but invalidates camera, viewport, appearance and static edits', () => {
    const f = backgroundFixture(); let out = f.build(); assert.equal(out.built, true); assert.equal(f.renders[0].length, 7);
    assert.equal(f.build().built, false); f.scene.meshes[0].version++; assert.equal(f.build().built, false);
    f.scene.meshes[1].version++; assert.equal(f.build().built, true);
    f.c.camera[0]++; assert.equal(f.build().built, true);
    f.c.appearanceRevision++; assert.equal(f.build().built, true);
    assert.equal(f.build(110, 90).built, true);
    assert.equal(f.allocations.length, 8); assert.ok(f.allocations.slice(0, 4).every(x => x.destroyed === 1));
    assert.ok(f.allocations.slice(4).every(x => x.destroyed === 0));
    assert.equal(f.c.gpuAllocations.get(f.r.transformBackgrounds.get(0).planes), 110 * 90 * 16);
  });
  check('Transparency, absent motion, entire-scene motion and off shading bypass background allocation', () => {
    for (const reason of ['transparent', 'absent', 'whole', 'off']) {
      const f = backgroundFixture();
      if (reason === 'transparent') f.scene.meshes[1].transparent = true;
      if (reason === 'absent') f.c.moving = new Set();
      if (reason === 'whole') f.c.moving = new Set(f.scene.meshes);
      if (reason === 'off') f.c.shadingMode = 'off';
      assert.equal(f.build(), null, reason); assert.equal(f.allocations.length, 0, reason);
    }
  });
  check('Touching stationary neighbors join the moving pass with bounded expansion', () => {
    const f = backgroundFixture(); f.scene.meshes[1].boundsMin = [1, 0, 0]; f.scene.meshes[1].boundsMax = [2, 1, 1];
    const out = f.build(); assert.equal(out.moving.size, 2); assert.equal(f.renders[0].length, 6);
    f.c.budgetMoving = new Set([f.scene.meshes[0]]);
    assert.equal(run(f.c, 'expandTransformTouching(scene.meshes,budgetMoving,0,0)'), false);
  });
  check('Gesture-end cleanup releases all per-view background targets and only background instance buffers', () => {
    const f = backgroundFixture(); f.build(); f.c.viewIndex = 5; f.build();
    const background = f.create({label: 'background instances'}), live = f.create({label: 'scene instances'});
    const source = f.scene.meshes[0]; source.buffers = [background, live]; source.replicaBatches = new Map([['5:background', {buffer: background}], ['5:scene', {buffer: live}]]);
    run(f.c, 'clearTransformBackgrounds(r);clearTransformBackgrounds(r)');
    assert.equal(f.r.transformBackgrounds.size, 0);
    assert.ok(f.allocations.slice(0, 9).every(x => x.destroyed === 1)); assert.equal(live.destroyed, 0);
    assert.deepEqual(source.buffers, [live]); assert.deepEqual([...source.replicaBatches.keys()], ['5:scene']);
    assert.ok(hasCode(extractFunction(html, 'renderFrameNow'), 'transformBackgrounds?.size&&!movingMeshes())clearTransformBackgrounds(renderer)'));
  });
  check('Dropping a detached view retires its color/depth/ID/plane/mask resources and preserves other views', () => {
    const released = [], make = name => ({name}), releaseGPU = value => {if (value) released.push(value.name);};
    const resources = prefix => ({color: make(prefix + ':color'), depth: make(prefix + ':depth'), ids: make(prefix + ':ids'), planes: make(prefix + ':planes')});
    const views = new Map([4, 5].map(i => [i, {depth: make(i + ':passive-depth'), wireIds: make(i + ':wire-ids'), wirePlanes: make(i + ':wire-planes'),
      pluginDepth: make(i + ':plugin-depth'), renderOverlay: make(i + ':overlay'), context: {unconfigure() {}}}]));
    const r = {transformBackgrounds: new Map([4, 5].map(i => [i, resources(i)])),
      wireRaster: {targets: new Map([4, 5].map(i => [i, {pixels: make(i + ':pixels')}])), pixels: null},
      materialState: {oit: new Map([4, 5].map(i => [i, {accum: make(i + ':accum'), reveal: make(i + ':reveal')}]))},
      vertexRaster: new Map([4, 5].map(i => [i, {pixels: make(i + ':vertex-pixels'), config: make(i + ':vertex-config')}])),
      replicaDraws: new Map(), vertexDisplay: new Map()};
    const c = load(take('    function dropView(', '    async function releaseView(') + nativeFunction('retireViewSurface', 'layoutChanged') +
      line('    function clearWirePixels(') + line('    function clearMaterialTransparency(') + line('    function clearVertexRaster('), {
      authoredPerspectives: new Map([[4, {}], [5, {}]]),
      renderer: r, releaseGPU, passiveViews: views, detachedRenderViews: new Set([4, 5]), pathTracer: {releaseView() {}},
      gizmoViews: new Map(), motionViews: new Map(), lightHelperViews: new Map(), gizmoViewStates: new Map(), navigationSurfaces: new Map(),
      scene: {meshes: []}, viewStates: Array.from({length: 6}, () => []), viewShadings: Array(6).fill('solid'),
      updateRenderProgressUI() {},
    });
    run(c, 'dropView(4);dropView(4)');
    assert.deepEqual([...c.authoredPerspectives.keys()], [5]);
    assert.equal(released.length, 14); assert.equal(new Set(released).size, 14);
    assert.ok(released.every(name => name.startsWith('4:')));
    assert.ok(views.has(5)); assert.ok(r.transformBackgrounds.has(5)); assert.ok(r.wireRaster.targets.has(5));
  });
  check('Mesh disposal destroys owned buffers while retaining and subsequently releasing a history lease', () => {
    const make = size => ({size, destroyed: 0, destroy() {this.destroyed++;}});
    const owned = make(64), shared = make(128), calls = [];
    const c = load(extractStatement(html, 'const gpuLeases=new WeakMap()') + extractFunction(html, 'releaseGPU') + extractFunction(html, 'disposeMesh'), {
      owned, shared, mesh: {buffers: [owned, shared]}, gpuAllocations: new Map([[owned, 64], [shared, 128]]), allocatedBytes: 192,
      scheduleMemoryStats() {}, creasePolicyJobs: new Set(),
      disposeFastPatch() {calls.push('patch');}, releaseMaterialTable() {calls.push('material');},
      releaseBorrowed() {calls.push('borrowed');},
    });
    run(c, 'gpuLeases.set(shared,{count:1});disposeMesh(mesh)');
    assert.equal(owned.destroyed, 1); assert.equal(shared.destroyed, 0); assert.equal(c.allocatedBytes, 128);
    assert.equal(run(c, 'gpuLeases.get(shared).retired'), true); assert.equal(c.mesh.buffers.length, 0);
    assert.deepEqual(calls, ['patch', 'material', 'borrowed']);
    run(c, 'gpuLeases.get(shared).count=0;releaseGPU(shared)');
    assert.equal(shared.destroyed, 1); assert.equal(c.allocatedBytes, 0); assert.equal(c.gpuAllocations.size, 0);
  });
  check('Static cleanup wiring covers renderer retirement, queued gesture cancellation and pointer listeners', () => {
    const full = extractFunction(html, 'disposeSessionResources');
    for (const text of ['clearTransformBackgrounds(gpu)', 'clearWirePixels(gpu)', 'clearVertexRaster(gpu)', 'releaseGPU(v.wirePlanes)', "'wirePlanes'"]) assert.ok(hasCode(full, text), text);
    const finish = extractFunction(html, 'completeGizmo');
    assert.ok(hasCode(finish, 'if(gizmoRAF){FrameViewWindows.cancelFrame(gizmoRAF)'));
    assert.ok(hasCode(finish, 'if(!cancel&&Number.isFinite(event.clientX))applyGizmoEvent'));
    assert.ok(hasCode(finish, 'g.ending=true'));
    const bindings = extractFunction(html, 'bindViewGizmo');
    for (const type of ['pointerup', 'pointercancel', 'lostpointercapture']) assert.ok(bindings.includes(type));
    assert.ok(hasCode(extractFunction(html, 'gizmoPointerMove'), '!g||g.ending'));
  });
  // END GESTURE RENDER CHECKS
}

section('numeric', numericChecks);
section('affine', affineChecks);
section('history', historyChecks);
section('gesture-render', gestureRenderChecks);

const only = process.argv.find(arg => arg.startsWith('--section='))?.slice(10);
if (only && !checks.some(c => c.section === only)) throw Error(`Unknown section: ${only}`);
const selected = checks.filter(c => !only || c.section === only);
assert.ok(selected.length, 'At least one contract must execute');
const results = [], started = performance.now();
const verbose = process.argv.includes('--verbose') || process.argv.includes('--json');
if (verbose) {
  console.log(`W3C HTML core contracts | Node ${process.version} | CPU only`);
  console.log(`index.html SHA-256 ${sha(html)}`);
}
for (const item of selected) {
  const at = performance.now();
  try {
    await item.run();
    results.push({...item, run: undefined, pass: true, ms: performance.now() - at});
    if (verbose) console.log(`PASS [${item.section}] ${item.name}`);
  } catch (error) {
    results.push({...item, run: undefined, pass: false, ms: performance.now() - at,
      error: String(error.stack || error)});
    console.error(`FAIL [${item.section}] ${item.issue ? item.issue + ': ' : ''}${item.name}\n${error.stack || error}`);
  }
}
const failed = results.filter(r => !r.pass);
const elapsedMs = performance.now() - started;
printSuiteResult('pro-w3c-html-core-contracts', {
  suite: 'pro-w3c-html-core-contracts', pass: !failed.length,
  checks: results.length, total: results.length, passed: results.length - failed.length, failed: failed.length,
  ms: elapsedMs, node: process.version,
  indexSHA256: sha(html), agentsSHA256: sha(agents),
  failures: failed.map(({section, name, issue, error}) => ({section, name, issue, error})),
}, elapsedMs);
