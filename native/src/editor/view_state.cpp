#include "editor/view_state.hpp"

#include "editor/command_service.hpp"
#include "editor/component_selection.hpp"
#include "scene/viewport_camera.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>

namespace frame::editor::view {
namespace {

constexpr std::array<std::string_view, 9> kShadingTokens{
    "solid",
    "wireframe",
    "solid-wire",
    "isoparms",
    "solid-isoparms",
    "off",
    "render",
    "render-wire",
    "render-isoparms",
};

std::string toLowerAscii(std::string_view s) {
    std::string out(s.size(), '\0');
    for (size_t i = 0u; i < s.size(); ++i) {
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
    }
    return out;
}

bool finiteVec(const Vec3d& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

} // namespace

std::string_view shadingToken(ShadingHashCode code) noexcept {
    const u8 idx = static_cast<u8>(code);
    return kShadingTokens[idx < kShadingCount ? idx : 4u];
}

std::string_view shadingTokenFromSaved(u8 savedCode) noexcept {
    return kShadingTokens[shadingSavedToHash(savedCode)];
}

bool parseShadingMode(std::string_view raw, bool allowLegacyAliases,
                      ShadingHashCode& outHash, u8& outSaved) noexcept {
    if (raw.empty()) return false;
    for (u8 i = 0u; i < kShadingCount; ++i) {
        if (raw == kShadingTokens[i]) {
            outHash = static_cast<ShadingHashCode>(i);
            outSaved = kHashToSaved[i];
            return true;
        }
    }
    if (!allowLegacyAliases) return false;

    const std::string ls = toLowerAscii(raw);
    if (ls.size() == 1u && ls[0] >= '0' && ls[0] <= '8') {
        const u8 saved = static_cast<u8>(ls[0] - '0');
        outSaved = saved;
        outHash = static_cast<ShadingHashCode>(kSavedToHash[saved]);
        return true;
    }
    std::string_view norm = ls;
    if (ls == "wire")                  norm = "wireframe";
    else if (ls == "solid_wire")       norm = "solid-wire";
    else if (ls == "solid_isoparms")   norm = "solid-isoparms";
    else if (ls == "isoparms-only")    norm = "isoparms";
    else if (ls == "none")             norm = "off";
    else if (ls == "render_wire")      norm = "render-wire";
    else if (ls == "render_isoparms")  norm = "render-isoparms";

    for (u8 i = 0u; i < kShadingCount; ++i) {
        if (norm == kShadingTokens[i]) {
            outHash = static_cast<ShadingHashCode>(i);
            outSaved = kHashToSaved[i];
            return true;
        }
    }
    return false;
}

u32 packShadingInfo(ShadingHashCode code, u8 webViewKind) noexcept {
    const u32 bits =
        (isSurfaceShading(code) ? 1u : 0u) |
        (isRenderShading(code) ? 2u : 0u) |
        (isSurfaceNoLines(code) ? 4u : 0u) |
        (hasLineShading(code) ? 8u : 0u) |
        (static_cast<u32>(toRenderShading(code)) << 8u) |
        (static_cast<u32>(toSolidShading(code)) << 12u) |
        (static_cast<u32>(defaultViewShading(webViewKind)) << 16u);
    return bits;
}

Vec3d rotateViewPoint(Vec3d p, f64 yawRad, f64 pitchRad, f64 rollRad, u8 webKind) noexcept {
    const u8 k = webKind & 3u;
    if (k == 0u) p.z = -p.z;
    const f64 cy = std::cos(yawRad), sy = std::sin(yawRad);
    const f64 cx = std::cos(pitchRad), sx = std::sin(pitchRad);
    const f64 x = cy * p.x + sy * p.z;
    const f64 y = sx * sy * p.x + cx * p.y - sx * cy * p.z;
    const f64 z = -cx * sy * p.x + sx * p.y + cx * cy * p.z;
    const f64 rAngle = (k == 0u) ? rollRad : 0.0;
    const f64 c = std::cos(rAngle), r = std::sin(rAngle);
    return {c * x + r * y, (k == 1u ? -1.0 : 1.0) * (-r * x + c * y), z};
}

Vec3d inverseViewPoint(Vec3d p, f64 yawRad, f64 pitchRad, f64 rollRad, u8 webKind) noexcept {
    const u8 k = webKind & 3u;
    const f64 rAngle = (k == 0u) ? rollRad : 0.0;
    const f64 c = std::cos(rAngle), r = std::sin(rAngle);
    const f64 py = (k == 1u ? -1.0 : 1.0) * p.y;
    const f64 x = c * p.x - r * py;
    const f64 y = r * p.x + c * py;
    const f64 z = p.z;
    const f64 cy = std::cos(yawRad), sy = std::sin(yawRad);
    const f64 cx = std::cos(pitchRad), sx = std::sin(pitchRad);
    const f64 wx = cy * x + sx * sy * y - cx * sy * z;
    const f64 wy = cx * y + sx * z;
    const f64 wz = sy * x - sx * cy * y + cx * cy * z;
    return {wx, wy, k == 0u ? -wz : wz};
}

CameraBasis computeViewBasis(u8 webKind, f64 yawRad, f64 pitchRad, f64 rollRad) noexcept {
    const u8 k = webKind & 3u;
    CameraBasis b{};
    if (k == 1u) {
        b.right   = {1.0, 0.0, 0.0};
        b.up      = {0.0, 0.0, 1.0};
        b.forward = {0.0, -1.0, 0.0};
        b.parity  = -1;
        return b;
    }
    if (k == 2u) {
        b.right   = {1.0, 0.0, 0.0};
        b.up      = {0.0, 1.0, 0.0};
        b.forward = {0.0, 0.0, -1.0};
        b.parity  = 1;
        return b;
    }
    if (k == 3u) {
        b.right   = {0.0, 0.0, 1.0};
        b.up      = {0.0, 1.0, 0.0};
        b.forward = {1.0, 0.0, 0.0};
        b.parity  = 1;
        return b;
    }
    b.right   = inverseViewPoint({1.0, 0.0, 0.0}, yawRad, pitchRad, rollRad, k);
    b.up      = inverseViewPoint({0.0, 1.0, 0.0}, yawRad, pitchRad, rollRad, k);
    b.forward = inverseViewPoint({0.0, 0.0, -1.0}, yawRad, pitchRad, rollRad, k);
    b.parity  = -1;
    return b;
}

FramingPlan planCameraFraming(u8 webKind,
                              Vec3d aabbMinMm,
                              Vec3d aabbMaxMm,
                              f64 yawRad,
                              f64 pitchRad,
                              f64 rollRad,
                              f64 fovYDeg,
                              f64 sceneScale,
                              Vec3d sceneCenterMm) noexcept {
    FramingPlan plan{};
    if (!finiteVec(aabbMinMm) || !finiteVec(aabbMaxMm) || !finiteVec(sceneCenterMm) ||
        !std::isfinite(yawRad) || !std::isfinite(pitchRad) || !std::isfinite(rollRad) ||
        !std::isfinite(fovYDeg) || !std::isfinite(sceneScale) || !(sceneScale > 0.0)) {
        return plan;
    }
    const u8 k = webKind & 3u;
    const Vec3d lo{std::min(aabbMinMm.x, aabbMaxMm.x),
                   std::min(aabbMinMm.y, aabbMaxMm.y),
                   std::min(aabbMinMm.z, aabbMaxMm.z)};
    const Vec3d hi{std::max(aabbMinMm.x, aabbMaxMm.x),
                   std::max(aabbMinMm.y, aabbMaxMm.y),
                   std::max(aabbMinMm.z, aabbMaxMm.z)};
    const Vec3d centerMm{(lo.x + hi.x) * 0.5, (lo.y + hi.y) * 0.5, (lo.z + hi.z) * 0.5};
    const Vec3d extentMm{hi.x - lo.x, hi.y - lo.y, hi.z - lo.z};
    const f64 diagMm = std::hypot(extentMm.x, extentMm.y, extentMm.z);
    if (!std::isfinite(diagMm)) return plan;

    const Vec3d pointNorm{(centerMm.x - sceneCenterMm.x) * sceneScale,
                          (centerMm.y - sceneCenterMm.y) * sceneScale,
                          (centerMm.z - sceneCenterMm.z) * sceneScale};
    const Vec3d c = rotateViewPoint(pointNorm, yawRad, pitchRad, rollRad, k);
    const f64 radiusNorm = std::max(1e-9, diagMm * sceneScale * 0.5);
    const f64 depthNorm = radiusNorm * 2.8;

    const f64 clampedFov = std::clamp(fovYDeg, 1.0, 175.0);
    const f64 tanHalf = std::tan(clampedFov * (3.14159265358979323846 / 360.0));
    const f64 tanRef  = std::tan(22.5 * (3.14159265358979323846 / 180.0));
    const f64 radiusMm = radiusNorm / sceneScale;
    const f64 distMm = (tanHalf > 1e-9) ? (2.8 * radiusMm * (tanRef / tanHalf)) : (2.8 * radiusMm);
    const f64 orthoHalfMm = 1.1 * radiusMm;

    plan.targetMm          = centerMm;
    plan.orbitPivotNorm    = pointNorm;
    plan.orbitOffsetNorm   = {-c.x, -c.y, k ? 0.0 : (3.2 - c.z - depthNorm)};
    plan.radiusMm          = radiusMm;
    plan.distanceMm        = distMm;
    plan.orthoHalfHeightMm = orthoHalfMm;
    plan.orbitDepthNorm    = depthNorm;
    plan.zoomNorm          = k ? (1.0 / (radiusNorm * 1.1)) : 1.0;
    plan.valid             = finiteVec(plan.orbitOffsetNorm) && std::isfinite(plan.zoomNorm) &&
                             std::isfinite(plan.distanceMm) && std::isfinite(plan.orthoHalfHeightMm);
    return plan;
}

bool computeClipPlanes(u8 webKind,
                       f64 yawRad,
                       f64 pitchRad,
                       f64 rollRad,
                       Vec3d orbitOffsetNorm,
                       Vec3d sceneCenterMm,
                       f64 sceneScale,
                       bool hasSceneBounds,
                       Vec3d sceneMinMm,
                       Vec3d sceneMaxMm,
                       bool orthoPowerOfTwo,
                       f64& outNearNorm,
                       f64& outFarNorm) noexcept {
    if (!finiteVec(orbitOffsetNorm) || !finiteVec(sceneCenterMm) ||
        !std::isfinite(yawRad) || !std::isfinite(pitchRad) || !std::isfinite(rollRad) ||
        !std::isfinite(sceneScale) || !(sceneScale > 0.0)) {
        return false;
    }
    const u8 k = webKind & 3u;
    const bool orthographic = (k != 0u);
    const bool finiteScene = hasSceneBounds && finiteVec(sceneMinMm) && finiteVec(sceneMaxMm);

    auto measureBox = [&](const Vec3d& bMin, const Vec3d& bMax, f64& outFront, f64& outBack, f64& outPad) {
        f64 front = orthographic ? 0.0 : std::numeric_limits<f64>::infinity();
        f64 back  = 0.001;
        for (int mask = 0; mask < 8; ++mask) {
            const Vec3d p{
                (((mask & 1) ? bMax.x : bMin.x) - sceneCenterMm.x) * sceneScale,
                (((mask & 2) ? bMax.y : bMin.y) - sceneCenterMm.y) * sceneScale,
                (((mask & 4) ? bMax.z : bMin.z) - sceneCenterMm.z) * sceneScale,
            };
            const Vec3d rp = rotateViewPoint(p, yawRad, pitchRad, rollRad, k);
            const f64 depth = 3.2 - rp.z - orbitOffsetNorm.z;
            if (depth < front) front = depth;
            if (depth > back)  back  = depth;
        }
        const f64 pad = std::max(0.0001, (back - std::min(0.0, front)) * 0.01);
        outFront = front;
        outBack  = back + pad;
        outPad   = pad;
    };

    f64 sceneNear = std::numeric_limits<f64>::infinity();
    if (!orthographic && finiteScene) {
        f64 f = 0.0, b = 0.0, pad = 0.0;
        measureBox(sceneMinMm, sceneMaxMm, f, b, pad);
        sceneNear = std::max(b / 10000.0, f - pad);
    }

    Vec3d allMin{-1000.0, 0.0, -1000.0};
    Vec3d allMax{ 1000.0, 1000.0, 1000.0};
    if (finiteScene) {
        allMin.x = std::min(allMin.x, sceneMinMm.x);
        allMin.y = std::min(allMin.y, sceneMinMm.y);
        allMin.z = std::min(allMin.z, sceneMinMm.z);
        allMax.x = std::max(allMax.x, sceneMaxMm.x);
        allMax.y = std::max(allMax.y, sceneMaxMm.y);
        allMax.z = std::max(allMax.z, sceneMaxMm.z);
    }
    f64 front = 0.0, back = 0.0, pad = 0.0;
    measureBox(allMin, allMax, front, back, pad);
    if (orthographic) front -= pad;
    if (orthographic && orthoPowerOfTwo) {
        if (back > 0.0) back = std::pow(2.0, std::ceil(std::log2(back)));
        if (front < 0.0) front = -std::pow(2.0, std::ceil(std::log2(-front)));
    }
    outNearNorm = orthographic ? front : std::min(std::max(back / 10000.0, front - pad), sceneNear);
    outFarNorm  = back;
    return std::isfinite(outNearNorm) && std::isfinite(outFarNorm);
}

bool FloatingOriginState::evaluateViewportRebase(Vec3d anchorMm, bool interactionActive, Vec3d& outDeltaMm) noexcept {
    outDeltaMm = {0.0, 0.0, 0.0};
    if (interactionActive || !finiteVec(anchorMm)) return false;
    const Vec3d d = anchorMm - originMm;
    const f64 distSq = d.x * d.x + d.y * d.y + d.z * d.z;
    if (!std::isfinite(distSq) || distSq <= kRebaseRadiusMm * kRebaseRadiusMm) return false;
    outDeltaMm = d;
    originMm = anchorMm;
    ++rebaseCount;
    return true;
}

bool FloatingOriginState::evaluatePathTracerRebase(Vec3d camPosMm, Vec3d& outDeltaMm) noexcept {
    outDeltaMm = {0.0, 0.0, 0.0};
    if (!finiteVec(camPosMm)) return false;
    const Vec3d d = camPosMm - pathTracerOriginMm;
    const f64 distSq = d.x * d.x + d.y * d.y + d.z * d.z;
    if (!std::isfinite(distSq) || distSq <= kRebaseRadiusMm * kRebaseRadiusMm) return false;
    outDeltaMm = d;
    pathTracerOriginMm = camPosMm;
    ++pathTracerRebases;
    return true;
}

ViewStatus planViewSet(const ViewSetRequest& req,
                       const ViewSetContext& ctx,
                       ViewSetPlan& outPlan,
                       std::string& outError) {
    outPlan = ViewSetPlan{};
    outError.clear();

    // 1. Validate index
    u32 targetIdx = ctx.currentIndex;
    bool targetDetached = ctx.currentDetached;
    if (req.presentMask & kViewHasIndex) {
        if (ctx.gestureActive) {
            outError = "Cannot switch view during active gesture";
            return ViewStatus::Busy;
        }
        if (req.index < 0 || req.index > static_cast<i64>(std::numeric_limits<u32>::max())) {
            outError = "Unknown view instance: " + std::to_string(req.index);
            return ViewStatus::InvalidArgument;
        }
        const u32 idx = static_cast<u32>(req.index);
        if (idx <= 3u) {
            targetIdx = idx;
            targetDetached = false;
        } else {
            const bool found = std::find(ctx.openDetachedIndices.begin(),
                                         ctx.openDetachedIndices.end(), idx) != ctx.openDetachedIndices.end();
            if (!found) {
                outError = "Unknown view instance: " + std::to_string(req.index);
                return ViewStatus::InvalidArgument;
            }
            targetIdx = idx;
            targetDetached = true;
        }
        outPlan.applyMask |= kViewHasIndex;
    }

    // 2. Validate shading
    if (req.presentMask & kViewHasShading) {
        ShadingHashCode sh{};
        u8 saved = 0u;
        if (!parseShadingMode(req.shading, req.allowLegacyShadingAliases, sh, saved)) {
            outError = "Unknown shading mode: " + std::string(req.shading);
            return ViewStatus::InvalidArgument;
        }
        outPlan.shadingHash = sh;
        outPlan.shadingSaved = saved;
        outPlan.applyMask |= kViewHasShading;
    }

    // 3. Validate selection mode
    if (req.presentMask & kViewHasMode) {
        comp_sel::Mode m{};
        if (!comp_sel::parseMode(req.mode, m)) {
            outError = "Invalid selection mode: " + std::string(req.mode);
            return ViewStatus::InvalidArgument;
        }
        outPlan.modeCode = static_cast<u8>(m);
        outPlan.applyMask |= kViewHasMode;
    }

    // 4. Validate coordinates
    if (req.presentMask & kViewHasCoordinates) {
        const std::string lc = toLowerAscii(req.coordinates);
        if (lc == "world") {
            outPlan.coordsCode = 0u;
        } else if (lc == "object") {
            outPlan.coordsCode = 1u;
        } else {
            outError = "Invalid coordinate space: " + std::string(req.coordinates);
            return ViewStatus::InvalidArgument;
        }
        outPlan.applyMask |= kViewHasCoordinates;
    }

    // 5. Validate focus vs focusSelection mutual exclusion
    const bool hasFocus = (req.presentMask & kViewHasFocus) != 0u && !req.focus.empty();
    const bool wantFocusSel = (req.presentMask & kViewHasFocusSelection) != 0u && req.focusSelection;
    if (hasFocus && wantFocusSel) {
        outError = "Specify either focus or focusSelection, not both";
        return ViewStatus::InvalidArgument;
    }

    // 6. Validate camera record and animation lock on main view 0
    if (req.presentMask & kViewHasCamera) {
        const bool camTargetsMain = (req.presentMask & kViewHasIndex) ? !targetDetached : !ctx.currentDetached;
        if (camTargetsMain && ctx.mainNavOwnedByAnimation) {
            outError = "Camera animation owns the main view";
            return ViewStatus::AnimationLocked;
        }
        if (!validCameraRecord(req.camera)) {
            outError = "Invalid camera record";
            return ViewStatus::InvalidArgument;
        }
        outPlan.applyMask |= kViewHasCamera;
        outPlan.applyCamToMain = camTargetsMain;
        if (req.camera.size() >= 23u) {
            outPlan.camActiveIndex = static_cast<u8>(req.camera[21]);
            outPlan.camSingle = req.camera[22] != 0.0;
        } else {
            outPlan.camActiveIndex = 0u;
            outPlan.camSingle = true;
        }
        if (req.camera.size() == 27u) {
            for (u8 i = 0u; i < 4u; ++i) {
                outPlan.camHashShadings[i] = static_cast<u8>(req.camera[23u + i]);
            }
        } else {
            outPlan.camHashShadings = {4u, 3u, 3u, 3u};
        }
    }

    // 7. Focus animation lock check (after camera check, matching PWA order)
    if (hasFocus || wantFocusSel) {
        const u32 focusIdx = (req.presentMask & kViewHasIndex)
            ? targetIdx
            : (outPlan.applyCamToMain && (req.presentMask & kViewHasCamera)
                   ? static_cast<u32>(outPlan.camActiveIndex)
                   : targetIdx);
        const bool focusDetached = (req.presentMask & kViewHasIndex)
            ? targetDetached
            : (outPlan.applyCamToMain ? false : targetDetached);
        if (!focusDetached && focusIdx == 0u && ctx.mainNavOwnedByAnimation) {
            outError = "Camera navigation is owned by animation";
            return ViewStatus::AnimationLocked;
        }
        if (hasFocus) outPlan.applyMask |= kViewHasFocus;
        if (wantFocusSel) outPlan.applyMask |= kViewHasFocusSelection;
    }

    // 8. Layout & transform options (quantize then snap precedence matching PWA setTransformOptions; UV forces pivot off)
    if (req.presentMask & kViewHasSingle) {
        outPlan.single = req.single;
        outPlan.applyMask |= kViewHasSingle;
    }
    bool nextUv = ctx.currentUv;
    if (req.presentMask & kViewHasUv) {
        nextUv = req.uv;
        outPlan.applyMask |= kViewHasUv;
    }
    bool nextPivot = ctx.currentPivot;
    if (req.presentMask & kViewHasPivot) {
        nextPivot = req.pivot;
        outPlan.applyMask |= kViewHasPivot;
    }
    if (nextUv) nextPivot = false;

    bool nextQuant = ctx.currentQuantize;
    bool nextSnap  = ctx.currentSnap;
    if (req.presentMask & kViewHasQuantize) {
        nextQuant = req.quantize;
        if (nextQuant) nextSnap = false;
        outPlan.applyMask |= kViewHasQuantize;
    }
    if (req.presentMask & kViewHasSnap) {
        nextSnap = req.snap;
        if (nextSnap) nextQuant = false;
        outPlan.applyMask |= kViewHasSnap;
    }

    outPlan.targetIndex    = targetIdx;
    outPlan.targetDetached = targetDetached;
    outPlan.finalUv        = nextUv;
    outPlan.finalPivot     = nextPivot;
    outPlan.finalQuantize  = nextQuant;
    outPlan.finalSnap      = nextSnap;
    return ViewStatus::Ok;
}

void ViewWindowRegistry::reset() {
    entries_.clear();
    entries_.reserve(8u);
    for (u8 i = 0u; i < 4u; ++i) {
        entries_.push_back(ViewWindowEntry{i, i, 0u, true, true, false, false});
    }
    activeIndex_ = 0u;
    nextDetachedIndex_ = 4u;
}

bool ViewWindowRegistry::available(u32 index) const noexcept {
    for (const auto& e : entries_) {
        if (e.index == index && !e.closing) return true;
    }
    return false;
}

ViewStatus ViewWindowRegistry::open(u8 sourceKind, bool gestureBusy,
                                    u32& outIndex, u32& outSlot, std::string& outError) {
    outIndex = 0u;
    outSlot = 0u;
    outError.clear();
    if (gestureBusy) {
        outError = "Cannot open view window during active gesture";
        return ViewStatus::Busy;
    }
    if (sourceKind > 3u) {
        outError = "Invalid source view index";
        return ViewStatus::InvalidArgument;
    }
    // Allocate lowest unused positive slot (1, 2, 3, ...)
    u32 slot = 1u;
    for (;;) {
        bool used = false;
        for (const auto& e : entries_) {
            if (e.detached && !e.closing && e.slot == slot) { used = true; break; }
        }
        if (!used) break;
        ++slot;
    }
    const u32 idx = nextDetachedIndex_++;
    entries_.push_back(ViewWindowEntry{idx, sourceKind, slot, true, true, false, true});
    activeIndex_ = idx;
    outIndex = idx;
    outSlot = slot;
    return ViewStatus::Ok;
}

ViewStatus ViewWindowRegistry::focus(u32 index, std::string& outError) {
    outError.clear();
    for (const auto& e : entries_) {
        if (e.index == index && !e.closing) {
            activeIndex_ = index;
            return ViewStatus::Ok;
        }
    }
    outError = "Invalid view instance";
    return ViewStatus::NotFound;
}

ViewStatus ViewWindowRegistry::close(u32 index, bool gestureBusy,
                                     u32& outFallbackIndex, std::string& outError) {
    outFallbackIndex = activeIndex_;
    outError.clear();
    if (index < 4u) {
        outError = "Cannot close main view";
        return ViewStatus::InvalidArgument;
    }
    if (gestureBusy) {
        outError = "Cannot close view window during active gesture";
        return ViewStatus::Busy;
    }
    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        if (it->index == index) {
            entries_.erase(it);
            if (activeIndex_ == index) activeIndex_ = 0u;
            outFallbackIndex = activeIndex_;
            return ViewStatus::Ok;
        }
    }
    outError = "Invalid view instance";
    return ViewStatus::NotFound;
}

ViewStatus ViewWindowRegistry::setLayout(u32 index, bool single, std::string& outError) {
    outError.clear();
    for (auto& e : entries_) {
        if (e.index == index && !e.closing) {
            e.single = single;
            return ViewStatus::Ok;
        }
    }
    outError = "Invalid view instance";
    return ViewStatus::NotFound;
}

ViewStatus ViewWindowRegistry::setLifecycle(u32 index, bool ready, bool closing, std::string& outError) {
    outError.clear();
    for (auto& e : entries_) {
        if (e.index == index) {
            e.ready = ready;
            e.closing = closing;
            return ViewStatus::Ok;
        }
    }
    outError = "Invalid view instance";
    return ViewStatus::NotFound;
}

} // namespace frame::editor::view
