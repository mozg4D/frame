#pragma once

#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"

#include <span>
#include <vector>

namespace frame::unite_kernel {
struct Volume;
} // namespace frame::unite_kernel

namespace frame::cad {

struct UniteParams {
    u32  resolution = 512;   // Cells along longest bounding dimension (8..2048, matches PWA Unite)
    f64  smoothingMm = 0.0;  // Authored radius in millimetres, also used by the filter
    u32  optimize   = 0;     // 0..100% adaptive contour & region/QEM optimization
    bool fast       = true;  // Fast preview vs Quality refinement + SDF relaxation
    bool operator==(const UniteParams&) const = default;
};

struct UniteOperand {
    const CanonicalMesh* mesh = nullptr;
    // Transforms `mesh->positions` directly into Unite space. Callers holding a
    // CanonicalMesh with `hasLocalOrigin()` must compose `mesh->placedFrame(rel)`
    // before passing it here (`collectSubtreeMeshes` already does this).
    Mat4d                relativeTransform = Mat4d::identity();
    u32                  baseMaterialId    = kInvalidU32;
};

struct UniteLevelRange {
    u32 first = 0u;
    u32 count = 0u;
    u32 level = 0u;
};

struct UniteRelaxOptions {
    u32 iterations      = 2u;
    f32 damping         = 0.33f;
    f32 epsilonMm       = 0.05f;
    u32 projIters       = 4u;
    f32 projTolMm       = 1.0e-5f;
    f32 minAreaRatio    = 0.05f;
    f32 normalAgreement = 0.5f;
    u32 maxBacktracks   = 6u;
    f32 maxStepMm       = 1.0f;
};

// Host-provided GPU compute backend for Unite (e.g. DX12 Compute running the shared Slang shaders).
// Portable core code invokes this interface when non-null and falls back cleanly to C++23 CPU otherwise.
struct UniteGpuBackend {
    virtual ~UniteGpuBackend() = default;

    // Stage 2: Directional solid rasterization + Hermite crossing extraction across bounded Z-slabs.
    // Feeds results directly into `volume` via unite_kernel::volume_slab / volume_ingest_hermite.
    virtual bool rasterizeVolume(unite_kernel::Volume* volume,
                                 std::span<const f32> triangles,
                                 std::span<const UniteLevelRange> ranges,
                                 const f32 origin[3],
                                 f32 inv,
                                 const int dims[3],
                                 int fp,
                                 bool& outHermiteOverflow) = 0;

    // Stage 3: Padded-tile Eikonal distance extension + slit-protected parabolic blur (+ step>1 restore).
    // Calls unite_kernel::begin_filter / filter_tile / accept_filter_tile and finish_filter or restore APIs.
    virtual bool smoothVolume(unite_kernel::Volume* volume,
                              const int dims[3],
                              f64 radiusCells) = 0;

    // Stage 4a: Chunked GPU 27-active-set clamped 3x3 Jacobi SVD QEF solver.
    virtual bool solveQefBatch(const f32* qefData,
                               const u32* qefMeta,
                               u32 count,
                               f32* outSolved) = 0;

    // Stage 5: GPU 6-pass backtracking SDF relaxation with rollback.
    virtual bool relaxMesh(std::vector<f32>& positions,
                           std::span<const u32> indices,
                           const u8* vertexClass,
                           const u8* vertexLocks,
                           const i32* packedField,
                           u32 packedFieldLen,
                           const int dims[3],
                           const f32 origin[3],
                           f32 pitch,
                           const UniteRelaxOptions& opts) = 0;
};

// Volumetric SDF + Hermite Dual Contouring / Surface Nets union & cavity solver (100% WASM-clean).
// - Intersecting shells merge cleanly (with optional smooth fillet blend when `smoothingMm > 0`).
// - Disjoint nested shells alternate solid/cavity via parity of enclosed winding.
// - Emits watertight manifold mesh with 44° crease normals and cubic UVs.
bool computeMeshUnite(std::span<const UniteOperand> operands,
                      const UniteParams& params,
                      CanonicalMesh& outMesh,
                      JobSystem* jobs = nullptr,
                      UniteGpuBackend* gpu = nullptr);

} // namespace frame::cad
