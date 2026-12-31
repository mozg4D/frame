# Frame cross-host verification

Use the [unified core plan](../UNIFIED_CORE_PLAN.md) for acceptance criteria. [Earlier measurements and migration receipts](https://github.com/mozg4D/frame/blob/0f5a111f/native/WEB_SYNC.md) describe previous builds only.

## Current integration

- Both object browsers collect ordered visibility and enable writes. Release submits one batch to `planPropertyEdits`. Escape and focus loss discard pending writes. Test camera displacement and Undo with `objectMarqueeBrowser`.
- `step::read` parses Part 21 once, retaining spans backed by `step::Document`. Both hosts use `step::evaluate` for standard B-Rep. Native assembly, tessellated and reduced-schema inputs still require distinct geometry evaluation. Run `Wave5CoreUndoJobGeometryAndStep` after edits.
- `build-wasm.cmd speed --deploy` embeds the compressed module and digest into `index.html`. The standalone editor, Player and EXE web exporter carry this source. The raw WASM file is a local tool and test input.
- Desktop links DX12 directly without PIX instrumentation. Check the final PE imports after SDK changes. The four shared shader parity probes are compiled for tests and excluded from the editor bundle.

## Windows idle and pointer checks

After the release build, run `python tests/native-idle.py` at DPR 1 on a private desktop. The test covers idle intervals after Save and file polling, Hub inspection, hover, selection, playback, zoom and Render. Changed highlights must still produce feedback. The [Windows measurements](https://github.com/mozg4D/frame/blob/38b61e421742d13dc57330692f6a157432fa7efe/native/WEB_SYNC.md#2026-12-28--windows-pointer-motion) record the earlier and updated GPU work.

## Shared Text splines

The [FGP2 reader](src/geometry/spline_font_pack.hpp) supplies the same
812 glyphs to both hosts. Pages are inflated on first use. Smooth joints
use one direction and two lengths. An isolated two-arc profile derives its
plane from the controls when its anchors alone do not determine a plane.
No generator crease thresholds changed. The optional CJK pack is independent
of the base font. See [delivery and encoding](../fonts/README.md).

In `2026 31 dec 04:05`, the optimized WASM shrank from 11,120,171 to
11,058,807 bytes versus `46312a91`. The 35,753-byte embedded data keeps
all remaining original knots exact. MSVC and release WASM produced identical
866,368-byte control streams. The [source check](../fonts/README.md)
verified all 44,318 code points, spacing, winding and the 0.5% deviation
bound. `tools/fonts/digons.mjs` exercised 660 capped meshes and 7,700 CAD
and Organic topology plans through WASM. Native matrix Text cases passed
101 assertions. A separate NVIDIA WebGPU probe at DPR 1 checked finite,
indexed geometry on 11 Text cases including isolated two-arc dots in both
Patch modes, Extrude, Sweep and Lathe.

The translated-ring fast path accepts a two-arc loop only when the spans
are distinct and the sampled ring has nonzero projected area. The dense
probe checks 512 dots in both offset directions and retraced arcs with
different sampling angles. `curvedTextSweep` and `planarExtrude` passed
55 browser checks, including conversion to an editable cage and HASH reopen.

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

In a local DPR 1 Chromium comparison on the RTX 2080 Ti, the median
time to editor readiness was 1,214 ms at `808bd86c` and 1,224 ms with
automatic smoothing and the shared dock. The ranges overlapped (1,186–1,289
and 1,203–1,326 ms). Each build had one warm-up and five interleaved
measurements on a blank document, using the local HTML and WASM responses.
No startup request fetched the CJK pack. Timings cover readiness of the
viewport and command API. Pixel readback checks channel order independently
of the physical panel. In two local runs of 60 warm camera dock redraws
the median CPU submission took 0.6–0.7 ms. The median GPU timestamp
interval for its render pass was 0.012 ms. Both exclude scene rendering.

## Shared file and shader contracts

- Use [hash_codec.hpp](src/io/hash_codec.hpp) and `FrameHash` in [index.html](../index.html) for record types, flags, property keys and chunk sizes. Each little-endian header contains a 16-bit encoding, a 16-byte XOR address and a 64-bit payload length. Preserve Float64 authored frames and binary FrameValue data. Verify both transfer directions with [web-sync-contract](../tests/web-sync-contract.mjs) and the [release pair](../tests/runtime-pair.mjs).
- Edit shared shader sources under [shaders/shared](shaders/shared). Update the embedded WGSL with `node tools/sync-slang-wgsl.mjs --write` and verify it with `node tools/sync-slang-wgsl.mjs --check`. The hardware rendering checks remain separate.
