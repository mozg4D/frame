import {isMainModule, runCPUSuite, createCapturedConsole, createScopedProcess, finalizeCapturedScript} from "./test-policy.mjs";
import assert from "node:assert/strict";
import * as sync from "./documentation-source.mjs";
import {session, rebase, installDocumentationWindow, openPopupFixture, editorSource as source, history, documentationWindowFeatures, installDocumentationGeometry, inlineSource} from "./documentation-source.mjs";
import {readFile} from "node:fs/promises";
import vm from "node:vm";
import {FrameValue} from "./hash-codec-fixture.mjs";
import {performance as _imp1_performance} from "node:perf_hooks";
import {spawnSync} from "node:child_process";
import {fileURLToPath} from "node:url";
import {createHash} from "node:crypto";
import {extractBetween, findCode, hasCode} from "./source-extract.mjs";
import fs from "node:fs";

// --- documentation-sync.mjs ---
export async function documentationSyncChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const checks=[];function check(name,fn){fn();checks.push(name);}
function setup(text='abcdef'){const sent=[],states=[],s=session({send:m=>sent.push(m),changed:m=>states.push(m)});s.snapshot({text,version:'scene:0'});return {s,sent,states};}
check('disjoint edits rebase without replacing either author',()=>{assert.equal(rebase('abcdef','Abcdef','abcdeF'),'AbcdeF');assert.equal(rebase('abcdef','abcdeF','Abcdef'),'AbcdeF');assert.throws(()=>rebase('abc','aXbc','aYbc'),/overlap/);});
check('normal realtime input and own broadcast before ack',()=>{const {s,sent}=setup();s.input('Abcdef');assert.equal(sent.length,1);s.snapshot({text:'Abcdef',version:'scene:1'});s.reply({id:1,ok:true,state:{text:'Abcdef',version:'scene:1'}});assert.equal(s.state.pending,null);assert.equal(s.state.fault,'');});
check('typing while queued retains subsequent edit and sends next revision',()=>{const {s,sent}=setup();s.input('Abcdef');s.input('AbcdeF');s.reply({id:1,ok:true,state:{text:'Abcdef',version:'scene:1'}});assert.equal(sent[1].text,'AbcdeF');assert.equal(sent[1].version,'scene:1');});
check('CAS conflict disjoint edits rebase and retry with current version',()=>{const {s,sent}=setup();s.input('Abcdef');s.snapshot({text:'abcdeF',version:'scene:1'});s.reply({id:1,ok:false,code:'CONFLICT'});assert.equal(sent[1].text,'AbcdeF');assert.equal(sent[1].version,'scene:1');});
check('overlap never silently overwrites and retains draft',()=>{const {s,sent}=setup();s.input('Xbcdef');s.snapshot({text:'Ybcdef',version:'scene:1'});s.reply({id:1,ok:false,code:'CONFLICT'});assert.match(s.state.fault,/overlap/);assert.equal(s.state.draft,'Xbcdef');assert.equal(sent.length,1);});
check('scene-switch pending draft cannot write into new scene',()=>{const {s,sent}=setup();s.input('local');s.snapshot({text:'new scene',version:'other:0'});s.reply({id:1,ok:false,code:'CONFLICT'});assert.match(s.state.fault,/Scene changed/);assert.equal(s.state.draft,'local');assert.equal(sent.length,1);});
check('clean editor follows scene switch and stale snapshots ignored',()=>{const {s}=setup();s.snapshot({text:'new',version:'scene:2'});s.snapshot({text:'stale',version:'scene:1'});assert.equal(s.state.draft,'new');s.snapshot({text:'different',version:'other:0'});assert.equal(s.state.draft,'different');});
check('failure and disconnect retain unsaved text',()=>{const {s}=setup();s.input('local');s.reply({id:1,ok:false,error:'too large'});assert.equal(s.state.draft,'local');assert.match(s.state.fault,/too large/);s.disconnect();assert.equal(s.state.draft,'local');});
check('whitespace normalization acknowledgement does not loop',()=>{const {s,sent}=setup();s.input(' \n');s.reply({id:1,ok:true,state:{text:'',version:'scene:1'}});assert.equal(s.state.draft,'');assert.equal(sent.length,1);});
console.log(JSON.stringify({pass:true,checks},null,2));
    return finalizeCapturedScript("documentationSync", _logs, _exitCode);
  })();
}

// --- documentation-button-state.mjs ---
export async function documentationButtonStateChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // CPU regression for markup and host visibility. Does not qualify native UI/GPU.



const html = await readFile(new URL('../index.html', import.meta.url), 'utf8');
const markup = html.match(/<button\b[^>]*id="btnDocs"[^>]*>[\s\S]*?<\/button>/)?.[0];
assert.ok(markup, 'Doc toolbar button exists');
assert.match(markup, />Doc<\/button>$/, 'Visible caption is Doc');
assert.match(markup, /title="Doc"/, 'Tooltip is Doc');
assert.ok(!/\bhidden\b/.test(markup), 'Docs markup is visible before module initialization');
const button = {hidden: false};
const events = new EventTarget(), host = new EventTarget();
const opened = []; let focused = 0, text = '';
host.open = (url, name, features) => {const child = {closed: false, focus() {focused++;}}; opened.push({url, name, features, child}); return child;};
host.alert = () => {throw Error('Unexpected popup failure');};
const start = performance.now();
installDocumentationWindow({openPopup:openPopupFixture,button, events, host, read: () => ({text, version: 'scene:0'}), write: async () => {throw Error('Opening Docs must not write documentation');}});
assert.equal(button.hidden, false, 'Empty documentation does not hide the button');
button.onclick();
assert.equal(opened.length, 1, 'Empty documentation opens a window');
assert.equal(opened[0].url.protocol, 'blob:');
assert.ok(opened[0].url.hash.length > 1, 'Popup has a unique connection token');
button.onclick();
assert.equal(opened.length, 1, 'Repeated click reuses the window');
assert.equal(focused, 1, 'Repeated click focuses the window');
for (const value of ['First text', '', 'New text', '']) {text = value; events.dispatchEvent(new Event('frame-documentation-change')); assert.equal(button.hidden, false, 'Visibility is independent of document text');}
opened[0].child.closed = true;
button.onclick();
assert.equal(opened.length, 2, 'Empty documentation reopens after closing');
assert.notEqual(opened[0].name, opened[1].name, 'New popup gets a fresh connection');
const ms = performance.now() - start;
assert.ok(ms < 1000, 'Visibility and window lifecycle complete within 1000 ms');
console.log(JSON.stringify({pass: true, assertions: 17, ms, budgetMs: 1000, scope: 'CPU markup and host lifecycle; not native browser/GPU'}, null, 2));
    return finalizeCapturedScript("documentationButtonState", _logs, _exitCode);
  })();
}

// --- documentation-empty-editor.mjs ---
export async function documentationEmptyEditorChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // Actual editor module and sync with minimal CPU DOM/port fixtures. No GPU claim.





class Target {
  listeners = new Map();
  addEventListener(name, fn) {const a = this.listeners.get(name) || []; a.push(fn); this.listeners.set(name, a);}
  fire(name, e = {}) {for (const fn of this.listeners.get(name) || []) fn(e);}
}
const win = new Target(), area = new Target(), sent = [], output = {hidden: true, dataset: {}}, saved = new Map();
Object.assign(area, {value: '', disabled: true, readOnly: false, selectionStart: 0, selectionEnd: 0, selectionDirection: 'none',
  setRangeText(text, start, end) {this.value = this.value.slice(0, start) + text + this.value.slice(end);},
  setSelectionRange(start, end, direction) {Object.assign(this, {selectionStart: start, selectionEnd: end, selectionDirection: direction});}});
win.sessionStorage = {getItem: k => saved.get(k) ?? null, setItem: (k,v) => saved.set(k,v), removeItem: k => saved.delete(k)};
const opener = {closed: false, postMessage() {}}, port = {postMessage: m => sent.push(structuredClone(m)), close() {}};
const context = vm.createContext({...sync, history, performance, installDocumentationGeometry() {}, document: {querySelector: s => s === 'textarea' ? area : output}, window: win, opener,
  location: {hash: '#test', origin: 'https://frame.example'}, setInterval() {}, setTimeout, clearTimeout});
vm.runInContext(source.replace(/^import[^\n]*\n/gm, ''), context);
const check = (name, actual, expected = true) => {assert.deepEqual(actual, expected, name); checks.push(name);};
const checks = [], start = performance.now();
const receive = data => port.onmessage({data});
const snapshot = (text, version) => receive({kind: 'snapshot', state: {text, version}});
const input = text => {area.value = text; area.fire('input');};
const ack = (id, text, version) => receive({kind: 'reply', id, ok: true, state: {text, version}});
check('Editor waits for its initial connection', area.disabled);
win.fire('message', {source: opener, origin: 'https://frame.example', data: {kind: 'frame-docs-connect', token: 'test'}, ports: [port]});
snapshot('', 'first:0');
check('Initial empty document is enabled', area.disabled, false);
check('Initial empty document is writable', area.readOnly, false);
input('First text Ω');
check('First user input is sent from empty document', sent[0].text, 'First text Ω');
check('First write uses current scene version', sent[0].version, 'first:0');
ack(1, 'First text Ω', 'first:1');
input(''); ack(2, '', 'first:2');
check('Acknowledged clearing stays editable', area.disabled || area.readOnly, false);
input('Written again'); check('Typing works after clearing', sent[2].text, 'Written again'); ack(3, 'Written again', 'first:3');
snapshot('', 'second:0');
check('Clean switch to empty scene clears old text', area.value, '');
check('Clean empty scene switch remains editable', area.disabled || area.readOnly, false);
input('New scene text'); check('New empty scene accepts first input', sent[3].text, 'New scene text');
check('New write targets only the new scene', sent[3].version, 'second:0');
snapshot('', 'third:0'); receive({kind: 'reply', id: 4, ok: false, code: 'CONFLICT'});
check('Pending previous-scene draft is retained', area.value, 'New scene text');
check('Pending scene-change conflict stays copy-only', area.readOnly);
check('No old draft is submitted to newer scene', sent.length, 4);
const ms = performance.now() - start;
check('Empty-document lifecycle completes within 1000 ms', ms < 1000);
console.log(JSON.stringify({pass: true, checks, ms, budgetMs: 1000, scope: 'Actual editor and sync with CPU DOM/port fixtures'}, null, 2));
    return finalizeCapturedScript("documentationEmptyEditor", _logs, _exitCode);
  })();
}

// --- documentation-geometry.mjs ---
export async function documentationGeometryChecks() {
  return (async (performance) => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // Window preference policy and lifecycle without a browser or document data.




const key='frame-docs-window-v1', checks=[];
const check=(name,actual,expected=true)=>{assert.deepEqual(actual,expected,name);checks.push(name);};
const screen={availLeft:0,availTop:0,availWidth:1920,availHeight:1040,isExtended:false};
const screenRecord={left:0,top:0,width:1920,height:1040};
const saved={left:211,top:137,width:830,height:610,outerWidth:846,outerHeight:649,screen:screenRecord};
const values=features=>Object.fromEntries(features.split(',').map(part=>{const [k,v]=part.split('=');return [k,v===undefined?true:Number(v)];}));
function fixture(raw=null){
 const host=new EventTarget(), data=new Map(raw===null?[]:[[key,typeof raw==='string'?raw:FrameValue.storage(raw)]]);let calls=0,callback,stopped=false;
 Object.assign(host,{screen:{...screen},screenX:211,screenY:137,innerWidth:830,innerHeight:610,outerWidth:846,outerHeight:649,
 localStorage:{getItem:k=>data.get(k)??null,setItem(k,v){calls++;data.set(k,v);}},setInterval(fn,ms){check('Move poll is bounded to 1000 ms',ms,1000);callback=fn;return 1;},clearInterval(id){check('Own timer is stopped',id,1);stopped=true;}});
 return {host,data,tick:()=>callback(),get writes(){return calls;},get stopped(){return stopped;}};
}
check('First open uses the existing default',documentationWindowFeatures(fixture().host),'popup,width=760,height=700');
check('Saved inner size and outer position restore exactly',values(documentationWindowFeatures(fixture(saved).host)),{popup:true,width:830,height:610,left:211,top:137});
for(const raw of ['{bad', '{}','null','[]',JSON.stringify({...saved,width:0}),JSON.stringify({...saved,left:'211'}),JSON.stringify({...saved,outerWidth:0}),JSON.stringify({...saved,height:Infinity})])check('Invalid preference falls back safely: '+raw,documentationWindowFeatures(fixture(raw).host),'popup,width=760,height=700');
let f=fixture({...saved,left:9000,top:-9000,width:3000,height:2000,outerWidth:3016,outerHeight:2039});
check('Oversized/offscreen window fits current work area including chrome',values(documentationWindowFeatures(f.host)),{popup:true,width:1904,height:1001,left:0,top:0});
f=fixture({...saved,left:-1700,top:120,screen:{left:-1920,top:0,width:1920,height:1080}});f.host.screen.isExtended=true;
check('Known extended desktop keeps negative-monitor coordinates',values(documentationWindowFeatures(f.host)).left,-1700);
f.host.screen.isExtended=false;
check('Unavailable extended display returns window to visible screen',values(documentationWindowFeatures(f.host)).left,0);
f=fixture({...saved,left:1000,top:700});f.host.screen.availWidth=1024;f.host.screen.availHeight=768;
check('Resolution reduction reclamps outer bounds',values(documentationWindowFeatures(f.host)),{popup:true,width:830,height:610,left:178,top:119});
f=fixture();f.host.screen={availWidth:320,availHeight:480};check('Small-screen first open fits',values(documentationWindowFeatures(f.host)),{popup:true,width:320,height:400});
f=fixture();Object.defineProperty(f.host,'localStorage',{get(){throw Error('blocked');}});check('Blocked storage still opens Docs',documentationWindowFeatures(f.host),'popup,width=760,height=700');installDocumentationGeometry(f.host);f.tick();f.host.dispatchEvent(new Event('pagehide'));
f=fixture();installDocumentationGeometry(f.host);check('Initial real geometry is persisted',FrameValue.fromStorage(f.data.get(key)),saved);check('Initial single write',f.writes,1);
for(let i=0;i<100;i++)f.tick();check('Idle polling performs no storage rewrites',f.writes,1);
f.host.screenX=322;f.tick();check('Move-only change is persisted without a resize',FrameValue.fromStorage(f.data.get(key)).left,322);
f.host.innerWidth=900;f.host.outerWidth=916;f.host.dispatchEvent(new Event('resize'));check('Resize captures content width, not outer width',FrameValue.fromStorage(f.data.get(key)).width,900);
f.host.screenY=244;f.host.dispatchEvent(new Event('beforeunload'));check('Close captures last move before the periodic poll',FrameValue.fromStorage(f.data.get(key)).top,244);
f.host.innerWidth=0;f.host.outerWidth=0;f.host.dispatchEvent(new Event('resize'));check('Invalid/minimized measurement cannot replace valid size',FrameValue.fromStorage(f.data.get(key)).width,900);
f.host.innerWidth=900;f.host.outerWidth=916;f.host.screenY=255;f.host.dispatchEvent(new Event('pagehide'));check('Pagehide captures and stops own timer',f.stopped);check('Pagehide saves final position',FrameValue.fromStorage(f.data.get(key)).top,255);
check('Window preferences contain no document text',Object.keys(FrameValue.fromStorage(f.data.get(key))).sort(),['height','left','outerHeight','outerWidth','screen','top','width']);
f=fixture(saved);let resized;f.host.resizeTo=(w,h)=>resized=[w,h];installDocumentationGeometry(f.host);check('One-time correction restores the saved outer bounds',resized,[846,649]);f.tick();check('Polling does not force resize',resized,[846,649]);
f=fixture({...saved,width:1660,height:1220});let zoomSize;f.host.resizeTo=(w,h)=>zoomSize=[w,h];installDocumentationGeometry(f.host);check('Zoomed-out content larger than outer window keeps valid bounds',zoomSize,[846,649]);
const p=fixture(saved),start=performance.now();for(let i=0;i<10000;i++)documentationWindowFeatures(p.host);const ms=performance.now()-start;check('10000 complete preference restores stay within 1000 ms',ms<1000);
console.log(JSON.stringify({pass:true,assertions:checks.length,checks,timings:[{name:'10000 preference restores',ms,budgetMs:1000}],scope:'CPU geometry policy/lifecycle; not OS popup placement'},null,2));
    return finalizeCapturedScript("documentationGeometry", _logs, _exitCode);
  })(_imp1_performance);
}

// --- documentation-close.mjs ---
export async function documentationCloseChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // Actual host module + real MessageChannel, synthetic popup lifecycle only.


globalThis.location={origin:'https://frame.example'};
class Target{listeners=new Map();addEventListener(n,f){const a=this.listeners.get(n)||[];a.push(f);this.listeners.set(n,a);}fire(n,e={}){for(const f of this.listeners.get(n)||[])f(e);}}
const pause=ms=>new Promise(r=>setTimeout(r,ms));
function fixture(write=async()=>{}){
 const host=new Target(),events=new Target(),button={},children=[],messages=[];let token,closeCount=0;
 host.open=url=>{token=url.hash.slice(1);const child={closed:false,focus(){},postMessage(m,origin,[port]){this.port=port;port.onmessage=e=>messages.push(e.data);}};children.push(child);return child;};host.alert=()=>{};
 const api=installDocumentationWindow({openPopup:openPopupFixture,button,host,events,read:()=>({text:'safe text',version:'epoch:0'}),write,timeout:200});
 const connect=()=>{const child=children.at(-1);host.fire('message',{source:child,origin:location.origin,data:{kind:'frame-docs-ready',token}});return child;};
 button.onclick();const child=connect();
 return {api,host,button,child,children,messages,connect,close:()=>closeCount++,get closes(){return closeCount;},cleanup(){host.fire('pagehide');for(const child of children)child.port?.close();}};
}
const checks=[];async function check(name,run){const start=performance.now();await run();const ms=performance.now()-start;assert.ok(ms<1000);checks.push({name,pass:true,ms,budgetMs:1000});}
await check('Delayed closed flag completes pending seal without a dead port timeout',async()=>{const f=fixture();try{const p=f.api.seal({mode:'replace',epoch:'epoch',close:f.close});setTimeout(()=>f.child.closed=true,10);assert.equal(await p,null);assert.equal(f.closes,1);}finally{f.cleanup();}});
await check('Canceled close does not falsely release a live draft',async()=>{const f=fixture();try{await assert.rejects(f.api.seal({mode:'replace',epoch:'epoch',close:f.close}),/did not finish/);assert.equal(f.child.closed,false);assert.equal(f.closes,1);}finally{f.cleanup();}});
await check('Acknowledged seal retains verify and rejects later popup closure',async()=>{const f=fixture();try{const p=f.api.seal({mode:'save',epoch:'epoch',close:f.close});await pause(5);const m=f.messages.find(m=>m.kind==='seal');f.child.port.postMessage({kind:'sealed',id:m.id,ok:true,version:'epoch:0'});const lease=await p;lease.verify();f.child.closed=true;assert.throws(()=>lease.verify(),/Docs changed/);lease.release();assert.equal(f.closes,1);}finally{f.cleanup();}});
await check('Reopened child cannot be mistaken for the closed child of an old seal',async()=>{const f=fixture();try{const p=assert.rejects(f.api.seal({mode:'replace',epoch:'epoch',close:f.close}),/connection changed|reconnected/);f.child.closed=true;f.button.onclick();f.connect();await p;assert.equal(f.children.at(-1).closed,false);assert.equal(f.closes,1);}finally{f.cleanup();}});
await check('Parent closure aborts rather than authorizes the file operation',async()=>{const f=fixture();try{const p=assert.rejects(f.api.seal({mode:'save',epoch:'epoch',close:f.close}),/Main scene connection closed/);f.host.fire('pagehide');await p;assert.equal(f.closes,1);}finally{f.cleanup();}});
await check('Late write from a closed child cannot mutate documentation',async()=>{let release,entered,mutations=0;const started=new Promise(r=>entered=r),wait=new Promise(r=>release=r);const f=fixture(async(args,guard)=>{entered();await wait;guard();mutations++;return {text:args.text,version:'epoch:1'};});try{f.child.port.postMessage({kind:'write',id:1,text:'late draft',version:'epoch:0'});await started;const seal=f.api.seal({mode:'save',epoch:'epoch',close:f.close});f.child.closed=true;assert.equal(await seal,null);release();await pause(10);assert.equal(mutations,0);assert.equal(f.closes,1);}finally{release();f.cleanup();}});
console.log(JSON.stringify({pass:true,assertions:checks.length,checks},null,2));
    return finalizeCapturedScript("documentationClose", _logs, _exitCode);
  })();
}

// --- documentation-history.mjs ---
export async function documentationHistoryChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const checks=[];const check=(name,actual,expected)=>{assert.deepEqual(actual,expected,name);checks.push(name);};
const s=(start,end=start)=>({start,end,direction:'none'});
let h=history();h.reset('');let text='',time=0;
function type(value,type='insertText'){const before=text;text+=value;h.record(before,text,s(before.length),s(text.length),type,time+=100);}
type('с');type('л');type('о');type('в');type('о');type('\n','insertLineBreak');check('Enter is an independent step',h.step().text,'слово');check('Cyrillic word is one typing step',h.step().text,'');check('Undo exhausted does not invent changes',h.step(),null);check('Redo restores whole word',h.step(false).text,'слово');check('Redo restores Enter separately',h.step(false).text,'слово\n');
h=history();h.reset('old');h.record('old','old word',s(3),s(8),'insertFromPaste',1);h.remote('PREFIX old word');check('Disjoint remote prefix keeps local undo',h.step().text,'PREFIX old');check('Redo retains remote prefix',h.step(false).text,'PREFIX old word');
h.remote('PREFIX old word END');check('Second disjoint remote suffix is retained by undo',h.step().text,'PREFIX old END');h.remote('START PREFIX old END');check('Remote update transforms redo entries',h.step(false).text,'START PREFIX old word END');
h=history();h.reset('old');h.record('old','old word',s(3),s(8),'insertFromPaste',1);h.record('old word','old word\n',s(8),s(9),'insertLineBreak',2);h.remote('new word\n');check('Overlapping old base remote replacement does not destroy safe later newline undo',h.step().text,'new word');check('Disjoint old local insertion still undoable',h.step().text,'new');
h=history();h.reset('hello');h.record('hello','hello word',s(5),s(10),'insertText',1);h.record('hello word','hello word\n',s(10),s(11),'insertLineBreak',2);h.remote('hello WORD\n');check('Remote overlapping local word retains newer newline undo',h.step().text,'hello WORD');check('Overlapping old typing is not reverted',h.step(),null);
h=history();h.reset('abc');h.record('abc','ab',s(3),s(2),'deleteContentBackward',1);h.record('ab','a',s(2),s(1),'deleteContentBackward',2);check('Consecutive backspace is one step',h.step().text,'abc');check('Deletion redo is exact',h.step(false).text,'a');
h=history();h.reset('abc');h.record('abc','bc',s(0),s(0),'deleteContentForward',1);h.record('bc','c',s(0),s(0),'deleteContentForward',2);check('Consecutive Delete is one step',h.step().text,'abc');
h=history();h.reset('A');h.record('A','Aone',s(1),s(4),'insertText',1);h.breakGroup();h.record('Aone','Aonetwo',s(4),s(7),'insertText',2);check('Explicit boundary stops grouping',h.step().text,'Aone');h.record('Aone','Aone new',s(4),s(8),'insertFromPaste',3);check('New edit clears redo',h.step(false),null);h.reset('other scene');check('Scene reset clears old undo',h.step(),null);
h=history({limit:3,maxCharacters:5});h.reset('');text='';time=0;for(let i=0;i<10;i++)type(String(i),'insertFromPaste');check('History count is bounded',h.state.undo,3);check('History payload is bounded',h.state.characters<=5,true);
h=history();h.reset('start');h.record('start','start Ω',s(5),s(7),'insertCompositionText',1);check('Composition is a single transaction',h.step().text,'start');
console.log(JSON.stringify({pass:true,assertions:checks.length,checks},null,2));
// Deterministic independent text oracle: unrelated prefix/suffix must survive
// the whole undo/redo chain, including patches at the old document boundaries.
for(let caseSeed=1;caseSeed<=25;caseSeed++){
 let seed=caseSeed;
 const random=()=>{seed=(seed*1664525+1013904223)>>>0;return seed;};
 const engine=history(),states=['BASE'],sels=[s(4)];let value='BASE';engine.reset(value);
 for(let i=0;i<20;i++){const p=random()%(value.length+1),next=value.slice(0,p)+String.fromCharCode(97+i)+value.slice(p);engine.record(value,next,s(p),s(p+1),'insertFromPaste',i);value=next;states.push(value);sels.push(s(p+1));}
 engine.remote('PREFIX '+value);engine.remote('PREFIX '+value+' SUFFIX');
 for(let i=19;i>=0;i--){const step=engine.step();assert.equal(step?.text,'PREFIX '+states[i]+' SUFFIX');}
 for(let i=1;i<=20;i++){const step=engine.step(false);assert.equal(step?.text,'PREFIX '+states[i]+' SUFFIX');}

}
const large=history(),base='x'.repeat(1024*1024-256);large.reset(base);let current=base;const timings=[];let begin=performance.now();
for(let i=0;i<128;i++){const next=current+'a';large.record(current,next,s(current.length),s(next.length),'insertFromPaste',i);current=next;}
timings.push({name:'128 completed 1-MiB document history writes',ms:performance.now()-begin,budgetMs:5000});
begin=performance.now();large.remote('PRE'+current);timings.push({name:'Remote transform across 128 entries at document limit',ms:performance.now()-begin,budgetMs:100});
begin=performance.now();for(let i=0;i<128;i++)assert.ok(large.step());timings.push({name:'128 completed history undo operations',ms:performance.now()-begin,budgetMs:1000});
for(const t of timings)assert.ok(t.ms<t.budgetMs,t.name);assert.equal(large.state.text,'PRE'+base);console.log(JSON.stringify({pass:true,oracleUndoRedoChecks:1000,timings},null,2));
    return finalizeCapturedScript("documentationHistory", _logs, _exitCode);
  })();
}

// --- documentation-history-editor.mjs ---
export async function documentationHistoryEditorChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // Actual editor module, with native-like event/port ordering in a CPU fixture.




class Target {listeners=new Map();addEventListener(n,fn){const a=this.listeners.get(n)||[];a.push(fn);this.listeners.set(n,a);}fire(n,e={}){for(const f of this.listeners.get(n)||[])f(e);}}
const win=new Target(),area=new Target(),sent=[],saved=new Map(),status={dataset:{},hidden:true};
Object.assign(area,{value:'',selectionStart:0,selectionEnd:0,selectionDirection:'none',disabled:true,readOnly:false,setRangeText(text,start,end){this.value=this.value.slice(0,start)+text+this.value.slice(end);},setSelectionRange(start,end,direction){Object.assign(this,{selectionStart:start,selectionEnd:end,selectionDirection:direction});}});
win.sessionStorage={getItem:k=>saved.get(k)??null,setItem:(k,v)=>saved.set(k,v),removeItem:k=>saved.delete(k)};
const opener={closed:false,postMessage(){}},port={postMessage:m=>sent.push(structuredClone(m)),close(){}};
const context=vm.createContext({...sync,history,performance,installDocumentationGeometry(){},window:win,document:{querySelector:s=>s==='textarea'?area:status},location:{hash:'#test',origin:'https://frame.example'},opener,setTimeout,clearTimeout,setInterval(){}});
vm.runInContext(source.replace(/^import[^\n]*\n/gm,''),context);
win.fire('message',{source:opener,origin:'https://frame.example',data:{kind:'frame-docs-connect',token:'test'},ports:[port]});
let version=0,sceneText='',acked=0;const receive=m=>port.onmessage({data:m}),snapshot=text=>receive({kind:'snapshot',state:{text,version:'scene:'+ ++version}});
receive({kind:'snapshot',state:{text:'',version:'scene:0'}});
const ack=()=>{while(acked<sent.length){const m=sent[acked++];if(m.kind!=='write')continue;sceneText=m.text;receive({kind:'reply',id:m.id,ok:true,state:{text:sceneText,version:'scene:'+ ++version}});}};
const insert=(text,type='insertText')=>{area.fire('beforeinput',{inputType:type});const start=area.selectionStart,end=area.selectionEnd;area.value=area.value.slice(0,start)+text+area.value.slice(end);area.setSelectionRange(start+text.length,start+text.length,'none');area.fire('input',{inputType:type});};
const key=(key,shiftKey=false)=>{let stopped=false;area.fire('keydown',{key,ctrlKey:true,metaKey:false,altKey:false,shiftKey,preventDefault(){stopped=true;}});return stopped;};
const checks=[];const check=(n,a,b)=>{assert.equal(a,b,n);checks.push(n);};
for(const c of 'слово'){insert(c);ack();}insert('\n','insertLineBreak');ack();check('Word and Enter are synchronized','слово\n',sceneText);
check('Ctrl-Z native default is prevented',key('z'),true);ack();check('Enter undo leaves no single-letter remnant',area.value,'слово');key('z');ack();check('Second undo removes complete Cyrillic word',sceneText,'');key('y');ack();check('Redo restores complete word',sceneText,'слово');
snapshot('PREFIX слово');key('z');ack();check('Editor undo preserves external prefix',sceneText,'PREFIX ');key('y');ack();check('Editor redo preserves external prefix',sceneText,'PREFIX слово');
insert('\n','insertLineBreak');ack();snapshot('PREFIX СЛОВО\n');key('z');ack();check('Safe newer newline survives rebase',sceneText,'PREFIX СЛОВО');const count=sent.length;key('z');check('Overlapping older history is stopped without a write',sent.length,count);check('Remote word is not rolled back',area.value,'PREFIX СЛОВО');
snapshot('');
// A non-Latin layout may report Cyrillic key text for physical Z/Y.
for(const c of 'слово'){insert(c);ack();}
area.fire('keydown',{key:'я',code:'KeyZ',ctrlKey:true,preventDefault(){}});ack();check('Physical Z fallback undoes a Cyrillic-layout word',area.value,'');
area.fire('keydown',{key:'н',code:'KeyY',ctrlKey:true,preventDefault(){}});ack();check('Physical Y fallback redoes a Cyrillic-layout word',area.value,'слово');
receive({kind:'snapshot',state:{text:'',version:'other:0'}});key('z');check('Scene change resets undo',area.value,'');
// A native composition can emit several inputs but commits only once.
area.fire('compositionstart');insert('漢','insertCompositionText');area.fire('compositionend');await new Promise(r=>setTimeout(r,1));
check('Composition submitted its final text',sent.at(-1).text,'漢');
// Faulted draft remains copy-only, including Ctrl-Z.
receive({kind:'reply',id:sent.at(-1).id,ok:false,code:'FAIL',error:'blocked'});const retained=area.value;key('z');check('Copy-only fault cannot be undone into silent data loss',area.value,retained);check('Faulted draft still has rescue data',saved.has('frame-docs-draft-v1'),true);
console.log(JSON.stringify({pass:true,assertions:checks.length,checks},null,2));
    return finalizeCapturedScript("documentationHistoryEditor", _logs, _exitCode);
  })();
}

// --- documentation-history-ime.mjs ---
export async function documentationHistoryImeChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // CPU event-ordering checks. Not an OS IME qualification.





class Target {listeners=new Map();addEventListener(n,f){const a=this.listeners.get(n)||[];a.push(f);this.listeners.set(n,a);}fire(n,e={}){for(const f of this.listeners.get(n)||[])f(e);}}
function setup(initial='') {const win=new Target(),area=new Target(),sent=[],saved=new Map(),status={dataset:{},hidden:true};let h;
Object.assign(area,{value:'',selectionStart:0,selectionEnd:0,selectionDirection:'none',disabled:true,readOnly:false,setRangeText(t,s,e){this.value=this.value.slice(0,s)+t+this.value.slice(e);},setSelectionRange(s,e,d){Object.assign(this,{selectionStart:s,selectionEnd:e,selectionDirection:d});}});
win.sessionStorage={getItem:k=>saved.get(k)??null,setItem:(k,v)=>saved.set(k,v),removeItem:k=>saved.delete(k)};const opener={closed:false,postMessage(){}},port={postMessage:m=>sent.push(structuredClone(m)),close(){}};
const context=vm.createContext({...sync,history:(...a)=>(h=history(...a)),performance,installDocumentationGeometry(){},window:win,document:{querySelector:s=>s==='textarea'?area:status},location:{hash:'#test',origin:'https://frame.example'},opener,setTimeout,clearTimeout,setInterval(){}});
vm.runInContext(source.replace(/^import[^\n]*\n/gm,''),context);win.fire('message',{source:opener,origin:'https://frame.example',data:{kind:'frame-docs-connect',token:'test'},ports:[port]});let v=0;
const receive=m=>port.onmessage({data:m});receive({kind:'snapshot',state:{text:initial,version:'scene:0'}});area.setSelectionRange(initial.length,initial.length,'none');
const snapshot=text=>receive({kind:'snapshot',state:{text,version:'scene:'+ ++v}});
const insert=text=>{area.fire('beforeinput',{inputType:'insertCompositionText'});const s=area.selectionStart,e=area.selectionEnd;area.value=area.value.slice(0,s)+text+area.value.slice(e);area.setSelectionRange(s+text.length,s+text.length,'none');area.fire('input',{inputType:'insertCompositionText'});};
const undo=()=>area.fire('keydown',{key:'z',ctrlKey:true,preventDefault(){}});return {area,sent,snapshot,insert,undo,h};}
const wait=()=>new Promise(r=>setTimeout(r,5));
for(const order of ['end-before-final-input','final-input-before-end']){const f=setup();f.area.fire('compositionstart');if(order==='end-before-final-input')f.area.fire('compositionend');f.insert('漢');if(order==='final-input-before-end')f.area.fire('compositionend');await wait();assert.equal(f.h.state.undo,1);f.undo();assert.equal(f.area.value,'');console.log(order,'PASS');}
{const f=setup('base');f.area.fire('compositionstart');f.insert('漢');f.snapshot('REMOTE base');f.area.fire('compositionend');await wait();assert.equal(f.area.value,'REMOTE base漢');f.undo();assert.equal(f.area.value,'REMOTE base');console.log('Remote rebase across IME and undo PASS');}
{const f=setup();f.area.fire('compositionstart');f.insert('漢');f.area.fire('compositionend');f.area.fire('compositionstart');f.insert('字');f.area.fire('compositionend');await wait();f.undo();assert.equal(f.area.value,'漢');f.undo();assert.equal(f.area.value,'');console.log('Back-to-back composition same event turn PASS');}
{const f=setup('base');f.area.fire('compositionstart');f.insert('漢');f.snapshot('REMOTE base');f.area.fire('compositionend');const before={text:f.area.value,start:f.area.selectionStart,end:f.area.selectionEnd};f.area.fire('compositionstart');assert.deepEqual({text:f.area.value,start:f.area.selectionStart,end:f.area.selectionEnd},before);f.insert('字');f.area.fire('compositionend');await wait();assert.equal(f.area.value,'REMOTE base漢字');f.undo();assert.equal(f.area.value,'REMOTE base漢');f.undo();assert.equal(f.area.value,'REMOTE base');console.log('New composition retains hold and both undo steps across remote PASS');}
    return finalizeCapturedScript("documentationHistoryIme", _logs, _exitCode);
  })();
}

// --- documentation-history-memory.mjs ---
export async function documentationHistoryMemoryChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // CPU-only retention regression. A tiny history patch must not retain 128 old documents.




if(!global.gc){const r=spawnSync(process.execPath,['--expose-gc',fileURLToPath(import.meta.url)],{encoding:'utf8'});process.stdout.write(r.stdout);process.stderr.write(r.stderr);process.exit(r.status??1);}
const h=history(),size=1048576,start=500000;let text='x'.repeat(size);h.reset(text);text.charCodeAt(size-1);global.gc();const before=process.memoryUsage().heapUsed,t=performance.now();
for(let i=0;i<128;i++){const after=text.slice(0,start)+String.fromCharCode(65+i%26).repeat(32)+text.slice(start+32);h.record(text,after,{start,end:start+32},{start:start+32,end:start+32},'insertReplacementText',i);text=after;}
global.gc();const retained=process.memoryUsage().heapUsed-before,ms=performance.now()-t;assert.equal(h.state.undo,128);assert.equal(h.state.characters,8192);assert.ok(retained<16*1048576,`Patch history retains ${(retained/1048576).toFixed(2)} MiB`);assert.ok(ms<5000,'Completed memory regression within5000ms');
const lone='\ud800';h.reset('');h.record('',lone,{start:0,end:0},{start:1,end:1},'insertText');assert.equal(h.step().text,'');assert.equal(h.step(false).text,lone);
console.log(JSON.stringify({pass:true,entries:128,payloadCharacters:8192,retainedMiB:retained/1048576,budgetMiB:16,elapsedMs:ms,budgetMs:5000,loneSurrogatePreserved:true},null,2));
    return finalizeCapturedScript("documentationHistoryMemory", _logs, _exitCode);
  })();
}

// --- documentation-history-layer-test.mjs ---
export async function documentationHistoryLayerChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // Bind the history adapter to the shipped embedded editor, without reconstructing old releases.




const raw=await readFile(new URL('../index.html',import.meta.url)),source=raw.toString('utf8').replaceAll('\r\n','\n'),checks=[];
const embedded=source.match(/<script id="frame-documentation-editor" type="text\/plain">([\s\S]*?)<\/script>/)?.[1];
assert.equal(inlineSource,embedded);checks.push('Adapter extracts the shipped editor without rewriting its source');
assert.ok(inlineSource.includes(history.toString()));checks.push('Executable history helper comes verbatim from the embedded editor');
console.log(JSON.stringify({pass:true,checks:checks.length,names:checks,sourceBindingOnly:true,behavioralChecks:'documentation-history*.mjs',hardwareGPUValidated:false}));
    return finalizeCapturedScript("documentationHistoryLayer", _logs, _exitCode);
  })();
}

// --- help-f1-state.mjs ---
export async function helpF1StateChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    const rawHTML=await readFile(new URL('../index.html',import.meta.url),'utf8'),html=rawHTML;
const openAt=findCode(html,'function frameOpenHelp(){');assert.ok(openAt);
const source=extractBetween(html,'function frameOpenHelp(){',"FrameViewWindows.onWindow('keydown',e=>{if(!e.target.closest"),listeners=[],dialog={open:false,opens:0,showModal(){this.open=true;this.opens++;}},menu={closes:0};
let placements=0;const open=new Function('FrameViewWindows','$','closeMenu',source+'return frameOpenHelp;')({onWindow:(type,fn,capture)=>listeners.push({type,fn,capture}),placeUI(value){assert.strictEqual(value,dialog);placements++;}},id=>{assert.equal(id,'helpDialog');return dialog;},()=>menu.closes++);
const checks=[];const check=(name,fn)=>{fn();checks.push(name);};const event=(patch={})=>({key:'F1',code:'F1',ctrlKey:false,metaKey:false,altKey:false,shiftKey:false,isComposing:false,repeat:false,defaultPrevented:false,stopped:false,preventDefault(){this.defaultPrevented=true;},stopImmediatePropagation(){this.stopped=true;},...patch});
check('Single capture handler precedes generic tool cancellation',()=>{assert.equal(listeners.length,1);assert.equal(listeners[0].type,'keydown');assert.equal(listeners[0].capture,true);const cancelAt=findCode(html,'window.frameEngine?.cancelPolygonTool?.();',openAt.start);assert.ok(cancelAt&&openAt.start<cancelAt.start);});
const run=patch=>{const e=event(patch);listeners[0].fn(e);return e;};
check('F1 opens existing modal, closes transient menu and prevents browser/default editor shortcuts',()=>{const e=run();assert.equal(dialog.opens,1);assert.equal(menu.closes,1);assert.equal(e.defaultPrevented,true);assert.equal(e.stopped,true);});
check('Current shared-window hook places the native Help dialog in its active document',()=>assert.equal(placements,1));
check('Repeated F1 does not refocus or reopen modal',()=>{const count=menu.closes;run({repeat:true});assert.equal(dialog.opens,1);assert.equal(menu.closes,count);});
check('Another F1 press while Help is open is idempotent',()=>{run();assert.equal(dialog.opens,1);});
check('F1 after close reopens Help',()=>{dialog.open=false;run();assert.equal(dialog.opens,2);});
check('Repeat after close remains consumed without opening',()=>{dialog.open=false;const e=run({repeat:true});assert.equal(dialog.open,false);assert.equal(e.defaultPrevented,true);});
for(const key of ['ctrlKey','metaKey','altKey','shiftKey','isComposing','defaultPrevented'])check('Guard '+key,()=>{dialog.open=false;const e=run({[key]:true});assert.equal(dialog.open,false);assert.equal(e.stopped,false);});
check('Other keys remain untouched',()=>{const e=run({key:'a',code:'KeyA'});assert.equal(dialog.open,false);assert.equal(e.defaultPrevented,false);});
check('Keyboard key fallback',()=>{run({code:''});assert.equal(dialog.open,true);dialog.open=false;});
check('Physical F1 code fallback',()=>{run({key:'Unidentified'});assert.equal(dialog.open,true);dialog.open=false;});
check('Editable values are not read or modified by the shortcut handler',()=>{const target=new Proxy({}, {get(){throw Error('Handler must not alter editable control state');}});run({target});assert.equal(dialog.open,true);});
check('Scene Control replaces the Help toolbar button',()=>{assert.ok(!html.includes('id="btnHelp"'));assert.ok(hasCode(html,"$('btnControl').onclick=()=>FrameSceneControl.open();"));});
check('F1 gives people and assistants the shared project workflow',()=>{assert.match(html,/id="frame-help-people">Unsure how to use a tool\? Ask AI\./);assert.match(html,/id="frame-help-ai">Start with <code>app\.describe<\/code>/);assert.ok(html.includes('Instance → File'));});
const sha=s=>createHash('sha256').update(s).digest('hex');
console.log(JSON.stringify({pass:true,checks:checks.length,names:checks,indexSHA256:sha(rawHTML),sourceMode:'actual current bytes'}));
    return finalizeCapturedScript("helpF1State", _logs, _exitCode);
  })();
}

// --- viewport-prompt.mjs ---
export async function viewportPromptChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // Exact runtime permission helper under a controlled activation model. Native prompt UI is tested separately.


const source=fs.readFileSync(new URL('../index.html',import.meta.url),'utf8'),vwStart=findCode(source,'const FrameViewWindows=').start,accessBlock=extractBetween(source,'const finite=','function savedBounds',vwStart),openBlock=extractBetween(source,'async function open(source,requestPlacement=false)','async function command(',vwStart),checks=[];const check=(name,x)=>{assert.ok(x,name);checks.push(name)};
function fixture({state='prompt',active=true,queryHeld=false,requestHeld=false,deny=false,syncThrow=false}={}){const permission=new EventTarget();permission.state=state;const activation={isActive:active},details={screens:[{},{}]},calls=[];let queryRelease,requestRelease,queries=0;const ctx={owned:new Map(),save(){},restore(){return Promise.resolve()},navigator:{userActivation:activation,permissions:{query(){queries++;return queryHeld?new Promise(r=>queryRelease=()=>r(permission)):Promise.resolve(permission)}}},window:{getScreenDetails(){calls.push({active:activation.isActive,state:permission.state});if(syncThrow)throw Error('Unavailable');if(deny||permission.state==='denied'||permission.state==='prompt'&&!activation.isActive)return Promise.reject(Error('Denied'));if(requestHeld)return new Promise(r=>requestRelease=()=>{permission.state='granted';permission.dispatchEvent(new Event('change'));r(details)});permission.state='granted';return Promise.resolve(details)}}};vm.createContext(ctx);vm.runInContext(accessBlock+';globalThis.access=screenAccess;globalThis.state=()=>({asked:screenAsked,permission:screenPermission,details:screenDetails});',ctx);return{ctx,permission,activation,details,calls,releaseQuery:()=>queryRelease(),releaseRequest:()=>requestRelease(),get queries(){return queries}}}
let f=fixture({queryHeld:true});let p=f.ctx.access(true);check('Trusted request happens synchronously before permission query resolves',f.calls.length===1&&f.calls[0].active);f.activation.isActive=false;f.releaseQuery();check('Popup activation consumption cannot invalidate already requested details',await p===f.details);
f=fixture();check('Quiet API does not ask',await f.ctx.access(false)===null&&f.calls.length===0);
f=fixture({queryHeld:true});p=f.ctx.access(false);const upgraded=f.ctx.access(true);check('Trusted click immediately upgrades pending quiet query',p===upgraded&&f.calls.length===1);f.activation.isActive=false;f.releaseQuery();check('Upgraded request settles once',await upgraded===f.details);
f=fixture({active:false});await f.ctx.access(true);check('Inactive call does not use one-shot prompt',!f.ctx.state().asked&&f.calls.length===0);f.activation.isActive=true;check('Later activation can request',await f.ctx.access(true)===f.details);
f=fixture({deny:true});await f.ctx.access(true);await f.ctx.access(true);check('Denied or dismissed request is not repeated',f.calls.length===1);
f=fixture({state:'denied'});await f.ctx.access(false);await f.ctx.access(true);check('Known denied state does not request again',f.calls.length===0);f.permission.state='granted';f.permission.dispatchEvent(new Event('change'));check('Manual grant can be used quietly',await f.ctx.access(false)===f.details);
f=fixture({requestHeld:true});p=f.ctx.access(true);await new Promise(r=>setImmediate(r));check('Repeated click shares a pending request',p===f.ctx.access(true)&&f.calls.length===1);f.releaseRequest();check('Pending request resolves',await p===f.details);
f=fixture({syncThrow:true});check('Synchronous API exception is handled',await f.ctx.access(true)===null);await f.ctx.access(true);check('Synchronous exception is not retried automatically',f.calls.length===1);
f=fixture();f.ctx.window.getScreenDetails=undefined;check('Unsupported API does not query',await f.ctx.access(true)===null&&f.queries===0);
f=fixture({requestHeld:true});p=f.ctx.access(true);await new Promise(r=>setImmediate(r));f.releaseRequest();f.permission.state='denied';f.permission.dispatchEvent(new Event('change'));check('Revocation before completion discards details',await p===null&&!f.ctx.state().details);

function opening(){let release,opened=0;const ctx={window:{frameEngine:{renderer:{},canDetachView:()=>true},screen:{isExtended:true},open(){opened++;ctx.navigator.userActivation.isActive=false;return null}},navigator:{userActivation:{isActive:true}},owned:new Map(),nextIndex:()=>4,windowEpoch:0,closing:false,screenAttempt:Promise.resolve(),screenAccess:()=>new Promise(r=>release=r),savedBounds:()=>null,bounds:()=>null,framePopupDocumentURL:()=> 'blob:https://example.test/viewport',frameTrackPopupURL(){},frameViewNames:['Perspective'],crypto:{randomUUID:()=>1},location:{href:'https://example.test/'},URL};vm.createContext(ctx);vm.runInContext(openBlock+';globalThis.openView=open',ctx);return{ctx,release:()=>release(null),get opened(){return opened}}}
let o=opening();p=o.ctx.openView(0,true);check('No popup or ownership is allocated during pending first permission',o.opened===0&&o.ctx.owned.size===0);o.ctx.windowEpoch++;o.release();await assert.rejects(p,/cancelled by navigation/);check('Parent lifecycle change cancels deferred open',o.opened===0);
o=opening();p=o.ctx.openView(0,true);o.ctx.navigator.userActivation.isActive=false;o.release();await assert.rejects(p,/Click the view icon again/);check('Expired activation gives retry instruction without blocked popup',o.opened===0);
o=opening();p=o.ctx.openView(0,true);o.release();await assert.rejects(p,/browser blocked/);check('Resolved permission with activation reaches ordinary popup path',o.opened===1);
const report={pass:true,checks,scope:'CPU activation model, not native permission UI',sources:{'index.html':createHash('sha256').update(source).digest('hex')}};fs.mkdirSync(new URL('results/',import.meta.url),{recursive:true});fs.writeFileSync(new URL('results/viewport-prompt-cpu.json',import.meta.url),JSON.stringify(report,null,2));console.log(JSON.stringify(report,null,2));
    return finalizeCapturedScript("viewportPrompt", _logs, _exitCode);
  })();
}

// --- viewport-placement.mjs ---
export async function viewportPlacementChecks() {
  return (async () => {
    const _logs = [], console = createCapturedConsole(_logs);
    let _exitCode = 0;
    const process = createScopedProcess(code => { _exitCode = code; });
    // Exact runtime geometry helpers in a CPU-only host. No display permission is changed.



const source=fs.readFileSync(new URL('../index.html',import.meta.url),'utf8'),vwStart=findCode(source,'const FrameViewWindows=').start,geomBlock=extractBetween(source,'const finite=','function refresh()',vwStart),openBlock=extractBetween(source,'async function open(source,requestPlacement=false)','async function command(',vwStart),checks=[],base={left:4100,top:160,width:884,height:626,outerWidth:900,outerHeight:700,screen:{left:3840,top:12,width:3840,height:2120}},screen={availLeft:0,availTop:0,availWidth:3840,availHeight:2120,isExtended:true},second={availLeft:3840,availTop:12,availWidth:3840,availHeight:2120};
const check=(name,x)=>{assert.ok(x,name);checks.push(name)};
function fixture(state='granted'){const store=new Map(),owned=new Map(),permission=new EventTarget();permission.state=state;let queries=0,requests=0,writes=0;const window={screen:{...screen},getScreenDetails:async()=>{requests++;if(permission.state!=='granted')throw Error('Denied');return {screens:[screen,second]}}},ctx={FrameValue,window,navigator:{permissions:{query:async()=>{queries++;return permission}}},localStorage:{getItem:k=>store.get(k)??null,setItem(k,v){writes++;store.set(k,v)}},owned,setTimeout:fn=>{fn();return 1}};vm.createContext(ctx);vm.runInContext(geomBlock+';globalThis.api={geometryKey,savedBounds,bounds,measured,save,restore,screenAccess};',ctx);return {api:ctx.api,store,owned,permission,window,get queries(){return queries},get requests(){return requests},get writes(){return writes}}}
let f=fixture();check('First slot keeps projection key',f.api.geometryKey(0,0)==='frame-view-window-v1-0');check('Second slot cannot overwrite first',f.api.geometryKey(0,1)==='frame-view-window-v1-0-1');check('Orthographic slots have separate keys',f.api.geometryKey(2,1)==='frame-view-window-v1-2-1');
check('Unknown display permission preserves external target',f.api.bounds(base).left===4100);const negative={...base,left:-1700,top:-900,screen:{left:-1920,top:-1080,width:1920,height:1080}};check('Negative unknown display coordinates survive',f.api.bounds(negative).left===-1700&&f.api.bounds(negative).top===-900);
let g=f.api.bounds(base,{screens:[screen,second]});check('Known second monitor restores coordinates',g.left===4100&&g.top===160&&!g.missing);g=f.api.bounds(negative,{screens:[screen,{availLeft:-1920,availTop:-1080,availWidth:1920,availHeight:1080}]});check('Known negative monitor restores coordinates',g.left===-1700&&g.top===-900&&!g.missing);
g=f.api.bounds(base,{screens:[screen]});check('Disconnected monitor falls back inside current display',g.missing&&g.left+g.outerWidth<=3840&&g.top>=0);g=f.api.bounds({...base,width:4000,height:3000,outerWidth:4016,outerHeight:3074},{screens:[screen,second]});check('Oversized window clamps outer dimensions on target monitor',g.outerWidth===3840&&g.outerHeight===2120&&g.left===3840&&g.top===12);check('Invalid saved coordinates reject before mutation',f.api.bounds({...base,left:NaN})===null);
const child={screen:{...screen},screenX:100,screenY:100,innerWidth:884,innerHeight:626,outerWidth:900,outerHeight:700,resizeTo(){},moveTo(){}},r={index:4,source:0,slot:0,window:child,ready:true};f.owned.set(4,r);await f.api.restore(r,base);check('Browser-constrained placement retains remembered monitor',FrameValue.fromStorage(f.store.get(f.api.geometryKey(0))).left===4100);const before=f.writes;for(let i=0;i<100;i++)f.api.save(r);check('Idle poll does not rewrite preferences',f.writes===before);child.outerWidth=950;child.innerWidth=934;f.api.save(r);check('Resize while constrained retains remembered monitor and new size',FrameValue.fromStorage(f.store.get(f.api.geometryKey(0))).left===4100&&FrameValue.fromStorage(f.store.get(f.api.geometryKey(0))).outerWidth===950);child.screenX=200;f.api.save(r);check('Actual user move replaces old desired monitor',FrameValue.fromStorage(f.store.get(f.api.geometryKey(0))).left===200&&r.userPlaced);
const r2={index:5,source:0,slot:1,window:{...child,screenX:700},ready:true};f.owned.set(5,r2);f.api.save(r2);check('Two Perspective slots persist independently',FrameValue.fromStorage(f.store.get(f.api.geometryKey(0))).left===200&&FrameValue.fromStorage(f.store.get(f.api.geometryKey(0,1))).left===700);r2.window.innerWidth=0;f.api.save(r2);check('Minimized invalid measurement does not erase preference',FrameValue.fromStorage(f.store.get(f.api.geometryKey(0,1))).width===934);
f=fixture('prompt');check('API open never requests a new permission',await f.api.screenAccess(false)===null&&f.requests===0);await f.api.screenAccess(true);await f.api.screenAccess(true);check('Trusted request denial does not repeatedly prompt',f.requests===1);f=fixture('denied');await f.api.screenAccess(false);await f.api.screenAccess(true);check('Denied permission does not request again',f.requests===0);f=fixture();const details=await f.api.screenAccess(false);check('Previously granted permission can enumerate without asking',details.screens.length===2&&f.requests===1);await f.api.screenAccess(false);check('Granted screen access reuses one live details object',f.requests===1&&f.queries===1);f.permission.state='denied';f.permission.dispatchEvent(new Event('change'));check('Revocation drops access without a new prompt',await f.api.screenAccess(false)===null&&f.requests===1);
f=fixture();const closed={index:4,source:0,slot:0,ready:true,returning:true,window:child};f.owned.set(4,closed);await f.api.restore(closed,base);check('Closed record cannot move or persist',f.writes===0);f.owned.set(4,{index:4});closed.returning=false;await f.api.restore(closed,base);check('Reused instance cannot receive stale placement',f.writes===0);
f=fixture();let deliver;f.window.getScreenDetails=()=>new Promise(resolve=>deliver=resolve);const pending=f.api.screenAccess(false);await new Promise(resolve=>setImmediate(resolve));f.permission.state='denied';f.permission.dispatchEvent(new Event('change'));deliver({screens:[screen,second]});check('Revocation during screen enumeration cannot restore stale authority',await pending===null);
f=fixture();f.window.getScreenDetails=undefined;check('Unsupported API falls back without querying permission',await f.api.screenAccess(true)===null&&f.queries===0);f.store.set(f.api.geometryKey(0),'not JSON');check('Corrupt storage is ignored',f.api.savedBounds(0,0)===null);

f=fixture();let allowed=false;const resized={screen:{...screen},screenX:2940,screenY:100,innerWidth:884,innerHeight:626,outerWidth:900,outerHeight:700,resizeTo(w,h){this.outerWidth=w;this.outerHeight=h;this.innerWidth=w-16;this.innerHeight=h-74},moveTo(x,y){if(allowed){this.screenX=x;this.screenY=y;this.screen={...second}}}},pendingResize={index:4,source:0,slot:0,ready:true,window:resized,saved:base};f.owned.set(4,pendingResize);await f.api.restore(pendingResize,base);resized.resizeTo(950,720);resized.screenX=2890;f.api.save(pendingResize);for(let i=0;i<3;i++)f.api.save(pendingResize);allowed=true;await f.api.screenAccess(false);await new Promise(resolve=>setImmediate(resolve));check('Resize and browser edge-shift while constrained survive later permission grant',resized.outerWidth===950&&resized.outerHeight===720&&FrameValue.fromStorage(f.store.get(f.api.geometryKey(0))).left===4100);
for(const reuse of [false,true]){const events=[],owned=new Map(),elem=()=>({className:'',dataset:{},append(){},cloneNode(){return{}},getContext(){}}),doc={documentElement:{},head:{replaceChildren(){},append(){}},body:{replaceChildren(){},append(){}},createElement:elem,addEventListener(){}},child={document:doc,closed:false,location:{href:'https://example.test/viewport.html#Perspective'},addEventListener(){},focus(){events.push('focus')}};let resume;const ctx={nextIndex:()=>4,addView:(record,index,source)=>record.views.set(index,source),window:{frameEngine:{renderer:{},canDetachView:()=>true,createView(){},layoutChanged(){}},screen:{isExtended:true},open:()=>child},owned,bounds:()=>null,savedBounds:()=>({left:4100}),screenAccess(){},screenAttempt:null,windowEpoch:0,frameViewNames:['Perspective'],framePopupDocumentURL:()=> 'blob:https://example.test/fixture',frameTrackPopupURL(){},crypto:{randomUUID:()=>1},location:{href:'https://example.test/'},URL,waitForShell:async()=>doc,closing:false,document:{querySelectorAll:()=>[],createElement:elem},frameViewSections:new Map(),frameViewCanvases:new Map(),ioBlocked:false,inputTypes:[],subscriptions:[],capture(){},blockIO(){},setInterval:()=>1,save:()=>events.push('save'),restore:()=>new Promise(r=>resume=r),refresh:()=>events.push('refresh'),activateFrameView:()=>events.push('activate'),inspect:()=>({}),close:async i=>{events.push('close');owned.delete(i)},fileOperationError(){},inputDocument:null};vm.createContext(ctx);vm.runInContext(openBlock+';globalThis.testOpen=open',ctx);const task=ctx.testOpen(0);await new Promise(r=>setImmediate(r));events.length=0;ctx.inputDocument=null;owned.get(4).returning=true;child.closed=true;owned.delete(4);const replacement={index:4,label:'replacement'};if(reuse)owned.set(4,replacement);resume();await assert.rejects(task,/closed during placement/);check('Close during placement rejects without stale focus'+(reuse?' or ID reuse cleanup':''),events.length===0&&ctx.inputDocument===null&&(!reuse||owned.get(4)===replacement));}

const t=performance.now();for(let i=0;i<10000;i++)f.api.bounds(base,{screens:[screen,second]});const ms=performance.now()-t;check('10000 complete bounds calculations within 1000 ms',ms<1000);
const report={pass:true,checks,assertions:checks.length,timings:[{name:'10000 bounds',ms,budgetMs:1000}],sources:{'index.html':createHash('sha256').update(source).digest('hex')},scope:'CPU policy, not physical monitor placement'};fs.writeFileSync(new URL('results/viewport-placement-cpu.json',import.meta.url),JSON.stringify(report,null,2));console.log(JSON.stringify(report,null,2));
    return finalizeCapturedScript("viewportPlacement", _logs, _exitCode);
  })();
}

export const documentationCpuStages = [
  {id: "documentationSync", run: documentationSyncChecks},
  {id: "documentationButtonState", run: documentationButtonStateChecks},
  {id: "documentationEmptyEditor", run: documentationEmptyEditorChecks},
  {id: "documentationGeometry", run: documentationGeometryChecks},
  {id: "documentationClose", run: documentationCloseChecks},
  {id: "documentationHistory", run: documentationHistoryChecks},
  {id: "documentationHistoryEditor", run: documentationHistoryEditorChecks},
  {id: "documentationHistoryIme", run: documentationHistoryImeChecks},
  {id: "documentationHistoryMemory", run: documentationHistoryMemoryChecks},
  {id: "documentationHistoryLayer", run: documentationHistoryLayerChecks},
  {id: "helpF1State", run: helpF1StateChecks},
  {id: "viewportPrompt", run: viewportPromptChecks},
  {id: "viewportPlacement", run: viewportPlacementChecks},
];

export const documentationCpuChecks = (options = {}) => runCPUSuite("documentation-cpu", documentationCpuStages, options);

if (isMainModule(import.meta.url)) {
  Promise.resolve().then(() => runCPUSuite("documentation-cpu", documentationCpuStages, {cli: true, reportFile: "documentation-cpu.json"}));
}
