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
constexpr u32 kActMatNormalY        = 420u;
constexpr u32 kActMatPreviewDrag    = 421u;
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
constexpr u32 kActExtStartFlat      = 574u;
constexpr u32 kActExtEndFlat        = 575u;
constexpr u32 kActStockCarPresetBase = 576u;  // 576..585 -> 10 carPaintPresets
constexpr u32 kActStockHumanMan     = 586u;
constexpr u32 kActStockHumanWoman   = 587u;
constexpr u32 kActStockHumanStand   = 588u;
constexpr u32 kActStockHumanSit     = 589u;
constexpr u32 kActStockHumanWalk    = 590u;
constexpr u32 kActCurvesMode1D      = 591u;
constexpr u32 kActCurvesMode2D      = 592u;
constexpr u32 kActCurvesMode3D      = 593u;
constexpr u32 kActCurvesAxisX       = 670u;
constexpr u32 kActCurvesAxisY       = 671u;
constexpr u32 kActCurvesAxisZ       = 672u;
constexpr u32 kActDocBodyClick      = 673u;
constexpr u32 kActPhysicsGroundTog  = 594u;
constexpr u32 kActExtCustomDirTog   = 595u;
constexpr u32 kActClnSurfDistCyc    = 596u;
constexpr u32 kActSwpMoveParallel   = 597u;
constexpr u32 kActSwpMoveTangent    = 598u;
constexpr u32 kActSymMorphTog       = 599u;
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
constexpr u32 kActNumCtxSetKey         = 724u;
constexpr u32 kActNumCtxDelKey         = 725u;
constexpr u32 kActNumCtxShowCurves     = 726u;
constexpr u32 kActMenuRemoveEntityAnim = 727u;
constexpr u32 kActMenuTimelineSetPsr   = 728u;
constexpr u32 kActMenuTimelineDelPsr   = 729u;
constexpr u32 kActMenuTimelineShowCrv  = 730u;
constexpr u32 kActMenuMorphRowRename   = 731u;
constexpr u32 kActMenuMorphRowMoveUp   = 732u;
constexpr u32 kActMenuMorphRowMoveDn   = 733u;
constexpr u32 kActMenuMorphRowInterpLin = 734u;
constexpr u32 kActMenuMorphRowInterpArc = 735u;
constexpr u32 kActMenuMorphRowInterpSpl = 736u;
constexpr u32 kActMenuMorphRowDelete   = 737u;
constexpr u32 kActProgWidgetBase       = 830u;   // 830..925 -> 32 declarative SceneControl widgets (3 slots each: dec/act/inc)
constexpr u32 kActMenuRecentBase       = 930u;   // 930..941 -> Recent Files MRU menu items
constexpr u32 kActNumCtxRemoveAnim     = 950u;
constexpr u32 kActMenuMapOrm           = 951u;
constexpr u32 kActMenuMorphModeModel   = 952u;
constexpr u32 kActMenuMorphModeSolve   = 953u;
constexpr u32 kActMenuMorphModeEdit    = 954u;
constexpr u32 kActMenuCurvesFit        = 955u;
constexpr u32 kActMenuCurvesTime       = 956u;
constexpr u32 kActMenuCurvesSoft       = 957u;
constexpr u32 kActMenuCurvesHard       = 958u;
constexpr u32 kActMenuCurvesEqual      = 959u;
constexpr u32 kActMenuCurvesSetKey     = 960u;
constexpr u32 kActMenuMotionSoft       = 961u;
constexpr u32 kActMenuMotionHard       = 962u;
constexpr u32 kActMenuMotionEqual      = 963u;
constexpr u32 kActMenuMorphRowSetKey   = 964u;
constexpr u32 kActMenuMorphRowDelKey   = 965u;
constexpr u32 kActMenuMorphRowShowCurves = 966u;
constexpr u32 kActClnAlignParallel     = 967u;
constexpr u32 kActClnAlignTangent      = 968u;
constexpr u32 kActStockCarPresetCyc    = 969u;
constexpr u32 kActExtStartRound        = 970u;
constexpr u32 kActExtEndRound          = 971u;
constexpr u32 kActParamBoltLenCyc      = 972u;

constexpr u32 kActHslBarBase        = 1400u;  // 1400..1402 -> H, S, L bars
constexpr u32 kActPluginToggleBase  = 1700u;  // 1700..1731 -> toggle discovered plugin enabled
constexpr u32 kActPluginCmdBase     = 1740u;  // 1740..1867 -> invoke plugin command (max 128)
constexpr u32 kActMatCardBase       = 2000u;  // 2000 + matIdx
constexpr u32 kActTexCardBase       = 5000u;  // 5000 + cardIdx (scene assets + 32 builtin)
constexpr u32 kActMatCardRenameBase = 6000u;  // 6000 + matIdx (Materials Shelf label)
constexpr u32 kActNumEditBase       = 10000u; // 10000 + NumericFieldId (span 1000 -> supports 512+ morph poses)
constexpr u32 kActNumScrubBase      = 12000u; // 12000 + NumericFieldId (span 1000)
constexpr u32 kActMorphSelBase      = 14000u; // 14000..14511 -> select active morph pose 0..511
constexpr u32 kActMorphInterpBase   = 15000u; // 15000..15511 -> cycle pose interp Lin/Arc/Spl 0..511
constexpr u32 kActMorphDelBase      = 16000u; // 16000..16511 -> delete morph pose 0..511
constexpr u32 kActMorphMoveUpBase   = 17000u; // 17000..17511 -> reorder morph pose up
constexpr u32 kActMorphMoveDnBase   = 18000u; // 18000..18511 -> reorder morph pose down

constexpr u32 kActRowSelectBase     = 100000u;
constexpr u32 kActRowShowBase       = 200000u;
constexpr u32 kActRowFoldBase       = 300000u;
constexpr u32 kActRowEnableBase     = 400000u;
constexpr u32 kActRowTagMatBase     = 500000u;
constexpr u32 kActRowTagUvBase      = 600000u;
constexpr u32 kActRowTagMorphBase   = 700000u;
constexpr u32 kActRowTagCurvBase    = 800000u;
constexpr u32 kActRowTagPhysBase    = 900000u;
constexpr u32 kActRowTagQuadPatchBase = 1000000u;

// Compact HTML-style numeric formatting (matches index.html compactNumberText!)
std::string fmtCompact(f64 v, int maxDecimals = 4) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) == 0.0) return "0";
    char buf[64];
    const f64 av = std::abs(v);
    if (av >= 1e8 || (av < 1e-4 && maxDecimals > 0)) {
        std::snprintf(buf, sizeof(buf), "%.6g", v);
        std::string s(buf);
        if (s == "-0") s = "0";
        return s;
    }
    const int dec = std::clamp(maxDecimals, 0, 8);
    std::snprintf(buf, sizeof(buf), "%.*f", dec, v);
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

std::vector<std::string> wrapWords(const std::string& text, size_t maxCols) {
    std::vector<std::string> lines;
    const size_t cap = std::max<size_t>(maxCols, 16u);
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && text[i] == ' ') ++i;
        if (i >= text.size()) break;
        if (text.size() - i <= cap) {
            lines.push_back(text.substr(i));
            break;
        }
        size_t cut = i + cap;
        while (cut < text.size() && (static_cast<u8>(text[cut]) & 0xC0u) == 0x80u) --cut;
        const size_t sp = text.rfind(' ', cut);
        if (sp != std::string::npos && sp > i) {
            lines.push_back(text.substr(i, sp - i));
            i = sp + 1;
        } else {
            lines.push_back(text.substr(i, cut - i));
            i = cut;
        }
    }
    if (lines.empty()) lines.emplace_back("");
    return lines;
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
    panelPanning_        = false;
    browserPanning_      = false;
    lastPanelMaxScrollDip_ = 0.0f;
    lastMatListMaxScrollDip_ = 0.0f;
    lastTexGridMaxScrollDip_ = 0.0f;
    lastAttrPanelEntity_ = EntityId::invalid();
    editingDoc_          = false;
    docScrollLine_       = 0;
    showCurves_          = false;
    curvesChannelMask_   = 0x7u;
    curvesChannels_.clear();
    curvesViewMode_      = 0u;
    curvesAxisIdx_       = {0u, 1u, 2u};
    curvesFitRequested_  = true;
    curvesValBoundsInit_ = false;
    curves2dPan_         = {0.0f, 0.0f};
    curves2dZoom_        = 1.0f;
    curves3dYaw_         = 0.65f;
    curves3dPitch_       = 0.55f;
    curves3dDist_        = 3.1f;
    curves3dPan_         = {0.0f, 0.0f};
    curvesDragMoved_     = false;
    curvesDragCopied_    = false;
    curvesMarqueeActive_ = false;
    curvesTrackMarquee_  = false;
    curvesMultiSel_.clear();
    numCtxHudGroup_      = kInvalidU32;
    motionContextFrame_  = -1e9;
    renameMorphPoseIdx_  = kInvalidU32;
    activeMaterial_      = 0;
    activeMapSlot_       = 0;
    selectedMaterials_.clear();
    materialAnchor_      = kInvalidU32;
    renameMatIdx_        = kInvalidU32;
    selectedTexCardIdx_  = kInvalidU32;
    editFieldId_         = kNumNone;
    editDirty_           = false;
    editFieldMixedBlank_ = false;
    editSessionMutated_  = false;
    editSessionBeforeRoots_.clear();
    editSessionBeforeAttr_.clear();
    scrubFieldId_        = kNumNone;
    scrubBeforeAttr_.clear();
    enumScrubBeforeAttr_.clear();
    hslBarDragging_      = -1;
    textEditMode_        = TextEditMode::None;
    textEditEntity_      = EntityId::invalid();
    textEditBuffer_.clear();
    textEditCaret_       = 0;
    textEditSelectAll_   = false;
    browserDragging_     = false;
    browserDragEntity_   = EntityId::invalid();
    browserDragRoots_.clear();
    browserMatTagDragging_ = false;
    browserMatTagDragSrc_  = EntityId::invalid();
    browserMatTagDragChipIdx_ = 0u;
    browserMatTagDragMatId_   = kInvalidU32;
    refDropFocused_      = false;
    browserClearedComponents_ = false;
    hasPendingCompCoordDelta_ = false;
    assetDragging_       = false;
    assetDragKind_       = DragAssetKind::None;
    assetDragSrcSlot_    = kInvalidU32;
    suppressNextAssetClick_ = false;
    pendingTextureAssetIdx_ = kInvalidU32;
    matMarqueeActive_    = false;
    matMarqueePrevSel_.clear();
    selectionArea_       = SelectionArea::Objects;
    lastSyncedSelRev_    = 0u;
    uvViewerTarget_      = EntityId::invalid();
    uvNeedsInitialFit_   = true;
    uvProjActive_        = false;
    uvProjTarget_        = EntityId::invalid();
    uvProjDirty_         = false;
    treePainting_        = false;
    treePaintOriginals_.clear();
    timelineDragging_       = false;
    playbackSpeed_          = 1.0;
    lastPlaybackClockSec_   = -1.0;
    lastPlaybackFrame_      = 0.0;
    camBtnPressed_          = false;
    camBtnDragged_          = false;
    suppressHoverMenuBtnAct_ = 0u;
    curvesSelTrack_      = -1;
    curvesSelKey_        = -1;
    curvesDragKind_      = 0u;
    curvesBeforeTracks_.clear();
    numCtxFieldId_       = 0u;
    selectedTagKind_     = SelectedTagKind::None;
    selectedTagOwner_    = EntityId::invalid();
    selectedTagChipIdx_  = 0u;
    selectedTagMatId_    = kInvalidU32;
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
    const f32 curvesH = showCurves_ ? std::min(std::round(curvesHeightDip_ * effUiScale),
                                               std::max(17.0f * effUiScale, H - 90.0f * effUiScale))
                                    : 0.0f;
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
    editFieldId_       = kNumNone;
    editingDoc_        = false;
    textEditMode_      = TextEditMode::RenameEntity;
    textEditEntity_    = sel;
    textEditBuffer_    = scene.names()[scene.toDense(sel)];
    textEditCaret_     = textEditBuffer_.size();
    textEditSelectAll_ = true;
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
    if (scene.entityError(eid) != nullptr) return palette::kErrorRed; // #ff5555 Error overrides name
    const EntityKind k = scene.kinds()[denseSlot];
    switch (k) {
    case EntityKind::Group:       return (scene.opaqueObjectParams(eid) != nullptr) ? palette::kPlugin : palette::kGroup;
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
    menuOpen_               = true;
    menuPosPx_              = {xPx, yPx};
    menuOwner_              = std::move(owner);
    menuFocusIdx_           = -1;
    hoverMenuLeaveStartSec_ = -1.0;
}

void EditorUi::openObjectBrowserContextMenu(f32 mouseX, f32 mouseY, const SceneStore& scene, EntityId rowEntity) {
    if (!rowEntity.isValid() || !scene.isAlive(rowEntity)) return;
    menuContextEntity_ = rowEntity;
    std::vector<EntityId> targets = scene.selectedEntities();
    if (std::find(targets.begin(), targets.end(), rowEntity) == targets.end()) {
        targets = {rowEntity};
    }

    auto isConvertibleKind = [](EntityKind k) -> bool {
        switch (k) {
        case EntityKind::Mesh:
        case EntityKind::Group:
        case EntityKind::Instance:
        case EntityKind::Cloner:
        case EntityKind::Symmetry:
        case EntityKind::Spline:
        case EntityKind::ParamSpline:
        case EntityKind::SplinePatch:
        case EntityKind::ParamSolid:
        case EntityKind::Extrude:
        case EntityKind::Lathe:
        case EntityKind::Sweep:
        case EntityKind::Boolean:
        case EntityKind::Unite:
        case EntityKind::Plant:
        case EntityKind::StockAsset:
            return true;
        default:
            return false;
        }
    };
    bool convertible = !targets.empty();
    bool morphable   = !targets.empty();
    bool physicsable = !targets.empty();
    bool allGroups   = !targets.empty();
    for (EntityId id : targets) {
        if (!scene.isAlive(id)) { convertible = false; morphable = false; physicsable = false; allGroups = false; break; }
        const EntityKind k = scene.kinds()[scene.toDense(id)];
        if (!isConvertibleKind(k)) convertible = false;
        if (k != EntityKind::Mesh && k != EntityKind::Spline && k != EntityKind::SplinePatch) morphable = false;
        if (k != EntityKind::Spline && k != EntityKind::SplinePatch) physicsable = false;
        if (k != EntityKind::Group || scene.opaqueObjectParams(id) != nullptr) allGroups = false;
    }

    std::vector<PopupMenuItem> items;
    items.push_back({"Group", EditorHostEvent::GroupSelected});
    if (allGroups) {
        items.push_back({"Ungroup", EditorHostEvent::UngroupSelected});
    }
    if (!scene.childrenOf(rowEntity).empty()) {
        items.push_back({"Select children", EditorHostEvent::SelectChildren});
    }
    if (convertible) {
        items.push_back({"Connect / To Editable (C)", EditorHostEvent::ConnectOrMakeEditable});
    }
    if (morphable) {
        items.push_back({"Morph Tag", EditorHostEvent::MorphAddTag});
    }
    if (physicsable && targets.size() == 1u) {
        if (scene.physicsTag(rowEntity) != nullptr) {
            items.push_back({"Remove Physics Tag", EditorHostEvent::None, kActMenuRemPhys});
        } else {
            items.push_back({"Physics Tag", EditorHostEvent::None, kActMenuAddPhys});
        }
    }
    openMenu(mouseX, mouseY, "browser", std::move(items));
}

void EditorUi::openViewportContextMenu(f32 mouseX,
                                       f32 mouseY,
                                       const SceneStore& scene,
                                       mesh_edit::EditMode editMode,
                                       const spline_edit::SplineSelection* splineSel,
                                       const CanonicalMesh* activeMesh,
                                       bool hasMotionKeyHit,
                                       f64 motionHitFrame,
                                       EntityId motionHitEntity) {
    const EntityId sel = (hasMotionKeyHit && motionHitEntity.isValid() && scene.isAlive(motionHitEntity))
                             ? motionHitEntity
                             : scene.selectedEntity();
    if (!sel.isValid() || !scene.isAlive(sel)) return;
    const EntityKind k = scene.kinds()[scene.toDense(sel)];
    menuContextEntity_  = sel;
    motionContextFrame_ = (motionHitFrame > -1e8) ? motionHitFrame : scene.animation().timeline().currentFrame;

    if (hasMotionKeyHit) {
        const Guid128 g = scene.guids()[scene.toDense(sel)];
        const f64 cf = motionContextFrame_;
        bool allSoft = true;
        bool hasAnyTrack = false;
        bool hasHandles = false;
        for (AnimChannelKind ch : {AnimChannelKind::PosX, AnimChannelKind::PosY, AnimChannelKind::PosZ}) {
            if (const AnimationTrack* tr = scene.animation().findTrack(g, ch)) {
                for (const auto& kf : tr->keys) {
                    if (std::abs(kf.frame - cf) <= 0.25) {
                        hasAnyTrack = true;
                        if (kf.interp != InterpMode::CubicBezier) allSoft = false;
                        if (std::abs(kf.inTangent.y) > 1e-9 || std::abs(kf.outTangent.y) > 1e-9 ||
                            std::hypot(kf.inTangent.x, kf.inTangent.y) > 1e-9 ||
                            std::hypot(kf.outTangent.x, kf.outTangent.y) > 1e-9) {
                            hasHandles = true;
                        }
                    }
                }
            }
        }
        if (hasAnyTrack) {
            std::vector<PopupMenuItem> items;
            items.push_back({allSoft ? "Hard" : "Soft", EditorHostEvent::None, allSoft ? kActMenuMotionHard : kActMenuMotionSoft});
            items.push_back({"Equal Tangents", EditorHostEvent::None, kActMenuMotionEqual, hasHandles});
            openMenu(mouseX, mouseY, "motion", std::move(items));
            return;
        }
    }

    if (k == EntityKind::Spline || k == EntityKind::ParamSpline || k == EntityKind::SplinePatch) {
        const SplineNodeData* sd = scene.splineData(sel);
        if (k == EntityKind::ParamSpline && !sd && editMode == mesh_edit::EditMode::Object) return;
        std::vector<u32> tangentVerts;
        std::vector<u32> softTargetVerts;
        bool hasAnySel  = false;
        bool bevelElig  = false;
        bool borderElig = false;
        bool allSoft    = false;
        bool hasNonZeroTangent = false;
        bool hasSegs    = (sd != nullptr && !sd->cage.segments.empty());

        if (sd) {
            const auto& cage = sd->cage;
            if (splineSel) {
                hasAnySel  = !splineSel->empty();
                borderElig = !splineSel->segments.empty();
                std::unordered_set<u32> tvSet(splineSel->vertices.begin(), splineSel->vertices.end());
                if (splineSel->activeHandle.isValid() && splineSel->activeHandle.segIdx < cage.segments.size()) {
                    const auto& seg = cage.segments[splineSel->activeHandle.segIdx];
                    tvSet.insert(splineSel->activeHandle.isStart ? seg.a : seg.b);
                }
                for (u32 si : splineSel->segments) {
                    if (si < cage.segments.size()) {
                        tvSet.insert(cage.segments[si].a);
                        tvSet.insert(cage.segments[si].b);
                    }
                }
                tangentVerts.assign(tvSet.begin(), tvSet.end());
            }

            if (editMode == mesh_edit::EditMode::Object ||
                (editMode == mesh_edit::EditMode::Vertex && tangentVerts.empty())) {
                softTargetVerts.resize(cage.vertices.size());
                for (u32 vi = 0; vi < static_cast<u32>(cage.vertices.size()); ++vi) softTargetVerts[vi] = vi;
            } else {
                softTargetVerts = tangentVerts;
            }

            if (editMode == mesh_edit::EditMode::Vertex) {
                if (splineSel && !splineSel->vertices.empty() && splineSel->segments.empty() &&
                    !splineSel->activeHandle.isValid()) {
                    bevelElig = true;
                    for (u32 vi : splineSel->vertices) {
                        u32 deg = 0u;
                        for (const auto& s : cage.segments) {
                            if (s.a == vi || s.b == vi) ++deg;
                        }
                        if (deg != 2u) { bevelElig = false; break; }
                    }
                }
            } else {
                bevelElig = hasAnySel;
            }

            auto vertexTangentStats = [&](u32 vIdx, bool& hasStar, bool& everyNonZero, bool& anyNonZero) {
                hasStar = false;
                everyNonZero = true;
                anyNonZero = false;
                bool hasIn = false, hasOut = false;
                for (const auto& seg : cage.segments) {
                    if (seg.a == vIdx) {
                        hasStar = true; hasOut = true;
                        const bool nz = (length(seg.ha) > 1e-12);
                        everyNonZero = everyNonZero && nz;
                        anyNonZero   = anyNonZero || nz;
                    }
                    if (seg.b == vIdx) {
                        hasStar = true; hasIn = true;
                        const bool nz = (length(seg.hb) > 1e-12);
                        everyNonZero = everyNonZero && nz;
                        anyNonZero   = anyNonZero || nz;
                    }
                }
                for (const auto& fh : cage.freeHandles) {
                    if (fh.vertex != vIdx) continue;
                    if (!hasIn && length(fh.in) > 1e-12) {
                        hasStar = true;
                        anyNonZero = true;
                    }
                    if (!hasOut && length(fh.out) > 1e-12) {
                        hasStar = true;
                        anyNonZero = true;
                    }
                }
                if (!hasStar) everyNonZero = false;
            };

            allSoft = !softTargetVerts.empty();
            for (u32 vi : softTargetVerts) {
                bool hs = false, ev = false, az = false;
                vertexTangentStats(vi, hs, ev, az);
                if (!ev) { allSoft = false; break; }
                // Also treat broken (non-collinear) degree-2 corners as needing "Soft"
                std::vector<Vec3d> incH;
                for (const auto& seg : cage.segments) {
                    if (seg.a == vi) incH.push_back(seg.ha);
                    if (seg.b == vi) incH.push_back(seg.hb);
                }
                if (incH.size() == 2 && dot(normalize(incH[0]), normalize(incH[1])) > -0.999) {
                    allSoft = false;
                    break;
                }
            }
            for (u32 vi : tangentVerts) {
                bool hs = false, ev = false, az = false;
                vertexTangentStats(vi, hs, ev, az);
                if (az) { hasNonZeroTangent = true; break; }
            }
        }

        std::vector<PopupMenuItem> items;
        items.push_back({"Outline", EditorHostEvent::SplineOutline, 0u, hasSegs});
        if (editMode != mesh_edit::EditMode::Vertex || bevelElig) {
            items.push_back({"Bevel", EditorHostEvent::SplineBevel, 0u, bevelElig});
        }
        if (!softTargetVerts.empty()) {
            items.push_back({allSoft ? "Hard" : "Soft",
                             allSoft ? EditorHostEvent::SplineHardHandles : EditorHostEvent::SplineToggleSmooth});
        }
        if (hasNonZeroTangent) {
            items.push_back({"Equal Tangents", EditorHostEvent::SplineEqualHandles});
        }
        if (editMode == mesh_edit::EditMode::Edge || editMode == mesh_edit::EditMode::Polygon) {
            items.push_back({"Toggle Border", EditorHostEvent::SplineToggleBorder, 0u, borderElig});
        }
        if (editMode != mesh_edit::EditMode::Object) {
            items.push_back({"Line Cut",             EditorHostEvent::ToggleSplineLineCut});
            items.push_back({"Select Connected",     EditorHostEvent::MeshSelectIsland});
            items.push_back({"Invert Selection (I)", EditorHostEvent::MeshInvertSelection});
        }
        if ((editMode == mesh_edit::EditMode::Vertex || editMode == mesh_edit::EditMode::Edge) && hasSegs) {
            items.push_back({"Loop Selection", EditorHostEvent::MeshSelectLoop});
        }
        openMenu(mouseX, mouseY, "viewport", std::move(items));
        return;
    }

    if (editMode == mesh_edit::EditMode::Object) {
        return;
    }
    if (k != EntityKind::Mesh) {
        openObjectBrowserContextMenu(mouseX, mouseY, scene, sel);
        return;
    }

    const bool editable = (k == EntityKind::Mesh);
    const bool hasHole  = (activeMesh != nullptr && mesh_edit::hasBoundaryHole(*activeMesh));
    std::vector<PopupMenuItem> items;
    items.push_back({"Line Cut", EditorHostEvent::ToggleMeshLineCut, 0u, editable});
    if (editMode == mesh_edit::EditMode::Vertex) {
        items.push_back({"Loop Selection", EditorHostEvent::MeshSelectLoop,     0u, editable});
        items.push_back({"Soft Selection", EditorHostEvent::ToggleSoftSelection, 0u, editable});
    } else if (editMode == mesh_edit::EditMode::Edge) {
        items.push_back({"Bridge",         EditorHostEvent::MeshBridge,         0u, editable});
        items.push_back({"Loop Selection", EditorHostEvent::MeshSelectLoop,     0u, editable});
    }
    items.push_back({"Close Polygonal Hole",  EditorHostEvent::MeshCloseHole,      0u, editable && hasHole});
    items.push_back({"Select Connected",      EditorHostEvent::MeshSelectIsland});
    items.push_back({"Invert Selection (I)",  EditorHostEvent::MeshInvertSelection});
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

f64 niceLogStep(f64 v) {
    const f64 av = std::abs(v);
    if (av < 1e-9) return 1.0;
    return std::pow(10.0, std::floor(std::log10(av)) - 1.0);
}

f64 stepForNumericSpec(const EditorUi::NumericFieldSpec& spec, f64 curVal) {
    if (spec.stepFixed > 0.0) return spec.stepFixed;
    const f64 n = niceLogStep(curVal);
    if (spec.isInt) return std::max(1.0, std::round(n));
    return std::max(spec.minStep, n);
}

f64 clampToNumericSpec(const EditorUi::NumericFieldSpec& spec, f64 v) {
    if (!std::isfinite(v)) return spec.minVal;
    return std::clamp(v, spec.minVal, spec.maxVal);
}

f64 numericWheelArrowStep(u32 fieldId, const SceneStore& scene, f64 curVal, f64 unitScale) {
    return stepForNumericSpec(EditorUi::numericFieldSpec(fieldId, scene, unitScale), curVal);
}

f64 niceGridStep(f64 span, f64 targetDivs) {
    if (!std::isfinite(span) || span <= 1e-12) return 1.0;
    const f64 raw = span / std::max(targetDivs, 1.0);
    const f64 p10 = std::pow(10.0, std::floor(std::log10(raw)));
    const f64 m   = raw / p10;
    if (m <= 1.5) return 1.0 * p10;
    if (m <= 3.5) return 2.0 * p10;
    if (m <= 7.5) return 5.0 * p10;
    return 10.0 * p10;
}

u32 curveTrackColor(const AnimationTrack& tr, size_t idx) {
    switch (tr.channel) {
    case AnimChannelKind::PosX: return packRgba8(0xE5, 0x65, 0x65, 255);
    case AnimChannelKind::PosY: return packRgba8(0x62, 0xC5, 0x67, 255);
    case AnimChannelKind::PosZ: return packRgba8(0x5C, 0x9B, 0xFF, 255);
    case AnimChannelKind::RotX: return packRgba8(0xF0, 0x9A, 0x60, 255);
    case AnimChannelKind::RotY: return packRgba8(0x7A, 0xD6, 0xA8, 255);
    case AnimChannelKind::RotZ: return packRgba8(0x8F, 0x9C, 0xFF, 255);
    case AnimChannelKind::SclX: return packRgba8(0xE5, 0x79, 0xB8, 255);
    case AnimChannelKind::SclY: return packRgba8(0xB4, 0xD6, 0x5E, 255);
    case AnimChannelKind::SclZ: return packRgba8(0x64, 0xCF, 0xE0, 255);
    default: {
        static constexpr u32 kCustomCols[6] = {
            packRgba8(0x5C, 0xE2, 0xD6, 255),
            packRgba8(0xD2, 0x9C, 0xFF, 255),
            packRgba8(0xFF, 0xC4, 0x70, 255),
            packRgba8(0x8D, 0xE3, 0x96, 255),
            packRgba8(0xFF, 0x8F, 0xA3, 255),
            packRgba8(0x90, 0xC8, 0xFF, 255),
        };
        return kCustomCols[idx % 6u];
    }
    }
}

std::string curveTrackShortLabel(const SceneStore& scene, const AnimationTrack& tr) {
    std::string prefix;
    if (EntityId e = scene.findByGuid(tr.targetGuid); e.isValid() && scene.isAlive(e)) {
        prefix = scene.names()[scene.toDense(e)];
    } else {
        for (const auto& m : scene.materials()) {
            if (m.uid == tr.targetGuid) { prefix = m.name; break; }
        }
    }
    std::string chName;
    switch (tr.channel) {
    case AnimChannelKind::PosX: chName = "pos.x"; break;
    case AnimChannelKind::PosY: chName = "pos.y"; break;
    case AnimChannelKind::PosZ: chName = "pos.z"; break;
    case AnimChannelKind::RotX: chName = "rot.x"; break;
    case AnimChannelKind::RotY: chName = "rot.y"; break;
    case AnimChannelKind::RotZ: chName = "rot.z"; break;
    case AnimChannelKind::SclX: chName = "scl.x"; break;
    case AnimChannelKind::SclY: chName = "scl.y"; break;
    case AnimChannelKind::SclZ: chName = "scl.z"; break;
    case AnimChannelKind::MatHue:   chName = "mat.h"; break;
    case AnimChannelKind::MatRough: chName = "mat.rough"; break;
    case AnimChannelKind::MatMetal: chName = "mat.metal"; break;
    case AnimChannelKind::MatOpac:  chName = "mat.opac"; break;
    case AnimChannelKind::LightIntensity: chName = "light.int"; break;
    case AnimChannelKind::ExtrudeDepth:   chName = "ext.depth"; break;
    default: {
        if (tr.propertyPath.rfind("tag:", 0) == 0) {
            const size_t c2 = tr.propertyPath.find(':', 4);
            chName = (c2 != std::string::npos && c2 + 1 < tr.propertyPath.size())
                         ? tr.propertyPath.substr(c2 + 1)
                         : tr.propertyPath;
        } else {
            chName = tr.propertyPath.empty() ? "val" : tr.propertyPath;
        }
        break;
    }
    }
    if (prefix.empty()) return chName;
    if (prefix.size() > 8u) {
        size_t cut = 7u;
        while (cut > 0u && (static_cast<u8>(prefix[cut]) & 0xC0u) == 0x80u) --cut;
        return prefix.substr(0, cut) + "." + chName;
    }
    return prefix + "." + chName;
}

std::vector<f64> collectCurvesSampleFrames(const std::vector<const AnimationTrack*>& trks, f64 fStart, f64 fEnd) {
    f64 f0 = 1e30, f1 = -1e30;
    std::vector<f64> frames;
    for (const auto* tr : trks) {
        if (!tr) continue;
        for (const auto& kf : tr->keys) {
            f0 = std::min(f0, kf.frame);
            f1 = std::max(f1, kf.frame);
            frames.push_back(kf.frame);
        }
    }
    if (f1 < f0) { f0 = fStart; f1 = fEnd; }
    if (f1 <= f0 + 1e-6) { f0 = fStart; f1 = std::max(fStart + 1.0, fEnd); }
    const u32 nUniform = static_cast<u32>(std::clamp(std::lround((f1 - f0) * 2.0), 96l, 256l));
    frames.reserve(frames.size() + nUniform + 2u);
    for (u32 i = 0; i <= nUniform; ++i) {
        frames.push_back(f0 + (f1 - f0) * (static_cast<f64>(i) / static_cast<f64>(nUniform)));
    }
    std::sort(frames.begin(), frames.end());
    std::vector<f64> uniq;
    uniq.reserve(frames.size());
    for (f64 f : frames) {
        if (uniq.empty() || std::abs(f - uniq.back()) > 1e-4) uniq.push_back(f);
    }
    return uniq;
}

struct CurvesDelaunayTri {
    u32 a = 0, b = 0, c = 0;
};

// Bowyer-Watson 2D Delaunay triangulation in normalized [-1, 1]^2 (canonical index.html 3D Curves surface)
std::vector<CurvesDelaunayTri> buildCurvesDelaunay2D(const std::vector<Vec2d>& rawPts,
                                                     std::vector<u32>& outUniqueToRaw) {
    outUniqueToRaw.clear();
    std::vector<Vec2d> pts;
    pts.reserve(rawPts.size());
    for (u32 i = 0; i < static_cast<u32>(rawPts.size()); ++i) {
        const Vec2d p = rawPts[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) continue;
        bool dup = false;
        for (const Vec2d& q : pts) {
            if (std::hypot(p.x - q.x, p.y - q.y) < 1e-3) { dup = true; break; }
        }
        if (!dup) {
            pts.push_back(p);
            outUniqueToRaw.push_back(i);
        }
    }
    if (pts.size() < 3u) return {};

    // Reject nearly-collinear point clouds (fallback to curve-only rendering)
    f64 minX = 1e30, maxX = -1e30, minY = 1e30, maxY = -1e30;
    for (const Vec2d& p : pts) {
        minX = std::min(minX, p.x); maxX = std::max(maxX, p.x);
        minY = std::min(minY, p.y); maxY = std::max(maxY, p.y);
    }
    if ((maxX - minX) < 1e-3 || (maxY - minY) < 1e-3) return {};
    f64 maxTriArea2 = 0.0;
    const Vec2d p0 = pts[0];
    const Vec2d pLast = pts.back();
    const Vec2d baseV{pLast.x - p0.x, pLast.y - p0.y};
    for (size_t i = 1; i + 1 < pts.size(); ++i) {
        const f64 a2 = std::abs(baseV.x * (pts[i].y - p0.y) - baseV.y * (pts[i].x - p0.x));
        if (a2 > maxTriArea2) maxTriArea2 = a2;
    }
    if (maxTriArea2 < 1e-3) return {};

    const u32 n = static_cast<u32>(pts.size());
    std::vector<Vec2d> work = pts;
    // Super-triangle comfortably enclosing [-1, 1]^2
    work.push_back({-20.0, -20.0});
    work.push_back({ 20.0, -20.0});
    work.push_back({  0.0,  20.0});

    struct TriCC {
        u32 a, b, c;
        f64 cx, cy, r2;
    };
    auto makeTri = [&](u32 a, u32 b, u32 c) -> TriCC {
        const Vec2d& A = work[a];
        const Vec2d& B = work[b];
        const Vec2d& C = work[c];
        const f64 d = 2.0 * (A.x * (B.y - C.y) + B.x * (C.y - A.y) + C.x * (A.y - B.y));
        if (std::abs(d) < 1e-12) return {a, b, c, 0.0, 0.0, 1e30};
        const f64 a2 = A.x * A.x + A.y * A.y;
        const f64 b2 = B.x * B.x + B.y * B.y;
        const f64 c2 = C.x * C.x + C.y * C.y;
        const f64 ux = (a2 * (B.y - C.y) + b2 * (C.y - A.y) + c2 * (A.y - B.y)) / d;
        const f64 uy = (a2 * (C.x - B.x) + b2 * (A.x - C.x) + c2 * (B.x - A.x)) / d;
        const f64 r2 = (A.x - ux) * (A.x - ux) + (A.y - uy) * (A.y - uy);
        return {a, b, c, ux, uy, r2};
    };

    std::vector<TriCC> tris;
    tris.reserve(n * 2u + 8u);
    tris.push_back(makeTri(n, n + 1u, n + 2u));

    std::vector<std::pair<u32, u32>> polyEdges;
    for (u32 pi = 0; pi < n; ++pi) {
        const Vec2d& P = work[pi];
        polyEdges.clear();
        std::vector<TriCC> kept;
        kept.reserve(tris.size());
        for (const auto& t : tris) {
            const f64 dx = P.x - t.cx;
            const f64 dy = P.y - t.cy;
            if (dx * dx + dy * dy <= t.r2 * (1.0 + 1e-9)) {
                polyEdges.emplace_back(t.a, t.b);
                polyEdges.emplace_back(t.b, t.c);
                polyEdges.emplace_back(t.c, t.a);
            } else {
                kept.push_back(t);
            }
        }
        tris = std::move(kept);
        for (size_t ei = 0; ei < polyEdges.size(); ++ei) {
            const auto [u, v] = polyEdges[ei];
            bool shared = false;
            for (size_t ej = 0; ej < polyEdges.size(); ++ej) {
                if (ei == ej) continue;
                const auto [ou, ov] = polyEdges[ej];
                if ((u == ou && v == ov) || (u == ov && v == ou)) { shared = true; break; }
            }
            if (!shared) tris.push_back(makeTri(u, v, pi));
        }
    }

    std::vector<CurvesDelaunayTri> out;
    out.reserve(tris.size());
    for (const auto& t : tris) {
        if (t.a >= n || t.b >= n || t.c >= n) continue;
        const Vec2d& A = work[t.a];
        const Vec2d& B = work[t.b];
        const Vec2d& C = work[t.c];
        const f64 area2 = std::abs((B.x - A.x) * (C.y - A.y) - (B.y - A.y) * (C.x - A.x));
        if (area2 < 1e-6) continue;
        // Filter excessively huge outer-hull bridge triangles in normalized [-1, 1]^2
        if (t.r2 > 2.25) continue;
        out.push_back({t.a, t.b, t.c});
    }
    return out;
}

Vec3f curvesHeightColor5Stop(f32 t) {
    const f32 c = std::clamp(t, 0.0f, 1.0f);
    static constexpr Vec3f kStops[5] = {
        {0.16f, 0.28f, 0.56f}, // Deep indigo-blue
        {0.17f, 0.56f, 0.68f}, // Teal
        {0.28f, 0.72f, 0.50f}, // Emerald
        {0.92f, 0.74f, 0.30f}, // Amber
        {0.92f, 0.42f, 0.32f}, // Warm coral
    };
    const f32 scaled = c * 4.0f;
    const int i0 = std::clamp(static_cast<int>(std::floor(scaled)), 0, 3);
    const f32 f  = scaled - static_cast<f32>(i0);
    return {
        kStops[i0].x + (kStops[i0 + 1].x - kStops[i0].x) * f,
        kStops[i0].y + (kStops[i0 + 1].y - kStops[i0].y) * f,
        kStops[i0].z + (kStops[i0 + 1].z - kStops[i0].z) * f,
    };
}

// Computes canonical selection frame (world * localPivot, supporting Symmetry occurrence & multi-selection),
// reference frame (World I or Object parent rigid frame), and measurement basis (World I or Object polar basis).
struct SelectionCoordContext {
    const std::vector<EntityId>* rootsPtr = nullptr;
    std::vector<EntityId>        fallbackRoots;
    Mat4d                 selFrame = Mat4d::identity();
    Mat4d                 refFrame = Mat4d::identity();
    Mat4d                 basis    = Mat4d::identity();
    bool                  symActive = false;
    Mat4d                 symSourceToOcc = Mat4d::identity();
    Mat4d                 symOccToSource = Mat4d::identity();
    bool                  hasWorldBounds = false;
    Vec3d                 worldMin{};
    Vec3d                 worldMax{};

    std::span<const EntityId> rootsSpan() const {
        return rootsPtr ? std::span<const EntityId>(*rootsPtr) : std::span<const EntityId>(fallbackRoots);
    }
};

bool measureRootsBoundsInBasis(const SceneStore& scene,
                               std::span<const EntityId> roots,
                               const Mat4d& basis,
                               bool symActive,
                               const Mat4d& symSourceToOcc,
                               std::span<const CanonicalMesh> meshes,
                               const mesh_edit::ComponentSelection* compSel,
                               Vec3d& outMin,
                               Vec3d& outMax,
                               f64* outRestMaxAbs = nullptr,
                               f64* outWorldMaxAbs = nullptr) {
    const Vec3d axX{basis.m[0], basis.m[1], basis.m[2]};
    const Vec3d axY{basis.m[4], basis.m[5], basis.m[6]};
    const Vec3d axZ{basis.m[8], basis.m[9], basis.m[10]};

    Vec3d mn{+1e30, +1e30, +1e30};
    Vec3d mx{-1e30, -1e30, -1e30};
    f64 restMax  = 0.0;
    f64 worldMax = 0.0;
    bool anyPt   = false;
    auto pushWorldPt = [&](Vec3d wp) {
        const Vec3d p{dot(wp, axX), dot(wp, axY), dot(wp, axZ)};
        mn.x = std::min(mn.x, p.x); mn.y = std::min(mn.y, p.y); mn.z = std::min(mn.z, p.z);
        mx.x = std::max(mx.x, p.x); mx.y = std::max(mx.y, p.y); mx.z = std::max(mx.z, p.z);
        worldMax = std::max({worldMax, std::abs(wp.x), std::abs(wp.y), std::abs(wp.z)});
        anyPt = true;
    };
    auto pushMeshAabb = [&](const Mat4d& dispW, const Aabb3f& b) {
        if (b.min.x > b.max.x) return;
        const Vec3d c{0.5 * (b.min.x + b.max.x), 0.5 * (b.min.y + b.max.y), 0.5 * (b.min.z + b.max.z)};
        const Vec3d e{0.5 * (b.max.x - b.min.x), 0.5 * (b.max.y - b.min.y), 0.5 * (b.max.z - b.min.z)};
        restMax = std::max({restMax,
                            static_cast<f64>(std::max(std::abs(b.min.x), std::abs(b.max.x))),
                            static_cast<f64>(std::max(std::abs(b.min.y), std::abs(b.max.y))),
                            static_cast<f64>(std::max(std::abs(b.min.z), std::abs(b.max.z)))});
        const Vec3d wc = dispW.transformPoint(c);
        const Vec3d wx{dispW.m[0], dispW.m[1], dispW.m[2]};
        const Vec3d wy{dispW.m[4], dispW.m[5], dispW.m[6]};
        const Vec3d wz{dispW.m[8], dispW.m[9], dispW.m[10]};
        const f64 pcx = dot(wc, axX), pcy = dot(wc, axY), pcz = dot(wc, axZ);
        const f64 rx = std::abs(dot(wx, axX)) * e.x + std::abs(dot(wy, axX)) * e.y + std::abs(dot(wz, axX)) * e.z;
        const f64 ry = std::abs(dot(wx, axY)) * e.x + std::abs(dot(wy, axY)) * e.y + std::abs(dot(wz, axY)) * e.z;
        const f64 rz = std::abs(dot(wx, axZ)) * e.x + std::abs(dot(wy, axZ)) * e.y + std::abs(dot(wz, axZ)) * e.z;
        mn.x = std::min(mn.x, pcx - rx); mx.x = std::max(mx.x, pcx + rx);
        mn.y = std::min(mn.y, pcy - ry); mx.y = std::max(mx.y, pcy + ry);
        mn.z = std::min(mn.z, pcz - rz); mx.z = std::max(mx.z, pcz + rz);
        const f64 wex = std::abs(wx.x) * e.x + std::abs(wy.x) * e.y + std::abs(wz.x) * e.z;
        const f64 wey = std::abs(wx.y) * e.x + std::abs(wy.y) * e.y + std::abs(wz.y) * e.z;
        const f64 wez = std::abs(wx.z) * e.x + std::abs(wy.z) * e.y + std::abs(wz.z) * e.z;
        worldMax = std::max({worldMax, std::abs(wc.x) + wex, std::abs(wc.y) + wey, std::abs(wc.z) + wez});
        anyPt = true;
    };

    // Fast O(N) path for large multi-selections (e.g. Ctrl+A on 500k objects):
    // zero unordered_sets, zero subtreeOf() allocations, zero per-vertex mesh loops!
    if (roots.size() > 64u && !scene.hasActiveGenerators()) {
        const u32 n = scene.count();
        const auto& worlds  = scene.worldTransforms();
        const auto& mIdxs   = scene.meshIndices();
        const auto& spheres = scene.localSpheres();
        const auto& flags   = scene.flags();
        const auto& parents = scene.parentSlots();
        const bool allSel   = (scene.selectedCount() == n);

        auto measureSlot = [&](u32 slot) {
            const Mat4d& w = worlds[slot];
            const u32 mIdx = mIdxs[slot];
            if (mIdx < meshes.size() && meshes[mIdx].bounds.min.x <= meshes[mIdx].bounds.max.x) {
                pushMeshAabb(w, meshes[mIdx].bounds);
            } else if (spheres[slot].r > 0.0f) {
                const auto& ls = spheres[slot];
                const Vec3d wc = w.transformPoint({ls.x, ls.y, ls.z});
                const f64 r = static_cast<f64>(ls.r) * w.maxAxisScale();
                const f64 pcx = dot(wc, axX), pcy = dot(wc, axY), pcz = dot(wc, axZ);
                mn.x = std::min(mn.x, pcx - r); mx.x = std::max(mx.x, pcx + r);
                mn.y = std::min(mn.y, pcy - r); mx.y = std::max(mx.y, pcy + r);
                mn.z = std::min(mn.z, pcz - r); mx.z = std::max(mx.z, pcz + r);
                worldMax = std::max({worldMax, std::abs(wc.x) + r, std::abs(wc.y) + r, std::abs(wc.z) + r});
                anyPt = true;
            }
        };

        if (allSel) {
            for (u32 slot = 0; slot < n; ++slot) measureSlot(slot);
        } else {
            for (u32 slot = 0; slot < n; ++slot) {
                bool included = (flags[slot] & kEntitySelected) != 0u;
                if (!included) {
                    u32 p = parents[slot];
                    u32 guard = 0u;
                    while (p != kInvalidU32 && p < n && guard++ < 64u) {
                        if (flags[p] & kEntitySelected) { included = true; break; }
                        p = parents[p];
                    }
                }
                if (included) measureSlot(slot);
            }
        }
        if (!anyPt) return false;
        outMin = mn; outMax = mx;
        if (outRestMaxAbs)  *outRestMaxAbs  = restMax;
        if (outWorldMaxAbs) *outWorldMaxAbs = worldMax;
        return true;
    }

    if (roots.size() == 1 && compSel &&
        (!compSel->vertices.empty() || !compSel->edges.empty() || !compSel->faces.empty())) {
        const EntityId sel = roots[0];
        if (sel.isValid() && scene.isAlive(sel)) {
            const u32 slot = scene.toDense(sel);
            const u32 mIdx = scene.meshIndices()[slot];
            const Mat4d& world = scene.worldTransforms()[slot];
            if (mIdx < meshes.size() && !meshes[mIdx].positions.empty()) {
                const CanonicalMesh& cm = meshes[mIdx];
                if (!compSel->vertices.empty() || !compSel->edges.empty()) {
                    const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                    auto pushLogical = [&](u32 lv) {
                        if (lv < topo.logicalPositions.size()) {
                            const Vec3f& p = topo.logicalPositions[lv];
                            restMax = std::max({restMax, static_cast<f64>(std::abs(p.x)), static_cast<f64>(std::abs(p.y)), static_cast<f64>(std::abs(p.z))});
                            pushWorldPt(world.transformPoint({p.x, p.y, p.z}));
                        }
                    };
                    for (u32 lv : compSel->vertices) pushLogical(lv);
                    for (const auto& ek : compSel->edges) {
                        pushLogical(ek.a);
                        pushLogical(ek.b);
                    }
                }
                for (u32 fi : compSel->faces) {
                    if (fi * 3 + 2 < cm.indices.size()) {
                        for (u32 k = 0; k < 3; ++k) {
                            const Vec3f& p = cm.positions[cm.indices[fi * 3 + k]];
                            restMax = std::max({restMax, static_cast<f64>(std::abs(p.x)), static_cast<f64>(std::abs(p.y)), static_cast<f64>(std::abs(p.z))});
                            pushWorldPt(world.transformPoint({p.x, p.y, p.z}));
                        }
                    }
                }
            }
        }
        if (anyPt) {
            outMin = mn; outMax = mx;
            if (outRestMaxAbs)  *outRestMaxAbs  = restMax;
            if (outWorldMaxAbs) *outWorldMaxAbs = worldMax;
            return true;
        }
    }

    std::unordered_set<u32> subtreeRaws;
    std::unordered_set<u32> ownersWithOcc;
    std::vector<EvaluatedOccurrence> freshOccs;
    for (EntityId root : roots) {
        for (EntityId desc : scene.subtreeOf(root)) {
            if (!scene.isAlive(desc)) continue;
            subtreeRaws.insert(desc.raw);
            const EntityKind dk = scene.kinds()[scene.toDense(desc)];
            if (dk == EntityKind::Cloner || dk == EntityKind::Instance || dk == EntityKind::Symmetry) {
                scene.collectGeneratorOccurrencesFor(desc, freshOccs);
            }
        }
    }
    for (const auto& occ : freshOccs) {
        if (!subtreeRaws.contains(occ.ownerId.raw)) continue;
        if (occ.meshIndex < meshes.size() && !meshes[occ.meshIndex].positions.empty()) {
            ownersWithOcc.insert(occ.ownerId.raw);
            const CanonicalMesh& cm = meshes[occ.meshIndex];
            for (const Vec3f& p : cm.positions) {
                restMax = std::max({restMax, static_cast<f64>(std::abs(p.x)), static_cast<f64>(std::abs(p.y)), static_cast<f64>(std::abs(p.z))});
                pushWorldPt(occ.world.transformPoint({p.x, p.y, p.z}));
            }
        }
    }
    auto consumedBySelectedGen = [&](EntityId eid) -> bool {
        EntityId cur = scene.parentOf(eid);
        while (cur.isValid() && scene.isAlive(cur)) {
            if (ownersWithOcc.contains(cur.raw)) {
                const EntityKind pk = scene.kinds()[scene.toDense(cur)];
                if (pk == EntityKind::Cloner || pk == EntityKind::Symmetry ||
                    pk == EntityKind::Boolean || pk == EntityKind::Unite) {
                    return true;
                }
            }
            cur = scene.parentOf(cur);
        }
        return false;
    };

    for (EntityId root : roots) {
        for (EntityId desc : scene.subtreeOf(root)) {
            if (!scene.isAlive(desc)) continue;
            if (ownersWithOcc.contains(desc.raw) || consumedBySelectedGen(desc)) continue;
            const u32 slot = scene.toDense(desc);
            const Mat4d dispW = symActive
                                    ? Mat4d::mulAffine(symSourceToOcc, scene.worldTransforms()[slot])
                                    : scene.worldTransforms()[slot];
            const u32 mIdx = scene.meshIndices()[slot];
            if (mIdx < meshes.size() && !meshes[mIdx].positions.empty()) {
                for (const Vec3f& p : meshes[mIdx].positions) {
                    restMax = std::max({restMax, static_cast<f64>(std::abs(p.x)), static_cast<f64>(std::abs(p.y)), static_cast<f64>(std::abs(p.z))});
                    pushWorldPt(dispW.transformPoint({p.x, p.y, p.z}));
                }
            } else if (const SplineNodeData* sd = scene.splineData(desc); sd && !sd->cage.vertices.empty()) {
                for (const auto& v : sd->cage.vertices) {
                    restMax = std::max({restMax, std::abs(v.pos.x), std::abs(v.pos.y), std::abs(v.pos.z)});
                    pushWorldPt(dispW.transformPoint(v.pos));
                }
            }
        }
    }

    if (!anyPt) return false;
    outMin = mn;
    outMax = mx;
    if (outRestMaxAbs)  *outRestMaxAbs  = restMax;
    if (outWorldMaxAbs) *outWorldMaxAbs = worldMax;
    return true;
}

bool buildSelectionCoordContext(const SceneStore& scene,
                                editor::CoordSpace space,
                                std::span<const CanonicalMesh> meshes,
                                const mesh_edit::ComponentSelection* compSel,
                                SelectionCoordContext& out) {
    const auto& cachedRoots = scene.selectedRootsCached();
    if (!cachedRoots.empty()) {
        out.rootsPtr = &cachedRoots;
    } else {
        out.rootsPtr = nullptr;
        out.fallbackRoots.clear();
        const EntityId sel = scene.selectedEntity();
        if (!sel.isValid() || !scene.isAlive(sel)) return false;
        out.fallbackRoots.push_back(sel);
    }
    const auto roots = out.rootsSpan();
    const EntityId lead = roots[0];
    if (!lead.isValid() || !scene.isAlive(lead)) return false;
    const u32 leadSlot = scene.toDense(lead);

    out.symActive = false;
    out.symSourceToOcc = Mat4d::identity();
    out.symOccToSource = Mat4d::identity();
    if (scene.selectedCount() == 1) {
        const auto& symOcc = scene.activeSymmetryOccurrence();
        if (symOcc.active && symOcc.sourceId == lead) {
            out.symActive      = true;
            out.symSourceToOcc = symOcc.sourceToOcc;
            out.symOccToSource = Mat4d::inverseAffine(symOcc.sourceToOcc);
        }
    }

    Mat4d leadFrame = Mat4d::mulAffine(scene.computeLiveWorldTransform(leadSlot), scene.localPivots()[leadSlot]);
    if (out.symActive) {
        leadFrame = Mat4d::mulAffine(out.symSourceToOcc, leadFrame);
    }

    const bool hasComp = (roots.size() == 1 && compSel &&
                          (!compSel->vertices.empty() || !compSel->edges.empty() || !compSel->faces.empty()));
    out.hasWorldBounds = false;
    if (roots.size() == 1 && !hasComp) {
        out.selFrame = leadFrame;
    } else {
        Vec3d wMn{}, wMx{};
        Vec3d center{};
        if (measureRootsBoundsInBasis(scene, roots, Mat4d::identity(), false, Mat4d::identity(), meshes, compSel, wMn, wMx)) {
            center = (wMn + wMx) * 0.5;
            out.hasWorldBounds = true;
            out.worldMin = wMn;
            out.worldMax = wMx;
        } else {
            for (EntityId rid : roots) {
                const u32 rs = scene.toDense(rid);
                center = center + Mat4d::mulAffine(scene.computeLiveWorldTransform(rs), scene.localPivots()[rs]).translationVec();
            }
            center = center * (1.0 / static_cast<f64>(roots.size()));
        }
        out.selFrame = (space == editor::CoordSpace::World) ? Mat4d::identity() : Mat4d::polarDecomposeBasis(leadFrame);
        out.selFrame.m[12] = center.x;
        out.selFrame.m[13] = center.y;
        out.selFrame.m[14] = center.z;
    }

    out.refFrame = Mat4d::identity();
    if (space == editor::CoordSpace::Object) {
        const u32 pSlot = scene.parentSlots()[leadSlot];
        if (pSlot != kInvalidU32 && scene.kinds()[pSlot] != EntityKind::Cloner) {
            const Mat4d pw = scene.computeLiveWorldTransform(pSlot);
            out.refFrame = Mat4d::polarDecomposeBasis(pw);
            out.refFrame.m[12] = pw.m[12];
            out.refFrame.m[13] = pw.m[13];
            out.refFrame.m[14] = pw.m[14];
        }
    }

    out.basis = (space == editor::CoordSpace::World) ? Mat4d::identity() : Mat4d::polarDecomposeBasis(out.selFrame);
    out.basis.m[12] = out.basis.m[13] = out.basis.m[14] = 0.0;
    return true;
}

// Computes true oriented (Object) or world-aligned (World) bounding box size in scene meters for selected entity/components
bool measureSelectedTrueSizeMeters(const SceneStore& scene,
                                   EntityId /*sel*/,
                                   editor::CoordSpace space,
                                   std::span<const CanonicalMesh> meshes,
                                   const mesh_edit::ComponentSelection* compSel,
                                   Vec3d& outSizeMeters,
                                   f64* outRestMaxAbs = nullptr,
                                   f64* outWorldMaxAbs = nullptr) {
    SelectionCoordContext ctx{};
    if (!buildSelectionCoordContext(scene, space, meshes, compSel, ctx)) return false;
    Vec3d mn{}, mx{};
    if (!measureRootsBoundsInBasis(scene, ctx.rootsSpan(), ctx.basis, ctx.symActive, ctx.symSourceToOcc,
                                   meshes, compSel, mn, mx, outRestMaxAbs, outWorldMaxAbs)) {
        return false;
    }
    outSizeMeters = {std::max(0.0, mx.x - mn.x), std::max(0.0, mx.y - mn.y), std::max(0.0, mx.z - mn.z)};
    return true;
}

} // namespace

bool EditorUi::resolveFieldAnimChannel(const SceneStore& scene,
                                       u32 fid,
                                       Guid128& outGuid,
                                       AnimChannelKind& outCh,
                                       std::string& outPropPath,
                                       f64* outRawVal,
                                       std::string* outLabel) const {
    outPropPath.clear();
    if (isMaterialField(fid) && activeMaterial_ < scene.materials().size()) {
        const auto& m = scene.materials()[activeMaterial_];
        outGuid = m.uid;
        f64 rv = 0.0;
        const char* lbl = nullptr;
        switch (fid) {
        case kMatHue:    outCh = AnimChannelKind::MatHue;   rv = m.h; lbl = "H"; break;
        case kMatSat:    outCh = AnimChannelKind::CustomProperty; outPropPath = "mat.s"; rv = m.s; lbl = "S"; break;
        case kMatLit:    outCh = AnimChannelKind::CustomProperty; outPropPath = "mat.l"; rv = m.l; lbl = "L"; break;
        case kMatEmm:    outCh = AnimChannelKind::CustomProperty; outPropPath = "mat.emm"; rv = m.emm; lbl = "Emissive"; break;
        case kMatRough:  outCh = AnimChannelKind::MatRough; rv = m.rough; lbl = "Roughness"; break;
        case kMatMetal:  outCh = AnimChannelKind::MatMetal; rv = m.metal; lbl = "Metalness"; break;
        case kMatOpac:   outCh = AnimChannelKind::MatOpac;  rv = m.opac;  lbl = "Transparency"; break;
        case kMatBump:   outCh = AnimChannelKind::CustomProperty; outPropPath = "mat.bump"; rv = m.bump; lbl = "Normal"; break;
        case kMatIor:    outCh = AnimChannelKind::CustomProperty; outPropPath = "mat.ior"; rv = m.ior; lbl = "IOR"; break;
        case kMatSss:    outCh = AnimChannelKind::CustomProperty; outPropPath = "mat.sss"; rv = m.sss; lbl = "SSS"; break;
        case kMatSssRad: outCh = AnimChannelKind::CustomProperty; outPropPath = "mat.sssRadius"; rv = m.sssRadius; lbl = "SSS radius"; break;
        default: return false;
        }
        if (outRawVal) *outRawVal = rv;
        if (outLabel && lbl) *outLabel = m.name + "." + lbl;
        return true;
    }

    const EntityId selE = scene.selectedEntity();
    if (!selE.isValid() || !scene.isAlive(selE)) return false;
    const u32 sl = scene.toDense(selE);
    outGuid = scene.guids()[sl];
    const std::string& eName = scene.names()[sl];

    if (fid >= kPosX && fid <= kSclZ) {
        outCh = static_cast<AnimChannelKind>(fid - kPosX);
        if (outRawVal) {
            const Mat4d& lf = scene.localTransforms()[sl];
            const Vec3d tr  = lf.translationVec();
            const Vec3d rt  = Mat4d::extractEulerXYZ(lf) * (180.0 / kPiD);
            const Vec3d scv = lf.columnLengths();
            if (fid == kPosX) *outRawVal = tr.x;
            else if (fid == kPosY) *outRawVal = tr.y;
            else if (fid == kPosZ) *outRawVal = tr.z;
            else if (fid == kRotX) *outRawVal = rt.x;
            else if (fid == kRotY) *outRawVal = rt.y;
            else if (fid == kRotZ) *outRawVal = rt.z;
            else if (fid == kSclX) *outRawVal = scv.x;
            else if (fid == kSclY) *outRawVal = scv.y;
            else                   *outRawVal = scv.z;
        }
        if (outLabel) {
            static constexpr const char* kPsrLbls[9] = {"pos.x","pos.y","pos.z","rot.x","rot.y","rot.z","scl.x","scl.y","scl.z"};
            *outLabel = truncStr(eName, 8) + "." + kPsrLbls[fid - kPosX];
        }
        return true;
    }
    if (fid == kLightInt) {
        if (const auto* lp = scene.lightParams(selE)) {
            outCh = AnimChannelKind::LightIntensity;
            if (outRawVal) *outRawVal = lp->intensity;
            if (outLabel) *outLabel = truncStr(eName, 8) + ".int";
            return true;
        }
    } else if (fid == kLightTemp) {
        if (const auto* lp = scene.lightParams(selE)) {
            outCh = AnimChannelKind::CustomProperty; outPropPath = "light.temperatureK";
            if (outRawVal) *outRawVal = lp->temperatureK;
            if (outLabel) *outLabel = truncStr(eName, 8) + ".temp";
            return true;
        }
    } else if (fid == kLightRad) {
        if (const auto* lp = scene.lightParams(selE)) {
            outCh = AnimChannelKind::CustomProperty; outPropPath = "light.radius";
            if (outRawVal) *outRawVal = lp->radius;
            if (outLabel) *outLabel = truncStr(eName, 8) + ".rad";
            return true;
        }
    } else if (fid == kExtDepth) {
        if (const auto* ep = scene.extrudeParams(selE)) {
            outCh = AnimChannelKind::ExtrudeDepth;
            if (outRawVal) *outRawVal = ep->depth;
            if (outLabel) *outLabel = truncStr(eName, 8) + ".depth";
            return true;
        }
    } else if (fid == kExtBevel || fid == kExtEndBevel) {
        if (const auto* ep = scene.extrudeParams(selE)) {
            outCh = AnimChannelKind::CustomProperty;
            outPropPath = (fid == kExtBevel) ? "extrude.bevel" : "extrude.endBevel";
            if (outRawVal) *outRawVal = (fid == kExtBevel)
                ? (ep->startBevelSize >= 0.0 ? ep->startBevelSize : ep->bevelSize)
                : (ep->endBevelSize >= 0.0 ? ep->endBevelSize : ep->bevelSize);
            if (outLabel) *outLabel = truncStr(eName, 8) + (fid == kExtBevel ? ".bevel" : ".endBevel");
            return true;
        }
    } else if (fid == kCamFov || fid == kCamResX || fid == kCamResY || fid == kCamSamples) {
        if (const auto* cp = scene.cameraParams(selE)) {
            outCh = AnimChannelKind::CustomProperty;
            if (fid == kCamFov)          { outPropPath = "camera.fov";     if (outRawVal) *outRawVal = cp->fovDeg; }
            else if (fid == kCamResX)    { outPropPath = "camera.resX";    if (outRawVal) *outRawVal = static_cast<f64>(cp->resX); }
            else if (fid == kCamResY)    { outPropPath = "camera.resY";    if (outRawVal) *outRawVal = static_cast<f64>(cp->resY); }
            else                         { outPropPath = "camera.samples"; if (outRawVal) *outRawVal = static_cast<f64>(cp->samples); }
            if (outLabel) *outLabel = truncStr(eName, 8) + "." + outPropPath;
            return true;
        }
    } else if (fid == kPlantGrowth || fid == kPlantDay || fid == kPlantDensity) {
        if (const auto* pp = scene.plantParams(selE)) {
            outCh = AnimChannelKind::CustomProperty;
            if (fid == kPlantGrowth)     { outPropPath = "plant.growth";  if (outRawVal) *outRawVal = pp->growth; }
            else if (fid == kPlantDay)   { outPropPath = "plant.day";     if (outRawVal) *outRawVal = pp->dayOfYear; }
            else                         { outPropPath = "plant.density"; if (outRawVal) *outRawVal = pp->density; }
            if (outLabel) *outLabel = truncStr(eName, 8) + "." + outPropPath;
            return true;
        }
    } else if (fid == kLatAngle) {
        if (const auto* lp = scene.latheParams(selE)) {
            outCh = AnimChannelKind::CustomProperty; outPropPath = "lathe.angle";
            if (outRawVal) *outRawVal = lp->angleDeg;
            if (outLabel) *outLabel = truncStr(eName, 8) + ".angle";
            return true;
        }
    } else if (fid == kSwpTwist || fid == kSwpScale) {
        if (const auto* sp = scene.sweepParams(selE)) {
            outCh = AnimChannelKind::CustomProperty;
            outPropPath = (fid == kSwpTwist) ? "sweep.twist" : "sweep.scale";
            if (outRawVal) *outRawVal = (fid == kSwpTwist) ? sp->twistDeg : sp->scaleEnd;
            if (outLabel) *outLabel = truncStr(eName, 8) + (fid == kSwpTwist ? ".twist" : ".scale");
            return true;
        }
    } else if (fid == kUniteSmooth) {
        if (const auto* up = scene.uniteParams(selE)) {
            outCh = AnimChannelKind::CustomProperty; outPropPath = "unite.smoothing";
            if (outRawVal) *outRawVal = up->smoothing;
            if (outLabel) *outLabel = truncStr(eName, 8) + ".smooth";
            return true;
        }
    } else if (fid == kClnRadius || fid == kClnAngle || fid == kClnSplineStep || fid == kClnSplineOffset) {
        if (const auto* cp = scene.clonerParams(selE)) {
            outCh = AnimChannelKind::CustomProperty;
            if (fid == kClnRadius)           { outPropPath = "cloner.radius";       if (outRawVal) *outRawVal = cp->radius; }
            else if (fid == kClnAngle)       { outPropPath = "cloner.angle";        if (outRawVal) *outRawVal = cp->endAngleDeg; }
            else if (fid == kClnSplineStep)  { outPropPath = "cloner.splineStep";   if (outRawVal) *outRawVal = cp->splineStep; }
            else                             { outPropPath = "cloner.splineOffset"; if (outRawVal) *outRawVal = cp->splineOffset; }
            if (outLabel) *outLabel = truncStr(eName, 8) + "." + outPropPath;
            return true;
        }
    } else if (isMorphWeightField(fid)) {
        const u32 pIdx = (fid == kMorphWeight) ? 0u : (fid - kMorphWeightBase);
        if (const auto* mt = scene.morphTag(selE); mt && pIdx < mt->poses.size()) {
            outCh = AnimChannelKind::CustomProperty;
            const std::string canonicalPath = !mt->uid.empty()
                ? ("tag:" + mt->uid + ":" + mt->poses[pIdx].name)
                : ("morph." + std::to_string(pIdx));
            const std::string legacyPath = "morph." + std::to_string(pIdx);
            if (!mt->uid.empty() && !scene.animation().findTrack(outGuid, outCh, canonicalPath) &&
                scene.animation().findTrack(outGuid, outCh, legacyPath)) {
                outPropPath = legacyPath;
            } else {
                outPropPath = canonicalPath;
            }
            if (outRawVal) *outRawVal = mt->poses[pIdx].weight;
            if (outLabel) *outLabel = mt->poses[pIdx].name;
            return true;
        }
    }
    return false;
}

void EditorUi::resolveFieldAnimState(const SceneStore& scene, u32 fid, bool& outTracked, bool& outKeyed) const {
    outTracked = false;
    outKeyed   = false;
    Guid128 g{};
    AnimChannelKind ch = AnimChannelKind::PosX;
    std::string pPath;
    if (!resolveFieldAnimChannel(scene, fid, g, ch, pPath)) return;
    const f64 cf = scene.animation().timeline().currentFrame;
    const auto* tr = scene.animation().findTrack(g, ch, pPath);
    if (tr && !tr->keys.empty()) {
        outTracked = true;
        if (tr->hasKeyNear(cf)) outKeyed = true;
    }
}

std::vector<const AnimationTrack*> EditorUi::resolveVisibleCurveTracks(const SceneStore& scene,
                                                                       std::vector<std::string>* outLabels) const {
    std::vector<const AnimationTrack*> out;
    if (outLabels) outLabels->clear();
    const auto& tracks = scene.animation().tracks();
    auto pushTrack = [&](const AnimationTrack* tr, const std::string& preferredLabel) {
        if (!tr || tr->keys.empty()) return;
        for (const auto* ex : out) {
            if (ex == tr) return;
        }
        out.push_back(tr);
        if (outLabels) {
            outLabels->push_back(preferredLabel.empty() ? curveTrackShortLabel(scene, *tr) : preferredLabel);
        }
    };

    if (!curvesChannels_.empty()) {
        for (const auto& ch : curvesChannels_) {
            if (const auto* tr = scene.animation().findTrack(ch.targetGuid, ch.channel, ch.propertyPath)) {
                pushTrack(tr, ch.label);
            }
        }
        if (!out.empty()) return out;
    }

    // Fallback when no explicit channel set is populated (e.g. opened via timeline/API):
    // show selected entity's non-empty tracks matching curvesChannelMask_, or all non-empty scene tracks!
    if (const EntityId sel = scene.selectedEntity(); sel.isValid() && scene.isAlive(sel)) {
        const Guid128 gSel = scene.guids()[scene.toDense(sel)];
        for (const auto& tr : tracks) {
            if (tr.targetGuid != gSel || tr.keys.empty()) continue;
            const bool maskOk =
                (tr.channel >= AnimChannelKind::PosX && tr.channel <= AnimChannelKind::PosZ) ? ((curvesChannelMask_ & 1u) != 0u) :
                (tr.channel >= AnimChannelKind::RotX && tr.channel <= AnimChannelKind::RotZ) ? ((curvesChannelMask_ & 2u) != 0u) :
                (tr.channel >= AnimChannelKind::SclX && tr.channel <= AnimChannelKind::SclZ) ? ((curvesChannelMask_ & 4u) != 0u) : true;
            if (maskOk) pushTrack(&tr, {});
        }
    }
    if (out.empty()) {
        for (const auto& tr : tracks) {
            if (!tr.keys.empty()) pushTrack(&tr, {});
        }
    }
    return out;
}

void EditorUi::openCurveChannels(const std::vector<CurveChannelDesc>& descs, bool append) {
    if (descs.empty()) return;
    if (!showCurves_ || !append) {
        curvesChannels_ = descs;
    } else {
        for (const auto& d : descs) {
            if (std::find(curvesChannels_.begin(), curvesChannels_.end(), d) == curvesChannels_.end()) {
                curvesChannels_.push_back(d);
            }
        }
    }
    showCurves_         = true;
    curvesFitRequested_ = true;
    curvesChannelMask_  = 0u;
    for (const auto& d : curvesChannels_) {
        if (d.channel >= AnimChannelKind::PosX && d.channel <= AnimChannelKind::PosZ) curvesChannelMask_ |= 1u;
        else if (d.channel >= AnimChannelKind::RotX && d.channel <= AnimChannelKind::RotZ) curvesChannelMask_ |= 2u;
        else if (d.channel >= AnimChannelKind::SclX && d.channel <= AnimChannelKind::SclZ) curvesChannelMask_ |= 4u;
    }
    if (curvesChannelMask_ == 0u) curvesChannelMask_ = 7u;
}

void EditorUi::setCurvesViewFromApi(const SceneStore& scene,
                                    bool open,
                                    const std::string& mode,
                                    const std::vector<u32>& axes,
                                    bool fit) {
    showCurves_ = open;
    if (mode == "2d" || mode == "2D")      curvesViewMode_ = 1u;
    else if (mode == "3d" || mode == "3D") curvesViewMode_ = 2u;
    else if (mode == "time" || mode == "1d" || mode == "1D") curvesViewMode_ = 0u;

    const auto visible = resolveVisibleCurveTracks(scene);
    const u32 n = static_cast<u32>(visible.size());
    if (n < 2u) curvesViewMode_ = 0u;
    else if (n < 3u && curvesViewMode_ == 2u) curvesViewMode_ = 1u;

    if (!axes.empty() && n > 0u) {
        for (size_t i = 0; i < std::min<size_t>(axes.size(), 3u); ++i) {
            curvesAxisIdx_[i] = axes[i] % n;
        }
    } else if (n > 0u) {
        for (size_t i = 0; i < 3u; ++i) {
            curvesAxisIdx_[i] = static_cast<u32>(i) % n;
        }
    }
    if (fit || open) {
        curvesFitRequested_ = true;
        curves2dPan_        = {0.0f, 0.0f};
        curves2dZoom_       = 1.0f;
        curves3dYaw_        = 0.65f;
        curves3dPitch_      = 0.55f;
        curves3dDist_       = 3.1f;
        curves3dPan_        = {0.0f, 0.0f};
    }
}

bool EditorUi::getCurvesStateForApi(const SceneStore& scene,
                                    bool& outOpen,
                                    std::string& outMode,
                                    std::vector<u32>& outAxes,
                                    u32& outChannels,
                                    u32& outSamples,
                                    u32& outTriangles) const {
    const auto visible = resolveVisibleCurveTracks(scene);
    const u32 n = static_cast<u32>(visible.size());
    u8 effMode = curvesViewMode_;
    if (n < 2u) effMode = 0u;
    else if (n < 3u && effMode == 2u) effMode = 1u;

    outOpen     = showCurves_;
    outMode     = (effMode == 2u) ? "3d" : (effMode == 1u ? "2d" : "time");
    outChannels = n;
    outAxes.clear();
    if (n > 0u) {
        const u32 axisCnt = (effMode == 2u) ? std::min<u32>(n, 3u) : (effMode == 1u ? std::min<u32>(n, 2u) : 1u);
        for (u32 i = 0; i < axisCnt; ++i) {
            outAxes.push_back(curvesAxisIdx_[i] % n);
        }
    }

    const auto& tl = scene.animation().timeline();
    const auto sampleFrames = collectCurvesSampleFrames(visible, tl.startFrame, tl.endFrame);
    outSamples   = static_cast<u32>(sampleFrames.size());
    outTriangles = 0u;

    if (effMode == 2u && n >= 3u && sampleFrames.size() >= 3u) {
        const AnimationTrack* trX = visible[curvesAxisIdx_[0] % n];
        const AnimationTrack* trY = visible[curvesAxisIdx_[1] % n];
        f64 mnX = 1e30, mxX = -1e30, mnY = 1e30, mxY = -1e30;
        std::vector<Vec2d> xy;
        xy.reserve(sampleFrames.size());
        for (f64 f : sampleFrames) {
            const f64 vx = trX->evaluate(f);
            const f64 vy = trY->evaluate(f);
            mnX = std::min(mnX, vx); mxX = std::max(mxX, vx);
            mnY = std::min(mnY, vy); mxY = std::max(mxY, vy);
            xy.push_back({vx, vy});
        }
        const f64 sx = std::max(mxX - mnX, 1e-6);
        const f64 sy = std::max(mxY - mnY, 1e-6);
        for (Vec2d& p : xy) {
            p.x = ((p.x - mnX) / sx) * 2.0 - 1.0;
            p.y = ((p.y - mnY) / sy) * 2.0 - 1.0;
        }
        std::vector<u32> uniqMap;
        const auto tris = buildCurvesDelaunay2D(xy, uniqMap);
        outTriangles = static_cast<u32>(tris.size());
    }
    return true;
}

void EditorUi::handleDocKeyInput(SceneStore& scene, const gpu::WindowInputState& input) {
    std::string txt = scene.documentation().text();
    docCaret_ = std::min(docCaret_, txt.size());
    bool changed = false;
    const bool docCtrl  = input.keyPressedCtrl || input.ctrlDown;
    const bool docShift = input.shiftDown;

    if (input.keyPressed == VK_ESCAPE) {
        editingDoc_ = false;
        scene.documentation().sealUndoBarrier();
        return;
    }
    if (docCtrl && input.keyPressed == 'Z') {
        if (docShift) scene.documentation().redo();
        else          scene.documentation().undo();
        docCaret_ = std::min(docCaret_, scene.documentation().text().size());
        return;
    }
    if (docCtrl && input.keyPressed == 'Y') {
        scene.documentation().redo();
        docCaret_ = std::min(docCaret_, scene.documentation().text().size());
        return;
    }
    if (docCtrl && input.keyPressed == 'C') {
        gpu::Win32Window::copyTextToClipboard(nullptr, txt);
        return;
    }
    if (docCtrl && input.keyPressed == 'V') {
        std::string clip;
        if (gpu::Win32Window::readTextFromClipboard(nullptr, clip) && !clip.empty()) {
            std::string clean;
            clean.reserve(clip.size());
            for (char c : clip) { if (c != '\r') clean.push_back(c); }
            std::string cand = txt;
            cand.insert(docCaret_, clean);
            if (SceneDocStore::utf16CodeUnitCount(cand) <= SceneDocStore::kMaxUtf16CodeUnits) {
                scene.documentation().sealUndoBarrier();
                docCaret_ += clean.size();
                scene.documentation().setText(std::move(cand), true, -1.0);
                scene.documentation().sealUndoBarrier();
            } else {
                showToast("Documentation 1 MiB limit reached");
            }
        }
        return;
    }
    if (input.keyPressed == VK_LEFT) {
        docCaret_ = utf8PrevChar(txt, docCaret_);
        scene.documentation().sealUndoBarrier();
    } else if (input.keyPressed == VK_RIGHT) {
        docCaret_ = utf8NextChar(txt, docCaret_);
        scene.documentation().sealUndoBarrier();
    } else if (input.keyPressed == VK_HOME) {
        size_t ls = txt.rfind('\n', docCaret_ > 0 ? docCaret_ - 1 : 0);
        docCaret_ = (ls == std::string::npos || docCaret_ == 0) ? 0 : (ls + 1);
        scene.documentation().sealUndoBarrier();
    } else if (input.keyPressed == VK_END) {
        size_t le = txt.find('\n', docCaret_);
        docCaret_ = (le == std::string::npos) ? txt.size() : le;
        scene.documentation().sealUndoBarrier();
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
        scene.documentation().sealUndoBarrier();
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
        scene.documentation().sealUndoBarrier();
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
        if (SceneDocStore::utf16CodeUnitCount(txt) + 1u <= SceneDocStore::kMaxUtf16CodeUnits) {
            txt.insert(docCaret_, 1, '\n');
            ++docCaret_;
            changed = true;
        }
    } else if (!input.textInput.empty() && !input.ctrlDown) {
        std::string add;
        for (u8 b : input.textInput) {
            if (b >= 32u || b >= 0x80u) add.push_back(static_cast<char>(b));
        }
        if (!add.empty()) {
            if (SceneDocStore::utf16CodeUnitCount(txt) + SceneDocStore::utf16CodeUnitCount(add) <= SceneDocStore::kMaxUtf16CodeUnits) {
                txt.insert(docCaret_, add);
                docCaret_ += add.size();
                changed = true;
            } else {
                showToast("Documentation 1 MiB limit reached");
            }
        }
    }
    if (changed) {
        scene.documentation().setText(std::move(txt), true, Clock::nowSeconds());
    }
}

void EditorUi::switchMorphModeWithUndo(SceneStore& scene,
                                       EntityId entity,
                                       MorphMode afterMode,
                                       std::span<CanonicalMesh> meshes) {
    const EntityId owner = scene.resolveMorphOwner(entity);
    if (!owner.isValid() || !scene.isAlive(owner)) return;
    auto* mt = scene.morphTag(owner);
    if (!mt || mt->mode == afterMode) return;

    const MorphTag beforeTag = *mt;
    const MorphMode beforeMode = mt->mode;
    const auto beforeTl = scene.animation().timeline();

    // Leaving Edit restores isolated pose/weights/timeline session first
    if (beforeMode == MorphMode::Edit) {
        scene.exitMorphEditSession(owner);
        mt = scene.morphTag(owner);
        if (!mt) return;
    }

    // Leaving Modelling adapts rest reference to any edits made while in Modelling mode
    if (beforeMode == MorphMode::Modelling) {
        if (mt->isSplineDomain) {
            const EntityId spSrc = scene.resolveSplineSource(owner);
            if (spSrc.isValid() && scene.isAlive(spSrc)) {
                if (const auto* sd = scene.splineData(spSrc)) {
                    mt->adaptSplineReference(sd->cage);
                }
            }
        } else {
            const u32 mi = scene.meshIndices()[scene.toDense(owner)];
            if (mi < meshes.size()) {
                mt->adaptPolygonReference(meshes[mi]);
            }
        }
    }

    if (afterMode == MorphMode::Edit) {
        scene.enterMorphEditSession(owner);
    } else {
        mt->mode = afterMode;
        if (afterMode == MorphMode::Modelling && mt->isSplineDomain) {
            const EntityId spSrc = scene.resolveSplineSource(owner);
            if (spSrc.isValid() && scene.isAlive(spSrc)) {
                if (const auto* sd = scene.splineData(spSrc); sd && !mt->restCage.vertices.empty()) {
                    SplineNodeData restSd = *sd;
                    restSd.cage = mt->restCage;
                    scene.setSplineData(spSrc, std::move(restSd), false);
                }
            }
        }
    }
    mt = scene.morphTag(owner);
    if (!mt) return;
    const MorphTag afterTag = *mt;
    const auto afterTl = scene.animation().timeline();
    scene.markCadDirty();

    const Guid128 g = scene.guids()[scene.toDense(owner)];
    HistoryEntry he{};
    he.label = "Morph Mode";
    HistoryCustomOp op{};
    op.approxBytes = (beforeTag.poses.size() + afterTag.poses.size()) * 1024u + 512u;
    op.undoFn = [s = &scene, g, beforeTag, beforeTl]() {
        if (EntityId e = s->findByGuid(g); e.isValid() && s->isAlive(e)) {
            if (auto* m = s->morphTag(e)) { *m = beforeTag; s->markCadDirty(); }
        }
        s->animation().timeline().currentFrame = beforeTl.currentFrame;
    };
    op.redoFn = [s = &scene, g, afterTag, afterTl]() {
        if (EntityId e = s->findByGuid(g); e.isValid() && s->isAlive(e)) {
            if (auto* m = s->morphTag(e)) { *m = afterTag; s->markCadDirty(); }
        }
        s->animation().timeline().currentFrame = afterTl.currentFrame;
    };
    he.ops.push_back(std::move(op));
    scene.commitHistory(std::move(he));
}

void EditorUi::syncActiveMaterialToSelection(const SceneStore& scene) {
    if (selectionArea_ == SelectionArea::Materials) return;
    const EntityId sel = scene.selectedEntity();
    if (!sel.isValid() || !scene.isAlive(sel)) return;
    const u32 mid = scene.effectiveMaterialId(sel);
    if (mid < scene.materials().size()) {
        activeMaterial_ = mid;
    } else if (!scene.materials().empty()) {
        activeMaterial_ = 0u;
    }
}

EntityId EditorUi::browserRowEntityAtPx(const SceneStore& scene, f32 xPx, f32 yPx) const {
    if (!insideRect(xPx, yPx, lastBrowserRect_)) return EntityId::invalid();
    const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
    if (totalRows == 0u) return EntityId::invalid();
    const u32 firstRow = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(totalRows - 1u)));
    for (const auto& [off, r] : lastVisibleRowRects_) {
        if (insideRect(xPx, yPx, r) && firstRow + off < totalRows) {
            const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
            if (sl < scene.count()) return scene.entityIds()[sl];
        }
    }
    return EntityId::invalid();
}

bool EditorUi::consumeUvProjectionChanged(EntityId& outEnt, Mat4d& outBefore, Mat4d& outAfter, bool& outBeforeHad, bool& outRecordUndo) {
    if (!uvProjDirty_) return false;
    uvProjDirty_  = false;
    outEnt        = uvProjTarget_;
    outBefore     = uvProjBeforeMat_;
    outAfter      = uvProjAfterMat_;
    outBeforeHad  = uvProjBeforeHad_;
    outRecordUndo = uvProjRecordUndo_;
    return true;
}

void EditorUi::openCameraTargetMenu(f32 xPx, f32 yPx, bool dragArmed) {
    menuDragReleaseArmed_ = dragArmed;
    menuPressOriginAct_   = dragArmed ? kActCamBtn : 0u;
    PopupMenuItem tgt{};
    tgt.label     = "Target";
    tgt.hostEvent = EditorHostEvent::CreateTarget;
    tgt.iconOnly  = true;
    tgt.icon      = IconId::Target;
    openMenu(xPx, yPx, "camera-tools", {tgt});
}

void EditorUi::commitOneShotMaterialEdit(SceneStore& scene,
                                         const std::function<bool(MaterialRecord&)>& mutator,
                                         const char* undoLabel) {
    if (activeMaterial_ >= scene.materials().size()) return;
    const u32 origId = activeMaterial_;
    const bool allowSharedSplit = (selectionArea_ != SelectionArea::Materials) || scene.isDefaultMaterial(origId);
    if (allowSharedSplit) {
        const auto sel = scene.selectedEntities();
        std::vector<std::pair<EntityId, u32>> beforeAssigns;
        const u32 tempId = scene.beginAutoSplitMaterialEdit(origId, sel, beforeAssigns);
        if (tempId != kInvalidU32) {
            MaterialRecord m = scene.materials()[tempId];
            if (!mutator(m)) {
                scene.rollbackAutoSplitMaterialEdit(tempId, beforeAssigns);
                return;
            }
            scene.updateMaterial(tempId, m);
            activeMaterial_ = scene.commitAutoSplitMaterialEdit(tempId, origId, beforeAssigns);
            return;
        }
    }
    if (scene.isDefaultMaterial(origId)) return;
    const MaterialRecord beforeMat = scene.materials()[origId];
    MaterialRecord afterMat = beforeMat;
    if (!mutator(afterMat)) return;
    scene.updateMaterial(origId, afterMat);
    const u32 matchId = scene.findIdenticalMaterial(origId, true);
    if (matchId == kInvalidU32) {
        scene.updateMaterialWithUndo(origId, beforeMat, afterMat);
        return;
    }
    // Single atomic Undo entry for value change + deduplicating rejoin!
    scene.updateMaterial(origId, beforeMat);
    const u32 startDepth = scene.undoDepth();
    scene.updateMaterialWithUndo(origId, beforeMat, afterMat);
    activeMaterial_ = scene.deduplicateMaterialIfIdenticalWithUndo(origId);
    scene.coalesceUndoEntriesSince(startDepth, undoLabel ? undoLabel : "Edit Material");
}

void EditorUi::ensureEditableMaterial(SceneStore& scene, editor::CommandBus& bus) {
    (void)bus;
    if (activeMaterial_ >= scene.materials().size()) return;
    const bool isDef = scene.isDefaultMaterial(activeMaterial_);
    // In Materials Shelf focus, editing a non-Default material modifies the shared material directly!
    if (selectionArea_ == SelectionArea::Materials && !isDef) return;
    const bool isLiveDrag = isScrubbing();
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
    const auto sel = scene.selectedEntities();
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
        const u32 startDepth = scene.undoDepth();
        activeMaterial_ = scene.addMaterialWithUndo(std::move(cloned));
        if (!sel.empty()) {
            scene.setEntityMaterialWithUndo(sel, activeMaterial_);
        }
        scene.coalesceUndoEntriesSince(startDepth, "Split Material");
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

    // 3D Cubic UV Projection Mode (OP-13.06): Coordinate Manager displays the projection box frame!
    if (uvProjActive_ && uvProjTarget_.isValid() && scene.isAlive(uvProjTarget_)) {
        const u32 sl = scene.toDense(uvProjTarget_);
        const u32 mi = scene.meshIndices()[sl];
        const auto* sp = scene.splinePatchParams(uvProjTarget_);
        const Mat4d world = scene.computeLiveWorldTransform(sl);
        Mat4d localProj = SceneStore::initialCubicProjectionForWorld(world);
        if (mi < meshes.size() && meshes[mi].hasCustomUvProjection) localProj = meshes[mi].uvProjectionMatrix;
        else if (sp && sp->hasCustomUvProjection)                  localProj = sp->uvProjectionMatrix;
        const Mat4d frame = (space == editor::CoordSpace::World) ? Mat4d::mulAffine(world, localProj) : localProj;
        const f64 uScale  = displayUnitScale(displayUnit_);
        const Vec3d rawP  = frame.translationVec();
        const Vec3d rawR  = Mat4d::extractEulerXYZ(frame) * (180.0 / kPiD);
        const Vec3d rawS  = frame.columnLengths();
        const f64 pRef    = std::max({length(rawP), length(rawS), 1.0});
        outPos    = {clampDisplayZero(rawP.x, pRef) * uScale, clampDisplayZero(rawP.y, pRef) * uScale, clampDisplayZero(rawP.z, pRef) * uScale};
        outRotDeg = {clampDisplayZero(rawR.x, 360.0), clampDisplayZero(rawR.y, 360.0), clampDisplayZero(rawR.z, 360.0)};
        const f64 sRef = std::max(length(rawS), 1.0);
        outSize   = {clampDisplayZero(rawS.x, sRef) * uScale, clampDisplayZero(rawS.y, sRef) * uScale, clampDisplayZero(rawS.z, sRef) * uScale};
        return;
    }

    // Fast revision-keyed cache: avoids recomputing 500k selection bounds every frame!
    const bool hasCompSel = compSel && (!compSel->vertices.empty() || !compSel->edges.empty() || !compSel->faces.empty());
    u64 compHash = 0ull;
    if (hasCompSel) {
        compHash = (static_cast<u64>(compSel->meshIndex) << 40) ^
                   (static_cast<u64>(compSel->vertices.size()) << 24) ^
                   (static_cast<u64>(compSel->edges.size()) << 12) ^
                   static_cast<u64>(compSel->faces.size());
        if (!compSel->vertices.empty()) compHash ^= static_cast<u64>(compSel->vertices.front()) * 2654435761ull;
        if (!compSel->faces.empty())    compHash ^= static_cast<u64>(compSel->faces.front()) * 40503ull;
    }
    const u64 selRev    = scene.selectionRevision();
    const u64 structRev = scene.structureRevision();
    const u64 transRev  = scene.transformRevision();
    const u8  spU8      = static_cast<u8>(space);
    const u8  unU8      = static_cast<u8>(displayUnit_);
    const bool cleanTransforms = !scene.hasDirtyTransforms();
    if (!hasCompSel && cleanTransforms && coordCacheValid_ &&
        coordCacheSelRev_ == selRev && coordCacheStructRev_ == structRev &&
        coordCacheTransRev_ == transRev && coordCacheSpace_ == spU8 &&
        coordCachePivot_ == pivotEdit && coordCacheUnit_ == unU8 &&
        coordCacheCompHash_ == compHash) {
        outPos    = coordCachePos_;
        outRotDeg = coordCacheRot_;
        outSize   = coordCacheSize_;
        return;
    }

    SelectionCoordContext ctx{};
    if (!buildSelectionCoordContext(scene, space, meshes, compSel, ctx)) return;

    const Mat4d relative = Mat4d::mulAffine(Mat4d::inverseAffine(ctx.refFrame), ctx.selFrame);
    const f64 uScale     = displayUnitScale(displayUnit_);
    const Vec3d rawPos   = relative.translationVec();
    const Vec3d rawRot   = Mat4d::extractEulerXYZ(relative) * (180.0 / kPiD);

    Vec3d sizeM{};
    Vec3d mn{}, mx{};
    if (space == editor::CoordSpace::World && ctx.hasWorldBounds) {
        sizeM = {std::max(0.0, ctx.worldMax.x - ctx.worldMin.x),
                 std::max(0.0, ctx.worldMax.y - ctx.worldMin.y),
                 std::max(0.0, ctx.worldMax.z - ctx.worldMin.z)};
    } else if (measureRootsBoundsInBasis(scene, ctx.rootsSpan(), ctx.basis, ctx.symActive, ctx.symSourceToOcc, meshes, compSel, mn, mx)) {
        sizeM = {std::max(0.0, mx.x - mn.x), std::max(0.0, mx.y - mn.y), std::max(0.0, mx.z - mn.z)};
    } else {
        sizeM = ctx.selFrame.columnLengths();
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

    if (!hasCompSel && cleanTransforms) {
        coordCacheValid_     = true;
        coordCacheSelRev_    = selRev;
        coordCacheStructRev_ = structRev;
        coordCacheTransRev_  = transRev;
        coordCacheSpace_     = spU8;
        coordCachePivot_     = pivotEdit;
        coordCacheUnit_      = unU8;
        coordCacheCompHash_  = compHash;
        coordCachePos_       = outPos;
        coordCacheRot_       = outRotDeg;
        coordCacheSize_      = outSize;
    }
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
    if (!std::isfinite(newValue)) return;
    if (uvProjActive_ && uvProjTarget_.isValid() && scene.isAlive(uvProjTarget_)) {
        const u32 sl = scene.toDense(uvProjTarget_);
        const u32 mi = scene.meshIndices()[sl];
        const auto* sp = scene.splinePatchParams(uvProjTarget_);
        const Mat4d world = scene.computeLiveWorldTransform(sl);
        bool hadCustom = false;
        Mat4d curLocal = SceneStore::initialCubicProjectionForWorld(world);
        if (mi < meshes.size() && meshes[mi].hasCustomUvProjection) { curLocal = meshes[mi].uvProjectionMatrix; hadCustom = true; }
        else if (sp && sp->hasCustomUvProjection)                  { curLocal = sp->uvProjectionMatrix; hadCustom = true; }
        const f64 invUnit = 1.0 / displayUnitScale(displayUnit_);
        const bool isWorld = (space == editor::CoordSpace::World);
        Mat4d curFrame = isWorld ? Mat4d::mulAffine(world, curLocal) : curLocal;
        Vec3d pos = curFrame.translationVec();
        Vec3d rot = Mat4d::extractEulerXYZ(curFrame) * (180.0 / kPiD);
        Vec3d scl = curFrame.columnLengths();
        if (fieldId >= kPosX && fieldId <= kPosZ) {
            const f64 m = std::clamp(newValue * invUnit, -1e7, 1e7);
            if (fieldId == kPosX) pos.x = m;
            else if (fieldId == kPosY) pos.y = m;
            else pos.z = m;
            curFrame.m[12] = pos.x; curFrame.m[13] = pos.y; curFrame.m[14] = pos.z;
        } else if (fieldId >= kRotX && fieldId <= kRotZ) {
            const f64 deg = std::clamp(newValue, -1e6, 1e6);
            if (fieldId == kRotX) rot.x = deg;
            else if (fieldId == kRotY) rot.y = deg;
            else rot.z = deg;
            const Mat4d curR = Mat4d::polarDecomposeBasis(curFrame);
            const Mat4d reqR = Mat4d::trs({0.0, 0.0, 0.0}, rot * (kPiD / 180.0), {1.0, 1.0, 1.0});
            const Mat4d dR   = Mat4d::mulAffine(reqR, Mat4d::inverseAffine(curR));
            Mat4d lin = curFrame; lin.m[12] = lin.m[13] = lin.m[14] = 0.0;
            Mat4d nextLin = Mat4d::mulAffine(dR, lin);
            nextLin.m[12] = pos.x; nextLin.m[13] = pos.y; nextLin.m[14] = pos.z;
            curFrame = nextLin;
        } else if (fieldId >= kSclX && fieldId <= kSclZ) {
            const int ax = static_cast<int>(fieldId - kSclX);
            const f64 curLen = (ax == 0) ? scl.x : (ax == 1 ? scl.y : scl.z);
            if (!(curLen > 1e-12)) return;
            const f64 targetM = std::clamp(newValue * invUnit, 1e-6, 1e7);
            const f64 ratio   = targetM / curLen;
            curFrame.m[ax * 4 + 0] *= ratio;
            curFrame.m[ax * 4 + 1] *= ratio;
            curFrame.m[ax * 4 + 2] *= ratio;
        } else {
            return;
        }
        const Mat4d nextLocal = isWorld ? Mat4d::mulAffine(Mat4d::inverseAffine(world), curFrame) : curFrame;
        uvProjDirty_      = true;
        uvProjRecordUndo_ = recordUndo;
        uvProjBeforeHad_  = hadCustom;
        uvProjBeforeMat_  = curLocal;
        uvProjAfterMat_   = nextLocal;
        return;
    }
    SelectionCoordContext ctx{};
    if (!buildSelectionCoordContext(scene, space, meshes, compSel, ctx)) return;

    const Mat4d relative = Mat4d::mulAffine(Mat4d::inverseAffine(ctx.refFrame), ctx.selFrame);
    const Vec3d pivotW   = ctx.selFrame.translationVec();
    const f64 invUnit    = 1.0 / displayUnitScale(displayUnit_);

    Mat4d worldDelta = Mat4d::identity();
    bool useStretch = false;
    Vec3d stretchAxis{1.0, 0.0, 0.0};
    f64 stretchRatio = 1.0;

    auto aboutPivot = [](const Mat4d& linearW, Vec3d piv) -> Mat4d {
        return Mat4d::mulAffine(Mat4d::translation(piv),
                                Mat4d::mulAffine(linearW, Mat4d::translation(piv * -1.0)));
    };

    if (fieldId >= kPosX && fieldId <= kPosZ) {
        const Vec3d curPosM = relative.translationVec();
        Vec3d targetPosM = curPosM;
        const f64 meters = std::clamp(newValue * invUnit, -1e7, 1e7);
        if (fieldId == kPosX) targetPosM.x = meters;
        if (fieldId == kPosY) targetPosM.y = meters;
        if (fieldId == kPosZ) targetPosM.z = meters;
        const Vec3d dPosW = ctx.refFrame.transformVector(targetPosM - curPosM);
        worldDelta = Mat4d::translation(dPosW);
    } else if (fieldId >= kRotX && fieldId <= kRotZ) {
        const f64 clampedDeg = std::clamp(newValue, -1e6, 1e6);
        Vec3d rotDeg = Mat4d::extractEulerXYZ(relative) * (180.0 / kPiD);
        if (fieldId == kRotX) rotDeg.x = clampedDeg;
        if (fieldId == kRotY) rotDeg.y = clampedDeg;
        if (fieldId == kRotZ) rotDeg.z = clampedDeg;

        const Mat4d curR = Mat4d::polarDecomposeBasis(relative);
        const Mat4d reqR = Mat4d::trs({0.0, 0.0, 0.0}, rotDeg * (kPiD / 180.0), {1.0, 1.0, 1.0});
        const Mat4d relDeltaR = Mat4d::mulAffine(reqR, Mat4d::inverseAffine(curR));
        Mat4d refR = ctx.refFrame;
        refR.m[12] = refR.m[13] = refR.m[14] = 0.0;
        const Mat4d worldRot = Mat4d::mulAffine(refR, Mat4d::mulAffine(relDeltaR, Mat4d::inverseAffine(refR)));
        worldDelta = aboutPivot(worldRot, pivotW);
    } else if (fieldId >= kSclX && fieldId <= kSclZ && !pivotEdit) {
        Vec3d curSizeM{};
        f64 restMax = 0.0, worldMax = 0.0;
        Vec3d mn{}, mx{};
        if (measureRootsBoundsInBasis(scene, ctx.rootsSpan(), ctx.basis, ctx.symActive, ctx.symSourceToOcc,
                                      meshes, compSel, mn, mx, &restMax, &worldMax)) {
            curSizeM = {std::max(0.0, mx.x - mn.x), std::max(0.0, mx.y - mn.y), std::max(0.0, mx.z - mn.z)};
        } else {
            curSizeM = ctx.selFrame.columnLengths();
            worldMax = std::max({curSizeM.x, curSizeM.y, curSizeM.z});
        }
        const int axis = static_cast<int>(fieldId - kSclX);
        const f64 curAxis = (axis == 0) ? curSizeM.x : (axis == 1 ? curSizeM.y : curSizeM.z);
        if (!(curAxis > 1e-12)) return;
        const f64 minFloor = std::max({1e-20, restMax, worldMax}) * (1.0 / 1048576.0);
        const f64 minSize  = std::min(curAxis, minFloor);
        const f64 targetM  = std::clamp(newValue * invUnit, minSize, 1e7);
        stretchRatio = targetM / curAxis;
        if (!std::isfinite(stretchRatio) || !(stretchRatio > 0.0)) return;
        stretchAxis = {ctx.basis.m[axis * 4], ctx.basis.m[axis * 4 + 1], ctx.basis.m[axis * 4 + 2]};
        useStretch = true;
    } else {
        return;
    }

    const Mat4d effectiveDelta = ctx.symActive
                                     ? Mat4d::mulAffine(ctx.symOccToSource, Mat4d::mulAffine(worldDelta, ctx.symSourceToOcc))
                                     : worldDelta;
    const Vec3d effectiveStretchPivot = ctx.symActive ? ctx.symOccToSource.transformPoint(pivotW) : pivotW;
    const Vec3d effectiveStretchAxis  = ctx.symActive ? normalize(ctx.symOccToSource.transformVector(stretchAxis)) : stretchAxis;

    const bool hasCompEdit = (!pivotEdit && ctx.rootsSpan().size() == 1 && compSel &&
                              (!compSel->vertices.empty() || !compSel->edges.empty() || !compSel->faces.empty()));
    if (hasCompEdit) {
        hasPendingCompCoordDelta_ = true;
        pendingCompDelta_         = effectiveDelta;
        pendingCompUseStretch_    = useStretch;
        pendingCompStretchAxis_   = effectiveStretchAxis;
        pendingCompStretchRatio_  = stretchRatio;
        pendingCompStretchPivot_  = effectiveStretchPivot;
        pendingCompRecordUndo_    = recordUndo;
        pendingCompIsRevert_      = false;
        pendingCompIsLive_        = !recordUndo;
        return;
    }

    const auto applyRoots = ctx.rootsSpan();
    TransformDeltaEntry entry{};
    entry.items.reserve(applyRoots.size());
    for (EntityId rid : applyRoots) {
        if (!scene.isAlive(rid)) continue;
        const u32 sl = scene.toDense(rid);
        const Mat4d beforeLocal = scene.localTransforms()[sl];
        const Mat4d beforePivot = scene.localPivots()[sl];
        const Mat4d beforeWorld = scene.computeLiveWorldTransform(sl);

        if (pivotEdit) {
            const Mat4d pivWorldNew = Mat4d::mulAffine(effectiveDelta, Mat4d::mulAffine(beforeWorld, beforePivot));
            const Mat4d afterPivot  = Mat4d::mulAffine(Mat4d::inverseAffine(beforeWorld), pivWorldNew);
            scene.setLocalPivot(rid, afterPivot);
            entry.items.push_back({rid, beforeLocal, beforeLocal, beforePivot, afterPivot, true, scene.guids()[sl]});
        } else {
            const u32 pSlot = scene.parentSlots()[sl];
            const Mat4d parentW = (pSlot != kInvalidU32 && scene.kinds()[pSlot] != EntityKind::Cloner)
                                      ? scene.computeLiveWorldTransform(pSlot)
                                      : Mat4d::identity();
            const Mat4d newWorld = useStretch
                                       ? Mat4d::applyStretchAbout(beforeWorld, effectiveStretchAxis, stretchRatio, effectiveStretchPivot)
                                       : Mat4d::mulAffine(effectiveDelta, beforeWorld);
            const Mat4d afterLocal = Mat4d::mulAffine(Mat4d::inverseAffine(parentW), newWorld);
            scene.setLocalTransform(rid, afterLocal);
            entry.items.push_back({rid, beforeLocal, afterLocal, beforePivot, beforePivot, false, scene.guids()[sl]});
        }
    }
    if (recordUndo && !entry.items.empty()) {
        bus.dispatch("transform.commitDelta", {{"delta", std::move(entry)}});
    }
}

void EditorUi::applyMaterialField(SceneStore& scene,
                                  editor::CommandBus& bus,
                                  u32 fieldId,
                                  f64 newValue,
                                  bool recordUndo) {
    if (!std::isfinite(newValue)) return;
    if (activeMaterial_ >= scene.materials().size()) return;
    auto mutateRecord = [&](MaterialRecord& m) -> bool {
        switch (fieldId) {
        case kMatHue:      m.h           = std::fmod(std::fmod(newValue, 360.0) + 360.0, 360.0); return true;
        case kMatSat:      m.s           = std::clamp(newValue, 0.0, 100.0); return true;
        case kMatLit:      m.l           = std::clamp(newValue, 0.0, 100.0); return true;
        case kMatEmm:      m.emm         = std::clamp(newValue, 0.0, 1e9); return true;
        case kMatRough:    m.rough       = std::clamp(newValue, 0.0, 100.0); return true;
        case kMatMetal:    m.metal       = std::clamp(newValue, 0.0, 100.0); return true;
        case kMatOpac:     m.opac        = std::clamp(newValue, 0.0, 100.0); return true;
        case kMatBump:     m.bump        = std::clamp(newValue, 0.0, 1e9); return true;
        case kMatIor:      m.ior         = std::clamp(newValue, 1.0, 4.0); return true;
        case kMatSss:      m.sss         = std::clamp(newValue, 0.0, 100.0); return true;
        case kMatSssRad:   m.sssRadius   = std::clamp(newValue, 0.001, 1e6); return true;
        default: return false;
        }
    };

    // P1-03: One-shot edits group Auto-Split + assignment + property update + optional rejoin into ONE Undo entry!
    if (recordUndo && !matAutoSplitActive_) {
        commitOneShotMaterialEdit(scene, mutateRecord, "Edit Material");
        return;
    }

    ensureEditableMaterial(scene, bus);
    MaterialRecord m = scene.materials()[activeMaterial_];
    if (!mutateRecord(m)) return;
    bus.dispatch("material.update", {{"materialId", activeMaterial_}, {"material", m}, {"recordUndo", recordUndo}});
}

std::vector<EntityId> EditorUi::selectedSameTypeEntities(const SceneStore& scene) {
    const EntityId sel = scene.selectedEntity();
    if (!sel.isValid() || !scene.isAlive(sel)) return {};
    const u32 selSlot = scene.toDense(sel);
    const EntityKind k0 = scene.kinds()[selSlot];
    const auto* ps0 = (k0 == EntityKind::ParamSolid)  ? scene.paramSolidDesc(sel)  : nullptr;
    const auto* sp0 = (k0 == EntityKind::ParamSpline) ? scene.paramSplineDesc(sel) : nullptr;
    const auto* sa0 = (k0 == EntityKind::StockAsset)  ? scene.stockAssetParams(sel): nullptr;
    const auto* sd0 = (k0 == EntityKind::Spline)      ? scene.splineData(sel)      : nullptr;
    std::vector<EntityId> out;
    out.push_back(sel);
    const auto& flags = scene.flags();
    const auto& kinds = scene.kinds();
    const auto& eids  = scene.entityIds();
    const u32 n = scene.count();
    for (u32 si = 0; si < n; ++si) {
        if ((flags[si] & kEntitySelected) == 0u || si == selSlot) continue;
        if (kinds[si] != k0) return {};
        const EntityId eid = eids[si];
        if (k0 == EntityKind::ParamSolid) {
            const auto* b = scene.paramSolidDesc(eid);
            if (!ps0 || !b || ps0->shape != b->shape) return {};
        } else if (k0 == EntityKind::ParamSpline) {
            const auto* b = scene.paramSplineDesc(eid);
            if (!sp0 || !b || sp0->shape != b->shape) return {};
        } else if (k0 == EntityKind::StockAsset) {
            const auto* b = scene.stockAssetParams(eid);
            if (!sa0 || !b || sa0->kind != b->kind) return {};
        } else if (k0 == EntityKind::Spline) {
            const auto* b = scene.splineData(eid);
            if (!sd0 || !b || sd0->isSurfacePatch != b->isSurfacePatch) return {};
        }
        out.push_back(eid);
    }
    return out;
}

std::vector<EditorUi::AttrEntitySnap> EditorUi::captureAttrSnaps(const SceneStore& scene, const std::vector<EntityId>& ids) {
    std::vector<AttrEntitySnap> snaps;
    snaps.reserve(ids.size());
    for (EntityId eid : ids) {
        if (!eid.isValid() || !scene.isAlive(eid)) continue;
        const u32 sl = scene.toDense(eid);
        AttrEntitySnap sn{};
        sn.id   = eid;
        sn.guid = scene.guids()[sl];
        sn.kind = scene.kinds()[sl];
        sn.name = scene.names()[sl];
        switch (sn.kind) {
        case EntityKind::Light:       if (const auto* p = scene.lightParams(eid))       sn.light = *p; break;
        case EntityKind::Cloner:      if (const auto* p = scene.clonerParams(eid))      sn.cloner = *p; break;
        case EntityKind::Extrude:     if (const auto* p = scene.extrudeParams(eid))     sn.extrude = *p; break;
        case EntityKind::Lathe:       if (const auto* p = scene.latheParams(eid))       sn.lathe = *p; break;
        case EntityKind::Sweep:       if (const auto* p = scene.sweepParams(eid))       sn.sweep = *p; break;
        case EntityKind::Unite:       if (const auto* p = scene.uniteParams(eid))       sn.unite = *p; break;
        case EntityKind::Boolean:     if (const auto* p = scene.booleanParams(eid))     sn.booleanP = *p; break;
        case EntityKind::Symmetry:    if (const auto* p = scene.symmetryParams(eid))    sn.sym = *p; break;
        case EntityKind::Camera:      if (const auto* p = scene.cameraParams(eid))      sn.cam = *p; break;
        case EntityKind::SplinePatch:
        case EntityKind::Spline:
            if (const auto* p = scene.splinePatchParams(eid)) { sn.spPatch = *p; sn.hasSpPatch = true; }
            if (const auto* p = scene.splineData(eid))        { sn.spData = *p; }
            break;
        case EntityKind::ParamSolid:  if (const auto* p = scene.paramSolidDesc(eid))    sn.paramSolid = *p; break;
        case EntityKind::ParamSpline: if (const auto* p = scene.paramSplineDesc(eid))   sn.paramSpline = *p; break;
        case EntityKind::Plant:       if (const auto* p = scene.plantParams(eid))       sn.plant = *p; break;
        case EntityKind::StockAsset:  if (const auto* p = scene.stockAssetParams(eid))  sn.stock = *p; break;
        case EntityKind::Instance:    if (const auto* p = scene.instanceParams(eid))    sn.inst = *p; break;
        case EntityKind::Target:      if (const auto* p = scene.targetParams(eid))      sn.tgt = *p; break;
        default: break;
        }
        snaps.push_back(std::move(sn));
    }
    return snaps;
}

void EditorUi::restoreAttrSnaps(SceneStore& scene, const std::vector<AttrEntitySnap>& snaps) {
    for (const auto& sn : snaps) {
        const EntityId eid = scene.findByGuid(sn.guid);
        if (!eid.isValid() || !scene.isAlive(eid)) continue;
        const u32 sl = scene.toDense(eid);
        if (scene.names()[sl] != sn.name) scene.setName(eid, sn.name);
        switch (sn.kind) {
        case EntityKind::Light:       scene.setLightParams(eid, sn.light, false); break;
        case EntityKind::Cloner:      scene.setClonerParams(eid, sn.cloner, false); break;
        case EntityKind::Extrude:     scene.setExtrudeParams(eid, sn.extrude, false); break;
        case EntityKind::Lathe:       scene.setLatheParams(eid, sn.lathe, false); break;
        case EntityKind::Sweep:       scene.setSweepParams(eid, sn.sweep, false); break;
        case EntityKind::Unite:       scene.setUniteParams(eid, sn.unite, false); break;
        case EntityKind::Boolean:     scene.setBooleanParams(eid, sn.booleanP, false); break;
        case EntityKind::Symmetry:    scene.setSymmetryParams(eid, sn.sym, false); break;
        case EntityKind::Camera:      scene.setCameraParams(eid, sn.cam, false); break;
        case EntityKind::SplinePatch:
        case EntityKind::Spline:
            if (sn.hasSpPatch) scene.setSplinePatchParams(eid, sn.spPatch, false);
            else if (scene.splineData(eid)) scene.setSplineData(eid, sn.spData, false);
            break;
        case EntityKind::ParamSolid:  scene.setParamSolidDesc(eid, sn.paramSolid, false); break;
        case EntityKind::ParamSpline: scene.setParamSplineDesc(eid, sn.paramSpline, false); break;
        case EntityKind::Plant:       scene.setPlantParams(eid, sn.plant, false); break;
        case EntityKind::StockAsset:
            if (sn.stock.kind == "car") scene.applyStockCarColorPreset(eid, sn.stock.preset, false);
            else scene.setStockAssetParams(eid, sn.stock, false);
            break;
        case EntityKind::Instance:    scene.setInstanceParams(eid, sn.inst, false); break;
        case EntityKind::Target:      scene.setTargetParams(eid, sn.tgt, false); break;
        default: break;
        }
    }
}

void EditorUi::commitAttrSnapsUndo(SceneStore& scene,
                                   const char* label,
                                   const std::vector<AttrEntitySnap>& before,
                                   const std::vector<AttrEntitySnap>& after) {
    if (before.empty() || after.empty()) return;
    HistoryEntry he{};
    he.label = label ? label : "Edit Attributes";
    HistoryCustomOp op{};
    op.approxBytes = (before.size() + after.size()) * 512u;
    op.undoFn = [s = &scene, before]() { restoreAttrSnaps(*s, before); };
    op.redoFn = [s = &scene, after]()  { restoreAttrSnaps(*s, after); };
    he.ops.push_back(std::move(op));
    scene.commitHistory(std::move(he));
}

EditorHostEvent EditorUi::applyLightOrGenField(SceneStore& scene, u32 fieldId, f64 newValue, bool recordUndo) {
    if (!std::isfinite(newValue)) return EditorHostEvent::None;
    if (fieldId == kTlCurFrame) {
        auto& tl = scene.animation().timeline();
        if (tl.playing) scene.animation().stopPlayback();
        tl.currentFrame = std::clamp(std::round(newValue), tl.startFrame, tl.endFrame);
        if (tl.currentFrame <= tl.startFrame + 1e-6) {
            scene.restoreAllSplinePhysicsToRest();
        }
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
        pendingSoftSelRadius_ = static_cast<f32>(std::clamp(newValue / displayUnitScale(displayUnit_), 1e-12, 500.0));
        return EditorHostEvent::ApplySoftSelRadius;
    }

    const EntityId sel = scene.selectedEntity();
    if (!sel.isValid() || !scene.isAlive(sel)) return EditorHostEvent::None;
    const f64 invSc = 1.0 / displayUnitScale(displayUnit_);

    // Tag-level fields remain scoped to selected entity
    if (isMorphWeightField(fieldId)) {
        const u32 pIdx = (fieldId == kMorphWeight) ? 0u : (fieldId - kMorphWeightBase);
        const EntityId mOwner = scene.resolveMorphOwner(sel);
        if (auto* mt = mOwner.isValid() ? scene.morphTag(mOwner) : nullptr; mt && pIdx < mt->poses.size()) {
            const f64 beforeW = mt->poses[pIdx].weight;
            const MorphMode beforeM = mt->mode;
            const f64 afterW  = std::clamp(newValue, 0.0, 100.0);
            mt->setPoseWeight(pIdx, afterW);
            const MorphMode afterM = mt->mode;
            scene.markCadDirty();
            if (recordUndo && (std::abs(afterW - beforeW) > 1e-9 || beforeM != afterM)) {
                const Guid128 g = scene.guids()[scene.toDense(mOwner)];
                HistoryEntry he{}; he.label = "Morph Weight";
                HistoryCustomOp op{}; op.approxBytes = 64u;
                op.undoFn = [s = &scene, g, pIdx, beforeW, beforeM]() {
                    if (EntityId e = s->findByGuid(g); e.isValid()) {
                        if (auto* m = s->morphTag(e); m && pIdx < m->poses.size()) { m->poses[pIdx].weight = beforeW; m->mode = beforeM; ++m->evalRevision; s->markCadDirty(); }
                    }
                };
                op.redoFn = [s = &scene, g, pIdx, afterW, afterM]() {
                    if (EntityId e = s->findByGuid(g); e.isValid()) {
                        if (auto* m = s->morphTag(e); m && pIdx < m->poses.size()) { m->poses[pIdx].weight = afterW; m->mode = afterM; ++m->evalRevision; s->markCadDirty(); }
                    }
                };
                he.ops.push_back(std::move(op));
                scene.commitHistory(std::move(he));
            }
        }
        return EditorHostEvent::None;
    }
    if (fieldId == kQuadPatchCells) {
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
        return EditorHostEvent::None;
    }
    if (fieldId == kCurvSmooth || fieldId == kCurvAngle || fieldId == kCurvDev) {
        if (auto* ct = scene.curvatureTag(sel)) {
            const CurvatureTag before = *ct;
            if (fieldId == kCurvSmooth)     ct->smooth    = std::clamp(newValue * invSc, 0.0, 1e4);
            else if (fieldId == kCurvAngle) ct->angleDeg  = std::clamp(newValue, 1.0, 60.0);
            else                            ct->deviation = std::clamp(newValue * invSc, 1e-4, 1e4);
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
        return EditorHostEvent::None;
    }
    if (fieldId == kPhysStiff || fieldId == kPhysDamp ||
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
            else if (fieldId == kPhysGroundY)  pt->groundY      = std::clamp(newValue * invSc, -1e5, 1e5);
            else if (fieldId == kPhysIters)    pt->iterations   = static_cast<u32>(std::clamp(std::lround(newValue), 1l, 32l));
            else if (fieldId == kPhysVertMass) {
                pt->vertexMass = std::clamp(newValue, 0.0, 1000.0);
                if (const EntityId spSrc = scene.resolveSplineSource(sel); spSrc.isValid()) {
                    if (const auto* sd = scene.splineData(spSrc)) pt->syncNamedMasses(sd->cage);
                }
            }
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
        return EditorHostEvent::None;
    }

    std::vector<EntityId> targets = selectedSameTypeEntities(scene);
    if (targets.empty()) targets.push_back(sel);
    const bool batchUndo = recordUndo && targets.size() > 1u;
    const std::vector<AttrEntitySnap> beforeSnaps = batchUndo ? captureAttrSnaps(scene, targets) : std::vector<AttrEntitySnap>{};
    const bool perItemUndo = recordUndo && !batchUndo;

    for (EntityId tgt : targets) {
        if (!scene.isAlive(tgt)) continue;
        if (fieldId == kLightInt || fieldId == kLightTemp || fieldId == kLightRad ||
            fieldId == kLightColR || fieldId == kLightColG || fieldId == kLightColB) {
            if (const LightParams* lp = scene.lightParams(tgt)) {
                LightParams next = *lp;
                if (fieldId == kLightInt) {
                    next.intensity = static_cast<f32>(std::clamp(newValue * 0.01, 0.0, 10000.0));
                } else if (fieldId == kLightTemp) {
                    next.temperatureK = static_cast<f32>(std::clamp(newValue, 1000.0, 40000.0));
                    next.color = kelvinToLinearRgb(next.temperatureK);
                } else if (fieldId == kLightRad) {
                    next.radius = static_cast<f32>(std::clamp(newValue, 0.0, 90.0));
                } else if (fieldId == kLightColR) {
                    next.color.x = static_cast<f32>(std::clamp(newValue, 0.0, 4.0));
                } else if (fieldId == kLightColG) {
                    next.color.y = static_cast<f32>(std::clamp(newValue, 0.0, 4.0));
                } else if (fieldId == kLightColB) {
                    next.color.z = static_cast<f32>(std::clamp(newValue, 0.0, 4.0));
                }
                scene.setLightParams(tgt, next, perItemUndo);
            }
        } else if ((fieldId >= kClnCountX && fieldId <= kClnSeed) || fieldId == kClnPoissonRad ||
                   fieldId == kClnSplineStep || fieldId == kClnSplineOffset || fieldId == kClnCount) {
            if (const ClonerParams* cp = scene.clonerParams(tgt)) {
                ClonerParams next = *cp;
                switch (fieldId) {
                case kClnCount:      next.radialOrObjectCount = static_cast<u32>(std::clamp(std::lround(newValue), 1l, 1000l)); break;
                case kClnCountX:     next.countX = static_cast<u32>(std::clamp(std::lround(newValue), 1l, 1000l)); break;
                case kClnCountY:     next.countY = static_cast<u32>(std::clamp(std::lround(newValue), 1l, 1000l)); break;
                case kClnCountZ:     next.countZ = static_cast<u32>(std::clamp(std::lround(newValue), 1l, 1000l)); break;
                case kClnSpaceX:     next.spacing.x = std::clamp(newValue * invSc, -1e4, 1e4); break;
                case kClnSpaceY:     next.spacing.y = std::clamp(newValue * invSc, -1e4, 1e4); break;
                case kClnSpaceZ:     next.spacing.z = std::clamp(newValue * invSc, -1e4, 1e4); break;
                case kClnRadius:     next.radius = std::clamp(newValue * invSc, 0.0, 1e4); break;
                case kClnAngle:      next.endAngleDeg = std::clamp(newValue, -3600.0, 3600.0); break;
                case kClnRandPosX:   next.randomPos.x = std::clamp(newValue * invSc, 0.0, 1e5); break;
                case kClnRandPosY:   next.randomPos.y = std::clamp(newValue * invSc, 0.0, 1e5); break;
                case kClnRandPosZ:   next.randomPos.z = std::clamp(newValue * invSc, 0.0, 1e5); break;
                case kClnRandAngX:   next.randomAngleDeg.x = std::clamp(newValue, 0.0, 360.0); break;
                case kClnRandAngY:   next.randomAngleDeg.y = std::clamp(newValue, 0.0, 360.0); break;
                case kClnRandAngZ:   next.randomAngleDeg.z = std::clamp(newValue, 0.0, 360.0); break;
                case kClnRandSclX:
                    next.randomScale.x = std::clamp(newValue, 0.0, 99.9);
                    if (next.uniformScale) next.randomScale.y = next.randomScale.z = next.randomScale.x;
                    break;
                case kClnRandSclY:   next.randomScale.y = std::clamp(newValue, 0.0, 99.9); break;
                case kClnRandSclZ:   next.randomScale.z = std::clamp(newValue, 0.0, 99.9); break;
                case kClnSeed:         next.seed = static_cast<u32>(std::clamp(std::lround(newValue), 0l, 999999l)); break;
                case kClnPoissonRad:   next.poissonRadius = std::clamp(newValue * invSc, 1e-4, 1e4); break;
                case kClnSplineStep:   next.splineStep = std::clamp(newValue * invSc, 1e-6, 1e5); break;
                case kClnSplineOffset: next.splineOffset = std::clamp(newValue * invSc, -1e5, 1e5); break;
                default: break;
                }
                scene.setClonerParams(tgt, next, perItemUndo);
            }
        } else if (fieldId == kExtDepth || fieldId == kExtBevel || fieldId == kExtEndBevel ||
                   (fieldId >= kExtCustomDirX && fieldId <= kExtCustomDirZ)) {
            if (const cad::ExtrudeParams* ep = scene.extrudeParams(tgt)) {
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
                scene.setExtrudeParams(tgt, next, perItemUndo);
            }
        } else if (fieldId == kLatAngle) {
            if (const cad::LatheParams* lp = scene.latheParams(tgt)) {
                cad::LatheParams next = *lp;
                next.angleDeg = std::clamp(newValue, 0.0, 360.0);
                scene.setLatheParams(tgt, next, perItemUndo);
            }
        } else if (fieldId == kSwpTwist || fieldId == kSwpScale) {
            if (const cad::SweepParams* sp = scene.sweepParams(tgt)) {
                cad::SweepParams next = *sp;
                if (fieldId == kSwpTwist) next.twistDeg = std::clamp(newValue, -3600.0, 3600.0);
                else                      next.scaleEnd = std::clamp(newValue, 0.05, 10.0);
                scene.setSweepParams(tgt, next, perItemUndo);
            }
        } else if (fieldId == kUniteRes || fieldId == kUniteSmooth || fieldId == kUniteOpt) {
            if (const cad::UniteParams* up = scene.uniteParams(tgt)) {
                cad::UniteParams next = *up;
                if (fieldId == kUniteRes)         next.resolution = static_cast<u32>(std::clamp(std::lround(newValue), 8l, 2048l));
                else if (fieldId == kUniteSmooth) next.smoothing  = std::clamp(newValue * 0.001, 0.0, 100.0);
                else                              next.optimize   = static_cast<u32>(std::clamp(std::lround(newValue), 0l, 100l));
                scene.setUniteParams(tgt, next, perItemUndo);
            }
        } else if (fieldId >= kPlantSeed && fieldId <= kPlantDensity) {
            if (const plants::PlantParams* pp = scene.plantParams(tgt)) {
                plants::PlantParams next = *pp;
                if (fieldId == kPlantSeed)         next.seed      = static_cast<u32>(std::clamp(std::lround(newValue), 0l, 99999l));
                else if (fieldId == kPlantDay)     next.dayOfYear = std::round(std::clamp(newValue, 1.0, 365.0));
                else if (fieldId == kPlantGrowth)  next.growth    = std::clamp(newValue, 0.0, 100.0);
                else                               next.density   = std::clamp(newValue, 0.0, 100.0);
                scene.setPlantParams(tgt, next, perItemUndo);
            }
        } else if (fieldId == kCamFov || fieldId == kCamResX || fieldId == kCamResY || fieldId == kCamSamples) {
            if (const CameraParams* cp = scene.cameraParams(tgt)) {
                CameraParams next = *cp;
                if (fieldId == kCamFov)          next.fovDeg  = std::clamp(newValue, 10.0, 140.0);
                else if (fieldId == kCamResX)    next.resX    = static_cast<u32>(std::clamp<i64>(std::llround(newValue), 8ll, 8192ll));
                else if (fieldId == kCamResY)    next.resY    = static_cast<u32>(std::clamp<i64>(std::llround(newValue), 8ll, 8192ll));
                else if (fieldId == kCamSamples) next.samples = static_cast<u32>(std::clamp<i64>(std::llround(newValue), 1ll, static_cast<i64>(INT32_MAX)));
                scene.setCameraParams(tgt, next, perItemUndo);
            }
        } else if (fieldId == kSplineSubdiv) {
            const u32 sub = static_cast<u32>(std::clamp(std::lround(newValue), 1l, 256l));
            if (const auto* sp = scene.splinePatchParams(tgt)) {
                SplinePatchParams next = *sp;
                next.subdiv = sub;
                scene.setSplinePatchParams(tgt, next, perItemUndo);
            } else if (const auto* sd = scene.splineData(tgt)) {
                SplineNodeData next = *sd;
                next.subdiv = sub;
                scene.setSplineData(tgt, next, perItemUndo);
            }
        } else if (fieldId == kSplineApproxDeg) {
            if (const auto* sd = scene.splineData(tgt)) {
                SplineNodeData next = *sd;
                next.cage.approxAngle = std::clamp(newValue, 1.0, 180.0);
                scene.setSplineData(tgt, next, perItemUndo);
            }
        } else if (fieldId >= kParamDim1 && fieldId <= kParamDim5) {
            const f64 v = std::clamp(newValue * invSc, 0.0, 1e5);
            if (const auto* pd = scene.paramSolidDesc(tgt)) {
                parametric::ParamSolidDesc next = *pd;
                if (next.shape == SplineShapeType::Cube) {
                    if (fieldId == kParamDim1)      next.sizeX = v;
                    else if (fieldId == kParamDim2) next.sizeY = v;
                    else if (fieldId == kParamDim3) next.sizeZ = v;
                } else if (next.shape == SplineShapeType::Tube) {
                    if (fieldId == kParamDim1) {
                        next.outerDiameter = v;
                        next.innerDiameter = std::min(next.innerDiameter, next.outerDiameter);
                    } else if (fieldId == kParamDim2) {
                        next.innerDiameter = std::min(v, next.outerDiameter);
                    } else if (fieldId == kParamDim3) {
                        next.height = v;
                    } else {
                        next.approxAngleDeg = std::clamp(newValue, 1.0, 180.0);
                    }
                } else if (next.shape == SplineShapeType::Capsule) {
                    if (fieldId == kParamDim1) {
                        next.diameter = v;
                    } else if (fieldId == kParamDim2) {
                        next.height      = v;
                        next.totalHeight = std::max(next.totalHeight, next.height);
                    } else if (fieldId == kParamDim3) {
                        next.totalHeight = std::max(v, next.height);
                    } else {
                        next.approxAngleDeg = std::clamp(newValue, 1.0, 180.0);
                    }
                } else if (next.shape == SplineShapeType::Bolt) {
                    if (fieldId == kParamDim1)      next.boltLength = v;
                    else                            next.approxAngleDeg = std::clamp(newValue, 1.0, 180.0);
                } else if (next.shape == SplineShapeType::Nut || next.shape == SplineShapeType::Washer) {
                    next.approxAngleDeg = std::clamp(newValue, 1.0, 180.0);
                } else if (next.shape == SplineShapeType::Sphere) {
                    if (fieldId == kParamDim1)      next.diameter = v;
                    else                            next.approxAngleDeg = std::clamp(newValue, 1.0, 180.0);
                } else {
                    if (fieldId == kParamDim1)      next.diameter = v;
                    else if (fieldId == kParamDim2) next.height = v;
                    else                            next.approxAngleDeg = std::clamp(newValue, 1.0, 180.0);
                }
                scene.setParamSolidDesc(tgt, next, perItemUndo);
            } else if (const auto* ps = scene.paramSplineDesc(tgt)) {
                parametric::ParamSplineDesc next = *ps;
                if (next.shape == SplineShapeType::Gear || next.shape == SplineShapeType::Pulley) {
                    const long minTeeth = (next.shape == SplineShapeType::Pulley) ? 8l : 4l;
                    if (fieldId == kParamDim1)      next.teeth = static_cast<u32>(std::clamp(std::lround(newValue), minTeeth, 128l));
                    else if (fieldId == kParamDim2) next.moduleMm = std::clamp(newValue * invSc * 1000.0, 0.01, 1000.0);
                    else if (fieldId == kParamDim3) next.boreDiameter = std::clamp(newValue * invSc, 0.0, 1e5);
                    else                            next.approxAngleDeg = std::clamp(newValue, 1.0, 180.0);
                } else if (next.shape == SplineShapeType::Helix) {
                    if (fieldId == kParamDim1)      next.startDiameter = v;
                    else if (fieldId == kParamDim2) next.endDiameter = v;
                    else if (fieldId == kParamDim3) next.pitch = v;
                    else if (fieldId == kParamDim4) next.turns = std::clamp(newValue, 0.001, 256.0);
                    else if (fieldId == kParamDim5) next.approxAngleDeg = std::clamp(newValue, 1.0, 180.0);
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
                scene.setParamSplineDesc(tgt, next, perItemUndo);
            }
        }
    }

    if (batchUndo) {
        const auto afterSnaps = captureAttrSnaps(scene, targets);
        commitAttrSnapsUndo(scene, "Edit Attributes", beforeSnaps, afterSnaps);
    }
    return EditorHostEvent::None;
}

std::string EditorUi::formatCompactNumber(f64 v, int maxDecimals) {
    return fmtCompact(v, maxDecimals);
}

EditorUi::NumericFieldSpec EditorUi::numericFieldSpec(u32 fid, const SceneStore& scene, f64 unitScale) {
    NumericFieldSpec spec{};
    const f64 us = std::max(unitScale, 1e-6);
    if (fid >= kPosX && fid <= kPosZ) {
        spec.minVal = -1e7 * us; spec.maxVal = 1e7 * us; spec.minStep = 1e-6; spec.prec = 4;
        return spec;
    }
    if (fid >= kRotX && fid <= kRotZ) {
        spec.minVal = -1e6; spec.maxVal = 1e6; spec.stepFixed = 1.0; spec.prec = 2;
        return spec;
    }
    if (fid >= kSclX && fid <= kSclZ) {
        spec.minVal = 1e-6 * us; spec.maxVal = 1e7 * us; spec.minStep = 1e-6; spec.prec = 4;
        return spec;
    }
    if (fid == kMatHue)    { spec.minVal = 0.0;   spec.maxVal = 360.0; spec.stepFixed = 1.0;  spec.prec = 1; spec.diagonal = true; return spec; }
    if (fid == kMatIor)    { spec.minVal = 1.0;   spec.maxVal = 4.0;   spec.stepFixed = 0.01; spec.prec = 3; spec.diagonal = true; return spec; }
    if (fid == kMatSssRad) { spec.minVal = 0.001; spec.maxVal = 1e6;   spec.minStep   = 0.01; spec.prec = 3; spec.diagonal = true; return spec; }
    if (fid == kMatEmm)    { spec.minVal = 0.0;   spec.maxVal = 1e9;   spec.stepFixed = 1.0;  spec.prec = 1; spec.diagonal = true; return spec; }
    if (fid == kMatBump)   { spec.minVal = 0.0;   spec.maxVal = 1e9;   spec.stepFixed = 1.0;  spec.prec = 1; spec.diagonal = true; return spec; }
    if (isMaterialField(fid)) { spec.minVal = 0.0; spec.maxVal = 100.0; spec.stepFixed = 1.0; spec.prec = 1; spec.diagonal = true; return spec; }

    switch (fid) {
    case kTlCurFrame:    spec.isInt = true; spec.minVal = 0.0;  spec.maxVal = 1e6; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kTlTotalFrames: spec.isInt = true; spec.minVal = 1.0;  spec.maxVal = 1e6; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kMeshCreaseDeg: spec.minVal = 0.0; spec.maxVal = 180.0; spec.stepFixed = 1.0; spec.prec = 2; return spec;
    case kSoftSelRadius: spec.minVal = 1e-12 * us; spec.maxVal = 500.0 * us; spec.stepFixed = 0.001 * us; spec.minStep = 1e-6; spec.prec = 2; return spec;
    case kLightInt:        spec.minVal = 0.0; spec.maxVal = 1e6; spec.stepFixed = 1.0; spec.prec = 1; return spec;
    case kLightTemp:       spec.minVal = 1000.0; spec.maxVal = 40000.0; spec.stepFixed = 50.0; spec.prec = 0; return spec;
    case kLightRad:        spec.minVal = 0.0; spec.maxVal = 90.0;  spec.stepFixed = 0.5; spec.prec = 1; return spec;
    case kLightColR:
    case kLightColG:
    case kLightColB:       spec.minVal = 0.0; spec.maxVal = 4.0;   spec.stepFixed = 0.02; spec.prec = 2; return spec;
    case kClnCount:
    case kClnCountX:
    case kClnCountY:
    case kClnCountZ:       spec.isInt = true; spec.minVal = 1.0; spec.maxVal = 1000.0; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kClnSeed:         spec.isInt = true; spec.minVal = 0.0; spec.maxVal = 999999.0; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kClnSpaceX:
    case kClnSpaceY:
    case kClnSpaceZ:       spec.minVal = -1e4 * us; spec.maxVal = 1e4 * us; spec.prec = 2; return spec;
    case kClnRadius:       spec.minVal = 0.0; spec.maxVal = 1e4 * us; spec.prec = 2; return spec;
    case kClnPoissonRad:   spec.minVal = 1e-6 * us; spec.maxVal = 1e4 * us; spec.prec = 2; return spec;
    case kClnSplineStep:   spec.minVal = 1e-6 * us; spec.maxVal = 1e5 * us; spec.prec = 2; return spec;
    case kClnSplineOffset: spec.minVal = -1e5 * us; spec.maxVal = 1e5 * us; spec.prec = 2; return spec;
    case kClnAngle:      spec.minVal = -3600.0; spec.maxVal = 3600.0; spec.stepFixed = 1.0; spec.prec = 1; return spec;
    case kClnRandPosX:
    case kClnRandPosY:
    case kClnRandPosZ:   spec.minVal = 0.0; spec.maxVal = 1e5 * us; spec.prec = 2; return spec;
    case kClnRandAngX:
    case kClnRandAngY:
    case kClnRandAngZ:   spec.minVal = 0.0; spec.maxVal = 360.0; spec.stepFixed = 1.0; spec.prec = 1; return spec;
    case kClnRandSclX:
    case kClnRandSclY:
    case kClnRandSclZ:   spec.minVal = 0.0; spec.maxVal = 99.9; spec.stepFixed = 1.0; spec.prec = 1; return spec;
    case kExtDepth:      spec.minVal = -1e4 * us; spec.maxVal = 1e4 * us; spec.prec = 2; return spec;
    case kExtBevel:
    case kExtEndBevel:   spec.minVal = 0.0; spec.maxVal = 1e3 * us; spec.prec = 2; return spec;
    case kExtCustomDirX:
    case kExtCustomDirY:
    case kExtCustomDirZ: spec.minVal = -100.0; spec.maxVal = 100.0; spec.stepFixed = 0.05; spec.prec = 2; return spec;
    case kLatAngle:      spec.minVal = 0.0; spec.maxVal = 360.0; spec.stepFixed = 1.0; spec.prec = 1; return spec;
    case kSwpTwist:      spec.minVal = -3600.0; spec.maxVal = 3600.0; spec.stepFixed = 1.0; spec.prec = 1; return spec;
    case kSwpScale:      spec.minVal = 0.05; spec.maxVal = 10.0; spec.stepFixed = 0.05; spec.prec = 2; return spec;
    case kUniteRes:      spec.isInt = true; spec.minVal = 8.0; spec.maxVal = 2048.0; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kUniteSmooth:   spec.minVal = 0.0; spec.maxVal = 100000.0; spec.prec = 6; return spec;
    case kUniteOpt:      spec.isInt = true; spec.minVal = 0.0; spec.maxVal = 100.0; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kPlantSeed:     spec.isInt = true; spec.minVal = 0.0; spec.maxVal = 99999.0; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kPlantDay:      spec.isInt = true; spec.minVal = 1.0; spec.maxVal = 365.0; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kPlantGrowth:
    case kPlantDensity:  spec.minVal = 0.0; spec.maxVal = 100.0; spec.stepFixed = 1.0; spec.prec = 1; return spec;
    case kCurvSmooth:    spec.minVal = 0.0; spec.maxVal = 1e4 * us; spec.stepFixed = 1.0; spec.prec = 2; return spec;
    case kCurvAngle:     spec.minVal = 1.0; spec.maxVal = 60.0; spec.stepFixed = 1.0; spec.prec = 1; return spec;
    case kCurvDev:       spec.minVal = 1e-4 * us; spec.maxVal = 1e4 * us; spec.stepFixed = 0.05; spec.prec = 3; return spec;
    case kPhysStiff:
    case kPhysDamp:
    case kPhysBend:
    case kPhysFollow:    spec.minVal = 0.0; spec.maxVal = 1.0; spec.stepFixed = 0.02; spec.prec = 2; return spec;
    case kPhysGravityX:
    case kPhysGravityY:
    case kPhysGravityZ:  spec.minVal = -100.0; spec.maxVal = 100.0; spec.stepFixed = 0.1; spec.prec = 2; return spec;
    case kPhysGroundY:   spec.minVal = -1e5 * us; spec.maxVal = 1e5 * us; spec.prec = 2; return spec;
    case kPhysIters:     spec.isInt = true; spec.minVal = 1.0; spec.maxVal = 32.0; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kPhysVertMass:  spec.minVal = 0.0;  spec.maxVal = 1000.0; spec.stepFixed = 0.05; spec.prec = 2; return spec;
    case kCamFov:        spec.minVal = 10.0; spec.maxVal = 140.0; spec.stepFixed = 1.0; spec.prec = 1; return spec;
    case kCamResX:
    case kCamResY:       spec.isInt = true; spec.minVal = 8.0; spec.maxVal = 8192.0; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kCamSamples:    spec.isInt = true; spec.minVal = 1.0; spec.maxVal = static_cast<f64>(INT32_MAX); spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kSplineSubdiv:  spec.isInt = true; spec.minVal = 1.0; spec.maxVal = 256.0; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kSplineApproxDeg: spec.minVal = 1.0; spec.maxVal = 180.0; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kQuadPatchCells:  spec.isInt = true; spec.minVal = 6.0; spec.maxVal = 6000.0; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    default: break;
    }

    if (isMorphWeightField(fid)) {
        spec.minVal = 0.0; spec.maxVal = 100.0; spec.stepFixed = 1.0; spec.prec = 1;
        return spec;
    }

    if (fid >= kParamDim1 && fid <= kParamDim5) {
        const EntityId sel = scene.selectedEntity();
        if (sel.isValid() && scene.isAlive(sel)) {
            if (const auto* pd = scene.paramSolidDesc(sel)) {
                const bool isApprox =
                    (pd->shape == SplineShapeType::Sphere && fid == kParamDim2) ||
                    ((pd->shape == SplineShapeType::Bolt || pd->shape == SplineShapeType::Nut || pd->shape == SplineShapeType::Washer) && fid == kParamDim2) ||
                    (pd->shape == SplineShapeType::Tube && fid == kParamDim4) ||
                    (pd->shape == SplineShapeType::Capsule && fid == kParamDim4) ||
                    (pd->shape != SplineShapeType::Cube && pd->shape != SplineShapeType::Tube &&
                     pd->shape != SplineShapeType::Capsule && pd->shape != SplineShapeType::Bolt &&
                     pd->shape != SplineShapeType::Sphere && fid >= kParamDim3);
                if (isApprox) {
                    spec.minVal = 1.0; spec.maxVal = 180.0; spec.stepFixed = 1.0; spec.prec = 0;
                    return spec;
                }
                spec.minVal = 0.0; spec.maxVal = 1e5 * us; spec.prec = 2;
                return spec;
            }
            if (const auto* ps = scene.paramSplineDesc(sel)) {
                if ((ps->shape == SplineShapeType::Gear || ps->shape == SplineShapeType::Pulley) && fid == kParamDim1) {
                    spec.isInt = true;
                    spec.minVal = (ps->shape == SplineShapeType::Pulley) ? 8.0 : 4.0;
                    spec.maxVal = 128.0; spec.stepFixed = 1.0; spec.prec = 0;
                    return spec;
                }
                if ((ps->shape == SplineShapeType::Gear || ps->shape == SplineShapeType::Pulley) && fid == kParamDim2) {
                    spec.minVal = 0.01 * us * 0.001; spec.maxVal = 1000.0 * us * 0.001; spec.prec = 3;
                    return spec;
                }
                if ((ps->shape == SplineShapeType::Gear || ps->shape == SplineShapeType::Pulley) && fid == kParamDim3) {
                    spec.minVal = 0.0; spec.maxVal = 1e5 * us; spec.prec = 2;
                    return spec;
                }
                if (ps->shape == SplineShapeType::Polyhedron && fid == kParamDim1) {
                    spec.isInt = true; spec.minVal = 3.0; spec.maxVal = 128.0; spec.stepFixed = 1.0; spec.prec = 0;
                    return spec;
                }
                if (ps->shape == SplineShapeType::Helix && fid == kParamDim4) {
                    spec.minVal = 0.001; spec.maxVal = 256.0; spec.minStep = 1e-3; spec.prec = 3;
                    return spec;
                }
                const bool isApprox =
                    ((ps->shape == SplineShapeType::Gear || ps->shape == SplineShapeType::Pulley) && fid >= kParamDim4) ||
                    (ps->shape == SplineShapeType::Helix && fid >= kParamDim5) ||
                    (ps->shape == SplineShapeType::Text && fid >= kParamDim2) ||
                    (ps->shape != SplineShapeType::Square && ps->shape != SplineShapeType::Polyhedron &&
                     ps->shape != SplineShapeType::Gear && ps->shape != SplineShapeType::Pulley &&
                     ps->shape != SplineShapeType::Helix && ps->shape != SplineShapeType::Text &&
                     fid >= kParamDim2);
                if (isApprox) {
                    spec.minVal = 1.0; spec.maxVal = 180.0; spec.stepFixed = 1.0; spec.prec = 0;
                    return spec;
                }
                spec.minVal = 0.0; spec.maxVal = 1e5 * us; spec.prec = 2;
                return spec;
            }
        }
    }
    return spec;
}

f64 EditorUi::readAttrNumericForEntity(const SceneStore& scene, EntityId sel, u32 fieldId, const EditorUiState& state) const {
    if (!sel.isValid() || !scene.isAlive(sel)) return 0.0;
    const f64 sc = displayUnitScale(displayUnit_);
    if (fieldId == kMeshCreaseDeg) {
        if (const auto* pp = scene.plantParams(sel))      return static_cast<f64>(pp->creaseAngleDeg);
        if (const auto* sap = scene.stockAssetParams(sel)) return static_cast<f64>(sap->creaseAngleDeg);
        return static_cast<f64>(state.selectedCreaseDeg);
    }
    if (const LightParams* lp = scene.lightParams(sel)) {
        if (fieldId == kLightInt)  return static_cast<f64>(lp->intensity) * 100.0;
        if (fieldId == kLightTemp) return static_cast<f64>(lp->temperatureK);
        if (fieldId == kLightRad)  return lp->radius;
        if (fieldId == kLightColR) return lp->color.x;
        if (fieldId == kLightColG) return lp->color.y;
        if (fieldId == kLightColB) return lp->color.z;
    }
    if (const ClonerParams* cp = scene.clonerParams(sel);
        cp && ((fieldId >= kClnCountX && fieldId <= kClnSeed) || fieldId == kClnPoissonRad ||
               fieldId == kClnSplineStep || fieldId == kClnSplineOffset || fieldId == kClnCount)) {
        switch (fieldId) {
        case kClnCount:      return static_cast<f64>(cp->effectiveRadialOrObjectCount());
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
        case kClnSeed:         return static_cast<f64>(cp->seed);
        case kClnPoissonRad:   return cp->poissonRadius * sc;
        case kClnSplineStep:   return cp->splineStep * sc;
        case kClnSplineOffset: return cp->splineOffset * sc;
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
        if (fieldId == kUniteSmooth) return up->smoothing * 1000.0;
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
        if (fieldId >= kMorphWeightBase && fieldId < kMorphWeightBase + kMaxMorphPoseFields) {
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
    if (fieldId == kSplineApproxDeg) {
        if (const auto* sd = scene.splineData(sel)) return sd->cage.approxAngle;
    }
    if (fieldId >= kParamDim1 && fieldId <= kParamDim5) {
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
                if (fieldId == kParamDim2) return ps->moduleMm * 0.001 * sc;
                if (fieldId == kParamDim3) return ps->boreDiameter * sc;
                return ps->approxAngleDeg;
            }
            if (ps->shape == SplineShapeType::Helix) {
                if (fieldId == kParamDim1) return ps->startDiameter * sc;
                if (fieldId == kParamDim2) return ps->endDiameter * sc;
                if (fieldId == kParamDim3) return ps->pitch * sc;
                if (fieldId == kParamDim4) return ps->turns;
                return ps->approxAngleDeg;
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

bool EditorUi::isAttrFieldMixed(const SceneStore& scene, u32 fieldId, const EditorUiState& state) const {
    if (fieldId == kMeshCreaseDeg) return state.selectedCreaseMixed;
    if (fieldId == kTlCurFrame || fieldId == kTlTotalFrames || fieldId == kSoftSelRadius ||
        (fieldId >= kPosX && fieldId <= kSclZ) || isMaterialField(fieldId)) {
        return false;
    }
    if (scene.selectedCount() <= 1u) return false;
    const auto targets = selectedSameTypeEntities(scene);
    if (targets.size() <= 1u) return false;
    const f64 v0 = readAttrNumericForEntity(scene, targets[0], fieldId, state);
    for (size_t i = 1; i < targets.size(); ++i) {
        const f64 vi = readAttrNumericForEntity(scene, targets[i], fieldId, state);
        if (std::abs(vi - v0) > 1e-7 * std::max({1.0, std::abs(v0), std::abs(vi)})) return true;
    }
    return false;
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
        default: return 0.0;
        }
    }
    const EntityId sel = scene.selectedEntity();
    if (!sel.isValid() || !scene.isAlive(sel)) return 0.0;
    return readAttrNumericForEntity(scene, sel, fieldId, state);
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
    for (const auto& lb : dl.labels) {
        if (lb.text.empty()) continue;
        const f32 fs = std::max(lb.fontSizePx, 8.0f);
        const f32 kScale = fs / 11.0f;
        const Vec2f sz = uiRenderer.textAtlas().measureUtf8(lb.text, FontKind::Mono, fs);
        const Vec4f plate{
            lb.posPx.x - 4.0f * kScale,
            lb.posPx.y - 2.0f * kScale,
            lb.posPx.x + sz.x + 4.0f * kScale,
            lb.posPx.y + sz.y + 2.0f * kScale
        };
        uiRenderer.pushRect(plate, clipPx, packRgba8(0x16, 0x16, 0x16, 235), 3.0f * kScale);
        uiRenderer.pushText(lb.text, lb.posPx.x, lb.posPx.y, clipPx, FontKind::Mono, fs, lb.colorRgba8);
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
                                        const mesh_edit::ComponentSelection* compSel,
                                        const MultiPaneOverlays* multiPane) {
    EditorHostEvent hostEvent = EditorHostEvent::None;
    (void)cullStats; (void)profiler; (void)adapterName;
    const f32 sc = std::clamp(state.effUiScale, 0.5f, 3.0f);
    const f32 W  = static_cast<f32>(std::max(viewW, 1u));
    const f32 H  = static_cast<f32>(std::max(viewH, 1u));
    const Vec4f fullClip{0.0f, 0.0f, W, H};

    uiRenderer.beginFrame(viewW, viewH, sc);

    // Initialize default #obWrap height to 38vh (exact index.html CSS!)
    if (!treeHeightInited_) {
        preferredTreeHeightDip_ = std::max(68.0f, (H / sc) * 0.38f);
        treeHeightDip_          = preferredTreeHeightDip_;
        treeHeightInited_       = true;
    }

    // Clamp effective treeHeightDip_ non-destructively (preserving preferredTreeHeightDip_ across resizes)
    // and adapt #panels min-height on very short / high-DPI windows so #hud never overflows off-screen.
    const f32 fixedBarsDip   = 32.0f + 36.0f + 32.0f + 32.0f + 32.0f + 30.0f + 20.0f + 78.0f;
    const f32 availFlexDip   = std::max(48.0f, (H / sc) - fixedBarsDip);
    const f32 panelsMinDip   = std::clamp(availFlexDip - 40.0f, 24.0f, 100.0f);
    const f32 minTreeDip     = std::min(40.0f, std::max(24.0f, availFlexDip - panelsMinDip));
    const f32 maxTreeDip     = std::max(minTreeDip, availFlexDip - panelsMinDip);
    if (!treeResizing_) {
        treeHeightDip_ = std::clamp(preferredTreeHeightDip_, minTreeDip, maxTreeDip);
    } else {
        treeHeightDip_ = std::clamp(treeHeightDip_, minTreeDip, maxTreeDip);
    }
    if (showCurves_ && !curvesHeightInited_) {
        curvesHeightDip_    = (preferredCurvesHeightDip_ > 0.0f) ? preferredCurvesHeightDip_ : std::max(120.0f, (H / sc) * 0.5f);
        curvesHeightInited_ = true;
    }
    const f32 maxCurvesDip = std::max(17.0f, (H / sc) - 90.0f);
    if (!curvesResizing_ && preferredCurvesHeightDip_ > 0.0f) {
        curvesHeightDip_ = std::clamp(preferredCurvesHeightDip_, 17.0f, maxCurvesDip);
    } else {
        curvesHeightDip_ = std::clamp(curvesHeightDip_, 17.0f, maxCurvesDip);
    }

    if (!scene.materials().empty() && activeMaterial_ >= scene.materials().size()) {
        activeMaterial_ = 0;
    }

    uvProjActive_ = state.uvProjectionMode && state.uvProjectionTarget.isValid() && scene.isAlive(state.uvProjectionTarget);
    uvProjTarget_ = uvProjActive_ ? state.uvProjectionTarget : EntityId::invalid();
    if (scene.selectionRevision() != lastSyncedSelRev_) {
        lastSyncedSelRev_ = scene.selectionRevision();
        if (selectionArea_ != SelectionArea::Materials) {
            syncActiveMaterialToSelection(scene);
        }
    }

    // Reset Attributes panel scroll & cancel stale attribute numeric/ref edit when selection changes
    {
        const EntityId curPrimary = scene.selectedEntity();
        if (curPrimary != lastAttrPanelEntity_) {
            lastAttrPanelEntity_ = curPrimary;
            panelScrollDip_      = 0.0f;
            refDropFocused_      = false;
            if (editFieldId_ != kNumNone && editFieldId_ != kTlCurFrame && editFieldId_ != kTlTotalFrames &&
                !isMaterialField(editFieldId_)) {
                editFieldId_             = kNumNone;
                editBuffer_.clear();
                editCaret_               = 0;
                editDirty_               = false;
                editSelectAll_           = false;
                editFieldMixedBlank_     = false;
                editSessionMutated_      = false;
                editSessionEntity_       = EntityId::invalid();
                editSessionBeforeRoots_.clear();
                editSessionBeforeAttr_.clear();
            }
        }
    }

    const Vec4f vpRect = viewportRectPx(viewW, viewH, sc, false);
    const f32 unusedMarginCheck_ = 0.0f; (void)unusedMarginCheck_;

    auto clearNumericEditState = [&]() {
        editFieldId_             = kNumNone;
        editBuffer_.clear();
        editCaret_               = 0;
        editDirty_               = false;
        editSelectAll_           = false;
        editFieldMixedBlank_     = false;
        editSessionMutated_      = false;
        editSessionEntity_       = EntityId::invalid();
        editSessionAffectsPivot_ = false;
        editSessionIsCompCoord_  = false;
        editSessionIsUvProj_     = false;
        editSessionBeforeRoots_.clear();
        editSessionBeforeAttr_.clear();
    };

    auto snapshotNumericEditSession = [&](u32 fid, f64 curVal) {
        editSessionOrigValue_    = curVal;
        editSessionMutated_      = false;
        editSessionEntity_       = scene.selectedEntity();
        editSessionAffectsPivot_ = gizmo.pivotEdit();
        editSessionIsUvProj_     = (uvProjActive_ && fid >= kPosX && fid <= kSclZ);
        if (editSessionIsUvProj_ && uvProjTarget_.isValid() && scene.isAlive(uvProjTarget_)) {
            const u32 sl = scene.toDense(uvProjTarget_);
            const u32 mi = scene.meshIndices()[sl];
            const auto* sp = scene.splinePatchParams(uvProjTarget_);
            editBeforeUvProjHad_ = (mi < meshes.size() && meshes[mi].hasCustomUvProjection) || (sp && sp->hasCustomUvProjection);
            editBeforeUvProj_    = (mi < meshes.size() && meshes[mi].hasCustomUvProjection) ? meshes[mi].uvProjectionMatrix
                                 : (sp && sp->hasCustomUvProjection) ? sp->uvProjectionMatrix
                                 : SceneStore::initialCubicProjectionForWorld(scene.computeLiveWorldTransform(sl));
        }
        editSessionIsCompCoord_  = (!editSessionIsUvProj_ && !gizmo.pivotEdit() && fid >= kPosX && fid <= kSclZ && compSel &&
                                    (!compSel->vertices.empty() || !compSel->edges.empty() || !compSel->faces.empty()) &&
                                    scene.selectedRootsCached().size() == 1u);
        editSessionBeforeRoots_.clear();
        for (EntityId rid : scene.selectedRootsCached()) {
            if (!scene.isAlive(rid)) continue;
            const u32 sl = scene.toDense(rid);
            editSessionBeforeRoots_.push_back({rid, scene.localTransforms()[sl], scene.localPivots()[sl]});
        }
        editSessionBeforeAttr_.clear();
        if (fid != kTlCurFrame && fid != kTlTotalFrames && fid != kSoftSelRadius &&
            fid != kMeshCreaseDeg && !(fid >= kPosX && fid <= kSclZ) && !isMaterialField(fid)) {
            editSessionBeforeAttr_ = captureAttrSnaps(scene, selectedSameTypeEntities(scene));
        }
        if (isMaterialField(fid) && activeMaterial_ < scene.materials().size()) {
            editSessionBeforeMat_ = scene.materials()[activeMaterial_];
        }
    };

    auto beginNumericEdit = [&](u32 fid, bool selectAll) {
        const auto spec = numericFieldSpec(fid, scene, displayUnitScale(displayUnit_));
        const bool isMixed = isAttrFieldMixed(scene, fid, state);
        const f64 curVal = getCurrentNumericValue(scene, gizmo.coordSpace(), gizmo.pivotEdit(), fid, state, meshes, compSel);
        editFieldId_         = fid;
        editStartValue_      = curVal;
        editFieldMixedBlank_ = isMixed;
        editBuffer_          = isMixed ? std::string{} : fmtCompact(curVal, spec.prec);
        editCaret_           = editBuffer_.size();
        editDirty_           = false;
        editSelectAll_       = isMixed ? false : selectAll;
        textEditMode_        = TextEditMode::None;
        editingDoc_          = false;
        refDropFocused_      = false;
        snapshotNumericEditSession(fid, curVal);
    };

    auto revertActiveNumericField = [&]() {
        if (editFieldId_ == kNumNone) return;
        if (editSessionMutated_) {
            const bool isCoordEd = (editFieldId_ >= kPosX && editFieldId_ <= kSclZ);
            const bool isMatEd   = isMaterialField(editFieldId_);
            if (isCoordEd && editSessionIsUvProj_) {
                uvProjDirty_      = true;
                uvProjRecordUndo_ = false;
                uvProjBeforeHad_  = editBeforeUvProjHad_;
                uvProjBeforeMat_  = editBeforeUvProj_;
                uvProjAfterMat_   = editBeforeUvProj_;
                hostEvent         = EditorHostEvent::UvProjectionEdited;
            } else if (isCoordEd && editSessionIsCompCoord_) {
                hasPendingCompCoordDelta_ = true;
                pendingCompDelta_         = Mat4d::identity();
                pendingCompUseStretch_    = false;
                pendingCompRecordUndo_    = false;
                pendingCompIsRevert_      = true;
                pendingCompIsLive_        = false;
                hostEvent                 = EditorHostEvent::ApplyComponentCoordDelta;
            } else if (isCoordEd && !editSessionBeforeRoots_.empty()) {
                for (const auto& rs : editSessionBeforeRoots_) {
                    if (!scene.isAlive(rs.id)) continue;
                    if (editSessionAffectsPivot_) scene.setLocalPivot(rs.id, rs.beforePivot);
                    else                          scene.setLocalTransform(rs.id, rs.beforeLocal);
                }
            } else if (isMatEd && activeMaterial_ < scene.materials().size()) {
                bus.dispatch("material.update", {{"materialId", activeMaterial_}, {"material", editSessionBeforeMat_}, {"recordUndo", false}});
            } else if (!editSessionBeforeAttr_.empty()) {
                restoreAttrSnaps(scene, editSessionBeforeAttr_);
            } else if (editFieldId_ == kMeshCreaseDeg) {
                pendingCreaseDeg_        = -1.0f;
                pendingCreaseRecordUndo_ = false;
                pendingCreaseBeforeDeg_  = -1.0f;
                hostEvent                = EditorHostEvent::ApplyMeshCreaseAngle;
            } else {
                const EditorHostEvent ev = applyLightOrGenField(scene, editFieldId_, editSessionOrigValue_, false);
                if (ev != EditorHostEvent::None) hostEvent = ev;
            }
        }
        clearNumericEditState();
    };

    // Helper to commit an active numeric field edit ONLY when user actually modified text or arrow-stepped!
    auto commitActiveNumericField = [&](bool forceCommit) {
        if (editFieldId_ == kNumNone) return;
        const bool isCoordEd = (editFieldId_ >= kPosX && editFieldId_ <= kSclZ);
        const bool isMatEd   = isMaterialField(editFieldId_);

        auto commitFromSessionBaseline = [&]() {
            if (isCoordEd && editSessionIsUvProj_) {
                uvProjDirty_      = true;
                uvProjRecordUndo_ = true;
                uvProjBeforeHad_  = editBeforeUvProjHad_;
                uvProjBeforeMat_  = editBeforeUvProj_;
                hostEvent         = EditorHostEvent::UvProjectionEdited;
            } else if (isCoordEd && editSessionIsCompCoord_) {
                hasPendingCompCoordDelta_ = true;
                pendingCompDelta_         = Mat4d::identity();
                pendingCompUseStretch_    = false;
                pendingCompRecordUndo_    = true;
                pendingCompIsRevert_      = false;
                pendingCompIsLive_        = false;
                hostEvent                 = EditorHostEvent::ApplyComponentCoordDelta;
            } else if (isCoordEd && !editSessionBeforeRoots_.empty()) {
                TransformDeltaEntry entry{};
                for (const auto& rs : editSessionBeforeRoots_) {
                    if (!scene.isAlive(rs.id)) continue;
                    const u32 slot = scene.toDense(rs.id);
                    TransformDeltaEntry::Item item{};
                    item.id           = rs.id;
                    item.guid         = scene.guids()[slot];
                    item.affectsPivot = editSessionAffectsPivot_;
                    item.beforeLocal  = rs.beforeLocal;
                    item.afterLocal   = scene.localTransforms()[slot];
                    item.beforePivot  = rs.beforePivot;
                    item.afterPivot   = scene.localPivots()[slot];
                    entry.items.push_back(item);
                }
                if (!entry.items.empty()) scene.commitTransformDelta(std::move(entry));
            } else if (isMatEd && activeMaterial_ < scene.materials().size()) {
                scene.updateMaterialWithUndo(activeMaterial_, editSessionBeforeMat_, scene.materials()[activeMaterial_]);
                activeMaterial_ = scene.deduplicateMaterialIfIdenticalWithUndo(activeMaterial_);
            } else if (!editSessionBeforeAttr_.empty()) {
                std::vector<EntityId> ids;
                ids.reserve(editSessionBeforeAttr_.size());
                for (const auto& s : editSessionBeforeAttr_) ids.push_back(s.id);
                const auto afterSnaps = captureAttrSnaps(scene, ids);
                commitAttrSnapsUndo(scene, "Edit Attributes", editSessionBeforeAttr_, afterSnaps);
            } else if (std::abs(editStartValue_ - editSessionOrigValue_) > 1e-15) {
                if (editFieldId_ == kMeshCreaseDeg) {
                    const EditorHostEvent ev = applyLightOrGenField(scene, editFieldId_, editStartValue_, true);
                    pendingCreaseBeforeDeg_ = static_cast<f32>(std::clamp(editSessionOrigValue_, 0.0, 180.0));
                    if (ev != EditorHostEvent::None) hostEvent = ev;
                } else {
                    applyLightOrGenField(scene, editFieldId_, editSessionOrigValue_, false);
                    const EditorHostEvent ev = applyLightOrGenField(scene, editFieldId_, editStartValue_, true);
                    if (ev != EditorHostEvent::None) hostEvent = ev;
                }
            }
        };

        if (editDirty_ || forceCommit) {
            f64 parsed = 0.0;
            if (editor::parseFiniteExpression(editBuffer_, parsed)) {
                const auto spec = numericFieldSpec(editFieldId_, scene, displayUnitScale(displayUnit_));
                parsed = clampToNumericSpec(spec, parsed);
                if (spec.isInt) parsed = clampToNumericSpec(spec, std::round(parsed));
                if (editSessionMutated_) {
                    if (isCoordEd) {
                        applyCoordField(scene, bus, gizmo.coordSpace(), gizmo.pivotEdit(), editFieldId_, parsed, false, meshes, compSel);
                        if (uvProjDirty_) hostEvent = EditorHostEvent::UvProjectionEdited;
                        else if (hasPendingCompCoordDelta_) hostEvent = EditorHostEvent::ApplyComponentCoordDelta;
                    } else if (isMatEd) {
                        applyMaterialField(scene, bus, editFieldId_, parsed, false);
                    } else {
                        const EditorHostEvent ev = applyLightOrGenField(scene, editFieldId_, parsed, false);
                        if (ev != EditorHostEvent::None) hostEvent = ev;
                    }
                    editStartValue_ = parsed;
                    commitFromSessionBaseline();
                } else {
                    if (isCoordEd) {
                        applyCoordField(scene, bus, gizmo.coordSpace(), gizmo.pivotEdit(), editFieldId_, parsed, true, meshes, compSel);
                        if (uvProjDirty_) hostEvent = EditorHostEvent::UvProjectionEdited;
                        else if (hasPendingCompCoordDelta_) hostEvent = EditorHostEvent::ApplyComponentCoordDelta;
                    } else if (isMatEd) {
                        applyMaterialField(scene, bus, editFieldId_, parsed, true);
                    } else {
                        const EditorHostEvent ev = applyLightOrGenField(scene, editFieldId_, parsed, true);
                        if (ev != EditorHostEvent::None) hostEvent = ev;
                    }
                }
            } else if (editSessionMutated_) {
                revertActiveNumericField();
                return;
            }
        } else if (editSessionMutated_) {
            commitFromSessionBaseline();
        }
        clearNumericEditState();
    };

    auto startNumericScrub = [&](u32 fid) {
        const auto spec = numericFieldSpec(fid, scene, displayUnitScale(displayUnit_));
        scrubFieldId_      = fid;
        scrubStartMouseX_  = input.mouseX;
        scrubStartMouseY_  = input.mouseY;
        scrubPrevMouseX_   = input.mouseX;
        scrubPrevMouseY_   = input.mouseY;
        scrubAccumDip_     = 0.0;
        scrubStartValue_   = getCurrentNumericValue(scene, gizmo.coordSpace(), gizmo.pivotEdit(), fid, state, meshes, compSel);
        scrubLastValue_    = scrubStartValue_;
        scrubCrossingStep_ = stepForNumericSpec(spec, scrubStartValue_);
        if (fid == kMeshCreaseDeg) pendingCreaseBeforeDeg_ = static_cast<f32>(std::clamp(scrubStartValue_, 0.0, 180.0));
        scrubMutated_      = false;
        scrubEntity_       = scene.selectedEntity();
        scrubAffectsPivot_ = gizmo.pivotEdit();
        scrubIsUvProj_     = (uvProjActive_ && fid >= kPosX && fid <= kSclZ);
        if (scrubIsUvProj_ && uvProjTarget_.isValid() && scene.isAlive(uvProjTarget_)) {
            const u32 sl = scene.toDense(uvProjTarget_);
            const u32 mi = scene.meshIndices()[sl];
            const auto* sp = scene.splinePatchParams(uvProjTarget_);
            scrubBeforeUvProjHad_ = (mi < meshes.size() && meshes[mi].hasCustomUvProjection) || (sp && sp->hasCustomUvProjection);
            scrubBeforeUvProj_    = (mi < meshes.size() && meshes[mi].hasCustomUvProjection) ? meshes[mi].uvProjectionMatrix
                                  : (sp && sp->hasCustomUvProjection) ? sp->uvProjectionMatrix
                                  : SceneStore::initialCubicProjectionForWorld(scene.computeLiveWorldTransform(sl));
        }
        scrubIsCompCoord_  = (!scrubIsUvProj_ && !gizmo.pivotEdit() && fid >= kPosX && fid <= kSclZ && compSel &&
                              (!compSel->vertices.empty() || !compSel->edges.empty() || !compSel->faces.empty()) &&
                              scene.selectedRootsCached().size() == 1u);
        scrubBeforeRoots_.clear();
        for (EntityId rid : scene.selectedRootsCached()) {
            if (!scene.isAlive(rid)) continue;
            const u32 sl = scene.toDense(rid);
            scrubBeforeRoots_.push_back({rid, scene.localTransforms()[sl], scene.localPivots()[sl]});
        }
        scrubBeforeAttr_.clear();
        if (fid != kTlCurFrame && fid != kTlTotalFrames && fid != kSoftSelRadius &&
            fid != kMeshCreaseDeg && !(fid >= kPosX && fid <= kSclZ) && !isMaterialField(fid)) {
            scrubBeforeAttr_ = captureAttrSnaps(scene, selectedSameTypeEntities(scene));
        }
        if (scrubEntity_.isValid() && scene.isAlive(scrubEntity_)) {
            const u32 sl = scene.toDense(scrubEntity_);
            scrubBeforeLocal_ = scene.localTransforms()[sl];
            scrubBeforePivot_ = scene.localPivots()[sl];
        }
        if (isMaterialField(fid) && activeMaterial_ < scene.materials().size()) {
            scrubBeforeMat_ = scene.materials()[activeMaterial_];
        }
    };

    auto enumCountAndCurrent = [&](u32 act, EntityId ent, i32& outCount, i32& outIdx) -> bool {
        outCount = 0; outIdx = 0;
        if (!ent.isValid() || !scene.isAlive(ent)) return false;
        if (act == kActLightKindCycle) {
            const auto* lp = scene.lightParams(ent);
            if (!lp) return false;
            outCount = 2;
            outIdx   = (lp->kind == LightKind::Point) ? 1 : 0;
            return true;
        }
        if (act == kActClnSurfDistCyc) {
            const auto* cp = scene.clonerParams(ent);
            if (!cp) return false;
            outCount = 4;
            outIdx   = static_cast<i32>(std::min<u32>(cp->surfaceDistribution, 3u));
            return true;
        }
        if (act == kActParamHwSizeCyc) {
            const auto* pd = scene.paramSolidDesc(ent);
            if (!pd) return false;
            const auto sizes = parametric::hardwareSizesForType(pd->shape, pd->hardwareType);
            if (sizes.empty()) return false;
            outCount = static_cast<i32>(sizes.size());
            for (i32 i = 0; i < outCount; ++i) {
                if (pd->hardwareSize == sizes[static_cast<size_t>(i)]) { outIdx = i; break; }
            }
            return true;
        }
        if (act == kActParamHwTypeCyc) {
            const auto* pd = scene.paramSolidDesc(ent);
            if (!pd) return false;
            const auto types = parametric::hardwareTypesForShape(pd->shape);
            if (types.empty()) return false;
            outCount = static_cast<i32>(types.size());
            for (i32 i = 0; i < outCount; ++i) {
                if (pd->hardwareType == types[static_cast<size_t>(i)]) { outIdx = i; break; }
            }
            return true;
        }
        if (act == kActParamBoltLenCyc) {
            const auto* pd = scene.paramSolidDesc(ent);
            if (!pd || pd->shape != SplineShapeType::Bolt) return false;
            const auto lens = parametric::boltLengthsMmForTypeSize(pd->hardwareType, pd->hardwareSize);
            if (lens.empty()) return false;
            const f64 scToMm = (pd->unitScale > 1e-12) ? (1.0 / pd->unitScale) : 1000.0;
            const f64 curMm  = pd->exactBoltLength.resolve(pd->boltLength, scToMm);
            outCount = static_cast<i32>(lens.size());
            f64 bestDiff = 1e30;
            for (i32 i = 0; i < outCount; ++i) {
                const f64 d = std::abs(lens[static_cast<size_t>(i)] - curMm);
                if (d < bestDiff) { bestDiff = d; outIdx = i; }
            }
            return true;
        }
        if (act == kActStockCarPresetCyc) {
            const auto* sap = scene.stockAssetParams(ent);
            if (!sap || sap->kind != "car") return false;
            static constexpr const char* kCarPresets[10] = {
                "red", "gold", "blue", "silver", "graphite",
                "green", "white", "violet", "beige", "black"
            };
            outCount = 10;
            for (i32 i = 0; i < 10; ++i) {
                if (sap->preset == kCarPresets[i]) { outIdx = i; break; }
            }
            return true;
        }
        if (act >= kActMorphInterpBase && act < kActMorphInterpBase + kMaxMorphPoseFields) {
            const auto* mt = scene.morphTag(ent);
            const u32 pi = act - kActMorphInterpBase;
            if (!mt || pi >= mt->poses.size()) return false;
            outCount = 3;
            outIdx   = static_cast<i32>(std::min<u8>(static_cast<u8>(mt->poses[pi].interp), 2u));
            return true;
        }
        return false;
    };

    auto applyEnumIndex = [&](u32 act, EntityId ent, i32 idx, bool recordUndo) {
        if (!ent.isValid() || !scene.isAlive(ent)) return;
        if (act >= kActMorphInterpBase && act < kActMorphInterpBase + kMaxMorphPoseFields) {
            if (auto* mt = scene.morphTag(ent)) {
                const u32 pi = act - kActMorphInterpBase;
                if (pi < mt->poses.size()) {
                    const MorphInterp beforeI = mt->poses[pi].interp;
                    const auto nxt = static_cast<MorphInterp>(std::clamp(idx, 0, 2));
                    if (beforeI != nxt) {
                        mt->setPoseInterp(pi, nxt);
                        scene.markCadDirty();
                        if (recordUndo) {
                            const Guid128 g = scene.guids()[scene.toDense(ent)];
                            HistoryEntry he{}; he.label = "Morph Interp";
                            HistoryCustomOp op{}; op.approxBytes = 64u;
                            op.undoFn = [s = &scene, g, pi, beforeI]() { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e); m && pi < m->poses.size()) { m->setPoseInterp(pi, beforeI); s->markCadDirty(); } };
                            op.redoFn = [s = &scene, g, pi, nxt]()     { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e); m && pi < m->poses.size()) { m->setPoseInterp(pi, nxt);     s->markCadDirty(); } };
                            he.ops.push_back(std::move(op));
                            scene.commitHistory(std::move(he));
                        }
                    }
                }
            }
            return;
        }

        std::vector<EntityId> targets = selectedSameTypeEntities(scene);
        if (targets.empty()) targets.push_back(ent);
        const bool isHardware = (act == kActParamHwSizeCyc || act == kActParamHwTypeCyc || act == kActParamBoltLenCyc);
        const bool useSnapUndo = recordUndo && (targets.size() > 1u || isHardware);
        const auto beforeSnaps = useSnapUndo ? captureAttrSnaps(scene, targets) : std::vector<AttrEntitySnap>{};
        const bool perItemUndo = recordUndo && !useSnapUndo;

        for (EntityId tgt : targets) {
            if (!scene.isAlive(tgt)) continue;
            if (act == kActLightKindCycle) {
                if (const auto* lp = scene.lightParams(tgt)) {
                    LightParams next = *lp;
                    next.kind = (idx != 0) ? LightKind::Point : LightKind::Directional;
                    scene.setLightParams(tgt, next, perItemUndo);
                }
            } else if (act == kActClnSurfDistCyc) {
                if (const auto* cp = scene.clonerParams(tgt)) {
                    ClonerParams next = *cp;
                    next.surfaceDistribution = static_cast<u8>(std::clamp(idx, 0, 3));
                    scene.setClonerParams(tgt, next, perItemUndo);
                }
            } else if (isHardware) {
                if (const auto* pd = scene.paramSolidDesc(tgt)) {
                    const u32 sl = scene.toDense(tgt);
                    const std::string oldAuto = parametric::hardwareAutoName(*pd);
                    const bool wasAuto = (!oldAuto.empty() && scene.names()[sl] == oldAuto);
                    parametric::ParamSolidDesc next = *pd;
                    if (act == kActParamHwTypeCyc) {
                        const auto types = parametric::hardwareTypesForShape(next.shape);
                        if (!types.empty()) {
                            next.hardwareType = types[static_cast<size_t>(std::clamp(idx, 0, static_cast<i32>(types.size()) - 1))];
                        }
                    } else if (act == kActParamHwSizeCyc) {
                        const auto sizes = parametric::hardwareSizesForType(next.shape, next.hardwareType);
                        if (!sizes.empty()) {
                            next.hardwareSize = sizes[static_cast<size_t>(std::clamp(idx, 0, static_cast<i32>(sizes.size()) - 1))];
                        }
                    } else if (act == kActParamBoltLenCyc && next.shape == SplineShapeType::Bolt) {
                        const auto lens = parametric::boltLengthsMmForTypeSize(next.hardwareType, next.hardwareSize);
                        if (!lens.empty()) {
                            const f64 lenMm = lens[static_cast<size_t>(std::clamp(idx, 0, static_cast<i32>(lens.size()) - 1))];
                            next.boltLength = lenMm * next.unitScale;
                            next.exactBoltLength.record(lenMm, next.boltLength);
                        }
                    }
                    parametric::clampHardwareToCatalogue(next);
                    if (wasAuto) {
                        const std::string newAuto = parametric::hardwareAutoName(next);
                        if (!newAuto.empty()) scene.setName(tgt, newAuto);
                    }
                    scene.setParamSolidDesc(tgt, next, perItemUndo);
                }
            } else if (act == kActStockCarPresetCyc) {
                static constexpr const char* kCarPresets[10] = {
                    "red", "gold", "blue", "silver", "graphite",
                    "green", "white", "violet", "beige", "black"
                };
                scene.applyStockCarColorPreset(tgt, kCarPresets[std::clamp(idx, 0, 9)], perItemUndo);
            }
        }
        if (useSnapUndo) {
            const auto afterSnaps = captureAttrSnaps(scene, targets);
            commitAttrSnapsUndo(scene, "Edit Attributes", beforeSnaps, afterSnaps);
        }
    };

    auto commitActiveTextEdit = [&]() {
        if (textEditMode_ == TextEditMode::None) return;
        auto trimWs = [](std::string s) -> std::string {
            size_t b = 0;
            while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
            size_t e = s.size();
            while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
            return s.substr(b, e - b);
        };
        if (textEditMode_ == TextEditMode::RenameEntity && textEditEntity_.isValid() && scene.isAlive(textEditEntity_)) {
            const std::string trimmed = trimWs(textEditBuffer_);
            if (!trimmed.empty() && trimmed != scene.names()[scene.toDense(textEditEntity_)]) {
                scene.setNameWithUndo(textEditEntity_, trimmed);
            }
        } else if (textEditMode_ == TextEditMode::RenameMaterial) {
            const u32 targetMat = (renameMatIdx_ < scene.materials().size()) ? renameMatIdx_ : activeMaterial_;
            const std::string trimmed = trimWs(textEditBuffer_);
            if (targetMat < scene.materials().size() && !scene.isDefaultMaterial(targetMat) &&
                !trimmed.empty() && trimmed != scene.materials()[targetMat].name) {
                scene.renameMaterialWithUndo(targetMat, trimmed);
            }
        } else if (textEditMode_ == TextEditMode::ParamSplineText && textEditEntity_.isValid() && scene.isAlive(textEditEntity_)) {
            std::vector<EntityId> targets = selectedSameTypeEntities(scene);
            if (targets.empty()) targets.push_back(textEditEntity_);
            if (targets.size() > 1u) {
                const auto beforeSnaps = captureAttrSnaps(scene, targets);
                for (EntityId tgt : targets) {
                    if (const auto* ps = scene.paramSplineDesc(tgt)) {
                        parametric::ParamSplineDesc next = *ps;
                        next.text = textEditBuffer_;
                        scene.setParamSplineDesc(tgt, next, false);
                    }
                }
                const auto afterSnaps = captureAttrSnaps(scene, targets);
                commitAttrSnapsUndo(scene, "Edit Text", beforeSnaps, afterSnaps);
            } else if (const auto* ps = scene.paramSplineDesc(textEditEntity_)) {
                if (ps->text != textEditBuffer_) {
                    parametric::ParamSplineDesc next = *ps;
                    next.text = textEditBuffer_;
                    scene.setParamSplineDesc(textEditEntity_, next, true);
                }
            }
        } else if (textEditMode_ == TextEditMode::RenameMorphPose && textEditEntity_.isValid() && scene.isAlive(textEditEntity_)) {
            const std::string trimmed = trimWs(textEditBuffer_);
            if (auto* mt = scene.morphTag(textEditEntity_); mt && renameMorphPoseIdx_ < mt->poses.size() &&
                !trimmed.empty() && trimmed != mt->poses[renameMorphPoseIdx_].name) {
                const u32 pi = renameMorphPoseIdx_;
                const std::string oldName = mt->poses[pi].name;
                const std::string tagUid  = mt->uid;
                const Guid128 g = scene.guids()[scene.toDense(textEditEntity_)];
                const auto beforeTracks = scene.animation().tracks();
                mt->renamePose(pi, trimmed);
                scene.animation().renameMorphPoseTracks(g, tagUid, oldName, trimmed);
                const auto afterTracks = scene.animation().tracks();
                scene.markCadDirty();
                HistoryEntry he{}; he.label = "Rename Morph Pose";
                HistoryCustomOp op{}; op.approxBytes = 256u + (beforeTracks.size() + afterTracks.size()) * 64u;
                op.undoFn = [s = &scene, g, pi, oldName, beforeTracks]() {
                    if (EntityId e = s->findByGuid(g); e.isValid()) {
                        if (auto* m = s->morphTag(e); m && pi < m->poses.size()) m->renamePose(pi, oldName);
                    }
                    s->animation().tracksMut() = beforeTracks;
                    s->markCadDirty();
                };
                op.redoFn = [s = &scene, g, pi, trimmed, afterTracks]() {
                    if (EntityId e = s->findByGuid(g); e.isValid()) {
                        if (auto* m = s->morphTag(e); m && pi < m->poses.size()) m->renamePose(pi, trimmed);
                    }
                    s->animation().tracksMut() = afterTracks;
                    s->markCadDirty();
                };
                he.ops.push_back(std::move(op));
                scene.commitHistory(std::move(he));
            }
        }
        textEditMode_      = TextEditMode::None;
        textEditEntity_    = EntityId::invalid();
        renameMatIdx_      = kInvalidU32;
        renameMorphPoseIdx_ = kInvalidU32;
        textEditBuffer_.clear();
        textEditCaret_     = 0;
        textEditSelectAll_ = false;
    };

    // -------------------------------------------------------------------------
    // 0. Keyboard input for inline text editing / Doc / numeric fields
    // -------------------------------------------------------------------------
    if (editingDoc_ && showDoc_) {
        handleDocKeyInput(scene, input);
    }

    if (textEditMode_ != TextEditMode::None) {
        textEditCaret_ = std::min(textEditCaret_, textEditBuffer_.size());
        const bool teCtrl = input.keyPressedCtrl || input.ctrlDown;
        const bool isMultiline = (textEditMode_ == TextEditMode::ParamSplineText);
        const size_t maxBytes  = isMultiline ? 16384u : 4096u;
        if (input.keyPressed == VK_ESCAPE) {
            textEditMode_       = TextEditMode::None;
            textEditEntity_     = EntityId::invalid();
            renameMatIdx_       = kInvalidU32;
            renameMorphPoseIdx_ = kInvalidU32;
            textEditBuffer_.clear();
            textEditCaret_      = 0;
            textEditSelectAll_  = false;
        } else if (input.keyPressed == VK_RETURN) {
            if (isMultiline && !teCtrl) {
                if (textEditSelectAll_) { textEditBuffer_.clear(); textEditCaret_ = 0; textEditSelectAll_ = false; }
                if (textEditBuffer_.size() + 1u <= maxBytes) {
                    textEditBuffer_.insert(textEditCaret_, 1, '\n');
                    ++textEditCaret_;
                }
            } else {
                commitActiveTextEdit();
            }
        } else if (teCtrl && input.keyPressed == 'A') {
            textEditSelectAll_ = true;
            textEditCaret_     = textEditBuffer_.size();
        } else if (teCtrl && input.keyPressed == 'C') {
            gpu::Win32Window::copyTextToClipboard(nullptr, textEditBuffer_);
        } else if (teCtrl && input.keyPressed == 'V') {
            std::string clip;
            if (gpu::Win32Window::readTextFromClipboard(nullptr, clip) && !clip.empty()) {
                std::string clean;
                for (u8 b : clip) {
                    if (b == '\r') continue;
                    if (b == '\n' && !isMultiline) continue;
                    if (b >= 32u || b >= 0x80u || (b == '\n' && isMultiline)) clean.push_back(static_cast<char>(b));
                }
                if (!clean.empty()) {
                    if (textEditSelectAll_) { textEditBuffer_.clear(); textEditCaret_ = 0; textEditSelectAll_ = false; }
                    if (textEditBuffer_.size() + clean.size() > maxBytes) {
                        clean.resize(maxBytes - std::min(maxBytes, textEditBuffer_.size()));
                    }
                    textEditBuffer_.insert(textEditCaret_, clean);
                    textEditCaret_ += clean.size();
                }
            }
        } else if (input.keyPressed == VK_LEFT) {
            textEditSelectAll_ = false;
            textEditCaret_ = utf8PrevChar(textEditBuffer_, textEditCaret_);
        } else if (input.keyPressed == VK_RIGHT) {
            textEditSelectAll_ = false;
            textEditCaret_ = utf8NextChar(textEditBuffer_, textEditCaret_);
        } else if (input.keyPressed == VK_HOME) {
            textEditSelectAll_ = false;
            textEditCaret_ = 0;
        } else if (input.keyPressed == VK_END) {
            textEditSelectAll_ = false;
            textEditCaret_ = textEditBuffer_.size();
        } else if (input.keyPressed == VK_BACK) {
            if (textEditSelectAll_) {
                textEditBuffer_.clear();
                textEditCaret_     = 0;
                textEditSelectAll_ = false;
            } else if (textEditCaret_ > 0) {
                const size_t prev = utf8PrevChar(textEditBuffer_, textEditCaret_);
                textEditBuffer_.erase(prev, textEditCaret_ - prev);
                textEditCaret_ = prev;
            }
        } else if (input.keyPressed == VK_DELETE) {
            if (textEditSelectAll_) {
                textEditBuffer_.clear();
                textEditCaret_     = 0;
                textEditSelectAll_ = false;
            } else if (textEditCaret_ < textEditBuffer_.size()) {
                const size_t nxt = utf8NextChar(textEditBuffer_, textEditCaret_);
                textEditBuffer_.erase(textEditCaret_, nxt - textEditCaret_);
            }
        } else if (!input.textInput.empty() && !input.ctrlDown) {
            std::string add;
            for (u8 b : input.textInput) {
                if (b >= 32u || b >= 0x80u) add.push_back(static_cast<char>(b));
            }
            if (!add.empty()) {
                if (textEditSelectAll_) { textEditBuffer_.clear(); textEditCaret_ = 0; textEditSelectAll_ = false; }
                if (textEditBuffer_.size() + add.size() <= maxBytes) {
                    textEditBuffer_.insert(textEditCaret_, add);
                    textEditCaret_ += add.size();
                }
            }
        }
    }

    if (input.focusLost) {
        commitActiveTextEdit();
        cancelActiveInteractions(scene, bus, gizmo, meshes, compSel);
    }
    if (input.leftJustPressed) {
        suppressNextNumEditClick_ = false;
    }

    // Clear focused Cloner/Instance/Target reference slot on Delete / Backspace (applies to all selected same-type in 1 Undo!)
    if (refDropFocused_ && !isEditingText() && !menuOpen_ &&
        (input.keyPressed == VK_DELETE || input.keyPressed == VK_BACK) &&
        lastRefDropOwner_.isValid() && scene.isAlive(lastRefDropOwner_)) {
        std::vector<EntityId> targets = selectedSameTypeEntities(scene);
        if (targets.empty()) targets.push_back(lastRefDropOwner_);
        const auto beforeSnaps = captureAttrSnaps(scene, targets);
        bool anyCleared = false;
        for (EntityId tgt : targets) {
            if (!scene.isAlive(tgt)) continue;
            const EntityKind ok = scene.kinds()[scene.toDense(tgt)];
            if (ok == EntityKind::Cloner) {
                if (const auto* cp = scene.clonerParams(tgt); cp && cp->targetGuid.isValid()) {
                    ClonerParams next = *cp; next.targetGuid = Guid128{};
                    scene.setClonerParams(tgt, next, false);
                    anyCleared = true;
                }
            } else if (ok == EntityKind::Instance) {
                if (const auto* ip = scene.instanceParams(tgt); ip && (ip->sourceGuid.isValid() || !ip->externalFile.empty())) {
                    InstanceParams next = *ip; next.sourceGuid = Guid128{}; next.externalFile.clear();
                    scene.setInstanceParams(tgt, next, false);
                    anyCleared = true;
                }
            } else if (ok == EntityKind::Target) {
                if (const auto* tp = scene.targetParams(tgt); tp && tp->targetGuid.isValid()) {
                    TargetParams next = *tp; next.targetGuid = Guid128{};
                    scene.setTargetParams(tgt, next, false);
                    anyCleared = true;
                }
            }
        }
        if (anyCleared) {
            const auto afterSnaps = captureAttrSnaps(scene, targets);
            commitAttrSnapsUndo(scene, "Clear Object Reference", beforeSnaps, afterSnaps);
        }
        refDropFocused_ = false;
    }

    if (editFieldId_ != kNumNone) {
        editCaret_ = std::min(editCaret_, editBuffer_.size());
        const bool numCtrl = input.keyPressedCtrl || input.ctrlDown;
        if (input.keyPressed == VK_ESCAPE) {
            revertActiveNumericField();
        } else if (input.keyPressed == VK_RETURN) {
            commitActiveNumericField(false);
        } else if (numCtrl && input.keyPressed == 'A') {
            editSelectAll_ = true;
            editCaret_     = editBuffer_.size();
        } else if (input.keyPressed == VK_LEFT) {
            editSelectAll_ = false;
            editCaret_ = utf8PrevChar(editBuffer_, editCaret_);
        } else if (input.keyPressed == VK_RIGHT) {
            editSelectAll_ = false;
            editCaret_ = utf8NextChar(editBuffer_, editCaret_);
        } else if (input.keyPressed == VK_HOME) {
            editSelectAll_ = false;
            editCaret_ = 0;
        } else if (input.keyPressed == VK_END) {
            editSelectAll_ = false;
            editCaret_ = editBuffer_.size();
        } else if (input.keyPressed == VK_UP || input.keyPressed == VK_DOWN) {
            // Arrow key nudge starts from exact underlying value when untouched (never quantized text!)
            // Applies live within the numeric session so Escape reverts cleanly & Enter/blur commits 1 Undo!
            editSelectAll_ = false;
            f64 baseVal = editStartValue_;
            if (editDirty_) {
                f64 parsed = baseVal;
                if (editor::parseFiniteExpression(editBuffer_, parsed)) baseVal = parsed;
            }
            const auto spec = numericFieldSpec(editFieldId_, scene, displayUnitScale(displayUnit_));
            const f64 mult = input.shiftDown ? 10.0 : ((input.ctrlDown || input.altDown) ? 0.1 : 1.0);
            const f64 step = numericWheelArrowStep(editFieldId_, scene, baseVal, displayUnitScale(displayUnit_)) * mult;
            f64 nextVal = clampToNumericSpec(spec, baseVal + (input.keyPressed == VK_UP ? step : -step));
            if (spec.isInt) nextVal = clampToNumericSpec(spec, std::round(nextVal));
            if (editFieldId_ >= kPosX && editFieldId_ <= kSclZ) {
                applyCoordField(scene, bus, gizmo.coordSpace(), gizmo.pivotEdit(), editFieldId_, nextVal, false, meshes, compSel);
                if (hasPendingCompCoordDelta_) hostEvent = EditorHostEvent::ApplyComponentCoordDelta;
            } else if (isMaterialField(editFieldId_)) {
                applyMaterialField(scene, bus, editFieldId_, nextVal, false);
            } else {
                const EditorHostEvent ev = applyLightOrGenField(scene, editFieldId_, nextVal, false);
                if (ev != EditorHostEvent::None) hostEvent = ev;
            }
            editStartValue_      = nextVal;
            editBuffer_          = fmtCompact(nextVal, spec.prec);
            editCaret_           = editBuffer_.size();
            editDirty_           = false;
            editFieldMixedBlank_ = false;
            editSessionMutated_  = true;
        } else if (numCtrl && input.keyPressed == 'C') {
            gpu::Win32Window::copyTextToClipboard(nullptr, editBuffer_);
        } else if (numCtrl && input.keyPressed == 'V') {
            std::string clip;
            if (gpu::Win32Window::readTextFromClipboard(nullptr, clip) && !clip.empty()) {
                std::string clean;
                for (u8 b : clip) {
                    if ((b >= 32u || b >= 0x80u) && b != '\r' && b != '\n') clean.push_back(static_cast<char>(b));
                }
                if (!clean.empty()) {
                    if (editSelectAll_) { editBuffer_.clear(); editCaret_ = 0; editSelectAll_ = false; }
                    if (editBuffer_.size() + clean.size() <= 512) {
                        editBuffer_.insert(editCaret_, clean);
                        editCaret_ += clean.size();
                        editDirty_ = true;
                    }
                }
            }
        } else if (input.keyPressed == VK_BACK) {
            if (editSelectAll_) {
                editBuffer_.clear();
                editCaret_ = 0;
                editSelectAll_ = false;
                editDirty_ = true;
            } else if (editCaret_ > 0) {
                const size_t prev = utf8PrevChar(editBuffer_, editCaret_);
                editBuffer_.erase(prev, editCaret_ - prev);
                editCaret_ = prev;
                editDirty_ = true;
            }
        } else if (input.keyPressed == VK_DELETE) {
            if (editSelectAll_) {
                editBuffer_.clear();
                editCaret_ = 0;
                editSelectAll_ = false;
                editDirty_ = true;
            } else if (editCaret_ < editBuffer_.size()) {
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
                if (editSelectAll_) { editBuffer_.clear(); editCaret_ = 0; editSelectAll_ = false; }
                if (editBuffer_.size() + add.size() <= 512) {
                    editBuffer_.insert(editCaret_, add);
                    editCaret_ += add.size();
                    editDirty_ = true;
                }
            }
        }
    }

    // Popup menu keyboard navigation (ArrowUp/Down/Home/End/Enter/Escape, HTML index.html:18909)
    if (menuOpen_ && !menuItems_.empty() && input.keyPressed != 0) {
        const i32 nItems = static_cast<i32>(menuItems_.size());
        if (input.keyPressed == VK_ESCAPE) {
            closeContextMenu();
        } else if (input.keyPressed == VK_HOME) {
            menuFocusIdx_ = 0;
        } else if (input.keyPressed == VK_END) {
            menuFocusIdx_ = nItems - 1;
        } else if (input.keyPressed == VK_DOWN) {
            menuFocusIdx_ = (menuFocusIdx_ < 0) ? 0 : ((menuFocusIdx_ + 1) % nItems);
        } else if (input.keyPressed == VK_UP) {
            menuFocusIdx_ = (menuFocusIdx_ < 0) ? (nItems - 1) : ((menuFocusIdx_ - 1 + nItems) % nItems);
        } else if (input.keyPressed == VK_RETURN && menuFocusIdx_ >= 0 && menuFocusIdx_ < nItems) {
            // Handled below via triggeredMenuIdx
        }
    }

    // Curves & Objects Browser keyboard navigation when hovered and not editing text (HTML index.html:15961, 20856)
    if (!isEditingText() && !menuOpen_ && input.keyPressed != 0) {
        const bool kCtrl = input.keyPressedCtrl || input.ctrlDown;
        if (showCurves_ && insideRect(input.mouseX, input.mouseY, lastCurvesCanvasRect_)) {
            const auto visTrks = resolveVisibleCurveTracks(scene);
            const auto& allTrks = scene.animation().tracks();
            if (kCtrl && input.keyPressed == 'A' && !visTrks.empty()) {
                curvesMultiSel_.clear();
                for (const AnimationTrack* vt : visTrks) {
                    const size_t ti = static_cast<size_t>(vt - allTrks.data());
                    if (ti < allTrks.size()) {
                        for (size_t ki = 0; ki < vt->keys.size(); ++ki) {
                            curvesMultiSel_.emplace_back(static_cast<i32>(ti), static_cast<i32>(ki));
                        }
                    }
                }
                if (!curvesMultiSel_.empty()) {
                    curvesSelTrack_ = curvesMultiSel_[0].first;
                    curvesSelKey_   = curvesMultiSel_[0].second;
                }
            } else if ((input.keyPressed == VK_DELETE || input.keyPressed == VK_BACK) &&
                       (!curvesMultiSel_.empty() || (curvesSelTrack_ >= 0 && curvesSelKey_ >= 0))) {
                auto beforeTracks = scene.animation().tracks();
                auto& mutTracks   = scene.animation().tracksMut();
                std::vector<std::pair<i32, i32>> toDel = curvesMultiSel_;
                if (toDel.empty() && curvesSelTrack_ >= 0 && curvesSelKey_ >= 0) {
                    toDel.emplace_back(curvesSelTrack_, curvesSelKey_);
                }
                std::sort(toDel.begin(), toDel.end(), [](const auto& a, const auto& b) {
                    return (a.first != b.first) ? (a.first < b.first) : (a.second > b.second);
                });
                toDel.erase(std::unique(toDel.begin(), toDel.end()), toDel.end());
                bool changed = false;
                for (const auto& [ti, ki] : toDel) {
                    if (ti >= 0 && static_cast<size_t>(ti) < mutTracks.size()) {
                        auto& tr = mutTracks[static_cast<size_t>(ti)];
                        if (ki >= 0 && static_cast<size_t>(ki) < tr.keys.size()) {
                            tr.keys.erase(tr.keys.begin() + ki);
                            tr.recomputeAutoTangents();
                            changed = true;
                        }
                    }
                }
                if (changed) {
                    scene.animation().pruneEmptyTracks();
                    const auto afterTracks = scene.animation().tracks();
                    scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
                    HistoryEntry he{}; he.label = "Delete Curve Keys";
                    HistoryCustomOp op{}; op.approxBytes = (beforeTracks.size() + afterTracks.size()) * 128u;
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
                }
                curvesMultiSel_.clear();
                curvesSelTrack_ = -1;
                curvesSelKey_   = -1;
            } else if (input.keyPressed == VK_SPACE) {
                hostEvent = EditorHostEvent::AnimTogglePlay;
            } else if (input.keyPressed == VK_LEFT || input.keyPressed == VK_RIGHT) {
                if (kCtrl) {
                    hostEvent = (input.keyPressed == VK_LEFT) ? EditorHostEvent::AnimPrevKey : EditorHostEvent::AnimNextKey;
                } else {
                    auto& tl = scene.animation().timeline();
                    if (tl.playing) scene.animation().stopPlayback();
                    tl.currentFrame = std::clamp(tl.currentFrame + (input.keyPressed == VK_LEFT ? -1.0 : 1.0), tl.startFrame, tl.endFrame);
                    if (tl.currentFrame <= tl.startFrame + 1e-6) scene.restoreAllSplinePhysicsToRest();
                    scene.animation().evaluateIntoScene(scene, tl.currentFrame);
                }
            } else if (input.keyPressed == 'F') {
                curvesFitRequested_ = true;
                curves2dPan_ = {0.0f, 0.0f}; curves2dZoom_ = 1.0f;
                curves3dYaw_ = 0.65f; curves3dPitch_ = 0.55f; curves3dDist_ = 3.1f; curves3dPan_ = {0.0f, 0.0f};
            } else if (input.keyPressed == VK_ESCAPE && curvesDragKind_ == 0u) {
                curvesMultiSel_.clear();
                curvesSelTrack_ = -1;
                curvesSelKey_   = -1;
            }
        } else if (insideRect(input.mouseX, input.mouseY, lastBrowserRect_)) {
            ensureTreeCache(scene);
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            if (totalRows > 0u) {
                const EntityId curSel = scene.selectedEntity();
                i32 curRow = -1;
                for (u32 ri = 0; ri < totalRows; ++ri) {
                    const u32 sl = flatFastPath_ ? ri : treeRows_[ri].denseSlot;
                    if (scene.entityIds()[sl] == curSel) { curRow = static_cast<i32>(ri); break; }
                }
                auto selectRowAt = [&](u32 ri) {
                    const u32 sl = flatFastPath_ ? ri : treeRows_[ri].denseSlot;
                    scene.selectSingle(scene.entityIds()[sl]);
                    browserAnchorRow_ = ri;
                    scrollToSelected(scene);
                };
                if (input.keyPressed == VK_UP) {
                    selectRowAt(curRow > 0 ? static_cast<u32>(curRow - 1) : 0u);
                } else if (input.keyPressed == VK_DOWN) {
                    const u32 nxt = (curRow >= 0 && static_cast<u32>(curRow + 1) < totalRows) ? static_cast<u32>(curRow + 1) : (totalRows - 1u);
                    selectRowAt(nxt);
                } else if (input.keyPressed == VK_HOME) {
                    selectRowAt(0u);
                } else if (input.keyPressed == VK_END) {
                    selectRowAt(totalRows - 1u);
                } else if (input.keyPressed == VK_LEFT && curRow >= 0 && !flatFastPath_) {
                    const auto& row = treeRows_[static_cast<u32>(curRow)];
                    const EntityId eid = scene.entityIds()[row.denseSlot];
                    if (row.hasChildren && row.expanded) {
                        collapsedEntityRaw_.insert(eid.raw);
                        treeDirty_ = true;
                    } else if (const EntityId p = scene.parentOf(eid); p.isValid() && scene.isAlive(p)) {
                        scene.selectSingle(p);
                        scrollToSelected(scene);
                    }
                } else if (input.keyPressed == VK_RIGHT && curRow >= 0 && !flatFastPath_) {
                    const auto& row = treeRows_[static_cast<u32>(curRow)];
                    const EntityId eid = scene.entityIds()[row.denseSlot];
                    if (row.hasChildren && !row.expanded) {
                        collapsedEntityRaw_.erase(eid.raw);
                        treeDirty_ = true;
                    } else if (const auto kids = scene.childrenOf(eid); !kids.empty()) {
                        scene.selectSingle(kids[0]);
                        scrollToSelected(scene);
                    }
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // 1. Continuous drag states (Dividers, Scrubbing, HSL bars, Tree paint, DnD)
    // -------------------------------------------------------------------------
    if (treeResizing_) {
        if (input.keyPressed == VK_ESCAPE) {
            preferredTreeHeightDip_ = treeResizeStartPref_;
            treeHeightDip_          = std::clamp(treeResizeStartH_, minTreeDip, maxTreeDip);
            treeResizing_           = false;
            treeResizeMoved_        = false;
        } else if (input.leftDown) {
            const f32 deltaDip = (input.mouseY - treeResizeStartY_) / sc;
            if (std::abs(deltaDip) > 0.5f) treeResizeMoved_ = true;
            if (treeResizeMoved_) {
                treeHeightDip_          = std::clamp(treeResizeStartH_ + deltaDip, minTreeDip, maxTreeDip);
                preferredTreeHeightDip_ = treeHeightDip_;
            }
        } else {
            if (treeResizeMoved_) treeHeightPrefsDirty_ = true;
            treeResizing_    = false;
            treeResizeMoved_ = false;
        }
    }
    if (panelPanning_) {
        if (input.middleDown && input.keyPressed != VK_ESCAPE) {
            const f32 speed = (activeTab_ == PanelTab::Materials) ? 2.0f : 1.0f;
            const f32 maxSc = (activeTab_ == PanelTab::Materials) ? lastMatListMaxScrollDip_
                            : (activeTab_ == PanelTab::Textures)  ? lastTexGridMaxScrollDip_
                                                                  : lastPanelMaxScrollDip_;
            const f32 nextScroll = std::clamp(panelPanStartScroll_ - ((input.mouseY - panelPanStartY_) / sc) * speed, 0.0f, maxSc);
            if (activeTab_ == PanelTab::Materials)      matListScrollDip_ = nextScroll;
            else if (activeTab_ == PanelTab::Textures)  texGridScrollDip_ = nextScroll;
            else                                        panelScrollDip_   = nextScroll;
        } else {
            panelPanning_ = false;
        }
    }
    if (browserPanning_) {
        if (input.middleDown && input.keyPressed != VK_ESCAPE) {
            ensureTreeCache(scene);
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const f64 maxScroll = std::max(0.0, static_cast<f64>(totalRows) - static_cast<f64>(browserVisibleRows_));
            const f64 deltaRows = -static_cast<f64>((input.mouseY - browserPanStartY_) / (17.0f * sc));
            browserScrollRows_ = std::clamp(browserPanStartScroll_ + deltaRows, 0.0, maxScroll);
        } else {
            browserPanning_ = false;
        }
    }
    if (curvesResizing_) {
        if (input.keyPressed == VK_ESCAPE) {
            preferredCurvesHeightDip_ = curvesResizeStartPref_;
            curvesHeightDip_          = curvesResizeStartH_;
            curvesResizing_           = false;
            curvesResizeMoved_        = false;
        } else if (input.leftDown) {
            const f32 deltaDip = -(input.mouseY - curvesResizeStartY_) / sc;
            if (std::abs(deltaDip) > 0.5f) curvesResizeMoved_ = true;
            if (curvesResizeMoved_) {
                curvesHeightDip_          = std::clamp(curvesResizeStartH_ + deltaDip,
                                                       17.0f, std::max(17.0f, (H / sc) - 90.0f));
                preferredCurvesHeightDip_ = curvesHeightDip_;
            }
        } else {
            if (curvesResizeMoved_) curvesHeightPrefsDirty_ = true;
            curvesResizing_    = false;
            curvesResizeMoved_ = false;
        }
    }

    // Promote click inside a numeric input body to continuous scrub when dragged vertically (HTML index.html:18705)
    if (pendingNumScrubField_ != kNumNone) {
        if (!input.leftDown) {
            pendingNumScrubField_ = kNumNone;
        } else {
            const f32 dx = input.mouseX - pendingNumScrubStartX_;
            const f32 dy = input.mouseY - pendingNumScrubStartY_;
            if (std::abs(dy) >= 4.0f * sc && std::abs(dy) >= std::abs(dx) * 0.35f) {
                const u32 promoteFid = pendingNumScrubField_;
                pendingNumScrubField_ = kNumNone;
                if (editFieldId_ != kNumNone) commitActiveNumericField(false);
                startNumericScrub(promoteFid);
                scrubPrevMouseX_          = pendingNumScrubStartX_;
                scrubPrevMouseY_          = pendingNumScrubStartY_;
                suppressNextNumEditClick_ = true;
            }
        }
    }

    // Continuous numeric scrub (horizontal/diagonal with 6-DIP logarithmic notches + Escape rollback + 1 Undo!)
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
                } else if (isCoordScrub && scrubIsUvProj_) {
                    uvProjDirty_      = true;
                    uvProjRecordUndo_ = false;
                    uvProjBeforeHad_  = scrubBeforeUvProjHad_;
                    uvProjBeforeMat_  = scrubBeforeUvProj_;
                    uvProjAfterMat_   = scrubBeforeUvProj_;
                    hostEvent         = EditorHostEvent::UvProjectionEdited;
                } else if (isCoordScrub && scrubIsCompCoord_) {
                    hasPendingCompCoordDelta_ = true;
                    pendingCompDelta_         = Mat4d::identity();
                    pendingCompUseStretch_    = false;
                    pendingCompRecordUndo_    = false;
                    pendingCompIsRevert_      = true;
                    pendingCompIsLive_        = false;
                    hostEvent                 = EditorHostEvent::ApplyComponentCoordDelta;
                } else if (isCoordScrub && !scrubBeforeRoots_.empty()) {
                    for (const auto& rs : scrubBeforeRoots_) {
                        if (!scene.isAlive(rs.id)) continue;
                        if (scrubAffectsPivot_) scene.setLocalPivot(rs.id, rs.beforePivot);
                        else                    scene.setLocalTransform(rs.id, rs.beforeLocal);
                    }
                } else if (isCoordScrub && scrubEntity_.isValid() && scene.isAlive(scrubEntity_)) {
                    if (scrubAffectsPivot_) bus.dispatch("transform.setPivot", {{"entity", scrubEntity_}, {"pivot", scrubBeforePivot_}, {"recordUndo", false}});
                    else                    bus.dispatch("transform.setLocal", {{"entity", scrubEntity_}, {"matrix", scrubBeforeLocal_}, {"recordUndo", false}});
                } else if (!scrubBeforeAttr_.empty()) {
                    restoreAttrSnaps(scene, scrubBeforeAttr_);
                } else if (scrubFieldId_ == kMeshCreaseDeg) {
                    pendingCreaseDeg_        = -1.0f;
                    pendingCreaseRecordUndo_ = false;
                    pendingCreaseBeforeDeg_  = -1.0f;
                    hostEvent                = EditorHostEvent::ApplyMeshCreaseAngle;
                } else {
                    const EditorHostEvent ev = applyLightOrGenField(scene, scrubFieldId_, scrubStartValue_, false);
                    if (ev != EditorHostEvent::None) hostEvent = ev;
                }
            }
            scrubFieldId_             = kNumNone;
            scrubMutated_             = false;
            scrubIsCompCoord_         = false;
            scrubAccumDip_            = 0.0;
            scrubBeforeAttr_.clear();
            suppressNextNumEditClick_ = false;
        } else if (input.leftDown) {
            f32 rawDx = input.mouseDeltaX;
            f32 rawDy = input.mouseDeltaY;
            if (std::abs(rawDx) + std::abs(rawDy) < 1e-6f) {
                rawDx = input.mouseX - scrubPrevMouseX_;
                rawDy = input.mouseY - scrubPrevMouseY_;
            }
            scrubPrevMouseX_ = input.mouseX;
            scrubPrevMouseY_ = input.mouseY;

            const auto spec = numericFieldSpec(scrubFieldId_, scene, displayUnitScale(displayUnit_));
            const f64 accumGain = static_cast<f64>(rawDx - rawDy) / static_cast<f64>(sc);
            scrubAccumDip_ += spec.diagonal ? (accumGain * 0.7071067811865475) : accumGain;
            const i32 q = static_cast<i32>(std::trunc(scrubAccumDip_ / 6.0));
            if (q != 0) {
                scrubAccumDip_ -= static_cast<f64>(q) * 6.0;
                const f64 sign = (q > 0) ? 1.0 : -1.0;
                f64 curVal = scrubLastValue_;
                for (i32 stepIdx = 0; stepIdx < std::abs(q); ++stepIdx) {
                    const f64 step = (spec.diagonal || std::abs(curVal) < 1e-12)
                                         ? scrubCrossingStep_
                                         : stepForNumericSpec(spec, curVal);
                    scrubCrossingStep_ = step;
                    f64 next = clampToNumericSpec(spec, curVal + sign * step);
                    if (spec.isInt) next = clampToNumericSpec(spec, std::round(next));
                    curVal = next;
                }
                scrubLastValue_ = curVal;
                if (isCoordScrub) {
                    applyCoordField(scene, bus, gizmo.coordSpace(), gizmo.pivotEdit(), scrubFieldId_, curVal, false, meshes, compSel);
                    if (uvProjDirty_) hostEvent = EditorHostEvent::UvProjectionEdited;
                    else if (hasPendingCompCoordDelta_) hostEvent = EditorHostEvent::ApplyComponentCoordDelta;
                } else if (isMatScrub) {
                    applyMaterialField(scene, bus, scrubFieldId_, curVal, false);
                } else {
                    const EditorHostEvent ev = applyLightOrGenField(scene, scrubFieldId_, curVal, false);
                    if (ev != EditorHostEvent::None) hostEvent = ev;
                }
                scrubMutated_ = true;
                if (editFieldId_ == scrubFieldId_) {
                    editStartValue_      = curVal;
                    editBuffer_          = fmtCompact(curVal, spec.prec);
                    editCaret_           = editBuffer_.size();
                    editDirty_           = false;
                    editSelectAll_       = false;
                    editFieldMixedBlank_ = false;
                }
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
                } else if (isCoordScrub && scrubIsUvProj_) {
                    uvProjDirty_      = true;
                    uvProjRecordUndo_ = true;
                    uvProjBeforeHad_  = scrubBeforeUvProjHad_;
                    uvProjBeforeMat_  = scrubBeforeUvProj_;
                    hostEvent         = EditorHostEvent::UvProjectionEdited;
                } else if (isCoordScrub && scrubIsCompCoord_) {
                    hasPendingCompCoordDelta_ = true;
                    pendingCompDelta_         = Mat4d::identity();
                    pendingCompUseStretch_    = false;
                    pendingCompRecordUndo_    = true;
                    pendingCompIsRevert_      = false;
                    pendingCompIsLive_        = false;
                    hostEvent                 = EditorHostEvent::ApplyComponentCoordDelta;
                } else if (isCoordScrub && !scrubBeforeRoots_.empty()) {
                    TransformDeltaEntry entry{};
                    for (const auto& rs : scrubBeforeRoots_) {
                        if (!scene.isAlive(rs.id)) continue;
                        const u32 slot = scene.toDense(rs.id);
                        TransformDeltaEntry::Item item{};
                        item.id           = rs.id;
                        item.guid         = scene.guids()[slot];
                        item.affectsPivot = scrubAffectsPivot_;
                        item.beforeLocal  = rs.beforeLocal;
                        item.afterLocal   = scene.localTransforms()[slot];
                        item.beforePivot  = rs.beforePivot;
                        item.afterPivot   = scene.localPivots()[slot];
                        entry.items.push_back(item);
                    }
                    if (!entry.items.empty()) scene.commitTransformDelta(std::move(entry));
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
                } else if (!scrubBeforeAttr_.empty()) {
                    std::vector<EntityId> ids;
                    ids.reserve(scrubBeforeAttr_.size());
                    for (const auto& s : scrubBeforeAttr_) ids.push_back(s.id);
                    const auto afterSnaps = captureAttrSnaps(scene, ids);
                    commitAttrSnapsUndo(scene, "Edit Attributes", scrubBeforeAttr_, afterSnaps);
                } else if (std::abs(scrubLastValue_ - scrubStartValue_) > 1e-9) {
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
            scrubFieldId_     = kNumNone;
            scrubMutated_     = false;
            scrubIsCompCoord_ = false;
            scrubAccumDip_    = 0.0;
            scrubBeforeAttr_.clear();
        }
    }

    // Continuous diagonal enum/cycle scrub (HTML bindChoiceScrub parity: 6-DIP notches, Escape revert, 1 Undo!)
    if (enumScrubAct_ != 0u) {
        i32 cnt = 0, curI = 0;
        enumCountAndCurrent(enumScrubAct_, enumScrubEntity_, cnt, curI);
        if (input.keyPressed == VK_ESCAPE) {
            if (enumScrubMutated_) {
                if (!enumScrubBeforeAttr_.empty()) restoreAttrSnaps(scene, enumScrubBeforeAttr_);
                else applyEnumIndex(enumScrubAct_, enumScrubEntity_, enumScrubStartIdx_, false);
            }
            enumScrubAct_          = 0u;
            enumScrubMutated_      = false;
            enumScrubAccumDip_     = 0.0;
            enumScrubBeforeAttr_.clear();
            suppressNextEnumClick_ = false;
        } else if (input.leftDown && cnt > 0) {
            f32 rawDx = input.mouseDeltaX;
            f32 rawDy = input.mouseDeltaY;
            if (std::abs(rawDx) + std::abs(rawDy) < 1e-6f) {
                rawDx = input.mouseX - enumScrubPrevX_;
                rawDy = input.mouseY - enumScrubPrevY_;
            }
            enumScrubPrevX_ = input.mouseX;
            enumScrubPrevY_ = input.mouseY;
            enumScrubAccumDip_ += static_cast<f64>(rawDx - rawDy) / static_cast<f64>(sc);
            const i32 slot = static_cast<i32>(std::trunc(enumScrubAccumDip_ / 6.0));
            if (slot != enumScrubSlot_) {
                enumScrubSlot_ = slot;
                const i32 targetIdx = std::clamp(enumScrubStartIdx_ + slot, 0, cnt - 1);
                if (targetIdx != curI) {
                    applyEnumIndex(enumScrubAct_, enumScrubEntity_, targetIdx, false);
                    enumScrubMutated_ = true;
                }
                suppressNextEnumClick_ = true;
            }
        } else {
            if (enumScrubMutated_ && cnt > 0) {
                const i32 finalIdx = std::clamp(enumScrubStartIdx_ + enumScrubSlot_, 0, cnt - 1);
                if (!enumScrubBeforeAttr_.empty()) {
                    std::vector<EntityId> ids;
                    ids.reserve(enumScrubBeforeAttr_.size());
                    for (const auto& s : enumScrubBeforeAttr_) ids.push_back(s.id);
                    const auto afterSnaps = captureAttrSnaps(scene, ids);
                    commitAttrSnapsUndo(scene, "Edit Attributes", enumScrubBeforeAttr_, afterSnaps);
                } else if (finalIdx != enumScrubStartIdx_) {
                    applyEnumIndex(enumScrubAct_, enumScrubEntity_, enumScrubStartIdx_, false);
                    applyEnumIndex(enumScrubAct_, enumScrubEntity_, finalIdx, true);
                }
            }
            enumScrubAct_      = 0u;
            enumScrubMutated_  = false;
            enumScrubAccumDip_ = 0.0;
            enumScrubBeforeAttr_.clear();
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
            camBtnPressed_        = false;
            camBtnDragged_        = true;
            menuDragReleaseArmed_ = true;
            menuPressOriginAct_   = kActCamBtn;
            PopupMenuItem tgt{};
            tgt.label     = "Target";
            tgt.hostEvent = EditorHostEvent::CreateTarget;
            tgt.iconOnly  = true;
            tgt.icon      = IconId::Target;
            openMenu(lastCamBtnRect_.x, lastCamBtnRect_.w, "camera-tools", {tgt});
        }
    }

    // Tree Show/Enable drag painting (live preview during drag, Escape reverts all with 0 Undo, release commits 1 batch Undo!)
    if (treePainting_) {
        if (input.keyPressed == VK_ESCAPE) {
            for (const auto& [eid, origVal] : treePaintOriginals_) {
                if (!scene.isAlive(eid)) continue;
                if (treePaintIsEnable_) scene.setEnabled(eid, origVal);
                else                    scene.setVisible(eid, origVal);
            }
            treePainting_ = false;
            treePaintSeen_.clear();
            treePaintOriginals_.clear();
        } else if (!input.leftDown) {
            std::vector<std::pair<EntityId, bool>> paintedChanges;
            paintedChanges.reserve(treePaintOriginals_.size());
            for (const auto& [eid, origVal] : treePaintOriginals_) {
                if (!scene.isAlive(eid)) continue;
                if (treePaintIsEnable_) scene.setEnabled(eid, origVal);
                else                    scene.setVisible(eid, origVal);
                paintedChanges.emplace_back(eid, treePaintVal_);
            }
            if (!paintedChanges.empty()) {
                if (treePaintIsEnable_) scene.setEnabledBatchWithUndo(paintedChanges);
                else                    scene.setVisibleBatchWithUndo(paintedChanges);
            }
            treePainting_ = false;
            treePaintSeen_.clear();
            treePaintOriginals_.clear();
        } else {
            const f32 colX0 = treePaintIsEnable_ ? lastEnColX0_ : lastVisColX0_;
            const f32 colX1 = treePaintIsEnable_ ? lastEnColX1_ : lastVisColX1_;
            const bool inCol = (colX1 <= colX0) || (input.mouseX >= colX0 && input.mouseX <= colX1);
            if (inCol) {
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
                                    if (canEntityDisable(scene.kinds()[slot])) {
                                        const bool orig = (scene.flags()[slot] & kEntityEnabled) != 0;
                                        treePaintOriginals_.emplace_back(eid, orig);
                                        scene.setEnabled(eid, treePaintVal_);
                                    }
                                } else {
                                    const bool orig = (scene.flags()[slot] & kEntityVisible) != 0;
                                    treePaintOriginals_.emplace_back(eid, orig);
                                    scene.setVisible(eid, treePaintVal_);
                                }
                            }
                        }
                        break;
                    }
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

    if (multiPane && multiPane->paneCount > 0u) {
        const u32 pc = std::min<u32>(multiPane->paneCount, 4u);
        for (u32 pi = 0u; pi < pc; ++pi) {
            const Vec4f pClip = (multiPane->paneClips[pi].z > multiPane->paneClips[pi].x) ? multiPane->paneClips[pi] : vpRect;
            if (!multiPane->paneOverlays[pi].empty()) emitDrawList(uiRenderer, multiPane->paneOverlays[pi], pClip);
        }
        if (!state.boundsFlashOverlay.empty()) emitDrawList(uiRenderer, state.boundsFlashOverlay, vpRect);
        for (u32 pi = 0u; pi < pc; ++pi) {
            const Vec4f pClip = (multiPane->paneClips[pi].z > multiPane->paneClips[pi].x) ? multiPane->paneClips[pi] : vpRect;
            if (!multiPane->paneGizmos[pi].empty()) emitDrawList(uiRenderer, multiPane->paneGizmos[pi], pClip);
        }
    } else {
        const Vec4f activeClip = (state.activePaneClipPx.z > state.activePaneClipPx.x) ? state.activePaneClipPx : vpRect;
        if (!componentOverlay.empty())         emitDrawList(uiRenderer, componentOverlay, activeClip);
        if (!state.boundsFlashOverlay.empty()) emitDrawList(uiRenderer, state.boundsFlashOverlay, vpRect);
        if (!gizmoDrawList.empty())            emitDrawList(uiRenderer, gizmoDrawList, activeClip);
    }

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
        uiRenderer.pushRect(mr, vpRect, 0, 0.0f, packRgba8(0x63, 0x94, 0xFF, 255), 1.0f);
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
            ob.iconTint            = packRgba8(0x77, 0x77, 0x77, 255);
            ob.hoverIconTint       = packRgba8(0xAA, 0xAA, 0xAA, 255);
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
        uiRenderer.pushText(activeNotice, 8.0f * sc, 8.0f * sc, vpRect, FontKind::Mono, 14.0f * sc, palette::kTextEdit);
    }
    if (state.shaderPrecompileActive) {
        const f32 sy = activeNotice.empty() ? (8.0f * sc) : (28.0f * sc);
        uiRenderer.pushText("Shaders " + std::to_string(std::min(state.shaderPrecompilePct, 100u)) + "%",
                            8.0f * sc, sy, vpRect, FontKind::Mono, 14.0f * sc, palette::kTextDim);
    }

    // Track nodes whose post-layout rects we need for custom drawing/hit-testing
    u32 browserWrapNode     = 0;
    u32 tabstripNode        = 0;
    u32 panelsNode          = 0;
    u32 panelContentNode    = 0;
    u32 firstVisColNode     = 0;
    u32 firstEnColNode      = 0;
    u32 timelineRowNode     = 0;
    u32 hudNode             = 0;
    std::array<u32, 3> hudHeaderNodes{};
    std::array<u32, 9> hudCellNodes{};
    u32 openBtnNode         = 0;
    u32 saveBtnNode         = 0;
    u32 camBtnNode          = 0;
    u32 tabMatEditorNode    = 0;
    u32 curvesDividerNode   = 0;
    u32 curvesCanvasNode    = 0;
    u32 helpBoxNode         = 0;
    u32 docBodyNode         = 0;
    u32 matPreviewNode      = 0;
    u32 refDropNode         = 0;
    u32 activeNumEditNode   = 0;
    u32 activeTextEditNode  = 0;
    f32 activeNumEditPadDip = 3.0f;
    EntityId refDropOwner   = EntityId::invalid();
    std::array<u32, 3> hslBarNodes{0, 0, 0};
    std::array<u32, 8> matTexSlotNodes{0, 0, 0, 0, 0, 0, 0, 0};
    struct VisibleMatTag {
        u32 rowOff  = 0;
        u32 chipIdx = 0;
        u32 matId   = 0;
        u32 nid     = 0;
    };
    struct VisibleTagBox {
        u32 rowOff = 0;
        u32 nid    = 0;
    };
    std::vector<std::pair<u32, u32>> visibleRowNodes;     // (rowOffset, yogaNodeIdx)
    std::vector<std::pair<u32, u32>> visibleRowNameNodes; // (rowOffset, nameBoxNodeIdx)
    std::vector<VisibleMatTag> rowMatTagNodes;
    std::vector<VisibleTagBox> rowTagBoxNodes;
    std::vector<std::pair<u32, u32>> matCardSphereNodes; // (matIdx, yogaNodeIdx)
    std::vector<std::pair<u32, u32>> matCardBoxNodes;    // (matIdx, cardNodeIdx)
    std::vector<std::pair<u32, u32>> matCardNameNodes;   // (matIdx, nameNodeIdx)
    std::vector<std::pair<std::filesystem::path, u32>> texLibNodes; // (path, yogaNodeIdx)
    std::vector<u32> sceneTexAssetIndices;

    // -------------------------------------------------------------------------
    // Helper: emit HTML-styled .attr-row with frameless right-aligned numeric input
    // -------------------------------------------------------------------------
    auto emitAttrNumRow = [&](const char* label, u32 fieldId, f64 val, int decimals = 2, u32 labelColor = palette::kTextDim, u32 labelActionOverride = 0u) {
        bool animTracked = false, animKeyed = false;
        resolveFieldAnimState(scene, fieldId, animTracked, animKeyed);
        const u32 effLabCol = animKeyed ? palette::kAnimKeyed : (animTracked ? palette::kAnimTrack : labelColor);
        const u32 effValCol = animKeyed ? palette::kAnimKeyed : (animTracked ? palette::kAnimTrack : palette::kTextEdit);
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
            yoga.beginBox(lb, labelActionOverride != 0u ? labelActionOverride : (kActNumScrubBase + fieldId));
            yoga.addText(label, FontKind::Mono, 14.0f, effLabCol);
            yoga.endBox();

            const bool editing = (editFieldId_ == fieldId);
            const bool mixed   = !editing && isAttrFieldMixed(scene, fieldId, state);
            const bool showMultPlaceholder = (editing && editFieldMixedBlank_ && editBuffer_.empty()) || mixed;
            BoxStyle inp{};
            inp.dir         = FlexDir::Row;
            inp.align       = Align::Center;
            inp.justify     = Justify::End;
            inp.widthDip    = 70.0f;
            inp.heightDip   = 18.0f;
            inp.padX        = 3.0f;
            inp.radiusDip   = 4.0f;
            inp.bgColor     = editing ? packRgba8(0x11, 0x11, 0x11, 255) : 0;
            inp.hoverBgColor = 0;
            inp.borderColor = editing ? palette::kMatCardSel : 0;
            inp.borderWidth = editing ? 1.0f : 0.0f;
            inp.interactive = true;
            inp.blocksViewportInput = true;
            const u32 nId = yoga.beginBox(inp, kActNumEditBase + fieldId);
            if (editing) activeNumEditNode = nId;
            if (showMultPlaceholder) {
                yoga.addText("multiple", FontKind::Mono, 14.0f, palette::kTextDim);
            } else {
                yoga.addText(editing ? editBuffer_ : fmtCompact(val, decimals),
                             FontKind::Mono, 14.0f,
                             editing ? packRgba8(255, 255, 255, 255) : effValCol);
            }
            yoga.endBox();
        }
        yoga.endBox();
    };

    auto emitTripleNumRow = [&](const char* label, u32 f0, f64 v0, u32 f1, f64 v1, u32 f2, f64 v2, int dec = 1) {
        const u32 fids[3] = {f0, f1, f2};
        const f64 vals[3] = {v0, v1, v2};
        bool anyTracked = false, anyKeyed = false;
        bool trFlags[3]{}, kyFlags[3]{};
        for (int i = 0; i < 3; ++i) {
            resolveFieldAnimState(scene, fids[i], trFlags[i], kyFlags[i]);
            anyTracked = anyTracked || trFlags[i];
            anyKeyed   = anyKeyed || kyFlags[i];
        }
        BoxStyle row{};
        row.dir        = FlexDir::Row;
        row.align      = Align::Center;
        row.justify    = Justify::SpaceBetween;
        row.heightDip  = 20.0f;
        row.flexShrink = 0.0f;
        yoga.beginBox(row);
        {
            BoxStyle lb{};
            lb.dir         = FlexDir::Row;
            lb.align       = Align::Center;
            lb.heightDip   = 20.0f;
            lb.interactive = true;
            lb.blocksViewportInput = true;
            yoga.beginBox(lb, kActNumScrubBase + f0);
            yoga.addText(label, FontKind::Mono, 14.0f, anyKeyed ? palette::kAnimKeyed : (anyTracked ? palette::kAnimTrack : palette::kTextDim));
            yoga.endBox();
        }
        BoxStyle ctrls{};
        ctrls.dir   = FlexDir::Row;
        ctrls.align = Align::Center;
        ctrls.gap   = 2.0f;
        yoga.beginBox(ctrls);
        for (int i = 0; i < 3; ++i) {
            const bool ed    = (editFieldId_ == fids[i]);
            const bool mixed = !ed && isAttrFieldMixed(scene, fids[i], state);
            const bool showMult = (ed && editFieldMixedBlank_ && editBuffer_.empty()) || mixed;
            const u32 vCol = kyFlags[i] ? palette::kAnimKeyed : (trFlags[i] ? palette::kAnimTrack : palette::kTextEdit);
            BoxStyle inp{};
            inp.dir         = FlexDir::Row;
            inp.align       = Align::Center;
            inp.justify     = Justify::End;
            inp.widthDip    = 50.0f;
            inp.heightDip   = 18.0f;
            inp.padX        = 3.0f;
            inp.radiusDip   = 4.0f;
            inp.bgColor     = ed ? packRgba8(0x11, 0x11, 0x11, 255) : 0;
            inp.hoverBgColor = 0;
            inp.borderColor = ed ? palette::kMatCardSel : 0;
            inp.borderWidth = ed ? 1.0f : 0.0f;
            inp.interactive = true;
            inp.blocksViewportInput = true;
            const u32 nId = yoga.beginBox(inp, kActNumEditBase + fids[i]);
            if (ed) activeNumEditNode = nId;
            if (showMult) {
                yoga.addText("multiple", FontKind::Mono, 14.0f, palette::kTextDim);
            } else {
                yoga.addText(ed ? editBuffer_ : fmtCompact(vals[i], dec), FontKind::Mono, 14.0f,
                             ed ? packRgba8(255, 255, 255, 255) : vCol);
            }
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
            openBtnNode = yoga.addIconButton(IconId::Open,     kActFileOpenMenu, false, 32, 32, 6);
            saveBtnNode = yoga.addIconButton(IconId::Save,     kActFileSaveMenu, false, 32, 32, 6);
            yoga.addIconButton(IconId::Download, kActBaseHost + static_cast<u32>(EditorHostEvent::ExportScene), false, 32, 32, 6);
            yoga.addIconButton(IconId::Share,    kActBaseHost + static_cast<u32>(EditorHostEvent::ShareScene), false, 32, 32, 6);
            yoga.addIconButton(IconId::Control,  kActToggleControl, state.sceneControlWindowOpen, 32, 32, 6);
            // #btnDocs ("Doc" text button, 32x32)
            {
                const bool docOn = state.docWindowOpen || showDoc_;
                BoxStyle db{};
                db.dir         = FlexDir::Row;
                db.align       = Align::Center;
                db.justify     = Justify::Center;
                db.widthDip    = 32.0f;
                db.heightDip   = 32.0f;
                db.radiusDip   = 6.0f;
                db.flexShrink  = 0.0f;
                db.bgColor     = docOn ? palette::kBgActiveBtn : 0;
                db.hoverBgColor = docOn ? palette::kBgActiveBtn : palette::kBgHover;
                db.borderColor = docOn ? palette::kBorderActive : 0;
                db.borderWidth = docOn ? 1.0f : 0.0f;
                db.interactive = true;
                db.blocksViewportInput = true;
                yoga.beginBox(db, kActToggleDoc);
                yoga.addText("Doc", FontKind::Mono, 14.0f, palette::kTextEdit);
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
            u32 assetDropRowOff = kInvalidU32;
            if (assetDragging_ && insideRect(input.mouseX, input.mouseY, lastBrowserRect_)) {
                for (const auto& [off, rr] : lastVisibleRowRects_) {
                    if (insideRect(input.mouseX, input.mouseY, rr)) { assetDropRowOff = off; break; }
                }
            }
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
                const bool isChildDrop = (browserDragging_ && browserDropRowOff_ == r && browserDropZone_ == 0);
                const bool isMatDrop   = (assetDragging_ && assetDropRowOff == r);

                BoxStyle rs{};
                rs.dir                 = FlexDir::Row;
                rs.align               = Align::Center;
                rs.heightDip           = kRowHDip;
                rs.flexShrink          = 0.0f;
                rs.bgColor             = isMatDrop ? palette::kBgRowSel
                                                   : (isChildDrop ? palette::kBgDropChild : (isSel ? palette::kBgRowSel : 0));
                rs.hoverBgColor        = isSel ? palette::kBgRowSel : palette::kBgRowHover;
                rs.borderColor         = isMatDrop ? packRgba8(0x65, 0x7E, 0x9D, 255) : 0;
                rs.borderWidth         = isMatDrop ? 1.0f : 0.0f;
                rs.interactive         = true;
                rs.blocksViewportInput = true;
                const u32 rNode = yoga.beginBox(rs, kActRowSelectBase + r);
                visibleRowNodes.emplace_back(r, rNode);

                // Indent
                const u16 clampedIndent = std::min<u16>(indent, 8u);
                if (clampedIndent > 0) {
                    BoxStyle ind{};
                    ind.widthDip   = static_cast<f32>(clampedIndent) * 14.0f;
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

                // Gather tags for layout width calculation (HTML frameBrowserRowLayout parity!)
                const bool renaming = (textEditMode_ == TextEditMode::RenameEntity && textEditEntity_ == eid);
                std::string dispName = renaming ? withCaretMarker(textEditBuffer_, textEditCaret_) : names[slot];
                if (!renaming && dispName.empty()) dispName = "Object_" + std::to_string(slot);

                std::vector<u32> matChipIds;
                const u32 matSz = static_cast<u32>(scene.materials().size());
                const u32 baseMatId = matIds[slot];
                if (baseMatId != kInvalidU32 && baseMatId < matSz) matChipIds.push_back(baseMatId);
                if (const auto* fts = scene.materialTags(eid)) {
                    for (const auto& tg : *fts) {
                        if (tg.materialId < matSz) matChipIds.push_back(tg.materialId);
                    }
                } else if (mIdxs[slot] < meshes.size()) {
                    for (u32 pm : meshes[mIdxs[slot]].materialPalette) {
                        if (pm < matSz && std::find(matChipIds.begin(), matChipIds.end(), pm) == matChipIds.end()) {
                            matChipIds.push_back(pm);
                        }
                    }
                }
                if (matChipIds.size() > 16u) matChipIds.resize(16u);
                const bool hasUvTag     = (mIdxs[slot] < meshes.size() && meshes[mIdxs[slot]].hasAuthoredUv && !meshes[mIdxs[slot]].uvs.empty());
                const bool hasMorph     = (scene.morphTag(eid) != nullptr);
                const bool hasCurv      = (scene.curvatureTag(eid) != nullptr);
                const bool hasPhys      = (scene.physicsTag(eid) != nullptr);
                const bool hasQuadPatch = (scene.quadPatchTag(eid) != nullptr);
                const u32 totalTags = static_cast<u32>(matChipIds.size()) +
                                      (hasUvTag ? 1u : 0u) + (hasMorph ? 1u : 0u) +
                                      (hasCurv ? 1u : 0u) + (hasPhys ? 1u : 0u) + (hasQuadPatch ? 1u : 0u);

                const f32 spaceDip  = std::max(0.0f, kSidebarWidthDip - static_cast<f32>(clampedIndent) * 14.0f - 48.0f);
                const f32 nameNeed  = uiRenderer.textAtlas().measureUtf8(dispName, FontKind::Mono, 14.0f * sc).x / sc + 4.0f;
                const f32 tagNeed   = static_cast<f32>(totalTags) * 17.0f;
                const f32 tagWidth  = std::max(0.0f, std::min(tagNeed, spaceDip - std::min(nameNeed, std::max(56.0f, spaceDip * 0.4f))));
                const f32 nameWidth = std::max(0.0f, spaceDip - tagWidth);

                // Name box (.ob-namebox: exact HTML nameWidth, clipped!)
                {
                    BoxStyle nb{};
                    nb.dir          = FlexDir::Row;
                    nb.align        = Align::Center;
                    nb.widthDip     = renaming ? std::max(nameWidth, 48.0f) : nameWidth;
                    nb.flexShrink   = 0.0f;
                    nb.heightDip    = kRowHDip;
                    nb.padX         = 2.0f;
                    nb.clipChildren = true;
                    nb.bgColor      = renaming ? packRgba8(0x11, 0x11, 0x11, 255) : 0;
                    const u32 nbNode = yoga.beginBox(nb);
                    visibleRowNameNodes.emplace_back(r, nbNode);
                    if (renaming) activeTextEditNode = nbNode;
                    const u32 nameCol = renaming ? packRgba8(255, 255, 255, 255) : entityPaletteColor(scene, slot);
                    yoga.addText(std::move(dispName), FontKind::Mono, 14.0f, nameCol);
                    yoga.endBox();
                }

                // .ob-spacer
                {
                    BoxStyle sp{}; sp.flexGrow = 1.0f; sp.minWidthDip = 0.0f;
                    yoga.beginBox(sp); yoga.endBox();
                }

                // Right-aligned Tag Chips (.ob-tagbox: 16x16 each, margin-left 1px, #aaa inset hover, #fff selected)
                {
                    BoxStyle tbWrap{};
                    tbWrap.dir          = FlexDir::Row;
                    tbWrap.align        = Align::Center;
                    tbWrap.justify      = Justify::End;
                    tbWrap.widthDip     = tagWidth;
                    tbWrap.heightDip    = kRowHDip;
                    tbWrap.clipChildren = true;
                    tbWrap.flexShrink   = 0.0f;
                    const u32 tbNode = yoga.beginBox(tbWrap);
                    if (!matChipIds.empty()) rowTagBoxNodes.push_back({r, tbNode});

                    for (u32 ci = 0; ci < static_cast<u32>(matChipIds.size()); ++ci) {
                        const bool tSel = (selectedTagKind_ == SelectedTagKind::Material &&
                                           selectedTagOwner_ == eid &&
                                           selectedTagChipIdx_ == ci);
                        BoxStyle tg{};
                        tg.widthDip         = 16.0f;
                        tg.heightDip        = 16.0f;
                        tg.marginLeft       = 1.0f;
                        tg.flexShrink       = 0.0f;
                        tg.radiusDip        = 8.0f;
                        tg.borderColor      = tSel ? packRgba8(255, 255, 255, 255) : 0;
                        tg.borderWidth      = tSel ? 1.0f : 0.0f;
                        tg.hoverBorderColor = tSel ? packRgba8(255, 255, 255, 255) : packRgba8(0xAA, 0xAA, 0xAA, 255);
                        tg.hoverBorderWidth = 1.0f;
                        tg.interactive      = true;
                        const u32 tn = yoga.beginBox(tg, kActRowTagMatBase + r * 32u + ci);
                        rowMatTagNodes.push_back({r, ci, matChipIds[ci], tn});
                        yoga.endBox();
                    }
                    if (hasUvTag) {
                        const bool tSel = (selectedTagKind_ == SelectedTagKind::Uv && selectedTagOwner_ == eid);
                        BoxStyle tg{};
                        tg.dir              = FlexDir::Row;
                        tg.align            = Align::Center;
                        tg.justify          = Justify::Center;
                        tg.widthDip         = 16.0f;
                        tg.heightDip        = 16.0f;
                        tg.marginLeft       = 1.0f;
                        tg.flexShrink       = 0.0f;
                        tg.radiusDip        = 3.0f;
                        tg.bgColor          = 0; // Transparent matching .ob-tag.uv
                        tg.borderColor      = tSel ? packRgba8(255, 255, 255, 255) : 0;
                        tg.borderWidth      = tSel ? 1.0f : 0.0f;
                        tg.hoverBorderColor = tSel ? packRgba8(255, 255, 255, 255) : packRgba8(0xAA, 0xAA, 0xAA, 255);
                        tg.hoverBorderWidth = 1.0f;
                        tg.interactive      = true;
                        yoga.beginBox(tg, kActRowTagUvBase + r);
                        yoga.addText("UV", FontKind::Mono, 14.0f, palette::kTextEdit);
                        yoga.endBox();
                    }
                    if (hasMorph) {
                        const bool tSel = (selectedTagKind_ == SelectedTagKind::Morph && selectedTagOwner_ == eid);
                        BoxStyle tg{};
                        tg.dir              = FlexDir::Row;
                        tg.align            = Align::Center;
                        tg.justify          = Justify::Center;
                        tg.widthDip         = 16.0f;
                        tg.heightDip        = 16.0f;
                        tg.marginLeft       = 1.0f;
                        tg.flexShrink       = 0.0f;
                        tg.radiusDip        = 3.0f;
                        tg.bgColor          = packRgba8(0x3D, 0x61, 0x6B, 255);
                        tg.borderColor      = tSel ? packRgba8(255, 255, 255, 255) : 0;
                        tg.borderWidth      = tSel ? 1.0f : 0.0f;
                        tg.hoverBorderColor = tSel ? packRgba8(255, 255, 255, 255) : packRgba8(0xAA, 0xAA, 0xAA, 255);
                        tg.hoverBorderWidth = 1.0f;
                        tg.interactive      = true;
                        yoga.beginBox(tg, kActRowTagMorphBase + r);
                        yoga.addText("M", FontKind::Mono, 14.0f, packRgba8(0xC7, 0xE3, 0xE8, 255));
                        yoga.endBox();
                    }
                    if (hasCurv) {
                        const bool tSel = (selectedTagKind_ == SelectedTagKind::Curvature && selectedTagOwner_ == eid);
                        BoxStyle tg{};
                        tg.dir              = FlexDir::Row;
                        tg.align            = Align::Center;
                        tg.justify          = Justify::Center;
                        tg.widthDip         = 16.0f;
                        tg.heightDip        = 16.0f;
                        tg.marginLeft       = 1.0f;
                        tg.flexShrink       = 0.0f;
                        tg.radiusDip        = 3.0f;
                        tg.bgColor          = packRgba8(0x52, 0x6B, 0x82, 255);
                        tg.borderColor      = tSel ? packRgba8(255, 255, 255, 255) : 0;
                        tg.borderWidth      = tSel ? 1.0f : 0.0f;
                        tg.hoverBorderColor = tSel ? packRgba8(255, 255, 255, 255) : packRgba8(0xAA, 0xAA, 0xAA, 255);
                        tg.hoverBorderWidth = 1.0f;
                        tg.interactive      = true;
                        yoga.beginBox(tg, kActRowTagCurvBase + r);
                        yoga.addText("C", FontKind::Mono, 14.0f, packRgba8(0xE8, 0xF2, 0xFA, 255));
                        yoga.endBox();
                    }
                    if (hasPhys) {
                        const bool tSel = (selectedTagKind_ == SelectedTagKind::Physics && selectedTagOwner_ == eid);
                        BoxStyle tg{};
                        tg.dir              = FlexDir::Row;
                        tg.align            = Align::Center;
                        tg.justify          = Justify::Center;
                        tg.widthDip         = 16.0f;
                        tg.heightDip        = 16.0f;
                        tg.marginLeft       = 1.0f;
                        tg.flexShrink       = 0.0f;
                        tg.radiusDip        = 3.0f;
                        tg.bgColor          = packRgba8(0x2D, 0x66, 0x44, 255);
                        tg.borderColor      = tSel ? packRgba8(255, 255, 255, 255) : 0;
                        tg.borderWidth      = tSel ? 1.0f : 0.0f;
                        tg.hoverBorderColor = tSel ? packRgba8(255, 255, 255, 255) : packRgba8(0xAA, 0xAA, 0xAA, 255);
                        tg.hoverBorderWidth = 1.0f;
                        tg.interactive      = true;
                        yoga.beginBox(tg, kActRowTagPhysBase + r);
                        yoga.addText("P", FontKind::Mono, 14.0f, packRgba8(0xC8, 0xF5, 0xD6, 255));
                        yoga.endBox();
                    }
                    if (hasQuadPatch) {
                        const bool tSel = (selectedTagKind_ == SelectedTagKind::QuadPatch && selectedTagOwner_ == eid);
                        BoxStyle tg{};
                        tg.dir              = FlexDir::Row;
                        tg.align            = Align::Center;
                        tg.justify          = Justify::Center;
                        tg.widthDip         = 16.0f;
                        tg.heightDip        = 16.0f;
                        tg.marginLeft       = 1.0f;
                        tg.flexShrink       = 0.0f;
                        tg.radiusDip        = 3.0f;
                        tg.bgColor          = packRgba8(0x2D, 0x5C, 0x66, 255);
                        tg.borderColor      = tSel ? packRgba8(255, 255, 255, 255) : 0;
                        tg.borderWidth      = tSel ? 1.0f : 0.0f;
                        tg.hoverBorderColor = tSel ? packRgba8(255, 255, 255, 255) : packRgba8(0xAA, 0xAA, 0xAA, 255);
                        tg.hoverBorderWidth = 1.0f;
                        tg.interactive      = true;
                        yoga.beginBox(tg, kActRowTagQuadPatchBase + r);
                        yoga.addText("Q", FontKind::Mono, 14.0f, packRgba8(0xD6, 0xF4, 0xFA, 255));
                        yoga.endBox();
                    }
                    yoga.endBox(); // .ob-tagbox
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
                    const u32 shNode = yoga.beginBox(sh, kActRowShowBase + r);
                    if (firstVisColNode == 0u) firstVisColNode = shNode;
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
                    const u32 enNode = yoga.beginBox(en, hasEn ? (kActRowEnableBase + r) : 0u);
                    if (firstEnColNode == 0u) firstEnColNode = enNode;
                    yoga.endBox();
                }

                yoga.endBox(); // row
            }
            yoga.endBox(); // #obWrap
        }

        // === 4.3 #tabstrip (36dip tall, #000 bg, resizable divider + 6 tabs + right actions) ===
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

            // Left .tabgrp (5 x 32x32; Plugins tab temporarily hidden in native Frame.exe)
            if (activeTab_ == PanelTab::Plugins) activeTab_ = PanelTab::Attributes;
            BoxStyle tg{};
            tg.dir = FlexDir::Row;
            yoga.beginBox(tg);
            constexpr std::array<std::pair<PanelTab, IconId>, 5> kTabs = {{
                {PanelTab::Attributes, IconId::TabAttributes},
                {PanelTab::Objects,    IconId::TabObjects},
                {PanelTab::MatEditor,  IconId::TabMaterialMgr},
                {PanelTab::Materials,  IconId::TabMaterials},
                {PanelTab::Textures,   IconId::TabTextures},
            }};
            for (const auto& [tab, ico] : kTabs) {
                const bool on = (activeTab_ == tab);
                BoxStyle tb{};
                tb.widthDip       = 32.0f;
                tb.heightDip      = 32.0f;
                tb.radiusDip      = 6.0f;
                tb.topOnlyRadius  = true;
                tb.flexShrink     = 0.0f;
                tb.bgColor        = on ? palette::kBgDark : palette::kBgBlack;
                tb.hoverBgColor   = on ? palette::kBgDark : packRgba8(0x11, 0x11, 0x11, 255);
                tb.borderTopColor = on ? palette::kTabTopLine : 0; // #8fb8ff
                tb.interactive    = true;
                tb.hasIcon        = true;
                tb.icon           = ico;
                const u32 tabNode = yoga.beginBox(tb, kActTabBase + static_cast<u32>(tab));
                if (tab == PanelTab::MatEditor) tabMatEditorNode = tabNode;
                yoga.endBox();
            }
            yoga.endBox();

            // Right .tabact (Add Material on MatEditor / Delete Unused on Materials, #111 hover!)
            auto emitTabActionBtn = [&](IconId icon, u32 act) {
                BoxStyle ab{};
                ab.widthDip            = 32.0f;
                ab.heightDip           = 32.0f;
                ab.radiusDip           = 6.0f;
                ab.flexShrink          = 0.0f;
                ab.bgColor             = 0;
                ab.hoverBgColor        = packRgba8(0x11, 0x11, 0x11, 255);
                ab.interactive         = true;
                ab.blocksViewportInput = true;
                ab.hasIcon             = true;
                ab.icon                = icon;
                yoga.beginBox(ab, act);
                yoga.endBox();
            };
            if (activeTab_ == PanelTab::MatEditor) {
                emitTabActionBtn(IconId::TabAddMaterial, kActMatAdd);
            } else if (activeTab_ == PanelTab::Materials) {
                bool showDelUnused = false;
                const auto& mats = scene.materials();
                const bool hasDef = scene.isDefaultMaterial(0u);
                const u32 origCount = static_cast<u32>(mats.size());
                if (origCount > (hasDef ? 1u : 0u)) {
                    auto matsEqual = [](const MaterialRecord& a, const MaterialRecord& b) -> bool {
                        const auto pa = a.toParamsArray();
                        const auto pb = b.toParamsArray();
                        for (size_t k = 0; k < pa.size(); ++k) {
                            if (std::abs(pa[k] - pb[k]) > 1e-4) return false;
                        }
                        return a.mapAssets == b.mapAssets;
                    };
                    const u32 firstMut = hasDef ? 1u : 0u;
                    std::vector<u32> dedup(origCount);
                    for (u32 i = 0; i < origCount; ++i) dedup[i] = i;
                    for (u32 i = firstMut; i < origCount && !showDelUnused; ++i) {
                        for (u32 j = firstMut; j < i; ++j) {
                            if (dedup[j] == j && matsEqual(mats[i], mats[j])) {
                                dedup[i] = j;
                                showDelUnused = true;
                                break;
                            }
                        }
                    }
                    if (!showDelUnused) {
                        std::vector<bool> used(origCount, false);
                        if (hasDef) used[0] = true;
                        for (u32 mid : scene.materialIds()) {
                            if (mid < origCount) used[dedup[mid]] = true;
                        }
                        for (u32 si = 0; si < scene.count(); ++si) {
                            const auto* fts = scene.materialTags(scene.entityIds()[si]);
                            if (!fts) continue;
                            for (const auto& tgTag : *fts) {
                                if (tgTag.materialId < origCount) used[dedup[tgTag.materialId]] = true;
                            }
                        }
                        for (const auto& cm : meshes) {
                            for (u32 gMid : cm.materialPalette) {
                                if (gMid < origCount) used[dedup[gMid]] = true;
                            }
                        }
                        for (u32 i = firstMut; i < origCount; ++i) {
                            if (!used[i]) { showDelUnused = true; break; }
                        }
                    }
                }
                if (!showDelUnused) {
                    for (u32 si = 0; si < scene.count(); ++si) {
                        const auto* fts = scene.materialTags(scene.entityIds()[si]);
                        if (fts && !fts->empty()) { showDelUnused = true; break; }
                    }
                }
                if (showDelUnused) {
                    emitTabActionBtn(IconId::TabDeleteUnused, kActMatCleanup);
                }
            }

            yoga.endBox(); // #tabstrip
        }

        // === 4.4 #panels (flex: 1 — active tab content!) ===
        {
            BoxStyle pn{};
            pn.dir                 = FlexDir::Column;
            pn.flexGrow            = 1.0f;
            pn.flexShrink          = 1.0f;
            pn.minHeightDip        = panelsMinDip;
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
                ac.dir        = FlexDir::Column;
                ac.padX       = 4.0f;
                ac.padY       = 4.0f;
                ac.flexShrink = 0.0f;
                panelContentNode = yoga.beginBox(ac);

                const EntityId sel = scene.selectedEntity();
                bool multiMismatch = false;
                if (sel.isValid() && scene.isAlive(sel) && selectedTagKind_ == SelectedTagKind::None && scene.selectedCount() > 1u) {
                    const u64 selRev    = scene.selectionRevision();
                    const u64 structRev = scene.structureRevision();
                    if (!multiMismatchValid_ || multiMismatchSelRev_ != selRev || multiMismatchStructRev_ != structRev) {
                        bool mismatch = false;
                        const u32 selSlot = scene.toDense(sel);
                        const EntityKind k0 = scene.kinds()[selSlot];
                        const auto& flags = scene.flags();
                        const auto& kinds = scene.kinds();
                        const auto& eids  = scene.entityIds();
                        const u32 n = scene.count();
                        for (u32 si = 0; si < n; ++si) {
                            if ((flags[si] & kEntitySelected) == 0u || si == selSlot) continue;
                            if (kinds[si] != k0) { mismatch = true; break; }
                            if (k0 == EntityKind::ParamSolid) {
                                const auto* a = scene.paramSolidDesc(sel);
                                const auto* b = scene.paramSolidDesc(eids[si]);
                                if (!a || !b || a->shape != b->shape) { mismatch = true; break; }
                            } else if (k0 == EntityKind::ParamSpline) {
                                const auto* a = scene.paramSplineDesc(sel);
                                const auto* b = scene.paramSplineDesc(eids[si]);
                                if (!a || !b || a->shape != b->shape) { mismatch = true; break; }
                            } else if (k0 == EntityKind::StockAsset) {
                                const auto* a = scene.stockAssetParams(sel);
                                const auto* b = scene.stockAssetParams(eids[si]);
                                if (!a || !b || a->kind != b->kind) { mismatch = true; break; }
                            } else if (k0 == EntityKind::Spline) {
                                const auto* a = scene.splineData(sel);
                                const auto* b = scene.splineData(eids[si]);
                                if (!a || !b || a->isSurfacePatch != b->isSurfacePatch) { mismatch = true; break; }
                            }
                        }
                        multiMismatchValid_     = true;
                        multiMismatchSelRev_    = selRev;
                        multiMismatchStructRev_ = structRev;
                        multiMismatchCached_    = mismatch;
                    }
                    multiMismatch = multiMismatchCached_;
                }
                const std::vector<EntityId> sameTargets =
                    (sel.isValid() && scene.isAlive(sel) && !multiMismatch && selectedTagKind_ == SelectedTagKind::None)
                        ? selectedSameTypeEntities(scene)
                        : std::vector<EntityId>{};
                auto isChoiceMixed = [&](auto&& getter) -> bool {
                    if (sameTargets.size() <= 1u) return false;
                    const auto v0 = getter(sameTargets[0]);
                    for (size_t i = 1; i < sameTargets.size(); ++i) {
                        if (getter(sameTargets[i]) != v0) return true;
                    }
                    return false;
                };
                auto makeWrapRow = [](f32 minH = 22.0f) {
                    BoxStyle r{};
                    r.dir          = FlexDir::Row;
                    r.wrap         = true;
                    r.align        = Align::Center;
                    r.justify      = Justify::SpaceBetween;
                    r.minHeightDip = minH;
                    r.gap          = 2.0f;
                    r.flexShrink   = 0.0f;
                    return r;
                };
                auto makeBtnGrp = []() {
                    BoxStyle g{};
                    g.dir        = FlexDir::Row;
                    g.wrap       = true;
                    g.gap        = 2.0f;
                    g.flexShrink = 0.0f;
                    return g;
                };

                if (sel.isValid() && scene.isAlive(sel) && !multiMismatch) {
                    const u32 slot = scene.toDense(sel);
                    const EntityKind k = scene.kinds()[slot];
                    const f64 uSc = displayUnitScale(displayUnit_);

                    // Selected Material / UV tags have no Attributes panel fields (do not fall through to owner!)
                    if ((selectedTagKind_ == SelectedTagKind::Material || selectedTagKind_ == SelectedTagKind::Uv) &&
                        selectedTagOwner_ == sel) {
                        // Intentionally empty (exact index.html parity!)
                    }
                    // Selected Tag Attributes (Morph / Physics / Curvature / QuadPatch)
                    else if (selectedTagKind_ == SelectedTagKind::Morph && selectedTagOwner_ == sel && scene.morphTag(sel)) {
                        const MorphTag* mt = scene.morphTag(sel);
                        BoxStyle r{}; r.dir = FlexDir::Row; r.align = Align::Center; r.justify = Justify::End; r.heightDip = 22.0f;
                        yoga.beginBox(r);
                        BoxStyle mg{}; mg.dir = FlexDir::Row; mg.gap = 2.0f; yoga.beginBox(mg);
                        yoga.addButton("Solve",     kActMorphModeSolve, mt->mode == MorphMode::Solve,     14.0f, 5, 2);
                        yoga.addButton("Modelling", kActMorphModeModel, mt->mode == MorphMode::Modelling, 14.0f, 5, 2);
                        yoga.addButton("Edit",      kActMorphModeEdit,  mt->mode == MorphMode::Edit,      14.0f, 5, 2);
                        yoga.endBox();
                        yoga.endBox();
                        if (mt->mode != MorphMode::Modelling) {
                            const u32 poseCap = static_cast<u32>(std::min<size_t>(mt->poses.size(), kMaxMorphPoseFields));
                            for (u32 pi = 0; pi < poseCap; ++pi) {
                                const MorphPose& pose = mt->poses[pi];
                                const bool isActivePose = (pi == mt->activePoseIndex);
                                const bool renamingPose = (textEditMode_ == TextEditMode::RenameMorphPose &&
                                                           textEditEntity_ == sel && renameMorphPoseIdx_ == pi);
                                if (renamingPose) {
                                    BoxStyle pr{}; pr.dir = FlexDir::Row; pr.align = Align::Center; pr.heightDip = 20.0f; pr.flexShrink = 0.0f;
                                    yoga.beginBox(pr);
                                    BoxStyle eb{}; eb.dir = FlexDir::Row; eb.align = Align::Center; eb.flexGrow = 1.0f; eb.heightDip = 18.0f;
                                    eb.padX = 3.0f; eb.radiusDip = 3.0f; eb.bgColor = packRgba8(0x11, 0x11, 0x11, 255);
                                    eb.borderColor = palette::kMatCardSel; eb.borderWidth = 1.0f;
                                    const u32 eNode = yoga.beginBox(eb);
                                    activeTextEditNode = eNode;
                                    yoga.addText(withCaretMarker(textEditBuffer_, textEditCaret_), FontKind::Mono, 14.0f, packRgba8(255, 255, 255, 255));
                                    yoga.endBox();
                                    yoga.endBox();
                                } else {
                                    emitAttrNumRow(truncStr(pose.name, 18).c_str(), kMorphWeightBase + pi, pose.weight, 1,
                                                   isActivePose ? palette::kAnimTrack : palette::kTextDim,
                                                   kActMorphSelBase + pi);
                                }
                            }
                        }
                        if (mt->mode == MorphMode::Edit) {
                            BoxStyle ab{}; ab.dir = FlexDir::Row; ab.align = Align::Center; ab.justify = Justify::End; ab.heightDip = 22.0f; ab.padTop = 2.0f; ab.gap = 3.0f;
                            yoga.beginBox(ab);
                            if (mt->activePoseIndex < mt->poses.size()) {
                                yoga.addButton("Commit Pose", kActBaseHost + static_cast<u32>(EditorHostEvent::MorphUpdateActivePose),
                                               false, 14.0f, 5, 1.5f);
                            }
                            yoga.addButton("Add Morph", kActBaseHost + static_cast<u32>(EditorHostEvent::MorphCapturePose),
                                           false, 14.0f, 5, 1.5f);
                            yoga.endBox();
                        }
                    } else if (selectedTagKind_ == SelectedTagKind::Physics && selectedTagOwner_ == sel && scene.physicsTag(sel)) {
                        const SplinePhysicsTag* pt = scene.physicsTag(sel);
                        BoxStyle r0{}; r0.dir = FlexDir::Row; r0.align = Align::Center; r0.justify = Justify::SpaceBetween; r0.heightDip = 20.0f;
                        yoga.beginBox(r0);
                        yoga.addText("physics", FontKind::Mono, 14.0f, palette::kTextDim);
                        yoga.addButton(pt->enabled ? "on" : "off", kActPhysicsToggle, pt->enabled, 14.0f, 5, 1.5f);
                        yoga.endBox();
                        emitAttrNumRow("stretch", kPhysStiff, pt->stretchStiff, 2);
                        emitAttrNumRow("bend",    kPhysBend,  pt->bendStiff,    2);
                        emitAttrNumRow("damping", kPhysDamp,  pt->damping,      3);
                        emitAttrNumRow("follow",  kPhysFollow, pt->followStiff, 2);
                        emitTripleNumRow("gravity", kPhysGravityX, pt->gravity.x, kPhysGravityY, pt->gravity.y, kPhysGravityZ, pt->gravity.z, 2);
                        BoxStyle rg{}; rg.dir = FlexDir::Row; rg.align = Align::Center; rg.justify = Justify::SpaceBetween; rg.heightDip = 20.0f;
                        yoga.beginBox(rg);
                        yoga.addText("ground", FontKind::Mono, 14.0f, palette::kTextDim);
                        yoga.addButton(pt->hasGroundY ? "on" : "off", kActPhysicsGroundTog, pt->hasGroundY, 14.0f, 5, 1.5f);
                        yoga.endBox();
                        if (pt->hasGroundY) {
                            emitAttrNumRow((std::string("ground y ") + displayUnitSuffix(displayUnit_)).c_str(), kPhysGroundY, pt->groundY * uSc, 2);
                        }
                        emitAttrNumRow("iterations",  kPhysIters,    static_cast<f64>(pt->iterations), 0);
                        emitAttrNumRow("vertex mass", kPhysVertMass, pt->vertexMass, 2);
                        BoxStyle pb{}; pb.dir = FlexDir::Row; pb.align = Align::Center; pb.justify = Justify::End; pb.heightDip = 22.0f; pb.padTop = 2.0f; pb.gap = 3.0f;
                        yoga.beginBox(pb);
                        yoga.addButton("Pin",   kActBaseHost + static_cast<u32>(EditorHostEvent::PhysicsPinSelectedVerts),   false, 14.0f, 5, 1.5f);
                        yoga.addButton("Unpin", kActBaseHost + static_cast<u32>(EditorHostEvent::PhysicsUnpinSelectedVerts), false, 14.0f, 5, 1.5f);
                        yoga.addButton("Reset", kActPhysicsReset, false, 14.0f, 5, 1.5f);
                        yoga.endBox();
                    } else if (selectedTagKind_ == SelectedTagKind::Curvature && selectedTagOwner_ == sel && scene.curvatureTag(sel)) {
                        const CurvatureTag* ct = scene.curvatureTag(sel);
                        BoxStyle r = makeWrapRow();
                        yoga.beginBox(r);
                        yoga.addText("mode", FontKind::Mono, 14.0f, palette::kTextDim);
                        BoxStyle bg = makeBtnGrp(); yoga.beginBox(bg);
                        yoga.addButton("Bend",     kActCurvModeBend,  ct->mode == CurvatureMode::Bend,     14.0f, 5, 1.5f);
                        yoga.addButton("Gaussian", kActCurvModeGauss, ct->mode == CurvatureMode::Gaussian, 14.0f, 5, 1.5f);
                        yoga.endBox(); yoga.endBox();
                        emitAttrNumRow((std::string("smooth ") + displayUnitSuffix(displayUnit_)).c_str(), kCurvSmooth, ct->smooth * uSc, 2);
                        BoxStyle r2{}; r2.dir = FlexDir::Row; r2.align = Align::Center; r2.justify = Justify::SpaceBetween; r2.heightDip = 20.0f;
                        yoga.beginBox(r2);
                        yoga.addText("retopology", FontKind::Mono, 14.0f, palette::kTextDim);
                        yoga.addButton(ct->retopology ? "on" : "off", kActCurvRetopoTog, ct->retopology, 14.0f, 5, 1.5f);
                        yoga.endBox();
                        if (ct->retopology) {
                            emitAttrNumRow("angle \xC2\xB0", kCurvAngle, ct->angleDeg, 1);
                            emitAttrNumRow((std::string("deviation ") + displayUnitSuffix(displayUnit_)).c_str(), kCurvDev, ct->deviation * uSc, 3);
                        }
                    } else if (selectedTagKind_ == SelectedTagKind::QuadPatch && selectedTagOwner_ == sel && scene.quadPatchTag(sel)) {
                        const QuadPatchTag* qt = scene.quadPatchTag(sel);
                        emitAttrNumRow("cells", kQuadPatchCells, static_cast<f64>(qt->cells), 0);
                    }
                    // Line Cut tool attributes take priority over Mesh/Editable Spline attributes (index.html:42001)
                    else if ((state.meshLineCutActive || state.splineLineCutActive) &&
                             (k == EntityKind::Mesh || k == EntityKind::Spline || k == EntityKind::SplinePatch)) {
                        BoxStyle r{}; r.dir = FlexDir::Row; r.align = Align::Center; r.justify = Justify::SpaceBetween; r.heightDip = 20.0f;
                        yoga.beginBox(r);
                        yoga.addText("visible only", FontKind::Mono, 14.0f, palette::kTextDim);
                        yoga.addButton(state.meshLineCutVisibleOnly ? "on" : "off",
                                       kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleMeshLineCutVisibleOnly),
                                       state.meshLineCutVisibleOnly, 14.0f, 5, 1.5f);
                        yoga.endBox();
                    }
                    // Object-Type Attributes (exact index.html definitions & renderAttributes())
                    else if (k == EntityKind::Mesh) {
                        if (state.softSelection && state.editMode == mesh_edit::EditMode::Vertex) {
                            emitAttrNumRow("radius", kSoftSelRadius, state.softSelRadius * uSc, 2);
                        } else if (!state.meshBridgeActive && !state.meshCloseHoleActive && !state.meshLoopSelectActive) {
                            emitAttrNumRow("Crease Angle", kMeshCreaseDeg, state.selectedCreaseDeg, 2);
                        }
                    } else if (k == EntityKind::ParamSolid) {
                        if (const auto* pd = scene.paramSolidDesc(sel)) {
                            if (pd->shape == SplineShapeType::Cube) {
                                emitAttrNumRow("size x", kParamDim1, pd->sizeX * uSc, 2);
                                emitAttrNumRow("size y", kParamDim2, pd->sizeY * uSc, 2);
                                emitAttrNumRow("size z", kParamDim3, pd->sizeZ * uSc, 2);
                            } else if (pd->shape == SplineShapeType::Cylinder) {
                                emitAttrNumRow("diameter",            kParamDim1, pd->diameter * uSc, 2);
                                emitAttrNumRow("height",              kParamDim2, pd->height * uSc,   2);
                                emitAttrNumRow("angle approximation", kParamDim3, pd->approxAngleDeg, 0);
                            } else if (pd->shape == SplineShapeType::Tube) {
                                emitAttrNumRow("outer diameter",      kParamDim1, pd->outerDiameter * uSc, 2);
                                emitAttrNumRow("inner diameter",      kParamDim2, pd->innerDiameter * uSc, 2);
                                emitAttrNumRow("height",              kParamDim3, pd->height * uSc, 2);
                                emitAttrNumRow("angle approximation", kParamDim4, pd->approxAngleDeg, 0);
                            } else if (pd->shape == SplineShapeType::Sphere) {
                                emitAttrNumRow("diameter",            kParamDim1, pd->diameter * uSc, 2);
                                emitAttrNumRow("angle approximation", kParamDim2, pd->approxAngleDeg, 0);
                            } else if (pd->shape == SplineShapeType::Capsule) {
                                emitAttrNumRow("diameter",            kParamDim1, pd->diameter * uSc, 2);
                                emitAttrNumRow("cylinder height",     kParamDim2, pd->height * uSc, 2);
                                emitAttrNumRow("total height",        kParamDim3, pd->totalHeight * uSc, 2);
                                emitAttrNumRow("angle approximation", kParamDim4, pd->approxAngleDeg, 0);
                            } else {
                                // Nut / Washer / Bolt (exact HTML .attr-cycle without ↕)
                                const bool typeMix = isChoiceMixed([&](EntityId e) {
                                    const auto* d = scene.paramSolidDesc(e); return d ? d->hardwareType : std::string{};
                                });
                                const bool sizeMix = isChoiceMixed([&](EntityId e) {
                                    const auto* d = scene.paramSolidDesc(e); return d ? d->hardwareSize : std::string{};
                                });
                                BoxStyle r1{}; r1.dir = FlexDir::Row; r1.align = Align::Center; r1.justify = Justify::SpaceBetween; r1.heightDip = 20.0f;
                                yoga.beginBox(r1);
                                yoga.addText("type", FontKind::Mono, 14.0f, palette::kTextDim);
                                yoga.addButton(typeMix ? "multiple" : pd->hardwareType, kActParamHwTypeCyc, false, 14.0f, 5, 1.5f);
                                yoga.endBox();
                                BoxStyle r2{}; r2.dir = FlexDir::Row; r2.align = Align::Center; r2.justify = Justify::SpaceBetween; r2.heightDip = 20.0f;
                                yoga.beginBox(r2);
                                yoga.addText("size", FontKind::Mono, 14.0f, palette::kTextDim);
                                yoga.addButton(sizeMix ? "multiple" : pd->hardwareSize, kActParamHwSizeCyc, false, 14.0f, 5, 1.5f);
                                yoga.endBox();
                                if (pd->shape == SplineShapeType::Bolt) {
                                    const bool lenMix = isChoiceMixed([&](EntityId e) {
                                        const auto* d = scene.paramSolidDesc(e);
                                        if (!d) return 0ll;
                                        const f64 scToMm = (d->unitScale > 1e-12) ? (1.0 / d->unitScale) : 1000.0;
                                        return static_cast<long long>(std::llround(d->exactBoltLength.resolve(d->boltLength, scToMm) * 10.0));
                                    });
                                    const f64 scToMm = (pd->unitScale > 1e-12) ? (1.0 / pd->unitScale) : 1000.0;
                                    const f64 lenMm  = pd->exactBoltLength.resolve(pd->boltLength, scToMm);
                                    const std::string lenLbl = lenMix ? "multiple" : (fmtCompact(lenMm, 1) + " mm");
                                    BoxStyle r3{}; r3.dir = FlexDir::Row; r3.align = Align::Center; r3.justify = Justify::SpaceBetween; r3.heightDip = 20.0f;
                                    yoga.beginBox(r3);
                                    yoga.addText("length", FontKind::Mono, 14.0f, palette::kTextDim);
                                    yoga.addButton(lenLbl, kActParamBoltLenCyc, false, 14.0f, 5, 1.5f);
                                    yoga.endBox();
                                }
                                emitAttrNumRow("angle approximation", kParamDim2, pd->approxAngleDeg, 0);
                            }
                        }
                    } else if (k == EntityKind::ParamSpline) {
                        if (const auto* ps = scene.paramSplineDesc(sel)) {
                            if (ps->shape == SplineShapeType::Square) {
                                emitAttrNumRow("side 1", kParamDim1, ps->side1 * uSc, 2);
                                emitAttrNumRow("side 2", kParamDim2, ps->side2 * uSc, 2);
                            } else if (ps->shape == SplineShapeType::Circle) {
                                emitAttrNumRow("diameter",            kParamDim1, ps->diameter * uSc, 2);
                                emitAttrNumRow("angle approximation", kParamDim2, ps->approxAngleDeg, 0);
                            } else if (ps->shape == SplineShapeType::Polyhedron) {
                                emitAttrNumRow("faces",    kParamDim1, static_cast<f64>(ps->faces), 0);
                                emitAttrNumRow("diameter", kParamDim2, ps->diameter * uSc, 2);
                            } else if (ps->shape == SplineShapeType::Text) {
                                const bool edT = (textEditMode_ == TextEditMode::ParamSplineText && textEditEntity_ == sel);
                                const bool txtMix = !edT && isChoiceMixed([&](EntityId e) {
                                    const auto* d = scene.paramSplineDesc(e); return d ? d->text : std::string{};
                                });
                                BoxStyle ta{};
                                ta.dir = FlexDir::Row; ta.align = Align::Start; ta.minHeightDip = 48.0f;
                                ta.padX = 4.0f; ta.padY = 4.0f; ta.radiusDip = 4.0f; ta.flexShrink = 0.0f;
                                ta.bgColor = packRgba8(0x11, 0x11, 0x11, 255);
                                ta.borderColor = edT ? palette::kMatCardSel : 0;
                                ta.borderWidth = edT ? 1.0f : 0.0f;
                                ta.interactive = true; ta.blocksViewportInput = true;
                                const u32 taNode = yoga.beginBox(ta, kActParamTextEdit);
                                if (edT) activeTextEditNode = taNode;
                                if (txtMix) {
                                    yoga.addText("multiple", FontKind::Mono, 14.0f, palette::kTextDim);
                                } else {
                                    yoga.addText(edT ? withCaretMarker(textEditBuffer_, textEditCaret_) : ps->text,
                                                 FontKind::Mono, 14.0f, palette::kTextEdit);
                                }
                                yoga.endBox();
                                emitAttrNumRow("angle approximation", kParamDim2, ps->approxAngleDeg, 0);
                            } else if (ps->shape == SplineShapeType::Helix) {
                                emitAttrNumRow("start diameter",      kParamDim1, ps->startDiameter * uSc, 2);
                                emitAttrNumRow("end diameter",        kParamDim2, ps->endDiameter * uSc, 2);
                                emitAttrNumRow("pitch",               kParamDim3, ps->pitch * uSc, 2);
                                emitAttrNumRow("turns",               kParamDim4, ps->turns, 3);
                                emitAttrNumRow("angle approximation", kParamDim5, ps->approxAngleDeg, 0);
                            } else if (ps->shape == SplineShapeType::Gear) {
                                emitAttrNumRow("teeth",               kParamDim1, static_cast<f64>(ps->teeth), 0);
                                emitAttrNumRow("module",              kParamDim2, ps->moduleMm * 0.001 * uSc, 3);
                                emitAttrNumRow("bore diameter",       kParamDim3, ps->boreDiameter * uSc, 2);
                                emitAttrNumRow("angle approximation", kParamDim4, ps->approxAngleDeg, 0);
                            } else if (ps->shape == SplineShapeType::Pulley) {
                                const bool profMix = isChoiceMixed([&](EntityId e) {
                                    const auto* d = scene.paramSplineDesc(e); return d ? d->pulleyProfile : std::string{};
                                });
                                BoxStyle pr = makeWrapRow();
                                yoga.beginBox(pr);
                                yoga.addText("profile", FontKind::Mono, 14.0f, palette::kTextDim);
                                BoxStyle pg = makeBtnGrp(); yoga.beginBox(pg);
                                static constexpr const char* kProfs[5] = {"GT2", "GT3", "GT5", "H3M", "H5M"};
                                for (u32 pi = 0; pi < 5; ++pi) {
                                    yoga.addButton(kProfs[pi], kActPulleyProfBase + pi, !profMix && ps->pulleyProfile == kProfs[pi], 14.0f, 3.5f, 1.5f);
                                }
                                yoga.endBox(); yoga.endBox();
                                emitAttrNumRow("teeth",               kParamDim1, static_cast<f64>(ps->teeth), 0);
                                emitAttrNumRow("bore diameter",       kParamDim3, ps->boreDiameter * uSc, 2);
                                emitAttrNumRow("angle approximation", kParamDim4, ps->approxAngleDeg, 0);
                            }
                        }
                    } else if (k == EntityKind::SplinePatch || k == EntityKind::Spline) {
                        SplinePatchMode pm = SplinePatchMode::Cad;
                        u32 sub = 6; bool autoL = true;
                        bool isPatch = (k == EntityKind::SplinePatch);
                        if (const auto* sp = scene.splinePatchParams(sel)) { pm = sp->mode; sub = sp->subdiv; autoL = sp->autoLod; }
                        else if (const auto* sd = scene.splineData(sel))   { pm = sd->patchMode; sub = sd->subdiv; autoL = sd->autoLod; isPatch = sd->isSurfacePatch; }

                        if (isPatch) {
                            const bool modeMix = isChoiceMixed([&](EntityId e) -> int {
                                if (const auto* sp = scene.splinePatchParams(e)) return static_cast<int>(sp->mode);
                                if (const auto* sd = scene.splineData(e))        return static_cast<int>(sd->patchMode);
                                return 0;
                            });
                            const bool lodMix = isChoiceMixed([&](EntityId e) -> bool {
                                if (const auto* sp = scene.splinePatchParams(e)) return sp->autoLod;
                                if (const auto* sd = scene.splineData(e))        return sd->autoLod;
                                return true;
                            });
                            BoxStyle r1 = makeWrapRow();
                            yoga.beginBox(r1);
                            yoga.addText("mode", FontKind::Mono, 14.0f, palette::kTextDim);
                            BoxStyle bg = makeBtnGrp(); yoga.beginBox(bg);
                            yoga.addButton("cad",     kActSplineModeCad, !modeMix && pm == SplinePatchMode::Cad,     14.0f, 5, 1.5f);
                            yoga.addButton("organic", kActSplineModeOrg, !modeMix && pm == SplinePatchMode::Organic, 14.0f, 5, 1.5f);
                            yoga.endBox(); yoga.endBox();
                            if (pm == SplinePatchMode::Organic) {
                                emitAttrNumRow("subdivision", kSplineSubdiv, static_cast<f64>(sub), 0);
                            }
                            BoxStyle r2{}; r2.dir = FlexDir::Row; r2.align = Align::Center; r2.justify = Justify::SpaceBetween; r2.heightDip = 20.0f;
                            yoga.beginBox(r2);
                            yoga.addText("auto lod", FontKind::Mono, 14.0f, palette::kTextDim);
                            yoga.addButton(lodMix ? "multiple" : (autoL ? "on" : "off"), kActSplineLodTog, !lodMix && autoL, 14.0f, 5, 1.5f);
                            yoga.endBox();
                        } else if (const auto* sd = scene.splineData(sel)) {
                            emitAttrNumRow("angle approximation", kSplineApproxDeg, sd->cage.approxAngle, 0);
                        }
                    } else if (k == EntityKind::Extrude) {
                        if (const auto* ep = scene.extrudeParams(sel)) {
                            const bool csMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.extrudeParams(e); return p ? p->capStart : false; });
                            const bool ceMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.extrudeParams(e); return p ? p->capEnd : false; });
                            const bool srMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.extrudeParams(e); return p ? p->startBevelRound : false; });
                            const bool erMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.extrudeParams(e); return p ? p->endBevelRound : false; });
                            emitAttrNumRow("offset", kExtDepth, ep->depth * uSc, 2);
                            BoxStyle cr = makeWrapRow();
                            yoga.beginBox(cr);
                            yoga.addText("Caps", FontKind::Mono, 14.0f, palette::kTextDim);
                            BoxStyle cg = makeBtnGrp(); yoga.beginBox(cg);
                            yoga.addButton("Start", kActExtCapStart, !csMix && ep->capStart, 14.0f, 5, 1.5f);
                            yoga.addButton("End",   kActExtCapEnd,   !ceMix && ep->capEnd,   14.0f, 5, 1.5f);
                            yoga.endBox(); yoga.endBox();
                            if (ep->capStart) {
                                const f64 sb = ep->startBevelSize >= 0.0 ? ep->startBevelSize : ep->bevelSize;
                                emitAttrNumRow("start fillet", kExtBevel, sb * uSc, 2);
                                if (sb > 1e-9) {
                                    BoxStyle sr = makeWrapRow();
                                    yoga.beginBox(sr);
                                    yoga.addText("start fillet type", FontKind::Mono, 14.0f, palette::kTextDim);
                                    BoxStyle sg = makeBtnGrp(); yoga.beginBox(sg);
                                    yoga.addButton("flat",  kActExtStartFlat,  !srMix && !ep->startBevelRound, 14.0f, 4, 1.5f);
                                    yoga.addButton("round", kActExtStartRound, !srMix &&  ep->startBevelRound, 14.0f, 4, 1.5f);
                                    yoga.endBox(); yoga.endBox();
                                }
                            }
                            if (ep->capEnd) {
                                const f64 eb = ep->endBevelSize >= 0.0 ? ep->endBevelSize : ep->bevelSize;
                                emitAttrNumRow("end fillet", kExtEndBevel, eb * uSc, 2);
                                if (eb > 1e-9) {
                                    BoxStyle er = makeWrapRow();
                                    yoga.beginBox(er);
                                    yoga.addText("end fillet type", FontKind::Mono, 14.0f, palette::kTextDim);
                                    BoxStyle eg = makeBtnGrp(); yoga.beginBox(eg);
                                    yoga.addButton("flat",  kActExtEndFlat,  !erMix && !ep->endBevelRound, 14.0f, 4, 1.5f);
                                    yoga.addButton("round", kActExtEndRound, !erMix &&  ep->endBevelRound, 14.0f, 4, 1.5f);
                                    yoga.endBox(); yoga.endBox();
                                }
                            }
                        }
                    } else if (k == EntityKind::Lathe) {
                        if (const auto* lp = scene.latheParams(sel)) {
                            emitAttrNumRow("angle", kLatAngle, lp->angleDeg, 1);
                        }
                    } else if (k == EntityKind::Sweep) {
                        if (const auto* sp = scene.sweepParams(sel)) {
                            const bool mvMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.sweepParams(e); return p ? p->parallelMovement : false; });
                            BoxStyle mr = makeWrapRow();
                            yoga.beginBox(mr);
                            yoga.addText("movement", FontKind::Mono, 14.0f, palette::kTextDim);
                            BoxStyle mg = makeBtnGrp(); yoga.beginBox(mg);
                            yoga.addButton("parallel", kActSwpMoveParallel, !mvMix &&  sp->parallelMovement, 14.0f, 4, 1.5f);
                            yoga.addButton("tangent",  kActSwpMoveTangent,  !mvMix && !sp->parallelMovement, 14.0f, 4, 1.5f);
                            yoga.endBox(); yoga.endBox();
                        }
                    } else if (k == EntityKind::Unite) {
                        if (const auto* up = scene.uniteParams(sel)) {
                            const bool fMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.uniteParams(e); return p ? p->fast : false; });
                            emitAttrNumRow("resolution",   kUniteRes,    static_cast<f64>(up->resolution), 0);
                            emitAttrNumRow("smoothing mm", kUniteSmooth, up->smoothing * 1000.0, 6);
                            emitAttrNumRow("optimize %",   kUniteOpt,    static_cast<f64>(up->optimize), 0);
                            BoxStyle fr{}; fr.dir = FlexDir::Row; fr.align = Align::Center; fr.justify = Justify::SpaceBetween; fr.heightDip = 20.0f;
                            yoga.beginBox(fr);
                            yoga.addText("fast", FontKind::Mono, 14.0f, palette::kTextDim);
                            yoga.addButton(fMix ? "multiple" : (up->fast ? "on" : "off"), kActUniteFastTog, !fMix && up->fast, 14.0f, 5, 1.5f);
                            yoga.endBox();
                        }
                    } else if (k == EntityKind::Boolean) {
                        if (const auto* bp = scene.booleanParams(sel)) {
                            const bool opMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.booleanParams(e); return p ? static_cast<int>(p->op) : 0; });
                            BoxStyle br = makeWrapRow();
                            yoga.beginBox(br);
                            yoga.addText("op", FontKind::Mono, 14.0f, palette::kTextDim);
                            BoxStyle bg = makeBtnGrp(); yoga.beginBox(bg);
                            yoga.addButton("subtract",  kActBoolSub, !opMix && bp->op == cad::BooleanOp::Subtract,  14.0f, 4, 1.5f);
                            yoga.addButton("intersect", kActBoolInt, !opMix && bp->op == cad::BooleanOp::Intersect, 14.0f, 4, 1.5f);
                            yoga.addButton("union",     kActBoolUni, !opMix && bp->op == cad::BooleanOp::Union,     14.0f, 4, 1.5f);
                            yoga.endBox(); yoga.endBox();
                        }
                    } else if (k == EntityKind::Symmetry) {
                        if (const auto* sp = scene.symmetryParams(sel)) {
                            bool symHasMorph = false;
                            for (u32 si = 0; si < scene.count(); ++si) {
                                EntityId cid = scene.entityIds()[si];
                                if (!cid.isValid() || cid == sel || !scene.morphTag(cid)) continue;
                                if (scene.isAncestorOf(sel, cid)) { symHasMorph = true; break; }
                            }
                            const bool axMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.symmetryParams(e); return p ? p->axisX : false; });
                            const bool ayMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.symmetryParams(e); return p ? p->axisY : false; });
                            const bool azMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.symmetryParams(e); return p ? p->axisZ : false; });
                            const bool msMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.symmetryParams(e); return p ? p->morphSymmetry : false; });
                            if (symHasMorph) {
                                BoxStyle mr{}; mr.dir = FlexDir::Row; mr.align = Align::Center; mr.justify = Justify::SpaceBetween; mr.heightDip = 20.0f;
                                yoga.beginBox(mr);
                                yoga.addText("Morph", FontKind::Mono, 14.0f, palette::kTextDim);
                                yoga.addButton("symmetry", kActSymMorphTog, !msMix && sp->morphSymmetry, 14.0f, 5, 1.5f);
                                yoga.endBox();
                            }
                            BoxStyle sr = makeWrapRow();
                            yoga.beginBox(sr);
                            yoga.addText("axis", FontKind::Mono, 14.0f, palette::kTextDim);
                            BoxStyle sg = makeBtnGrp(); yoga.beginBox(sg);
                            yoga.addButton("X", kActSymToggleX, !axMix && sp->axisX, 14.0f, 6, 1.5f);
                            yoga.addButton("Y", kActSymToggleY, !ayMix && sp->axisY, 14.0f, 6, 1.5f);
                            yoga.addButton("Z", kActSymToggleZ, !azMix && sp->axisZ, 14.0f, 6, 1.5f);
                            yoga.endBox(); yoga.endBox();
                        }
                    } else if (k == EntityKind::Cloner) {
                        if (const auto* cp = scene.clonerParams(sel)) {
                            const bool modeMix = isChoiceMixed([&](EntityId e) -> int {
                                const auto* p = scene.clonerParams(e);
                                if (!p) return 0;
                                return (p->mode == ClonerMode::Radial) ? 0 : (p->mode == ClonerMode::Surface ? 2 : 1);
                            });
                            const bool uniMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.clonerParams(e); return p ? p->uniformScale : true; });
                            const bool alMix  = isChoiceMixed([&](EntityId e) { const auto* p = scene.clonerParams(e); return p ? p->splineAlignTangent : true; });
                            const bool tgtMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.clonerParams(e); return p ? p->targetGuid : Guid128{}; });
                            BoxStyle tr = makeWrapRow();
                            yoga.beginBox(tr);
                            yoga.addText("type", FontKind::Mono, 14.0f, palette::kTextDim);
                            BoxStyle tg = makeBtnGrp(); yoga.beginBox(tg);
                            yoga.addButton("radial", kActClnModeRadial, !modeMix && cp->mode == ClonerMode::Radial, 14.0f, 4.5f, 1.5f);
                            yoga.addButton("matrix", kActClnModeMatrix, !modeMix && (cp->mode == ClonerMode::Grid || cp->mode == ClonerMode::Linear), 14.0f, 4.5f, 1.5f);
                            yoga.addButton("object", kActClnModeObject, !modeMix && cp->mode == ClonerMode::Surface, 14.0f, 4.5f, 1.5f);
                            yoga.endBox(); yoga.endBox();

                            if (cp->mode == ClonerMode::Radial) {
                                emitAttrNumRow("count",  kClnCount,  static_cast<f64>(cp->effectiveRadialOrObjectCount()), 0);
                                emitAttrNumRow("radius", kClnRadius, cp->radius * uSc, 1);
                                emitAttrNumRow("angle",  kClnAngle,  cp->endAngleDeg, 1);
                            } else if (cp->mode == ClonerMode::Surface) {
                                BoxStyle dr{}; dr.dir = FlexDir::Row; dr.align = Align::Center; dr.justify = Justify::SpaceBetween; dr.heightDip = 20.0f;
                                yoga.beginBox(dr);
                                yoga.addText("object", FontKind::Mono, 14.0f, palette::kTextDim);
                                std::string tName = tgtMix ? "multiple" : "Drop object";
                                EntityId tgtId = EntityId::invalid();
                                if (!tgtMix) {
                                    for (u32 i = 0; i < scene.count(); ++i) {
                                        if (scene.guids()[i] == cp->targetGuid) {
                                            tName = scene.names()[i];
                                            tgtId = scene.entityIds()[i];
                                            break;
                                        }
                                    }
                                }
                                BoxStyle db{}; db.dir = FlexDir::Row; db.justify = Justify::End; db.align = Align::Center;
                                db.widthDip = 130.0f; db.heightDip = 18.0f; db.padX = 3.0f; db.radiusDip = 4.0f;
                                db.borderColor = refDropFocused_ ? palette::kMatCardSel : 0;
                                db.borderWidth = refDropFocused_ ? 1.0f : 0.0f;
                                db.interactive = true;
                                refDropNode = yoga.beginBox(db, kActClnPickTarget);
                                refDropOwner = sel;
                                yoga.addText(truncStr(tName, 16), FontKind::Mono, 14.0f, tgtMix ? palette::kTextDim : palette::kTextEdit);
                                yoga.endBox(); yoga.endBox();

                                const bool tgtIsSpline = tgtId.isValid() && scene.isAlive(tgtId) &&
                                    (scene.kinds()[scene.toDense(tgtId)] == EntityKind::Spline ||
                                     scene.kinds()[scene.toDense(tgtId)] == EntityKind::ParamSpline);
                                if (tgtIsSpline) {
                                    emitAttrNumRow("step",   kClnSplineStep,   cp->splineStep * uSc, 2);
                                    emitAttrNumRow("offset", kClnSplineOffset, cp->splineOffset * uSc, 2);
                                    BoxStyle ar = makeWrapRow();
                                    yoga.beginBox(ar);
                                    yoga.addText("align", FontKind::Mono, 14.0f, palette::kTextDim);
                                    BoxStyle ag = makeBtnGrp(); yoga.beginBox(ag);
                                    yoga.addButton("parallel", kActClnAlignParallel, !alMix && !cp->splineAlignTangent, 14.0f, 4, 1.5f);
                                    yoga.addButton("tangent",  kActClnAlignTangent,  !alMix &&  cp->splineAlignTangent, 14.0f, 4, 1.5f);
                                    yoga.endBox(); yoga.endBox();
                                } else {
                                    emitAttrNumRow("count", kClnCount, static_cast<f64>(cp->effectiveRadialOrObjectCount()), 0);
                                }
                            } else {
                                emitTripleNumRow("count",   kClnCountX, cp->countX, kClnCountY, cp->countY, kClnCountZ, cp->countZ, 0);
                                emitTripleNumRow("spacing", kClnSpaceX, cp->spacing.x * uSc, kClnSpaceY, cp->spacing.y * uSc, kClnSpaceZ, cp->spacing.z * uSc, 1);
                            }

                            // ± x y z header (exact index.html .cloner-random-head!)
                            BoxStyle rh{}; rh.dir = FlexDir::Row; rh.align = Align::Center; rh.justify = Justify::SpaceBetween; rh.heightDip = 18.0f; rh.padTop = 2.0f;
                            yoga.beginBox(rh);
                            yoga.addText("\xC2\xB1", FontKind::Mono, 14.0f, palette::kTextDim);
                            BoxStyle ah{}; ah.dir = FlexDir::Row; ah.gap = 2.0f; yoga.beginBox(ah);
                            auto axCell = [&](const char* ax, u32 col) {
                                BoxStyle c{}; c.dir = FlexDir::Row; c.justify = Justify::End; c.widthDip = 50.0f; c.padRight = 3.0f;
                                yoga.beginBox(c); yoga.addText(ax, FontKind::Mono, 14.0f, col); yoga.endBox();
                            };
                            axCell("x", palette::kAxisX); axCell("y", palette::kAxisY); axCell("z", palette::kAxisZ);
                            yoga.endBox(); yoga.endBox();

                            emitTripleNumRow("pos",   kClnRandPosX, cp->randomPos.x * uSc, kClnRandPosY, cp->randomPos.y * uSc, kClnRandPosZ, cp->randomPos.z * uSc, 1);
                            emitTripleNumRow("angle", kClnRandAngX, cp->randomAngleDeg.x, kClnRandAngY, cp->randomAngleDeg.y, kClnRandAngZ, cp->randomAngleDeg.z, 1);
                            BoxStyle ur{}; ur.dir = FlexDir::Row; ur.align = Align::Center; ur.justify = Justify::SpaceBetween; ur.heightDip = 20.0f;
                            yoga.beginBox(ur);
                            yoga.addText("uniform scale", FontKind::Mono, 14.0f, palette::kTextDim);
                            yoga.addButton(uniMix ? "multiple" : (cp->uniformScale ? "on" : "off"), kActClnUniformTog, !uniMix && cp->uniformScale, 14.0f, 5, 1.5f);
                            yoga.endBox();
                            if (cp->uniformScale) emitAttrNumRow("scale %", kClnRandSclX, cp->randomScale.x, 1);
                            else emitTripleNumRow("scale %", kClnRandSclX, cp->randomScale.x, kClnRandSclY, cp->randomScale.y, kClnRandSclZ, cp->randomScale.z, 1);
                            emitAttrNumRow("seed", kClnSeed, static_cast<f64>(cp->seed), 0);
                        }
                    } else if (k == EntityKind::Instance) {
                        if (const auto* ip = scene.instanceParams(sel)) {
                            const bool srcMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.instanceParams(e); return p ? p->sourceGuid : Guid128{}; });
                            BoxStyle r1{}; r1.dir = FlexDir::Row; r1.align = Align::Center; r1.justify = Justify::SpaceBetween; r1.heightDip = 20.0f;
                            yoga.beginBox(r1);
                            yoga.addText("object", FontKind::Mono, 14.0f, palette::kTextDim);
                            std::string sName = srcMix ? "multiple" : "Drop object";
                            if (!srcMix) {
                                for (u32 i = 0; i < scene.count(); ++i) {
                                    if (scene.guids()[i] == ip->sourceGuid) { sName = scene.names()[i]; break; }
                                }
                            }
                            BoxStyle db{}; db.dir = FlexDir::Row; db.justify = Justify::End; db.align = Align::Center;
                            db.widthDip = 140.0f; db.heightDip = 18.0f; db.padX = 3.0f; db.radiusDip = 4.0f;
                            db.borderColor = refDropFocused_ ? palette::kMatCardSel : 0;
                            db.borderWidth = refDropFocused_ ? 1.0f : 0.0f;
                            db.interactive = true;
                            refDropNode = yoga.beginBox(db, kActInstancePick);
                            refDropOwner = sel;
                            yoga.addText(truncStr(sName, 17), FontKind::Mono, 14.0f, srcMix ? palette::kTextDim : palette::kTextEdit);
                            yoga.endBox(); yoga.endBox();

                            BoxStyle r2{}; r2.dir = FlexDir::Row; r2.align = Align::Center; r2.justify = Justify::SpaceBetween; r2.heightDip = 20.0f;
                            yoga.beginBox(r2);
                            yoga.addText("file", FontKind::Mono, 14.0f, palette::kTextDim);
                            std::string fname = ip->externalFile.empty() ? "Choose file\xE2\x80\xA6" : std::filesystem::path(ip->externalFile).filename().string();
                            yoga.addButton(truncStr(fname, 16), kActBaseHost + static_cast<u32>(EditorHostEvent::LinkExternalInstanceFile), false, 14.0f, 4, 1.5f);
                            yoga.endBox();
                            if (!ip->externalFile.empty()) {
                                BoxStyle r3{}; r3.dir = FlexDir::Row; r3.align = Align::Center; r3.justify = Justify::End; r3.heightDip = 22.0f;
                                yoga.beginBox(r3);
                                yoga.addButton("Reload file", kActBaseHost + static_cast<u32>(EditorHostEvent::ReloadExternalInstances), false, 14.0f, 5, 2);
                                yoga.endBox();
                            }
                        }
                    } else if (k == EntityKind::Target) {
                        if (const auto* tp = scene.targetParams(sel)) {
                            const bool tgtMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.targetParams(e); return p ? p->targetGuid : Guid128{}; });
                            BoxStyle r1{}; r1.dir = FlexDir::Row; r1.align = Align::Center; r1.justify = Justify::SpaceBetween; r1.heightDip = 20.0f;
                            yoga.beginBox(r1);
                            yoga.addText("object", FontKind::Mono, 14.0f, palette::kTextDim);
                            std::string tName = tgtMix ? "multiple" : "Drop object";
                            if (!tgtMix) {
                                for (u32 i = 0; i < scene.count(); ++i) {
                                    if (scene.guids()[i] == tp->targetGuid) { tName = scene.names()[i]; break; }
                                }
                            }
                            BoxStyle db{}; db.dir = FlexDir::Row; db.justify = Justify::End; db.align = Align::Center;
                            db.widthDip = 140.0f; db.heightDip = 18.0f; db.padX = 3.0f; db.radiusDip = 4.0f;
                            db.borderColor = refDropFocused_ ? palette::kMatCardSel : 0;
                            db.borderWidth = refDropFocused_ ? 1.0f : 0.0f;
                            db.interactive = true;
                            refDropNode = yoga.beginBox(db, kActTargetPick);
                            refDropOwner = sel;
                            yoga.addText(truncStr(tName, 17), FontKind::Mono, 14.0f, tgtMix ? palette::kTextDim : palette::kTextEdit);
                            yoga.endBox(); yoga.endBox();
                        }
                    } else if (k == EntityKind::Plant) {
                        if (const auto* pp = scene.plantParams(sel)) {
                            const bool pMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.plantParams(e); return p ? static_cast<int>(p->preset) : 0; });
                            // 2 rows x 8 SVG 32x32 preset icons full-bleed across panel (exact index.html .plant-presets!)
                            BoxStyle pg{}; pg.dir = FlexDir::Column; pg.marginLeft = -4.0f; pg.marginRight = -4.0f;
                            pg.marginTop = 3.0f; pg.marginBottom = 3.0f; pg.flexShrink = 0.0f;
                            yoga.beginBox(pg);
                            for (u32 rowI = 0; rowI < 2; ++rowI) {
                                BoxStyle prow{}; prow.dir = FlexDir::Row; prow.heightDip = 32.0f; prow.flexShrink = 0.0f;
                                yoga.beginBox(prow);
                                for (u32 colI = 0; colI < 8; ++colI) {
                                    const u32 idx = rowI * 8u + colI;
                                    const auto& btn = kPlantPresetButtons[idx];
                                    yoga.addIconButton(btn.icon, kActPlantPresetBase + static_cast<u32>(btn.preset),
                                                       !pMix && pp->preset == btn.preset, 32.0f, 32.0f, 4.0f);
                                }
                                yoga.endBox();
                            }
                            yoga.endBox();
                            emitAttrNumRow("seed",         kPlantSeed,    static_cast<f64>(pp->seed), 0);
                            emitAttrNumRow("day of year",  kPlantDay,     pp->dayOfYear, 0);
                            emitAttrNumRow("growth",       kPlantGrowth,  pp->growth, 1);
                            emitAttrNumRow("density",      kPlantDensity, pp->density, 1);
                            emitAttrNumRow("Crease Angle", kMeshCreaseDeg, state.selectedCreaseDeg, 2);
                        }
                    } else if (k == EntityKind::Camera) {
                        if (const auto* cp = scene.cameraParams(sel)) {
                            auto normEnv = [](const std::string& s) -> int {
                                std::string lo; lo.reserve(s.size());
                                for (char c : s) lo.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
                                if (lo == "off") return 1;
                                if (lo == "image") return 2;
                                return 0;
                            };
                            const bool ptMix  = isChoiceMixed([&](EntityId e) { const auto* p = scene.cameraParams(e); return p ? p->usePathTracer : true; });
                            const bool rtMix  = isChoiceMixed([&](EntityId e) { const auto* p = scene.cameraParams(e); return p ? p->realtime : false; });
                            const bool navMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.cameraParams(e); return p ? p->realtimeDuringNav : false; });
                            const bool envMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.cameraParams(e); return p ? normEnv(p->environment) : 0; });
                            const int  envVal = normEnv(cp->environment);

                            // Resolution x / y
                            BoxStyle rr{}; rr.dir = FlexDir::Row; rr.align = Align::Center; rr.justify = Justify::SpaceBetween; rr.heightDip = 20.0f;
                            yoga.beginBox(rr);
                            {
                                BoxStyle lb{}; lb.dir = FlexDir::Row; lb.align = Align::Center; lb.heightDip = 20.0f;
                                lb.interactive = true; lb.blocksViewportInput = true;
                                yoga.beginBox(lb, kActNumScrubBase + kCamResX);
                                yoga.addText("resolution", FontKind::Mono, 14.0f, palette::kTextDim);
                                yoga.endBox();
                            }
                            BoxStyle rg{}; rg.dir = FlexDir::Row; rg.gap = 3.0f; yoga.beginBox(rg);
                            const u32 rf[2] = {kCamResX, kCamResY};
                            const f64 rv[2] = {static_cast<f64>(cp->resX), static_cast<f64>(cp->resY)};
                            for (int i = 0; i < 2; ++i) {
                                const bool ed    = (editFieldId_ == rf[i]);
                                const bool mixed = !ed && isAttrFieldMixed(scene, rf[i], state);
                                const bool showM = (ed && editFieldMixedBlank_ && editBuffer_.empty()) || mixed;
                                BoxStyle inp{}; inp.dir = FlexDir::Row; inp.align = Align::Center; inp.justify = Justify::End;
                                inp.widthDip = 58.0f; inp.heightDip = 18.0f; inp.padX = 3.0f; inp.radiusDip = 4.0f;
                                inp.bgColor = ed ? packRgba8(0x11, 0x11, 0x11, 255) : 0; inp.hoverBgColor = 0;
                                inp.borderColor = ed ? palette::kMatCardSel : 0; inp.borderWidth = ed ? 1.0f : 0.0f;
                                inp.interactive = true; inp.blocksViewportInput = true;
                                const u32 nId = yoga.beginBox(inp, kActNumEditBase + rf[i]);
                                if (ed) activeNumEditNode = nId;
                                if (showM) yoga.addText("multiple", FontKind::Mono, 14.0f, palette::kTextDim);
                                else yoga.addText(ed ? editBuffer_ : fmtCompact(rv[i], 0), FontKind::Mono, 14.0f, ed ? packRgba8(255, 255, 255, 255) : palette::kTextEdit);
                                yoga.endBox();
                            }
                            yoga.endBox(); yoga.endBox();

                            emitAttrNumRow("samples", kCamSamples, static_cast<f64>(cp->samples), 0);

                            BoxStyle r2 = makeWrapRow();
                            yoga.beginBox(r2);
                            yoga.addText("renderer", FontKind::Mono, 14.0f, palette::kTextDim);
                            BoxStyle bg = makeBtnGrp(); yoga.beginBox(bg);
                            yoga.addButton("Path tracer", kActCamRendererPT, !ptMix &&  cp->usePathTracer, 14.0f, 4, 1.5f);
                            yoga.addButton("Viewport",    kActCamRendererVP, !ptMix && !cp->usePathTracer, 14.0f, 4, 1.5f);
                            yoga.endBox(); yoga.endBox();

                            BoxStyle r3{}; r3.dir = FlexDir::Row; r3.align = Align::Center; r3.justify = Justify::SpaceBetween; r3.heightDip = 20.0f;
                            yoga.beginBox(r3);
                            yoga.addText("realtime", FontKind::Mono, 14.0f, palette::kTextDim);
                            yoga.addButton(rtMix ? "multiple" : (cp->realtime ? "on" : "off"), kActCamRealtimeTog, !rtMix && cp->realtime, 14.0f, 5, 1.5f);
                            yoga.endBox();

                            BoxStyle r3n = makeWrapRow(20.0f);
                            yoga.beginBox(r3n);
                            yoga.addText("realtime during navigation", FontKind::Mono, 14.0f, palette::kTextDim);
                            yoga.addButton(navMix ? "multiple" : (cp->realtimeDuringNav ? "on" : "off"), kActCamNavRtTog, !navMix && cp->realtimeDuringNav, 14.0f, 5, 1.5f);
                            yoga.endBox();

                            BoxStyle r4 = makeWrapRow();
                            yoga.beginBox(r4);
                            yoga.addText("environment", FontKind::Mono, 14.0f, palette::kTextDim);
                            BoxStyle eg = makeBtnGrp(); yoga.beginBox(eg);
                            yoga.addButton("off",     kActCamEnvOff,     !envMix && envVal == 1, 14.0f, 4, 1.5f);
                            yoga.addButton("default", kActCamEnvDefault, !envMix && envVal == 0, 14.0f, 4, 1.5f);
                            yoga.addButton("image",   kActCamEnvImage,   !envMix && envVal == 2, 14.0f, 4, 1.5f);
                            yoga.endBox(); yoga.endBox();

                            BoxStyle r5 = makeWrapRow();
                            yoga.beginBox(r5);
                            const bool isActiveCam = (sel == state.activeCameraEntity);
                            std::string renderLbl = "render";
                            if (isActiveCam && state.exportActive) {
                                renderLbl = std::to_string(std::min<u32>(state.exportPct, 99u)) + "%";
                            } else if (isActiveCam && state.ptStatus.accumulatedSpp > 0u && cp->samples > 0u &&
                                       state.ptStatus.accumulatedSpp < cp->samples) {
                                const u32 pct = std::min<u32>(99u, (state.ptStatus.accumulatedSpp * 100u) / cp->samples);
                                renderLbl = std::to_string(pct) + "%";
                            }
                            yoga.addText(renderLbl, FontKind::Mono, 14.0f, palette::kTextDim);
                            BoxStyle rg2 = makeBtnGrp(); yoga.beginBox(rg2);
                            const bool stopView  = state.exportActive && state.exportKind == 1u;
                            const bool stopImage = state.exportActive && state.exportKind == 2u;
                            const bool stopVideo = state.exportActive && state.exportKind == 3u;
                            yoga.addButton(stopView  ? "stop" : "view",
                                           kActBaseHost + static_cast<u32>(stopView ? EditorHostEvent::CameraCancelExport : EditorHostEvent::CameraExportViewPng),
                                           stopView, 14.0f, 4, 1.5f);
                            yoga.addButton(stopImage ? "stop" : "image",
                                           kActBaseHost + static_cast<u32>(stopImage ? EditorHostEvent::CameraCancelExport : EditorHostEvent::CameraRenderPng),
                                           stopImage, 14.0f, 4, 1.5f);
                            yoga.addButton(stopVideo ? "stop" : "video",
                                           kActBaseHost + static_cast<u32>(stopVideo ? EditorHostEvent::CameraCancelExport : EditorHostEvent::CameraRenderVideo),
                                           stopVideo, 14.0f, 4, 1.5f);
                            yoga.endBox(); yoga.endBox();
                        }
                    } else if (k == EntityKind::Light) {
                        if (const auto* lp = scene.lightParams(sel)) {
                            emitAttrNumRow("intensity",     kLightInt,  static_cast<f64>(lp->intensity) * 100.0, 1);
                            emitAttrNumRow("temperature K", kLightTemp, static_cast<f64>(lp->temperatureK), 0);
                            emitAttrNumRow("angular size",  kLightRad,  lp->radius, 1);
                        }
                    } else if (k == EntityKind::StockAsset) {
                        if (const auto* sap = scene.stockAssetParams(sel)) {
                            if (sap->kind == "car") {
                                const bool cpMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.stockAssetParams(e); return p ? p->preset : std::string{}; });
                                BoxStyle cr{}; cr.dir = FlexDir::Row; cr.align = Align::Center; cr.justify = Justify::SpaceBetween; cr.heightDip = 20.0f;
                                yoga.beginBox(cr);
                                yoga.addText("color preset", FontKind::Mono, 14.0f, palette::kTextDim);
                                yoga.addButton(cpMix ? "multiple" : sap->preset, kActStockCarPresetCyc, false, 14.0f, 5, 1.5f);
                                yoga.endBox();
                            } else if (sap->kind == "human") {
                                const bool tMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.stockAssetParams(e); return p ? p->preset : std::string{}; });
                                const bool pMix = isChoiceMixed([&](EntityId e) { const auto* p = scene.stockAssetParams(e); return p ? p->pose : std::string{}; });
                                BoxStyle r1 = makeWrapRow();
                                yoga.beginBox(r1);
                                yoga.addText("type", FontKind::Mono, 14.0f, palette::kTextDim);
                                BoxStyle g1 = makeBtnGrp(); yoga.beginBox(g1);
                                yoga.addButton("man",   kActStockHumanMan,   !tMix && sap->preset == "man", 14.0f, 5, 1.5f);
                                yoga.addButton("woman", kActStockHumanWoman, !tMix && sap->preset != "man", 14.0f, 5, 1.5f);
                                yoga.endBox(); yoga.endBox();

                                BoxStyle r2 = makeWrapRow();
                                yoga.beginBox(r2);
                                yoga.addText("pose", FontKind::Mono, 14.0f, palette::kTextDim);
                                BoxStyle g2 = makeBtnGrp(); yoga.beginBox(g2);
                                yoga.addButton("stand", kActStockHumanStand, !pMix && sap->pose == "stand", 14.0f, 4.5f, 1.5f);
                                yoga.addButton("sit",   kActStockHumanSit,   !pMix && sap->pose == "sit",   14.0f, 4.5f, 1.5f);
                                yoga.addButton("walk",  kActStockHumanWalk,  !pMix && sap->pose == "walk",  14.0f, 4.5f, 1.5f);
                                yoga.endBox(); yoga.endBox();
                            }
                        }
                        emitAttrNumRow("Crease Angle", kMeshCreaseDeg, state.selectedCreaseDeg, 2);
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
                me.dir        = FlexDir::Column;
                me.padX       = 4.0f;
                me.padY       = 3.0f;
                me.flexShrink = 0.0f;
                panelContentNode = yoga.beginBox(me);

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
                            bool hslTr = false, hslKy = false;
                            resolveFieldAnimState(scene, hslFids[i], hslTr, hslKy);
                            const u32 hslLabCol = hslKy ? palette::kAnimKeyed : (hslTr ? palette::kAnimTrack : palette::kTextDim);
                            const u32 hslValCol = hslKy ? palette::kAnimKeyed : (hslTr ? palette::kAnimTrack : palette::kTextEdit);
                            BoxStyle r{};
                            r.dir       = FlexDir::Row;
                            r.align     = Align::Center;
                            r.heightDip = 16.0f;
                            r.gap       = 4.0f;
                            yoga.beginBox(r);

                            BoxStyle lb{}; lb.widthDip = 12.0f; lb.heightDip = 16.0f; lb.interactive = true;
                            yoga.beginBox(lb, kActNumScrubBase + hslFids[i]);
                            yoga.addText(kHslLabs[i], FontKind::Mono, 14.0f, hslLabCol);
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
                            inp.hoverBgColor = 0;
                            inp.borderColor = ed ? palette::kMatCardSel : 0;
                            inp.borderWidth = ed ? 1.0f : 0.0f;
                            inp.interactive = true;
                            inp.blocksViewportInput = true;
                            const u32 nId = yoga.beginBox(inp, kActNumEditBase + hslFids[i]);
                            if (ed) activeNumEditNode = nId;
                            yoga.addText(ed ? editBuffer_ : fmtCompact(hslVals[i], 1),
                                         FontKind::Mono, 14.0f, ed ? packRgba8(255, 255, 255, 255) : hslValCol);
                            yoga.endBox();

                            yoga.endBox();
                        }
                        yoga.endBox();
                    }
                    yoga.endBox(); // top
                }

                // Bottom section: top 3 rows share width with right-aligned 105x48 7x3 PAL color grid!
                {
                    BoxStyle topP{};
                    topP.dir        = FlexDir::Row;
                    topP.justify    = Justify::SpaceBetween;
                    topP.align      = Align::Start;
                    topP.padTop     = 7.0f;
                    topP.flexShrink = 0.0f;
                    yoga.beginBox(topP);

                    // Left 3 rows (Emissive, Roughness, Metalness)
                    BoxStyle lp3{};
                    lp3.dir      = FlexDir::Column;
                    lp3.gap      = 3.0f;
                    lp3.flexShrink = 0.0f;
                    yoga.beginBox(lp3);

                    auto emitMatTexSlotBtn = [&](u32 mapSlot) {
                        const u32 aIdx = mat.mapAssets[mapSlot];
                        const u32 srv  = (aIdx != kInvalidU32) ? matSys.textureSrvForAsset(scene, aIdx) : kInvalidU32;
                        BoxStyle tb{};
                        tb.widthDip     = 18.0f;
                        tb.heightDip    = 16.0f;
                        tb.flexShrink   = 0.0f;
                        tb.bgColor      = packRgba8(0x29, 0x29, 0x29, 255);
                        tb.hoverBgColor = packRgba8(0x3A, 0x3A, 0x3A, 255);
                        tb.borderColor  = (aIdx != kInvalidU32) ? packRgba8(0x44, 0x44, 0x44, 255) : 0;
                        tb.borderWidth  = (aIdx != kInvalidU32) ? 1.0f : 0.0f;
                        tb.textureSrv   = srv;
                        tb.hasIcon      = (srv == kInvalidU32);
                        tb.icon         = IconId::TexLoadSmall;
                        tb.interactive  = true;
                        tb.blocksViewportInput = true;
                        matTexSlotNodes[mapSlot] = yoga.beginBox(tb, kActMatSlotBase + mapSlot);
                        yoga.endBox();
                    };

                    auto emitMatParamRow = [&](u32 mapSlot, const char* label, u32 fieldId, f64 val, int dec, bool wide, bool showNormalY = false) {
                        bool mTr = false, mKy = false;
                        resolveFieldAnimState(scene, fieldId, mTr, mKy);
                        const u32 mLabCol = mKy ? palette::kAnimKeyed : (mTr ? palette::kAnimTrack : palette::kTextDim);
                        const u32 mValCol = mKy ? palette::kAnimKeyed : (mTr ? palette::kAnimTrack : palette::kTextEdit);
                        BoxStyle r{};
                        r.dir        = FlexDir::Row;
                        r.align      = Align::Center;
                        r.heightDip  = 16.0f;
                        r.gap        = 2.0f;
                        r.flexShrink = 0.0f;
                        yoga.beginBox(r);

                        if (mapSlot != kInvalidU32) {
                            emitMatTexSlotBtn(mapSlot);
                        }

                        const f32 labWidth = (mapSlot == kInvalidU32) ? 117.0f : (wide ? 97.0f : 71.0f);
                        BoxStyle lb{};
                        lb.dir        = FlexDir::Row;
                        lb.align      = Align::Center;
                        lb.widthDip   = labWidth;
                        lb.heightDip  = 16.0f;
                        lb.flexShrink = 0.0f;
                        lb.interactive = true;
                        lb.blocksViewportInput = true;
                        yoga.beginBox(lb, kActNumScrubBase + fieldId);
                        yoga.addText(label, FontKind::Mono, 14.0f, mLabCol);
                        if (showNormalY) {
                            const bool hasNorm = (mat.mapAssets[kMapNormal] != kInvalidU32);
                            BoxStyle ny{};
                            ny.posLeftDip   = 52.0f;
                            ny.posTopDip    = 0.0f;
                            ny.dir          = FlexDir::Row;
                            ny.align        = Align::Center;
                            ny.justify      = Justify::Center;
                            ny.widthDip     = 21.0f;
                            ny.heightDip    = 16.0f;
                            ny.bgColor      = packRgba8(0x29, 0x29, 0x29, 255);
                            ny.hoverBgColor = hasNorm ? packRgba8(0x3A, 0x3A, 0x3A, 255) : 0;
                            ny.interactive  = hasNorm;
                            ny.blocksViewportInput = hasNorm;
                            yoga.beginBox(ny, hasNorm ? kActMatNormalY : 0u);
                            yoga.addText((hasNorm && mat.normalY < 0.0) ? "\xE2\x88\x92Y" : "+Y",
                                         FontKind::Mono, 14.0f, hasNorm ? palette::kTextEdit : palette::kTextDim);
                            yoga.endBox();
                        }
                        yoga.endBox();

                        const bool ed = (editFieldId_ == fieldId);
                        BoxStyle inp{};
                        inp.dir         = FlexDir::Row;
                        inp.align       = Align::Center;
                        inp.justify     = Justify::End;
                        inp.widthDip    = 48.0f;
                        inp.heightDip   = 16.0f;
                        inp.padX        = 3.0f;
                        inp.radiusDip   = 4.0f;
                        inp.flexShrink  = 0.0f;
                        inp.bgColor     = ed ? packRgba8(0x11, 0x11, 0x11, 255) : 0;
                        inp.hoverBgColor = 0;
                        inp.borderColor = ed ? palette::kMatCardSel : 0;
                        inp.borderWidth = ed ? 1.0f : 0.0f;
                        inp.interactive = true;
                        inp.blocksViewportInput = true;
                        const u32 nId = yoga.beginBox(inp, kActNumEditBase + fieldId);
                        if (ed) { activeNumEditNode = nId; activeNumEditPadDip = 3.0f; }
                        yoga.addText(ed ? editBuffer_ : fmtCompact(val, dec),
                                     FontKind::Mono, 14.0f, ed ? packRgba8(255, 255, 255, 255) : mValCol);
                        yoga.endBox();

                        yoga.endBox();
                    };

                    emitMatParamRow(kMapEmission, "Emissive",  kMatEmm,   mat.emm,   1, false);
                    emitMatParamRow(kMapRough,    "Roughness", kMatRough, mat.rough, 1, false);
                    emitMatParamRow(kMapMetal,    "Metalness", kMatMetal, mat.metal, 1, false);
                    yoga.endBox();

                    // Right 7x3 PAL quick color swatch grid (105 x 48 dip, #fff hover inset border!)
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
                        sw.widthDip         = 15.0f;
                        sw.heightDip        = 16.0f;
                        sw.flexShrink       = 0.0f;
                        sw.bgColor          = packRgba8Float(rgb.x, rgb.y, rgb.z, 1.0f);
                        sw.hoverBgColor     = sw.bgColor;
                        sw.hoverBorderColor = packRgba8(255, 255, 255, 255);
                        sw.hoverBorderWidth = 1.0f;
                        sw.interactive      = true;
                        sw.blocksViewportInput = true;
                        yoga.beginBox(sw, kActMatPalBase + pi);
                        yoga.endBox();
                    }
                    yoga.endBox();

                    yoga.endBox(); // topP

                    // Remaining Material Editor rows (exact HTML order & UV-gated AO!)
                    bool matHasUv = false;
                    {
                        const auto& mIdxs = scene.meshIndices();
                        const auto& matIds = scene.materialIds();
                        const auto& eids = scene.entityIds();
                        const u32 matSz = static_cast<u32>(scene.materials().size());
                        for (u32 si = 0; si < scene.count() && !matHasUv; ++si) {
                            const u32 mi = mIdxs[si];
                            if (mi >= meshes.size() || !meshes[mi].hasAuthoredUv || meshes[mi].uvs.empty()) continue;
                            EntityId cur = eids[si];
                            u32 guard = 0;
                            while (cur.isValid() && scene.isAlive(cur) && guard++ < scene.count()) {
                                const u32 csl = scene.toDense(cur);
                                const auto* fts = scene.materialTags(cur);
                                const bool hasFaceTags = (fts && !fts->empty());
                                const bool hasBaseMat  = (matIds[csl] != kInvalidU32 && matIds[csl] < matSz);
                                const u32 cmi = mIdxs[csl];
                                const bool hasPal = (cmi < meshes.size() && !meshes[cmi].materialPalette.empty());
                                if (hasBaseMat || hasFaceTags || hasPal) {
                                    if (hasBaseMat && matIds[csl] == activeMaterial_) matHasUv = true;
                                    if (hasFaceTags) {
                                        for (const auto& tg : *fts) if (tg.materialId == activeMaterial_) matHasUv = true;
                                    }
                                    if (hasPal) {
                                        for (u32 pm : meshes[cmi].materialPalette) if (pm == activeMaterial_) matHasUv = true;
                                    }
                                    break;
                                }
                                cur = scene.parentOf(cur);
                            }
                        }
                    }

                    BoxStyle restP{};
                    restP.dir    = FlexDir::Column;
                    restP.padTop = 3.0f;
                    restP.gap    = 3.0f;
                    yoga.beginBox(restP);
                    emitMatParamRow(kMapOpacity,    "Transparency", kMatOpac,     mat.opac,      1, true);
                    emitMatParamRow(kMapNormal,     "Normal",       kMatBump,     mat.bump,      1, true, true);
                    if (matHasUv) {
                        BoxStyle aoRow{};
                        aoRow.dir        = FlexDir::Row;
                        aoRow.align      = Align::Center;
                        aoRow.heightDip  = 16.0f;
                        aoRow.gap        = 2.0f;
                        aoRow.flexShrink = 0.0f;
                        yoga.beginBox(aoRow);
                        emitMatTexSlotBtn(kMapAo);
                        BoxStyle aol{}; aol.dir = FlexDir::Row; aol.align = Align::Center; aol.widthDip = 97.0f; aol.heightDip = 16.0f;
                        yoga.beginBox(aol);
                        yoga.addText("AO", FontKind::Mono, 14.0f, palette::kTextDim);
                        yoga.endBox();
                        yoga.endBox();
                    }
                    emitMatParamRow(kInvalidU32,    "IOR",          kMatIor,      mat.ior,       3, true);
                    emitMatParamRow(kInvalidU32,    "SSS",          kMatSss,      mat.sss,       1, true);
                    emitMatParamRow(kInvalidU32,    "SSS radius",   kMatSssRad,   mat.sssRadius, 3, true);
                    yoga.endBox();
                }

                yoga.endBox();
            }

            // -----------------------------------------------------------------
            // TAB 3: Materials Shelf (#materialsPanel — checkered, 63x82 outer / 53x53 sphere!)
            // -----------------------------------------------------------------
            else if (activeTab_ == PanelTab::Materials) {
                BoxStyle ml{};
                ml.dir        = FlexDir::Row;
                ml.wrap       = true;
                ml.align      = Align::Start;
                ml.padX       = 2.0f;
                ml.padY       = 2.0f;
                ml.flexShrink = 0.0f;
                panelContentNode = yoga.beginBox(ml);

                const auto& mats = scene.materials();
                for (u32 mi = 0; mi < static_cast<u32>(mats.size()); ++mi) {
                    if (scene.isDefaultMaterial(mi)) continue;
                    const bool selM = selectedMaterials_.contains(mi) ||
                                      (selectedMaterials_.empty() && mi == activeMaterial_);
                    const bool renM = (textEditMode_ == TextEditMode::RenameMaterial &&
                                       ((renameMatIdx_ < mats.size()) ? (renameMatIdx_ == mi) : (activeMaterial_ == mi)));
                    BoxStyle card{};
                    card.dir                 = FlexDir::Column;
                    card.align               = Align::Center;
                    card.widthDip            = 63.0f;
                    card.heightDip           = 82.0f;
                    card.padX                = 2.0f;
                    card.padY                = 2.0f;
                    card.radiusDip           = 5.0f;
                    card.flexShrink          = 0.0f;
                    card.bgColor             = 0;
                    card.hoverBgColor        = packRgba8(0x33, 0x33, 0x33, 255);
                    card.borderColor         = selM ? palette::kMatCardSel : 0;
                    card.borderWidth         = selM ? 1.0f : 0.0f;
                    card.interactive         = true;
                    card.blocksViewportInput = true;
                    const u32 cNode = yoga.beginBox(card, kActMatCardBase + mi);
                    matCardBoxNodes.emplace_back(mi, cNode);

                    BoxStyle sph{};
                    sph.widthDip   = 53.0f;
                    sph.heightDip  = 53.0f;
                    sph.flexShrink = 0.0f;
                    const u32 sNode = yoga.beginBox(sph);
                    matCardSphereNodes.emplace_back(mi, sNode);
                    yoga.endBox();

                    BoxStyle nm{};
                    nm.dir = FlexDir::Row; nm.align = Align::Center; nm.justify = Justify::Center;
                    nm.marginTop = 3.0f; nm.widthDip = 50.0f; nm.heightDip = 20.0f;
                    nm.clipChildren = true;
                    nm.bgColor      = renM ? packRgba8(0x11, 0x11, 0x11, 255) : 0;
                    nm.borderColor  = renM ? palette::kMatCardSel : 0;
                    nm.borderWidth  = renM ? 1.0f : 0.0f;
                    nm.interactive  = true;
                    nm.blocksViewportInput = true;
                    const u32 nmNode = yoga.beginBox(nm, kActMatCardRenameBase + mi);
                    matCardNameNodes.emplace_back(mi, nmNode);
                    if (renM) activeTextEditNode = nmNode;
                    yoga.addText(renM ? (textEditBuffer_ + "_") : truncStr(mats[mi].name, 6),
                                 FontKind::Mono, 14.0f, renM ? packRgba8(255, 255, 255, 255) : palette::kTextDim);
                    yoga.endBox();

                    yoga.endBox();
                }
                yoga.endBox();
            }

            // -----------------------------------------------------------------
            // TAB 4: Textures Library (#texturesPanel — flush 4 x 64x64 drag-only grid!)
            // -----------------------------------------------------------------
            else if (activeTab_ == PanelTab::Textures) {
                BoxStyle tg{};
                tg.dir        = FlexDir::Row;
                tg.wrap       = true;
                tg.flexShrink = 0.0f;
                panelContentNode = yoga.beginBox(tg);

                u32 cardIdx = 0;
                // Collect built-in texture filenames so scene assets loaded from built-ins do not create duplicate cards!
                std::unordered_set<std::string> builtinLowerNames;
                if (!state.texturesRootDir.empty()) {
                    for (const char* fname : kBuiltinTextureFiles) {
                        std::string lf = fname;
                        for (char& ch : lf) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                        builtinLowerNames.insert(std::move(lf));
                    }
                }
                // 1. Live / session scene texture assets (skip explicitly pruned cards and built-in duplicates)
                for (u32 ai = 0; ai < static_cast<u32>(scene.textureAssets().size()); ++ai) {
                    const auto& asset = scene.textureAssets()[ai];
                    if (scene.isTextureCardHidden(asset.uid)) continue;
                    if (!asset.path.empty() && !builtinLowerNames.empty()) {
                        std::string lf = std::filesystem::path(asset.path).filename().string();
                        for (char& ch : lf) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                        if (builtinLowerNames.contains(lf)) continue;
                    }
                    const u32 srv = matSys.textureSrvForAsset(scene, ai);
                    if (srv == kInvalidU32) continue;
                    const bool onT = (selectedTexCardIdx_ == cardIdx);
                    BoxStyle tc{};
                    tc.widthDip            = 64.0f;
                    tc.heightDip           = 64.0f;
                    tc.flexShrink          = 0.0f;
                    tc.textureSrv          = srv;
                    tc.borderColor         = onT ? palette::kTabTopLine : 0;
                    tc.borderWidth         = onT ? 1.0f : 0.0f;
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
                        const bool onT = (selectedTexCardIdx_ == cardIdx);
                        BoxStyle tc{};
                        tc.widthDip            = 64.0f;
                        tc.heightDip           = 64.0f;
                        tc.flexShrink          = 0.0f;
                        tc.textureSrv          = srv;
                        tc.bgColor             = packRgba8(0x20, 0x20, 0x20, 255);
                        tc.hoverBgColor        = packRgba8(0x30, 0x30, 0x30, 255);
                        tc.borderColor         = onT ? palette::kTabTopLine : 0;
                        tc.borderWidth         = onT ? 1.0f : 0.0f;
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
            // TAB 5: Plugins (#pluginsPanel — exact HTML 8-column 32x32 icon grid!)
            // -----------------------------------------------------------------
            else if (activeTab_ == PanelTab::Plugins) {
                static constexpr std::array<IconId, 11> kPluginGridIcons = {
                    IconId::Plugin3dPrinter,
                    IconId::PluginAtomic,
                    IconId::PluginMill,
                    IconId::PluginThermal,
                    IconId::PluginStructural,
                    IconId::PluginCircuit,
                    IconId::PluginCfd,
                    IconId::PluginMagneto,
                    IconId::PluginCut,
                    IconId::PluginRf,
                    IconId::PluginOptics,
                };
                BoxStyle pg{};
                pg.dir  = FlexDir::Row;
                pg.wrap = true;
                yoga.beginBox(pg);
                for (u32 ti = 0; ti < static_cast<u32>(kPluginGridIcons.size()); ++ti) {
                    BoxStyle item{};
                    item.widthDip            = 32.0f;
                    item.heightDip           = 32.0f;
                    item.flexShrink          = 0.0f;
                    item.bgColor             = 0;
                    item.hoverBgColor        = packRgba8(0x3A, 0x3A, 0x3A, 255);
                    item.interactive         = true;
                    item.blocksViewportInput = true;
                    item.hasIcon             = true;
                    item.icon                = kPluginGridIcons[ti];
                    yoga.beginBox(item, kActPluginToggleBase + ti);
                    yoga.endBox();
                }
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
            yoga.addIconButton(IconId::Square, kActToggleUv,                                                       state.uvProjectionMode,  32, 32, 6);
            yoga.endBox();
        }

        // === 4.8 #timeline (30dip compact row matching index.html!) ===
        {
            const auto& tl = scene.animation().timeline();
            if (!tl.playing) {
                playbackSpeed_        = 1.0;
                lastPlaybackClockSec_ = -1.0;
                lastPlaybackFrame_    = tl.currentFrame;
            } else {
                if (lastPlaybackClockSec_ >= 0.0) {
                    const f64 dtPlay = nowSec - lastPlaybackClockSec_;
                    const f64 dFrm   = std::abs(tl.currentFrame - lastPlaybackFrame_);
                    if (dtPlay > 0.02 && dFrm > 1e-6) {
                        const f64 ratio = dFrm / (dtPlay * std::max(tl.fps, 1.0));
                        const f64 clamped = std::clamp(ratio, 0.01, 1.0);
                        playbackSpeed_ = playbackSpeed_ * 0.65 + clamped * 0.35;
                        lastPlaybackClockSec_ = nowSec;
                        lastPlaybackFrame_    = tl.currentFrame;
                    }
                } else {
                    playbackSpeed_        = 1.0;
                    lastPlaybackClockSec_ = nowSec;
                    lastPlaybackFrame_    = tl.currentFrame;
                }
            }
            std::string speedLbl = "frame";
            if (tl.playing) {
                if (playbackSpeed_ < 0.95) {
                    char sb[24];
                    std::snprintf(sb, sizeof(sb), "%.2f\xC3\x97", playbackSpeed_);
                    speedLbl = sb;
                } else {
                    speedLbl = "1\xC3\x97";
                }
            }

            BoxStyle tlb{};
            tlb.dir        = FlexDir::Row;
            tlb.align      = Align::Center;
            tlb.heightDip  = 30.0f;
            tlb.padLeft    = 2.0f;
            tlb.flexShrink = 0.0f;
            timelineRowNode = yoga.beginBox(tlb);

            {
                BoxStyle lb{}; lb.dir = FlexDir::Row; lb.align = Align::Center; lb.minWidthDip = 40.0f; lb.heightDip = 20.0f;
                lb.interactive = true; lb.blocksViewportInput = true;
                yoga.beginBox(lb, kActNumScrubBase + kTlCurFrame);
                yoga.addText(speedLbl, FontKind::Mono, 14.0f, palette::kTextDim);
                yoga.endBox();
            }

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
                inp.hoverBgColor = 0;
                inp.interactive = true;
                inp.blocksViewportInput = true;
                const u32 nId = yoga.beginBox(inp, kActNumEditBase + fid);
                if (ed) activeNumEditNode = nId;
                yoga.addText(ed ? editBuffer_ : fmtCompact(val, 0), FontKind::Mono, 14.0f, palette::kTextEdit);
                yoga.endBox();
            };

            tlInput(kTlCurFrame, tl.currentFrame);
            {
                BoxStyle sep{}; sep.dir = FlexDir::Row; sep.align = Align::Center; sep.marginLeft = 1.0f; sep.marginRight = 1.0f;
                yoga.beginBox(sep);
                yoga.addText("/", FontKind::Mono, 14.0f, palette::kTextDim);
                yoga.endBox();
            }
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

        // === 4.9 #units (20dip row: unit − mm +  rescale − +) ===
        {
            BoxStyle ur{};
            ur.dir        = FlexDir::Row;
            ur.align      = Align::Center;
            ur.heightDip  = 20.0f;
            ur.padX       = 4.0f;
            ur.padY       = 2.0f;
            ur.gap        = 8.0f;
            ur.flexShrink = 0.0f;
            yoga.beginBox(ur);

            auto uBtn = [&](const char* txt, u32 act) {
                BoxStyle b{};
                b.dir = FlexDir::Row; b.align = Align::Center; b.justify = Justify::Center;
                b.widthDip = 16.0f; b.heightDip = 16.0f; b.radiusDip = 3.0f; b.flexShrink = 0.0f;
                b.hoverBgColor = palette::kBgHover; b.interactive = true; b.blocksViewportInput = true;
                yoga.beginBox(b, act);
                yoga.addText(txt, FontKind::Mono, 14.0f, palette::kTextEdit);
                yoga.endBox();
            };

            BoxStyle g1{}; g1.dir = FlexDir::Row; g1.align = Align::Center; g1.gap = 2.0f;
            yoga.beginBox(g1);
            yoga.addText("unit", FontKind::Mono, 14.0f, palette::kTextDim);
            uBtn("\xE2\x88\x92", kActUnitDec);
            BoxStyle uv{}; uv.dir = FlexDir::Row; uv.justify = Justify::Center; uv.minWidthDip = 26.0f;
            yoga.beginBox(uv);
            yoga.addText(displayUnitSuffix(displayUnit_), FontKind::Mono, 14.0f, palette::kTextEdit);
            yoga.endBox();
            uBtn("+", kActUnitInc);
            yoga.endBox();

            BoxStyle g2{}; g2.dir = FlexDir::Row; g2.align = Align::Center; g2.gap = 2.0f;
            yoga.beginBox(g2);
            yoga.addText("rescale", FontKind::Mono, 14.0f, palette::kTextDim);
            uBtn("\xE2\x88\x92", kActBaseHost + static_cast<u32>(EditorHostEvent::RescaleDown));
            uBtn("+", kActBaseHost + static_cast<u32>(EditorHostEvent::RescaleUp));
            yoga.endBox();

            yoga.endBox();
        }

        // === 4.10 #hud (Coordinate Manager: position | rotation | size + x/y/z!) ===
        {
            BoxStyle hud{};
            hud.dir        = FlexDir::Column;
            hud.padTop     = 2.0f;
            hud.padLeft    = 1.0f;
            hud.padRight   = 1.0f;
            hud.padBottom  = 1.0f;
            hud.gap        = 2.0f;
            hud.flexShrink = 0.0f;
            hudNode = yoga.beginBox(hud);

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

            auto groupAnimState = [&](int grp, bool& outTracked, bool& outKeyed) {
                outTracked = false;
                outKeyed   = false;
                if (!hasSel) return;
                const AnimChannelKind base = (grp == 0) ? AnimChannelKind::PosX
                                           : (grp == 1) ? AnimChannelKind::RotX
                                                        : AnimChannelKind::SclX;
                for (int c = 0; c < 3; ++c) {
                    const auto* tr = scene.animation().findTrack(selGuid, static_cast<AnimChannelKind>(static_cast<u32>(base) + c));
                    if (!tr || tr->keys.empty()) continue;
                    outTracked = true;
                    if (tr->hasKeyNear(curFrame)) outKeyed = true;
                }
            };

            // Header row: position | rotation | size (interactive [role=button] pill ONLY when animated!)
            BoxStyle hdr{};
            hdr.dir       = FlexDir::Row;
            hdr.align     = Align::Center;
            hdr.heightDip = 20.0f;
            hdr.gap       = 2.0f;
            yoga.beginBox(hdr);
            BoxStyle sp{}; sp.widthDip = 10.0f; sp.flexShrink = 0.0f; yoga.beginBox(sp); yoga.endBox();
            struct PsrHead { const char* name; u32 act; u32 maskBit; int grpIdx; };
            constexpr std::array<PsrHead, 3> kPsrH = {{
                {"position", kActCurvesTogPos, 1u, 0},
                {"rotation", kActCurvesTogRot, 2u, 1},
                {"size",     kActCurvesTogScl, 4u, 2},
            }};
            for (const auto& ph : kPsrH) {
                bool grpTracked = false, grpKeyed = false;
                groupAnimState(ph.grpIdx, grpTracked, grpKeyed);
                const bool sclDisabled = (ph.grpIdx == 2 && gizmo.pivotEdit());
                bool grpShownInCurves = false;
                if (grpTracked && showCurves_) {
                    if (!curvesChannels_.empty()) {
                        const AnimChannelKind bCh = (ph.grpIdx == 0) ? AnimChannelKind::PosX
                                                  : (ph.grpIdx == 1) ? AnimChannelKind::RotX : AnimChannelKind::SclX;
                        for (const auto& cd : curvesChannels_) {
                            if (cd.targetGuid == selGuid &&
                                static_cast<u32>(cd.channel) >= static_cast<u32>(bCh) &&
                                static_cast<u32>(cd.channel) < static_cast<u32>(bCh) + 3u) {
                                grpShownInCurves = true; break;
                            }
                        }
                    } else {
                        grpShownInCurves = ((curvesChannelMask_ & ph.maskBit) != 0u);
                    }
                }
                const bool on = grpTracked && grpShownInCurves;
                BoxStyle hb{};
                hb.dir          = FlexDir::Row;
                hb.align        = Align::Center;
                hb.justify      = Justify::Center;
                hb.flexBasisDip = 0.0f;
                hb.flexGrow     = 1.0f;
                hb.flexShrink   = 1.0f;
                hb.heightDip    = 18.0f;
                hb.radiusDip    = 4.0f;
                hb.clipChildren = true;
                if (grpTracked) {
                    hb.bgColor             = sclDisabled ? 0 : (on ? palette::kBgActiveBtn : packRgba8(0x24, 0x24, 0x24, 255));
                    hb.hoverBgColor        = sclDisabled ? 0 : (on ? palette::kBgActiveBtn : packRgba8(0x24, 0x24, 0x24, 255));
                    hb.borderColor         = sclDisabled ? packRgba8(0x29, 0x29, 0x29, 255)
                                                         : (on ? palette::kBorderActive : packRgba8(0x45, 0x45, 0x45, 255));
                    hb.borderWidth         = 1.0f;
                }
                hb.interactive         = (hasSel && !sclDisabled);
                hb.blocksViewportInput = (hasSel && !sclDisabled);
                const u32 hNode = yoga.beginBox(hb, (hasSel && !sclDisabled) ? ph.act : 0u);
                hudHeaderNodes[static_cast<size_t>(ph.grpIdx)] = hNode;
                const u32 txtCol = grpTracked ? (grpKeyed ? palette::kAnimKeyed : palette::kAnimTrack) : palette::kTextDim;
                yoga.addText(ph.name, FontKind::Mono, 14.0f, txtCol);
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
                row.heightDip = 16.0f;
                row.gap       = 2.0f;
                yoga.beginBox(row);

                BoxStyle ax{}; ax.widthDip = 10.0f; ax.flexShrink = 0.0f;
                ax.interactive = hasSel; ax.blocksViewportInput = true;
                yoga.beginBox(ax, hasSel ? (kActNumScrubBase + kPosF[a]) : 0u);
                yoga.addText(kAxNames[a], FontKind::Mono, 14.0f, kAxCols[a]);
                yoga.endBox();

                auto hudCell = [&](int colIdx, u32 fid, f64 val, AnimChannelKind ch, bool disabled) {
                    const bool ed = (editFieldId_ == fid);
                    BoxStyle cell{};
                    cell.dir          = FlexDir::Row;
                    cell.align        = Align::Center;
                    cell.justify      = Justify::End;
                    cell.flexBasisDip = 0.0f;
                    cell.flexGrow     = 1.0f;
                    cell.flexShrink   = 1.0f;
                    cell.heightDip    = 16.0f;
                    cell.padX         = 3.0f;
                    cell.radiusDip    = 4.0f;
                    cell.clipChildren = true;
                    cell.bgColor     = ed ? packRgba8(0x11, 0x11, 0x11, 255) : 0;
                    cell.hoverBgColor = 0;
                    cell.borderColor = ed ? palette::kMatCardSel : 0;
                    cell.borderWidth = ed ? 1.0f : 0.0f;
                    cell.interactive = !disabled;
                    cell.blocksViewportInput = true;
                    const u32 nId = yoga.beginBox(cell, disabled ? 0u : (kActNumEditBase + fid));
                    hudCellNodes[static_cast<size_t>(a * 3 + colIdx)] = nId;
                    if (ed) activeNumEditNode = nId;
                    if (hasSel && !disabled) {
                        const u32 tc = ed ? packRgba8(255, 255, 255, 255) : channelColor(ch, palette::kTextEdit);
                        yoga.addText(ed ? editBuffer_ : fmtCompact(val, 4), FontKind::Mono, 14.0f, tc);
                    }
                    yoga.endBox();
                };

                hudCell(0, kPosF[a], pArr[a], kChPos[a], !hasSel);
                hudCell(1, kRotF[a], rArr[a], kChRot[a], !hasSel);
                hudCell(2, kSclF[a], sArr[a], kChScl[a], !hasSel || gizmo.pivotEdit());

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
        const bool trackOnly = (cHDip <= 25.0f);

        BoxStyle crv{};
        crv.dir                 = FlexDir::Column;
        crv.posLeftDip          = 0.0f;
        crv.posTopDip           = cTopDip;
        crv.widthDip            = cWDip;
        crv.heightDip           = cHDip;
        crv.bgColor             = palette::kBgDark; // #101010
        crv.blocksViewportInput = true;
        yoga.beginBox(crv);

        // 1px #000 resizable top divider (#frame-curves-divider; hit band ±3px handled in press logic)
        BoxStyle div{};
        div.heightDip    = 1.0f;
        div.bgColor      = palette::kBgBlack;
        div.hoverBgColor = 0;
        div.interactive  = true;
        curvesDividerNode = yoga.beginBox(div);
        yoga.endBox();

        // Full-bleed curve plotting canvas + bottom 16px #1b1b1b track strip
        BoxStyle cv{};
        cv.flexGrow            = 1.0f;
        cv.bgColor             = palette::kBgDark;
        cv.interactive         = true;
        cv.blocksViewportInput = true;
        curvesCanvasNode = yoga.beginBox(cv);
        yoga.endBox();

        // Floating #frame-curves-modes (shown ONLY when !trackOnly && visibleChannels >= 2)
        std::vector<std::string> visCurveLabels;
        const auto visCurveTrks = resolveVisibleCurveTracks(scene, &visCurveLabels);
        const u32 visibleChannels = static_cast<u32>(visCurveTrks.size());
        if (visibleChannels < 2u && curvesViewMode_ != 0u) curvesViewMode_ = 0u;
        else if (visibleChannels < 3u && curvesViewMode_ == 2u) curvesViewMode_ = 1u;
        if (!trackOnly && visibleChannels >= 2u) {
            BoxStyle modes{};
            modes.dir        = FlexDir::Row;
            modes.align      = Align::Center;
            modes.justify    = Justify::End;
            modes.gap        = 2.0f;
            modes.posLeftDip = 0.0f;
            modes.posTopDip  = 3.0f;
            modes.widthDip   = std::max(0.0f, cWDip - 28.0f);
            modes.heightDip  = 18.0f;
            yoga.beginBox(modes);
            auto emitModePill = [&](const std::string& lbl, u32 act, bool active, u32 txtCol = 0u) {
                BoxStyle pb{};
                pb.dir                 = FlexDir::Row;
                pb.align               = Align::Center;
                pb.justify             = Justify::Center;
                pb.heightDip           = 18.0f;
                pb.padX                = 5.0f;
                pb.radiusDip           = 3.0f;
                pb.borderWidth         = 1.0f;
                pb.bgColor             = active ? palette::kBgActiveBtn  : packRgba8(0x24, 0x24, 0x24, 255);
                pb.hoverBgColor        = active ? palette::kBgActiveBtn  : packRgba8(0x35, 0x35, 0x35, 255);
                pb.borderColor         = active ? palette::kBorderActive : packRgba8(0x44, 0x44, 0x44, 255);
                pb.interactive         = true;
                pb.blocksViewportInput = true;
                yoga.beginBox(pb, act);
                const u32 tc = (txtCol != 0u) ? txtCol : (active ? packRgba8(255, 255, 255, 255) : palette::kTextEdit);
                yoga.addText(lbl, FontKind::Mono, 11.0f, tc);
                yoga.endBox();
            };
            if (curvesViewMode_ >= 1u) {
                auto pillLbl = [](const std::string& s) -> std::string {
                    const size_t dotPos = s.find('.');
                    std::string out = (dotPos != std::string::npos && s.size() > 11u) ? s.substr(dotPos + 1u) : s;
                    if (out.size() > 11u) {
                        size_t cut = 11u;
                        while (cut > 0u && (static_cast<u8>(out[cut]) & 0xC0u) == 0x80u) --cut;
                        out.resize(cut);
                    }
                    return out;
                };
                const u32 ax0 = curvesAxisIdx_[0] % visibleChannels;
                const u32 ax1 = curvesAxisIdx_[1] % visibleChannels;
                emitModePill("X:" + pillLbl(visCurveLabels[ax0]), kActCurvesAxisX, false, palette::kAxisX);
                emitModePill("Y:" + pillLbl(visCurveLabels[ax1]), kActCurvesAxisY, false, palette::kAxisY);
                if (curvesViewMode_ == 2u && visibleChannels >= 3u) {
                    const u32 ax2 = curvesAxisIdx_[2] % visibleChannels;
                    emitModePill("Z:" + pillLbl(visCurveLabels[ax2]), kActCurvesAxisZ, false, palette::kAxisZ);
                }
            }
            emitModePill("Time", kActCurvesMode1D, curvesViewMode_ == 0u);
            emitModePill("2D",   kActCurvesMode2D, curvesViewMode_ == 1u);
            if (visibleChannels >= 3u) emitModePill("3D", kActCurvesMode3D, curvesViewMode_ == 2u);
            yoga.endBox();
        }

        // Floating #frame-curves-close (24x24 regular, 16x16 in trackOnly, 16x16 CurvesClose icon)
        const f32 clSz = trackOnly ? 16.0f : 24.0f;
        BoxStyle cl{};
        cl.dir                 = FlexDir::Row;
        cl.align               = Align::Center;
        cl.justify             = Justify::Center;
        cl.posLeftDip          = std::max(0.0f, cWDip - 1.0f - clSz);
        cl.posTopDip           = 1.0f;
        cl.widthDip            = clSz;
        cl.heightDip           = clSz;
        cl.bgColor             = 0;
        cl.hoverBgColor        = packRgba8(0x39, 0x39, 0x39, 255);
        cl.radiusDip           = 0.0f;
        cl.interactive         = true;
        cl.blocksViewportInput = true;
        yoga.beginBox(cl, kActCurvesClose);
        {
            BoxStyle ic{};
            ic.widthDip  = 16.0f;
            ic.heightDip = 16.0f;
            ic.hasIcon   = true;
            ic.icon      = IconId::CurvesClose;
            yoga.beginBox(ic);
            yoga.endBox();
        }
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
        yoga.addText("Scene Documentation", FontKind::Mono, 14.0f, palette::kTextEdit);
        BoxStyle db{}; db.dir = FlexDir::Row; db.gap = 3.0f; yoga.beginBox(db);
        yoga.addButton(editingDoc_ ? "Editing" : "Edit", kActDocEditToggle, editingDoc_, 14.0f, 5, 1.5f);
        yoga.addButton("Undo", kActDocUndo, false, 14.0f, 5, 1.5f);
        yoga.addButton("Redo", kActDocRedo, false, 14.0f, 5, 1.5f);
        yoga.addButton("Pop",  kActBaseHost + static_cast<u32>(EditorHostEvent::DetachDoc), false, 14.0f, 4, 1.5f);
        yoga.addButton("\xC3\x97", kActToggleDoc, false, 14.0f, 5, 1.5f);
        yoga.endBox(); yoga.endBox();

        BoxStyle body{};
        body.dir = FlexDir::Column; body.flexGrow = 1.0f; body.padX = 6.0f; body.padY = 6.0f; body.clipChildren = true;
        body.bgColor = packRgba8(0x12, 0x12, 0x12, 255);
        body.borderColor = editingDoc_ ? palette::kMatCardSel : packRgba8(0x33, 0x33, 0x33, 255);
        body.borderWidth = 1.0f; body.radiusDip = 3.0f; body.interactive = true;
        docBodyNode = yoga.beginBox(body, kActDocBodyClick);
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
                         FontKind::Mono, 14.0f, dtxt.empty() ? palette::kTextDim : palette::kTextEdit);
        }
        yoga.endBox();
        yoga.endBox();
    }

    // Scene Control opens directly as a standalone OS window (no inline modal / Pop button!)
    showSceneControl_ = false;

    if (showHelp_) {
        // Modal backdrop matching HTML #helpDialog::backdrop (rgba(0,0,0,0.38)) so clicks outside close Help without passing through to viewport
        BoxStyle bd{};
        bd.posLeftDip          = 0.0f;
        bd.posTopDip           = 0.0f;
        bd.widthDip            = W / sc;
        bd.heightDip           = H / sc;
        bd.bgColor             = packRgba8(0, 0, 0, 97);
        bd.blocksViewportInput = true;
        yoga.beginBox(bd);
        yoga.endBox();

        const f32 helpW = std::min(520.0f, std::max(300.0f, vpRect.z / sc - 24.0f));
        BoxStyle hb{};
        hb.dir                 = FlexDir::Column;
        hb.posLeftDip          = std::max(12.0f, (vpRect.z / sc - helpW) * 0.5f);
        hb.posTopDip           = 40.0f;
        hb.widthDip            = helpW;
        hb.padX                = 12.0f;
        hb.padY                = 10.0f;
        hb.gap                 = 4.0f;
        hb.bgColor             = packRgba8(0x1D, 0x1D, 0x1D, 255);
        hb.borderColor         = packRgba8(0x44, 0x44, 0x44, 255);
        hb.borderWidth         = 1.0f;
        hb.radiusDip           = 6.0f;
        hb.blocksViewportInput = true;
        helpBoxNode = yoga.beginBox(hb);

        const size_t cols = static_cast<size_t>(std::max(30, static_cast<int>((helpW - 24.0f) / 8.2f)));
        yoga.addText("For people", FontKind::Mono, 14.0f, palette::kTextEdit);
        for (const auto& ln : wrapWords(
                 "Unsure how to use a tool? Ask AI. Try asking your AI assistant, \"Help me model a phone stand in the Frame window I have open.\" If you've already started a model, save it and tell your AI assistant where to find it.",
                 cols)) {
            yoga.addText(ln, FontKind::Mono, 14.0f, palette::kTextDim);
        }
        BoxStyle gap{}; gap.heightDip = 8.0f; yoga.beginBox(gap); yoga.endBox();
        yoga.addText("For AI assistants", FontKind::Mono, 14.0f, palette::kTextEdit);
        for (const auto& ln : wrapWords(
                 "Start with app.describe and scene.inspect. Give each parallel task its own project file (.hash) and link parts with Instance -> File. Save to share progress. Use scene.file.wait for updates. On conflict, keep the draft and review scene.file.changes.",
                 cols)) {
            yoga.addText(ln, FontKind::Mono, 14.0f, palette::kTextDim);
        }
        yoga.endBox();
    }

    // -------------------------------------------------------------------------
    // 7. POPUP CONTEXT MENU (#menu — always on top!)
    // -------------------------------------------------------------------------
    u32 menuNode = 0;
    if (menuOpen_ && !menuItems_.empty()) {
        const bool isCamTools = (menuOwner_ == "camera-tools");
        f32 maxChars = 14.0f;
        for (const auto& it : menuItems_) {
            maxChars = std::max(maxChars, static_cast<f32>(it.label.size() + (it.checked ? 2u : 0u)));
        }
        const f32 estW = isCamTools ? 32.0f : std::max(140.0f, maxChars * 8.4f + 24.0f);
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
            const bool isKeyFocused = (static_cast<i32>(i) == menuFocusIdx_) || it.current;
            if (it.iconOnly) {
                BoxStyle ib{};
                ib.widthDip = 32.0f; ib.heightDip = 32.0f;
                ib.bgColor      = isKeyFocused ? palette::kMenuHover : 0;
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
                ib.bgColor      = isKeyFocused ? palette::kMenuHover : 0;
                ib.hoverBgColor = palette::kMenuHover;
                ib.interactive  = true;
                ib.blocksViewportInput = true;
                yoga.beginBox(ib, kActMenuBase + i);
                const std::string lbl = it.checked ? ("\xE2\x9C\x93 " + it.label) : it.label;
                yoga.addText(lbl, FontKind::Mono, 14.0f, it.checked ? palette::kTabTopLine : palette::kTextEdit);
                yoga.endBox();
            }
        }
        yoga.endBox();
    }

    // Solve Yoga layout and emit base quads!
    yoga.endLayoutAndEmit();

    if (editFieldId_ != kNumNone && activeNumEditNode != 0) {
        const Vec4f r = yoga.nodeRectPx(activeNumEditNode);
        const Vec4f clipR = insideRect(r.x + 2.0f, r.y + 2.0f, lastPanelsRect_) ? lastPanelsRect_ : fullClip;
        const f32 fontPx = 14.0f * sc;
        const f32 fullW  = uiRenderer.textAtlas().measureUtf8(editBuffer_, FontKind::Mono, fontPx).x;
        const size_t cPos = std::min(editCaret_, editBuffer_.size());
        const f32 prefW  = uiRenderer.textAtlas().measureUtf8(editBuffer_.substr(0, cPos), FontKind::Mono, fontPx).x;
        const f32 textRight = r.z - activeNumEditPadDip * sc;
        const f32 textLeft  = textRight - fullW;
        if (editSelectAll_ && !editBuffer_.empty()) {
            const Vec4f selR{
                std::max(r.x + 2.0f * sc, textLeft),
                r.y + 2.0f * sc,
                std::min(r.z - 2.0f * sc, textRight),
                r.w - 2.0f * sc
            };
            if (selR.z > selR.x) {
                uiRenderer.pushRect(selR, clipR, packRgba8(0x4A, 0x7A, 0xC8, 120));
            }
        }
        const f32 caretX = std::clamp(textLeft + prefW, r.x + 2.0f * sc, r.z - 2.0f * sc);
        uiRenderer.pushRect({caretX, r.y + 2.0f * sc, caretX + std::max(1.0f, sc), r.w - 2.0f * sc},
                            clipR, packRgba8(255, 255, 255, 235));
    }

    // Record resolved rects for next-frame hit tests & custom post-layout GPU overlays
    lastBrowserRect_   = yoga.nodeRectPx(browserWrapNode);
    lastTabstripRect_  = yoga.nodeRectPx(tabstripNode);
    lastPanelsRect_      = yoga.nodeRectPx(panelsNode);
    lastTimelineRowRect_ = timelineRowNode ? yoga.nodeRectPx(timelineRowNode) : Vec4f{};
    lastHudRect_         = hudNode ? yoga.nodeRectPx(hudNode) : Vec4f{};
    for (size_t hi = 0; hi < 3u; ++hi) {
        lastHudHeaderRects_[hi] = hudHeaderNodes[hi] ? yoga.nodeRectPx(hudHeaderNodes[hi]) : Vec4f{};
    }
    for (size_t ci = 0; ci < 9u; ++ci) {
        lastHudCellRects_[ci] = hudCellNodes[ci] ? yoga.nodeRectPx(hudCellNodes[ci]) : Vec4f{};
    }
    lastTextEditRect_  = activeTextEditNode ? yoga.nodeRectPx(activeTextEditNode) : Vec4f{};
    lastOpenBtnRect_   = openBtnNode ? yoga.nodeRectPx(openBtnNode) : Vec4f{};
    lastSaveBtnRect_   = saveBtnNode ? yoga.nodeRectPx(saveBtnNode) : Vec4f{};
    lastCamBtnRect_    = yoga.nodeRectPx(camBtnNode);
    lastMenuRect_      = menuNode ? yoga.nodeRectPx(menuNode) : Vec4f{};
    lastDocBodyRect_   = docBodyNode ? yoga.nodeRectPx(docBodyNode) : Vec4f{};
    lastHelpRect_      = helpBoxNode ? yoga.nodeRectPx(helpBoxNode) : Vec4f{};
    lastRefDropRect_   = refDropNode ? yoga.nodeRectPx(refDropNode) : Vec4f{};
    lastRefDropOwner_  = refDropOwner;

    lastVisibleRowRects_.clear();
    lastVisibleRowRects_.reserve(visibleRowNodes.size());
    for (const auto& [off, nid] : visibleRowNodes) {
        lastVisibleRowRects_.emplace_back(off, yoga.nodeRectPx(nid));
    }
    lastVisibleRowNameRects_.clear();
    lastVisibleRowNameRects_.reserve(visibleRowNameNodes.size());
    for (const auto& [off, nid] : visibleRowNameNodes) {
        lastVisibleRowNameRects_.emplace_back(off, yoga.nodeRectPx(nid));
    }
    if (firstVisColNode != 0u) {
        const Vec4f vr = yoga.nodeRectPx(firstVisColNode);
        lastVisColX0_ = vr.x;
        lastVisColX1_ = vr.z;
    }
    if (firstEnColNode != 0u) {
        const Vec4f er = yoga.nodeRectPx(firstEnColNode);
        lastEnColX0_ = er.x;
        lastEnColX1_ = er.z;
    }
    if (panelContentNode != 0u) {
        const Vec4f pr = lastPanelsRect_;
        const Vec4f cr = yoga.nodeRectPx(panelContentNode);
        const f32 viewHDip    = std::max(0.0f, (pr.w - pr.y) / sc);
        const f32 contentHDip = std::max(0.0f, (cr.w - cr.y) / sc);
        const f32 maxScDip    = std::max(0.0f, contentHDip - viewHDip);
        if (activeTab_ == PanelTab::Attributes || activeTab_ == PanelTab::MatEditor) {
            lastPanelMaxScrollDip_ = maxScDip;
            panelScrollDip_        = std::clamp(panelScrollDip_, 0.0f, maxScDip);
        }
    }
    for (u32 s = 0; s < 8; ++s) {
        lastMatTexSlotRects_[s] = matTexSlotNodes[s] ? yoga.nodeRectPx(matTexSlotNodes[s]) : Vec4f{};
    }

    // -------------------------------------------------------------------------
    // 8. Post-layout analytic GPU overlays (PBR Material Spheres, HSL Gradients,
    //    Curves Graph, UV Viewer, Drag Ghosts!)
    // -------------------------------------------------------------------------

    // 8.1 Objects Browser material tag spheres + .ob-dropline (2px #5a8aff, indented or root-bottom!)
    lastTabMatEditorRect_ = tabMatEditorNode ? yoga.nodeRectPx(tabMatEditorNode) : Vec4f{};
    lastRowMatTagRects_.clear();
    {
        const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
        const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
        for (const auto& mt : rowMatTagNodes) {
            const Vec4f r = yoga.nodeRectPx(mt.nid);
            if (firstRow + mt.rowOff < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + mt.rowOff) : treeRows_[firstRow + mt.rowOff].denseSlot;
                lastRowMatTagRects_.push_back({scene.entityIds()[sl], mt.chipIdx, r});
            }
            if (mt.matId < scene.materials().size()) {
                Vec4f clip = lastBrowserRect_;
                for (const auto& tb : rowTagBoxNodes) {
                    if (tb.rowOff == mt.rowOff) {
                        const Vec4f tr = yoga.nodeRectPx(tb.nid);
                        clip = {std::max(clip.x, tr.x), std::max(clip.y, tr.y), std::min(clip.z, tr.z), std::min(clip.w, tr.w)};
                        break;
                    }
                }
                if (r.z > clip.x && r.x < clip.z && clip.z > clip.x) {
                    const Vec4f sr{r.x + 1.0f, r.y + 1.0f, r.z - 1.0f, r.w - 1.0f};
                    const u32 colAsset = scene.materials()[mt.matId].mapAssets[kMapColor];
                    const u32 colSrv   = (colAsset != kInvalidU32) ? matSys.textureSrvForAsset(scene, colAsset) : kInvalidU32;
                    uiRenderer.pushMaterialSphere(sr, clip, scene.materials()[mt.matId], colSrv);
                }
            }
        }
    }
    if (browserDragging_ && browserDropValid_) {
        const f32 lh = 2.0f * sc;
        if (browserDropRowOff_ != kInvalidU32 && browserDropZone_ != 0) {
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            u16 dropIndent = 0u;
            if (!flatFastPath_ && firstRow + browserDropRowOff_ < totalRows) {
                dropIndent = std::min<u16>(treeRows_[firstRow + browserDropRowOff_].indent, 8u);
            }
            const f32 indPx = static_cast<f32>(dropIndent) * 14.0f * sc;
            for (const auto& [off, rr] : lastVisibleRowRects_) {
                if (off == browserDropRowOff_) {
                    const Vec4f dlRect = (browserDropZone_ < 0)
                        ? Vec4f{rr.x + indPx, rr.y, rr.z, rr.y + lh}
                        : Vec4f{rr.x + indPx, rr.w - lh, rr.z, rr.w};
                    uiRenderer.pushRect(dlRect, lastBrowserRect_, palette::kMatCardSel);
                    break;
                }
            }
        } else if (browserDropToRoot_) {
            const f32 yLine = lastVisibleRowRects_.empty()
                                  ? lastBrowserRect_.y
                                  : std::min(lastBrowserRect_.w - lh, lastVisibleRowRects_.back().second.w - lh);
            uiRenderer.pushRect({lastBrowserRect_.x, yLine, lastBrowserRect_.z, yLine + lh},
                                lastBrowserRect_, palette::kMatCardSel);
        }
    }
    if (browserMatTagDragging_ && browserMatTagDragMatId_ < scene.materials().size()) {
        const f32 rad = 8.0f * sc;
        const Vec4f gr{input.mouseX - rad, input.mouseY - rad, input.mouseX + rad, input.mouseY + rad};
        const u32 colAsset = scene.materials()[browserMatTagDragMatId_].mapAssets[kMapColor];
        const u32 colSrv   = (colAsset != kInvalidU32) ? matSys.textureSrvForAsset(scene, colAsset) : kInvalidU32;
        uiRenderer.pushMaterialSphere(gr, fullClip, scene.materials()[browserMatTagDragMatId_], colSrv);
    }

    // 8.2 Material Editor 53x53 sphere + texture clear/channel badges + HSL gradient bars + center swatch
    if (activeTab_ == PanelTab::MatEditor && activeMaterial_ < scene.materials().size()) {
        const MaterialRecord& mat = scene.materials()[activeMaterial_];
        if (matPreviewNode) {
            const Vec4f r = yoga.nodeRectPx(matPreviewNode);
            const u32 colAsset = mat.mapAssets[kMapColor];
            const u32 colSrv   = (colAsset != kInvalidU32) ? matSys.textureSrvForAsset(scene, colAsset) : kInvalidU32;
            uiRenderer.pushMaterialSphere(r, lastPanelsRect_, mat, colSrv, true);
            // Re-emit color texture button on top of sphere!
            if (matTexSlotNodes[kMapColor]) {
                const Vec4f tr = yoga.nodeRectPx(matTexSlotNodes[kMapColor]);
                const bool colHov = yoga.isNodeHovered(matTexSlotNodes[kMapColor]);
                const u32 bgC = colHov ? packRgba8(0x3A, 0x3A, 0x3A, 255) : packRgba8(0x29, 0x29, 0x29, 255);
                uiRenderer.pushRect(tr, lastPanelsRect_, bgC, 0.0f, packRgba8(0x08, 0x08, 0x08, 255), 1.0f);
                if (colAsset != kInvalidU32) {
                    if (colSrv != kInvalidU32) {
                        uiRenderer.pushTextureRect(tr, lastPanelsRect_, colSrv, 0.0f, packRgba8(0x08, 0x08, 0x08, 255), 1.0f);
                    }
                    const f32 cx = (tr.x + tr.z) * 0.5f, cy = (tr.y + tr.w) * 0.5f;
                    uiRenderer.pushIcon(IconId::TexClearLarge,
                                        {cx - 10.0f * sc, cy - 10.0f * sc, cx + 10.0f * sc, cy + 10.0f * sc},
                                        lastPanelsRect_);
                } else {
                    uiRenderer.pushIcon(IconId::TexLoad, tr, lastPanelsRect_);
                }
            }
        }
        // Param slot [data-asset] 14x12 clear X overlay and [data-channel] 10px R/G/B/A/L badge!
        constexpr u32 kParamOverlaySlots[] = {kMapEmission, kMapRough, kMapMetal, kMapOpacity, kMapNormal, kMapAo};
        for (u32 s : kParamOverlaySlots) {
            if (matTexSlotNodes[s] == 0 || mat.mapAssets[s] == kInvalidU32) continue;
            const Vec4f tr = yoga.nodeRectPx(matTexSlotNodes[s]);
            const f32 cx = (tr.x + tr.z) * 0.5f, cy = (tr.y + tr.w) * 0.5f;
            uiRenderer.pushIcon(IconId::TexClearSmall,
                                {cx - 7.0f * sc, cy - 6.0f * sc, cx + 7.0f * sc, cy + 6.0f * sc},
                                lastPanelsRect_);
            if (s == kMapOpacity || s == kMapRough || s == kMapMetal || s == kMapAo) {
                const u32 ch = (s == kMapOpacity) ? mat.opacityChannel
                             : (s == kMapRough)   ? mat.roughChannel
                             : (s == kMapMetal)   ? mat.metalChannel : mat.aoChannel;
                static constexpr const char* kChLetters[5] = {"R", "G", "B", "A", "L"};
                const char* chTxt = kChLetters[std::min(ch, 4u)];
                uiRenderer.pushRect({tr.x, tr.w - 10.0f * sc, tr.x + 7.0f * sc, tr.w},
                                    lastPanelsRect_, packRgba8(0x11, 0x11, 0x11, 0x99));
                uiRenderer.pushText(chTxt, tr.x + 0.5f * sc, tr.w - 10.0f * sc,
                                    lastPanelsRect_, FontKind::Mono, 10.0f * sc, palette::kTextEdit);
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

    // 8.3 Materials Shelf 53x53 PBR spheres, card hit rects, clipped-name hover tooltip & marquee box!
    lastMatCardRects_.clear();
    lastMatCardNameRects_.clear();
    if (activeTab_ == PanelTab::Materials) {
        for (const auto& [mi, nid] : matCardBoxNodes)  lastMatCardRects_.emplace_back(mi, yoga.nodeRectPx(nid));
        for (const auto& [mi, nid] : matCardNameNodes) lastMatCardNameRects_.emplace_back(mi, yoga.nodeRectPx(nid));
        for (const auto& [mi, nid] : matCardSphereNodes) {
            if (mi < scene.materials().size()) {
                const Vec4f r = yoga.nodeRectPx(nid);
                const u32 colAsset = scene.materials()[mi].mapAssets[kMapColor];
                const u32 colSrv   = (colAsset != kInvalidU32) ? matSys.textureSrvForAsset(scene, colAsset) : kInvalidU32;
                uiRenderer.pushMaterialSphere(r, lastPanelsRect_, scene.materials()[mi], colSrv, false);
            }
        }
        if (matMarqueeActive_) {
            const Vec4f mr{
                std::min(matMarqueeStartX_, input.mouseX),
                std::min(matMarqueeStartY_, input.mouseY),
                std::max(matMarqueeStartX_, input.mouseX),
                std::max(matMarqueeStartY_, input.mouseY)
            };
            uiRenderer.pushRect(mr, lastPanelsRect_, packRgba8(0x63, 0x94, 0xFF, 28), 0.0f, packRgba8(0x63, 0x94, 0xFF, 255), 1.0f);
        }
        // Clipped-name hover tooltip when hovering a truncated material card name!
        if (!menuOpen_ && !matMarqueeActive_ && !assetDragging_ && textEditMode_ != TextEditMode::RenameMaterial) {
            for (const auto& [mi, nr] : lastMatCardNameRects_) {
                if (mi < scene.materials().size() && scene.materials()[mi].name.size() > 6u &&
                    insideRect(input.mouseX, input.mouseY, nr)) {
                    const std::string& full = scene.materials()[mi].name;
                    const Vec2f ts = uiRenderer.textAtlas().measureUtf8(full, FontKind::Mono, 13.0f * sc);
                    const f32 pad = 5.0f * sc;
                    const f32 tw  = ts.x + pad * 2.0f;
                    const f32 th  = ts.y + pad * 1.4f;
                    const f32 tx  = std::clamp((nr.x + nr.z - tw) * 0.5f, 4.0f, std::max(4.0f, W - tw - 4.0f));
                    const f32 ty  = std::max(4.0f, nr.y - th - 4.0f * sc);
                    const Vec4f tr{tx, ty, tx + tw, ty + th};
                    uiRenderer.pushRect(tr, fullClip, packRgba8(0x18, 0x18, 0x18, 245), 4.0f * sc, packRgba8(0x55, 0x55, 0x55, 255), 1.0f);
                    uiRenderer.pushText(full, tx + pad, ty + pad * 0.6f, tr, FontKind::Mono, 13.0f * sc, palette::kTextEdit);
                    break;
                }
            }
        }
    }

    // 8.4 Docked Curve Editor Graph (#frame-curves-canvas — Time v(t), 2D Y(X), 3D Z(X,Y) Delaunay + 16px #1b1b1b Track!)
    if (showCurves_ && curvesCanvasNode) {
        const Vec4f cr = yoga.nodeRectPx(curvesCanvasNode);
        lastCurvesCanvasRect_ = cr;
        const auto& tl = scene.animation().timeline();
        const f64 tlSpanF = std::max(tl.endFrame - tl.startFrame, 1.0);

        const f32 trackH     = std::min(16.0f * sc, std::max(0.0f, cr.w - cr.y));
        const f32 plotBottom = std::max(cr.y, cr.w - trackH);
        const Vec4f plotR{cr.x, cr.y, cr.z, plotBottom};
        const Vec4f trackR{cr.x, plotBottom, cr.z, cr.w};
        const bool hasPlotArea = (plotBottom - cr.y) > 2.0f * sc;

        std::vector<std::string> visLabels;
        const auto visTrks = resolveVisibleCurveTracks(scene, &visLabels);
        const auto& allTracks = scene.animation().tracks();
        std::vector<size_t> visTrackIndices;
        visTrackIndices.reserve(visTrks.size());
        for (const AnimationTrack* vt : visTrks) {
            const size_t ti = static_cast<size_t>(vt - allTracks.data());
            if (ti < allTracks.size()) visTrackIndices.push_back(ti);
        }
        const u32 nVis = static_cast<u32>(visTrackIndices.size());
        if (nVis < 2u && curvesViewMode_ != 0u) curvesViewMode_ = 0u;
        else if (nVis < 3u && curvesViewMode_ == 2u) curvesViewMode_ = 1u;

        // Fit / initialize Time view window [curvesViewF0_, curvesViewF1_] and value bounds
        if (curvesFitRequested_ || !curvesValBoundsInit_ || curvesViewF1_ <= curvesViewF0_ + 1e-4) {
            f64 minF = tl.startFrame, maxF = tl.endFrame;
            f64 minV = 1e30, maxV = -1e30;
            if (!visTrackIndices.empty()) {
                f64 kMinF = 1e30, kMaxF = -1e30;
                for (size_t ti : visTrackIndices) {
                    for (const auto& kf : allTracks[ti].keys) {
                        kMinF = std::min(kMinF, kf.frame);
                        kMaxF = std::max(kMaxF, kf.frame);
                        minV  = std::min(minV, kf.value);
                        maxV  = std::max(maxV, kf.value);
                        if (kf.interp == InterpMode::CubicBezier) {
                            minV = std::min({minV, kf.value + kf.inTangent.y * 0.5, kf.value + kf.outTangent.y * 0.5});
                            maxV = std::max({maxV, kf.value + kf.inTangent.y * 0.5, kf.value + kf.outTangent.y * 0.5});
                        }
                    }
                }
                if (kMaxF >= kMinF) {
                    minF = std::min(tl.startFrame, kMinF);
                    maxF = std::max(tl.endFrame, kMaxF);
                }
            }
            const f64 padF = std::max(1.0, (maxF - minF) * 0.03);
            curvesViewF0_ = minF - padF;
            curvesViewF1_ = maxF + padF;
            if (maxV < minV) { minV = -1.0; maxV = 1.0; }
            if (std::abs(maxV - minV) < 1e-4) { minV -= 1.0; maxV += 1.0; }
            curvesValCenter_     = 0.5 * (minV + maxV);
            curvesValHalfSpan_   = std::max(0.5 * (maxV - minV) * 1.22, 1e-3);
            curvesValBoundsInit_ = true;
            curvesFitRequested_  = false;
        }

        const f64 viewSpanF = std::max(curvesViewF1_ - curvesViewF0_, 1e-3);
        const f64 minV      = curvesValCenter_ - curvesValHalfSpan_;
        const f64 maxV      = curvesValCenter_ + curvesValHalfSpan_;
        const f32 usableW   = std::max(1.0f, plotR.z - plotR.x);
        const f32 usableH   = std::max(1.0f, (plotR.w - plotR.y) - 8.0f * sc);

        auto frameToX = [&](f64 f) -> f32 {
            return plotR.x + static_cast<f32>((f - curvesViewF0_) / viewSpanF) * usableW;
        };
        auto xToFrame = [&](f32 x) -> f64 {
            return curvesViewF0_ + (static_cast<f64>(x - plotR.x) / static_cast<f64>(usableW)) * viewSpanF;
        };
        auto valToY = [&](f64 v) -> f32 {
            const f32 t = static_cast<f32>((v - minV) / std::max(maxV - minV, 1e-9));
            return plotR.w - 4.0f * sc - t * usableH;
        };
        auto yToVal = [&](f32 y) -> f64 {
            const f64 t = static_cast<f64>((plotR.w - 4.0f * sc) - y) / static_cast<f64>(usableH);
            return minV + t * (maxV - minV);
        };

        // Shared MMB / Alt+LMB Pan & RMB-drag Zoom inside plotR
        if (hasPlotArea && curvesDragKind_ == 0u && !curvesMarqueeActive_ && !menuOpen_ &&
            insideRect(input.mouseX, input.mouseY, plotR)) {
            if (input.middleJustPressed || (input.leftJustPressed && input.altDown)) {
                curvesDragKind_    = 6u;
                curvesDragStartPxX_ = input.mouseX;
                curvesDragStartPxY_ = input.mouseY;
                curvesPanStartF0_  = curvesViewF0_;
                curvesPanStartF1_  = curvesViewF1_;
                curvesPanStartVC_  = curvesValCenter_;
                curvesPanStartVH_  = curvesValHalfSpan_;
                curvesPanStart2d_  = curves2dPan_;
                curvesPanStart3d_  = curves3dPan_;
            } else if (input.rightJustPressed && input.altDown) {
                curvesDragKind_    = 7u;
                curvesDragStartPxX_ = input.mouseX;
                curvesDragStartPxY_ = input.mouseY;
                curvesPanStartF0_  = curvesViewF0_;
                curvesPanStartF1_  = curvesViewF1_;
                curvesPanStartVC_  = curvesValCenter_;
                curvesPanStartVH_  = curvesValHalfSpan_;
                curvesZoomStart2d_ = curves2dZoom_;
                curvesZoomStart3d_ = curves3dDist_;
            }
        }
        if (curvesDragKind_ == 6u) {
            if (input.middleDown || input.leftDown) {
                const f32 dx = input.mouseX - curvesDragStartPxX_;
                const f32 dy = input.mouseY - curvesDragStartPxY_;
                if (curvesViewMode_ == 0u) {
                    const f64 dF = -(static_cast<f64>(dx) / static_cast<f64>(usableW)) * (curvesPanStartF1_ - curvesPanStartF0_);
                    const f64 dV =  (static_cast<f64>(dy) / static_cast<f64>(usableH)) * (curvesPanStartVH_ * 2.0);
                    curvesViewF0_    = curvesPanStartF0_ + dF;
                    curvesViewF1_    = curvesPanStartF1_ + dF;
                    curvesValCenter_ = curvesPanStartVC_ + dV;
                } else if (curvesViewMode_ == 1u) {
                    curves2dPan_ = {curvesPanStart2d_.x + dx, curvesPanStart2d_.y + dy};
                } else {
                    curves3dPan_ = {curvesPanStart3d_.x + dx, curvesPanStart3d_.y + dy};
                }
            } else {
                curvesDragKind_ = 0u;
            }
        } else if (curvesDragKind_ == 7u) {
            if (input.rightDown) {
                const f64 zoomFactor = std::exp(static_cast<f64>((input.mouseY - curvesDragStartPxY_) - (input.mouseX - curvesDragStartPxX_)) * 0.008);
                if (curvesViewMode_ == 0u) {
                    const f64 cF = 0.5 * (curvesPanStartF0_ + curvesPanStartF1_);
                    const f64 hF = std::clamp(0.5 * (curvesPanStartF1_ - curvesPanStartF0_) * zoomFactor, 0.5, 5e5);
                    curvesViewF0_      = cF - hF;
                    curvesViewF1_      = cF + hF;
                    curvesValHalfSpan_ = std::clamp(curvesPanStartVH_ * zoomFactor, 1e-4, 1e8);
                } else if (curvesViewMode_ == 1u) {
                    curves2dZoom_ = std::clamp(curvesZoomStart2d_ / static_cast<f32>(zoomFactor), 0.1f, 50.0f);
                } else {
                    curves3dDist_ = std::clamp(curvesZoomStart3d_ * static_cast<f32>(zoomFactor), 1.3f, 20.0f);
                }
            } else {
                curvesDragKind_ = 0u;
            }
        }

        if (hasPlotArea && curvesViewMode_ == 0u) {
            // --- Time Mode v(t) Interactive Bezier / Linear / Step Curve Editor ---
            const f64 stepF = std::max(1.0, niceGridStep(viewSpanF, std::max(4.0, static_cast<f64>(usableW) / (72.0 * sc))));
            const f64 firstGF = std::ceil(curvesViewF0_ / stepF) * stepF;
            for (f64 gf = firstGF; gf <= curvesViewF1_ + 1e-6; gf += stepF) {
                const f32 gx = std::round(frameToX(gf)) + 0.5f;
                uiRenderer.pushLine({gx, plotR.y}, {gx, plotR.w}, plotR, 1.0f, packRgba8(0x21, 0x21, 0x21, 255));
            }
            const f64 stepV = niceGridStep(maxV - minV, std::max(3.0, static_cast<f64>(usableH) / (36.0 * sc)));
            const f64 firstGV = std::ceil(minV / stepV) * stepV;
            for (f64 gv = firstGV; gv <= maxV + 1e-9; gv += stepV) {
                const f32 gy = std::round(valToY(gv)) + 0.5f;
                const bool isZero = std::abs(gv) <= stepV * 1e-4;
                uiRenderer.pushLine({plotR.x, gy}, {plotR.z, gy}, plotR, 1.0f,
                                    isZero ? packRgba8(0x30, 0x30, 0x30, 255) : packRgba8(0x1E, 0x1E, 0x1E, 255));
                if (usableH > 40.0f * sc) {
                    uiRenderer.pushText(fmtCompact(isZero ? 0.0 : gv, 3), plotR.x + 4.0f * sc, gy - 11.0f * sc,
                                        plotR, FontKind::Mono, 10.0f * sc, packRgba8(0x78, 0x78, 0x78, 255));
                }
            }

            if (!visTrackIndices.empty()) {
                // Click hit-testing inside plotR: Ctrl+click insert key, tangent handles, keyframes, else marquee/playhead
                if (input.leftJustPressed && !input.altDown && insideRect(input.mouseX, input.mouseY, plotR) && !menuOpen_ && curvesDragKind_ == 0u) {
                    bool hitSomething = false;
                    if (input.ctrlDown) {
                        // Ctrl+Click near a curve inserts a keyframe at that frame/value with Undo!
                        const f64 clickF = std::clamp(std::round(xToFrame(input.mouseX)), tl.startFrame, tl.endFrame);
                        f32 bestD = 12.0f * sc;
                        size_t bestTi = kInvalidU32;
                        f64 bestVal = 0.0;
                        for (size_t ti : visTrackIndices) {
                            const f64 ev = allTracks[ti].evaluate(clickF);
                            const f32 d = std::abs(input.mouseY - valToY(ev));
                            if (d <= bestD) { bestD = d; bestTi = ti; bestVal = ev; }
                        }
                        if (bestTi != kInvalidU32 && bestTi < allTracks.size()) {
                            const auto& tr = allTracks[bestTi];
                            scene.animation().setSingleChannelKeyWithUndo(scene, tr.targetGuid, tr.channel, clickF, bestVal, tr.propertyPath);
                            hitSomething = true;
                        }
                    }
                    if (!hitSomething && curvesSelTrack_ >= 0 && static_cast<size_t>(curvesSelTrack_) < allTracks.size()) {
                        const auto& str = allTracks[static_cast<size_t>(curvesSelTrack_)];
                        if (curvesSelKey_ >= 0 && static_cast<size_t>(curvesSelKey_) < str.keys.size() &&
                            str.keys[static_cast<size_t>(curvesSelKey_)].interp == InterpMode::CubicBezier) {
                            const auto& kf = str.keys[static_cast<size_t>(curvesSelKey_)];
                            const Vec2f inPx{frameToX(kf.frame + kf.inTangent.x), valToY(kf.value + kf.inTangent.y)};
                            const Vec2f outPx{frameToX(kf.frame + kf.outTangent.x), valToY(kf.value + kf.outTangent.y)};
                            const f32 hr = 9.0f * sc;
                            if (std::hypot(input.mouseX - inPx.x, input.mouseY - inPx.y) <= hr) {
                                curvesDragKind_     = 2u;
                                curvesDragMoved_    = false;
                                curvesDragOppLen_   = std::hypot(kf.outTangent.x, kf.outTangent.y);
                                curvesBeforeTracks_ = allTracks;
                                hitSomething        = true;
                            } else if (std::hypot(input.mouseX - outPx.x, input.mouseY - outPx.y) <= hr) {
                                curvesDragKind_     = 3u;
                                curvesDragMoved_    = false;
                                curvesDragOppLen_   = std::hypot(kf.inTangent.x, kf.inTangent.y);
                                curvesBeforeTracks_ = allTracks;
                                hitSomething        = true;
                            }
                        }
                    }
                    if (!hitSomething) {
                        f32 bestD = 9.0f * sc;
                        i32 bestTi = -1, bestKi = -1;
                        for (size_t ti : visTrackIndices) {
                            const auto& tr = allTracks[ti];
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
                            curvesDragMoved_    = false;
                            curvesDragCopied_   = false;
                            curvesBeforeTracks_ = allTracks;
                            hitSomething        = true;
                        }
                    }
                    if (!hitSomething) {
                        curvesMarqueeActive_ = true;
                        curvesTrackMarquee_  = false;
                        curvesMarqueeStartX_ = input.mouseX;
                        curvesMarqueeStartY_ = input.mouseY;
                        if (!input.shiftDown) curvesMultiSel_.clear();
                    } else if (curvesDragKind_ != 0u) {
                        curvesDragStartFrame_ = xToFrame(input.mouseX);
                        curvesDragStartVal_   = yToVal(input.mouseY);
                        curvesDragStartPxX_   = input.mouseX;
                        curvesDragStartPxY_   = input.mouseY;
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

                // Update Time-mode Marquee Multi-Key Selection box
                if (curvesMarqueeActive_ && !curvesTrackMarquee_) {
                    const f32 mx0 = std::min(curvesMarqueeStartX_, input.mouseX);
                    const f32 my0 = std::min(curvesMarqueeStartY_, input.mouseY);
                    const f32 mx1 = std::max(curvesMarqueeStartX_, input.mouseX);
                    const f32 my1 = std::max(curvesMarqueeStartY_, input.mouseY);
                    uiRenderer.pushRect({mx0, my0, mx1, my1}, plotR, packRgba8(0x63, 0x94, 0xFF, 28), 0.0f, packRgba8(0x63, 0x94, 0xFF, 255), 1.0f);
                    if (input.keyPressed == VK_ESCAPE) {
                        curvesMarqueeActive_ = false;
                    } else if (!input.leftDown) {
                        curvesMarqueeActive_ = false;
                        if ((mx1 - mx0) <= 3.0f && (my1 - my0) <= 3.0f) {
                            if (tl.playing) scene.animation().stopPlayback();
                            scene.animation().timeline().currentFrame = std::clamp(std::round(xToFrame(input.mouseX)), tl.startFrame, tl.endFrame);
                            if (scene.animation().timeline().currentFrame <= tl.startFrame + 1e-6) scene.restoreAllSplinePhysicsToRest();
                            scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
                        } else {
                            for (size_t ti : visTrackIndices) {
                                const auto& tr = allTracks[ti];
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

                // Active curve keyframe / multi-key / coupled Bezier tangent handle drag
                if (curvesDragKind_ >= 1u && curvesDragKind_ <= 3u) {
                    if (input.keyPressed == VK_ESCAPE) {
                        scene.animation().tracksMut() = curvesBeforeTracks_;
                        scene.animation().evaluateIntoScene(scene, tl.currentFrame);
                        curvesDragKind_  = 0u;
                        curvesDragMoved_ = false;
                        curvesBeforeTracks_.clear();
                    } else if (input.leftDown) {
                        if (std::hypot(input.mouseX - curvesDragStartPxX_, input.mouseY - curvesDragStartPxY_) > 1.5f) {
                            curvesDragMoved_ = true;
                        }
                        if (curvesDragMoved_) {
                            auto& mutTracks = scene.animation().tracksMut();
                            if (curvesDragKind_ == 1u && curvesMultiSel_.size() > 1u) {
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
                                        std::sort(tr.keys.begin(), tr.keys.end(),
                                                  [](const Keyframe& a, const Keyframe& b) { return a.frame < b.frame; });
                                        for (size_t ki = 0; ki < tr.keys.size(); ++ki) {
                                            if (std::abs(tr.keys[ki].frame - nf) < 1e-6 &&
                                                std::abs(tr.keys[ki].value - nv) < 1e-6) {
                                                curvesSelKey_ = static_cast<i32>(ki);
                                                break;
                                            }
                                        }
                                        tr.recomputeAutoTangents();
                                    } else if (curvesDragKind_ == 2u) {
                                        kf.autoTangent  = false;
                                        kf.hasInTangent = true;
                                        kf.inTangent.x  = std::min(-0.1, xToFrame(input.mouseX) - kf.frame);
                                        kf.inTangent.y  = yToVal(input.mouseY) - kf.value;
                                        if (!input.ctrlDown && !input.shiftDown) {
                                            const f64 len = std::hypot(kf.inTangent.x, kf.inTangent.y);
                                            if (len > 1e-9 && curvesDragOppLen_ > 1e-9) {
                                                kf.outTangent.x = std::max(0.1, -(kf.inTangent.x / len) * curvesDragOppLen_);
                                                kf.outTangent.y = -(kf.inTangent.y / len) * curvesDragOppLen_;
                                                kf.hasOutTangent = true;
                                            }
                                        }
                                    } else if (curvesDragKind_ == 3u) {
                                        kf.autoTangent   = false;
                                        kf.hasOutTangent = true;
                                        kf.outTangent.x  = std::max(0.1, xToFrame(input.mouseX) - kf.frame);
                                        kf.outTangent.y  = yToVal(input.mouseY) - kf.value;
                                        if (!input.ctrlDown && !input.shiftDown) {
                                            const f64 len = std::hypot(kf.outTangent.x, kf.outTangent.y);
                                            if (len > 1e-9 && curvesDragOppLen_ > 1e-9) {
                                                kf.inTangent.x = std::min(-0.1, -(kf.outTangent.x / len) * curvesDragOppLen_);
                                                kf.inTangent.y = -(kf.outTangent.y / len) * curvesDragOppLen_;
                                                kf.hasInTangent = true;
                                            }
                                        }
                                    }
                                    scene.animation().evaluateIntoScene(scene, tl.currentFrame);
                                }
                            }
                        }
                    } else {
                        if (curvesDragMoved_) {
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
                        }
                        curvesDragKind_  = 0u;
                        curvesDragMoved_ = false;
                        curvesBeforeTracks_.clear();
                    }
                }

                // Draw curves with exact Step stair-steps & adaptive per-segment CubicBezier sampling!
                const auto& drawTracks = scene.animation().tracks();
                for (size_t vi = 0; vi < visTrackIndices.size(); ++vi) {
                    const size_t ti = visTrackIndices[vi];
                    if (ti >= drawTracks.size()) continue;
                    const auto& tr = drawTracks[ti];
                    if (tr.keys.empty()) continue;
                    const u32 col = curveTrackColor(tr, vi);
                    const f32 lw  = 1.6f * sc;

                    // Pre-first and post-last flat extrapolation spans
                    if (tr.keys.front().frame > curvesViewF0_) {
                        const f32 y0 = valToY(tr.keys.front().value);
                        uiRenderer.pushLine({plotR.x, y0}, {frameToX(tr.keys.front().frame), y0}, plotR, lw * 0.8f, col);
                    }
                    if (tr.keys.back().frame < curvesViewF1_) {
                        const f32 y1 = valToY(tr.keys.back().value);
                        uiRenderer.pushLine({frameToX(tr.keys.back().frame), y1}, {plotR.z, y1}, plotR, lw * 0.8f, col);
                    }
                    for (size_t ki = 0; ki + 1 < tr.keys.size(); ++ki) {
                        const auto& k0 = tr.keys[ki];
                        const auto& k1 = tr.keys[ki + 1];
                        if (k1.frame < curvesViewF0_ || k0.frame > curvesViewF1_) continue;
                        if (k0.interp == InterpMode::Step) {
                            const Vec2f p0{frameToX(k0.frame), valToY(k0.value)};
                            const Vec2f pm{frameToX(k1.frame), valToY(k0.value)};
                            const Vec2f p1{frameToX(k1.frame), valToY(k1.value)};
                            uiRenderer.pushLine(p0, pm, plotR, lw, col);
                            uiRenderer.pushLine(pm, p1, plotR, lw, col);
                        } else if (k0.interp == InterpMode::Linear) {
                            uiRenderer.pushLine({frameToX(k0.frame), valToY(k0.value)},
                                                {frameToX(k1.frame), valToY(k1.value)}, plotR, lw, col);
                        } else {
                            const f32 segPx = std::abs(frameToX(k1.frame) - frameToX(k0.frame));
                            const u32 segSteps = static_cast<u32>(std::clamp(std::lround(segPx / (3.0f * sc)), 12l, 64l));
                            Vec2f prev{frameToX(k0.frame), valToY(k0.value)};
                            for (u32 s = 1; s <= segSteps; ++s) {
                                const f64 f = k0.frame + (k1.frame - k0.frame) * (static_cast<f64>(s) / static_cast<f64>(segSteps));
                                const Vec2f pt{frameToX(f), valToY(tr.evaluate(f))};
                                uiRenderer.pushLine(prev, pt, plotR, lw, col);
                                prev = pt;
                            }
                        }
                    }

                    // Keyframes & Bezier tangent handles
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
                            uiRenderer.pushLine(kp, inPx, plotR, 1.2f * sc, hCol);
                            uiRenderer.pushLine(kp, outPx, plotR, 1.2f * sc, hCol);
                            const f32 hs = 3.0f * sc;
                            uiRenderer.pushRect({inPx.x - hs, inPx.y - hs, inPx.x + hs, inPx.y + hs}, plotR,
                                                packRgba8(140, 240, 255, 255), hs, palette::kBgBlack, 1.0f);
                            uiRenderer.pushRect({outPx.x - hs, outPx.y - hs, outPx.x + hs, outPx.y + hs}, plotR,
                                                packRgba8(140, 240, 255, 255), hs, palette::kBgBlack, 1.0f);
                        }
                        const f32 ks = (isSelKey ? 4.5f : 3.5f) * sc;
                        const u32 kFill = isSelKey ? packRgba8(255, 255, 255, 255) : palette::kAnimKeyed;
                        uiRenderer.pushRect({kp.x - ks, kp.y - ks, kp.x + ks, kp.y + ks}, plotR,
                                            kFill, 1.0f, palette::kBgBlack, 1.0f);
                    }
                }
            }

            // Playhead line inside plotR
            const f32 phX = frameToX(tl.currentFrame);
            uiRenderer.pushLine({phX, plotR.y}, {phX, plotR.w}, plotR, 1.5f * sc, palette::kTabTopLine);
        } else if (hasPlotArea && curvesViewMode_ == 1u && nVis >= 2u) {
            // --- Interactive 2D Y(X) Phase Plot with Adaptive Grid, Ticks, Pan/Zoom, Seek & Key Drag ---
            const u32 idxX = curvesAxisIdx_[0] % nVis;
            const u32 idxY = curvesAxisIdx_[1] % nVis;
            const size_t tiX = visTrackIndices[idxX];
            const size_t tiY = visTrackIndices[idxY];
            const AnimationTrack& trX = allTracks[tiX];
            const AnimationTrack& trY = allTracks[tiY];

            const auto sampleFrames = collectCurvesSampleFrames({&trX, &trY}, tl.startFrame, tl.endFrame);
            std::vector<Vec2d> pts2;
            pts2.reserve(sampleFrames.size());
            f64 mnX = 1e30, mxX = -1e30, mnY = 1e30, mxY = -1e30;
            for (f64 f : sampleFrames) {
                const Vec2d q{trX.evaluate(f), trY.evaluate(f)};
                pts2.push_back(q);
                mnX = std::min(mnX, q.x); mxX = std::max(mxX, q.x);
                mnY = std::min(mnY, q.y); mxY = std::max(mxY, q.y);
            }
            const f64 spanX = std::max(mxX - mnX, 1e-3);
            const f64 spanY = std::max(mxY - mnY, 1e-3);
            const f64 midX  = 0.5 * (mnX + mxX);
            const f64 midY  = 0.5 * (mnY + mxY);
            const f32 cw    = std::max(1.0f, plotR.z - plotR.x);
            const f32 ch    = std::max(1.0f, plotR.w - plotR.y);
            const f32 cx    = (plotR.x + plotR.z) * 0.5f + curves2dPan_.x;
            const f32 cy    = (plotR.y + plotR.w) * 0.5f + curves2dPan_.y;
            const f64 scaleX = ((cw - 56.0f * sc) / spanX) * static_cast<f64>(curves2dZoom_);
            const f64 scaleY = ((ch - 44.0f * sc) / spanY) * static_cast<f64>(curves2dZoom_);
            auto toPx2D = [&](Vec2d q) -> Vec2f {
                return {cx + static_cast<f32>((q.x - midX) * scaleX),
                        cy - static_cast<f32>((q.y - midY) * scaleY)};
            };
            auto pxTo2D = [&](f32 px, f32 py) -> Vec2d {
                return {midX + static_cast<f64>(px - cx) / std::max(scaleX, 1e-6),
                        midY - static_cast<f64>(py - cy) / std::max(scaleY, 1e-6)};
            };

            // Adaptive 2D grid + tick labels
            const Vec2d visLo = pxTo2D(plotR.x, plotR.w);
            const Vec2d visHi = pxTo2D(plotR.z, plotR.y);
            const f64 gxStep = niceGridStep(visHi.x - visLo.x, std::max(3.0, cw / (84.0 * sc)));
            const f64 gyStep = niceGridStep(visHi.y - visLo.y, std::max(3.0, ch / (42.0 * sc)));
            for (f64 gx = std::ceil(visLo.x / gxStep) * gxStep; gx <= visHi.x + gxStep * 1e-4; gx += gxStep) {
                const f32 px = std::round(toPx2D({gx, midY}).x) + 0.5f;
                const bool z0 = std::abs(gx) <= gxStep * 1e-4;
                uiRenderer.pushLine({px, plotR.y}, {px, plotR.w}, plotR, 1.0f, z0 ? packRgba8(0x36, 0x36, 0x36, 255) : packRgba8(0x20, 0x20, 0x20, 255));
                uiRenderer.pushText(fmtCompact(z0 ? 0.0 : gx, 3), px + 2.0f * sc, plotR.w - 13.0f * sc, plotR, FontKind::Mono, 10.0f * sc, packRgba8(0x88, 0x88, 0x88, 255));
            }
            for (f64 gy = std::ceil(visLo.y / gyStep) * gyStep; gy <= visHi.y + gyStep * 1e-4; gy += gyStep) {
                const f32 py = std::round(toPx2D({midX, gy}).y) + 0.5f;
                const bool z0 = std::abs(gy) <= gyStep * 1e-4;
                uiRenderer.pushLine({plotR.x, py}, {plotR.z, py}, plotR, 1.0f, z0 ? packRgba8(0x36, 0x36, 0x36, 255) : packRgba8(0x20, 0x20, 0x20, 255));
                uiRenderer.pushText(fmtCompact(z0 ? 0.0 : gy, 3), plotR.x + 4.0f * sc, py - 11.0f * sc, plotR, FontKind::Mono, 10.0f * sc, packRgba8(0x88, 0x88, 0x88, 255));
            }

            // Polyline curve
            for (size_t s = 0; s + 1 < pts2.size(); ++s) {
                uiRenderer.pushLine(toPx2D(pts2[s]), toPx2D(pts2[s + 1]), plotR, 1.8f * sc, packRgba8(255, 186, 72, 240));
            }
            // Keyframe points (union of trX and trY key times)
            std::vector<f64> kFrames;
            for (const auto& kf : trX.keys) kFrames.push_back(kf.frame);
            for (const auto& kf : trY.keys) kFrames.push_back(kf.frame);
            std::sort(kFrames.begin(), kFrames.end());
            kFrames.erase(std::unique(kFrames.begin(), kFrames.end(), [](f64 a, f64 b) { return std::abs(a - b) < 1e-4; }), kFrames.end());

            for (f64 kf : kFrames) {
                const Vec2f kp = toPx2D({trX.evaluate(kf), trY.evaluate(kf)});
                const f32 ks = (curvesDragKind_ == 4u && std::abs(kf - curves2dDragFrame_) < 1e-4) ? (5.0f * sc) : (3.8f * sc);
                uiRenderer.pushRect({kp.x - ks, kp.y - ks, kp.x + ks, kp.y + ks}, plotR,
                                    palette::kAnimKeyed, 1.0f, palette::kBgBlack, 1.0f);
            }
            const Vec2f curPx = toPx2D({trX.evaluate(tl.currentFrame), trY.evaluate(tl.currentFrame)});
            const f32 cs = 4.5f * sc;
            uiRenderer.pushRect({curPx.x - cs, curPx.y - cs, curPx.x + cs, curPx.y + cs}, plotR,
                                packRgba8(255, 255, 255, 255), cs, palette::kBgBlack, 1.0f);

            // Hover readout & click-to-seek / drag key
            if (insideRect(input.mouseX, input.mouseY, plotR) && !menuOpen_) {
                f32 bestSampleD = 1e9f;
                size_t bestSi = 0;
                for (size_t s = 0; s < pts2.size(); ++s) {
                    const Vec2f sp = toPx2D(pts2[s]);
                    const f32 d = std::hypot(input.mouseX - sp.x, input.mouseY - sp.y);
                    if (d < bestSampleD) { bestSampleD = d; bestSi = s; }
                }
                if (bestSampleD <= 18.0f * sc && bestSi < sampleFrames.size()) {
                    const std::string ro = "f=" + fmtCompact(sampleFrames[bestSi], 1) +
                                           "  X=" + fmtCompact(pts2[bestSi].x, 3) +
                                           "  Y=" + fmtCompact(pts2[bestSi].y, 3);
                    uiRenderer.pushText(ro, plotR.x + 6.0f * sc, plotR.y + 4.0f * sc, plotR, FontKind::Mono, 11.0f * sc, palette::kTextEdit);
                }
                if (input.leftJustPressed && !input.altDown && curvesDragKind_ == 0u) {
                    bool hitKey2d = false;
                    for (f64 kf : kFrames) {
                        const Vec2f kp = toPx2D({trX.evaluate(kf), trY.evaluate(kf)});
                        if (std::hypot(input.mouseX - kp.x, input.mouseY - kp.y) <= 10.0f * sc) {
                            curvesDragKind_     = 4u;
                            curvesDragMoved_    = false;
                            curvesDragStartPxX_ = input.mouseX;
                            curvesDragStartPxY_ = input.mouseY;
                            curves2dDragFrame_  = kf;
                            curvesBeforeTracks_ = allTracks;
                            hitKey2d            = true;
                            break;
                        }
                    }
                    if (!hitKey2d && bestSampleD <= 18.0f * sc && bestSi < sampleFrames.size()) {
                        if (tl.playing) scene.animation().stopPlayback();
                        scene.animation().timeline().currentFrame = std::clamp(std::round(sampleFrames[bestSi]), tl.startFrame, tl.endFrame);
                        if (scene.animation().timeline().currentFrame <= tl.startFrame + 1e-6) scene.restoreAllSplinePhysicsToRest();
                        scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
                    }
                }
            }
            if (curvesDragKind_ == 4u) {
                if (input.keyPressed == VK_ESCAPE) {
                    scene.animation().tracksMut() = curvesBeforeTracks_;
                    scene.animation().evaluateIntoScene(scene, tl.currentFrame);
                    curvesDragKind_  = 0u;
                    curvesDragMoved_ = false;
                    curvesBeforeTracks_.clear();
                } else if (input.leftDown) {
                    if (std::hypot(input.mouseX - curvesDragStartPxX_, input.mouseY - curvesDragStartPxY_) > 1.5f) {
                        curvesDragMoved_ = true;
                    }
                    if (curvesDragMoved_) {
                        const Vec2d v2 = pxTo2D(input.mouseX, input.mouseY);
                        scene.animation().setKey(trX.targetGuid, trX.channel, curves2dDragFrame_, v2.x, InterpMode::CubicBezier, trX.propertyPath);
                        scene.animation().setKey(trY.targetGuid, trY.channel, curves2dDragFrame_, v2.y, InterpMode::CubicBezier, trY.propertyPath);
                        scene.animation().evaluateIntoScene(scene, tl.currentFrame);
                    }
                } else {
                    if (curvesDragMoved_) {
                        const auto beforeT = curvesBeforeTracks_;
                        const auto afterT  = scene.animation().tracks();
                        HistoryEntry he{}; he.label = "Edit 2D Curve Key";
                        HistoryCustomOp op{}; op.approxBytes = (beforeT.size() + afterT.size()) * 128u;
                        op.undoFn = [s = &scene, beforeT]() { s->animation().tracksMut() = beforeT; s->animation().evaluateIntoScene(*s, s->animation().timeline().currentFrame); };
                        op.redoFn = [s = &scene, afterT]()  { s->animation().tracksMut() = afterT;  s->animation().evaluateIntoScene(*s, s->animation().timeline().currentFrame); };
                        he.ops.push_back(std::move(op));
                        scene.commitHistory(std::move(he));
                    }
                    curvesDragKind_  = 0u;
                    curvesDragMoved_ = false;
                    curvesBeforeTracks_.clear();
                }
            }
        } else if (hasPlotArea && curvesViewMode_ == 2u && nVis >= 3u) {
            // --- Interactive 3D Z(X, Y) Shaded Bowyer-Watson Delaunay Surface + Cube + Grid + Axes ---
            const u32 idxX = curvesAxisIdx_[0] % nVis;
            const u32 idxY = curvesAxisIdx_[1] % nVis;
            const u32 idxZ = curvesAxisIdx_[2] % nVis;
            const AnimationTrack& trX = allTracks[visTrackIndices[idxX]];
            const AnimationTrack& trY = allTracks[visTrackIndices[idxY]];
            const AnimationTrack& trZ = allTracks[visTrackIndices[idxZ]];

            const auto sampleFrames = collectCurvesSampleFrames({&trX, &trY, &trZ}, tl.startFrame, tl.endFrame);
            std::vector<Vec3d> raw3;
            raw3.reserve(sampleFrames.size());
            Vec3d mn{+1e30, +1e30, +1e30}, mx{-1e30, -1e30, -1e30};
            for (f64 f : sampleFrames) {
                const Vec3d p{trX.evaluate(f), trY.evaluate(f), trZ.evaluate(f)};
                raw3.push_back(p);
                mn.x = std::min(mn.x, p.x); mx.x = std::max(mx.x, p.x);
                mn.y = std::min(mn.y, p.y); mx.y = std::max(mx.y, p.y);
                mn.z = std::min(mn.z, p.z); mx.z = std::max(mx.z, p.z);
            }
            const Vec3d span{std::max(mx.x - mn.x, 1e-5), std::max(mx.y - mn.y, 1e-5), std::max(mx.z - mn.z, 1e-5)};
            auto normPt = [&](Vec3d p) -> Vec3d {
                return {
                    ((p.x - mn.x) / span.x) * 2.0 - 1.0,
                    ((p.y - mn.y) / span.y) * 2.0 - 1.0,
                    ((p.z - mn.z) / span.z) * 2.0 - 1.0,
                };
            };
            std::vector<Vec3d> norm3;
            std::vector<Vec2d> normXY;
            norm3.reserve(raw3.size());
            normXY.reserve(raw3.size());
            for (const Vec3d& p : raw3) {
                const Vec3d np = normPt(p);
                norm3.push_back(np);
                normXY.push_back({np.x, np.y});
            }

            const f32 cw = std::max(1.0f, plotR.z - plotR.x);
            const f32 ch = std::max(1.0f, plotR.w - plotR.y);
            const f32 cx = (plotR.x + plotR.z) * 0.5f + curves3dPan_.x;
            const f32 cy = (plotR.y + plotR.w) * 0.5f + curves3dPan_.y;
            const f64 cY = std::cos(curves3dYaw_), sY = std::sin(curves3dYaw_);
            const f64 cP = std::cos(curves3dPitch_), sP = std::sin(curves3dPitch_);
            const f64 camDist = std::clamp(static_cast<f64>(curves3dDist_), 1.3, 20.0);
            const f64 focalPx = std::min(cw, ch) * 0.85;

            // Map normalized (X, Y, Z=height) -> camera-space (rx, ry, rz) with Z plotted vertically (+up)
            auto toCam3 = [&](Vec3d n) -> Vec3d {
                const f64 rx =  n.x * cY - n.y * sY;
                const f64 rdepth = n.x * sY + n.y * cY;
                const f64 ry =  n.z * cP - rdepth * sP;
                const f64 rz =  n.z * sP + rdepth * cP + camDist;
                return {rx, ry, rz};
            };
            auto proj3 = [&](Vec3d n, f64* outDepth = nullptr) -> Vec2f {
                const Vec3d cam = toCam3(n);
                const f64 zSafe = std::max(cam.z, 0.25);
                if (outDepth) *outDepth = zSafe;
                return {
                    cx + static_cast<f32>((cam.x / zSafe) * focalPx),
                    cy - static_cast<f32>((cam.y / zSafe) * focalPx),
                };
            };

            // Floor grid at z = -1 and normalized bounding cube [-1, 1]^3
            const u32 gridCol = packRgba8(0x2A, 0x2D, 0x34, 255);
            const u32 cubeCol = packRgba8(0x3A, 0x3E, 0x48, 200);
            for (int gi = -2; gi <= 2; ++gi) {
                const f64 g = static_cast<f64>(gi) * 0.5;
                uiRenderer.pushLine(proj3({g, -1.0, -1.0}), proj3({g, 1.0, -1.0}), plotR, 1.0f, gridCol);
                uiRenderer.pushLine(proj3({-1.0, g, -1.0}), proj3({1.0, g, -1.0}), plotR, 1.0f, gridCol);
            }
            static constexpr std::array<std::pair<Vec3d, Vec3d>, 12> kCubeEdges = {{
                {{-1,-1,-1},{ 1,-1,-1}}, {{ 1,-1,-1},{ 1, 1,-1}}, {{ 1, 1,-1},{-1, 1,-1}}, {{-1, 1,-1},{-1,-1,-1}},
                {{-1,-1, 1},{ 1,-1, 1}}, {{ 1,-1, 1},{ 1, 1, 1}}, {{ 1, 1, 1},{-1, 1, 1}}, {{-1, 1, 1},{-1,-1, 1}},
                {{-1,-1,-1},{-1,-1, 1}}, {{ 1,-1,-1},{ 1,-1, 1}}, {{ 1, 1,-1},{ 1, 1, 1}}, {{-1, 1,-1},{-1, 1, 1}},
            }};
            for (const auto& [ea, eb] : kCubeEdges) {
                uiRenderer.pushLine(proj3(ea), proj3(eb), plotR, 1.0f, cubeCol);
            }
            // Colored XYZ axes originating from (-1, -1, -1)
            const Vec2f axO = proj3({-1.0, -1.0, -1.0});
            const Vec2f axX = proj3({ 1.05, -1.0, -1.0});
            const Vec2f axY = proj3({-1.0,  1.05, -1.0});
            const Vec2f axZ = proj3({-1.0, -1.0,  1.05});
            uiRenderer.pushLine(axO, axX, plotR, 1.5f * sc, palette::kAxisX);
            uiRenderer.pushLine(axO, axY, plotR, 1.5f * sc, palette::kAxisY);
            uiRenderer.pushLine(axO, axZ, plotR, 1.5f * sc, palette::kAxisZ);
            uiRenderer.pushText("X", axX.x + 3.0f * sc, axX.y - 6.0f * sc, plotR, FontKind::Mono, 11.0f * sc, palette::kAxisX);
            uiRenderer.pushText("Y", axY.x + 3.0f * sc, axY.y - 6.0f * sc, plotR, FontKind::Mono, 11.0f * sc, palette::kAxisY);
            uiRenderer.pushText("Z", axZ.x + 3.0f * sc, axZ.y - 6.0f * sc, plotR, FontKind::Mono, 11.0f * sc, palette::kAxisZ);

            // Bowyer-Watson 2D Delaunay triangulation + depth-sorted shaded triangles!
            std::vector<u32> uniqToRaw;
            const auto dTris = buildCurvesDelaunay2D(normXY, uniqToRaw);
            if (!dTris.empty()) {
                struct RenderTri {
                    Vec2f a, b, c;
                    f64   depth;
                    u32   fillCol;
                };
                std::vector<RenderTri> rTris;
                rTris.reserve(dTris.size());
                const Vec3d lightDir = normalize(Vec3d{0.45, 0.35, 0.82});
                for (const auto& t : dTris) {
                    const Vec3d& pA = norm3[uniqToRaw[t.a]];
                    const Vec3d& pB = norm3[uniqToRaw[t.b]];
                    const Vec3d& pC = norm3[uniqToRaw[t.c]];
                    f64 dA = 0.0, dB = 0.0, dC = 0.0;
                    const Vec2f sA = proj3(pA, &dA);
                    const Vec2f sB = proj3(pB, &dB);
                    const Vec2f sC = proj3(pC, &dC);
                    const Vec3d nrm = normalize(cross(pB - pA, pC - pA));
                    const f32 ndotl = static_cast<f32>(std::abs(dot(nrm, lightDir)));
                    const f32 shade = 0.42f + 0.58f * ndotl;
                    const f32 hFrac = static_cast<f32>(std::clamp(((pA.z + pB.z + pC.z) / 3.0) * 0.5 + 0.5, 0.0, 1.0));
                    const Vec3f base = curvesHeightColor5Stop(hFrac);
                    const u32 col = packRgba8Float(std::min(1.0f, base.x * shade),
                                                   std::min(1.0f, base.y * shade),
                                                   std::min(1.0f, base.z * shade), 0.78f);
                    rTris.push_back({sA, sB, sC, (dA + dB + dC) / 3.0, col});
                }
                std::sort(rTris.begin(), rTris.end(), [](const RenderTri& a, const RenderTri& b) {
                    return a.depth > b.depth;
                });
                const u32 wireEdgeCol = packRgba8(20, 24, 30, 85);
                for (const auto& rt : rTris) {
                    uiRenderer.pushTriangle(rt.a, rt.b, rt.c, plotR, rt.fillCol);
                    uiRenderer.pushLine(rt.a, rt.b, plotR, 0.8f, wireEdgeCol);
                    uiRenderer.pushLine(rt.b, rt.c, plotR, 0.8f, wireEdgeCol);
                    uiRenderer.pushLine(rt.c, rt.a, plotR, 0.8f, wireEdgeCol);
                }
            } else {
                // Near-collinear fallback: drop curtains to floor z=-1
                for (size_t s = 0; s + 1 < norm3.size(); s += std::max<size_t>(1, norm3.size() / 24u)) {
                    const Vec3d p0 = norm3[s];
                    uiRenderer.pushLine(proj3(p0), proj3({p0.x, p0.y, -1.0}), plotR, 0.9f, packRgba8(90, 130, 165, 110));
                }
            }

            // 3D curve trajectory + current-frame marker on top
            for (size_t s = 0; s + 1 < norm3.size(); ++s) {
                uiRenderer.pushLine(proj3(norm3[s]), proj3(norm3[s + 1]), plotR, 1.8f * sc, packRgba8(92, 226, 214, 245));
            }
            const Vec3d curN = normPt({trX.evaluate(tl.currentFrame), trY.evaluate(tl.currentFrame), trZ.evaluate(tl.currentFrame)});
            const Vec2f curPx = proj3(curN);
            const f32 cs = 4.5f * sc;
            uiRenderer.pushRect({curPx.x - cs, curPx.y - cs, curPx.x + cs, curPx.y + cs}, plotR,
                                packRgba8(255, 255, 255, 255), cs, palette::kBgBlack, 1.0f);

            // LMB Orbit drag
            if (input.leftJustPressed && !input.altDown && insideRect(input.mouseX, input.mouseY, plotR) && !menuOpen_ && curvesDragKind_ == 0u) {
                curvesDragKind_ = 5u;
            }
            if (curvesDragKind_ == 5u) {
                if (input.leftDown) {
                    curves3dYaw_   += input.mouseDeltaX * 0.01f;
                    curves3dPitch_  = std::clamp(curves3dPitch_ + input.mouseDeltaY * 0.01f, -1.45f, 1.45f);
                } else {
                    curvesDragKind_ = 0u;
                }
            }
        }

        // Shared bottom 16px #1b1b1b Track Strip (key drag + Ctrl-copy + Alt-marquee + click-to-seek!)
        if (trackR.w > trackR.y + 0.5f) {
            uiRenderer.pushRect(trackR, cr, packRgba8(0x1B, 0x1B, 0x1B, 255));
            const f32 trW = std::max(1.0f, trackR.z - trackR.x);
            auto trackFrameToX = [&](f64 f) -> f32 {
                return (curvesViewMode_ == 0u)
                    ? (trackR.x + static_cast<f32>((f - curvesViewF0_) / viewSpanF) * trW)
                    : (trackR.x + static_cast<f32>((f - tl.startFrame) / tlSpanF) * trW);
            };
            auto trackXToFrame = [&](f32 x) -> f64 {
                return (curvesViewMode_ == 0u)
                    ? (curvesViewF0_ + (static_cast<f64>(x - trackR.x) / static_cast<f64>(trW)) * viewSpanF)
                    : (tl.startFrame + (static_cast<f64>(x - trackR.x) / static_cast<f64>(trW)) * tlSpanF);
            };
            const f64 trSpan = (curvesViewMode_ == 0u) ? viewSpanF : tlSpanF;
            for (f64 bf : {tl.startFrame, tl.endFrame}) {
                const f32 bx = std::round(trackFrameToX(bf)) + 0.5f;
                uiRenderer.pushLine({bx, cr.y}, {bx, cr.w}, cr, 1.0f, packRgba8(0x71, 0x83, 0x98, 255));
            }
            const f32 keyW = std::max(8.0f * sc, trW / static_cast<f32>(std::max(trSpan, 1.0)));
            const auto& tracksNow = scene.animation().tracks();
            for (size_t ti : visTrackIndices) {
                if (ti >= tracksNow.size()) continue;
                const auto& tr = tracksNow[ti];
                for (size_t ki = 0; ki < tr.keys.size(); ++ki) {
                    const f32 kx = trackFrameToX(tr.keys[ki].frame);
                    if (kx < trackR.x - keyW || kx > trackR.z + keyW) continue;
                    bool isSel = (static_cast<i32>(ti) == curvesSelTrack_ && static_cast<i32>(ki) == curvesSelKey_);
                    if (!isSel) {
                        for (const auto& mk : curvesMultiSel_) {
                            if (mk.first == static_cast<i32>(ti) && mk.second == static_cast<i32>(ki)) { isSel = true; break; }
                        }
                    }
                    const Vec4f kr{kx - keyW * 0.5f, trackR.y, kx + keyW * 0.5f, trackR.w};
                    uiRenderer.pushRect(kr, trackR,
                                        isSel ? packRgba8(0x91, 0x75, 0x44, 255) : packRgba8(0x56, 0x5B, 0x63, 255),
                                        0.0f,
                                        isSel ? packRgba8(0xD5, 0xB8, 0x75, 255) : packRgba8(0x92, 0x99, 0xA3, 255),
                                        keyW >= 3.0f ? 1.0f : 0.0f);
                }
            }
            const f64 pxPerFrame = static_cast<f64>(trW) / std::max(trSpan, 1.0);
            static constexpr f64 kNiceSteps[] = {1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0};
            f64 labelStep = 10.0;
            for (f64 ns : kNiceSteps) {
                if (ns * pxPerFrame >= 58.0 * static_cast<f64>(sc)) { labelStep = ns; break; }
                labelStep = ns;
            }
            const f64 trF0 = (curvesViewMode_ == 0u) ? curvesViewF0_ : tl.startFrame;
            const f64 trF1 = (curvesViewMode_ == 0u) ? curvesViewF1_ : tl.endFrame;
            const f64 firstLbl = std::ceil(trF0 / labelStep) * labelStep;
            const f32 txtY = trackR.y + std::max(0.0f, (trackH - 14.0f * sc) * 0.5f);
            for (f64 f = firstLbl; f <= trF1 + 1e-6; f += labelStep) {
                const std::string lbl = std::to_string(static_cast<long long>(std::llround(f)));
                const f32 lx = trackFrameToX(f) - static_cast<f32>(lbl.size()) * 4.2f * sc;
                uiRenderer.pushText(lbl, lx, txtY, trackR, FontKind::Mono, 14.0f * sc, packRgba8(0xB6, 0xB6, 0xB6, 255));
            }
            const f32 phX = trackFrameToX(tl.currentFrame);
            uiRenderer.pushLine({phX, trackR.y}, {phX, trackR.w}, trackR, 1.0f, palette::kTextEdit);
            uiRenderer.pushTriangle({phX - 4.0f * sc, trackR.y}, {phX + 4.0f * sc, trackR.y},
                                    {phX, trackR.y + 4.0f * sc}, trackR, palette::kTextEdit);

            // Track-strip interaction: Alt+drag marquee, click/drag/Ctrl-copy key marker, else playhead scrub!
            if (input.leftJustPressed && insideRect(input.mouseX, input.mouseY, trackR) && !menuOpen_ && curvesDragKind_ == 0u) {
                if (input.altDown) {
                    curvesMarqueeActive_ = true;
                    curvesTrackMarquee_  = true;
                    curvesMarqueeStartX_ = input.mouseX;
                    curvesMarqueeStartY_ = trackR.y;
                    if (!input.shiftDown) curvesMultiSel_.clear();
                } else {
                    std::vector<std::pair<i32, i32>> hitKeys;
                    for (size_t ti : visTrackIndices) {
                        if (ti >= tracksNow.size()) continue;
                        const auto& tr = tracksNow[ti];
                        for (size_t ki = 0; ki < tr.keys.size(); ++ki) {
                            const f32 kx = trackFrameToX(tr.keys[ki].frame);
                            if (std::abs(input.mouseX - kx) <= keyW * 0.5f) {
                                hitKeys.emplace_back(static_cast<i32>(ti), static_cast<i32>(ki));
                            }
                        }
                    }
                    if (!hitKeys.empty()) {
                        bool anyAlreadySel = false;
                        for (const auto& hk : hitKeys) {
                            if (std::find(curvesMultiSel_.begin(), curvesMultiSel_.end(), hk) != curvesMultiSel_.end()) {
                                anyAlreadySel = true; break;
                            }
                        }
                        if (!anyAlreadySel) {
                            if (!input.shiftDown) curvesMultiSel_.clear();
                            for (const auto& hk : hitKeys) curvesMultiSel_.push_back(hk);
                        }
                        curvesSelTrack_       = hitKeys[0].first;
                        curvesSelKey_         = hitKeys[0].second;
                        curvesDragKind_       = 8u;
                        curvesDragMoved_      = false;
                        curvesDragCopied_     = input.ctrlDown;
                        curvesDragStartFrame_ = trackXToFrame(input.mouseX);
                        curvesDragStartPxX_   = input.mouseX;
                        curvesDragStartPxY_   = input.mouseY;
                        curvesBeforeTracks_   = tracksNow;
                    } else {
                        timelineDragging_ = true;
                        if (tl.playing) scene.animation().stopPlayback();
                    }
                }
            }
            if (curvesMarqueeActive_ && curvesTrackMarquee_) {
                const f32 mx0 = std::min(curvesMarqueeStartX_, input.mouseX);
                const f32 mx1 = std::max(curvesMarqueeStartX_, input.mouseX);
                uiRenderer.pushRect({mx0, trackR.y, mx1, trackR.w}, trackR, packRgba8(0x63, 0x94, 0xFF, 45), 0.0f, packRgba8(0x63, 0x94, 0xFF, 255), 1.0f);
                if (input.keyPressed == VK_ESCAPE) {
                    curvesMarqueeActive_ = false;
                    curvesTrackMarquee_  = false;
                } else if (!input.leftDown) {
                    curvesMarqueeActive_ = false;
                    curvesTrackMarquee_  = false;
                    for (size_t ti : visTrackIndices) {
                        if (ti >= tracksNow.size()) continue;
                        const auto& tr = tracksNow[ti];
                        for (size_t ki = 0; ki < tr.keys.size(); ++ki) {
                            const f32 kx = trackFrameToX(tr.keys[ki].frame);
                            if (kx >= mx0 && kx <= mx1) {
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
            if (curvesDragKind_ == 8u) {
                if (input.keyPressed == VK_ESCAPE) {
                    scene.animation().tracksMut() = curvesBeforeTracks_;
                    scene.animation().evaluateIntoScene(scene, tl.currentFrame);
                    curvesDragKind_  = 0u;
                    curvesDragMoved_ = false;
                    curvesBeforeTracks_.clear();
                } else if (input.leftDown) {
                    const f64 dFrame = std::round(trackXToFrame(input.mouseX) - curvesDragStartFrame_);
                    if (std::abs(dFrame) >= 1.0) curvesDragMoved_ = true;
                    if (curvesDragMoved_) {
                        auto& mutTracks = scene.animation().tracksMut();
                        mutTracks = curvesBeforeTracks_;
                        for (const auto& [mti, mki] : curvesMultiSel_) {
                            if (mti < 0 || static_cast<size_t>(mti) >= mutTracks.size()) continue;
                            auto& mtr = mutTracks[static_cast<size_t>(mti)];
                            if (mki < 0 || static_cast<size_t>(mki) >= mtr.keys.size()) continue;
                            if (curvesDragCopied_) {
                                Keyframe cp = mtr.keys[static_cast<size_t>(mki)];
                                cp.frame = std::clamp(cp.frame + dFrame, tl.startFrame, tl.endFrame);
                                mtr.keys.push_back(cp);
                            } else {
                                mtr.keys[static_cast<size_t>(mki)].frame = std::clamp(mtr.keys[static_cast<size_t>(mki)].frame + dFrame, tl.startFrame, tl.endFrame);
                            }
                        }
                        for (auto& mtr : mutTracks) {
                            std::sort(mtr.keys.begin(), mtr.keys.end(), [](const Keyframe& a, const Keyframe& b) { return a.frame < b.frame; });
                            mtr.recomputeAutoTangents();
                        }
                        scene.animation().evaluateIntoScene(scene, tl.currentFrame);
                    }
                } else {
                    if (curvesDragMoved_) {
                        const auto beforeT = curvesBeforeTracks_;
                        const auto afterT  = scene.animation().tracks();
                        HistoryEntry he{}; he.label = curvesDragCopied_ ? "Copy Curve Keys" : "Move Curve Keys";
                        HistoryCustomOp op{}; op.approxBytes = (beforeT.size() + afterT.size()) * 128u;
                        op.undoFn = [s = &scene, beforeT]() { s->animation().tracksMut() = beforeT; s->animation().evaluateIntoScene(*s, s->animation().timeline().currentFrame); };
                        op.redoFn = [s = &scene, afterT]()  { s->animation().tracksMut() = afterT;  s->animation().evaluateIntoScene(*s, s->animation().timeline().currentFrame); };
                        he.ops.push_back(std::move(op));
                        scene.commitHistory(std::move(he));
                    }
                    curvesDragKind_  = 0u;
                    curvesDragMoved_ = false;
                    curvesBeforeTracks_.clear();
                }
            }
            if (timelineDragging_) {
                if (input.leftDown) {
                    const f64 targetF = std::clamp(std::round(trackXToFrame(input.mouseX)), tl.startFrame, tl.endFrame);
                    scene.animation().timeline().currentFrame = targetF;
                    if (targetF <= tl.startFrame + 1e-6) scene.restoreAllSplinePhysicsToRest();
                    scene.animation().evaluateIntoScene(scene, targetF);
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
        uiRenderer.pushRect(mr, lastBrowserRect_, 0, 0.0f, packRgba8(0x63, 0x94, 0xFF, 255), 1.0f);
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
        if (!input.ctrlDown && hovAct >= kActNumEditBase && hovAct < kActNumEditBase + kMaxNumericFieldId) {
            const u32 fid = hovAct - kActNumEditBase;
            const auto spec = numericFieldSpec(fid, scene, displayUnitScale(displayUnit_));
            const f64 cur = getCurrentNumericValue(scene, gizmo.coordSpace(), gizmo.pivotEdit(), fid, state, meshes, compSel);
            const f64 mult = input.shiftDown ? 10.0 : (input.altDown ? 0.1 : 1.0);
            const f64 step = numericWheelArrowStep(fid, scene, cur, displayUnitScale(displayUnit_)) * mult;
            f64 nextVal = clampToNumericSpec(spec, cur + (input.wheelDelta > 0.0f ? step : -step));
            if (spec.isInt) nextVal = clampToNumericSpec(spec, std::round(nextVal));
            if (fid >= kPosX && fid <= kSclZ) {
                applyCoordField(scene, bus, gizmo.coordSpace(), gizmo.pivotEdit(), fid, nextVal, true, meshes, compSel);
                if (uvProjDirty_) hostEvent = EditorHostEvent::UvProjectionEdited;
                else if (hasPendingCompCoordDelta_) hostEvent = EditorHostEvent::ApplyComponentCoordDelta;
            } else if (isMaterialField(fid)) {
                applyMaterialField(scene, bus, fid, nextVal, true);
            } else {
                const EditorHostEvent ev = applyLightOrGenField(scene, fid, nextVal, true);
                if (ev != EditorHostEvent::None) hostEvent = ev;
            }
            if (editFieldId_ == fid) {
                editStartValue_      = nextVal;
                editBuffer_          = fmtCompact(nextVal, spec.prec);
                editCaret_           = editBuffer_.size();
                editDirty_           = false;
                editSelectAll_       = false;
                editFieldMixedBlank_ = false;
                snapshotNumericEditSession(fid, nextVal);
            }
        } else if (!input.ctrlDown &&
                   (hovAct == kActParamHwTypeCyc || hovAct == kActParamHwSizeCyc || hovAct == kActParamBoltLenCyc ||
                    hovAct == kActLightKindCycle || hovAct == kActClnSurfDistCyc || hovAct == kActStockCarPresetCyc)) {
            const EntityId selE = scene.selectedEntity();
            i32 cnt = 0, curI = 0;
            if (enumCountAndCurrent(hovAct, selE, cnt, curI) && cnt > 1) {
                const i32 dir = (input.wheelDelta > 0.0f) ? 1 : -1;
                const i32 nxt = std::clamp(curI + dir, 0, cnt - 1);
                if (nxt != curI) applyEnumIndex(hovAct, selE, nxt, true);
            }
        } else if (input.mouseInside && showCurves_ && insideRect(input.mouseX, input.mouseY, lastCurvesCanvasRect_)) {
            const f64 zoomMul = (input.wheelDelta > 0.0f) ? 0.85 : 1.18;
            if (curvesViewMode_ == 0u) {
                const bool onlyVal  = input.shiftDown && !input.ctrlDown;
                const bool onlyTime = input.ctrlDown && !input.shiftDown;
                if (!onlyVal) {
                    const f64 span = std::max(curvesViewF1_ - curvesViewF0_, 1e-3);
                    const f64 frac = std::clamp(static_cast<f64>(input.mouseX - lastCurvesCanvasRect_.x) /
                                                std::max<f64>(lastCurvesCanvasRect_.z - lastCurvesCanvasRect_.x, 1.0), 0.0, 1.0);
                    const f64 anchorF = curvesViewF0_ + frac * span;
                    const f64 newSpan = std::clamp(span * zoomMul, 1.0, 1e6);
                    curvesViewF0_ = anchorF - frac * newSpan;
                    curvesViewF1_ = curvesViewF0_ + newSpan;
                }
                if (!onlyTime) {
                    curvesValHalfSpan_ = std::clamp(curvesValHalfSpan_ * zoomMul, 1e-4, 1e8);
                }
            } else if (curvesViewMode_ == 1u) {
                curves2dZoom_ = std::clamp(curves2dZoom_ / static_cast<f32>(zoomMul), 0.1f, 50.0f);
            } else {
                curves3dDist_ = std::clamp(curves3dDist_ * static_cast<f32>(zoomMul), 1.3f, 20.0f);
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
                matListScrollDip_ = std::clamp(matListScrollDip_ - step, 0.0f, lastMatListMaxScrollDip_);
            } else if (activeTab_ == PanelTab::Textures) {
                texGridScrollDip_ = std::clamp(texGridScrollDip_ - step, 0.0f, lastTexGridMaxScrollDip_);
            } else {
                panelScrollDip_ = std::clamp(panelScrollDip_ - step, 0.0f, lastPanelMaxScrollDip_);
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

    // Blur-commit active numeric field or inline text edit if user presses anywhere outside!
    if (input.leftJustPressed && editFieldId_ != kNumNone && actPressed != kActNumEditBase + editFieldId_) {
        commitActiveNumericField(false);
    }
    if (input.leftJustPressed && textEditMode_ != TextEditMode::None) {
        const bool insideEdit = (lastTextEditRect_.z > lastTextEditRect_.x) &&
                                insideRect(input.mouseX, input.mouseY, lastTextEditRect_);
        if (!insideEdit) commitActiveTextEdit();
    }
    if (input.leftJustPressed && refDropFocused_ &&
        actPressed != kActClnPickTarget && actPressed != kActInstancePick && actPressed != kActTargetPick) {
        refDropFocused_ = false;
    }

    // Start resizing #obWrap on #treeResize (6px seam straddling top of #tabstrip) OR anywhere on non-button #tabstrip background (matching HTML #tabstrip.onpointerdown!), or #frame-curves-divider
    auto isTabStripBtn = [](u32 act) -> bool {
        return (act >= kActTabBase && act < kActTabBase + 16u) ||
               act == kActMatAdd || act == kActMatCleanup;
    };
    const bool hoverTreeSeam =
        (input.mouseX >= lastTabstripRect_.x && input.mouseX <= lastTabstripRect_.z &&
         input.mouseY >= lastTabstripRect_.y - 3.0f * sc &&
         input.mouseY <= lastTabstripRect_.y + 3.0f * sc);
    const bool hoverTabstripBg =
        insideRect(input.mouseX, input.mouseY, lastTabstripRect_) &&
        !isTabStripBtn(yoga.hoveredAction()) && !isTabStripBtn(actPressed);
    const bool hoverCurvesDivider =
        showCurves_ && curvesDividerNode != 0 && [&]() {
            const Vec4f dvr = yoga.nodeRectPx(curvesDividerNode);
            return input.mouseX >= dvr.x && input.mouseX <= dvr.z &&
                   input.mouseY >= dvr.y - 3.0f * sc && input.mouseY <= dvr.w + 3.0f * sc;
        }();
    if (input.middleJustPressed && !menuOpen_ && !showHelp_ && !showDoc_) {
        if (insideRect(input.mouseX, input.mouseY, lastPanelsRect_)) {
            panelPanning_       = true;
            panelPanStartY_     = input.mouseY;
            panelPanStartScroll_ = (activeTab_ == PanelTab::Materials) ? matListScrollDip_
                                 : (activeTab_ == PanelTab::Textures)  ? texGridScrollDip_
                                                                       : panelScrollDip_;
        } else if (insideRect(input.mouseX, input.mouseY, lastBrowserRect_)) {
            browserPanning_        = true;
            browserPanStartY_      = input.mouseY;
            browserPanStartScroll_ = browserScrollRows_;
        }
    }

    if (input.leftJustPressed && !menuOpen_) {
        const bool onTreeResize = (hoverTreeSeam && !isTabStripBtn(actPressed)) || hoverTabstripBg;
        if (onTreeResize) {
            treeResizing_        = true;
            treeResizeMoved_     = false;
            treeResizeStartY_    = input.mouseY;
            treeResizeStartH_    = treeHeightDip_;
            treeResizeStartPref_ = preferredTreeHeightDip_;
        } else if (hoverCurvesDivider) {
            curvesResizing_        = true;
            curvesResizeMoved_     = false;
            curvesResizeStartY_    = input.mouseY;
            curvesResizeStartH_    = curvesHeightDip_;
            curvesResizeStartPref_ = preferredCurvesHeightDip_;
        }
        if (showHelp_ && lastHelpRect_.z > lastHelpRect_.x &&
            !insideRect(input.mouseX, input.mouseY, lastHelpRect_)) {
            showHelp_ = false;
        }
    }

    // Dismiss popup menu if clicking outside it (preserve hover-menu origin press for drag-release!)
    const bool menuWasOpen = menuOpen_;
    const bool pressOnHoverFileOwner =
        input.leftJustPressed && menuOpen_ &&
        ((menuOwner_ == "recents" && insideRect(input.mouseX, input.mouseY, lastOpenBtnRect_)) ||
         (menuOwner_ == "save-formats" && insideRect(input.mouseX, input.mouseY, lastSaveBtnRect_)));
    if (menuOpen_ && (input.leftJustPressed || input.rightClicked) &&
        !insideRect(input.mouseX, input.mouseY, lastMenuRect_) && !pressOnHoverFileOwner) {
        closeContextMenu();
    }
    if (pressOnHoverFileOwner) {
        menuDragReleaseArmed_ = true;
        menuPressOriginAct_   = (menuOwner_ == "recents") ? kActFileOpenMenu : kActFileSaveMenu;
    }

    // Start Press Gestures (Scrubbing, HSL bars, Camera drag-down, Tree paint, Browser DnD, Asset DnD)
    if (actPressed != 0 && !menuOpen_ && !menuWasOpen && !treeResizing_ && !curvesResizing_) {
        if (actPressed == kActCamBtn) {
            camBtnPressed_ = true;
            camBtnDragged_ = false;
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
        } else if (actPressed >= kActNumScrubBase && actPressed < kActNumScrubBase + kMaxNumericFieldId) {
            const u32 fid = actPressed - kActNumScrubBase;
            if (input.shiftDown) {
                Guid128 g{}; AnimChannelKind ch = AnimChannelKind::PosX; std::string pp, lbl;
                if (resolveFieldAnimChannel(scene, fid, g, ch, pp, nullptr, &lbl)) {
                    if (const auto* tr = scene.animation().findTrack(g, ch, pp); tr && !tr->keys.empty()) {
                        openCurveChannels({{g, ch, pp, lbl}}, true);
                        showToast("Appended channel to Curves");
                    }
                }
            } else {
                startNumericScrub(fid);
            }
        } else if (actPressed >= kActNumEditBase && actPressed < kActNumEditBase + kMaxNumericFieldId && !input.shiftDown) {
            pendingNumScrubField_  = actPressed - kActNumEditBase;
            pendingNumScrubStartX_ = input.mouseX;
            pendingNumScrubStartY_ = input.mouseY;
        } else if (actPressed == kActLightKindCycle ||
                   actPressed == kActParamHwSizeCyc || actPressed == kActParamHwTypeCyc || actPressed == kActParamBoltLenCyc ||
                   actPressed == kActClnSurfDistCyc || actPressed == kActStockCarPresetCyc ||
                   (actPressed >= kActMorphInterpBase && actPressed < kActMorphInterpBase + kMaxMorphPoseFields)) {
            const EntityId selE = scene.selectedEntity();
            i32 cnt = 0, startI = 0;
            if (enumCountAndCurrent(actPressed, selE, cnt, startI) && cnt > 1) {
                enumScrubAct_          = actPressed;
                enumScrubStartX_       = input.mouseX;
                enumScrubStartY_       = input.mouseY;
                enumScrubPrevX_        = input.mouseX;
                enumScrubPrevY_        = input.mouseY;
                enumScrubAccumDip_     = 0.0;
                enumScrubSlot_         = 0;
                enumScrubStartIdx_     = startI;
                enumScrubMutated_      = false;
                enumScrubEntity_       = selE;
                enumScrubBeforeAttr_.clear();
                if (!(actPressed >= kActMorphInterpBase && actPressed < kActMorphInterpBase + kMaxMorphPoseFields)) {
                    enumScrubBeforeAttr_ = captureAttrSnaps(scene, selectedSameTypeEntities(scene));
                }
                suppressNextEnumClick_ = false;
            }
        } else if (actPressed == kActMatPreviewDrag && activeMaterial_ < scene.materials().size()) {
            assetDragKind_   = DragAssetKind::Material;
            assetDragging_   = false;
            assetDragStartX_ = input.mouseX;
            assetDragStartY_ = input.mouseY;
            assetDragMatIdx_ = activeMaterial_;
        } else if ((actPressed >= kActMatCardBase && actPressed < kActMatCardBase + 2000u) ||
                   (actPressed >= kActMatCardRenameBase && actPressed < kActMatCardRenameBase + 2000u)) {
            const u32 mi = (actPressed >= kActMatCardRenameBase) ? (actPressed - kActMatCardRenameBase) : (actPressed - kActMatCardBase);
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
                const auto& m = scene.materials()[activeMaterial_];
                u32 ai = m.mapAssets[slotIdx];
                if (ai == kInvalidU32 && (slotIdx == kMapRough || slotIdx == kMapMetal)) ai = m.mapAssets[kMapMetalRough];
                if (ai != kInvalidU32 && ai < scene.textureAssets().size()) {
                    assetDragKind_        = DragAssetKind::Texture;
                    assetDragging_        = false;
                    assetDragSrcSlot_     = slotIdx;
                    assetDragStartX_      = input.mouseX;
                    assetDragStartY_      = input.mouseY;
                    assetDragTexAssetIdx_ = ai;
                    assetDragTexPath_     = scene.textureAssets()[ai].path;
                    assetDragTexSrv_      = matSys.textureSrvForAsset(scene, ai);
                }
            }
        } else if (actPressed >= kActTexCardBase && actPressed < kActTexCardBase + 2000u) {
            const u32 ci = actPressed - kActTexCardBase;
            selectionArea_        = SelectionArea::Textures;
            assetDragKind_        = DragAssetKind::Texture;
            assetDragging_        = false;
            assetDragSrcSlot_     = kInvalidU32;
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
                const bool origVis = (scene.flags()[sl] & kEntityVisible) != 0;
                treePainting_      = true;
                treePaintIsEnable_ = false;
                treePaintVal_      = !origVis;
                treePaintSeen_.clear();
                treePaintOriginals_.clear();
                treePaintSeen_.insert(eid.raw);
                treePaintOriginals_.emplace_back(eid, origVis);
                scene.setVisible(eid, treePaintVal_);
            }
        } else if (actPressed >= kActRowEnableBase && actPressed < kActRowEnableBase + 100000u) {
            const u32 off = actPressed - kActRowEnableBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                const EntityId eid = scene.entityIds()[sl];
                const bool origEn = (scene.flags()[sl] & kEntityEnabled) != 0;
                treePainting_      = true;
                treePaintIsEnable_ = true;
                treePaintVal_      = !origEn;
                treePaintSeen_.clear();
                treePaintOriginals_.clear();
                treePaintSeen_.insert(eid.raw);
                treePaintOriginals_.emplace_back(eid, origEn);
                scene.setEnabled(eid, treePaintVal_);
            }
        } else if (actPressed >= kActRowTagMatBase && actPressed < kActRowTagMatBase + 100000u) {
            const u32 rel = actPressed - kActRowTagMatBase;
            const u32 off = rel / 32u;
            const u32 chipIdx = rel % 32u;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                u32 mid = scene.materialIds()[sl];
                for (const auto& mt : rowMatTagNodes) {
                    if (mt.rowOff == off && mt.chipIdx == chipIdx) { mid = mt.matId; break; }
                }
                browserMatTagDragSrc_     = scene.entityIds()[sl];
                browserMatTagDragChipIdx_ = chipIdx;
                browserMatTagDragMatId_   = mid;
                browserMatTagDragStartX_  = input.mouseX;
                browserMatTagDragStartY_  = input.mouseY;
                browserMatTagDragging_    = false;
            }
        } else if (actPressed >= kActRowSelectBase && actPressed < kActRowSelectBase + 100000u) {
            const u32 off = actPressed - kActRowSelectBase;
            bool onNameBox = false;
            for (const auto& [nOff, nr] : lastVisibleRowNameRects_) {
                if (nOff == off) { onNameBox = insideRect(input.mouseX, input.mouseY, nr); break; }
            }
            if (input.altDown || !onNameBox) {
                browserMarqueeActive_              = true;
                browserMarqueeStartX_              = input.mouseX;
                browserMarqueeStartY_              = input.mouseY;
                browserMarqueeAdd_                 = input.shiftDown;
                browserMarqueeToggle_              = input.ctrlDown;
                browserMarqueeAutoScrollSuppressed_ = false;
                browserMarqueePrevSel_             = scene.selectedEntities();
                browserMarqueePrevPrimary_         = scene.selectedEntity();
                browserMarqueePrevTagKind_         = selectedTagKind_;
                browserMarqueePrevTagOwner_        = selectedTagOwner_;
                browserMarqueePrevTagChip_         = selectedTagChipIdx_;
            } else {
                const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
                const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
                if (firstRow + off < totalRows) {
                    const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                    const EntityId dragE = scene.entityIds()[sl];
                    browserDragEntity_ = dragE;
                    browserDragRoots_.clear();
                    if ((scene.flags()[sl] & kEntitySelected) != 0u) {
                        const auto selRoots = scene.selectedRootsCached();
                        browserDragRoots_.assign(selRoots.begin(), selRoots.end());
                    }
                    if (browserDragRoots_.empty()) browserDragRoots_.push_back(dragE);
                    browserDragStartX_ = input.mouseX;
                    browserDragStartY_ = input.mouseY;
                    browserDragging_   = false;
                    browserDropRowOff_ = kInvalidU32;
                    browserDropToRoot_ = false;
                    browserDragAutoScrollSuppressed_ = false;
                }
            }
        }
    }

    // ArrowDown while hovering #btnRender opens the 32x32 Target popup (OP-14.02 keyboard parity!)
    if (!menuOpen_ && input.keyPressed == VK_DOWN && yoga.hoveredAction() == kActCamBtn) {
        openCameraTargetMenu(lastCamBtnRect_.x, lastCamBtnRect_.w, false);
    }

    // Start Materials Shelf empty-space marquee selection (OP-13.03)
    if (input.leftJustPressed && !menuWasOpen && !menuOpen_ && !treeResizing_ && !matMarqueeActive_ &&
        activeTab_ == PanelTab::Materials && actPressed == 0 &&
        insideRect(input.mouseX, input.mouseY, lastPanelsRect_)) {
        selectionArea_       = SelectionArea::Materials;
        matMarqueeActive_    = true;
        matMarqueeStartX_    = input.mouseX;
        matMarqueeStartY_    = input.mouseY;
        matMarqueeAdd_       = input.shiftDown;
        matMarqueeToggle_    = input.ctrlDown;
        matMarqueePrevSel_   = selectedMaterials_;
        matMarqueePrevActive_ = activeMaterial_;
    }

    if (matMarqueeActive_) {
        if (input.keyPressed == VK_ESCAPE) {
            selectedMaterials_ = matMarqueePrevSel_;
            activeMaterial_    = matMarqueePrevActive_;
            matMarqueeActive_  = false;
            matMarqueePrevSel_.clear();
        } else {
            const f32 x0 = std::min(matMarqueeStartX_, input.mouseX);
            const f32 y0 = std::min(matMarqueeStartY_, input.mouseY);
            const f32 x1 = std::max(matMarqueeStartX_, input.mouseX);
            const f32 y1 = std::max(matMarqueeStartY_, input.mouseY);
            if ((x1 - x0) > 3.0f || (y1 - y0) > 3.0f) {
                std::unordered_set<u32> nextSel;
                if (matMarqueeAdd_ || matMarqueeToggle_) nextSel = matMarqueePrevSel_;
                for (const auto& [mi, cr] : lastMatCardRects_) {
                    if (cr.z >= x0 && cr.x <= x1 && cr.w >= y0 && cr.y <= y1 && !scene.isDefaultMaterial(mi)) {
                        if (matMarqueeToggle_) {
                            if (matMarqueePrevSel_.contains(mi)) nextSel.erase(mi);
                            else nextSel.insert(mi);
                        } else {
                            nextSel.insert(mi);
                        }
                    }
                }
                selectedMaterials_ = std::move(nextSel);
                if (!selectedMaterials_.empty() && !selectedMaterials_.contains(activeMaterial_)) {
                    activeMaterial_ = *selectedMaterials_.begin();
                }
            }
            if (!input.leftDown) {
                if ((x1 - x0) <= 3.0f && (y1 - y0) <= 3.0f && !matMarqueeAdd_ && !matMarqueeToggle_) {
                    selectedMaterials_.clear();
                }
                matMarqueeActive_ = false;
                matMarqueePrevSel_.clear();
            }
        }
    }

    // Start Objects Browser rectangle marquee when dragging inside empty space of #obWrap!
    if (input.leftJustPressed && !menuWasOpen && !menuOpen_ && !treeResizing_ && !browserMarqueeActive_ &&
        !browserDragEntity_.isValid() && !treePainting_ && !browserMatTagDragSrc_.isValid() &&
        actPressed == 0 && insideRect(input.mouseX, input.mouseY, lastBrowserRect_)) {
        browserMarqueeActive_              = true;
        browserMarqueeStartX_              = input.mouseX;
        browserMarqueeStartY_              = input.mouseY;
        browserMarqueeAdd_                 = input.shiftDown;
        browserMarqueeToggle_              = input.ctrlDown;
        browserMarqueeAutoScrollSuppressed_ = false;
        browserMarqueePrevSel_             = scene.selectedEntities();
        browserMarqueePrevPrimary_         = scene.selectedEntity();
        browserMarqueePrevTagKind_         = selectedTagKind_;
        browserMarqueePrevTagOwner_        = selectedTagOwner_;
        browserMarqueePrevTagChip_         = selectedTagChipIdx_;
    }

    // Update Objects Browser rectangle marquee selection (X+Y overlap, vertical autoscroll, Escape restores prior selection & tags!)
    if (browserMarqueeActive_) {
        if (input.keyPressed == VK_ESCAPE) {
            scene.setSelectionWithPrimary(browserMarqueePrevSel_, browserMarqueePrevPrimary_);
            selectedTagKind_      = browserMarqueePrevTagKind_;
            selectedTagOwner_     = browserMarqueePrevTagOwner_;
            selectedTagChipIdx_   = browserMarqueePrevTagChip_;
            browserMarqueeActive_ = false;
            browserMarqueePrevSel_.clear();
        } else {
            // Vertical autoscroll when dragging above/below #obWrap (suppressed once pointer exits sideways!)
            if (input.leftDown) {
                if (input.mouseX < lastBrowserRect_.x || input.mouseX > lastBrowserRect_.z) {
                    browserMarqueeAutoScrollSuppressed_ = true;
                } else if (!browserMarqueeAutoScrollSuppressed_) {
                    const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
                    const f64 maxScroll = std::max(0.0, static_cast<f64>(totalRows) - static_cast<f64>(browserVisibleRows_));
                    const f32 edgePx = 18.0f * sc;
                    if (input.mouseY < lastBrowserRect_.y + edgePx) {
                        browserScrollRows_ = std::clamp(browserScrollRows_ - 0.35, 0.0, maxScroll);
                    } else if (input.mouseY > lastBrowserRect_.w - edgePx) {
                        browserScrollRows_ = std::clamp(browserScrollRows_ + 0.35, 0.0, maxScroll);
                    }
                }
            }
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
                    if (r.z < x0 || r.x > x1) continue;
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
                selectedTagKind_          = SelectedTagKind::None;
                selectedTagOwner_         = EntityId::invalid();
                browserClearedComponents_ = true;
            }
            if (!input.leftDown) {
                if ((y1 - y0) <= 3.0f && (x1 - x0) <= 3.0f && !browserMarqueeAdd_ && !browserMarqueeToggle_ &&
                    actPressed == 0 && actClicked == 0) {
                    scene.clearSelection();
                    selectedTagKind_          = SelectedTagKind::None;
                    selectedTagOwner_         = EntityId::invalid();
                    browserAnchorRow_         = kInvalidU32;
                    browserClearedComponents_ = true;
                }
                browserMarqueeActive_ = false;
                browserMarqueePrevSel_.clear();
            }
        }
    }

    // Update Material Tag Chip Drag-and-Drop between Browser Rows (Move, or Ctrl+Drag to Copy!)
    if (browserMatTagDragSrc_.isValid()) {
        if (input.keyPressed == VK_ESCAPE) {
            browserMatTagDragSrc_  = EntityId::invalid();
            browserMatTagDragging_ = false;
        } else if (input.leftDown) {
            if (!browserMatTagDragging_ &&
                std::hypot(input.mouseX - browserMatTagDragStartX_, input.mouseY - browserMatTagDragStartY_) > 4.0f) {
                browserMatTagDragging_ = true;
            }
        } else {
            if (browserMatTagDragging_ && scene.isAlive(browserMatTagDragSrc_)) {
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
                if (dropRowEnt.isValid() && dropRowEnt != browserMatTagDragSrc_) {
                    scene.transferMaterialTagWithUndo(browserMatTagDragSrc_, browserMatTagDragChipIdx_,
                                                      dropRowEnt, input.ctrlDown);
                }
            }
            browserMatTagDragSrc_  = EntityId::invalid();
            browserMatTagDragging_ = false;
        }
    }

    // Update Asset Drag (Material / Texture / Curvature) & Handle Drop! (Escape cancels cleanly!)
    if (assetDragKind_ != DragAssetKind::None) {
        if (input.keyPressed == VK_ESCAPE) {
            if (assetDragging_) suppressNextAssetClick_ = true;
            assetDragKind_        = DragAssetKind::None;
            assetDragging_        = false;
            assetDragSrcSlot_     = kInvalidU32;
            assetDragTexAssetIdx_ = kInvalidU32;
        } else if (input.leftDown) {
            if (!assetDragging_ && std::hypot(input.mouseX - assetDragStartX_, input.mouseY - assetDragStartY_) > 4.0f) {
                assetDragging_          = true;
                suppressNextAssetClick_ = true;
            }
            // Hovering the Material Editor tab while dragging a texture auto-switches to MatEditor!
            if (assetDragging_ && assetDragKind_ == DragAssetKind::Texture &&
                activeTab_ != PanelTab::MatEditor && insideRect(input.mouseX, input.mouseY, lastTabMatEditorRect_)) {
                activeTab_ = PanelTab::MatEditor;
            }
        } else {
            if (assetDragging_) {
                // Check drop onto a specific Material Tag chip in Objects Browser first!
                EntityId dropTagEnt = EntityId::invalid();
                u32      dropTagChipIdx = kInvalidU32;
                if (assetDragKind_ == DragAssetKind::Material && insideRect(input.mouseX, input.mouseY, lastBrowserRect_)) {
                    for (const auto& hr : lastRowMatTagRects_) {
                        if (insideRect(input.mouseX, input.mouseY, hr.rectPx)) {
                            dropTagEnt     = hr.entity;
                            dropTagChipIdx = hr.chipIdx;
                            break;
                        }
                    }
                }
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
                    if (dropTagEnt.isValid() && dropTagChipIdx != kInvalidU32) {
                        scene.replaceEntityMaterialTagWithUndo(dropTagEnt, dropTagChipIdx, activeMaterial_);
                    } else if (dropRowEnt.isValid()) {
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
                                droppedSlot = true;
                                // Self-drop or identical texture on target slot is a strict no-op (no split, no Undo!).
                                const bool isSelfSlot = (assetDragSrcSlot_ != kInvalidU32 && assetDragSrcSlot_ == s);
                                const bool isSameAsset = (activeMaterial_ < scene.materials().size() &&
                                                          assetDragTexAssetIdx_ != kInvalidU32 &&
                                                          scene.materials()[activeMaterial_].mapAssets[s] == assetDragTexAssetIdx_);
                                if (!isSelfSlot && !isSameAsset) {
                                    if (assetDragTexAssetIdx_ != kInvalidU32 && assetDragTexAssetIdx_ < scene.textureAssets().size()) {
                                        const u32 startDepth = scene.undoDepth();
                                        ensureEditableMaterial(scene, bus);
                                        scene.setMaterialMapAssetWithUndo(activeMaterial_, s, assetDragTexAssetIdx_);
                                        scene.coalesceUndoEntriesSince(startDepth, "Assign Texture Map");
                                    } else {
                                        pendingTexturePath_ = assetDragTexPath_;
                                        hostEvent           = EditorHostEvent::ApplyLibraryTexture;
                                    }
                                }
                                break;
                            }
                        }
                    }
                    if (!droppedSlot && dropRowEnt.isValid()) {
                        scene.selectSingle(dropRowEnt);
                        activeMapSlot_ = kMapColor;
                        if (assetDragTexAssetIdx_ != kInvalidU32 && assetDragTexAssetIdx_ < scene.textureAssets().size()) {
                            // Create/reuse an l:100 textured material and bind initial 1000mm cubic projection if un-unwrapped!
                            const u32 startDepth = scene.undoDepth();
                            MaterialRecord m{};
                            m.name = "mat" + std::to_string(scene.materials().size());
                            m.h = 0.0; m.s = 0.0; m.l = 100.0;
                            m.mapAssets[kMapColor] = assetDragTexAssetIdx_;
                            m.mapGuids[kMapColor]  = scene.textureAssets()[assetDragTexAssetIdx_].uid;
                            u32 reuseId = kInvalidU32;
                            for (u32 mi = 1u; mi < static_cast<u32>(scene.materials().size()); ++mi) {
                                if (scene.materials()[mi].mapAssets[kMapColor] == assetDragTexAssetIdx_ &&
                                    std::abs(scene.materials()[mi].l - 100.0) < 1e-4 &&
                                    scene.materials()[mi].mapAssets == m.mapAssets) {
                                    reuseId = mi;
                                    break;
                                }
                            }
                            if (reuseId != kInvalidU32) {
                                activeMaterial_ = reuseId;
                            } else {
                                activeMaterial_ = scene.addMaterialWithUndo(std::move(m));
                            }
                            const EntityId arr[1] = {dropRowEnt};
                            scene.setEntityMaterialWithUndo(arr, activeMaterial_);
                            scene.coalesceUndoEntriesSince(startDepth, "Assign Texture");
                        } else {
                            pendingTexturePath_ = assetDragTexPath_;
                            hostEvent           = EditorHostEvent::ApplyLibraryTexture;
                        }
                    } else if (!droppedSlot && droppedInVp && (assetDragTexAssetIdx_ != kInvalidU32 || !assetDragTexPath_.empty())) {
                        pendingDropPx_          = {input.mouseX, input.mouseY};
                        pendingTexturePath_     = assetDragTexPath_;
                        pendingTextureAssetIdx_ = assetDragTexAssetIdx_;
                        hostEvent               = EditorHostEvent::AssignTextureAtViewport;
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
            assetDragSrcSlot_     = kInvalidU32;
            assetDragTexAssetIdx_ = kInvalidU32;
        }
    }

    // Update Objects Browser Drag-and-Drop (Multi-root Reorder/Reparent/Ctrl-Copy OR drop onto Object Reference slot! Escape cancels!)
    if (browserDragEntity_.isValid()) {
        if (input.keyPressed == VK_ESCAPE) {
            browserDragEntity_ = EntityId::invalid();
            browserDragRoots_.clear();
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
                browserDropValid_  = false;
                // Vertical autoscroll when dragging near top/bottom of #obWrap (suppressed once pointer exits sideways!)
                if (input.mouseX < lastBrowserRect_.x || input.mouseX > lastBrowserRect_.z) {
                    browserDragAutoScrollSuppressed_ = true;
                } else if (!browserDragAutoScrollSuppressed_) {
                    const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
                    const f64 maxScroll = std::max(0.0, static_cast<f64>(totalRows) - static_cast<f64>(browserVisibleRows_));
                    const f32 edgePx = 18.0f * sc;
                    if (input.mouseY < lastBrowserRect_.y + edgePx) {
                        browserScrollRows_ = std::clamp(browserScrollRows_ - 0.35, 0.0, maxScroll);
                    } else if (input.mouseY > lastBrowserRect_.w - edgePx) {
                        browserScrollRows_ = std::clamp(browserScrollRows_ + 0.35, 0.0, maxScroll);
                    }
                }
                auto isSameOrDescOfAny = [&](EntityId cand) -> bool {
                    const auto& roots = browserDragRoots_.empty()
                                            ? std::vector<EntityId>{browserDragEntity_}
                                            : browserDragRoots_;
                    for (EntityId root : roots) {
                        EntityId cur = cand;
                        for (int guard = 0; guard < 1024 && cur.isValid() && scene.isAlive(cur); ++guard) {
                            if (cur == root) return true;
                            cur = scene.parentOf(cur);
                        }
                    }
                    return false;
                };
                if (lastRefDropOwner_.isValid() && scene.isAlive(lastRefDropOwner_) &&
                    insideRect(input.mouseX, input.mouseY, lastRefDropRect_) &&
                    browserDragEntity_ != lastRefDropOwner_) {
                    const EntityKind ok = scene.kinds()[scene.toDense(lastRefDropOwner_)];
                    if (ok == EntityKind::Target) {
                        browserDropValid_ = scene.isTargetLinkValid(lastRefDropOwner_, browserDragEntity_);
                    } else {
                        browserDropValid_ = !scene.isAncestorOf(lastRefDropOwner_, browserDragEntity_) &&
                                            !scene.isAncestorOf(browserDragEntity_, lastRefDropOwner_);
                    }
                } else if (insideRect(input.mouseX, input.mouseY, lastBrowserRect_)) {
                    const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
                    const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
                    for (const auto& [off, r] : lastVisibleRowRects_) {
                        if (insideRect(input.mouseX, input.mouseY, r)) {
                            if (firstRow + off < totalRows) {
                                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                                const EntityId tgt = scene.entityIds()[sl];
                                const bool tgtHasKids = !flatFastPath_ && treeRows_[firstRow + off].hasChildren;
                                if (input.ctrlDown || !isSameOrDescOfAny(tgt)) {
                                    browserDropRowOff_ = off;
                                    const f32 relY = (input.mouseY - r.y) / std::max(r.w - r.y, 1.0f);
                                    if (relY < (4.0f / 17.0f)) browserDropZone_ = -1;
                                    else if (relY > (12.0f / 17.0f) && !tgtHasKids) browserDropZone_ = 1;
                                    else browserDropZone_ = 0;
                                    browserDropValid_ = true;
                                }
                            }
                            break;
                        }
                    }
                    if (browserDropRowOff_ == kInvalidU32 && !browserDropValid_) {
                        bool onInvalidRow = false;
                        for (const auto& [off, r] : lastVisibleRowRects_) {
                            if (insideRect(input.mouseX, input.mouseY, r)) { onInvalidRow = true; break; }
                        }
                        if (!onInvalidRow) {
                            browserDropToRoot_ = true;
                            browserDropValid_  = true;
                        }
                    }
                }
            }
        } else {
            if (browserDragging_ && scene.isAlive(browserDragEntity_)) {
                // Check drop onto Cloner/Instance/Target object-reference field in Attributes (applies to all selected same-type in 1 Undo!)
                if (lastRefDropOwner_.isValid() && scene.isAlive(lastRefDropOwner_) &&
                    insideRect(input.mouseX, input.mouseY, lastRefDropRect_) &&
                    browserDragEntity_ != lastRefDropOwner_) {
                    const Guid128 srcGuid = scene.guids()[scene.toDense(browserDragEntity_)];
                    std::vector<EntityId> refTargets = selectedSameTypeEntities(scene);
                    if (refTargets.empty()) refTargets.push_back(lastRefDropOwner_);
                    const auto beforeSnaps = captureAttrSnaps(scene, refTargets);
                    bool anyChanged = false;
                    for (EntityId owner : refTargets) {
                        if (!scene.isAlive(owner) || owner == browserDragEntity_) continue;
                        const EntityKind ok = scene.kinds()[scene.toDense(owner)];
                        if (ok == EntityKind::Cloner) {
                            if (!scene.isAncestorOf(owner, browserDragEntity_) &&
                                !scene.isAncestorOf(browserDragEntity_, owner)) {
                                if (const auto* cp = scene.clonerParams(owner)) {
                                    ClonerParams next = *cp; next.targetGuid = srcGuid;
                                    scene.setClonerParams(owner, next, false);
                                    anyChanged = true;
                                }
                            }
                        } else if (ok == EntityKind::Instance) {
                            bool hasCycle = scene.isAncestorOf(owner, browserDragEntity_) ||
                                            scene.isAncestorOf(browserDragEntity_, owner);
                            if (!hasCycle) {
                                std::unordered_set<u32> seen{owner.raw};
                                EntityId curE = browserDragEntity_;
                                for (int hop = 0; hop < 32 && curE.isValid() && scene.isAlive(curE); ++hop) {
                                    if (!seen.insert(curE.raw).second) { hasCycle = true; break; }
                                    if (const auto* cip = scene.instanceParams(curE); cip && cip->sourceGuid.isValid()) {
                                        curE = scene.findByGuid(cip->sourceGuid);
                                    } else break;
                                }
                            }
                            if (!hasCycle) {
                                if (const auto* ip = scene.instanceParams(owner)) {
                                    InstanceParams next = *ip; next.sourceGuid = srcGuid; next.externalFile.clear();
                                    scene.setInstanceParams(owner, next, false);
                                    anyChanged = true;
                                }
                            }
                        } else if (ok == EntityKind::Target) {
                            if (scene.isTargetLinkValid(owner, browserDragEntity_)) {
                                if (const auto* tp = scene.targetParams(owner)) {
                                    TargetParams next = *tp; next.targetGuid = srcGuid;
                                    scene.setTargetParams(owner, next, false);
                                    anyChanged = true;
                                }
                            }
                        }
                    }
                    if (anyChanged) {
                        const auto afterSnaps = captureAttrSnaps(scene, refTargets);
                        commitAttrSnapsUndo(scene, "Set Object Reference", beforeSnaps, afterSnaps);
                    }
                } else if (browserDropRowOff_ != kInvalidU32 || browserDropToRoot_) {
                    std::vector<EntityId> moveRoots = browserDragRoots_;
                    if (moveRoots.empty()) moveRoots.push_back(browserDragEntity_);
                    EntityId tgt = EntityId::invalid();
                    int zone = 2; // root bottom
                    if (browserDropRowOff_ != kInvalidU32) {
                        const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
                        const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
                        if (firstRow + browserDropRowOff_ < totalRows) {
                            const u32 sl = flatFastPath_ ? (firstRow + browserDropRowOff_) : treeRows_[firstRow + browserDropRowOff_].denseSlot;
                            tgt  = scene.entityIds()[sl];
                            zone = browserDropZone_;
                        }
                    }
                    if (scene.reparentOrReorderRootsWithUndo(moveRoots, tgt, zone, input.ctrlDown)) {
                        if (zone == 0 && tgt.isValid()) {
                            collapsedEntityRaw_.erase(tgt.raw);
                        }
                        treeDirty_ = true;
                    }
                }
            }
            browserDragEntity_ = EntityId::invalid();
            browserDragRoots_.clear();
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
        if (actRight >= kActMatSlotBase && actRight < kActMatSlotBase + 8u) {
            const u32 slotIdx = actRight - kActMatSlotBase;
            activeMapSlot_    = slotIdx;
            menuContextSlot_  = slotIdx;
            const bool hasMap = (activeMaterial_ < scene.materials().size() &&
                                 (scene.materials()[activeMaterial_].mapAssets[slotIdx] != kInvalidU32 ||
                                  ((slotIdx == kMapRough || slotIdx == kMapMetal) && scene.materials()[activeMaterial_].mapAssets[kMapMetalRough] != kInvalidU32)));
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
                    items.push_back({"ORM (AO / Roughness / Metalness)", EditorHostEvent::None, kActMenuMapOrm});
                }
            }
            openMenu(input.mouseX, input.mouseY, "tex-slot", std::move(items));
        } else if ((actRight >= kActMatCardBase && actRight < kActMatCardBase + 2000u) ||
                   (actRight >= kActMatCardRenameBase && actRight < kActMatCardRenameBase + 2000u)) {
            const u32 mi = (actRight >= kActMatCardRenameBase) ? (actRight - kActMatCardRenameBase) : (actRight - kActMatCardBase);
            if (mi < scene.materials().size() && !scene.isDefaultMaterial(mi)) {
                selectionArea_ = SelectionArea::Materials;
                activeMaterial_ = mi;
                if (!selectedMaterials_.contains(mi)) {
                    selectedMaterials_.clear();
                    selectedMaterials_.insert(mi);
                    materialAnchor_ = mi;
                }
                std::vector<PopupMenuItem> items;
                items.push_back({"Assign",    EditorHostEvent::None, kActMenuMatAssign, scene.selectedCount() > 0u});
                items.push_back({"Duplicate", EditorHostEvent::None, kActMenuMatDup});
                items.push_back({"Rename",    EditorHostEvent::None, kActMenuMatRen});
                items.push_back({"Delete",    EditorHostEvent::None, kActMenuMatDel});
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
        } else if (actRight >= kActRowTagPhysBase && actRight < kActRowTagPhysBase + 100000u) {
            const u32 off = actRight - kActRowTagPhysBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                menuContextEntity_ = scene.entityIds()[flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot];
                openMenu(input.mouseX, input.mouseY, "tag", {{"Remove Physics Tag", EditorHostEvent::None, kActMenuRemPhys}});
            }
        } else if (actRight >= kActRowTagQuadPatchBase && actRight < kActRowTagQuadPatchBase + 100000u) {
            const u32 off = actRight - kActRowTagQuadPatchBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                menuContextEntity_ = scene.entityIds()[flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot];
                openMenu(input.mouseX, input.mouseY, "tag", {{"Remove Quad Patch", EditorHostEvent::None, kActMenuRemQuadPatch}});
            }
        } else if (actRight >= kActRowTagMatBase && actRight < kActRowTagMatBase + 100000u) {
            const u32 rel = actRight - kActRowTagMatBase;
            const u32 off = rel / 32u;
            const u32 chipIdx = rel % 32u;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                const EntityId eid = scene.entityIds()[sl];
                const u32 mi = scene.meshIndices()[sl];
                for (const auto& mt : rowMatTagNodes) {
                    if (mt.rowOff == off && mt.chipIdx == chipIdx && mt.matId < scene.materials().size()) {
                        activeMaterial_ = mt.matId;
                        break;
                    }
                }
                if (mi < meshes.size() && !meshes[mi].triMaterialIds.empty() && !meshes[mi].materialPalette.empty()) {
                    scene.selectSingle(eid);
                    menuContextEntity_ = eid;
                    openMenu(input.mouseX, input.mouseY, "tag", {{"Select polygons", EditorHostEvent::SelectMaterialMaskPolygons}});
                }
            }
        } else if (actRight >= kActRowTagMorphBase && actRight < kActRowTagMorphBase + 100000u) {
            const u32 off = actRight - kActRowTagMorphBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                const EntityId eid = scene.entityIds()[sl];
                if (const auto* mt = scene.morphTag(eid)) {
                    scene.selectSingle(eid);
                    selectedTagKind_   = SelectedTagKind::Morph;
                    selectedTagOwner_  = eid;
                    activeTab_         = PanelTab::Attributes;
                    menuContextEntity_ = eid;
                    openMenu(input.mouseX, input.mouseY, "tag", {
                        {"Modelling", EditorHostEvent::None, kActMenuMorphModeModel, true, mt->mode == MorphMode::Modelling},
                        {"Solve",     EditorHostEvent::None, kActMenuMorphModeSolve, true, mt->mode == MorphMode::Solve},
                        {"Edit",      EditorHostEvent::None, kActMenuMorphModeEdit,  true, mt->mode == MorphMode::Edit},
                    });
                }
            }
        } else if ((actRight >= kActRowShowBase && actRight < kActRowShowBase + 100000u) ||
                   (actRight >= kActRowEnableBase && actRight < kActRowEnableBase + 100000u)) {
            const bool isEn = (actRight >= kActRowEnableBase);
            const u32 off = actRight - (isEn ? kActRowEnableBase : kActRowShowBase);
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                const EntityId eid = scene.entityIds()[sl];
                const Guid128 g = scene.guids()[sl];
                const f64 cf = scene.animation().timeline().currentFrame;
                bool hasAnyTrack = false;
                bool keyedNow = false;
                bool hasOtherFrameKey = false;
                for (const auto& tr : scene.animation().tracks()) {
                    if (tr.targetGuid != g || tr.keys.empty()) continue;
                    hasAnyTrack = true;
                    for (const auto& kf : tr.keys) {
                        if (std::abs(kf.frame - cf) <= 0.25) keyedNow = true;
                        else hasOtherFrameKey = true;
                    }
                }
                if (hasAnyTrack) {
                    scene.selectSingle(eid);
                    menuContextEntity_ = eid;
                    numCtxFieldId_     = kPosX;
                    numCtxHudGroup_    = kInvalidU32;
                    std::vector<PopupMenuItem> items;
                    if (keyedNow && hasOtherFrameKey) items.push_back({"Delete key", EditorHostEvent::AnimDeleteKey});
                    items.push_back({"Remove animation", EditorHostEvent::None, kActMenuRemoveEntityAnim});
                    openMenu(input.mouseX, input.mouseY, "anim", std::move(items));
                }
            }
        } else if (actRight >= kActRowSelectBase && actRight < kActRowSelectBase + 100000u) {
            const u32 off = actRight - kActRowSelectBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                const EntityId eid = scene.entityIds()[sl];
                if ((scene.flags()[sl] & kEntitySelected) == 0) scene.selectSingle(eid);
                openObjectBrowserContextMenu(input.mouseX, input.mouseY, scene, eid);
            }
        } else if (actRight == kActCurvesTogPos || actRight == kActCurvesTogRot || actRight == kActCurvesTogScl) {
            const EntityId selE = scene.selectedEntity();
            if (selE.isValid() && scene.isAlive(selE)) {
                const u32 grp = (actRight == kActCurvesTogPos) ? 0u : (actRight == kActCurvesTogRot ? 1u : 2u);
                const Guid128 g = scene.guids()[scene.toDense(selE)];
                const f64 cf = scene.animation().timeline().currentFrame;
                const AnimChannelKind base = (grp == 0u) ? AnimChannelKind::PosX
                                           : (grp == 1u) ? AnimChannelKind::RotX : AnimChannelKind::SclX;
                bool tracked = false, keyedNow = false, hasOther = false;
                for (int c = 0; c < 3; ++c) {
                    if (const auto* tr = scene.animation().findTrack(g, static_cast<AnimChannelKind>(static_cast<u32>(base) + c)); tr && !tr->keys.empty()) {
                        tracked = true;
                        for (const auto& kf : tr->keys) {
                            if (std::abs(kf.frame - cf) <= 0.25) keyedNow = true;
                            else hasOther = true;
                        }
                    }
                }
                numCtxHudGroup_ = grp;
                numCtxFieldId_  = kNumNone;
                std::vector<PopupMenuItem> items;
                items.push_back({"Set key", EditorHostEvent::None, kActNumCtxSetKey});
                if (keyedNow && hasOther) items.push_back({"Delete key", EditorHostEvent::None, kActNumCtxDelKey});
                if (tracked) {
                    items.push_back({"Show curves", EditorHostEvent::None, kActNumCtxShowCurves});
                    items.push_back({"Remove animation", EditorHostEvent::None, kActNumCtxRemoveAnim});
                }
                openMenu(input.mouseX, input.mouseY, "anim", std::move(items));
            }
        } else if (actRight >= kActMorphSelBase && actRight < kActMorphSelBase + kMaxMorphPoseFields) {
            const EntityId selE = scene.selectedEntity();
            const u32 pi = actRight - kActMorphSelBase;
            if (selE.isValid() && scene.isAlive(selE)) {
                if (auto* mt = scene.morphTag(selE); mt && pi < mt->poses.size()) {
                    menuContextEntity_ = selE;
                    menuContextSlot_   = pi;
                    Guid128 g{}; AnimChannelKind ch = AnimChannelKind::CustomProperty; std::string pPath;
                    resolveFieldAnimChannel(scene, kMorphWeightBase + pi, g, ch, pPath);
                    const auto* tr = scene.animation().findTrack(g, ch, pPath);
                    const f64 cf = scene.animation().timeline().currentFrame;
                    const bool tracked  = (tr && !tr->keys.empty());
                    const bool keyedNow = (tracked && tr->hasKeyNear(cf));
                    bool hasOther = false;
                    if (tracked) {
                        for (const auto& kf : tr->keys) if (std::abs(kf.frame - cf) > 0.25) { hasOther = true; break; }
                    }
                    if (mt->mode == MorphMode::Edit) {
                        mt->activePoseIndex = pi;
                        std::vector<PopupMenuItem> items;
                        items.push_back({"Set morph key", EditorHostEvent::None, kActMenuMorphRowSetKey});
                        if (keyedNow) items.push_back({"Delete key", EditorHostEvent::None, kActMenuMorphRowDelKey});
                        items.push_back({"Show curves", EditorHostEvent::None, kActMenuMorphRowShowCurves});
                        items.push_back({"Rename", EditorHostEvent::None, kActMenuMorphRowRename});
                        if (pi > 0u) items.push_back({"Move up", EditorHostEvent::None, kActMenuMorphRowMoveUp});
                        if (pi + 1u < mt->poses.size()) items.push_back({"Move down", EditorHostEvent::None, kActMenuMorphRowMoveDn});
                        items.push_back({"Linear", EditorHostEvent::None, kActMenuMorphRowInterpLin, true, mt->poses[pi].interp == MorphInterp::Linear});
                        items.push_back({"Arc",    EditorHostEvent::None, kActMenuMorphRowInterpArc, true, mt->poses[pi].interp == MorphInterp::Arc});
                        items.push_back({"Spline", EditorHostEvent::None, kActMenuMorphRowInterpSpl, true, mt->poses[pi].interp == MorphInterp::Spline});
                        items.push_back({"Delete pose", EditorHostEvent::None, kActMenuMorphRowDelete});
                        openMenu(input.mouseX, input.mouseY, "morph-row", std::move(items));
                    } else {
                        numCtxHudGroup_ = kInvalidU32;
                        numCtxFieldId_  = kMorphWeightBase + pi;
                        std::vector<PopupMenuItem> items;
                        items.push_back({"Set key", EditorHostEvent::None, kActNumCtxSetKey});
                        if (keyedNow && hasOther) items.push_back({"Delete key", EditorHostEvent::None, kActNumCtxDelKey});
                        if (tracked) {
                            items.push_back({"Show curves", EditorHostEvent::None, kActNumCtxShowCurves});
                            items.push_back({"Remove animation", EditorHostEvent::None, kActNumCtxRemoveAnim});
                        }
                        openMenu(input.mouseX, input.mouseY, "anim", std::move(items));
                    }
                }
            }
        } else if ((actRight >= kActHslBarBase && actRight < kActHslBarBase + 3u) ||
                   (actRight >= kActNumEditBase && actRight < kActNumEditBase + kMaxNumericFieldId) ||
                   (actRight >= kActNumScrubBase && actRight < kActNumScrubBase + kMaxNumericFieldId)) {
            const u32 fid = (actRight >= kActHslBarBase && actRight < kActHslBarBase + 3u)
                                ? (kMatHue + (actRight - kActHslBarBase))
                                : ((actRight >= kActNumScrubBase) ? (actRight - kActNumScrubBase) : (actRight - kActNumEditBase));
            numCtxFieldId_  = fid;
            numCtxHudGroup_ = kInvalidU32;
            Guid128 tgtGuid{};
            AnimChannelKind ch = AnimChannelKind::PosX;
            std::string propPath;
            const bool resolved = resolveFieldAnimChannel(scene, fid, tgtGuid, ch, propPath);
            const AnimationTrack* tr = resolved ? scene.animation().findTrack(tgtGuid, ch, propPath) : nullptr;
            const f64 cf = scene.animation().timeline().currentFrame;
            const bool tracked = (tr != nullptr && !tr->keys.empty());
            const bool keyedNow = (tracked && tr->hasKeyNear(cf));
            bool hasOtherFrameKey = false;
            if (tracked) {
                for (const auto& kf : tr->keys) if (std::abs(kf.frame - cf) > 0.25) { hasOtherFrameKey = true; break; }
            }
            if (resolved) {
                std::vector<PopupMenuItem> items;
                items.push_back({"Set key", EditorHostEvent::None, kActNumCtxSetKey});
                if (keyedNow && hasOtherFrameKey) items.push_back({"Delete key", EditorHostEvent::None, kActNumCtxDelKey});
                if (tracked) {
                    items.push_back({"Show curves", EditorHostEvent::None, kActNumCtxShowCurves});
                    items.push_back({"Remove animation", EditorHostEvent::None, kActNumCtxRemoveAnim});
                }
                openMenu(input.mouseX, input.mouseY, "anim", std::move(items));
            }
        }
    } else if (input.rightClicked && insideRect(input.mouseX, input.mouseY, lastTimelineRowRect_)) {
        const EntityId selE = scene.selectedEntity();
        if (selE.isValid() && scene.isAlive(selE)) {
            const Guid128 g = scene.guids()[scene.toDense(selE)];
            const bool hasAnim = !scene.animation().collectKeyFrames(g).empty();
            std::vector<PopupMenuItem> items;
            items.push_back({"Set PSR key",    EditorHostEvent::None, kActMenuTimelineSetPsr});
            if (hasAnim) {
                items.push_back({"Delete PSR key", EditorHostEvent::None, kActMenuTimelineDelPsr});
                items.push_back({"Show curves",    EditorHostEvent::None, kActMenuTimelineShowCrv});
            }
            openMenu(input.mouseX, input.mouseY, "timeline", std::move(items));
        }
    } else if (input.rightClicked && showCurves_ && insideRect(input.mouseX, input.mouseY, lastCurvesCanvasRect_)) {
        if (curvesViewMode_ != 0u) {
            openMenu(input.mouseX, input.mouseY, "curves", {
                {"Fit",  EditorHostEvent::None, kActMenuCurvesFit},
                {"Time", EditorHostEvent::None, kActMenuCurvesTime},
            });
        } else {
            // Select hovered keyframe under cursor before opening the Curves context menu!
            const f32 trackH = std::min(16.0f * sc, std::max(0.0f, lastCurvesCanvasRect_.w - lastCurvesCanvasRect_.y));
            const Vec4f plotR{lastCurvesCanvasRect_.x, lastCurvesCanvasRect_.y, lastCurvesCanvasRect_.z,
                              std::max(lastCurvesCanvasRect_.y, lastCurvesCanvasRect_.w - trackH)};
            const f64 spanF = std::max(curvesViewF1_ - curvesViewF0_, 1e-3);
            const f64 minV  = curvesValCenter_ - curvesValHalfSpan_;
            const f64 maxV  = curvesValCenter_ + curvesValHalfSpan_;
            const f32 uW    = std::max(1.0f, plotR.z - plotR.x);
            const f32 uH    = std::max(1.0f, (plotR.w - plotR.y) - 8.0f * sc);
            const auto visTrks = resolveVisibleCurveTracks(scene);
            const auto& allTrks = scene.animation().tracks();
            f32 bestD = 10.0f * sc;
            i32 hitTi = -1, hitKi = -1;
            for (const AnimationTrack* vt : visTrks) {
                const size_t ti = static_cast<size_t>(vt - allTrks.data());
                if (ti >= allTrks.size()) continue;
                for (size_t ki = 0; ki < vt->keys.size(); ++ki) {
                    const f32 kx = plotR.x + static_cast<f32>((vt->keys[ki].frame - curvesViewF0_) / spanF) * uW;
                    const f32 ky = plotR.w - 4.0f * sc - static_cast<f32>((vt->keys[ki].value - minV) / std::max(maxV - minV, 1e-9)) * uH;
                    const f32 d = std::hypot(input.mouseX - kx, input.mouseY - ky);
                    if (d <= bestD) { bestD = d; hitTi = static_cast<i32>(ti); hitKi = static_cast<i32>(ki); }
                }
            }
            if (hitTi >= 0) {
                const std::pair<i32, i32> hp{hitTi, hitKi};
                if (std::find(curvesMultiSel_.begin(), curvesMultiSel_.end(), hp) == curvesMultiSel_.end()) {
                    curvesMultiSel_.clear();
                    curvesMultiSel_.push_back(hp);
                }
                curvesSelTrack_ = hitTi;
                curvesSelKey_   = hitKi;
            }
            const bool hasCurveSel = (!curvesMultiSel_.empty() || (curvesSelTrack_ >= 0 && curvesSelKey_ >= 0));
            std::vector<PopupMenuItem> items;
            if (hasCurveSel) {
                items.push_back({"Soft",            EditorHostEvent::None, kActMenuCurvesSoft});
                items.push_back({"Hard",            EditorHostEvent::None, kActMenuCurvesHard});
                items.push_back({"Equal tangents",  EditorHostEvent::None, kActMenuCurvesEqual});
            } else {
                items.push_back({"Set key",         EditorHostEvent::None, kActMenuCurvesSetKey});
            }
            items.push_back({"Fit", EditorHostEvent::None, kActMenuCurvesFit});
            openMenu(input.mouseX, input.mouseY, "curves", std::move(items));
        }
    }

    // -------------------------------------------------------------------------
    // 12. Handle Double-Click Actions (Browser Rename, MatCard -> MatEditor, MatName Rename)
    // -------------------------------------------------------------------------
    if (actDbl != 0 && !menuOpen_) {
        if (actDbl >= kActRowSelectBase && actDbl < kActRowSelectBase + 100000u) {
            const u32 off = actDbl - kActRowSelectBase;
            bool onNameBox = false;
            for (const auto& [nOff, nr] : lastVisibleRowNameRects_) {
                if (nOff == off) { onNameBox = insideRect(input.mouseX, input.mouseY, nr); break; }
            }
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (onNameBox && firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                textEditMode_      = TextEditMode::RenameEntity;
                textEditEntity_    = scene.entityIds()[sl];
                textEditBuffer_    = scene.names()[sl];
                textEditCaret_     = textEditBuffer_.size();
                textEditSelectAll_ = true;
            }
        } else if (actDbl >= kActRowTagMatBase && actDbl < kActRowTagMatBase + 100000u) {
            const u32 rel = actDbl - kActRowTagMatBase;
            const u32 off = rel / 32u;
            const u32 chipIdx = rel % 32u;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                const EntityId eid = scene.entityIds()[sl];
                u32 mid = scene.materialIds()[sl];
                for (const auto& mt : rowMatTagNodes) {
                    if (mt.rowOff == off && mt.chipIdx == chipIdx) { mid = mt.matId; break; }
                }
                if (mid < scene.materials().size()) activeMaterial_ = mid;
                selectedTagKind_    = SelectedTagKind::Material;
                selectedTagOwner_   = eid;
                selectedTagChipIdx_ = chipIdx;
                selectedTagMatId_   = mid;
                const u32 mi = scene.meshIndices()[sl];
                const bool hasMaskedFaces = (mi < meshes.size() && !meshes[mi].triMaterialIds.empty() && !meshes[mi].materialPalette.empty()) ||
                                            (scene.materialTags(eid) && !scene.materialTags(eid)->empty());
                if (hasMaskedFaces) {
                    scene.selectSingle(eid);
                    hostEvent = EditorHostEvent::SelectMaterialMaskPolygons;
                }
            }
        } else if (actDbl >= kActRowTagUvBase && actDbl < kActRowTagUvBase + 100000u) {
            const u32 off = actDbl - kActRowTagUvBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                const EntityId eid = scene.entityIds()[sl];
                scene.selectSingle(eid);
                selectedTagKind_    = SelectedTagKind::Uv;
                selectedTagOwner_   = eid;
                selectedTagChipIdx_ = 0u;
                uvViewerTarget_     = eid;
                uvNeedsInitialFit_  = true;
            }
            hostEvent = EditorHostEvent::DetachUvViewer;
        } else if (actDbl >= kActMatCardRenameBase && actDbl < kActMatCardRenameBase + 2000u) {
            const u32 mi = actDbl - kActMatCardRenameBase;
            if (mi < scene.materials().size() && !scene.isDefaultMaterial(mi)) {
                selectionArea_ = SelectionArea::Materials;
                activeMaterial_ = mi;
                renameMatIdx_   = mi;
                selectedMaterials_.clear();
                selectedMaterials_.insert(mi);
                materialAnchor_ = mi;
                textEditMode_      = TextEditMode::RenameMaterial;
                textEditBuffer_    = scene.materials()[mi].name;
                textEditCaret_     = textEditBuffer_.size();
                textEditSelectAll_ = true;
            }
        } else if (actDbl >= kActMatCardBase && actDbl < kActMatCardBase + 2000u) {
            const u32 mi = actDbl - kActMatCardBase;
            if (mi < scene.materials().size()) {
                selectionArea_ = SelectionArea::Materials;
                activeMaterial_ = mi;
                selectedMaterials_.clear();
                selectedMaterials_.insert(mi);
                materialAnchor_ = mi;
                if (state.editMode == mesh_edit::EditMode::Polygon) {
                    hostEvent = EditorHostEvent::SelectMaterialMaskPolygons;
                } else {
                    activeTab_ = PanelTab::MatEditor;
                }
            }
        } else if (actDbl >= kActMorphSelBase && actDbl < kActMorphSelBase + kMaxMorphPoseFields) {
            const EntityId selE = scene.selectedEntity();
            const u32 pi = actDbl - kActMorphSelBase;
            if (selE.isValid() && scene.isAlive(selE)) {
                if (const auto* mt = scene.morphTag(selE); mt && pi < mt->poses.size()) {
                    textEditMode_       = TextEditMode::RenameMorphPose;
                    textEditEntity_     = selE;
                    renameMorphPoseIdx_ = pi;
                    textEditBuffer_     = mt->poses[pi].name;
                    textEditCaret_      = textEditBuffer_.size();
                    textEditSelectAll_  = true;
                }
            }
        } else if (actDbl >= kActNumEditBase && actDbl < kActNumEditBase + kMaxNumericFieldId) {
            const u32 fid = actDbl - kActNumEditBase;
            if (editFieldId_ != kNumNone && editFieldId_ != fid) commitActiveNumericField(false);
            beginNumericEdit(fid, true);
        }
    } else if (input.leftDoubleClicked && activeTab_ == PanelTab::Materials &&
               insideRect(input.mouseX, input.mouseY, lastPanelsRect_) && actDbl == 0 && !menuOpen_) {
        // Exact index.html behavior: double-click empty space in Materials tab adds a new material!
        MaterialRecord m{};
        m.name = "mat" + std::to_string(scene.materials().size());
        m.l    = 50.0;
        activeMaterial_ = scene.addMaterialWithUndo(std::move(m));
        selectionArea_ = SelectionArea::Materials;
        selectedMaterials_.clear();
        selectedMaterials_.insert(activeMaterial_);
        materialAnchor_ = activeMaterial_;
    }

    // -------------------------------------------------------------------------
    // 13. Handle Left-Click & Single-Gesture Hover/Drag Menu Actions
    // -------------------------------------------------------------------------
    u32 dragMenuAct = 0u;
    const bool camWasDragged = camBtnDragged_;
    if (menuDragReleaseArmed_ && !input.leftDown) {
        menuDragReleaseArmed_ = false;
        menuPressOriginAct_   = 0u;
        const u32 hovMenu = yoga.hoveredAction();
        if (menuOpen_ && hovMenu >= kActMenuBase && hovMenu < kActMenuBase + 64u) {
            dragMenuAct = hovMenu;
        } else if (camWasDragged &&
                   !insideRect(input.mouseX, input.mouseY, lastCamBtnRect_) &&
                   !insideRect(input.mouseX, input.mouseY, lastMenuRect_)) {
            closeContextMenu();
        }
    }
    if (!input.leftDown) camBtnDragged_ = false;

    const u32 enterMenuIdx = (menuOpen_ && input.keyPressed == VK_RETURN && menuFocusIdx_ >= 0 &&
                              static_cast<u32>(menuFocusIdx_) < menuItems_.size())
                                 ? (kActMenuBase + static_cast<u32>(menuFocusIdx_))
                                 : 0u;
    const u32 rawClicked = (camWasDragged && actClicked == kActCamBtn) ? 0u : actClicked;
    const u32 effectiveClick = (dragMenuAct != 0) ? dragMenuAct : ((rawClicked != 0) ? rawClicked : enterMenuIdx);
    if (effectiveClick != 0) {
        if (effectiveClick >= kActMenuBase && effectiveClick < kActMenuBase + 64u) {
            const u32 idx = effectiveClick - kActMenuBase;
            if (idx < menuItems_.size()) {
                const PopupMenuItem item = menuItems_[idx];
                closeContextMenu();
                if (item.hostEvent != EditorHostEvent::None) {
                    hostEvent = item.hostEvent;
                } else if (item.uiAction != 0) {
                    if (item.uiAction == kActMenuRenameEnt && menuContextEntity_.isValid() && scene.isAlive(menuContextEntity_)) {
                        textEditMode_      = TextEditMode::RenameEntity;
                        textEditEntity_    = menuContextEntity_;
                        textEditBuffer_    = scene.names()[scene.toDense(menuContextEntity_)];
                        textEditCaret_     = textEditBuffer_.size();
                        textEditSelectAll_ = true;
                    } else if (item.uiAction == kActMenuAddPhys && menuContextEntity_.isValid() && scene.isAlive(menuContextEntity_)) {
                        const EntityId pe = menuContextEntity_;
                        const Guid128 pg = scene.guids()[scene.toDense(pe)];
                        const bool hadTag = (scene.physicsTag(pe) != nullptr);
                        auto& pt = scene.ensurePhysicsTag(pe);
                        pt.enabled = true;
                        if (const EntityId spSrc = scene.resolveSplineSource(pe); spSrc.isValid()) {
                            if (const auto* sd = scene.splineData(spSrc)) pt.resetFromCage(sd->cage);
                        }
                        const SplinePhysicsTag afterPt = pt;
                        selectedTagKind_  = SelectedTagKind::Physics;
                        selectedTagOwner_ = pe;
                        activeTab_        = PanelTab::Attributes;
                        if (!hadTag) {
                            HistoryEntry he{}; he.label = "Add Physics Tag";
                            HistoryCustomOp op{}; op.approxBytes = 512u;
                            op.undoFn = [s = &scene, pg]() { if (EntityId e = s->findByGuid(pg); e.isValid()) s->removePhysicsTag(e); };
                            op.redoFn = [s = &scene, pg, afterPt]() { if (EntityId e = s->findByGuid(pg); e.isValid()) s->ensurePhysicsTag(e) = afterPt; };
                            he.ops.push_back(std::move(op));
                            scene.commitHistory(std::move(he));
                        }
                    } else if (item.uiAction == kActMenuRemCurv && menuContextEntity_.isValid()) {
                        scene.removeCurvatureTag(menuContextEntity_);
                        selectedTagKind_ = SelectedTagKind::None;
                    } else if (item.uiAction == kActMenuRemQuadPatch && menuContextEntity_.isValid()) {
                        scene.removeQuadPatchTag(menuContextEntity_);
                        selectedTagKind_ = SelectedTagKind::None;
                    } else if (item.uiAction == kActMenuRemMorph && menuContextEntity_.isValid()) {
                        scene.removeMorphTag(menuContextEntity_);
                        selectedTagKind_ = SelectedTagKind::None;
                    } else if (item.uiAction == kActMenuRemPhys && menuContextEntity_.isValid() && scene.isAlive(menuContextEntity_)) {
                        const EntityId pe = menuContextEntity_;
                        if (const auto* pt = scene.physicsTag(pe)) {
                            const Guid128 pg = scene.guids()[scene.toDense(pe)];
                            const SplinePhysicsTag savedPt = *pt;
                            const EntityId spSrc = scene.resolveSplineSource(pe);
                            Guid128 spGuid{};
                            SplineNodeData beforeSd{}, afterSd{};
                            bool hadSp = false;
                            if (spSrc.isValid() && scene.isAlive(spSrc)) {
                                if (const auto* sd = scene.splineData(spSrc)) {
                                    spGuid = scene.guids()[scene.toDense(spSrc)];
                                    beforeSd = *sd;
                                    afterSd  = *sd;
                                    SplinePhysicsTag tmp = *pt;
                                    if (tmp.restoreToRest(afterSd.cage)) {
                                        scene.setSplineData(spSrc, afterSd, false);
                                    }
                                    hadSp = true;
                                }
                            }
                            scene.removePhysicsTag(pe);
                            selectedTagKind_ = SelectedTagKind::None;
                            HistoryEntry he{}; he.label = "Remove Physics Tag";
                            HistoryCustomOp op{}; op.approxBytes = 1024u;
                            op.undoFn = [s = &scene, pg, savedPt, hadSp, spGuid, beforeSd]() {
                                if (hadSp) {
                                    if (EntityId se = s->findByGuid(spGuid); se.isValid()) s->setSplineData(se, beforeSd, false);
                                }
                                if (EntityId e = s->findByGuid(pg); e.isValid()) { s->ensurePhysicsTag(e) = savedPt; s->markCadDirty(); }
                            };
                            op.redoFn = [s = &scene, pg, hadSp, spGuid, afterSd]() {
                                if (hadSp) {
                                    if (EntityId se = s->findByGuid(spGuid); se.isValid()) s->setSplineData(se, afterSd, false);
                                }
                                if (EntityId e = s->findByGuid(pg); e.isValid()) { s->removePhysicsTag(e); s->markCadDirty(); }
                            };
                            he.ops.push_back(std::move(op));
                            scene.commitHistory(std::move(he));
                        }
                    } else if (item.uiAction == kActMenuRemoveEntityAnim) {
                        const EntityId tgt = (menuContextEntity_.isValid() && scene.isAlive(menuContextEntity_))
                                                 ? menuContextEntity_ : scene.selectedEntity();
                        if (tgt.isValid() && scene.isAlive(tgt)) {
                            const Guid128 g = scene.guids()[scene.toDense(tgt)];
                            if (scene.animation().removeAllTracksForWithUndo(scene, g)) {
                                showToast("Removed animation");
                            }
                        }
                    } else if (item.uiAction == kActMenuTimelineSetPsr) {
                        hostEvent = EditorHostEvent::AnimSetKey;
                    } else if (item.uiAction == kActMenuTimelineDelPsr) {
                        hostEvent = EditorHostEvent::AnimDeleteKey;
                    } else if (item.uiAction == kActMenuTimelineShowCrv) {
                        const EntityId selE = scene.selectedEntity();
                        if (selE.isValid() && scene.isAlive(selE)) {
                            const Guid128 g = scene.guids()[scene.toDense(selE)];
                            std::vector<CurveChannelDesc> descs;
                            for (const auto& tr : scene.animation().tracks()) {
                                if (tr.targetGuid == g && !tr.keys.empty()) {
                                    descs.push_back({g, tr.channel, tr.propertyPath, curveTrackShortLabel(scene, tr)});
                                }
                            }
                            if (!descs.empty()) openCurveChannels(descs, false);
                        }
                    } else if (item.uiAction == kActMenuMorphModeModel || item.uiAction == kActMenuMorphModeSolve ||
                               item.uiAction == kActMenuMorphModeEdit) {
                        if (menuContextEntity_.isValid() && scene.isAlive(menuContextEntity_)) {
                            const MorphMode afterM = (item.uiAction == kActMenuMorphModeModel) ? MorphMode::Modelling
                                                   : (item.uiAction == kActMenuMorphModeSolve ? MorphMode::Solve : MorphMode::Edit);
                            switchMorphModeWithUndo(scene, menuContextEntity_, afterM, meshes);
                        }
                    } else if (item.uiAction == kActMenuClearMap && activeMaterial_ < scene.materials().size()) {
                        const u32 startDepth = scene.undoDepth();
                        ensureEditableMaterial(scene, bus);
                        scene.clearMaterialMapWithUndo(activeMaterial_, menuContextSlot_);
                        scene.coalesceUndoEntriesSince(startDepth, "Clear Texture Map");
                    } else if (item.uiAction == kActMenuMapOrm && activeMaterial_ < scene.materials().size()) {
                        const auto& curM = scene.materials()[activeMaterial_];
                        u32 aIdx = curM.mapAssets[menuContextSlot_];
                        if (aIdx == kInvalidU32 && (menuContextSlot_ == kMapRough || menuContextSlot_ == kMapMetal)) {
                            aIdx = curM.mapAssets[kMapMetalRough];
                        }
                        if (aIdx != kInvalidU32 && aIdx < scene.textureAssets().size()) {
                            bool hasUvForMat = false;
                            for (u32 si = 0; si < scene.count() && !hasUvForMat; ++si) {
                                const u32 mi = scene.meshIndices()[si];
                                if (mi < meshes.size() && meshes[mi].hasAuthoredUv && !meshes[mi].uvs.empty()) {
                                    if (scene.effectiveMaterialId(scene.entityIds()[si]) == activeMaterial_) hasUvForMat = true;
                                }
                            }
                            const Guid128 g = scene.textureAssets()[aIdx].uid;
                            commitOneShotMaterialEdit(scene, [&](MaterialRecord& m) {
                                if (hasUvForMat) {
                                    m.mapAssets[kMapAo] = aIdx; m.mapGuids[kMapAo] = g; m.aoChannel = 0u;
                                }
                                m.mapAssets[kMapRough]      = aIdx; m.mapGuids[kMapRough] = g; m.roughChannel = 1u;
                                m.mapAssets[kMapMetal]      = aIdx; m.mapGuids[kMapMetal] = g; m.metalChannel = 2u;
                                m.mapAssets[kMapMetalRough] = kInvalidU32; m.mapGuids[kMapMetalRough] = Guid128{};
                                return true;
                            }, "Apply ORM Map");
                        }
                    } else if (item.uiAction >= kActMenuMapChBase && item.uiAction < kActMenuMapChBase + 5u &&
                               activeMaterial_ < scene.materials().size()) {
                        const u32 ch = item.uiAction - kActMenuMapChBase;
                        const u32 slotCtx = menuContextSlot_;
                        commitOneShotMaterialEdit(scene, [&](MaterialRecord& m) {
                            if (slotCtx == kMapOpacity)     m.opacityChannel = ch;
                            else if (slotCtx == kMapRough)  m.roughChannel   = ch;
                            else if (slotCtx == kMapMetal)  m.metalChannel   = ch;
                            else if (slotCtx == kMapAo)     m.aoChannel      = ch;
                            return true;
                        }, "Switch Texture Channel");
                    } else if (item.uiAction == kActMenuCurvesFit) {
                        curvesFitRequested_ = true;
                        curves2dPan_        = {0.0f, 0.0f};
                        curves2dZoom_       = 1.0f;
                        curves3dYaw_        = 0.65f;
                        curves3dPitch_      = 0.55f;
                        curves3dDist_       = 3.1f;
                        curves3dPan_        = {0.0f, 0.0f};
                    } else if (item.uiAction == kActMenuCurvesTime) {
                        curvesViewMode_ = 0u;
                    } else if (item.uiAction == kActMenuCurvesSoft || item.uiAction == kActMenuCurvesHard ||
                               item.uiAction == kActMenuCurvesEqual) {
                        auto beforeTracks = scene.animation().tracks();
                        auto& mutTracks   = scene.animation().tracksMut();
                        std::vector<std::pair<i32, i32>> selK = curvesMultiSel_;
                        if (selK.empty() && curvesSelTrack_ >= 0 && curvesSelKey_ >= 0) selK.emplace_back(curvesSelTrack_, curvesSelKey_);
                        bool changed = false;
                        for (const auto& [ti, ki] : selK) {
                            if (ti < 0 || static_cast<size_t>(ti) >= mutTracks.size()) continue;
                            auto& tr = mutTracks[static_cast<size_t>(ti)];
                            if (ki < 0 || static_cast<size_t>(ki) >= tr.keys.size()) continue;
                            auto& kf = tr.keys[static_cast<size_t>(ki)];
                            if (item.uiAction == kActMenuCurvesSoft) {
                                kf.interp        = InterpMode::CubicBezier;
                                kf.autoTangent   = true;
                                kf.hasInTangent  = false;
                                kf.hasOutTangent = false;
                                tr.recomputeAutoTangents();
                                changed = true;
                            } else if (item.uiAction == kActMenuCurvesHard) {
                                kf.interp        = InterpMode::Linear;
                                kf.autoTangent   = false;
                                kf.inTangent     = {0.0, 0.0};
                                kf.outTangent    = {0.0, 0.0};
                                kf.hasInTangent  = false;
                                kf.hasOutTangent = false;
                                changed = true;
                            } else {
                                const f64 li = std::hypot(kf.inTangent.x, kf.inTangent.y);
                                const f64 lo = std::hypot(kf.outTangent.x, kf.outTangent.y);
                                const f64 mean = 0.5 * (li + lo);
                                if (mean > 1e-12) {
                                    Vec2d dir{kf.outTangent.x - kf.inTangent.x, kf.outTangent.y - kf.inTangent.y};
                                    const f64 dn = std::hypot(dir.x, dir.y);
                                    if (dn > 1e-12) {
                                        dir.x /= dn; dir.y /= dn;
                                        if (dir.x < 0.0) { dir.x = -dir.x; dir.y = -dir.y; }
                                        kf.inTangent  = {-dir.x * mean, -dir.y * mean};
                                        kf.outTangent = {dir.x * mean,  dir.y * mean};
                                        kf.interp = InterpMode::CubicBezier;
                                        kf.autoTangent = false;
                                        kf.hasInTangent = kf.hasOutTangent = true;
                                        changed = true;
                                    }
                                }
                            }
                        }
                        if (changed) {
                            const auto afterTracks = scene.animation().tracks();
                            scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
                            HistoryEntry he{}; he.label = "Edit Curve Tangents";
                            HistoryCustomOp op{}; op.approxBytes = (beforeTracks.size() + afterTracks.size()) * 128u;
                            op.undoFn = [s = &scene, beforeTracks]() { s->animation().tracksMut() = beforeTracks; s->animation().evaluateIntoScene(*s, s->animation().timeline().currentFrame); };
                            op.redoFn = [s = &scene, afterTracks]()  { s->animation().tracksMut() = afterTracks;  s->animation().evaluateIntoScene(*s, s->animation().timeline().currentFrame); };
                            he.ops.push_back(std::move(op));
                            scene.commitHistory(std::move(he));
                        }
                    } else if (item.uiAction == kActMenuCurvesSetKey) {
                        const EntityId selE = scene.selectedEntity();
                        if (selE.isValid() && scene.isAlive(selE)) {
                            const auto& tl = scene.animation().timeline();
                            const f64 cw = std::max<f64>(lastCurvesCanvasRect_.z - lastCurvesCanvasRect_.x, 1.0);
                            const f64 frac = std::clamp(static_cast<f64>(menuPosPx_.x - lastCurvesCanvasRect_.x) / cw, 0.0, 1.0);
                            const f64 f = std::clamp(std::round(curvesViewF0_ + frac * std::max(curvesViewF1_ - curvesViewF0_, 1.0)), tl.startFrame, tl.endFrame);
                            scene.animation().setEntityPsrKeysWithUndo(scene, selE, f);
                        }
                    } else if (item.uiAction == kActMenuMotionSoft || item.uiAction == kActMenuMotionHard ||
                               item.uiAction == kActMenuMotionEqual) {
                        const EntityId tgt = menuContextEntity_.isValid() ? menuContextEntity_ : scene.selectedEntity();
                        if (tgt.isValid() && scene.isAlive(tgt)) {
                            const Guid128 g = scene.guids()[scene.toDense(tgt)];
                            const f64 targetF = (motionContextFrame_ > -1e8) ? motionContextFrame_ : scene.animation().timeline().currentFrame;
                            auto beforeTracks = scene.animation().tracks();
                            auto& mutTracks   = scene.animation().tracksMut();
                            bool changed = false;
                            if (item.uiAction == kActMenuMotionEqual) {
                                // Equalize 3D spatial handle lengths across PosX/Y/Z while preserving time handles (.x)!
                                Keyframe* kPtrs[3]{nullptr, nullptr, nullptr};
                                for (auto& tr : mutTracks) {
                                    if (tr.targetGuid != g) continue;
                                    int ax = -1;
                                    if (tr.channel == AnimChannelKind::PosX) ax = 0;
                                    else if (tr.channel == AnimChannelKind::PosY) ax = 1;
                                    else if (tr.channel == AnimChannelKind::PosZ) ax = 2;
                                    if (ax < 0) continue;
                                    for (auto& kf : tr.keys) {
                                        if (std::abs(kf.frame - targetF) <= 0.25) { kPtrs[ax] = &kf; break; }
                                    }
                                }
                                Vec3d inV{kPtrs[0] ? kPtrs[0]->inTangent.y : 0.0,
                                          kPtrs[1] ? kPtrs[1]->inTangent.y : 0.0,
                                          kPtrs[2] ? kPtrs[2]->inTangent.y : 0.0};
                                Vec3d outV{kPtrs[0] ? kPtrs[0]->outTangent.y : 0.0,
                                           kPtrs[1] ? kPtrs[1]->outTangent.y : 0.0,
                                           kPtrs[2] ? kPtrs[2]->outTangent.y : 0.0};
                                const f64 li = length(inV);
                                const f64 lo = length(outV);
                                const f64 mean = 0.5 * (li + lo);
                                Vec3d dir = outV - inV;
                                const f64 dn = length(dir);
                                if (mean > 1e-12 && dn > 1e-12) {
                                    dir = dir * (1.0 / dn);
                                    const Vec3d newIn  = dir * (-mean);
                                    const Vec3d newOut = dir * mean;
                                    const f64 nInArr[3]  = {newIn.x, newIn.y, newIn.z};
                                    const f64 nOutArr[3] = {newOut.x, newOut.y, newOut.z};
                                    for (int ax = 0; ax < 3; ++ax) {
                                        if (!kPtrs[ax]) continue;
                                        kPtrs[ax]->inTangent.y   = nInArr[ax];
                                        kPtrs[ax]->outTangent.y  = nOutArr[ax];
                                        kPtrs[ax]->interp        = InterpMode::CubicBezier;
                                        kPtrs[ax]->autoTangent   = false;
                                        kPtrs[ax]->hasInTangent  = true;
                                        kPtrs[ax]->hasOutTangent = true;
                                        changed = true;
                                    }
                                }
                            } else {
                                for (auto& tr : mutTracks) {
                                    if (tr.targetGuid != g) continue;
                                    if (tr.channel != AnimChannelKind::PosX && tr.channel != AnimChannelKind::PosY &&
                                        tr.channel != AnimChannelKind::PosZ) continue;
                                    bool trCh = false;
                                    for (auto& kf : tr.keys) {
                                        if (std::abs(kf.frame - targetF) <= 0.25) {
                                            if (item.uiAction == kActMenuMotionSoft) {
                                                kf.interp        = InterpMode::CubicBezier;
                                                kf.autoTangent   = true;
                                                kf.hasInTangent  = false;
                                                kf.hasOutTangent = false;
                                            } else {
                                                kf.interp        = InterpMode::Linear;
                                                kf.autoTangent   = false;
                                                kf.inTangent     = {0.0, 0.0};
                                                kf.outTangent    = {0.0, 0.0};
                                                kf.hasInTangent  = false;
                                                kf.hasOutTangent = false;
                                            }
                                            trCh = true;
                                            changed = true;
                                        }
                                    }
                                    if (trCh && item.uiAction == kActMenuMotionSoft) tr.recomputeAutoTangents();
                                }
                            }
                            if (changed) {
                                const auto afterTracks = scene.animation().tracks();
                                scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
                                HistoryEntry he{}; he.label = "Motion Key Tangent";
                                HistoryCustomOp op{}; op.approxBytes = (beforeTracks.size() + afterTracks.size()) * 128u;
                                op.undoFn = [s = &scene, beforeTracks]() { s->animation().tracksMut() = beforeTracks; s->animation().evaluateIntoScene(*s, s->animation().timeline().currentFrame); };
                                op.redoFn = [s = &scene, afterTracks]()  { s->animation().tracksMut() = afterTracks;  s->animation().evaluateIntoScene(*s, s->animation().timeline().currentFrame); };
                                he.ops.push_back(std::move(op));
                                scene.commitHistory(std::move(he));
                            }
                        }
                    } else if (item.uiAction == kActMenuMorphRowSetKey || item.uiAction == kActMenuMorphRowDelKey ||
                               item.uiAction == kActMenuMorphRowShowCurves || item.uiAction == kActMenuMorphRowRename ||
                               item.uiAction == kActMenuMorphRowMoveUp || item.uiAction == kActMenuMorphRowMoveDn ||
                               item.uiAction == kActMenuMorphRowInterpLin || item.uiAction == kActMenuMorphRowInterpArc ||
                               item.uiAction == kActMenuMorphRowInterpSpl || item.uiAction == kActMenuMorphRowDelete) {
                        const EntityId tgt = menuContextEntity_.isValid() ? menuContextEntity_ : scene.selectedEntity();
                        if (tgt.isValid() && scene.isAlive(tgt)) {
                            const u32 pi = menuContextSlot_;
                            if (auto* mt = scene.morphTag(tgt); mt && pi < mt->poses.size()) {
                                const Guid128 g = scene.guids()[scene.toDense(tgt)];
                                const std::string pPath = !mt->uid.empty()
                                    ? ("tag:" + mt->uid + ":" + mt->poses[pi].name)
                                    : ("morph." + std::to_string(pi));
                                if (item.uiAction == kActMenuMorphRowShowCurves) {
                                    openCurveChannels({{g, AnimChannelKind::CustomProperty, pPath, mt->poses[pi].name}}, false);
                                } else if (item.uiAction == kActMenuMorphRowSetKey) {
                                    const f64 cf = scene.animation().timeline().currentFrame;
                                    scene.animation().setSingleChannelKeyWithUndo(scene, g, AnimChannelKind::CustomProperty, cf, mt->poses[pi].weight, pPath);
                                    hostEvent = EditorHostEvent::MorphUpdateActivePose;
                                } else if (item.uiAction == kActMenuMorphRowDelKey) {
                                    const f64 cf = scene.animation().timeline().currentFrame;
                                    scene.animation().deleteSingleChannelKeyWithUndo(scene, g, AnimChannelKind::CustomProperty, cf, pPath);
                                } else if (item.uiAction == kActMenuMorphRowRename) {
                                    textEditMode_       = TextEditMode::RenameMorphPose;
                                    textEditEntity_     = tgt;
                                    renameMorphPoseIdx_ = pi;
                                    textEditBuffer_     = mt->poses[pi].name;
                                    textEditCaret_      = textEditBuffer_.size();
                                    textEditSelectAll_  = true;
                                } else if (item.uiAction == kActMenuMorphRowMoveUp && pi > 0u) {
                                    if (mt->reorderPose(pi, pi - 1u)) {
                                        scene.markCadDirty();
                                        HistoryEntry he{}; he.label = "Reorder Morph Pose";
                                        HistoryCustomOp op{}; op.approxBytes = 64u;
                                        op.undoFn = [s = &scene, g, pi]() { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e)) { m->reorderPose(pi - 1u, pi); s->markCadDirty(); } };
                                        op.redoFn = [s = &scene, g, pi]() { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e)) { m->reorderPose(pi, pi - 1u); s->markCadDirty(); } };
                                        he.ops.push_back(std::move(op));
                                        scene.commitHistory(std::move(he));
                                    }
                                } else if (item.uiAction == kActMenuMorphRowMoveDn && pi + 1u < mt->poses.size()) {
                                    if (mt->reorderPose(pi, pi + 1u)) {
                                        scene.markCadDirty();
                                        HistoryEntry he{}; he.label = "Reorder Morph Pose";
                                        HistoryCustomOp op{}; op.approxBytes = 64u;
                                        op.undoFn = [s = &scene, g, pi]() { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e)) { m->reorderPose(pi + 1u, pi); s->markCadDirty(); } };
                                        op.redoFn = [s = &scene, g, pi]() { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e)) { m->reorderPose(pi, pi + 1u); s->markCadDirty(); } };
                                        he.ops.push_back(std::move(op));
                                        scene.commitHistory(std::move(he));
                                    }
                                } else if (item.uiAction == kActMenuMorphRowInterpLin || item.uiAction == kActMenuMorphRowInterpArc ||
                                           item.uiAction == kActMenuMorphRowInterpSpl) {
                                    const MorphInterp beforeI = mt->poses[pi].interp;
                                    const MorphInterp afterI  = (item.uiAction == kActMenuMorphRowInterpLin) ? MorphInterp::Linear
                                                              : (item.uiAction == kActMenuMorphRowInterpArc ? MorphInterp::Arc : MorphInterp::Spline);
                                    if (beforeI != afterI) {
                                        mt->setPoseInterp(pi, afterI);
                                        scene.markCadDirty();
                                        HistoryEntry he{}; he.label = "Morph Interp";
                                        HistoryCustomOp op{}; op.approxBytes = 64u;
                                        op.undoFn = [s = &scene, g, pi, beforeI]() { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e); m && pi < m->poses.size()) { m->setPoseInterp(pi, beforeI); s->markCadDirty(); } };
                                        op.redoFn = [s = &scene, g, pi, afterI]()  { if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e); m && pi < m->poses.size()) { m->setPoseInterp(pi, afterI);  s->markCadDirty(); } };
                                        he.ops.push_back(std::move(op));
                                        scene.commitHistory(std::move(he));
                                    }
                                } else if (item.uiAction == kActMenuMorphRowDelete) {
                                    const MorphTag beforeTag = *mt;
                                    const auto beforeTracks  = scene.animation().tracks();
                                    const std::string pName  = mt->poses[pi].name;
                                    const std::string tUid   = mt->uid;
                                    if (mt->removePose(pi)) {
                                        scene.animation().removeMorphPoseTracks(g, tUid, pName, pi);
                                        const MorphTag afterTag = *mt;
                                        const auto afterTracks  = scene.animation().tracks();
                                        scene.markCadDirty();
                                        HistoryEntry he{}; he.label = "Delete Morph Pose";
                                        HistoryCustomOp op{}; op.approxBytes = beforeTag.poses.size() * 2048u + 256u;
                                        op.undoFn = [s = &scene, g, beforeTag, beforeTracks]() {
                                            if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e)) *m = beforeTag;
                                            s->animation().tracksMut() = beforeTracks;
                                            s->markCadDirty();
                                        };
                                        op.redoFn = [s = &scene, g, afterTag, afterTracks]() {
                                            if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e)) *m = afterTag;
                                            s->animation().tracksMut() = afterTracks;
                                            s->markCadDirty();
                                        };
                                        he.ops.push_back(std::move(op));
                                        scene.commitHistory(std::move(he));
                                    }
                                }
                            }
                        }
                    } else if (item.uiAction == kActMenuMatAssign && scene.selectedCount() > 0) {
                        scene.setEntityMaterialWithUndo(scene.selectedEntities(), activeMaterial_);
                    } else if (item.uiAction == kActMenuMatDup) {
                        const u32 ni = scene.duplicateMaterialWithUndo(activeMaterial_);
                        if (ni != kInvalidU32) activeMaterial_ = ni;
                    } else if (item.uiAction == kActMenuMatRen && activeMaterial_ < scene.materials().size()) {
                        renameMatIdx_   = activeMaterial_;
                        textEditMode_   = TextEditMode::RenameMaterial;
                        textEditBuffer_ = scene.materials()[activeMaterial_].name;
                    } else if (item.uiAction == kActMenuMatDel) {
                        std::vector<u32> delList;
                        for (u32 mIdx : selectedMaterials_) {
                            if (mIdx < scene.materials().size() && !scene.isDefaultMaterial(mIdx)) delList.push_back(mIdx);
                        }
                        if (delList.empty() && activeMaterial_ < scene.materials().size() && !scene.isDefaultMaterial(activeMaterial_)) {
                            delList.push_back(activeMaterial_);
                        }
                        if (scene.deleteMaterialsBatchWithUndo(delList)) {
                            selectedMaterials_.clear();
                            if (activeMaterial_ >= scene.materials().size()) activeMaterial_ = 0;
                        }
                    } else if (item.uiAction >= kActMenuRecentBase && item.uiAction < kActMenuRecentBase + 12u) {
                        const u32 ri = item.uiAction - kActMenuRecentBase;
                        if (ri < recentFiles_.size()) {
                            pendingRecentFile_ = recentFiles_[ri];
                            hostEvent          = EditorHostEvent::OpenRecentFile;
                        }
                    } else if (item.uiAction == kActNumCtxSetKey || item.uiAction == kActNumCtxDelKey ||
                               item.uiAction == kActNumCtxRemoveAnim || item.uiAction == kActNumCtxShowCurves) {
                        const f64 cf = scene.animation().timeline().currentFrame;
                        if (numCtxHudGroup_ <= 2u) {
                            const u32 grp = numCtxHudGroup_;
                            numCtxHudGroup_ = kInvalidU32;
                            const EntityId selE = scene.selectedEntity();
                            if (selE.isValid() && scene.isAlive(selE)) {
                                const u32 baseFid = (grp == 0u) ? kPosX : (grp == 1u ? kRotX : kSclX);
                                if (item.uiAction == kActNumCtxShowCurves) {
                                    std::vector<CurveChannelDesc> descs;
                                    for (u32 c = 0; c < 3u; ++c) {
                                        Guid128 g{}; AnimChannelKind ch = AnimChannelKind::PosX; std::string pp, lbl;
                                        if (resolveFieldAnimChannel(scene, baseFid + c, g, ch, pp, nullptr, &lbl)) {
                                            if (const auto* tr = scene.animation().findTrack(g, ch, pp); tr && !tr->keys.empty()) {
                                                descs.push_back({g, ch, pp, lbl});
                                            }
                                        }
                                    }
                                    if (!descs.empty()) openCurveChannels(descs, false);
                                } else if (item.uiAction == kActNumCtxRemoveAnim) {
                                    const Guid128 g = scene.guids()[scene.toDense(selE)];
                                    const AnimChannelKind bCh = static_cast<AnimChannelKind>(grp * 3u);
                                    const auto beforeTracks = scene.animation().tracks();
                                    auto& mutTracks = scene.animation().tracksMut();
                                    const size_t beforeSz = mutTracks.size();
                                    mutTracks.erase(std::remove_if(mutTracks.begin(), mutTracks.end(), [&](const AnimationTrack& tr) {
                                        return tr.targetGuid == g &&
                                               static_cast<u32>(tr.channel) >= static_cast<u32>(bCh) &&
                                               static_cast<u32>(tr.channel) < static_cast<u32>(bCh) + 3u;
                                    }), mutTracks.end());
                                    if (mutTracks.size() != beforeSz) {
                                        const auto afterTracks = scene.animation().tracks();
                                        scene.animation().evaluateIntoScene(scene, cf);
                                        HistoryEntry he{}; he.label = "Remove Animation";
                                        HistoryCustomOp op{}; op.approxBytes = (beforeTracks.size() + afterTracks.size()) * 128u;
                                        op.undoFn = [s = &scene, beforeTracks]() { s->animation().tracksMut() = beforeTracks; s->animation().evaluateIntoScene(*s, s->animation().timeline().currentFrame); };
                                        op.redoFn = [s = &scene, afterTracks]()  { s->animation().tracksMut() = afterTracks;  s->animation().evaluateIntoScene(*s, s->animation().timeline().currentFrame); };
                                        he.ops.push_back(std::move(op));
                                        scene.commitHistory(std::move(he));
                                        showToast("Removed animation");
                                    }
                                } else {
                                    const u32 startDepth = scene.undoDepth();
                                    for (u32 c = 0; c < 3u; ++c) {
                                        Guid128 g{}; AnimChannelKind ch = AnimChannelKind::PosX; std::string pp; f64 rv = 0.0;
                                        if (resolveFieldAnimChannel(scene, baseFid + c, g, ch, pp, &rv)) {
                                            if (item.uiAction == kActNumCtxSetKey) {
                                                scene.animation().setSingleChannelKeyWithUndo(scene, g, ch, cf, rv, pp);
                                            } else {
                                                scene.animation().deleteSingleChannelKeyWithUndo(scene, g, ch, cf, pp);
                                            }
                                        }
                                    }
                                    scene.coalesceUndoEntriesSince(startDepth, item.uiAction == kActNumCtxSetKey ? "Set Key" : "Delete Key");
                                    showToast((item.uiAction == kActNumCtxSetKey ? "Set key at frame " : "Deleted key at frame ") +
                                              std::to_string(static_cast<i64>(std::llround(cf))));
                                }
                            }
                        } else {
                            const u32 fid = numCtxFieldId_;
                            if (item.uiAction == kActNumCtxSetKey && isMaterialField(fid) &&
                                activeMaterial_ < scene.materials().size() && scene.isDefaultMaterial(activeMaterial_)) {
                                ensureEditableMaterial(scene, bus);
                            }
                            Guid128 tgtGuid{};
                            AnimChannelKind ch = AnimChannelKind::PosX;
                            std::string propPath, lbl;
                            f64 rawVal = 0.0;
                            const bool resolved = resolveFieldAnimChannel(scene, fid, tgtGuid, ch, propPath, &rawVal, &lbl);
                            if (item.uiAction == kActNumCtxShowCurves && resolved) {
                                openCurveChannels({{tgtGuid, ch, propPath, lbl}}, false);
                            } else if (item.uiAction == kActNumCtxRemoveAnim && resolved) {
                                auto beforeTracks = scene.animation().tracks();
                                auto& mutTracks   = scene.animation().tracksMut();
                                const size_t beforeSz = mutTracks.size();
                                mutTracks.erase(std::remove_if(mutTracks.begin(), mutTracks.end(), [&](const AnimationTrack& tr) {
                                    return tr.targetGuid == tgtGuid && tr.channel == ch && tr.propertyPath == propPath;
                                }), mutTracks.end());
                                if (mutTracks.size() != beforeSz) {
                                    const auto afterTracks = scene.animation().tracks();
                                    scene.animation().evaluateIntoScene(scene, cf);
                                    HistoryEntry he{}; he.label = "Remove Animation";
                                    HistoryCustomOp op{}; op.approxBytes = (beforeTracks.size() + afterTracks.size()) * 128u;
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
                                    showToast("Removed animation");
                                }
                            } else if (resolved) {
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
            }
        } else if (actClicked >= kActBaseHost && actClicked < kActTabBase) {
            hostEvent = static_cast<EditorHostEvent>(actClicked - kActBaseHost);
            // Creation from Objects Library switches to Attributes tab (exact index.html add(type)!)
            if (activeTab_ == PanelTab::Objects && hostEvent != EditorHostEvent::None) {
                activeTab_       = PanelTab::Attributes;
                selectedTagKind_ = SelectedTagKind::None;
            }
        } else if (actClicked >= kActTabBase && actClicked < kActTabBase + 5u) {
            activeTab_      = static_cast<PanelTab>(actClicked - kActTabBase);
            panelScrollDip_ = 0.0f;
        } else if (actClicked == kActFileOpenMenu) {
            suppressHoverMenuBtnAct_ = kActFileOpenMenu;
            closeContextMenu();
            hostEvent = EditorHostEvent::OpenScene;
        } else if (actClicked == kActFileSaveMenu) {
            suppressHoverMenuBtnAct_ = kActFileSaveMenu;
            closeContextMenu();
            if (input.shiftDown)      hostEvent = EditorHostEvent::SaveHashAs;
            else if (input.altDown)   hostEvent = EditorHostEvent::SaveIncremental;
            else                      hostEvent = EditorHostEvent::SaveHash;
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
        } else if (actClicked >= kActPluginToggleBase && actClicked < kActPluginToggleBase + 11u) {
            static constexpr std::array<std::pair<const char*, const char*>, 11> kPluginTileIds = {{
                {"3d-printer", "printer"},
                {"atomic",     "atomic"},
                {"mill",       "cnc"},
                {"thermal",    "thermal"},
                {"structural", "structural"},
                {"circuit",    "circuit"},
                {"cfd",        "cfd"},
                {"magneto",    "magneto"},
                {"cut",        "cut"},
                {"rf",         "rf"},
                {"optics",     "optics"},
            }};
            const auto& [pid, ptype] = kPluginTileIds[actClicked - kActPluginToggleBase];
            if (pluginHost_) {
                if (const auto* pm = pluginHost_->find(pid); pm && !pm->enabled) {
                    pluginHost_->setEnabled(pid, true);
                }
            }
            const auto res = bus.dispatch("plugins.create", {{"plugin", std::string(pid)}, {"type", std::string(ptype)}});
            if (res.ok) {
                activeTab_       = PanelTab::Attributes;
                selectedTagKind_ = SelectedTagKind::None;
            }
            if (!res.message.empty()) showToast(res.message);
        } else if (actClicked == kActCamBtn) {
            if (!camWasDragged) hostEvent = EditorHostEvent::CreateCamera;
        } else if (actClicked == kActToggleControl) {
            hostEvent = EditorHostEvent::DetachSceneControl;
        } else if (actClicked == kActToggleDoc) {
            editingDoc_   = true;
            docCaret_     = scene.documentation().text().size();
            editFieldId_  = kNumNone;
            textEditMode_ = TextEditMode::None;
            hostEvent     = EditorHostEvent::DetachDoc;
        } else if (actClicked == kActToggleUv) {
            hostEvent = EditorHostEvent::ToggleUvProjectionMode;
        } else if (actClicked == kActCloseHelp) {
            showHelp_ = false;
        } else if (actClicked == kActDocBodyClick) {
            editingDoc_   = true;
            docCaret_     = scene.documentation().text().size();
            scene.documentation().sealUndoBarrier();
            editFieldId_  = kNumNone;
            textEditMode_ = TextEditMode::None;
        } else if (actClicked == kActDocEditToggle) {
            editingDoc_   = !editingDoc_;
            if (editingDoc_) docCaret_ = scene.documentation().text().size();
            scene.documentation().sealUndoBarrier();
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
            selectionArea_ = SelectionArea::Materials;
            selectedMaterials_.clear();
            selectedMaterials_.insert(activeMaterial_);
            materialAnchor_ = activeMaterial_;
        } else if (actClicked == kActMatCleanup) {
            // Safe cleanup + deduplication respecting both entity materialIds and CanonicalMesh::materialPalette face masks!
            const u32 removed = scene.cleanupAndDeduplicateMaterialsWithUndo(meshes);
            selectedMaterials_.clear();
            if (activeMaterial_ >= scene.materials().size()) activeMaterial_ = 0;
            showToast(removed > 0 ? ("Cleaned " + std::to_string(removed) + " unused/duplicate materials") : "No unused materials");
        } else if (actClicked == kActMatNormalY && activeMaterial_ < scene.materials().size()) {
            if (scene.materials()[activeMaterial_].mapAssets[kMapNormal] != kInvalidU32) {
                commitOneShotMaterialEdit(scene, [](MaterialRecord& m) {
                    m.normalY = (m.normalY < 0.0) ? 1.0 : -1.0;
                    return true;
                }, "Flip Normal Y");
            }
        } else if (actClicked >= kActMatSlotBase && actClicked < kActMatSlotBase + 8u) {
            if (suppressNextAssetClick_) {
                suppressNextAssetClick_ = false;
            } else {
                const u32 slotIdx = actClicked - kActMatSlotBase;
                activeMapSlot_ = slotIdx;
                const bool hasMap = (activeMaterial_ < scene.materials().size() &&
                                     (scene.materials()[activeMaterial_].mapAssets[slotIdx] != kInvalidU32 ||
                                      ((slotIdx == kMapRough || slotIdx == kMapMetal) && scene.materials()[activeMaterial_].mapAssets[kMapMetalRough] != kInvalidU32)));
                if (hasMap) {
                    const u32 startDepth = scene.undoDepth();
                    ensureEditableMaterial(scene, bus);
                    scene.clearMaterialMapWithUndo(activeMaterial_, slotIdx);
                    scene.coalesceUndoEntriesSince(startDepth, "Clear Texture Map");
                } else {
                    hostEvent = EditorHostEvent::LoadMaterialMap;
                }
            }
        } else if (actClicked >= kActMatPalBase && actClicked < kActMatPalBase + 21u) {
            const auto& ph = kMaterialPaletteHsl[actClicked - kActMatPalBase];
            if (activeMaterial_ < scene.materials().size()) {
                commitOneShotMaterialEdit(scene, [&](MaterialRecord& m) {
                    m.h = ph.h; m.s = ph.s; m.l = ph.l;
                    return true;
                }, "Material Swatch");
            }
        } else if ((actClicked >= kActMatCardBase && actClicked < kActMatCardBase + 2000u) ||
                   (actClicked >= kActMatCardRenameBase && actClicked < kActMatCardRenameBase + 2000u)) {
            if (suppressNextAssetClick_) {
                suppressNextAssetClick_ = false;
            } else {
                const u32 mi = (actClicked >= kActMatCardRenameBase) ? (actClicked - kActMatCardRenameBase) : (actClicked - kActMatCardBase);
                if (mi < scene.materials().size()) {
                    selectionArea_ = SelectionArea::Materials;
                    if (input.shiftDown) {
                        const u32 anchor = (materialAnchor_ < scene.materials().size() && !scene.isDefaultMaterial(materialAnchor_)) ? materialAnchor_ : mi;
                        if (!input.ctrlDown) selectedMaterials_.clear();
                        const u32 lo = std::min(anchor, mi), hi = std::max(anchor, mi);
                        for (u32 j = lo; j <= hi; ++j) {
                            if (!scene.isDefaultMaterial(j)) selectedMaterials_.insert(j);
                        }
                        activeMaterial_ = mi;
                    } else if (input.ctrlDown) {
                        if (selectedMaterials_.contains(mi)) {
                            selectedMaterials_.erase(mi);
                            if (activeMaterial_ == mi && !selectedMaterials_.empty()) {
                                activeMaterial_ = *selectedMaterials_.begin();
                            }
                        } else {
                            selectedMaterials_.insert(mi);
                            activeMaterial_ = mi;
                            materialAnchor_ = mi;
                        }
                    } else {
                        selectedMaterials_.clear();
                        selectedMaterials_.insert(mi);
                        activeMaterial_ = mi;
                        materialAnchor_ = mi;
                    }
                }
            }
        } else if (actClicked >= kActTexCardBase && actClicked < kActTexCardBase + 2000u) {
            if (suppressNextAssetClick_) {
                suppressNextAssetClick_ = false;
            } else {
                selectionArea_      = SelectionArea::Textures;
                selectedTexCardIdx_ = actClicked - kActTexCardBase;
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
            const EntityId selE = scene.selectedEntity();
            if (selE.isValid() && scene.isAlive(selE)) {
                const u32 baseFid = (actClicked == kActCurvesTogPos) ? kPosX
                                  : (actClicked == kActCurvesTogRot ? kRotX : kSclX);
                std::vector<CurveChannelDesc> descs;
                for (u32 c = 0; c < 3u; ++c) {
                    Guid128 g{}; AnimChannelKind ch = AnimChannelKind::PosX; std::string pp, lbl;
                    if (resolveFieldAnimChannel(scene, baseFid + c, g, ch, pp, nullptr, &lbl)) {
                        if (const auto* tr = scene.animation().findTrack(g, ch, pp); tr && !tr->keys.empty()) {
                            descs.push_back({g, ch, pp, lbl});
                        }
                    }
                }
                if (!descs.empty()) {
                    if (showCurves_ && input.shiftDown) {
                        openCurveChannels(descs, true);
                    } else if (showCurves_ && !curvesChannels_.empty()) {
                        bool allPresent = true;
                        for (const auto& d : descs) {
                            if (std::find(curvesChannels_.begin(), curvesChannels_.end(), d) == curvesChannels_.end()) {
                                allPresent = false; break;
                            }
                        }
                        if (allPresent && curvesChannels_.size() > descs.size()) {
                            for (const auto& d : descs) {
                                curvesChannels_.erase(std::remove(curvesChannels_.begin(), curvesChannels_.end(), d), curvesChannels_.end());
                            }
                            curvesFitRequested_ = true;
                        } else {
                            openCurveChannels(descs, false);
                        }
                    } else {
                        openCurveChannels(descs, false);
                    }
                }
            }
        } else if (actClicked == kActCurvesAxisX || actClicked == kActCurvesAxisY || actClicked == kActCurvesAxisZ) {
            const auto vis = resolveVisibleCurveTracks(scene);
            if (!vis.empty()) {
                const size_t slot = static_cast<size_t>(actClicked - kActCurvesAxisX);
                curvesAxisIdx_[slot] = (curvesAxisIdx_[slot] + 1u) % static_cast<u32>(vis.size());
                curves2dPan_ = {0.0f, 0.0f}; curves2dZoom_ = 1.0f;
            }
        } else if (actClicked == kActCurvesMode1D || actClicked == kActCurvesMode2D || actClicked == kActCurvesMode3D) {
            curvesViewMode_     = static_cast<u8>(actClicked - kActCurvesMode1D);
            curvesFitRequested_ = true;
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
        } else if (actClicked >= kActNumScrubBase && actClicked < kActNumScrubBase + kMaxNumericFieldId) {
            const u32 fid = actClicked - kActNumScrubBase;
            if (!scrubMutated_) {
                Guid128 g{}; AnimChannelKind ch = AnimChannelKind::PosX; std::string pp, lbl;
                if (resolveFieldAnimChannel(scene, fid, g, ch, pp, nullptr, &lbl)) {
                    if (const auto* tr = scene.animation().findTrack(g, ch, pp); tr && !tr->keys.empty()) {
                        openCurveChannels({{g, ch, pp, lbl}}, input.shiftDown);
                    }
                }
            }
        } else if (actClicked >= kActNumEditBase && actClicked < kActNumEditBase + kMaxNumericFieldId) {
            if (suppressNextNumEditClick_) {
                suppressNextNumEditClick_ = false;
            } else {
                const u32 fid = actClicked - kActNumEditBase;
                if (input.shiftDown) {
                    Guid128 g{}; AnimChannelKind ch = AnimChannelKind::PosX; std::string pp, lbl;
                    if (resolveFieldAnimChannel(scene, fid, g, ch, pp, nullptr, &lbl)) {
                        if (const auto* tr = scene.animation().findTrack(g, ch, pp); tr && !tr->keys.empty()) {
                            openCurveChannels({{g, ch, pp, lbl}}, true);
                            showToast("Appended channel to Curves");
                        }
                    }
                } else {
                    if (editFieldId_ != kNumNone && editFieldId_ != fid) commitActiveNumericField(false);
                    beginNumericEdit(fid, false);
                }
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
            const u32 rel = actClicked - kActRowTagMatBase;
            const u32 off = rel / 32u;
            const u32 chipIdx = rel % 32u;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                u32 mid = scene.materialIds()[sl];
                for (const auto& mt : rowMatTagNodes) {
                    if (mt.rowOff == off && mt.chipIdx == chipIdx) { mid = mt.matId; break; }
                }
                if (mid < scene.materials().size()) activeMaterial_ = mid;
                selectedTagKind_    = SelectedTagKind::Material;
                selectedTagOwner_   = scene.entityIds()[sl];
                selectedTagChipIdx_ = chipIdx;
                selectedTagMatId_   = mid;
                selectionArea_      = SelectionArea::Objects;
                activeTab_          = PanelTab::MatEditor;
            }
        } else if (actClicked >= kActRowTagUvBase && actClicked < kActRowTagUvBase + 100000u) {
            // Single-click UV tag selects it without opening UV Viewer (double-click opens DetachUvViewer!)
            const u32 off = actClicked - kActRowTagUvBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                const EntityId eid = scene.entityIds()[sl];
                scene.selectSingle(eid);
                selectedTagKind_    = SelectedTagKind::Uv;
                selectedTagOwner_   = eid;
                selectedTagChipIdx_ = 0u;
                activeTab_          = PanelTab::Attributes;
                browserClearedComponents_ = true;
            }
        } else if (actClicked >= kActRowTagMorphBase && actClicked < kActRowTagMorphBase + 100000u) {
            const u32 off = actClicked - kActRowTagMorphBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                scene.selectSingle(scene.entityIds()[sl]);
                selectedTagKind_    = SelectedTagKind::Morph;
                selectedTagOwner_   = scene.entityIds()[sl];
                selectedTagChipIdx_ = 0u;
                activeTab_          = PanelTab::Attributes;
                browserClearedComponents_ = true;
            }
        } else if (actClicked >= kActRowTagCurvBase && actClicked < kActRowTagCurvBase + 100000u) {
            const u32 off = actClicked - kActRowTagCurvBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                scene.selectSingle(scene.entityIds()[sl]);
                selectedTagKind_    = SelectedTagKind::Curvature;
                selectedTagOwner_   = scene.entityIds()[sl];
                selectedTagChipIdx_ = 0u;
                activeTab_          = PanelTab::Attributes;
                browserClearedComponents_ = true;
            }
        } else if (actClicked >= kActRowTagPhysBase && actClicked < kActRowTagPhysBase + 100000u) {
            const u32 off = actClicked - kActRowTagPhysBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                scene.selectSingle(scene.entityIds()[sl]);
                selectedTagKind_    = SelectedTagKind::Physics;
                selectedTagOwner_   = scene.entityIds()[sl];
                selectedTagChipIdx_ = 0u;
                activeTab_          = PanelTab::Attributes;
                browserClearedComponents_ = true;
            }
        } else if (actClicked >= kActRowTagQuadPatchBase && actClicked < kActRowTagQuadPatchBase + 100000u) {
            const u32 off = actClicked - kActRowTagQuadPatchBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 sl = flatFastPath_ ? (firstRow + off) : treeRows_[firstRow + off].denseSlot;
                scene.selectSingle(scene.entityIds()[sl]);
                selectedTagKind_    = SelectedTagKind::QuadPatch;
                selectedTagOwner_   = scene.entityIds()[sl];
                selectedTagChipIdx_ = 0u;
                activeTab_          = PanelTab::Attributes;
                browserClearedComponents_ = true;
            }
        } else if (actClicked >= kActRowSelectBase && actClicked < kActRowSelectBase + 100000u) {
            const u32 off = actClicked - kActRowSelectBase;
            const u32 totalRows = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
            const u32 firstRow  = static_cast<u32>(std::clamp(browserScrollRows_, 0.0, static_cast<f64>(std::max<u32>(totalRows, 1u) - 1u)));
            if (firstRow + off < totalRows) {
                const u32 clickedRow = firstRow + off;
                const u32 sl = flatFastPath_ ? clickedRow : treeRows_[clickedRow].denseSlot;
                const EntityId eid = scene.entityIds()[sl];
                selectedTagKind_          = SelectedTagKind::None;
                browserClearedComponents_ = true;
                if (input.shiftDown && !input.ctrlDown && browserAnchorRow_ != kInvalidU32 && browserAnchorRow_ < totalRows) {
                    const u32 r0 = std::min(browserAnchorRow_, clickedRow);
                    const u32 r1 = std::max(browserAnchorRow_, clickedRow);
                    for (u32 ri = r0; ri <= r1; ++ri) {
                        const u32 rsl = flatFastPath_ ? ri : treeRows_[ri].denseSlot;
                        if (rsl < scene.count()) scene.setSelected(scene.entityIds()[rsl], true);
                    }
                } else if (input.ctrlDown) {
                    const bool wasSel = (scene.flags()[sl] & kEntitySelected) != 0u;
                    scene.toggleSelected(eid);
                    if (!wasSel) browserAnchorRow_ = clickedRow;
                } else {
                    scene.selectSingle(eid);
                    browserAnchorRow_ = clickedRow;
                }
                const u32 mid = scene.effectiveMaterialId(eid);
                selectionArea_ = SelectionArea::Objects;
                activeMaterial_ = (mid < scene.materials().size()) ? mid : 0u;
                activeTab_ = PanelTab::Attributes;
            }
        } else if (actClicked == kActClnPickTarget || actClicked == kActInstancePick || actClicked == kActTargetPick) {
            refDropFocused_ = true;
        }
        // Attribute toggle & cycle handlers (same-type multi-select aware, 1 Undo!)
        else {
            const EntityId sel = scene.selectedEntity();
            if (sel.isValid() && scene.isAlive(sel)) {
                auto applySameTypeAttr = [&](const char* undoLabel, auto&& mutator) {
                    std::vector<EntityId> targets = selectedSameTypeEntities(scene);
                    if (targets.empty()) targets.push_back(sel);
                    const auto beforeSnaps = captureAttrSnaps(scene, targets);
                    bool anyChanged = false;
                    for (EntityId tgt : targets) {
                        if (scene.isAlive(tgt) && mutator(tgt)) anyChanged = true;
                    }
                    if (anyChanged) {
                        const auto afterSnaps = captureAttrSnaps(scene, targets);
                        commitAttrSnapsUndo(scene, undoLabel, beforeSnaps, afterSnaps);
                    }
                };
                if (actClicked == kActSymToggleX || actClicked == kActSymToggleY || actClicked == kActSymToggleZ ||
                    actClicked == kActSymKeepToggle || actClicked == kActSymMorphTog) {
                    if (const auto* lead = scene.symmetryParams(sel)) {
                        const bool nextVal = (actClicked == kActSymToggleX)   ? !lead->axisX
                                           : (actClicked == kActSymToggleY)   ? !lead->axisY
                                           : (actClicked == kActSymToggleZ)   ? !lead->axisZ
                                           : (actClicked == kActSymMorphTog)  ? !lead->morphSymmetry
                                                                              : !lead->keepOriginal;
                        applySameTypeAttr("Edit Symmetry", [&](EntityId tgt) {
                            if (const auto* sp = scene.symmetryParams(tgt)) {
                                SymmetryParams next = *sp;
                                if (actClicked == kActSymToggleX)      next.axisX = nextVal;
                                else if (actClicked == kActSymToggleY) next.axisY = nextVal;
                                else if (actClicked == kActSymToggleZ) next.axisZ = nextVal;
                                else if (actClicked == kActSymMorphTog) next.morphSymmetry = nextVal;
                                else                                   next.keepOriginal = nextVal;
                                scene.setSymmetryParams(tgt, next, false);
                                return true;
                            }
                            return false;
                        });
                    }
                } else if (actClicked == kActClnModeRadial || actClicked == kActClnModeMatrix || actClicked == kActClnModeObject ||
                           actClicked == kActClnUniformTog || actClicked == kActClnSurfDistCyc ||
                           actClicked == kActClnAlignParallel || actClicked == kActClnAlignTangent) {
                    if (actClicked == kActClnSurfDistCyc && suppressNextEnumClick_) {
                        suppressNextEnumClick_ = false;
                    } else if (const auto* lead = scene.clonerParams(sel)) {
                        const bool nextUni = !lead->uniformScale;
                        const u8 nextDist  = static_cast<u8>((lead->surfaceDistribution + 1u) % 4u);
                        applySameTypeAttr("Edit Cloner", [&](EntityId tgt) {
                            if (const auto* cp = scene.clonerParams(tgt)) {
                                ClonerParams next = *cp;
                                if (actClicked == kActClnModeRadial)         next.mode = ClonerMode::Radial;
                                else if (actClicked == kActClnModeMatrix)    next.mode = ClonerMode::Grid;
                                else if (actClicked == kActClnModeObject)    next.mode = ClonerMode::Surface;
                                else if (actClicked == kActClnAlignParallel) next.splineAlignTangent = false;
                                else if (actClicked == kActClnAlignTangent)  next.splineAlignTangent = true;
                                else if (actClicked == kActClnSurfDistCyc)   next.surfaceDistribution = nextDist;
                                else                                         next.uniformScale = nextUni;
                                scene.setClonerParams(tgt, next, false);
                                return true;
                            }
                            return false;
                        });
                    }
                } else if (actClicked == kActSwpMoveParallel || actClicked == kActSwpMoveTangent) {
                    applySameTypeAttr("Edit Sweep", [&](EntityId tgt) {
                        if (const auto* sp = scene.sweepParams(tgt)) {
                            cad::SweepParams next = *sp;
                            next.parallelMovement = (actClicked == kActSwpMoveParallel);
                            scene.setSweepParams(tgt, next, false);
                            return true;
                        }
                        return false;
                    });
                } else if (actClicked == kActLightKindCycle || actClicked == kActLightHelperTog) {
                    if (actClicked == kActLightKindCycle && suppressNextEnumClick_) {
                        suppressNextEnumClick_ = false;
                    } else if (const auto* lead = scene.lightParams(sel)) {
                        const LightKind nextKind = (lead->kind == LightKind::Directional) ? LightKind::Point : LightKind::Directional;
                        const bool nextHelper = !lead->showHelper;
                        applySameTypeAttr("Edit Light", [&](EntityId tgt) {
                            if (const auto* lp = scene.lightParams(tgt)) {
                                LightParams next = *lp;
                                if (actClicked == kActLightKindCycle) next.kind = nextKind;
                                else next.showHelper = nextHelper;
                                scene.setLightParams(tgt, next, false);
                                return true;
                            }
                            return false;
                        });
                    }
                } else if (actClicked == kActCamRendererPT || actClicked == kActCamRendererVP || actClicked == kActCamRealtimeTog || actClicked == kActCamNavRtTog) {
                    if (const auto* lead = scene.cameraParams(sel)) {
                        const bool nextRt  = !lead->realtime;
                        const bool nextNav = !lead->realtimeDuringNav;
                        applySameTypeAttr("Edit Camera", [&](EntityId tgt) {
                            if (const auto* cp = scene.cameraParams(tgt)) {
                                CameraParams next = *cp;
                                if (actClicked == kActCamRendererPT)       next.usePathTracer = true;
                                else if (actClicked == kActCamRendererVP)  next.usePathTracer = false;
                                else if (actClicked == kActCamRealtimeTog) next.realtime = nextRt;
                                else                                       next.realtimeDuringNav = nextNav;
                                scene.setCameraParams(tgt, next, false);
                                return true;
                            }
                            return false;
                        });
                    }
                } else if (actClicked == kActCamEnvOff || actClicked == kActCamEnvDefault) {
                    const std::string targetEnv = (actClicked == kActCamEnvOff) ? "off" : "default";
                    applySameTypeAttr("Edit Camera Environment", [&](EntityId tgt) {
                        if (const auto* cp = scene.cameraParams(tgt)) {
                            CameraParams next = *cp;
                            next.environment = targetEnv;
                            scene.setCameraParams(tgt, next, false);
                            return true;
                        }
                        return false;
                    });
                    matSys.setEnvironmentMode(actClicked == kActCamEnvOff ? 1u : 0u);
                } else if (actClicked == kActCamEnvImage) {
                    hostEvent = EditorHostEvent::LoadEnvironmentHdri;
                } else if (actClicked == kActSplinePatchTog) {
                    if (const auto* lead = scene.splineData(sel)) {
                        const bool nextPatch = !lead->isSurfacePatch;
                        applySameTypeAttr("Toggle Spline Patch", [&](EntityId tgt) {
                            if (const auto* sd = scene.splineData(tgt)) {
                                SplineNodeData next = *sd; next.isSurfacePatch = nextPatch;
                                scene.setSplineData(tgt, next, false);
                                return true;
                            }
                            return false;
                        });
                    }
                } else if (actClicked == kActSplineModeCad || actClicked == kActSplineModeOrg || actClicked == kActSplineLodTog) {
                    bool leadLod = true;
                    if (const auto* sp = scene.splinePatchParams(sel)) leadLod = sp->autoLod;
                    else if (const auto* sd = scene.splineData(sel))   leadLod = sd->autoLod;
                    const bool nextLod = !leadLod;
                    applySameTypeAttr("Edit Spline Patch", [&](EntityId tgt) {
                        if (const auto* sp = scene.splinePatchParams(tgt)) {
                            SplinePatchParams next = *sp;
                            if (actClicked == kActSplineModeCad)      next.mode = SplinePatchMode::Cad;
                            else if (actClicked == kActSplineModeOrg) next.mode = SplinePatchMode::Organic;
                            else                                      next.autoLod = nextLod;
                            scene.setSplinePatchParams(tgt, next, false);
                            return true;
                        }
                        if (const auto* sd = scene.splineData(tgt)) {
                            SplineNodeData next = *sd;
                            if (actClicked == kActSplineModeCad)      next.patchMode = SplinePatchMode::Cad;
                            else if (actClicked == kActSplineModeOrg) next.patchMode = SplinePatchMode::Organic;
                            else                                      next.autoLod = nextLod;
                            scene.setSplineData(tgt, next, false);
                            return true;
                        }
                        return false;
                    });
                } else if (actClicked == kActExtCapStart || actClicked == kActExtCapEnd ||
                           actClicked == kActExtStartFlat || actClicked == kActExtStartRound ||
                           actClicked == kActExtEndFlat || actClicked == kActExtEndRound ||
                           actClicked == kActExtCustomDirTog) {
                    if (const auto* lead = scene.extrudeParams(sel)) {
                        const bool nextCS = !lead->capStart;
                        const bool nextCE = !lead->capEnd;
                        const bool nextCD = !lead->hasCustomDir;
                        applySameTypeAttr("Edit Extrude", [&](EntityId tgt) {
                            if (const auto* ep = scene.extrudeParams(tgt)) {
                                cad::ExtrudeParams next = *ep;
                                if (actClicked == kActExtCapStart)        next.capStart        = nextCS;
                                else if (actClicked == kActExtCapEnd)     next.capEnd          = nextCE;
                                else if (actClicked == kActExtStartFlat)  next.startBevelRound = false;
                                else if (actClicked == kActExtStartRound) next.startBevelRound = true;
                                else if (actClicked == kActExtEndFlat)    next.endBevelRound   = false;
                                else if (actClicked == kActExtEndRound)   next.endBevelRound   = true;
                                else                                      next.hasCustomDir    = nextCD;
                                scene.setExtrudeParams(tgt, next, false);
                                return true;
                            }
                            return false;
                        });
                    }
                } else if (actClicked == kActStockCarPresetCyc) {
                    if (suppressNextEnumClick_) {
                        suppressNextEnumClick_ = false;
                    } else if (const auto* sap = scene.stockAssetParams(sel); sap && sap->kind == "car") {
                        static constexpr const char* kCarPresets[10] = {
                            "red", "gold", "blue", "silver", "graphite",
                            "green", "white", "violet", "beige", "black"
                        };
                        i32 idx = 0;
                        for (i32 i = 0; i < 10; ++i) {
                            if (sap->preset == kCarPresets[i]) { idx = (i + 1) % 10; break; }
                        }
                        applyEnumIndex(kActStockCarPresetCyc, sel, idx, true);
                    }
                } else if (actClicked >= kActStockCarPresetBase && actClicked < kActStockCarPresetBase + 10u) {
                    applyEnumIndex(kActStockCarPresetCyc, sel, static_cast<i32>(actClicked - kActStockCarPresetBase), true);
                } else if (actClicked >= kActStockHumanMan && actClicked <= kActStockHumanWalk) {
                    if (const auto* sap = scene.stockAssetParams(sel)) {
                        StockAssetParams next = *sap;
                        if (actClicked == kActStockHumanMan)        next.preset = "man";
                        else if (actClicked == kActStockHumanWoman) next.preset = "woman";
                        else if (actClicked == kActStockHumanStand) next.pose   = "stand";
                        else if (actClicked == kActStockHumanSit)   next.pose   = "sit";
                        else if (actClicked == kActStockHumanWalk)  next.pose   = "walk";
                        if (next.preset != sap->preset || next.pose != sap->pose) {
                            pendingStockBefore_    = *sap;
                            hasPendingStockBefore_ = true;
                            scene.setStockAssetParams(sel, next, false);
                            hostEvent = EditorHostEvent::ReloadStockAsset;
                        }
                    }
                } else if (actClicked == kActLatAxisX || actClicked == kActLatAxisY || actClicked == kActLatAxisZ) {
                    applySameTypeAttr("Edit Lathe", [&](EntityId tgt) {
                        if (const auto* lp = scene.latheParams(tgt)) {
                            cad::LatheParams next = *lp;
                            next.axis = (actClicked == kActLatAxisX) ? 0u : (actClicked == kActLatAxisY ? 1u : 2u);
                            scene.setLatheParams(tgt, next, false);
                            return true;
                        }
                        return false;
                    });
                } else if (actClicked == kActBoolSub || actClicked == kActBoolInt || actClicked == kActBoolUni) {
                    applySameTypeAttr("Edit Boolean", [&](EntityId tgt) {
                        if (const auto* bp = scene.booleanParams(tgt)) {
                            BooleanParams next = *bp;
                            next.op = (actClicked == kActBoolSub) ? cad::BooleanOp::Subtract
                                    : (actClicked == kActBoolInt ? cad::BooleanOp::Intersect : cad::BooleanOp::Union);
                            scene.setBooleanParams(tgt, next, false);
                            return true;
                        }
                        return false;
                    });
                } else if (actClicked == kActUniteFastTog) {
                    if (const auto* lead = scene.uniteParams(sel)) {
                        const bool nextFast = !lead->fast;
                        applySameTypeAttr("Edit Unite", [&](EntityId tgt) {
                            if (const auto* up = scene.uniteParams(tgt)) {
                                cad::UniteParams next = *up; next.fast = nextFast;
                                scene.setUniteParams(tgt, next, false);
                                return true;
                            }
                            return false;
                        });
                    }
                } else if (actClicked == kActParamHwSizeCyc || actClicked == kActParamHwTypeCyc || actClicked == kActParamBoltLenCyc) {
                    if (suppressNextEnumClick_) {
                        suppressNextEnumClick_ = false;
                    } else {
                        i32 cnt = 0, curI = 0;
                        if (enumCountAndCurrent(actClicked, sel, cnt, curI) && cnt > 0) {
                            applyEnumIndex(actClicked, sel, (curI + 1) % cnt, true);
                        }
                    }
                } else if (actClicked == kActParamTextEdit) {
                    if (const auto* ps = scene.paramSplineDesc(sel)) {
                        textEditMode_      = TextEditMode::ParamSplineText;
                        textEditEntity_    = sel;
                        textEditBuffer_    = ps->text;
                        textEditCaret_     = textEditBuffer_.size();
                        textEditSelectAll_ = true;
                    }
                } else if (actClicked >= kActPulleyProfBase && actClicked < kActPulleyProfBase + 5u) {
                    static constexpr const char* kProfs[5] = {"GT2","GT3","GT5","H3M","H5M"};
                    const char* targetProf = kProfs[actClicked - kActPulleyProfBase];
                    applySameTypeAttr("Edit Pulley", [&](EntityId tgt) {
                        if (const auto* ps = scene.paramSplineDesc(tgt)) {
                            parametric::ParamSplineDesc next = *ps;
                            next.pulleyProfile = targetProf;
                            scene.setParamSplineDesc(tgt, next, false);
                            return true;
                        }
                        return false;
                    });
                } else if (actClicked >= kActPlantPresetBase && actClicked < kActPlantPresetBase + 16u) {
                    const auto preset = static_cast<plants::PlantPreset>(actClicked - kActPlantPresetBase);
                    std::vector<EntityId> targets = selectedSameTypeEntities(scene);
                    if (targets.empty()) targets.push_back(sel);
                    if (targets.size() == 1u) {
                        plants::PlantParams next = plants::defaultPlantParams(preset, 0.001);
                        std::string oldDefName;
                        if (const auto* old = scene.plantParams(sel)) {
                            oldDefName          = plants::plantPresetDisplayName(old->preset);
                            next.seed           = old->seed;
                            next.growth         = old->growth;
                            next.dayOfYear      = old->dayOfYear;
                            next.density        = old->density;
                            next.twigThickness  = old->twigThickness;
                            next.creaseAngleDeg = old->creaseAngleDeg;
                        }
                        const std::string curName = scene.names()[scene.toDense(sel)];
                        const std::string newDefName = plants::plantPresetDisplayName(preset);
                        const std::string finalName = (!oldDefName.empty() && curName == oldDefName && newDefName != oldDefName)
                                                          ? newDefName
                                                          : curName;
                        scene.setPlantParamsAndNameWithUndo(sel, next, finalName);
                    } else {
                        applySameTypeAttr("Edit Plant Preset", [&](EntityId tgt) {
                            const auto* old = scene.plantParams(tgt);
                            if (!old) return false;
                            plants::PlantParams next = plants::defaultPlantParams(preset, 0.001);
                            const std::string oldDefName = plants::plantPresetDisplayName(old->preset);
                            next.seed           = old->seed;
                            next.growth         = old->growth;
                            next.dayOfYear      = old->dayOfYear;
                            next.density        = old->density;
                            next.twigThickness  = old->twigThickness;
                            next.creaseAngleDeg = old->creaseAngleDeg;
                            const std::string curName = scene.names()[scene.toDense(tgt)];
                            const std::string newDefName = plants::plantPresetDisplayName(preset);
                            if (!oldDefName.empty() && curName == oldDefName && newDefName != oldDefName) {
                                scene.setName(tgt, newDefName);
                            }
                            scene.setPlantParams(tgt, next, false);
                            return true;
                        });
                    }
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
                    const MorphMode afterM = (actClicked == kActMorphModeSolve) ? MorphMode::Solve
                                           : (actClicked == kActMorphModeModel ? MorphMode::Modelling : MorphMode::Edit);
                    switchMorphModeWithUndo(scene, sel, afterM, meshes);
                } else if (actClicked >= kActMorphSelBase && actClicked < kActMorphSelBase + kMaxMorphPoseFields) {
                    const u32 pi = actClicked - kActMorphSelBase;
                    if (auto* mt = scene.morphTag(sel); mt && pi < mt->poses.size()) {
                        if (mt->mode == MorphMode::Edit) {
                            mt->activePoseIndex = pi;
                            mt->activePoseId    = mt->poses[pi].id;
                            for (u32 k = 0; k < mt->poses.size(); ++k) mt->poses[k].weight = (k == pi) ? 100.0 : 0.0;
                            mt->editSession.suspendAutoEval = false;
                            ++mt->evalRevision;
                            scene.markCadDirty();
                        } else {
                            Guid128 g{}; AnimChannelKind ch = AnimChannelKind::CustomProperty; std::string pp, lbl;
                            if (resolveFieldAnimChannel(scene, kMorphWeightBase + pi, g, ch, pp, nullptr, &lbl)) {
                                if (const auto* tr = scene.animation().findTrack(g, ch, pp); tr && !tr->keys.empty()) {
                                    openCurveChannels({{g, ch, pp, lbl}}, input.shiftDown);
                                }
                            }
                            mt->activePoseIndex = pi;
                            mt->activePoseId    = mt->poses[pi].id;
                        }
                    }
                } else if (actClicked >= kActMorphInterpBase && actClicked < kActMorphInterpBase + kMaxMorphPoseFields) {
                    if (suppressNextEnumClick_) {
                        suppressNextEnumClick_ = false;
                    } else if (auto* mt = scene.morphTag(sel)) {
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
                } else if (actClicked >= kActMorphMoveUpBase && actClicked < kActMorphMoveUpBase + kMaxMorphPoseFields) {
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
                } else if (actClicked >= kActMorphMoveDnBase && actClicked < kActMorphMoveDnBase + kMaxMorphPoseFields) {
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
                } else if (actClicked >= kActMorphDelBase && actClicked < kActMorphDelBase + kMaxMorphPoseFields) {
                    if (auto* mt = scene.morphTag(sel)) {
                        const u32 pi = actClicked - kActMorphDelBase;
                        if (pi < mt->poses.size()) {
                            const MorphTag before = *mt;
                            const auto beforeTracks = scene.animation().tracks();
                            const std::string pName = mt->poses[pi].name;
                            const std::string tUid  = mt->uid;
                            const Guid128 g = scene.guids()[scene.toDense(sel)];
                            if (mt->removePose(pi)) {
                                scene.animation().removeMorphPoseTracks(g, tUid, pName, pi);
                                const MorphTag after = *mt;
                                const auto afterTracks = scene.animation().tracks();
                                scene.markCadDirty();
                                HistoryEntry he{}; he.label = "Delete Morph Pose";
                                HistoryCustomOp op{}; op.approxBytes = before.poses.size() * 2048u + 256u;
                                op.undoFn = [s = &scene, g, before, beforeTracks]() {
                                    if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e)) *m = before;
                                    s->animation().tracksMut() = beforeTracks;
                                    s->markCadDirty();
                                };
                                op.redoFn = [s = &scene, g, after, afterTracks]() {
                                    if (EntityId e = s->findByGuid(g); e.isValid()) if (auto* m = s->morphTag(e)) *m = after;
                                    s->animation().tracksMut() = afterTracks;
                                    s->markCadDirty();
                                };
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
                        } else {
                            const EntityId spSrc = scene.resolveSplineSource(sel);
                            if (spSrc.isValid() && scene.isAlive(spSrc)) {
                                if (const auto* sd = scene.splineData(spSrc)) {
                                    SplineNodeData nextSd = *sd;
                                    if (pt->restoreToRest(nextSd.cage)) {
                                        scene.setSplineData(spSrc, std::move(nextSd), false);
                                    } else {
                                        pt->resetFromCage(sd->cage);
                                    }
                                    scene.markCadDirty();
                                }
                            } else {
                                pt->initialized = false;
                            }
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
                            if (actClicked == kActUvBoxReset) {
                                meshes[mi].uvProjectionMatrix    = SceneStore::initialCubicProjectionForWorld(scene.computeLiveWorldTransform(scene.toDense(sel)));
                                meshes[mi].hasCustomUvProjection = false;
                            } else {
                                Mat4d proj = meshes[mi].hasCustomUvProjection
                                                 ? meshes[mi].uvProjectionMatrix
                                                 : SceneStore::initialCubicProjectionForWorld(scene.computeLiveWorldTransform(scene.toDense(sel)));
                                if (actClicked == kActUvBoxScaleDn)      proj = Mat4d::mulAffine(proj, Mat4d::scale({0.8, 0.8, 0.8}));
                                else if (actClicked == kActUvBoxScaleUp) proj = Mat4d::mulAffine(proj, Mat4d::scale({1.25, 1.25, 1.25}));
                                else if (actClicked == kActUvBoxRot45)   proj = Mat4d::mulAffine(proj, Mat4d::rotationY(3.14159265358979323846 * 0.25));
                                meshes[mi].uvProjectionMatrix    = proj;
                                meshes[mi].hasCustomUvProjection = true;
                            }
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

    // #filebar Open/Save hover menus with 180ms leave grace (exact index.html:20789-20804!)
    {
        const bool busyUi = showDoc_ || showSceneControl_ || showHelp_ || treeResizing_ || curvesResizing_ ||
                            treePainting_ || browserDragging_ || browserMarqueeActive_ || assetDragging_ ||
                            scrubFieldId_ != kNumNone || enumScrubAct_ != 0u || hslBarDragging_ >= 0 ||
                            editFieldId_ != kNumNone || textEditMode_ != TextEditMode::None || menuDragReleaseArmed_;
        const u32 hovBtn = input.mouseInside ? yoga.hoveredAction() : 0u;
        if (suppressHoverMenuBtnAct_ != 0u && hovBtn != suppressHoverMenuBtnAct_) {
            suppressHoverMenuBtnAct_ = 0u;
        }
        const bool canHoverFileMenus = !busyUi && (!menuOpen_ || menuOwner_ == "recents" || menuOwner_ == "save-formats");
        if (canHoverFileMenus && hovBtn == kActFileSaveMenu && suppressHoverMenuBtnAct_ != kActFileSaveMenu) {
            hoverMenuLeaveStartSec_ = -1.0;
            if (!menuOpen_ || menuOwner_ != "save-formats") {
                PopupMenuItem saveAsItem{"Frame scene (.hash)", EditorHostEvent::SaveHashAs};
                saveAsItem.current = true;
                openMenu(lastSaveBtnRect_.x, lastSaveBtnRect_.w, "save-formats", {
                    std::move(saveAsItem),
                    {"HTML player (.html)",    EditorHostEvent::ExportHtml},
                    {"EXE player (.exe)",      EditorHostEvent::ExportExe},
                    {"Save incremental (+1)",  EditorHostEvent::SaveIncremental},
                    {"STL mesh (.stl)",        EditorHostEvent::ExportStl},
                    {"glTF binary (.glb)",     EditorHostEvent::ExportGlb},
                    {"PLY mesh (.ply)",        EditorHostEvent::ExportPly},
                    {"VTK surface (.vtk)",     EditorHostEvent::ExportVtk},
                    {"3MF print model (.3mf)", EditorHostEvent::Export3mf},
                });
            }
        } else if (canHoverFileMenus && hovBtn == kActFileOpenMenu && !recentFiles_.empty() &&
                   suppressHoverMenuBtnAct_ != kActFileOpenMenu) {
            hoverMenuLeaveStartSec_ = -1.0;
            if (!menuOpen_ || menuOwner_ != "recents") {
                std::vector<PopupMenuItem> items;
                const u32 recN = static_cast<u32>(std::min<size_t>(recentFiles_.size(), 10u));
                items.reserve(recN);
                for (u32 ri = 0; ri < recN; ++ri) {
                    items.push_back({recentFiles_[ri].filename().string(),
                                     EditorHostEvent::None, kActMenuRecentBase + ri});
                }
                openMenu(lastOpenBtnRect_.x, lastOpenBtnRect_.w, "recents", std::move(items));
            }
        } else if (menuOpen_ && (menuOwner_ == "recents" || menuOwner_ == "save-formats")) {
            const bool overTrig = input.mouseInside &&
                ((menuOwner_ == "recents"      && insideRect(input.mouseX, input.mouseY, lastOpenBtnRect_)) ||
                 (menuOwner_ == "save-formats" && insideRect(input.mouseX, input.mouseY, lastSaveBtnRect_)));
            const bool overMenu = input.mouseInside && insideRect(input.mouseX, input.mouseY, lastMenuRect_);
            const bool heldTrig = input.leftDown &&
                ((menuOwner_ == "recents"      && menuPressOriginAct_ == kActFileOpenMenu) ||
                 (menuOwner_ == "save-formats" && menuPressOriginAct_ == kActFileSaveMenu));
            if (overTrig || overMenu || heldTrig) {
                hoverMenuLeaveStartSec_ = -1.0;
            } else {
                if (hoverMenuLeaveStartSec_ < 0.0) hoverMenuLeaveStartSec_ = nowSec;
                else if (nowSec - hoverMenuLeaveStartSec_ >= 0.180) closeContextMenu();
            }
        }
    }

    // -------------------------------------------------------------------------
    // 14. Resolve Desired Cursor for Main Window (matching HTML CSS cursors)
    // -------------------------------------------------------------------------
    {
        const u32 hovAct = yoga.hoveredAction();
        auto isNumFieldAct = [](u32 a) -> bool {
            return (a >= kActNumEditBase && a < kActNumEditBase + kMaxNumericFieldId) ||
                   (a >= kActNumScrubBase && a < kActNumScrubBase + kMaxNumericFieldId) ||
                   (a >= kActHslBarBase && a < kActHslBarBase + 3u) ||
                   a == kActLightKindCycle || a == kActStockCarPresetCyc || a == kActClnSurfDistCyc ||
                   a == kActParamHwTypeCyc || a == kActParamHwSizeCyc || a == kActParamBoltLenCyc;
        };
        if (treeResizing_ || curvesResizing_) {
            desiredCursor_ = gpu::CursorKind::SizeNS;
        } else if (scrubFieldId_ != kNumNone || pendingNumScrubField_ != kNumNone ||
                   enumScrubAct_ != 0u || hslBarDragging_ >= 0) {
            desiredCursor_ = gpu::CursorKind::SizeNESW;
        } else if (browserDragging_) {
            if (!browserDropValid_) {
                desiredCursor_ = gpu::CursorKind::No;
            } else if (browserDropRowOff_ != kInvalidU32 && browserDropZone_ == 0) {
                desiredCursor_ = gpu::CursorKind::TreeChild;
            } else {
                desiredCursor_ = gpu::CursorKind::TreeLine;
            }
        } else if (assetDragging_ || browserMatTagDragging_ || uvPanning_ || panelPanning_ || browserPanning_ || curvesDragKind_ != 0u) {
            desiredCursor_ = gpu::CursorKind::SizeAll;
        } else if (!menuOpen_ && (hoverTreeSeam || hoverTabstripBg || hoverCurvesDivider)) {
            desiredCursor_ = gpu::CursorKind::SizeNS;
        } else if (editFieldId_ != kNumNone && hovAct == kActNumEditBase + editFieldId_) {
            desiredCursor_ = gpu::CursorKind::IBeam;
        } else if (textEditMode_ != TextEditMode::None && lastTextEditRect_.z > lastTextEditRect_.x &&
                   insideRect(input.mouseX, input.mouseY, lastTextEditRect_)) {
            desiredCursor_ = gpu::CursorKind::IBeam;
        } else if (hovAct == kActParamTextEdit) {
            desiredCursor_ = gpu::CursorKind::IBeam;
        } else if (isNumFieldAct(hovAct)) {
            desiredCursor_ = gpu::CursorKind::SizeNESW;
        } else if (hovAct != 0u) {
            desiredCursor_ = gpu::CursorKind::Hand;
        } else {
            desiredCursor_ = gpu::CursorKind::Arrow;
        }
    }

    return hostEvent;
}

void EditorUi::openDropFilesMenu(f32 xPx, f32 yPx) {
    openMenu(xPx, yPx, "drop-files", {
        {"Open",  EditorHostEvent::DropOpenFiles},
        {"Merge", EditorHostEvent::DropMergeFiles},
    });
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
                                    const editor::GizmoDrawList* boundsFlashOverlay,
                                    const MultiPaneOverlays* multiPane) {
    const f32 sc = std::max(uiScale, 0.5f);
    if (quadView) {
        const f32 midX = std::round((vpRect.x + vpRect.z) * 0.5f);
        const f32 midY = std::round((vpRect.y + vpRect.w) * 0.5f);
        uiRenderer.pushRect({midX, vpRect.y, midX + 1.0f, vpRect.w}, vpRect, palette::kBgBlack);
        uiRenderer.pushRect({vpRect.x, midY, vpRect.z, midY + 1.0f}, vpRect, palette::kBgBlack);
    }
    if (multiPane && multiPane->paneCount > 0u) {
        const u32 pc = std::min<u32>(multiPane->paneCount, 4u);
        for (u32 pi = 0u; pi < pc; ++pi) {
            const Vec4f pClip = (multiPane->paneClips[pi].z > multiPane->paneClips[pi].x) ? multiPane->paneClips[pi] : vpRect;
            if (!multiPane->paneOverlays[pi].empty()) emitDrawList(uiRenderer, multiPane->paneOverlays[pi], pClip);
        }
        if (boundsFlashOverlay && !boundsFlashOverlay->empty()) emitDrawList(uiRenderer, *boundsFlashOverlay, vpRect);
        for (u32 pi = 0u; pi < pc; ++pi) {
            const Vec4f pClip = (multiPane->paneClips[pi].z > multiPane->paneClips[pi].x) ? multiPane->paneClips[pi] : vpRect;
            if (!multiPane->paneGizmos[pi].empty()) emitDrawList(uiRenderer, multiPane->paneGizmos[pi], pClip);
        }
    } else {
        const Vec4f clip = (activeClip.z > activeClip.x) ? activeClip : vpRect;
        if (!componentOverlay.empty()) emitDrawList(uiRenderer, componentOverlay, clip);
        if (boundsFlashOverlay && !boundsFlashOverlay->empty()) emitDrawList(uiRenderer, *boundsFlashOverlay, vpRect);
        if (!gizmoDrawList.empty())    emitDrawList(uiRenderer, gizmoDrawList, clip);
    }
    if (showMarqueeRect) {
        const Vec4f mr{
            std::min(marqueeRectPx.x, marqueeRectPx.z),
            std::min(marqueeRectPx.y, marqueeRectPx.w),
            std::max(marqueeRectPx.x, marqueeRectPx.z),
            std::max(marqueeRectPx.y, marqueeRectPx.w)
        };
        uiRenderer.pushRect(mr, vpRect, 0, 0.0f, packRgba8(0x63, 0x94, 0xFF, 255), 1.0f);
    }
    if (!topLeftBadge.empty()) {
        uiRenderer.pushText(topLeftBadge, vpRect.x + 8.0f * sc, vpRect.y + 8.0f * sc, vpRect,
                            FontKind::Mono, 14.0f * sc, palette::kTextDim);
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
            } else if (scrubFieldId_ >= kPosX && scrubFieldId_ <= kSclZ && scrubIsUvProj_) {
                uvProjDirty_      = true;
                uvProjRecordUndo_ = false;
                uvProjBeforeHad_  = scrubBeforeUvProjHad_;
                uvProjBeforeMat_  = scrubBeforeUvProj_;
                uvProjAfterMat_   = scrubBeforeUvProj_;
            } else if (scrubFieldId_ >= kPosX && scrubFieldId_ <= kSclZ && scrubIsCompCoord_) {
                hasPendingCompCoordDelta_ = true;
                pendingCompDelta_         = Mat4d::identity();
                pendingCompUseStretch_    = false;
                pendingCompRecordUndo_    = false;
                pendingCompIsRevert_      = true;
                pendingCompIsLive_        = false;
            } else if (scrubFieldId_ >= kPosX && scrubFieldId_ <= kSclZ && !scrubBeforeRoots_.empty()) {
                for (const auto& rs : scrubBeforeRoots_) {
                    if (!scene.isAlive(rs.id)) continue;
                    if (scrubAffectsPivot_) scene.setLocalPivot(rs.id, rs.beforePivot);
                    else                    scene.setLocalTransform(rs.id, rs.beforeLocal);
                }
            } else if (scrubFieldId_ >= kPosX && scrubFieldId_ <= kSclZ && scrubEntity_.isValid() && scene.isAlive(scrubEntity_)) {
                if (scrubAffectsPivot_) bus.dispatch("transform.setPivot", {{"entity", scrubEntity_}, {"pivot", scrubBeforePivot_}, {"recordUndo", false}});
                else                    bus.dispatch("transform.setLocal", {{"entity", scrubEntity_}, {"matrix", scrubBeforeLocal_}, {"recordUndo", false}});
            } else if (!scrubBeforeAttr_.empty()) {
                restoreAttrSnaps(scene, scrubBeforeAttr_);
            } else {
                // P1-01: Focus-loss rollback for generic numeric fields & Crease Angle
                if (scrubFieldId_ == kMeshCreaseDeg) {
                    pendingCreaseDeg_        = -1.0f;
                    pendingCreaseRecordUndo_ = false;
                    pendingCreaseBeforeDeg_  = -1.0f;
                } else {
                    applyLightOrGenField(scene, scrubFieldId_, scrubStartValue_, false);
                }
                if (scrubFieldId_ == kMeshCreaseDeg && scrubEntity_.isValid() && scene.isAlive(scrubEntity_)) {
                    const f32 restoreDeg = static_cast<f32>(std::clamp(scrubStartValue_, 0.0, 180.0));
                    if (const auto* ppCur = scene.plantParams(scrubEntity_)) {
                        plants::PlantParams ppNext = *ppCur;
                        ppNext.creaseAngleDeg = restoreDeg;
                        scene.setPlantParams(scrubEntity_, ppNext, false);
                    }
                    if (const auto* sapCur = scene.stockAssetParams(scrubEntity_)) {
                        StockAssetParams sapNext = *sapCur;
                        sapNext.creaseAngleDeg = restoreDeg;
                        scene.setStockAssetParams(scrubEntity_, sapNext, false);
                    }
                    const u32 slot = scene.toDense(scrubEntity_);
                    const u32 mi = scene.meshIndices()[slot];
                    if (mi < meshes.size()) {
                        meshes[mi].creaseAngleDeg = restoreDeg;
                        mesh_edit::recomputeCreaseNormalsPreservingUvs(meshes[mi]);
                    }
                    if (scene.kinds()[slot] == EntityKind::StockAsset) {
                        for (EntityId subId : scene.subtreeOf(scrubEntity_)) {
                            if (!scene.isAlive(subId)) continue;
                            const u32 smi = scene.meshIndices()[scene.toDense(subId)];
                            if (smi < meshes.size()) {
                                meshes[smi].creaseAngleDeg = restoreDeg;
                                mesh_edit::recomputeCreaseNormalsPreservingUvs(meshes[smi]);
                            }
                        }
                    }
                }
            }
        }
    }
    if (editFieldId_ != kNumNone && editSessionMutated_) {
        const bool isCoordEd = (editFieldId_ >= kPosX && editFieldId_ <= kSclZ);
        const bool isMatEd   = isMaterialField(editFieldId_);
        if (isCoordEd && editSessionIsUvProj_) {
            uvProjDirty_      = true;
            uvProjRecordUndo_ = false;
            uvProjBeforeHad_  = editBeforeUvProjHad_;
            uvProjBeforeMat_  = editBeforeUvProj_;
            uvProjAfterMat_   = editBeforeUvProj_;
        } else if (isCoordEd && editSessionIsCompCoord_) {
            hasPendingCompCoordDelta_ = true;
            pendingCompDelta_         = Mat4d::identity();
            pendingCompUseStretch_    = false;
            pendingCompRecordUndo_    = false;
            pendingCompIsRevert_      = true;
            pendingCompIsLive_        = false;
        } else if (isCoordEd && !editSessionBeforeRoots_.empty()) {
            for (const auto& rs : editSessionBeforeRoots_) {
                if (!scene.isAlive(rs.id)) continue;
                if (editSessionAffectsPivot_) scene.setLocalPivot(rs.id, rs.beforePivot);
                else                          scene.setLocalTransform(rs.id, rs.beforeLocal);
            }
        } else if (isMatEd && activeMaterial_ < scene.materials().size()) {
            bus.dispatch("material.update", {{"materialId", activeMaterial_}, {"material", editSessionBeforeMat_}, {"recordUndo", false}});
        } else if (!editSessionBeforeAttr_.empty()) {
            restoreAttrSnaps(scene, editSessionBeforeAttr_);
        } else if (editFieldId_ == kMeshCreaseDeg) {
            pendingCreaseDeg_        = -1.0f;
            pendingCreaseRecordUndo_ = false;
            pendingCreaseBeforeDeg_  = -1.0f;
        } else {
            applyLightOrGenField(scene, editFieldId_, editSessionOrigValue_, false);
        }
    }
    editFieldId_              = kNumNone;
    editDirty_                = false;
    editFieldMixedBlank_      = false;
    editSessionMutated_       = false;
    editSessionIsCompCoord_   = false;
    editSessionBeforeRoots_.clear();
    editSessionBeforeAttr_.clear();
    scrubFieldId_             = kNumNone;
    scrubMutated_             = false;
    scrubIsCompCoord_         = false;
    scrubAccumDip_            = 0.0;
    scrubBeforeRoots_.clear();
    scrubBeforeAttr_.clear();
    pendingNumScrubField_     = kNumNone;
    suppressNextNumEditClick_ = false;
    editSelectAll_            = false;
    if (enumScrubAct_ != 0u) {
        if (enumScrubMutated_) {
            if (!enumScrubBeforeAttr_.empty()) {
                restoreAttrSnaps(scene, enumScrubBeforeAttr_);
            } else if (enumScrubEntity_.isValid() && scene.isAlive(enumScrubEntity_)) {
                if (enumScrubAct_ == kActLightKindCycle) {
                    if (const auto* lp = scene.lightParams(enumScrubEntity_)) {
                        LightParams next = *lp;
                        next.kind = (enumScrubStartIdx_ != 0) ? LightKind::Point : LightKind::Directional;
                        scene.setLightParams(enumScrubEntity_, next, false);
                    }
                } else if (enumScrubAct_ == kActStockCarPresetCyc) {
                    static constexpr const char* kCarPresets[10] = {
                        "red", "gold", "blue", "silver", "graphite",
                        "green", "white", "violet", "beige", "black"
                    };
                    scene.applyStockCarColorPreset(enumScrubEntity_, kCarPresets[std::clamp(enumScrubStartIdx_, 0, 9)], false);
                } else if (enumScrubAct_ == kActClnSurfDistCyc) {
                    if (const auto* cp = scene.clonerParams(enumScrubEntity_)) {
                        ClonerParams next = *cp;
                        next.surfaceDistribution = static_cast<u8>(std::clamp(enumScrubStartIdx_, 0, 3));
                        scene.setClonerParams(enumScrubEntity_, next, false);
                    }
                }
            }
        }
        enumScrubAct_ = 0u;
    }
    enumScrubMutated_      = false;
    enumScrubAccumDip_     = 0.0;
    enumScrubBeforeAttr_.clear();
    suppressNextEnumClick_ = false;
    if (hslBarDragging_ >= 0) {
        if (!matAutoSplitActive_ && activeMaterial_ < scene.materials().size()) {
            bus.dispatch("material.update", {{"materialId", activeMaterial_}, {"material", hslBeforeMat_}, {"recordUndo", false}});
        }
        hslBarDragging_ = -1;
    }
    if (browserMarqueeActive_) {
        scene.setSelectionWithPrimary(browserMarqueePrevSel_, browserMarqueePrevPrimary_);
        selectedTagKind_      = browserMarqueePrevTagKind_;
        selectedTagOwner_     = browserMarqueePrevTagOwner_;
        selectedTagChipIdx_   = browserMarqueePrevTagChip_;
        browserMarqueeActive_ = false;
        browserMarqueePrevSel_.clear();
    }
    if (treePainting_) {
        for (const auto& [eid, origVal] : treePaintOriginals_) {
            if (!scene.isAlive(eid)) continue;
            if (treePaintIsEnable_) scene.setEnabled(eid, origVal);
            else                    scene.setVisible(eid, origVal);
        }
        treePainting_ = false;
        treePaintSeen_.clear();
        treePaintOriginals_.clear();
    }
    // P1-11: Focus-loss shares exact Escape rollback for Curves drag and UV drag!
    if (curvesDragKind_ != 0u) {
        if (!curvesBeforeTracks_.empty()) {
            scene.animation().tracksMut() = curvesBeforeTracks_;
            scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
            curvesBeforeTracks_.clear();
        }
        curvesDragKind_  = 0u;
        curvesDragMoved_ = false;
    }
    curvesMarqueeActive_ = false;
    curvesTrackMarquee_  = false;
    if (matMarqueeActive_) {
        selectedMaterials_ = matMarqueePrevSel_;
        activeMaterial_    = matMarqueePrevActive_;
        matMarqueeActive_  = false;
    }
    if (curvesResizing_) {
        preferredCurvesHeightDip_ = curvesResizeStartPref_;
        curvesHeightDip_          = curvesResizeStartH_;
        curvesResizing_           = false;
        curvesResizeMoved_        = false;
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
    treeResizing_          = false;
    treeResizeMoved_       = false;
    curvesResizing_        = false;
    panelPanning_          = false;
    browserPanning_        = false;
    treePainting_          = false;
    timelineDragging_      = false;
    uvPanning_             = false;
    browserDragging_       = false;
    browserDragEntity_     = EntityId::invalid();
    browserDragRoots_.clear();
    browserMatTagDragging_ = false;
    browserMatTagDragSrc_  = EntityId::invalid();
    assetDragging_         = false;
    assetDragKind_         = DragAssetKind::None;
    assetDragTexAssetIdx_  = kInvalidU32;
    camBtnPressed_         = false;
    camBtnDragged_         = false;
    closeContextMenu();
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
    (void)cullStats; (void)profiler; (void)adapterName; (void)state;
    const f32 W  = static_cast<f32>(std::max(viewW, 1u));
    const f32 H  = static_cast<f32>(std::max(viewH, 1u));
    const Vec4f fullRect{0.0f, 0.0f, W, H};

    uiRenderer.pushRect(fullRect, fullRect, packRgba8(0x18, 0x18, 0x1A, 255));
    EditorHostEvent hostEvent = EditorHostEvent::None;

    // Handle keyboard editing for detached Scene Documentation window
    if (kind == StandaloneToolKind::Doc) {
        if (editingDoc_ || input.keyPressed == 'Z' || input.keyPressed == 'Y' || input.keyPressed == VK_ESCAPE) {
            handleDocKeyInput(scene, input);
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
    root.padX      = (kind == StandaloneToolKind::UvEditor) ? 0.0f : 12.0f;
    root.padY      = (kind == StandaloneToolKind::UvEditor) ? 0.0f : 10.0f;
    root.gap       = (kind == StandaloneToolKind::UvEditor) ? 0.0f : 6.0f;
    if (kind == StandaloneToolKind::SceneControl) root.bgColor = packRgba8(0x20, 0x20, 0x20, 255);
    else if (kind == StandaloneToolKind::Help)    root.bgColor = packRgba8(0x1D, 0x1D, 0x1D, 255);
    yoga.beginBox(root);

    u32 uvCanvasNode = 0;

    if (kind == StandaloneToolKind::Doc) {
        BoxStyle dh{}; dh.dir = FlexDir::Row; dh.align = Align::Center; dh.justify = Justify::SpaceBetween;
        yoga.beginBox(dh);
        yoga.addText("Scene Documentation (Detached)", FontKind::Mono, 14.0f, palette::kTextEdit);
        BoxStyle db{}; db.dir = FlexDir::Row; db.gap = 3.0f; yoga.beginBox(db);
        yoga.addButton(editingDoc_ ? "Editing" : "Edit", kActDocEditToggle, editingDoc_, 14.0f, 5, 1.5f);
        yoga.addButton("Undo", kActDocUndo, false, 14.0f, 5, 1.5f);
        yoga.addButton("Redo", kActDocRedo, false, 14.0f, 5, 1.5f);
        yoga.endBox(); yoga.endBox();

        BoxStyle body{};
        body.dir = FlexDir::Column; body.flexGrow = 1.0f; body.padX = 8.0f; body.padY = 6.0f; body.clipChildren = true;
        body.bgColor = packRgba8(0x12, 0x12, 0x12, 255);
        body.borderColor = editingDoc_ ? palette::kMatCardSel : packRgba8(0x33, 0x33, 0x33, 255);
        body.borderWidth = 1.0f; body.radiusDip = 3.0f; body.interactive = true;
        yoga.beginBox(body, kActDocBodyClick);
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
                         FontKind::Mono, 14.0f, dtxt.empty() ? palette::kTextDim : palette::kTextEdit);
        }
        yoga.endBox();
    } else if (kind == StandaloneToolKind::UvEditor) {
        BoxStyle cv{}; cv.flexGrow = 1.0f; cv.bgColor = packRgba8(0x19, 0x1B, 0x1F, 255); cv.interactive = true;
        uvCanvasNode = yoga.beginBox(cv);
        yoga.endBox();
    } else if (kind == StandaloneToolKind::SceneControl) {
        bool hasActiveWidgets = false;
        u32 wIdx = 0;
        for (const auto& prog : scene.programs().all()) {
            if (!prog.enabled || prog.widgets.empty()) continue;
            hasActiveWidgets = true;
            yoga.addText(truncStr(prog.title, 40), FontKind::Mono, 14.0f, palette::kTabTopLine);
            for (const auto& w : prog.widgets) {
                if (wIdx >= 32u) break;
                const u32 baseAct = kActProgWidgetBase + wIdx * 3u;
                BoxStyle wr{}; wr.dir = FlexDir::Row; wr.align = Align::Center; wr.justify = Justify::SpaceBetween; wr.heightDip = 20.0f;
                yoga.beginBox(wr);
                yoga.addText(truncStr(w.label, 22), FontKind::Mono, 14.0f, palette::kTextEdit);
                if (w.kind == "slider") {
                    BoxStyle sg{}; sg.dir = FlexDir::Row; sg.align = Align::Center; sg.gap = 3.0f; yoga.beginBox(sg);
                    yoga.addButton("-", baseAct + 0u, false, 14.0f, 4, 1.0f);
                    yoga.addText(fmtCompact(w.value, 2), FontKind::Mono, 14.0f, palette::kAxisY);
                    yoga.addButton("+", baseAct + 2u, false, 14.0f, 4, 1.0f);
                    yoga.endBox();
                } else if (w.kind == "toggle") {
                    yoga.addButton(w.boolVal ? "ON" : "OFF", baseAct + 1u, w.boolVal, 14.0f, 5, 1.5f);
                } else {
                    yoga.addButton("Run", baseAct + 1u, false, 14.0f, 5, 1.5f);
                }
                yoga.endBox();
                ++wIdx;
            }
        }
        if (!hasActiveWidgets) {
            const size_t cols = static_cast<size_t>(std::max(28, static_cast<int>((W / sc - 24.0f) / 8.2f)));
            for (const auto& ln : wrapWords(
                     "Scene Control runs AI-written code that can extend any part of Frame: add interfaces, tools, custom objects and behavior. Tell your AI assistant what you want and ask it to use Scene Control.",
                     cols)) {
                yoga.addText(ln, FontKind::Mono, 14.0f, palette::kTextDim);
            }
        }
    } else {
        const size_t cols = static_cast<size_t>(std::max(30, static_cast<int>((W / sc - 24.0f) / 8.2f)));
        yoga.addText("For people", FontKind::Mono, 14.0f, palette::kTextEdit);
        for (const auto& ln : wrapWords(
                 "Unsure how to use a tool? Ask AI. Try asking your AI assistant, \"Help me model a phone stand in the Frame window I have open.\" If you've already started a model, save it and tell your AI assistant where to find it.",
                 cols)) {
            yoga.addText(ln, FontKind::Mono, 14.0f, palette::kTextDim);
        }
        BoxStyle gap{}; gap.heightDip = 8.0f; yoga.beginBox(gap); yoga.endBox();
        yoga.addText("For AI assistants", FontKind::Mono, 14.0f, palette::kTextEdit);
        for (const auto& ln : wrapWords(
                 "Start with app.describe and scene.inspect. Give each parallel task its own project file (.hash) and link parts with Instance -> File. Save to share progress. Use scene.file.wait for updates. On conflict, keep the draft and review scene.file.changes.",
                 cols)) {
            yoga.addText(ln, FontKind::Mono, 14.0f, palette::kTextDim);
        }
    }

    yoga.endBox();
    yoga.endLayoutAndEmit();
    const u32 actClicked = yoga.clickedAction();

    // Draw interactive UV canvas when detached UV window is active (ZERO text inside canvas, exact HTML parity!)
    if (kind == StandaloneToolKind::UvEditor && uvCanvasNode) {
        const Vec4f ur = yoga.nodeRectPx(uvCanvasNode);
        const f32 uw = std::max(ur.z - ur.x, 1.0f);
        const f32 uh = std::max(ur.w - ur.y, 1.0f);
        const f32 baseScale = std::min(uw, uh) * 0.86f;

        EntityId targetEnt = (uvViewerTarget_.isValid() && scene.isAlive(uvViewerTarget_))
                                 ? uvViewerTarget_
                                 : scene.selectedEntity();
        u32 meshIdx = kInvalidU32;
        u32 targetMatId = activeMaterial_;
        const SplinePatchParams* targetSp = nullptr;
        if (targetEnt.isValid() && scene.isAlive(targetEnt)) {
            const u32 sl = scene.toDense(targetEnt);
            if (scene.meshIndices()[sl] < meshes.size()) meshIdx = scene.meshIndices()[sl];
            const u32 effMat = scene.effectiveMaterialId(targetEnt);
            if (effMat < scene.materials().size()) targetMatId = effMat;
            targetSp = scene.splinePatchParams(targetEnt);
        }

        // Compute UV bounds union [0,1]^2 for HTML-parity Fit!
        auto fitUvView = [&]() {
            f32 minU = 0.0f, minV = 0.0f, maxU = 1.0f, maxV = 1.0f;
            if (meshIdx < meshes.size()) {
                for (const Vec2f& uv : meshes[meshIdx].uvs) {
                    if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) continue;
                    minU = std::min(minU, uv.x); maxU = std::max(maxU, uv.x);
                    minV = std::min(minV, uv.y); maxV = std::max(maxV, uv.y);
                }
            }
            if (targetSp && targetSp->hasPatchUV) {
                for (const auto& poly : targetSp->patchUV.byIndex) {
                    for (const Vec2f& c : poly) {
                        if (!std::isfinite(c.x) || !std::isfinite(c.y)) continue;
                        minU = std::min(minU, c.x); maxU = std::max(maxU, c.x);
                        minV = std::min(minV, c.y); maxV = std::max(maxV, c.y);
                    }
                }
                for (const auto& [k, poly] : targetSp->patchUV.byKey) {
                    for (const Vec2f& c : poly) {
                        if (!std::isfinite(c.x) || !std::isfinite(c.y)) continue;
                        minU = std::min(minU, c.x); maxU = std::max(maxU, c.x);
                        minV = std::min(minV, c.y); maxV = std::max(maxV, c.y);
                    }
                }
            }
            const f32 spanU = std::max(maxU - minU, 1e-4f);
            const f32 spanV = std::max(maxV - minV, 1e-4f);
            const f32 span  = std::max(spanU, spanV);
            uvZoom_ = std::clamp(1.0f / span, 0.05f, 128.0f);
            const f32 sNow  = baseScale * uvZoom_;
            const f32 midU  = 0.5f * (minU + maxU);
            const f32 midV  = 0.5f * (minV + maxV);
            uvPan_ = {(0.5f - midU) * sNow, (0.5f - midV) * sNow};
            uvNeedsInitialFit_ = false;
        };
        if (uvNeedsInitialFit_) fitUvView();

        // Always allow Pan / Zoom / Fit even when mesh has empty UVs!
        if (insideRect(input.mouseX, input.mouseY, ur)) {
            if (std::abs(input.wheelDelta) > 1e-4f) {
                const f32 oldZoom = uvZoom_;
                const f32 newZoom = std::clamp(uvZoom_ * (input.wheelDelta > 0 ? 1.15f : 0.87f), 0.05f, 128.0f);
                const f32 ratio   = newZoom / std::max(oldZoom, 1e-4f);
                const f32 mxRel   = input.mouseX - ((ur.x + ur.z) * 0.5f + uvPan_.x);
                const f32 myRel   = input.mouseY - ((ur.y + ur.w) * 0.5f + uvPan_.y);
                uvPan_.x -= mxRel * (ratio - 1.0f);
                uvPan_.y -= myRel * (ratio - 1.0f);
                uvZoom_ = newZoom;
            }
            if (input.leftDoubleClicked) {
                fitUvView();
            } else if (input.leftJustPressed || input.middleJustPressed || input.rightDown) {
                uvPanning_ = true;
            }
        }
        if (input.keyPressed == 'F' || input.keyPressed == 'Z' || input.keyPressed == '0') {
            fitUvView();
        }
        if (uvPanning_) {
            if (input.leftDown || input.middleDown || input.rightDown) {
                uvPan_.x += input.mouseDeltaX;
                uvPan_.y += input.mouseDeltaY;
            } else {
                uvPanning_ = false;
            }
        }

        const f32 s  = baseScale * uvZoom_;
        const f32 cx = (ur.x + ur.z) * 0.5f + uvPan_.x;
        const f32 cy = (ur.y + ur.w) * 0.5f + uvPan_.y;
        auto uvToPx = [&](f32 u, f32 v) -> Vec2f { return {cx + (u - 0.5f) * s, cy + (v - 0.5f) * s}; };

        const Vec2f p00 = uvToPx(0.0f, 0.0f), p11 = uvToPx(1.0f, 1.0f);
        const Vec4f domR{p00.x, p00.y, p11.x, p11.y};
        uiRenderer.pushCheckerRect(domR, ur, packRgba8(0x22, 0x25, 0x2B, 255), packRgba8(0x28, 0x2C, 0x34, 255), std::max(8.0f * sc, s / 16.0f));
        if (targetMatId < scene.materials().size()) {
            const u32 aIdx = scene.materials()[targetMatId].mapAssets[kMapColor];
            const u32 tSrv = (aIdx != kInvalidU32) ? matSys.textureSrvForAsset(scene, aIdx) : kInvalidU32;
            if (tSrv != kInvalidU32) uiRenderer.pushTextureRect(domR, ur, tSrv);
        }
        for (int i = 1; i < 8; ++i) {
            const f32 f = static_cast<f32>(i) / 8.0f;
            uiRenderer.pushLine(uvToPx(f, 0.0f), uvToPx(f, 1.0f), ur, 1.0f, packRgba8(255, 255, 255, 20));
            uiRenderer.pushLine(uvToPx(0.0f, f), uvToPx(1.0f, f), ur, 1.0f, packRgba8(255, 255, 255, 20));
        }
        uiRenderer.pushRect(domR, ur, 0, 0.0f, packRgba8(255, 255, 255, 72), 1.0f);

        const u32 wireCol    = packRgba8(92, 226, 214, 185);
        const u32 selWireCol = packRgba8(255, 196, 92, 245);
        const bool hasPatchCells = targetSp && targetSp->hasPatchUV &&
                                   (!targetSp->patchUV.byIndex.empty() || !targetSp->patchUV.byKey.empty());
        if (hasPatchCells) {
            auto drawPatchLoop = [&](const std::vector<Vec2f>& poly, bool isCellSel) {
                if (poly.size() < 2u) return;
                const u32 col = isCellSel ? selWireCol : wireCol;
                const f32 lw  = isCellSel ? 1.5f : 1.0f;
                const u32 n   = static_cast<u32>(poly.size());
                for (u32 k = 0; k < n; ++k) {
                    const Vec2f& a = poly[k];
                    const Vec2f& b = poly[(k + 1u) % n];
                    if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(b.x) || !std::isfinite(b.y)) continue;
                    uiRenderer.pushLine(uvToPx(a.x, a.y), uvToPx(b.x, b.y), ur, lw, col);
                }
            };
            if (!targetSp->patchUV.byIndex.empty()) {
                for (u32 ci = 0; ci < static_cast<u32>(targetSp->patchUV.byIndex.size()); ++ci) {
                    const bool isCellSel = state.selectedPatchCells &&
                        std::find(state.selectedPatchCells->begin(), state.selectedPatchCells->end(), ci) !=
                            state.selectedPatchCells->end();
                    drawPatchLoop(targetSp->patchUV.byIndex[ci], isCellSel);
                }
            } else {
                u32 ci = 0u;
                for (const auto& [k, poly] : targetSp->patchUV.byKey) {
                    const bool isCellSel = state.selectedPatchCells &&
                        std::find(state.selectedPatchCells->begin(), state.selectedPatchCells->end(), ci) !=
                            state.selectedPatchCells->end();
                    drawPatchLoop(poly, isCellSel);
                    ++ci;
                }
            }
        } else if (meshIdx < meshes.size()) {
            const CanonicalMesh& cm = meshes[meshIdx];
            if (!cm.uvs.empty() && cm.indices.size() >= 3) {
                const size_t triCount = cm.indices.size() / 3;
                const size_t stride   = std::max<size_t>(1u, triCount / 65536u);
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
            }
        }
        desiredStandaloneCursor_ = uvPanning_ ? gpu::CursorKind::SizeAll : gpu::CursorKind::Hand;
    } else {
        const u32 stHov = yoga.hoveredAction();
        desiredStandaloneCursor_ = (kind == StandaloneToolKind::Doc && editingDoc_) ? gpu::CursorKind::IBeam
                                 : (stHov != 0u) ? gpu::CursorKind::Hand
                                 : gpu::CursorKind::Arrow;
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
        } else if (actClicked == kActDocBodyClick) {
            editingDoc_ = true;
            docCaret_   = scene.documentation().text().size();
            scene.documentation().sealUndoBarrier();
        } else if (actClicked == kActDocEditToggle) {
            editingDoc_ = !editingDoc_;
            if (editingDoc_) docCaret_ = scene.documentation().text().size();
            scene.documentation().sealUndoBarrier();
        } else if (actClicked == kActDocUndo) {
            scene.documentation().undo();
            docCaret_ = std::min(docCaret_, scene.documentation().text().size());
        } else if (actClicked == kActDocRedo) {
            scene.documentation().redo();
            docCaret_ = std::min(docCaret_, scene.documentation().text().size());
        }
    }

    if (kind != StandaloneToolKind::UvEditor) {
        const u32 hovAct = yoga.hoveredAction();
        if (kind == StandaloneToolKind::Doc && editingDoc_) {
            desiredStandaloneCursor_ = gpu::CursorKind::IBeam;
        } else if (hovAct != 0u) {
            desiredStandaloneCursor_ = gpu::CursorKind::Hand;
        } else {
            desiredStandaloneCursor_ = gpu::CursorKind::Arrow;
        }
    }

    return hostEvent;
}

bool EditorUi::deleteSelectedTag(SceneStore& scene, EditorHostEvent* outHostEvent) {
    if (selectedTagKind_ == SelectedTagKind::None || !selectedTagOwner_.isValid() || !scene.isAlive(selectedTagOwner_)) {
        return false;
    }
    const EntityId owner = selectedTagOwner_;
    const Guid128 ownerGuid = scene.guids()[scene.toDense(owner)];
    // P1-02: Route UI tag deletion through unified chronological Undo/Redo!
    switch (selectedTagKind_) {
    case SelectedTagKind::Material: {
        const u32 chipIdx = selectedTagChipIdx_;
        const bool ok = scene.removeEntityMaterialTagWithUndo(owner, chipIdx);
        selectedTagKind_    = SelectedTagKind::None;
        selectedTagOwner_   = EntityId::invalid();
        selectedTagChipIdx_ = 0u;
        return ok;
    }
    case SelectedTagKind::Uv: {
        pendingUvClearEntity_ = owner;
        selectedTagKind_      = SelectedTagKind::None;
        selectedTagOwner_     = EntityId::invalid();
        selectedTagChipIdx_   = 0u;
        if (outHostEvent) *outHostEvent = EditorHostEvent::ClearEntityUvTag;
        return true;
    }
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
