#pragma once

#include "core/types.hpp"

namespace frame::hash::wire {

// Portable wire operations. deploy_wasm.py projects these function bodies
// into the synchronous HASH reader used at startup, in popups and in workers.
// Keep arithmetic exact in a JS Number. Only the adapters touch host storage.
template<class Reader>
i64 readUint(Reader& io) {
    i64 value = 0;
    i64 factor = 1;
    for (int i = 0; i < 8; ++i) {
        const auto b = io.byte();
        if (b < 0) return -1;
        value += (b & 127) * factor;
        if (value > 9007199254740991) return io.overflow();
        if (!(b & 128)) {
            if (i && !b) return io.noncanonical();
            return value;
        }
        factor *= 128;
    }
    return io.overflow();
}

template<class Writer>
void writeUint(Writer& io, u64 value) {
    while (value >= 128) {
        const auto part = value & 127;
        io.byte(part + 128);
        value = (value - part) / 128;
    }
    io.byte(value);
}

inline constexpr int elementWidth(int kind) {
    if (kind < 0 || kind > 8) return 0;
    if (kind < 2 || kind == 8) return 1;
    if (kind < 4) return 2;
    return kind == 7 ? 8 : 4;
}

template<class Reader>
auto readToken(Reader& io, bool property) {
    const auto tag = io.byte();
    if (property && tag != 7 && tag != 8 && tag != 12) return io.invalidProperty();
    if (tag < 0 || tag > 14) return io.unknown();
    if (tag <= 3) return io.literal(tag);
    if (tag == 6) return io.real();
    const auto kind = tag == 11 ? io.byte() : 0;
    const auto n = readUint(io);
    if (n < 0) return io.unknown();
    if (tag == 4 || tag == 5) return io.integer(tag == 4 ? n : -n - 1);
    if (tag == 8) return io.reference(n);
    if (tag == 11) {
        const auto width = elementWidth(kind);
        if (!width || n % width) return io.invalidArray();
    }
    const auto stride = tag == 12 ? 2 : tag == 13 ? 8 : tag == 10 ? 3 : 1;
    if (!io.fits(n, stride)) return io.truncated();
    if (tag == 7 || tag == 12) return io.text(n, tag == 12);
    if (tag == 11) return io.typed(kind, n);
    if (tag == 13 || tag == 14) return io.vector(n, tag == 14);
    return io.container(n, tag == 9, stride);
}

template<class Writer>
void writeInteger(Writer& io, i64 value) {
    io.byte(value < 0 ? 5 : 4);
    writeUint(io, value < 0 ? -(value + 1) : value);
}

template<class Writer>
void writeString(Writer& io, i64 index, bool wide, u64 length) {
    io.byte(index >= 0 ? 8 : wide ? 12 : 7);
    if (index >= 0) writeUint(io, index);
    else writeUint(io, length);
}

template<class Writer>
bool writeTyped(Writer& io, int kind, u64 bytes) {
    const auto width = elementWidth(kind);
    if (!width || bytes % width) return false;
    io.byte(11);
    io.byte(kind);
    writeUint(io, bytes);
    return true;
}

// Bits 0 and 1 mean the host value can be represented in an Int32 or
// Float64 vector, respectively, without a change of its native type.
template<class Inspect>
int vectorTag(Inspect inspect, u64 count) {
    if (count < 3) return 9;
    int mask = 3;
    for (u64 i = 0; i < count && mask; ++i) mask &= inspect(i);
    return mask & 1 ? 14 : mask & 2 ? 13 : 9;
}

template<class Writer>
void writeCollection(Writer& io, u64 count, int tag) {
    io.byte(tag);
    writeUint(io, count);
}

template<class Writer>
void writeWord(Writer& io, i64 n) {
    writeUint(io, n < 0 ? -2 * n - 1 : 2 * n);
}

template<class Reader>
i64 readWord(Reader& io) {
    const auto n = readUint(io);
    if (n < 0 || n > 4294967295) return io.invalidWord();
    return n & 1 ? -(n + 1) / 2 : n / 2;
}

} // namespace frame::hash::wire
