#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "editor/command_bus.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"

#include <array>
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
    RotateX,
    RotateY,
    RotateZ,
    ScaleX,
    ScaleY,
    ScaleZ,
    ScaleUniform,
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
    std::vector<GizmoLine> lines;
    std::vector<GizmoTri>  tris;
    std::vector<GizmoQuad> quads;

    void clear() {
        lines.clear();
        tris.clear();
        quads.clear();
    }
    bool empty() const { return lines.empty() && tris.empty() && quads.empty(); }
};

// Interactive combined Move/Rotate/Scale + Pivot Edit 3D Gizmo matching Frame contracts:
// - Polar decomposition orthonormal basis (never accumulates shear!)
// - Camera-facing spatial reflection frozen for the entire gesture
// - Positive, invertible scale with zero dead-zone accumulation
// - Exact Float64 world delta applied to selected roots only, committed to Undo via CommandBus
class TransformGizmo {
public:
    CoordSpace coordSpace() const { return coordSpace_; }
    void setCoordSpace(CoordSpace space) { coordSpace_ = space; }
    void toggleCoordSpace() { coordSpace_ = (coordSpace_ == CoordSpace::World) ? CoordSpace::Object : CoordSpace::World; }

    bool pivotEdit() const { return pivotEdit_; }
    void setPivotEdit(bool enabled) { pivotEdit_ = enabled; }
    void togglePivotEdit() { pivotEdit_ = !pivotEdit_; }

    bool      isDragging() const { return dragging_; }
    GizmoPart hoveredPart() const { return hoveredPart_; }
    GizmoPart activePart() const { return activePart_; }

    // Computes active gizmo pivot & polar-decomposed basis for current selection.
    // Returns false when nothing is selected.
    bool computeFrame(const SceneStore& scene, Vec3d& outPivotWorld, Mat4d& outBasis) const;

    // Hit-tests cursor against combined gizmo handles (updates hoveredPart when idle).
    GizmoPart hitTest(const SceneStore& scene,
                      const ViewportCamera& cam,
                      u32 viewW,
                      u32 viewH,
                      f32 uiScale,
                      f32 mouseX,
                      f32 mouseY);

    // Begins a transform/pivot gesture if cursor hits a handle. Returns true if gizmo captured the drag.
    bool beginDrag(SceneStore& scene,
                   const ViewportCamera& cam,
                   u32 viewW,
                   u32 viewH,
                   f32 uiScale,
                   f32 mouseX,
                   f32 mouseY);

    // Updates active transform/pivot drag in exact Float64.
    void updateDrag(SceneStore& scene,
                    const ViewportCamera& cam,
                    u32 viewW,
                    u32 viewH,
                    f32 mouseX,
                    f32 mouseY,
                    bool quantize = false);

    // Commits completed gesture into Undo history via CommandBus (no-op if unchanged).
    void endDrag(SceneStore& scene, CommandBus& bus);

    // Cancels active gesture and restores exact pre-drag Float64 frames with zero Undo entry.
    void cancelDrag(SceneStore& scene);

    // Builds crisp HiDPI screen-space vector draw list for the active selection.
    void buildDrawList(const SceneStore& scene,
                       const ViewportCamera& cam,
                       u32 viewW,
                       u32 viewH,
                       f32 uiScale,
                       GizmoDrawList& outList) const;

private:
    struct DragSnapshot {
        EntityId id;
        Mat4d    parentWorldInv = Mat4d::identity();
        Mat4d    beforeWorld    = Mat4d::identity();
        Mat4d    beforeLocal    = Mat4d::identity();
        Mat4d    beforePivot    = Mat4d::identity();
    };

    std::array<f64, 3> computeReflectionSigns(Vec3d pivotWorld, const Mat4d& basis, const ViewportCamera& cam) const;
    static bool intersectRayPlane(Vec3d rayOrigin, Vec3d rayDir, Vec3d planePt, Vec3d planeNormal, Vec3d& outHit);
    static f64  closestParamOnAxis(Vec3d rayOrigin, Vec3d rayDir, Vec3d axisOrigin, Vec3d axisDir);

    CoordSpace coordSpace_  = CoordSpace::World;
    bool       pivotEdit_   = false;
    bool       dragging_    = false;
    GizmoPart  hoveredPart_ = GizmoPart::None;
    GizmoPart  activePart_  = GizmoPart::None;

    // Frozen gesture-start state
    Vec3d              startPivotWorld_{};
    Mat4d              startBasis_ = Mat4d::identity();
    std::array<f64, 3> frozenSigns_{1.0, 1.0, 1.0};
    Vec3d              startPlaneHit_{};
    f64                startAxisParam_ = 0.0;
    f64                startAngleRad_  = 0.0;
    f32                startMouseX_    = 0.0f;
    f32                startMouseY_    = 0.0f;
    f64                startWorldSize_ = 1.0;
    bool               moved_          = false;

    std::vector<DragSnapshot> snapshots_;
};

} // namespace frame::editor
