import {gzipSync} from 'node:zlib';
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {chromium} from 'playwright';
import {ready, serve} from '../tools/browser.mjs';

// Installed inside the authoring script. Sample the real WASM entry count
// before every event and on drain, including calls outside the JS adapter.
function install() {
  let tx = 0, atomic = false, entries = 0;
  const events = [];
  function emit(phase, removed = 0, lifted = 0) {
    events.push({phase, origin:atomic?'api.batch':tx?'api':'direct', tx,
      revision:FrameAuthorData.generation, undo:frameSessionHistory(2)?.undoDepth||0,
      objects:nodes.length, selected:selected.size, removed, lifted});
  }
  function sample() {
    const current = window.testPlannerEntries();
    while (entries < current) { ++entries; emit('enter'); }
  }
  function event(phase, removed, lifted) {
    sample();
    if (phase === 'begin') atomic = true;
    emit(phase, removed, lifted);
  }
  window.testTrace = {event,sample,admit(ticket){tx=ticket;},
    drain() { sample(); tx = 0; atomic = false; return events.splice(0); },
    bypass() { return !!commitHierarchy(1,selected); }
  };
}

export function instrumentShell(html, wasm) {
  let source = html.toString().replaceAll('\r\n','\n');
  function replace(anchor, code) {
    assert.equal(source.split(anchor).length,2,'Expected one '+anchor);
    source = source.replace(anchor,()=>code);
  }
  const after = (anchor,code)=>replace(anchor,anchor+'\n'+code);
  const before = (anchor,code)=>replace(anchor,code+'\n'+anchor);
  const tag = source.match(/<meta name="frame-wasm" content="sha256-[^"]+">/)[0];
  replace(tag,'<meta name="frame-wasm" content="sha256-'+createHash('sha256').update(wasm).digest('base64')+'">');
  const payload = source.match(/<script id="frame-core" type="text\/plain">([^<]+)<\/script>/)[1];
  replace(payload,gzipSync(wasm).toString('base64'));
  before('function commitHierarchy(op,ids){','('+install.toString().replaceAll('\r\n','\n')+')();');
  after('compiled=mod;ex=inst.exports;mem=inst.exports.memory;',
    'window.testPlannerEntries = ex.frame_test_ungroup_entries; window.testGestureCount=ex.frame_test_gesture_count; '+
    'window.testHistoryEntry=ex.frame_test_history; window.testSelectionApplied=ex.frame_test_selection_applied;');
  after('if (selectionWrite) anchorId = focusId;', 'if(selectionWrite)window.testSelectionApplied();');
  after('focusId=anchorId=writes.selection.primary;', 'window.testSelectionApplied();');
  after('async function undoEdit(){','window.testHistoryEntry(0);');
  after('async function redoEdit(){','window.testHistoryEntry(1);');
  after("if(!ticket)fail('BUSY','Finish the active editor gesture first');",
    'window.testTrace.admit(ticket);');
  before('const out = commitHierarchy(1,a.ids === undefined ? selected : refs(a.ids).map(n=>n.id));',
    "window.testTrace.event('dispatch');");
  // Negative control for a host-side substitute that produces the right
  // result for the one-parent fixture without entering the shared handler.
  before('const size=ex.frame_wasm_edit_hierarchy_v1(op,ptr,count)>>>0;',
    "if (window.testTrace.skipPlanner) return [{node:rows[0],parent:null,anchor:rows[0]},{node:rows[1],parent:null,anchor:rows[0],local:frameEngine.packLocalFrame(rows[1].nativeHash)}];");
  after('const size=ex.frame_wasm_edit_hierarchy_v1(op,ptr,count)>>>0;', 'window.testTrace.sample();');
  after('selected=new Set(selection.map(n=>n.id));',
    "if(replace.size)window.testTrace.event(frameUITransaction > 0 ? 'apply' : 'unowned',replace.size,selection.length);");
  after('const commitRes=frameSessionHistory(3,{kind:1,approxBytes:entryBytes,uiBytes:entryBytes,flags:2,label:\'UI\'});',
    "window.testTrace.event(window.frameAtomicPending() ? 'stage' : 'commit');");
  after('if (atomic) frameBatchContext = { namesOnly };',
    "window.testTrace.event('begin');");
  after('frameTrimHistory();\n              frameRefreshProperties();',
    "window.testTrace.event('commit');");
  before('if (receipt.rolledBack && rollbacks)',
    "window.testTrace.event('rollback');");
  return source;
}

// Pin only the test browser's loopback endpoint to the Hub in its private
// profile. The release path loads the ordinary shell and WASM unchanged.
export async function documentBrowser({port, shell} = {}) {
  const server = await serve();
  let browser;
  async function close() { await browser?.close(); await server.close(); }
  try {
    browser = await chromium.launch({headless:true,channel:'chromium',executablePath:process.env.FRAME_BROWSER||undefined,
      args:['--enable-unsafe-webgpu','--disable-background-timer-throttling','--disable-renderer-backgrounding',
        ...port?['--host-resolver-rules=MAP 127.0.0.1:38450 127.0.0.1:'+port]:[]]});
    const page = await browser.newPage({viewport:{width:1280,height:900},deviceScaleFactor:1,serviceWorkers:'block'});
    if(shell){
      await page.route(server.url+'/index.html',route=>route.fulfill({body:shell,contentType:'text/html; charset=utf-8'}));
    }
    await page.goto(server.url+'/index.html');
    await ready(page);
    const adapter = await page.evaluate(()=>{
      const info = frameEngine.renderer.device.adapterInfo;
      return {vendor:info.vendor,description:info.description,fallback:info.isFallbackAdapter,dpr:devicePixelRatio};
    });
    assert.ok(adapter.vendor && !adapter.fallback && !/swiftshader|llvmpipe|software/i.test(JSON.stringify(adapter)));
    assert.equal(adapter.dpr,1);
    if(!shell)return {adapter,close,page};
    return {adapter,close,page,
      call:(name,args={})=>page.evaluate(([n,a])=>frameAI.call(n,a),[name,args]),
      drain:()=>page.evaluate(()=>window.testTrace.drain()),
      bypass:()=>page.evaluate(()=>window.testTrace.bypass()),
      skipPlanner:()=>page.evaluate(async()=>{
        window.testTrace.skipPlanner = true;
        try { await frameAI.call('scene.ungroup',{}); }
        finally { window.testTrace.skipPlanner = false; }
      })
    };
  } catch (error) { await close(); throw error; }
}
