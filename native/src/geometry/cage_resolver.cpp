#include "geometry/cage_resolver.hpp"

#include "core/math.hpp"
#include "geometry/spline_sampling.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <numeric>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace frame::cage_resolver {
namespace {

constexpr f64 kTwoPi = 2.0 * kPiD;
constexpr f64 kEpsD = std::numeric_limits<f64>::epsilon();

inline f64 cleanZero(f64 v) {
    return (v == 0.0) ? 0.0 : v;
}

inline bool isFiniteVec3(const Vec3d& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline f64 hypot3(const Vec3d& v) {
    return std::hypot(v.x, v.y, v.z);
}

inline Vec3d unitVec3(const Vec3d& v) {
    const f64 l = hypot3(v);
    return (l > 1e-9) ? (v * (1.0 / l)) : Vec3d{0.0, 0.0, 0.0};
}

inline Vec3d unitVec3Tight(const Vec3d& v) {
    const f64 l = hypot3(v);
    return (l > 0.0 && std::isfinite(l)) ? (v * (1.0 / l)) : Vec3d{0.0, 0.0, 0.0};
}

inline f64 vecAxis(const Vec3d& v, int k) {
    return k == 0 ? v.x : (k == 1 ? v.y : v.z);
}

// Matches index.html ne(points) L6472-6508
struct BestPlane {
    Vec3d origin{};
    Vec3d normal{};
    Vec3d u{};
    Vec3d v{};
    f64 maxError = 0.0;
    f64 tolerance = 0.0;
    bool planar = false;
};

bool fitBestPlane(std::span<const Vec3d> pts, BestPlane& out) {
    if (pts.size() < 3u) return false;
    size_t t = 0, n = 0;
    f64 r = 0.0;
    for (int pass = 0; pass < 2; ++pass) {
        t = n;
        r = 0.0;
        for (size_t i = 0; i < pts.size(); ++i) {
            const f64 d = hypot3(pts[t] - pts[i]);
            if (d > r) {
                r = d;
                n = i;
            }
        }
    }
    if (r < 1e-9) return false;
    const Vec3d axis = pts[n] - pts[t];
    Vec3d normal{};
    f64 best = 0.0;
    for (const auto& p : pts) {
        const Vec3d c = cross(axis, p - pts[t]);
        const f64 size = hypot3(c);
        if (size > best) {
            best = size;
            normal = c;
        }
    }
    if (best < 1e-9) return false;
    normal = unitVec3(normal);
    int k = 0;
    if (std::abs(normal.y) > std::abs(vecAxis(normal, k))) k = 1;
    if (std::abs(normal.z) > std::abs(vecAxis(normal, k))) k = 2;
    if (vecAxis(normal, k) < 0.0) normal = normal * -1.0;

    // Match JS: origin = e.reduce((a, p) => g(a, p), [0,0,0]).map(v => v / e.length)
    Vec3d sum{};
    for (const auto& p : pts) sum = sum + p;
    const Vec3d origin{sum.x / static_cast<f64>(pts.size()),
                       sum.y / static_cast<f64>(pts.size()),
                       sum.z / static_cast<f64>(pts.size())};

    const Vec3d u = unitVec3(axis);
    const Vec3d vv = unitVec3(cross(normal, u));
    f64 err = 0.0;
    for (const auto& p : pts) err = std::max(err, std::abs(dot(p - origin, normal)));
    const f64 tol = std::max(1e-7, 1e-6 * std::max(r, 1.0));
    out = {origin, normal, u, vv, err, tol, err <= tol};
    return true;
}

// Matches index.html SurfacePatch.tangentVector(cp, t) L1088-1119
Vec3d cubicEndTangent(const std::array<Vec3d, 4>& c, f64 t) {
    const f64 u = 1.0 - t;
    const f64 b0 = 3.0 * u * u, b1 = 6.0 * u * t, b2 = 3.0 * t * t;
    Vec3d d = (c[1] - c[0]) * b0 + (c[2] - c[1]) * b1 + (c[3] - c[2]) * b2;
    if (dot(d, d) > 1e-24) return d;
    if (t <= 1e-12) {
        for (int i = 1; i < 4; ++i) {
            const Vec3d dv = c[i] - c[0];
            if (dot(dv, dv) > 1e-24) return dv;
        }
    } else if (t >= 1.0 - 1e-12) {
        for (int i = 2; i >= 0; --i) {
            const Vec3d dv = c[3] - c[i];
            if (dot(dv, dv) > 1e-24) return dv;
        }
    } else {
        const Vec3d dd = ((c[2] - c[1] * 2.0 + c[0]) * u + (c[3] - c[2] * 2.0 + c[1]) * t) * 6.0;
        if (dot(dd, dd) > 1e-24) return dd;
    }
    return c[3] - c[0];
}

// Matches index.html nestPlanarRegions(simple, children, eps) L2857-2905
struct NestItem {
    const std::vector<Vec2d>* poly = nullptr;
    f64 area = 0.0;
    u32 component = 0;
    i32 parentRegion = -1;
};

void nestPlanarRegions(std::vector<NestItem>& simple,
                       std::vector<std::vector<size_t>>& children,
                       f64 eps) {
    children.assign(simple.size(), {});
    if (simple.empty()) return;

    auto contains = [eps](const std::vector<Vec2d>& outer, const std::vector<Vec2d>& inner) -> bool {
        const size_t no = outer.size();
        for (const Vec2d& pt : inner) {
            bool inside = false;
            for (size_t i = 0, j = no - 1u; i < no; j = i++) {
                const f64 ax = outer[j].x, ay = outer[j].y;
                const f64 bx = outer[i].x, by = outer[i].y;
                const f64 dx = bx - ax, dy = by - ay;
                if (((ay > pt.y) != (by > pt.y)) && (pt.x < dx * (pt.y - by) / dy + bx)) {
                    inside = !inside;
                }
                const f64 l2 = dx * dx + dy * dy;
                const f64 t = (l2 != 0.0) ? std::max(0.0, std::min(1.0, ((pt.x - ax) * dx + (pt.y - ay) * dy) / l2)) : 0.0;
                if (std::hypot(pt.x - ax - t * dx, pt.y - ay - t * dy) <= eps) return false;
            }
            if (!inside) return false;
        }
        return true;
    };

    struct Box {
        size_t regionIdx = 0;
        size_t order = 0;
        f64 left = 0.0, right = 0.0, bottom = 0.0, top = 0.0;
    };
    f64 minX = std::numeric_limits<f64>::infinity();
    f64 minY = std::numeric_limits<f64>::infinity();
    f64 maxX = -std::numeric_limits<f64>::infinity();
    f64 maxY = -std::numeric_limits<f64>::infinity();
    std::vector<Box> boxes;
    boxes.reserve(simple.size());
    for (size_t idx = 0; idx < simple.size(); ++idx) {
        f64 left = std::numeric_limits<f64>::infinity();
        f64 bottom = std::numeric_limits<f64>::infinity();
        f64 right = -std::numeric_limits<f64>::infinity();
        f64 top = -std::numeric_limits<f64>::infinity();
        for (const Vec2d& p : *simple[idx].poly) {
            left = std::min(left, p.x); right = std::max(right, p.x);
            bottom = std::min(bottom, p.y); top = std::max(top, p.y);
        }
        minX = std::min(minX, left); maxX = std::max(maxX, right);
        minY = std::min(minY, bottom); maxY = std::max(maxY, top);
        boxes.push_back({idx, idx, left, right, bottom, top});
    }
    const bool horizontal = (maxX - minX) >= (maxY - minY);
    std::stable_sort(boxes.begin(), boxes.end(), [&](const Box& a, const Box& b) {
        const f64 la = horizontal ? a.left : a.bottom;
        const f64 lb = horizontal ? b.left : b.bottom;
        if (la != lb) return la < lb;
        return simple[a.regionIdx].area > simple[b.regionIdx].area;
    });

    std::vector<Box> active;
    active.reserve(boxes.size());
    for (const Box& box : boxes) {
        const auto& region = simple[box.regionIdx];
        i32 bestIdx = -1;
        size_t bestOrder = 0;
        f64 bestArea = 0.0;
        size_t count = 0;
        const f64 boxLo = horizontal ? box.left : box.bottom;
        for (size_t i = 0; i < active.size(); ++i) {
            const Box& other = active[i];
            const f64 otherHi = horizontal ? other.right : other.top;
            if (otherHi < boxLo) continue;
            active[count++] = other;
            const auto& cand = simple[other.regionIdx];
            if (other.left > box.left || other.right < box.right || other.top < box.top || other.bottom > box.bottom ||
                cand.component == region.component || cand.area <= region.area ||
                (bestIdx >= 0 && (cand.area > bestArea || (cand.area == bestArea && other.order > bestOrder)))) {
                continue;
            }
            if (contains(*cand.poly, *region.poly)) {
                bestIdx = static_cast<i32>(other.regionIdx);
                bestOrder = other.order;
                bestArea = cand.area;
            }
        }
        active.resize(count);
        active.push_back(box);
        if (bestIdx >= 0) simple[box.regionIdx].parentRegion = bestIdx;
    }
    for (size_t idx = 0; idx < simple.size(); ++idx) {
        const i32 p = simple[idx].parentRegion;
        if (p >= 0) children[static_cast<size_t>(p)].push_back(idx);
    }
}

inline std::vector<u32> reverseHalfLoop(const std::vector<u32>& loop) {
    std::vector<u32> out;
    out.reserve(loop.size());
    for (auto it = loop.rbegin(); it != loop.rend(); ++it) out.push_back(*it ^ 1u);
    return out;
}

inline std::vector<SplineCellEdgeRef> reverseEdgeRefLoop(const std::vector<SplineCellEdgeRef>& loop) {
    std::vector<SplineCellEdgeRef> out;
    out.reserve(loop.size());
    for (auto it = loop.rbegin(); it != loop.rend(); ++it) out.push_back({it->edge, !it->reversed});
    return out;
}

// ============================================================================
// Selection-key 128-bit digest (replaces JSON frameValueKey for selection cache)
// ============================================================================
struct Hash128 {
    u64 a = 0xcbf29ce484222325ull;
    u64 b = 0x84222325cbf29ce4ull;
    void mixByte(u8 byte) {
        a ^= byte; a *= 0x100000001b3ull;
        b ^= static_cast<u64>(byte) + 0x9e3779b97f4a7c15ull + (b << 6) + (b >> 2);
    }
    void mixBytes(const void* data, size_t n) {
        const auto* p = static_cast<const u8*>(data);
        for (size_t i = 0; i < n; ++i) mixByte(p[i]);
    }
    void mixU32(u32 v) { mixBytes(&v, sizeof(v)); }
    void mixU8(u8 v) { mixByte(v); }
    void mixF64(f64 v) { const f64 c = cleanZero(v); mixBytes(&c, sizeof(c)); }
    void mixStr(std::string_view s) { mixU32(static_cast<u32>(s.size())); mixBytes(s.data(), s.size()); }
    std::string hex() const {
        char buf[33];
        std::snprintf(buf, sizeof(buf), "%016llx%016llx",
                      static_cast<unsigned long long>(a), static_cast<unsigned long long>(b));
        return std::string(buf, 32);
    }
};

// ============================================================================
// Span key for coincident parallel-span deduplication (index.html L9870-9874)
// ============================================================================
struct SpanKey {
    u32 a = 0;
    u32 b = 0;
    bool straight = true;
    u64 h[6]{};

    bool operator==(const SpanKey& o) const {
        if (a != o.a || b != o.b || straight != o.straight) return false;
        if (straight) return true;
        return std::memcmp(h, o.h, sizeof(h)) == 0;
    }
};

struct SpanKeyHash {
    size_t operator()(const SpanKey& k) const noexcept {
        u64 x = static_cast<u64>(k.a) * 0x9e3779b97f4a7c15ull ^ static_cast<u64>(k.b) * 0xbf58476d1ce4e5b9ull ^ (k.straight ? 1ull : 0ull);
        if (!k.straight) {
            for (int i = 0; i < 6; ++i) x ^= k.h[i] + 0x9e3779b97f4a7c15ull + (x << 6) + (x >> 2);
        }
        return static_cast<size_t>(x);
    }
};

inline u64 f64BitsClean(f64 v) {
    const f64 c = cleanZero(v);
    u64 bits = 0;
    std::memcpy(&bits, &c, sizeof(bits));
    return bits;
}

SpanKey makeSpanKey(const SplineCageData& cage, const SplineSegment& seg) {
    const bool forward = cage.vertices[seg.a].id < cage.vertices[seg.b].id;
    SpanKey key{};
    key.a = forward ? seg.a : seg.b;
    key.b = forward ? seg.b : seg.a;
    key.straight = spline_sampling::isStraightCubic(
        cage.vertices[seg.a].pos, cage.vertices[seg.b].pos, seg.ha, seg.hb);
    if (!key.straight) {
        const Vec3d& h0 = forward ? seg.ha : seg.hb;
        const Vec3d& h1 = forward ? seg.hb : seg.ha;
        key.h[0] = f64BitsClean(h0.x); key.h[1] = f64BitsClean(h0.y); key.h[2] = f64BitsClean(h0.z);
        key.h[3] = f64BitsClean(h1.x); key.h[4] = f64BitsClean(h1.y); key.h[5] = f64BitsClean(h1.z);
    }
    return key;
}

// ============================================================================
// Core graph / extractCells port (index.html L2906-4224)
// ============================================================================
struct ExNode {
    u32 origKey = 0; // Original vertex index, or >= cageVertCount for virtual pinched-fan splits
    Vec3d p{};
};

struct ExEdgeInput {
    u32 origSegIdx = 0;
    u32 a = 0; // Node index in current node vector
    u32 b = 0;
    bool boundary = false;
    Vec3d ta{};
    Vec3d tb{};
};

struct ExEdge {
    u32 origSegIdx = 0;
    u32 a = 0;
    u32 b = 0;
    bool boundary = false;
    bool straight = false;
    std::array<Vec3d, 4> cp{};
    Vec3d chord{};
    f64 chordLen = 0.0;
};

struct ExPlane {
    Vec3d n{};
    Vec3d origin{};
    Vec3d u{};
    Vec3d v{};
    f64 d = 0.0;
    u32 order = 0;
    std::vector<u32> seeds;

    Vec2d project(const Vec3d& p) const {
        const Vec3d rel = p - origin;
        return {dot(rel, u), dot(rel, v)};
    }
};

struct ExGraph {
    std::vector<u32> nodeKeys;
    std::vector<Vec3d> nodes;
    std::vector<ExEdge> edges;
    std::vector<std::vector<u32>> adj;
    f64 eps = 1e-7;
    f64 scale = 1.0;
    u32 curveSamples = 16;

    u32 from(u32 he) const { return (he & 1u) ? edges[he >> 1u].b : edges[he >> 1u].a; }
    u32 to(u32 he) const { return (he & 1u) ? edges[he >> 1u].a : edges[he >> 1u].b; }

    bool continues(u32 he1, u32 he2) const {
        const u32 e1 = he1 >> 1u;
        const u32 e2 = he2 >> 1u;
        if (!edges[e1].straight || !edges[e2].straight) return false;
        const Vec3d& a = edges[e1].chord;
        const Vec3d& b = edges[e2].chord;
        const f64 sgn = ((he1 & 1u) == (he2 & 1u)) ? 1.0 : -1.0;
        return (sgn * dot(a, b) > 0.0) &&
               (hypot3(cross(a, b)) < 1e-9 * edges[e1].chordLen * edges[e2].chordLen);
    }

    std::vector<Vec3d> sampleHalfEdge(u32 he) const {
        const auto& e = edges[he >> 1u];
        const auto& cp = e.cp;
        const Vec3d& axis = e.chord;
        const f64 l2 = dot(axis, axis);
        const f64 a0 = dot(cp[1] - cp[0], axis);
        const f64 a1 = dot(cp[2] - cp[0], axis);
        bool straightMono = (a0 >= 0.0 && a1 <= l2 && a0 <= a1);
        if (straightMono) {
            for (int k = 0; k < 4; ++k) {
                if (hypot3(cross(cp[k] - cp[0], axis)) > l2 * 1e-13) {
                    straightMono = false;
                    break;
                }
            }
        }
        std::vector<Vec3d> out;
        if (straightMono) {
            if (he & 1u) out = {cp[3], cp[0]};
            else out = {cp[0], cp[3]};
            return out;
        }
        out.reserve(curveSamples + 1u);
        for (u32 i = 0; i <= curveSamples; ++i) {
            const f64 t = static_cast<f64>(i) / static_cast<f64>(curveSamples);
            const f64 s = 1.0 - t;
            out.push_back(cp[0] * (s * s * s) + cp[1] * (3.0 * s * s * t) + cp[2] * (3.0 * s * t * t) + cp[3] * (t * t * t));
        }
        if (he & 1u) std::reverse(out.begin(), out.end());
        return out;
    }

    bool fitPlane(std::span<const Vec3d> pts, ExPlane& out) const {
        if (pts.empty()) return false;
        const Vec3d i0 = pts[0];
        bool hasL = false;
        Vec3d l{};
        for (const Vec3d& p : pts) {
            const Vec3d dv = p - i0;
            if (hypot3(dv) > eps) { l = dv; hasL = true; break; }
        }
        if (!hasL) return false;
        const f64 lLen = hypot3(l);
        bool hasC = false;
        Vec3d n{};
        for (const Vec3d& p : pts) {
            const Vec3d cr = cross(l, p - i0);
            if (hypot3(cr) > eps * lLen) { n = unitVec3Tight(cr); hasC = true; break; }
        }
        if (!hasC) return false;
        for (const Vec3d& p : pts) {
            if (std::abs(dot(n, p - i0)) > eps) return false;
        }
        int axis = -1;
        if (std::abs(n.x) > 1e-10) axis = 0;
        else if (std::abs(n.y) > 1e-10) axis = 1;
        else if (std::abs(n.z) > 1e-10) axis = 2;
        if (axis >= 0 && vecAxis(n, axis) < 0.0) n = n * -1.0;

        const Vec3d ref = (std::abs(n.x) < 0.8) ? Vec3d{1.0, 0.0, 0.0} : Vec3d{0.0, 1.0, 0.0};
        const Vec3d u = unitVec3Tight(cross(n, ref));
        const Vec3d v = cross(n, u);
        out = {n, i0, u, v, dot(n, i0), 0u, {}};
        return true;
    }
};

struct ExCandidate {
    std::vector<std::vector<u32>> loops;
    std::vector<u32> edgeIds;
    bool planar = false;
    bool hasArea = false;
    f64 area = 0.0;
    u32 sides = 0;
    f64 cost = 0.0;
};

struct ShellCheck {
    bool valid = false;
    std::vector<i8> flip;
    u32 components = 0;
    std::vector<u32> pinchedVertices;
};

struct SearchStats {
    u32 searchNodes = 0;
    bool selectionSearchComplete = true;
    u32 improvingSolutions = 0;
    bool hasScore = false;
    f64 score = 0.0;
    bool ambiguousSelection = false;
    bool forcedSelection = false;
    bool searchLimited = false;
    u32 ignoredAmbiguousCells = 0;
    u32 independentSearches = 0;
};

bool buildExGraph(const std::vector<ExNode>& inNodes,
                  const std::vector<ExEdgeInput>& inEdges,
                  f64 tolerance,
                  u32 curveSamples,
                  ExGraph& G,
                  std::string* outError) {
    if (inNodes.empty()) {
        if (outError) *outError = "Empty cage";
        return false;
    }
    G = ExGraph{};
    G.curveSamples = curveSamples;
    std::unordered_map<u32, u32> keyToIdx;
    keyToIdx.reserve(inNodes.size() * 2u);
    G.nodeKeys.reserve(inNodes.size());
    G.nodes.reserve(inNodes.size());

    Vec3d lo{std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
    Vec3d hi{-std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity()};
    for (const auto& nd : inNodes) {
        if (keyToIdx.contains(nd.origKey)) {
            if (outError) *outError = "Duplicate node id";
            return false;
        }
        if (!isFiniteVec3(nd.p)) {
            if (outError) *outError = "Invalid position";
            return false;
        }
        const u32 idx = static_cast<u32>(G.nodes.size());
        keyToIdx.emplace(nd.origKey, idx);
        G.nodeKeys.push_back(nd.origKey);
        G.nodes.push_back(nd.p);
        lo.x = std::min(lo.x, nd.p.x); lo.y = std::min(lo.y, nd.p.y); lo.z = std::min(lo.z, nd.p.z);
        hi.x = std::max(hi.x, nd.p.x); hi.y = std::max(hi.y, nd.p.y); hi.z = std::max(hi.z, nd.p.z);
    }
    const f64 maxExt = std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z});
    G.scale = (maxExt != 0.0) ? maxExt : 1.0;
    G.eps = tolerance * G.scale;

    G.edges.reserve(inEdges.size());
    G.adj.resize(G.nodes.size());
    for (size_t idx = 0; idx < inEdges.size(); ++idx) {
        const auto& ie = inEdges[idx];
        if (ie.a >= inNodes.size() || ie.b >= inNodes.size() || ie.a == ie.b) {
            if (outError) *outError = "Unknown endpoint or self-loop";
            return false;
        }
        const Vec3d& pa = G.nodes[ie.a];
        const Vec3d& pb = G.nodes[ie.b];
        const Vec3d chord = pb - pa;
        const f64 chLen = hypot3(chord);
        if (chLen < G.eps) {
            if (outError) *outError = "Coincident endpoints";
            return false;
        }
        if (!isFiniteVec3(ie.ta) || !isFiniteVec3(ie.tb)) {
            if (outError) *outError = "Invalid derivative";
            return false;
        }
        ExEdge e{};
        e.origSegIdx = ie.origSegIdx;
        e.a = ie.a;
        e.b = ie.b;
        e.boundary = ie.boundary;
        e.chord = chord;
        e.chordLen = chLen;
        // Exact match with index.html L2947: cp = [pa, pa + ta/3, pb - tb/3, pb]
        e.cp[0] = pa;
        e.cp[1] = pa + ie.ta * (1.0 / 3.0);
        e.cp[2] = pb - ie.tb * (1.0 / 3.0);
        e.cp[3] = pb;
        e.straight = true;
        for (int k = 0; k < 4; ++k) {
            if (hypot3(cross(e.cp[k] - e.cp[0], chord)) > G.eps * chLen) {
                e.straight = false;
                break;
            }
        }
        const u32 ei = static_cast<u32>(G.edges.size());
        G.edges.push_back(e);
        G.adj[e.a].push_back(2u * ei);
        G.adj[e.b].push_back(2u * ei + 1u);
    }
    return true;
}

u32 effectiveLoopSides(const ExGraph& G, const std::vector<u32>& loop) {
    u32 sides = 0;
    const size_t n = loop.size();
    for (size_t s = 0; s < n; ++s) {
        if (!G.continues(loop[(s + n - 1u) % n], loop[s])) ++sides;
    }
    return sides;
}

bool loopHasChord(const ExGraph& G, const std::vector<u32>& loop) {
    std::unordered_set<u32> verts;
    std::unordered_set<u32> usedEdges;
    std::unordered_set<u64> pairKeys;
    const u64 nNodes = static_cast<u64>(G.nodes.size());
    for (u32 he : loop) {
        const u32 u = G.from(he);
        const u32 v = G.to(he);
        verts.insert(u);
        usedEdges.insert(he >> 1u);
        const u32 lo = std::min(u, v), hi = std::max(u, v);
        pairKeys.insert(static_cast<u64>(lo) * nNodes + hi);
    }
    for (u32 u : verts) {
        for (u32 he : G.adj[u]) {
            const u32 eid = he >> 1u;
            if (usedEdges.contains(eid)) continue;
            const auto& e = G.edges[eid];
            if (verts.contains(e.a) && verts.contains(e.b)) {
                const u32 lo = std::min(e.a, e.b), hi = std::max(e.a, e.b);
                if (!pairKeys.contains(static_cast<u64>(lo) * nNodes + hi)) return true;
            }
        }
    }
    return false;
}

bool digonNeighborsValid(const ExGraph& G, const std::vector<u32>& loop) {
    if (loop.size() != 2u) return true;
    const u32 u = G.from(loop[0]);
    const u32 v = G.to(loop[0]);
    std::vector<u32> parallel;
    for (u32 he : G.adj[u]) {
        if (G.to(he) == v) parallel.push_back(he);
    }
    if (parallel.size() <= 2u) return true;
    const Vec3d f = G.nodes[u];
    const Vec3d h = unitVec3Tight(G.nodes[v] - f);
    const u32 d0 = loop[0] >> 1u;
    const u32 d1 = loop[1] >> 1u;
    for (f64 param : {0.25, 0.5, 0.75}) {
        struct Entry { u32 edge; Vec3d r; };
        std::vector<Entry> entries;
        for (u32 he : parallel) {
            const auto& raw = G.edges[he >> 1u].cp;
            const std::array<Vec3d, 4> cp = (he & 1u)
                ? std::array<Vec3d, 4>{raw[3], raw[2], raw[1], raw[0]}
                : raw;
            const f64 om = 1.0 - param;
            const Vec3d p = cp[0] * (om * om * om) + cp[1] * (3.0 * om * om * param) +
                            cp[2] * (3.0 * om * param * param) + cp[3] * (param * param * param);
            const Vec3d m = p - f;
            const Vec3d g = m - h * dot(m, h);
            if (hypot3(g) > G.eps) entries.push_back({he >> 1u, unitVec3Tight(g)});
        }
        const Entry* cPtr = nullptr;
        const Entry* pPtr = nullptr;
        for (const auto& e : entries) {
            if (e.edge == d0) cPtr = &e;
            else if (e.edge == d1) pPtr = &e;
        }
        if (!cPtr || !pPtr) continue;
        auto angleFromC = [&](const Vec3d& r) -> f64 {
            f64 t = std::atan2(dot(h, cross(cPtr->r, r)), dot(cPtr->r, r));
            if (t < 0.0) t += kTwoPi;
            return t;
        };
        const f64 gAng = angleFromC(pPtr->r);
        constexpr f64 kB = 1e-7;
        bool vOk = gAng <= kPiD + kB;
        bool yOk = (kTwoPi - gAng) <= kPiD + kB;
        for (const auto& e : entries) {
            if (e.edge == d0 || e.edge == d1) continue;
            const f64 a = angleFromC(e.r);
            if (a > kB && a < gAng - kB) vOk = false;
            if (a > gAng + kB && a < kTwoPi - kB) yOk = false;
        }
        if (!vOk && !yOk) return false;
    }
    return true;
}

f64 polySignedArea2D(const std::vector<Vec2d>& poly) {
    f64 sum = 0.0;
    const size_t n = poly.size();
    for (size_t i = 0; i < n; ++i) {
        const Vec2d& p = poly[i];
        const Vec2d& q = poly[(i + 1u) % n];
        sum += p.x * q.y - p.y * q.x;
    }
    return 0.5 * sum;
}

ShellCheck checkClosedShell(const ExGraph& G, const std::vector<ExCandidate>& S, const std::vector<u32>& chosen) {
    ShellCheck out{};
    const size_t m = G.edges.size();
    struct Inc { u32 si; u8 sign; };
    std::vector<std::vector<Inc>> inc(m);
    std::vector<std::unordered_map<u32, std::vector<u32>>> vlink(G.nodes.size());
    for (u32 si = 0; si < static_cast<u32>(chosen.size()); ++si) {
        for (const auto& lp : S[chosen[si]].loops) {
            const size_t L = lp.size();
            for (size_t t = 0; t < L; ++t) {
                const u32 he = lp[t];
                const u32 prev = lp[(t + L - 1u) % L];
                const u32 lv = G.from(he);
                const u32 c = prev >> 1u;
                const u32 u = he >> 1u;
                inc[u].push_back({si, static_cast<u8>(he & 1u)});
                vlink[lv][c].push_back(u);
                vlink[lv][u].push_back(c);
            }
        }
    }
    for (const auto& list : inc) {
        if (list.size() != 2u) return out;
    }
    for (u32 v = 0; v < static_cast<u32>(vlink.size()); ++v) {
        const auto& mp = vlink[v];
        if (mp.empty()) return out;
        for (const auto& [_, nb] : mp) if (nb.size() != 2u) return out;
        std::unordered_set<u32> seen;
        u32 fans = 0;
        for (const auto& [eid, _] : mp) {
            if (seen.contains(eid)) continue;
            ++fans;
            std::vector<u32> st{eid};
            while (!st.empty()) {
                const u32 cur = st.back(); st.pop_back();
                if (!seen.insert(cur).second) continue;
                for (u32 nb : mp.at(cur)) if (!seen.contains(nb)) st.push_back(nb);
            }
        }
        if (fans > 1u) out.pinchedVertices.push_back(v);
    }
    std::vector<std::vector<std::pair<u32, i8>>> adj(chosen.size());
    for (const auto& list : inc) {
        const Inc e0 = list[0], e1 = list[1];
        const i8 diff = (e0.sign == e1.sign) ? 1 : 0;
        adj[e0.si].push_back({e1.si, diff});
        adj[e1.si].push_back({e0.si, diff});
    }
    out.flip.assign(chosen.size(), -1);
    u32 comps = 0;
    for (size_t i = 0; i < chosen.size(); ++i) {
        if (out.flip[i] >= 0) continue;
        ++comps;
        out.flip[i] = 0;
        std::vector<u32> st{static_cast<u32>(i)};
        while (!st.empty()) {
            const u32 u = st.back(); st.pop_back();
            for (const auto& [v, diff] : adj[u]) {
                const i8 want = static_cast<i8>(out.flip[u] ^ diff);
                if (out.flip[v] < 0) {
                    out.flip[v] = want;
                    st.push_back(v);
                } else if (out.flip[v] != want) {
                    return ShellCheck{};
                }
            }
        }
    }
    out.valid = true;
    out.components = comps;
    return out;
}

ShellCheck checkOpenShell(const ExGraph& G, const std::vector<ExCandidate>& S, const std::vector<u32>& chosen) {
    ShellCheck out{};
    struct Inc { u32 si; u8 sign; };
    std::vector<std::vector<Inc>> inc(G.edges.size());
    std::vector<std::unordered_map<u32, std::vector<u32>>> vlink(G.nodes.size());
    for (u32 si = 0; si < static_cast<u32>(chosen.size()); ++si) {
        for (const auto& lp : S[chosen[si]].loops) {
            const size_t L = lp.size();
            for (size_t k = 0; k < L; ++k) {
                const u32 he = lp[k];
                const u32 prev = lp[(k + L - 1u) % L];
                const u32 eid = he >> 1u;
                const u32 peid = prev >> 1u;
                const u32 v = G.from(he);
                if (inc[eid].size() >= 2u) return out;
                inc[eid].push_back({si, static_cast<u8>(he & 1u)});
                vlink[v][peid].push_back(eid);
                vlink[v][eid].push_back(peid);
            }
        }
    }
    std::vector<std::vector<std::pair<u32, i8>>> adj(chosen.size());
    for (const auto& list : inc) {
        if (list.size() == 2u) {
            const i8 diff = (list[0].sign == list[1].sign) ? 1 : 0;
            adj[list[0].si].push_back({list[1].si, diff});
            adj[list[1].si].push_back({list[0].si, diff});
        }
    }
    out.flip.assign(chosen.size(), -1);
    u32 comps = 0;
    for (size_t i = 0; i < chosen.size(); ++i) {
        if (out.flip[i] >= 0) continue;
        ++comps;
        out.flip[i] = 0;
        std::vector<u32> st{static_cast<u32>(i)};
        while (!st.empty()) {
            const u32 u = st.back(); st.pop_back();
            for (const auto& [v, diff] : adj[u]) {
                const i8 want = static_cast<i8>(out.flip[u] ^ diff);
                if (out.flip[v] < 0) {
                    out.flip[v] = want;
                    st.push_back(v);
                } else if (out.flip[v] != want) {
                    return ShellCheck{};
                }
            }
        }
    }
    for (u32 v = 0; v < static_cast<u32>(vlink.size()); ++v) {
        const auto& mp = vlink[v];
        if (mp.empty()) continue;
        std::unordered_set<u32> seen;
        u32 fans = 0;
        for (const auto& [eid, _] : mp) {
            if (seen.contains(eid)) continue;
            ++fans;
            std::vector<u32> st{eid};
            while (!st.empty()) {
                const u32 cur = st.back(); st.pop_back();
                if (!seen.insert(cur).second) continue;
                for (u32 nb : mp.at(cur)) if (!seen.contains(nb)) st.push_back(nb);
            }
        }
        if (fans > 1u) out.pinchedVertices.push_back(v);
    }
    out.valid = true;
    out.components = comps;
    return out;
}

bool findOrientConflict(size_t nodeCount,
                        const std::vector<std::vector<std::pair<u32, i8>>>& adj,
                        u32 activeLimit,
                        std::vector<u32>& outCycle) {
    std::vector<i8> flip(nodeCount, -1);
    std::vector<i32> parent(nodeCount, -1);
    std::vector<i32> depth(nodeCount, 0);
    for (size_t start = 0; start < nodeCount; ++start) {
        if (flip[start] >= 0 || adj[start].empty()) continue;
        flip[start] = 0;
        std::vector<u32> q{static_cast<u32>(start)};
        for (size_t head = 0; head < q.size(); ++head) {
            const u32 u = q[head];
            for (const auto& [v, diff] : adj[u]) {
                const i8 want = static_cast<i8>(flip[u] ^ diff);
                if (flip[v] < 0) {
                    flip[v] = want;
                    parent[v] = static_cast<i32>(u);
                    depth[v] = depth[u] + 1;
                    q.push_back(v);
                } else if (flip[v] != want) {
                    std::unordered_set<u32> cyc;
                    i32 a = static_cast<i32>(u), b = static_cast<i32>(v);
                    while (depth[a] > depth[b]) {
                        if (static_cast<u32>(a) < activeLimit) cyc.insert(static_cast<u32>(a));
                        a = parent[a];
                    }
                    while (depth[b] > depth[a]) {
                        if (static_cast<u32>(b) < activeLimit) cyc.insert(static_cast<u32>(b));
                        b = parent[b];
                    }
                    while (a != b) {
                        if (static_cast<u32>(a) < activeLimit) cyc.insert(static_cast<u32>(a));
                        if (static_cast<u32>(b) < activeLimit) cyc.insert(static_cast<u32>(b));
                        a = parent[a];
                        b = parent[b];
                    }
                    if (a >= 0 && static_cast<u32>(a) < activeLimit) cyc.insert(static_cast<u32>(a));
                    outCycle.assign(cyc.begin(), cyc.end());
                    return true;
                }
            }
        }
    }
    return false;
}

struct SubComponent {
    ExGraph G;
    std::vector<ExCandidate> S;
    std::vector<u32> candMap;
};

bool splitComponents(const ExGraph& G, const std::vector<ExCandidate>& S, std::vector<SubComponent>& out) {
    std::vector<u32> parent(G.edges.size());
    std::iota(parent.begin(), parent.end(), 0u);
    auto findRoot = [&](u32 x) {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    };
    for (const auto& cand : S) {
        if (cand.edgeIds.empty()) continue;
        const u32 r0 = findRoot(cand.edgeIds[0]);
        for (u32 eid : cand.edgeIds) parent[findRoot(eid)] = r0;
    }
    std::unordered_map<u32, std::vector<u32>> groups;
    std::vector<u32> groupOrder;
    for (u32 i = 0; i < static_cast<u32>(G.edges.size()); ++i) {
        const u32 r = findRoot(i);
        if (!groups.contains(r)) groupOrder.push_back(r);
        groups[r].push_back(i);
    }
    if (groups.size() < 2u) return false;

    out.clear();
    out.reserve(groupOrder.size());
    for (u32 root : groupOrder) {
        const auto& edgeList = groups[root];
        SubComponent sc{};
        sc.G.eps = G.eps;
        sc.G.scale = G.scale;
        sc.G.curveSamples = G.curveSamples;
        std::unordered_map<u32, u32> emap;
        std::unordered_map<u32, u32> vmap;
        std::vector<u32> verts;
        for (size_t idx = 0; idx < edgeList.size(); ++idx) {
            const u32 origE = edgeList[idx];
            emap.emplace(origE, static_cast<u32>(idx));
            const auto& e = G.edges[origE];
            for (u32 v : {e.a, e.b}) {
                if (!vmap.contains(v)) {
                    vmap.emplace(v, static_cast<u32>(verts.size()));
                    verts.push_back(v);
                }
            }
        }
        sc.G.nodes.reserve(verts.size());
        sc.G.nodeKeys.reserve(verts.size());
        for (u32 origV : verts) {
            sc.G.nodes.push_back(G.nodes[origV]);
            sc.G.nodeKeys.push_back(G.nodeKeys[origV]);
        }
        sc.G.adj.resize(verts.size());
        sc.G.edges.reserve(edgeList.size());
        for (size_t idx = 0; idx < edgeList.size(); ++idx) {
            ExEdge e = G.edges[edgeList[idx]];
            e.a = vmap[e.a];
            e.b = vmap[e.b];
            sc.G.edges.push_back(e);
            sc.G.adj[e.a].push_back(2u * static_cast<u32>(idx));
            sc.G.adj[e.b].push_back(2u * static_cast<u32>(idx) + 1u);
        }
        for (u32 ci = 0; ci < static_cast<u32>(S.size()); ++ci) {
            if (!S[ci].edgeIds.empty() && emap.contains(S[ci].edgeIds[0])) {
                sc.candMap.push_back(ci);
                ExCandidate c = S[ci];
                for (u32& eid : c.edgeIds) eid = emap[eid];
                for (auto& lp : c.loops) {
                    for (u32& he : lp) he = 2u * emap[he >> 1u] + (he & 1u);
                }
                sc.S.push_back(std::move(c));
            }
        }
        out.push_back(std::move(sc));
    }
    return true;
}

bool solveClosedShell(const ExGraph& G,
                      const std::vector<ExCandidate>& S,
                      u32 maxSearchNodes,
                      bool partitioned,
                      std::vector<u32>& outChosen,
                      SearchStats& stats);

std::vector<u32> solveOpenComponent(const ExGraph& G,
                                    const std::vector<ExCandidate>& S,
                                    u32 budget,
                                    SearchStats& stats) {
    if (S.empty()) return {};
    const size_t m = G.edges.size();
    const size_t k = S.size();
    std::vector<std::vector<u32>> inc(m);
    std::vector<std::unordered_map<u32, u8>> candEdgeSigns(k);
    struct Corner { u32 v; u32 peid; u32 eid; };
    std::vector<std::vector<Corner>> candCorners(k);
    std::vector<std::vector<u32>> candVerts(k);
    for (size_t i = 0; i < k; ++i) {
        std::unordered_set<u32> vset;
        for (const auto& lp : S[i].loops) {
            const size_t L = lp.size();
            for (size_t j = 0; j < L; ++j) {
                const u32 he = lp[j];
                const u32 prev = lp[(j + L - 1u) % L];
                const u32 eid = he >> 1u;
                const u32 peid = prev >> 1u;
                const u32 v = G.from(he);
                candEdgeSigns[i][eid] = static_cast<u8>(he & 1u);
                inc[eid].push_back(static_cast<u32>(i));
                candCorners[i].push_back({v, peid, eid});
                vset.insert(v);
            }
        }
        candVerts[i].assign(vset.begin(), vset.end());
    }
    std::vector<u8> isActive(k, 0u);
    for (size_t eid = 0; eid < m; ++eid) {
        if (inc[eid].size() > 2u) {
            for (u32 ci : inc[eid]) isActive[ci] = 1u;
        }
    }
    struct FixedOrient {
        std::vector<u32> fixed;
        std::vector<i8> flip;
        std::vector<i32> comp;
        bool demoted = false;
    };
    auto checkFixedOrient = [&]() -> FixedOrient {
        FixedOrient fo{};
        std::vector<i32> fixedPos(k, -1);
        for (u32 i = 0; i < static_cast<u32>(k); ++i) {
            if (!isActive[i]) {
                fixedPos[i] = static_cast<i32>(fo.fixed.size());
                fo.fixed.push_back(i);
            }
        }
        std::vector<std::vector<std::pair<u32, i8>>> fadj(fo.fixed.size());
        for (size_t eid = 0; eid < m; ++eid) {
            if (inc[eid].size() != 2u) continue;
            const i32 a = fixedPos[inc[eid][0]];
            const i32 b = fixedPos[inc[eid][1]];
            if (a < 0 || b < 0) continue;
            const i8 diff = (candEdgeSigns[inc[eid][0]].at(static_cast<u32>(eid)) ==
                             candEdgeSigns[inc[eid][1]].at(static_cast<u32>(eid))) ? 1 : 0;
            fadj[a].push_back({static_cast<u32>(b), diff});
            fadj[b].push_back({static_cast<u32>(a), diff});
        }
        fo.flip.assign(fo.fixed.size(), -1);
        fo.comp.assign(fo.fixed.size(), -1);
        i32 comps = 0;
        for (size_t start = 0; start < fo.fixed.size(); ++start) {
            if (fo.flip[start] >= 0) continue;
            const i32 cid = comps++;
            std::vector<u32> members{static_cast<u32>(start)};
            fo.flip[start] = 0;
            fo.comp[start] = cid;
            bool bad = false;
            for (size_t head = 0; head < members.size(); ++head) {
                const u32 u = members[head];
                for (const auto& [v, diff] : fadj[u]) {
                    const i8 want = static_cast<i8>(fo.flip[u] ^ diff);
                    if (fo.flip[v] < 0) {
                        fo.flip[v] = want;
                        fo.comp[v] = cid;
                        members.push_back(v);
                    } else if (fo.flip[v] != want) {
                        bad = true;
                    }
                }
            }
            if (bad) {
                fo.demoted = true;
                for (u32 idx : members) isActive[fo.fixed[idx]] = 1u;
            }
        }
        return fo;
    };
    FixedOrient fo = checkFixedOrient();
    if (fo.demoted) fo = checkFixedOrient();

    std::vector<u32> fixed = fo.fixed;
    std::vector<u32> active;
    for (u32 i = 0; i < static_cast<u32>(k); ++i) if (isActive[i]) active.push_back(i);
    if (active.empty()) return fixed;

    struct FixedEdgeInfo { i32 comp; u8 effSign; };
    std::unordered_map<u32, FixedEdgeInfo> fixedEdgeInfo;
    std::unordered_map<u32, std::vector<std::pair<u32, u32>>> fixedCornersAtVert;
    for (size_t fi = 0; fi < fixed.size(); ++fi) {
        const u32 ci = fixed[fi];
        const i32 cid = fo.comp[fi];
        const u8 fl = static_cast<u8>(fo.flip[fi]);
        for (const auto& [eid, sign] : candEdgeSigns[ci]) {
            bool touchesActive = false;
            for (u32 j : inc[eid]) if (isActive[j]) { touchesActive = true; break; }
            if (touchesActive) fixedEdgeInfo[eid] = {cid, static_cast<u8>(sign ^ fl)};
        }
        for (const auto& c : candCorners[ci]) {
            fixedCornersAtVert[c.v].push_back({c.peid, c.eid});
        }
    }

    // Cluster active candidates sharing edges or vertices
    std::vector<u32> uf(active.size());
    std::iota(uf.begin(), uf.end(), 0u);
    auto ufFind = [&](u32 x) {
        while (uf[x] != x) { uf[x] = uf[uf[x]]; x = uf[x]; }
        return x;
    };
    auto ufUnion = [&](u32 a, u32 b) {
        const u32 ra = ufFind(a), rb = ufFind(b);
        if (ra != rb) uf[rb] = ra;
    };
    std::unordered_map<u32, u32> edgeOwner, vertOwner;
    for (u32 ai = 0; ai < static_cast<u32>(active.size()); ++ai) {
        const u32 ci = active[ai];
        for (u32 eid : S[ci].edgeIds) {
            auto it = edgeOwner.find(eid);
            if (it == edgeOwner.end()) edgeOwner.emplace(eid, ai);
            else ufUnion(it->second, ai);
        }
        for (u32 v : candVerts[ci]) {
            auto it = vertOwner.find(v);
            if (it == vertOwner.end()) vertOwner.emplace(v, ai);
            else ufUnion(it->second, ai);
        }
    }
    std::unordered_map<u32, std::vector<u32>> clusterMap;
    std::vector<u32> clusterOrder;
    for (u32 ai = 0; ai < static_cast<u32>(active.size()); ++ai) {
        const u32 root = ufFind(ai);
        if (!clusterMap.contains(root)) clusterOrder.push_back(root);
        clusterMap[root].push_back(active[ai]);
    }
    const u32 clusterBudget = std::max<u32>(1000u, budget / static_cast<u32>(clusterOrder.size()));
    std::vector<u32> kept = fixed;
    u32 totalNodes = 0;
    bool anyAmbiguous = false;
    bool allComplete = true;
    bool anyLimited = false;
    u32 totalIgnored = 0;

    for (u32 root : clusterOrder) {
        const auto& clusterCands = clusterMap[root];
        const size_t r = clusterCands.size();
        std::vector<u32> localEdges, clusterVerts;
        std::unordered_map<u32, u32> edgeToLocal, vertToLocal;
        for (size_t ci = 0; ci < r; ++ci) {
            const u32 gci = clusterCands[ci];
            for (u32 eid : S[gci].edgeIds) {
                if (!edgeToLocal.contains(eid)) {
                    edgeToLocal.emplace(eid, static_cast<u32>(localEdges.size()));
                    localEdges.push_back(eid);
                }
            }
            for (u32 v : candVerts[gci]) {
                if (!vertToLocal.contains(v)) {
                    vertToLocal.emplace(v, static_cast<u32>(clusterVerts.size()));
                    clusterVerts.push_back(v);
                }
            }
        }
        const size_t elen = localEdges.size();
        const size_t vlen = clusterVerts.size();
        std::vector<u8> baseDeg(elen, 0u);
        std::vector<u8> hasEdgeFixed(elen, 0u);
        std::vector<FixedEdgeInfo> edgeFixed(elen);
        struct ActiveEntry { u32 ci; u8 sign; };
        std::vector<std::vector<ActiveEntry>> edgeActive(elen);
        std::vector<std::vector<u32>> candLocalEdges(r);
        std::vector<f64> candCost(r, 0.0);
        struct VertCorner { u32 ci; u32 peid; u32 eid; };
        std::vector<std::vector<VertCorner>> vertActiveCorners(vlen);
        std::vector<std::vector<std::pair<u32, u32>>> fixedVEdges(vlen);

        for (size_t le = 0; le < elen; ++le) {
            if (auto it = fixedEdgeInfo.find(localEdges[le]); it != fixedEdgeInfo.end()) {
                baseDeg[le] = 1u;
                hasEdgeFixed[le] = 1u;
                edgeFixed[le] = it->second;
            }
        }
        for (size_t lv = 0; lv < vlen; ++lv) {
            if (auto it = fixedCornersAtVert.find(clusterVerts[lv]); it != fixedCornersAtVert.end()) {
                fixedVEdges[lv] = it->second;
            }
        }
        for (size_t ci = 0; ci < r; ++ci) {
            const u32 gci = clusterCands[ci];
            candCost[ci] = S[gci].cost;
            for (const auto& [eid, sign] : candEdgeSigns[gci]) {
                const u32 le = edgeToLocal[eid];
                candLocalEdges[ci].push_back(le);
                edgeActive[le].push_back({static_cast<u32>(ci), sign});
            }
            for (const auto& c : candCorners[gci]) {
                vertActiveCorners[vertToLocal[c.v]].push_back({static_cast<u32>(ci), c.peid, c.eid});
            }
        }
        std::vector<u16> deg(elen), lockedDeg(elen);
        for (size_t le = 0; le < elen; ++le) {
            deg[le] = static_cast<u16>(baseDeg[le] + edgeActive[le].size());
            lockedDeg[le] = baseDeg[le];
        }
        std::vector<u8> alive(r, 1u), locked(r, 0u);
        u32 unused = 0, dropped = 0;
        f64 keptCost = 0.0;
        for (size_t ci = 0; ci < r; ++ci) keptCost += candCost[ci];

        u32 bestU = std::numeric_limits<u32>::max();
        u32 bestDropped = std::numeric_limits<u32>::max();
        u32 bestPinched = std::numeric_limits<u32>::max();
        f64 bestCost = std::numeric_limits<f64>::infinity();
        std::vector<u32> bestSet;
        bool hasBestSet = false;
        std::unordered_set<u32> common;
        bool ambiguous = false;
        u32 nodes = 0;
        bool limited = false;

        auto dropCand = [&](u32 ci) {
            alive[ci] = 0u; ++dropped; keptCost -= candCost[ci];
            for (u32 le : candLocalEdges[ci]) if (--deg[le] == 0u) ++unused;
        };
        auto undropCand = [&](u32 ci) {
            alive[ci] = 1u; --dropped; keptCost += candCost[ci];
            for (u32 le : candLocalEdges[ci]) if (deg[le]++ == 0u) --unused;
        };
        auto lockCand = [&](u32 ci) -> bool {
            locked[ci] = 1u;
            bool ok = true;
            for (u32 le : candLocalEdges[ci]) if (++lockedDeg[le] > 2u) ok = false;
            if (!ok) {
                for (u32 le : candLocalEdges[ci]) --lockedDeg[le];
                locked[ci] = 0u;
                return false;
            }
            return true;
        };
        auto unlockCand = [&](u32 ci) {
            locked[ci] = 0u;
            for (u32 le : candLocalEdges[ci]) --lockedDeg[le];
        };
        auto newUnused = [&](u32 ci) -> u32 {
            u32 cnt = 0;
            for (u32 le : candLocalEdges[ci]) if (deg[le] == 1u) ++cnt;
            return cnt;
        };
        auto overHits = [&](u32 ci) -> u32 {
            u32 cnt = 0;
            for (u32 le : candLocalEdges[ci]) if (deg[le] > 2u) ++cnt;
            return cnt;
        };
        auto clusterOrientConflict = [&](std::vector<u32>& outCycle) -> bool {
            std::unordered_map<i32, u32> compToNode;
            std::vector<std::vector<std::pair<u32, i8>>> adj(r);
            for (size_t le = 0; le < elen; ++le) {
                if (deg[le] != 2u) continue;
                if (baseDeg[le] == 0u) {
                    const ActiveEntry* a = nullptr;
                    const ActiveEntry* b = nullptr;
                    for (const auto& entry : edgeActive[le]) {
                        if (alive[entry.ci]) {
                            if (!a) a = &entry;
                            else { b = &entry; break; }
                        }
                    }
                    if (a && b) {
                        const i8 diff = (a->sign == b->sign) ? 1 : 0;
                        adj[a->ci].push_back({b->ci, diff});
                        adj[b->ci].push_back({a->ci, diff});
                    }
                } else {
                    const ActiveEntry* a = nullptr;
                    for (const auto& entry : edgeActive[le]) {
                        if (alive[entry.ci]) { a = &entry; break; }
                    }
                    if (a) {
                        const auto& fi = edgeFixed[le];
                        auto it = compToNode.find(fi.comp);
                        u32 sn = 0;
                        if (it == compToNode.end()) {
                            sn = static_cast<u32>(adj.size());
                            compToNode.emplace(fi.comp, sn);
                            adj.emplace_back();
                        } else sn = it->second;
                        const i8 diff = (a->sign == fi.effSign) ? 1 : 0;
                        adj[a->ci].push_back({sn, diff});
                        adj[sn].push_back({a->ci, diff});
                    }
                }
            }
            return findOrientConflict(adj.size(), adj, static_cast<u32>(r), outCycle);
        };
        auto countPinched = [&]() -> u32 {
            u32 pinched = 0;
            for (size_t lv = 0; lv < vlen; ++lv) {
                std::unordered_map<u32, std::vector<u32>> link;
                auto add = [&](u32 a, u32 b) { link[a].push_back(b); link[b].push_back(a); };
                for (const auto& [a, b] : fixedVEdges[lv]) add(a, b);
                for (const auto& c : vertActiveCorners[lv]) if (alive[c.ci]) add(c.peid, c.eid);
                if (link.empty()) continue;
                std::unordered_set<u32> seen;
                u32 fans = 0;
                for (const auto& [eid, _] : link) {
                    if (seen.contains(eid)) continue;
                    if (++fans > 1u) { ++pinched; break; }
                    std::vector<u32> st{eid};
                    while (!st.empty()) {
                        const u32 cur = st.back(); st.pop_back();
                        if (!seen.insert(cur).second) continue;
                        for (u32 nb : link[cur]) if (!seen.contains(nb)) st.push_back(nb);
                    }
                }
            }
            return pinched;
        };

        auto search = [&](auto& self) -> void {
            if (++nodes > clusterBudget) { limited = true; return; }
            if (unused > bestU) return;
            i32 pickEdge = -1;
            u32 pickSlack = std::numeric_limits<u32>::max();
            u32 pickDeg = 0;
            u32 maxNeed = 0;
            u32 disjointSum = 0;
            std::vector<u8> usedCand(r, 0u);
            for (size_t le = 0; le < elen; ++le) {
                if (deg[le] <= 2u) continue;
                const u32 need = deg[le] - 2u;
                if (lockedDeg[le] > 2u) return;
                const u32 avail = deg[le] - lockedDeg[le];
                if (avail < need) return;
                const u32 slack = avail - need;
                if (slack < pickSlack || (slack == pickSlack && deg[le] > pickDeg)) {
                    pickSlack = slack; pickDeg = deg[le]; pickEdge = static_cast<i32>(le);
                }
                if (need > maxNeed) maxNeed = need;
                bool disjoint = true;
                for (const auto& entry : edgeActive[le]) {
                    if (alive[entry.ci] && !locked[entry.ci] && usedCand[entry.ci]) { disjoint = false; break; }
                }
                if (disjoint) {
                    disjointSum += need;
                    for (const auto& entry : edgeActive[le]) {
                        if (alive[entry.ci] && !locked[entry.ci]) usedCand[entry.ci] = 1u;
                    }
                }
            }
            const u32 minExtra = std::max(maxNeed, disjointSum);
            if (unused == bestU && dropped + minExtra > bestDropped) return;
            if (pickEdge < 0) {
                std::vector<u32> odd;
                if (clusterOrientConflict(odd)) {
                    if (unused == bestU && dropped + 1u > bestDropped) return;
                    std::vector<u32> opts;
                    for (u32 ci : odd) if (alive[ci] && !locked[ci]) opts.push_back(ci);
                    if (opts.empty()) return;
                    std::sort(opts.begin(), opts.end(), [&](u32 a, u32 b) {
                        const u32 ua = newUnused(a), ub = newUnused(b);
                        if (ua != ub) return ua < ub;
                        if (candCost[a] != candCost[b]) return candCost[a] > candCost[b];
                        return a < b;
                    });
                    std::vector<u32> lockedHere;
                    for (size_t idx = 0; idx < opts.size(); ++idx) {
                        const u32 ci = opts[idx];
                        dropCand(ci); self(self); undropCand(ci);
                        if (limited) break;
                        if (idx + 1u < opts.size()) {
                            if (!lockCand(ci)) break;
                            lockedHere.push_back(ci);
                        }
                    }
                    for (u32 ci : lockedHere) unlockCand(ci);
                    return;
                }
                const u32 pinched = countPinched();
                const int cmp = (unused != bestU) ? (unused < bestU ? -1 : 1)
                              : (dropped != bestDropped) ? (dropped < bestDropped ? -1 : 1)
                              : (pinched != bestPinched) ? (pinched < bestPinched ? -1 : 1)
                              : (keptCost < bestCost ? -1 : (keptCost > bestCost ? 1 : 0));
                if (cmp < 0) {
                    bestU = unused; bestDropped = dropped; bestPinched = pinched; bestCost = keptCost;
                    bestSet.clear();
                    for (u32 ci = 0; ci < static_cast<u32>(r); ++ci) if (alive[ci]) bestSet.push_back(ci);
                    hasBestSet = true;
                    common.clear();
                    for (u32 ci : bestSet) common.insert(ci);
                    ambiguous = false;
                } else if (cmp == 0) {
                    std::vector<u32> cur;
                    for (u32 ci = 0; ci < static_cast<u32>(r); ++ci) if (alive[ci]) cur.push_back(ci);
                    if (cur != bestSet) {
                        ambiguous = true;
                        std::unordered_set<u32> curSet(cur.begin(), cur.end());
                        for (auto it = common.begin(); it != common.end(); ) {
                            if (!curSet.contains(*it)) it = common.erase(it);
                            else ++it;
                        }
                    }
                }
                return;
            }
            const u32 needDrop = deg[pickEdge] - 2u;
            std::vector<u32> opts;
            for (const auto& entry : edgeActive[pickEdge]) {
                if (alive[entry.ci] && !locked[entry.ci]) opts.push_back(entry.ci);
            }
            if (opts.size() < needDrop) return;
            std::sort(opts.begin(), opts.end(), [&](u32 a, u32 b) {
                const u32 ua = newUnused(a), ub = newUnused(b);
                if (ua != ub) return ua < ub;
                const u32 oa = overHits(a), ob = overHits(b);
                if (oa != ob) return oa > ob;
                if (candCost[a] != candCost[b]) return candCost[a] > candCost[b];
                return a < b;
            });
            std::vector<u32> lockedHere;
            for (size_t idx = 0; idx <= opts.size() - needDrop; ++idx) {
                const u32 ci = opts[idx];
                dropCand(ci); self(self); undropCand(ci);
                if (limited) break;
                if (idx < opts.size() - needDrop) {
                    if (!lockCand(ci)) break;
                    lockedHere.push_back(ci);
                }
            }
            for (u32 ci : lockedHere) unlockCand(ci);
        };
        search(search);

        if (limited && !hasBestSet) {
            std::fill(alive.begin(), alive.end(), u8{1});
            unused = 0; dropped = 0; keptCost = 0.0;
            for (size_t ci = 0; ci < r; ++ci) keptCost += candCost[ci];
            for (size_t le = 0; le < elen; ++le) deg[le] = static_cast<u16>(baseDeg[le] + edgeActive[le].size());
            for (;;) {
                i32 bestCi = -1;
                u32 bestNu = std::numeric_limits<u32>::max();
                u32 bestOh = 0;
                f64 bestC = -1.0;
                for (u32 ci = 0; ci < static_cast<u32>(r); ++ci) {
                    if (!alive[ci]) continue;
                    const u32 oh = overHits(ci);
                    if (!oh) continue;
                    const u32 nu = newUnused(ci);
                    const f64 c = candCost[ci];
                    if (bestCi < 0 || nu < bestNu || (nu == bestNu && (oh > bestOh || (oh == bestOh && (c > bestC || (c == bestC && ci < static_cast<u32>(bestCi))))))) {
                        bestCi = static_cast<i32>(ci); bestNu = nu; bestOh = oh; bestC = c;
                    }
                }
                if (bestCi < 0) break;
                dropCand(static_cast<u32>(bestCi));
            }
            std::vector<u32> odd;
            while (clusterOrientConflict(odd)) {
                std::vector<u32> opts;
                for (u32 ci : odd) if (alive[ci]) opts.push_back(ci);
                if (opts.empty()) break;
                std::sort(opts.begin(), opts.end(), [&](u32 a, u32 b) {
                    const u32 ua = newUnused(a), ub = newUnused(b);
                    if (ua != ub) return ua < ub;
                    if (candCost[a] != candCost[b]) return candCost[a] > candCost[b];
                    return a < b;
                });
                dropCand(opts[0]);
            }
            bestSet.clear();
            for (u32 ci = 0; ci < static_cast<u32>(r); ++ci) if (alive[ci]) bestSet.push_back(ci);
            hasBestSet = true;
        }
        totalNodes += nodes;
        if (limited) {
            anyLimited = true;
            anyAmbiguous = true;
            allComplete = false;
            if (hasBestSet) for (u32 ci : bestSet) kept.push_back(clusterCands[ci]);
        } else if (hasBestSet) {
            if (ambiguous) {
                anyAmbiguous = true;
                totalIgnored += static_cast<u32>(bestSet.size() - common.size());
                for (u32 ci : bestSet) if (common.contains(ci)) kept.push_back(clusterCands[ci]);
            } else {
                for (u32 ci : bestSet) kept.push_back(clusterCands[ci]);
            }
        }
    }

    std::sort(kept.begin(), kept.end());
    if (!checkOpenShell(G, S, kept).valid) {
        std::vector<u32> cur = kept;
        for (;;) {
            struct EInc { u32 idx; u8 sign; };
            std::vector<std::vector<EInc>> einc(m);
            for (u32 idx = 0; idx < static_cast<u32>(cur.size()); ++idx) {
                for (const auto& [eid, sign] : candEdgeSigns[cur[idx]]) einc[eid].push_back({idx, sign});
            }
            std::vector<std::vector<std::pair<u32, i8>>> gadj(cur.size());
            for (const auto& list : einc) {
                if (list.size() == 2u) {
                    const i8 diff = (list[0].sign == list[1].sign) ? 1 : 0;
                    gadj[list[0].idx].push_back({list[1].idx, diff});
                    gadj[list[1].idx].push_back({list[0].idx, diff});
                }
            }
            std::vector<u32> odd;
            if (!findOrientConflict(cur.size(), gadj, static_cast<u32>(cur.size()), odd)) break;
            std::sort(odd.begin(), odd.end(), [&](u32 a, u32 b) {
                u32 da = 0, db = 0;
                for (u32 eid : S[cur[a]].edgeIds) if (einc[eid].size() == 1u) ++da;
                for (u32 eid : S[cur[b]].edgeIds) if (einc[eid].size() == 1u) ++db;
                if (da != db) return da < db;
                if (S[cur[a]].cost != S[cur[b]].cost) return S[cur[a]].cost > S[cur[b]].cost;
                return cur[a] < cur[b];
            });
            cur.erase(cur.begin() + static_cast<ptrdiff_t>(odd[0]));
        }
        kept = std::move(cur);
        anyAmbiguous = true;
    }
    stats.searchNodes += totalNodes;
    stats.ambiguousSelection = stats.ambiguousSelection || anyAmbiguous;
    stats.selectionSearchComplete = stats.selectionSearchComplete && allComplete;
    if (anyLimited) stats.searchLimited = true;
    stats.ignoredAmbiguousCells += totalIgnored;
    return kept;
}

std::vector<u32> solveOpenFallback(const ExGraph& G,
                                   const std::vector<ExCandidate>& S,
                                   u32 maxSearchNodes,
                                   bool partitioned,
                                   SearchStats& stats) {
    if (S.empty()) return {};
    const u32 budget = std::max<u32>(1000u, maxSearchNodes ? maxSearchNodes : std::max<u32>(30000u, 64u * static_cast<u32>(G.edges.size())));
    if (!partitioned) {
        std::vector<SubComponent> parts;
        if (splitComponents(G, S, parts)) {
            std::vector<u32> out;
            const u32 subBudget = std::max<u32>(1000u, budget / static_cast<u32>(parts.size()));
            u32 nodes = 0, ignored = 0;
            bool ambiguous = false, complete = true, limited = false;
            for (const auto& part : parts) {
                if (part.S.empty()) continue;
                SearchStats cd{};
                std::vector<u32> closed;
                if (solveClosedShell(part.G, part.S, subBudget, true, closed, cd) && !cd.searchLimited) {
                    for (u32 idx : closed) out.push_back(part.candMap[idx]);
                    nodes += cd.searchNodes;
                    ambiguous = ambiguous || cd.ambiguousSelection;
                    complete = complete && cd.selectionSearchComplete;
                    ignored += cd.ignoredAmbiguousCells;
                } else {
                    SearchStats od{};
                    auto open = solveOpenComponent(part.G, part.S, subBudget, od);
                    for (u32 idx : open) out.push_back(part.candMap[idx]);
                    nodes += cd.searchNodes + od.searchNodes;
                    ambiguous = ambiguous || od.ambiguousSelection;
                    complete = complete && od.selectionSearchComplete;
                    limited = limited || od.searchLimited;
                    ignored += od.ignoredAmbiguousCells;
                }
            }
            stats.searchNodes += nodes;
            stats.ambiguousSelection = stats.ambiguousSelection || ambiguous;
            stats.selectionSearchComplete = stats.selectionSearchComplete && complete;
            if (limited) stats.searchLimited = true;
            stats.ignoredAmbiguousCells += ignored;
            return out;
        }
    }
    return solveOpenComponent(G, S, budget, stats);
}

bool solveClosedShell(const ExGraph& G,
                      const std::vector<ExCandidate>& S,
                      u32 maxSearchNodes,
                      bool partitioned,
                      std::vector<u32>& outChosen,
                      SearchStats& stats) {
    outChosen.clear();
    if (!partitioned) {
        std::vector<SubComponent> parts;
        if (splitComponents(G, S, parts)) {
            std::vector<u32> combined;
            bool failed = false;
            u32 nodes = 0;
            bool ambiguous = false, complete = true;
            f64 score = 0.0;
            const u32 subBudget = std::max<u32>(100u, maxSearchNodes / static_cast<u32>(parts.size()));
            for (const auto& part : parts) {
                SearchStats sub{};
                std::vector<u32> subChosen;
                if (solveClosedShell(part.G, part.S, subBudget, true, subChosen, sub)) {
                    for (u32 idx : subChosen) combined.push_back(part.candMap[idx]);
                } else {
                    failed = true;
                }
                nodes += sub.searchNodes;
                ambiguous = ambiguous || sub.ambiguousSelection;
                complete = complete && sub.selectionSearchComplete;
                if (sub.hasScore) score += sub.score;
            }
            stats.searchNodes = nodes;
            stats.selectionSearchComplete = complete;
            stats.ambiguousSelection = ambiguous;
            stats.independentSearches = static_cast<u32>(parts.size());
            stats.hasScore = true;
            stats.score = score;
            stats.improvingSolutions = failed ? 0u : 1u;
            if (failed) return false;
            outChosen = std::move(combined);
            return true;
        }
    }

    const size_t m = G.edges.size();
    std::vector<std::vector<u32>> eToCands(m);
    for (u32 ci = 0; ci < static_cast<u32>(S.size()); ++ci) {
        for (u32 eid : S[ci].edgeIds) eToCands[eid].push_back(ci);
    }
    bool allTwo = true;
    for (const auto& list : eToCands) if (list.size() != 2u) { allTwo = false; break; }
    if (allTwo) {
        std::vector<u32> all(S.size());
        std::iota(all.begin(), all.end(), 0u);
        const auto sc = checkClosedShell(G, S, all);
        if (sc.valid) {
            f64 totalCost = 0.0;
            for (const auto& c : S) totalCost += c.cost;
            stats.searchNodes = 0;
            stats.selectionSearchComplete = true;
            stats.improvingSolutions = 1;
            stats.hasScore = true;
            stats.score = totalCost;
            stats.ambiguousSelection = false;
            stats.forcedSelection = true;
            outChosen = std::move(all);
            return true;
        }
    }

    std::vector<u8> eCount(m, 0u);
    std::vector<u8> usedCand(S.size(), 0u);
    std::vector<u8> excluded(S.size(), 0u);
    std::vector<u32> chosen;
    std::vector<u32> best;
    bool hasBest = false;
    f64 bestScore = std::numeric_limits<f64>::infinity();
    u32 nodes = 0;
    bool limitHit = false;
    u32 solutions = 0;
    std::unordered_set<u32> common;
    std::vector<u32> bestSorted;
    bool ambiguous = false;

    auto canAdd = [&](u32 ci) -> bool {
        if (usedCand[ci]) return false;
        for (u32 eid : S[ci].edgeIds) if (eCount[eid] >= 2u) return false;
        return true;
    };

    auto dfs = [&](auto& self, f64 curScore) -> void {
        if (++nodes > maxSearchNodes) { limitHit = true; return; }
        if (curScore > bestScore) return;
        i32 pickEdge = -1;
        std::vector<u32> pickCands;
        u32 pickNeed = 0;
        for (size_t eid = 0; eid < m; ++eid) {
            if (eCount[eid] < 2u) {
                std::vector<u32> avail;
                for (u32 ci : eToCands[eid]) if (!excluded[ci] && canAdd(ci)) avail.push_back(ci);
                const u32 need = 2u - eCount[eid];
                if (avail.size() < need) return;
                if (pickEdge < 0 || avail.size() < pickCands.size()) {
                    pickEdge = static_cast<i32>(eid);
                    pickCands = std::move(avail);
                    pickNeed = need;
                }
            }
        }
        if (pickEdge < 0) {
            const auto sc = checkClosedShell(G, S, chosen);
            if (sc.valid) {
                ++solutions;
                std::vector<u32> sorted = chosen;
                std::sort(sorted.begin(), sorted.end());
                if (curScore < bestScore) {
                    best = chosen;
                    bestScore = curScore;
                    bestSorted = std::move(sorted);
                    common.clear();
                    for (u32 ci : best) common.insert(ci);
                    hasBest = true;
                    ambiguous = false;
                } else if (sorted != bestSorted) {
                    ambiguous = true;
                    std::unordered_set<u32> curSet(chosen.begin(), chosen.end());
                    for (auto it = common.begin(); it != common.end(); ) {
                        if (!curSet.contains(*it)) it = common.erase(it);
                        else ++it;
                    }
                }
            }
            return;
        }
        std::sort(pickCands.begin(), pickCands.end(), [&](u32 a, u32 b) {
            if (S[a].cost != S[b].cost) return S[a].cost < S[b].cost;
            return a < b;
        });
        std::vector<u32> exclHere;
        for (size_t idx = 0; idx <= pickCands.size() - pickNeed; ++idx) {
            const u32 ci = pickCands[idx];
            usedCand[ci] = 1u;
            chosen.push_back(ci);
            for (u32 eid : S[ci].edgeIds) ++eCount[eid];
            self(self, curScore + S[ci].cost);
            for (u32 eid : S[ci].edgeIds) --eCount[eid];
            chosen.pop_back();
            usedCand[ci] = 0u;
            excluded[ci] = 1u;
            exclHere.push_back(ci);
            if (limitHit) break;
        }
        for (u32 ci : exclHere) excluded[ci] = 0u;
    };
    dfs(dfs, 0.0);

    stats.searchNodes = nodes;
    stats.selectionSearchComplete = !limitHit;
    stats.improvingSolutions = solutions;
    if (std::isfinite(bestScore)) { stats.hasScore = true; stats.score = bestScore; }
    if (limitHit) {
        stats.ambiguousSelection = true;
        stats.searchLimited = true;
        outChosen = solveOpenFallback(G, S, maxSearchNodes, false, stats);
        return true;
    }
    stats.ambiguousSelection = ambiguous;
    if (!hasBest) return false;
    if (ambiguous) {
        stats.ignoredAmbiguousCells = static_cast<u32>(best.size() - common.size());
        outChosen.clear();
        for (u32 ci : best) if (common.contains(ci)) outChosen.push_back(ci);
    } else {
        outChosen = std::move(best);
    }
    return true;
}

bool extractCells(const std::vector<ExNode>& rawNodes,
                  const std::vector<ExEdgeInput>& rawEdges,
                  const ResolveOptions& opts,
                  bool hasPrevKey,
                  ResolveResult& out,
                  std::string* outError) {
    out = ResolveResult{};
    if (!(opts.tolerance > 0.0 && std::isfinite(opts.tolerance))) {
        if (outError) *outError = "Invalid tolerance";
        return false;
    }
    if (opts.curveSamples < 1u) {
        if (outError) *outError = "Invalid option curveSamples";
        return false;
    }
    const u32 autoCycleVisits = std::max<u32>(1000000u, 4096u * static_cast<u32>(rawNodes.size()));
    const u32 autoMaxCandidates = std::max<u32>(30000u, 128u * static_cast<u32>(rawEdges.size()));
    const u32 autoMaxSearchNodes = std::max<u32>(30000u, 64u * static_cast<u32>(rawEdges.size()));
    const u32 maxCycleVisits = opts.maxCycleVisits ? opts.maxCycleVisits : autoCycleVisits;
    const u32 maxCandidates = opts.maxCandidates ? opts.maxCandidates : autoMaxCandidates;
    const u32 maxSearchNodes = opts.maxSearchNodes ? opts.maxSearchNodes : autoMaxSearchNodes;

    ExGraph G;
    if (!buildExGraph(rawNodes, rawEdges, opts.tolerance, opts.curveSamples, G, outError)) return false;

    auto& diag = out.diagnostics;
    diag.geometricIntersectionCheck = false;
    diag.externalShellValidator = false;
    diag.guarantee = "combinatorial-only";
    diag.maxCandidateSides = 5u;

    if (G.edges.empty()) {
        out.status = ResolveStatus::Unresolved;
        diag.hasReason = true;
        diag.reason = "no-edges";
        return true;
    }

    // 2-core dangling tree pruning (index.html L3826-3853)
    std::vector<u32> peeledSegs;
    {
        std::vector<u32> deg(G.adj.size());
        std::vector<u32> stack;
        for (u32 v = 0; v < static_cast<u32>(G.adj.size()); ++v) {
            deg[v] = static_cast<u32>(G.adj[v].size());
            if (deg[v] < 2u) stack.push_back(v);
        }
        std::vector<u8> peeled(G.edges.size(), 0u);
        bool anyPeeled = false;
        while (!stack.empty()) {
            const u32 v = stack.back(); stack.pop_back();
            for (u32 he : G.adj[v]) {
                const u32 eid = he >> 1u;
                if (peeled[eid]) continue;
                peeled[eid] = 1u;
                anyPeeled = true;
                const u32 w = G.to(he);
                if (deg[v] > 0u) --deg[v];
                if (deg[w] > 0u && --deg[w] == 1u) stack.push_back(w);
            }
        }
        for (size_t i = 0; i < G.edges.size(); ++i) if (peeled[i]) peeledSegs.push_back(G.edges[i].origSegIdx);
        if (anyPeeled) {
            std::vector<ExEdgeInput> keptEdges;
            std::unordered_map<u32, u32> vmap;
            std::vector<ExNode> keptNodes;
            for (size_t i = 0; i < rawNodes.size(); ++i) {
                if (deg[i] > 0u) {
                    vmap.emplace(static_cast<u32>(i), static_cast<u32>(keptNodes.size()));
                    keptNodes.push_back(rawNodes[i]);
                }
            }
            for (size_t i = 0; i < rawEdges.size(); ++i) {
                if (!peeled[i]) {
                    ExEdgeInput e = rawEdges[i];
                    e.a = vmap[e.a];
                    e.b = vmap[e.b];
                    keptEdges.push_back(e);
                }
            }
            if (keptEdges.empty()) {
                out.status = ResolveStatus::Unresolved;
                out.unusedEdges.reserve(rawEdges.size());
                for (const auto& e : rawEdges) out.unusedEdges.push_back(e.origSegIdx);
                diag.hasReason = true;
                diag.reason = "no-cycles";
                return true;
            }
            if (!buildExGraph(keptNodes, keptEdges, opts.tolerance, opts.curveSamples, G, outError)) return false;
        } else {
            bool anyZero = false;
            for (u32 d : deg) if (d == 0u) { anyZero = true; break; }
            if (anyZero) {
                std::unordered_map<u32, u32> vmap;
                std::vector<ExNode> keptNodes;
                for (size_t i = 0; i < rawNodes.size(); ++i) {
                    if (deg[i] > 0u) {
                        vmap.emplace(static_cast<u32>(i), static_cast<u32>(keptNodes.size()));
                        keptNodes.push_back(rawNodes[i]);
                    }
                }
                std::vector<ExEdgeInput> keptEdges;
                keptEdges.reserve(rawEdges.size());
                for (const auto& e : rawEdges) {
                    ExEdgeInput ke = e;
                    ke.a = vmap[ke.a];
                    ke.b = vmap[ke.b];
                    keptEdges.push_back(ke);
                }
                if (!buildExGraph(keptNodes, keptEdges, opts.tolerance, opts.curveSamples, G, outError)) return false;
            }
        }
    }

    std::vector<ExCandidate> S;
    std::unordered_set<std::string> seenKeys;
    bool candidateCapReached = false;

    auto addCandidate = [&](std::vector<std::vector<u32>> loops, bool planar, bool hasArea, f64 area) {
        if (loops.empty()) return;
        for (const auto& lp : loops) if (lp.size() < 2u) return;
        if (!planar) {
            if (loops.size() != 1u) return;
            const u32 eff = effectiveLoopSides(G, loops[0]);
            if (eff < 2u || eff > 5u) return;
        }
        for (const auto& lp : loops) if (!digonNeighborsValid(G, lp)) return;

        std::vector<u32> flatIds;
        for (const auto& lp : loops) for (u32 he : lp) flatIds.push_back(he >> 1u);
        std::vector<u32> sorted = flatIds;
        std::sort(sorted.begin(), sorted.end());
        std::string key;
        key.reserve(sorted.size() * 6u);
        for (size_t i = 0; i < sorted.size(); ++i) {
            if (i) key.push_back(',');
            key += std::to_string(sorted[i]);
        }
        if (seenKeys.contains(key)) return;
        if (S.size() >= maxCandidates) { candidateCapReached = true; return; }
        seenKeys.insert(std::move(key));
        if (std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end()) return;
        const u32 sides = static_cast<u32>(flatIds.size());
        S.push_back({std::move(loops), std::move(flatIds), planar, hasArea, area, sides, static_cast<f64>(sides) * static_cast<f64>(sides)});
    };

    // Stage 1: Planar clustering & CCW half-edge face walk (index.html L3901-4039)
    {
        std::vector<ExPlane> planes;
        struct BinKey {
            i64 nx, ny, nz;
            bool operator==(const BinKey&) const = default;
        };
        struct BinHash {
            size_t operator()(const BinKey& k) const noexcept {
                u64 h = static_cast<u64>(k.nx) * 73856093ull ^ static_cast<u64>(k.ny) * 19349663ull ^ static_cast<u64>(k.nz) * 83492791ull;
                return static_cast<size_t>(h);
            }
        };
        std::unordered_map<BinKey, std::unordered_map<i64, std::vector<u32>>, BinHash> planeGrid;
        std::unordered_map<u32, std::vector<Vec3d>> sampleCache;
        auto getSamples = [&](u32 he) -> std::vector<Vec3d> {
            const u32 eid = he >> 1u;
            auto it = sampleCache.find(eid);
            if (it == sampleCache.end()) it = sampleCache.emplace(eid, G.sampleHalfEdge(2u * eid)).first;
            std::vector<Vec3d> pts = it->second;
            if (he & 1u) std::reverse(pts.begin(), pts.end());
            return pts;
        };

        const Vec3d origin = G.edges[0].cp[0];
        bool axisPlane = false;
        for (int k = 0; k < 3; ++k) {
            const f64 ref = vecAxis(origin, k);
            bool allSame = true;
            for (const auto& e : G.edges) {
                for (int c = 0; c < 4; ++c) if (vecAxis(e.cp[c], k) != ref) { allSame = false; break; }
                if (!allSame) break;
            }
            if (allSame) { axisPlane = true; break; }
        }

        std::array<Vec3d, 8> pairPts{};
        for (u32 v = 0; v < static_cast<u32>(G.adj.size()); ++v) {
            const auto& inc = G.adj[v];
            bool doneVert = false;
            for (size_t i = 0; i < inc.size() && !doneVert; ++i) {
                for (size_t j = i + 1u; j < inc.size(); ++j) {
                    const auto& cpa = G.edges[inc[i] >> 1u].cp;
                    const auto& cpb = G.edges[inc[j] >> 1u].cp;
                    for (int k = 0; k < 4; ++k) { pairPts[k] = cpa[k]; pairPts[4 + k] = cpb[k]; }
                    ExPlane pl{};
                    if (!G.fitPlane(pairPts, pl)) continue;
                    if (!planes.empty() &&
                        std::abs(pl.d - planes[0].d) < G.eps &&
                        hypot3(pl.n - planes[0].n) < 1e-8) {
                        planes[0].seeds.push_back(v);
                        if (axisPlane) { doneVert = true; break; }
                        continue;
                    }
                    const BinKey bk{
                        static_cast<i64>(std::floor(pl.n.x / 1e-6)),
                        static_cast<i64>(std::floor(pl.n.y / 1e-6)),
                        static_cast<i64>(std::floor(pl.n.z / 1e-6)),
                    };
                    const i64 dBin = static_cast<i64>(std::floor(pl.d / G.eps));
                    i32 found = -1;
                    for (i64 dx = -1; dx <= 1; ++dx) {
                        for (i64 dy = -1; dy <= 1; ++dy) {
                            for (i64 dz = -1; dz <= 1; ++dz) {
                                auto git = planeGrid.find({bk.nx + dx, bk.ny + dy, bk.nz + dz});
                                if (git == planeGrid.end()) continue;
                                for (i64 off = -1; off <= 1; ++off) {
                                    auto dit = git->second.find(dBin + off);
                                    if (dit == git->second.end()) continue;
                                    for (u32 pi : dit->second) {
                                        if ((found < 0 || planes[pi].order < planes[found].order) &&
                                            std::abs(pl.d - planes[pi].d) < G.eps &&
                                            hypot3(pl.n - planes[pi].n) < 1e-8) {
                                            found = static_cast<i32>(pi);
                                        }
                                    }
                                }
                            }
                        }
                    }
                    if (found < 0) {
                        pl.order = static_cast<u32>(planes.size());
                        found = static_cast<i32>(pl.order);
                        planes.push_back(std::move(pl));
                        planeGrid[bk][dBin].push_back(static_cast<u32>(found));
                    }
                    planes[found].seeds.push_back(v);
                    if (axisPlane) { doneVert = true; break; }
                }
            }
        }

        u32 planarRegions = 0, planarHoles = 0;
        for (auto& pl : planes) {
            std::sort(pl.seeds.begin(), pl.seeds.end());
            pl.seeds.erase(std::unique(pl.seeds.begin(), pl.seeds.end()), pl.seeds.end());

            std::unordered_set<u32> planeEdgeSet, checkedEdges, visitedVerts(pl.seeds.begin(), pl.seeds.end());
            std::vector<u32> stack = pl.seeds;
            std::unordered_map<u32, std::vector<u32>> padj;
            while (!stack.empty()) {
                const u32 v = stack.back(); stack.pop_back();
                for (u32 he : G.adj[v]) {
                    const u32 eid = he >> 1u;
                    if (!checkedEdges.insert(eid).second) continue;
                    const auto& e = G.edges[eid];
                    bool onPlane = true;
                    for (int k = 0; k < 4; ++k) {
                        if (std::abs(dot(pl.n, e.cp[k]) - pl.d) > G.eps) { onPlane = false; break; }
                    }
                    if (!onPlane) continue;
                    planeEdgeSet.insert(eid);
                    padj[e.a].push_back(2u * eid);
                    padj[e.b].push_back(2u * eid + 1u);
                    if (visitedVerts.insert(e.a).second) stack.push_back(e.a);
                    if (visitedVerts.insert(e.b).second) stack.push_back(e.b);
                }
            }
            if (planeEdgeSet.size() < 2u) continue;

            struct DirKey { f64 angle; f64 bend; };
            std::unordered_map<u32, DirKey> dirKeys;
            auto calcDir = [&](u32 he) -> DirKey {
                const auto& raw = G.edges[he >> 1u].cp;
                Vec2d l[4];
                for (int k = 0; k < 4; ++k) l[k] = pl.project((he & 1u) ? raw[3 - k] : raw[k]);
                const Vec2d u0 = l[1] - l[0];
                const Vec2d u1 = l[2] - l[0];
                const Vec2d u2 = l[3] - l[0];
                const Vec2d h[3] = {
                    u0 * 3.0,
                    (u1 - u0 * 2.0) * 3.0,
                    (u2 - u1 * 3.0) + u0 * 3.0,
                };
                int d = -1;
                for (int k = 0; k < 3; ++k) if (std::hypot(h[k].x, h[k].y) > G.eps) { d = k; break; }
                if (d < 0) return {0.0, 0.0};
                const Vec2d p = h[d];
                Vec2d m = p;
                f64 g = 1.0;
                for (int k = d + 1; k < 3; ++k) { g *= 1e-4; m = m + h[k] * g; }
                f64 ang = std::atan2(p.y, p.x);
                if (std::abs(ang) < 1e-10) ang = 0.0;
                else if (ang < 0.0) ang += kTwoPi;
                const f64 bend = std::atan2(p.x * m.y - p.y * m.x, dot(p, m));
                return {ang, bend};
            };
            for (auto& [v, hes] : padj) {
                for (u32 he : hes) dirKeys[he] = calcDir(he);
                std::sort(hes.begin(), hes.end(), [&](u32 a, u32 b) {
                    const auto& ka = dirKeys[a];
                    const auto& kb = dirKeys[b];
                    const f64 da = ka.angle - kb.angle;
                    if (std::abs(da) > 1e-9) return da < 0.0;
                    if (ka.bend != kb.bend) return ka.bend < kb.bend;
                    return a < b;
                });
            }

            std::unordered_map<u32, u32> pdeg;
            std::vector<u32> pstack;
            for (const auto& [v, hes] : padj) {
                pdeg[v] = static_cast<u32>(hes.size());
                if (hes.size() == 1u) pstack.push_back(v);
            }
            std::unordered_set<u32> prunedE;
            while (!pstack.empty()) {
                const u32 v = pstack.back(); pstack.pop_back();
                for (u32 he : padj[v]) {
                    const u32 eid = he >> 1u;
                    if (!prunedE.insert(eid).second) continue;
                    --pdeg[v];
                    const u32 w = G.to(he);
                    if (--pdeg[w] == 1u) pstack.push_back(w);
                }
            }
            for (auto it = padj.begin(); it != padj.end(); ) {
                auto& hes = it->second;
                hes.erase(std::remove_if(hes.begin(), hes.end(), [&](u32 he) { return prunedE.contains(he >> 1u); }), hes.end());
                if (hes.empty()) it = padj.erase(it);
                else ++it;
            }
            if (padj.empty()) continue;

            std::vector<u32> vertsSorted;
            vertsSorted.reserve(padj.size());
            for (const auto& [v, _] : padj) vertsSorted.push_back(v);
            std::sort(vertsSorted.begin(), vertsSorted.end());
            std::unordered_map<u32, u32> vComp;
            u32 compCount = 0;
            for (u32 v : vertsSorted) {
                if (vComp.contains(v)) continue;
                vComp[v] = compCount;
                std::vector<u32> st{v};
                while (!st.empty()) {
                    const u32 cur = st.back(); st.pop_back();
                    for (u32 he : padj[cur]) {
                        const u32 w = G.to(he);
                        if (!vComp.contains(w)) { vComp[w] = compCount; st.push_back(w); }
                    }
                }
                ++compCount;
            }
            std::vector<u8> compSimple(compCount, 1u);
            for (const auto& [v, hes] : padj) if (hes.size() != 2u) compSimple[vComp[v]] = 0u;

            std::vector<u32> sortedPlaneEdges(planeEdgeSet.begin(), planeEdgeSet.end());
            std::sort(sortedPlaneEdges.begin(), sortedPlaneEdges.end());
            std::unordered_set<u32> usedHe;
            struct Region {
                std::vector<u32> loop;
                std::vector<Vec2d> poly;
                f64 area = 0.0;
                u32 component = 0;
                i32 parentSimple = -1;
            };
            std::vector<Region> regions;
            for (u32 eid : sortedPlaneEdges) {
                if (prunedE.contains(eid)) continue;
                for (u32 startHe : {2u * eid, 2u * eid + 1u}) {
                    if (usedHe.contains(startHe)) continue;
                    std::vector<u32> loop;
                    u32 cur = startHe;
                    while (!usedHe.contains(cur)) {
                        usedHe.insert(cur);
                        loop.push_back(cur);
                        const auto& hes = padj[G.to(cur)];
                        const u32 opp = cur ^ 1u;
                        auto it = std::find(hes.begin(), hes.end(), opp);
                        if (it == hes.end()) { cur = kInvalidU32; break; }
                        const size_t idx = static_cast<size_t>(it - hes.begin());
                        cur = hes[(idx + hes.size() - 1u) % hes.size()];
                    }
                    if (cur != startHe || loop.size() < 2u) continue;
                    std::unordered_set<u32> es;
                    bool uniqueE = true;
                    for (u32 he : loop) if (!es.insert(he >> 1u).second) { uniqueE = false; break; }
                    if (!uniqueE) continue;
                    std::vector<Vec2d> poly;
                    for (u32 he : loop) {
                        const auto pts3 = getSamples(he);
                        for (size_t k = 0; k + 1u < pts3.size(); ++k) poly.push_back(pl.project(pts3[k]));
                    }
                    const f64 area = polySignedArea2D(poly);
                    if (area > G.eps * G.eps) {
                        regions.push_back({std::move(loop), std::move(poly), area, vComp[G.from(startHe)], -1});
                    }
                }
            }

            std::vector<size_t> simpleToRegion;
            std::vector<NestItem> simpleItems;
            for (size_t ri = 0; ri < regions.size(); ++ri) {
                if (compSimple[regions[ri].component]) {
                    simpleToRegion.push_back(ri);
                    simpleItems.push_back({&regions[ri].poly, regions[ri].area, regions[ri].component, -1});
                }
            }
            std::vector<std::vector<size_t>> simpleChildren;
            nestPlanarRegions(simpleItems, simpleChildren, G.eps);
            std::vector<std::vector<size_t>> regionChildren(regions.size());
            for (size_t si = 0; si < simpleItems.size(); ++si) {
                const size_t ri = simpleToRegion[si];
                if (simpleItems[si].parentRegion >= 0) {
                    regions[ri].parentSimple = static_cast<i32>(simpleToRegion[simpleItems[si].parentRegion]);
                }
                for (size_t chSi : simpleChildren[si]) regionChildren[ri].push_back(simpleToRegion[chSi]);
            }
            for (size_t ri = 0; ri < regions.size(); ++ri) {
                u32 depth = 0;
                for (i32 p = regions[ri].parentSimple; p >= 0; p = regions[p].parentSimple) ++depth;
                if (depth & 1u) continue;
                std::vector<std::vector<u32>> cellLoops;
                cellLoops.push_back(regions[ri].loop);
                f64 netArea = regions[ri].area;
                for (size_t hi : regionChildren[ri]) {
                    cellLoops.push_back(reverseHalfLoop(regions[hi].loop));
                    netArea -= regions[hi].area;
                }
                addCandidate(std::move(cellLoops), true, true, netArea);
                ++planarRegions;
                planarHoles += static_cast<u32>(regionChildren[ri].size());
            }
        }
        diag.hasPlanes = true;
        diag.planes = static_cast<u32>(planes.size());
        diag.hasPlanarRegions = true;
        diag.planarRegions = planarRegions;
        diag.hasPlanarHoles = true;
        diag.planarHoles = planarHoles;
        diag.hasPlanarRule = true;
        diag.planarRule = "even-odd";
    }

    // Planar shell shortcut (index.html L4040-4042)
    bool allGraphPlanar = false;
    {
        std::vector<Vec3d> allCp;
        allCp.reserve(G.edges.size() * 4u);
        for (const auto& e : G.edges) for (int k = 0; k < 4; ++k) allCp.push_back(e.cp[k]);
        ExPlane dummy{};
        allGraphPlanar = G.fitPlane(allCp, dummy);
    }
    bool hasShortcut = false;
    std::vector<u32> shortcutN;
    SearchStats shortcutK{};
    if (!allGraphPlanar && !S.empty()) {
        if (solveClosedShell(G, S, maxSearchNodes, false, shortcutN, shortcutK)) {
            hasShortcut = true;
        }
    }
    if (allGraphPlanar || hasShortcut) {
        diag.hasCycleVisits = true;
        diag.cycleVisits = 0;
        diag.hasCycleSearchComplete = true;
        diag.cycleSearchComplete = true;
        diag.planarCycleShortcut = true;
    } else {
        // Stage 2: Spatial chordless cycle DFS (index.html L4043-4094)
        std::vector<std::unordered_set<u32>> neighbors(G.adj.size());
        for (size_t v = 0; v < G.adj.size(); ++v) {
            for (u32 he : G.adj[v]) neighbors[v].insert(G.to(he));
        }
        u32 visits = 0;
        bool aborted = false;
        std::vector<u8> inPathVert(G.nodes.size(), 0u);
        std::vector<u8> inPathEdge(G.edges.size(), 0u);
        std::vector<u32> pathVerts;
        std::vector<u32> pathHes;
        for (u32 m = 0; m < static_cast<u32>(G.adj.size()) && !aborted; ++m) {
            inPathVert[m] = 1u;
            pathVerts = {m};
            pathHes.clear();
            auto dfs = [&](auto& self, u32 curV) -> void {
                if (++visits > maxCycleVisits) { aborted = true; return; }
                for (u32 he : G.adj[curV]) {
                    if (aborted) return;
                    const u32 nxt = G.to(he);
                    const u32 eid = he >> 1u;
                    if (inPathEdge[eid] || nxt < m) continue;
                    if (pathHes.size() >= 2u && neighbors[curV].contains(m) && nxt != m) continue;
                    if (nxt == m) {
                        if (pathHes.empty() || pathHes[0] >= (he ^ 1u)) continue;
                        std::vector<u32> cyc = pathHes;
                        cyc.push_back(he);
                        if (effectiveLoopSides(G, cyc) > 5u) continue;
                        if (loopHasChord(G, cyc)) continue;
                        std::vector<Vec3d> cycPts;
                        cycPts.reserve(cyc.size() * 4u);
                        for (u32 che : cyc) for (int k = 0; k < 4; ++k) cycPts.push_back(G.edges[che >> 1u].cp[k]);
                        ExPlane pl{};
                        if (G.fitPlane(cycPts, pl)) {
                            if (cyc.size() <= 5u) {
                                bool branch = false;
                                for (u32 che : cyc) {
                                    u32 cop = 0;
                                    for (u32 nhe : G.adj[G.from(che)]) {
                                        const auto& e = G.edges[nhe >> 1u];
                                        bool onP = true;
                                        for (int k = 0; k < 4; ++k) {
                                            if (std::abs(dot(pl.n, e.cp[k]) - pl.d) > G.eps) { onP = false; break; }
                                        }
                                        if (onP) ++cop;
                                    }
                                    if (cop > 2u) { branch = true; break; }
                                }
                                if (branch) {
                                    std::vector<Vec2d> poly;
                                    for (u32 che : cyc) {
                                        const auto pts3 = G.sampleHalfEdge(che);
                                        for (size_t k = 0; k + 1u < pts3.size(); ++k) poly.push_back(pl.project(pts3[k]));
                                    }
                                    const f64 area = std::abs(polySignedArea2D(poly));
                                    if (area > G.eps * G.eps) addCandidate({std::move(cyc)}, true, true, area);
                                }
                            }
                        } else {
                            addCandidate({std::move(cyc)}, false, false, 0.0);
                        }
                        continue;
                    }
                    if (pathHes.size() >= 31u || inPathVert[nxt]) continue;
                    u32 eff = 1u;
                    for (size_t k = 1; k < pathHes.size(); ++k) {
                        if (!G.continues(pathHes[k - 1u], pathHes[k])) ++eff;
                    }
                    if (!pathHes.empty() && !G.continues(pathHes.back(), he)) ++eff;
                    if (eff > 6u) continue;
                    bool hasBackChord = false;
                    for (u32 pv : pathVerts) {
                        if (pv != curV && pv != m && neighbors[nxt].contains(pv)) { hasBackChord = true; break; }
                    }
                    if (hasBackChord) continue;
                    inPathVert[nxt] = 1u;
                    inPathEdge[eid] = 1u;
                    pathVerts.push_back(nxt);
                    pathHes.push_back(he);
                    self(self, nxt);
                    pathHes.pop_back();
                    pathVerts.pop_back();
                    inPathEdge[eid] = 0u;
                    inPathVert[nxt] = 0u;
                }
            };
            dfs(dfs, m);
            inPathVert[m] = 0u;
        }
        diag.hasCycleVisits = true;
        diag.cycleVisits = visits;
        diag.hasCycleSearchComplete = true;
        diag.cycleSearchComplete = !aborted;
    }

    // Stage 3: Internal planar partition filtering (index.html L4095-4135)
    u32 skippedPartitions = 0;
    {
        std::vector<std::vector<u32>> eToCands(G.edges.size());
        for (u32 ci = 0; ci < static_cast<u32>(S.size()); ++ci) {
            for (u32 eid : S[ci].edgeIds) eToCands[eid].push_back(ci);
        }
        std::vector<i8> smoothCache(S.size(), -1);
        auto isSmoothLoop = [&](u32 ci) -> bool {
            if (smoothCache[ci] >= 0) return smoothCache[ci] != 0;
            bool ok = true;
            for (const auto& lp : S[ci].loops) {
                const size_t L = lp.size();
                for (size_t k = 0; k < L && ok; ++k) {
                    const u32 prev = lp[(k + L - 1u) % L];
                    const u32 cur = lp[k];
                    const auto& cpa = G.edges[prev >> 1u].cp;
                    const auto& cpb = G.edges[cur >> 1u].cp;
                    const Vec3d hIn = (prev & 1u) ? (cpa[0] - cpa[1]) : (cpa[3] - cpa[2]);
                    const Vec3d hOut = (cur & 1u) ? (cpb[2] - cpb[3]) : (cpb[1] - cpb[0]);
                    const f64 la = hypot3(hIn), lb = hypot3(hOut);
                    if (!(la > G.eps && lb > G.eps && dot(hIn, hOut) >= (1.0 - 1e-7) * la * lb)) ok = false;
                }
            }
            smoothCache[ci] = ok ? 1 : 0;
            return ok;
        };

        std::vector<u8> skip(S.size(), 0u);
        for (u32 ci = 0; ci < static_cast<u32>(S.size()); ++ci) {
            bool isInternal = false;
            const auto& cand = S[ci];
            if (cand.planar && !cand.edgeIds.empty()) {
                bool allGe3 = true;
                for (u32 eid : cand.edgeIds) if (eToCands[eid].size() < 3u) { allGe3 = false; break; }
                if (allGe3) {
                    std::vector<Vec3d> pts;
                    pts.reserve(cand.edgeIds.size() * 4u);
                    for (u32 eid : cand.edgeIds) for (int k = 0; k < 4; ++k) pts.push_back(G.edges[eid].cp[k]);
                    ExPlane pl{};
                    if (G.fitPlane(pts, pl)) {
                        std::unordered_map<u32, i8> sideCache;
                        auto sideOf = [&](u32 otherCi) -> i8 {
                            if (auto it = sideCache.find(otherCi); it != sideCache.end()) return it->second;
                            if (isSmoothLoop(otherCi)) { sideCache[otherCi] = 0; return 0; }
                            bool pos = false, neg = false;
                            for (u32 eid : S[otherCi].edgeIds) {
                                for (int k = 0; k < 4; ++k) {
                                    const f64 dist = dot(pl.n, G.edges[eid].cp[k]) - pl.d;
                                    if (dist > G.eps) pos = true;
                                    if (dist < -G.eps) neg = true;
                                }
                            }
                            const i8 sgn = (pos && !neg) ? 1 : ((neg && !pos) ? -1 : 0);
                            sideCache[otherCi] = sgn;
                            return sgn;
                        };
                        isInternal = true;
                        for (u32 eid : cand.edgeIds) {
                            bool hasPos = false, hasNeg = false;
                            for (u32 otherCi : eToCands[eid]) {
                                if (otherCi == ci) continue;
                                const i8 sgn = sideOf(otherCi);
                                if (sgn == 1) hasPos = true;
                                if (sgn == -1) hasNeg = true;
                            }
                            if (!hasPos || !hasNeg) { isInternal = false; break; }
                        }
                    }
                }
            }
            if (isInternal) {
                skip[ci] = 1u;
                ++skippedPartitions;
            }
        }
        if (skippedPartitions > 0u) {
            std::vector<ExCandidate> filtered;
            filtered.reserve(S.size() - skippedPartitions);
            for (u32 ci = 0; ci < static_cast<u32>(S.size()); ++ci) {
                if (!skip[ci]) filtered.push_back(std::move(S[ci]));
            }
            S = std::move(filtered);
        }
    }
    diag.hasInternalPlanarPartitionsSkipped = true;
    diag.internalPlanarPartitionsSkipped = skippedPartitions;
    diag.hasCandidates = true;
    diag.candidates = static_cast<u32>(S.size());
    diag.hasCandidateCapReached = true;
    diag.candidateCapReached = candidateCapReached;

    // Deterministic selection-cache key (index.html L4136-4144)
    {
        Hash128 h;
        h.mixU32(static_cast<u32>(G.edges.size()));
        for (const auto& e : G.edges) {
            h.mixU32(e.origSegIdx);
            h.mixU32(e.a);
            h.mixU32(e.b);
            h.mixU8(e.boundary ? 1u : 0u);
        }
        h.mixU32(static_cast<u32>(S.size()));
        for (const auto& c : S) {
            h.mixU32(static_cast<u32>(c.loops.size()));
            for (const auto& lp : c.loops) {
                h.mixU32(static_cast<u32>(lp.size()));
                for (u32 he : lp) h.mixU32(he);
            }
            h.mixU8(c.planar ? 1u : 0u);
            h.mixF64(c.cost);
        }
        h.mixU32(5u);
        out.selectionKey = h.hex();
        if (hasPrevKey && opts.previousSelectionKey == out.selectionKey) {
            out.reusedPrevious = true;
            diag.selectionReused = true;
            diag.hasSearchNodes = true;
            diag.searchNodes = 0;
            return true;
        }
    }

    // Stage 4: Closed shell or open fallback selection (index.html L4145-4148)
    std::vector<u32> chosen;
    bool hasClosed = false;
    SearchStats sStats{};
    if (hasShortcut && skippedPartitions == 0u) {
        sStats = shortcutK;
        chosen = std::move(shortcutN);
        hasClosed = true;
    } else {
        if (solveClosedShell(G, S, maxSearchNodes, false, chosen, sStats)) {
            hasClosed = true;
        }
    }
    const bool sourceClosed = hasClosed && !sStats.ambiguousSelection;
    ShellCheck orient{};
    if (hasClosed) {
        orient = checkClosedShell(G, S, chosen);
        if (!orient.valid) orient = checkOpenShell(G, S, chosen);
    } else {
        chosen = solveOpenFallback(G, S, maxSearchNodes, false, sStats);
        orient = checkOpenShell(G, S, chosen);
        diag.partial = true;
    }

    diag.hasSearchNodes = true;
    diag.searchNodes = sStats.searchNodes;
    diag.hasSelectionSearchComplete = true;
    diag.selectionSearchComplete = sStats.selectionSearchComplete;
    diag.hasImprovingSolutions = true;
    diag.improvingSolutions = sStats.improvingSolutions;
    diag.hasScore = sStats.hasScore;
    diag.score = sStats.score;
    diag.hasAmbiguousSelection = true;
    diag.ambiguousSelection = sStats.ambiguousSelection;
    diag.forcedSelection = sStats.forcedSelection;
    diag.searchLimited = sStats.searchLimited;
    diag.ignoredAmbiguousCells = sStats.ignoredAmbiguousCells;
    diag.independentSearches = sStats.independentSearches;

    // Stage 5: Shell, boundary-edge region filtering, and diagnostics (index.html L4149-4224)
    out.shell.reserve(chosen.size());
    std::vector<std::vector<u32>> cellEdgeIds(chosen.size());
    std::vector<std::vector<u32>> eToCell(G.edges.size());
    for (size_t idx = 0; idx < chosen.size(); ++idx) {
        const u32 cid = chosen[idx];
        const auto& cand = S[cid];
        const bool fl = (orient.valid && idx < orient.flip.size() && orient.flip[idx] == 1);
        ResolvedCell rc{};
        rc.id = cid;
        rc.planar = cand.planar;
        rc.sides = cand.sides;
        rc.hasArea = cand.hasArea;
        rc.area = cand.area;
        rc.loops.reserve(cand.loops.size());
        for (const auto& lp : cand.loops) {
            const auto oriented = fl ? reverseHalfLoop(lp) : lp;
            std::vector<SplineCellEdgeRef> refLp;
            refLp.reserve(oriented.size());
            for (u32 he : oriented) {
                refLp.push_back({G.edges[he >> 1u].origSegIdx, (he & 1u) != 0u});
            }
            rc.loops.push_back(std::move(refLp));
        }
        cellEdgeIds[idx] = cand.edgeIds;
        for (u32 eid : cand.edgeIds) eToCell[eid].push_back(static_cast<u32>(idx));
        out.shell.push_back(std::move(rc));
    }

    std::vector<std::vector<u32>> adjNoB(out.shell.size()), adjAll(out.shell.size());
    for (size_t eid = 0; eid < G.edges.size(); ++eid) {
        const auto& clist = eToCell[eid];
        for (u32 a : clist) {
            for (u32 b : clist) {
                if (a == b) continue;
                adjAll[a].push_back(b);
                if (!G.edges[eid].boundary) adjNoB[a].push_back(b);
            }
        }
    }
    std::vector<u8> visR(out.shell.size(), 0u);
    std::vector<std::vector<u32>> regions;
    for (u32 i = 0; i < static_cast<u32>(out.shell.size()); ++i) {
        if (visR[i]) continue;
        std::vector<u32> reg, st{i};
        visR[i] = 1u;
        while (!st.empty()) {
            const u32 u = st.back(); st.pop_back();
            reg.push_back(u);
            for (u32 v : adjNoB[u]) if (!visR[v]) { visR[v] = 1u; st.push_back(v); }
        }
        regions.push_back(std::move(reg));
    }
    std::vector<u8> keep(out.shell.size(), 1u);
    std::vector<i32> fullComp(out.shell.size(), -1);
    i32 fullCnt = 0;
    for (u32 i = 0; i < static_cast<u32>(out.shell.size()); ++i) {
        if (fullComp[i] >= 0) continue;
        std::vector<u32> st{i};
        fullComp[i] = fullCnt;
        while (!st.empty()) {
            const u32 u = st.back(); st.pop_back();
            for (u32 v : adjAll[u]) if (fullComp[v] < 0) { fullComp[v] = fullCnt; st.push_back(v); }
        }
        ++fullCnt;
    }
    for (i32 fc = 0; fc < fullCnt; ++fc) {
        std::vector<size_t> compRegs;
        for (size_t ri = 0; ri < regions.size(); ++ri) {
            if (fullComp[regions[ri][0]] == fc) compRegs.push_back(ri);
        }
        if (compRegs.size() < 2u) continue;
        std::sort(compRegs.begin(), compRegs.end(), [&](size_t a, size_t b) { return regions[a].size() > regions[b].size(); });
        const bool uniqueLargest = regions[compRegs[0]].size() > regions[compRegs[1]].size();
        for (size_t idx = (uniqueLargest ? 1u : 0u); idx < compRegs.size(); ++idx) {
            for (u32 ci : regions[compRegs[idx]]) keep[ci] = 0u;
        }
    }

    std::vector<u32> edgeUse(G.edges.size(), 0u);
    for (size_t i = 0; i < out.shell.size(); ++i) {
        if (keep[i]) {
            out.fills.push_back(out.shell[i]);
            for (u32 eid : cellEdgeIds[i]) ++edgeUse[eid];
        } else {
            out.discarded.push_back(out.shell[i]);
        }
    }

    diag.hasUnresolvedBoundary = true;
    diag.unresolvedBoundary.clear();
    out.boundaryEdges.clear();
    out.unusedEdges = std::move(peeledSegs);
    for (size_t eid = 0; eid < G.edges.size(); ++eid) {
        if (G.edges[eid].boundary && edgeUse[eid] == 2u) diag.unresolvedBoundary.push_back(G.edges[eid].origSegIdx);
        if (edgeUse[eid] == 1u) out.boundaryEdges.push_back(G.edges[eid].origSegIdx);
        if (edgeUse[eid] == 0u) out.unusedEdges.push_back(G.edges[eid].origSegIdx);
    }

    if (sourceClosed) {
        i32 loopEuler = 0;
        for (const auto& t : out.shell) loopEuler += 2 - static_cast<i32>(t.loops.size());
        diag.hasEulerCharacteristic = true;
        diag.eulerCharacteristic = static_cast<i32>(G.nodes.size()) - static_cast<i32>(G.edges.size()) + loopEuler;
    } else {
        diag.hasEulerCharacteristic = false;
    }
    diag.hasComponents = true;
    diag.components = orient.valid ? orient.components : static_cast<u32>(regions.size());
    diag.hasPinchedVertices = true;
    diag.pinchedVertices = orient.valid ? static_cast<u32>(orient.pinchedVertices.size()) : 0u;
    diag.hasVertexManifold = true;
    diag.vertexManifold = (diag.pinchedVertices == 0u);
    if (sourceClosed && diag.vertexManifold) {
        diag.hasGenus = true;
        diag.genus = static_cast<f64>(2 * static_cast<i32>(diag.components) - diag.eulerCharacteristic) * 0.5;
    } else {
        diag.hasGenus = false;
    }
    out.sourceClosed = sourceClosed;
    out.status = (!sourceClosed || !out.discarded.empty() || !diag.unresolvedBoundary.empty())
        ? (out.fills.empty() ? ResolveStatus::Unresolved : ResolveStatus::SurfaceOpen)
        : ResolveStatus::ClosedCandidate;
    return true;
}

// ============================================================================
// resolvePinchedFans port (index.html L4783-4865)
// ============================================================================
void tryResolvePinchedFans(const SplineCageData& cage,
                           const std::vector<ExNode>& nodes,
                           const std::vector<ExEdgeInput>& edges,
                           const ResolveOptions& opts,
                           ResolveResult& result) {
    const auto& d = result.diagnostics;
    if (result.sourceClosed || result.boundaryEdges.empty() ||
        !d.cycleSearchComplete || !d.selectionSearchComplete || d.candidateCapReached ||
        !d.hasPlanes || d.planes <= 1u) {
        return;
    }
    u32 triangles = 0;
    for (const auto& f : result.shell) {
        if (f.planar && f.sides == 3u && ++triangles == 6u) break;
    }
    if (triangles < 6u) return;

    std::unordered_map<u32, std::vector<u32>> incident;
    std::vector<u32> incidentOrder;
    for (const auto& e : edges) {
        const u32 va = cage.segments[e.origSegIdx].a;
        const u32 vb = cage.segments[e.origSegIdx].b;
        if (!incident.contains(va)) incidentOrder.push_back(va);
        incident[va].push_back(e.origSegIdx);
        if (!incident.contains(vb)) incidentOrder.push_back(vb);
        incident[vb].push_back(e.origSegIdx);
    }
    struct StarEntry {
        std::vector<u32> edgeOrder;
        std::unordered_map<u32, std::vector<u32>> edges;
    };
    std::unordered_map<u32, StarEntry> stars;
    std::vector<u32> starOrder;
    for (u32 v : incidentOrder) {
        const auto& elist = incident[v];
        if (elist.size() >= 6u && (elist.size() % 2u) == 0u) {
            auto& st = stars[v];
            starOrder.push_back(v);
            st.edgeOrder.reserve(elist.size());
            for (u32 sid : elist) {
                if (!st.edges.contains(sid)) st.edgeOrder.push_back(sid);
                st.edges[sid];
            }
        }
    }
    if (stars.empty()) return;

    std::unordered_set<u32> openSet(result.boundaryEdges.begin(), result.boundaryEdges.end());
    std::unordered_set<u32> exposed;
    auto originVert = [&](const SplineCellEdgeRef& ref) -> u32 {
        const auto& seg = cage.segments[ref.edge];
        return ref.reversed ? seg.b : seg.a;
    };
    for (const auto& face : result.shell) {
        for (const auto& lp : face.loops) {
            for (size_t k = 0; k < lp.size(); ++k) {
                const u32 id = originVert(lp[k]);
                auto sit = stars.find(id);
                if (sit == stars.end()) continue;
                const u32 rim = lp[(k + 1u) % lp.size()].edge;
                if (face.loops.size() != 1u || lp.size() != 3u || !face.planar ||
                    (openSet.contains(rim) && cage.segments[rim].boundary)) {
                    stars.erase(sit);
                    continue;
                }
                if (openSet.contains(rim)) exposed.insert(id);
                sit->second.edges[lp[k].edge].push_back(originVert(lp[(k + 2u) % 3u]));
                sit->second.edges[lp[(k + 2u) % 3u].edge].push_back(originVert(lp[(k + 1u) % 3u]));
            }
        }
    }

    struct Sector { u32 virtualNodeIdx; std::unordered_set<u32> diagonals; };
    std::unordered_map<u32, Sector> sectors;
    std::vector<u32> sectorOrder;
    std::unordered_map<u32, std::unordered_set<u32>> neighbors;
    std::vector<ExNode> splitNodes = nodes;
    u32 nextVirtualKey = static_cast<u32>(cage.vertices.size());

    for (u32 id : starOrder) {
        auto sit = stars.find(id);
        if (sit == stars.end() || !exposed.contains(id)) continue;
        const auto& star = sit->second;
        const Vec3d p = cage.vertices[id].pos;
        std::unordered_map<u32, std::vector<u32>> link;
        std::vector<u32> witnesses;
        bool starOk = true;
        for (u32 sid : star.edgeOrder) {
            const auto& opposite = star.edges.at(sid);
            const auto& seg = cage.segments[sid];
            const u32 other = (seg.a == id) ? seg.b : seg.a;
            const Vec3d ha = (seg.a == id) ? seg.ha : seg.hb;
            const Vec3d hb = (seg.a == id) ? seg.hb : seg.ha;
            if (opposite.size() != 2u || !spline_sampling::isStraightCubic(p, cage.vertices[other].pos, ha, hb)) {
                starOk = false;
                break;
            }
            link[other] = opposite;
            const Vec3d axis = cage.vertices[other].pos - p;
            const Vec3d n0 = cross(axis, cage.vertices[opposite[0]].pos - p);
            const Vec3d n1 = cross(axis, cage.vertices[opposite[1]].pos - p);
            if (dot(n0, n1) < 0.0 && hypot3(cross(n0, n1)) <= 1e-9 * hypot3(n0) * hypot3(n1)) {
                witnesses.push_back(other);
            }
        }
        if (!starOk || link.size() != star.edges.size() || witnesses.empty()) continue;

        std::unordered_set<u32> diagonals, visited;
        bool hasPrev = false;
        u32 prev = 0, current = witnesses[0];
        while (link.contains(current) && !visited.contains(current)) {
            if ((visited.size() % 2u) == 0u) diagonals.insert(current);
            visited.insert(current);
            const auto& pair = link[current];
            u32 next = pair[0];
            if (hasPrev && next == prev && pair.size() > 1u) next = pair[1];
            else if (hasPrev && next == prev) next = kInvalidU32;
            prev = current;
            hasPrev = true;
            current = next;
        }
        if (current != witnesses[0] || visited.size() != star.edges.size()) continue;
        bool allWitnessesInDiag = true;
        for (u32 w : witnesses) if (!diagonals.contains(w)) { allWitnessesInDiag = false; break; }
        if (!allWitnessesInDiag) continue;

        const u32 vIdx = static_cast<u32>(splitNodes.size());
        splitNodes.push_back({nextVirtualKey++, p});
        neighbors[id] = std::move(visited);
        sectors[id] = {vIdx, std::move(diagonals)};
        sectorOrder.push_back(id);
    }
    if (sectors.empty()) return;

    std::unordered_map<u32, u32> origVertToNode;
    for (u32 i = 0; i < static_cast<u32>(nodes.size()); ++i) origVertToNode[nodes[i].origKey] = i;

    std::vector<ExEdgeInput> splitEdges;
    splitEdges.reserve(edges.size());
    for (const auto& e : edges) {
        const u32 va = cage.segments[e.origSegIdx].a;
        const u32 vb = cage.segments[e.origSegIdx].b;
        u32 na = origVertToNode[va];
        u32 nb = origVertToNode[vb];
        if (auto it = sectors.find(va); it != sectors.end() && it->second.diagonals.contains(vb)) na = it->second.virtualNodeIdx;
        if (auto it = sectors.find(vb); it != sectors.end() && it->second.diagonals.contains(va)) nb = it->second.virtualNodeIdx;
        splitEdges.push_back({e.origSegIdx, na, nb, e.boundary, e.ta, e.tb});
    }

    ResolveResult recovered;
    ResolveOptions recOpts{};
    recOpts.tolerance = opts.tolerance;
    recOpts.curveSamples = opts.curveSamples;
    recOpts.maxCycleVisits = opts.maxCycleVisits;
    recOpts.maxCandidates = opts.maxCandidates;
    recOpts.maxSearchNodes = opts.maxSearchNodes;
    if (!extractCells(splitNodes, splitEdges, recOpts, false, recovered, nullptr)) return;
    if (!recovered.diagnostics.vertexManifold || recovered.diagnostics.ambiguousSelection ||
        !recovered.diagnostics.selectionSearchComplete || !recovered.diagnostics.cycleSearchComplete ||
        recovered.diagnostics.candidateCapReached) {
        return;
    }
    if (!recovered.sourceClosed) {
        std::unordered_map<u32, std::array<u32, 2>> uses;
        for (const auto& face : recovered.shell) {
            for (const auto& lp : face.loops) {
                for (const auto& ref : lp) uses[ref.edge][ref.reversed ? 1u : 0u]++;
            }
        }
        std::unordered_set<u32> visited;
        std::vector<u32> pending;
        for (u32 vid : sectorOrder) {
            visited.insert(vid);
            pending.push_back(vid);
        }
        while (!pending.empty()) {
            const u32 v = pending.back(); pending.pop_back();
            for (u32 sid : incident[v]) {
                auto it = uses.find(sid);
                if (it == uses.end() || it->second[0] != 1u || it->second[1] != 1u) return;
                const auto& seg = cage.segments[sid];
                const u32 other = (seg.a == v) ? seg.b : seg.a;
                if (visited.insert(other).second) pending.push_back(other);
            }
        }
    }

    for (auto& face : recovered.shell) {
        if (!face.planar || face.loops.size() != 1u || face.loops[0].size() != 4u) continue;
        auto& lp = face.loops[0];
        const u32 a = originVert(lp[0]);
        const u32 b = originVert(lp[2]);
        const bool diagA = neighbors.contains(a) && neighbors[a].contains(b);
        const bool diagB = neighbors.contains(b) && neighbors[b].contains(a);
        if (diagA || diagB) {
            std::rotate(lp.begin(), lp.begin() + 1, lp.end());
        }
    }
    // Keep fills and discarded synchronized with any shell loop rotation
    // (mirrors JS shared loop array reference behavior!)
    std::unordered_map<u32, const std::vector<std::vector<SplineCellEdgeRef>>*> shellLoops;
    for (const auto& f : recovered.shell) shellLoops[f.id] = &f.loops;
    for (auto& f : recovered.fills) if (auto it = shellLoops.find(f.id); it != shellLoops.end()) f.loops = *it->second;
    for (auto& f : recovered.discarded) if (auto it = shellLoops.find(f.id); it != shellLoops.end()) f.loops = *it->second;

    recovered.diagnostics.pinchedVertices = static_cast<u32>(sectors.size());
    recovered.diagnostics.vertexManifold = false;
    if (recovered.diagnostics.hasEulerCharacteristic) {
        recovered.diagnostics.eulerCharacteristic -= static_cast<i32>(sectors.size());
    }
    recovered.diagnostics.hasGenus = false;
    result = std::move(recovered);
}

} // namespace

// ============================================================================
// Public: resolveTranslatedRingCells (index.html L9496-9598)
// ============================================================================
bool resolveTranslatedRingCells(const SplineCageData& cage, ResolveResult& outResult) {
    if (cage.sequences.size() < 1000u) return false;
    const size_t nVerts = cage.vertices.size();
    const size_t nSegs = cage.segments.size();
    if (nVerts == 0u || nSegs == 0u) return false;

    std::vector<i32> rails(nVerts, -1); // bottom vertex -> rail segIdx
    std::vector<i32> upper(nVerts, -1); // top vertex -> rail segIdx
    std::vector<u8> seenSeg(nSegs, 0u);
    bool hasDelta = false;
    Vec3d delta{};
    size_t railCount = 0;

    for (const auto& q : cage.sequences) {
        if (q.closed) continue;
        if (q.segments.size() != 1u) return false;
        const u32 sid = q.segments[0];
        if (sid >= nSegs) return false;
        const auto& e = cage.segments[sid];
        if (e.a >= nVerts || e.b >= nVerts || rails[e.a] >= 0 || upper[e.b] >= 0 || e.boundary) return false;
        if (e.ha.x != 0.0 || e.ha.y != 0.0 || e.ha.z != 0.0 || e.hb.x != 0.0 || e.hb.y != 0.0 || e.hb.z != 0.0) return false;
        const Vec3d& a = cage.vertices[e.a].pos;
        const Vec3d& b = cage.vertices[e.b].pos;
        if (!hasDelta) { delta = b - a; hasDelta = true; }
        for (int k = 0; k < 3; ++k) {
            const f64 av = vecAxis(a, k), bv = vecAxis(b, k), dv = vecAxis(delta, k);
            if (std::abs(bv - av - dv) > 32.0 * kEpsD * std::max({1.0, std::abs(bv), std::abs(av)})) return false;
        }
        rails[e.a] = static_cast<i32>(sid);
        upper[e.b] = static_cast<i32>(sid);
        if (!seenSeg[sid]) { seenSeg[sid] = 1u; ++railCount; }
    }
    if (!hasDelta || railCount * 2u != nVerts) return false;

    std::vector<i32> topEdge(nVerts, -1); // top vertex -> outgoing top segIdx
    std::vector<size_t> rings;
    std::vector<Vec3d> points;
    size_t baseCount = 0, topCount = 0, seenTotal = railCount;
    for (size_t qi = 0; qi < cage.sequences.size(); ++qi) {
        const auto& q = cage.sequences[qi];
        if (!q.closed) continue;
        if (q.segments.size() < 3u || q.first >= nVerts) return false;
        const bool bottom = rails[q.first] >= 0;
        u32 at = q.first;
        for (u32 sid : q.segments) {
            if (sid >= nSegs || seenSeg[sid]) return false;
            const auto& e = cage.segments[sid];
            if (e.a != at || e.boundary || e.b >= nVerts) return false;
            if (bottom) {
                if (rails[at] < 0 || upper[at] >= 0) return false;
                const Vec3d& p0 = cage.vertices[e.a].pos;
                const Vec3d& p3 = cage.vertices[e.b].pos;
                points.push_back(p0);
                points.push_back(p0 + e.ha);
                points.push_back(p3 + e.hb);
                points.push_back(p3);
                ++baseCount;
            } else {
                if (upper[at] < 0 || rails[at] >= 0 || topEdge[at] >= 0) return false;
                topEdge[at] = static_cast<i32>(sid);
                ++topCount;
            }
            seenSeg[sid] = 1u;
            ++seenTotal;
            at = e.b;
        }
        if (at != q.first) return false;
        if (bottom) rings.push_back(qi);
    }
    if (baseCount != railCount || topCount != baseCount || seenTotal != nSegs) return false;

    BestPlane plane{};
    if (!fitBestPlane(points, plane) || !plane.planar ||
        std::abs(dot(plane.normal, delta)) < 1e-8 || plane.maxError > 1e-9) {
        return false;
    }

    const bool hasHardEdges = std::abs(dot(plane.normal, unitVec3(delta))) > 1.0 - 1e-12;
    std::vector<u32> hardEdges;
    struct RingRec {
        std::vector<Vec2d> poly;
        f64 area = 0.0;
        std::vector<SplineCellEdgeRef> bottom, lid;
        struct Wall { bool flat; std::vector<SplineCellEdgeRef> loop; };
        std::vector<Wall> walls;
        bool flip = false;
    };
    std::vector<RingRec> regions;
    regions.reserve(rings.size());
    f64 scale = 0.0;
    const f64 dotND = dot(plane.normal, delta);
    std::vector<u8> mapped(nSegs, 0u);

    for (size_t qi : rings) {
        const auto& q = cage.sequences[qi];
        RingRec rec{};
        rec.bottom.reserve(q.segments.size());
        rec.lid.reserve(q.segments.size());
        rec.walls.reserve(q.segments.size());
        for (size_t si = 0; si < q.segments.size(); ++si) {
            const u32 eid = q.segments[si];
            const auto& e = cage.segments[eid];
            const u32 railA = static_cast<u32>(rails[e.a]);
            const u32 railB = static_cast<u32>(rails[e.b]);
            const i32 tid = topEdge[cage.segments[railA].b];
            if (tid < 0) return false;
            const u32 tIdx = static_cast<u32>(tid);
            const auto& t = cage.segments[tIdx];
            if (t.b != cage.segments[railB].b || mapped[tIdx]) return false;
            if (e.ha.x != t.ha.x || e.ha.y != t.ha.y || e.ha.z != t.ha.z ||
                e.hb.x != t.hb.x || e.hb.y != t.hb.y || e.hb.z != t.hb.z) {
                return false;
            }
            mapped[tIdx] = 1u;
            const Vec3d& p0 = cage.vertices[e.a].pos;
            const Vec3d& p3 = cage.vertices[e.b].pos;
            const Vec3d chord = p3 - p0;
            const f64 chLen = hypot3(chord);
            if (chLen <= 1e-9) return false;

            if (hasHardEdges) {
                hardEdges.push_back(eid);
                hardEdges.push_back(tIdx);
                const u32 prevId = q.segments[(rec.bottom.size() + q.segments.size() - 1u) % q.segments.size()];
                const auto& prev = cage.segments[prevId];
                const Vec3d& pp0 = cage.vertices[prev.a].pos;
                const Vec3d& pp3 = cage.vertices[prev.b].pos;
                const Vec3d before = unitVec3(cubicEndTangent({pp0, pp0 + prev.ha, pp3 + prev.hb, pp3}, 1.0));
                const Vec3d after = unitVec3(cubicEndTangent({p0, p0 + e.ha, p3 + e.hb, p3}, 0.0));
                if (dot(before, after) <= 0.0 || hypot3(cross(before, after)) > 1e-4) hardEdges.push_back(railA);
            }

            const bool flat = hypot3(cross(chord, e.ha)) <= 1e-10 * chLen &&
                              hypot3(cross(chord, e.hb)) <= 1e-10 * chLen;
            std::vector<spline_sampling::SampledCubicPoint> samples;
            const f64 approx = std::max(1.0, std::floor((e.approxAngle.has_value() && *e.approxAngle != 0.0 ? *e.approxAngle : (cage.approxAngle != 0.0 ? cage.approxAngle : 10.0)) + 0.5));
            if (spline_sampling::isStraightCubic(p0, p3, e.ha, e.hb)) {
                samples.push_back({0.0, p0, {}, 0u});
                samples.push_back({1.0, p3, {}, 0u});
            } else {
                spline_sampling::sampleCubicSegment(p0, p3, e.ha, e.hb, approx, samples);
            }
            for (size_t k = 0; k + 1u < samples.size(); ++k) {
                const Vec3d rel = samples[k].position - plane.origin;
                const f64 u = dot(rel, plane.u), w = dot(rel, plane.v);
                scale = std::max({scale, std::abs(u), std::abs(w)});
                rec.poly.push_back({u, w});
            }
            rec.bottom.push_back({eid, false});
            rec.lid.push_back({tIdx, false});
            rec.walls.push_back({flat, {{eid, false}, {railB, false}, {tIdx, true}, {railA, true}}});
        }
        f64 twice = 0.0;
        for (size_t j = 1; j + 1u < rec.poly.size(); ++j) {
            const Vec2d& a = rec.poly[0], &b = rec.poly[j], &c = rec.poly[j + 1u];
            twice += (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
        }
        if (!(std::abs(twice) > 1e-14)) return false;
        if (twice < 0.0) std::reverse(rec.poly.begin(), rec.poly.end());
        rec.area = std::abs(twice) * 0.5;
        rec.flip = (twice * dotND) < 0.0;
        regions.push_back(std::move(rec));
    }

    std::vector<NestItem> nestItems;
    nestItems.reserve(regions.size());
    for (u32 i = 0; i < static_cast<u32>(regions.size()); ++i) {
        nestItems.push_back({&regions[i].poly, regions[i].area, i, -1});
    }
    std::vector<std::vector<size_t>> children;
    nestPlanarRegions(nestItems, children, scale * 2e-7);

    outResult = ResolveResult{};
    outResult.sourceClosed = true;
    outResult.status = ResolveStatus::ClosedCandidate;
    outResult.hasRingHardEdges = hasHardEdges;
    if (hasHardEdges) outResult.ringHardEdges = std::move(hardEdges);

    auto pushFace = [&](std::vector<std::vector<SplineCellEdgeRef>> loops, bool planar, bool hasArea, f64 area) {
        ResolvedCell rc{};
        rc.id = static_cast<u32>(outResult.fills.size());
        rc.planar = planar;
        rc.sides = static_cast<u32>(loops[0].size());
        rc.hasArea = hasArea;
        rc.area = area;
        rc.loops = std::move(loops);
        outResult.fills.push_back(std::move(rc));
    };

    u32 components = 0, genus = 0;
    for (size_t ri = 0; ri < regions.size(); ++ri) {
        bool inside = false;
        for (i32 p = nestItems[ri].parentRegion; p >= 0; p = nestItems[p].parentRegion) inside = !inside;
        if (inside) continue;
        std::vector<std::vector<SplineCellEdgeRef>> baseLoops, lidLoops;
        ++components;
        genus += static_cast<u32>(children[ri].size());
        auto processPart = [&](size_t idx, bool isOuter) {
            const auto& part = regions[idx];
            const bool flip = part.flip != (!isOuter);
            for (const auto& w : part.walls) {
                pushFace({flip ? reverseEdgeRefLoop(w.loop) : w.loop}, w.flat, false, 0.0);
            }
            baseLoops.push_back(flip ? part.bottom : reverseEdgeRefLoop(part.bottom));
            lidLoops.push_back(flip ? reverseEdgeRefLoop(part.lid) : part.lid);
        };
        processPart(ri, true);
        f64 area = regions[ri].area;
        for (size_t hi : children[ri]) {
            processPart(hi, false);
            area -= regions[hi].area;
        }
        pushFace(std::move(baseLoops), true, true, area);
        pushFace(std::move(lidLoops), true, true, area);
    }
    outResult.shell = outResult.fills;
    auto& d = outResult.diagnostics;
    d.translatedRings = true;
    d.hasComponents = true;
    d.components = components;
    d.hasGenus = true;
    d.genus = static_cast<f64>(genus);
    d.hasEulerCharacteristic = true;
    d.eulerCharacteristic = static_cast<i32>(2 * (components - genus));
    d.hasVertexManifold = true;
    d.vertexManifold = true;
    d.hasCycleSearchComplete = true;
    d.cycleSearchComplete = true;
    d.hasSelectionSearchComplete = true;
    d.selectionSearchComplete = true;
    d.hasCandidateCapReached = true;
    d.candidateCapReached = false;
    d.hasAmbiguousSelection = true;
    d.ambiguousSelection = false;
    d.hasUnresolvedBoundary = true;
    d.hasPinchedVertices = true;
    d.pinchedVertices = 0;
    d.hasPlanarRule = true;
    d.planarRule = "even-odd";
    return true;
}

// ============================================================================
// Public: resolveCage (index.html L4866-4905)
// ============================================================================
bool resolveCage(const SplineCageData& cage,
                 const ResolveOptions& options,
                 ResolveResult& outResult,
                 std::string* outError) {
    if (resolveTranslatedRingCells(cage, outResult)) return true;

    std::vector<ExNode> nodes;
    std::vector<i32> vToDense(cage.vertices.size(), -1);
    nodes.reserve(cage.vertices.size());
    for (u32 vi = 0; vi < static_cast<u32>(cage.vertices.size()); ++vi) {
        if (!isFiniteVec3(cage.vertices[vi].pos)) continue;
        vToDense[vi] = static_cast<i32>(nodes.size());
        nodes.push_back({vi, cage.vertices[vi].pos});
    }

    struct PairHash {
        size_t operator()(u64 k) const noexcept {
            k ^= k >> 33; k *= 0xff51afd7ed558ccdull; k ^= k >> 33; k *= 0xc4ceb9fe1a85ec53ull; k ^= k >> 33;
            return static_cast<size_t>(k);
        }
    };
    const u64 nNodes = static_cast<u64>(nodes.size());
    std::unordered_map<u64, u32, PairHash> firstPair;
    std::unordered_map<u64, std::unordered_map<SpanKey, u32, SpanKeyHash>, PairHash> parallel;
    std::vector<ExEdgeInput> edges;
    std::vector<u32> duplicates;
    edges.reserve(cage.segments.size());

    for (u32 si = 0; si < static_cast<u32>(cage.segments.size()); ++si) {
        const auto& seg = cage.segments[si];
        if (seg.a >= cage.vertices.size() || seg.b >= cage.vertices.size()) continue;
        const i32 aIdx = vToDense[seg.a];
        const i32 bIdx = vToDense[seg.b];
        if (aIdx < 0 || bIdx < 0 || aIdx == bIdx) continue;
        if (hypot3(nodes[aIdx].p - nodes[bIdx].p) <= 1e-9) continue;
        if (!isFiniteVec3(seg.ha) || !isFiniteVec3(seg.hb)) continue;

        const u32 lo = static_cast<u32>(std::min(aIdx, bIdx));
        const u32 hi = static_cast<u32>(std::max(aIdx, bIdx));
        const u64 pair = static_cast<u64>(lo) * nNodes + hi;
        const ExEdgeInput row{si, static_cast<u32>(aIdx), static_cast<u32>(bIdx), seg.boundary, seg.ha * 3.0, seg.hb * -3.0};
        if (auto it = firstPair.find(pair); it != firstPair.end()) {
            auto& loci = parallel[pair];
            if (loci.empty()) {
                const u32 firstEdgeIdx = it->second;
                const u32 firstSegIdx = edges[firstEdgeIdx].origSegIdx;
                loci.emplace(makeSpanKey(cage, cage.segments[firstSegIdx]), firstEdgeIdx);
            }
            const SpanKey key = makeSpanKey(cage, seg);
            if (auto lit = loci.find(key); lit != loci.end()) {
                if (seg.boundary) edges[lit->second].boundary = true;
                duplicates.push_back(si);
                continue;
            }
            loci.emplace(key, static_cast<u32>(edges.size()));
        } else {
            firstPair.emplace(pair, static_cast<u32>(edges.size()));
        }
        edges.push_back(row);
    }

    if (edges.empty()) {
        outResult = ResolveResult{};
        outResult.status = ResolveStatus::Unresolved;
        outResult.diagnostics.hasReason = true;
        outResult.diagnostics.reason = "no-edges";
        outResult.diagnostics.hasPlanarRule = false;
        return true;
    }

    const bool allowReuse = duplicates.empty() && !options.previousSelectionKey.empty();
    if (!extractCells(nodes, edges, options, allowReuse, outResult, outError)) return false;
    if (outResult.reusedPrevious) return true;

    tryResolvePinchedFans(cage, nodes, edges, options, outResult);
    if (!duplicates.empty()) {
        outResult.unusedEdges.insert(outResult.unusedEdges.end(), duplicates.begin(), duplicates.end());
        outResult.diagnostics.coincidentSpans = static_cast<u32>(duplicates.size());
    }
    outResult.diagnostics.hasPlanarRule = true;
    outResult.diagnostics.planarRule = "even-odd";
    return true;
}

void nestPlanarRegions(std::vector<PlanarNestRegion>& regions,
                       std::vector<std::vector<u32>>& outChildren,
                       f64 eps) {
    std::vector<NestItem> items;
    items.reserve(regions.size());
    for (const auto& r : regions) {
        items.push_back({&r.poly, r.area, r.component, r.parent});
    }
    std::vector<std::vector<size_t>> rawChildren;
    nestPlanarRegions(items, rawChildren, eps);
    outChildren.assign(regions.size(), {});
    for (size_t i = 0; i < regions.size(); ++i) {
        regions[i].parent = items[i].parentRegion;
        outChildren[i].reserve(rawChildren[i].size());
        for (size_t c : rawChildren[i]) {
            outChildren[i].push_back(static_cast<u32>(c));
        }
    }
}

std::vector<SplineCell> resolveCageCells(const SplineCageData& cage) {
    ResolveResult res;
    if (!resolveCage(cage, {}, res, nullptr)) return {};
    std::vector<SplineCell> out;
    out.reserve(res.fills.size());
    for (auto& f : res.fills) {
        SplineCell cell{};
        cell.loops = std::move(f.loops);
        cell.hasPlanar = true;
        cell.planar = f.planar;
        out.push_back(std::move(cell));
    }
    return out;
}

} // namespace frame::cage_resolver
