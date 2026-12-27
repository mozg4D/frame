#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/spline_line_cut.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"

#include <span>
#include <string_view>
#include <vector>

namespace frame::editor {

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

// Finds all visible entities intersected by a world ray sorted front-to-back (exact ray-triangle when mesh is provided,
// broad-phased by Float64 world bounding spheres so even 500k scenes complete in <1 ms).
std::vector<RayPickHit> rayPickAllEntities(const SceneStore& scene,
                                           std::span<const CanonicalMesh> meshes,
                                           Vec3d rayOriginWorld,
                                           Vec3d rayDirWorld,
                                           u32 maxResults = 32);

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
        stack_.clear();
        stackIndex_ = 0;
        hasLastClick_ = false;
        lastSelection_.clear();
        lastReturned_ = {};
    }

private:
    struct StackEntry {
        EntityId                 id = EntityId::invalid();
        ActiveSymmetryOccurrence symOcc{};
    };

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
    u64                     lastDocumentGen_   = 0;
    std::vector<EntityId>   lastSelection_;
    StackEntry              lastReturned_{};
    std::vector<StackEntry> stack_;
    size_t                  stackIndex_        = 0;
};

// Bounded finite arithmetic expression parser (supports +, -, *, /, parentheses, unary +/-, decimal comma, Unicode minus).
// Returns false on invalid/incomplete/non-finite input without mutating outValue.
bool parseFiniteExpression(std::string_view input, f64& outValue);

} // namespace frame::editor
