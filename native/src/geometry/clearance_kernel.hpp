#pragma once

#include "core/math.hpp"
#include "core/types.hpp"

#include <string>
#include <unordered_set>
#include <vector>

namespace frame::clearance {

struct ClearanceMesh {
    std::string        id;
    std::string        occurrenceId;
    std::vector<Vec3d> vertices; // World-space coordinates in millimetres
    std::vector<u32>   indices;  // 3 * triCount
};

// Builds a world-mm ClearanceMesh from packed float32 xyz positions, u32 triangle indices,
// and a column-major Float64 world transform (plus optional coordScale, e.g. 1000.0 for m->mm).
ClearanceMesh buildClearanceMesh(std::string id,
                                 std::string occurrenceId,
                                 const f32* positions,
                                 u32 vertexCount,
                                 const u32* indices,
                                 u32 indexCount,
                                 const Mat4d& worldMatrix,
                                 f64 coordScale = 1.0);

struct ClosestPointsResult {
    bool        valid        = false;
    bool        intersecting = false;
    f64         distance     = 0.0; // Millimetres
    Vec3d       pointA{};
    Vec3d       pointB{};
    std::string idA;
    std::string idB;
    std::string occurrenceA;
    std::string occurrenceB;
    u32         triA = 0;
    u32         triB = 0;
};

struct SweptClearanceOptions {
    Vec3d                           direction{1.0, 0.0, 0.0}; // Unit travel direction (normalized internally)
    f64                             travelMin       = 0.0;    // Start of travel interval (mm)
    f64                             travelMax       = 0.0;    // End of travel interval (mm)
    f64                             clearanceMargin = 0.0;    // Contact threshold distance (mm, >= 0)
    f64                             tolerance       = 1e-4;   // Convergence tolerance (mm)
    std::unordered_set<std::string> excludedIds;              // Object IDs to skip on either side
    std::unordered_set<std::string> excludedPairs;            // "idA|idB" pairs to skip (order-independent)
};

struct SweptContact {
    bool        hit          = false;
    bool        intersecting = false;
    f64         travel       = 0.0; // Axis travel coordinate in [travelMin, travelMax] (mm)
    f64         distance     = 0.0; // Surface-to-surface distance at `travel` (mm)
    Vec3d       pointA{};           // World point on moving mesh A at `travel` (mm)
    Vec3d       pointB{};           // World point on static mesh B (mm)
    std::string fromId;
    std::string toId;
    std::string fromOccurrence;
    std::string toOccurrence;
};

struct SweptClearanceResult {
    bool         valid         = false;
    bool         clear         = true;
    u32          pairsChecked  = 0;
    u32          excludedPairs = 0;
    f64          travelMin     = 0.0;
    f64          travelMax     = 0.0;
    f64          clearanceMargin = 0.0;
    SweptContact firstContact{}; // Earliest contact along travelMin -> travelMax when !clear
    SweptContact minClearance{}; // Global closest approach across [travelMin, travelMax]
};

// Exact 3D triangle-triangle closest points (intersecting check + 9 edge-edge + 6 vertex-triangle).
ClosestPointsResult triangleTriangleDistance(const Vec3d& a0, const Vec3d& a1, const Vec3d& a2,
                                             const Vec3d& b0, const Vec3d& b1, const Vec3d& b2);

// Exact BVH-accelerated surface-to-surface closest points between two sets of transformed meshes.
// Optional `shiftA` translates all meshes in `setA` by `shiftA` without mutating them.
ClosestPointsResult computeClosestPoints(const std::vector<ClearanceMesh>& setA,
                                         const std::vector<ClearanceMesh>& setB,
                                         const Vec3d& shiftA = {0.0, 0.0, 0.0},
                                         const std::unordered_set<std::string>* excludedIds = nullptr,
                                         const std::unordered_set<std::string>* excludedPairs = nullptr,
                                         u32* outPairsChecked = nullptr,
                                         u32* outExcludedPairs = nullptr);

// Exact 1-Lipschitz branch-and-bound swept travel clearance along `options.direction` over
// `[options.travelMin, options.travelMax]`. Guaranteed not to miss narrow contacts.
SweptClearanceResult computeSweptClearance(const std::vector<ClearanceMesh>& movingSet,
                                           const std::vector<ClearanceMesh>& staticSet,
                                           const SweptClearanceOptions& options);

} // namespace frame::clearance
