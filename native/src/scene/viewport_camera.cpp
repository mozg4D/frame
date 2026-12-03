#include "scene/viewport_camera.hpp"

#include <algorithm>
#include <cmath>

namespace frame {

ViewportCamera::ViewportCamera() {
    recomputePose();
}

void ViewportCamera::setTargetAndAngles(Vec3d target, f64 yawRad, f64 pitchRad, f64 distance) {
    target_ = target;
    yaw_ = yawRad;
    pitch_ = std::clamp(pitchRad, -1.55, 1.55);
    distance_ = std::max(distance, 0.05);
    recomputePose();
}

void ViewportCamera::orbit(f64 deltaYawRad, f64 deltaPitchRad) {
    yaw_ -= deltaYawRad;
    pitch_ = std::clamp(pitch_ + deltaPitchRad, -1.55, 1.55);
    recomputePose();
}

void ViewportCamera::pan(f64 deltaRightPx, f64 deltaUpPx, f32 viewportHeightPx) {
    const f64 h = std::max(static_cast<f64>(viewportHeightPx), 1.0);
    const f64 worldPerPx = (2.0 * distance_ * std::tan(static_cast<f64>(fovYRad_) * 0.5)) / h;
    const Vec3d r{right_.x, right_.y, right_.z};
    const Vec3d u{up_.x, up_.y, up_.z};
    target_ = target_ - r * (deltaRightPx * worldPerPx) + u * (deltaUpPx * worldPerPx);
    recomputePose();
}

void ViewportCamera::zoom(f64 wheelSteps) {
    const f64 factor = std::pow(0.87, wheelSteps);
    distance_ = std::clamp(distance_ * factor, 0.02, 1e6);
    recomputePose();
}

void ViewportCamera::frameBounds(Vec3d center, f64 radius) {
    target_ = center;
    distance_ = std::max(radius / std::sin(static_cast<f64>(fovYRad_) * 0.45), 0.5);
    recomputePose();
}

void ViewportCamera::recomputePose() {
    const f64 cp = std::cos(pitch_);
    const f64 sp = std::sin(pitch_);
    const f64 cy = std::cos(yaw_);
    const f64 sy = std::sin(yaw_);

    const Vec3d offset{cp * sy * distance_, sp * distance_, cp * cy * distance_};
    positionWorld_ = target_ + offset;

    const Vec3d fwdD = normalize(target_ - positionWorld_);
    const Vec3d worldUp{0.0, 1.0, 0.0};
    const Vec3d rightD = normalize(cross(fwdD, worldUp));
    const Vec3d upD    = cross(rightD, fwdD);

    forward_ = fwdD.toFloat();
    right_   = rightD.toFloat();
    up_      = upD.toFloat();

    // Scale near plane smoothly with orbit distance so close CAD detail AND huge scenes both shine
    nearPlane_ = static_cast<f32>(std::clamp(distance_ * 0.001, 0.005, 0.5));
}

void ViewportCamera::updateMatrices(f32 aspect, Vec3d gpuOrigin) {
    if (hasPrev_) {
        prevViewCameraRel_     = viewCameraRel_;
        prevViewProjCameraRel_ = viewProjCameraRel_;
        prevCameraOffsetGpuOrigin_ = cameraOffsetGpuOrigin_;
    }

    cameraOffsetGpuOrigin_ = (positionWorld_ - gpuOrigin).toFloat();
    viewCameraRel_ = Mat4f::lookBasis(right_, up_, forward_);
    projReverseZ_  = Mat4f::perspectiveReverseZInfinite(fovYRad_, aspect, nearPlane_);
    viewProjCameraRel_ = Mat4f::mul(projReverseZ_, viewCameraRel_);
    invViewProjCameraRel_ = Mat4f::inverse(viewProjCameraRel_);

    if (!hasPrev_) {
        prevViewCameraRel_     = viewCameraRel_;
        prevViewProjCameraRel_ = viewProjCameraRel_;
        prevCameraOffsetGpuOrigin_ = cameraOffsetGpuOrigin_;
        hasPrev_ = true;
    }

    extractFrustumPlanes();
}

void ViewportCamera::extractFrustumPlanes() {
    // Gribb-Hartmann extraction for column-major VP with DX12 Reverse-Z clip z in [0, w]:
    // Row r of VP = (m[r], m[4+r], m[8+r], m[12+r])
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
    // Far (Reverse-Z infinite: z >= 0 -> r2 >= 0; effectively checks behind-camera w > 0)
    frustumPlanes_[5] = normPlane({r2.x, r2.y, r2.z, r2.w});
}

void ViewportCamera::screenToWorldRay(f32 px, f32 py, u32 viewW, u32 viewH, Vec3d& outOriginWorld, Vec3d& outDirWorld) const {
    const f64 w = std::max(static_cast<f64>(viewW), 1.0);
    const f64 h = std::max(static_cast<f64>(viewH), 1.0);
    const f64 ndcX = (static_cast<f64>(px) / w) * 2.0 - 1.0;
    const f64 ndcY = 1.0 - (static_cast<f64>(py) / h) * 2.0;
    const f64 tanHalfY = std::tan(static_cast<f64>(fovYRad_) * 0.5);
    const f64 aspect   = w / h;

    const Vec3d r{right_.x, right_.y, right_.z};
    const Vec3d u{up_.x, up_.y, up_.z};
    const Vec3d f{forward_.x, forward_.y, forward_.z};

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
    if (vz <= 1e-5) return false;

    const f64 w = std::max(static_cast<f64>(viewW), 1.0);
    const f64 h = std::max(static_cast<f64>(viewH), 1.0);
    const f64 tanHalfY = std::tan(static_cast<f64>(fovYRad_) * 0.5);
    const f64 aspect   = w / h;

    const f64 ndcX = vx / (vz * tanHalfY * aspect);
    const f64 ndcY = vy / (vz * tanHalfY);
    outPx = {
        static_cast<f32>((ndcX * 0.5 + 0.5) * w),
        static_cast<f32>((0.5 - ndcY * 0.5) * h)
    };
    return true;
}

f64 ViewportCamera::worldPerPixelAt(Vec3d worldPos, u32 viewH) const {
    const Vec3d rel = worldPos - positionWorld_;
    const Vec3d f{forward_.x, forward_.y, forward_.z};
    const f64 depth = std::max(dot(rel, f), static_cast<f64>(nearPlane_));
    return (2.0 * depth * std::tan(static_cast<f64>(fovYRad_) * 0.5)) / std::max(static_cast<f64>(viewH), 1.0);
}

} // namespace frame
