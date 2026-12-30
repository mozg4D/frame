"""Audit the prepared glyphs. Supply the sources to also re-certify every arc."""

import argparse
from collections import Counter
import ctypes as ct
from itertools import zip_longest
import json
from math import dist
from pathlib import Path
import struct
import subprocess

from base import base, convert
from curves import combine, flat, line, reduce_contour, signed_area20
from read_pack import read_pack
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


def check_shape(path, label):
    require(len(path) >= 2 and all(s[0] != s[-1] for s in path), label + " collapsed edge")
    if len(path) == 2:
        require(path[0] != path[1][::-1], label + " retraced digon")
    stats = Counter()
    reduce_contour(path, stats)
    require(not stats, f"{label} redundant nodes {stats}")


def audit(name, directory, original, sources, library, glyphs_to_test):
    actual = read_pack((directory / (name + ".fgp")).read_bytes())
    stats, raw_stats, codes = Counter(), Counter(), set()
    bounds = {}
    if sources:
        from prepare import glyphs
        dll = ct.CDLL(str(library.resolve()))
        expected = glyphs(name, sources, raw_stats, dll)
        comparator = dll.checkContour
        comparator.argtypes = (ct.POINTER(ct.c_double), ct.c_int, ct.POINTER(ct.c_double),
                               ct.c_int, ct.c_double, ct.POINTER(ct.c_double))
        comparator.restype = ct.c_int

        def controls(path):
            return (ct.c_double * (8 * len(path)))(*(v for e in path for p in e for v in p))

    pairs = zip_longest(actual, expected) if sources else ((item, None) for item in actual)
    for packed, reference in pairs:
        cp, height, width, paths = packed
        label = f"U+{cp:04X}"
        require(cp not in original and cp not in codes, label + " duplicate")
        codes.add(cp)
        if name == "cjk" and any(len(path) == 2 for path in paths):
            glyphs_to_test.extend(convert([packed]))
        require(bool(paths) == (cp not in {0x115F, 0x1160, 0x3000, 0x3164, 0xFFA0}),
                label + " unexpected blank")
        if sources:
            code, h, w, old, spent = reference
            require((cp, height, width, len(paths)) == (code, h*32, w*32, len(old)), label + " metrics")
        require(not too_close(paths, height), label + " spacing below 1%")
        for j, path in enumerate(paths):
            check_shape(path, label)
            stats["contours"] += 1
            stats["digons"] += int(len(path) == 2)
            stats["nodes"] += len(path)
            stats["revisits"] += len(path) - len({c[0] for c in path})
            if sources:
                require(signed_area20(old[j]) * signed_area20(path) > 0, label + " winding")
                bound = ct.c_double()
                valid = comparator(controls(old[j]), len(old[j]), controls(path), len(path),
                                   height * 0.005 - spent, ct.byref(bound))
                require(valid, f"{label} contour {j} outside tolerance")
                bounds[cp] = max(bounds.get(cp, 0), 100 * (spent + bound.value) / height)
    if name == "additions":
        chars = "".join((HERE / "additions.txt").read_text(encoding="utf-8").split())
        require(codes == set(map(ord, chars)) and len(codes | original) == 812, "Base coverage")
        require(all(ord(c) in codes for c in "ȚțҚҒӘҰỮệ"), "Missing additions")
        require(stats["digons"] == 14 and stats["revisits"] == 0 and stats["nodes"] <= 3900,
                "Alphabet node budget")
    else:
        require(len(codes) == 43506 and all(ord(c) in codes for c in "中文日本語かなカナ한글\U0002000B"),
                "CJK coverage")
        require(stats["digons"] == 3 and stats["revisits"] == 59 and stats["nodes"] <= 2450000,
                "CJK node budget")
    print(name, len(codes), dict(stats), flush=True)
    if sources:
        worst = max(bounds, key=bounds.get)
        print(f"Source nodes {raw_stats['source']}, max bound {bounds[worst]:.10f} / 100 at U+{worst:04X}")
    return codes


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--directory", type=Path, default=ROOT / "fonts")
    parser.add_argument("--sources", type=Path)
    parser.add_argument("--library", type=Path)
    parser.add_argument("--wasm", type=Path, help="Also test Extrude with the candidate module")
    args = parser.parse_args()
    if bool(args.sources) != bool(args.library):
        parser.error("--sources and --library go together")
    regression()
    fixture = ROOT / "tests/scenes/text-glyph-reference.json"
    covered = {ord(s) for s in json.loads(fixture.read_text(encoding="utf-8"))["glyphs"]}
    require(len(covered) == 591, "Unexpected reference")
    glyphs_to_test = base(args.directory)
    for cp, _, paths in glyphs_to_test:
        for path in paths:
            require(len(path) >= 2 and all(dist(v[0], path[i-1][0]) >= 1-1e-10
                                          for i, v in enumerate(path)), f"U+{cp:04X} base spacing")
    for pack in ("additions", "cjk"):
        covered |= audit(pack, args.directory, covered, args.sources, args.library, glyphs_to_test)
    loops = bytearray()
    for cp, _, paths in glyphs_to_test:
        for path in paths:
            if len(path) == 2:
                loops.extend(struct.pack("<I12d", cp, *(v for e in path for p in e[:3] for v in p)))
    require(len(loops) == 165 * struct.calcsize("<I12d"), "Unexpected digon count")
    if args.wasm:
        subprocess.run(["node", str(HERE / "digons.mjs"), str(args.wasm.resolve())],
                       input=loops, check=True)
    print("PASS", len(covered), "unique codepoints")
