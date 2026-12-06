#include "ui/editor_ui.hpp"
#include "editor/plugin_host.hpp"

#include "editor/selection_tools.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace frame::ui {

namespace {

// Strict non-overlapping Action ID ranges
constexpr u32 kActBaseHost        = 100u;   // 100..299 -> EditorHostEvent
constexpr u32 kActTabBase         = 400u;   // 400..406 -> PanelTab
constexpr u32 kActFileOpenMenu    = 410u;
constexpr u32 kActFileSaveMenu    = 411u;
constexpr u32 kActToggleControl   = 412u;
constexpr u32 kActToggleDoc       = 413u;
constexpr u32 kActFoldAllTree     = 414u;
constexpr u32 kActMatAdd          = 415u;
constexpr u32 kActMatCleanup      = 416u;
constexpr u32 kActMatDup          = 417u;
constexpr u32 kActMatDel          = 418u;
constexpr u32 kActMatRename       = 419u;
constexpr u32 kActMatNormalY        = 420u;
constexpr u32 kActMatPreviewDrag    = 421u;
constexpr u32 kActMatAlphaModeCycle = 422u;
constexpr u32 kActTexPruneUnused    = 423u;
constexpr u32 kActMatSlotBase       = 430u;   // 430..437 -> texture slot 0..7
constexpr u32 kActMatPalBase      = 440u;   // 440..460 -> PAL[0..20]
constexpr u32 kActUnitDec         = 465u;
constexpr u32 kActUnitInc         = 466u;
constexpr u32 kActCurvesTogPos    = 467u;
constexpr u32 kActCurvesTogRot    = 468u;
constexpr u32 kActCurvesTogScl    = 469u;
constexpr u32 kActCurvesClose     = 470u;
constexpr u32 kActCurvesInterpCyc = 471u;
constexpr u32 kActCamBtn          = 472u;
constexpr u32 kActToggleUv        = 473u;
constexpr u32 kActCloseHelp       = 474u;
constexpr u32 kActDocEditToggle   = 475u;
constexpr u32 kActDocUndo         = 476u;
constexpr u32 kActDocRedo         = 477u;
constexpr u32 kActShaderCurv      = 478u;
constexpr u32 kActShaderQuadPatch = 479u;

// Attribute toggles / cycles
constexpr u32 kActSymToggleX      = 480u;
constexpr u32 kActSymToggleY      = 481u;
constexpr u32 kActSymToggleZ      = 482u;
constexpr u32 kActSymKeepToggle   = 483u;
constexpr u32 kActClnModeRadial   = 484u;
constexpr u32 kActClnModeMatrix   = 485u;
constexpr u32 kActClnModeObject   = 486u;
constexpr u32 kActClnUniformTog   = 487u;
constexpr u32 kActClnPickTarget   = 488u;
constexpr u32 kActLightKindCycle  = 489u;
constexpr u32 kActLightHelperTog  = 490u;
constexpr u32 kActCamRendererPT   = 491u;
constexpr u32 kActCamRendererVP   = 492u;
constexpr u32 kActCamRealtimeTog  = 493u;
constexpr u32 kActCamNavRtTog     = 494u;
constexpr u32 kActCamEnvOff       = 495u;
constexpr u32 kActCamEnvDefault   = 496u;
constexpr u32 kActCamEnvImage     = 497u;
constexpr u32 kActSplinePatchTog  = 498u;
constexpr u32 kActSplineModeCad   = 499u;
constexpr u32 kActSplineModeOrg   = 500u;
constexpr u32 kActSplineLodTog    = 501u;
constexpr u32 kActExtCapStart     = 502u;
constexpr u32 kActExtCapEnd       = 503u;
constexpr u32 kActLatAxisX        = 504u;
constexpr u32 kActLatAxisY        = 505u;
constexpr u32 kActLatAxisZ        = 506u;
constexpr u32 kActBoolSub         = 507u;
constexpr u32 kActBoolInt         = 508u;
constexpr u32 kActBoolUni         = 509u;
constexpr u32 kActUniteFastTog    = 510u;
constexpr u32 kActParamHwTypeCyc  = 511u;
constexpr u32 kActParamHwSizeCyc  = 512u;
constexpr u32 kActParamTextEdit   = 513u;
constexpr u32 kActCurvModeBend    = 514u;
constexpr u32 kActCurvModeGauss   = 515u;
constexpr u32 kActCurvRetopoTog   = 516u;
constexpr u32 kActMorphModeSolve  = 517u;
constexpr u32 kActMorphModeModel  = 518u;
constexpr u32 kActMorphModeEdit   = 519u;
constexpr u32 kActPhysicsToggle   = 520u;
constexpr u32 kActPhysicsReset    = 521u;
constexpr u32 kActTargetPick      = 522u;
constexpr u32 kActInstancePick    = 523u;
constexpr u32 kActUvFit           = 524u;
constexpr u32 kActUvPack          = 525u;
constexpr u32 kActUvRot90         = 526u;
constexpr u32 kActUvFlipU         = 527u;
constexpr u32 kActUvFlipV         = 528u;
constexpr u32 kActUvScaleDn       = 529u;
constexpr u32 kActUvScaleUp       = 530u;
constexpr u32 kActUvBoxReset      = 531u;
constexpr u32 kActUvBoxScaleDn    = 532u;
constexpr u32 kActUvBoxScaleUp    = 533u;
constexpr u32 kActUvBoxRot45      = 534u;
constexpr u32 kActPulleyProfBase  = 540u;   // 540..544 -> GT2/GT3/GT5/H3M/H5M
constexpr u32 kActPlantPresetBase = 550u;   // 550..565 -> 16 presets
constexpr u32 kActPaneOpenBase      = 570u;   // 570..573 -> viewport pane 0..3 open detached window
constexpr u32 kActExtStartTypeTog   = 574u;
constexpr u32 kActExtEndTypeTog     = 575u;
constexpr u32 kActStockCarPresetBase = 576u;  // 576..585 -> 10 carPaintPresets
constexpr u32 kActStockHumanMan     = 586u;
constexpr u32 kActStockHumanWoman   = 587u;
constexpr u32 kActStockHumanStand   = 588u;
constexpr u32 kActStockHumanSit     = 589u;
constexpr u32 kActStockHumanWalk    = 590u;
constexpr u32 kActCurvesMode1D      = 591u;
constexpr u32 kActCurvesMode2D      = 592u;
constexpr u32 kActCurvesMode3D      = 593u;
constexpr u32 kActPhysicsGroundTog  = 594u;
constexpr u32 kActExtCustomDirTog   = 595u;
constexpr u32 kActClnSurfDistCyc    = 596u;
constexpr u32 kActMenuBase        = 600u;   // 600..663 -> popup menu item index
constexpr u32 kActMenuUiBase      = 700u;   // custom menu internal ui actions
constexpr u32 kActMenuRenameEnt   = 701u;
constexpr u32 kActMenuAddPhys     = 702u;
constexpr u32 kActMenuRemCurv     = 703u;
constexpr u32 kActMenuRemMorph    = 704u;
constexpr u32 kActMenuRemPhys     = 705u;
constexpr u32 kActMenuRemQuadPatch = 707u;
constexpr u32 kActMenuClearMap    = 706u;
constexpr u32 kActMenuMapChBase   = 710u;   // 710..714 -> R,G,B,A,Luma
constexpr u32 kActMenuMatAssign   = 720u;
constexpr u32 kActMenuMatDup      = 721u;
constexpr u32 kActMenuMatRen      = 722u;
constexpr u32 kActMenuMatDel      = 723u;
constexpr u32 kActNumCtxSetKey    = 724u;
constexpr u32 kActNumCtxDelKey    = 725u;
constexpr u32 kActNumCtxShowCurves = 726u;
constexpr u32 kActMorphSelBase    = 730u;   // 730..761 -> select active morph pose 0..31
constexpr u32 kActMorphInterpBase = 762u;   // 762..793 -> cycle pose interp Lin/Arc/Spl 0..31
constexpr u32 kActMorphDelBase    = 794u;   // 794..825 -> delete morph pose 0..31
constexpr u32 kActProgWidgetBase  = 830u;   // 830..925 -> 32 declarative SceneControl widgets (3 slots each: dec/act/inc)
constexpr u32 kActMenuRecentBase  = 930u;   // 930..941 -> Recent Files MRU menu items

constexpr u32 kActNumEditBase     = 1000u;  // 1000 + NumericFieldId
constexpr u32 kActNumScrubBase    = 1200u;  // 1200 + NumericFieldId
constexpr u32 kActHslBarBase      = 1400u;  // 1400..1402 -> H, S, L bars
constexpr u32 kActMorphMoveUpBase = 1600u;  // 1600..1631 -> reorder morph pose up
constexpr u32 kActMorphMoveDnBase = 1640u;  // 1640..1671 -> reorder morph pose down
constexpr u32 kActPluginToggleBase = 1700u; // 1700..1731 -> toggle discovered plugin enabled
constexpr u32 kActPluginCmdBase    = 1740u; // 1740..1867 -> invoke plugin command (max 128)
constexpr u32 kActMatCardBase     = 2000u;  // 2000 + matIdx
constexpr u32 kActTexCardBase     = 5000u;  // 5000 + cardIdx (scene assets + 32 builtin)

constexpr u32 kActRowSelectBase   = 100000u;
constexpr u32 kActRowShowBase     = 200000u;
constexpr u32 kActRowFoldBase     = 300000u;
constexpr u32 kActRowEnableBase   = 400000u;
constexpr u32 kActRowTagMatBase   = 500000u;
constexpr u32 kActRowTagUvBase    = 600000u;
constexpr u32 kActRowTagMorphBase = 700000u;
constexpr u32 kActRowTagCurvBase  = 800000u;
constexpr u32 kActRowTagPhysBase  = 900000u;
constexpr u32 kActRowTagQuadPatchBase = 1000000u;

// Compact HTML-style numeric formatting (matches index.html compactNumberText!)
std::string fmtCompact(f64 v, int maxDecimals = 4) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 1e-7) return "0";
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*f", maxDecimals, v);
    std::string s(buf);
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

std::string fmtCount(u32 v) {
    std::string s = std::to_string(v);
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (i > 0 && ((s.size() - i) % 3 == 0)) out.push_back(' ');
        out.push_back(s[i]);
    }
    return out;
}

std::string truncStr(const std::string& s, size_t maxChars) {
    if (s.size() <= maxChars) return s;
    if (maxChars <= 1) return s.substr(0, maxChars);
    return s.substr(0, maxChars - 1) + "\xE2\x80\xA6"; // …
}

bool insideRect(f32 x, f32 y, Vec4f r) {
    return x >= r.x && x <= r.z && y >= r.y && y <= r.w;
}

bool canEntityDisable(EntityKind k) {
    switch (k) {
    case EntityKind::SplinePatch:
    case EntityKind::Extrude:
    case EntityKind::Lathe:
    case EntityKind::Sweep:
    case EntityKind::Boolean:
    case EntityKind::Unite:
    case EntityKind::Symmetry:
    case EntityKind::Cloner:
    case EntityKind::Camera:
    case EntityKind::Light:
    case EntityKind::Target:
        return true;
    default:
        return false;
    }
}

bool isSurfaceOff(render::ShadingMode m) {
    return m == render::ShadingMode::Wireframe ||
           m == render::ShadingMode::IsoparmsOnly ||
           m == render::ShadingMode::Off;
}

bool isLinesOff(render::ShadingMode m) {
    return m == render::ShadingMode::Solid ||
           m == render::ShadingMode::Render ||
           m == render::ShadingMode::Off;
}

bool isLinesWire(render::ShadingMode m) {
    return m == render::ShadingMode::SolidWire ||
           m == render::ShadingMode::Wireframe ||
           m == render::ShadingMode::RenderWire;
}

// Exact 2x8 Plant preset layout matching index.html FramePlants.presetButtons
struct PlantPresetBtn {
    plants::PlantPreset preset;
    IconId              icon;
};
constexpr std::array<PlantPresetBtn, 16> kPlantPresetButtons = {{
    {plants::PlantPreset::Spruce,    IconId::PlantSpruce},
    {plants::PlantPreset::Pine,      IconId::PlantPine},
    {plants::PlantPreset::Oak,       IconId::PlantOak},
    {plants::PlantPreset::Birch,     IconId::PlantBirch},
    {plants::PlantPreset::Poplar,    IconId::PlantPoplar},
    {plants::PlantPreset::Palm,      IconId::PlantPalm},
    {plants::PlantPreset::Bush,      IconId::PlantBush},
    {plants::PlantPreset::Willow,    IconId::PlantWillow},
    {plants::PlantPreset::Fern,      IconId::PlantFern},
    {plants::PlantPreset::Shrub,     IconId::PlantShrub},
    {plants::PlantPreset::Grass,     IconId::PlantGrass},
    {plants::PlantPreset::TallGrass, IconId::PlantTallGrass},
    {plants::PlantPreset::Daisy,     IconId::PlantDaisy},
    {plants::PlantPreset::Poppy,     IconId::PlantPoppy},
    {plants::PlantPreset::Lavender,  IconId::PlantLavender},
    {plants::PlantPreset::Iris,      IconId::PlantIris},
}};

} // namespace

// =============================================================================
// Public helpers & state lifecycle
// =============================================================================

void EditorUi::resetForNewScene() {
    browserScrollRows_   = 0.0;
    panelScrollDip_      = 0.0f;
    matListScrollDip_    = 0.0f;
    texGridScrollDip_    = 0.0f;
    activeMaterial_      = 0;
    activeMapSlot_       = 0;
    editFieldId_         = kNumNone;
    scrubFieldId_        = kNumNone;
    hslBarDragging_      = -1;
    textEditMode_        = TextEditMode::None;
    textEditEntity_      = EntityId::invalid();
    textEditBuffer_.clear();
    browserDragging_     = false;
    browserDragEntity_   = EntityId::invalid();
    assetDragging_       = false;
    assetDragKind_       = DragAssetKind::None;
    treePainting_        = false;
    timelineDragging_    = false;
    curvesSelTrack_      = -1;
    curvesSelKey_        = -1;
    curvesDragKind_      = 0u;
    curvesBeforeTracks_.clear();
    numCtxFieldId_       = 0u;
    selectedTagKind_     = SelectedTagKind::None;
    selectedTagOwner_    = EntityId::invalid();
    closeContextMenu();
    uvPan_               = {0.0f, 0.0f};
    uvZoom_              = 1.0f;
    uvSelectedIsland_    = kInvalidU32;
    uvSelectedMeshIdx_   = kInvalidU32;
    uvPanning_           = false;
    uvDraggingIsland_    = false;
    hasUvBeforeSnapshot_ = false;
    collapsedEntityRaw_.clear();
    treeAllFolded_       = false;
    foldSnapshotRaw_.clear();
    treeRows_.clear();
    treeDirty_           = true;
}

Vec4f EditorUi::viewportRectPx(u32 winW, u32 winH, f32 effUiScale, bool hideUi) const {
    const f32 W = static_cast<f32>(std::max(winW, 1u));
    const f32 H = static_cast<f32>(std::max(winH, 1u));
    if (hideUi) return {0.0f, 0.0f, W, H};

    const f32 panelW  = std::min(std::round(kSidebarWidthDip * effUiScale), W * 0.6f);
    const f32 curvesH = showCurves_ ? std::min(std::round(curvesHeightDip_ * effUiScale), H * 0.65f) : 0.0f;
    const f32 vpW     = std::max(1.0f, W - panelW);
    const f32 vpH     = std::max(1.0f, H - curvesH);
    return {0.0f, 0.0f, vpW, vpH};
}

void EditorUi::showToast(std::string msg, f64 durationSec) {
    toastText_      = std::move(msg);
    toastExpireSec_ = Clock::nowSeconds() + durationSec;
}

void EditorUi::beginRenameSelectedEntity(const SceneStore& scene) {
    const EntityId sel = scene.selectedEntity();
    if (!sel.isValid() || !scene.isAlive(sel)) return;
    editFieldId_    = kNumNone;
    editingDoc_     = false;
    textEditMode_   = TextEditMode::RenameEntity;
    textEditEntity_ = sel;
    textEditBuffer_ = scene.names()[scene.toDense(sel)];
}

bool EditorUi::takeUvBeforeSnapshot(CanonicalMesh& outBefore) {
    if (!hasUvBeforeSnapshot_) return false;
    outBefore = std::move(uvBeforeMeshSnapshot_);
    hasUvBeforeSnapshot_ = false;
    return true;
}

void EditorUi::cycleDisplayUnit() {
    displayUnit_ = static_cast<DisplayUnit>((static_cast<u32>(displayUnit_) + 1u) % 7u);
}

void EditorUi::stepDisplayUnit(int delta) {
    const int cur = static_cast<int>(displayUnit_);
    displayUnit_ = static_cast<DisplayUnit>(std::clamp(cur + delta, 0, 6));
}

u32 EditorUi::entityPaletteColor(const SceneStore& scene, u32 denseSlot) {
    const EntityId eid = scene.entityIds()[denseSlot];
    if (scene.entityError(eid) != nullptr) return packRgba8(244, 92, 92, 255); // Error overrides name in red (AGENTS.md!)
    const EntityKind k = scene.kinds()[denseSlot];
    switch (k) {
    case EntityKind::Group:       return palette::kGroup;
    case EntityKind::Mesh:        return palette::kMesh;
    case EntityKind::Instance:
    case EntityKind::Symmetry:
    case EntityKind::Cloner:      return palette::kDistribution;
    case EntityKind::Light:       return palette::kLight;
    case EntityKind::Camera:      return palette::kCamera;
    case EntityKind::Target:      return palette::kTarget;
    case EntityKind::Spline:
    case EntityKind::ParamSpline: return palette::kCurve;
    case EntityKind::SplinePatch: return palette::kPatch;
    case EntityKind::Extrude:
    case EntityKind::Lathe:
    case EntityKind::Sweep:
    case EntityKind::Boolean:
    case EntityKind::Unite:       return palette::kOperation;
    case EntityKind::ParamSolid:  return palette::kPrimitive;
    case EntityKind::Plant:
    case EntityKind::StockAsset:  return palette::kAsset;
    }
    (void)eid;
    return palette::kMesh;
}

void EditorUi::openMenu(f32 xPx, f32 yPx, std::string owner, std::vector<PopupMenuItem> items) {
    menuItems_.clear();
    for (auto& it : items) {
        if (!it.enabled) continue;
        menuItems_.push_back(std::move(it));
    }
    if (menuItems_.empty()) {
        closeContextMenu();
        return;
    }
    menuOpen_  = true;
    menuPosPx_ = {xPx, yPx};
    menuOwner_ = std::move(owner);
}

void EditorUi::openViewportContextMenu(f32 mouseX, f32 mouseY, const SceneStore& scene, mesh_edit::EditMode editMode) {
    const EntityId sel = scene.selectedEntity();
    if (!sel.isValid() || !scene.isAlive(sel)) return;
    const EntityKind k = scene.kinds()[scene.toDense(sel)];
    menuContextEntity_ = sel;

    std::vector<PopupMenuItem> items;
    if (k == EntityKind::Spline || k == EntityKind::ParamSpline || k == EntityKind::SplinePatch) {
        items.push_back({"Outline",               EditorHostEvent::SplineOutline});
        items.push_back({"Bevel",                 EditorHostEvent::SplineBevel});
        items.push_back({"Soft / Hard",           EditorHostEvent::SplineToggleSmooth});
        items.push_back({"Equal Tangents",        EditorHostEvent::SplineEqualHandles});
        items.push_back({"Subdivide Segment",     EditorHostEvent::SplineSubdivideSeg});
        items.push_back({"Extrude Segment",       EditorHostEvent::SplineExtrudeSeg});
        items.push_back({"Toggle Border",         EditorHostEvent::SplineToggleBorder});
        items.push_back({"Line Cut",              EditorHostEvent::ToggleSplineLineCut});
        items.push_back({"Connect / To Editable (C)", EditorHostEvent::ConnectOrMakeEditable});
        items.push_back({"Delete",                EditorHostEvent::SplineDeleteSel});
    } else if (editMode != mesh_edit::EditMode::Object && k == EntityKind::Mesh) {
        items.push_back({"Line Cut",              EditorHostEvent::ToggleMeshLineCut});
        if (editMode == mesh_edit::EditMode::Vertex) {
            items.push_back({"Loop Selection",    EditorHostEvent::MeshSelectLoop});
            items.push_back({"Soft Selection",    EditorHostEvent::ToggleSoftSelection});
        } else if (editMode == mesh_edit::EditMode::Edge) {
            items.push_back({"Bridge",            EditorHostEvent::MeshBridge});
            items.push_back({"Loop Selection",    EditorHostEvent::MeshSelectLoop});
        }
        items.push_back({"Close Polygonal Hole",  EditorHostEvent::MeshCloseHole});
        items.push_back({"Extrude (E)",           EditorHostEvent::ComponentExtrude});
        items.push_back({"Select Connected",      EditorHostEvent::MeshSelectIsland});
        items.push_back({"Invert Selection (I)",  EditorHostEvent::MeshInvertSelection});
        items.push_back({"Delete",                EditorHostEvent::ComponentDelete});
    } else {
        items.push_back({"Group",                 EditorHostEvent::GroupSelected});
        if (!scene.childrenOf(sel).empty()) {
            items.push_back({"Select children",   EditorHostEvent::SelectChildren});
            items.push_back({"Ungroup",           EditorHostEvent::UngroupSelected});
        }
        items.push_back({"Connect / To Editable (C)", EditorHostEvent::ConnectOrMakeEditable});
        items.push_back({"Duplicate (Ctrl+D)",    EditorHostEvent::DuplicateSelected});
        if (k == EntityKind::Mesh || k == EntityKind::Spline || k == EntityKind::SplinePatch) {
            items.push_back({"Morph Tag",         EditorHostEvent::MorphAddTag});
        }
        if (k == EntityKind::Mesh) {
            items.push_back({"Curvature Tag",     EditorHostEvent::CurvatureAttachToggle});
            items.push_back({"Quad Patch Tag",    EditorHostEvent::QuadPatchAttachToggle});
            items.push_back({"To Spline Patch",   EditorHostEvent::ConvertToSplinePatch});
        }
        items.push_back({"Delete",                EditorHostEvent::DeleteSelected});
    }
    openMenu(mouseX, mouseY, "viewport", std::move(items));
}

// =============================================================================
// Virtualized Hierarchical Objects Browser Cache
// =============================================================================

void EditorUi::ensureTreeCache(const SceneStore& scene) {
    const u32 n = scene.count();
    if (!treeDirty_ && cachedTreeRev_ == scene.structureRevision()) return;

    treeDirty_     = false;
    cachedTreeRev_ = scene.structureRevision();
    treeRows_.clear();
    if (n == 0) {
        flatFastPath_ = false;
        return;
    }

    const auto& parents = scene.parentSlots();
    const auto& eids    = scene.entityIds();

    // Fast O(N) check: only use flat zero-allocation view when the scene is truly flat (zero parent links & no custom order)!
    bool anyHierarchy = scene.hasCustomSiblingOrder();
    if (!anyHierarchy) {
        for (u32 i = 0; i < n; ++i) {
            if (parents[i] != kInvalidU32 && parents[i] < n) {
                anyHierarchy = true;
                break;
            }
        }
    }
    if (!anyHierarchy) {
        flatFastPath_ = true;
        return;
    }

    flatFastPath_ = false;

    // Flat CSR (Compressed Sparse Row) tree adjacency — zero per-node heap allocations, fast at 500k+ entities!
    std::vector<u32> childCount(n, 0u);
    u32 rootCount = 0u;
    for (u32 i = 0; i < n; ++i) {
        if (parents[i] != kInvalidU32 && parents[i] < n) {
            ++childCount[parents[i]];
        } else {
            ++rootCount;
        }
    }

    std::vector<u32> childOffset(n + 1u, 0u);
    for (u32 i = 0; i < n; ++i) childOffset[i + 1u] = childOffset[i] + childCount[i];
    std::vector<u32> childSlots(childOffset[n]);
    std::vector<u32> cursor = childOffset;
    std::vector<u32> roots;
    roots.reserve(rootCount);
    for (u32 i = 0; i < n; ++i) {
        if (parents[i] != kInvalidU32 && parents[i] < n) {
            childSlots[cursor[parents[i]]++] = i;
        } else {
            roots.push_back(i);
        }
    }

    if (scene.hasCustomSiblingOrder()) {
        auto cmp = [&](u32 a, u32 b) { return scene.siblingOrderOf(eids[a]) < scene.siblingOrderOf(eids[b]); };
        std::stable_sort(roots.begin(), roots.end(), cmp);
        for (u32 i = 0; i < n; ++i) {
            const u32 b = childOffset[i], e = childOffset[i + 1u];
            if (e - b > 1u) std::stable_sort(childSlots.begin() + b, childSlots.begin() + e, cmp);
        }
    }

    // Iterative DFS skipping collapsed subtrees in O(1) per collapsed branch!
    treeRows_.reserve(std::min<u32>(n, 65536u));
    struct StackItem { u32 slot; u16 indent; };
    std::vector<StackItem> stack;
    stack.reserve(roots.size() + 64u);
    for (size_t ri = roots.size(); ri > 0; --ri) {
        stack.push_back({roots[ri - 1u], 0u});
    }
    while (!stack.empty()) {
        const auto [slot, indent] = stack.back();
        stack.pop_back();
        const u32 b = childOffset[slot], e = childOffset[slot + 1u];
        const bool hasKids  = (e > b);
        const bool expanded = !hasKids || !collapsedEntityRaw_.contains(eids[slot].raw);
        treeRows_.push_back(BrowserRow{slot, indent, hasKids, expanded});
        if (hasKids && expanded && indent < 32u) {
            for (u32 ci = e; ci > b; --ci) {
                stack.push_back({childSlots[ci - 1u], static_cast<u16>(indent + 1u)});
            }
        }
    }
}

void EditorUi::scrollToSelected(const SceneStore& scene) {
    const EntityId sel = scene.selectedEntity();
    if (!sel.isValid() || !scene.isAlive(sel)) return;
    ensureTreeCache(scene);
    const u32 targetSlot = scene.toDense(sel);
    u32 rowIdx = targetSlot;
    if (!flatFastPath_) {
        for (size_t i = 0; i < treeRows_.size(); ++i) {
            if (treeRows_[i].denseSlot == targetSlot) { rowIdx = static_cast<u32>(i); break; }
        }
    }
    const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
    const f64 maxScroll = std::max(0.0, static_cast<f64>(totalRows) - static_cast<f64>(browserVisibleRows_));
    browserScrollRows_ = std::clamp(static_cast<f64>(rowIdx) - static_cast<f64>(browserVisibleRows_) * 0.35, 0.0, maxScroll);
}

// =============================================================================
// UTF-8 Caret, Display Zero Tolerance & Coordinate / Material / Attribute Helpers
// =============================================================================

namespace {

size_t utf8PrevChar(const std::string& s, size_t pos) {
    if (pos == 0 || s.empty()) return 0;
    size_t i = std::min(pos, s.size()) - 1;
    while (i > 0 && (static_cast<u8>(s[i]) & 0xC0u) == 0x80u) --i;
    return i;
}

size_t utf8NextChar(const std::string& s, size_t pos) {
    if (pos >= s.size()) return s.size();
    size_t i = pos + 1;
    while (i < s.size() && (static_cast<u8>(s[i]) & 0xC0u) == 0x80u) ++i;
    return i;
}

std::string withCaretMarker(const std::string& s, size_t caret) {
    const size_t c = std::min(caret, s.size());
    return s.substr(0, c) + "|" + s.substr(c);
}

// Display-only zero tolerance (16 machine epsilons at vector scale; never mutates underlying authored value!)
f64 clampDisplayZero(f64 v, f64 scaleRef) {
    const f64 tol = 16.0 * std::numeric_limits<f64>::epsilon() * std::max(scaleRef, 1.0);
    return (std::abs(v) <= tol) ? 0.0 : v;
}

f64 numericWheelArrowStep(u32 fieldId, f64 curVal, f64 unitScale) {
    if (fieldId >= 1u && fieldId <= 3u) return std::max(1.0, std::pow(10.0, std::floor(std::log10(std::max(std::abs(curVal), unitScale * 0.01))) - 1.0));
    if (fieldId >= 4u && fieldId <= 6u) return 1.0; // 1 deg
    if (fieldId >= 7u && fieldId <= 9u) return std::max(1.0, unitScale * 0.01);
    if (fieldId == 16u || fieldId == 20u) return 0.05; // IOR / SSS radius
    if (fieldId == 10u) return 5.0; // Hue
    if (fieldId >= 10u && fieldId <= 23u) return 1.0; // Material %
    return 1.0;
}

// Computes true oriented (Object) or world-aligned (World) bounding box size in scene meters for selected entity/components
bool measureSelectedTrueSizeMeters(const SceneStore& scene,
                                   EntityId sel,
                                   editor::CoordSpace space,
                                   std::span<const CanonicalMesh> meshes,
                                   const mesh_edit::ComponentSelection* compSel,
                                   Vec3d& outSizeMeters) {
    if (!sel.isValid() || !scene.isAlive(sel)) return false;
    const u32 slot = scene.toDense(sel);
    const Mat4d& world = scene.worldTransforms()[slot];

    Mat4d basis = Mat4d::identity();
    if (space == editor::CoordSpace::Object) {
        basis = Mat4d::polarDecomposeBasis(world);
    }
    const Vec3d axX{basis.m[0], basis.m[1], basis.m[2]};
    const Vec3d axY{basis.m[4], basis.m[5], basis.m[6]};
    const Vec3d axZ{basis.m[8], basis.m[9], basis.m[10]};

    Vec3d mn{+1e30, +1e30, +1e30};
    Vec3d mx{-1e30, -1e30, -1e30};
    bool anyPt = false;
    auto pushWorldPt = [&](Vec3d wp) {
        const Vec3d p{dot(wp, axX), dot(wp, axY), dot(wp, axZ)};
        mn.x = std::min(mn.x, p.x); mn.y = std::min(mn.y, p.y); mn.z = std::min(mn.z, p.z);
        mx.x = std::max(mx.x, p.x); mx.y = std::max(mx.y, p.y); mx.z = std::max(mx.z, p.z);
        anyPt = true;
    };

    const u32 mIdx = scene.meshIndices()[slot];
    if (mIdx < meshes.size() && !meshes[mIdx].positions.empty()) {
        const CanonicalMesh& cm = meshes[mIdx];
        if (compSel && (!compSel->vertices.empty() || !compSel->edges.empty() || !compSel->faces.empty())) {
            for (u32 vi : compSel->vertices) {
                if (vi < cm.positions.size()) {
                    const Vec3f& p = cm.positions[vi];
                    pushWorldPt(world.transformPoint({p.x, p.y, p.z}));
                }
            }
            for (u32 fi : compSel->faces) {
                if (fi * 3 + 2 < cm.indices.size()) {
                    for (u32 k = 0; k < 3; ++k) {
                        const Vec3f& p = cm.positions[cm.indices[fi * 3 + k]];
                        pushWorldPt(world.transformPoint({p.x, p.y, p.z}));
                    }
                }
            }
        }
        if (!anyPt) {
            for (const Vec3f& p : cm.positions) {
                pushWorldPt(world.transformPoint({p.x, p.y, p.z}));
            }
        }
    } else if (const SplineNodeData* sd = scene.splineData(sel); sd && !sd->cage.vertices.empty()) {
        for (const auto& v : sd->cage.vertices) {
            pushWorldPt(world.transformPoint(v.pos));
        }
    }

    if (!anyPt) return false;
    outSizeMeters = {std::max(0.0, mx.x - mn.x), std::max(0.0, mx.y - mn.y), std::max(0.0, mx.z - mn.z)};
    return true;
}

} // namespace

void EditorUi::ensureEditableMaterial(SceneStore& scene, editor::CommandBus& bus) {
    (void)bus;
    if (activeMaterial_ >= scene.materials().size()) return;
    const bool isLiveDrag = (scrubFieldId_ != kNumNone) || (hslBarDragging_ >= 0);
    if (isLiveDrag) {
        if (!matAutoSplitActive_) {
            const auto sel = scene.selectedEntities();
            std::vector<std::pair<EntityId, u32>> beforeAssigns;
            const u32 tempId = scene.beginAutoSplitMaterialEdit(activeMaterial_, sel, beforeAssigns);
            if (tempId != kInvalidU32) {
                matAutoSplitActive_        = true;
                matAutoSplitOrigId_        = activeMaterial_;
                matAutoSplitTempId_        = tempId;
                matAutoSplitBeforeAssigns_ = std::move(beforeAssigns);
                activeMaterial_            = tempId;
            }
        }
        return;
    }
    // One-shot edit (typed value, wheel nudge, toggle button, map slot drop):
    // Auto-split if Default OR shared with other non-selected entities!
    const auto sel = scene.selectedEntities();
    const bool isDef = scene.isDefaultMaterial(activeMaterial_);
    u32 selUsing = 0u;
    for (EntityId eid : sel) {
        if (!scene.isAlive(eid)) continue;
        const u32 curM = scene.materialIds()[scene.toDense(eid)];
        if (curM == activeMaterial_ || (isDef && curM == kInvalidU32)) ++selUsing;
    }
    const bool sharedWithOthers = (selUsing > 0u) && (scene.countMaterialUsers(activeMaterial_) > selUsing);
    if (isDef || sharedWithOthers) {
        MaterialRecord cloned = scene.materials()[activeMaterial_];
        cloned.uid  = Guid128{};
        cloned.name = "mat" + std::to_string(scene.materials().size());
        activeMaterial_ = scene.addMaterialWithUndo(std::move(cloned));
        if (!sel.empty()) {
            scene.setEntityMaterialWithUndo(sel, activeMaterial_);
        }
    }
}

void EditorUi::readSelectedCoords(const SceneStore& scene,
                                  editor::CoordSpace space,
                                  bool pivotEdit,
                                  Vec3d& outPos,
                                  Vec3d& outRotDeg,
                                  Vec3d& outSize,
                                  std::span<const CanonicalMesh> meshes,
                                  const mesh_edit::ComponentSelection* compSel) const {
    outPos    = {0.0, 0.0, 0.0};
    outRotDeg = {0.0, 0.0, 0.0};
    outSize   = {0.0, 0.0, 0.0};

    const EntityId sel = scene.selectedEntity();
    if (!sel.isValid() || !scene.isAlive(sel)) return;
    const u32 slot = scene.toDense(sel);

    Mat4d frame = Mat4d::identity();
    if (pivotEdit) {
        frame = (space == editor::CoordSpace::World)
                    ? Mat4d::mulAffine(scene.worldTransforms()[slot], scene.localPivots()[slot])
                    : scene.localPivots()[slot];
    } else {
        frame = (space == editor::CoordSpace::World)
                    ? scene.worldTransforms()[slot]
                    : scene.localTransforms()[slot];
    }

    const f64 uScale = displayUnitScale(displayUnit_);
    const Vec3d rawPos = frame.translationVec();
    const Vec3d rawRot = Mat4d::extractEulerXYZ(frame) * (180.0 / kPiD);
    Vec3d sizeM{};
    if (!measureSelectedTrueSizeMeters(scene, sel, space, meshes, compSel, sizeM)) {
        sizeM = frame.columnLengths();
    }

    const f64 posScaleRef = std::max({length(rawPos), length(sizeM), 1.0});
    outPos = {
        clampDisplayZero(rawPos.x, posScaleRef) * uScale,
        clampDisplayZero(rawPos.y, posScaleRef) * uScale,
        clampDisplayZero(rawPos.z, posScaleRef) * uScale
    };
    outRotDeg = {
        clampDisplayZero(rawRot.x, 360.0),
        clampDisplayZero(rawRot.y, 360.0),
        clampDisplayZero(rawRot.z, 360.0)
    };
    const f64 szScaleRef = std::max(length(sizeM), 1.0);
    outSize = {
        clampDisplayZero(sizeM.x, szScaleRef) * uScale,
        clampDisplayZero(sizeM.y, szScaleRef) * uScale,
        clampDisplayZero(sizeM.z, szScaleRef) * uScale
    };
}

void EditorUi::applyCoordField(SceneStore& scene,
                               editor::CommandBus& bus,
                               editor::CoordSpace space,
                               bool pivotEdit,
                               u32 fieldId,
                               f64 newValue,
                               bool recordUndo,
                               std::span<const CanonicalMesh> meshes,
                               const mesh_edit::ComponentSelection* compSel) {
    const EntityId sel = scene.selectedEntity();
    if (!sel.isValid() || !scene.isAlive(sel)) return;
    const u32 slot = scene.toDense(sel);

    const Mat4d origFrame = pivotEdit
        ? ((space == editor::CoordSpace::World)
               ? Mat4d::mulAffine(scene.worldTransforms()[slot], scene.localPivots()[slot])
               : scene.localPivots()[slot])
        : ((space == editor::CoordSpace::World)
               ? scene.worldTransforms()[slot]
               : scene.localTransforms()[slot]);

    Mat4d targetFrame = origFrame;
    const f64 invUnit = 1.0 / displayUnitScale(displayUnit_);

    if (fieldId >= kPosX && fieldId <= kPosZ) {
        // Position edit: mutate ONLY translation column -> 100% preserves affine shear, reflection & non-uniform scale!
        const f64 meters = newValue * invUnit;
        if (fieldId == kPosX) targetFrame.m[12] = meters;
        if (fieldId == kPosY) targetFrame.m[13] = meters;
        if (fieldId == kPosZ) targetFrame.m[14] = meters;
    } else if (fieldId >= kRotX && fieldId <= kRotZ) {
        // Rotation edit: polar decompose M3x3 = R_old * U_stretch -> R_new * U_stretch (100% preserves affine shear!)
        Vec3d rotDeg = Mat4d::extractEulerXYZ(origFrame) * (180.0 / kPiD);
        if (fieldId == kRotX) rotDeg.x = newValue;
        if (fieldId == kRotY) rotDeg.y = newValue;
        if (fieldId == kRotZ) rotDeg.z = newValue;

        Mat4d lin = origFrame;
        lin.m[12] = lin.m[13] = lin.m[14] = 0.0;
        const Mat4d rOld = Mat4d::polarDecomposeBasis(lin);
        const Mat4d uStretch = pivotEdit ? Mat4d::identity() : Mat4d::mulAffine(Mat4d::inverseAffine(rOld), lin);
        const Mat4d rNew = Mat4d::trs({0.0, 0.0, 0.0}, rotDeg * (kPiD / 180.0), {1.0, 1.0, 1.0});
        targetFrame = Mat4d::mulAffine(rNew, uStretch);
        targetFrame.m[12] = origFrame.m[12];
        targetFrame.m[13] = origFrame.m[13];
        targetFrame.m[14] = origFrame.m[14];
    } else if (fieldId >= kSclX && fieldId <= kSclZ && !pivotEdit) {
        // Size edit: compute positive differential scale ratio relative to measured true size (preserves affine shear!)
        Vec3d curSizeM{};
        if (!measureSelectedTrueSizeMeters(scene, sel, space, meshes, compSel, curSizeM)) {
            curSizeM = origFrame.columnLengths();
        }
        const f64 targetM = std::max(newValue * invUnit, 1e-6);
        const int axis = static_cast<int>(fieldId - kSclX);
        const f64 curAxis = (axis == 0) ? curSizeM.x : (axis == 1 ? curSizeM.y : curSizeM.z);
        if (curAxis > 1e-9) {
            const f64 ratio = std::clamp(targetM / curAxis, 1e-4, 1e6);
            Vec3d sv{1.0, 1.0, 1.0};
            if (axis == 0) sv.x = ratio;
            if (axis == 1) sv.y = ratio;
            if (axis == 2) sv.z = ratio;
            const Mat4d scaleM = Mat4d::scale(sv);
            if (space == editor::CoordSpace::World) {
                const Vec3d pivW = origFrame.translationVec();
                const Mat4d worldDelta = Mat4d::mulAffine(Mat4d::translation(pivW),
                                                          Mat4d::mulAffine(scaleM, Mat4d::translation(pivW * -1.0)));
                targetFrame = Mat4d::mulAffine(worldDelta, origFrame);
            } else {
                // Scale along object polar axes around object pivot preserving shear
                Mat4d lin = origFrame;
                lin.m[12] = lin.m[13] = lin.m[14] = 0.0;
                const Mat4d rBasis = Mat4d::polarDecomposeBasis(lin);
                const Mat4d sInObj = Mat4d::mulAffine(rBasis, Mat4d::mulAffine(scaleM, Mat4d::inverseAffine(rBasis)));
                targetFrame = Mat4d::mulAffine(sInObj, lin);
                targetFrame.m[12] = origFrame.m[12];
                targetFrame.m[13] = origFrame.m[13];
                targetFrame.m[14] = origFrame.m[14];
            }
        }
    } else {
        return;
    }

    if (pivotEdit) {
        Mat4d newLocalPivot = targetFrame;
        if (space == editor::CoordSpace::World) {
            newLocalPivot = Mat4d::mulAffine(Mat4d::inverseAffine(scene.worldTransforms()[slot]), targetFrame);
        }
        bus.dispatch("transform.setPivot", {{"entity", sel}, {"pivot", newLocalPivot}, {"recordUndo", recordUndo}});
    } else {
        Mat4d newLocal = targetFrame;
        if (space == editor::CoordSpace::World) {
            const u32 pSlot = scene.parentSlots()[slot];
            if (pSlot != kInvalidU32) {
                newLocal = Mat4d::mulAffine(Mat4d::inverseAffine(scene.worldTransforms()[pSlot]), targetFrame);
            }
        }
        bus.dispatch("transform.setLocal", {{"entity", sel}, {"matrix", newLocal}, {"recordUndo", recordUndo}});
    }
}

void EditorUi::applyMaterialField(SceneStore& scene,
                                  editor::CommandBus& bus,
                                  u32 fieldId,
                                  f64 newValue,
                                  bool recordUndo) {
    if (activeMaterial_ >= scene.materials().size()) return;
    auto mutateRecord = [&](MaterialRecord& m) -> bool {
        switch (fieldId) {
        case kMatHue:      m.h           = std::fmod(std::fmod(newValue, 360.0) + 360.0, 360.0); return true;
        case kMatSat:      m.s           = std::clamp(newValue, 0.0, 100.0); return true;
        case kMatLit:      m.l           = std::clamp(newValue, 0.0, 100.0); return true;
        case kMatEmm:      m.emm         = std::clamp(newValue, 0.0, 10000.0); return true;
        case kMatRough:    m.rough       = std::clamp(newValue, 0.0, 100.0); return true;
        case kMatMetal:    m.metal       = std::clamp(newValue, 0.0, 100.0); return true;
        case kMatOpac:     m.opac        = std::clamp(newValue, 0.0, 100.0); return true;
        case kMatBump:     m.bump        = std::clamp(newValue, 0.0, 500.0); return true;
        case kMatIor:      m.ior         = std::clamp(newValue, 1.0, 4.0); return true;
        case kMatSss:      m.sss         = std::clamp(newValue, 0.0, 100.0); return true;
        case kMatSssRad:   m.sssRadius   = std::clamp(newValue, 0.001, 1000.0); return true;
        case kMatAoStr:    m.aoStrength  = std::clamp(newValue, 0.0, 100.0); return true;
        case kMatAlphaCut: m.alphaCutoff = std::clamp(newValue, 0.0, 100.0); return true;
        case kMatHtBump:   m.heightBump  = std::clamp(newValue, 0.0, 500.0); return true;
        default: return false;
        }
    };

    // P1-03: One-shot edits group Auto-Split + assignment + property update + optional rejoin into ONE Undo entry!
    if (recordUndo && !matAutoSplitActive_) {
        const u32 origId = activeMaterial_;
        const auto sel = scene.selectedEntities();
        std::vector<std::pair<EntityId, u32>> beforeAssigns;
        const u32 tempId = scene.beginAutoSplitMaterialEdit(origId, sel, beforeAssigns);
        if (tempId != kInvalidU32) {
            MaterialRecord m = scene.materials()[tempId];
            if (!mutateRecord(m)) {
                scene.rollbackAutoSplitMaterialEdit(tempId, beforeAssigns);
                return;
            }
            scene.updateMaterial(tempId, m);
            activeMaterial_ = scene.commitAutoSplitMaterialEdit(tempId, origId, beforeAssigns);
            return;
        }
        const MaterialRecord beforeMat = scene.materials()[origId];
        MaterialRecord afterMat = beforeMat;
        if (!mutateRecord(afterMat)) return;
        scene.updateMaterial(origId, afterMat);
        const u32 matchId = scene.findIdenticalMaterial(origId, true);
        if (matchId == kInvalidU32 || scene.isDefaultMaterial(origId)) {
            scene.updateMaterialWithUndo(origId, beforeMat, afterMat);
            return;
        }
        // Single Undo entry for value change + deduplicating rejoin to existing identical material
        std::vector<std::pair<Guid128, u32>> reassignedEnts;
        for (u32 i = 0; i < scene.count(); ++i) {
            if (scene.materialIds()[i] == origId) {
                reassignedEnts.emplace_back(scene.guids()[i], origId);
                scene.setEntityMaterial(scene.entityIds()[i], matchId);
            }
        }
        scene.updateMaterial(origId, beforeMat);
        const u32 finalMatId = (matchId > origId) ? (matchId - 1u) : matchId;
        const u32 removedIdx = origId;
        HistoryEntry he{};
        he.label = "Edit & Rejoin Material";
        HistoryCustomOp op{};
        op.approxBytes = sizeof(MaterialRecord) * 2u + reassignedEnts.size() * 24u;
        op.undoFn = [s = &scene, removedIdx, beforeMat, reassignedEnts]() {
            auto& mats = s->materialsMut();
            const u32 ins = std::min(removedIdx, static_cast<u32>(mats.size()));
            mats.insert(mats.begin() + ins, beforeMat);
            for (u32 i = 0; i < s->count(); ++i) {
                const u32 cur = s->materialIds()[i];
                if (cur != kInvalidU32 && cur >= ins) s->setEntityMaterial(s->entityIds()[i], cur + 1u);
            }
            for (const auto& [g, oldM] : reassignedEnts) {
                const EntityId eid = s->findByGuid(g);
                if (eid.isValid() && s->isAlive(eid)) s->setEntityMaterial(eid, oldM);
            }
            s->bumpMaterialRevision();
        };
        op.redoFn = [s = &scene, removedIdx, finalMatId, reassignedEnts]() {
            auto& mats = s->materialsMut();
            if (removedIdx < mats.size() && !s->isDefaultMaterial(removedIdx)) {
                mats.erase(mats.begin() + removedIdx);
                for (u32 i = 0; i < s->count(); ++i) {
                    const u32 cur = s->materialIds()[i];
                    if (cur == removedIdx) s->setEntityMaterial(s->entityIds()[i], finalMatId);
                    else if (cur != kInvalidU32 && cur > removedIdx) s->setEntityMaterial(s->entityIds()[i], cur - 1u);
                }
            }
            for (const auto& [g, _] : reassignedEnts) {
                const EntityId eid = s->findByGuid(g);
                if (eid.isValid() && s->isAlive(eid)) s->setEntityMaterial(eid, finalMatId);
            }
            s->bumpMaterialRevision();
        };
        op.redoFn();
        he.ops.push_back(std::move(op));
        scene.commitHistory(std::move(he));
        activeMaterial_ = finalMatId;
        return;
    }

    ensureEditableMaterial(scene, bus);
    MaterialRecord m = scene.materials()[activeMaterial_];
    if (!mutateRecord(m)) return;
    bus.dispatch("material.update", {{"materialId", activeMaterial_}, {"material", m}, {"recordUndo", recordUndo}});
}

EditorHostEvent EditorUi::applyLightOrGenField(SceneStore& scene, u32 fieldId, f64 newValue, bool recordUndo) {
    if (fieldId == kTlCurFrame) {
        auto& tl = scene.animation().timeline();
        tl.currentFrame = std::clamp(std::round(newValue), tl.startFrame, tl.endFrame);
        scene.animation().evaluateIntoScene(scene, tl.currentFrame);
        return EditorHostEvent::None;
    }
    if (fieldId == kTlTotalFrames) {
        auto& tl = scene.animation().timeline();
        tl.endFrame = std::clamp(std::round(newValue), 1.0, 100000.0);
        if (tl.currentFrame > tl.endFrame) tl.currentFrame = tl.endFrame;
        return EditorHostEvent::None;
    }
    if (fieldId == kMeshCreaseDeg) {
        pendingCreaseDeg_        = static_cast<f32>(std::clamp(newValue, 0.0, 180.0));
        pendingCreaseRecordUndo_ = recordUndo;
        pendingCreaseBeforeDeg_  = -1.0f;
        return EditorHostEvent::ApplyMeshCreaseAngle;
    }
    if (fieldId == kSoftSelRadius) {
        pendingSoftSelRadius_ = static_cast<f32>(std::clamp(newValue / displayUnitScale(displayUnit_), 0.001, 500.0));
        return EditorHostEvent::ApplySoftSelRadius;
    }

    const EntityId sel = scene.selectedEntity();
    if (!sel.isValid() || !scene.isAlive(sel)) return EditorHostEvent::None;
    const f64 invSc = 1.0 / displayUnitScale(displayUnit_);

    if (fieldId == kLightInt || fieldId == kLightRad ||
        fieldId == kLightColR || fieldId == kLightColG || fieldId == kLightColB) {
        if (const LightParams* lp = scene.lightParams(sel)) {
            LightParams next = *lp;
            if (fieldId == kLightInt)       next.intensity = static_cast<f32>(std::clamp(newValue, 0.0, 500.0));
            else if (fieldId == kLightRad)  next.radius    = static_cast<f32>(std::clamp(newValue, 0.01, 90.0));
            else if (fieldId == kLightColR) next.color.x   = static_cast<f32>(std::clamp(newValue, 0.0, 4.0));
            else if (fieldId == kLightColG) next.color.y   = static_cast<f32>(std::clamp(newValue, 0.0, 4.0));
            else if (fieldId == kLightColB) next.color.z   = static_cast<f32>(std::clamp(newValue, 0.0, 4.0));
            scene.setLightParams(sel, next, recordUndo);
        }
    } else if ((fieldId >= kClnCountX && fieldId <= kClnSeed) || fieldId == kClnPoissonRad) {
        if (const ClonerParams* cp = scene.clonerParams(sel)) {
            ClonerParams next = *cp;
            switch (fieldId) {
            case kClnCountX:     next.countX = static_cast<u32>(std::clamp(std::lround(newValue), 1l, 1000l)); break;
            case kClnCountY:     next.countY = static_cast<u32>(std::clamp(std::lround(newValue), 1l, 1000l)); break;
            case kClnCountZ:     next.countZ = static_cast<u32>(std::clamp(std::lround(newValue), 1l, 1000l)); break;
            case kClnSpaceX:     next.spacing.x = std::clamp(newValue * invSc, 0.0, 1e4); break;
            case kClnSpaceY:     next.spacing.y = std::clamp(newValue * invSc, 0.0, 1e4); break;
            case kClnSpaceZ:     next.spacing.z = std::clamp(newValue * invSc, 0.0, 1e4); break;
            case kClnRadius:     next.radius = std::clamp(newValue * invSc, 0.0, 1e4); break;
            case kClnAngle:      next.endAngleDeg = std::clamp(newValue, -3600.0, 3600.0); break;
            case kClnRandPosX:   next.randomPos.x = std::max(0.0, newValue * invSc); break;
            case kClnRandPosY:   next.randomPos.y = std::max(0.0, newValue * invSc); break;
            case kClnRandPosZ:   next.randomPos.z = std::max(0.0, newValue * invSc); break;
            case kClnRandAngX:   next.randomAngleDeg.x = std::clamp(newValue, 0.0, 360.0); break;
            case kClnRandAngY:   next.randomAngleDeg.y = std::clamp(newValue, 0.0, 360.0); break;
            case kClnRandAngZ:   next.randomAngleDeg.z = std::clamp(newValue, 0.0, 360.0); break;
            case kClnRandSclX:
                next.randomScale.x = std::clamp(newValue, 0.0, 99.9);
                if (next.uniformScale) next.randomScale.y = next.randomScale.z = next.randomScale.x;
                break;
            case kClnRandSclY:   next.randomScale.y = std::clamp(newValue, 0.0, 99.9); break;
            case kClnRandSclZ:   next.randomScale.z = std::clamp(newValue, 0.0, 99.9); break;
            case kClnSeed:       next.seed = static_cast<u32>(std::clamp(std::lround(newValue), 0l, 999999l)); break;
            case kClnPoissonRad: next.poissonRadius = std::clamp(newValue * invSc, 1e-4, 1e4); break;
            default: break;
            }
            scene.setClonerParams(sel, next, recordUndo);
        }
    } else if (fieldId == kExtDepth || fieldId == kExtBevel || fieldId == kExtEndBevel ||
               (fieldId >= kExtCustomDirX && fieldId <= kExtCustomDirZ)) {
        if (const cad::ExtrudeParams* ep = scene.extrudeParams(sel)) {
            cad::ExtrudeParams next = *ep;
            const f64 v = newValue * invSc;
            if (fieldId == kExtDepth) {
                next.depth = std::clamp(v, -1e4, 1e4);
            } else if (fieldId == kExtBevel) {
                next.startBevelSize = std::clamp(v, 0.0, 1e3);
                if (next.endBevelSize < 0.0) next.endBevelSize = next.bevelSize;
                next.bevelSize = next.startBevelSize;
            } else if (fieldId == kExtEndBevel) {
                next.endBevelSize = std::clamp(v, 0.0, 1e3);
                if (next.startBevelSize < 0.0) next.startBevelSize = next.bevelSize;
            } else if (fieldId == kExtCustomDirX) {
                next.customDir.x = std::clamp(newValue, -100.0, 100.0);
            } else if (fieldId == kExtCustomDirY) {
                next.customDir.y = std::clamp(newValue, -100.0, 100.0);
            } else if (fieldId == kExtCustomDirZ) {
                next.customDir.z = std::clamp(newValue, -100.0, 100.0);
            }
            scene.setExtrudeParams(sel, next, recordUndo);
        }
    } else if (fieldId == kLatAngle) {
        if (const cad::LatheParams* lp = scene.latheParams(sel)) {
            cad::LatheParams next = *lp;
            next.angleDeg = std::clamp(newValue, 1.0, 360.0);
            scene.setLatheParams(sel, next, recordUndo);
        }
    } else if (fieldId == kSwpTwist || fieldId == kSwpScale) {
        if (const cad::SweepParams* sp = scene.sweepParams(sel)) {
            cad::SweepParams next = *sp;
            if (fieldId == kSwpTwist) next.twistDeg = std::clamp(newValue, -3600.0, 3600.0);
            else                      next.scaleEnd = std::clamp(newValue, 0.05, 10.0);
            scene.setSweepParams(sel, next, recordUndo);
        }
    } else if (fieldId == kUniteRes || fieldId == kUniteSmooth || fieldId == kUniteOpt) {
        if (const cad::UniteParams* up = scene.uniteParams(sel)) {
            cad::UniteParams next = *up;
            if (fieldId == kUniteRes)         next.resolution = static_cast<u32>(std::clamp(std::lround(newValue), 8l, 2048l));
            else if (fieldId == kUniteSmooth) next.smoothing  = std::clamp(newValue * invSc, 0.0, 100.0);
            else                              next.optimize   = static_cast<u32>(std::clamp(std::lround(newValue), 0l, 100l));
            scene.setUniteParams(sel, next, recordUndo);
        }
    } else if (fieldId >= kPlantSeed && fieldId <= kPlantDensity) {
        if (const plants::PlantParams* pp = scene.plantParams(sel)) {
            plants::PlantParams next = *pp;
            if (fieldId == kPlantSeed)         next.seed      = static_cast<u32>(std::clamp(std::lround(newValue), 0l, 999999l));
            else if (fieldId == kPlantDay)     next.dayOfYear = std::clamp(newValue, 1.0, 365.0);
            else if (fieldId == kPlantGrowth)  next.growth    = std::clamp(newValue, 0.0, 100.0);
            else                               next.density   = std::clamp(newValue, 0.0, 100.0);
            scene.setPlantParams(sel, next, recordUndo);
        }
    } else if (fieldId == kMorphWeight || (fieldId >= kMorphWeightBase && fieldId < kMorphWeightBase + 32u)) {
        const u32 pIdx = (fieldId == kMorphWeight) ? 0u : (fieldId - kMorphWeightBase);
        if (auto* mt = scene.morphTag(sel); mt && pIdx < mt->poses.size()) {
            const f64 beforeW = mt->poses[pIdx].weight;
            const f64 afterW  = std::clamp(newValue, -100.0, 200.0);
            mt->setPoseWeight(pIdx, afterW);
            scene.markCadDirty();
            if (recordUndo && std::abs(afterW - beforeW) > 1e-9) {
                const Guid128 g = scene.guids()[scene.toDense(sel)];
                HistoryEntry he{}; he.label = "Morph Weight";
                HistoryCustomOp op{}; op.approxBytes = 64u;
                op.undoFn = [s = &scene, g, pIdx, beforeW]() {
                    if (EntityId e = s->findByGuid(g); e.isValid()) {
                        if (auto* m = s->morphTag(e); m && pIdx < m->poses.size()) { m->setPoseWeight(pIdx, beforeW); s->markCadDirty(); }
                    }
                };
                op.redoFn = [s = &scene, g, pIdx, afterW]() {
                    if (EntityId e = s->findByGuid(g); e.isValid()) {
                        if (auto* m = s->morphTag(e); m && pIdx < m->poses.size()) { m->setPoseWeight(pIdx, afterW); s->markCadDirty(); }
                    }
                };
                he.ops.push_back(std::move(op));
                scene.commitHistory(std::move(he));
            }
        }
    } else if (fieldId == kQuadPatchCells) {
        if (auto* qt = scene.quadPatchTag(sel)) {
            const u32 beforeCells = qt->cells;
            const u32 afterCells  = static_cast<u32>(std::clamp(std::lround(newValue), 6l, 6000l));
            qt->cells = afterCells;
            scene.markCadDirty();
            if (recordUndo && beforeCells != afterCells) {
                const Guid128 g = scene.guids()[scene.toDense(sel)];
                HistoryEntry he{}; he.label = "Edit Quad Patch";
                HistoryCustomOp op{}; op.approxBytes = 64u;
                op.undoFn = [s = &scene, g, beforeCells]() {
                    if (EntityId e = s->findByGuid(g); e.isValid()) { if (auto* q = s->quadPatchTag(e)) { q->cells = beforeCells; s->markCadDirty(); } }
                };
                op.redoFn = [s = &scene, g, afterCells]() {
                    if (EntityId e = s->findByGuid(g); e.isValid()) { if (auto* q = s->quadPatchTag(e)) { q->cells = afterCells; s->markCadDirty(); } }
                };
                he.ops.push_back(std::move(op));
                scene.commitHistory(std::move(he));
            }
        }
    } else if (fieldId == kCurvSmooth || fieldId == kCurvAngle || fieldId == kCurvDev) {
        if (auto* ct = scene.curvatureTag(sel)) {
            const CurvatureTag before = *ct;
            if (fieldId == kCurvSmooth)     ct->smooth    = std::max(0.0, newValue * invSc);
            else if (fieldId == kCurvAngle) ct->angleDeg  = std::clamp(newValue, 1.0, 60.0);
            else                            ct->deviation = std::max(0.0, newValue * invSc);
            const CurvatureTag after = *ct;
            scene.markCadDirty();
            if (recordUndo) {
                const Guid128 g = scene.guids()[scene.toDense(sel)];
                HistoryEntry he{}; he.label = "Edit Curvature Tag";
                HistoryCustomOp op{}; op.approxBytes = 256u;
                op.undoFn = [s = &scene, g, before]() {
                    if (EntityId e = s->findByGuid(g); e.isValid()) { if (auto* c = s->curvatureTag(e)) { *c = before; s->markCadDirty(); } }
                };
                op.redoFn = [s = &scene, g, after]() {
                    if (EntityId e = s->findByGuid(g); e.isValid()) { if (auto* c = s->curvatureTag(e)) { *c = after; s->markCadDirty(); } }
                };
                he.ops.push_back(std::move(op));
                scene.commitHistory(std::move(he));
            }
        }
    } else if (fieldId == kPhysStiff || fieldId == kPhysDamp ||
               (fieldId >= kPhysBend && fieldId <= kPhysVertMass)) {
        if (auto* pt = scene.physicsTag(sel)) {
            const SplinePhysicsTag before = *pt;
            if (fieldId == kPhysStiff)         pt->stretchStiff = std::clamp(newValue, 0.0, 1.0);
            else if (fieldId == kPhysDamp)     pt->damping      = std::clamp(newValue, 0.0, 1.0);
            else if (fieldId == kPhysBend)     pt->bendStiff    = std::clamp(newValue, 0.0, 1.0);
            else if (fieldId == kPhysFollow)   pt->followStiff  = std::clamp(newValue, 0.0, 1.0);
            else if (fieldId == kPhysGravityX) pt->gravity.x    = std::clamp(newValue, -100.0, 100.0);
            else if (fieldId == kPhysGravityY) pt->gravity.y    = std::clamp(newValue, -100.0, 100.0);
            else if (fieldId == kPhysGravityZ) pt->gravity.z    = std::clamp(newValue, -100.0, 100.0);
            else if (fieldId == kPhysGroundY)  pt->groundY      = newValue * invSc;
            else if (fieldId == kPhysIters)    pt->iterations   = static_cast<u32>(std::clamp(std::lround(newValue), 1l, 32l));
            else if (fieldId == kPhysVertMass) pt->vertexMass   = std::clamp(newValue, 0.01, 1000.0);
            const SplinePhysicsTag after = *pt;
            if (recordUndo) {
                const Guid128 g = scene.guids()[scene.toDense(sel)];
                HistoryEntry he{}; he.label = "Edit Physics Tag";
                HistoryCustomOp op{}; op.approxBytes = 256u;
                op.undoFn = [s = &scene, g, before]() {
                    if (EntityId e = s->findByGuid(g); e.isValid()) { if (auto* p = s->physicsTag(e)) *p = before; }
                };
                op.redoFn = [s = &scene, g, after]() {
                    if (EntityId e = s->findByGuid(g); e.isValid()) { if (auto* p = s->physicsTag(e)) *p = after; }
                };
                he.ops.push_back(std::move(op));
                scene.commitHistory(std::move(he));
            }
        }
    } else if (fieldId == kCamFov || fieldId == kCamResX || fieldId == kCamResY || fieldId == kCamSamples) {
        if (const CameraParams* cp = scene.cameraParams(sel)) {
            CameraParams next = *cp;
            if (fieldId == kCamFov)          next.fovDeg  = std::clamp(newValue, 10.0, 140.0);
            else if (fieldId == kCamResX)    next.resX    = static_cast<u32>(std::clamp(std::lround(newValue), 64l, 8192l));
            else if (fieldId == kCamResY)    next.resY    = static_cast<u32>(std::clamp(std::lround(newValue), 64l, 8192l));
            else if (fieldId == kCamSamples) next.samples = static_cast<u32>(std::clamp(std::lround(newValue), 1l, 4096l));
            scene.setCameraParams(sel, next, recordUndo);
        }
    } else if (fieldId == kSplineSubdiv) {
        const u32 sub = static_cast<u32>(std::clamp(std::lround(newValue), 1l, 256l));
        if (const auto* sp = scene.splinePatchParams(sel)) {
            SplinePatchParams next = *sp;
            next.subdiv = sub;
            scene.setSplinePatchParams(sel, next, recordUndo);
        } else if (const auto* sd = scene.splineData(sel)) {
            SplineNodeData next = *sd;
            next.subdiv = sub;
            scene.setSplineData(sel, next, recordUndo);
        }
    } else if (fieldId >= kParamDim1 && fieldId <= kParamDim4) {
        const f64 v = std::max(newValue * invSc, 1e-4);
        if (const auto* pd = scene.paramSolidDesc(sel)) {
            parametric::ParamSolidDesc next = *pd;
            if (next.shape == SplineShapeType::Cube) {
                if (fieldId == kParamDim1)      next.sizeX = v;
                else if (fieldId == kParamDim2) next.sizeY = v;
                else if (fieldId == kParamDim3) next.sizeZ = v;
            } else if (next.shape == SplineShapeType::Tube) {
                if (fieldId == kParamDim1)      next.outerDiameter = v;
                else if (fieldId == kParamDim2) next.innerDiameter = std::min(v, next.outerDiameter * 0.98);
                else if (fieldId == kParamDim3) next.height = v;
                else                            next.approxAngleDeg = std::clamp(newValue, 1.0, 180.0);
            } else if (next.shape == SplineShapeType::Capsule) {
                if (fieldId == kParamDim1)      next.diameter = v;
                else if (fieldId == kParamDim2) next.height = v;
                else if (fieldId == kParamDim3) next.totalHeight = std::max(v, next.diameter + 1e-4);
                else                            next.approxAngleDeg = std::clamp(newValue, 1.0, 180.0);
            } else if (next.shape == SplineShapeType::Bolt) {
                if (fieldId == kParamDim1)      next.boltLength = v;
                else                            next.approxAngleDeg = std::clamp(newValue, 1.0, 180.0);
            } else if (next.shape == SplineShapeType::Sphere) {
                if (fieldId == kParamDim1)      next.diameter = v;
                else                            next.approxAngleDeg = std::clamp(newValue, 1.0, 180.0);
            } else {
                if (fieldId == kParamDim1)      next.diameter = v;
                else if (fieldId == kParamDim2) next.height = v;
                else                            next.approxAngleDeg = std::clamp(newValue, 1.0, 180.0);
            }
            scene.setParamSolidDesc(sel, next, recordUndo);
        } else if (const auto* ps = scene.paramSplineDesc(sel)) {
            parametric::ParamSplineDesc next = *ps;
            if (next.shape == SplineShapeType::Gear || next.shape == SplineShapeType::Pulley) {
                if (fieldId == kParamDim1)      next.teeth = static_cast<u32>(std::clamp(std::lround(newValue), 4l, 128l));
                else if (fieldId == kParamDim2) next.moduleMm = std::clamp(newValue, 0.05, 100.0);
                else if (fieldId == kParamDim3) next.boreDiameter = std::max(0.0, newValue * invSc);
                else                            next.approxAngleDeg = std::clamp(newValue, 1.0, 180.0);
            } else if (next.shape == SplineShapeType::Helix) {
                if (fieldId == kParamDim1)      next.startDiameter = v;
                else if (fieldId == kParamDim2) next.endDiameter = v;
                else if (fieldId == kParamDim3) next.pitch = v;
                else                            next.turns = std::clamp(newValue, 0.01, 256.0);
            } else if (next.shape == SplineShapeType::Polyhedron) {
                if (fieldId == kParamDim1)      next.faces = static_cast<u32>(std::clamp(std::lround(newValue), 3l, 128l));
                else                            next.diameter = v;
            } else if (next.shape == SplineShapeType::Text) {
                if (fieldId == kParamDim1)      next.textHeight = v;
                else                            next.approxAngleDeg = std::clamp(newValue, 1.0, 180.0);
            } else if (next.shape == SplineShapeType::Square) {
                if (fieldId == kParamDim1)      next.side1 = v;
                else                            next.side2 = v;
            } else {
                if (fieldId == kParamDim1)      next.diameter = v;
                else                            next.approxAngleDeg = std::clamp(newValue, 1.0, 180.0);
            }
            scene.setParamSplineDesc(sel, next, recordUndo);
        }
    }
    return EditorHostEvent::None;
}

f64 EditorUi::getCurrentNumericValue(const SceneStore& scene,
                                     editor::CoordSpace space,
                                     bool pivotEdit,
                                     u32 fieldId,
                                     const EditorUiState& state,
                                     std::span<const CanonicalMesh> meshes,
                                     const mesh_edit::ComponentSelection* compSel) const {
    if (fieldId == kTlCurFrame)    return scene.animation().timeline().currentFrame;
    if (fieldId == kTlTotalFrames) return scene.animation().timeline().endFrame;
    if (fieldId == kMeshCreaseDeg) return static_cast<f64>(state.selectedCreaseDeg);
    if (fieldId == kSoftSelRadius) return static_cast<f64>(state.softSelRadius) * displayUnitScale(displayUnit_);
    if (fieldId >= kPosX && fieldId <= kSclZ) {
        Vec3d p{}, r{}, s{};
        readSelectedCoords(scene, space, pivotEdit, p, r, s, meshes, compSel);
        switch (fieldId) {
        case kPosX: return p.x; case kPosY: return p.y; case kPosZ: return p.z;
        case kRotX: return r.x; case kRotY: return r.y; case kRotZ: return r.z;
        case kSclX: return s.x; case kSclY: return s.y; case kSclZ: return s.z;
        default: return 0.0;
        }
    }
    if (isMaterialField(fieldId) && activeMaterial_ < scene.materials().size()) {
        const MaterialRecord& m = scene.materials()[activeMaterial_];
        switch (fieldId) {
        case kMatHue:      return m.h;
        case kMatSat:      return m.s;
        case kMatLit:      return m.l;
        case kMatEmm:      return m.emm;
        case kMatRough:    return m.rough;
        case kMatMetal:    return m.metal;
        case kMatOpac:     return m.opac;
        case kMatBump:     return m.bump;
        case kMatIor:      return m.ior;
        case kMatSss:      return m.sss;
        case kMatSssRad:   return m.sssRadius;
        case kMatAoStr:    return m.aoStrength;
        case kMatAlphaCut: return m.alphaCutoff;
        case kMatHtBump:   return m.heightBump;
        default: return 0.0;
        }
    }
    const EntityId sel = scene.selectedEntity();
    if (!sel.isValid() || !scene.isAlive(sel)) return 0.0;
    const f64 sc = displayUnitScale(displayUnit_);
    if (const LightParams* lp = scene.lightParams(sel)) {
        if (fieldId == kLightInt)  return lp->intensity;
        if (fieldId == kLightRad)  return lp->radius;
        if (fieldId == kLightColR) return lp->color.x;
        if (fieldId == kLightColG) return lp->color.y;
        if (fieldId == kLightColB) return lp->color.z;
    }
    if (const ClonerParams* cp = scene.clonerParams(sel); cp && ((fieldId >= kClnCountX && fieldId <= kClnSeed) || fieldId == kClnPoissonRad)) {
        switch (fieldId) {
        case kClnCountX:     return static_cast<f64>(cp->countX);
        case kClnCountY:     return static_cast<f64>(cp->countY);
        case kClnCountZ:     return static_cast<f64>(cp->countZ);
        case kClnSpaceX:     return cp->spacing.x * sc;
        case kClnSpaceY:     return cp->spacing.y * sc;
        case kClnSpaceZ:     return cp->spacing.z * sc;
        case kClnRadius:     return cp->radius * sc;
        case kClnAngle:      return cp->endAngleDeg;
        case kClnRandPosX:   return cp->randomPos.x * sc;
        case kClnRandPosY:   return cp->randomPos.y * sc;
        case kClnRandPosZ:   return cp->randomPos.z * sc;
        case kClnRandAngX:   return cp->randomAngleDeg.x;
        case kClnRandAngY:   return cp->randomAngleDeg.y;
        case kClnRandAngZ:   return cp->randomAngleDeg.z;
        case kClnRandSclX:   return cp->randomScale.x;
        case kClnRandSclY:   return cp->randomScale.y;
        case kClnRandSclZ:   return cp->randomScale.z;
        case kClnSeed:       return static_cast<f64>(cp->seed);
        case kClnPoissonRad: return cp->poissonRadius * sc;
        default: break;
        }
    }
    if (const cad::ExtrudeParams* ep = scene.extrudeParams(sel)) {
        if (fieldId == kExtDepth)      return ep->depth * sc;
        if (fieldId == kExtBevel)      return (ep->startBevelSize >= 0.0 ? ep->startBevelSize : ep->bevelSize) * sc;
        if (fieldId == kExtEndBevel)   return (ep->endBevelSize >= 0.0 ? ep->endBevelSize : ep->bevelSize) * sc;
        if (fieldId == kExtCustomDirX) return ep->customDir.x;
        if (fieldId == kExtCustomDirY) return ep->customDir.y;
        if (fieldId == kExtCustomDirZ) return ep->customDir.z;
    }
    if (const cad::LatheParams* lp = scene.latheParams(sel); lp && fieldId == kLatAngle) return lp->angleDeg;
    if (const cad::SweepParams* sp = scene.sweepParams(sel)) {
        if (fieldId == kSwpTwist) return sp->twistDeg;
        if (fieldId == kSwpScale) return sp->scaleEnd;
    }
    if (const cad::UniteParams* up = scene.uniteParams(sel)) {
        if (fieldId == kUniteRes)    return static_cast<f64>(up->resolution);
        if (fieldId == kUniteSmooth) return up->smoothing * sc;
        if (fieldId == kUniteOpt)    return static_cast<f64>(up->optimize);
    }
    if (const plants::PlantParams* pp = scene.plantParams(sel)) {
        if (fieldId == kPlantSeed)    return static_cast<f64>(pp->seed);
        if (fieldId == kPlantDay)     return pp->dayOfYear;
        if (fieldId == kPlantGrowth)  return pp->growth;
        if (fieldId == kPlantDensity) return pp->density;
    }
    if (const MorphTag* mt = scene.morphTag(sel); mt) {
        if (fieldId == kMorphWeight && !mt->poses.empty()) return mt->poses[0].weight;
        if (fieldId >= kMorphWeightBase && fieldId < kMorphWeightBase + 32u) {
            const u32 pIdx = fieldId - kMorphWeightBase;
            if (pIdx < mt->poses.size()) return mt->poses[pIdx].weight;
        }
    }
    if (const CurvatureTag* ct = scene.curvatureTag(sel)) {
        if (fieldId == kCurvSmooth) return ct->smooth * sc;
        if (fieldId == kCurvAngle)  return ct->angleDeg;
        if (fieldId == kCurvDev)    return ct->deviation * sc;
    }
    if (const QuadPatchTag* qt = scene.quadPatchTag(sel)) {
        if (fieldId == kQuadPatchCells) return static_cast<f64>(qt->cells);
    }
    if (const SplinePhysicsTag* pt = scene.physicsTag(sel)) {
        if (fieldId == kPhysStiff)    return pt->stretchStiff;
        if (fieldId == kPhysDamp)     return pt->damping;
        if (fieldId == kPhysBend)     return pt->bendStiff;
        if (fieldId == kPhysFollow)   return pt->followStiff;
        if (fieldId == kPhysGravityX) return pt->gravity.x;
        if (fieldId == kPhysGravityY) return pt->gravity.y;
        if (fieldId == kPhysGravityZ) return pt->gravity.z;
        if (fieldId == kPhysGroundY)  return pt->groundY * sc;
        if (fieldId == kPhysIters)    return static_cast<f64>(pt->iterations);
        if (fieldId == kPhysVertMass) return pt->vertexMass;
    }
    if (const CameraParams* cp = scene.cameraParams(sel)) {
        if (fieldId == kCamFov)     return cp->fovDeg;
        if (fieldId == kCamResX)    return static_cast<f64>(cp->resX);
        if (fieldId == kCamResY)    return static_cast<f64>(cp->resY);
        if (fieldId == kCamSamples) return static_cast<f64>(cp->samples);
    }
    if (fieldId == kSplineSubdiv) {
        if (const auto* sp = scene.splinePatchParams(sel)) return static_cast<f64>(sp->subdiv);
        if (const auto* sd = scene.splineData(sel))        return static_cast<f64>(sd->subdiv);
    }
    if (fieldId >= kParamDim1 && fieldId <= kParamDim4) {
        if (const auto* pd = scene.paramSolidDesc(sel)) {
            if (pd->shape == SplineShapeType::Cube) {
                return (fieldId == kParamDim1 ? pd->sizeX : fieldId == kParamDim2 ? pd->sizeY : pd->sizeZ) * sc;
            }
            if (pd->shape == SplineShapeType::Tube) {
                if (fieldId == kParamDim1) return pd->outerDiameter * sc;
                if (fieldId == kParamDim2) return pd->innerDiameter * sc;
                if (fieldId == kParamDim3) return pd->height * sc;
                return pd->approxAngleDeg;
            }
            if (pd->shape == SplineShapeType::Capsule) {
                if (fieldId == kParamDim1) return pd->diameter * sc;
                if (fieldId == kParamDim2) return pd->height * sc;
                if (fieldId == kParamDim3) return pd->totalHeight * sc;
                return pd->approxAngleDeg;
            }
            if (pd->shape == SplineShapeType::Bolt) {
                return fieldId == kParamDim1 ? pd->boltLength * sc : pd->approxAngleDeg;
            }
            if (pd->shape == SplineShapeType::Sphere) {
                return fieldId == kParamDim1 ? pd->diameter * sc : pd->approxAngleDeg;
            }
            if (fieldId == kParamDim1) return pd->diameter * sc;
            if (fieldId == kParamDim2) return pd->height * sc;
            return pd->approxAngleDeg;
        }
        if (const auto* ps = scene.paramSplineDesc(sel)) {
            if (ps->shape == SplineShapeType::Gear || ps->shape == SplineShapeType::Pulley) {
                if (fieldId == kParamDim1) return static_cast<f64>(ps->teeth);
                if (fieldId == kParamDim2) return ps->moduleMm;
                if (fieldId == kParamDim3) return ps->boreDiameter * sc;
                return ps->approxAngleDeg;
            }
            if (ps->shape == SplineShapeType::Helix) {
                if (fieldId == kParamDim1) return ps->startDiameter * sc;
                if (fieldId == kParamDim2) return ps->endDiameter * sc;
                if (fieldId == kParamDim3) return ps->pitch * sc;
                return ps->turns;
            }
            if (ps->shape == SplineShapeType::Polyhedron) {
                return fieldId == kParamDim1 ? static_cast<f64>(ps->faces) : ps->diameter * sc;
            }
            if (ps->shape == SplineShapeType::Text) {
                return fieldId == kParamDim1 ? ps->textHeight * sc : ps->approxAngleDeg;
            }
            if (ps->shape == SplineShapeType::Square) {
                return (fieldId == kParamDim1 ? ps->side1 : ps->side2) * sc;
            }
            return fieldId == kParamDim1 ? ps->diameter * sc : ps->approxAngleDeg;
        }
    }
    return 0.0;
}

void EditorUi::emitDrawList(UiRenderer& uiRenderer, const editor::GizmoDrawList& dl, Vec4f clipPx) {
    for (const auto& t : dl.tris) {
        uiRenderer.pushTriangle(t.a, t.b, t.c, clipPx, t.colorRgba8);
    }
    for (const auto& l : dl.lines) {
        uiRenderer.pushLine(l.p0, l.p1, clipPx, l.thicknessPx, l.colorRgba8);
    }
    for (const auto& q : dl.quads) {
        const Vec4f r{q.centerPx.x - q.halfSizePx, q.centerPx.y - q.halfSizePx,
                      q.centerPx.x + q.halfSizePx, q.centerPx.y + q.halfSizePx};
        uiRenderer.pushRect(r, clipPx, q.fillRgba8, q.radiusPx, q.borderRgba8, q.borderPx);
    }
}

// =============================================================================
// Main Frame-Exact Update & Emit
// =============================================================================

EditorHostEvent EditorUi::updateAndEmit(UiRenderer& uiRenderer,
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
                                        std::span<CanonicalMesh> meshes,
                                        const mesh_edit::ComponentSelection* compSel) {
    EditorHostEvent hostEvent = EditorHostEvent::None;
    const f32 sc = std::clamp(state.effUiScale, 0.5f, 3.0f);
    const f32 W  = static_cast<f32>(std::max(viewW, 1u));
    const f32 H  = static_cast<f32>(std::max(viewH, 1u));
    const Vec4f fullClip{0.0f, 0.0f, W, H};

    uiRenderer.beginFrame(viewW, viewH, sc);

    // Initialize default #obWrap height to 38vh (exact index.html CSS!)
    if (!treeHeightInited_) {
        treeHeightDip_    = std::max(68.0f, (H / sc) * 0.38f);
        treeHeightInited_ = true;
    }

    // Clamp treeHeightDip_ so fixed bars + #panels (>=100dip) always fit cleanly
    const f32 fixedBarsDip = 32.0f + 36.0f + 32.0f + 32.0f + 32.0f + 30.0f + 20.0f + 78.0f;
    const f32 maxTreeDip   = std::max(40.0f, (H / sc) - fixedBarsDip - 100.0f);
    treeHeightDip_         = std::clamp(treeHeightDip_, 40.0f, maxTreeDip);
    curvesHeightDip_       = std::clamp(curvesHeightDip_, 90.0f, std::max(90.0f, (H / sc) * 0.65f));

    if (!scene.materials().empty() && activeMaterial_ >= scene.materials().size()) {
        activeMaterial_ = 0;
    }

    const Vec4f vpRect = viewportRectPx(viewW, viewH, sc, false);
    const f32 panelW   = W - vpRect.z;

    // Helper to commit an active numeric field edit ONLY when user actually modified text (editDirty_ == true!)
    auto commitActiveNumericField = [&](bool forceCommit) {
        if (editFieldId_ == kNumNone) return;
        if (editDirty_ || forceCommit) {
            f64 parsed = 0.0;
            if (editor::parseFiniteExpression(editBuffer_, parsed)) {
                if (editFieldId_ >= kPosX && editFieldId_ <= kSclZ) {
                    applyCoordField(scene, bus, gizmo.coordSpace(), gizmo.pivotEdit(), editFieldId_, parsed, true, meshes, compSel);
                } else if (isMaterialField(editFieldId_)) {
                    applyMaterialField(scene, bus, editFieldId_, parsed, true);
                } else {
                    const EditorHostEvent ev = applyLightOrGenField(scene, editFieldId_, parsed, true);
                    if (ev != EditorHostEvent::None) hostEvent = ev;
                }
            }
        }
        editFieldId_ = kNumNone;
        editBuffer_.clear();
        editCaret_   = 0;
        editDirty_   = false;
    };

    // -------------------------------------------------------------------------
    // 0. Keyboard input for inline text editing / Doc / numeric fields
    // -------------------------------------------------------------------------
    if (editingDoc_ && showDoc_) {
        std::string txt = scene.documentation().text();
        docCaret_ = std::min(docCaret_, txt.size());
        bool changed = false;
        const bool docCtrl = input.keyPressedCtrl || input.ctrlDown;
        if (input.keyPressed == VK_ESCAPE) {
            editingDoc_ = false;
        } else if (docCtrl && input.keyPressed == 'Z') {
            scene.documentation().undo();
            docCaret_ = std::min(docCaret_, scene.documentation().text().size());
        } else if (docCtrl && input.keyPressed == 'Y') {
            scene.documentation().redo();
            docCaret_ = std::min(docCaret_, scene.documentation().text().size());
        } else if (docCtrl && input.keyPressed == 'C') {
            gpu::Win32Window::copyTextToClipboard(nullptr, txt);
        } else if (docCtrl && input.keyPressed == 'V') {
            std::string clip;
            if (gpu::Win32Window::readTextFromClipboard(nullptr, clip) && !clip.empty()) {
                std::string clean;
                clean.reserve(clip.size());
                for (char c : clip) { if (c != '\r') clean.push_back(c); }
                txt.insert(docCaret_, clean);
                docCaret_ += clean.size();
                changed = true;
            }
        } else if (input.keyPressed == VK_LEFT) {
            docCaret_ = utf8PrevChar(txt, docCaret_);
        } else if (input.keyPressed == VK_RIGHT) {
            docCaret_ = utf8NextChar(txt, docCaret_);
        } else if (input.keyPressed == VK_HOME) {
            size_t ls = txt.rfind('\n', docCaret_ > 0 ? docCaret_ - 1 : 0);
            docCaret_ = (ls == std::string::npos || docCaret_ == 0) ? 0 : (ls + 1);
        } else if (input.keyPressed == VK_END) {
            size_t le = txt.find('\n', docCaret_);
            docCaret_ = (le == std::string::npos) ? txt.size() : le;
        } else if (input.keyPressed == VK_UP) {
            size_t curLineStart = (docCaret_ > 0) ? txt.rfind('\n', docCaret_ - 1) : std::string::npos;
            curLineStart = (curLineStart == std::string::npos) ? 0 : curLineStart + 1;
            const size_t col = docCaret_ - curLineStart;
            if (curLineStart > 0) {
                const size_t prevEnd = curLineStart - 1;
                size_t prevStart = (prevEnd > 0) ? txt.rfind('\n', prevEnd - 1) : std::string::npos;
                prevStart = (prevStart == std::string::npos) ? 0 : prevStart + 1;
                docCaret_ = std::min(prevStart + col, prevEnd);
            }
        } else if (input.keyPressed == VK_DOWN) {
            size_t curLineStart = (docCaret_ > 0) ? txt.rfind('\n', docCaret_ - 1) : std::string::npos;
            curLineStart = (curLineStart == std::string::npos) ? 0 : curLineStart + 1;
            const size_t col = docCaret_ - curLineStart;
            size_t curEnd = txt.find('\n', docCaret_);
            if (curEnd != std::string::npos) {
                const size_t nextStart = curEnd + 1;
                size_t nextEnd = txt.find('\n', nextStart);
                if (nextEnd == std::string::npos) nextEnd = txt.size();
                docCaret_ = std::min(nextStart + col, nextEnd);
            }
        } else if (input.keyPressed == VK_BACK) {
            if (docCaret_ > 0) {
                const size_t prev = utf8PrevChar(txt, docCaret_);
                txt.erase(prev, docCaret_ - prev);
                docCaret_ = prev;
                changed = true;
            }
        } else if (input.keyPressed == VK_DELETE) {
            if (docCaret_ < txt.size()) {
                const size_t nxt = utf8NextChar(txt, docCaret_);
                txt.erase(docCaret_, nxt - docCaret_);
                changed = true;
            }
        } else if (input.keyPressed == VK_RETURN) {
            txt.insert(docCaret_, 1, '\n');
            ++docCaret_;
            changed = true;
        } else if (!input.textInput.empty() && !input.ctrlDown) {
            std::string add;
            for (u8 b : input.textInput) {
                if (b >= 32u || b >= 0x80u) add.push_back(static_cast<char>(b));
            }
            if (!add.empty()) {
                txt.insert(docCaret_, add);
                docCaret_ += add.size();
                changed = true;
            }
        }
        if (changed) scene.documentation().setText(std::move(txt), true, Clock::nowSeconds());
    }

    if (textEditMode_ != TextEditMode::None) {
        if (input.keyPressed == VK_ESCAPE) {
            textEditMode_   = TextEditMode::None;
            textEditEntity_ = EntityId::invalid();
            textEditBuffer_.clear();
        } else if (input.keyPressed == VK_RETURN) {
            if (textEditMode_ == TextEditMode::RenameEntity && textEditEntity_.isValid() && scene.isAlive(textEditEntity_)) {
                if (!textEditBuffer_.empty()) scene.setNameWithUndo(textEditEntity_, textEditBuffer_);
            } else if (textEditMode_ == TextEditMode::RenameMaterial && activeMaterial_ < scene.materials().size()) {
                if (!textEditBuffer_.empty()) scene.renameMaterialWithUndo(activeMaterial_, textEditBuffer_);
            } else if (textEditMode_ == TextEditMode::ParamSplineText && textEditEntity_.isValid() && scene.isAlive(textEditEntity_)) {
                if (const auto* ps = scene.paramSplineDesc(textEditEntity_)) {
                    parametric::ParamSplineDesc next = *ps;
                    next.text = textEditBuffer_.empty() ? "Text" : textEditBuffer_;
                    scene.setParamSplineDesc(textEditEntity_, next, true);
                }
            }
            textEditMode_   = TextEditMode::None;
            textEditEntity_ = EntityId::invalid();
            textEditBuffer_.clear();
        } else if ((input.keyPressedCtrl || input.ctrlDown) && input.keyPressed == 'V') {
            std::string clip;
            if (gpu::Win32Window::readTextFromClipboard(nullptr, clip)) {
                for (u8 b : clip) {
                    if ((b >= 32u || b >= 0x80u) && b != '\r' && b != '\n' && textEditBuffer_.size() < 96) {
                        textEditBuffer_.push_back(static_cast<char>(b));
                    }
                }
            }
        } else if (input.keyPressed == VK_BACK) {
            if (!textEditBuffer_.empty()) {
                const size_t prev = utf8PrevChar(textEditBuffer_, textEditBuffer_.size());
                textEditBuffer_.erase(prev);
            }
        } else if (!input.textInput.empty() && !input.ctrlDown) {
            for (u8 b : input.textInput) {
                if ((b >= 32u || b >= 0x80u) && textEditBuffer_.size() < 96) textEditBuffer_.push_back(static_cast<char>(b));
            }
        }
    }

    if (editFieldId_ != kNumNone) {
        editCaret_ = std::min(editCaret_, editBuffer_.size());
        if (input.keyPressed == VK_ESCAPE) {
            editFieldId_ = kNumNone;
            editBuffer_.clear();
            editCaret_   = 0;
            editDirty_   = false;
        } else if (input.keyPressed == VK_RETURN) {
            commitActiveNumericField(false);
        } else if (input.keyPressed == VK_LEFT) {
            editCaret_ = utf8PrevChar(editBuffer_, editCaret_);
        } else if (input.keyPressed == VK_RIGHT) {
            editCaret_ = utf8NextChar(editBuffer_, editCaret_);
        } else if (input.keyPressed == VK_HOME) {
            editCaret_ = 0;
        } else if (input.keyPressed == VK_END) {
            editCaret_ = editBuffer_.size();
        } else if (input.keyPressed == VK_UP || input.keyPressed == VK_DOWN) {
            // Arrow key nudge starts from exact underlying value when untouched (never quantized text!)
            f64 baseVal = editStartValue_;
            if (editDirty_) {
                f64 parsed = baseVal;
                if (editor::parseFiniteExpression(editBuffer_, parsed)) baseVal = parsed;
            }
            const f64 mult = input.shiftDown ? 10.0 : ((input.ctrlDown || input.altDown) ? 0.1 : 1.0);
            const f64 step = numericWheelArrowStep(editFieldId_, baseVal, displayUnitScale(displayUnit_)) * mult;
            const f64 nextVal = baseVal + (input.keyPressed == VK_UP ? step : -step);
            if (editFieldId_ >= kPosX && editFieldId_ <= kSclZ) {
                applyCoordField(scene, bus, gizmo.coordSpace(), gizmo.pivotEdit(), editFieldId_, nextVal, true, meshes, compSel);
            } else if (isMaterialField(editFieldId_)) {
                applyMaterialField(scene, bus, editFieldId_, nextVal, true);
            } else {
                const EditorHostEvent ev = applyLightOrGenField(scene, editFieldId_, nextVal, true);
                if (ev != EditorHostEvent::None) hostEvent = ev;
            }
            editStartValue_ = nextVal;
            editBuffer_     = fmtCompact(nextVal, 4);
            editCaret_      = editBuffer_.size();
            editDirty_      = false;
        } else if ((input.keyPressedCtrl || input.ctrlDown) && input.keyPressed == 'C') {
            gpu::Win32Window::copyTextToClipboard(nullptr, editBuffer_);
        } else if ((input.keyPressedCtrl || input.ctrlDown) && input.keyPressed == 'V') {
            std::string clip;
            if (gpu::Win32Window::readTextFromClipboard(nullptr, clip) && !clip.empty()) {
                std::string clean;
                for (u8 b : clip) {
                    if ((b >= 32u || b >= 0x80u) && b != '\r' && b != '\n') clean.push_back(static_cast<char>(b));
                }
                if (!clean.empty()) {
                    if (!editDirty_) { editBuffer_.clear(); editCaret_ = 0; }
                    if (editBuffer_.size() + clean.size() <= 64) {
                        editBuffer_.insert(editCaret_, clean);
                        editCaret_ += clean.size();
                        editDirty_ = true;
                    }
                }
            }
        } else if (input.keyPressed == VK_BACK) {
            if (editCaret_ > 0) {
                const size_t prev = utf8PrevChar(editBuffer_, editCaret_);
                editBuffer_.erase(prev, editCaret_ - prev);
                editCaret_ = prev;
                editDirty_ = true;
            }
        } else if (input.keyPressed == VK_DELETE) {
            if (editCaret_ < editBuffer_.size()) {
                const size_t nxt = utf8NextChar(editBuffer_, editCaret_);
                editBuffer_.erase(editCaret_, nxt - editCaret_);
                editDirty_ = true;
            }
        } else if (!input.textInput.empty() && !input.ctrlDown) {
            std::string add;
            for (u8 b : input.textInput) {
                if (b >= 32u || b >= 0x80u) add.push_back(static_cast<char>(b));
            }
            if (!add.empty()) {
                // First typed character replaces initial formatted text cleanly (just like standard select-all on focus!)
                if (!editDirty_) { editBuffer_.clear(); editCaret_ = 0; }
                if (editBuffer_.size() + add.size() <= 64) {
                    editBuffer_.insert(editCaret_, add);
                    editCaret_ += add.size();
                    editDirty_ = true;
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // 1. Continuous drag states (Dividers, Scrubbing, HSL bars, Tree paint, DnD)
    // -------------------------------------------------------------------------
    if (treeResizing_) {
        if (input.leftDown) {
            treeHeightDip_ = std::clamp(treeResizeStartH_ + (input.mouseY - treeResizeStartY_) / sc, 40.0f, maxTreeDip);
        } else {
            treeResizing_ = false;
        }
    }
    if (curvesResizing_) {
        if (input.leftDown) {
            curvesHeightDip_ = std::clamp(curvesResizeStartH_ - (input.mouseY - curvesResizeStartY_) / sc,
                                          90.0f, std::max(90.0f, (H / sc) * 0.65f));
        } else {
            curvesResizing_ = false;
        }
    }

    // Continuous numeric scrub (horizontal/diagonal, Escape reverts with zero orphan materials, release commits 1 Undo!)
    if (scrubFieldId_ != kNumNone) {
        const bool isCoordScrub = (scrubFieldId_ >= kPosX && scrubFieldId_ <= kSclZ);
        const bool isMatScrub   = isMaterialField(scrubFieldId_);
        if (input.keyPressed == VK_ESCAPE) {
            if (isMatScrub && matAutoSplitActive_) {
                scene.rollbackAutoSplitMaterialEdit(matAutoSplitTempId_, matAutoSplitBeforeAssigns_);
                activeMaterial_ = std::min(matAutoSplitOrigId_, static_cast<u32>(scene.materials().size() - 1u));
                matAutoSplitActive_ = false;
                matAutoSplitTempId_ = kInvalidU32;
                matAutoSplitBeforeAssigns_.clear();
            } else if (scrubMutated_) {
                if (isMatScrub && activeMaterial_ < scene.materials().size()) {
                    bus.dispatch("material.update", {{"materialId", activeMaterial_}, {"material", scrubBeforeMat_}, {"recordUndo", false}});
                } else if (isCoordScrub && scrubEntity_.isValid() && scene.isAlive(scrubEntity_)) {
                    if (scrubAffectsPivot_) bus.dispatch("transform.setPivot", {{"entity", scrubEntity_}, {"pivot", scrubBeforePivot_}, {"recordUndo", false}});
                    else                    bus.dispatch("transform.setLocal", {{"entity", scrubEntity_}, {"matrix", scrubBeforeLocal_}, {"recordUndo", false}});
                } else {
                    // P1-01: Property-aware rollback for ALL generic numeric fields (Extrude/Plant/Light/Camera/Tag/Crease/etc.)!
                    const EditorHostEvent ev = applyLightOrGenField(scene, scrubFieldId_, scrubStartValue_, false);
                    if (ev != EditorHostEvent::None) hostEvent = ev;
                }
            }
            scrubFieldId_ = kNumNone;
            scrubMutated_ = false;
        } else if (input.leftDown) {
            const f64 deltaPx = static_cast<f64>((input.mouseX - scrubStartMouseX_) - (input.mouseY - scrubStartMouseY_)) / static_cast<f64>(sc);
            if (std::abs(deltaPx) > 1.5) {
                f64 step = 0.05;
                if (scrubFieldId_ >= kRotX && scrubFieldId_ <= kRotZ)           step = 0.5;
                else if (scrubFieldId_ >= kSclX && scrubFieldId_ <= kSclZ)      step = 0.01;
                else if (scrubFieldId_ == kMatIor || scrubFieldId_ == kMatSssRad) step = 0.005;
                else if (scrubFieldId_ == kMatHue)                              step = 0.5;
                else if (isMatScrub)                                            step = 0.25;
                else if (scrubFieldId_ == kTlCurFrame || scrubFieldId_ == kTlTotalFrames ||
                         scrubFieldId_ == kClnCountX || scrubFieldId_ == kClnCountY || scrubFieldId_ == kClnCountZ ||
                         scrubFieldId_ == kClnSeed || scrubFieldId_ == kPlantSeed || scrubFieldId_ == kSplineSubdiv ||
                         scrubFieldId_ == kUniteRes || scrubFieldId_ == kCamResX || scrubFieldId_ == kCamResY ||
                         scrubFieldId_ == kCamSamples)                          step = 0.25;
                else if (scrubFieldId_ >= kPosX && scrubFieldId_ <= kPosZ) {
                    const f64 base = std::max(std::abs(scrubStartValue_) * 0.005, 0.2);
                    step = base;
                }
                const f64 nextVal = scrubStartValue_ + deltaPx * step;
                scrubLastValue_ = nextVal;
                if (isCoordScrub) {
                    applyCoordField(scene, bus, gizmo.coordSpace(), gizmo.pivotEdit(), scrubFieldId_, nextVal, false, meshes, compSel);
                } else if (isMatScrub) {
                    applyMaterialField(scene, bus, scrubFieldId_, nextVal, false);
                } else {
                    const EditorHostEvent ev = applyLightOrGenField(scene, scrubFieldId_, nextVal, false);
                    if (ev != EditorHostEvent::None) hostEvent = ev;
                }
                scrubMutated_ = true;
            }
        } else {
            if (isMatScrub && matAutoSplitActive_) {
                if (scrubMutated_) {
                    activeMaterial_ = scene.commitAutoSplitMaterialEdit(matAutoSplitTempId_, matAutoSplitOrigId_, matAutoSplitBeforeAssigns_);
                } else {
                    scene.rollbackAutoSplitMaterialEdit(matAutoSplitTempId_, matAutoSplitBeforeAssigns_);
                    activeMaterial_ = std::min(matAutoSplitOrigId_, static_cast<u32>(scene.materials().size() - 1u));
                }
                matAutoSplitActive_ = false;
                matAutoSplitTempId_ = kInvalidU32;
                matAutoSplitBeforeAssigns_.clear();
            } else if (scrubMutated_) {
                if (isMatScrub && activeMaterial_ < scene.materials().size()) {
                    scene.updateMaterialWithUndo(activeMaterial_, scrubBeforeMat_, scene.materials()[activeMaterial_]);
                    activeMaterial_ = scene.deduplicateMaterialIfIdenticalWithUndo(activeMaterial_);
                } else if (isCoordScrub && scrubEntity_.isValid() && scene.isAlive(scrubEntity_)) {
                    const u32 slot = scene.toDense(scrubEntity_);
                    TransformDeltaEntry entry{};
                    TransformDeltaEntry::Item item{};
                    item.id           = scrubEntity_;
                    item.guid         = scene.guids()[slot];
                    item.affectsPivot = scrubAffectsPivot_;
                    item.beforeLocal  = scrubBeforeLocal_;
                    item.afterLocal   = scene.localTransforms()[slot];
                    item.beforePivot  = scrubBeforePivot_;
                    item.afterPivot   = scene.localPivots()[slot];
                    entry.items.push_back(item);
                    scene.commitTransformDelta(std::move(entry));
                } else if (std::abs(scrubLastValue_ - scrubStartValue_) > 1e-9) {
                    // P1-01: Revert to exact pre-scrub value, then commit ONE typed Undo transaction!
                    if (scrubFieldId_ == kMeshCreaseDeg) {
                        const EditorHostEvent ev = applyLightOrGenField(scene, scrubFieldId_, scrubLastValue_, true);
                        pendingCreaseBeforeDeg_ = static_cast<f32>(std::clamp(scrubStartValue_, 0.0, 180.0));
                        if (ev != EditorHostEvent::None) hostEvent = ev;
                    } else {
                        applyLightOrGenField(scene, scrubFieldId_, scrubStartValue_, false);
                        const EditorHostEvent ev = applyLightOrGenField(scene, scrubFieldId_, scrubLastValue_, true);
                        if (ev != EditorHostEvent::None) hostEvent = ev;
                    }
                }
            }
            scrubFieldId_ = kNumNone;
            scrubMutated_ = false;
        }
    }

    // HSL Gradient Bar continuous scrub / click (exact index.html gradH/gradS/gradL + Auto-Split/Rejoin + Escape rollback!)
    if (hslBarDragging_ >= 0) {
        const u32 fid = (hslBarDragging_ == 0) ? kMatHue : (hslBarDragging_ == 1 ? kMatSat : kMatLit);
        const f64 sens = (hslBarDragging_ == 0) ? 4.0 : (hslBarDragging_ == 1 ? 3.0 : 8.0);
        const f64 span = (hslBarDragging_ == 0) ? 30.0 : (hslBarDragging_ == 1 ? 50.0 : 25.0);
        if (input.keyPressed == VK_ESCAPE) {
            if (matAutoSplitActive_) {
                scene.rollbackAutoSplitMaterialEdit(matAutoSplitTempId_, matAutoSplitBeforeAssigns_);
                activeMaterial_ = std::min(matAutoSplitOrigId_, static_cast<u32>(scene.materials().size() - 1u));
                matAutoSplitActive_ = false;
                matAutoSplitTempId_ = kInvalidU32;
                matAutoSplitBeforeAssigns_.clear();
            } else if (activeMaterial_ < scene.materials().size()) {
                bus.dispatch("material.update", {{"materialId", activeMaterial_}, {"material", hslBeforeMat_}, {"recordUndo", false}});
            }
            hslBarDragging_ = -1;
        } else if (input.leftDown) {
            const f32 dx = input.mouseX - hslDragStartX_;
            const f32 dy = input.mouseY - hslDragStartY_;
            if (std::hypot(dx, dy) > 2.0f) hslDragMoved_ = true;
            if (hslDragMoved_) {
                const f64 delta = static_cast<f64>(dx - dy) / (sens * static_cast<f64>(sc));
                applyMaterialField(scene, bus, fid, hslDragStartVal_ + delta, false);
            }
        } else {
            if (!hslDragMoved_) {
                const Vec4f r = lastHslBarRects_[static_cast<size_t>(hslBarDragging_)];
                const f64 t = std::clamp(static_cast<f64>(input.mouseX - r.x) / std::max<f64>(r.z - r.x, 1.0), 0.0, 1.0);
                applyMaterialField(scene, bus, fid, hslDragStartVal_ + (t - 0.5) * 2.0 * span, false);
            }
            if (matAutoSplitActive_) {
                activeMaterial_ = scene.commitAutoSplitMaterialEdit(matAutoSplitTempId_, matAutoSplitOrigId_, matAutoSplitBeforeAssigns_);
                matAutoSplitActive_ = false;
                matAutoSplitTempId_ = kInvalidU32;
                matAutoSplitBeforeAssigns_.clear();
            } else if (activeMaterial_ < scene.materials().size()) {
                scene.updateMaterialWithUndo(activeMaterial_, hslBeforeMat_, scene.materials()[activeMaterial_]);
                activeMaterial_ = scene.deduplicateMaterialIfIdenticalWithUndo(activeMaterial_);
            }
            hslBarDragging_ = -1;
        }
    }

    // Camera button press-and-drag-down -> open 32x32 Target popup (#btnRender!)
    if (camBtnPressed_) {
        if (!input.leftDown) {
            camBtnPressed_ = false;
        } else if (input.mouseY - camBtnPressY_ >= 5.0f * sc) {
            camBtnPressed_ = false;
            PopupMenuItem tgt{};
            tgt.label     = "Target";
            tgt.hostEvent = EditorHostEvent::CreateTarget;
            tgt.iconOnly  = true;
            tgt.icon      = IconId::Target;
            openMenu(lastCamBtnRect_.x, lastCamBtnRect_.w, "camera-tools", {tgt});
        }
    }

    // Tree Show/Enable drag painting
    if (treePainting_) {
        if (!input.leftDown) {
            treePainting_ = false;
            treePaintSeen_.clear();
        } else {
            ensureTreeCache(scene);
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            for (const auto& [off, r] : lastVisibleRowRects_) {
                if (input.mouseY >= r.y && input.mouseY <= r.w) {
                    const u32 rowIdx = firstRow + off;
                    if (rowIdx < totalRows) {
                        const u32 slot = flatFastPath_ ? rowIdx : treeRows_[rowIdx].denseSlot;
                        const EntityId eid = scene.entityIds()[slot];
                        if (!treePaintSeen_.contains(eid.raw)) {
                            treePaintSeen_.insert(eid.raw);
                            if (treePaintIsEnable_) {
                                if (canEntityDisable(scene.kinds()[slot])) scene.setEnabledWithUndo(eid, treePaintVal_);
                            } else {
                                scene.setVisibleWithUndo(eid, treePaintVal_);
                            }
                        }
                    }
                    break;
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // 2. Render 3D Viewport Chrome (Quad Dividers + Component/Spline + 3D Gizmo + Marquee)
    // -------------------------------------------------------------------------
    if (state.quadView) {
        const f32 midX = std::round((vpRect.x + vpRect.z) * 0.5f);
        const f32 midY = std::round((vpRect.y + vpRect.w) * 0.5f);
        uiRenderer.pushRect({midX, vpRect.y, midX + 1.0f, vpRect.w}, vpRect, palette::kBgBlack);
        uiRenderer.pushRect({vpRect.x, midY, vpRect.z, midY + 1.0f}, vpRect, palette::kBgBlack);
    }

    const Vec4f activeClip = (state.activePaneClipPx.z > state.activePaneClipPx.x) ? state.activePaneClipPx : vpRect;
    if (!componentOverlay.empty())         emitDrawList(uiRenderer, componentOverlay, activeClip);
    if (!state.boundsFlashOverlay.empty()) emitDrawList(uiRenderer, state.boundsFlashOverlay, vpRect);
    if (!gizmoDrawList.empty())            emitDrawList(uiRenderer, gizmoDrawList, activeClip);

    // Passive-view Ctrl+Vertex-insert preview dot/crosshair (clipped to hovered pane, works in any passive Quad pane!)
    if (state.hasPassiveVertexPreview) {
        const Vec4f pClip = (state.passiveVertexPreviewClipPx.z > state.passiveVertexPreviewClipPx.x)
                                ? state.passiveVertexPreviewClipPx
                                : vpRect;
        const u32 col = packRgba8(92, 240, 255, 255);
        const f32 r   = 4.2f * sc;
        const f32 arm = 6.5f * sc;
        const Vec2f pt = state.passiveVertexPreviewPx;
        uiRenderer.pushRect({pt.x - r, pt.y - r, pt.x + r, pt.y + r}, pClip, col, r, packRgba8(16, 16, 16, 255), 1.5f);
        uiRenderer.pushLine({pt.x - arm, pt.y}, {pt.x + arm, pt.y}, pClip, 1.4f * sc, col);
        uiRenderer.pushLine({pt.x, pt.y - arm}, {pt.x, pt.y + arm}, pClip, 1.4f * sc, col);
    }

    if (showMarqueeRect) {
        const Vec4f mr{
            std::min(marqueeRectPx.x, marqueeRectPx.z),
            std::min(marqueeRectPx.y, marqueeRectPx.w),
            std::max(marqueeRectPx.x, marqueeRectPx.z),
            std::max(marqueeRectPx.y, marqueeRectPx.w)
        };
        uiRenderer.pushRect(mr, vpRect, packRgba8(0x63, 0x94, 0xFF, 28), 0.0f, packRgba8(0x63, 0x94, 0xFF, 230), 1.0f);
    }

    // -------------------------------------------------------------------------
    // 3. Build Yoga Flexbox Layout Tree (exact HTML #app = #frame-views + #panel)
    // -------------------------------------------------------------------------
    const bool uiCanHover = input.mouseInside || input.leftJustPressed || input.leftClicked ||
                            input.rightClicked || input.leftDoubleClicked;
    const f32 uiMouseX = uiCanHover ? input.mouseX : -1.0e6f;
    const f32 uiMouseY = uiCanHover ? input.mouseY : -1.0e6f;
    yoga.beginLayout(uiRenderer, viewW, viewH, sc, uiMouseX, uiMouseY,
                     input.leftClicked, input.leftJustPressed, input.leftDoubleClicked, input.rightClicked);

    // Viewport pane open-window 16x16 buttons (.frame-view-open top-right of each visible pane!)
    {
        const u32 paneCount = state.quadView ? 4u : 1u;
        for (u32 pi = 0; pi < paneCount; ++pi) {
            const u32 idx = state.quadView ? pi : state.activePaneIdx;
            const Vec4f pr = state.quadView ? state.panes[pi].rectPx : vpRect;
            if (pr.z - pr.x < 32.0f || pr.w - pr.y < 32.0f) continue;
            BoxStyle ob{};
            ob.posLeftDip          = (pr.z - 16.0f * sc) / sc;
            ob.posTopDip           = pr.y / sc;
            ob.widthDip            = 16.0f;
            ob.heightDip           = 16.0f;
            ob.bgColor             = 0;
            ob.hoverBgColor        = packRgba8(0x44, 0x44, 0x44, 255);
            ob.interactive         = true;
            ob.blocksViewportInput = true;
            ob.hasIcon             = true;
            ob.icon                = IconId::ViewOpen;
            yoga.beginBox(ob, kActPaneOpenBase + idx);
            yoga.endBox();
        }
    }

    // Subtle status/tool notice in top-left of viewport (only while active tool or brief toast!)
    const f64 nowSec = Clock::nowSeconds();
    std::string activeNotice;
    if (state.splineDrawActive)         activeNotice = "Spline Draw: click viewport to place points · Enter / Esc to finish";
    else if (state.splineLineCutActive) activeNotice = "Spline Line Cut: click 2 points to cut · Esc to cancel";
    else if (state.meshLineCutActive)   activeNotice = "Line Cut: click 2 points on mesh · Esc to cancel";
    else if (!toastText_.empty() && nowSec < toastExpireSec_) activeNotice = toastText_;

    if (!activeNotice.empty()) {
        uiRenderer.pushText(activeNotice, 8.0f * sc, 8.0f * sc, vpRect, FontKind::Mono, 13.0f * sc, palette::kTextEdit);
    }

    // Track nodes whose post-layout rects we need for custom drawing/hit-testing
    u32 browserWrapNode     = 0;
    u32 tabstripNode        = 0;
    u32 panelsNode          = 0;
    u32 camBtnNode          = 0;
    u32 curvesDividerNode   = 0;
    u32 curvesCanvasNode    = 0;
    u32 docBodyNode         = 0;
    u32 matPreviewNode      = 0;
    u32 refDropNode         = 0;
    EntityId refDropOwner   = EntityId::invalid();
    std::array<u32, 3> hslBarNodes{0, 0, 0};
    std::array<u32, 8> matTexSlotNodes{0, 0, 0, 0, 0, 0, 0, 0};
    std::vector<std::pair<u32, u32>> visibleRowNodes;    // (rowOffset, yogaNodeIdx)
    std::vector<std::pair<u32, u32>> rowMatTagNodes;     // (matIdx, yogaNodeIdx)
    std::vector<std::pair<u32, u32>> matCardSphereNodes; // (matIdx, yogaNodeIdx)
    std::vector<std::pair<std::filesystem::path, u32>> texLibNodes; // (path, yogaNodeIdx)
    std::vector<u32> sceneTexAssetIndices;

    // -------------------------------------------------------------------------
    // Helper: emit HTML-styled .attr-row with frameless right-aligned numeric input
    // -------------------------------------------------------------------------
    auto emitAttrNumRow = [&](const char* label, u32 fieldId, f64 val, int decimals = 2, u32 labelColor = palette::kTextDim) {
        BoxStyle row{};
        row.dir         = FlexDir::Row;
        row.align       = Align::Center;
        row.justify     = Justify::SpaceBetween;
        row.heightDip   = 20.0f;
        row.flexShrink  = 0.0f;
        yoga.beginBox(row);
        {
            BoxStyle lb{};
            lb.dir         = FlexDir::Row;
            lb.align       = Align::Center;
            lb.heightDip   = 20.0f;
            lb.interactive = true;
            lb.blocksViewportInput = true;
            yoga.beginBox(lb, kActNumScrubBase + fieldId);
            yoga.addText(label, FontKind::Mono, 13.0f, labelColor);
            yoga.endBox();

            const bool editing = (editFieldId_ == fieldId);
            BoxStyle inp{};
            inp.dir         = FlexDir::Row;
            inp.align       = Align::Center;
            inp.justify     = Justify::End;
            inp.widthDip    = 74.0f;
            inp.heightDip   = 18.0f;
            inp.padX        = 3.0f;
            inp.radiusDip   = 4.0f;
            inp.bgColor     = editing ? packRgba8(0x11, 0x11, 0x11, 255) : 0;
            inp.hoverBgColor = packRgba8(0x1E, 0x1E, 0x1E, 255);
            inp.borderColor = editing ? palette::kMatCardSel : 0;
            inp.borderWidth = editing ? 1.0f : 0.0f;
            inp.interactive = true;
            inp.blocksViewportInput = true;
            yoga.beginBox(inp, kActNumEditBase + fieldId);
            yoga.addText(editing ? withCaretMarker(editBuffer_, editCaret_) : fmtCompact(val, decimals),
                         FontKind::Mono, 13.0f,
                         editing ? packRgba8(255, 255, 255, 255) : palette::kTextEdit);
            yoga.endBox();
        }
        yoga.endBox();
    };

    auto emitTripleNumRow = [&](const char* label, u32 f0, f64 v0, u32 f1, f64 v1, u32 f2, f64 v2, int dec = 1) {
        BoxStyle row{};
        row.dir        = FlexDir::Row;
        row.align      = Align::Center;
        row.justify    = Justify::SpaceBetween;
        row.heightDip  = 20.0f;
        row.flexShrink = 0.0f;
        yoga.beginBox(row);
        yoga.addText(label, FontKind::Mono, 13.0f, palette::kTextDim);
        BoxStyle ctrls{};
        ctrls.dir   = FlexDir::Row;
        ctrls.align = Align::Center;
        ctrls.gap   = 2.0f;
        yoga.beginBox(ctrls);
        const u32 fids[3] = {f0, f1, f2};
        const f64 vals[3] = {v0, v1, v2};
        for (int i = 0; i < 3; ++i) {
            const bool ed = (editFieldId_ == fids[i]);
            BoxStyle inp{};
            inp.dir         = FlexDir::Row;
            inp.align       = Align::Center;
            inp.justify     = Justify::End;
            inp.widthDip    = 50.0f;
            inp.heightDip   = 18.0f;
            inp.padX        = 3.0f;
            inp.radiusDip   = 4.0f;
            inp.bgColor     = ed ? packRgba8(0x11, 0x11, 0x11, 255) : 0;
            inp.hoverBgColor = packRgba8(0x1E, 0x1E, 0x1E, 255);
            inp.borderColor = ed ? palette::kMatCardSel : 0;
            inp.borderWidth = ed ? 1.0f : 0.0f;
            inp.interactive = true;
            inp.blocksViewportInput = true;
            yoga.beginBox(inp, kActNumEditBase + fids[i]);
            yoga.addText(ed ? withCaretMarker(editBuffer_, editCaret_) : fmtCompact(vals[i], dec), FontKind::Mono, 13.0f,
                         ed ? packRgba8(255, 255, 255, 255) : palette::kTextEdit);
            yoga.endBox();
        }
        yoga.endBox();
        yoga.endBox();
    };

    // -------------------------------------------------------------------------
    // 4. RIGHT SIDEBAR #panel (exact 256dip width, flush right, #101010)
    // -------------------------------------------------------------------------
    {
        BoxStyle panel{};
        panel.dir                 = FlexDir::Column;
        panel.posRightDip         = 0.0f;
        panel.posTopDip           = 0.0f;
        panel.widthDip            = kSidebarWidthDip;
        panel.heightPct           = 100.0f;
        panel.bgColor             = palette::kBgDark; // #101010
        panel.blocksViewportInput = true;
        yoga.beginBox(panel);

        // === 4.1 #filebar (8 x 32x32 icons matching index.html line 22944!) ===
        {
            BoxStyle fb{};
            fb.dir        = FlexDir::Row;
            fb.align      = Align::Center;
            fb.heightDip  = 32.0f;
            fb.flexShrink = 0.0f;
            yoga.beginBox(fb);
            yoga.addIconButton(IconId::NewFile,  kActBaseHost + static_cast<u32>(EditorHostEvent::NewScene), false, 32, 32, 6);
            yoga.addIconButton(IconId::Open,     kActFileOpenMenu, false, 32, 32, 6);
            yoga.addIconButton(IconId::Save,     kActFileSaveMenu, false, 32, 32, 6);
            yoga.addIconButton(IconId::Download, kActBaseHost + static_cast<u32>(EditorHostEvent::ExportScene), false, 32, 32, 6);
            yoga.addIconButton(IconId::Share,    kActBaseHost + static_cast<u32>(EditorHostEvent::ShareScene), false, 32, 32, 6);
            yoga.addIconButton(IconId::Control,  kActToggleControl, showSceneControl_, 32, 32, 6);
            // #btnDocs ("Doc" text button, 32x32)
            {
                BoxStyle db{};
                db.dir         = FlexDir::Row;
                db.align       = Align::Center;
                db.justify     = Justify::Center;
                db.widthDip    = 32.0f;
                db.heightDip   = 32.0f;
                db.radiusDip   = 6.0f;
                db.flexShrink  = 0.0f;
                db.bgColor     = showDoc_ ? palette::kBgActiveBtn : 0;
                db.hoverBgColor = showDoc_ ? palette::kBgActiveBtn : palette::kBgHover;
                db.borderColor = showDoc_ ? palette::kBorderActive : 0;
                db.borderWidth = showDoc_ ? 1.0f : 0.0f;
                db.interactive = true;
                db.blocksViewportInput = true;
                yoga.beginBox(db, kActToggleDoc);
                yoga.addText("Doc", FontKind::Mono, 13.0f, palette::kTextEdit);
                yoga.endBox();
            }
            yoga.addIconButton(treeAllFolded_ ? IconId::BrowserFolded : IconId::BrowserUnfolded,
                               kActFoldAllTree, false, 32, 32, 6);
            yoga.endBox();
        }

        // === 4.2 #obWrap (Virtualized Objects Browser, 17dip rows) ===
        {
            BoxStyle ob{};
            ob.dir                 = FlexDir::Column;
            ob.heightDip           = treeHeightDip_;
            ob.flexShrink          = 0.0f;
            ob.bgColor             = palette::kBgDark;
            ob.clipChildren        = true;
            ob.blocksViewportInput = true;
            browserWrapNode = yoga.beginBox(ob);

            ensureTreeCache(scene);
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            constexpr f32 kRowHDip = 17.0f;
            browserVisibleRows_ = std::max<u32>(1u, static_cast<u32>(std::floor(treeHeightDip_ / kRowHDip)));
            const f64 maxScroll = std::max(0.0, static_cast<f64>(totalRows) - static_cast<f64>(browserVisibleRows_));
            browserScrollRows_  = std::clamp(browserScrollRows_, 0.0, maxScroll);
            const u32 firstRow  = static_cast<u32>(browserScrollRows_);
            const u32 drawRows  = std::min<u32>(browserVisibleRows_ + 1u, totalRows - firstRow);

            const auto& names   = scene.names();
            const auto& flags   = scene.flags();
            const auto& kinds   = scene.kinds();
            const auto& eids    = scene.entityIds();
            const auto& matIds  = scene.materialIds();
            const auto& mIdxs   = scene.meshIndices();

            visibleRowNodes.reserve(drawRows);
            for (u32 r = 0; r < drawRows; ++r) {
                const u32 rowIdx   = firstRow + r;
                const u32 slot     = flatFastPath_ ? rowIdx : treeRows_[rowIdx].denseSlot;
                const u16 indent   = flatFastPath_ ? 0u     : treeRows_[rowIdx].indent;
                const bool hasKids = flatFastPath_ ? false  : treeRows_[rowIdx].hasChildren;
                const bool expand  = flatFastPath_ ? true   : treeRows_[rowIdx].expanded;
                const EntityId eid = eids[slot];
                const bool isSel   = (flags[slot] & kEntitySelected) != 0;
                const bool isVis   = (flags[slot] & kEntityVisible) != 0;
                const bool isEn    = (flags[slot] & kEntityEnabled) != 0;
                const bool isDrop  = (browserDragging_ && browserDropRowOff_ == r);

                BoxStyle rs{};
                rs.dir                 = FlexDir::Row;
                rs.align               = Align::Center;
                rs.heightDip           = kRowHDip;
                rs.flexShrink          = 0.0f;
                rs.bgColor             = isDrop ? palette::kBgDropChild : (isSel ? palette::kBgRowSel : 0);
                rs.hoverBgColor        = isSel ? palette::kBgRowSel : palette::kBgRowHover;
                rs.interactive         = true;
                rs.blocksViewportInput = true;
                const u32 rNode = yoga.beginBox(rs, kActRowSelectBase + r);
                visibleRowNodes.emplace_back(r, rNode);

                // Indent
                if (indent > 0) {
                    BoxStyle ind{};
                    ind.widthDip   = static_cast<f32>(std::min<u16>(indent, 8)) * 14.0f;
                    ind.heightDip  = kRowHDip;
                    ind.flexShrink = 0.0f;
                    yoga.beginBox(ind);
                    yoga.endBox();
                }

                // 16x16 Fold button (or hole)
                {
                    BoxStyle fb{};
                    fb.widthDip    = 16.0f;
                    fb.heightDip   = 16.0f;
                    fb.flexShrink  = 0.0f;
                    if (hasKids) {
                        fb.interactive  = true;
                        fb.hoverBgColor = packRgba8(0x44, 0x44, 0x44, 255);
                        fb.hasIcon      = true;
                        fb.icon         = expand ? IconId::TreeMinus : IconId::TreePlus;
                    }
                    yoga.beginBox(fb, hasKids ? (kActRowFoldBase + r) : 0u);
                    yoga.endBox();
                }

                // Name box (flexGrow 1, clipped)
                {
                    const bool renaming = (textEditMode_ == TextEditMode::RenameEntity && textEditEntity_ == eid);
                    BoxStyle nb{};
                    nb.dir          = FlexDir::Row;
                    nb.align        = Align::Center;
                    nb.flexGrow     = 1.0f;
                    nb.flexShrink   = 1.0f;
                    nb.minWidthDip  = 24.0f;
                    nb.heightDip    = kRowHDip;
                    nb.padX         = 2.0f;
                    nb.clipChildren = true;
                    nb.bgColor      = renaming ? packRgba8(0x11, 0x11, 0x11, 255) : 0;
                    yoga.beginBox(nb);
                    const u32 nameCol = renaming ? packRgba8(255, 255, 255, 255) : entityPaletteColor(scene, slot);
                    std::string dispName = renaming ? (textEditBuffer_ + "_") : names[slot];
                    if (dispName.empty()) dispName = "Object_" + std::to_string(slot);
                    yoga.addText(std::move(dispName), FontKind::Mono, 13.0f, nameCol);
                    yoga.endBox();
                }

                // Right-aligned Tag Chips (16x16 each: Material sphere, UV, M, C, P)
                {
                    const u32 matId = matIds[slot];
                    const bool hasMatTag = (matId != kInvalidU32 && matId < scene.materials().size());
                    const bool hasUvTag  = (mIdxs[slot] < meshes.size() && !meshes[mIdxs[slot]].uvs.empty());
                    const bool hasMorph     = (scene.morphTag(eid) != nullptr);
                    const bool hasCurv      = (scene.curvatureTag(eid) != nullptr);
                    const bool hasQuadPatch = (scene.quadPatchTag(eid) != nullptr);
                    const bool hasPhys      = (scene.physicsTag(eid) != nullptr);

                    if (hasMatTag) {
                        const bool tSel = (selectedTagKind_ == SelectedTagKind::Material && selectedTagOwner_ == eid);
                        BoxStyle tg{};
                        tg.widthDip     = 16.0f;
                        tg.heightDip    = 16.0f;
                        tg.flexShrink   = 0.0f;
                        tg.radiusDip    = 8.0f;
                        tg.borderColor  = tSel ? packRgba8(255, 255, 255, 255) : 0;
                        tg.borderWidth  = tSel ? 1.0f : 0.0f;
                        tg.interactive  = true;
                        const u32 tn = yoga.beginBox(tg, kActRowTagMatBase + r);
                        rowMatTagNodes.emplace_back(matId, tn);
                        yoga.endBox();
                    }
                    if (hasUvTag) {
                        const bool tSel = (selectedTagKind_ == SelectedTagKind::Uv && selectedTagOwner_ == eid);
                        BoxStyle tg{};
                        tg.dir         = FlexDir::Row;
                        tg.align       = Align::Center;
                        tg.justify     = Justify::Center;
                        tg.widthDip    = 18.0f;
                        tg.heightDip   = 16.0f;
                        tg.flexShrink  = 0.0f;
                        tg.radiusDip   = 3.0f;
                        tg.bgColor     = packRgba8(0x3A, 0x3A, 0x3A, 255);
                        tg.borderColor = tSel ? packRgba8(255, 255, 255, 255) : 0;
                        tg.borderWidth = tSel ? 1.0f : 0.0f;
                        tg.interactive = true;
                        yoga.beginBox(tg, kActRowTagUvBase + r);
                        yoga.addText("UV", FontKind::Mono, 13.0f, palette::kTextEdit);
                        yoga.endBox();
                    }
                    if (hasMorph) {
                        const bool tSel = (selectedTagKind_ == SelectedTagKind::Morph && selectedTagOwner_ == eid);
                        BoxStyle tg{};
                        tg.dir         = FlexDir::Row;
                        tg.align       = Align::Center;
                        tg.justify     = Justify::Center;
                        tg.widthDip    = 16.0f;
                        tg.heightDip   = 16.0f;
                        tg.flexShrink  = 0.0f;
                        tg.radiusDip   = 3.0f;
                        tg.bgColor     = packRgba8(0x3D, 0x61, 0x6B, 255);
                        tg.borderColor = tSel ? packRgba8(255, 255, 255, 255) : 0;
                        tg.borderWidth = tSel ? 1.0f : 0.0f;
                        tg.interactive = true;
                        yoga.beginBox(tg, kActRowTagMorphBase + r);
                        yoga.addText("M", FontKind::Mono, 12.5f, packRgba8(0xC7, 0xE3, 0xE8, 255));
                        yoga.endBox();
                    }
                    if (hasCurv) {
                        const bool tSel = (selectedTagKind_ == SelectedTagKind::Curvature && selectedTagOwner_ == eid);
                        BoxStyle tg{};
                        tg.dir         = FlexDir::Row;
                        tg.align       = Align::Center;
                        tg.justify     = Justify::Center;
                        tg.widthDip    = 16.0f;
                        tg.heightDip   = 16.0f;
                        tg.flexShrink  = 0.0f;
                        tg.radiusDip   = 3.0f;
                        tg.bgColor     = packRgba8(0x52, 0x6B, 0x82, 255);
                        tg.borderColor = tSel ? packRgba8(255, 255, 255, 255) : 0;
                        tg.borderWidth = tSel ? 1.0f : 0.0f;
                        tg.interactive = true;
                        yoga.beginBox(tg, kActRowTagCurvBase + r);
                        yoga.addText("C", FontKind::Mono, 12.5f, packRgba8(0xE8, 0xF2, 0xFA, 255));
                        yoga.endBox();
                    }
                    if (hasQuadPatch) {
                        const bool tSel = (selectedTagKind_ == SelectedTagKind::QuadPatch && selectedTagOwner_ == eid);
                        BoxStyle tg{};
                        tg.dir         = FlexDir::Row;
                        tg.align       = Align::Center;
                        tg.justify     = Justify::Center;
                        tg.widthDip    = 16.0f;
                        tg.heightDip   = 16.0f;
                        tg.flexShrink  = 0.0f;
                        tg.radiusDip   = 3.0f;
                        tg.bgColor     = packRgba8(0x2D, 0x5C, 0x66, 255);
                        tg.borderColor = tSel ? packRgba8(255, 255, 255, 255) : 0;
                        tg.borderWidth = tSel ? 1.0f : 0.0f;
                        tg.interactive = true;
                        yoga.beginBox(tg, kActRowTagQuadPatchBase + r);
                        yoga.addText("Q", FontKind::Mono, 12.5f, packRgba8(0xD6, 0xF4, 0xFA, 255));
                        yoga.endBox();
                    }
                    if (hasPhys) {
                        const bool tSel = (selectedTagKind_ == SelectedTagKind::Physics && selectedTagOwner_ == eid);
                        BoxStyle tg{};
                        tg.dir         = FlexDir::Row;
                        tg.align       = Align::Center;
                        tg.justify     = Justify::Center;
                        tg.widthDip    = 16.0f;
                        tg.heightDip   = 16.0f;
                        tg.flexShrink  = 0.0f;
                        tg.radiusDip   = 3.0f;
                        tg.bgColor     = packRgba8(0x2F, 0x7D, 0x6E, 255);
                        tg.borderColor = tSel ? packRgba8(255, 255, 255, 255) : 0;
                        tg.borderWidth = tSel ? 1.0f : 0.0f;
                        tg.interactive = true;
                        yoga.beginBox(tg, kActRowTagPhysBase + r);
                        yoga.addText("P", FontKind::Mono, 12.5f, packRgba8(0xE3, 0xFF, 0xF9, 255));
                        yoga.endBox();
                    }
                }

                // Right 32dip group: Show/Hide (16x16) + Enable/Disable (16x16)
                {
                    BoxStyle sh{};
                    sh.widthDip     = 16.0f;
                    sh.heightDip    = 16.0f;
                    sh.flexShrink   = 0.0f;
                    sh.hoverBgColor = packRgba8(0x44, 0x44, 0x44, 255);
                    sh.interactive  = true;
                    sh.hasIcon      = true;
                    sh.icon         = isVis ? IconId::TreeShow : IconId::TreeHide;
                    yoga.beginBox(sh, kActRowShowBase + r);
                    yoga.endBox();

                    const bool hasEn = canEntityDisable(kinds[slot]);
                    BoxStyle en{};
                    en.widthDip     = 16.0f;
                    en.heightDip    = 16.0f;
                    en.flexShrink   = 0.0f;
                    if (hasEn) {
                        en.hoverBgColor = packRgba8(0x44, 0x44, 0x44, 255);
                        en.interactive  = true;
                        en.hasIcon      = true;
                        en.icon         = isEn ? IconId::TreeEnable : IconId::TreeDisable;
                    }
                    yoga.beginBox(en, hasEn ? (kActRowEnableBase + r) : 0u);
                    yoga.endBox();
                }

                yoga.endBox(); // row
            }
            yoga.endBox(); // #obWrap
        }

        // === 4.3 #tabstrip (36dip tall, #000 bg, resizable divider + 7 tabs + right actions) ===
        {
            BoxStyle ts{};
            ts.dir                 = FlexDir::Row;
            ts.align               = Align::End;
            ts.justify             = Justify::SpaceBetween;
            ts.heightDip           = 36.0f;
            ts.flexShrink          = 0.0f;
            ts.bgColor             = palette::kBgBlack; // #000000
            ts.blocksViewportInput = true;
            tabstripNode = yoga.beginBox(ts);

            // Left .tabgrp (7 x 32x32)
            BoxStyle tg{};
            tg.dir = FlexDir::Row;
            yoga.beginBox(tg);
            constexpr std::array<std::pair<PanelTab, IconId>, 7> kTabs = {{
                {PanelTab::Attributes, IconId::TabAttributes},
                {PanelTab::Objects,    IconId::TabObjects},
                {PanelTab::MatEditor,  IconId::TabMaterialMgr},
                {PanelTab::Materials,  IconId::TabMaterials},
                {PanelTab::Textures,   IconId::TabTextures},
                {PanelTab::Plugins,    IconId::TabPlugins},
                {PanelTab::Shaders,    IconId::TabShaders},
            }};
            for (const auto& [tab, ico] : kTabs) {
                const bool on = (activeTab_ == tab);
                BoxStyle tb{};
                tb.widthDip       = 32.0f;
                tb.heightDip      = 32.0f;
                tb.flexShrink     = 0.0f;
                tb.bgColor        = on ? palette::kBgDark : palette::kBgBlack;
                tb.hoverBgColor   = on ? palette::kBgDark : packRgba8(0x11, 0x11, 0x11, 255);
                tb.borderTopColor = on ? palette::kTabTopLine : 0; // #8fb8ff
                tb.interactive    = true;
                tb.hasIcon        = true;
                tb.icon           = ico;
                yoga.beginBox(tb, kActTabBase + static_cast<u32>(tab));
                yoga.endBox();
            }
            yoga.endBox();

            // Right .tabact (Add Material on MatEditor / Delete Unused on Materials)
            if (activeTab_ == PanelTab::MatEditor) {
                yoga.addIconButton(IconId::TabAddMaterial, kActMatAdd, false, 32, 32, 6);
            } else if (activeTab_ == PanelTab::Materials && scene.materials().size() > 1) {
                yoga.addIconButton(IconId::TabDeleteUnused, kActMatCleanup, false, 32, 32, 6);
            }

            yoga.endBox(); // #tabstrip
        }

        // === 4.4 #panels (flex: 1 — active tab content!) ===
        {
            BoxStyle pn{};
            pn.dir                 = FlexDir::Column;
            pn.flexGrow            = 1.0f;
            pn.flexShrink          = 1.0f;
            pn.minHeightDip        = 100.0f;
            pn.clipChildren        = true;
            pn.bgColor             = palette::kBgDark;
            pn.blocksViewportInput = true;
            if (activeTab_ == PanelTab::Attributes || activeTab_ == PanelTab::MatEditor) {
                pn.scrollOffsetYDip = panelScrollDip_;
            } else if (activeTab_ == PanelTab::Materials) {
                pn.hasChecker       = true;
                pn.checkerBColor    = palette::kBgCheckerB;
                pn.checkerCellDip   = 8.0f;
                pn.scrollOffsetYDip = matListScrollDip_;
            } else if (activeTab_ == PanelTab::Textures) {
                pn.scrollOffsetYDip = texGridScrollDip_;
            }
            panelsNode = yoga.beginBox(pn);

            // -----------------------------------------------------------------
            // TAB 0: Attributes Manager (#attributesPanel)
            // -----------------------------------------------------------------
            if (activeTab_ == PanelTab::Attributes) {
                BoxStyle ac{};
                ac.dir  = FlexDir::Column;
                ac.padX = 4.0f;
                ac.padY = 4.0f;
                yoga.beginBox(ac);

                const EntityId sel = scene.selectedEntity();
                if (sel.isValid() && scene.isAlive(sel)) {
                    const u32 slot = scene.toDense(sel);
                    const EntityKind k = scene.kinds()[slot];
                    const f64 uSc = displayUnitScale(displayUnit_);

                    // Selected Tag Attributes (Morph / Curvature / Physics)
                    if (selectedTagKind_ == SelectedTagKind::Morph && selectedTagOwner_ == sel && scene.morphTag(sel)) {
                        const MorphTag* mt = scene.morphTag(sel);
                        BoxStyle r{}; r.dir = FlexDir::Row; r.align = Align::Center; r.justify = Justify::SpaceBetween; r.heightDip = 22.0f;
                        yoga.beginBox(r);
                        yoga.addButton("Solve",     kActMorphModeSolve, mt->mode == MorphMode::Solve,     12.5f, 5, 2);
                        yoga.addButton("Modelling", kActMorphModeModel, mt->mode == MorphMode::Modelling, 12.5f, 5, 2);
                        yoga.addButton("Edit",      kActMorphModeEdit,  mt->mode == MorphMode::Edit,      12.5f, 5, 2);
                        yoga.endBox();
                        const u32 poseCap = static_cast<u32>(std::min<size_t>(mt->poses.size(), 32u));
                        for (u32 pi = 0; pi < poseCap; ++pi) {
                            const MorphPose& pose = mt->poses[pi];
                            const bool isActivePose = (pi == mt->activePoseIndex);
                            BoxStyle pr{}; pr.dir = FlexDir::Row; pr.align = Align::Center; pr.justify = Justify::SpaceBetween; pr.heightDip = 20.0f; pr.padTop = 2.0f;
                            yoga.beginBox(pr);
                            yoga.addButton(truncStr(pose.name, 11).c_str(), kActMorphSelBase + pi, isActivePose, 11.5f, 4, 1.5f);
                            BoxStyle pbg{}; pbg.dir = FlexDir::Row; pbg.gap = 1.5f; yoga.beginBox(pbg);
                            const char* interpLbl = (pose.interp == MorphInterp::Linear) ? "Lin"
                                                  : (pose.interp == MorphInterp::Arc ? "Arc" : "Spl");
                            yoga.addButton(interpLbl, kActMorphInterpBase + pi, pose.interp != MorphInterp::Linear, 10.5f, 3.5f, 1.5f);
                            if (pi > 0) yoga.addButton("^", kActMorphMoveUpBase + pi, false, 10.5f, 3.0f, 1.5f);
                            if (pi + 1u < poseCap) yoga.addButton("v", kActMorphMoveDnBase + pi, false, 10.5f, 3.0f, 1.5f);
                            yoga.addButton("\xC3\x97", kActMorphDelBase + pi, false, 11.0f, 3.5f, 1.5f);
                            yoga.endBox();
                            yoga.endBox();
                            emitAttrNumRow("weight %", kMorphWeightBase + pi, pose.weight, 1);
                        }
                        BoxStyle ab{}; ab.dir = FlexDir::Row; ab.gap = 4.0f; ab.padTop = 4.0f; yoga.beginBox(ab);
                        yoga.addButton("Add Morph", kActBaseHost + static_cast<u32>(EditorHostEvent::MorphCapturePose),
                                       false, 12.0f, 5, 2.5f);
                        if (mt->mode == MorphMode::Edit && !mt->poses.empty()) {
                            yoga.addButton("Update Pose", kActBaseHost + static_cast<u32>(EditorHostEvent::MorphUpdateActivePose),
                                           true, 12.0f, 5, 2.5f);
                        }
                        yoga.endBox();
                    } else if (selectedTagKind_ == SelectedTagKind::Curvature && selectedTagOwner_ == sel && scene.curvatureTag(sel)) {
                        const CurvatureTag* ct = scene.curvatureTag(sel);
                        BoxStyle r{}; r.dir = FlexDir::Row; r.align = Align::Center; r.justify = Justify::SpaceBetween; r.heightDip = 22.0f;
                        yoga.beginBox(r);
                        yoga.addText("mode", FontKind::Mono, 13.0f, palette::kTextDim);
                        BoxStyle bg{}; bg.dir = FlexDir::Row; bg.gap = 2.0f; yoga.beginBox(bg);
                        yoga.addButton("Bend",     kActCurvModeBend,  ct->mode == CurvatureMode::Bend,     12.5f, 5, 1.5f);
                        yoga.addButton("Gaussian", kActCurvModeGauss, ct->mode == CurvatureMode::Gaussian, 12.5f, 5, 1.5f);
                        yoga.endBox(); yoga.endBox();
                        emitAttrNumRow((std::string("smooth ") + displayUnitSuffix(displayUnit_)).c_str(), kCurvSmooth, ct->smooth * uSc, 2);
                        BoxStyle r2{}; r2.dir = FlexDir::Row; r2.align = Align::Center; r2.justify = Justify::SpaceBetween; r2.heightDip = 20.0f;
                        yoga.beginBox(r2);
                        yoga.addText("retopology", FontKind::Mono, 13.0f, palette::kTextDim);
                        yoga.addButton(ct->retopology ? "on" : "off", kActCurvRetopoTog, ct->retopology, 12.5f, 5, 1.5f);
                        yoga.endBox();
                        if (ct->retopology) {
                            emitAttrNumRow("angle \xC2\xB0", kCurvAngle, ct->angleDeg, 1);
                            emitAttrNumRow((std::string("deviation ") + displayUnitSuffix(displayUnit_)).c_str(), kCurvDev, ct->deviation * uSc, 3);
                        }
                    } else if (selectedTagKind_ == SelectedTagKind::QuadPatch && selectedTagOwner_ == sel && scene.quadPatchTag(sel)) {
                        const QuadPatchTag* qt = scene.quadPatchTag(sel);
                        emitAttrNumRow("cells", kQuadPatchCells, static_cast<f64>(qt->cells), 0);
                    } else if (selectedTagKind_ == SelectedTagKind::Physics && selectedTagOwner_ == sel && scene.physicsTag(sel)) {
                        const SplinePhysicsTag* pt = scene.physicsTag(sel);
                        BoxStyle r{}; r.dir = FlexDir::Row; r.align = Align::Center; r.justify = Justify::SpaceBetween; r.heightDip = 20.0f;
                        yoga.beginBox(r);
                        yoga.addText("physics", FontKind::Mono, 13.0f, palette::kTextDim);
                        BoxStyle bg{}; bg.dir = FlexDir::Row; bg.gap = 3.0f; yoga.beginBox(bg);
                        yoga.addButton(pt->enabled ? "on" : "off", kActPhysicsToggle, pt->enabled, 12.5f, 5, 1.5f);
                        yoga.addButton("reset", kActPhysicsReset, false, 12.5f, 5, 1.5f);
                        yoga.endBox(); yoga.endBox();
                        emitAttrNumRow("stiffness", kPhysStiff,    pt->stretchStiff, 2);
                        emitAttrNumRow("bend",      kPhysBend,     pt->bendStiff,    2);
                        emitAttrNumRow("follow",    kPhysFollow,   pt->followStiff,  2);
                        emitAttrNumRow("damping",   kPhysDamp,     pt->damping,      3);
                        emitAttrNumRow("mass",      kPhysVertMass, pt->vertexMass,   2);
                        emitTripleNumRow("gravity", kPhysGravityX, pt->gravity.x, kPhysGravityY, pt->gravity.y, kPhysGravityZ, pt->gravity.z, 2);
                        BoxStyle gr{}; gr.dir = FlexDir::Row; gr.align = Align::Center; gr.justify = Justify::SpaceBetween; gr.heightDip = 20.0f;
                        yoga.beginBox(gr);
                        yoga.addText("ground", FontKind::Mono, 13.0f, palette::kTextDim);
                        yoga.addButton(pt->hasGroundY ? "on" : "off", kActPhysicsGroundTog, pt->hasGroundY, 12.0f, 5, 1.5f);
                        yoga.endBox();
                        if (pt->hasGroundY) {
                            emitAttrNumRow((std::string("ground y ") + displayUnitSuffix(displayUnit_)).c_str(), kPhysGroundY, pt->groundY * uSc, 2);
                        }
                        emitAttrNumRow("iterations", kPhysIters, static_cast<f64>(pt->iterations), 0);
                        BoxStyle pb{}; pb.dir = FlexDir::Row; pb.wrap = true; pb.gap = 3.0f; pb.padTop = 4.0f;
                        yoga.beginBox(pb);
                        yoga.addButton("Pin Verts",   kActBaseHost + static_cast<u32>(EditorHostEvent::PhysicsPinSelectedVerts),   false, 11.5f, 4, 2);
                        yoga.addButton("Unpin",       kActBaseHost + static_cast<u32>(EditorHostEvent::PhysicsUnpinSelectedVerts), false, 11.5f, 4, 2);
                        const std::string colLbl = "Bind Col (" + std::to_string(pt->colliderEntityGuids.size()) + ")";
                        yoga.addButton(colLbl.c_str(), kActBaseHost + static_cast<u32>(EditorHostEvent::PhysicsBindCollider), false, 11.5f, 4, 2);
                        yoga.endBox();
                    }
                    // Object-Type Attributes (matching index.html renderAttributes() for ALL 27 types!)
                    else if (k == EntityKind::Mesh) {
                        emitAttrNumRow("Crease Angle", kMeshCreaseDeg, state.selectedCreaseDeg, 1);
                        if (state.editMode != mesh_edit::EditMode::Object) {
                            BoxStyle r{}; r.dir = FlexDir::Row; r.align = Align::Center; r.justify = Justify::SpaceBetween; r.heightDip = 22.0f;
                            yoga.beginBox(r);
                            yoga.addText("Soft Sel", FontKind::Mono, 13.0f, palette::kTextDim);
                            yoga.addButton(state.softSelection ? "on" : "off",
                                           kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleSoftSelection),
                                           state.softSelection, 12.5f, 6, 1.5f);
                            yoga.endBox();
                            if (state.softSelection) {
                                emitAttrNumRow("radius", kSoftSelRadius, state.softSelRadius * uSc, 2);
                            }
                            BoxStyle tools{}; tools.dir = FlexDir::Row; tools.wrap = true; tools.gap = 3.0f; tools.padTop = 4.0f;
                            yoga.beginBox(tools);
                            yoga.addButton("Extrude", kActBaseHost + static_cast<u32>(EditorHostEvent::ComponentExtrude), false, 12.0f, 5, 2);
                            yoga.addButton("Line Cut", kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleMeshLineCut), state.meshLineCutActive, 12.0f, 5, 2);
                            yoga.addButton("Close Hole", kActBaseHost + static_cast<u32>(EditorHostEvent::MeshCloseHole), false, 12.0f, 5, 2);
                            yoga.addButton("Bridge", kActBaseHost + static_cast<u32>(EditorHostEvent::MeshBridge), false, 12.0f, 5, 2);
                            yoga.addButton("Loop", kActBaseHost + static_cast<u32>(EditorHostEvent::MeshSelectLoop), false, 12.0f, 5, 2);
                            yoga.addButton("Island", kActBaseHost + static_cast<u32>(EditorHostEvent::MeshSelectIsland), false, 12.0f, 5, 2);
                            yoga.endBox();
                        }
                    } else if (k == EntityKind::ParamSolid) {
                        if (const auto* pd = scene.paramSolidDesc(sel)) {
                            if (pd->shape == SplineShapeType::Cube) {
                                emitAttrNumRow("size x", kParamDim1, pd->sizeX * uSc, 2);
                                emitAttrNumRow("size y", kParamDim2, pd->sizeY * uSc, 2);
                                emitAttrNumRow("size z", kParamDim3, pd->sizeZ * uSc, 2);
                            } else if (pd->shape == SplineShapeType::Cylinder) {
                                emitAttrNumRow("diameter", kParamDim1, pd->diameter * uSc, 2);
                                emitAttrNumRow("height",   kParamDim2, pd->height * uSc,   2);
                                emitAttrNumRow("angle approx", kParamDim3, pd->approxAngleDeg, 0);
                            } else if (pd->shape == SplineShapeType::Tube) {
                                emitAttrNumRow("outer diam", kParamDim1, pd->outerDiameter * uSc, 2);
                                emitAttrNumRow("inner diam", kParamDim2, pd->innerDiameter * uSc, 2);
                                emitAttrNumRow("height",     kParamDim3, pd->height * uSc, 2);
                                emitAttrNumRow("angle approx", kParamDim4, pd->approxAngleDeg, 0);
                            } else if (pd->shape == SplineShapeType::Sphere) {
                                emitAttrNumRow("diameter",     kParamDim1, pd->diameter * uSc, 2);
                                emitAttrNumRow("angle approx", kParamDim2, pd->approxAngleDeg, 0);
                            } else if (pd->shape == SplineShapeType::Capsule) {
                                emitAttrNumRow("diameter",     kParamDim1, pd->diameter * uSc, 2);
                                emitAttrNumRow("cyl height",   kParamDim2, pd->height * uSc, 2);
                                emitAttrNumRow("total height", kParamDim3, pd->totalHeight * uSc, 2);
                                emitAttrNumRow("angle approx", kParamDim4, pd->approxAngleDeg, 0);
                            } else {
                                // Nut / Washer / Bolt
                                BoxStyle r1{}; r1.dir = FlexDir::Row; r1.align = Align::Center; r1.justify = Justify::SpaceBetween; r1.heightDip = 20.0f;
                                yoga.beginBox(r1);
                                yoga.addText("type", FontKind::Mono, 13.0f, palette::kTextDim);
                                yoga.addButton(pd->hardwareType + " \xE2\x86\x95", kActParamHwTypeCyc, false, 12.5f, 5, 1.5f);
                                yoga.endBox();
                                BoxStyle r2{}; r2.dir = FlexDir::Row; r2.align = Align::Center; r2.justify = Justify::SpaceBetween; r2.heightDip = 20.0f;
                                yoga.beginBox(r2);
                                yoga.addText("size", FontKind::Mono, 13.0f, palette::kTextDim);
                                yoga.addButton(pd->hardwareSize + " \xE2\x86\x95", kActParamHwSizeCyc, false, 12.5f, 5, 1.5f);
                                yoga.endBox();
                                if (pd->shape == SplineShapeType::Bolt) {
                                    emitAttrNumRow("length", kParamDim1, pd->boltLength * uSc, 1);
                                    emitAttrNumRow("angle approx", kParamDim2, pd->approxAngleDeg, 0);
                                }
                            }
                        }
                    } else if (k == EntityKind::ParamSpline) {
                        if (const auto* ps = scene.paramSplineDesc(sel)) {
                            if (ps->shape == SplineShapeType::Square) {
                                emitAttrNumRow("side 1", kParamDim1, ps->side1 * uSc, 2);
                                emitAttrNumRow("side 2", kParamDim2, ps->side2 * uSc, 2);
                            } else if (ps->shape == SplineShapeType::Circle) {
                                emitAttrNumRow("diameter",     kParamDim1, ps->diameter * uSc, 2);
                                emitAttrNumRow("angle approx", kParamDim2, ps->approxAngleDeg, 0);
                            } else if (ps->shape == SplineShapeType::Polyhedron) {
                                emitAttrNumRow("faces",    kParamDim1, static_cast<f64>(ps->faces), 0);
                                emitAttrNumRow("diameter", kParamDim2, ps->diameter * uSc, 2);
                            } else if (ps->shape == SplineShapeType::Text) {
                                const bool edT = (textEditMode_ == TextEditMode::ParamSplineText && textEditEntity_ == sel);
                                BoxStyle ta{};
                                ta.dir = FlexDir::Row; ta.align = Align::Start; ta.heightDip = 48.0f;
                                ta.padX = 4.0f; ta.padY = 4.0f; ta.radiusDip = 4.0f;
                                ta.bgColor = packRgba8(0x11, 0x11, 0x11, 255);
                                ta.borderColor = edT ? palette::kMatCardSel : 0;
                                ta.borderWidth = edT ? 1.0f : 0.0f;
                                ta.interactive = true; ta.blocksViewportInput = true;
                                yoga.beginBox(ta, kActParamTextEdit);
                                yoga.addText(edT ? (textEditBuffer_ + "_") : ps->text, FontKind::Mono, 13.0f, palette::kTextEdit);
                                yoga.endBox();
                                emitAttrNumRow("height",       kParamDim1, ps->textHeight * uSc, 2);
                                emitAttrNumRow("angle approx", kParamDim2, ps->approxAngleDeg, 0);
                            } else if (ps->shape == SplineShapeType::Helix) {
                                emitAttrNumRow("start diam", kParamDim1, ps->startDiameter * uSc, 2);
                                emitAttrNumRow("end diam",   kParamDim2, ps->endDiameter * uSc, 2);
                                emitAttrNumRow("pitch",      kParamDim3, ps->pitch * uSc, 2);
                                emitAttrNumRow("turns",      kParamDim4, ps->turns, 2);
                            } else if (ps->shape == SplineShapeType::Gear) {
                                emitAttrNumRow("teeth",     kParamDim1, static_cast<f64>(ps->teeth), 0);
                                emitAttrNumRow("module",    kParamDim2, ps->moduleMm, 2);
                                emitAttrNumRow("bore diam", kParamDim3, ps->boreDiameter * uSc, 2);
                                emitAttrNumRow("angle approx", kParamDim4, ps->approxAngleDeg, 0);
                            } else if (ps->shape == SplineShapeType::Pulley) {
                                BoxStyle pr{}; pr.dir = FlexDir::Row; pr.align = Align::Center; pr.justify = Justify::SpaceBetween; pr.heightDip = 22.0f;
                                yoga.beginBox(pr);
                                yoga.addText("profile", FontKind::Mono, 13.0f, palette::kTextDim);
                                BoxStyle pg{}; pg.dir = FlexDir::Row; pg.gap = 2.0f; yoga.beginBox(pg);
                                static constexpr const char* kProfs[5] = {"GT2", "GT3", "GT5", "H3M", "H5M"};
                                for (u32 pi = 0; pi < 5; ++pi) {
                                    yoga.addButton(kProfs[pi], kActPulleyProfBase + pi, ps->pulleyProfile == kProfs[pi], 11.5f, 3.5f, 1.5f);
                                }
                                yoga.endBox(); yoga.endBox();
                                emitAttrNumRow("teeth",     kParamDim1, static_cast<f64>(ps->teeth), 0);
                                emitAttrNumRow("bore diam", kParamDim3, ps->boreDiameter * uSc, 2);
                                emitAttrNumRow("angle approx", kParamDim4, ps->approxAngleDeg, 0);
                            }
                        }
                    } else if (k == EntityKind::SplinePatch || k == EntityKind::Spline) {
                        SplinePatchMode pm = SplinePatchMode::Cad;
                        u32 sub = 6; bool autoL = true;
                        bool isPatch = (k == EntityKind::SplinePatch);
                        if (const auto* sp = scene.splinePatchParams(sel)) { pm = sp->mode; sub = sp->subdiv; autoL = sp->autoLod; }
                        else if (const auto* sd = scene.splineData(sel))   { pm = sd->patchMode; sub = sd->subdiv; autoL = sd->autoLod; isPatch = sd->isSurfacePatch; }

                        if (k == EntityKind::SplinePatch || isPatch) {
                            BoxStyle r1{}; r1.dir = FlexDir::Row; r1.align = Align::Center; r1.justify = Justify::SpaceBetween; r1.heightDip = 22.0f;
                            yoga.beginBox(r1);
                            yoga.addText("mode", FontKind::Mono, 13.0f, palette::kTextDim);
                            BoxStyle bg{}; bg.dir = FlexDir::Row; bg.gap = 2.0f; yoga.beginBox(bg);
                            yoga.addButton("cad",     kActSplineModeCad, pm == SplinePatchMode::Cad,     12.5f, 5, 1.5f);
                            yoga.addButton("organic", kActSplineModeOrg, pm == SplinePatchMode::Organic, 12.5f, 5, 1.5f);
                            yoga.endBox(); yoga.endBox();
                            if (pm == SplinePatchMode::Organic) {
                                emitAttrNumRow("subdivision", kSplineSubdiv, static_cast<f64>(sub), 0);
                            }
                            BoxStyle r2{}; r2.dir = FlexDir::Row; r2.align = Align::Center; r2.justify = Justify::SpaceBetween; r2.heightDip = 20.0f;
                            yoga.beginBox(r2);
                            yoga.addText("auto lod", FontKind::Mono, 13.0f, palette::kTextDim);
                            yoga.addButton(autoL ? "on" : "off", kActSplineLodTog, autoL, 12.5f, 5, 1.5f);
                            yoga.endBox();
                        }
                        if (k == EntityKind::Spline) {
                            BoxStyle tools{}; tools.dir = FlexDir::Row; tools.wrap = true; tools.gap = 3.0f; tools.padTop = 4.0f;
                            yoga.beginBox(tools);
                            yoga.addButton("Patch",   kActSplinePatchTog, isPatch, 12.0f, 5, 2);
                            yoga.addButton("Split",   kActBaseHost + static_cast<u32>(EditorHostEvent::SplineSubdivideSeg), false, 12.0f, 5, 2);
                            yoga.addButton("Smooth",  kActBaseHost + static_cast<u32>(EditorHostEvent::SplineToggleSmooth), false, 12.0f, 5, 2);
                            yoga.addButton("Equal",   kActBaseHost + static_cast<u32>(EditorHostEvent::SplineEqualHandles), false, 12.0f, 5, 2);
                            yoga.addButton("Outline", kActBaseHost + static_cast<u32>(EditorHostEvent::SplineOutline), false, 12.0f, 5, 2);
                            yoga.addButton("Bevel",   kActBaseHost + static_cast<u32>(EditorHostEvent::SplineBevel), false, 12.0f, 5, 2);
                            yoga.addButton("Border",  kActBaseHost + static_cast<u32>(EditorHostEvent::SplineToggleBorder), false, 12.0f, 5, 2);
                            yoga.addButton("Cut",     kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleSplineLineCut), state.splineLineCutActive, 12.0f, 5, 2);
                            yoga.endBox();
                        }
                    } else if (k == EntityKind::Extrude) {
                        if (const auto* ep = scene.extrudeParams(sel)) {
                            emitAttrNumRow("offset", kExtDepth, ep->depth * uSc, 2);
                            BoxStyle cr{}; cr.dir = FlexDir::Row; cr.align = Align::Center; cr.justify = Justify::SpaceBetween; cr.heightDip = 22.0f;
                            yoga.beginBox(cr);
                            yoga.addText("Caps", FontKind::Mono, 13.0f, palette::kTextDim);
                            BoxStyle cg{}; cg.dir = FlexDir::Row; cg.gap = 2.0f; yoga.beginBox(cg);
                            yoga.addButton("Start", kActExtCapStart, ep->capStart, 12.5f, 5, 1.5f);
                            yoga.addButton("End",   kActExtCapEnd,   ep->capEnd,   12.5f, 5, 1.5f);
                            yoga.endBox(); yoga.endBox();
                            if (ep->capStart) {
                                const f64 sb = ep->startBevelSize >= 0.0 ? ep->startBevelSize : ep->bevelSize;
                                emitAttrNumRow("start fillet", kExtBevel, sb * uSc, 2);
                                BoxStyle sr{}; sr.dir = FlexDir::Row; sr.align = Align::Center; sr.justify = Justify::SpaceBetween; sr.heightDip = 20.0f;
                                yoga.beginBox(sr);
                                yoga.addText("start type", FontKind::Mono, 12.5f, palette::kTextDim);
                                yoga.addButton(ep->startBevelRound ? "round" : "flat", kActExtStartTypeTog, ep->startBevelRound, 12.0f, 5, 1.5f);
                                yoga.endBox();
                            }
                            if (ep->capEnd) {
                                const f64 eb = ep->endBevelSize >= 0.0 ? ep->endBevelSize : ep->bevelSize;
                                emitAttrNumRow("end fillet", kExtEndBevel, eb * uSc, 2);
                                BoxStyle er{}; er.dir = FlexDir::Row; er.align = Align::Center; er.justify = Justify::SpaceBetween; er.heightDip = 20.0f;
                                yoga.beginBox(er);
                                yoga.addText("end type", FontKind::Mono, 12.5f, palette::kTextDim);
                                yoga.addButton(ep->endBevelRound ? "round" : "flat", kActExtEndTypeTog, ep->endBevelRound, 12.0f, 5, 1.5f);
                                yoga.endBox();
                            }
                            BoxStyle dr{}; dr.dir = FlexDir::Row; dr.align = Align::Center; dr.justify = Justify::SpaceBetween; dr.heightDip = 20.0f;
                            yoga.beginBox(dr);
                            yoga.addText("direction", FontKind::Mono, 12.5f, palette::kTextDim);
                            yoga.addButton(ep->hasCustomDir ? "custom" : "auto", kActExtCustomDirTog, ep->hasCustomDir, 12.0f, 5, 1.5f);
                            yoga.endBox();
                            if (ep->hasCustomDir) {
                                emitTripleNumRow("dir", kExtCustomDirX, ep->customDir.x, kExtCustomDirY, ep->customDir.y, kExtCustomDirZ, ep->customDir.z, 2);
                            }
                        }
                    } else if (k == EntityKind::Lathe) {
                        if (const auto* lp = scene.latheParams(sel)) {
                            emitAttrNumRow("angle", kLatAngle, lp->angleDeg, 1);
                            BoxStyle ar{}; ar.dir = FlexDir::Row; ar.align = Align::Center; ar.justify = Justify::SpaceBetween; ar.heightDip = 22.0f;
                            yoga.beginBox(ar);
                            yoga.addText("axis", FontKind::Mono, 13.0f, palette::kTextDim);
                            BoxStyle ag{}; ag.dir = FlexDir::Row; ag.gap = 2.0f; yoga.beginBox(ag);
                            yoga.addButton("X", kActLatAxisX, lp->axis == 0, 12.5f, 6, 1.5f);
                            yoga.addButton("Y", kActLatAxisY, lp->axis == 1, 12.5f, 6, 1.5f);
                            yoga.addButton("Z", kActLatAxisZ, lp->axis == 2, 12.5f, 6, 1.5f);
                            yoga.endBox(); yoga.endBox();
                        }
                    } else if (k == EntityKind::Sweep) {
                        if (const auto* sp = scene.sweepParams(sel)) {
                            emitAttrNumRow("twist",     kSwpTwist, sp->twistDeg, 1);
                            emitAttrNumRow("scale end", kSwpScale, sp->scaleEnd, 2);
                        }
                    } else if (k == EntityKind::Unite) {
                        if (const auto* up = scene.uniteParams(sel)) {
                            emitAttrNumRow("resolution",   kUniteRes,    static_cast<f64>(up->resolution), 0);
                            emitAttrNumRow("smoothing",    kUniteSmooth, up->smoothing * uSc, 3);
                            emitAttrNumRow("optimize %",   kUniteOpt,    static_cast<f64>(up->optimize), 0);
                            BoxStyle fr{}; fr.dir = FlexDir::Row; fr.align = Align::Center; fr.justify = Justify::SpaceBetween; fr.heightDip = 20.0f;
                            yoga.beginBox(fr);
                            yoga.addText("fast", FontKind::Mono, 13.0f, palette::kTextDim);
                            yoga.addButton(up->fast ? "on" : "off", kActUniteFastTog, up->fast, 12.5f, 5, 1.5f);
                            yoga.endBox();
                        }
                    } else if (k == EntityKind::Boolean) {
                        if (const auto* bp = scene.booleanParams(sel)) {
                            BoxStyle br{}; br.dir = FlexDir::Row; br.align = Align::Center; br.justify = Justify::SpaceBetween; br.heightDip = 22.0f;
                            yoga.beginBox(br);
                            yoga.addText("op", FontKind::Mono, 13.0f, palette::kTextDim);
                            BoxStyle bg{}; bg.dir = FlexDir::Row; bg.gap = 2.0f; yoga.beginBox(bg);
                            yoga.addButton("subtract",  kActBoolSub, bp->op == cad::BooleanOp::Subtract,  11.5f, 4, 1.5f);
                            yoga.addButton("intersect", kActBoolInt, bp->op == cad::BooleanOp::Intersect, 11.5f, 4, 1.5f);
                            yoga.addButton("union",     kActBoolUni, bp->op == cad::BooleanOp::Union,     11.5f, 4, 1.5f);
                            yoga.endBox(); yoga.endBox();
                        }
                    } else if (k == EntityKind::Symmetry) {
                        if (const auto* sp = scene.symmetryParams(sel)) {
                            BoxStyle sr{}; sr.dir = FlexDir::Row; sr.align = Align::Center; sr.justify = Justify::SpaceBetween; sr.heightDip = 22.0f;
                            yoga.beginBox(sr);
                            yoga.addText("axis", FontKind::Mono, 13.0f, palette::kTextDim);
                            BoxStyle sg{}; sg.dir = FlexDir::Row; sg.gap = 2.0f; yoga.beginBox(sg);
                            yoga.addButton("X", kActSymToggleX, sp->axisX, 12.5f, 6, 1.5f);
                            yoga.addButton("Y", kActSymToggleY, sp->axisY, 12.5f, 6, 1.5f);
                            yoga.addButton("Z", kActSymToggleZ, sp->axisZ, 12.5f, 6, 1.5f);
                            yoga.endBox(); yoga.endBox();
                        }
                    } else if (k == EntityKind::Cloner) {
                        if (const auto* cp = scene.clonerParams(sel)) {
                            BoxStyle tr{}; tr.dir = FlexDir::Row; tr.align = Align::Center; tr.justify = Justify::SpaceBetween; tr.heightDip = 22.0f;
                            yoga.beginBox(tr);
                            yoga.addText("type", FontKind::Mono, 13.0f, palette::kTextDim);
                            BoxStyle tg{}; tg.dir = FlexDir::Row; tg.gap = 2.0f; yoga.beginBox(tg);
                            yoga.addButton("radial", kActClnModeRadial, cp->mode == ClonerMode::Radial, 12.0f, 4.5f, 1.5f);
                            yoga.addButton("matrix", kActClnModeMatrix, cp->mode == ClonerMode::Grid || cp->mode == ClonerMode::Linear, 12.0f, 4.5f, 1.5f);
                            yoga.addButton("object", kActClnModeObject, cp->mode == ClonerMode::Surface, 12.0f, 4.5f, 1.5f);
                            yoga.endBox(); yoga.endBox();

                            if (cp->mode == ClonerMode::Radial) {
                                emitAttrNumRow("count",  kClnCountX, static_cast<f64>(cp->countX), 0);
                                emitAttrNumRow("radius", kClnRadius, cp->radius * uSc, 1);
                                emitAttrNumRow("angle",  kClnAngle,  cp->endAngleDeg, 1);
                            } else if (cp->mode == ClonerMode::Surface) {
                                BoxStyle dr{}; dr.dir = FlexDir::Row; dr.align = Align::Center; dr.justify = Justify::SpaceBetween; dr.heightDip = 20.0f;
                                yoga.beginBox(dr);
                                yoga.addText("object", FontKind::Mono, 13.0f, palette::kTextDim);
                                std::string tName = "Drop object";
                                for (u32 i = 0; i < scene.count(); ++i) {
                                    if (scene.guids()[i] == cp->targetGuid) { tName = scene.names()[i]; break; }
                                }
                                BoxStyle db{}; db.dir = FlexDir::Row; db.justify = Justify::End; db.widthDip = 130.0f; db.heightDip = 18.0f; db.interactive = true;
                                refDropNode = yoga.beginBox(db, kActClnPickTarget);
                                refDropOwner = sel;
                                yoga.addText(truncStr(tName, 16), FontKind::Mono, 13.0f, palette::kTextEdit);
                                yoga.endBox(); yoga.endBox();
                                BoxStyle dsr{}; dsr.dir = FlexDir::Row; dsr.align = Align::Center; dsr.justify = Justify::SpaceBetween; dsr.heightDip = 20.0f;
                                yoga.beginBox(dsr);
                                yoga.addText("mode", FontKind::Mono, 13.0f, palette::kTextDim);
                                static constexpr const char* kSurfDistLbls[4] = {"Surface", "Vertex", "Edge", "Poisson"};
                                yoga.addButton(kSurfDistLbls[std::min<u32>(cp->surfaceDistribution, 3u)], kActClnSurfDistCyc, cp->surfaceDistribution != 0u, 12.0f, 5, 1.5f);
                                yoga.endBox();
                                emitAttrNumRow("count", kClnCountX, static_cast<f64>(cp->countX), 0);
                                if (cp->surfaceDistribution == 3u) {
                                    emitAttrNumRow("min dist", kClnPoissonRad, cp->poissonRadius * uSc, 2);
                                }
                            } else {
                                emitTripleNumRow("count",   kClnCountX, cp->countX, kClnCountY, cp->countY, kClnCountZ, cp->countZ, 0);
                                emitTripleNumRow("spacing", kClnSpaceX, cp->spacing.x * uSc, kClnSpaceY, cp->spacing.y * uSc, kClnSpaceZ, cp->spacing.z * uSc, 1);
                            }

                            // ± x y z header (exact index.html .cloner-random-head!)
                            BoxStyle rh{}; rh.dir = FlexDir::Row; rh.align = Align::Center; rh.justify = Justify::SpaceBetween; rh.heightDip = 18.0f; rh.padTop = 2.0f;
                            yoga.beginBox(rh);
                            yoga.addText("\xC2\xB1", FontKind::Mono, 13.0f, palette::kTextDim);
                            BoxStyle ah{}; ah.dir = FlexDir::Row; ah.gap = 2.0f; yoga.beginBox(ah);
                            auto axCell = [&](const char* ax, u32 col) {
                                BoxStyle c{}; c.dir = FlexDir::Row; c.justify = Justify::End; c.widthDip = 50.0f; c.padRight = 3.0f;
                                yoga.beginBox(c); yoga.addText(ax, FontKind::Mono, 13.0f, col); yoga.endBox();
                            };
                            axCell("x", palette::kAxisX); axCell("y", palette::kAxisY); axCell("z", palette::kAxisZ);
                            yoga.endBox(); yoga.endBox();

                            emitTripleNumRow("pos",   kClnRandPosX, cp->randomPos.x * uSc, kClnRandPosY, cp->randomPos.y * uSc, kClnRandPosZ, cp->randomPos.z * uSc, 1);
                            emitTripleNumRow("angle", kClnRandAngX, cp->randomAngleDeg.x, kClnRandAngY, cp->randomAngleDeg.y, kClnRandAngZ, cp->randomAngleDeg.z, 1);
                            BoxStyle ur{}; ur.dir = FlexDir::Row; ur.align = Align::Center; ur.justify = Justify::SpaceBetween; ur.heightDip = 20.0f;
                            yoga.beginBox(ur);
                            yoga.addText("uniform scale", FontKind::Mono, 13.0f, palette::kTextDim);
                            yoga.addButton(cp->uniformScale ? "on" : "off", kActClnUniformTog, cp->uniformScale, 12.5f, 5, 1.5f);
                            yoga.endBox();
                            if (cp->uniformScale) emitAttrNumRow("scale %", kClnRandSclX, cp->randomScale.x, 1);
                            else emitTripleNumRow("scale %", kClnRandSclX, cp->randomScale.x, kClnRandSclY, cp->randomScale.y, kClnRandSclZ, cp->randomScale.z, 1);
                            emitAttrNumRow("seed", kClnSeed, static_cast<f64>(cp->seed), 0);
                        }
                    } else if (k == EntityKind::Instance) {
                        if (const auto* ip = scene.instanceParams(sel)) {
                            BoxStyle r1{}; r1.dir = FlexDir::Row; r1.align = Align::Center; r1.justify = Justify::SpaceBetween; r1.heightDip = 20.0f;
                            yoga.beginBox(r1);
                            yoga.addText("object", FontKind::Mono, 13.0f, palette::kTextDim);
                            std::string sName = "Drop object";
                            for (u32 i = 0; i < scene.count(); ++i) {
                                if (scene.guids()[i] == ip->sourceGuid) { sName = scene.names()[i]; break; }
                            }
                            BoxStyle db{}; db.dir = FlexDir::Row; db.justify = Justify::End; db.widthDip = 140.0f; db.heightDip = 18.0f; db.interactive = true;
                            refDropNode = yoga.beginBox(db, kActInstancePick);
                            refDropOwner = sel;
                            yoga.addText(truncStr(sName, 17), FontKind::Mono, 13.0f, palette::kTextEdit);
                            yoga.endBox(); yoga.endBox();

                            BoxStyle r2{}; r2.dir = FlexDir::Row; r2.align = Align::Center; r2.justify = Justify::SpaceBetween; r2.heightDip = 20.0f;
                            yoga.beginBox(r2);
                            yoga.addText("file", FontKind::Mono, 13.0f, palette::kTextDim);
                            std::string fname = ip->externalFile.empty() ? "Choose file\xE2\x80\xA6" : std::filesystem::path(ip->externalFile).filename().string();
                            yoga.addButton(truncStr(fname, 16), kActBaseHost + static_cast<u32>(EditorHostEvent::LinkExternalInstanceFile), false, 12.5f, 4, 1.5f);
                            yoga.endBox();
                            if (!ip->externalFile.empty()) {
                                yoga.addButton("Reload file", kActBaseHost + static_cast<u32>(EditorHostEvent::ReloadExternalInstances), false, 12.0f, 5, 2);
                            }
                        }
                    } else if (k == EntityKind::Target) {
                        if (const auto* tp = scene.targetParams(sel)) {
                            BoxStyle r1{}; r1.dir = FlexDir::Row; r1.align = Align::Center; r1.justify = Justify::SpaceBetween; r1.heightDip = 20.0f;
                            yoga.beginBox(r1);
                            yoga.addText("object", FontKind::Mono, 13.0f, palette::kTextDim);
                            std::string tName = "Drop object";
                            for (u32 i = 0; i < scene.count(); ++i) {
                                if (scene.guids()[i] == tp->targetGuid) { tName = scene.names()[i]; break; }
                            }
                            BoxStyle db{}; db.dir = FlexDir::Row; db.justify = Justify::End; db.widthDip = 140.0f; db.heightDip = 18.0f; db.interactive = true;
                            refDropNode = yoga.beginBox(db, kActTargetPick);
                            refDropOwner = sel;
                            yoga.addText(truncStr(tName, 17), FontKind::Mono, 13.0f, palette::kTextEdit);
                            yoga.endBox(); yoga.endBox();
                        }
                    } else if (k == EntityKind::Plant) {
                        if (const auto* pp = scene.plantParams(sel)) {
                            // 2 rows x 8 SVG preset icon buttons (exact index.html .plant-presets!)
                            for (u32 rowI = 0; rowI < 2; ++rowI) {
                                BoxStyle pr{}; pr.dir = FlexDir::Row; pr.heightDip = 32.0f; pr.posLeftDip = -4.0f;
                                pr.widthDip = 256.0f; pr.flexShrink = 0.0f;
                                // Inline flow inside ac (adjust pad by putting normal row of 8 x 31dip)
                                BoxStyle prow{}; prow.dir = FlexDir::Row; prow.heightDip = 32.0f; prow.flexShrink = 0.0f;
                                yoga.beginBox(prow);
                                for (u32 colI = 0; colI < 8; ++colI) {
                                    const u32 idx = rowI * 8u + colI;
                                    const auto& btn = kPlantPresetButtons[idx];
                                    yoga.addIconButton(btn.icon, kActPlantPresetBase + static_cast<u32>(btn.preset),
                                                       pp->preset == btn.preset, 31.0f, 32.0f, 4.0f);
                                }
                                yoga.endBox();
                            }
                            emitAttrNumRow("seed",        kPlantSeed,    static_cast<f64>(pp->seed), 0);
                            emitAttrNumRow("day of year", kPlantDay,     pp->dayOfYear, 0);
                            emitAttrNumRow("growth",      kPlantGrowth,  pp->growth, 1);
                            emitAttrNumRow("density",     kPlantDensity, pp->density, 1);
                            emitAttrNumRow("Crease Angle", kMeshCreaseDeg, state.selectedCreaseDeg, 1);
                        }
                    } else if (k == EntityKind::Camera) {
                        if (const auto* cp = scene.cameraParams(sel)) {
                            // Resolution x / y
                            BoxStyle rr{}; rr.dir = FlexDir::Row; rr.align = Align::Center; rr.justify = Justify::SpaceBetween; rr.heightDip = 20.0f;
                            yoga.beginBox(rr);
                            yoga.addText("resolution", FontKind::Mono, 13.0f, palette::kTextDim);
                            BoxStyle rg{}; rg.dir = FlexDir::Row; rg.gap = 3.0f; yoga.beginBox(rg);
                            const u32 rf[2] = {kCamResX, kCamResY};
                            const f64 rv[2] = {static_cast<f64>(cp->resX), static_cast<f64>(cp->resY)};
                            for (int i = 0; i < 2; ++i) {
                                const bool ed = (editFieldId_ == rf[i]);
                                BoxStyle inp{}; inp.dir = FlexDir::Row; inp.align = Align::Center; inp.justify = Justify::End;
                                inp.widthDip = 58.0f; inp.heightDip = 18.0f; inp.padX = 3.0f; inp.radiusDip = 4.0f;
                                inp.bgColor = ed ? packRgba8(0x11, 0x11, 0x11, 255) : 0; inp.hoverBgColor = packRgba8(0x1E, 0x1E, 0x1E, 255);
                                inp.borderColor = ed ? palette::kMatCardSel : 0; inp.borderWidth = ed ? 1.0f : 0.0f;
                                inp.interactive = true; inp.blocksViewportInput = true;
                                yoga.beginBox(inp, kActNumEditBase + rf[i]);
                                yoga.addText(ed ? withCaretMarker(editBuffer_, editCaret_) : fmtCompact(rv[i], 0), FontKind::Mono, 13.0f, palette::kTextEdit);
                                yoga.endBox();
                            }
                            yoga.endBox(); yoga.endBox();

                            emitAttrNumRow("samples", kCamSamples, static_cast<f64>(cp->samples), 0);
                            emitAttrNumRow("fov",     kCamFov,     cp->fovDeg, 1);

                            BoxStyle r2{}; r2.dir = FlexDir::Row; r2.align = Align::Center; r2.justify = Justify::SpaceBetween; r2.heightDip = 22.0f;
                            yoga.beginBox(r2);
                            yoga.addText("renderer", FontKind::Mono, 13.0f, palette::kTextDim);
                            BoxStyle bg{}; bg.dir = FlexDir::Row; bg.gap = 2.0f; yoga.beginBox(bg);
                            yoga.addButton("Path tracer", kActCamRendererPT, cp->usePathTracer,  11.5f, 4, 1.5f);
                            yoga.addButton("Viewport",    kActCamRendererVP, !cp->usePathTracer, 11.5f, 4, 1.5f);
                            yoga.endBox(); yoga.endBox();

                            BoxStyle r3{}; r3.dir = FlexDir::Row; r3.align = Align::Center; r3.justify = Justify::SpaceBetween; r3.heightDip = 20.0f;
                            yoga.beginBox(r3);
                            yoga.addText("realtime", FontKind::Mono, 13.0f, palette::kTextDim);
                            BoxStyle rtg{}; rtg.dir = FlexDir::Row; rtg.gap = 2.0f; yoga.beginBox(rtg);
                            yoga.addButton(cp->realtime ? "on" : "off", kActCamRealtimeTog, cp->realtime, 11.5f, 4, 1.5f);
                            yoga.addButton("nav", kActCamNavRtTog, cp->realtimeDuringNav, 11.5f, 4, 1.5f);
                            yoga.endBox(); yoga.endBox();

                            BoxStyle r4{}; r4.dir = FlexDir::Row; r4.align = Align::Center; r4.justify = Justify::SpaceBetween; r4.heightDip = 22.0f;
                            yoga.beginBox(r4);
                            yoga.addText("environment", FontKind::Mono, 13.0f, palette::kTextDim);
                            BoxStyle eg{}; eg.dir = FlexDir::Row; eg.gap = 2.0f; yoga.beginBox(eg);
                            yoga.addButton("off",     kActCamEnvOff,     state.envMode == 1, 11.5f, 4, 1.5f);
                            yoga.addButton("default", kActCamEnvDefault, state.envMode == 0, 11.5f, 4, 1.5f);
                            yoga.addButton("image",   kActCamEnvImage,   state.envMode == 2, 11.5f, 4, 1.5f);
                            yoga.endBox(); yoga.endBox();

                            BoxStyle r5{}; r5.dir = FlexDir::Row; r5.align = Align::Center; r5.justify = Justify::SpaceBetween; r5.heightDip = 22.0f;
                            yoga.beginBox(r5);
                            yoga.addText("render", FontKind::Mono, 13.0f, palette::kTextDim);
                            BoxStyle rg2{}; rg2.dir = FlexDir::Row; rg2.gap = 2.0f; yoga.beginBox(rg2);
                            yoga.addButton("view",  kActBaseHost + static_cast<u32>(EditorHostEvent::CameraToggleLookThrough), state.lookThroughCamera, 11.5f, 4, 1.5f);
                            yoga.addButton("image", kActBaseHost + static_cast<u32>(EditorHostEvent::CameraRenderPng), false, 11.5f, 4, 1.5f);
                            yoga.addButton("video", kActBaseHost + static_cast<u32>(EditorHostEvent::CameraRenderVideo), false, 11.5f, 4, 1.5f);
                            yoga.endBox(); yoga.endBox();
                        }
                    } else if (k == EntityKind::Light) {
                        if (const auto* lp = scene.lightParams(sel)) {
                            BoxStyle kr{}; kr.dir = FlexDir::Row; kr.align = Align::Center; kr.justify = Justify::SpaceBetween; kr.heightDip = 20.0f;
                            yoga.beginBox(kr);
                            yoga.addText("type", FontKind::Mono, 13.0f, palette::kTextDim);
                            yoga.addButton(lp->kind == LightKind::Directional ? "Infinite" : "Point", kActLightKindCycle, false, 12.5f, 5, 1.5f);
                            yoga.endBox();
                            emitAttrNumRow("intensity",    kLightInt, lp->intensity, 2);
                            emitAttrNumRow("angular size", kLightRad, lp->radius, 2);
                            emitTripleNumRow("color", kLightColR, lp->color.x, kLightColG, lp->color.y, kLightColB, lp->color.z, 2);
                            BoxStyle hr{}; hr.dir = FlexDir::Row; hr.align = Align::Center; hr.justify = Justify::SpaceBetween; hr.heightDip = 20.0f;
                            yoga.beginBox(hr);
                            yoga.addText("helper", FontKind::Mono, 13.0f, palette::kTextDim);
                            yoga.addButton(lp->showHelper ? "on" : "off", kActLightHelperTog, lp->showHelper, 12.0f, 5, 1.5f);
                            yoga.endBox();
                        }
                    } else if (k == EntityKind::StockAsset) {
                        if (const auto* sap = scene.stockAssetParams(sel)) {
                            if (sap->kind == "car") {
                                static constexpr const char* kCarPresets[10] = {
                                    "red", "gold", "blue", "silver", "graphite",
                                    "green", "white", "violet", "beige", "black"
                                };
                                yoga.addText("color preset", FontKind::Mono, 13.0f, palette::kTextDim);
                                BoxStyle cg{}; cg.dir = FlexDir::Row; cg.wrap = true; cg.gap = 3.0f; cg.padTop = 2.0f; cg.padBottom = 4.0f;
                                yoga.beginBox(cg);
                                for (u32 ci = 0; ci < 10u; ++ci) {
                                    yoga.addButton(kCarPresets[ci], kActStockCarPresetBase + ci,
                                                   sap->preset == kCarPresets[ci], 11.5f, 4.5f, 1.5f);
                                }
                                yoga.endBox();
                            } else if (sap->kind == "human") {
                                BoxStyle r1{}; r1.dir = FlexDir::Row; r1.align = Align::Center; r1.justify = Justify::SpaceBetween; r1.heightDip = 22.0f;
                                yoga.beginBox(r1);
                                yoga.addText("type", FontKind::Mono, 13.0f, palette::kTextDim);
                                BoxStyle g1{}; g1.dir = FlexDir::Row; g1.gap = 2.0f; yoga.beginBox(g1);
                                yoga.addButton("man",   kActStockHumanMan,   sap->preset == "man",   12.0f, 5, 1.5f);
                                yoga.addButton("woman", kActStockHumanWoman, sap->preset != "man",   12.0f, 5, 1.5f);
                                yoga.endBox(); yoga.endBox();

                                BoxStyle r2{}; r2.dir = FlexDir::Row; r2.align = Align::Center; r2.justify = Justify::SpaceBetween; r2.heightDip = 22.0f;
                                yoga.beginBox(r2);
                                yoga.addText("pose", FontKind::Mono, 13.0f, palette::kTextDim);
                                BoxStyle g2{}; g2.dir = FlexDir::Row; g2.gap = 2.0f; yoga.beginBox(g2);
                                yoga.addButton("stand", kActStockHumanStand, sap->pose == "stand", 12.0f, 4.5f, 1.5f);
                                yoga.addButton("sit",   kActStockHumanSit,   sap->pose == "sit",   12.0f, 4.5f, 1.5f);
                                yoga.addButton("walk",  kActStockHumanWalk,  sap->pose == "walk",  12.0f, 4.5f, 1.5f);
                                yoga.endBox(); yoga.endBox();
                            }
                        }
                        emitAttrNumRow("Crease Angle", kMeshCreaseDeg, state.selectedCreaseDeg, 1);
                    }
                }
                yoga.endBox();
            }

            // -----------------------------------------------------------------
            // TAB 1: Objects Library (#objectsPanel — exact 8-column 32x32 grid!)
            // -----------------------------------------------------------------
            else if (activeTab_ == PanelTab::Objects) {
                BoxStyle grid{};
                grid.dir  = FlexDir::Row;
                grid.wrap = true;
                yoga.beginBox(grid);
                struct LibItem { bool empty; IconId icon; EditorHostEvent ev; };
                // Exact order from index.html line 21214:
                // ['square','circle','polyhedron','text','helix','gear','pulley',null,
                //  'cube','cylinder','tube','sphere','capsule','nut','washer','bolt',
                //  'human','car','tree']
                constexpr std::array<LibItem, 19> kLib = {{
                    {false, IconId::ObjSquare,  EditorHostEvent::CreateSplineSquare},
                    {false, IconId::ObjCircle,  EditorHostEvent::CreateSplineCircle},
                    {false, IconId::ObjPoly,    EditorHostEvent::CreatePolyhedron},
                    {false, IconId::ObjText,    EditorHostEvent::CreateTextSpline},
                    {false, IconId::ObjHelix,   EditorHostEvent::CreateSplineHelix},
                    {false, IconId::ObjGear,    EditorHostEvent::CreateGear},
                    {false, IconId::ObjPulley,  EditorHostEvent::CreatePulley},
                    {true,  IconId::ObjSquare,  EditorHostEvent::None},
                    {false, IconId::ObjCube,    EditorHostEvent::CreateCube},
                    {false, IconId::ObjCyl,     EditorHostEvent::CreateCylinder},
                    {false, IconId::ObjTube,    EditorHostEvent::CreateTube},
                    {false, IconId::ObjSphere,  EditorHostEvent::CreateSphere},
                    {false, IconId::ObjCapsule, EditorHostEvent::CreateCapsule},
                    {false, IconId::ObjNut,     EditorHostEvent::CreateNut},
                    {false, IconId::ObjWasher,  EditorHostEvent::CreateWasher},
                    {false, IconId::ObjBolt,    EditorHostEvent::CreateBolt},
                    {false, IconId::Human,      EditorHostEvent::CreateStockHuman},
                    {false, IconId::Car,        EditorHostEvent::CreateStockCar},
                    {false, IconId::Tree,       EditorHostEvent::CreatePlant},
                }};
                for (const auto& it : kLib) {
                    if (it.empty) {
                        BoxStyle sp{}; sp.widthDip = 32.0f; sp.heightDip = 32.0f; sp.flexShrink = 0.0f;
                        yoga.beginBox(sp); yoga.endBox();
                    } else {
                        BoxStyle b{};
                        b.widthDip = 32.0f; b.heightDip = 32.0f; b.flexShrink = 0.0f;
                        b.hoverBgColor = packRgba8(0x3A, 0x3A, 0x3A, 255);
                        b.interactive = true; b.blocksViewportInput = true;
                        b.hasIcon = true; b.icon = it.icon;
                        yoga.beginBox(b, kActBaseHost + static_cast<u32>(it.ev));
                        yoga.endBox();
                    }
                }
                yoga.endBox();
            }

            // -----------------------------------------------------------------
            // TAB 2: Material Editor (#matEditorPanel — exact HTML layout!)
            // -----------------------------------------------------------------
            else if (activeTab_ == PanelTab::MatEditor && !scene.materials().empty()) {
                const MaterialRecord& mat = scene.materials()[activeMaterial_];
                BoxStyle me{};
                me.dir  = FlexDir::Column;
                me.padX = 4.0f;
                me.padY = 3.0f;
                yoga.beginBox(me);

                // Top section: 53x53 sphere preview + 27x22 color tex btn | H/S/L bars + numeric inputs
                {
                    BoxStyle top{};
                    top.dir        = FlexDir::Row;
                    top.align      = Align::Start;
                    top.gap        = 8.0f;
                    top.heightDip  = 54.0f;
                    top.flexShrink = 0.0f;
                    yoga.beginBox(top);

                    // Left 53x53 preview sphere container
                    {
                        BoxStyle pv{};
                        pv.widthDip            = 53.0f;
                        pv.heightDip           = 53.0f;
                        pv.radiusDip           = 26.5f;
                        pv.flexShrink          = 0.0f;
                        pv.hasChecker          = true;
                        pv.bgColor             = packRgba8(0x24, 0x24, 0x24, 255);
                        pv.checkerBColor       = packRgba8(0x1E, 0x1E, 0x1E, 255);
                        pv.checkerCellDip      = 8.0f;
                        pv.interactive         = true;
                        pv.blocksViewportInput = true;
                        matPreviewNode = yoga.beginBox(pv, kActMatPreviewDrag);

                        // Bottom-right 27x22 Load Color Texture button
                        const u32 colAsset = mat.mapAssets[kMapColor];
                        const u32 colSrv   = (colAsset != kInvalidU32) ? matSys.textureSrvForAsset(scene, colAsset) : kInvalidU32;
                        BoxStyle tb{};
                        tb.posRightDip         = 0.0f;
                        tb.posBottomDip        = 0.0f;
                        tb.widthDip            = 27.0f;
                        tb.heightDip           = 22.0f;
                        tb.bgColor             = packRgba8(0x29, 0x29, 0x29, 255);
                        tb.hoverBgColor        = packRgba8(0x3A, 0x3A, 0x3A, 255);
                        tb.borderColor         = packRgba8(0x08, 0x08, 0x08, 255);
                        tb.borderWidth         = 1.0f;
                        tb.textureSrv          = colSrv;
                        tb.hasIcon             = (colSrv == kInvalidU32);
                        tb.icon                = IconId::TexLoad;
                        tb.interactive         = true;
                        tb.blocksViewportInput = true;
                        matTexSlotNodes[kMapColor] = yoga.beginBox(tb, kActMatSlotBase + kMapColor);
                        yoga.endBox();

                        yoga.endBox();
                    }

                    // Right H/S/L rows (3 rows x 16dip + 3dip gap = 54dip)
                    {
                        BoxStyle rhs{};
                        rhs.dir      = FlexDir::Column;
                        rhs.flexGrow = 1.0f;
                        rhs.gap      = 3.0f;
                        yoga.beginBox(rhs);

                        constexpr const char* kHslLabs[3] = {"H", "S", "L"};
                        const u32 hslFids[3] = {kMatHue, kMatSat, kMatLit};
                        const f64 hslVals[3] = {mat.h, mat.s, mat.l};
                        for (int i = 0; i < 3; ++i) {
                            BoxStyle r{};
                            r.dir       = FlexDir::Row;
                            r.align     = Align::Center;
                            r.heightDip = 16.0f;
                            r.gap       = 4.0f;
                            yoga.beginBox(r);

                            BoxStyle lb{}; lb.widthDip = 12.0f; lb.heightDip = 16.0f; lb.interactive = true;
                            yoga.beginBox(lb, kActNumScrubBase + hslFids[i]);
                            yoga.addText(kHslLabs[i], FontKind::Mono, 13.0f, palette::kTextDim);
                            yoga.endBox();

                            BoxStyle bar{};
                            bar.flexGrow    = 1.0f;
                            bar.heightDip   = 16.0f;
                            bar.radiusDip   = 3.0f;
                            bar.interactive = true;
                            bar.blocksViewportInput = true;
                            hslBarNodes[static_cast<size_t>(i)] = yoga.beginBox(bar, kActHslBarBase + static_cast<u32>(i));
                            yoga.endBox();

                            const bool ed = (editFieldId_ == hslFids[i]);
                            BoxStyle inp{};
                            inp.dir         = FlexDir::Row;
                            inp.align       = Align::Center;
                            inp.justify     = Justify::End;
                            inp.widthDip    = 50.0f;
                            inp.heightDip   = 16.0f;
                            inp.padX        = 3.0f;
                            inp.radiusDip   = 4.0f;
                            inp.bgColor     = ed ? packRgba8(0x11, 0x11, 0x11, 255) : 0;
                            inp.hoverBgColor = packRgba8(0x1E, 0x1E, 0x1E, 255);
                            inp.borderColor = ed ? palette::kMatCardSel : 0;
                            inp.borderWidth = ed ? 1.0f : 0.0f;
                            inp.interactive = true;
                            inp.blocksViewportInput = true;
                            yoga.beginBox(inp, kActNumEditBase + hslFids[i]);
                            yoga.addText(ed ? withCaretMarker(editBuffer_, editCaret_) : fmtCompact(hslVals[i], 1),
                                         FontKind::Mono, 13.0f, ed ? packRgba8(255, 255, 255, 255) : palette::kTextEdit);
                            yoga.endBox();

                            yoga.endBox();
                        }
                        yoga.endBox();
                    }
                    yoga.endBox(); // top
                }

                // #matName row (18dip, double-click to rename, Default protected)
                {
                    const bool renMat = (textEditMode_ == TextEditMode::RenameMaterial);
                    BoxStyle mn{};
                    mn.dir        = FlexDir::Row;
                    mn.align      = Align::Center;
                    mn.heightDip  = 18.0f;
                    mn.padX       = 3.0f;
                    mn.bgColor    = renMat ? packRgba8(0x11, 0x11, 0x11, 255) : 0;
                    mn.borderColor = renMat ? palette::kMatCardSel : 0;
                    mn.borderWidth = renMat ? 1.0f : 0.0f;
                    mn.interactive = true;
                    mn.blocksViewportInput = true;
                    yoga.beginBox(mn, kActMatRename);
                    yoga.addText(renMat ? (textEditBuffer_ + "_") : mat.name,
                                 FontKind::Mono, 13.0f, renMat ? packRgba8(255, 255, 255, 255) : palette::kTextDim);
                    yoga.endBox();
                }

                // Bottom section: top 3 rows share width with right-aligned 105x48 7x3 PAL color grid!
                {
                    BoxStyle topP{};
                    topP.dir        = FlexDir::Row;
                    topP.justify    = Justify::SpaceBetween;
                    topP.align      = Align::Start;
                    topP.padTop     = 2.0f;
                    topP.flexShrink = 0.0f;
                    yoga.beginBox(topP);

                    // Left 3 rows (Emissive, Roughness, Metalness)
                    BoxStyle lp3{};
                    lp3.dir      = FlexDir::Column;
                    lp3.flexGrow = 1.0f;
                    lp3.gap      = 2.0f;
                    yoga.beginBox(lp3);

                    auto emitMatParamRow = [&](u32 mapSlot, const char* label, u32 fieldId, f64 val, int dec, bool wide, bool showNormalY = false) {
                        BoxStyle r{};
                        r.dir        = FlexDir::Row;
                        r.align      = Align::Center;
                        r.heightDip  = 16.0f;
                        r.gap        = 2.0f;
                        r.flexShrink = 0.0f;
                        yoga.beginBox(r);

                        if (mapSlot != kInvalidU32) {
                            const u32 aIdx = mat.mapAssets[mapSlot];
                            const u32 srv  = (aIdx != kInvalidU32) ? matSys.textureSrvForAsset(scene, aIdx) : kInvalidU32;
                            BoxStyle tb{};
                            tb.widthDip     = 18.0f;
                            tb.heightDip    = 16.0f;
                            tb.flexShrink   = 0.0f;
                            tb.bgColor      = packRgba8(0x29, 0x29, 0x29, 255);
                            tb.hoverBgColor = packRgba8(0x3A, 0x3A, 0x3A, 255);
                            tb.borderColor  = (srv != kInvalidU32) ? packRgba8(0x44, 0x44, 0x44, 255) : 0;
                            tb.borderWidth  = (srv != kInvalidU32) ? 1.0f : 0.0f;
                            tb.textureSrv   = srv;
                            tb.hasIcon      = (srv == kInvalidU32);
                            tb.icon         = IconId::TexLoadSmall;
                            tb.interactive  = true;
                            tb.blocksViewportInput = true;
                            matTexSlotNodes[mapSlot] = yoga.beginBox(tb, kActMatSlotBase + mapSlot);
                            yoga.endBox();
                        }

                        BoxStyle lb{};
                        lb.dir        = FlexDir::Row;
                        lb.align      = Align::Center;
                        lb.flexGrow   = 1.0f;
                        lb.heightDip  = 16.0f;
                        lb.gap        = 4.0f;
                        lb.interactive = true;
                        yoga.beginBox(lb, kActNumScrubBase + fieldId);
                        yoga.addText(label, FontKind::Mono, 13.0f, palette::kTextDim);
                        if (showNormalY) {
                            BoxStyle ny{};
                            ny.dir = FlexDir::Row; ny.align = Align::Center; ny.justify = Justify::Center;
                            ny.widthDip = 22.0f; ny.heightDip = 16.0f;
                            ny.bgColor = packRgba8(0x29, 0x29, 0x29, 255);
                            ny.hoverBgColor = packRgba8(0x3A, 0x3A, 0x3A, 255);
                            ny.interactive = true;
                            yoga.beginBox(ny, kActMatNormalY);
                            yoga.addText(mat.normalY < 0.0 ? "-Y" : "+Y", FontKind::Mono, 12.0f, palette::kTextDim);
                            yoga.endBox();
                        }
                        yoga.endBox();

                        const bool ed = (editFieldId_ == fieldId);
                        BoxStyle inp{};
                        inp.dir         = FlexDir::Row;
                        inp.align       = Align::Center;
                        inp.justify     = Justify::End;
                        inp.widthDip    = wide ? 56.0f : 44.0f;
                        inp.heightDip   = 16.0f;
                        inp.padX        = 2.0f;
                        inp.radiusDip   = 3.0f;
                        inp.bgColor     = ed ? packRgba8(0x11, 0x11, 0x11, 255) : 0;
                        inp.hoverBgColor = packRgba8(0x1E, 0x1E, 0x1E, 255);
                        inp.borderColor = ed ? palette::kMatCardSel : 0;
                        inp.borderWidth = ed ? 1.0f : 0.0f;
                        inp.interactive = true;
                        inp.blocksViewportInput = true;
                        yoga.beginBox(inp, kActNumEditBase + fieldId);
                        yoga.addText(ed ? withCaretMarker(editBuffer_, editCaret_) : fmtCompact(val, dec),
                                     FontKind::Mono, 13.0f, ed ? packRgba8(255, 255, 255, 255) : palette::kTextEdit);
                        yoga.endBox();

                        yoga.endBox();
                    };

                    emitMatParamRow(kMapEmission, "Emissive",  kMatEmm,   mat.emm,   1, false);
                    emitMatParamRow(kMapRough,    "Roughness", kMatRough, mat.rough, 1, false);
                    emitMatParamRow(kMapMetal,    "Metalness", kMatMetal, mat.metal, 1, false);
                    yoga.endBox();

                    // Right 7x3 PAL quick color swatch grid (105 x 48 dip!)
                    BoxStyle palBox{};
                    palBox.dir        = FlexDir::Row;
                    palBox.wrap       = true;
                    palBox.widthDip   = 105.0f;
                    palBox.heightDip  = 48.0f;
                    palBox.flexShrink = 0.0f;
                    yoga.beginBox(palBox);
                    for (u32 pi = 0; pi < 21; ++pi) {
                        const auto& ph = kMaterialPaletteHsl[pi];
                        const Vec3f rgb = MaterialRecord::hslToSrgb(ph.h, ph.s, ph.l);
                        BoxStyle sw{};
                        sw.widthDip     = 15.0f;
                        sw.heightDip    = 16.0f;
                        sw.flexShrink   = 0.0f;
                        sw.bgColor      = packRgba8Float(rgb.x, rgb.y, rgb.z, 1.0f);
                        sw.hoverBgColor = sw.bgColor;
                        sw.interactive  = true;
                        sw.blocksViewportInput = true;
                        yoga.beginBox(sw, kActMatPalBase + pi);
                        yoga.endBox();
                    }
                    yoga.endBox();

                    yoga.endBox(); // topP

                    // Remaining Material Editor rows (full width, compact gap 2dip)
                    BoxStyle restP{};
                    restP.dir    = FlexDir::Column;
                    restP.padTop = 2.0f;
                    restP.gap    = 2.0f;
                    yoga.beginBox(restP);
                    emitMatParamRow(kMapOpacity,    "Transparency", kMatOpac,     mat.opac,        1, true);
                    emitMatParamRow(kMapMetalRough, "MetalRough",   kMatRough,    mat.rough,       1, true);
                    {
                        BoxStyle amRow{};
                        amRow.dir = FlexDir::Row; amRow.align = Align::Center; amRow.justify = Justify::SpaceBetween; amRow.heightDip = 18.0f;
                        yoga.beginBox(amRow);
                        yoga.addText("Alpha mode", FontKind::Mono, 13.0f, palette::kTextDim);
                        static constexpr const char* kAlphaLabels[4] = {"Auto", "Opaque", "Cutout", "Blend"};
                        yoga.addButton(kAlphaLabels[std::min(mat.alphaMode, 3u)], kActMatAlphaModeCycle, mat.alphaMode != 0u, 11.5f, 5, 1.0f);
                        yoga.endBox();
                    }
                    emitMatParamRow(kInvalidU32,    "Alpha cutoff", kMatAlphaCut, mat.alphaCutoff, 0, true);
                    emitMatParamRow(kMapNormal,     "Normal",       kMatBump,     mat.bump,        0, true, true);
                    emitMatParamRow(kInvalidU32,    "Height bump",  kMatHtBump,   mat.heightBump,  0, true);
                    emitMatParamRow(kMapAo,         "AO",           kMatAoStr,    mat.aoStrength,  0, true);
                    emitMatParamRow(kInvalidU32,    "IOR",          kMatIor,      mat.ior,         3, true);
                    emitMatParamRow(kInvalidU32,    "SSS",          kMatSss,      mat.sss,         1, true);
                    emitMatParamRow(kInvalidU32,    "SSS radius",   kMatSssRad,   mat.sssRadius,   2, true);
                    yoga.endBox();
                }

                yoga.endBox();
            }

            // -----------------------------------------------------------------
            // TAB 3: Materials Shelf (#materialsPanel — checkered, 59x78 cards!)
            // -----------------------------------------------------------------
            else if (activeTab_ == PanelTab::Materials) {
                BoxStyle ml{};
                ml.dir  = FlexDir::Row;
                ml.wrap = true;
                ml.padX = 2.0f;
                ml.padY = 2.0f;
                yoga.beginBox(ml);

                const auto& mats = scene.materials();
                for (u32 mi = 0; mi < static_cast<u32>(mats.size()); ++mi) {
                    // Matches index.html frameMaterialInLibrary: hide immutable Default if other materials exist,
                    // or show all materials if only Default exists (so the user always sees it!).
                    if (mi == 0 && mats[0].name == "Default" && mats.size() > 1) continue;
                    const bool selM = (mi == activeMaterial_);
                    BoxStyle card{};
                    card.dir                 = FlexDir::Column;
                    card.align               = Align::Center;
                    card.widthDip            = 61.0f;
                    card.heightDip           = 78.0f;
                    card.padY                = 3.0f;
                    card.radiusDip           = 5.0f;
                    card.flexShrink          = 0.0f;
                    card.bgColor             = 0;
                    card.hoverBgColor        = packRgba8(0x33, 0x33, 0x33, 255);
                    card.borderColor         = selM ? palette::kMatCardSel : 0;
                    card.borderWidth         = selM ? 1.0f : 0.0f;
                    card.interactive         = true;
                    card.blocksViewportInput = true;
                    yoga.beginBox(card, kActMatCardBase + mi);

                    BoxStyle sph{};
                    sph.widthDip   = 50.0f;
                    sph.heightDip  = 50.0f;
                    sph.flexShrink = 0.0f;
                    const u32 sNode = yoga.beginBox(sph);
                    matCardSphereNodes.emplace_back(mi, sNode);
                    yoga.endBox();

                    BoxStyle nm{};
                    nm.dir = FlexDir::Row; nm.justify = Justify::Center; nm.padTop = 3.0f; nm.clipChildren = true; nm.widthDip = 56.0f;
                    yoga.beginBox(nm);
                    yoga.addText(truncStr(mats[mi].name, 7), FontKind::Mono, 12.5f, palette::kTextDim);
                    yoga.endBox();

                    yoga.endBox();
                }
                yoga.endBox();
            }

            // -----------------------------------------------------------------
            // TAB 4: Textures Library (#texturesPanel — 4 x 64x64 grid!)
            // -----------------------------------------------------------------
            else if (activeTab_ == PanelTab::Textures) {
                BoxStyle tBar{};
                tBar.dir = FlexDir::Row; tBar.align = Align::Center; tBar.justify = Justify::SpaceBetween;
                tBar.padX = 4.0f; tBar.padY = 3.0f; tBar.gap = 4.0f;
                yoga.beginBox(tBar);
                yoga.addButton("Import image…", kActBaseHost + static_cast<u32>(EditorHostEvent::ImportCustomTexture), false, 11.5f, 5, 1.5f);
                yoga.addButton("Prune",         kActTexPruneUnused, false, 11.5f, 5, 1.5f);
                yoga.endBox();

                BoxStyle tg{};
                tg.dir  = FlexDir::Row;
                tg.wrap = true;
                yoga.beginBox(tg);

                u32 cardIdx = 0;
                // 1. Scene texture assets
                for (u32 ai = 0; ai < static_cast<u32>(scene.textureAssets().size()); ++ai) {
                    const u32 srv = matSys.textureSrvForAsset(scene, ai);
                    if (srv == kInvalidU32) continue;
                    BoxStyle tc{};
                    tc.widthDip            = 64.0f;
                    tc.heightDip           = 64.0f;
                    tc.flexShrink          = 0.0f;
                    tc.textureSrv          = srv;
                    tc.interactive         = true;
                    tc.blocksViewportInput = true;
                    yoga.beginBox(tc, kActTexCardBase + cardIdx);
                    yoga.endBox();
                    sceneTexAssetIndices.push_back(ai);
                    ++cardIdx;
                }
                // 2. All 32 built-in textures from textures/tex-01..32.*.webp (lazily loaded via WIC!)
                if (!state.texturesRootDir.empty()) {
                    for (const char* fname : kBuiltinTextureFiles) {
                        const std::filesystem::path fullPath = state.texturesRootDir / fname;
                        const u32 srv = matSys.ensureStandaloneTextureSrv(fullPath);
                        BoxStyle tc{};
                        tc.widthDip            = 64.0f;
                        tc.heightDip           = 64.0f;
                        tc.flexShrink          = 0.0f;
                        tc.textureSrv          = srv;
                        tc.bgColor             = packRgba8(0x20, 0x20, 0x20, 255);
                        tc.hoverBgColor        = packRgba8(0x30, 0x30, 0x30, 255);
                        tc.interactive         = true;
                        tc.blocksViewportInput = true;
                        const u32 tn = yoga.beginBox(tc, kActTexCardBase + cardIdx);
                        texLibNodes.emplace_back(fullPath, tn);
                        yoga.endBox();
                        ++cardIdx;
                    }
                }
                yoga.endBox();
            }

            // -----------------------------------------------------------------
            // TAB 5: Plugins / Native Modeling Tools (#pluginsPanel)
            // -----------------------------------------------------------------
            else if (activeTab_ == PanelTab::Plugins) {
                BoxStyle pg{};
                pg.dir  = FlexDir::Column;
                pg.padX = 4.0f;
                pg.padY = 4.0f;
                pg.gap  = 4.0f;
                yoga.beginBox(pg);

                yoga.addText("Modeling & CAD Tools", FontKind::Mono, 12.5f, palette::kTextDim);
                BoxStyle g1{}; g1.dir = FlexDir::Row; g1.wrap = true; g1.gap = 3.0f;
                yoga.beginBox(g1);
                yoga.addButton("Retopo QEM",  kActBaseHost + static_cast<u32>(EditorHostEvent::MeshRetopoQem), false, 12.0f, 5, 2.5f);
                yoga.addButton("Remesh",      kActBaseHost + static_cast<u32>(EditorHostEvent::MeshIsotropicRemesh), false, 12.0f, 5, 2.5f);
                yoga.addButton("Subdivide",   kActBaseHost + static_cast<u32>(EditorHostEvent::MeshSubdivide), false, 12.0f, 5, 2.5f);
                yoga.addButton("Smooth",      kActBaseHost + static_cast<u32>(EditorHostEvent::MeshTaubinSmooth), false, 12.0f, 5, 2.5f);
                yoga.addButton("Slice",       kActBaseHost + static_cast<u32>(EditorHostEvent::MeshSlicePlane), false, 12.0f, 5, 2.5f);
                yoga.addButton("To Patch",    kActBaseHost + static_cast<u32>(EditorHostEvent::ConvertToSplinePatch), false, 12.0f, 5, 2.5f);
                yoga.addButton("Connect (C)", kActBaseHost + static_cast<u32>(EditorHostEvent::ConnectOrMakeEditable), false, 12.0f, 5, 2.5f);
                yoga.addButton("File Inst",   kActBaseHost + static_cast<u32>(EditorHostEvent::CreateFileInstance), false, 12.0f, 5, 2.5f);
                yoga.addButton("Morph Tag",   kActBaseHost + static_cast<u32>(EditorHostEvent::MorphAddTag), false, 12.0f, 5, 2.5f);
                yoga.addButton("Physics Tag", kActMenuAddPhys, false, 12.0f, 5, 2.5f);
                yoga.endBox();

                if (pluginHost_ && !pluginHost_->all().empty()) {
                    yoga.addText("Installed Plugins", FontKind::Mono, 12.5f, palette::kTextDim);
                    u32 cmdSlot = 0;
                    const auto& plgs = pluginHost_->all();
                    for (u32 pi = 0; pi < plgs.size() && pi < 32u; ++pi) {
                        const auto& pm = plgs[pi];
                        BoxStyle prow{}; prow.dir = FlexDir::Row; prow.gap = 3.0f; prow.align = Align::Center;
                        yoga.beginBox(prow);
                        yoga.addButton(pm.enabled ? "ON" : "OFF", kActPluginToggleBase + pi, pm.enabled, 11.0f, 4, 2.0f);
                        yoga.addText(pm.name + " v" + pm.version, FontKind::Mono, 11.5f, pm.enabled ? palette::kTextEdit : palette::kTextDim);
                        yoga.endBox();
                        if (pm.enabled && !pm.commands.empty()) {
                            BoxStyle crow{}; crow.dir = FlexDir::Row; crow.wrap = true; crow.gap = 3.0f;
                            yoga.beginBox(crow);
                            for (const auto& pc : pm.commands) {
                                if (cmdSlot >= 128u) break;
                                yoga.addButton(pc.name, kActPluginCmdBase + cmdSlot, false, 11.0f, 4, 2.0f);
                                ++cmdSlot;
                            }
                            yoga.endBox();
                        } else {
                            cmdSlot += static_cast<u32>(pm.commands.size());
                        }
                    }
                }

                yoga.endBox();
            }

            // -----------------------------------------------------------------
            // TAB 6: Shaders (#shadersPanel — Frame standard 32x32 drag-and-drop icons only!)
            // -----------------------------------------------------------------
            else if (activeTab_ == PanelTab::Shaders) {
                BoxStyle sg{};
                sg.dir  = FlexDir::Row;
                sg.wrap = true;
                sg.padX = 2.0f;
                sg.padY = 2.0f;
                yoga.beginBox(sg);

                BoxStyle ci{};
                ci.widthDip            = 32.0f;
                ci.heightDip           = 32.0f;
                ci.hoverBgColor        = packRgba8(0x3A, 0x3A, 0x3A, 255);
                ci.interactive         = true;
                ci.blocksViewportInput = true;
                ci.hasIcon             = true;
                ci.icon                = IconId::CurvatureShader;
                yoga.beginBox(ci, kActShaderCurv);
                yoga.endBox();

                BoxStyle qi = ci;
                qi.icon     = IconId::QuadPatchShader;
                yoga.beginBox(qi, kActShaderQuadPatch);
                yoga.endBox();

                yoga.endBox();
            }

            yoga.endBox(); // #panels
        }

        // === 4.5 #modelbar (8 x 32x32 icons matching index.html!) ===
        {
            BoxStyle mb{};
            mb.dir        = FlexDir::Row;
            mb.heightDip  = 32.0f;
            mb.flexShrink = 0.0f;
            yoga.beginBox(mb);
            yoga.addIconButton(IconId::Instance, kActBaseHost + static_cast<u32>(EditorHostEvent::CreateInstance), false, 32, 32, 6);
            yoga.addIconButton(IconId::Boolean,  kActBaseHost + static_cast<u32>(EditorHostEvent::CreateBoolean),  false, 32, 32, 6);
            yoga.addIconButton(IconId::Unite,    kActBaseHost + static_cast<u32>(EditorHostEvent::CreateUnite),    false, 32, 32, 6);
            yoga.addIconButton(IconId::Symmetry, kActBaseHost + static_cast<u32>(EditorHostEvent::CreateSymmetry), false, 32, 32, 6);
            yoga.addIconButton(IconId::Cloner,   kActBaseHost + static_cast<u32>(EditorHostEvent::CreateCloner),   false, 32, 32, 6);
            camBtnNode = yoga.addIconButton(IconId::Camera, kActCamBtn, false, 32, 32, 6, 1.0f, true, true); // corner triangle -> Target!
            yoga.addIconButton(IconId::Light,    kActBaseHost + static_cast<u32>(EditorHostEvent::CreateLight),    false, 32, 32, 6);
            yoga.addIconButton(IconId::Solo,     kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleIsolate),  state.isolated, 32, 32, 6);
            yoga.endBox();
        }

        // === 4.6 #modelbar2 (8 x 32x32 icons matching index.html!) ===
        {
            BoxStyle mb2{};
            mb2.dir        = FlexDir::Row;
            mb2.heightDip  = 32.0f;
            mb2.flexShrink = 0.0f;
            yoga.beginBox(mb2);
            const bool isVtx = (state.editMode == mesh_edit::EditMode::Vertex);
            const bool isEdg = (state.editMode == mesh_edit::EditMode::Edge);
            const bool isPol = (state.editMode == mesh_edit::EditMode::Polygon);
            yoga.addIconButton(IconId::ModeVertex, kActBaseHost + static_cast<u32>(isVtx ? EditorHostEvent::SetEditModeObject : EditorHostEvent::SetEditModeVertex), isVtx, 32, 32, 6);
            yoga.addIconButton(IconId::ModeEdge,   kActBaseHost + static_cast<u32>(isEdg ? EditorHostEvent::SetEditModeObject : EditorHostEvent::SetEditModeEdge),   isEdg, 32, 32, 6);
            yoga.addIconButton(IconId::ModeFace,   kActBaseHost + static_cast<u32>(isPol ? EditorHostEvent::SetEditModeObject : EditorHostEvent::SetEditModePolygon), isPol, 32, 32, 6);
            yoga.addIconButton(IconId::Spline,     kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleSplineDraw), state.splineDrawActive, 32, 32, 6);
            yoga.addIconButton(IconId::Extrude,    kActBaseHost + static_cast<u32>(EditorHostEvent::CreateExtrude),    false, 32, 32, 6);
            yoga.addIconButton(IconId::Lathe,      kActBaseHost + static_cast<u32>(EditorHostEvent::CreateLathe),      false, 32, 32, 6);
            yoga.addIconButton(IconId::Sweep,      kActBaseHost + static_cast<u32>(EditorHostEvent::CreateSweep),      false, 32, 32, 6);
            yoga.addIconButton(IconId::SplinePatch, kActBaseHost + static_cast<u32>(EditorHostEvent::CreateSplinePatch), false, 32, 32, 6);
            yoga.endBox();
        }

        // === 4.7 #toolbar (8 x 32x32 icons matching index.html!) ===
        {
            BoxStyle tb{};
            tb.dir        = FlexDir::Row;
            tb.heightDip  = 32.0f;
            tb.flexShrink = 0.0f;
            yoga.beginBox(tb);

            // Solid/Render/Off & Isoparms/Wire/Off NEVER show blue active background — icon + 0.4 opacity when off!
            const bool surfOff = isSurfaceOff(state.shadingMode);
            const IconId surfIcon = render::isRenderShadingMode(state.shadingMode) ? IconId::ShadingRender : IconId::ShadingSolid;
            yoga.addIconButton(surfIcon, kActBaseHost + static_cast<u32>(EditorHostEvent::CycleSurfaceMode),
                               false, 32, 32, 6, surfOff ? 0.4f : 1.0f, false);

            const bool linesOff = isLinesOff(state.shadingMode);
            const IconId linesIcon = isLinesWire(state.shadingMode) ? IconId::ShadingWire : IconId::ShadingCage;
            yoga.addIconButton(linesIcon, kActBaseHost + static_cast<u32>(EditorHostEvent::CycleLinesMode),
                               false, 32, 32, 6, linesOff ? 0.4f : 1.0f, false);

            yoga.addIconButton(IconId::Grid,   kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleQuantize),   gizmo.quantizeEnabled(), 32, 32, 6);
            yoga.addIconButton(IconId::Magnet, kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleSnap),       gizmo.snapEnabled(),     32, 32, 6);
            yoga.addIconButton(IconId::Globe,  kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleCoordSpace), gizmo.coordSpace() == editor::CoordSpace::World, 32, 32, 6);
            yoga.addIconButton(IconId::Arrow,  kActBaseHost + static_cast<u32>(EditorHostEvent::TogglePivotEdit),  gizmo.pivotEdit(),       32, 32, 6);
            yoga.addIconButton(IconId::Cube,   kActBaseHost + static_cast<u32>(EditorHostEvent::AutoPivot),        false,                   32, 32, 6);
            yoga.addIconButton(IconId::Square, kActToggleUv,                                                       state.uvWindowOpen,      32, 32, 6);
            yoga.endBox();
        }

        // === 4.8 #timeline (30dip compact row matching index.html!) ===
        {
            const auto& tl = scene.animation().timeline();
            BoxStyle tlb{};
            tlb.dir        = FlexDir::Row;
            tlb.align      = Align::Center;
            tlb.heightDip  = 30.0f;
            tlb.padLeft    = 3.0f;
            tlb.flexShrink = 0.0f;
            yoga.beginBox(tlb);

            yoga.addText("frame", FontKind::Mono, 13.0f, palette::kTextDim);

            auto tlInput = [&](u32 fid, f64 val) {
                const bool ed = (editFieldId_ == fid);
                BoxStyle inp{};
                inp.dir         = FlexDir::Row;
                inp.align       = Align::Center;
                inp.justify     = Justify::End;
                inp.flexGrow    = 1.0f;
                inp.minWidthDip = 28.0f;
                inp.heightDip   = 20.0f;
                inp.padX        = 3.0f;
                inp.radiusDip   = 4.0f;
                inp.bgColor     = ed ? packRgba8(0x11, 0x11, 0x11, 255) : 0;
                inp.hoverBgColor = packRgba8(0x1E, 0x1E, 0x1E, 255);
                inp.interactive = true;
                inp.blocksViewportInput = true;
                yoga.beginBox(inp, kActNumEditBase + fid);
                yoga.addText(ed ? withCaretMarker(editBuffer_, editCaret_) : fmtCompact(val, 0), FontKind::Mono, 13.0f, palette::kTextEdit);
                yoga.endBox();
            };

            tlInput(kTlCurFrame, tl.currentFrame);
            yoga.addText("/", FontKind::Mono, 13.0f, packRgba8(0x6A, 0x6A, 0x6A, 255));
            tlInput(kTlTotalFrames, tl.endFrame);

            yoga.addIconButton(tl.playing ? IconId::TlPause : IconId::TlPlay,
                               kActBaseHost + static_cast<u32>(EditorHostEvent::AnimTogglePlay), false, 28, 28, 3, 1.0f, false);
            yoga.addIconButton(IconId::TlLoop,
                               kActBaseHost + static_cast<u32>(EditorHostEvent::AnimToggleLoop), tl.loop, 28, 28, 3);
            yoga.addIconButton(IconId::TlPrev,
                               kActBaseHost + static_cast<u32>(EditorHostEvent::AnimPrevKey), false, 28, 28, 3, 1.0f, false);
            yoga.addIconButton(IconId::TlNext,
                               kActBaseHost + static_cast<u32>(EditorHostEvent::AnimNextKey), false, 28, 28, 3, 1.0f, false);
            yoga.endBox();
        }

        // === 4.9 #units (20dip row: unit - mm +  rescale - +) ===
        {
            BoxStyle ur{};
            ur.dir        = FlexDir::Row;
            ur.align      = Align::Center;
            ur.heightDip  = 20.0f;
            ur.padX       = 4.0f;
            ur.gap        = 8.0f;
            ur.flexShrink = 0.0f;
            yoga.beginBox(ur);

            auto uBtn = [&](const char* txt, u32 act) {
                BoxStyle b{};
                b.dir = FlexDir::Row; b.align = Align::Center; b.justify = Justify::Center;
                b.widthDip = 16.0f; b.heightDip = 16.0f; b.radiusDip = 3.0f; b.flexShrink = 0.0f;
                b.hoverBgColor = palette::kBgHover; b.interactive = true; b.blocksViewportInput = true;
                yoga.beginBox(b, act);
                yoga.addText(txt, FontKind::Mono, 13.0f, palette::kTextEdit);
                yoga.endBox();
            };

            BoxStyle g1{}; g1.dir = FlexDir::Row; g1.align = Align::Center; g1.gap = 2.0f;
            yoga.beginBox(g1);
            yoga.addText("unit", FontKind::Mono, 13.0f, palette::kTextDim);
            uBtn("-", kActUnitDec);
            BoxStyle uv{}; uv.dir = FlexDir::Row; uv.justify = Justify::Center; uv.minWidthDip = 26.0f;
            yoga.beginBox(uv);
            yoga.addText(displayUnitSuffix(displayUnit_), FontKind::Mono, 13.0f, palette::kTextEdit);
            yoga.endBox();
            uBtn("+", kActUnitInc);
            yoga.endBox();

            BoxStyle g2{}; g2.dir = FlexDir::Row; g2.align = Align::Center; g2.gap = 2.0f;
            yoga.beginBox(g2);
            yoga.addText("rescale", FontKind::Mono, 13.0f, palette::kTextDim);
            uBtn("-", kActBaseHost + static_cast<u32>(EditorHostEvent::RescaleDown));
            uBtn("+", kActBaseHost + static_cast<u32>(EditorHostEvent::RescaleUp));
            yoga.endBox();

            yoga.endBox();
        }

        // === 4.10 #hud (Coordinate Manager: position | rotation | size + x/y/z!) ===
        {
            BoxStyle hud{};
            hud.dir        = FlexDir::Column;
            hud.padX       = 2.0f;
            hud.padBottom  = 3.0f;
            hud.gap        = 2.0f;
            hud.flexShrink = 0.0f;
            yoga.beginBox(hud);

            const EntityId sel = scene.selectedEntity();
            const bool hasSel  = sel.isValid() && scene.isAlive(sel);
            const Guid128 selGuid = hasSel ? scene.guids()[scene.toDense(sel)] : Guid128{};
            const f64 curFrame = scene.animation().timeline().currentFrame;

            auto channelColor = [&](AnimChannelKind ch, u32 defCol) -> u32 {
                if (!hasSel) return defCol;
                const auto* tr = scene.animation().findTrack(selGuid, ch);
                if (!tr || tr->keys.empty()) return defCol;
                return tr->hasKeyNear(curFrame) ? palette::kAnimKeyed : palette::kAnimTrack;
            };

            // Header row: position | rotation | size (click opens/toggles Curve Editor!)
            BoxStyle hdr{};
            hdr.dir       = FlexDir::Row;
            hdr.align     = Align::Center;
            hdr.heightDip = 20.0f;
            hdr.gap       = 2.0f;
            yoga.beginBox(hdr);
            BoxStyle sp{}; sp.widthDip = 10.0f; sp.flexShrink = 0.0f; yoga.beginBox(sp); yoga.endBox();
            struct PsrHead { const char* name; u32 act; u32 maskBit; };
            constexpr std::array<PsrHead, 3> kPsrH = {{
                {"position", kActCurvesTogPos, 1u},
                {"rotation", kActCurvesTogRot, 2u},
                {"size",     kActCurvesTogScl, 4u},
            }};
            for (const auto& ph : kPsrH) {
                const bool on = showCurves_ && ((curvesChannelMask_ & ph.maskBit) != 0);
                BoxStyle hb{};
                hb.dir         = FlexDir::Row;
                hb.align       = Align::Center;
                hb.justify     = Justify::Center;
                hb.flexGrow    = 1.0f;
                hb.heightDip   = 18.0f;
                hb.radiusDip   = 4.0f;
                hb.bgColor     = on ? palette::kBgActiveBtn : 0;
                hb.hoverBgColor = on ? palette::kBgActiveBtn : packRgba8(0x24, 0x24, 0x24, 255);
                hb.borderColor = on ? palette::kBorderActive : 0;
                hb.borderWidth = on ? 1.0f : 0.0f;
                hb.interactive = true;
                hb.blocksViewportInput = true;
                yoga.beginBox(hb, ph.act);
                yoga.addText(ph.name, FontKind::Mono, 13.0f, palette::kTextDim);
                yoga.endBox();
            }
            yoga.endBox();

            Vec3d posDisp{}, rotDeg{}, scl{};
            if (hasSel) readSelectedCoords(scene, gizmo.coordSpace(), gizmo.pivotEdit(), posDisp, rotDeg, scl, meshes, compSel);

            constexpr const char* kAxNames[3] = {"x", "y", "z"};
            constexpr u32 kAxCols[3] = {palette::kAxisX, palette::kAxisY, palette::kAxisZ};
            constexpr u32 kPosF[3]   = {kPosX, kPosY, kPosZ};
            constexpr u32 kRotF[3]   = {kRotX, kRotY, kRotZ};
            constexpr u32 kSclF[3]   = {kSclX, kSclY, kSclZ};
            constexpr AnimChannelKind kChPos[3] = {AnimChannelKind::PosX, AnimChannelKind::PosY, AnimChannelKind::PosZ};
            constexpr AnimChannelKind kChRot[3] = {AnimChannelKind::RotX, AnimChannelKind::RotY, AnimChannelKind::RotZ};
            constexpr AnimChannelKind kChScl[3] = {AnimChannelKind::SclX, AnimChannelKind::SclY, AnimChannelKind::SclZ};

            const f64 pArr[3] = {posDisp.x, posDisp.y, posDisp.z};
            const f64 rArr[3] = {rotDeg.x,  rotDeg.y,  rotDeg.z};
            const f64 sArr[3] = {scl.x,     scl.y,     scl.z};

            for (int a = 0; a < 3; ++a) {
                BoxStyle row{};
                row.dir       = FlexDir::Row;
                row.align     = Align::Center;
                row.heightDip = 17.0f;
                row.gap       = 2.0f;
                yoga.beginBox(row);

                BoxStyle ax{}; ax.widthDip = 10.0f; ax.flexShrink = 0.0f;
                yoga.beginBox(ax);
                yoga.addText(kAxNames[a], FontKind::Mono, 13.0f, kAxCols[a]);
                yoga.endBox();

                auto hudCell = [&](u32 fid, f64 val, AnimChannelKind ch, bool disabled) {
                    const bool ed = (editFieldId_ == fid);
                    BoxStyle cell{};
                    cell.dir         = FlexDir::Row;
                    cell.align       = Align::Center;
                    cell.justify     = Justify::End;
                    cell.flexGrow    = 1.0f;
                    cell.heightDip   = 16.0f;
                    cell.padX        = 3.0f;
                    cell.radiusDip   = 4.0f;
                    cell.bgColor     = ed ? packRgba8(0x11, 0x11, 0x11, 255) : 0;
                    cell.hoverBgColor = disabled ? 0 : packRgba8(0x1E, 0x1E, 0x1E, 255);
                    cell.borderColor = ed ? palette::kMatCardSel : 0;
                    cell.borderWidth = ed ? 1.0f : 0.0f;
                    cell.interactive = !disabled;
                    cell.blocksViewportInput = true;
                    yoga.beginBox(cell, disabled ? 0u : (kActNumEditBase + fid));
                    if (hasSel && !disabled) {
                        const u32 tc = ed ? packRgba8(255, 255, 255, 255) : channelColor(ch, palette::kTextEdit);
                        yoga.addText(ed ? withCaretMarker(editBuffer_, editCaret_) : fmtCompact(val, 4), FontKind::Mono, 13.0f, tc);
                    }
                    yoga.endBox();
                };

                hudCell(kPosF[a], pArr[a], kChPos[a], !hasSel);
                hudCell(kRotF[a], rArr[a], kChRot[a], !hasSel);
                hudCell(kSclF[a], sArr[a], kChScl[a], !hasSel || gizmo.pivotEdit());

                yoga.endBox();
            }

            yoga.endBox(); // #hud
        }

        yoga.endBox(); // #panel
    }

    // -------------------------------------------------------------------------
    // 5. DOCKED #frame-curves (Curve Editor below #vp when open!)
    // -------------------------------------------------------------------------
    if (showCurves_) {
        const f32 cTopDip = vpRect.w / sc;
        const f32 cWDip   = vpRect.z / sc;
        const f32 cHDip   = (H - vpRect.w) / sc;

        BoxStyle crv{};
        crv.dir                 = FlexDir::Column;
        crv.posLeftDip          = 0.0f;
        crv.posTopDip           = cTopDip;
        crv.widthDip            = cWDip;
        crv.heightDip           = cHDip;
        crv.bgColor             = palette::kBgDark; // #101010
        crv.blocksViewportInput = true;
        yoga.beginBox(crv);

        // 1px #000 resizable top divider (#frame-curves-divider)
        BoxStyle div{};
        div.heightDip    = 5.0f;
        div.bgColor      = palette::kBgBlack;
        div.hoverBgColor = palette::kMatCardSel;
        div.interactive  = true;
        curvesDividerNode = yoga.beginBox(div);
        yoga.endBox();

        // Top controls bar (Set Key, Del Key, Interp mode, Close x)
        BoxStyle hdr{};
        hdr.dir       = FlexDir::Row;
        hdr.align     = Align::Center;
        hdr.justify   = Justify::SpaceBetween;
        hdr.heightDip = 22.0f;
        hdr.padX      = 6.0f;
        yoga.beginBox(hdr);
        {
            BoxStyle lg{}; lg.dir = FlexDir::Row; lg.align = Align::Center; lg.gap = 4.0f;
            yoga.beginBox(lg);
            yoga.addText("Curves", FontKind::Mono, 12.5f, palette::kTextDim);
            yoga.addButton("1D", kActCurvesMode1D, curvesViewMode_ == 0u, 11.0f, 4, 1.5f);
            yoga.addButton("2D", kActCurvesMode2D, curvesViewMode_ == 1u, 11.0f, 4, 1.5f);
            yoga.addButton("3D", kActCurvesMode3D, curvesViewMode_ == 2u, 11.0f, 4, 1.5f);
            yoga.addButton("Interp",      kActCurvesInterpCyc, false, 11.0f, 5, 1.5f);
            yoga.addButton("Set Key (K)", kActBaseHost + static_cast<u32>(EditorHostEvent::AnimSetKey), false, 11.5f, 5, 1.5f);
            yoga.addButton("Del Key",     kActBaseHost + static_cast<u32>(EditorHostEvent::AnimDeleteKey), false, 11.5f, 5, 1.5f);
            yoga.endBox();

            BoxStyle cl{};
            cl.dir = FlexDir::Row; cl.align = Align::Center; cl.justify = Justify::Center;
            cl.widthDip = 22.0f; cl.heightDip = 20.0f; cl.hoverBgColor = packRgba8(0x39, 0x39, 0x39, 255);
            cl.interactive = true;
            yoga.beginBox(cl, kActCurvesClose);
            yoga.addText("\xC3\x97", FontKind::Mono, 14.0f, palette::kTextEdit); // ×
            yoga.endBox();
        }
        yoga.endBox();

        // Curve plotting canvas
        BoxStyle cv{};
        cv.flexGrow            = 1.0f;
        cv.bgColor             = palette::kBgDark;
        cv.interactive         = true;
        cv.blocksViewportInput = true;
        curvesCanvasNode = yoga.beginBox(cv);
        yoga.endBox();

        yoga.endBox();
    }

    // -------------------------------------------------------------------------
    // 6. FLOATING MODALS (Doc Editor, Scene Control, Help Dialog; UV Editor is always an ordinary OS window!)
    // -------------------------------------------------------------------------

    if (showDoc_) {
        BoxStyle doc{};
        doc.dir                 = FlexDir::Column;
        doc.posLeftDip          = 20.0f;
        doc.posTopDip           = 20.0f;
        doc.widthDip            = std::min(520.0f, std::max(300.0f, vpRect.z / sc - 40.0f));
        doc.heightDip           = std::min(360.0f, std::max(220.0f, vpRect.w / sc - 40.0f));
        doc.padX                = 10.0f;
        doc.padY                = 8.0f;
        doc.gap                 = 6.0f;
        doc.bgColor             = packRgba8(0x1B, 0x1B, 0x1B, 252);
        doc.borderColor         = packRgba8(0x44, 0x44, 0x44, 255);
        doc.borderWidth         = 1.0f;
        doc.radiusDip           = 5.0f;
        doc.blocksViewportInput = true;
        yoga.beginBox(doc);

        BoxStyle dh{}; dh.dir = FlexDir::Row; dh.align = Align::Center; dh.justify = Justify::SpaceBetween;
        yoga.beginBox(dh);
        yoga.addText("Scene Documentation", FontKind::Mono, 13.0f, palette::kTextEdit);
        BoxStyle db{}; db.dir = FlexDir::Row; db.gap = 3.0f; yoga.beginBox(db);
        yoga.addButton(editingDoc_ ? "Editing" : "Edit", kActDocEditToggle, editingDoc_, 11.5f, 5, 1.5f);
        yoga.addButton("Undo", kActDocUndo, false, 11.5f, 5, 1.5f);
        yoga.addButton("Redo", kActDocRedo, false, 11.5f, 5, 1.5f);
        yoga.addButton("Pop",  kActBaseHost + static_cast<u32>(EditorHostEvent::DetachDoc), false, 11.0f, 4, 1.5f);
        yoga.addButton("\xC3\x97", kActToggleDoc, false, 12.0f, 5, 1.5f);
        yoga.endBox(); yoga.endBox();

        BoxStyle body{};
        body.dir = FlexDir::Column; body.flexGrow = 1.0f; body.padX = 6.0f; body.padY = 6.0f; body.clipChildren = true;
        body.bgColor = packRgba8(0x12, 0x12, 0x12, 255);
        body.borderColor = editingDoc_ ? palette::kMatCardSel : packRgba8(0x33, 0x33, 0x33, 255);
        body.borderWidth = 1.0f; body.radiusDip = 3.0f; body.interactive = true;
        docBodyNode = yoga.beginBox(body, kActDocEditToggle);
        const std::string& dtxt = scene.documentation().text();
        std::string show = dtxt.empty()
            ? (editingDoc_ ? "|" : "Click to write scene documentation...")
            : (editingDoc_ ? withCaretMarker(dtxt, docCaret_) : dtxt);

        // Word/column wrap & scrollable viewport (no hard 11x50 truncation!)
        const size_t colsPerLine = static_cast<size_t>(std::max(28, static_cast<int>((doc.widthDip - 36.0f) / 7.2f)));
        const int    visLines    = std::max(8, static_cast<int>((doc.heightDip - 58.0f) / 16.0f));
        std::vector<std::string> wrappedLines;
        size_t pos = 0;
        while (pos <= show.size()) {
            size_t nl = show.find('\n', pos);
            if (nl == std::string::npos) nl = show.size();
            std::string seg = show.substr(pos, nl - pos);
            if (seg.empty()) {
                wrappedLines.emplace_back("");
            } else {
                size_t off = 0;
                while (off < seg.size()) {
                    size_t take = std::min(colsPerLine, seg.size() - off);
                    // Avoid splitting mid-UTF-8 multibyte sequence
                    while (off + take < seg.size() && (static_cast<u8>(seg[off + take]) & 0xC0u) == 0x80u) ++take;
                    wrappedLines.push_back(seg.substr(off, take));
                    off += take;
                }
            }
            if (nl == show.size()) break;
            pos = nl + 1;
        }
        const int maxScrollL = std::max(0, static_cast<int>(wrappedLines.size()) - visLines);
        docScrollLine_ = std::clamp(docScrollLine_, 0, maxScrollL);
        for (int li = docScrollLine_; li < std::min<int>(static_cast<int>(wrappedLines.size()), docScrollLine_ + visLines); ++li) {
            yoga.addText(wrappedLines[static_cast<size_t>(li)].empty() ? " " : wrappedLines[static_cast<size_t>(li)],
                         FontKind::Mono, 12.5f, dtxt.empty() ? palette::kTextDim : palette::kTextEdit);
        }
        yoga.endBox();
        yoga.endBox();
    }

    if (showSceneControl_) {
        const f32 scW = std::min(360.0f, std::max(220.0f, vpRect.z / sc - 40.0f));
        BoxStyle scBox{};
        scBox.dir                 = FlexDir::Column;
        scBox.posLeftDip          = std::max(12.0f, vpRect.z / sc - scW - 12.0f);
        scBox.posTopDip           = 26.0f;
        scBox.widthDip            = scW;
        scBox.padX                = 10.0f;
        scBox.padY                = 8.0f;
        scBox.gap                 = 5.0f;
        scBox.bgColor             = packRgba8(0x20, 0x20, 0x20, 250);
        scBox.borderColor         = packRgba8(0x55, 0x55, 0x55, 255);
        scBox.borderWidth         = 1.0f;
        scBox.radiusDip           = 6.0f;
        scBox.blocksViewportInput = true;
        yoga.beginBox(scBox);

        BoxStyle sh{}; sh.dir = FlexDir::Row; sh.align = Align::Center; sh.justify = Justify::SpaceBetween;
        yoga.beginBox(sh);
        yoga.addText("Scene Control", FontKind::Mono, 13.5f, palette::kTextEdit);
        BoxStyle shb{}; shb.dir = FlexDir::Row; shb.gap = 3.0f; yoga.beginBox(shb);
        yoga.addButton("Pop", kActBaseHost + static_cast<u32>(EditorHostEvent::DetachSceneControl), false, 11.0f, 4, 1.5f);
        yoga.addButton("\xC3\x97", kActToggleControl, false, 12.0f, 5, 1.5f);
        yoga.endBox();
        yoga.endBox();

        // Renderer / DLSS / Viewport controls
        BoxStyle r1{}; r1.dir = FlexDir::Row; r1.wrap = true; r1.gap = 3.0f;
        yoga.beginBox(r1);
        const char* dlssLab = (state.ptDenoiser == render::PathTracerDenoiser::Progressive) ? "DLSS: Off"
                            : (state.dlssQuality == gpu::DlssQuality::DLAA ? "DLSS-RR: DLAA"
                            : (state.dlssQuality == gpu::DlssQuality::Quality ? "DLSS-RR: Quality"
                            : (state.dlssQuality == gpu::DlssQuality::Balanced ? "DLSS-RR: Bal" : "DLSS-RR: Perf")));
        yoga.addButton(dlssLab, kActBaseHost + static_cast<u32>(EditorHostEvent::CycleDlssMode),
                       state.ptDenoiser != render::PathTracerDenoiser::Progressive, 11.5f, 5, 2);
        yoga.addButton(state.quadView ? "Quad: ON" : "Quad: OFF", kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleQuadView), state.quadView, 11.5f, 5, 2);
        yoga.addButton(viewKindLabel(state.activeViewKind), kActBaseHost + static_cast<u32>(EditorHostEvent::CycleActiveViewKind), false, 11.5f, 5, 2);
        yoga.addButton(state.enableHiZ ? "Hi-Z: ON" : "Hi-Z: OFF", kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleHiZ), state.enableHiZ, 11.5f, 5, 2);
        yoga.addButton(state.enableAutoLod ? "LOD1: ON" : "LOD1: OFF", kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleAutoLod), state.enableAutoLod, 11.5f, 5, 2);
        yoga.addButton(state.vsync ? "VSync: ON" : "VSync: OFF", kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleVsync), state.vsync, 11.5f, 5, 2);
        yoga.addButton("Curv View", kActBaseHost + static_cast<u32>(EditorHostEvent::SetModeCurvature), state.shadingMode == render::ShadingMode::Curvature, 11.5f, 5, 2);
        yoga.addButton("Meshlets",  kActBaseHost + static_cast<u32>(EditorHostEvent::SetModeMeshlets),  state.shadingMode == render::ShadingMode::Meshlets,  11.5f, 5, 2);
        yoga.addButton("UI -",      kActBaseHost + static_cast<u32>(EditorHostEvent::UiScaleDown), false, 11.5f, 5, 2);
        yoga.addButton("UI +",      kActBaseHost + static_cast<u32>(EditorHostEvent::UiScaleUp),   false, 11.5f, 5, 2);
        yoga.endBox();

        // Benchmark presets
        BoxStyle r2{}; r2.dir = FlexDir::Row; r2.gap = 3.0f;
        yoga.beginBox(r2);
        yoga.addButton("10k",  kActBaseHost + static_cast<u32>(EditorHostEvent::Populate10k),  false, 11.5f, 5, 2);
        yoga.addButton("100k", kActBaseHost + static_cast<u32>(EditorHostEvent::Populate100k), false, 11.5f, 5, 2);
        yoga.addButton("500k", kActBaseHost + static_cast<u32>(EditorHostEvent::Populate500k), false, 11.5f, 5, 2);
        yoga.addButton("Undo", kActBaseHost + static_cast<u32>(EditorHostEvent::Undo), scene.undoDepth() > 0, 11.5f, 5, 2);
        yoga.addButton("Redo", kActBaseHost + static_cast<u32>(EditorHostEvent::Redo), scene.redoDepth() > 0, 11.5f, 5, 2);
        yoga.endBox();

        // Live hardware telemetry
        yoga.addText(truncStr(adapterName, 40), FontKind::Mono, 11.5f, palette::kTextDim);
        char statBuf[128];
        std::snprintf(statBuf, sizeof(statBuf), "FPS: %.1f  GPU: %.2f ms  Obj: %s",
                      state.smoothedFps, profiler.totalGpuMs(), fmtCount(scene.count()).c_str());
        yoga.addText(statBuf, FontKind::Mono, 12.0f, palette::kAxisY);
        const u32 drawnInst = cullStats.pass1Instances + cullStats.pass2Instances;
        std::snprintf(statBuf, sizeof(statBuf), "Drawn: %s  Mlets: %s  Tex: %u",
                      fmtCount(drawnInst).c_str(),
                      fmtCount(cullStats.totalVisMeshlets).c_str(),
                      matSys.decodedTextureCount());
        yoga.addText(statBuf, FontKind::Mono, 11.5f, palette::kTextEdit);

        for (const auto& pass : profiler.timings()) {
            char pb[64];
            std::snprintf(pb, sizeof(pb), "  %-14s %5.2f ms", pass.name, pass.ms);
            yoga.addText(pb, FontKind::Mono, 11.0f, palette::kTextDim);
        }

        // Declarative frame.scene-control Program Runtime widgets (sliders, toggles, buttons!)
        if (!scene.programs().all().empty()) {
            u32 wIdx = 0;
            for (const auto& prog : scene.programs().all()) {
                if (!prog.enabled || prog.widgets.empty()) continue;
                yoga.addText(truncStr(prog.title, 34), FontKind::Mono, 12.0f, palette::kTabTopLine);
                for (const auto& w : prog.widgets) {
                    if (wIdx >= 32u) break;
                    const u32 baseAct = kActProgWidgetBase + wIdx * 3u;
                    BoxStyle wr{}; wr.dir = FlexDir::Row; wr.align = Align::Center; wr.justify = Justify::SpaceBetween; wr.heightDip = 20.0f;
                    yoga.beginBox(wr);
                    yoga.addText(truncStr(w.label, 18), FontKind::Mono, 11.5f, palette::kTextEdit);
                    if (w.kind == "slider") {
                        BoxStyle sg{}; sg.dir = FlexDir::Row; sg.align = Align::Center; sg.gap = 3.0f; yoga.beginBox(sg);
                        yoga.addButton("-", baseAct + 0u, false, 11.0f, 4, 1.0f);
                        yoga.addText(fmtCompact(w.value, 2), FontKind::Mono, 11.5f, palette::kAxisY);
                        yoga.addButton("+", baseAct + 2u, false, 11.0f, 4, 1.0f);
                        yoga.endBox();
                    } else if (w.kind == "toggle") {
                        yoga.addButton(w.boolVal ? "ON" : "OFF", baseAct + 1u, w.boolVal, 11.0f, 5, 1.5f);
                    } else {
                        yoga.addButton("Run", baseAct + 1u, false, 11.0f, 5, 1.5f);
                    }
                    yoga.endBox();
                    ++wIdx;
                }
            }
        }

        yoga.endBox();
    }

    if (showHelp_) {
        const f32 helpW = std::min(560.0f, std::max(320.0f, vpRect.z / sc - 24.0f));
        BoxStyle hb{};
        hb.dir                 = FlexDir::Column;
        hb.posLeftDip          = std::max(12.0f, (vpRect.z / sc - helpW) * 0.5f);
        hb.posTopDip           = 40.0f;
        hb.widthDip            = helpW;
        hb.padX                = 12.0f;
        hb.padY                = 10.0f;
        hb.gap                 = 6.0f;
        hb.bgColor             = packRgba8(0x1D, 0x1D, 0x1D, 252);
        hb.borderColor         = packRgba8(0x55, 0x55, 0x55, 255);
        hb.borderWidth         = 1.0f;
        hb.radiusDip           = 6.0f;
        hb.blocksViewportInput = true;
        yoga.beginBox(hb);

        BoxStyle hh{}; hh.dir = FlexDir::Row; hh.justify = Justify::SpaceBetween; hh.align = Align::Center;
        yoga.beginBox(hh);
        yoga.addText("FRAME Help", FontKind::Mono, 14.0f, palette::kTextEdit);
        BoxStyle hhb{}; hhb.dir = FlexDir::Row; hhb.gap = 3.0f; yoga.beginBox(hhb);
        yoga.addButton("Pop", kActBaseHost + static_cast<u32>(EditorHostEvent::DetachHelp), false, 11.0f, 4, 1.5f);
        yoga.addButton("\xC3\x97", kActCloseHelp, false, 12.0f, 5, 1.5f);
        yoga.endBox();
        yoga.endBox();

        yoga.addText("Navigation: Drag=Orbit  MMB=Pan  Click MMB=Quad  RMB/Wheel=Zoom  Z=Frame", FontKind::Mono, 11.5f, palette::kTextDim);
        yoga.addText("Transform: Q=Quantize  S=Snap  W=World/Object  P/L=Pivot  Alt+Drag=Marquee", FontKind::Mono, 11.5f, palette::kTextDim);
        yoga.addText("Modeling: Tab=Mode  E=Extrude  C=Connect/Editable  I=Solo  RMB=Context Menu", FontKind::Mono, 11.5f, palette::kTextDim);
        yoga.addText("Scene: Ctrl+Z/Y=Undo/Redo  Ctrl+D=Dup  Ctrl+C/V=Copy/Paste  F2=Rename", FontKind::Mono, 11.5f, palette::kTextDim);
        yoga.addText("Panels: T=Curves  U=UV Viewer  F3=Doc  F1=Help  1..0=Shading  R=DLSS-RR", FontKind::Mono, 11.5f, palette::kTextDim);
        yoga.endBox();
    }

    // -------------------------------------------------------------------------
    // 7. POPUP CONTEXT MENU (#menu — always on top!)
    // -------------------------------------------------------------------------
    u32 menuNode = 0;
    if (menuOpen_ && !menuItems_.empty()) {
        const bool isCamTools = (menuOwner_ == "camera-tools");
        const f32 estW = isCamTools ? 32.0f : 196.0f;
        const f32 estH = isCamTools ? 32.0f : (static_cast<f32>(menuItems_.size()) * 20.0f + 4.0f);
        const f32 mx = std::clamp(menuPosPx_.x / sc, 0.0f, std::max(0.0f, W / sc - estW));
        const f32 my = std::clamp(menuPosPx_.y / sc, 0.0f, std::max(0.0f, H / sc - estH));

        BoxStyle m{};
        m.dir                 = FlexDir::Column;
        m.posLeftDip          = mx;
        m.posTopDip           = my;
        m.minWidthDip         = estW;
        m.padY                = isCamTools ? 0.0f : 2.0f;
        m.bgColor             = palette::kMenuBg; // #262626
        m.borderColor         = palette::kBgBlack;
        m.borderWidth         = isCamTools ? 0.0f : 1.0f;
        m.radiusDip           = isCamTools ? 0.0f : 4.0f;
        m.blocksViewportInput = true;
        menuNode = yoga.beginBox(m);

        for (u32 i = 0; i < static_cast<u32>(menuItems_.size()); ++i) {
            const auto& it = menuItems_[i];
            if (it.iconOnly) {
                BoxStyle ib{};
                ib.widthDip = 32.0f; ib.heightDip = 32.0f;
                ib.hoverBgColor = palette::kMenuHover;
                ib.interactive = true; ib.blocksViewportInput = true;
                ib.hasIcon = true; ib.icon = it.icon;
                yoga.beginBox(ib, kActMenuBase + i);
                yoga.endBox();
            } else {
                BoxStyle ib{};
                ib.dir          = FlexDir::Row;
                ib.align        = Align::Center;
                ib.heightDip    = 20.0f;
                ib.padX         = 12.0f;
                ib.hoverBgColor = palette::kMenuHover;
                ib.interactive  = true;
                ib.blocksViewportInput = true;
                yoga.beginBox(ib, kActMenuBase + i);
                const std::string lbl = it.checked ? ("\xE2\x9C\x93 " + it.label) : it.label;
                yoga.addText(lbl, FontKind::Mono, 13.0f, it.checked ? palette::kTabTopLine : palette::kTextEdit);
                yoga.endBox();
            }
        }
        yoga.endBox();
    }

    // Solve Yoga layout and emit base quads!
    yoga.endLayoutAndEmit();

    // Record resolved rects for next-frame hit tests & custom post-layout GPU overlays
    lastBrowserRect_   = yoga.nodeRectPx(browserWrapNode);
    lastTabstripRect_  = yoga.nodeRectPx(tabstripNode);
    lastPanelsRect_    = yoga.nodeRectPx(panelsNode);
    lastCamBtnRect_    = yoga.nodeRectPx(camBtnNode);
    lastMenuRect_      = menuNode ? yoga.nodeRectPx(menuNode) : Vec4f{};
    lastDocBodyRect_   = docBodyNode ? yoga.nodeRectPx(docBodyNode) : Vec4f{};
    lastRefDropRect_   = refDropNode ? yoga.nodeRectPx(refDropNode) : Vec4f{};
    lastRefDropOwner_  = refDropOwner;

    lastVisibleRowRects_.clear();
    lastVisibleRowRects_.reserve(visibleRowNodes.size());
    for (const auto& [off, nid] : visibleRowNodes) {
        lastVisibleRowRects_.emplace_back(off, yoga.nodeRectPx(nid));
    }
    for (u32 s = 0; s < 8; ++s) {
        lastMatTexSlotRects_[s] = matTexSlotNodes[s] ? yoga.nodeRectPx(matTexSlotNodes[s]) : Vec4f{};
    }

    // -------------------------------------------------------------------------
    // 8. Post-layout analytic GPU overlays (PBR Material Spheres, HSL Gradients,
    //    Curves Graph, UV Viewer, Drag Ghosts!)
    // -------------------------------------------------------------------------

    // 8.1 Objects Browser material tag spheres
    for (const auto& [matIdx, nid] : rowMatTagNodes) {
        if (matIdx < scene.materials().size()) {
            const Vec4f r = yoga.nodeRectPx(nid);
            const Vec4f sr{r.x + 1.0f, r.y + 1.0f, r.z - 1.0f, r.w - 1.0f};
            const u32 colAsset = scene.materials()[matIdx].mapAssets[kMapColor];
            const u32 colSrv   = (colAsset != kInvalidU32) ? matSys.textureSrvForAsset(scene, colAsset) : kInvalidU32;
            uiRenderer.pushMaterialSphere(sr, lastBrowserRect_, scene.materials()[matIdx], colSrv);
        }
    }

    // 8.2 Material Editor 53x53 sphere + HSL gradient bars + center swatch bar
    if (activeTab_ == PanelTab::MatEditor && activeMaterial_ < scene.materials().size()) {
        const MaterialRecord& mat = scene.materials()[activeMaterial_];
        if (matPreviewNode) {
            const Vec4f r = yoga.nodeRectPx(matPreviewNode);
            const u32 colAsset = mat.mapAssets[kMapColor];
            const u32 colSrv   = (colAsset != kInvalidU32) ? matSys.textureSrvForAsset(scene, colAsset) : kInvalidU32;
            uiRenderer.pushMaterialSphere(r, lastPanelsRect_, mat, colSrv);
            // Re-emit color texture button on top of sphere!
            if (matTexSlotNodes[kMapColor]) {
                const Vec4f tr = yoga.nodeRectPx(matTexSlotNodes[kMapColor]);
                uiRenderer.pushRect(tr, lastPanelsRect_, packRgba8(0x29, 0x29, 0x29, 255), 0.0f, packRgba8(0x08, 0x08, 0x08, 255), 1.0f);
                if (colSrv != kInvalidU32) uiRenderer.pushTextureRect(tr, lastPanelsRect_, colSrv, 0.0f, packRgba8(0x44, 0x44, 0x44, 255), 1.0f);
                else                       uiRenderer.pushIcon(IconId::TexLoad, tr, lastPanelsRect_);
            }
        }
        for (int i = 0; i < 3; ++i) {
            if (hslBarNodes[static_cast<size_t>(i)]) {
                const Vec4f r = yoga.nodeRectPx(hslBarNodes[static_cast<size_t>(i)]);
                lastHslBarRects_[static_cast<size_t>(i)] = r;
                uiRenderer.pushHslGradient(r, lastPanelsRect_, static_cast<f32>(mat.h), static_cast<f32>(mat.s), static_cast<f32>(mat.l),
                                           static_cast<u32>(i), 3.0f * sc);
            }
        }
        // Center 14dip solid swatch spanning all 3 HSL bars (exact index.html .me-swatch!)
        if (hslBarNodes[0] && hslBarNodes[2]) {
            const Vec4f r0 = lastHslBarRects_[0];
            const Vec4f r2 = lastHslBarRects_[2];
            const f32 cx   = (r0.x + r0.z) * 0.5f;
            const f32 hw   = 7.0f * sc;
            const Vec3f rgb = MaterialRecord::hslToSrgb(mat.h, mat.s, mat.l);
            const Vec4f swR{std::round(cx - hw), r0.y, std::round(cx + hw), r2.w};
            uiRenderer.pushRect(swR, lastPanelsRect_, packRgba8Float(rgb.x, rgb.y, rgb.z, 1.0f));
            uiRenderer.pushRect({swR.x, swR.y, swR.x + 1.0f, swR.w}, lastPanelsRect_, palette::kBgBlack);
            uiRenderer.pushRect({swR.z - 1.0f, swR.y, swR.z, swR.w}, lastPanelsRect_, palette::kBgBlack);
        }
    }

    // 8.3 Materials Shelf 50x50 PBR spheres
    if (activeTab_ == PanelTab::Materials) {
        for (const auto& [mi, nid] : matCardSphereNodes) {
            if (mi < scene.materials().size()) {
                const Vec4f r = yoga.nodeRectPx(nid);
                const u32 colAsset = scene.materials()[mi].mapAssets[kMapColor];
                const u32 colSrv   = (colAsset != kInvalidU32) ? matSys.textureSrvForAsset(scene, colAsset) : kInvalidU32;
                uiRenderer.pushMaterialSphere(r, lastPanelsRect_, scene.materials()[mi], colSrv);
            }
        }
    }

    // 8.4 Docked Curve Editor Graph (#frame-curves-canvas — 1D v(t), 2D Y(X), 3D Z(X,Y)!)
    if (showCurves_ && curvesCanvasNode) {
        const Vec4f cr = yoga.nodeRectPx(curvesCanvasNode);
        lastCurvesCanvasRect_ = cr;
        const auto& tl = scene.animation().timeline();
        const f64 spanF = std::max(tl.endFrame - tl.startFrame, 1.0);
        const EntityId sel = scene.selectedEntity();
        const bool hasSel = sel.isValid() && scene.isAlive(sel);
        const Guid128 gSel = hasSel ? scene.guids()[scene.toDense(sel)] : Guid128{};

        auto trackMatchesMask = [&](const AnimationTrack& tr) -> bool {
            if (tr.channel >= AnimChannelKind::PosX && tr.channel <= AnimChannelKind::PosZ)
                return (curvesChannelMask_ & 1u) != 0u;
            if (tr.channel >= AnimChannelKind::RotX && tr.channel <= AnimChannelKind::RotZ)
                return (curvesChannelMask_ & 2u) != 0u;
            if (tr.channel >= AnimChannelKind::SclX && tr.channel <= AnimChannelKind::SclZ)
                return (curvesChannelMask_ & 4u) != 0u;
            return true; // CustomProperty / Material / Light / Extrude always visible
        };

        if (curvesViewMode_ == 0u) {
            // --- 1D v(t) Interactive Bezier Curve Editor ---
            for (u32 g = 0; g <= 10; ++g) {
                const f32 gx = cr.x + (cr.z - cr.x) * (static_cast<f32>(g) / 10.0f);
                uiRenderer.pushLine({gx, cr.y}, {gx, cr.w}, cr, 1.0f, packRgba8(0x22, 0x22, 0x22, 255));
            }
            const f32 midY = (cr.y + cr.w) * 0.5f;
            uiRenderer.pushLine({cr.x, midY}, {cr.z, midY}, cr, 1.0f, packRgba8(0x28, 0x28, 0x28, 255));

            f64 minV = 1e30, maxV = -1e30;
            const auto& tracks = scene.animation().tracks();
            if (hasSel) {
                for (const auto& tr : tracks) {
                    if (tr.targetGuid != gSel || tr.keys.empty() || !trackMatchesMask(tr)) continue;
                    for (const auto& kf : tr.keys) {
                        minV = std::min(minV, kf.value);
                        maxV = std::max(maxV, kf.value);
                    }
                }
            }
            if (maxV < minV) { minV = -1.0; maxV = 1.0; }
            if (std::abs(maxV - minV) < 1e-4) { minV -= 1.0; maxV += 1.0; }
            const f64 padV = (maxV - minV) * 0.18;
            minV -= padV; maxV += padV;

            const f32 usableH = std::max(1.0f, (cr.w - cr.y) - 16.0f * sc);
            const f32 usableW = std::max(1.0f, cr.z - cr.x);
            auto frameToX = [&](f64 f) -> f32 {
                return cr.x + static_cast<f32>((f - tl.startFrame) / spanF) * usableW;
            };
            auto xToFrame = [&](f32 x) -> f64 {
                return tl.startFrame + (static_cast<f64>(x - cr.x) / static_cast<f64>(usableW)) * spanF;
            };
            auto valToY = [&](f64 v) -> f32 {
                const f32 t = static_cast<f32>((v - minV) / (maxV - minV));
                return cr.w - 8.0f * sc - t * usableH;
            };
            auto yToVal = [&](f32 y) -> f64 {
                const f64 t = static_cast<f64>((cr.w - 8.0f * sc) - y) / static_cast<f64>(usableH);
                return minV + t * (maxV - minV);
            };

            if (hasSel) {
                // Interactive click hit-testing: tangent handles first, then keyframes, else scrub playhead
                if (input.leftJustPressed && insideRect(input.mouseX, input.mouseY, cr) && !menuOpen_) {
                    bool hitSomething = false;
                    // 1. Check active selected key's Bezier tangent handles first
                    if (curvesSelTrack_ >= 0 && static_cast<size_t>(curvesSelTrack_) < tracks.size()) {
                        const auto& str = tracks[static_cast<size_t>(curvesSelTrack_)];
                        if (str.targetGuid == gSel && curvesSelKey_ >= 0 &&
                            static_cast<size_t>(curvesSelKey_) < str.keys.size() &&
                            str.keys[static_cast<size_t>(curvesSelKey_)].interp == InterpMode::CubicBezier) {
                            const auto& kf = str.keys[static_cast<size_t>(curvesSelKey_)];
                            const Vec2f inPx{frameToX(kf.frame + kf.inTangent.x), valToY(kf.value + kf.inTangent.y)};
                            const Vec2f outPx{frameToX(kf.frame + kf.outTangent.x), valToY(kf.value + kf.outTangent.y)};
                            const f32 hr = 9.0f * sc;
                            if (std::hypot(input.mouseX - inPx.x, input.mouseY - inPx.y) <= hr) {
                                curvesDragKind_     = 2u;
                                curvesBeforeTracks_ = tracks;
                                hitSomething        = true;
                            } else if (std::hypot(input.mouseX - outPx.x, input.mouseY - outPx.y) <= hr) {
                                curvesDragKind_     = 3u;
                                curvesBeforeTracks_ = tracks;
                                hitSomething        = true;
                            }
                        }
                    }
                    // 2. Check keyframes across visible tracks
                    if (!hitSomething) {
                        f32 bestD = 9.0f * sc;
                        i32 bestTi = -1, bestKi = -1;
                        for (size_t ti = 0; ti < tracks.size(); ++ti) {
                            const auto& tr = tracks[ti];
                            if (tr.targetGuid != gSel || !trackMatchesMask(tr)) continue;
                            for (size_t ki = 0; ki < tr.keys.size(); ++ki) {
                                const Vec2f kp{frameToX(tr.keys[ki].frame), valToY(tr.keys[ki].value)};
                                const f32 d = std::hypot(input.mouseX - kp.x, input.mouseY - kp.y);
                                if (d <= bestD) {
                                    bestD  = d;
                                    bestTi = static_cast<i32>(ti);
                                    bestKi = static_cast<i32>(ki);
                                }
                            }
                        }
                        if (bestTi >= 0) {
                            curvesSelTrack_     = bestTi;
                            curvesSelKey_       = bestKi;
                            curvesDragKind_     = 1u;
                            curvesBeforeTracks_ = tracks;
                            hitSomething        = true;
                        }
                    }
                    if (!hitSomething) {
                        if (input.altDown || input.mouseY > cr.y + 18.0f * sc) {
                            // 1D Curve Editor Marquee multi-key selection!
                            curvesMarqueeActive_ = true;
                            curvesMarqueeStartX_ = input.mouseX;
                            curvesMarqueeStartY_ = input.mouseY;
                            if (!input.shiftDown) curvesMultiSel_.clear();
                        } else {
                            timelineDragging_ = true;
                        }
                    } else {
                        curvesDragStartFrame_ = xToFrame(input.mouseX);
                        curvesDragStartVal_   = yToVal(input.mouseY);
                        bool inMulti = false;
                        for (const auto& mk : curvesMultiSel_) {
                            if (mk.first == curvesSelTrack_ && mk.second == curvesSelKey_) { inMulti = true; break; }
                        }
                        if (!inMulti) {
                            if (!input.shiftDown) curvesMultiSel_.clear();
                            curvesMultiSel_.emplace_back(curvesSelTrack_, curvesSelKey_);
                        }
                    }
                }

                // Update 1D Marquee Multi-Key Selection box
                if (curvesMarqueeActive_) {
                    const f32 mx0 = std::min(curvesMarqueeStartX_, input.mouseX);
                    const f32 my0 = std::min(curvesMarqueeStartY_, input.mouseY);
                    const f32 mx1 = std::max(curvesMarqueeStartX_, input.mouseX);
                    const f32 my1 = std::max(curvesMarqueeStartY_, input.mouseY);
                    uiRenderer.pushRect({mx0, my0, mx1, my1}, cr, packRgba8(0x63, 0x94, 0xFF, 38), 0.0f, packRgba8(0x63, 0x94, 0xFF, 230), 1.0f);
                    if (input.keyPressed == VK_ESCAPE) {
                        curvesMarqueeActive_ = false;
                    } else if (!input.leftDown) {
                        curvesMarqueeActive_ = false;
                        if ((mx1 - mx0) <= 3.0f && (my1 - my0) <= 3.0f) {
                            // Plain click without drag -> jump playhead
                            const f64 t = std::clamp(static_cast<f64>(input.mouseX - cr.x) / std::max<f64>(cr.z - cr.x, 1.0), 0.0, 1.0);
                            scene.animation().timeline().currentFrame = std::round(tl.startFrame + t * spanF);
                            scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
                        } else {
                            for (size_t ti = 0; ti < tracks.size(); ++ti) {
                                const auto& tr = tracks[ti];
                                if (tr.targetGuid != gSel || !trackMatchesMask(tr)) continue;
                                for (size_t ki = 0; ki < tr.keys.size(); ++ki) {
                                    const Vec2f kp{frameToX(tr.keys[ki].frame), valToY(tr.keys[ki].value)};
                                    if (kp.x >= mx0 && kp.x <= mx1 && kp.y >= my0 && kp.y <= my1) {
                                        const std::pair<i32, i32> pair{static_cast<i32>(ti), static_cast<i32>(ki)};
                                        if (std::find(curvesMultiSel_.begin(), curvesMultiSel_.end(), pair) == curvesMultiSel_.end()) {
                                            curvesMultiSel_.push_back(pair);
                                        }
                                        curvesSelTrack_ = pair.first;
                                        curvesSelKey_   = pair.second;
                                    }
                                }
                            }
                        }
                    }
                }

                // Active curve keyframe / multi-key / tangent handle drag
                if (curvesDragKind_ != 0u) {
                    if (input.keyPressed == VK_ESCAPE) {
                        scene.animation().tracksMut() = curvesBeforeTracks_;
                        scene.animation().evaluateIntoScene(scene, tl.currentFrame);
                        curvesDragKind_ = 0u;
                        curvesBeforeTracks_.clear();
                    } else if (input.leftDown) {
                        auto& mutTracks = scene.animation().tracksMut();
                        if (curvesDragKind_ == 1u && curvesMultiSel_.size() > 1u) {
                            // Multi-key group drag from curvesBeforeTracks_ snapshot!
                            const f64 dFrame = std::round(xToFrame(input.mouseX) - curvesDragStartFrame_);
                            const f64 dVal   = yToVal(input.mouseY) - curvesDragStartVal_;
                            mutTracks = curvesBeforeTracks_;
                            for (const auto& [mti, mki] : curvesMultiSel_) {
                                if (mti >= 0 && static_cast<size_t>(mti) < mutTracks.size()) {
                                    auto& mtr = mutTracks[static_cast<size_t>(mti)];
                                    if (mki >= 0 && static_cast<size_t>(mki) < mtr.keys.size()) {
                                        mtr.keys[static_cast<size_t>(mki)].frame = std::clamp(mtr.keys[static_cast<size_t>(mki)].frame + dFrame, tl.startFrame, tl.endFrame);
                                        mtr.keys[static_cast<size_t>(mki)].value += dVal;
                                    }
                                }
                            }
                            for (auto& mtr : mutTracks) {
                                std::sort(mtr.keys.begin(), mtr.keys.end(), [](const Keyframe& a, const Keyframe& b) { return a.frame < b.frame; });
                                mtr.recomputeAutoTangents();
                            }
                            scene.animation().evaluateIntoScene(scene, tl.currentFrame);
                        } else if (curvesSelTrack_ >= 0 && static_cast<size_t>(curvesSelTrack_) < mutTracks.size()) {
                            auto& tr = mutTracks[static_cast<size_t>(curvesSelTrack_)];
                            if (curvesSelKey_ >= 0 && static_cast<size_t>(curvesSelKey_) < tr.keys.size()) {
                                auto& kf = tr.keys[static_cast<size_t>(curvesSelKey_)];
                                if (curvesDragKind_ == 1u) {
                                    const f64 nf = std::clamp(std::round(xToFrame(input.mouseX)), tl.startFrame, tl.endFrame);
                                    const f64 nv = yToVal(input.mouseY);
                                    kf.frame = nf;
                                    kf.value = nv;
                                    const f64 targetF = nf;
                                    const f64 targetV = nv;
                                    std::sort(tr.keys.begin(), tr.keys.end(),
                                              [](const Keyframe& a, const Keyframe& b) { return a.frame < b.frame; });
                                    for (size_t ki = 0; ki < tr.keys.size(); ++ki) {
                                        if (std::abs(tr.keys[ki].frame - targetF) < 1e-6 &&
                                            std::abs(tr.keys[ki].value - targetV) < 1e-6) {
                                            curvesSelKey_ = static_cast<i32>(ki);
                                            break;
                                        }
                                    }
                                    tr.recomputeAutoTangents();
                                } else if (curvesDragKind_ == 2u) {
                                    kf.autoTangent = false;
                                    kf.inTangent.x = std::min(-0.1, xToFrame(input.mouseX) - kf.frame);
                                    kf.inTangent.y = yToVal(input.mouseY) - kf.value;
                                } else if (curvesDragKind_ == 3u) {
                                    kf.autoTangent = false;
                                    kf.outTangent.x = std::max(0.1, xToFrame(input.mouseX) - kf.frame);
                                    kf.outTangent.y = yToVal(input.mouseY) - kf.value;
                                }
                                scene.animation().evaluateIntoScene(scene, tl.currentFrame);
                            }
                        }
                    } else {
                        // Commit single Undo transaction preserving current playhead
                        const auto afterTracks  = scene.animation().tracks();
                        const auto beforeTracks = curvesBeforeTracks_;
                        HistoryEntry he{};
                        he.label = "Edit Animation Curve";
                        HistoryCustomOp op{};
                        op.approxBytes = (beforeTracks.size() + afterTracks.size()) * 128u;
                        op.undoFn = [s = &scene, beforeTracks]() {
                            s->animation().tracksMut() = beforeTracks;
                            s->animation().evaluateIntoScene(*s, s->animation().timeline().currentFrame);
                        };
                        op.redoFn = [s = &scene, afterTracks]() {
                            s->animation().tracksMut() = afterTracks;
                            s->animation().evaluateIntoScene(*s, s->animation().timeline().currentFrame);
                        };
                        he.ops.push_back(std::move(op));
                        scene.commitHistory(std::move(he));
                        curvesDragKind_ = 0u;
                        curvesBeforeTracks_.clear();
                    }
                }

                // Draw curves, keyframes & Bezier tangent handles
                const auto& drawTracks = scene.animation().tracks();
                for (size_t ti = 0; ti < drawTracks.size(); ++ti) {
                    const auto& tr = drawTracks[ti];
                    if (tr.targetGuid != gSel || tr.keys.empty() || !trackMatchesMask(tr)) continue;
                    const u32 chIdx = static_cast<u32>(tr.channel);
                    const u32 col = (tr.channel == AnimChannelKind::CustomProperty)
                                        ? packRgba8(92, 226, 214, 240)
                                        : ((chIdx % 3 == 0) ? palette::kAxisX
                                                            : (chIdx % 3 == 1 ? palette::kAxisY : palette::kAxisZ));
                    constexpr u32 kSteps = 72;
                    Vec2f prev{};
                    for (u32 s = 0; s <= kSteps; ++s) {
                        const f64 f = tl.startFrame + spanF * (static_cast<f64>(s) / kSteps);
                        const Vec2f pt{frameToX(f), valToY(tr.evaluate(f))};
                        if (s > 0) uiRenderer.pushLine(prev, pt, cr, 1.5f * sc, col);
                        prev = pt;
                    }
                    for (size_t ki = 0; ki < tr.keys.size(); ++ki) {
                        const auto& kf = tr.keys[ki];
                        bool isSelKey = (static_cast<i32>(ti) == curvesSelTrack_ &&
                                         static_cast<i32>(ki) == curvesSelKey_);
                        if (!isSelKey) {
                            for (const auto& mk : curvesMultiSel_) {
                                if (mk.first == static_cast<i32>(ti) && mk.second == static_cast<i32>(ki)) { isSelKey = true; break; }
                            }
                        }
                        const Vec2f kp{frameToX(kf.frame), valToY(kf.value)};
                        if (isSelKey && kf.interp == InterpMode::CubicBezier) {
                            const Vec2f inPx{frameToX(kf.frame + kf.inTangent.x), valToY(kf.value + kf.inTangent.y)};
                            const Vec2f outPx{frameToX(kf.frame + kf.outTangent.x), valToY(kf.value + kf.outTangent.y)};
                            const u32 hCol = packRgba8(120, 232, 255, 230);
                            uiRenderer.pushLine(kp, inPx, cr, 1.2f * sc, hCol);
                            uiRenderer.pushLine(kp, outPx, cr, 1.2f * sc, hCol);
                            const f32 hs = 3.0f * sc;
                            uiRenderer.pushRect({inPx.x - hs, inPx.y - hs, inPx.x + hs, inPx.y + hs}, cr,
                                                packRgba8(140, 240, 255, 255), hs, palette::kBgBlack, 1.0f);
                            uiRenderer.pushRect({outPx.x - hs, outPx.y - hs, outPx.x + hs, outPx.y + hs}, cr,
                                                packRgba8(140, 240, 255, 255), hs, palette::kBgBlack, 1.0f);
                        }
                        const f32 ks = (isSelKey ? 4.5f : 3.5f) * sc;
                        const u32 kFill = isSelKey ? packRgba8(255, 255, 255, 255) : palette::kAnimKeyed;
                        uiRenderer.pushRect({kp.x - ks, kp.y - ks, kp.x + ks, kp.y + ks}, cr,
                                            kFill, 1.0f, palette::kBgBlack, 1.0f);
                    }
                }
            }

            // Playhead line
            const f32 phX = cr.x + static_cast<f32>((tl.currentFrame - tl.startFrame) / spanF) * usableW;
            uiRenderer.pushLine({phX, cr.y}, {phX, cr.w}, cr, 1.5f * sc, palette::kTabTopLine);

            if (timelineDragging_) {
                if (input.leftDown) {
                    const f64 t = std::clamp(static_cast<f64>(input.mouseX - cr.x) / std::max<f64>(cr.z - cr.x, 1.0), 0.0, 1.0);
                    scene.animation().timeline().currentFrame = std::round(tl.startFrame + t * spanF);
                    scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
                } else {
                    timelineDragging_ = false;
                }
            }
        } else {
            // --- Interactive 2D Y(X) Phase Editor & Interactive 3D Z(X,Y) Shaded Surface View ---
            const f32 cw = std::max(1.0f, cr.z - cr.x);
            const f32 ch = std::max(1.0f, cr.w - cr.y);
            const f32 cx = (cr.x + cr.z) * 0.5f;
            const f32 cy = (cr.y + cr.w) * 0.5f;
            uiRenderer.pushLine({cr.x, cy}, {cr.z, cy}, cr, 1.0f, packRgba8(0x26, 0x26, 0x26, 255));
            uiRenderer.pushLine({cx, cr.y}, {cx, cr.w}, cr, 1.0f, packRgba8(0x26, 0x26, 0x26, 255));

            if (hasSel) {
                const auto* tx = scene.animation().findTrack(gSel, AnimChannelKind::PosX);
                const auto* ty = scene.animation().findTrack(gSel, AnimChannelKind::PosY);
                const auto* tz = scene.animation().findTrack(gSel, AnimChannelKind::PosZ);
                const Vec3d baseT = scene.localTransforms()[scene.toDense(sel)].translationVec();
                auto samplePos = [&](f64 f) -> Vec3d {
                    return {
                        (tx && !tx->keys.empty()) ? tx->evaluate(f) : baseT.x,
                        (ty && !ty->keys.empty()) ? ty->evaluate(f) : baseT.y,
                        (tz && !tz->keys.empty()) ? tz->evaluate(f) : baseT.z,
                    };
                };

                constexpr u32 kSamples = 96;
                std::vector<Vec2d> pts2;
                pts2.reserve(kSamples + 1);
                const f64 cYaw = std::cos(curves3dYaw_), sYaw = std::sin(curves3dYaw_);
                const f64 cPit = std::cos(curves3dPitch_), sPit = std::sin(curves3dPitch_);
                auto projectPt = [&](Vec3d p) -> Vec2d {
                    if (curvesViewMode_ == 1u) return {p.x, p.y};
                    // Interactive 3D orbitable projection of Z(X,Y)
                    const f64 rx = p.x * cYaw - p.z * sYaw;
                    const f64 rz = p.x * sYaw + p.z * cYaw;
                    const f64 ry = p.y * cPit - rz * sPit;
                    return {rx, ry};
                };
                f64 mnX = 1e30, mxX = -1e30, mnY = 1e30, mxY = -1e30;
                f64 mnZ = 1e30, mxZ = -1e30;
                for (u32 s = 0; s <= kSamples; ++s) {
                    const f64 f = tl.startFrame + spanF * (static_cast<f64>(s) / kSamples);
                    const Vec3d sp3 = samplePos(f);
                    const Vec2d q = projectPt(sp3);
                    pts2.push_back(q);
                    mnX = std::min(mnX, q.x); mxX = std::max(mxX, q.x);
                    mnY = std::min(mnY, q.y); mxY = std::max(mxY, q.y);
                    mnZ = std::min(mnZ, sp3.y); mxZ = std::max(mxZ, sp3.y);
                }
                const f64 spanX = std::max(mxX - mnX, 1e-2);
                const f64 spanY = std::max(mxY - mnY, 1e-2);
                const f64 midX = 0.5 * (mnX + mxX);
                const f64 midY2 = 0.5 * (mnY + mxY);
                const f64 fitScale = std::min((cw - 32.0f * sc) / spanX, (ch - 28.0f * sc) / spanY);
                auto toPx = [&](Vec2d q) -> Vec2f {
                    return {
                        cx + static_cast<f32>((q.x - midX) * fitScale),
                        cy - static_cast<f32>((q.y - midY2) * fitScale),
                    };
                };
                auto pxTo2D = [&](f32 px, f32 py) -> Vec2d {
                    return {
                        midX + static_cast<f64>(px - cx) / std::max(fitScale, 1e-4),
                        midY2 - static_cast<f64>(py - cy) / std::max(fitScale, 1e-4),
                    };
                };

                // In 3D Z(X,Y) mode, draw shaded triangulated height ribbon/surface beneath the trajectory!
                if (curvesViewMode_ == 2u) {
                    const f64 zSpan = std::max(mxZ - mnZ, 1e-3);
                    const u32 gridN = 16u;
                    for (u32 gi = 0; gi < gridN; ++gi) {
                        const f64 f0 = tl.startFrame + spanF * (static_cast<f64>(gi) / gridN);
                        const f64 f1 = tl.startFrame + spanF * (static_cast<f64>(gi + 1u) / gridN);
                        const Vec3d p0 = samplePos(f0);
                        const Vec3d p1 = samplePos(f1);
                        const Vec3d b0{p0.x, mnZ, p0.z};
                        const Vec3d b1{p1.x, mnZ, p1.z};
                        const f32 hFrac = static_cast<f32>(std::clamp((0.5 * (p0.y + p1.y) - mnZ) / zSpan, 0.0, 1.0));
                        const u32 surfCol = packRgba8Float(0.18f + 0.45f * hFrac, 0.52f + 0.30f * (1.0f - hFrac), 0.78f - 0.35f * hFrac, 0.28f);
                        const Vec2f q0 = toPx(projectPt(p0)), q1 = toPx(projectPt(p1));
                        const Vec2f qb0 = toPx(projectPt(b0)), qb1 = toPx(projectPt(b1));
                        uiRenderer.pushTriangle(q0, q1, qb1, cr, surfCol);
                        uiRenderer.pushTriangle(q0, qb1, qb0, cr, surfCol);
                        uiRenderer.pushLine(qb0, qb1, cr, 1.0f, packRgba8(90, 120, 150, 110));
                        uiRenderer.pushLine(q0, qb0, cr, 0.8f, packRgba8(90, 120, 150, 90));
                    }
                }

                const u32 curveCol = (curvesViewMode_ == 1u) ? packRgba8(255, 186, 72, 235) : packRgba8(92, 226, 214, 235);
                for (u32 s = 0; s < kSamples; ++s) {
                    uiRenderer.pushLine(toPx(pts2[s]), toPx(pts2[s + 1]), cr, 1.8f * sc, curveCol);
                }
                const auto kFrames = scene.animation().collectKeyFrames(gSel);
                for (f64 kf : kFrames) {
                    const Vec2f kp = toPx(projectPt(samplePos(kf)));
                    const f32 ks = (curvesDragKind_ == 4u && std::abs(kf - curves2dDragFrame_) < 1e-4) ? (5.0f * sc) : (3.8f * sc);
                    uiRenderer.pushRect({kp.x - ks, kp.y - ks, kp.x + ks, kp.y + ks}, cr,
                                        palette::kAnimKeyed, 1.0f, palette::kBgBlack, 1.0f);
                }
                const Vec2f curPx = toPx(projectPt(samplePos(tl.currentFrame)));
                const f32 cs = 4.5f * sc;
                uiRenderer.pushRect({curPx.x - cs, curPx.y - cs, curPx.x + cs, curPx.y + cs}, cr,
                                    packRgba8(255, 255, 255, 255), cs, palette::kBgBlack, 1.0f);
                uiRenderer.pushText(curvesViewMode_ == 1u ? "2D Y(X) · drag keys to edit" : "3D Z(X,Y) · drag to orbit",
                                    cr.x + 6.0f * sc, cr.y + 4.0f * sc, cr, FontKind::Mono, 11.0f * sc, palette::kTextDim);

                // Interactive editing in 2D Y(X) (drag keyframe to edit PosX & PosY!) and 3D Z(X,Y) (drag to orbit!)
                if (input.leftJustPressed && insideRect(input.mouseX, input.mouseY, cr) && !menuOpen_) {
                    bool hitKey2d = false;
                    if (curvesViewMode_ == 1u) {
                        for (f64 kf : kFrames) {
                            const Vec2f kp = toPx(projectPt(samplePos(kf)));
                            if (std::hypot(input.mouseX - kp.x, input.mouseY - kp.y) <= 10.0f * sc) {
                                curvesDragKind_     = 4u;
                                curves2dDragFrame_  = kf;
                                curvesBeforeTracks_ = scene.animation().tracks();
                                hitKey2d            = true;
                                break;
                            }
                        }
                    }
                    if (!hitKey2d) {
                        if (curvesViewMode_ == 2u) curvesDragKind_ = 5u;
                        else                       timelineDragging_ = true;
                    }
                }
                if (curvesDragKind_ == 4u) {
                    if (input.keyPressed == VK_ESCAPE) {
                        scene.animation().tracksMut() = curvesBeforeTracks_;
                        scene.animation().evaluateIntoScene(scene, tl.currentFrame);
                        curvesDragKind_ = 0u;
                        curvesBeforeTracks_.clear();
                    } else if (input.leftDown) {
                        const Vec2d v2 = pxTo2D(input.mouseX, input.mouseY);
                        scene.animation().setKey(gSel, AnimChannelKind::PosX, curves2dDragFrame_, v2.x);
                        scene.animation().setKey(gSel, AnimChannelKind::PosY, curves2dDragFrame_, v2.y);
                        scene.animation().evaluateIntoScene(scene, tl.currentFrame);
                    } else {
                        const auto beforeT = curvesBeforeTracks_;
                        const auto afterT  = scene.animation().tracks();
                        HistoryEntry he{}; he.label = "Edit 2D Curve Key";
                        HistoryCustomOp op{}; op.approxBytes = (beforeT.size() + afterT.size()) * 128u;
                        op.undoFn = [s = &scene, beforeT]() { s->animation().tracksMut() = beforeT; s->animation().evaluateIntoScene(*s, s->animation().timeline().currentFrame); };
                        op.redoFn = [s = &scene, afterT]()  { s->animation().tracksMut() = afterT;  s->animation().evaluateIntoScene(*s, s->animation().timeline().currentFrame); };
                        he.ops.push_back(std::move(op));
                        scene.commitHistory(std::move(he));
                        curvesDragKind_ = 0u;
                        curvesBeforeTracks_.clear();
                    }
                } else if (curvesDragKind_ == 5u) {
                    if (input.leftDown) {
                        curves3dYaw_   += input.mouseDeltaX * 0.01f;
                        curves3dPitch_  = std::clamp(curves3dPitch_ + input.mouseDeltaY * 0.01f, -1.4f, 1.4f);
                    } else {
                        curvesDragKind_ = 0u;
                    }
                }
            }
            if (timelineDragging_) {
                if (input.leftDown) {
                    const f64 t = std::clamp(static_cast<f64>(input.mouseX - cr.x) / std::max<f64>(cr.z - cr.x, 1.0), 0.0, 1.0);
                    scene.animation().timeline().currentFrame = std::round(tl.startFrame + t * spanF);
                    scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
                } else {
                    timelineDragging_ = false;
                }
            }
        }
    }

    if (browserMarqueeActive_) {
        const Vec4f mr{
            std::min(browserMarqueeStartX_, input.mouseX),
            std::min(browserMarqueeStartY_, input.mouseY),
            std::max(browserMarqueeStartX_, input.mouseX),
            std::max(browserMarqueeStartY_, input.mouseY)
        };
        uiRenderer.pushRect(mr, lastBrowserRect_, packRgba8(0x63, 0x94, 0xFF, 38), 0.0f, packRgba8(0x63, 0x94, 0xFF, 230), 1.0f);
    }

    // 8.6 Drag Ghosts (#dragInfo for Material / Texture / Curvature drag!)
    if (assetDragging_) {
        if (assetDragKind_ == DragAssetKind::Material && assetDragMatIdx_ < scene.materials().size()) {
            const f32 rad = 26.5f * sc;
            const Vec4f gr{input.mouseX - rad, input.mouseY - rad, input.mouseX + rad, input.mouseY + rad};
            const u32 colAsset = scene.materials()[assetDragMatIdx_].mapAssets[kMapColor];
            const u32 colSrv   = (colAsset != kInvalidU32) ? matSys.textureSrvForAsset(scene, colAsset) : kInvalidU32;
            uiRenderer.pushMaterialSphere(gr, fullClip, scene.materials()[assetDragMatIdx_], colSrv);
        } else if (assetDragKind_ == DragAssetKind::Texture && assetDragTexSrv_ != kInvalidU32) {
            const f32 hs = 28.0f * sc;
            uiRenderer.pushTextureRect({input.mouseX - hs, input.mouseY - hs, input.mouseX + hs, input.mouseY + hs},
                                       fullClip, assetDragTexSrv_, 2.0f, palette::kMatCardSel, 1.0f, packRgba8(255, 255, 255, 215));
        } else if (assetDragKind_ == DragAssetKind::Curvature) {
            const f32 hs = 16.0f * sc;
            uiRenderer.pushIcon(IconId::CurvatureShader, {input.mouseX - hs, input.mouseY - hs, input.mouseX + hs, input.mouseY + hs},
                                fullClip, 0.85f);
        } else if (assetDragKind_ == DragAssetKind::QuadPatch) {
            const f32 hs = 16.0f * sc;
            uiRenderer.pushIcon(IconId::QuadPatchShader, {input.mouseX - hs, input.mouseY - hs, input.mouseX + hs, input.mouseY + hs},
                                fullClip, 0.85f);
        }
    }

    // -------------------------------------------------------------------------
    // 9. Handle Mouse Wheel: Numeric Field Nudge, Doc Scroll, Browser & Panel Scroll
    // -------------------------------------------------------------------------
    if (std::abs(input.wheelDelta) > 1e-4f && !menuOpen_) {
        const u32 hovAct = yoga.hoveredAction();
        if (hovAct >= kActNumEditBase && hovAct < kActNumEditBase + 160u) {
            const u32 fid = hovAct - kActNumEditBase;
            const f64 cur = getCurrentNumericValue(scene, gizmo.coordSpace(), gizmo.pivotEdit(), fid, state, meshes, compSel);
            const f64 mult = input.shiftDown ? 10.0 : ((input.ctrlDown || input.altDown) ? 0.1 : 1.0);
            const f64 step = numericWheelArrowStep(fid, cur, displayUnitScale(displayUnit_)) * mult;
            const f64 nextVal = cur + (input.wheelDelta > 0.0f ? step : -step);
            if (fid >= kPosX && fid <= kSclZ) {
                applyCoordField(scene, bus, gizmo.coordSpace(), gizmo.pivotEdit(), fid, nextVal, true, meshes, compSel);
            } else if (isMaterialField(fid)) {
                applyMaterialField(scene, bus, fid, nextVal, true);
            } else {
                const EditorHostEvent ev = applyLightOrGenField(scene, fid, nextVal, true);
                if (ev != EditorHostEvent::None) hostEvent = ev;
            }
            if (editFieldId_ == fid) {
                editStartValue_ = nextVal;
                editBuffer_     = fmtCompact(nextVal, 4);
                editCaret_      = editBuffer_.size();
                editDirty_      = false;
            }
        } else if (input.mouseInside && showDoc_ && insideRect(input.mouseX, input.mouseY, lastDocBodyRect_)) {
            docScrollLine_ = std::max(0, docScrollLine_ - static_cast<i32>(std::round(input.wheelDelta * 3.0f)));
        } else if (input.mouseInside && insideRect(input.mouseX, input.mouseY, lastBrowserRect_)) {
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const f64 maxScroll = std::max(0.0, static_cast<f64>(totalRows) - static_cast<f64>(browserVisibleRows_));
            browserScrollRows_ = std::clamp(browserScrollRows_ - static_cast<f64>(input.wheelDelta) * 3.0, 0.0, maxScroll);
        } else if (input.mouseInside && insideRect(input.mouseX, input.mouseY, lastPanelsRect_)) {
            const f32 step = input.wheelDelta * 36.0f;
            if (activeTab_ == PanelTab::Materials) {
                matListScrollDip_ = std::max(0.0f, matListScrollDip_ - step);
            } else if (activeTab_ == PanelTab::Textures) {
                texGridScrollDip_ = std::max(0.0f, texGridScrollDip_ - step);
            } else {
                panelScrollDip_ = std::max(0.0f, panelScrollDip_ - step);
            }
        }
    }

    // -------------------------------------------------------------------------
    // 10. Handle Divider Dragging, Browser DnD, Asset DnD, Press & Click Actions
    // -------------------------------------------------------------------------
    const u32 actPressed = yoga.pressedAction();
    const u32 actClicked = yoga.clickedAction();
    const u32 actDbl     = yoga.doubleClickedAction();
    const u32 actRight   = yoga.rightClickedAction();

    // Blur-commit active numeric field if user presses anywhere outside that field (no writeback when untouched!)
    if (input.leftJustPressed && editFieldId_ != kNumNone && actPressed != kActNumEditBase + editFieldId_) {
        commitActiveNumericField(false);
    }

    // Start resizing #obWrap on #tabstrip non-button drag, or #frame-curves on divider drag
    if (input.leftJustPressed && !menuOpen_) {
        if (actPressed == 0 && insideRect(input.mouseX, input.mouseY, lastTabstripRect_)) {
            treeResizing_     = true;
            treeResizeStartY_ = input.mouseY;
            treeResizeStartH_ = treeHeightDip_;
        } else if (showCurves_ && curvesDividerNode && insideRect(input.mouseX, input.mouseY, yoga.nodeRectPx(curvesDividerNode))) {
            curvesResizing_     = true;
            curvesResizeStartY_ = input.mouseY;
            curvesResizeStartH_ = curvesHeightDip_;
        }
    }

    // Dismiss popup menu if clicking outside it
    if (menuOpen_ && (input.leftJustPressed || input.rightClicked) &&
        !insideRect(input.mouseX, input.mouseY, lastMenuRect_)) {
        closeContextMenu();
    }

    // Start Press Gestures (Scrubbing, HSL bars, Camera drag-down, Tree paint, Browser DnD, Asset DnD)
    if (actPressed != 0 && !menuOpen_) {
        if (actPressed == kActCamBtn) {
            camBtnPressed_ = true;
            camBtnPressY_  = input.mouseY;
        } else if (actPressed >= kActHslBarBase && actPressed < kActHslBarBase + 3u) {
            const int ax = static_cast<int>(actPressed - kActHslBarBase);
            if (activeMaterial_ < scene.materials().size()) {
                hslBarDragging_  = ax;
                hslDragStartX_   = input.mouseX;
                hslDragStartY_   = input.mouseY;
                hslDragMoved_    = false;
                hslBeforeMat_    = scene.materials()[activeMaterial_];
                hslDragStartVal_ = (ax == 0) ? hslBeforeMat_.h : (ax == 1 ? hslBeforeMat_.s : hslBeforeMat_.l);
            }
        } else if (actPressed >= kActNumScrubBase && actPressed < kActNumScrubBase + 160u) {
            const u32 fid = actPressed - kActNumScrubBase;
            if (input.shiftDown) {
                // Shift+Click numeric label appends/opens its animation channel in Curves!
                if (fid >= kPosX && fid <= kPosZ)      curvesChannelMask_ |= 1u;
                else if (fid >= kRotX && fid <= kRotZ) curvesChannelMask_ |= 2u;
                else if (fid >= kSclX && fid <= kSclZ) curvesChannelMask_ |= 4u;
                showCurves_ = true;
                showToast("Appended channel to Curves");
            } else {
                scrubFieldId_     = fid;
                scrubStartMouseX_ = input.mouseX;
                scrubStartMouseY_ = input.mouseY;
                scrubStartValue_  = getCurrentNumericValue(scene, gizmo.coordSpace(), gizmo.pivotEdit(), fid, state, meshes, compSel);
                scrubLastValue_   = scrubStartValue_;
                if (fid == kMeshCreaseDeg) pendingCreaseBeforeDeg_ = static_cast<f32>(std::clamp(scrubStartValue_, 0.0, 180.0));
                scrubMutated_     = false;
                scrubEntity_      = scene.selectedEntity();
                scrubAffectsPivot_ = gizmo.pivotEdit();
                if (scrubEntity_.isValid() && scene.isAlive(scrubEntity_)) {
                    const u32 sl = scene.toDense(scrubEntity_);
                    scrubBeforeLocal_ = scene.localTransforms()[sl];
                    scrubBeforePivot_ = scene.localPivots()[sl];
                }
                if (isMaterialField(fid) && activeMaterial_ < scene.materials().size()) {
                    scrubBeforeMat_ = scene.materials()[activeMaterial_];
                }
            }
        } else if (actPressed == kActMatPreviewDrag && activeMaterial_ < scene.materials().size()) {
            assetDragKind_   = DragAssetKind::Material;
            assetDragging_   = false;
            assetDragStartX_ = input.mouseX;
            assetDragStartY_ = input.mouseY;
            assetDragMatIdx_ = activeMaterial_;
        } else if (actPressed >= kActMatCardBase && actPressed < kActMatCardBase + 2000u) {
            const u32 mi = actPressed - kActMatCardBase;
            if (mi < scene.materials().size()) {
                assetDragKind_   = DragAssetKind::Material;
                assetDragging_   = false;
                assetDragStartX_ = input.mouseX;
                assetDragStartY_ = input.mouseY;
                assetDragMatIdx_ = mi;
            }
        } else if (actPressed >= kActMatSlotBase && actPressed < kActMatSlotBase + 8u) {
            const u32 slotIdx = actPressed - kActMatSlotBase;
            if (activeMaterial_ < scene.materials().size()) {
                const u32 ai = scene.materials()[activeMaterial_].mapAssets[slotIdx];
                if (ai != kInvalidU32 && ai < scene.textureAssets().size()) {
                    assetDragKind_        = DragAssetKind::Texture;
                    assetDragging_        = false;
                    assetDragStartX_      = input.mouseX;
                    assetDragStartY_      = input.mouseY;
                    assetDragTexAssetIdx_ = ai;
                    assetDragTexPath_     = scene.textureAssets()[ai].path;
                    assetDragTexSrv_      = matSys.textureSrvForAsset(scene, ai);
                }
            }
        } else if (actPressed >= kActTexCardBase && actPressed < kActTexCardBase + 500u) {
            const u32 ci = actPressed - kActTexCardBase;
            assetDragKind_        = DragAssetKind::Texture;
            assetDragging_        = false;
            assetDragStartX_      = input.mouseX;
            assetDragStartY_      = input.mouseY;
            assetDragTexPath_.clear();
            assetDragTexAssetIdx_ = kInvalidU32;
            assetDragTexSrv_      = kInvalidU32;
            if (ci < sceneTexAssetIndices.size()) {
                const u32 ai = sceneTexAssetIndices[ci];
                assetDragTexAssetIdx_ = ai;
                assetDragTexSrv_ = matSys.textureSrvForAsset(scene, ai);
                if (ai < scene.textureAssets().size()) assetDragTexPath_ = scene.textureAssets()[ai].path;
            } else {
                const u32 libIdx = ci - static_cast<u32>(sceneTexAssetIndices.size());
                if (libIdx < texLibNodes.size()) {
                    assetDragTexPath_ = texLibNodes[libIdx].first;
                    assetDragTexSrv_  = matSys.standaloneTextureSrv(assetDragTexPath_.string());
                }
            }
        } else if (actPressed == kActShaderCurv) {
            assetDragKind_   = DragAssetKind::Curvature;
            assetDragging_   = false;
            assetDragStartX_ = input.mouseX;
            assetDragStartY_ = input.mouseY;
        } else if (actPressed == kActShaderQuadPatch) {
            assetDragKind_   = DragAssetKind::QuadPatch;
            assetDragging_   = false;
            assetDragStartX_ = input.mouseX;
            assetDragStartY_ = input.mouseY;
        } else if (actPressed >= kActRowShowBase && actPressed < kActRowShowBase + 100000u) {
            const u32 off = actPressed - kActRowShowBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                const EntityId eid = scene.entityIds()[sl];
                treePainting_      = true;
                treePaintIsEnable_ = false;
                treePaintVal_      = (scene.flags()[sl] & kEntityVisible) == 0;
                treePaintSeen_.clear();
                treePaintSeen_.insert(eid.raw);
                scene.setVisibleWithUndo(eid, treePaintVal_);
            }
        } else if (actPressed >= kActRowEnableBase && actPressed < kActRowEnableBase + 100000u) {
            const u32 off = actPressed - kActRowEnableBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                const EntityId eid = scene.entityIds()[sl];
                treePainting_      = true;
                treePaintIsEnable_ = true;
                treePaintVal_      = (scene.flags()[sl] & kEntityEnabled) == 0;
                treePaintSeen_.clear();
                treePaintSeen_.insert(eid.raw);
                scene.setEnabledWithUndo(eid, treePaintVal_);
            }
        } else if (actPressed >= kActRowSelectBase && actPressed < kActRowSelectBase + 100000u) {
            if (input.altDown) {
                browserMarqueeActive_  = true;
                browserMarqueeStartX_  = input.mouseX;
                browserMarqueeStartY_  = input.mouseY;
                browserMarqueeAdd_     = input.shiftDown;
                browserMarqueeToggle_  = input.ctrlDown;
                browserMarqueePrevSel_ = scene.selectedEntities();
            } else {
                const u32 off = actPressed - kActRowSelectBase;
                const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
                const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
                if (firstRow + off < totalRows) {
                    const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                    browserDragEntity_ = scene.entityIds()[sl];
                    browserDragStartX_ = input.mouseX;
                    browserDragStartY_ = input.mouseY;
                    browserDragging_   = false;
                    browserDropRowOff_ = kInvalidU32;
                    browserDropToRoot_ = false;
                }
            }
        }
    }

    // Start Objects Browser rectangle marquee when dragging inside empty space of #obWrap!
    if (input.leftJustPressed && !browserMarqueeActive_ && !browserDragEntity_.isValid() && !treePainting_ &&
        actPressed == 0 && insideRect(input.mouseX, input.mouseY, lastBrowserRect_)) {
        browserMarqueeActive_  = true;
        browserMarqueeStartX_  = input.mouseX;
        browserMarqueeStartY_  = input.mouseY;
        browserMarqueeAdd_     = input.shiftDown;
        browserMarqueeToggle_  = input.ctrlDown;
        browserMarqueePrevSel_ = scene.selectedEntities();
    }

    // Update Objects Browser rectangle marquee selection (live engine owner selection + Escape restores prior selection!)
    if (browserMarqueeActive_) {
        if (input.keyPressed == VK_ESCAPE) {
            scene.setSelection(browserMarqueePrevSel_);
            browserMarqueeActive_ = false;
            browserMarqueePrevSel_.clear();
        } else {
            const f32 y0 = std::min(browserMarqueeStartY_, input.mouseY);
            const f32 y1 = std::max(browserMarqueeStartY_, input.mouseY);
            const f32 x0 = std::min(browserMarqueeStartX_, input.mouseX);
            const f32 x1 = std::max(browserMarqueeStartX_, input.mouseX);
            if ((y1 - y0) > 3.0f || (x1 - x0) > 3.0f) {
                const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
                const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
                std::vector<EntityId> nextSel;
                if (browserMarqueeAdd_ || browserMarqueeToggle_) nextSel = browserMarqueePrevSel_;
                for (const auto& [off, r] : lastVisibleRowRects_) {
                    if (r.w < y0 || r.y > y1) continue;
                    if (firstRow + off >= totalRows) continue;
                    const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                    const EntityId eid = scene.entityIds()[sl];
                    auto it = std::find(nextSel.begin(), nextSel.end(), eid);
                    if (browserMarqueeToggle_) {
                        if (it != nextSel.end()) nextSel.erase(it);
                        else nextSel.push_back(eid);
                    } else if (it == nextSel.end()) {
                        nextSel.push_back(eid);
                    }
                }
                scene.setSelection(nextSel);
            }
            if (!input.leftDown) {
                browserMarqueeActive_ = false;
                browserMarqueePrevSel_.clear();
            }
        }
    }

    // Update Asset Drag (Material / Texture / Curvature) & Handle Drop! (Escape cancels cleanly!)
    if (assetDragKind_ != DragAssetKind::None) {
        if (input.keyPressed == VK_ESCAPE) {
            assetDragKind_        = DragAssetKind::None;
            assetDragging_        = false;
            assetDragTexAssetIdx_ = kInvalidU32;
        } else if (input.leftDown) {
            if (!assetDragging_ && std::hypot(input.mouseX - assetDragStartX_, input.mouseY - assetDragStartY_) > 4.0f) {
                assetDragging_ = true;
            }
        } else {
            if (assetDragging_) {
                // Check drop onto Objects Browser row
                EntityId dropRowEnt = EntityId::invalid();
                const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
                const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
                if (insideRect(input.mouseX, input.mouseY, lastBrowserRect_)) {
                    for (const auto& [off, r] : lastVisibleRowRects_) {
                        if (insideRect(input.mouseX, input.mouseY, r) && firstRow + off < totalRows) {
                            const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                            dropRowEnt = scene.entityIds()[sl];
                            break;
                        }
                    }
                }
                const bool droppedInVp = insideRect(input.mouseX, input.mouseY, vpRect);

                if (assetDragKind_ == DragAssetKind::Material) {
                    activeMaterial_ = assetDragMatIdx_;
                    if (dropRowEnt.isValid()) {
                        const EntityId arr[1] = {dropRowEnt};
                        scene.setEntityMaterialWithUndo(arr, activeMaterial_);
                    } else if (droppedInVp) {
                        pendingDropPx_ = {input.mouseX, input.mouseY};
                        hostEvent      = EditorHostEvent::AssignMaterialAtViewport;
                    }
                } else if (assetDragKind_ == DragAssetKind::Texture && (assetDragTexAssetIdx_ != kInvalidU32 || !assetDragTexPath_.empty())) {
                    // Check drop onto ANY Material Editor texture slot (supports embedded HASH assets & slot-to-slot copy!)
                    bool droppedSlot = false;
                    if (activeTab_ == PanelTab::MatEditor) {
                        for (u32 s = 0; s < 8; ++s) {
                            if (insideRect(input.mouseX, input.mouseY, lastMatTexSlotRects_[s])) {
                                activeMapSlot_ = s;
                                if (assetDragTexAssetIdx_ != kInvalidU32 && assetDragTexAssetIdx_ < scene.textureAssets().size()) {
                                    ensureEditableMaterial(scene, bus);
                                    scene.setMaterialMapAssetWithUndo(activeMaterial_, s, assetDragTexAssetIdx_);
                                } else {
                                    pendingTexturePath_ = assetDragTexPath_;
                                    hostEvent           = EditorHostEvent::ApplyLibraryTexture;
                                }
                                droppedSlot = true;
                                break;
                            }
                        }
                    }
                    if (!droppedSlot && dropRowEnt.isValid()) {
                        scene.selectSingle(dropRowEnt);
                        activeMapSlot_ = kMapColor;
                        if (assetDragTexAssetIdx_ != kInvalidU32 && assetDragTexAssetIdx_ < scene.textureAssets().size()) {
                            const u32 sl = scene.toDense(dropRowEnt);
                            if (scene.materialIds()[sl] < scene.materials().size()) activeMaterial_ = scene.materialIds()[sl];
                            else activeMaterial_ = 0u;
                            ensureEditableMaterial(scene, bus);
                            scene.setMaterialMapAssetWithUndo(activeMaterial_, kMapColor, assetDragTexAssetIdx_);
                        } else {
                            pendingTexturePath_ = assetDragTexPath_;
                            hostEvent           = EditorHostEvent::ApplyLibraryTexture;
                        }
                    } else if (!droppedSlot && droppedInVp && !assetDragTexPath_.empty()) {
                        pendingDropPx_      = {input.mouseX, input.mouseY};
                        pendingTexturePath_ = assetDragTexPath_;
                        hostEvent           = EditorHostEvent::AssignTextureAtViewport;
                    }
                } else if (assetDragKind_ == DragAssetKind::Curvature) {
                    if (dropRowEnt.isValid()) {
                        scene.selectSingle(dropRowEnt);
                        hostEvent = EditorHostEvent::CurvatureAttachToggle;
                    } else if (droppedInVp) {
                        pendingDropPx_ = {input.mouseX, input.mouseY};
                        hostEvent      = EditorHostEvent::ApplyCurvatureAtViewport;
                    }
                } else if (assetDragKind_ == DragAssetKind::QuadPatch) {
                    if (dropRowEnt.isValid()) {
                        scene.selectSingle(dropRowEnt);
                        hostEvent = EditorHostEvent::QuadPatchAttachToggle;
                    } else if (droppedInVp) {
                        pendingDropPx_ = {input.mouseX, input.mouseY};
                        hostEvent      = EditorHostEvent::ApplyQuadPatchAtViewport;
                    }
                }
            }
            assetDragKind_        = DragAssetKind::None;
            assetDragging_        = false;
            assetDragTexAssetIdx_ = kInvalidU32;
        }
    }

    // Update Objects Browser Drag-and-Drop (Reparent OR drop onto Object Reference slot! Escape cancels!)
    if (browserDragEntity_.isValid()) {
        if (input.keyPressed == VK_ESCAPE) {
            browserDragEntity_ = EntityId::invalid();
            browserDragging_   = false;
            browserDropRowOff_ = kInvalidU32;
            browserDropZone_   = 0;
            browserDropToRoot_ = false;
        } else if (input.leftDown) {
            if (!browserDragging_ && std::hypot(input.mouseX - browserDragStartX_, input.mouseY - browserDragStartY_) > 4.0f) {
                browserDragging_ = true;
            }
            if (browserDragging_) {
                browserDropRowOff_ = kInvalidU32;
                browserDropZone_   = 0;
                browserDropToRoot_ = false;
                if (insideRect(input.mouseX, input.mouseY, lastBrowserRect_)) {
                    for (const auto& [off, r] : lastVisibleRowRects_) {
                        if (insideRect(input.mouseX, input.mouseY, r)) {
                            browserDropRowOff_ = off;
                            const f32 relY = (input.mouseY - r.y) / std::max(r.w - r.y, 1.0f);
                            browserDropZone_ = (relY < 0.25f) ? -1 : ((relY > 0.75f) ? 1 : 0);
                            break;
                        }
                    }
                    if (browserDropRowOff_ == kInvalidU32) browserDropToRoot_ = true;
                }
            }
        } else {
            if (browserDragging_ && scene.isAlive(browserDragEntity_)) {
                // Check drop onto Cloner/Instance/Target object-reference field in Attributes!
                if (lastRefDropOwner_.isValid() && scene.isAlive(lastRefDropOwner_) &&
                    insideRect(input.mouseX, input.mouseY, lastRefDropRect_) &&
                    browserDragEntity_ != lastRefDropOwner_) {
                    const Guid128 srcGuid = scene.guids()[scene.toDense(browserDragEntity_)];
                    const EntityKind ok = scene.kinds()[scene.toDense(lastRefDropOwner_)];
                    if (ok == EntityKind::Cloner) {
                        if (const auto* cp = scene.clonerParams(lastRefDropOwner_)) {
                            ClonerParams next = *cp; next.targetGuid = srcGuid;
                            scene.setClonerParams(lastRefDropOwner_, next, true);
                        }
                    } else if (ok == EntityKind::Instance) {
                        if (const auto* ip = scene.instanceParams(lastRefDropOwner_)) {
                            InstanceParams next = *ip; next.sourceGuid = srcGuid; next.externalFile.clear();
                            scene.setInstanceParams(lastRefDropOwner_, next, true);
                        }
                    } else if (ok == EntityKind::Target) {
                        if (const auto* tp = scene.targetParams(lastRefDropOwner_)) {
                            TargetParams next = *tp; next.targetGuid = srcGuid;
                            scene.setTargetParams(lastRefDropOwner_, next, true);
                        }
                    }
                } else if (browserDropRowOff_ != kInvalidU32) {
                    const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
                    const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
                    if (firstRow + browserDropRowOff_ < totalRows) {
                        const u32 sl = flatFastPath_ ? (firstRow + browserDropRowOff_) : treeRows_[firstRow + browserDropRowOff_].denseSlot;
                        const EntityId tgt = scene.entityIds()[sl];
                        if (tgt != browserDragEntity_) {
                            if (browserDropZone_ == 0) {
                                scene.reparentEntity(browserDragEntity_, tgt, true, true);
                            } else {
                                scene.reorderEntityRelativeTo(browserDragEntity_, tgt, browserDropZone_ > 0, true);
                            }
                            treeDirty_ = true;
                        }
                    }
                } else if (browserDropToRoot_) {
                    scene.reparentEntity(browserDragEntity_, EntityId::invalid(), true, true);
                    treeDirty_ = true;
                }
            }
            browserDragEntity_ = EntityId::invalid();
            browserDragging_   = false;
            browserDropRowOff_ = kInvalidU32;
            browserDropZone_   = 0;
            browserDropToRoot_ = false;
        }
    }

    // -------------------------------------------------------------------------
    // 11. Handle Right-Click Context Menus inside Sidebar / Panel
    // -------------------------------------------------------------------------
    if (actRight != 0) {
        if (actRight == kActFileOpenMenu) {
            std::vector<PopupMenuItem> items = {
                {"Open file\xE2\x80\xA6",  EditorHostEvent::OpenScene},
                {"Merge file\xE2\x80\xA6", EditorHostEvent::MergeScene},
            };
            const u32 recN = static_cast<u32>(std::min<size_t>(recentFiles_.size(), 10u));
            for (u32 ri = 0; ri < recN; ++ri) {
                items.push_back({truncStr("Recent: " + recentFiles_[ri].filename().string(), 28),
                                 EditorHostEvent::None, kActMenuRecentBase + ri});
            }
            openMenu(input.mouseX, input.mouseY, "file-open", std::move(items));
        } else if (actRight == kActFileSaveMenu) {
            openMenu(input.mouseX, input.mouseY, "save-formats", {
                {"Frame scene (.hash)",    EditorHostEvent::SaveHashAs},
                {"Save incremental (+1)",  EditorHostEvent::SaveIncremental},
                {"STL mesh (.stl)",        EditorHostEvent::ExportStl},
                {"glTF binary (.glb)",     EditorHostEvent::ExportGlb},
                {"glTF JSON (.gltf)",      EditorHostEvent::ExportGltf},
                {"OBJ mesh (.obj)",        EditorHostEvent::ExportObj},
                {"PLY mesh (.ply)",        EditorHostEvent::ExportPly},
                {"VTK surface (.vtk)",     EditorHostEvent::ExportVtk},
                {"3MF print model (.3mf)", EditorHostEvent::Export3mf},
                {"STEP CAD (.step)",       EditorHostEvent::ExportStep},
                {"SVG vectors (.svg)",     EditorHostEvent::ExportSvg},
                {"DXF CAD (.dxf)",         EditorHostEvent::ExportDxf},
                {"HTML 3D Player (.html)", EditorHostEvent::ExportHtml},
            });
        } else if (actRight == kActCamBtn) {
            PopupMenuItem tgt{}; tgt.label = "Target"; tgt.hostEvent = EditorHostEvent::CreateTarget; tgt.iconOnly = true; tgt.icon = IconId::Target;
            openMenu(lastCamBtnRect_.x, lastCamBtnRect_.w, "camera-tools", {tgt});
        } else if (actRight >= kActMatSlotBase && actRight < kActMatSlotBase + 8u) {
            const u32 slotIdx = actRight - kActMatSlotBase;
            activeMapSlot_    = slotIdx;
            menuContextSlot_  = slotIdx;
            const bool hasMap = (activeMaterial_ < scene.materials().size() && scene.materials()[activeMaterial_].mapAssets[slotIdx] != kInvalidU32);
            std::vector<PopupMenuItem> items;
            items.push_back({"Load texture", EditorHostEvent::LoadMaterialMap});
            if (hasMap) {
                items.push_back({"Remove texture", EditorHostEvent::None, kActMenuClearMap});
                if (slotIdx == kMapOpacity || slotIdx == kMapRough || slotIdx == kMapMetal || slotIdx == kMapAo) {
                    const auto& m = scene.materials()[activeMaterial_];
                    const u32 curCh = (slotIdx == kMapOpacity) ? m.opacityChannel
                                    : (slotIdx == kMapRough)   ? m.roughChannel
                                    : (slotIdx == kMapMetal)   ? m.metalChannel : m.aoChannel;
                    constexpr const char* kChNames[5] = {"R", "G", "B", "A", "Luminance"};
                    for (u32 c = 0; c < 5; ++c) {
                        PopupMenuItem ci{}; ci.label = kChNames[c]; ci.uiAction = kActMenuMapChBase + c; ci.checked = (curCh == c);
                        items.push_back(ci);
                    }
                }
            }
            openMenu(input.mouseX, input.mouseY, "tex-slot", std::move(items));
        } else if (actRight >= kActMatCardBase && actRight < kActMatCardBase + 2000u) {
            const u32 mi = actRight - kActMatCardBase;
            if (mi < scene.materials().size()) {
                activeMaterial_ = mi;
                std::vector<PopupMenuItem> items;
                items.push_back({"Assign to selected", EditorHostEvent::None, kActMenuMatAssign});
                items.push_back({"Duplicate",          EditorHostEvent::None, kActMenuMatDup});
                if (!(mi == 0 && scene.materials()[0].name == "Default")) {
                    items.push_back({"Rename", EditorHostEvent::None, kActMenuMatRen});
                    items.push_back({"Delete", EditorHostEvent::None, kActMenuMatDel});
                }
                openMenu(input.mouseX, input.mouseY, "mat-card", std::move(items));
            }
        } else if (actRight >= kActRowTagCurvBase && actRight < kActRowTagCurvBase + 100000u) {
            const u32 off = actRight - kActRowTagCurvBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                menuContextEntity_ = scene.entityIds()[flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot];
                openMenu(input.mouseX, input.mouseY, "tag", {{"Remove Curvature", EditorHostEvent::None, kActMenuRemCurv}});
            }
        } else if (actRight >= kActRowTagQuadPatchBase && actRight < kActRowTagQuadPatchBase + 100000u) {
            const u32 off = actRight - kActRowTagQuadPatchBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                menuContextEntity_ = scene.entityIds()[flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot];
                openMenu(input.mouseX, input.mouseY, "tag", {{"Remove Quad Patch", EditorHostEvent::None, kActMenuRemQuadPatch}});
            }
        } else if (actRight >= kActRowTagMorphBase && actRight < kActRowTagMorphBase + 100000u) {
            const u32 off = actRight - kActRowTagMorphBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                menuContextEntity_ = scene.entityIds()[flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot];
                openMenu(input.mouseX, input.mouseY, "tag", {{"Remove Morph Tag", EditorHostEvent::None, kActMenuRemMorph}});
            }
        } else if (actRight >= kActRowTagPhysBase && actRight < kActRowTagPhysBase + 100000u) {
            const u32 off = actRight - kActRowTagPhysBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                menuContextEntity_ = scene.entityIds()[flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot];
                openMenu(input.mouseX, input.mouseY, "tag", {{"Remove Physics Tag", EditorHostEvent::None, kActMenuRemPhys}});
            }
        } else if (actRight >= kActRowSelectBase && actRight < kActRowSelectBase + 100000u) {
            const u32 off = actRight - kActRowSelectBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                const EntityId eid = scene.entityIds()[sl];
                if ((scene.flags()[sl] & kEntitySelected) == 0) scene.selectSingle(eid);
                menuContextEntity_ = eid;
                const EntityKind k = scene.kinds()[sl];
                std::vector<PopupMenuItem> items;
                items.push_back({"Group", EditorHostEvent::GroupSelected});
                if (!scene.childrenOf(eid).empty()) {
                    items.push_back({"Select children", EditorHostEvent::SelectChildren});
                    items.push_back({"Ungroup",         EditorHostEvent::UngroupSelected});
                }
                items.push_back({"Connect / To Editable (C)", EditorHostEvent::ConnectOrMakeEditable});
                items.push_back({"Duplicate (Ctrl+D)",        EditorHostEvent::DuplicateSelected});
                items.push_back({"Rename (F2)",               EditorHostEvent::None, kActMenuRenameEnt});
                if (k == EntityKind::Mesh || k == EntityKind::Spline || k == EntityKind::SplinePatch) {
                    items.push_back({"Morph Tag", EditorHostEvent::MorphAddTag});
                }
                if (k == EntityKind::Mesh) {
                    items.push_back({"Curvature Tag",   EditorHostEvent::CurvatureAttachToggle});
                    items.push_back({"Quad Patch Tag",  EditorHostEvent::QuadPatchAttachToggle});
                    items.push_back({"To Spline Patch", EditorHostEvent::ConvertToSplinePatch});
                }
                if (k == EntityKind::Spline || k == EntityKind::SplinePatch) {
                    items.push_back({"Spline Physics Tag", EditorHostEvent::None, kActMenuAddPhys});
                }
                items.push_back({"Delete", EditorHostEvent::DeleteSelected});
                openMenu(input.mouseX, input.mouseY, "browser", std::move(items));
            }
        } else if (actRight >= kActNumEditBase && actRight < kActNumEditBase + 160u) {
            // Animation keyframe context menu on ANY numeric field (PSR, Material, Morph, Camera, Plant, CAD!)
            numCtxFieldId_ = actRight - kActNumEditBase;
            openMenu(input.mouseX, input.mouseY, "anim", {
                {"Set key",          EditorHostEvent::None,             kActNumCtxSetKey},
                {"Delete key",       EditorHostEvent::None,             kActNumCtxDelKey},
                {"Show in Curves",   EditorHostEvent::None,             kActNumCtxShowCurves},
                {"Set PSR keys (K)", EditorHostEvent::AnimSetKey,       0u},
                {"Remove animation", EditorHostEvent::AnimRemoveTracks, 0u},
            });
        }
    }

    // -------------------------------------------------------------------------
    // 12. Handle Double-Click Actions (Browser Rename, MatCard -> MatEditor, MatName Rename)
    // -------------------------------------------------------------------------
    if (actDbl != 0 && !menuOpen_) {
        if (actDbl >= kActRowSelectBase && actDbl < kActRowSelectBase + 100000u) {
            const u32 off = actDbl - kActRowSelectBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                textEditMode_   = TextEditMode::RenameEntity;
                textEditEntity_ = scene.entityIds()[sl];
                textEditBuffer_ = scene.names()[sl];
            }
        } else if (actDbl >= kActRowTagUvBase && actDbl < kActRowTagUvBase + 100000u) {
            const u32 off = actDbl - kActRowTagUvBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                const EntityId eid = scene.entityIds()[sl];
                scene.selectSingle(eid);
                selectedTagKind_  = SelectedTagKind::Uv;
                selectedTagOwner_ = eid;
            }
            hostEvent = EditorHostEvent::DetachUvViewer;
        } else if (actDbl >= kActMatCardBase && actDbl < kActMatCardBase + 2000u) {
            const u32 mi = actDbl - kActMatCardBase;
            if (mi < scene.materials().size()) {
                activeMaterial_ = mi;
                activeTab_      = PanelTab::MatEditor;
            }
        } else if (actDbl == kActMatRename && activeMaterial_ < scene.materials().size()) {
            if (!(activeMaterial_ == 0 && scene.materials()[0].name == "Default")) {
                textEditMode_   = TextEditMode::RenameMaterial;
                textEditBuffer_ = scene.materials()[activeMaterial_].name;
            }
        }
    } else if (input.leftDoubleClicked && activeTab_ == PanelTab::Materials &&
               insideRect(input.mouseX, input.mouseY, lastPanelsRect_) && actDbl == 0 && !menuOpen_) {
        // Exact index.html behavior: double-click empty space in Materials tab adds a new material!
        MaterialRecord m{};
        m.name = "mat" + std::to_string(scene.materials().size());
        m.l    = 50.0;
        activeMaterial_ = scene.addMaterialWithUndo(std::move(m));
    }

    // -------------------------------------------------------------------------
    // 13. Handle Left-Click Actions
    // -------------------------------------------------------------------------
    if (actClicked != 0) {
        if (actClicked >= kActMenuBase && actClicked < kActMenuBase + 64u) {
            const u32 idx = actClicked - kActMenuBase;
            if (idx < menuItems_.size()) {
                const PopupMenuItem item = menuItems_[idx];
                closeContextMenu();
                if (item.hostEvent != EditorHostEvent::None) {
                    hostEvent = item.hostEvent;
                } else if (item.uiAction != 0) {
                    if (item.uiAction == kActMenuRenameEnt && menuContextEntity_.isValid() && scene.isAlive(menuContextEntity_)) {
                        textEditMode_   = TextEditMode::RenameEntity;
                        textEditEntity_ = menuContextEntity_;
                        textEditBuffer_ = scene.names()[scene.toDense(menuContextEntity_)];
                    } else if (item.uiAction == kActMenuAddPhys && menuContextEntity_.isValid() && scene.isAlive(menuContextEntity_)) {
                        scene.ensurePhysicsTag(menuContextEntity_);
                        selectedTagKind_  = SelectedTagKind::Physics;
                        selectedTagOwner_ = menuContextEntity_;
                        activeTab_        = PanelTab::Attributes;
                    } else if (item.uiAction == kActMenuRemCurv && menuContextEntity_.isValid()) {
                        scene.removeCurvatureTag(menuContextEntity_);
                        selectedTagKind_ = SelectedTagKind::None;
                    } else if (item.uiAction == kActMenuRemQuadPatch && menuContextEntity_.isValid()) {
                        scene.removeQuadPatchTag(menuContextEntity_);
                        selectedTagKind_ = SelectedTagKind::None;
                    } else if (item.uiAction == kActMenuRemMorph && menuContextEntity_.isValid()) {
                        scene.removeMorphTag(menuContextEntity_);
                        selectedTagKind_ = SelectedTagKind::None;
                    } else if (item.uiAction == kActMenuRemPhys && menuContextEntity_.isValid()) {
                        scene.removePhysicsTag(menuContextEntity_);
                        selectedTagKind_ = SelectedTagKind::None;
                    } else if (item.uiAction == kActMenuClearMap && activeMaterial_ < scene.materials().size()) {
                        ensureEditableMaterial(scene, bus);
                        scene.clearMaterialMapWithUndo(activeMaterial_, menuContextSlot_);
                    } else if (item.uiAction >= kActMenuMapChBase && item.uiAction < kActMenuMapChBase + 5u &&
                               activeMaterial_ < scene.materials().size()) {
                        ensureEditableMaterial(scene, bus);
                        const u32 ch = item.uiAction - kActMenuMapChBase;
                        MaterialRecord m = scene.materials()[activeMaterial_];
                        if (menuContextSlot_ == kMapOpacity)     m.opacityChannel = ch;
                        else if (menuContextSlot_ == kMapRough)  m.roughChannel   = ch;
                        else if (menuContextSlot_ == kMapMetal)  m.metalChannel   = ch;
                        else if (menuContextSlot_ == kMapAo)     m.aoChannel      = ch;
                        bus.dispatch("material.update", {{"materialId", activeMaterial_}, {"material", m}, {"recordUndo", true}});
                    } else if (item.uiAction == kActMenuMatAssign && scene.selectedCount() > 0) {
                        scene.setEntityMaterialWithUndo(scene.selectedEntities(), activeMaterial_);
                    } else if (item.uiAction == kActMenuMatDup) {
                        const u32 ni = scene.duplicateMaterialWithUndo(activeMaterial_);
                        if (ni != kInvalidU32) activeMaterial_ = ni;
                    } else if (item.uiAction == kActMenuMatRen && activeMaterial_ < scene.materials().size()) {
                        textEditMode_   = TextEditMode::RenameMaterial;
                        textEditBuffer_ = scene.materials()[activeMaterial_].name;
                    } else if (item.uiAction == kActMenuMatDel) {
                        if (scene.deleteMaterialWithUndo(activeMaterial_) && activeMaterial_ >= scene.materials().size()) {
                            activeMaterial_ = 0;
                        }
                    } else if (item.uiAction >= kActMenuRecentBase && item.uiAction < kActMenuRecentBase + 12u) {
                        const u32 ri = item.uiAction - kActMenuRecentBase;
                        if (ri < recentFiles_.size()) {
                            pendingRecentFile_ = recentFiles_[ri];
                            hostEvent          = EditorHostEvent::OpenRecentFile;
                        }
                    } else if (item.uiAction == kActNumCtxSetKey || item.uiAction == kActNumCtxDelKey ||
                               item.uiAction == kActNumCtxShowCurves) {
                        const u32 fid = numCtxFieldId_;
                        const EntityId selE = scene.selectedEntity();
                        Guid128 tgtGuid{};
                        AnimChannelKind ch = AnimChannelKind::PosX;
                        std::string propPath;
                        f64 rawVal = 0.0;
                        bool resolved = false;
                        if (isMaterialField(fid) && activeMaterial_ < scene.materials().size()) {
                            const auto& m = scene.materials()[activeMaterial_];
                            tgtGuid = m.uid;
                            if (fid == kMatHue)        { ch = AnimChannelKind::MatHue;   rawVal = m.h;     resolved = true; }
                            else if (fid == kMatRough) { ch = AnimChannelKind::MatRough; rawVal = m.rough; resolved = true; }
                            else if (fid == kMatMetal) { ch = AnimChannelKind::MatMetal; rawVal = m.metal; resolved = true; }
                            else if (fid == kMatOpac)  { ch = AnimChannelKind::MatOpac;  rawVal = m.opac;  resolved = true; }
                        } else if (selE.isValid() && scene.isAlive(selE)) {
                            const u32 sl = scene.toDense(selE);
                            tgtGuid = scene.guids()[sl];
                            if (fid >= kPosX && fid <= kSclZ) {
                                const Mat4d& lf = scene.localTransforms()[sl];
                                const Vec3d tr  = lf.translationVec();
                                const Vec3d rt  = Mat4d::extractEulerXYZ(lf) * (180.0 / kPiD);
                                const Vec3d scv = lf.columnLengths();
                                ch = static_cast<AnimChannelKind>(fid - kPosX);
                                if (fid == kPosX) rawVal = tr.x;
                                else if (fid == kPosY) rawVal = tr.y;
                                else if (fid == kPosZ) rawVal = tr.z;
                                else if (fid == kRotX) rawVal = rt.x;
                                else if (fid == kRotY) rawVal = rt.y;
                                else if (fid == kRotZ) rawVal = rt.z;
                                else if (fid == kSclX) rawVal = scv.x;
                                else if (fid == kSclY) rawVal = scv.y;
                                else                   rawVal = scv.z;
                                resolved = true;
                            } else if (fid == kLightInt) {
                                if (const auto* lp = scene.lightParams(selE)) { ch = AnimChannelKind::LightIntensity; rawVal = lp->intensity; resolved = true; }
                            } else if (fid == kLightRad) {
                                if (const auto* lp = scene.lightParams(selE)) { ch = AnimChannelKind::CustomProperty; propPath = "light.radius"; rawVal = lp->radius; resolved = true; }
                            } else if (fid == kExtDepth) {
                                if (const auto* ep = scene.extrudeParams(selE)) { ch = AnimChannelKind::ExtrudeDepth; rawVal = ep->depth; resolved = true; }
                            } else if (fid == kExtBevel) {
                                if (const auto* ep = scene.extrudeParams(selE)) { ch = AnimChannelKind::CustomProperty; propPath = "extrude.bevel"; rawVal = ep->bevelSize; resolved = true; }
                            } else if (fid == kCamFov) {
                                if (const auto* cp = scene.cameraParams(selE)) { ch = AnimChannelKind::CustomProperty; propPath = "camera.fov"; rawVal = cp->fovDeg; resolved = true; }
                            } else if (fid == kPlantGrowth || fid == kPlantDay || fid == kPlantDensity) {
                                if (const auto* pp = scene.plantParams(selE)) {
                                    ch = AnimChannelKind::CustomProperty;
                                    if (fid == kPlantGrowth)     { propPath = "plant.growth";  rawVal = pp->growth; }
                                    else if (fid == kPlantDay)   { propPath = "plant.day";     rawVal = pp->dayOfYear; }
                                    else                         { propPath = "plant.density"; rawVal = pp->density; }
                                    resolved = true;
                                }
                            } else if (fid == kLatAngle) {
                                if (const auto* lp = scene.latheParams(selE)) { ch = AnimChannelKind::CustomProperty; propPath = "lathe.angle"; rawVal = lp->angleDeg; resolved = true; }
                            } else if (fid == kSwpTwist || fid == kSwpScale) {
                                if (const auto* sp = scene.sweepParams(selE)) {
                                    ch = AnimChannelKind::CustomProperty;
                                    propPath = (fid == kSwpTwist) ? "sweep.twist" : "sweep.scale";
                                    rawVal   = (fid == kSwpTwist) ? sp->twistDeg  : sp->scaleEnd;
                                    resolved = true;
                                }
                            } else if (fid == kUniteSmooth) {
                                if (const auto* up = scene.uniteParams(selE)) { ch = AnimChannelKind::CustomProperty; propPath = "unite.smoothing"; rawVal = up->smoothing; resolved = true; }
                            } else if (fid == kClnRadius || fid == kClnAngle) {
                                if (const auto* cp = scene.clonerParams(selE)) {
                                    ch = AnimChannelKind::CustomProperty;
                                    propPath = (fid == kClnRadius) ? "cloner.radius" : "cloner.angle";
                                    rawVal   = (fid == kClnRadius) ? cp->radius      : cp->endAngleDeg;
                                    resolved = true;
                                }
                            } else if (fid == kMorphWeight || (fid >= kMorphWeightBase && fid < kMorphWeightBase + 32u)) {
                                const u32 pIdx = (fid == kMorphWeight) ? 0u : (fid - kMorphWeightBase);
                                if (const auto* mt = scene.morphTag(selE); mt && pIdx < mt->poses.size()) {
                                    ch       = AnimChannelKind::CustomProperty;
                                    propPath = "morph." + std::to_string(pIdx);
                                    rawVal   = mt->poses[pIdx].weight;
                                    resolved = true;
                                }
                            }
                        }
                        if (item.uiAction == kActNumCtxShowCurves) {
                            showCurves_ = true;
                            if (fid >= kPosX && fid <= kPosZ) curvesChannelMask_ |= 1u;
                            else if (fid >= kRotX && fid <= kRotZ) curvesChannelMask_ |= 2u;
                            else if (fid >= kSclX && fid <= kSclZ) curvesChannelMask_ |= 4u;
                        } else if (resolved) {
                            const f64 cf = scene.animation().timeline().currentFrame;
                            if (item.uiAction == kActNumCtxSetKey) {
                                scene.animation().setSingleChannelKeyWithUndo(scene, tgtGuid, ch, cf, rawVal, propPath);
                                showToast("Set key at frame " + std::to_string(static_cast<i64>(std::llround(cf))));
                            } else {
                                scene.animation().deleteSingleChannelKeyWithUndo(scene, tgtGuid, ch, cf, propPath);
                                showToast("Deleted key at frame " + std::to_string(static_cast<i64>(std::llround(cf))));
                            }
                        } else {
                            hostEvent = (item.uiAction == kActNumCtxSetKey) ? EditorHostEvent::AnimSetKey : EditorHostEvent::AnimDeleteKey;
                        }
                    }
                }
            }
        } else if (actClicked >= kActBaseHost && actClicked < kActTabBase) {
            hostEvent = static_cast<EditorHostEvent>(actClicked - kActBaseHost);
            // Creation from Objects Library switches to Attributes tab (exact index.html add(type)!)
            if (activeTab_ == PanelTab::Objects && hostEvent != EditorHostEvent::None) {
                activeTab_       = PanelTab::Attributes;
                selectedTagKind_ = SelectedTagKind::None;
            }
        } else if (actClicked >= kActTabBase && actClicked < kActTabBase + 7u) {
            activeTab_      = static_cast<PanelTab>(actClicked - kActTabBase);
            panelScrollDip_ = 0.0f;
        } else if (actClicked == kActFileOpenMenu) {
            hostEvent = EditorHostEvent::OpenScene;
        } else if (actClicked == kActFileSaveMenu) {
            if (input.shiftDown || input.altDown) {
                hostEvent = input.altDown ? EditorHostEvent::SaveIncremental : EditorHostEvent::SaveHashAs;
            } else {
                // Click opens Save Formats menu (exact quick access to .hash / +1 / .stl / .glb / .obj / .ply / .vtk / .3mf!)
                const Vec4f r{W - panelW + 64.0f * sc, 32.0f * sc, W - panelW + 96.0f * sc, 32.0f * sc};
                openMenu(r.x, r.w, "save-formats", {
                    {"Save (.hash)",           EditorHostEvent::SaveHash},
                    {"Frame scene (.hash)\xE2\x80\xA6",   EditorHostEvent::SaveHashAs},
                    {"Save incremental (+1)",  EditorHostEvent::SaveIncremental},
                    {"STL mesh (.stl)",        EditorHostEvent::ExportStl},
                    {"glTF binary (.glb)",     EditorHostEvent::ExportGlb},
                    {"glTF JSON (.gltf)",      EditorHostEvent::ExportGltf},
                    {"OBJ mesh (.obj)",        EditorHostEvent::ExportObj},
                    {"PLY mesh (.ply)",        EditorHostEvent::ExportPly},
                    {"VTK surface (.vtk)",     EditorHostEvent::ExportVtk},
                    {"3MF print model (.3mf)", EditorHostEvent::Export3mf},
                    {"STEP CAD (.step)",       EditorHostEvent::ExportStep},
                    {"SVG vectors (.svg)",     EditorHostEvent::ExportSvg},
                    {"DXF CAD (.dxf)",         EditorHostEvent::ExportDxf},
                    {"HTML 3D Player (.html)", EditorHostEvent::ExportHtml},
                });
            }
        } else if (actClicked >= kActProgWidgetBase && actClicked < kActProgWidgetBase + 96u) {
            const u32 rel = actClicked - kActProgWidgetBase;
            const u32 targetW = rel / 3u;
            const u32 subOp   = rel % 3u; // 0=dec, 1=toggle/run, 2=inc
            u32 wIdx = 0;
            for (auto& prog : scene.programs().allMut()) {
                if (!prog.enabled || prog.widgets.empty()) continue;
                for (auto& w : prog.widgets) {
                    if (wIdx == targetW) {
                        if (w.kind == "slider") {
                            const SceneControlProgram beforeProg = prog;
                            const f64 step = (w.step > 1e-6) ? w.step : std::max(0.01, (w.maxVal - w.minVal) * 0.05);
                            const f64 mult = input.shiftDown ? 5.0 : (input.ctrlDown ? 0.2 : 1.0);
                            w.value = std::clamp(w.value + (subOp == 0u ? -step * mult : step * mult), w.minVal, w.maxVal);
                            scene.evaluateSceneControlProgramWithUndo(prog, "Scene Control Widget", &beforeProg);
                        } else if (w.kind == "toggle") {
                            const SceneControlProgram beforeProg = prog;
                            w.boolVal = !w.boolVal;
                            scene.evaluateSceneControlProgramWithUndo(prog, "Scene Control Widget", &beforeProg);
                        } else if (!w.command.empty() && bus.hasCommand(w.command)) {
                            const auto res = bus.dispatch(w.command);
                            if (!res.message.empty()) showToast(res.message);
                        }
                        break;
                    }
                    ++wIdx;
                }
            }
        } else if (pluginHost_ && actClicked >= kActPluginToggleBase && actClicked < kActPluginToggleBase + 32u) {
            const u32 pi = actClicked - kActPluginToggleBase;
            if (pi < pluginHost_->all().size()) {
                const auto& pm = pluginHost_->all()[pi];
                pluginHost_->setEnabled(pm.id, !pm.enabled);
                showToast(pm.name + (!pm.enabled ? " disabled" : " enabled"));
            }
        } else if (pluginHost_ && actClicked >= kActPluginCmdBase && actClicked < kActPluginCmdBase + 128u) {
            const u32 targetSlot = actClicked - kActPluginCmdBase;
            u32 slot = 0;
            for (const auto& pm : pluginHost_->all()) {
                for (const auto& pc : pm.commands) {
                    if (slot == targetSlot) {
                        const auto res = pluginHost_->invokeCommand(pm.id, pc.name, {}, bus);
                        showToast(res.message.empty() ? (pm.name + ": " + pc.name) : res.message);
                        slot = 128u;
                        break;
                    }
                    ++slot;
                }
                if (slot >= 128u) break;
            }
        } else if (actClicked == kActCamBtn) {
            hostEvent = EditorHostEvent::CreateCamera;
        } else if (actClicked == kActToggleControl) {
            showSceneControl_ = !showSceneControl_;
        } else if (actClicked == kActToggleDoc) {
            toggleDoc();
        } else if (actClicked == kActToggleUv) {
            hostEvent = EditorHostEvent::ToggleUvWindow;
        } else if (actClicked == kActCloseHelp) {
            showHelp_ = false;
        } else if (actClicked == kActDocEditToggle) {
            editingDoc_   = !editingDoc_;
            if (editingDoc_) docCaret_ = scene.documentation().text().size();
            editFieldId_  = kNumNone;
            textEditMode_ = TextEditMode::None;
        } else if (actClicked == kActDocUndo) {
            scene.documentation().undo();
            docCaret_ = std::min(docCaret_, scene.documentation().text().size());
        } else if (actClicked == kActDocRedo) {
            scene.documentation().redo();
            docCaret_ = std::min(docCaret_, scene.documentation().text().size());
        } else if (actClicked == kActFoldAllTree) {
            if (!treeAllFolded_) {
                foldSnapshotRaw_ = collapsedEntityRaw_;
                for (u32 i = 0; i < scene.count(); ++i) {
                    if (!scene.childrenOf(scene.entityIds()[i]).empty()) {
                        collapsedEntityRaw_.insert(scene.entityIds()[i].raw);
                    }
                }
                treeAllFolded_ = true;
            } else {
                collapsedEntityRaw_ = foldSnapshotRaw_;
                treeAllFolded_      = false;
            }
            treeDirty_ = true;
        } else if (actClicked == kActMatAdd) {
            MaterialRecord m{};
            m.name = "mat" + std::to_string(scene.materials().size());
            m.l    = 50.0;
            activeMaterial_ = scene.addMaterialWithUndo(std::move(m));
        } else if (actClicked == kActMatCleanup) {
            // Safe cleanup + deduplication respecting both entity materialIds and CanonicalMesh::materialPalette face masks!
            const u32 removed = scene.cleanupAndDeduplicateMaterialsWithUndo(meshes);
            if (activeMaterial_ >= scene.materials().size()) activeMaterial_ = 0;
            showToast(removed > 0 ? ("Cleaned " + std::to_string(removed) + " unused/duplicate materials") : "No unused materials");
        } else if (actClicked == kActMatNormalY && activeMaterial_ < scene.materials().size()) {
            ensureEditableMaterial(scene, bus);
            MaterialRecord m = scene.materials()[activeMaterial_];
            m.normalY = (m.normalY < 0.0) ? 1.0 : -1.0;
            bus.dispatch("material.update", {{"materialId", activeMaterial_}, {"material", m}, {"recordUndo", true}});
        } else if (actClicked == kActMatAlphaModeCycle && activeMaterial_ < scene.materials().size()) {
            ensureEditableMaterial(scene, bus);
            MaterialRecord m = scene.materials()[activeMaterial_];
            m.alphaMode = (m.alphaMode + 1u) % 4u;
            bus.dispatch("material.update", {{"materialId", activeMaterial_}, {"material", m}, {"recordUndo", true}});
        } else if (actClicked == kActTexPruneUnused) {
            const u32 pruned = scene.pruneUnusedTextureAssets();
            showToast(pruned > 0 ? ("Pruned " + std::to_string(pruned) + " unused textures") : "No unused textures");
        } else if (actClicked >= kActMatSlotBase && actClicked < kActMatSlotBase + 8u) {
            const u32 slotIdx = actClicked - kActMatSlotBase;
            activeMapSlot_ = slotIdx;
            if (activeMaterial_ < scene.materials().size() && scene.materials()[activeMaterial_].mapAssets[slotIdx] != kInvalidU32) {
                ensureEditableMaterial(scene, bus);
                scene.clearMaterialMapWithUndo(activeMaterial_, slotIdx);
            } else {
                hostEvent = EditorHostEvent::LoadMaterialMap;
            }
        } else if (actClicked >= kActMatPalBase && actClicked < kActMatPalBase + 21u) {
            const auto& ph = kMaterialPaletteHsl[actClicked - kActMatPalBase];
            if (activeMaterial_ < scene.materials().size()) {
                ensureEditableMaterial(scene, bus);
                MaterialRecord m = scene.materials()[activeMaterial_];
                m.h = ph.h; m.s = ph.s; m.l = ph.l;
                bus.dispatch("material.update", {{"materialId", activeMaterial_}, {"material", m}, {"recordUndo", true}});
            }
        } else if (actClicked >= kActMatCardBase && actClicked < kActMatCardBase + 2000u) {
            const u32 mi = actClicked - kActMatCardBase;
            if (mi < scene.materials().size()) activeMaterial_ = mi;
        } else if (actClicked >= kActTexCardBase && actClicked < kActTexCardBase + 500u) {
            const u32 ci = actClicked - kActTexCardBase;
            if (ci < sceneTexAssetIndices.size()) {
                if (activeMaterial_ < scene.materials().size()) {
                    ensureEditableMaterial(scene, bus);
                    scene.setMaterialMapAssetWithUndo(activeMaterial_, kMapColor, sceneTexAssetIndices[ci]);
                }
            } else {
                const u32 libIdx = ci - static_cast<u32>(sceneTexAssetIndices.size());
                if (libIdx < texLibNodes.size()) {
                    activeMapSlot_      = kMapColor;
                    pendingTexturePath_ = texLibNodes[libIdx].first;
                    hostEvent           = EditorHostEvent::ApplyLibraryTexture;
                }
            }
        } else if (actClicked == kActShaderCurv) {
            hostEvent = EditorHostEvent::CurvatureAttachToggle;
        } else if (actClicked == kActShaderQuadPatch) {
            hostEvent = EditorHostEvent::QuadPatchAttachToggle;
        } else if (actClicked == kActUnitDec) {
            stepDisplayUnit(-1);
        } else if (actClicked == kActUnitInc) {
            stepDisplayUnit(+1);
        } else if (actClicked == kActCurvesTogPos || actClicked == kActCurvesTogRot || actClicked == kActCurvesTogScl) {
            const u32 bit = (actClicked == kActCurvesTogPos) ? 1u : (actClicked == kActCurvesTogRot ? 2u : 4u);
            if (!showCurves_) {
                showCurves_        = true;
                curvesChannelMask_ = bit;
            } else if (input.shiftDown) {
                curvesChannelMask_ |= bit; // Shift+Click appends channel group!
            } else {
                curvesChannelMask_ ^= bit;
                if (curvesChannelMask_ == 0) showCurves_ = false;
            }
        } else if (actClicked == kActCurvesMode1D || actClicked == kActCurvesMode2D || actClicked == kActCurvesMode3D) {
            curvesViewMode_ = static_cast<u8>(actClicked - kActCurvesMode1D);
        } else if (actClicked == kActCurvesInterpCyc) {
            auto beforeTracks = scene.animation().tracks();
            auto& mutTracks   = scene.animation().tracksMut();
            bool changed      = false;
            const char* modeLbl = "Cubic";
            if (curvesSelTrack_ >= 0 && static_cast<size_t>(curvesSelTrack_) < mutTracks.size()) {
                auto& tr = mutTracks[static_cast<size_t>(curvesSelTrack_)];
                if (curvesSelKey_ >= 0 && static_cast<size_t>(curvesSelKey_) < tr.keys.size()) {
                    auto& kf = tr.keys[static_cast<size_t>(curvesSelKey_)];
                    kf.interp = static_cast<InterpMode>((static_cast<u8>(kf.interp) + 1u) % 3u);
                    modeLbl   = (kf.interp == InterpMode::CubicBezier) ? "Cubic"
                              : (kf.interp == InterpMode::Linear ? "Linear" : "Step");
                    tr.recomputeAutoTangents();
                    changed = true;
                }
            }
            if (!changed) {
                const EntityId selE = scene.selectedEntity();
                if (selE.isValid() && scene.isAlive(selE)) {
                    const Guid128 g = scene.guids()[scene.toDense(selE)];
                    const f64 cf = scene.animation().timeline().currentFrame;
                    for (auto& tr : mutTracks) {
                        if (tr.targetGuid != g) continue;
                        for (auto& kf : tr.keys) {
                            if (std::abs(kf.frame - cf) <= 0.25) {
                                kf.interp = static_cast<InterpMode>((static_cast<u8>(kf.interp) + 1u) % 3u);
                                modeLbl   = (kf.interp == InterpMode::CubicBezier) ? "Cubic"
                                          : (kf.interp == InterpMode::Linear ? "Linear" : "Step");
                                changed   = true;
                            }
                        }
                        if (changed) tr.recomputeAutoTangents();
                    }
                }
            }
            if (changed) {
                const auto afterTracks = scene.animation().tracks();
                scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
                HistoryEntry he{};
                he.label = "Change Keyframe Interpolation";
                HistoryCustomOp op{};
                op.approxBytes = (beforeTracks.size() + afterTracks.size()) * 128u;
                op.undoFn = [s = &scene, beforeTracks]() {
                    s->animation().tracksMut() = beforeTracks;
                    s->animation().evaluateIntoScene(*s, s->animation().timeline().currentFrame);
                };
                op.redoFn = [s = &scene, afterTracks]() {
                    s->animation().tracksMut() = afterTracks;
                    s->animation().evaluateIntoScene(*s, s->animation().timeline().currentFrame);
                };
                he.ops.push_back(std::move(op));
                scene.commitHistory(std::move(he));
                showToast(std::string("Interp: ") + modeLbl);
            }
        } else if (actClicked == kActCurvesClose) {
            showCurves_ = false;
        } else if (actClicked >= kActPaneOpenBase && actClicked < kActPaneOpenBase + 4u) {
            pendingDetachedPaneIdx_ = actClicked - kActPaneOpenBase;
            hostEvent               = EditorHostEvent::OpenDetachedPane;
        } else if (actClicked >= kActNumEditBase && actClicked < kActNumEditBase + 160u) {
            const u32 fid = actClicked - kActNumEditBase;
            if (input.shiftDown) {
                if (fid >= kPosX && fid <= kPosZ)      curvesChannelMask_ |= 1u;
                else if (fid >= kRotX && fid <= kRotZ) curvesChannelMask_ |= 2u;
                else if (fid >= kSclX && fid <= kSclZ) curvesChannelMask_ |= 4u;
                showCurves_ = true;
                showToast("Appended channel to Curves");
            } else {
                editFieldId_    = fid;
                editStartValue_ = getCurrentNumericValue(scene, gizmo.coordSpace(), gizmo.pivotEdit(), editFieldId_, state, meshes, compSel);
                editBuffer_     = fmtCompact(editStartValue_, 4);
                editCaret_      = editBuffer_.size();
                editDirty_      = false;
                textEditMode_   = TextEditMode::None;
                editingDoc_     = false;
            }
        } else if (actClicked >= kActRowFoldBase && actClicked < kActRowFoldBase + 100000u) {
            const u32 off = actClicked - kActRowFoldBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows && !flatFastPath_) {
                const u32 raw = scene.entityIds()[treeRows_[firstRow + off].denseSlot].raw;
                if (collapsedEntityRaw_.contains(raw)) {
                    collapsedEntityRaw_.erase(raw);
                    treeAllFolded_ = false;
                } else {
                    collapsedEntityRaw_.insert(raw);
                }
                treeDirty_ = true;
            }
        } else if (actClicked >= kActRowTagMatBase && actClicked < kActRowTagMatBase + 100000u) {
            const u32 off = actClicked - kActRowTagMatBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                const u32 mid = scene.materialIds()[sl];
                if (mid < scene.materials().size()) activeMaterial_ = mid;
                selectedTagKind_  = SelectedTagKind::Material;
                selectedTagOwner_ = scene.entityIds()[sl];
                activeTab_        = PanelTab::MatEditor;
            }
        } else if (actClicked >= kActRowTagUvBase && actClicked < kActRowTagUvBase + 100000u) {
            const u32 off = actClicked - kActRowTagUvBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                const EntityId eid = scene.entityIds()[sl];
                scene.selectSingle(eid);
                selectedTagKind_  = SelectedTagKind::Uv;
                selectedTagOwner_ = eid;
            }
            hostEvent = EditorHostEvent::DetachUvViewer;
        } else if (actClicked >= kActRowTagMorphBase && actClicked < kActRowTagMorphBase + 100000u) {
            const u32 off = actClicked - kActRowTagMorphBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                scene.selectSingle(scene.entityIds()[sl]);
                selectedTagKind_  = SelectedTagKind::Morph;
                selectedTagOwner_ = scene.entityIds()[sl];
                activeTab_        = PanelTab::Attributes;
            }
        } else if (actClicked >= kActRowTagCurvBase && actClicked < kActRowTagCurvBase + 100000u) {
            const u32 off = actClicked - kActRowTagCurvBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                scene.selectSingle(scene.entityIds()[sl]);
                selectedTagKind_  = SelectedTagKind::Curvature;
                selectedTagOwner_ = scene.entityIds()[sl];
                activeTab_        = PanelTab::Attributes;
            }
        } else if (actClicked >= kActRowTagQuadPatchBase && actClicked < kActRowTagQuadPatchBase + 100000u) {
            const u32 off = actClicked - kActRowTagQuadPatchBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                scene.selectSingle(scene.entityIds()[sl]);
                selectedTagKind_  = SelectedTagKind::QuadPatch;
                selectedTagOwner_ = scene.entityIds()[sl];
                activeTab_        = PanelTab::Attributes;
            }
        } else if (actClicked >= kActRowTagPhysBase && actClicked < kActRowTagPhysBase + 100000u) {
            const u32 off = actClicked - kActRowTagPhysBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                scene.selectSingle(scene.entityIds()[sl]);
                selectedTagKind_  = SelectedTagKind::Physics;
                selectedTagOwner_ = scene.entityIds()[sl];
                activeTab_        = PanelTab::Attributes;
            }
        } else if (actClicked >= kActRowSelectBase && actClicked < kActRowSelectBase + 100000u) {
            const u32 off = actClicked - kActRowSelectBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 clickedRow = firstRow + off;
                const u32 sl = flatFastPath_ ? clickedRow : treeRows_[clickedRow].denseSlot;
                const EntityId eid = scene.entityIds()[sl];
                selectedTagKind_ = SelectedTagKind::None;
                if (input.shiftDown && browserAnchorRow_ != kInvalidU32 && browserAnchorRow_ < totalRows) {
                    const u32 r0 = std::min(browserAnchorRow_, clickedRow);
                    const u32 r1 = std::max(browserAnchorRow_, clickedRow);
                    std::vector<EntityId> rangeIds;
                    rangeIds.reserve(r1 - r0 + 1u);
                    for (u32 ri = r0; ri <= r1; ++ri) {
                        const u32 rsl = flatFastPath_ ? ri : treeRows_[ri].denseSlot;
                        if (rsl < scene.count()) rangeIds.push_back(scene.entityIds()[rsl]);
                    }
                    if (!input.ctrlDown) scene.setSelection(rangeIds);
                    else for (EntityId rid : rangeIds) scene.setSelected(rid, true);
                } else if (input.ctrlDown) {
                    scene.toggleSelected(eid);
                    browserAnchorRow_ = clickedRow;
                } else {
                    scene.selectSingle(eid);
                    browserAnchorRow_ = clickedRow;
                }
                const u32 mid = scene.effectiveMaterialId(eid);
                if (mid < scene.materials().size()) activeMaterial_ = mid;
                activeTab_ = PanelTab::Attributes;
            }
        }
        // Attribute toggle & cycle handlers
        else {
            const EntityId sel = scene.selectedEntity();
            if (sel.isValid() && scene.isAlive(sel)) {
                if (actClicked == kActSymToggleX || actClicked == kActSymToggleY || actClicked == kActSymToggleZ || actClicked == kActSymKeepToggle) {
                    if (const auto* sp = scene.symmetryParams(sel)) {
                        SymmetryParams next = *sp;
                        if (actClicked == kActSymToggleX)      next.axisX = !next.axisX;
                        else if (actClicked == kActSymToggleY) next.axisY = !next.axisY;
                        else if (actClicked == kActSymToggleZ) next.axisZ = !next.axisZ;
                        else                                   next.keepOriginal = !next.keepOriginal;
                        scene.setSymmetryParams(sel, next, true);
                    }
                } else if (actClicked == kActClnModeRadial || actClicked == kActClnModeMatrix || actClicked == kActClnModeObject ||
                           actClicked == kActClnUniformTog || actClicked == kActClnSurfDistCyc) {
                    if (const auto* cp = scene.clonerParams(sel)) {
                        ClonerParams next = *cp;
                        if (actClicked == kActClnModeRadial)      next.mode = ClonerMode::Radial;
                        else if (actClicked == kActClnModeMatrix) next.mode = ClonerMode::Grid;
                        else if (actClicked == kActClnModeObject) next.mode = ClonerMode::Surface;
                        else if (actClicked == kActClnSurfDistCyc) next.surfaceDistribution = (next.surfaceDistribution + 1u) % 4u;
                        else                                      next.uniformScale = !next.uniformScale;
                        scene.setClonerParams(sel, next, true);
                    }
                } else if (actClicked == kActLightKindCycle || actClicked == kActLightHelperTog) {
                    if (const auto* lp = scene.lightParams(sel)) {
                        LightParams next = *lp;
                        if (actClicked == kActLightKindCycle) next.kind = (next.kind == LightKind::Directional) ? LightKind::Point : LightKind::Directional;
                        else                                  next.showHelper = !next.showHelper;
                        scene.setLightParams(sel, next, true);
                    }
                } else if (actClicked == kActCamRendererPT || actClicked == kActCamRendererVP || actClicked == kActCamRealtimeTog || actClicked == kActCamNavRtTog) {
                    if (const auto* cp = scene.cameraParams(sel)) {
                        CameraParams next = *cp;
                        if (actClicked == kActCamRendererPT)       next.usePathTracer = true;
                        else if (actClicked == kActCamRendererVP)  next.usePathTracer = false;
                        else if (actClicked == kActCamRealtimeTog) next.realtime = !next.realtime;
                        else                                       next.realtimeDuringNav = !next.realtimeDuringNav;
                        scene.setCameraParams(sel, next, true);
                    }
                } else if (actClicked == kActCamEnvOff || actClicked == kActCamEnvDefault) {
                    // P1-19: Route environment buttons through authored camera parameters + unified Undo!
                    const std::string targetEnv = (actClicked == kActCamEnvOff) ? "Off" : "Default";
                    if (const auto* cp = scene.cameraParams(sel)) {
                        CameraParams next = *cp;
                        next.environment = targetEnv;
                        scene.setCameraParams(sel, next, true);
                    }
                    matSys.setEnvironmentMode(actClicked == kActCamEnvOff ? 1u : 0u);
                  } else if (actClicked == kActCamEnvImage) { hostEvent = EditorHostEvent::LoadEnvironmentHdri; }
                  else if (actClicked == kActSplinePatchTog) {
                    if (const auto* sd = scene.splineData(sel)) {
                        SplineNodeData next = *sd; next.isSurfacePatch = !next.isSurfacePatch;
                        scene.setSplineData(sel, next, true);
                    }
                } else if (actClicked == kActSplineModeCad || actClicked == kActSplineModeOrg || actClicked == kActSplineLodTog) {
                    if (const auto* sp = scene.splinePatchParams(sel)) {
                        SplinePatchParams next = *sp;
                        if (actClicked == kActSplineModeCad)      next.mode = SplinePatchMode::Cad;
                        else if (actClicked == kActSplineModeOrg) next.mode = SplinePatchMode::Organic;
                        else                                      next.autoLod = !next.autoLod;
                        scene.setSplinePatchParams(sel, next, true);
                    } else if (const auto* sd = scene.splineData(sel)) {
                        SplineNodeData next = *sd;
                        if (actClicked == kActSplineModeCad)      next.patchMode = SplinePatchMode::Cad;
                        else if (actClicked == kActSplineModeOrg) next.patchMode = SplinePatchMode::Organic;
                        else                                      next.autoLod = !next.autoLod;
                        scene.setSplineData(sel, next, true);
                    }
                } else if (actClicked == kActExtCapStart || actClicked == kActExtCapEnd ||
                           actClicked == kActExtStartTypeTog || actClicked == kActExtEndTypeTog ||
                           actClicked == kActExtCustomDirTog) {
                    if (const auto* ep = scene.extrudeParams(sel)) {
                        cad::ExtrudeParams next = *ep;
                        if (actClicked == kActExtCapStart)          next.capStart        = !next.capStart;
                        else if (actClicked == kActExtCapEnd)       next.capEnd          = !next.capEnd;
                        else if (actClicked == kActExtStartTypeTog) next.startBevelRound = !next.startBevelRound;
                        else if (actClicked == kActExtEndTypeTog)   next.endBevelRound   = !next.endBevelRound;
                        else                                        next.hasCustomDir    = !next.hasCustomDir;
                        scene.setExtrudeParams(sel, next, true);
                    }
                } else if (actClicked >= kActStockCarPresetBase && actClicked < kActStockCarPresetBase + 10u) {
                    static constexpr const char* kCarPresets[10] = {
                        "red", "gold", "blue", "silver", "graphite",
                        "green", "white", "violet", "beige", "black"
                    };
                    scene.applyStockCarColorPreset(sel, kCarPresets[actClicked - kActStockCarPresetBase], true);
                } else if (actClicked >= kActStockHumanMan && actClicked <= kActStockHumanWalk) {
                    if (const auto* sap = scene.stockAssetParams(sel)) {
                        StockAssetParams next = *sap;
                        if (actClicked == kActStockHumanMan)        next.preset = "man";
                        else if (actClicked == kActStockHumanWoman) next.preset = "woman";
                        else if (actClicked == kActStockHumanStand) next.pose   = "stand";
                        else if (actClicked == kActStockHumanSit)   next.pose   = "sit";
                        else if (actClicked == kActStockHumanWalk)  next.pose   = "walk";
                        scene.setStockAssetParams(sel, next, true);
                        hostEvent = EditorHostEvent::ReloadStockAsset;
                    }
                } else if (actClicked == kActLatAxisX || actClicked == kActLatAxisY || actClicked == kActLatAxisZ) {
                    if (const auto* lp = scene.latheParams(sel)) {
                        cad::LatheParams next = *lp;
                        next.axis = (actClicked == kActLatAxisX) ? 0u : (actClicked == kActLatAxisY ? 1u : 2u);
                        scene.setLatheParams(sel, next, true);
                    }
                } else if (actClicked == kActBoolSub || actClicked == kActBoolInt || actClicked == kActBoolUni) {
                    if (const auto* bp = scene.booleanParams(sel)) {
                        BooleanParams next = *bp;
                        next.op = (actClicked == kActBoolSub) ? cad::BooleanOp::Subtract
                                : (actClicked == kActBoolInt ? cad::BooleanOp::Intersect : cad::BooleanOp::Union);
                        scene.setBooleanParams(sel, next, true);
                    }
                } else if (actClicked == kActUniteFastTog) {
                    if (const auto* up = scene.uniteParams(sel)) {
                        cad::UniteParams next = *up; next.fast = !next.fast;
                        scene.setUniteParams(sel, next, true);
                    }
                } else if (actClicked == kActParamHwSizeCyc || actClicked == kActParamHwTypeCyc) {
                    if (const auto* pd = scene.paramSolidDesc(sel)) {
                        parametric::ParamSolidDesc next = *pd;
                        if (actClicked == kActParamHwSizeCyc) {
                            static constexpr const char* kSizes[] = {
                                "M1.6","M2","M2.5","M3","M4","M5","M6","M8","M10","M12","M16","M20","M24","M30"
                            };
                            constexpr size_t kN = std::size(kSizes);
                            size_t idx = 0;
                            for (size_t i = 0; i < kN; ++i) if (next.hardwareSize == kSizes[i]) idx = (i + 1) % kN;
                            next.hardwareSize = kSizes[idx];
                        } else {
                            if (next.shape == SplineShapeType::Nut) {
                                static constexpr const char* kT[] = {
                                    "regular","flange","self-locking","high","rivet nut","rivet nut CSK","T-slot slide"
                                };
                                constexpr size_t kN = std::size(kT);
                                size_t idx = 0;
                                for (size_t i = 0; i < kN; ++i) if (next.hardwareType == kT[i]) idx = (i + 1) % kN;
                                next.hardwareType = kT[idx];
                            } else if (next.shape == SplineShapeType::Washer) {
                                static constexpr const char* kT[] = {"DIN 125","DIN 9021","DIN 6797J","DIN 127A"};
                                size_t idx = 0;
                                for (size_t i = 0; i < 4; ++i) if (next.hardwareType == kT[i]) idx = (i + 1) % 4;
                                next.hardwareType = kT[idx];
                            } else {
                                static constexpr const char* kT[] = {
                                    "DIN 912","DIN 933","DIN 6921","ISO 7380-1","DIN 7991","DIN 7985 H","DIN 965 H","DIN 7982 C-H"
                                };
                                constexpr size_t kN = std::size(kT);
                                size_t idx = 0;
                                for (size_t i = 0; i < kN; ++i) if (next.hardwareType == kT[i]) idx = (i + 1) % kN;
                                next.hardwareType = kT[idx];
                            }
                        }
                        scene.setParamSolidDesc(sel, next, true);
                    }
                } else if (actClicked == kActParamTextEdit) {
                    if (const auto* ps = scene.paramSplineDesc(sel)) {
                        textEditMode_   = TextEditMode::ParamSplineText;
                        textEditEntity_ = sel;
                        textEditBuffer_ = ps->text;
                    }
                } else if (actClicked >= kActPulleyProfBase && actClicked < kActPulleyProfBase + 5u) {
                    static constexpr const char* kProfs[5] = {"GT2","GT3","GT5","H3M","H5M"};
                    if (const auto* ps = scene.paramSplineDesc(sel)) {
                        parametric::ParamSplineDesc next = *ps;
                        next.pulleyProfile = kProfs[actClicked - kActPulleyProfBase];
                        scene.setParamSplineDesc(sel, next, true);
                    }
                } else if (actClicked >= kActPlantPresetBase && actClicked < kActPlantPresetBase + 16u) {
                    const auto preset = static_cast<plants::PlantPreset>(actClicked - kActPlantPresetBase);
                    plants::PlantParams next = plants::defaultPlantParams(preset, 0.001);
                    if (const auto* old = scene.plantParams(sel)) {
                        next.seed      = old->seed;
                        next.growth    = old->growth;
                        next.dayOfYear = old->dayOfYear;
                        next.density   = old->density;
                    }
                    scene.setPlantParams(sel, next, true);
                } else if (actClicked == kActCurvModeBend || actClicked == kActCurvModeGauss || actClicked == kActCurvRetopoTog) {
                    if (auto* ct = scene.curvatureTag(sel)) {
                        const CurvatureTag before = *ct;
                        if (actClicked == kActCurvModeBend)       ct->mode = CurvatureMode::Bend;
                        else if (actClicked == kActCurvModeGauss) ct->mode = CurvatureMode::Gaussian;
                        else                                      ct->retopology = !ct->retopology;
                        const CurvatureTag after = *ct;
                        scene.markCadDirty();
                        const Guid128 g = scene.guids()[scene.toDense(sel)];
                        HistoryEntry he{}; he.label = "Curvature Tag";
                        HistoryCustomOp op{}; op.approxBytes = 256u;
                        op.undoFn = [s = &scene, g, before]() { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* c = s->curvatureTag(e)) { *c = before; s->markCadDirty(); } };
                        op.redoFn = [s = &scene, g, after]()  { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* c = s->curvatureTag(e)) { *c = after;  s->markCadDirty(); } };
                        he.ops.push_back(std::move(op));
                        scene.commitHistory(std::move(he));
                    }
                } else if (actClicked == kActMorphModeSolve || actClicked == kActMorphModeModel || actClicked == kActMorphModeEdit) {
                    if (auto* mt = scene.morphTag(sel)) {
                        const MorphMode beforeM = mt->mode;
                        const MorphMode afterM  = (actClicked == kActMorphModeSolve) ? MorphMode::Solve
                                                : (actClicked == kActMorphModeModel ? MorphMode::Modelling : MorphMode::Edit);
                        if (beforeM != afterM) {
                            mt->mode = afterM;
                            scene.markCadDirty();
                            const Guid128 g = scene.guids()[scene.toDense(sel)];
                            HistoryEntry he{}; he.label = "Morph Mode";
                            HistoryCustomOp op{}; op.approxBytes = 64u;
                            op.undoFn = [s = &scene, g, beforeM]() { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e)) { m->mode = beforeM; s->markCadDirty(); } };
                            op.redoFn = [s = &scene, g, afterM]()  { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e)) { m->mode = afterM;  s->markCadDirty(); } };
                            he.ops.push_back(std::move(op));
                            scene.commitHistory(std::move(he));
                        }
                    }
                } else if (actClicked >= kActMorphSelBase && actClicked < kActMorphSelBase + 32u) {
                    if (auto* mt = scene.morphTag(sel)) {
                        const u32 pi = actClicked - kActMorphSelBase;
                        if (pi < mt->poses.size()) {
                            mt->activePoseIndex = pi;
                            scene.markCadDirty();
                        }
                    }
                } else if (actClicked >= kActMorphInterpBase && actClicked < kActMorphInterpBase + 32u) {
                    if (auto* mt = scene.morphTag(sel)) {
                        const u32 pi = actClicked - kActMorphInterpBase;
                        if (pi < mt->poses.size()) {
                            const MorphInterp beforeI = mt->poses[pi].interp;
                            const auto nxt = static_cast<MorphInterp>((static_cast<u8>(beforeI) + 1u) % 3u);
                            mt->setPoseInterp(pi, nxt);
                            scene.markCadDirty();
                            const Guid128 g = scene.guids()[scene.toDense(sel)];
                            HistoryEntry he{}; he.label = "Morph Interp";
                            HistoryCustomOp op{}; op.approxBytes = 64u;
                            op.undoFn = [s = &scene, g, pi, beforeI]() { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e); m && pi < m->poses.size()) { m->setPoseInterp(pi, beforeI); s->markCadDirty(); } };
                            op.redoFn = [s = &scene, g, pi, nxt]()     { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e); m && pi < m->poses.size()) { m->setPoseInterp(pi, nxt);     s->markCadDirty(); } };
                            he.ops.push_back(std::move(op));
                            scene.commitHistory(std::move(he));
                        }
                    }
                } else if (actClicked >= kActMorphMoveUpBase && actClicked < kActMorphMoveUpBase + 32u) {
                    if (auto* mt = scene.morphTag(sel)) {
                        const u32 pi = actClicked - kActMorphMoveUpBase;
                        if (pi > 0 && pi < mt->poses.size() && mt->reorderPose(pi, pi - 1u)) {
                            scene.markCadDirty();
                            const Guid128 g = scene.guids()[scene.toDense(sel)];
                            HistoryEntry he{}; he.label = "Reorder Morph Pose";
                            HistoryCustomOp op{}; op.approxBytes = 64u;
                            op.undoFn = [s = &scene, g, pi]() { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e)) { m->reorderPose(pi - 1u, pi); s->markCadDirty(); } };
                            op.redoFn = [s = &scene, g, pi]() { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e)) { m->reorderPose(pi, pi - 1u); s->markCadDirty(); } };
                            he.ops.push_back(std::move(op));
                            scene.commitHistory(std::move(he));
                        }
                    }
                } else if (actClicked >= kActMorphMoveDnBase && actClicked < kActMorphMoveDnBase + 32u) {
                    if (auto* mt = scene.morphTag(sel)) {
                        const u32 pi = actClicked - kActMorphMoveDnBase;
                        if (pi + 1u < mt->poses.size() && mt->reorderPose(pi, pi + 1u)) {
                            scene.markCadDirty();
                            const Guid128 g = scene.guids()[scene.toDense(sel)];
                            HistoryEntry he{}; he.label = "Reorder Morph Pose";
                            HistoryCustomOp op{}; op.approxBytes = 64u;
                            op.undoFn = [s = &scene, g, pi]() { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e)) { m->reorderPose(pi + 1u, pi); s->markCadDirty(); } };
                            op.redoFn = [s = &scene, g, pi]() { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e)) { m->reorderPose(pi, pi + 1u); s->markCadDirty(); } };
                            he.ops.push_back(std::move(op));
                            scene.commitHistory(std::move(he));
                        }
                    }
                } else if (actClicked >= kActMorphDelBase && actClicked < kActMorphDelBase + 32u) {
                    if (auto* mt = scene.morphTag(sel)) {
                        const u32 pi = actClicked - kActMorphDelBase;
                        if (pi < mt->poses.size()) {
                            const MorphTag before = *mt;
                            if (mt->removePose(pi)) {
                                const MorphTag after = *mt;
                                scene.markCadDirty();
                                const Guid128 g = scene.guids()[scene.toDense(sel)];
                                HistoryEntry he{}; he.label = "Delete Morph Pose";
                                HistoryCustomOp op{}; op.approxBytes = before.poses.size() * 2048u + 256u;
                                op.undoFn = [s = &scene, g, before]() { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e)) { *m = before; s->markCadDirty(); } };
                                op.redoFn = [s = &scene, g, after]()  { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e)) { *m = after;  s->markCadDirty(); } };
                                he.ops.push_back(std::move(op));
                                scene.commitHistory(std::move(he));
                            }
                        }
                    }
                } else if (actClicked == kActPhysicsToggle || actClicked == kActPhysicsReset || actClicked == kActPhysicsGroundTog) {
                    if (auto* pt = scene.physicsTag(sel)) {
                        if (actClicked == kActPhysicsToggle || actClicked == kActPhysicsGroundTog) {
                            const SplinePhysicsTag before = *pt;
                            if (actClicked == kActPhysicsToggle) pt->enabled = !pt->enabled;
                            else                                 pt->hasGroundY = !pt->hasGroundY;
                            const SplinePhysicsTag after = *pt;
                            const Guid128 g = scene.guids()[scene.toDense(sel)];
                            HistoryEntry he{}; he.label = "Physics Tag";
                            HistoryCustomOp op{}; op.approxBytes = 256u;
                            op.undoFn = [s = &scene, g, before]() { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* p = s->physicsTag(e)) *p = before; };
                            op.redoFn = [s = &scene, g, after]()  { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* p = s->physicsTag(e)) *p = after;  };
                            he.ops.push_back(std::move(op));
                            scene.commitHistory(std::move(he));
                        } else if (const auto* sd = scene.splineData(sel)) {
                            pt->resetFromCage(sd->cage);
                        } else {
                            pt->initialized = false;
                        }
                    }
                }
            }

            // UV Editor toolbar clicks (including Cubic UV Projection Box transforms!)
            if (actClicked == kActUvFit) {
                uvPan_ = {0.0f, 0.0f}; uvZoom_ = 1.0f;
            } else if (actClicked >= kActUvPack && actClicked <= kActUvBoxRot45) {
                if (sel.isValid() && scene.isAlive(sel)) {
                    const u32 mi = scene.meshIndices()[scene.toDense(sel)];
                    if (mi < meshes.size()) {
                        uvBeforeMeshSnapshot_ = meshes[mi];
                        hasUvBeforeSnapshot_  = true;
                        if (actClicked == kActUvBoxReset || actClicked == kActUvBoxScaleDn ||
                            actClicked == kActUvBoxScaleUp || actClicked == kActUvBoxRot45) {
                            Mat4d proj = meshes[mi].hasCustomUvProjection ? meshes[mi].uvProjectionMatrix : Mat4d::identity();
                            if (actClicked == kActUvBoxReset)        proj = Mat4d::identity();
                            else if (actClicked == kActUvBoxScaleDn) proj = Mat4d::mulAffine(proj, Mat4d::scale({0.8, 0.8, 0.8}));
                            else if (actClicked == kActUvBoxScaleUp) proj = Mat4d::mulAffine(proj, Mat4d::scale({1.25, 1.25, 1.25}));
                            else if (actClicked == kActUvBoxRot45)   proj = Mat4d::mulAffine(proj, Mat4d::rotationY(3.14159265358979323846 * 0.25));
                            uv_tools::applyCubicBoxProjection(meshes[mi], proj);
                            if (actClicked == kActUvBoxReset) meshes[mi].hasCustomUvProjection = false;
                        } else if (actClicked == kActUvPack) {
                            uv_tools::packUvIslands(meshes[mi]);
                        } else {
                            std::vector<u32> verts;
                            if (uvSelectedIsland_ != kInvalidU32 && uvSelectedMeshIdx_ == mi) {
                                const auto islands = uv_tools::computeUvIslands(meshes[mi]);
                                if (uvSelectedIsland_ < islands.size()) verts = islands[uvSelectedIsland_].vertices;
                            }
                            uv_tools::UvTransformParams tp{};
                            if (actClicked == kActUvRot90)        tp.rotationDeg = 90.0f;
                            else if (actClicked == kActUvFlipU)   tp.flipU = true;
                            else if (actClicked == kActUvFlipV)   tp.flipV = true;
                            else if (actClicked == kActUvScaleDn) tp.scale = {0.8f, 0.8f};
                            else if (actClicked == kActUvScaleUp) tp.scale = {1.25f, 1.25f};
                            uv_tools::transformUvSelection(meshes[mi], verts, tp);
                        }
                        lastUvEditedMeshIdx_ = mi;
                        hostEvent = EditorHostEvent::UvMeshEdited;
                    }
                }
            }
        }
    }

    return hostEvent;
}

void EditorUi::emitViewportOverlays(UiRenderer& uiRenderer,
                                    Vec4f vpRect,
                                    Vec4f activeClip,
                                    bool quadView,
                                    const editor::GizmoDrawList& gizmoDrawList,
                                    const editor::GizmoDrawList& componentOverlay,
                                    bool showMarqueeRect,
                                    Vec4f marqueeRectPx,
                                    std::string_view topLeftBadge,
                                    f32 uiScale,
                                    const editor::GizmoDrawList* boundsFlashOverlay) {
    const f32 sc = std::max(uiScale, 0.5f);
    if (quadView) {
        const f32 midX = std::round((vpRect.x + vpRect.z) * 0.5f);
        const f32 midY = std::round((vpRect.y + vpRect.w) * 0.5f);
        uiRenderer.pushRect({midX, vpRect.y, midX + 1.0f, vpRect.w}, vpRect, palette::kBgBlack);
        uiRenderer.pushRect({vpRect.x, midY, vpRect.z, midY + 1.0f}, vpRect, palette::kBgBlack);
    }
    const Vec4f clip = (activeClip.z > activeClip.x) ? activeClip : vpRect;
    if (!componentOverlay.empty()) emitDrawList(uiRenderer, componentOverlay, clip);
    if (boundsFlashOverlay && !boundsFlashOverlay->empty()) emitDrawList(uiRenderer, *boundsFlashOverlay, vpRect);
    if (!gizmoDrawList.empty())    emitDrawList(uiRenderer, gizmoDrawList, clip);
    if (showMarqueeRect) {
        const Vec4f mr{
            std::min(marqueeRectPx.x, marqueeRectPx.z),
            std::min(marqueeRectPx.y, marqueeRectPx.w),
            std::max(marqueeRectPx.x, marqueeRectPx.z),
            std::max(marqueeRectPx.y, marqueeRectPx.w)
        };
        uiRenderer.pushRect(mr, vpRect, packRgba8(0x63, 0x94, 0xFF, 28), 0.0f, packRgba8(0x63, 0x94, 0xFF, 230), 1.0f);
    }
    if (!topLeftBadge.empty()) {
        uiRenderer.pushText(topLeftBadge, vpRect.x + 8.0f * sc, vpRect.y + 8.0f * sc, vpRect,
                            FontKind::Mono, 12.0f * sc, palette::kTextDim);
    }
}

void EditorUi::cancelActiveInteractions(SceneStore& scene,
                                        editor::CommandBus& bus,
                                        editor::TransformGizmo& gizmo,
                                        std::span<CanonicalMesh> meshes,
                                        const mesh_edit::ComponentSelection* compSel) {
    (void)gizmo; (void)meshes; (void)compSel;
    if (matAutoSplitActive_) {
        scene.rollbackAutoSplitMaterialEdit(matAutoSplitTempId_, matAutoSplitBeforeAssigns_);
        activeMaterial_ = std::min(matAutoSplitOrigId_, static_cast<u32>(scene.materials().size() - 1u));
        matAutoSplitActive_ = false;
        matAutoSplitTempId_ = kInvalidU32;
        matAutoSplitBeforeAssigns_.clear();
    } else if (scrubFieldId_ != kNumNone) {
        if (scrubMutated_) {
            if (isMaterialField(scrubFieldId_) && activeMaterial_ < scene.materials().size()) {
                bus.dispatch("material.update", {{"materialId", activeMaterial_}, {"material", scrubBeforeMat_}, {"recordUndo", false}});
            } else if (scrubFieldId_ >= kPosX && scrubFieldId_ <= kSclZ && scrubEntity_.isValid() && scene.isAlive(scrubEntity_)) {
                if (scrubAffectsPivot_) bus.dispatch("transform.setPivot", {{"entity", scrubEntity_}, {"pivot", scrubBeforePivot_}, {"recordUndo", false}});
                else                    bus.dispatch("transform.setLocal", {{"entity", scrubEntity_}, {"matrix", scrubBeforeLocal_}, {"recordUndo", false}});
            } else {
                // P1-01: Focus-loss rollback for generic numeric fields & Crease Angle
                applyLightOrGenField(scene, scrubFieldId_, scrubStartValue_, false);
                if (scrubFieldId_ == kMeshCreaseDeg && scrubEntity_.isValid() && scene.isAlive(scrubEntity_)) {
                    const u32 mi = scene.meshIndices()[scene.toDense(scrubEntity_)];
                    if (mi < meshes.size()) {
                        meshes[mi].creaseAngleDeg = static_cast<f32>(std::clamp(scrubStartValue_, 0.0, 180.0));
                        mesh_edit::recomputeCreaseNormalsPreservingUvs(meshes[mi]);
                    }
                }
            }
        }
    }
    scrubFieldId_ = kNumNone;
    scrubMutated_ = false;
    if (hslBarDragging_ >= 0) {
        if (!matAutoSplitActive_ && activeMaterial_ < scene.materials().size()) {
            bus.dispatch("material.update", {{"materialId", activeMaterial_}, {"material", hslBeforeMat_}, {"recordUndo", false}});
        }
        hslBarDragging_ = -1;
    }
    if (browserMarqueeActive_) {
        scene.setSelection(browserMarqueePrevSel_);
        browserMarqueeActive_ = false;
        browserMarqueePrevSel_.clear();
    }
    // P1-11: Focus-loss shares exact Escape rollback for Curves drag and UV drag!
    if (curvesDragKind_ != 0u) {
        if (!curvesBeforeTracks_.empty()) {
            scene.animation().tracksMut() = curvesBeforeTracks_;
            scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
            curvesBeforeTracks_.clear();
        }
        curvesDragKind_ = 0u;
    }
    if (uvDraggingIsland_) {
        if (uvSelectedMeshIdx_ < meshes.size()) {
            auto& cm = meshes[uvSelectedMeshIdx_];
            for (size_t k = 0; k < uvDragVerts_.size() && k < uvDragBeforeUvs_.size(); ++k) {
                if (uvDragVerts_[k] < cm.uvs.size()) cm.uvs[uvDragVerts_[k]] = uvDragBeforeUvs_[k];
            }
        }
        uvDraggingIsland_ = false;
    }
    treeResizing_         = false;
    curvesResizing_       = false;
    treePainting_         = false;
    timelineDragging_     = false;
    uvPanning_            = false;
    browserDragging_      = false;
    browserDragEntity_    = EntityId::invalid();
    assetDragging_        = false;
    assetDragKind_        = DragAssetKind::None;
    assetDragTexAssetIdx_ = kInvalidU32;
    menuOpen_             = false;
}

EditorHostEvent EditorUi::renderStandaloneToolWindow(StandaloneToolKind kind,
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
                                                     std::span<CanonicalMesh> meshes,
                                                     const mesh_edit::ComponentSelection* compSel) {
    const f32 sc = std::max(uiScale, 0.5f);
    const f32 W  = static_cast<f32>(std::max(viewW, 1u));
    const f32 H  = static_cast<f32>(std::max(viewH, 1u));
    const Vec4f fullRect{0.0f, 0.0f, W, H};

    uiRenderer.pushRect(fullRect, fullRect, packRgba8(0x18, 0x18, 0x1A, 255));
    EditorHostEvent hostEvent = EditorHostEvent::None;

    // Handle keyboard editing for detached Scene Documentation window
    if (kind == StandaloneToolKind::Doc) {
        if (input.keyPressed == VK_ESCAPE) {
            editingDoc_ = false;
        } else if (editingDoc_) {
            std::string cur = scene.documentation().text();
            docCaret_ = std::min(docCaret_, cur.size());
            bool changed = false;
            if (!input.textInput.empty()) {
                cur.insert(docCaret_, input.textInput);
                docCaret_ += input.textInput.size();
                changed = true;
            } else if (input.keyPressed == VK_RETURN) {
                cur.insert(docCaret_, "\n");
                ++docCaret_;
                changed = true;
            } else if (input.keyPressed == VK_BACK && docCaret_ > 0) {
                size_t p = docCaret_ - 1;
                while (p > 0 && (static_cast<u8>(cur[p]) & 0xC0u) == 0x80u) --p;
                cur.erase(p, docCaret_ - p);
                docCaret_ = p;
                changed = true;
            } else if (input.keyPressed == VK_DELETE && docCaret_ < cur.size()) {
                size_t e = docCaret_ + 1;
                while (e < cur.size() && (static_cast<u8>(cur[e]) & 0xC0u) == 0x80u) ++e;
                cur.erase(docCaret_, e - docCaret_);
                changed = true;
            } else if (input.keyPressed == VK_LEFT && docCaret_ > 0) {
                size_t p = docCaret_ - 1;
                while (p > 0 && (static_cast<u8>(cur[p]) & 0xC0u) == 0x80u) --p;
                docCaret_ = p;
            } else if (input.keyPressed == VK_RIGHT && docCaret_ < cur.size()) {
                size_t e = docCaret_ + 1;
                while (e < cur.size() && (static_cast<u8>(cur[e]) & 0xC0u) == 0x80u) ++e;
                docCaret_ = e;
            }
            if (changed) scene.documentation().setText(std::move(cur), true, Clock::nowSeconds());
        }
        if (std::abs(input.wheelDelta) > 1e-4f) {
            docScrollLine_ = std::max(0, docScrollLine_ - static_cast<int>(std::lround(input.wheelDelta * 3.0f)));
        }
    }

    const bool stCanHover = input.mouseInside || input.leftJustPressed || input.leftClicked ||
                            input.rightClicked || input.leftDoubleClicked;
    const f32 stMouseX = stCanHover ? input.mouseX : -1.0e6f;
    const f32 stMouseY = stCanHover ? input.mouseY : -1.0e6f;
    yoga.beginLayout(uiRenderer, viewW, viewH, sc, stMouseX, stMouseY,
                     input.leftClicked, input.leftJustPressed, input.leftDoubleClicked, input.rightClicked);

    BoxStyle root{};
    root.dir       = FlexDir::Column;
    root.widthDip  = W / sc;
    root.heightDip = H / sc;
    root.padX      = 10.0f;
    root.padY      = 8.0f;
    root.gap       = 6.0f;
    yoga.beginBox(root);

    u32 uvCanvasNode = 0;

    if (kind == StandaloneToolKind::Doc) {
        BoxStyle dh{}; dh.dir = FlexDir::Row; dh.align = Align::Center; dh.justify = Justify::SpaceBetween;
        yoga.beginBox(dh);
        yoga.addText("Scene Documentation (Detached)", FontKind::Mono, 13.5f, palette::kTextEdit);
        BoxStyle db{}; db.dir = FlexDir::Row; db.gap = 3.0f; yoga.beginBox(db);
        yoga.addButton(editingDoc_ ? "Editing" : "Edit", kActDocEditToggle, editingDoc_, 11.5f, 5, 1.5f);
        yoga.addButton("Undo", kActDocUndo, false, 11.5f, 5, 1.5f);
        yoga.addButton("Redo", kActDocRedo, false, 11.5f, 5, 1.5f);
        yoga.endBox(); yoga.endBox();

        BoxStyle body{};
        body.dir = FlexDir::Column; body.flexGrow = 1.0f; body.padX = 8.0f; body.padY = 6.0f; body.clipChildren = true;
        body.bgColor = packRgba8(0x12, 0x12, 0x12, 255);
        body.borderColor = editingDoc_ ? palette::kMatCardSel : packRgba8(0x33, 0x33, 0x33, 255);
        body.borderWidth = 1.0f; body.radiusDip = 3.0f; body.interactive = true;
        yoga.beginBox(body, kActDocEditToggle);
        const std::string& dtxt = scene.documentation().text();
        std::string show = dtxt.empty()
            ? (editingDoc_ ? "|" : "Click to write scene documentation...")
            : (editingDoc_ ? withCaretMarker(dtxt, docCaret_) : dtxt);
        const size_t colsPerLine = static_cast<size_t>(std::max(28, static_cast<int>((W / sc - 44.0f) / 7.2f)));
        const int    visLines    = std::max(8, static_cast<int>((H / sc - 64.0f) / 16.0f));
        std::vector<std::string> wrappedLines;
        size_t pos = 0;
        while (pos <= show.size()) {
            size_t nl = show.find('\n', pos);
            if (nl == std::string::npos) nl = show.size();
            std::string seg = show.substr(pos, nl - pos);
            if (seg.empty()) { wrappedLines.emplace_back(""); }
            else {
                size_t off = 0;
                while (off < seg.size()) {
                    size_t take = std::min(colsPerLine, seg.size() - off);
                    while (off + take < seg.size() && (static_cast<u8>(seg[off + take]) & 0xC0u) == 0x80u) ++take;
                    wrappedLines.push_back(seg.substr(off, take));
                    off += take;
                }
            }
            if (nl == show.size()) break;
            pos = nl + 1;
        }
        const int maxScrollL = std::max(0, static_cast<int>(wrappedLines.size()) - visLines);
        docScrollLine_ = std::clamp(docScrollLine_, 0, maxScrollL);
        for (int li = docScrollLine_; li < std::min<int>(static_cast<int>(wrappedLines.size()), docScrollLine_ + visLines); ++li) {
            yoga.addText(wrappedLines[static_cast<size_t>(li)].empty() ? " " : wrappedLines[static_cast<size_t>(li)],
                         FontKind::Mono, 12.5f, dtxt.empty() ? palette::kTextDim : palette::kTextEdit);
        }
        yoga.endBox();
    } else if (kind == StandaloneToolKind::UvEditor) {
        std::string uvTitle = "UV Editor";
        const EntityId selHdr = scene.selectedEntity();
        if (selHdr.isValid() && scene.isAlive(selHdr)) {
            uvTitle = "UV \xC2\xB7 " + truncStr(scene.names()[scene.toDense(selHdr)], 22);
        }
        BoxStyle hdr{}; hdr.dir = FlexDir::Row; hdr.align = Align::Center; hdr.justify = Justify::SpaceBetween;
        yoga.beginBox(hdr);
        yoga.addText(uvTitle, FontKind::Mono, 13.0f, palette::kTextEdit);
        BoxStyle tb{}; tb.dir = FlexDir::Row; tb.wrap = true; tb.gap = 2.0f; yoga.beginBox(tb);
        yoga.addButton("Unwrap", kActBaseHost + static_cast<u32>(EditorHostEvent::UvSmartUnwrap), false, 11.5f, 4, 1.5f);
        yoga.addButton("Box",    kActBaseHost + static_cast<u32>(EditorHostEvent::UvProjectBox),  false, 11.5f, 4, 1.5f);
        yoga.addButton("Planar", kActBaseHost + static_cast<u32>(EditorHostEvent::UvProjectPlanar), false, 11.5f, 4, 1.5f);
        yoga.addButton("Cyl",    kActBaseHost + static_cast<u32>(EditorHostEvent::UvProjectCylindrical), false, 11.5f, 4, 1.5f);
        yoga.addButton("Sph",    kActBaseHost + static_cast<u32>(EditorHostEvent::UvProjectSpherical), false, 11.5f, 4, 1.5f);
        yoga.addButton("Pack",   kActUvPack, false, 11.5f, 4, 1.5f);
        yoga.addButton("Fit",    kActUvFit,  false, 11.5f, 4, 1.5f);
        yoga.endBox(); yoga.endBox();

        BoxStyle sub{}; sub.dir = FlexDir::Row; sub.wrap = true; sub.gap = 3.0f; yoga.beginBox(sub);
        yoga.addButton("R90",  kActUvRot90,      false, 11.0f, 4, 1.5f);
        yoga.addButton("FlpU", kActUvFlipU,      false, 11.0f, 4, 1.5f);
        yoga.addButton("FlpV", kActUvFlipV,      false, 11.0f, 4, 1.5f);
        yoga.addButton("S-",   kActUvScaleDn,    false, 11.0f, 4, 1.5f);
        yoga.addButton("S+",   kActUvScaleUp,    false, 11.0f, 4, 1.5f);
        yoga.addButton("Bx-",  kActUvBoxScaleDn, false, 11.0f, 4, 1.5f);
        yoga.addButton("Bx+",  kActUvBoxScaleUp, false, 11.0f, 4, 1.5f);
        yoga.addButton("BxR",  kActUvBoxRot45,   false, 11.0f, 4, 1.5f);
        yoga.addButton("Bx0",  kActUvBoxReset,   false, 11.0f, 4, 1.5f);
        yoga.addButton("PNG",  kActBaseHost + static_cast<u32>(EditorHostEvent::UvExportTemplatePng), false, 11.0f, 4, 1.5f);
        yoga.endBox();

        BoxStyle cv{}; cv.flexGrow = 1.0f; cv.bgColor = packRgba8(0x19, 0x1B, 0x1F, 255); cv.interactive = true;
        uvCanvasNode = yoga.beginBox(cv);
        yoga.endBox();
    } else if (kind == StandaloneToolKind::SceneControl) {
        yoga.addText("Scene Control (Detached)", FontKind::Mono, 13.5f, palette::kTextEdit);
        BoxStyle r1{}; r1.dir = FlexDir::Row; r1.wrap = true; r1.gap = 3.0f; yoga.beginBox(r1);
        const char* dlssLab = (state.ptDenoiser == render::PathTracerDenoiser::Progressive) ? "DLSS: Off"
                            : (state.dlssQuality == gpu::DlssQuality::DLAA ? "DLSS-RR: DLAA"
                            : (state.dlssQuality == gpu::DlssQuality::Quality ? "DLSS-RR: Quality"
                            : (state.dlssQuality == gpu::DlssQuality::Balanced ? "DLSS-RR: Bal" : "DLSS-RR: Perf")));
        yoga.addButton(dlssLab, kActBaseHost + static_cast<u32>(EditorHostEvent::CycleDlssMode),
                       state.ptDenoiser != render::PathTracerDenoiser::Progressive, 11.5f, 5, 2);
        yoga.addButton(state.quadView ? "Quad: ON" : "Quad: OFF", kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleQuadView), state.quadView, 11.5f, 5, 2);
        yoga.addButton(state.enableHiZ ? "Hi-Z: ON" : "Hi-Z: OFF", kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleHiZ), state.enableHiZ, 11.5f, 5, 2);
        yoga.addButton(state.enableAutoLod ? "LOD1: ON" : "LOD1: OFF", kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleAutoLod), state.enableAutoLod, 11.5f, 5, 2);
        yoga.addButton(state.vsync ? "VSync: ON" : "VSync: OFF", kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleVsync), state.vsync, 11.5f, 5, 2);
        yoga.addButton("10k",  kActBaseHost + static_cast<u32>(EditorHostEvent::Populate10k),  false, 11.5f, 5, 2);
        yoga.addButton("100k", kActBaseHost + static_cast<u32>(EditorHostEvent::Populate100k), false, 11.5f, 5, 2);
        yoga.addButton("500k", kActBaseHost + static_cast<u32>(EditorHostEvent::Populate500k), false, 11.5f, 5, 2);
        yoga.endBox();
        yoga.addText(truncStr(adapterName, 48), FontKind::Mono, 11.5f, palette::kTextDim);
        char statBuf[128];
        std::snprintf(statBuf, sizeof(statBuf), "FPS: %.1f  GPU: %.2f ms  Obj: %s",
                      state.smoothedFps, profiler.totalGpuMs(), fmtCount(scene.count()).c_str());
        yoga.addText(statBuf, FontKind::Mono, 12.0f, palette::kAxisY);
        const u32 drawnInst = cullStats.pass1Instances + cullStats.pass2Instances;
        std::snprintf(statBuf, sizeof(statBuf), "Drawn: %s  Mlets: %s  Tex: %u",
                      fmtCount(drawnInst).c_str(), fmtCount(cullStats.totalVisMeshlets).c_str(), matSys.decodedTextureCount());
        yoga.addText(statBuf, FontKind::Mono, 11.5f, palette::kTextEdit);
        for (const auto& pass : profiler.timings()) {
            char pb[64];
            std::snprintf(pb, sizeof(pb), "  %-14s %5.2f ms", pass.name, pass.ms);
            yoga.addText(pb, FontKind::Mono, 11.0f, palette::kTextDim);
        }
        if (!scene.programs().all().empty()) {
            u32 wIdx = 0;
            for (const auto& prog : scene.programs().all()) {
                if (!prog.enabled || prog.widgets.empty()) continue;
                yoga.addText(truncStr(prog.title, 40), FontKind::Mono, 12.0f, palette::kTabTopLine);
                for (const auto& w : prog.widgets) {
                    if (wIdx >= 32u) break;
                    const u32 baseAct = kActProgWidgetBase + wIdx * 3u;
                    BoxStyle wr{}; wr.dir = FlexDir::Row; wr.align = Align::Center; wr.justify = Justify::SpaceBetween; wr.heightDip = 20.0f;
                    yoga.beginBox(wr);
                    yoga.addText(truncStr(w.label, 22), FontKind::Mono, 11.5f, palette::kTextEdit);
                    if (w.kind == "slider") {
                        BoxStyle sg{}; sg.dir = FlexDir::Row; sg.align = Align::Center; sg.gap = 3.0f; yoga.beginBox(sg);
                        yoga.addButton("-", baseAct + 0u, false, 11.0f, 4, 1.0f);
                        yoga.addText(fmtCompact(w.value, 2), FontKind::Mono, 11.5f, palette::kAxisY);
                        yoga.addButton("+", baseAct + 2u, false, 11.0f, 4, 1.0f);
                        yoga.endBox();
                    } else if (w.kind == "toggle") {
                        yoga.addButton(w.boolVal ? "ON" : "OFF", baseAct + 1u, w.boolVal, 11.0f, 5, 1.5f);
                    } else {
                        yoga.addButton("Run", baseAct + 1u, false, 11.0f, 5, 1.5f);
                    }
                    yoga.endBox();
                    ++wIdx;
                }
            }
        }
    } else {
        yoga.addText("FRAME Native Help", FontKind::Mono, 14.0f, palette::kTextEdit);
        yoga.addText("Navigation: Drag=Orbit  MMB=Pan  Click MMB=Quad  RMB/Wheel=Zoom  Z=Frame", FontKind::Mono, 11.5f, palette::kTextDim);
        yoga.addText("Touch: 1-Finger=Orbit/Gizmo  2-Finger=Pinch Zoom & Pan", FontKind::Mono, 11.5f, palette::kTextDim);
        yoga.addText("Transform: Q=Quantize  S=Snap  W=World/Object  P/L=Pivot  Alt+Drag=Marquee", FontKind::Mono, 11.5f, palette::kTextDim);
        yoga.addText("Modeling: Tab=Mode  E=Extrude  C=Connect/Editable  I=Solo  RMB=Context Menu", FontKind::Mono, 11.5f, palette::kTextDim);
        yoga.addText("Scene: Ctrl+Z/Y=Undo/Redo  Ctrl+D=Dup  Ctrl+C/V=Copy/Paste  F2=Rename", FontKind::Mono, 11.5f, palette::kTextDim);
        yoga.addText("Panels: T=Curves  U=UV Viewer  F3=Doc  F1=Help  1..0=Shading  R=DLSS-RR", FontKind::Mono, 11.5f, palette::kTextDim);
    }

    yoga.endBox();
    yoga.endLayoutAndEmit();
    const u32 actClicked = yoga.clickedAction();

    // Draw interactive UV canvas when detached UV window is active
    if (kind == StandaloneToolKind::UvEditor && uvCanvasNode) {
        const Vec4f ur = yoga.nodeRectPx(uvCanvasNode);
        const f32 uw = std::max(ur.z - ur.x, 1.0f);
        const f32 uh = std::max(ur.w - ur.y, 1.0f);
        const f32 s  = std::min(uw, uh) * 0.84f * uvZoom_;
        const f32 cx = (ur.x + ur.z) * 0.5f + uvPan_.x;
        const f32 cy = (ur.y + ur.w) * 0.5f + uvPan_.y;
        auto uvToPx = [&](f32 u, f32 v) -> Vec2f { return {cx + (u - 0.5f) * s, cy + (v - 0.5f) * s}; };
        auto pxToUv = [&](f32 px, f32 py) -> Vec2f { return {0.5f + (px - cx) / std::max(s, 1.0f), 0.5f + (py - cy) / std::max(s, 1.0f)}; };

        const Vec2f p00 = uvToPx(0.0f, 0.0f), p11 = uvToPx(1.0f, 1.0f);
        const Vec4f domR{p00.x, p00.y, p11.x, p11.y};
        uiRenderer.pushCheckerRect(domR, ur, packRgba8(0x22, 0x25, 0x2B, 255), packRgba8(0x28, 0x2C, 0x34, 255), std::max(8.0f * sc, s / 16.0f));
        if (activeMaterial_ < scene.materials().size()) {
            const u32 aIdx = scene.materials()[activeMaterial_].mapAssets[kMapColor];
            const u32 tSrv = (aIdx != kInvalidU32) ? matSys.textureSrvForAsset(scene, aIdx) : kInvalidU32;
            if (tSrv != kInvalidU32) uiRenderer.pushTextureRect(domR, ur, tSrv);
        }
        for (int i = 1; i < 8; ++i) {
            const f32 f = static_cast<f32>(i) / 8.0f;
            uiRenderer.pushLine(uvToPx(f, 0.0f), uvToPx(f, 1.0f), ur, 1.0f, packRgba8(255, 255, 255, 20));
            uiRenderer.pushLine(uvToPx(0.0f, f), uvToPx(1.0f, f), ur, 1.0f, packRgba8(255, 255, 255, 20));
        }
        uiRenderer.pushRect(domR, ur, 0, 0.0f, packRgba8(255, 255, 255, 72), 1.0f);

        const EntityId sel = scene.selectedEntity();
        u32 meshIdx = kInvalidU32;
        std::string objName = "UV";
        if (sel.isValid() && scene.isAlive(sel)) {
            const u32 sl = scene.toDense(sel);
            objName = scene.names()[sl];
            if (scene.meshIndices()[sl] < meshes.size()) meshIdx = scene.meshIndices()[sl];
        }
        if (meshIdx < meshes.size()) {
            CanonicalMesh& cm = meshes[meshIdx];
            if (!cm.uvs.empty() && cm.indices.size() >= 3) {
                const size_t triCount = cm.indices.size() / 3;
                const size_t stride   = std::max<size_t>(1u, triCount / 6000u);
                const u32 wireCol     = packRgba8(92, 226, 214, 185);
                const u32 selWireCol  = packRgba8(255, 196, 92, 245);
                for (size_t t = 0; t < triCount; t += stride) {
                    const u32 i0 = cm.indices[t * 3 + 0], i1 = cm.indices[t * 3 + 1], i2 = cm.indices[t * 3 + 2];
                    if (i0 >= cm.uvs.size() || i1 >= cm.uvs.size() || i2 >= cm.uvs.size()) continue;
                    const Vec2f a = uvToPx(cm.uvs[i0].x, cm.uvs[i0].y);
                    const Vec2f b = uvToPx(cm.uvs[i1].x, cm.uvs[i1].y);
                    const Vec2f c = uvToPx(cm.uvs[i2].x, cm.uvs[i2].y);
                    const bool isFaceSel = compSel && std::binary_search(compSel->faces.begin(), compSel->faces.end(), static_cast<u32>(t));
                    const u32 col = isFaceSel ? selWireCol : wireCol;
                    uiRenderer.pushLine(a, b, ur, 1.0f, col);
                    uiRenderer.pushLine(b, c, ur, 1.0f, col);
                    uiRenderer.pushLine(c, a, ur, 1.0f, col);
                }
                if (insideRect(input.mouseX, input.mouseY, ur)) {
                    if (std::abs(input.wheelDelta) > 1e-4f) uvZoom_ = std::clamp(uvZoom_ * (input.wheelDelta > 0 ? 1.15f : 0.87f), 0.25f, 16.0f);
                    if (input.middleJustPressed || input.rightDown) uvPanning_ = true;
                    if (input.leftJustPressed && !uvDraggingIsland_) {
                        const Vec2f mUv = pxToUv(input.mouseX, input.mouseY);
                        const auto islands = uv_tools::computeUvIslands(cm);
                        const u32 hitIsl = uv_tools::pickUvIsland(cm, islands, mUv);
                        if (hitIsl < islands.size() && !islands[hitIsl].vertices.empty()) {
                            uvSelectedIsland_ = hitIsl; uvSelectedMeshIdx_ = meshIdx;
                            uvDraggingIsland_ = true;
                            uvDragOp_         = input.shiftDown ? 1u : (input.ctrlDown ? 2u : 0u);
                            uvDragStartUv_    = mUv;
                            uvDragCentroidUv_ = islands[hitIsl].centroid;
                            uvDragVerts_      = islands[hitIsl].vertices;
                            uvDragBeforeUvs_.resize(uvDragVerts_.size());
                            for (size_t k = 0; k < uvDragVerts_.size(); ++k) uvDragBeforeUvs_[k] = cm.uvs[uvDragVerts_[k]];
                            uvBeforeMeshSnapshot_ = cm; hasUvBeforeSnapshot_ = true;
                        }
                    }
                }
                if (uvPanning_) {
                    if (input.middleDown || input.rightDown) { uvPan_.x += input.mouseDeltaX; uvPan_.y += input.mouseDeltaY; }
                    else uvPanning_ = false;
                }
                if (uvDraggingIsland_ && uvSelectedMeshIdx_ == meshIdx) {
                    if (input.keyPressed == VK_ESCAPE || input.focusLost) {
                        for (size_t k = 0; k < uvDragVerts_.size() && k < uvDragBeforeUvs_.size(); ++k) {
                            if (uvDragVerts_[k] < cm.uvs.size()) cm.uvs[uvDragVerts_[k]] = uvDragBeforeUvs_[k];
                        }
                        uvDraggingIsland_ = false;
                    } else if (input.leftDown) {
                        const Vec2f curUv = pxToUv(input.mouseX, input.mouseY);
                        if (uvDragOp_ == 1u) {
                            const Vec2f a0 = uvDragStartUv_ - uvDragCentroidUv_;
                            const Vec2f a1 = curUv - uvDragCentroidUv_;
                            const f32 ang = std::atan2(a1.y, a1.x) - std::atan2(a0.y, a0.x);
                            const f32 cs = std::cos(ang), sn = std::sin(ang);
                            for (size_t k = 0; k < uvDragVerts_.size(); ++k) {
                                if (uvDragVerts_[k] >= cm.uvs.size()) continue;
                                const Vec2f r = uvDragBeforeUvs_[k] - uvDragCentroidUv_;
                                cm.uvs[uvDragVerts_[k]] = {uvDragCentroidUv_.x + r.x * cs - r.y * sn,
                                                           uvDragCentroidUv_.y + r.x * sn + r.y * cs};
                            }
                        } else if (uvDragOp_ == 2u) {
                            const f32 d0 = std::max(std::hypot(uvDragStartUv_.x - uvDragCentroidUv_.x, uvDragStartUv_.y - uvDragCentroidUv_.y), 0.02f);
                            const f32 d1 = std::max(std::hypot(curUv.x - uvDragCentroidUv_.x, curUv.y - uvDragCentroidUv_.y), 0.005f);
                            const f32 sf = std::clamp(d1 / d0, 0.05f, 20.0f);
                            for (size_t k = 0; k < uvDragVerts_.size(); ++k) {
                                if (uvDragVerts_[k] >= cm.uvs.size()) continue;
                                cm.uvs[uvDragVerts_[k]] = uvDragCentroidUv_ + (uvDragBeforeUvs_[k] - uvDragCentroidUv_) * sf;
                            }
                        } else {
                            const Vec2f dUv = curUv - uvDragStartUv_;
                            for (size_t k = 0; k < uvDragVerts_.size(); ++k) {
                                if (uvDragVerts_[k] < cm.uvs.size()) cm.uvs[uvDragVerts_[k]] = uvDragBeforeUvs_[k] + dUv;
                            }
                        }
                    } else {
                        uvDraggingIsland_ = false; lastUvEditedMeshIdx_ = meshIdx;
                        hostEvent = EditorHostEvent::UvMeshEdited;
                    }
                }
            } else {
                uiRenderer.pushText("No UVs (click Unwrap / Box)", cx - 92.0f * sc, cy - 7.0f * sc, ur,
                                    FontKind::Mono, 12.0f * sc, palette::kTextDim);
            }
            char hudBuf[128];
            const Vec2f pUv = pxToUv(input.mouseX, input.mouseY);
            std::snprintf(hudBuf, sizeof(hudBuf), "%s  \xC2\xB7  %zu tris  \xC2\xB7  U %.3f  V %.3f",
                          objName.c_str(), cm.indices.size() / 3, pUv.x, pUv.y);
            uiRenderer.pushText(hudBuf, ur.x + 8.0f * sc, ur.w - 18.0f * sc, ur, FontKind::Mono, 11.0f * sc, packRgba8(210, 218, 228, 195));
        } else {
            uiRenderer.pushText("Select a mesh to inspect or edit UVs", cx - 125.0f * sc, cy - 7.0f * sc, ur,
                                FontKind::Mono, 12.0f * sc, palette::kTextDim);
        }
    }

    if (actClicked != 0) {
        if (actClicked >= kActBaseHost && actClicked < kActBaseHost + 200u) {
            hostEvent = static_cast<EditorHostEvent>(actClicked - kActBaseHost);
        } else if (actClicked >= kActProgWidgetBase && actClicked < kActProgWidgetBase + 96u) {
            const u32 rel = actClicked - kActProgWidgetBase;
            const u32 targetW = rel / 3u; const u32 subOp = rel % 3u;
            u32 wIdx = 0;
            for (auto& prog : scene.programs().allMut()) {
                if (!prog.enabled || prog.widgets.empty()) continue;
                for (auto& w : prog.widgets) {
                    if (wIdx == targetW) {
                        if (w.kind == "slider") {
                            const SceneControlProgram beforeProg = prog;
                            const f64 step = (w.step > 1e-6) ? w.step : std::max(0.01, (w.maxVal - w.minVal) * 0.05);
                            const f64 mult = input.shiftDown ? 5.0 : (input.ctrlDown ? 0.2 : 1.0);
                            w.value = std::clamp(w.value + (subOp == 0u ? -step * mult : step * mult), w.minVal, w.maxVal);
                            scene.evaluateSceneControlProgramWithUndo(prog, "Scene Control Widget", &beforeProg);
                        } else if (w.kind == "toggle") {
                            const SceneControlProgram beforeProg = prog;
                            w.boolVal = !w.boolVal;
                            scene.evaluateSceneControlProgramWithUndo(prog, "Scene Control Widget", &beforeProg);
                        } else if (!w.command.empty() && bus.hasCommand(w.command)) {
                            bus.dispatch(w.command);
                        }
                        break;
                    }
                    ++wIdx;
                }
            }
        } else if (actClicked == kActDocEditToggle) {
            editingDoc_ = !editingDoc_;
            if (editingDoc_) docCaret_ = scene.documentation().text().size();
        } else if (actClicked == kActDocUndo) {
            scene.documentation().undo();
            docCaret_ = std::min(docCaret_, scene.documentation().text().size());
        } else if (actClicked == kActDocRedo) {
            scene.documentation().redo();
            docCaret_ = std::min(docCaret_, scene.documentation().text().size());
        } else if (actClicked == kActUvFit) {
            uvPan_ = {0.0f, 0.0f}; uvZoom_ = 1.0f;
        } else if (actClicked >= kActUvPack && actClicked <= kActUvBoxRot45) {
            const EntityId sel = scene.selectedEntity();
            if (sel.isValid() && scene.isAlive(sel)) {
                const u32 mi = scene.meshIndices()[scene.toDense(sel)];
                if (mi < meshes.size()) {
                    uvBeforeMeshSnapshot_ = meshes[mi]; hasUvBeforeSnapshot_ = true;
                    if (actClicked == kActUvBoxReset || actClicked == kActUvBoxScaleDn ||
                        actClicked == kActUvBoxScaleUp || actClicked == kActUvBoxRot45) {
                        Mat4d proj = meshes[mi].hasCustomUvProjection ? meshes[mi].uvProjectionMatrix : Mat4d::identity();
                        if (actClicked == kActUvBoxReset)        proj = Mat4d::identity();
                        else if (actClicked == kActUvBoxScaleDn) proj = Mat4d::mulAffine(proj, Mat4d::scale({0.8, 0.8, 0.8}));
                        else if (actClicked == kActUvBoxScaleUp) proj = Mat4d::mulAffine(proj, Mat4d::scale({1.25, 1.25, 1.25}));
                        else if (actClicked == kActUvBoxRot45)   proj = Mat4d::mulAffine(proj, Mat4d::rotationY(3.14159265358979323846 * 0.25));
                        uv_tools::applyCubicBoxProjection(meshes[mi], proj);
                        if (actClicked == kActUvBoxReset) meshes[mi].hasCustomUvProjection = false;
                    } else if (actClicked == kActUvPack) {
                        uv_tools::packUvIslands(meshes[mi]);
                    } else {
                        std::vector<u32> verts;
                        if (uvSelectedIsland_ != kInvalidU32 && uvSelectedMeshIdx_ == mi) {
                            const auto islands = uv_tools::computeUvIslands(meshes[mi]);
                            if (uvSelectedIsland_ < islands.size()) verts = islands[uvSelectedIsland_].vertices;
                        }
                        uv_tools::UvTransformParams tp{};
                        if (actClicked == kActUvRot90)        tp.rotationDeg = 90.0f;
                        else if (actClicked == kActUvFlipU)   tp.flipU = true;
                        else if (actClicked == kActUvFlipV)   tp.flipV = true;
                        else if (actClicked == kActUvScaleDn) tp.scale = {0.8f, 0.8f};
                        else if (actClicked == kActUvScaleUp) tp.scale = {1.25f, 1.25f};
                        uv_tools::transformUvSelection(meshes[mi], verts, tp);
                    }
                    lastUvEditedMeshIdx_ = mi;
                    hostEvent = EditorHostEvent::UvMeshEdited;
                }
            }
        }
    }

    return hostEvent;
}

bool EditorUi::deleteSelectedTag(SceneStore& scene) {
    if (selectedTagKind_ == SelectedTagKind::None || !selectedTagOwner_.isValid() || !scene.isAlive(selectedTagOwner_)) {
        return false;
    }
    const EntityId owner = selectedTagOwner_;
    const Guid128 ownerGuid = scene.guids()[scene.toDense(owner)];
    // P1-02: Route UI tag deletion through unified chronological Undo/Redo!
    switch (selectedTagKind_) {
    case SelectedTagKind::QuadPatch: {
        const auto* qt = scene.quadPatchTag(owner);
        if (!qt) return false;
        const QuadPatchTag saved = *qt;
        scene.removeQuadPatchTag(owner);
        selectedTagKind_ = SelectedTagKind::None;
        HistoryEntry he{}; he.label = "Delete Quad Patch Tag";
        HistoryCustomOp op{}; op.approxBytes = 512u;
        op.undoFn = [s = &scene, ownerGuid, saved]() {
            if (EntityId e = s->findByGuid(ownerGuid); e.isValid() && s->isAlive(e)) { s->ensureQuadPatchTag(e) = saved; s->markCadDirty(); }
        };
        op.redoFn = [s = &scene, ownerGuid]() {
            if (EntityId e = s->findByGuid(ownerGuid); e.isValid() && s->isAlive(e)) { s->removeQuadPatchTag(e); }
        };
        he.ops.push_back(std::move(op));
        scene.commitHistory(std::move(he));
        return true;
    }
    case SelectedTagKind::Curvature: {
        const auto* cts = scene.curvatureTags(owner);
        if (!cts || cts->empty()) return false;
        const std::vector<CurvatureTag> saved = *cts;
        scene.removeCurvatureTag(owner);
        selectedTagKind_ = SelectedTagKind::None;
        HistoryEntry he{}; he.label = "Delete Curvature Tag";
        HistoryCustomOp op{}; op.approxBytes = 512u;
        op.undoFn = [s = &scene, ownerGuid, saved]() {
            if (EntityId e = s->findByGuid(ownerGuid); e.isValid() && s->isAlive(e)) {
                s->removeCurvatureTag(e);
                for (const auto& t : saved) s->addCurvatureTag(e, t);
                s->markCadDirty();
            }
        };
        op.redoFn = [s = &scene, ownerGuid]() {
            if (EntityId e = s->findByGuid(ownerGuid); e.isValid() && s->isAlive(e)) { s->removeCurvatureTag(e); }
        };
        he.ops.push_back(std::move(op));
        scene.commitHistory(std::move(he));
        return true;
    }
    case SelectedTagKind::Morph: {
        const auto* mt = scene.morphTag(owner);
        if (!mt) return false;
        const MorphTag saved = *mt;
        scene.removeMorphTag(owner);
        selectedTagKind_ = SelectedTagKind::None;
        HistoryEntry he{}; he.label = "Delete Morph Tag";
        HistoryCustomOp op{}; op.approxBytes = 1024u;
        op.undoFn = [s = &scene, ownerGuid, saved]() {
            if (EntityId e = s->findByGuid(ownerGuid); e.isValid() && s->isAlive(e)) { s->ensureMorphTag(e) = saved; s->markCadDirty(); }
        };
        op.redoFn = [s = &scene, ownerGuid]() {
            if (EntityId e = s->findByGuid(ownerGuid); e.isValid() && s->isAlive(e)) { s->removeMorphTag(e); }
        };
        he.ops.push_back(std::move(op));
        scene.commitHistory(std::move(he));
        return true;
    }
    case SelectedTagKind::Physics: {
        const auto* pt = scene.physicsTag(owner);
        if (!pt) return false;
        const SplinePhysicsTag saved = *pt;
        scene.removePhysicsTag(owner);
        selectedTagKind_ = SelectedTagKind::None;
        HistoryEntry he{}; he.label = "Delete Physics Tag";
        HistoryCustomOp op{}; op.approxBytes = 512u;
        op.undoFn = [s = &scene, ownerGuid, saved]() {
            if (EntityId e = s->findByGuid(ownerGuid); e.isValid() && s->isAlive(e)) { s->ensurePhysicsTag(e) = saved; s->markCadDirty(); }
        };
        op.redoFn = [s = &scene, ownerGuid]() {
            if (EntityId e = s->findByGuid(ownerGuid); e.isValid() && s->isAlive(e)) { s->removePhysicsTag(e); }
        };
        he.ops.push_back(std::move(op));
        scene.commitHistory(std::move(he));
        return true;
    }
    default:
        return false;
    }
}

} // namespace frame::ui
