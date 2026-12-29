#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace frame::geometry {

inline constexpr uint32_t nextCorner(uint32_t c) { return c % 3 == 2 ? c - 2 : c + 1; }
inline constexpr uint32_t prevCorner(uint32_t c) { return c % 3 == 0 ? c + 2 : c - 1; }

// One linked list of incident corners per vertex. Indices are offsets in the
// triangle list so coincident faces still have distinct identities.
struct TriangleRings {
    std::vector<uint32_t> head, next;
    TriangleRings(std::size_t n, std::span<const uint32_t> indices) : head(n, UINT32_MAX), next(indices.size()) {
        for (uint32_t i = 0; i < indices.size(); ++i) {
            next[i] = head[indices[i]];
            head[indices[i]] = i;
        }
    }
};

} // namespace frame::geometry
