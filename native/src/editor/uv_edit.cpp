#include "editor/uv_edit.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <charconv>
#include <cmath>
#include <limits>
#include <utility>

namespace frame::editor::uv {

namespace {

std::string toLowerTrimmed(std::string_view s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1u]))) --e;
    std::string out(s.substr(b, e - b));
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

bool finiteF32(f64 v) noexcept {
    return std::isfinite(v) && std::isfinite(static_cast<f32>(v));
}

bool parseDoubleToken(const char*& p, const char* end, f64& out) noexcept {
    if (p >= end) return false;
    const auto res = std::from_chars(p, end, out);
    if (res.ec != std::errc{} || !std::isfinite(out)) return false;
    p = res.ptr;
    return true;
}

} // namespace

Status parseUnwrapRequest(std::string_view method,
                          std::string_view axis,
                          f64 padding,
                          f64 scale,
                          UnwrapPlan& out,
                          std::string& outError) {
    out = {};
    outError.clear();
    const std::string m = method.empty() ? "atlas" : toLowerTrimmed(method);
    const std::string a = axis.empty() ? "y" : toLowerTrimmed(axis);

    if (m == "atlas" || m == "smart")            out.method = uv_tools::UnwrapMethod::Atlas;
    else if (m == "box" || m == "cubic")         out.method = uv_tools::UnwrapMethod::Box;
    else if (m == "planar")                      out.method = uv_tools::UnwrapMethod::Planar;
    else if (m == "cylindrical")                 out.method = uv_tools::UnwrapMethod::Cylindrical;
    else if (m == "spherical")                   out.method = uv_tools::UnwrapMethod::Spherical;
    else if (m == "grid")                        out.method = uv_tools::UnwrapMethod::Grid;
    else {
        outError = "Unknown UV projection or axis";
        return Status::InvalidArgument;
    }

    if (a == "x")      out.axis = 0u;
    else if (a == "y") out.axis = 1u;
    else if (a == "z") out.axis = 2u;
    else {
        outError = "Unknown UV projection or axis";
        return Status::InvalidArgument;
    }

    if (!std::isfinite(padding) || padding < 0.0 || padding > 0.4) {
        outError = "Invalid UV padding";
        return Status::InvalidArgument;
    }
    if (!std::isfinite(scale) || !(scale > 0.0)) {
        outError = "Invalid UV scale";
        return Status::InvalidArgument;
    }
    out.padding = padding;
    out.scale   = scale;
    return Status::Ok;
}

Status validateTransformRequest(std::span<const f64> translate,
                                std::span<const f64> scale,
                                bool flipU,
                                bool flipV,
                                f64 rotateDeg,
                                std::span<const f64> pivot,
                                bool normalize,
                                f64 padding,
                                TransformPlan& out,
                                std::string& outError) {
    out = {};
    outError.clear();
    if (!translate.empty()) {
        if (translate.size() != 2u || !finiteF32(translate[0]) || !finiteF32(translate[1])) {
            outError = "UV translate requires [u, v] finite numbers in Float32 range";
            return Status::InvalidArgument;
        }
        out.tx = translate[0];
        out.ty = translate[1];
    }
    if (!scale.empty()) {
        if (scale.size() == 2u) {
            if (!finiteF32(scale[0]) || !finiteF32(scale[1])) {
                outError = "UV scale must be finite in Float32 range";
                return Status::InvalidArgument;
            }
            out.sx = scale[0];
            out.sy = scale[1];
        } else if (scale.size() == 1u) {
            if (!finiteF32(scale[0])) {
                outError = "UV scale must be finite in Float32 range";
                return Status::InvalidArgument;
            }
            out.sx = scale[0];
            out.sy = scale[0];
        } else {
            outError = "UV scale requires [u, v] or scalar finite number";
            return Status::InvalidArgument;
        }
    }
    if (flipU) out.sx = -out.sx;
    if (flipV) out.sy = -out.sy;

    if (!finiteF32(rotateDeg)) {
        outError = "UV rotate must be finite in Float32 range";
        return Status::InvalidArgument;
    }
    out.rotateDeg = rotateDeg;

    if (!pivot.empty()) {
        if (pivot.size() != 2u || !std::isfinite(pivot[0]) || !std::isfinite(pivot[1])) {
            outError = "UV pivot requires [u, v] finite numbers";
            return Status::InvalidArgument;
        }
        out.hasPivot = true;
        out.pu = pivot[0];
        out.pv = pivot[1];
    }

    if (!std::isfinite(padding) || padding < 0.0 || padding > 0.4) {
        outError = "UV padding must be finite in [0, 0.4]";
        return Status::InvalidArgument;
    }
    out.normalize = normalize;
    out.padding   = padding;
    return Status::Ok;
}

Status validateUvSubset(std::span<const i64> indices,
                        u32 maxCount,
                        bool deduplicate,
                        std::vector<u32>& out,
                        std::string& outError) {
    out.clear();
    outError.clear();
    out.reserve(indices.size());
    std::vector<u8> seen;
    if (deduplicate && maxCount > 0u) seen.assign(maxCount, 0u);
    for (i64 v : indices) {
        if (v < 0 || static_cast<u64>(v) >= maxCount) {
            outError = "Invalid UV element index";
            return Status::InvalidArgument;
        }
        const u32 uv = static_cast<u32>(v);
        if (deduplicate) {
            if (seen[uv]) continue;
            seen[uv] = 1u;
        }
        out.push_back(uv);
    }
    return Status::Ok;
}

bool parseCssColorRgba8(std::string_view raw, u32 defaultRgba, u32& outRgba) noexcept {
    if (raw.empty()) {
        outRgba = defaultRgba;
        return true;
    }
    std::string text = toLowerTrimmed(raw);
    if (text.empty()) {
        outRgba = defaultRgba;
        return true;
    }
    if (text == "transparent") {
        outRgba = 0u;
        return true;
    }
    if (text[0] == '#') {
        text.erase(0u, 1u);
        if (text.size() == 3u || text.size() == 4u) {
            for (size_t i = text.size(); i-- > 0u;) text.insert(i, 1u, text[i]);
        }
        if (text.size() == 6u) text += "ff";
        if (text.size() != 8u) return false;
        u32 hex = 0u;
        const auto res = std::from_chars(text.data(), text.data() + text.size(), hex, 16);
        if (res.ec != std::errc{} || res.ptr != text.data() + text.size()) return false;
        // Input hex is RRGGBBAA big-endian; pack as little-endian RGBA8 (R in low byte, A in high byte).
        outRgba = std::byteswap(hex);
        return true;
    }
    if ((text.starts_with("rgb(") || text.starts_with("rgba(")) && text.back() == ')') {
        const char* p   = text.data() + text.find('(') + 1u;
        const char* end = text.data() + text.size() - 1u;
        u32 rgba = 0u;
        for (unsigned shift = 0u; shift <= 24u; shift += 8u) {
            while (p < end && (*p == ' ' || *p == '\t' || *p == ',' || *p == '/')) ++p;
            if (p == end && shift == 24u) {
                rgba |= 0xff000000u;
                outRgba = rgba;
                return true;
            }
            f64 n = 0.0;
            if (!parseDoubleToken(p, end, n)) return false;
            if (p < end && *p == '%') {
                ++p;
                n = n * 2.55;
            } else if (shift == 24u) {
                n *= 255.0;
            }
            rgba |= static_cast<u32>(std::clamp(n, 0.0, 255.0) + 0.5) << shift;
        }
        while (p < end && (*p == ' ' || *p == '\t')) ++p;
        if (p != end) return false;
        outRgba = rgba;
        return true;
    }
    static constexpr std::pair<std::string_view, u32> kNamed[] = {
        {"black",      0xff000000u}, {"white",      0xffffffffu}, {"red",        0xff0000ffu},
        {"green",      0xff008000u}, {"blue",       0xffff0000u}, {"yellow",     0xff00ffffu},
        {"cyan",       0xffffff00u}, {"aqua",       0xffffff00u}, {"magenta",    0xffff00ffu},
        {"fuchsia",    0xffff00ffu}, {"gray",       0xff808080u}, {"grey",       0xff808080u},
        {"silver",     0xffc0c0c0u}, {"maroon",     0xff000080u}, {"olive",      0xff008080u},
        {"lime",       0xff00ff00u}, {"teal",       0xff808000u}, {"navy",       0xff800000u},
        {"purple",     0xff800080u}, {"orange",     0xff00a5ffu}, {"pink",       0xffcbc0ffu},
        {"brown",      0xff2a2aa5u}, {"gold",       0xff00d7ffu}, {"coral",      0xff507fffu},
        {"indigo",     0xff82004bu}, {"violet",     0xffee82eeu}, {"crimson",    0xff3c14dcu},
        {"tomato",     0xff4763ffu}, {"salmon",     0xff7280fau}, {"khaki",      0xff8ce6f0u},
        {"turquoise",  0xffd0e040u}, {"plum",       0xffdda0ddu}, {"orchid",     0xffd670dau},
        {"tan",        0xff8cb4d2u}, {"chocolate",  0xff1e69d2u}, {"steelblue",  0xffb48246u},
        {"slategray",  0xff908070u}, {"slategrey",  0xff908070u}, {"darkgray",   0xffa9a9a9u},
        {"darkgrey",   0xffa9a9a9u}, {"lightgray",  0xffd3d3d3u}, {"lightgrey",  0xffd3d3d3u},
        {"darkblue",   0xff8b0000u}, {"darkgreen",  0xff006400u}, {"darkred",    0xff00008bu},
    };
    for (const auto& [name, col] : kNamed) {
        if (text == name) {
            outRgba = col;
            return true;
        }
    }
    return false;
}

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
                               std::string& outError) {
    outError.clear();
    if (!(width >= 1.0 && height >= 1.0 && width <= 2147483647.0 && height <= 2147483647.0 &&
          std::floor(width) == width && std::floor(height) == height)) {
        outError = "UV dimensions exceed the PNG format";
        return Status::InvalidArgument;
    }
    if (hasLineWidth && (!std::isfinite(lineWidth) || !(lineWidth > 0.0))) {
        outError = "Invalid UV template line width";
        return Status::InvalidArgument;
    }
    if (!parseCssColorRgba8(background, 0xff1f1b19u, outBgRgba) ||
        !parseCssColorRgba8(lineColor, 0xffd6e25cu, outInkRgba)) {
        outError = "Invalid UV template color";
        return Status::InvalidArgument;
    }
    outW = static_cast<u32>(width);
    outH = static_cast<u32>(height);
    return Status::Ok;
}

Status validatePatchUvSet(u32 cellCount,
                          std::span<const u32> cellSides,
                          std::span<const u32> targetIndices,
                          std::span<const u32> loopOffsets,
                          std::span<const Vec2d> newCoords,
                          std::span<const u32> oldOffsets,
                          std::span<const Vec2d> oldCoords,
                          bool& outChanged,
                          std::string& outError) {
    outChanged = false;
    outError.clear();
    if (cellCount == 0u || cellSides.size() < cellCount) {
        outError = "Spline patch has no resolved cells";
        return Status::NotReady;
    }
    if (targetIndices.empty()) {
        outError = "cells must not be empty";
        return Status::InvalidArgument;
    }
    if (loopOffsets.size() != targetIndices.size() + 1u ||
        loopOffsets.back() != newCoords.size()) {
        outError = "Invalid UV loop offsets";
        return Status::InvalidArgument;
    }
    const bool hasOld = (oldOffsets.size() == cellCount + 1u && oldOffsets.back() == oldCoords.size());
    for (size_t k = 0; k < targetIndices.size(); ++k) {
        const u32 ci = targetIndices[k];
        if (ci >= cellCount) {
            outError = "Unknown spline patch cell";
            return Status::InvalidArgument;
        }
        const u32 beg = loopOffsets[k];
        const u32 end = loopOffsets[k + 1u];
        if (end < beg || (end - beg) != cellSides[ci]) {
            outError = "UV corner count does not match the cell";
            return Status::InvalidArgument;
        }
        for (u32 j = beg; j < end; ++j) {
            if (!finiteF32(newCoords[j].x) || !finiteF32(newCoords[j].y)) {
                outError = "UV coordinates overflow finite Float32 range";
                return Status::InvalidArgument;
            }
        }
        if (!outChanged) {
            if (!hasOld) {
                outChanged = true;
            } else {
                const u32 ob = oldOffsets[ci];
                const u32 oe = oldOffsets[ci + 1u];
                if (oe < ob || (oe - ob) != (end - beg)) {
                    outChanged = true;
                } else {
                    for (u32 j = 0; j < (end - beg); ++j) {
                        if (oldCoords[ob + j].x != newCoords[beg + j].x ||
                            oldCoords[ob + j].y != newCoords[beg + j].y) {
                            outChanged = true;
                            break;
                        }
                    }
                }
            }
        }
    }
    return Status::Ok;
}

} // namespace frame::editor::uv
