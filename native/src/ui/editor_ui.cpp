#include "ui/editor_ui.hpp"

#include "editor/selection_tools.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace frame::ui {

namespace {

// Action ID spaces (strictly non-overlapping ranges)
constexpr u32 kActBaseHost        = 100u; // 100..299 -> EditorHostEvent
constexpr u32 kActToggleBrowser   = 300u;
constexpr u32 kActToggleInspect   = 301u;
constexpr u32 kActBrowserJumpSel  = 302u;
constexpr u32 kActCycleUnits      = 303u;
constexpr u32 kActMatAdd          = 304u;
constexpr u32 kActMatAssign       = 305u;
constexpr u32 kActMatPrev         = 306u;
constexpr u32 kActMatNext         = 307u;
constexpr u32 kActSymToggleX      = 308u;
constexpr u32 kActSymToggleY      = 309u;
constexpr u32 kActSymToggleZ      = 310u;
constexpr u32 kActSymKeepToggle   = 311u;
constexpr u32 kActClnModeCycle    = 312u;
constexpr u32 kActClnCountDec     = 313u;
constexpr u32 kActClnCountInc     = 314u;
constexpr u32 kActClnRandToggle   = 315u;
constexpr u32 kActLightKindCycle  = 316u;
constexpr u32 kActToggleTimeline  = 317u;
constexpr u32 kActToggleCurves    = 318u;
constexpr u32 kActToggleUvViewer  = 319u;
constexpr u32 kActToggleDoc       = 320u;
constexpr u32 kActDocEditToggle   = 321u;
constexpr u32 kActDocUndo         = 322u;
constexpr u32 kActDocRedo         = 323u;
constexpr u32 kActSplinePatchTog  = 324u;
constexpr u32 kActSplineModeTog   = 325u;
constexpr u32 kActSplineLodTog    = 326u;
constexpr u32 kActSplineSubDec    = 327u;
constexpr u32 kActSplineSubInc    = 328u;
constexpr u32 kActPhysicsToggle   = 329u;
constexpr u32 kActPhysicsReset    = 330u;
constexpr u32 kActExtCapsToggle   = 331u;
constexpr u32 kActLatAxisCycle    = 332u;
constexpr u32 kActLatSegsDec      = 333u;
constexpr u32 kActLatSegsInc      = 334u;
constexpr u32 kActBoolOpCycle     = 335u;
constexpr u32 kActUniteResDec     = 336u;
constexpr u32 kActUniteResInc     = 337u;
constexpr u32 kActUniteFastTog    = 338u;
constexpr u32 kActPlantPresetNext = 339u;
constexpr u32 kActPlantSeedDec    = 340u;
constexpr u32 kActPlantSeedInc    = 341u;
constexpr u32 kActCurvRetopoTog      = 342u;
constexpr u32 kActCurvModeTog        = 343u;
constexpr u32 kActParamHwSizeCyc     = 344u;
constexpr u32 kActToggleCreateDrawer = 345u;
constexpr u32 kActToggleMatAdv       = 346u;
constexpr u32 kActMatDup             = 347u;
constexpr u32 kActMatDel             = 348u;
constexpr u32 kActMatRename          = 349u;
constexpr u32 kActMatClearMap        = 350u;
constexpr u32 kActMatAlphaMode       = 351u;
constexpr u32 kActMatNormalY         = 352u;
constexpr u32 kActMatChOpac          = 353u;
constexpr u32 kActMatChRough         = 354u;
constexpr u32 kActMatChMetal         = 355u;
constexpr u32 kActMatChAo            = 356u;
constexpr u32 kActLightHelperTog     = 357u;
constexpr u32 kActCamRendererTog     = 358u;
constexpr u32 kActCamRealtimeTog     = 359u;
constexpr u32 kActCamNavRtTog        = 360u;
constexpr u32 kActClnSetSurfaceTgt   = 361u;
constexpr u32 kActParamHwTypeCyc     = 362u;
constexpr u32 kActParamPulleyCyc     = 363u;
constexpr u32 kActParamTextEdit      = 364u;
constexpr u32 kActBrowserSearchEdit  = 365u;
constexpr u32 kActBrowserSearchClear = 366u;
constexpr u32 kActBrowserRename      = 367u;
constexpr u32 kActUvFit              = 368u;
constexpr u32 kActUvPack             = 369u;
constexpr u32 kActUvRot90            = 370u;
constexpr u32 kActUvFlipU            = 371u;
constexpr u32 kActUvFlipV            = 372u;
constexpr u32 kActUvScaleDn          = 373u;
constexpr u32 kActUvScaleUp          = 374u;
constexpr u32 kActMatSlotBase        = 380u; // 380..387 -> activeMapSlot_ 0..7

constexpr u32 kActNumEditBase    = 500u;     // 500 + NumericFieldId
constexpr u32 kActNumScrubBase   = 600u;     // 600 + NumericFieldId
constexpr u32 kActMatCardBase    = 1000u;    // 1000 + materialIndex
constexpr u32 kActRowSelectBase  = 100000u;  // 100000 + visibleRowOffset
constexpr u32 kActRowEyeBase     = 200000u;  // 200000 + visibleRowOffset
constexpr u32 kActRowExpandBase  = 300000u;  // 300000 + visibleRowOffset
constexpr u32 kActRowEnableBase  = 400000u;  // 400000 + visibleRowOffset

std::string fmtNum(u32 v) {
    std::string s = std::to_string(v);
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (i > 0 && ((s.size() - i) % 3 == 0)) out.push_back(' ');
        out.push_back(s[i]);
    }
    return out;
}

std::string fmtF(f64 v, const char* fmt = "%.2f") {
    if (std::abs(v) < 1e-6) v = 0.0;
    char buf[64];
    std::snprintf(buf, sizeof(buf), fmt, v);
    return buf;
}

std::string truncateLabel(const std::string& s, size_t maxChars) {
    if (s.size() <= maxChars) return s;
    if (maxChars <= 2) return s.substr(0, maxChars);
    return s.substr(0, maxChars - 2) + "..";
}

bool insideRect(f32 x, f32 y, Vec4f r) {
    return x >= r.x && x <= r.z && y >= r.y && y <= r.w;
}

u32 badgeColorForKind(EntityKind k) {
    // Shared Frame family accent palette for Objects Browser kinds
    switch (k) {
    case EntityKind::Group:       return packRgba8(168, 178, 198, 255);
    case EntityKind::Mesh:        return packRgba8(102, 194, 248, 255);
    case EntityKind::Instance:    return packRgba8(122, 224, 176, 255);
    case EntityKind::Symmetry:    return packRgba8(188, 146, 250, 255);
    case EntityKind::Cloner:      return packRgba8(116, 212, 232, 255);
    case EntityKind::Light:       return packRgba8(252, 214, 102, 255);
    case EntityKind::Camera:      return packRgba8(240, 146, 122, 255);
    case EntityKind::Spline:      return packRgba8(84, 224, 248, 255);
    case EntityKind::Extrude:     return packRgba8(92, 206, 244, 255);
    case EntityKind::Lathe:       return packRgba8(96, 222, 210, 255);
    case EntityKind::Sweep:       return packRgba8(108, 194, 248, 255);
    case EntityKind::Boolean:     return packRgba8(152, 186, 252, 255);
    case EntityKind::SplinePatch: return packRgba8(84, 214, 246, 255);
    case EntityKind::Target:      return packRgba8(244, 176, 108, 255);
    case EntityKind::Unite:       return packRgba8(138, 196, 252, 255);
    case EntityKind::ParamSolid:  return packRgba8(112, 196, 246, 255);
    case EntityKind::ParamSpline: return packRgba8(92, 228, 244, 255);
    case EntityKind::Plant:       return packRgba8(102, 216, 134, 255);
    case EntityKind::StockAsset:  return packRgba8(226, 166, 118, 255);
    }
    return packRgba8(160, 175, 195, 255);
}

const char* surfaceModeLabel(render::ShadingMode m) {
    if (render::isRenderShadingMode(m)) return "S:Rnd";
    if (m == render::ShadingMode::Wireframe || m == render::ShadingMode::IsoparmsOnly || m == render::ShadingMode::Off) return "S:Off";
    return "S:Sol";
}

const char* linesModeLabel(render::ShadingMode m) {
    if (m == render::ShadingMode::SolidIsoparms || m == render::ShadingMode::IsoparmsOnly || m == render::ShadingMode::RenderIsoparms) return "L:Iso";
    if (m == render::ShadingMode::SolidWire || m == render::ShadingMode::Wireframe || m == render::ShadingMode::RenderWire) return "L:Wir";
    return "L:Off";
}

} // namespace

void EditorUi::resetForNewScene() {
    browserScrollRows_ = 0.0;
    activeMaterial_    = 0;
    activeMapSlot_     = 0;
    matShelfOffset_    = 0;
    editFieldId_       = kNumNone;
    scrubFieldId_      = kNumNone;
    textEditMode_      = TextEditMode::None;
    textEditEntity_    = EntityId::invalid();
    textEditBuffer_.clear();
    browserFilter_.clear();
    browserDragging_   = false;
    browserDragEntity_ = EntityId::invalid();
    scrollbarDragging_ = false;
    timelineDragging_  = false;
    uvPan_             = {0.0f, 0.0f};
    uvZoom_            = 1.0f;
    uvSelectedIsland_  = kInvalidU32;
    uvSelectedMeshIdx_ = kInvalidU32;
    uvPanning_         = false;
    uvDraggingIsland_  = false;
    hasUvBeforeSnapshot_ = false;
    collapsedEntityRaw_.clear();
    treeRows_.clear();
    treeDirty_ = true;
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
    displayUnit_ = static_cast<DisplayUnit>((static_cast<u32>(displayUnit_) + 1u) % 3u);
}

void EditorUi::ensureTreeCache(const SceneStore& scene) {
    const u32 n = scene.count();
    // Ultra-fast O(1) flat bypass for 500k stress scenes when no filter is active
    if (n > 50000u && browserFilter_.empty()) {
        flatFastPath_  = true;
        treeDirty_     = false;
        cachedTreeRev_ = scene.structureRevision();
        return;
    }

    if (!flatFastPath_ && !treeDirty_ && cachedTreeRev_ == scene.structureRevision()) return;

    flatFastPath_  = false;
    treeDirty_     = false;
    cachedTreeRev_ = scene.structureRevision();
    treeRows_.clear();
    if (n == 0) return;

    if (!browserFilter_.empty()) {
        std::string needle = browserFilter_;
        for (char& c : needle) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const auto& names = scene.names();
        const auto& kinds = scene.kinds();
        const u32 lim = std::min<u32>(n, 50000u);
        for (u32 i = 0; i < lim; ++i) {
            std::string hay = names[i];
            for (char& c : hay) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            std::string badge = entityKindBadge(kinds[i]);
            for (char& c : badge) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (hay.find(needle) != std::string::npos || badge.find(needle) != std::string::npos) {
                treeRows_.push_back(BrowserRow{i, 0u, false, true});
            }
        }
        return;
    }

    const auto& parents = scene.parentSlots();
    const auto& eids    = scene.entityIds();

    std::vector<std::vector<u32>> children(n);
    std::vector<u32> roots;
    roots.reserve(n / 2 + 1);
    for (u32 i = 0; i < n; ++i) {
        if (parents[i] != kInvalidU32 && parents[i] < n) {
            children[parents[i]].push_back(i);
        } else {
            roots.push_back(i);
        }
    }

    treeRows_.reserve(n);
    auto dfs = [&](auto& self, u32 slot, u16 indent) -> void {
        const bool hasKids = !children[slot].empty();
        const bool expanded = !hasKids || !collapsedEntityRaw_.contains(eids[slot].raw);
        treeRows_.push_back(BrowserRow{slot, indent, hasKids, expanded});
        if (hasKids && expanded && indent < 32) {
            for (u32 c : children[slot]) self(self, c, static_cast<u16>(indent + 1u));
        }
    };
    for (u32 r : roots) dfs(dfs, r, 0u);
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

void EditorUi::readSelectedCoords(const SceneStore& scene,
                                  editor::CoordSpace space,
                                  bool pivotEdit,
                                  Vec3d& outPos,
                                  Vec3d& outRotDeg,
                                  Vec3d& outScale) const {
    outPos    = {0.0, 0.0, 0.0};
    outRotDeg = {0.0, 0.0, 0.0};
    outScale  = {1.0, 1.0, 1.0};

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

    outPos    = frame.translationVec() * displayUnitScale(displayUnit_);
    outRotDeg = Mat4d::extractEulerXYZ(frame) * (180.0 / kPiD);
    outScale  = frame.columnLengths();
}

void EditorUi::applyCoordField(SceneStore& scene,
                               editor::CommandBus& bus,
                               editor::CoordSpace space,
                               bool pivotEdit,
                               u32 fieldId,
                               f64 newValue,
                               bool recordUndo) {
    const EntityId sel = scene.selectedEntity();
    if (!sel.isValid() || !scene.isAlive(sel)) return;
    const u32 slot = scene.toDense(sel);

    Vec3d posDisp{}, rotDeg{}, scl{};
    readSelectedCoords(scene, space, pivotEdit, posDisp, rotDeg, scl);

    switch (fieldId) {
    case kPosX: posDisp.x = newValue; break;
    case kPosY: posDisp.y = newValue; break;
    case kPosZ: posDisp.z = newValue; break;
    case kRotX: rotDeg.x  = newValue; break;
    case kRotY: rotDeg.y  = newValue; break;
    case kRotZ: rotDeg.z  = newValue; break;
    case kSclX: scl.x     = std::max(newValue, 1e-4); break;
    case kSclY: scl.y     = std::max(newValue, 1e-4); break;
    case kSclZ: scl.z     = std::max(newValue, 1e-4); break;
    default: return;
    }

    const Vec3d posMeters = posDisp * (1.0 / displayUnitScale(displayUnit_));
    const Vec3d rotRad    = rotDeg * (kPiD / 180.0);
    const Mat4d targetFrame = Mat4d::trs(posMeters, rotRad, pivotEdit ? Vec3d{1.0, 1.0, 1.0} : scl);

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
    // Frame immutable Default material contract: editing "Default" auto-clones a new material!
    if (activeMaterial_ == 0 && scene.materials()[0].name == "Default") {
        MaterialRecord cloned = scene.materials()[0];
        cloned.uid  = Guid128{};
        cloned.name = "Mat " + std::to_string(scene.materials().size() + 1u);
        activeMaterial_ = scene.addMaterialWithUndo(std::move(cloned));
        if (scene.selectedCount() > 0) {
            bus.dispatch("material.assign", {{"materialId", activeMaterial_}});
        }
    }
    MaterialRecord m = scene.materials()[activeMaterial_];
    switch (fieldId) {
    case kMatHue:      m.h           = std::fmod(std::fmod(newValue, 360.0) + 360.0, 360.0); break;
    case kMatSat:      m.s           = std::clamp(newValue, 0.0, 100.0); break;
    case kMatLit:      m.l           = std::clamp(newValue, 0.0, 100.0); break;
    case kMatEmm:      m.emm         = std::clamp(newValue, 0.0, 10000.0); break;
    case kMatRough:    m.rough       = std::clamp(newValue, 0.0, 100.0); break;
    case kMatMetal:    m.metal       = std::clamp(newValue, 0.0, 100.0); break;
    case kMatOpac:     m.opac        = std::clamp(newValue, 0.0, 100.0); break;
    case kMatBump:     m.bump        = std::clamp(newValue, 0.0, 500.0); break;
    case kMatIor:      m.ior         = std::clamp(newValue, 1.0, 4.0); break;
    case kMatSss:      m.sss         = std::clamp(newValue, 0.0, 100.0); break;
    case kMatSssRad:   m.sssRadius   = std::clamp(newValue, 0.01, 50.0); break;
    case kMatAoStr:    m.aoStrength  = std::clamp(newValue, 0.0, 100.0); break;
    case kMatAlphaCut: m.alphaCutoff = std::clamp(newValue, 0.0, 100.0); break;
    case kMatHtBump:   m.heightBump  = std::clamp(newValue, 0.0, 500.0); break;
    default: return;
    }
    bus.dispatch("material.update", {{"materialId", activeMaterial_}, {"material", m}, {"recordUndo", recordUndo}});
}

EditorHostEvent EditorUi::applyLightOrGenField(SceneStore& scene, u32 fieldId, f64 newValue, bool recordUndo) {
    if (fieldId == kMeshCreaseDeg) {
        pendingCreaseDeg_ = static_cast<f32>(std::clamp(newValue, 0.0, 180.0));
        return EditorHostEvent::ApplyMeshCreaseAngle;
    }
    if (fieldId == kSoftSelRadius) {
        pendingSoftSelRadius_ = static_cast<f32>(std::clamp(newValue / displayUnitScale(displayUnit_), 0.01, 500.0));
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
            else if (fieldId == kLightRad)  next.radius    = static_cast<f32>(std::clamp(newValue, 0.01, 20.0));
            else if (fieldId == kLightColR) next.color.x   = static_cast<f32>(std::clamp(newValue, 0.0, 4.0));
            else if (fieldId == kLightColG) next.color.y   = static_cast<f32>(std::clamp(newValue, 0.0, 4.0));
            else if (fieldId == kLightColB) next.color.z   = static_cast<f32>(std::clamp(newValue, 0.0, 4.0));
            scene.setLightParams(sel, next, recordUndo);
        }
    } else if (fieldId >= kClnSpace && fieldId <= kClnSeed) {
        if (const ClonerParams* cp = scene.clonerParams(sel)) {
            ClonerParams next = *cp;
            if (fieldId == kClnSpace) {
                const f64 v = std::clamp(newValue * invSc, 0.01, 500.0);
                if (next.mode == ClonerMode::Radial) next.radius = v;
                else                                 next.spacing.x = v;
            } else if (fieldId == kClnSpaceY) {
                next.spacing.y = std::clamp(newValue * invSc, 0.01, 500.0);
            } else if (fieldId == kClnSpaceZ) {
                next.spacing.z = std::clamp(newValue * invSc, 0.01, 500.0);
            } else if (fieldId == kClnCountY) {
                next.countY = static_cast<u32>(std::clamp(std::lround(newValue), 1l, 64l));
            } else if (fieldId == kClnCountZ) {
                next.countZ = static_cast<u32>(std::clamp(std::lround(newValue), 1l, 128l));
            } else if (fieldId == kClnRandPos) {
                const f64 v = std::clamp(newValue * invSc, 0.0, 500.0);
                next.randomPos = {v, v * 0.25, v};
            } else if (fieldId == kClnRandAng) {
                const f64 v = std::clamp(newValue, 0.0, 360.0);
                next.randomAngleDeg = {0.0, v, 0.0};
            } else if (fieldId == kClnRandScl) {
                const f64 v = std::clamp(newValue, 0.0, 95.0);
                next.randomScale = {v, v, v};
            } else if (fieldId == kClnSeed) {
                next.seed = static_cast<u32>(std::clamp(std::lround(newValue), 1l, 999999l));
            }
            scene.setClonerParams(sel, next, recordUndo);
        }
    } else if (fieldId == kExtDepth || fieldId == kExtBevel) {
        if (const cad::ExtrudeParams* ep = scene.extrudeParams(sel)) {
            cad::ExtrudeParams next = *ep;
            const f64 v = newValue * invSc;
            if (fieldId == kExtDepth) next.depth = std::clamp(v, -500.0, 500.0);
            else                      next.bevelSize = std::clamp(v, 0.0, 100.0);
            scene.setExtrudeParams(sel, next, recordUndo);
        }
    } else if (fieldId == kLatAngle) {
        if (const cad::LatheParams* lp = scene.latheParams(sel)) {
            cad::LatheParams next = *lp;
            next.angleDeg = std::clamp(newValue, 5.0, 360.0);
            scene.setLatheParams(sel, next, recordUndo);
        }
    } else if (fieldId == kSwpTwist || fieldId == kSwpScale) {
        if (const cad::SweepParams* sp = scene.sweepParams(sel)) {
            cad::SweepParams next = *sp;
            if (fieldId == kSwpTwist) next.twistDeg = std::clamp(newValue, -3600.0, 3600.0);
            else                      next.scaleEnd = std::clamp(newValue, 0.05, 10.0);
            scene.setSweepParams(sel, next, recordUndo);
        }
    } else if (fieldId == kUniteSmooth) {
        if (const cad::UniteParams* up = scene.uniteParams(sel)) {
            cad::UniteParams next = *up;
            next.smoothing = std::clamp(newValue * invSc, 0.0, 20.0);
            scene.setUniteParams(sel, next, recordUndo);
        }
    } else if (fieldId == kPlantGrowth || fieldId == kPlantDensity) {
        if (const plants::PlantParams* pp = scene.plantParams(sel)) {
            plants::PlantParams next = *pp;
            if (fieldId == kPlantGrowth) next.growth  = std::clamp(newValue, 0.0, 100.0);
            else                         next.density = std::clamp(newValue, 0.0, 100.0);
            scene.setPlantParams(sel, next, recordUndo);
        }
    } else if (fieldId == kMorphWeight) {
        if (auto* mt = scene.morphTag(sel); mt && !mt->poses.empty()) {
            mt->setPoseWeight(0u, std::clamp(newValue, -100.0, 200.0));
            scene.markCadDirty();
        }
    } else if (fieldId == kCurvAngle) {
        if (auto* ct = scene.curvatureTag(sel)) {
            ct->angleDeg = std::clamp(newValue, 1.0, 60.0);
            scene.markCadDirty();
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
    } else if (fieldId == kParamDim1 || fieldId == kParamDim2 || fieldId == kParamDim3) {
        const f64 v = std::max(newValue * invSc, 1e-4);
        if (const auto* pd = scene.paramSolidDesc(sel)) {
            parametric::ParamSolidDesc next = *pd;
            if (next.shape == SplineShapeType::Cube) {
                if (fieldId == kParamDim1) next.sizeX = v;
                else if (fieldId == kParamDim2) next.sizeY = v;
                else next.sizeZ = v;
            } else if (next.shape == SplineShapeType::Tube) {
                if (fieldId == kParamDim1) next.outerDiameter = v;
                else if (fieldId == kParamDim2) next.height = v;
                else next.innerDiameter = std::min(v, next.outerDiameter * 0.95);
            } else if (next.shape == SplineShapeType::Capsule) {
                if (fieldId == kParamDim1) next.diameter = v;
                else next.totalHeight = std::max(v, next.diameter + 1e-4);
            } else if (next.shape == SplineShapeType::Bolt) {
                next.boltLength = v;
            } else {
                if (fieldId == kParamDim1) next.diameter = v; else next.height = v;
            }
            scene.setParamSolidDesc(sel, next, recordUndo);
        } else if (const auto* ps = scene.paramSplineDesc(sel)) {
            parametric::ParamSplineDesc next = *ps;
            if (next.shape == SplineShapeType::Gear || next.shape == SplineShapeType::Pulley) {
                if (fieldId == kParamDim1) next.teeth = static_cast<u32>(std::clamp(std::lround(newValue), 6l, 128l));
                else if (fieldId == kParamDim2) next.moduleMm = std::clamp(newValue, 0.2, 50.0);
                else next.boreDiameter = std::max(newValue * invSc, 0.0);
            } else if (next.shape == SplineShapeType::Helix) {
                if (fieldId == kParamDim1) next.turns = std::clamp(newValue, 0.25, 64.0);
                else if (fieldId == kParamDim2) next.pitch = v;
                else { next.startDiameter = v; next.endDiameter = v; }
            } else if (next.shape == SplineShapeType::Polyhedron) {
                if (fieldId == kParamDim1) next.diameter = v;
                else next.faces = static_cast<u32>(std::clamp(std::lround(newValue), 3l, 64l));
            } else if (next.shape == SplineShapeType::Text) {
                next.textHeight = v;
            } else if (next.shape == SplineShapeType::Square) {
                if (fieldId == kParamDim1) next.side1 = v; else next.side2 = v;
            } else {
                if (fieldId == kParamDim1) next.diameter = v; else next.side2 = v;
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
                                     const EditorUiState& state) const {
    if (fieldId == kMeshCreaseDeg) return static_cast<f64>(state.selectedCreaseDeg);
    if (fieldId == kSoftSelRadius) return static_cast<f64>(state.softSelRadius) * displayUnitScale(displayUnit_);
    if (fieldId >= kPosX && fieldId <= kSclZ) {
        Vec3d p{}, r{}, s{};
        readSelectedCoords(scene, space, pivotEdit, p, r, s);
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
    if (sel.isValid() && scene.isAlive(sel)) {
        const f64 sc = displayUnitScale(displayUnit_);
        if (const LightParams* lp = scene.lightParams(sel)) {
            if (fieldId == kLightInt)  return lp->intensity;
            if (fieldId == kLightRad)  return lp->radius;
            if (fieldId == kLightColR) return lp->color.x;
            if (fieldId == kLightColG) return lp->color.y;
            if (fieldId == kLightColB) return lp->color.z;
        }
        if (const ClonerParams* cp = scene.clonerParams(sel); cp && fieldId >= kClnSpace && fieldId <= kClnSeed) {
            switch (fieldId) {
            case kClnSpace:   return (cp->mode == ClonerMode::Radial ? cp->radius : cp->spacing.x) * sc;
            case kClnSpaceY:  return cp->spacing.y * sc;
            case kClnSpaceZ:  return cp->spacing.z * sc;
            case kClnCountY:  return static_cast<f64>(cp->countY);
            case kClnCountZ:  return static_cast<f64>(cp->countZ);
            case kClnRandPos: return cp->randomPos.x * sc;
            case kClnRandAng: return cp->randomAngleDeg.y;
            case kClnRandScl: return cp->randomScale.x;
            case kClnSeed:    return static_cast<f64>(cp->seed);
            default: break;
            }
        }
        if (const cad::ExtrudeParams* ep = scene.extrudeParams(sel)) {
            if (fieldId == kExtDepth) return ep->depth * sc;
            if (fieldId == kExtBevel) return ep->bevelSize * sc;
        }
        if (const cad::LatheParams* lp = scene.latheParams(sel); lp && fieldId == kLatAngle) {
            return lp->angleDeg;
        }
        if (const cad::SweepParams* sp = scene.sweepParams(sel)) {
            if (fieldId == kSwpTwist) return sp->twistDeg;
            if (fieldId == kSwpScale) return sp->scaleEnd;
        }
        if (const cad::UniteParams* up = scene.uniteParams(sel); up && fieldId == kUniteSmooth) {
            return up->smoothing * sc;
        }
        if (const plants::PlantParams* pp = scene.plantParams(sel)) {
            if (fieldId == kPlantGrowth)  return pp->growth;
            if (fieldId == kPlantDensity) return pp->density;
        }
        if (const MorphTag* mt = scene.morphTag(sel); mt && !mt->poses.empty() && fieldId == kMorphWeight) {
            return mt->poses[0].weight;
        }
        if (const CurvatureTag* ct = scene.curvatureTag(sel); ct && fieldId == kCurvAngle) {
            return ct->angleDeg;
        }
        if (const CameraParams* cp = scene.cameraParams(sel)) {
            if (fieldId == kCamFov)     return cp->fovDeg;
            if (fieldId == kCamResX)    return static_cast<f64>(cp->resX);
            if (fieldId == kCamResY)    return static_cast<f64>(cp->resY);
            if (fieldId == kCamSamples) return static_cast<f64>(cp->samples);
        }
        if (const auto* pd = scene.paramSolidDesc(sel); pd && (fieldId >= kParamDim1 && fieldId <= kParamDim3)) {
            if (pd->shape == SplineShapeType::Cube) {
                return (fieldId == kParamDim1 ? pd->sizeX : (fieldId == kParamDim2 ? pd->sizeY : pd->sizeZ)) * sc;
            }
            if (pd->shape == SplineShapeType::Tube) {
                return (fieldId == kParamDim1 ? pd->outerDiameter : (fieldId == kParamDim2 ? pd->height : pd->innerDiameter)) * sc;
            }
            if (pd->shape == SplineShapeType::Capsule) {
                return (fieldId == kParamDim1 ? pd->diameter : pd->totalHeight) * sc;
            }
            if (pd->shape == SplineShapeType::Bolt) return pd->boltLength * sc;
            return (fieldId == kParamDim1 ? pd->diameter : pd->height) * sc;
        }
        if (const auto* ps = scene.paramSplineDesc(sel); ps && (fieldId >= kParamDim1 && fieldId <= kParamDim3)) {
            if (ps->shape == SplineShapeType::Gear || ps->shape == SplineShapeType::Pulley) {
                if (fieldId == kParamDim1) return static_cast<f64>(ps->teeth);
                if (fieldId == kParamDim2) return ps->moduleMm;
                return ps->boreDiameter * sc;
            }
            if (ps->shape == SplineShapeType::Helix) {
                if (fieldId == kParamDim1) return ps->turns;
                if (fieldId == kParamDim2) return ps->pitch * sc;
                return ps->startDiameter * sc;
            }
            if (ps->shape == SplineShapeType::Polyhedron) {
                return (fieldId == kParamDim1) ? (ps->diameter * sc) : static_cast<f64>(ps->faces);
            }
            if (ps->shape == SplineShapeType::Text) return ps->textHeight * sc;
            if (ps->shape == SplineShapeType::Square) return (fieldId == kParamDim1 ? ps->side1 : ps->side2) * sc;
            return (fieldId == kParamDim1 ? ps->diameter : ps->side2) * sc;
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
        const Vec4f r{
            q.centerPx.x - q.halfSizePx,
            q.centerPx.y - q.halfSizePx,
            q.centerPx.x + q.halfSizePx,
            q.centerPx.y + q.halfSizePx
        };
        uiRenderer.pushRect(r, clipPx, q.fillRgba8, q.radiusPx, q.borderRgba8, q.borderPx);
    }
}

EditorHostEvent EditorUi::updateAndEmit(UiRenderer& uiRenderer,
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
                                        std::span<CanonicalMesh> meshes,
                                        const mesh_edit::ComponentSelection* compSel) {
    EditorHostEvent hostEvent = EditorHostEvent::None;
    const Vec4f fullClip{0.0f, 0.0f, static_cast<f32>(viewW), static_cast<f32>(viewH)};
    const Vec4f paneClip = (state.activePaneClipPx.z > state.activePaneClipPx.x + 1.0f) ? state.activePaneClipPx : fullClip;

    ensureTreeCache(scene);

    if (!scene.materials().empty()) {
        activeMaterial_ = std::min<u32>(activeMaterial_, static_cast<u32>(scene.materials().size()) - 1u);
    } else {
        activeMaterial_ = 0;
    }

    // 1. Handle active inline text editing (Search, Entity Rename, Material Rename, Param Text), Doc editing, OR numeric input
    if (textEditMode_ != TextEditMode::None) {
        bool changed = false;
        for (char ch : input.textInput) {
            if (static_cast<unsigned char>(ch) >= 32 && textEditBuffer_.size() < 96) {
                textEditBuffer_.push_back(ch);
                changed = true;
            }
        }
        if (input.keyPressed == VK_BACK && !textEditBuffer_.empty()) {
            textEditBuffer_.pop_back();
            changed = true;
        }
        if (textEditMode_ == TextEditMode::BrowserSearch && changed) {
            browserFilter_ = textEditBuffer_;
            treeDirty_     = true;
            ensureTreeCache(scene);
        }
        if (input.keyPressed == VK_RETURN) {
            if (textEditMode_ == TextEditMode::RenameEntity && textEditEntity_.isValid() && scene.isAlive(textEditEntity_) && !textEditBuffer_.empty()) {
                scene.setNameWithUndo(textEditEntity_, textEditBuffer_);
            } else if (textEditMode_ == TextEditMode::RenameMaterial && !textEditBuffer_.empty()) {
                scene.renameMaterialWithUndo(activeMaterial_, textEditBuffer_);
            } else if (textEditMode_ == TextEditMode::ParamSplineText && textEditEntity_.isValid() && scene.isAlive(textEditEntity_)) {
                if (const auto* ps = scene.paramSplineDesc(textEditEntity_)) {
                    parametric::ParamSplineDesc next = *ps;
                    next.text = textEditBuffer_.empty() ? "Text" : textEditBuffer_;
                    scene.setParamSplineDesc(textEditEntity_, next, true);
                }
            } else if (textEditMode_ == TextEditMode::BrowserSearch) {
                browserFilter_ = textEditBuffer_;
                treeDirty_     = true;
            }
            textEditMode_   = TextEditMode::None;
            textEditEntity_ = EntityId::invalid();
            textEditBuffer_.clear();
        } else if (input.keyPressed == VK_ESCAPE) {
            textEditMode_   = TextEditMode::None;
            textEditEntity_ = EntityId::invalid();
            textEditBuffer_.clear();
        }
    } else if (editingDoc_ && showDoc_) {
        std::string cur = scene.documentation().text();
        bool changed = false;
        for (char ch : input.textInput) {
            if (static_cast<unsigned char>(ch) >= 32 && cur.size() < 16384) {
                cur.push_back(ch);
                changed = true;
            }
        }
        if (input.keyPressed == VK_RETURN && cur.size() < 16384) {
            cur.push_back('\n');
            changed = true;
        } else if (input.keyPressed == VK_BACK && !cur.empty()) {
            cur.pop_back();
            changed = true;
        } else if (input.keyPressed == VK_ESCAPE) {
            editingDoc_ = false;
        } else if (input.ctrlDown && input.keyPressed == 'Z') {
            if (input.shiftDown) scene.documentation().redo();
            else                 scene.documentation().undo();
        }
        if (changed) scene.documentation().setText(std::move(cur), true);
    } else if (editFieldId_ != kNumNone) {
        for (char ch : input.textInput) {
            if (editBuffer_.size() < 48) editBuffer_.push_back(ch);
        }
        if (input.keyPressed == VK_BACK && !editBuffer_.empty()) {
            editBuffer_.pop_back();
        } else if (input.keyPressed == VK_RETURN) {
            f64 parsed = 0.0;
            if (editor::parseFiniteExpression(editBuffer_, parsed)) {
                if (editFieldId_ <= kSclZ) {
                    applyCoordField(scene, bus, gizmo.coordSpace(), gizmo.pivotEdit(), editFieldId_, parsed, true);
                } else if (isMaterialField(editFieldId_)) {
                    applyMaterialField(scene, bus, editFieldId_, parsed, true);
                } else {
                    const EditorHostEvent ev = applyLightOrGenField(scene, editFieldId_, parsed, true);
                    if (ev != EditorHostEvent::None) hostEvent = ev;
                }
            }
            editFieldId_ = kNumNone;
            editBuffer_.clear();
        } else if (input.keyPressed == VK_ESCAPE) {
            editFieldId_ = kNumNone;
            editBuffer_.clear();
        }
    }

    // 2. Handle active label scrubbing drag (live update, Escape reverts, release commits 1 Undo!)
    if (scrubFieldId_ != kNumNone) {
        if (input.keyPressed == VK_ESCAPE) {
            if (scrubFieldId_ <= kSclZ && scene.isAlive(scrubEntity_)) {
                if (scrubAffectsPivot_) scene.setLocalPivot(scrubEntity_, scrubBeforePivot_);
                else                    scene.setLocalTransform(scrubEntity_, scrubBeforeLocal_);
            } else if (isMaterialField(scrubFieldId_) && activeMaterial_ < scene.materials().size()) {
                scene.updateMaterial(activeMaterial_, scrubBeforeMat_);
            }
            scrubFieldId_ = kNumNone;
            scrubMutated_ = false;
        } else if (input.leftDown) {
            const f64 dx = static_cast<f64>(input.mouseX - scrubStartMouseX_);
            if (std::abs(dx) > 1.5) {
                f64 step = 0.01 * displayUnitScale(displayUnit_);
                if (scrubFieldId_ >= kRotX && scrubFieldId_ <= kRotZ) step = 0.5;
                else if (scrubFieldId_ >= kSclX && scrubFieldId_ <= kSclZ) step = 0.005;
                else if (scrubFieldId_ == kMatHue) step = 0.8;
                else if (scrubFieldId_ == kMatIor || scrubFieldId_ == kMatSssRad) step = 0.005;
                else if (isMaterialField(scrubFieldId_)) step = 0.35;
                else if (scrubFieldId_ == kLightInt) step = 0.05;
                else if (scrubFieldId_ == kLightRad || (scrubFieldId_ >= kLightColR && scrubFieldId_ <= kLightColB)) step = 0.005;
                else if (scrubFieldId_ == kClnCountY || scrubFieldId_ == kClnCountZ || scrubFieldId_ == kClnSeed ||
                         scrubFieldId_ == kCamSamples) step = 0.25;
                else if (scrubFieldId_ == kCamResX || scrubFieldId_ == kCamResY) step = 4.0;
                else if (scrubFieldId_ == kClnRandAng || scrubFieldId_ == kLatAngle || scrubFieldId_ == kSwpTwist) step = 1.0;
                else if (scrubFieldId_ == kClnRandScl || scrubFieldId_ == kPlantGrowth || scrubFieldId_ == kPlantDensity ||
                         scrubFieldId_ == kMorphWeight || scrubFieldId_ == kMeshCreaseDeg) step = 0.5;
                else if (scrubFieldId_ == kExtBevel || scrubFieldId_ == kUniteSmooth) step = 0.002 * displayUnitScale(displayUnit_);
                else if (scrubFieldId_ == kSwpScale) step = 0.01;
                else if (scrubFieldId_ == kCurvAngle || scrubFieldId_ == kCamFov) step = 0.25;
                if (input.shiftDown) step *= 0.1;

                const f64 nextVal = scrubStartValue_ + dx * step;
                if (scrubFieldId_ <= kSclZ) {
                    applyCoordField(scene, bus, gizmo.coordSpace(), gizmo.pivotEdit(), scrubFieldId_, nextVal, false);
                } else if (isMaterialField(scrubFieldId_)) {
                    applyMaterialField(scene, bus, scrubFieldId_, nextVal, false);
                } else {
                    const EditorHostEvent ev = applyLightOrGenField(scene, scrubFieldId_, nextVal, false);
                    if (ev != EditorHostEvent::None) hostEvent = ev;
                }
                scrubMutated_ = true;
            }
        } else {
            if (scrubMutated_) {
                if (scrubFieldId_ <= kSclZ && scene.isAlive(scrubEntity_)) {
                    const u32 slot = scene.toDense(scrubEntity_);
                    TransformDeltaEntry entry{};
                    entry.items.push_back({
                        scrubEntity_,
                        scrubBeforeLocal_,
                        scene.localTransforms()[slot],
                        scrubBeforePivot_,
                        scene.localPivots()[slot],
                        scrubAffectsPivot_,
                        scene.guids()[slot]
                    });
                    bus.dispatch("transform.commitDelta", {{"delta", std::move(entry)}});
                } else if (isMaterialField(scrubFieldId_) && activeMaterial_ < scene.materials().size()) {
                    scene.updateMaterialWithUndo(activeMaterial_, scrubBeforeMat_, scene.materials()[activeMaterial_]);
                }
            }
            scrubFieldId_ = kNumNone;
            scrubMutated_ = false;
        }
    }

    // 3. Handle Objects Browser wheel scroll, scrollbar dragging, AND drag-and-drop Reparenting!
    const u32 totalRows     = flatFastPath_ ? scene.count() : static_cast<u32>(treeRows_.size());
    const f64 maxScrollRows = std::max(0.0, static_cast<f64>(totalRows) - static_cast<f64>(browserVisibleRows_));
    if (showBrowser_ && std::abs(input.wheelDelta) > 1e-4f && insideRect(input.mouseX, input.mouseY, lastBrowserListRect_)) {
        browserScrollRows_ = std::clamp(browserScrollRows_ - static_cast<f64>(input.wheelDelta) * 5.0, 0.0, maxScrollRows);
    }
    if (scrollbarDragging_) {
        if (!input.leftDown) {
            scrollbarDragging_ = false;
        } else if (lastScrollbarRect_.w > lastScrollbarRect_.y + 4.0f) {
            const f64 t = std::clamp(static_cast<f64>(input.mouseY - lastScrollbarRect_.y) /
                                     static_cast<f64>(lastScrollbarRect_.w - lastScrollbarRect_.y), 0.0, 1.0);
            browserScrollRows_ = t * maxScrollRows;
        }
    } else if (showBrowser_ && input.leftJustPressed && insideRect(input.mouseX, input.mouseY, lastScrollbarRect_)) {
        scrollbarDragging_ = true;
    }
    browserScrollRows_ = std::clamp(browserScrollRows_, 0.0, maxScrollRows);

    // 3a. Drag-and-drop reparenting inside Objects Browser
    browserDropRowOff_ = kInvalidU32;
    browserDropToRoot_ = false;
    if (browserDragging_) {
        if (input.keyPressed == VK_ESCAPE || !scene.isAlive(browserDragEntity_)) {
            browserDragging_   = false;
            browserDragEntity_ = EntityId::invalid();
        } else if (input.leftDown) {
            if (insideRect(input.mouseX, input.mouseY, lastBrowserHdrRect_)) {
                browserDropToRoot_ = true;
            } else {
                for (const auto& [rOff, rRect] : lastVisibleRowRects_) {
                    if (insideRect(input.mouseX, input.mouseY, rRect)) {
                        browserDropRowOff_ = rOff;
                        break;
                    }
                }
            }
        } else {
            // Release -> commit cycle-safe Reparent with 1 Undo!
            const f32 dist = std::hypot(input.mouseX - browserDragStartX_, input.mouseY - browserDragStartY_);
            if (dist > 6.0f && scene.isAlive(browserDragEntity_)) {
                if (insideRect(input.mouseX, input.mouseY, lastBrowserHdrRect_)) {
                    bus.dispatch("scene.reparent", {{"entity", browserDragEntity_}, {"parent", EntityId::invalid()}});
                    treeDirty_ = true;
                } else {
                    const u32 firstVis = static_cast<u32>(std::clamp(std::floor(browserScrollRows_), 0.0,
                                                                     std::max(0.0, static_cast<f64>(totalRows) - 1.0)));
                    for (const auto& [rOff, rRect] : lastVisibleRowRects_) {
                        if (insideRect(input.mouseX, input.mouseY, rRect)) {
                            const u32 rIdx = firstVis + rOff;
                            const u32 slot = flatFastPath_
                                                 ? (rIdx < scene.count() ? rIdx : kInvalidU32)
                                                 : (rIdx < treeRows_.size() ? treeRows_[rIdx].denseSlot : kInvalidU32);
                            if (slot != kInvalidU32 && scene.entityIds()[slot] != browserDragEntity_) {
                                bus.dispatch("scene.reparent", {{"entity", browserDragEntity_}, {"parent", scene.entityIds()[slot]}});
                                treeDirty_ = true;
                            }
                            break;
                        }
                    }
                }
            }
            browserDragging_   = false;
            browserDragEntity_ = EntityId::invalid();
        }
    }

    // 3b. Interactive UV Editor Canvas input (Wheel zoom, Middle/Right pan, Left click/drag UV island!)
    if (showUvViewer_ && lastUvCanvasRect_.z > lastUvCanvasRect_.x + 16.0f) {
        const Vec4f ur = lastUvCanvasRect_;
        const bool inUv = insideRect(input.mouseX, input.mouseY, ur);
        const f32 pad = 10.0f * state.effUiScale;
        const f32 baseSz = std::max(std::min(ur.z - ur.x, ur.w - ur.y) - pad * 2.0f, 16.0f);
        const f32 sz = baseSz * uvZoom_;
        const f32 cx = 0.5f * (ur.x + ur.z) + uvPan_.x * baseSz;
        const f32 cy = 0.5f * (ur.y + ur.w) + uvPan_.y * baseSz;
        const f32 x0 = cx - 0.5f * sz;
        const f32 y0 = cy - 0.5f * sz;

        auto screenToUv = [&](f32 sx, f32 sy) -> Vec2f {
            return {(sx - x0) / std::max(sz, 1.0f), 1.0f - (sy - y0) / std::max(sz, 1.0f)};
        };

        if (inUv && std::abs(input.wheelDelta) > 1e-4f) {
            const f32 factor = std::pow(1.18f, input.wheelDelta);
            uvZoom_ = std::clamp(uvZoom_ * factor, 0.25f, 16.0f);
        }
        if (uvPanning_) {
            if (!input.middleDown && !input.rightDown) {
                uvPanning_ = false;
            } else {
                uvPan_.x += input.mouseDeltaX / std::max(baseSz, 1.0f);
                uvPan_.y += input.mouseDeltaY / std::max(baseSz, 1.0f);
            }
        } else if (inUv && (input.middleJustPressed || (input.rightDown && !input.leftDown))) {
            uvPanning_ = true;
        }

        const EntityId sel = scene.selectedEntity();
        u32 selMeshIdx = kInvalidU32;
        if (sel.isValid() && scene.isAlive(sel)) selMeshIdx = scene.meshIndices()[scene.toDense(sel)];
        if (selMeshIdx != uvSelectedMeshIdx_) {
            uvSelectedMeshIdx_ = selMeshIdx;
            uvSelectedIsland_  = kInvalidU32;
            uvDraggingIsland_  = false;
        }

        if (selMeshIdx < meshes.size()) {
            CanonicalMesh& m = meshes[selMeshIdx];
            if (uvDraggingIsland_) {
                if (input.keyPressed == VK_ESCAPE) {
                    if (uvDragBeforeUvs_.size() == m.uvs.size()) m.uvs = uvDragBeforeUvs_;
                    uvDraggingIsland_    = false;
                    hasUvBeforeSnapshot_ = false;
                    lastUvEditedMeshIdx_ = selMeshIdx;
                    hostEvent            = EditorHostEvent::UvMeshEdited;
                } else if (input.leftDown) {
                    const Vec2f curUv = screenToUv(input.mouseX, input.mouseY);
                    const Vec2f delta = curUv - uvDragStartUv_;
                    if (uvDragBeforeUvs_.size() == m.uvs.size()) {
                        for (u32 vi : uvDragVerts_) {
                            if (vi < m.uvs.size()) m.uvs[vi] = uvDragBeforeUvs_[vi] + delta;
                        }
                        m.hasAuthoredUv      = true;
                        lastUvEditedMeshIdx_ = selMeshIdx;
                        hostEvent            = EditorHostEvent::UvMeshEdited;
                    }
                } else {
                    uvDraggingIsland_    = false;
                    lastUvEditedMeshIdx_ = selMeshIdx;
                    hostEvent            = EditorHostEvent::UvMeshEdited;
                }
            } else if (inUv && input.leftJustPressed && m.uvs.size() == m.positions.size() && !m.indices.empty()) {
                const auto islands = uv_tools::computeUvIslands(m);
                const Vec2f clickUv = screenToUv(input.mouseX, input.mouseY);
                const u32 hitIsl = uv_tools::pickUvIsland(m, islands, clickUv, 0.04f / std::max(uvZoom_, 0.25f));
                uvSelectedIsland_ = hitIsl;
                if (hitIsl != kInvalidU32 && hitIsl < islands.size()) {
                    uvDraggingIsland_     = true;
                    uvDragStartUv_        = clickUv;
                    uvDragVerts_          = islands[hitIsl].vertices;
                    uvDragBeforeUvs_      = m.uvs;
                    uvBeforeMeshSnapshot_ = m;
                    hasUvBeforeSnapshot_  = true;
                }
            }
        }
    }

    // 3b. Handle interactive Timeline scrubber dragging
    if (timelineDragging_) {
        if (!input.leftDown) {
            timelineDragging_ = false;
        } else if (lastTimelineTrackRect_.z > lastTimelineTrackRect_.x + 8.0f) {
            const auto& tl = scene.animation().timeline();
            const f64 frac = std::clamp(static_cast<f64>(input.mouseX - lastTimelineTrackRect_.x) /
                                        static_cast<f64>(lastTimelineTrackRect_.z - lastTimelineTrackRect_.x), 0.0, 1.0);
            const f64 targetF = std::round(tl.startFrame + frac * (tl.endFrame - tl.startFrame));
            bus.dispatch("anim.setFrame", {{"frame", targetF}});
        }
    } else if (showTimeline_ && input.leftJustPressed && insideRect(input.mouseX, input.mouseY, lastTimelineTrackRect_)) {
        timelineDragging_ = true;
        const auto& tl = scene.animation().timeline();
        const f64 frac = std::clamp(static_cast<f64>(input.mouseX - lastTimelineTrackRect_.x) /
                                    std::max(1.0, static_cast<f64>(lastTimelineTrackRect_.z - lastTimelineTrackRect_.x)), 0.0, 1.0);
        const f64 targetF = std::round(tl.startFrame + frac * (tl.endFrame - tl.startFrame));
        bus.dispatch("anim.setFrame", {{"frame", targetF}});
    }

    // 4. Emit Viewport Overlays FIRST (Component overlay -> 3D Gizmo -> Quad dividers -> Marquee) so UI stays on top!
    uiRenderer.beginFrame(viewW, viewH);

    if (!componentOverlay.empty()) {
        emitDrawList(uiRenderer, componentOverlay, paneClip);
    }
    if (!gizmoDrawList.empty()) {
        emitDrawList(uiRenderer, gizmoDrawList, paneClip);
    }

    // Quad-View split lines, active pane border, and projection labels
    constexpr f32 kMarginDip   = 8.0f;
    constexpr f32 kToolbarHDip = 36.0f;
    constexpr f32 kLeftWDip    = 252.0f;
    constexpr f32 kRightWDip   = 292.0f;
    constexpr f32 kShelfHDip   = 60.0f;

    if (state.quadView) {
        const f32 midX = static_cast<f32>(viewW / 2u);
        const f32 midY = static_cast<f32>(viewH / 2u);
        const u32 divCol = packRgba8(64, 72, 86, 230);
        uiRenderer.pushLine({midX, 0.0f}, {midX, static_cast<f32>(viewH)}, fullClip, 2.0f, divCol);
        uiRenderer.pushLine({0.0f, midY}, {static_cast<f32>(viewW), midY}, fullClip, 2.0f, divCol);

        for (u32 pi = 0; pi < 4; ++pi) {
            const auto& p = state.panes[pi];
            if (p.rectPx.z <= p.rectPx.x) continue;
            if (p.active) {
                uiRenderer.pushRect(p.rectPx, fullClip, packRgba8(0, 0, 0, 0), 0.0f, packRgba8(84, 196, 255, 220), 2.0f);
            }
            const f32 leftInsetDip = ((pi == 0u || pi == 2u) && showBrowser_) ? (kMarginDip + kLeftWDip + 10.0f) : 8.0f;
            const f32 bx = p.rectPx.x + leftInsetDip * state.effUiScale;
            const f32 by = p.rectPx.y + (pi < 2 ? 56.0f : 8.0f) * state.effUiScale;
            const std::string lbl = viewKindLabel(p.kind);
            const f32 fs = 11.0f * state.effUiScale;
            const Vec2f m = uiRenderer.textAtlas().measureUtf8(lbl, FontKind::Sans, fs);
            const Vec4f pill{bx, by, bx + m.x + 12.0f * state.effUiScale, by + m.y + 6.0f * state.effUiScale};
            uiRenderer.pushRect(pill, p.rectPx, p.active ? packRgba8(36, 98, 148, 220) : packRgba8(24, 28, 36, 200),
                                4.0f * state.effUiScale, p.active ? packRgba8(96, 200, 255, 240) : packRgba8(62, 70, 84, 180), 1.0f);
            uiRenderer.pushText(lbl, bx + 6.0f * state.effUiScale, by + 3.0f * state.effUiScale,
                                p.rectPx, FontKind::Sans, fs, packRgba8(236, 244, 255, 255));
        }
    }

    if (showMarqueeRect) {
        const Vec4f r{
            std::min(marqueeRectPx.x, marqueeRectPx.z),
            std::min(marqueeRectPx.y, marqueeRectPx.w),
            std::max(marqueeRectPx.x, marqueeRectPx.z),
            std::max(marqueeRectPx.y, marqueeRectPx.w)
        };
        uiRenderer.pushRect(r, fullClip, packRgba8(64, 188, 255, 42), 2.0f, packRgba8(96, 212, 255, 225), 1.5f);
    }

    // 5. Build Yoga CSS Flexbox Panels
    yoga.beginLayout(uiRenderer, viewW, viewH, state.effUiScale,
                     input.mouseX, input.mouseY,
                     input.leftClicked, input.leftJustPressed, input.leftDoubleClicked);

    const f32 viewWDip = static_cast<f32>(viewW) / state.effUiScale;
    const f32 viewHDip = static_cast<f32>(viewH) / state.effUiScale;

    const u32 panelBg     = packRgba8(19, 22, 28, 232);
    const u32 panelBorder = packRgba8(58, 66, 80, 215);
    const u32 headerCol   = packRgba8(112, 206, 255, 255);
    const u32 mutedCol    = packRgba8(148, 160, 180, 255);
    const u32 textCol     = packRgba8(224, 230, 240, 255);

    // -------------------------------------------------------------------------
    // A. TOP FLOATING TOOLBAR (Compact Core Application Strip)
    // -------------------------------------------------------------------------
    {
        BoxStyle bar{};
        bar.dir         = FlexDir::Row;
        bar.align       = Align::Center;
        bar.gap         = 4.0f;
        bar.padX        = 7.0f;
        bar.padY        = 4.0f;
        bar.posLeftDip  = kMarginDip;
        bar.posTopDip   = kMarginDip;
        bar.radiusDip   = 8.0f;
        bar.borderWidth = 1.0f;
        bar.bgColor     = panelBg;
        bar.borderColor = panelBorder;
        bar.blocksViewportInput = true;
        yoga.beginBox(bar);

        yoga.addText("FRAME", FontKind::Sans, 12.0f, headerCol);
        yoga.addButton("New",   kActBaseHost + static_cast<u32>(EditorHostEvent::NewScene),    false, 10.5f, 5.5f, 3.5f);
        yoga.addButton("Open",  kActBaseHost + static_cast<u32>(EditorHostEvent::OpenScene),   false, 10.5f, 5.5f, 3.5f);
        yoga.addButton("Merge", kActBaseHost + static_cast<u32>(EditorHostEvent::MergeScene),  false, 10.5f, 5.5f, 3.5f);
        yoga.addButton("Save",  kActBaseHost + static_cast<u32>(EditorHostEvent::SaveHash),    false, 10.5f, 5.5f, 3.5f);
        yoga.addButton("Exp",   kActBaseHost + static_cast<u32>(EditorHostEvent::ExportScene), false, 10.5f, 5.5f, 3.5f);

        yoga.addButton("U:" + std::to_string(scene.undoDepth()),
                       kActBaseHost + static_cast<u32>(EditorHostEvent::Undo), scene.undoDepth() > 0, 10.5f, 5.5f, 3.5f);
        yoga.addButton("R:" + std::to_string(scene.redoDepth()),
                       kActBaseHost + static_cast<u32>(EditorHostEvent::Redo), scene.redoDepth() > 0, 10.5f, 5.5f, 3.5f);

        yoga.addButton("+Add", kActToggleCreateDrawer, showCreateDrawer_, 10.5f, 5.5f, 3.5f);
        yoga.addButton("+Box", kActBaseHost + static_cast<u32>(EditorHostEvent::CreateCube),     false, 10.5f, 4.5f, 3.5f);
        yoga.addButton("+Pat", kActBaseHost + static_cast<u32>(EditorHostEvent::CreateSplinePatch), false, 10.5f, 4.5f, 3.5f);
        yoga.addButton("Draw", kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleSplineDraw), state.splineDrawActive, 10.5f, 4.5f, 3.5f);

        // Edit Mode selector (Object / Vertex / Edge / Polygon)
        yoga.addButton("Obj",  kActBaseHost + static_cast<u32>(EditorHostEvent::SetEditModeObject),  state.editMode == mesh_edit::EditMode::Object,  10.5f, 4.5f, 3.5f);
        yoga.addButton("Vtx",  kActBaseHost + static_cast<u32>(EditorHostEvent::SetEditModeVertex),  state.editMode == mesh_edit::EditMode::Vertex,  10.5f, 4.5f, 3.5f);
        yoga.addButton("Edg",  kActBaseHost + static_cast<u32>(EditorHostEvent::SetEditModeEdge),    state.editMode == mesh_edit::EditMode::Edge,    10.5f, 4.5f, 3.5f);
        yoga.addButton("Fac",  kActBaseHost + static_cast<u32>(EditorHostEvent::SetEditModePolygon), state.editMode == mesh_edit::EditMode::Polygon, 10.5f, 4.5f, 3.5f);

        // Projection & Quad-View
        yoga.addButton("Quad", kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleQuadView), state.quadView, 10.5f, 5.0f, 3.5f);
        yoga.addButton(viewKindLabel(state.activeViewKind),
                       kActBaseHost + static_cast<u32>(EditorHostEvent::CycleActiveViewKind),
                       state.activeViewKind != ViewKind::Perspective, 10.5f, 5.0f, 3.5f);

        // Independent Surface (Solid/Render/Off) x Lines (Isoparms/Wire/Off) + Curvature diagnostic!
        yoga.addButton(surfaceModeLabel(state.shadingMode),
                       kActBaseHost + static_cast<u32>(EditorHostEvent::CycleSurfaceMode),
                       render::isRenderShadingMode(state.shadingMode), 10.5f, 5.0f, 3.5f);
        yoga.addButton(linesModeLabel(state.shadingMode),
                       kActBaseHost + static_cast<u32>(EditorHostEvent::CycleLinesMode),
                       state.shadingMode == render::ShadingMode::SolidIsoparms || state.shadingMode == render::ShadingMode::IsoparmsOnly || state.shadingMode == render::ShadingMode::RenderIsoparms,
                       10.5f, 5.0f, 3.5f);
        yoga.addButton("Curv", kActBaseHost + static_cast<u32>(EditorHostEvent::SetModeCurvature), state.shadingMode == render::ShadingMode::Curvature, 10.5f, 4.5f, 3.5f);

        {
            std::string dlssLbl = "Prog";
            bool dlssActive = false;
            if (state.ptDenoiser == render::PathTracerDenoiser::AutoDlssRR &&
                state.dlssQuality != gpu::DlssQuality::Off && state.slCaps.dlssRRSupported) {
                dlssLbl = std::string("RR:") + gpu::dlssQualityLabel(state.dlssQuality);
                dlssActive = true;
            } else if (state.ptDenoiser == render::PathTracerDenoiser::DlssSR &&
                       state.dlssQuality != gpu::DlssQuality::Off && state.slCaps.dlssSupported) {
                dlssLbl = std::string("SR:") + gpu::dlssQualityLabel(state.dlssQuality);
                dlssActive = true;
            }
            yoga.addButton(dlssLbl, kActBaseHost + static_cast<u32>(EditorHostEvent::CycleDlssMode), dlssActive, 10.0f, 5.0f, 3.5f);
        }

        // Transform / Isolate / Snap / Quantize
        yoga.addButton(gizmo.coordSpace() == editor::CoordSpace::World ? "Wld" : "Loc",
                       kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleCoordSpace),
                       gizmo.coordSpace() == editor::CoordSpace::Object, 10.5f, 4.5f, 3.5f);
        yoga.addButton("Piv", kActBaseHost + static_cast<u32>(EditorHostEvent::TogglePivotEdit), gizmo.pivotEdit(),       10.5f, 4.5f, 3.5f);
        yoga.addButton("Q",   kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleQuantize),  gizmo.quantizeEnabled(), 10.5f, 5.0f, 3.5f);
        yoga.addButton("S",   kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleSnap),      gizmo.snapEnabled(),     10.5f, 5.0f, 3.5f);
        yoga.addButton("Iso", kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleIsolate),   state.isolated,          10.5f, 4.5f, 3.5f);
        yoga.addButton("Box", kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleMarqueeMode), state.marqueeMode,     10.5f, 4.5f, 3.5f);

        yoga.addButton("500k", kActBaseHost + static_cast<u32>(EditorHostEvent::Populate500k), scene.count() > 150000, 10.0f, 4.5f, 3.5f);
        yoga.addButton("Tim",  kActToggleTimeline, showTimeline_, 10.0f, 4.5f, 3.5f);
        yoga.addButton("UV",   kActToggleUvViewer, showUvViewer_, 10.0f, 4.5f, 3.5f);
        yoga.addButton("Doc",  kActToggleDoc,      showDoc_,      10.0f, 4.5f, 3.5f);
        yoga.addButton("2nd",  kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleDetachedView), state.hasDetached, 10.0f, 4.5f, 3.5f);
        yoga.addButton("Tree", kActToggleBrowser, showBrowser_,   10.0f, 4.5f, 3.5f);
        yoga.addButton("Attr", kActToggleInspect, showInspector_, 10.0f, 4.5f, 3.5f);
        yoga.endBox();
    }

    // -------------------------------------------------------------------------
    // A2. FLOATING CREATION PALETTE DRAWER (ALL 27+ Canonical Frame Primitives & Builders!)
    // -------------------------------------------------------------------------
    if (showCreateDrawer_) {
        const f32 drawerLeft = showBrowser_ ? (kMarginDip + kLeftWDip + 10.0f) : (kMarginDip + 4.0f);
        const f32 drawerTop  = kMarginDip + kToolbarHDip + 8.0f;
        BoxStyle dr{};
        dr.dir          = FlexDir::Column;
        dr.gap          = 4.0f;
        dr.padX         = 8.0f;
        dr.padY         = 7.0f;
        dr.widthDip     = 342.0f;
        dr.posLeftDip   = drawerLeft;
        dr.posTopDip    = drawerTop;
        dr.radiusDip    = 8.0f;
        dr.borderWidth  = 1.0f;
        dr.bgColor      = packRgba8(17, 20, 26, 246);
        dr.borderColor  = packRgba8(84, 178, 242, 220);
        dr.blocksViewportInput = true;
        yoga.beginBox(dr);

        auto addPalRow = [&](const char* cat, u32 catCol, std::initializer_list<std::pair<const char*, EditorHostEvent>> items) {
            BoxStyle r{};
            r.dir = FlexDir::Row; r.align = Align::Center; r.gap = 3.0f; r.flexShrink = 0.0f;
            yoga.beginBox(r);
            BoxStyle lbl{}; lbl.widthDip = 44.0f; lbl.flexShrink = 0.0f;
            yoga.beginBox(lbl);
            yoga.addText(cat, FontKind::Sans, 9.5f, catCol);
            yoga.endBox();
            for (const auto& [txt, ev] : items) {
                yoga.addButton(txt, kActBaseHost + static_cast<u32>(ev), false, 9.0f, 4.0f, 2.5f);
            }
            yoga.endBox();
        };

        {
            BoxStyle hdr{};
            hdr.dir = FlexDir::Row; hdr.align = Align::Center; hdr.justify = Justify::SpaceBetween; hdr.flexShrink = 0.0f;
            yoga.beginBox(hdr);
            yoga.addText("CREATE OBJECT (ALL 27 FRAME TYPES)", FontKind::Sans, 10.0f, headerCol);
            yoga.addButton("X", kActToggleCreateDrawer, false, 9.0f, 5.0f, 1.5f);
            yoga.endBox();
        }
        addPalRow("Solids", packRgba8(112, 196, 246, 255), {
            {"Cube", EditorHostEvent::CreateCube}, {"Sph", EditorHostEvent::CreateSphere},
            {"Cyl", EditorHostEvent::CreateCylinder}, {"Tube", EditorHostEvent::CreateTube},
            {"Caps", EditorHostEvent::CreateCapsule}, {"Cone", EditorHostEvent::CreateCone},
            {"Tor", EditorHostEvent::CreateTorus}, {"Pln", EditorHostEvent::CreatePlane}
        });
        addPalRow("DIN", packRgba8(136, 188, 244, 255), {
            {"Bolt", EditorHostEvent::CreateBolt}, {"Nut", EditorHostEvent::CreateNut},
            {"Washer", EditorHostEvent::CreateWasher}
        });
        addPalRow("Curves", packRgba8(84, 228, 248, 255), {
            {"Draw", EditorHostEvent::ToggleSplineDraw}, {"Circ", EditorHostEvent::CreateSplineCircle},
            {"Sq", EditorHostEvent::CreateSplineSquare}, {"NGon", EditorHostEvent::CreatePolyhedron},
            {"Hlx", EditorHostEvent::CreateSplineHelix}, {"Text", EditorHostEvent::CreateTextSpline},
            {"Gear", EditorHostEvent::CreateGear}, {"Pull", EditorHostEvent::CreatePulley}
        });
        addPalRow("Build", packRgba8(96, 214, 246, 255), {
            {"Patch", EditorHostEvent::CreateSplinePatch}, {"Extr", EditorHostEvent::CreateExtrude},
            {"Lathe", EditorHostEvent::CreateLathe}, {"Sweep", EditorHostEvent::CreateSweep},
            {"Bool", EditorHostEvent::CreateBoolean}, {"Unite", EditorHostEvent::CreateUnite}
        });
        addPalRow("Scene", packRgba8(178, 168, 246, 255), {
            {"Grp", EditorHostEvent::GroupSelected}, {"Inst", EditorHostEvent::CreateInstance},
            {"FileI", EditorHostEvent::CreateFileInstance}, {"Sym", EditorHostEvent::CreateSymmetry},
            {"Clnr", EditorHostEvent::CreateCloner}, {"Lgt", EditorHostEvent::CreateLight},
            {"Cam", EditorHostEvent::CreateCamera}, {"Tgt", EditorHostEvent::CreateTarget}
        });
        addPalRow("Assets", packRgba8(116, 222, 146, 255), {
            {"Plant(16)", EditorHostEvent::CreatePlant}, {"Stock Car", EditorHostEvent::CreateStockCar},
            {"Stock Human", EditorHostEvent::CreateStockHuman}
        });

        yoga.endBox();
    }

    // -------------------------------------------------------------------------
    // B. LEFT PANEL — HIERARCHICAL VIRTUALIZED OBJECTS BROWSER
    // -------------------------------------------------------------------------
    u32 browserHdrNode  = 0;
    u32 browserListNode = 0;
    u32 scrollbarNode   = 0;
    u32 firstVisibleRow = 0;
    std::vector<std::pair<u32, u32>> visibleRowNodes;
    if (showBrowser_) {
        const f32 topDip    = kMarginDip + kToolbarHDip + 8.0f;
        const f32 heightDip = std::max(180.0f, viewHDip - topDip - kMarginDip);

        BoxStyle panel{};
        panel.dir         = FlexDir::Column;
        panel.gap         = 5.0f;
        panel.padX        = 8.0f;
        panel.padY        = 7.0f;
        panel.widthDip    = kLeftWDip;
        panel.heightDip   = heightDip;
        panel.posLeftDip  = kMarginDip;
        panel.posTopDip   = topDip;
        panel.radiusDip   = 8.0f;
        panel.borderWidth = 1.0f;
        panel.bgColor     = panelBg;
        panel.borderColor = panelBorder;
        panel.clipChildren = true;
        panel.blocksViewportInput = true;
        yoga.beginBox(panel);

        // Header (also root drop target for Drag-and-Drop Reparent!) + Rename + Find
        {
            BoxStyle hdr{};
            hdr.dir        = FlexDir::Row;
            hdr.align      = Align::Center;
            hdr.justify    = Justify::SpaceBetween;
            hdr.flexShrink = 0.0f;
            hdr.radiusDip  = 4.0f;
            if (browserDropToRoot_) {
                hdr.borderWidth = 1.5f;
                hdr.borderColor = packRgba8(96, 232, 168, 255);
                hdr.bgColor     = packRgba8(24, 62, 48, 200);
            }
            browserHdrNode = yoga.beginBox(hdr);
            yoga.addText(browserDropToRoot_ ? "DROP HERE -> ROOT" : ("OBJECTS (" + fmtNum(scene.count()) + ")"),
                         FontKind::Sans, 10.5f, browserDropToRoot_ ? packRgba8(120, 248, 182, 255) : headerCol);
            BoxStyle hb{}; hb.dir = FlexDir::Row; hb.gap = 3.0f;
            yoga.beginBox(hb);
            yoga.addButton("Ren",  kActBrowserRename,  textEditMode_ == TextEditMode::RenameEntity, 9.5f, 4.5f, 2.0f);
            yoga.addButton("Find", kActBrowserJumpSel, false, 9.5f, 4.5f, 2.0f);
            yoga.endBox();
            yoga.endBox();
        }

        // Objects Browser Search / Filter bar
        {
            const bool isSearchEd = (textEditMode_ == TextEditMode::BrowserSearch);
            BoxStyle sRow{};
            sRow.dir        = FlexDir::Row;
            sRow.align      = Align::Center;
            sRow.gap        = 3.0f;
            sRow.flexShrink = 0.0f;
            yoga.beginBox(sRow);

            BoxStyle sBox{};
            sBox.dir         = FlexDir::Row;
            sBox.align       = Align::Center;
            sBox.padX        = 5.0f;
            sBox.padY        = 2.0f;
            sBox.flexGrow    = 1.0f;
            sBox.radiusDip   = 4.0f;
            sBox.borderWidth = 1.0f;
            sBox.bgColor     = isSearchEd ? packRgba8(24, 44, 64, 245) : packRgba8(24, 28, 36, 220);
            sBox.borderColor = isSearchEd ? packRgba8(92, 196, 255, 255) : packRgba8(56, 64, 78, 190);
            sBox.interactive = true;
            sBox.blocksViewportInput = true;
            yoga.beginBox(sBox, kActBrowserSearchEdit);
            const std::string shown = isSearchEd ? (textEditBuffer_ + "_")
                                                 : (browserFilter_.empty() ? "Search objects..." : browserFilter_);
            yoga.addText(truncateLabel(shown, 24), FontKind::Sans, 9.5f,
                         (isSearchEd || !browserFilter_.empty()) ? textCol : mutedCol);
            yoga.endBox();

            if (!browserFilter_.empty() || isSearchEd) {
                yoga.addButton("X", kActBrowserSearchClear, false, 9.0f, 4.0f, 2.0f);
            }
            yoga.endBox();
        }

        // Scene-graph & Generator action strip
        {
            BoxStyle strip{};
            strip.dir        = FlexDir::Row;
            strip.gap        = 2.5f;
            strip.flexShrink = 0.0f;
            yoga.beginBox(strip);
            yoga.addButton("Grp",  kActBaseHost + static_cast<u32>(EditorHostEvent::GroupSelected),     false, 9.0f, 3.5f, 2.5f);
            yoga.addButton("Inst", kActBaseHost + static_cast<u32>(EditorHostEvent::CreateInstance),    false, 9.0f, 3.5f, 2.5f);
            yoga.addButton("Sym",  kActBaseHost + static_cast<u32>(EditorHostEvent::CreateSymmetry),    false, 9.0f, 3.5f, 2.5f);
            yoga.addButton("Cln",  kActBaseHost + static_cast<u32>(EditorHostEvent::CreateCloner),      false, 9.0f, 3.5f, 2.5f);
            yoga.addButton("Tgt",  kActBaseHost + static_cast<u32>(EditorHostEvent::CreateTarget),      false, 9.0f, 3.5f, 2.5f);
            yoga.addButton("Cam",  kActBaseHost + static_cast<u32>(EditorHostEvent::CreateCamera),      false, 9.0f, 3.5f, 2.5f);
            yoga.addButton("Lgt",  kActBaseHost + static_cast<u32>(EditorHostEvent::CreateLight),       false, 9.0f, 3.5f, 2.5f);
            yoga.addButton("Bake", kActBaseHost + static_cast<u32>(EditorHostEvent::ConnectOrMakeEditable), false, 9.0f, 3.5f, 2.5f);
            yoga.endBox();
        }

        // CAD Curves & Surface Builders strip
        {
            BoxStyle strip2{};
            strip2.dir        = FlexDir::Row;
            strip2.gap        = 2.5f;
            strip2.flexShrink = 0.0f;
            yoga.beginBox(strip2);
            yoga.addButton("+Spl",  kActBaseHost + static_cast<u32>(EditorHostEvent::CreateSplineCircle), false, 9.0f, 3.5f, 2.5f);
            yoga.addButton("+Pat",  kActBaseHost + static_cast<u32>(EditorHostEvent::CreateSplinePatch),  false, 9.0f, 3.5f, 2.5f);
            yoga.addButton("+Ext",  kActBaseHost + static_cast<u32>(EditorHostEvent::CreateExtrude),      false, 9.0f, 3.5f, 2.5f);
            yoga.addButton("+Lat",  kActBaseHost + static_cast<u32>(EditorHostEvent::CreateLathe),        false, 9.0f, 3.5f, 2.5f);
            yoga.addButton("+Swp",  kActBaseHost + static_cast<u32>(EditorHostEvent::CreateSweep),        false, 9.0f, 3.5f, 2.5f);
            yoga.addButton("+Bool", kActBaseHost + static_cast<u32>(EditorHostEvent::CreateBoolean),      false, 9.0f, 3.5f, 2.5f);
            yoga.addButton("+Uni",  kActBaseHost + static_cast<u32>(EditorHostEvent::CreateUnite),        false, 9.0f, 3.5f, 2.5f);
            yoga.endBox();
        }

        // DIN Hardware, Parametric Profiles, Procedural Plants & Stock Library strip
        {
            BoxStyle strip3{};
            strip3.dir        = FlexDir::Row;
            strip3.gap        = 2.5f;
            strip3.flexShrink = 0.0f;
            yoga.beginBox(strip3);
            yoga.addButton("Bolt", kActBaseHost + static_cast<u32>(EditorHostEvent::CreateBolt),       false, 9.0f, 3.5f, 2.5f);
            yoga.addButton("Nut",  kActBaseHost + static_cast<u32>(EditorHostEvent::CreateNut),        false, 9.0f, 3.5f, 2.5f);
            yoga.addButton("Wsh",  kActBaseHost + static_cast<u32>(EditorHostEvent::CreateWasher),     false, 9.0f, 3.5f, 2.5f);
            yoga.addButton("Gear", kActBaseHost + static_cast<u32>(EditorHostEvent::CreateGear),       false, 9.0f, 3.5f, 2.5f);
            yoga.addButton("Text", kActBaseHost + static_cast<u32>(EditorHostEvent::CreateTextSpline), false, 9.0f, 3.5f, 2.5f);
            yoga.addButton("Plnt", kActBaseHost + static_cast<u32>(EditorHostEvent::CreatePlant),      false, 9.0f, 3.5f, 2.5f);
            yoga.addButton("Car",  kActBaseHost + static_cast<u32>(EditorHostEvent::CreateStockCar),   false, 9.0f, 3.5f, 2.5f);
            yoga.endBox();
        }

        // Virtualized rows + scrollbar
        const f32 listHDip = std::max(60.0f, heightDip - 158.0f);
        constexpr f32 kRowHDip = 20.0f;
        browserVisibleRows_ = std::max<u32>(1u, static_cast<u32>(std::floor(listHDip / (kRowHDip + 2.0f))));
        firstVisibleRow = static_cast<u32>(std::clamp(std::floor(browserScrollRows_), 0.0,
                                                      std::max(0.0, static_cast<f64>(totalRows) - 1.0)));
        const u32 endRow = std::min<u32>(totalRows, firstVisibleRow + browserVisibleRows_);

        {
            BoxStyle split{};
            split.dir      = FlexDir::Row;
            split.gap      = 4.0f;
            split.flexGrow = 1.0f;
            split.clipChildren = true;
            browserListNode = yoga.beginBox(split);

            {
                BoxStyle rowsBox{};
                rowsBox.dir      = FlexDir::Column;
                rowsBox.gap      = 2.0f;
                rowsBox.flexGrow = 1.0f;
                rowsBox.clipChildren = true;
                yoga.beginBox(rowsBox);

                const auto& names  = scene.names();
                const auto& flags  = scene.flags();
                const auto& kinds  = scene.kinds();
                const auto& depths = scene.depths();

                for (u32 r = firstVisibleRow; r < endRow; ++r) {
                    const u32 rowOff   = r - firstVisibleRow;
                    const u32 slot     = flatFastPath_ ? r : treeRows_[r].denseSlot;
                    const u16 indent   = flatFastPath_ ? depths[slot] : treeRows_[r].indent;
                    const bool hasKids = flatFastPath_ ? false : treeRows_[r].hasChildren;
                    const bool expanded = flatFastPath_ ? true : treeRows_[r].expanded;

                    const bool isSel = (flags[slot] & kEntitySelected) != 0;
                    const bool isVis = (flags[slot] & kEntityVisible) != 0;
                    const bool isEn  = (flags[slot] & kEntityEnabled) != 0;
                    const EntityKind k = kinds[slot];
                    const bool isGeneratorOrLight =
                        (k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner ||
                         k == EntityKind::Light || k == EntityKind::Extrude || k == EntityKind::Lathe ||
                         k == EntityKind::Sweep || k == EntityKind::Boolean || k == EntityKind::Spline ||
                         k == EntityKind::SplinePatch || k == EntityKind::Target || k == EntityKind::Unite ||
                         k == EntityKind::ParamSolid || k == EntityKind::ParamSpline || k == EntityKind::Plant);

                    const bool isDropTarget = browserDragging_ && (browserDropRowOff_ == rowOff);
                    const bool isRenamingThis = (textEditMode_ == TextEditMode::RenameEntity && scene.entityIds()[slot] == textEditEntity_);
                    BoxStyle row{};
                    row.dir         = FlexDir::Row;
                    row.align       = Align::Center;
                    row.gap         = 4.0f;
                    row.padX        = 4.0f;
                    row.heightDip   = kRowHDip;
                    row.flexShrink  = 0.0f;
                    row.radiusDip   = 4.0f;
                    row.interactive = true;
                    row.blocksViewportInput = true;
                    row.bgColor      = isDropTarget ? packRgba8(34, 88, 68, 235)
                                                    : (isSel ? packRgba8(44, 114, 168, 225) : packRgba8(28, 32, 40, 170));
                    row.hoverBgColor = isSel ? packRgba8(54, 132, 192, 235) : packRgba8(42, 48, 60, 210);
                    if (isDropTarget || isSel || isRenamingThis) {
                        row.borderWidth = isDropTarget ? 1.5f : 1.0f;
                        row.borderColor = isDropTarget ? packRgba8(86, 242, 174, 255) : packRgba8(96, 194, 255, 235);
                    }
                    const u32 rowNodeId = yoga.beginBox(row, kActRowSelectBase + rowOff);
                    visibleRowNodes.emplace_back(rowOff, rowNodeId);

                    // Visibility eye toggle
                    BoxStyle eye{};
                    eye.widthDip    = 13.0f;
                    eye.heightDip   = 13.0f;
                    eye.radiusDip   = 3.0f;
                    eye.flexShrink  = 0.0f;
                    eye.align       = Align::Center;
                    eye.justify     = Justify::Center;
                    eye.interactive = true;
                    eye.bgColor      = isVis ? packRgba8(58, 132, 178, 210) : packRgba8(54, 58, 68, 180);
                    eye.hoverBgColor = packRgba8(84, 168, 218, 235);
                    yoga.beginBox(eye, kActRowEyeBase + rowOff);
                    yoga.addText(isVis ? "o" : "-", FontKind::Mono, 9.0f, packRgba8(240, 246, 252, 255));
                    yoga.endBox();

                    // Frame contract: Eligible Objects Browser Enable square (9px green when enabled, gray when disabled)
                    if (isGeneratorOrLight) {
                        BoxStyle enBox{};
                        enBox.widthDip    = 12.0f;
                        enBox.heightDip   = 12.0f;
                        enBox.radiusDip   = 2.0f;
                        enBox.flexShrink  = 0.0f;
                        enBox.interactive = true;
                        enBox.bgColor     = isEn ? packRgba8(66, 206, 114, 235) : packRgba8(84, 90, 102, 200);
                        yoga.beginBox(enBox, kActRowEnableBase + rowOff);
                        yoga.endBox();
                    }

                    // Hierarchy indent + expand chevron
                    const u32 indSteps = std::min<u32>(indent, 6u);
                    if (indSteps > 0) {
                        BoxStyle ind{};
                        ind.widthDip   = static_cast<f32>(indSteps) * 8.0f;
                        ind.heightDip  = 2.0f;
                        ind.flexShrink = 0.0f;
                        yoga.beginBox(ind);
                        yoga.endBox();
                    }
                    if (hasKids) {
                        BoxStyle exp{};
                        exp.widthDip    = 12.0f;
                        exp.heightDip   = 14.0f;
                        exp.align       = Align::Center;
                        exp.justify     = Justify::Center;
                        exp.flexShrink  = 0.0f;
                        exp.interactive = true;
                        yoga.beginBox(exp, kActRowExpandBase + rowOff);
                        yoga.addText(expanded ? "v" : ">", FontKind::Mono, 9.5f, mutedCol);
                        yoga.endBox();
                    }

                    // Entity kind accent badge
                    yoga.addText(entityKindBadge(k), FontKind::Mono, 9.5f, badgeColorForKind(k));

                    const std::string& nm = names[slot];
                    std::string disp = isRenamingThis ? (textEditBuffer_ + "_") : (nm.empty() ? ("Object #" + std::to_string(slot)) : nm);
                    yoga.addText(truncateLabel(disp, 18), FontKind::Sans, 10.5f,
                                 isRenamingThis ? packRgba8(255, 255, 255, 255)
                                                : (isVis ? (isSel ? packRgba8(250, 253, 255, 255) : textCol) : mutedCol));

                    yoga.endBox();
                }
                yoga.endBox();
            }

            // Virtualized scrollbar
            {
                BoxStyle track{};
                track.widthDip   = 8.0f;
                track.flexShrink = 0.0f;
                track.radiusDip  = 4.0f;
                track.bgColor    = packRgba8(30, 34, 42, 210);
                track.blocksViewportInput = true;
                scrollbarNode = yoga.beginBox(track);

                if (totalRows > browserVisibleRows_) {
                    const f32 ratio   = std::clamp(static_cast<f32>(browserVisibleRows_) / static_cast<f32>(totalRows), 0.06f, 1.0f);
                    const f32 thumbH  = std::max(18.0f, listHDip * ratio);
                    const f32 maxTop  = std::max(0.0f, listHDip - thumbH);
                    const f32 posFrac = maxScrollRows > 0.0 ? static_cast<f32>(browserScrollRows_ / maxScrollRows) : 0.0f;
                    BoxStyle thumb{};
                    thumb.widthDip   = 8.0f;
                    thumb.heightDip  = thumbH;
                    thumb.posLeftDip = 0.0f;
                    thumb.posTopDip  = posFrac * maxTop;
                    thumb.radiusDip  = 4.0f;
                    thumb.bgColor    = scrollbarDragging_ ? packRgba8(102, 202, 255, 255) : packRgba8(92, 106, 128, 220);
                    yoga.beginBox(thumb);
                    yoga.endBox();
                }
                yoga.endBox();
            }

            yoga.endBox();
        }

        // Footer
        {
            const u32 shownStart = totalRows > 0 ? (firstVisibleRow + 1u) : 0u;
            yoga.addText("Rows " + fmtNum(shownStart) + "-" + fmtNum(endRow) + " | Sel: " + fmtNum(scene.selectedCount()),
                         FontKind::Mono, 9.5f, mutedCol);
        }

        yoga.endBox();
    }

    // -------------------------------------------------------------------------
    // C. RIGHT PANEL — COORDINATE MANAGER, GENERATOR/LIGHT, COMPONENT, MATERIAL & TELEMETRY
    // -------------------------------------------------------------------------
    if (showInspector_) {
        const f32 topDip    = kMarginDip + kToolbarHDip + 8.0f;
        const f32 heightDip = std::max(220.0f, viewHDip - topDip - kMarginDip);

        BoxStyle panel{};
        panel.dir         = FlexDir::Column;
        panel.gap         = 5.0f;
        panel.padX        = 9.0f;
        panel.padY        = 7.0f;
        panel.widthDip    = kRightWDip;
        panel.heightDip   = heightDip;
        panel.posRightDip = kMarginDip;
        panel.posTopDip   = topDip;
        panel.radiusDip   = 8.0f;
        panel.borderWidth = 1.0f;
        panel.bgColor     = panelBg;
        panel.borderColor = panelBorder;
        panel.clipChildren = true;
        panel.blocksViewportInput = true;
        yoga.beginBox(panel);

        auto addDivider = [&]() {
            BoxStyle sep{};
            sep.heightDip  = 1.0f;
            sep.flexShrink = 0.0f;
            sep.bgColor    = packRgba8(58, 66, 80, 180);
            yoga.beginBox(sep);
            yoga.endBox();
        };

        auto addNumericRow3 = [&](const char* title, u32 id0, u32 id1, u32 id2, Vec3d vals, const char* fmt) {
            BoxStyle row{};
            row.dir        = FlexDir::Row;
            row.align      = Align::Center;
            row.gap        = 4.0f;
            row.flexShrink = 0.0f;
            yoga.beginBox(row);

            BoxStyle lblW{};
            lblW.widthDip = 28.0f;
            lblW.flexShrink = 0.0f;
            yoga.beginBox(lblW);
            yoga.addText(title, FontKind::Sans, 10.0f, mutedCol);
            yoga.endBox();

            const char* axes[3] = {"X", "Y", "Z"};
            const u32 axCols[3] = {
                packRgba8(242, 92, 96, 255),
                packRgba8(82, 214, 124, 255),
                packRgba8(84, 158, 252, 255),
            };
            const u32 ids[3] = {id0, id1, id2};
            const f64 vs[3]  = {vals.x, vals.y, vals.z};

            for (int k = 0; k < 3; ++k) {
                const bool isEd = (editFieldId_ == ids[k]);
                const bool isSc = (scrubFieldId_ == ids[k]);

                BoxStyle cell{};
                cell.dir         = FlexDir::Row;
                cell.align       = Align::Center;
                cell.gap         = 3.0f;
                cell.padX        = 4.0f;
                cell.padY        = 2.5f;
                cell.flexGrow    = 1.0f;
                cell.radiusDip   = 4.0f;
                cell.borderWidth = 1.0f;
                cell.bgColor     = isEd ? packRgba8(26, 48, 68, 245) : packRgba8(28, 32, 40, 220);
                cell.borderColor = (isEd || isSc) ? packRgba8(92, 196, 255, 255) : packRgba8(62, 70, 84, 190);
                cell.interactive = true;
                cell.blocksViewportInput = true;
                yoga.beginBox(cell, kActNumEditBase + ids[k]);

                BoxStyle tag{};
                tag.padX        = 2.0f;
                tag.interactive = true;
                tag.flexShrink  = 0.0f;
                yoga.beginBox(tag, kActNumScrubBase + ids[k]);
                yoga.addText(axes[k], FontKind::Mono, 10.0f, axCols[k]);
                yoga.endBox();

                std::string txt = isEd ? (editBuffer_ + "_") : fmtF(vs[k], fmt);
                yoga.addText(truncateLabel(txt, 8), FontKind::Mono, 10.0f, isEd ? packRgba8(255, 255, 255, 255) : textCol);
                yoga.endBox();
            }
            yoga.endBox();
        };

        auto addPairField = [&](const char* l0, u32 id0, f64 v0, const char* f0,
                                const char* l1, u32 id1, f64 v1, const char* f1) {
            BoxStyle row{};
            row.dir = FlexDir::Row;
            row.gap = 5.0f;
            row.flexShrink = 0.0f;
            yoga.beginBox(row);

            const char* ls[2] = {l0, l1};
            const u32 ids[2]  = {id0, id1};
            const f64 vs[2]   = {v0, v1};
            const char* fs[2] = {f0, f1};
            for (int k = 0; k < 2; ++k) {
                if (!ls[k]) continue;
                const bool isEd = (editFieldId_ == ids[k]);
                const bool isSc = (scrubFieldId_ == ids[k]);
                BoxStyle cell{};
                cell.dir         = FlexDir::Row;
                cell.align       = Align::Center;
                cell.justify     = Justify::SpaceBetween;
                cell.padX        = 5.0f;
                cell.padY        = 2.5f;
                cell.flexGrow    = 1.0f;
                cell.radiusDip   = 4.0f;
                cell.borderWidth = 1.0f;
                cell.bgColor     = isEd ? packRgba8(26, 48, 68, 245) : packRgba8(28, 32, 40, 220);
                cell.borderColor = (isEd || isSc) ? packRgba8(92, 196, 255, 255) : packRgba8(62, 70, 84, 190);
                cell.interactive = true;
                cell.blocksViewportInput = true;
                yoga.beginBox(cell, kActNumEditBase + ids[k]);

                BoxStyle lbl{};
                lbl.interactive = true;
                lbl.flexShrink  = 0.0f;
                yoga.beginBox(lbl, kActNumScrubBase + ids[k]);
                yoga.addText(ls[k], FontKind::Sans, 10.0f, mutedCol);
                yoga.endBox();

                std::string txt = isEd ? (editBuffer_ + "_") : fmtF(vs[k], fs[k]);
                yoga.addText(truncateLabel(txt, 7), FontKind::Mono, 10.0f, textCol);
                yoga.endBox();
            }
            yoga.endBox();
        };

        // 1. Coordinate Manager + Units + Rescale +/- + AutoPivot
        {
            BoxStyle hdr{};
            hdr.dir        = FlexDir::Row;
            hdr.align      = Align::Center;
            hdr.justify    = Justify::SpaceBetween;
            hdr.flexShrink = 0.0f;
            yoga.beginBox(hdr);
            std::string coordHdr = std::string(gizmo.coordSpace() == editor::CoordSpace::World ? "WORLD" : "OBJECT") +
                                   (gizmo.pivotEdit() ? " / PIVOT" : "");
            yoga.addText(coordHdr, FontKind::Sans, 11.0f, headerCol);

            BoxStyle btns{};
            btns.dir = FlexDir::Row;
            btns.gap = 3.0f;
            yoga.beginBox(btns);
            yoga.addButton(displayUnitSuffix(displayUnit_), kActCycleUnits, false, 9.5f, 5.0f, 2.0f);
            yoga.addButton("/10", kActBaseHost + static_cast<u32>(EditorHostEvent::RescaleDown), false, 9.5f, 4.5f, 2.0f);
            yoga.addButton("x10", kActBaseHost + static_cast<u32>(EditorHostEvent::RescaleUp),   false, 9.5f, 4.5f, 2.0f);
            yoga.addButton("APiv", kActBaseHost + static_cast<u32>(EditorHostEvent::AutoPivot),  false, 9.5f, 4.5f, 2.0f);
            yoga.endBox();
            yoga.endBox();

            const EntityId sel = scene.selectedEntity();
            if (sel.isValid() && scene.isAlive(sel)) {
                const u32 slot = scene.toDense(sel);
                const std::string& nm = scene.names()[slot];
                yoga.addText(truncateLabel(nm.empty() ? ("Entity #" + std::to_string(slot)) : nm, 30) +
                             (scene.selectedCount() > 1 ? (" (+" + std::to_string(scene.selectedCount() - 1) + ")") : ""),
                             FontKind::Sans, 10.5f, packRgba8(240, 246, 255, 255));

                Vec3d p{}, r{}, s{};
                readSelectedCoords(scene, gizmo.coordSpace(), gizmo.pivotEdit(), p, r, s);
                addNumericRow3("Pos", kPosX, kPosY, kPosZ, p, displayUnit_ == DisplayUnit::Millimeters ? "%.1f" : "%.2f");
                addNumericRow3("Rot", kRotX, kRotY, kRotZ, r, "%.1f");
                if (!gizmo.pivotEdit()) {
                    addNumericRow3("Scl", kSclX, kSclY, kSclZ, s, "%.2f");
                }
            } else {
                yoga.addText("No object selected (Click or BoxSel)", FontKind::Sans, 10.5f, mutedCol);
            }
        }

        // 2. Component Modeling Controls (when in Vertex / Edge / Polygon mode!)
        if (state.editMode != mesh_edit::EditMode::Object) {
            addDivider();
            BoxStyle cRow{};
            cRow.dir        = FlexDir::Row;
            cRow.align      = Align::Center;
            cRow.justify    = Justify::SpaceBetween;
            cRow.flexShrink = 0.0f;
            yoga.beginBox(cRow);
            yoga.addText(std::string("MOD (") + mesh_edit::editModeLabel(state.editMode) + ":" +
                         std::to_string(state.selectedCompCnt) + ")", FontKind::Sans, 10.0f, packRgba8(102, 224, 255, 255));
            BoxStyle cb{};
            cb.dir = FlexDir::Row;
            cb.gap = 2.5f;
            yoga.beginBox(cb);
            yoga.addButton("Extr", kActBaseHost + static_cast<u32>(EditorHostEvent::ComponentExtrude), state.selectedCompCnt > 0, 9.0f, 4.0f, 2.0f);
            yoga.addButton("Del",  kActBaseHost + static_cast<u32>(EditorHostEvent::ComponentDelete),  state.selectedCompCnt > 0, 9.0f, 4.0f, 2.0f);
            yoga.addButton("Hole", kActBaseHost + static_cast<u32>(EditorHostEvent::MeshCloseHole),    false, 9.0f, 4.0f, 2.0f);
            yoga.addButton("Brdg", kActBaseHost + static_cast<u32>(EditorHostEvent::MeshBridge),       false, 9.0f, 4.0f, 2.0f);
            yoga.endBox();
            yoga.endBox();

            BoxStyle cRow2{};
            cRow2.dir = FlexDir::Row; cRow2.gap = 2.5f; cRow2.flexShrink = 0.0f;
            yoga.beginBox(cRow2);
            yoga.addButton("Loop", kActBaseHost + static_cast<u32>(EditorHostEvent::MeshSelectLoop),      false, 9.0f, 4.0f, 2.0f);
            yoga.addButton("Isl",  kActBaseHost + static_cast<u32>(EditorHostEvent::MeshSelectIsland),    false, 9.0f, 4.0f, 2.0f);
            yoga.addButton("Soft", kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleSoftSelection), state.softSelection, 9.0f, 4.0f, 2.0f);
            yoga.addButton("Cut",  kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleMeshLineCut),   state.meshLineCutActive, 9.0f, 4.0f, 2.0f);
            if (state.editMode == mesh_edit::EditMode::Polygon) {
                yoga.addButton("Paint", kActBaseHost + static_cast<u32>(EditorHostEvent::MeshAssignFaceMaterial), state.selectedCompCnt > 0, 9.0f, 4.0f, 2.0f);
            }
            yoga.endBox();
            if (state.softSelection) {
                addPairField("SoftR", kSoftSelRadius, static_cast<f64>(state.softSelRadius) * displayUnitScale(displayUnit_), "%.2f", nullptr, 0, 0.0, "");
            }
        }

        // 3. Context-sensitive Generator / Parametric / Plant / Camera / Tag Inspector
        const EntityId sel = scene.selectedEntity();
        if (sel.isValid() && scene.isAlive(sel)) {
            const EntityKind k = scene.kinds()[scene.toDense(sel)];
            if (k == EntityKind::Instance) {
                addDivider();
                const auto* ip = scene.instanceParams(sel);
                BoxStyle gr{};
                gr.dir = FlexDir::Row; gr.align = Align::Center; gr.justify = Justify::SpaceBetween; gr.flexShrink = 0.0f;
                yoga.beginBox(gr);
                yoga.addText("INSTANCE", FontKind::Sans, 10.0f, badgeColorForKind(k));
                BoxStyle ib{}; ib.dir = FlexDir::Row; ib.gap = 3.0f;
                yoga.beginBox(ib);
                yoga.addButton("LinkFile", kActBaseHost + static_cast<u32>(EditorHostEvent::LinkExternalInstanceFile), ip && !ip->externalFile.empty(), 9.0f, 4.5f, 2.0f);
                if (ip && !ip->externalFile.empty()) {
                    yoga.addButton("Rld", kActBaseHost + static_cast<u32>(EditorHostEvent::ReloadExternalInstances), false, 9.0f, 4.0f, 2.0f);
                }
                yoga.addButton("Bake", kActBaseHost + static_cast<u32>(EditorHostEvent::ConnectOrMakeEditable), false, 9.0f, 4.0f, 2.0f);
                yoga.endBox();
                yoga.endBox();
                if (ip && !ip->externalFile.empty()) {
                    yoga.addText("File: " + truncateLabel(std::filesystem::path(ip->externalFile).filename().string(), 28), FontKind::Mono, 9.0f, textCol);
                } else if (ip && ip->sourceGuid.isValid()) {
                    const EntityId sid = scene.findByGuid(ip->sourceGuid);
                    const std::string sn = (sid.isValid() && scene.isAlive(sid)) ? scene.names()[scene.toDense(sid)] : "Missing";
                    yoga.addText("Source: " + truncateLabel(sn, 24), FontKind::Sans, 9.5f, mutedCol);
                }
            } else if (k == EntityKind::Symmetry) {
                addDivider();
                const auto* sp = scene.symmetryParams(sel);
                BoxStyle gr{};
                gr.dir = FlexDir::Row; gr.align = Align::Center; gr.gap = 3.0f; gr.flexShrink = 0.0f;
                yoga.beginBox(gr);
                yoga.addText("SYM", FontKind::Sans, 10.0f, badgeColorForKind(k));
                yoga.addButton("X", kActSymToggleX, sp && sp->axisX, 9.5f, 5.0f, 2.0f);
                yoga.addButton("Y", kActSymToggleY, sp && sp->axisY, 9.5f, 5.0f, 2.0f);
                yoga.addButton("Z", kActSymToggleZ, sp && sp->axisZ, 9.5f, 5.0f, 2.0f);
                yoga.addButton((sp && sp->keepOriginal) ? "Keep" : "Mirr", kActSymKeepToggle, sp && sp->keepOriginal, 9.5f, 4.5f, 2.0f);
                yoga.addButton("Bake", kActBaseHost + static_cast<u32>(EditorHostEvent::ConnectOrMakeEditable), false, 9.5f, 4.5f, 2.0f);
                yoga.endBox();
            } else if (k == EntityKind::Cloner) {
                addDivider();
                const auto* cp = scene.clonerParams(sel);
                const char* mNames[4] = {"Grid", "Linear", "Radial", "Surface"};
                const u32 mi = cp ? std::min<u32>(static_cast<u32>(cp->mode), 3u) : 0u;
                BoxStyle gr{};
                gr.dir = FlexDir::Row; gr.align = Align::Center; gr.gap = 3.0f; gr.flexShrink = 0.0f;
                yoga.beginBox(gr);
                yoga.addText("CLN", FontKind::Sans, 10.0f, badgeColorForKind(k));
                yoga.addButton(mNames[mi], kActClnModeCycle, true, 9.5f, 4.5f, 2.0f);
                yoga.addButton("-", kActClnCountDec, false, 9.5f, 4.0f, 2.0f);
                yoga.addText(std::to_string(cp ? cp->countX : 3u), FontKind::Mono, 10.0f, textCol);
                yoga.addButton("+", kActClnCountInc, false, 9.5f, 4.0f, 2.0f);
                if (cp && cp->mode == ClonerMode::Surface) {
                    yoga.addButton("Tgt", kActClnSetSurfaceTgt, cp->targetGuid.isValid(), 9.0f, 4.0f, 2.0f);
                } else {
                    const bool hasRand = cp && (cp->randomPos.x > 0.0 || cp->randomAngleDeg.y > 0.0);
                    yoga.addButton("Rnd", kActClnRandToggle, hasRand, 9.5f, 4.0f, 2.0f);
                }
                yoga.addButton("Bake", kActBaseHost + static_cast<u32>(EditorHostEvent::ConnectOrMakeEditable), false, 9.5f, 4.0f, 2.0f);
                yoga.endBox();
                if (cp) {
                    const f64 sc = displayUnitScale(displayUnit_);
                    if (cp->mode == ClonerMode::Grid) {
                        addPairField("CntY", kClnCountY, static_cast<f64>(cp->countY), "%.0f", "CntZ", kClnCountZ, static_cast<f64>(cp->countZ), "%.0f");
                        addPairField("SpcX", kClnSpace,  cp->spacing.x * sc, "%.2f", "SpcZ", kClnSpaceZ, cp->spacing.z * sc, "%.2f");
                    } else if (cp->mode == ClonerMode::Radial) {
                        addPairField("Rad", kClnSpace, cp->radius * sc, "%.2f", "Seed", kClnSeed, static_cast<f64>(cp->seed), "%.0f");
                    } else if (cp->mode == ClonerMode::Surface) {
                        std::string tn = "None";
                        if (cp->targetGuid.isValid()) {
                            EntityId tid = scene.findByGuid(cp->targetGuid);
                            if (tid.isValid() && scene.isAlive(tid)) tn = scene.names()[scene.toDense(tid)];
                        }
                        yoga.addText("Surface: " + truncateLabel(tn, 20), FontKind::Sans, 9.0f, mutedCol);
                        addPairField("RndA", kClnRandAng, cp->randomAngleDeg.y, "%.0f", "Seed", kClnSeed, static_cast<f64>(cp->seed), "%.0f");
                    } else {
                        addPairField("SpcX", kClnSpace, cp->spacing.x * sc, "%.2f", "SpcY", kClnSpaceY, cp->spacing.y * sc, "%.2f");
                    }
                    if (cp->mode != ClonerMode::Surface) {
                        addPairField("RndP", kClnRandPos, cp->randomPos.x * sc, "%.2f", "RndA", kClnRandAng, cp->randomAngleDeg.y, "%.0f");
                    }
                }
            } else if (k == EntityKind::Light) {
                addDivider();
                const auto* lp = scene.lightParams(sel);
                BoxStyle gr{};
                gr.dir = FlexDir::Row; gr.align = Align::Center; gr.justify = Justify::SpaceBetween; gr.flexShrink = 0.0f;
                yoga.beginBox(gr);
                yoga.addText("SCENE LIGHT", FontKind::Sans, 10.0f, badgeColorForKind(k));
                BoxStyle lb{}; lb.dir = FlexDir::Row; lb.gap = 3.0f;
                yoga.beginBox(lb);
                yoga.addButton((lp && lp->kind == LightKind::Point) ? "Point" : "Dir", kActLightKindCycle, true, 9.5f, 5.0f, 2.0f);
                yoga.addButton("Hlpr", kActLightHelperTog, !lp || lp->showHelper, 9.5f, 4.5f, 2.0f);
                yoga.endBox();
                yoga.endBox();
                if (lp) {
                    addPairField("Int", kLightInt, lp->intensity, "%.2f", "Rad", kLightRad, lp->radius, "%.2f");
                    addNumericRow3("RGB", kLightColR, kLightColG, kLightColB, {lp->color.x, lp->color.y, lp->color.z}, "%.2f");
                }
            } else if (k == EntityKind::Camera) {
                addDivider();
                const auto* cp = scene.cameraParams(sel);
                BoxStyle gr{};
                gr.dir = FlexDir::Row; gr.align = Align::Center; gr.justify = Justify::SpaceBetween; gr.flexShrink = 0.0f;
                yoga.beginBox(gr);
                yoga.addText("CAMERA", FontKind::Sans, 10.0f, badgeColorForKind(k));
                BoxStyle cb{}; cb.dir = FlexDir::Row; cb.gap = 3.0f;
                yoga.beginBox(cb);
                yoga.addButton(state.lookThroughCamera ? "ExitCam" : "Look", kActBaseHost + static_cast<u32>(EditorHostEvent::CameraToggleLookThrough), state.lookThroughCamera, 9.0f, 4.5f, 2.0f);
                yoga.addButton("PNG", kActBaseHost + static_cast<u32>(EditorHostEvent::CameraRenderPng), false, 9.0f, 4.5f, 2.0f);
                yoga.addButton((cp && !cp->usePathTracer) ? "VP" : "PT", kActCamRendererTog, !cp || cp->usePathTracer, 9.0f, 4.0f, 2.0f);
                yoga.addButton("RT", kActCamRealtimeTog, !cp || cp->realtime, 9.0f, 4.0f, 2.0f);
                yoga.endBox();
                yoga.endBox();
                if (cp) {
                    addPairField("FOV", kCamFov, cp->fovDeg, "%.1f", "Spp", kCamSamples, static_cast<f64>(cp->samples), "%.0f");
                    addPairField("ResX", kCamResX, static_cast<f64>(cp->resX), "%.0f", "ResY", kCamResY, static_cast<f64>(cp->resY), "%.0f");
                    BoxStyle er{}; er.dir = FlexDir::Row; er.align = Align::Center; er.gap = 3.0f; er.flexShrink = 0.0f;
                    yoga.beginBox(er);
                    const char* envLbl = (state.envMode == 1u) ? "Env:Off" : ((state.envMode == 2u) ? "Env:HDRI" : "Env:Def");
                    yoga.addButton(envLbl, kActBaseHost + static_cast<u32>(EditorHostEvent::CycleEnvironmentMode), state.envMode == 2u, 9.0f, 4.5f, 2.0f);
                    yoga.addButton("+HDRI", kActBaseHost + static_cast<u32>(EditorHostEvent::LoadEnvironmentHdri), state.envMode == 2u, 9.0f, 4.5f, 2.0f);
                    yoga.addButton("NavRT", kActCamNavRtTog, cp->realtimeDuringNav, 9.0f, 4.0f, 2.0f);
                    yoga.endBox();
                }
            } else if (k == EntityKind::Target) {
                addDivider();
                const auto* tp = scene.targetParams(sel);
                std::string tgtNm = "None";
                if (tp && tp->targetGuid.isValid()) {
                    const EntityId tid = scene.findByGuid(tp->targetGuid);
                    if (tid.isValid() && scene.isAlive(tid)) tgtNm = scene.names()[scene.toDense(tid)];
                }
                yoga.addText("TARGET (+X Aim) -> " + truncateLabel(tgtNm, 16), FontKind::Sans, 10.0f, badgeColorForKind(k));
            } else if (k == EntityKind::Spline || k == EntityKind::SplinePatch) {
                addDivider();
                const auto* sd = scene.splineData(sel);
                const auto* sp = scene.splinePatchParams(sel);
                const bool isPatch = (k == EntityKind::SplinePatch) || (sd && sd->isSurfacePatch);
                const SplinePatchMode pm = sp ? sp->mode : (sd ? sd->patchMode : SplinePatchMode::Cad);
                const u32 sub = sp ? sp->subdiv : (sd ? sd->subdiv : 6u);
                const bool lod = sp ? sp->autoLod : (sd ? sd->autoLod : true);
                const auto* ph = scene.physicsTag(sel);

                BoxStyle gr{};
                gr.dir = FlexDir::Row; gr.align = Align::Center; gr.gap = 2.5f; gr.flexShrink = 0.0f;
                yoga.beginBox(gr);
                yoga.addText(k == EntityKind::SplinePatch ? "PATCH" : "SPL", FontKind::Sans, 9.5f, badgeColorForKind(k));
                if (k == EntityKind::Spline) {
                    yoga.addButton(isPatch ? "Patch" : "Curve", kActSplinePatchTog, isPatch, 9.0f, 4.0f, 2.0f);
                }
                if (isPatch) {
                    yoga.addButton(pm == SplinePatchMode::Organic ? "Org" : "CAD", kActSplineModeTog, pm == SplinePatchMode::Organic, 9.0f, 4.0f, 2.0f);
                    yoga.addButton("-", kActSplineSubDec, false, 9.0f, 3.5f, 2.0f);
                    yoga.addText("N=" + std::to_string(sub), FontKind::Mono, 9.0f, textCol);
                    yoga.addButton("+", kActSplineSubInc, false, 9.0f, 3.5f, 2.0f);
                    yoga.addButton("LOD", kActSplineLodTog, lod, 9.0f, 3.5f, 2.0f);
                }
                yoga.addButton("Phys", kActPhysicsToggle, ph && ph->enabled, 9.0f, 3.5f, 2.0f);
                if (ph && ph->enabled) yoga.addButton("Rst", kActPhysicsReset, false, 9.0f, 3.5f, 2.0f);
                yoga.endBox();

                BoxStyle gr2{};
                gr2.dir = FlexDir::Row; gr2.align = Align::Center; gr2.gap = 2.5f; gr2.flexShrink = 0.0f;
                yoga.beginBox(gr2);
                yoga.addButton("Smth",  kActBaseHost + static_cast<u32>(EditorHostEvent::SplineToggleSmooth), false, 8.5f, 3.0f, 2.0f);
                yoga.addButton("Eq",    kActBaseHost + static_cast<u32>(EditorHostEvent::SplineEqualHandles), false, 8.5f, 3.0f, 2.0f);
                yoga.addButton("Hrd",   kActBaseHost + static_cast<u32>(EditorHostEvent::SplineHardHandles),  false, 8.5f, 3.0f, 2.0f);
                yoga.addButton("Splt",  kActBaseHost + static_cast<u32>(EditorHostEvent::SplineSubdivideSeg), false, 8.5f, 3.0f, 2.0f);
                yoga.addButton("Ext",   kActBaseHost + static_cast<u32>(EditorHostEvent::SplineExtrudeSeg),   false, 8.5f, 3.0f, 2.0f);
                yoga.addButton("Out",   kActBaseHost + static_cast<u32>(EditorHostEvent::SplineOutline),      false, 8.5f, 3.0f, 2.0f);
                yoga.addButton("Bvl",   kActBaseHost + static_cast<u32>(EditorHostEvent::SplineBevel),        false, 8.5f, 3.0f, 2.0f);
                yoga.addButton("Brd",   kActBaseHost + static_cast<u32>(EditorHostEvent::SplineToggleBorder), false, 8.5f, 3.0f, 2.0f);
                yoga.addButton("SCut",  kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleSplineLineCut), state.splineLineCutActive, 8.5f, 3.0f, 2.0f);
                yoga.endBox();
            } else if (k == EntityKind::Extrude) {
                addDivider();
                const auto* ep = scene.extrudeParams(sel);
                BoxStyle gr{};
                gr.dir = FlexDir::Row; gr.align = Align::Center; gr.justify = Justify::SpaceBetween; gr.flexShrink = 0.0f;
                yoga.beginBox(gr);
                yoga.addText("EXTRUDE", FontKind::Sans, 10.5f, badgeColorForKind(k));
                BoxStyle eb{}; eb.dir = FlexDir::Row; eb.gap = 3.0f;
                yoga.beginBox(eb);
                yoga.addButton((ep && ep->capStart && ep->capEnd) ? "Caps:On" : "Caps:Off", kActExtCapsToggle, ep && ep->capStart && ep->capEnd, 9.5f, 5.0f, 2.0f);
                yoga.addButton("Bake", kActBaseHost + static_cast<u32>(EditorHostEvent::ConnectOrMakeEditable), false, 9.5f, 5.0f, 2.0f);
                yoga.endBox();
                yoga.endBox();
                if (ep) {
                    const f64 sc = displayUnitScale(displayUnit_);
                    addPairField("Depth", kExtDepth, ep->depth * sc, "%.2f", "Bevel", kExtBevel, ep->bevelSize * sc, "%.3f");
                }
            } else if (k == EntityKind::Lathe) {
                addDivider();
                const auto* lp = scene.latheParams(sel);
                const char* axL[3] = {"Axis:X", "Axis:Y", "Axis:Z"};
                BoxStyle gr{};
                gr.dir = FlexDir::Row; gr.align = Align::Center; gr.gap = 3.0f; gr.flexShrink = 0.0f;
                yoga.beginBox(gr);
                yoga.addText("LATHE", FontKind::Sans, 10.0f, badgeColorForKind(k));
                yoga.addButton(axL[lp ? std::min<u8>(lp->axis, 2) : 1], kActLatAxisCycle, true, 9.5f, 4.5f, 2.0f);
                yoga.addButton("-", kActLatSegsDec, false, 9.5f, 4.0f, 2.0f);
                yoga.addText(std::to_string(lp ? lp->segments : 32u), FontKind::Mono, 9.5f, textCol);
                yoga.addButton("+", kActLatSegsInc, false, 9.5f, 4.0f, 2.0f);
                yoga.addButton("Bake", kActBaseHost + static_cast<u32>(EditorHostEvent::ConnectOrMakeEditable), false, 9.5f, 4.5f, 2.0f);
                yoga.endBox();
                if (lp) addPairField("Angle", kLatAngle, lp->angleDeg, "%.1f", nullptr, 0, 0.0, "");
            } else if (k == EntityKind::Sweep) {
                addDivider();
                const auto* sp = scene.sweepParams(sel);
                BoxStyle gr{};
                gr.dir = FlexDir::Row; gr.align = Align::Center; gr.justify = Justify::SpaceBetween; gr.flexShrink = 0.0f;
                yoga.beginBox(gr);
                yoga.addText("SWEEP (RMF)", FontKind::Sans, 10.5f, badgeColorForKind(k));
                yoga.addButton("Bake", kActBaseHost + static_cast<u32>(EditorHostEvent::ConnectOrMakeEditable), false, 9.5f, 5.0f, 2.0f);
                yoga.endBox();
                if (sp) addPairField("Twist", kSwpTwist, sp->twistDeg, "%.1f", "EndScl", kSwpScale, sp->scaleEnd, "%.2f");
            } else if (k == EntityKind::Boolean) {
                addDivider();
                const auto* bp = scene.booleanParams(sel);
                BoxStyle gr{};
                gr.dir = FlexDir::Row; gr.align = Align::Center; gr.justify = Justify::SpaceBetween; gr.flexShrink = 0.0f;
                yoga.beginBox(gr);
                yoga.addText("BOOLEAN", FontKind::Sans, 10.5f, badgeColorForKind(k));
                BoxStyle bb{}; bb.dir = FlexDir::Row; bb.gap = 3.0f;
                yoga.beginBox(bb);
                yoga.addButton(cad::booleanOpLabel(bp ? bp->op : cad::BooleanOp::Subtract), kActBoolOpCycle, true, 9.5f, 6.0f, 2.0f);
                yoga.addButton("Bake", kActBaseHost + static_cast<u32>(EditorHostEvent::ConnectOrMakeEditable), false, 9.5f, 5.0f, 2.0f);
                yoga.endBox();
                yoga.endBox();
            } else if (k == EntityKind::Unite) {
                addDivider();
                const auto* up = scene.uniteParams(sel);
                BoxStyle gr{};
                gr.dir = FlexDir::Row; gr.align = Align::Center; gr.gap = 3.0f; gr.flexShrink = 0.0f;
                yoga.beginBox(gr);
                yoga.addText("UNITE", FontKind::Sans, 10.0f, badgeColorForKind(k));
                yoga.addButton("-", kActUniteResDec, false, 9.5f, 4.0f, 2.0f);
                yoga.addText("R" + std::to_string(up ? up->resolution : 48u), FontKind::Mono, 9.5f, textCol);
                yoga.addButton("+", kActUniteResInc, false, 9.5f, 4.0f, 2.0f);
                yoga.addButton("Fast", kActUniteFastTog, up && up->fast, 9.5f, 4.0f, 2.0f);
                yoga.addButton("Bake", kActBaseHost + static_cast<u32>(EditorHostEvent::ConnectOrMakeEditable), false, 9.5f, 4.5f, 2.0f);
                yoga.endBox();
                if (up) addPairField("Smooth", kUniteSmooth, up->smoothing * displayUnitScale(displayUnit_), "%.3f", nullptr, 0, 0.0, "");
            } else if (k == EntityKind::ParamSolid) {
                addDivider();
                const auto* pd = scene.paramSolidDesc(sel);
                BoxStyle gr{};
                gr.dir = FlexDir::Row; gr.align = Align::Center; gr.justify = Justify::SpaceBetween; gr.flexShrink = 0.0f;
                yoga.beginBox(gr);
                yoga.addText("PARAM SOLID", FontKind::Sans, 10.0f, badgeColorForKind(k));
                BoxStyle pb{}; pb.dir = FlexDir::Row; pb.gap = 3.0f;
                yoga.beginBox(pb);
                if (pd && (pd->shape == SplineShapeType::Bolt || pd->shape == SplineShapeType::Nut || pd->shape == SplineShapeType::Washer)) {
                    yoga.addButton(pd->hardwareSize, kActParamHwSizeCyc, true, 9.0f, 4.0f, 2.0f);
                    yoga.addButton(truncateLabel(pd->hardwareType, 8), kActParamHwTypeCyc, false, 9.0f, 4.0f, 2.0f);
                }
                yoga.addButton("Bake(C)", kActBaseHost + static_cast<u32>(EditorHostEvent::ConnectOrMakeEditable), false, 9.0f, 4.5f, 2.0f);
                yoga.endBox();
                yoga.endBox();
                if (pd) {
                    const f64 sc = displayUnitScale(displayUnit_);
                    if (pd->shape == SplineShapeType::Bolt) {
                        addPairField("Len", kParamDim1, pd->boltLength * sc, "%.2f", nullptr, 0, 0.0, "");
                    } else if (pd->shape == SplineShapeType::Cube) {
                        addPairField("SizeX", kParamDim1, pd->sizeX * sc, "%.2f", "SizeY", kParamDim2, pd->sizeY * sc, "%.2f");
                        addPairField("SizeZ", kParamDim3, pd->sizeZ * sc, "%.2f", nullptr, 0, 0.0, "");
                    } else if (pd->shape == SplineShapeType::Tube) {
                        addPairField("OutD", kParamDim1, pd->outerDiameter * sc, "%.2f", "Hgt", kParamDim2, pd->height * sc, "%.2f");
                        addPairField("InD",  kParamDim3, pd->innerDiameter * sc, "%.2f", nullptr, 0, 0.0, "");
                    } else if (pd->shape == SplineShapeType::Capsule) {
                        addPairField("Diam", kParamDim1, pd->diameter * sc, "%.2f", "TotH", kParamDim2, pd->totalHeight * sc, "%.2f");
                    } else if (pd->shape != SplineShapeType::Nut && pd->shape != SplineShapeType::Washer) {
                        addPairField("Diam", kParamDim1, pd->diameter * sc, "%.2f", "Height", kParamDim2, pd->height * sc, "%.2f");
                    }
                }
            } else if (k == EntityKind::ParamSpline) {
                addDivider();
                const auto* ps = scene.paramSplineDesc(sel);
                BoxStyle gr{};
                gr.dir = FlexDir::Row; gr.align = Align::Center; gr.justify = Justify::SpaceBetween; gr.flexShrink = 0.0f;
                yoga.beginBox(gr);
                yoga.addText("PARAM SPLINE", FontKind::Sans, 10.0f, badgeColorForKind(k));
                BoxStyle sb{}; sb.dir = FlexDir::Row; sb.gap = 3.0f;
                yoga.beginBox(sb);
                if (ps && ps->shape == SplineShapeType::Pulley) {
                    yoga.addButton(ps->pulleyProfile, kActParamPulleyCyc, true, 9.0f, 4.5f, 2.0f);
                }
                yoga.addButton("Bake(C)", kActBaseHost + static_cast<u32>(EditorHostEvent::ConnectOrMakeEditable), false, 9.0f, 4.5f, 2.0f);
                yoga.endBox();
                yoga.endBox();
                if (ps) {
                    const f64 sc = displayUnitScale(displayUnit_);
                    if (ps->shape == SplineShapeType::Gear || ps->shape == SplineShapeType::Pulley) {
                        addPairField("Teeth", kParamDim1, static_cast<f64>(ps->teeth), "%.0f", "Mod", kParamDim2, ps->moduleMm, "%.1f");
                        addPairField("Bore",  kParamDim3, ps->boreDiameter * sc, "%.3f", nullptr, 0, 0.0, "");
                    } else if (ps->shape == SplineShapeType::Helix) {
                        addPairField("Turns", kParamDim1, ps->turns, "%.1f", "Pitch", kParamDim2, ps->pitch * sc, "%.2f");
                        addPairField("Diam",  kParamDim3, ps->startDiameter * sc, "%.2f", nullptr, 0, 0.0, "");
                    } else if (ps->shape == SplineShapeType::Polyhedron) {
                        addPairField("Diam", kParamDim1, ps->diameter * sc, "%.2f", "Sides", kParamDim2, static_cast<f64>(ps->faces), "%.0f");
                    } else if (ps->shape == SplineShapeType::Square) {
                        addPairField("Side1", kParamDim1, ps->side1 * sc, "%.2f", "Side2", kParamDim2, ps->side2 * sc, "%.2f");
                    } else if (ps->shape == SplineShapeType::Text) {
                        const bool isEdTxt = (textEditMode_ == TextEditMode::ParamSplineText && textEditEntity_ == sel);
                        BoxStyle tb{};
                        tb.dir = FlexDir::Row; tb.align = Align::Center; tb.justify = Justify::SpaceBetween;
                        tb.padX = 5.0f; tb.padY = 2.5f; tb.flexShrink = 0.0f; tb.radiusDip = 4.0f; tb.borderWidth = 1.0f;
                        tb.bgColor = isEdTxt ? packRgba8(24, 48, 68, 245) : packRgba8(28, 32, 40, 220);
                        tb.borderColor = isEdTxt ? packRgba8(92, 196, 255, 255) : packRgba8(62, 70, 84, 190);
                        tb.interactive = true; tb.blocksViewportInput = true;
                        yoga.beginBox(tb, kActParamTextEdit);
                        yoga.addText("Text:", FontKind::Sans, 9.5f, mutedCol);
                        yoga.addText(truncateLabel(isEdTxt ? (textEditBuffer_ + "_") : ps->text, 18), FontKind::Mono, 9.5f, textCol);
                        yoga.endBox();
                        addPairField("Height", kParamDim1, ps->textHeight * sc, "%.2f", nullptr, 0, 0.0, "");
                    } else {
                        addPairField("Diam", kParamDim1, ps->diameter * sc, "%.2f", nullptr, 0, 0.0, "");
                    }
                }
            } else if (k == EntityKind::Plant) {
                addDivider();
                const auto* pp = scene.plantParams(sel);
                BoxStyle gr{};
                gr.dir = FlexDir::Row; gr.align = Align::Center; gr.gap = 3.0f; gr.flexShrink = 0.0f;
                yoga.beginBox(gr);
                yoga.addText("PLANT", FontKind::Sans, 10.0f, badgeColorForKind(k));
                yoga.addButton(pp ? plants::plantPresetDisplayName(pp->preset) : "Oak", kActPlantPresetNext, true, 9.5f, 5.0f, 2.0f);
                yoga.addButton("S-", kActPlantSeedDec, false, 9.0f, 3.5f, 2.0f);
                yoga.addButton("S+", kActPlantSeedInc, false, 9.0f, 3.5f, 2.0f);
                yoga.addButton("Bake", kActBaseHost + static_cast<u32>(EditorHostEvent::ConnectOrMakeEditable), false, 9.5f, 4.5f, 2.0f);
                yoga.endBox();
                if (pp) addPairField("Grow%", kPlantGrowth, pp->growth, "%.0f", "Dens%", kPlantDensity, pp->density, "%.0f");
            } else if (k == EntityKind::Mesh) {
                addDivider();
                BoxStyle mr{};
                mr.dir = FlexDir::Row; mr.align = Align::Center; mr.gap = 2.0f; mr.flexShrink = 0.0f;
                yoga.beginBox(mr);
                yoga.addButton("Retop",  kActBaseHost + static_cast<u32>(EditorHostEvent::MeshRetopoQem),       false, 8.5f, 3.0f, 2.0f);
                yoga.addButton("Remsh",  kActBaseHost + static_cast<u32>(EditorHostEvent::MeshIsotropicRemesh), false, 8.5f, 3.0f, 2.0f);
                yoga.addButton("Subd",   kActBaseHost + static_cast<u32>(EditorHostEvent::MeshSubdivide),       false, 8.5f, 3.0f, 2.0f);
                yoga.addButton("Smth",   kActBaseHost + static_cast<u32>(EditorHostEvent::MeshTaubinSmooth),    false, 8.5f, 3.0f, 2.0f);
                yoga.addButton("Slice",  kActBaseHost + static_cast<u32>(EditorHostEvent::MeshSlicePlane),      false, 8.5f, 3.0f, 2.0f);
                yoga.addButton("ToPat",  kActBaseHost + static_cast<u32>(EditorHostEvent::ConvertToSplinePatch),false, 8.5f, 3.0f, 2.0f);
                yoga.endBox();
                addPairField("Crease", kMeshCreaseDeg, static_cast<f64>(state.selectedCreaseDeg), "%.0f", nullptr, 0, 0.0, "");
            }

            // Live Morph & Curvature Tag Strip on Mesh/Spline/SplinePatch
            if (k == EntityKind::Mesh || k == EntityKind::Spline || k == EntityKind::SplinePatch) {
                const auto* mt = scene.morphTag(sel);
                const auto* ct = scene.curvatureTag(sel);
                BoxStyle tr{};
                tr.dir = FlexDir::Row; tr.align = Align::Center; tr.gap = 3.0f; tr.flexShrink = 0.0f;
                yoga.beginBox(tr);
                yoga.addButton(mt ? "Morph+" : "+Morph", kActBaseHost + static_cast<u32>(EditorHostEvent::MorphAddTag), mt != nullptr, 9.0f, 4.0f, 2.0f);
                if (mt) {
                    yoga.addButton("CapPose", kActBaseHost + static_cast<u32>(EditorHostEvent::MorphCapturePose), false, 9.0f, 4.0f, 2.0f);
                }
                if (k == EntityKind::Mesh) {
                    yoga.addButton((ct && ct->retopology) ? "CRetop:On" : "CRetop", kActCurvRetopoTog, ct && ct->retopology, 9.0f, 4.0f, 2.0f);
                    if (ct) {
                        yoga.addButton(ct->mode == CurvatureMode::Gaussian ? "Gauss" : "Bend", kActCurvModeTog, ct->mode == CurvatureMode::Gaussian, 9.0f, 4.0f, 2.0f);
                    }
                }
                yoga.endBox();
                if ((mt && !mt->poses.empty()) || (ct && ct->retopology)) {
                    addPairField((mt && !mt->poses.empty()) ? "Morph%" : nullptr, kMorphWeight,
                                 (mt && !mt->poses.empty()) ? mt->poses[0].weight : 0.0, "%.0f",
                                 (ct && ct->retopology) ? "CAng" : nullptr, kCurvAngle,
                                 (ct && ct->retopology) ? ct->angleDeg : 10.0, "%.1f");
                }
            }
        }

        addDivider();

        // 4. Complete 20-Parameter + 8-Map-Slot Material Editor (with Rename / Dup / Del / Clear Map!)
        {
            const auto& mats = scene.materials();
            if (!mats.empty() && activeMaterial_ < mats.size()) {
                const MaterialRecord& m = mats[activeMaterial_];
                const bool isRenamingMat = (textEditMode_ == TextEditMode::RenameMaterial);
                BoxStyle mh{};
                mh.dir = FlexDir::Row; mh.align = Align::Center; mh.justify = Justify::SpaceBetween; mh.flexShrink = 0.0f;
                yoga.beginBox(mh);

                BoxStyle nameBtn{};
                nameBtn.padX = 3.0f; nameBtn.padY = 1.5f; nameBtn.radiusDip = 3.0f;
                nameBtn.interactive = true; nameBtn.blocksViewportInput = true;
                if (isRenamingMat) {
                    nameBtn.bgColor = packRgba8(24, 48, 68, 245);
                    nameBtn.borderWidth = 1.0f;
                    nameBtn.borderColor = packRgba8(92, 196, 255, 255);
                }
                yoga.beginBox(nameBtn, kActMatRename);
                yoga.addText(isRenamingMat ? (textEditBuffer_ + "_") : ("MAT: " + truncateLabel(m.name, 13)),
                             FontKind::Sans, 10.0f, isRenamingMat ? packRgba8(255, 255, 255, 255) : headerCol);
                yoga.endBox();

                BoxStyle mb{}; mb.dir = FlexDir::Row; mb.gap = 2.5f;
                yoga.beginBox(mb);
                yoga.addButton("Dup",  kActMatDup,       false,            8.5f, 3.5f, 2.0f);
                yoga.addButton("Del",  kActMatDel,       false,            8.5f, 3.5f, 2.0f);
                yoga.addButton("More", kActToggleMatAdv, showMatAdvanced_, 8.5f, 3.5f, 2.0f);
                yoga.endBox();
                yoga.endBox();

                addPairField("Hue",   kMatHue,   m.h,     "%.0f", "Sat",   kMatSat,   m.s,     "%.0f");
                addPairField("Light", kMatLit,   m.l,     "%.0f", "Emm",   kMatEmm,   m.emm,   "%.0f");
                addPairField("Rough", kMatRough, m.rough, "%.0f", "Metal", kMatMetal, m.metal, "%.0f");
                addPairField("Opac",  kMatOpac,  m.opac,  "%.0f", "Bump",  kMatBump,  m.bump,  "%.0f");
                addPairField("IOR",   kMatIor,   m.ior,   "%.2f", "SSS",   kMatSss,   m.sss,   "%.0f");

                if (showMatAdvanced_) {
                    addPairField("SSSR",  kMatSssRad,   m.sssRadius,   "%.2f", "AO%",   kMatAoStr,  m.aoStrength, "%.0f");
                    addPairField("Cut%",  kMatAlphaCut, m.alphaCutoff, "%.0f", "HtBmp", kMatHtBump, m.heightBump, "%.0f");
                    const char* aModes[4] = {"A:Auto", "A:Opaq", "A:Mask", "A:Blnd"};
                    const char* chNames[5] = {"R", "G", "B", "A", "LA"};
                    BoxStyle advRow{};
                    advRow.dir = FlexDir::Row; advRow.gap = 2.5f; advRow.flexShrink = 0.0f;
                    yoga.beginBox(advRow);
                    yoga.addButton(aModes[std::min(m.alphaMode, 3u)], kActMatAlphaMode, m.alphaMode != 0, 8.5f, 3.5f, 2.0f);
                    yoga.addButton(m.normalY < 0.0 ? "-Y" : "+Y",     kActMatNormalY,   m.normalY < 0.0,  8.5f, 3.5f, 2.0f);
                    yoga.addButton(std::string("Op:") + chNames[std::min(m.opacityChannel, 4u)], kActMatChOpac,  false, 8.0f, 3.0f, 2.0f);
                    yoga.addButton(std::string("Rg:") + chNames[std::min(m.roughChannel,   4u)], kActMatChRough, false, 8.0f, 3.0f, 2.0f);
                    yoga.addButton(std::string("Mt:") + chNames[std::min(m.metalChannel,   4u)], kActMatChMetal, false, 8.0f, 3.0f, 2.0f);
                    yoga.addButton(std::string("Ao:") + chNames[std::min(m.aoChannel,      4u)], kActMatChAo,    false, 8.0f, 3.0f, 2.0f);
                    yoga.endBox();
                }

                // All 8 Canonical Frame Texture Map Slots + Load / Clear
                static const char* kSlotLbl[8] = {"Col", "Opa", "Emm", "MR", "Rgh", "Mtl", "Nrm", "AO"};
                BoxStyle mapRow{};
                mapRow.dir = FlexDir::Row; mapRow.gap = 2.0f; mapRow.flexShrink = 0.0f;
                yoga.beginBox(mapRow);
                for (u32 s = 0; s < 8; ++s) {
                    const bool isCur = (activeMapSlot_ == s);
                    const bool bound = (m.mapAssets[s] != kInvalidU32);
                    std::string lbl = std::string(kSlotLbl[s]) + (bound ? "*" : "");
                    yoga.addButton(lbl, kActMatSlotBase + s, isCur, 8.0f, 2.5f, 2.0f);
                }
                yoga.endBox();

                BoxStyle mapAct{};
                mapAct.dir = FlexDir::Row; mapAct.align = Align::Center; mapAct.justify = Justify::SpaceBetween; mapAct.flexShrink = 0.0f;
                yoga.beginBox(mapAct);
                const bool curBound = (m.mapAssets[activeMapSlot_] != kInvalidU32);
                yoga.addText(std::string("Map[") + kSlotLbl[activeMapSlot_] + "]: " + (curBound ? "Bound" : "Empty"),
                             FontKind::Mono, 8.5f, curBound ? packRgba8(112, 232, 178, 255) : mutedCol);
                BoxStyle mab{}; mab.dir = FlexDir::Row; mab.gap = 3.0f;
                yoga.beginBox(mab);
                yoga.addButton("+Load", kActBaseHost + static_cast<u32>(EditorHostEvent::LoadMaterialMap), curBound, 8.5f, 4.0f, 2.0f);
                if (curBound) yoga.addButton("Clr", kActMatClearMap, false, 8.5f, 4.0f, 2.0f);
                yoga.endBox();
                yoga.endBox();
            } else {
                yoga.addText("MATERIAL: Inline Scene Colors", FontKind::Sans, 10.5f, mutedCol);
            }
        }

        addDivider();

        // 5. Compact GPU Telemetry
        {
            yoga.addText(truncateLabel(adapterName, 34), FontKind::Sans, 10.5f, packRgba8(230, 238, 248, 255));
            yoga.addText("FPS: " + fmtF(state.smoothedFps, "%.1f") + "   GPU: " + fmtF(profiler.totalGpuMs()) + " ms",
                         FontKind::Mono, 10.5f, packRgba8(116, 236, 178, 255));
            const u32 drawn = cullStats.pass1Instances + cullStats.pass2Instances;
            const f32 cullPct = cullStats.totalInstances > 0
                                    ? (100.0f * (1.0f - static_cast<f32>(drawn) / static_cast<f32>(cullStats.totalInstances)))
                                    : 0.0f;
            yoga.addText("Drawn: " + fmtNum(drawn) + " (" + fmtF(cullPct, "%.1f") + "% cull)",
                         FontKind::Mono, 10.0f, textCol);
            yoga.addText("Mlets: " + fmtNum(cullStats.totalVisMeshlets) + " | Tex: " + std::to_string(matSys.decodedTextureCount()),
                         FontKind::Mono, 9.5f, mutedCol);
            if (render::isRenderShadingMode(state.shadingMode) && state.ptStatus.dxrActive) {
                yoga.addText(truncateLabel("DXR: " + state.ptStatus.activeDenoiserLabel + " | " +
                                           std::to_string(state.ptStatus.accumulatedSpp) + " spp", 36),
                             FontKind::Mono, 10.0f, packRgba8(120, 212, 255, 255));
            }
            // Aggregate repeated pass names cleanly (e.g. 4x Quad-View panes) so Inspector never overflows
            std::vector<std::pair<std::string, f64>> aggPasses;
            for (const auto& pt : profiler.timings()) {
                bool found = false;
                for (auto& ap : aggPasses) {
                    if (ap.first == pt.name) { ap.second += pt.ms; found = true; break; }
                }
                if (!found) aggPasses.emplace_back(pt.name, pt.ms);
            }
            for (const auto& [name, ms] : aggPasses) {
                yoga.addText(" " + name + ": " + fmtF(ms) + " ms",
                             FontKind::Mono, 9.5f, packRgba8(146, 162, 186, 255));
            }
            if (!state.statusText.empty()) {
                yoga.addText(truncateLabel(state.statusText, 36), FontKind::Sans, 9.5f, headerCol);
            }
        }

        yoga.endBox();
    }

    // -------------------------------------------------------------------------
    // D. BOTTOM BAR — MATERIALS SHELF
    // -------------------------------------------------------------------------
    u32 matShelfNode = 0;
    {
        const f32 leftEdge  = showBrowser_   ? (kMarginDip + kLeftWDip + 8.0f)  : kMarginDip;
        const f32 rightEdge = showInspector_ ? (kMarginDip + kRightWDip + 8.0f) : kMarginDip;
        const f32 shelfW    = std::max(240.0f, viewWDip - leftEdge - rightEdge);

        BoxStyle shelf{};
        shelf.dir          = FlexDir::Row;
        shelf.align        = Align::Center;
        shelf.gap          = 6.0f;
        shelf.padX         = 8.0f;
        shelf.padY         = 5.0f;
        shelf.widthDip     = shelfW;
        shelf.heightDip    = kShelfHDip;
        shelf.posLeftDip   = leftEdge;
        shelf.posBottomDip = kMarginDip;
        shelf.radiusDip    = 8.0f;
        shelf.borderWidth  = 1.0f;
        shelf.bgColor      = panelBg;
        shelf.borderColor  = panelBorder;
        shelf.clipChildren = true;
        shelf.blocksViewportInput = true;
        matShelfNode = yoga.beginBox(shelf);

        {
            BoxStyle ctl{};
            ctl.dir = FlexDir::Column;
            ctl.gap = 3.0f;
            ctl.flexShrink = 0.0f;
            yoga.beginBox(ctl);
            yoga.addButton("+Mat",   kActMatAdd,    false, 10.0f, 6.5f, 2.5f);
            yoga.addButton("Assign", kActMatAssign, scene.selectedCount() > 0 && !scene.materials().empty(), 10.0f, 6.5f, 2.5f);
            yoga.endBox();
        }

        const auto& mats = scene.materials();
        if (mats.empty()) {
            yoga.addText("Materials Shelf — +Mat or drop .hash/.glb/.obj/.stl onto window", FontKind::Sans, 10.5f, mutedCol);
        } else {
            const u32 maxCards = std::max<u32>(1u, static_cast<u32>((shelfW - 120.0f) / 74.0f));
            if (matShelfOffset_ >= mats.size()) matShelfOffset_ = 0;
            if (mats.size() > maxCards) yoga.addButton("<", kActMatPrev, false, 10.5f, 5.0f, 10.0f);

            const u32 endIdx = std::min<u32>(static_cast<u32>(mats.size()), matShelfOffset_ + maxCards);
            for (u32 i = matShelfOffset_; i < endIdx; ++i) {
                const MaterialRecord& m = mats[i];
                const bool isActive = (i == activeMaterial_);
                const u32 colorTexSrv = (m.mapAssets[kMapColor] != kInvalidU32)
                                            ? matSys.textureSrvForAsset(scene, m.mapAssets[kMapColor])
                                            : kInvalidU32;

                BoxStyle card{};
                card.dir         = FlexDir::Column;
                card.align       = Align::Center;
                card.justify     = Justify::Center;
                card.gap         = 2.0f;
                card.widthDip    = 66.0f;
                card.heightDip   = 46.0f;
                card.flexShrink  = 0.0f;
                card.radiusDip   = 6.0f;
                card.borderWidth = isActive ? 1.5f : 1.0f;
                card.bgColor      = isActive ? packRgba8(40, 74, 104, 230) : packRgba8(28, 32, 40, 210);
                card.hoverBgColor = packRgba8(48, 56, 70, 235);
                card.borderColor  = isActive ? packRgba8(96, 200, 255, 255) : packRgba8(64, 72, 86, 200);
                card.interactive  = true;
                card.blocksViewportInput = true;
                yoga.beginBox(card, kActMatCardBase + i);

                BoxStyle sw{};
                sw.widthDip    = 22.0f;
                sw.heightDip   = 22.0f;
                sw.radiusDip   = 11.0f;
                sw.borderWidth = 1.0f;
                sw.borderColor = packRgba8(220, 230, 245, 160);
                sw.bgColor     = m.previewRgba8() | 0xFF000000u;
                sw.textureSrv  = colorTexSrv;
                yoga.beginBox(sw);
                yoga.endBox();

                yoga.addText(truncateLabel(m.name, 9), FontKind::Sans, 9.0f, isActive ? packRgba8(248, 252, 255, 255) : textCol);
                yoga.endBox();
            }

            if (mats.size() > maxCards) yoga.addButton(">", kActMatNext, false, 10.5f, 5.0f, 10.0f);
        }
        yoga.endBox();
    }

    // -------------------------------------------------------------------------
    // E. COLLAPSIBLE BOTTOM TIMELINE + MINI CURVE EDITOR (Toggleable via `Tim` / `T`)
    // -------------------------------------------------------------------------
    u32 timelineTrackNode = 0;
    u32 curveCanvasNode   = 0;
    if (showTimeline_) {
        const f32 leftEdge  = showBrowser_   ? (kMarginDip + kLeftWDip + 8.0f)  : kMarginDip;
        const f32 rightEdge = showInspector_ ? (kMarginDip + kRightWDip + 8.0f) : kMarginDip;
        const f32 tlW       = std::max(260.0f, viewWDip - leftEdge - rightEdge);
        const f32 tlH       = showCurves_ ? 132.0f : 56.0f;

        BoxStyle tlBox{};
        tlBox.dir          = FlexDir::Column;
        tlBox.gap          = 4.0f;
        tlBox.padX         = 8.0f;
        tlBox.padY         = 5.0f;
        tlBox.widthDip     = tlW;
        tlBox.heightDip    = tlH;
        tlBox.posLeftDip   = leftEdge;
        tlBox.posBottomDip = kMarginDip + kShelfHDip + 6.0f;
        tlBox.radiusDip    = 8.0f;
        tlBox.borderWidth  = 1.0f;
        tlBox.bgColor      = panelBg;
        tlBox.borderColor  = panelBorder;
        tlBox.clipChildren = true;
        tlBox.blocksViewportInput = true;
        yoga.beginBox(tlBox);

        const auto& tl = scene.animation().timeline();
        {
            BoxStyle ctrl{};
            ctrl.dir        = FlexDir::Row;
            ctrl.align      = Align::Center;
            ctrl.justify    = Justify::SpaceBetween;
            ctrl.flexShrink = 0.0f;
            yoga.beginBox(ctrl);

            BoxStyle btns{};
            btns.dir = FlexDir::Row;
            btns.gap = 3.0f;
            btns.align = Align::Center;
            yoga.beginBox(btns);
            yoga.addButton(tl.playing ? "Pause" : "Play", kActBaseHost + static_cast<u32>(EditorHostEvent::AnimTogglePlay), tl.playing, 9.5f, 5.5f, 2.0f);
            yoga.addButton("|<",   kActBaseHost + static_cast<u32>(EditorHostEvent::AnimPrevKey),    false,   9.5f, 4.5f, 2.0f);
            yoga.addButton(">|",   kActBaseHost + static_cast<u32>(EditorHostEvent::AnimNextKey),    false,   9.5f, 4.5f, 2.0f);
            yoga.addButton("Key(K)", kActBaseHost + static_cast<u32>(EditorHostEvent::AnimSetKey),   false,   9.5f, 5.5f, 2.0f);
            yoga.addButton("DelK", kActBaseHost + static_cast<u32>(EditorHostEvent::AnimDeleteKey),  false,   9.5f, 5.0f, 2.0f);
            yoga.addButton("Loop", kActBaseHost + static_cast<u32>(EditorHostEvent::AnimToggleLoop), tl.loop, 9.5f, 5.0f, 2.0f);
            yoga.addButton("Curves", kActToggleCurves, showCurves_, 9.5f, 5.5f, 2.0f);
            yoga.endBox();

            char fBuf[64];
            std::snprintf(fBuf, sizeof(fBuf), "F %.0f / %.0f  (%.0f fps | %zu trk)",
                          tl.currentFrame, tl.endFrame, tl.fps, scene.animation().tracks().size());
            yoga.addText(fBuf, FontKind::Mono, 9.5f, headerCol);
            yoga.endBox();
        }

        if (showCurves_) {
            BoxStyle crv{};
            crv.heightDip   = 68.0f;
            crv.flexShrink  = 0.0f;
            crv.radiusDip   = 4.0f;
            crv.borderWidth = 1.0f;
            crv.bgColor     = packRgba8(16, 19, 24, 240);
            crv.borderColor = packRgba8(48, 56, 68, 200);
            crv.blocksViewportInput = true;
            curveCanvasNode = yoga.beginBox(crv);
            yoga.endBox();
        }

        {
            BoxStyle ruler{};
            ruler.heightDip   = 20.0f;
            ruler.flexShrink  = 0.0f;
            ruler.radiusDip   = 4.0f;
            ruler.borderWidth = 1.0f;
            ruler.bgColor     = packRgba8(22, 26, 34, 235);
            ruler.borderColor = packRgba8(58, 68, 84, 210);
            ruler.blocksViewportInput = true;
            timelineTrackNode = yoga.beginBox(ruler);
            yoga.endBox();
        }
        yoga.endBox();
    }

    // -------------------------------------------------------------------------
    // F. COLLAPSIBLE NATIVE UV INSPECTOR & UNWRAPPER PANEL (Toggleable via `UV` / `U`)
    // -------------------------------------------------------------------------
    u32 uvCanvasNode = 0;
    const CanonicalMesh* uvMeshPtr = nullptr;
    u32 uvTextureSrv = kInvalidU32;
    if (showUvViewer_) {
        const EntityId sel = scene.selectedEntity();
        if (sel.isValid() && scene.isAlive(sel)) {
            const u32 slot = scene.toDense(sel);
            const u32 mi = scene.meshIndices()[slot];
            if (mi < meshes.size()) uvMeshPtr = &meshes[mi];
            const u32 matId = scene.materialIds()[slot];
            if (matId < scene.materials().size()) {
                const u32 aid = scene.materials()[matId].mapAssets[kMapColor];
                if (aid != kInvalidU32) uvTextureSrv = matSys.textureSrvForAsset(scene, aid);
            }
        }

        const f32 leftEdge = showBrowser_ ? (kMarginDip + kLeftWDip + 10.0f) : (kMarginDip + 4.0f);
        const f32 topDip   = kMarginDip + kToolbarHDip + 10.0f;
        BoxStyle uvWin{};
        uvWin.dir          = FlexDir::Column;
        uvWin.gap          = 5.0f;
        uvWin.padX         = 8.0f;
        uvWin.padY         = 6.0f;
        uvWin.widthDip     = 286.0f;
        uvWin.heightDip    = 342.0f;
        uvWin.posLeftDip   = leftEdge;
        uvWin.posTopDip    = topDip;
        uvWin.radiusDip    = 8.0f;
        uvWin.borderWidth  = 1.0f;
        uvWin.bgColor      = panelBg;
        uvWin.borderColor  = panelBorder;
        uvWin.clipChildren = true;
        uvWin.blocksViewportInput = true;
        yoga.beginBox(uvWin);

        {
            BoxStyle hdr{};
            hdr.dir = FlexDir::Row; hdr.align = Align::Center; hdr.justify = Justify::SpaceBetween; hdr.flexShrink = 0.0f;
            yoga.beginBox(hdr);
            char zBuf[48];
            std::snprintf(zBuf, sizeof(zBuf), "UV EDITOR (%.1fx)", uvZoom_);
            yoga.addText(zBuf, FontKind::Sans, 10.0f, headerCol);
            BoxStyle hb{}; hb.dir = FlexDir::Row; hb.gap = 3.0f;
            yoga.beginBox(hb);
            yoga.addButton("Fit", kActUvFit, false, 9.0f, 4.5f, 1.5f);
            yoga.addButton("X", kActToggleUvViewer, false, 9.0f, 4.5f, 1.5f);
            yoga.endBox();
            yoga.endBox();
        }
        {
            BoxStyle pRow{};
            pRow.dir = FlexDir::Row; pRow.gap = 2.5f; pRow.flexShrink = 0.0f;
            yoga.beginBox(pRow);
            yoga.addButton("Smart",  kActBaseHost + static_cast<u32>(EditorHostEvent::UvSmartUnwrap),       false, 9.0f, 4.0f, 2.0f);
            yoga.addButton("Box",    kActBaseHost + static_cast<u32>(EditorHostEvent::UvProjectBox),        false, 9.0f, 4.0f, 2.0f);
            yoga.addButton("Planar", kActBaseHost + static_cast<u32>(EditorHostEvent::UvProjectPlanar),     false, 9.0f, 4.0f, 2.0f);
            yoga.addButton("Cyl",    kActBaseHost + static_cast<u32>(EditorHostEvent::UvProjectCylindrical),false, 9.0f, 4.0f, 2.0f);
            yoga.addButton("Sph",    kActBaseHost + static_cast<u32>(EditorHostEvent::UvProjectSpherical),  false, 9.0f, 4.0f, 2.0f);
            yoga.endBox();
        }
        {
            BoxStyle tRow{};
            tRow.dir = FlexDir::Row; tRow.gap = 2.5f; tRow.flexShrink = 0.0f;
            yoga.beginBox(tRow);
            yoga.addButton("Pack", kActUvPack,    false, 8.5f, 3.5f, 2.0f);
            yoga.addButton("R90",  kActUvRot90,   false, 8.5f, 3.5f, 2.0f);
            yoga.addButton("FlpU", kActUvFlipU,   false, 8.5f, 3.5f, 2.0f);
            yoga.addButton("FlpV", kActUvFlipV,   false, 8.5f, 3.5f, 2.0f);
            yoga.addButton("S-",   kActUvScaleDn, false, 8.5f, 3.5f, 2.0f);
            yoga.addButton("S+",   kActUvScaleUp, false, 8.5f, 3.5f, 2.0f);
            yoga.endBox();
        }
        {
            BoxStyle cv{};
            cv.widthDip    = 268.0f;
            cv.heightDip   = 232.0f;
            cv.flexShrink  = 0.0f;
            cv.radiusDip   = 4.0f;
            cv.borderWidth = 1.0f;
            cv.bgColor     = packRgba8(18, 21, 27, 245);
            cv.borderColor = packRgba8(62, 72, 88, 220);
            cv.textureSrv  = uvTextureSrv;
            cv.blocksViewportInput = true;
            uvCanvasNode = yoga.beginBox(cv);
            yoga.endBox();
        }
        if (uvMeshPtr) {
            const auto diag = uv_tools::computeUvDiagnostics(*uvMeshPtr);
            char uBuf[96];
            std::snprintf(uBuf, sizeof(uBuf), "Isl:%u  Cov:%.0f%%  Flip:%u  Tris:%u",
                          diag.islandCount, diag.uvCoverage * 100.0f, diag.flippedTris, diag.triCount);
            yoga.addText(uBuf, FontKind::Mono, 9.0f, diag.flippedTris > 0 ? packRgba8(248, 152, 92, 255) : mutedCol);
        } else {
            yoga.addText("Select a mesh to inspect / unwrap UVs", FontKind::Sans, 9.5f, mutedCol);
        }
        yoga.endBox();
    }

    // -------------------------------------------------------------------------
    // G. COLLAPSIBLE SCENE DOCUMENTATION PANEL (Toggleable via `Doc` / `F2`, persisted in HASH!)
    // -------------------------------------------------------------------------
    if (showDoc_) {
        const f32 leftEdge = showBrowser_ ? (kMarginDip + kLeftWDip + (showUvViewer_ ? 282.0f : 10.0f)) : (kMarginDip + 4.0f);
        const f32 topDip   = kMarginDip + kToolbarHDip + 10.0f;
        BoxStyle docWin{};
        docWin.dir          = FlexDir::Column;
        docWin.gap          = 5.0f;
        docWin.padX         = 8.0f;
        docWin.padY         = 6.0f;
        docWin.widthDip     = 310.0f;
        docWin.heightDip    = 260.0f;
        docWin.posLeftDip   = leftEdge;
        docWin.posTopDip    = topDip;
        docWin.radiusDip    = 8.0f;
        docWin.borderWidth  = 1.0f;
        docWin.bgColor      = panelBg;
        docWin.borderColor  = editingDoc_ ? packRgba8(92, 198, 255, 255) : panelBorder;
        docWin.clipChildren = true;
        docWin.blocksViewportInput = true;
        yoga.beginBox(docWin);

        {
            BoxStyle hdr{};
            hdr.dir = FlexDir::Row; hdr.align = Align::Center; hdr.justify = Justify::SpaceBetween; hdr.flexShrink = 0.0f;
            yoga.beginBox(hdr);
            yoga.addText("SCENE DOC (rev " + std::to_string(scene.documentation().revision()) + ")", FontKind::Sans, 10.5f, headerCol);
            BoxStyle db{}; db.dir = FlexDir::Row; db.gap = 3.0f;
            yoga.beginBox(db);
            yoga.addButton(editingDoc_ ? "Done" : "Edit", kActDocEditToggle, editingDoc_, 9.5f, 4.5f, 1.5f);
            yoga.addButton("U", kActDocUndo, scene.documentation().canUndo(), 9.5f, 4.0f, 1.5f);
            yoga.addButton("R", kActDocRedo, scene.documentation().canRedo(), 9.5f, 4.0f, 1.5f);
            yoga.addButton("X", kActToggleDoc, false, 9.5f, 4.5f, 1.5f);
            yoga.endBox();
            yoga.endBox();
        }

        {
            BoxStyle body{};
            body.dir          = FlexDir::Column;
            body.gap          = 2.0f;
            body.padX         = 6.0f;
            body.padY         = 5.0f;
            body.flexGrow     = 1.0f;
            body.radiusDip    = 4.0f;
            body.borderWidth  = 1.0f;
            body.bgColor      = editingDoc_ ? packRgba8(22, 34, 48, 245) : packRgba8(16, 19, 24, 235);
            body.borderColor  = editingDoc_ ? packRgba8(86, 194, 255, 235) : packRgba8(52, 60, 74, 200);
            body.clipChildren = true;
            body.interactive  = true;
            body.blocksViewportInput = true;
            yoga.beginBox(body, kActDocEditToggle);

            const std::string& rawDoc = scene.documentation().text();
            if (rawDoc.empty() && !editingDoc_) {
                yoga.addText("Click Edit to write scene documentation...", FontKind::Sans, 10.0f, mutedCol);
            } else {
                const std::string shown = editingDoc_ ? (rawDoc + "_") : rawDoc;
                size_t start = 0;
                u32 lineCount = 0;
                while (start <= shown.size() && lineCount < 14u) {
                    size_t nl = shown.find('\n', start);
                    std::string line = (nl == std::string::npos) ? shown.substr(start) : shown.substr(start, nl - start);
                    yoga.addText(truncateLabel(line, 44), FontKind::Mono, 9.5f, textCol);
                    ++lineCount;
                    if (nl == std::string::npos) break;
                    start = nl + 1;
                }
            }
            yoga.endBox();
        }
        yoga.endBox();
    }

    yoga.endLayoutAndEmit();

    // Post-layout custom SDF vector drawings inside Timeline Ruler, Curve Editor & UV Canvas!
    if (showTimeline_ && timelineTrackNode != 0) {
        lastTimelineTrackRect_ = yoga.nodeRectPx(timelineTrackNode);
        const Vec4f r = lastTimelineTrackRect_;
        const f32 w = std::max(r.z - r.x, 1.0f);
        const auto& tl = scene.animation().timeline();
        const f64 span = std::max(tl.endFrame - tl.startFrame, 1.0);

        // Major tick marks every 30 frames (0.5 sec @ 60fps)
        for (f64 f = tl.startFrame; f <= tl.endFrame + 0.01; f += 30.0) {
            const f32 x = r.x + static_cast<f32>((f - tl.startFrame) / span) * w;
            uiRenderer.pushLine({x, r.y + 2.0f}, {x, r.w - 2.0f}, r, 1.0f, packRgba8(64, 74, 92, 200));
        }
        // Keyframe diamonds (selected entity bright gold, scene keys muted cyan)
        const EntityId sel = scene.selectedEntity();
        const Guid128 selGuid = (sel.isValid() && scene.isAlive(sel)) ? scene.guids()[scene.toDense(sel)] : Guid128{};
        for (f64 kf : scene.animation().collectKeyFrames()) {
            const f32 x = r.x + static_cast<f32>(std::clamp((kf - tl.startFrame) / span, 0.0, 1.0)) * w;
            const f32 cy = 0.5f * (r.y + r.w);
            uiRenderer.pushRect({x - 2.5f, cy - 3.5f, x + 2.5f, cy + 3.5f}, r, packRgba8(86, 174, 224, 210), 1.0f, 0, 0.0f);
        }
        if (selGuid.isValid()) {
            for (f64 kf : scene.animation().collectKeyFrames(selGuid)) {
                const f32 x = r.x + static_cast<f32>(std::clamp((kf - tl.startFrame) / span, 0.0, 1.0)) * w;
                const f32 cy = 0.5f * (r.y + r.w);
                uiRenderer.pushRect({x - 3.5f, cy - 4.5f, x + 3.5f, cy + 4.5f}, r, packRgba8(255, 208, 72, 255), 1.5f, packRgba8(32, 22, 8, 255), 1.0f);
            }
        }
        // Playhead indicator bar
        const f32 px = r.x + static_cast<f32>(std::clamp((tl.currentFrame - tl.startFrame) / span, 0.0, 1.0)) * w;
        uiRenderer.pushLine({px, r.y}, {px, r.w}, r, 2.2f * state.effUiScale, packRgba8(92, 218, 255, 255));

        // Optional inline Curve Editor (plots selected entity PosX/PosY/PosZ Bezier tracks!)
        if (showCurves_ && curveCanvasNode != 0) {
            const Vec4f cr = yoga.nodeRectPx(curveCanvasNode);
            const f32 cw = std::max(cr.z - cr.x, 1.0f);
            const f32 ch = std::max(cr.w - cr.y, 1.0f);
            uiRenderer.pushLine({px, cr.y}, {px, cr.w}, cr, 1.5f, packRgba8(92, 218, 255, 160));
            if (selGuid.isValid()) {
                const AnimChannelKind chs[3] = {AnimChannelKind::PosX, AnimChannelKind::PosY, AnimChannelKind::PosZ};
                const u32 cols[3] = {packRgba8(242, 88, 94, 240), packRgba8(78, 216, 124, 240), packRgba8(84, 158, 252, 240)};
                f64 vMin = +1e30, vMax = -1e30;
                for (auto chK : chs) {
                    if (const auto* tr = scene.animation().findTrack(selGuid, chK)) {
                        for (const auto& k : tr->keys) { vMin = std::min(vMin, k.value); vMax = std::max(vMax, k.value); }
                    }
                }
                if (vMax >= vMin) {
                    const f64 vPad = std::max((vMax - vMin) * 0.15, 0.5);
                    vMin -= vPad; vMax += vPad;
                    const f64 vSpan = std::max(vMax - vMin, 1e-4);
                    for (int ci = 0; ci < 3; ++ci) {
                        const auto* tr = scene.animation().findTrack(selGuid, chs[ci]);
                        if (!tr || tr->keys.empty()) continue;
                        Vec2f prev{};
                        constexpr int kSteps = 64;
                        for (int s = 0; s <= kSteps; ++s) {
                            const f64 frac = static_cast<f64>(s) / static_cast<f64>(kSteps);
                            const f64 f = tl.startFrame + frac * span;
                            const f64 v = tr->evaluate(f);
                            const Vec2f pt{cr.x + static_cast<f32>(frac) * cw,
                                           cr.w - static_cast<f32>((v - vMin) / vSpan) * ch};
                            if (s > 0) uiRenderer.pushLine(prev, pt, cr, 1.6f * state.effUiScale, cols[ci]);
                            prev = pt;
                        }
                        for (const auto& k : tr->keys) {
                            const f32 kx = cr.x + static_cast<f32>(std::clamp((k.frame - tl.startFrame) / span, 0.0, 1.0)) * cw;
                            const f32 ky = cr.w - static_cast<f32>((k.value - vMin) / vSpan) * ch;
                            uiRenderer.pushRect({kx - 3.0f, ky - 3.0f, kx + 3.0f, ky + 3.0f}, cr, cols[ci], 1.5f, packRgba8(16, 20, 26, 255), 1.0f);
                        }
                    }
                }
            }
        }
    } else {
        lastTimelineTrackRect_ = {};
    }

    if (showUvViewer_ && uvCanvasNode != 0) {
        const Vec4f ur = yoga.nodeRectPx(uvCanvasNode);
        lastUvCanvasRect_ = ur;
        const f32 pad = 10.0f * state.effUiScale;
        const f32 baseSz = std::max(std::min(ur.z - ur.x, ur.w - ur.y) - pad * 2.0f, 16.0f);
        const f32 sz  = baseSz * uvZoom_;
        const f32 cx  = 0.5f * (ur.x + ur.z) + uvPan_.x * baseSz;
        const f32 cy  = 0.5f * (ur.y + ur.w) + uvPan_.y * baseSz;
        const f32 x0  = cx - 0.5f * sz;
        const f32 y0  = cy - 0.5f * sz;

        // [0..1]^2 UV gridlines (pan & zoom aware, clipped cleanly to UV canvas!)
        for (int g = 0; g <= 4; ++g) {
            const f32 f = static_cast<f32>(g) * 0.25f;
            const u32 gc = (g == 0 || g == 4) ? packRgba8(96, 114, 140, 220) : packRgba8(52, 60, 74, 140);
            uiRenderer.pushLine({x0 + f * sz, y0}, {x0 + f * sz, y0 + sz}, ur, 1.0f, gc);
            uiRenderer.pushLine({x0, y0 + f * sz}, {x0 + sz, y0 + f * sz}, ur, 1.0f, gc);
        }

        if (uvMeshPtr && uvMeshPtr->uvs.size() == uvMeshPtr->positions.size()) {
            auto mapUv = [&](Vec2f uv) -> Vec2f {
                return {x0 + uv.x * sz, y0 + (1.0f - uv.y) * sz};
            };
            const size_t tc = uvMeshPtr->indices.size() / 3;
            const size_t step = (tc > 3000) ? (tc / 3000 + 1) : 1; // Keep UV wireframe instant even on dense meshes
            const u32 wireCol = packRgba8(116, 214, 252, 200);
            for (size_t t = 0; t < tc; t += step) {
                const Vec2f p0 = mapUv(uvMeshPtr->uvs[uvMeshPtr->indices[t * 3 + 0]]);
                const Vec2f p1 = mapUv(uvMeshPtr->uvs[uvMeshPtr->indices[t * 3 + 1]]);
                const Vec2f p2 = mapUv(uvMeshPtr->uvs[uvMeshPtr->indices[t * 3 + 2]]);
                uiRenderer.pushLine(p0, p1, ur, 1.0f, wireCol);
                uiRenderer.pushLine(p1, p2, ur, 1.0f, wireCol);
                uiRenderer.pushLine(p2, p0, ur, 1.0f, wireCol);
            }
            if (uvSelectedIsland_ != kInvalidU32) {
                const auto islands = uv_tools::computeUvIslands(*uvMeshPtr);
                if (uvSelectedIsland_ < islands.size()) {
                    const u32 islFill = packRgba8(255, 204, 76, 105);
                    const u32 islWire = packRgba8(255, 222, 110, 245);
                    for (u32 ti : islands[uvSelectedIsland_].tris) {
                        if (static_cast<size_t>(ti) * 3 + 2 >= uvMeshPtr->indices.size()) continue;
                        const Vec2f p0 = mapUv(uvMeshPtr->uvs[uvMeshPtr->indices[ti * 3 + 0]]);
                        const Vec2f p1 = mapUv(uvMeshPtr->uvs[uvMeshPtr->indices[ti * 3 + 1]]);
                        const Vec2f p2 = mapUv(uvMeshPtr->uvs[uvMeshPtr->indices[ti * 3 + 2]]);
                        uiRenderer.pushTriangle(p0, p1, p2, ur, islFill);
                        uiRenderer.pushLine(p0, p1, ur, 1.3f, islWire);
                        uiRenderer.pushLine(p1, p2, ur, 1.3f, islWire);
                        uiRenderer.pushLine(p2, p0, ur, 1.3f, islWire);
                    }
                }
            }
            if (compSel && !compSel->faces.empty()) {
                const u32 hiFill = packRgba8(72, 216, 255, 110);
                for (u32 ti : compSel->faces) {
                    if (static_cast<size_t>(ti) * 3 + 2 >= uvMeshPtr->indices.size()) continue;
                    const Vec2f p0 = mapUv(uvMeshPtr->uvs[uvMeshPtr->indices[ti * 3 + 0]]);
                    const Vec2f p1 = mapUv(uvMeshPtr->uvs[uvMeshPtr->indices[ti * 3 + 1]]);
                    const Vec2f p2 = mapUv(uvMeshPtr->uvs[uvMeshPtr->indices[ti * 3 + 2]]);
                    uiRenderer.pushTriangle(p0, p1, p2, ur, hiFill);
                }
            }
        }
    } else {
        lastUvCanvasRect_ = {};
    }

    lastVisibleRowRects_.clear();
    if (showBrowser_) {
        lastBrowserHdrRect_  = browserHdrNode != 0 ? yoga.nodeRectPx(browserHdrNode) : Vec4f{};
        lastBrowserListRect_ = yoga.nodeRectPx(browserListNode);
        lastScrollbarRect_   = yoga.nodeRectPx(scrollbarNode);
        lastVisibleRowRects_.reserve(visibleRowNodes.size());
        for (const auto& [rOff, nId] : visibleRowNodes) {
            lastVisibleRowRects_.emplace_back(rOff, yoga.nodeRectPx(nId));
        }
    } else {
        lastBrowserHdrRect_  = {};
        lastBrowserListRect_ = {};
        lastScrollbarRect_   = {};
    }
    lastMatShelfRect_ = yoga.nodeRectPx(matShelfNode);

    auto rowToDenseSlot = [&](u32 rowOff) -> u32 {
        const u32 r = firstVisibleRow + rowOff;
        if (flatFastPath_) return r < scene.count() ? r : kInvalidU32;
        return r < treeRows_.size() ? treeRows_[r].denseSlot : kInvalidU32;
    };

    // 6. Dispatch UI interactions
    const u32 pressed = yoga.pressedAction();
    if (pressed >= kActNumScrubBase && pressed < kActMatCardBase) {
        const u32 fid = pressed - kActNumScrubBase;
        editFieldId_      = kNumNone;
        scrubFieldId_     = fid;
        scrubStartMouseX_ = input.mouseX;
        scrubStartValue_  = getCurrentNumericValue(scene, gizmo.coordSpace(), gizmo.pivotEdit(), fid, state);
        scrubMutated_     = false;
        if (fid <= kSclZ) {
            scrubEntity_ = scene.selectedEntity();
            if (scrubEntity_.isValid() && scene.isAlive(scrubEntity_)) {
                const u32 slot = scene.toDense(scrubEntity_);
                scrubBeforeLocal_  = scene.localTransforms()[slot];
                scrubBeforePivot_  = scene.localPivots()[slot];
                scrubAffectsPivot_ = gizmo.pivotEdit();
            }
        } else if (isMaterialField(fid) && activeMaterial_ < scene.materials().size()) {
            scrubBeforeMat_ = scene.materials()[activeMaterial_];
        }
    } else if (pressed >= kActRowSelectBase && pressed < kActRowEyeBase && !flatFastPath_) {
        const u32 slot = rowToDenseSlot(pressed - kActRowSelectBase);
        if (slot != kInvalidU32) {
            browserDragging_   = true;
            browserDragEntity_ = scene.entityIds()[slot];
            browserDragStartX_ = input.mouseX;
            browserDragStartY_ = input.mouseY;
        }
    }

    const u32 dbl = yoga.doubleClickedAction();
    if (dbl >= kActRowSelectBase && dbl < kActRowEyeBase) {
        const u32 slot = rowToDenseSlot(dbl - kActRowSelectBase);
        if (slot != kInvalidU32) {
            bus.dispatch("scene.select", {{"entity", scene.entityIds()[slot]}, {"mode", std::string("replace")}});
            hostEvent = EditorHostEvent::FrameSelected;
        }
    }

    const u32 clicked = yoga.clickedAction();
    if (clicked != 0) {
        const EntityId sel = scene.selectedEntity();
        if (editFieldId_ != kNumNone && clicked != kActNumEditBase + editFieldId_) {
            editFieldId_ = kNumNone;
            editBuffer_.clear();
        }

        if (clicked >= kActBaseHost && clicked < kActToggleBrowser) {
            hostEvent = static_cast<EditorHostEvent>(clicked - kActBaseHost);
            showCreateDrawer_ = false;
        } else if (clicked == kActToggleBrowser) {
            showBrowser_ = !showBrowser_;
        } else if (clicked == kActToggleInspect) {
            showInspector_ = !showInspector_;
        } else if (clicked == kActBrowserJumpSel) {
            scrollToSelected(scene);
        } else if (clicked == kActCycleUnits) {
            cycleDisplayUnit();
        } else if (clicked == kActMatAdd) {
            bus.dispatch("material.create");
            if (!scene.materials().empty()) activeMaterial_ = static_cast<u32>(scene.materials().size()) - 1u;
        } else if (clicked == kActMatAssign) {
            if (state.editMode == mesh_edit::EditMode::Polygon && state.selectedCompCnt > 0) {
                hostEvent = EditorHostEvent::MeshAssignFaceMaterial;
            } else if (activeMaterial_ < scene.materials().size()) {
                bus.dispatch("material.assign", {{"materialId", activeMaterial_}});
            }
        } else if (clicked == kActMatPrev) {
            if (matShelfOffset_ > 0) --matShelfOffset_;
        } else if (clicked == kActMatNext) {
            if (matShelfOffset_ + 1 < scene.materials().size()) ++matShelfOffset_;
        } else if ((clicked == kActSymToggleX || clicked == kActSymToggleY || clicked == kActSymToggleZ) && sel.isValid()) {
            if (const auto* sp = scene.symmetryParams(sel)) {
                SymmetryParams next = *sp;
                if (clicked == kActSymToggleX) next.axisX = !next.axisX;
                if (clicked == kActSymToggleY) next.axisY = !next.axisY;
                if (clicked == kActSymToggleZ) next.axisZ = !next.axisZ;
                if (!next.axisX && !next.axisY && !next.axisZ) next.axisX = true;
                next.axis = next.axisX ? 0 : (next.axisY ? 1 : 2);
                scene.setSymmetryParams(sel, next, true);
            }
        } else if (clicked == kActSymKeepToggle && sel.isValid()) {
            if (const auto* sp = scene.symmetryParams(sel)) {
                SymmetryParams next = *sp;
                next.keepOriginal = !next.keepOriginal;
                scene.setSymmetryParams(sel, next, true);
            }
        } else if (clicked == kActClnModeCycle && sel.isValid()) {
            if (const auto* cp = scene.clonerParams(sel)) {
                ClonerParams next = *cp;
                next.mode = static_cast<ClonerMode>((static_cast<u32>(next.mode) + 1u) % 4u);
                scene.setClonerParams(sel, next, true);
            }
        } else if ((clicked == kActClnCountDec || clicked == kActClnCountInc) && sel.isValid()) {
            if (const auto* cp = scene.clonerParams(sel)) {
                ClonerParams next = *cp;
                const i32 delta = (clicked == kActClnCountInc) ? 1 : -1;
                next.countX = static_cast<u32>(std::clamp<i32>(static_cast<i32>(next.countX) + delta, 1, 64));
                if (next.mode == ClonerMode::Grid) next.countZ = next.countX;
                scene.setClonerParams(sel, next, true);
            }
        } else if (clicked == kActClnRandToggle && sel.isValid()) {
            if (const auto* cp = scene.clonerParams(sel)) {
                ClonerParams next = *cp;
                const bool hasRand = (next.randomPos.x > 0.0 || next.randomAngleDeg.y > 0.0);
                if (hasRand) {
                    next.randomPos = {0.0, 0.0, 0.0};
                    next.randomAngleDeg = {0.0, 0.0, 0.0};
                    next.randomScale = {0.0, 0.0, 0.0};
                } else {
                    next.randomPos = {0.35, 0.0, 0.35};
                    next.randomAngleDeg = {0.0, 180.0, 0.0};
                    next.randomScale = {0.25, 0.25, 0.25};
                }
                scene.setClonerParams(sel, next, true);
            }
        } else if (clicked == kActLightKindCycle && sel.isValid()) {
            if (const auto* lp = scene.lightParams(sel)) {
                LightParams next = *lp;
                next.kind = (next.kind == LightKind::Point) ? LightKind::Directional : LightKind::Point;
                scene.setLightParams(sel, next, true);
            }
        } else if (clicked == kActToggleTimeline) {
            showTimeline_ = !showTimeline_;
        } else if (clicked == kActToggleCurves) {
            showCurves_ = !showCurves_;
        } else if (clicked == kActToggleUvViewer) {
            showUvViewer_ = !showUvViewer_;
        } else if (clicked == kActToggleDoc) {
            toggleDoc();
        } else if (clicked == kActDocEditToggle) {
            editingDoc_ = !editingDoc_;
            if (editingDoc_) editFieldId_ = kNumNone;
        } else if (clicked == kActDocUndo) {
            scene.documentation().undo();
        } else if (clicked == kActDocRedo) {
            scene.documentation().redo();
        } else if (clicked == kActSplinePatchTog && sel.isValid()) {
            if (const auto* sd = scene.splineData(sel)) {
                SplineNodeData next = *sd;
                next.isSurfacePatch = !next.isSurfacePatch;
                scene.setSplineData(sel, next, true);
            }
        } else if (clicked == kActSplineModeTog && sel.isValid()) {
            if (const auto* sp = scene.splinePatchParams(sel)) {
                SplinePatchParams next = *sp;
                next.mode = (next.mode == SplinePatchMode::Organic) ? SplinePatchMode::Cad : SplinePatchMode::Organic;
                scene.setSplinePatchParams(sel, next, true);
            } else if (const auto* sd = scene.splineData(sel)) {
                SplineNodeData next = *sd;
                next.patchMode = (next.patchMode == SplinePatchMode::Organic) ? SplinePatchMode::Cad : SplinePatchMode::Organic;
                scene.setSplineData(sel, next, true);
            }
        } else if (clicked == kActSplineLodTog && sel.isValid()) {
            if (const auto* sp = scene.splinePatchParams(sel)) {
                SplinePatchParams next = *sp;
                next.autoLod = !next.autoLod;
                scene.setSplinePatchParams(sel, next, true);
            } else if (const auto* sd = scene.splineData(sel)) {
                SplineNodeData next = *sd;
                next.autoLod = !next.autoLod;
                scene.setSplineData(sel, next, true);
            }
        } else if ((clicked == kActSplineSubDec || clicked == kActSplineSubInc) && sel.isValid()) {
            auto stepSubdiv = [](u32 cur, bool inc) -> u32 {
                if (inc) return std::clamp(cur < 16u ? (cur + 1u) : (cur < 64u ? (cur + 4u) : (cur + 16u)), 1u, kFastPatchMaxSubdiv);
                return std::clamp(cur > 64u ? (cur - 16u) : (cur > 16u ? (cur - 4u) : (cur > 1u ? cur - 1u : 1u)), 1u, kFastPatchMaxSubdiv);
            };
            if (const auto* sp = scene.splinePatchParams(sel)) {
                SplinePatchParams next = *sp;
                next.subdiv = stepSubdiv(next.subdiv, clicked == kActSplineSubInc);
                scene.setSplinePatchParams(sel, next, true);
            } else if (const auto* sd = scene.splineData(sel)) {
                SplineNodeData next = *sd;
                next.subdiv = stepSubdiv(next.subdiv, clicked == kActSplineSubInc);
                scene.setSplineData(sel, next, true);
            }
        } else if (clicked == kActPhysicsToggle && sel.isValid()) {
            auto& ph = scene.ensurePhysicsTag(sel);
            ph.enabled = !ph.enabled;
            if (ph.enabled && !ph.initialized) {
                if (const auto* sd = scene.splineData(sel)) ph.resetFromCage(sd->cage);
            }
        } else if (clicked == kActPhysicsReset && sel.isValid()) {
            if (auto* ph = scene.physicsTag(sel)) {
                if (const auto* sd = scene.splineData(sel)) ph->resetFromCage(sd->cage);
                scene.markCadDirty();
            }
        } else if (clicked == kActExtCapsToggle && sel.isValid()) {
            if (const auto* ep = scene.extrudeParams(sel)) {
                cad::ExtrudeParams next = *ep;
                const bool newCaps = !(next.capStart && next.capEnd);
                next.capStart = newCaps;
                next.capEnd   = newCaps;
                scene.setExtrudeParams(sel, next, true);
            }
        } else if (clicked == kActLatAxisCycle && sel.isValid()) {
            if (const auto* lp = scene.latheParams(sel)) {
                cad::LatheParams next = *lp;
                next.axis = static_cast<u8>((next.axis + 1u) % 3u);
                scene.setLatheParams(sel, next, true);
            }
        } else if ((clicked == kActLatSegsDec || clicked == kActLatSegsInc) && sel.isValid()) {
            if (const auto* lp = scene.latheParams(sel)) {
                cad::LatheParams next = *lp;
                const i32 delta = (clicked == kActLatSegsInc) ? 4 : -4;
                next.segments = static_cast<u32>(std::clamp<i32>(static_cast<i32>(next.segments) + delta, 4, 128));
                scene.setLatheParams(sel, next, true);
            }
        } else if (clicked == kActBoolOpCycle && sel.isValid()) {
            if (const auto* bp = scene.booleanParams(sel)) {
                BooleanParams next = *bp;
                next.op = static_cast<cad::BooleanOp>((static_cast<u8>(next.op) + 1u) % 3u);
                scene.setBooleanParams(sel, next, true);
            }
        } else if ((clicked == kActUniteResDec || clicked == kActUniteResInc) && sel.isValid()) {
            if (const auto* up = scene.uniteParams(sel)) {
                cad::UniteParams next = *up;
                const i32 delta = (clicked == kActUniteResInc) ? 8 : -8;
                next.resolution = static_cast<u32>(std::clamp<i32>(static_cast<i32>(next.resolution) + delta, 16, 160));
                scene.setUniteParams(sel, next, true);
            }
        } else if (clicked == kActUniteFastTog && sel.isValid()) {
            if (const auto* up = scene.uniteParams(sel)) {
                cad::UniteParams next = *up;
                next.fast = !next.fast;
                scene.setUniteParams(sel, next, true);
            }
        } else if (clicked == kActPlantPresetNext && sel.isValid()) {
            if (const auto* pp = scene.plantParams(sel)) {
                const u32 nextP = (static_cast<u32>(pp->preset) + 1u) % static_cast<u32>(plants::PlantPreset::Count);
                plants::PlantParams next = plants::defaultPlantParams(static_cast<plants::PlantPreset>(nextP), pp->unitScale);
                next.seed = pp->seed;
                scene.setPlantParams(sel, next, true);
            }
        } else if ((clicked == kActPlantSeedDec || clicked == kActPlantSeedInc) && sel.isValid()) {
            if (const auto* pp = scene.plantParams(sel)) {
                plants::PlantParams next = *pp;
                next.seed = (clicked == kActPlantSeedInc) ? (next.seed + 1u) : (next.seed > 1u ? next.seed - 1u : 1u);
                scene.setPlantParams(sel, next, true);
            }
        } else if (clicked == kActCurvRetopoTog && sel.isValid()) {
            auto& ct = scene.ensureCurvatureTag(sel);
            ct.retopology = !ct.retopology;
            scene.markCadDirty();
        } else if (clicked == kActCurvModeTog && sel.isValid()) {
            auto& ct = scene.ensureCurvatureTag(sel);
            ct.mode = (ct.mode == CurvatureMode::Gaussian) ? CurvatureMode::Bend : CurvatureMode::Gaussian;
            scene.markCadDirty();
        } else if (clicked == kActParamHwSizeCyc && sel.isValid()) {
            if (const auto* pd = scene.paramSolidDesc(sel)) {
                static const char* kSizes[] = {"M3", "M4", "M5", "M6", "M8", "M10", "M12", "M16", "M20"};
                parametric::ParamSolidDesc next = *pd;
                size_t idx = 0;
                for (size_t i = 0; i < std::size(kSizes); ++i) {
                    if (next.hardwareSize == kSizes[i]) { idx = (i + 1) % std::size(kSizes); break; }
                }
                next.hardwareSize = kSizes[idx];
                scene.setParamSolidDesc(sel, next, true);
            }
        } else if (clicked == kActParamHwTypeCyc && sel.isValid()) {
            if (const auto* pd = scene.paramSolidDesc(sel)) {
                parametric::ParamSolidDesc next = *pd;
                const char* opts[4] = {"regular", "flange", "self-locking", "high"};
                size_t cnt = 4;
                if (pd->shape == SplineShapeType::Bolt) {
                    opts[0] = "DIN 912"; opts[1] = "DIN 933"; opts[2] = "DIN 7991"; cnt = 3;
                } else if (pd->shape == SplineShapeType::Washer) {
                    opts[0] = "DIN 125"; opts[1] = "DIN 9021"; cnt = 2;
                }
                size_t idx = 0;
                for (size_t i = 0; i < cnt; ++i) {
                    if (next.hardwareType == opts[i]) { idx = (i + 1) % cnt; break; }
                }
                next.hardwareType = opts[idx];
                scene.setParamSolidDesc(sel, next, true);
            }
        } else if (clicked == kActParamPulleyCyc && sel.isValid()) {
            if (const auto* ps = scene.paramSplineDesc(sel)) {
                static const char* kProfs[] = {"GT2", "GT3", "GT5", "H3M", "H5M"};
                parametric::ParamSplineDesc next = *ps;
                size_t idx = 0;
                for (size_t i = 0; i < std::size(kProfs); ++i) {
                    if (next.pulleyProfile == kProfs[i]) { idx = (i + 1) % std::size(kProfs); break; }
                }
                next.pulleyProfile = kProfs[idx];
                scene.setParamSplineDesc(sel, next, true);
            }
        } else if (clicked == kActParamTextEdit && sel.isValid()) {
            if (const auto* ps = scene.paramSplineDesc(sel)) {
                editFieldId_    = kNumNone;
                editingDoc_     = false;
                textEditMode_   = TextEditMode::ParamSplineText;
                textEditEntity_ = sel;
                textEditBuffer_ = ps->text;
            }
        } else if (clicked == kActToggleCreateDrawer) {
            showCreateDrawer_ = !showCreateDrawer_;
        } else if (clicked == kActToggleMatAdv) {
            showMatAdvanced_ = !showMatAdvanced_;
        } else if (clicked == kActMatDup) {
            const u32 nid = scene.duplicateMaterialWithUndo(activeMaterial_);
            if (nid != kInvalidU32) activeMaterial_ = nid;
        } else if (clicked == kActMatDel) {
            if (scene.deleteMaterialWithUndo(activeMaterial_) && activeMaterial_ >= scene.materials().size() && !scene.materials().empty()) {
                activeMaterial_ = static_cast<u32>(scene.materials().size()) - 1u;
            }
        } else if (clicked == kActMatRename) {
            if (activeMaterial_ < scene.materials().size() &&
                !(activeMaterial_ == 0 && scene.materials()[0].name == "Default")) {
                editFieldId_    = kNumNone;
                editingDoc_     = false;
                textEditMode_   = TextEditMode::RenameMaterial;
                textEditEntity_ = EntityId::invalid();
                textEditBuffer_ = scene.materials()[activeMaterial_].name;
            }
        } else if (clicked == kActMatClearMap) {
            scene.clearMaterialMapWithUndo(activeMaterial_, activeMapSlot_);
        } else if (clicked >= kActMatSlotBase && clicked < kActMatSlotBase + 8u) {
            activeMapSlot_ = clicked - kActMatSlotBase;
        } else if (clicked == kActMatAlphaMode || clicked == kActMatNormalY ||
                   (clicked >= kActMatChOpac && clicked <= kActMatChAo)) {
            if (activeMaterial_ < scene.materials().size()) {
                const MaterialRecord before = scene.materials()[activeMaterial_];
                MaterialRecord after = before;
                if (clicked == kActMatAlphaMode) after.alphaMode = (after.alphaMode + 1u) % 4u;
                else if (clicked == kActMatNormalY) after.normalY = (after.normalY < 0.0) ? 1.0 : -1.0;
                else if (clicked == kActMatChOpac)  after.opacityChannel = (after.opacityChannel + 1u) % 5u;
                else if (clicked == kActMatChRough) after.roughChannel   = (after.roughChannel + 1u) % 5u;
                else if (clicked == kActMatChMetal) after.metalChannel   = (after.metalChannel + 1u) % 5u;
                else if (clicked == kActMatChAo)    after.aoChannel      = (after.aoChannel + 1u) % 5u;
                scene.updateMaterialWithUndo(activeMaterial_, before, after);
            }
        } else if (clicked == kActLightHelperTog && sel.isValid()) {
            if (const auto* lp = scene.lightParams(sel)) {
                LightParams next = *lp;
                next.showHelper = !next.showHelper;
                scene.setLightParams(sel, next, true);
            }
        } else if ((clicked == kActCamRendererTog || clicked == kActCamRealtimeTog || clicked == kActCamNavRtTog) && sel.isValid()) {
            if (const auto* cp = scene.cameraParams(sel)) {
                CameraParams next = *cp;
                if (clicked == kActCamRendererTog) next.usePathTracer = !next.usePathTracer;
                else if (clicked == kActCamRealtimeTog) next.realtime = !next.realtime;
                else next.realtimeDuringNav = !next.realtimeDuringNav;
                scene.setCameraParams(sel, next, true);
            }
        } else if (clicked == kActClnSetSurfaceTgt && sel.isValid()) {
            if (const auto* cp = scene.clonerParams(sel)) {
                // Pick next eligible mesh entity in scene that isn't a child of this cloner!
                std::vector<EntityId> cands;
                for (u32 i = 0; i < scene.count(); ++i) {
                    const EntityId eid = scene.entityIds()[i];
                    if (eid == sel || scene.isAncestorOf(sel, eid)) continue;
                    if (scene.meshIndices()[i] != kInvalidU32) cands.push_back(eid);
                }
                if (!cands.empty()) {
                    size_t nextIdx = 0;
                    for (size_t i = 0; i < cands.size(); ++i) {
                        if (scene.guids()[scene.toDense(cands[i])] == cp->targetGuid) {
                            nextIdx = (i + 1) % cands.size();
                            break;
                        }
                    }
                    ClonerParams next = *cp;
                    next.mode = ClonerMode::Surface;
                    next.targetGuid = scene.guids()[scene.toDense(cands[nextIdx])];
                    scene.setClonerParams(sel, next, true);
                }
            }
        } else if (clicked == kActBrowserSearchEdit) {
            editFieldId_    = kNumNone;
            editingDoc_     = false;
            textEditMode_   = TextEditMode::BrowserSearch;
            textEditEntity_ = EntityId::invalid();
            textEditBuffer_ = browserFilter_;
        } else if (clicked == kActBrowserSearchClear) {
            browserFilter_.clear();
            if (textEditMode_ == TextEditMode::BrowserSearch) {
                textEditMode_ = TextEditMode::None;
                textEditBuffer_.clear();
            }
            treeDirty_ = true;
        } else if (clicked == kActBrowserRename) {
            beginRenameSelectedEntity(scene);
        } else if (clicked == kActUvFit) {
            uvPan_  = {0.0f, 0.0f};
            uvZoom_ = 1.0f;
        } else if (clicked >= kActUvPack && clicked <= kActUvScaleUp) {
            if (sel.isValid() && scene.isAlive(sel)) {
                const u32 mi = scene.meshIndices()[scene.toDense(sel)];
                if (mi < meshes.size() && meshes[mi].uvs.size() == meshes[mi].positions.size()) {
                    uvBeforeMeshSnapshot_ = meshes[mi];
                    hasUvBeforeSnapshot_  = true;
                    bool ok = false;
                    if (clicked == kActUvPack) {
                        ok = uv_tools::packUvIslands(meshes[mi]);
                    } else {
                        std::vector<u32> verts;
                        if (uvSelectedIsland_ != kInvalidU32) {
                            const auto islands = uv_tools::computeUvIslands(meshes[mi]);
                            if (uvSelectedIsland_ < islands.size()) verts = islands[uvSelectedIsland_].vertices;
                        }
                        uv_tools::UvTransformParams tp{};
                        if (clicked == kActUvRot90)        tp.rotationDeg = 90.0f;
                        else if (clicked == kActUvFlipU)   tp.flipU = true;
                        else if (clicked == kActUvFlipV)   tp.flipV = true;
                        else if (clicked == kActUvScaleDn) tp.scale = {0.85f, 0.85f};
                        else if (clicked == kActUvScaleUp) tp.scale = {1.15f, 1.15f};
                        ok = uv_tools::transformUvSelection(meshes[mi], verts, tp);
                    }
                    if (ok) {
                        lastUvEditedMeshIdx_ = mi;
                        hostEvent            = EditorHostEvent::UvMeshEdited;
                    } else {
                        hasUvBeforeSnapshot_ = false;
                    }
                }
            }
        } else if (clicked >= kActNumEditBase && clicked < kActNumScrubBase) {
            const u32 fid = clicked - kActNumEditBase;
            editFieldId_ = fid;
            editBuffer_  = fmtF(getCurrentNumericValue(scene, gizmo.coordSpace(), gizmo.pivotEdit(), fid, state), "%.3f");
        } else if (clicked >= kActMatCardBase && clicked < kActRowSelectBase) {
            const u32 mIdx = clicked - kActMatCardBase;
            if (mIdx < scene.materials().size()) activeMaterial_ = mIdx;
        } else if (clicked >= kActRowSelectBase && clicked < kActRowEyeBase) {
            const u32 slot = rowToDenseSlot(clicked - kActRowSelectBase);
            if (slot != kInvalidU32) {
                std::string mode = input.shiftDown ? "add" : (input.ctrlDown ? "toggle" : "replace");
                bus.dispatch("scene.select", {{"entity", scene.entityIds()[slot]}, {"mode", mode}});
            }
        } else if (clicked >= kActRowEyeBase && clicked < kActRowExpandBase) {
            const u32 slot = rowToDenseSlot(clicked - kActRowEyeBase);
            if (slot != kInvalidU32) {
                const bool curVis = (scene.flags()[slot] & kEntityVisible) != 0;
                bus.dispatch("scene.setVisible", {{"entity", scene.entityIds()[slot]}, {"visible", !curVis}});
            }
        } else if (clicked >= kActRowExpandBase && clicked < kActRowEnableBase) {
            const u32 slot = rowToDenseSlot(clicked - kActRowExpandBase);
            if (slot != kInvalidU32) {
                const u32 raw = scene.entityIds()[slot].raw;
                if (collapsedEntityRaw_.contains(raw)) collapsedEntityRaw_.erase(raw);
                else collapsedEntityRaw_.insert(raw);
                treeDirty_ = true;
            }
        } else if (clicked >= kActRowEnableBase) {
            const u32 slot = rowToDenseSlot(clicked - kActRowEnableBase);
            if (slot != kInvalidU32) {
                const bool curEn = (scene.flags()[slot] & kEntityEnabled) != 0;
                bus.dispatch("scene.setEnabled", {{"entity", scene.entityIds()[slot]}, {"enabled", !curEn}});
            }
        }
    }

    return hostEvent;
}

} // namespace frame::ui
