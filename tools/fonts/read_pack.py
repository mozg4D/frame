"""Read prepared glyph data independently of FontTools for offline checks."""

import struct
import zlib


def read_glyph(data, start, stop):
    stream = iter(data[start:stop])

    def uint():
        value = 0
        for shift in range(0, 32, 7):
            b = next(stream)
            value |= (b & 127) << shift
            if b < 128:
                return value
        raise ValueError("Oversized integer")

    def delta():
        v = uint()
        return (v >> 1) ^ -(v & 1)

    width, code = divmod(uint(), 4)
    if code == 3:
        raise ValueError("Unknown glyph grid")
    step = (32, 16, 1)[code]
    paths = []
    for _ in range(uint()):
        n = uint()
        pos = first = (step * delta(), step * delta())
        path = []
        for i in range(n):
            tag = next(stream)
            if tag == 5:
                end = pos[0] + step * delta(), pos[1] + step * delta()
                a = pos[0] + delta(), pos[1] + delta()
                b = end[0] + delta(), end[1] + delta()
                path.append((pos, a, b, end))
            elif tag == 4:
                a = pos[0] + step * delta(), pos[1] + step * delta()
                b = a[0] + step * delta(), a[1] + step * delta()
                end = b[0] + step * delta(), b[1] + step * delta()
                path.append((pos, a, b, end))
            else:
                if tag == 0 and i == n - 1:
                    end = first
                elif tag in (1, 2, 3):
                    end = (pos[0] + (0 if tag == 3 else step * delta()),
                           pos[1] + (0 if tag == 2 else step * delta()))
                else:
                    raise ValueError("Invalid span tag")
                path.append((pos, pos, end, end))
            pos = end
        if pos != first or not path:
            raise ValueError("Broken closure")
        paths.append(path)
    if next(stream, None) is not None:
        raise ValueError("Unconsumed glyph data")
    return width, paths


def read_pack(data):
    magic, height, count, pages = struct.unpack_from("<4sIII", data)
    if magic != b"FGP1" or not height:
        raise ValueError("Bad glyph header")
    expected, last, seen = 16 + 20 * pages, -1, 0
    for i in range(pages):
        page, offset, size, length, crc = struct.unpack_from("<5I", data, 16 + 20 * i)
        if page <= last or offset != expected or offset + size > len(data):
            raise ValueError("Bad glyph directory")
        last, expected = page, offset + size
        raw = zlib.decompress(data[offset:expected], wbits=-15)
        if len(raw) != length or zlib.crc32(raw) != crc:
            raise ValueError("Bad glyph page")
        slots = [(j, x) for j, x in enumerate(struct.unpack_from("<256I", raw)) if x]
        if not slots or slots[0][1] != 1024:
            raise ValueError("Bad glyph offsets")
        for j, (slot, start) in enumerate(slots):
            cp = page * 256 + slot
            stop = slots[j + 1][1] if j + 1 < len(slots) else length
            if not start < stop <= length or 0xD800 <= cp <= 0xDFFF or cp > 0x10FFFF:
                raise ValueError("Invalid glyph index")
            width, paths = read_glyph(memoryview(raw), start, stop)
            yield cp, height * 32, width * 32, paths
            seen += 1
    if seen != count or expected != len(data):
        raise ValueError("Bad glyph totals")
