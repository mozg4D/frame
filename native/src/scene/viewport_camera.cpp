#include "scene/viewport_camera.hpp"

#include <algorithm>
#include <cmath>

namespace frame {

ViewportCamera::ViewportCamera(ViewKind kind) : viewKind_(kind) {
    recomputePose();
}

void ViewportCamera::setViewKind(ViewKind kind) {
    if (viewKind_ == kind) return;
    const bool wasOrtho = isOrtho();
    viewKind_ = kind;
    if (!wasOrtho && isOrtho()) {
        // Sync orthographic scale smoothly to current perspective view span at target
        orthoHalfHeight_ = std::clamp(distance_ * std::tan(static_cast<f64>(fovYRad_) * 0.5), 0.05, 5e5);
    } else if (wasOrtho && !isOrtho()) {
        distance_ = std::clamp(orthoHalfHeight_ / std::tan(static_cast<f64>(fovYRad_) * 0.5), 0.05, 1e6);
    }
    hasPrev_ = false;
    recomputePose();
}

void ViewportCamera::setTargetAndAngles(Vec3d target, f64 yawRad, f64 pitchRad, f64 distance) {
    target_          = target;
    yaw_             = yawRad;
    pitch_           = std::clamp(pitchRad, -1.55, 1.55);
    distance_        = std::max(distance, 0.05);
    orthoHalfHeight_ = std::clamp(distance_ * std::tan(static_cast<f64>(fovYRad_) * 0.5), 0.05, 5e5);
    rememberedDepth_ = distance_;
    recomputePose();
}

void ViewportCamera::setOrthoCenterAndHalfHeight(Vec3d target, f64 halfHeight) {
    target_          = target;
    orthoHalfHeight_ = std::clamp(halfHeight, 0.005, 5e5);
    distance_        = std::clamp(orthoHalfHeight_ / std::tan(static_cast<f64>(fovYRad_) * 0.5), 0.05, 1e6);
    rememberedDepth_ = distance_;
    recomputePose();
}

void ViewportCamera::orbit(f64 deltaYawRad, f64 deltaPitchRad) {
    if (isOrtho()) return; // Orthographic views keep fixed canonical axes
    yaw_ -= deltaYawRad;
    pitch_ = std::clamp(pitch_ + deltaPitchRad, -1.55, 1.55);
    recomputePose();
}

void ViewportCamera::pan(f64 deltaRightPx, f64 deltaUpPx, f32 viewportHeightPx, f64 overrideDepth) {
    const f64 h = std::max(static_cast<f64>(viewportHeightPx), 1.0);
    f64 worldPerPx = 0.0;
    if (isOrtho()) {
        worldPerPx = (2.0 * orthoHalfHeight_) / h;
    } else {
        const f64 depth = (overrideDepth > 1e-4) ? overrideDepth : distance_;
        worldPerPx = (2.0 * depth * std::tan(static_cast<f64>(fovYRad_) * 0.5)) / h;
    }
    const Vec3d r{right_.x, right_.y, right_.z};
    const Vec3d u{up_.x, up_.y, up_.z};
    target_ = target_ - r * (deltaRightPx * worldPerPx) + u * (deltaUpPx * worldPerPx);
    recomputePose();
}

void ViewportCamera::zoom(f64 wheelSteps) {
    const f64 factor = std::pow(0.87, wheelSteps);
    if (isOrtho()) {
        orthoHalfHeight_ = std::clamp(orthoHalfHeight_ * factor, 0.002, 5e5);
        distance_ = std::clamp(orthoHalfHeight_ / std::tan(static_cast<f64>(fovYRad_) * 0.5), 0.02, 1e6);
    } else {
        distance_ = std::clamp(distance_ * factor, 0.02, 1e6);
        orthoHalfHeight_ = std::clamp(distance_ * std::tan(static_cast<f64>(fovYRad_) * 0.5), 0.002, 5e5);
    }
    recomputePose();
}

void ViewportCamera::zoomAtCursor(f64 wheelSteps,
                                  f32 px,
                                  f32 py,
                                  u32 viewW,
                                  u32 viewH,
                                  const Vec3d* anchorWorld) {
    if (viewW == 0 || viewH == 0) {
        zoom(wheelSteps);
        return;
    }
    const f64 factor = std::pow(0.87, wheelSteps);
    const f64 w = static_cast<f64>(viewW);
    const f64 h = static_cast<f64>(viewH);
    const f64 ndcX = (static_cast<f64>(px) / w) * 2.0 - 1.0;
    const f64 ndcY = 1.0 - (static_cast<f64>(py) / h) * 2.0;
    const f64 aspect = w / h;

    const Vec3d r{right_.x, right_.y, right_.z};
    const Vec3d u{up_.x, up_.y, up_.z};
    const Vec3d f{forward_.x, forward_.y, forward_.z};

    if (isOrtho()) {
        const f64 oldHalfH = orthoHalfHeight_;
        const f64 newHalfH = std::clamp(oldHalfH * factor, 0.002, 5e5);
        const f64 dHalfH   = oldHalfH - newHalfH;
        // Keep the world point directly under the cursor stationary on screen!
        target_ = target_ + r * (ndcX * aspect * dHalfH) + u * (ndcY * dHalfH);
        orthoHalfHeight_ = newHalfH;
        distance_ = std::clamp(orthoHalfHeight_ / std::tan(static_cast<f64>(fovYRad_) * 0.5), 0.02, 1e6);
        recomputePose();
        return;
    }

    // Perspective cursor-anchored zoom:
    // Prefer exact visible mesh hit -> else camera-normal plane at remembered depth -> else XZ ground plane.
    Vec3d rayO{}, rayD{};
    screenToWorldRay(px, py, viewW, viewH, rayO, rayD);

    Vec3d anchor{};
    bool hasAnchor = false;
    if (anchorWorld) {
        anchor = *anchorWorld;
        const f64 d = dot(anchor - positionWorld_, f);
        if (d > 1e-4 && std::isfinite(d)) {
            rememberedDepth_ = d;
            hasAnchor = true;
        }
    }
    if (!hasAnchor) {
        const f64 fallbackDepth = (rememberedDepth_ > 1e-3 && rememberedDepth_ < 1e6) ? rememberedDepth_ : distance_;
        const f64 cosRay = std::max(dot(rayD, f), 0.1);
        anchor = rayO + rayD * (fallbackDepth / cosRay);
        // If looking down toward the XZ ground plane and anchor is far below/above, check XZ plane as initial guide
        if (std::abs(rayD.y) > 1e-4 && rememberedDepth_ == distance_) {
            const f64 tGnd = -rayO.y / rayD.y;
            if (tGnd > 0.05 && tGnd < distance_ * 6.0) {
                const Vec3d gHit = rayO + rayD * tGnd;
                if (std::abs(gHit.x) <= 1000.0 && std::abs(gHit.z) <= 1000.0) {
                    anchor = gHit;
                }
            }
        }
    }

    const f64 oldDist = distance_;
    const f64 newDist = std::clamp(oldDist * factor, 0.02, 1e6);
    const f64 scale   = newDist / std::max(oldDist, 1e-6);

    // Move both eye and target radially about `anchor` so the pixel under the cursor stays locked!
    const Vec3d newPos    = anchor + (positionWorld_ - anchor) * scale;
    const Vec3d newTarget = newPos + f * newDist;
    target_          = newTarget;
    distance_        = newDist;
    orthoHalfHeight_ = std::clamp(distance_ * std::tan(static_cast<f64>(fovYRad_) * 0.5), 0.002, 5e5);
    rememberedDepth_ = std::clamp(dot(anchor - newPos, f), 0.02, 1e6);
    recomputePose();
}

void ViewportCamera::frameBounds(Vec3d center, f64 radius) {
    target_ = center;
    const f64 r = std::max(radius, 0.25);
    distance_ = std::max(r / std::sin(static_cast<f64>(fovYRad_) * 0.45), 0.5);
    orthoHalfHeight_ = std::max(r * 1.35, 0.25);
    rememberedDepth_ = distance_;
    recomputePose();
}

void ViewportCamera::setRememberedSurfaceDepth(f64 d) {
    if (std::isfinite(d) && d > 1e-3 && d < 1e6) {
        rememberedDepth_ = d;
    }
}

void ViewportCamera::resetSurfaceMemory() {
    rememberedDepth_ = distance_;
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
        rememberedDepth_
    };
}

void ViewportCamera::restorePose(const CameraPoseSnapshot& snap) {
    viewKind_        = snap.kind;
    target_          = snap.target;
    yaw_             = snap.yaw;
    pitch_           = snap.pitch;
    roll_            = snap.roll;
    distance_        = std::max(snap.distance, 0.02);
    orthoHalfHeight_ = std::max(snap.orthoHalfHeight, 0.002);
    rememberedDepth_ = std::max(snap.rememberedDepth, 0.02);
    recomputePose();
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
    // [0] yaw (web Z-reflected -> -yaw_), [1] pitch, [2] zoom (>0), [3] panX, [4] panY,
    // [5..7] orbitPivot_mm, [8..10] eyeWorld_mm, [11] orbitDepth_mm (>0),
    // [12..14] Top (panX, panY, halfH_mm), [15..17] Front, [18..20] Right,
    // [21] activeView (0..3), [22] single (0/1), [23..26] viewShadings[0..3] (0..8)
    const f64 distMm  = std::max(distance_ * sceneToMmScale, 1e-3);
    const f64 orthoMm = std::max(orthoHalfHeight_ * sceneToMmScale, 1e-3);
    const u8  s0      = std::min<u8>(webShading0, 8u);
    return {
        -yaw_,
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
        target_.x * sceneToMmScale, -target_.z * sceneToMmScale, orthoMm,
        target_.z * sceneToMmScale,  target_.y * sceneToMmScale, orthoMm,
        target_.x * sceneToMmScale,  target_.y * sceneToMmScale, orthoMm,
        static_cast<f64>(std::min<u8>(activeView, 3u)),
        singleView ? 1.0 : 0.0,
        static_cast<f64>(s0),
        3.0, // isoparms
        3.0, // isoparms
        3.0  // isoparms
    };
}

bool ViewportCamera::fromHashCameraArray(std::span<const f64> vals,
                                         f64 mmToSceneScale,
                                         u8* outWebShading0,
                                         u8* outActiveView,
                                         bool* outSingleView) {
    if (vals.size() < 6) return false;
    for (f64 v : vals) {
        if (!std::isfinite(v)) return false;
    }

    // Canonical web index.html format: 12, 23, or 27 Float64s!
    if (vals.size() == 12 || vals.size() == 23 || vals.size() == 27) {
        const Vec3d pivot{vals[5] * mmToSceneScale, vals[6] * mmToSceneScale, vals[7] * mmToSceneScale};
        const Vec3d eye{vals[8] * mmToSceneScale, vals[9] * mmToSceneScale, vals[10] * mmToSceneScale};
        const Vec3d off = eye - pivot;
        const f64 dist  = length(off);
        if (dist > 1e-6) {
            const f64 pitch = std::asin(std::clamp(off.y / dist, -1.0, 1.0));
            const f64 yaw   = std::atan2(off.x, off.z);
            setTargetAndAngles(pivot, yaw, pitch, dist);
        } else {
            const f64 fallbackDist = std::max(vals[11] * mmToSceneScale, 0.05);
            setTargetAndAngles(pivot, -vals[0], vals[1], fallbackDist);
        }
        if (vals.size() >= 23) {
            if (vals[14] > 1e-6) orthoHalfHeight_ = std::clamp(vals[14] * mmToSceneScale, 0.002, 5e5);
            if (outActiveView) *outActiveView = static_cast<u8>(std::clamp<i64>(std::llround(vals[21]), 0, 3));
            if (outSingleView) *outSingleView = (vals[22] > 0.5);
        }
        if (vals.size() == 27 && outWebShading0) {
            *outWebShading0 = static_cast<u8>(std::clamp<i64>(std::llround(vals[23]), 0, 8));
        }
        hasPrev_ = false;
        recomputePose();
        return true;
    }

    // Legacy native 6/8-Float64 format
    const Vec3d tgt{vals[0] * mmToSceneScale, vals[1] * mmToSceneScale, vals[2] * mmToSceneScale};
    const f64 dist = std::max(vals[5] * mmToSceneScale, 0.05);
    setTargetAndAngles(tgt, vals[3], vals[4], dist);
    if (vals.size() >= 7 && vals[6] > 0.05 && vals[6] < 2.8) {
        fovYRad_ = static_cast<f32>(vals[6]);
    }
    if (vals.size() >= 8 && vals[7] > 1e-4) {
        orthoHalfHeight_ = std::clamp(vals[7] * mmToSceneScale, 0.002, 5e5);
    }
    hasPrev_ = false;
    recomputePose();
    return true;
}

void ViewportCamera::recomputePose() {
    Vec3d fwdD{}, rightD{}, upD{};

    switch (viewKind_) {
    case ViewKind::Top:
        fwdD   = {0.0, -1.0,  0.0};
        rightD = {1.0,  0.0,  0.0};
        upD    = {0.0,  0.0, -1.0};
        break;
    case ViewKind::Front:
        fwdD   = {1.0,  0.0,  0.0};
        rightD = {0.0,  0.0,  1.0};
        upD    = {0.0,  1.0,  0.0};
        break;
    case ViewKind::Right:
        fwdD   = {0.0,  0.0, -1.0};
        rightD = {1.0,  0.0,  0.0};
        upD    = {0.0,  1.0,  0.0};
        break;
    case ViewKind::Perspective:
    default: {
        const f64 cp = std::cos(pitch_);
        const f64 sp = std::sin(pitch_);
        const f64 cy = std::cos(yaw_);
        const f64 sy = std::sin(yaw_);
        const Vec3d offset{cp * sy * distance_, sp * distance_, cp * cy * distance_};
        positionWorld_ = target_ + offset;
        fwdD   = normalize(target_ - positionWorld_);
        rightD = normalize(cross(fwdD, Vec3d{0.0, 1.0, 0.0}));
        upD    = cross(rightD, fwdD);
        if (std::abs(roll_) > 1e-9) {
            const f64 cr = std::cos(roll_);
            const f64 sr = std::sin(roll_);
            const Vec3d r2 = rightD * cr + upD * sr;
            const Vec3d u2 = upD * cr - rightD * sr;
            rightD = r2;
            upD    = u2;
        }
        break;
    }
    }

    if (isOrtho()) {
        // Back off ortho camera well behind target so geometry on both sides of target maps cleanly to z_ndc in (0, 1)
        const f64 backOff = std::max(orthoHalfHeight_ * 12.0, 1000.0);
        positionWorld_ = target_ - fwdD * backOff;
        nearPlane_     = 0.1f;
        farPlane_      = static_cast<f32>(backOff * 4.0);
    } else {
        // Scale near plane smoothly with orbit distance so close CAD detail AND huge scenes both shine
        nearPlane_ = static_cast<f32>(std::clamp(distance_ * 0.001, 0.005, 0.5));
        farPlane_  = 1e7f;
    }

    forward_ = fwdD.toFloat();
    right_   = rightD.toFloat();
    up_      = upD.toFloat();
}

void ViewportCamera::updateMatrices(f32 aspect, Vec3d gpuOrigin) {
    lastAspect_ = std::max(aspect, 1e-4f);
    if (hasPrev_) {
        prevViewCameraRel_         = viewCameraRel_;
        prevViewProjCameraRel_     = viewProjCameraRel_;
        prevCameraOffsetGpuOrigin_ = cameraOffsetGpuOrigin_;
    }

    cameraOffsetGpuOrigin_ = (positionWorld_ - gpuOrigin).toFloat();
    viewCameraRel_         = Mat4f::lookBasis(right_, up_, forward_);
    if (isOrtho()) {
        const f32 halfH = static_cast<f32>(orthoHalfHeight_);
        const f32 halfW = halfH * lastAspect_;
        projReverseZ_ = Mat4f::orthoReverseZ(halfW, halfH, nearPlane_, farPlane_);
    } else {
        projReverseZ_ = Mat4f::perspectiveReverseZInfinite(fovYRad_, lastAspect_, nearPlane_);
    }
    viewProjCameraRel_    = Mat4f::mul(projReverseZ_, viewCameraRel_);
    invViewProjCameraRel_ = Mat4f::inverse(viewProjCameraRel_);

    if (!hasPrev_) {
        prevViewCameraRel_         = viewCameraRel_;
        prevViewProjCameraRel_     = viewProjCameraRel_;
        prevCameraOffsetGpuOrigin_ = cameraOffsetGpuOrigin_;
        hasPrev_ = true;
    }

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
        return {0.0f, 1.0f, 0.0f, 1e9f};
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

    const Vec3d r{right_.x, right_.y, right_.z};
    const Vec3d u{up_.x, up_.y, up_.z};
    const Vec3d f{forward_.x, forward_.y, forward_.z};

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

bool ViewportCamera::projectWorldToScreen(Vec3d worldPos, u32 viewW, u32 viewH, Vec2f& outPx, f32* outViewDepth) const {
    const Vec3d rel = worldPos - positionWorld_;
    const Vec3d r{right_.x, right_.y, right_.z};
    const Vec3d u{up_.x, up_.y, up_.z};
    const Vec3d f{forward_.x, forward_.y, forward_.z};

    const f64 vx = dot(rel, r);
    const f64 vy = dot(rel, u);
    const f64 vz = dot(rel, f); // Positive depth in front of camera
    if (outViewDepth) *outViewDepth = static_cast<f32>(vz);

    const f64 w = std::max(static_cast<f64>(viewW), 1.0);
    const f64 h = std::max(static_cast<f64>(viewH), 1.0);
    const f64 aspect = w / h;

    if (isOrtho()) {
        if (vz < 0.0 || vz > static_cast<f64>(farPlane_)) return false;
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
    const f64 tanHalfY = std::tan(static_cast<f64>(fovYRad_) * 0.5);
    const f64 ndcX = vx / (vz * tanHalfY * aspect);
    const f64 ndcY = vy / (vz * tanHalfY);
    outPx = {
        static_cast<f32>((ndcX * 0.5 + 0.5) * w),
        static_cast<f32>((0.5 - ndcY * 0.5) * h)
    };
    return true;
}

f64 ViewportCamera::worldPerPixelAt(Vec3d worldPos, u32 viewH) const {
    const f64 h = std::max(static_cast<f64>(viewH), 1.0);
    if (isOrtho()) {
        return (2.0 * orthoHalfHeight_) / h;
    }
    const Vec3d rel = worldPos - positionWorld_;
    const Vec3d f{forward_.x, forward_.y, forward_.z};
    const f64 depth = std::max(dot(rel, f), static_cast<f64>(nearPlane_));
    return (2.0 * depth * std::tan(static_cast<f64>(fovYRad_) * 0.5)) / h;
}

} // namespace frame
