#include "editor_ui_internal.hpp"

namespace frame::ui {

using namespace ui_detail;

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

} // namespace frame::ui
