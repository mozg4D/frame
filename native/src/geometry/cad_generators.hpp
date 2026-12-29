#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/frame_parametric.hpp"

#include <span>
#include <vector>

namespace frame::cad {

struct ExtrudeParams {
    f64   depth              = 0.01;  // Extrusion height (10 mm default matching canonical HTML)
    f64   bevelSize          = 0.0;   // Legacy symmetric cap bevel size (used when start/end bevel < 0)
    u32   bevelSegments      = 2;     // 1 = flat chamfer, >=2 = rounded quarter-arc fillet
    f64   startBevelSize     = -1.0;  // Independent start fillet (< 0 falls back to bevelSize)
    f64   endBevelSize       = -1.0;  // Independent end fillet (< 0 falls back to bevelSize)
    bool  startBevelRound    = false; // false = flat chamfer (1 seg), true = rounded quarter-arc
    bool  endBevelRound      = false;
    bool  hasCustomDir       = false; // Override best-fit profile normal with explicit direction
    Vec3d customDir{0.0, 0.0, 1.0};
    bool  capStart           = true;
    bool  capEnd             = true;
    u32   subdivPerCurve     = 12;    // Samples per cubic Bezier segment
    parametric::ExactMmEntry exactDepth{}, exactStart{}, exactEnd{};

    f64 offsetMm(f64 scale = 1000) const { return exactDepth.resolve(depth, scale); }
    f64 startMm(f64 scale = 1000) const {
        return startBevelSize < 0 ? bevelSize * scale : exactStart.resolve(startBevelSize, scale);
    }
    f64 endMm(f64 scale = 1000) const {
        return endBevelSize < 0 ? bevelSize * scale : exactEnd.resolve(endBevelSize, scale);
    }
};

struct LatheParams {
    u32 segments       = 32;    // Radial revolution segments (3..128)
    f64 angleDeg       = 360.0; // Sweep angle in degrees (1..360)
    u8  axis           = 1;     // 0 = X, 1 = Y (default), 2 = Z
    bool capEnds       = true;  // Cap start/end when angleDeg < 360
    u32 subdivPerCurve = 10;
};

struct SweepParams {
    f64  scaleStart           = 1.0;
    f64  scaleEnd             = 1.0;
    f64  twistDeg             = 0.0;   // Cumulative twist along path in degrees
    bool capEnds              = true;
    bool preserveProfilePivot = true;  // Keep authored profile pivot (0,0,0) instead of centroid re-centering
    u32  profileSubdiv        = 10;
    u32  pathSubdiv           = 14;
    bool parallelMovement     = false; // true = constant cross-section frame (HTML 'parallel'), false = RMF ('tangent')
};

// 2D polygon triangulation with holes (automatic outer-vs-hole classification + bridge-cut + ear-clipping).
// `loops[i]` are 2D closed polylines. Returns indices into concatenated `outVerts`.
// Optional `outTriEdgeFlags` receives exact per-triangle boundary edge bitmasks (bit0=bc, bit1=ca, bit2=ab).
// Optional `outVertOrigIdx` maps each vertex in `outVerts` back to its flat input index across `loops`.
bool triangulatePolygons2D(const std::vector<std::vector<Vec2d>>& loops,
                           std::vector<Vec2d>& outVerts,
                           std::vector<u32>& outTriIndices,
                           std::vector<u8>* outTriEdgeFlags = nullptr,
                           std::vector<u32>* outVertOrigIdx = nullptr);

// Parametric Spline -> Solid Extrude (supports multiple outer loops, holes, rounded bevels, authored UVs & 44° creases)
bool generateExtrude(const SplineCageData& profileCage,
                     const ExtrudeParams& params,
                     CanonicalMesh& outMesh);

// Parametric Spline -> Solid Lathe / Revolution (exact pole welding, partial angle caps, authored UVs & 44° creases)
bool generateLathe(const SplineCageData& profileCage,
                   const LatheParams& params,
                   CanonicalMesh& outMesh);

// Parametric Profile + Path -> RMF (Bishop) Sweep (zero Frenet twist flips, scale taper, twist, end caps & UVs)
bool generateSweep(const SplineCageData& profileCage,
                   const SplineCageData& pathCage,
                   const SweepParams& params,
                   CanonicalMesh& outMesh);

} // namespace frame::cad
