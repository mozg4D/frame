#include "scene/viewport_camera.hpp"
#include "scene/scene_store.hpp"
#include "geometry/spline_edit.hpp"

#include <algorithm>
#include <cmath>
#include <limits>


namespace frame {

ViewportCamera::ViewportCamera(ViewKind kind) : viewKind_(kind) {
    recomputePose();
}

void ViewportCamera::resetEmptyPerspective() {
    viewKind_ = ViewKind::Perspective;
    resetSurfaceMemory();
    fromHashCameraArray(kEmptyPerspective);
}

void ViewportCamera::setViewKind(ViewKind kind) {
    if (viewKind_ == kind) return;
    const bool wasOrtho = isOrtho();
    viewKind_ = kind;
    if (!wasOrtho && isOrtho()) {
        // Sync orthographic scale smoothly to current perspective view span at target
        orthoHalfHeight_ = std::clamp(distance_ * std::tan(static_cast<f64>(fovYRad_) * 0.5), 1e-4, 5e5);
    } else if (wasOrtho && !isOrtho()) {
        distance_ = std::clamp(orthoHalfHeight_ / std::tan(static_cast<f64>(fovYRad_) * 0.5), 1e-4, 1e6);
    }
    hasPrev_ = false;
    recomputePose();
}

namespace {
bool finiteVec3(Vec3d v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
} // namespace

void ViewportCamera::setTargetAndAngles(Vec3d target, f64 yawRad, f64 pitchRad, f64 distance) {
    if (!finiteVec3(target) || !std::isfinite(yawRad) || !std::isfinite(pitchRad) || !std::isfinite(distance)) return;
    target_          = target;
    yaw_             = yawRad;
    pitch_           = pitchRad;
    distance_        = std::max(distance, 1e-4);
    orthoHalfHeight_ = std::clamp(distance_ * std::tan(static_cast<f64>(fovYRad_) * 0.5), 1e-4, 5e5);
    rememberedDepth_ = distance_;
    recomputePose();
}

void ViewportCamera::setOrthoCenterAndHalfHeight(Vec3d target, f64 halfHeight) {
    if (!finiteVec3(target) || !std::isfinite(halfHeight)) return;
    target_          = target;
    orthoHalfHeight_ = std::clamp(halfHeight, 1e-4, 5e5);
    distance_        = std::clamp(orthoHalfHeight_ / std::tan(fovYRad_ * 0.5), 1e-4, 1e6);
    rememberedDepth_ = distance_;
    recomputePose();
}

void ViewportCamera::setOrthoCenterAndHalfHeightMm(Vec3d targetMm, f64 halfHeightMm) {
    if (!finiteVec3(targetMm) || !std::isfinite(halfHeightMm)) return;
    setOrthoCenterAndHalfHeight(targetMm * 0.001, halfHeightMm * 0.001);
    orthoTargetMm_     = targetMm;
    orthoHalfHeightMm_ = std::max(halfHeightMm, 1e-9);
    hasOrthoMm_        = true;
}

bool ViewportCamera::applyHashOrthoView(std::span<const f64> vals, u32 webViewIdx, ViewportCamera& dst) {
    if (vals.size() < 23 || webViewIdx < 1u || webViewIdx > 3u) return false;
    static constexpr ViewKind kWebIdxToViewKind[4] = {
        ViewKind::Perspective, ViewKind::Top, ViewKind::Right, ViewKind::Front
    };
    dst.setViewKind(kWebIdxToViewKind[webViewIdx]);
    const size_t j = 12u + 3u * (webViewIdx - 1u);
    const f64 xMm = vals[j], yMm = vals[j + 1], halfHMm = vals[j + 2];
    if (!std::isfinite(xMm) || !std::isfinite(yMm) || !std::isfinite(halfHMm) || !(halfHMm > 0.0)) return false;
    const Vec3d centerMm = (webViewIdx == 1u) ? Vec3d{xMm, 0.0, yMm}
                         : (webViewIdx == 2u) ? Vec3d{xMm, yMm, 0.0}
                                              : Vec3d{0.0, yMm, xMm};
    dst.setOrthoCenterAndHalfHeightMm(centerMm, halfHMm);
    return true;
}

Vec3d ViewportCamera::projectionOriginMm() const {
    if (isOrtho()) {
        return hasOrthoMm_ ? orthoTargetMm_ : (target_ * 1000.0);
    }
    if (perspective_.mmToSceneScale > 0.0) {
        const auto& v = perspective_.values;
        const f64 factor = perspective_.mmToSceneScale * 1000.0;
        return factor == 1.0 ? Vec3d{v[8], v[9], v[10]} : Vec3d{v[8] * factor, v[9] * factor, v[10] * factor};
    }
    return positionWorld_ * 1000.0;
}

void ViewportCamera::orbit(f64 deltaYawRad, f64 deltaPitchRad) {
    if (isOrtho()) return; // Orthographic views keep fixed canonical axes
    if (!std::isfinite(deltaYawRad) || !std::isfinite(deltaPitchRad)) return;
    yaw_ += deltaYawRad;
    pitch_ += deltaPitchRad;
    recomputePose();
}

namespace {
void computePerspBasisFloat64(f64 yaw, f64 pitch, f64 roll, Vec3d& outR, Vec3d& outU, Vec3d& outF) {
    const f64 cp = std::cos(pitch);
    const f64 sp = std::sin(pitch);
    const f64 cy = std::cos(yaw);
    const f64 sy = std::sin(yaw);
    const Vec3d dirToEye{cp * sy, sp, cp * cy};
    outF = -dirToEye;
    // Keep the authored yaw/pitch hemisphere through both poles. Normalizing
    // cross(forward, worldUp) flips right when cos(pitch) changes sign and is
    // undefined at the poles. This analytic basis stays orthonormal there and
    // retains Frame's reflected screen-right convention (Camera +Z = -right).
    outR = {-cy, 0.0, sy};
    outU = {-sp * sy, cp, -sp * cy};
    if (std::abs(roll) > 1e-9) {
        const f64 cr = std::cos(roll);
        const f64 sr = std::sin(roll);
        const Vec3d r2 = outR * cr + outU * sr;
        const Vec3d u2 = outU * cr - outR * sr;
        outR = r2;
        outU = u2;
    }
}
} // namespace

void ViewportCamera::lookAround(f64 deltaYawRad, f64 deltaPitchRad) {
    if (isOrtho()) return;
    if (!std::isfinite(deltaYawRad) || !std::isfinite(deltaPitchRad)) return;
    const Vec3d eye = positionWorld_;
    yaw_   += deltaYawRad;
    pitch_ += deltaPitchRad;
    Vec3d r{}, u{}, f{};
    computePerspBasisFloat64(yaw_, pitch_, roll_, r, u, f);
    const f64 d = std::clamp(distance_, 1e-4, 1e6);
    target_ = eye + f * d;
    recomputePose();
}

OrbitDragAnchor ViewportCamera::beginOrbitDrag(Vec3d pivotWorld, bool rememberSurface) {
    OrbitDragAnchor anchor{};
    if (isOrtho()) return anchor;
    if (!std::isfinite(pivotWorld.x) || !std::isfinite(pivotWorld.y) || !std::isfinite(pivotWorld.z)) {
        pivotWorld = target_;
    }
    if (rememberSurface) {
        rememberSurfacePoint(pivotWorld);
    }
    Vec3d r0{}, u0{}, f0{};
    basisFloat64(r0, u0, f0);
    const Vec3d v0 = positionWorld_ - pivotWorld;

    anchor.pivotWorld = pivotWorld;
    anchor.startYaw   = yaw_;
    anchor.startPitch = pitch_;
    anchor.localX     = dot(v0, r0);
    anchor.localY     = dot(v0, u0);
    anchor.localZ     = std::clamp(dot(pivotWorld - positionWorld_, f0), 1e-4, 1e6);
    anchor.valid      = true;
    return anchor;
}

void ViewportCamera::updateOrbitDrag(const OrbitDragAnchor& anchor, f64 totalDeltaYawRad, f64 totalDeltaPitchRad) {
    if (isOrtho()) return;
    if (!std::isfinite(totalDeltaYawRad) || !std::isfinite(totalDeltaPitchRad)) return;
    if (!anchor.valid) {
        orbit(totalDeltaYawRad, totalDeltaPitchRad);
        return;
    }
    if (!finiteVec3(anchor.pivotWorld) || !std::isfinite(anchor.startYaw) || !std::isfinite(anchor.startPitch) ||
        !std::isfinite(anchor.localX) || !std::isfinite(anchor.localY) || !std::isfinite(anchor.localZ)) {
        return;
    }

    yaw_   = anchor.startYaw + totalDeltaYawRad;
    pitch_ = anchor.startPitch + totalDeltaPitchRad;

    Vec3d r{}, u{}, f{};
    computePerspBasisFloat64(yaw_, pitch_, roll_, r, u, f);

    // Keep anchor.pivotWorld locked to the exact same view-space offset (and screen pixel!) throughout the orbit!
    const Vec3d newEye = anchor.pivotWorld + r * anchor.localX + u * anchor.localY - f * anchor.localZ;
    distance_          = std::clamp(anchor.localZ, 1e-4, 1e6);
    target_            = newEye + f * distance_;
    orthoHalfHeight_   = std::clamp(distance_ * std::tan(static_cast<f64>(fovYRad_) * 0.5), 1e-4, 5e5);
    recomputePose();
}

void ViewportCamera::pan(f64 deltaRightPx, f64 deltaUpPx, f32 viewportHeightPx, f64 overrideDepth) {
    if (!std::isfinite(deltaRightPx) || !std::isfinite(deltaUpPx) || !std::isfinite(viewportHeightPx)) return;
    const f64 h = std::max(static_cast<f64>(viewportHeightPx), 1.0);
    f64 worldPerPx = 0.0;
    if (isOrtho()) {
        worldPerPx = (2.0 * orthoHalfHeight_) / h;
    } else {
        const f64 depth = (std::isfinite(overrideDepth) && overrideDepth > 1e-4) ? overrideDepth : distance_;
        worldPerPx = (2.0 * depth * std::tan(static_cast<f64>(fovYRad_) * 0.5)) / h;
    }
    const Vec3d r = right_;
    const Vec3d u = up_;
    target_ = target_ - r * (deltaRightPx * worldPerPx) + u * (deltaUpPx * worldPerPx);
    recomputePose();
}

void ViewportCamera::zoom(f64 wheelSteps) {
    if (!std::isfinite(wheelSteps)) return;
    const f64 factor = std::pow(0.87, wheelSteps);
    if (!std::isfinite(factor) || !(factor > 0.0)) return;
    if (isOrtho()) {
        orthoHalfHeight_ = std::clamp(orthoHalfHeight_ * factor, 1e-4, 5e5);
        distance_ = std::clamp(orthoHalfHeight_ / std::tan(static_cast<f64>(fovYRad_) * 0.5), 1e-4, 1e6);
    } else {
        distance_ = std::clamp(distance_ * factor, 1e-4, 1e6);
        orthoHalfHeight_ = std::clamp(distance_ * std::tan(static_cast<f64>(fovYRad_) * 0.5), 1e-4, 5e5);
    }
    recomputePose();
}

void ViewportCamera::zoomAtCursor(f64 wheelSteps,
                                  f32 px,
                                  f32 py,
                                  u32 viewW,
                                  u32 viewH,
                                  const Vec3d* anchorWorld,
                                  bool rememberAnchorSurface) {
    if (!std::isfinite(wheelSteps) || !std::isfinite(px) || !std::isfinite(py)) return;
    if (viewW == 0 || viewH == 0) {
        zoom(wheelSteps);
        return;
    }
    const f64 factor = std::pow(0.87, wheelSteps);
    if (!std::isfinite(factor) || !(factor > 0.0)) return;
    const Vec3d* safeAnchor = (anchorWorld && finiteVec3(*anchorWorld)) ? anchorWorld : nullptr;
    Vec3d r{}, u{}, f{};
    basisFloat64(r, u, f);
    const bool ortho = isOrtho();
    const f64 tanHalf = std::tan(fovYRad_ * 0.5);
    Vec3d anchor{};
    bool fromSurface = false;
    f64 depth = 0.0, current = 1.0, requested;
    if (ortho) {
        current = 1.0 / orthoHalfHeight_;
        requested = 1.0 / std::clamp(orthoHalfHeight_ * factor, 1e-4, 5e5);
    } else {
        anchor = resolveNavigationAnchor(px, py, viewW, viewH, safeAnchor, true, &fromSurface);
        const auto offset = anchor - positionWorld_;
        depth = dot(offset, f);
        const f64 radius = length(offset);
        if (!(radius > 0 && depth > 0)) return;
        const f64 scale = std::clamp(radius * factor, 1e-4, 1e6) / radius;
        requested = depth / std::clamp(depth * scale, 1e-4, 1e6);
    }

    CursorZoom step{};
    if (!solveCursorZoom(ortho, {px, py}, {f64(viewW), f64(viewH)}, current, requested,
                         1.0 / tanHalf, depth, step)) return;
    const Vec3d shift = r * step.pan.x + u * step.pan.y;
    if (ortho) {
        target_ = target_ - shift;
        orthoHalfHeight_ = 1.0 / requested;
        distance_ = std::clamp(orthoHalfHeight_ / tanHalf, 1e-4, 1e6);
    } else {
        if (fromSurface && rememberAnchorSurface) rememberSurfacePoint(anchor);
        target_ = positionWorld_ + f * depth - shift;
        distance_ = rememberedDepth_ = step.depth;
        orthoHalfHeight_ = std::clamp(distance_ * tanHalf, 1e-4, 5e5);
    }
    recomputePose();
}

void ViewportCamera::frameBounds(Vec3d center, f64 radius) {
    if (!finiteVec3(center) || !std::isfinite(radius)) return;
    target_ = center;
    const f64 r = std::max(radius, 1e-4);
    distance_ = std::max(r / std::sin(static_cast<f64>(fovYRad_) * 0.45), 2e-4);
    orthoHalfHeight_ = std::max(r * 1.35, 1e-4);
    rememberedSurface_    = center;
    hasRememberedSurface_ = true;
    rememberedDepth_      = distance_;
    recomputePose();
}

void ViewportCamera::setRememberedSurfaceDepth(f64 d) {
    if (std::isfinite(d) && d > 1e-5 && d < 1e6) {
        rememberedDepth_ = d;
    }
}

void ViewportCamera::rememberSurfacePoint(Vec3d worldPos) {
    if (!std::isfinite(worldPos.x) || !std::isfinite(worldPos.y) || !std::isfinite(worldPos.z)) return;
    rememberedSurface_    = worldPos;
    hasRememberedSurface_ = true;
    const Vec3d f = forward_;
    const f64 d = dot(worldPos - positionWorld_, f);
    if (std::isfinite(d) && d > 1e-5 && d < 1e6) {
        rememberedDepth_ = d;
    }
}

void ViewportCamera::resetSurfaceMemory() {
    hasRememberedSurface_ = false;
    rememberedSurface_    = {0.0, 0.0, 0.0};
    rememberedDepth_      = distance_;
}

// Detects whether a Spline/ParamSpline is a direct child consumed by an enabled CAD generator
// (SplinePatch/Extrude/Lathe/Sweep) that currently has a built mesh.
bool isConsumedGeneratorChildSpline(const SceneStore& scene, u32 slot, bool allowWhenGeneratorSelected) {
    const auto& kinds   = scene.kinds();
    const auto& flags   = scene.flags();
    const auto& parents = scene.parentSlots();
    const u32 p = parents[slot];
    if (p == kInvalidU32) return false;
    const EntityKind pk = kinds[p];
    if (pk == EntityKind::SplinePatch || pk == EntityKind::Extrude ||
        pk == EntityKind::Lathe || pk == EntityKind::Sweep) {
        if ((flags[p] & kEntityEnabled) != 0u && scene.meshIndices()[p] != kInvalidU32) {
            if (allowWhenGeneratorSelected && (flags[p] & kEntitySelected) != 0u) return false;
            return true;
        }
    }
    return false;
}

bool pickVisibleSplineWorldPoint(const SceneStore& scene,
                                 const ViewportCamera& cam,
                                 u32 viewW,
                                 u32 viewH,
                                 f32 lx,
                                 f32 ly,
                                 f32 uiScale,
                                 SplinePick purpose,
                                 Vec3d& outWorldPos,
                                 f32* outViewDepth,
                                 EntityId* outEntity) {
    if (purpose == SplinePick::Ignore || scene.splineSlots().empty()) return false;
    // Ray hits measure depth from the eye even in orthographic panes.
    // The authoring projection reports offsets from the pane target.
    const bool ortho = cam.isOrtho();
    Vec3d right{}, up{}, forward{};
    cam.basisFloat64(right, up, forward);
    const Vec3d eyeMm = cam.positionWorld() * 1000.0;
    const f64 scale = ortho ? cam.orthoHalfHeightMm() : std::tan(cam.fovYRad64() * 0.5);
    const auto project = [&](Vec3d p) {
        return projectPointMm(nullptr, p * 1000.0, ortho, eyeMm, right, up, forward, scale,
                              0, 0, std::max(viewW, 1u), std::max(viewH, 1u), true, cam.farPlane() * 1000.0);
    };
    const bool navigation = purpose == SplinePick::Navigation;
    const f32 maxDistPx = (navigation ? 8.0f : 12.0f) * std::max(uiScale, 1.0f);
    f32 bestDistPx = maxDistPx;
    f64 bestDepth = std::numeric_limits<f64>::infinity();
    bool found     = false;
    Vec3d bestW{};
    EntityId bestEntity = EntityId::invalid();

    // Navigation chooses the frontmost curve within the aperture. Selection
    // keeps the existing distance preference and its larger hit radius.
    const auto accept = [&](f64 d, f64 depth) {
        if (navigation) return d <= maxDistPx && depth > 0 && (!found || depth < bestDepth);
        return d <= bestDistPx && (!found || depth < bestDepth - 1e-4f || d < bestDistPx - 0.5f);
    };
    const auto& kinds = scene.kinds();
    const auto& ids   = scene.entityIds();
    const auto& ws    = scene.worldTransforms();
    for (u32 i : scene.splineSlots()) {
        if (!scene.isSlotVisibleEffective(i)) continue;
        const EntityKind k = kinds[i];
        const SplineNodeData* sd = scene.splineData(ids[i]);
        if (!sd || sd->cage.vertices.empty()) continue;
        const bool isPatch = (k == EntityKind::SplinePatch) || sd->isSurfacePatch;
        if (!isPatch && (scene.flags()[i] & kEntitySelected) == 0u && isConsumedGeneratorChildSpline(scene, i, false)) {
            continue;
        }
        const Mat4d& w = ws[i];

        // Navigation uses the closest point on each projected span. Its
        // endpoints already participate through clamping. Object selection
        // also admits control points and retains its wider aperture.
        if (!navigation || sd->cage.segments.empty()) for (const auto& v : sd->cage.vertices) {
            const Vec3d wp = w.transformPoint(v.pos);
            const auto p = project(wp);
            if (!p.visible) continue;
            const f64 depth = p.depthMm * 0.001;
            const f32 d = static_cast<f32>(std::hypot(p.screen.x - lx, p.screen.y - ly));
            if (accept(d, depth)) {
                bestDistPx = d;
                bestDepth  = depth;
                bestW      = wp;
                bestEntity = ids[i];
                found      = true;
            }
        }
        constexpr int kSteps = 12;
        for (const auto& seg : sd->cage.segments) {
            if (seg.a >= sd->cage.vertices.size() || seg.b >= sd->cage.vertices.size()) continue;
            const Vec3d& pa = sd->cage.vertices[seg.a].pos;
            const Vec3d& pb = sd->cage.vertices[seg.b].pos;
            Vec3d prevW = w.transformPoint(pa);
            auto prev = project(prevW);
            const Vec3d lastW = w.transformPoint(pb);
            const auto last = project(lastW);
            const bool straight = dot(seg.ha, seg.ha) == 0.0 && dot(seg.hb, seg.hb) == 0.0;
            const int steps = straight && prev.visible && last.visible ? 1 : kSteps;
            for (int j = 1; j <= steps; ++j) {
                const Vec3d curW = j == steps ? lastW : w.transformPoint(
                    spline_edit::evalCubic(pa, seg.ha, seg.hb, pb, f64(j) / steps));
                const auto cur = j == steps ? last :
                    project(curW);
                ProjectedChordHit hit{};
                if (prev.visible && cur.visible &&
                    pickProjectedChord({lx, ly}, {prev.screen.x, prev.screen.y, prev.depthMm * 0.001},
                        {cur.screen.x, cur.screen.y, cur.depthMm * 0.001}, ortho,
                        navigation ? maxDistPx : bestDistPx,
                        navigation ? bestDepth : std::numeric_limits<f64>::infinity(), hit) &&
                    (navigation || accept(hit.distance, hit.depth))) {
                    bestDistPx = static_cast<f32>(hit.distance);
                    bestDepth = hit.depth;
                    bestW = prevW + (curW - prevW) * hit.parameter;
                    bestEntity = ids[i];
                    found = true;
                }
                prevW = curW;
                prev = cur;
            }
        }
    }
    if (found) {
        outWorldPos = bestW;
        if (outViewDepth) *outViewDepth = static_cast<f32>(bestDepth);
        if (outEntity) *outEntity = bestEntity;
    }
    return found;
}

Vec3d ViewportCamera::resolveSceneAnchor(const SceneStore& scene, f32 px, f32 py, u32 viewW, u32 viewH,
                                         f32 uiScale, const Vec3d* meshHit, bool& fromSurface,
                                         EntityId* curveOwner) const {
    Vec3d curve{};
    EntityId owner = EntityId::invalid();
    if (curveOwner) *curveOwner = EntityId::invalid();
    if (pickVisibleSplineWorldPoint(scene, *this, viewW, viewH, px, py, uiScale,
                                    SplinePick::Navigation, curve, nullptr, &owner)) {
        const f64 meshDepth = meshHit ? dot(*meshHit - positionWorld_, forward_) : 0.0;
        if (navigationWinner(meshDepth, dot(curve - positionWorld_, forward_), 0.0) == NavigationHit::Curve) {
            meshHit = &curve;
            if (curveOwner) *curveOwner = owner;
        }
    }
    return resolveNavigationAnchor(px, py, viewW, viewH, meshHit, scene.count() > 0u, &fromSurface);
}

Vec3d ViewportCamera::resolveNavigationAnchor(f32 px,
                                              f32 py,
                                              u32 viewW,
                                              u32 viewH,
                                              const Vec3d* surfaceHitWorld,
                                              bool sceneHasGeometry,
                                              bool* outFromSurface) const {
    if (outFromSurface) *outFromSurface = false;
    const Vec3d f = forward_;

    if (surfaceHitWorld &&
        std::isfinite(surfaceHitWorld->x) && std::isfinite(surfaceHitWorld->y) && std::isfinite(surfaceHitWorld->z)) {
        const f64 d = dot(*surfaceHitWorld - positionWorld_, f);
        if (isOrtho() || (std::isfinite(d) && d > 1e-4)) {
            if (outFromSurface) *outFromSurface = true;
            return *surfaceHitWorld;
        }
    }

    Vec3d rayO{}, rayD{};
    screenToWorldRay(px, py, std::max(viewW, 1u), std::max(viewH, 1u), rayO, rayD);
    if (isOrtho()) {
        return rayO + f * distance_;
    }

    Vec3d point{}, memoryMm = rememberedSurface_ * 1000.0;
    const Vec3d* memory = hasRememberedSurface_ && sceneHasGeometry ? &memoryMm : nullptr;
    if (navigationPlaneMm(rayO * 1000.0, rayD, f, memory, 0.001, point))
        return point * 0.001;

    const f64 fallbackDepth = (rememberedDepth_ > 1e-5 && rememberedDepth_ < 1e6) ? rememberedDepth_ : distance_;
    const f64 cosRay = std::max(dot(rayD, f), 0.1);
    return rayO + rayD * (fallbackDepth / cosRay);
}

CameraPoseSnapshot ViewportCamera::capturePose() const {
    return CameraPoseSnapshot{
        viewKind_,
        target_,
        yaw_,
        pitch_,
        roll_,
        distance_,
        orthoHalfHeight_,
        rememberedDepth_,
        perspective_
    };
}

void ViewportCamera::restorePose(const CameraPoseSnapshot& snap) {
    viewKind_        = snap.kind;
    target_          = snap.target;
    yaw_             = snap.yaw;
    pitch_           = snap.pitch;
    roll_            = snap.roll;
    distance_        = std::max(snap.distance, 1e-4);
    orthoHalfHeight_ = std::max(snap.orthoHalfHeight, 1e-4);
    rememberedDepth_ = std::max(snap.rememberedDepth, 1e-4);
    recomputePose();
    if (snap.perspective.mmToSceneScale > 0.0) {
        perspective_ = snap.perspective;
        const auto& v = perspective_.values;
        positionWorld_ = Vec3d{v[8], v[9], v[10]} * perspective_.mmToSceneScale;
    }
}

std::array<f64, 8> ViewportCamera::toHashCameraArray(f64 sceneToMmScale) const {
    return {
        target_.x * sceneToMmScale,
        target_.y * sceneToMmScale,
        target_.z * sceneToMmScale,
        yaw_,
        pitch_,
        distance_ * sceneToMmScale,
        static_cast<f64>(fovYRad_),
        orthoHalfHeight_ * sceneToMmScale
    };
}

std::array<f64, 27> ViewportCamera::toWebHashCameraArray(f64 sceneToMmScale,
                                                         u8 webShading0,
                                                         u8 activeView,
                                                         bool singleView) const {
    // Exact index.html:41346-41357 canonical 27-Float64 K::camera layout:
    // [0] yaw (web Z-reflected -> yaw_ + pi), [1] pitch, [2] zoom (>0), [3] panX, [4] panY,
    // [5..7] orbitPivot_mm, [8..10] eyeWorld_mm, [11] orbitDepth_mm (>0),
    // [12..14] Top (panX, panY, halfH_mm), [15..17] Front, [18..20] Right,
    // [21] activeView (0..3), [22] single (0/1), [23..26] viewShadings[0..3] (0..8)
    const f64 distMm  = std::max(distance_ * sceneToMmScale, 1e-3);
    const f64 orthoMm = std::max(orthoHalfHeight_ * sceneToMmScale, 1e-3);
    const u8  s0      = std::min<u8>(webShading0, 8u);
    f64 webYaw = std::fmod(yaw_ + kPiD, 2.0 * kPiD);
    if (webYaw > kPiD)  webYaw -= 2.0 * kPiD;
    if (webYaw < -kPiD) webYaw += 2.0 * kPiD;
    std::array<f64, 27> out{
        webYaw,
        pitch_,
        1.0,
        0.0,
        0.0,
        target_.x * sceneToMmScale,
        target_.y * sceneToMmScale,
        target_.z * sceneToMmScale,
        positionWorld_.x * sceneToMmScale,
        positionWorld_.y * sceneToMmScale,
        positionWorld_.z * sceneToMmScale,
        distMm,
        target_.x * sceneToMmScale, target_.z * sceneToMmScale, orthoMm,
        target_.x * sceneToMmScale, target_.y * sceneToMmScale, orthoMm,
        target_.z * sceneToMmScale, target_.y * sceneToMmScale, orthoMm,
        static_cast<f64>(std::min<u8>(activeView, 3u)),
        singleView ? 1.0 : 0.0,
        static_cast<f64>(s0),
        4.0, // isoparms
        4.0, // isoparms
        4.0  // isoparms
    };
    if (perspective_.mmToSceneScale > 0.0) {
        std::copy(perspective_.values.begin(), perspective_.values.end(), out.begin());
        const f64 factor = perspective_.mmToSceneScale * sceneToMmScale;
        if (factor != 1.0) for (size_t i = 3; i < 12; ++i) out[i] *= factor;
    }
    return out;
}

bool ViewportCamera::fromHashCameraArray(std::span<const f64> vals,
                                         f64 mmToSceneScale,
                                         u8* outWebShading0,
                                         u8* outActiveView,
                                         bool* outSingleView,
                                         bool fileDefaults) {
    if (vals.size() < 6) return false;
    for (f64 v : vals) {
        if (!std::isfinite(v)) return false;
    }

    if (vals.size() == 12 || vals.size() == 23 || vals.size() == 27) {
        if (!(mmToSceneScale > 0.0 && std::isfinite(mmToSceneScale)) || !validCameraRecord(vals))
            return false;
        const Vec3d pivot{vals[5] * mmToSceneScale, vals[6] * mmToSceneScale, vals[7] * mmToSceneScale};
        const Vec3d eye{vals[8] * mmToSceneScale, vals[9] * mmToSceneScale, vals[10] * mmToSceneScale};
        const f64 yaw = vals[0] + kPiD;
        const f64 pitch = vals[1];
        // Older stock files carried a normalized, unframed placeholder.
        // Keep the layout but let callers frame geometry in this case.
        const bool unframed = fileDefaults && length(pivot) <= 1e-9 && length(eye) <= 1e-9 &&
            std::abs(vals[3]) <= 1e-9 && std::abs(vals[4]) <= 1e-9 &&
            std::abs(vals[11] - 3.2) <= 1e-6;
        if (unframed) {
            yaw_ = yaw;
            pitch_ = pitch;
            recomputePose();
        } else {
            // The pivot is independent of the viewing ray. Use the authored
            // orientation even off axis and at either pole. Navigation starts
            // at the optical target at the supplied depth.
            const f64 depth = vals[11] * mmToSceneScale;
            Vec3d right{}, up{}, forward{};
            computePerspBasisFloat64(yaw, pitch, 0.0, right, up, forward);
            roll_ = 0.0;
            setFovDeg(45.0);
            setTargetAndAngles(eye + forward * depth, yaw, pitch, depth);
            if (!isOrtho()) {
                positionWorld_ = eye;
                std::copy_n(vals.begin(), 12, perspective_.values.begin());
                perspective_.mmToSceneScale = mmToSceneScale;
            }
        }
        if (vals.size() >= 23) {
            if (vals[14] > 1e-6) orthoHalfHeight_ = std::clamp(vals[14] * mmToSceneScale, 1e-4, 5e5);
            if (outActiveView) *outActiveView = static_cast<u8>(std::clamp<i64>(std::llround(vals[21]), 0, 3));
            if (outSingleView) *outSingleView = (vals[22] > 0.5);
        }
        if (vals.size() == 27 && outWebShading0)
            *outWebShading0 = static_cast<u8>(std::clamp<i64>(std::llround(vals[23]), 0, 8));
        hasPrev_ = false;
        return !unframed;
    }

    // Legacy native 6/8-Float64 format
    const Vec3d tgt{vals[0] * mmToSceneScale, vals[1] * mmToSceneScale, vals[2] * mmToSceneScale};
    const f64 dist = std::max(vals[5] * mmToSceneScale, 1e-4);
    setTargetAndAngles(tgt, vals[3], vals[4], dist);
    if (vals.size() >= 7 && vals[6] > 0.05 && vals[6] < 2.8) {
        fovYRad_ = vals[6];
    }
    if (vals.size() >= 8 && vals[7] > 1e-4) {
        orthoHalfHeight_ = std::clamp(vals[7] * mmToSceneScale, 1e-4, 5e5);
    }
    hasPrev_ = false;
    recomputePose();
    return true;
}

void ViewportCamera::recomputePose() {
    perspective_.mmToSceneScale = 0.0;
    hasOrthoMm_ = false;

    switch (viewKind_) {
    case ViewKind::Top:
        forward_ = {0.0, -1.0,  0.0};
        right_   = {1.0,  0.0,  0.0};
        up_      = {0.0,  0.0,  1.0};
        break;
    case ViewKind::Front:
        forward_ = {1.0,  0.0,  0.0};
        right_   = {0.0,  0.0,  1.0};
        up_      = {0.0,  1.0,  0.0};
        break;
    case ViewKind::Right:
        forward_ = {0.0,  0.0, -1.0};
        right_   = {1.0,  0.0,  0.0};
        up_      = {0.0,  1.0,  0.0};
        break;
    case ViewKind::Perspective:
    default: {
        computePerspBasisFloat64(yaw_, pitch_, roll_, right_, up_, forward_);
        positionWorld_ = target_ - forward_ * distance_;
        break;
    }
    }

    if (isOrtho()) {
        // Back off ortho camera well behind target so geometry on both sides of target maps cleanly to z_ndc in (0, 1)
        const f64 backOff = std::max(orthoHalfHeight_ * 12.0, 1000.0);
        positionWorld_ = target_ - forward_ * backOff;
        nearPlane_     = 0.1f;
        farPlane_      = static_cast<f32>(backOff * 4.0);
    } else {
        // Scale near plane smoothly with orbit distance so sub-mm CAD detail AND huge scenes both shine (Reverse-Z infinite far!)
        nearPlane_ = static_cast<f32>(std::clamp(distance_ * 0.002, 1e-5, 0.5));
        farPlane_  = 1e7f;
    }
}

void ViewportCamera::updateMatrices(f32 aspect, Vec3d gpuOrigin) {
    lastAspect_ = std::max(aspect, 1e-4f);
    if (hasPrev_) {
        prevViewCameraRel_         = viewCameraRel_;
        prevProjReverseZ_          = projReverseZ_;
        prevViewProjCameraRel_     = viewProjCameraRel_;
        // Always express previous camera offset in the CURRENT floating-origin sector (P1-13)!
        prevCameraOffsetGpuOrigin_ = (prevPositionWorld_ - gpuOrigin).toFloat();
    }

    cameraOffsetGpuOrigin_ = (positionWorld_ - gpuOrigin).toFloat();
    viewCameraRel_         = Mat4f::lookBasis(right(), up(), forward());
    if (isOrtho()) {
        const f32 halfH = static_cast<f32>(orthoHalfHeight_);
        const f32 halfW = halfH * lastAspect_;
        projReverseZ_ = Mat4f::orthoReverseZ(halfW, halfH, nearPlane_, farPlane_);
    } else {
        projReverseZ_ = Mat4f::perspectiveReverseZInfinite(static_cast<f32>(fovYRad_), lastAspect_, nearPlane_);
    }
    viewProjCameraRel_    = Mat4f::mul(projReverseZ_, viewCameraRel_);
    invViewProjCameraRel_ = Mat4f::inverse(viewProjCameraRel_);

    if (!hasPrev_) {
        prevViewCameraRel_         = viewCameraRel_;
        prevProjReverseZ_          = projReverseZ_;
        prevViewProjCameraRel_     = viewProjCameraRel_;
        prevCameraOffsetGpuOrigin_ = cameraOffsetGpuOrigin_;
        hasPrev_ = true;
    }
    prevPositionWorld_ = positionWorld_;

    extractFrustumPlanes();
}

void ViewportCamera::extractFrustumPlanes() {
    // Gribb-Hartmann extraction for column-major VP with DX12 Reverse-Z clip z in [0, w]:
    const f32* m = viewProjCameraRel_.m;
    auto row = [&](int r) -> Vec4f { return {m[r], m[4 + r], m[8 + r], m[12 + r]}; };
    const Vec4f r0 = row(0);
    const Vec4f r1 = row(1);
    const Vec4f r2 = row(2);
    const Vec4f r3 = row(3);

    auto normPlane = [](Vec4f p) -> Vec4f {
        const f32 len = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
        if (len > 1e-20f) {
            const f32 inv = 1.0f / len;
            return {p.x * inv, p.y * inv, p.z * inv, p.w * inv};
        }
        return {0.0f, 0.0f, 0.0f, 1.0f};
    };

    // Left:   w + x >= 0
    frustumPlanes_[0] = normPlane({r3.x + r0.x, r3.y + r0.y, r3.z + r0.z, r3.w + r0.w});
    // Right:  w - x >= 0
    frustumPlanes_[1] = normPlane({r3.x - r0.x, r3.y - r0.y, r3.z - r0.z, r3.w - r0.w});
    // Bottom: w + y >= 0
    frustumPlanes_[2] = normPlane({r3.x + r1.x, r3.y + r1.y, r3.z + r1.z, r3.w + r1.w});
    // Top:    w - y >= 0
    frustumPlanes_[3] = normPlane({r3.x - r1.x, r3.y - r1.y, r3.z - r1.z, r3.w - r1.w});
    // Near (Reverse-Z: z <= w -> w - z >= 0)
    frustumPlanes_[4] = normPlane({r3.x - r2.x, r3.y - r2.y, r3.z - r2.z, r3.w - r2.w});
    // Far (Reverse-Z: z >= 0 -> r2 >= 0)
    frustumPlanes_[5] = normPlane({r2.x, r2.y, r2.z, r2.w});
}

void ViewportCamera::screenToWorldRay(f32 px, f32 py, u32 viewW, u32 viewH, Vec3d& outOriginWorld, Vec3d& outDirWorld) const {
    const f64 w = std::max(static_cast<f64>(viewW), 1.0);
    const f64 h = std::max(static_cast<f64>(viewH), 1.0);
    const f64 ndcX = (static_cast<f64>(px) / w) * 2.0 - 1.0;
    const f64 ndcY = 1.0 - (static_cast<f64>(py) / h) * 2.0;
    const f64 aspect = w / h;

    const Vec3d r = right_;
    const Vec3d u = up_;
    const Vec3d f = forward_;

    if (isOrtho()) {
        const f64 halfH = orthoHalfHeight_;
        const f64 halfW = halfH * aspect;
        outOriginWorld = positionWorld_ + r * (ndcX * halfW) + u * (ndcY * halfH);
        outDirWorld    = f;
        return;
    }

    const f64 tanHalfY = std::tan(static_cast<f64>(fovYRad_) * 0.5);
    outOriginWorld = positionWorld_;
    outDirWorld    = normalize(f + r * (ndcX * aspect * tanHalfY) + u * (ndcY * tanHalfY));
}

bool ViewportCamera::projectWorldToScreen(Vec3d worldPos, u32 viewW, u32 viewH, Vec2f& outPx, f32* outViewDepth, bool clipOrthoDepth) const {
    Vec3d r{}, u{}, f{};
    basisFloat64(r, u, f);
    const Vec3d rel = worldPos - positionWorld_;

    const f64 vx = dot(rel, r);
    const f64 vy = dot(rel, u);
    const f64 vz = dot(rel, f); // Positive depth in front of camera
    if (outViewDepth) *outViewDepth = static_cast<f32>(vz);

    const f64 w = std::max(static_cast<f64>(viewW), 1.0);
    const f64 h = std::max(static_cast<f64>(viewH), 1.0);
    const f64 aspect = w / h;

    if (isOrtho()) {
        if (clipOrthoDepth && (vz < 0.0 || vz > static_cast<f64>(farPlane_))) return false;
        const f64 halfH = std::max(orthoHalfHeight_, 1e-6);
        const f64 halfW = halfH * aspect;
        const f64 ndcX = vx / halfW;
        const f64 ndcY = vy / halfH;
        outPx = {
            static_cast<f32>((ndcX * 0.5 + 0.5) * w),
            static_cast<f32>((0.5 - ndcY * 0.5) * h)
        };
        return true;
    }

    if (vz <= 1e-5) return false;
    const f64 tanHalfY = std::tan(fovYRad_ * 0.5);
    const f64 ndcX = vx / (vz * tanHalfY * aspect);
    const f64 ndcY = vy / (vz * tanHalfY);
    outPx = {
        static_cast<f32>((ndcX * 0.5 + 0.5) * w),
        static_cast<f32>((0.5 - ndcY * 0.5) * h)
    };
    return true;
}

ProjectedPoint ViewportCamera::projectWorldMmToScreen(const f64* world12, Vec3d pointMm, u32 viewW, u32 viewH, bool clipOrthoDepth) const {
    Vec3d r{}, u{}, f{};
    basisFloat64(r, u, f);
    const f64 w = static_cast<f64>(std::max(viewW, 1u));
    const f64 h = static_cast<f64>(std::max(viewH, 1u));
    const f64 param = isOrtho() ? orthoHalfHeightMm() : std::tan(fovYRad_ * 0.5);
    return projectPointMm(world12, pointMm, isOrtho(), projectionOriginMm(), r, u, f, param,
                          0.0, 0.0, w, h, clipOrthoDepth, static_cast<f64>(farPlane_) * 1000.0);
}

f64 ViewportCamera::worldPerPixelAt(Vec3d worldPos, u32 viewH) const {
    const f64 h = std::max(static_cast<f64>(viewH), 1.0);
    if (isOrtho()) {
        return (2.0 * orthoHalfHeight_) / h;
    }
    const Vec3d rel = worldPos - positionWorld_;
    const Vec3d f = forward_;
    const f64 depth = std::max(dot(rel, f), static_cast<f64>(nearPlane_));
    return (2.0 * depth * std::tan(static_cast<f64>(fovYRad_) * 0.5)) / h;
}

} // namespace frame
