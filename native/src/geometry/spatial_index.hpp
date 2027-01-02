#pragma once

#include "core/math.hpp"

#include <algorithm>
#include <bit>
#include <numeric>
#include <span>

namespace frame::spatial {

// Eight primitives per leaf is a layout choice. The tree grows with the input.
// In the last complete level the partition sizes differ by at most one.
// Only the bins still containing more than eight items need another split.
constexpr u32 leafSize = 8;
constexpr u32 medianNodeCount(u32 n) noexcept {
    if (n < leafSize) return n ? 1u : 0u;
    const u32 bins = std::bit_floor(n / leafSize);
    return 2 * (bins + std::min(bins, n - bins * leafSize)) - 1;
}

enum Axis : u32 { X, Y, Z, InOrder, Leaf };
constexpr Axis longest(auto extent) noexcept {
    return extent.y > extent.x && extent.y >= extent.z ? Y : extent.z > extent.x ? Z : X;
}
constexpr auto component(auto v, Axis axis) noexcept {
    return axis == X ? v.x : axis == Y ? v.y : v.z;
}

// Adjacent children for both GPU and CPU traversal. The node owner computes
// the bounds and selects its split metric (triangle centroid or box center).
template<class Measure, class Coordinate, class Store>
u32 buildMedian(std::span<u32> order, Measure measure, Coordinate coord, Store store) {
    if (order.empty()) return 0;
    std::iota(order.begin(), order.end(), 0u);
    u32 next = 1;
    const auto visit = [&](auto& self, u32 node, u32 begin, u32 count) -> void {
        const auto ids = order.subspan(begin, count);
        const Axis axis = measure(node, ids);
        if (count <= leafSize || axis == Leaf) {
            store(node, begin, count);
            return;
        }
        const u32 left = next, half = count / 2;
        next += 2;
        if (axis != InOrder)
            std::nth_element(ids.data(), ids.data() + half, ids.data() + count,
                [&](u32 a, u32 b) { return coord(a,axis) < coord(b,axis); });
        store(node, left, 0);
        self(self, left, begin, half);
        self(self, left + 1, begin + half, count - half);
    };
    visit(visit, 0, 0, static_cast<u32>(order.size()));
    return next;
}

} // namespace frame::spatial
