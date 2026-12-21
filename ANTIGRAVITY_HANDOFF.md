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

## Verified starting point (`2026 21 dec 21:40` — Phases 1–5 COMPLETE)

- **Core identity:** `coreSourceId = e8185438e135d0d945fea2581649a2a351e739839d531be9719c1be4e536cf7b`, `wasm/frame-core.wasm` (`7,116,871` B, `sha256-HS1yHRolJ0V6JUyLr5tRfWl/oBwCUArYm7JXUXMzgXI=`, `228` WASM exports), `index.html` (`3,998,172` B, `75,546` lines, **`0`** embedded `AGFzbQE` WASM blobs, `12` Slang-synced WGSL blocks = `130,752` B), `Frame.exe` (`24,042,087` B).
- **Unified in shared C++23 (`native/src/core_sources.cmake`) & shared Slang (`native/shaders/shared/*.slang`) across `Frame.exe` + `wasm/frame-core.wasm` + PWA (Phases 1–4 + 5a + 5b + 5c + 5d COMPLETE):**
  - Cloner (grid/radial/spline/surface with bounded-memory LCG continuation & >250k counts), adaptive spline sampling, spline profile primitives (incl. `Text` + 591-glyph font), `CageResolver`, `FastPatch` CAD & Organic topology/density planners (QuickJS completely retired), `CubicFit` + `Outline`, spline generators (`Extrude`/`Lathe`/`Sweep`), all 8 `ParamSolid` cage builders + authoritative DIN/ISO hardware catalogue & Car paint presets, SIMD128 affine transforms, single-source UI SVG icons (`tools/ui-icons.json`), complete polygon `web_poly` (`addPoint`/`lineCut`/`bridge`/`closeHole`/`delete`/`loop`/`softSelection`/`extrudeFaces`/`extrudeEdges`/`duplicateFaces`/`autoWeldSingleVertex`/`connectMeshes`/`creaseNormals`), `FramePlants`, BVH/TLAS/HDR/XPBD/UV/PLY/VTK/OBJ/STL, **3D CSG + 2D Planar Spline Boolean** (`frame::cad::boolean_kernel`), **Unite** (`frame::unite_kernel` + `unite_mdc.hpp`), **Phase 3a Geometry & Normal-Map Kernels** (`normal_map_kernel`, `spline_line_cut`, `spline_bevel`, `spline_outline_cage`, `surface_recognition`), **Phase 3a-2 Spline Surface Builder, Exact Source-Accuracy & Canonical Spline Authoring** (`surface_builder`, `earcut2D`, `source_accuracy`, `spline_authoring`), **Phase 3b Canonical `frameAI` & Native-Legacy Parity**, **Phase 4 Shared `Slang → DXIL/WGSL` Shader Math, Organic/CAD FastPatch GPU Parity & Guaranteed-Fit Paged Worklists**, **Phase 5a Unified `FrameMorph`** (`frame::morph_math`, 11 `_frame_wasm_morph_*` exports), **Phase 5b Unified 3D/CAD File I/O (`SVG`, `3MF`, `DXF`, `STEP`, `glTF/GLB`) + Retired Legacy JS `OBJ`/`PLY`/`VTK` & Blob Worker** (`native/src/io/web_io_*.cpp`), **Phase 5c Single-Source Slang→WGSL Auto-Sync + Unified Core Animation, Expression Parser, Target/Camera Orientation & AuthorData Rules** (`tools/sync-slang-wgsl.mjs`, `native/src/core/pure_math.{hpp,cpp}`, `native/src/scene/animation_eval.{hpp,cpp}`, 9 `_frame_wasm_*` exports), and **Phase 5d Shared Slang GPU Compute for Unite** (`native/shaders/shared/frame_unite_{raster,filter,restore,qef,relax}.slang` → 17 DXIL `cs_6_6` shaders + `Dx12UniteEvaluator` in `Frame.exe` + 5 synced WGSL compute modules in `index.html`, totaling 12 Slang-synced WGSL blocks = `130,752` B).
- **All baseline suites green on RTX 2080 Ti (DPR 1, hardware WebGPU + DX12, 0 D3D12 Debug Layer warnings):** `test:pair -- --artifacts-only`, `test:pair -- --large-cloner` (250,500-copy grid `maxDelta = 8.88e-16`, **Unite pair cubes `744/744` / smooth `5368/5368` / `step=2` restore `9738/9738` / dust `0/0`**, Phase 5a Morph `0.000000 mm`, Phase 5b-1 SVG/3MF/DXF `0.000114 mm`, Phase 5b-2 STEP+glTF `0.000001 mm`, Phase 5c Anim/Target/Camera `0.000000 mm`), `native-shared --desktop --binary=Frame.exe` (**3,265/3,265**), `syntax` (16/16), `web-sync-contract` (5/5 with `frame_tests.exe` + `syncSlangWgsl` **12 blocks**), `wasm-web-accel` (**32/32**, `0 B` growth across 50× all kernels), `boolean-unite-cpu` (6/6), `boolean-unite-browser --headless` (**208/208**), `frame_tests.exe` 8 suites (**962/962**: **`Dx12UniteParity` 24/24** [`res=512` `relVol=6.30e-09` `boundsDelta=0.0000 mm`, `res=256 smooth+restore+relax` `1.32x` GPU speedup with Debug Layer ON], `SharedPwaCore` 306/306, `SharedSlangParity` 22/22, `Dx12Hardware500k` 245/245, `QaParityAndRegressions` 63/63, `Wave6Cat7To9Parity` 234/234, `FullCoreGeneratorsTagsDocAndFrameAi` 29/29, `Wave5CoreUndoJobGeometryAndStep` 39/39).

## Phase 5 status — COMPLETE

All of Phases 1–4 and **Phase 5 (5a, 5b-1, 5b-2, 5c, 5d)** are complete (`0` embedded `AGFzbQE` blobs, `228` WASM exports, `12` synced Slang WGSL blocks verified live on hardware). Separate implementations remain **only** for:
1. **Performance:** DX12 Mesh Shaders / 2-Pass Hi-Z / Bindless / DXR 1.1 / DLSS-RR (`Frame.exe`, 500k objects in `1.2–2.5 ms` GPU) vs WebGPU RenderBundles / compute PT (`index.html`); GPU-owned canonical polygon buffers with zero persistent CPU/WASM mirrors; browser `CompressionStream('gzip')` for `>128 KB` streaming HASH chunks.
2. **Platform shell (unification makes no sense):** Win32 + Yoga/DirectWrite UI + native dialogs vs HTML/CSS DOM + Service Worker + IndexedDB + popups + HTML Player packager + ESM plugin sandbox + OS/DOM input event loops.

| Status | Increment | Concrete Scope & Files | Verification |
| --- | --- | --- | --- |
| **Done** | **Phase 5a — Unified `FrameMorph`** (`FrameMorphMath` + solver + `nativeCurves` + reference adaptation + skeleton bake) | Completed in `2026 21 dec 18:55` (`frame::morph_math`, 11 `_frame_wasm_morph_*` exports, `Frame.exe` `MorphTag` + HASH + `morph.edit`/`morph.importSkeleton` unified, `index.html` `−574` lines). | Verified (`wasm-web-accel` 29/29 `0 B` growth, `runtime-pair` Phase 5a `0.000000 mm`, `SharedPwaCore` 270/270, `morphTrajectoryChecks` 45/45, `morphGesture` 146/146, `morphSkeletonPhysics` 7/7). |
| **Done** | **Phase 5b-1 — Unified `SVG`, `3MF`, `DXF` + Retire Legacy JS `OBJ`/`PLY`/`VTK`** | Completed in `2026 21 dec 19:45` (`web_io.{hpp,xml.cpp,dxf.cpp}`, `dxf_codepages.hpp`, 3 `_frame_wasm_{decode_svg,decode_3mf,parse_dxf}` worker exports, `extra_io.cpp` `−1,618` lines, `index.html` `−1,636` lines / `−81.4` KB). | Verified (`wasm-web-accel` 30/30 `0 B` growth, `runtime-pair` Phase 5b-1 `0.000114 mm`, `file-io-browser` 1,009/1,009, `file-io-cpu` 107/107, `SharedPwaCore` 280/280). |
| **Done** | **Phase 5b-2 — Unified `STEP` & `glTF/GLB` + Retire JS Blob Worker** | Completed in `2026 21 dec 20:15` (`web_io_{step,gltf}.cpp`, 2 `_frame_wasm_{parse_step,decode_gltf}` worker exports, `gltf_io.cpp` `−1,167` lines, `index.html` `−1,145` lines / `−50.7` KB). | Verified (`wasm-web-accel` 31/31 `0 B` growth, `runtime-pair` Phase 5b-2 `0.000001 mm`, `file-io-browser` 1,318/1,318 incl. 309 `stepImport`, `morphSkeletonPhysics` 7/7, `SharedPwaCore` 284/284, `Wave5` 39/39). |
| **Done** | **Phase 5c — Single-Source Slang→WGSL Auto-Sync + Unified Core Animation & Pure-Math Helpers** | Completed in `2026 21 dec 20:50` (`tools/sync-slang-wgsl.mjs`, `wgsl_sync_exports.slang`, 7 synced WGSL blocks = `44,454` B in `index.html`, fixed rotated-UV normal-map bug in `frame_viewport_math.slang`, `pure_math.{hpp,cpp}`, `animation_eval.{hpp,cpp}`, 9 `_frame_wasm_*` exports, fixed unequal-interval Fritsch-Butland drift in `Frame.exe`). | Verified (`wasm-web-accel` 32/32 `0 B` growth, `runtime-pair` Phase 5c `0.000000 mm`, `web-sync-contract` 5/5, `animation-morph-cpu` 95/95, `pro-w3c-html-core-contracts` 102/102, `viewport-gizmo-cpu` 276/276, `camera-lines-browser` 43/43, `fastSplinePatch` 19/19, `animation-morph-browser` 184/184, `SharedPwaCore` 306/306, `SharedSlangParity` 22/22). |
| **Done** | **Phase 5d — Shared Slang GPU Compute for Unite (`Frame.exe` DX12 + PWA WebGPU)** | Completed in `2026 21 dec 21:40` (`frame_unite_{raster,filter,restore,qef,relax}.slang` → 17 DXIL `cs_6_6` shaders + `Dx12UniteEvaluator` in `native/src/render/gpu_unite.{hpp,cpp}` + `UniteGpuBackend` + synced CPU `restore` fallback in `mesh_unite.{hpp,cpp}` + 5 synced WGSL compute modules in `index.html`, 12 total synced blocks = `130,752` B). | Verified (`boolean-unite-cpu` 6/6, `boolean-unite-browser --headless` 208/208, `runtime-pair` Unite cubes `744/744` / smooth `5368/5368` / `step=2` restore `9738/9738`, `web-sync-contract` 5/5, `wasm-web-accel` 32/32 `0 B` growth, `native-shared --desktop` 3,265/3,265, `Dx12UniteParity` 24/24 [`res=512` `relVol=6.30e-09`, `res=256 smooth+restore+relax` `1.32x` GPU speedup, 0 Debug Layer warnings]). |

**Explicit non-goal for Phase 5:** Do **not** rewrite the entire `SceneStore` + `frameAI` + WebGPU `PagedTexture` undo/plugin graph into WASM inside Phase 5; complete 5a–5d first (highest bug-parity ROI, zero perf/memory regressions) and only evaluate deeper `SceneStore` unification afterward.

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
