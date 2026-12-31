#pragma once

#include "core/math.hpp"
#include "core/types.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace frame::editor::view {

// Canonical 9 HASH shading modes (`command_catalog.cpp` viewSetShadingTokens order).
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
inline constexpr std::array<u8, 9> kSavedToHash{0u, 2u, 4u, 1u, 3u, 5u, 6u, 7u, 8u};
// Maps HASH ordinal [0..8] -> saved/SceneStore code [0..8]
inline constexpr std::array<u8, 9> kHashToSaved{0u, 3u, 1u, 4u, 2u, 5u, 6u, 7u, 8u};

constexpr u8 shadingSavedToHash(u8 saved) noexcept {
    return kSavedToHash[saved < kShadingCount ? saved : 2u];
}
constexpr u8 shadingHashToSaved(u8 hashOrd) noexcept {
    return kHashToSaved[hashOrd < kShadingCount ? hashOrd : 4u];
}
inline constexpr std::array<std::string_view, 9> kShadingTokens{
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
bool parseShadingMode(std::string_view raw, bool allowLegacyAliases,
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
constexpr ShadingHashCode defaultViewShading(u8 webViewKind) noexcept {
    return (webViewKind & 3u) == 0u ? ShadingHashCode::SolidIsoparms : ShadingHashCode::Isoparms;
}
u32 packShadingInfo(ShadingHashCode code, u8 webViewKind) noexcept;

// Canonical web pane kind: 0=Persp, 1=Top, 2=Right, 3=Front.
// Reconciles scene::ViewKind where Front=2 and Right=3.
constexpr u8 webKindToSceneViewKindOrd(u8 webKind) noexcept {
    switch (webKind & 3u) {
    case 0u: return 0u; // Perspective
    case 1u: return 1u; // Top
    case 2u: return 3u; // Right -> ViewKind::Right (3)
    case 3u: return 2u; // Front -> ViewKind::Front (2)
    default: return 0u;
    }
}
constexpr u8 sceneViewKindOrdToWebKind(u8 sceneKindOrd) noexcept {
    switch (sceneKindOrd & 3u) {
    case 0u: return 0u; // Perspective
    case 1u: return 1u; // Top
    case 2u: return 3u; // Front -> web index 3
    case 3u: return 2u; // Right -> web index 2
    default: return 0u;
    }
}

// Pole-safe analytic camera rotation, inverse view & orthonormal basis matching PWA `rotatePoint`/`cameraFrame`.
Vec3d rotateViewPoint(Vec3d p, f64 yawRad, f64 pitchRad, f64 rollRad, u8 webKind) noexcept;
Vec3d inverseViewPoint(Vec3d p, f64 yawRad, f64 pitchRad, f64 rollRad, u8 webKind) noexcept;

struct CameraBasis {
    Vec3d right{1.0, 0.0, 0.0};
    Vec3d up{0.0, 1.0, 0.0};
    Vec3d forward{0.0, 0.0, -1.0};
    i32   parity = -1;
};
CameraBasis computeViewBasis(u8 webKind, f64 yawRad, f64 pitchRad, f64 rollRad) noexcept;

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
inline constexpr f64 kRebaseRadiusM  = 128.0;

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
    bool             focusSelection = false;
    bool             allowLegacyShadingAliases = false;
    std::string_view shading;
    std::string_view mode;
    std::string_view coordinates;
    std::string_view focus;
    std::span<const f64> camera;
};

struct ViewSetContext {
    u32  currentIndex             = 0u;
    bool currentDetached          = false;
    bool mainNavOwnedByAnimation  = false;
    bool gestureActive            = false;
    bool currentSnap              = false;
    bool currentQuantize          = false;
    bool currentPivot             = false;
    bool currentUv                = false;
    std::span<const u32> openDetachedIndices;
};

struct ViewSetPlan {
    u32             applyMask       = 0u;
    u32             targetIndex     = 0u;
    bool            targetDetached  = false;
    bool            single          = false;
    ShadingHashCode shadingHash     = ShadingHashCode::SolidIsoparms;
    u8              shadingSaved    = 2u;
    u8              modeCode        = 0u; // 0=object, 1=vertex, 2=edge, 3=polygon
    u8              coordsCode      = 0u; // 0=world, 1=object
    bool            finalSnap       = false;
    bool            finalQuantize   = false;
    bool            finalPivot      = false;
    bool            finalUv         = false;
    bool            applyCamToMain  = false;
    u8              camActiveIndex  = 0u;
    bool            camSingle       = true;
    std::array<u8, 4> camHashShadings{4u, 3u, 3u, 3u};
};

// Validates all view.set inputs atomically before any state mutation.
ViewStatus planViewSet(const ViewSetRequest& req,
                       const ViewSetContext& ctx,
                       ViewSetPlan& outPlan,
                       std::string& outError);

// Shared detached view window registry (IDs 4+, slot allocation, gesture lock, close fallback).
struct ViewWindowEntry {
    u32  index    = 0u;
    u8   kind     = 0u; // 0=Persp, 1=Top, 2=Right, 3=Front
    u32  slot     = 0u;
    bool single   = true;
    bool ready    = true;
    bool closing  = false;
    bool detached = false;
};

class ViewWindowRegistry {
public:
    ViewWindowRegistry() { reset(); }
    void reset();

    ViewStatus open(u8 sourceKind, bool gestureBusy, u32& outIndex, u32& outSlot, std::string& outError);
    ViewStatus focus(u32 index, std::string& outError);
    ViewStatus close(u32 index, bool gestureBusy, u32& outFallbackIndex, std::string& outError);
    ViewStatus setLayout(u32 index, bool single, std::string& outError);
    ViewStatus setLifecycle(u32 index, bool ready, bool closing, std::string& outError);

    u32 activeIndex() const noexcept { return activeIndex_; }
    bool available(u32 index) const noexcept;
    const std::vector<ViewWindowEntry>& entries() const noexcept { return entries_; }
    void syncDetached(std::span<const std::pair<u32, u8>> detached, u32 activeIdx) {
        entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
            [](const ViewWindowEntry& e) { return e.detached; }), entries_.end());
        u32 maxIdx = 3u;
        for (size_t i = 0u; i < detached.size(); ++i) {
            const u32 idx = detached[i].first;
            if (idx < 4u) continue;
            entries_.push_back(ViewWindowEntry{idx, static_cast<u8>(detached[i].second & 3u),
                static_cast<u32>(i + 1u), true, true, false, true});
            if (idx > maxIdx) maxIdx = idx;
        }
        nextDetachedIndex_ = std::max(nextDetachedIndex_, maxIdx + 1u);
        activeIndex_ = activeIdx;
    }

private:
    std::vector<ViewWindowEntry> entries_;
    u32 activeIndex_ = 0u;
    u32 nextDetachedIndex_ = 4u;
};

} // namespace frame::editor::view
