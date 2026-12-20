#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/spline_edit.hpp"
#include "geometry/spline_patch.hpp"

#include <vector>

namespace frame::spline_sampling {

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
    Vec3d exactTangent{};
    u8 flags = 0u;
};

// Exact Float64 ports of Frame's adaptive cubic Bezier spline sampler and Organic edge density CDF.
bool isStraightCubic(const Vec3d& p0, const Vec3d& p3, const Vec3d& ha, const Vec3d& hb);
bool isStraightCubicCp(const Vec3d cp[4]);

Vec3d cubicPoint(const Vec3d cp[4], f64 t);
Vec3d cubicDerivative(const Vec3d cp[4], f64 t);
Vec3d cubicUnitTangent(const Vec3d cp[4], f64 t, i32 dir = 0);

f64 normalizeAngleDeg(f64 angleDeg);
f64 splineTurnIntegral(const Vec3d cp[4], f64 lo, f64 hi, f64 tolerance);
void stationaryParameters(const Vec3d cp[4], std::vector<f64>& outRoots);
bool adaptiveCubicBreaks(const Vec3d cp[4], f64 angleDeg, std::vector<AdaptiveBreak>& outBreaks);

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
