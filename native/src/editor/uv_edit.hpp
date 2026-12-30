#pragma once

#include "core/types.hpp"
#include "geometry/uv_tools.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame::editor::uv {

enum class Status : u32 {
    Ok              = 0,
    InvalidArgument = 1,
    Unsupported     = 2,
    NotReady        = 3,
};

struct UnwrapPlan {
    uv_tools::UnwrapMethod method  = uv_tools::UnwrapMethod::Atlas;
    u32                    axis    = 1; // 0=x, 1=y, 2=z
    f64                    padding = 0.01;
    f64                    scale   = 1.0;
};

Status parseUnwrapRequest(std::string_view method,
                          std::string_view axis,
                          f64 padding,
                          f64 scale,
                          UnwrapPlan& out,
                          std::string& outError);

struct TransformPlan {
    f64  tx        = 0.0;
    f64  ty        = 0.0;
    f64  sx        = 1.0;
    f64  sy        = 1.0;
    f64  rotateDeg = 0.0;
    f64  pu        = 0.5;
    f64  pv        = 0.5;
    f64  padding   = 0.01;
    bool hasPivot  = false;
    bool normalize = false;
};

Status validateTransformRequest(std::span<const f64> translate,
                                std::span<const f64> scale,
                                bool flipU,
                                bool flipV,
                                f64 rotateDeg,
                                std::span<const f64> pivot,
                                bool normalize,
                                f64 padding,
                                TransformPlan& out,
                                std::string& outError);

Status validateUvSubset(std::span<const i64> indices,
                        u32 maxCount,
                        bool deduplicate,
                        std::vector<u32>& out,
                        std::string& outError);

// Portable CSS color parser -> packed RGBA8 little-endian (R=bits0..7, G=8..15, B=16..23, A=24..31).
// Supports transparent, #rgb/#rgba/#rrggbb/#rrggbbaa, rgb()/rgba() (comma or space/slash, %, 0..1 alpha),
// and CSS named colors. Empty input yields defaultRgba.
bool parseCssColorRgba8(std::string_view raw, u32 defaultRgba, u32& outRgba) noexcept;

// Validates PNG UV template dimensions and line width (matching uv_tools::renderUvTemplate).
Status validateTemplateOptions(f64 width,
                               f64 height,
                               bool hasLineWidth,
                               f64 lineWidth,
                               std::string_view background,
                               std::string_view lineColor,
                               u32& outW,
                               u32& outH,
                               u32& outBgRgba,
                               u32& outInkRgba,
                               std::string& outError);

// Validates patch UV coordinate updates (Float32-finite pairs, matching side counts) and detects no-op diffs.
Status validatePatchUvSet(u32 cellCount,
                          std::span<const u32> cellSides,
                          std::span<const u32> targetIndices,
                          std::span<const u32> loopOffsets,
                          std::span<const Vec2d> newCoords,
                          std::span<const u32> oldOffsets,
                          std::span<const Vec2d> oldCoords,
                          bool& outChanged,
                          std::string& outError);

} // namespace frame::editor::uv
