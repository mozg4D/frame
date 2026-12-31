# Frame cross-host verification

Use the [unified core plan](../UNIFIED_CORE_PLAN.md) for acceptance criteria.

## Current integration

- Both object browsers collect ordered visibility and enable writes. Release submits one batch to `planPropertyEdits`. Escape and focus loss discard pending writes. Test camera displacement and Undo with `objectMarqueeBrowser`.
- [STEP import](src/io/web_io_step.cpp) uses `parseStepWeb` on both hosts. `readDocument` reads Part 21 once. `StepEvaluator` and `evaluateScene` share geometry, units and assembly resolution. Check `Wave5CoreUndoJobGeometryAndStep` and the browser import cases after changes.
- The in-tree [planar triangulator](src/geometry/planar_triangulation.cpp) serves both builds. Verify winding, holes, component order and degenerate boundaries on the same input.
- `build-wasm.cmd speed --deploy` embeds the compressed module and digest into `index.html`. The standalone editor, Player and EXE web exporter carry this source. The raw WASM file is a local tool and test input.
- Desktop links DX12 directly without PIX instrumentation. Check the final PE imports after SDK changes. The four shared shader parity probes are compiled for tests and excluded from the editor bundle.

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
