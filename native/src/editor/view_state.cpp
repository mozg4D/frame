#include "editor/view_state.hpp"

#include "editor/command_service.hpp"
#include "editor/component_selection.hpp"
#include "scene/viewport_camera.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <numbers>

namespace frame::editor::view {
namespace {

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

bool parseShadingMode(std::string_view raw,
                      ShadingHashCode& outHash, u8& outSaved) noexcept {
    if (raw.empty()) return false;
    for (u8 i = 0u; i < kShadingCount; ++i) {
        if (raw == kShadingTokens[i]) {
            outHash = static_cast<ShadingHashCode>(i);
            outSaved = kHashToSaved[i];
            return true;
        }
    }
    return false;
}

u32 packShadingInfo(ShadingHashCode code) noexcept {
    const auto solid = toSolidShading(code);
    const u32 pipeline = solid == ShadingHashCode::Solid ? 1u :
                         solid == ShadingHashCode::SolidWire ? 2u :
                         solid == ShadingHashCode::SolidIsoparms ? 3u : 0u;
    const u32 bits =
        (isSurfaceShading(code) ? 1u : 0u) |
        (isRenderShading(code) ? 2u : 0u) |
        (isSurfaceNoLines(code) ? 4u : 0u) |
        (hasLineShading(code) ? 8u : 0u) |
        (static_cast<u32>(toRenderShading(code)) << 8u) |
        (static_cast<u32>(solid) << 12u) |
        (pipeline << 4u);
    return bits;
}

CameraBasis computeViewBasis(u8 webKind, f64 yawRad, f64 pitchRad, f64 rollRad, CameraAngles angles) noexcept {
    const bool scene = angles == CameraAngles::Scene;
    const u8 k = webKind & 3u;
    CameraBasis b{};
    if (k == 1u && (scene || (yawRad == 0 && pitchRad == std::numbers::pi / 2))) {
        b.right   = {1.0, 0.0, 0.0};
        b.up      = {0.0, 0.0, 1.0};
        b.forward = {0.0, -1.0, 0.0};
        b.parity  = -1;
        return b;
    }
    if (k == 2u && (scene || (yawRad == 0 && pitchRad == 0))) {
        b.right   = {1.0, 0.0, 0.0};
        b.up      = {0.0, 1.0, 0.0};
        b.forward = {0.0, 0.0, -1.0};
        b.parity  = 1;
        return b;
    }
    if (k == 3u && (scene || (yawRad == std::numbers::pi / 2 && pitchRad == 0))) {
        b.right   = {0.0, 0.0, 1.0};
        b.up      = {0.0, 1.0, 0.0};
        b.forward = {1.0, 0.0, 0.0};
        b.parity  = 1;
        return b;
    }
    // Scene yaw is measured from +Z, yaw in the file from -Z. Flip both
    // trigonometric values directly to preserve tiny angles at either pole.
    const f64 sign = scene ? -1.0 : 1.0;
    const f64 cy = sign * std::cos(yawRad), sy = sign * std::sin(yawRad);
    const f64 cx = std::cos(pitchRad), sx = std::sin(pitchRad);
    const f64 c = k ? 1.0 : std::cos(rollRad), r = k ? 0.0 : std::sin(rollRad);
    const f64 z = k ? 1.0 : -1.0;
    b.right   = {cy * c + sx * sy * r, cx * r, z * (sy * c - sx * cy * r)};
    b.up      = {-cy * r + sx * sy * c, cx * c, z * (-sy * r - sx * cy * c)};
    if (k == 1u) b.up = -b.up;
    b.forward = {cx * sy, -sx, -z * cx * cy};
    b.parity = k <= 1u ? -1 : 1;
    return b;
}

namespace {
template<class P>
constexpr P subtractRow(P a, P b) noexcept {
    return {a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w};
}

template<class P>
constexpr std::array<P, 6> clipVolume(P x, P y, P w, P nearP, P farP) noexcept {
    const auto add = [w](P r) { return P{w.x + r.x, w.y + r.y, w.z + r.z, w.w + r.w}; };
    return {add(x), subtractRow(w,x), add(y), subtractRow(w,y), nearP, farP};
}
} // namespace

std::array<Vec4f,6> reverseZFrustum(const f32* m) noexcept {
    const auto row = [m](int i) { return Vec4f{m[i], m[4+i], m[8+i], m[12+i]}; };
    const auto z = row(2), w = row(3);
    auto result = clipVolume(row(0), row(1), w, subtractRow(w,z), z);
    for (auto& plane : result) {
        const f32 length = std::hypot(plane.x, plane.y, plane.z);
        if (length > 0) {
            const f32 inv = 1.0f / length;
            plane = {plane.x * inv, plane.y * inv, plane.z * inv, plane.w * inv};
        } else plane = {0,0,0,1};
    }
    return result;
}

ViewVolume ViewVolume::fromCamera(const OrbitProjection& p, f64 nearP, f64 farP) noexcept {
    const auto row = [](Vec3d axis, f64 t, f64 k) {
        return ClipPlane{axis.x*k, axis.y*k, axis.z*k, t*k};
    };
    const f64 inv = 1.0 / p.halfHeight, depth = p.eyeZ - p.orbit.z;
    const auto x = row(p.basis.right, p.orbit.x + p.panX, inv / (p.width / p.height));
    const auto y = row(p.basis.up, p.orbit.y + p.panY, inv);
    const auto w = p.ortho ? ClipPlane{0,0,0,1} : row(p.basis.forward, depth, 1);
    return {clipVolume(x, y, w, row(p.basis.forward, depth - nearP, 1),
                      row(p.basis.forward, depth - farP, -1)), p.centerMm, p.scale};
}

ViewVolume::Relation ViewVolume::classify(Vec3d lo, Vec3d hi, bool containment) const noexcept {
    lo = (lo - centerMm) * scale;
    hi = (hi - centerMm) * scale;
    for (const auto& p : planes) {
        const auto distance = [&](Vec3d a, Vec3d b) {
            return p.w + p.x * (p.x < 0 ? a.x : b.x) + p.y * (p.y < 0 ? a.y : b.y) +
                   p.z * (p.z < 0 ? a.z : b.z);
        };
        if (distance(lo,hi) < 0) return Outside;
        if (containment && !(distance(hi,lo) >= 0)) containment = false;
    }
    return containment ? Inside : Partial;
}

size_t PaneLayout::write(CameraArray& values, size_t preserve) const noexcept {
    values[21] = active;
    values[22] = single ? 1.0 : 0.0;
    std::copy(shading.begin(), shading.end(), values.begin() + 23);
    if (preserve >= 27 || shading != kDefaultShading) return 27;
    return preserve >= 23 || active || !single ? 23 : 12;
}

OrthoState OrthoState::fromWorld(u8 kind, Vec3d center, f64 halfHeight) noexcept {
    const auto c = computeViewBasis(kind, 0, 0, 0, CameraAngles::Scene).toView(center);
    return {{c.x, c.y}, halfHeight};
}

OrthoState OrthoState::read(u8 kind, const f64* values) noexcept {
    const auto row = values + 12 + (kind - 1) * 3;
    return {{row[0], row[1]}, row[2]};
}

void OrthoState::write(u8 kind, CameraArray& values) const noexcept {
    auto row = values.data() + 12 + (kind - 1) * 3;
    row[0] = centerMm.x;
    row[1] = centerMm.y;
    row[2] = halfHeightMm;
}

Vec3d OrthoState::worldCenter(u8 kind) const noexcept {
    return computeViewBasis(kind, 0, 0, 0, CameraAngles::Scene).fromView({centerMm.x, centerMm.y, 0});
}

OrbitPose OrbitSpace::initial(u8 kind) noexcept {
    constexpr f64 pi = std::numbers::pi;
    return {kind == 3 ? pi / 2 : kind == 0 ? -pi / 4 : 0.0,
            kind == 1 ? pi / 2 : kind == 0 ? pi / 6 : 0.0,
            kind ? 2.41421356 / 3.2 : 1.0, 0, 0, 0, 0, 0, 0, 0, 0, 3.2};
}

OrbitPose OrbitSpace::restore(u8 kind, const f64* values) const noexcept {
    if (kind) {
        auto pose = initial(kind);
        const auto ortho = OrthoState::read(kind, values);
        const auto c = computeViewBasis(kind, pose[0], pose[1], 0).toView(centerMm);
        pose[2] = 1.0 / (ortho.halfHeightMm * scale);
        pose[3] = (c.x - ortho.centerMm.x) * scale;
        pose[4] = (c.y - ortho.centerMm.y) * scale;
        return pose;
    }
    const Vec3d eye{values[8], values[9], values[10]};
    const auto p = computeViewBasis(0, values[0], values[1], roll).toView((eye - centerMm) * scale);
    const f64 x = values[3] * scale, y = values[4] * scale;
    return {values[0], values[1], values[2], x, y, (values[5] - centerMm.x) * scale,
        (values[6] - centerMm.y) * scale, (values[7] - centerMm.z) * scale,
        -x - p.x, -y - p.y, 3.2 - p.z, values[11] * scale};
}

size_t OrbitSpace::record(CameraArray& v, const PaneLayout& layout, bool separate,
                          bool exactEye, const f64* states) const noexcept {
    // Preserve every authored bit until an actual navigation or pose edit.
    std::copy_n(states, 12, v.begin());
    if (!exactEye) {
        const auto basis = computeViewBasis(0, v[0], v[1], roll);
        const auto eye = basis.positionMm(v[3], v[4], {v[8], v[9], v[10]}, centerMm, scale);
        v[3] /= scale; v[4] /= scale; v[11] /= scale;
        v[5] = v[5] / scale + centerMm.x;
        v[6] = v[6] / scale + centerMm.y;
        v[7] = v[7] / scale + centerMm.z;
        v[8] = eye.x; v[9] = eye.y; v[10] = eye.z;
    }
    size_t preserve = separate ? 27 : 12;
    for (u8 k = 1; k < 4; ++k) {
        const auto* s = states + k * 12;
        const auto def = initial(k);
        if (preserve == 12 && !std::equal(def.begin(), def.end(), s)) preserve = 23;
        const auto c = computeViewBasis(k, s[0], s[1], 0).toView(centerMm);
        OrthoState{{c.x - (s[3] + s[8]) / scale, c.y - (s[4] + s[9]) / scale},
                   1.0 / (s[2] * scale)}.write(k, v);
    }
    return layout.write(v, preserve);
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
    const Vec3d c = computeViewBasis(k, yawRad, pitchRad, rollRad).toView(pointNorm);
    if (!(fovYDeg > 0.0 && fovYDeg < 180.0)) return plan;
    // Keep Frame's 45 degree framing. A sphere subtends asin(radius / distance).
    // A point has no visible extent and needs a non-zero camera distance.
    const f64 radiusMm = diagMm > 0.0 ? diagMm * 0.5 : 0.1;
    const f64 halfAngle = fovYDeg * (3.14159265358979323846 / 360.0);
    const f64 distMm = radiusMm * (2.8 * std::sin(3.14159265358979323846 / 8.0) / std::sin(halfAngle));
    const f64 depthNorm = distMm * sceneScale;
    const f64 orthoHalfMm = 1.1 * radiusMm;

    plan.targetMm          = centerMm;
    plan.orbitPivotNorm    = pointNorm;
    plan.orbitOffsetNorm   = {-c.x, -c.y, k ? 0.0 : (3.2 - c.z - depthNorm)};
    plan.radiusMm          = radiusMm;
    plan.distanceMm        = distMm;
    plan.orthoHalfHeightMm = orthoHalfMm;
    plan.orbitDepthNorm    = depthNorm;
    plan.zoomNorm          = k ? (1.0 / (orthoHalfMm * sceneScale)) : 1.0;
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

    const auto basis = computeViewBasis(k, yawRad, pitchRad, rollRad);
    auto measureBox = [&](const Vec3d& bMin, const Vec3d& bMax, f64& outFront, f64& outBack, f64& outPad) {
        f64 front = orthographic ? 0.0 : std::numeric_limits<f64>::infinity();
        f64 back  = 0.001;
        for (int mask = 0; mask < 8; ++mask) {
            const Vec3d p{
                (((mask & 1) ? bMax.x : bMin.x) - sceneCenterMm.x) * sceneScale,
                (((mask & 2) ? bMax.y : bMin.y) - sceneCenterMm.y) * sceneScale,
                (((mask & 4) ? bMax.z : bMin.z) - sceneCenterMm.z) * sceneScale,
            };
            const f64 depth = 3.2 + dot(basis.forward, p) - orbitOffsetNorm.z;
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

bool needsRebase(Vec3d originMm, Vec3d anchorMm, bool interactionActive) noexcept {
    if (interactionActive) return false;
    const Vec3d delta = anchorMm - originMm;
    const f64 distance2 = dot(delta, delta);
    return std::isfinite(distance2) && distance2 > kRebaseRadiusMm * kRebaseRadiusMm;
}

static bool rebase(Vec3d& origin, u64& count, Vec3d anchor, bool interaction, Vec3d& delta) noexcept {
    if (!needsRebase(origin, anchor, interaction)) {
        delta = {};
        return false;
    }
    delta = anchor - origin;
    origin = anchor;
    ++count;
    return true;
}

bool FloatingOriginState::evaluateViewportRebase(Vec3d anchorMm, bool interactionActive, Vec3d& outDeltaMm) noexcept {
    return rebase(originMm, rebaseCount, anchorMm, interactionActive, outDeltaMm);
}

bool FloatingOriginState::evaluatePathTracerRebase(Vec3d camPosMm, Vec3d& outDeltaMm) noexcept {
    return rebase(pathTracerOriginMm, pathTracerRebases, camPosMm, false, outDeltaMm);
}

ViewStatus planViewSet(const ViewSetRequest& req,
                       const ViewSetContext& ctx,
                       ViewSetPlan& outPlan,
                       std::string& outError) {
    outPlan = ViewSetPlan{};
    outError.clear();

    // 1. Validate index
    u32 targetIdx = ctx.currentIndex;
    if (req.presentMask & kViewHasIndex) {
        if (req.index < 0 || req.index > static_cast<i64>(std::numeric_limits<u32>::max())) {
            outError = "Unknown view instance: " + std::to_string(req.index);
            return ViewStatus::InvalidArgument;
        }
        targetIdx = static_cast<u32>(req.index);
        if (targetIdx >= 4u && !ctx.requestedDetachedOpen) {
            outError = "Unknown view instance: " + std::to_string(req.index);
            return ViewStatus::InvalidArgument;
        }
    }

    // 2. Validate shading
    if (req.presentMask & kViewHasShading) {
        ShadingHashCode sh{};
        u8 saved = 0u;
        if (!parseShadingMode(req.shading, sh, saved)) {
            outError = "Unknown shading mode: " + std::string(req.shading);
            return ViewStatus::InvalidArgument;
        }
        outPlan.shadingHash = sh;
        outPlan.shadingSaved = saved;
    }

    // 3. Validate selection mode
    if (req.presentMask & kViewHasMode) {
        comp_sel::Mode m{};
        if (!comp_sel::parseMode(req.mode, m)) {
            outError = "Invalid selection mode: " + std::string(req.mode);
            return ViewStatus::InvalidArgument;
        }
        outPlan.modeCode = static_cast<u8>(m);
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
    }

    // 5. Validate focus vs focusSelection mutual exclusion
    const bool hasFocus = (req.presentMask & kViewHasFocus) != 0u;
    const bool wantFocusSel = (req.presentMask & kViewHasFocusSelection) != 0u;
    if (hasFocus && wantFocusSel) {
        outError = "Specify either focus or focusSelection, not both";
        return ViewStatus::InvalidArgument;
    }

    // 6. Validate camera record and animation lock on main view 0
    if (req.presentMask & kViewHasCamera) {
        if (targetIdx < 4u && ctx.mainNavOwnedByAnimation) {
            outError = "Camera animation owns the main view";
            return ViewStatus::AnimationLocked;
        }
        if (!validCameraRecord(req.camera)) {
            outError = "Invalid camera record";
            return ViewStatus::InvalidArgument;
        }
    }
    if ((hasFocus || wantFocusSel) && targetIdx == 0u && ctx.mainNavOwnedByAnimation) {
        outError = "Camera navigation is owned by animation";
        return ViewStatus::AnimationLocked;
    }

    const auto flags = [](bool snap, bool quantize, bool pivot, bool uv) -> u32 {
        return (snap ? 1u : 0u) | (quantize ? 2u : 0u) | (pivot ? 4u : 0u) | (uv ? 8u : 0u);
    };
    const auto tools = resolveViewTools(flags(ctx.currentSnap, ctx.currentQuantize, ctx.currentPivot, ctx.currentUv),
                                        (req.presentMask / kViewHasSnap) & 15u,
                                        flags(req.snap, req.quantize, req.pivot, req.uv));
    outPlan.targetIndex = targetIdx;
    outPlan.single = req.single;
    outPlan.applyMask = req.presentMask;
    outPlan.finalSnap = (tools & 1u) != 0;
    outPlan.finalQuantize = (tools & 2u) != 0;
    outPlan.finalPivot = (tools & 4u) != 0;
    outPlan.finalUv = (tools & 8u) != 0;
    return ViewStatus::Ok;
}

ViewStatus ViewWindowRegistry::open(u32 source, WindowViews& views) {
    if (source >= occupied_.size()) return ViewStatus::InvalidArgument;
    auto& slots = occupied_[source];
    const auto slot = static_cast<size_t>(std::find(slots.begin(), slots.end(), false) - slots.begin());
    // Placement is per source projection. Encode it in the root ID so
    // closing a sibling cannot renumber any surviving pane.
    const u64 root = 4u + 4u * (static_cast<u64>(slot) * 4u + source);
    if (root + 3u >= UINT32_MAX) return ViewStatus::OutOfRange;
    if (slot == slots.size()) slots.push_back(true);
    else slots[slot] = true;
    views.root = static_cast<u32>(root);
    views.placement = static_cast<u32>(slot);
    for (u32 kind = 0; kind < views.pane.size(); ++kind)
        views.pane[kind] = views.root + ((kind + 4u - source) % 4u);
    return ViewStatus::Ok;
}

bool ViewWindowRegistry::close(u32 root) noexcept {
    if (root < 4u || (root % 4u) != 0u) return false;
    const u32 group = root / 4u - 1u;
    auto& slots = occupied_[group % 4u];
    const u32 slot = group / 4u;
    if (slot >= slots.size() || !slots[slot]) return false;
    slots[slot] = false;
    while (!slots.empty() && !slots.back()) slots.pop_back();
    return true;
}

} // namespace frame::editor::view
