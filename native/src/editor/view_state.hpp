#pragma once

#include "core/math.hpp"
#include "core/pure_math.hpp"
#include "core/types.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace frame::editor::view {

// Canonical HASH and view.set shading modes.
// Saved/SceneStore codes use kSavedToHash / kHashToSaved bijectively.
enum class ShadingHashCode : u8 {
    Solid          = 0,
    Wireframe      = 1,
    SolidWire      = 2,
    Isoparms       = 3,
    SolidIsoparms  = 4,
    Off            = 5,
    Render         = 6,
    RenderWire     = 7,
    RenderIsoparms = 8,
};

inline constexpr u8 kShadingCount = 9u;
// Maps saved/SceneStore code [0..8] -> HASH ordinal [0..8]
inline constexpr std::array<u8, kShadingCount> kSavedToHash{0u, 2u, 4u, 1u, 3u, 5u, 6u, 7u, 8u};
// Maps HASH ordinal [0..8] -> saved/SceneStore code [0..8]
inline constexpr auto kHashToSaved = [] {
    std::array<u8, kShadingCount> inverse{};
    for (u8 i = 0; i < kShadingCount; ++i) inverse[kSavedToHash[i]] = i;
    return inverse;
}();

constexpr u8 shadingSavedToHash(u8 saved) noexcept {
    return kSavedToHash[saved < kShadingCount ? saved : 2u];
}
constexpr u8 shadingHashToSaved(u8 hashOrd) noexcept {
    return kHashToSaved[hashOrd < kShadingCount ? hashOrd : 4u];
}
inline constexpr std::array<std::string_view, kShadingCount> kShadingTokens{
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

constexpr std::string_view shadingToken(ShadingHashCode code) noexcept {
    const u8 idx = static_cast<u8>(code);
    return kShadingTokens[idx < kShadingCount ? idx : 4u];
}
constexpr std::string_view shadingTokenFromSaved(u8 savedCode) noexcept {
    return kShadingTokens[shadingSavedToHash(savedCode)];
}
bool parseShadingMode(std::string_view raw,
                      ShadingHashCode& outHash, u8& outSaved) noexcept;

constexpr bool isRenderShading(ShadingHashCode code) noexcept {
    const u8 c = static_cast<u8>(code);
    return c >= static_cast<u8>(ShadingHashCode::Render) &&
           c <= static_cast<u8>(ShadingHashCode::RenderIsoparms);
}
constexpr bool isSurfaceShading(ShadingHashCode code) noexcept {
    switch (code) {
    case ShadingHashCode::Solid:
    case ShadingHashCode::SolidWire:
    case ShadingHashCode::SolidIsoparms:
    case ShadingHashCode::Render:
    case ShadingHashCode::RenderWire:
    case ShadingHashCode::RenderIsoparms:
        return true;
    default:
        return false;
    }
}
constexpr bool isSurfaceNoLines(ShadingHashCode code) noexcept {
    return code == ShadingHashCode::Solid || code == ShadingHashCode::Render;
}
constexpr bool hasLineShading(ShadingHashCode code) noexcept {
    switch (code) {
    case ShadingHashCode::Wireframe:
    case ShadingHashCode::SolidWire:
    case ShadingHashCode::Isoparms:
    case ShadingHashCode::SolidIsoparms:
    case ShadingHashCode::RenderWire:
    case ShadingHashCode::RenderIsoparms:
        return true;
    default:
        return false;
    }
}
constexpr ShadingHashCode toRenderShading(ShadingHashCode code) noexcept {
    switch (code) {
    case ShadingHashCode::Solid:         return ShadingHashCode::Render;
    case ShadingHashCode::SolidWire:     return ShadingHashCode::RenderWire;
    case ShadingHashCode::SolidIsoparms: return ShadingHashCode::RenderIsoparms;
    default:                             return code;
    }
}
constexpr ShadingHashCode toSolidShading(ShadingHashCode code) noexcept {
    switch (code) {
    case ShadingHashCode::Render:         return ShadingHashCode::Solid;
    case ShadingHashCode::RenderWire:     return ShadingHashCode::SolidWire;
    case ShadingHashCode::RenderIsoparms: return ShadingHashCode::SolidIsoparms;
    default:                              return code;
    }
}
inline constexpr std::array<u8, 4> kDefaultShading{4u, 3u, 3u, 3u};
inline constexpr auto kDefaultSavedShading = [] {
    auto modes = kDefaultShading;
    for (auto& mode : modes) mode = shadingHashToSaved(mode);
    return modes;
}();
u32 packShadingInfo(ShadingHashCode code) noexcept;

// Canonical web pane kind: 0=Persp, 1=Top, 2=Right, 3=Front.
// Reconciles scene::ViewKind where Front=2 and Right=3.
constexpr u8 sceneViewKindOrdToWebKind(u8 sceneKindOrd) noexcept {
    switch (sceneKindOrd & 3u) {
    case 0u: return 0u; // Perspective
    case 1u: return 1u; // Top
    case 2u: return 3u; // Front -> web index 3
    case 3u: return 2u; // Right -> web index 2
    default: return 0u;
    }
}

// The camera looks down local -Z. Screen parity also accounts for the
// perspective world reflection and the Top view's flipped Y axis.
struct CameraBasis {
    Vec3d right{1.0, 0.0, 0.0};
    Vec3d up{0.0, 1.0, 0.0};
    Vec3d forward{0.0, 0.0, -1.0};
    i32   parity = -1;

    Vec3d toView(Vec3d p) const noexcept {
        return {dot(right, p), dot(up, p), -dot(forward, p)};
    }
    Vec3d fromView(Vec3d p) const noexcept {
        return right * p.x + up * p.y - forward * p.z;
    }
    Vec3d eye(f64 panX, f64 panY, Vec3d orbit, f64 nearDepth = 0) const noexcept {
        return fromView({-panX - orbit.x, -panY - orbit.y, 3.2 - orbit.z - nearDepth});
    }
    static Vec3d worldMm(Vec3d p, Vec3d center, f64 scale) noexcept {
        return center + Vec3d{p.x / scale, p.y / scale, p.z / scale};
    }
    Vec3d focusMm(f64 panX, f64 panY, Vec3d orbit, Vec3d center, f64 scale) const noexcept {
        return worldMm(fromView({-panX - orbit.x, -panY - orbit.y, -orbit.z}), center, scale);
    }
    void rebase(Vec3d oldCenter, Vec3d newCenter, f64 scale, Vec3d& pivot, Vec3d& orbit) const noexcept {
        const auto delta = (newCenter - oldCenter) * scale;
        pivot = pivot - delta;
        orbit = orbit + toView(delta);
    }
    Vec3d positionMm(f64 panX, f64 panY, Vec3d orbit, Vec3d center, f64 scale) const noexcept {
        return worldMm(eye(panX, panY, orbit), center, scale);
    }
};
// Pixel coordinates relative to the viewport. The same eye-plane test
// applies to individual overlay points and batched motion-path ticks.
struct OrbitProjection {
    CameraBasis basis;
    Vec3d orbit;
    f64 panX, panY, halfHeight, width, height;
    bool ortho;
    Vec3d centerMm{};
    f64 scale = 1.0;

    f64 eyeZ = 3.2;

    Vec3d coordinates(Vec3d p) const noexcept {
        p = basis.toView((p - centerMm) * scale);
        return {p.x + orbit.x + panX, p.y + orbit.y + panY, eyeZ - p.z - orbit.z};
    }
    bool project(Vec3d p, Vec2d& pixel) const noexcept {
        p = coordinates(p);
        pixel = viewPixel(p.x, p.y, ortho ? halfHeight : p.z * halfHeight, width, height);
        return ortho || p.z > 0;
    }
};

// The viewport and independent visibility queries use inward-facing planes.
// Orbit-space boxes retain the center subtraction before any multiplication.
std::array<Vec4f,6> reverseZFrustum(const f32* viewProjection) noexcept;
struct ClipPlane { f64 x, y, z, w; };
struct ViewVolume {
    std::array<ClipPlane,6> planes;
    Vec3d centerMm;
    f64 scale;

    enum Relation : u32 { Outside, Partial, Inside };
    static ViewVolume fromCamera(const OrbitProjection& projection, f64 nearP, f64 farP) noexcept;
    Relation classify(Vec3d lo, Vec3d hi, bool containment = true) const noexcept;
};

enum class CameraAngles : u8 { View, Scene };
CameraBasis computeViewBasis(u8 webKind, f64 yawRad, f64 pitchRad, f64 rollRad,
                             CameraAngles angles = CameraAngles::View) noexcept;

using CameraArray = std::array<f64, 27>;
using OrbitPose = std::array<f64, 12>;
struct PaneLayout {
    u8 active = 0;
    bool single = true;
    std::array<u8, 4> shading = kDefaultShading;
    size_t write(CameraArray& values, size_t preserve = 12) const noexcept;
};
struct OrthoState {
    Vec2d centerMm;
    f64 halfHeightMm;
    static OrthoState fromWorld(u8 kind, Vec3d center, f64 halfHeight) noexcept;
    static OrthoState read(u8 kind, const f64* values) noexcept;
    void write(u8 kind, CameraArray& values) const noexcept;
    Vec3d worldCenter(u8 kind) const noexcept;
};
struct OrbitSpace {
    Vec3d centerMm;
    f64 scale, roll;

    static OrbitPose initial(u8 kind) noexcept;
    OrbitPose restore(u8 kind, const f64* values) const noexcept;
    size_t record(CameraArray& values, const PaneLayout& layout, bool separate,
                  bool exactEye, const f64* states) const noexcept;
};

// Canonical framing plan in both physical millimetres and normalized scene units.
struct FramingPlan {
    Vec3d targetMm{};
    Vec3d orbitPivotNorm{};
    Vec3d orbitOffsetNorm{};
    f64   radiusMm          = 0.0;
    f64   distanceMm        = 0.0;
    f64   orthoHalfHeightMm = 0.0;
    f64   orbitDepthNorm    = 0.0;
    f64   zoomNorm          = 1.0;
    bool  valid             = false;
};

FramingPlan planCameraFraming(u8 webKind,
                              Vec3d aabbMinMm,
                              Vec3d aabbMaxMm,
                              f64 yawRad,
                              f64 pitchRad,
                              f64 rollRad,
                              f64 fovYDeg,
                              f64 sceneScale,
                              Vec3d sceneCenterMm) noexcept;

// Scene-safe near + [-1000, 0, -1000]..[1000, 1000, 1000] guide box clip plane solver.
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
                       f64& outFarNorm) noexcept;

// Floating Origin 128 m (128,000 mm) state machine shared across Desktop DX12 and WebGPU/PathTracer.
inline constexpr f64 kRebaseRadiusMm = 128000.0;
inline constexpr f64 kRebaseRadiusM  = kRebaseRadiusMm * 0.001;
bool needsRebase(Vec3d originMm, Vec3d anchorMm, bool interactionActive = false) noexcept;

struct FloatingOriginState {
    Vec3d originMm{0.0, 0.0, 0.0};
    u64   rebaseCount = 0u;
    Vec3d pathTracerOriginMm{0.0, 0.0, 0.0};
    u64   pathTracerRebases = 0u;

    void reset() noexcept {
        originMm = {0.0, 0.0, 0.0};
        rebaseCount = 0u;
        pathTracerOriginMm = {0.0, 0.0, 0.0};
        pathTracerRebases = 0u;
    }

    // Evaluates viewport rebase in millimetres; returns true and sets outDeltaMm = newOrigin - oldOrigin if rebased.
    bool evaluateViewportRebase(Vec3d anchorMm, bool interactionActive, Vec3d& outDeltaMm) noexcept;
    // Evaluates path tracer sector rebase in millimetres.
    bool evaluatePathTracerRebase(Vec3d camPosMm, Vec3d& outDeltaMm) noexcept;
};

// Shared view status codes for planViewSet, ViewWindowRegistry, render_cfg and diagnostics.
enum class ViewStatus : u32 {
    Ok              = 0,
    InvalidArgument = 1,
    NotFound        = 2,
    Busy            = 3,
    AnimationLocked = 4,
    OutOfRange      = 5,
    Unsupported     = 6,
};

// Bit flags for ViewSetRequest::presentMask
inline constexpr u32 kViewHasIndex          = 1u << 0;
inline constexpr u32 kViewHasSingle         = 1u << 1;
inline constexpr u32 kViewHasCamera         = 1u << 2;
inline constexpr u32 kViewHasShading        = 1u << 3;
inline constexpr u32 kViewHasMode           = 1u << 4;
inline constexpr u32 kViewHasCoordinates    = 1u << 5;
inline constexpr u32 kViewHasSnap           = 1u << 6;
inline constexpr u32 kViewHasQuantize       = 1u << 7;
inline constexpr u32 kViewHasPivot          = 1u << 8;
inline constexpr u32 kViewHasUv             = 1u << 9;
inline constexpr u32 kViewHasFocus          = 1u << 10;
inline constexpr u32 kViewHasFocusSelection = 1u << 11;

struct ViewSetRequest {
    u32              presentMask    = 0u;
    i64              index          = 0;
    bool             single         = false;
    bool             snap           = false;
    bool             quantize       = false;
    bool             pivot          = false;
    bool             uv             = false;
    std::string_view shading;
    std::string_view mode;
    std::string_view coordinates;
    std::span<const f64> camera;
};

struct ViewSetContext {
    u32  currentIndex             = 0u;
    bool requestedDetachedOpen    = false;
    bool mainNavOwnedByAnimation  = false;
    bool currentSnap              = false;
    bool currentQuantize          = false;
    bool currentPivot             = false;
    bool currentUv                = false;
};

struct ViewSetPlan {
    u32             applyMask       = 0u;
    u32             targetIndex     = 0u;
    bool            single          = false;
    ShadingHashCode shadingHash     = ShadingHashCode::SolidIsoparms;
    u8              shadingSaved    = 2u;
    u8              modeCode        = 0u; // 0=object, 1=vertex, 2=edge, 3=polygon
    u8              coordsCode      = 0u; // 0=world, 1=object
    bool            finalSnap       = false;
    bool            finalQuantize   = false;
    bool            finalPivot      = false;
    bool            finalUv         = false;
};

// A live toggle and a command use the same exclusivity rules. The low
// four bits follow the snap, quantize, pivot, UV order of kViewHas*.
constexpr u32 resolveViewTools(u32 before, u32 mask, u32 values) noexcept {
    u32 next = (before & ~mask) | (values & mask);
    if (mask & values & 1u) next &= ~2u;
    else if (mask & values & 2u) next &= ~1u;
    if (next & 8u) next &= ~4u;
    return next;
}

// Validates all view.set inputs atomically before any state mutation.
ViewStatus planViewSet(const ViewSetRequest& req,
                       const ViewSetContext& ctx,
                       ViewSetPlan& outPlan,
                       std::string& outError);

// A window owns four consecutive view IDs. Its initial pane always has
// the root ID, including windows opened from orthographic panes.
struct WindowViews {
    u32 root = 0;
    u32 placement = 0;
    std::array<u32, 4> pane{};

    u32 kind(u32 id) const noexcept {
        return static_cast<u32>(std::find(pane.begin(), pane.end(), id) - pane.begin());
    }
};

class ViewWindowRegistry {
public:
    ViewStatus open(u32 source, WindowViews& views);
    bool close(u32 root) noexcept;

private:
    std::array<std::vector<bool>, 4> occupied_;
};

} // namespace frame::editor::view
