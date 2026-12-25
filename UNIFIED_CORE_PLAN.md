# Frame unified core plan

**U3 in progress. Hold broad manual acceptance.** Both editors now ship [U3k Plant Paste Undo, deep-hierarchy stack safety, HASH cycle/chunk/tag/ref parity, history-leased COW, material palette Undo/Redo, and Linux GCC CI hardening](native/WEB_SYNC.md#u3k-plant-paste-undo-deep-hierarchy-hash-interop-cow-and-linux-ci-hardening) on top of `U3j` (`d44a252`), `U3i` (`4a8107b`), and Float64 mm point projection (`U3h`). Next continue migrating U3 editing/input and U4 evaluation paths in [U3](#u3-document-editing-and-input) and [U4](#u4-modeling-evaluation-and-geometry). The first release candidate for user review must pass [the acceptance checklist](#manual-acceptance). Keep completed evidence in the sync log. This file is the single active migration backlog for both editors.

**Goal.** A user can validate a project in the PWA and trust the same modeling operations in the Windows editor. An edit from the Browser, a viewport, a numeric field, a script, a plugin or AI must reach the same operation. Working PWA behavior is the starting reference. Preserve the UI. When either implementation violates an invariant, write the intended behavior and a failing test before porting it. Protect existing documents and precision.

[Baseline](#baseline) · [Architecture](#architecture) · [Execution order](#execution-order) · [Command coverage](#command-coverage) · [Exceptions](#exceptions) · [Speed and size](#speed-and-size) · [Verification](#verification) · [Manual acceptance](#manual-acceptance)

| Milestone | Demonstration required |
| --- | --- |
| [U0](#u0-protect-data-before-widening-the-migration) | Reproduce and fix lost rollback and split Undo under history pressure. |
| [U1](#u1-establish-proof-and-a-shared-entry-point) and [U2](#u2-prove-the-entire-route-on-a-small-document) | Both shipped hosts reach the same C++ handler for a complete edit, including input, persistence and replay. |
| [U3](#u3-document-editing-and-input) through [U9](#u9-data-extensions-and-atomic) | Transfer ownership across the editor and remove old writers by subsystem. |
| [U10](#u10-public-api-collaboration-and-hub) and [U11](#u11-remove-the-last-duplicate-paths) | Close all entry points, qualify the actual Hub and account for every remaining host-specific path. |

## Baseline

Snapshot [f0c7990](https://github.com/mozg4D/frame/tree/f0c7990e0524c66ee19a23dc4753531830f1f9f4), 2026-12-22. Re-measure the current pair when starting work. These are observations on that revision only.

- [Native](native/CMakeLists.txt) links `frame_editor`. [WASM](native/wasm/CMakeLists.txt) uses the core, geometry, scene and I/O static libraries through selected exports. It omits `frame_editor`. [CoreId](native/cmake/CoreId.cmake) includes editor files in both hashes. Identical IDs demonstrate source identity. Link maps and actual execution must establish which code ran.
- Useful shared code already exists. Examples include `generateSplineCage`, `ClonerPlacements`, `computeSweptClearance`, `solveBeltRoute`, Morph math and animation sampling. A common calculation can still have two different operand selectors, invalidation rules, commits or serializers. Verify the entire path. Twelve generated WGSL blocks matched a local `slangc` rebuild.
- Running `Frame.exe --ai-pipe` and the isolated hardware WebGPU editor at DPR 1 exposed the same 153 tool names. Comparing `inputSchema` after normalizing object keys and required-field order found 125 structural differences, five different top-level field sets and four different required sets. Twelve `readOnlyHint` values differed. These counts overlap. Descriptors alone cannot establish behavior.
- Positive controls on this pair included a parent and child translated 42.25 mm, Undo and Redo, both HASH transfer directions preserving hierarchy and X, and one Undo for two group creations at short history depth. This sample cannot certify the rest of the editor.

| Reproduction | Observed split | Regression to require |
| --- | --- | --- |
| 100 transforms, then failed or successful atomic batch | Native reports a false rollback or undoes only the second transform. See U0. | Failure restores all prior state. Success has exactly one Undo. |
| Create group then use an undeclared `{$ref:"missing.hash"}` as parent in an ordinary batch | Web creates the first group. Native rejects the entire request. | Reject statically invalid references before the first mutation. Preserve documented partial completion for run-time errors in ordinary batches. |
| `scene.ungroup({ids})` on an explicit parent | Web honors explicit IDs. Native rejects the field. | Same explicit target, child order, world frame, selection and inverse operation. |
| `edit.history` status and empty batch | Only native accepts these requests. | Resolve and document one action set and one validation rule. Audit actual callers before retiring any behavior. |
| Hub batch with `{tool,args}` | Web requires `name`. Native accepts `tool`. With `name`, success receipts still differ. | One canonical item shape, typed results and errors, identical options and preflight. Test a real Hub with both targets. |

The Hub observation used an isolated WebSocket peer against the real browser handler and the same payload via the native pipe. Live routing, application input and pixel parity remain separate checks.

## Architecture

```text
                  One C++23 source of editor behavior
          document · operations · history · evaluation · codecs
                Frame API registry and typed dispatch
                      /                        \
           Native executable                 PWA / WASM
           Win32 · DirectX 12                DOM · WebGPU
                      \                        /
                  Same public Frame API per session
                                |
                             MCP Hub
                                |
                           AI clients
```

Compile the registry and the operations into both targets. The lower API in the diagram is the public view of the same implementation. Each running document has its own state. Detached views, workers and the Hub must never become additional document owners.

| Owner | Responsibility |
| --- | --- |
| Portable C++ in [native/src](native/src/core_sources.cmake) | Stable GUIDs, hierarchy, local frames, pivots, selection, authoring, schema and unit rules, commands, validation, evaluation, transaction boundaries, revisions, serialization and result semantics. Extract reusable parts of `SceneStore`, `CommandBus` and the editor handlers. |
| Shared GPU source | Use [Slang](native/shaders/shared) for equivalent shader kernels and common math. Generate DXIL and WGSL. Keep tolerances, packing, classifications and reference inputs common. Use C++ for decisions about what to compute and publish. |
| Host adapters | Translate events and present view data. Execute device commands and platform I/O. Supply handles, capabilities, native errors and completion signals. Keep scene decisions and default parameters in the core. |
| Hub | Discover and route sessions, transport payloads and expose generated shortcuts. Preserve target, request ID and structured results. No scene mutation or independently maintained command semantics. |

### Data and call boundaries

1. Give each operation a stable identifier, typed inputs and outputs, mutability, validation, history policy, capability requirements, failure codes and effect list. Derive public schemas, bindings, annotations and help from this definition. A pointer sample or internal edit uses a typed call. Parse JSON once at the external boundary.
2. Use a small versioned C ABI for the browser. Use opaque generation-checked document, resource and job handles, caller-owned spans, compact changed ranges and explicit release. Bound allocations and validate lengths, alignment and overflow. Refresh views after WASM memory growth. Keep Float64 authoring and binary HASH precision. Avoid per-vertex calls, full-scene snapshots and repeated string conversion.
3. Keep the single-device GPU ownership contract. In the PWA retain canonical polygon data in GPUBuffer or PagedTexture storage. Use resource IDs, topology revisions, bounds and leases in the document. Preserve native canonical mesh and meshlet consumers until replaced by tested resource access. Never add a second persistent polygon copy to bridge the hosts. Stream bounded input or temporary readback only where needed.
4. Split asynchronous operations into prepare, execute and publish. Capture document, owner, geometry, device and operation revisions. Publish a validated result and its inverse together. On cancel, stale work or allocation failure, preserve the last valid state and retire temporary resources. Background workers own scratch only. Schedule expensive work away from input.
5. Move one operation and all its callers together. During migration keep one writer for each piece of state. Old readers can consume a revisioned projection. Use isolated fixtures for comparison. Remove the previous live writer, bypasses, fallback logic and unused exports as part of the change. Keep independent test oracles outside shipping code.

## Execution order

Check an item off only with the corresponding code, removed paths and recorded evidence. Keep this list current when starting or finishing a step. The tests named below are existing starting points. Missing cases are deliverables.

### U0. Protect data before widening the migration

- [x] **U0.1** Add the following two cases to [runtime-pair](tests/runtime-pair.mjs) and a focused native history test. Run them on the baseline first. Use a fresh scene for each case. Create one group and issue 100 distinct, non-atomic `transform.set` operations on its world position X with values 1 through 100. Read `worldMatrix[12]` from `scene.inspect`. Include a control with short history.
  - Call `api.batch` with `atomic:true`, set X to 123 and create an unsupported object type. Both report `rolledBack:true`, `completed:0`. Native leaves X at 123. Require X = 100 as in the PWA. Keep the failure inside execution when stricter preflight is introduced, using deterministic test fault injection if necessary.
  - Call a successful atomic batch setting X to 201 and then 202. Require one Undo to return 100 and Redo to return 202. Native returned 201 after Undo.
- [x] **U0.2** Fix [scene_history.cpp](native/src/scene/scene_history.cpp) and [frame_ai_bridge.cpp](native/src/editor/frame_ai_bridge.cpp). The current `startDepth` can stay constant when [the transform limit](native/src/scene/scene_store.hpp) evicts an older entry. Stage a transaction's inverses independently of evictable stack depth. Reserve bounded capacity before mutation. Preserve the previous Redo branch until commit. Publish one entry on success. Roll back in reverse order, including pending resources, and report rollback only after it succeeds. Handle no-op, undoable and irreversible effects explicitly. Reject non-reversible actions in atomic mode before side effects.
- [x] **U0.3** Exercise 0, 99, 100 and 101 prior actions, mixed UI and geometry, small byte budgets, existing Redo, cancellation, allocation failure and asynchronous completion. Compare scene, history, selection, resources and subsequent edits. Remove arbitrary transform-only truncation as the shared memory policy lands. Raising the cap alone repeats the bug later.

**Result.** [U0 receipt](native/evidence/U0.json) and [handoff](native/WEB_SYNC.md#u0-atomic-history-and-offline-packaging). U2.1 moves U0 eligibility into the [portable command service](native/src/editor/command_service.cpp). The PWA still journals browser and GPU actions in JS. See the U1 inventory for the remaining writers.

### U1. Establish proof and a shared entry point

- [x] **U1.1** Inventory all command registrations, UI and shortcut writes, per-frame callbacks, workers, plugins, importers, renderer decisions and save paths. Start from `node tools/index-map.mjs`, [core_sources.cmake](native/src/core_sources.cmake), [native main](native/src/app_frame/main.cpp), [the command map](#command-coverage), [coverage inventory](tests/coverage-inventory.mjs) and the current linker outputs. Classify every reachable rule as shared, pending, adapter or approved exception. Record dormant source separately. Look for direct state writes in UI code even when a command of the same name already exists. [Receipt](native/evidence/U1.1.json) · [Regenerate the register](tests/NATIVE_TESTING.md#unified-core-route-inventory-u11).
- [x] **U1.2** Split portable handlers from host calls. Add the portable subset to the native, [CPU test](native/tests/CMakeLists.txt) and [WASM](native/wasm/CMakeLists.txt) builds using one source list. Keep platform headers, native paths, window setup, Hub registration and DX12 handles out of it. [Ungroup target planning](native/src/editor/ungroup.cpp) is the first shared editor operation. [Receipt](native/evidence/U1.2.json). U1.3 traces both host commits. U2 must unify history and command responses.
- [x] **U1.3** Add test-only traces at real handler entry and document commit. Record operation, shared implementation symbol, origin, transaction, revisions, effects and backend. Pair call traces with build reachability and observable state assertions. Detect missing probes, writes without transactions, double application and JS or native semantic bypasses. Add a negative control that bypasses dispatch and verify the test fails. [Ungroup API and atomic batch traces](native/evidence/U1.3.json) · [Reproduction](tests/NATIVE_TESTING.md#ungroup-transaction-traces-u13).
- [x] **U1.4** Establish before-change measurements and deterministic replays. Keep the [PWA contracts](AGENTS.md) and [native contracts](native/AGENTS.md) as constraints. Replace any source-extraction test coupled to retired JS with an equal or stronger executable test before deletion. [Small document baseline and raw samples](native/evidence/U1.4.json) · [Reproduction and comparison](tests/NATIVE_TESTING.md#ungroup-release-baseline-u14). Extend the measurements before each new migration.

For the U1 inventory, store one row per behavior and input route with the following fields. Keep generated evidence in build reports. Derive totals from the live inventory so a new command or UI write cannot disappear from the denominator.

| Field | Example starting point for explicit ungroup |
| --- | --- |
| Operation and route | `scene.ungroup` from API, repeated for the Browser and native menu |
| Current owners | The [command service](native/src/editor/command_service.cpp) admits the request. Browser `commitHierarchy` via WASM and native `SceneStore::applyHierarchy` call [`frame::editor::editHierarchy`](native/src/editor/ungroup.cpp). Hosts apply writes and retain separate journals. |
| Required outcome | A parent chosen by hash is removed. Unrelated selection cannot redirect the edit. Preserve child world frames and restore the hierarchy with one Undo. |
| Proof to attach | [Shared planner, commits, effects and negative controls](native/evidence/U1.3.json) cover API and atomic batches. [U2.1](native/evidence/U2.1.json) covers the public envelopes, Browser menu and native command dispatch. [U2.2 progress](native/evidence/U2.2a.json) covers ordered rows, group edits and routed `frame_call`. [U2.2 input](native/evidence/U2.2b.json) covers both menu paths, direct input, shortcuts and transaction probes on an isolated desktop. [U2.3](native/evidence/U2.3h.json) covers the complete group document through save, reopening and replay. Physical input remains open. |
| Disposition | Shared for this scope. The [ordered group writer](native/evidence/U2.3h.json) runs in native code and WASM. Extend the document and journal in U3 and the remaining file families in U7. |

### U2. Prove the entire route on a small document

- [x] **U2.1** Implement the typed registry, FIFO admission, `BUSY` during gestures, argument and reference validation, result/error encoding and transaction service for the first use case. Reuse these in browser calls, native calls and each UI. Separate coordination-only reads. Define empty batches, aliases, nested calls, `continueOnError`, retries and atomic eligibility explicitly. [Command contract and timings](native/evidence/U2.1.json) · [Reproduction](tests/NATIVE_TESTING.md#command-contract-u21).
- [x] **U2.2** Migrate group creation, parenting, selection, absolute transform, explicit ungroup, inspect, Undo and Redo. Include native menu, Browser action, numeric entry, drag, keyboard, API and routed MCP where applicable. Replace JS `groupObjects`, `ungroupObjects` and corresponding native command logic for this case. Ensure native direct UI history paths join the same transaction service. Scope is the plain-group document and its absolute X edit. U3 covers the other object types and journal storage.
  - [x] Share group creation, wrapping and promotion decisions, remove the old group handlers, and route desktop menu and keyboard history through the command bus. Check flat order, selection, matrices, Undo and Redo via both APIs and both Hub targets. [Measured pair](native/evidence/U2.2a.json) · [Reproduction](tests/NATIVE_TESTING.md#small-document-hierarchy-u22).
  - [x] Exercise the native Browser drop, numeric field, menu and shortcuts on the 42.25 mm case with isolated Win32 messages. Compare with [browser input](tests/document-input.mjs). Share non-copy branch moves, check Browser and viewport selection, and trace Update and Transform tickets at commit. [Measured pair](native/evidence/U2.2b.json).
  - [x] Share the frame calculation for `scene.update({id,parent})` and a non-copy drop. Keep B, Gap, A on assignment and B, A, Gap on drop. Verify ordered explicit object selection, stable IDs, a distant common ancestor and both selection snapshots across Undo and Redo. Preserve explicit generator inputs independently of selection. [Measured pair](native/evidence/U2.2c.json).
  - [x] Share absolute X placement and its inverse for one ordinary root on the 42.25 mm document. Compare numeric entry and `transform.set` through the API and both Hub targets, including an unrelated selection before the edit and before Undo. Check the exact return from 2^54 mm, unchanged input, Escape with pending Redo and atomic rollback. [Measured pair](native/evidence/U2.2d.json).
  - [x] Reconcile `scene.select` object results (`objects`, `ids`, `count` and `primary`) with inspection and the live selection. Verify reversed and duplicate IDs, clear, a focus-only change, Ctrl and Shift, rejection before mutation, batch references and reparent replay. [Measured pair](native/evidence/U2.2e.json).
  - [x] Compare the `scene.inspect` object descriptions after assigning A to B with Gap between them. Check stable parent and input identities, local and world frames, pivots, geometry and empty-group bounds, selection, Undo and Redo. [Measured pair](native/evidence/U2.2f.json).
  - [x] Exchange live object membership and primary focus on each Undo and Redo for creation, group, ungroup and non-copy Browser drop. Keep the direct parent and absolute position controls. Preserve focus across atomic rollback and check keyboard and API admission in both editors. [Measured pair](native/evidence/U2.2g.json).
  - [x] Share the group and ungroup frame writes. Keep the 0.25 and 42.25 mm offsets under a common parent at zero and at 2^54 mm. Test before mutation, after the edit, Undo and Redo. Cancel common ancestors before multiplication. Retain the 2^-42 mm difference through wrap, Undo, Redo and promotion. [Measured pair](native/evidence/U2.2h.json).
  - [x] Reject a missing typed dependency before the first native replay write or stack transfer. Check Undo of a detach, Redo of an attach and Redo of a wrap with and without B. Preserve the revision, order, matrices, selection and resource accounting on rejection. Cover IDs created and consumed in one entry, U0 rollback and live focus exchange. Return `changed` and the live object selection for both successful and empty history calls. Preserve desktop `status` readers. [Measured pair](native/evidence/U2.2i.json).
  - [x] Protect pending Redo after [promotion and numeric re-entry](native/WEB_SYNC.md#pending-redo-after-promotion). Check 0.25, -13.5 and -2.39 mm after assignment and Group. Include unchanged input, 2^-42 mm edits, adjacent binary64 values in both directions, a distant common ancestor, pivot, shear, exact matrices, both depths and the actual Redo result. [Measured pair](native/evidence/U2.2j.json).
  - [x] Reconcile the empty object selection in `scene.inspect` and `edit.history` on a new scene. Check explicit deselection, a real vertex selection and all four weights. [Measured pair](native/evidence/U2.2j.json).
  - [x] Publish a parent GUID and exact local frame together on forward, Undo, Redo and rollback. Share the source link check and reject a stale edge before the first write of a compound replay. Check a parent removed inside an atomic batch and restored by GUID. Trace the actual writes on both hosts through assignment, grouping, promotion and Browser input. [Measured pair](native/evidence/U2.2k.json).
  - [x] Restore ordered object selection and its primary by GUID. Trace the actual selection changes through removal and restoration of a group, successful and failed batches, keyboard replay and multi-row Browser drops. Preserve focus and Redo on an unchanged drop. Reject a recycled UI handle before a valid position step from the other journal. [Measured pair](native/evidence/U2.2l.json).
  - [x] Compare the result of each group edit with the immediate inspection, including sources, helper size and real descendant bounds. Verify structured results through the pipe and use a child from an updated group in the next batch step. [Measured pair](native/evidence/U2.2m.json).
  - [x] Share group row lifetime by GUID. Reject a stale row, missing parent or occupied GUID before a compound transfer, including a rename between a group and a position record. Verify a transient group and retained Redo on rollback. [Measured pair](native/evidence/U2.2n.json).
  - [x] Keep group creation history independent of unrelated rows. Test the affected payload, a live parent handle, nested creation, atomic failure, Undo and Redo. [Measured pair](native/evidence/U2.2o.json).
  - [x] Preserve unrelated Browser rows during wrap and promotion of plain groups. Verify interleaved row order, empty and multi-group promotion, prior focus, exact local and world frames, and the edit, Undo and Redo charges. [Measured pair](native/evidence/U2.2p.json).
  - [x] Preserve unrelated rows on non-copy Browser drops that change order or parent. Verify an interleaved child, exact local and world frames, pending Redo, live selection and charges at two document sizes. [Measured pair](native/evidence/U2.2q.json).
  - [x] Share the order writer for Browser drop replay. Reject missing neighbors before any transfer. Restore live rows by GUID even when a repaired neighbor has a different local handle or sort key. [Measured pair](native/evidence/U2.2r.json).
  - [x] Check the same neighbors during group promotion and wrap replay, including multi-group, empty and interrupted branches. [Measured pair](native/evidence/U2.2s.json).
  - [x] Restore the current group name, visible and enabled flags, local frame and pivot captured on removal. Reject a different object kind under the same GUID before the first step of a compound exchange. [Measured pair](native/evidence/U2.2t.json).
  - [x] Check the position owner in chronological replay order before transferring a step. Preserve independent edits to the linear basis, pivot, parent and child frames. Include an owner created and removed within the same atomic entry. [Measured pair](native/evidence/U2.2u.json).
  - [x] Keep atomic history indivisible during eviction. Fill either browser journal after a batch with a parent change and a position. Check the oldest retained boundary at one and 500 steps. [Boundary and resource checks](native/evidence/U2.2u.json).
  - [x] Determine the chronological transaction and its replay order once in portable code. Use that order for admission and application. Exercise both directions, temporary owners, rollback and empty branches. [Measured pair](native/evidence/U2.2v.json).
  - [x] Consolidate group payload, order and remaining history writes for the small document. The [trace](native/evidence/U2.2v.json) covers parent, selection, group row, placement, payload and position through commit and inverse. Keep the browser stacks and native entry storage identified until U3.
- [x] **U2.3** Stream this document to HASH, reopen in both directions, edit again and compare stable IDs, parent order, local and world matrices, selection and history after each edit. Include the U0 cases and the 42.25 mm control. Demonstrate one writer with no permanent second scene. Review speed, size and cleanup before repeating the pattern. [Ordered files and costs](native/evidence/U2.3h.json).
  - [x] Preserve flat order Z, Group, B, A, P in the owner record, including when a parent follows its children. Exercise chunk reads and release, cross-open, promotion and history on each editor. [First divergence](native/WEB_SYNC.md#cross-save-baseline) · [Reproduction](tests/NATIVE_TESTING.md#small-document-hash-interchange-u23).
  - [x] Retain exact UTF-8 names and group flags. Check compact camera records on desktop API export, subsequent layout and shading changes and reopening. [Results](native/evidence/U2.3a.json).
  - [x] Share typed metadata framing and compression. Compare complete records after cross-save and both browser output paths at the boundaries of the encoding window. [Measurements](native/evidence/U2.3b.json).
  - [x] Share type, name, parent and flags decisions. Check all eight flag combinations after cross-open and Ungroup/Undo. Exercise the Windows tree through Left, Right and reopening. [Results](native/evidence/U2.3c.json).
  - [x] Preserve explicit group origins through moves, Undo, Redo, Escape and cross-save. Share matrix, pivot and unit omission. [Results](native/evidence/U2.3d.json).
  - [x] Omit the unused generated material in the group document and preserve authored materials including repeated names and matching values. [Interchange](native/evidence/U2.3f.json).
  - [x] Preserve the initial perspective, eye and independent orbit pivot. Compare live view projections on import and check that current and saved views agree. [Offset on import](native/evidence/U2.3e.json) · [Six camera cases](native/evidence/U2.3g.json).
  - [x] Measure export memory on both hosts. Bound desktop encoding to the output, address tables, one generated record and compression scratch. Check byte identity, exact transfer IDs and cleanup on release and failure. [Results](native/evidence/U2.3e.json).
  - [x] Remove empty per-owner authoring allocations and compare every record through the group document transfer. [Allocation controls](native/evidence/U2.3f.json).
  - [x] Finish shared record assembly for the group document. The [original 14 transfers](native/evidence/U2.3g.json) now produce [byte-identical files](native/evidence/U2.3h.json) after creation, moves, wrapping, promotion, Undo, Redo and renaming. Include unit labels, live projections, speed, memory, file size and cleanup.
  - [x] Recover mixed-order performance. The compressed median for 100,003 interleaved groups fell from 91.86 to 79.74 ms. All 112 file comparisons matched, with unchanged live peaks. Track small-file open and read latency in U3. [Measurements](native/evidence/U2.3i.json) · [Timing review](native/WEB_SYNC.md#api-latency).

**Dependency rule.** Complete U0–U2 before broad changes. Expand the document in U3. U4–U9 can then proceed by feature dependencies. Move each feature's save records, API, diagnostics, UI and tests in the same step. Start U10 with the first operation and finish after all families. Reserve U11 for the complete candidate. Coordinate changes to shared dispatch, history and generated outputs through one integration branch at a time.

### U3. Document, editing and input

- [ ] Move identity, creation defaults, names, ordering, hierarchy validation, visibility, enable, Solo, presets, group, duplicate, copy, paste, delete, reparent, rescale and Make Editable to the shared document. Reuse `scene_creation.cpp`, `scene_hierarchy.cpp` and `scene_properties.cpp`. Retire the corresponding JS authoring decisions and direct native UI mutations.
- [ ] Unify world and object coordinates, pivots, shear, mirrored occurrences, Target, camera constraints, bounds, numeric expressions and display rounding. Keep typed input separate from display formatting. Preserve the playhead, camera navigation and user selection across unrelated history.
  - [x] **U3a.** Create a Target at its parent's origin. Retain the world frame when moving an existing Target. Verify both editors on the [translated parent](native/evidence/U2.3h.json#targetBaseline), shared SLP1 records, compact empty references and authored material tags. [Results](native/evidence/U3a.json).
  - [x] **U3b.** Validate the final parent and Target link together before creation or update. Reject missing references, another Target, ancestors and indirect loops without mutating the document or discarding Redo. Allow replacements that break a temporary cycle. Verify one-step Undo, Redo and rollback. [Forty baseline cases](native/evidence/U3a.json#nextCase) and [results](native/evidence/U3b.json).
  - [x] **U3c.** Return the same Target fields on create, update, inspection and ungroup. Project the 12 pixel helper in the active view for an empty Target. Include real descendant geometry and ordered direct inputs. Keep Targets out of generator source lists. Place new parametric solids at the parent's origin and preserve existing world frames on reparent. [Previous nine states per host](native/evidence/U3b.json#nextCase) and [results](native/evidence/U3c.json).
  - [x] **U3d.** Order Target evaluation by transform dependencies. Check the final orientation of parent and child, a locator below a constrained parent, competing Targets for one object, very short distances, disable, Undo and Redo. Use the authored order and the same millimetre inputs as the PWA. [Initial 33 states per host](native/evidence/U3c.json#nextCase) and [results](native/evidence/U3d.json).
  - [x] **U3e.** Freeze a surviving object only when its active Target is deleted. Preserve the local pivot and exact translation under distant parents. Check disabled and competing bindings, deleting a group, Undo, Redo and disabling the survivor. [Previous 42 states per host](native/evidence/U3d.json#nextCase) and [results](native/evidence/U3e.json).
  - [x] **U3f.** Level a camera with no active Target while retaining its authored roll. Check inherited roll, shear, vertical direction and the world frame of a child before binding, after binding, on disable, Undo and Redo. [Previous 25 states per host](native/evidence/U3e.json#nextCase) and [results](native/evidence/U3f.json).
  - [x] **U3g.** Keep local pivots fixed under Target aiming and camera horizon leveling without forming large world-origin translations, including sub-ULP pivot offsets, extreme vector magnitudes and degenerate axes. [Previous 70 captured origins](native/evidence/U3f.json#nextCase) and [results](native/evidence/U3g.json).
  - [x] **U3h.** Keep `view.project` in Float64 millimetres across both hosts, remove the shadowed desktop registration, unify perspective/orthographic screen projection and active-pane handling, and preserve `authoredPerspective` on floating-origin rebase. [Previous 40 captured projections](native/evidence/U3g.json#nextCase) and [results](native/evidence/U3h.json).
  - [x] **U3i.** Close all critical crash, deadlock, history, material/UV/morph COW, HASH interchange, Euler/coordinate/Rescale, Cloner/LCA, clearance/belt/morph-Bezier, SceneControl, and overlay defects identified across independent geometry and state audits. [Results](native/evidence/U3i.json).
  - [x] **U3j.** Restore clean Linux GCC CI (`<cstring>`), enforce shared-`meshIndex` COW across `MorphTag`/`CurvatureTag`/`QuadPatchTag`/`StockAsset` evaluation, fix shared WASM+EXE multi-component `morph_math::capturePoseKey` basis drift (`0 mm`), preserve `ParamSpline` kind/desc across `TransformGizmo`/viewport drag Escape & Undo, sanitize imported HASH `NaN`/cycles and deduplicate exported tag UIDs, copy `QuadPatchTag` on `FileInstance` localization, preserve `ParamSolid` authored UVs, harden `parseFlatNumbers` and `mesh.replace`, and eliminate all remaining raw `[&scene]` editor undo closures. [Results](native/evidence/U3j.json).
  - [x] **U3k.** Close multi-Plant Paste Undo deadlocks & palette UID remapping across Cleanup/Delete/Prune (`C-114`, `C-119`, `C-120`, `C59-01`, `C59-03`), replace recursive hierarchy/clipboard/HASH/morph traversals with iterative O(1)-stack loops (`C-116` depth 1200+), add deterministic incremental HASH cycle breaking (`C-108`), unified tag UID deduplication (`C-109`), PWA-compatible HASH chunking & pre-alloc/gzip-bomb bounds (`C-110`, `C55-04`), history-leased mesh COW & bake material precedence (`C-111..C-113`), `scene.saveAs({ids})` inherited materials (`C-115`), escaped `AuthorRecord::refsJson` (`C-117`), `rescaleSelectedOrScene` overflow preflight (`C-118`), Tube/UV/Morph validation (`C-121`, `C-122`), and Linux GCC/glibc `placePosition` double-double inverse refinement (`B-13`) & `rescaleScene` guard (`B-19`). [Results](native/evidence/U3k.json).
  - [x] **U3l.** Close the `shared.native` `uv.unwrap` `'atlas'`/`'grid'` parity gap (restoring 100% green Linux GCC CI across all 69 stages), block companion asset `../`/absolute/drive/symlink path traversal in glTF/OBJ/MTL (`C-129`), guard `SceneFrame::finite()` millimetre overflow and `SceneControlProgram` / PWA `rescaleScene` overflow (`C-126`, `C-127`), enforce `mesh.edit` non-`Mesh` and `MorphMode::Solve`/`Edit` guards while adapting `MorphTag` in `MorphMode::Modelling` with atomic Undo (`C-124`), emit 32-hex GUID strings in `plugins.create`/`instance.files`/`diagnostics.softSelection` (`C-125`), block cyclic Cloner Surface targets in `scene.update` and reparent (`C-128`), preserve direct multi-material palettes and dirty revisions in `material.surfaces` (`C-130`), validate Float32-range finiteness in `morph.edit` (`C-131`), remap polygon `MorphTag` across `uv.set`/`uv.unwrap` vertex splits with Undo (`C-132`), and guard `morph.importSkeleton`/`tag.set` missing URLs and target kinds (`C-133`). [Results](native/evidence/U3l.json).
  - [x] **U3m.** Close all post-U3l Role C Waves 56–62 and PWA Wave 21 findings (`C-135..C-147`, `C-62`, Hypotheses #1–#3): fix `coalesceUndoEntriesSince` `historyBytes_` leak (`C-143`), preflight post-inverse `SceneFrame::finite()` across `transform.apply`/`set`/`setLiveBatch` (`C-135`), clear/restore `MorphTag` on `mesh.toSplinePatch` (`C-136`), enforce `resolveSafeRelativePath` containment in EXE Player and `FileInstance` (`C-138`, `C-137`, `S6.2`), isolate `scene.open({base64})` temp staging (`C-144`), replace destructive CSG edge snapping with symmetric CSR `EdgeFaces` + `edgeSplitsA`/`B` and cross-product barycentrics fixing 8/8 `Unite(Cube, Sphere) - Cylinder` combos (`C-142`), exclude generator parent/ancestors and evaluate dirty CAD before `scene.convert` bake (`C-141`, `C-142`), close Clipboard and subset `AuthorData` `refs` with 32-hex GUID remapping (`C-147`, `C-145`), preserve cap `(srcFace, mSlot)` in `sliceMeshWithPlane` (`C-62`), fix Plant species Undo & Car preset material COW (Hypotheses #1–#2; 0 new compiler warnings), emit 32-hex GUIDs in `animation.sampleTransforms` (`C-146`), fix PWA `FrameSceneControl` `syncSlotNav`/`reset` (`C-139`, `C-140`), and consolidate 8 duplicated mesh-slot ownership & history-lease scans into `O(1)` `SceneStore` indexes (`liveMeshRefCounts_` + `historyMeshRefs_`: `assignMaskedMaterialWithUndo` `179×`, `evaluateCadGenerators(20)` `3.1×` at 50k owners / 45k ops). [Results](native/evidence/U3m.json).
- [ ] Pass normalized input into one gesture state machine for priority, click cycle, marquee, component paths, gizmos, snapping, quantization, modifiers, pointer capture loss, Escape, blur and release. Share hit classification and selection rules. The host acquires actual input, lock, DPI and GPU hit samples. Test actual input separately from API.
- [ ] Merge chronology of metadata, UI, GPU resources, UVs, masks, clipboard and edits. Account for leases, reservations, Redo and eviction within the device budget. Test immediate repeat Delete after Undo, no-op and cancel, topology restoration and numeric scrub cancellation. Start with `viewport-gizmo-*, replicas-instances-*, animation-morph-*` and [shared contracts](tests/shared-contract-suite.mjs).

### U4. Modeling, evaluation and geometry

- [ ] Centralize dependency and dirty propagation, input visibility, source revisions, relative frames, instances including linked files, symmetry, Cloner, procedural plants, stock assets, DIN hardware, lights and cameras. Reuse `scene_evaluation.cpp`, `scene_instances.cpp` and `cloner.cpp`. Reconcile `syncReplicas` and `objectRelativeFrame`. Verify nested pivots, reflected transforms, multiple inputs, seed stability, last placement and failed allocation.
- [ ] Unify spline creation and authoring, text, profile selection, tangent rules, topology, trims, CAD and Organic plans, Patch, Extrude, Lathe, Sweep, fillets, caps, holes, cell masks, tessellation and full-LOD requirements. Compare editable cages, reversed inputs, partial drag updates, borders, seams and generated meshes. Keep the existing native font and shared kernels.
- [ ] Cover polygon and spline tools, inserts, extrusions, cuts, weld, dissolve, bevel, outline, loops, bridge, holes, normals, soft selection, mesh conversion and reconstruction. Preserve component IDs, UVs and masks across edits. Test both web storage backends including cross-block edits.
- [ ] Reconcile Boolean and Unite operand collection, transforms, predicates, tolerances, failure recovery, intermediate resource budgets and result publication. Include plane cuts, retained native-only or dormant tools in the inventory. Respect deferred UI decisions. Prove no reachable alternate solver, or qualify an exception.
- [ ] Trace every measurement from operand selection through units, accuracy, closest and swept clearance, gap, belt routing and stock audit. Reuse existing solvers. Test generated, instanced and moving parts. Start with `spline-surfaces-*, polygon-tools-*, boolean-unite-*, replicas-instances-*`, [cage parity](tests/generator-cage-parity.mjs) and `runtime-pair`.

### U5. Appearance and UVs

- [ ] Share material identity, immutable Default, split/rejoin, shelf, masks and inheritance, texture slots, deduplication, color space, maps, normal generation, tangent conventions and assignment. Unify UV projection, unwrap, islands, inspection, editing, template output and remapping. Leave mip storage, descriptors, atlas allocation and image platform codecs with the hosts.
- [ ] Compare surface assignment and masks after topology edits, instances, copy, merge, Undo and both export directions. Exercise alpha and glass, seams and texture sampling. Start with `materials-uv-*`, `camera-lines-*` and `hash-*`.

### U6. Time and deformation

- [ ] Unify tracks, keys, curves, interpolation, auto tangents, expressions, timeline ownership, fractional sampling, playback, looping, Target evaluation, motion paths, point animation, Morph poses, skeleton import and XPBD. Move edit guards and scheduling together with math. Keep one simulation order for preview, playback, still and video.
- [ ] Compare transforms and control points per frame, rest state and pose edits, seek without integration, loop and video preroll, collisions, cancellation and history at a different playhead. Start with `animation-morph-*`, `camera-lines-*` and the native rigging tests.

### U7. Documents, files and players

- [ ] Give binary HASH and FrameValue one record schema, validation, GUID remap, reference handling, chunking, compression selection and streaming reader/writer. Reuse the predictor and block codec. Consolidate `saveHash`, `loadHash` and `hash_codec.cpp` per record family. Preserve binary precision, sparse records, bounded pages, deferred disposal and failure semantics.
- [ ] Cover New, Open, Save, Save As, Merge, partial exports, streaming transfers, Share URL, external instances, relative paths, cycle checks, watcher conflict rules, Recents and grants. Keep OS and browser handles private to the host. Check cancellation, stale jobs, denied permissions and failed writes without replacing good files.
- [ ] Audit import and export separately for HASH, STL, OBJ, glTF, GLB, PLY, VTK, 3MF, SVG, STEP and DXF. Record supported directions. Share parsing and emission where available, source units, winding, hierarchy and fidelity decisions. Preserve superior existing capabilities. Check HTML and EXE Player resources, Doc barriers, offline launch, embedded WASM, SW integrity and update recovery. Start with `file-io-*`, `hash-*`, `html-player-*`, `documentation-cpu` and `popup-packaging`.

### U8. View, picking and rendering

- [ ] Share projection and navigation conventions, floating origin, clipping, view state, framing, display modes, hit priorities, occlusion rules, LOD, grid, helper and overlay decisions, camera exposure, lights, radiometry, output and timeline restoration. Preserve detached windows with one document and device. Share gizmo geometry and hit regions with U3.
- [ ] Inventory every WGSL and Slang pass, including workers. Factor reusable math, layouts, constants and kernels once. Compare viewport, lines, depth, normals, textures, picking, path tracing, denoising and export. Separate GPU scheduling from scene semantics. Qualify specialized techniques such as mesh shaders, hardware ray queries and vendor upscaling individually.
- [ ] Test single and quad views, thin edges, transparent stacks, very large coordinates, detached views, input while rendering and device recovery. Check pixels and performance on both real backends. Start with `camera-lines-*`, `viewport-gizmo-*`, `web-sync-contract`, `popup-packaging` and `tools/sync-slang-wgsl.mjs --check`.

### U9. Data, extensions and Atomic

Keep plugins separate from Frame. This includes Atomic. The shared editor owns the plugin interface, resource contracts and dispatch. Plugin operations, models, weights and shaders belong to the plugin package. Test integration through that interface. Do not compile plugins into Frame or introduce built-in substitutes.

- [ ] Share author data and fields, revisions, tombstones, compare-and-set, tag inheritance, plugin records, Doc patches, edit barriers and scene program lifecycle. Keep text composition, window creation and JS execution in the appropriate host. Route program and plugin edits back through the core. Cover worker cancellation, session replacement, stale writes, script errors and offline assets.
- [ ] Reconcile [plugin contracts](plugins/AGENTS.md), native `PluginHost` and `window.frameCore`. Share discovery rules, schema and operation semantics, scene capture, source accuracy, signature checks, editor hooks, GPU ownership and cleanup. A manifest or embedded payload proves packaging only.
- [ ] Cover [Atomic](plugins/atomic/AGENTS.md) in editable scenes and both players. Keep one licensed NEP89-1 weight source, NEP4/ZBL math, units, constraints, timeline, storage and bounds rules. Reuse shared shader source where feasible. Verify real DX12 and WebGPU execution, stored positions, force and velocity, preroll and rendering against reference checks. Keep optional assets lazy. The [archive](_archive/README.md) is outside the active product. Apply these gates before any future reactivation.
- [ ] Start with `scene-control-ai-*`, `documentation-cpu`, `plugins-core-*`, `plugin-tag-fields-browser` and focused Atomic checks. Require real operation outcomes for each advertised capability.

### U10. Public API, collaboration and Hub

- [ ] Reconcile [browser API](tools/README.md), `FrameAiBridge`, native pipe, CLI scripts, Scene Control, WebMCP and [Hub](MCP_HUB_SPEC.md) with the common registry. Remove duplicated validators, shadow registrations in `main.cpp`, hard-coded aliases, handwritten shortcuts and differing JSON envelopes. Preserve native and PWA strengths through one explicit contract.
- [ ] Check inputs including nested shapes and limits, required fields, numeric types, annotations, units, canonical identifiers, errors, result types, batch receipts, streaming, capabilities, cancellation and busy rules. Preserve FIFO and nonblocking coordination. Verify collaborative claims, document preconditions, retries, deduplication and receipt lifetimes. A retry after lost transport must never silently repeat a mutation.
- [ ] Exercise every shortcut and generic route on a real isolated Hub with concurrent native and web targets. Verify explicit routing, ambiguity, focus changes, disconnect, restart, unavailable features, screenshots and no replay on reconnect. Preserve grants and origin checks. Record actual target-side traces and returned scene state.

### U11. Remove the last duplicate paths

- [ ] Diff the final inventory against source, call sites, linker maps, performance traces and the full command list. Include non-API commands, keyboard shortcuts, UI defaults, platform conditionals, worker copies, automatic updates and diagnostic code. Require zero pending or unclassified behaviors. Record the disposition of every exception.
- [ ] Remove superseded runtime branches, temporary migration adapters, unused exports, double conversions, duplicate payloads, obsolete fixtures with verified replacements and stale instructions. Keep independent references, provenance, licenses, useful regression scenes and the plugin archive. Verify clean builds from tracked sources, offline artifacts and the final release pair.

## Command coverage

These are the 153 observed names at the baseline. Each has one primary work item below. U1, U10 and U11 apply across the table. UI-only behavior and automatic evaluation have separate coverage obligations. Generate the live inventory from both registries during U1 and account for any subsequent additions, renames or retirements.

<details>
<summary>Expand the baseline command map</summary>

| Work | Family | Count | Canonical names |
| --- | --- | ---: | --- |
| U0–U2 | Transactions | 2 | `api.batch` `edit.history` |
| U2–U3 | Object lifecycle and placement | 14 | `edit.copy` `edit.paste` `scene.catalogue` `scene.create` `scene.delete` `scene.duplicate` `scene.group` `scene.inspect` `scene.select` `scene.ungroup` `scene.update` `transform.apply` `transform.set` `transform.setLiveBatch` |
| U3 | Component selection | 5 | `selection.invert` `selection.loop` `selection.pick` `selection.rectangle` `selection.soft` |
| U4 | Modeling | 20 | `diagnostics.mesh` `diagnostics.normals` `diagnostics.replicas` `diagnostics.softSelection` `geometry.bevel` `mesh.create` `mesh.edit` `mesh.inspect` `mesh.replace` `mesh.toSplinePatch` `scene.connect` `scene.convert` `spline.border` `spline.delete` `spline.inspect` `spline.lineCut` `spline.outline` `spline.rebuild` `spline.replace` `spline.tangents` |
| U4 | Engineering | 3 | `belt.route` `measure.gap` `stock.audit` |
| U5 | Appearance | 14 | `diagnostics.appearance` `diagnostics.materials` `material.assign` `material.create` `material.remove` `material.rename` `material.surfaces` `material.texture` `uv.inspect` `uv.renderTemplate` `uv.set` `uv.transform` `uv.unwrap` `uv.window` |
| U6 | Timeline and simulation | 19 | `animation.capture` `animation.inspect` `animation.key` `animation.loop` `animation.pause` `animation.play` `animation.sampleTransforms` `animation.seek` `animation.tangent` `animation.trajectory` `curves.inspect` `curves.view` `morph.edit` `morph.importSkeleton` `physics.configure` `physics.inspect` `physics.reset` `physics.setMasses` `physics.step` |
| U7 | Files and instances | 20 | `diagnostics.import` `instance.files` `scene.export` `scene.export.read` `scene.export.release` `scene.file` `scene.file.cancel` `scene.file.changes` `scene.file.reload` `scene.file.request` `scene.file.sync` `scene.file.wait` `scene.host.connect` `scene.host.disconnect` `scene.merge` `scene.new` `scene.open` `scene.save` `scene.saveAs` `scene.share` |
| U8 | Views and output | 13 | `diagnostics.frame` `diagnostics.pixels` `render.export` `render.inspect` `render.pixels` `render.start` `render.stop` `view.pick` `view.project` `view.set` `view.solo` `view.window` `view.windows` |
| U9 | Records and Doc | 17 | `authorData.get` `authorData.inspect` `authorData.replace` `docs.create` `docs.delete` `docs.get` `docs.inspect` `docs.replace` `docs.search` `docs.update` `fields.list` `fields.read` `fields.readBatch` `fields.write` `tag.list` `tag.read` `tag.set` |
| U9 | Extensions | 14 | `plugins.command` `plugins.create` `plugins.describe` `plugins.list` `programs.describe` `programs.invoke` `programs.job` `programs.panel` `programs.restart` `programs.start` `programs.status` `programs.stop` `programs.surfaces` `programs.terminateContext` |
| U10 | Discovery and collaboration | 12 | `app.describe` `collab.claim` `collab.claims` `collab.events` `collab.join` `collab.leave` `collab.message` `collab.participants` `collab.release` `collab.request` `collab.run` `collab.update` |

</details>

Focus first on the differing field sets in `authorData.replace`, `fields.list`, `fields.read`, `fields.write` and `scene.ungroup`. For each tool test a successful operation, a meaningful rejection, its typed result, actual effect and relevant Undo, retry and storage behavior. Map the 14 Hub entries separately, including Hub-only routing, search and the screenshot transport.

## Exceptions

Every rule starts in the common core. An exception needs evidence of a platform dependency or a reproducible speed advantage. Convenience, historical separation, schedule pressure, binary size alone and a passing sample are insufficient. No algorithm exception has been approved by this plan.

| Candidate boundary | Why it may remain local | What must remain common |
| --- | --- | --- |
| Win32, DOM, accessibility, IME, popups, lock, DPI, clipboard | OS or browser owns the primitive | Intent, numeric edits, hit priorities, transactions and cancellation |
| Files, URL access, watchers, packaging, SW, codecs | Different grants, streams, containers and OS services | Document semantics, schema, units, conflict rules, errors and fidelity |
| WebGPU and DX12 resources and submission | Different devices, binding models, queues and limits | Output contract, geometry ownership, common shader math, visibility and picking rules |
| DXR, mesh shaders, DLSS, WebGPU BVH traversal | Feature availability or measured benefit | Geometry, camera, lighting, material meaning and qualified output tolerances |
| Web workers, native jobs, JS programs, WebView2 and Hub sockets | Runtime-specific scheduling and execution facilities | Ordering, validation, effect ownership, lifetimes, identity and request outcomes |

Maintain a finite register in the sync log. One entry per actual boundary or specialization, with affected operation IDs, source paths, reason, shared alternative tried, comparison build, hardware, raw metrics or missing capability, behavioral oracle, tolerance, test, reviewer and retirement trigger. Review after related backend or toolchain changes. If a speed advantage disappears, consolidate. A missing feature blocks that feature's acceptance. Record a capability explicitly instead of silently degrading it.

## Speed and size

**Preserve correctness, then optimize user-visible speed, then minimize bytes.** Preserve bounded memory. Prefer the smaller implementation for equivalent speed. Allow a larger implementation when it materially improves a measured workload without an unacceptable regression elsewhere. Avoid slowing every edit to save download bytes.

| Shipping file at f0c7990 | Raw bytes | gzip level 9 | Brotli quality 11 |
| --- | ---: | ---: | ---: |
| `wasm/frame-core.wasm` | 5,288,039 | 1,876,765 | 1,332,607 |
| `index.html` | 4,073,244 | — | — |
| `Frame.exe` | 23,310,504 | — | — |

Measured from Git blobs using Node 24.19.0. Compression is a reproducible comparison, independent of actual server transfer encoding. The WASM module has 207 `frame_wasm_*` exports. Track this count to detect accidental API growth. It is not a measure of unification.

- Use [build-pair](native/build-pair.cmd) and its explicit `speed` profile, O3, LTO, SIMD128 and dead-section removal. Preserve numerical rules. Check the final module and linked symbols. Deduplicate helpers, codecs, constant tables, decoders and generated schema data. Keep debug and test dependencies out of production. Preserve test oracles for live kernels until equivalent coverage exists.
- Prefer bounded calls over small repeated crossings. Reuse typed arrays, scratch storage, compiled modules, worker pools, cached plans and GPU buffers. Record allocations, copies, number of crossings, readbacks, memory growth and stale work per operation. Include worker memory and peak overlap during file replacement. Keep small interactions responsive during long jobs.
- Measure clean launch to usable viewport, first operation after launch, warm launch and first activation of optional features. Track HTML, WASM, lazy payloads, Player and EXE separately and together. Count bytes actually fetched for each scenario. Splitting a module is worthwhile only if it improves actual startup or memory while preserving offline, worker and Player behavior.
- For every migration compare the previous accepted pair **and** the original baseline on the same hardware, browser, driver, DPR, scene, camera, seed and build profile. Alternate baseline and candidate. Capture cold samples separately, warm up and repeat to characterize variance. Save sample counts, median, p95, worst stalls, CPU and GPU time, RAM, VRAM and transfer bytes. Extend existing latency budgets with a baseline for each new operation. Investigate any change beyond measured noise. Existing regression limits still apply.
- Include small edits, repeated drag and cancel, 500k objects, a 250,500-placement Cloner, complex CAD rebuilds, Boolean and Unite, material edits, mixed Undo, a large HASH round trip, rendering and Atomic. Use the local 100M-triangle fixture for affected renderer work when available. Keep large and private fixtures out of Git. Record unavailable checks explicitly.
- For latency-critical paths count operations as well as milliseconds. Ordinary camera navigation should upload zero geometry, object motion should avoid geometry rebuilds, and a small patch edit should only publish affected ranges when the existing incremental contract permits it. A successful microbenchmark cannot compensate for a new whole-scene walk or an extra synchronous readback per frame.
- Report per-change and cumulative raw and compressed deltas with the largest contributing symbols. Unexplained growth blocks closure. A useful new shared feature can justify its cost. Search for duplicate work first. Compare size-oriented builds only against the same speed tests. A blanket WASM byte ceiling would encourage moving logic back to JS.

Reproduce the size measurement from the root of a clean checkout.

```sh
node -e "const b=require('node:fs').readFileSync('wasm/frame-core.wasm'),z=require('node:zlib'),e=WebAssembly.Module.exports(new WebAssembly.Module(b)); console.log({raw:b.length,gzip9:z.gzipSync(b,{level:9}).length,br11:z.brotliCompressSync(b,{params:{[z.constants.BROTLI_PARAM_QUALITY]:11}}).length,api:e.filter(x=>x.name.startsWith('frame_wasm_')).length})"
```

## Delivery formats

- [Frame.html](Frame.html) is the full downloadable editor. Open a local copy without a server, with WebGPU available. The U0 distribution contains the editor source, WASM, an Atomic package, stock models and textures. Keep plugins independently loadable as described in [U9](#u9-data-extensions-and-atomic). The hosted [index.html](index.html) keeps the core separately cacheable and streamable. Both run the same source and use the same WASM digest.
- **Save as HTML** in either editor produces a self-contained scene Player. Use HASH for editable scenes. Player export from the standalone editor reads its pristine source and requested resources from the bundle, without nesting a second editor archive.
- Generate the file with [standalone-editor.mjs](tools/standalone-editor.mjs) after the pair build. The build runs this automatically. Check it with `node tools/standalone-editor.mjs --check` and `node tests/standalone-editor.mjs --binary=Frame.exe`. A release also verifies the hosted Frame.html bytes.

## Verification

Keep [test policy](tests/README.md) and [test environments](tests/NATIVE_TESTING.md) distinct. Default to targeted checks at DPR 1, core and Atomic only. Run full suites, stress gates, DPR 2 and other plugins only on explicit request. Keep progress visible. A skipped hardware run leaves that claim open.

| Question | Evidence required |
| --- | --- |
| Did the intended code ship? | Clean builds, source ID, export inventory, final link evidence, matching HTML and SW version, digest, WASM and EXE exporter bytes. `npm run test:pair -- --artifacts-only` verifies packaging only. |
| Is the implementation shared? | Match the operation trace from each host and entry point to the same linked portable handler. Verify one commit per successful transaction and zero on read, rejection, cancellation or rollback. Review host code for decisions before and after dispatch. |
| Is it correct? | Check an independent expectation as well as paired replay. Record inputs, seed, tolerances and the first diverging step. Compare identity relationships, ordering, flags, parentage, topology, masks, fields, units and history exactly. Normalize only generated run-specific IDs and transport metadata, preserving references. Compare numerical results against operation-specific budgets. |
| Does persistence work? | Test each host saving and reopening its own file and both cross-directions. Edit, undo, redo and save again. Include missing assets, duplicate inputs, broken records, stale jobs, transfer failure and recovery. Compare decoded meaning plus exact bytes for prescribed binary fields. |
| Did the desktop and PWA actually work? | Real DX12 EXE and isolated hardware WebGPU. Check paired API, actual UI input, pixels and real Hub separately. Use `npm run test:pair` for the paired scenarios. The push workflow runs a portable lane. The [hardware job](.github/workflows/frame-tests.yml) is separate. |
| Did speed or memory change? | Provide paired timings, peak usage and size deltas under [Speed and size](#speed-and-size). Explain every regression or resolve it before closing the item. |

**While working.** Read current contracts, check the remote tip and preserve concurrent work. Build the selected slice against both hosts. Use the relevant focused tests in [AGENTS.md](AGENTS.md), `npm run test:wasm:matrix` for ABI changes and `node tests/syntax.mjs` for shell changes. Update the matched shell and SW versions on runtime changes. Build the verified shipping pair with `npm run build:pair`. A failed build may already have replaced the shell and WASM. Never publish a partial pair. For a release verify the remote tip, deployed shell, SW, WASM and EXE bytes and the live source ID.

**Handoff per change.** Record work ID, exact revision or subsequent receipt referencing it, changed entry points, former writers removed, remaining source locations, tests with passed, failed and skipped outcomes, timing and size deltas, exception IDs and the next failing case in [WEB_SYNC.md](native/WEB_SYNC.md). Attach machine-readable evidence to the corresponding build. Keep private data out of receipts. Mark a work item complete only when its requirements above are demonstrated.

## Manual acceptance

Keep the expensive user pass for a frozen pair. All of these checks must be satisfied first.

- [ ] All work items have evidence. Every reachable behavior, including UI-only paths, is assigned. No unreviewed exceptions, hidden alternative writers or pending migrations remain.
- [ ] Every live command has a common descriptor and handler, successful and negative tests, matching state and error semantics. Real Hub, both UIs and both players have been verified within their capability contracts.
- [ ] History under pressure, cancellation, recovery, save/reopen, geometry, GPU output and representative project replays pass on the exact candidate. Missing hardware or project evidence is clearly unresolved.
- [ ] Paired speed, memory and size evidence is reviewed. Artifacts are pinned to one revision and verified after distribution.
- [ ] Prepare one deep PWA modeling checklist plus only the platform-specific manual checks for Windows input, windows, dialogs, GPU presentation and approved exceptions. Retain the project snapshots and automated traces. After a fix, rerun affected traces and their dependents. Ask for repeat manual work only where the prior observation became invalid or an automated check cannot resolve a visible difference.
