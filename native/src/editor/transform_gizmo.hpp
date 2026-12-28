#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "editor/command_bus.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/mesh_edit.hpp"
#include "geometry/spline_edit.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace frame::editor {

enum class CoordSpace : u8 {
    World  = 0,
    Object = 1,
};

enum class GizmoPart : u8 {
    None = 0,
    MoveX,
    MoveY,
    MoveZ,
    PlaneXY,
    PlaneXZ,
    PlaneYZ,
    MoveScreen,
    RotateX,
    RotateY,
    RotateZ,
    RotateScreen,
    ScaleX,
    ScaleY,
    ScaleZ,
    ScaleUniform,
};

enum class GizmoOp : u8 {
    Move   = 0,
    Rotate = 1,
    Scale  = 2,
};

struct GizmoLabel {
    Vec2f       posPx{};
    std::string text;
    u32         colorRgba8 = 0xFFDDDDDDu;
    f32         fontSizePx = 11.0f;
};

struct GizmoLine {
    Vec2f p0{};
    Vec2f p1{};
    f32   thicknessPx = 2.0f;
    u32   colorRgba8  = 0xFFFFFFFFu;
};

struct GizmoQuad {
    Vec2f centerPx{};
    f32   halfSizePx  = 5.0f;
    f32   radiusPx    = 1.5f;
    f32   borderPx    = 1.0f;
    u32   fillRgba8   = 0xFFFFFFFFu;
    u32   borderRgba8 = 0;
};

struct GizmoTri {
    Vec2f a{};
    Vec2f b{};
    Vec2f c{};
    u32   colorRgba8 = 0xFFFFFFFFu;
};

// Pure screen-space 2D vector draw list produced by TransformGizmo (consumed by UiRenderer or SVG!)
struct GizmoDrawList {
    std::vector<GizmoLine>  lines;
    std::vector<GizmoTri>   tris;
    std::vector<GizmoQuad>  quads;
    std::vector<GizmoLabel> labels;

    void clear() {
        lines.clear();
        tris.clear();
        quads.clear();
        labels.clear();
    }
    bool empty() const { return lines.empty() && tris.empty() && quads.empty() && labels.empty(); }
};

// Interactive combined Move/Rotate/Scale + Pivot Edit + Component Mode 3D Gizmo matching Frame contracts:
// - Polar decomposition orthonormal basis (never accumulates shear!)
// - Camera-facing spatial reflection frozen for the entire gesture
// - Perspective & Orthographic projection support
// - Mutually exclusive Quantize (Q) & Vertex/Grid Snap (S)
// - Ctrl-drag duplication in a single Undo entry (Escape deletes temporary copies cleanly!)
// - Hold-vs-Toggle Pivot Edit (P)
// - Component Mode transform (Vertex/Edge/Polygon) with lone-vertex Move-only & Auto-Weld on release
class TransformGizmo {
public:
    CoordSpace coordSpace() const { return coordSpace_; }
    void setCoordSpace(CoordSpace space) { coordSpace_ = space; }
    void toggleCoordSpace() { coordSpace_ = (coordSpace_ == CoordSpace::World) ? CoordSpace::Object : CoordSpace::World; }

    bool pivotEdit() const { return pivotEdit_; }
    void setPivotEdit(bool enabled) { pivotEdit_ = enabled; }
    void togglePivotEdit() { pivotEdit_ = !pivotEdit_; }

    // Gesture-based P/L contract: forces Pivot Edit while held; restores previous state on release if a transform gesture ran, else toggles!
    void onPivotKeyDown(f64 nowSec = 0.0);
    void onPivotKeyUp(f64 nowSec = 0.0);

    GizmoOp   lastGizmoOp() const { return lastGizmoOp_; }
    void      setLastGizmoOp(GizmoOp op) { lastGizmoOp_ = op; }
    GizmoPart resolveViewDragPart(bool allowScale, bool allowRotate) const;

    void setDisplayUnitScale(f64 s) { displayUnitScale_ = std::max(s, 1e-9); }
    f64  displayUnitScale() const { return displayUnitScale_; }
    void setDpiScale(f32 s) { dpiScale_ = std::max(s, 0.5f); }
    f32  dpiScale() const { return dpiScale_; }
    void recordOrthoQuantStep(const ViewportCamera& cam, u32 viewH, f32 dpiScale = 1.0f);
    void resetOrthoQuantStep() { hasLastOrthoQuantStep_ = false; lastOrthoQuantStep_ = 0.0; }
    bool hasLastOrthoQuantStep() const { return hasLastOrthoQuantStep_; }
    f64  lastOrthoQuantStep() const { return lastOrthoQuantStep_; }
    static f64 computeOrthoGridMinorStep(const ViewportCamera& cam, u32 viewH, f32 dpiScale = 1.0f);

    void setTempComponentPivot(Vec3d posWorld, const Mat4d& basis) {
        hasTempCompPivot_   = true;
        tempCompPivotWorld_ = posWorld;
        tempCompBasis_      = basis;
    }
    void clearTempComponentPivot() { hasTempCompPivot_ = false; }
    bool hasTempCompPivot() const { return hasTempCompPivot_; }
    Vec3d tempCompPivotWorld() const { return tempCompPivotWorld_; }
    const Mat4d& tempCompBasis() const { return tempCompBasis_; }

    // Mutually exclusive Quantize (Q) & Snapping (S)
    bool quantizeEnabled() const { return quantizeEnabled_; }
    bool snapEnabled() const { return snapEnabled_; }
    void setQuantizeEnabled(bool enabled) {
        quantizeEnabled_ = enabled;
        if (enabled) snapEnabled_ = false;
    }
    void setSnapEnabled(bool enabled) {
        snapEnabled_ = enabled;
        if (enabled) quantizeEnabled_ = false;
    }
    void toggleQuantize() { setQuantizeEnabled(!quantizeEnabled_); }
    void toggleSnap()     { setSnapEnabled(!snapEnabled_); }
    f64  quantStepForView(const ViewportCamera& cam, u32 viewH, std::optional<Vec3d> pivotWorld = std::nullopt) const { return computeQuantStep(cam, viewH, pivotWorld); }

    bool      isDragging() const { return dragging_; }
    bool      isComponentDragging() const { return dragging_ && componentDrag_; }
    bool      isSplineDragging() const { return dragging_ && splineDrag_; }
    EntityId splineDragSource() const {
        return isSplineDragging() && !dragPivotEdit_ && !splineTopologyMutated_ ? compOwnerId_ : EntityId::invalid();
    }
    const SplineCageData& splineDragOriginal() const { return splineBeforeData_.cage; }
    std::span<const u32> splineDragVertices() const { return splineControls_.vertices; }
    bool      isUvProjectionDragging() const { return dragging_ && uvProjDrag_; }
    GizmoPart hoveredPart() const { return hoveredPart_; }
    GizmoPart activePart() const { return activePart_; }
    bool      hasActiveSnapTarget() const { return hasSnapTarget_; }
    Vec3d     activeSnapWorld() const { return snapTargetWorld_; }

    void clearHover() { hoveredPart_ = GizmoPart::None; }

    // Computes active gizmo pivot & polar-decomposed basis for Object selection.
    bool computeFrame(const SceneStore& scene, Vec3d& outPivotWorld, Mat4d& outBasis) const;

    // Low-level frame hit-test & draw list (used by both Object mode and Component mode!)
    GizmoPart hitTestFrame(Vec3d pivotWorld,
                           const Mat4d& basis,
                           bool allowScale,
                           bool allowRotate,
                           const ViewportCamera& cam,
                           u32 viewW,
                           u32 viewH,
                           f32 uiScale,
                           f32 mouseX,
                           f32 mouseY);

    void buildDrawListFrame(Vec3d pivotWorld,
                            const Mat4d& basis,
                            bool allowScale,
                            bool allowRotate,
                            const ViewportCamera& cam,
                            u32 viewW,
                            u32 viewH,
                            f32 uiScale,
                            GizmoDrawList& outList,
                            bool showHoverHighlight = true) const;

    // Object-mode convenience wrappers
    GizmoPart hitTest(const SceneStore& scene,
                      const ViewportCamera& cam,
                      u32 viewW,
                      u32 viewH,
                      f32 uiScale,
                      f32 mouseX,
                      f32 mouseY);

    bool beginDrag(SceneStore& scene,
                   const ViewportCamera& cam,
                   u32 viewW,
                   u32 viewH,
                   f32 uiScale,
                   f32 mouseX,
                   f32 mouseY,
                   bool ctrlDuplicate = false,
                   std::span<const CanonicalMesh> meshes = {},
                   GizmoPart forcedPart = GizmoPart::None);

    void updateDrag(SceneStore& scene,
                    const ViewportCamera& cam,
                    u32 viewW,
                    u32 viewH,
                    f32 mouseX,
                    f32 mouseY,
                    bool tempQuantize = false,
                    std::span<const CanonicalMesh> meshes = {},
                    f32 visibleSurfaceDepth = -1.0f,
                    bool checkSnapOcclusion = true);

    void endDrag(SceneStore& scene);
    void cancelDrag(SceneStore& scene);

    void buildDrawList(const SceneStore& scene,
                       const ViewportCamera& cam,
                       u32 viewW,
                       u32 viewH,
                       f32 uiScale,
                       GizmoDrawList& outList,
                       bool showHoverHighlight = true) const;

    // Component-mode drag lifecycle (Vertex / Edge / Polygon editing on a CanonicalMesh)
    bool beginComponentDrag(const SceneStore& scene,
                            EntityId ownerId,
                            const CanonicalMesh& mesh,
                            const mesh_edit::LogicalMeshTopology& topo,
                            const mesh_edit::ComponentSelection& sel,
                            mesh_edit::EditMode mode,
                            const ViewportCamera& cam,
                            u32 viewW,
                            u32 viewH,
                            f32 uiScale,
                            f32 mouseX,
                            f32 mouseY,
                            bool softSelection = false,
                            f32 softRadius = 0.5f,
                            GizmoPart forcedPart = GizmoPart::None);

    // Extended Component-mode drag supporting Frame Ctrl+Drag face copy & Shift+Drag face/edge extrude + Soft Selection!
    bool beginComponentDragEx(const SceneStore& scene,
                              EntityId ownerId,
                              CanonicalMesh& mesh,
                              mesh_edit::LogicalMeshTopology& topo,
                              mesh_edit::ComponentSelection& sel,
                              mesh_edit::EditMode mode,
                              const ViewportCamera& cam,
                              u32 viewW,
                              u32 viewH,
                              f32 uiScale,
                              f32 mouseX,
                              f32 mouseY,
                              bool softSelection = false,
                              f32 softRadius = 0.5f,
                              bool ctrlCopy = false,
                              bool shiftExtrude = false,
                              GizmoPart forcedPart = GizmoPart::None);

    // Computes radial rotation quantization step in degrees matching Frame contract (10° close / 5° mid / 1° far)
    static f64 computeRadialRotateStepDeg(f32 distFromPivotPx, f32 uiScale = 1.0f);

    // Builds 3D wireframe viewport helpers for visible Lights (Directional/Point), Cameras (FOV frustum), and Targets!
    static void buildSceneHelpersDrawList(const SceneStore& scene,
                                          const ViewportCamera& cam,
                                          u32 viewW,
                                          u32 viewH,
                                          f32 uiScale,
                                          EntityId excludeCameraId,
                                          GizmoDrawList& outList);

    // Draws the dashed #83d9e9 1000mm Cubic UV Projection cube ([-0.5, 0.5]^3 in worldProjFrame)
    static void appendCubicProjectionBox(const Mat4d& worldProjFrame,
                                         const ViewportCamera& cam,
                                         u32 viewW,
                                         u32 viewH,
                                         f32 uiScale,
                                         GizmoDrawList& outList);

    // Interactive 3D Cubic UV Projection box drag (transforms ONLY uvProjectionMatrix, never the 3D object!)
    bool  beginUvProjectionDrag(const Mat4d& ownerWorld,
                                const Mat4d& localProj,
                                const ViewportCamera& cam,
                                u32 viewW,
                                u32 viewH,
                                f32 uiScale,
                                f32 mouseX,
                                f32 mouseY,
                                GizmoPart forcedPart = GizmoPart::None);
    bool  updateUvProjectionDrag(const ViewportCamera& cam,
                                 u32 viewW,
                                 u32 viewH,
                                 f32 mouseX,
                                 f32 mouseY,
                                 bool tempQuantize,
                                 Mat4d& outLocalProj);
    bool  endUvProjectionDrag(Mat4d& outBeforeLocalProj, Mat4d& outAfterLocalProj);
    Mat4d cancelUvProjectionDrag();

    // Picks visible Light (Sunlight/Point), Camera, or Target helper under screen pixel (mouseX, mouseY).
    static EntityId pickSceneHelper(const SceneStore& scene,
                                    const ViewportCamera& cam,
                                    u32 viewW,
                                    u32 viewH,
                                    f32 uiScale,
                                    f32 mouseX,
                                    f32 mouseY,
                                    EntityId excludeCameraId,
                                    f32* outViewDepth = nullptr);

    bool updateComponentDrag(const SceneStore& scene,
                             CanonicalMesh& mesh,
                             const mesh_edit::LogicalMeshTopology& topo,
                             const ViewportCamera& cam,
                             u32 viewW,
                             u32 viewH,
                             f32 mouseX,
                             f32 mouseY,
                             bool tempQuantize = false,
                             std::span<const CanonicalMesh> allMeshes = {},
                             f32 visibleSurfaceDepth = -1.0f,
                             bool checkSnapOcclusion = true);

    // Extend the press snapshot when solving creates new shading rows.
    bool solveComponentDrag(CanonicalMesh& mesh, const mesh_edit::LogicalMeshTopology& topo,
                            MorphTag& tag, MorphTag* initialTag);
    // Return the pre-drag mesh and selection only for a committed edit.
    bool endComponentDrag(CanonicalMesh& mesh,
                          mesh_edit::ComponentSelection& sel,
                          mesh_edit::EditMode mode,
                          CanonicalMesh& outBeforeMesh,
                          u32* outAutoWeldedVert = nullptr,
                          mesh_edit::ComponentSelection* outBeforeSel = nullptr,
                          bool* outNeedGpuRebuild = nullptr);

    // Consumes any old-to-new triangle index map produced by single-vertex Auto-Weld during the last completed drag.
    std::vector<u32> takeLastWeldTriRemap() { return std::move(compLastWeldTriRemap_); }

    void cancelComponentDrag(CanonicalMesh& mesh,
                             mesh_edit::ComponentSelection* sel = nullptr);

    // Interactive Spline-cage drag lifecycle (vertices, segments & Bezier handles + single-vertex Auto-Weld!)
    bool beginSplineDrag(const SceneStore& scene,
                         EntityId ownerId,
                         const spline_edit::SplineSelection& sel,
                         const ViewportCamera& cam,
                         u32 viewW,
                         u32 viewH,
                         f32 uiScale,
                         f32 mouseX,
                         f32 mouseY,
                         GizmoPart forcedPart = GizmoPart::None);

    // Extended Spline drag supporting Frame Ctrl+Drag segment/vertex-group copy & Shift/Ctrl edge extrusion!
    bool beginSplineDragEx(SceneStore& scene,
                           EntityId ownerId,
                           spline_edit::SplineSelection& sel,
                           const ViewportCamera& cam,
                           u32 viewW,
                           u32 viewH,
                           f32 uiScale,
                           f32 mouseX,
                           f32 mouseY,
                           bool ctrlAction = false,
                           bool shiftAction = false,
                           GizmoPart forcedPart = GizmoPart::None);

    bool updateSplineDrag(SceneStore& scene,
                          const spline_edit::SplineSelection& sel,
                          const ViewportCamera& cam,
                          u32 viewW,
                          u32 viewH,
                          f32 mouseX,
                          f32 mouseY,
                          bool tempQuantize = false,
                          std::span<const CanonicalMesh> allMeshes = {},
                          bool breakHandle = false,
                          f32 visibleSurfaceDepth = -1.0f,
                          bool checkSnapOcclusion = true);

    // Commits Undo entry directly into SceneStore (auto-welds lone moved vertex when close to neighbor)
    bool endSplineDrag(SceneStore& scene,
                       spline_edit::SplineSelection& sel,
                       u32* outAutoWeldedVert = nullptr,
                       spline_edit::SplineSelection* outBeforeSel = nullptr);

    void cancelSplineDrag(SceneStore& scene, spline_edit::SplineSelection* outSel = nullptr);

    struct TempComponentPivotState {
        bool  valid = false;
        Vec3d world{};
        Mat4d basis = Mat4d::identity();
    };
    TempComponentPivotState tempComponentPivotState() const {
        return {hasTempCompPivot_, tempCompPivotWorld_, tempCompBasis_};
    }
    void setTempComponentPivotState(const TempComponentPivotState& st) {
        hasTempCompPivot_   = st.valid;
        tempCompPivotWorld_ = st.world;
        tempCompBasis_      = st.basis;
    }

    // Adaptive grid step matching viewport scale (shared by Orthographic quantize & world-grid snapping)
    static f64 computeAdaptiveStep(const ViewportCamera& cam);
    static f64 computeSnapGuideStep(Vec3d pivot, const ViewportCamera& cam, u32 viewH);
    f64        computeQuantStep(const ViewportCamera& cam, u32 viewH, std::optional<Vec3d> pivotWorld = std::nullopt) const;

private:
    struct DragSnapshot {
        EntityId id;
        Guid128  guid{};
        Mat4d    parentWorldInv = Mat4d::identity();
        Mat4d    beforeWorld    = Mat4d::identity();
        SceneFrame beforeLocal{};
        SceneFrame beforePivot{};
    };

    std::array<f64, 3> computeReflectionSigns(Vec3d pivotWorld, const Mat4d& basis, const ViewportCamera& cam) const;
    bool               computeWorldDelta(const ViewportCamera& cam,
                                         u32 viewW,
                                         u32 viewH,
                                         f32 mouseX,
                                         f32 mouseY,
                                         bool useQuantize,
                                         bool useSnap,
                                         const SceneStore* sceneForSnap,
                                         std::span<const CanonicalMesh> meshesForSnap,
                                         Mat4d& outWorldDelta,
                                         f32 visibleSurfaceDepth = -1.0f,
                                         bool checkSnapOcclusion = true);
    bool               findSnapVertexWorld(const SceneStore& scene,
                                           std::span<const CanonicalMesh> meshes,
                                           const ViewportCamera& cam,
                                           u32 viewW,
                                           u32 viewH,
                                           f32 mouseX,
                                           f32 mouseY,
                                           Vec3d& outWorldPos,
                                           f32 uiScale = 1.0f,
                                           bool checkOcclusion = true) const;
    static Vec3d       orthographicGridCandidate(Vec3d pivotWorld,
                                                 std::span<const Vec3d> axes,
                                                 Vec3d target,
                                                 f64 step,
                                                 const ViewportCamera& cam,
                                                 u32 viewW,
                                                 u32 viewH);
    static bool intersectRayPlane(Vec3d rayOrigin, Vec3d rayDir, Vec3d planePt, Vec3d planeNormal, Vec3d& outHit, bool requireFront = false);
    static f64  closestParamOnAxis(Vec3d rayOrigin, Vec3d rayDir, Vec3d axisOrigin, Vec3d axisDir);
    static bool closestParamOnAxisSafe(Vec3d rayOrigin, Vec3d rayDir, Vec3d axisOrigin, Vec3d axisDir, bool requireFront, f64& outParam);
    void initRotateAndFeedbackState(const ViewportCamera& cam, u32 viewW, u32 viewH, f32 mouseX, f32 mouseY, GizmoPart part, bool preserveLastOp = false);
    void finishPivotGestureIfPending();
    bool isActiveViewMatch(const ViewportCamera& cam, u32 viewW, u32 viewH) const;

    CoordSpace coordSpace_      = CoordSpace::World;
    bool       pivotEdit_       = false;
    bool       quantizeEnabled_ = false;
    bool       snapEnabled_     = false;

    // Gesture-based P/L tracking
    bool pivotKeyHeld_           = false;
    bool pivotStateBeforeKey_    = false;
    bool pivotKeyGesture_        = false;
    bool pivotKeyPendingRelease_ = false;
    f64  pivotKeyDownSec_        = 0.0;

    GizmoOp lastGizmoOp_           = GizmoOp::Move;
    f64     displayUnitScale_      = 1000.0;
    f32     dpiScale_              = 1.0f;
    f64     lastOrthoQuantStep_    = 0.0;
    bool    hasLastOrthoQuantStep_ = false;

    bool      dragging_      = false;
    bool      componentDrag_ = false;
    bool      splineDrag_    = false;
    bool      ctrlDuplicated_ = false;
    GizmoPart hoveredPart_   = GizmoPart::None;
    GizmoPart activePart_    = GizmoPart::None;

    bool  hasSnapTarget_ = false;
    Vec3d snapTargetWorld_{};

    // Frozen gesture-start state
    ViewportCamera     startCam_{};
    u32                startViewW_ = 1;
    u32                startViewH_ = 1;
    bool               hasStartCam_ = false;
    bool               dragPivotEdit_ = false;
    Vec3d              startPivotWorld_{};
    Mat4d              startBasis_ = Mat4d::identity();
    std::array<f64, 3> frozenSigns_{1.0, 1.0, 1.0};
    Vec3d              startPlaneHit_{};
    f64                startAxisParam_     = 0.0;
    f64                startAngleRad_      = 0.0;
    f32                startMouseX_        = 0.0f;
    f32                startMouseY_        = 0.0f;
    f64                startWorldSize_     = 1.0;
    std::array<f64, 3> startScaleSpan_{1.0, 1.0, 1.0}; // Farthest selected boundary distance from pivot along basis X/Y/Z
    std::array<f64, 3> startScaleSize_{1.0, 1.0, 1.0}; // Total selected bounding size (max - min) along basis X/Y/Z
    std::array<f64, 3> startMinScale_{1e-6, 1e-6, 1e-6};
    std::array<bool, 3> startScaleFlat_{false, false, false};
    bool               lastStretchActive_  = false;
    bool               lastStretchUniform_ = false;
    Vec3d              lastStretchAxis_{1.0, 0.0, 0.0};
    f64                lastStretchFactor_  = 1.0;
    bool               moved_              = false;
    bool               rotHasLastAngle_    = false;
    bool               rotUseEllipse_      = false;
    Vec2f              rotAtPx_{};
    Vec2d              rotDu_{1.0, 0.0};
    Vec2d              rotDv_{0.0, 1.0};
    f64                rotDet_             = 1.0;
    f64                rotStartAngle_      = 0.0;
    Vec2d              rotTangent_{1.0, 0.0};
    f64                rotLastRawAngle_    = 0.0;
    int                rotTurns_           = 0;
    f64                lastRotateAngleDeg_ = 0.0;
    Vec2f              lastDragMousePx_{};
    Vec3d              lastMoveDeltaWorld_{};
    Mat4d              lastValidWorldDelta_ = Mat4d::identity();

    // Temporary component pivot (modified by component Pivot Edit without touching geometry)
    bool               hasTempCompPivot_         = false;
    Vec3d              tempCompPivotWorld_{};
    Mat4d              tempCompBasis_            = Mat4d::identity();
    bool               beforeHasTempCompPivot_   = false;
    Vec3d              beforeTempCompPivotWorld_{};
    Mat4d              beforeTempCompBasis_      = Mat4d::identity();

    // Frozen Symmetry occurrence map for delta conjugation back to authored source
    bool               symOccActive_   = false;
    Mat4d              symSourceToOcc_ = Mat4d::identity();
    Mat4d              symOccToSource_ = Mat4d::identity();

    // Object-mode snapshots + Ctrl-duplicate undo data
    std::vector<DragSnapshot>   snapshots_;
    std::vector<EntitySnapshot> duplicatedCreateSnaps_;
    HistorySelection            preDupSelection_;

    // Component-mode snapshots
    EntityId                        compOwnerId_         = EntityId::invalid();
    Mat4d                           compOwnerWorld_      = Mat4d::identity();
    Mat4d                           compOwnerWorldInv_   = Mat4d::identity();
    CanonicalMesh                   compBeforeMesh_{};
    mesh_edit::ComponentSelection   compBeforeSel_{};
    std::vector<Vec3f>              compStartPositions_;
    bool                            compMorphSolved_ = false;
    std::vector<u32>                compAffectedLogVerts_;
    std::vector<u32>                compDirectVertIndices_;
    std::vector<std::pair<u32, u32>> compExtrudeEdgeAliasPairs_;
    bool                            compVertexGroupMutated_ = false;
    std::unordered_set<u32>         compExcludedVerts_;
    std::vector<f32>                compSoftWeights_;
    bool                            compUseSoftSel_      = false;
    bool                            compTopologyMutated_ = false;
    bool                            compSingleVertex_    = false;
    std::vector<u32>                compLastWeldTriRemap_;
    f32                             startUiScale_        = 1.0f;

    // Cached multi-selection gizmo frame (O(1) per frame even when 500k objects are selected via Ctrl+A!)
    mutable u64         cachedFrameSelRev_    = 0;
    mutable u64         cachedFrameStructRev_ = 0;
    mutable u64         cachedFrameTransRev_  = 0;
    mutable CoordSpace  cachedFrameSpace_     = CoordSpace::World;
    mutable bool        cachedFramePivotEdit_ = false;
    mutable u32         cachedFrameSelCount_  = 0;
    mutable EntityId    cachedFramePrimary_   = EntityId::invalid();
    mutable bool        cachedFrameSymActive_ = false;
    mutable EntityId    cachedFrameSymSource_ = EntityId::invalid();
    mutable Vec3d       cachedFramePivot_{};
    mutable Mat4d       cachedFrameBasis_     = Mat4d::identity();
    mutable bool        cachedFrameValid_     = false;

    // Spline-mode snapshots
    SplineNodeData                       splineBeforeData_{};
    EntityKind                           splineBeforeKind_ = EntityKind::Spline;
    std::optional<parametric::ParamSplineDesc> splineBeforeParamDesc_;
    spline_edit::SplineSelection         splineBeforeSel_{};
    spline_edit::ControlDrag             splineControls_;
    std::unordered_set<u32>              splineExcludedVerts_;
    bool                                 splineTopologyMutated_ = false;
    bool                                 splineSingleVertex_    = false;
    u32                                  splineSingleVertIdx_   = kInvalidU32;
    bool                                 splineHandleBreakLatch_ = false;
    bool                                 splineHandleHasLatch_   = false;
    Mat4d                                splineHandleLastDelta_  = Mat4d::identity();
    Mat4d                                splineHandleLatchDeltaInv_ = Mat4d::identity();

    // Interactive 3D Cubic UV Projection Box drag state
    bool  uvProjDrag_           = false;
    bool  uvProjMutated_        = false;
    Mat4d uvProjOwnerWorld_     = Mat4d::identity();
    Mat4d uvProjOwnerWorldInv_  = Mat4d::identity();
    Mat4d uvProjStartLocal_     = Mat4d::identity();
    Mat4d uvProjStartWorld_     = Mat4d::identity();
    Mat4d uvProjCurrentLocal_   = Mat4d::identity();
};

} // namespace frame::editor
