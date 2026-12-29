#pragma once

#include "core/types.hpp"

#include <algorithm>
#include <array>
#include <bit>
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
