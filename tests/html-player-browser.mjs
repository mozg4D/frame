import {isMainModule, runBrowserSuite, createCapturedConsole, createScopedProcess, finalizeCapturedScript} from "./test-policy.mjs";
import assert from "node:assert/strict";
import {readFile, writeFile, mkdtemp, rm} from "node:fs/promises";
import {existsSync} from "node:fs";
import {createHash, randomBytes} from "node:crypto";
import {tmpdir} from "node:os";
import {join} from "node:path";
import {pathToFileURL} from "node:url";
import {H} from "./hash-codec-fixture.mjs";
import {extractFunction, extractBetween, extractStatement, extractScript} from "./source-extract.mjs";

// HTML player package
export async function htmlPlayerPackageChecks(pool) {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // Exercise the shipped packager and its bootstrap in an actual offline file: document.
// These checks do not qualify native WebGPU rendering or simulation.

const html = await readFile(new URL('../index.html', import.meta.url), 'utf8');
const packagerSource = extractFunction(html, 'createFrameHTMLPackage');
const digest = bytes => createHash('sha256').update(bytes).digest('hex');
const report = {
  pass: false,
  scope: 'HTML package, offline file bootstrap, local modules and workers; no native GPU rendering',
  indexSHA256: digest(html),
  checks: [],
  attemptedRequests: [],
};
const check = (name, result, detail) => {
  assert.ok(result, name + (detail === undefined ? '' : ': ' + JSON.stringify(detail)));
  report.checks.push({name, pass: true, ...(detail === undefined ? {} : {detail})});
};
const sourceURL = 'https://frame.example/releases/test/index.html';
const fixture = `<!doctype html><html><head><meta charset="utf-8"><meta name="frame-version" content="HTML package test">
<link rel="manifest" href="manifest.webmanifest"><link rel="icon" href="frame.ico">
<title>Fixture</title><script>window.__playerInHead = !!window.frameHTMLPlayer;window.__playerAttrInHead = document.documentElement.hasAttribute('data-frame-player');</script></head><body><main id="fixture">Packaged fixture</main>
<script>window.__packageFixture = {started: true, playerAtStart: !!window.frameHTMLPlayer};</script></body></html>`;
const directory = await mkdtemp(join(tmpdir(), 'frame-html-player-'));
let browser, builder, buildInputUnchanged;
async function build(scene, resources = [], options = {}) {
  const payload = {
    source: fixture, name: 'test.hash', sourceURL, ...options,
    scene: Buffer.from(await scene.arrayBuffer()).toString('base64'),
    resources: await Promise.all(resources.map(async ({path, blob}) => ({path, type: blob.type, base64: Buffer.from(await blob.arrayBuffer()).toString('base64')}))),
  };
  const result = await builder.evaluate(async payload => {
    const decode = value => Uint8Array.from(atob(value), c => c.charCodeAt(0));
    const scene = new Blob([decode(payload.scene)], {type: 'application/octet-stream'});
    const resources = payload.resources.map(({path, type, base64}) => ({path, blob: new Blob([decode(base64)], {type})}));
    const inputs = resources.map(resource => ({...resource}));
    const emit = await window.__testPackager.prepare(payload.source,payload.expectedIdentity);
    const output = await emit({...payload, scene, resources});
    return {html: await output.text(), type: output.type, unchanged: resources.every((resource, i) => resource.path === inputs[i].path && resource.blob === inputs[i].blob)};
  }, payload);
  buildInputUnchanged = result.unchanged;
  return new Blob([result.html], {type: result.type});
}

try {
  const module = await import('playwright').catch(async error => {
    const root = process.env.CODEX_PRIMARY_RUNTIME_NODE_MODULES;
    if (!root) throw error;
    return import(pathToFileURL(join(root, 'playwright/index.mjs')).href);
  });
  const executablePath = process.env.FRAME_CHROMIUM_EXECUTABLE || (existsSync('/usr/bin/chromium') ? '/usr/bin/chromium' : undefined);
  browser = await module.chromium.launch({headless: true, executablePath, ignoreDefaultArgs: ['--enable-unsafe-swiftshader'], args: process.platform === 'linux' ? ['--no-sandbox', '--no-process-singleton', '--disable-dev-shm-usage'] : []});
  const context = await browser.newContext({deviceScaleFactor: 1, offline: true});
  const transmitted = [];
  await context.route(/^https?:/, route => {transmitted.push(route.request().url());return route.abort('blockedbyclient');});
  builder = await context.newPage();
  const builderPath = join(directory, 'builder.html');
  const bridge = extractStatement(extractScript(html, 'frame-native-engine'), 'const {FrameWasmCore,measureClearance}=(()=>{');
  const wasmMeta = html.match(/<meta name="frame-wasm"[^>]+>/)[0];
  await writeFile(builderPath, `<!doctype html><meta charset="utf-8">${wasmMeta}<title>Package test builder</title>
    <script id="frame-core" type="text/plain">${extractScript(html, 'frame-core')}</script>
    <script>${extractScript(html, 'frame-popup-bootstrap')}</script>
    <script>${extractFunction(html, 'createFrameHashCodec')}
    const FrameHash=createFrameHashCodec();
    ${bridge}</script>`);
  await builder.goto(pathToFileURL(builderPath).href);
  assert.equal(await builder.evaluate(() => frameWasm.ready), true);
  await builder.evaluate(source => {window.__testPackager = Function(source + '\nreturn createFrameHTMLPackage;')()();}, packagerSource);
  const page = await context.newPage();
  const errors = [];
  page.on('pageerror', error => errors.push(error.message));
  page.on('request', request => {if (/^https?:/.test(request.url())) report.attemptedRequests.push(request.url());});
  let serial = 0;
  async function open(blob) {
    const path = join(directory, 'player-' + (++serial) + '.html');
    await writeFile(path, new Uint8Array(await blob.arrayBuffer()));
    await page.goto(pathToFileURL(path).href);
    await page.waitForFunction(() => !!window.frameHTMLPlayer);
    await page.evaluate(() => Promise.resolve(frameHTMLPlayer.ready));
    return path;
  }
  const sceneDigest = () => page.evaluate(async () => {
    const bytes = await (await frameHTMLPlayer.scene).arrayBuffer();
    const hash = await crypto.subtle.digest('SHA-256', bytes);
    return {bytes: bytes.byteLength, hash: Array.from(new Uint8Array(hash), value => value.toString(16).padStart(2, '0')).join('')};
  });

  // Around both base64 triples and common streaming chunk boundaries; compare byte hashes,
  // not a copy of the encoding algorithm under test.
  for (const size of [0, 1, 2, 3, 4, 65535, 65536, 65537, 196607, 196608, 196609, 1048575, 1048576, 1048577]) {
    const bytes = randomBytes(size);
    const scene = new Blob([bytes], {type: 'application/octet-stream'});
    await open(await build(scene));
    const decoded = await sceneDigest();
    check('Binary scene round-trip at ' + size + ' bytes', decoded.bytes === size && decoded.hash === digest(bytes), decoded);
    assert.equal(await scene.arrayBuffer().then(value => digest(Buffer.from(value))), digest(bytes), 'Export preserves the input Blob');
  }
  check('Player payload exists before the original application script runs', await page.evaluate(() => __packageFixture.playerAtStart));
  check('Player payload and layout flag exist before original head scripts run', await page.evaluate(() => __playerInHead && __playerAttrInHead));
  check('Bootstrap leaves original application markup usable', await page.locator('#fixture').textContent() === 'Packaged fixture');
  const identity = await builder.evaluate(source => __testPackager.sourceIdentity(source), fixture);
  await build(new Blob(['identity']), [], {expectedIdentity: identity});
  await assert.rejects(() => build(new Blob(['identity']), [], {expectedIdentity: '0'.repeat(64)}), /Frame changed|identity|source|build|version/i);
  await assert.rejects(() => build(new Blob(['identity']), [], {expectedIdentity: identity, source: fixture.replace('HTML package test', 'Different release')}), /Frame changed|identity|source|build|version/i);
  await assert.rejects(() => build(new Blob(['identity']), [], {expectedIdentity: identity, source: fixture.replace('started: true', 'started: false')}), /Frame changed|identity|source|build|version/i);
  check('Source identity accepts the exact source and rejects changed code or release', true);

  const records = [
    {id: H.K.version, type: H.T.uint32, value: new Uint32Array([1])},
    {id: H.K.all, type: H.T.ids, value: []},
    {id: H.K.parameters, type: H.T.value, value: {unicode: 'Frame — сцена 🧩', source: '</script><script>globalThis.__escaped=false</script>', zero: -0}},
    {id: H.K.name, type: H.T.text, value: 'A native HASH fixture'},
  ];
  const native = new Blob((await Promise.all(records.map(record => H.pack(record)))).map(record => record.blob));
  const dangerousName = 'Scene </script><script>window.__injected=1</script> & " \' 🧩.hash';
  const resourceBytes = randomBytes(65537);
  const resources = [
    {path: 'plugins/fixture/plugin.js', blob: new Blob(['export const answer = 42;'], {type: 'text/javascript'})},
    {path: 'plugins/fixture/worker.js', blob: new Blob(['onmessage=({data})=>postMessage({received:data,answer:17});'], {type: 'text/javascript'})},
    {path: 'models/fixture.bin', blob: new Blob([resourceBytes], {type: 'application/octet-stream'})},
  ];
  await open(await build(native, resources, {name: dangerousName}));
  const restored = await sceneDigest();
  check('Native HASH bytes survive without decode/re-encode', restored.hash === digest(Buffer.from(await native.arrayBuffer())));
  const restoredBytes = await page.evaluate(async () => [...new Uint8Array(await (await frameHTMLPlayer.scene).arrayBuffer())]);
  const reader = H.reader(new Blob([Uint8Array.from(restoredBytes)])), index = await reader.index();
  for (const record of records) assert.deepEqual(await reader.read(index.get(record.id)), record.value);
  check('Native typed HASH records retain their exact values', true);
  check('Names containing HTML/script delimiters are inert', await page.evaluate(expected => frameHTMLPlayer.name === expected && !window.__injected, dangerousName));
  const result = await page.evaluate(async () => {
    const bundle = frameHTMLPlayer;
    const mod = await import(bundle.resource('plugins/fixture/plugin.js'));
    const binary = await fetch(bundle.resource('models/fixture.bin')).then(response => response.arrayBuffer());
    const worker = new Worker(bundle.resource('plugins/fixture/worker.js'));
    const response = await new Promise((resolve, reject) => {
      const timeout = setTimeout(() => reject(Error('Embedded Worker did not respond')), 3000);
      worker.onmessage = event => {clearTimeout(timeout); resolve(event.data);};
      worker.onerror = error => {clearTimeout(timeout); reject(Error(error.message));};
      worker.postMessage('local');
    }).finally(() => worker.terminate());
    const hash = await crypto.subtle.digest('SHA-256', binary);
    return {answer: mod.answer, response, bytes: binary.byteLength, hash: Array.from(new Uint8Array(hash), n => n.toString(16).padStart(2, '0')).join('')};
  });
  check('Embedded ESM module runs from a local Blob', result.answer === 42);
  check('Embedded Worker runs offline and exchanges messages', result.response.answer === 17 && result.response.received === 'local');
  check('Binary resource resolves without HTTP or file neighbors', result.bytes === resourceBytes.length && result.hash === digest(resourceBytes));
  check('Resource records are not mutated by export', buildInputUnchanged);
  const missing = await page.evaluate(() => {try {frameHTMLPlayer.resource('models/absent.bin');return null;} catch (error) {return error.message;}});
  check('Absent embedded dependencies fail explicitly', typeof missing === 'string' && missing.length > 0, missing);
  check('Successful player bootstrap attempts no HTTP requests', report.attemptedRequests.length === 0, report.attemptedRequests);
  check('Successful bootstrap has no uncaught JavaScript errors', errors.length === 0, errors);
  const blocked = await page.evaluate(async () => {
    const denied = [];
    document.addEventListener('securitypolicyviolation', event => denied.push({directive: event.effectiveDirective, uri: event.blockedURI}));
    let rejected = false;
    try {await fetch('https://must-not-contact.invalid/frame-player-test');} catch {rejected = true;}
    await new Promise(resolve => setTimeout(resolve, 30));
    return {rejected, denied};
  });
  check('Self-contained document blocks accidental network fetches by policy', blocked.rejected && blocked.denied.some(event => event.directive === 'connect-src'), blocked);
  check('No HTTP request reaches the browser transport', transmitted.length === 0, transmitted);
  await context.close();
  report.pass = true;
} finally {
  await browser?.close();
  await rm(directory, {recursive: true, force: true});
  console.log(JSON.stringify(report, null, 2));
}
    return finalizeCapturedScript("htmlPlayerPackage", _logs, _exitCode);
  })();
}

// HTML player DOM
export async function htmlPlayerDomChecks(pool) {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // Real DOM/input lifecycle checks for the shipped Player Scene Control host.
// The renderer is deliberately absent: this is not a hardware WebGPU gate.

const html = await readFile(new URL('../index.html', import.meta.url), 'utf8');
const controlSource = extractStatement(html, 'const FrameSceneControl=(()=>{');
const inputSource = extractBetween(html, 'function on(kind,type,listener,options){', 'function off(kind,type,listener,options){');
const report = {pass: false, scope: 'Native DOM, registration, input and cleanup; renderer absent', indexSHA256: createHash('sha256').update(html).digest('hex'), checks: []};
const check = (name, value, detail) => {assert.ok(value, name + (detail === undefined ? '' : ': ' + JSON.stringify(detail)));report.checks.push({name, pass: true});};
const directory = await mkdtemp(join(tmpdir(), 'frame-player-dom-'));
let browser;
try {
  const {chromium} = await import('playwright').catch(async error => {
    const root = process.env.CODEX_PRIMARY_RUNTIME_NODE_MODULES;
    if (!root) throw error;
    return import(pathToFileURL(join(root, 'playwright/index.mjs')).href);
  });
  const executablePath = process.env.FRAME_CHROMIUM_EXECUTABLE || (existsSync('/usr/bin/chromium') ? '/usr/bin/chromium' : undefined);
  browser = await chromium.launch({headless: true, executablePath, ignoreDefaultArgs: ['--enable-unsafe-swiftshader'], args: process.platform === 'linux' ? ['--no-sandbox', '--no-process-singleton', '--disable-dev-shm-usage'] : []});
  const context = await browser.newContext({offline: true, deviceScaleFactor: 1});
  const page = await context.newPage(), errors = [];
  page.on('pageerror', error => errors.push(error.message));
  const path = join(directory, 'control.html');
  // Load the editor's embedded core and validation bridge without starting a renderer.
  const bridge = extractStatement(extractScript(html, 'frame-native-engine'), 'const {FrameWasmCore,measureClearance}=(()=>{');
  const digest = html.match(/<meta name="frame-wasm"[^>]+>/)[0];
  await writeFile(path, `<!doctype html><meta charset="utf-8">${digest}<title>Scene Control host test</title>
    <canvas id="viewport" width="400" height="100"></canvas>
    <script id="frame-core" type="text/plain">${extractScript(html, 'frame-core')}</script>
    <script>${extractScript(html, 'frame-popup-bootstrap')}</script>
    <script>${extractFunction(html, 'createFrameHashCodec')}
    const FrameHash=createFrameHashCodec();
    ${bridge}</script>`);
  await page.goto(pathToFileURL(path).href);
  assert.equal(await page.evaluate(() => frameWasm.ready), true);
  await page.evaluate(({controlSource, inputSource}) => {
    globalThis.frameHTMLPlayer = {scene: new Blob(), name: 'test.hash'};
    const state = window.__playerTest = {mounts: 0, cleaned: 0, lateCleaned: 0, editor: 0, clicks: 0, lifecycle: 0, popup: 0, close: 0, geometry: 0, keys: [], pointers: 0};
    window.open = () => {state.popup++; throw Error('Player attempted to open a popup');};
    window.close = () => {state.close++;};
    const geometry = () => ({installDocumentationGeometry() {state.geometry++;}, documentationWindowFeatures() {state.geometry++;return '';}});
    window.__control = Function('createFrameDocumentationGeometry', 'framePopupDocumentURL', 'frameTrackPopupURL', controlSource + '\nreturn FrameSceneControl;')(geometry, () => {throw Error('Popup factory invoked');}, () => {throw Error('Popup URL tracked');});
    const subscriptions = [];
    const on = Function('subscriptions', 'targets', inputSource + '\nreturn on;')(subscriptions, kind => [kind === 'document' ? document : window]);
    for (const event of ['keydown', 'keyup', 'pointerdown', 'pointerup', 'wheel', 'click', 'contextmenu']) on('document', event, () => {state.editor++;}, true);
    on('window', 'frame-engine-scene', () => {state.lifecycle++;});
    window.addEventListener('keydown', event => {state.keys.push(event.key);});
    document.getElementById('viewport').addEventListener('pointerdown', () => {state.pointers++;});
    window.__mount = ({root, document: doc, window: hostWindow, host}) => {
      state.mounts++;
      if (doc !== document || hostWindow !== window || host !== window) throw Error('Inline Scene Control received a foreign host');
      const button = doc.createElement('button');
      button.textContent = 'Game action';
      button.className = 'game-action';
      button.onclick = () => {state.clicks++;};
      root.append(button);
      return () => {state.cleaned++;};
    };
    window.__unregisterA = __control.register(__mount);
    window.__unregisterB = __control.register(__mount);
  }, {controlSource, inputSource});

  check('Registered Scene Control panels mount in the current file document', await page.locator('#frame-player-control .game-action').count() === 2);
  check('Identical mount callbacks keep separate registration identities', await page.evaluate(() => __control.inspect().panels === 2 && __playerTest.mounts === 2));
  await page.locator('.game-action').first().click();
  await page.keyboard.press('Delete');
  await page.keyboard.press('Control+z');
  await page.locator('#viewport').click({position: {x: 10, y: 10}});
  await page.evaluate(() => window.dispatchEvent(new CustomEvent('frame-engine-scene')));
  let state = await page.evaluate(() => ({...__playerTest}));
  check('Scene Control button and canvas pointer listeners receive normal input', state.clicks === 1 && state.pointers === 1, state);
  check('Scene Control receives Delete and Undo keys without editor subscriptions', state.keys.includes('Delete') && state.keys.includes('z') && state.editor === 0, state);
  check('Player keeps non-input scene lifecycle subscriptions', state.lifecycle === 1, state);
  check('Inline registration needs no popup or popup geometry setup', state.popup === 0 && state.geometry === 0, state);

  await page.evaluate(() => {__unregisterA();__unregisterA();});
  check('Unregister removes only its own panel and disposes once', await page.locator('.game-action').count() === 1 && await page.evaluate(() => __playerTest.cleaned === 1 && __control.inspect().panels === 1));
  await page.evaluate(() => {__control.open();__control.open();});
  check('Repeated open does not duplicate mounts', await page.evaluate(() => __playerTest.mounts === 2));
  await page.evaluate(() => __control.close());
  check('Closing inline Scene Control disposes its UI without closing the player tab', !page.isClosed() && await page.evaluate(() => __playerTest.close === 0 && __playerTest.cleaned === 2 && !__control.inspect().open) && await page.locator('.game-action').count() === 0);
  await page.evaluate(() => __control.open());
  check('Reopening remounts retained registrations exactly once', await page.locator('.game-action').count() === 1 && await page.evaluate(() => __playerTest.mounts === 3));
  await page.evaluate(() => {
    const remove = __control.register(async ({root}) => {
      root.textContent = 'Pending initialization';
      await new Promise(resolve => {window.__finishLate = resolve;});
      return () => {__playerTest.lateCleaned++;};
    });
    remove();
    __finishLate();
  });
  await page.waitForFunction(() => __playerTest.lateCleaned === 1);
  check('Late asynchronous cleanup executes once after its panel has been removed', await page.locator('#frame-player-control').textContent() === 'Game action');
  await page.evaluate(() => {__control.reset();__control.reset();__unregisterB();});
  check('Document reset clears panels and avoids duplicate disposal', await page.evaluate(() => __control.inspect().panels === 0 && __playerTest.cleaned === 3) && await page.locator('#frame-player-control section').count() === 0);
  await page.evaluate(() => {__control.register(__mount);window.dispatchEvent(new PageTransitionEvent('pagehide'));});
  check('Page retirement disposes the panel without window.close', await page.evaluate(() => __playerTest.cleaned === 4 && __playerTest.close === 0 && __control.inspect().panels === 0));
  check('No uncaught DOM or lifecycle errors', errors.length === 0, errors);
  await context.close();
  report.pass = true;
} finally {
  await browser?.close();
  await rm(directory, {recursive: true, force: true});
  console.log(JSON.stringify(report, null, 2));
}
    return finalizeCapturedScript("htmlPlayerDom", _logs, _exitCode);
  })();
}

// HTML player navigation
export async function htmlPlayerNavigationChecks(pool) {
  return (async () => {
    const {launch, ready} = pool;
    const _logs = [], console = createCapturedConsole(_logs);
    const session=await launch({headless:true}),dir=await mkdtemp(join(tmpdir(),'frame-navigation-'));
try{
 const editor=session.page;await ready(editor);
 await editor.evaluate(async()=>{const mesh=await frameAI.call('scene.create',{type:'cube'});
  await frameAI.call('view.set',{index:0,single:true,shading:'solid',focus:mesh.hash});});
 const exported=await editor.evaluate(()=>frameAI.call('scene.export',{format:'html',includeData:true}));
 const path=join(dir,'player.html');await writeFile(path,Buffer.from(exported.base64,'base64'));
 const player=await session.context.newPage(),errors=[];player.on('pageerror',e=>errors.push(e.message));
 await player.goto(pathToFileURL(path).href);await ready(player);
 const canvas=player.locator('#frame-engine-canvas'),box=await canvas.boundingBox(),x=box.x+box.width*.48,y=box.y+box.height*.48;
 const camera=()=>player.evaluate(()=>Array.from(frameEngine.viewCamera(0).camera)),changed=(a,b)=>a.some((n,i)=>Math.abs(n-b[i])>1e-6);
 const waitChange=async old=>{await player.waitForFunction(a=>frameEngine.viewCamera(0).camera.some((n,i)=>Math.abs(n-a[i])>1e-6),old,{timeout:2500});return camera();};
 const drag=async button=>{await player.mouse.move(x,y);await player.mouse.down({button});await player.mouse.move(x+72,y+39,{steps:5});await player.mouse.up({button});};
 const start=performance.now();let before=await camera();
 for(const button of ['left','middle','right']){await drag(button);const after=await waitChange(before);assert.ok(changed(before,after),button);before=after;}
 await player.mouse.move(x,y);await player.mouse.wheel(0,-160);before=await waitChange(before);
 await canvas.click({position:{x:box.width*.5,y:box.height*.5}});assert.equal(await player.evaluate(()=>selected.size),0,'Taps do not select scene owners');
 // A mounted panel receives its own input. Its viewport listener can consume individual gestures.
 await player.evaluate(()=>{window.removeTestControls=frameControl.register(({root,document})=>{
  const input=document.createElement('button');input.textContent='Control';root.append(input);
  input.onclick=()=>input.dataset.pressed='yes';
  const claimed=e=>e.preventDefault();for(const type of ['wheel','pointerdown'])document.addEventListener(type,claimed,{passive:false});
  return ()=>{for(const type of ['wheel','pointerdown'])document.removeEventListener(type,claimed);};
 });});
 await player.getByRole('button',{name:'Control',exact:true}).click();
 assert.equal(await player.getByRole('button',{name:'Control',exact:true}).getAttribute('data-pressed'),'yes');
 before=await camera();await drag('left');await player.mouse.move(x,y);await player.mouse.wheel(0,170);
 await player.evaluate(()=>new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(resolve))));
 assert.deepEqual(await camera(),before,'Scene Control claimed the pointer and wheel');
 await player.evaluate(()=>window.removeTestControls());await drag('left');before=await waitChange(before);
 await player.evaluate(()=>{window.releaseNavigation=frameControl.register(()=>{}, {defaultNavigation:false});});
 await drag('right');await player.mouse.wheel(0,180);assert.deepEqual(await camera(),before,'Replacement controller owns the viewport without cancelling DOM events');
 await player.evaluate(()=>window.releaseNavigation());await drag('left');before=await waitChange(before);
 const cdp=await session.context.newCDPSession(player);
 const touch=(type,points)=>cdp.send('Input.dispatchTouchEvent',{type,touchPoints:points.map(([id,x,y])=>({id,x,y}))});
 await touch('touchStart',[[0,x,y]]);await touch('touchMove',[[0,x+60,y+30]]);await touch('touchEnd',[]);before=await waitChange(before);
 await touch('touchStart',[[0,x-40,y],[1,x+40,y]]);await touch('touchMove',[[0,x-75,y+8],[1,x+75,y+8]]);await touch('touchEnd',[]);await waitChange(before);
 assert.deepEqual(errors,[]);assert.ok(performance.now()-start<10000);console.log('PASS saved offline HTML: orbit, pan, drag/wheel zoom, touch orbit/pinch, custom controls and no editor selection');
}finally{await session.close();await rm(dir,{recursive:true,force:true});}
    return finalizeCapturedScript("htmlPlayerNavigation", _logs);
  })();
}

async function chooseCameraHDR(page,buffer) {
  await page.evaluate(async () => {
    await frameAI.call('scene.new');
    const mesh = await frameAI.call('scene.create',{type:'cube'});
    await frameAI.call('view.set',{index:0,single:true,focus:mesh.hash,shading:'solid'});
    const camera = await frameAI.call('scene.create',{type:'render',params:{renderer:'Path tracer',realtime:'on',samples:2,environment:'off','resolution x':96,'resolution y':64}});
    await frameAI.call('scene.select',{ids:[camera.hash]});
  });
  await page.locator('#tabAttributes').click();
  const [chooser] = await Promise.all([page.waitForEvent('filechooser'),
    page.locator('[data-field="environment"][data-value="image"]').click({timeout:5000})]);
  await chooser.setFiles({name:'environment.hdr',mimeType:'image/vnd.radiance',buffer});
}

// A Camera can be the only owner of an embedded image. Reuse both file IDs
// on the second open to catch an environment cached across documents.
export async function cameraHDRExchange(page, web, native) {
  const save = async host => (await host('scene.export',{format:'hash',includeData:true})).base64;
  const open = async (host,base64) => host('scene.open',{name:'camera.hash',base64});
  const image = async (src,expected) => {
    const blob = new Blob([Buffer.from(src,'base64')]), map = await H.index(blob);
    assert.ok(map.has(H.K.assets),'Camera image missing from HASH');
    const ids = await H.read(blob,map.get(H.K.assets));
    assert.equal(ids.length,1);
    const entry = map.get(H.address(ids[0],'image'));
    assert.deepEqual(Buffer.from(await H.read(blob,entry)),expected,'Camera HDR bytes changed');
    return {blob,entry};
  };
  const hdr = channel => Buffer.concat([
    Buffer.from('#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 8 +X 16\n'),
    ...Array.from({length:8},()=>Buffer.from([2,2,0,16,144,channel?4:192,144,channel?192:4,144,4,144,129]))
  ]);
  await page.evaluate(()=>{
    const write = GPUQueue.prototype.writeTexture;
    window.restoreHdrProbe = ()=>{GPUQueue.prototype.writeTexture=write;delete window.restoreHdrProbe;delete window.hdrSeen;};
    GPUQueue.prototype.writeTexture = function(dst,data,...rest) {
      const result = write.call(this,dst,data,...rest);
      const t = dst.texture;
      if (t.label==='PT environment HDR' && t.width===16 && t.height===8)
        window.hdrSeen = Array.from(new Uint16Array(data.buffer,data.byteOffset,4));
      return result;
    };
  });
  try {
    const check = async channel => {
      await page.waitForFunction(()=>window.hdrSeen,null,{timeout:15000});
      const expected = [0x2800,0x2800,0x2800,0x3c00];
      expected[channel] = 0x3e00;
      assert.deepEqual(await page.evaluate(()=>window.hdrSeen),expected);
    };
    await chooseCameraHDR(page,hdr(0));
    await check(0);
    const source = await save(web);
    const {blob,entry} = await image(source,hdr(0));
    const replacement = await H.pack({id:entry.id,type:entry.type,value:hdr(1)});
    const changed = new Blob([blob.slice(0,entry.offset-26),replacement.blob,blob.slice(entry.offset+entry.length)]);
    const observations = [];
    for(const [channel,base64] of [source,Buffer.from(await changed.arrayBuffer()).toString('base64')].entries()) {
      const bytes = hdr(channel);
      await open(native,base64);
      for (const pass of ['incoming','reopened']) {
        const status = await native('render.start');
        assert.ok(status.ready);
        const {pixels} = await native('render.pixels',{points:[[.05,.05],[.95,.05],[.5,.5],[.05,.95],[.95,.95]]});
        await native('render.stop');
        const colors = pixels.map(p=>p.rgba);
        assert.equal(colors.length,5);
        if (status.dxr) assert.ok(colors.filter(p=>p[channel]>p[1-channel]+30&&p[channel]>p[2]+30).length>=3,
          'DXR Camera lost HDR channel '+channel+' on '+pass+' '+JSON.stringify(colors));
        console.log('HDR sample',channel,pass,status.dxr,colors[0]);
        observations.push({channel,pass,dxr:status.dxr,colors});
        const saved = await save(native);
        await image(saved,bytes);
        if (pass==='incoming') await open(native,saved);
        else {
          await web('scene.new');
          await open(web,saved);
          await image(await save(web),bytes);
          const output = await web('render.export',{kind:'image',download:false});
          assert.ok(output.bytes>0 && output.width===96 && output.height===64);
          await check(channel);
        }
      }
    }
    console.log('PASS Camera HDR bytes and WebGPU returns',observations.every(r=>r.dxr)?'with four DXR pixel checks':'(DXR unavailable)');
    return observations;
  } finally {
    await page.evaluate(()=>window.restoreHdrProbe());
  }
}

// Verify the actual camera upload, including environment bytes in the offline package.
export async function htmlPlayerHDRChecks(page) {
  const dir = await mkdtemp(join(tmpdir(),'frame-player-hdr-'));
  const capture = () => {
    const write = GPUQueue.prototype.writeTexture;
    window.hdrUploads = [];
    GPUQueue.prototype.writeTexture = function(dst,data,...args) {
      const result = write.call(this,dst,data,...args);
      const t = dst.texture;
      if (t.label === 'PT environment HDR' && t.width === 2 && t.height === 1)
        hdrUploads.push(Array.from(new Uint16Array(data.buffer, data.byteOffset, 8)));
      return result;
    };
  };
  const check = async target => {
    await target.waitForFunction(() => window.hdrUploads?.length > 0, null, {timeout:15000});
    const result = await target.evaluate(async () => {
      const device = frameEngine.renderer.device;
      await device.queue.onSubmittedWorkDone();
      return {pixels:hdrUploads.at(-1),fallback:device.adapterInfo.isFallbackAdapter,core:frameWasm.coreSourceId};
    });
    assert.equal(result.fallback,false);
    assert.deepEqual(result.pixels,[0x3c00,0x3800,0x3400,0x3c00,0x3800,0x3c00,0x4000,0x3c00]);
    return result;
  };
  const context = page.context();
  let player;
  try {
    await page.evaluate(capture);
    await chooseCameraHDR(page, Buffer.concat([
      Buffer.from('#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n'),Buffer.from([128,64,32,129,32,64,128,130])]));
    const editor = await check(page);
    const exported = await page.evaluate(() => frameAI.call('scene.export',{format:'html',includeData:true}));
    const path = join(dir,'player.html');
    await writeFile(path,Buffer.from(exported.base64,'base64'));
    player = await context.newPage();
    await player.addInitScript(capture);
    await context.setOffline(true);
    await player.goto(pathToFileURL(path).href);
    const offline = await check(player);
    assert.deepEqual(offline,editor);
    return {pass:true,checks:[{name:'Camera HDR upload matches the offline Player',pass:true,...editor}]};
  } finally {
    await player?.close();
    await context.setOffline(false);
    await rm(dir,{recursive:true,force:true});
  }
}

export const htmlPlayerBrowserStages = [
  {id: "htmlPlayerHDR", run: htmlPlayerHDRChecks, isolated: true},
  {id: "htmlPlayerPackage", run: htmlPlayerPackageChecks, script: true, isolated: true},
  {id: "htmlPlayerDom", run: htmlPlayerDomChecks, script: true, isolated: true},
  {id: "htmlPlayerNavigation", run: htmlPlayerNavigationChecks, script: true, isolated: true},
];

export const htmlPlayerBrowserChecks = (options = {}) => runBrowserSuite("html-player-browser", htmlPlayerBrowserStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runBrowserSuite("html-player-browser", htmlPlayerBrowserStages, {cli: true, reportFile: "html-player-browser.json"}));
}
