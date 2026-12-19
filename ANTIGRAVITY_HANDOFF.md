# Frame handoff for Antigravity

Continue implementation in this repository. The user wants to test Frame in the PWA and trust the same project in the Windows EXE. **Treat the working PWA as the behavioral reference.** Maximize the code compiled from one source into WASM and native C++. Minimize handwritten JavaScript and remove arbitrary limits, especially in Cloner. Start with the surface sampler below, deliver a tested change, then continue through the remaining work. A plan alone is insufficient.

Speak Russian with the user. Keep code, UI, docs and fixtures in English. Explain any tradeoff that threatens fidelity, latency or memory. Preserve the existing UI. Do not take over the user's mouse, keyboard or foreground window.

## Start here

Open the repository root, currently `C:\frame`. Older absolute paths in native documentation refer to a different checkout. Read `AGENTS.md`, `native/AGENTS.md`, the newest entries in `native/WEB_SYNC.md`, relevant portions of `native/ROADMAP.md` and applicable plugin contracts. The user's unification task takes priority over historical roadmap items.

```powershell
git status --short --branch
git fetch origin main
git log -5 --oneline --decorate
git log --left-right --oneline HEAD...origin/main
node tools/index-map.mjs
npm run test:pair -- --artifacts-only
```

Use the latest compatible work on `origin/main`. If behind with a clean tree, fast-forward. Preserve local changes and inspect divergence before integrating. Leave unrelated `outputs/`, loose STL files and `tests/scenes/model_05_color.obj` alone. Keep this file as a handoff, not a reason to reset to the historical build.

## Repair the test baseline first

The [portable CI run for de6febb](https://github.com/mozg4D/frame/actions/runs/50547173764) passed artifact verification and the clean native build, then failed two groups. Check the latest run before assuming these are still open.

- `web-cpu.performance-cpu` reported `replicaVisibilityWork` with `FrameWasmCore is not defined` and `scopedReplicaSync` with `countsBefore>0` false. Reproduce both. Inspect their extracted JS contexts in `tests/performance-cpu.mjs`. The adjacent passing `replicaFailedPath` fixture loads the actual browser core using `tests/wasm-browser-core.mjs`. Check whether the second failure has the same cause. Keep production WASM mandatory.
- `shared.native-legacy` also failed. Inspect the run's `tests/results/native-legacy.json` artifact and compare with the previous baseline. Track the real API differences separately from missing test bindings. Preserve the assertions.

```powershell
node tests/performance-cpu.mjs --only=replicaVisibilityWork,scopedReplicaSync,replicaFailedPath
```

## First shared algorithm to implement

**Make surface Cloner use one deterministic, bounded-memory sampler at every count that fits the host.**

1. Trace `index.html` inside `frame-native-engine`. Find `surfaceWorker`, `updateAreas`, `surfaceSampler`, `surfacePlacements` and `FrameWasmCore`. The worker has a `d.count<=10000000` WASM dispatch condition and a second JS sampler. Above that threshold JS can still run. In `native/wasm/wasm_web_accel_api.cpp`, `frame_wasm_surface_sample_points` rejects a **single output** larger than 512 MiB. Simply deleting these checks would still allocate 48 bytes per point plus copies and matrices.
2. Add a failing regression before changing behavior. Use `tests/runtime-pair.mjs` and `tests/wasm-web-accel.mjs`. Compare one-shot and partitioned samples for a known asymmetric mesh, uneven triangle areas, seed zero, reflected and nonuniform transforms, and a count change that preserves the prefix. Include a batch boundary, random access to a late page and two source families. Exercise a high logical offset with a small output buffer so the test does not need a ten-million-object scene.
3. Reuse `computeSurfaceSampleAreas` and `sampleSurfacePointsLcg` in `native/src/geometry/canonical_mesh.cpp`. The ordinary single-mesh desktop path in `native/src/scene/scene_instances.cpp` already calls them. Extend the shared code with a range or continuation interface. Preserve triangle order, area weighting, seed and the exact random sequence. Surface sampling consumes **three** LCG draws per sample. Random PSR consumes **nine** per placement in `native/src/scene/cloner.cpp`. Keep those streams independent.
4. Wire the export through `native/wasm/CMakeLists.txt` and the existing worker. Keep mesh and area data cached by revision. Bound temporary buffers through the entire path, including worker transfer, transformed frames and publication. Preserve cancellation, stale-result rejection and the last valid display on allocation failure. Remove the redundant production JS calculation once equivalent tests pass. Keep independent reference calculations in tests.
5. Compare the final matrices in both real hosts and check memory and latency for count edits. Exercise failure and recovery, including an export with an unrelated visible mesh. A successful export must never silently omit part of the scene.

## Continue toward one implementation

Work in independently verifiable changes. For each feature, identify the PWA behavior, capture it in a regression, move the algorithm into the shared module, connect both shipping call sites, test both, then remove superseded production code. Confirm the new path actually executes with diagnostics or counters.

| Priority | Work | Where to look |
| --- | --- | --- |
| 1 | Finish Cloner parity for nested families, surface targets, pivots, random variation, HASH round trips and Make Editable. Check safe behavior on resource exhaustion. | `syncReplicas`, `frameClonerPathPlan`, `native/src/scene/{cloner,scene_instances,scene_hierarchy}.cpp` |
| 2 | Port adaptive spline sampling, generator cages and CAD topology planning to shared C++ in small pieces. Cover editable cages, custom patch UVs, Organic, masks, seams, LOD and local edits. Retire private QuickJS dependencies only as their replacements pass. | `FrameSplineKernel`, `compileFastPatchTopology`, `native/cmake/pack_cage.py`, `native/src/geometry/pwa_cage.*`, `native/src/render/gpu_spline_patch.cpp` |
| 3 | Converge polygon tools, selection, history, transforms, HASH and public command validation. Test both directions of edits and reloads. Keep the PWA binary format and exact undo semantics. | `runWasmPolygonKernel`, `FrameHash`, `initializeFrameAI`, `native/src/{geometry,editor,io,scene}`, `tests/native-shared.mjs` |
| 4 | Share more shader math and scene evaluation. Audit fixed draw worklists for silent loss. Page or split work when a single dispatch cannot fit. Verify pixels and gestures separately. | `native/cmake/pack_patch.py`, `native/shaders/`, `native/src/render/visbuf_renderer.*`, WebGPU render and pick code |

Use `native/src/core_sources.cmake` and verify inclusion in both CMake targets. Keep portable C++ free of Win32, DOM and GPU handles. JS should mostly adapt browser APIs, workers, events, storage and WebGPU dispatch. Keep WebGPU/WGSL on the web and DX12 on Windows. Preserve one editor and device per host, GPU-owned polygon data, bounded readbacks and existing transactions. Avoid a second scene, persistent CPU polygon mirrors, whole-scene JSON transfers, and per-vertex JS/WASM calls. Use typed batches. Respect actual integer, allocation and GPU limits. Distinguish a diagnostic page size from a scene limit.

## Verified starting point

The last verified runtime was [de6febb](https://github.com/mozg4D/frame/commit/de6febb4a08c2da5599c23f4c40009a9fad3527a), following `80f7dc6` and `246d93f`. The PWA version was `2026 20 dec 01:10`. Both hosts reported `diagnostics.frame.coreSourceId` equal to `34f530aa75200da2e37069978a8bc8ec5ff4f2c8c33d4a51be12f8f16b48dad0`. This identifies inputs in `native/cmake/CoreId.cmake`. It cannot prove feature or pixel parity.

- Both builds share grid and radial placement, random PSR, spline placement intervals, interpolation and tangent frames. The desktop uses the PWA spline sampler through QuickJS. The standalone WASM file converter still has separate sampling. Native evaluation no longer truncates at 250,000 copies or eight hierarchy levels. Marquee buffers grow on demand.
- For CAD with source cells and no custom patch UVs, the EXE uses the PWA planner through QuickJS. Parts of the WGSL math generate Slang at build time. This is an interim bridge. Much of web authoring, scheduling and the spline engine still runs in JS.
- Hardware baseline on an RTX 2080 Ti at DPR 1 included 250,500 grid copies with 12 sampled matrices, 11 generator scenarios with maximum ordered STL coordinate difference 0.0000191 mm, and 20,000 marquee hits above slot 1,048,576. The PWA forest fixture had 60,025 instances and 100,121,712 logical triangles. These results cover the named cases only.
- [Pages deployment](https://github.com/mozg4D/frame/actions/runs/50547173035) succeeded. The four published runtime files matched Git and a live circle Cloner smoke test passed. The targeted Windows checks passed independently of the portable CI failures above.

## Build, verify and publish

Use the provisioned Windows toolchain in `native/.toolchain/`. Run from the repository root. Keep Ninja builds in the same directory sequential. For a runtime release update the matching `frame-version` in `index.html` and `VERSION` in `frame-sw.js` before building. Record synchronized changes in `native/WEB_SYNC.md`.

```powershell
npm run build:pair
node tests/syntax.mjs
npm run test:pair -- --artifacts-only
npm run test:pair -- --large-cloner
node tests/wasm-web-accel.mjs
node tests/replicas-instances-cpu.mjs --only=clonerCopyCapacityCPU,clonerCopyRollbackCPU,clonerWarningDomCPU
node tests/performance-cpu.mjs --only=replicaVisibilityWork,scopedReplicaSync,replicaFailedPath
node tests/replicas-instances-browser.mjs --only=objectClonerWitch,replicaFeedback --headless
```

`native/build-pair.cmd` builds optimized WASM, updates the integrity digest, embeds the PWA and WASM in the EXE exporter, tests the candidate, then copies it to `Frame.exe`. On failure the shell and WASM may already have changed. Fix and rerun before publishing. The paired test uses real WebGPU and the DX12 editor via `--ai-pipe`. The portable check alone cannot validate either GPU.

For native changes rebuild the relevant native tests separately. Select suites according to the change.

```powershell
cmd.exe /d /c 'call native\.toolchain\msvc\env.cmd && native\.toolchain\cmake\bin\cmake.exe --build native/build/ReleaseStandalone --target frame_tests --parallel 6'
$env:FRAME_NATIVE_TESTS = (Resolve-Path 'native/build/ReleaseStandalone/frame_tests.exe').Path
& $env:FRAME_NATIVE_TESTS --suite=SharedPwaCore
& $env:FRAME_NATIVE_TESTS --suite=CoreSceneHistoryGeneratorsAndCommands
& $env:FRAME_NATIVE_TESTS --suite=Dx12Hardware500k
& $env:FRAME_NATIVE_TESTS --suite=Stage2MaterialsAndGpuRmfSplinePatch
node tests/web-sync-contract.mjs
```

Use headless isolated hardware tests at DPR 1, core and Atomic only by default. A skipped GPU test is unverified. Run full or stress suites only on request. Do not weaken tolerances, silently switch to software rendering or hide failures. Report maximum deltas, scene size, CPU and GPU times where relevant, and remaining host-specific behavior.

Follow the repository's Git instructions. Inspect the staged diff, run `git diff --cached --check`, commit only intended files, push `origin/main` without force and verify remote HEAD. For releases compare deployed `index.html`, `frame-sw.js`, `wasm/frame-core.wasm` and `Frame.exe` byte-for-byte against the pushed Git blobs. Wait for [Pages](https://mozg4d.github.io/frame/) to update and check the live source ID. Leave the next concrete task and test evidence in the sync log.
