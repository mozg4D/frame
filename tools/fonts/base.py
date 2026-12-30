"""Prepare a standalone 812-glyph C++ header without replacing the live font."""

import argparse
from collections import Counter
from hashlib import sha256
from math import dist
from pathlib import Path
import struct
import subprocess

from read_pack import read_pack

ROOT = Path(__file__).resolve().parents[2]
BASELINE = -49.300000000000004
LINE_HEIGHT = 184.20000000000002
CONTROL_SHA = "98b4b25d0d3123b1675477661270bfbade1c48dbf17f023424ab6bc58d0ed0be"


def plus(a, b):
    return a[0]+b[0], a[1]+b[1]


def half(a, b):
    return (a[0]+b[0])/2, (a[1]+b[1])/2


def restore(loop, stats):
    # The previous converter split one side of every digon at t=0.5.
    # Require agreement at all three internal controls before reversing it.
    if len(loop) == 3:
        for i in range(3):
            left, right, other = loop[i:] + loop[:i]
            a, ha, hb, soft = left
            b, hc, hd, soft2 = right
            end = other[0]
            u, v = plus(ha, ha), plus(hd, hd)
            middle = half(plus(a, u), plus(end, v))
            l2, r1 = half(plus(a, ha), middle), half(middle, plus(end, hd))
            error = max(dist(plus(b, hb), l2), dist(plus(b, hc), r1), dist(b, half(l2, r1)))
            if error < 1e-10:
                stats["undoSplit"] += 1
                stats["joinError"] = max(stats["joinError"], error)
                return [(a, u, v, soft or soft2), other]

    for i, (p, ha, hb, _) in enumerate(loop):
        nxt = (i+1) % len(loop)
        q, ha2, hb2, soft2 = loop[nxt]
        if dist(p, q) >= 1:
            continue
        if len(loop) < 4 or any(ha+hb):
            raise ValueError("Unexpected short span in the original font")
        # Keep relative handles. Both affected endpoints and their adjacent
        # controls move by half the length of the deleted straight seam.
        stats["short"] += 1
        stats["maxMove"] = max(stats["maxMove"], dist(p, q)/2)
        loop[nxt] = (half(p,q), ha2, hb2, soft2)
        del loop[i]
        break
    return loop


def original(stats):
    script = """
import fs from 'node:fs';
import {loadFrameWasm} from './native/wasm/frame_wasm_loader.mjs';
const core = await loadFrameWasm(fs.readFileSync('wasm/frame-core.wasm'));
process.stdout.write(core.splineFontControlBytes());
"""
    raw = subprocess.check_output(["node", "--input-type=module", "-e", script], cwd=ROOT)
    if sha256(raw).hexdigest() != CONTROL_SHA:
        raise ValueError("The original 591-glyph reference changed")
    pos = 0

    def take(fmt):
        nonlocal pos
        item = struct.unpack_from("<"+fmt, raw, pos)
        pos += struct.calcsize("<"+fmt)
        return item

    while pos < len(raw):
        cp, advance, count = take("IdI")
        paths = []
        for _ in range(count):
            loop = []
            for _ in range(take("I")[0]):
                item = take("9dB")
                loop.append((item[:2], item[3:5], item[6:8], item[9]))
            paths.append(restore(loop, stats))
        yield cp, advance, paths


def convert(packed):
    for cp, height, w, paths in packed:
        scale = 100 / height
        contours = []
        for path in paths:
            loop = []
            for a, b, c, d in path:
                p = ((a[0]-w/2)*scale, a[1]*scale+BASELINE)
                ha = ((b[0]-a[0])*scale, (b[1]-a[1])*scale)
                hb = ((c[0]-d[0])*scale, (c[1]-d[1])*scale)
                loop.append((p, ha, hb, a!=b or c!=d))
            contours.append(loop)
        yield cp, w*scale, contours


def base(directory):
    stats = Counter()
    glyphs = list(original(stats))
    if stats["undoSplit"] != 148 or stats["short"] != 6:
        raise ValueError(f"Unexpected legacy geometry {stats}")
    print("Existing glyphs", len(glyphs), dict(stats))
    glyphs.extend(convert(read_pack((directory / "additions.fgp").read_bytes())))
    if len(glyphs) != 812 or len({cp for cp, _, _ in glyphs}) != 812:
        raise ValueError("Unexpected base coverage")
    return glyphs


def write_header(glyphs, destination):
    # Emit the same dictionary, contour and character tables as the existing
    # C++ reader. Store a contour only once, even for repeated accents.
    numbers, unique = {}, {}
    contours, chars = bytearray(), bytearray()
    nodes = digons = 0

    def index(out, n):
        while n >= 128:
            out.append(128 | (n & 127))
            n >>= 7
        out.append(n)

    def number(out, value):
        index(out, numbers.setdefault(value, len(numbers)))

    for cp, advance, paths in glyphs:
        index(chars, cp)
        number(chars, advance)
        index(chars, len(paths))
        for loop in paths:
            nodes += len(loop)
            digons += len(loop) == 2
            if len(loop) < 2 or any(dist(p[0],loop[i-1][0]) < 1-1e-10 for i,p in enumerate(loop)):
                raise ValueError(f"U+{cp:04X} violates knot spacing")
            key = tuple(loop)
            if key not in unique:
                unique[key] = len(unique)
                index(contours, len(loop))
                for point, ha, hb, soft in loop:
                    number(contours, point[0])
                    number(contours, point[1])
                    index(contours, int(soft) | (int(any(ha)) << 1) | (int(any(hb)) << 2))
                    for handle in (ha, hb):
                        if any(handle):
                            number(contours, handle[0])
                            number(contours, handle[1])
            index(chars, unique[key])

    def array(t, name, values, width):
        rows = [f"inline constexpr {t} {name}[{len(values)}] = {{"]
        rows += ["    " + ",".join(map(str, values[i:i+width])) + "," for i in range(0, len(values), width)]
        return "\n".join(rows + ["};"])

    lines = ['#pragma once', '// Prepared spline data. See fonts/README.md and fonts/OFL.txt.',
             '#include "core/types.hpp"', 'namespace frame::parametric::embedded_font {',
             f'inline constexpr f64 kLineHeight = {LINE_HEIGHT};',
             f'inline constexpr f64 kBaseline = {BASELINE};',
             f'inline constexpr u32 kCharacterCount = {len(glyphs)}u;',
             f'inline constexpr u32 kContourCount = {len(unique)}u;',
             f'inline constexpr u32 kNumberCount = {len(numbers)}u;',
             array('f64', 'kNumbers', list(numbers), 8),
             f'inline constexpr u32 kContoursSize = {len(contours)}u;',
             array('u8', 'kContours', contours, 24),
             f'inline constexpr u32 kCharactersSize = {len(chars)}u;',
             array('u8', 'kCharacters', chars, 24), '}']
    if destination.resolve() == (ROOT / 'native/src/geometry/frame_font_data.hpp').resolve():
        raise ValueError("Choose a staging path")
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_text("\n".join(lines)+"\n", encoding="utf-8", newline="\n")
    print(len(glyphs), "characters,", nodes, "knots,", digons, "digons,",
          8*len(numbers)+len(contours)+len(chars), "table bytes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--directory", type=Path, default=ROOT / "fonts")
    args = parser.parse_args()
    write_header(base(args.directory), args.output)
