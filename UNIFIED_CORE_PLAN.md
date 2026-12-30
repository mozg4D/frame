# Frame unified core plan

**[U8a](native/WEB_SYNC.md#u8a-unified-view-shading-camera-basisframingclips-floating-origin-viewset-planner-viewwindowregistry-render-settingsphasepreflight-diagnostics-and-retired-all-8-desktop-viewrenderdiagnostics-shadow-overrides) shares 9-mode view shading, exact-ortho camera basis/framing/clip planes, 128 m Floating Origin state machine, atomic `planViewSet`, `ViewWindowRegistry` (`view_state.{hpp,cpp}`), render settings/phase/export preflight and oct16/f32 normals & pixel diagnostics (`render_diagnostics.{hpp,cpp}`) across both hosts via 6 typed zero-JSON exports (`frame_wasm_view_shading_v1`, `frame_wasm_view_camera_math_v1`, `frame_wasm_floating_origin_v1`, `frame_wasm_plan_view_set_v1`, `frame_wasm_render_settings_v1`, `frame_wasm_diagnostics_view_v1`), retires all 8 shadowed Desktop `view.set` / `render.*` / `diagnostics.*` overrides (`shadowed: 9 -> 1`), and reaches 133 single-implementation decisions, 365 retired duplicate paths and 561 shared routes while keeping R80 DX12 (`6.04 ms`) and WebGPU (`22.77 ms`) bolt switching fast. Only U10a (`shadowed: 1 -> 0`, Collaboration, Hub & `uv.window`) and U11 final cleanup/qualification remain.** Retain the [four native argument extensions](#u3-document-editing-and-input). A candidate for user review must pass the [acceptance checklist](#manual-acceptance).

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

**Internal data contract.** Borrow typed objects, references, spans and buffers directly. Use typed batched JS/WASM calls, then the common binary FrameValue codec for dynamic data that needs encoding, then FrameHash for documents and binary snapshots. A new general serializer or a second copy of polygon data would violate this contract. Keep identifiers, array types, field order, missing versus empty fields, numeric bounds and full Float64 precision through cancellation and replay.

Parse JSON once at external boundaries (MCP, Hub, JSON-RPC, glTF, public plugin and automation protocols). Keep typed results until the external response. Generate JSON Schema and help from the same operation definitions. Do not use JSON for command transport, intermediate documents, reply decoding, copying, comparisons, keys, history or size estimates. Preserve exact limits on JSON required by external protocols. Development configuration, tests and evidence can use JSON.

Remove hot-path conversions first. Collect frame, GPU, camera, navigation, selection and edit diagnostics on demand or by explicit opt-in. Retain public observations without default diagnostic DOM traffic. For each remaining subsystem, remove internal JSON at its ownership transfer and compare end-to-end latency, allocation, conversions, startup and size against the prior pair. U3 owns typed admission, results and batch references. U7 supplies a common FrameValue reader and writer early. U4–U9 own specialized catalogues, parameters and format adapters.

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

### Completion by subsystem

Freeze feature and UI development until U11. Fix data loss, incorrect behavior and compatibility defects as they surface. Tie performance work to a port or a demonstrated regression. Batch related changes in one release pair.

The inventory distinguishes shared decisions from entire operations. Both hosts use the same FrameValue wire rules, hierarchy adoption and selection projection, history ordering and retirement by bytes. The adapters still traverse host containers, prepare inverses, retain payloads and restore live state. Closing a row below requires one live owner through every entry point.

| Order | Canonical data and portable owner | Exit evidence and code to retire |
| --- | --- | --- |
| 1. U3 transactions | One document journal orders records, assigns identities, stages and rolls back batches, cuts branches and admits inverse resources. Hosts keep opaque leases. | Remove independent branch selection, grouping, eviction and status. Replay UI, geometry and metadata together under exact budget, one byte short, cancellation, stale work and failed publication. Test both storage backends. |
| 2. U3 document and dispatch | One store owns identity, ordered rows, authored affines, pivots, flags, references and selection. Route all mutations through typed commands and one transaction with a revisioned effect list. | Retire parallel row writers, direct UI writes and alternative validation. Check object lifetime, stale handles, selection, properties, dependencies, busy precedence, errors and invalidation from all callers. |
| 3. U7 foundations and U3 operations | Share FrameValue and binary record validation before transferring payload installation. Use one create, group, reparent, edit, duplicate, clipboard, merge, delete, conversion and restore path per operation family. | Remove independent codecs, defaults, remaps, command handlers and replay writers. Check live references, precision, failure, no-op, one inverse and four directed save/reopen paths per family. Keep GPU resources leased throughout. |
| 4. U3 input | A portable session converts normalized input, sample hits and numeric edits into the same typed commands. | Remove separate gesture decisions and coordinate writers. Prove priority, selection, quantization, cancellation, release and capture loss in both hosts. Exercise real Windows and browser input. |
| 5. U4 through U9 | Migrate dependency evaluation and each modeling family, then appearance, animation, remaining file lifecycle, views and extensions using that document and journal. | Apply the detailed checks below. Remove old producers and automatic writers with each family. Every effect must reach the same invalidation and publication path. |
| 6. U10 and U11 | Finish external routing and audit all reachable operations, including workers and shortcuts. | Real Hub, independent linked call sites, no unassigned writers or pending exceptions, frozen delivery and all acceptance checks. |

U3 closes when rows 1–4 pass the U3 checklists below. Carry later work in its owning section. For each family record the canonical owner, validation, computation, write, inverse, invalidation, response and remaining independent paths. Name deleted writers and explain each retained adapter. Include paired timing, memory and delivery deltas plus application JS, common C++ and bridge bytes. A shared helper, matching output, export count or test count alone cannot close a family.

### U0. Protect data before widening the migration

The [paired regression](tests/runtime-pair.mjs) covers successful and failed atomic batches with full history. A failure must preserve both branches and the next edit. A success must make one reversible step. Keep the small-budget, allocation, cancellation and mixed geometry controls when changing history.

### U1. Establish proof and a shared entry point

Use the [route inventory and trace instructions](tests/NATIVE_TESTING.md#unified-core-route-inventory-u11). For each route, record its operation, caller, owners, required outcome, handler entry, commit, effects, inverse and disposition. Confirm that failure controls catch missing probes, writes outside a transaction and duplicate writers. Replace source-extraction checks with equivalent or stronger executable coverage before removing their targets.

### U2. Prove the entire route on a small document

Group, reparent, select, place, ungroup and replay the 42.25 mm document through each host. Keep ordered siblings, focus, exact authored frames and millimetre precision under distant parents. Reopen in both directions, compare HASH records, then edit and replay again. Keep the [ungroup budget](native/evidence/U2.2e.json) and check small-file latency as the document grows.

U0–U2 established the initial route. U3 expands document ownership. Move each later feature together with its persistence, API, diagnostics, UI and tests. Track U10 throughout and reserve U11 for final qualification. The [completed milestones](https://github.com/mozg4D/frame/blob/38b61e421742d13dc57330692f6a157432fa7efe/UNIFIED_CORE_PLAN.md#execution-order) and [release measurements](https://github.com/mozg4D/frame/tree/38b61e421742d13dc57330692f6a157432fa7efe/native/evidence) retain the original cases and decisions.

### U3. Document, editing and input

The [current evidence](native/evidence/U4n.json) distinguishes shared calculations from complete operations. Keep the existing Target, hierarchy, spline, navigation, author data, Instance, copy, Scene Doc, command and history regressions. Native callers still use additional arguments for `fields.list`, `fields.read`, `fields.write` and `authorData.replace`. Check the [shared tests](tests/shared-contract-suite.mjs) and [native callers](native/src/tests/main_tests.cpp) before changing any of those envelopes.

- [ ] Move identity, creation defaults, names, ordering, hierarchy validation, visibility, enable, Solo, presets, group, duplicate, copy, paste, delete, reparent, rescale and Make Editable to the shared document. Reuse `scene_creation.cpp`, `scene_hierarchy.cpp` and `scene_properties.cpp`. Retire the corresponding JS authoring decisions and direct native UI mutations.
- [ ] Unify world and object coordinates, pivots, shear, mirrored occurrences, Target, camera constraints, bounds, numeric expressions and display rounding. Keep typed input separate from display formatting. Preserve the playhead, camera navigation and user selection across unrelated history.
- [ ] Pass normalized input into one gesture state machine for priority, click cycle, marquee, component paths, gizmos, snapping, quantization, modifiers, pointer capture loss, Escape, blur and release. Share hit classification and selection rules. The host acquires actual input, lock, DPI and GPU hit samples. Test actual input separately from API.
- [ ] Merge chronology of metadata, UI, GPU resources, UVs, masks, clipboard and edits. Account for leases, reservations, Redo and eviction within the device budget. Test immediate repeat Delete after Undo, no-op and cancel, topology restoration and numeric scrub cancellation. Start with `viewport-gizmo-*, replicas-instances-*, animation-morph-*` and [shared contracts](tests/shared-contract-suite.mjs).
- [x] [U4b](native/WEB_SYNC.md#u4b-shared-document-operations) removed native reply reparsing and prefix inference. Preserve structured results, projections, references and the public JSON envelope.
- [ ] Verify retention through the last batch use for both hosts and bound the remaining large inspections.
- [ ] Bring document replay and local edit history under one transaction policy. Exercise the actual Windows input route and check the embedded editor before manual acceptance.
- [ ] Consolidate identity storage, copy payload installation and history dispatch. Reduce full-scene installation for clipboard and placed copies and desktop API reply cost on large selections. Share the remaining conversion decisions for mixed geometry and Quad Patch.

Run `python tools/inventory/report.py --check --desktop native/build/ReleaseStandalone --wasm native/out/wasm-speed` with the shipping maps and live registries. Compare the first architecture review, preceding release and current release with `python tools/inventory/architecture.py U3w U3bh-cleanup U4a`. Use `python tools/inventory/sizes.py 9a49e448 39d60c12 --brotli` for artifact sizes. Script bytes include literals and bindings. Shared C++ volume counts translation units on both build lists. Check live calls and linked implementations separately.

### U4. Modeling, evaluation and geometry

- [x] [U4a](native/WEB_SYNC.md#u4a-triangle-reduction-and-dx12-meshlets) uses the same C++ triangle reduction for the small Solid proxy and the Quad Patch base. Keep the original triangle ID through DX12 packing. WebGPU retains its indexed draws. Quad Patch tag evaluation remains a desktop operation.
- [x] Preserve free and attached handles, structured edit fields, oriented rims and holes. Reject broken replacements without consuming Redo. [U3ab](https://github.com/mozg4D/frame/blob/38b61e421742d13dc57330692f6a157432fa7efe/native/WEB_SYNC.md#u3ab-spline-authoring).
- [x] Share cubic split math, homogeneous Line Cut, repeated spans and cell partition. Check misses, transformed parents, visible-only hits, selection, generated cells, Undo and Redo. [U3ad](https://github.com/mozg4D/frame/blob/38b61e421742d13dc57330692f6a157432fa7efe/native/WEB_SYNC.md#u3ad-projected-spline-editing).
- [ ] Move remaining direct browser Split insertion and ID allocation when the core owns the cage. Compare occlusion on clipped and translucent surfaces and exercise physical and detached gestures. Keep direct Split independent of whole-cage serialization.
- [ ] Centralize dependency and dirty propagation, input visibility, source revisions, relative frames, instances including linked files, symmetry, Cloner, procedural plants, stock assets, DIN hardware, lights and cameras. Reuse `scene_evaluation.cpp`, `scene_instances.cpp` and `cloner.cpp`. Reconcile `syncReplicas` and `objectRelativeFrame`. Verify nested pivots, reflected transforms, multiple inputs, seed stability, last placement and failed allocation.
- [ ] Unify spline creation and authoring, text, profile selection, tangent rules, topology, trims, CAD and Organic plans, Patch, Extrude, Lathe, Sweep, fillets, caps, holes, cell masks, tessellation and full-LOD requirements. Compare editable cages, reversed inputs, partial drag updates, borders, seams and generated meshes. Keep the existing native font and shared kernels.
- [ ] Cover polygon and spline tools, inserts, extrusions, cuts, weld, dissolve, bevel, outline, loops, bridge, holes, normals, soft selection, mesh conversion and reconstruction. Preserve component IDs, UVs and masks across edits. Test both web storage backends including cross-block edits.
- [ ] Reconcile Boolean and Unite operand collection, transforms, predicates, tolerances, failure recovery, intermediate resource budgets and result publication. Include plane cuts, retained native-only or dormant tools in the inventory. Respect deferred UI decisions. Prove no reachable alternate solver, or qualify an exception.
- [ ] Trace every measurement from operand selection through units, accuracy, closest and swept clearance, gap, belt routing and stock audit. Reuse existing solvers. Test generated, instanced and moving parts. Start with `spline-surfaces-*, polygon-tools-*, boolean-unite-*, replicas-instances-*`, [cage parity](tests/generator-cage-parity.mjs) and `runtime-pair`.

### U5. Appearance and UVs

- [ ] Share material identity, immutable Default, split/rejoin, shelf, masks and inheritance, texture slots, deduplication, color space, maps, normal generation, tangent conventions and assignment. Unify UV projection, unwrap, islands, inspection, editing, template output and remapping. Leave mip storage, descriptors, atlas allocation and image platform codecs with the hosts.
- [ ] Compare surface assignment and masks after topology edits, instances, copy, merge, Undo and both export directions. Exercise alpha and glass, seams and texture sampling. Start with `materials-uv-*`, `camera-lines-*` and `hash-*`.

### U6. Time and deformation

- [x] Apply active Targets and Camera leveling to timed desktop transform queries. Align the sampled matrix reply and timeline limits. Share spatial handle editing and selective history.
- [x] Unify tracks, keys, curves, interpolation, auto tangents, expressions, timeline ownership, fractional sampling, playback, looping, Target evaluation, motion paths, point animation, Morph poses, skeleton import and XPBD. Move edit guards and scheduling together with math. Keep one simulation order for preview, playback, still and video.
- [x] Compare transforms and control points per frame, rest state and pose edits, seek without integration, loop and video preroll, collisions, cancellation and history at a different playhead. Start with `animation-morph-*`, `camera-lines-*` and the native rigging tests.

### U7. Documents, files and players

- [ ] **G7-01 and G22 follow-up.** Check grants, replacement during failed file reloads, resource retirement and selective import of nested external dependencies. Track local journals and file watching separately from the shared transformations.

- [ ] Give binary HASH and FrameValue one record schema, validation, GUID remap, reference handling, chunking, compression selection and streaming reader/writer. Reuse the predictor and block codec. Consolidate `saveHash`, `loadHash` and `hash_codec.cpp` per record family. Preserve binary precision, sparse records, bounded pages, deferred disposal and failure semantics.
- [ ] Cover New, Open, Save, Save As, Merge, partial exports, streaming transfers, Share URL, external instances, relative paths, cycle checks, watcher conflict rules, Recents and grants. Keep OS and browser handles private to the host. Check cancellation, stale jobs, denied permissions and failed writes without replacing good files.
- [ ] Audit import and export separately for HASH, STL, OBJ, glTF, GLB, PLY, VTK, 3MF, SVG, STEP and DXF. Record supported directions. Share parsing and emission where available, source units, winding, hierarchy and fidelity decisions. Preserve superior existing capabilities. Check HTML and EXE Player resources, Doc barriers, offline launch, embedded WASM, SW integrity and update recovery. Start with `file-io-*`, `hash-*`, `html-player-*`, `documentation-cpu` and `popup-packaging`.

### U8. View, picking and rendering

- [ ] Reduce the empty-ray p95 at high wheel rates without adding redundant draws. Measure larger asynchronous direction changes and dense surface tails. Separate event delay, level compilation, presentation and GPU execution. Exercise physical input and independent detached cameras before acceptance.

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

- [ ] Align busy admission and error precedence for collaboration. Review remaining WG8-01 generator choices, synchronous layout inside field edits and the 1,000-link desktop latency tail.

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

**Handoff per change.** Record work ID, exact revision or subsequent receipt referencing it, changed entry points, former writers removed, remaining source locations, tests with passed, failed and skipped outcomes, timing and size deltas, exception IDs and the next failing case in [WEB_SYNC.md](native/WEB_SYNC.md). Keep the current report, active test inputs and comparison baselines in the checkout. Link superseded reports to the last commit that contains them. Keep private data out of receipts. Mark a work item complete only when its requirements above are demonstrated.

## Manual acceptance

Keep the expensive user pass for a frozen pair. All of these checks must be satisfied first.

- [ ] All work items have evidence. Every reachable behavior, including UI-only paths, is assigned. No unreviewed exceptions, hidden alternative writers or pending migrations remain.
- [ ] Every live command has a common descriptor and handler, successful and negative tests, matching state and error semantics. Real Hub, both UIs and both players have been verified within their capability contracts.
- [ ] History under pressure, cancellation, recovery, save/reopen, geometry, GPU output and representative project replays pass on the exact candidate. Missing hardware or project evidence is clearly unresolved.
- [ ] Paired speed, memory and size evidence is reviewed. Artifacts are pinned to one revision and verified after distribution.
- [ ] Prepare one deep PWA modeling checklist plus only the platform-specific manual checks for Windows input, windows, dialogs, GPU presentation and approved exceptions. Retain the project snapshots and automated traces. After a fix, rerun affected traces and their dependents. Ask for repeat manual work only where the prior observation became invalid or an automated check cannot resolve a visible difference.
