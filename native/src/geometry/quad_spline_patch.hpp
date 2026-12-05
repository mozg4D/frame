#pragma once

#include "core/job_system.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/spline_patch.hpp"

#include <string>

namespace frame::cad {

struct QuadSplinePatchParams {
    u32  targetCells    = 64;    // Desired approximate SplinePatch cell count (6 .. 6000)
    f32  creaseAngleDeg = 40.0f; // Hard crease dihedral threshold (degrees)
    bool organicMode    = true;  // Organic (smooth Gregory/Ferguson) vs CAD mode
    u32  subdiv         = 6;     // Default evaluation subdivision for the resulting SplinePatch
};

struct QuadSplinePatchStats {
    u32 inputTris     = 0;
    u32 proxyTris     = 0;
    u32 outVerts      = 0;
    u32 outSegments   = 0;
    u32 outCells      = 0;
    f32 meanFitError  = 0.0f; // Mean point-to-surface error in mesh local units
    f64 elapsedMs     = 0.0;
};

// Multi-resolution Instant-Meshes (4-RoSy orientation + position field) quad extraction,
// tangential surface relaxation, and BVH-projected Schneider least-squares cubic Bezier fitting
// into a native editable Frame SplineCageData (SPL1).
bool convertMeshToQuadSplinePatch(const CanonicalMesh& input,
                                  const QuadSplinePatchParams& params,
                                  SplineCageData& outCage,
                                  JobSystem* jobs = nullptr,
                                  QuadSplinePatchStats* outStats = nullptr,
                                  std::string* outError = nullptr);

} // namespace frame::cad
