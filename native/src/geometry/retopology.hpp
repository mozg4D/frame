#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"

namespace frame::cad {

enum class ProxyPurpose { Silhouette, QuadPatch };

// Reduce a validated triangle list in place using only original vertex rows.
// The display mesh can have split shading rows. Patch input is already welded.
void reduceProxy(std::span<const Vec3f> positions, std::vector<u32>& indices,
                 u32 targetTriangles, ProxyPurpose purpose);

struct RetopoParams {
    u32  targetTriangles   = 0;     // If 0, computed from `targetRatio * inputTriangles`
    f32  targetRatio       = 0.5f;  // Fraction of original triangles (0.05 .. 1.0)
    f32  curvatureWeight   = 2.0f;  // Scales QEM cost by discrete mean curvature to preserve fillets/details
    f64  maxDeviation      = 0.0;   // Optional hard max geometric deviation bound (scene units; 0 = unbounded)
    f64  smoothRadius      = 0.0;   // Optional physical smoothing radius (scene units)
    bool preserveHardEdges = true;  // Strong plane penalty along edges > creaseAngleDeg
    bool preserveBoundary  = true;  // Strong plane penalty along open mesh boundary edges
    bool lockBoundaryVertices = false; // Hard-pin open boundary vertices (used by selected-face retopology)
    u32  smoothIterations  = 0;     // Optional post-retopo Taubin volume-preserving smooth passes
};

// Curvature-guided Garland-Heckbert QEM Retopology / Decimation respecting 44° CAD creases, boundaries & UVs.
bool retopologizeQem(const CanonicalMesh& input,
                     const RetopoParams& params,
                     CanonicalMesh& outMesh);

// Selected-face-only QEM Retopology: simplifies ONLY `selectedFaces` while keeping perimeter seam vertices
// pinned and leaving all unselected triangles untouched.
bool retopologizeSelectedFaces(const CanonicalMesh& input,
                               std::span<const u32> selectedFaces,
                               const RetopoParams& params,
                               CanonicalMesh& outMesh);

// Botsch-Kobbelt Isotropic Curvature-Aware Remeshing (split/collapse/flip/tangential smooth + BVH surface reprojection).
bool isotropicRemesh(const CanonicalMesh& input,
                     f32 targetEdgeLength,
                     u32 iterations,
                     bool preserveHardEdges,
                     CanonicalMesh& outMesh);

// 1-to-4 Triangle Subdivision (flat CAD subdivision or smooth Loop subdivision with crease/boundary preservation).
bool subdivideMesh(const CanonicalMesh& input,
                   u32 levels,
                   bool smoothLoop,
                   CanonicalMesh& outMesh);

// Volume-preserving Taubin (lambda / mu) low-pass mesh smoothing without shrinking CAD bounds.
bool smoothMeshTaubin(CanonicalMesh& mesh,
                      u32 iterations = 3,
                      f32 lambda = 0.45f,
                      f32 mu = -0.47f,
                      bool preserveBoundary = true);

enum class PlaneSliceResult { Failed, Unchanged, Sliced };

// Sliced publishes a new mesh. Unchanged keeps the input, including authored
// channels and topology. Callers must not replace it or commit history.
PlaneSliceResult sliceMeshWithPlane(const CanonicalMesh& input,
                                    Vec3f planePoint,
                                    Vec3f planeNormal,
                                    bool discardNegativeHalf,
                                    bool capCut,
                                    CanonicalMesh& outMesh,
                                    std::vector<i32>* outSourceFaces = nullptr);

} // namespace frame::cad
