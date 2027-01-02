import assert from 'node:assert/strict';

// CPU extraction only. Replay a *real* WASM refusal against an otherwise valid
// request. A bridge call whose result is ignored must not qualify as shared.
export async function checkDataWriteRoute(environment, core, owner, source, operation) {
  const author = operation === 'authorData.replace';
  const calls = [];
  let refusal, fieldExecId = null;
  const probe = Object.create(core, {
    editorSessionExec: {value(...args) {
      const result = core.editorSessionExec(...args);
      if (author) {
        if (args[1] !== 0 || args[2].name !== operation) return result;
        if (refusal && result.status === 1)
          core.editorSessionExec(args[0], 2, {execId: result.execId}, args[3]);
        calls.push(result);
        return refusal ?? result;
      }
      if (args[1] === 0 && args[2].name === operation) {
        if (result.status === 1 && result.requests?.[0]?.params?.phase === 'query') {
          fieldExecId = result.execId;
          return result;
        }
        if (result.status === 1) return result;
        calls.push(result);
        return refusal ?? result;
      }
      if (args[1] === 1 && fieldExecId !== null && args[2].execId === fieldExecId) {
        fieldExecId = null;
        if (refusal && result.status === 1)
          core.editorSessionExec(args[0], 2, {execId: result.execId}, args[3]);
        calls.push(result);
        return refusal ?? result;
      }
      return result;
    }},
    preflightFieldWrites: {value(...args) {
      const result = core.preflightFieldWrites(...args);
      if (!author) {
        calls.push(result);
        return refusal ?? result;
      }
      return result;
    }}
  });
  const editor = environment(probe);
  const read = () => author ? editor.call('authorData.get', {owner}) :
    editor.call('fields.read', {owner, field: 'name'});
  const initial = await read();
  const value = state => author ? state.data.records : state.value;
  const write = (state, next) => editor.call(operation, author ?
    {owner, expected: {epoch: state.epoch, revision: state.data.revision}, records: next} :
    {writes: [{owner, field: 'name', epoch: state.epoch, revision: state.revision, value: next}]});
  const changed = author ? [source] : 'Changed';
  const code = author ? 'INVALID_ARGUMENT' : 'CONFLICT';
  if (author) {
    await assert.rejects(write(initial, [{...source, revision: 1}]), {code});
  } else {
    await assert.rejects(write({...initial, revision: initial.revision + 1}, changed), {code});
  }
  assert.equal(calls.length, 1);
  refusal = calls[0];
  await assert.rejects(write(initial, changed), {code});
  assert.equal(calls.length, 2);
  assert.notDeepEqual(calls[1], refusal);
  assert.deepEqual(await read(), initial);
  assert.equal(editor.undo.length, 0);

  refusal = undefined;
  await write(initial, changed);
  assert.equal(calls.length, 3);
  assert.deepEqual(value(await read()), changed);
  assert.equal(editor.undo.length, 1);
  await editor.frameUndoUI(true);
  const restored = await read();
  assert.deepEqual(value(restored), value(initial));
  assert.notEqual(restored.epoch, initial.epoch);
  await write(restored, value(restored));
  assert.equal(calls.length, 4);
  assert.equal(editor.undo.length, 0);
  assert.deepEqual(await read(), restored);
  await editor.frameUndoUI(false);
  assert.deepEqual(value(await read()), changed);
  assert.equal(editor.undo.length, 1);
}
