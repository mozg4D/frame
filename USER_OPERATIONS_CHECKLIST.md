# Frame Exhaustive User Operations QA Checklist (`index.html` & `Frame.exe`)

> **Purpose:** Every concrete operation a user can perform in Frame, tested step-by-step against canonical `index.html` behavior in **both** Web (`index.html`) and Native (`Frame.exe`).
>
> **Legend:** `[ ]` Not yet audited | `[~]` Partially verified / bug open | `[x]` Tested & verified working identically | `[N/A]` Intentionally not applicable to that target.
>
> **Rule:** Never mark an item `[x]` from memory or code reading alone — execute the operation (automated browser/native test or live interactive check), verify visual & state output, fix any discrepancy, and record brief evidence/commit notes.

---

## 1. Window Chrome, Layout, Splitters & Cursors

| ID | User Operation | Expected Behavior | HTML | EXE | Notes |
|---|---|---|---|---|---|
| `OP-01.01` | Launch app & check window titlebar color | Titlebar matches PWA `#000000` dark chrome; window title shows `Frame` or `Frame - <filename>` | `[x]` | `[x]` | W6.1 HTML (`wave6-cat1-3-browser.mjs`: `#000000` + title); EXE (`Wave6Cat1To3Parity`: real Win32 `DWMWA_CAPTION_COLOR=#000000` + `Frame` / `Frame - <filename>`) |
| `OP-01.02` | Resize main window (narrow, tall, maximized, HiDPI) | Sidebar, viewports, timeline, and `#hud` stay crisp without overlapping or clipped controls | `[x]` | `[x]` | W6.1 fixed HTML `#frameDesktopLink` height in `treeHeight()` (`wave6-cat1-3-browser.mjs` 4 sizes); EXE adaptive short/HiDPI `#panels` min-height (`Wave6Cat1To3Parity` 6 sizes incl. 1.5x/2.0x) |
| `OP-01.03` | Drag `#tabstrip` / `#treeResize` up and down | Cursor shows `ns-resize`; dragging anywhere on seam or empty `#tabstrip` smoothly resizes Objects Browser vs lower panel; preference persists | `[x]` | `[x]` | W6.1 HTML (`wave6-cat1-3-browser.mjs`: `ns-resize` + reload persistence); EXE (`Wave6Cat1To3Parity`: `SizeNS` + non-destructive clamp + `%LOCALAPPDATA%/Frame/ui_prefs.txt`) |
| `OP-01.04` | Switch all sidebar tabs (Attributes, Objects, MatEditor, Materials, Textures, [Plugins in HTML only]) | Active tab shows `#8fb8ff` top line & `#1d1d1d` bg; EXE hides Plugins tab; HTML shows only `atomic` | `[x]` | `[x]` | W6.1 HTML (`wave6-cat1-3-browser.mjs`, 6 tabs, `atomic` only); EXE (`Wave6Cat1To3Parity` + `Frame.exe` screenshots, 5 tabs) |
| `OP-01.05` | Hover & scrub numeric inputs/labels everywhere | Hover shows `nesw-resize` diagonal cursor; active scrub keeps `nesw-resize`; click-to-type shows `text` (`I-beam`) cursor | `[x]` | `[x]` | W6.1 HTML (`wave6-cat1-3-browser.mjs`); EXE (`Wave6Cat1To3Parity` `SizeNESW` / `IBeam`) |
| `OP-01.06` | Hover buttons, menus, splitters, Objects Browser drag targets, panning areas | Exact matching cursor everywhere (`pointer`, `ns-resize`, `grab`/`grabbing`, valid/invalid drop cursors) | `[x]` | `[x]` | W6.1 HTML (`wave6-cat1-3-browser.mjs`); EXE fixed stray `IBeam` on toolbar during rename + added `#panels` MMB pan (`Wave6Cat1To3Parity`) |
| `OP-01.07` | Press `F1` anywhere outside text input | Opens clean Help dialog (`#1d1d1d`, no "Codex" branding, Escape/click outside closes) | `[x]` | `[x]` | W6.1 HTML (`help-f1.mjs` + `wave6-cat1-3-browser.mjs`); EXE modal backdrop blocks click-through & `F1` doesn't cancel tools (`Wave6Cat1To3Parity`) |

---

## 2. File Operations, Drag-and-Drop & Persistence

| ID | User Operation | Expected Behavior | HTML | EXE | Notes |
|---|---|---|---|---|---|
| `OP-02.01` | Click `New` | Resets scene, materials, selection, timeline, history, filename binding; clears viewport | `[x]` | `[x]` | W6.1 HTML (`wave6-cat1-3-browser.mjs` `#btnNew`); EXE (`clearToNewScene` transient tools reset + `Wave6Cat1To3Parity`) |
| `OP-02.02` | Click `Open` and load `.hash` | Loads scene, restores camera, hierarchy, materials, UVs, tags, animations, docs; title updates | `[x]` | `[x]` | W6.1 HTML (`wave6-cat1-3-browser.mjs` + `recent-files.mjs`); EXE (`Wave6Cat1To3Parity` + `HashCodecAndRealFiles` + `Frame.exe` `car.hash`) |
| `OP-02.03` | Hover `Open` -> Recent files menu -> click entry | Hover menu opens cleanly; clicking entry opens recent scene | `[x]` | `[x]` | W6.1 HTML (`recent-files.mjs`); EXE (`Wave6Cat1To3Parity` `"recents"` hover menu + non-hash MRU recording) |
| `OP-02.04` | Drag-and-drop `.hash` / `.stl` / `.obj` / `.glb` onto window | Shows **Open / Merge** choice overlay (does NOT silently replace); `Open` replaces, `Merge` appends in 1 Undo, `Escape` cancels | `[x]` | `[x]` | W6.1 HTML (`wave6-cat1-3-browser.mjs`); EXE fixed multi-part 3MF/SVG/STEP merge Undo+Redo + coalesced multi-file drop merge (`Wave6Cat1To3Parity`) |
| `OP-02.05` | Click `Save` (plain) & hover `Save` -> format menu (8 formats) | Plain Save writes `.hash`; hover dropdown exports `.hash`, `.stl`, `.obj`, `.glb`, `.ply`, `.vtk`, `.3mf`, `.html` Player | `[x]` | `[x]` | W6.1 HTML (`wave6-cat1-3-browser.mjs` + `pro-w4a-html-player-share.mjs`); EXE 8-format Save menu + HTML Player camera/exeDir fix (`Wave6Cat1To3Parity`) |
| `OP-02.06` | Import every supported format: `STL`, `OBJ`, `GLB/glTF`, `PLY`, `VTK`, `3MF`, `STEP`, `SVG`, `DXF` | Geometry, units, axis orientation, materials/colors, and UVs import cleanly | `[x]` | `[x]` | W6.1 HTML (`obj/svg/dxf/step-import.mjs`, `glb-orientation-browser.mjs`, `wave6-cat1-3-browser.mjs` STL/PLY/VTK/3MF); EXE (`test_io_roundtrip_matrix.exe` 432/432 PASS) |
| `OP-02.07` | Round-trip save `.hash` in HTML -> open in EXE -> save -> open in HTML | Identical hierarchy, transforms, pivots, splines, SplinePatches, materials, UVs, lights, cameras, animation | `[x]` | `[x]` | W6.1 cross-runtime HTML→`frame_core_bridge.exe`→HTML (`wave6-cat1-3-browser.mjs` + `web-sync-contract.mjs` + `Wave6Cat1To3Parity`) |
| `OP-02.08` | Click `Share` (`#scene=v1.`) | Copies/opens valid compressed Share URL (HTML) / Share link round-trips cleanly | `[x]` | `[x]` | W6.1 HTML (`wave6-cat1-3-browser.mjs` + `pro-w4a-html-player-share.mjs` 567/567); EXE (`Wave6Cat1To3Parity` + `pro-w4a-html-player-share.mjs`) |

---

## 3. Views, Projections, Navigation, Shading & Detached Windows

| ID | User Operation | Expected Behavior | HTML | EXE | Notes |
|---|---|---|---|---|---|
| `OP-03.01` | Perspective LMB drag (Orbit) | Orbits smoothly around cursor-anchored surface hit (or remembered plane / XZ guide) | `[x]` | `[x]` | W6.1 HTML (`wave6-cat1-3-browser.mjs`); EXE (`Wave6Cat1To3Parity` + `NavigationAndHoverDeterminism`) |
| `OP-03.02` | Perspective & Ortho MMB drag (Pan) | Pans immediately at press depth; keeps cursor anchored | `[x]` | `[x]` | W6.1 HTML (`wave6-cat1-3-browser.mjs`); EXE (`Wave6Cat1To3Parity`) |
| `OP-03.03` | Perspective & Ortho RMB drag & Mouse Wheel (Zoom) | Cursor-anchored zoom; completed right-drag suppresses context menu | `[x]` | `[x]` | W6.1 HTML (`wave6-cat1-3-browser.mjs`); EXE (`Wave6Cat1To3Parity` + `win32_window.cpp` `!dragged && !chorded_`) |
| `OP-03.04` | Perspective LMB+RMB chord (Look Around) | Rotates view in place with fixed eye; smooth rebase when either button releases | `[x]` | `[x]` | W6.1 HTML (`wave6-cat1-3-browser.mjs`, fixed eye verified); EXE (`Wave6Cat1To3Parity`, `lookAround` fixed eye invariant) |
| `OP-03.05` | Short Middle-Click -> toggle Single / Quad View | Restores pre-pan camera; toggles 4 panes (Persp, Top, Right, Front); active pane switches cleanly | `[x]` | `[x]` | W6.1 HTML (`wave6-cat1-3-browser.mjs`); EXE (`Wave6Cat1To3Parity` pre-pan restore + `Frame.exe --quad` screenshot) |
| `OP-03.06` | Ortho LMB drag (no gizmo/control hit) | Draws marquee selection box (NOT pan!) in Top, Right, and Front views | `[x]` | `[x]` | W6.1 HTML (`wave6-cat1-3-browser.mjs` + `selection-gizmo-browser.mjs`); EXE W3.5 ortho LMB marquee (`Wave3QaParityAndPerf` + `main.cpp`) |
| `OP-03.07` | Press `Z` (Frame Selection / Scene) | Frames selected objects (or whole scene if empty) without creating Undo; `Ctrl+Z` release doesn't fire `Z` | `[x]` | `[x]` | W6.1 HTML (`wave6-cat1-3-browser.mjs` bare Z + Ctrl+Z release guard); EXE (`Wave6Cat1To3Parity` + `keyPressedBareZ`) |
| `OP-03.08` | Cycle all 9 shading modes: Surface (`Solid`/`Render`/`Off`) × Lines (`Isoparms`/`Wire`/`Off`) | Independent per view; zero flicker in Pure Wire / Pure Isoparms; accurate line occlusion in Solid+Wire/Iso | `[x]` | `[x]` | W6.1 HTML (`wave6-cat1-3-browser.mjs`, `solid-wire`, `surface-wire-pan`, `surface-wire-stability`, `plain-polygon-lines`); EXE (`Wave6Cat1To3Parity`, `CoreDx12OrthoWireLightsAndPng`, `Frame.exe` Solid/Quad/Wire/Render) |
| `OP-03.09` | Click open-view button -> Detached Viewport window | Copies camera; independent shading/quad toggle; gizmo & edits sync; closing cancels only child input | `[x]` | `[x]` | W6.1 HTML (`detachable-views.mjs` 87/87 PASS); EXE (`<View> | Frame` titles, 4 open-view buttons, independent panes & clean close in `main.cpp`) |
| `OP-03.10` | Screen-edge pointer lock during navigation/scrub | Wraps smoothly at screen edge; releases cleanly on pointer up / Escape | `[x]` | `[x]` | W6.1 HTML (`pointer-lock.mjs` PASS); EXE (`win32_window.cpp` edge pointer lock + `VK_ESCAPE` immediate unlock + `main.cpp` nav/scrub) |

---

## 4. Object Selection, Click-Stack, Hover & Marquee

| ID | User Operation | Expected Behavior | HTML | EXE | Notes |
|---|---|---|---|---|---|
| `OP-04.01` | Click object in Perspective and Orthographic views | Selects nearest surface/curve; selection flash & color match HTML; gizmo appears in ALL views | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs`, `object-click-selection.mjs`); EXE (`Wave6Cat4To6Parity` DX12 Persp+Ortho VisBuf pick + `Frame.exe --quad` shot) |
| `OP-04.02` | Repeated click at same pixel over overlapping/transparent objects | Cycles through occluded/transparent stack and wraps | `[x]` | `[x]` | W6.2 HTML (`object-click-selection.mjs` 182/182 PASS); EXE (`Wave6Cat4To6Parity` DX12 WBOIT transparent front pick + `ClickStackPicker` cycling & wrap) |
| `OP-04.03` | `Shift+click` add / `Ctrl+click` toggle selection | Multi-selects cleanly; gizmo moves to combined pivot | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs`, `selected-roots.mjs`); EXE (`TransformGizmo::computeFrame` fixed to union world AABB center; `Wave6Cat4To6Parity`) |
| `OP-04.04` | Click empty viewport background | Clears selection & removes gizmo + hit caches in all views | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs`, `selection-gizmo-browser.mjs`); EXE (cleared hover/temp pivot/all `stackPicker`s in `main.cpp`; `Wave6Cat4To6Parity`) |
| `OP-04.05` | `Alt+LMB` drag marquee in Perspective; `LMB` drag marquee in Ortho | Draws `1px #6394ff` transparent box; selects hit geometry only; `Shift` adds, `Ctrl` toggles | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs`, `object-marquee-browser.mjs`, `selection-gizmo-browser.mjs`); EXE (`Wave6Cat4To6Parity` DX12 `marqueeSelectSync` + W3.5 Ortho LMB) |
| `OP-04.06` | `Ctrl+A` Select All (normal scene & 500k stress scene) | Instant (`< 50 ms`) without UI hang; selects all objects (or all components in component mode) | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs` Object + Vertex mode); EXE (`Wave3QaParityAndPerf` 500k `2.39 ms` + `Wave6Cat4To6Parity` Object + Component) |
| `OP-04.07` | Click edge-on Disk in Right / Front orthographic view | Reliably selects the edge-on planar Disk | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs` + `wave3-parity-browser.mjs`); EXE (`pickEdgeOnOrWireMeshEntity` visibility/Symmetry fix + `Wave6Cat4To6Parity`) |
| `OP-04.08` | Click Sunlight helper in Perspective & Ortho views | Reliably selects the Sunlight object | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs` + `wave3-parity-browser.mjs`); EXE (`Wave3QaParityAndPerf` + `Wave6Cat4To6Parity` Persp/Top/Front/Right) |
| `OP-04.09` | Click Symmetry reflected occurrence | Selects authored source while anchoring gizmo at clicked reflection with conjugated delta | `[x]` | `[x]` | W6.2 HTML (`symmetry-selection.mjs`); EXE (Symmetry `ClickStackPicker` + detached viewport wiring + generator fallback in `selection_tools.cpp`/`main.cpp`; `Wave6Cat4To6Parity` DX12+CPU) |

---

## 5. Transform Gizmo, Pivot Edit, Quantize, Snapping & Copies

| ID | User Operation | Expected Behavior | HTML | EXE | Notes |
|---|---|---|---|---|---|
| `OP-05.01` | Gizmo visible across ALL panes in Quad View & Detached Views | Gizmo draws simultaneously in Persp, Top, Right, Front with per-view camera-facing reflection | `[x]` | `[x]` | W3.6/W6.2 HTML (`selection-gizmo-browser.mjs`, `wave6-cat4-6-browser.mjs`); EXE (`Wave3QaParityAndPerf`, `Wave6Cat4To6Parity`, standalone `Frame.exe --quad` shot) |
| `OP-05.02` | Axis Move (X/Y/Z strips) & Plane Move (XY/XZ/YZ inner squares) | Smooth constrained translation; `Escape` cancels and restores exact pre-drag pose (0 Undo) | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs`, `gizmo-coord-regressions-browser.mjs`); EXE (`Wave6Cat4To6Parity` Axis X + Plane XZ + Escape 0 Undo) |
| `OP-05.03` | Axis Rotate (outer quarter arcs) in Persp & all Ortho views | Clockwise/CCW rotation matches mouse angle; radial 10°/5°/1° rings when Quantize active | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs`, `gizmo-coord-regressions-browser.mjs`); EXE (`Wave6Cat4To6Parity` Ortho RotateY + 10°/5°/1° radial bands) |
| `OP-05.04` | Axis Scale (extensions) & Uniform Scale (white center) | Linear scale relative to farthest bound; positive invertible clamp; immediate reversal without deadzone | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs`, `gizmo-coord-regressions-browser.mjs`); EXE (HiDPI `ScaleUniform` gain fix + `Wave6Cat4To6Parity` zero-deadzone min reversal) |
| `OP-05.05` | `Ctrl+drag` object on gizmo | Duplicates object + descendants & moves copy in 1 Undo; `Escape` cancels and removes copy | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs`); EXE (`Wave6Cat4To6Parity` Escape removes copy 0 Undo + release 1 Undo) |
| `OP-05.06` | Toggle `World` vs `Object` coordinate space (`W` / toolbar button) | Gizmo basis & Coordinate Manager switch accurately without shear accumulation | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs`, `gizmo-coord-regressions-browser.mjs`); EXE (`Wave6Cat4To6Parity` sheared matrix polar-orthonormal basis) |
| `OP-05.07` | Toggle & Hold `Pivot Edit` (`P` / `L`) + `Auto Pivot` | Moves/rotates pivot only without moving geometry; scale disabled; Auto Pivot picks farthest AABB corner | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs`, `pivot-feedback.mjs`); EXE (`endSplineDrag`/`cancelSplineDrag` pivot release fix + `Wave6Cat4To6Parity` tap/hold/AutoPivot) |
| `OP-05.08` | `Q` Quantize & `S` Vertex/Grid Snap (mutually exclusive) | Enabling `Q` disables `S` and vice versa; Move/Scale/Rotate snap cleanly without self-snap | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs`, `shading-snap-patch-regressions-browser.mjs` snap checks); EXE (`Wave6Cat4To6Parity` Q/S mutual exclusion, Persp ortho-step inherit, vertex snap) |
| `OP-05.09` | Hotkeys `E` (Move), `R` (Rotate), `T` (Scale) in Ortho direct drag | Last gizmo operation persists for direct ortho component drag | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs`); EXE (`resolveViewDragPart` + `forcedPart` direct ortho spline/component drag in `transform_gizmo.*`/`main.cpp`; `Wave6Cat4To6Parity`) |

---

## 6. Coordinate Manager, Numeric Editing, Display Units & Rescale

| ID | User Operation | Expected Behavior | HTML | EXE | Notes |
|---|---|---|---|---|---|
| `OP-06.01` | Inspect `#hud` Coordinate Manager layout | Headers (`position`/`rotation`/`size`) and all 9 X/Y/Z cells strictly aligned in 3 equal columns | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs` DOM rects); EXE (`Wave6Cat4To6Parity` Yoga 1.0x & 1.5x HiDPI rects + standalone `Frame.exe --quad` visual shot) |
| `OP-06.02` | Click numeric field -> type formula (`10+5*2`, `pi*10`, `sqrt(25)`) -> Enter | Evaluates expression accurately; commits 1 Undo; invalid input restores last value | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs`, `numeric-display-browser.mjs`); EXE (`Wave6Cat4To6Parity` `parseFiniteExpression` + live Yoga `#px` input + invalid restore) |
| `OP-06.03` | Focus & blur numeric field WITHOUT typing | Never writes back rounded display string (preserves exact Float64 value, 0 Undo) | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs`, `numeric-display-browser.mjs`); EXE (`Wave6Cat4To6Parity` bitwise Float64 preservation on Enter & blur, 0 Undo) |
| `OP-06.04` | Diagonal drag scrub on any numeric field / label | Shows `nesw-resize` cursor; smooth live update; `Escape` reverts; release commits 1 Undo | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs`); EXE (multi-select `focusLost` rollback + `suppressNextNumEditClick_` fix in `editor_ui.cpp`; `Wave6Cat4To6Parity` `SizeNESW`/Escape/release) |
| `OP-06.05` | Arrow keys / Mouse wheel on numeric field | Steps accurately with modifiers; each wheel tick commits cleanly | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs`); EXE (session-grouped live arrows + Escape revert + `hasDirtyTransforms()`/`computeLiveWorldTransform()` cache fix; `Wave6Cat4To6Parity`) |
| `OP-06.06` | Switch Display Units (`mm` / `cm` / `m`) | Changes displayed labels only, never mutates underlying scene coordinates | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs`, `numeric-display.mjs`); EXE (`Wave6Cat4To6Parity` bitwise world-transform invariance across `mm`/`cm`/`m`) |
| `OP-06.07` | Click Rescale `×10` (`+`) / `÷10` (`−`) | Scales selected roots about pivots (or all roots about world 0 when empty) in 1 Undo | `[x]` | `[x]` | W6.2 HTML (`wave6-cat4-6-browser.mjs`); EXE (`Wave6Cat4To6Parity` selected roots about pivot & empty selection about world 0 retaining empty selection in 1 Undo) |

---

## 7. Primitives, Stock Assets & Procedural Plants

| ID | User Operation | Expected Behavior | HTML | EXE | Notes |
|---|---|---|---|---|---|
| `OP-07.01` | Create every Solid Primitive: Cube, Sphere, Cylinder, Tube, Capsule, Cone, Plane/Disk, Torus, Hardware (Bolt/Nut/Washer) | Authored origin/pivot correct; **NO default UV tag created**; crisp Isoparms & smooth shading | `[x]` | `[x]` | W6.3 HTML (`wave6-cat7-9-browser.mjs`, `creation-sanity-browser.mjs` 553/553, `hardware-catalogue.mjs` 232/232); EXE (`frame_parametric.cpp` `hasAuthoredUv=false` post-normals fix, `editor_ui.cpp` Nut/Washer `angle approximation`; `Wave6Cat7To9Parity` + `Frame.exe` Bolt/Tube shots) |
| `OP-07.02` | Create every Curve Primitive: Square, Circle, Arc, Line, Helix, Text, Gear, Pulley | Follows active view projection plane (Persp compensating pivot); crisp curve rendering | `[x]` | `[x]` | W6.3 HTML (`wave6-cat7-9-browser.mjs`, `text-presets.mjs` 604/604); EXE (`frame_ai_tools.cpp` `view.set` Persp/Top/Right/Front mapping & Helix 20mm default; `Wave6Cat7To9Parity` + `native-shared.mjs --desktop` 540/540) |
| `OP-07.03` | Insert Stock **Car** -> view in Solid & Render -> edit **Crease Angle** | Blue paint + trim; smooth body panels at 44° with ZERO spurious hard creases in Render; Crease Angle editable live | `[x]` | `[x]` | W4.3 HTML (`polygon-crease-angle-browser.mjs` + WebGPU Car shots); EXE (`Wave4QaParity` + DX12/DXR Car Solid/Render 44°/0°/180° shots) |
| `OP-07.04` | Insert Stock **Human** -> switch poses | Faces local +X, clean materials & geometry | `[x]` | `[x]` | W6.3 HTML (`wave6-cat7-9-browser.mjs`); EXE (default `man`/`stand`, pose/gender switch in 1 Undo, child-hierarchy StockAsset bake; `Wave6Cat7To9Parity` + `Frame.exe` HumanManSit & HumanWomanWalk `+X` shot) |
| `OP-07.05` | Create **Plant** (Oak) -> duplicate -> change copy to **Palm** | First tree keeps Oak bark & foliage (NEVER overwritten!); second tree becomes Palm; ZERO black polygons in Solid & Render | `[x]` | `[x]` | W4.2 HTML (`procedural-trees.mjs` + WebGPU shots); EXE (`Wave4QaParity` + DX12/DXR Oak+Palm & Oak close-up shots) |
| `OP-07.06` | Test Plant attributes (all 16 presets, Seed, Day of Year, Growth, Density) | Seasonal foliage updates cleanly; Growth=0 -> empty geometry; smooth performance | `[x]` | `[x]` | W6.3 HTML (`wave6-cat7-9-browser.mjs`, `procedural-trees.mjs` 16/16); EXE (ground presets omit Bark, `Growth=0`/`Density=0` empty, `Seed 0..99999`, int `Day 1..365`, preset switch preserves params/name; `Wave6Cat7To9Parity` + `Frame.exe` Oak+Fern shot) |

---

## 8. Generators & Two-Stage `Make Editable` (`C`) / `Connect`

| ID | User Operation | Expected Behavior | HTML | EXE | Notes |
|---|---|---|---|---|---|
| `OP-08.01` | Create Cube -> press `C` (`Make Editable`) -> press `C` again | 1st `C`: **replaces** Cube in-place with `SplinePatch` + editable spline cage child. 2nd `C`: **replaces** `SplinePatch` in-place with editable polygon Mesh. Undo reverses cleanly step-by-step | `[x]` | `[x]` | W3.2 HTML (`spline-modeling-workflows.mjs`); EXE verified (`Wave3QaParityAndPerf` + `--quad` screenshot) |
| `OP-08.02` | `Make Editable` (`C`) on Sphere, Cylinder, Tube, Capsule, Cone, Torus | All convert in-place to `SplinePatch` -> `Mesh`; Tube top cap stays open & deforms cleanly | `[x]` | `[x]` | W3.2 HTML (`spline-modeling-workflows.mjs`); EXE verified (`Wave3QaParityAndPerf`, Tube hollow bore PASS) |
| `OP-08.03` | Create Circle -> add `SplinePatch` parent -> switch CAD/Organic/Subdiv/Auto LOD | Clean surface in Solid & Render (NEVER cyan/blue!); live drag smooth without polygon jumping | `[x]` | `[x]` | W4.1 HTML WebGPU shots; EXE (`Wave4QaParity` + DX12/DXR CAD/Organic Render/Render+Iso/Solid shots) |
| `OP-08.04` | Create `Extrude`, `Lathe`, `Sweep` over spline children | Live surface updates, caps/fillets work, `Make Editable` bakes to `SplinePatch`/Mesh cleanly | `[x]` | `[x]` | W6.3 HTML (`wave6-cat7-9-browser.mjs`, `extrude-caps-browser.mjs` 64/64); EXE (open-spline Extrude, Sweep `'tangent'` default, independent mesh clone + hide/disable on bake; `Wave6Cat7To9Parity` + `Frame.exe` ExtrudeFillet shot) |
| `OP-08.05` | Create `Boolean` (Union / Subtract / Intersect) over two primitives & drag operand live | Clean live CSG without failure or ghost isoparms; disabled reveals operands; Undo works | `[x]` | `[x]` | W6.3 HTML (`wave6-cat7-9-browser.mjs`, `boolean-sphere-drag.mjs` 30/30); EXE (excludes disabled Mesh children, reveals operands when incomplete/disabled, fixed bogus `hasAuthoredUv` post-normals in `mesh_boolean.cpp`; `Wave6Cat7To9Parity` + `Frame.exe` BoolSub shot) |
| `OP-08.06` | Create `Unite` over overlapping solids (Fast & Quality, Resolution, Smoothing) | Watertight dual-contoured mesh; live fast preview during drag; `Make Editable` bakes cleanly | `[x]` | `[x]` | W6.3 HTML (`wave6-cat7-9-browser.mjs`, `unite-generator.mjs`); EXE (res `8..512`, live Fast preview during drag via `setInteractiveTransformActive` + Quality settle on release, empty reveals operands; `Wave6Cat7To9Parity` + `Frame.exe` UniteQual shot) |
| `OP-08.07` | Create `Instance` (Object & External File), `Symmetry` (X/Y/Z), `Cloner` (Grid/Linear/Radial/Surface/Spline) | Source edits propagate live; `Make Editable` unpacks/bakes with full world frames & materials | `[x]` | `[x]` | W6.3 HTML (`wave6-cat7-9-browser.mjs`, `instance-files-browser.mjs` 61/61, `instance-extrude.mjs` 62/62, `instance-symmetry-copy.mjs`); EXE (unbound/pivot-exact Instance, root-visibility independence, FileInstance localize, Symmetry X/Y/Z axis fix, Cloner Surface/Spline & reflected normal fix; `Wave6Cat7To9Parity` + `Frame.exe` shots) |
| `OP-08.08` | Select 2+ polygon meshes -> `Connect` (`C`) | Concatenates into single mesh preserving UVs, material masks, and reflected winding | `[x]` | `[x]` | W6.3 HTML (`wave6-cat7-9-browser.mjs`); EXE (`anyHaveUv` UV preservation in `mesh_edit.cpp`, 2+ splines & Group routing in `main.cpp`/`frame_ai_tools.cpp`, outward reflected winding; `Wave6Cat7To9Parity`) |

---

## 9. Spline Drawing & Editing

| ID | User Operation | Expected Behavior | HTML | EXE | Notes |
|---|---|---|---|---|---|
| `OP-09.01` | Start Spline Draw -> click & drag to place points with Bezier tangents | Live tangent handles draw identically to HTML (symmetric handles, exact colors/knobs); right-click/Enter/Escape finishes; first segment creates spline in 1 Undo | `[x]` | `[x]` | W6.3 HTML (`wave6-cat7-9-browser.mjs`, `spline-modeling-workflows.mjs` 172/172); EXE (Vertex mode + mouse-up Undo commit for pulled handles, draft cleanup on reset; `Wave6Cat7To9Parity` + W3.4) |
| `OP-09.02` | `Ctrl+click` on existing spline curve | Exact de Casteljau split without changing curve shape; new vertex selected | `[x]` | `[x]` | W6.3 HTML (`wave6-cat7-9-browser.mjs`); EXE (24-step cubic ternary screen-space `t` refinement, widened `[1e-4, 1-1e-4]` split, main & detached Ctrl+click; `Wave6Cat7To9Parity`) |
| `OP-09.03` | Switch to Vertex (`1`) / Edge (`2`) / Polygon (`3`) mode on editable spline / `SplinePatch` | Hover highlights vertices/segments/cells; clicks reliably select components | `[x]` | `[x]` | W6.3 HTML (`wave6-cat7-9-browser.mjs`); EXE (mode-aware `pickMask`, `setSplineData` preserves `SplinePatch`, mode switch clears component sel, empty click clears sel; `Wave6Cat7To9Parity`) |
| `OP-09.04` | Drag spline vertex & drag Bezier tangent handles (Plain / `Ctrl` break / `Shift` scale) | Tangent lines/dots match HTML; sibling tangents mirror smoothly unless broken by `Ctrl`/`Shift`; Soft/Hard/Equal context actions work | `[x]` | `[x]` | W6.3 HTML (`wave6-cat7-9-browser.mjs`); EXE (proportional sibling scale, valence>=3 & 180° flip, mid-drag Ctrl/Shift zero-jump latch, Soft on broken degree-2 corners, exact `0.5*(h0-h1)` Equal; `Wave6Cat7To9Parity`) |
| `OP-09.05` | Spline segment `Ctrl+drag` vs `Shift+drag` | **`Ctrl+drag` = copies selected segment(s)**; **`Shift+drag` = extrudes selected segment(s)** | `[x]` | `[x]` | W6.3 HTML (`wave6-cat7-9-browser.mjs`, `wave2-modeling-browser.mjs`); EXE (segment & vertex-group Copy/Extrude + ortho drag + `cancelSplineDrag` restoring `splineSel`; `Wave6Cat7To9Parity`) |
| `OP-09.06` | Single spline vertex move onto another vertex (Auto-Weld) | Welds cleanly to stationary vertex position; 1 Undo restores | `[x]` | `[x]` | W6.3 HTML (`wave6-cat7-9-browser.mjs`); EXE (tightened `1e-5*r` tol, curved self-lobe `t=0.5` preservation, `freeHandles` & orphan compaction, direct-drag release weld; `Wave6Cat7To9Parity`) |
| `OP-09.07` | Spline `Outline`, `Bevel`, `Toggle Border`, `Delete` vertex/segment | Exact topology updates; degree-2 vertex delete dissolves preserving cubic shape; Undo restores | `[x]` | `[x]` | W6.3 HTML (`wave6-cat7-9-browser.mjs`); EXE (diagonal scrub/Shift rings Outline, Bevel, `Toggle Border` clearing `sourceCells` so SplinePatch removes smaller region, verified de Casteljau dissolve & handle/last-segment delete; `Wave6Cat7To9Parity`) |
| `OP-09.08` | Spline `Line Cut` | **ONLY cuts** intersected segments/cells cleanly (no strange extra geometry/bridging); 1 Undo | `[x]` | `[x]` | W6.3 HTML (`wave6-cat7-9-browser.mjs`, `spline-line-cut-browser.mjs` 22/22); EXE (standalone 0 bridge chords, multi-crossing cubic segment splits, Edge restriction & `'V'` key; `Wave6Cat7To9Parity`) |
| `OP-09.09` | Spline `Select Connected` (`U` & double-click) | Selects connected component along authored segment graph reliably in Vertex & Edge modes | `[x]` | `[x]` | W6.3 HTML (`wave6-cat7-9-browser.mjs`, `wave2-modeling-browser.mjs`); EXE (mode-pure Vertex/Edge `KeyU` & double-click over gizmo in main & detached views; `Wave6Cat7To9Parity`) |

---

## 10. Polygon Mesh Modeling Tools

| ID | User Operation | Expected Behavior | HTML | EXE | Notes |
|---|---|---|---|---|---|
| `OP-10.01` | Switch Vertex (`1`), Edge (`2`), Polygon (`3`) on editable mesh & hover elements | Crisp hover highlight on vertices, edges, and faces matching HTML colors | `[x]` | `[x]` | W6.4 HTML (`wave6-cat10-12-browser.mjs`); EXE (exact `#38d9ff`/`#ff7a14` hover/selection, mode conversion preserving edge/face endpoints; `Wave6Cat10To12Parity`) |
| `OP-10.02` | Click to select single/multi vertices, edges, polygons; click empty to clear | Reliable 100% hit rate on first click (never "every other click"); empty click clears component sel | `[x]` | `[x]` | W6.4 HTML (`wave6-cat10-12-browser.mjs`, `test:polygon-tools`); EXE (`pickMeshComponentScreen`, surface-hit priority, plain empty click clears component sel & gizmo; `Wave6Cat10To12Parity`) |
| `OP-10.03` | Transform selected vertices/edges/faces + Auto-Weld lone vertex | Lone vertex Move-only; Auto-Weld cleans degenerate tris & preserves UVs/masks | `[x]` | `[x]` | W6.4 HTML (`wave6-cat10-12-browser.mjs`, `test:polygon-tools`); EXE (lone vertex Move-only, stationary-target `autoWeldVertex` remapping UVs/masks/orphans + 1 Undo; `Wave6Cat10To12Parity`) |
| `OP-10.04` | `Ctrl+drag` / `Shift+drag` on polygon edges & faces | Edge Ctrl/Shift extrudes; Face Shift extrudes perimeter walls only (no interior walls); Face Ctrl copies complete tris | `[x]` | `[x]` | W6.4 HTML (`wave6-cat10-12-browser.mjs`); EXE (rebuilt post-mutation topology in `beginComponentDragEx`, perimeter-only face extrude, edge extrude, face copy + 1 Undo; `Wave6Cat10To12Parity`) |
| `OP-10.05` | `Ctrl+click` on mesh edge/face in Vertex mode | Previews & inserts vertex at exact edge parameter or face position; new vertex owns Move gizmo | `[x]` | `[x]` | W6.4 HTML (`wave6-cat10-12-browser.mjs`, `test:polygon-tools`); EXE (Ctrl/Meta hover preview in active & passive views, exact edge/face split preserving UVs/masks; `Wave6Cat10To12Parity`) |
| `OP-10.06` | `Line Cut` on `tests/scenes/line-cut-repro.hash` (both stands!) | Cuts cleanly on BOTH stands without failing; preserves UVs & material masks | `[x]` | `[x]` | W6.4 HTML (`wave6-cat10-12-browser.mjs`, `wave2-modeling-browser.mjs`); EXE (logical-position + relative weld-eps `meshLineCutPlanes`, 0 open/non-manifold/degenerate edges on original & copied stands + 1 Undo; `Wave6Cat10To12Parity` + `Frame.exe` shot) |
| `OP-10.07` | `Line Cut` dragging past/outside viewport edge | Pointer capture completes stroke cleanly outside window bounds; Right-click/Enter finishes | `[x]` | `[x]` | W6.4 HTML (`wave6-cat10-12-browser.mjs`, `wave2-modeling-browser.mjs`); EXE (`SetCapture` across outside-window drag + RMB/Enter commit & Esc revert; `Wave6Cat10To12Parity`) |
| `OP-10.08` | `Bridge` tool (all 4 workflows: 2 preselected edges, 1 preselected + click, drag A->B, click A -> click B) | Works in every combination; valid winding; rejects overlap; preserves UVs/masks; 1 Undo | `[x]` | `[x]` | W6.4 HTML (`wave6-cat10-12-browser.mjs`, `test:polygon-tools`, `wave2-modeling-browser.mjs`); EXE (all 4 workflows, overlap rejection, UV/mask preservation + 1 Undo; `Wave6Cat10To12Parity`) |
| `OP-10.09` | `Close Polygonal Hole` on masked / multi-material / selected mesh | Closes boundary loop AND respects/inherits adjacent material masks & selection cleanly | `[x]` | `[x]` | W6.4 HTML (`wave6-cat10-12-browser.mjs`, `test:polygon-tools`, `wave2-modeling-browser.mjs`); EXE (pure simple-loop availability vs occupied-cap rejection + adjacent mask inheritance + 1 Undo; `Wave6Cat10To12Parity` & `Wave4GizmoInputMenusParity`) |
| `OP-10.10` | `Select Connected` (`U` & double-click) in Vertex, Edge, Polygon modes | Reliably selects full connected mesh island on first press in all 3 modes (especially Edge!) | `[x]` | `[x]` | W6.4 HTML (`wave6-cat10-12-browser.mjs`, `viewport-connected-browser.mjs`, `wave2-modeling-browser.mjs`); EXE (`U` & double-click island expansion across Vertex/Edge/Polygon; `Wave6Cat10To12Parity`) |
| `OP-10.11` | `Loop Selection`, `Invert Selection` (`I`), `Soft Selection`, Component `Delete` | Loop follows quad/edge strip; `I` inverts; Soft Selection shows geodesic weights; Delete compacts orphans cleanly | `[x]` | `[x]` | W6.4 HTML (`wave6-cat10-12-browser.mjs`, `delete-context.mjs`, `test:polygon-tools`); EXE (Vertex/Edge loop, `I` invert, Vertex-only geodesic Soft Selection 100mm dots without surface heatmap, empty-sel safe component Delete & orphan compaction; `Wave6Cat10To12Parity`) |

---

## 11. Objects Browser & Hierarchy Management

| ID | User Operation | Expected Behavior | HTML | EXE | Notes |
|---|---|---|---|---|---|
| `OP-11.01` | Select single, `Shift` range, `Ctrl` toggle, marquee box in Objects Browser | Row highlight colors match HTML; viewport selection & gizmo sync immediately | `[x]` | `[x]` | W6.4 HTML (`wave6-cat10-12-browser.mjs`, `panel-layout-browser.mjs`); EXE (Shift range, Ctrl toggle, marquee selection, row highlight & viewport sync; `Wave6Cat10To12Parity` + `Frame.exe` shot) |
| `OP-11.02` | Click empty space in Objects Browser | Deselects all objects and hides gizmo immediately | `[x]` | `[x]` | W6.4 HTML (`wave6-cat10-12-browser.mjs`); EXE (empty-space deselect clears selection, gizmo & tag focus; `Wave6Cat10To12Parity`) |
| `OP-11.03` | Drag-and-drop object to reorder (above/below) or reparent (as child) | Cursor changes by drop zone (valid/child/invalid); `#5a8aff` drop line shown; preserves world affine frame; 1 Undo | `[x]` | `[x]` | W6.4 HTML (`wave6-cat10-12-browser.mjs`); EXE (above/below/child drop zones, cycle rejection, world affine frame preservation + 1 Undo; `Wave6Cat10To12Parity`) |
| `OP-11.04` | Double-click object name to rename | Inline edit commits on Enter/blur; Escape reverts; 1 Undo | `[x]` | `[x]` | W6.4 HTML (`wave6-cat10-12-browser.mjs`); EXE (double-click inline rename, Enter/blur commit, Esc revert + 1 Undo; `Wave6Cat10To12Parity`) |
| `OP-11.05` | Toggle Red Visibility dot & Green Enable square (incl. drag-paint across rows) | Live visibility/enable update; Solo mode isolates properly | `[x]` | `[x]` | W6.4 HTML (`wave6-cat10-12-browser.mjs`); EXE (batch drag-paint `setVisibleBatchWithUndo`/`setEnabledBatchWithUndo` in 1 Undo + Escape-persistent Solo; `Wave6Cat10To12Parity`) |
| `OP-11.06` | `Group` (`Alt+G`) & `Ungroup` & Delete (`Del`/`Backspace`) | Preserves world transforms; Delete prunes unreferenced materials cleanly; 1 Undo | `[x]` | `[x]` | W6.4 HTML (`ungroupObjects`, `Alt+G`, context menu `Ungroup`, `scene.ungroup` in `wave6-cat10-12-browser.mjs`); EXE (`Alt+G` Group/Ungroup preserving world frames, subtree Delete pruning exclusively-referenced materials while keeping Default & shelf mats + 1 Undo; `Wave6Cat10To12Parity` + `Frame.exe` shot) |
| `OP-11.07` | Tag chips (`Material`, `UV`, `Morph`, `Physics`) click / double-click / right-click / drag | Click selects tag; double-click `UV` opens clean UV viewer; drag material tag copies/moves | `[x]` | `[x]` | W6.4 HTML (`wave6-cat10-12-browser.mjs`); EXE (chip select/delete keeping owner alive, `UV` double-click, `transferMaterialTagWithUndo` move/Ctrl-copy + 1 Undo; `Wave6Cat10To12Parity` + `Frame.exe` shot) |

---

## 12. Attributes Manager

| ID | User Operation | Expected Behavior | HTML | EXE | Notes |
|---|---|---|---|---|---|
| `OP-12.01` | Inspect Attributes for all object types (Mesh, Spline, SplinePatch, Primitives, Generators, Light, Camera, Target, Plant, Car, Human) | Exact fields, labels, defaults, units, and ranges match HTML; no clipping or overflow | `[x]` | `[x]` | W6.4 HTML (`wave6-cat10-12-browser.mjs`, `attributes-choice-browser.mjs`, Square length/`min:0`); EXE (all object types, DIN Bolt/Nut/Washer dynamic size/length clamping, clamped `#panels` scroll; `Wave6Cat10To12Parity` + `Frame.exe` Bolt/Human shots) |
| `OP-12.02` | Edit Mesh / Car `Crease Angle` | Immediately updates shading normals in Solid & Render; Undo restores | `[x]` | `[x]` | W4.3/W6.4 HTML (`polygon-crease-angle-browser.mjs` auto+texture, `wave6-cat10-12-browser.mjs`); EXE (`Wave4QaParity`, `Wave6Cat10To12Parity` + `Frame.exe` Human/Car Crease Angle shots) |
| `OP-12.03` | Multi-select same-type vs mixed-type objects | Same-type edits all selected; mismatched fields show clean blank/indeterminate without overwriting | `[x]` | `[x]` | W6.4 HTML (`bindNumber` untouched `"multiple"` preservation, multi-select bool/enum/cycle/textarea/ref-drop & hardware re-validation in `wave6-cat10-12-browser.mjs`); EXE (`"multiple"` placeholder, untouched focus/blur preservation, 1-Undo batch edits, empty mixed-type panel; `Wave6Cat10To12Parity` + `Frame.exe` multi-select shot) |

---

## 13. Materials, Material Editor, Textures & UV Viewer

| ID | User Operation | Expected Behavior | HTML | EXE | Notes |
|---|---|---|---|---|---|
| `OP-13.01` | Material Editor controls: HSL palette, Emissive, Roughness, Metalness, Transparency, Normal (+Y/-Y), IOR, SSS, SSS radius, AO | Editing Default auto-splits a new material; live sphere preview & viewport update; Undo works | `[x]` | `[x]` | W6.5 HTML (`z-index:2` `.me-pal`, `wave6-cat13-14-browser.mjs`, `material-editor.mjs` 219/219); EXE (1-Undo auto-split/rejoin, `SelectionArea::Materials` direct edit, unbounded `emm`/`bump`, `ior` 0.01 step, `sssRadius` `[0.001..1e6]`, UV-gated AO, Normal `+Y/-Y`, `mat.*` animation tracks; `Wave6Cat13To14Parity` + `Frame.exe` shot) |
| `OP-13.02` | Load / Drag-and-drop / Remove / Channel-switch (`R/G/B/A/L/ORM`) textures on map slots | Shares asset across drag-to-slot; right-click channel switcher works; clear slot prunes unused shelf card | `[x]` | `[x]` | W6.5 HTML (channel switch auto-split, `wave6-cat13-14-browser.mjs`, `texture-slot-drag-browser.mjs`); EXE (dedup assets, auto `bump=100` on Normal, `kMapMetalRough` unpack, shared color-alpha `alphaMode=1`, linked clear, Undo-tracked hidden cards, self-drop no-op, drag-hover MatEditor tab; `Wave6Cat13To14Parity`) |
| `OP-13.03` | Materials Shelf: create, multi-select, double-click rename, drag onto object / polygon selection, delete unused | Default hidden; dragging onto polygon selection creates masked material tag | `[x]` | `[x]` | W6.5 HTML (`wave6-cat13-14-browser.mjs`, `material-editor.mjs`); EXE (Default hidden, marquee & multi-select, batch delete in 1 Undo, context menu, clipped-name tooltip, `assignMaskedMaterialWithUndo` for faces & SplinePatch cells, `replaceEntityMaterialTagWithUndo` preserving mask, cleanup/dedup; `Wave6Cat13To14Parity` + `Frame.exe` shot) |
| `OP-13.04` | Textures Tab: drag texture onto object or map slot | 4-col `64×64` flush grid; drag applies cleanly | `[x]` | `[x]` | W6.5 HTML (`wave6-cat13-14-browser.mjs`); EXE (4-col `64×64` flush built-in + scene cards, hidden-card filtering, built-in dedup, viewport & map-slot drag-drop; `Wave6Cat13To14Parity` + `Frame.exe` shot) |
| `OP-13.05` | UV Viewer window (double-click `UV` tag) | **ZERO text displayed in UV window**; smooth pan, zoom, fit; renders UV islands cleanly | `[x]` | `[x]` | W1.4/W6.5 HTML (`highres-textures-uv-browser.mjs`, `wave6-cat13-14-browser.mjs`); EXE (0 text quads verified in `Wave6Cat13To14Parity`, pinned target, `[0.05..128]` zoom/pan/fit union `[0,1]^2`, SplinePatch `patchUV` loops + amber cell highlight, `<name> · UV · Frame` title) |
| `OP-13.06` | 3D Cubic UV Projection toggle (`#btnUV`) | Shows 1000 mm projection box gizmo on non-authored-UV textured meshes | `[x]` | `[x]` | W6.5 HTML (`wave6-cat13-14-browser.mjs`); EXE (GPU `GpuMeshDesc` custom cubic projection + `updateMeshUvProjectionInPlace` pixel diff, dashed `#83d9e9` 1000 mm box + gizmo drag + `#hud` edit, HASH `K::projection` 12-entry mm↔m round-trip preserving `hasAuthoredUv=false` on static/parametric/SplinePatch, GLB cubic `TEXCOORD_0` bake, `view.set uv`; `Wave6Cat13To14Parity` + `Frame.exe` shot) |

---

## 14. Lighting, Camera & Path Tracer Rendering

| ID | User Operation | Expected Behavior | HTML | EXE | Notes |
|---|---|---|---|---|---|
| `OP-14.01` | Add **Sunlight** (`#btnInfinite`) | Spawns at `(0, 0, 0)`; helper visible in ALL views; selectable in viewport; emits along local +X; Kelvin/intensity/angular size work in Solid & Render | `[x]` | `[x]` | W3.7/W6.5 HTML (`wave3-parity-browser.mjs`, `wave6-cat13-14-browser.mjs`); EXE (spawns `(0,0,0)`, visibility hides helper only while `isSlotEnabledEffective` gates lighting, VisBuf+DXR angular size, `temperature K` + `+X` direction in `frameAI`; `Wave3QaParityAndPerf`, `Wave6Cat13To14Parity` + `Frame.exe` `--quad` shot) |
| `OP-14.02` | Add **Camera** (click) & **Target** (press-and-drag down on Camera button) | Camera activates Render mode cleanly; Target aligns camera/object +X | `[x]` | `[x]` | W6.5 HTML (`wave6-cat13-14-browser.mjs`, `camera-view.mjs`); EXE (Camera disables prior Cameras in 1 Undo, `8..8192` res & unbounded `samples`, `ArrowDown` Target menu, frustum `+axX` draw+pick, parent+Target cycle rejection, `navigationOwnedByAnimation` lock in viewport/`Z`/`view.set`, view-0 Camera gizmo suppression; `Wave6Cat13To14Parity` + `Frame.exe` shots) |
| `OP-14.03` | Switch to **Render** (Path Tracer) on Circle+SplinePatch, Car, Plants, Glass, SSS, Metal | Accurate PBR/Glass/SSS/shadows/normals; ZERO cyan tint on SplinePatch; ZERO hard creases on Car at 44°; ZERO black foliage tris | `[x]` | `[x]` | W4.1–W4.3/W6.5 HTML (`camera-pathtracer-browser.mjs`); EXE (DXR 1.1 Path Tracer + DLSS-RR/SR, separated coverage vs scalar Glass transmission, ortho `TMin=0`, `maxAccumSamples` static convergence cap; `Stage3DxrPathTracerAndStreamline`, `Wave6Cat13To14Parity` + `Frame.exe` shot) |
| `OP-14.04` | `Render+Wire` / `Render+Isoparms` modeling overlay & camera navigation | Hover/selection never resets path tracer unnecessarily; overlays align pixel-exact | `[x]` | `[x]` | W6.5 HTML (`wave6-cat13-14-browser.mjs`, `camera-pathtracer-browser.mjs`); EXE (`dxr_resolve.slang` albedo-adaptive triangulation + cyan classified edges, drag-only `mainCamNavigating`, `maxAccumSamples` keeping 120 fps overlays live without accumulation reset; `Wave6Cat13To14Parity` + `Frame.exe` `--render-iso` shot) |
| `OP-14.05` | Export PNG (`View` / `Image`) & Video (`Camera` output) | Waits for pending geometry/samples; outputs crisp full-res image/video | `[x]` | `[x]` | W6.5 HTML (`wave6-cat13-14-browser.mjs`); EXE (Camera `render: view | image | video` + live `%` + Escape/`"stop"` cancel, isolated offline DXR viewport + 2x SSAA Viewport mode, streaming Windows Media Foundation H.264 `.mp4` @ 60 fps in O(1) RAM with AVI fallback & frame-0 physics preroll + timeline restore; `Wave6Cat13To14Parity`) |

---

## 15. Animation, Timeline, Curves, Morph & Physics

| ID | User Operation | Expected Behavior | HTML | EXE | Notes |
|---|---|---|---|---|---|
| `OP-15.01` | Keyframe PSR & object/material parameters (`Set Key`), scrub timeline, `Space` Play/Pause | Smooth 60 fps playback; yellow/orange channel badges; 3D Motion Path + spatial handles draggable | `[x]` | `[x]` | W6.6 HTML (global bare `Space` Play/Pause guarded against buttons/links; `wave6-cat15-18-browser.mjs`, `animation-feedback.mjs`, `animation-transaction-browser.mjs`); EXE (fixed-60fps `advancePlayback`, `#d29cff`/`#ffd081` badges across `#hud`/Attributes/Material, 3D Motion Path w/ `clipOrthoDepth=false` + coupled spatial handles + keyframe RMB menu, expanded `tag:`/`mat.*`/`light`/`camera`/`symmetry`/`cloner` tracks; `Wave6Cat15To17Parity` + `Frame.exe` shots) |
| `OP-15.02` | Open **Curves Editor** (click animated header/field, `Shift+click` append, `Time`/`2D`/`3D` modes) | Dragging `#frame-curves-divider` resizes cleanly; keyframe/tangent editing + Undo work | `[x]` | `[x]` | W6.6 HTML (`wave6-cat15-18-browser.mjs`, `animation-feedback.mjs`); EXE (full Curves Editor `Time`/`2D` `Y(X)`/`3D` Bowyer-Watson Delaunay `Z(X,Y)` surface + cube/grid/XYZ axes + `X:/Y:/Z:` pills + clean `0` ticks, `Shift+click` append, track-strip drag/Ctrl-copy/Alt-marquee/seek, `curvesHeightDip` persistence in `ui_prefs.txt`, key/tangent Undo, `curves.inspect`/`view`; `Wave6Cat15To17Parity` + `Frame.exe` `Time`/`2D`/`3D` shots) |
| `OP-15.03` | **Morph Tag** (Modelling / Edit / Solve poses, keyframe pose weights) | Live pose blending & Solve fitting; Undo restores both values and geometry | `[x]` | `[x]` | W6.6 HTML (`wave6-cat15-18-browser.mjs`, `morph-gesture.mjs`, `morph-trajectories.mjs`, `morph-skeleton-physics-browser.mjs`); EXE (`MorphPose::handleDeltas` + verbatim HASH metadata, `MorphEditSession` + Save-in-Edit original weights/mode round-trip, multi-start bounded LM Solve drag in main/detached views w/ 1-Undo & Escape rollback, 512 poses/inline rename/Edit RMB menu, `morph.*`; `Wave6Cat15To17Parity` + `Frame.exe` shot) |
| `OP-15.04` | **Spline Physics** (vertex masses, pins, colliders, playback) | Real-time XPBD simulation driving `SplinePatch` cleanly | `[x]` | `[x]` | W6.6 HTML (threaded `loopWrap` playback reset, fixed `FrameSplinePhysics.ensureState` across async `fastPatch` rebuilds, atomic `remove:true` Undo; `wave6-cat15-18-browser.mjs`, `morph-skeleton-physics-browser.mjs`); EXE (XPBD live `stretchStiff`/`bendStiff` + opposite-edge bend filter + sphere/capsule colliders mm↔m + drag-fraction HASH round-trip + Morph kinematic coupling + green `P` badge & Attributes panel + `physics.*`; `Wave6Cat15To17Parity` + `Frame.exe` drape shot) |

---

## 16. History (Undo/Redo) & Clipboard

| ID | User Operation | Expected Behavior | HTML | EXE | Notes |
|---|---|---|---|---|---|
| `OP-16.01` | `Ctrl+Z` Undo / `Ctrl+Y` (`Ctrl+Shift+Z`) Redo across transforms, creates, deletes, topology edits, materials, hierarchy, animation | Preserves navigated camera & current playhead; restores exact component IDs/gizmo; immediate repeated Delete works | `[x]` | `[x]` | W6.6 HTML (fixed `frameSetObjectReference` pre-validation so invalid drops create 0 Undo; `wave6-cat15-18-browser.mjs`, `plugin-references.mjs`, `delete-context.mjs`); EXE (navigated camera + playhead preservation, `commitMeshMutationWithUndo` topology+pivot+Morph restore, spline selection Undo, immediate repeated Delete, Quad-View `panes[0].cam` sync; `Wave6Cat15To17Parity`) |
| `OP-16.02` | `Ctrl+C` / `Ctrl+V` / `Ctrl+D` Copy, Paste, Duplicate | Independent geometry/masks/UVs; frozen clipboard snapshot; shared materials | `[x]` | `[x]` | W6.6 HTML (fixed same-tab `pasteSelection` after `scene.new`/deleted material to restore frozen materials/textures via `clipboardBlob`->`mergeFile`; `wave6-cat15-18-browser.mjs`); EXE (rewritten `SceneClipboard` w/ frozen meshes/materials/textures/author records surviving `clear()`, shared material reuse, fresh `tagUid` & GUID remap, `Unite` paste parenting, `FrozenMaterialClipboard`; `Wave6Cat15To17Parity`) |
| `OP-16.03` | Cancel mid-gesture (`Escape`) on Move/Rotate/Scale/Cut/Bridge/Outline/Bevel/Scrub | Restores exact authored state and creates ZERO Undo entries | `[x]` | `[x]` | W6.6 HTML (`wave6-cat15-18-browser.mjs`, `animation-transaction-browser.mjs`); EXE (`VK_ESCAPE` precedence + focus-loss cleanup across Move/Rotate/Scale/Cut/Bridge/Outline/Bevel/Scrub/Rename/Morph Solve, 1-Undo multi-segment Polygon Line Cut, no-op guards in `commitTransformDelta`/`updateMaterialWithUndo` -> 0 Undo entries; `Wave6Cat15To17Parity`) |

---

## 17. Scene Documentation & Scene Control

| ID | User Operation | Expected Behavior | HTML | EXE | Notes |
|---|---|---|---|---|---|
| `OP-17.01` | Click `Doc` -> type, undo/redo locally, close, save `.hash`, reopen | Documentation persists in `.hash`; local undo groups typing; clean flush on Save/Open | `[x]` | `[x]` | W6.6 HTML (`wave6-cat15-18-browser.mjs`, `npm run test:scene-data:audit` 7/7, `documentation-history*.mjs` 7/7); EXE (`SceneDocStore` 1 Mi UTF-16 cap, 4 Mi history budget, typing/forward-delete grouping, cross-epoch monotonic `revision_`, whitespace normalization, `sealUndoBarrier` on New/Open/Save/close/focus-loss, HASH Merge append + `Object: <hex>` GUID remap, standalone OS Doc window + `docs.*`; `Wave6Cat15To17Parity`, `QaParityAndRegressions`) |
| `OP-17.02` | Click `Scene Control` toolbar button | Opens standalone Scene Control window directly (NO `"Pop"` button!); empty state shows universal AI text (NO `"Codex"`) | `[x]` | `[x]` | W1.6/W5.1 HTML (`scene-control-panel-browser.mjs`); EXE on-demand WebView2 (`Wave5SceneControlAndFirstClicks` + standalone `Frame.exe`) |
| `OP-17.03` | Open `scenes/crystals.hash` & interact with Scene Control widgets | Scene Control panel mounts and drives live scene parameters cleanly | `[x]` | `[x]` | W5.1 HTML (`scene-control-panel-browser.mjs` + `wave5-first-30-clicks-browser.mjs`); EXE on-demand WebView2 (`Wave5SceneControlAndFirstClicks` Crystal studio + live kinematic `transform.setLiveBatch` + standalone `Frame.exe`) |

---

## 18. Plugins (`atomic` Only in HTML)

| ID | User Operation | Expected Behavior | HTML | EXE | Notes |
|---|---|---|---|---|---|
| `OP-18.01` | Open Plugins tab in HTML | Only `atomic` icon is visible; other placeholder plugins hidden | `[x]` | `[N/A]` | W1.5 HTML verified (`wave2-modeling-browser.mjs`) |
| `OP-18.02` | Open `scenes/atomic-tube-impact.hash` & run Atomic simulation / playback | Simulation runs accurately, viewport renders atoms/bonds, video export preroll works | `[x]` | `[N/A]` | W6.6 HTML verified (`wave6-cat15-18-browser.mjs` Hardware WebGPU load + atoms/bonds render + simulation step + image/video export preroll, and `plugins/atomic/tests/run.mjs --headless`, 0 GPU/JS errors) |
