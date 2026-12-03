#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "editor/command_bus.hpp"
#include "editor/transform_gizmo.hpp"
#include "gpu/dx12_context.hpp"
#include "gpu/streamline_bridge.hpp"
#include "gpu/win32_window.hpp"
#include "render/dxr_pathtracer.hpp"
#include "render/material_system.hpp"
#include "render/visbuf_renderer.hpp"
#include "scene/scene_store.hpp"
#include "ui/ui_renderer.hpp"
#include "ui/yoga_ui.hpp"

#include <string>

namespace frame::ui {

// High-level actions emitted by EditorUi to the application host (main.cpp)
enum class EditorHostEvent : u32 {
    None = 0,
    OpenHash,
    SaveHash,
    Undo,
    Redo,
    CreateBox,
    CreateSphere,
    CreateSplinePatch,
    SetModeSolid,
    SetModeWire,
    SetModeMeshlets,
    SetModeMotion,
    SetModeCurvature,
    SetModeRender,
    SetModeRenderWire,
    CycleDlssMode,
    ToggleReflex,
    ToggleCoordSpace,
    TogglePivotEdit,
    ToggleMarqueeMode,
    ToggleHiZ,
    ToggleAutoLod,
    Populate10k,
    Populate100k,
    Populate500k,
    UiScaleDown,
    UiScaleUp,
    ToggleDetachedView,
    ToggleVsync,
    FrameSelected,
    DeleteSelected,
};

struct EditorUiState {
    render::ShadingMode        shadingMode   = render::ShadingMode::SolidWire;
    bool                       enableHiZ     = true;
    bool                       enableAutoLod = false;
    bool                       marqueeMode   = false;
    bool                       vsync         = true;
    bool                       hasDetached   = false;
    f32                        smoothedFps   = 60.0f;
    f32                        osDpiScale    = 1.0f;
    f32                        effUiScale    = 1.0f;
    render::PathTracerDenoiser ptDenoiser    = render::PathTracerDenoiser::AutoDlssRR;
    gpu::DlssQuality           dlssQuality   = gpu::DlssQuality::Quality;
    u32                        reflexMode    = 1u;
    render::PathTracerStatus   ptStatus{};
    gpu::StreamlineCaps        slCaps{};
    std::string                statusText;
};

// Full Frame Desktop Native Editor UI powered by Meta Yoga v3.2.1 + DirectWrite + Batched SDF Shader:
// - Top Toolbar (File Open/Save, Undo/Redo, Primitives, Shading, Gizmo/Marquee tools)
// - Virtualized Objects Browser (renders only visible ~28 rows even for 500,000 objects!)
// - Attributes / Coordinate Manager (exact Float64 Position/Rotation/Scale with text expression editing + live scrub)
// - Live Material Inspector & Bottom Materials Shelf (with bindless texture swatches!)
// - Compact GPU Pass Profiler Telemetry
class EditorUi {
public:
    void resetForNewScene();

    // Builds the full Yoga layout, handles panel scrolling, numeric text editing & label scrubs,
    // emits viewport overlays (3D Gizmo + Marquee box) + all UI panels in one UiRenderer batch,
    // and returns any host-level toolbar/shortcut event.
    EditorHostEvent updateAndEmit(UiRenderer& uiRenderer,
                                  YogaUiContext& yoga,
                                  const gpu::WindowInputState& input,
                                  u32 viewW,
                                  u32 viewH,
                                  SceneStore& scene,
                                  editor::CommandBus& bus,
                                  editor::TransformGizmo& gizmo,
                                  const render::MaterialSystem& matSys,
                                  const render::CullStats& cullStats,
                                  const gpu::GpuProfiler& profiler,
                                  const std::string& adapterName,
                                  const EditorUiState& state,
                                  const editor::GizmoDrawList& gizmoDrawList,
                                  bool showMarqueeRect,
                                  Vec4f marqueeRectPx);

    bool isEditingText() const { return editFieldId_ != 0; }
    bool isScrubbing() const { return scrubFieldId_ != 0; }
    bool wantsMouse(const YogaUiContext& yoga) const {
        return yoga.wantsMouse() || scrubFieldId_ != 0 || scrollbarDragging_;
    }

    u32  activeMaterialIndex() const { return activeMaterial_; }
    void setActiveMaterialIndex(u32 idx) { activeMaterial_ = idx; }

    // Scroll Objects Browser to bring currently selected entity into view
    void scrollToSelected(const SceneStore& scene);

private:
    enum NumericFieldId : u32 {
        kNumNone  = 0,
        kPosX     = 1, kPosY = 2, kPosZ = 3,
        kRotX     = 4, kRotY = 5, kRotZ = 6,
        kSclX     = 7, kSclY = 8, kSclZ = 9,
        kMatHue   = 10, kMatSat = 11, kMatLit = 12,
        kMatRough = 13, kMatMetal = 14, kMatOpac = 15,
        kMatIor   = 16, kMatSss = 17,
    };

    void readSelectedCoords(const SceneStore& scene,
                            editor::CoordSpace space,
                            bool pivotEdit,
                            Vec3d& outPos,
                            Vec3d& outRotDeg,
                            Vec3d& outScale) const;

    void applyCoordField(SceneStore& scene,
                         editor::CommandBus& bus,
                         editor::CoordSpace space,
                         bool pivotEdit,
                         u32 fieldId,
                         f64 newValue,
                         bool recordUndo);

    void applyMaterialField(SceneStore& scene,
                            editor::CommandBus& bus,
                            u32 fieldId,
                            f64 newValue);

    f64 getCurrentNumericValue(const SceneStore& scene,
                               editor::CoordSpace space,
                               bool pivotEdit,
                               u32 fieldId) const;

    static void emitGizmoOverlay(UiRenderer& uiRenderer, const editor::GizmoDrawList& dl, Vec4f clipPx);

    // Virtualized Objects Browser state
    f64  browserScrollRows_ = 0.0;
    u32  browserVisibleRows_ = 24;
    bool scrollbarDragging_ = false;
    bool showBrowser_       = true;
    bool showInspector_     = true;

    // Materials Shelf state
    u32  activeMaterial_    = 0;
    u32  matShelfOffset_    = 0;

    // Numeric text editing state
    u32         editFieldId_ = kNumNone;
    std::string editBuffer_;

    // Continuous label scrub state (1 Undo transaction on release, Escape reverts!)
    u32      scrubFieldId_      = kNumNone;
    f32      scrubStartMouseX_  = 0.0f;
    f64      scrubStartValue_   = 0.0;
    EntityId scrubEntity_       = EntityId::invalid();
    Mat4d    scrubBeforeLocal_  = Mat4d::identity();
    Mat4d    scrubBeforePivot_  = Mat4d::identity();
    bool     scrubAffectsPivot_ = false;
    bool     scrubMutated_      = false;
    MaterialRecord scrubBeforeMat_{};

    // Cached layout node indices from previous frame for wheel/scrollbar hit checks
    Vec4f lastBrowserListRect_{};
    Vec4f lastScrollbarRect_{};
    Vec4f lastMatShelfRect_{};
};

} // namespace frame::ui
