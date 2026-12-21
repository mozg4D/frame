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

## Verified starting point (`2026 21 dec 17:02`)

- **Core identity:** `coreSourceId = ffd2d1bf5c7f07683de8b1e1c44b3143633709b8730f5d655b2e60f0c2855aee`, `wasm/frame-core.wasm` (`6,464,480` B, `sha256-e82VWimRM0DdF+NKE6J8OVhHVJ72LmtTut71+MMehLw=`), `index.html` (`4,059,915` B, `75,260` lines, **`0`** embedded `AGFzbQE` WASM blobs), `Frame.exe` (`22,938,221` B).
- **Already unified in shared C++23 (`native/src/core_sources.cmake`) across `Frame.exe` + `wasm/frame-core.wasm` + PWA:**
  - Cloner (grid/radial/spline/surface with bounded-memory LCG continuation & >250k counts), adaptive spline sampling, spline profile primitives (incl. `Text` + 591-glyph font), `CageResolver`, `FastPatch` CAD topology planner (QuickJS completely retired), `CubicFit` + `Outline`, spline generators (`Extrude`/`Lathe`/`Sweep`), all 8 `ParamSolid` cage builders + authoritative DIN/ISO hardware catalogue & Car paint presets, SIMD128 affine transforms, single-source UI SVG icons (`tools/ui-icons.json`), complete polygon `web_poly` (`addPoint`/`lineCut`/`bridge`/`closeHole`/`delete`/`loop`/`softSelection` + **Phase 3b** `extrudeFaces`/`extrudeEdges`/`duplicateFaces`/`autoWeldSingleVertex`/`connectMeshes`/`creaseNormals`), `FramePlants`, BVH/TLAS/HDR/XPBD/UV/PLY/VTK/OBJ/STL, **3D CSG + 2D Planar Spline Boolean** (`frame::cad::boolean_kernel` — PWA thin 15.4 KB WASM bridge + Native `Frame.exe` 3D `computeMeshBooleanParts` & 2D planar spline Boolean + 1-Undo in-place bake), **Unite** (`frame::unite_kernel` + `unite_mdc.hpp` — PWA thin 19.8 KB WASM bridge + Native `Frame.exe` L2-tiled directional rasterizer, Hermite MDC/QR-QEF, slit-protected smoothing & parallel SDF relaxation), **Phase 3a Geometry & Normal-Map Kernels** (`normal_map_kernel`, `spline_line_cut`, `spline_bevel`, `spline_outline_cage`, `surface_recognition`), **Phase 3a-2 Spline Surface Builder, Exact Source-Accuracy & Canonical Spline Authoring** (`surface_builder`, `earcut2D`, `source_accuracy`, `spline_authoring`), and **Phase 3b Canonical `frameAI` & Native-Legacy Parity** (exact logical vertex extraction across `diagnostics.mesh`/`scene.inspect`, real `view.pick`/`selection.pick` + bowtie/graph Select Connected, component-mode `transform.set` + single-vertex auto-weld, 4-view independent shadings in `K::camera[23..26]`, DX12 offscreen `diagnostics.pixels`/`diagnostics.frame`, `unshadedLineColor` parity in `line_overlay.slang`, and `render.*` canonical fields).
- **All baseline suites green on RTX 2080 Ti (DPR 1, hardware WebGPU + DX12):** `npm run build:pair`, `test:pair -- --artifacts-only`, `test:pair -- --large-cloner` (250,500-copy grid max delta `8.88e-16`, Phase 3b weld/spline-Boolean/4-view HASH parity), `native-shared --desktop` (**549/549**, `3,265` assertions), `native-shared --desktop --legacy-only` (**25/25** non-DOM legacy suites / **176/178** assertions; only 2 browser-DOM-only tests `features-suite.js:22,50` require a DOM), `web-shared --legacy-suite --headless` (**2,976/2,976** incl. all 27/27 legacy suites), `syntax` (16/16), `web-sync-contract` (5/5 with `frame_tests.exe`), `wasm-core-phase1` (12/12), `wasm-web-accel` (28/28, `0 B` growth over 50× all kernels), `polygon-tools-cpu` (22/22), `scene-control-ai-cpu` (711/711), `boolean-unite-cpu` (6/6), `polygon-tools-browser` (158/158), `spline-surfaces-browser --only=proceduralTrees` (1/1), `boolean-unite-browser` (208/208), `frame_tests.exe` 7 suites (`893/893`), and GitHub Pages byte-for-byte SHA-256 + live `coreSourceId` parity.

## Next plan (in priority order)

Work in independently verifiable changes. For each subsystem: verify PWA behavior, add/update paired regressions, move the algorithm into shared C++23 (`native/src/core_sources.cmake`), wire both shipping hosts (`Frame.exe` and `wasm/frame-core.wasm` / PWA), verify on real hardware WebGPU + DX12, then delete superseded duplicate production code. Confirm the unified path executes via diagnostics/counters.

| Priority | Work | Where to look |
| --- | --- | --- |
| 1 (Phase 4) | **Share shader math & scene evaluation:** Expand shared `Slang → DXIL/WGSL` shader modules, audit fixed draw worklists for silent loss (page/split when a single dispatch cannot fit), and verify pixels and gestures across both hosts. | `native/cmake/pack_patch.py`, `native/shaders/`, `native/src/render/visbuf_renderer.*`, `index.html` WebGPU render/pick code |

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
