#include "editor_ui_internal.hpp"

namespace frame::ui {

using namespace ui_detail;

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
                    const auto presets = parametric::carPaintPresets();
                    if (!presets.empty()) {
                        const size_t clamped = static_cast<size_t>(std::clamp(enumScrubStartIdx_, 0, static_cast<i32>(presets.size()) - 1));
                        scene.applyStockCarColorPreset(enumScrubEntity_, presets[clamped].name, false);
                    }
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

    uiRenderer.pushRect(fullRect, fullRect,
                        (kind == StandaloneToolKind::Doc) ? packRgba8(0x1B, 0x1B, 0x1B, 255)
                                                          : packRgba8(0x18, 0x18, 0x1A, 255));
    EditorHostEvent hostEvent = EditorHostEvent::None;

    // Handle keyboard editing for detached Scene Documentation window (100% pure text field, always editable!)
    if (kind == StandaloneToolKind::Doc) {
        editingDoc_ = true;
        handleDocKeyInput(scene, input);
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
    const bool fullBleed = (kind == StandaloneToolKind::UvEditor || kind == StandaloneToolKind::Doc);
    root.padX      = fullBleed ? 0.0f : 12.0f;
    root.padY      = fullBleed ? 0.0f : 10.0f;
    root.gap       = fullBleed ? 0.0f : 6.0f;
    if (kind == StandaloneToolKind::SceneControl) root.bgColor = packRgba8(0x20, 0x20, 0x20, 255);
    else if (kind == StandaloneToolKind::Help)    root.bgColor = packRgba8(0x1D, 0x1D, 0x1D, 255);
    else if (kind == StandaloneToolKind::Doc)     root.bgColor = packRgba8(0x1B, 0x1B, 0x1B, 255);
    yoga.beginBox(root);

    u32 uvCanvasNode = 0;

    if (kind == StandaloneToolKind::Doc) {
        // 100% pure borderless text field matching HTML Scene Documentation popup (zero chrome, headers, buttons, or borders!)
        BoxStyle body{};
        body.dir = FlexDir::Column; body.flexGrow = 1.0f; body.padX = 16.0f; body.padY = 14.0f; body.clipChildren = true;
        body.bgColor = packRgba8(0x1B, 0x1B, 0x1B, 255);
        body.borderWidth = 0.0f; body.radiusDip = 0.0f; body.interactive = true;
        yoga.beginBox(body, kActDocBodyClick);
        const std::string& dtxt = scene.documentation().text();
        std::string show = dtxt.empty() ? std::string("|") : withCaretMarker(dtxt, docCaret_);
        const size_t colsPerLine = static_cast<size_t>(std::max(16, static_cast<int>((W / sc - 32.0f) / 8.4f)));
        const int    visLines    = std::max(4, static_cast<int>((H / sc - 28.0f) / 16.0f));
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
                         FontKind::Mono, 14.0f, palette::kTextEdit);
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
