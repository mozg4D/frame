"""Prepare a standalone 812-glyph C++ header without replacing the live font."""

import argparse
from hashlib import sha256
from math import dist
from pathlib import Path
import re
import struct
import subprocess

from read_pack import metrics, read_pack

ROOT = Path(__file__).resolve().parents[2]
BASELINE = -49.300000000000004
LINE_HEIGHT = 184.20000000000002
CONTROL_SHA = "98b4b25d0d3123b1675477661270bfbade1c48dbf17f023424ab6bc58d0ed0be"
ORIGINAL = "5e566d75631f08713c14a37882ae0ff74aab2b0a:native/src/geometry/frame_font_data.hpp"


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
    # Read the canonical Float64 control net directly from its text source.
    header = subprocess.check_output(["git", "show", ORIGINAL], cwd=ROOT, text=True)

    def table(name, cast=int):
        body = header.split(name+"[", 1)[1].split("{", 1)[1].split("}", 1)[0]
        return [cast(v) for v in body.split(",") if v.strip()]

    def unpack(name):
        value = shift = 0
        for byte in table(name):
            value |= (byte & 127) << shift
            if byte < 128:
                yield value
                value = shift = 0
            else:
                shift += 7
        if shift:
            raise ValueError("Truncated font table")

    numbers = table("kNumbers", float)
    rows = unpack("kContours")
    loops = []
    for count in rows:
        loop = []
        for _ in range(count):
            anchor = numbers[next(rows)], numbers[next(rows)]
            flags = next(rows)
            a = (numbers[next(rows)], numbers[next(rows)]) if flags & 2 else (0., 0.)
            b = (numbers[next(rows)], numbers[next(rows)]) if flags & 4 else (0., 0.)
            loop.append((anchor, a, b, flags & 1))
        loops.append(loop)

    glyphs = unpack("kCharacters")
    controls = [(cp, numbers[next(glyphs)], [loops[next(glyphs)] for _ in range(next(glyphs))])
                for cp in glyphs]
    controls.sort(key=lambda row: row[0] if 48 <= row[0] <= 57 else 58)
    digest = sha256()
    for cp, width, paths in controls:
        digest.update(struct.pack("<IdI", cp, width, len(paths)))
        for path in paths:
            digest.update(struct.pack("<I", len(path)))
            for p, a, b, soft in path:
                digest.update(struct.pack("<9dB", *p, 0, *a, 0, *b, 0, soft))
    if digest.hexdigest() != CONTROL_SHA:
        raise ValueError("The original 591-glyph reference changed")
    for cp, width, paths in controls:
        yield cp, width, [restore(list(path), stats) for path in paths]


BASE_HEADER = ROOT / 'native/src/geometry/frame_font_data.hpp'


def prepared(name, directory=None):
    if directory is not None:
        return (directory / (name + '.fgp')).read_bytes()
    if name == 'cjk':
        return (ROOT / 'font').read_bytes()
    if name != 'base':
        raise ValueError(name)
    source = BASE_HEADER.read_text(encoding='utf-8')
    body = source.split(' kData[', 1)[1].split('{', 1)[1].split('};', 1)[0]
    return bytes(map(int, re.findall(r'[0-9]+', body)))


def coverage(packed):
    # A high-byte lookup and a shared 256-bit bitmap select the exact repertoire.
    # Empty and full pages are common. No compressed contour data is duplicated.
    pages = {}
    for cp, _ in read_pack(packed):
        pages[cp >> 8] = pages.get(cp >> 8, 0) | (1 << (cp & 255))
    unique = {0: 0}
    indices = []
    for page in range(max(pages) + 1):
        indices.append(unique.setdefault(pages.get(page, 0), len(unique)))
    masks = b''.join(value.to_bytes(32, 'little') for value in unique)
    return indices, masks


def write_header(directory, destination):
    packed = prepared('base', directory)
    indices, masks = coverage(prepared('cjk', directory))
    records = list(read_pack(packed))
    pages = struct.unpack_from('<I', packed, 12)[0]
    contours = sum(metrics(record)[2] for _, record in records)
    if len(records) != 812:
        raise ValueError("Unexpected base repertoire")
    if destination.resolve() == BASE_HEADER.resolve():
        raise ValueError("Choose a staging path")
    lines = ['#pragma once', '// Generated by tools/fonts/base.py. See tools/fonts/README.md and tools/fonts/OFL.txt.',
             '#include "core/types.hpp"', 'namespace frame::parametric::embedded_font {',
             f'inline constexpr f64 kLineHeight = {LINE_HEIGHT};',
             f'inline constexpr f64 kBaseline = {BASELINE};',
             f'inline constexpr u32 kCharacterCount = {len(records)}u;',
             f'inline constexpr u32 kPageCount = {pages}u;',
             f'inline constexpr u32 kContourCount = {contours}u;',
            ]
    for name, data in (('kData', packed), ('kFontPage', indices), ('kFontMask', masks)):
        scalar = 'u8' if max(data) < 256 else 'u16'
        lines.append(f'inline constexpr {scalar} {name}[{len(data)}] = {{')
        for i in range(0, len(data), 24):
            lines.append('    ' + ','.join(map(str, data[i:i+24])) + ',')
        lines.append('};')
    lines.append('}')
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_text("\n".join(lines)+"\n", encoding="utf-8", newline="\n")
    print(len(records), "characters,", len(packed), "packed bytes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--directory", type=Path)
    args = parser.parse_args()
    write_header(args.directory, args.output)
