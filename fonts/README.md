# Frame Text spline data

The two packs contain precomputed contours for the shared C++ Text geometry.
The base lives in the shared C++ module with lazy per-page decoding. The CJK
directory can be searched by Unicode code point without loading any outlines.
The same outlines feed the UI glyph atlas and Text geometry. The site fetches
the CJK data once per session when a visible name or a Text string first needs
it. The standalone Frame.html requests the same integrity-checked file from
the published site. Neither path sends the character or a region hint.
Frame.exe maps its embedded copy on demand. Save as HTML embeds the pack when
the document contains a CJK name, Text value or scene documentation. This
keeps the exported Player usable offline.

| File | Code points | Knots | Bytes | Pages | Largest inflated page |
| --- | ---: | ---: | ---: | ---: | ---: |
| [base.fgp](base.fgp) | 812 | 11,600 | 35,753 | 16 | 15,338 |
| [cjk.fgp](cjk.fgp) | 43,506 | 2,441,375 | 6,364,171 | 374 | 96,449 |

The base includes 591 existing Frame Droid Sans glyphs and [221 extra
letters](../tools/fonts/additions.txt). The CJK pack uses one horizontal
form per code point from the Simplified Chinese face, including kana,
Hangul and some supplementary ideographs. Five spacing or filler characters
have an advance and no contours. No contextual shaping or regional selection
is performed.

## Geometry

Distances use the nominal Text height (100 units). The minimum chord between
consecutive knots is 1 unit including the closing chord. Nearby strokes,
holes, control handles and nonconsecutive contacts are independent. Two
distinct arcs can close a contour with two knots. Exteriors and holes retain
their winding.

All processing shares a maximum deviation of 0.5 units. Recover exact lines
and cubic joins across the seam, then collapse a short span only when its
control hull fits the displacement budget. Translate the handles when moving
a knot. The fitter spends only the remaining budget on simplifying runs.
For the original 591 glyphs, undo 148 midpoint splits from the original
Float64 controls and merge six short straight seams (at most 0.25 units).
Every surviving original knot stays on its source coordinates. Quantizing
from the left edge of the advance and the baseline keeps flat feet aligned
across glyphs of different widths.

Decide tangent continuity from the source runs before fitting. A smooth
curve joint uses one direction for both handles and two independent lengths.
At a smooth line/curve transition the line supplies the exact direction.
Deliberate corners retain independent headings. The encoder can align a
turn of up to two degrees at a curved join when the decoded geometry passes
the same error and separation tests. It leaves line/line corners alone.
The verifier constructs corresponding subcurves of the source and the actual
decoded outline, then bounds their difference using the Bézier control hull.
The surface generators keep their existing crease thresholds.

## Reproduce

Run from the repository root with Python 3.11+. The default check uses the
standard library and the packed assets. The second command writes a staging
header containing the base pack only.

```powershell
python -B tools/fonts/check.py
python -B tools/fonts/base.py work/fonts/include/geometry/frame_font_data.hpp
```

`python -B tools/fonts/reference.py` regenerates the independent Text test
fixture from the repository's `fonts/base.fgp` with the Python reader.

Rebuilding or rechecking from source also requires Git, Node and the original
591-glyph module from commit `944eb7b7` in local Git history. Its canonical
Float64 control stream is pinned by SHA-256.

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

Use `python -B tools/fonts/check.py --wasm <candidate.wasm>` with a module
embedding the new base. The check exercises 165 isolated two-arc loops in
both Extrude directions, directly and via editable cages, as well as a hole
and three adjacent two-arc cells. It runs all 797 nonempty base profiles
through Spline Patch, Sweep, Lathe and Extrude in CAD and Organic modes.
These checks cover WASM topology, not GPU shading. The candidate needs to
infer a plane from the Bézier controls if the anchors alone are collinear.

## FGP2 format

The [C++23 decoder](../native/src/geometry/spline_font_pack.hpp) borrows
a byte span. Validate a directory before searching it. A page borrows its
inflated data until the selected glyphs are decoded. Each thread keeps at
most eight inflated pages and 256 decoded glyphs in the lookup cache.

All fixed-width fields are unsigned little-endian 32-bit integers. The header
contains four ASCII bytes `FGP2`, zero, the code point count and the page count.
Each sorted directory row contains five integers giving `codepoint >> 8`, the
absolute byte offset, compressed byte count, inflated byte count and CRC32 of
the inflated page. Each stream is raw DEFLATE. On inflation, 256 unsigned
LEB128 record lengths precede the concatenated records in low-byte order.
Zero length means absent.

A glyph starts with unsigned LEB128 values `4 * advance + face` and loop count.
Face 0 uses 2,000 units per nominal height, face 1 uses 4,284 and face 2
uses 733. For all three faces subtract half the advance from x and add
the Frame baseline after scaling y.

A loop starts with `16 * knotCount + 4 * precision + grid` as unsigned LEB128,
one tag byte per knot, all anchor coordinates, then all handle records.
Coordinates use signed ZigZag LEB128 deltas on the selected grid. The first
anchor is absolute. Closure always reuses it.

| Tag bits | Meaning |
| --- | --- |
| 0, 1 | Incoming and outgoing handle present |
| 2 | Use the shared direction or the adjoining straight chord |
| 3, 4 | Read a delta x or y, respectively |
| 5, 6 | Reuse the first anchor's x or y, respectively |

A knot stores present lengths as unsigned LEB128, incoming first, then the
required headings in that order. Headings are fractions of one turn in
8, 10, 14 or 24 bits, little-endian in whole bytes. Incoming handles use
the negative of the forward direction. See `stepFor` and `lengthUnit` for the
exact position and length grids. [read_pack.py](../tools/fonts/read_pack.py)
is an independent reference reader.
