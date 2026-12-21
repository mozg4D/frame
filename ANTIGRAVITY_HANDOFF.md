# Frame handoff for Antigravity

Continue single-codebase unification in this repository. The user wants to test Frame in the PWA and trust the exact same project in the Windows EXE. **Treat the working PWA as the behavioral reference.** Maximize the code compiled from one C++23 source into `wasm/frame-core.wasm` and `Frame.exe`. Minimize handwritten JavaScript and remove arbitrary limits. Deliver tested changes end-to-end; a plan alone is insufficient.

Speak Russian with the user. Keep code, UI, docs and fixtures in English. Explain any tradeoff that threatens fidelity, latency or memory. Preserve the existing UI unless asked. Do not take over the user's mouse, keyboard or foreground window.

## Start here

Open the repository root (`c:\anti frame`). Read `AGENTS.md`, `native/AGENTS.md`, the newest entries in `native/WEB_SYNC.md`, relevant portions of `native/ROADMAP.md`, and applicable plugin contracts. The user's single-codebase unification task takes priority over historical roadmap items.

```powershell
git status --short --branch
git fetch origin main
git log -5 --oneline --decorate
git log --left-right --oneline HEAD...origin/main
node tools/index-map.mjs
npm run test:pair -- --artifacts-only
```

Use the latest compatible work on `origin/main`. If behind with a clean tree, fast-forward. Preserve local changes and inspect divergence before integrating. Leave unrelated `outputs/`, loose STL files, and `tests/scenes/model_05_color.obj` alone.

## Verified starting point (`2026 21 dec 15:40`)

- **Core identity:** `coreSourceId = 81106294be0f9838bf6eae4c2679500af4aa8643b562a989305371caaf625951`, `wasm/frame-core.wasm` (`6,400,973` B, `sha256-16eNJTwIHUsofhk+HAzTSNyL5FkdEMDw6Y6YjqeIKd8=`), `index.html` (`4,052,917` B, `75,152` lines, **`0`** embedded `AGFzbQE` WASM blobs), `Frame.exe` (`22,691,112` B).
- **Already unified in shared C++23 (`native/src/core_sources.cmake`) across `Frame.exe` + `wasm/frame-core.wasm` + PWA:**
  - Cloner (grid/radial/spline/surface with bounded-memory LCG continuation & >250k counts), adaptive spline sampling, spline profile primitives (incl. `Text` + 591-glyph font), `CageResolver`, `FastPatch` CAD topology planner (QuickJS completely retired), `CubicFit` + `Outline`, spline generators (`Extrude`/`Lathe`/`Sweep`), all 8 `ParamSolid` cage builders + authoritative DIN/ISO hardware catalogue & Car paint presets, SIMD128 affine transforms, single-source UI SVG icons (`tools/ui-icons.json`), polygon `web_poly` (`addPoint`/`lineCut`/`bridge`/`closeHole`/`delete`/`loop`/`softSelection`), `FramePlants`, BVH/TLAS/HDR/XPBD/UV/PLY/VTK/OBJ/STL, **3D CSG + 2D Planar Spline Boolean** (`frame::cad::boolean_kernel` — PWA thin 15.4 KB WASM bridge + Native `Frame.exe` `computeMeshBooleanParts` with exact `42/44/30` tri parity and watertight `Coupling`), **Unite** (`frame::unite_kernel` + `unite_mdc.hpp` — PWA thin 19.8 KB WASM bridge + Native `Frame.exe` L2-tiled directional rasterizer, Hermite MDC/QR-QEF, slit-protected smoothing & parallel SDF relaxation with `744/744` cubes, `5,368/5,368` smoothed spheres, `0/0` sub-cell debris, and Stock Car `res=512` `333,684` PWA vs `333,690` EXE), **Phase 3a Geometry & Normal-Map Kernels** (`normal_map_kernel` 32 `tex-01..tex-32` presets + CPU normal synthesis, `spline_line_cut`, `spline_bevel` curve vertices + 3D cage edges, `spline_outline_cage` 2D+3D graph outline matching **20/20 `outline-reference.json` SHA-256** + `distribute`, and `surface_recognition` engineering recognizer — replacing `frame-geometry-kernel` `170 KB → 1.6 KB` and `frameSplineLineCut` `~12 KB → 5 lines`), and **Phase 3a-2 Spline Surface Builder, Exact Source-Accuracy & Canonical Spline Authoring** (`surface_builder` Float64 2/3/4/5-sided RMF-hybrid `SurfacePatch` + `buildSurfaceCell` + `classifySurfaceCell` + `orientSurface` + `buildSplineSurfaceFull`, `earcut2D`, `source_accuracy` exact 256-bit SBO `ExactInt` + IEEE-754 fallback for Worker & FastPatch, and `spline_authoring` canonical `delete`/`weld`/`setSoft`/`setSequence`/`resolveTopology`/`validate` — delegating `spline_edit.cpp` `−574` lines and thinning `frame-spline-kernel` `180 KB → 37.1 KB`, `frame-spline-worker` `67.8 KB → 47.1 KB`, and `computeFastPatchSourceAccuracy` `22.7 KB → 1 line`).
- **All baseline suites green on RTX 2080 Ti (DPR 1, hardware WebGPU + DX12):** `npm run build:pair`, `test:pair -- --artifacts-only`, `test:pair -- --large-cloner` (incl. Phase 3a-2 + Phase 3a + Boolean + 4-case Unite parity), `syntax` (16/16), `web-sync-contract` (5/5 with `frame_tests.exe`), `wasm-core-phase1` (12/12), `wasm-web-accel` (27/27, 20/20 Outline SHA-256 in `582.5 ms`, Phase 3a-2 `40.58 ms`, `0 B` growth), `polygon-tools-cpu` (22/22), `spline-surfaces-cpu` (859/859), `performance-cpu` (343/343), `pro-w3c-html-core-contracts` (102/102), `file-io-browser --only=stepImport` (309/309), `plugins-core-browser --only=modelingPlugins` (44/44), `viewport-gizmo-browser --only=october24Geometry,october24Latency,october24Editor` (191/191), `spline-surfaces-browser` (all 24 spline/surface/generator/recognition/hardware/stock/workflow stages), `frame_tests.exe` 7 suites (`886/886`), and GitHub Pages byte-for-byte SHA-256 + live `coreSourceId` parity.

## Next plan (in priority order)

Work in independently verifiable changes. For each subsystem: verify PWA behavior, add/update paired regressions, move the algorithm into shared C++23 (`native/src/core_sources.cmake`), wire both shipping hosts (`Frame.exe` and `wasm/frame-core.wasm` / PWA), verify on real hardware WebGPU + DX12, then delete superseded duplicate production code. Confirm the unified path executes via diagnostics/counters.

| Priority | Work | Where to look |
| --- | --- | --- |
| 1 (Phase 3b) | **Finish polygon `web_poly` & public API convergence:** Move remaining desktop-only polygon ops (`extrudeSelectedFaces`, `extrudeSelectedEdges`, `autoWeldSingleVertex`, `connectMeshes`, `duplicateSelectedFaces`) into shared `web_poly`; converge remaining `shared.native-legacy` diffs (27 legacy diffs) and selection/history/transform/HASH edge cases across both hosts (also update stale Phase-2 `polygonCreaseData`/`worker-polygon-crease-area` source-extract checks in `tests/spline-surfaces-browser.mjs` & `tests/scene-control-ai-cpu.mjs`). | `native/src/geometry/mesh_edit.{hpp,cpp}`, `native/src/editor/`, `index.html` (`runWasmPolygonKernel`, `initializeFrameAI`), `tests/native-shared.mjs`, `tests/web-shared.mjs`, `tests/polygon-tools-browser.mjs` |
| 2 (Phase 4) | **Share more shader math & scene evaluation:** Expand shared `Slang → DXIL/WGSL` shader modules, audit fixed draw worklists for silent loss (page/split when a single dispatch cannot fit), and verify pixels and gestures across both hosts. | `native/cmake/pack_patch.py`, `native/shaders/`, `native/src/render/visbuf_renderer.*`, `index.html` WebGPU render/pick code |

Use `native/src/core_sources.cmake` and verify every `.cpp` under `native/src/{core,editor,geometry,io,scene}/` is included in both CMake targets with explicit standard headers for Linux GCC 14 CI. Keep portable C++ free of Win32, DOM and GPU handles. JS should mostly adapt browser APIs, workers, events, storage and WebGPU dispatch. Keep WebGPU/WGSL on the web and DX12 on Windows. Preserve one editor and device per host, GPU-owned polygon data, bounded readbacks and existing transactions. Avoid a second scene, persistent CPU polygon mirrors, whole-scene JSON transfers, and per-vertex JS/WASM calls. Use typed batches and respect actual integer, allocation and GPU limits.

## Build, verify and publish

Use the provisioned Windows toolchain in `native/.toolchain/`. Run from the repository root. Keep Ninja builds in the same directory sequential. For a runtime release update the matching `frame-version` in `index.html` and `VERSION` in `frame-sw.js` before building. Record synchronized changes in `native/WEB_SYNC.md`.

```powershell
npm run build:pair
node tests/syntax.mjs
npm run test:pair -- --artifacts-only
npm run test:pair -- --large-cloner
node tests/wasm-web-accel.mjs
node tests/wasm-core-phase1.mjs
node tests/boolean-unite-cpu.mjs
node tests/boolean-unite-browser.mjs --headless
```

`native/build-pair.cmd` builds optimized WASM, updates the integrity digest, embeds the PWA and WASM in the EXE exporter, tests the candidate, then copies it to `Frame.exe`. On failure the shell and WASM may already have changed. Fix and rerun before publishing. The paired test uses real WebGPU and the DX12 editor via `--ai-pipe`. The portable check alone cannot validate either GPU.

For native changes rebuild `frame_tests.exe` sequentially after `build:pair` and run relevant suites:

```powershell
cmd.exe /d /c 'call native\.toolchain\msvc\env.cmd && native\.toolchain\cmake\bin\cmake.exe --build native/build/ReleaseStandalone --target frame_tests --parallel 6'
$env:FRAME_NATIVE_TESTS = (Resolve-Path 'native/build/ReleaseStandalone/frame_tests.exe').Path
& $env:FRAME_NATIVE_TESTS --suite=SharedPwaCore
& $env:FRAME_NATIVE_TESTS --suite=CadBooleanAndRetopology
& $env:FRAME_NATIVE_TESTS --suite=QaParityAndRegressions
& $env:FRAME_NATIVE_TESTS --suite=Dx12Hardware500k
node tests/web-sync-contract.mjs
```

Use headless isolated hardware tests at DPR 1, core and Atomic only by default. A skipped GPU test is unverified. Run full or stress suites only on request. Do not weaken tolerances, silently switch to software rendering or hide failures. Report maximum deltas, scene size, CPU and GPU times where relevant, and remaining host-specific behavior.

Follow the repository's Git instructions. Inspect the staged diff, run `git diff --cached --check`, commit only intended files, push `origin/main` without force and verify remote HEAD. For releases compare deployed `index.html`, `frame-sw.js`, `wasm/frame-core.wasm` and `Frame.exe` byte-for-byte against the pushed Git blobs, wait for [Pages](https://mozg4d.github.io/frame/) to update, and verify the live `diagnostics.frame.coreSourceId` on Pages. Leave the next concrete task and test evidence in `native/WEB_SYNC.md`.
