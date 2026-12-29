#pragma once

#include "core/math.hpp"
#include "core/expansion_budget.hpp"

#include <bit>

#include <algorithm>
#include <cmath>
#include <span>

namespace frame {

namespace patch_lod {

struct Resources {
    u64 host = ExpansionBudget::available();
    u64 device = UINT64_MAX;
    u64 binding = UINT64_MAX;
    u64 total = UINT64_MAX;
};
inline Resources (*queryResources)() = nullptr;
inline Resources resources() { return queryResources ? queryResources() : Resources{}; }

// A single regular cell must fit six index words per quad in a u32 stream.
inline constexpr u32 maxPackedSubdivision = 26754;
static_assert(6ull * maxPackedSubdivision * maxPackedSubdivision <= UINT32_MAX &&
              6ull * (maxPackedSubdivision + 1) * (maxPackedSubdivision + 1) > UINT32_MAX);
inline bool validSubdivision(f64 n) {
    return n >= 1 && n <= maxPackedSubdivision && n == std::floor(n);
}

// Each alias has a four-word task. Include power-of-two wire and topology hashes.
inline bool planFits(u64 corners, u64 aliases, u64 boundary, u64 cells, u64 edges, u64 vertices,
                     bool uv, const Resources& limits, bool wire) {
    if (aliases > UINT32_MAX / 4 || corners > UINT32_MAX || boundary > UINT32_MAX ||
        cells > UINT32_MAX || edges > UINT32_MAX || vertices > UINT32_MAX) return false;
    const u64 tasks = 16 * aliases, indices = 4 * corners, tex = uv ? 2 * indices : 0;
    const u64 lines = 4 * (corners + boundary), wireKeys = 8 * std::bit_ceil(corners + boundary);
    const u64 hash = 4 * std::bit_ceil(corners * 3 / 2);
    const u64 cage = vertices * 32 + edges * 128 + boundary * 96 + cells * 128;
    const u64 base = cage + tasks + 2 * indices + tex;
    const u64 host = base + (wire ? lines + 4 * (corners / 3) + wireKeys : 2 * indices + 32 * aliases);
    // Positions, alias normals, wire, adjacency, next/head, degree and second corner.
    const u64 device = base + 24 * aliases + lines + 4 * (corners / 3) + 4 * indices + hash;
    return host <= limits.host && device <= limits.device && host + device <= limits.total &&
           std::max({tasks, indices, lines, tex, hash, 32 * boundary}) <= limits.binding;
}

// Check full resolution even when the current view shows a cheaper tier.
inline bool organicFits(u32 n, u64 cells, u64 edges, u64 vertices, bool uv,
                        Resources limits = resources(), bool wire = true) {
    const u64 side = n;
    if (!n || cells > UINT32_MAX || edges > UINT32_MAX || vertices > UINT32_MAX ||
        side * side > UINT32_MAX / 6 / std::max<u64>(cells, 1) ||
        side * edges > (UINT32_MAX - vertices) / 2) return false;
    const u64 q = cells * side * side, corners = 6 * q, boundary = side * edges;
    const u64 aliases = cells * (side + 1) * (side + 1);
    return planFits(corners, aliases, boundary, cells, edges, vertices, uv, limits, wire);
}

inline u32 organic(u32 requested, f64 scale) {
    const u32 full = requested ? requested : 6u;
    return scale > 0 && scale < 1 ? std::max(1u, static_cast<u32>(std::round(full * scale))) : full;
}

// Full-detail measurements survive lower-detail tessellations. No camera data is serialized.
struct Profile {
    u32 full = 1;
    f64 averageMm = 0;
};

struct View {
    Vec3d eyeMm;
    f64 focalPixels = 0;
    f64 orthoPixelsPerMm = 0;

    static View fromMetres(Vec3d eye, f64 fovY, f64 heightPx, bool ortho, f64 orthoHeight) {
        if (ortho) return {{}, 0, heightPx / (1000 * std::max(orthoHeight, 1e-9))};
        return {eye * 1000, heightPx / (2 * std::tan(std::max(fovY, 1e-9) * 0.5)), 0};
    }

    bool operator==(const View& v) const {
        return eyeMm.x == v.eyeMm.x && eyeMm.y == v.eyeMm.y && eyeMm.z == v.eyeMm.z &&
               focalPixels == v.focalPixels && orthoPixelsPerMm == v.orthoPixelsPerMm;
    }
};

template<class Cells, class Edges, class Vertices, class Position>
f64 averageSize(const Cells& cells, const Edges& edges, const Vertices& vertices, Position position) {
    f64 sum = 0;
    size_t count = 0;
    for (const auto& cell : cells) {
        if (cell.loops.empty() || cell.loops.front().empty()) continue;
        Vec3d lo{}, hi{};
        bool first = true;
        for (const auto& ref : cell.loops.front()) {
            if (ref.edge >= edges.size()) return 0;
            const auto& edge = edges[ref.edge];
            const auto index = ref.reversed ? edge.b : edge.a;
            if (index >= vertices.size()) return 0;
            const auto p = position(vertices[index]);
            if (first) { lo = hi = p; first = false; continue; }
            lo.x = std::min(lo.x, p.x); hi.x = std::max(hi.x, p.x);
            lo.y = std::min(lo.y, p.y); hi.y = std::max(hi.y, p.y);
            lo.z = std::min(lo.z, p.z); hi.z = std::max(hi.z, p.z);
        }
        sum += length(hi - lo);
        ++count;
    }
    return count ? sum / static_cast<f64>(count) : 10.0;
}

// Choose the coarsest available tier with at most eight pixels per step.
// Each successive tier is the nearest integer to 2/5 of the preceding tier.
inline u32 tier(u32 full, f64 pixels) {
    u32 n = std::max(1u, full);
    while (n > 1) {
        const u32 next = n <= 4 ? 1u : static_cast<u32>((2ull * n + 2u) / 5u);
        if (!(pixels <= 8.0 * next)) break;
        n = next;
    }
    return n;
}

inline u32 select(Profile profile, Vec3d centerMm, f64 radiusMm, f64 worldScale,
                  std::span<const View> views) {
    f64 best = 0;
    const f64 size = profile.averageMm * worldScale;
    for (const auto& view : views) {
        const f64 px = view.orthoPixelsPerMm > 0
            ? size * view.orthoPixelsPerMm
            : size * view.focalPixels / std::max(0.001, length(centerMm - view.eyeMm) - radiusMm * 0.5);
        best = std::max(best, px);
    }
    return tier(profile.full, best);
}

} // namespace patch_lod
} // namespace frame
