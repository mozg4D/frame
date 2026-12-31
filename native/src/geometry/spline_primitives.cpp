#include "geometry/spline_primitives.hpp"
#include "core/rounding.hpp"

#include "core/math.hpp"
#include "geometry/frame_font_data.hpp"
#include "geometry/spline_font_pack.hpp"
#include "geometry/spline_font.hpp"
#include <atomic>
#include "geometry/spline_sampling.hpp"
#include "io/gzip_codec.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace frame::spline_primitives {
namespace {

constexpr f64 kTwoPi = 2.0 * kPiD;
constexpr f64 kCircleKappa = 0.5522847498307936; // 4/3 * tan(pi/8)

inline std::string base36Id(char prefix, u32 n) {
    static constexpr char kDigits[] = "0123456789abcdefghijklmnopqrstuvwxyz";
    char buf[16];
    size_t pos = sizeof(buf);
    if (n == 0u) {
        buf[--pos] = '0';
    } else {
        while (n > 0u) {
            buf[--pos] = kDigits[n % 36u];
            n /= 36u;
        }
    }
    buf[--pos] = prefix;
    return std::string(buf + pos, sizeof(buf) - pos);
}

struct CageBuilder {
    BuiltPrimitive out;

    const u32 capacity;
    CageBuilder(f64 approxAngle, u32 spans) : capacity(spans) {
        out.cage.version = 2;
        out.cage.nextId = 1u;
        const f64 a = (std::isfinite(approxAngle) && approxAngle != 0.0) ? roundTiesUp(approxAngle) : 10.0;
        const f64 clamped = std::max(1.0, (a != 0.0) ? a : 10.0);
        out.cage.approxAngle = clamped;
    }

    void reserve(size_t vertices, size_t segments) {
        out.cage.vertices.reserve(vertices);
        out.cage.segments.reserve(segments);
        out.vertexIdNums.reserve(vertices);
        out.segmentIdNums.reserve(segments);
    }

    u32 addSeq(bool closed, size_t spans = 0) {
        const u32 num = out.cage.nextId++;
        const u32 idx = static_cast<u32>(out.cage.sequences.size());
        SplineSequence seq{};
        seq.id = base36Id('q', num);
        seq.closed = closed;
        seq.segments.reserve(spans);
        seq.first = kInvalidU32;
        out.cage.sequences.push_back(std::move(seq));
        out.sequenceIdNums.push_back(num);
        return idx;
    }

    u32 addVertex(const Vec3d& p) {
        const u32 num = out.cage.nextId++;
        const u32 idx = static_cast<u32>(out.cage.vertices.size());
        out.cage.vertices.push_back({base36Id('v', num), {canonicalZero(p.x), canonicalZero(p.y), canonicalZero(p.z)}});
        out.vertexIdNums.push_back(num);
        return idx;
    }

    u32 addSegment(u32 seqIdx, u32 a, u32 b, const Vec3d& ha, const Vec3d& hb, bool markSoft = false) {
        const u32 num = out.cage.nextId++;
        const u32 idx = static_cast<u32>(out.cage.segments.size());
        auto& seq = out.cage.sequences[seqIdx];
        SplineSegment seg{};
        seg.id = base36Id('s', num);
        seg.a = a;
        seg.b = b;
        seg.ha = {canonicalZero(ha.x), canonicalZero(ha.y), canonicalZero(ha.z)};
        seg.hb = {canonicalZero(hb.x), canonicalZero(hb.y), canonicalZero(hb.z)};
        seg.sequence = seq.id;
        if (markSoft) {
            seg.hasSoft = true;
            seg.soft = true;
        }
        seq.segments.push_back(idx);
        if (seq.first == kInvalidU32) seq.first = a;
        out.cage.segments.push_back(std::move(seg));
        out.segmentIdNums.push_back(num);
        return idx;
    }

    // Matches index.html $e(data, pts, handles)
    void addClosedPolygon(const std::vector<Vec3d>& pts, const std::vector<std::array<Vec3d, 2>>* handles = nullptr) {
        const u32 seq = addSeq(true, pts.size());
        const u32 first = static_cast<u32>(out.cage.vertices.size());
        for (const auto& p : pts) addVertex(p);
        for (u32 i = 0; i < pts.size(); ++i) {
            const Vec3d ha = handles ? (*handles)[i][0] : Vec3d{};
            const Vec3d hb = handles ? (*handles)[i][1] : Vec3d{};
            addSegment(seq, first + i, i + 1u == pts.size() ? first : first + i + 1u, ha, hb, handles != nullptr);
        }
    }

    struct Cubic {
        Vec3d p[4]{};
        bool soft = false;
    };

    // Fit each tooth once. Emit rotated controls directly into the cage so
    // memory and fitting work never include a second copy of the outline.
    bool addClosedCubics(const std::vector<Cubic>& cubics, u32 repeats = 1) {
        if (cubics.size() > (capacity - 4u) / repeats) return false;
        const size_t spans = repeats * cubics.size();
        if (out.cage.vertices.empty()) reserve(spans + 4, spans + 4); // room for the bore
        const u32 seq = addSeq(true, spans);
        const u32 first = addVertex(cubics[0].p[0]);
        u32 prev = first;
        const f64 step = kTwoPi / repeats;
        for (u32 r = 0; r < repeats; ++r) {
            const f64 co = std::cos(r * step), si = std::sin(r * step);
            auto rotate = [&](Vec3d p) -> Vec3d { return {co * p.x - si * p.y, si * p.x + co * p.y, p.z}; };
            for (const auto& c : cubics) {
                const u32 next = (r + 1u == repeats && &c == &cubics.back()) ? first : addVertex(rotate(c.p[3]));
                addSegment(seq, prev, next, rotate(c.p[1] - c.p[0]), rotate(c.p[2] - c.p[3]), c.soft);
                prev = next;
            }
        }
        return true;
    }
};

// Matches index.html _e(radius, a0, a1)
CageBuilder::Cubic arcCubic(f64 r, f64 a0, f64 a1) {
    const f64 span = a1 - a0;
    const f64 s = (4.0 / 3.0) * std::tan(span * 0.25) * r;
    const f64 c0 = std::cos(a0), s0 = std::sin(a0);
    const f64 c1 = std::cos(a1), s1 = std::sin(a1);
    const Vec3d p0{r * c0, r * s0, 0.0};
    const Vec3d p3{r * c1, r * s1, 0.0};
    CageBuilder::Cubic out{};
    out.p[0] = p0;
    out.p[1] = {p0.x - s0 * s, p0.y + c0 * s, 0.0};
    out.p[2] = {p3.x + s1 * s, p3.y - c1 * s, 0.0};
    out.p[3] = p3;
    out.soft = true;
    return out;
}

// Matches index.html We(data, boreDiameter)
void addBoreLoop(CageBuilder& cb, f64 boreDiameter) {
    const f64 raw = std::isfinite(boreDiameter) ? boreDiameter : 0.0;
    const f64 r = 0.5 * std::max(0.0, raw);
    if (r <= 1e-9) return;
    std::vector<CageBuilder::Cubic> arcs;
    arcs.reserve(4);
    for (int i = 0; i < 4; ++i) {
        arcs.push_back(arcCubic(r, static_cast<f64>(i) * kPiD * 0.5, static_cast<f64>(i + 1) * kPiD * 0.5));
    }
    cb.addClosedCubics(arcs);
}

// Position and first two derivatives of a planar cubic.
struct Jet2D {
    Vec2d p{};
    Vec2d d{};
    Vec2d dd{};
};

Jet2D evalJet2D(const std::array<Vec2d, 4>& cp, f64 t) {
    const f64 s = 1.0 - t;
    const f64 s2 = s * s, t2 = t * t;
    const Vec2d p = {
        s2 * s * cp[0].x + 3.0 * s2 * t * cp[1].x + 3.0 * s * t2 * cp[2].x + t2 * t * cp[3].x,
        s2 * s * cp[0].y + 3.0 * s2 * t * cp[1].y + 3.0 * s * t2 * cp[2].y + t2 * t * cp[3].y,
    };
    const Vec2d d = {
        3.0 * (s2 * (cp[1].x - cp[0].x) + 2.0 * s * t * (cp[2].x - cp[1].x) + t2 * (cp[3].x - cp[2].x)),
        3.0 * (s2 * (cp[1].y - cp[0].y) + 2.0 * s * t * (cp[2].y - cp[1].y) + t2 * (cp[3].y - cp[2].y)),
    };
    const Vec2d dd = {
        6.0 * (s * (cp[2].x - 2.0 * cp[1].x + cp[0].x) + t * (cp[3].x - 2.0 * cp[2].x + cp[1].x)),
        6.0 * (s * (cp[2].y - 2.0 * cp[1].y + cp[0].y) + t * (cp[3].y - 2.0 * cp[2].y + cp[1].y)),
    };
    return {p, d, dd};
}

// Verbatim port of index.html fitPulleyFlank(points, startTangent, endTangent)
std::array<Vec2d, 4> fitPulleyFlank(const std::vector<Vec2d>& points, Vec2d startTangent, Vec2d endTangent) {
    const Vec2d start = points.front();
    const Vec2d end = points.back();
    std::vector<f64> lengths;
    lengths.reserve(points.size());
    lengths.push_back(0.0);
    for (size_t i = 1; i < points.size(); ++i) {
        lengths.push_back(lengths.back() + std::hypot(points[i].x - points[i - 1].x, points[i].y - points[i - 1].y));
    }
    const f64 total = lengths.back();
    const f64 chord = std::hypot(end.x - start.x, end.y - start.y);
    if (total <= 1e-9) return {start, start, end, end};

    std::vector<f64> parameters(points.size());
    for (size_t i = 0; i < points.size(); ++i) parameters[i] = lengths[i] / total;
    std::array<Vec2d, 4> best{};
    f64 bestError = std::numeric_limits<f64>::infinity();

    for (int iteration = 0; iteration < 6; ++iteration) {
        f64 aa = 0.0, ab = 0.0, bb = 0.0, ar = 0.0, br = 0.0;
        for (size_t i = 0; i < points.size(); ++i) {
            const f64 t = parameters[i];
            const f64 s = 1.0 - t;
            const f64 u = 3.0 * s * s * t;
            const f64 v = 3.0 * s * t * t;
            const f64 w0 = s * s * s + u;
            const f64 w1 = v + t * t * t;

            const f64 ax = u * startTangent.x, bx = -v * endTangent.x;
            const f64 rx = points[i].x - w0 * start.x - w1 * end.x;
            aa += ax * ax; ab += ax * bx; bb += bx * bx; ar += ax * rx; br += bx * rx;

            const f64 ay = u * startTangent.y, by = -v * endTangent.y;
            const f64 ry = points[i].y - w0 * start.y - w1 * end.y;
            aa += ay * ay; ab += ay * by; bb += by * by; ar += ay * ry; br += by * ry;
        }
        const f64 det = aa * bb - ab * ab;
        const f64 minimum = std::max(1e-9, 1e-6 * chord);
        f64 a = chord / 3.0, b = chord / 3.0;
        if (std::abs(det) > 1e-12) {
            a = (ar * bb - br * ab) / det;
            b = (aa * br - ab * ar) / det;
        }
        if (a < minimum || b < minimum || a > 2.0 * total || b > 2.0 * total) {
            a = b = chord / 3.0;
        }
        const std::array<Vec2d, 4> curve = {
            start,
            {start.x + a * startTangent.x, start.y + a * startTangent.y},
            {end.x - b * endTangent.x, end.y - b * endTangent.y},
            end,
        };
        std::vector<f64> next;
        next.reserve(points.size());
        next.push_back(0.0);
        f64 error = 0.0;
        bool monotone = true;
        for (size_t i = 1; i + 1 < points.size(); ++i) {
            const f64 t = parameters[i];
            const Jet2D j = evalJet2D(curve, t);
            const f64 dx = j.p.x - points[i].x;
            const f64 dy = j.p.y - points[i].y;
            error = std::max(error, dx * dx + dy * dy);
            const f64 denom = j.d.x * j.d.x + j.d.y * j.d.y + dx * j.dd.x + dy * j.dd.y;
            const f64 val = (std::abs(denom) > 1e-12) ? (t - (dx * j.d.x + dy * j.d.y) / denom) : t;
            const f64 cand = std::max(0.0, std::min(1.0, val));
            if (cand <= next.back() + 1e-7) monotone = false;
            next.push_back(cand);
        }
        if (error < bestError) {
            best = curve;
            bestError = error;
        }
        if (!monotone) break;
        next.push_back(1.0);
        parameters = std::move(next);
    }
    return best;
}

// Verbatim Je pulley tables from index.html L8095-8155
struct PulleySpec {
    f64 pitch;
    f64 pld;
    const Vec2d* points;
    size_t count;
};

static constexpr Vec2d kGt2Pts[] = {
    {-.747183, 0}, {-.648009, .037218}, {-.598311, .130528}, {-.578605, .238423}, {-.547291, .343077},
    {-.504797, .443762}, {-.451556, .53975}, {-.358229, .636924}, {-.2484, .707276}, {-.127259, .750044},
    {0, .76447}, {.127259, .750044}, {.2484, .707276}, {.358229, .636924}, {.451556, .53975},
    {.504649, .443762}, {.547158, .343077}, {.578556, .238423}, {.598311, .130528}, {.647876, .037218},
    {.747183, 0}
};
static constexpr Vec2d kGt3Pts[] = {
    {-1.155171, 0}, {-1.065317, .016448}, {-.989057, .062001}, {-.93297, .130969}, {-.90364, .217664},
    {-.863705, .408181}, {-.800056, .591388}, {-.713587, .765004}, {-.60519, .926747},
    {-.469751, 1.032548}, {-.320719, 1.108119}, {-.162625, 1.153462}, {0, 1.168577}, {.162625, 1.153462},
    {.320719, 1.108119}, {.469751, 1.032548}, {.60519, .926747}, {.713587, .765004}, {.800056, .591388},
    {.863705, .408181}, {.90364, .217664}, {.932921, .130969}, {.988924, .062001}, {1.065168, .016448},
    {1.155171, 0}
};
static constexpr Vec2d kGt5Pts[] = {
    {-1.975908, 0}, {-1.797959, .03212}, {-1.646634, .121224}, {-1.534534, .256431}, {-1.474258, .426861},
    {-1.446911, .570808}, {-1.411774, .712722}, {-1.368964, .852287}, {-1.318597, .989189},
    {-1.260788, 1.123115}, {-1.195654, 1.25375}, {-1.12331, 1.380781}, {-1.043869, 1.503892},
    {-.935264, 1.612278}, {-.817959, 1.706414}, {-.693181, 1.786237}, {-.562151, 1.851687},
    {-.426095, 1.9027}, {-.286235, 1.939214}, {-.143795, 1.961168}, {0, 1.9685}, {.143796, 1.961168},
    {.286235, 1.939214}, {.426095, 1.9027}, {.562151, 1.851687}, {.693181, 1.786237}, {.817959, 1.706414},
    {.935263, 1.612278}, {1.043869, 1.503892}, {1.123207, 1.380781}, {1.195509, 1.25375},
    {1.26065, 1.123115}, {1.318507, .989189}, {1.368956, .852287}, {1.411872, .712722},
    {1.447132, .570808}, {1.474611, .426861}, {1.534583, .256431}, {1.646678, .121223},
    {1.798064, .03212}, {1.975908, 0}
};
static constexpr Vec2d kH3mPts[] = {
    {-1.135062, 0}, {-1.048323, .015484}, {-.974284, .058517}, {-.919162, .123974}, {-.889176, .206728},
    {-.81721, .579614}, {-.800806, .653232}, {-.778384, .72416}, {-.750244, .792137}, {-.716685, .856903},
    {-.678005, .918199}, {-.634505, .975764}, {-.586483, 1.029338}, {-.534238, 1.078662},
    {-.47807, 1.123476}, {-.418278, 1.16352}, {-.355162, 1.198533}, {-.289019, 1.228257},
    {-.22015, 1.25243}, {-.148854, 1.270793}, {-.07543, 1.283087}, {-176e-6, 1.28905},
    {.075081, 1.283145}, {.148515, 1.270895}, {.219827, 1.252561}, {.288716, 1.228406},
    {.354879, 1.19869}, {.418018, 1.163675}, {.477831, 1.123623}, {.534017, 1.078795},
    {.586276, 1.029452}, {.634307, .975857}, {.677809, .91827}, {.716481, .856953}, {.750022, .792167},
    {.778133, .724174}, {.800511, .653236}, {.816857, .579614}, {.888471, .206728}, {.919014, .123974},
    {.974328, .058517}, {1.048362, .015484}, {1.135062, 0}
};
static constexpr Vec2d kH5mPts[] = {
    {-1.89036, 0}, {-1.741168, .02669}, {-1.61387, .100806}, {-1.518984, .21342}, {-1.467026, .3556},
    {-1.427162, .960967}, {-1.398568, 1.089602}, {-1.359437, 1.213531}, {-1.310296, 1.332296},
    {-1.251672, 1.445441}, {-1.184092, 1.552509}, {-1.108081, 1.653042}, {-1.024167, 1.746585},
    {-.932877, 1.832681}, {-.834736, 1.910872}, {-.730271, 1.980701}, {-.62001, 2.041713},
    {-.504478, 2.09345}, {-.384202, 2.135455}, {-.259708, 2.167271}, {-.131524, 2.188443},
    {-176e-6, 2.198511}, {.131296, 2.188504}, {.259588, 2.167387}, {.384174, 2.135616},
    {.504527, 2.093648}, {.620123, 2.04194}, {.730433, 1.980949}, {.834934, 1.911132},
    {.933097, 1.832945}, {1.024398, 1.746846}, {1.108311, 1.653291}, {1.184308, 1.552736},
    {1.251865, 1.445639}, {1.310455, 1.332457}, {1.359552, 1.213647}, {1.39863, 1.089664},
    {1.427162, .960967}, {1.467026, .3556}, {1.518984, .21342}, {1.61387, .100806}, {1.741168, .02669},
    {1.89036, 0}
};

PulleySpec lookupPulley(std::string_view name) {
    if (name == "GT3") return {3.0, 0.381, kGt3Pts, std::size(kGt3Pts)};
    if (name == "GT5") return {5.0, 0.5715, kGt5Pts, std::size(kGt5Pts)};
    if (name == "H3M") return {3.0, 0.381, kH3mPts, std::size(kH3mPts)};
    if (name == "H5M") return {5.0, 0.5715, kH5mPts, std::size(kH5mPts)};
    return {2.0, 0.254, kGt2Pts, std::size(kGt2Pts)};
}

using spline_font::FontContourVertex;
using spline_font::FontGlyph;

bool inflateFontPage(const font_pack::Entry& entry, std::vector<u8>& bytes, font_pack::Page& page) {
    bytes.clear();
    return io::rawDeflateDecompress(entry.compressed, bytes, entry.size) &&
           bytes.size()==entry.size && io::crc32(bytes)==entry.crc && page.open(bytes);
}

void assignGlyph(FontGlyph& g, u32 cp, const font_pack::Glyph& input) {
    namespace ef = frame::parametric::embedded_font;
    const f64 scale = 100.0 / (font_pack::height[input.face] * 32);
    g.contours.clear();
    g.codepoint = cp;
    g.advance = input.advance * (32 * scale);
    const f64 originX = -g.advance * 0.5;
    const f64 originY = ef::kBaseline;
    g.contours.reserve(input.ends.size());
    size_t start = 0;
    for (const u32 end : input.ends) {
        auto& loop = g.contours.emplace_back();
        loop.reserve(end - start);
        for (; start < end; ++start) {
            const auto& e = input.edges[start];
            loop.push_back({{e.p.x * scale + originX, e.p.y * scale + originY, 0},
                            {e.ha.x * scale, e.ha.y * scale, 0}, {e.hb.x * scale, e.hb.y * scale, 0},
                            e.ha.x != 0 || e.ha.y != 0 || e.hb.x != 0 || e.hb.y != 0});
        }
    }
}

struct FontPage {
    std::array<u16, 256> index{};
    std::vector<FontGlyph> glyphs;

    bool load(const font_pack::Entry& entry) {
        std::vector<u8> bytes;
        font_pack::Page page;
        if (!inflateFontPage(entry,bytes,page)) return false;
        font_pack::Glyph input;
        for (u32 slot = 0; slot < 256; ++slot) {
            const auto record = page.lookup(static_cast<u8>(slot));
            if (record.empty()) continue;
            if (!font_pack::decode(record, input)) return false;
            assignGlyph(glyphs.emplace_back(), (entry.key << 8) | slot, input);
            index[slot] = static_cast<u16>(glyphs.size());
        }
        return true;
    }
};

// Publish one immutable page per Unicode block on first use. Ordinary
// modeling sessions never inflate a font or build any Text contours.
struct EmbeddedFontCache {
    static constexpr u32 count = frame::parametric::embedded_font::kPageCount;
    const font_pack::Pack pack{frame::parametric::embedded_font::kData};
    const bool valid = pack.valid() && pack.pages() == count;
    mutable std::array<std::once_flag, count> ready{};
    mutable std::array<FontPage, count> pages{};

    const FontPage& page(u32 i) const {
        std::call_once(ready[i], [this, i] {
            FontPage decoded;
            if (valid && decoded.load(pack.entry(i))) pages[i] = std::move(decoded);
        });
        return pages[i];
    }
    const FontGlyph* find(u32 cp) const {
        if (!valid) return nullptr;
        const u32 i = pack.find(cp);
        if (i == count) return nullptr;
        const auto& p = page(i);
        const u32 slot = p.index[cp & 255];
        return slot ? &p.glyphs[slot - 1] : nullptr;
    }
};

const EmbeddedFontCache& embeddedFont() {
    static const EmbeddedFontCache kFont{};
    return kFont;
}

std::vector<u32> decodeUtf8Codepoints(std::string_view s) {
    std::vector<u32> out;
    out.reserve(s.size());
    size_t i = 0;
    while (i<s.size()) out.push_back(spline_font::nextUtf8(s,i));
    return out;
}

// A large script pack stays compressed. Each thread retains at most eight
// inflated pages and 256 decoded glyphs, independent of document size.
std::atomic<const u8*> supplement{nullptr};
spline_font::SupplementProvider source=nullptr;

struct ScriptCache {
    struct Block {
        u32 key = kInvalidU32;
        std::vector<u8> bytes;
        font_pack::Page page;
    };
    std::array<Block,8> blocks;
    std::array<FontGlyph,256> glyphs;
    font_pack::Glyph decoded;

    const FontGlyph* find(font_pack::Pack pack, u32 cp) {
        auto& glyph=glyphs[(cp*2654435761u)>>24];
        if (glyph.codepoint==cp) return &glyph;
        const auto key=cp>>8;
        auto& block=blocks[key%blocks.size()];
        if (block.key!=key) {
            const auto i=pack.find(cp);
            if (i==pack.pages()) return nullptr;
            const auto e=pack.entry(i);
            block.key=kInvalidU32;
            if (!inflateFontPage(e,block.bytes,block.page)) return nullptr;
            block.key=key;
        }
        const auto record=block.page.lookup(static_cast<u8>(cp));
        if (record.empty() || !font_pack::decode(record,decoded) || decoded.face!=2) return nullptr;
        assignGlyph(glyph,cp,decoded);
        return &glyph;
    }
};

} // namespace
} // namespace frame::spline_primitives

namespace frame::spline_font {

bool validSupplement(std::span<const u8> data) {
    const font_pack::Pack pack{data};
    return data.size()==kSupplementSize && pack.valid() && pack.glyphs()==43506 &&
           pack.pages()==374 && io::crc32(data)==kSupplementCrc;
}

bool installSupplement(std::span<const u8> data) {
    if (!validSupplement(data)) return false;
    const u8* absent=nullptr;
    return spline_primitives::supplement.compare_exchange_strong(absent,data.data()) || absent==data.data();
}

void setSupplementProvider(SupplementProvider provider) {
    spline_primitives::source=provider;
}

std::span<const u8> supplementData() {
    if (spline_primitives::source && !hasSupplement()) {
        static std::once_flag once;
        std::call_once(once, [] { installSupplement(spline_primitives::source()); });
    }
    if (const auto* p=spline_primitives::supplement.load()) return {p,kSupplementSize};
    return {};
}

u32 nextUtf8(std::string_view text, size_t& at) {
    if (at>=text.size()) return 0;
    const u8 b=static_cast<u8>(text[at++]);
    if (b<=0x7f) return b;
    if (b<0xc2 || b>0xf4) return 0xfffd;
    const unsigned n=b<0xe0?1:b<0xf0?2:3;
    if (text.size()-at<n) return 0xfffd;
    u32 cp=b&(0x3fu>>n);
    for (unsigned j=0;j<n;++j) {
        const u8 c=static_cast<u8>(text[at+j]);
        if ((c&0xc0)!=0x80) return 0xfffd;
        cp=(cp<<6)|(c&63);
    }
    if ((n==2 && cp<0x800) || (n==3 && cp<0x10000) ||
        (cp>=0xd800 && cp<=0xdfff) || cp>0x10ffff) return 0xfffd;
    at+=n;
    return cp;
}

bool inSupplement(u32 cp) {
    using namespace parametric::embedded_font;
    const auto page = cp >> 8;
    if (page >= std::size(kFontPage)) return false;
    const auto row = kFontPage[page];
    return (kFontMask[size_t(row) * 32 + ((cp & 255) >> 3)] & (1u << (cp & 7))) != 0;
}

bool usesSupplement(std::string_view text) {
    for (size_t i=0;i<text.size();) {
        const u32 cp=nextUtf8(text,i);
        if (inSupplement(cp)) return true;
    }
    return false;
}

bool hasSupplement() {
    return spline_primitives::supplement.load()!=nullptr;
}

const FontGlyph* lookup(u32 cp) {
    if (const auto* g=spline_primitives::embeddedFont().find(cp)) return g;
    if (!inSupplement(cp)) return nullptr;
    const auto bytes=supplementData();
    if (bytes.empty()) return nullptr;
    static thread_local spline_primitives::ScriptCache cache;
    return cache.find(font_pack::Pack{bytes},cp);
}

} // namespace frame::spline_font

namespace frame::spline_primitives {

EmbeddedFontInfo embeddedFontInfo() {
    namespace ef = frame::parametric::embedded_font;
    return EmbeddedFontInfo{
        ef::kCharacterCount,
        ef::kContourCount,
        0u,
        ef::kLineHeight,
        ef::kBaseline,
    };
}

std::vector<u8> serializeEmbeddedFontControlBytes() {
    const auto& font = embeddedFont();
    std::vector<u8> out;
    out.reserve(866368u);
    auto appendLeU32 = [&](u32 v) {
        u8 b[4];
        std::memcpy(b, &v, 4);
        out.insert(out.end(), b, b + 4);
    };
    auto appendLeF64 = [&](f64 v) {
        u8 b[8];
        std::memcpy(b, &v, 8);
        out.insert(out.end(), b, b + 8);
    };
    for (u32 i = 0; i < font.count; ++i) for (const auto& g : font.page(i).glyphs) {
        appendLeU32(g.codepoint);
        appendLeF64(g.advance);
        appendLeU32(static_cast<u32>(g.contours.size()));
        for (const auto& ctr : g.contours) {
            appendLeU32(static_cast<u32>(ctr.size()));
            for (const auto& edge : ctr) {
                appendLeF64(edge.point.x);
                appendLeF64(edge.point.y);
                appendLeF64(edge.point.z);
                appendLeF64(edge.ha.x);
                appendLeF64(edge.ha.y);
                appendLeF64(edge.ha.z);
                appendLeF64(edge.hb.x);
                appendLeF64(edge.hb.y);
                appendLeF64(edge.hb.z);
                out.push_back(edge.soft ? 1u : 0u);
            }
        }
    }
    return out;
}

bool buildProfilePrimitive(ProfileKind kind,
                           const ProfileParams& params,
                           BuiltPrimitive& out,
                           std::string* outError) {
    out = BuiltPrimitive{};
    if (!std::isfinite(params.outputScale) || !(params.outputScale > 0.0) || !std::isfinite(params.approximation)) {
        if (outError) *outError = "Invalid spline primitive scale or approximation";
        return false;
    }
    auto tooLarge = [&] {
        if (outError) *outError = "Spline controls exceed available expansion storage";
        return false;
    };
    const u32 capacity = (kind == ProfileKind::Circle || kind == ProfileKind::Square)
        ? kCageSpanCapacity : availableCageSpans();
    if (capacity < 4u || (kind == ProfileKind::Polyhedron && params.faces > capacity) ||
        (kind == ProfileKind::Helix && params.turns > (capacity - 1u) / 4.0) ||
        (kind == ProfileKind::Gear && params.teeth > (capacity - 4u) / 6u) ||
        (kind == ProfileKind::Pulley && params.teeth > (capacity - 4u) / 5u)) return tooLarge();
    switch (kind) {
    case ProfileKind::Square:
        if (!std::isfinite(params.w) || !std::isfinite(params.h) || params.w < 0.0 || params.h < 0.0) {
            if (outError) *outError = "Invalid square dimensions";
            return false;
        }
        break;
    case ProfileKind::Circle:
        if (!std::isfinite(params.diameter) || params.diameter < 0.0) {
            if (outError) *outError = "Invalid circle diameter";
            return false;
        }
        break;
    case ProfileKind::Polyhedron:
        if (!std::isfinite(params.diameter) || params.diameter < 0.0 || !std::isfinite(params.faces) || params.faces < 0.0) {
            if (outError) *outError = "Invalid polyhedron parameters";
            return false;
        }
        break;
    case ProfileKind::Helix:
        if (!std::isfinite(params.startDiameter) || params.startDiameter < 0.0 ||
            !std::isfinite(params.endDiameter) || params.endDiameter < 0.0 ||
            !std::isfinite(params.turns) || params.turns < 0.0 ||
            !std::isfinite(params.pitch) || params.pitch < 0.0 || !std::isfinite(params.pitch * params.turns)) {
            if (outError) *outError = "Invalid helix parameters";
            return false;
        }
        break;
    case ProfileKind::Gear:
        if (!std::isfinite(params.teeth) || params.teeth < 0.0 ||
            !std::isfinite(params.moduleMm) || params.moduleMm < 0.0 ||
            !std::isfinite(params.boreDiameter) || params.boreDiameter < 0.0) {
            if (outError) *outError = "Invalid gear parameters";
            return false;
        }
        break;
    case ProfileKind::Pulley:
        if (!std::isfinite(params.teeth) || params.teeth < 0.0 ||
            !std::isfinite(params.boreDiameter) || params.boreDiameter < 0.0) {
            if (outError) *outError = "Invalid pulley parameters";
            return false;
        }
        break;
    case ProfileKind::Text:
        if (!std::isfinite(params.textHeight) || !(params.textHeight > 0.0)) {
            if (outError) *outError = "Invalid text height";
            return false;
        }
        break;
    default:
        break;
    }

    const f64 approxClamped = std::clamp(roundTiesUp(params.approximation), 1.0, 180.0);
    CageBuilder cb(approxClamped, capacity);

    switch (kind) {
    case ProfileKind::Square: {
        const f64 wRaw = params.w;
        const f64 hRaw = params.h;
        const f64 hw = 0.5 * wRaw;
        const f64 hh = 0.5 * hRaw;
        cb.addClosedPolygon({{-hw, -hh, 0.0}, {hw, -hh, 0.0}, {hw, hh, 0.0}, {-hw, hh, 0.0}}, nullptr);
        if (params.applyAuthoredOriginOffset) {
            for (auto& v : cb.out.cage.vertices) {
                v.pos.x = canonicalZero(v.pos.x + hw);
                v.pos.y = canonicalZero(v.pos.y + hh);
            }
        }
        break;
    }

    case ProfileKind::Circle: {
        const f64 r = 0.5 * params.diameter;
        const f64 k = kCircleKappa * r;
        const Vec3d s[4] = {{0.0, k, 0.0}, {-k, 0.0, 0.0}, {0.0, -k, 0.0}, {k, 0.0, 0.0}};
        std::vector<std::array<Vec3d, 2>> handles(4);
        for (size_t i = 0; i < 4; ++i) {
            handles[i][0] = s[i];
            handles[i][1] = {-s[(i + 1u) % 4u].x, -s[(i + 1u) % 4u].y, -s[(i + 1u) % 4u].z};
        }
        cb.addClosedPolygon({{r, 0.0, 0.0}, {0.0, r, 0.0}, {-r, 0.0, 0.0}, {0.0, -r, 0.0}}, &handles);
        break;
    }

    case ProfileKind::Polyhedron: {
        const u32 n = static_cast<u32>(std::max(3.0, roundTiesUp(params.faces)));
        const f64 r = 0.5 * params.diameter;
        cb.reserve(n, n);
        const u32 seq = cb.addSeq(true, n);
        for (u32 i = 0; i < n; ++i) {
            const f64 ang = 0.5 * kPiD - (static_cast<f64>(i) / static_cast<f64>(n)) * kTwoPi;
            cb.addVertex({std::cos(ang) * r, std::sin(ang) * r, 0.0});
        }
        for (u32 i = 0; i < n; ++i) cb.addSegment(seq, i, i + 1u == n ? 0 : i + 1u, {}, {});
        break;
    }

    case ProfileKind::Helix: {
        const f64 d0 = params.startDiameter, d1 = params.endDiameter;
        const f64 turns = params.turns > 0.0 ? params.turns : 0.001;
        const f64 pitch = params.pitch;
        const f64 totalAng = kTwoPi * turns;
        const u32 segCount = static_cast<u32>(std::max(1.0, std::ceil(4.0 * turns)));
        cb.reserve(segCount + 1u, segCount);
        const u32 seq = cb.addSeq(false, segCount);
        for (u32 i = 0; i <= segCount; ++i) {
            const f64 u = static_cast<f64>(i) / static_cast<f64>(segCount);
            const f64 ang = totalAng * u;
            const f64 r = 0.5 * (d0 + (d1 - d0) * u);
            const f64 z = (u - 0.5) * pitch * turns;
            cb.addVertex({r * std::cos(ang), r * std::sin(ang), z});
        }
        const f64 dzDa = pitch / kTwoPi;
        for (u32 i = 0; i < segCount; ++i) {
            const f64 u0 = static_cast<f64>(i) / static_cast<f64>(segCount);
            const f64 u1 = static_cast<f64>(i + 1u) / static_cast<f64>(segCount);
            const f64 a0 = totalAng * u0;
            const f64 a1 = totalAng * u1;
            const f64 da = a1 - a0;
            const f64 ra = 0.5 * (d0 + u0 * (d1 - d0));
            const f64 rb = 0.5 * (d0 + u1 * (d1 - d0));
            const f64 m = (4.0 / 3.0) * std::tan(da * 0.25);
            const f64 c0 = std::cos(a0), s0 = std::sin(a0);
            const f64 c1 = std::cos(a1), s1 = std::sin(a1);
            const f64 dr = 0.5 * (d1 - d0) * (m / totalAng);
            const Vec3d ha{dr * c0 - ra * s0 * m, dr * s0 + ra * c0 * m, dzDa * da / 3.0};
            const Vec3d hb{-dr * c1 + rb * s1 * m, -dr * s1 - rb * c1 * m, -dzDa * da / 3.0};
            cb.addSegment(seq, i, i + 1u, ha, hb, true);
        }
        break;
    }

    case ProfileKind::Gear: {
        const f64 rawTeeth = params.teeth;
        const u32 z = static_cast<u32>(std::max(4.0, roundTiesUp(rawTeeth != 0.0 ? rawTeeth : 20.0)));
        const f64 m = params.moduleMm > 0.0 ? params.moduleMm : 2.0;
        const f64 alpha = 20.0 * kPiD / 180.0;
        const f64 pitchAng = kTwoPi / static_cast<f64>(z);
        const f64 rp = m * static_cast<f64>(z) * 0.5;
        const f64 rb = rp * std::cos(alpha);
        const f64 ra = rp + m;
        const f64 rf = std::max(0.05 * m, rp - 1.25 * m);
        const f64 rootT = std::sqrt(std::max(0.0, (rf / rb) * (rf / rb) - 1.0));
        const f64 tipT = std::sqrt(std::max(0.0, (ra / rb) * (ra / rb) - 1.0));
        if (!std::isfinite(rp) || !std::isfinite(rb) || !(rb > 0.0) ||
            !std::isfinite(ra) || !std::isfinite(rf) ||
            !std::isfinite(rootT) || !std::isfinite(tipT)) {
            if (outError) *outError = "Gear dimensions overflow";
            return false;
        }
        const f64 invA = std::tan(alpha) - alpha;
        const f64 halfTooth = kPiD / (2.0 * static_cast<f64>(z));

        auto rot2 = [](const Vec3d& p, f64 ang) -> Vec3d {
            const f64 c = std::cos(ang), s = std::sin(ang);
            return {p.x * c - p.y * s, p.x * s + p.y * c, 0.0};
        };
        auto involutePt = [&](f64 t) -> Vec3d {
            return rot2({rb * (std::cos(t) + t * std::sin(t)), rb * (std::sin(t) - t * std::cos(t)), 0.0}, -halfTooth - invA);
        };
        auto involuteDeriv = [&](f64 t) -> Vec3d {
            return rot2({rb * t * std::cos(t), rb * t * std::sin(t), 0.0}, -halfTooth - invA);
        };
        auto evalCubic = [](const std::array<Vec3d, 4>& c, f64 t) -> Vec3d {
            const f64 om = 1.0 - t;
            return c[0] * (om * om * om) + c[1] * (3.0 * om * om * t) + c[2] * (3.0 * om * t * t) + c[3] * (t * t * t);
        };
        const Vec3d root = involutePt(rootT), tip = involutePt(tipT);
        const f64 aRoot = std::atan2(root.y, root.x), aTip = std::atan2(tip.y, tip.x);
        const Vec3d h{rf * std::cos(aRoot), rf * std::sin(aRoot), 0.0};
        std::vector<CageBuilder::Cubic> tooth;
        if (rf < rb) tooth.push_back({{h, h, root, root}, false});
        auto fit = [&](auto& self, f64 ta, f64 tb) -> bool {
            const Vec3d a = involutePt(ta), b = involutePt(tb);
            const f64 step = (tb - ta) / 3.0;
            const std::array<Vec3d, 4> cp = {a, a + involuteDeriv(ta) * step, b - involuteDeriv(tb) * step, b};
            const f64 mid = (ta + tb) * 0.5;
            for (f64 u : {0.125, 0.25, 0.5, 0.75, 0.875}) {
                const Vec3d q = evalCubic(cp, u) - involutePt(ta + (tb - ta) * u);
                if (std::hypot(q.x, q.y) > m * 0.008 && mid > ta && mid < tb)
                    return self(self, ta, mid) && self(self, mid, tb);
            }
            if ((tooth.size() + 2) * 2 > (capacity - 4u) / z) return false;
            tooth.push_back({{cp[0], cp[1], cp[2], cp[3]}, true});
            return true;
        };
        const f64 pitchT = std::tan(alpha);
        if (rootT < pitchT && pitchT < tipT) {
            if (!fit(fit, rootT, pitchT) || !fit(fit, pitchT, tipT)) return tooLarge();
        } else if (!fit(fit, rootT, tipT)) return tooLarge();

        const size_t flank = tooth.size();
        tooth.push_back(arcCubic(ra, aTip, aTip > 0.0 ? kTwoPi - aTip : -aTip));
        for (size_t i = flank; i-- > 0;) {
            auto c = tooth[i];
            std::reverse(std::begin(c.p), std::end(c.p));
            for (auto& p : c.p) p.y = -p.y;
            tooth.push_back(c);
        }
        const f64 next = aRoot + pitchAng;
        tooth.push_back(arcCubic(rf, -aRoot, next < -aRoot ? next + kTwoPi : next));
        if (!cb.addClosedCubics(tooth, z)) return tooLarge();
        addBoreLoop(cb, std::min(params.boreDiameter, 1.98 * rf));
        break;
    }

    case ProfileKind::Pulley: {
        const PulleySpec spec = lookupPulley(params.pulleyProfile);
        const f64 rawTeeth = params.teeth;
        const u32 z = static_cast<u32>(std::max(8.0, roundTiesUp(rawTeeth != 0.0 ? rawTeeth : 20.0)));
        const f64 pitchAng = kTwoPi / static_cast<f64>(z);
        const f64 pitchDiam = static_cast<f64>(z) * spec.pitch / kPiD;
        const f64 rOuter = 0.5 * std::max(0.2, pitchDiam - 2.0 * spec.pld);

        std::vector<Vec2d> sym(spec.count);
        const size_t half = spec.count / 2u;
        for (size_t i = 0; i < half; ++i) {
            const size_t j = spec.count - 1u - i;
            const f64 ax = 0.5 * (std::abs(spec.points[i].x) + std::abs(spec.points[j].x));
            const f64 ay = 0.5 * (spec.points[i].y + spec.points[j].y);
            sym[i] = {-ax, ay};
            sym[j] = {ax, ay};
        }
        if (spec.count % 2u) {
            sym[half] = {0.0, spec.points[half].y};
        }
        const f64 halfMouth = std::abs(sym[0].x);
        const f64 uRad = std::sqrt(std::max(rOuter * rOuter - halfMouth * halfMouth, rOuter * rOuter * 1e-4));

        // Split left half-tooth at [0, 0.55, 1] and fit cubic flanks
        std::vector<Vec2d> halfPts(sym.begin(), sym.begin() + static_cast<ptrdiff_t>(half + 1u));
        std::vector<std::array<Vec2d, 4>> leftFlanks;
        if (halfPts.size() >= 2u) {
            f64 maxY = -std::numeric_limits<f64>::infinity();
            for (const auto& pt : halfPts) maxY = std::max(maxY, pt.y);
            const size_t n = halfPts.size();
            std::vector<size_t> knots = {0u};
            const f64 targetY = maxY * 0.55;
            size_t bestIdx = 1u;
            f64 bestDiff = std::numeric_limits<f64>::infinity();
            for (size_t i = 1; i + 1u < n; ++i) {
                const f64 diff = std::abs(halfPts[i].y - targetY);
                if (diff < bestDiff) {
                    bestDiff = diff;
                    bestIdx = i;
                }
            }
            bestIdx = std::max(knots.back() + 1u, std::min(n - 2u, bestIdx));
            knots.push_back(bestIdx);
            knots.push_back(n - 1u);

            auto approxTan = [&](size_t idx) -> Vec2d {
                if (idx == 0u || idx == n - 1u) return {1.0, 0.0};
                const Vec2d& pr = halfPts[idx - 1u];
                const Vec2d& nx = halfPts[idx + 1u];
                const f64 dx = nx.x - pr.x, dy = nx.y - pr.y;
                const f64 inv = std::hypot(dx, dy);
                return (inv != 0.0) ? Vec2d{dx / inv, dy / inv} : Vec2d{dx, dy};
            };

            for (size_t k = 0; k + 1u < knots.size(); ++k) {
                const size_t i0 = knots[k], i1 = knots[k + 1u];
                std::vector<Vec2d> segPts(halfPts.begin() + static_cast<ptrdiff_t>(i0),
                                          halfPts.begin() + static_cast<ptrdiff_t>(i1 + 1u));
                auto f = fitPulleyFlank(segPts, approxTan(i0), approxTan(i1));
                const f64 d = std::hypot(f[3].x - f[0].x, f[3].y - f[0].y);
                const f64 maxLen = std::max(d / 3.0, std::min(0.62 * d, std::max(0.42 * d, 0.28 * spec.pitch)));
                auto clampHandle = [&](Vec2d anchor, Vec2d ctrl) -> Vec2d {
                    const f64 dx = ctrl.x - anchor.x, dy = ctrl.y - anchor.y;
                    const f64 s = std::hypot(dx, dy);
                    if (s > maxLen && s > 1e-12) {
                        const f64 t = maxLen / s;
                        return {anchor.x + dx * t, anchor.y + dy * t};
                    }
                    return ctrl;
                };
                f[1] = clampHandle(f[0], f[1]);
                f[2] = clampHandle(f[3], f[2]);
                leftFlanks.push_back(f);
            }
        }

        std::vector<std::array<Vec2d, 4>> toothFlanks = leftFlanks;
        for (auto it = leftFlanks.rbegin(); it != leftFlanks.rend(); ++it) {
            toothFlanks.push_back({
                Vec2d{-((*it)[3].x), (*it)[3].y},
                Vec2d{-((*it)[2].x), (*it)[2].y},
                Vec2d{-((*it)[1].x), (*it)[1].y},
                Vec2d{-((*it)[0].x), (*it)[0].y},
            });
        }

        std::vector<CageBuilder::Cubic> tooth;
        for (const auto& f : toothFlanks) {
            CageBuilder::Cubic cc{};
            for (int k = 0; k < 4; ++k) cc.p[k] = {uRad - f[k].y, f[k].x, 0.0};
            cc.soft = true;
            tooth.push_back(cc);
        }
        const f64 a = std::atan2(sym.back().x, uRad - sym.back().y);
        tooth.push_back(arcCubic(rOuter, a, pitchAng < 2 * a ? kTwoPi + pitchAng - a : pitchAng - a));
        if (!cb.addClosedCubics(tooth, z)) return tooLarge();

        f64 maxDepth = -std::numeric_limits<f64>::infinity();
        for (const auto& pt : sym) maxDepth = std::max(maxDepth, pt.y);
        const f64 rootR = std::max(0.01, uRad - maxDepth);
        addBoreLoop(cb, std::min(params.boreDiameter, 1.98 * rootR));
        break;
    }

    case ProfileKind::Text: {
        // Shared cubic spline layout for the embedded Text repertoire.
        namespace ef = frame::parametric::embedded_font;
        const auto& font = embeddedFont();
        auto findGlyph = [&](u32 cp) -> const FontGlyph* {
            const auto* glyph = spline_font::lookup(cp);
            return glyph ? glyph : font.find(static_cast<u32>('?'));
        };

        // Split UTF-8 text on '\n' exactly like JS String.split('\n')
        std::vector<std::string_view> lines;
        {
            std::string_view sv(params.text);
            size_t start = 0;
            while (true) {
                const size_t nl = sv.find('\n', start);
                if (nl == std::string_view::npos) {
                    lines.push_back(sv.substr(start));
                    break;
                }
                lines.push_back(sv.substr(start, nl - start));
                start = nl + 1u;
            }
        }

        const f64 lineHeight = ef::kLineHeight;
        for (size_t lineIdx = 0; lineIdx < lines.size(); ++lineIdx) {
            const std::vector<u32> cps = decodeUtf8Codepoints(lines[lineIdx]);
            f64 width = 0.0;
            for (u32 cp : cps) {
                if (const FontGlyph* g = findGlyph(cp)) width += g->advance;
            }
            f64 x = -width * 0.5;
            const f64 y = (0.5 * static_cast<f64>(lines.size() - 1u) - static_cast<f64>(lineIdx)) * lineHeight;
            for (u32 cp : cps) {
                const FontGlyph* g = findGlyph(cp);
                if (!g) continue;
                const f64 advance = g->advance;
                const f64 dx = x + advance * 0.5;
                for (const auto& ctr : g->contours) {
                    if (ctr.empty()) continue;
                    if (ctr.size() > capacity - cb.out.cage.vertices.size() ||
                        ctr.size() > (kInvalidU32 - 1u - cb.out.cage.nextId) / 2u) return tooLarge();
                    const u32 seq = cb.addSeq(true, ctr.size());
                    std::vector<u32> ids(ctr.size(), kInvalidU32);
                    for (size_t i = 0; i < ctr.size(); ++i) {
                        const size_t nxt = (i + 1u) % ctr.size();
                        if (ids[i] == kInvalidU32) {
                            const Vec3d& p = ctr[i].point;
                            ids[i] = cb.addVertex({p.x + dx, p.y + y, p.z});
                        }
                        if (ids[nxt] == kInvalidU32) {
                            const Vec3d& p = ctr[nxt].point;
                            ids[nxt] = cb.addVertex({p.x + dx, p.y + y, p.z});
                        }
                        cb.addSegment(seq, ids[i], ids[nxt], ctr[i].ha, ctr[i].hb, ctr[i].soft);
                    }
                }
                x += advance;
            }
        }

        // Shift Text spline so its exact cubic bounding-box bottom-left corner is at (0, 0).
        f64 minX = std::numeric_limits<f64>::infinity();
        f64 minY = std::numeric_limits<f64>::infinity();
        for (const auto& s : cb.out.cage.segments) {
            const Vec3d p0 = cb.out.cage.vertices[s.a].pos;
            const Vec3d p3 = cb.out.cage.vertices[s.b].pos;
            const Vec3d p1 = p0 + s.ha;
            const Vec3d p2 = p3 + s.hb;
            for (int k = 0; k < 2; ++k) {
                const f64 a = (k == 0) ? p0.x : p0.y;
                const f64 b = (k == 0) ? p1.x : p1.y;
                const f64 c = (k == 0) ? p2.x : p2.y;
                const f64 e = (k == 0) ? p3.x : p3.y;
                const f64 A = -a + 3.0 * b - 3.0 * c + e;
                const f64 B = 2.0 * (a - 2.0 * b + c);
                const f64 C = b - a;
                f64 ts[4] = {0.0, 1.0, -1.0, -1.0};
                int nt = 2;
                if (std::abs(A) < 1e-15) {
                    if (std::abs(B) > 1e-15) ts[nt++] = -C / B;
                } else {
                    const f64 D = B * B - 4.0 * A * C;
                    if (D >= 0.0) {
                        const f64 sq = std::sqrt(D);
                        ts[nt++] = (-B - sq) / (2.0 * A);
                        ts[nt++] = (-B + sq) / (2.0 * A);
                    }
                }
                for (int ti = 0; ti < nt; ++ti) {
                    const f64 t = ts[ti];
                    if (t >= 0.0 && t <= 1.0) {
                        const f64 u = 1.0 - t;
                        const f64 val = u * u * u * a + 3.0 * u * u * t * b + 3.0 * u * t * t * c + t * t * t * e;
                        if (k == 0) minX = std::min(minX, val);
                        else        minY = std::min(minY, val);
                    }
                }
            }
        }
        if (std::isfinite(minX) && std::isfinite(minY)) {
            for (auto& v : cb.out.cage.vertices) {
                v.pos.x = canonicalZero(v.pos.x - minX);
                v.pos.y = canonicalZero(v.pos.y - minY);
            }
        }
        if (std::isfinite(params.textHeight) && params.textHeight > 0.0 && params.textHeight != 100.0) {
            const f64 ts = params.textHeight / 100.0;
            for (auto& v : cb.out.cage.vertices) {
                v.pos = {canonicalZero(v.pos.x * ts), canonicalZero(v.pos.y * ts), canonicalZero(v.pos.z * ts)};
            }
            for (auto& s : cb.out.cage.segments) {
                s.ha = {canonicalZero(s.ha.x * ts), canonicalZero(s.ha.y * ts), canonicalZero(s.ha.z * ts)};
                s.hb = {canonicalZero(s.hb.x * ts), canonicalZero(s.hb.y * ts), canonicalZero(s.hb.z * ts)};
            }
        }
        break;
    }

    default:
        if (outError) *outError = "Unsupported spline primitive kind";
        return false;
    }

    if (params.outputScale != 1.0) {
        const f64 sc = params.outputScale;
        for (auto& v : cb.out.cage.vertices) {
            const f64 x = v.pos.x * sc, y = v.pos.y * sc, z = v.pos.z * sc;
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
                out = BuiltPrimitive{};
                if (outError) *outError = "Scaled spline vertex overflow";
                return false;
            }
            v.pos = {canonicalZero(x), canonicalZero(y), canonicalZero(z)};
        }
        for (auto& s : cb.out.cage.segments) {
            const f64 ax = s.ha.x * sc, ay = s.ha.y * sc, az = s.ha.z * sc;
            const f64 bx = s.hb.x * sc, by = s.hb.y * sc, bz = s.hb.z * sc;
            if (!std::isfinite(ax) || !std::isfinite(ay) || !std::isfinite(az) ||
                !std::isfinite(bx) || !std::isfinite(by) || !std::isfinite(bz)) {
                out = BuiltPrimitive{};
                if (outError) *outError = "Scaled spline handle overflow";
                return false;
            }
            s.ha = {canonicalZero(ax), canonicalZero(ay), canonicalZero(az)};
            s.hb = {canonicalZero(bx), canonicalZero(by), canonicalZero(bz)};
        }
    }
    if (!isValidSplineCageGeometry(cb.out.cage)) {
        out = BuiltPrimitive{};
        if (outError) *outError = "Spline primitive generated non-finite geometry";
        return false;
    }

    out = std::move(cb.out);
    return true;
}

bool buildProfilePrimitive(ProfileKind kind,
                           const ProfileParams& params,
                           SplineCageData& outCage,
                           std::string* outError) {
    BuiltPrimitive built;
    if (!buildProfilePrimitive(kind, params, built, outError)) return false;
    outCage = std::move(built.cage);
    return true;
}

} // namespace frame::spline_primitives
