#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/spline_edit.hpp"
#include "geometry/spline_patch.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <span>
#include <vector>

namespace frame::spline_sampling {

// A cubic has at most two interior stationary points. The two endpoints
// and those extrema bound at most three monotone intervals, with at most
// one strict crossing per interval. Retain contacts within roundoff too.
struct CubicParameters {
    std::array<f64, 4 + 3> values{};
    size_t count = 0;
    const f64* begin() const { return values.data(); }
    const f64* end() const { return begin() + count; }
    size_t size() const { return count; }
    f64 operator[](size_t i) const { return values[i]; }
};
CubicParameters cubicBernsteinRoots(const std::array<f64, 4>& values, f64 separation = 1e-7,
                                    bool includeStationary = false);

constexpr u32 kOrganicDensitySteps = 16u;

constexpr u8 kBreakFlagStationary = 1u;
constexpr u8 kBreakFlagHasPrecisionLimited = 2u;
constexpr u8 kBreakFlagPrecisionLimited = 4u;

struct AdaptiveBreak {
    f64 t = 0.0;
    u8 flags = 0u;
};

struct SampledCubicPoint {
    f64 t = 0.0;
    Vec3d position{};
    u8 flags = 0u;
};

// Exact Float64 ports of Frame's adaptive cubic Bezier spline sampler and Organic edge density CDF.
bool isStraightCubic(const Vec3d& p0, const Vec3d& p3, const Vec3d& ha, const Vec3d& hb);

Vec3d cubicPoint(const Vec3d cp[4], f64 t);
Vec3d cubicDerivative(const Vec3d cp[4], f64 t);
// Unnormalized analytic tangent for cage turns and ribbons. At a stationary
// point use the first nonzero control direction or the second derivative.
Vec3d cubicTangent(const std::array<Vec3d, 4>& cp, f64 t);

inline f64 segmentAngle(const SplineCageData& cage, const SplineSegment& seg) {
    const auto angle = seg.approxAngle.value_or(0.0);
    if (std::isfinite(angle) && angle != 0.0) return angle;
    return std::isfinite(cage.approxAngle) && cage.approxAngle != 0.0 ? cage.approxAngle : 10.0;
}

struct CubicHit {
    Vec3d point{}, screen{};
    f64 t = 0., distance = std::numeric_limits<f64>::infinity();
};

inline f64 chordDistanceSquared(Vec2d cursor, Vec2d a, Vec2d b) {
    const f64 x = cursor.x - a.x, y = cursor.y - a.y;
    const f64 dx = b.x - a.x, dy = b.y - a.y;
    const f64 len2 = dx * dx + dy * dy;
    const f64 t = len2 > 0 ? std::clamp((x * dx + y * dy) / len2, 0., 1.) : 0.;
    const f64 u = x - t * dx, v = y - t * dy;
    return u * u + v * v;
}

// Refine the visible point in one interval of the rendered curve. Keep both
// endpoints (including stationary knots), then reuse one probe at every
// golden-section step. Stop when the parameter interval reaches Float64
// precision or when further interior probes cannot be represented.
template<typename Project>
CubicHit refineCubic(const Vec3d cp[4], Vec2d cursor, f64 lo, f64 hi, const Project& project) {
    CubicHit hit;
    f64 best2 = std::numeric_limits<f64>::infinity();
    const auto probe = [&](f64 t) {
        const Vec3d p = cubicPoint(cp, t), q = project(p);
        const f64 x = q.x - cursor.x, y = q.y - cursor.y;
        const f64 d2 = x * x + y * y;
        if (!(q.z > 0.) || !std::isfinite(d2)) return std::numeric_limits<f64>::infinity();
        if (d2 < best2 || (d2 == best2 && q.z < hit.screen.z)) {
            best2 = d2;
            hit.point = p;
            hit.screen = q;
            hit.t = t;
        }
        return d2;
    };
    if (hi < lo) std::swap(lo, hi);
    const f64 start = probe(lo), end = probe(hi);
    constexpr f64 ratio = 2. - std::numbers::phi_v<f64>;
    f64 left = lo + (hi - lo) * ratio, right = hi - (hi - lo) * ratio;
    f64 a = probe(left), b = probe(right);
    while (best2 != 0. && hi - lo > std::numeric_limits<f64>::epsilon() &&
           lo < left && left < right && right < hi) {
        if (a < b || (a == b && start < end)) {
            hi = right;
            right = left;
            b = a;
            left = lo + (hi - lo) * ratio;
            a = probe(left);
        } else {
            lo = left;
            left = right;
            a = b;
            right = hi - (hi - lo) * ratio;
            b = probe(right);
        }
    }
    hit.distance = std::sqrt(best2);
    return hit;
}

f64 normalizeAngleDeg(f64 angleDeg);
f64 splineTurnIntegral(const Vec3d cp[4], f64 lo, f64 hi, f64 tolerance);
struct InteriorTurns {
    std::vector<f64> stationary;
    bool narrow = false;
};

InteriorTurns stationaryParameters(const Vec3d cp[4]);

// One transient solver per cage. A borrowed row is valid until the next
// adaptive sampling call on this thread or the end of the batch.
class AdaptiveBatch {
public:
    AdaptiveBatch();
    ~AdaptiveBatch();
    std::span<const AdaptiveBreak> sample(const Vec3d cp[4], f64 angleDeg);
private:
    struct Workspace;
    std::unique_ptr<Workspace> workspace;
};

std::span<const AdaptiveBreak> segmentKnots(const Vec3d cp[4], Vec3d ha, Vec3d hb, f64 angleDeg,
                                            AdaptiveBatch& batch);

bool sampleCubicSegment(const Vec3d& p0,
                        const Vec3d& p3,
                        const Vec3d& ha,
                        const Vec3d& hb,
                        f64 angleDeg,
                        std::vector<SampledCubicPoint>& out);

// Samples every sequence in cage order, scaling control coordinates and handles by coordScale
// (pass 1000.0 for scene metres -> PWA mm parity).
bool sampleSplineCagePaths(const SplineCageData& cage,
                           f64 coordScale,
                           std::vector<spline_edit::SampledPolyline>& outPaths);

void computeOrganicEdgeDensity(f64 dx, f64 dy, f64 dz,
                               f64 ax, f64 ay, f64 az,
                               f64 bx, f64 by, f64 bz,
                               f64 out[kOrganicDensitySteps]);

bool packOrganicEdgeDensities(const f32* verts,
                              u32 vertCount,
                              f32* edges,
                              u32 edgeCount,
                              u32 start,
                              u32 end);

} // namespace frame::spline_sampling
