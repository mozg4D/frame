#pragma once

#include "core/expansion_budget.hpp"

#include <limits>

namespace frame {

// Scatter backwards into inclusive prefix sums. Each offset becomes a row
// start, retaining encounter order without separate degree and cursor tables.
template<u32 Width, class Offset, class VertexAt, class ValueAt>
bool buildIncidentRows(std::vector<Offset>& offsets, std::vector<u32>& items, u32 vertices,
                       size_t count, VertexAt vertexAt, ValueAt valueAt, ExpansionBudget& budget) {
    if (count > UINT32_MAX || u64(count) * Width > std::numeric_limits<Offset>::max() ||
        !budget.reserve(offsets, u64(vertices) + 1)) return false;
    offsets.assign(size_t(vertices) + 1, 0);
    for (u32 i = 0; i < count; ++i) {
        for (u32 c = 0; c < Width; ++c) {
            const u32 v = vertexAt(i, c);
            if (v < vertices) ++offsets[v];
        }
    }
    for (size_t i = 1; i < offsets.size(); ++i) offsets[i] += offsets[i - 1];
    if (!budget.reserve(items, offsets.back())) return false;
    items.resize(offsets.back());
    for (u32 i = static_cast<u32>(count); i-- > 0;) {
        for (u32 c = Width; c-- > 0;) {
            const u32 v = vertexAt(i, c);
            if (v < vertices) items[--offsets[v]] = valueAt(i, c);
        }
    }
    return true;
}

} // namespace frame
