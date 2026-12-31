#pragma once

#include "core/frame_value.hpp"
#include "core/types.hpp"

#include <string>
#include <string_view>

namespace frame { class SceneStore; }
namespace frame::editor::scene_control {

enum class ControlStatus : u32 {
    Ok                = 0,
    InvalidArgument   = 1,
    InvalidDescriptor = 2,
    DuplicateSurface  = 3,
    LimitExceeded     = 4,
};

enum class SurfaceMode : u8 {
    Auto    = 0,
    Overlay = 1,
    Window  = 2,
};

enum class SurfaceAnchor : u8 {
    TopLeft      = 0,
    TopCenter    = 1,
    TopRight     = 2,
    CenterLeft   = 3,
    Center       = 4,
    CenterRight  = 5,
    BottomLeft   = 6,
    BottomCenter = 7,
    BottomRight  = 8,
    Stretch      = 9,
};

enum SurfaceFlag1 : u8 {
    kSurfHasX       = 1u << 0,
    kSurfHasY       = 1u << 1,
    kSurfHasRight   = 1u << 2,
    kSurfHasBottom  = 1u << 3,
    kSurfWidthAuto  = 1u << 4,
    kSurfHeightAuto = 1u << 5,
    kSurfHasMinW    = 1u << 6,
    kSurfHasMinH    = 1u << 7,
};

enum SurfaceFlag2 : u8 {
    kSurfHasMaxW      = 1u << 0,
    kSurfHasMaxH      = 1u << 1,
    kSurfHasZIndex    = 1u << 2,
    kSurfVisible      = 1u << 3,
    kSurfResizable    = 1u << 4,
    kSurfDefaultNav   = 1u << 5,
};

struct SurfaceConfig {
    SurfaceMode   mode   = SurfaceMode::Auto;
    SurfaceAnchor anchor = SurfaceAnchor::TopLeft;
    u8            flags  = kSurfHasX | kSurfHasY;
    u8            flags2 = kSurfHasZIndex | kSurfVisible | kSurfResizable | kSurfDefaultNav;
    f64           x      = 16.0;
    f64           y      = 16.0;
    f64           right  = 0.0;
    f64           bottom = 0.0;
    f64           width  = 360.0;
    f64           height = 480.0;
    f64           minW   = 0.0;
    f64           minH   = 0.0;
    f64           maxW   = 0.0;
    f64           maxH   = 0.0;
    i64           zIndex = 50;
};

struct OverlayRect {
    i32 x      = 0;
    i32 y      = 0;
    i32 width  = 1;
    i32 height = 1;
};

bool parseSurfaceMode(std::string_view text, SurfaceMode& out) noexcept;
bool parseSurfaceAnchor(std::string_view text, SurfaceAnchor& out) noexcept;
std::string_view surfaceModeName(SurfaceMode m) noexcept;
std::string_view surfaceAnchorName(SurfaceAnchor a) noexcept;

bool isValidSurfaceId(std::string_view id) noexcept;
bool isValidBackgroundCss(std::string_view bg) noexcept;
bool isValidProgramContext(std::string_view ctx) noexcept;

// Exact parity with FrameSceneControl.computeOverlayRect across Web DOM and Windows WebView2.
OverlayRect computeOverlayRect(const SurfaceConfig& cfg, f64 vpW, f64 vpH, f64 autoW, f64 autoH) noexcept;

// Exact parity with FrameSceneControl.validateOpts.
ControlStatus validateSurfaceOptions(const hash::FrameValue& optsFv,
                                     bool isPatch,
                                     SurfaceConfig& outConfig,
                                     hash::FrameValue& outNormalizedFv,
                                     std::string& outError);

// Validate the action before dispatching an operation to either UI host.
ControlStatus validateControlCommand(std::string_view op,
                                     std::string_view action,
                                     bool hasId,
                                     std::string& outError);

// The WebView2 and PWA program runtimes consume only checked descriptor data.
hash::FrameValue descriptorPlan(const hash::FrameValue& data);
bool hasReadyProgram(const SceneStore& scene);

} // namespace frame::editor::scene_control
