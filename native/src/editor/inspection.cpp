#include "editor/inspection.hpp"
#include "geometry/clearance_kernel.hpp"

#include <cstring>

#include <algorithm>
#include <cmath>

namespace frame::editor {

namespace {
struct Witness {
    f64 upper = PointBounds::inf, lower = -PointBounds::inf;
    void include(f64 lo, f64 hi) {
        upper = std::min(upper, lo);
        lower = std::max(lower, hi);
    }
    bool extends(f64 lo, f64 hi) const { return lo <= upper || hi >= lower; }
};

// For each axis, a vertex attains each local extreme. Even if no vertex
// occupies a box corner, a min is at most hi - span and a max is at least
// lo + span. Round the matrix as the GPU does and enclose dot-product error.
bool projectHull(GeometryExtent& row, bool direction, Witness (&w)[3]) {
    const auto& m = row.frame.m;
    const auto [a, b] = row.box;
    const f64 from[]{a.x,a.y,a.z}, to[]{b.x,b.y,b.z};
    f64 low[3]{}, high[3]{};
    for (int i = 0; i < (direction ? 1 : 3); ++i) {
        const double shift = direction ? m[12] : 0.;
        f64 lo = direction ? 0. : f32(m[12+i]), hi = lo, magnitude = std::abs(lo), span = 0.;
        for (int j = 0; j < 3; ++j) {
            const f64 k = f32(m[4*j+i]), x = k * from[j], y = k * to[j];
            lo += std::min(x,y);
            hi += std::max(x,y);
            magnitude += std::max(std::abs(x),std::abs(y));
            span = std::max(span,std::abs(x-y));
        }
        if (!(magnitude <= std::numeric_limits<f32>::max())) return false;
        const f64 pad = (magnitude * std::numeric_limits<f32>::epsilon() +
                         std::numeric_limits<f32>::min()) * 8.;
        low[i] = shift + (lo - pad);
        high[i] = shift + (hi + pad);
        w[i].include(shift + (hi - span + pad), shift + (lo + span - pad));
    }
    row.box = {{low[0],low[1],low[2]}, {high[0],high[1],high[2]}};
    return true;
}
}

bool planExtents(const Mat4d& basis, std::span<GeometryExtent> rows, ExtentMode mode,
                 std::span<clearance::ProjectionCopy> copies, ExtentPlan& plan) {
    static_assert(sizeof(ExtentDispatch) <= sizeof(GeometryExtent));
    const bool direction = mode == ExtentMode::Direction;
    if (rows.size() > kInvalidU32 || mode > ExtentMode::Direction ||
        copies.size() != (direction ? rows.size() : 0)) return false;
    // Reject malformed source links before touching the packet.
    for (u32 i = 0; i < copies.size(); ++i)
        if (rows[i].previous != kInvalidU32 && rows[i].previous >= i) return false;
    for (u32 i = 0; i < rows.size(); ++i) {
        auto& r = rows[i];
        r.frame = Mat4d::mulAffine(basis, r.frame);
        const auto& m = r.frame.m;
        if (direction) copies[i] = {{m[0],m[4],m[8]},m[12],r.previous};
    }
    if (direction && !clearance::selectProjectionCopies(copies)) return false;
    plan = {};
    Witness w[3];
    enum Action : u32 { Skip, Reduce, Check };
    for (u32 i = 0; i < rows.size(); ++i) {
        auto& r = rows[i];
        if (direction && !copies[i].keep) { r.trusted = Skip; continue; }
        const bool trusted = r.trusted && PointBounds::valid(r.box);
        r.trusted = Reduce;
        if (mode == ExtentMode::Components) continue;
        if (!direction) {
            if (trusted && plan.exact.addExactBox(r.frame, r.box)) {
                r.trusted = Skip;
                continue;
            }
            plan.preview.addBox(r.frame, r.box);
        }
        if (trusted && projectHull(r, direction, w)) r.trusted = Check;
    }
    if (!plan.exact.empty()) {
        const auto& [a,b] = plan.exact;
        plan.preview.add(a);
        plan.preview.add(b);
        w[0].include(a.x,b.x);
        w[1].include(a.y,b.y);
        w[2].include(a.z,b.z);
    }
    auto* out = reinterpret_cast<std::byte*>(rows.data());
    for (u32 i = 0; i < rows.size(); ++i) {
        const auto& r = rows[i];
        const auto& [a,b] = r.box;
        if (r.trusted == Skip || (r.trusted == Check &&
            !w[0].extends(a.x,b.x) && (direction ||
            (!w[1].extends(a.y,b.y) && !w[2].extends(a.z,b.z))))) continue;
        ExtentDispatch d{};
        for (int k = 0; k < 16; ++k) d.matrix[k] = f32(r.frame.m[k]);
        if (direction) { d.shift = r.frame.m[12]; d.matrix[12] = 0; }
        d.index = i;
        std::memcpy(out + sizeof(d) * plan.count++, &d, sizeof(d));
    }
    return true;
}

bool inspectGroups(std::span<InspectionRow> rows) {
    constexpr uint32_t none = UINT32_MAX;
    if (rows.size() >= none) return false;
    const auto n = static_cast<uint32_t>(rows.size());
    for (auto& row : rows) {
        if ((row.parent != none && row.parent >= n) ||
            row.kind > InspectionKind::Target || row.geometry > 1) return false;
        if (row.geometry || inspectionBranch(row.kind)) {
            for (unsigned k = 0; k < 3; ++k) {
                if (!std::isfinite(row.min[k])) return false;
                if (row.geometry && (!std::isfinite(row.max[k]) || row.min[k] > row.max[k])) return false;
            }
            if (!std::isfinite(row.max[0])) return false;
        }
        row.firstSource = row.nextSource = none;
        row.pending = 0;
    }
    // Prepend in reverse order. Excluded inputs still participate in bounds.
    for (uint32_t i = n; i-- > 0;) {
        auto& row = rows[i];
        if (row.parent == none) continue;
        auto& parent = rows[row.parent];
        ++parent.pending;
        // A Target can own direct inputs but never supplies one itself.
        if (inspectionBranch(parent.kind) && row.kind != InspectionKind::Other && row.kind != InspectionKind::Target) {
            row.nextSource = parent.firstSource;
            parent.firstSource = i;
        }
    }
    uint32_t visited = 0;
    for (uint32_t i = 0; i < n; ++i) {
        auto* row = &rows[i];
        while (row->pending == 0) {
            row->pending = none;
            ++visited;
            if (row->parent == none) break;
            auto& parent = rows[row->parent];
            if (row->geometry) {
                if (!parent.geometry) {
                    parent.min = row->min;
                    parent.max = row->max;
                    parent.geometry = 1;
                } else {
                    for (unsigned k = 0; k < 3; ++k) {
                        parent.min[k] = std::min(parent.min[k], row->min[k]);
                        parent.max[k] = std::max(parent.max[k], row->max[k]);
                    }
                }
            }
            --parent.pending;
            row = &parent;
        }
    }
    if (visited != n) return false; // cycle
    for (auto& row : rows) {
        if (!inspectionBranch(row.kind) || row.geometry) continue;
        const double radius = std::max(1e-6, row.max[0] * 12.0);
        for (unsigned k = 0; k < 3; ++k) {
            row.max[k] = row.min[k] + radius;
            row.min[k] -= radius;
            if (!std::isfinite(row.min[k]) || !std::isfinite(row.max[k])) return false;
        }
    }
    return true;
}

} // namespace frame::editor
