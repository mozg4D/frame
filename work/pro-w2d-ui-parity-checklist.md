# W2D — Shader ABI contracts and native UI feature parity

## Result and provenance

**Static ABI/source verification passes. The read-only behavioral audit identifies 27 open findings: 3 P0, 22 P1, and 2 P2.** Passing the static script does not close the behavioral findings below.

- Audited source revision: `5f223d20645d98a1b36889570af3db15f30cd564`, a verified descendant of `32235a449e74bd09ef82fb9ba985c4cacce64327`.
- Audit date: 2026-12-05. Environment: Linux, Node.js v24.22.3, CPU only. No Windows, DX12, Slang compilation, GPU, screenshots, or interaction tests were run.
- The script hashes all 128 source inputs it reads. The exact input SHA-256 and revision appear in the execution transcript below. References in this document address the audited revision, independent of subsequent repository changes.
- Only `tests/pro-shader-layout-contract.mjs` and this document are authored by this task. All existing production sources, shaders, build files, tests, and `index.html` remain unchanged.
- Scope: `AGENTS.md`, `native/AGENTS.md`, all requested UI/app/render/GPU implementations and their relevant scene/editor/geometry/shader callees. Findings were traced through mutation, history, dirty propagation, rendering, and teardown rather than inferred from the absence of a particular function name in one handler.

Priority meanings: **P0** is a concrete memory/resource safety defect or stale-document rendering; **P1** is an explicit behavioral, ownership, or performance contract gap; **P2** is a narrower consistency/cache issue. All unchecked items below remain open. Source-derived reproductions describe reachable code behavior; they are not claims of a completed Windows reproduction.

## Static verifier

Run from the repository root:

```bash
node tests/pro-shader-layout-contract.mjs
node tests/pro-shader-layout-contract.mjs --mutation-test
```

The normal command emits JSON Lines and exits nonzero for a failed assertion, missing input, unknown ABI syntax, unaccounted shader entry/binding, or fatal parse error. It contains **61 check records**, including 15 internal packing/parser witnesses. The optional command adds **24 in-memory mutation witnesses**, for **85 check records**. Neither command writes files or requires a build. Full normal output and the mutation results are included at the end of this document.

### What is checked

1. **29 C++/Slang layout pairs:** field order, semantic aliases, scalar type/signedness/width, byte offset, live byte extent, C++ alignment/size, shader extent/stride, and existing numeric `static_assert(sizeof(...))` values. Actual C++ aliases and helper fields are parsed from `core/types.hpp` and `core/math.hpp`. Matrix fields must match the column-major `Mat4f` interpretation, including explicit per-field overrides.
2. **Two GPU-only records:** `DrawMeshlet` and `LargeMeshItem` have no typed C++ records. Their shader field order and scalar layout are checked against the actual C++ allocation multiplier and both SRV/UAV descriptor strides. The output explicitly labels this distinction.
3. **Typed descriptor sites:** 15 descriptor/helper call sites cover instance/light/material/UI/pick records, generic mesh/vertex/meshlet/DXR descriptor uploads, and the five quad-patch record types. The generic helpers and DX12 descriptor writers must forward the derived stride correctly.
4. **Root constants and CBVs:** all 34 root-constant upload calls across six consumers are checked against their visible local payload declaration, source byte count, destination offset, and root capacity. Eleven frame-CBV bindings and four frame allocations are checked for the correct root index and 256-byte upload alignment. The actual `ConstantBuffer<T>` bound at `b0` must be a verified pair; keeping an unused old struct cannot hide a replacement payload.
5. **Bindings in all 15 top-level shaders:** recursive includes, register class/number/space, duplicate bindings, static samplers, and heap-indexing support. Unknown or compiler-assigned global bindings are rejected. This source uses no explicit `t#`/`u#` declarations or descriptor tables; resources are accessed through `ResourceDescriptorHeap`.
6. **Portable boundary:** all 71 source/header files and 556 literal includes in `core`, `scene`, `geometry`, `io`, and `editor`, including inactive preprocessor branches. Win32/DX12/DXGI/WRL and direct or relative includes into GPU/render/UI fail. Macro includes fail as unverified. This is source hygiene, not a WASM compiler/linker qualification.
7. **Agility:** exactly one global macro invocation in each requested main translation unit, the macro's exported C linkage, `UINT D3D12SDKVersion = 621`, and `.\\D3D12\\` path.
8. **Shader inventory:** CMake sources, annotated entry points, shader stages/profiles, output names, recursive include reachability, and real loader calls. The 33 runtime DXIL outputs exactly match renderer/UI loads. The two shared DXIL and two WGSL outputs are explicitly accounted for by native test artifact checks, not misreported as missing runtime PSOs.

The parser models the declarations used by this codebase; it is deliberately not a replacement for MSVC/Slang reflection. It does not perform general C++ preprocessing, link-time analysis, or complete PSO/descriptor dataflow. New unsupported constructs fail rather than being silently accepted. Source layout checks do not prove driver execution, barriers, native input behavior, or pixel correctness.

Packing references used to distinguish constant-buffer rows from structured records: [Microsoft HLSL resource specification, constant-buffer layout](https://microsoft.github.io/hlsl-specs/specs/9-Resources.html) and [Microsoft packing rules](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/dx-graphics-hlsl-packing-rules). The checker reports live bytes separately from rounded cbuffer extent, so the 20-byte UI root payload is not falsely diagnosed as requiring a 32-byte C++ struct.

### Derived layout inventory

| Record | C++ bytes / structured stride | Shader storage | Result |
|---|---:|---|---|
| `FrameConstants` / `GpuFrameConstants` | 608 | cbuffer, 608 bytes | Match |
| `GpuSceneLight` | 48 | StructuredBuffer | Match |
| `GpuInstanceData` | 80 | StructuredBuffer; `Float3x4` expands to `r0/r1/r2` | Match |
| `GpuMeshDesc` | 48 | StructuredBuffer | Match |
| `GpuMaterial` | 128 | StructuredBuffer; C++ scalar arrays match `uint4` lanes | Match |
| `GpuVertex` | 32 | StructuredBuffer; `float3` occupies 12 bytes | Match |
| `GpuMeshlet` | 48 | StructuredBuffer | Match |
| `DrawMeshlet` / `LargeMeshItem` | 8 / 16 | GPU-only; allocation/SRV/UAV stride | Match |
| `PickResult` / `PickResultCpu` | 32 | StructuredBuffer | Match |
| `UiQuad` / `GpuUiQuad` | 80 | StructuredBuffer | Match |
| `DxrMeshDesc` | 16 | StructuredBuffer | Match |
| `PathTracePush` / `ResolvePush` / `TlasBuildPush` | 64 / 48 / 32 | root payloads | Match |
| `GpuBvhNode` / `GpuBvhTri` | 32 / 48 | scalar groups map to shader vectors | Match |
| `GpuQuadVertTopo` / `GpuQuadVertHard` / `GpuQuadSeg` | 16 / 16 / 16 | StructuredBuffer | Match |
| `QuadPatchPush` | 64 | root payload | Match |
| `CullPush` / `HizPush` / `MarqueePush` | 48 / 32 / 48 | root payloads | Match |
| `LineMeshPush` / `PickPush` / `VisMeshPush` / `WboitCompositePush` | 16 each | root payloads | Match |
| `RmfPush` | 48 | root payload | Match |
| `UiPush` | 20 live; shader rounded extent 32 | 5 uploaded DWORDs within 16-DWORD root | Match |

The line shader's `p0..p3` aliases both `LineMeshPushConstants` and `WorldLinePushConstants`; this is documented at `native/shaders/line_overlay.slang:13-17` and checked explicitly. The root signature at `native/src/gpu/dx12_context.cpp:468-519` supplies parameter 0 = `b0/space0/16 DWORDs`, parameter 1 = `b1/space0/CBV`, and samplers `s0..s3/space0`. Root capacity is a bound, not a requirement that every push occupy 64 bytes.

## P0 — Broken behavior and safety

### P0-01 — Mesh-history callbacks retain a dangling parameter reference

- [ ] Fix `restoreSelectionSafe` lifetime before relying on mesh-edit Undo/Redo.

**Evidence:** `native/src/app_frame/main.cpp:1109` passes `meshIdx` by value to `commitMeshMutationWithUndo`. Its nested helper at `:1127-1129` is `auto restoreSelectionSafe = [&](...)` and reads `compSel.meshIndex = meshIdx`. The helper is copied into retained `undoFn`/`redoFn` at `:1142-1148`, then committed at `:1151`. The nested closure still references the expired invocation parameter; the outer callbacks' separate value capture does not repair it.

**Contract:** `AGENTS.md:24` requires valid component owner/selection restoration before Undo returns; `native/AGENTS.md:35` requires reliable unified mesh-edit history.

**Consequence:** A later mesh Undo/Redo reads a dangling reference while reconstructing component selection. This is source-proven lifetime UB, without claiming an observed crash.

**Fix:** Capture `[&, meshIdx]` in the nested helper, or pass the already value-owned index to a noncapturing restoration function. Validate Undo/Redo after the creator returns, then immediately repeat a component operation.

### P0-02 — Quad-patch ping-pong buffers share capacity counters despite different allocations

- [ ] Track the actual capacity of each position, normal, and handle buffer.

**Evidence:** `native/src/render/gpu_quad_patch.hpp:60-61,70` gives each pair one capacity. `ensureDefaultBuf` at `native/src/render/gpu_quad_patch.cpp:118-121` returns for `buf.valid() && cap >= req`, otherwise doubles the shared `cap`. Calls at `:168-171` and `:180-181` pass that same counter separately for both buffers. Requested upload sizes are calculated at `:186-187`, copied into buffer zero at `:249-250`, and used for dispatch at `:294-310`.

**Source-derived reproducer:** A first solve with 128 vertices allocates buffer zero for 256 elements, then buffer one for 512 while setting the common capacity to 512. A second solve with 300 vertices incorrectly accepts buffer zero's 256-element allocation and copies 300 elements into it. Normals and handles follow the same pattern.

**Contract:** Safe bounded resource reuse and complete publication, `AGENTS.md:6,22`.

**Fix:** Use per-buffer capacities, inspect each buffer's `sizeBytes / stride`, or grow the pair atomically. Qualify 128→300 and analogous handle-count growth under the DX12 debug layer.

### P0-03 — An empty Render view can keep presenting the preceding scene

- [ ] Produce a new color image when Render has no instances/TLAS.

**Evidence:** `clearToNewScene` at `native/src/app_frame/main.cpp:1154-1172` clears scene/meshes/material textures but leaves shading and viewport color targets. `useDxrRender` at `:7157` controls the `skipShadingAndBlit` argument at `:7214-7228`. `native/src/render/visbuf_renderer.cpp:1338-1345` clears visibility/depth, while `:1458` skips the color shading pass. `native/src/render/dxr_pathtracer.cpp:237-239` returns immediately for zero instances, and `:307` also returns without a TLAS. The app still composites the view's color target at `main.cpp:7247-7253` and presents at `:7332`.

**Contract:** Current-document rendering and complete replacement, `AGENTS.md:18,22,168`; user-requested New/Open resource synchronization.

**Reproducer to qualify:** Render a nonempty scene, then New, open an empty scene, or delete the final object without changing Render shading. The traced path performs no replacement color write; fresh resized targets can instead have undefined initial contents.

**Fix:** Resolve the empty environment/grid or clear the target. Have DXR report whether it produced color so the host can select a valid fallback.

## P1 — Authoring, history, and gesture parity

### P1-01 — Generic numeric scrubs lack property rollback/history; crease scrubs over-record

- [ ] Use property-aware transactions for every numeric field family.

**Evidence:** Scrub initialization at `native/src/ui/editor_ui.cpp:4889-4903` stores transforms/pivots and optional material state. Other fields preview through `applyLightOrGenField(..., false)` at `:1741-1747`; light intensity is an example at `:923-928`, with history conditional in `native/src/scene/scene_store.cpp:1727-1734`. Escape restores only material or transform/pivot at `editor_ui.cpp:1712-1717`; release records only material or `TransformDeltaEntry` at `:1762-1778`; focus cancellation repeats the limited restore at `:6378-6384`.

Extrude/plant/light/tag parameters therefore remain changed on cancellation and do not receive their corresponding property Undo. Crease Angle is the opposite case: `editor_ui.cpp:906-908` returns `ApplyMeshCreaseAngle` regardless of `recordUndo`, and `main.cpp:4937-4943` commits mesh history on each update.

**Contract:** One completed authoring action, no unchanged/cancelled entry, exact scrub rollback: `AGENTS.md:23,34,43`.

**Fix:** One typed before/preview/after transaction per gesture; reuse it for release, Escape, focus/capture loss. Coalesce crease updates and reject unchanged final state.

### P1-02 — Tag add/remove and collider actions bypass history

- [ ] Route UI tag authoring through one history-capable mutation path.

**Evidence:** `EditorUi::deleteSelectedTag`, `native/src/ui/editor_ui.cpp:6864-6887`, calls `removeQuadPatchTag`, `removeCurvatureTag`, `removeMorphTag`, and `removePhysicsTag` directly. Their implementations only erase/revise at `native/src/scene/scene_store.cpp:1515-1516,1530-1531,1570-1571,1586-1593`. Morph Add at `native/src/app_frame/main.cpp:2177-2192`, Curvature drop/toolbar at `:4844-4857,5184-5195`, and direct `colliderEntityGuids` append at `:5170-5174` likewise omit a transaction.

**Contract:** Unified authoring history, `AGENTS.md:23` and `native/AGENTS.md:35`.

**Fix:** Typed tag create/delete/update operations keyed by owner GUID, with complete tag/rest/source backup. Use the same operation for toolbar, drop, Delete, and collider binding; preserve necessary CAD dirty propagation.

### P1-03 — One-shot material Auto-Split creates multiple Undo entries

- [ ] Group split, assignment, value change, and optional rejoin into one action.

**Evidence:** The explicitly labeled one-shot path at `native/src/ui/editor_ui.cpp:685-703` calls `addMaterialWithUndo` at `:700` and `setEntityMaterialWithUndo` at `:702`; `applyMaterialField` dispatches historical `material.update` at `:887` and optional dedup at `:889`. Independent commits are present at `native/src/scene/scene_store.cpp:400-405,418-424,1408-1424`; dedup can also assign/delete separately at `:630-641`.

**Contract:** One action per chronological transaction and each wheel adjustment completing its own transaction, `AGENTS.md:23,34`.

**Consequence:** One typed value or wheel step on Default/shared material can need multiple Undo presses.

**Fix:** Reuse the continuous Auto-Split transaction for one-shot edits, including rejoin and any temporary material ownership.

### P1-04 — Material cleanup omits GPU face-palette refresh and palette history

- [ ] Restore and publish canonical and meshlet material palettes together.

**Evidence:** Cleanup at `native/src/ui/editor_ui.cpp:5726-5730` calls `cleanupAndDeduplicateMaterialsWithUndo(meshes)` without a mesh-change event. The operation remaps `CanonicalMesh::materialPalette` at `native/src/scene/scene_store.cpp:793-799` but sets only instance-upload/material revision. `buildMeshlets` copies this palette into `materialTable` at `native/src/geometry/canonical_mesh.cpp:374`; rebuilding occurs at `main.cpp:82-85`, and GPU palette packing at `native/src/render/visbuf_renderer.cpp:700-704,718,736`. The app uploads only when `gpuMeshesDirty` at `main.cpp:7035`. Cleanup's history callbacks at `scene_store.cpp:806-829` restore materials/entity/tag data but never restore or reapply mesh palettes.

**Contract:** Current material bindings, exact material-mask history, `AGENTS.md:18,23-24`; native material support, `native/AGENTS.md:46`.

**Fix:** Include mesh palette changes in the history payload and publish a binding/mesh revision consumed by forward application, Undo, and Redo. Rebuild only affected meshlet palettes.

### P1-05 — Scene Control widget effects mix missing and independent history

- [ ] Apply widget state and all evaluated authored effects in one validated transaction.

**Evidence:** Main widgets at `native/src/ui/editor_ui.cpp:5638-5654` and detached widgets at `:6793-6803` directly change widget values and call `evaluateSceneControlProgram`. Evaluation at `native/src/scene/scene_store.cpp:4893-4912` routes through `applySceneControlProperty`: direct material update at `:4793`, transform mutation at `:4821-4827`, and generator/plant/camera/light setters with `false` at `:4853,4862,4866-4872`. Visibility/enabled instead use separate historical methods at `:4811-4812`.

**Contract:** Unified UI authoring history, `AGENTS.md:23`; `native/AGENTS.md:35`.

**Fix:** Validate/evaluate first, capture changed values and widget state, then publish one grouped transaction, with preview/coalescing for continuous controls.

### P1-06 — Undo/Redo can execute before an active gesture ends

- [ ] Admit history only after the current pointer/property/geometry transaction resolves.

**Evidence:** Main shortcut handling at `native/src/app_frame/main.cpp:4103-4114` guards text focus but not held gestures. `history.undo` reaches synchronous dispatch at `native/src/editor/command_bus.cpp:148` and immediate `scene.undo()` at `:526-529`. UI processing is later at `main.cpp:4555-4574`, and the active gizmo continues later at `:5843-5847`. Scrub state is separate from text focus at `native/src/ui/editor_ui.hpp:405-408`. Toolbar history (`main.cpp:4737-4738`) and detached shortcuts (`:6842-6846`) use the same immediate dispatch.

**Contract:** `AGENTS.md:24` explicitly serializes history behind admitted pointer/geometry edits.

**Fix:** One shared history admission barrier for keyboard, toolbar, and API routes, resolving the active gesture and pending geometry before consuming history. Do not resume a stale gesture snapshot afterward.

### P1-07 — Look-through camera navigation creates authoring Undo entries

- [ ] Keep navigation outside scene history while retaining explicit camera-transform history.

**Evidence:** Navigation release and wheel at `native/src/app_frame/main.cpp:6293,6298` call `syncCameraEntityFromViewport(..., true, ...)`. That helper creates and commits `TransformDeltaEntry` at `:2493-2506`. Focus completion and fallback release also request history at `:4074-4076,6616-6620`.

**Contract:** `AGENTS.md:57` says navigation creates no Undo and unrelated history preserves navigated camera frames.

**Fix:** Publish navigated camera poses without authoring history; reserve history for explicit camera PSR/gizmo/property authoring and preserve the navigated pose during unrelated restoration.

### P1-08 — Shading and redraw ownership are shared by all panes in a window

- [ ] Move shading and dirty-render state into each viewport pane.

**Evidence:** `ViewportPane` at `native/src/app_frame/main.cpp:89-93` has its own camera/targets/rectangle but no shading. Shortcuts update global `uiState.shadingMode` at `:4164-4173`; every main quad pane uses it at `:7258-7278`. The detached window has one `shadingMode` at `:3293`, shared by its quad panes at `:7423-7427`. Render loops submit all four main panes (`:7258-7309`) and detached panes (`:7423-7443`) rather than only the navigated dirty view.

**Contract:** Independent per-view cameras/shading/color/depth and affected-view navigation redraw, `AGENTS.md:57,61,79`.

**Fix:** Store each pane's nine-state shading value or independent surface/line modes, plus view-local dirty revisions. Apply controls to the active pane only.

### P1-09 — Both-Off still draws selected geometry and control overlays

- [ ] Gate component/control overlays when surface and lines are both off.

**Evidence:** Selecting Off at `native/src/app_frame/main.cpp:4976` preserves component selection. Overlay collection at `:4373-4382` tests `!lookThroughCamera`, not shading; `buildComponentOverlay` is called at `:4514-4516`. The builder emits selected-face fills/outlines at `:307-319`, edges at `:322-328`, and vertices at `:331-349`. `native/src/ui/editor_ui.cpp:1884-1885` emits a nonempty list unconditionally. Spline controls at `main.cpp:595-599,622-630` have the same missing gate.

**Contract:** `AGENTS.md:61` suppresses geometry/component overlays for both-Off while retaining grid/axes/helpers.

**Fix:** Separate geometry/control overlays from helpers, gate the former, and invalidate matching hit caches. Actual world spline lines already honor Off at `main.cpp:465-467`; this finding is specifically the remaining component/control draw lists, not all geometry.

### P1-10 — Minimizing the main window stops detached input/render work

- [ ] Continue shared frame work while a detached surface is active.

**Evidence:** `native/src/app_frame/main.cpp:4036-4038` executes `if (mainWin.isMinimized()) { Sleep(16); continue; }`, before detached input at `:6625` and rendering at `:7352`. Message pumping occurs at `:3983`, but the next loop resets input via `beginFrame` at `:3974-3980`.

**Contract:** Detached children can drive shared work while the main presentation loop pauses, `AGENTS.md:80`.

**Fix:** Skip only minimized main presentation; process live child input, evaluation, and presentation. Idle only when all surfaces can idle.

### P1-11 — Focus loss does not follow the existing Escape rollback paths

- [ ] Share cancellation logic across Escape, focus/capture loss, and teardown.

**Evidence:** The main focus-loss handler at `native/src/app_frame/main.cpp:4053-4087` clears `motionKeyDragging` at `:4079`; UI cancellation at `native/src/ui/editor_ui.cpp:6403` clears `curvesDragKind_`. Neither restores the tracks changed at `main.cpp:5687-5689,5699-5705` and `editor_ui.cpp:4461-4462,4478-4479,4493-4499`. Normal completion history is conditional on the still-active flags at `main.cpp:5662,5716-5735` and `editor_ui.cpp:4444,4504-4523`. Escape does restore before tracks at `main.cpp:5664-5669` and `editor_ui.cpp:4445-4449`.

Detached UV follows a different incorrect path: `WM_KILLFOCUS` clears `leftDown` and sets `focusLost` at `native/src/gpu/win32_window.cpp:870-878`; tool dispatch at `main.cpp:7490-7506` does not cancel on that flag. UV handling at `editor_ui.cpp:6733-6768` treats `!leftDown` as release, emits `UvMeshEdited`, and the host commits it at `main.cpp:7525-7529`.

**Contract:** Focus/capture cancellation restores authored state, `AGENTS.md:43`.

**Consequence:** Curve/motion previews survive without completion history; detached UV commits the unfinished edit as though deliberately released. Escape's UV rollback exists at `editor_ui.cpp:6734-6738`.

**Fix:** Route every cancellation reason through the same exact rollback and dirty-publication transaction, before clearing flags.

### P1-12 — Stock creation/reload omits wrapper and replaced-subtree history

- [ ] Record the final StockAsset hierarchy as one action.

**Evidence:** `native/src/app_frame/main.cpp:2294` first imports with `loadSceneFile(cand, true)`. The HASH merge records imported `HistoryEntityCreateOp` snapshots at `native/src/io/hash_codec.cpp:2390` and commits at `:2395-2396`. Only afterward does `main.cpp:2308-2310` call `scene.createEntity(sd)` for the wrapper and reparent roots with `recordUndo=false`. Undo destroys only snapshotted imported GUIDs at `native/src/scene/scene_store.cpp:2899-2905`; snapshot parent capture/restoration is at `:2207-2209,2281`. Reload directly destroys old children at `main.cpp:2326-2330` before the new merge at `:2334`.

**Contract:** Creation, hierarchy, and import belong in unified history, `AGENTS.md:23` and `native/AGENTS.md:35`.

**Source-derived sequence:** Add Stock → Undo leaves an empty wrapper → Redo restores roots with their pre-wrapper parent snapshots. Reload history also lacks the destroyed old children.

**Fix:** Capture wrapper creation and final parentage in the same import transaction. Reload must also retain the previous subtree and restore it atomically.

## P1 — Renderer, floating origin, and resource parity

### P1-13 — DLSS temporal state mixes floating-origin sectors and lacks object motion

- [ ] Keep previous-frame projection data in the same spatial basis as current hits.

**Evidence:** A rebase changes `gpuOrigin_` at `native/src/scene/scene_store.cpp:4544-4547`. `ViewportCamera::updateMatrices` retains the prior `cameraOffsetGpuOrigin_` at `native/src/scene/viewport_camera.cpp:493-500` before computing the new-sector offset. The DXR shader computes `prevRel = surf.posGpu - gFrame.prevCameraOffsetGpuOrigin.xyz` at `native/shaders/dxr_pathtrace.slang:748-752`, combining current-sector geometry with an old-sector offset. `native/src/gpu/streamline_bridge.cpp:427-433` uses the corresponding offset difference for `clipToPrevClip`.

Progressive accumulation correctly recognizes `originChanged` at `native/src/render/dxr_pathtracer.cpp:314-328`, but Streamline reset at `:427` is only `st.forceReset || structChanged || matChanged || cfgChanged`. It omits origin/transform changes. The same shader motion path projects the current hit position without a previous object transform, so ordinary moving-object motion is also not represented correctly.

**Contract:** Shared camera-relative arithmetic, floating origin, and object-motion temporal reprojection, `AGENTS.md:68,168`; `native/AGENTS.md:37,54`.

**Fix:** Re-express previous offsets in the current sector or pass both origins explicitly. Reset Streamline on rebases; supply previous object poses, or reset affected temporal history on object motion until those vectors exist. Qualify crossing the 128 m boundary with DLSS-RR/SR.

### P1-14 — Soft-selection presentation changes rebuild BLASes and reset accumulation

- [ ] Separate soft-selection display data from geometry revision.

**Evidence:** `native/src/app_frame/main.cpp:6994-7005` derives the heatmap signature from component selection. Changes write `vertexSoftWeights`, rebuild meshlets, and set `gpuMeshesDirty` at `:7015-7021`; clearing the heatmap repeats that at `:7025-7029`. The upload at `:7035` calls `syncGpuMeshes`, whose implementation at `:1047-1059` uploads the mesh set and synchronizes DXR meshes. `native/src/render/dxr_pathtracer.cpp:200-207` rebuilds BLASes and calls `resetAccumulation()`.

**Contract:** Selection/modeling overlays must not reset physical path tracing, `AGENTS.md:168`; `native/AGENTS.md:56`.

**Qualification:** This is the component soft-selection path. Ordinary object selection/hover does not increment physical revisions and is excluded from reset keys; see the positive matrix below.

**Fix:** Upload soft weights/flags independently and preserve BLAS/geometry revision when positions and topology did not change.

### P1-15 — Render suppresses the only standalone spline/dangling-span line pass

- [ ] Draw independent curves after DXR resolve with the view's depth ownership.

**Evidence:** `collectWorldSplineLines` owns the independent strokes at `native/src/app_frame/main.cpp:456-464`; collection and options forwarding occur at `:7104,7200`. Render passes `skipShadingAndBlit=true` at `:7228`; `native/src/render/visbuf_renderer.cpp:1661-1662` suppresses world lines under that flag. `appendSplineAndMotionOverlays` explicitly leaves curve strokes to the hardware pass at `main.cpp:548-550` and filters its controls to selected/active owners at `:565`. `native/shaders/dxr_resolve.slang:3-7` describes mesh-wire/rim/grid composition and has no world-line stream input.

**Contract:** Render includes splines/modeling overlays, `AGENTS.md:64,168`.

**Fix:** Preserve the world-line pass as a depth-tested overlay after DXR color production. Validate standalone curves and dangling patch spans in all three Render variants and projections.

### P1-16 — Detached line content is prefiltered by the main window's shading

- [ ] Choose line content using each view's line policy.

**Evidence:** `collectWorldSplineLines` returns empty for Off at `native/src/app_frame/main.cpp:467` and filters patch seams using the supplied mode at `:522`. The single collection call at `:7104` supplies `uiState.shadingMode`. Detached rendering reuses this vector at `:7350-7351` while otherwise supplying its own `dw.shadingMode` at `:7363-7365,7426-7428`. The world-line pass at `native/src/render/visbuf_renderer.cpp:1662` tests only skip-shading/nonempty-list, not independent view line mode.

**Contract:** Per-view shading independence, `AGENTS.md:57,61,79`.

**Reproducer to qualify:** Main Off plus detached Wire/Isoparms produces an empty detached curve stream. The reverse configuration can reuse main-selected line content in an inappropriate detached mode.

**Fix:** Share mode-independent geometry and filter draws per view, or cache line lists by geometry revision plus that view's mode. This remains a separate bug even after per-pane shading storage is added.

### P1-17 — Texture content replacement under an existing GUID keeps stale GPU data

- [ ] Key uploaded pixels, alpha classification, and derived normals by content revision.

**Evidence:** `SceneStore::addTextureAsset` replaces a same-GUID record and increments `materialRevision_` at `native/src/scene/scene_store.cpp:367-370`. `MaterialSystem::syncFromScene` notices the revision at `native/src/render/material_system.cpp:938-946`, but `ensureTextureUploaded` immediately returns the old cached SRV for an existing UID at `:800-801`. Derived normals do likewise at `:755-756`; alpha classification is updated only after actual decode at `:836`.

**Contract:** Appearance replacement and jointly published layers/alpha/derived normals, `AGENTS.md:159,161,163-164`; `native/AGENTS.md:46`.

**Fix:** Add asset content revision/hash to cache identity or invalidate a GUID entry when its payload changes. Rebuild related alpha/normal data together and retire the previous resource after outstanding GPU ownership ends.

### P1-18 — Texture pruning does not retire absent GPU cache entries

- [ ] Reconcile GPU texture retention with explicit scene/history/clipboard/environment owners.

**Evidence:** The UI prune action at `native/src/ui/editor_ui.cpp:5741-5743` removes CPU assets through `native/src/scene/scene_store.cpp:854-862`. `MaterialSystem::syncFromScene` visits only surviving assets at `native/src/render/material_system.cpp:943-947`. UID cache insertion occurs at `:866-867`; absent GUIDs are not removed there. Regular/derived GPU maps are cleared only in `clearTextures` at `:671-683` during broader scene/shutdown operations.

**Contract:** Bounded resource lifetime and retention for actual owners, `AGENTS.md:6,161-162`.

**Consequence:** Repeated import/unassign/prune cycles retain GPU textures until a scene-wide clear, even after the scene has removed their assets. A fix must distinguish deliberately history-owned assets from unleased leftovers.

**Fix:** Track those leases and retire absent, unleased textures and derived normals after GPU completion. Preserve Undo assets deliberately rather than retaining every past UID indefinitely.

### P1-19 — Authored camera environment and active renderer environment diverge

- [ ] Make camera environment authoring drive rendering on every restore/change.

**Evidence:** HDRI/cycle actions both author camera parameters and modify `MaterialSystem` at `native/src/app_frame/main.cpp:4865-4872,4884-4891`. Undo restores camera parameters through `native/src/scene/scene_store.cpp:2965`, but `syncViewportFromCameraEntity` at `main.cpp:2414-2448` and document synchronization at `:2451-2466` consume only camera pose/FOV. The actual environment binding still comes from `native/src/render/material_system.cpp:710-719`; `clearTextures` at `:671-683` does not apply the new document's environment. Direct Off/Default buttons at `native/src/ui/editor_ui.cpp:6030-6031` call `matSys.setEnvironmentMode(...)` without updating camera parameters/history.

**Contract:** Camera environment authoring/persistence and current render state, `AGENTS.md:167-168`; `native/AGENTS.md:46,49`.

**Fix:** Route all environment buttons through one authored transaction and resolve the selected/active camera's environment into renderer state on parameter revisions, Undo/Redo, camera switches, and Open/New. Retaining decoded resources is acceptable; retaining an unrelated active binding is the defect.

### P1-20 — Shared SplinePatch Auto LOD considers only the active main pane

- [ ] Use the finest required shared tier across visible main/detached views.

**Evidence:** `native/src/app_frame/main.cpp:6974-6977` chooses `panes[activePaneIdx].cam` and its viewport height for the sole `updateSplinePatchAutoLod` call. Generated meshes are published to shared assets at `:6979-6988`, then used by all main quad views at `:7258-7287` and detached views at `:7352-7365`.

**Contract:** The finest projected requirement across all visible views controls shared LOD, `AGENTS.md:113`.

**Fix:** Aggregate projected needs before selecting each shared mesh tier, retaining full-detail requirements for editing, masked, and Camera/export paths.

### P1-21 — GPU spline evaluation is read back into a retained CPU polygon scene

- [ ] Reconcile native publication with the canonical GPU-ownership contract.

**Evidence:** `SceneAssets` retains both canonical CPU and meshletized CPU meshes at `native/src/app_frame/main.cpp:63-66`. The GPU callback passes a `CanonicalMesh&` at `:910-911`; `native/src/render/gpu_spline_patch.cpp:370-380` always calls `readbackToCanonicalMesh`, whose implementation at `:336-365` expands GPU output into CPU positions/normals/UVs. The app stores the result and rebuilds CPU meshlets at `main.cpp:6981-6988` before re-uploading.

**Contract:** `AGENTS.md:15` allows bounded temporary algorithm/export readbacks but prohibits a retained second CPU polygon scene; `AGENTS.md:113-114` describes GPU surface publication.

**Classification:** Architectural ownership/performance parity gap, not an observed numerical layout failure. The portable core's CPU functionality is not itself the finding; the production GPU path's persistent duplicate polygon ownership is.

**Fix:** Publish/retain generated GPU geometry directly, keep authoring cages in RAM, and expose bounded temporary readback only to operations that need it.

### P1-22 — Runtime deformation takes full upload/rebuild instead of BLAS refit

- [ ] Separate topology revisions from topology-preserving vertex deformation.

**Evidence:** Physics at `native/src/app_frame/main.cpp:6937-6946` and point deformation at `:6957-6959` set `gpuMeshesDirty`. The common synchronization at `:1047-1059` uploads all meshes and calls `pathTracer.syncMeshes`. `native/src/render/visbuf_renderer.cpp:663-669` destroys the geometry mega-buffers, and `native/src/render/dxr_accel.cpp:118-121` destroys/rebuilds BLAS resources. `DxrPathTracer::refitMeshBlas` exists at `native/src/render/dxr_pathtracer.cpp:211-216`; its external callsite is the native test at `native/src/tests/main_tests.cpp:1134`, not the app deformation path.

**Contract:** Resident in-place deformation/BLAS refit, `AGENTS.md:168`; `native/AGENTS.md:26,53`.

**Fix:** Update affected vertex ranges in resident buffers and call refit for compatible updatable BLASes; reserve full upload/rebuild for topology/allocation changes. Measure completed deformation work on Windows after implementation.

## P2 — Narrow consistency and cache gaps

### P2-01 — Detached P shortcut lacks the main window's hold/release behavior

- [ ] Share the pivot-key lifecycle between all view hosts.

**Evidence:** Main uses `onPivotKeyDown`/`onPivotKeyUp` at `native/src/app_frame/main.cpp:4104-4105,4183-4184`; detached handling uses only `case 'P': gizmo.togglePivotEdit();` at `:6850`, without the corresponding L/release path in that shortcut switch. The intended lifecycle is documented at `native/src/editor/transform_gizmo.hpp:97-99`.

**Contract:** P/L tap toggles; holding temporarily changes state and restores on release, `AGENTS.md:49`.

**Fix:** Use the same press/release state machine and cancellation cleanup in every viewport host.

### P2-02 — Embedded extraction cache accepts changed same-size assets

- [ ] Verify bundle/content identity before reusing extracted assets.

**Evidence:** The cache root is fixed to `Frame/runtime_621` at `native/src/gpu/embedded_bundle.cpp:84-94`. `extractEntryIfNeeded` accepts an existing file solely when its size equals `ent.rawSize` at `:97-103`. Model/texture extraction uses that root at `:302-324` and explicitly ignores `exeDir` at `:303`.

**Contract:** Complete resource replacement and no stale publication, `AGENTS.md:18,22,164`.

**Conditional reproducer:** A newer embedded bundle changes an extracted model/texture without changing its byte size; extraction reuses the preceding file. This does not claim that the current SDK files are incorrect. Adjacent development SDK DLLs bypass extraction at `:168-169`, and shaders loaded directly through `readEmbeddedFile` are outside this finding.

**Fix:** Include a bundle/content digest in the cache path or validate each cached file's digest before reuse.

## Source-confirmed paths and remaining qualification

The checked boxes in this section mean **the cited implementation path was confirmed**, not that Windows behavior or rendered pixels passed a runtime test.

| Area | Source result | Evidence / qualification |
|---|---|---|
| Main hotkeys while editing text/numbers | [x] Global dispatch is gated | `main.cpp:4103`; `editor_ui.hpp:405-406` includes numeric, text, and Doc editing. Main Z/P/Q/S/digit/Delete shortcuts are suppressed at that dispatch. OS focus behavior still needs interaction qualification. |
| Untouched focus/Enter/blur | [x] Authoring is gated by actual editing | `editor_ui.cpp:1445-1464,1604-1605,4840-4842` use `editDirty_`; focus-only formatting is not written back. |
| Typed numeric Escape | [x] Pending edit is discarded | `editor_ui.cpp:1599-1603` clears the edit buffer without applying it. Generic scrub cancellation has P1-01's separate defect. |
| Numeric arrows | [x] Exact start value and field modifiers | `editor_ui.cpp:1614-1635` uses `editStartValue_` if untouched and field Shift/Ctrl/Alt multipliers. |
| Numeric wheel transactions | [x] Immediate authoring path | `editor_ui.cpp:4792-4813` calls setters with history enabled. Material Auto-Split still has P1-03's grouping defect. |
| Q/S exclusion | [x] Shared setters clear the competing mode | `transform_gizmo.hpp:104-113`; UI `main.cpp:4986-4987`, main shortcuts `:4190-4191`, API `:3203-3204`. |
| Explicit gizmo Escape | [x] Authored state restoration exists | `main.cpp:4294-4309`; object/component/spline restoration at `transform_gizmo.cpp:1122-1146,1403-1416,1645-1656`. |
| Inactive-pane activation | [x] Press activates before interaction | `main.cpp:5462-5468,6642-6651`; mere hover does not activate. Wheel also activates in these paths. |
| Independent camera/target objects | [x] Each pane owns camera and targets | `main.cpp:89-93,3291`; shading still has P1-08's gap. |
| Nine shading states | [x] Native enum/UI support exists | `native/src/render/visbuf_renderer.hpp:19-35`; controls `main.cpp:4968-4978`. This does not establish per-pane independence or correct Off overlays. |
| Detached DPI | [x] Suggested rectangle/current scale is used | `native/src/gpu/win32_window.cpp:493-500`; UI scale consumption `main.cpp:6630,7357`. |
| Swapchain/viewport resize | [x] GPU drain precedes recreation | `win32_window.cpp:157-173`; `visbuf_renderer.cpp:207-212`; detached target resize before command recording at `main.cpp:7109-7137`. |
| Detached close | [x] All pane targets and PT states retire | `main.cpp:3999-4013` waits, cancels owned gizmo, releases four PT viewports and targets, and destroys the window. Active tool cancellation still needs qualification beyond this path. |
| Central mesh dirty route | [x] Mesh changes reach raster/DXR uploads | `main.cpp:1096-1106,1111-1119,1045-1061,7035`. P1-04 is a specific bypass, not evidence that every action must call `syncGpuMeshes` directly. |
| Central CAD evaluation | [x] Rebuilt outputs are uploaded | `main.cpp:6979-6989,7035`; relevant tag/parameter setters mark CAD state dirty. Transaction defects above remain distinct from this propagation path. |
| Ordinary object selection/hover | [x] Physical accumulation is preserved by revision keys | `native/src/scene/scene_store.cpp:1269-1291,1306-1324` changes flags without physical revisions; `dxr_pathtracer.cpp:309-328` excludes selection/cursor. Soft-selection P1-14 is an exception. |
| Material/light/transform accumulation reset | [x] Physical revision keys are included | `dxr_pathtracer.cpp:314-328,616-635` includes/stores material, light, environment, transform, origin, camera, and configuration revisions. GPU pixel replacement and environment-authoring gaps are P1-17/P1-19. |
| Shared TLAS invalidation | [x] Structure/visibility/geometry/pose/origin changes are tracked | `dxr_pathtracer.cpp:287-305`; compatible update uses `dxr_accel.cpp:548-558`. |
| Current-frame floating origin | [x] Shared instance sector used across projections | `main.cpp:7038-7041` selects ortho target or perspective eye; all visible view matrices get that origin at `:7206,7262,7362,7425`. P1-13 concerns temporal history, not this current-frame contract. |
| Raster/line/DXR offset | [x] Current offset is propagated | `visbuf_renderer.cpp:1134-1137`; `native/shaders/line_overlay.slang:217-219`; ortho/perspective DXR rays at `native/shaders/dxr_pathtrace.slang:609-616`. |
| Picking world reconstruction | [x] Producing camera accompanies readback | `native/shaders/pick.slang:41-49`; `visbuf_renderer.cpp:1800,1853-1854`; `main.cpp:5506-5515` reconstructs from that saved camera, not a later pose. |
| Shared BLAS position memory | [x] BLAS uses raster mega-vertices | `dxr_accel.cpp:211-213`; TLAS rows copy matching instance transforms in `native/shaders/dxr_tlas_build.slang:36-39`. |
| PT resize/release | [x] Streamline resources and targets are retired | `dxr_pathtracer.cpp:276-284,188-197`; close callers `main.cpp:4008,5385,7627`. |
| Streamline shutdown | [x] SL ends before device/factory release | `native/src/gpu/dx12_context.cpp:449-464`; `native/src/gpu/streamline_bridge.cpp:294-305`; matches `native/AGENTS.md:55`. |
| Material scene replacement | [x] Regular/derived textures are drained and destroyed | `material_system.cpp:671-683`; New/Open callers `main.cpp:1156,1241,1311,2825,2860`. Environment and per-GUID/pruning exceptions are above. |
| GPU solver shutdown | [x] Compute fence is drained before release | `gpu_quad_patch.cpp:74-112`; `gpu_spline_patch.cpp:73-102`. This does not repair P0-02's incorrect capacities. |
| Bundle bounds/publication | [x] Bounded entry reads/decompression and staged rename exist | `embedded_bundle.cpp:60-76,109-110,115-128,156-157`; P2-02 covers cache identity. |
| Yoga/UI renderer ownership | [x] Hit routing and GPU draw publication are separate from authoring | `native/src/ui/yoga_ui.cpp:237-254` classifies UI hits; `ui_renderer.cpp:265-287` uploads/draws quads. History belongs in `EditorUi`/app mutations. |
| Agility deployment source | [x] DLL destination matches exported path | `native/CMakeLists.txt:341-346,413,431`; actual loader/export behavior still requires Windows. |

Unprefixed filenames in this table use their canonical locations: `main.cpp` = `native/src/app_frame/main.cpp`; `editor_ui.*`, `ui_renderer.cpp` = `native/src/ui/`; `transform_gizmo.*` = `native/src/editor/`; `win32_window.cpp`, `embedded_bundle.cpp` = `native/src/gpu/`; other renderer filenames = `native/src/render/`.

### Focused Windows follow-up

These are qualification tasks, not additional confirmed defects or tests claimed to have run:

- [ ] ASan/debug native-app history regression for the P0-01 retained callback; immediately repeat component Delete after Undo.
- [ ] DX12 debug-layer small→larger quad-patch solves covering asymmetric capacities and handle growth.
- [ ] Render→New/Open-empty/delete-last with unchanged dimensions; check the actual destination color rather than only the outer composite clear.
- [ ] Scrub each property family, Escape/focus-loss/capture-loss, no-op release, and wheel/arrow gestures; assert authored values and exact Undo counts.
- [ ] Main/detached text-focus key isolation, Q/S exclusion, P/L hold/release, per-pane nine-state shading, minimized main, DPI resize, and closing an active child.
- [ ] DLSS-RR/SR rebase across 128 m, moving objects, ordinary hover/selection, and soft-selection-only changes; compare resets/motion vectors and sample count.
- [ ] Texture same-GUID replacement, material cleanup with masked faces plus Undo/Redo, pruning with deliberate history leases, and camera environment Open/Undo.
- [ ] Spline strokes in all Render variants, differing main/detached line modes, and the finest visible-view Auto LOD requirement.

No static pass here qualifies hardware timing, rendered pixels, native capture/pointer-lock behavior, Agility DLL loading, or Streamline driver integration. No production fixes were applied.

## Execution transcript

The following section contains the exact stdout of the requested normal command, followed by the additional mutation witness records. Exit statuses are captured from Node directly rather than inferred from a shell pipeline.

### Normal run

Command: `node tests/pro-shader-layout-contract.mjs`

Exit status: **0**. Exact stdout:

```jsonl
{"kind":"suite","name":"pro-shader-layout-contract","schemaVersion":1,"mode":"read-only static source analysis","revision":"5f223d20645d98a1b36889570af3db15f30cd564","sourceFiles":128,"sourceSha256":"14622eaf7f9f53c0c486d56b9b9b6883423f7c79a4b3b8622cc4bb2f84690db0","hardwareExecuted":false}
{"kind":"check","id":"parser.self-tests","status":"PASS","packingAndParserWitnesses":15}
{"kind":"check","id":"cpp.scalar-and-helper-abi","status":"PASS","helpers":6,"scalarAliases":["u32","f32"],"matrixStorage":"column-major"}
{"kind":"check","id":"layout.FrameConstants.GpuFrameConstants","status":"PASS","packing":"cbuffer","cpp":"native/src/render/visbuf_renderer.cpp:15","slang":"native/shaders/common.slang:8","cppBytes":608,"cppAlign":16,"shaderLiveBytes":608,"shaderBytes":608,"fields":"viewProjCameraRel@0+64 invViewProjCameraRel@64+64 prevViewProjCameraRel@128+64 viewCameraRel@192+64 prevViewCameraRel@256+64 frustumPlanes@320+96 cameraOffsetGpuOrigin@416+16 prevCameraOffsetGpuOrigin@432+16 cameraWorldPosFrac@448+16 viewportSize@464+16 hizParams@480+16 projParams@496+16 counts@512+16 bindless0@528+16 bindless1@544+16 bindless2@560+16 bindless3@576+16 bindless4@592+16"}
{"kind":"check","id":"layout.GpuSceneLight.GpuSceneLight","status":"PASS","packing":"structured","cpp":"native/src/scene/scene_store.hpp:196","slang":"native/shaders/common.slang:33","cppBytes":48,"cppAlign":16,"shaderLiveBytes":48,"shaderBytes":48,"fields":"posOrDirGpuOrigin@0+16 colorAndIntensity@16+16 params@32+16"}
{"kind":"check","id":"layout.GpuInstanceData.GpuInstanceData","status":"PASS","packing":"structured","cpp":"native/src/scene/scene_store.hpp:205","slang":"native/shaders/common.slang:46","cppBytes":80,"cppAlign":4,"shaderLiveBytes":80,"shaderBytes":80,"fields":"r0@0+16 r1@16+16 r2@32+16 sphereGpuOrigin@48+16 meshIndex@64+4 colorRgba8@68+4 flagsAndMaterial@72+4 entityRaw@76+4"}
{"kind":"check","id":"layout.GpuMeshDesc.GpuMeshDesc","status":"PASS","packing":"structured","cpp":"native/src/geometry/canonical_mesh.hpp:64","slang":"native/shaders/common.slang:57","cppBytes":48,"cppAlign":4,"shaderLiveBytes":48,"shaderBytes":48,"fields":"vertexBase@0+4 meshletBase@4+4 meshletCount@8+4 meshletVertexBase@12+4 meshletTriangleBase@16+4 totalTriangles@20+4 lod1MeshletOffset@24+4 lod1CountAndFlags@28+4 matTableBase@32+4 matTableCount@36+4 pad0@40+4 pad1@44+4"}
{"kind":"check","id":"layout.GpuMaterial.GpuMaterial","status":"PASS","packing":"structured","cpp":"native/src/scene/material.hpp:168","slang":"native/shaders/common.slang:72","cppBytes":128,"cppAlign":16,"shaderLiveBytes":128,"shaderBytes":128,"fields":"baseColorAndEmissive@0+16 surfaceParams@16+16 opticalParams@32+16 alphaNormalParams@48+16 mapSrv0@64+16 mapSrv1@80+16 channels@96+16 flags@112+16"}
{"kind":"check","id":"layout.GpuVertex.GpuVertex","status":"PASS","packing":"structured","cpp":"native/src/geometry/canonical_mesh.hpp:16","slang":"native/shaders/common.slang:83","cppBytes":32,"cppAlign":4,"shaderLiveBytes":32,"shaderBytes":32,"fields":"pos@0+12 octNormal@12+4 uv@16+8 edgeFlags@24+4 pad@28+4"}
{"kind":"check","id":"layout.GpuMeshlet.GpuMeshlet","status":"PASS","packing":"structured","cpp":"native/src/geometry/canonical_mesh.hpp:26","slang":"native/shaders/common.slang:91","cppBytes":48,"cppAlign":4,"shaderLiveBytes":48,"shaderBytes":48,"fields":"vertexOffset@0+4 triangleOffset@4+4 vertexCount@8+4 triangleCount@12+4 boundCenter@16+12 boundRadius@28+4 coneAxis@32+12 coneCutoff@44+4"}
{"kind":"check","id":"layout.PickResult.PickResultCpu","status":"PASS","packing":"structured","cpp":"native/src/render/visbuf_renderer.hpp:54","slang":"native/shaders/common.slang:116","cppBytes":32,"cppAlign":4,"shaderLiveBytes":32,"shaderBytes":32,"fields":"entityRaw@0+4 instanceIdx@4+4 meshletAndTri@8+4 depth@12+4 hitPosCamRel@16+12 hitValid@28+4"}
{"kind":"check","id":"layout.UiQuad.GpuUiQuad","status":"PASS","packing":"structured","cpp":"native/src/ui/ui_renderer.hpp:18","slang":"native/shaders/common.slang:125","cppBytes":80,"cppAlign":4,"shaderLiveBytes":80,"shaderBytes":80,"fields":"rectPx@0+16 uvRect@16+16 clipRectPx@32+16 colorRgba8@48+4 borderRgba8@52+4 radiusPx@56+4 borderWidthPx@60+4 kindAndTex@64+4 pad0@68+4 pad1@72+4 pad2@76+4"}
{"kind":"check","id":"layout.DxrMeshDesc.DxrMeshDesc","status":"PASS","packing":"structured","cpp":"native/src/render/dxr_accel.hpp:14","slang":"native/shaders/dxr_pathtrace.slang:12","cppBytes":16,"cppAlign":4,"shaderLiveBytes":16,"shaderBytes":16,"fields":"indexBase@0+4 triMatBase@4+4 triCount@8+4 vertexBase@12+4"}
{"kind":"check","id":"layout.PathTracePush.PathTracePush","status":"PASS","packing":"push","cpp":"native/src/render/dxr_pathtracer.cpp:11","slang":"native/shaders/dxr_pathtrace.slang:19","cppBytes":64,"cppAlign":4,"shaderLiveBytes":64,"shaderBytes":64,"fields":"tlasSrv@0+4 rtMeshDescsSrv@4+4 dxrIndicesSrv@8+4 dxrTriMatsSrv@12+4 noisyHdrUav@16+4 accumUav@20+4 diffuseAlbedoUav@24+4 specularAlbedoUav@28+4 normalRoughUav@32+4 ptDepthUav@36+4 ptMotionUav@40+4 specHitDistUav@44+4 renderW@48+4 renderH@52+4 sampleIndex@56+4 flagsAndSpp@60+4"}
{"kind":"check","id":"layout.ResolvePush.ResolvePush","status":"PASS","packing":"push","cpp":"native/src/render/dxr_pathtracer.cpp:34","slang":"native/shaders/dxr_resolve.slang:9","cppBytes":48,"cppAlign":4,"shaderLiveBytes":48,"shaderBytes":48,"fields":"hdrInputSrv@0+4 normalRoughSrv@4+4 ptDepthSrv@8+4 diffAlbedoSrv@12+4 dstUav@16+4 inW@20+4 inH@24+4 outW@28+4 outH@32+4 stepSize@36+4 accumSamples@40+4 flags@44+4"}
{"kind":"check","id":"layout.TlasBuildPush.TlasBuildPush","status":"PASS","packing":"push","cpp":"native/src/render/dxr_accel.cpp:13","slang":"native/shaders/dxr_tlas_build.slang:6","cppBytes":32,"cppAlign":4,"shaderLiveBytes":32,"shaderBytes":32,"fields":"instancesSrv@0+4 blasAddrsSrv@4+4 outDescsUav@8+4 instanceCount@12+4 blasCount@16+4 pad0@20+4 pad1@24+4 pad2@28+4"}
{"kind":"check","id":"layout.GpuBvhNode.GpuBvhNode","status":"PASS","packing":"structured","cpp":"native/src/geometry/quad_spline_patch.hpp:34","slang":"native/shaders/quad_patch_gpu.slang:11","cppBytes":32,"cppAlign":16,"shaderLiveBytes":32,"shaderBytes":32,"fields":"bmin@0+12 first@12+4 bmax@16+12 count@28+4"}
{"kind":"check","id":"layout.GpuBvhTri.GpuBvhTri","status":"PASS","packing":"structured","cpp":"native/src/geometry/quad_spline_patch.hpp:42","slang":"native/shaders/quad_patch_gpu.slang:18","cppBytes":48,"cppAlign":16,"shaderLiveBytes":48,"shaderBytes":48,"fields":"aNx@0+16 bNy@16+16 cNz@32+16"}
{"kind":"check","id":"layout.GpuQuadVertTopo.GpuQuadVertTopo","status":"PASS","packing":"structured","cpp":"native/src/geometry/quad_spline_patch.hpp:57","slang":"native/shaders/quad_patch_gpu.slang:24","cppBytes":16,"cppAlign":16,"shaderLiveBytes":16,"shaderBytes":16,"fields":"adjStart@0+4 adjCount@4+4 diagStart@8+4 diagCount@12+4"}
{"kind":"check","id":"layout.GpuQuadVertHard.GpuQuadVertHard","status":"PASS","packing":"structured","cpp":"native/src/geometry/quad_spline_patch.hpp:65","slang":"native/shaders/quad_patch_gpu.slang:31","cppBytes":16,"cppAlign":16,"shaderLiveBytes":16,"shaderBytes":16,"fields":"hardNb0@0+4 hardNb1@4+4 lockType@8+4 incStart@12+4"}
{"kind":"check","id":"layout.GpuQuadSeg.GpuQuadSeg","status":"PASS","packing":"structured","cpp":"native/src/geometry/quad_spline_patch.hpp:73","slang":"native/shaders/quad_patch_gpu.slang:38","cppBytes":16,"cppAlign":16,"shaderLiveBytes":16,"shaderBytes":16,"fields":"a@0+4 b@4+4 isHard@8+4 pad@12+4"}
{"kind":"check","id":"layout.QuadPatchPush.QuadPatchPushConstants","status":"PASS","packing":"push","cpp":"native/src/render/gpu_quad_patch.cpp:10","slang":"native/shaders/quad_patch_gpu.slang:45","cppBytes":64,"cppAlign":4,"shaderLiveBytes":64,"shaderBytes":64,"fields":"bvhNodesSrv@0+4 bvhTrisSrv@4+4 curPosSrv@8+4 curNrmSrv@12+4 origPosSrv@16+4 vertTopoSrv@20+4 vertHardSrv@24+4 aux0Srv@28+4 aux1Srv@32+4 segsSrv@36+4 inHandlesSrv@40+4 out0Uav@44+4 out1Uav@48+4 count@52+4 bvhNodeCount@56+4 flags@60+4"}
{"kind":"check","id":"layout.CullPush.CullPushConstants","status":"PASS","packing":"push","cpp":"native/src/render/visbuf_renderer.cpp:40","slang":"native/shaders/cull_instances.slang:17","cppBytes":48,"cppAlign":4,"shaderLiveBytes":48,"shaderBytes":48,"fields":"drawMeshletsUav@0+4 largeItemsUav@4+4 largeItemsSrv@8+4 countersUav@12+4 occludedListUav@16+4 occludedListSrv@20+4 indirectArgsUav@24+4 passIndex@28+4 stageIndex@32+4 maxOccluded@36+4 maxLargeItems@40+4 lodFlags@44+4"}
{"kind":"check","id":"layout.HizPush.HizPushConstants","status":"PASS","packing":"push","cpp":"native/src/render/visbuf_renderer.cpp:62","slang":"native/shaders/hiz_build.slang:5","cppBytes":32,"cppAlign":4,"shaderLiveBytes":32,"shaderBytes":32,"fields":"srcSrv@0+4 dstUav@4+4 srcWidth@8+4 srcHeight@12+4 dstWidth@16+4 dstHeight@20+4 pad0@24+4 pad1@28+4"}
{"kind":"check","id":"layout.LineMeshPush.LineMeshPushConstants","status":"PASS","packing":"push","cpp":"native/src/render/visbuf_renderer.cpp:102","slang":"native/shaders/line_overlay.slang:13","cppBytes":16,"cppAlign":4,"shaderLiveBytes":16,"shaderBytes":16,"fields":"p0@0+4 p1@4+4 p2@8+4 p3@12+4"}
{"kind":"check","id":"layout.MarqueePush.MarqueePushConstants","status":"PASS","packing":"push","cpp":"native/src/render/visbuf_renderer.cpp:80","slang":"native/shaders/marquee.slang:7","cppBytes":48,"cppAlign":4,"shaderLiveBytes":48,"shaderBytes":48,"fields":"visBufSrv@0+4 instancesSrv@4+4 bitsUav@8+4 outEntitiesUav@12+4 minX@16+4 minY@20+4 maxX@24+4 maxY@28+4 instanceCount@32+4 maxOut@36+4 wordCount@40+4 pad0@44+4"}
{"kind":"check","id":"layout.PickPush.PickPushConstants","status":"PASS","packing":"push","cpp":"native/src/render/visbuf_renderer.cpp:73","slang":"native/shaders/pick.slang:6","cppBytes":16,"cppAlign":4,"shaderLiveBytes":16,"shaderBytes":16,"fields":"pickResultUav@0+4 cursorX@4+4 cursorY@8+4 pad@12+4"}
{"kind":"check","id":"layout.VisMeshPush.VisMeshPushConstants","status":"PASS","packing":"push","cpp":"native/src/render/visbuf_renderer.cpp:55","slang":"native/shaders/visbuf_mesh.slang:9","cppBytes":16,"cppAlign":4,"shaderLiveBytes":16,"shaderBytes":16,"fields":"drawMeshletsSrv@0+4 countersSrv@4+4 passIndex@8+4 pad@12+4"}
{"kind":"check","id":"layout.WboitCompositePush.WboitCompositePushConstants","status":"PASS","packing":"push","cpp":"native/src/render/visbuf_renderer.cpp:95","slang":"native/shaders/visbuf_shade.slang:456","cppBytes":16,"cppAlign":4,"shaderLiveBytes":16,"shaderBytes":16,"fields":"accumSrv@0+4 revealSrv@4+4 colorUav@8+4 pad@12+4"}
{"kind":"check","id":"layout.LineMeshPush.WorldLinePushConstants","status":"PASS","packing":"push","cpp":"native/src/render/visbuf_renderer.cpp:109","slang":"native/shaders/line_overlay.slang:13","cppBytes":16,"cppAlign":4,"shaderLiveBytes":16,"shaderBytes":16,"fields":"p0@0+4 p1@4+4 p2@8+4 p3@12+4"}
{"kind":"check","id":"layout.RmfPush.RmfPushConstants","status":"PASS","packing":"push","cpp":"native/src/render/gpu_spline_patch.cpp:13","slang":"native/shaders/spline_rmf_ribbon.slang:14","cppBytes":48,"cppAlign":4,"shaderLiveBytes":48,"shaderBytes":48,"fields":"cageVertsSrv@0+4 cageEdgesSrv@4+4 edgeTablesBuf@8+4 cellDefsSrv@12+4 cellPacketsBuf@16+4 aliasTasksSrv@20+4 aliasMetaSrv@24+4 outVerticesUav@28+4 edgeCount@32+4 cellCount@36+4 aliasCount@40+4 posScale@44+4"}
{"kind":"check","id":"layout.UiPush.UiPushConstants","status":"PASS","packing":"push","cpp":"native/src/ui/ui_renderer.cpp:10","slang":"native/shaders/ui_sdf.slang:15","cppBytes":20,"cppAlign":4,"shaderLiveBytes":20,"shaderBytes":32,"fields":"quadsSrv@0+4 atlasSrv@4+4 invWidth@8+4 invHeight@12+4 baseQuadIdx@16+4"}
{"kind":"check","id":"layout.DrawMeshlet.gpu-only-stride","status":"PASS","cpuRepresentation":"GPU-only record; C++ allocates/addresses stride, no C++ field struct exists","shader":"native/shaders/common.slang:103","stride":8,"descriptors":["native/src/render/visbuf_renderer.cpp:595","native/src/render/visbuf_renderer.cpp:596"],"fields":"instanceIdx@0+4 localMeshlet@4+4"}
{"kind":"check","id":"layout.LargeMeshItem.gpu-only-stride","status":"PASS","cpuRepresentation":"GPU-only record; C++ allocates/addresses stride, no C++ field struct exists","shader":"native/shaders/common.slang:109","stride":16,"descriptors":["native/src/render/visbuf_renderer.cpp:601","native/src/render/visbuf_renderer.cpp:602"],"fields":"instanceIdx@0+4 mlStart@4+4 mlCount@8+4 pad@12+4"}
{"kind":"check","id":"descriptors.structured-strides","status":"PASS","sites":15,"typedRecords":["DxrMeshDesc","GpuBvhNode","GpuBvhTri","GpuInstanceData","GpuMaterial","GpuMeshDesc","GpuMeshlet","GpuQuadSeg","GpuQuadVertHard","GpuQuadVertTopo","GpuSceneLight","GpuUiQuad","GpuVertex","PickResultCpu"],"verified":["GpuInstanceData@native/src/render/visbuf_renderer.cpp:768","GpuSceneLight@native/src/render/visbuf_renderer.cpp:658","PickResultCpu@native/src/render/visbuf_renderer.cpp:628","GpuMaterial@native/src/render/material_system.cpp:625","GpuMaterial@native/src/render/material_system.cpp:961","GpuUiQuad@native/src/ui/ui_renderer.cpp:60","GpuMeshDesc@native/src/render/visbuf_renderer.cpp:731","GpuVertex@native/src/render/visbuf_renderer.cpp:732","GpuMeshlet@native/src/render/visbuf_renderer.cpp:733","DxrMeshDesc@native/src/render/dxr_accel.cpp:180","GpuBvhNode@native/src/render/gpu_quad_patch.cpp:164","GpuBvhTri@native/src/render/gpu_quad_patch.cpp:165","GpuQuadVertTopo@native/src/render/gpu_quad_patch.cpp:173","GpuQuadVertHard@native/src/render/gpu_quad_patch.cpp:174","GpuQuadSeg@native/src/render/gpu_quad_patch.cpp:179"]}
{"kind":"check","id":"root-signature.global","status":"PASS","ref":"native/src/gpu/dx12_context.cpp:468","roots":[{"parameter":0,"kind":"b","number":0,"space":0,"dwords":16},{"parameter":1,"kind":"b","number":1,"space":0,"dwords":null}],"samplers":[{"index":0,"kind":"s","number":0,"space":0,"filter":"D3D12_FILTER_MIN_MAG_MIP_LINEAR","address":"D3D12_TEXTURE_ADDRESS_MODE_CLAMP"},{"index":1,"kind":"s","number":1,"space":0,"filter":"D3D12_FILTER_MIN_MAG_MIP_POINT","address":"D3D12_TEXTURE_ADDRESS_MODE_CLAMP"},{"index":2,"kind":"s","number":2,"space":0,"filter":"D3D12_FILTER_MIN_MAG_MIP_LINEAR","address":"D3D12_TEXTURE_ADDRESS_MODE_WRAP"},{"index":3,"kind":"s","number":3,"space":0,"filter":"D3D12_FILTER_MINIMUM_MIN_MAG_MIP_POINT","address":"D3D12_TEXTURE_ADDRESS_MODE_CLAMP"}],"directlyIndexed":true}
{"kind":"check","id":"bindings.common.slang","status":"PASS","bindings":["b1:space0","s0:space0","s1:space0","s2:space0","s3:space0"],"descriptorTables":0,"resources":"SM6.6 directly indexed heap"}
{"kind":"check","id":"bindings.cull_instances.slang","status":"PASS","bindings":["b0:space0","b1:space0","s0:space0","s1:space0","s2:space0","s3:space0"],"descriptorTables":0,"resources":"SM6.6 directly indexed heap"}
{"kind":"check","id":"bindings.dxr_pathtrace.slang","status":"PASS","bindings":["b0:space0","b1:space0","s0:space0","s1:space0","s2:space0","s3:space0"],"descriptorTables":0,"resources":"SM6.6 directly indexed heap"}
{"kind":"check","id":"bindings.dxr_resolve.slang","status":"PASS","bindings":["b0:space0","b1:space0","s0:space0","s1:space0","s2:space0","s3:space0"],"descriptorTables":0,"resources":"SM6.6 directly indexed heap"}
{"kind":"check","id":"bindings.dxr_tlas_build.slang","status":"PASS","bindings":["b0:space0","b1:space0","s0:space0","s1:space0","s2:space0","s3:space0"],"descriptorTables":0,"resources":"SM6.6 directly indexed heap"}
{"kind":"check","id":"bindings.hiz_build.slang","status":"PASS","bindings":["b0:space0","b1:space0","s0:space0","s1:space0","s2:space0","s3:space0"],"descriptorTables":0,"resources":"SM6.6 directly indexed heap"}
{"kind":"check","id":"bindings.line_overlay.slang","status":"PASS","bindings":["b0:space0","b1:space0","s0:space0","s1:space0","s2:space0","s3:space0"],"descriptorTables":0,"resources":"SM6.6 directly indexed heap"}
{"kind":"check","id":"bindings.marquee.slang","status":"PASS","bindings":["b0:space0","b1:space0","s0:space0","s1:space0","s2:space0","s3:space0"],"descriptorTables":0,"resources":"SM6.6 directly indexed heap"}
{"kind":"check","id":"bindings.pick.slang","status":"PASS","bindings":["b0:space0","b1:space0","s0:space0","s1:space0","s2:space0","s3:space0"],"descriptorTables":0,"resources":"SM6.6 directly indexed heap"}
{"kind":"check","id":"bindings.quad_patch_gpu.slang","status":"PASS","bindings":["b0:space0","b1:space0","s0:space0","s1:space0","s2:space0","s3:space0"],"descriptorTables":0,"resources":"SM6.6 directly indexed heap"}
{"kind":"check","id":"bindings.spline_rmf_ribbon.slang","status":"PASS","bindings":["b0:space0","b1:space0","s0:space0","s1:space0","s2:space0","s3:space0"],"descriptorTables":0,"resources":"SM6.6 directly indexed heap"}
{"kind":"check","id":"bindings.ui_sdf.slang","status":"PASS","bindings":["b0:space0","b1:space0","s0:space0","s1:space0","s2:space0","s3:space0"],"descriptorTables":0,"resources":"SM6.6 directly indexed heap"}
{"kind":"check","id":"bindings.visbuf_lighting.slang","status":"PASS","bindings":["b1:space0","s0:space0","s1:space0","s2:space0","s3:space0"],"descriptorTables":0,"resources":"SM6.6 directly indexed heap"}
{"kind":"check","id":"bindings.visbuf_mesh.slang","status":"PASS","bindings":["b0:space0","b1:space0","s0:space0","s1:space0","s2:space0","s3:space0"],"descriptorTables":0,"resources":"SM6.6 directly indexed heap"}
{"kind":"check","id":"bindings.visbuf_shade.slang","status":"PASS","bindings":["b0:space0","b1:space0","s0:space0","s1:space0","s2:space0","s3:space0"],"descriptorTables":0,"resources":"SM6.6 directly indexed heap"}
{"kind":"check","id":"uploads.dxr_pathtracer.cpp","status":"PASS","calls":4,"payloads":["PathTracePush","ResolvePush"],"rootParameter":0,"destinationDword":0}
{"kind":"check","id":"uploads.dxr_accel.cpp","status":"PASS","calls":1,"payloads":["TlasBuildPush"],"rootParameter":0,"destinationDword":0}
{"kind":"check","id":"uploads.gpu_quad_patch.cpp","status":"PASS","calls":3,"payloads":["QuadPatchPushConstants"],"rootParameter":0,"destinationDword":0}
{"kind":"check","id":"uploads.visbuf_renderer.cpp","status":"PASS","calls":21,"payloads":["CullPushConstants","HizPushConstants","LineMeshPushConstants","MarqueePushConstants","PickPushConstants","VisMeshPushConstants","WboitCompositePushConstants","WorldLinePushConstants"],"rootParameter":0,"destinationDword":0}
{"kind":"check","id":"uploads.gpu_spline_patch.cpp","status":"PASS","calls":4,"payloads":["RmfPushConstants"],"rootParameter":0,"destinationDword":0}
{"kind":"check","id":"uploads.ui_renderer.cpp","status":"PASS","calls":1,"payloads":["UiPushConstants"],"rootParameter":0,"destinationDword":0}
{"kind":"check","id":"uploads.frame-cbv","status":"PASS","cbvBindings":11,"frameAllocations":4,"rootParameter":1,"uploadAlignment":256}
{"kind":"check","id":"portable-core.header-hygiene","status":"PASS","modules":["core","scene","geometry","io","editor"],"files":71,"includes":556,"forbiddenIncludes":0,"conditionalIncludes":"checked even in inactive #if branches"}
{"kind":"check","id":"agility.exports-and-entrypoints","status":"PASS","version":621,"sdkPath":".\\D3D12\\","macro":"native/src/gpu/dx12_context.hpp:17","invocations":["native/src/app_frame/main.cpp:57","native/src/tests/main_tests.cpp:80"]}
{"kind":"check","id":"shaders.matrix-compile-convention","status":"PASS","source":"native/cmake/CompileSlang.cmake:16","layout":"column-major","target":"DXIL"}
{"kind":"check","id":"shaders.compile-load-inventory","status":"PASS","topLevelShaders":15,"runtimeEntries":33,"runtimeConsumers":["native/src/render/dxr_accel.cpp","native/src/render/dxr_pathtracer.cpp","native/src/render/gpu_quad_patch.cpp","native/src/render/gpu_spline_patch.cpp","native/src/render/visbuf_renderer.cpp","native/src/ui/ui_renderer.cpp"],"includeOnly":["common.slang","visbuf_lighting.slang"],"sharedDxil":["shared_pbr_eval","shared_curv_eval"],"sharedWgsl":["frame_pbr_shared","frame_curvature_shared"],"outputs":"cull_instances=cull_instances.slang:csCullInstances cull_large_meshlets=cull_instances.slang:csCullLargeMeshlets finalize_indirect=cull_instances.slang:csFinalizeIndirect visbuf_ms=visbuf_mesh.slang:msMeshletEmit visbuf_ps=visbuf_mesh.slang:psVisBuf visbuf_ms_filtered=visbuf_mesh.slang:msMeshletEmitFiltered visbuf_ps_filtered=visbuf_mesh.slang:psVisBufFiltered visbuf_ps_cutout=visbuf_mesh.slang:psVisBufCutout visbuf_ps_wboit=visbuf_mesh.slang:psVisBufWboit hiz_mip0=hiz_build.slang:csHizMip0 hiz_downsample=hiz_build.slang:csHizDownsample visbuf_shade=visbuf_shade.slang:csVisBufShade visbuf_wboit_composite=visbuf_shade.slang:csWboitComposite line_mesh_ms=line_overlay.slang:msMeshEdgeLines line_mesh_ps=line_overlay.slang:psMeshEdgeLines line_world_vs=line_overlay.slang:vsWorldLines line_world_ps=line_overlay.slang:psWorldLines pick=pick.slang:csPick marquee_clear=marquee.slang:csMarqueeClear marquee_select=marquee.slang:csMarqueeSelect ui_vs=ui_sdf.slang:vsUiQuad ui_ps=ui_sdf.slang:psUiQuad rmf_prep_edges=spline_rmf_ribbon.slang:csPrepEdges rmf_prep_cells=spline_rmf_ribbon.slang:csPrepCells rmf_eval_aliases=spline_rmf_ribbon.slang:csEvalAliases rmf_organic_eval=spline_rmf_ribbon.slang:csOrganicEval quad_patch_relax=quad_patch_gpu.slang:csQuadRelax quad_patch_bezier=quad_patch_gpu.slang:csQuadBezierFit quad_patch_g1=quad_patch_gpu.slang:csQuadG1Align dxr_tlas_build=dxr_tlas_build.slang:csBuildTlasInstances dxr_pathtrace=dxr_pathtrace.slang:csDxrPathTrace dxr_atrous=dxr_resolve.slang:csPtAtrousDenoise dxr_resolve=dxr_resolve.slang:csPtResolveOverlay"}
{"kind":"summary","checks":61,"passed":61,"failed":0,"status":"PASS","limitations":["Source parser, not MSVC/Slang reflection or PSO creation","No Windows, DX12, GPU, input, image or timing qualification","Unknown ABI/binding syntax is a failure, never an implicit pass"]}
```

### Mutation run

Command: `node tests/pro-shader-layout-contract.mjs --mutation-test`

Exit status: **0**. The unchanged normal check records are omitted here; these are the exact additional witness records and final summary. Every altered source existed only in memory.

```jsonl
{"kind":"check","id":"mutation.same-size field reorder","status":"PASS","rejectedBy":"layout.GpuInstanceData.GpuInstanceData"}
{"kind":"check","id":"mutation.same-size scalar type","status":"PASS","rejectedBy":"layout.GpuVertex.GpuVertex"}
{"kind":"check","id":"mutation.cbuffer vector to array","status":"PASS","rejectedBy":"layout.FrameConstants.GpuFrameConstants"}
{"kind":"check","id":"mutation.field matrix major override","status":"PASS","rejectedBy":"layout.FrameConstants.GpuFrameConstants"}
{"kind":"check","id":"mutation.C++ struct tail alignment","status":"PASS","rejectedBy":"layout.GpuMeshDesc.GpuMeshDesc"}
{"kind":"check","id":"mutation.GPU-only descriptor stride","status":"PASS","rejectedBy":"layout.DrawMeshlet.gpu-only-stride"}
{"kind":"check","id":"mutation.instance descriptor stride","status":"PASS","rejectedBy":"descriptors.structured-strides"}
{"kind":"check","id":"mutation.UI descriptor stride","status":"PASS","rejectedBy":"descriptors.structured-strides"}
{"kind":"check","id":"mutation.root capacity","status":"PASS","rejectedBy":"root-signature.global"}
{"kind":"check","id":"mutation.register space","status":"PASS","rejectedBy":"bindings.pick.slang"}
{"kind":"check","id":"mutation.uncovered SRV","status":"PASS","rejectedBy":"bindings.pick.slang"}
{"kind":"check","id":"mutation.uncovered UAV","status":"PASS","rejectedBy":"bindings.pick.slang"}
{"kind":"check","id":"mutation.unverified live push type","status":"PASS","rejectedBy":"bindings.pick.slang"}
{"kind":"check","id":"mutation.sampler register","status":"PASS","rejectedBy":"bindings.common.slang"}
{"kind":"check","id":"mutation.removed direct-heap flag","status":"PASS","rejectedBy":"root-signature.global"}
{"kind":"check","id":"mutation.truncated UI root upload","status":"PASS","rejectedBy":"uploads.ui_renderer.cpp"}
{"kind":"check","id":"mutation.wrong frame CBV parameter","status":"PASS","rejectedBy":"uploads.frame-cbv"}
{"kind":"check","id":"mutation.Windows include under #if","status":"PASS","rejectedBy":"portable-core.header-hygiene"}
{"kind":"check","id":"mutation.relative module boundary","status":"PASS","rejectedBy":"portable-core.header-hygiene"}
{"kind":"check","id":"mutation.Agility version","status":"PASS","rejectedBy":"agility.exports-and-entrypoints"}
{"kind":"check","id":"mutation.missing executable export","status":"PASS","rejectedBy":"agility.exports-and-entrypoints"}
{"kind":"check","id":"mutation.missing shader entry","status":"PASS","rejectedBy":"shaders.compile-load-inventory"}
{"kind":"check","id":"mutation.unbuilt loader name","status":"PASS","rejectedBy":"shaders.compile-load-inventory"}
{"kind":"check","id":"mutation.matrix convention","status":"PASS","rejectedBy":"shaders.matrix-compile-convention"}
{"kind":"summary","checks":85,"passed":85,"failed":0,"status":"PASS","limitations":["Source parser, not MSVC/Slang reflection or PSO creation","No Windows, DX12, GPU, input, image or timing qualification","Unknown ABI/binding syntax is a failure, never an implicit pass"]}
```

### Scope enforcement

During the initial audit phase, an attempted upstream `git fetch` was rejected by automatic approval review because it would mutate existing `.git` metadata outside the two-file scope. That phase performed no commit, push, or source replacement; this report and its results remain pinned to the audited revision. The user subsequently authorized fetching, committing only these two deliverables, and pushing them to `origin/main` (or a unique `pro/` branch if direct push is unavailable). That publication authorization does not change the original audit evidence or its provenance.
