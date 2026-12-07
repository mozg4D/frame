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
| **Wave 3** | Native EXE Core Interaction & Gizmo Parity: `Ctrl+A` performance, `Make Editable` (`C`) Solid→SplinePatch→Mesh in-place, Component hover highlight & reliable vertex picking, Spline tangent drawing/dragging, Ortho LMB marquee, Multi-view Gizmo & Sunlight visibility/picking/origin, Edge-on Disk picking, Objects Browser empty-click deselect (`W3.9` done) | `[~]` Next (W3.1–W3.8) |
| **Wave 4** | Rendering, Materials, Plants & Car Parity: Render mode Circle+SplinePatch cyan/blue fix, Plants copy-to-Palm shared foliage overwrite + black polygons, Car 44° Render creases + editable Car Crease Angle, Selection/hover color audit vs HTML | `[ ]` Pending |
| **Wave 5** | Native `Frame.exe` Scene Control Runtime (per chosen architecture below) + Deep Click-by-Click HTML↔EXE Parity Polish | `[ ]` Pending |
| **Wave 6** | Full End-to-End Execution of [`USER_OPERATIONS_CHECKLIST.md`](./USER_OPERATIONS_CHECKLIST.md) (Categories 1–18, HTML + EXE) across chats until 100% `[x]` | `[ ]` Pending |

---

## Architectural Proposal: Scene Control in `Frame.exe`

The user noted that Scene Control should also work natively in `Frame.exe`, likely independently from HTML if needed, and invited concrete architectural proposals.

### Current State
- **HTML (`index.html`):** Scene Control stores JS ESM modules in `.hash` `authorData` (`frame.scene-control`) and runs them in a same-origin popup window (`FrameSceneControl`), mounting arbitrary DOM via `ctx.control.register(mount)` and driving `window.frameCore` / `window.frameAI`.
- **Native (`Frame.exe`):** Already has `SceneControlProgramStore` + `ProgramFormulaPreflight` (declarative widgets + formula expressions over entity/material/field bindings stored in `.hash`) rendered inside Yoga UI, plus 141 `window.frameAI` JSON-RPC commands via `CommandBus` (`--ai-pipe` / `FrameAiBridge`). Currently has a floating modal with a `"Pop"` button.

### Immediate Step (Wave 1 — Done Regardless of Option)
- Remove the `"Pop"` button completely: clicking the Scene Control toolbar icon in `Frame.exe` immediately opens the standalone Scene Control OS window (matching HTML).
- Replace `"Codex"` with universal AI wording in both HTML and EXE (`index.html` Scene Control empty state + Help dialog, and `native/src/ui/editor_ui.cpp`).

### Three Options for Native Scene Control Runtime (Pick One for Wave 5)

| Option | How It Works | Pros | Trade-offs |
|---|---|---|---|
| **Option A1 — Native Declarative Widgets + Command Actions (Recommended for Zero-Bloat Pure Native)** | Extend existing `SceneControlProgramStore` so AI agents (via `--ai-pipe` / `.hash`) declare rich native Yoga panels: sections, sliders, numeric inputs (with diagonal scrub), checkboxes, dropdowns, color pickers, buttons, and live readouts bound to expressions + any `CommandBus`/`frameAI` command sequence. | 0 KB extra binary bloat; instant 0.05 ms native UI; 100% single-file `.exe`; already partially built and HASH-serialized. | Cannot execute arbitrary HTML/DOM JS panels from web `.hash` scenes (such as `scenes/crystals.hash`) without a separate native descriptor. |
| **Option A2 — Embedded QuickJS-NG + Native Yoga UI Builder (`ctx.ui` + `ctx.api`)** | Statically link QuickJS-NG (~400 KB C library) into `Frame.exe`. AI writes real JavaScript stored in `.hash` that runs in-process with direct access to `frameAI`/`CommandBus` + a native UI kit (`ui.slider`, `ui.button`, `ui.row`, `ui.plot`, `ui.text`) rendered by Yoga/Direct2D. | Real Turing-complete JS scripting & procedural generators inside `Frame.exe`; zero Chromium/WebView2; single-file `.exe`; fast startup. | Uses a native `ctx.ui` API instead of browser DOM, so HTML DOM panels still differ unless a thin DOM-subset adapter is added. |
| **Option B — On-Demand System WebView2 for Scene Control Window Only** | Keep the main editor 100% pure DX12/Yoga (zero WebView2 overhead at startup). Only when the user opens Scene Control (or loads a `.hash` with `start: ready`), host Windows' preinstalled Edge WebView2 inside the Scene Control OS window and bridge `window.frameAI` + core helpers over `postMessage` to `CommandBus`. | **100% `.hash` compatibility** with `index.html` Scene Control scenes (`scenes/crystals.hash` works identically in HTML and EXE); AI writes ONE Scene Control code for both! | Requires WebView2 runtime on Windows (preinstalled on Win11 / modern Win10); needs thin JS shim for `ctx.core` methods backed by `CommandBus`. |

> **Recommendation:** Implement **Option A1** upgrades cleanly (instant standalone native window + working declarative widgets/actions) AND ask the user whether they prefer **Option A2 (Embedded QuickJS-NG)** or **Option B (On-Demand WebView2 for 100% HTML `.hash` compatibility)** for full AI-written code execution in `Frame.exe`.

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
- [ ] **W3.1 — `Ctrl+A` Performance in Large/Test Scene (`Frame.exe`)**
  - Profile and eliminate the stall on `Ctrl+A` in the 500k test scene (and regular scenes): check `setSelection`, Objects Browser rebuild/scroll, `readSelectedCoords`, `boundsFlashOverlay`, `gizmo.buildDrawList`, and GPU selection flag upload. Target `< 50 ms` interactive response on 500k objects!
- [ ] **W3.2 — `Make Editable` (`C`) Two-Stage In-Place Conversion (`Frame.exe`)**
  - Match HTML `me()` contract exactly:
    - Pressing `C` on parametric solid (Cube, Sphere, Cylinder, Tube, Capsule, Cone, etc.) converts **in-place** (replacing the entity at the same hierarchy position/GUID/transform/material/selection, NOT spawning an extra duplicate!) into a `SplinePatch` with editable spline cage child.
    - Pressing `C` again on `SplinePatch` converts **in-place** into an editable polygon `Mesh`.
    - Single Undo cleanly restores the previous stage!
- [ ] **W3.3 — Component Hover Highlight & Reliable Vertex Picking (`Frame.exe`)**
  - Implement/fix live hover highlight in Vertex, Edge, and Polygon modes (matching exact HTML hover colors and visibility depth rules).
  - Fix intermittent vertex picking ("выбор вертексов происходит через раз"): audit hit radius, depth occlusion check, VisBuf/component ID sync, click vs drag threshold, and screen coordinate offset in single/quad/detached views.
- [ ] **W3.4 — Spline Tangent Drawing & Dragging Parity (`Frame.exe`)**
  - Match HTML `FrameSpline` tangent visualization and interaction 1:1:
    - Live tangent preview while clicking and dragging points in Spline Draw mode (symmetric/mirrored handles, exact handle line/dot colors, active point feedback).
    - Existing spline handle display (show handles for selected vertices/segments just like HTML, proper colors/sizes, mirrored/broken `Ctrl`/`Shift` drag behavior).
- [ ] **W3.5 — Orthographic Views LMB = Marquee Box Selection (`Frame.exe`)**
  - In Top, Right, and Front orthographic views (both main and detached windows), when LMB drag does NOT hit an active gizmo or draggable spline control, start marquee box selection (NOT `activeCam.pan`!). Middle-drag remains pan, matching HTML 1:1.
- [ ] **W3.6 — Gizmo Visible in ALL Views Simultaneously (`Frame.exe`)**
  - In Quad view (and across detached views), render the active transform gizmo AND active component/helper overlays in **every visible pane** (not only `activePaneIdx`), with per-pane camera-facing reflection signs and proper pane clipping, matching HTML!
- [ ] **W3.7 — Sunlight Origin `(0,0,0)`, Picking & Multi-View Visibility (HTML + EXE)**
  - Ensure adding Sunlight / Infinite Light places it at world `(0, 0, 0)` (check both HTML `infinitePlacement()` and EXE `scene.createLight`).
  - Render the Sunlight helper in ALL views (never hide when switching active view or in Quad view!).
  - Make Sunlight reliably pickable/selectable by clicking its helper in Perspective and Orthographic views!
- [ ] **W3.8 — Edge-On Disk Selection in Side Orthographic Views (HTML + EXE)**
  - Fix selecting a flat Disk (or planar mesh) when viewed edge-on in side/front/right ortho views: supplement triangle VisBuf picking with thin-edge / silhouette / segment proximity picking so edge-on planar geometry is always selectable.
- [x] **W3.9 — Objects Browser Empty-Space Click Deselect (`Frame.exe`)**
  - Implemented in `native/src/ui/editor_ui.cpp` (non-drag release `<= 3px` on empty Objects Browser area without Shift/Ctrl clears selection).

---

### Wave 4 — Rendering, Materials, Plants, Car & Visual Color Parity
- [ ] **W4.1 — Render Mode: Circle + SplinePatch Turns Cyan/Blue (HTML + EXE)**
  - Reproduce: turn on Render (Path Tracer), create Circle + SplinePatch -> diagnose why surface renders blue/cyan (check material ID / color tint / selection highlight bleed / normal / uninitialized buffer in `dxr_pathtrace.slang`, `visbuf_renderer.cpp`, and `index.html`) and fix!
- [ ] **W4.2 — Procedural Plants: Copy -> Change to Palm Overwrites First Tree + Black Polygons (HTML + EXE)**
  - Fix `scene_store.cpp` (`plantMatBindings_`) so duplicating a Tree and changing preset (e.g. Oak -> Palm) NEVER mutates the original tree's shared foliage/bark material in place; isolate/rebind cleanly and check HTML too!
  - Diagnose and fix **black polygons** on Trees (check two-sided normals, backface winding, alpha-cutout depth/shadow ray self-intersection, SSS / foliage material shading in both VisBuf and DXR Path Tracer, and HTML WebGPU!).
- [ ] **W4.3 — Car Model (`models/car.hash`) in EXE Render Mode: 44° Crease Artifacts & Uneditable Crease Angle (`Frame.exe`)**
  - Reproduce opening Car in `Frame.exe` + switching to Render mode -> diagnose why smooth surfaces under 44° show hard creases (check `computeCreaseNormals` / DXR vertex normal lookup / `StockAsset` vs `Mesh` normal path / HASH load crease recomputation).
  - Fix editing `Crease Angle` on the Car (both as Stock Asset if applicable and as editable Mesh in Attributes Manager -> must live-update normals in both Solid and Render views with Undo!).
- [ ] **W4.4 — Full Selection & Hover Color Audit (`index.html` ↔ `Frame.exe`)**
  - Compare every single highlight color side-by-side: selected object flash/outline, selected/hovered vertices, selected/hovered edges, selected/hovered polygons, spline curve/cage/active-handle colors, Objects Browser selected/hover rows, active tab accent, marquee border, gizmo idle/hover opacity & axis hues.

---

### Wave 5 — Native `Frame.exe` Scene Control Runtime & Deep Click-Through Polish
- [ ] **W5.1 — Implement Chosen Native Scene Control Runtime** (Option A1 / A2 / B per user preference; keep standalone window & HASH persistence rock solid).
- [ ] **W5.2 — First-10-Clicks Smoke Test & Regression Harness**
  - Automated end-to-end "First 30 Clicks" smoke test in both Playwright (`index.html`) and native `Frame.exe` covering create primitive -> select -> move/rotate/scale -> quad view -> make editable -> vertex/edge/poly hover & pick -> spline draw & tangent drag -> render mode -> undo/redo.

---

### Wave 6 — Exhaustive User Operations Verification ([`USER_OPERATIONS_CHECKLIST.md`](./USER_OPERATIONS_CHECKLIST.md))
- [ ] **W6.1 — Categories 1–3:** App Chrome/Titlebar/Cursors, File I/O & Drag-Drop, Views/Cameras/Navigation/Popups
- [ ] **W6.2 — Categories 4–6:** Object Selection & Marquee, Transform Gizmo/Snap/Quantize/Pivot, Coordinate Manager & Units/Rescale
- [ ] **W6.3 — Categories 7–9:** Primitives & Stock/Plants, Parametric & CSG Generators (`SplinePatch`, `Extrude`, `Lathe`, `Sweep`, `Boolean`, `Unite`, `Instance`, `Symmetry`, `Cloner`), `Make Editable` & `Connect`
- [ ] **W6.4 — Categories 10–12:** Spline Drawing & Editing, Polygon Modeling Tools (`Line Cut`, `Bridge`, `Close Hole`, `Loop`, `Select Connected`, `Extrude`, `Delete`, `Soft Selection`), Objects Browser & Hierarchy
- [ ] **W6.5 — Categories 13–15:** Attributes Manager (All 27 Types), Materials / Material Editor / Textures / UV Viewer, Lighting / Camera / Path Tracer Rendering / Export
- [ ] **W6.6 — Categories 16–18:** Animation / Timeline / Curves / Morph / Physics, History (Undo/Redo) & Clipboard, Scene Doc / Scene Control / Help / Atomic Plugin
