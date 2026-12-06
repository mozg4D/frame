# Frame Feature & UI/UX Diagnostic Parity Matrix (`index.html` ↔ `WASM` ↔ `Frame.exe`)

> **Legend:** `PASS` = matches authoritative spec & verified | `BROKEN` = present with functional/visual bugs | `DIVERGENT` = differs from HTML UX/UI or contains non-HTML bloat | `FAKE` = shortcut/special-case fitting heuristic to remove | `MISSING` = absent | `WISHLIST` = deferred to [`wishlist.md`](./wishlist.md) | `WEB-ONLY` = intentionally browser WebGPU runtime only

---

## 1. UI Chrome, Layout, Fonts & Colors

| Area | Feature / Contract | HTML (`index.html`) | WASM | Native (`Frame.exe`) | Root Cause / Notes |
|---|---|---|---|---|---|
| Typography | Global font `14px/16px` monospace (`ui-monospace,Menlo,Consolas,monospace`) | `PASS` | — | `PASS` | `DirectWriteTextAtlas` `lineHeightPx(14)=16` + `GetMetrics` baseline & `14.0f` UI scale (`Wave5UiIconsMaterialParity` 51/51 PASS) |
| Text Editing UI | Caret & input hover | `PASS` | — | `PASS` | DirectWrite caret `14.0f*sc` rect (no `"|"` glyph shift) + `#1e1e1e` hover box removed from numeric inputs |
| Error Color | Red name override `#ff5555` | `PASS` | — | `PASS` | `entityPaletteColor` uses `palette::kErrorRed` (`#ff5555`) |
| Marquee Box | Transparent fill, `1px solid #6394ff` border | `PASS` | — | `PASS` | All viewport, Curves & Objects Browser marquees use `fill=0` + `1px #6394ff` border |
| Tab Strip | 6 tabs (after Shaders removal), `32×32`, top-rounded `6px 6px 0 0`, `#8fb8ff` top line | `PASS` | — | `PASS` | 6-tab `PanelTab` enum (`Attributes..Plugins`), `topOnlyRadius` + `#111` actions + `#treeResize` 6px seam (`Wave5UiIconsMaterialParity` PASS) |
| `#filebar` | Hover menus on `#btnOpen` (Recent) / `#btnSave` (8 formats), left-click Save direct | `PASS` | — | `PASS` | Direct Open/Save clicks + 180ms-grace hover `"recents"` & 8-item `"save-formats"` + drag-release |
| `#modelbar` | `#btnRender` `9×9` `#c5c5c5` corner + downward drag `>=5px` Target popup | `PASS` | — | `PASS` | `cornerTriangle = round(9*scale)` on `Camera` button + drag-down `>=5px` opens `CreateTarget` menu |
| `#toolbar` | `#btnUV` toggles 3D UV projection mode | `PASS` | — | `PASS` | `EditorHostEvent::ToggleUvProjectionMode` + `uvProjectionMode` 3D box preview when non-authored-UV mesh selected |
| `#timeline` | `padLeft=2`, playback speed (`frame`/`1×`), `#a4a4a4` `/` with `1px` margin, `14px` | `PASS` | — | `PASS` | Live `playbackSpeed_` indicator (`frame`/`Nx`), `#a4a4a4` `/` with `1px` margins, `14.0f` font |
| `#units` | `14px`, Unicode minus `−` (`U+2212`) | `PASS` | — | `PASS` | `14.0f` font + `−` (`\xE2\x88\x92`) buttons |
| `#hud` (Coord Mgr) | `padding:2px 1px 1px`, `16px` rows, `14px`, animated header pill buttons | `PASS` | — | `PASS` | `16dip` PSR rows, `14.0f` font, animated-only `[role=button]` `position`/`rotation`/`size` pills |

## 2. SVG Icons & Palette

| Area | Feature / Contract | HTML (`index.html`) | WASM | Native (`Frame.exe`) | Root Cause / Notes |
|---|---|---|---|---|---|
| Radial-gradient SVGs | `TabMaterialMgr`, `TabMaterials` (4 spheres), `ShadingSolid`, `ShadingRender` | `PASS` | — | `PASS` | `ID2D1RadialGradientBrush` + `<radialGradient>` parser in `svg_icon_atlas.cpp` (`Wave5UiIconsMaterialParity` PASS) |
| Sampling & Crispness | Crisp 1:1 DPI SVG rendering | `PASS` | — | `PASS` | `ui_sdf.slang` uses `gSampPointClamp` for icons + aliased D2D mode for `TabPlugins`/`Control` |
| `ViewOpen` Icon | `#777` idle / `#aaa` hover | `PASS` | — | `PASS` | `svg_icons.hpp` white base tinted `#777` idle / `#aaa` hover |
| Plant Preset Icons | 16 green (`#a4b3a0`) 24×24 icons on transparent `32×32` hoverable tiles | `PASS` | — | `PASS` | Full-bleed `marginLeft/Right=-4` 8×2 `32×32` `addIconButton` grid with `#4d4d4d` hover in Attributes |
| Missing Native SVGs | 11 plugin icons, white `X` slot overlays (`20×20`/`14×12`), `16×16` Curves close | `PASS` | — | `PASS` | Added `Plugin3dPrinter`..`PluginOptics`, `TexClearLarge`, `TexClearSmall`, `CurvesClose` & verified via `testRasterizeIconCpu` |
| Object Palette | `frameObjectPalette` 12 family hues | `PASS` | — | `PASS` | Exact hex match including `kErrorRed` (`#ff5555`) & `kPlugin` (`#8bb7a9`) |

## 3. Material Editor, Materials Shelf & Textures

| Area | Feature / Contract | HTML (`index.html`) | WASM | Native (`Frame.exe`) | Root Cause / Notes |
|---|---|---|---|---|---|
| Material Editor Name | **NO material name field in Material Editor** | `PASS` | — | `PASS` | `#matName` removed from `MatEditor`; rename stays on Shelf double-click (`Wave5UiIconsMaterialParity` PASS) |
| Material Editor Rows | Exact 8 rows (`Emissive`, `Roughness`, `Metalness`, `Transparency`, `Normal +Y/−Y`, `IOR`, `SSS`, `SSS radius`) + `AO` (no input, hidden unless UV) | `PASS` | — | `PASS` | Retired bogus MetalRough/Alpha/HeightBump/AO-input fields; added always-visible `+Y`/`−Y` + `#inpBump` & UV-gated `AO` |
| Material Editor Grid | `padding:4px`, `53×53` preview, `26×22` `#btnLoadTex`, `14px` H/S/L, `16px` swatch, `margin-top:7px`, `105×48` `.me-pal` (`#fff` hover), `5-col` param grid, `[data-asset]` X + `10px` channel badge, `−Y` disabled without map | `PASS` | — | `PASS` | `ui_sdf.slang` `shadeMaterialSphere`, `#fff`-hover `.me-pal`, `TexClearLarge`/`TexClearSmall` + `10px` `R/G/B/A/L` badges |
| Materials Shelf | `63×82` card, `53×53` sphere, `14px` name, `Default` ALWAYS hidden, Ctrl/Shift multi-select | `PASS` | — | `PASS` | `Default` always hidden, `63×82` cards, `53×53` transparent spheres (`darkPreviewBg=false`), Ctrl/Shift multi-select & inline rename |
| Textures Tab | Flush 4-col `64×64` grid (`0` padding/gap), DnD-only apply | `PASS` | — | `PASS` | Header bar removed, flush `64×64` drag-only grid with `#8fb8ff` selection outline |

## 4. Shaders Tab, Curvature / Retopology & Quad Remesh

| Area | Feature / Contract | HTML (`index.html`) | WASM | Native (`Frame.exe`) | Root Cause / Notes |
|---|---|---|---|---|---|
| Curvature & Retopology / Quad Remesh | Move to `wishlist.md`, remove Shaders tab & runtime clutter, **KEEP `ICO_SHADERS` / `TabShaders` icon** | `WISHLIST` | `WISHLIST` | `WISHLIST` (`PASS` tab removed) | Deferred to `wishlist.md` §5; Native `PanelTab::Shaders` removed while `IconId::TabShaders`, `CurvatureShader`, `QuadPatchShader` remain preserved (`Wave5UiIconsMaterialParity` PASS) |
| Future Shaders UX Notes | Drag ghost centered under mouse + click-to-apply on selected object | `WISHLIST` | — | `PASS` | Documented in `wishlist.md`; Material swatch drag verified centered via `#dragInfo { transform: translate(-50%, -50%) }` |

## 5. Objects Browser, Attributes Manager, Curves & Popups

| Area | Feature / Contract | HTML (`index.html`) | WASM | Native (`Frame.exe`) | Root Cause / Notes |
|---|---|---|---|---|---|
| Objects Browser | `16×16` tags (full circle mat, multiple mats, transparent `UV`), `#5a8aff` drop line, dynamic name/tag pan | `PASS` | — | `PASS` | Multi-mat `16×16` circular tags, transparent `UV`, `1px` `M`/`C`/`Q` hover/sel borders, `#5a8aff` drop line + `.material-drop`, HTML row name/tag layout |
| Attributes Manager | Exact fields/labels/defaults for all 27 types + Morph tag (`70px` inputs) | `PASS` | — | `PASS` | Exact labels/fields for all 27 types (`Light` Kelvin/intensity%/angular size, `Sweep` `movement`, `Symmetry` `Morph symmetry`, `Cloner` spline `step/offset/align`, `Camera`, `Mesh` Line Cut/Soft Sel/Crease, `Morph` pose rows, multi-mismatch guard) |
| Plugins Tab | Pure 8-col `32×32` grid of 11 plugin icons | `PASS` | — | `PASS` | Replaced text list with 8-col `32×32` 11-icon grid (`plugins/index.json` order) invoking `plugins.create` |
| Curves Editor | `1px` `#000` divider, no header bar, floating `×` & pills, `16px` `#1b1b1b` bottom track strip | `PASS` | — | `PASS` | `1px #000` divider (`±3px` hit), `17dip` min height, floating `CurvesClose` & `11px` `Time/2D/3D` pills, shared `16px #1b1b1b` track strip |
| Popups & Viewports | Clean `Help` (`#1d1d1d`, no chrome), clean `UV Viewer`, clean `Scene Control`, no viewport top-left text badge | `PASS` | — | `PASS` | Detached top-left badges removed, clean `Help` (`#1d1d1d` HTML copy), clean `UV Viewer` (`#uv-hud` only), clean `Scene Control` (`programs()` widgets / HTML empty copy) (`frame_tests.exe` 35/35 `failures=0`) |

## 6. Geometry, Splines, Plants, Unite, Boolean & Plugins

| Area | Feature / Contract | HTML (`index.html`) | WASM | Native (`Frame.exe`) | Root Cause / Notes |
|---|---|---|---|---|---|
| `Unite` | Pure general volumetric SDF + Hermite Dual Contouring — ZERO fake/special-case fitting | `PASS` | `PASS` | `PASS` | All fake/primitive-fitting special cases removed across JS/WGSL, WASM (`build-unite.mjs`), & `mesh_unite.cpp`; rebuilt `wasm/frame-core.wasm` & `Frame.exe`; `frame_tests.exe` (35/35), `pro-w3b-web-native-wasm-parity.mjs` (219/219), `unite-generator.mjs`, & `unite-quality-gpu.mjs` PASS |
| `Boolean` | Two spheres drag Union/Subtract/Intersect without failing or ghosting isoparms | `PASS` | `PASS` | `PASS` | HTML `refineEdgeEdge` tolerance & live `FrameSpline.flush` visibility sync fixed (`boolean-sphere-drag.mjs` 30/30 + `boolean-patch-feedback`/`isoparms`/`kernel` PASS); WASM/Native parity verified via `pro-w3b-web-native-wasm-parity.mjs` (219/219), `wasm-contract-matrix.mjs` (230/230), `pro-w4b-wasm-api-matrix.mjs` (420/420), & `frame_tests.exe` (35/35) |
| `SplinePatch` (Sphere) | CAD vertex drag smooth (no polygon jumping); Organic true G1 Gregory (no creases on collinear tangents) | `PASS` | — | `PASS` | CAD live-drag `inPlace` lock & Organic Chiyokura–Kimura G1 Gregory in `index.html`, `spline_rmf_ribbon.slang`, & `spline_patch.cpp`; `FullCoreDx12Sync009OrganicIsoparmsAndGlass` (10/10), `fast-spline-patch-browser.mjs` (19/19), & `spline-patch-surface-formula.mjs` (42/42) PASS |
| `Tube -> Make Editable` | Lifting top cap vertex deforms cap cleanly, hollow bore stays open | `PASS` | — | `PASS` | 4 top + 4 bottom radial spokes in HTML `me()`, `frame_parametric.cpp`, & `primitives.cpp`; `Wave2CoreParity`, `creation-sanity-browser.mjs`, & `tube-editable-cap.mjs` PASS |
| `Spline` Creation Plane | Persp/Top -> XZ (+ Persp compensating pivot), Right -> XY, Front -> YZ; Freehand Persp -> camera plane | `PASS` | — | `PASS` | `splineCreationFrameAndPivot` + camera-plane freehand in `command_bus.cpp`/`editor_ui.cpp`/`main.cpp`; `Wave2CoreParity` PASS |
| `Spline` Selection | Click & Alt-marquee select visible splines in viewport | `PASS` | — | `PASS` | Object-mode `pickVisibleSplineWorldPoint` vs `VisBuf` depth & `collectMarqueeVisibleSplines` in main/detached views; `pickSplineControl` restricted to component modes |
| `Default` Material & Plants | `materials[0]` immutable `Default`; Tree->Sphere stays `Default`; full botanical `FramePlants` | `PASS` | — | `PASS` | Immutable `materials_[0]` (`ensureDefaultMaterial()`), stop auto-assigning `[0]` on primitives, & full `FramePlants` foliage/bark PNGs in `procedural_plants.cpp`; `Wave2CoreParity` PASS |
| `3d-printer` Plugin | Created at coordinate `(0, 0, 0)` | `PASS` | — | `WEB-ONLY` | Spawn origin `(0, 0, 0)` & volume `[0..1000] mm` (`pivot: [0,0,0]`); 6 `3d-printer` regression tests PASS |

## 7. Rendering, Views & Interaction

| Area | Feature / Contract | HTML (`index.html`) | WASM | Native (`Frame.exe`) | Root Cause / Notes |
|---|---|---|---|---|---|
| Pure Wire / Pure Isoparms | Zero flicker in Persp & Ortho | `PASS` | — | `PASS` | Dedicated cleared `wireDepthBuf` + opaque `psoLineMeshSeeThrough_` (`GREATER_EQUAL` + opaque `alpha=1.0`), cone-cull/Hi-Z disabled in Pure Wire/Iso, valid Enhanced Barriers, & Pass-2 offsets (`Wave3RenderAndNavParity` 8-frame Persp & Ortho Top PASS) |
| Isoparms Display | Visible classified isoparms on all primitives (`Sphere`, `Cylinder`, `Tube`, `Capsule`, etc.) | `PASS` | — | `PASS` | All 10 `primitives::make*` meshes & `frame_parametric.cpp` populate `triEdgeFlags`, Pass-2 `drawMeshletsBuf_` offset + `SYNC_PIXEL_SHADING` barriers (`Wave3RenderAndNavParity` 119/119 PASS) |
| MMB Quad-View Toggle | `<= 350 ms`, `<= 72 CSS px` (`<= 180 ms`) or `<= 24 CSS px` (`180..350 ms`) | `PASS` | — | `PASS` | `Win32Window::isQualifyingMiddleClick` with DPI scaling & raw-input pointer-lock drift tracking (`Wave3RenderAndNavParity` PASS) |
| Gizmo Viewport Rotation | Clockwise/CCW drag matches object rotation across all projections | `PASS` | — | `PASS` | Unified 3D plane-ray `atan2` + multi-turn unwrap across Persp/Top/Right/Front, Ortho Object `P`/`SR`, `205/410` DIP radial rings, active-drag guide/angle label, & gesture-based `P/L` (`Wave4GizmoInputMenusParity` PASS; `suites=34 assertions=1965453 failures=0`) |
| Snapping (`S` / `Q`) | 10 CSS px tolerance, adaptive `snapGuideStep`, subtle grid/line feedback, no self-snap | `PASS` | — | `PASS` | `10` DIP vertex/grid snap + post-constraint gate, no cursor fallback, component/spline self-snap exclusion, cyan snap box removed, Persp snap guide grid/ticks & distance labels, Scale Q/S (`Wave4GizmoInputMenusParity` PASS) |
| Auto Pivot | Farthest of 8 corners of unified world AABB from camera eye; preserves pivot rotation; works in component mode | `PASS` | — | `PASS` | `SceneStore::autoPivotSelected` & `"scene.autoPivot"` measure unified world AABB farthest corner from camera eye, preserve pivot rotation, handle Symmetry inverse, & skip duplicate Undo (`Wave4GizmoInputMenusParity` PASS) |
| Numeric Input & Scrub | Universal diagonal scrub, full math formulas (`pi, sqrt, sin, ^, %`), sane bounds, proper caret/selection | `PASS` | — | `PASS` | `ExprParser` (`4096` chars, `pi/e/tau/phi`, 30 functions, smart `,`, `^`/`**`/`%`), finite + Gear/Pulley/Tube/Capsule/CamRes bounds, `formatCompactNumber` fix, DirectWrite caret/selection rect, universal 6-DIP diagonal numeric & enum scrub (`Wave4GizmoInputMenusParity` PASS) |
| Context Menus | Exact HTML gated menus (ZERO `"Delete"` items) | `PASS` | — | `PASS` | Removed all `"Delete"` & invented Object/MatList menus; exact HTML Browser, Material/Morph tag, Viewport Spline/MeshComponent (`hasBoundaryHole`), Motion Keyframe, Texture ORM, gated 3-item Animation, Curves, & Morph pose menus (`Wave4GizmoInputMenusParity` PASS) |
| Hotkeys | `1/2/3` modes, `E/R/T` op, `I` invert, `U` connected, `P/L` hold/toggle, `Space` play, `Backspace`, `Arrows`, detached sync | `PASS` | — | `PASS` | Unified `handleViewportShortcut` across main & detached windows (`1/2/3`, `E/R/T`, `I`, `U`, `F`, `C`, `Q/S/W/Z/P/L`, `Space`, `Backspace/Delete`, arrows, `Ctrl+S`/`Ctrl+Alt+S`/`Ctrl+A/C/V/D`), `Escape` priority, & popup/Curves/Browser nav (`frame_tests.exe` 34/34 PASS) |

## 8. Plugins, I/O & `window.frameAI` API

| Area | Feature / Contract | HTML (`index.html`) | WASM | Native (`Frame.exe`) | Root Cause / Notes |
|---|---|---|---|---|---|
| 11 WebGPU Plugins | `3d-printer`, `atomic`, `mill`, `thermal`, `structural`, `circuit`, `cfd`, `magneto`, `cut`, `rf`, `optics` | `PASS` | — | `WEB-ONLY` (`PluginHost` metadata + UI grid) | JS/WebGPU plugins stay Web-only; `3d-printer` `[0,0,0]..[1000,1000,1000]` origin & `(0,0,0)` pivot; `pro-w3d-plugins-contract.mjs` (231 PASS / 0 FAIL / 10 SKIP), `plugin-infrastructure.mjs --headless`, & all 7 active `3d-printer/tests/index.mjs` section/bead checks PASS (`perimeters.mjs`/`corpus.mjs`/`performance.mjs` remain deferred offset-planner specs per `plugins/3d-printer/AGENTS.md`); Native manifests & 8-col UI icon grid supported |
| 11 I/O Formats + HASH + HTML Player | STL, OBJ, GLB/glTF, PLY, VTK, 3MF, STEP, SVG, DXF, HASH v1, HTML Player, Share URL | `PASS` | `PASS` | `PASS` | Bidirectional HASH verified; SVG case-insensitive fix shipped |
| `window.frameAI` Shared Contracts | 121 HTML / 141 Native commands + shared contract suite | `PASS` | `PASS` | `PASS` | `web-shared.mjs --headless` (414 PASS / 0 FAIL / 2619 assertions), `native-shared.mjs` (507 PASS / 0 FAIL / 3022 assertions), `native-shared.mjs --desktop --binary=Frame.exe` (539 PASS / 0 FAIL / 3147 assertions), & `pro-w3b-web-native-wasm-parity.mjs` (219/219 PASS, 0 missing schemas) |
