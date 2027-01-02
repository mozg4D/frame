#pragma once

#include "core/math.hpp"
#include "core/types.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vector>

namespace frame::ui {

enum class SvgPixelFormat : u8 {
    PremulRgba8   = 0, // Premultiplied R, G, B, A
    PremulBgra8   = 1, // Premultiplied B, G, R, A (feeds frame::ui::packIconRows<true>)
    StraightRgba8 = 2,
};

struct SvgRasterOptions {
    // Explicit scale from SVG viewport units to destination buffer pixels.
    // When <= 0, auto-fits to destination width / height.
    f32 scaleX = 0.0f;
    f32 scaleY = 0.0f;
    // Offset in destination buffer pixels.
    f32 offsetX = 0.0f;
    f32 offsetY = 0.0f;
    // Default `currentColor` (packed RGBA8: R in low byte, matching packRgba8).
    u32 currentColorRgba8 = packRgba8(0xD6, 0xD6, 0xD6, 255);
    // True when destination buffer is horizontally 3x supersampled for LCD packing.
    // Causes shape-rendering="crispEdges" to sample logical pixel centers to avoid fringes.
    bool subpixel3x = false;
    // Output pixel format written into destination buffer.
    SvgPixelFormat format = SvgPixelFormat::PremulRgba8;
};

namespace svg_detail {

struct RgbaF {
    f32 r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
};

struct Affine2D {
    f64 a = 1.0, b = 0.0, c = 0.0, d = 1.0, e = 0.0, f = 0.0;

    static constexpr Affine2D identity() { return {}; }
    static constexpr Affine2D translation(f64 tx, f64 ty) { return {1.0, 0.0, 0.0, 1.0, tx, ty}; }
    static constexpr Affine2D scaling(f64 sx, f64 sy) { return {sx, 0.0, 0.0, sy, 0.0, 0.0}; }
    static Affine2D rotationDeg(f64 deg) {
        const f64 rad = deg * (kPiD / 180.0);
        const f64 cs = std::cos(rad);
        const f64 sn = std::sin(rad);
        return {cs, sn, -sn, cs, 0.0, 0.0};
    }
    static Affine2D mul(const Affine2D& l, const Affine2D& r) {
        return {
            l.a * r.a + l.c * r.b,
            l.b * r.a + l.d * r.b,
            l.a * r.c + l.c * r.d,
            l.b * r.c + l.d * r.d,
            l.a * r.e + l.c * r.f + l.e,
            l.b * r.e + l.d * r.f + l.f,
        };
    }
    Vec2d apply(Vec2d p) const {
        return {a * p.x + c * p.y + e, b * p.x + d * p.y + f};
    }
    bool inverse(Affine2D& out) const {
        const f64 det = a * d - b * c;
        if (std::abs(det) < 1e-18 || !std::isfinite(det)) return false;
        const f64 inv = 1.0 / det;
        out.a =  d * inv;
        out.b = -b * inv;
        out.c = -c * inv;
        out.d =  a * inv;
        out.e = (c * f - d * e) * inv;
        out.f = (b * e - a * f) * inv;
        return true;
    }
    f64 maxAxisScale() const {
        const f64 sx = std::hypot(a, b);
        const f64 sy = std::hypot(c, d);
        return std::max(sx, sy);
    }
};

enum class PaintKind    : u8 { None, Color, CurrentColor, Url };
enum class FillRule     : u8 { NonZero, EvenOdd };
enum class LineCap      : u8 { Butt, Round, Square };
enum class LineJoin     : u8 { Miter, Round, Bevel };
enum class GradUnits    : u8 { ObjectBoundingBox, UserSpaceOnUse };
enum class SpreadMethod : u8 { Pad, Reflect, Repeat };

struct Paint {
    PaintKind        kind  = PaintKind::None;
    RgbaF            color = {0.0f, 0.0f, 0.0f, 1.0f};
    std::string_view urlId{};
};

struct StyleState {
    static constexpr u8 kMaxDash = 16;

    Paint            fill          = {PaintKind::Color, {0.0f, 0.0f, 0.0f, 1.0f}, {}};
    Paint            stroke        = {PaintKind::None, {0.0f, 0.0f, 0.0f, 1.0f}, {}};
    RgbaF            currentColor  = {0.8392157f, 0.8392157f, 0.8392157f, 1.0f};
    f32              opacity       = 1.0f; // Non-inherited per SVG spec
    f32              fillOpacity   = 1.0f;
    f32              strokeOpacity = 1.0f;
    f64              strokeWidth   = 1.0;
    f64              miterLimit    = 4.0;
    f64              dashOffset    = 0.0;
    std::array<f64, kMaxDash> dashArray{};
    u8               dashCount     = 0;
    FillRule         fillRule      = FillRule::NonZero;
    FillRule         clipRule      = FillRule::NonZero;
    LineCap          lineCap       = LineCap::Butt;
    LineJoin         lineJoin      = LineJoin::Miter;
    bool             crispEdges    = false;
    Affine2D         ctm           = Affine2D::identity();
};

struct GradStop {
    f32   offset = 0.0f;
    RgbaF color  = {0.0f, 0.0f, 0.0f, 1.0f};
};

struct GradientDef {
    std::string_view      id{};
    bool                  isRadial      = false;
    GradUnits             units         = GradUnits::ObjectBoundingBox;
    SpreadMethod          spread        = SpreadMethod::Pad;
    Affine2D              gradTransform = Affine2D::identity();
    bool                  hasTransform  = false;
    f64                   x1 = 0.0, y1 = 0.0, x2 = 1.0, y2 = 0.0;
    bool                  hasX1 = false, hasY1 = false, hasX2 = false, hasY2 = false;
    f64                   cx = 0.5, cy = 0.5, r = 0.5, fx = 0.5, fy = 0.5;
    bool                  hasCx = false, hasCy = false, hasR = false, hasFx = false, hasFy = false;
    std::string_view      href{};
    u32                   stopStart = 0;
    u32                   stopCount = 0;
};

struct ClipPathEntry {
    std::string_view id{};
    u32              nodeIdx = kInvalidU32;
};

struct XmlAttr {
    std::string_view name;
    std::string_view value;
};

struct XmlNode {
    std::string_view tag;
    u32              attrStart   = 0;
    u32              attrCount   = 0;
    u32              firstChild  = kInvalidU32;
    u32              lastChild   = kInvalidU32;
    u32              nextSibling = kInvalidU32;
};

struct PathSeg {
    enum class Kind : u8 { MoveTo, LineTo, CubicTo, Close };
    Kind  kind = Kind::MoveTo;
    Vec2d p1{};
    Vec2d p2{};
    Vec2d p3{};
};

struct PolySpan {
    u32  offset = 0;
    u32  count  = 0;
    bool closed = false;
};

struct ScanEdge {
    f32 top    = 0.0f;
    f32 bottom = 0.0f;
    f32 x      = 0.0f;
    f32 slope  = 0.0f;
    i8  dir    = 1;
};

struct Crossing {
    f32 x   = 0.0f;
    i8  dir = 1;
};

// Reusable scratch buffers so rasterizing an entire icon atlas is allocation-free after warm-up.
struct RasterScratch {
    std::vector<XmlNode>         nodes;
    std::vector<XmlAttr>         attrs;
    std::vector<u32>             parseStack;
    std::vector<RgbaF>           canvas;
    std::vector<f32>             rowCov;
    std::vector<ScanEdge>        edges;
    std::vector<const ScanEdge*> activeEdges;
    std::vector<Crossing>        crossings;
    std::vector<PathSeg>         segs;
    std::vector<Vec2d>           polyPts;
    std::vector<PolySpan>        polySpans;
    std::vector<Vec2d>           dashedPts;
    std::vector<PolySpan>        dashedSpans;
    std::vector<Vec2d>           dedupPts;
    std::vector<Vec2d>           curDashPts;
    std::vector<Vec2d>           strokeTmp;
    std::vector<GradientDef>     gradients;
    std::vector<GradStop>        gradStops;
    std::vector<ClipPathEntry>   clipPaths;
};

inline bool isSpace(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

inline char toLowerAscii(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

inline bool iequals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (toLowerAscii(a[i]) != toLowerAscii(b[i])) return false;
    }
    return true;
}

inline std::string_view trim(std::string_view s) {
    while (!s.empty() && isSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && isSpace(s.back())) s.remove_suffix(1);
    return s;
}

inline std::string_view stripNamespace(std::string_view name) {
    const size_t colon = name.rfind(':');
    return (colon != std::string_view::npos) ? name.substr(colon + 1) : name;
}

inline void skipSpaceComma(std::string_view s, size_t& pos) {
    while (pos < s.size() && (isSpace(s[pos]) || s[pos] == ',')) ++pos;
}

inline void skipSpace(std::string_view s, size_t& pos) {
    while (pos < s.size() && isSpace(s[pos])) ++pos;
}

// Locale-independent SVG number scanner (handles "1.5.6", "10-5", "-.4", "1e-3").
inline bool parseSvgNumber(std::string_view s, size_t& pos, f64& out) {
    skipSpaceComma(s, pos);
    if (pos >= s.size()) return false;

    const size_t start = pos;
    bool neg = false;
    if (s[pos] == '+' || s[pos] == '-') {
        neg = (s[pos] == '-');
        ++pos;
    }

    f64 intPart = 0.0;
    bool hasDigits = false;
    while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
        intPart = intPart * 10.0 + static_cast<f64>(s[pos] - '0');
        hasDigits = true;
        ++pos;
    }

    f64 fracPart = 0.0;
    f64 fracScale = 1.0;
    if (pos < s.size() && s[pos] == '.') {
        ++pos;
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
            fracPart = fracPart * 10.0 + static_cast<f64>(s[pos] - '0');
            fracScale *= 10.0;
            hasDigits = true;
            ++pos;
        }
    }

    if (!hasDigits) {
        pos = start;
        return false;
    }

    f64 val = intPart + fracPart / fracScale;

    if (pos < s.size() && (s[pos] == 'e' || s[pos] == 'E')) {
        const size_t expMark = pos;
        ++pos;
        bool expNeg = false;
        if (pos < s.size() && (s[pos] == '+' || s[pos] == '-')) {
            expNeg = (s[pos] == '-');
            ++pos;
        }
        int expVal = 0;
        bool hasExpDigits = false;
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
            if (expVal < 1000) expVal = expVal * 10 + (s[pos] - '0');
            hasExpDigits = true;
            ++pos;
        }
        if (hasExpDigits) {
            val *= std::pow(10.0, expNeg ? -expVal : expVal);
        } else {
            pos = expMark;
        }
    }

    if (!std::isfinite(val)) {
        pos = start;
        return false;
    }
    out = neg ? -val : val;
    return true;
}

// Single-character SVG arc flag ('0' or '1'), per SVG path BNF (e.g. "a2 2 0 012 2").
inline bool parseArcFlag(std::string_view s, size_t& pos, bool& out) {
    skipSpaceComma(s, pos);
    if (pos >= s.size()) return false;
    if (s[pos] == '0') {
        out = false;
        ++pos;
        return true;
    }
    if (s[pos] == '1') {
        out = true;
        ++pos;
        return true;
    }
    return false;
}

inline bool parseLength(std::string_view s, f64& outVal, bool& outIsPercent) {
    s = trim(s);
    size_t pos = 0;
    f64 v = 0.0;
    if (!parseSvgNumber(s, pos, v)) return false;
    outIsPercent = false;
    const std::string_view unit = trim(s.substr(pos));
    if (unit == "%") {
        outIsPercent = true;
        outVal = v * 0.01;
    } else if (unit.empty() || iequals(unit, "px")) {
        outVal = v;
    } else if (iequals(unit, "pt")) {
        outVal = v * (96.0 / 72.0);
    } else if (iequals(unit, "pc")) {
        outVal = v * 16.0;
    } else if (iequals(unit, "in")) {
        outVal = v * 96.0;
    } else if (iequals(unit, "cm")) {
        outVal = v * (96.0 / 2.54);
    } else if (iequals(unit, "mm")) {
        outVal = v * (96.0 / 25.4);
    } else {
        outVal = v;
    }
    return true;
}

inline f64 parseLengthDefault(std::string_view s, f64 fallback, f64 percentRef = 1.0) {
    f64 v = 0.0;
    bool pct = false;
    if (!parseLength(s, v, pct)) return fallback;
    return pct ? v * percentRef : v;
}

inline int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

inline RgbaF unpackRgba8F(u32 rgba8) {
    return {
        static_cast<f32>(rgba8 & 0xFFu) / 255.0f,
        static_cast<f32>((rgba8 >> 8) & 0xFFu) / 255.0f,
        static_cast<f32>((rgba8 >> 16) & 0xFFu) / 255.0f,
        static_cast<f32>((rgba8 >> 24) & 0xFFu) / 255.0f,
    };
}

inline bool parseColorValue(std::string_view raw, RgbaF& out) {
    std::string_view s = trim(raw);
    if (s.empty()) return false;

    if (s[0] == '#') {
        s.remove_prefix(1);
        if (s.size() == 3 || s.size() == 4) {
            const int r = hexDigit(s[0]);
            const int g = hexDigit(s[1]);
            const int b = hexDigit(s[2]);
            const int a = (s.size() == 4) ? hexDigit(s[3]) : 15;
            if (r < 0 || g < 0 || b < 0 || a < 0) return false;
            out = {
                static_cast<f32>(r * 17) / 255.0f,
                static_cast<f32>(g * 17) / 255.0f,
                static_cast<f32>(b * 17) / 255.0f,
                static_cast<f32>(a * 17) / 255.0f,
            };
            return true;
        }
        if (s.size() == 6 || s.size() == 8) {
            auto byteAt = [&](size_t i) -> int {
                const int hi = hexDigit(s[i]);
                const int lo = hexDigit(s[i + 1]);
                return (hi < 0 || lo < 0) ? -1 : ((hi << 4) | lo);
            };
            const int r = byteAt(0);
            const int g = byteAt(2);
            const int b = byteAt(4);
            const int a = (s.size() == 8) ? byteAt(6) : 255;
            if (r < 0 || g < 0 || b < 0 || a < 0) return false;
            out = {
                static_cast<f32>(r) / 255.0f,
                static_cast<f32>(g) / 255.0f,
                static_cast<f32>(b) / 255.0f,
                static_cast<f32>(a) / 255.0f,
            };
            return true;
        }
        return false;
    }

    if (s.size() >= 5 && (iequals(s.substr(0, 4), "rgb(") || iequals(s.substr(0, 5), "rgba("))) {
        const size_t open = s.find('(');
        const size_t close = s.rfind(')');
        if (open == std::string_view::npos || close == std::string_view::npos || close <= open) return false;
        const std::string_view inner = s.substr(open + 1, close - open - 1);
        size_t pos = 0;
        f64 c[4] = {0.0, 0.0, 0.0, 1.0};
        for (int i = 0; i < 3; ++i) {
            if (!parseSvgNumber(inner, pos, c[i])) return false;
            if (pos < inner.size() && inner[pos] == '%') {
                c[i] *= 0.01;
                ++pos;
            } else {
                c[i] /= 255.0;
            }
        }
        skipSpace(inner, pos);
        if (pos < inner.size() && (inner[pos] == ',' || inner[pos] == '/')) ++pos;
        f64 aVal = 1.0;
        if (parseSvgNumber(inner, pos, aVal)) {
            if (pos < inner.size() && inner[pos] == '%') aVal *= 0.01;
            c[3] = aVal;
        }
        out = {
            static_cast<f32>(std::clamp(c[0], 0.0, 1.0)),
            static_cast<f32>(std::clamp(c[1], 0.0, 1.0)),
            static_cast<f32>(std::clamp(c[2], 0.0, 1.0)),
            static_cast<f32>(std::clamp(c[3], 0.0, 1.0)),
        };
        return true;
    }

    if (iequals(s, "transparent")) {
        out = {0.0f, 0.0f, 0.0f, 0.0f};
        return true;
    }

    struct NamedColor { const char* name; u32 rgb; };
    static constexpr NamedColor kNamed[] = {
        {"black",   0x000000u}, {"white",   0xFFFFFFu}, {"red",     0xFF0000u},
        {"green",   0x008000u}, {"lime",    0x00FF00u}, {"blue",    0x0000FFu},
        {"yellow",  0xFFFF00u}, {"cyan",    0x00FFFFu}, {"aqua",    0x00FFFFu},
        {"magenta", 0xFF00FFu}, {"fuchsia", 0xFF00FFu}, {"gray",    0x808080u},
        {"grey",    0x808080u}, {"silver",  0xC0C0C0u}, {"maroon",  0x800000u},
        {"olive",   0x808000u}, {"purple",  0x800080u}, {"teal",    0x008080u},
        {"navy",    0x000080u}, {"orange",  0xFFA500u},
    };
    for (const auto& nc : kNamed) {
        if (iequals(s, nc.name)) {
            out = {
                static_cast<f32>((nc.rgb >> 16) & 0xFFu) / 255.0f,
                static_cast<f32>((nc.rgb >> 8) & 0xFFu) / 255.0f,
                static_cast<f32>(nc.rgb & 0xFFu) / 255.0f,
                1.0f,
            };
            return true;
        }
    }
    return false;
}

inline bool parseUrlId(std::string_view raw, std::string_view& outId) {
    const std::string_view s = trim(raw);
    if (s.size() < 6 || !iequals(s.substr(0, 4), "url(")) return false;
    const size_t close = s.find(')', 4);
    if (close == std::string_view::npos) return false;
    std::string_view inner = trim(s.substr(4, close - 4));
    if (inner.size() >= 2 && ((inner.front() == '\'' && inner.back() == '\'') ||
                              (inner.front() == '"' && inner.back() == '"'))) {
        inner = trim(inner.substr(1, inner.size() - 2));
    }
    if (inner.empty() || inner.front() != '#') return false;
    inner.remove_prefix(1);
    if (inner.empty()) return false;
    outId = inner;
    return true;
}

inline bool parsePaint(std::string_view raw, Paint& out) {
    const std::string_view s = trim(raw);
    if (s.empty()) return false;
    if (iequals(s, "none")) {
        out = {PaintKind::None, {0.0f, 0.0f, 0.0f, 0.0f}, {}};
        return true;
    }
    if (iequals(s, "currentColor")) {
        out = {PaintKind::CurrentColor, {0.0f, 0.0f, 0.0f, 1.0f}, {}};
        return true;
    }
    std::string_view urlId;
    if (parseUrlId(s, urlId)) {
        out = {PaintKind::Url, {0.0f, 0.0f, 0.0f, 1.0f}, urlId};
        return true;
    }
    RgbaF c{};
    if (parseColorValue(s, c)) {
        out = {PaintKind::Color, c, {}};
        return true;
    }
    return false;
}

inline Affine2D parseTransformList(std::string_view s) {
    Affine2D result = Affine2D::identity();
    size_t pos = 0;
    while (pos < s.size()) {
        skipSpaceComma(s, pos);
        if (pos >= s.size()) break;
        const size_t nameStart = pos;
        while (pos < s.size() && ((s[pos] >= 'a' && s[pos] <= 'z') || (s[pos] >= 'A' && s[pos] <= 'Z'))) ++pos;
        const std::string_view fn = s.substr(nameStart, pos - nameStart);
        skipSpace(s, pos);
        if (pos >= s.size() || s[pos] != '(') break;
        ++pos;
        const size_t argStart = pos;
        while (pos < s.size() && s[pos] != ')') ++pos;
        const std::string_view argsStr = s.substr(argStart, pos - argStart);
        if (pos < s.size() && s[pos] == ')') ++pos;

        f64 args[6]{};
        int count = 0;
        size_t ap = 0;
        while (count < 6 && parseSvgNumber(argsStr, ap, args[count])) ++count;

        Affine2D m = Affine2D::identity();
        if (iequals(fn, "translate") && count >= 1) {
            m = Affine2D::translation(args[0], count >= 2 ? args[1] : 0.0);
        } else if (iequals(fn, "scale") && count >= 1) {
            m = Affine2D::scaling(args[0], count >= 2 ? args[1] : args[0]);
        } else if (iequals(fn, "rotate") && count >= 1) {
            if (count >= 3) {
                m = Affine2D::mul(
                    Affine2D::mul(Affine2D::translation(args[1], args[2]), Affine2D::rotationDeg(args[0])),
                    Affine2D::translation(-args[1], -args[2]));
            } else {
                m = Affine2D::rotationDeg(args[0]);
            }
        } else if (iequals(fn, "matrix") && count == 6) {
            m = {args[0], args[1], args[2], args[3], args[4], args[5]};
        } else if (iequals(fn, "skewX") && count >= 1) {
            m = {1.0, 0.0, std::tan(args[0] * (kPiD / 180.0)), 1.0, 0.0, 0.0};
        } else if (iequals(fn, "skewY") && count >= 1) {
            m = {1.0, std::tan(args[0] * (kPiD / 180.0)), 0.0, 1.0, 0.0, 0.0};
        }
        result = Affine2D::mul(result, m);
    }
    return result;
}

inline u32 parseXmlDocument(std::string_view xml,
                            std::vector<XmlNode>& nodes,
                            std::vector<XmlAttr>& attrs,
                            std::vector<u32>& stack) {
    nodes.clear();
    attrs.clear();
    stack.clear();

    u32 svgRoot = kInvalidU32;
    size_t pos = 0;

    auto appendChild = [&](u32 parentIdx, u32 childIdx) {
        XmlNode& parent = nodes[parentIdx];
        if (parent.firstChild == kInvalidU32) {
            parent.firstChild = childIdx;
            parent.lastChild = childIdx;
        } else {
            nodes[parent.lastChild].nextSibling = childIdx;
            parent.lastChild = childIdx;
        }
    };

    while (pos < xml.size()) {
        const size_t lt = xml.find('<', pos);
        if (lt == std::string_view::npos) break;
        pos = lt + 1;
        if (pos >= xml.size()) break;

        if (xml.substr(pos).starts_with("!--")) {
            const size_t end = xml.find("-->", pos + 3);
            if (end == std::string_view::npos) break;
            pos = end + 3;
            continue;
        }
        if (xml.substr(pos).starts_with("![CDATA[")) {
            const size_t end = xml.find("]]>", pos + 8);
            if (end == std::string_view::npos) break;
            pos = end + 3;
            continue;
        }
        if (xml[pos] == '?') {
            const size_t end = xml.find("?>", pos + 1);
            if (end == std::string_view::npos) break;
            pos = end + 2;
            continue;
        }
        if (xml[pos] == '!') {
            int depth = 1;
            ++pos;
            while (pos < xml.size() && depth > 0) {
                if (xml[pos] == '<') ++depth;
                else if (xml[pos] == '>') --depth;
                ++pos;
            }
            continue;
        }
        if (xml[pos] == '/') {
            ++pos;
            const size_t gt = xml.find('>', pos);
            if (gt == std::string_view::npos) break;
            const std::string_view closeTag = stripNamespace(trim(xml.substr(pos, gt - pos)));
            pos = gt + 1;
            for (size_t k = stack.size(); k > 0; --k) {
                if (nodes[stack[k - 1]].tag == closeTag) {
                    stack.resize(k - 1);
                    break;
                }
            }
            continue;
        }

        skipSpace(xml, pos);
        const size_t tagStart = pos;
        while (pos < xml.size() && !isSpace(xml[pos]) && xml[pos] != '/' && xml[pos] != '>') ++pos;
        const std::string_view tagName = stripNamespace(xml.substr(tagStart, pos - tagStart));
        if (tagName.empty()) continue;

        const u32 nodeIdx = static_cast<u32>(nodes.size());
        XmlNode node{};
        node.tag = tagName;
        node.attrStart = static_cast<u32>(attrs.size());

        bool selfClosing = false;
        while (pos < xml.size()) {
            skipSpace(xml, pos);
            if (pos >= xml.size()) break;
            if (xml[pos] == '>') {
                ++pos;
                break;
            }
            if (xml[pos] == '/') {
                selfClosing = true;
                ++pos;
                if (pos < xml.size() && xml[pos] == '>') ++pos;
                break;
            }

            const size_t aStart = pos;
            while (pos < xml.size() && !isSpace(xml[pos]) && xml[pos] != '=' && xml[pos] != '/' && xml[pos] != '>') ++pos;
            const std::string_view aName = xml.substr(aStart, pos - aStart);
            skipSpace(xml, pos);
            std::string_view aVal{};
            if (pos < xml.size() && xml[pos] == '=') {
                ++pos;
                skipSpace(xml, pos);
                if (pos < xml.size() && (xml[pos] == '"' || xml[pos] == '\'')) {
                    const char quote = xml[pos++];
                    const size_t vStart = pos;
                    while (pos < xml.size() && xml[pos] != quote) ++pos;
                    aVal = xml.substr(vStart, pos - vStart);
                    if (pos < xml.size() && xml[pos] == quote) ++pos;
                } else {
                    const size_t vStart = pos;
                    while (pos < xml.size() && !isSpace(xml[pos]) && xml[pos] != '/' && xml[pos] != '>') ++pos;
                    aVal = xml.substr(vStart, pos - vStart);
                }
            }
            if (!aName.empty()) {
                attrs.push_back({stripNamespace(aName), aVal});
            }
        }

        node.attrCount = static_cast<u32>(attrs.size()) - node.attrStart;
        nodes.push_back(node);

        if (!stack.empty()) appendChild(stack.back(), nodeIdx);
        if (svgRoot == kInvalidU32 && tagName == "svg") svgRoot = nodeIdx;
        if (!selfClosing && stack.size() < 64u) stack.push_back(nodeIdx);
    }

    return svgRoot;
}

inline std::string_view findAttr(const XmlNode& node, const std::vector<XmlAttr>& attrs, std::string_view name) {
    for (u32 i = 0; i < node.attrCount; ++i) {
        const XmlAttr& a = attrs[node.attrStart + i];
        if (a.name == name) return a.value;
    }
    return {};
}

// W3C SVG F.6.5 / F.6.6 endpoint-to-center elliptical arc conversion into 1..4 cubic Beziers.
inline void appendArcToPath(std::vector<PathSeg>& segs,
                            Vec2d p0,
                            f64 rx,
                            f64 ry,
                            f64 phiDeg,
                            bool largeArc,
                            bool sweep,
                            Vec2d p1) {
    if (std::abs(p0.x - p1.x) < 1e-12 && std::abs(p0.y - p1.y) < 1e-12) return;
    rx = std::abs(rx);
    ry = std::abs(ry);
    if (rx < 1e-9 || ry < 1e-9) {
        segs.push_back({PathSeg::Kind::LineTo, p1, {}, {}});
        return;
    }

    const f64 phi = phiDeg * (kPiD / 180.0);
    const f64 cosP = std::cos(phi);
    const f64 sinP = std::sin(phi);

    const f64 dx2 = (p0.x - p1.x) * 0.5;
    const f64 dy2 = (p0.y - p1.y) * 0.5;
    const f64 x1p =  cosP * dx2 + sinP * dy2;
    const f64 y1p = -sinP * dx2 + cosP * dy2;

    f64 rx2 = rx * rx;
    f64 ry2 = ry * ry;
    const f64 x1p2 = x1p * x1p;
    const f64 y1p2 = y1p * y1p;

    const f64 lambda = x1p2 / rx2 + y1p2 / ry2;
    if (lambda > 1.0) {
        const f64 s = std::sqrt(lambda);
        rx *= s;
        ry *= s;
        rx2 = rx * rx;
        ry2 = ry * ry;
    }

    const f64 num = std::max(0.0, rx2 * ry2 - rx2 * y1p2 - ry2 * x1p2);
    const f64 den = rx2 * y1p2 + ry2 * x1p2;
    f64 coef = (den > 1e-30) ? std::sqrt(num / den) : 0.0;
    if (largeArc == sweep) coef = -coef;

    const f64 cxp =  coef * (rx * y1p / ry);
    const f64 cyp = -coef * (ry * x1p / rx);

    const f64 cx = cosP * cxp - sinP * cyp + (p0.x + p1.x) * 0.5;
    const f64 cy = sinP * cxp + cosP * cyp + (p0.y + p1.y) * 0.5;

    auto vecAngle = [](f64 ux, f64 uy, f64 vx, f64 vy) -> f64 {
        return std::atan2(ux * vy - uy * vx, ux * vx + uy * vy);
    };

    const f64 ux = (x1p - cxp) / rx;
    const f64 uy = (y1p - cyp) / ry;
    const f64 vx = (-x1p - cxp) / rx;
    const f64 vy = (-y1p - cyp) / ry;

    const f64 theta1 = vecAngle(1.0, 0.0, ux, uy);
    f64 dtheta = vecAngle(ux, uy, vx, vy);
    if (!sweep && dtheta > 0.0) dtheta -= 2.0 * kPiD;
    if (sweep && dtheta < 0.0) dtheta += 2.0 * kPiD;

    const int numSegs = std::max(1, static_cast<int>(std::ceil(std::abs(dtheta) / (kPiD * 0.5))));
    const f64 delta = dtheta / static_cast<f64>(numSegs);
    const f64 alpha = (4.0 / 3.0) * std::tan(delta * 0.25);

    auto mapUnit = [&](f64 px, f64 py) -> Vec2d {
        return {
            cosP * (rx * px) - sinP * (ry * py) + cx,
            sinP * (rx * px) + cosP * (ry * py) + cy,
        };
    };

    for (int i = 0; i < numSegs; ++i) {
        const f64 t0 = theta1 + static_cast<f64>(i) * delta;
        const f64 t1 = t0 + delta;
        const f64 c0 = std::cos(t0), s0 = std::sin(t0);
        const f64 c1 = std::cos(t1), s1 = std::sin(t1);
        const Vec2d cp1 = mapUnit(c0 - alpha * s0, s0 + alpha * c0);
        const Vec2d cp2 = mapUnit(c1 + alpha * s1, s1 - alpha * c1);
        const Vec2d endPt = (i + 1 == numSegs) ? p1 : mapUnit(c1, s1);
        segs.push_back({PathSeg::Kind::CubicTo, cp1, cp2, endPt});
    }
}

inline void parsePathData(std::string_view d, std::vector<PathSeg>& segs) {
    segs.clear();
    size_t pos = 0;
    char cmd = 0;
    char lastCmd = 0;
    Vec2d cur{0.0, 0.0};
    Vec2d start{0.0, 0.0};
    Vec2d lastCtrl{0.0, 0.0};
    bool hasSubpath = false;

    auto isCmdChar = [](char c) {
        switch (c) {
            case 'M': case 'm': case 'L': case 'l':
            case 'H': case 'h': case 'V': case 'v':
            case 'C': case 'c': case 'S': case 's':
            case 'Q': case 'q': case 'T': case 't':
            case 'A': case 'a': case 'Z': case 'z':
                return true;
            default:
                return false;
        }
    };

    auto ensureSubpath = [&]() {
        if (!hasSubpath) {
            segs.push_back({PathSeg::Kind::MoveTo, cur, {}, {}});
            start = cur;
            hasSubpath = true;
        }
    };

    while (pos < d.size()) {
        skipSpaceComma(d, pos);
        if (pos >= d.size()) break;

        if (isCmdChar(d[pos])) {
            cmd = d[pos++];
        } else if (cmd == 0) {
            break;
        }

        if (cmd == 'Z' || cmd == 'z') {
            if (hasSubpath) {
                segs.push_back({PathSeg::Kind::Close, start, {}, {}});
                cur = start;
                hasSubpath = false;
            }
            lastCmd = cmd;
            cmd = 0;
            continue;
        }

        const bool rel = (cmd >= 'a' && cmd <= 'z');
        switch (cmd) {
            case 'M':
            case 'm': {
                f64 x = 0.0, y = 0.0;
                if (!parseSvgNumber(d, pos, x) || !parseSvgNumber(d, pos, y)) {
                    pos = d.size();
                    break;
                }
                cur = rel ? Vec2d{cur.x + x, cur.y + y} : Vec2d{x, y};
                start = cur;
                hasSubpath = true;
                segs.push_back({PathSeg::Kind::MoveTo, cur, {}, {}});
                lastCmd = cmd;
                cmd = rel ? 'l' : 'L';
                break;
            }
            case 'L':
            case 'l': {
                f64 x = 0.0, y = 0.0;
                if (!parseSvgNumber(d, pos, x) || !parseSvgNumber(d, pos, y)) {
                    pos = d.size();
                    break;
                }
                ensureSubpath();
                cur = rel ? Vec2d{cur.x + x, cur.y + y} : Vec2d{x, y};
                segs.push_back({PathSeg::Kind::LineTo, cur, {}, {}});
                lastCmd = cmd;
                break;
            }
            case 'H':
            case 'h': {
                f64 x = 0.0;
                if (!parseSvgNumber(d, pos, x)) {
                    pos = d.size();
                    break;
                }
                ensureSubpath();
                cur.x = rel ? (cur.x + x) : x;
                segs.push_back({PathSeg::Kind::LineTo, cur, {}, {}});
                lastCmd = cmd;
                break;
            }
            case 'V':
            case 'v': {
                f64 y = 0.0;
                if (!parseSvgNumber(d, pos, y)) {
                    pos = d.size();
                    break;
                }
                ensureSubpath();
                cur.y = rel ? (cur.y + y) : y;
                segs.push_back({PathSeg::Kind::LineTo, cur, {}, {}});
                lastCmd = cmd;
                break;
            }
            case 'C':
            case 'c': {
                f64 x1 = 0, y1 = 0, x2 = 0, y2 = 0, x = 0, y = 0;
                if (!parseSvgNumber(d, pos, x1) || !parseSvgNumber(d, pos, y1) ||
                    !parseSvgNumber(d, pos, x2) || !parseSvgNumber(d, pos, y2) ||
                    !parseSvgNumber(d, pos, x)  || !parseSvgNumber(d, pos, y)) {
                    pos = d.size();
                    break;
                }
                ensureSubpath();
                const Vec2d c1 = rel ? Vec2d{cur.x + x1, cur.y + y1} : Vec2d{x1, y1};
                const Vec2d c2 = rel ? Vec2d{cur.x + x2, cur.y + y2} : Vec2d{x2, y2};
                const Vec2d p  = rel ? Vec2d{cur.x + x,  cur.y + y}  : Vec2d{x,  y};
                segs.push_back({PathSeg::Kind::CubicTo, c1, c2, p});
                lastCtrl = c2;
                cur = p;
                lastCmd = cmd;
                break;
            }
            case 'S':
            case 's': {
                f64 x2 = 0, y2 = 0, x = 0, y = 0;
                if (!parseSvgNumber(d, pos, x2) || !parseSvgNumber(d, pos, y2) ||
                    !parseSvgNumber(d, pos, x)  || !parseSvgNumber(d, pos, y)) {
                    pos = d.size();
                    break;
                }
                ensureSubpath();
                const bool prevCubic = (lastCmd == 'C' || lastCmd == 'c' || lastCmd == 'S' || lastCmd == 's');
                const Vec2d c1 = prevCubic ? Vec2d{2.0 * cur.x - lastCtrl.x, 2.0 * cur.y - lastCtrl.y} : cur;
                const Vec2d c2 = rel ? Vec2d{cur.x + x2, cur.y + y2} : Vec2d{x2, y2};
                const Vec2d p  = rel ? Vec2d{cur.x + x,  cur.y + y}  : Vec2d{x,  y};
                segs.push_back({PathSeg::Kind::CubicTo, c1, c2, p});
                lastCtrl = c2;
                cur = p;
                lastCmd = cmd;
                break;
            }
            case 'Q':
            case 'q': {
                f64 x1 = 0, y1 = 0, x = 0, y = 0;
                if (!parseSvgNumber(d, pos, x1) || !parseSvgNumber(d, pos, y1) ||
                    !parseSvgNumber(d, pos, x)  || !parseSvgNumber(d, pos, y)) {
                    pos = d.size();
                    break;
                }
                ensureSubpath();
                const Vec2d q = rel ? Vec2d{cur.x + x1, cur.y + y1} : Vec2d{x1, y1};
                const Vec2d p = rel ? Vec2d{cur.x + x,  cur.y + y}  : Vec2d{x,  y};
                const Vec2d c1 = cur + (q - cur) * (2.0 / 3.0);
                const Vec2d c2 = p   + (q - p)   * (2.0 / 3.0);
                segs.push_back({PathSeg::Kind::CubicTo, c1, c2, p});
                lastCtrl = q;
                cur = p;
                lastCmd = cmd;
                break;
            }
            case 'T':
            case 't': {
                f64 x = 0, y = 0;
                if (!parseSvgNumber(d, pos, x) || !parseSvgNumber(d, pos, y)) {
                    pos = d.size();
                    break;
                }
                ensureSubpath();
                const bool prevQuad = (lastCmd == 'Q' || lastCmd == 'q' || lastCmd == 'T' || lastCmd == 't');
                const Vec2d q = prevQuad ? Vec2d{2.0 * cur.x - lastCtrl.x, 2.0 * cur.y - lastCtrl.y} : cur;
                const Vec2d p = rel ? Vec2d{cur.x + x, cur.y + y} : Vec2d{x, y};
                const Vec2d c1 = cur + (q - cur) * (2.0 / 3.0);
                const Vec2d c2 = p   + (q - p)   * (2.0 / 3.0);
                segs.push_back({PathSeg::Kind::CubicTo, c1, c2, p});
                lastCtrl = q;
                cur = p;
                lastCmd = cmd;
                break;
            }
            case 'A':
            case 'a': {
                f64 rx = 0, ry = 0, rot = 0, x = 0, y = 0;
                bool largeArc = false, sweep = false;
                if (!parseSvgNumber(d, pos, rx) || !parseSvgNumber(d, pos, ry) ||
                    !parseSvgNumber(d, pos, rot) ||
                    !parseArcFlag(d, pos, largeArc) || !parseArcFlag(d, pos, sweep) ||
                    !parseSvgNumber(d, pos, x) || !parseSvgNumber(d, pos, y)) {
                    pos = d.size();
                    break;
                }
                ensureSubpath();
                const Vec2d p = rel ? Vec2d{cur.x + x, cur.y + y} : Vec2d{x, y};
                appendArcToPath(segs, cur, rx, ry, rot, largeArc, sweep, p);
                cur = p;
                lastCmd = cmd;
                break;
            }
            default:
                pos = d.size();
                break;
        }
    }
}

inline void buildEllipsePath(std::vector<PathSeg>& segs, f64 cx, f64 cy, f64 rx, f64 ry) {
    segs.clear();
    if (!(rx > 0.0) || !(ry > 0.0)) return;
    constexpr f64 kKappa = 0.5522847498307933984;
    const f64 kx = rx * kKappa;
    const f64 ky = ry * kKappa;
    segs.push_back({PathSeg::Kind::MoveTo,  {cx + rx, cy}, {}, {}});
    segs.push_back({PathSeg::Kind::CubicTo, {cx + rx, cy + ky}, {cx + kx, cy + ry}, {cx, cy + ry}});
    segs.push_back({PathSeg::Kind::CubicTo, {cx - kx, cy + ry}, {cx - rx, cy + ky}, {cx - rx, cy}});
    segs.push_back({PathSeg::Kind::CubicTo, {cx - rx, cy - ky}, {cx - kx, cy - ry}, {cx, cy - ry}});
    segs.push_back({PathSeg::Kind::CubicTo, {cx + kx, cy - ry}, {cx + rx, cy - ky}, {cx + rx, cy}});
    segs.push_back({PathSeg::Kind::Close,   {cx + rx, cy}, {}, {}});
}

inline void buildRectPath(std::vector<PathSeg>& segs, f64 x, f64 y, f64 w, f64 h, f64 rx, f64 ry) {
    segs.clear();
    if (!(w > 0.0) || !(h > 0.0)) return;
    rx = std::clamp(rx, 0.0, w * 0.5);
    ry = std::clamp(ry, 0.0, h * 0.5);
    if (rx <= 1e-9 || ry <= 1e-9) {
        segs.push_back({PathSeg::Kind::MoveTo, {x,     y},     {}, {}});
        segs.push_back({PathSeg::Kind::LineTo, {x + w, y},     {}, {}});
        segs.push_back({PathSeg::Kind::LineTo, {x + w, y + h}, {}, {}});
        segs.push_back({PathSeg::Kind::LineTo, {x,     y + h}, {}, {}});
        segs.push_back({PathSeg::Kind::Close,  {x,     y},     {}, {}});
        return;
    }
    constexpr f64 kKappa = 0.5522847498307933984;
    const f64 kx = rx * kKappa;
    const f64 ky = ry * kKappa;
    const f64 x0 = x, x1 = x + w;
    const f64 y0 = y, y1 = y + h;

    segs.push_back({PathSeg::Kind::MoveTo, {x0 + rx, y0}, {}, {}});
    if (x1 - rx > x0 + rx + 1e-9) segs.push_back({PathSeg::Kind::LineTo, {x1 - rx, y0}, {}, {}});
    segs.push_back({PathSeg::Kind::CubicTo, {x1 - rx + kx, y0}, {x1, y0 + ry - ky}, {x1, y0 + ry}});
    if (y1 - ry > y0 + ry + 1e-9) segs.push_back({PathSeg::Kind::LineTo, {x1, y1 - ry}, {}, {}});
    segs.push_back({PathSeg::Kind::CubicTo, {x1, y1 - ry + ky}, {x1 - rx + kx, y1}, {x1 - rx, y1}});
    if (x1 - rx > x0 + rx + 1e-9) segs.push_back({PathSeg::Kind::LineTo, {x0 + rx, y1}, {}, {}});
    segs.push_back({PathSeg::Kind::CubicTo, {x0 + rx - kx, y1}, {x0, y1 - ry + ky}, {x0, y1 - ry}});
    if (y1 - ry > y0 + ry + 1e-9) segs.push_back({PathSeg::Kind::LineTo, {x0, y0 + ry}, {}, {}});
    segs.push_back({PathSeg::Kind::CubicTo, {x0, y0 + ry - ky}, {x0 + rx - kx, y0}, {x0 + rx, y0}});
    segs.push_back({PathSeg::Kind::Close, {x0 + rx, y0}, {}, {}});
}

inline void buildPolyPointsPath(std::vector<PathSeg>& segs, std::string_view ptsStr, bool close) {
    segs.clear();
    size_t pos = 0;
    f64 x = 0.0, y = 0.0;
    bool first = true;
    Vec2d start{};
    while (parseSvgNumber(ptsStr, pos, x) && parseSvgNumber(ptsStr, pos, y)) {
        if (first) {
            start = {x, y};
            segs.push_back({PathSeg::Kind::MoveTo, start, {}, {}});
            first = false;
        } else {
            segs.push_back({PathSeg::Kind::LineTo, {x, y}, {}, {}});
        }
    }
    if (!first && close) {
        segs.push_back({PathSeg::Kind::Close, start, {}, {}});
    }
}

inline void flattenCubic(Vec2d a, Vec2d b, Vec2d c, Vec2d d, f64 tol, std::vector<Vec2d>& out, unsigned depth = 0) {
    const Vec2d p = a - b * 2.0 + c;
    const Vec2d q = b - c * 2.0 + d;
    if (depth >= 10u || std::max({std::abs(p.x), std::abs(p.y), std::abs(q.x), std::abs(q.y)}) <= tol) {
        out.push_back(d);
        return;
    }
    const Vec2d ab = (a + b) * 0.5;
    const Vec2d bc = (b + c) * 0.5;
    const Vec2d cd = (c + d) * 0.5;
    const Vec2d u  = (ab + bc) * 0.5;
    const Vec2d v  = (bc + cd) * 0.5;
    const Vec2d mid = (u + v) * 0.5;
    flattenCubic(a, ab, u, mid, tol, out, depth + 1u);
    flattenCubic(mid, v, cd, d, tol, out, depth + 1u);
}

inline void flattenPathToSpans(const std::vector<PathSeg>& segs,
                               f64 tol,
                               std::vector<Vec2d>& pts,
                               std::vector<PolySpan>& spans) {
    pts.clear();
    spans.clear();
    Vec2d cur{0.0, 0.0};

    auto startSpan = [&](Vec2d p) {
        spans.push_back({static_cast<u32>(pts.size()), 1u, false});
        pts.push_back(p);
    };

    for (const PathSeg& seg : segs) {
        switch (seg.kind) {
            case PathSeg::Kind::MoveTo:
                startSpan(seg.p1);
                cur = seg.p1;
                break;
            case PathSeg::Kind::LineTo:
                if (spans.empty()) startSpan(cur);
                pts.push_back(seg.p1);
                spans.back().count = static_cast<u32>(pts.size()) - spans.back().offset;
                cur = seg.p1;
                break;
            case PathSeg::Kind::CubicTo:
                if (spans.empty()) startSpan(cur);
                flattenCubic(cur, seg.p1, seg.p2, seg.p3, tol, pts);
                spans.back().count = static_cast<u32>(pts.size()) - spans.back().offset;
                cur = seg.p3;
                break;
            case PathSeg::Kind::Close:
                if (!spans.empty()) {
                    spans.back().closed = true;
                    cur = pts[spans.back().offset];
                }
                break;
        }
    }
}

inline void computePointsBBox(const std::vector<Vec2d>& pts, f64& minX, f64& minY, f64& maxX, f64& maxY) {
    if (pts.empty()) {
        minX = minY = maxX = maxY = 0.0;
        return;
    }
    minX = maxX = pts[0].x;
    minY = maxY = pts[0].y;
    for (size_t i = 1; i < pts.size(); ++i) {
        minX = std::min(minX, pts[i].x);
        minY = std::min(minY, pts[i].y);
        maxX = std::max(maxX, pts[i].x);
        maxY = std::max(maxY, pts[i].y);
    }
}

inline void deduplicateSpan(const Vec2d* src, u32 count, bool closed, std::vector<Vec2d>& out) {
    out.clear();
    for (u32 i = 0; i < count; ++i) {
        const Vec2d& p = src[i];
        if (out.empty() || length(p - out.back()) > 1e-7) {
            out.push_back(p);
        }
    }
    if (closed && out.size() > 1u && length(out.back() - out.front()) <= 1e-7) {
        out.pop_back();
    }
}

inline void applyDashPattern(const std::vector<Vec2d>& inPts,
                             const std::vector<PolySpan>& inSpans,
                             const f64* rawDash,
                             u8 rawCount,
                             f64 dashOffset,
                             std::vector<Vec2d>& dedupPts,
                             std::vector<Vec2d>& curDash,
                             std::vector<Vec2d>& outPts,
                             std::vector<PolySpan>& outSpans) {
    outPts.clear();
    outSpans.clear();
    if (rawCount == 0u) return;

    std::array<f64, StyleState::kMaxDash * 2u> dash{};
    u32 dashLen = rawCount;
    for (u32 i = 0; i < rawCount; ++i) dash[i] = rawDash[i];
    if ((dashLen & 1u) != 0u) {
        for (u32 i = 0; i < rawCount; ++i) dash[dashLen + i] = rawDash[i];
        dashLen *= 2u;
    }

    f64 patternSum = 0.0;
    for (u32 i = 0; i < dashLen; ++i) {
        if (dash[i] > 0.0) patternSum += dash[i];
    }
    if (!(patternSum > 1e-9)) {
        outPts = inPts;
        outSpans = inSpans;
        return;
    }

    f64 startOff = std::fmod(dashOffset, patternSum);
    if (startOff < 0.0) startOff += patternSum;

    auto emitDashSpan = [&](const std::vector<Vec2d>& dp, bool closed) {
        if (dp.empty()) return;
        const u32 off = static_cast<u32>(outPts.size());
        outPts.insert(outPts.end(), dp.begin(), dp.end());
        outSpans.push_back({off, static_cast<u32>(dp.size()), closed});
    };

    for (const PolySpan& sp : inSpans) {
        deduplicateSpan(inPts.data() + sp.offset, sp.count, sp.closed, dedupPts);
        if (dedupPts.empty()) continue;
        if (dedupPts.size() == 1u) {
            emitDashSpan(dedupPts, false);
            continue;
        }

        u32 dashIdx = 0;
        f64 rem = dash[0];
        f64 skip = startOff;
        while (skip > 0.0) {
            if (skip < rem) {
                rem -= skip;
                skip = 0.0;
            } else {
                skip -= rem;
                dashIdx = (dashIdx + 1u) % dashLen;
                rem = dash[dashIdx];
            }
        }

        const size_t firstOutIdx = outSpans.size();
        const bool startedOn = ((dashIdx & 1u) == 0u);
        curDash.clear();
        bool inDash = startedOn;
        if (inDash) curDash.push_back(dedupPts[0]);

        const size_t n = dedupPts.size();
        const size_t segCount = sp.closed ? n : (n - 1u);
        bool hadGap = !startedOn;

        for (size_t s = 0; s < segCount; ++s) {
            Vec2d a = dedupPts[s];
            const Vec2d b = dedupPts[(s + 1u) % n];
            f64 segLen = length(b - a);
            if (!(segLen > 1e-9)) continue;

            while (segLen > 1e-9) {
                if (rem <= 1e-9) {
                    if (inDash && !curDash.empty()) {
                        emitDashSpan(curDash, false);
                        curDash.clear();
                    }
                    dashIdx = (dashIdx + 1u) % dashLen;
                    rem = dash[dashIdx];
                    inDash = ((dashIdx & 1u) == 0u);
                    if (!inDash) hadGap = true;
                    if (inDash) curDash.push_back(a);
                    continue;
                }

                if (segLen <= rem + 1e-9) {
                    if (inDash) curDash.push_back(b);
                    rem -= segLen;
                    segLen = 0.0;
                } else {
                    const f64 t = rem / segLen;
                    const Vec2d mid = a + (b - a) * t;
                    if (inDash) {
                        curDash.push_back(mid);
                        emitDashSpan(curDash, false);
                        curDash.clear();
                    }
                    a = mid;
                    segLen -= rem;
                    dashIdx = (dashIdx + 1u) % dashLen;
                    rem = dash[dashIdx];
                    inDash = ((dashIdx & 1u) == 0u);
                    if (!inDash) hadGap = true;
                    if (inDash) curDash.push_back(a);
                }
            }
        }

        if (inDash && !curDash.empty()) {
            if (sp.closed && !hadGap && outSpans.size() == firstOutIdx) {
                emitDashSpan(curDash, true);
            } else if (sp.closed && startedOn && outSpans.size() > firstOutIdx) {
                const PolySpan& firstSp = outSpans[firstOutIdx];
                if (firstSp.count > 0u && length(curDash.back() - outPts[firstSp.offset]) <= 1e-6) {
                    curDash.pop_back();
                }
                const u32 newOff = static_cast<u32>(outPts.size());
                outPts.insert(outPts.end(), curDash.begin(), curDash.end());
                outPts.reserve(outPts.size() + firstSp.count);
                for (u32 k = 0; k < firstSp.count; ++k) {
                    outPts.push_back(outPts[firstSp.offset + k]);
                }
                outSpans[firstOutIdx] = {newOff, static_cast<u32>(outPts.size()) - newOff, false};
            } else {
                emitDashSpan(curDash, false);
            }
        }
    }
}

inline void addPolygonEdges(const Vec2d* pts, size_t count, const Affine2D& xform, std::vector<ScanEdge>& edges) {
    if (count < 2u) return;
    Vec2d prev = xform.apply(pts[count - 1u]);
    for (size_t i = 0; i < count; ++i) {
        const Vec2d cur = xform.apply(pts[i]);
        const f32 y0 = static_cast<f32>(prev.y);
        const f32 y1 = static_cast<f32>(cur.y);
        if (y0 != y1) {
            const f32 x0 = static_cast<f32>(prev.x);
            const f32 x1 = static_cast<f32>(cur.x);
            if (y0 < y1) {
                edges.push_back({y0, y1, x0, (x1 - x0) / (y1 - y0), 1});
            } else {
                edges.push_back({y1, y0, x1, (x0 - x1) / (y0 - y1), -1});
            }
        }
        prev = cur;
    }
}

inline void emitPositiveStrokePolyPtr(Vec2d* pts, size_t count, const Affine2D& xform, std::vector<ScanEdge>& edges) {
    if (count < 3u) return;
    f64 area2 = 0.0;
    for (size_t i = 0; i < count; ++i) {
        const Vec2d& a = pts[i];
        const Vec2d& b = pts[(i + 1u) % count];
        area2 += a.x * b.y - b.x * a.y;
    }
    if (std::abs(area2) < 1e-12) return;
    if (area2 < 0.0) std::reverse(pts, pts + count);
    addPolygonEdges(pts, count, xform, edges);
}

inline void emitArcFan(Vec2d center,
                       Vec2d dir0,
                       f64 sweepAngle,
                       f64 radius,
                       f64 maxDevScale,
                       std::vector<Vec2d>& tmp,
                       const Affine2D& xform,
                       std::vector<ScanEdge>& edges) {
    const f64 absAngle = std::abs(sweepAngle);
    if (absAngle < 1e-5 || !(radius > 0.0)) return;
    const f64 radPx = std::max(0.5, radius * maxDevScale);
    const f64 cosStep = std::clamp(1.0 - 0.12 / radPx, -1.0, 0.996);
    const f64 maxStep = std::max(0.05, 2.0 * std::acos(cosStep));
    const int steps = std::clamp(static_cast<int>(std::ceil(absAngle / maxStep)), 2, 48);
    const f64 startAng = std::atan2(dir0.y, dir0.x);

    tmp.clear();
    tmp.push_back(center);
    for (int i = 0; i <= steps; ++i) {
        const f64 ang = startAng + sweepAngle * (static_cast<f64>(i) / static_cast<f64>(steps));
        tmp.push_back({center.x + radius * std::cos(ang), center.y + radius * std::sin(ang)});
    }
    emitPositiveStrokePolyPtr(tmp.data(), tmp.size(), xform, edges);
}

inline void emitFullDisc(Vec2d center,
                         f64 radius,
                         f64 maxDevScale,
                         std::vector<Vec2d>& tmp,
                         const Affine2D& xform,
                         std::vector<ScanEdge>& edges) {
    if (!(radius > 0.0)) return;
    const f64 radPx = std::max(0.5, radius * maxDevScale);
    const f64 cosStep = std::clamp(1.0 - 0.12 / radPx, -1.0, 0.996);
    const f64 maxStep = std::max(0.05, 2.0 * std::acos(cosStep));
    const int steps = std::clamp(static_cast<int>(std::ceil((2.0 * kPiD) / maxStep)), 8, 64);

    tmp.clear();
    for (int i = 0; i < steps; ++i) {
        const f64 ang = (2.0 * kPiD) * (static_cast<f64>(i) / static_cast<f64>(steps));
        tmp.push_back({center.x + radius * std::cos(ang), center.y + radius * std::sin(ang)});
    }
    emitPositiveStrokePolyPtr(tmp.data(), tmp.size(), xform, edges);
}

inline void buildStrokeEdges(const std::vector<Vec2d>& inPts,
                             const std::vector<PolySpan>& inSpans,
                             f64 strokeWidth,
                             LineCap cap,
                             LineJoin join,
                             f64 miterLimit,
                             const Affine2D& xform,
                             f64 maxDevScale,
                             std::vector<Vec2d>& pts,
                             std::vector<Vec2d>& tmp,
                             std::vector<ScanEdge>& edges) {
    edges.clear();
    const f64 hw = strokeWidth * 0.5;
    if (!(hw > 0.0)) return;

    for (const PolySpan& sp : inSpans) {
        deduplicateSpan(inPts.data() + sp.offset, sp.count, sp.closed, pts);
        if (pts.empty()) continue;

        if (pts.size() == 1u) {
            if (cap == LineCap::Round) {
                emitFullDisc(pts[0], hw, maxDevScale, tmp, xform, edges);
            } else if (cap == LineCap::Square) {
                Vec2d sq[4] = {
                    {pts[0].x - hw, pts[0].y - hw},
                    {pts[0].x + hw, pts[0].y - hw},
                    {pts[0].x + hw, pts[0].y + hw},
                    {pts[0].x - hw, pts[0].y + hw},
                };
                emitPositiveStrokePolyPtr(sq, 4u, xform, edges);
            }
            continue;
        }

        const size_t n = pts.size();
        const size_t segCount = sp.closed ? n : (n - 1u);

        auto segTangent = [&](size_t s) -> Vec2d {
            const Vec2d d = pts[(s + 1u) % n] - pts[s];
            const f64 len = length(d);
            return (len > 1e-12) ? (d * (1.0 / len)) : Vec2d{1.0, 0.0};
        };

        for (size_t s = 0; s < segCount; ++s) {
            const Vec2d a = pts[s];
            const Vec2d b = pts[(s + 1u) % n];
            const Vec2d t = segTangent(s);
            const Vec2d nr{-t.y * hw, t.x * hw};
            Vec2d quad[4] = {a - nr, b - nr, b + nr, a + nr};
            emitPositiveStrokePolyPtr(quad, 4u, xform, edges);
        }

        const size_t joinBegin = sp.closed ? 0u : 1u;
        const size_t joinEnd   = sp.closed ? n  : (n - 1u);
        for (size_t v = joinBegin; v < joinEnd; ++v) {
            const size_t prevSeg = (v + n - 1u) % n;
            const size_t nextSeg = v;
            const Vec2d t0 = segTangent(prevSeg);
            const Vec2d t1 = segTangent(nextSeg);
            const f64 cr = cross2(t0, t1);
            const f64 dt = std::clamp(dot(t0, t1), -1.0, 1.0);
            if (std::abs(cr) < 1e-7 && dt > 0.0) continue;

            const Vec2d p = pts[v];
            if (dt < -0.999999) {
                if (join == LineJoin::Round) {
                    const Vec2d n0{-t0.y, t0.x};
                    emitArcFan(p, n0, -kPiD, hw, maxDevScale, tmp, xform, edges);
                }
                continue;
            }

            const f64 sign = (cr > 0.0) ? -1.0 : 1.0;
            const Vec2d o0{-t0.y * sign, t0.x * sign};
            const Vec2d o1{-t1.y * sign, t1.x * sign};

            if (join == LineJoin::Round) {
                const f64 sweep = std::atan2(cross2(o0, o1), dot(o0, o1));
                emitArcFan(p, o0, sweep, hw, maxDevScale, tmp, xform, edges);
            } else if (join == LineJoin::Miter) {
                const f64 cosHalf2 = 0.5 * (1.0 + std::clamp(dot(o0, o1), -1.0, 1.0));
                const f64 cosHalf = std::sqrt(std::max(0.0, cosHalf2));
                if (cosHalf > 1e-6 && (1.0 / cosHalf) <= miterLimit) {
                    const Vec2d miterPt = p + (o0 + o1) * (hw / (2.0 * cosHalf2));
                    Vec2d quad[4] = {p, p + o0 * hw, miterPt, p + o1 * hw};
                    emitPositiveStrokePolyPtr(quad, 4u, xform, edges);
                } else {
                    Vec2d tri[3] = {p, p + o0 * hw, p + o1 * hw};
                    emitPositiveStrokePolyPtr(tri, 3u, xform, edges);
                }
            } else {
                Vec2d tri[3] = {p, p + o0 * hw, p + o1 * hw};
                emitPositiveStrokePolyPtr(tri, 3u, xform, edges);
            }
        }

        if (!sp.closed && cap != LineCap::Butt) {
            auto emitCap = [&](Vec2d p, Vec2d outDir) {
                const Vec2d nrm{-outDir.y, outDir.x};
                if (cap == LineCap::Square) {
                    const Vec2d ext = outDir * hw;
                    const Vec2d side = nrm * hw;
                    Vec2d quad[4] = {p - side, p + ext - side, p + ext + side, p + side};
                    emitPositiveStrokePolyPtr(quad, 4u, xform, edges);
                } else if (cap == LineCap::Round) {
                    emitArcFan(p, nrm, -kPiD, hw, maxDevScale, tmp, xform, edges);
                }
            };
            emitCap(pts.front(), -segTangent(0u));
            emitCap(pts.back(),   segTangent(n - 2u));
        }
    }
}

inline RgbaF sampleGradientStops(const GradStop* stops, u32 stopCount, SpreadMethod spread, f32 t) {
    if (stopCount == 0u) return {0.0f, 0.0f, 0.0f, 0.0f};
    if (stopCount == 1u) return stops[0].color;

    if (spread == SpreadMethod::Repeat) {
        t = t - std::floor(t);
    } else if (spread == SpreadMethod::Reflect) {
        const f32 m = std::fmod(std::abs(t), 2.0f);
        t = (m > 1.0f) ? (2.0f - m) : m;
    } else {
        t = std::clamp(t, 0.0f, 1.0f);
    }

    if (t <= stops[0].offset) return stops[0].color;
    if (t >= stops[stopCount - 1u].offset) return stops[stopCount - 1u].color;

    for (u32 i = 0; i + 1u < stopCount; ++i) {
        const GradStop& s0 = stops[i];
        const GradStop& s1 = stops[i + 1u];
        if (t <= s1.offset) {
            const f32 span = s1.offset - s0.offset;
            if (span <= 1e-7f) return s1.color;
            const f32 f = (t - s0.offset) / span;
            const f32 a0 = s0.color.a;
            const f32 a1 = s1.color.a;
            const f32 a  = a0 + (a1 - a0) * f;
            if (a <= 1e-7f) return {0.0f, 0.0f, 0.0f, 0.0f};
            const f32 pr = s0.color.r * a0 + (s1.color.r * a1 - s0.color.r * a0) * f;
            const f32 pg = s0.color.g * a0 + (s1.color.g * a1 - s0.color.g * a0) * f;
            const f32 pb = s0.color.b * a0 + (s1.color.b * a1 - s0.color.b * a0) * f;
            const f32 invA = 1.0f / a;
            return {pr * invA, pg * invA, pb * invA, a};
        }
    }
    return stops[stopCount - 1u].color;
}

struct PreparedGradient {
    const GradientDef* def   = nullptr;
    const GradStop*    stops = nullptr;
    u32                stopCount = 0;
    Affine2D           devToGrad = Affine2D::identity();
    bool               valid = false;
    Vec2d              focal{};
    Vec2d              centerToFocal{};
    f64                r2MinusE2 = 1.0;
    f64                invR = 1.0;
    bool               concentric = true;
    Vec2d              linStart{};
    Vec2d              linDir{};
    f64                linInvLen2 = 0.0;

    RgbaF sample(f64 devX, f64 devY) const {
        if (!valid || !def) return {0.0f, 0.0f, 0.0f, 0.0f};
        const Vec2d p = devToGrad.apply({devX, devY});
        f32 t = 0.0f;
        if (def->isRadial) {
            const Vec2d d = p - focal;
            if (concentric) {
                t = static_cast<f32>(length(d) * invR);
            } else {
                const f64 de = dot(d, centerToFocal);
                const f64 dd = dot(d, d);
                const f64 disc = std::max(0.0, de * de + r2MinusE2 * dd);
                t = static_cast<f32>((-de + std::sqrt(disc)) / r2MinusE2);
            }
        } else {
            t = static_cast<f32>(dot(p - linStart, linDir) * linInvLen2);
        }
        return sampleGradientStops(stops, stopCount, def->spread, t);
    }
};

inline PreparedGradient prepareGradient(const GradientDef& def,
                                        const std::vector<GradStop>& allStops,
                                        const Affine2D& devXform,
                                        f64 bx0, f64 by0, f64 bx1, f64 by1) {
    PreparedGradient pg{};
    pg.def = &def;
    pg.stops = (def.stopCount > 0u) ? (allStops.data() + def.stopStart) : nullptr;
    pg.stopCount = def.stopCount;

    Affine2D gradToDev = devXform;
    if (def.units == GradUnits::ObjectBoundingBox) {
        const f64 bw = bx1 - bx0;
        const f64 bh = by1 - by0;
        if (bw <= 1e-9 || bh <= 1e-9) return pg;
        const Affine2D bboxM = Affine2D::mul(Affine2D::translation(bx0, by0), Affine2D::scaling(bw, bh));
        gradToDev = Affine2D::mul(gradToDev, bboxM);
    }
    if (def.hasTransform) {
        gradToDev = Affine2D::mul(gradToDev, def.gradTransform);
    }
    if (!gradToDev.inverse(pg.devToGrad)) return pg;

    if (def.isRadial) {
        if (!(def.r > 1e-9)) return pg;
        const Vec2d c{def.cx, def.cy};
        Vec2d f{def.fx, def.fy};
        Vec2d e = c - f;
        const f64 eLen = length(e);
        if (eLen >= def.r * 0.999) {
            f = c - e * ((def.r * 0.999) / eLen);
            e = c - f;
        }
        pg.focal = f;
        pg.centerToFocal = e;
        pg.invR = 1.0 / def.r;
        const f64 e2 = dot(e, e);
        pg.r2MinusE2 = def.r * def.r - e2;
        pg.concentric = (e2 <= 1e-16 * def.r * def.r);
        pg.valid = (pg.r2MinusE2 > 1e-18);
    } else {
        pg.linStart = {def.x1, def.y1};
        pg.linDir   = {def.x2 - def.x1, def.y2 - def.y1};
        const f64 len2 = dot(pg.linDir, pg.linDir);
        pg.linInvLen2 = (len2 > 1e-18) ? (1.0 / len2) : 0.0;
        pg.valid = true;
    }
    return pg;
}

template <typename RowCallback>
inline void rasterizeEdgesScanline(std::vector<ScanEdge>& edges,
                                   u32 dstW,
                                   u32 dstH,
                                   FillRule fillRule,
                                   bool crispEdges,
                                   bool subpixel3x,
                                   std::vector<const ScanEdge*>& active,
                                   std::vector<Crossing>& crossings,
                                   std::vector<f32>& rowCov,
                                   RowCallback&& emitRow) {
    if (edges.empty() || dstW == 0u || dstH == 0u) return;

    f32 minY = edges[0].top;
    f32 maxY = edges[0].bottom;
    for (const ScanEdge& e : edges) {
        minY = std::min(minY, e.top);
        maxY = std::max(maxY, e.bottom);
    }
    const i32 rowBegin = std::max<i32>(0, static_cast<i32>(std::floor(minY)));
    const i32 rowEnd   = std::min<i32>(static_cast<i32>(dstH), static_cast<i32>(std::ceil(maxY)));
    if (rowBegin >= rowEnd) return;

    std::sort(edges.begin(), edges.end(), [](const ScanEdge& a, const ScanEdge& b) {
        return a.top < b.top;
    });

    if (rowCov.size() < dstW) rowCov.resize(dstW, 0.0f);
    active.clear();
    size_t nextEdge = 0;

    const f32 fDstW = static_cast<f32>(dstW);
    const int vSteps = crispEdges ? 1 : 8;
    const f32 invVSteps = crispEdges ? 1.0f : (1.0f / 8.0f);

    for (i32 row = rowBegin; row < rowEnd; ++row) {
        u32 touchedMin = dstW;
        u32 touchedMax = 0u;
        bool rowCleared = false;

        auto ensureRowCleared = [&]() {
            if (!rowCleared) {
                std::fill_n(rowCov.data(), dstW, 0.0f);
                rowCleared = true;
            }
        };

        for (int k = 0; k < vSteps; ++k) {
            const f32 y = static_cast<f32>(row) + (static_cast<f32>(k) + 0.5f) * invVSteps;
            while (nextEdge < edges.size() && edges[nextEdge].top <= y) {
                if (edges[nextEdge].bottom > y) active.push_back(&edges[nextEdge]);
                ++nextEdge;
            }

            crossings.clear();
            size_t keep = 0;
            for (const ScanEdge* e : active) {
                if (y < e->bottom) {
                    crossings.push_back({e->x + (y - e->top) * e->slope, e->dir});
                    active[keep++] = e;
                }
            }
            active.resize(keep);
            const size_t cn = crossings.size();
            if (cn < 2u) continue;

            if (cn <= 16u) {
                for (size_t i = 1u; i < cn; ++i) {
                    const Crossing key = crossings[i];
                    size_t j = i;
                    while (j > 0u && crossings[j - 1u].x > key.x) {
                        crossings[j] = crossings[j - 1u];
                        --j;
                    }
                    crossings[j] = key;
                }
            } else {
                std::sort(crossings.begin(), crossings.end(), [](const Crossing& a, const Crossing& b) {
                    return a.x < b.x;
                });
            }

            auto emitSpan = [&](f32 x0, f32 x1) {
                if (!(x1 > x0)) return;
                if (crispEdges) {
                    if (subpixel3x) {
                        const i32 lx0 = std::max<i32>(0, static_cast<i32>(std::ceil(x0 * (1.0f / 3.0f) - 0.5f)));
                        const i32 lx1 = std::min<i32>(static_cast<i32>(dstW / 3u), static_cast<i32>(std::ceil(x1 * (1.0f / 3.0f) - 0.5f)));
                        if (lx0 >= lx1) return;
                        ensureRowCleared();
                        const u32 sx0 = static_cast<u32>(lx0) * 3u;
                        const u32 sx1 = static_cast<u32>(lx1) * 3u;
                        for (u32 sx = sx0; sx < sx1; ++sx) rowCov[sx] = 1.0f;
                        touchedMin = std::min(touchedMin, sx0);
                        touchedMax = std::max(touchedMax, sx1);
                    } else {
                        const i32 ix0 = std::max<i32>(0, static_cast<i32>(std::ceil(x0 - 0.5f)));
                        const i32 ix1 = std::min<i32>(static_cast<i32>(dstW), static_cast<i32>(std::ceil(x1 - 0.5f)));
                        if (ix0 >= ix1) return;
                        ensureRowCleared();
                        for (i32 ix = ix0; ix < ix1; ++ix) rowCov[static_cast<u32>(ix)] = 1.0f;
                        touchedMin = std::min(touchedMin, static_cast<u32>(ix0));
                        touchedMax = std::max(touchedMax, static_cast<u32>(ix1));
                    }
                    return;
                }

                const f32 a = std::clamp(x0, 0.0f, fDstW);
                const f32 b = std::clamp(x1, 0.0f, fDstW);
                if (!(b > a)) return;
                ensureRowCleared();
                const u32 i0 = static_cast<u32>(a);
                const u32 i1 = std::min<u32>(dstW, static_cast<u32>(std::ceil(b)));
                if (i0 >= i1) return;
                if (i0 + 1u == i1) {
                    rowCov[i0] += (b - a) * invVSteps;
                } else {
                    rowCov[i0] += (static_cast<f32>(i0 + 1u) - a) * invVSteps;
                    for (u32 i = i0 + 1u; i + 1u < i1; ++i) {
                        rowCov[i] += invVSteps;
                    }
                    rowCov[i1 - 1u] += (b - static_cast<f32>(i1 - 1u)) * invVSteps;
                }
                touchedMin = std::min(touchedMin, i0);
                touchedMax = std::max(touchedMax, i1);
            };

            if (fillRule == FillRule::EvenOdd) {
                for (size_t j = 1u; j < cn; j += 2u) {
                    emitSpan(crossings[j - 1u].x, crossings[j].x);
                }
            } else {
                int winding = 0;
                f32 spanStart = crossings[0].x;
                for (size_t j = 0; j < cn; ++j) {
                    const int prevW = winding;
                    winding += crossings[j].dir;
                    if (prevW == 0 && winding != 0) {
                        spanStart = crossings[j].x;
                    } else if (prevW != 0 && winding == 0) {
                        emitSpan(spanStart, crossings[j].x);
                    }
                }
            }
        }

        if (touchedMin < touchedMax) {
            emitRow(static_cast<u32>(row), touchedMin, touchedMax, rowCov.data());
        }
    }
}

class SvgContext {
public:
    SvgContext(RasterScratch& scratch, u32 w, u32 h, const SvgRasterOptions& opts)
        : s_(scratch), w_(w), h_(h), opts_(opts) {}

    bool render(std::string_view xml, u8* dst, u32 dstStrideBytes) {
        const u32 svgRoot = parseXmlDocument(xml, s_.nodes, s_.attrs, s_.parseStack);
        if (svgRoot == kInvalidU32) return false;

        const XmlNode& rootNode = s_.nodes[svgRoot];

        bool hasViewBox = false;
        f64 vbX = 0.0, vbY = 0.0, vbW = 0.0, vbH = 0.0;
        const std::string_view vbAttr = findAttr(rootNode, s_.attrs, "viewBox");
        if (!vbAttr.empty()) {
            size_t pos = 0;
            if (parseSvgNumber(vbAttr, pos, vbX) && parseSvgNumber(vbAttr, pos, vbY) &&
                parseSvgNumber(vbAttr, pos, vbW) && parseSvgNumber(vbAttr, pos, vbH) &&
                vbW > 0.0 && vbH > 0.0) {
                hasViewBox = true;
            }
        }

        const f64 defaultLogicalW = opts_.subpixel3x ? (static_cast<f64>(w_) / 3.0) : static_cast<f64>(w_);
        const f64 defaultLogicalH = static_cast<f64>(h_);
        f64 svgW = hasViewBox ? vbW : defaultLogicalW;
        f64 svgH = hasViewBox ? vbH : defaultLogicalH;
        {
            f64 v = 0.0; bool pct = false;
            const std::string_view wAttr = findAttr(rootNode, s_.attrs, "width");
            if (!wAttr.empty() && parseLength(wAttr, v, pct) && !pct && v > 0.0) svgW = v;
            const std::string_view hAttr = findAttr(rootNode, s_.attrs, "height");
            if (!hAttr.empty() && parseLength(hAttr, v, pct) && !pct && v > 0.0) svgH = v;
        }
        vbW_ = hasViewBox ? vbW : svgW;
        vbH_ = hasViewBox ? vbH : svgH;

        s_.gradients.clear();
        s_.gradStops.clear();
        s_.clipPaths.clear();
        collectDefs(svgRoot, 0);
        resolveGradientHrefs();

        Affine2D vbM = Affine2D::identity();
        if (hasViewBox) {
            const std::string_view par = trim(findAttr(rootNode, s_.attrs, "preserveAspectRatio"));
            if (iequals(par, "none")) {
                const f64 sx = svgW / vbW;
                const f64 sy = svgH / vbH;
                vbM = Affine2D::mul(Affine2D::scaling(sx, sy), Affine2D::translation(-vbX, -vbY));
            } else {
                const f64 sc = std::min(svgW / vbW, svgH / vbH);
                const f64 tx = (svgW - vbW * sc) * 0.5 - vbX * sc;
                const f64 ty = (svgH - vbH * sc) * 0.5 - vbY * sc;
                vbM = {sc, 0.0, 0.0, sc, tx, ty};
            }
        }

        const f64 devSx = (opts_.scaleX > 0.0f) ? static_cast<f64>(opts_.scaleX)
                                                : (static_cast<f64>(w_) / std::max(1e-6, svgW));
        const f64 devSy = (opts_.scaleY > 0.0f) ? static_cast<f64>(opts_.scaleY)
                                                : (static_cast<f64>(h_) / std::max(1e-6, svgH));

        StyleState rootState{};
        rootState.currentColor = unpackRgba8F(opts_.currentColorRgba8);
        rootState.ctm = Affine2D::mul(
            Affine2D::mul(Affine2D::translation(opts_.offsetX, opts_.offsetY), Affine2D::scaling(devSx, devSy)),
            vbM);

        s_.canvas.assign(static_cast<size_t>(w_) * h_, RgbaF{});

        renderNode(svgRoot, rootState, s_.canvas, nullptr, 0);

        writeOutput(s_.canvas, dst, dstStrideBytes);
        return true;
    }

private:
    const GradientDef* findGradient(std::string_view id) const {
        for (const GradientDef& g : s_.gradients) {
            if (g.id == id) return &g;
        }
        return nullptr;
    }

    u32 findClipPath(std::string_view id) const {
        for (const ClipPathEntry& c : s_.clipPaths) {
            if (c.id == id) return c.nodeIdx;
        }
        return kInvalidU32;
    }

    void collectDefs(u32 nodeIdx, int depth) {
        if (nodeIdx == kInvalidU32 || depth > 64) return;
        const XmlNode& node = s_.nodes[nodeIdx];

        if (node.tag == "radialGradient" || node.tag == "linearGradient") {
            const std::string_view id = findAttr(node, s_.attrs, "id");
            if (!id.empty()) {
                GradientDef g{};
                g.id = id;
                g.isRadial = (node.tag == "radialGradient");

                const std::string_view unitsAttr = findAttr(node, s_.attrs, "gradientUnits");
                if (iequals(trim(unitsAttr), "userSpaceOnUse")) {
                    g.units = GradUnits::UserSpaceOnUse;
                }
                const std::string_view spreadAttr = findAttr(node, s_.attrs, "spreadMethod");
                if (iequals(trim(spreadAttr), "reflect")) g.spread = SpreadMethod::Reflect;
                else if (iequals(trim(spreadAttr), "repeat")) g.spread = SpreadMethod::Repeat;

                const std::string_view gtAttr = findAttr(node, s_.attrs, "gradientTransform");
                if (!gtAttr.empty()) {
                    g.gradTransform = parseTransformList(gtAttr);
                    g.hasTransform = true;
                }
                g.href = findAttr(node, s_.attrs, "href");

                const f64 refW = (g.units == GradUnits::UserSpaceOnUse) ? vbW_ : 1.0;
                const f64 refH = (g.units == GradUnits::UserSpaceOnUse) ? vbH_ : 1.0;
                const f64 refR = (g.units == GradUnits::UserSpaceOnUse) ? (std::hypot(vbW_, vbH_) / std::sqrt(2.0)) : 1.0;

                auto parseGradCoord = [&](std::string_view attrName, f64& dstField, bool& hasFlag, f64 pctRef) {
                    const std::string_view vStr = findAttr(node, s_.attrs, attrName);
                    if (vStr.empty()) return;
                    f64 val = 0.0; bool pct = false;
                    if (parseLength(vStr, val, pct)) {
                        dstField = pct ? (val * pctRef) : val;
                        hasFlag = true;
                    }
                };

                if (g.isRadial) {
                    if (g.units == GradUnits::UserSpaceOnUse) {
                        g.cx = 0.5 * refW; g.cy = 0.5 * refH; g.r = 0.5 * refR;
                    }
                    parseGradCoord("cx", g.cx, g.hasCx, refW);
                    parseGradCoord("cy", g.cy, g.hasCy, refH);
                    parseGradCoord("r",  g.r,  g.hasR,  refR);
                    parseGradCoord("fx", g.fx, g.hasFx, refW);
                    parseGradCoord("fy", g.fy, g.hasFy, refH);
                    if (!g.hasFx) g.fx = g.cx;
                    if (!g.hasFy) g.fy = g.cy;
                } else {
                    if (g.units == GradUnits::UserSpaceOnUse) {
                        g.x1 = 0.0; g.y1 = 0.0; g.x2 = refW; g.y2 = 0.0;
                    }
                    parseGradCoord("x1", g.x1, g.hasX1, refW);
                    parseGradCoord("y1", g.y1, g.hasY1, refH);
                    parseGradCoord("x2", g.x2, g.hasX2, refW);
                    parseGradCoord("y2", g.y2, g.hasY2, refH);
                }

                g.stopStart = static_cast<u32>(s_.gradStops.size());
                f32 lastOff = 0.0f;
                for (u32 c = node.firstChild; c != kInvalidU32; c = s_.nodes[c].nextSibling) {
                    const XmlNode& st = s_.nodes[c];
                    if (st.tag != "stop") continue;
                    GradStop gs{};
                    f64 off = 0.0; bool pct = false;
                    const std::string_view offAttr = findAttr(st, s_.attrs, "offset");
                    if (!offAttr.empty() && parseLength(offAttr, off, pct)) {
                        gs.offset = std::clamp(static_cast<f32>(off), lastOff, 1.0f);
                    } else {
                        gs.offset = lastOff;
                    }
                    lastOff = gs.offset;

                    RgbaF col{0.0f, 0.0f, 0.0f, 1.0f};
                    f32 stopOp = 1.0f;
                    const std::string_view scAttr = findAttr(st, s_.attrs, "stop-color");
                    if (!scAttr.empty()) parseColorValue(scAttr, col);
                    const std::string_view soAttr = findAttr(st, s_.attrs, "stop-opacity");
                    if (!soAttr.empty()) {
                        f64 v = 1.0; bool p = false;
                        if (parseLength(soAttr, v, p)) stopOp = std::clamp(static_cast<f32>(v), 0.0f, 1.0f);
                    }
                    const std::string_view styleAttr = findAttr(st, s_.attrs, "style");
                    if (!styleAttr.empty()) {
                        parseInlineStylePairs(styleAttr, [&](std::string_view k, std::string_view v) {
                            if (iequals(k, "stop-color")) parseColorValue(v, col);
                            else if (iequals(k, "stop-opacity")) {
                                f64 fv = 1.0; bool p = false;
                                if (parseLength(v, fv, p)) stopOp = std::clamp(static_cast<f32>(fv), 0.0f, 1.0f);
                            }
                        });
                    }
                    col.a *= stopOp;
                    gs.color = col;
                    s_.gradStops.push_back(gs);
                }
                g.stopCount = static_cast<u32>(s_.gradStops.size()) - g.stopStart;
                s_.gradients.push_back(g);
            }
            return;
        }

        if (node.tag == "clipPath") {
            const std::string_view id = findAttr(node, s_.attrs, "id");
            if (!id.empty()) s_.clipPaths.push_back({id, nodeIdx});
            return;
        }

        for (u32 c = node.firstChild; c != kInvalidU32; c = s_.nodes[c].nextSibling) {
            collectDefs(c, depth + 1);
        }
    }

    void resolveGradientHrefs() {
        for (GradientDef& g : s_.gradients) {
            if (g.href.empty()) continue;
            std::string_view ref = trim(g.href);
            if (!ref.empty() && ref.front() == '#') ref.remove_prefix(1);
            const GradientDef* src = findGradient(ref);
            if (!src || src == &g) continue;
            if (g.stopCount == 0u) {
                g.stopStart = src->stopStart;
                g.stopCount = src->stopCount;
            }
            if (g.isRadial && src->isRadial) {
                if (!g.hasCx) g.cx = src->cx;
                if (!g.hasCy) g.cy = src->cy;
                if (!g.hasR)  g.r  = src->r;
                if (!g.hasFx) g.fx = g.hasCx ? g.cx : src->fx;
                if (!g.hasFy) g.fy = g.hasCy ? g.cy : src->fy;
            } else if (!g.isRadial && !src->isRadial) {
                if (!g.hasX1) g.x1 = src->x1;
                if (!g.hasY1) g.y1 = src->y1;
                if (!g.hasX2) g.x2 = src->x2;
                if (!g.hasY2) g.y2 = src->y2;
            }
        }
    }

    template <typename Fn>
    static void parseInlineStylePairs(std::string_view style, Fn&& fn) {
        size_t pos = 0;
        while (pos < style.size()) {
            const size_t semi = style.find(';', pos);
            const std::string_view decl = (semi == std::string_view::npos)
                                              ? style.substr(pos)
                                              : style.substr(pos, semi - pos);
            const size_t colon = decl.find(':');
            if (colon != std::string_view::npos) {
                const std::string_view k = trim(decl.substr(0, colon));
                const std::string_view v = trim(decl.substr(colon + 1));
                if (!k.empty() && !v.empty()) fn(k, v);
            }
            if (semi == std::string_view::npos) break;
            pos = semi + 1;
        }
    }

    void applyPresentationProp(StyleState& st, std::string_view k, std::string_view v) const {
        v = trim(v);
        if (v.empty() || iequals(v, "inherit")) return;

        if (k == "fill") {
            parsePaint(v, st.fill);
        } else if (k == "stroke") {
            parsePaint(v, st.stroke);
        } else if (k == "color") {
            parseColorValue(v, st.currentColor);
        } else if (k == "opacity") {
            f64 fv = 1.0; bool pct = false;
            if (parseLength(v, fv, pct)) st.opacity = std::clamp(static_cast<f32>(fv), 0.0f, 1.0f);
        } else if (k == "fill-opacity") {
            f64 fv = 1.0; bool pct = false;
            if (parseLength(v, fv, pct)) st.fillOpacity = std::clamp(static_cast<f32>(fv), 0.0f, 1.0f);
        } else if (k == "stroke-opacity") {
            f64 fv = 1.0; bool pct = false;
            if (parseLength(v, fv, pct)) st.strokeOpacity = std::clamp(static_cast<f32>(fv), 0.0f, 1.0f);
        } else if (k == "stroke-width") {
            f64 fv = 1.0; bool pct = false;
            if (parseLength(v, fv, pct)) st.strokeWidth = std::max(0.0, fv);
        } else if (k == "stroke-miterlimit") {
            f64 fv = 4.0; bool pct = false;
            if (parseLength(v, fv, pct)) st.miterLimit = std::max(1.0, fv);
        } else if (k == "stroke-linecap") {
            if (iequals(v, "round")) st.lineCap = LineCap::Round;
            else if (iequals(v, "square")) st.lineCap = LineCap::Square;
            else if (iequals(v, "butt")) st.lineCap = LineCap::Butt;
        } else if (k == "stroke-linejoin") {
            if (iequals(v, "round")) st.lineJoin = LineJoin::Round;
            else if (iequals(v, "bevel")) st.lineJoin = LineJoin::Bevel;
            else if (iequals(v, "miter")) st.lineJoin = LineJoin::Miter;
        } else if (k == "fill-rule") {
            if (iequals(v, "evenodd")) st.fillRule = FillRule::EvenOdd;
            else if (iequals(v, "nonzero")) st.fillRule = FillRule::NonZero;
        } else if (k == "clip-rule") {
            if (iequals(v, "evenodd")) st.clipRule = FillRule::EvenOdd;
            else if (iequals(v, "nonzero")) st.clipRule = FillRule::NonZero;
        } else if (k == "stroke-dasharray") {
            st.dashCount = 0;
            if (!iequals(v, "none")) {
                size_t p = 0;
                f64 val = 0.0;
                while (st.dashCount < StyleState::kMaxDash && parseSvgNumber(v, p, val)) {
                    st.dashArray[st.dashCount++] = std::max(0.0, val);
                }
            }
        } else if (k == "stroke-dashoffset") {
            f64 fv = 0.0; bool pct = false;
            if (parseLength(v, fv, pct)) st.dashOffset = fv;
        } else if (k == "shape-rendering") {
            if (iequals(v, "crispEdges")) st.crispEdges = true;
            else if (iequals(v, "auto") || iequals(v, "geometricPrecision") || iequals(v, "optimizeSpeed")) {
                st.crispEdges = false;
            }
        }
    }

    StyleState deriveChildState(const XmlNode& node, const StyleState& parent, std::string_view& outClipUrl, bool& outHidden) const {
        StyleState st = parent;
        st.opacity = 1.0f;
        outClipUrl = {};
        outHidden = false;

        std::string_view styleAttr{};
        for (u32 i = 0; i < node.attrCount; ++i) {
            const XmlAttr& a = s_.attrs[node.attrStart + i];
            if (a.name == "transform") {
                st.ctm = Affine2D::mul(st.ctm, parseTransformList(a.value));
            } else if (a.name == "clip-path") {
                parseUrlId(a.value, outClipUrl);
            } else if (a.name == "display" && iequals(trim(a.value), "none")) {
                outHidden = true;
            } else if (a.name == "visibility" && (iequals(trim(a.value), "hidden") || iequals(trim(a.value), "collapse"))) {
                outHidden = true;
            } else if (a.name == "style") {
                styleAttr = a.value;
            } else {
                applyPresentationProp(st, a.name, a.value);
            }
        }
        if (!styleAttr.empty()) {
            parseInlineStylePairs(styleAttr, [&](std::string_view k, std::string_view v) {
                if (iequals(k, "display") && iequals(v, "none")) outHidden = true;
                else if (iequals(k, "visibility") && (iequals(v, "hidden") || iequals(v, "collapse"))) outHidden = true;
                else if (iequals(k, "clip-path")) parseUrlId(v, outClipUrl);
                else applyPresentationProp(st, k, v);
            });
        }
        return st;
    }

    bool extractShapePath(const XmlNode& node, std::vector<PathSeg>& segs) const {
        if (node.tag == "path") {
            const std::string_view d = findAttr(node, s_.attrs, "d");
            if (d.empty()) return false;
            parsePathData(d, segs);
            return !segs.empty();
        }
        if (node.tag == "rect") {
            const f64 x = parseLengthDefault(findAttr(node, s_.attrs, "x"), 0.0);
            const f64 y = parseLengthDefault(findAttr(node, s_.attrs, "y"), 0.0);
            const f64 w = parseLengthDefault(findAttr(node, s_.attrs, "width"), 0.0);
            const f64 h = parseLengthDefault(findAttr(node, s_.attrs, "height"), 0.0);
            const std::string_view rxS = findAttr(node, s_.attrs, "rx");
            const std::string_view ryS = findAttr(node, s_.attrs, "ry");
            f64 rx = rxS.empty() ? -1.0 : parseLengthDefault(rxS, 0.0);
            f64 ry = ryS.empty() ? -1.0 : parseLengthDefault(ryS, 0.0);
            if (rx < 0.0 && ry < 0.0) { rx = 0.0; ry = 0.0; }
            else if (rx < 0.0) rx = ry;
            else if (ry < 0.0) ry = rx;
            buildRectPath(segs, x, y, w, h, rx, ry);
            return !segs.empty();
        }
        if (node.tag == "circle") {
            const f64 cx = parseLengthDefault(findAttr(node, s_.attrs, "cx"), 0.0);
            const f64 cy = parseLengthDefault(findAttr(node, s_.attrs, "cy"), 0.0);
            const f64 r  = parseLengthDefault(findAttr(node, s_.attrs, "r"),  0.0);
            buildEllipsePath(segs, cx, cy, r, r);
            return !segs.empty();
        }
        if (node.tag == "ellipse") {
            const f64 cx = parseLengthDefault(findAttr(node, s_.attrs, "cx"), 0.0);
            const f64 cy = parseLengthDefault(findAttr(node, s_.attrs, "cy"), 0.0);
            const f64 rx = parseLengthDefault(findAttr(node, s_.attrs, "rx"), 0.0);
            const f64 ry = parseLengthDefault(findAttr(node, s_.attrs, "ry"), 0.0);
            buildEllipsePath(segs, cx, cy, rx, ry);
            return !segs.empty();
        }
        if (node.tag == "line") {
            const f64 x1 = parseLengthDefault(findAttr(node, s_.attrs, "x1"), 0.0);
            const f64 y1 = parseLengthDefault(findAttr(node, s_.attrs, "y1"), 0.0);
            const f64 x2 = parseLengthDefault(findAttr(node, s_.attrs, "x2"), 0.0);
            const f64 y2 = parseLengthDefault(findAttr(node, s_.attrs, "y2"), 0.0);
            segs.clear();
            segs.push_back({PathSeg::Kind::MoveTo, {x1, y1}, {}, {}});
            segs.push_back({PathSeg::Kind::LineTo, {x2, y2}, {}, {}});
            return true;
        }
        if (node.tag == "polyline" || node.tag == "polygon") {
            const std::string_view pts = findAttr(node, s_.attrs, "points");
            if (pts.empty()) return false;
            buildPolyPointsPath(segs, pts, node.tag == "polygon");
            return !segs.empty();
        }
        return false;
    }

    void buildClipMask(u32 clipNodeIdx,
                       const StyleState& baseState,
                       const std::vector<f32>* parentMask,
                       std::vector<f32>& outMask) {
        outMask.assign(static_cast<size_t>(w_) * h_, 0.0f);
        const XmlNode& clipNode = s_.nodes[clipNodeIdx];
        Affine2D clipCtm = baseState.ctm;
        const std::string_view tr = findAttr(clipNode, s_.attrs, "transform");
        if (!tr.empty()) clipCtm = Affine2D::mul(clipCtm, parseTransformList(tr));

        for (u32 c = clipNode.firstChild; c != kInvalidU32; c = s_.nodes[c].nextSibling) {
            const XmlNode& child = s_.nodes[c];
            if (!extractShapePath(child, s_.segs)) continue;
            std::string_view dummyClip{};
            bool hidden = false;
            StyleState cst = baseState;
            cst.ctm = clipCtm;
            cst = deriveChildState(child, cst, dummyClip, hidden);
            if (hidden) continue;

            const f64 maxScale = std::max(1.0, cst.ctm.maxAxisScale());
            flattenPathToSpans(s_.segs, 0.08 / maxScale, s_.polyPts, s_.polySpans);
            s_.edges.clear();
            for (const PolySpan& sp : s_.polySpans) {
                addPolygonEdges(s_.polyPts.data() + sp.offset, sp.count, cst.ctm, s_.edges);
            }
            rasterizeEdgesScanline(
                s_.edges, w_, h_, cst.clipRule, cst.crispEdges, opts_.subpixel3x,
                s_.activeEdges, s_.crossings, s_.rowCov,
                [&](u32 y, u32 x0, u32 x1, const f32* cov) {
                    f32* row = outMask.data() + static_cast<size_t>(y) * w_;
                    for (u32 x = x0; x < x1; ++x) {
                        row[x] = 1.0f - (1.0f - row[x]) * (1.0f - cov[x]);
                    }
                });
        }

        if (parentMask) {
            for (size_t i = 0; i < outMask.size(); ++i) {
                outMask[i] *= (*parentMask)[i];
            }
        }
    }

    void compositeEdges(const Paint& paint,
                        f32 alphaMul,
                        FillRule fillRule,
                        bool crispEdges,
                        const Affine2D& devXform,
                        f64 bx0, f64 by0, f64 bx1, f64 by1,
                        const StyleState& st,
                        std::vector<RgbaF>& target,
                        const std::vector<f32>* clipMask) {
        if (s_.edges.empty() || paint.kind == PaintKind::None || !(alphaMul > 0.0f)) return;

        if (paint.kind == PaintKind::Url) {
            const GradientDef* gdef = findGradient(paint.urlId);
            if (!gdef) return;
            const PreparedGradient grad = prepareGradient(*gdef, s_.gradStops, devXform, bx0, by0, bx1, by1);
            if (!grad.valid) return;

            rasterizeEdgesScanline(
                s_.edges, w_, h_, fillRule, crispEdges, opts_.subpixel3x,
                s_.activeEdges, s_.crossings, s_.rowCov,
                [&](u32 y, u32 x0, u32 x1, const f32* cov) {
                    RgbaF* row = target.data() + static_cast<size_t>(y) * w_;
                    const f32* clipRow = clipMask ? (clipMask->data() + static_cast<size_t>(y) * w_) : nullptr;
                    const f64 py = static_cast<f64>(y) + 0.5;
                    for (u32 x = x0; x < x1; ++x) {
                        f32 c = cov[x];
                        if (clipRow) c *= clipRow[x];
                        if (!(c > 0.0f)) continue;
                        const RgbaF gc = grad.sample(static_cast<f64>(x) + 0.5, py);
                        const f32 sa = std::clamp(gc.a * alphaMul * c, 0.0f, 1.0f);
                        const f32 inv = 1.0f - sa;
                        RgbaF& d = row[x];
                        d.r = gc.r * sa + d.r * inv;
                        d.g = gc.g * sa + d.g * inv;
                        d.b = gc.b * sa + d.b * inv;
                        d.a = sa        + d.a * inv;
                    }
                });
            return;
        }

        const RgbaF solid = (paint.kind == PaintKind::CurrentColor) ? st.currentColor : paint.color;
        const f32 baseA = solid.a * alphaMul;
        if (!(baseA > 0.0f)) return;

        rasterizeEdgesScanline(
            s_.edges, w_, h_, fillRule, crispEdges, opts_.subpixel3x,
            s_.activeEdges, s_.crossings, s_.rowCov,
            [&](u32 y, u32 x0, u32 x1, const f32* cov) {
                RgbaF* row = target.data() + static_cast<size_t>(y) * w_;
                const f32* clipRow = clipMask ? (clipMask->data() + static_cast<size_t>(y) * w_) : nullptr;
                for (u32 x = x0; x < x1; ++x) {
                    f32 c = cov[x];
                    if (clipRow) c *= clipRow[x];
                    if (!(c > 0.0f)) continue;
                    const f32 sa = std::clamp(baseA * c, 0.0f, 1.0f);
                    const f32 inv = 1.0f - sa;
                    RgbaF& d = row[x];
                    d.r = solid.r * sa + d.r * inv;
                    d.g = solid.g * sa + d.g * inv;
                    d.b = solid.b * sa + d.b * inv;
                    d.a = sa           + d.a * inv;
                }
            });
    }

    void renderNode(u32 nodeIdx,
                    const StyleState& parentState,
                    std::vector<RgbaF>& target,
                    const std::vector<f32>* clipMask,
                    int depth) {
        if (nodeIdx == kInvalidU32 || depth > 64) return;
        const XmlNode& node = s_.nodes[nodeIdx];

        if (node.tag == "defs" || node.tag == "clipPath" ||
            node.tag == "radialGradient" || node.tag == "linearGradient" ||
            node.tag == "stop" || node.tag == "title" || node.tag == "desc" || node.tag == "metadata") {
            return;
        }

        std::string_view clipUrl{};
        bool hidden = false;
        const StyleState st = deriveChildState(node, parentState, clipUrl, hidden);
        if (hidden || !(st.opacity > 0.0f)) return;

        std::vector<f32> localClip;
        const std::vector<f32>* activeClip = clipMask;
        if (!clipUrl.empty()) {
            const u32 clipIdx = findClipPath(clipUrl);
            if (clipIdx != kInvalidU32) {
                buildClipMask(clipIdx, st, clipMask, localClip);
                activeClip = &localClip;
            }
        }

        if (node.tag == "svg" || node.tag == "g") {
            const bool isolate = (st.opacity < 0.9999f);
            std::vector<RgbaF> groupBuf;
            if (isolate) groupBuf.assign(static_cast<size_t>(w_) * h_, RgbaF{});
            std::vector<RgbaF>& childTarget = isolate ? groupBuf : target;

            for (u32 c = node.firstChild; c != kInvalidU32; c = s_.nodes[c].nextSibling) {
                renderNode(c, st, childTarget, activeClip, depth + 1);
            }

            if (isolate) {
                const f32 op = st.opacity;
                for (size_t i = 0; i < target.size(); ++i) {
                    const RgbaF& src = groupBuf[i];
                    if (!(src.a > 0.0f)) continue;
                    const f32 sa = std::clamp(src.a * op, 0.0f, 1.0f);
                    const f32 inv = 1.0f - sa;
                    RgbaF& d = target[i];
                    d.r = src.r * op + d.r * inv;
                    d.g = src.g * op + d.g * inv;
                    d.b = src.b * op + d.b * inv;
                    d.a = sa         + d.a * inv;
                }
            }
            return;
        }

        if (!extractShapePath(node, s_.segs)) return;

        const bool doFill = (st.fill.kind != PaintKind::None && st.fillOpacity > 0.0f);
        const bool doStroke = (st.stroke.kind != PaintKind::None && st.strokeWidth > 0.0 && st.strokeOpacity > 0.0f);
        if (!doFill && !doStroke) return;

        const f64 maxScale = std::max(1.0, st.ctm.maxAxisScale());
        const f64 flatTol  = 0.08 / maxScale;
        flattenPathToSpans(s_.segs, flatTol, s_.polyPts, s_.polySpans);

        f64 bx0 = 0.0, by0 = 0.0, bx1 = 0.0, by1 = 0.0;
        if (st.fill.kind == PaintKind::Url || st.stroke.kind == PaintKind::Url) {
            computePointsBBox(s_.polyPts, bx0, by0, bx1, by1);
        }

        const bool isolateShape = (doFill && doStroke && st.opacity < 0.9999f);
        std::vector<RgbaF> shapeBuf;
        if (isolateShape) shapeBuf.assign(static_cast<size_t>(w_) * h_, RgbaF{});
        std::vector<RgbaF>& drawTarget = isolateShape ? shapeBuf : target;
        const f32 elemOp = isolateShape ? 1.0f : st.opacity;

        if (doFill) {
            s_.edges.clear();
            for (const PolySpan& sp : s_.polySpans) {
                addPolygonEdges(s_.polyPts.data() + sp.offset, sp.count, st.ctm, s_.edges);
            }
            compositeEdges(st.fill, st.fillOpacity * elemOp, st.fillRule, st.crispEdges,
                           st.ctm, bx0, by0, bx1, by1, st, drawTarget, activeClip);
        }

        if (doStroke) {
            const std::vector<Vec2d>* spPts = &s_.polyPts;
            const std::vector<PolySpan>* spList = &s_.polySpans;
            if (st.dashCount > 0u) {
                applyDashPattern(s_.polyPts, s_.polySpans, st.dashArray.data(), st.dashCount, st.dashOffset,
                                 s_.dedupPts, s_.curDashPts, s_.dashedPts, s_.dashedSpans);
                spPts = &s_.dashedPts;
                spList = &s_.dashedSpans;
            }
            buildStrokeEdges(*spPts, *spList, st.strokeWidth, st.lineCap, st.lineJoin, st.miterLimit,
                             st.ctm, maxScale, s_.dedupPts, s_.strokeTmp, s_.edges);
            compositeEdges(st.stroke, st.strokeOpacity * elemOp, FillRule::NonZero, st.crispEdges,
                           st.ctm, bx0, by0, bx1, by1, st, drawTarget, activeClip);
        }

        if (isolateShape) {
            const f32 op = st.opacity;
            for (size_t i = 0; i < target.size(); ++i) {
                const RgbaF& src = shapeBuf[i];
                if (!(src.a > 0.0f)) continue;
                const f32 sa = std::clamp(src.a * op, 0.0f, 1.0f);
                const f32 inv = 1.0f - sa;
                RgbaF& d = target[i];
                d.r = src.r * op + d.r * inv;
                d.g = src.g * op + d.g * inv;
                d.b = src.b * op + d.b * inv;
                d.a = sa         + d.a * inv;
            }
        }
    }

    void writeOutput(const std::vector<RgbaF>& canvas, u8* dst, u32 dstStrideBytes) const {
        auto toU8 = [](f32 v) -> u8 {
            return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
        };
        for (u32 y = 0; y < h_; ++y) {
            const RgbaF* srcRow = canvas.data() + static_cast<size_t>(y) * w_;
            u8* outRow = dst + static_cast<size_t>(y) * dstStrideBytes;
            if (opts_.format == SvgPixelFormat::PremulBgra8) {
                for (u32 x = 0; x < w_; ++x) {
                    const RgbaF& p = srcRow[x];
                    const u8 a = toU8(p.a);
                    outRow[x * 4u + 0u] = std::min(a, toU8(p.b));
                    outRow[x * 4u + 1u] = std::min(a, toU8(p.g));
                    outRow[x * 4u + 2u] = std::min(a, toU8(p.r));
                    outRow[x * 4u + 3u] = a;
                }
            } else if (opts_.format == SvgPixelFormat::PremulRgba8) {
                for (u32 x = 0; x < w_; ++x) {
                    const RgbaF& p = srcRow[x];
                    const u8 a = toU8(p.a);
                    outRow[x * 4u + 0u] = std::min(a, toU8(p.r));
                    outRow[x * 4u + 1u] = std::min(a, toU8(p.g));
                    outRow[x * 4u + 2u] = std::min(a, toU8(p.b));
                    outRow[x * 4u + 3u] = a;
                }
            } else {
                for (u32 x = 0; x < w_; ++x) {
                    const RgbaF& p = srcRow[x];
                    if (p.a <= 1e-6f) {
                        outRow[x * 4u + 0u] = 0;
                        outRow[x * 4u + 1u] = 0;
                        outRow[x * 4u + 2u] = 0;
                        outRow[x * 4u + 3u] = 0;
                    } else {
                        const f32 invA = 1.0f / p.a;
                        outRow[x * 4u + 0u] = toU8(p.r * invA);
                        outRow[x * 4u + 1u] = toU8(p.g * invA);
                        outRow[x * 4u + 2u] = toU8(p.b * invA);
                        outRow[x * 4u + 3u] = toU8(p.a);
                    }
                }
            }
        }
    }

    RasterScratch&          s_;
    u32                     w_   = 0;
    u32                     h_   = 0;
    f64                     vbW_ = 1.0;
    f64                     vbH_ = 1.0;
    const SvgRasterOptions& opts_;
};

} // namespace svg_detail

using SvgRasterScratch = svg_detail::RasterScratch;

inline bool rasterizeSvg(std::string_view svgXml,
                         u8* dst,
                         u32 dstWidth,
                         u32 dstHeight,
                         u32 dstStrideBytes,
                         SvgRasterScratch& scratch,
                         const SvgRasterOptions& opts = {}) {
    if (svgXml.empty() || !dst || dstWidth == 0u || dstHeight == 0u) return false;
    if (dstStrideBytes < dstWidth * 4u) return false;
    svg_detail::SvgContext ctx(scratch, dstWidth, dstHeight, opts);
    return ctx.render(svgXml, dst, dstStrideBytes);
}

inline bool rasterizeSvg(std::string_view svgXml,
                         u8* dst,
                         u32 dstWidth,
                         u32 dstHeight,
                         u32 dstStrideBytes,
                         const SvgRasterOptions& opts = {}) {
    SvgRasterScratch scratch;
    return rasterizeSvg(svgXml, dst, dstWidth, dstHeight, dstStrideBytes, scratch, opts);
}

} // namespace frame::ui
