#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "editor/command_bus.hpp"
#include "editor/transform_gizmo.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/mesh_edit.hpp"
#include "geometry/spline_edit.hpp"
#include "geometry/uv_tools.hpp"
#include "gpu/dx12_context.hpp"
#include "gpu/streamline_bridge.hpp"
#include "gpu/win32_window.hpp"
#include "render/dxr_pathtracer.hpp"
#include "render/material_system.hpp"
#include "render/visbuf_renderer.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"
#include "ui/svg_icons.hpp"
#include "ui/ui_renderer.hpp"
#include "ui/yoga_ui.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <functional>
#include <limits>
#include <string>
#include <unordered_set>
#include <vector>

namespace frame::ui {

// Exact 7 HTML Frame Display Units (index.html line 21900: ['nm','µm','mm','cm','dm','m','km'])
// SceneStore internal coordinates are in meters (1.0 = 1 m = 1000 mm).
enum class DisplayUnit : u8 {
    Nanometers  = 0, // x1e9
    Micrometers = 1, // x1e6
    Millimeters = 2, // x1000 (default in Frame HTML!)
    Centimeters = 3, // x100
    Decimeters  = 4, // x10
    Meters      = 5, // x1
    Kilometers  = 6, // x0.001
};

inline f64 displayUnitScale(DisplayUnit u) {
    switch (u) {
    case DisplayUnit::Nanometers:  return 1.0e9;
    case DisplayUnit::Micrometers: return 1.0e6;
    case DisplayUnit::Millimeters: return 1000.0;
    case DisplayUnit::Centimeters: return 100.0;
    case DisplayUnit::Decimeters:  return 10.0;
    case DisplayUnit::Meters:      return 1.0;
    case DisplayUnit::Kilometers:  return 0.001;
    }
    return 1000.0;
}

inline const char* displayUnitSuffix(DisplayUnit u) {
    switch (u) {
    case DisplayUnit::Nanometers:  return "nm";
    case DisplayUnit::Micrometers: return "\xC2\xB5m"; // µm
    case DisplayUnit::Millimeters: return "mm";
    case DisplayUnit::Centimeters: return "cm";
    case DisplayUnit::Decimeters:  return "dm";
    case DisplayUnit::Meters:      return "m";
    case DisplayUnit::Kilometers:  return "km";
    }
    return "mm";
}

// High-level actions emitted by EditorUi to the application host (main.cpp)
enum class EditorHostEvent : u32 {
    None = 0,
    NewScene,
    OpenScene,
    MergeScene,
    SaveHash,
    SaveHashAs,
    SaveIncremental,
    ExportScene,
    ExportStl,
    ExportGlb,
    ExportObj,
    ExportPly,
    ExportVtk,
    Export3mf,
    ExportSvg,
    ExportDxf,
    ExportStep,
    ExportGltf,
    ExportHtml,
    ExportExe,
    OpenRecentFile,
    ShareScene,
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
    QuadPatchAttachToggle,
    ApplyQuadPatchAtViewport,
    LoadMaterialMap,
    ApplyLibraryTexture,
    AssignMaterialAtViewport,
    AssignTextureAtViewport,
    ApplyCurvatureAtViewport,
    LoadEnvironmentHdri,
    CycleEnvironmentMode,
    LinkExternalInstanceFile,
    ReloadExternalInstances,
    ApplyMeshCreaseAngle,
    ApplySoftSelRadius,
    UvMeshEdited,
    ClearEntityUvTag,
    ApplyComponentCoordDelta,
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
    MeshInvertSelection,
    ToggleSoftSelection,
    ToggleMeshLineCut,
    ToggleMeshLineCutVisibleOnly,
    MeshAssignFaceMaterial,
    SelectMaterialMaskPolygons,
    ConnectOrMakeEditable,
    ToggleHiZ,
    ToggleAutoLod,
    Populate10k,
    Populate100k,
    Populate500k,
    UiScaleDown,
    UiScaleUp,
    ToggleDetachedView,
    OpenDetachedPane,
    ToggleVsync,
    FrameSelected,
    DeleteSelected,
    GroupSelected,
    UngroupSelected,
    SelectChildren,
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
    ReloadStockAsset,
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
    MorphUpdateActivePose,
    PhysicsPinSelectedVerts,
    PhysicsUnpinSelectedVerts,
    PhysicsBindCollider,
    CurvatureAttachToggle,
    CameraToggleLookThrough,
    CameraExportViewPng,
    CameraCancelExport,
    CameraRenderPng,
    CameraRenderVideo,
    LoadMaterialTexture,
    ImportCustomTexture,
    UvSmartUnwrap,
    UvProjectBox,
    UvProjectPlanar,
    UvProjectCylindrical,
    UvProjectSpherical,
    UvExportTemplatePng,
    UvProjectionEdited,
    AnimSetKey,
    AnimDeleteKey,
    AnimRemoveTracks,
    AnimTogglePlay,
    AnimToggleLoop,
    AnimPrevKey,
    AnimNextKey,
    DetachDoc,
    DetachUvViewer,
    DetachSceneControl,
    DetachHelp,
    ToggleUvWindow,
    ToggleUvProjectionMode,
    DropOpenFiles,
    DropMergeFiles,
};

enum class StandaloneToolKind : u8 {
    Doc          = 0,
    UvEditor     = 1,
    SceneControl = 2,
    Help         = 3,
};

struct ViewportPaneOverlay {
    Vec4f    rectPx{}; // x0, y0, x1, y1 in physical pixels
    ViewKind kind   = ViewKind::Perspective;
    bool     active = false;
};

struct EditorUiState {
    render::ShadingMode        shadingMode     = render::ShadingMode::SolidIsoparms;
    mesh_edit::EditMode        editMode        = mesh_edit::EditMode::Object;
    ViewKind                   activeViewKind  = ViewKind::Perspective;
    bool                       quadView        = false;
    u32                        activePaneIdx   = 0;
    std::array<ViewportPaneOverlay, 4> panes{};
    Vec4f                      activePaneClipPx{};
    editor::GizmoDrawList      boundsFlashOverlay{};
    bool                       hasPassiveVertexPreview    = false;
    Vec2f                      passiveVertexPreviewPx{};
    Vec4f                      passiveVertexPreviewClipPx{};
    bool                       enableHiZ       = true;
    bool                       enableAutoLod   = false;
    bool                       marqueeMode     = false;
    bool                       vsync           = true;
    bool                       hasDetached     = false;
    bool                       uvWindowOpen    = false;
    bool                       sceneControlWindowOpen = false;
    bool                       docWindowOpen   = false;
    bool                       uvProjectionMode = false;
    EntityId                   uvProjectionTarget = EntityId::invalid();
    const spline_edit::SplineSelection* splineSel = nullptr;
    const std::vector<u32>*             selectedPatchCells = nullptr;
    EntityId                   activeCameraEntity = EntityId::invalid();
    bool                       exportActive       = false;
    u8                         exportKind         = 0u; // 0=none, 1=view, 2=image, 3=video
    u32                        exportPct          = 0u;
    bool                       softSelection       = false;
    f32                        softSelRadius       = 0.1f;
    bool                       meshLineCutActive      = false;
    bool                       meshLineCutVisibleOnly = true;
    bool                       meshBridgeActive       = false;
    bool                       meshCloseHoleActive    = false;
    bool                       meshLoopSelectActive   = false;
    bool                       splineDrawActive    = false;
    bool                       splineLineCutActive = false;
    bool                       isolated            = false;
    u32                        envMode             = 0;
    bool                       lookThroughCamera   = false;
    f64                        selectedCreaseDeg   = 44.0;
    bool                       selectedCreaseMixed = false;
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
    bool                       shaderPrecompileActive = false;
    u32                        shaderPrecompilePct    = 0u;
    std::filesystem::path      texturesRootDir; // Path to repo textures/ folder for built-in 32 textures
};

enum class PanelTab : u8 {
    Attributes = 0,
    Objects    = 1,
    MatEditor  = 2,
    Materials  = 3,
    Textures   = 4,
    Plugins    = 5,
};

// Exact HTML-parity Frame Desktop Native Editor UI powered by Meta Yoga v3.2.1 + DirectWrite + Direct2D SVG Atlas:
// - Right 256dip #panel (#101010):
//   - #filebar (8x32 SVG icons: New, Open+menu, Save+formats menu, Download, Share, Control, Doc, Fold/Unfold)
//   - #obWrap (Virtualized Objects Browser, 17px rows, frameObjectPalette colors, tags, Show/Enable paint, DnD, F2 rename)
//   - #tabstrip (Resizable divider + 7 icon tabs: Attributes, Objects, Material Editor, Materials, Textures, Plugins, Shaders + Add/Clean)
//   - #panels (Active tab panel)
//   - #modelbar (Instance, Boolean, Unite, Symmetry, Cloner, Camera/Target menu, Infinite Light, Solo)
//   - #modelbar2 (Vertex, Edge, Polygon, Draw Spline, Extrude, Lathe, Sweep, Spline Patch)
//   - #toolbar (Solid/Render/Off, Isoparms/Wire/Off, Quantize, Snap, World/Object, Pivot, AutoPivot, UV)
//   - #timeline (frame cur / total, Play/Pause, Loop, Prev/Next Key)
//   - #units (unit - mm + rescale - +)
//   - #hud (position/rotation/size header + x/y/z Coordinate Manager)
// - Left #frame-views:
//   - Unobstructed #vp (with per-pane 16x16 open-window button & 1px #000 quad dividers)
//   - Optional docked resizable #frame-curves Curve Editor below #vp
// - Modals & Context Menus:
//   - #menu popup context menus (Save formats, Open/Merge, Camera/Target, Browser, Viewport, Texture channel, Animation)
//   - UV Viewer, Scene Documentation, Scene Control (DLSS/Profiler/Stress), Help (F1)
struct MultiPaneOverlays {
    u32                                      paneCount = 0u;
    std::array<Vec4f, 4>                     paneClips{};
    std::array<editor::GizmoDrawList, 4>     paneOverlays{};
    std::array<editor::GizmoDrawList, 4>     paneGizmos{};
    void clear() {
        paneCount = 0u;
        for (u32 i = 0; i < 4u; ++i) {
            paneOverlays[i].clear();
            paneGizmos[i].clear();
        }
    }
};

class EditorUi {
public:
    static constexpr f32 kSidebarWidthDip = 256.0f;

    void resetForNewScene();

    // Returns exact physical pixel rectangle of the 3D viewport (#vp) to the left of #panel and above #frame-curves.
    Vec4f viewportRectPx(u32 winW, u32 winH, f32 effUiScale, bool hideUi) const;

    EditorHostEvent updateAndEmit(UiRenderer& uiRenderer,
                                  YogaUiContext& yoga,
                                  const gpu::WindowInputState& input,
                                  u32 viewW,
                                  u32 viewH,
                                  SceneStore& scene,
                                  editor::CommandBus& bus,
                                  editor::TransformGizmo& gizmo,
                                  render::MaterialSystem& matSys,
                                  const render::CullStats& cullStats,
                                  const gpu::GpuProfiler& profiler,
                                  const std::string& adapterName,
                                  const EditorUiState& state,
                                  const editor::GizmoDrawList& gizmoDrawList,
                                  const editor::GizmoDrawList& componentOverlay,
                                  bool showMarqueeRect,
                                  Vec4f marqueeRectPx,
                                  std::span<CanonicalMesh> meshes = {},
                                  const mesh_edit::ComponentSelection* compSel = nullptr,
                                  const MultiPaneOverlays* multiPane = nullptr);

    // Renders 3D viewport overlays (quad dividers, scene helpers, spline/component overlays, 3D gizmo, marquee)
    // Used by both main viewport AND detached OS viewports!
    static void emitViewportOverlays(UiRenderer& uiRenderer,
                                     Vec4f vpRect,
                                     Vec4f activeClip,
                                     bool quadView,
                                     const editor::GizmoDrawList& gizmoDrawList,
                                     const editor::GizmoDrawList& componentOverlay,
                                     bool showMarqueeRect,
                                     Vec4f marqueeRectPx,
                                     std::string_view topLeftBadge,
                                     f32 uiScale,
                                     const editor::GizmoDrawList* boundsFlashOverlay = nullptr,
                                     const MultiPaneOverlays* multiPane = nullptr);

    // Renders a popped-out Doc / UV Editor / Scene Control / Help panel inside its own independent Win32 OS window!
    EditorHostEvent renderStandaloneToolWindow(StandaloneToolKind kind,
                                               UiRenderer& uiRenderer,
                                               YogaUiContext& yoga,
                                               const gpu::WindowInputState& input,
                                               u32 viewW,
                                               u32 viewH,
                                               f32 uiScale,
                                               SceneStore& scene,
                                               editor::CommandBus& bus,
                                               render::MaterialSystem& matSys,
                                               const render::CullStats& cullStats,
                                               const gpu::GpuProfiler& profiler,
                                               const std::string& adapterName,
                                               const EditorUiState& state,
                                               std::span<CanonicalMesh> meshes = {},
                                               const mesh_edit::ComponentSelection* compSel = nullptr);

    // Cancels any active UI drag/scrub/resize/menu on focus loss (WM_KILLFOCUS / WM_CAPTURECHANGED)
    void cancelActiveInteractions(SceneStore& scene,
                                  editor::TransformGizmo& gizmo,
                                  std::span<CanonicalMesh> meshes = {},
                                  const mesh_edit::ComponentSelection* compSel = nullptr);

    // Opens the HTML-matching viewport right-click context menu for Object / Component / Spline modes
    void openViewportContextMenu(f32 mouseX,
                                 f32 mouseY,
                                 const SceneStore& scene,
                                 mesh_edit::EditMode editMode,
                                 const spline_edit::SplineSelection* splineSel = nullptr,
                                 const CanonicalMesh* activeMesh = nullptr,
                                 bool hasMotionKeyHit = false,
                                 f64 motionHitFrame = -1e9,
                                 EntityId motionHitEntity = EntityId::invalid());

    // Opens the HTML-matching Objects Browser row context menu
    void openObjectBrowserContextMenu(f32 mouseX, f32 mouseY, const SceneStore& scene, EntityId rowEntity);

    struct PopupMenuItem {
        std::string     label;
        EditorHostEvent hostEvent = EditorHostEvent::None;
        u32             uiAction  = 0;
        bool            enabled   = true;
        bool            checked   = false;
        bool            iconOnly  = false;
        IconId          icon      = IconId::Target;
        bool            current   = false;
    };

    void closeContextMenu() {
        menuOpen_               = false;
        menuItems_.clear();
        menuOwner_.clear();
        menuFocusIdx_           = -1;
        hoverMenuLeaveStartSec_ = -1.0;
        menuDragReleaseArmed_   = false;
        menuPressOriginAct_     = 0u;
    }
    bool isContextMenuOpen() const { return menuOpen_; }
    const std::vector<PopupMenuItem>& contextMenuItems() const { return menuItems_; }
    const std::string& contextMenuOwner() const { return menuOwner_; }
    i32 contextMenuFocusIndex() const { return menuFocusIdx_; }

    void showToast(std::string msg, f64 durationSec = 1.6);
    f64 nextRedrawAfter(f64 paintedAt) const {
        f64 next = std::numeric_limits<f64>::infinity();
        if (!toastText_.empty() && toastExpireSec_ > paintedAt) next = toastExpireSec_;
        if (menuOpen_ && hoverMenuLeaveStartSec_ >= 0.0 && hoverMenuLeaveStartSec_ + kHoverLeaveSec > paintedAt)
            next = std::min(next, hoverMenuLeaveStartSec_ + kHoverLeaveSec);
        return next;
    }

    bool isEditingText() const {
        return editFieldId_ != 0 || (editingDoc_ && (showDoc_ || standaloneDocOpen_)) || textEditMode_ != TextEditMode::None;
    }
    bool hasDocumentGesture() const {
        return isScrubbing() || browserDragEntity_.isValid() ||
               (editFieldId_ >= kPosX && editFieldId_ <= kSclZ);
    }
    bool isScrubbing() const { return scrubFieldId_ != 0 || enumScrubAct_ != 0u || hslBarDragging_ >= 0; }
    bool hasActiveInteraction() const {
        return scrubFieldId_ != 0 || pendingNumScrubField_ != 0 || enumScrubAct_ != 0u ||
               hslBarDragging_ >= 0 || treeResizing_ || curvesResizing_ || curvesDragKind_ != 0u ||
               curvesMarqueeActive_ ||
               treePainting_ || timelineDragging_ || browserDragging_ || browserDragEntity_.isValid() ||
               browserMarqueeActive_ || matMarqueeActive_ ||
               browserMatTagDragging_ || browserMatTagDragSrc_.isValid() || browserPanning_ ||
               assetDragging_ || assetDragKind_ != DragAssetKind::None ||
               uvDraggingIsland_ || panelPanning_ ||
               editFieldId_ != 0 || (editingDoc_ && (showDoc_ || standaloneDocOpen_)) || textEditMode_ != TextEditMode::None;
    }
    bool isHoveringBrowser(f32 mouseX, f32 mouseY) const {
        return mouseX >= lastBrowserRect_.x && mouseX <= lastBrowserRect_.z &&
               mouseY >= lastBrowserRect_.y && mouseY <= lastBrowserRect_.w;
    }
    bool isHoveringCurves(f32 mouseX, f32 mouseY) const {
        return showCurves_ && mouseX >= lastCurvesCanvasRect_.x && mouseX <= lastCurvesCanvasRect_.z &&
               mouseY >= lastCurvesCanvasRect_.y && mouseY <= lastCurvesCanvasRect_.w;
    }
    bool isHoveringBrowserOrCurves(f32 mouseX, f32 mouseY) const {
        return isHoveringBrowser(mouseX, mouseY) || isHoveringCurves(mouseX, mouseY);
    }
    bool isHoveringMaterials(f32 mouseX, f32 mouseY) const {
        return activeTab_ == PanelTab::Materials &&
               mouseX >= lastPanelsRect_.x && mouseX <= lastPanelsRect_.z &&
               mouseY >= lastPanelsRect_.y && mouseY <= lastPanelsRect_.w;
    }
    bool wantsMouse(const YogaUiContext& yoga) const { return yoga.wantsMouse() || capturesMouse(); }
    bool capturesMouse() const {
        return scrubFieldId_ != 0 || pendingNumScrubField_ != 0 ||
               enumScrubAct_ != 0u || hslBarDragging_ >= 0 ||
               treeResizing_ || curvesResizing_ || curvesDragKind_ != 0 || treePainting_ ||
               timelineDragging_ || panelPanning_ || browserPanning_ ||
               browserDragging_ || browserMatTagDragging_ || browserMarqueeActive_ || matMarqueeActive_ || assetDragging_ || menuOpen_ ||
               showSceneControl_ || showHelp_ || showDoc_;
    }

    enum class SelectionArea : u8 {
        Objects = 0,
        Viewport,
        Materials,
        Textures,
    };
    SelectionArea selectionArea() const { return selectionArea_; }
    void          setSelectionArea(SelectionArea a) { selectionArea_ = a; }
    const std::unordered_set<u32>& selectedMaterials() const { return selectedMaterials_; }
    void          setSelectedMaterials(std::unordered_set<u32> s) { selectedMaterials_ = std::move(s); }
    void          syncActiveMaterialToSelection(const SceneStore& scene);
    EntityId      uvViewerTarget() const { return uvViewerTarget_; }
    void          setUvViewerTarget(EntityId id) { uvViewerTarget_ = id; uvNeedsInitialFit_ = true; }
    const std::array<Vec4f, 8>& lastMatTexSlotRectsPx() const { return lastMatTexSlotRects_; }
    EntityId      browserRowEntityAtPx(const SceneStore& scene, f32 xPx, f32 yPx) const;
    u32           pendingTextureAssetIdx() const { return pendingTextureAssetIdx_; }
    bool          consumeUvProjectionChanged(EntityId& outEnt, Mat4d& outBefore, Mat4d& outAfter, bool& outBeforeHad, bool& outRecordUndo);

    void toggleTimeline()     { showCurves_ = !showCurves_; if (showCurves_) curvesFitRequested_ = true; }
    void toggleDoc()          { showDoc_ = !showDoc_; if (!showDoc_) editingDoc_ = false; }
    void setStandaloneDocOpen(bool open) {
        standaloneDocOpen_ = open;
        if (!open) editingDoc_ = false;
        else       editingDoc_ = true;
    }
    bool isStandaloneDocOpen() const { return standaloneDocOpen_; }
    void toggleSceneControl() { showSceneControl_ = !showSceneControl_; }
    void toggleHelp()         { showHelp_ = !showHelp_; if (showHelp_) closeContextMenu(); }
    void setActiveTab(PanelTab t) { activeTab_ = t; }
    PanelTab activeTab() const { return activeTab_; }
    void beginRenameSelectedEntity(const SceneStore& scene);

    // Programmatic Curves Editor API bridge (window.frameAI curves.view / curves.inspect)
    void setCurvesViewFromApi(const SceneStore& scene,
                              bool open,
                              const std::string& mode,
                              const std::vector<u32>& axes,
                              bool fit);
    bool getCurvesStateForApi(const SceneStore& scene,
                              bool& outOpen,
                              std::string& outMode,
                              std::vector<u32>& outAxes,
                              u32& outChannels,
                              u32& outSamples,
                              u32& outTriangles) const;

    bool isTimelineVisible() const { return showCurves_; }
    bool isDocVisible() const      { return showDoc_; }
    bool isHelpVisible() const     { return showHelp_; }
    bool isSceneControlVisible() const { return showSceneControl_; }
    bool isMenuOpen() const        { return menuOpen_; }
    const std::string& menuOwner() const { return menuOwner_; }
    void openDropFilesMenu(f32 xPx, f32 yPx);
    gpu::CursorKind desiredCursor() const { return desiredCursor_; }
    gpu::CursorKind desiredStandaloneCursor() const { return desiredStandaloneCursor_; }

    f32  preferredTreeHeightDip() const { return preferredTreeHeightDip_; }
    void setPreferredTreeHeightDip(f32 dip) {
        if (dip == dip && dip >= 40.0f && dip <= 8192.0f) {
            preferredTreeHeightDip_ = dip;
            treeHeightDip_          = dip;
            treeHeightInited_       = true;
        }
    }
    bool consumeTreeHeightPrefsDirty() {
        const bool d = treeHeightPrefsDirty_;
        treeHeightPrefsDirty_ = false;
        return d;
    }
    f32  preferredCurvesHeightDip() const { return preferredCurvesHeightDip_; }
    void setPreferredCurvesHeightDip(f32 dip) {
        if (dip == dip && dip >= 17.0f && dip <= 8192.0f) {
            preferredCurvesHeightDip_ = dip;
            curvesHeightDip_          = dip;
            curvesHeightInited_       = true;
        }
    }
    bool consumeCurvesHeightPrefsDirty() {
        const bool d = curvesHeightPrefsDirty_;
        curvesHeightPrefsDirty_ = false;
        return d;
    }
    f32   matListScrollDip() const { return matListScrollDip_; }
    Vec4f lastBrowserRectPx() const { return lastBrowserRect_; }
    Vec4f lastTabstripRectPx() const { return lastTabstripRect_; }
    Vec4f lastPanelsRectPx() const { return lastPanelsRect_; }
    Vec4f lastHudRectPx() const { return lastHudRect_; }
    const std::array<Vec4f, 3>& lastHudHeaderRectsPx() const { return lastHudHeaderRects_; }
    const std::array<Vec4f, 9>& lastHudCellRectsPx()   const { return lastHudCellRects_; }
    bool  isNumericEditing() const { return editFieldId_ != kNumNone; }
    const std::string& numericEditBuffer() const { return editBuffer_; }
    Vec4f lastHelpRectPx() const { return lastHelpRect_; }

    u32         activeMaterialIndex() const { return activeMaterial_; }
    void        setActiveMaterialIndex(u32 idx) { activeMaterial_ = idx; }
    u32         activeMapSlot() const { return activeMapSlot_; }
    f64         pendingCreaseDeg() const { return pendingCreaseDeg_; }
    bool        pendingCreaseRecordUndo() const { return pendingCreaseRecordUndo_; }
    f64         pendingCreaseBeforeDeg() const { return pendingCreaseBeforeDeg_; }
    f32         pendingSoftSelRadius() const { return pendingSoftSelRadius_; }
    void        selectQuadPatchTag(EntityId owner) {
        selectedTagKind_  = SelectedTagKind::QuadPatch;
        selectedTagOwner_ = owner;
        activeTab_        = PanelTab::Attributes;
    }
    bool        deleteSelectedTag(SceneStore& scene, EditorHostEvent* outHostEvent = nullptr);
    bool        consumeBrowserClearedComponents() {
        const bool v = browserClearedComponents_;
        browserClearedComponents_ = false;
        return v;
    }
    EntityId    pendingUvClearEntity() const { return pendingUvClearEntity_; }
    bool        consumePendingCompCoordDelta(Mat4d& outWorldDelta,
                                             bool& outUseStretch,
                                             Vec3d& outStretchAxis,
                                             f64& outStretchRatio,
                                             Vec3d& outStretchPivot,
                                             bool& outRecordUndo,
                                             bool& outIsRevert,
                                             bool& outIsLive) {
        if (!hasPendingCompCoordDelta_) return false;
        hasPendingCompCoordDelta_ = false;
        outWorldDelta   = pendingCompDelta_;
        outUseStretch   = pendingCompUseStretch_;
        outStretchAxis  = pendingCompStretchAxis_;
        outStretchRatio = pendingCompStretchRatio_;
        outStretchPivot = pendingCompStretchPivot_;
        outRecordUndo   = pendingCompRecordUndo_;
        outIsRevert     = pendingCompIsRevert_;
        outIsLive       = pendingCompIsLive_;
        return true;
    }
    f32         panelScrollDip() const { return panelScrollDip_; }
    bool        isEditFieldBlankMultiple() const { return editFieldMixedBlank_; }
    u32         selectedTagChipIndex() const { return selectedTagChipIdx_; }
    bool        hasSelectedTag() const { return selectedTagKind_ != SelectedTagKind::None; }
    u32         lastUvEditedMeshIndex() const { return lastUvEditedMeshIdx_; }
    bool        takeUvBeforeSnapshot(CanonicalMesh& outBefore);
    DisplayUnit displayUnit() const { return displayUnit_; }
    void        cycleDisplayUnit();
    void        stepDisplayUnit(int delta);

    const std::filesystem::path& pendingTexturePath() const { return pendingTexturePath_; }
    const std::filesystem::path& pendingRecentFilePath() const { return pendingRecentFile_; }
    void        setRecentFiles(std::vector<std::filesystem::path> paths) { recentFiles_ = std::move(paths); }
    Vec2f       pendingViewportDropPx() const { return pendingDropPx_; }
    u32         pendingDetachedPaneIdx() const { return pendingDetachedPaneIdx_; }

    void scrollToSelected(const SceneStore& scene);
    void setPluginHost(editor::PluginHost* host) { pluginHost_ = host; }

    enum NumericFieldId : u32 {
        kNumNone       = 0,
        kPosX          = 1, kPosY = 2, kPosZ = 3,
        kRotX          = 4, kRotY = 5, kRotZ = 6,
        kSclX          = 7, kSclY = 8, kSclZ = 9,
        kMatHue        = 10, kMatSat = 11, kMatLit = 12,
        kMatRough      = 13, kMatMetal = 14, kMatOpac = 15,
        kMatIor        = 16, kMatSss = 17,
        kMatEmm        = 18, kMatBump = 19, kMatSssRad = 20,
        kLightInt      = 24, kLightRad = 25,
        kLightColR     = 26, kLightColG = 27, kLightColB = 28,
        kClnCountX     = 29, kClnCountY = 30, kClnCountZ = 31,
        kClnSpaceX     = 32, kClnSpaceY = 33, kClnSpaceZ = 34,
        kClnRadius     = 35, kClnAngle  = 36,
        kClnRandPosX   = 37, kClnRandPosY = 38, kClnRandPosZ = 39,
        kClnRandAngX   = 40, kClnRandAngY = 41, kClnRandAngZ = 42,
        kClnRandSclX   = 43, kClnRandSclY = 44, kClnRandSclZ = 45,
        kClnSeed       = 46,
        kExtDepth      = 47, kExtBevel = 48,
        kLatAngle      = 49,
        kUniteRes      = 52, kUniteSmooth = 53, kUniteOpt = 54,
        kPlantSeed     = 55, kPlantDay = 56, kPlantGrowth = 57, kPlantDensity = 58,
        kMorphWeight   = 59,
        kCurvSmooth    = 60, kCurvAngle = 61, kCurvDev = 62,
        kPhysStiff     = 63, kPhysDamp  = 64,
        kCamFov        = 65, kCamResX = 66, kCamResY = 67, kCamSamples = 68,
        kParamDim1     = 69, kParamDim2 = 70, kParamDim3 = 71, kParamDim4 = 72,
        kParamDim5     = 87,
        kSplineSubdiv  = 73,
        kSplineApproxDeg = 88,
        kMeshCreaseDeg = 74,
        kSoftSelRadius = 75,
        kTlCurFrame    = 76,
        kTlTotalFrames = 77,
        kExtEndBevel   = 78,
        kPhysBend      = 79,
        kPhysFollow    = 80,
        kPhysGravityY  = 81,
        kPhysGroundY   = 82,
        kPhysIters     = 83,
        kPhysGravityX  = 84,
        kPhysGravityZ  = 85,
        kPhysVertMass  = 86,
        kClnPoissonRad = 125,
        kQuadPatchCells = 126,
        kLightTemp     = 127,
        kClnSplineStep = 128,
        kClnSplineOffset = 129,
        kClnCount      = 130,
        kMorphWeightBase = 200, // 200..711 -> Morph pose weights 0..511
    };
    static constexpr u32 kMaxMorphPoseFields = 512u;
    static constexpr u32 kMaxNumericFieldId  = kMorphWeightBase + kMaxMorphPoseFields;
    static bool isMorphWeightField(u32 fid) {
        return fid == kMorphWeight || (fid >= kMorphWeightBase && fid < kMorphWeightBase + kMaxMorphPoseFields);
    }

    static bool isMaterialField(u32 fid) { return fid >= kMatHue && fid <= kMatSssRad; }

    struct NumericFieldSpec {
        bool isInt     = false;
        f64  minVal    = -1e9;
        f64  maxVal    = 1e9;
        f64  stepFixed = 0.0;
        f64  minStep   = 1e-6;
        int  prec              = 4;
        bool scrubQuantizePrec = true;
        bool diagonal          = false;
    };
    static NumericFieldSpec numericFieldSpec(u32 fid, const SceneStore& scene, f64 unitScale);
    static std::string      formatCompactNumber(f64 v, int maxDecimals = 4);

    bool consumePendingStockBefore(StockAssetParams& outBefore) {
        if (!hasPendingStockBefore_) return false;
        outBefore = pendingStockBefore_;
        hasPendingStockBefore_ = false;
        return true;
    }

private:
    enum class TextEditMode : u8 {
        None = 0,
        RenameEntity,
        RenameMaterial,
        ParamSplineText,
        RenameMorphPose,
    };

    enum class SelectedTagKind : u8 {
        None = 0,
        Material,
        Uv,
        Morph,
        Curvature,
        QuadPatch,
        Physics,
    };

    struct BrowserRow {
        u32  denseSlot   = 0;
        u16  indent      = 0;
        bool hasChildren = false;
        bool expanded    = true;
    };

    enum class DragAssetKind : u8 {
        None = 0,
        Material,
        Texture,
        Curvature,
        QuadPatch,
    };

    void ensureTreeCache(const SceneStore& scene);
    void ensureEditableMaterial(SceneStore& scene, editor::CommandBus& bus);
    void commitOneShotMaterialEdit(SceneStore& scene,
                                   const std::function<bool(MaterialRecord&)>& mutator,
                                   const char* undoLabel);
    void openCameraTargetMenu(f32 xPx, f32 yPx, bool dragArmed);
public:
    void readSelectedCoords(const SceneStore& scene,
                            editor::CoordSpace space,
                            bool pivotEdit,
                            Vec3d& outPos,
                            Vec3d& outRotDeg,
                            Vec3d& outSize,
                            std::span<const CanonicalMesh> meshes = {},
                            const mesh_edit::ComponentSelection* compSel = nullptr) const;

    void applyCoordField(SceneStore& scene,
                         editor::CoordSpace space,
                         bool pivotEdit,
                         u32 fieldId,
                         f64 newValue,
                         bool recordUndo,
                         std::span<const CanonicalMesh> meshes = {},
                         const mesh_edit::ComponentSelection* compSel = nullptr);

private:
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
                               const EditorUiState& state,
                               std::span<const CanonicalMesh> meshes = {},
                               const mesh_edit::ComponentSelection* compSel = nullptr) const;

    static void emitDrawList(UiRenderer& uiRenderer, const editor::GizmoDrawList& dl, Vec4f clipPx);
    static u32  entityPaletteColor(const SceneStore& scene, u32 denseSlot);

    void openMenu(f32 xPx, f32 yPx, std::string owner, std::vector<PopupMenuItem> items);

    struct CurveChannelDesc {
        Guid128         targetGuid{};
        AnimChannelKind channel = AnimChannelKind::PosX;
        std::string     propertyPath;
        std::string     label;
        bool operator==(const CurveChannelDesc& o) const {
            return targetGuid == o.targetGuid && channel == o.channel && propertyPath == o.propertyPath;
        }
    };

    bool resolveFieldAnimChannel(const SceneStore& scene,
                                 u32 fid,
                                 Guid128& outGuid,
                                 AnimChannelKind& outCh,
                                 std::string& outPropPath,
                                 f64* outRawVal = nullptr,
                                 std::string* outLabel = nullptr) const;
    void resolveFieldAnimState(const SceneStore& scene, u32 fid, bool& outTracked, bool& outKeyed) const;
    std::vector<const AnimationTrack*> resolveVisibleCurveTracks(const SceneStore& scene,
                                                                 std::vector<std::string>* outLabels = nullptr) const;
    void openCurveChannels(const std::vector<CurveChannelDesc>& descs, bool append);
    void handleDocKeyInput(SceneStore& scene, const gpu::WindowInputState& input);
    void switchMorphModeWithUndo(SceneStore& scene,
                                 EntityId entity,
                                 MorphMode afterMode,
                                 std::span<CanonicalMesh> meshes);

    // Active tab in #panels (starts on Objects Library just like index.html line 25644!)
    PanelTab activeTab_ = PanelTab::Objects;

    // Resizable #obWrap and #frame-curves dimensions
    f32  preferredTreeHeightDip_ = 280.0f;
    f32  treeHeightDip_          = 280.0f;
    bool treeHeightInited_       = false;
    bool treeHeightPrefsDirty_   = false;
    bool treeResizing_           = false;
    f32  treeResizeStartY_       = 0.0f;
    f32  treeResizeStartH_       = 280.0f;
    f32  treeResizeStartPref_    = 280.0f;
    bool treeResizeMoved_        = false;

    bool showCurves_              = false;
    f32  preferredCurvesHeightDip_ = -1.0f; // <0 => 50% viewport stack on first open
    f32  curvesHeightDip_         = 180.0f;
    bool curvesHeightInited_      = false;
    bool curvesHeightPrefsDirty_  = false;
    bool curvesResizing_          = false;
    bool curvesResizeMoved_       = false;
    f32  curvesResizeStartY_      = 0.0f;
    f32  curvesResizeStartH_      = 180.0f;
    f32  curvesResizeStartPref_   = -1.0f;
    u32  curvesChannelMask_       = 0x7u; // legacy fallback mirror
    std::vector<CurveChannelDesc> curvesChannels_;

    // Scroll offsets & MMB drag-panning for #obScroll and #panels
    f64  browserScrollRows_    = 0.0;
    u32  browserVisibleRows_   = 20;
    f32  panelScrollDip_       = 0.0f;
    f32  matListScrollDip_     = 0.0f;
    f32  texGridScrollDip_     = 0.0f;
    bool panelPanning_         = false;
    f32  panelPanStartY_       = 0.0f;
    f32  panelPanStartScroll_  = 0.0f;
    bool browserPanning_       = false;
    f32  browserPanStartY_     = 0.0f;
    f64  browserPanStartScroll_ = 0.0;
    f32  lastPanelMaxScrollDip_   = 0.0f;
    f32  lastMatListMaxScrollDip_ = 4000.0f;
    f32  lastTexGridMaxScrollDip_ = 4000.0f;
    EntityId lastAttrPanelEntity_ = EntityId::invalid();

    // Tree cache & Fold-All state
    bool                    treeAllFolded_    = false;
    std::vector<std::pair<Guid128, bool>> foldSnapshot_;
    bool                    flatFastPath_     = false;
    u64                     cachedTreeRev_    = 0;
    bool                    treeDirty_        = true;
    std::vector<BrowserRow> treeRows_;

    // Tree Show/Enable drag-painting state (live preview during drag, 1 Undo on release, Escape reverts!)
    bool treePainting_       = false;
    bool treePaintIsEnable_  = false;
    bool treePaintVal_       = true;
    std::unordered_set<u32> treePaintSeen_;
    std::vector<std::pair<EntityId, bool>> treePaintOriginals_;
    f32  lastVisColX0_       = 0.0f;
    f32  lastVisColX1_       = 0.0f;
    f32  lastEnColX0_        = 0.0f;
    f32  lastEnColX1_        = 0.0f;

    // Objects Browser drag-and-drop reparenting / reference-drop / material-tag-drag state
    bool     browserDragging_    = false;
    bool     browserCopyAtPress_ = false;
    EntityId browserDragEntity_  = EntityId::invalid();
    std::vector<EntityId> browserDragRoots_;
    f32      browserDragStartX_  = 0.0f;
    f32      browserDragStartY_  = 0.0f;
    u32      browserDropRowOff_  = kInvalidU32;
    int      browserDropZone_    = 0; // -1=before sibling, 0=reparent into child, +1=after sibling
    bool     browserDropToRoot_  = false;
    bool     browserDragAutoScrollSuppressed_ = false;
    u32      browserAnchorRow_   = kInvalidU32; // For Shift-range selection in Objects Browser!
    Vec4f    lastBrowserRect_{};
    Vec4f    lastPanelsRect_{};
    Vec4f    lastTabstripRect_{};
    Vec4f    lastHudRect_{};
    std::array<Vec4f, 3> lastHudHeaderRects_{};
    std::array<Vec4f, 9> lastHudCellRects_{};
    Vec4f    lastTextEditRect_{};
    Vec4f    lastRefDropRect_{};
    EntityId lastRefDropOwner_ = EntityId::invalid();
    bool     refDropFocused_   = false;
    std::vector<std::pair<u32, Vec4f>> lastVisibleRowRects_;
    std::vector<std::pair<u32, Vec4f>> lastVisibleRowNameRects_;
    bool     browserClearedComponents_ = false;
    EntityId pendingUvClearEntity_     = EntityId::invalid();

    // Selected tag in Objects Browser (shows tag attributes or opens Material Editor)
    SelectedTagKind selectedTagKind_    = SelectedTagKind::None;
    EntityId        selectedTagOwner_   = EntityId::invalid();
    u32             selectedTagChipIdx_ = 0u;
    u32             selectedTagMatId_   = kInvalidU32;

    // Material tag chip drag-and-drop between Objects Browser rows (move or Ctrl+copy!)
    bool     browserMatTagDragging_    = false;
    EntityId browserMatTagDragSrc_     = EntityId::invalid();
    u32      browserMatTagDragChipIdx_ = 0u;
    u32      browserMatTagDragMatId_   = kInvalidU32;
    f32      browserMatTagDragStartX_  = 0.0f;
    f32      browserMatTagDragStartY_  = 0.0f;

    // Dragging a Material / Texture / Curvature shader onto Browser, Material Slot, or Viewport!
    DragAssetKind         assetDragKind_    = DragAssetKind::None;
    bool                  assetDragging_        = false;
    f32                   assetDragStartX_      = 0.0f;
    f32                   assetDragStartY_      = 0.0f;
    u32                   assetDragMatIdx_      = 0;
    u32                   assetDragSrcSlot_     = kInvalidU32;
    bool                  suppressNextAssetClick_ = false;
    std::filesystem::path assetDragTexPath_;
    u32                   assetDragTexAssetIdx_ = kInvalidU32;
    u32                   assetDragTexSrv_      = kInvalidU32;
    u32                   pendingTextureAssetIdx_ = kInvalidU32;
    Vec2f                 pendingDropPx_{};
    std::array<Vec4f, 8>  lastMatTexSlotRects_{};
    Vec4f                 lastTabMatEditorRect_{};
    struct RowMatTagHitRect {
        EntityId entity  = EntityId::invalid();
        u32      chipIdx = 0u;
        Vec4f    rectPx{};
    };
    std::vector<RowMatTagHitRect> lastRowMatTagRects_;
    std::vector<std::pair<u32, Vec4f>> lastMatCardRects_;
    std::vector<std::pair<u32, Vec4f>> lastMatCardNameRects_;
    bool                  matMarqueeActive_     = false;
    f32                   matMarqueeStartX_     = 0.0f;
    f32                   matMarqueeStartY_     = 0.0f;
    bool                  matMarqueeAdd_        = false;
    bool                  matMarqueeToggle_     = false;
    std::unordered_set<u32> matMarqueePrevSel_;
    u32                   matMarqueePrevActive_ = 0u;
    SelectionArea         selectionArea_        = SelectionArea::Objects;
    u64                   lastSyncedSelRev_     = 0u;
    EntityId              uvViewerTarget_       = EntityId::invalid();
    bool                  uvNeedsInitialFit_    = true;
    bool                  uvProjActive_         = false;
    EntityId              uvProjTarget_         = EntityId::invalid();
    bool                  uvProjDirty_          = false;
    bool                  uvProjRecordUndo_     = false;
    bool                  uvProjBeforeHad_      = false;
    Mat4d                 uvProjBeforeMat_      = Mat4d::identity();
    Mat4d                 uvProjAfterMat_       = Mat4d::identity();
    bool                  scrubIsUvProj_        = false;
    bool                  editSessionIsUvProj_  = false;
    Mat4d                 scrubBeforeUvProj_    = Mat4d::identity();
    bool                  scrubBeforeUvProjHad_ = false;
    Mat4d                 editBeforeUvProj_     = Mat4d::identity();
    bool                  editBeforeUvProjHad_  = false;

    // Objects Browser rectangle marquee selection (live preview + Escape cancel restores prior selection!)
    bool                  browserMarqueeActive_  = false;
    f32                   browserMarqueeStartX_  = 0.0f;
    f32                   browserMarqueeStartY_  = 0.0f;
    bool                  browserMarqueeAdd_     = false;
    bool                  browserMarqueeToggle_  = false;
    bool                  browserMarqueeAutoScrollSuppressed_ = false;
    std::vector<EntityId> browserMarqueePrevSel_;
    EntityId              browserMarqueePrevPrimary_ = EntityId::invalid();
    SelectedTagKind       browserMarqueePrevTagKind_ = SelectedTagKind::None;
    EntityId              browserMarqueePrevTagOwner_ = EntityId::invalid();
    u32                   browserMarqueePrevTagChip_ = 0u;

    // Material Auto-Split live transaction state (clean Escape rollback + deduplicating rejoin on commit!)
    bool                                  matAutoSplitActive_ = false;
    u32                                   matAutoSplitTempId_ = kInvalidU32;
    u32                                   matAutoSplitOrigId_ = kInvalidU32;
    std::vector<std::pair<EntityId, u32>> matAutoSplitBeforeAssigns_;

    // Camera button press-drag-down to open Target popup (#btnRender)
    bool  camBtnPressed_    = false;
    bool  camBtnDragged_    = false;
    f32   camBtnPressY_     = 0.0f;
    Vec4f lastCamBtnRect_{};

    // #filebar Open/Save hover-menu state (180ms leave grace & single-gesture drag release)
    Vec4f lastOpenBtnRect_{};
    Vec4f lastSaveBtnRect_{};
    static constexpr f64 kHoverLeaveSec = 0.180;
    f64   hoverMenuLeaveStartSec_  = -1.0;
    bool  menuDragReleaseArmed_    = false;
    u32   menuPressOriginAct_      = 0u;
    u32   suppressHoverMenuBtnAct_ = 0u;

    // Modals / floating panels (UV Editor & Doc are ordinary OS windows owned by the host)
    bool   showDoc_           = false;
    bool   standaloneDocOpen_ = false;
    bool   editingDoc_        = false;
    size_t docCaret_          = 0;
    i32    docScrollLine_     = 0;
    Vec4f  lastDocBodyRect_{};
    bool   showSceneControl_  = false;
    bool   showHelp_          = false;

    // Popup Context Menu (#menu)
    bool                       menuOpen_ = false;
    Vec2f                      menuPosPx_{};
    Vec4f                      lastMenuRect_{};
    std::string                menuOwner_;
    std::vector<PopupMenuItem> menuItems_;
    EntityId                   menuContextEntity_ = EntityId::invalid();
    u32                        menuContextSlot_   = 0;
    f64                        motionContextFrame_ = -1e9;
    i32                        menuFocusIdx_      = -1;

    // Auto-fading Toast notice (#shareNotice / status)
    std::string toastText_;
    f64         toastExpireSec_ = 0.0;

    // Inline text editing state (Entity Rename, Material Rename, Param Text)
    TextEditMode textEditMode_      = TextEditMode::None;
    EntityId     textEditEntity_    = EntityId::invalid();
    std::string  textEditBuffer_;
    size_t       textEditCaret_     = 0;
    bool         textEditSelectAll_ = false;

    // Display units (default Millimeters matching Frame HTML!)
    DisplayUnit displayUnit_ = DisplayUnit::Millimeters;

    // Material Editor & Materials Shelf / Textures state
    u32 activeMaterial_ = 0;
    u32 activeMapSlot_  = 0;
    std::unordered_set<u32> selectedMaterials_;
    u32 materialAnchor_     = kInvalidU32;
    u32 renameMatIdx_       = kInvalidU32;
    u32 renameMorphPoseIdx_ = kInvalidU32;
    u32 selectedTexCardIdx_ = kInvalidU32;
    int hslBarDragging_     = -1; // 0=H, 1=S, 2=L
    f32 hslDragStartX_  = 0.0f;
    f32 hslDragStartY_  = 0.0f;
    f64 hslDragStartVal_ = 0.0;
    bool hslDragMoved_  = false;
    MaterialRecord hslBeforeMat_{};
    std::array<Vec4f, 3> lastHslBarRects_{};

    // Built-in textures, recent files MRU & pending paths
    std::filesystem::path              pendingTexturePath_;
    std::filesystem::path              pendingRecentFile_;
    std::vector<std::filesystem::path> recentFiles_;
    u32                                pendingDetachedPaneIdx_ = 0;

    // Interactive UV Editor state (Pan/Zoom/Fit + Island Move/Rotate/Scale + Cubic Box projection!)
    Vec2f            uvPan_{0.0f, 0.0f};
    f32              uvZoom_            = 1.0f;
    u32              uvSelectedIsland_  = kInvalidU32;
    u32              uvSelectedMeshIdx_ = kInvalidU32;
    bool             uvPanning_         = false;
    bool             uvDraggingIsland_  = false;
    u8               uvDragOp_          = 0u; // 0=Move, 1=Rotate (Shift), 2=Scale (Ctrl)
    Vec2f            uvDragStartUv_{};
    Vec2f            uvDragCentroidUv_{};
    std::vector<u32> uvDragVerts_;
    std::vector<Vec2f> uvDragBeforeUvs_;
    CanonicalMesh    uvBeforeMeshSnapshot_{};
    bool             hasUvBeforeSnapshot_ = false;
    u32              lastUvEditedMeshIdx_ = kInvalidU32;
    Vec4f            lastUvCanvasRect_{};

    // Timeline / Curve Editor dragging & interactive keyframe/tangent/marquee/2D/3D view state
    bool                        timelineDragging_     = false;
    f64                         playbackSpeed_        = 1.0;
    f64                         lastPlaybackClockSec_ = -1.0;
    f64                         lastPlaybackFrame_    = 0.0;
    u8                          curvesViewMode_       = 0u; // 0=Time v(t), 1=2D Y(X), 2=3D Z(X,Y)
    std::array<u32, 3>          curvesAxisIdx_{0u, 1u, 2u};
    bool                        curvesFitRequested_   = true;
    f64                         curvesViewF0_         = 0.0;
    f64                         curvesViewF1_         = 120.0;
    f64                         curvesValCenter_      = 0.0;
    f64                         curvesValHalfSpan_    = 1.0;
    bool                        curvesValBoundsInit_  = false;
    Vec2f                       curves2dPan_{0.0f, 0.0f};
    f32                         curves2dZoom_         = 1.0f;
    f32                         curves3dYaw_          = 0.65f;
    f32                         curves3dPitch_        = 0.55f;
    f32                         curves3dDist_         = 3.1f;
    Vec2f                       curves3dPan_{0.0f, 0.0f};
    i32                         curvesSelTrack_       = -1;
    i32                         curvesSelKey_         = -1;
    u8                          curvesDragKind_       = 0u; // 0=none, 1=key, 2=inTangent, 3=outTangent, 4=2D point, 5=3D orbit, 6=pan, 7=zoom, 8=trackKeyDrag
    bool                        curvesDragMoved_      = false;
    bool                        curvesDragCopied_     = false;
    bool                        curvesMarqueeActive_  = false;
    bool                        curvesTrackMarquee_   = false;
    f32                         curvesMarqueeStartX_  = 0.0f;
    f32                         curvesMarqueeStartY_  = 0.0f;
    f32                         curvesDragStartPxX_   = 0.0f;
    f32                         curvesDragStartPxY_   = 0.0f;
    f64                         curvesPanStartF0_     = 0.0;
    f64                         curvesPanStartF1_     = 120.0;
    f64                         curvesPanStartVC_     = 0.0;
    f64                         curvesPanStartVH_     = 1.0;
    Vec2f                       curvesPanStart2d_{0.0f, 0.0f};
    f32                         curvesZoomStart2d_    = 1.0f;
    Vec2f                       curvesPanStart3d_{0.0f, 0.0f};
    f32                         curvesZoomStart3d_    = 3.1f;
    f64                         curvesDragOppLen_     = 0.0;
    std::vector<std::pair<i32, i32>> curvesMultiSel_; // (trackIdx, keyIdx)
    f64                         curvesDragStartFrame_ = 0.0;
    f64                         curvesDragStartVal_   = 0.0;
    f64                         curves2dDragFrame_    = 0.0;
    std::vector<AnimationTrack> curvesBeforeTracks_;
    u32                         numCtxFieldId_        = 0u; // Right-clicked numeric field for Keyframe context menu
    u32                         numCtxHudGroup_       = kInvalidU32; // 0=pos, 1=rot, 2=scl for HUD header RMB
    Vec4f                       lastCurvesCanvasRect_{};
    Vec4f                       lastTimelineRowRect_{};
    Vec4f                       lastHelpRect_{};

    // Pending mesh/soft-selection numeric edits communicated to host
    f64  pendingCreaseDeg_        = 44.0;
    f64  pendingCreaseBeforeDeg_  = 44.0;
    bool pendingCreaseRecordUndo_ = true;
    f32  pendingSoftSelRadius_    = 0.1f;

    // Component-mode #hud coordinate edit delta communicated to host
    bool  hasPendingCompCoordDelta_ = false;
    Mat4d pendingCompDelta_         = Mat4d::identity();
    bool  pendingCompUseStretch_    = false;
    Vec3d pendingCompStretchAxis_{};
    f64   pendingCompStretchRatio_  = 1.0;
    Vec3d pendingCompStretchPivot_{};
    bool  pendingCompRecordUndo_    = true;
    bool  pendingCompIsRevert_      = false;
    bool  pendingCompIsLive_        = false;
    bool  editSessionIsCompCoord_   = false;
    bool  scrubIsCompCoord_         = false;

    // Multi-select same-type per-entity parameter snapshot (atomic 1-Undo & exact Escape/focus-loss rollback!)
    struct AttrEntitySnap {
        EntityId                   id = EntityId::invalid();
        Guid128                    guid{};
        EntityKind                 kind = EntityKind::Mesh;
        std::string                name;
        LightParams                light{};
        ClonerParams               cloner{};
        cad::ExtrudeParams         extrude{};
        cad::LatheParams           lathe{};
        cad::SweepParams           sweep{};
        cad::UniteParams           unite{};
        BooleanParams              booleanP{};
        SymmetryParams             sym{};
        CameraParams               cam{};
        SplinePatchParams          spPatch{};
        SplineNodeData             spData{};
        parametric::ParamSolidDesc paramSolid{};
        parametric::ParamSplineDesc paramSpline{};
        plants::PlantParams        plant{};
        StockAssetParams           stock{};
        InstanceParams             inst{};
        TargetParams               tgt{};
        bool                       hasSpPatch = false;
    };
    static std::vector<EntityId>      selectedSameTypeEntities(const SceneStore& scene);
    static std::vector<AttrEntitySnap> captureAttrSnaps(const SceneStore& scene, const std::vector<EntityId>& ids);
    static void                       restoreAttrSnaps(SceneStore& scene, const std::vector<AttrEntitySnap>& snaps);
    static void                       commitAttrSnapsUndo(SceneStore& scene, const char* label,
                                                          const std::vector<AttrEntitySnap>& before,
                                                          const std::vector<AttrEntitySnap>& after);
    bool isAttrFieldMixed(const SceneStore& scene, u32 fieldId, const EditorUiState& state) const;
    f64  readAttrNumericForEntity(const SceneStore& scene, EntityId ent, u32 fieldId, const EditorUiState& state) const;

    // Numeric text editing state (separates displayed rounding from authored value; dirty flag prevents writeback on bare focus!)
    struct ScrubRootSnap {
        EntityId id = EntityId::invalid();
        SceneFrame beforeLocal{};
        SceneFrame beforePivot{};
    };
    u32                         editFieldId_             = kNumNone;
    std::string                 editBuffer_;
    size_t                      editCaret_               = 0;
    bool                        editDirty_               = false;
    bool                        editSelectAll_           = false;
    bool                        editFieldMixedBlank_     = false;
    f64                         editStartValue_          = 0.0;
    f64                         editSessionOrigValue_    = 0.0;
    bool                        editSessionMutated_      = false;
    EntityId                    editSessionEntity_       = EntityId::invalid();
    bool                        editSessionAffectsPivot_ = false;
    std::vector<ScrubRootSnap>  editSessionBeforeRoots_;
    std::vector<AttrEntitySnap> editSessionBeforeAttr_;
    MaterialRecord              editSessionBeforeMat_{};

    // Continuous label/field scrub state (1 Undo transaction on release, Escape reverts!)
    u32                         scrubFieldId_            = kNumNone;
    f32                         scrubStartMouseX_        = 0.0f;
    f32                         scrubStartMouseY_        = 0.0f;
    f32                         scrubPrevMouseX_         = 0.0f;
    f32                         scrubPrevMouseY_         = 0.0f;
    f64                         scrubAccumDip_           = 0.0;
    f64                         scrubCrossingStep_       = 1.0;
    f64                         scrubStartValue_         = 0.0;
    f64                         scrubLastValue_          = 0.0;
    EntityId                    scrubEntity_             = EntityId::invalid();
    SceneFrame scrubBeforeLocal_{};
    SceneFrame scrubBeforePivot_{};
    std::vector<ScrubRootSnap>  scrubBeforeRoots_;
    std::vector<AttrEntitySnap> scrubBeforeAttr_;
    bool                        scrubAffectsPivot_       = false;
    bool                        scrubMutated_            = false;
    MaterialRecord              scrubBeforeMat_{};
    u32                         pendingNumScrubField_    = kNumNone;
    f32                         pendingNumScrubStartX_   = 0.0f;
    f32                         pendingNumScrubStartY_   = 0.0f;
    bool                        suppressNextNumEditClick_ = false;

    // Enum/cycle button diagonal scrub state (1 Undo on release, Escape reverts!)
    u32                         enumScrubAct_            = 0u;
    f32                         enumScrubStartX_         = 0.0f;
    f32                         enumScrubStartY_         = 0.0f;
    f32                         enumScrubPrevX_          = 0.0f;
    f32                         enumScrubPrevY_          = 0.0f;
    f64                         enumScrubAccumDip_       = 0.0;
    i32                         enumScrubSlot_           = 0;
    i32                         enumScrubStartIdx_       = 0;
    bool                        enumScrubMutated_        = false;
    EntityId                    enumScrubEntity_         = EntityId::invalid();
    std::vector<AttrEntitySnap> enumScrubBeforeAttr_;
    MaterialRecord              enumScrubBeforeMat_{};
    bool                        suppressNextEnumClick_   = false;
    editor::PluginHost* pluginHost_   = nullptr;
    bool           browserDropValid_        = false;
    gpu::CursorKind desiredCursor_           = gpu::CursorKind::Arrow;
    gpu::CursorKind desiredStandaloneCursor_ = gpu::CursorKind::Arrow;

    // Cached Coordinate Manager & Attributes multi-selection queries (avoids O(N) / O(N*V) work per frame on 500k Ctrl+A!)
    mutable bool        coordCacheValid_     = false;
    mutable u64         coordCacheSelRev_    = 0;
    mutable u64         coordCacheStructRev_ = 0;
    mutable u64         coordCacheTransRev_  = 0;
    mutable u8          coordCacheSpace_     = 0;
    mutable bool        coordCachePivot_     = false;
    mutable u8          coordCacheUnit_      = 0;
    mutable u64         coordCacheCompHash_  = 0;
    mutable Vec3d       coordCachePos_{};
    mutable Vec3d       coordCacheRot_{};
    mutable Vec3d       coordCacheSize_{};

    mutable bool        multiMismatchValid_     = false;
    mutable u64         multiMismatchSelRev_    = 0;
    mutable u64         multiMismatchStructRev_ = 0;
    mutable bool        multiMismatchCached_    = false;

    bool             hasPendingStockBefore_ = false;
    StockAssetParams pendingStockBefore_{};
};

} // namespace frame::ui
