#include "editor_ui_internal.hpp"

namespace frame::ui {

using namespace ui_detail;

// =============================================================================
// Public helpers & state lifecycle
// =============================================================================

void EditorUi::cancelBrowserMarquee(SceneStore& scene) {
    if (!browserMarqueeActive_) return;
    if (browserMarqueeMoved_) {
        scene.setSelectionWithPrimary(browserMarqueePrevSel_, browserMarqueePrevPrimary_);
        selectedTagKind_ = browserMarqueePrevTagKind_;
        selectedTagOwner_ = browserMarqueePrevTagOwner_;
        selectedTagChipIdx_ = browserMarqueePrevTagChip_;
    }
    browserMarqueeActive_ = browserMarqueeMoved_ = false;
    browserMarqueePrevSel_.clear();
}

void EditorUi::resetForNewScene() {
    browserAnchor_ = EntityId::invalid();
    browserMarqueeActive_ = browserMarqueeMoved_ = false;
    browserMarqueePrevSel_.clear();
    browserScrollRows_   = 0.0;
    panelScrollDip_      = 0.0f;
    matListScrollDip_    = 0.0f;
    texGridScrollDip_    = 0.0f;
    panelPanning_        = false;
    browserPanning_      = false;
    browserPanTags_      = EntityId::invalid();
    tagOffsets_.clear();
    controlScrollDip_    = 0.0;
    lastPanelMaxScrollDip_ = 0.0f;
    lastMatListMaxScrollDip_ = 0.0f;
    lastTexGridMaxScrollDip_ = 0.0f;
    lastAttrPanelEntity_ = EntityId::invalid();
    editingDoc_          = false;
    docScrollLine_       = 0;
    showCurves_          = false;
    curvesChannels_.clear();
    curvesViewMode_      = 0u;
    curvesAxisIdx_       = {0u, 1u, 2u};
    curvesFitRequested_  = true;
    curvesDisplay_       = {};
    curvesSuppressContext_ = false;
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
    renameMaterial_      = {};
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
    textField_ = {}; textPointer_ = false; textHistory_.clear(); textBefore_.clear();
    nameTipDue_=-1; nameTipText_.clear(); nameTipOwner_=EntityId::invalid(); nameTipMaterial_=kInvalidU32;
    browserDragging_     = false;
    browserDragEntity_   = EntityId::invalid();
    browserDragRoots_.clear(); browserRootHandles_.clear();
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
    clearTreePaint();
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
    uvPanning_           = false;
    treeAllFolded_       = false;
    foldSnapshot_.clear();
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

void EditorUi::applyShelfSelection(SceneStore& scene) {
    auto state = scene.takeShelfSelection();
    if (!state) return;
    selectedMaterials_.clear();
    selectedMaterials_.reserve(state->members.size());
    for (const auto id : state->members) {
        const auto slot = scene.findMaterialByGuid(id);
        if (slot < scene.materials().size() && !scene.isDefaultMaterial(slot)) selectedMaterials_.push_back(slot);
    }
    activeMaterial_ = scene.findMaterialByGuid(state->active);
    if (activeMaterial_ == kInvalidU32) activeMaterial_ = 0;
    materialAnchor_ = scene.findMaterialByGuid(state->anchor);
    selectionArea_ = SelectionArea::Materials;
}

void EditorUi::executeShelfCommand(SceneStore& scene, editor::material::ShelfCommand command) {
    namespace mat = editor::material;
    const auto count = static_cast<u32>(scene.materials().size());
    const auto before = [&] { return scene.snapshotShelf(selectedMaterials_, {activeMaterial_, materialAnchor_}); };
    mat::ShelfPick pick;
    pick.count = count;
    if (scene.isDefaultMaterial(0)) pick.hidden = 0;
    if (command == mat::ShelfCommand::SelectAll) {
        pick.scope = mat::ShelfScope::All;
        mat::selectShelf(pick, selectedMaterials_, {activeMaterial_, materialAnchor_});
        selectionArea_ = SelectionArea::Materials;
        return;
    }
    if (command == mat::ShelfCommand::Delete) {
        const auto n = selectedMaterials_.size();
        if (scene.deleteMaterialsBatchWithUndo(selectedMaterials_, before())) {
            applyShelfSelection(scene);
            showToast(n == 1 ? "Deleted material" : "Deleted materials");
        }
        return;
    }
    MaterialClipboard local;
    const MaterialClipboard* source = &local;
    u32 position = kInvalidU32;
    if (command == mat::ShelfCommand::Add) {
        local.rows.emplace_back();
        position = count;
    } else if (command == mat::ShelfCommand::Paste) {
        source = &materialClipboard_;
    } else {
        auto slots = selectedMaterials_;
        pick.scope = mat::ShelfScope::Selected;
        mat::selectShelf(pick, slots, {activeMaterial_, materialAnchor_});
        if (slots.empty()) return;
        if (command == mat::ShelfCommand::Copy) {
            if (materialClipboard_.capture(scene, slots, true)) showToast("Copied materials");
            return;
        }
        if (command != mat::ShelfCommand::Duplicate || !local.capture(scene, slots, false)) return;
    }
    const auto at = mat::shelfInsert(count, position, materialSerial_);
    if (scene.insertMaterialCopiesWithUndo(*source, at, before()) == kInvalidU32) return;
    materialSerial_ += source->rows.size();
    applyShelfSelection(scene);
    if (command == mat::ShelfCommand::Paste) showToast("Pasted materials");
}

bool EditorUi::handleShelfShortcut(SceneStore& scene, const gpu::WindowInputState& input, bool viewportHovered) {
    if (isEditingText() || !input.keyPressed) return false;
    const bool hover = isHoveringMaterials(input.mouseX, input.mouseY);
    const bool active = hover || (selectionArea_ == SelectionArea::Materials && activeTab_ == PanelTab::Materials &&
                                  !viewportHovered && !isHoveringBrowserOrCurves(input.mouseX, input.mouseY));
    const auto command = editor::material::shelfShortcut(input.keyPressed, input.keyPressedCtrl && !input.keyPressedAlt,
                                                        active, hover);
    if (command == editor::material::ShelfCommand::None) return false;
    if (!hasActiveInteraction() && !menuOpen_ && !showHelp_ && !showSceneControl_ && !showDoc_)
        executeShelfCommand(scene, command);
    return true;
}

void EditorUi::beginRenameSelectedEntity(const SceneStore& scene) {
    const EntityId sel = scene.selectedEntity();
    if (!sel.isValid() || !scene.isAlive(sel)) return;
    beginNameEdit(TextEditMode::RenameEntity, scene.names()[scene.toDense(sel)], sel);
}

void EditorUi::beginNameEdit(TextEditMode mode, const std::string& name, EntityId entity, Guid128 material) {
    editFieldId_ = kNumNone;
    editingDoc_ = textPointer_ = false;
    textEditMode_ = mode;
    textEditEntity_ = entity;
    renameMaterial_ = material;
    textEditBuffer_ = name;
    textHistory_.clear();
    textField_ = {0,textEditBuffer_.size(),false,true};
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
    case EntityKind::Unknown:     break;
    }
    return palette::kErrorRed;
}

bool EditorUi::hasMenuActivation(u32 key) const {
    return menuOpen_ && menuFocusIdx_ >= 0 && (key == VK_RETURN || key == VK_SPACE);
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
    menuScrollDip_          = 0;
    menuOwner_              = std::move(owner);
    ++menuRevision_;
    menuMaterial_ = {};
    menuHeldKey_ = 0;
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
            items.push_back({"Select Connected (U)", EditorHostEvent::MeshSelectIsland});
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
    items.push_back({"Select Connected (U)",  EditorHostEvent::MeshSelectIsland});
    items.push_back({"Invert Selection (I)",  EditorHostEvent::MeshInvertSelection});
    openMenu(mouseX, mouseY, "viewport", std::move(items));
}

// =============================================================================
// Virtualized Hierarchical Objects Browser Cache
// =============================================================================

void EditorUi::ensureTreeCache(SceneStore& scene, bool reveal) {
    if (!reveal && !treeDirty_ && cachedTreeRev_ == scene.structureRevision()) return;
    treeDirty_ = false;
    cachedTreeRev_ = scene.structureRevision();
    const auto& parents = scene.parentSlots();
    const auto& ids = scene.entityIds();
    treeRows_.clear();
    flatFastPath_ = !scene.hasCustomSiblingOrder() &&
        std::none_of(parents.begin(), parents.end(), [](u32 p) { return p != kInvalidU32; });
    if (flatFastPath_) return;

    using Node = editor::BrowserNode;
    std::vector<Node> inputs;
    inputs.reserve(scene.count());
    for (u32 i = 0; i < scene.count(); ++i) {
        u32 flags = scene.isFolded(ids[i]) ? Node::Folded : 0u;
        if (reveal && (scene.flags()[i] & kEntitySelected)) flags |= Node::Reveal;
        inputs.push_back({parents[i], scene.siblingOrderOf(ids[i]), flags});
    }
    treeRows_.resize(inputs.size());
    const u32 count = editor::projectBrowser(inputs, treeRows_);
    treeRows_.resize(count == kInvalidU32 ? 0u : count);
    if (reveal && count != kInvalidU32) {
        for (u32 i = 0; i < inputs.size(); ++i)
            if (inputs[i].flags & Node::Opened) scene.setFolded(ids[i], false);
    }
}

void EditorUi::scrollToSelected(SceneStore& scene) {
    const auto sel = scene.selectedEntity();
    if (!scene.isAlive(sel)) return;
    bool reveal = false;
    for (const auto id : scene.selectionOrder()) {
        for (auto p = scene.parentOf(id); p.isValid(); p = scene.parentOf(p)) {
            if (scene.isFolded(p)) { reveal = true; break; }
        }
        if (reveal) break;
    }
    ensureTreeCache(scene, reveal);
    u32 row = scene.toDense(sel);
    if (!flatFastPath_) {
        const auto found = std::ranges::find(treeRows_, row, &editor::BrowserRow::denseSlot);
        if (found == treeRows_.end()) return;
        row = static_cast<u32>(found - treeRows_.begin());
    }
    browserScrollRows_ = editor::revealRow(browserScrollRows_, browserVisibleRows_, row, 1);
}

// =============================================================================
// UTF-8 Caret, Display Zero Tolerance & Coordinate / Material / Attribute Helpers
// =============================================================================

} // namespace frame::ui
