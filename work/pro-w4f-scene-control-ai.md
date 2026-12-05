# W4F — Scene Control, authoring data and frameAI application E2E

## Result

**The suite is implemented and was run against a freshly built Linux CPU bridge. Requested acceptance is not met: 56 PASS, 43 FAIL, 0 SKIP, 99 cases.** The 43 failing cases identify **14 issue groups: nine P1 and five P2**. No P0 failure was observed in this scope. Failed requirements remain ordinary test failures; there are no expected-failure allowances.

Only these two repository files belong to this change:

- `tests/pro-w4f-scene-control-ai-e2e.mjs`
- `work/pro-w4f-scene-control-ai.md`

No production code, existing tests, CMake files, `native/src/`, or `index.html` were modified. Dependencies, build outputs, and optional run logs/JSON were kept outside the repository. The requested branch is `pro/w4f`, based on `origin/main` at `ed03e2d2db7b74a536278f225ab3791ff839c13f`; the publication target is `origin/pro/w4f`.

### Important contract distinction

Root `AGENTS.md`, section **AI, author data and programs**, explicitly documents `api.batch` as **non-atomic**, reporting partial completion and preserving per-command Undo. The task requests the stronger guarantee that a rejected batch has zero effects, including an unchanged Undo depth.

The suite deliberately tests that requested guarantee. W4F-01 is therefore a **P1 acceptance gap against this task**, not a claim that the current documented non-atomic behavior unexpectedly regressed. Direct schema rejection already has successful preflight; semantic and result-dependent rejection does not roll back. Positive batch controls continue to verify the existing per-command history behavior.

Doc's independent local Undo is also an explicit contract. The suite uses `doc.undo` / `doc.redo` for Doc text and does not misclassify that separation as a broken scene-history transaction.

## Reproduction

From the repository root:

```bash
node tests/pro-w4f-scene-control-ai-e2e.mjs
```

Binary selection, in order:

1. `--binary=/absolute/path/frame_core_bridge`.
2. `FRAME_NATIVE_CORE_BRIDGE`.
3. Common `native/build`, `native/out/build`, and `build` configurations, with bounded recursive discovery.
4. `PATH`.

Both `frame_core_bridge` and `frame_core_bridge.exe` are recognized. An explicit missing/unlaunchable binary is a setup error, not a skipped/passing test.

```bash
# Exact bridge used for the recorded Linux run:
node tests/pro-w4f-scene-control-ai-e2e.mjs \
  --binary=/workspace/scratch/fa40b514754f/build-w4f/frame_core_bridge \
  --json=/workspace/scratch/fa40b514754f/w4f-results.json

# Focused reproductions:
node tests/pro-w4f-scene-control-ai-e2e.mjs \
  --binary=/absolute/path/frame_core_bridge \
  --case=batch.rollback.25.last.handler-range

node tests/pro-w4f-scene-control-ai-e2e.mjs \
  --binary=/absolute/path/frame_core_bridge \
  --case=fields.canonical-three-dimensions-same-owner

node tests/pro-w4f-scene-control-ai-e2e.mjs --list
node tests/pro-w4f-scene-control-ai-e2e.mjs --help
```

`--case` is a literal substring filter; repeated filters are ORed. `--timeout-ms` bounds each request, default 65,000 ms. `--json` is optional and must point outside this repository so the runner cannot add an unauthorized third deliverable here. Each case prints its result and compact failure evidence as it completes.

Exit codes:

- `0`: every selected contract passes.
- `1`: one or more contract failures; the recorded full run intentionally exits `1`.
- `2`: invalid invocation, missing/unlaunchable bridge, no matching cases, or unstable input provenance.

### Linux build

The real CPU target was built from the task checkout, without modifying its source:

```bash
cmake \
  -S /workspace/scratch/fa40b514754f/frame/native \
  -B /workspace/scratch/fa40b514754f/build-w4f \
  -DFRAME_CPU_TESTS_ONLY=ON \
  -DFRAME_MESHOPT_DIR=/workspace/scratch/8514699dc0b8/meshoptimizer-v1.3 \
  -DCMAKE_CXX_COMPILER=/usr/bin/g++-14 \
  -DCMAKE_BUILD_TYPE=Debug

cmake --build /workspace/scratch/fa40b514754f/build-w4f \
  --target frame_core_bridge -j2
```

The existing meshoptimizer checkout was used read-only. Its v1.3 commit was `9e1f07b159d3cb777f1c67ed31fc11fd117986f4`. For another machine, replace that absolute dependency path with its local checkout and follow `tests/NATIVE_TESTING.md`.

## Recorded environment and evidence

| Item | Observed value |
| --- | --- |
| Production source commit | `ed03e2d2db7b74a536278f225ab3791ff839c13f` |
| Platform | Linux x64 |
| Node | `v24.22.3` |
| C++ compiler | GCC 14.2.0, Debian 14.2.0-19 |
| CMake | 4.5.1 |
| Configuration | Debug, C++23, `-ffp-contract=off` |
| Native schemas discovered | 218 |
| Recorded run start | 2026-12-05 20:14:05 Moscow time / 17:14:05 UTC |
| Case execution time | 2,137 ms; not a performance qualification |
| Source/test/binary integrity | Identical hashes before and after the run |
| Exit status | 1, for the contract failures listed below |

SHA-256 provenance:

| Input | SHA-256 |
| --- | --- |
| Built `frame_core_bridge` | `6cfc6580fc836913fdd845e9495131bc37fe08917dbe2d49329ea520a3e6a19e` |
| This test suite | `801c8cb478bd56ffdbba681a9e285c5cb7c35352f103609c7da4a377c7409987` |
| `native/src/editor/frame_ai_bridge.cpp` | `c75b8179f9cc30091011259169913f0b9308bfd53b984ce65ec15d9a75578723` |
| `native/src/editor/frame_ai_tools.cpp` | `7fa6c1cb5fad580f15d03b48d9c4c111aae8c8614ce8802cfca142a70538f583` |
| `native/src/editor/command_bus.cpp` | `f3a2dfe33320bf6b0460e28ca4edb1441becdb2ee88927c49f75c68a3ef64792` |
| `native/src/scene/scene_store.cpp` | `12f1ef196a5f50192a9b3d1c837e95ec8e9c005ff7f95ab4affdf11b79857c27` |
| `native/src/scene/scene_data.hpp` | `ac2fc3d57f6da8c99c75eef65188f73a43c52a2f1ad3fc7bbc861a93b5c38108` |
| `native/src/io/hash_codec.cpp` | `a6955e99b3c80d846ad4a67a89ebc13e059735efda4f72da8160bf16d40ec1d3` |
| `native/tests/frame_core_bridge.cpp` | `3a250d2b63e8aee609226741df3bd0dea4fef25ca5e19a558944fdb106a35fe2` |
| `index.html` | `89bb427ac60c6bcddede1a1cc746bbba79f1372232609ffc7af262c8fa5acdfa` |

The optional machine-readable result also records the existing wire decoder and HASH-fixture source identities, all case IDs, durations, expected/actual observations, binary path, and the final integrity check. GUIDs are allocated by the native core, so HASH digests containing those GUIDs vary between independent processes. All exact-state and replay comparisons use the same document identities within each case; the operation sequences and numeric/text fixtures are fixed.

### Coverage totals

| Area | Cases | PASS | FAIL |
| --- | ---: | ---: | ---: |
| Transport/discovery/exact observation | 1 | 1 | 0 |
| Batches | 39 | 21 | 18 |
| SceneControl programs/widgets | 16 | 5 | 11 |
| FrameFields | 18 | 12 | 6 |
| SceneDoc | 4 | 4 | 0 |
| AuthorData | 13 | 7 | 6 |
| Complete CAD workflow/export/history | 8 | 6 | 2 |
| **Total** | **99** | **56** | **43** |

Failing-case severity counts are P0: **0**, P1: **37**, P2: **6**. These are case counts; the issue register below groups related failures by cause.

## Test design and successful coverage

### State and transport

Every case gets a fresh native process. The transport uses the production `executeFrameAiJson`, `CommandBus`, `SceneStore`, history, CPU generators, importers, and exporters through `native/tests/frame_core_bridge.cpp`. There is no substitute scene, simulated command result, or mocked rendering host.

Rollback fingerprints combine:

- Actual decoded HASH bytes, with independently checked export byte count and SHA-256.
- `sceneSnapshot`, including entity identities, selection/flags, Doc text/revision, and data/program/animation counts.
- `scene.inspect`, including hierarchy, materials, tags, geometry statistics, and selection.
- Complete `edit.history` status: Undo/Redo depths, memory count, and last labels.

Fixtures are explicitly checked to fit the 512/1024 observation limits. A low-precision inspector alone is never the exact-authoring oracle. Export transfers are released in `finally`.

The local NDJSON transport splits only LF, handles UTF-8 across chunks, rejects malformed envelopes, and waits for process `close` to drain stdout. This matters because the existing Node `readline` adapter split literal U+2028/U+2029 inside otherwise valid JSON in this environment. A direct raw-byte probe verified that the native response was valid; those initial adapter failures were not counted as production defects. The suite contains its own narrowly scoped framing implementation and reuses the existing strict envelope decoder.

### Batch matrix

Positive controls execute the first 10, 17, and 25 steps of the same product-building chain, including material creation/assignment, a profile/Extrude, an Instance binding, and animation. They complete with exactly 10, 17, and 25 scene-history entries.

For each length, the suite injects failures at the middle and final step:

- Undeclared schema parameter.
- Wrong direct scalar type.
- Missing required parameter.
- Handler-level material range validation (`rough: 101`).
- Earlier-result reference resolving to the wrong type.
- Earlier-result reference with a missing result field.

The original alias is preserved when a step is replaced. Otherwise, a later reference could fail preflight for an unrelated reason and falsely suggest that runtime rollback works.

Each rejection fixture starts with an existing two-entity assembly, material, Doc, custom field, AuthorData, program, **six Undo entries and one Redo entry**. This detects damage to both the existing scene and its future history. All 18 direct-schema rejection cases leave that state exact.

### Programs and data

The positive SceneControl program updates two solids, a camera, a material, and a root field in one pass. It exercises `sqrt`, exponentiation, trigonometry, `pi`, `abs`, `clamp`, `lerp`, `min`, `max`, `floor`, and `ceil`. Camera FOV is read from the actual exported parameter record, not inferred from a success receipt. Slider and toggle changes, their dependent effects, source update/deletion, disabled execution, and unified Undo/Redo are verified. HASH and ShareURL preserve the source and changed widget values; after reload the tests reset controlled properties and run the program again without resupplying widget values.

Custom FrameFields test number/bool/string CRUD at root and entity scope, stale CAS rejection, special names, and HASH/ShareURL. Canonical field tests cover simultaneous updates across owners, same-owner dimensions, whole-plan rejection, and no-op history. Canonical AuthorData tests cover root/entity envelopes, independent owner-scoped identities, create/update/delete with Undo/Redo, stale/invalid writes, identity retirement, typed references, and opaque/source payloads.

The long-text fixture contains **41,682 UTF-8 bytes and 32,450 UTF-16 code units**: Cyrillic, Japanese, Arabic, astral emoji, combining marks, full-width digits, Markdown, code fences, quotes, backslashes, tabs, CR/LF, literal `</script>`, `&`, and U+2028/U+2029. Doc CRUD/local history, exact UTF-16 range replacement, surrogate-split rejection, search offsets, stale-version rejection, HASH and ShareURL all pass. Opaque JSON AuthorData and custom field text also survive both transports.

### Complete product

The 25-command product contains twelve authored entities: assembly, plate, square profile, Extrude rib, bound Instance, editable cage, SplinePatch, cutter, Boolean subtraction, camera, DIN bolt, and camera Target. The final assembly name includes Cyrillic.

The suite checks actual results:

- Input hierarchy and stable Instance/Target source GUIDs.
- Shared material assignments.
- A closed, manifold Boolean with 72 triangles and approximately 36,000 mm3 volume, matching the analytic plate-minus-cutter calculation.
- The editable four-corner SplinePatch cage and its nonempty tessellation.
- Finite authored UVs on all 72 Boolean triangles.
- Camera resolution 640 x 480, eight samples, FOV 50 degrees, and default environment.
- Animated Instance X positions 0, 17.5, and 35 mm at 0, 0.5, and 1 second; sampling restores authoring and history.

All requested exports succeed and reopen through native importers:

| Format | Export bytes | Additional checks |
| --- | ---: | --- |
| HASH | 3,934 | All twelve authored entities, hierarchy, bindings, material/UV/cage/camera/animation semantics survive reload |
| OBJ | 54,052 | 714 vertices, 498 faces, 714 UVs/normals; finite coordinates and valid face indices |
| GLB | 32,592 | Five meshes/primitives, 498 triangles; chunk/buffer/accessor/index bounds, finite positions/normals/UVs, material bindings |
| STEP | 471,396 | 10,831 unique entities; complete Part 21 envelope, surface/solid content, all references resolve |

The full workflow then performs **25 Undo operations to byte-exact empty HASH**, verifies the empty Undo boundary, and performs **25 Redo operations**. HASH, OBJ, GLB and STEP are each **byte-identical to their respective pre-Undo export**; complete history metadata is also restored. Selection is checked independently and fails as W4F-13. HASH reload precision is checked separately from both semantic reload and history replay, exposing W4F-14 without masking the successful workflows.

## Issue register

### P0

None observed. This is a statement about these CPU application fixtures, not a claim that the whole application has no P0 issues.

### P1

#### W4F-01 — Semantic/result-dependent batch errors retain partial mutations

**Cases:** `batch.rollback.*.handler-range`, `*.resolved-ref-type`, `*.missing-result-field` — 18 failures.

The first successful commands remain committed after a later validation failure, and the existing Redo branch is cleared. Representative range-error observations:

| Length | Failure index, zero based | Successful commands retained | Entities before -> after | Undo before -> after | Redo before -> after |
| --- | ---: | ---: | --- | --- | --- |
| 10 | 5 | 5 | 2 -> 5 | 6 -> 11 | 1 -> 0 |
| 10 | 9 | 9 | 2 -> 7 | 6 -> 15 | 1 -> 0 |
| 17 | 8 | 8 | 2 -> 7 | 6 -> 14 | 1 -> 0 |
| 17 | 16 | 16 | 2 -> 10 | 6 -> 22 | 1 -> 0 |
| 25 | 12 | 12 | 2 -> 8 | 6 -> 18 | 1 -> 0 |
| 25 | 24 | 24 | 2 -> 14 | 6 -> 30 | 1 -> 0 |

All four fingerprint components change. Ownership: `native/src/editor/frame_ai_bridge.cpp`, `preflightBatchCall`, `invokeToolFromJson`, and `executeValidatedBatch`. Preflight checks direct structure but defers result values; execution dispatches sequentially without rollback. Meeting the requested guarantee requires a complete transaction/prevalidation design that includes history and dependent state. It cannot be fixed by calling Undo after failure while ignoring the pre-existing Redo branch.

#### W4F-02 — Bad expressions succeed and apply other program effects

**Cases:** `programs.invalid-expression.*` — eight failures.

The source contains a slider mutation, an invalid formula, and another valid formula. `programs.run` returns success and commits the valid effects instead of rejecting the whole pass. Tested failures include syntax, unknown variable, division by zero, negative square root, overflow, and trailing garbage.

Two malformed numeric tokens, `1..2` and `1e+`, are additionally accepted as a numeric prefix. Ownership: `FormulaParser::parsePrimary`, `evalSceneControlFormula`, and `evaluateSceneControlProgramImpl` in `native/src/scene/scene_store.cpp`. Numeric token parsing does not require full `strtod` consumption, and failed formulas are skipped after prior effects have already applied. Validate the entire program/effect plan before mutation, including complete numeric tokens and finite results.

#### W4F-03 — An unavailable named binding edits the selected object

**Case:** `programs.missing-binding-must-not-retarget-selection`.

With one selected cube, `formula DOES_NOT_EXIST pos.z = 9` succeeds, moves that cube, and adds history. It should reject an unresolved explicit target and preserve the scene.

Ownership: `applySceneControlPropertyImpl` in `native/src/scene/scene_store.cpp`. The target begins as `selectedEntity`; a failed explicit name search leaves that fallback in place. Explicit binding resolution must distinguish missing names from the intentional `*` selection target.

#### W4F-06 — Typed custom FrameField CRUD is absent from unified history

**Cases:** `fields.typed-history.create`, `.update`, `.delete`.

Each operation changes persisted field data but leaves `undoDepth` at zero in the isolated history fixture. The field value cannot be restored through scene Undo.

Ownership: the typed `fields.write` fallback in `native/src/editor/frame_ai_tools.cpp` and `fields.delete` in `native/src/editor/command_bus.cpp`. These directly mutate `FrameFieldsStore`; the canonical owner/field writes have a separate transactional implementation. Add history for typed creation/update/deletion without losing prior type/value/owner identity.

#### W4F-07 — One same-owner write loses earlier dimensions

**Case:** `fields.canonical-three-dimensions-same-owner`.

```text
Before:    [100, 100, 100]
Requested: [200, 300, 400] in one writes array
Actual:    [100, 100, 400]
Undo:      [100, 100, 100]
Redo:      [100, 100, 400]
```

History advances by exactly one, but the result is wrong. Ownership: canonical `fields.write` planning and `applyPlan` in `native/src/editor/frame_ai_tools.cpp`. Each parameter plan starts from the original full descriptor; applying later full descriptors overwrites earlier dimensions. Accumulate changes per owner/descriptor during preflight, then publish the merged state once.

#### W4F-09 — Canonical deletion does not retire AuthorData identity

**Case:** `authorData.deleted-id-cannot-be-reused`.

Create a record, replace the envelope with `records: []`, then attempt to create an unrelated record with the same ID. The last write succeeds and changes the envelope/history. The documented retirement contract requires rejection until explicit document replacement resets the reservation ledger.

Ownership: canonical `authorData.replace` in `native/src/editor/frame_ai_tools.cpp`. Its envelope replacement path bypasses the store's retirement/reservation enforcement.

#### W4F-10 — `authorData.remove` bypasses chronological Undo

**Case:** `authorData.remove-uses-unified-history`.

After canonical creation, the advertised removal command deletes/tombstones the record but does not add a scene-history entry. This differs from canonical `authorData.replace` deletion, whose Undo/Redo tests pass.

Ownership: `authorData.remove` in `native/src/editor/command_bus.cpp`. Removal should have an explicit reversible record/envelope history operation while preserving reservation semantics.

#### W4F-11 — Typed AuthorData references disappear through HASH and ShareURL

**Cases:** `authorData.hash-typed-reference-preservation`, `authorData.share-typed-reference-preservation`.

The record successfully contains object, field and record references before export. After reopening either transport, its `refs` array is empty. The referenced owner and dependency record still exist.

Ownership: canonical `authorData.replace` in `native/src/editor/frame_ai_tools.cpp`, and `exportAuthorDataEnvelope` / `importAuthorDataEnvelope` in `native/src/io/hash_codec.cpp`. The canonical writer fills `refsJson`, while the binary export path consumes `rawRefsValue`. Persist one coherent typed-reference representation rather than dropping the canonical API's references.

#### W4F-12 — Source payload changes from a typed object into a JSON string

**Cases:** `authorData.hash-source-payload-remains-typed`, `authorData.share-source-payload-remains-typed`.

Before export, a source record has:

```js
payload: {language: 'javascript', text: 'export function activate(ctx) { ... }'}
```

After reload it has:

```js
payload: '{"language":"javascript","text":"export function activate(ctx) { ... }"}'
```

The type change breaks consumers expecting source metadata and executable text fields. Opaque JSON payloads pass the same transports. Ownership: source handling in `exportAuthorDataEnvelope` / `importAuthorDataEnvelope`, together with the canonical writer's format tagging. Preserve the structured source payload, rather than wrapping its encoded JSON as a string.

### P2

#### W4F-04 — Program/field discovery returns malformed embedded JSON

**Cases:** `programs.discovery-escapes-unicode-and-special-characters`, `fields.discovery-escapes-special-names`.

Names/titles containing quotes, backslashes and line breaks are accepted, but `programs.list` / `fields.list` interpolate them directly into JSON text. The outer bridge envelope is valid; its embedded result is invalid JSON. CRUD readback itself is exact.

Ownership: the two list serializers in `native/src/editor/command_bus.cpp`. Use the same JSON escaping policy as the canonical read tools.

#### W4F-05 — Native selector/managed SceneControl lifecycle is unavailable

**Case:** `programs.selector-managed-runtime`.

The test installs valid canonical source/descriptor records for a selector. Its `activate(ctx)` registers a DOM select when a host is available and exports a choice operation that performs a CAS field write. `programs.start` returns `Unknown tool: programs.start`.

Discovery advertises only `programs.delete/get/list/run/set`; the native declarative store supports sliders, toggles, and buttons. This is a **missing capability**, not a fabricated failing selector DSL. The executable test uses the actual web lifecycle/descriptor contract from `tests/scene-program-browser.mjs`. It will not claim selector input/rendering coverage merely because a future exported choice operation passes.

#### W4F-08 — Canonical no-op field writes add history

**Case:** `fields.canonical-noop-has-no-history`.

Writing the currently observed name and visible values leaves HASH/scene state identical but increments Undo depth and history memory. Ownership: canonical `fields.write` in `native/src/editor/frame_ai_tools.cpp`, which applies/commits the plan without eliminating unchanged entries. Detect effective changes before committing history.

#### W4F-13 — Complete Redo selects every restored creation

**Case:** `workflow.full-redo-restores-exact-selection`.

Before Undo only `Camera aim` is selected. After all 25 Undo and all 25 Redo, all twelve authored entities are selected. Persisted authoring and all four exports still match exactly.

A smaller reproduction is two `scene.create` calls, two Undo, then two Redo: the final selected object changes from only B to A+B.

Ownership to inspect: creation snapshot capture/restoration, `scene.create`, and `SceneStore::refreshLastCreateUndoSnapshot`. Restoring each creation's selected flag does not restore the mutually consistent selection state. Compare GUID selections, not generational raw entity handles.

#### W4F-14 — Parametric spline Float64 bits drift on HASH reload

**Case:** `workflow.hash-preserves-parametric-float64-bits`.

The profile's `side 2` parameter changes:

```text
Before reload: 18.000000000000004   little-endian Float64: 0100000000003240
After reload:  18.000000000000007   little-endian Float64: 0200000000003240
```

The suite decodes the exported SLP1 parameter payload; this is not a record-order or compression difference. The tiny drift did not change the Float32 geometry in this fixture. Semantic HASH reload and exact Undo/Redo remain separate passing tests.

Ownership: `paramSplineFromSplineBlob` and `paramSplineToSplineBlob` in `native/src/geometry/frame_parametric.cpp`. Repeated mm-to-m and m-to-mm conversion changes the authored value by one ULP on this reload. Preserve authored numeric values across repeated serialization, or explicitly define an accepted precision contract.

## Qualification limits

This run qualifies the real **CPU application command, history, data, geometry and I/O paths** above. It does not qualify Windows DX12/DXR, GPU publication, native UI input, rendered material appearance, popup placement, DOM interaction, or hardware timing. The selector lifecycle is explicitly failing as unavailable.

OBJ/GLB/STEP checks validate structural content and native reopening. They are not external CAD-kernel certification, a full glTF conformance validator, or visual equivalence tests. A structurally valid STEP representation is not by itself proof of arbitrary downstream CAD editing behavior.

The exact rollback/replay oracles apply to the stated fixtures and observed persisted/runtime state. They do not prove allocator identity, unobservable internal caches, every operation combination, or all possible scenes. All missing capabilities and observed failures remain visible in the exit status and issue register.
