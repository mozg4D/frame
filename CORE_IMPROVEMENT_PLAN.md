# Frame Core Improvement Plan (`index.html` + `frame-sw.js` + `wasm/` + `native/`)

## Agent Execution Protocol (READ FIRST)

Trigger phrases from user: **"продолжай"**, **"продолжай план"**, **"continue"**.

When triggered in a fresh chat:
1. Check `git status --short` and `git log -n 3 --oneline` to confirm a clean baseline. If unrelated uncommitted edits exist, ask before overwriting them.
2. Locate the **first unchecked (`[ ]`) Wave** below. Execute that Wave (and optionally the next Wave **only** if context and verification time remain comfortable; never leave a half-applied Wave uncommitted).
3. Mandatory architectural constraints:
   - **Core only — do NOT modify `plugins/`** (except running default `core + Atomic` verification gates when required).
   - **Preserve single-file `index.html` architecture:** never split `index.html` into external `.js` files or cross `<script>` boundaries (`node tools/index-map.mjs`). Keep `<meta name="frame-version">` and `frame-sw.js` `VERSION` in sync (`node tests/syntax.mjs`).
   - **Preserve WASM-clean C++ boundaries:** zero `<windows.h>` or `<d3d12.h>` includes inside `native/src/{core,scene,geometry,io,editor}/`.
   - **Preserve public contracts:** `window.frameAI`, `window.frameCore`, binary `HASH` v1 format, `GPUBuffer` + `PagedTexture` backends, HTML Player, and Web ↔ Native (`Frame.exe` / `wasm/frame-core.wasm`) parity.
4. Run the **Verification** commands listed for each completed Wave (hardware WebGPU / DX12 at DPR 1; never count skipped GPU checks as pass).
5. Upon passing verification:
   - Mark the completed Wave `[x]` in `CORE_IMPROVEMENT_PLAN.md` and append a brief 1–3 line summary of what changed and verified test counts.
   - Refresh `AGENTS.md` line landmarks via `node tools/index-map.mjs` whenever `index.html` line numbers shift significantly.
   - Commit and push to `origin/main` (`git push origin main`, verifying remote HEAD).
   - If unchecked Waves remain, tell the user concisely what was completed and ask them to open a new chat and type **`продолжай`** (on the final Wave, remove `CORE_IMPROVEMENT_PLAN.md` and the temporary `AGENTS.md` banner before the final commit).

---

## Waves Checklist

### [x] Wave 1 — WebGPU Render Loop, `FramePathTracer` BLAS Refit Integrity, `FastPatch` Auto-LOD Sync & Undo Metadata Leak (`index.html`)
**Goal:** Fix per-frame multi-MB string churn in `renderFrameNow`, GPU BLAS refit cache poisoning and `refitBuffers` VRAM leaks in `FramePathTracer`, `faceBase` collisions and stale replica/pick bindings on `FastPatch` Auto-LOD switches, and metadata byte leaks on Undo eviction.
- **Completed Summary:** Replaced per-frame `scene.meshes.map(...).join(':')` allocations in `renderFrameNow` with an `O(1)` epoch-invalidated rolling numeric digest (`meshSurfaceDigest`), tracking `visibilityChanged`/`visibilityEpoch` in `syncReplicas` and `scene.deformRevision` across in-place mesh mutations; fixed `FramePathTracer` GPU BLAS refit stale-CPU repack/emissive desync (`cpuArraysStale`, `occMayBeEmissive`) and `refitBuffers` VRAM leaks (`FinalizationRegistry`, `releaseGeometryBuffer`, `releaseSceneState`); synchronized `FastPatch` Auto-LOD across visible replicas, `replicaFlags`, `faceBase`/`publishTopology`, `pickPool`/`vertexSnap`, and async `replicaPending` drains in `diagnostics.{frame,pixels}`; and fixed `releaseMetadataAction(old)` in `undoObjectCopy` + `pickPool`/`vertexSnap` cleanup in `disposeMesh`. Verified across 7 CPU suites (1,768 checks) and 4 hardware WebGPU browser suites (4,757 checks) — 6,525 checks passed, 0 failures.
- **Actions:**
  1. **`renderFrameNow` `O(1)` surface revision key (`index.html` ~L64770, ~L64970, ~L74180):**
     - Eliminate `[..., ...scene.meshes.map(m => (m.version || 0) + ',' + (m.frameVisible !== false))].join(':')` per-frame array-spread and multi-MB string allocation in `renderFrameNow` (both PathTracer overlay and Solid/Wire paths). Replace with a zero-allocation cached numeric mesh-surface digest invalidated on `poseEpoch`, `geometryPoseEpoch`, `visibilityEpoch`, `scene.topologyRevision`, `scene.deformRevision`, and `scene.meshes.length`.
     - Ensure `syncReplicas` tracks `visibilityChanged` when hiding consumed raw sources and increments `visibilityEpoch++` whenever `changed || visibilityChanged`.
  2. **`FramePathTracer` GPU BLAS refit cache integrity & VRAM cleanup (`index.html` ~L22765–23110, ~L23675, ~L52795, ~L52830, ~L68880):**
     - Mark GPU-refitted BLAS entries (`cpuArraysStale = true`) so subsequent full-buffer repacks (`canGpuRefit === false`) re-read fresh GPU geometry instead of overwriting `blasBuf`/`triGeomBuf` with stale pre-deformation CPU arrays.
     - Prevent stale CPU `triGeom` mismatches on emissive meshes (`occMayBeEmissive`) during deformation or when a previously GPU-refitted mesh becomes emissive on a material edit.
     - Fix `this.refitBuffers` VRAM leak across topology edits and scene resets via `releaseGeometryBuffer(posBuf)`, `FinalizationRegistry` cleanup, and `releaseSceneState()` in `disposeScene`.
  3. **`FastPatch` Auto-LOD `faceBase`, replica, `replicaFlags` & `pickPool` synchronization (`index.html` ~L64754, ~L64965, ~L74006, ~L82037, ~L82815, ~L82901, ~L82987):**
     - Fold visible replica (`Instance`/`Cloner`/`Symmetry`) screen-space projection metrics into `updateFastPatchLODs` in `O(N)`.
     - On `bindFastPatchLodToMesh` LOD changes: grow `replicaFlags` when `vertexCount` increases, evict stale `pickPool`/`vertexSnap` entries, invalidate `geometryBundles`/`orderedReplicas`/`surfaceScene`, sync dependent replicas (`syncReplicas`), recompute `faceBase`/`drawIds`/`connected.range` (`publishTopology`) when `triangleCount` changes, and refresh `orderedDraw` in `renderFrameNow` after `updateFastPatchLODs`.
  4. **History & mesh-disposal resource hygiene (`index.html` ~L52795, ~L67593):**
     - Call `releaseMetadataAction(old)` when `undoObjectCopy` shifts records with `metadataBytes` out of `undoRAM`.
     - Clean up `renderer.pickPool` and `renderer.vertexSnap.params` entries in `disposeMesh`.
- **Verification:** `node tests/syntax.mjs`, `npm run test:camera-output`, `npm run test:spline-surfaces`, `npm run test:replicas`, `npm run test:materials-uv`.

---

### [x] Wave 2 — Web Authoring Large-Scene Scalability, 60 FPS Animation/UI Efficiency, `FrameFileSources` Polling & SW/Program Hardening (`index.html`, `frame-sw.js`)
**Goal:** Eliminate `O(N²)` scene-load array shifts, `O(N)` lookup-table rebuilds on misses, redundant full-scene HASH passes on UI `commit()`, 60 FPS full-scene scans/DOM teardowns, infinite 1.5s HTTP re-download loops, and main-realm module leaks / SW shell cache tampering risks.
- **Completed Summary:** Enabled `O(N)` `append` + single `nodes.reverse()` for all restored scene object types in `frame-engine-scene` when no plugin `created` hook is active; added zero-allocation `stale(list)` miss validation and `null`/`undefined` short-circuiting in `createFrameNodeLookup`; indexed `nativeFrames` by `hash` in `checkpoint()` and skipped redundant `FrameHash.snapshot(old)` re-encoding when `preserveCameraFrames` and timeline restore flags are unchanged; replaced recursive `visible(n)` in `frameSyncEngineVisibility()` with an iterative memoized `O(N)` cycle-safe pass; cached active Morph `Solve` and `FrameSplinePhysics` owners across `(FrameAuthorData.epoch, generation, nodes)` at 60 FPS, updated numeric attribute `<input>`s in-place via `_sync()` during active playback without `innerHTML` teardown, and pre-resolved multi-selection nodes once in `renderAttributes()`; throttled unvalidated (`null`-header) HTTP polling in `FrameFileSources.poll()` to `30s` / explicit `force`; cleared `main` realm `modules` (`moduleBytes = 0`) on `newDocument`/`dispose` in `createSceneProgramRuntime`; and hardened `frame-sw.js` with `readCachedShell` `VERSION` verification and `<base href>` attribute escaping (plus fixed pooled browser-runner isolation bugs in `tests/test-policy.mjs`, `tests/file-io-browser.mjs`, and `tests/animation-morph-browser.mjs`). Verified across 11 CPU suites (2,010 checks) and 5 hardware WebGPU browser suites (4,170 checks) — 6,180 checks passed, 0 failures.
- **Actions:**
  1. **`O(N)` scene load & `O(1)` lookup misses (`index.html` ~L29894, ~L40233):**
     - Allow `append` + single `nodes.reverse()` for all restored object types in `frame-engine-scene` whenever no plugin `created` hook is active (eliminating `200k` `nodes.unshift` `O(N²)` shifts on real mesh scenes).
     - Short-circuit `value == null` for all fields in `createFrameNodeLookup` and avoid rebuilding `byId`/`byHash`/`slots` across all `N` nodes on missing-key lookups when `list`, `count`, and node/hash mutation epoch are unchanged.
  2. **Lean UI `checkpoint()` & memoized iterative `frameSyncEngineVisibility()` (`index.html` ~L33465, ~L40304):**
     - Index `nativeFrames` by `hash` in `checkpoint()` (replacing `O(C × N)` `.some`/`.find` scans) and re-encode `before` only when `preserveCameraFrames.length > 0` or timeline restore flags actually changed.
     - Replace unmemoized recursive `visible(n)` in `frameSyncEngineVisibility()` with a stack-safe memoized pass (`O(N)` total, zero deep-hierarchy stack overflow).
  3. **60 FPS timeline playback & multi-select `renderAttributes()` (`index.html` ~L25373, ~L25550, ~L34824, ~L43606):**
     - Track/cache active `Solve`-mode Morph owners and active `FrameSplinePhysics` owners instead of linearly scanning all `nodes` twice on every 60 FPS animation frame.
     - Update bound numeric inputs in-place during active timeline playback when attribute layout hasn't changed instead of destroying `content.innerHTML` 60 times/sec; pre-resolve `selected` nodes once per `renderAttributes()`/`frameBindAnimationUI()` (`O(Fields + K)` instead of `O(Fields × K)`).
  4. **`FrameFileSources.poll()` validator fallback + `FrameScenePrograms` main-realm cleanup + `frame-sw.js` / popup hardening (`index.html` ~L951, ~L23925, ~L27641, ~L32546–33000, ~L38909–39148, `frame-sw.js`):**
     - Stop `FrameFileSources.poll()` from re-downloading and SHA-256 hashing `cache: 'no-store'` URL assets every 1.5s when `HEAD` omits `ETag`/`Last-Modified`.
     - Clear `main` realm `modules` cache (`moduleBytes = 0`) on `newDocument` replacement in `createSceneProgramRuntime` and prune unreachable `JOB_LIMIT` handlers.
     - Verify `VERSION` marker before serving cached `SHELL` in `frame-sw.js`, escape `<base href>` attribute characters, tighten HTML Player `<meta>` CSP (`form-action 'none'`), and harden popup helper extraction boundaries while keeping `tests/documentation-source.mjs` & `tests/popup-packaging.mjs` green.
- **Verification:** `node tests/syntax.mjs`, `npm run test:scene-control`, `npm run test:documentation`, `npm run test:html-player`, `npm run test:file-io`, `npm run test:animation-morph`.

---

### [x] Wave 3 — Web Geometry Kernels (`FramePolygonKernel`, `transferMeshUVToPatch`, `frame-boolean-worker`) & 60 FPS WASM Arena (`index.html`)
**Goal:** Remove boxed JS array explosions and `O(N²)`/`O(M³)` geometry stalls in Web modeling/UV/Boolean kernels and eliminate 18-per-frame WASM heap allocations in 60 FPS spline physics.
- **Completed Summary:** Rewrote `FramePolygonKernel` around unboxed TypedArrays, numeric edge keys, open-addressed typed edge tables + CSR adjacency, lazy AABB BVH overlap queries in `fits()`, and witness-cached min-heap ear-clipping in `triangulate()`; accelerated `transferMeshUVToPatch` via a reusable flat AABB BVH nearest-triangle Voronoi sampler (`createMeshUVSampler`) with exact-hit early exit and zero per-triangle array allocations; replaced `.toFixed(7)` string welding in `polygonCreaseData` with `diag`-scaled 8-cell numeric spatial hashing, scaled `pointInPoly` area/linear tolerances (`scale * scale * 1e-13`), replaced `O(M²)` restart-from-zero collinear stripping with an `O(M)` doubly-linked pass, and accelerated PSLG `earClipSimpleOuter`, 2D-grid `insertPoint`, and triangle-tunnel `insertConstraint`; and replaced the 18 per-frame `frame_wasm_alloc`/`free` calls in `FrameWasmCore.splinePhysicsStep` with an 8-byte-aligned growable WASM scratch arena + `Uint8Array.fromBase64` / preallocated base64 decoding in `FrameUnite.kernel()` and `loadFont()`. Verified across 7 CPU/WASM suites (1,724 checks) and 5 hardware WebGPU browser suites (4,252 checks) — 5,976 checks passed, 0 failures.
- **Actions:**
  1. **`FramePolygonKernel` TypedArray + spatial acceleration (`index.html` ~L85264–85860):**
     - Replace full-mesh `Array.from(d.vertices|indices|uv)` boxing and `"min:max"` string edge keys with typed buffers + numeric edge keys; accelerate `fits()` triangle-overlap tests with AABB/spatial bucketing instead of full-mesh linear scans; harden `triangulate(loop)` ear-clipping against `O(M³)` stalls.
  2. **Fast `transferMeshUVToPatch` (`index.html` ~L41404–41463):**
     - Add spatial grid / AABB BVH acceleration, exact-hit early exit, and zero per-triangle array allocations so converting dense UV meshes to patches does not freeze the main thread.
  3. **`frame-boolean-worker` scale-invariant welding & PSLG triangulation speedup (`index.html` ~L14751–14785, ~L16441–16625):**
     - Replace scale-blind `.toFixed(7)` string concatenation in `polygonCreaseData` with `diag`-scaled numeric spatial hashing.
     - Scale `pointInPoly` tolerance (`scale * scale * 1e-13`), remove `O(M²)` restart-from-zero collinear vertex stripping, and accelerate PSLG `insertPoint` / `insertConstraint` lookups.
  4. **Zero-alloc `FrameWasmCore.splinePhysicsStep` arena & fast base64 WASM decode (`index.html` ~L50631–50678, ~L50902):**
     - Replace the 18 per-frame `frame_wasm_alloc`/`free` calls in `splinePhysicsStep` with a reusable growable WASM scratch slab, and replace closure-per-byte `Uint8Array.from(atob(...), ...)` in `FrameUnite.kernel()` with a tight preallocated loop.
- **Verification:** `node tests/syntax.mjs`, `npm run test:polygon-tools`, `npm run test:boolean-unite`, `npm run test:spline-surfaces`, `npm run test:animation-morph`, `npm run test:wasm:accel`.

---

### [x] Wave 4 — Native DX12 Multi-Queue Fences, Frame-Deferred Retirement, Isolated Pick Commands & Sub-Range Mesh Updates (`native/src/gpu/`, `native/src/render/`, `native/src/app_frame/`)
**Goal:** Fix cross-queue DX12 synchronization hazards, frame-deferred resource retirement, slot-0 command-allocator hijacking on pick/marquee, hard 64 MiB upload aborts, and full-scene mega-buffer rebuild stalls on patch/deformation updates.
- **Completed Summary:** Added Direct/Compute/Copy queue fences + full 3-queue `Dx12Context::waitIdle()`, a thread-safe fence-tracked deferred retirement queue (`deferredRetireQueue_`) for buffers, textures, and bindless/RTV/DSV descriptor slots, and GPU-side `DirectQueue <-> ComputeQueue` fence `Wait`s + lazy static-to-updatable BLAS promotion in `DxrAccelManager::refitBlasOnComputeQueue`; isolated `pickPixelSync`, `marqueeSelectSync`, and `readbackColorRgbaSync` onto a dedicated utility command allocator/list/ring (preserving slot-0 uploads and `GpuProfiler` queries) and added chained `OverflowUploadPage`s in `allocFrameUpload` (`> 64 MiB` without `std::abort()`); and added pooled `StagedCopySlot` non-blocking sub-range buffer copies (`queueBufferUpload`/`queueGpuBufferCopy`), `updateMeshletVerticesAndBoundsInPlace`, pooled `Dx12SplinePatchGenerator` readback staging, and topology-preserving in-place `MegaVertices`/`MegaMeshlets` + DXR BLAS refit updates across interactive CAD/SplinePatch/component drags in `main.cpp`. Verified on DX12 Ultimate / DXR 1.1 hardware via `frame_tests.exe` (47 suites, 743,702 assertions passed, 0 failures, 0 skipped/blocked, including 45 new Wave 4 hardware checks) and `node tests/web-sync-contract.mjs` (4/4 checks passed).
- **Actions:**
  1. **Cross-queue fences & frame-deferred deletion (`dx12_context.{hpp,cpp}`, `dxr_accel.cpp`):**
     - Drain `directQueue_`, `computeQueue_`, and `copyQueue_` in `Dx12Context::waitIdle()`.
     - Add a fence-tracked deferred deletion queue (`kFramesInFlight`) for buffers, textures, and recycled bindless descriptor indices.
     - Add GPU `ID3D12CommandQueue::Wait` synchronization between `DirectQueue` and `ComputeQueue` around in-place DXR BLAS refits.
  2. **Dedicated utility command list & overflow-safe frame uploads (`visbuf_renderer.cpp`, `dx12_context.{hpp,cpp}`):**
     - Execute `pickPixelSync`, `marqueeSelectSync`, and `readbackColorRgbaSync` on a dedicated utility command allocator/list instead of calling `beginFrameCommands(0)` (preserving slot-0 upload ring state and `GpuProfiler` queries).
     - Support chained overflow upload pages in `allocFrameUpload` instead of `std::abort()` above `64 MiB`.
  3. **Zero-stall `updateMeshVerticesInPlace` & pooled/in-place `Dx12SplinePatchGenerator` updates (`visbuf_renderer.{hpp,cpp}`, `gpu_spline_patch.{hpp,cpp}`, `main.cpp`):**
     - Batch/ring-stage vertex/meshlet updates without 2–3 synchronous `waitIdle()` calls per deformed mesh.
     - Pool `Dx12SplinePatchGenerator` readback buffers and use in-place sub-range `MegaVertices` + updatable DXR BLAS refit whenever patch alias/triangle topology matches during interactive edits (avoiding full-scene 6-mega-buffer teardown on every drag frame).
- **Verification:** `cmd /c "native\build.cmd RelWithDebInfo"`, `native\build\RelWithDebInfo\frame_tests.exe`, `node tests/web-sync-contract.mjs`.

---

### [x] Wave 5 — Native `SceneAssets` GC, Exact `256 MiB` Undo Cap, Reentrant `JobSystem` & Geometry/STEP B-Rep Fixes (`native/src/{core,scene,geometry,io,app_frame}/`)
**Goal:** Reclaim dead meshes/BLASes across edits, enforce true `256 MiB` Undo memory accounting, eliminate `JobSystem` deadlocks and per-frame raw OS thread churn, and fix geometry/STEP B-Rep corruption.
- **Completed Summary:** Implemented live + Undo/Redo history mesh-slot tracking (`collectLiveMeshSlots`, `collectReferencedMeshSlots`, `HistoryCustomOp::meshLeases`, `reclaimUnreferencedMeshes`), `SceneAssets::collectGarbage` free-slot reuse, non-live slot skipping in `VisBufRenderer::uploadMeshes`, and immediate fence-deferred dead-BLAS pruning in `DxrAccelManager::pruneDeadBlases` / `DxrPathTracer::pruneDeadMeshes` + `FileInstanceManager::pruneDeadMeshSlots`; compacted `HistoryEntityMetaOp` with `std::variant` (`< 1 KiB`) and accounted for full `CanonicalMesh`, `ComponentSelection`, `MorphTag`, `SplinePhysicsTag`, `MaterialFaceTag`, `CurvatureTag`, `QuadPatchTag`, and `AuthorEnvelope` heap capacities under the `256 MiB` Undo cap; made `JobSystem::parallelFor` reentrant and contention-safe (`JobSystem::shared()`), replaced raw `std::thread` spawning in `mesh_boolean.cpp` and `mesh_unite.cpp`, preserved `input.meshA->creaseAngleDeg`, spatial-indexed `findCollinearSplit` (point-AABB BVH) and `MorphTag::adaptPolygonReference` (1-to-1 alias-safe 3D spatial hash grid), added 27-neighbor cell probing in `LogicalMeshTopology::build`, remapped `MaterialFaceTag::faceIndices` in `autoWeldSingleVertex`, and stamped monotonic `QuadPatchGpuBvh::generationId` keys; and fixed `step_io.cpp` relative Bezier handle world transforms + `EntityKind::SplinePatch` child-cage resolution on NURBS export, `MAPPED_ITEM` / `ITEM_DEFINED_TRANSFORMATION` assembly instancing (retaining `DRAUGHTING_MODEL` rejection), `FACE_BOUND` UV-domain trimming across conical/spherical/toroidal/NURBS surfaces, and non-overlapping scale-invariant `triangulatePlanarFace` ear clipping. Verified via `frame_tests.exe` on DX12 Ultimate / DXR 1.1 hardware (49 suites, 743,755 assertions passed, 0 failures, 0 skipped/blocked, including 53 new Wave 5 checks), `native\build-wasm.cmd`, `npm run test:wasm` (`shipped` + `wasm-balanced`), `npm run test:wasm:matrix` (230/230), and `npm run test:wasm:accel` (13/13).
- **Actions:**
  1. **`SceneAssets` slot reclamation & dead-BLAS pruning (`main.cpp`, `scene_store.{hpp,cpp}`, `visbuf_renderer.cpp`, `dxr_accel.cpp`):**
     - Track live + history-referenced mesh slots in `SceneAssets` with free-list reuse / dead-slot skipping so deleted entities and regenerated CAD/Boolean/Unite meshes do not leak RAM, VRAM mega-buffers, and DXR BLASes across a session.
  2. **Exact `256 MiB` Undo RAM accounting & `std::variant` `HistoryEntityMetaOp` (`scene_store.{hpp,cpp}`, `main.cpp`):**
     - Account for full `CanonicalMesh` buffers (`normals`, `uvs`, `vertexEdgeFlags`, `vertexSoftWeights`, `tri*` arrays, selections, and captured `MorphTag`s) in `commitMeshMutationWithUndo`.
     - Include `morphHeapBytes`, `physicsHeapBytes`, `materialTags`, `curvatureTags`, and `authorEnvelope` in `snapshotHeapBytes(const EntitySnapshot&)`, and compact `HistoryEntityMetaOp` with `std::variant`.
  3. **Reentrant `JobSystem`, zero raw-thread churn & mesh/morph algorithm fixes (`job_system.{hpp,cpp}`, `mesh_boolean.cpp`, `mesh_unite.cpp`, `morph_physics.cpp`, `mesh_edit.cpp`, `gpu_quad_patch.cpp`):**
     - Make `JobSystem::parallelFor` reentrant/concurrent-safe (inline fallback when nested or contended) and replace per-call `std::thread` spawning in `mesh_boolean.cpp` and `mesh_unite.cpp` with `JobSystem`.
     - Preserve `input.meshA->creaseAngleDeg` in `mesh_boolean.cpp` (lines `1380, 1487`); spatial-index `MorphTag::adaptPolygonReference` and `findCollinearSplit`; probe 27 neighbor cells in `LogicalMeshTopology::build`; remap `MaterialFaceTag::faceIndices` in `autoWeldSingleVertex`; replace raw pointer-ABA BVH cache key in `Dx12QuadPatchSolver` with a monotonic generation ID.
  4. **`step_io.cpp` B-Rep export/import fixes (`native/src/io/step_io.cpp`):**
     - Fix relative Bezier handle world transform (`cage.vertices[s.a].pos + s.ha`, `cage.vertices[s.b].pos + s.hb`) and resolve child spline cages for `EntityKind::SplinePatch` generators on STEP NURBS export.
     - Support `MAPPED_ITEM` assembly instancing, bound analytic/NURBS surface UV domains by `FACE_BOUND` trim loops on import, and prevent overlapping fallback triangles in `triangulatePlanarFace`.
- **Verification:** `cmd /c "native\build.cmd RelWithDebInfo"`, `native\build\RelWithDebInfo\frame_tests.exe`, `cmd /c "native\build-wasm.cmd"`, `npm run test:wasm`, `npm run test:wasm:matrix`, `npm run test:wasm:accel`.

---

### [ ] Wave 6 — Native UI/Host Fixes (`SceneControlHost`, `DirectWriteTextAtlas`, `Mp4VideoWriter`), C++ God-File Split & Final Binary Sync (`native/src/**`, `Frame.exe`, `wasm/frame-core.wasm`)
**Goal:** Fix native WebView2 host threading/truncation/JSON bugs, mid-frame glyph atlas wipes, video writer bugs, split 10k–15k line C++ God-files into clean modules, rebuild shipped artifacts, and finalize the roadmap.
- **Actions:**
  1. **`SceneControlHost` safety & fidelity (`scene_control_host.cpp`):**
     - Decouple cross-thread `ownerHwnd` parenting to eliminate Win32 synchronous `SendMessage` deadlock risk during main-thread GPU waits; isolate multi-instance WebView2 temp/shell state.
     - Remove the silent `2,048`-object cap in `syncDocument`, report exact canonical subtypes (`sphere`, `cylinder`, `bolt`, `text`, `gear`, `human`, `point`, etc.) in `entityKindToCanonicalType`, and fix UTF-16 surrogate pair decoding + locale-independent float parsing in `parseSimpleJson`.
  2. **`DirectWriteTextAtlas`, `UiRenderer` & `Mp4VideoWriter` fixes (`text_atlas.cpp`, `ui_renderer.{hpp,cpp}`, `mp4_video_writer.cpp`):**
     - Prevent mid-frame `cpuAtlas_` wipes from corrupting already-queued text quads (grow/page atlas or flush before reset) and allow `UiRenderer` quad capacity to grow dynamically beyond `24,576`.
     - Fix `Mp4VideoWriter` odd-dimension padding/crop, MTA thread isolation for `IMFSinkWriter`, and AVI `idx1` seek chunk + 16-bit header bounds.
  3. **Modularize C++ God-files & sync standalone artifacts (`main.cpp`, `editor_ui.cpp`, `frame_ai_tools.cpp`, `scene_store.cpp`, `CMakeLists.txt`, `Frame.exe`, `wasm/frame-core.wasm`):**
     - Split `main.cpp` (~14.8k lines), `editor_ui.cpp` (~12.9k lines), `frame_ai_tools.cpp` (~10.4k lines), and `scene_store.cpp` (~9.9k lines) into focused translation units while maintaining 0 Win32/DX12 includes in WASM-clean targets.
     - Rebuild `wasm/frame-core.wasm` and standalone `Frame.exe` (`ReleaseStandalone`), run Web + Native shared verification, and delete `CORE_IMPROVEMENT_PLAN.md` + the temporary `AGENTS.md` trigger note.
- **Verification:** `cmd /c "native\build.cmd RelWithDebInfo"`, `native\build\RelWithDebInfo\frame_tests.exe`, `cmd /c "native\build-wasm.cmd"`, `node tests/web-sync-contract.mjs`, `npm run test:native:shared`, `npm run test:web:shared`, `node tests/syntax.mjs`.
