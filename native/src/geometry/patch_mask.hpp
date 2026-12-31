#pragma once

#include "core/types.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <limits>
#include <span>
#include <vector>

namespace frame::patch_mask {

using Range = std::array<u32, 2>; // First triangle and count in source-cell order.

inline std::vector<Range> ranges(std::span<const u32> ids, size_t cells) {
    std::vector<Range> out(cells);
    for (size_t i = 0; i < ids.size(); ++i) {
        if (ids[i] >= cells) return {};
        auto& [first, count] = out[ids[i]];
        if (!count) first = static_cast<u32>(i);
        if (size_t(first) + count != i) return {};
        ++count;
    }
    return out;
}

inline bool markFaces(std::span<u8> bits, std::span<const u32> faces,
                      u64 limit = std::numeric_limits<u64>::max()) {
    limit = std::min(limit, u64(bits.size()) * 8);
    for (u32 f : faces) {
        if (f >= limit) return false;
        bits[f >> 3] |= static_cast<u8>(1u << (f & 7u));
    }
    return true;
}

// HASH stores bytes and the GPU reads little-endian words. Visit selected
// runs relative to the requested window, clipping both partial boundaries.
template<typename Word, class Fn>
inline void selected(std::span<const Word> bits, size_t first, size_t count, Fn emit) {
    constexpr u32 width = std::numeric_limits<Word>::digits;
    const u64 total = u64(bits.size()) * width;
    if (first >= total || !count) return;
    const u64 end = first + std::min<u64>(count, total - first);
    for (u64 base = first - first % width; base < end; base += width) {
        u32 word = bits[static_cast<size_t>(base / width)];
        if (!word) continue;
        if (base < first) word &= ~0u << (first - base);
        if (end - base < width) word &= (1u << (end - base)) - 1;
        while (word) {
            const u32 low = std::countr_zero(word);
            const u32 n = std::countr_one(word >> low);
            emit(static_cast<size_t>(base + low - first), n);
            if (low + n == width) break;
            word &= ~0u << (low + n);
        }
    }
}

template<class Word, class Slot>
inline void overlay(std::span<const Word> mask, size_t first, std::span<Slot> slots, Slot value) {
    selected(mask, first, slots.size(), [&](size_t index, u32 count) {
        if (count == 1) slots[index] = value;
        else std::fill_n(slots.data() + index, count, value);
    });
}

// K.faces is a little-endian bit set. A partially painted cell must never
// silently expand to a whole cell (or disappear) during retessellation.
template<bool paint, class Byte>
inline u32 visit(Range range, std::span<Byte> bits) {
    const u64 end = u64(range[0]) + range[1];
    if (end > u64(bits.size()) * 8) return 0;
    u32 covered = 0;
    for (u64 f = range[0]; f < end;) {
        const u32 lo = f & 7, n = static_cast<u32>(std::min<u64>(8 - lo, end - f));
        const u32 mask = ((1u << n) - 1) << lo;
        if constexpr (paint) bits[f >> 3] |= static_cast<u8>(mask);
        else covered += std::popcount(bits[f >> 3] & mask);
        f += n;
    }
    return covered;
}

inline bool capture(std::span<const Range> layout, std::span<const u8> bits, std::vector<u32>& cells) {
    cells.clear();
    u64 remaining = 0;
    for (u8 b : bits) remaining += std::popcount(b);
    if (!remaining) return false;
    for (size_t i = 0; i < layout.size(); ++i) {
        const auto count = visit<false>(layout[i], bits);
        if (!count) continue;
        if (count != layout[i][1] || count > remaining) return false;
        remaining -= count;
        cells.push_back(static_cast<u32>(i));
    }
    return !remaining;
}

inline bool paint(std::span<const Range> layout, std::span<const u32> cells, std::span<u8> bits) {
    std::ranges::fill(bits, u8{});
    for (u32 cell : cells) {
        if (cell >= layout.size() || u64(layout[cell][0]) + layout[cell][1] > u64(bits.size()) * 8) return false;
        visit<true>(layout[cell], bits);
    }
    return true;
}

} // namespace frame::patch_mask
