#pragma once

#include "core/types.hpp"

#include <array>
#include <bit>
#include <vector>

namespace frame::material_aliases {

// Same layout as MaterialRecord::toParamsArray and frameMaterialKeys. The
// caller orders candidates, resolves assets and owns the animation tracks.
using Params = std::array<double, 20>;
using Bits = std::array<u64, 20>;
inline bool same(const Params& a, const Params& b) {
    return std::bit_cast<Bits>(a) == std::bit_cast<Bits>(b);
}

// First exact match wins. Keep only candidate indices, never a second copy
// of a scene's materials, texture bytes or animation curves.
inline void plan(u32 count, auto&& params, auto&& group, auto&& sameBindings, auto&& accept) {
    if (!count) return;
    std::vector<u32> slots(size_t(count) * 2, kInvalidU32);
    for (u32 i = 0; i < count; ++i) {
        const auto& p = params(i);
        u64 hash = group(i);
        for (u64 v : std::bit_cast<Bits>(p)) hash = (hash ^ v) * 0x9e3779b97f4a7c15ull;
        hash = (hash ^ (hash >> 33)) * 0xff51afd7ed558ccdull;
        auto k = static_cast<size_t>((hash ^ (hash >> 33)) % slots.size());
        while (slots[k] != kInvalidU32) {
            const u32 j = slots[k];
            if (same(p, params(j)) && sameBindings(i, j)) break;
            if (++k == slots.size()) k = 0;
        }
        if (slots[k] == kInvalidU32) slots[k] = i;
        accept(i, slots[k]);
    }
}

} // namespace frame::material_aliases
