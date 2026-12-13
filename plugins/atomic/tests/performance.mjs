import { createHash } from 'node:crypto';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { launch, ready } from '../../../tools/browser.mjs';
import { printSuiteResult } from '../../../tests/test-policy.mjs';

const started = performance.now();
const s = await launch({ headless: !process.argv.includes('--visible') });
const errors = [];

try {
  await ready(s.page);
  s.page.on('pageerror', e => errors.push(e.stack));
  const report = await s.page.evaluate(async million => {
    const call = (name, args = {}) => frameAI.call(name, args);
    const a = await call('plugins.create', { plugin: 'atomic' }), h = a.hash;
    const c = (operation, args = {}) => call('plugins.command', { id: h, operation, args });
    const gpuErrors = [];
    frameEngine.renderer.device.addEventListener('uncapturederror', e => gpuErrors.push(e.error.message));

    const begin = performance.now();
    await c('create-crystal', {
      species: 6,
      lattice: 3,
      cells: million ? [100, 100, 100] : [22, 22, 22],
    });
    const createMs = performance.now() - begin;
    await call('scene.select', { ids: [h] });
    await call('view.set', { index: 0, single: true, shading: 'solid', focus: h });
    await call('diagnostics.frame', { frames: 2 });
    const frames = await call('diagnostics.frame', { frames: 8 });
    const status = await c('status');

    const selectionBegin = performance.now();
    await c('select-atoms', { ids: Array.from({ length: million ? 100000 : 1000 }, (_, i) => i + 1) });
    const selectMs = performance.now() - selectionBegin;
    const transformBegin = performance.now();
    await call('transform.set', { channel: 'position', axis: 1, value: 20 });
    const transformMs = performance.now() - transformBegin;
    const after = await c('inspect', { count: 2 });

    await c('select-atoms', { ids: Array.from({ length: status.atoms }, (_, i) => i + 1) });
    const beforeFull = await c('inspect', { count: 2 });
    const fullStart = performance.now();
    await call('transform.set', { channel: 'rotation', axis: 2, value: 23 });
    const fullRotateMs = performance.now() - fullStart;
    const full = await c('inspect', { count: 2 });

    const undoStart = performance.now();
    await call('edit.history', { action: 'undo' });
    const undoMs = performance.now() - undoStart;
    const undo = await c('inspect', { count: 2 });

    const redoStart = performance.now();
    await call('edit.history', { action: 'redo' });
    const redoMs = performance.now() - redoStart;
    const redo = await c('inspect', { count: 2 });

    const same = (x, y) => x.atoms.every((p, i) =>
      p.position.every((v, k) => Math.abs(v - y.atoms[i].position[k]) < 1e-6)
    );
    const history = {
      undo: same(undo, beforeFull),
      redo: same(redo, full),
      bytes: window.frameUIUndoBytes(),
    };

    await call('scene.select', { ids: [h] });
    const objectBefore = await c('inspect', { count: 2 });
    const objectStart = performance.now();
    await call('transform.set', { channel: 'position', axis: 0, value: 300 });
    const objectMoveMs = performance.now() - objectStart;
    const objectAfter = await c('inspect', { count: 2 });
    history.objectFramePreservesPositions = same(objectBefore, objectAfter);

    const namedStart = performance.now();
    const row = await c('create-selection', {
      tag: 'Fixed',
      ids: Array.from({ length: status.atoms }, (_, i) => i + 1),
      name: 'All atoms',
    });
    const namedSelectionMs = performance.now() - namedStart;

    const detachStart = performance.now();
    await call('scene.update', { id: row.hash, parent: '' });
    const detachMs = performance.now() - detachStart;
    const native = await call('scene.inspect');
    history.detached =
      (await c('status')).atoms === 0 &&
      native.objects.find(o => o.hash === row.hash)?.type === 'group' &&
      native.objects.filter(o => o.parent === row.hash).length === 1;
    history.afterDetachBytes = window.frameUIUndoBytes();

    const detachUndoStart = performance.now();
    await call('edit.history', { action: 'undo' });
    const detachUndoMs = performance.now() - detachUndoStart;
    history.detachUndo =
      (await c('status')).atoms === status.atoms &&
      (await call('scene.inspect')).objects.find(o => o.hash === row.hash)?.type === 'atomic_fixed';

    const detachRedoStart = performance.now();
    await call('edit.history', { action: 'redo' });
    const detachRedoMs = performance.now() - detachRedoStart;
    history.detachRedo =
      (await c('status')).atoms === 0 &&
      (await call('scene.inspect')).objects.find(o => o.hash === row.hash)?.type === 'group';
    history.afterDetachRedoBytes = window.frameUIUndoBytes();

    return {
      million,
      createMs,
      selectMs,
      transformMs,
      objectMoveMs,
      namedSelectionMs,
      detachMs,
      detachUndoMs,
      detachRedoMs,
      fullRotateMs,
      undoMs,
      redoMs,
      history,
      frames,
      status,
      after,
      gpuErrors,
      limits: {
        maxBufferSize: frameEngine.renderer.device.limits.maxBufferSize,
        maxBinding: frameEngine.renderer.device.limits.maxStorageBufferBindingSize,
      },
    };
  }, process.argv.includes('--million'));

  report.indexSHA256 = createHash('sha256')
    .update(await readFile(new URL('../../../index.html', import.meta.url)))
    .digest('hex');
  report.pluginSHA256 = createHash('sha256')
    .update(await readFile(new URL('../plugin.js', import.meta.url)))
    .digest('hex');
  report.errors = errors;
  const maxHistory = 256 * 1024 * 1024;
  report.pass =
    !errors.length &&
    !report.gpuErrors.length &&
    report.createMs < 20000 &&
    report.selectMs < 5000 &&
    report.transformMs < 10000 &&
    report.fullRotateMs < 10000 &&
    report.undoMs < 10000 &&
    report.redoMs < 10000 &&
    report.objectMoveMs < 500 &&
    report.namedSelectionMs < 10000 &&
    report.detachMs < 20000 &&
    report.detachUndoMs < 10000 &&
    report.detachRedoMs < 10000 &&
    report.history.detached &&
    report.history.detachUndo &&
    report.history.detachRedo &&
    report.history.afterDetachBytes <= maxHistory &&
    report.history.afterDetachRedoBytes <= maxHistory &&
    report.history.objectFramePreservesPositions &&
    report.history.undo &&
    report.history.redo &&
    report.history.bytes <= maxHistory;

  const resultsDir = new URL('../../../tests/results/', import.meta.url);
  await mkdir(resultsDir, { recursive: true });
  await writeFile(new URL('atomic-performance.json', resultsDir), JSON.stringify(report, null, 2));
  printSuiteResult('atomic-performance', report, performance.now() - started);
} finally {
  await s.close();
}
