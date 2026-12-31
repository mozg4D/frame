"""Offline bridge to the shared polar reader and geometric verifier."""
import ctypes as ct
from itertools import groupby
from pathlib import Path
import struct
import zlib

from curves import signed_area20

HEIGHT = (2000, 4284, 733)
D, I, B = ct.c_double, ct.c_int, ct.c_ubyte
PD, PI, PB = ct.POINTER(D), ct.POINTER(I), ct.POINTER(B)


def uleb(n):
    result = bytearray()
    while n >= 128:
        result.append(128 | (n & 127))
        n >>= 7
    result.append(n)
    return result


def as_cubics(paths):
    n = sum(map(len, paths))
    coords = (D * (8 * n))(*(v for p in paths for edge in p for a in edge for v in a))
    counts = (I * len(paths))(*map(len, paths))
    return coords, counts


def legacy_glyphs():
    from collections import Counter
    from base import BASELINE, original, plus
    stats = Counter()
    for cp, width, paths in original(stats):
        loops = []
        def anchor(p):
            # Quantize relative to the same left bearing and baseline as
            # the other faces, independent of the width of this glyph.
            x, y = (p[0]+width/2)*640, (p[1]-BASELINE)*640
            if max(abs(x-round(x)), abs(y-round(y))) > 1e-7:
                raise ValueError("Off-grid legacy knot")
            return round(x), round(y)

        for loop in paths:
            path = []
            for i, (p, ha, hb, _) in enumerate(loop):
                a = anchor(p)
                b = anchor(loop[(i+1) % len(loop)][0])
                path.append((a, plus(a, (ha[0]*640, ha[1]*640)), plus(b, (hb[0]*640, hb[1]*640)), b))
            loops.append(path)
        # Reserve the largest legacy seam displacement for every old glyph.
        yield cp, 0, round(width*20), loops, 160., loops
    if stats["undoSplit"] != 148 or stats["short"] != 6:
        raise ValueError(f"Unexpected legacy geometry {stats}")


class Codec:
    def __init__(self, library):
        self.encode = library.encodePolar
        self.encode.argtypes = PD, PI, PD, PI, I, D, D, PB, I
        self.encode.restype = I
        self.audit = library.auditPolar
        self.audit.argtypes = PB, I, PD, PI, I, D, PD, PD, PI, PI
        self.audit.restype = I

    def pack(self, cp, face, advance, paths, spent, fitted):
        record = uleb(advance*4 + face) + uleb(len(paths))
        if not paths:
            return record
        height = HEIGHT[face]*32
        src, counts = as_cubics(paths)
        target, sizes = as_cubics(fitted)
        out = (B * (sum(sizes)*32))()
        n = self.encode(src, counts, target, sizes, len(paths), height, height*.005-spent,
                        out, len(out))
        if n < 0:
            raise ValueError(f"U+{cp:04X} encoding failed ({n})")
        record.extend(out[:n])
        return record

    def verify(self, record, cp, face, advance, paths, spent, stats):
        height = HEIGHT[face]*32
        src, counts = as_cubics(paths)
        meta = (I*5)()
        dst, sizes = type(src)(), type(counts)()
        bound = D()
        n = self.audit((B*len(record)).from_buffer_copy(record), len(record),
                       src, counts, len(paths), height*.005-spent, ct.byref(bound), dst, sizes, meta)
        if n < 0 or tuple(meta[:2]) != (face, advance):
            raise ValueError(f"U+{cp:04X} polar verification failed ({n})")
        stats["smooth"] += meta[2]
        stats["corners"] += meta[3]
        stats["aligned"] += meta[4]
        stats["knots"] += n
        stats["contours"] += len(paths)
        stats["digons"] += sum(size == 2 for size in sizes)
        values = iter(dst)
        result = []
        for old, size in zip(paths, sizes):
            loop = [tuple((next(values), next(values)) for _ in range(4)) for _ in range(size)]
            if face == 0 and [e[0] for e in old] != [e[0] for e in loop]:
                raise ValueError(f"U+{cp:04X} moved a legacy knot")
            if signed_area20(old)*signed_area20(loop) <= 0:
                raise ValueError(f"U+{cp:04X} changed winding")
            result.append(loop)
        return result, (spent+bound.value)*100/height


def write_pack(records, destination):
    pages = []
    count = 0
    for page, entries in groupby(records, key=lambda g: g[0] >> 8):
        slots = [b'']*256
        for cp, record in entries:
            if slots[cp & 255] or not record:
                raise ValueError("Invalid record")
            slots[cp & 255] = record
            count += 1
        raw = b''.join(uleb(len(s)) for s in slots) + b''.join(slots)
        pages.append((page, len(raw), zlib.crc32(raw), zlib.compress(raw, level=9, wbits=-15)))
    data = bytearray(struct.pack("<4sIII", b"FGP2", 0, count, len(pages)))
    offset = len(data) + 20*len(pages)
    for page, size, crc, compressed in pages:
        data.extend(struct.pack("<5I", page, offset, len(compressed), size, crc))
        offset += len(compressed)
    for _, _, _, compressed in pages:
        data.extend(compressed)
    print(destination, count, "glyphs,", len(data), "bytes,", len(pages), "pages,",
          max(p[1] for p in pages), "max inflated bytes,", sum(p[1] for p in pages), "inflated bytes", flush=True)
    Path(destination).write_bytes(data)
