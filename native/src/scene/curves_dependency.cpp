#include "scene/curves_dependency.hpp"

#include <unordered_set>

namespace frame::anim {
namespace {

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
void triangulate(std::span<const CurvePoint> points, std::vector<CurveTriangle>& output) {
    std::vector<Site> sites;
    sites.reserve(points.size() + 3);
    f64 xmin = 1, xmax = 0, ymin = 1, ymax = 0;
    {
        std::unordered_set<u32> seen;
        seen.reserve(points.size());
        for (u32 i = 0; i < points.size(); ++i) {
            const f64 x = points[i].unit[0], y = points[i].unit[1];
            const auto cell = [](f64 v) { return static_cast<u32>(std::round(v * 1e4)); };
            if (!seen.insert(cell(x) * 10001u + cell(y)).second) continue;
            sites.push_back({x, y, i});
            xmin = std::min(xmin, x); xmax = std::max(xmax, x);
            ymin = std::min(ymin, y); ymax = std::max(ymax, y);
        }
    }
    const u32 n = static_cast<u32>(sites.size());
    const f64 size = std::max(xmax - xmin, ymax - ymin);
    if (n < 3 || size <= 1e-6) return;

    // A straight trajectory can have thousands of samples. With the longest
    // radius as reference, each pair's area is bounded by twice the largest
    // area against that radius. Leave a margin and retain the exact PWA test
    // in the narrow undecided band.
    const f64 threshold = 1e-4 * size * size;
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

} // namespace

void CurvePlot::normalizeAndTriangulate(u32 dimensions) {
    triangles.clear();
    if (points.empty()) return;
    for (u32 i = 0; i < dimensions; ++i) {
        auto& b = bounds[i];
        b.lo = b.hi = points.front().value[i];
        for (const auto& p : points) {
            b.lo = std::min(b.lo, p.value[i]);
            b.hi = std::max(b.hi, p.value[i]);
        }
        b.span = b.hi - b.lo > 1e-12 ? b.hi - b.lo : std::max(1., std::abs(b.lo) * .1);
        for (auto& p : points) p.unit[i] = b.unit(p.value[i]);
    }
    if (dimensions == 3 && points.size() >= 3) triangulate(points, triangles);
}

} // namespace frame::anim
