"""Audit the prepared glyphs. Supply the sources to also re-certify every arc."""

import argparse
from collections import Counter
import json
from math import dist
from pathlib import Path
import struct
import subprocess

from base import BASELINE
from curves import combine, flat, line, reduce_contour, signed_area20
from read_pack import read_pack, read_glyph
from spacing import spaced, too_close

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def require(condition, message):
    if not condition:
        raise ValueError(message)


def regression():
    a, b, c, d = (0, 0), (1, 0), (2, 0), (1, 1)
    path = [line(b, c), line(c, d), line(d, a), line(a, a), line(a, b)]
    stats = Counter()
    tri = reduce_contour(path, stats)
    require(len(tri) == 3 and line(a, c) in tri and stats["seam"] == 1, "Cyclic seam")
    require(not combine(line(a, c), line(c, b)), "Reversal")
    require(not flat((a, (8, 0), (-1, 0), c)), "Straight cubic with overshoot")
    require(flat((a, c, a, c)), "Stationary point on straight cubic")
    left = (a, (0, 9), (3, 15), (7, 18))
    right = ((7, 18), (15, 24), (27, 18), (27, 0))
    require(combine(left, right) == (a, (0, 27), (27, 27), (27, 0)), "1/3 split")
    require(not combine(left, (*right[:2], (28, 18), right[3])), "False tangent join")
    left = (a, (4, 4), (4, 6), (4, 6))
    right = ((4, 6), (4, 6), (4, 4), (8, 0))
    require(combine(left, right) == (a, (8, 8), (0, 8), (8, 0)), "Stationary join")

    def polygon(points):
        return [line(p, q) for p, q in zip(points, points[1:] + points[:1])]

    # Check the closing chord as well as internal chords. A narrow gap
    # between independent contours must not cause a weld.
    seam = polygon([(0, 0), (20, 0), (20, 20), (0, 8)])
    nearby = polygon([(21, 0), (31, 0), (31, 10), (21, 10)])
    require(signed_area20(nearby) == 2000, "Area scale")
    require(too_close([seam], 1000) and not too_close([nearby], 1000), "1% boundary")
    refined, error = spaced([seam, nearby], 1000)
    require(len(refined[0]) == 3 and refined[1] == nearby and error == 4, "Seam collapse")
    triangle = polygon([(0, 0), (8, 0), (4, 50)])
    refined, error = spaced([triangle], 1000)
    require(len(refined[0]) == 3 and not too_close(refined, 1000) and error <= 5,
            "Retain a short corner within the error budget")


def audit(name, args, covered, digons):
    from polar import HEIGHT
    records = read_pack((args.directory / (name + ".fgp")).read_bytes())
    stats, verified, codes = Counter(), Counter(), set()
    bound = 0.
    if args.sources:
        from prepare import Fitter, records as source_records
        from polar import Codec
        fitter = Fitter(args.library)
        codec = Codec(fitter.library)
        expected = source_records(name, args.sources, fitter, Counter(), simplify=False)
        pairs = zip(records, expected, strict=True)
    else:
        pairs = ((record, None) for record in records)
    for (cp, data), source in pairs:
        label = f"U+{cp:04X}"
        require(cp not in covered and cp not in codes, label + " duplicate")
        codes.add(cp)
        face, width, paths = read_glyph(data)
        require((face == 2) == (name == 'cjk'), label + " face")
        scale = 100/(32*HEIGHT[face])
        if source:
            code, group, advance, old, spent, _ = source
            require((cp, face, width) == (code, group, advance), label + " metrics")
            checked, error = codec.verify(data, cp, face, width, old, spent, verified)
            require(len(paths) == len(checked), label + " contour count")
            bound = max(error, bound)
            for a, b in zip(paths, checked):
                require(len(a) == len(b) and all(dist(u, v) < 1e-7 for e, f in zip(a,b)
                        for u, v in zip(e, f)), label + " C++ reader disagreement")
        if name == "cjk":
            require(bool(paths) == (cp not in {0x115F, 0x1160, 0x3000, 0x3164, 0xFFA0}),
                    label + " unexpected blank")
        require(not too_close(paths, 32*HEIGHT[face]), label + " spacing below 1%")
        for path in paths:
            require(len(path) >= 2 and signed_area20(path) != 0, label + " collapsed loop")
            stats["contours"] += 1
            stats["nodes"] += len(path)
            stats["revisits"] += len(path) - len({c[0] for c in path})
            if len(path) == 2:
                require(path[0] != path[1][::-1], label + " retraced loop")
                stats["digons"] += 1
                digons.extend(struct.pack("<I", cp))
                for a, b, c, d in path:
                    x, y = (a[0]-16*width)*scale, a[1]*scale+BASELINE
                    digons.extend(struct.pack("<6d", x, y, (b[0]-a[0])*scale, (b[1]-a[1])*scale,
                                             (c[0]-d[0])*scale, (c[1]-d[1])*scale))
    if name == "base":
        chars = (HERE / "additions.txt").read_text(encoding="utf-8").split()
        fixture = ROOT / "tests/scenes/text-glyph-reference.json"
        old = {ord(s) for s in json.loads(fixture.read_text(encoding="utf-8"))["glyphs"]}
        require(codes == old | set(map(ord, "".join(chars))) and len(codes) == 812, "Base coverage")
        require(stats["digons"] == 162 and stats["nodes"] == 11600, "Base topology")
    else:
        require(len(codes) == 43506 and all(ord(c) in codes for c in "中文日本語かなカナ한글\U0002000B"),
                "CJK coverage")
        require(stats["digons"] == 3 and stats["revisits"] == 59 and stats["nodes"] == 2441375,
                "CJK topology")
    if args.sources:
        print("Certified against sources", dict(verified), "max bound", bound, flush=True)
    print(name, len(codes), dict(stats), flush=True)
    covered.update(codes)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--directory", type=Path, default=ROOT / "fonts")
    parser.add_argument("--sources", type=Path)
    parser.add_argument("--library", type=Path)
    parser.add_argument("--wasm", type=Path, help="Run generator tests with a candidate module")
    args = parser.parse_args()
    if bool(args.sources) != bool(args.library):
        parser.error("--sources and --library go together")
    regression()
    covered, digons = set(), bytearray()
    for name in ("base", "cjk"):
        audit(name, args, covered, digons)
    require(len(digons) == 165 * struct.calcsize("<I12d"), "Unexpected digon count")
    if args.wasm:
        subprocess.run(["node", str(HERE / "digons.mjs"), str(args.wasm.resolve())],
                       input=digons, check=True)
    print("PASS", len(covered), "unique codepoints")
