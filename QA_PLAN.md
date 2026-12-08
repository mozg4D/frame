# Frame Master QA, Bug-Fix & Parity Plan (`index.html` ↔ `Frame.exe`)

> **Multi-Session Resume Protocol (Read This First in Every New Chat!)**
>
> 1. When the user says **"действуй по плану"** or **"пройдись по списку операций проверь и исправь"**:
>    - Read this file (`QA_PLAN.md`) and [`USER_OPERATIONS_CHECKLIST.md`](./USER_OPERATIONS_CHECKLIST.md) first.
>    - Pick the next unfinished Wave below (or the next unfinished categories in `USER_OPERATIONS_CHECKLIST.md` once Waves 1–5 are complete).
>    - Work through **1–2 coherent Waves** (or **2–4 checklist categories**) per chat session so context stays sharp and verification stays rigorous — never rush or skip verification.
>    - For every fix:
>      - Verify the canonical contract in `index.html` (and `AGENTS.md`).
>      - Verify visually and interactively (Playwright/Chromium WebGPU for `index.html`; real `Frame.exe` / `frame_tests.exe` / screenshot + input checks for Native).
>      - Rebuild `Frame.exe` (`native/build/ReleaseStandalone` -> copy `frame_native.exe` to repo-root `Frame.exe`) whenever `native/` changes, and run `frame_tests.exe` + relevant node/browser regressions.
>      - Update checkboxes `[x]` and verification notes in both `QA_PLAN.md` and `USER_OPERATIONS_CHECKLIST.md`.
>      - Commit and push to `origin/main` (unless user asked to keep local).
> 2. **Completion Rule:**
>    - At the end of each chat, clearly report: what was completed, what was verified, and what remains next.
>    - **ONLY** say **"все по плану сделано"** when EVERY item in **Waves 1–6** of `QA_PLAN.md` AND EVERY applicable HTML & EXE checkbox in `USER_OPERATIONS_CHECKLIST.md` is `[x]` verified!

---

## Status Overview

| Wave | Scope | Status |
|---|---|---|
| **Wave 1** | Quick UX/UI, Chrome, Titlebar, Plugins Tab, Scene Control, UV Defaults & Window, Coordinate Manager, Tab Panel Drag, Drag-Drop Open/Merge, Cursors | `[x]` Done (2026-12-07) |
| **Wave 2** | Polygon & Spline Modeling Tools (HTML + EXE): `line-cut-repro.hash`, `Bridge`, `Select Connected` (`U`, Edge & Spline), `Close Polygonal Hole` masks/materials, `Spline Line Cut`, Spline `Ctrl+drag` Copy vs `Shift+drag` Extrude, `Line Cut` outside window | `[x]` Done (2026-12-07) |
| **Wave 3** | Native EXE Core Interaction & Gizmo Parity: `Ctrl+A` performance, `Make Editable` (`C`) Solid→SplinePatch→Mesh in-place, Component hover highlight & reliable vertex picking, Spline tangent drawing/dragging, Ortho LMB marquee, Multi-view Gizmo & Sunlight visibility/picking/origin, Edge-on Disk picking, Objects Browser empty-click deselect (`W3.9` done) | `[x]` Done (2026-12-07) |
| **Wave 4** | Rendering, Materials, Plants & Car Parity: Render mode Circle+SplinePatch cyan/blue fix, Plants copy-to-Palm shared foliage overwrite + black polygons, Car 44° Render creases + editable Car Crease Angle, Selection/hover color audit vs HTML | `[x]` Done (2026-12-07) |
| **Wave 5** | Native `Frame.exe` Scene Control Runtime (**Approved: Option B — On-Demand System WebView2 + Portable `ctx.api` Live Batch Bridge**) + Deep Click-by-Click HTML↔EXE Parity Polish | `[x]` Done (2026-12-07) |
| **Wave 6** | Full End-to-End Execution of [`USER_OPERATIONS_CHECKLIST.md`](./USER_OPERATIONS_CHECKLIST.md) (Categories 1–18, HTML + EXE) across chats until 100% `[x]` | `[~]` In Progress (`W6.1–W6.2` done; `W6.3–W6.6` next) |

---

## Approved Architecture: Scene Control in `Frame.exe` (Option B — Locked In)

**Decision (Approved by user 2026-12-07):** **Option B — On-Demand System WebView2 for the Standalone Scene Control Window Only + Unified Portable `ctx.api` (`frameAI`) Live Simulation Bridge**. No legacy pre-WebView2 Windows fallback bloat needed.

### Design Contract (Target Use Case: Virtual Controllers / Klipper-like 3D Printer Panels + 100% Browser `.hash` Compatibility + Plugin Reuse)
1. **Zero Startup Overhead on Main Editor:** Main `Frame.exe` remains 100% native C++23 / DX12 / Yoga. WebView2 (`WebView2LoaderStatic.lib` using preinstalled Edge WebView2 on Windows 10/11) is instantiated **strictly on demand** when the user opens the Scene Control OS window OR loads a `.hash` scene whose `frame.scene-control` program has `start: "ready"`.
2. **100% `.hash` Portability (`index.html` ↔ `Frame.exe`):** Both HTML and EXE store and load the exact same `frame.scene-control` ESM/DOM program in `.hash` `authorData`, run the same `mount(ctx)` lifecycle (with full HTML/CSS/Canvas/SVG/WebWorker/WASM support for dashboards, charts, G-code terminals, kinematic planners), and clean up cleanly on `New` / `Open` / `Reload`.
3. **Portable `ctx.api` (`window.frameAI`) + High-Rate Live Simulation Primitives:**
   - Bridge `window.frameAI.call(op, args)` and `ctx.api` over WebView2 `postMessage` directly to native `CommandBus` (matching `index.html` schemas).
   - Add fast non-Undo real-time simulation commands in **both** `index.html` and `Frame.exe` (e.g., `transform.setLiveBatch` for 60–120 FPS multi-axis kinematics like 3D printer gantry/carriage/extruder motion without Undo spam, plus live material/parameter updates and frame/selection event notifications).
   - Keep the built-in Scene Control AI instruction guiding AI assistants to target the portable `ctx.api` + `ctx.control` surface so generated panels work identically in Browser and `Frame.exe`.
4. **Shared Role with Plugins:** Engine/plugins own heavy GPU geometry/physics/rendering; Scene Control owns virtual controller logic & custom UI windows; plugins can reuse the same `mount(ctx)` panel contract without duplicating UI across C++ and HTML.

---

## Detailed Wave Backlog (All 29 Reported Items)

### Wave 1 — UI Chrome, Layout, Cursors, Plugins, Scene Control, UV & Drag-Drop
- [x] **W1.1 — EXE Titlebar Color Parity (`gpu/win32_window.cpp`)**
  - Set `DWMWA_CAPTION_COLOR` (35) to `#000000` (`RGB(0,0,0)`) and `DWMWA_TEXT_COLOR` (36) to `#cfcfcf` in `Win32Window::create` for main + all detached/tool OS windows, matching PWA `manifest.webmanifest` `#000000`.
- [x] **W1.2 — EXE Coordinate Manager (`#hud`) Column Alignment (`ui/editor_ui.cpp`, `ui/yoga_ui.cpp`)**
  - Added `BoxStyle::flexBasisDip` (`YGNodeStyleSetFlexBasis`); set equal `flexBasisDip = 0, flexGrow = 1, flexShrink = 1, clipChildren = true` on all 3 `#hud` headers and 9 numeric `hudCell` boxes.
- [x] **W1.3 — EXE Tab Panel Resize Drag (`ui/editor_ui.cpp`)**
  - Enabled `#treeResize` 6px top seam (taking priority over Objects Browser rows) AND non-button `#tabstrip` background drag with `SizeNS` cursor, `Escape` revert, and click suppression during resize.
- [x] **W1.4 — UV Viewer Cleanliness & No Default UV Tags (HTML + EXE)**
  - Removed all text from UV window in both HTML (`#uv-hud` cleared, verified by `tests/highres-textures-uv-browser.mjs` 13/13 PASS) and EXE (`StandaloneToolKind::UvEditor`).
  - Default primitives (`primitives.cpp`, `frame_parametric.cpp`, `cad_generators.cpp`, `main.cpp` default patch) set `hasAuthoredUv = false`, Objects Browser shows `UV` tag only when `hasAuthoredUv && !uvs.empty()`, and `applyCubicBoxProjection` + `recomputeCreaseNormalsPreservingUvs` preserve UV alignment & authored state (verified by `frame_tests.exe` 36/36 suites, 1,965,488 assertions PASS).
- [x] **W1.5 — Plugins Tab Visibility (HTML + EXE)**
  - **EXE (`ui/editor_ui.cpp`):** Removed `PanelTab::Plugins` from `kTabs` (5 tabs) with fallback guard.
  - **HTML (`index.html`):** Filtered `FramePlugins.show` via `visiblePluginIds = new Set(['atomic'])`; verified by `tests/wave2-modeling-browser.mjs`.
- [x] **W1.6 — Scene Control Direct Window Open & Replace "Codex" (HTML + EXE)**
  - **EXE (`ui/editor_ui.cpp`, `app_frame/main.cpp`):** Removed inline modal and `"Pop"` button; clicking Scene Control directly opens/focuses the standalone OS window (`Scene Control | Frame`).
  - **HTML + EXE:** Replaced `"Codex"` with `"your AI assistant"` in Scene Control and Help dialogs (verified by `tests/scene-control-panel-browser.mjs` + `tests/help-f1.mjs`).
- [x] **W1.7 — EXE Drag-and-Drop File Choice: Open vs Merge (`app_frame/main.cpp`, `ui/editor_ui.cpp`, `gpu/win32_window.cpp`)**
  - Captured `DragQueryPoint` in `WM_DROPFILES`, staged dropped file paths, and opened interactive **Open / Merge** menu (`openDropFilesMenu`) via `EditorHostEvent::DropOpenFiles` / `DropMergeFiles`.
- [x] **W1.8 — EXE Global Cursor System (`gpu/win32_window.cpp`, `ui/editor_ui.cpp`, `app_frame/main.cpp`)**
  - Implemented `CursorKind` (`Arrow, Hand, IBeam, SizeNS, SizeNESW, SizeAll, No, TreeChild, TreeLine`), `WM_SETCURSOR`, and custom 24×24 BGRA stroke-arrow cursors matching HTML `CUR_CHILD`/`CUR_LINE`, wired for main + standalone tool windows (diagonal `SizeNESW` on numeric scrub, `TreeChild`/`TreeLine`/`No` on Objects Browser DnD, `SizeNS` on splitters, `IBeam` on text editing, `Hand` on interactive actions).

---

### Wave 2 — Polygon & Spline Modeling Tools (HTML + EXE)
- [x] **W2.1 — `Line Cut` Failure on Stand in `tests/scenes/line-cut-repro.hash` (HTML + EXE)**
  - Fixture saved at `tests/scenes/line-cut-repro.hash`. Root cause: sliver triangle sub-polygons had zero Newell normal in `FramePolygonKernel` `lineCut`, throwing `Error('Degenerate boundary')` and aborting the entire cut.
  - Fixed in `index.html` (`lineCut` consecutive-vertex dedup + convex fan fallback when `triangulate(loop)` throws on degenerate slivers); verified all 4 failing View 3 right-leg cuts (`y = 620, 644, 670, 700`) pass in `tests/wave2-modeling-browser.mjs` + `tests/polygon-cut-topology.mjs` + `tests/polygon-tool-gestures.mjs`.
- [x] **W2.2 — `Select Connected` Hotkey `U`, Edge Mode & Spline Mode (HTML + EXE)**
  - **HTML (`index.html`):** Fixed stale `hoverCursor` over body-level `#frame-gizmo` via document-capture `pointermove`; cleared stale `FrameSpline` selection in `nativeSceneEvent`; added current-selection fallback in `FrameSpline.connected` and `selectConnectedNow` for `KeyU` and context menu; serialized `componentSeed` against concurrent GPU uniform writes. Verified in `tests/wave2-modeling-browser.mjs` + `tests/viewport-connected-browser.mjs`.
  - **EXE (`main.cpp`):** Upgraded `performMeshSelectIsland` (`KeyU`) to pick under cursor first (both spline via `pickSplineControl` and mesh via raycast) and fall back cleanly to existing vertex/edge/face/spline selection.
- [x] **W2.3 — `Bridge` Tool All Combinations (HTML + EXE)**
  - **HTML (`index.html`):** Serialized `componentSeed`, added `polygonLoopHit` fallback in `bridgeHit`, relaxed `startBridge`, added untwisted opposite-winding fallback in `bridgePair` (disjoint & adjoining edges) and multi-edge `chains` bridge, and inherited boundary material masks (`chosen[0].faces[0]`). Verified all 5 workflows + opposing-winding disjoint/adjoining cases in `tests/polygon-tool-gestures.mjs` + `tests/wave2-modeling-browser.mjs`.
  - **EXE (`mesh_edit.cpp`):** Added 1-triangle adjoining-edge bridge and inherited `triMaterialIds[incA[0]]` instead of hardcoded `0u`.
- [x] **W2.4 — `Close Polygonal Hole` Respects Selection & Material Masks (HTML + EXE)**
  - **HTML (`index.html`):** `Close Polygonal Hole` now immediately closes preselected boundary edge/vertex/face hole(s) via `startCloseHole()` (staying interactive when unselected) and inherits adjacent boundary face material masks + corner UVs on every cap triangle. Verified in `tests/wave2-modeling-browser.mjs` + `tests/polygon-tool-gestures.mjs` + `tests/polygon-cut-topology.mjs`.
  - **EXE (`mesh_edit.cpp`, `main.cpp`):** Inherited dominant/adjacent boundary `triMaterialIds` in `closeBoundaryHole` and inferred boundary edges from selected faces/vertices in `performMeshCloseHole`.
- [x] **W2.5 — `Line Cut` on Spline Must Only Cut (HTML + EXE)**
  - **HTML (`index.html`):** `cutSpline` passes `cells: []` for standalone plain `spline` objects so Line Cut only splits intersected segments (zero phantom bridge chords), while `spline_patch` retains filled-cell partitioning. Verified by `tests/wave2-modeling-browser.mjs` + `tests/spline-line-cut-browser.mjs` + `tests/spline-line-cut.mjs`.
  - **EXE (`spline_edit.hpp/.cpp`, `main.cpp`):** Added `allowCellBridges` parameter to `splineLineCut`, passing `true` only for `SplinePatch` / patch-owned splines and `false` for standalone splines.
- [x] **W2.6 — Spline Segment `Ctrl+drag` = Copy, `Shift+drag` = Extrude (HTML + EXE + `AGENTS.md`)**
  - Updated `index.html`, `native/src/editor/transform_gizmo.cpp` (`beginSplineDragEx`), and `AGENTS.md` line 50 so spline segment `Ctrl+drag` copies segments and `Shift+drag` extrudes segments. Verified in `tests/wave2-modeling-browser.mjs` + `tests/spline-modeling-workflows.mjs` (172 checks PASS) + `frame_tests.exe`.
- [x] **W2.7 — `Line Cut` Click/Drag Starting or Ending Outside Window (HTML + EXE)**
  - **HTML (`index.html`):** Updated cyan cut guide via document-capture `pointermove`; allowed 2nd+ cut point clicks on non-control margin/background areas outside `#frame-engine-host`; verified dragging past the viewport/window edge completes cuts cleanly via `setPointerCapture` in `tests/wave2-modeling-browser.mjs`. (Note: web browsers cannot intercept brand-new OS clicks originating outside the browser window.)

---

### Wave 3 — Native `Frame.exe` Core Interaction, Picking, Gizmo & Multi-View Parity
- [x] **W3.1 — `Ctrl+A` Performance in Large/Test Scene (`Frame.exe`)**
  - Replaced per-frame `selectedRoots()`/`selectedEntities()` copies and O(N*V) bounds loops in `native/src/ui/editor_ui.cpp` with zero-copy `selectedRootsCached()`, an O(N) oriented mesh AABB fast path for `roots.size() > 64`, and revision-keyed caches for `readSelectedCoords` and Attributes `multiMismatch`.
  - Verified in `frame_tests.exe --suite=Wave3QaParityAndPerf` (`500k` objects: `setSelection+roots = 2.39 ms`, `readSelectedCoords cold = 32.61 ms`, `warm = 0.0006 ms`) and `Frame.exe --benchmark --ops --count=500000 --frames=20` (`Avg GPU 1.719 ms`, `Avg CPU submit 1.771 ms`, `NativeUI 0.056 ms`).
- [x] **W3.2 — `Make Editable` (`C`) Two-Stage In-Place Conversion (`Frame.exe`)**
  - Added `generateParamSolidCage` (`native/src/geometry/frame_parametric.cpp`) and updated `SceneStore::bakeGeneratorToEntities` (`native/src/scene/scene_store.cpp`) so Stage 1 converts parametric solids in-place (preserving GUID/slot/parent/transform/material, no duplicate) into `SplinePatch` + editable child `Spline` (preserving Tube's open hollow bore), Stage 2 converts `SplinePatch` in-place into polygon `Mesh` removing consumed spline children, and `ParamSpline` converts in-place into editable `Spline` with single-step Undo/Redo.
  - Verified in `frame_tests.exe --suite=Wave3QaParityAndPerf` + live `Frame.exe --quad` visual screenshot (`Cube` SplinePatch + `Spline` child).
- [x] **W3.3 — Component Hover Highlight & Reliable Vertex Picking (`Frame.exe`)**
  - Implemented `pickMeshComponentScreen` (`native/src/app_frame/main.cpp`, 10.5 px vertex / 9.5 px edge / VisBuf+raycast polygon picking with geometric occlusion, capturing silhouette/corner vertices even over background pixels), live component & spline hover tracking across active/hovered panes, SplinePatch Polygon cell hover/picking via `resolveSplinePatchSurfaceOwner`, and exact HTML selection/hover colors (`#ff7a14`, `#65ed86`, `#38d9ff`).
- [x] **W3.4 — Spline Tangent Drawing & Dragging Parity (`Frame.exe`)**
  - Updated `native/src/app_frame/main.cpp` for live symmetric Bezier handle preview & pending outgoing handle storage during Spline Draw (including the 1st draft point), selective handle visibility (selected/active/hovered controls only), exact HTML spline colors (`#5ab1cf`, `#59d8ff`, `#ffc400`, `#ff4cff`, `#72ff85`, `#65ed86`, `#8affab`), direct handle drag in any view (mirrored by default, `Ctrl`/`Shift` break, 1 Undo, `Escape` revert), and first-press ortho spline vertex drag.
- [x] **W3.5 — Orthographic Views LMB = Marquee Box Selection (`Frame.exe`)**
  - Updated `native/src/app_frame/main.cpp` (both main and detached viewport windows) so uncaptured LMB drag in Top/Right/Front ortho views initiates marquee box selection from press origin (with `Shift`/`Ctrl` latching and helper/edge-on coverage), keeping MMB pan and matching HTML 1:1.
- [x] **W3.6 — Gizmo Visible in ALL Views Simultaneously (`Frame.exe`)**
  - Added `ui::MultiPaneOverlays` (`native/src/ui/editor_ui.hpp/.cpp`), `showHoverHighlight` (`native/src/editor/transform_gizmo.hpp/.cpp`), and multi-pane overlay/gizmo generation in `native/src/app_frame/main.cpp` for both main and detached Quad views with per-pane camera-facing reflection signs and pane clipping.
  - Verified in `frame_tests.exe --suite=Wave3QaParityAndPerf` + visually confirmed across all 4 Quad panes in `Frame.exe --quad` screenshots (`models/car.hash` and `Sunlight + Cube`).
- [x] **W3.7 — Sunlight Origin `(0,0,0)`, Picking & Multi-View Visibility (HTML + EXE)**
  - **EXE:** Fixed `scene.createLight` origin to `(0, 0, 0)` with HTML `infinitePlacement()` direction (`command_bus.cpp`), aligned `collectGpuLights` `-localX` emission (`scene_store.cpp`), aligned directional helper arrow `+axX`, rendered helpers across all 4 panes, and added `TransformGizmo::pickSceneHelper` in main & detached viewports. Verified in `frame_tests.exe --suite=Wave3QaParityAndPerf` + `Frame.exe --quad` screenshot.
  - **HTML:** Initialized `infinite` placement inside `add('infinite')`, added `scene.scale`/`scene.center` to `drawLightHelpers` cache key, forwarded wheel/nav/contextmenu through helper SVG, activated clicked pane & modifiers on helper click, and added `pickSceneHelper` in `selectElementNow`. Verified in `tests/wave3-parity-browser.mjs` (12/12 Sunlight checks PASS).
- [x] **W3.8 — Edge-On Disk Selection in Side Orthographic Views (HTML + EXE)**
  - **HTML:** Added oriented 8-corner `meshIsEdgeOn` screen-thickness test and `pickObjectLines(..., edgeOnOnly=true)` GPU fallback in `selectObjectAt` (`index.html`). Verified in `tests/wave3-parity-browser.mjs` (9/9 edge-on Disk/FlatSheet + 3D Cube background deselect checks PASS) and `tests/object-click-selection.mjs` (182/182 PASS).
  - **EXE:** Added `pickEdgeOnOrWireMeshEntity` (with oriented 8-corner thin/edge-on test in surface modes and full wire edge picking in wire/isoparms modes) in main & detached Object click fallback + planar marquee coverage.
- [x] **W3.9 — Objects Browser Empty-Space Click Deselect (`Frame.exe`)**
  - Implemented in `native/src/ui/editor_ui.cpp` (non-drag release `<= 3px` on empty Objects Browser area without Shift/Ctrl clears selection).

---

### Wave 4 — Rendering, Materials, Plants, Car & Visual Color Parity
- [x] **W4.1 — Render Mode: Circle + SplinePatch Turns Cyan/Blue (HTML + EXE)**
  - **Root Cause & Fix:** Replaced hardcoded cyan/blue `d.colorRgba8` fallbacks on newly created splines & CAD generators (`cad.createSpline`, `cad.createExtrude`, `cad.createLathe`, `cad.createSweep`, `param.createSpline`, `plant.create`, `cad.createSplinePatch`, `cad.createUnite`) in `native/src/editor/command_bus.cpp` with neutral gray `packRgba8(128, 128, 128, 255)`; aligned `native/shaders/visbuf_shade.slang` inline color fallback to `srgbToLinear(baseCol.rgb)` matching `dxr_pathtrace.slang`; guarded zero-determinant degenerate triangles in `computeBarycentrics` (`visbuf_shade.slang`, `dxr_resolve.slang`).
  - **Verified:** `frame_tests.exe --suite=Wave4QaParity` (PASS), HTML WebGPU screenshots, and `Frame.exe` DX12/DXR screenshots (Circle + SplinePatch CAD & Organic in Render, Render+Isoparms, and Solid — clean neutral gray, zero cyan/blue).
- [x] **W4.2 — Procedural Plants: Copy -> Change to Palm Overwrites First Tree + Black Polygons (HTML + EXE)**
  - **Material Isolation (`native/src/scene/scene_store.cpp`):** Added `isMaterialUsedByOther` check in `evaluateCadGenerators` (`EntityKind::Plant`) and species-switch slot cleanup in `setPlantParams` so duplicating Oak and changing the copy to Palm allocates isolated `Palm Bark` / `Palm Foliage` materials instead of mutating Oak's shared materials in place; aligned Bark (`rough=91, bump=38, alphaMode=1`) and Foliage (`rough=77, bump=0, sss=100, alphaMode=2, alphaCutoff=24`) parameters with `index.html`.
  - **Zero Black Polygons (`native/shaders/dxr_pathtrace.slang`, `visbuf_shade.slang`, `native/src/render/material_system.cpp`):** Raised DXR alpha-cutout skips from 4 -> 32 (stepping strictly past `-surf.geoN`, fixing `TMin` / `primaryRayOrig` on skipped primary hits, and emitting studio env at cap instead of black shading), upgraded `traceShadowVisibility` from 2 -> 28 steps with `-hs.geoN` offset, removed binary-cutout glass transmission leak on `alphaMode == 2` in both `visbuf_shade.slang` and `dxr_pathtrace.slang`, and added mip-0 RGB edge dilation + alpha-weighted RGB mipmap generation in `generateMipChainRgba8`.
  - **Verified:** `frame_tests.exe --suite=Wave4QaParity` (PASS), `tests/procedural-trees.mjs` (all 16 HTML presets PASS), HTML WebGPU & real `Frame.exe` DX12/DXR Oak + duplicated-Palm and Oak close-up screenshots (distinct materials preserved, zero black polygons in Solid & Render).
- [x] **W4.3 — Car Model (`models/car.hash`) in EXE Render Mode: 44° Crease Artifacts & Uneditable Crease Angle (`Frame.exe`)**
  - **Material Mask Shift Fix (`native/src/scene/scene_store.cpp`, `native/src/app_frame/main.cpp`):** Incremented `meshPaletteRevision_` in `SceneStore::ensureDefaultMaterial()` and synchronized `assets.meshlets[i].materialTable = assets.canonical[i].materialPalette` inside `syncGpuMeshes()` so opening `models/car.hash` (or any multi-material HASH/GLB) never leaves GPU material tables off-by-1.
  - **Exact 44° Crease Normals (`native/src/geometry/canonical_mesh.cpp`):** Upgraded `CanonicalMesh::computeCreaseNormals` from pairwise incident-face checks to exact shared-edge Union-Find connected smooth groups matching `index.html` `polygonCreaseData`, eliminating spurious hard creases on smooth curved Car body panels (and curved Sweep/Extrude/Lathe meshes) below 44°.
  - **Live-Editable Crease Angle (`main.cpp`, `editor_ui.cpp`, `frame_ai_tools.cpp`, `procedural_plants.hpp/.cpp`, `scene_store.hpp`):** Added `resolveSelectedCreaseMeshes` covering `Mesh`, `Plant`, and `StockAsset` (all descendant meshes + multi-selection), wired live scrub + unified Undo/Redo + focus-loss rollback + GPU/DXR rebuild + persistence across Plant rebuilds / StockAsset reloads and `frameAI` (`scene.update` `creaseAngle`).
  - **Verified:** `frame_tests.exe --suite=Wave4QaParity` (PASS), `tests/polygon-crease-angle-browser.mjs` (auto + texture PASS), and `Frame.exe` DX12/DXR `models/car.hash` screenshots (Solid, Render 44°, Render 0° faceted, Render 180° smooth — exact tires/glass/signals/paint & smooth body).
- [x] **W4.4 — Full Selection & Hover Color Audit (`index.html` ↔ `Frame.exe`)**
  - Audited all palette/selection/hover/gizmo/tab/marquee/browser/spline colors side-by-side against `index.html`; updated `native/src/app_frame/main.cpp` (`splineCageColor` `#2e5a6a`, `splineTangentColor` `#6f8290`, unselected polygon/spline vertex alpha `255`, pure translucent `#ff7a14 @ 45%` / `#38d9ff @ 38%` polygon face fills without internal triangle outlines) and fixed inline color double-gamma in `native/shaders/line_overlay.slang`.
  - **Verified:** Visual `Frame.exe` screenshots + full `frame_tests.exe` (38/38 suites, 743,397 assertions PASS) + `frame_core_tests.exe` (31/31 CPU suites, 742,870 assertions PASS) + `tests/web-sync-contract.mjs` (PASS).

---

### Wave 5 — Native `Frame.exe` Scene Control Runtime (Option B) & Deep Click-Through Polish
- [x] **W5.1 — Implement On-Demand WebView2 Scene Control Runtime & Portable Live Simulation Bridge (HTML + EXE)**
  - **On-Demand System WebView2 Host (`native/src/ui/scene_control_host.hpp/.cpp`, `native/CMakeLists.txt`, `native/src/app_frame/main.cpp`):** Linked official `Microsoft.Web.WebView2` `1.0.4370.26` (`WebView2LoaderStatic.lib`, CRT-agnostic for both `/MD` and `/MT` standalone builds, 0 extra runtime DLLs) on an on-demand dedicated STA thread (`COINIT_APARTMENTTHREADED`) with 0 startup overhead until `Scene Control` is clicked, `--control` is passed, or a `.hash` with `frame.scene-control` `start: "ready"` is loaded. Serves the embedded Scene Control shell over HTTPS virtual host (`https://frame-control.local/index.html`) supporting ES Blob modules, named Web Workers, `ctx.api`/`ctx.call`/`ctx.frame`/`ctx.control.register`, and bidirectional `postMessage` bridging to native `CommandBus` (`programs.*`).
  - **Portable Live Simulation API (`index.html`, `native/src/editor/frame_ai_tools.cpp`):** Added `transform.setLiveBatch` (fast non-Undo local/world batch transform update in mm/deg with pre-mutation schema/finite/invertible validation) and `ctx.api` alias in both HTML and EXE, plus updated `programs.describe` with portable API guidance.
  - **Verified:** `tests/scene-control-panel-browser.mjs` (25/25 PASS), `tests/wave5-first-30-clicks-browser.mjs` (28/28 PASS), `frame_tests.exe --suite=Wave5SceneControlAndFirstClicks` (51/51 PASS — real WebView2 mounting `scenes/crystals.hash` `"Crystal studio"` + portable 3D-printer kinematic rig driving native `SceneStore` via `ctx.api.call('transform.setLiveBatch', ...)` with 0 Undo entries + `New` teardown), and standalone `Frame.exe --open=scenes\crystals.hash --ai-pipe`.
- [x] **W5.2 — First-30-Clicks Smoke Test, File-Mode Instance Top-Left Notice & Idle Shader Precompiler (HTML + EXE)**
  - **First-30-Clicks Regression Harness:** Added `tests/wave5-first-30-clicks-browser.mjs` (WebGPU Playwright) and `Wave5SceneControlAndFirstClicks` (`native/src/tests/main_tests.cpp`) covering primitive creation -> transform -> Quad/Single -> 2-stage Make Editable -> vertex edit -> spline edit -> Render mode -> Undo/Redo -> File-mode Instance reload -> idle shader precompiler -> portable Scene Control.
  - **File-Mode Instance Short Top-Left Notice (`index.html`, `native/src/app_frame/main.cpp`):** Replaced bottom `#frame-project-notice` for linked File-mode Instance updates with super-short top-left text (`Updated <filename>`, 2.5s auto-hide via `#frame-instance-notice` in HTML and `editorUi.showToast` in EXE) while preserving `#frame-project-notice` for root project conflicts/prompts. Verified in `tests/instance-files-browser.mjs` (61/61 PASS), `tests/project-files-browser.mjs` (12/12 PASS), and `tests/wave5-first-30-clicks-browser.mjs`.
  - **Idle Shader Precompiler with `%` (`index.html`, `native/src/render/{visbuf_renderer,dxr_accel,dxr_pathtracer,gpu_spline_patch,gpu_quad_patch}.*`, `native/src/ui/editor_ui.*`, `native/src/app_frame/main.cpp`):** Implemented interruptible sequential background shader precompiling displaying top-left `Shaders XX%` during idle in both HTML (12 WebGPU stages, isolated from `#frame-shader-progress`) and EXE (18 deferred DX12 PSOs on a low-priority worker thread with synchronous on-demand ensure if used early). Verified in `tests/shader-compile-status.mjs` (8/8 PASS), `tests/wave5-first-30-clicks-browser.mjs`, full `frame_tests.exe` (39/39 suites, 743,469 assertions PASS), `frame_core_tests.exe` (32/32 CPU suites, 742,918 assertions PASS), `tests/web-sync-contract.mjs` (PASS), and live `Frame.exe` screenshots.

---

### Wave 6 — Exhaustive User Operations Verification ([`USER_OPERATIONS_CHECKLIST.md`](./USER_OPERATIONS_CHECKLIST.md))
- [x] **W6.1 — Categories 1–3:** App Chrome/Titlebar/Cursors, File I/O & Drag-Drop, Views/Cameras/Navigation/Popups
  - **HTML Fixes:** Included `#frameDesktopLink` in `treeHeight()` fixed-bars height (`index.html`) so `#hud` never clips off-screen at narrow/short heights (`800×600`).
  - **EXE Fixes:** Aligned Win32 window titles (`Frame`, `Frame - <filename>`, `<View> | Frame` in `main.cpp`); added non-destructive `preferredTreeHeightDip_` clamping + `%LOCALAPPDATA%/Frame/ui_prefs.txt` persistence + adaptive short/HiDPI `#panels` min-height (`editor_ui.hpp/.cpp`, `main.cpp`); added `#panels` MMB drag-panning, fixed stray `IBeam` cursor over toolbar buttons during inline rename, added translucent modal backdrop behind `F1` Help blocking viewport click-through, and excluded `VK_F1` from cancelling modeling tools; reset all transient modeling tools on `New`/`Open` and recorded non-`.hash` files in Recent MRU; fixed 3MF/SVG/STEP multi-part merge to commit parent+children in 1 Undo/Redo + coalesced multi-file drag-drop merge into 1 Undo (`scene_store.*`, `extra_io.cpp`, `step_io.cpp`, `main.cpp`); added `<exeDir>/index.html` discovery and viewport camera preservation for HTML Player export; released screen-edge pointer lock immediately on `VK_ESCAPE` (`win32_window.cpp`).
  - **Verified:** `tests/wave6-cat1-3-browser.mjs` (55/55 PASS incl. HTML→Native→HTML HASH round-trip), `tests/help-f1.mjs`, `tests/file-controls.mjs`, `tests/recent-files.mjs`, `tests/pointer-lock.mjs`, `tests/detachable-views.mjs` (87/87), `tests/pro-w4a-html-player-share.mjs` (567/567), `tests/obj-import.mjs` (61/61), `tests/svg-import.mjs` (145/145), `tests/dxf-import.mjs` (260/260), `tests/step-import.mjs` (309/309), `tests/glb-orientation-browser.mjs`, `tests/solid-wire-browser.mjs` (36/36), `tests/surface-wire-pan-browser.mjs` (52/52), `tests/surface-wire-stability-browser.mjs`, `tests/plain-polygon-lines-browser.mjs` (65/65), `tests/html-player-navigation-browser.mjs`, `tests/wave5-first-30-clicks-browser.mjs` (28/28), `tests/web-sync-contract.mjs`, `test_io_roundtrip_matrix.exe` (432/432), `frame_core_tests.exe` (33/33 suites, 742,965 assertions), `frame_tests.exe` (40/40 suites incl. `Wave6Cat1To3Parity` 81/81, 743,550 assertions), and standalone `Frame.exe` (`ReleaseStandalone`) Quad & Pure Wireframe screenshots.
- [x] **W6.2 — Categories 4–6:** Object Selection & Marquee, Transform Gizmo/Snap/Quantize/Pivot, Coordinate Manager & Units/Rescale
  - **EXE Fixes:** Upgraded `rayPickAllEntities` & `ClickStackPicker` (`selection_tools.hpp/.cpp`) to preserve & cycle distinct `ActiveSymmetryOccurrence` hits (with live `collectEvaluatedOccurrences` fallback before GPU sync) and wired `ActiveSymmetryOccurrence` + visibility checks through both main and detached viewports (`main.cpp`); aligned multi-selection gizmo pivot in `TransformGizmo::computeFrame` to exact union world AABB center (`transform_gizmo.cpp`, `scene_store.hpp`); added `resolveViewDragPart` & `forcedPart` so `E`/`R`/`T` drive direct ortho spline/component drags without clobbering `lastGizmoOp_`, normalized `ScaleUniform` gain by `startUiScale_` for HiDPI, and wired missing `finishPivotGestureIfPending()` on `endSplineDrag`/`cancelSplineDrag`; cleared gizmo hover/temp pivot & all viewport `stackPicker`s on empty click / Escape / `New`/`Open` (`main.cpp`); implemented session-grouped live arrow editing with Escape revert & 1-Undo Enter/blur commit, fixed `suppressNextNumEditClick_` eating clicks after scrub/Escape, handled `input.focusLost` rollback inside `EditorUi::updateAndEmit` across all multi-selected roots, and added `SceneStore::hasDirtyTransforms()` / `computeLiveWorldTransform()` so `#hud` never caches stale pre-`evaluateHierarchy` transforms (`editor_ui.hpp/.cpp`, `scene_store.hpp`).
  - **Verified:** `tests/wave6-cat4-6-browser.mjs` (41/41 Hardware WebGPU PASS), `tests/object-click-selection.mjs` (182/182), `tests/selection-gizmo-browser.mjs`, `tests/object-marquee-browser.mjs`, `tests/symmetry-selection.mjs`, `tests/gizmo-coord-regressions-browser.mjs`, `tests/numeric-display-browser.mjs`, `tests/numeric-display.mjs`, `tests/pivot-feedback.mjs`, `tests/object-marquee.mjs`, `tests/selected-roots.mjs`, `tests/selection-gizmo-state.mjs`, `tests/web-sync-contract.mjs`, `frame_core_tests.exe` (34/34 CPU suites, 743,062 assertions), `frame_tests.exe` (41/41 suites incl. `Wave6Cat4To6Parity` 127/127 DX12+Yoga+CPU, 743,677 assertions), and standalone `Frame.exe` (`ReleaseStandalone`) Quad + `#hud` visual screenshot.
- [ ] **W6.3 — Categories 7–9:** Primitives & Stock/Plants, Parametric & CSG Generators (`SplinePatch`, `Extrude`, `Lathe`, `Sweep`, `Boolean`, `Unite`, `Instance`, `Symmetry`, `Cloner`), `Make Editable` & `Connect`
- [ ] **W6.4 — Categories 10–12:** Spline Drawing & Editing, Polygon Modeling Tools (`Line Cut`, `Bridge`, `Close Hole`, `Loop`, `Select Connected`, `Extrude`, `Delete`, `Soft Selection`), Objects Browser & Hierarchy
- [ ] **W6.5 — Categories 13–15:** Attributes Manager (All 27 Types), Materials / Material Editor / Textures / UV Viewer, Lighting / Camera / Path Tracer Rendering / Export
- [ ] **W6.6 — Categories 16–18:** Animation / Timeline / Curves / Morph / Physics, History (Undo/Redo) & Clipboard, Scene Doc / Scene Control / Help / Atomic Plugin
