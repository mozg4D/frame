# Platform API behavior and legacy native matrix

## Platform behavioral suite

### Build and execution

The suite was tested against commit `5f223d20645d98a1b36889570af3db15f30cd564`, a descendant of `32235a4`, using the actual portable C++23 CPU bridge. The build was completed before executing either matrix. Only `tests/pro-api-behavior-platform.mjs` and this report are deliverable changes. Production sources, existing tests, fixtures, and CMake files were not edited.

```sh
python3 native/tests/build_cpu.py
node tests/pro-api-behavior-platform.mjs
```

CMake was absent from the initial shell PATH. The successful build used the already-installed binary directory `/workspace/scratch/9d4bb54230bf/frame/native/build/cpu/build-tools/cmake/data/bin` prepended to PATH; the build script and its arguments were unchanged. Dependency: meshoptimizer `v1.3` (`9e1f07b159d3cb777f1c67ed31fc11fd117986f4`), copied by a local Git clone. Build configuration: GCC 14.2.0, C++23, Release, `FRAME_CPU_TESTS_ONLY=ON`, coverage OFF. Build receipt: `native/build/cpu/build-receipt.json`, status `PASS`. This is CPU qualification only.

Build bridge SHA-256: `3adc773b7732770013d053776dad6cd975aba65f0dd2c968aaec5c06f45a2e1c`.

### Exact final output summary

```text
PLATFORM SUMMARY: 76 passed, 35 failed, 111 total; 1031 assertions, 1099 calls; 0 cleanup failures.
```

The requested command exited `1`. No cases are skipped or marked expected failures; all 35 discrepancies remain active failing cases. Each case uses a fresh native process, so an earlier failure cannot manufacture a later one. The registry exposes 217 tools; no response fields are fabricated. Counts are test-case results, unlike the legacy runner's duplicate assertion/scenario rows. Assertion totals count reached assertions, including the first failed assertion; assertions after an early failure are not claimed as executed. Calls count transport requests, not individual commands inside batches.

All file fixtures use `mkdtemp` under `os.tmpdir()` and are deleted in `finally`. Independent external writers use their own real native bridges and close in `finally`. The suite writes no report or fixture into the repository. Optional `--filter=<id substring>` selects a reproducer; `--json` adds the full result/failed-call trace to stdout.

### Observation and contract choices

- Every ordinary call verifies its name and top-level keys against the actual `bridge.listTools()` schema. Deliberately malformed batch inputs use the real raw request path.
- `api.batch` results live at the top level of the native wire envelope. Tests use `bridge.request` and decode individual results with the existing decoder, because `bridge.call` does not expose a successful top-level batch result array.
- Direct-schema preflight must prevent all partial mutation; runtime failures retain completed earlier commands as the documented non-atomic batch contract requires. Both `continueOnError` policies are asserted.
- Collaboration New clears claims and rotates document tokens while intentionally retaining participant identities and cached receipts, as specified by AGENTS.md.
- Native declarative `programs.list/get/set/delete/run` use the actual formula/widget DSL. They are distinct from browser ESM activation APIs.
- Document editing/search offsets use JavaScript UTF-16 indices. Separate registered `doc.undo`/`doc.redo` commands test Doc history; program effects are required to participate in unified `edit.history`.
- The existing read-only HASH codec decodes bytes exported by the native core, providing independent observations of persisted camera/plant/light metadata and full authored matrices. It never simulates scene state. A small SPL1 metadata reader checks camera settings.
- STL triangle counts test effective isolation visibility and linked-instance geometry, where an instance need not own an inspectable mesh itself.
- Near/far/projection and `stock.create` gaps are explicit capability failures. No guessed parameter names are sent. Full stock preset/range/history behavior cannot execute until a stock creation API exists.
- All 16 actual plant presets are tested. The three extra names falsely advertised by the catalogue are separate failures. Zero-growth/zero-ground-density empty geometry is intentionally tested as empty, not demanded to produce an STL surface.

### Full platform pass/fail table

| # | Test case | Result | Assertions reached | Transport calls |
|---:|---|---|---:|---:|
| 1 | `registry/platform-schema` | PASS | 47 | 1 |
| 2 | `batch/positional-create-transform-inspect` | PASS | 23 | 10 |
| 3 | `batch/alias-string-create-transform-inspect` | PASS | 23 | 10 |
| 4 | `batch/alias-object-create-transform-inspect` | PASS | 23 | 10 |
| 5 | `batch/transform-set-settles-before-inspect` | FAIL | 6 | 3 |
| 6 | `batch/preflight-atomicity/unknown-key` | PASS | 5 | 6 |
| 7 | `batch/preflight-atomicity/wrong-vector-length` | PASS | 5 | 6 |
| 8 | `batch/preflight-atomicity/missing-required` | PASS | 5 | 6 |
| 9 | `batch/preflight-atomicity/unknown-tool` | PASS | 5 | 6 |
| 10 | `batch/preflight-atomicity/forward-reference` | PASS | 5 | 6 |
| 11 | `batch/preflight-atomicity/duplicate-alias` | PASS | 5 | 6 |
| 12 | `batch/runtime-partial/continue=false` | PASS | 5 | 4 |
| 13 | `batch/runtime-partial/continue=true` | PASS | 5 | 4 |
| 14 | `batch/reject-nested-collab.participants` | FAIL | 1 | 3 |
| 15 | `batch/reject-nested-api.batch` | FAIL | 1 | 3 |
| 16 | `collab/multi-participant-presence-pagination-leave` | PASS | 18 | 13 |
| 17 | `collab/hierarchy-claims-overlap-advisory-and-release` | PASS | 16 | 20 |
| 18 | `collab/messages-events-cursors-and-stream-reset` | PASS | 8 | 12 |
| 19 | `collab/idempotent-run-receipt-and-payload-reuse` | PASS | 10 | 10 |
| 20 | `collab/idempotency-ignores-object-key-order` | FAIL | 0 | 4 |
| 21 | `collab/optimistic-concurrency-matching-and-stale` | PASS | 16 | 17 |
| 22 | `collab/failed-and-partial-results-are-cached` | PASS | 8 | 7 |
| 23 | `collab/new-clears-claims-retains-participants-and-receipts` | PASS | 8 | 13 |
| 24 | `collab/rejected-update-does-not-partially-mutate-presence` | FAIL | 2 | 5 |
| 25 | `programs/declarative-crud-and-unicode-title` | PASS | 10 | 15 |
| 26 | `programs/formulas-transform-material-and-root-owned-fields` | PASS | 4 | 23 |
| 27 | `programs/invalid-formulas-are-inert-and-disabled-formula` | PASS | 21 | 15 |
| 28 | `programs/disabled-button-must-be-inert` | FAIL | 1 | 6 |
| 29 | `programs/create-undo-redo` | FAIL | 1 | 4 |
| 30 | `programs/update-undo-redo` | FAIL | 1 | 5 |
| 31 | `programs/delete-undo-redo` | FAIL | 1 | 5 |
| 32 | `programs/transform-effect-undo-redo` | FAIL | 2 | 17 |
| 33 | `programs/material-effect-undo-redo` | FAIL | 2 | 17 |
| 34 | `programs/field-effect-undo-redo` | FAIL | 2 | 17 |
| 35 | `programs/multiple-effects-one-consistent-undo-redo` | FAIL | 2 | 16 |
| 36 | `docs/unicode-crud-metadata-and-local-history` | PASS | 11 | 17 |
| 37 | `docs/replace-utf16-😀` | PASS | 4 | 10 |
| 38 | `docs/replace-utf16-🚀` | PASS | 4 | 10 |
| 39 | `docs/utf16-insert-delete-and-cyrillic-replacement` | PASS | 6 | 13 |
| 40 | `docs/reject-negative-without-mutation` | PASS | 3 | 8 |
| 41 | `docs/reject-reversed-without-mutation` | PASS | 3 | 8 |
| 42 | `docs/reject-out-of-bounds-without-mutation` | PASS | 3 | 8 |
| 43 | `docs/reject-split-smile-start-without-mutation` | PASS | 3 | 8 |
| 44 | `docs/reject-split-smile-end-without-mutation` | PASS | 3 | 8 |
| 45 | `docs/reject-split-rocket-start-without-mutation` | PASS | 3 | 8 |
| 46 | `docs/reject-wrong-expected-without-mutation` | PASS | 3 | 8 |
| 47 | `docs/stale-cas-protects-every-edit` | PASS | 12 | 18 |
| 48 | `docs/search-utf16-offset-😀` | FAIL | 1 | 5 |
| 49 | `docs/search-utf16-offset-🚀` | FAIL | 1 | 5 |
| 50 | `docs/search-utf16-offset-Пуск` | FAIL | 1 | 5 |
| 51 | `docs/search-repeated-ascii-and-empty-query` | PASS | 3 | 7 |
| 52 | `plugins/registration-list-describe-and-history` | PASS | 15 | 15 |
| 53 | `plugins/invalid-registration-and-unknown-operation` | PASS | 9 | 13 |
| 54 | `plugins/native-no-argument-invocation` | PASS | 1 | 4 |
| 55 | `plugins/native-argument-forwarding` | FAIL | 0 | 3 |
| 56 | `isolation/authored-visibility-selection-and-history` | PASS | 7 | 16 |
| 57 | `isolation/effective-export-includes-descendants-only` | PASS | 18 | 12 |
| 58 | `isolation/toggle-selection-invalid-id-and-new` | PASS | 7 | 17 |
| 59 | `files/save-as-open-hash-scene-docs-program-roundtrip` | PASS | 9 | 19 |
| 60 | `files/save-as-publishes-current-baseline-after-write` | FAIL | 1 | 4 |
| 61 | `files/plain-save-reuses-binding-and-failed-save-preserves-it` | PASS | 6 | 12 |
| 62 | `files/unbound-save-and-file-requests` | PASS | 18 | 21 |
| 63 | `files/request-rejects-unknown-action` | FAIL | 1 | 2 |
| 64 | `files/in-memory-save-as-preserves-binding-and-selection` | PASS | 5 | 7 |
| 65 | `files/merge-guid-collisions-one-undo-preserves-binding` | PASS | 12 | 16 |
| 66 | `files/invalid-merge-preserves-scene-binding-and-history` | PASS | 4 | 9 |
| 67 | `files/share-roundtrip-preserves-authoring-without-file-binding` | PASS | 7 | 16 |
| 68 | `files/external-root-change-wait-and-reviewed-reload` | PASS | 16 | 14 |
| 69 | `files/local-authoring-marks-bound-document-dirty` | FAIL | 4 | 8 |
| 70 | `files/reload-rejects-stale-baseVersion` | FAIL | 1 | 10 |
| 71 | `files/reload-rejects-stale-version` | FAIL | 1 | 10 |
| 72 | `files/sync-never-overwrites-detected-external-change` | FAIL | 3 | 8 |
| 73 | `files/instances-list-detect-linked-changes-and-wait` | PASS | 16 | 15 |
| 74 | `files/instances-have-evaluated-external-geometry` | FAIL | 0 | 7 |
| 75 | `files/instances-sync-rebuilds-updated-external-geometry` | FAIL | 1 | 12 |
| 76 | `files/instance-localization-loads-current-data-and-history` | PASS | 15 | 19 |
| 77 | `lights/light/configure-transform-undo-redo` | PASS | 30 | 21 |
| 78 | `lights/pointLight/configure-transform-undo-redo` | PASS | 30 | 21 |
| 79 | `lights/ranges-target-validation-and-partial-update` | PASS | 6 | 13 |
| 80 | `camera/configure-all-registered-properties-and-history` | PASS | 13 | 11 |
| 81 | `camera/fov-boundaries-and-invalid-target` | PASS | 19 | 13 |
| 82 | `camera/authored-frame-survives-unrelated-undo` | PASS | 13 | 16 |
| 83 | `camera/required-near-capability` | FAIL | 1 | 1 |
| 84 | `camera/required-far-capability` | FAIL | 1 | 1 |
| 85 | `camera/required-projection-capability` | FAIL | 1 | 1 |
| 86 | `catalogue/portable-families-and-preset-lists` | PASS | 18 | 4 |
| 87 | `stock/required-create-command` | FAIL | 1 | 1 |
| 88 | `stock/catalogue-car-creation` | FAIL | 1 | 3 |
| 89 | `stock/catalogue-human-creation` | FAIL | 1 | 3 |
| 90 | `plants/oak/geometry-parameters-history` | PASS | 18 | 11 |
| 91 | `plants/spruce/geometry-parameters-history` | PASS | 18 | 11 |
| 92 | `plants/pine/geometry-parameters-history` | PASS | 18 | 11 |
| 93 | `plants/birch/geometry-parameters-history` | PASS | 18 | 11 |
| 94 | `plants/palm/geometry-parameters-history` | PASS | 18 | 11 |
| 95 | `plants/willow/geometry-parameters-history` | PASS | 18 | 11 |
| 96 | `plants/bush/geometry-parameters-history` | PASS | 18 | 11 |
| 97 | `plants/fern/geometry-parameters-history` | PASS | 18 | 11 |
| 98 | `plants/grass/geometry-parameters-history` | PASS | 18 | 11 |
| 99 | `plants/daisy/geometry-parameters-history` | PASS | 18 | 11 |
| 100 | `plants/poppy/geometry-parameters-history` | PASS | 18 | 11 |
| 101 | `plants/lavender/geometry-parameters-history` | PASS | 18 | 11 |
| 102 | `plants/iris/geometry-parameters-history` | PASS | 18 | 11 |
| 103 | `plants/poplar/geometry-parameters-history` | PASS | 18 | 11 |
| 104 | `plants/shrub/geometry-parameters-history` | PASS | 18 | 11 |
| 105 | `plants/tall-grass/geometry-parameters-history` | PASS | 18 | 11 |
| 106 | `plants/catalogue-bamboo/geometry-parameters-history` | FAIL | 7 | 5 |
| 107 | `plants/catalogue-cactus/geometry-parameters-history` | FAIL | 7 | 5 |
| 108 | `plants/catalogue-ivy/geometry-parameters-history` | FAIL | 7 | 5 |
| 109 | `plants/range-boundaries-and-deterministic-seed` | PASS | 30 | 22 |
| 110 | `plants/zero-growth-and-zero-ground-density-are-empty` | PASS | 18 | 13 |
| 111 | `plants/invalid-preset-rejects-without-mutation` | FAIL | 1 | 4 |

### Platform discrepancies and minimal reproducers

All 35 platform failures are portable core/API gaps. The table groups shared causes without reducing the exact failing-case count above. Capability failures are explicit missing coverage; they are not reported as successful execution of nonexistent features.

| Group | Failing cases | Confirmed discrepancy | Exact owning editor file / symbol |
|---|---:|---|---|
| P01 | 1 | `transform.set` leaves stale world coordinates for the next command inside a batch. A subsequent standalone inspect is correct. | `native/src/editor/frame_ai_bridge.cpp::executeFrameAiJson`, local `executeValidatedBatch`; `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands`, `transform.set` handler |
| P02 | 2 | Batch preflight admits forbidden `collab.*` and nested `api.batch`. Nested batch returns its empty placeholder instead of executing or rejecting. | `native/src/editor/frame_ai_bridge.cpp::preflightBatchCall`; `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands`, `api.batch` placeholder |
| P03 | 1 | Reordered JSON object keys cause an otherwise identical `requestId` replay to reject `REQUEST_ID_REUSED`. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands`, `collab.run`, raw `sig` construction |
| P04 | 1 | Rejected `collab.update` changes name/task before rejecting invalid TTL. | Same registration function, `collab.update` handler |
| P05 | 1 | Disabled declarative programs still execute button commands. | `native/src/editor/command_bus.cpp::registerCoreSceneCommands`, `programs.run` button dispatch before enabled evaluation |
| P06 | 7 | Program create/update/delete and transform/material/field/combined formula effects create no unified Undo entry. | Same registration function, `programs.set`, `programs.delete`, `programs.run`; evaluator: `native/src/scene/scene_store.cpp::SceneStore::evaluateSceneControlProgram` / `applySceneControlProperty` |
| P07 | 3 | `docs.search` reports UTF-8 byte offsets instead of UTF-16 indices for Cyrillic and emoji. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands`, `docs.search` serializes byte `pos` |
| P08 | 1 | `plugins.command` forwards the nested object as a single `args` key instead of the target command's arguments. | Same registration function, `plugins.command`; `native/src/editor/plugin_host.cpp::PluginHost::invokeCommand` |
| P09 | 1 | Save records the empty/pre-flush file stamp; immediate `scene.file` falsely reports an external conflict. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands`, local `doSaveHash`, `noteRootDocumentEvent` before output stream close |
| P10 | 1 | `scene.file.request` accepts an arbitrary unsupported action. | Same registration function, `scene.file.request` only checks nonempty action |
| P11 | 1 | Unsaved local edits leave `scene.file.dirty:false`. | Same registration function, `scene.file` delegates to `native/src/io/file_instance.cpp::FileInstanceManager::formatProjectChangesJson`, which emits a constant false |
| P12 | 2 | `scene.file.reload` ignores both required version tokens and discards a local draft when either is stale. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands`, `scene.file.reload` ignores its `CommandArgs` |
| P13 | 1 | Sync overwrites a detected external file revision with stale in-memory scene content, even with `verify:true`. | Same registration function, `scene.file.sync` checks `FrameAiSessionState::externalModified`, which is only assigned false; watcher uses separate `rootExternalDirty_` |
| P14 | 2 | Linked file instances have no evaluated geometry, including after update detection and sync. Explicit Make Editable localization works. | `native/src/editor/command_bus.cpp::registerCoreSceneCommands`, `scene.createFileInstance`; `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands`, `scene.file.sync`. No CPU command-path call to `FileInstanceManager::syncExternalInstances`; transport barrier is in `native/tests/frame_core_bridge.cpp::main` |
| P15 | 3 | Camera schema lacks near clip, far clip, and orthographic/perspective projection controls. | `native/src/editor/command_bus.cpp::registerCoreSceneCommands`, `camera.configure` schema; underlying `native/src/scene/scene_store.hpp::CameraParams` also lacks these properties |
| P16 | 3 | `stock.create` is unregistered, and the advertised `car`/`human` types are rejected by `scene.create`. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands`, `scene.catalogue` advertisement / `scene.create` dispatch; no stock creation registration in `command_bus.cpp` |
| P17 | 4 | Catalogue advertises bamboo/cactus/ivy, but they silently create oak. Unknown presets also silently create oak. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands`, `scene.catalogue`; `native/src/editor/command_bus.cpp::registerCoreSceneCommands`, `plant.create` does not validate `plants::parsePlantPreset` fallback |
| **Total** | **35** | **17 groups of underlying discrepancies** | |

The snippets below use this real-bridge setup. Each independent snippet starts from a fresh process or `scene.new`, and closes the bridge in `finally`:

```js
import assert from 'node:assert/strict';
import {connectNativeBridge} from './tests/native-bridge.mjs';
const b = await connectNativeBridge({
  executable: 'native/build/cpu/frame_core_bridge',
  repoRoot: process.cwd(),
  mode: 'cpu-core',
});
const call = (name, args = {}) => b.call(name, args);
try {
  await call('scene.new');
  // Insert one reproducer below.
} finally {
  await b.close();
}
```

#### P01 — Batch observation barrier

```js
const result = await b.request({op: 'call', tool: 'api.batch', args: {commands: [
  {name: 'scene.create', args: {type: 'group', name: 'Part'}},
  {name: 'transform.set', args: {ids: ['$ref:0'], channel: 'position', axis: 0,
    value: 125, coordinates: 'world'}},
  {name: 'scene.inspect'},
]}});
const inside = JSON.parse(result.results[2].message).objects[0].pos;
const outside = (await call('scene.inspect')).objects[0].pos;
assert.deepEqual(inside, outside);
// Actual inside [0,0,0], outside [0.125,0,0].
```

Reproduce: `node tests/pro-api-behavior-platform.mjs --filter=batch/transform-set-settles-before-inspect`.

#### P02 — Forbidden nested admissions

```js
const nested = {name: 'collab.participants'};
// Second failing variant:
// const nested = {name:'api.batch', args:{commands:[
//   {name:'scene.create',args:{type:'group',name:'Inner'}}
// ]}};
const result = await b.request({op:'call', tool:'api.batch', args:{commands:[
  {name:'scene.create',args:{type:'group',name:'Must not exist'}}, nested,
]}});
assert.equal(result.ok, false);
assert.equal((await call('scene.inspect')).count, 0);
// Both actually return ok:true and leave count:1. The nested batch produces
// {results:[],ok:true} without creating its inner object.
```

Reproduce both: `node tests/pro-api-behavior-platform.mjs --filter=batch/reject-nested-`.

#### P03 — Semantic idempotency

```js
const session = (await call('collab.join', {name:'Alice'})).participant.id;
const request = {session, requestId:'same', name:'scene.create'};
const first = await call('collab.run', {...request,args:{type:'group',name:'Part'}});
const retry = await call('collab.run', {...request,args:{name:'Part',type:'group'}});
assert.deepEqual(retry, first);
// Actual second call throws REQUEST_ID_REUSED. Exact key-order replay passes.
```

Reproduce: `node tests/pro-api-behavior-platform.mjs --filter=collab/idempotency-ignores-object-key-order`.

#### P04 — Rejected presence update partially commits

```js
const session = (await call('collab.join', {name:'Alice',task:'Original'})).participant.id;
await assert.rejects(call('collab.update', {
  session, name:'Changed despite error', task:'Changed task', ttlSeconds:0,
}), /ttlSeconds/);
const participant = (await call('collab.participants')).items[0];
assert.equal(participant.name, 'Alice');
assert.equal(participant.task, 'Original');
// Actual name/task are the rejected new values.
```

Reproduce: `node tests/pro-api-behavior-platform.mjs --filter=collab/rejected-update`.

#### P05 — Disabled button execution

```js
await call('programs.set', {
  id:'disabled', enabled:false, source:'button add scene.createGroup',
});
await call('programs.run', {id:'disabled'});
assert.equal((await call('scene.inspect')).count, 0);
// Actual count:1. Disabled formula-only programs correctly remain inert.
```

Reproduce: `node tests/pro-api-behavior-platform.mjs --filter=programs/disabled-button`.

#### P06 — Seven program-history cases

Minimal execution case:

```js
await call('scene.create', {type:'group',name:'Control'});
await call('programs.set', {id:'calc',source:'formula Control pos.x = 5'});
await call('edit.history', {action:'clear'});
await call('programs.run', {id:'calc'});
assert.equal((await call('edit.history', {action:'status'})).undoDepth, 1);
// Actual position [5,0,0], undoDepth:0. Undo and Redo reject Nothing to undo/redo.
```

Definition variants clear history immediately before `programs.set` (create or replace an existing ID), or before `programs.delete` on an existing ID. Each should record one definition change; all currently leave depth 0. Single material and field variants use:

```js
// Material setup, followed by history clear + programs.run:
await call('material.create', {name:'Finish',params:{rough:20}});
await call('programs.set', {id:'material',source:'formula material:Finish mat.rough = 75'});

// Field setup, followed by history clear + programs.run:
await call('fields.write', {name:'output',numValue:-2});
await call('programs.set', {id:'field',source:'formula * field.output = 19'});
```

Both effects mutate their real targets but add no Undo entry. The combined case uses the six-effect source in the suite (`gain` slider, three position components, roughness, root field, owner field) and requires one Undo to restore all pre-run values, then Redo to restore every result. Its same depth-0 failure prevents the later Undo/Redo assertions from executing. Those later assertions remain active in the test for the eventual fix.

Reproduce the seven failing history cases: `node tests/pro-api-behavior-platform.mjs --filter=undo-redo` (also includes the two passing light-history cases).

#### P07 — UTF-16 search indices

```js
const text = 'Привет 😀\nПуск 🚀!';
await call('docs.create', {text,version:(await call('docs.get')).version});
for (const query of ['😀','🚀','Пуск']) {
  const [match] = await call('docs.search', {query});
  assert.equal(match.offset, text.indexOf(query));
}
```

| Query | Expected UTF-16 index | Actual byte offset |
|---|---:|---:|
| `😀` | 7 | 13 |
| `🚀` | 15 | 27 |
| `Пуск` | 10 | 18 |

`docs.inspect` correctly reports 18 UTF-16 units / 32 UTF-8 bytes, and `docs.replace` correctly accepts `[7,9)` for `😀`. This isolates the defect to search offset serialization. Reproduce: `node tests/pro-api-behavior-platform.mjs --filter=docs/search-utf16`.

#### P08 — Plugin invocation arguments

```js
await call('plugins.create', {plugin:'platform_probe'});
await call('plugins.command', {
  id:'platform_probe', operation:'scene.create', args:{type:'group',name:'ViaPlugin'},
});
// Actual error: Unknown parameter 'args' for command 'scene.create'.
// A no-argument operation:'scene.inspect' succeeds on the same registered host.
```

Reproduce: `node tests/pro-api-behavior-platform.mjs --filter=plugins/native-argument-forwarding`.

#### Temporary-file setup for P09–P14

All executable file reproducers are already enclosed by the suite's `withTemp` / `withPeer` `finally` blocks. Their minimal common setup is:

```js
import {mkdtemp, readFile, rm} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
const dir = await mkdtemp(join(tmpdir(), 'frame-platform-repro-'));
try {
  const file = join(dir, 'root.hash');
  const original = await call('scene.create', {type:'group',name:'Original'});
  await call('scene.saveAs', {path:file});
  // Insert a file reproducer. Independent writer bridges must also close in finally.
} finally {
  await rm(dir, {recursive:true,force:true});
}
```

The suite creates external updates through a second real bridge, closes it, and deliberately advances mtime by two seconds without sleeping. It also changes the content, so results do not depend on timing or same-size rewrites.

#### P09 — False conflict immediately after Save

Immediately after the common save:

```js
const state = await call('scene.file');
assert.equal(state.state, 'current');
assert.equal(state.rootModified, false);
assert.equal(state.baseVersion, state.diskVersion);
// Actual baseVersion:'0:cbf29ce484222325', nonempty diskVersion,
// state:'conflict', rootModified:true. The save response already reported success.
```

Reproduce: `node tests/pro-api-behavior-platform.mjs --filter=files/save-as-publishes-current-baseline-after-write`.

#### P10 — Invalid file-action enum

```js
await assert.rejects(call('scene.file.request', {action:'not-a-file-action'}));
// Actual {action:'not-a-file-action',pending:true}.
```

No disk write is performed by this test. Reproduce: `node tests/pro-api-behavior-platform.mjs --filter=files/request-rejects-unknown-action`.

#### P11 — Missing local dirty tracking

```js
await call('scene.open', {path:file}); // Establish a correct disk baseline.
await call('scene.update', {id:original.hash,name:'Unsaved local draft'});
assert.equal((await call('scene.file')).dirty, true);
// Actual dirty:false despite scene.inspect observing the new name.
```

Reproduce: `node tests/pro-api-behavior-platform.mjs --filter=files/local-authoring-marks-bound-document-dirty`.

#### P12 — Stale reload tokens ignored

Open the saved file, rename the local object to `Local draft`, and let the independent writer save a different scene to the same temporary path. Then:

```js
const changed = await call('scene.file.changes');
await assert.rejects(call('scene.file.reload', {
  baseVersion:'stale-token', version:changed.diskVersion,
}));
// Second independent failing case:
// {baseVersion:changed.baseVersion, version:'stale-token'}
// Actual success opens the disk file and discards Local draft in both cases.
```

Reproduce both: `node tests/pro-api-behavior-platform.mjs --filter=files/reload-rejects-stale-`.

#### P13 — External overwrite during sync

Starting from a clean opened document, let an independent writer replace the temporary file with `External must survive`, then:

```js
const changed = await call('scene.file.changes');
assert.equal(changed.rootModified, true);
const externalBytes = await readFile(file);
await call('scene.file.sync', {verify:true});
assert.deepEqual(await readFile(file), externalBytes);
// Actual sync says Saved, overwrites the external bytes with the editor's
// stale scene, and does not reload the external object.
```

The suite accepts a safe conflict rejection as an alternative to successful reload, but it never accepts overwriting externally changed bytes. The entire check runs only on its own temporary file. Reproduce: `node tests/pro-api-behavior-platform.mjs --filter=files/sync-never-overwrites-detected-external-change`.

#### P14 — File instances never evaluate in CPU command path

Use the independent writer to save one cube into `part.hash` under the temporary directory:

```js
const instance = await call('scene.create', {
  type:'instance',name:'Linked',params:{file:partPath},
});
await call('scene.saveAs', {path:assemblyPath});
await call('scene.open', {path:assemblyPath});
await call('scene.export', {format:'stl',includeData:true});
// Actual Export failed for format: stl; scene contains no evaluated meshes.
```

The second case rewrites `part.hash` with two cubes, asserts a `linked` change event, runs `scene.file.sync({verify:true})`, and expects 24 STL triangles. Export still fails. In contrast, `scene.convert({id:instance.hash})` localizes the latest valid data, exports 12 triangles for one cube, and passes Undo/Redo. This demonstrates that the input files and geometry exporter are valid; lazy external loading is missing from this command path.

Reproduce both missing-geometry cases with `--filter=files/instances-`; the list/detection case under that filter passes. Positive control: `--filter=files/instance-localization`.

#### P15 — Missing authored camera capabilities

```js
const schema = b.listTools().find(s => s.name === 'camera.configure');
console.log(schema.params.map(p => p.name));
// entity, resX, resY, samples, fov, usePathTracer, realtime,
// realtimeDuringNav, environment, envImagePath
```

There is no near plane, far plane, or projection-mode field. The three tests assert capability presence and fail without inventing parameter keys. Supported FOV/configuration and authored camera-frame preservation tests pass. Reproduce: `node tests/pro-api-behavior-platform.mjs --filter=camera/required-`.

#### P16 — Missing stock creation

```js
assert.ok(b.listTools().some(s => s.name === 'stock.create')); // false
console.log((await call('scene.catalogue', {type:'stock'})).stock); // ['car','human']
await call('scene.create', {type:'car',name:'Car'}); // Unknown scene.create type: car
// Independent variant type:'human' also rejects.
```

The registry absence and two advertised creation paths are separate active failures. No stock geometry, preset-range, or Undo pass is claimed. Reproduce: `node tests/pro-api-behavior-platform.mjs --filter=stock/`.

#### P17 — Invalid plant catalogue and missing preset validation

```js
console.log((await call('scene.catalogue', {type:'plants'})).plants);
const plant = await call('plant.create', {preset:'bamboo',growth:70,density:20,seed:42});
console.log((await call('scene.inspect')).objects[0].name); // Oak
// Native HASH library.params.type is 'oak', not requested 'bamboo'.
// Independent 'cactus' and 'ivy' variants behave identically.
await assert.rejects(call('plant.create', {preset:'not-a-plant-preset'}));
// Also fails: another Oak is created.
```

Actual supported presets are `bush`, `spruce`, `oak`, `poplar`, `pine`, `birch`, `palm`, `willow`, `fern`, `shrub`, `grass`, `tall-grass`, `daisy`, `poppy`, `lavender`, and `iris`; all 16 pass geometry, persisted parameter, creation Undo, and Redo checks. The catalogue substitutes `bamboo`, `cactus`, and `ivy` for the supported `poplar`, `shrub`, and `tall-grass`. Reproduce the three catalogue cases with `--filter=plants/catalogue-`; unknown-input case with `--filter=plants/invalid-preset`.

## Legacy native-shared matrix

Command (the additional report argument only redirects the generated report outside the repository):

```sh
node tests/native-shared.mjs --binary=native/build/cpu/frame_core_bridge --legacy-only --report=/tmp/frame-platform-legacy-9lzxknq9/native-shared.json
```

The runner exited with status `1`. It executed the existing suite verbatim, without adapter normalization or skipped failures. The temporary JSON report was read and removed in a `TemporaryDirectory` finally block.

### Exact stdout

```text
[legacy/native] API contract
[legacy/native] Library primitives
[legacy/native] Transactions and hierarchy
[legacy/native] Parametric conversion
[legacy/native] Generators reuse spline cages
[legacy/native] Spline editing and connected selection
[legacy/native] Patch source aliases
[legacy/native] Authored cage replacement
[legacy/native] Mesh GPU auto
[legacy/native] Mesh GPU texture
[legacy/native] Lights, views and HASH round trip
[legacy/native] OBJ import
[legacy/native] Binary STL import and errors
[legacy/native] Unique spline patch load
[legacy/native] Polygon Boolean union
[legacy/native] Polygon Boolean subtract
[legacy/native] Polygon Boolean intersect
[legacy/native] Boolean material provenance
[legacy/native] GPU disjoint Boolean
[legacy/native] Spline Boolean union
[legacy/native] Spline Boolean subtract
[legacy/native] Spline Boolean intersect
[legacy/native] Nested empty Boolean
[legacy/native] Outline undo and downstream Extrude
[legacy/native] Spatial Outline
[legacy/native] Imported surface recognition with exact Undo
[legacy/native] Independent Solid and lines UI, views and HASH
[legacy/native] Solid modes retain native instances, picking and camera navigation
[legacy/native] Independent helper and light switches
[legacy/native] Shared-device Camera image and pixels
{
  "report": "../../../../tmp/frame-platform-legacy-9lzxknq9/native-shared.json",
  "status": "FAIL",
  "legacy": "FAIL"
}
```

### Exact stderr

```text
Frame native CPU bridge: real core; DX12, UI and hardware timing unavailable
```

### Result counts

| Result | Count |
|---|---:|
| Recorded rows | 66 |
| Passing rows | 23 |
| Failing rows | 43 |

A failed assertion is recorded once by `check` and again by its enclosing scenario catch. Both rows are included in these counts and in the complete classification table below. A thrown API/JavaScript error creates only the scenario failure row. Early failure prevents later checks in that scenario from running; those unexecuted checks are not passes.

### Classification method and totals

`Core/API Gap` includes portable geometry, scene-state, command wiring, and public response-schema discrepancies. It does not imply every row is a geometry-kernel bug. In particular, the first API failure is a transport metadata mismatch (`api.version` is absent on the thin Node adapter), although the native `app.describe` correctly returns `1.3.0`.

`Browser/DOM-Only` is reserved for assertions that specifically require DOM elements, WebGPU execution/readback identity, or a rendered image on the shared GPUDevice. A test name containing “GPU”, an absent response property, or the use of screen coordinates is insufficient by itself to classify a failure as browser-only. Missing metadata such as bounds, source lists, evaluation reports, and per-view authored state remains a portable API gap.

| Category | Failed rows | Distinct failed scenarios |
|---|---:|---:|
| Core/API Gap | 37 | 24 |
| Browser/DOM-Only | 6 | 4 |
| Total | 43 | 28 |

There are 15 failing assertion rows plus 28 enclosing scenario/error rows. The runner's `assertions:66` includes both these failure kinds and the 23 passing checks; it is not 66 independent behavioral tests. Three scenarios completed without a recorded failure: `Generators reuse spline cages`, `OBJ import`, and `Spatial Outline`. The startup default-shading and final wall-time-budget checks also passed.

### Complete classification table

Every failing JSON result row is represented, preserving the original order and exact test name. “Same recorded failure” in an enclosing scenario is deliberately still counted; the legacy suite itself emits both rows.

| Result row | Exact failed test name | Category | Observed reason | Exact editor file/symbol |
|---:|---|---|---|---|
| 2 | versioned discoverable API | Core/API Gap | `connectNativeBridge` exposes no `api.version`, although `app.describe.version` is `1.3.0`. This is a portable API/transport metadata mismatch, not a rendering requirement; the native list also exposes `params` rather than the browser schema wrapper. The version check fails before the separate schema assertion runs. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`app.describe`); `native/src/editor/frame_ai_bridge.cpp::executeFrameAiJson` (`listTools`). Adapter boundary: `tests/native-bridge.mjs::connectNativeBridge`. |
| 3 | API contract | Core/API Gap | `Error: versioned discoverable API`. `connectNativeBridge` exposes no `api.version`, although `app.describe.version` is `1.3.0`. This is a portable API/transport metadata mismatch, not a rendering requirement; the native list also exposes `params` rather than the browser schema wrapper. The version check fails before the separate schema assertion runs. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`app.describe`); `native/src/editor/frame_ai_bridge.cpp::executeFrameAiJson` (`listTools`). Adapter boundary: `tests/native-bridge.mjs::connectNativeBridge`. |
| 11 | cube builds without error | Core/API Gap | `scene.create({type:"cube"})` returns a valid generated mesh with 24 shading vertices / 12 triangles, but no `spline.segments` metadata, so the common primitive-response assertion fails. This does not demonstrate that cube geometry generation failed. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.create` result serializer). |
| 12 | Library primitives | Core/API Gap | `Error: cube builds without error`. `scene.create({type:"cube"})` returns a valid generated mesh with 24 shading vertices / 12 triangles, but no `spline.segments` metadata, so the common primitive-response assertion fails. This does not demonstrate that cube geometry generation failed. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.create` result serializer). |
| 16 | Transactions and hierarchy | Core/API Gap | `TypeError: Cannot read properties of undefined (reading 'size x')`. `scene.inspect.objects[].params` is absent, so reading `["size x"]` after `scene.update` throws. The parameter/name Undo checks are not reached. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.inspect` serializer; `scene.update` and local `applyCanonicalParamsJson`). |
| 18 | parametric owner selects as object | Core/API Gap | Selecting a parametric cube in vertex mode without explicit components produces `selection.scope:"components"`; the common contract requires object scope for the noneditable parametric owner. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.select` and `scene.inspect` selection serialization). |
| 19 | Parametric conversion | Core/API Gap | `Error: parametric owner selects as object`. Selecting a parametric cube in vertex mode without explicit components produces `selection.scope:"components"`; the common contract requires object scope for the noneditable parametric owner. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.select` and `scene.inspect` selection serialization). |
| 25 | spline Edge connected selects graph | Core/API Gap | `selection.pick` ignores coordinates and `connected`, returns an existing entity, and never selects the spline graph. Consequently the expected four selected edges are absent. Selection mutation and graph connectivity are portable behavior. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`selection.pick` placeholder handler). |
| 26 | Spline editing and connected selection | Core/API Gap | `Error: spline Edge connected selects graph`. `selection.pick` ignores coordinates and `connected`, returns an existing entity, and never selects the spline graph. Consequently the expected four selected edges are absent. Selection mutation and graph connectivity are portable behavior. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`selection.pick` placeholder handler). |
| 27 | Patch source aliases | Core/API Gap | `TypeError: Cannot read properties of undefined (reading 'length')`. The created multi-source patch response omits `sources`; `patch.sources.length` throws before combined-cage checks. Native `resolveEditableSpline` also selects only the first direct source instead of serializing an aggregate cage. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.create` serializer and local `resolveEditableSpline`). |
| 28 | cage replacement uses authored coordinates | Core/API Gap | `spline.replace` applies `parseFlatNumbers` to the complete structured cage JSON, including digits in IDs and handles, and rebuilds a polyline. Probe: four controls become 19; requested `v1:[57,0,0]` becomes `[1,57,0]`. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`spline.replace`; `parseFlatNumbers`). |
| 29 | Authored cage replacement | Core/API Gap | `Error: cage replacement uses authored coordinates`. `spline.replace` applies `parseFlatNumbers` to the complete structured cage JSON, including digits in IDs and handles, and rebuilds a polyline. Probe: four controls become 19; requested `v1:[57,0,0]` becomes `[1,57,0]`. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`spline.replace`; `parseFlatNumbers`). |
| 31 | auto GPU weld reduces logical vertex count | Core/API Gap | `transform.set` transforms selected object roots, ignoring the selected vertex/component mode. The six vertices remain six with an unchanged position digest; the entire object moves to X=0.05 m. The expected auto-weld never occurs. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`transform.set` handler; component state established by `scene.select`). |
| 32 | Mesh GPU auto | Core/API Gap | `Error: auto GPU weld reduces logical vertex count`. `transform.set` transforms selected object roots, ignoring the selected vertex/component mode. The six vertices remain six with an unchanged position digest; the entire object moves to X=0.05 m. The expected auto-weld never occurs. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`transform.set` handler; component state established by `scene.select`). |
| 34 | texture GPU weld reduces logical vertex count | Core/API Gap | Same component-transform/auto-weld failure as the auto-storage case: six vertices remain six. The failing assertion is a geometry/selection expectation, even though its title says GPU/texture; the preceding storage-label assertion passed. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`transform.set`, `scene.select`, and `mesh.create` storage-label response). |
| 35 | Mesh GPU texture | Core/API Gap | `Error: texture GPU weld reduces logical vertex count`. Same component-transform/auto-weld failure as the auto-storage case: six vertices remain six. The failing assertion is a geometry/selection expectation, even though its title says GPU/texture; the preceding storage-label assertion passed. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`transform.set`, `scene.select`, and `mesh.create` storage-label response). |
| 36 | 6500K infinite source is neutral | Core/API Gap | The default infinite light color is `[1,0.97,0.93]`, whereas the common 6500 K creation contract expects neutral `[1,1,1]`. Color parameters are CPU authoring data. | `native/src/editor/command_bus.cpp::registerCoreSceneCommands` (`scene.createLight` defaults); `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.create` light dispatch and `scene.inspect` lights). |
| 37 | Lights, views and HASH round trip | Core/API Gap | `Error: 6500K infinite source is neutral`. The default infinite light color is `[1,0.97,0.93]`, whereas the common 6500 K creation contract expects neutral `[1,1,1]`. Color parameters are CPU authoring data. | `native/src/editor/command_bus.cpp::registerCoreSceneCommands` (`scene.createLight` defaults); `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.create` light dispatch and `scene.inspect` lights). |
| 40 | Binary STL import and errors | Core/API Gap | `TypeError: Cannot read properties of undefined (reading 'max')`. Imported STL object summaries omit `bounds`; `n.bounds.max` throws. The importer ran, but this summary-shape failure prevents the later scale/error checks. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.open` and `scene.inspect` object serializer). |
| 41 | stress fixture resolves 2304 distinct cells | Core/API Gap | The fixture loads, but `scene.inspect` reports `spline.cells:0` rather than 2304. The serializer counts authored `cage.sourceCells`, omitting cells inferred by surface generation. A supplemental probe reports 411172 triangles; the legacy geometry and timing assertions are not reached. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.inspect` spline cell serializer; `scene.open` load/evaluation path). |
| 42 | Unique spline patch load | Core/API Gap | `Error: stress fixture resolves 2304 distinct cells`. The fixture loads, but `scene.inspect` reports `spline.cells:0` rather than 2304. The serializer counts authored `cage.sourceCells`, omitting cells inferred by surface generation. A supplemental probe reports 411172 triangles; the legacy geometry and timing assertions are not reached. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.inspect` spline cell serializer; `scene.open` load/evaluation path). |
| 43 | independent shading view 0 | Core/API Gap | After assigning four different view shades, switching to view 0 still reports the last global shade `isoparms`; `view.shadings[0]` remains `wireframe`. `view.set` changes index without restoring its per-view saved shading. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`view.set` index handling; `scene.inspect` uses `scene.savedShadingMode()`). |
| 44 | view regression suite | Core/API Gap | `Error: independent shading view 0`. After assigning four different view shades, switching to view 0 still reports the last global shade `isoparms`; `view.shadings[0]` remains `wireframe`. `view.set` changes index without restoring its per-view saved shading. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`view.set` index handling; `scene.inspect` uses `scene.savedShadingMode()`). |
| 45 | Polygon Boolean union | Core/API Gap | `TypeError: Cannot read properties of undefined (reading 'report')`. The Boolean creation response lacks `evaluation.report.trusted`, so the test throws while inspecting result metadata. Exact volumes and finite topology assertions in these scenarios are not reached. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.create` Boolean dispatch and result serializer); `native/src/editor/command_bus.cpp::registerCoreSceneCommands` (`cad.createBoolean`). |
| 46 | Polygon Boolean subtract | Core/API Gap | `TypeError: Cannot read properties of undefined (reading 'report')`. The Boolean creation response lacks `evaluation.report.trusted`, so the test throws while inspecting result metadata. Exact volumes and finite topology assertions in these scenarios are not reached. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.create` Boolean dispatch and result serializer); `native/src/editor/command_bus.cpp::registerCoreSceneCommands` (`cad.createBoolean`). |
| 47 | Polygon Boolean intersect | Core/API Gap | `TypeError: Cannot read properties of undefined (reading 'report')`. The Boolean creation response lacks `evaluation.report.trusted`, so the test throws while inspecting result metadata. Exact volumes and finite topology assertions in these scenarios are not reached. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.create` Boolean dispatch and result serializer); `native/src/editor/command_bus.cpp::registerCoreSceneCommands` (`cad.createBoolean`). |
| 48 | Boolean material provenance | Core/API Gap | `TypeError: Cannot read properties of undefined (reading 'report')`. `evaluation.report.materials` is absent from the Boolean creation response. The failure occurs before pixel sampling, so this is a portable provenance/API-report gap rather than a GPU-only test failure. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.create` result serializer; `scene.inspect` material/tag summaries). |
| 49 | disjoint union assembled entirely on GPU | Browser/DOM-Only | The assertion specifically requires `evaluation.report.backend === "webgpu-disjoint"` and zero GPU readback bytes. A CPU core cannot certify execution on that WebGPU backend. The observed response contains a 24-triangle union mesh; later geometry checks do not run. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.create` CPU Boolean path); `native/src/editor/command_bus.cpp::registerCoreSceneCommands` (`cad.createBoolean`). |
| 50 | GPU disjoint Boolean | Browser/DOM-Only | `Error: disjoint union assembled entirely on GPU`. The assertion specifically requires `evaluation.report.backend === "webgpu-disjoint"` and zero GPU readback bytes. A CPU core cannot certify execution on that WebGPU backend. The observed response contains a 24-triangle union mesh; later geometry checks do not run. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.create` CPU Boolean path); `native/src/editor/command_bus.cpp::registerCoreSceneCommands` (`cad.createBoolean`). |
| 51 | Spline Boolean union | Core/API Gap | `Error: Select 2 solid meshes for Boolean`. Curve Boolean creation rejects two circles with `Select 2 solid meshes for Boolean`; the registered handler filters to solid-capable owners and provides no cubic-curve Boolean dispatch. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.create` Boolean dispatch); `native/src/editor/command_bus.cpp::registerCoreSceneCommands` (`cad.createBoolean` solid filtering). |
| 52 | Spline Boolean subtract | Core/API Gap | `Error: Select 2 solid meshes for Boolean`. Curve Boolean creation rejects two circles with `Select 2 solid meshes for Boolean`; the registered handler filters to solid-capable owners and provides no cubic-curve Boolean dispatch. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.create` Boolean dispatch); `native/src/editor/command_bus.cpp::registerCoreSceneCommands` (`cad.createBoolean` solid filtering). |
| 53 | Spline Boolean intersect | Core/API Gap | `Error: Select 2 solid meshes for Boolean`. Curve Boolean creation rejects two circles with `Select 2 solid meshes for Boolean`; the registered handler filters to solid-capable owners and provides no cubic-curve Boolean dispatch. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.create` Boolean dispatch); `native/src/editor/command_bus.cpp::registerCoreSceneCommands` (`cad.createBoolean` solid filtering). |
| 54 | empty operand remains empty when nested | Core/API Gap | Union of an empty disjoint intersection with one cube yields 24 triangles instead of 12. Supplemental diagnostics confirm 2000000 mm³ and X bounds 0..300 mm instead of the single cube: the empty nested operand contributes its descendants. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.create` Boolean construction/evaluation); `native/src/editor/command_bus.cpp::registerCoreSceneCommands` (`cad.createBoolean`). |
| 55 | Nested empty Boolean | Core/API Gap | `Error: empty operand remains empty when nested`. Union of an empty disjoint intersection with one cube yields 24 triangles instead of 12. Supplemental diagnostics confirm 2000000 mm³ and X bounds 0..300 mm instead of the single cube: the empty nested operand contributes its descendants. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.create` Boolean construction/evaluation); `native/src/editor/command_bus.cpp::registerCoreSceneCommands` (`cad.createBoolean`). |
| 56 | Outline undo and downstream Extrude | Core/API Gap | `TypeError: Cannot read properties of undefined (reading 'backend')`. `spline.outline` returns only `addedSegments`, omitting the common `report.backend` and `generated.segments` fields. The error occurs at report inspection, before Undo/Redo and downstream Extrude checks. The cubic-offset algorithm identity is not inherently DOM/WebGPU-only. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`spline.outline` handler/result). |
| 58 | polygon cube becomes a patch with an editable source | Core/API Gap | `mesh.toSplinePatch` returns `{message,entity,guid}` rather than a patch summary with `type`, `sources`, and generated mesh data. Its implementation creates a separate patch owner without the web editable-source hierarchy/replacement contract. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`mesh.toSplinePatch` handler). |
| 59 | Imported surface recognition with exact Undo | Core/API Gap | `Error: polygon cube becomes a patch with an editable source`. `mesh.toSplinePatch` returns `{message,entity,guid}` rather than a patch summary with `type`, `sources`, and generated mesh data. Its implementation creates a separate patch owner without the web editable-source hierarchy/replacement contract. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`mesh.toSplinePatch` handler). |
| 60 | Independent Solid and lines UI, views and HASH | Browser/DOM-Only | `TypeError: Cannot read properties of null (reading 'getElementById')`. `sceneDocument` is null; the scenario calls `getElementById` for toolbar controls and checks element sibling/parent order and click behavior. Those DOM elements do not exist in the CPU bridge. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`view.set`, the corresponding CPU state API). No DOM-owning symbol exists in `native/src/editor`; failure originates in `tests/features-suite.js::runFeatureSuite`. |
| 61 | Native picking selects instance owner | Core/API Gap | After clearing selection, `selection.pick` returns the first existing object and never updates selected owners. Consequently the projected instance is not selected. This is a placeholder command/API gap, not evidence that rendered pixels were tested. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`selection.pick` placeholder; `scene.inspect` selection summary). |
| 62 | Solid modes retain native instances, picking and camera navigation | Core/API Gap | `Error: Native picking selects instance owner`. After clearing selection, `selection.pick` returns the first existing object and never updates selected owners. Consequently the projected instance is not selected. This is a placeholder command/API gap, not evidence that rendered pixels were tested. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`selection.pick` placeholder; `scene.inspect` selection summary). |
| 63 | Independent helper and light switches | Browser/DOM-Only | `TypeError: Cannot read properties of null (reading 'querySelectorAll')`. `sceneDocument.querySelectorAll` is called on null to inspect visible SVG light-helper paths. Authored light state alone cannot satisfy DOM helper visibility and path-layout assertions. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`scene.update` and `diagnostics.frame`, corresponding CPU command boundaries). No SVG/DOM helper owner exists in `native/src/editor`; DOM assertion is in `tests/features-suite.js::runFeatureSuite`. |
| 64 | Camera exports on the viewport GPUDevice | Browser/DOM-Only | The test requires a rendered image with dimensions/bytes and `sharedDevice:true` on the viewport GPUDevice. CPU `render.export` returns `{kind:"image",status:"queued"}` and `render.inspect` only running/sample/shading state; no image or pixels were produced. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`render.export`, `render.inspect`, and `render.pixels` CPU handlers). |
| 65 | Shared-device Camera image and pixels | Browser/DOM-Only | `Error: Camera exports on the viewport GPUDevice`. The test requires a rendered image with dimensions/bytes and `sharedDevice:true` on the viewport GPUDevice. CPU `render.export` returns `{kind:"image",status:"queued"}` and `render.inspect` only running/sample/shading state; no image or pixels were produced. | `native/src/editor/frame_ai_tools.cpp::registerCanonicalFrameAiCommands` (`render.export`, `render.inspect`, and `render.pixels` CPU handlers). |

### Focused portable reproducers used to verify classification

These probes use the same real bridge and a fresh `scene.new` before each sequence. They do not change production code or substitute browser-shaped observations. Here `call(name, args)` means `bridge.call(name, args)`.

**Structured spline replacement corrupts the intended cage.**

```js
await call('scene.new');
let n = await call('scene.create', {type: 'circle'});
n = await call('scene.convert', {id: n.hash});
const before = await call('spline.inspect', {id: n.hash});
const data = structuredClone(before.data);
const key = Object.keys(data.vertices)[0];
data.vertices[key][0] += 7;
await call('spline.replace', {id: n.hash, data});
const after = await call('spline.inspect', {id: n.hash});
// Requested v1 [57,0,0]; actual [1,57,0]. Controls: 4 -> 19.
```

**A selected mesh vertex is ignored by the numeric transform command.**

```js
await call('scene.new');
const n = await call('mesh.create', {
  storage: 'auto',
  vertices: [-50,-50,0, 0,-50,0, -50,0,0, 50,0,0, 100,0,0, 50,50,0],
  indices: [0,1,2, 3,4,5]
});
const before = await call('diagnostics.mesh', {id: n.hash, geometry: true});
await call('scene.select', {ids: [n.hash], mode: 'vertex', components: [2]});
await call('transform.set', {channel: 'position', axis: 0, value: 50, coordinates: 'world'});
const after = await call('diagnostics.mesh', {id: n.hash, geometry: true});
// Both have 6 vertices and identical positionsSHA256; object pos becomes [0.05,0,0] m.
```

**Active-view shading fails to restore its stored value.**

```js
await call('scene.new');
const modes = ['wireframe', 'solid', 'solid-wire', 'isoparms'];
for (let index = 0; index < 4; index++) await call('view.set', {index, shading: modes[index]});
await call('view.set', {index: 0});
const {view} = await call('scene.inspect');
// view.shadings[0] === 'wireframe', but view.shading === 'isoparms'.
```

**An empty nested Boolean contributes its hidden operands.**

```js
await call('scene.new');
const a = await call('scene.create', {type: 'cube'});
const b = await call('scene.create', {type: 'cube'});
await call('transform.set', {ids: [b.hash], channel: 'position', axis: 0, value: 200, coordinates: 'world'});
const empty = await call('scene.create', {type: 'boolean', inputs: [a.hash, b.hash], params: {op: 'intersect'}});
const cube = await call('scene.create', {type: 'cube'});
const union = await call('scene.create', {type: 'boolean', inputs: [empty.hash, cube.hash], params: {op: 'union'}});
const mesh = await call('diagnostics.mesh', {id: union.hash, geometry: true});
// Observed triangles=24, signedVolume=2000000 mm^3, bounds X=0..300 mm.
// Expected the one remaining cube: 12 triangles, 1000000 mm^3, bounds X=0..100 mm.
```

### Interpretation limits

The classifications identify the **first observed failure** in each executed scenario. For example, Boolean material provenance stops at missing evaluation metadata before its rendered-pixel check, and the view suite stops at independent shading before near-plane rasterization checks. Those later browser-dependent checks neither passed nor produced separate failures. Successful geometry metadata checks and storage string echoes do not certify GPU allocation or rendering. No Windows, DOM, DX12, WebGPU, pixel, or GPU timing acceptance is claimed by this CPU run.
