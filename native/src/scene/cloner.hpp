#pragma once

#include "core/math.hpp"
#include <optional>
#include <vector>

namespace frame {

// PWA distance fields use millimetres, native fields use metres.
inline constexpr f64 kClonerMinStep = std::numeric_limits<f64>::denorm_min();

enum class ClonerMode : u8 {
    Grid    = 0,
    Linear  = 1,
    Radial  = 2,
    Surface = 3, // Surface/Vertex/Edge/Poisson sampling on targetGuid (supports Mesh, Generator & Group targets!)
};

struct ClonerParams {
    ClonerMode mode                = ClonerMode::Grid;
    u32        countX              = 3;
    u32        countY              = 3;
    u32        countZ              = 3;
    Vec3d      spacing{0.1, 0.1, 0.1};   // 100 mm default matching canonical HTML
    f64        radius              = 0.1;// 100 mm default matching canonical HTML
    f64        startAngleDeg       = 0.0;
    f64        endAngleDeg         = 360.0;
    bool       alignToCircle       = true;
    Guid128    targetGuid{};             // Surface cloner target object (Mesh, Generator or Group)
    u8         surfaceDistribution = 0u; // 0=Surface(Area), 1=Vertex, 2=Edge, 3=Poisson blue-noise
    f64        poissonRadius       = 0.0;// Minimum spacing for Poisson mode (0 = auto from area/count)
    Vec3d      randomPos{};              // Random position amplitude (scene units)
    Vec3d      randomAngleDeg{};         // Random Euler rotation amplitude (deg)
    Vec3d      randomScale{};            // Random scale % amplitude (0..100)
    bool       uniformScale        = true;
    u32        seed                = 1;
    f64        splineStep          = 0.1;  // Spline target step spacing (scene units; 100mm default)
    f64        splineOffset        = 0.0;  // Spline target start offset (scene units)
    bool       splineAlignTangent  = false;// Spline target align: false=parallel, true=tangent
    u32        radialOrObjectCount = 0;    // When >0, Radial/Object count independent of Grid countX (UI/HTML default 5)

    u32 effectiveRadialOrObjectCount() const { return radialOrObjectCount > 0u ? radialOrObjectCount : countX; }
};

// The UI, public commands and HASH must agree on count and seed conversion.
// Allocation limits apply to evaluated occurrences, never to authored axes.
inline u32 clonerCount(f64 value) {
    return std::isfinite(value) ? static_cast<u32>(std::clamp(std::round(value), 1.0, f64(UINT32_MAX))) : 1u;
}

inline u32 clonerSeed(f64 value) {
    return std::isfinite(value) && value > 0 ? static_cast<u32>(std::fmod(std::round(value), 4294967296.0)) : 0u;
}

// Half-open placement interval in PWA millimetres. The nominal sequence
// can exceed 32 bits before an offset clips it to the actual open path.
std::optional<std::pair<u64,u64>> clonerPathIndices(f64 length, f64 step, f64 offset, bool closed);

Mat4d clonerPathFrame(Vec3d a, Vec3d b, f64 start, f64 end, f64 distance, bool tangent);

Mat4d placementFrame(Vec3d point, Vec3d direction, bool normalMode = false);

// Shared PWA + Native cofactor area measure and rigid right-handed surface frame.
bool buildSurfaceCofactorMeasure(const Mat4d& world, f64 outCols9[9]);

Mat4d surfaceSampleWorldFrame(const Mat4d& targetWorld,
                              const Mat4d& invTargetWorld,
                              Vec3d localPos,
                              Vec3d localUnitN);

Mat4d surfaceSampleToClonerFrame(const Mat4d& targetWorld,
                                 const Mat4d& invTargetWorld,
                                 const Mat4d& invClonerWorld,
                                 Vec3d localPos,
                                 Vec3d localUnitN);

Mat4d clonerFamilyPivotCancel(const Mat4d& familyRootWorld, const Mat4d& familyRootPivot);
// Exact algebraic product T(-(W*p)) * W = (A, -A*p) with zero dependence on W.translation.
Mat4d clonerFamilyPivotCanceledFrame(const Mat4d& familyRootWorld, const Mat4d& familyRootPivot);

struct ClonerPathSequence {
    std::vector<Vec3d> points;
    std::vector<f64>   lengths;
    f64                distance = 0.0;
    bool               closed   = false;
    u64                first    = 0;
    u64                start    = 0;
};

// Shared PWA + Native multi-sequence spline placement plan.
// Keeps coordinate space in caller units (e.g. mm) and optionally scales
// output translations by outCoordScale (e.g. 0.001 for native metres).
class ClonerPathPlan {
public:
    bool reset(f64 step, f64 offset, bool tangent, f64 outCoordScale = 1.0, const char** outError = nullptr);
    bool addPolyline(const f64* xyzPoints, u32 pointCount, const Mat4d& targetToCloner, bool closed, const char** outError = nullptr);
    u64  totalPlacements() const { return totalPlacements_; }
    Mat4d sampleFrame(u64 placementIndex) const;

private:
    std::vector<ClonerPathSequence> rows_;
    f64  step_            = 0.0;
    f64  offset_          = 0.0;
    f64  outCoordScale_   = 1.0;
    bool tangent_         = false;
    u64  totalPlacements_ = 0;
};

// A family takes every stride-th placement. Matrices and distances use the
// caller's units. Surface and spline hosts supply sampled frames to next().
class ClonerPlacements {
public:
    ClonerPlacements(const ClonerParams& p, u32 total, u32 first = 0, u32 stride = 1);
    bool next(const Mat4d& source, Mat4d& out, const Mat4d* sample = nullptr);

private:
    const ClonerParams& params_;
    u32 total_, index_, stride_;
    bool random_;
    u32 seed_, skipMul_ = 1, skipAdd_ = 0;
};

} // namespace frame
