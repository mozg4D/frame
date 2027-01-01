#pragma once

#include "core/math.hpp"

#include <bit>
#include <type_traits>
#include <vector>

namespace frame::geometry {
namespace detail {

inline u64 mixRow(u64 key) {
    key = (key ^ (key >> 30)) * 0xbf58476d1ce4e5b9ull;
    key = (key ^ (key >> 27)) * 0x94d049bb133111ebull;
    key ^= key >> 31;
    return key;
}

inline u64 positionKey(Vec3f p) {
    auto bits = [](f32 c) { return c == 0 ? 0u : std::bit_cast<u32>(c); };
    return ((u64{bits(p.x)} << 32) | bits(p.y)) ^ (bits(p.z) * 0x9e3779b97f4a7c15ull);
}

// One row index per occupied slot. Resolve collisions against the original
// arrays so even tiny CAD details cannot be lost to a quantized hash.
template<bool powerOfTwo = false, class Equal>
u32 findRow(std::vector<u32>& table, u64 key, u32 row, Equal same) {
    key = mixRow(key);
    size_t slot = powerOfTwo ? static_cast<size_t>(key) & (table.size() - 1) : key % table.size();
    while (table[slot] != kInvalidU32) {
        if (same(table[slot])) return table[slot];
        if constexpr (powerOfTwo) slot = (slot + 1u) & (table.size() - 1u);
        else if (++slot == table.size()) slot = 0;
    }
    return table[slot] = row;
}

template<bool powerOfTwo = false, class PointAt>
u32 positionRow(std::vector<u32>& table, u32 row, Vec3f p, PointAt get) {
    const u64 key = positionKey(p);
    return findRow<powerOfTwo>(table, key, row, [&](u32 j) {
        const auto q = get(j);
        return p.x == q.x && p.y == q.y && p.z == q.z;
    });
}

} // namespace detail

// Stream finite input into either packed XYZ or Vec3f output, in first-use order.
// Signed zeros compare equal. The source format controls the stored sign.
class PositionIndex {
    std::vector<u32> table;
public:
    PositionIndex() = default;
    explicit PositionIndex(size_t estimate) {
        if (estimate && estimate <= std::bit_floor(table.max_size()) / 2u)
            table.assign(std::bit_ceil(estimate * 2u), kInvalidU32);
    }

    template<class T>
#if defined(__EMSCRIPTEN__)
    // Keep the three Float32 coordinates in registers in the STL import loop.
    [[clang::always_inline]]
#endif
    u32 insert(Vec3f p, std::vector<T>& points, bool positiveZero = false) {
        constexpr bool packed = std::is_same_v<T, f32>;
        constexpr size_t step = packed ? 3 : 1;
        const size_t count = points.size() / step;
        if (count >= kInvalidU32 || points.size() > points.max_size() - step) return kInvalidU32;
        auto get = [&](size_t i) -> Vec3f {
            if constexpr (packed) return {points[3*i], points[3*i+1], points[3*i+2]};
            else return points[i];
        };
        if ((u64(count) + 1u) * 10u >= u64(table.size()) * 7u) {
            if (table.size() > table.max_size() / 2u) return kInvalidU32;
            table.assign(table.empty() ? 64 : table.size() * 2u, kInvalidU32);
            for (u32 i = 0; i < count; ++i) detail::positionRow<true>(table, i, get(i), get);
        }
        const auto id = detail::positionRow<true>(table, static_cast<u32>(count), p, get);
        if (id == count) {
            if (positiveZero) {
                if (p.x == 0) p.x = 0;
                if (p.y == 0) p.y = 0;
                if (p.z == 0) p.z = 0;
            }
            if constexpr (packed) points.insert(points.end(), {p.x, p.y, p.z});
            else points.push_back(p);
        }
        return id;
    }
};

} // namespace frame::geometry
