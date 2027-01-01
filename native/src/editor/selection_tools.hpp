#pragma once

#include "core/pure_math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/spline_line_cut.hpp"
#include "geometry/spline_edit.hpp"
#include "geometry/mesh_edit.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"

#include <span>
#include <vector>

namespace frame::editor {

bool morphTopologyLocked(const SceneStore& scene, EntityId id);

// A desktop selection belongs to the host. Store only authoring indices
// and resolve the new owner handle after the scene restores its GUID.
struct SplineSelectionState {
    spline_edit::SplineSelection& controls;
    EntityId& owner;
    std::vector<u32>& cells;
    mesh_edit::EditMode& mode;
    mesh_edit::ComponentSelection& mirror;
    bool& dirty;

    void updateFaces(const SceneStore& scene, EntityId surface) const;
    HistoryCustomOp transition(SceneStore& scene, EntityId source, EntityId surface,
                               spline_edit::SplineSelection after, bool removeOwner = false) const;
    bool click(SceneStore& scene, EntityId source, EntityId surface, const spline_edit::SplinePickHit& hit,
               bool ctrl, bool shift, std::string& message) const;
    bool erase(SceneStore& scene, EntityId source, EntityId surface, std::string& message) const;
};

// Screen coordinates use the same active pane and Float64 camera as view.project.
bool cutSplineInView(const SceneStore& scene, EntityId id, std::span<const CanonicalMesh> meshes,
                     const ViewportCamera& camera, u32 width, u32 height, bool testDepth,
                     spline_line_cut::Options options, spline_line_cut::Result& result, std::string& error);
void commitSplineCut(SceneStore& scene, EntityId id, spline_line_cut::Result& cut, HistoryCustomOp selection);

struct RayPickHit {
    EntityId                 id;
    f64                      distance = 0.0;
    ActiveSymmetryOccurrence symOcc{};
};

// Front to back, with exact triangle tests when the matching mesh is available.
std::vector<RayPickHit> rayPickAllEntities(const SceneStore& scene,
                                           std::span<const CanonicalMesh> meshes,
                                           Vec3d rayOriginWorld,
                                           Vec3d rayDirWorld,
                                           u32 maxResults = kInvalidU32);

// Stateful click-stacking picker: clicking repeatedly at the same screen spot (<= 8 px) cycles through
// overlapping / transparent / occluded objects (and distinct Symmetry occurrences) along the camera ray.
class ClickStackPicker {
public:
    EntityId resolveClick(const SceneStore& scene,
                          std::span<const CanonicalMesh> meshes,
                          const ViewportCamera& cam,
                          u32 viewW,
                          u32 viewH,
                          f32 mouseX,
                          f32 mouseY,
                          EntityId gpuFrontHit,
                          ActiveSymmetryOccurrence gpuFrontSymOcc = {},
                          ActiveSymmetryOccurrence* outSymOcc = nullptr,
                          bool allowCycle = true);

    void reset() {
        std::vector<StackEntry>{}.swap(stack_);
        stackIndex_ = 0;
        hasLastClick_ = false;
        lastSelection_.clear();
        lastReturned_ = {};
    }

private:
    using StackEntry = RayPickHit;

    bool                    hasLastClick_      = false;
    f32                     lastX_             = 0.0f;
    f32                     lastY_             = 0.0f;
    CameraPoseSnapshot      lastCamPose_{};
    Vec3d                   lastCamEye_{};
    f32                     lastCamFovY_       = 0.0f;
    u32                     lastViewW_         = 0;
    u32                     lastViewH_         = 0;
    u64                     lastStructureRev_  = 0;
    u64                     lastTransformRev_  = 0;
    u64                     lastVisibilityRev_ = 0;
    u64                     lastMaterialRev_   = 0;
    u64                     lastDocumentGen_   = 0;
    std::vector<EntityId>   lastSelection_;
    StackEntry              lastReturned_{};
    std::vector<StackEntry> stack_;
    size_t                  stackIndex_        = 0;
};

using frame::parseFiniteExpression;

} // namespace frame::editor
