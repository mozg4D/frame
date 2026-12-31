"""Inspect the binary directory and extract packed records for offline checks."""

import struct
import zlib
from math import cos, hypot, sin, tau


def number(stream):
    result = 0
    for shift in range(0, 32, 7):
        x = next(stream)
        result |= (x & 127) << shift
        if x < 128:
            return result
    raise ValueError("Invalid varint")


def metrics(record):
    src = iter(record)
    advance, face = divmod(number(src), 4)
    return face, advance, number(src)


def read_glyph(record):
    """Independent reference using standard trigonometry."""
    src = iter(record)
    width, face = divmod(number(src), 4)
    paths = []

    def delta():
        n = number(src)
        return (n >> 1) ^ -(n & 1)

    def heading():
        angle = sum(next(src) << shift for shift in range(0, bits, 8))
        if angle >= 1 << bits:
            raise ValueError("Invalid angle")
        t = angle*tau/(1 << bits)
        return cos(t), sin(t)

    for _ in range(number(src)):
        info = number(src)
        n, q, grid = info >> 4, (info >> 2) & 3, info & 3
        coarse = (64, 714, 128)[face]
        step = (32, coarse//2, coarse, 1)[grid]
        bits = (8, 10, 14, 24)[q]
        unit = (160, 357, 64)[face] if not q and grid in (1, 2) else 32/(1, 2, 16, 8192)[q]
        if n < 2 or n > len(record):
            raise ValueError("Invalid knot count")
        tags = [next(src) for _ in range(n)]
        knots = []
        x = y = 0
        for tag in tags:
            if tag >= 128 or not tag & 120:
                raise ValueError("Invalid anchor tag")
            if tag & 32:
                x = knots[0][0]
            elif tag & 8:
                x += step*delta()
            if tag & 64:
                y = knots[0][1]
            elif tag & 16:
                y += step*delta()
            knots.append((x, y))
        edges = [[p, p, knots[(i+1) % n], knots[(i+1) % n]] for i, p in enumerate(knots)]
        for i, tag in enumerate(tags):
            x, y = knots[i]
            a = unit*number(src) if tag & 1 else 0
            b = unit*number(src) if tag & 2 else 0
            if tag & 4:
                if a and b:
                    common = heading()
                else:
                    u, v = knots[(i+1) % n] if a else knots[i-1]
                    dx, dy = (u-x, v-y) if a else (x-u, y-v)
                    d = hypot(dx, dy)
                    common = dx/d, dy/d
            if a:
                u, v = common if tag & 4 else heading()
                edges[i-1][2] = x-u*a, y-v*a
            if b:
                u, v = common if tag & 4 else heading()
                edges[i][1] = x+u*b, y+v*b
        paths.append(list(map(tuple, edges)))
    if next(src, None) is not None:
        raise ValueError("Trailing glyph data")
    return face, width, paths


def read_pack(data):
    magic, reserved, count, pages = struct.unpack_from("<4sIII", data)
    if magic != b"FGP2" or reserved:
        raise ValueError("Bad glyph header")
    expected, last, seen = 16 + 20*pages, -1, 0
    for i in range(pages):
        page, offset, size, length, crc = struct.unpack_from("<5I", data, 16 + 20*i)
        if page <= last or offset != expected or offset + size > len(data):
            raise ValueError("Bad glyph directory")
        last, expected = page, offset+size
        raw = zlib.decompress(data[offset:expected], wbits=-15)
        if len(raw) != length or zlib.crc32(raw) != crc:
            raise ValueError("Bad glyph page")
        at, sizes = 0, []
        for _ in range(256):
            n = 0
            for shift in range(0, 32, 7):
                x = raw[at]
                at += 1
                n |= (x & 127) << shift
                if x < 128:
                    break
            else:
                raise ValueError("Bad glyph size")
            sizes.append(n)
        if not any(sizes) or at + sum(sizes) != length:
            raise ValueError("Bad page size")
        for slot, size in enumerate(sizes):
            if not size:
                continue
            cp = page*256 + slot
            if 0xD800 <= cp <= 0xDFFF or cp > 0x10FFFF:
                raise ValueError("Invalid code point")
            yield cp, raw[at:at+size]
            seen += 1
            at += size
    if seen != count or expected != len(data):
        raise ValueError("Bad glyph totals")
