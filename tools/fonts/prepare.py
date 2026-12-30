"""Build the two additive spline data sets. FontTools is an offline dependency."""

import argparse
import ctypes as ct
from collections import Counter
from hashlib import sha256
from itertools import groupby
from pathlib import Path
import struct
import zlib

from fontTools.pens.basePen import BasePen
from fontTools.ttLib import TTFont

from curves import is_line, line, reduce_contour
from spacing import prepare_spacing, too_close

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
SOURCES = {
    "additions": ("NotoSans-Regular.ttf", "b85c38ecea8a7cfb39c24e395a4007474fa5a4fc864f6ee33309eb4948d232d5", 6),
    "cjk": ("NotoSansCJKsc-Regular.otf", "2c76254f6fc379fddfce0a7e84fb5385bb135d3e399294f6eeb6680d0365b74b", 1),
}
SUBGRID = 32


class Fitter:
    def __init__(self, library):
        self.library = ct.CDLL(str(library.resolve()))
        self.fit = self.library.fitGlyph
        self.fit.argtypes = (ct.POINTER(ct.c_double), ct.POINTER(ct.c_int), ct.c_int,
                             ct.c_double, ct.POINTER(ct.c_double), ct.POINTER(ct.c_double))
        self.fit.restype = ct.c_int

    def __call__(self, paths, height, spent, stats):
        n = sum(map(len, paths))
        coord = ct.c_double * (n * 8)
        source = coord(*(v for path in paths for edge in path for p in edge for v in p))
        result = coord()
        sizes = (ct.c_int * len(paths))(*map(len, paths))
        bound = ct.c_double()
        remaining = 0.005 * height - spent
        if remaining <= 0 or not self.fit(source, sizes, len(paths), remaining, result, ct.byref(bound)):
            stats["protected"] += 1
            return paths
        values = iter(result)
        fitted = [[tuple((int(next(values)), int(next(values))) for _ in range(4))
                   for _ in range(size)] for size in sizes]
        if too_close(fitted, height):
            return paths
        stats["fitted"] += n - sum(sizes)
        return fitted


def codepoints(name, cmap):
    if name == "additions":
        letters = "".join((HERE / "additions.txt").read_text(encoding="utf-8").split())
        codes = list(map(ord, letters))
        if len(codes) != 221 or codes != sorted(set(codes)) or not set(codes) <= cmap.keys():
            raise ValueError("Unexpected alphabet")
        return codes

    # One default horizontal form. Skip the incidental Western alphabet,
    # math symbols and Latin combining marks of the source CJK face.
    ranges = (
        (0x1100, 0x11FF), (0x2E80, 0x9FFF), (0xA960, 0xA97F),
        (0xAC00, 0xD7FF), (0xF900, 0xFAFF), (0xFE10, 0xFE6F), (0xFF01, 0xFFEF),
        (0x1F200, 0x1F2FF), (0x20000, 0x323AF),
    )
    return sorted(cp for cp in cmap if any(lo <= cp <= hi for lo, hi in ranges))


class Pen(BasePen):
    """Expand components and lift quadratic spans without sampling."""

    def __init__(self, glyphs, grid):
        super().__init__(glyphs)
        self.skipMissingComponents = False
        self.grid = grid
        self.paths = []

    def point(self, p):
        x, y = p[0] * self.grid, p[1] * self.grid
        ix, iy = round(x), round(y)
        if abs(x - ix) > 1e-8 or abs(y - iy) > 1e-8:
            raise ValueError("Off-grid font coordinate")
        return ix, iy

    def _moveTo(self, p):
        self.path = []
        self.start = self.pos = self.point(p)

    def _lineTo(self, p):
        end = self.point(p)
        self.path.append(line(self.pos, end))
        self.pos = end

    def _curveToOne(self, a, b, p):
        end = self.point(p)
        self.path.append((self.pos, self.point(a), self.point(b), end))
        self.pos = end

    def _closePath(self):
        if self.pos != self.start:
            self.path.append(line(self.pos, self.start))
        self.paths.append(self.path)

    def _endPath(self):
        raise ValueError("Open font contour")


def glyphs(name, path, stats, library):
    filename, digest, grid = SOURCES[name]
    source = path / filename
    if sha256(source.read_bytes()).hexdigest() != digest:
        raise ValueError(f"Unexpected source file {source}")
    with TTFont(source) as font:
        glyph_map = font.getGlyphSet()
        cmap = font.getBestCmap()
        height = font["OS/2"].sCapHeight * grid
        for cp in codepoints(name, cmap):
            g = glyph_map[cmap[cp]]
            pen = Pen(glyph_map, grid)
            try:
                g.draw(pen)
                paths = [reduce_contour(path, stats) for path in pen.paths]
                # The source CFF face has the opposite convention to the
                # existing Droid outlines. Reverse holes and exteriors alike.
                if name == "cjk":
                    paths = [[c[::-1] for c in reversed(path)] for path in paths]
            except ValueError as error:
                raise ValueError(f"U+{cp:04X}: {error}") from error
            stats["source"] += sum(map(len, pen.paths))
            fine = [[tuple((x*SUBGRID, y*SUBGRID) for x, y in e) for e in path] for path in paths]
            paths, spent = prepare_spacing(fine, height*SUBGRID, library, stats)
            stats["segments"] += sum(map(len, paths))
            stats["contours"] += len(paths)
            if not paths:
                stats["empty"] += 1
            for path in paths:
                if len(path) == 2:
                    stats["digons"] += 1
                if len({c[0] for c in path}) < len(path):
                    stats["repeats"] += 1
            yield cp, height, g.width * grid, paths, spent


def uint(out, n):
    if n < 0:
        raise ValueError("Negative unsigned field")
    while n >= 128:
        out.append(128 | (n & 127))
        n >>= 7
    out.append(n)


def delta(out, n):
    uint(out, 2 * n if n >= 0 else -2 * n - 1)


def record(out, advance, paths):
    # Most anchors still use the original font grid. A moved midpoint
    # may need a half unit, or the full subgrid to keep a tight clearance.
    mask = 0
    for path in paths:
        for edge in path:
            mask |= edge[0][0] | edge[0][1]
    code = 0 if not mask % 32 else 1 if not mask % 16 else 2
    step = (32, 16, 1)[code]
    uint(out, 4*advance + code)
    uint(out, len(paths))
    for path in paths:
        uint(out, len(path))
        x, y = (v // step for v in path[0][0])
        delta(out, x)
        delta(out, y)
        for i, edge in enumerate(path):
            a, b = (v // step for v in edge[3])
            if is_line(edge):
                if i == len(path) - 1:
                    out.append(0)  # close to the existing first vertex
                elif b == y:
                    out.append(2)
                    delta(out, a - x)
                elif a == x:
                    out.append(3)
                    delta(out, b - y)
                else:
                    out.append(1)
                    delta(out, a - x)
                    delta(out, b - y)
                x, y = a, b
            elif any(v % step for p in edge[1:3] for v in p):
                out.append(5)
                delta(out, a - x)
                delta(out, b - y)
                for handle, anchor in ((edge[1], edge[0]), (edge[2], edge[3])):
                    delta(out, handle[0] - anchor[0])
                    delta(out, handle[1] - anchor[1])
                x, y = a, b
            else:
                out.append(4)
                for point in edge[1:]:
                    u, v = (w // step for w in point)
                    delta(out, u - x)
                    delta(out, v - y)
                    x, y = u, v


def build(name, source, fit):
    stats = Counter()
    pages = []
    count = 0
    for page, members in groupby(glyphs(name, source, stats, fit.library), key=lambda g: g[0] >> 8):
        # Each offset is relative to the start of the inflated page.
        raw = bytearray(256 * 4)
        for cp, height, advance, original, spent in members:
            paths = fit(original, SUBGRID*height, spent, stats)
            stats["output"] += sum(map(len, paths))
            struct.pack_into("<I", raw, 4 * (cp & 255), len(raw))
            record(raw, advance, paths)
            count += 1
        pages.append((page, len(raw), zlib.crc32(raw), zlib.compress(raw, level=9, wbits=-15)))
    data = bytearray(struct.pack("<4sIII", b"FGP1", height, count, len(pages)))
    offset = len(data) + 20 * len(pages)
    for page, size, crc, compressed in pages:
        data.extend(struct.pack("<5I", page, offset, len(compressed), size, crc))
        offset += len(compressed)
    for _, _, _, compressed in pages:
        data.extend(compressed)
    print(name, count, "glyphs,", len(data), "bytes,", len(pages), "pages,",
          max(p[1] for p in pages), "max inflated bytes,", dict(stats), flush=True)
    return data


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sources", type=Path)
    parser.add_argument("destination", type=Path)
    parser.add_argument("library", type=Path)
    args = parser.parse_args()
    args.destination.mkdir(parents=True, exist_ok=True)
    fit = Fitter(args.library)
    for group in SOURCES:
        (args.destination / (group + ".fgp")).write_bytes(build(group, args.sources, fit))
