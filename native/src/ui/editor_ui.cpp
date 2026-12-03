#include "ui/editor_ui.hpp"

#include "editor/selection_tools.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace frame::ui {

namespace {

// Action ID spaces (non-overlapping ranges)
constexpr u32 kActBaseHost       = 100u;
constexpr u32 kActToggleBrowser  = 190u;
constexpr u32 kActToggleInspect  = 191u;
constexpr u32 kActBrowserJumpSel = 192u;
constexpr u32 kActMatAdd         = 193u;
constexpr u32 kActMatAssign      = 194u;
constexpr u32 kActMatPrev        = 195u;
constexpr u32 kActMatNext        = 196u;

constexpr u32 kActNumEditBase    = 300u; // 300 + NumericFieldId (click to edit text)
constexpr u32 kActNumScrubBase   = 400u; // 400 + NumericFieldId (press & drag label to scrub)
constexpr u32 kActMatCardBase    = 1000u; // 1000 + materialIndex
constexpr u32 kActRowSelectBase  = 100000u; // 100000 + visibleRowOffset
constexpr u32 kActRowEyeBase     = 200000u; // 200000 + visibleRowOffset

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
    if (std::abs(v) < 1e-6) v = 0.0; // Display-only zero cleanup (authored Float64 stays untouched!)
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

} // namespace

void EditorUi::resetForNewScene() {
    browserScrollRows_ = 0.0;
    activeMaterial_    = 0;
    matShelfOffset_    = 0;
    editFieldId_       = kNumNone;
    scrubFieldId_      = kNumNone;
    scrollbarDragging_ = false;
}

void EditorUi::scrollToSelected(const SceneStore& scene) {
    const EntityId sel = scene.selectedEntity();
    if (!sel.isValid() || !scene.isAlive(sel)) return;
    const u32 slot = scene.toDense(sel);
    const f64 maxScroll = std::max(0.0, static_cast<f64>(scene.count()) - static_cast<f64>(browserVisibleRows_));
    browserScrollRows_ = std::clamp(static_cast<f64>(slot) - static_cast<f64>(browserVisibleRows_) * 0.35, 0.0, maxScroll);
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

    outPos = frame.translationVec();
    const Vec3d eulerRad = Mat4d::extractEulerXYZ(frame);
    outRotDeg = eulerRad * (180.0 / kPiD);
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

    Vec3d pos{}, rotDeg{}, scl{};
    readSelectedCoords(scene, space, pivotEdit, pos, rotDeg, scl);

    switch (fieldId) {
    case kPosX: pos.x = newValue; break;
    case kPosY: pos.y = newValue; break;
    case kPosZ: pos.z = newValue; break;
    case kRotX: rotDeg.x = newValue; break;
    case kRotY: rotDeg.y = newValue; break;
    case kRotZ: rotDeg.z = newValue; break;
    case kSclX: scl.x = std::max(newValue, 1e-4); break;
    case kSclY: scl.y = std::max(newValue, 1e-4); break;
    case kSclZ: scl.z = std::max(newValue, 1e-4); break;
    default: return;
    }

    const Vec3d rotRad = rotDeg * (kPiD / 180.0);
    const Mat4d targetFrame = Mat4d::trs(pos, rotRad, pivotEdit ? Vec3d{1.0, 1.0, 1.0} : scl);

    if (pivotEdit) {
        Mat4d newLocalPivot = targetFrame;
        if (space == editor::CoordSpace::World) {
            newLocalPivot = Mat4d::mulAffine(Mat4d::inverseAffine(scene.worldTransforms()[slot]), targetFrame);
        }
        bus.dispatch("transform.setPivot", {
            {"entity", sel},
            {"pivot", newLocalPivot},
            {"recordUndo", recordUndo}
        });
    } else {
        Mat4d newLocal = targetFrame;
        if (space == editor::CoordSpace::World) {
            const u32 pSlot = scene.parentSlots()[slot];
            if (pSlot != kInvalidU32) {
                newLocal = Mat4d::mulAffine(Mat4d::inverseAffine(scene.worldTransforms()[pSlot]), targetFrame);
            }
        }
        bus.dispatch("transform.setLocal", {
            {"entity", sel},
            {"matrix", newLocal},
            {"recordUndo", recordUndo}
        });
    }
}

void EditorUi::applyMaterialField(SceneStore& scene,
                                  editor::CommandBus& bus,
                                  u32 fieldId,
                                  f64 newValue) {
    if (activeMaterial_ >= scene.materials().size()) return;
    MaterialRecord m = scene.materials()[activeMaterial_];
    switch (fieldId) {
    case kMatHue:   m.h     = std::fmod(std::fmod(newValue, 360.0) + 360.0, 360.0); break;
    case kMatSat:   m.s     = std::clamp(newValue, 0.0, 100.0); break;
    case kMatLit:   m.l     = std::clamp(newValue, 0.0, 100.0); break;
    case kMatRough: m.rough = std::clamp(newValue, 0.0, 100.0); break;
    case kMatMetal: m.metal = std::clamp(newValue, 0.0, 100.0); break;
    case kMatOpac:  m.opac  = std::clamp(newValue, 0.0, 100.0); break;
    case kMatIor:   m.ior   = std::clamp(newValue, 1.0, 4.0); break;
    case kMatSss:   m.sss   = std::clamp(newValue, 0.0, 100.0); break;
    default: return;
    }
    bus.dispatch("material.update", {{"materialId", activeMaterial_}, {"material", m}});
}

f64 EditorUi::getCurrentNumericValue(const SceneStore& scene,
                                     editor::CoordSpace space,
                                     bool pivotEdit,
                                     u32 fieldId) const {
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
    if (activeMaterial_ < scene.materials().size()) {
        const MaterialRecord& m = scene.materials()[activeMaterial_];
        switch (fieldId) {
        case kMatHue:   return m.h;
        case kMatSat:   return m.s;
        case kMatLit:   return m.l;
        case kMatRough: return m.rough;
        case kMatMetal: return m.metal;
        case kMatOpac:  return m.opac;
        case kMatIor:   return m.ior;
        case kMatSss:   return m.sss;
        default: return 0.0;
        }
    }
    return 0.0;
}

void EditorUi::emitGizmoOverlay(UiRenderer& uiRenderer, const editor::GizmoDrawList& dl, Vec4f clipPx) {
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
                                        bool showMarqueeRect,
                                        Vec4f marqueeRectPx) {
    EditorHostEvent hostEvent = EditorHostEvent::None;
    const Vec4f fullClip{0.0f, 0.0f, static_cast<f32>(viewW), static_cast<f32>(viewH)};

    // Clamp active material index safely
    if (!scene.materials().empty()) {
        activeMaterial_ = std::min<u32>(activeMaterial_, static_cast<u32>(scene.materials().size()) - 1u);
    } else {
        activeMaterial_ = 0;
    }

    // 1. Handle active numeric text editing keyboard input BEFORE layout
    if (editFieldId_ != kNumNone) {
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
                } else {
                    applyMaterialField(scene, bus, editFieldId_, parsed);
                }
            }
            editFieldId_ = kNumNone;
            editBuffer_.clear();
        } else if (input.keyPressed == VK_ESCAPE) {
            editFieldId_ = kNumNone;
            editBuffer_.clear();
        }
    }

    // 2. Handle active label scrubbing drag (live Float64 update, Escape reverts, release commits 1 Undo!)
    if (scrubFieldId_ != kNumNone) {
        if (input.keyPressed == VK_ESCAPE) {
            // Revert cleanly with zero Undo entry
            if (scrubFieldId_ <= kSclZ && scene.isAlive(scrubEntity_)) {
                if (scrubAffectsPivot_) scene.setLocalPivot(scrubEntity_, scrubBeforePivot_);
                else                    scene.setLocalTransform(scrubEntity_, scrubBeforeLocal_);
            } else if (scrubFieldId_ >= kMatHue && activeMaterial_ < scene.materials().size()) {
                scene.updateMaterial(activeMaterial_, scrubBeforeMat_);
            }
            scrubFieldId_ = kNumNone;
            scrubMutated_ = false;
        } else if (input.leftDown) {
            const f64 dx = static_cast<f64>(input.mouseX - scrubStartMouseX_);
            if (std::abs(dx) > 1.5) {
                f64 step = 0.01;
                if (scrubFieldId_ >= kRotX && scrubFieldId_ <= kRotZ) step = 0.5;
                else if (scrubFieldId_ >= kSclX && scrubFieldId_ <= kSclZ) step = 0.005;
                else if (scrubFieldId_ == kMatHue) step = 0.8;
                else if (scrubFieldId_ == kMatIor) step = 0.004;
                else if (scrubFieldId_ >= kMatSat) step = 0.35;
                if (input.shiftDown) step *= 0.1; // Fine precision scrub

                const f64 nextVal = scrubStartValue_ + dx * step;
                if (scrubFieldId_ <= kSclZ) {
                    applyCoordField(scene, bus, gizmo.coordSpace(), gizmo.pivotEdit(), scrubFieldId_, nextVal, false);
                } else {
                    applyMaterialField(scene, bus, scrubFieldId_, nextVal);
                }
                scrubMutated_ = true;
            }
        } else {
            // Released: commit ONE Undo transaction if mutated
            if (scrubMutated_ && scrubFieldId_ <= kSclZ && scene.isAlive(scrubEntity_)) {
                const u32 slot = scene.toDense(scrubEntity_);
                TransformDeltaEntry entry{};
                entry.items.push_back({
                    scrubEntity_,
                    scrubBeforeLocal_,
                    scene.localTransforms()[slot],
                    scrubBeforePivot_,
                    scene.localPivots()[slot],
                    scrubAffectsPivot_
                });
                bus.dispatch("transform.commitDelta", {{"delta", std::move(entry)}});
            }
            scrubFieldId_ = kNumNone;
            scrubMutated_ = false;
        }
    }

    // 3. Handle Objects Browser wheel scroll & scrollbar dragging
    const u32 totalEntities = scene.count();
    const f64 maxScrollRows = std::max(0.0, static_cast<f64>(totalEntities) - static_cast<f64>(browserVisibleRows_));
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

    // 4. Emit 3D Viewport Overlays FIRST (3D Transform Gizmo + Marquee Box) so UI panels always stay cleanly above them!
    uiRenderer.beginFrame(viewW, viewH);
    if (!gizmoDrawList.empty()) {
        emitGizmoOverlay(uiRenderer, gizmoDrawList, fullClip);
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

    constexpr f32 kMarginDip   = 10.0f;
    constexpr f32 kToolbarHDip = 40.0f;
    constexpr f32 kLeftWDip    = 248.0f;
    constexpr f32 kRightWDip   = 286.0f;
    constexpr f32 kShelfHDip   = 62.0f;

    const u32 panelBg     = packRgba8(19, 22, 28, 232);
    const u32 panelBorder = packRgba8(58, 66, 80, 215);
    const u32 headerCol   = packRgba8(112, 206, 255, 255);
    const u32 mutedCol    = packRgba8(148, 160, 180, 255);
    const u32 textCol     = packRgba8(224, 230, 240, 255);

    // -------------------------------------------------------------------------
    // A. TOP FLOATING TOOLBAR
    // -------------------------------------------------------------------------
    {
        BoxStyle bar{};
        bar.dir         = FlexDir::Row;
        bar.align       = Align::Center;
        bar.gap         = 5.0f;
        bar.padX        = 8.0f;
        bar.padY        = 5.0f;
        bar.posLeftDip  = kMarginDip;
        bar.posTopDip   = kMarginDip;
        bar.radiusDip   = 8.0f;
        bar.borderWidth = 1.0f;
        bar.bgColor     = panelBg;
        bar.borderColor = panelBorder;
        bar.blocksViewportInput = true;
        yoga.beginBox(bar);

        yoga.addText("FRAME", FontKind::Sans, 12.5f, headerCol);
        yoga.addButton("Open",    kActBaseHost + static_cast<u32>(EditorHostEvent::OpenHash), false, 11.5f, 7.0f, 4.0f);
        yoga.addButton("Save",    kActBaseHost + static_cast<u32>(EditorHostEvent::SaveHash), false, 11.5f, 7.0f, 4.0f);
        yoga.addButton("Undo(" + std::to_string(scene.undoDepth()) + ")",
                       kActBaseHost + static_cast<u32>(EditorHostEvent::Undo), scene.undoDepth() > 0, 11.5f, 7.0f, 4.0f);
        yoga.addButton("Redo",    kActBaseHost + static_cast<u32>(EditorHostEvent::Redo), scene.redoDepth() > 0, 11.5f, 7.0f, 4.0f);

        yoga.addButton("+Box",    kActBaseHost + static_cast<u32>(EditorHostEvent::CreateBox), false, 11.5f, 7.0f, 4.0f);
        yoga.addButton("+Sph",    kActBaseHost + static_cast<u32>(EditorHostEvent::CreateSphere), false, 11.5f, 7.0f, 4.0f);
        yoga.addButton("+Patch",  kActBaseHost + static_cast<u32>(EditorHostEvent::CreateSplinePatch), false, 11.5f, 7.0f, 4.0f);

        yoga.addButton("Solid",   kActBaseHost + static_cast<u32>(EditorHostEvent::SetModeSolid),
                       state.shadingMode == render::ShadingMode::Solid, 11.5f, 7.0f, 4.0f);
        yoga.addButton("Wire",    kActBaseHost + static_cast<u32>(EditorHostEvent::SetModeWire),
                       state.shadingMode == render::ShadingMode::SolidWire, 11.5f, 7.0f, 4.0f);
        yoga.addButton("Mlets",   kActBaseHost + static_cast<u32>(EditorHostEvent::SetModeMeshlets),
                       state.shadingMode == render::ShadingMode::Meshlets, 11.5f, 7.0f, 4.0f);
        yoga.addButton("Curv",    kActBaseHost + static_cast<u32>(EditorHostEvent::SetModeCurvature),
                       state.shadingMode == render::ShadingMode::Curvature, 11.5f, 7.0f, 4.0f);
        yoga.addButton("Render",  kActBaseHost + static_cast<u32>(EditorHostEvent::SetModeRender),
                       state.shadingMode == render::ShadingMode::Render, 11.5f, 7.0f, 4.0f);
        yoga.addButton("R+Wire",  kActBaseHost + static_cast<u32>(EditorHostEvent::SetModeRenderWire),
                       state.shadingMode == render::ShadingMode::RenderWire, 11.5f, 6.0f, 4.0f);
        {
            std::string dlssLbl = "PT:Prog";
            bool dlssActive = false;
            if (state.ptDenoiser == render::PathTracerDenoiser::AutoDlssRR &&
                state.dlssQuality != gpu::DlssQuality::Off && state.slCaps.dlssRRSupported) {
                dlssLbl = std::string("DLSS-RR:") + gpu::dlssQualityLabel(state.dlssQuality);
                dlssActive = true;
            } else if (state.ptDenoiser == render::PathTracerDenoiser::DlssSR &&
                       state.dlssQuality != gpu::DlssQuality::Off && state.slCaps.dlssSupported) {
                dlssLbl = std::string("DLSS-SR:") + gpu::dlssQualityLabel(state.dlssQuality);
                dlssActive = true;
            }
            yoga.addButton(dlssLbl, kActBaseHost + static_cast<u32>(EditorHostEvent::CycleDlssMode),
                           dlssActive, 11.0f, 6.0f, 4.0f);
        }

        yoga.addButton(gizmo.coordSpace() == editor::CoordSpace::World ? "World" : "Object",
                       kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleCoordSpace),
                       gizmo.coordSpace() == editor::CoordSpace::Object, 11.5f, 7.0f, 4.0f);
        yoga.addButton("Pivot",   kActBaseHost + static_cast<u32>(EditorHostEvent::TogglePivotEdit),
                       gizmo.pivotEdit(), 11.5f, 7.0f, 4.0f);
        yoga.addButton("BoxSel",  kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleMarqueeMode),
                       state.marqueeMode, 11.5f, 7.0f, 4.0f);

        yoga.addButton(state.enableHiZ ? "Hi-Z" : "HiZ:0",
                       kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleHiZ), state.enableHiZ, 11.5f, 7.0f, 4.0f);
        yoga.addButton(state.enableAutoLod ? "LOD:1" : "LOD:0",
                       kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleAutoLod), state.enableAutoLod, 11.5f, 7.0f, 4.0f);

        yoga.addButton("500k",    kActBaseHost + static_cast<u32>(EditorHostEvent::Populate500k),
                       scene.count() > 150000, 11.5f, 7.0f, 4.0f);
        yoga.addButton("2nd",     kActBaseHost + static_cast<u32>(EditorHostEvent::ToggleDetachedView),
                       state.hasDetached, 11.5f, 7.0f, 4.0f);
        yoga.addButton("UI-",     kActBaseHost + static_cast<u32>(EditorHostEvent::UiScaleDown), false, 11.5f, 6.0f, 4.0f);
        yoga.addButton("UI+",     kActBaseHost + static_cast<u32>(EditorHostEvent::UiScaleUp), false, 11.5f, 6.0f, 4.0f);
        yoga.addButton("Obj",     kActToggleBrowser, showBrowser_, 11.5f, 6.0f, 4.0f);
        yoga.addButton("Attr",    kActToggleInspect, showInspector_, 11.5f, 6.0f, 4.0f);
        yoga.endBox();
    }

    // -------------------------------------------------------------------------
    // B. LEFT PANEL — VIRTUALIZED OBJECTS BROWSER (500,000 objects @ ~30 rows!)
    // -------------------------------------------------------------------------
    u32 browserListNode = 0;
    u32 scrollbarNode   = 0;
    u32 firstVisibleRow = 0;
    if (showBrowser_) {
        const f32 topDip = kMarginDip + kToolbarHDip + 8.0f;
        const f32 heightDip = std::max(180.0f, viewHDip - topDip - kMarginDip);

        BoxStyle panel{};
        panel.dir         = FlexDir::Column;
        panel.gap         = 6.0f;
        panel.padX        = 8.0f;
        panel.padY        = 8.0f;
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

        // Header row
        {
            BoxStyle hdr{};
            hdr.dir     = FlexDir::Row;
            hdr.align   = Align::Center;
            hdr.justify = Justify::SpaceBetween;
            hdr.flexShrink = 0.0f;
            yoga.beginBox(hdr);
            yoga.addText("OBJECTS (" + fmtNum(totalEntities) + ")", FontKind::Sans, 11.5f, headerCol);
            yoga.addButton("Find", kActBrowserJumpSel, false, 10.5f, 6.0f, 2.5f);
            yoga.endBox();
        }

        // Virtualized list container + vertical scrollbar
        const f32 listHDip = std::max(60.0f, heightDip - 62.0f);
        constexpr f32 kRowHDip = 21.0f;
        browserVisibleRows_ = std::max<u32>(1u, static_cast<u32>(std::floor(listHDip / (kRowHDip + 2.0f))));
        firstVisibleRow = static_cast<u32>(std::clamp(std::floor(browserScrollRows_), 0.0,
                                                      std::max(0.0, static_cast<f64>(totalEntities) - 1.0)));
        const u32 endRow = std::min<u32>(totalEntities, firstVisibleRow + browserVisibleRows_);

        {
            BoxStyle split{};
            split.dir      = FlexDir::Row;
            split.gap      = 4.0f;
            split.flexGrow = 1.0f;
            split.clipChildren = true;
            browserListNode = yoga.beginBox(split);

            // Rows column (ONLY visible ~25..35 rows are ever instantiated!)
            {
                BoxStyle rowsBox{};
                rowsBox.dir      = FlexDir::Column;
                rowsBox.gap      = 2.0f;
                rowsBox.flexGrow = 1.0f;
                rowsBox.clipChildren = true;
                yoga.beginBox(rowsBox);

                const auto& names  = scene.names();
                const auto& flags  = scene.flags();
                const auto& colors = scene.colors();
                const auto& depths = scene.depths();

                for (u32 slot = firstVisibleRow; slot < endRow; ++slot) {
                    const u32 rowOff = slot - firstVisibleRow;
                    const bool isSel = (flags[slot] & kEntitySelected) != 0;
                    const bool isVis = (flags[slot] & kEntityVisible) != 0;

                    BoxStyle row{};
                    row.dir         = FlexDir::Row;
                    row.align       = Align::Center;
                    row.gap         = 5.0f;
                    row.padX        = 5.0f;
                    row.heightDip   = kRowHDip;
                    row.flexShrink  = 0.0f;
                    row.radiusDip   = 4.0f;
                    row.interactive = true;
                    row.blocksViewportInput = true;
                    row.bgColor      = isSel ? packRgba8(44, 114, 168, 225) : packRgba8(28, 32, 40, 170);
                    row.hoverBgColor = isSel ? packRgba8(54, 132, 192, 235) : packRgba8(42, 48, 60, 210);
                    if (isSel) {
                        row.borderWidth = 1.0f;
                        row.borderColor = packRgba8(96, 194, 255, 235);
                    }
                    yoga.beginBox(row, kActRowSelectBase + rowOff);

                    // Visibility eye button
                    BoxStyle eye{};
                    eye.widthDip    = 14.0f;
                    eye.heightDip   = 14.0f;
                    eye.radiusDip   = 3.0f;
                    eye.flexShrink  = 0.0f;
                    eye.align       = Align::Center;
                    eye.justify     = Justify::Center;
                    eye.interactive = true;
                    eye.bgColor      = isVis ? packRgba8(62, 148, 112, 210) : packRgba8(54, 58, 68, 180);
                    eye.hoverBgColor = packRgba8(88, 186, 144, 235);
                    yoga.beginBox(eye, kActRowEyeBase + rowOff);
                    yoga.addText(isVis ? "o" : "-", FontKind::Mono, 9.5f, packRgba8(240, 246, 252, 255));
                    yoga.endBox();

                    // Hierarchy indent spacer
                    const u32 indSteps = std::min<u32>(depths[slot], 5u);
                    if (indSteps > 0) {
                        BoxStyle ind{};
                        ind.widthDip   = static_cast<f32>(indSteps) * 8.0f;
                        ind.heightDip  = 2.0f;
                        ind.flexShrink = 0.0f;
                        yoga.beginBox(ind);
                        yoga.endBox();
                    }

                    // Color accent dot
                    BoxStyle dot{};
                    dot.widthDip   = 8.0f;
                    dot.heightDip  = 8.0f;
                    dot.radiusDip  = 4.0f;
                    dot.flexShrink = 0.0f;
                    dot.bgColor    = colors[slot] | 0xFF000000u;
                    yoga.beginBox(dot);
                    yoga.endBox();

                    const std::string& nm = names[slot];
                    std::string disp = nm.empty() ? ("Object #" + std::to_string(slot)) : nm;
                    yoga.addText(truncateLabel(disp, 20), FontKind::Sans, 11.0f,
                                 isVis ? (isSel ? packRgba8(250, 253, 255, 255) : textCol) : mutedCol);

                    yoga.endBox();
                }
                yoga.endBox();
            }

            // Virtualized scrollbar track + thumb
            {
                BoxStyle track{};
                track.widthDip   = 8.0f;
                track.flexShrink = 0.0f;
                track.radiusDip  = 4.0f;
                track.bgColor    = packRgba8(30, 34, 42, 210);
                track.blocksViewportInput = true;
                scrollbarNode = yoga.beginBox(track);

                if (totalEntities > browserVisibleRows_) {
                    const f32 ratio = std::clamp(static_cast<f32>(browserVisibleRows_) / static_cast<f32>(totalEntities), 0.06f, 1.0f);
                    const f32 thumbH = std::max(18.0f, listHDip * ratio);
                    const f32 maxTop = std::max(0.0f, listHDip - thumbH);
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

        // Footer range readout
        {
            const u32 shownStart = totalEntities > 0 ? (firstVisibleRow + 1u) : 0u;
            const u32 shownEnd   = endRow;
            yoga.addText("Rows " + fmtNum(shownStart) + "-" + fmtNum(shownEnd) + " | Sel: " + fmtNum(scene.selectedCount()),
                         FontKind::Mono, 10.0f, mutedCol);
        }

        yoga.endBox();
    }

    // -------------------------------------------------------------------------
    // C. RIGHT PANEL — ATTRIBUTES / COORDINATE MANAGER + MATERIAL + GPU TELEMETRY
    // -------------------------------------------------------------------------
    if (showInspector_) {
        const f32 topDip = kMarginDip + kToolbarHDip + 8.0f;
        const f32 heightDip = std::max(220.0f, viewHDip - topDip - kMarginDip);

        BoxStyle panel{};
        panel.dir         = FlexDir::Column;
        panel.gap         = 5.0f;
        panel.padX        = 10.0f;
        panel.padY        = 8.0f;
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

        // Helper: emits a crisp numeric triple row (e.g. Pos: [X 0.00] [Y 0.00] [Z 0.00]) with click-edit + label-scrub!
        auto addNumericRow3 = [&](const char* title, u32 id0, u32 id1, u32 id2, Vec3d vals, const char* fmt) {
            BoxStyle row{};
            row.dir        = FlexDir::Row;
            row.align      = Align::Center;
            row.gap        = 4.0f;
            row.flexShrink = 0.0f;
            yoga.beginBox(row);

            BoxStyle lblW{};
            lblW.widthDip = 32.0f;
            lblW.flexShrink = 0.0f;
            yoga.beginBox(lblW);
            yoga.addText(title, FontKind::Sans, 10.5f, mutedCol);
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
                cell.padY        = 3.0f;
                cell.flexGrow    = 1.0f;
                cell.radiusDip   = 4.0f;
                cell.borderWidth = 1.0f;
                cell.bgColor     = isEd ? packRgba8(26, 48, 68, 245) : packRgba8(28, 32, 40, 220);
                cell.borderColor = (isEd || isSc) ? packRgba8(92, 196, 255, 255) : packRgba8(62, 70, 84, 190);
                cell.interactive = true;
                cell.blocksViewportInput = true;
                yoga.beginBox(cell, kActNumEditBase + ids[k]);

                // Draggable axis scrub badge
                BoxStyle tag{};
                tag.padX        = 2.0f;
                tag.interactive = true;
                tag.flexShrink  = 0.0f;
                yoga.beginBox(tag, kActNumScrubBase + ids[k]);
                yoga.addText(axes[k], FontKind::Mono, 10.5f, axCols[k]);
                yoga.endBox();

                std::string txt = isEd ? (editBuffer_ + "_") : fmtF(vs[k], fmt);
                yoga.addText(truncateLabel(txt, 8), FontKind::Mono, 10.5f, isEd ? packRgba8(255, 255, 255, 255) : textCol);
                yoga.endBox();
            }
            yoga.endBox();
        };

        // 1. Coordinate Manager section
        {
            std::string coordHdr = "COORDINATES (" +
                                   std::string(gizmo.coordSpace() == editor::CoordSpace::World ? "World" : "Object") +
                                   (gizmo.pivotEdit() ? " / PIVOT" : "") + ")";
            yoga.addText(coordHdr, FontKind::Sans, 11.5f, headerCol);

            const EntityId sel = scene.selectedEntity();
            if (sel.isValid() && scene.isAlive(sel)) {
                const u32 slot = scene.toDense(sel);
                const std::string& nm = scene.names()[slot];
                yoga.addText(truncateLabel(nm.empty() ? ("Entity #" + std::to_string(slot)) : nm, 30) +
                             (scene.selectedCount() > 1 ? (" (+" + std::to_string(scene.selectedCount() - 1) + ")") : ""),
                             FontKind::Sans, 11.0f, packRgba8(240, 246, 255, 255));

                Vec3d p{}, r{}, s{};
                readSelectedCoords(scene, gizmo.coordSpace(), gizmo.pivotEdit(), p, r, s);
                addNumericRow3("Pos", kPosX, kPosY, kPosZ, p, "%.2f");
                addNumericRow3("Rot", kRotX, kRotY, kRotZ, r, "%.1f");
                if (!gizmo.pivotEdit()) {
                    addNumericRow3("Scl", kSclX, kSclY, kSclZ, s, "%.2f");
                }
                yoga.addText("Click value to type | Drag X/Y/Z to scrub", FontKind::Sans, 9.5f, mutedCol);
            } else {
                yoga.addText("No object selected (Click or BoxSel)", FontKind::Sans, 11.0f, mutedCol);
            }
        }

        // Divider
        {
            BoxStyle sep{};
            sep.heightDip  = 1.0f;
            sep.flexShrink = 0.0f;
            sep.bgColor    = packRgba8(58, 66, 80, 180);
            yoga.beginBox(sep);
            yoga.endBox();
        }

        // 2. Active Material Inspector section
        {
            const auto& mats = scene.materials();
            if (!mats.empty() && activeMaterial_ < mats.size()) {
                const MaterialRecord& m = mats[activeMaterial_];
                yoga.addText("MATERIAL: " + truncateLabel(m.name, 22), FontKind::Sans, 11.5f, headerCol);

                auto addMatPair = [&](const char* l0, u32 id0, f64 v0, const char* f0,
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
                        const bool isEd = (editFieldId_ == ids[k]);
                        const bool isSc = (scrubFieldId_ == ids[k]);
                        BoxStyle cell{};
                        cell.dir         = FlexDir::Row;
                        cell.align       = Align::Center;
                        cell.justify     = Justify::SpaceBetween;
                        cell.padX        = 5.0f;
                        cell.padY        = 3.0f;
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
                        yoga.addText(ls[k], FontKind::Sans, 10.5f, mutedCol);
                        yoga.endBox();

                        std::string txt = isEd ? (editBuffer_ + "_") : fmtF(vs[k], fs[k]);
                        yoga.addText(truncateLabel(txt, 7), FontKind::Mono, 10.5f, textCol);
                        yoga.endBox();
                    }
                    yoga.endBox();
                };

                addMatPair("Hue",   kMatHue,   m.h,     "%.0f", "Sat",   kMatSat,   m.s,     "%.0f");
                addMatPair("Light", kMatLit,   m.l,     "%.0f", "Rough", kMatRough, m.rough, "%.0f");
                addMatPair("Metal", kMatMetal, m.metal, "%.0f", "Opac",  kMatOpac,  m.opac,  "%.0f");
                addMatPair("IOR",   kMatIor,   m.ior,   "%.2f", "SSS",   kMatSss,   m.sss,   "%.0f");
            } else {
                yoga.addText("MATERIAL: Inline Scene Colors", FontKind::Sans, 11.0f, mutedCol);
            }
        }

        // Divider
        {
            BoxStyle sep{};
            sep.heightDip  = 1.0f;
            sep.flexShrink = 0.0f;
            sep.bgColor    = packRgba8(58, 66, 80, 180);
            yoga.beginBox(sep);
            yoga.endBox();
        }

        // 3. Compact GPU Telemetry section
        {
            yoga.addText(truncateLabel(adapterName, 32), FontKind::Sans, 11.0f, packRgba8(230, 238, 248, 255));
            yoga.addText("FPS: " + fmtF(state.smoothedFps, "%.1f") + "   GPU: " + fmtF(profiler.totalGpuMs()) + " ms",
                         FontKind::Mono, 11.0f, packRgba8(116, 236, 178, 255));
            const u32 drawn = cullStats.pass1Instances + cullStats.pass2Instances;
            const f32 cullPct = scene.count() > 0 ? (100.0f * (1.0f - static_cast<f32>(drawn) / static_cast<f32>(scene.count()))) : 0.0f;
            yoga.addText("Drawn: " + fmtNum(drawn) + " (" + fmtF(cullPct, "%.1f") + "% cull)",
                         FontKind::Mono, 10.5f, textCol);
            yoga.addText("Mlets: " + fmtNum(cullStats.totalVisMeshlets) + " | Tex: " + std::to_string(matSys.decodedTextureCount()),
                         FontKind::Mono, 10.5f, mutedCol);
            if (render::isRenderShadingMode(state.shadingMode) && state.ptStatus.dxrActive) {
                std::string ptLine = "DXR: " + state.ptStatus.activeDenoiserLabel + " | " +
                                     std::to_string(state.ptStatus.accumulatedSpp) + " spp";
                yoga.addText(truncateLabel(ptLine, 34), FontKind::Mono, 10.5f, packRgba8(120, 212, 255, 255));
                std::string resLine = "Res: " + std::to_string(state.ptStatus.renderWidth) + "x" +
                                      std::to_string(state.ptStatus.renderHeight) + " -> " +
                                      std::to_string(state.ptStatus.outputWidth) + "x" +
                                      std::to_string(state.ptStatus.outputHeight);
                yoga.addText(resLine, FontKind::Mono, 10.0f, mutedCol);
            }
            if (!state.slCaps.statusSummary.empty()) {
                yoga.addText("SL: " + truncateLabel(state.slCaps.statusSummary, 30),
                             FontKind::Mono, 10.0f, packRgba8(152, 224, 152, 255));
            }
            for (const auto& pt : profiler.timings()) {
                yoga.addText(" " + std::string(pt.name) + ": " + fmtF(pt.ms) + " ms",
                             FontKind::Mono, 10.0f, packRgba8(146, 162, 186, 255));
            }
            if (!state.statusText.empty()) {
                yoga.addText(truncateLabel(state.statusText, 34), FontKind::Sans, 10.0f, headerCol);
            }
        }

        yoga.endBox();
    }

    // -------------------------------------------------------------------------
    // D. BOTTOM BAR — MATERIALS SHELF (Color & Bindless Texture Swatches)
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
        shelf.padY         = 6.0f;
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

        // Controls column
        {
            BoxStyle ctl{};
            ctl.dir = FlexDir::Column;
            ctl.gap = 3.0f;
            ctl.flexShrink = 0.0f;
            yoga.beginBox(ctl);
            yoga.addButton("+Mat",   kActMatAdd,    false, 10.5f, 7.0f, 3.0f);
            yoga.addButton("Assign", kActMatAssign, scene.selectedCount() > 0 && !scene.materials().empty(), 10.5f, 7.0f, 3.0f);
            yoga.endBox();
        }

        const auto& mats = scene.materials();
        if (mats.empty()) {
            yoga.addText("Materials Shelf — click +Mat or open a .hash scene with materials", FontKind::Sans, 11.0f, mutedCol);
        } else {
            const u32 maxCards = std::max<u32>(1u, static_cast<u32>((shelfW - 120.0f) / 76.0f));
            if (matShelfOffset_ >= mats.size()) matShelfOffset_ = 0;
            if (mats.size() > maxCards) {
                yoga.addButton("<", kActMatPrev, false, 11.0f, 5.0f, 12.0f);
            }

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
                card.gap         = 3.0f;
                card.widthDip    = 68.0f;
                card.heightDip   = 48.0f;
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
                sw.widthDip    = 24.0f;
                sw.heightDip   = 24.0f;
                sw.radiusDip   = 12.0f;
                sw.borderWidth = 1.0f;
                sw.borderColor = packRgba8(220, 230, 245, 160);
                sw.bgColor     = m.previewRgba8() | 0xFF000000u;
                sw.textureSrv  = colorTexSrv; // Renders live decoded WIC bindless texture if mapped!
                yoga.beginBox(sw);
                yoga.endBox();

                yoga.addText(truncateLabel(m.name, 9), FontKind::Sans, 9.5f, isActive ? packRgba8(248, 252, 255, 255) : textCol);
                yoga.endBox();
            }

            if (mats.size() > maxCards) {
                yoga.addButton(">", kActMatNext, false, 11.0f, 5.0f, 12.0f);
            }
        }
        yoga.endBox();
    }

    // Solve Yoga layout and emit all quads!
    yoga.endLayoutAndEmit();

    // Update cached panel rects for next frame's wheel & scrollbar hit checks
    if (showBrowser_) {
        lastBrowserListRect_ = yoga.nodeRectPx(browserListNode);
        lastScrollbarRect_   = yoga.nodeRectPx(scrollbarNode);
    } else {
        lastBrowserListRect_ = {};
        lastScrollbarRect_   = {};
    }
    lastMatShelfRect_ = yoga.nodeRectPx(matShelfNode);

    // 6. Dispatch UI interactions (pressed for scrub, clicked & double-clicked for actions)
    const u32 pressed = yoga.pressedAction();
    if (pressed >= kActNumScrubBase && pressed < kActMatCardBase) {
        const u32 fid = pressed - kActNumScrubBase;
        editFieldId_ = kNumNone;
        scrubFieldId_     = fid;
        scrubStartMouseX_ = input.mouseX;
        scrubStartValue_  = getCurrentNumericValue(scene, gizmo.coordSpace(), gizmo.pivotEdit(), fid);
        scrubMutated_     = false;
        if (fid <= kSclZ) {
            scrubEntity_ = scene.selectedEntity();
            if (scrubEntity_.isValid() && scene.isAlive(scrubEntity_)) {
                const u32 slot = scene.toDense(scrubEntity_);
                scrubBeforeLocal_  = scene.localTransforms()[slot];
                scrubBeforePivot_  = scene.localPivots()[slot];
                scrubAffectsPivot_ = gizmo.pivotEdit();
            }
        } else if (activeMaterial_ < scene.materials().size()) {
            scrubBeforeMat_ = scene.materials()[activeMaterial_];
        }
    }

    const u32 dbl = yoga.doubleClickedAction();
    if (dbl >= kActRowSelectBase && dbl < kActRowEyeBase) {
        const u32 slot = firstVisibleRow + (dbl - kActRowSelectBase);
        if (slot < scene.count()) {
            bus.dispatch("scene.select", {{"entity", scene.entityIds()[slot]}, {"mode", std::string("replace")}});
            hostEvent = EditorHostEvent::FrameSelected;
        }
    }

    const u32 clicked = yoga.clickedAction();
    if (clicked != 0) {
        // Clicking anything other than the active text field closes text editing
        if (editFieldId_ != kNumNone && clicked != kActNumEditBase + editFieldId_) {
            editFieldId_ = kNumNone;
            editBuffer_.clear();
        }

        if (clicked >= kActBaseHost && clicked < kActToggleBrowser) {
            hostEvent = static_cast<EditorHostEvent>(clicked - kActBaseHost);
        } else if (clicked == kActToggleBrowser) {
            showBrowser_ = !showBrowser_;
        } else if (clicked == kActToggleInspect) {
            showInspector_ = !showInspector_;
        } else if (clicked == kActBrowserJumpSel) {
            scrollToSelected(scene);
        } else if (clicked == kActMatAdd) {
            MaterialRecord m{};
            const u32 idx = static_cast<u32>(scene.materials().size()) + 1u;
            m.name  = "Mat " + std::to_string(idx);
            m.h     = static_cast<f64>((idx * 53u) % 360u);
            m.s     = 52.0;
            m.l     = 50.0;
            m.rough = 38.0;
            m.metal = 15.0;
            activeMaterial_ = scene.addMaterial(std::move(m));
        } else if (clicked == kActMatAssign) {
            if (activeMaterial_ < scene.materials().size()) {
                bus.dispatch("material.assign", {{"materialId", activeMaterial_}});
            }
        } else if (clicked == kActMatPrev) {
            if (matShelfOffset_ > 0) --matShelfOffset_;
        } else if (clicked == kActMatNext) {
            if (matShelfOffset_ + 1 < scene.materials().size()) ++matShelfOffset_;
        } else if (clicked >= kActNumEditBase && clicked < kActNumScrubBase) {
            const u32 fid = clicked - kActNumEditBase;
            editFieldId_ = fid;
            editBuffer_  = fmtF(getCurrentNumericValue(scene, gizmo.coordSpace(), gizmo.pivotEdit(), fid), "%.3f");
        } else if (clicked >= kActMatCardBase && clicked < kActRowSelectBase) {
            const u32 mIdx = clicked - kActMatCardBase;
            if (mIdx < scene.materials().size()) activeMaterial_ = mIdx;
        } else if (clicked >= kActRowSelectBase && clicked < kActRowEyeBase) {
            const u32 slot = firstVisibleRow + (clicked - kActRowSelectBase);
            if (slot < scene.count()) {
                std::string mode = input.shiftDown ? "add" : (input.ctrlDown ? "toggle" : "replace");
                bus.dispatch("scene.select", {{"entity", scene.entityIds()[slot]}, {"mode", mode}});
            }
        } else if (clicked >= kActRowEyeBase) {
            const u32 slot = firstVisibleRow + (clicked - kActRowEyeBase);
            if (slot < scene.count()) {
                const bool curVis = (scene.flags()[slot] & kEntityVisible) != 0;
                bus.dispatch("scene.setVisible", {{"entity", scene.entityIds()[slot]}, {"visible", !curVis}});
            }
        }
    }

    return hostEvent;
}

} // namespace frame::ui
