import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import test from 'node:test';
import {quadPatchReadyFixture} from './quad-patch-source-fixture.mjs';

const html = await readFile(new URL('../index.html', import.meta.url), 'utf8');
const ready = quadPatchReadyFixture(html);

test('Quad Patch admission covers every ready/disposed/draw/resource combination', () => {
  for (const isReady of [false, true]) for (const disposed of [false, true]) {
    for (const hasDraw of [false, true]) for (const hasBuffers of [false, true]) {
      const drawMesh = hasDraw ? {buffers: hasBuffers ? [{}] : []} : null;
      const mesh = {quadPatchState: {ready: isReady, disposed, drawMesh}};
      assert.equal(ready(mesh), isReady && !disposed && hasDraw && hasBuffers ? drawMesh : null,
        JSON.stringify({isReady, disposed, hasDraw, hasBuffers}));
    }
  }
  for (const mesh of [undefined, null, {}, {quadPatchState: {}}, {quadPatchState: {ready: true, drawMesh: {}}}]) {
    assert.equal(ready(mesh), null);
  }
});

test('Quad Patch state transitions retain identity and reject retired resources', () => {
  const drawMesh = {buffers: [{id: 'original'}]};
  const state = {ready: false, disposed: false, drawMesh};
  const mesh = {quadPatchState: state};
  assert.equal(ready(mesh), null);
  state.ready = true;
  assert.equal(ready(mesh), drawMesh);
  state.disposed = true;
  assert.equal(ready(mesh), null);
  state.disposed = false;
  drawMesh.buffers.length = 0;
  assert.equal(ready(mesh), null);
  const replacement = {buffers: [{}]};
  state.drawMesh = replacement;
  assert.equal(ready(mesh), replacement);
  mesh.quadPatchState = null;
  assert.equal(ready(mesh), null);
});
