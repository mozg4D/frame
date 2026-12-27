#pragma once

#include "core/math.hpp"

#include <algorithm>
#include <cmath>
#include <span>

namespace frame {

inline constexpr u32 kFastPatchMaxSubdiv = 256u;
inline constexpr u64 kFastPatchMaxQuads = 2000000ull;

inline u32 clampSplinePatchSubdiv(u32 requested, size_t cells) {
    const u64 perCell = kFastPatchMaxQuads / std::max<size_t>(cells, 1);
    const u32 cap = static_cast<u32>(std::sqrt(static_cast<f64>(perCell)));
    return std::clamp(requested, 1u, std::max(1u, std::min(cap, kFastPatchMaxSubdiv)));
}

namespace patch_lod {

inline u32 organic(u32 requested, size_t cells, f64 scale) {
    const u32 full = clampSplinePatchSubdiv(requested ? requested : 6u, cells);
    return std::max(1u, static_cast<u32>(std::round(full * std::clamp(scale, 0.0, 1.0))));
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
