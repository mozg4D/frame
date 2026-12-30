# Frame Text spline data

These are offline inputs for the shared Text geometry. The current editor still
uses its embedded 591 glyphs. Neither pack is fetched at startup. Loading a CJK
page on a missing code point and updating the editor are separate integration work.

| Data | Code points | Knots | Bytes | Pages | Largest inflated page |
| --- | ---: | ---: | ---: | ---: | ---: |
| [additions.fgp](additions.fgp) | 221 | 3,870 | 15,058 | 7 | 20,261 |
| [cjk.fgp](cjk.fgp) | 43,506 | 2,441,375 | 8,166,719 | 374 | 112,280 |

[base.py](../tools/fonts/base.py) combines the existing Frame Droid Sans
controls and [221 extra letters](../tools/fonts/additions.txt) into a candidate
header compatible with the shared C++ reader. Its 812 glyphs have 11,600 knots
and 147,067 bytes of uncompressed tables. The CJK pack stays separate. It uses
one horizontal form per code point from the Simplified Chinese face, including
kana, Hangul and some supplementary ideographs. Five spacing or filler characters
have an advance and no contours. This data has no shaping or language selection.

## Geometry

Distances use the nominal Text height (100 units). The minimum chord between
consecutive knots is 1 unit, including the closing chord. This rule applies
within one contour. Nearby strokes, holes, control handles and nonconsecutive
contacts are independent. Two distinct arcs may close a contour with two knots.

The maximum deviation is 0.5 units. First recover exact lines and cubic joins,
including across the seam. A short span can collapse only when its whole control
hull fits the displacement budget. Where needed, adjust the knots and translate
their handles. Spend only the remaining budget on fitting smooth cubic runs.
The verifier subdivides corresponding source and decoded curves and bounds
their difference using the control hull after quantization. It checks winding,
closure, spacing and retraced two-edge loops.

For the existing 591 glyphs, reconstruct 148 midpoint splits from the original
Float64 controls and merge six short straight seams (maximum movement 0.25 units).
The original controls are pinned by SHA-256. Changing these contours can change
editable vertex counts. Review the existing Text fixtures before integration.

## Reproduce

Run from the repository root with Python 3.11+ and Node. The default check
reads the current 591-glyph reference from the repository WASM. The second
command writes a staging header.

```powershell
python -B tools/fonts/check.py
python -B tools/fonts/base.py work/fonts/include/geometry/frame_font_data.hpp
```

To rebuild, put [NotoSans-Regular.ttf](https://raw.githubusercontent.com/notofonts/noto-fonts/ffebf8c1ee449e544955a7e813c54f9b73848eac/hinted/ttf/NotoSans/NotoSans-Regular.ttf)
and [NotoSansCJKsc-Regular.otf](https://raw.githubusercontent.com/notofonts/noto-cjk/f8d157532fbfaeda587e826d4cd5b21a49186f7c/Sans/OTF/SimplifiedChinese/NotoSansCJKsc-Regular.otf)
in `work/fonts/sources`. The packer checks both hashes. The derived data in
the two packs is under the [SIL Open Font License 1.1](OFL.txt). Retain the
notices when distributing these outlines. See the source licenses for
[Noto Sans](https://github.com/notofonts/noto-fonts/blob/ffebf8c1ee449e544955a7e813c54f9b73848eac/LICENSE)
and [Noto Sans CJK](https://github.com/notofonts/noto-cjk/blob/f8d157532fbfaeda587e826d4cd5b21a49186f7c/Sans/LICENSE).

The offline build uses FontTools 4.67.0 and a C++23 compiler. Compression
may vary with the zlib version. Pass the original sources to verify the
geometric error of the decoded data.

```powershell
g++ -std=c++23 -O3 -ffp-contract=off -shared tools/fonts/fit.cpp -o work/fonts/fit.dll
python -B tools/fonts/prepare.py work/fonts/sources work/fonts/packed work/fonts/fit.dll
python -B tools/fonts/check.py --directory work/fonts/packed --sources work/fonts/sources --library work/fonts/fit.dll
python -B tools/fonts/base.py work/fonts/include/geometry/frame_font_data.hpp --directory work/fonts/packed
```

Use `check.py --wasm <candidate.wasm>` to exercise all 165 isolated two-arc
loops with positive and negative Extrude offsets, directly and via editable
cages. The candidate must determine the plane from the Bézier handles when
the knots alone are collinear. The original editor can extrude a whole
multi-contour glyph yet fail on a single isolated dot.

## FGP1 layout

All fixed-width integers are little-endian unsigned 32-bit values. The header
contains four ASCII bytes `FGP1`, the cap height in pack units, the code point
count and the page count. Each sorted directory entry contains five integers
giving `codepoint >> 8`, the absolute byte offset, compressed size, inflated
size and CRC32 of the inflated page.

Each page is an independent raw DEFLATE stream. Its first 256 integers are
offsets from the inflated page start, indexed by `codepoint & 255`. Zero means
absent. Records follow in slot order. See [read_pack.py](../tools/fonts/read_pack.py).

A record starts with unsigned LEB128 values `advance * 4 + grid` and contour
count. Grid codes 0, 1 and 2 use steps of 1, 1/2 and 1/32 pack unit. Advance
always uses whole pack units. Each contour starts with an unsigned LEB128
span count and absolute first x and y. All coordinates and deltas use ZigZag
LEB128 on the selected grid unless indicated below.

| Tag byte | Payload |
| ---: | --- |
| 0 | Final straight span back to the first knot |
| 1 | Line endpoint delta x, y |
| 2 | Horizontal line delta x |
| 3 | Vertical line delta y |
| 4 | Successive x, y deltas to control 1, control 2 and endpoint |
| 5 | Endpoint delta x, y followed by control offsets from start and end respectively, both in 1/32 pack units |

The last span reuses the first vertex. After converting to pack units, multiply
by `100 / capHeight`, subtract half the scaled advance from x and add the
existing Frame baseline to y.
