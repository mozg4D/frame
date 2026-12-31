#include "scene/curves_dependency.hpp"

#include <bit>
#include <numeric>
#include <unordered_set>

namespace frame::anim {
namespace {

constexpr u32 kSiteScale = 10000;
constexpr f64 kSiteTolerance = 1. / kSiteScale;
// A unit-diameter arc with one cell of sagitta has squared chord
// length 4s(1-s). Still certify actual curved spans independently.
constexpr f64 kChord2 = 4 * kSiteTolerance * (1 - kSiteTolerance);

struct Site { f64 x, y; u32 sample; };
struct Circle { f64 x, y, radius2; };
struct Face { u32 a, b, c; Circle circle; };

f64 square(f64 x) { return x * x; }
f64 twiceArea(const Site& a, const Site& b, const Site& c) {
    return std::abs((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x));
}

bool circumcircle(const Site& a, const Site& b, const Site& c, Circle& out) {
    const f64 d = 2 * (a.x * (b.y - c.y) + b.x * (c.y - a.y) + c.x * (a.y - b.y));
    if (std::abs(d) < 1e-12) return false;
    const f64 aa = square(a.x) + square(a.y), bb = square(b.x) + square(b.y), cc = square(c.x) + square(c.y);
    out.x = (aa * (b.y - c.y) + bb * (c.y - a.y) + cc * (a.y - b.y)) / d;
    out.y = (aa * (c.x - b.x) + bb * (a.x - c.x) + cc * (b.x - a.x)) / d;
    out.radius2 = square(out.x - a.x) + square(out.y - a.y);
    return true;
}

// Bowyer-Watson in the PWA's [0,1]^2 domain. The trajectory keeps every
// sample, while each quantized XY site refers to its first raw sample.
void triangulate(std::span<const CurvePoint> points, std::span<const f64> keys, std::vector<CurveTriangle>& output) {
    std::vector<Site> sites;
    sites.reserve(points.size() + 3);
    f64 xmin = 1, xmax = 0, ymin = 1, ymax = 0;
    {
        std::vector<Site> extra;
        std::unordered_set<u32> seen;
        seen.reserve(points.size());
        for (u32 i = 0; i < points.size(); ++i) {
            const f64 x = points[i].unit[0], y = points[i].unit[1];
            const auto cell = [](f64 v) { return static_cast<u32>(std::round(v * kSiteScale)); };
            if (!seen.insert(cell(x) * (kSiteScale + 1) + cell(y)).second) continue;
            while (!keys.empty() && keys.front() < points[i].frame) keys = keys.subspan(1);
            auto& list = keys.empty() || keys.front() == points[i].frame ? sites : extra;
            list.push_back({x, y, i});
            xmin = std::min(xmin, x); xmax = std::max(xmax, x);
            ymin = std::min(ymin, y); ymax = std::max(ymax, y);
        }
        // Keep the authored insertion order. On an interpolated trajectory
        // seed long gaps first instead of repeatedly rebuilding the whole
        // front along a convex arc. Site IDs always refer to timeline order.
        for (size_t step = std::bit_floor(extra.size()); step; step >>= 1)
            for (size_t i = step - 1; i < extra.size(); i += 2 * step) sites.push_back(extra[i]);
    }
    const u32 n = static_cast<u32>(sites.size());
    const f64 size = std::max(xmax - xmin, ymax - ymin);
    if (n < 3 || size <= 1e-6) return;

    // A straight trajectory can have thousands of samples. With the longest
    // radius as reference, each pair's area is bounded by twice the largest
    // area against that radius. Leave a margin and retain the exact PWA test
    // in the narrow undecided band.
    const f64 threshold = kSiteTolerance * size * size;
    const auto radius2 = [&](const Site& p) { return square(p.x - sites[0].x) + square(p.y - sites[0].y); };
    const Site& tip = *std::max_element(sites.begin(), sites.end(),
        [&](const Site& a, const Site& b) { return radius2(a) < radius2(b); });
    f64 areaMax = 0;
    for (const auto& p : sites) areaMax = std::max(areaMax, twiceArea(sites[0], tip, p));
    if (areaMax <= threshold * .25) return;
    bool surface = areaMax > threshold;
    for (u32 i = 1; !surface && i + 1 < n; ++i) {
        for (u32 j = i + 1; j < n; ++j) {
            if (twiceArea(sites[0], sites[i], sites[j]) > threshold) { surface = true; break; }
        }
    }
    if (!surface) return;

    const f64 mx = (xmin + xmax) * .5, my = (ymin + ymax) * .5, s = size * 20;
    sites.push_back({mx - s, my - s, 0});
    sites.push_back({mx + s, my - s, 0});
    sites.push_back({mx, my + s, 0});
    std::vector<Face> faces;
    faces.reserve(n * 2u + 1u);
    const auto addFace = [&](u32 a, u32 b, u32 c) {
        Circle circle;
        if (circumcircle(sites[a], sites[b], sites[c], circle)) faces.push_back({a, b, c, circle});
    };
    addFace(n, n + 1, n + 2);

    // Keep boundary edges in insertion order. A symmetric bucket indexes
    // the short matching chain without allocating map nodes per face.
    struct Edge { u32 a, b, next; };
    std::vector<Edge> edges;
    std::vector<u32> heads(2 * sites.size(), kInvalidU32);
    const auto toggle = [&](u32 a, u32 b) {
        auto& head = heads[a + b];
        for (u32* link = &head; *link != kInvalidU32; ) {
            auto& e = edges[*link];
            if ((e.a == a && e.b == b) || (e.a == b && e.b == a)) {
                *link = e.next;
                e.a = e.b;
                return;
            }
            link = &e.next;
        }
        edges.push_back({a, b, head});
        head = static_cast<u32>(edges.size() - 1);
    };
    for (u32 i = 0; i < n; ++i) {
        edges.clear();
        const Site& p = sites[i];
        std::erase_if(faces, [&](const Face& f) {
            if (square(p.x - f.circle.x) + square(p.y - f.circle.y) > f.circle.radius2 + 1e-12) return false;
            toggle(f.a, f.b); toggle(f.b, f.c); toggle(f.c, f.a);
            return true;
        });
        for (const Edge& e : edges) if (e.a != e.b) {
            heads[e.a + e.b] = kInvalidU32;
            addFace(e.a, e.b, i);
        }
    }
    output.reserve(faces.size());
    for (const auto& f : faces) {
        if (f.a >= n || f.b >= n || f.c >= n) continue;
        const Site& a = sites[f.a], &b = sites[f.b], &c = sites[f.c];
        const f64 area = twiceArea(a, b, c) * .5;
        const f64 longest = std::max({std::hypot(b.x - a.x, b.y - a.y), std::hypot(c.x - b.x, c.y - b.y),
                                      std::hypot(a.x - c.x, a.y - c.y)});
        if (area < 1e-7 || area / square(longest) < .012) continue;
        output.push_back({a.sample, b.sample, c.sample});
    }
}

// Restrict each time/value Bezier to [u,v]. The three first differences
// of its controls are (v-u) times the quadratic blossom of the original
// differences at (u,u), (u,v), (v,v). Summing them avoids subtracting
// nearly coincident absolute endpoints. All handles here use unit ranges.
f64 residual(const SegmentHull& h, const std::array<f64, 4>& y, f64 u, f64 v, f64& length2) {
    if (u == v) return 0;
    const auto differences = [&](f64 a, f64 b, f64 c) {
        const auto pair = [&](f64 s, f64 t) {
            return a * (1-s)*(1-t) + b * ((1-s)*t + s*(1-t)) + c * s*t;
        };
        const f64 first = pair(u,u), last = pair(v,v);
        return std::array{first, first + pair(u,v) + last, last};
    };
    const auto dy = differences(y[1]-y[0], y[2]-y[1], y[3]-y[2]);
    length2 += square((v-u) * dy[1]);
    if (length2 > kChord2) return 0;
    const auto dx = differences(h.t1, h.t2-h.t1, 1-h.t2);
    if (!(dx[1] > 0)) return 0;
    // Subtracting the chord gives a cubic with zero endpoints. Both
    // inner controls matter for an inflection. Their nonnegative weights
    // sum to 3t(1-t) <= .75 at every parameter, including narrow peaks.
    const auto control = [&](size_t i) { return std::abs(dy[i] - dy[1] * (dx[i] / dx[1])); };
    return .75 * (v-u) * std::max(control(0), control(2));
}

} // namespace

void appendDependency(CurvePlot& plot, CurvePoint right, std::span<const SegmentHull> hulls,
                      const std::array<CurveBound, 3>& ranges, std::vector<CurvePoint>& pending) {
    const auto parameter = [](const SegmentHull& h, f64 frame) {
        const f64 t = segmentFraction(h.first, h.last, frame);
        return h.mode == KeyMode::Soft ? solveBezierTime(0, h.t1, h.t2, 1, t) : t;
    };
    std::array<std::array<f64, 4>, 3> y;
    for (size_t i = 0; i < hulls.size(); ++i) {
        const auto& h = hulls[i];
        if (h.mode != KeyMode::Soft) continue;
        // Normalize before subdivision so a large offset cannot erase
        // variations near the precision of the authored values.
        for (size_t k = 0; k < 4; ++k) y[i][k] = ranges[i].unit(h.values[k]);
        auto& left = plot.points.back();
        left.unit[i] = parameter(h, left.frame);
        right.unit[i] = parameter(h, right.frame);
    }
    const auto split = [&](const CurvePoint& a, const CurvePoint& b) {
        const f64 last = std::floor(std::nextafter(b.frame, a.frame));
        if (!(last > a.frame)) return a.frame;
        for (size_t i = 0; i < hulls.size(); ++i)
            if (hulls[i].mode == KeyMode::Step && a.value[i] != b.value[i]) return last;

        // Keep hold transitions exact. Bound both normalized chord length
        // and Euclidean error using the precision of the plot's site grid.
        f64 length2 = 0, error2 = 0;
        for (size_t i = 0; i < hulls.size(); ++i) {
            if (hulls[i].mode == KeyMode::Soft)
                error2 += square(residual(hulls[i], y[i], a.unit[i], b.unit[i], length2));
            else length2 += square(ranges[i].unit(b.value[i]) - ranges[i].unit(a.value[i]));
            if (length2 <= kChord2 && error2 <= square(kSiteTolerance)) continue;
            const f64 mid = std::round(std::midpoint(a.frame, b.frame));
            if (!(mid > a.frame && mid < b.frame)) return last;
            return mid == 0 ? 0. : mid; // Canonical zero for generated frame IDs.
        }
        return a.frame;
    };

    pending.push_back(right);
    while (!pending.empty()) {
        const auto& a = plot.points.back();
        CurvePoint mid{split(a, pending.back())};
        if (!(mid.frame > a.frame)) {
            plot.points.push_back(pending.back());
            pending.pop_back();
            continue;
        }
        for (size_t i = 0; i < hulls.size(); ++i) {
            const auto& h = hulls[i];
            if (!(h.last > h.first)) {
                mid.value[i] = a.value[i]; // constant outside a track or on a Step
                continue;
            }
            const f64 u = mid.unit[i] = parameter(h, mid.frame);
            const auto& v = h.values;
            mid.value[i] = h.mode == KeyMode::Soft ? evalCubicScalar(v[0],v[1],v[2],v[3],u) : std::lerp(v[0],v[3],u);
        }
        pending.push_back(mid);
    }
}

void CurvePlot::normalizeAndTriangulate(u32 dimensions, std::span<const f64> keys) {
    triangles.clear();
    if (points.empty()) return;
    for (u32 i = 0; i < dimensions; ++i) {
        auto& b = bounds[i];
        b.lo = b.hi = points.front().value[i];
        for (const auto& p : points) {
            b.lo = std::min(b.lo, p.value[i]);
            b.hi = std::max(b.hi, p.value[i]);
        }
        b = CurveBound::limits(b.lo, b.hi);
        for (auto& p : points) p.unit[i] = b.unit(p.value[i]);
    }
    if (dimensions == 3 && points.size() >= 3) triangulate(points, keys, triangles);
}

} // namespace frame::anim
