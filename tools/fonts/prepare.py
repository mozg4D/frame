"""Build the base and optional CJK spline data. FontTools is an offline dependency."""

import argparse
import ctypes as ct
from collections import Counter
from hashlib import sha256
from pathlib import Path

from fontTools.pens.basePen import BasePen
from fontTools.ttLib import TTFont

from curves import line, reduce_contour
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


def records(name, directory, fit, stats, simplify=True):
    from polar import legacy_glyphs
    def additions():
        face = 1 if name == "base" else 2
        group = "additions" if face == 1 else "cjk"
        for cp, height, width, paths, spent in glyphs(group, directory, stats, fit.library):
            fitted = fit(paths, SUBGRID*height, spent, stats) if simplify else paths
            yield cp, face, width, paths, spent, fitted

    if name == "base":
        yield from sorted([*legacy_glyphs(), *additions()])
    else:
        yield from additions()


if __name__ == "__main__":
    from polar import Codec, write_pack
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sources", type=Path)
    parser.add_argument("destination", type=Path)
    parser.add_argument("library", type=Path)
    args = parser.parse_args()
    args.destination.mkdir(parents=True, exist_ok=True)
    fit = Fitter(args.library)
    codec = Codec(fit.library)
    for group in ("base", "cjk"):
        stats = Counter()
        series = records(group, args.sources, fit, stats)
        write_pack(((item[0], codec.pack(*item)) for item in series),
                   args.destination / (group + ".fgp"))
        print(group, dict(stats), flush=True)
