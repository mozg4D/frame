import {isMainModule, runCPUSuite, createCapturedConsole, finalizeCapturedScript} from "./test-policy.mjs";
import assert from "node:assert/strict";
import {readFile} from "node:fs/promises";
import {randomBytes, createHash, webcrypto} from "node:crypto";
import vm from "node:vm";
import {H} from "./hash-codec-fixture.mjs";
import {loadActualBrowserFrameWasmCore} from "./wasm-browser-core.mjs";
import {extractFunction, extractBetween, extractStatement, findCode, hasCode} from "./source-extract.mjs";

// HTML player package
export async function htmlPlayerPackageCPUChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    // Execute the shipped packager/bootstrap with native Blob/URL/crypto and a small HTML DOM adapter.
// HTML parsing uses Python's stdlib parser. Browser CSP, ESM, Workers and WebGPU are separate gates.

const html = await readFile(new URL('../index.html', import.meta.url), 'utf8');
const packagerSource = extractFunction(html, 'createFrameHTMLPackage');
function decodeEntities(s){
  return s.replace(/&(#x[\da-f]+|#\d+|amp|lt|gt|quot|apos);/gi,(_,e)=>{
    const k=e.toLowerCase();
    if(k==='amp')return '&';if(k==='lt')return '<';if(k==='gt')return '>';if(k==='quot')return '"';if(k==='apos')return "'";
    return String.fromCodePoint(k.startsWith('#x')?parseInt(k.slice(2),16):parseInt(k.slice(1),10));
  });
}
function parseHTMLRows(source){
  const rows=[];let i=0,n=source.length,inhead=false;
  while(i<n){
    const lt=source.indexOf('<',i);if(lt<0)break;
    if(source.startsWith('<!--',lt)){const end=source.indexOf('-->',lt+4);i=end<0?n:end+3;continue;}
    if(source.startsWith('<!',lt)||source.startsWith('<?',lt)){const gt=source.indexOf('>',lt+2);i=gt<0?n:gt+1;continue;}
    if(source[lt+1]==='/'){const gt=source.indexOf('>',lt+2),tag=source.slice(lt+2,gt<0?n:gt).trim().toLowerCase();if(tag==='head')inhead=false;i=gt<0?n:gt+1;continue;}
    let p=lt+1;while(p<n&&/[\w-]/.test(source[p]))p++;
    const tag=source.slice(lt+1,p).toLowerCase();if(!tag){i=lt+1;continue;}
    if(tag==='head')inhead=true;
    const attrs={};
    while(p<n){
      while(p<n&&/\s/.test(source[p]))p++;
      if(p>=n||source[p]==='>'||(source[p]==='/'&&source[p+1]==='>')){if(source[p]==='/')p++;if(source[p]==='>')p++;break;}
      let k0=p;while(p<n&&!/[\s=/>]/.test(source[p]))p++;
      const key=source.slice(k0,p).toLowerCase();
      while(p<n&&/\s/.test(source[p]))p++;
      let val='';
      if(source[p]==='='){
        p++;while(p<n&&/\s/.test(source[p]))p++;
        const q=source[p];
        if(q==='"'||q==="'"){const end=source.indexOf(q,++p);val=decodeEntities(source.slice(p,end<0?n:end));p=end<0?n:end+1;}
        else{let v0=p;while(p<n&&!/[\s>]/.test(source[p]))p++;val=decodeEntities(source.slice(v0,p));}
      }
      if(key)attrs[key]=val;
    }
    let text='';
    if(tag==='script'||tag==='style'){
      const re=new RegExp('</'+tag+'\\s*>','i'),m=re.exec(source.slice(p));
      if(m){text=source.slice(p,p+m.index);p=p+m.index+m[0].length;}else{text=source.slice(p);p=n;}
    }
    rows.push({tag,attrs,text,head:inhead});
    i=p;
  }
  return rows;
}

class Element {
  constructor(row) {this.row = row; this.tagName = row.tag.toUpperCase(); this.textContent = row.text; this.removed = false; this.dataset = {};for (const [key, value] of Object.entries(row.attrs)) {if (key.startsWith('data-')) this.dataset[key.slice(5).replace(/-([a-z])/g, (_, c) => c.toUpperCase())] = value;}}
  getAttribute(name) {return Object.hasOwn(this.row.attrs, name) ? this.row.attrs[name] : null;}
  setAttribute(name, value) {this.row.attrs[name] = String(value);}
  get id() {return this.getAttribute('id') || '';}
  get rel() {return this.getAttribute('rel') || '';}
  get content() {return this.getAttribute('content') || '';}
  remove() {this.removed = true;}
}
class Document {
  constructor(source) {
    this.rows = parseHTMLRows(source).map(row => new Element(row));
    this.documentElement = this.rows.find(element => element.tagName === 'HTML');
    this.head = {querySelectorAll: selector => this.querySelectorAll(selector).filter(element => element.row.head)};
  }
  querySelectorAll(selector) {
    const choices = selector.split(',').map(value => value.trim());
    return this.rows.filter(element => !element.removed && choices.some(choice => {
      const match = /^([\w-]+)(?:\[([\w-]+)(?:=["']?([^\]"']*)["']?)?\])?$/.exec(choice);
      assert.ok(match, 'Fixture supports this DOM selector: ' + choice);
      return element.row.tag === match[1] && (!match[2] || Object.hasOwn(element.row.attrs, match[2]) && (match[3] === undefined || element.getAttribute(match[2]) === match[3]));
    }));
  }
  querySelector(selector) {return this.querySelectorAll(selector)[0] || null;}
  getElementById(id) {return this.rows.find(element => !element.removed && element.id === id) || null;}
}
class DOMParser {parseFromString(source) {return new Document(source);}}
const globals = {Blob, URL, TextEncoder, Uint8Array, Map, Set, atob, btoa, crypto: webcrypto, DOMParser};
const factoryContext = vm.createContext({...globals, frameWasm: await loadActualBrowserFrameWasmCore()});
const packager = vm.runInContext(packagerSource + '\ncreateFrameHTMLPackage()', factoryContext);
const source = '<!doctype html><html><head><meta charset="utf-8"><meta name="frame-version" content="Player test"><link rel="manifest" href="manifest.webmanifest"><link rel="icon" href="frame.ico"><style>body{margin:0}</style><script>window.headBoot = !!window.frameHTMLPlayer;</script></head><body><script>window.appBoot = !!window.frameHTMLPlayer;</script></body></html>';
const sourceURL = 'https://frame.example/releases/current/index.html';
const digest = bytes => createHash('sha256').update(bytes).digest('hex');
const report = {pass: false, scope: 'CPU packaging/bootstrap; browser APIs and native rendering not qualified', indexSHA256: digest(html), checks: []};
const check = (name, value, detail) => {assert.ok(value, name + (detail === undefined ? '' : ': ' + JSON.stringify(detail)));report.checks.push({name, pass: true});};
const build = async (scene, {source:shell=source,expectedIdentity,...options} = {}) => (await packager.prepare(shell,expectedIdentity))({sourceURL,scene,name:'scene.hash',...options});
function boot(text) {
  const document = new Document(text), context = vm.createContext({...globals, document, location: new URL('file:///offline/project/player.html')});
  context.window = context;
  for (const script of document.querySelectorAll('script')) if (!script.getAttribute('type') || script.getAttribute('type') === 'text/javascript') vm.runInContext(script.textContent, context, {timeout: 3000});
  return context;
}

for (const size of [0, 1, 2, 3, 4, 16383, 16384, 16385, 196607, 196608, 196609, 1048577]) {
  const bytes = randomBytes(size), result = boot(await (await build(new Blob([bytes]))).text());
  const restored = Buffer.from(await result.frameHTMLPlayer.scene.arrayBuffer());
  check('Binary scene bytes round-trip at size ' + size, restored.length === size && digest(restored) === digest(bytes));
  check('Player flag precedes original head and body scripts at size ' + size, result.headBoot && result.appBoot && result.document.documentElement.getAttribute('data-frame-player') === '');
  assert.equal(result.document.querySelectorAll('script[data-frame-player-bytes]').length, 0, 'Bootstrap releases encoded DOM chunks');
}
const values = {source: '</script><script>window.injected=true</script>', unicode: 'Сцена 🧩', number: -0};
const records = [
  {id: H.K.version, type: H.T.uint32, value: new Uint32Array([1])},
  {id: H.K.parameters, type: H.T.value, value: values},
  {id: H.K.name, type: H.T.text, value: 'Native HASH'},
];
const scene = new Blob((await Promise.all(records.map(record => H.pack(record)))).map(record => record.blob));
const name = 'Scene </script><script>window.injected=true</script> " \' & 🧩.hash';
const bytes = randomBytes(196609), resources = [
  {path: 'models/data.bin', blob: new Blob([bytes])},
  {path: 'models/test%21%25%ce%bb.bin?rev=2', blob: new Blob([bytes])},
  {path: 'plugins/test/plugin.js', blob: new Blob(['export const value = 23;'])},
];
const originalResources = resources.map(resource => ({...resource}));
const links = {roots: {'./assembly.hash': 'parts/assembly.hash'}, values: ['</script>', '🧩']};
const output = await build(scene, {name, resources, links}), text = await output.text(), result = boot(text), player = result.frameHTMLPlayer;
check('Package has the HTML MIME type', output.type === 'text/html');
check('Hostile name remains exact inert data', player.name === name && !result.injected);
check('Embedded link metadata remains exact inert data', JSON.stringify(player.links) === JSON.stringify(links));
check('Native HASH survives packaging byte for byte', digest(Buffer.from(await scene.arrayBuffer())) === digest(Buffer.from(await player.scene.arrayBuffer())));
const reader = H.reader(player.scene), index = await reader.index();
for (const record of records) assert.deepEqual(await reader.read(index.get(record.id)), record.value);
check('Native HASH typed values survive bootstrap', true);
check('Resource inputs retain identity and paths', resources.every((resource, i) => resource.path === originalResources[i].path && resource.blob === originalResources[i].blob));
check('Resource resolves by relative, original absolute and relocated file URL', ['models/data.bin', sourceURL.replace('index.html', 'models/data.bin'), 'file:///offline/project/models/data.bin'].every(path => player.blob(path).size === bytes.length));
check('Percent sign, non-ASCII and escaped punctuation use one relocated resource',
      player.blob('models/test!%25\u03bb.bin?rev=2') === player.blob('models/test%21%25%CE%BB.bin?rev=2'));
assert.throws(() => player.blob('models/test!%25\u03bb.bin?rev=3'), /not embedded/i);
const resourceURL = player.resource('models/data.bin');
check('Resource URL is reused for its canonical path', resourceURL.startsWith('blob:') && resourceURL === player.resource('./models/data.bin'));
check('Native fetch reads exact bytes from the generated Blob URL', digest(Buffer.from(await (await fetch(resourceURL)).arrayBuffer())) === digest(bytes));
check('JavaScript resources have an executable MIME', player.blob('plugins/test/plugin.js').type === 'text/javascript');
assert.throws(() => player.resource('missing.bin'), /not embedded/i);
assert.throws(() => player.blob('https://other.invalid/secret'), /not embedded/i);
assert.throws(() => player.blob('../outside.bin'), /not embedded/i);
check('Missing, foreign and outside-root resource lookups fail explicitly', true);
const policy = result.document.querySelector('meta[http-equiv="Content-Security-Policy"]')?.content || '';
check('Output declares local-only resource policy', /default-src 'none'/.test(policy) && /connect-src blob: data:/.test(policy) && /worker-src blob: data:/.test(policy));
check('Manifest and remote favicon links are absent', !result.document.querySelectorAll('link[href]').some(element => !element.getAttribute('href').startsWith('data:')));
const identity = await packager.sourceIdentity(source);
for (const [left,right] of [
 ['<script id="a" type="bc">1</script>','<script id="ab" type="c">1</script>'],
 ['<script src="a">bc</script>','<script src="ab">c</script>'],
 ['<style>1#x</style>','<style>1#</style><style>x</style>'],
 ['<script>\u{1f9e9}</script>','<script>\u{1f9e8}</script>'],
]) {
 const key=part=>packager.sourceIdentity(source.replace('</head>',part+'</head>'));
 assert.notEqual(await key(left),await key(right));
}
check('Shell identity distinguishes script fields, element boundaries and non-BMP text',true);
await build(scene, {expectedIdentity: identity});
await assert.rejects(() => build(scene, {expectedIdentity: '0'.repeat(64)}), /Frame changed/);
for (const changed of [source.replace('Player test', 'Different version'), source.replace('margin:0', 'margin:1px'), source.replace('window.appBoot =', 'window.otherBoot =')]) await assert.rejects(() => build(scene, {source: changed, expectedIdentity: identity}), /Frame changed/);
check('Exact build identity succeeds and changed release, style or script rejects', true);
await assert.rejects(() => build(scene, {resources: [{path: 'same.js', blob: new Blob(['a'])}, {path: './same.js', blob: new Blob(['b'])}]}), /Duplicate/);
for (const path of ['https://other.invalid/a.js', '../outside.js', 'one.js#fragment']) await assert.rejects(() => build(scene, {resources: [{path, blob: new Blob(['a'])}]}), /Invalid embedded resource/);
check('Conflicting aliases and resources outside the bundle reject before output', true);
await assert.rejects(() => build(scene, {source: source.replace('</head>', '<script src="remote.js"></script></head>')}), /external resource/);
await assert.rejects(() => build(scene, {source: source.replace('</body>', '<img src="remote.png"></body>')}), /external resource/);
await assert.rejects(() => build(scene, {source: source.slice(0, -7)}), /Incomplete/);
await assert.rejects(() => build(scene, {source: text}), /original Frame build/);
check('External shell resources, incomplete HTML and re-exported players reject', true);
// The real application shell must satisfy the same packaging contract; no renderer is invoked.
const nativeIdentity = await packager.sourceIdentity(html);
const full = await (await packager.prepare(html,nativeIdentity))({sourceURL,scene});
check('The complete current Frame shell can be packaged', full.type === 'text/html' && full.size > html.length);
report.pass = true;
console.log(JSON.stringify(report, null, 2));
    return finalizeCapturedScript("htmlPlayerPackageCPU", _logs);
  })();
}

// HTML player runtime
export async function htmlPlayerRuntimeCPUChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    // Execute the shipped Player host/startup/camera/link helpers with CPU host fixtures.

const html = await readFile(new URL('../index.html', import.meta.url), 'utf8');
const extract = (first, next, from = 0) => extractBetween(html, first, next, from);
const checks = [], check = (name, value) => {assert.ok(value, name);checks.push({name, pass: true});};
class Element extends EventTarget {
  constructor(tag, document) {super();this.tagName = tag.toUpperCase();this.ownerDocument = document;this.children = [];this.parentNode = null;this.attributes = {};this.textContent = '';}
  append(...children) {for (const child of children) {child.remove();child.parentNode = this;this.children.push(child);}}
  remove() {if (this.parentNode) this.parentNode.children = this.parentNode.children.filter(child => child !== this);this.parentNode = null;}
  setAttribute(name, value) {this.attributes[name] = value;}
}
class Document extends EventTarget {
  constructor() {super();this.body = new Element('body', this);this.title = 'Frame';}
  createElement(tag) {return new Element(tag, this);}
  getElementById(id) {const visit = node => node.id === id ? node : node.children.map(visit).find(Boolean);return visit(this.body) || null;}
}
const controlSource = extract('const FrameSceneControl=(()=>{', '/* Scene Control runtime.');
const inputSource = extract('function on(kind,type,listener,options){', 'function off(kind,type,listener,options){');
const document = new Document(), window = Object.assign(new EventTarget(), {document, closed: false});
const state = {mounts: 0, cleanup: 0, late: 0, popup: 0, close: 0, geometry: 0, editor: 0, game: 0, lifecycle: 0};
window.open = () => {state.popup++;throw Error('Unexpected popup');};window.close = () => {state.close++;};
const frameWasm = await loadActualBrowserFrameWasmCore();
const context = vm.createContext({window, document, frameWasm, frameHTMLPlayer: {}, Promise, console, Event, createFrameDocumentationGeometry: () => ({installDocumentationGeometry() {state.geometry++;}, documentationWindowFeatures() {state.geometry++;}})});
const control = vm.runInContext(controlSource + '\nFrameSceneControl', context);
const mount = host => {
  assert.equal(host.window, window);assert.equal(host.host, window);assert.equal(host.document, document);
  state.mounts++;host.root.append(document.createElement('button'));return () => {state.cleanup++;};
};
const first = control.register(mount), second = control.register(mount);
await Promise.resolve();
check('Scene Control creates one inline root with independent panel registrations', document.getElementById('frame-player-control').children.length === 2 && state.mounts === 2 && control.inspect().panels === 2);
first();first();
check('Unregister removes one panel and disposes once', state.cleanup === 1 && control.inspect().panels === 1);
control.open();control.open();
check('Opening an inline panel again does not remount existing content', state.mounts === 2 && state.popup === 0 && state.geometry === 0);
control.close();
check('Closing inline panels never closes the player window', state.cleanup === 2 && state.close === 0 && !control.inspect().open);
control.open();await Promise.resolve();
check('Reopen remounts retained registrations once', state.mounts === 3 && control.inspect().panels === 1);
let finish;
const remove = control.register(() => new Promise(resolve => {finish = () => resolve(() => {state.late++;});}));
remove();finish();await Promise.resolve();await Promise.resolve();
check('A late cleanup runs after an asynchronous mount was removed', state.late === 1);
control.reset();control.reset();second();
check('Document reset is idempotent and clears all panels', state.cleanup === 3 && control.inspect().panels === 0 && document.getElementById('frame-player-control').children.length === 0);
context.subscriptions = [];context.targets = kind => [kind === 'document' ? document : window];
const on = vm.runInContext(inputSource + '\non', context);
for (const name of ['keydown', 'keyup', 'click', 'pointerdown', 'pointerup', 'wheel', 'contextmenu']) on('document', name, () => {state.editor++;}, true);
on('window', 'frame-engine-scene', () => {state.lifecycle++;});
document.addEventListener('keydown', () => {state.game++;});
document.dispatchEvent(new Event('keydown'));document.dispatchEvent(new Event('pointerdown'));window.dispatchEvent(new Event('frame-engine-scene'));
check('Player skips editor input while retaining direct scene input and lifecycle events', state.editor === 0 && state.game === 1 && state.lifecycle === 1);
control.register(mount);await Promise.resolve();window.dispatchEvent(new Event('pagehide'));
check('Page retirement cleans inline UI without closing its host', state.cleanup === 4 && state.close === 0 && control.inspect().panels === 0);

const startSource = extract('async function start(){', 'let lastImportReport=null;', findCode(html, 'async function newFile(){').start);
let releaseResources, releaseScene, releaseLoad;
const loadCalls = [], startContext = vm.createContext({frameHTMLPlayer: {name: 'Example.hash', ready: new Promise(resolve => {releaseResources = resolve;}), scene: new Promise(resolve => {releaseScene = resolve;})}, document: {title: 'Frame'}, loadHash: async (...args) => {loadCalls.push(args);await new Promise(resolve => {releaseLoad = resolve;});}});
const start = vm.runInContext(startSource + '\nstart', startContext), pendingStart = start();
await Promise.resolve();check('Player waits for packaged resources before loading HASH', loadCalls.length === 0);
releaseResources();await Promise.resolve();check('Player waits for the embedded HASH Blob', loadCalls.length === 0);
const embeddedScene = new Blob(['scene']);releaseScene(embeddedScene);await new Promise(resolve => setImmediate(resolve));
check('Player forwards the original Blob and name exactly once', loadCalls.length === 1 && loadCalls[0][0] === embeddedScene && loadCalls[0][1] === 'Example.hash');
check('Title is not published before HASH loading completes', startContext.document.title === 'Frame');
releaseLoad();await pendingStart;
check('Player startup completes with the scene title', startContext.document.title === 'Example');
const failure = Error('WebGPU unavailable');startContext.loadHash = async () => {throw failure;};
await assert.rejects(start, error => error === failure);
check('Player startup propagates renderer/HASH loading failures', true);
const catchSource = extractStatement(html, 'api.ready=Promise.all([coreReady,start()]).then(()=>{}).catch(error=>{');
assert.ok(catchSource, 'Shipped ready error handler');
for (const failCore of [true,false]) {
const readyContext = vm.createContext({api: {}, coreReady: failCore ? Promise.reject(failure) : Promise.resolve(), start: () => failCore ? Promise.resolve() : Promise.reject(failure), frameHTMLPlayer: {}, canvas: {dataset: {}}, status: {hidden: true}, fileOperationError() {}});
vm.runInContext(catchSource, readyContext);
await assert.rejects(readyContext.api.ready, error => error === failure);
check((failCore ? 'Core' : 'Renderer') + ' readiness rejects and exposes a visible player failure', readyContext.canvas.dataset.ready === 'error' && !readyContext.status.hidden && readyContext.status.textContent === failure.message);
}

const cameraSource = extract('function nativeCamera(){', 'function nativeSceneEvent(', findCode(html, 'async function getRenderer(').start);
const camera = vm.createContext({frameHTMLPlayer: {}, scene: {center: [15, 25, 50], scale: 0.5}, viewStates: [null,null,null,null], frameViewKind:i=>i, FrameWasmCore:frameWasm, cameraRoll: 0, captureCamera: () => camera.viewStates[0].slice(), defaultCamera: i=>frameWasm.viewCameraMath(8,[i]), viewIndex: 3, activeView: 3, mainActiveView: 3, single: false, viewShadings: [], viewShadingNames: ['solid','wireframe','solid-wire','isoparms','solid-isoparms','off','render','render-wire','render-isoparms'], defaultViewShadings: ['solid-isoparms','isoparms','isoparms','isoparms'], shadingMode: '', restoreCamera(value) {camera.restored = value;}, orbitGeneration: 0, renderViews() {}, window: {dispatchEvent() {}}, CustomEvent: class {}, elementMode: 'object'});
const applyCamera = vm.runInContext(cameraSource + '\napplyNativeCamera', camera);
const saved = new Float64Array(27);saved[2] = 2;saved.set([4, -6, 20, 29, 32, 31, 47, 61, 5], 3);saved[14] = saved[17] = saved[20] = 1;saved[21] = 3;saved[22] = 0;saved.set([1, 2, 0, 3], 23);
applyCamera(saved);
check('Player restores the saved Perspective camera in a single viewport', camera.single && camera.viewIndex === 0 && camera.activeView === 0 && camera.mainActiveView === 0 && camera.restored === camera.viewStates[0] && camera.viewStates[0][2] === saved[2]);
check('Player preserves authored per-view shading', Array.from(camera.viewShadings).join(',') === 'wireframe,solid-wire,solid,isoparms');
assert.deepEqual(Array.from(camera.restored), [0, 0, 2, 2, -3, 2.5, 2, -9, -10, -8, 3.2 + 5.5, 2.5]);
const restoredWorld = vm.runInContext('nativeCamera()', camera);
check('Player preserves world eye, pivot, pan and depth through scene normalization',
  Array.from(saved.slice(0, 12)).every((v, k) => Object.is(restoredWorld[k], v)));

const fileStart = findCode(html, 'const FrameFileSources=(()=>{').start;
const exportSource = extract('async function exportResources(add){', 'function inspect(){', fileStart);
const sha256 = async bytes => createHash('sha256').update(bytes).digest('hex');
function linkedHarness() {
  const author = {documentToken: 'one'}, files = new Map(), entries = new Map(), data = new Map(), nodes = [
    {nativeHash: 'owner-a', type: 'instance', params: {file: 'a.hash'}},
    {nativeHash: 'owner-a-again', type: 'instance', params: {file: 'a.hash'}},
    {nativeHash: 'owner-b', fileSource: 'source-a', fileMount: 'nested', type: 'instance', params: {file: 'b.gltf'}},
    {nativeHash: 'owner-b-top', fileMount: 'asset-folder', type: 'instance', params: {file: 'b.gltf'}},
  ];
  const a = {descriptor: 'a', root: 'root-a', token: 'source-a', primaryVersion: 'a-version', dependencies: []};
  const b = {descriptor: 'b', root: 'root-b', token: 'source-b', primaryVersion: 'b-version', dependencies: [{descriptor: 'data', uri: 'buffer.bin', digest: createHash('sha256').update('binary data').digest('hex')}]};
  files.set('a', new File(['native a'], 'a.hash'));files.set('b', new File(['native b'], 'b.gltf'));files.set('data', new File(['binary data'], 'buffer.bin'));
  entries.set('a.hash', a);entries.set('b.gltf', b);
  const host = {nodes, Blob, FrameAuthorData: author, flush: async () => {}, entry: node => entries.get(node.params.file), fileAt: async descriptor => files.get(descriptor), createFrameFileIndex: () => ({read: async () => ({version: 'a-version'})}), fingerprint: async () => 'b-version', sha256};
  const capture = Function('host', 'with(host){' + exportSource + ';return exportResources;}')(host);
  return {author, files, nodes, entries, data, host, capture, add: async (path, blob) => {assert.ok(!data.has(path));data.set(path, blob);}};
}
const linked = linkedHarness(), before = JSON.stringify(linked.nodes), links = await linked.capture(linked.add);
check('Repeated file instances share one embedded source', links.files.length === 2 && links.roots[JSON.stringify(['', 'a.hash'])] === 0 && links.roots[JSON.stringify(['asset-folder', 'b.gltf'])] === 1);
check('Nested file instances retain source-specific resolution', links.files[0].children[JSON.stringify(['nested', 'b.gltf'])] === 1 && links.files[1].dependencies['buffer.bin'] === '__frame_files__/1/resource-0');
check('Linked source and companion bytes are captured exactly', await linked.data.get('__frame_files__/0/a.hash').text() === 'native a' && await linked.data.get('__frame_files__/1/b.gltf').text() === 'native b' && await linked.data.get('__frame_files__/1/resource-0').text() === 'binary data');
check('Linked-file export does not rewrite authored owner paths', JSON.stringify(linked.nodes) === before);
const changed = linkedHarness();changed.files.set('data', new File(['changed bytes'], 'buffer.bin'));
await assert.rejects(() => changed.capture(changed.add), /Linked resource changed/);
const stale = linkedHarness();stale.entries.get('a.hash').primaryVersion = 'old-version';
await assert.rejects(() => stale.capture(stale.add), /Linked file changed/);
const replaced = linkedHarness();replaced.host.fileAt = async descriptor => {replaced.author.documentToken = 'replacement';return replaced.files.get(descriptor);};
await assert.rejects(() => replaced.capture(replaced.add), /Scene changed/);
const unresolved = linkedHarness();unresolved.entries.get('a.hash').root = null;
await assert.rejects(() => unresolved.capture(unresolved.add), /not ready/);
check('Unresolved, changed companion, stale source and replaced document reject export', true);

const descriptorSource = extract('function descriptor(n){', 'function watch(){', fileStart);
const playbackHost = {
  framePlayer: true, window: {frameHTMLPlayer: {links}}, definitions: new Map([['source-a', {descriptor: {kind: 'embedded', index: 0}}]]),
  frameIsModelFile: value => /\.(?:hash|gltf)$/.test(value),
};
const descriptor = Function('host', 'with(host){' + descriptorSource + '\nreturn descriptor;}')(playbackHost);
const switched = {nativeHash: 'copied-owner', params: {file: 'a.hash'}};
assert.equal(descriptor(switched).index, 0);
switched.params.file = 'b.gltf';switched.fileMount = 'asset-folder';
assert.equal(descriptor(switched).index, 1);
switched.params.file = 'unknown.gltf';assert.throws(() => descriptor(switched), /not embedded/);
switched.params.file = 'b.gltf';delete switched.fileMount;assert.throws(() => descriptor(switched), /not embedded/);
check('Player file selection uses the captured path and mount, including copied and switched instances', true);
assert.equal(descriptor({fileSource: 'source-a', fileMount: 'nested', params: {file: 'b.gltf'}}).index, 1);
assert.throws(() => descriptor({fileSource: 'source-a', fileMount: 'other', params: {file: 'b.gltf'}}), /not embedded/);
check('Nested player file selection cannot reuse a different child path or grant', true);

const fileReadSource = extract('async function fileAt(d){', 'async function sha256(bytes){', fileStart);
const dependencySource = extract('async function readDependency(descriptor,uri,signature){', 'async function ensureChildren(', fileStart);
const ensureSource = extract('async function ensure(e,ancestry,visited){', 'let flushPromise=', fileStart);
function readHarness(uri) {
  const source = new File(['linked glTF'], 'fixture.gltf', {lastModified: 1}), calls = [], captures = new Map();
  const e = {descriptor: {kind: 'picked', mount: 'picked-folder', path: source.name, key: 'fixture'}, dependencies: [], dirty: true};
  const host = {
    File, Blob, URL, crypto: webcrypto, DOMException, sha256, FrameAuthorData: {documentToken: 'original'},
    FrameHash: {newId: () => 'native-root'},
    nodes: [{type: 'instance', params: {file: source.name}}], definitions: new Map(), picked: new Map(), ownedMaterials: new Set(), ownedAssets: new Set(),
    pickedFile: descriptor => {if (descriptor.path === source.name) return source;throw new DOMException('Image does not exist', 'NotFoundError');},
    relativeLocal: (descriptor, path) => ({...descriptor, path, key: path}),
    fetch: async url => {calls.push(String(url));assert.ok(String(url).startsWith('blob:'));return fetch(url);},
    FrameValue: H.values, fingerprint: async () => 'fixture-version', ensureChildren: async () => {},
    FrameSpline: {request() {}, flush: async () => {}}, frameSyncEngineVisibility() {}, errorText: error => error.message,
    window: {frameEngine: {
      loadFileSource: async (file, options) => {
        assert.equal(file, source);
        try {const bytes = await options.readResource(uri);assert.ok(bytes.length);await options.readResource(uri);}
        catch (error) {if (error.name !== 'NotFoundError') throw error;}
        return {materials: [], assets: []};
      }, loadLibraryObjects: async () => {}, replicaQueue: Promise.resolve(), draw: async () => {},
    }},
    entry: () => e,
  };
  const helpers = Function('host', 'with(host){' + fileReadSource + dependencySource + ensureSource + exportSource + '\nreturn {fileAt,metadata,resourceDescriptor,ensure,exportResources};}')(host);
  host.flush = () => helpers.ensure(e, new Set(), new Set());
  return {e, calls, captures, helpers, host, capture: () => helpers.exportResources(async (path, blob) => {captures.set(path, blob);})};
}
const oldBlob = URL.createObjectURL(new Blob(['ephemeral companion bytes']));
let blobLinked;
try {
  blobLinked = readHarness(oldBlob);
  const packagedLinks = await blobLinked.capture();
  check('Linked loading records blob companions once with an immutable key and exact digest', blobLinked.e.dependencies.length === 1 && blobLinked.e.dependencies[0].descriptor.kind === 'blob' && blobLinked.e.dependencies[0].signature === oldBlob && blobLinked.e.dependencies[0].digest === await sha256(Buffer.from('ephemeral companion bytes')) && blobLinked.calls.length === 2);
  assert.equal(blobLinked.e.version, await sha256(H.values.encode(['fixture-version', [oldBlob, blobLinked.e.dependencies[0].digest]])));
  const resource = packagedLinks.files[0].dependencies[oldBlob];
  check('Linked export captures session blob bytes under an embedded resource path', await blobLinked.captures.get(resource).text() === 'ephemeral companion bytes');
  URL.revokeObjectURL(oldBlob);
  const restore = {File, window: {frameHTMLPlayer: {links: packagedLinks, blob: path => blobLinked.captures.get(path)}}, fetch: () => {throw Error('Unexpected external fetch');}};
  const helpers = Function('host', 'with(host){' + fileReadSource + '\nreturn {fileAt,metadata,resourceDescriptor};}')(restore);
  const resolved = helpers.resourceDescriptor({kind: 'embedded', index: 0}, oldBlob);
  check('Player resolves an expired original blob URL from packaged companion bytes', resolved.kind === 'embedded-resource' && await (await helpers.fileAt(resolved)).text() === 'ephemeral companion bytes' && await helpers.metadata(resolved) === resolved.key);
  assert.equal(helpers.resourceDescriptor({kind: 'embedded', index: 0}, 'data:image/png;base64,AA=='), null);
  assert.throws(() => helpers.resourceDescriptor({kind: 'embedded', index: 0}, 'blob:unpackaged'), /not embedded/);
  check('Inline data remains self-contained and an unknown blob dependency fails visibly', true);
} finally {URL.revokeObjectURL(oldBlob);}
const missingImage = readHarness('missing.png');
await assert.rejects(missingImage.capture, /Linked resources are missing: missing\.png/);
check('A missing optional glTF image accepted by the loader is recorded and blocks HTML export', missingImage.e.root === 'native-root' && missingImage.e.missing.join(',') === 'missing.png' && missingImage.captures.size === 0);

globalThis.frameWasm = await loadActualBrowserFrameWasmCore();
const assetsSource = extract('function framePlayerAssets(root,owners){', 'async function frameSaveHTML(');
const playerAssets = Function('FrameValue', assetsSource + '\nreturn framePlayerAssets;')(H.values);
const declaration = data => ({kind: 'opaque', name: 'Game assets', payload: {format: 'frame.player-assets', version: 1, data}});
const declared = playerAssets({records: [declaration({resources: ['game/one.bin'], plugins: ['atomic'], stock: ['human']})]}, [
  {authorData: {records: [declaration({resources: ['game/one.bin', 'game/two.bin'], plugins: ['atomic'], stock: ['car']})]}},
  {fileSource: 'inert-linked-source', authorData: {records: [declaration({resources: ['unreachable.bin']})]}},
]);
assert.deepEqual(declared, {resources: ['game/one.bin', 'game/two.bin'], plugins: ['atomic'], stock: ['human', 'car']});
for (const data of [{resources: null}, {plugins: ['BAD']}, {stock: ['unknown']}, {resources: ['a\\b']}, {unexpected: []}]) assert.throws(() => playerAssets({records: [declaration(data)]}, []), /Invalid Player/);
check('Dynamic asset declarations deduplicate, exclude inert linked programs and validate their shape', true);

const saveSource = extract('async function frameSaveHTML(', 'async function saveSceneFile(');
function exportHarness() {
  const calls = [], requests = [], packed = [], source = 'current-source', scene = new Blob(['native scene']), root = {records: [declaration({resources: ['game/one.bin'], plugins: ['atomic']})]};
  const host = {
    Blob, URL, sceneFileName: 'original.hash', document: {baseURI: 'https://frame.example/app/index.html', querySelector: () => ({content:'test-integrity'})}, frameHTMLSourceIdentity: Promise.resolve('same-build'),
    FrameFontPack: {needs: () => false},
    framePlayerAssets: playerAssets,
    fetch: async url => {url = String(url);requests.push(url);return {ok: true, type: 'basic', url, text: async () => url.endsWith('index.html') ? source : 'resource', blob: async () => new Blob(['resource'])};},
    FrameHTMLPackage: {prepare: async (value,expected) => {
      if(value!==source||expected!=='same-build')throw Error('Frame changed');
      calls.push('prepare');
      return async data => {packed.push(data);return new Blob(['standalone html'], {type:'text/html'});};
    }},
    FrameAuthorData: {documentToken: 'original-document', root: () => root},
    nodes: [{type: 'cube', params: {}, tags: []}],
    FrameScenePrograms: {exportPlans: () => [{name: 'Game', availability: 'available'}]},
    FrameFileSources: {flush: async () => {calls.push('files-ready');}, exportResources: async add => {calls.push('files');await add('__frame_files__/0/part.hash', new Blob(['part']));return {roots: {}, files: []};}},
    FramePlugins: {flush: async () => {calls.push('plugins-ready');}, exportResources: async (add, extra) => {calls.push('plugins:' + extra.join(','));await add('plugins/index.json', new Blob(['[]'], {type: 'application/json'}));}},
    frameMaterialState: () => ({assets: [{path: 'textures/one.png'}]}), frameMaterialAssets: new Map(),
    window: {frameEngine: {fileEditStamp: 11, animationFlush: async () => {calls.push('animation-ready');}, saveHash: async () => {calls.push('hash');return scene;}}},
  };
  const context = vm.createContext(host), save = vm.runInContext(saveSource + '\nframeSaveHTML', context);
  return {host, calls, requests, packed, source, scene, root, save};
}
const exported = exportHarness();const exportedBlob = await exported.save('Exported.html');
check('HTML export captures the native HASH after readiness and carries plugin/link assets', exported.calls.join(',') === 'prepare,files-ready,animation-ready,plugins-ready,hash,files,plugins:atomic' && exported.packed[0].scene === exported.scene && exportedBlob.type === 'text/html' && exported.packed[0].name === 'Exported.hash');
check('HTML export avoids a second core', !exported.packed[0].resources.some(resource => resource.path === 'wasm/frame-core.wasm'));
check('HTML export includes declared dynamic assets and material paths', exported.packed[0].resources.some(resource => resource.path === 'game/one.bin') && exported.packed[0].resources.some(resource => resource.path === 'textures/one.png'));
const mismatch = exportHarness();mismatch.host.frameHTMLSourceIdentity = 'different-build';
await assert.rejects(mismatch.save, /Frame changed/);check('Source mismatch stops export before scene serialization', mismatch.calls.length === 0);
const cached = exportHarness();cached.host.fetch = async url => {if (String(url).endsWith('index.html')) throw Error('offline');return {ok: true, type: 'basic', url: String(url), blob: async () => new Blob(['cached resource'])};};
cached.host.caches = {keys: async () => ['frame-cached'], open: async () => ({match: async () => ({ok: true, text: async () => cached.source})})};
await cached.save();check('The exact cached Frame build can provide an offline source', cached.packed.length === 1);
const changing = exportHarness();changing.host.window.frameEngine.saveHash = async () => {changing.host.window.frameEngine.fileEditStamp++;return changing.scene;};
await assert.rejects(changing.save, /Scene changed/);check('Editing during HASH capture rejects the export before packaging', changing.packed.length === 0);
const invalidProgram = exportHarness();invalidProgram.host.FrameScenePrograms.exportPlans = () => [{name: 'Broken', availability: 'unavailable', error: {message: 'Missing source'}}];
await assert.rejects(invalidProgram.save, /Scene Control Broken: Missing source/);check('Unavailable executable programs reject before exporting an incomplete player', !invalidProgram.calls.includes('hash'));
const outside = exportHarness();outside.root.records = [declaration({resources: ['https://elsewhere.invalid/resource.bin']})];
await assert.rejects(outside.save, /must stay inside/);check('Dynamic asset declarations cannot escape the captured application', !outside.requests.some(url => url.includes('elsewhere.invalid')));

const saveFileSource = extract('async function saveSceneFile(', "$('btnNew').onclick=");
function saveFileHarness(mode = 'picker') {
  const original = {name: 'original.hash'}, writes = [], errors = [], calls = {saved: 0, close: 0, abort: 0, reset: 0, recent: 0, clicked: 0}, timers = [];
  const output = new Blob(['html'], {type: 'text/html'}), chosen = {name: 'player.html', createWritable: async () => ({write: async blob => {writes.push(blob);}, close: async () => {calls.close++;}, abort: async () => {calls.abort++;}})};
  const picker = async () => {if (mode === 'cancel') throw Object.assign(Error('Cancelled'), {name: 'AbortError'});return chosen;};
  const host = {
    URL, Blob, Promise, sceneFileName: original.name, sceneFileHandle: original, lastSavedFormat: 'hash', closeMenu() {},
    window: {showSaveFilePicker: mode === 'download' ? undefined : picker}, showSaveFilePicker: picker,
    frameSaveHTML: async () => {calls.saved++;return output;},
    frameNativeFileTask: async (operation, options) => {await options?.prepare?.();return operation();},
    fileOperationError: error => {errors.push(error);},
    FrameProjectFile: {reset: () => {calls.reset++;}}, rememberSceneFile: () => {calls.recent++;}, frameSetSceneFileName: name => {host.sceneFileName = name;},
    document: {createElement: () => ({click: () => {calls.clicked++;}, remove() {}}), body: {append() {}}},
    setTimeout: callback => {timers.push(callback);},
  };
  const run = Function('host', 'with(host){' + saveFileSource + '\nreturn saveSceneFile;}')(host);
  return {host, run, calls, writes, errors, original, output, timers};
}
for (const mode of ['picker', 'download']) {
  const target = saveFileHarness(mode);await target.run({as: true, format: 'html', download: mode === 'download'});
  check('HTML ' + mode + ' export preserves the bound HASH, title and save format', target.errors.length === 0 && target.host.sceneFileHandle === target.original && target.host.sceneFileName === 'original.hash' && target.host.lastSavedFormat === 'hash' && target.calls.reset === 0 && target.calls.recent === 0);
  check('HTML ' + mode + ' export writes/downloads exactly once', target.calls.saved === 1 && (mode === 'picker' ? target.writes[0] === target.output && target.calls.close === 1 : target.calls.clicked === 1));
  for (const callback of target.timers) callback();
}
const cancelled = saveFileHarness('cancel');await cancelled.run({as: true, format: 'html'});
check('Cancelled HTML picker preserves binding and performs no serialization', cancelled.calls.saved === 0 && cancelled.host.sceneFileHandle === cancelled.original && cancelled.errors[0]?.name === 'AbortError');

console.log(JSON.stringify({pass: true, scope: 'CPU host fixtures; no browser or native GPU claim', indexSHA256: createHash('sha256').update(html).digest('hex'), checks}, null, 2));
    return finalizeCapturedScript("htmlPlayerRuntimeCPU", _logs);
  })();
}

// HTML player environment
export async function htmlPlayerEnvironmentCPUChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    // Execute the shipped environment loader/decoder with Blob and image host fixtures.
// This checks format routing, bounded reads and cleanup, not browser image decoding.

const html=await readFile(new URL('../index.html',import.meta.url),'utf8');
const decodeRGBESource=extractFunction(html,'decodeRGBE');
const envSource=extractBetween(html,'async updateEnvironment(envMode, envAssetId, envAsset, lights) {','if (this.envTex) releaseGPU(this.envTex);');
const checks=[],check=(name,value)=>{assert.ok(value,name);checks.push({name,pass:true});};
const radiance=signature=>{
  const head=new TextEncoder().encode(signature+'\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n');
  const px=Uint8Array.of(128,64,32,129,32,64,128,130);
  const out=new Uint8Array(head.length+px.length);out.set(head);out.set(px,head.length);return out;
};
const frameWasm=await loadActualBrowserFrameWasmCore();
const decodeRGBE=vm.runInNewContext(decodeRGBESource+'\ndecodeRGBE',{frameWasm});

for(const signature of ['#?RADIANCE','#?RGBE']){
 const image=decodeRGBE(radiance(signature));
 check(signature+' decodes through the shipped HDR codec',image&&image.width===2&&image.height===1&&Array.from(image.data).join(',')==='1,0.5,0.25,1,0.5,1,2,1');
}
check('Non-HDR bytes return null without throwing',decodeRGBE(Uint8Array.of(137,80,78,71,13,10,26,10,0,0,0,0))===null);
const hdrRows=(size,pixels,magic='#?RGBE')=>Uint8Array.from([...new TextEncoder().encode(magic+'\r\nFORMAT=32-bit_rle_rgbe\r\n\r\n'+size+'\r\n'),...pixels]);
const line=(r,e=129)=>[2,2,0,2,130,r,130,64,130,32,130,e];
for(const sign of ['-','+']){
 const bytes=hdrRows(sign+'Y 2 +X 2',[...line(128),...line(32)]);
 const expected=sign==='-'?'1,0.25':'0.25,1';
 for(const image of [decodeRGBE(bytes),frameWasm.decodeRGBE(bytes)]){
  check(sign+'Y short RLE scanlines preserve screen order',image&&[image.data[0],image.data[8]].join(',')===expected);
 }
}
check('Camera texture bounds very bright HDR channels',decodeRGBE(hdrRows('-Y 1 +X 2',line(255,255))).data[0]===60000);
for(const [label,bytes] of [
 ['bad signature',hdrRows('-Y 1 +X 2',line(128),'#?x')],
 ['extra resolution tokens',hdrRows('-Y 1 +X 2 extra',line(128))],
 ['width mismatch',hdrRows('-Y 1 +X 3',line(128))],
 ['zero run',hdrRows('-Y 1 +X 2',[2,2,0,2,0,128,...line(128).slice(6)])],
 ['long run',hdrRows('-Y 1 +X 2',[2,2,0,2,131,128,...line(128).slice(6)])],
 ['short literal',hdrRows('-Y 1 +X 2',[2,2,0,2,2,128])],
 ['truncated scanline',hdrRows('-Y 1 +X 2',line(128).slice(0,-1))]
])check('Camera rejects HDR with '+label,decodeRGBE(bytes)===null);
check('Oversized HDR dimensions are rejected safely',decodeRGBE(new TextEncoder().encode('#?RADIANCE\n\n-Y 9999 +X 9999\n'))===null);
check('Environment loader checks Radiance magic bytes before falling back to LDR image decode',hasCode(envSource,'envAsset.bytes[0] === 35 && envAsset.bytes[1] === 63')&&hasCode(envSource,'decodeRGBE(envAsset.bytes)'));
check('Environment loader converts LDR image sRGB pixels to linear float and caps resolution',hasCode(envSource,'host.loadImage(envAsset.url)')&&hasCode(envSource,'Math.min(512,')&&hasCode(envSource,'Math.pow((s + 0.055) / 1.055, 2.4)'));
// Match the original 256x128 PWA dome including both CDFs and the Float64 weight.
const env=vm.runInNewContext('({'+envSource+'return {half,cdf,totalWeight};}})',{frameWasm,decodeRGBE});
for(const [label,mode,lights,digest] of [
 ['Studio with panels','default',[],'c6ec6401d42e7a8e73cf18d06d41fbb9876129b88c157dfeea1e95fec4e7ead5'],
 ['Sky under user lights','default',[{energy:0}],'b3ef0d02e68ff9c1b9970f9116e543929dd1add90a7ff466243dd34327a1249d'],
 ['Off','off',[],'d24242a270f3b0de1eb9d7252a92a6dca95e0d47b66f5586a4af98040b385ae7']
]){
 const {half,cdf,totalWeight}=await env.updateEnvironment(mode,null,null,lights);
 check(label+' matches original environment pixels and sampling weights',
   createHash('sha256').update(half).update(cdf).update(Float64Array.of(totalWeight)).digest('hex')===digest);
}
const image=await env.updateEnvironment('image','asset',{bytes:radiance('#?RADIANCE')},[]);
check('HDR image keeps its own linear pixels',image.half.length===8&&image.half[0]===0x3c00&&image.half[1]===0x3800);
const panels=frameWasm.pathLights();
check('Three finite studio emitters retain their angular extent and flux',panels.length===3&&
 panels.every((l,i)=>l.halfAngle===[6.5,22,18][i]*Math.PI/180&&l.flux===[2.85,1.25,1.45][i]&&
 Math.abs(Math.hypot(...l.dir)-1)<1e-14));
assert.throws(()=>frameWasm.packEnvF16Cdf(null,0xffffffff,0xffffffff,1),/bounds/);

console.log(JSON.stringify({pass:true,scope:'CPU HDR codec and path-tracer environment loader contract; no browser or GPU claim',indexSHA256:createHash('sha256').update(html).digest('hex'),checks},null,2));
    return finalizeCapturedScript("htmlPlayerEnvironmentCPU", _logs);
  })();
}

export const htmlPlayerCpuStages = [
  {id: "htmlPlayerPackageCPU", run: htmlPlayerPackageCPUChecks},
  {id: "htmlPlayerRuntimeCPU", run: htmlPlayerRuntimeCPUChecks},
  {id: "htmlPlayerEnvironmentCPU", run: htmlPlayerEnvironmentCPUChecks},
];

export const htmlPlayerCpuChecks = (options = {}) => runCPUSuite("html-player-cpu", htmlPlayerCpuStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runCPUSuite("html-player-cpu", htmlPlayerCpuStages, {cli: true, reportFile: "html-player-cpu.json"}));
}
