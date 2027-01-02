#pragma once

#include "core/math.hpp"
#include "core/types.hpp"

#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace frame::clearance {

// Input roots are ordinals in the two requested part lists, or kInvalidU32.
// Output roots own the selected occurrences in scene order. From/To include
// every selected descendant, including those used only for control bounds.
struct PartRow {
    enum : u32 { Visible = 1u, From = 2u, To = 4u, ReducedLod = 8u, NeedsFullLod = 16u };
    u32 parent = kInvalidU32, flags = 0;
    u32 roots[2]{kInvalidU32, kInvalidU32};
};
bool groupParts(std::span<PartRow> rows);

enum class QueryMode : u8 {
    Unset      = 0,
    All        = 1,
    Projection = 2,
    Closest    = 3,
    Swept      = 4,
    Deviation  = 5,
};

inline constexpr u32 kMaxSweptContacts = 10000u;

enum class QueryPlanStatus : u32 {
    Ok              = 0,
    InvalidArgument = 2,
};

struct ClearanceQueryOptions {
    QueryMode                                        mode                  = QueryMode::Unset;
    bool                                             sameSingleton         = false;
    bool                                             hasDirection          = false;
    Vec3d                                            direction{1.0, 0.0, 0.0};
    bool                                             hasSweep              = false;
    bool                                             hasSweepDirection     = false;
    Vec3d                                            sweepDirection{1.0, 0.0, 0.0};
    f64                                              travelMin             = 0.0;
    f64                                              travelMax             = 0.0;
    f64                                              clearanceMargin       = 0.0;
    f64                                              tolerance             = 1e-4;
    bool                                             excludeSelf           = false;
    u32                                              maxContacts           = 1u;
    bool                                             hasDeviationTolerance = false;
    f64                                              deviationTolerance    = 0.0;
    std::vector<std::string>                         excludedIds;
    std::vector<std::pair<std::string, std::string>> excludedPairTuples;
    std::vector<std::string>                         excludedPairRaw;

    const char* setMode(std::string_view name) {
        if (name.empty())              mode = QueryMode::Unset;
        else if (name == "all")        mode = QueryMode::All;
        else if (name == "projection") mode = QueryMode::Projection;
        else if (name == "closest")    mode = QueryMode::Closest;
        else if (name == "swept")      mode = QueryMode::Swept;
        else if (name == "deviation")  mode = QueryMode::Deviation;
        else return "mode must be all, projection, closest, swept or deviation";
        return nullptr;
    }
};

struct SweptClearanceOptions {
    Vec3d                           direction{1.0, 0.0, 0.0}; // Unit travel direction (normalized internally)
    f64                             travelMin       = 0.0;    // Start of travel interval (mm)
    f64                             travelMax       = 0.0;    // End of travel interval (mm)
    f64                             clearanceMargin = 0.0;    // Contact threshold distance (mm, >= 0)
    f64                             tolerance       = 1e-4;   // Convergence tolerance (mm)
    bool                            excludeSelf     = false;  // Skip pairs where a.id == b.id
    u32                             maxContacts     = 1u;     // Max contacts/closest-approach pairs in sweep report
    std::unordered_set<std::string> excludedIds;              // Object IDs to skip on either side
    std::unordered_set<std::string> excludedPairs;            // "idA|idB" pairs to skip (order-independent)
};

struct ClearanceQueryPlan : SweptClearanceOptions {
    QueryMode resolvedMode          = QueryMode::Closest;
    bool      hasDirection          = false;
    bool      hasSweepDirection     = false;
    bool      wantSweep             = false;
    bool      needSurfaces          = true;
    bool      hasDeviationTolerance = false;
    f64       deviationTolerance    = 0.0;
    Vec3d     projectionDirection{1.0, 0.0, 0.0}; // Normalized top-level projection direction
    Mat4d     projectionMat         = Mat4d::identity();
};

QueryPlanStatus planClearanceQuery(const ClearanceQueryOptions& in,
                                   ClearanceQueryPlan& out,
                                   std::string* outError = nullptr);

// Exact Float64 8-corner directional projection of a local box transformed by worldMm.
void projectControlBox(Vec3d unitDir,
                       const Mat4d& worldMm,
                       Vec3d localMin,
                       Vec3d localMax,
                       struct ProjectionInterval& inOut);

// Parameters of the closest points on two finite segments.
Vec2d closestSegmentParameters(Vec3d p1, Vec3d q1, Vec3d p2, Vec3d q2);

struct ClearanceMesh;
struct SurfaceDeviationResult;

// Patch corners borrow GPU rows. A collision query transforms each source
// vertex once and borrows indices until the end of the simulation step.
class SurfaceProjector {
    struct Index;
    std::unique_ptr<Index> index_;
    friend SurfaceDeviationResult computeSurfaceDeviation(
        const std::vector<ClearanceMesh>&,
        const std::vector<ClearanceMesh>&,
        const std::unordered_set<std::string>*,
        const std::unordered_set<std::string>*,
        bool, bool, f64);
public:
    SurfaceProjector();
    ~SurfaceProjector();
    SurfaceProjector(SurfaceProjector&&) noexcept;
    bool build(std::span<const Vec3f> vertices, std::span<const u32> indices,
               const Mat4d* toLocal = nullptr);
    bool build(std::span<const Vec3d> vertices, std::span<const u32> indices);
    u32 nearest(Vec3d p, Vec3d& weights, Vec3d* closest = nullptr);
    bool resolveContact(Vec3d& point, f64 margin);
};

struct ClearanceMesh {
    std::string        id;
    std::vector<Vec3d> vertices; // World-space coordinates in millimetres
    std::span<const u8> packedIndices{}; // Borrowed for a single query. May be byte aligned.
    u32 index(size_t i) const;
};

// Builds a world-mm ClearanceMesh from packed float32 xyz positions, u32 triangle indices,
// and a column-major Float64 world transform (plus optional coordScale, e.g. 1000.0 for m->mm).
ClearanceMesh buildClearanceMesh(std::string id,
                                 const void* positions,
                                 u32 vertexCount,
                                 const void* indices,
                                 u32 indexCount,
                                 const Mat4d& worldMatrix,
                                 f64 coordScale);

struct ClosestPointsResult {
    bool        valid        = false;
    bool        intersecting = false;
    f64         distance     = 0.0; // Millimetres
    Vec3d       pointA{};
    Vec3d       pointB{};
    size_t      occurrenceA = 0; // Original input ordinals, before exclusions or BVH reordering.
    size_t      occurrenceB = 0;
};

bool normalizeDirection(Vec3d& direction);

// Only the first row is consumed by directional reductions and control bounds.
Mat4d projectionFrame(Vec3d unit);

// One row per occurrence. Link to the last use of the same positions and
// count, or kInvalidU32. The reduction reuses both index words as scratch.
struct ProjectionCopy {
    Vec3d row;
    f64 shift;
    u32 previous = kInvalidU32, keep = 1;
};
bool selectProjectionCopies(std::span<ProjectionCopy> copies);

struct ProjectionInterval {
    f64 min = std::numeric_limits<f64>::infinity(), max = -std::numeric_limits<f64>::infinity();
    void include(f64 value);
    void project(std::span<const Vec3d> worldMm, Vec3d unit);
    bool empty() const { return !(min <= max); }
};

struct ProjectedGap {
    f64 gap, reverseGap, projectionOverlap, signedGapMeters;
    bool overlap;
};
ProjectedGap measureProjection(ProjectionInterval from, ProjectionInterval to);

struct SweptContact {
    bool        hit          = false;
    bool        intersecting = false;
    f64         travel       = 0.0; // Axis travel coordinate in [travelMin, travelMax] (mm)
    f64         distance     = 0.0; // Surface-to-surface distance at `travel` (mm)
    Vec3d       pointA{};           // World point on moving mesh A at `travel` (mm)
    Vec3d       pointB{};           // World point on static mesh B (mm)
    size_t      fromOccurrence = 0;
    size_t      toOccurrence = 0;
};

struct SweptClearanceResult {
    bool                      valid           = false;
    bool                      clear           = true;
    u64                       pairsChecked    = 0;
    u64                       excludedPairs   = 0;
    f64                       travelMin       = 0.0;
    f64                       travelMax       = 0.0;
    f64                       clearanceMargin = 0.0;
    SweptContact              firstContact{}; // Earliest contact along travelMin -> travelMax when !clear
    SweptContact              minClearance{}; // Global closest approach across [travelMin, travelMax]
    std::vector<SweptContact> contacts;       // Populated when options.maxContacts > 1
};

struct SurfaceDeviationResult {
    bool   valid           = false;
    bool   withinTolerance = false;
    f64    maxDeviationMm  = 0.0;
    f64    meanDeviationMm = 0.0;
    f64    rmsDeviationMm  = 0.0;
    f64    forwardMaxMm    = 0.0;
    f64    reverseMaxMm    = 0.0;
    u64    sampleCount     = 0;
    Vec3d  pointA{};
    Vec3d  pointB{};
    size_t fromOccurrence  = 0;
    size_t toOccurrence    = 0;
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
                                         u64* outPairsChecked = nullptr,
                                         u64* outExcludedPairs = nullptr,
                                         bool excludeSelf = false);

// Bidirectional Hausdorff/RMS/mean surface deviation between mesh sets A and B in millimetres.
SurfaceDeviationResult computeSurfaceDeviation(const std::vector<ClearanceMesh>& setA,
                                               const std::vector<ClearanceMesh>& setB,
                                               const std::unordered_set<std::string>* excludedIds = nullptr,
                                               const std::unordered_set<std::string>* excludedPairs = nullptr,
                                               bool excludeSelf = false,
                                               bool hasTolerance = false,
                                               f64 tolerance = 0.0);

// An all-mode travel query shares both prepared triangle trees.
struct Nearest {
    ClosestPointsResult closest;
    u64 checked = 0, excluded = 0;
};

// Exact 1-Lipschitz branch-and-bound swept travel clearance along `options.direction` over
// `[options.travelMin, options.travelMax]`. Guaranteed not to miss narrow contacts.
SweptClearanceResult computeSweptClearance(const std::vector<ClearanceMesh>& movingSet,
                                           const std::vector<ClearanceMesh>& staticSet,
                                           const SweptClearanceOptions& options,
                                           Nearest* atRest = nullptr);

} // namespace frame::clearance
