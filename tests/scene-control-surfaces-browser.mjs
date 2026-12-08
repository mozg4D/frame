// Focused regression: unified Scene Control multi-overlay & multi-window surfaces,
// chromeless opaque placement, resize/anchor stability, live overlay<->window switching,
// shared-realm closures across popups, and programs.surfaces / programs.panel AI API.
import assert from 'node:assert/strict';
import {mkdir, readFile, writeFile} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import {launch, ready} from '../tools/browser.mjs';

const report = {pass: false, checks: [], errors: [], timings: []};
const check = (name, value, detail) => {
  assert.ok(value, name + (detail === undefined ? '' : ': ' + JSON.stringify(detail)));
  report.checks.push({name, pass: true});
};

const indexHash = async () => createHash('sha256').update(await readFile(new URL('../index.html', import.meta.url))).digest('hex');
const beforeHash = await indexHash();
let session;
try {
  session = await launch({headless: true});
  const {page, context} = session;
  context.on('page', p => p.on('pageerror', e => report.errors.push(e.message)));
  page.on('pageerror', e => report.errors.push(e.message));
  await page.setViewportSize({width: 1280, height: 720});
  await ready(page);

  const desc = await page.evaluate(() => frameAI.call('programs.describe'));
  check('programs.describe advertises multi-overlay, multi-window and fullscreen surfaces',
    desc.capabilities?.surfaces === true &&
    desc.capabilities?.multipleOverlays === true &&
    desc.capabilities?.multipleWindows === true &&
    desc.capabilities?.fullscreen === true,
    desc.capabilities);

  // Install a start:ready Scene Control program mounting 2 chromeless opaque overlays
  // with buttons inside the overlay that open multiple external windows sharing one closure.
  const t0 = performance.now();
  await page.evaluate(async () => {
    const a = await frameAI.call('authorData.get', {owner: 'scene'});
    const srcId = 'e1'.repeat(16), progId = 'e2'.repeat(16);
    const code = `
export function activate(ctx) {
  const shared = { count: 0, spawned: [] };
  globalThis.__scSurfaceShared = shared;

  const spawnExternal = (id, title) => {
    const h = ctx.control.register(({ document, root, surface }) => {
      const box = document.createElement('div');
      box.style.cssText = 'padding:12px';
      const heading = document.createElement('h2');
      heading.textContent = title;
      const btn = document.createElement('button');
      btn.dataset.bump = id;
      btn.textContent = 'Bump';
      btn.onclick = async () => {
        shared.count++;
        const out = globalThis.__scHudCounter;
        if (out) out.textContent = 'count:' + shared.count;
        await ctx.call('scene.create', { type: 'cube', name: 'From_' + id });
      };
      box.append(heading, btn);
      root.append(box);
    }, { id, mode: 'window', title, width: 340, height: 260, background: '#1b1d22' });
    shared.spawned.push(h);
    return h;
  };

  ctx.control.register(({ document, root }) => {
    const wrap = document.createElement('div');
    wrap.style.cssText = 'padding:8px';
    const counter = document.createElement('span');
    counter.id = 'hud-counter';
    counter.textContent = 'count:0';
    globalThis.__scHudCounter = counter;
    const b1 = document.createElement('button');
    b1.id = 'btn-open-win-1';
    b1.textContent = 'Open Win 1';
    b1.onclick = () => spawnExternal('ext-1', 'External Tool 1');
    const b2 = document.createElement('button');
    b2.id = 'btn-open-win-2';
    b2.textContent = 'Open Win 2';
    b2.onclick = () => spawnExternal('ext-2', 'External Tool 2');
    wrap.append(counter, b1, b2);
    root.append(wrap);
  }, {
    id: 'hud-tl',
    mode: 'overlay',
    anchor: 'top-left',
    x: 16,
    y: 16,
    width: 240,
    height: 100,
    background: '#181a1f',
    zIndex: 60
  });

  ctx.control.register(({ document, root }) => {
    const badge = document.createElement('div');
    badge.id = 'hud-br-label';
    badge.textContent = 'Bottom Right HUD';
    root.append(badge);
  }, {
    id: 'hud-br',
    mode: 'overlay',
    anchor: 'bottom-right',
    right: 20,
    bottom: 20,
    width: 200,
    height: 80,
    background: '#221c28',
    zIndex: 80
  });
}`;
    await frameAI.call('authorData.replace', {
      owner: 'scene',
      expected: {epoch: a.epoch, revision: a.data.revision},
      records: [
        {id: srcId, revision: 0, name: 'Multi surface source', kind: 'source', refs: [], payload: {language: 'javascript', text: code}},
        {id: progId, revision: 0, name: 'Multi surface program', kind: 'opaque', refs: [{kind: 'record', owner: 'scene', id: srcId}], payload: {format: 'frame.scene-control', version: 1, data: {source: 0, start: 'ready', context: 'main'}}},
      ],
    });
  });

  await page.locator('[data-surface-id="hud-tl"] #btn-open-win-1').waitFor();
  await page.locator('[data-surface-id="hud-br"] #hud-br-label').waitFor();
  report.timings.push({name: 'Mount dual Scene Control overlays', ms: performance.now() - t0, budget: 3000});

  // Verify chromeless opaque overlays positioned strictly inside #frame-views
  const layout1 = await page.evaluate(() => {
    const views = document.getElementById('frame-views').getBoundingClientRect();
    const tl = document.querySelector('[data-surface-id="hud-tl"]');
    const br = document.querySelector('[data-surface-id="hud-br"]');
    const tlStyle = getComputedStyle(tl), brStyle = getComputedStyle(br);
    const tlR = tl.getBoundingClientRect(), brR = br.getBoundingClientRect();
    return {
      views: {w: views.width, h: views.height},
      tl: {x: Math.round(tlR.left - views.left), y: Math.round(tlR.top - views.top), w: Math.round(tlR.width), h: Math.round(tlR.height), pad: tlStyle.padding, bg: tlStyle.backgroundColor, z: tlStyle.zIndex},
      br: {x: Math.round(brR.left - views.left), y: Math.round(brR.top - views.top), w: Math.round(brR.width), h: Math.round(brR.height), pad: brStyle.padding, bg: brStyle.backgroundColor, z: brStyle.zIndex},
      defaultButtons: document.querySelectorAll('#frame-control-overlays .frame-control-collapse').length,
    };
  });
  check('Top-left overlay is chromeless, opaque, and positioned at (16, 16, 240x100)',
    layout1.tl.x === 16 && layout1.tl.y === 16 && layout1.tl.w === 240 && layout1.tl.h === 100 &&
    layout1.tl.pad === '0px' && layout1.tl.bg === 'rgb(24, 26, 31)' && layout1.tl.z === '60' && layout1.defaultButtons === 0,
    layout1);
  check('Bottom-right overlay anchors 20px inside viewport bounds (never overlaps sidebar)',
    Math.abs(layout1.br.x - (Math.round(layout1.views.w) - 200 - 20)) <= 1 &&
    Math.abs(layout1.br.y - (Math.round(layout1.views.h) - 80 - 20)) <= 1 &&
    layout1.br.w === 200 && layout1.br.h === 80 && layout1.br.z === '80',
    layout1);

  // Resize viewport -> bottom-right overlay re-anchors automatically
  await page.setViewportSize({width: 1440, height: 900});
  await page.waitForFunction(() => {
    const views = document.getElementById('frame-views').getBoundingClientRect();
    const br = document.querySelector('[data-surface-id="hud-br"]').getBoundingClientRect();
    return Math.abs((br.right - views.left) - (views.width - 20)) <= 2 && Math.abs((br.bottom - views.top) - (views.height - 20)) <= 2;
  });
  check('Bottom-right overlay stays anchored after viewport resize', true);

  // Click buttons INSIDE overlay to spawn TWO concurrent external popup windows sharing live closure
  const [win1] = await Promise.all([page.waitForEvent('popup'), page.locator('#btn-open-win-1').click()]);
  await win1.locator('[data-bump="ext-1"]').waitFor();
  check('Overlay button opens external window 1 with custom title and zero default padding',
    (await win1.title()) === 'External Tool 1' &&
    (await win1.evaluate(() => getComputedStyle(document.body).padding)) === '0px');

  const [win2] = await Promise.all([page.waitForEvent('popup'), page.locator('#btn-open-win-2').click()]);
  await win2.locator('[data-bump="ext-2"]').waitFor();
  check('Overlay button opens second concurrent external window', (await win2.title()) === 'External Tool 2');

  // Click inside external window 1 -> mutates shared closure visible in main overlay AND calls ctx.call('scene.create')
  await win1.locator('[data-bump="ext-1"]').click();
  await page.waitForFunction(() => document.getElementById('hud-counter')?.textContent === 'count:1');
  await page.waitForFunction(async () => (await frameAI.call('scene.inspect')).objects.some(o => o.name === 'From_ext-1'));
  check('External window shares live JS closure with inline overlay and drives Frame AI API', true);

  // AI API programs.surfaces: list, reposition, hide/show, mode switch overlay <-> window, validation
  const listed = await page.evaluate(() => frameAI.call('programs.surfaces', {action: 'list'}));
  check('programs.surfaces lists all 4 active surfaces (2 overlays + 2 external windows)',
    listed.surfaces.length === 4 &&
    listed.surfaces.filter(s => s.mode === 'overlay').length === 2 &&
    listed.surfaces.filter(s => s.mode === 'window' && s.open).length === 2,
    listed);

  await page.evaluate(() => frameAI.call('programs.surfaces', {action: 'update', id: 'hud-tl', anchor: 'top-right', right: 14, y: 14, width: 260}));
  const moved = await page.evaluate(() => {
    const views = document.getElementById('frame-views').getBoundingClientRect();
    const tl = document.querySelector('[data-surface-id="hud-tl"]').getBoundingClientRect();
    return {rightGap: Math.round(views.right - tl.right), topGap: Math.round(tl.top - views.top), w: Math.round(tl.width)};
  });
  check('AI API programs.surfaces updates overlay anchor and dimensions live',
    Math.abs(moved.rightGap - 14) <= 1 && Math.abs(moved.topGap - 14) <= 1 && moved.w === 260,
    moved);

  await page.evaluate(() => frameAI.call('programs.surfaces', {action: 'close', id: 'hud-tl'}));
  check('AI API programs.surfaces hides overlay cleanly', await page.locator('[data-surface-id="hud-tl"]').isHidden());
  await page.evaluate(() => frameAI.call('programs.surfaces', {action: 'open', id: 'hud-tl'}));
  check('AI API programs.surfaces reopens overlay cleanly', await page.locator('[data-surface-id="hud-tl"]').isVisible());

  // Switch hud-br from overlay -> external window via AI API, then back to overlay!
  const [detachedBr] = await Promise.all([
    page.waitForEvent('popup'),
    page.evaluate(() => frameAI.call('programs.surfaces', {action: 'update', id: 'hud-br', mode: 'window', title: 'Detached HUD'})),
  ]);
  await detachedBr.locator('#hud-br-label').waitFor();
  check('AI API switches an inline overlay into an external window live',
    (await detachedBr.title()) === 'Detached HUD' && await page.locator('[data-surface-id="hud-br"]').count() === 0);

  await page.evaluate(() => frameAI.call('programs.surfaces', {action: 'update', id: 'hud-br', mode: 'overlay', anchor: 'bottom-left', x: 18, bottom: 18}));
  await page.locator('[data-surface-id="hud-br"] #hud-br-label').waitFor();
  check('AI API switches external window back to inline overlay and closes popup', detachedBr.isClosed());

  // Invalid surface arguments reject before mutation
  const rejected = await page.evaluate(async () => {
    const errs = [];
    for (const args of [{action: 'update', id: 'hud-tl', mode: 'invalid'}, {action: 'update'}, {action: 'open', id: 'missing-id'}]) {
      try { await frameAI.call('programs.surfaces', args); errs.push(null); }
      catch (e) { errs.push(e.message); }
    }
    return errs;
  });
  check('programs.surfaces validates arguments before mutation', rejected.every(Boolean), rejected);

  // Legacy default panel mode switch via programs.panel({ mode: 'overlay' })
  await page.evaluate(() => {
    window.__legacyUnreg = frameControl.register(({document, root}) => {
      const p = document.createElement('p'); p.id = 'legacy-auto-panel'; p.textContent = 'Auto Panel'; root.append(p);
    });
  });
  await page.evaluate(() => frameAI.call('programs.panel', {action: 'open', mode: 'overlay', anchor: 'center', width: 300, height: 200}));
  await page.locator('[data-surface-id="__default__"] #legacy-auto-panel').waitFor();
  check('programs.panel can mount default Scene Control as an inline viewport overlay', true);

  // New scene cleans up ALL overlays and closes ALL external windows
  await page.evaluate(() => frameAI.call('scene.new'));
  await page.waitForFunction(() => frameControl.inspect().panels === 0 && document.querySelectorAll('#frame-control-overlays [data-surface-id]').length === 0);
  check('scene.new disposes all overlays and closes all external windows',
    win1.isClosed() && win2.isClosed() && (await page.evaluate(() => frameControl.list().length === 0)));

  check('No uncaught JavaScript errors across main window and popups', report.errors.length === 0, report.errors);
  report.pass = true;
} catch (error) {
  report.error = error.stack || error.message;
  process.exitCode = 1;
} finally {
  await session?.close();
  report.indexHash = beforeHash;
  report.sourceUnchanged = (await indexHash()) === beforeHash;
  if (!report.sourceUnchanged) { report.pass = false; process.exitCode = 1; }
  await mkdir(new URL('./results/', import.meta.url), {recursive: true});
  await writeFile(new URL('./results/scene-control-surfaces-browser.json', import.meta.url), JSON.stringify(report, null, 2) + '\n');
  console.log(JSON.stringify(report, null, 2));
}
