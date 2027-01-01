#include "editor/uv_edit.hpp"
#include "core/expansion_budget.hpp"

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
                          uv_tools::UvFaces& out,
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

Status validateTransformRequest(VectorInput translateInput,
                                VectorInput scaleInput,
                                bool flipU,
                                bool flipV,
                                f64 rotateDeg,
                                VectorInput pivotInput,
                                bool normalize,
                                f64 padding,
                                TransformPlan& out,
                                std::string& outError) {
    out = {};
    outError.clear();
    if (translateInput) {
        const auto translate = *translateInput;
        if (translate.size() != 2u || !finiteF32(translate[0]) || !finiteF32(translate[1])) {
            outError = "UV translate requires [u, v] finite numbers in Float32 range";
            return Status::InvalidArgument;
        }
        out.tx = translate[0];
        out.ty = translate[1];
    }
    if (scaleInput) {
        const auto scale = *scaleInput;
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

    if (pivotInput) {
        const auto pivot = *pivotInput;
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

Status validateUvSubset(std::span<const f64> indices, u32 maxCount,
                        std::vector<u8>* membership, std::vector<u32>& out, std::string& outError) {
    out.clear();
    outError.clear();
    if (membership) membership->clear();
    if (indices.empty()) return Status::Ok;
    auto budget = ExpansionBudget::forRequest(u64(indices.size()) * sizeof(u32) + (membership ? maxCount : 0));
    if (!budget.reserve(out, indices.size()) || (membership && !budget.reserve(*membership, maxCount))) {
        outError = "Insufficient memory for UV selection";
        return Status::InvalidArgument;
    }
    if (membership) membership->resize(maxCount);
    for (const auto v : indices) {
        if (!(v >= 0 && v < maxCount && std::floor(v) == v)) {
            outError = "Invalid UV element index";
            return Status::InvalidArgument;
        }
        const auto element = static_cast<u32>(v);
        if (membership) {
            if ((*membership)[element]) continue;
            (*membership)[element] = 1;
        }
        out.push_back(element);
    }
    return Status::Ok;
}

namespace {
// Read from the staged source throughout. Normalization recomputes the affine
// result in Float64 instead of materializing a double buffer for every face.
template<class Visit, class Write>
bool transformPoints(const TransformPlan& plan, Visit visit, Write write) {
    const auto bounds = [&](auto project) {
        Vec2d lo{INFINITY, INFINITY}, hi{-INFINITY, -INFINITY};
        visit([&](Vec2d input, size_t) {
            const Vec2d p = project(input);
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
            return true;
        });
        return std::pair{lo, hi};
    };
    Vec2d pivot{plan.pu, plan.pv};
    if (!plan.hasPivot) {
        const auto [lo, hi] = bounds([](Vec2d p) { return p; });
        pivot = (lo + hi) * .5;
    }
    const f64 angle = plan.rotateDeg * kPiD / 180, c = std::cos(angle), s = std::sin(angle);
    const auto affine = [=](Vec2d p) {
        const f64 x = (p.x - pivot.x) * plan.sx, y = (p.y - pivot.y) * plan.sy;
        return Vec2d{pivot.x + x * c - y * s + plan.tx, pivot.y + x * s + y * c + plan.ty};
    };
    Vec2d origin{};
    f64 extent = 1, span = 1;
    if (plan.normalize) {
        const auto [lo, hi] = bounds(affine);
        origin = lo;
        extent = std::max({1e-6, hi.x - lo.x, hi.y - lo.y});
        span = 1 - 2 * plan.padding;
    }
    return visit([=](Vec2d input, size_t index) {
        auto p = affine(input);
        if (plan.normalize) p = {plan.padding + (p.x - origin.x) / extent * span,
                                 plan.padding + (p.y - origin.y) / extent * span};
        if (!std::isfinite(static_cast<f32>(p.x)) || !std::isfinite(static_cast<f32>(p.y))) return false;
        write(index, input, p);
        return true;
    });
}
} // namespace

bool TransformPlan::apply(std::span<Vec2d> points) const {
    const auto visit = [&](auto fn) {
        for (size_t i = 0; i < points.size(); ++i) if (!fn(points[i], i)) return false;
        return true;
    };
    return points.empty() || transformPoints(*this, visit, [&](size_t i, Vec2d, Vec2d p) { points[i] = p; });
}

bool TransformPlan::applyFaces(std::span<const Vec2f> source, std::span<const u32> indices,
                               std::optional<std::span<const u32>> faces, std::span<Vec2f> destination,
                               bool& changed, std::string& error) const {
    error.clear();
    changed = false;
    const bool indexed = !indices.empty();
    const size_t corners = indexed ? indices.size() : source.size();
    const size_t triangles = corners / 3;
    const size_t selected = faces ? faces->size() : triangles;
    if (corners % 3 || selected > triangles || destination.size() != (indexed ? selected * 3 : corners)) {
        error = "Invalid UV corner layout";
        return false;
    }
    if (!selected) return true;
    const auto base = [&](size_t face) { return (faces ? size_t((*faces)[face]) : face) * 3; };
    if (faces) for (u32 face : *faces) if (face >= triangles) {
        error = "Invalid face index";
        return false;
    }
    if (indexed) {
        for (size_t face = 0; face < selected; ++face) {
            const size_t offset = base(face);
            for (size_t k = 0; k < 3; ++k) {
                const auto vertex = indices[offset + k];
                if (vertex >= source.size()) {
                    error = "Invalid UV index";
                    return false;
                }
                destination[3 * face + k] = source[vertex];
            }
        }
        source = destination;
        faces.reset();
    }
    const auto visit = [source, faces](auto fn) {
        if (!faces) {
            for (size_t i = 0; i < source.size(); ++i)
                if (!fn(Vec2d{source[i].x, source[i].y}, i)) return false;
        } else for (u32 face : *faces) {
            const size_t offset = size_t(face) * 3;
            for (size_t i = offset; i < offset + 3; ++i)
                if (!fn(Vec2d{source[i].x, source[i].y}, i)) return false;
        }
        return true;
    };
    bool dirty = false;
    const auto write = [indexed, destination, &dirty](size_t index, Vec2d previous, Vec2d p) {
        Vec2f next{static_cast<f32>(p.x), static_cast<f32>(p.y)};
        if (!dirty && (previous.x != next.x || previous.y != next.y)) dirty = true;
        if (!indexed) {
            if (previous.x == next.x) next.x = static_cast<f32>(previous.x);
            if (previous.y == next.y) next.y = static_cast<f32>(previous.y);
        }
        destination[index] = next;
    };
    if (transformPoints(*this, visit, write)) {
        changed = dirty;
        return true;
    }
    error = "UV transform produced non-finite coordinates";
    return false;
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

Status patchLoopChange(std::span<const Vec2d> before, std::span<const Vec2d> next,
                       std::optional<size_t> sides, bool& changed, std::string& error) {
    changed = false;
    if (sides && next.size() != *sides) {
        error = "UV corner count does not match the cell";
        return Status::InvalidArgument;
    }
    if (next.empty()) return Status::Ok;
    bool different = before.size() != next.size();
    for (size_t i = 0; i < next.size(); ++i) {
        const auto p = next[i];
        if (sides && (!finiteF32(p.x) || !finiteF32(p.y))) {
            error = "UV coordinates overflow finite Float32 range";
            return Status::InvalidArgument;
        }
        if (!different && (p.x != before[i].x || p.y != before[i].y)) different = true;
    }
    changed = different;
    return Status::Ok;
}

} // namespace frame::editor::uv
