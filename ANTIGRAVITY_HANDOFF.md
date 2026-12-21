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

## Verified starting point (`2026 21 dec 17:45`)

- **Core identity:** `coreSourceId = abb5ad64af45927fc7d3a6dd17a97f28198fa0bee8b7412ca13f6a60c8aa33c4`, `wasm/frame-core.wasm` (`6,466,205` B, `sha256-4JdwLhDlZ7GZqC9HsxuYJaP+y11zi+HNgeFWAbIPRyc=`), `index.html` (`4,060,659` B, `75,271` lines, **`0`** embedded `AGFzbQE` WASM blobs), `Frame.exe` (`23,034,024` B).
- **Unified in shared C++23 (`native/src/core_sources.cmake`) & shared Slang (`native/shaders/shared/*.slang`) across `Frame.exe` + `wasm/frame-core.wasm` + PWA (Phases 1–4 COMPLETE):**
  - Cloner (grid/radial/spline/surface with bounded-memory LCG continuation & >250k counts), adaptive spline sampling, spline profile primitives (incl. `Text` + 591-glyph font), `CageResolver`, `FastPatch` CAD & Organic topology/density planners (QuickJS completely retired), `CubicFit` + `Outline`, spline generators (`Extrude`/`Lathe`/`Sweep`), all 8 `ParamSolid` cage builders + authoritative DIN/ISO hardware catalogue & Car paint presets, SIMD128 affine transforms, single-source UI SVG icons (`tools/ui-icons.json`), complete polygon `web_poly` (`addPoint`/`lineCut`/`bridge`/`closeHole`/`delete`/`loop`/`softSelection`/`extrudeFaces`/`extrudeEdges`/`duplicateFaces`/`autoWeldSingleVertex`/`connectMeshes`/`creaseNormals`), `FramePlants`, BVH/TLAS/HDR/XPBD/UV/PLY/VTK/OBJ/STL, **3D CSG + 2D Planar Spline Boolean** (`frame::cad::boolean_kernel`), **Unite** (`frame::unite_kernel` + `unite_mdc.hpp`), **Phase 3a Geometry & Normal-Map Kernels** (`normal_map_kernel`, `spline_line_cut`, `spline_bevel`, `spline_outline_cage`, `surface_recognition`), **Phase 3a-2 Spline Surface Builder, Exact Source-Accuracy & Canonical Spline Authoring** (`surface_builder`, `earcut2D`, `source_accuracy`, `spline_authoring`), **Phase 3b Canonical `frameAI` & Native-Legacy Parity**, and **Phase 4 Shared `Slang → DXIL/WGSL` Shader Math, Organic/CAD FastPatch GPU Parity & Guaranteed-Fit Paged Worklists** (`shared/frame_{pbr,curvature,viewport_math,patch_math}.slang` hashed into `coreSourceId` & verified live WebGPU WGSL ↔ DX12 DXIL `maxDelta = 1.94e-5`, Organic SplinePatches `maxSTLDelta = 0.000023 mm`, zero-overhead 1-page / multi-page + single-instance meshlet slicing with bit-identical `diffPx = 0` / `overflow = 0/0/0` across all 6 modes, 2D `>65535`-safe compute dispatches & WebGPU `drawReplicaBatches` chunking, and cross-host RGB+sky16 pixel/pick/pivot parity).
- **All baseline suites green on RTX 2080 Ti (DPR 1, hardware WebGPU + DX12, 0 D3D12 Debug Layer warnings):** `test:pair -- --artifacts-only`, `test:pair -- --large-cloner` (250,500-copy grid `maxDelta = 8.88e-16`, Organic patches `maxSTLDelta = 0.000023 mm`, CAD patches `maxSTLDelta = 0.000046 mm`, pixels RGB+sky16+4modes, `pick`/`view.pick delta = 0.000 mm`, Pivot Edit Undo/Redo, live Slang WGSL↔DXIL GPU `maxDelta = 1.94e-5`), `native-shared --desktop` (**3,265/3,265** assertions), `syntax` (16/16), `web-sync-contract` (5/5 with `frame_tests.exe`), `wasm-web-accel` (28/28), `camera-lines-browser` (457/457), `spline-surfaces-browser --only=fastSplinePatch` (19/19), `frame_tests.exe` 10 suites (**1,148/1,148**: `SharedSlangParity` 22/22, `Phase4WorklistPaging` 36/36 bit-identical 1-page vs 7-page, `Dx12Hardware500k` 245/245 at `1.201 ms` GPU / `1.221 ms` CPU, `Stage2MaterialsAndGpuRmfSplinePatch` 22/22, `SharedPwaCore` 257/257, `CadBooleanAndRetopology` 42/42, `QaParityAndRegressions` 63/63, `Wave3RenderAndNavParity` 119/119, `Wave4GizmoInputMenusParity` 108/108, `Wave6Cat7To9Parity` 234/234), and GitHub Pages byte-for-byte SHA-256 + live `coreSourceId` parity.

## Next plan (Phase 5 — eliminate remaining PWA ↔ EXE logic duplication)

Phases 1–4 are complete (`0` embedded `AGFzbQE` blobs, `203` WASM exports, `4` shared Slang modules verified live on hardware). The governing rule for Phase 5 is **maximum single codebase so any bugfix in PWA automatically applies to `Frame.exe` (and vice versa)**. Separate implementations are allowed **only** for:
1. **Performance:** DX12 Mesh Shaders / 2-Pass Hi-Z / Bindless / DXR 1.1 / DLSS-RR (`Frame.exe`, 500k objects in `1.2 ms` GPU) vs WebGPU RenderBundles / compute PT (`index.html`); GPU-owned canonical polygon buffers with zero persistent CPU/WASM mirrors; browser `CompressionStream('gzip')` for `>128 KB` streaming HASH chunks.
2. **Platform shell (unification makes no sense):** Win32 + Yoga/DirectWrite UI + native dialogs vs HTML/CSS DOM + Service Worker + IndexedDB + popups + HTML Player packager + ESM plugin sandbox + OS/DOM input event loops.

Execute Phase 5 in independently verifiable, shippable increments (verify PWA behavior → add paired regressions → move to `native/src/core_sources.cmake` or `native/shaders/shared/` → wire `Frame.exe` & `wasm/frame-core.wasm` / PWA → verify on real hardware WebGPU + DX12 + `build:pair` → delete superseded duplicate JS/C++ → commit, push & verify Pages):

| Priority | Increment | Concrete Scope & Files | Verification |
| --- | --- | --- | --- |
| **1 (Start here)** | **Phase 5a — Unified `FrameMorph`** (`FrameMorphMath` + solver + `nativeCurves` + reference adaptation) | Unify `index.html` L25127–26045 (`FrameMorphMath` 29.4 KB, `frameMorphPoseTracks`/`frameMorphEvaluateNative`) & `FrameMorph` core math (`~70 KB` total, currently `0` WASM calls) with `native/src/scene/morph_physics.{hpp,cpp}` (`104.7 KB`) into one portable C++23 `frame::morph_math` kernel (region frames, `anchor`/`frame`/`basis`/`toLocal`/`toWorld`, `Arc`/`Spline`/`Linear` multi-key eval, `nativeCurves` + `transformGroups` warp, handle polar rotation, damped least-squares `solve`/`fit`, `Modelling` topology adapt, skeleton import). Export `_frame_wasm_morph_*` in `wasm/frame-core.wasm`; thin `index.html` `FrameMorphMath`/`FrameMorph` to WASM (keep `applyFastSync` & GPU vertex upload with zero CPU polygon mirror; optional GPU vertex-blend pass for >100k-vert meshes using WASM-solved weights); delegate `MorphTag` in `morph_physics.cpp` to `frame::morph_math` and remove opaque `rawKeysValue` drift. | `tests/animation-morph-cpu.mjs`, `tests/animation-morph-browser.mjs --headless`, new `tests/runtime-pair.mjs` Phase 5a PWA↔EXE Morph parity (`Arc`/`Spline`/`Linear`, `nativeCurves`, `solve`/`fit`, `Modelling` adapt, HASH round-trip), `tests/wasm-web-accel.mjs` (50× `0 B` growth), `frame_tests.exe` (`SharedPwaCore`, `QaParityAndRegressions`). |
| **2** | **Phase 5b — Unified 3D/CAD File I/O (`STEP`, `DXF`, `SVG`, `3MF`, `glTF/GLB`)** | Align existing C++23 `native/src/io/{step_io.cpp,extra_io.cpp,gltf_io.cpp}` (`453 KB`) with PWA behavioral reference (`index.html` L61210–64650: `parseSTEP` 35.9 KB, `parseDXF` 35.8 KB, `decodeSVG` 17.0 KB, `decode3MF`/`save3MF` 15.6 KB, `decodeGLTF`/`saveGLB` 37.5 KB — exact units, hierarchy, splines, materials, textures, morph/anim, error semantics). Export typed C-ABI worker entry points in `wasm/frame-core.wasm` (invoked off-main-thread via `parseInWorker`), delete all 5 duplicate JS codecs **plus** already-superseded legacy JS fallbacks (`parseVTKSource`, `parsePLYSource`, `parseOBJSource`, `~29 KB`), removing ~170 KB of duplicated JS. | `tests/file-io-cpu.mjs`, `tests/file-io-browser.mjs --headless`, new `tests/runtime-pair.mjs` Phase 5b PWA↔EXE import/export parity across STEP/DXF/SVG/3MF/GLB, `tests/wasm-web-accel.mjs`, `frame_tests.exe` (`FullCoreModelingToolsAndExtraIo`, `SharedPwaCore`). |
| **3** | **Phase 5c — Single-Source Slang→WGSL Injection into `index.html` + Unified Core Animation & Pure-Math Helpers** | 1) Add `tools/sync-slang-wgsl.mjs` (`--write` / `--check`, matching `tools/sync-ui-icons.mjs`) to inject Slang-compiled shared math from `native/shaders/shared/frame_{pbr,viewport_math,patch_math}.slang` into marked regions of `index.html` (`#frame-fast-patch-wgsl`, `#frame-pathtracer`, viewport WGSL) and enforce zero drift in `tests/web-sync-contract.mjs` (keeps zero-build local `index.html` workflow while making `.slang` the single source of truth for both GPU backends). 2) Unify core animation evaluation (`index.html` L9024–9573 `frameChannels`/`frameEvaluateAnimation`, `22.8 KB`; keep `CURVE_GIZMO` 100.4 KB UI per-host) with `native/src/scene/animation.{hpp,cpp}` via WASM, plus clean pure-math helpers (`parseFiniteExpression`, `Target` shortest-rotation, `FrameAuthorData`/`Fields` CAS rules). | `tests/web-sync-contract.mjs`, `tests/animation-morph-cpu.mjs`, `tests/animation-morph-browser.mjs --headless`, `tests/camera-lines-browser.mjs --headless`, `tests/spline-surfaces-browser.mjs --headless --only=fastSplinePatch`, `tests/runtime-pair.mjs` (incl. live Slang WGSL↔DXIL & animation parity). |
| **4 (Optional)** | **Phase 5d — Shared Slang GPU Compute for Unite (`Frame.exe` DX12 + PWA WebGPU)** | Move the 5 Unite GPU passes (`frame-unite-{wgsl,filter,restore-wgsl,qef-wgsl,relax-wgsl}`, `34.1 KB`) to `native/shaders/shared/frame_unite_*.slang` → DXIL (for `Frame.exe` DX12 Compute, accelerating `>=512` volumes beyond multi-threaded CPU) + synced WGSL in `index.html`, retaining portable C++23 `unite_kernel` + CPU fallback when GPU is absent. | `tests/boolean-unite-cpu.mjs`, `tests/boolean-unite-browser.mjs --headless`, `tests/runtime-pair.mjs` Unite pair, `frame_tests.exe` (`SharedPwaCore`, `Dx12Hardware500k`). |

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
