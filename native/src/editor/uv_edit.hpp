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
};

Status parseUnwrapRequest(std::string_view method,
                          std::string_view axis,
                          f64 padding,
                          f64 scale,
                          uv_tools::UvFaces& out,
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

    bool apply(std::span<Vec2d> points) const;
    // Indexed native inputs write compact selected corners. A flat readback
    // edits its own corners in place. Explicit selections are unique and ordered.
    bool applyFaces(std::span<const Vec2f> source, std::span<const u32> indices,
                    std::optional<std::span<const u32>> faces, std::span<Vec2f> destination,
                    bool& changed, std::string& error) const;
};

using VectorInput = std::optional<std::span<const f64>>;

Status validateTransformRequest(VectorInput translate,
                                VectorInput scale,
                                bool flipU,
                                bool flipV,
                                f64 rotateDeg,
                                VectorInput pivot,
                                bool normalize,
                                f64 padding,
                                TransformPlan& out,
                                std::string& outError);

Status validateUvSubset(std::span<const f64> indices,
                        u32 maxCount,
                        std::vector<u8>* membership,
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

// Explicit uv.set loops must match the cell. Generated edits can target a
// sparse tag, including holes. Compare Float64 pairs before changing history.
Status patchLoopChange(std::span<const Vec2d> before, std::span<const Vec2d> next,
                       std::optional<size_t> sides, bool& changed, std::string& error);

} // namespace frame::editor::uv
