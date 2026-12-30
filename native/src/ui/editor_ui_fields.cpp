#include "core/pure_math.hpp"
#include "editor/animation_edit.hpp"
#include "editor_ui_internal.hpp"
#include "geometry/spline_primitives.hpp"

namespace frame::ui {

using namespace ui_detail;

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
            const Mat4d lf = scene.localFrames()[sl].millimetres();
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
            if (outRawVal) *outRawVal = lp->percent();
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
            outPropPath = (fid == kExtBevel) ? "extrude.startBevel" : "extrude.endBevel";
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
    } else if (fid == kUniteSmooth) {
        if (const auto* up = scene.uniteParams(selE)) {
            outCh = AnimChannelKind::CustomProperty;
            const bool metres = scene.animation().findTrack(outGuid, outCh, "unite.smoothing") != nullptr;
            outPropPath = metres ? "unite.smoothing" : "param:smoothing";
            if (outRawVal) *outRawVal = metres ? up->smoothingMm * 0.001 : up->smoothingMm;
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

    if (n > 0u) {
        if (curvesViewMode_ >= 1u) {
            u32 norm[3]{0u, 1u, 2u};
            const u32 cnt = editor::anim_edit::normalizeDepAxes(
                n, curvesViewMode_,
                axes.empty() ? std::span<const u32>(curvesAxisIdx_) : std::span<const u32>(axes),
                norm);
            for (u32 i = 0; i < cnt; ++i) curvesAxisIdx_[i] = norm[i];
        } else {
            curvesAxisIdx_[0] = axes.empty() ? 0u : std::min(axes[0], n - 1u);
            curvesAxisIdx_[1] = (n > 1u) ? (curvesAxisIdx_[0] == 0u ? 1u : 0u) : 0u;
            u32 third = 0u;
            if (n > 2u) {
                for (u32 c = 0u; c < n; ++c) {
                    if (c != curvesAxisIdx_[0] && c != curvesAxisIdx_[1]) { third = c; break; }
                }
            }
            curvesAxisIdx_[2] = third;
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
        if (effMode >= 1u) {
            u32 norm[3]{0u, 1u, 2u};
            const u32 cnt = editor::anim_edit::normalizeDepAxes(
                n, effMode, std::span<const u32>(curvesAxisIdx_), norm);
            for (u32 i = 0; i < cnt; ++i) outAxes.push_back(norm[i]);
        } else {
            outAxes.push_back(std::min(curvesAxisIdx_[0], n - 1u));
        }
    }

    const auto& tl = scene.animation().timeline();
    if (effMode == 0u) {
        outSamples = static_cast<u32>(collectCurvesSampleFrames(visible, tl.startFrame, tl.endFrame).size());
        outTriangles = 0u;
    } else {
        const auto plot = anim::curvesDependency(*visible[outAxes[0]], *visible[outAxes[1]],
                                                 effMode == 2u ? visible[outAxes[2]] : nullptr);
        outSamples = static_cast<u32>(plot.points.size());
        outTriangles = static_cast<u32>(plot.triangles.size());
    }
    return true;
}

void EditorUi::handleDocKeyInput(SceneStore& scene, const gpu::WindowInputState& input) {
    auto& doc = scene.documentation();
    const auto& txt = doc.text();
    docCaret_ = std::min(docCaret_, txt.size());
    while (docCaret_ < txt.size() && (u8(txt[docCaret_]) & 0xc0) == 0x80) --docCaret_;
    const bool docCtrl  = input.keyPressedCtrl || input.ctrlDown;
    const bool docShift = input.shiftDown;

    if (input.keyPressed == VK_ESCAPE) {
        if (!standaloneDocOpen_) editingDoc_ = false;
        doc.sealUndoBarrier();
        return;
    }
    if (docCtrl && input.keyPressed == 'Z') {
        if (docShift) doc.redo(&docCaret_);
        else          doc.undo(&docCaret_);
        return;
    }
    if (docCtrl && input.keyPressed == 'Y') {
        doc.redo(&docCaret_);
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
            if (!clean.empty()) {
                if (doc.edit(docCaret_, 0, clean, Clock::nowSeconds(), "insertFromPaste")) docCaret_ += clean.size();
                else showToast("Documentation offset exceeds uint32");
            }
        }
        return;
    }
    if (input.keyPressed == VK_LEFT) {
        docCaret_ = utf8PrevChar(txt, docCaret_);
        doc.sealUndoBarrier();
    } else if (input.keyPressed == VK_RIGHT) {
        docCaret_ = utf8NextChar(txt, docCaret_);
        doc.sealUndoBarrier();
    } else if (input.keyPressed == VK_HOME) {
        size_t ls = txt.rfind('\n', docCaret_ > 0 ? docCaret_ - 1 : 0);
        docCaret_ = (ls == std::string::npos || docCaret_ == 0) ? 0 : (ls + 1);
        doc.sealUndoBarrier();
    } else if (input.keyPressed == VK_END) {
        size_t le = txt.find('\n', docCaret_);
        docCaret_ = (le == std::string::npos) ? txt.size() : le;
        doc.sealUndoBarrier();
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
        doc.sealUndoBarrier();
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
        doc.sealUndoBarrier();
    } else if (input.keyPressed == VK_BACK) {
        if (docCaret_ > 0) {
            const size_t prev = utf8PrevChar(txt, docCaret_);
            if (doc.edit(prev, docCaret_ - prev, {}, Clock::nowSeconds(), "deleteContentBackward")) docCaret_ = prev;
        }
    } else if (input.keyPressed == VK_DELETE) {
        if (docCaret_ < txt.size())
            doc.edit(docCaret_, utf8NextChar(txt, docCaret_) - docCaret_, {}, Clock::nowSeconds(), "deleteContentForward");
    } else if (input.keyPressed == VK_RETURN || (!input.textInput.empty() && !input.ctrlDown)) {
        std::string add;
        if (input.keyPressed == VK_RETURN) add = "\n";
        else for (u8 b : input.textInput) if (b >= 32u) add.push_back(static_cast<char>(b));
        if (!add.empty()) {
            if (doc.edit(docCaret_, 0, add, Clock::nowSeconds(), "insertText")) docCaret_ += add.size();
            else showToast("Documentation offset exceeds uint32");
        }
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
    const SceneStore::UndoMark startMark = scene.undoMark();
    scene.updateMaterialWithUndo(origId, beforeMat, afterMat);
    activeMaterial_ = scene.deduplicateMaterialIfIdenticalWithUndo(origId);
    scene.coalesceUndoEntriesSince(startMark, undoLabel ? undoLabel : "Edit Material");
}

void EditorUi::ensureEditableMaterial(SceneStore& scene, editor::CommandBus& bus) {
    (void)bus;
    if (activeMaterial_ >= scene.materials().size()) return;
    const bool isDef = scene.isDefaultMaterial(activeMaterial_);
    // In Materials Shelf focus, editing a non-Default material modifies the shared material directly!
    if (selectionArea_ == SelectionArea::Materials && !isDef) return;
    if (matAutoSplitActive_) return;
    std::vector<std::pair<EntityId, u32>> before;
    const u32 temp = scene.beginAutoSplitMaterialEdit(activeMaterial_, scene.selectedEntities(), before);
    if (temp == kInvalidU32) return;
    if (isScrubbing()) {
        matAutoSplitActive_ = true;
        matAutoSplitOrigId_ = activeMaterial_;
        matAutoSplitTempId_ = temp;
        matAutoSplitBeforeAssigns_ = std::move(before);
        activeMaterial_ = temp;
    } else {
        // The slot/key edit follows this call. Its untouched clone must stay
        // separate even though it still matches the source exactly.
        activeMaterial_ = scene.commitAutoSplitMaterialEdit(temp, activeMaterial_, before, false);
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
        const f64 uScale  = scene.displayUnit().perMeter();
        const Vec3d rawP  = frame.translationVec();
        const Vec3d rawR  = Mat4d::extractEulerXYZ(frame) * (180.0 / kPiD);
        const Vec3d rawS  = frame.columnLengths();
        using namespace editor::transform;
        const f64 pTol = coordDisplayZeroTolerance(Channel::Position, rawP * 1000.0, rawS * 1000.0);
        const f64 rTol = coordDisplayZeroTolerance(Channel::Rotation, rawP * 1000.0, rawS * 1000.0);
        const f64 sTol = coordDisplayZeroTolerance(Channel::Size,     rawP * 1000.0, rawS * 1000.0);
        const f64 dispPerMm = uScale / 1000.0;
        outPos    = {clampDisplayZeroValue(rawP.x * 1000.0, pTol) * dispPerMm,
                     clampDisplayZeroValue(rawP.y * 1000.0, pTol) * dispPerMm,
                     clampDisplayZeroValue(rawP.z * 1000.0, pTol) * dispPerMm};
        outRotDeg = {clampDisplayZeroValue(rawR.x, rTol),
                     clampDisplayZeroValue(rawR.y, rTol),
                     clampDisplayZeroValue(rawR.z, rTol)};
        outSize   = {clampDisplayZeroValue(rawS.x * 1000.0, sTol) * dispPerMm,
                     clampDisplayZeroValue(rawS.y * 1000.0, sTol) * dispPerMm,
                     clampDisplayZeroValue(rawS.z * 1000.0, sTol) * dispPerMm};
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
    const u8  unU8      = scene.savedDisplayUnit();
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
    const f64 uScale     = scene.displayUnit().perMeter();
    const bool single = !ctx.symActive && !hasCompSel && ctx.rootsSpan().size() == 1;
    const auto rawPos = single
        ? scene.objectFrameMm(scene.toDense(ctx.rootsSpan().front()), space == editor::CoordSpace::Object).translationVec()
        : relative.translationVec() * 1000.;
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

    using namespace editor::transform;
    const Vec3d sizeMm = sizeM * 1000.0;
    const f64 posTol = coordDisplayZeroTolerance(Channel::Position, rawPos, sizeMm);
    const f64 rotTol = coordDisplayZeroTolerance(Channel::Rotation, rawPos, sizeMm);
    const f64 szTol  = coordDisplayZeroTolerance(Channel::Size,     rawPos, sizeMm);
    const f64 displayPerMm = uScale / 1000.;
    outPos = {
        clampDisplayZeroValue(rawPos.x, posTol) * displayPerMm,
        clampDisplayZeroValue(rawPos.y, posTol) * displayPerMm,
        clampDisplayZeroValue(rawPos.z, posTol) * displayPerMm
    };
    outRotDeg = {
        clampDisplayZeroValue(rawRot.x, rotTol),
        clampDisplayZeroValue(rawRot.y, rotTol),
        clampDisplayZeroValue(rawRot.z, rotTol)
    };
    outSize = {
        clampDisplayZeroValue(sizeMm.x, szTol) * displayPerMm,
        clampDisplayZeroValue(sizeMm.y, szTol) * displayPerMm,
        clampDisplayZeroValue(sizeMm.z, szTol) * displayPerMm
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
        const f64 invUnit = 1.0 / scene.displayUnit().perMeter();
        const bool isWorld = (space == editor::CoordSpace::World);
        Mat4d curFrame = isWorld ? Mat4d::mulAffine(world, curLocal) : curLocal;
        Vec3d pos = curFrame.translationVec();
        Vec3d rot = Mat4d::extractEulerXYZ(curFrame) * (180.0 / kPiD);
        Vec3d scl = curFrame.columnLengths();
        if (fieldId >= kPosX && fieldId <= kPosZ) {
            const f64 m = newValue * invUnit;
            if (!std::isfinite(m * 1000.0)) return;
            if (fieldId == kPosX) pos.x = m;
            else if (fieldId == kPosY) pos.y = m;
            else pos.z = m;
            curFrame.m[12] = pos.x; curFrame.m[13] = pos.y; curFrame.m[14] = pos.z;
        } else if (fieldId >= kRotX && fieldId <= kRotZ) {
            const f64 deg = std::remainder(newValue, 360.0);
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
            if (!(curLen > 0)) return;
            const f64 ratio = newValue * invUnit / curLen;
            if (!(ratio > 0) || !std::isfinite(ratio)) return;
            curFrame.m[ax * 4 + 0] *= ratio;
            curFrame.m[ax * 4 + 1] *= ratio;
            curFrame.m[ax * 4 + 2] *= ratio;
        } else {
            return;
        }
        const Mat4d nextLocal = isWorld ? Mat4d::mulAffine(Mat4d::inverseAffine(world), curFrame) : curFrame;
        Mat4d inverse{};
        if (!SceneFrame(nextLocal).finite() || !Mat4d::tryInverseAffine(nextLocal, inverse)) return;
        uvProjDirty_      = true;
        uvProjRecordUndo_ = recordUndo;
        uvProjBeforeHad_  = hadCustom;
        uvProjBeforeMat_  = curLocal;
        uvProjAfterMat_   = nextLocal;
        return;
    }
    SelectionCoordContext ctx{};
    if (!buildSelectionCoordContext(scene, space, meshes, compSel, ctx)) return;

    const bool hasCompEdit = (!pivotEdit && ctx.rootsSpan().size() == 1 && compSel &&
                              (!compSel->vertices.empty() || !compSel->edges.empty() || !compSel->faces.empty()));
    const f64 unitScale = scene.displayUnit().perMeter();
    if (fieldId >= kPosX && fieldId <= kPosZ && !pivotEdit && !hasCompEdit && !ctx.symActive &&
        ctx.rootsSpan().size() == 1 && scene.kinds()[scene.toDense(ctx.rootsSpan().front())] != EntityKind::Camera) {
        scene.setObjectPositionMm(ctx.rootsSpan().front(), fieldId - kPosX, newValue * (1000. / unitScale),
                                space != editor::CoordSpace::World, recordUndo);
        return;
    }
    using namespace editor::transform;
    const auto toMmMat = [](Mat4d m) {
        m.m[12] *= 1000.0; m.m[13] *= 1000.0; m.m[14] *= 1000.0;
        return m;
    };
    const auto toMetreMat = [](Mat4d m) {
        m.m[12] *= 0.001; m.m[13] *= 0.001; m.m[14] *= 0.001;
        return m;
    };
    CoordPose pose{};
    CoordPoseRequest poseReq{};
    poseReq.explicitFrame = toMmMat(ctx.selFrame).packedAffine();
    poseReq.flags         = kPoseHasExplicitFrame | (space == editor::CoordSpace::World ? kPoseWorldSpace : 0u);
    if (space != editor::CoordSpace::World) {
        poseReq.refWorld = toMmMat(ctx.refFrame).packedAffine();
        poseReq.flags   |= kPoseHasRefWorld;
    }
    if (computeCoordPose(poseReq, pose) != Status::Ok) return;
    pose.basis = ctx.basis.packedAffine();

    Channel chan = Channel::Position;
    u32 axis = 0u;
    f64 valCanonical = newValue;
    Vec3d curSizeMm{};
    f64 minFloorMm = 0.0;
    if (fieldId >= kPosX && fieldId <= kPosZ) {
        chan = Channel::Position;
        axis = fieldId - kPosX;
        valCanonical = newValue * (1000.0 / unitScale);
    } else if (fieldId >= kRotX && fieldId <= kRotZ) {
        chan = Channel::Rotation;
        axis = fieldId - kRotX;
    } else if (fieldId >= kSclX && fieldId <= kSclZ && !pivotEdit) {
        chan = Channel::Size;
        axis = fieldId - kSclX;
        valCanonical = newValue * (1000.0 / unitScale);
        f64 restMaxM = 0.0, worldSpanM = 0.0;
        Vec3d mn{}, mx{};
        if (measureRootsBoundsInBasis(scene, ctx.rootsSpan(), ctx.basis, ctx.symActive, ctx.symSourceToOcc,
                                      meshes, compSel, mn, mx, &restMaxM, &worldSpanM)) {
            curSizeMm = Vec3d{std::max(0.0, mx.x - mn.x), std::max(0.0, mx.y - mn.y), std::max(0.0, mx.z - mn.z)} * 1000.0;
        } else {
            curSizeMm  = ctx.selFrame.columnLengths() * 1000.0;
            worldSpanM = std::max({curSizeMm.x, curSizeMm.y, curSizeMm.z}) * 0.001;
        }
        minFloorMm = minimumScaleSize(restMaxM * 1000.0, worldSpanM * 1000.0);
    } else {
        return;
    }

    WorldDelta wd{};
    if (buildNumericDelta(pose, curSizeMm, minFloorMm, chan, axis, valCanonical, pivotEdit, false, wd) != Status::Ok) return;

    const Mat4d symOccMm = toMmMat(ctx.symSourceToOcc);
    WorldDelta eff = wd;
    if (ctx.symActive) {
        if (conjugateWorldDelta(wd, symOccMm, eff) != Status::Ok) return;
    }

    const Mat4d effectiveDeltaM = toMetreMat(Mat4d::unpackAffine(eff.delta.data()));
    const bool useStretch = (eff.stretchKind == kStretchAxis);
    const Vec3d effectiveStretchPivotM = eff.pivot * 0.001;
    const Vec3d effectiveStretchAxis   = normalize(eff.axes[0]);
    const f64 stretchRatio             = eff.factors.x;

    if (!SceneFrame(effectiveDeltaM).finite()) return;
    if (useStretch && !SceneFrame(Mat4d::applyStretchAbout(Mat4d::identity(), effectiveStretchAxis,
                                                           stretchRatio, effectiveStretchPivotM)).finite()) return;

    if (hasCompEdit) {
        hasPendingCompCoordDelta_ = true;
        pendingCompDelta_         = effectiveDeltaM;
        pendingCompUseStretch_    = useStretch;
        pendingCompStretchAxis_   = effectiveStretchAxis;
        pendingCompStretchRatio_  = stretchRatio;
        pendingCompStretchPivot_  = effectiveStretchPivotM;
        pendingCompRecordUndo_    = recordUndo;
        pendingCompIsRevert_      = false;
        pendingCompIsLive_        = !recordUndo;
        return;
    }

    const auto applyRoots = ctx.rootsSpan();
    std::vector<EntityId> rowIds;
    std::unordered_map<u32, u32> slotToRow;
    auto ensureRow = [&](EntityId eid) -> u32 {
        const u32 sl = scene.toDense(eid);
        auto [it, inserted] = slotToRow.try_emplace(sl, static_cast<u32>(rowIds.size()));
        if (inserted) rowIds.push_back(eid);
        return it->second;
    };
    std::vector<u32> rootRows;
    rootRows.reserve(applyRoots.size());
    for (EntityId rid : applyRoots) {
        if (!scene.isAlive(rid)) continue;
        const u32 rIdx = ensureRow(rid);
        rootRows.push_back(rIdx);
        const u32 sl = scene.toDense(rid);
        const u32 pSlot = scene.parentSlots()[sl];
        if (pSlot != kInvalidU32 && scene.kinds()[pSlot] != EntityKind::Cloner) {
            ensureRow(scene.entityIds()[pSlot]);
        }
        if (!pivotEdit) {
            std::vector<EntityId> stack;
            for (EntityId ch : scene.childrenOf(rid)) stack.push_back(ch);
            while (!stack.empty()) {
                const EntityId cur = stack.back();
                stack.pop_back();
                if (!scene.isAlive(cur)) continue;
                const u32 cSl = scene.toDense(cur);
                const u32 cpSl = scene.parentSlots()[cSl];
                if (cpSl == kInvalidU32 || scene.kinds()[cpSl] == EntityKind::Cloner) continue;
                ensureRow(cur);
                if (scene.kinds()[cSl] != EntityKind::Cloner) {
                    for (EntityId ch : scene.childrenOf(cur)) stack.push_back(ch);
                }
            }
        }
    }

    std::vector<ObjectDeltaRow> rows(rowIds.size());
    for (size_t i = 0; i < rowIds.size(); ++i) {
        const u32 sl = scene.toDense(rowIds[i]);
        const u32 pSlot = scene.parentSlots()[sl];
        u32 txParent = kInvalidU32;
        if (pSlot != kInvalidU32 && scene.kinds()[pSlot] != EntityKind::Cloner) {
            if (auto it = slotToRow.find(pSlot); it != slotToRow.end()) txParent = it->second;
        }
        rows[i].txParent = txParent;
        rows[i].local    = scene.localFrames()[sl].packedMm();
        rows[i].pivot    = scene.pivotFrames()[sl].packedMm();
        rows[i].world    = scene.liveWorldFrame(sl).packedMm();
    }
    for (u32 rIdx : rootRows) rows[rIdx].flags |= kRootTarget;

    ObjectDeltaHeader hdr{};
    hdr.delta = wd;
    hdr.flags = (pivotEdit ? kObjDeltaEditPivot : 0u) |
                (ctx.symActive ? kObjDeltaHasOccurrence : 0u) |
                (useStretch ? kObjDeltaCheckInvert : 0u);
    if (ctx.symActive) hdr.occurrence = symOccMm.packedAffine();

    if (planObjectDelta(rows, hdr) != Status::Ok) return;

    TransformDeltaEntry entry{};
    entry.items.reserve(rootRows.size());
    for (u32 rIdx : rootRows) {
        if (!(rows[rIdx].flags & kRootChanged)) continue;
        const EntityId rid = rowIds[rIdx];
        const u32 sl = scene.toDense(rid);
        const auto beforeLocal = scene.localFrames()[sl];
        const auto beforePivot = scene.pivotFrames()[sl];
        if (pivotEdit) {
            const auto afterPivot = beforePivot.updatedMm(rows[rIdx].pivot);
            entry.items.push_back({rid, beforeLocal, beforeLocal, beforePivot, afterPivot, true, scene.guids()[sl]});
        } else {
            const auto afterLocal = beforeLocal.updatedMm(rows[rIdx].local);
            entry.items.push_back({rid, beforeLocal, afterLocal, beforePivot, beforePivot, false, scene.guids()[sl]});
        }
    }
    // A single overflowing parent transform must leave the selection intact.
    for (const auto& item : entry.items) {
        if (item.affectsPivot) scene.setLocalPivot(item.id, item.afterPivot);
        else scene.setLocalTransform(item.id, item.afterLocal);
    }
    if (recordUndo && !entry.items.empty()) {
        scene.commitTransformDelta(std::move(entry));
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
        case kMatEmm:      return m.setNumber("emm", newValue);
        case kMatRough:    m.rough       = std::clamp(newValue, 0.0, 100.0); return true;
        case kMatMetal:    m.metal       = std::clamp(newValue, 0.0, 100.0); return true;
        case kMatOpac:     m.opac        = std::clamp(newValue, 0.0, 100.0); return true;
        case kMatBump:     return m.setNumber("bump", newValue);
        case kMatIor:      m.ior         = std::clamp(newValue, 1.0, 4.0); return true;
        case kMatSss:      m.sss         = std::clamp(newValue, 0.0, 100.0); return true;
        case kMatSssRad:   return m.setNumber("sssRadius", newValue);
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
    if (recordUndo) {
        const MaterialRecord before = scene.materials()[activeMaterial_];
        scene.updateMaterialWithUndo(activeMaterial_, before, m);
    } else scene.updateMaterial(activeMaterial_, m);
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

EditorHostEvent EditorUi::applyLightOrGenField(SceneStore& scene, u32 fieldId, f64 newValue, bool recordUndo) {
    if (!std::isfinite(newValue)) return EditorHostEvent::None;
    if ((fieldId == kTlCurFrame || fieldId == kTlTotalFrames) && newValue > TimelineState::maxExactFrame)
        return EditorHostEvent::None;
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
        tl.endFrame = std::max({1.0, tl.startFrame, std::round(newValue)});
        if (tl.currentFrame > tl.endFrame) {
            tl.currentFrame = tl.endFrame;
            scene.animation().evaluateIntoScene(scene, tl.currentFrame);
        }
        return EditorHostEvent::None;
    }
    if (fieldId == kMeshCreaseDeg) {
        pendingCreaseDeg_        = std::clamp(newValue, 0.0, 180.0);
        pendingCreaseRecordUndo_ = recordUndo;
        pendingCreaseBeforeDeg_  = -1.0f;
        return EditorHostEvent::ApplyMeshCreaseAngle;
    }
    if (fieldId == kSoftSelRadius) {
        const f64 radius = newValue / scene.displayUnit().perMeter();
        if (!(radius > 0.0) || !std::isfinite(radius * 1000.0)) return EditorHostEvent::None;
        pendingSoftSelRadius_ = radius;
        return EditorHostEvent::ApplySoftSelRadius;
    }

    const EntityId sel = scene.selectedEntity();
    if (!sel.isValid() || !scene.isAlive(sel)) return EditorHostEvent::None;
    const f64 invSc = 1.0 / scene.displayUnit().perMeter();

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
            if (!cad::QuadSplinePatchParams::validTarget(newValue) || beforeCells == newValue) return EditorHostEvent::None;
            const u32 afterCells  = static_cast<u32>(newValue);
            qt->cells = afterCells;
            scene.markCadDirty();
            if (recordUndo) {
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
            const bool angle = fieldId == kCurvAngle;
            if (!(angle ? CurvatureTag::validAngle(newValue) : CurvatureTag::validDistance(newValue, invSc))) return EditorHostEvent::None;
            const auto field = angle ? &CurvatureTag::angleDeg : fieldId == kCurvSmooth ? &CurvatureTag::smooth : &CurvatureTag::deviation;
            const f64 before = ct->*field, after = angle ? newValue : newValue * invSc;
            if (before == after) return EditorHostEvent::None;
            ct->*field = after;
            scene.markCadDirty();
            if (recordUndo) {
                const Guid128 g = scene.guids()[scene.toDense(sel)];
                HistoryEntry he{}; he.label = "Edit Curvature Tag";
                HistoryCustomOp op{}; op.approxBytes = 128u;
                auto restore = [s = &scene, g, field](f64 value) {
                    if (EntityId e = s->findByGuid(g); e.isValid()) {
                        if (auto* c = s->curvatureTag(e)) { c->*field = value; s->markCadDirty(); }
                    }
                };
                op.undoFn = [restore, before] { restore(before); };
                op.redoFn = [restore, after] { restore(after); };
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
            else if (fieldId == kPhysGravityX) pt->gravity.x = newValue;
            else if (fieldId == kPhysGravityY) pt->gravity.y = newValue;
            else if (fieldId == kPhysGravityZ) pt->gravity.z = newValue;
            else if (fieldId == kPhysGroundY)  pt->groundY = newValue * invSc;
            else if (fieldId == kPhysIters) {
                if (!SplinePhysicsTag::validSubsteps(newValue)) return EditorHostEvent::None;
                pt->iterations = static_cast<u32>(newValue);
            }
            else if (fieldId == kPhysVertMass) {
                if (!SplinePhysicsTag::validMass(newValue)) return EditorHostEvent::None;
                pt->vertexMass = newValue;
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
    if (fieldId == kPlantSeed && !(newValue >= 0 && newValue <= UINT32_MAX && std::floor(newValue) == newValue))
        return EditorHostEvent::None;
    const auto patchPlant = [&](plants::PlantParams& next) {
        if (fieldId == kPlantSeed) next.seed = static_cast<u32>(newValue);
        else if (fieldId == kPlantDay) next.dayOfYear = std::round(std::clamp(newValue, 1.0, 365.0));
        else (fieldId == kPlantGrowth ? next.growth : next.density) = std::clamp(newValue, 0.0, 100.0);
    };
    if (fieldId >= kPlantSeed && fieldId <= kPlantDensity) {
        for (EntityId target : targets) if (const auto* plant = scene.plantParams(target)) {
            auto next = *plant;
            patchPlant(next);
            if (!plants::plantExpansionFits(next)) return EditorHostEvent::None;
        }
    }
    if (fieldId == kUniteRes) {
        if (!unite_kernel::valid_resolution(newValue)) return EditorHostEvent::None;
        for (EntityId target : targets)
            if (!scene.uniteResolutionFits(static_cast<u32>(newValue), target)) return EditorHostEvent::None;
    }
    if (fieldId == kSplineSubdiv) {
        if (!patch_lod::validSubdivision(newValue)) return EditorHostEvent::None;
        for (EntityId target : targets) {
            const auto* sp = scene.splinePatchParams(target);
            if (!scene.organicPatchFits(static_cast<u32>(newValue), target, sp && sp->hasPatchUV))
                return EditorHostEvent::None;
        }
    }
    const bool batchUndo = recordUndo && targets.size() > 1u;
    auto beforeSnaps = batchUndo ? scene.beginAttributes(targets) : std::vector<SceneStore::AttributeEdit>{};
    const bool perItemUndo = recordUndo && !batchUndo;

    for (EntityId tgt : targets) {
        if (!scene.isAlive(tgt)) continue;
        if (fieldId == kLightInt || fieldId == kLightTemp || fieldId == kLightRad ||
            fieldId == kLightColR || fieldId == kLightColG || fieldId == kLightColB) {
            if (const LightParams* lp = scene.lightParams(tgt)) {
                LightParams next = *lp;
                if (fieldId == kLightInt) {
                    if (newValue == lp->percent() || !next.setPercent(newValue)) continue;
                } else if (fieldId == kLightTemp) {
                    next.temperatureK = static_cast<f32>(std::clamp(newValue, 1000.0, 40000.0));
                    next.color = kelvinToLinearRgb(next.temperatureK);
                } else if (fieldId == kLightRad) {
                    if (newValue < 0 || newValue > LightParams::maxRadius(lp->kind) || newValue == lp->radius) continue;
                    next.radius = newValue;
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
                case kClnCount:      next.radialOrObjectCount = clonerCount(newValue); break;
                case kClnCountX:     next.countX = clonerCount(newValue); break;
                case kClnCountY:     next.countY = clonerCount(newValue); break;
                case kClnCountZ:     next.countZ = clonerCount(newValue); break;
                case kClnSpaceX:     next.spacing.x = newValue * invSc; break;
                case kClnSpaceY:     next.spacing.y = newValue * invSc; break;
                case kClnSpaceZ:     next.spacing.z = newValue * invSc; break;
                case kClnRadius:     next.radius = std::max(0.0, newValue * invSc); break;
                case kClnAngle:      next.endAngleDeg = newValue; break;
                case kClnRandPosX:   next.randomPos.x = std::max(0.0, newValue * invSc); break;
                case kClnRandPosY:   next.randomPos.y = std::max(0.0, newValue * invSc); break;
                case kClnRandPosZ:   next.randomPos.z = std::max(0.0, newValue * invSc); break;
                case kClnRandAngX:   next.randomAngleDeg.x = std::max(0.0, newValue); break;
                case kClnRandAngY:   next.randomAngleDeg.y = std::max(0.0, newValue); break;
                case kClnRandAngZ:   next.randomAngleDeg.z = std::max(0.0, newValue); break;
                case kClnRandSclX:
                    next.randomScale.x = std::clamp(newValue, 0.0, 99.9);
                    break;
                case kClnRandSclY:   next.randomScale.y = std::clamp(newValue, 0.0, 99.9); break;
                case kClnRandSclZ:   next.randomScale.z = std::clamp(newValue, 0.0, 99.9); break;
                case kClnSeed:         next.seed = clonerSeed(newValue); break;
                case kClnPoissonRad:   next.poissonRadius = std::max(0.0, newValue * invSc); break;
                case kClnSplineStep:   next.splineStep = std::max(kClonerMinStep, newValue * invSc); break;
                case kClnSplineOffset: next.splineOffset = newValue * invSc; break;
                default: break;
                }
                scene.setClonerParams(tgt, next, perItemUndo);
            }
        } else if (fieldId == kExtDepth || fieldId == kExtBevel || fieldId == kExtEndBevel) {
            if (const cad::ExtrudeParams* ep = scene.extrudeParams(tgt)) {
                cad::ExtrudeParams next = *ep;
                const f64 mm = newValue * (1000 * invSc);
                if (!std::isfinite(mm) || (fieldId != kExtDepth && mm < 0)) continue;
                if (fieldId == kExtDepth) {
                    if (!next.exactDepth.assign(next.depth, mm)) continue;
                } else if (fieldId == kExtBevel) {
                    if (ep->startMm() == mm) continue;
                    next.exactStart.assign(next.startBevelSize, mm);
                    if (next.endBevelSize < 0.0) next.endBevelSize = next.bevelSize;
                    next.bevelSize = next.startBevelSize;
                } else if (fieldId == kExtEndBevel) {
                    if (ep->endMm() == mm) continue;
                    next.exactEnd.assign(next.endBevelSize, mm);
                    if (next.startBevelSize < 0.0) next.startBevelSize = next.bevelSize;
                }
                scene.setExtrudeParams(tgt, next, perItemUndo);
            }
        } else if (fieldId == kLatAngle) {
            if (const cad::LatheParams* lp = scene.latheParams(tgt)) {
                cad::LatheParams next = *lp;
                next.angleDeg = std::clamp(newValue, 0.0, 360.0);
                scene.setLatheParams(tgt, next, perItemUndo);
            }
        } else if (fieldId == kUniteRes || fieldId == kUniteSmooth || fieldId == kUniteOpt) {
            if (const cad::UniteParams* up = scene.uniteParams(tgt)) {
                cad::UniteParams next = *up;
                if (fieldId == kUniteRes) {
                    next.resolution = static_cast<u32>(newValue);
                } else if (fieldId == kUniteSmooth) {
                    if (!(newValue >= 0) || !std::isfinite(newValue)) continue;
                    next.smoothingMm = newValue;
                } else {
                    if (!(newValue >= 0 && newValue <= 100 && std::trunc(newValue) == newValue)) continue;
                    next.optimize = static_cast<u32>(newValue);
                }
                if (next == *up) continue;
                scene.setUniteParams(tgt, next, perItemUndo);
            }
        } else if (fieldId >= kPlantSeed && fieldId <= kPlantDensity) {
            if (const plants::PlantParams* pp = scene.plantParams(tgt)) {
                plants::PlantParams next = *pp;
                patchPlant(next);
                if (next.seed == pp->seed && next.dayOfYear == pp->dayOfYear &&
                    next.growth == pp->growth && next.density == pp->density) continue;
                scene.setPlantParams(tgt, next, perItemUndo);
            }
        } else if (fieldId == kCamFov || fieldId == kCamResX || fieldId == kCamResY || fieldId == kCamSamples) {
            if (const CameraParams* cp = scene.cameraParams(tgt)) {
                CameraParams next = *cp;
                if (fieldId == kCamFov)          next.fovDeg  = validFovDeg(newValue) ? newValue : cp->fovDeg;
                else if (fieldId == kCamResX)    next.resX    = CameraParams::clampSamples(newValue);
                else if (fieldId == kCamResY)    next.resY    = CameraParams::clampSamples(newValue);
                else if (fieldId == kCamSamples) next.samples = CameraParams::clampSamples(newValue);
                if (next != *cp) scene.setCameraParams(tgt, next, perItemUndo);
            }
        } else if (fieldId == kSplineSubdiv) {
            const u32 sub = static_cast<u32>(newValue);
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
            const f64 v = std::max(newValue * invSc, 0.0);
            if (!std::isfinite(v * 1000.0)) continue;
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
                    if (fieldId == kParamDim1) {
                        const bool pulley = next.shape == SplineShapeType::Pulley;
                        if (newValue > (pulley ? spline_primitives::kMaxPulleyTeeth : spline_primitives::kMaxGearTeeth)) continue;
                        next.teeth = static_cast<u32>(std::max(std::round(newValue), pulley ? 8.0 : 4.0));
                    } else if (fieldId == kParamDim2) {
                        if (!(v > 0.0)) continue;
                        next.moduleMm = v * 1000.0;
                    } else if (fieldId == kParamDim3) next.boreDiameter = v;
                    else                            next.approxAngleDeg = std::clamp(newValue, 1.0, 180.0);
                } else if (next.shape == SplineShapeType::Helix) {
                    if (fieldId == kParamDim1)      next.startDiameter = v;
                    else if (fieldId == kParamDim2) next.endDiameter = v;
                    else if (fieldId == kParamDim3) next.pitch = v;
                    else if (fieldId == kParamDim4) {
                        if (!(newValue > 0.0) || newValue > spline_primitives::kMaxTurns) continue;
                        next.turns = newValue;
                    } else if (fieldId == kParamDim5) next.approxAngleDeg = std::clamp(newValue, 1.0, 180.0);
                } else if (next.shape == SplineShapeType::Polyhedron) {
                    if (fieldId == kParamDim1) {
                        if (newValue > kCageSpanCapacity) continue;
                        next.faces = static_cast<u32>(std::max(std::round(newValue), 3.0));
                    } else next.diameter = v;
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
                if ((next.shape == SplineShapeType::Helix && !std::isfinite(next.pitch * 1000.0 * next.turns)) ||
                    (next.shape == SplineShapeType::Gear && !std::isfinite(next.moduleMm * next.teeth))) continue;
                scene.setParamSplineDesc(tgt, next, perItemUndo);
            }
        }
    }

    if (batchUndo) {
        scene.finishAttributes(beforeSnaps, "Edit Attributes");
    }
    return EditorHostEvent::None;
}

std::string EditorUi::formatCompactNumber(f64 v, int maxDecimals) {
    return fmtCompact(v, maxDecimals);
}

EditorUi::NumericFieldSpec EditorUi::numericFieldSpec(u32 fid, const SceneStore& scene, f64 unitScale) {
    NumericFieldSpec spec{};
    const f64 us = std::max(unitScale, 1e-6);
    const f64 maxLength = std::numeric_limits<f64>::max() * std::min(1.0, us / 1000.0);
    if (fid >= kPosX && fid <= kPosZ) {
        spec.minVal = std::numeric_limits<f64>::lowest();
        spec.maxVal = std::numeric_limits<f64>::max();
        spec.minStep = 1e-6; spec.prec = 4; spec.scrubQuantizePrec = false;
        return spec;
    }
    if (fid >= kRotX && fid <= kRotZ) {
        spec.minVal = std::numeric_limits<f64>::lowest(); spec.maxVal = std::numeric_limits<f64>::max();
        spec.stepFixed = 1.0; spec.prec = 2; spec.scrubQuantizePrec = false;
        return spec;
    }
    if (fid >= kSclX && fid <= kSclZ) {
        spec.minVal = 0.0; spec.maxVal = std::numeric_limits<f64>::max(); spec.minStep = 1e-6; spec.prec = 4; spec.scrubQuantizePrec = false;
        return spec;
    }
    if (fid == kMatHue)    { spec.minVal = 0.0;   spec.maxVal = 360.0; spec.stepFixed = 1.0;  spec.prec = 1; spec.diagonal = true; return spec; }
    if (fid == kMatIor)    { spec.minVal = 1.0;   spec.maxVal = 4.0;   spec.stepFixed = 0.01; spec.prec = 3; spec.diagonal = true; return spec; }
    if (fid == kMatSssRad) { spec.minVal = MaterialRecord::minRadius; spec.maxVal = MaterialRecord::maxRadius; spec.minStep = 0.01; spec.prec = 3; spec.diagonal = true; return spec; }
    if (fid == kMatEmm || fid == kMatBump) { spec.minVal = 0.0; spec.maxVal = MaterialRecord::maxStrength; spec.stepFixed = 1.0; spec.prec = 1; spec.diagonal = true; return spec; }
    if (isMaterialField(fid)) { spec.minVal = 0.0; spec.maxVal = 100.0; spec.stepFixed = 1.0; spec.prec = 1; spec.diagonal = true; return spec; }

    switch (fid) {
    case kTlCurFrame:    spec.isInt = true; spec.minVal = 0.0;  spec.maxVal = TimelineState::maxExactFrame; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kTlTotalFrames: spec.isInt = true; spec.minVal = 1.0;  spec.maxVal = TimelineState::maxExactFrame; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kMeshCreaseDeg: spec.minVal = 0.0; spec.maxVal = 180.0; spec.stepFixed = 1.0; spec.prec = 2; return spec;
    case kSoftSelRadius: spec.minVal = 0.0; spec.maxVal = std::numeric_limits<f64>::max(); spec.stepFixed = 0.001 * us; spec.minStep = 1e-6; spec.prec = 2; return spec;
    case kLightInt:        spec.minVal = 0.0; spec.maxVal = maxLightPercent; spec.stepFixed = 1.0; spec.prec = 1; return spec;
    case kLightTemp:       spec.minVal = 1000.0; spec.maxVal = 40000.0; spec.stepFixed = 50.0; spec.prec = 0; return spec;
    case kLightRad: {
        const auto* light = scene.lightParams(scene.selectedEntity());
        spec.minVal = 0.0;
        spec.maxVal = LightParams::maxRadius(light ? light->kind : LightKind::Directional);
        spec.stepFixed = 0.5;
        spec.prec = 1;
        return spec;
    }
    case kLightColR:
    case kLightColG:
    case kLightColB:       spec.minVal = 0.0; spec.maxVal = 4.0;   spec.stepFixed = 0.02; spec.prec = 2; return spec;
    case kClnCount:
    case kClnCountX:
    case kClnCountY:
    case kClnCountZ:       spec.isInt = true; spec.minVal = 1.0; spec.maxVal = UINT32_MAX; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kClnSeed:         spec.isInt = true; spec.minVal = 0.0; spec.maxVal = UINT32_MAX; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kClnSpaceX:
    case kClnSpaceY:
    case kClnSpaceZ:
    case kClnSplineOffset: spec.minVal = -maxLength; spec.maxVal = maxLength; spec.prec = 2; return spec;
    case kClnSplineStep:   spec.minVal = kClonerMinStep * us; spec.maxVal = maxLength; spec.prec = 2; return spec;
    case kClnAngle:        spec.minVal = std::numeric_limits<f64>::lowest(); spec.maxVal = std::numeric_limits<f64>::max(); spec.stepFixed = 1.0; spec.prec = 1; return spec;
    case kClnRadius:
    case kClnPoissonRad:
    case kClnRandPosX:
    case kClnRandPosY:
    case kClnRandPosZ:   spec.minVal = 0.0; spec.maxVal = maxLength; spec.prec = 2; return spec;
    case kClnRandAngX:
    case kClnRandAngY:
    case kClnRandAngZ:   spec.minVal = 0.0; spec.maxVal = std::numeric_limits<f64>::max(); spec.stepFixed = 1.0; spec.prec = 1; return spec;
    case kClnRandSclX:
    case kClnRandSclY:
    case kClnRandSclZ:   spec.minVal = 0.0; spec.maxVal = 99.9; spec.stepFixed = 1.0; spec.prec = 1; return spec;
    case kExtDepth:      spec.minVal = -maxLength; spec.maxVal = maxLength; spec.prec = 2; return spec;
    case kExtBevel:
    case kExtEndBevel:   spec.minVal = 0.0; spec.maxVal = maxLength; spec.prec = 2; return spec;
    case kLatAngle:      spec.minVal = 0.0; spec.maxVal = 360.0; spec.stepFixed = 1.0; spec.prec = 1; return spec;
    case kUniteRes:      spec.isInt = true; spec.minVal = 1.0; spec.maxVal = unite_kernel::maxResolution; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kUniteSmooth:   spec.minVal = 0.0; spec.maxVal = std::numeric_limits<f64>::max(); spec.prec = 6; return spec;
    case kUniteOpt:      spec.isInt = true; spec.minVal = 0.0; spec.maxVal = 100.0; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kPlantSeed:     spec.isInt = true; spec.minVal = 0.0; spec.maxVal = UINT32_MAX; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kPlantDay:      spec.isInt = true; spec.minVal = 1.0; spec.maxVal = 365.0; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kPlantGrowth:
    case kPlantDensity:  spec.minVal = 0.0; spec.maxVal = 100.0; spec.stepFixed = 1.0; spec.prec = 1; return spec;
    case kCurvSmooth:    spec.minVal = 0.0; spec.maxVal = maxLength; spec.stepFixed = 1.0; spec.prec = 2; return spec;
    case kCurvAngle:     spec.minVal = std::numeric_limits<f64>::denorm_min(); spec.maxVal = 180.0; spec.stepFixed = 1.0; spec.prec = 1; return spec;
    case kCurvDev:       spec.minVal = 0.0; spec.maxVal = maxLength; spec.stepFixed = 0.05; spec.prec = 3; return spec;
    case kPhysStiff:
    case kPhysDamp:
    case kPhysBend:
    case kPhysFollow:    spec.minVal = 0.0; spec.maxVal = 1.0; spec.stepFixed = 0.02; spec.prec = 2; return spec;
    case kPhysGravityX:
    case kPhysGravityY:
    case kPhysGravityZ:  spec.maxVal = std::numeric_limits<f64>::max() / 1000.0; spec.minVal = -spec.maxVal; spec.stepFixed = 0.1; spec.prec = 2; return spec;
    case kPhysGroundY:   spec.maxVal = SplinePhysicsTag::maxCoordinateMm * (us / 1000.0); spec.minVal = -spec.maxVal; spec.prec = 2; return spec;
    case kPhysIters:     spec.isInt = true; spec.minVal = 1.0; spec.maxVal = UINT32_MAX; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kPhysVertMass:  spec.minVal = 0.0;  spec.maxVal = std::numeric_limits<f64>::max(); spec.stepFixed = 0.05; spec.prec = 2; return spec;
    case kCamFov:        spec.minVal = kMinFovDeg; spec.maxVal = kMaxFovDeg; spec.stepFixed = 1.0; spec.prec = 1; return spec;
    case kCamResX:
    case kCamResY:
    case kCamSamples:    spec.isInt = true; spec.minVal = 1.0; spec.maxVal = static_cast<f64>(UINT32_MAX); spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kSplineSubdiv:  spec.isInt = true; spec.minVal = 1.0; spec.maxVal = patch_lod::maxPackedSubdivision; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kSplineApproxDeg: spec.minVal = 1.0; spec.maxVal = 180.0; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    case kQuadPatchCells:  spec.isInt = true; spec.minVal = cad::QuadSplinePatchParams::minCells; spec.maxVal = UINT32_MAX; spec.stepFixed = 1.0; spec.prec = 0; return spec;
    default: break;
    }

    if (isMorphWeightField(fid)) {
        spec.minVal = 0.0; spec.maxVal = 100.0; spec.stepFixed = 1.0; spec.prec = 1;
        return spec;
    }

    if (fid >= kParamDim1 && fid <= kParamDim5) {
        // Check expansion before applying. Clamping a typo to the largest
        // feasible count would allocate a full cage and create an Undo.
        spec.maxVal = std::numeric_limits<f64>::max();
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
                spec.minVal = 0.0; spec.prec = 2;
                return spec;
            }
            if (const auto* ps = scene.paramSplineDesc(sel)) {
                if ((ps->shape == SplineShapeType::Gear || ps->shape == SplineShapeType::Pulley) && fid == kParamDim1) {
                    spec.isInt = true;
                    spec.minVal = (ps->shape == SplineShapeType::Pulley) ? 8.0 : 4.0;
                    spec.stepFixed = 1.0; spec.prec = 0;
                    return spec;
                }
                if ((ps->shape == SplineShapeType::Gear || ps->shape == SplineShapeType::Pulley) && fid == kParamDim2) {
                    spec.minVal = 0.0; spec.prec = 3;
                    return spec;
                }
                if ((ps->shape == SplineShapeType::Gear || ps->shape == SplineShapeType::Pulley) && fid == kParamDim3) {
                    spec.minVal = 0.0; spec.prec = 2;
                    return spec;
                }
                if (ps->shape == SplineShapeType::Polyhedron && fid == kParamDim1) {
                    spec.isInt = true; spec.minVal = 3.0; spec.stepFixed = 1.0; spec.prec = 0;
                    return spec;
                }
                if (ps->shape == SplineShapeType::Helix && fid == kParamDim4) {
                    spec.minVal = 0.0; spec.minStep = 1e-3; spec.prec = 3;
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
                spec.minVal = 0.0; spec.prec = 2;
                return spec;
            }
        }
    }
    return spec;
}

f64 EditorUi::readAttrNumericForEntity(const SceneStore& scene, EntityId sel, u32 fieldId, const EditorUiState& state) const {
    if (!sel.isValid() || !scene.isAlive(sel)) return 0.0;
    const f64 sc = scene.displayUnit().perMeter();
    if (fieldId == kMeshCreaseDeg) {
        if (const auto* pp = scene.plantParams(sel))      return static_cast<f64>(pp->creaseAngleDeg);
        if (const auto* sap = scene.stockAssetParams(sel)) return static_cast<f64>(sap->creaseAngleDeg);
        return static_cast<f64>(state.selectedCreaseDeg);
    }
    if (const LightParams* lp = scene.lightParams(sel)) {
        if (fieldId == kLightInt)  return lp->percent();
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
        if (fieldId == kExtDepth)      return ep->offsetMm() * (sc / 1000);
        if (fieldId == kExtBevel)      return ep->startMm() * (sc / 1000);
        if (fieldId == kExtEndBevel)   return ep->endMm() * (sc / 1000);
    }
    if (const cad::LatheParams* lp = scene.latheParams(sel); lp && fieldId == kLatAngle) return lp->angleDeg;
    if (const cad::UniteParams* up = scene.uniteParams(sel)) {
        if (fieldId == kUniteRes)    return static_cast<f64>(up->resolution);
        if (fieldId == kUniteSmooth) return up->smoothingMm;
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
        if ((fieldId == kUniteSmooth || fieldId == kCamSamples) ? vi != v0 :
            std::abs(vi - v0) > 1e-7 * std::max({1.0, std::abs(v0), std::abs(vi)})) return true;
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
    if (fieldId == kSoftSelRadius) return static_cast<f64>(state.softSelRadius) * scene.displayUnit().perMeter();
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

} // namespace frame::ui
