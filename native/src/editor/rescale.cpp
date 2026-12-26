#include "editor/rescale.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace frame::editor {

RescaleStatus planRescale(std::span<RescaleRow> rows, f64 factor) {
    if (!std::isfinite(factor) || factor <= 1e-9 || std::abs(factor - 1.0) <= 1e-15) {
        return RescaleStatus::Invalid;
    }
    if (rows.empty()) return RescaleStatus::Unchanged;

    const u32 n = static_cast<u32>(rows.size());
    bool anySelected = false;
    std::vector<u32> childOffsets(static_cast<size_t>(n) + 1u, 0u);
    for (u32 i = 0; i < n; ++i) {
        const u32 p = rows[i].txParent;
        if (p != kInvalidU32 && (p >= n || p == i)) return RescaleStatus::Invalid;
        if ((rows[i].flags & ~(kRescaleSelected | kRescaleRoot)) != 0u) return RescaleStatus::Invalid;
        if ((rows[i].flags & kRescaleSelected) != 0u) anySelected = true;
        if (p != kInvalidU32) ++childOffsets[static_cast<size_t>(p) + 1u];
    }

    for (u32 i = 0; i < n; ++i) childOffsets[static_cast<size_t>(i) + 1u] += childOffsets[i];
    std::vector<u32> children(childOffsets.back());
    std::vector<u32> cursor = childOffsets;
    std::vector<u32> order;
    order.reserve(n);
    for (u32 i = 0; i < n; ++i) {
        const u32 p = rows[i].txParent;
        if (p == kInvalidU32) order.push_back(i);
        else children[cursor[p]++] = i;
    }
    // Iterative topological BFS (O(n), stack-safe at arbitrary nesting depth).
    for (size_t qi = 0; qi < order.size(); ++qi) {
        const u32 u = order[qi];
        const u32 begin = childOffsets[u];
        const u32 end = childOffsets[static_cast<size_t>(u) + 1u];
        for (u32 ci = begin; ci < end; ++ci) order.push_back(children[ci]);
    }
    if (order.size() != n) return RescaleStatus::Invalid; // Cycle in transform ancestry.

    std::vector<u8> isRoot(n, 0u);
    std::vector<u8> affected(n, 0u);
    std::vector<u8> hasSelAnc(n, 0u);
    u32 rootCount = 0u;
    for (u32 i : order) {
        const u32 p = rows[i].txParent;
        if (!anySelected) {
            if (p == kInvalidU32) {
                isRoot[i] = 1u;
                affected[i] = 1u;
                ++rootCount;
            } else {
                affected[i] = affected[p];
            }
        } else {
            const bool selAnc = (p != kInvalidU32) &&
                (hasSelAnc[p] != 0u || (rows[p].flags & kRescaleSelected) != 0u);
            hasSelAnc[i] = selAnc ? 1u : 0u;
            if ((rows[i].flags & kRescaleSelected) != 0u && !selAnc) {
                isRoot[i] = 1u;
                affected[i] = 1u;
                ++rootCount;
            } else if (p != kInvalidU32 && affected[p] != 0u) {
                affected[i] = 1u;
            }
        }
    }
    if (rootCount == 0u) return RescaleStatus::Unchanged;

    // Mark every ancestor needed to evaluate affected root & descendant world frames.
    std::vector<u8> needWorld = affected;
    for (size_t qi = order.size(); qi-- > 0;) {
        const u32 i = order[qi];
        const u32 p = rows[i].txParent;
        if (needWorld[i] != 0u && p != kInvalidU32) needWorld[p] = 1u;
    }

    std::vector<PackedFrame> staged(n);
    std::vector<Mat4d> worlds(n, Mat4d::identity());
    for (u32 i : order) {
        if (needWorld[i] == 0u) continue;
        const Mat4d origLocal = unpackLocal(rows[i].local);
        if (!SceneFrame::fromMm(origLocal).finite()) return RescaleStatus::Invalid;
        Mat4d curLocal = origLocal;
        if (isRoot[i] != 0u) {
            f64 origMaxAxis = 0.0;
            f64 newMaxAxis = 0.0;
            for (int c = 0; c < 3; ++c) {
                for (int r = 0; r < 3; ++r) {
                    const f64 v = origLocal.m[c * 4 + r];
                    const f64 s = v * factor;
                    if (!std::isfinite(s)) return RescaleStatus::Invalid;
                    origMaxAxis = std::max(origMaxAxis, std::abs(v));
                    newMaxAxis = std::max(newMaxAxis, std::abs(s));
                    curLocal.m[c * 4 + r] = s;
                }
            }
            if (origMaxAxis > 0.0 && !(newMaxAxis > 0.0)) return RescaleStatus::Invalid;
            if (!anySelected) {
                curLocal.m[12] *= factor;
                curLocal.m[13] *= factor;
                curLocal.m[14] *= factor;
            } else {
                const Vec3d pv = rows[i].pivot;
                if (!std::isfinite(pv.x) || !std::isfinite(pv.y) || !std::isfinite(pv.z)) {
                    return RescaleStatus::Invalid;
                }
                if (pv.x != 0.0 || pv.y != 0.0 || pv.z != 0.0) {
                    const Vec3d shift = origLocal.transformVector(pv) * (1.0 - factor);
                    if (!std::isfinite(shift.x) || !std::isfinite(shift.y) || !std::isfinite(shift.z)) {
                        return RescaleStatus::Invalid;
                    }
                    curLocal.m[12] += shift.x;
                    curLocal.m[13] += shift.y;
                    curLocal.m[14] += shift.z;
                }
            }
            const SceneFrame sf = SceneFrame::fromMm(curLocal);
            if (!sf.finite()) return RescaleStatus::Invalid;
            staged[i] = sf.packedMm();
        }
        const u32 p = rows[i].txParent;
        worlds[i] = (p == kInvalidU32) ? curLocal : Mat4d::mulAffine(worlds[p], curLocal);
        if (!SceneFrame::fromMm(worlds[i]).finite()) return RescaleStatus::Invalid;
    }

    for (u32 i = 0; i < n; ++i) {
        rows[i].flags &= ~kRescaleRoot;
        if (isRoot[i] != 0u) {
            rows[i].local = staged[i];
            rows[i].flags |= kRescaleRoot;
        }
    }
    return RescaleStatus::Changed;
}

} // namespace frame::editor
