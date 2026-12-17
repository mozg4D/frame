#include "editor_ui_internal.hpp"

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
        if (!standaloneDocOpen_) editingDoc_ = false;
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

} // namespace frame::ui
