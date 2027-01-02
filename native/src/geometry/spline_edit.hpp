#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/spline_authoring.hpp"
#include "geometry/fast_patch_topology.hpp"

#include <array>
#include <bit>
#include <unordered_map>

#include <functional>
#include <span>
#include <utility>
#include <vector>

namespace frame::spline_edit {

struct SampledPolyline {
    std::vector<Vec3d> points;
    std::vector<u8>    isKnot; // 1 for authored spline cage vertices, 0 for interior curve samples
    bool               closed = false;
};

struct SplineHandleRef {
    u32  segIdx  = kInvalidU32;
    bool isStart = true; // true = ha at seg.a, false = hb at seg.b

    bool isValid() const { return segIdx != kInvalidU32; }
    void clear() { segIdx = kInvalidU32; isStart = true; }
    bool operator==(const SplineHandleRef&) const = default;
};

struct SplineSelection {
    std::vector<u32> vertices; // Sorted unique indices into SplineCageData::vertices
    std::vector<u32> segments; // Sorted unique indices into SplineCageData::segments
    SplineHandleRef  activeHandle{};

    void clear() {
        vertices.clear();
        segments.clear();
        activeHandle.clear();
    }

    bool empty() const {
        return vertices.empty() && segments.empty() && !activeHandle.isValid();
    }

    void selectVertex(u32 vIdx, bool add, bool toggle);
    void selectSegment(u32 sIdx, bool add, bool toggle);
    void selectHandle(SplineHandleRef h);

    // Returns sorted unique vertex indices affected by current vertex/segment selection
    std::vector<u32> affectedVertices(const SplineCageData& cage) const;
};

enum class SplinePickKind : u8 {
    None = 0,
    Vertex,
    Handle,
    Segment,
};

struct SplinePickHit {
    SplinePickKind kind          = SplinePickKind::None;
    u32            index         = kInvalidU32; // vertex idx or segment idx
    bool           handleIsStart = true;
    f64            segmentT      = 0.5;
    f32            distPx        = 1e9f;
    Vec3d          localPos{};
};

// =============================================================================
// Procedural CAD Spline Primitives (exact cubic Bezier SplineCageData v4)
// planeAxis: 0 = YZ (normal +X), 1 = XZ (normal +Y), 2 = XY (normal +Z)
// =============================================================================

SplineCageData makeCircleSpline(f64 radius = 1.0, u8 planeAxis = 2);
SplineCageData makeSquareSpline(f64 width = 2.0, f64 height = 2.0, f64 cornerRadius = 0.0, u8 planeAxis = 2);
SplineCageData makeArcSpline(f64 radius = 1.0, f64 startAngleDeg = 0.0, f64 endAngleDeg = 180.0, u8 planeAxis = 2);
SplineCageData makeSplineWithHole(f64 outerRadius = 1.2, f64 innerRadius = 0.55, u8 planeAxis = 2);

// =============================================================================
// Cubic Bezier Evaluation, Sampling & Bounds
// =============================================================================

Vec3d evalCubic(Vec3d p0, Vec3d h0Rel, Vec3d h1Rel, Vec3d p1, f64 t);

// Same identity for sampled rows in desktop picking and the browser display.
// Compare all control bits, including the sign of zero, before reusing a span.
struct SplineDisplayControls {
    Vec3d points[4]; // P0, P3, relative handles
    f64 angle, count;
    bool operator==(const SplineDisplayControls& other) const noexcept {
        using Bits = std::array<u64, 14>;
        return std::bit_cast<Bits>(*this) == std::bit_cast<Bits>(other);
    }
};

// The WebGPU table stores two vec4 words per undirected segment. Sparse
// selection probes the retained host rows without transferring the table.
struct SplineWireProbe {
    std::array<u32, 6> words;
    u32 slot, first;
    void start(u32 mask, const Mat4d* transform);
    bool visit(std::span<u32, 8> row, u32 mask, bool insert);
    static bool linkPatch(std::span<u32> out, std::span<const u32> references,
                          std::span<const u32> ranges, std::span<const u32> slots, u32 mask);
};

// Retain authored curve samples only. Straight CAD spans borrow their
// endpoints without one heap allocation per line.
struct SplineSampleCache {
    struct Curve {
        u32 a, b, count;
        f64 angle;
        Vec3d ha, hb;
        std::vector<fast_patch::EdgeArcSample> points;
    };
    std::unordered_map<u32, Curve> curves;
    std::array<fast_patch::EdgeArcSample, 2> line{};
    std::vector<u8> membership;
    u64 revision = 0;
    size_t vertexCount = 0, edgeCount = 0;
    void sync(const SplineCageData& cage, u64 currentRevision);
};

struct SplineDisplay {
    const SplineCageData& cage;
    SplineSampleCache& cache;
    SplineDisplayPlan plan{};
    mutable std::optional<ExpansionBudget> allocation{};

    // The row is borrowed until the next call for this owner.
    std::span<const fast_patch::EdgeArcSample> segment(u32 edge) const;
    std::span<const u8> cellEdges() const;
};

Aabb3f           computeCageAabb(const SplineCageData& cage);
BoundingSphere4f computeCageSphere(const SplineCageData& cage);

// =============================================================================
// Screen-Space Picking & Frame Computation (ViewportCamera-agnostic via callback)
// =============================================================================

using ProjectWorldFn = std::function<bool(Vec3d worldPos, Vec2f& outScreenPx)>;

// Priority matches Frame contract: explicit Bezier handles of selected vertices > vertices > cubic curve segments.
// pickMask: bit0 = Handles (1), bit1 = Vertices (2), bit2 = Segments (4); default 7 = all.
SplinePickHit pickSplineControl(const SplineDisplay& display,
                                const SplineSelection& currentSel,
                                const Mat4d& ownerWorld,
                                const ProjectWorldFn& projectWorld,
                                f32 mouseX,
                                f32 mouseY,
                                f32 hitRadiusPx = 10.0f,
                                u8 pickMask = 0x7u);

// Returns true if vertex has at least one non-zero incident Bezier handle
bool vertexHasTangents(const SplineCageData& cage, u32 vertIdx);

// Computes Gizmo pivot & eligibility for active spline selection
bool computeSplineSelectionFrame(const SplineCageData& cage,
                                 const SplineSelection& sel,
                                 const Mat4d& ownerWorld,
                                 Vec3d& outPivotWorld,
                                 bool& outAllowRotateScale);

// =============================================================================
// Interactive Cage Editing Operations (Exact Float64, preserves sequences & sourceCells)
// =============================================================================

// Capture the selected points and their incident endpoints once per gesture.
// All subsequent deltas are absolute relative to this baseline (or the most
// recent tangent break), including a return to the starting point.
struct ControlDrag {
    struct End { u32 edge, anchor; bool start; Vec3d value; };
    std::vector<u32> vertices;
    std::vector<Vec3d> positions;
    std::vector<End> ends;
    std::vector<std::pair<size_t, SplineFreeHandle>> free;
    SplineHandleRef handle;

    bool bind(const SplineCageData& cage, const SplineSelection& selection);
    bool relatch(const SplineCageData& cage);
    bool apply(SplineCageData& cage, const Mat4d& localDelta, bool breakHandle = false) const;
    bool setHandle(SplineCageData& cage, Vec3d value, bool breakHandle) const;
    bool unchanged(const SplineCageData& cage, const SplineCageData& original) const;

private:
    bool valid(const SplineCageData& cage) const;
};

// Toggles vertex between smooth Bezier (auto Catmull-Rom chord handles) and hard corner (zero handles)
bool toggleVertexSmooth(SplineCageData& cage, u32 vertIdx);

// Exact de Casteljau subdivision of `segIdx` at parameter `t` in (0, 1); preserves curve shape, sequences & sourceCells.
// Returns index of newly inserted vertex (or kInvalidU32 on failure).
u32 subdivideSegmentAt(SplineCageData& cage, u32 segIdx, f64 t, u32 connect = kInvalidU32);

// Appends a new vertex connected from `connectFromVert` (or starts a new chain if kInvalidU32).
// If `closeLoop` is true, connects back to the chain's start vertex instead of creating a new point when >= 2 vertices exist.
u32 appendSplinePoint(SplineCageData& cage,
                      Vec3d localPos,
                      u32 connectFromVert,
                      bool closeLoop = false,
                      bool autoSmooth = false);

// Extrudes selected segments by `offsetLocal`, creating new quad `sourceCells` for live SplinePatch surfaces!
// Returns indices of the newly created frontier segments.
std::vector<u32> extrudeSplineSegments(SplineCageData& cage,
                                       std::span<const u32> segIndices,
                                       Vec3d offsetLocal);

// Frame Ctrl+Drag spline copy: duplicates selected segments (or all segments whose BOTH endpoints are in `sel.vertices`),
// updating `sel` to the newly created detached controls. Returns number of copied segments.
u32 duplicateSplineSelection(SplineCageData& cage, SplineSelection& sel);

// SplinePatch Polygon-mode cell extrusion: extrudes perimeter edges of `cellIndices` by `offsetLocal`
// (no interior walls between adjacent selected cells!) and updates `outNewCells` to the moved cap cell indices.
u32 extrudeSplinePatchCells(SplineCageData& cage,
                            std::span<const u32> cellIndices,
                            Vec3d offsetLocal,
                            std::vector<u32>& outNewCells);

// Single-vertex Move Auto-Weld onto closest stationary vertex within tolerance (uses stationary position!).
// Returns destination vertex index after compaction, or kInvalidU32 if no weld occurred.
u32 autoWeldSplineVertex(SplineCageData& cage,
                         u32 movedVert,
                         f64 tolerance = -1.0);

// Generated cages can omit authored IDs. Fill them once before named edits.
void ensureCanonicalCageIds(SplineCageData& cage);

// Deletes selected vertices/segments and cleans sequences & sourceCells.
// When `dissolveDegree2` is true and deleting vertices only, bridges degree-2 interior vertices smoothly instead of splitting curves.
u32 deleteSplineSelection(SplineCageData& cage, SplineSelection& sel, bool dissolveDegree2 = true);

// =============================================================================
// Advanced Frame Core Spline Tools (Outline, Bevel, Line Cut, Toggle Border, Handle Equal/Hard)
// =============================================================================

// Planar/spatial curve offset of `segIndices` by `offsetDist`; if `connectRings` is true, creates quad `sourceCells`.
std::vector<u32> outlineSplineSelection(SplineCageData& cage,
                                        std::span<const u32> segIndices,
                                        f64 offsetDist,
                                        bool connectRings = false);

// Rounds degree-2 spline corners in `vertIndices` by arc-length `radius` inserting smooth cubic Bezier fillets.
u32 bevelSplineVertices(SplineCageData& cage,
                        std::span<const u32> vertIndices,
                        f64 radius,
                        bool round = true);

using spline_authoring::TangentMode;
bool setVertexHandles(SplineCageData& cage, std::span<const u32> vertices, TangentMode mode);

// A patch consumes direct spline children. Closed solids and open sheets
// are assembled separately. Unrecognized triangles remain an editable mesh.
struct MeshToPatchPlan {
    std::vector<std::vector<SplineCageData>> batches;
    CanonicalMesh remainder;
    std::vector<i32> sourceFaces;
};
bool convertMeshToSplinePatch(const CanonicalMesh& mesh, MeshToPatchPlan& out);

} // namespace frame::spline_edit
