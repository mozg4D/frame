# Frame cross-host verification

Use the [unified core plan](../UNIFIED_CORE_PLAN.md) for acceptance criteria.

## Current integration

The viewport, mesh edits, quad projection and remeshing use the [median partitioner](src/geometry/spatial_index.hpp). Desktop consumes reverse-Z planes from the shared view equations. Browser screen, ray and volume queries use the [viewport index](src/editor/navigation_index.hpp). Refit only the edited paths. Keep invalid bounds in the candidate set and preserve draw order. Run the navigation bounds cases in `performance-cpu`, `EditorCoreGizmoCommandBus`, `wasm-contract-matrix` and hardware navigation.

[HASH plans](src/io/hash_plan.cpp) own structural and field order, including addresses consumed by the file watcher. Keep stream reads, transferable storage and GPU leases in the host. Test the worker reader, nested file instances, copy and paste, and mixed-host history. For dynamic spline edits also test `animation/spline-origin` at 10 km and the return from Solve to Edit.

- Both object browsers collect ordered visibility and enable writes. Release submits one batch to `planPropertyEdits`. Escape and focus loss discard pending writes. Test camera displacement and Undo with `objectMarqueeBrowser`.
- [STEP import](src/io/web_io_step.cpp) uses `parseStepWeb` on both hosts. `readDocument` reads Part 21 once. `StepEvaluator` and `evaluateScene` share geometry, units and assembly resolution. Check `Wave5CoreUndoJobGeometryAndStep` and the browser import cases after changes.
- The in-tree [planar triangulator](src/geometry/planar_triangulation.cpp) serves both builds. Verify winding, holes, component order and degenerate boundaries on the same input.
- `build-wasm.cmd speed --deploy` embeds the compressed module and digest into `index.html`. The standalone editor, Player and EXE web exporter carry this source. The raw WASM file is a local tool and test input.
- Desktop links DX12 directly without PIX instrumentation. Check the final PE imports after SDK changes. The four shared shader parity probes are compiled for tests and excluded from the editor bundle.

[Timed reads](src/editor/frame_ai_animation.cpp) sample the same animation channels on both hosts. Check synchronous rollback and display publication with `animation-morph` and the paired command cases. [Spline edits](src/editor/spline_ops_edit.cpp) consume the topology and selection once. Exercise tangent, border, partial delete and repeated Undo with `spline-tangents` and `spline-surfaces`.

[Clearance](src/editor/clearance_measurement.hpp) uses typed intervals, transformed copies and borrowed geometry. The core selects the participating copies and packs relative projections. WebGPU supplies reductions or the requested surfaces. The core emits the reply directly to the desktop record or the browser FrameValue tape. Run `clearance-interchange` with both GPU hosts, including exclusions, reversed sweeps and return saves. HASH texture slots with authored identities survive interchange. Omit a generated neutral material only when it has no owner.

[ControlInsert](src/geometry/spline_authoring.cpp) subdivides the source cubic, assigns IDs and places reverse occurrences. Check the inserted vertex and the next edit after Undo in both applications. [Material layouts](cmake/material_layout.py) derive their field order from the same definitions as the native record. Exercise UV seams on shared points with both Morph and keyed point positions. Restore the original aliases on Undo and retain the authored rows across HASH.

[StockLayout](src/editor/stock_layout.cpp) resolves the physical blanks on each sheet through nested Instance pivots. Both hosts supply the requested cages, transforms and generator occurrence counts. Explicit references take priority over repeated solids. Only equal placements of the same profile on the same sheet can satisfy additional uses. A spare has no matching consumer in the scene. The label alone cannot identify a part. Run the paired `stock/` cases after changing Instance, Symmetry or Cloner evaluation.

For an unrecognized hardware standard in an imported file, keep its authored value. `scene.inspect` reports the effective catalogue geometry in `hardwareWarning`. Check `creation/hardware-warning` after changing the resolver or the inspection record.

[Spline patch records](src/geometry/spline_patch.cpp) use SLP1 for the shared cage, parameters and topology. Reuse the same codec in the browser and its workers. Verify exact anchors and handle directions on forward and reversed Sweep paths, including an offset profile whose rim touches the path. Run `wasm-web-accel`, `spline-surfaces-cpu` and the browser Sweep cases. Keep geometry in authored units until GPU packing.

## Navigation and surface visibility

[Projected selection bounds](src/editor/gizmo_math.cpp) clip the corners and edges of every selected owner in the active camera frame. Both hosts supply their viewport and eye convention. Check rotated and rolled views, near crossings, disjoint owners, instanced geometry and selections spanning multiple upload pages. Exercise `viewport-gizmo-cpu` and the desktop viewport checks.

[Cursor zoom and the UV view](src/core/pure_math.cpp) consume wheel motion, drag deltas and pinch distances in both editors. The window adapters supply pane dimensions, pointer positions and device units. Compare the anchor before and after a gesture with `camera-lines-cpu`, `viewLive` and `highresTexturesUv`. Check projection representability after computing the requested scale.

Solid and transparent raster passes draw both sides. Use [frameVisibleNormal](shaders/shared/frame_viewport_math.slang) with the view direction at the hit. Orthographic rays are parallel. Keep stored normals, indices, CAD operations and exports in authored space. [OpticalVolume](src/geometry/mesh_incidence.cpp) streams oriented edge balances and signed volume for refraction and subsurface scattering. This rendering classification does not certify manifold topology. Use `inspectTopology` for exact incidence diagnostics. Transform the physical outside by the inverse transpose, including for mirrored instances.

Run `twoSidedSurface` in the browser and `Phase4WorklistPaging`, `Meshletizer` and `Stage3DxrPathTracerAndStreamline` on DX12. Check a camera inside an opaque enclosure, selection, lines, a reversed mesh and the refracted footprint of a finite emitter. [Shared sampling](shaders/shared/frame_sampling.h) uses the absolute sample index for progressive rendering. Streamline and its primary ray share the same Halton offset.

## Scene Control and scene publication

[pack_programs.py](cmake/pack_programs.py) extracts the same program and control mount code from the editor for WebView2. Register input handlers on each panel root, including separate window documents. A program may submit joint and cable changes in successive calls. Keep replies in order and publish the settled pose once. [SceneStore](src/scene/scene_history.cpp) folds compatible samples of an active gesture, retaining its initial and final values. Capture joint and follower transforms inside a range gesture, including a range that only sends live transforms. Direct calls to `transform.setLiveBatch` outside that gesture stay outside history. Releasing a slider must never publish an intermediate reset.

[Profile dependencies](src/editor/replica_graph.cpp) drive both placement and shape changes. Repeat an input across direct, hidden and replicated profiles when testing invalidation. Keep CAD work out of unrelated branches. Fold joint, path and follower samples in one gesture. For changing sets of live followers, match local edits by owner. Check that a round trip to the starting pose leaves no new Undo entry.

Run `programs/control-gesture` on both hosts with short and long drags. Reject a sample in the middle of a drag and check that a successful rollback preserves its place in the gesture. Compare history bytes and replay the path vertices, tangents and followers. `Wave5SceneControlAndFirstClicks` checks the desktop panel, overlays and child windows. Run `scene-control-ai` in the browser as well.

Measure the time from a range input to the submitted scene transform and the corresponding image. Report presentation statistics separately from command replies. Verify every frame around release, including a second gesture on the same axis. Keep private documents and captures out of the repository.

The desktop prepares independent spline profiles and mesh packs in parallel, then publishes in scene order. `Phase4WorklistPaging` compares changed resident slots against a complete upload after repeated buffer growth. Preserve the existing resource until the last referencing GPU fence completes.

A range event can span more than one command. Hold presentation until the continuation with the matching gesture ticket settles. Submit any preceding complete pose before the next preview. A close or cancellation must drain the hold. `controlPresentation` exercises the turn boundary. Compare submitted follower matrices with the primary pose at the same frame, including the final release.

The [DXR mesh stream](src/render/mesh_stream.hpp) keeps resident slots stable and refreshes changed geometry before a scene refit. Check `Stage3DxrPathTracerAndStreamline`, `Wave5Dx12AssetGcAndDeadBlasPruning` and `Wave4Dx12MultiQueueRetirementAndInPlaceMesh` for stale acceleration structures and resource retirement. Repeated unchanged meshes must retain their allocations.

The shared [sampler](src/geometry/spline_sampling.cpp) supplies CAD knot positions to both hosts. Test short handles in both directions. A valid cap diagonal in authoring precision can collapse on the GPU. Verify winding and nonzero area after Float32 conversion as well as in Float64. Check patch visibility, selection and material masks after changing a shared input or reopening a scene.

## Windows idle and pointer checks

After the release build, run `python tests/native-idle.py` at DPR 1 on a private desktop. The test covers idle intervals after Save and file polling, Hub inspection, hover, selection, playback, zoom and Render. Changed highlights must still produce feedback.

## Shared Text splines

The [FGP2 reader](src/geometry/spline_font_pack.hpp) supplies the same
812 glyphs to both hosts. Pages are inflated on first use. Smooth joints
use one direction and two lengths. An isolated two-arc profile derives its
plane from the controls when its anchors alone do not determine a plane.
The [font](../font) file contains only supplementary outlines. The embedded
coverage table tells both hosts when to load it. The web editor fetches it
on first use. Exported Players include it only for documents that need it.

See [font checks](../tools/fonts/README.md) and the native Text tests for
rebuilding and comparing decoded controls across both hosts.

The translated-ring fast path accepts a two-arc loop only when the spans
are distinct and the sampled ring has nonzero projected area. Run the dense dot and retraced-arc probes with `curvedTextSweep` and `planarExtrude`. Verify editable conversion and HASH reopen.

## Shared UI

The desktop uses [Frame layout](src/core/ui_layout.hpp) for editor windows
and panels. Both targets use its sidebar limits and Browser columns. The
[glyph atlas](src/geometry/ui_paint.cpp) rasterizes the spline font into
512 × 512 RGBA8 pages. A page still occupies 1 MiB. Only dirty regions
are updated after upload. The
[field](src/geometry/ui_field.hpp) measures text, wraps lines, maps pointer
positions, and draws selection, composition and the caret. The Windows
adapter uses UTF-8 offsets and the browser uses UTF-16 offsets.

The web [surface](src/geometry/ui_surface.hpp) takes a typed widget array
and a single UTF-8 pool. WebGPU draws the Browser, inline object names,
dock, editor menus, property labels, choices, numeric fields, Text editor
and name tips.
The browser retains focus targets, clipboard and IME events,
including a temporary textarea for the mobile keyboard. The dock still
measures HTML control bounds. Other panels and detached editors still have
host-specific rendering and event handlers.

Use `node tests/ui-browser.mjs` and `node tests/ui-browser.mjs --standalone`
for DPR 1 pixel readback, input, name tips and offline Player checks.
`--single-source` withholds the optional blend feature on the same GPU.
Touch emulation covers keyboard resizing in Chromium. Check platform
keyboards separately. On Windows `python tests/native-idle.py Frame.exe --ui`
uses Pillow to inspect DX12 pixels on a private desktop. It also checks
UTF-16 input, scene history and idle GPU activity with a visible tooltip.
The native tests in [ui_layout.cpp](tests/ui_layout.cpp) and
[ui_glyphs.cpp](tests/ui_glyphs.cpp) exercise layout, font data, caret
positions and clipping without a GPU.

### Display smoothing

Smoothing is automatic. DX12 respects the Windows ClearType setting and
stripe order, refreshed on focus and display or settings changes. On the
web, an opaque 48 × 24 offscreen canvas contains only a system-font sample.
The [shared classifier](src/geometry/ui_lcd.hpp) correlates red and blue
coverage with the direction of both edges of the strokes. It observes how
the browser renders text. It cannot measure the physical display. The
sample stays local, is discarded after classification and is never read
in the steady-state render loop. Focus or orientation changes invalidate
the cached result.

Indeterminate or grayscale samples, missing dual-source blending and
scales of 1.75 or more use the independent grayscale coverage. Coarse
primary pointers and portrait displays do so on the web as well. The
renderer has no per-user override or document setting.

The [horizontal filter](src/geometry/ui_lcd.hpp) operates on subpixel
samples of the outlines and SVGs at their authored size. The glyph texture
stores three area coverages plus a separate grayscale mask. Vector icons
keep straight color and the component masks side by side. Analytic UI
edges derive channel weights from the horizontal gradient of the signed
distance field. Fully covered pixels and hard aligned edges stay neutral.
The second fragment output controls destination attenuation per channel
on the same render target. Web UI layers provide their opaque panel color
behind the controls before the browser composites the canvas. Keep the
viewport, material image colors and scene exports independent of this choice.

## Shared file and shader contracts

- Use [hash_codec.hpp](src/io/hash_codec.hpp) and `FrameHash` in [index.html](../index.html) for record types, flags, property keys and chunk sizes. Each little-endian header contains a 16-bit encoding, a 16-byte XOR address and a 64-bit payload length. Preserve Float64 authored frames and binary FrameValue data. Verify both transfer directions with [web-sync-contract](../tests/web-sync-contract.mjs) and the [release pair](../tests/runtime-pair.mjs).
- Edit shared shader sources under [shaders/shared](shaders/shared). Update the embedded WGSL with `node tools/sync-slang-wgsl.mjs --write` and verify it with `node tools/sync-slang-wgsl.mjs --check`. The hardware rendering checks remain separate.
