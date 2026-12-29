#pragma once

#include "core/math.hpp"
#include "core/pure_math.hpp"
#include "core/types.hpp"
#include "core/slot_map.hpp"

#include <array>
#include <span>

namespace frame {

class SceneStore;

// Canonical Frame viewport projections (all right-handed with det = +1 matching DX12 CCW winding)
// Matches Frame AGENTS.md / index.html: Top looks -Y (+X right), Right looks -Z (+X right, +Y up), Front looks +X (+Z right, +Y up)!
enum class ViewKind : u8 {
    Perspective = 0,
    Top         = 1, // Looking -Y (+X right, -Z up) -> XZ grid
    Front       = 2, // Looking +X (+Z right, +Y up) -> YZ grid
    Right       = 3, // Looking -Z (+X right, +Y up) -> XY grid
};

inline const char* viewKindLabel(ViewKind k) {
    switch (k) {
    case ViewKind::Perspective: return "Persp";
    case ViewKind::Top:         return "Top";
    case ViewKind::Front:       return "Front";
    case ViewKind::Right:       return "Right";
    }
    return "Persp";
}

// PWA perspective for the empty 100 mm box in HASH world millimetres.
// Store the eye once so trigonometric rounding cannot change saved bits.
inline constexpr std::array<f64, 12> kEmptyPerspective{
    -kPiD / 4.0, kPiD / 6.0, 0.4, 0.0, -34.64101615137755, -259.8076211353316, 0.0, 155.88457268119896,
    441.18477472195775, 400.22586011784745, -441.1847747219578, 987.2689603142601
};

inline bool validCameraRecord(std::span<const f64> v) {
    if (v.size() != 12 && v.size() != 23 && v.size() != 27) return false;
    for (const f64 n : v) if (!std::isfinite(n)) return false;
    if (v[2] <= 0 || v[11] <= 0) return false;
    const auto index = [](f64 n, f64 max) { return n >= 0 && n <= max && n == std::trunc(n); };
    if (v.size() >= 23 && (v[14] <= 0 || v[17] <= 0 || v[20] <= 0 ||
                            !index(v[21], 3) || !index(v[22], 1))) return false;
    for (size_t i = 23; i < v.size(); ++i) if (!index(v[i], 8)) return false;
    return true;
}

// Preserve the independent pan, pivot, world eye and exact input doubles
// until navigation supplies a new pose. A zero scale means no authored pose.
struct AuthoredPerspective {
    std::array<f64, 12> values{};
    f64 mmToSceneScale = 0.0;
};

struct CameraPoseSnapshot {
    ViewKind kind            = ViewKind::Perspective;
    Vec3d    target{0.0, 0.0, 0.0};
    f64      yaw             = 0.65;
    f64      pitch           = 0.42;
    f64      roll            = 0.0;
    f64      distance        = 95.0;
    f64      orthoHalfHeight = 12.0;
    f64      rememberedDepth = 12.0;
    AuthoredPerspective perspective{};
};

struct OrbitDragAnchor {
    Vec3d pivotWorld{0.0, 0.0, 0.0};
    f64   startYaw   = 0.0;
    f64   startPitch = 0.0;
    f64   localX     = 0.0; // dot(startEye - pivot, startRight)
    f64   localY     = 0.0; // dot(startEye - pivot, startUp)
    f64   localZ     = 1.0; // dot(pivot - startEye, startForward) > 0
    bool  valid      = false;
};

// Orbit / Pan / Cursor-Anchored Zoom Float64 Viewport Camera supporting Perspective & 3 Orthographic projections
// with Reverse-Z depth and Camera-Relative Floating Origin matrices.
class ViewportCamera {
public:
    explicit ViewportCamera(ViewKind kind = ViewKind::Perspective);

    ViewKind viewKind() const { return viewKind_; }
    bool     isOrtho() const { return viewKind_ != ViewKind::Perspective; }
    void     setViewKind(ViewKind kind);
    void     resetEmptyPerspective();

    // Yaw/pitch remain continuous and unwrapped, including through either pole.
    void setTargetAndAngles(Vec3d target, f64 yawRad, f64 pitchRad, f64 distance);
    void setRollRad(f64 rollRad) { if (rollRad != roll_) { roll_ = rollRad; recomputePose(); } }
    f64  rollRad() const { return roll_; }
    void setOrthoCenterAndHalfHeight(Vec3d target, f64 halfHeight);
    void setOrthoCenterAndHalfHeightMm(Vec3d targetMm, f64 halfHeightMm);
    void setFovDeg(f64 deg) { if (validFovDeg(deg)) fovYRad_ = deg * (kPiD / 180.0); }
    static bool applyHashOrthoView(std::span<const f64> vals, u32 webViewIdx, ViewportCamera& dst);
    void orbit(f64 deltaYawRad, f64 deltaPitchRad);
    // First-person look-around: rotates view direction while keeping camera eye position fixed (Left+Right drag).
    void lookAround(f64 deltaYawRad, f64 deltaPitchRad);
    // Cursor-anchored orbit around an arbitrary 3D world pivot without snapping or jumping the camera!
    OrbitDragAnchor beginOrbitDrag(Vec3d pivotWorld, bool rememberSurface = false);
    void            updateOrbitDrag(const OrbitDragAnchor& anchor, f64 totalDeltaYawRad, f64 totalDeltaPitchRad);
    void pan(f64 deltaRightPx, f64 deltaUpPx, f32 viewportHeightPx, f64 overrideDepth = -1.0);
    void zoom(f64 wheelSteps);
    void zoomAtCursor(f64 wheelSteps,
                      f32 px,
                      f32 py,
                      u32 viewW,
                      u32 viewH,
                      const Vec3d* anchorWorld = nullptr,
                      bool rememberAnchorSurface = true);
    void frameBounds(Vec3d center, f64 radius);

    // Remembered surface point & depth for cursor-anchored orbit, pan & zoom on background misses
    // (Frame contract: prefer mesh/spline hit -> else camera-normal plane through remembered surface -> else finite XZ guide!)
    void  setRememberedSurfaceDepth(f64 d);
    void  rememberSurfacePoint(Vec3d worldPos);
    bool  hasRememberedSurface() const { return hasRememberedSurface_; }
    Vec3d rememberedSurfacePoint() const { return rememberedSurface_; }
    void  resetSurfaceMemory();
    Vec3d resolveSceneAnchor(const SceneStore& scene, f32 px, f32 py, u32 viewW, u32 viewH,
                             f32 uiScale, const Vec3d* meshHit, bool& fromSurface,
                             EntityId* curveOwner = nullptr) const;
    Vec3d resolveNavigationAnchor(f32 px,
                                  f32 py,
                                  u32 viewW,
                                  u32 viewH,
                                  const Vec3d* surfaceHitWorld,
                                  bool sceneHasGeometry = true,
                                  bool* outFromSurface = nullptr) const;

    CameraPoseSnapshot capturePose() const;
    void               restorePose(const CameraPoseSnapshot& snap);

    // HASH K::camera persistence:
    // - `toWebHashCameraArray` emits canonical index.html 27-Float64 layout (accepted by validNativeCamera).
    // - `toHashCameraArray` kept for legacy callers; `fromHashCameraArray` decodes BOTH web 12/23/27 and legacy 6/8!
    std::array<f64, 8>  toHashCameraArray(f64 sceneToMmScale = 1000.0) const;
    std::array<f64, 27> toWebHashCameraArray(f64 sceneToMmScale = 1000.0,
                                             u8 webShading0 = 4u,
                                             u8 activeView = 0u,
                                             bool singleView = true) const;
    bool                fromHashCameraArray(std::span<const f64> vals,
                                            f64 mmToSceneScale = 0.001,
                                            u8* outWebShading0 = nullptr,
                                            u8* outActiveView = nullptr,
                                            bool* outSingleView = nullptr,
                                            bool fileDefaults = true);

    void updateMatrices(f32 aspect, Vec3d gpuOrigin);

    Vec3d positionWorld() const { return positionWorld_; }
    Vec3d targetWorld() const { return target_; }
    Vec3d projectionOriginMm() const;
    f64   orthoHalfHeightMm() const { return hasOrthoMm_ ? orthoHalfHeightMm_ : orthoHalfHeight_ * 1000.0; }
    void basisFloat64(Vec3d& r, Vec3d& u, Vec3d& f) const { r = right_; u = up_; f = forward_; }
    f64   yawRad() const { return yaw_; }
    f64   pitchRad() const { return pitch_; }
    f64   distance() const { return distance_; }
    f64   orthoHalfHeight() const { return orthoHalfHeight_; }
    f32   nearPlane() const { return nearPlane_; }
    f32   farPlane() const { return farPlane_; }
    f32   fovYRad() const { return static_cast<f32>(fovYRad_); }
    f64   fovYRad64() const { return fovYRad_; }

    Vec3f right() const { return right_.toFloat(); }
    Vec3f up() const { return up_.toFloat(); }
    Vec3f forward() const { return forward_.toFloat(); }

    const Mat4f& viewCameraRel() const { return viewCameraRel_; }
    const Mat4f& prevViewCameraRel() const { return prevViewCameraRel_; }
    const Mat4f& projReverseZ() const { return projReverseZ_; }
    const Mat4f& prevProjReverseZ() const { return prevProjReverseZ_; }
    const Mat4f& viewProjCameraRel() const { return viewProjCameraRel_; }
    const Mat4f& invViewProjCameraRel() const { return invViewProjCameraRel_; }
    const Mat4f& prevViewProjCameraRel() const { return prevViewProjCameraRel_; }

    // Camera offset from SceneStore::gpuOrigin() in Float32 (exact to <0.015mm within rebase sector)
    Vec3f cameraOffsetFromGpuOrigin() const { return cameraOffsetGpuOrigin_; }
    Vec3f prevCameraOffsetFromGpuOrigin() const { return prevCameraOffsetGpuOrigin_; }

    // 6 inward-pointing normalized frustum planes (Left, Right, Bottom, Top, Near, Far)
    // in Camera-Relative space (camera at origin!).
    const std::array<Vec4f, 6>& frustumPlanesCameraRel() const { return frustumPlanes_; }

    // Exact Float64 screen-pixel -> world ray & world point -> physical pixel projection
    // (works identically for Perspective & Orthographic in Gizmo, Click-Stacking, Component Pick & DXR!)
    void screenToWorldRay(f32 px, f32 py, u32 viewW, u32 viewH, Vec3d& outOriginWorld, Vec3d& outDirWorld) const;
    bool projectWorldToScreen(Vec3d worldPos, u32 viewW, u32 viewH, Vec2f& outPx, f32* outViewDepth = nullptr, bool clipOrthoDepth = true) const;
    ProjectedPoint projectWorldMmToScreen(const f64* world12, Vec3d pointMm, u32 viewW, u32 viewH, bool clipOrthoDepth = false) const;
    f64  worldPerPixelAt(Vec3d worldPos, u32 viewH) const;

private:
    bool setScale(f64 distance, f64 halfHeight);
    bool setDistance(f64 value) { return setScale(value, value * std::tan(fovYRad_ * 0.5)); }
    bool setHalfHeight(f64 value) { return setScale(value / std::tan(fovYRad_ * 0.5), value); }
    void recomputePose();
    void extractFrustumPlanes();

    ViewKind viewKind_ = ViewKind::Perspective;

    Vec3d target_{0.0, 0.0, 0.0};
    Vec3d positionWorld_{0.0, 40.0, 90.0};
    AuthoredPerspective perspective_{};
    f64   yaw_             = 0.65;
    f64   pitch_           = 0.42;
    f64   roll_            = 0.0;
    f64   distance_        = 95.0;
    f64   orthoHalfHeight_ = 12.0;
    Vec3d orthoTargetMm_{0.0, 0.0, 0.0};
    f64   orthoHalfHeightMm_ = 12000.0;
    bool  hasOrthoMm_ = false;
    f64   rememberedDepth_ = 95.0;
    Vec3d rememberedSurface_{0.0, 0.0, 0.0};
    bool  hasRememberedSurface_ = false;

    f64 fovYRad_    = 45.0 * (kPiD / 180.0);
    f32 nearPlane_  = 0.05f;
    f32 farPlane_   = 10000.0f;
    f32 lastAspect_ = 16.0f / 9.0f;

    Vec3d right_{1, 0, 0};
    Vec3d up_{0, 1, 0};
    Vec3d forward_{0, 0, -1};

    Mat4f viewCameraRel_{};
    Mat4f prevViewCameraRel_{};
    Mat4f projReverseZ_{};
    Mat4f prevProjReverseZ_{};
    Mat4f viewProjCameraRel_{};
    Mat4f invViewProjCameraRel_{};
    Mat4f prevViewProjCameraRel_{};

    Vec3f cameraOffsetGpuOrigin_{};
    Vec3f prevCameraOffsetGpuOrigin_{};
    Vec3d prevPositionWorld_{0.0, 40.0, 90.0};
    bool  hasPrev_ = false;

    std::array<Vec4f, 6> frustumPlanes_{};
};

bool isConsumedGeneratorChildSpline(const SceneStore& scene, u32 slot, bool allowWhenGeneratorSelected);
enum class SplinePick { Navigation, Object, Ignore };
bool pickVisibleSplineWorldPoint(const SceneStore& scene,
                                 const ViewportCamera& cam,
                                 u32 viewW,
                                 u32 viewH,
                                 f32 lx,
                                 f32 ly,
                                 f32 uiScale,
                                 SplinePick purpose,
                                 Vec3d& outWorldPos,
                                 f32* outViewDepth = nullptr,
                                 EntityId* outEntity = nullptr);
} // namespace frame
