#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "editor/command_bus.hpp"
#include "editor/transform_gizmo.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/mesh_edit.hpp"
#include "geometry/uv_tools.hpp"
#include "gpu/dx12_context.hpp"
#include "gpu/streamline_bridge.hpp"
#include "gpu/win32_window.hpp"
#include "render/dxr_pathtracer.hpp"
#include "render/material_system.hpp"
#include "render/visbuf_renderer.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"
#include "ui/ui_renderer.hpp"
#include "ui/yoga_ui.hpp"

#include <array>
#include <string>
#include <unordered_set>
#include <vector>

namespace frame::ui {

enum class DisplayUnit : u8 {
    Meters      = 0, // x1.0    "m"
    Centimeters = 1, // x100.0  "cm"
    Millimeters = 2, // x1000.0 "mm"
};

inline f64 displayUnitScale(DisplayUnit u) {
    switch (u) {
    case DisplayUnit::Millimeters: return 1000.0;
    case DisplayUnit::Centimeters: return 100.0;
    case DisplayUnit::Meters:
    default:                       return 1.0;
    }
}

inline const char* displayUnitSuffix(DisplayUnit u) {
    switch (u) {
    case DisplayUnit::Millimeters: return "mm";
    case DisplayUnit::Centimeters: return "cm";
    case DisplayUnit::Meters:
    default:                       return "m";
    }
}

// High-level actions emitted by EditorUi to the application host (main.cpp)
enum class EditorHostEvent : u32 {
    None = 0,
    NewScene,
    OpenScene,
    MergeScene,
    SaveHash,
    ExportScene,
    Undo,
    Redo,
    CreateCube,
    CreateSphere,
    CreateCylinder,
    CreateTube,
    CreateCapsule,
    CreateCone,
    CreateTorus,
    CreatePlane,
    CreateSplinePatch,
    CreatePolyhedron,
    CreatePulley,
    CreateFileInstance,
    ToggleIsolate,
    ToggleSplineDraw,
    ToggleSplineLineCut,
    ConvertToSplinePatch,
    LoadMaterialMap,
    LoadEnvironmentHdri,
    CycleEnvironmentMode,
    LinkExternalInstanceFile,
    ReloadExternalInstances,
    ApplyMeshCreaseAngle,
    ApplySoftSelRadius,
    UvMeshEdited,
    SetModeSolid,
    SetModeWire,
    SetModeSolidIsoparms,
    SetModeWireframeOnly,
    SetModeIsoparmsOnly,
    SetModeMeshlets,
    SetModeMotion,
    SetModeCurvature,
    SetModeRender,
    SetModeRenderWire,
    SetModeRenderIsoparms,
    SetModeOff,
    CycleSurfaceMode,
    CycleLinesMode,
    CycleDlssMode,
    ToggleReflex,
    ToggleCoordSpace,
    TogglePivotEdit,
    ToggleQuantize,
    ToggleSnap,
    ToggleMarqueeMode,
    ToggleQuadView,
    CycleActiveViewKind,
    SetEditModeObject,
    SetEditModeVertex,
    SetEditModeEdge,
    SetEditModePolygon,
    ComponentExtrude,
    ComponentDelete,
    MeshCloseHole,
    MeshBridge,
    MeshSelectLoop,
    MeshSelectIsland,
    ToggleSoftSelection,
    ToggleMeshLineCut,
    MeshAssignFaceMaterial,
    ConnectOrMakeEditable,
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
    GroupSelected,
    UngroupSelected,
    DuplicateSelected,
    CreateInstance,
    CreateSymmetry,
    CreateCloner,
    CreateLight,
    CreateTarget,
    CreateCamera,
    CreateUnite,
    CreateBolt,
    CreateNut,
    CreateWasher,
    CreateGear,
    CreateTextSpline,
    CreatePlant,
    CreateStockCar,
    CreateStockHuman,
    RescaleUp,
    RescaleDown,
    AutoPivot,
    CreateSplineCircle,
    CreateSplineSquare,
    CreateSplineHelix,
    CreateExtrude,
    CreateLathe,
    CreateSweep,
    CreateBoolean,
    SplineToggleSmooth,
    SplineSubdivideSeg,
    SplineExtrudeSeg,
    SplineDeleteSel,
    SplineOutline,
    SplineBevel,
    SplineToggleBorder,
    SplineEqualHandles,
    SplineHardHandles,
    MeshRetopoQem,
    MeshIsotropicRemesh,
    MeshSubdivide,
    MeshTaubinSmooth,
    MeshSlicePlane,
    MorphAddTag,
    MorphCapturePose,
    CameraToggleLookThrough,
    CameraRenderPng,
    LoadMaterialTexture,
    UvSmartUnwrap,
    UvProjectBox,
    UvProjectPlanar,
    UvProjectCylindrical,
    UvProjectSpherical,
    AnimSetKey,
    AnimDeleteKey,
    AnimTogglePlay,
    AnimToggleLoop,
    AnimPrevKey,
    AnimNextKey,
};

struct ViewportPaneOverlay {
    Vec4f    rectPx{}; // x0, y0, x1, y1 in physical pixels
    ViewKind kind   = ViewKind::Perspective;
    bool     active = false;
};

struct EditorUiState {
    render::ShadingMode        shadingMode     = render::ShadingMode::SolidWire;
    mesh_edit::EditMode        editMode        = mesh_edit::EditMode::Object;
    ViewKind                   activeViewKind  = ViewKind::Perspective;
    bool                       quadView        = false;
    u32                        activePaneIdx   = 0;
    std::array<ViewportPaneOverlay, 4> panes{};
    Vec4f                      activePaneClipPx{};
    bool                       enableHiZ       = true;
    bool                       enableAutoLod   = false;
    bool                       marqueeMode     = false;
    bool                       vsync           = true;
    bool                       hasDetached       = false;
    bool                       softSelection       = false;
    f32                        softSelRadius       = 0.5f;
    bool                       meshLineCutActive   = false;
    bool                       splineDrawActive    = false;
    bool                       splineLineCutActive = false;
    bool                       isolated            = false;
    u32                        envMode             = 0;
    bool                       lookThroughCamera   = false;
    f32                        selectedCreaseDeg   = 44.0f;
    u32                        selectedCompCnt   = 0;
    f32                        smoothedFps     = 60.0f;
    f32                        osDpiScale      = 1.0f;
    f32                        effUiScale      = 1.0f;
    render::PathTracerDenoiser ptDenoiser      = render::PathTracerDenoiser::AutoDlssRR;
    gpu::DlssQuality           dlssQuality     = gpu::DlssQuality::Quality;
    u32                        reflexMode      = 1u;
    render::PathTracerStatus   ptStatus{};
    gpu::StreamlineCaps        slCaps{};
    std::string                statusText;
};

// Full Frame Desktop Native Editor UI powered by Meta Yoga v3.2.1 + DirectWrite + Batched SDF Shader:
// - Top Toolbar (New/Open/Merge/Save/Export, Undo/Redo, Primitives, Edit Modes, Quad/View, Shading, Q/S/Pivot/Marquee)
// - Hierarchical Virtualized Objects Browser (tree expand/collapse, kind badges, Enable square, Eye, 500k O(1) fast path!)
// - Attributes / Coordinate Manager (Display Units m/cm/mm, Rescale x10//10, AutoPivot, exact Float64 Pos/Rot/Scl)
// - Dynamic Generator & Light Inspector (Symmetry / Cloner / Instance / Light + Make Editable)
// - Live Undo-aware Material Inspector & Bottom Materials Shelf (with bindless texture swatches!)
// - Compact GPU Pass Profiler Telemetry
class EditorUi {
public:
    void resetForNewScene();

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
                                  const editor::GizmoDrawList& componentOverlay,
                                  bool showMarqueeRect,
                                  Vec4f marqueeRectPx,
                                  std::span<CanonicalMesh> meshes = {},
                                  const mesh_edit::ComponentSelection* compSel = nullptr);

    bool isEditingText() const {
        return editFieldId_ != 0 || editingDoc_ || textEditMode_ != TextEditMode::None;
    }
    bool isScrubbing() const { return scrubFieldId_ != 0; }
    bool wantsMouse(const YogaUiContext& yoga) const {
        return yoga.wantsMouse() || scrubFieldId_ != 0 || scrollbarDragging_ ||
               timelineDragging_ || uvPanning_ || uvDraggingIsland_ || browserDragging_;
    }

    void toggleTimeline() { showTimeline_ = !showTimeline_; }
    void toggleUvViewer() { showUvViewer_ = !showUvViewer_; }
    void toggleDoc()      { showDoc_ = !showDoc_; if (!showDoc_) editingDoc_ = false; }
    void toggleCreateDrawer() { showCreateDrawer_ = !showCreateDrawer_; }
    void beginRenameSelectedEntity(const SceneStore& scene);
    bool isTimelineVisible() const { return showTimeline_; }
    bool isUvViewerVisible() const { return showUvViewer_; }
    bool isDocVisible() const { return showDoc_; }

    u32         activeMaterialIndex() const { return activeMaterial_; }
    void        setActiveMaterialIndex(u32 idx) { activeMaterial_ = idx; }
    u32         activeMapSlot() const { return activeMapSlot_; }
    f32         pendingCreaseDeg() const { return pendingCreaseDeg_; }
    f32         pendingSoftSelRadius() const { return pendingSoftSelRadius_; }
    u32         lastUvEditedMeshIndex() const { return lastUvEditedMeshIdx_; }
    bool        takeUvBeforeSnapshot(CanonicalMesh& outBefore);
    DisplayUnit displayUnit() const { return displayUnit_; }
    void        cycleDisplayUnit();

    void scrollToSelected(const SceneStore& scene);

private:
    enum class TextEditMode : u8 {
        None = 0,
        BrowserSearch,
        RenameEntity,
        RenameMaterial,
        ParamSplineText,
    };

    enum NumericFieldId : u32 {
        kNumNone       = 0,
        kPosX          = 1, kPosY = 2, kPosZ = 3,
        kRotX          = 4, kRotY = 5, kRotZ = 6,
        kSclX          = 7, kSclY = 8, kSclZ = 9,
        kMatHue        = 10, kMatSat = 11, kMatLit = 12,
        kMatRough      = 13, kMatMetal = 14, kMatOpac = 15,
        kMatIor        = 16, kMatSss = 17,
        kMatEmm        = 18, kMatBump = 19, kMatSssRad = 20,
        kMatAoStr      = 21, kMatAlphaCut = 22, kMatHtBump = 23,
        kLightInt      = 24, kLightRad = 25,
        kLightColR     = 26, kLightColG = 27, kLightColB = 28,
        kClnSpace      = 29, kClnSpaceY = 30, kClnSpaceZ = 31,
        kClnCountY     = 32, kClnCountZ = 33,
        kClnRandPos    = 34, kClnRandAng = 35, kClnRandScl = 36, kClnSeed = 37,
        kExtDepth      = 38, kExtBevel = 39,
        kLatAngle      = 40,
        kSwpTwist      = 41, kSwpScale = 42,
        kUniteSmooth   = 43,
        kPlantGrowth   = 44, kPlantDensity = 45,
        kMorphWeight   = 46,
        kCurvAngle     = 47,
        kCamFov        = 48, kCamResX = 49, kCamResY = 50, kCamSamples = 51,
        kParamDim1     = 52, kParamDim2 = 53, kParamDim3 = 54,
        kMeshCreaseDeg = 55,
        kSoftSelRadius = 56,
    };

    static bool isMaterialField(u32 fid) { return fid >= kMatHue && fid <= kMatHtBump; }

    struct BrowserRow {
        u32  denseSlot   = 0;
        u16  indent      = 0;
        bool hasChildren = false;
        bool expanded    = true;
    };

    void ensureTreeCache(const SceneStore& scene);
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
                            f64 newValue,
                            bool recordUndo);

    EditorHostEvent applyLightOrGenField(SceneStore& scene, u32 fieldId, f64 newValue, bool recordUndo);

    f64 getCurrentNumericValue(const SceneStore& scene,
                               editor::CoordSpace space,
                               bool pivotEdit,
                               u32 fieldId,
                               const EditorUiState& state) const;

    static void emitDrawList(UiRenderer& uiRenderer, const editor::GizmoDrawList& dl, Vec4f clipPx);

    // Virtualized Hierarchical Objects Browser state
    f64                     browserScrollRows_  = 0.0;
    u32                     browserVisibleRows_ = 22;
    bool                    scrollbarDragging_  = false;
    bool                    timelineDragging_   = false;
    bool                    showBrowser_        = true;
    bool                    showInspector_      = true;
    bool                    showTimeline_       = false;
    bool                    showCurves_         = false;
    bool                    showUvViewer_       = false;
    bool                    showDoc_            = false;
    bool                    showCreateDrawer_   = false;
    bool                    showMatAdvanced_    = false;
    bool                    editingDoc_         = false;
    bool                    flatFastPath_       = false;
    u64                     cachedTreeRev_      = 0;
    bool                    treeDirty_          = true;
    std::string             browserFilter_;
    std::vector<BrowserRow> treeRows_;
    std::unordered_set<u32> collapsedEntityRaw_;

    // Objects Browser drag-and-drop reparenting state
    bool     browserDragging_    = false;
    EntityId browserDragEntity_  = EntityId::invalid();
    f32      browserDragStartX_  = 0.0f;
    f32      browserDragStartY_  = 0.0f;
    u32      browserDropRowOff_  = kInvalidU32;
    bool     browserDropToRoot_  = false;
    Vec4f    lastBrowserHdrRect_{};
    std::vector<std::pair<u32, Vec4f>> lastVisibleRowRects_; // (rowOff, rectPx)

    // Inline text editing state (Search, Entity Rename, Material Rename, Param Text)
    TextEditMode textEditMode_   = TextEditMode::None;
    EntityId     textEditEntity_ = EntityId::invalid();
    std::string  textEditBuffer_;

    // Display units (labels/input conversion only)
    DisplayUnit displayUnit_ = DisplayUnit::Meters;

    // Materials Shelf & 8-Map Editor state
    u32 activeMaterial_ = 0;
    u32 activeMapSlot_  = 0; // 0..7 (kMapColor..kMapAo)
    u32 matShelfOffset_ = 0;

    // Interactive UV Editor state (Pan/Zoom/Fit + Island select/drag!)
    Vec2f            uvPan_{0.0f, 0.0f};
    f32              uvZoom_            = 1.0f;
    u32              uvSelectedIsland_  = kInvalidU32;
    u32              uvSelectedMeshIdx_ = kInvalidU32;
    bool             uvPanning_         = false;
    bool             uvDraggingIsland_  = false;
    Vec2f            uvDragStartUv_{};
    std::vector<u32> uvDragVerts_;
    std::vector<Vec2f> uvDragBeforeUvs_;
    CanonicalMesh    uvBeforeMeshSnapshot_{};
    bool             hasUvBeforeSnapshot_ = false;
    u32              lastUvEditedMeshIdx_ = kInvalidU32;
    Vec4f            lastUvCanvasRect_{};

    // Pending mesh/soft-selection numeric edits communicated to host
    f32 pendingCreaseDeg_     = 44.0f;
    f32 pendingSoftSelRadius_ = 0.5f;

    // Numeric text editing state
    u32         editFieldId_ = kNumNone;
    std::string editBuffer_;

    // Continuous label scrub state (1 Undo transaction on release, Escape reverts!)
    u32            scrubFieldId_      = kNumNone;
    f32            scrubStartMouseX_  = 0.0f;
    f64            scrubStartValue_   = 0.0;
    EntityId       scrubEntity_       = EntityId::invalid();
    Mat4d          scrubBeforeLocal_  = Mat4d::identity();
    Mat4d          scrubBeforePivot_  = Mat4d::identity();
    bool           scrubAffectsPivot_ = false;
    bool           scrubMutated_      = false;
    MaterialRecord scrubBeforeMat_{};

    // Cached layout rects for wheel/scrollbar/timeline hit checks
    Vec4f lastBrowserListRect_{};
    Vec4f lastScrollbarRect_{};
    Vec4f lastMatShelfRect_{};
    Vec4f lastTimelineTrackRect_{};
};

} // namespace frame::ui
