#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/spline_patch.hpp"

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
SplineCageData makeNGonSpline(f64 radius = 1.0, u32 sides = 6, u8 planeAxis = 2);
SplineCageData makeHelixSpline(f64 radius = 0.8, f64 height = 2.4, f64 turns = 2.5, u32 ptsPerTurn = 8);
SplineCageData makeLatheProfileSpline(f64 radius = 0.75, f64 height = 2.0);
SplineCageData makeArcSpline(f64 radius = 1.0, f64 startAngleDeg = 0.0, f64 endAngleDeg = 180.0, u8 planeAxis = 2);
SplineCageData makeSplineWithHole(f64 outerRadius = 1.2, f64 innerRadius = 0.55, u8 planeAxis = 2);

// =============================================================================
// Cubic Bezier Evaluation, Sampling & Bounds
// =============================================================================

Vec3d evalCubic(Vec3d p0, Vec3d h0Rel, Vec3d h1Rel, Vec3d p1, f64 t);
Vec3d evalCubicDeriv(Vec3d p0, Vec3d h0Rel, Vec3d h1Rel, Vec3d p1, f64 t);

void sampleSegment(const SplineCageData& cage, u32 segIdx, u32 subdiv, std::vector<Vec3d>& outPts);

// Extracts ordered 3D polylines (closed loops & open chains) from a SplineCageData
void extractOrderedPolylines(const SplineCageData& cage, u32 subdivPerCurve, std::vector<SampledPolyline>& outPolylines);

Aabb3f           computeCageAabb(const SplineCageData& cage);
BoundingSphere4f computeCageSphere(const SplineCageData& cage);

// =============================================================================
// Screen-Space Picking & Frame Computation (ViewportCamera-agnostic via callback)
// =============================================================================

using ProjectWorldFn = std::function<bool(Vec3d worldPos, Vec2f& outScreenPx)>;

// Priority matches Frame contract: explicit Bezier handles of selected vertices > vertices > cubic curve segments.
// pickMask: bit0 = Handles (1), bit1 = Vertices (2), bit2 = Segments (4); default 7 = all.
SplinePickHit pickSplineControl(const SplineCageData& cage,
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

struct HandlePair {
    Vec3d ha{};
    Vec3d hb{};
};

// Transforms selected vertices (or active handle / tangent-bearing lone vertex) by `localDelta`.
// When `breakHandle` is true (Ctrl/Shift held during handle drag), opposite handle mirroring is suppressed!
void applySplineTransformDelta(SplineCageData& cage,
                               const SplineSelection& sel,
                               std::span<const Vec3d> beforeVertPositions,
                               std::span<const HandlePair> beforeSegHandles,
                               const Mat4d& localDelta,
                               bool breakHandle = false);

// Moves a single relative handle (ha or hb); if `mirrorOpposite` is true, keeps C1/G1 collinearity across the shared vertex!
bool moveSplineHandle(SplineCageData& cage,
                      u32 segIdx,
                      bool isStart,
                      Vec3d newRelHandle,
                      bool mirrorOpposite = true);

// Toggles vertex between smooth Bezier (auto Catmull-Rom chord handles) and hard corner (zero handles)
bool toggleVertexSmooth(SplineCageData& cage, u32 vertIdx);

// Exact de Casteljau subdivision of `segIdx` at parameter `t` in (0, 1); preserves curve shape, sequences & sourceCells.
// Returns index of newly inserted vertex (or kInvalidU32 on failure).
u32 subdivideSegmentAt(SplineCageData& cage, u32 segIdx, f64 t);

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

// Bevels 3D spline cage edges in `segIndices` (empty = all) by `size` (round = fillet arc, false = chamfer).
u32 bevelSplineCageEdges(SplineCageData& cage,
                         std::span<const u32> segIndices,
                         f64 size,
                         bool round = true);

// Projected Spline Line Cut: splits intersected cubic segments via exact de Casteljau & optionally joins cut points inside patch cells.
u32 splineLineCut(SplineCageData& cage,
                  Vec3d cutA,
                  Vec3d cutB,
                  Vec3d viewDir,
                  std::span<const u32> allowedSegments = {},
                  bool allowCellBridges = true);

// Frame Toggle Border contract: sets `boundary = true` on all `segIndices` if any is unmarked, otherwise clears all.
bool toggleBorderOnSegments(SplineCageData& cage, std::span<const u32> segIndices);

// Equalizes opposite handle directions & lengths (Equal), sets smooth Catmull-Rom handles (Soft), or zeroes handles (Hard) at `vertIdx`.
bool equalizeVertexHandles(SplineCageData& cage, u32 vertIdx);
bool setVertexHandlesHard(SplineCageData& cage, u32 vertIdx);
bool setVertexHandlesSoft(SplineCageData& cage, u32 vertIdx);

// Manual "To Spline Patch": recognizes quad/polygon topology & crease seams from a CanonicalMesh
// and converts it into a clean editable SplineCageData with sourceCells!
bool convertMeshToSplinePatch(const CanonicalMesh& mesh,
                              SplineCageData& outCage,
                              f32 creaseAngleDeg = 44.0f);

} // namespace frame::spline_edit
