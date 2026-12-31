#pragma once

#include "ui/editor_ui.hpp"
#include "scene/curves_dependency.hpp"
#include "editor/plugin_host.hpp"

#include "editor/selection_tools.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace frame::ui::ui_detail {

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
constexpr u32 kActCamBtn          = 472u;
constexpr u32 kActToggleUv        = 473u;

// Attribute toggles / cycles
constexpr u32 kActSymToggleX      = 480u;
constexpr u32 kActSymToggleY      = 481u;
constexpr u32 kActSymToggleZ      = 482u;
constexpr u32 kActClnModeRadial   = 484u;
constexpr u32 kActClnModeMatrix   = 485u;
constexpr u32 kActClnModeObject   = 486u;
constexpr u32 kActClnUniformTog   = 487u;
constexpr u32 kActClnPickTarget   = 488u;
constexpr u32 kActLightKindCycle  = 489u;
constexpr u32 kActCamRendererPT   = 491u;
constexpr u32 kActCamRendererVP   = 492u;
constexpr u32 kActCamRealtimeTog  = 493u;
constexpr u32 kActCamNavRtTog     = 494u;
constexpr u32 kActCamEnvOff       = 495u;
constexpr u32 kActCamEnvDefault   = 496u;
constexpr u32 kActCamEnvImage     = 497u;
constexpr u32 kActSplineModeCad   = 499u;
constexpr u32 kActSplineModeOrg   = 500u;
constexpr u32 kActSplineLodTog    = 501u;
constexpr u32 kActExtCapStart     = 502u;
constexpr u32 kActExtCapEnd       = 503u;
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
constexpr u32 kActPulleyProfBase  = 540u;   // 540..544 -> GT2/GT3/GT5/H3M/H5M
constexpr u32 kActPlantPresetBase = 550u;   // 550..565 -> 16 presets
constexpr u32 kActPaneOpenBase      = 570u;   // 570..573 -> viewport pane 0..3 open detached window
constexpr u32 kActExtStartFlat      = 574u;
constexpr u32 kActExtEndFlat        = 575u;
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
constexpr u32 kActClnSurfDistCyc    = 596u;
constexpr u32 kActSwpMoveParallel   = 597u;
constexpr u32 kActSwpMoveTangent    = 598u;
constexpr u32 kActSymMorphTog       = 599u;
constexpr u32 kActMenu                = 600u;
constexpr u32 kActMenuAddPhys     = 702u;
constexpr u32 kActMenuRemCurv     = 703u;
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
constexpr u32 kActWidgetDecrease       = 830u;
constexpr u32 kActWidgetActivate       = 831u;
constexpr u32 kActWidgetIncrease       = 832u;
constexpr u32 kActMenuRecent           = 930u;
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
constexpr u32 kActParamHwTypeLab       = 973u;
constexpr u32 kActParamHwSizeLab       = 974u;
constexpr u32 kActParamBoltLenLab      = 975u;
constexpr u32 kActStockCarPresetLab    = 976u;

constexpr u32 kActHslBarBase        = 1400u;  // 1400..1402 -> H, S, L bars
constexpr u32 kActPluginToggle        = 1700u;
constexpr u32 kActMatCard             = 2000u;
constexpr u32 kActTexCard             = 5000u;
constexpr u32 kActMatCardRename       = 6000u;
constexpr u32 kActNumEdit             = 10000u;
constexpr u32 kActNumScrub            = 12000u;
constexpr u32 kActMorphSel            = 14000u;

constexpr u32 kActRowSelect           = 100000u;
constexpr u32 kActRowShow             = 200000u;
constexpr u32 kActRowFold             = 300000u;
constexpr u32 kActRowEnable           = 400000u;
constexpr u32 kActRowTagMat           = 500000u;
constexpr u32 kActRowTagUv            = 600000u;
constexpr u32 kActRowTagMorph         = 700000u;
constexpr u32 kActRowTagCurv          = 800000u;
constexpr u32 kActRowTagPhys          = 900000u;
constexpr u32 kActRowTagQuadPatch     = 1000000u;

// Compact HTML-style numeric formatting (matches index.html compactNumberText!)
std::string fmtCompact(f64 v, int maxDecimals = 4);
std::string fmtExact(f64 v);

std::string fmtCount(u32 v);

std::string truncStr(const std::string& s, size_t maxChars);

bool insideRect(f32 x, f32 y, Vec4f r);

std::vector<std::string> wrapWords(const std::string& text, size_t maxCols);

bool canEntityDisable(EntityKind k);

bool isSurfaceOff(render::ShadingMode m);

bool isLinesOff(render::ShadingMode m);

bool isLinesWire(render::ShadingMode m);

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



size_t utf8PrevChar(const std::string& s, size_t pos);

size_t utf8NextChar(const std::string& s, size_t pos);

std::string withCaretMarker(const std::string& s, size_t caret);

editor::NumericScrubSpec toNumericScrubSpec(const EditorUi::NumericFieldSpec& spec);

f64 niceGridStep(f64 span, f64 targetDivs);

u32 curveTrackColor(const AnimationTrack& tr, size_t idx);

std::string curveTrackShortLabel(const SceneStore& scene, const AnimationTrack& tr);

std::vector<f64> collectCurvesSampleFrames(const std::vector<const AnimationTrack*>& trks, f64 fStart, f64 fEnd);

Vec3f curvesHeightColor5Stop(f32 t);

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
                               f64* outWorldMaxAbs = nullptr);

bool buildSelectionCoordContext(const SceneStore& scene,
                                editor::CoordSpace space,
                                std::span<const CanonicalMesh> meshes,
                                const mesh_edit::ComponentSelection* compSel,
                                SelectionCoordContext& out);

// Computes true oriented (Object) or world-aligned (World) bounding box size in scene meters for selected entity/components
bool measureSelectedTrueSizeMeters(const SceneStore& scene,
                                   EntityId /*sel*/,
                                   editor::CoordSpace space,
                                   std::span<const CanonicalMesh> meshes,
                                   const mesh_edit::ComponentSelection* compSel,
                                   Vec3d& outSizeMeters,
                                   f64* outRestMaxAbs = nullptr,
                                   f64* outWorldMaxAbs = nullptr);


} // namespace frame::ui::ui_detail
