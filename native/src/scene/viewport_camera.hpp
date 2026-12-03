#pragma once

#include "core/math.hpp"
#include "core/types.hpp"

#include <array>

namespace frame {

// Orbit / Pan / Zoom Float64 Viewport Camera with Infinite Reverse-Z and Camera-Relative matrices.
class ViewportCamera {
public:
    ViewportCamera();

    void setTargetAndAngles(Vec3d target, f64 yawRad, f64 pitchRad, f64 distance);
    void orbit(f64 deltaYawRad, f64 deltaPitchRad);
    void pan(f64 deltaRightPx, f64 deltaUpPx, f32 viewportHeightPx);
    void zoom(f64 wheelSteps);
    void frameBounds(Vec3d center, f64 radius);

    void updateMatrices(f32 aspect, Vec3d gpuOrigin);

    Vec3d positionWorld() const { return positionWorld_; }
    Vec3d targetWorld() const { return target_; }
    f64   distance() const { return distance_; }
    f32   nearPlane() const { return nearPlane_; }
    f32   fovYRad() const { return fovYRad_; }

    Vec3f right() const { return right_; }
    Vec3f up() const { return up_; }
    Vec3f forward() const { return forward_; }

    const Mat4f& viewCameraRel() const { return viewCameraRel_; }
    const Mat4f& prevViewCameraRel() const { return prevViewCameraRel_; }
    const Mat4f& projReverseZ() const { return projReverseZ_; }
    const Mat4f& viewProjCameraRel() const { return viewProjCameraRel_; }
    const Mat4f& invViewProjCameraRel() const { return invViewProjCameraRel_; }
    const Mat4f& prevViewProjCameraRel() const { return prevViewProjCameraRel_; }

    // Camera offset from SceneStore::gpuOrigin() in Float32 (exact to <0.015mm within rebase sector)
    Vec3f cameraOffsetFromGpuOrigin() const { return cameraOffsetGpuOrigin_; }
    Vec3f prevCameraOffsetFromGpuOrigin() const { return prevCameraOffsetGpuOrigin_; }

    // 6 inward-pointing normalized frustum planes (Left, Right, Bottom, Top, Near, Far-infinity-safe)
    // in Camera-Relative space (camera at origin!).
    const std::array<Vec4f, 6>& frustumPlanesCameraRel() const { return frustumPlanes_; }

    // Exact Float64 screen-pixel -> world ray & world point -> physical pixel projection (for Gizmo & Click-Stacking!)
    void screenToWorldRay(f32 px, f32 py, u32 viewW, u32 viewH, Vec3d& outOriginWorld, Vec3d& outDirWorld) const;
    bool projectWorldToScreen(Vec3d worldPos, u32 viewW, u32 viewH, Vec2f& outPx, f32* outViewDepth = nullptr) const;
    f64  worldPerPixelAt(Vec3d worldPos, u32 viewH) const;

private:
    void recomputePose();
    void extractFrustumPlanes();

    Vec3d target_{0.0, 0.0, 0.0};
    Vec3d positionWorld_{0.0, 40.0, 90.0};
    f64   yaw_      = 0.65;
    f64   pitch_    = 0.42;
    f64   distance_ = 95.0;

    f32 fovYRad_   = 45.0f * (kPiF / 180.0f);
    f32 nearPlane_ = 0.05f;

    Vec3f right_{1, 0, 0};
    Vec3f up_{0, 1, 0};
    Vec3f forward_{0, 0, -1};

    Mat4f viewCameraRel_{};
    Mat4f prevViewCameraRel_{};
    Mat4f projReverseZ_{};
    Mat4f viewProjCameraRel_{};
    Mat4f invViewProjCameraRel_{};
    Mat4f prevViewProjCameraRel_{};

    Vec3f cameraOffsetGpuOrigin_{};
    Vec3f prevCameraOffsetGpuOrigin_{};
    bool  hasPrev_ = false;

    std::array<Vec4f, 6> frustumPlanes_{};
};

} // namespace frame
