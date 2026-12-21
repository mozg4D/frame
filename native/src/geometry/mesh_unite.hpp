#pragma once

#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"

#include <span>
#include <vector>

namespace frame::cad {

struct UniteParams {
    u32  resolution = 512;   // Cells along longest bounding dimension (8..2048, matches PWA Unite)
    f64  smoothing  = 0.0;   // Physical filter radius (scene meters; mm = smoothing * 1000)
    u32  optimize   = 0;     // 0..100% adaptive contour & region/QEM optimization
    bool fast       = true;  // Fast preview vs Quality refinement + SDF relaxation
};

struct UniteOperand {
    const CanonicalMesh* mesh = nullptr;
    Mat4d                relativeTransform = Mat4d::identity();
    u32                  baseMaterialId    = kInvalidU32;
};

// Volumetric SDF + Hermite Dual Contouring / Surface Nets union & cavity solver (100% WASM-clean).
// - Intersecting shells merge cleanly (with optional smooth fillet blend when `smoothing > 0`).
// - Disjoint nested shells alternate solid/cavity via parity of enclosed winding.
// - Emits watertight manifold mesh with 44° crease normals and cubic UVs.
bool computeMeshUnite(std::span<const UniteOperand> operands,
                      const UniteParams& params,
                      CanonicalMesh& outMesh,
                      JobSystem* jobs = nullptr);

} // namespace frame::cad
