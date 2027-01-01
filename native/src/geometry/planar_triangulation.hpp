#pragma once

#include "core/math.hpp"

#include <vector>

namespace frame::planar {

// The fast determinant and its exact refinement must agree across contour
// sweeps, point insertion and constrained-edge recovery.
int preciseTurn(Vec2d a, Vec2d b, Vec2d c);
inline int turn(Vec2d a, Vec2d b, Vec2d c) {
    const double p = (b.x - a.x) * (c.y - a.y), q = (b.y - a.y) * (c.x - a.x);
    const double d = p - q;
    if (std::abs(d) > 4 * std::numeric_limits<double>::epsilon() * (std::abs(p) + std::abs(q)))
        return d > 0 ? 1 : -1;
    if ((a.x == b.x && b.x == c.x) || (a.y == b.y && b.y == c.y) ||
        (a.x == c.x && a.y == c.y) || (b.x == c.x && b.y == c.y)) return 0;
    return preciseTurn(a, b, c);
}

// Both diagonals uv and xy cross ab. True if replacing uv by xy
// strictly lowers the piecewise-linear height above the constraint.
bool lowersCrossing(Vec2d a, Vec2d b, Vec2d u, Vec2d v, Vec2d x, Vec2d y);

// Drop the dominant normal axis and choose the remaining axes so that CCW
// triangles inherit the boundary winding. Subtract a local origin when
// computing area to keep the normal stable far from the global origin.
struct Projection {
    unsigned x, y;
    Vec2d operator()(Vec3d v) const {
        const f64 c[] = {v.x, v.y, v.z};
        return {c[x], c[y]};
    }
};

template<class PointAt>
std::optional<Projection> projection(size_t n, PointAt point) {
    if (n < 3) return {};
    const Vec3d origin = point(0);
    Vec3d normal{}, prev = point(1) - origin;
    for (size_t i = 2; i < n; ++i) {
        const Vec3d v = point(i) - origin;
        normal = normal + cross(prev, v);
        prev = v;
    }
    const f64 c[] = {normal.x, normal.y, normal.z};
    unsigned axis = std::abs(c[1]) > std::abs(c[0]) ? 1 : 0;
    if (std::abs(c[2]) > std::abs(c[axis])) axis = 2;
    if (c[axis] == 0 || !std::isfinite(c[axis])) return {};
    Projection p{(axis + 1) % 3, (axis + 2) % 3};
    if (c[axis] < 0) std::swap(p.x, p.y);
    return p;
}

// Starts of the two directed boundary chords that failed a sweep test.
struct Crossing {
    u32 first = kInvalidU32, second = kInvalidU32;
};

// Disjoint simple rings, in any order or winding. Ends are exclusive offsets
// into points. An empty span of ends denotes one ring. Fill uses even-odd
// parity. Output triangles are CCW and index the original samples, including
// collinear ones. Bits 0, 1, 2 mark contour edges opposite corners 0, 1, 2.
// Crossing or touching contours are invalid and leave no partial result.
bool triangulate(std::span<const Vec2d> points, std::span<const u32> ends,
                 std::vector<u32>& indices, std::vector<u8>* boundary = nullptr,
                 Crossing* crossing = nullptr);

} // namespace frame::planar
