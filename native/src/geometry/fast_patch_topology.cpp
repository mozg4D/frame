#include "geometry/fast_patch_topology.hpp"
#include "geometry/spline_sampling.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace frame::fast_patch {

namespace {

inline u32 f2u(f64 x) {
    return std::bit_cast<u32>(static_cast<f32>(x));
}

inline u32 jsRoundPosU32(f64 x) {
    if (!std::isfinite(x) || x <= 0.0) return 0u;
    return static_cast<u32>(std::floor(x + 0.5));
}

inline f64 jsRoundPos(f64 x) {
    if (!std::isfinite(x)) return 0.0;
    return std::floor(x + 0.5);
}

inline u64 packUndirectedEdge(u32 a, u32 b) {
    const u32 lo = a < b ? a : b;
    const u32 hi = a < b ? b : a;
    return (static_cast<u64>(lo) << 32) | static_cast<u64>(hi);
}

inline u64 splitmix64(u64 x) {
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

template<bool Values = true>
class FlatMapU64ToU64 {
public:
    explicit FlatMapU64ToU64(size_t expected = 16) {
        size_t cap = 16;
        const size_t target = std::max<size_t>(16, expected * 2);
        while (cap < target) cap <<= 1;
        keys_.assign(cap, kEmpty_);
        if constexpr (Values) values_.assign(cap, 0u);
        mask_ = cap - 1u;
    }

    bool insert(u64 key, u64 value, bool overwrite = false) {
        if (key == kEmpty_) {
            const bool inserted = !hasEmpty_;
            if (inserted || overwrite) emptyValue_ = value;
            hasEmpty_ = true;
            return inserted;
        }
        if ((size_ + 1u) * 10u >= keys_.size() * 7u) {
            rehash(keys_.size() << 1);
        }
        size_t idx = static_cast<size_t>(splitmix64(key)) & mask_;
        while (true) {
            if (keys_[idx] == kEmpty_) {
                keys_[idx] = key;
                if constexpr (Values) values_[idx] = value;
                ++size_;
                return true;
            }
            if (keys_[idx] == key) {
                if constexpr (Values) if (overwrite) values_[idx] = value;
                return false;
            }
            idx = (idx + 1u) & mask_;
        }
    }

    bool find(u64 key, u64* outVal = nullptr) const {
        if (key == kEmpty_) {
            if (hasEmpty_ && outVal) *outVal = emptyValue_;
            return hasEmpty_;
        }
        size_t idx = static_cast<size_t>(splitmix64(key)) & mask_;
        while (true) {
            const u64 k = keys_[idx];
            if (k == kEmpty_) return false;
            if (k == key) {
                if constexpr (Values) if (outVal) *outVal = values_[idx];
                return true;
            }
            idx = (idx + 1u) & mask_;
        }
    }

private:
    void rehash(size_t newCap) {
        std::vector<u64> oldKeys = std::move(keys_);
        std::vector<u64> oldVals = std::move(values_);
        keys_.assign(newCap, kEmpty_);
        if constexpr (Values) values_.assign(newCap, 0u);
        mask_ = newCap - 1u;
        size_ = 0u;
        for (size_t i = 0; i < oldKeys.size(); ++i) {
            if (oldKeys[i] != kEmpty_) {
                insert(oldKeys[i], Values ? oldVals[i] : 0u, false);
            }
        }
    }

    static constexpr u64 kEmpty_ = std::numeric_limits<u64>::max();
    std::vector<u64> keys_;
    std::vector<u64> values_;
    size_t mask_ = 0u;
    size_t size_ = 0u;
    bool hasEmpty_ = false;
    u64 emptyValue_ = 0u;
};

struct Vec2dLocal {
    f64 x = 0.0;
    f64 y = 0.0;
    bool equals(const Vec2dLocal& o) const { return x == o.x && y == o.y; }
};

inline f64 vdot(const Vec3d& a, const Vec3d& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline Vec3d vcross(const Vec3d& a, const Vec3d& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

inline Vec3d vsub(const Vec3d& a, const Vec3d& b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

inline Vec3d vadd(const Vec3d& a, const Vec3d& b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

inline f64 vhypot(f64 x, f64 y, f64 z) {
    return std::hypot(x, y, z);
}

inline f64 vlen(const Vec3d& a) {
    return std::hypot(a.x, a.y, a.z);
}

inline bool vunit(const Vec3d& a, Vec3d& out) {
    const f64 l = vlen(a);
    if (l > 1e-12) {
        out = {a.x / l, a.y / l, a.z / l};
        return true;
    }
    return false;
}

inline bool vperp(const Vec3d& v, const Vec3d& t, Vec3d& out) {
    const f64 d = vdot(v, t);
    return vunit({v.x - t.x * d, v.y - t.y * d, v.z - t.z * d}, out);
}

inline bool isCanonical(const Vec3d& p0, const Vec3d& p3) {
    if (p0.x != p3.x) return p0.x < p3.x;
    if (p0.y != p3.y) return p0.y < p3.y;
    return p0.z <= p3.z;
}

inline Vec3d bezEval(const Vec3d& p0, const Vec3d& p1, const Vec3d& p2, const Vec3d& p3, f64 t) {
    if (t <= 0.0) return p0;
    if (t >= 1.0) return p3;
    const f64 s = 1.0 - t;
    const f64 s2 = s * s;
    const f64 t2 = t * t;
    const f64 b1 = 3.0 * s2 * t;
    const f64 b2 = 3.0 * s * t2;
    const f64 b3 = t2 * t;
    return {
        p0.x + (p1.x - p0.x) * b1 + (p2.x - p0.x) * b2 + (p3.x - p0.x) * b3,
        p0.y + (p1.y - p0.y) * b1 + (p2.y - p0.y) * b2 + (p3.y - p0.y) * b3,
        p0.z + (p1.z - p0.z) * b1 + (p2.z - p0.z) * b2 + (p3.z - p0.z) * b3,
    };
}

inline Vec3d bezDeriv(const Vec3d& p0, const Vec3d& p1, const Vec3d& p2, const Vec3d& p3, f64 t) {
    const f64 s = 1.0 - t;
    const f64 w0 = 3.0 * s * s;
    const f64 w1 = 6.0 * s * t;
    const f64 w2 = 3.0 * t * t;
    return {
        (p1.x - p0.x) * w0 + (p2.x - p1.x) * w1 + (p3.x - p2.x) * w2,
        (p1.y - p0.y) * w0 + (p2.y - p1.y) * w1 + (p3.y - p2.y) * w2,
        (p1.z - p0.z) * w0 + (p2.z - p1.z) * w1 + (p3.z - p2.z) * w2,
    };
}

inline Vec3d bezTangent(const Vec3d& p0, const Vec3d& p1, const Vec3d& p2, const Vec3d& p3, f64 t) {
    const f64 ch = std::max(1e-12, vlen(vsub(p3, p0)));
    const Vec3d d = bezDeriv(p0, p1, p2, p3, t);
    const f64 dl = vlen(d);
    if (dl > 1e-6 * ch) return {d.x / dl, d.y / dl, d.z / dl};
    const Vec3d alt = t <= 0.5 ? vsub(p2, p0) : vsub(p3, p1);
    const f64 al = vlen(alt);
    if (al > 1e-6 * ch) return {alt.x / al, alt.y / al, alt.z / al};
    const Vec3d c = vsub(p3, p0);
    f64 cl = vlen(c);
    if (cl == 0.0) cl = 1.0;
    return {c.x / cl, c.y / cl, c.z / cl};
}

inline void segmentPointsRaw(const FastPatchCageInput& cage, u32 eid, Vec3d outCp[4]) {
    const FastPatchEdgeInput& e = cage.edges[eid];
    const Vec3d& pa = cage.vertices[e.a];
    const Vec3d& pb = cage.vertices[e.b];
    outCp[0] = pa;
    outCp[1] = vadd(pa, e.ha);
    outCp[2] = vadd(pb, e.hb);
    outCp[3] = pb;
}

inline void edgeControlPoints(const FastPatchCageInput& cage, u32 eid, bool rev, Vec3d outCp[4]) {
    Vec3d cp[4];
    segmentPointsRaw(cage, eid, cp);
    if (rev) {
        outCp[0] = cp[3];
        outCp[1] = cp[2];
        outCp[2] = cp[1];
        outCp[3] = cp[0];
    } else {
        outCp[0] = cp[0];
        outCp[1] = cp[1];
        outCp[2] = cp[2];
        outCp[3] = cp[3];
    }
}

} // temporary namespace close for public edge samplers

bool controlOrigin(Vec3d lo, Vec3d hi, Vec3d& offset, f64 unitsPerMm) {
    offset = {};
    const f64 magnitude = std::max({std::abs(lo.x), std::abs(lo.y), std::abs(lo.z),
                                    std::abs(hi.x), std::abs(hi.y), std::abs(hi.z)});
    const f64 span = std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z});
    // Preserve the relative accuracy of tiny parts. A wide assembly can pass
    // that test while losing a millimetre at 10 km. Shift distant clusters
    // outside the 128 m sector when this at least halves the largest coordinate.
    if (magnitude * std::numeric_limits<f32>::epsilon() <= std::max(span, unitsPerMm * 1e-3) * 1e-4 &&
        (magnitude <= 128000.0 * unitsPerMm || span >= magnitude)) return false;
    offset = lo * 0.5 + hi * 0.5;
    return true;
}

bool IncidentJobs::addEdge(u32 edge, u32 a, u32 b) {
    if (std::find(edges, edges + edgeCount, edge) != edges + edgeCount) return true;
    if (edgeCount == capacity) return false;
    edges[edgeCount++] = edge;
    for (const auto v : {a, b}) {
        if (std::find(vertices, vertices + vertexCount, v) == vertices + vertexCount)
            vertices[vertexCount++] = v;
    }
    return true;
}

bool IncidentJobs::addCell(u32 cell, u32 firstAlias, u32 firstCorner, u32 endAlias, u32 endCorner) {
    if (std::find(cells, cells + cellCount, cell) != cells + cellCount) return true;
    if (cellCount == capacity || endAlias < firstAlias || endCorner < firstCorner) return false;
    const u32 aliases = endAlias - firstAlias, corners = endCorner - firstCorner;
    const u32 size = std::max(aliases, corners);
    if (!size || size > (capacity - rangeCount) * groupSize) return false;
    cells[cellCount++] = cell;
    aliasCount += aliases;
    for (u32 j = 0; j < size; j += groupSize) {
        auto* range = ranges + 4u * rangeCount++;
        range[0] = firstAlias + j;
        range[1] = j < aliases ? std::min(groupSize, aliases - j) : 0u;
        range[2] = firstCorner + j;
        range[3] = j < corners ? std::min(groupSize, corners - j) : 0u;
    }
    return true;
}

static f64 edgeAngle(const FastPatchCageInput& cage, const FastPatchEdgeInput& e) {
    return e.hasApproxAngle && e.approxAngle != 0.0 ? e.approxAngle : cage.approxAngle;
}

static std::span<const f64> cadEdgeKnots(const FastPatchCageInput& cage, u32 eid, u32 count, std::vector<f64>& outT) {
    const auto& e = cage.edges[eid];
    return cadEdgeKnots(cage.vertices[e.a], cage.vertices[e.b], e.ha, e.hb, edgeAngle(cage, e), count, outT);
}

std::span<const f64> cadEdgeKnots(Vec3d pa, Vec3d pb, Vec3d ha, Vec3d hb, f64 rawAngle, u32 count, std::vector<f64>& scratch) {
    scratch.clear();
    std::vector<spline_sampling::AdaptiveBreak> breaks;
    if (count != 1 && !spline_sampling::isStraightCubic(pa, pb, ha, hb)) {
        const f64 angle = std::max(1.0, jsRoundPos(rawAngle != 0.0 ? rawAngle : 10.0));
        const Vec3d d = vsub(pb, pa);
        const Vec3d rel[4] = {{0.0, 0.0, 0.0}, ha, vadd(d, hb), d};
        spline_sampling::adaptiveCubicBreaks(rel, angle, breaks);
    }
    if (breaks.size() < 2) {
        static constexpr f64 endpoints[] = {0.0, 1.0};
        if (count <= 1) return endpoints;
        scratch.reserve(static_cast<size_t>(count) + 1);
        for (u32 k = 0; k < count; ++k) scratch.push_back(static_cast<f64>(k) / count);
        scratch.push_back(1.0);
        return scratch;
    }

    const size_t last = breaks.size() - 1;
    if (count == 0u || count == last) {
        scratch.reserve(breaks.size());
        for (const auto& b : breaks) scratch.push_back(b.t);
        return scratch;
    }

    scratch.reserve(static_cast<size_t>(count) + 1u);
    scratch.push_back(breaks[0].t);
    for (u32 k = 1; k < count; ++k) {
        const f64 at = static_cast<f64>(k) * static_cast<f64>(last) / static_cast<f64>(count);
        const size_t j = std::min(last - 1, static_cast<size_t>(std::floor(at)));
        const f64 frac = at - static_cast<f64>(j);
        scratch.push_back(breaks[j].t + (breaks[j + 1].t - breaks[j].t) * frac);
    }
    scratch.push_back(breaks[last].t);
    return scratch;
}

void cadEdgeSamples(const FastPatchCageInput& cage, u32 eid, u32 count, std::vector<EdgeArcSample>& out) {
    const auto& e = cage.edges[eid];
    cadEdgeSamples(cage.vertices[e.a], cage.vertices[e.b], e.ha, e.hb, edgeAngle(cage, e), count, out);
}

CadEdgeSampler::CadEdgeSampler(Vec3d a, Vec3d b, Vec3d ha, Vec3d hb)
    : cp{a, vadd(a, ha), vadd(b, hb), b} {}

EdgeArcSample CadEdgeSampler::sample(f64 t, bool planarRing) const {
    // Preserve endpoint-relative evaluation on the displayed planar Extrude rings.
    const Vec3d p = planarRing ? bezEval(cp[0], cp[1], cp[2], cp[3], t) : spline_sampling::cubicPoint(cp, t);
    return {t, t, p, spline_sampling::cubicDerivative(cp, t)};
}

static void sampleCadKnots(const CadEdgeSampler& curve, std::span<const f64> interior, std::vector<EdgeArcSample>& out) {
    out.clear();
    out.reserve(interior.size() + 2);
    out.push_back(curve.sample(0.0));
    for (f64 t : interior) out.push_back(curve.sample(t));
    out.push_back(curve.sample(1.0));
}

void cadEdgeSamples(Vec3d a, Vec3d b, Vec3d ha, Vec3d hb, f64 angle, u32 count, std::vector<EdgeArcSample>& out) {
    std::vector<f64> scratch;
    const auto knots = cadEdgeKnots(a, b, ha, hb, angle, count, scratch);
    sampleCadKnots({a, b, ha, hb}, knots.subspan(1, knots.size() - 2), out);
}

void organicEdgeSamples(const Vec3d& p0, const Vec3d& p3, const Vec3d& ha, const Vec3d& hb, u32 n, std::vector<EdgeArcSample>& out) {
    out.clear();
    const Vec3d d = vsub(p3, p0);
    const f64 ch = vlen(d);
    const bool straight = ch > 1e-12 && vlen(ha) <= 1e-6 * ch && vlen(hb) <= 1e-6 * ch;
    const Vec3d p1 = straight ? Vec3d{p0.x + d.x / 3.0, p0.y + d.y / 3.0, p0.z + d.z / 3.0} : vadd(p0, ha);
    const Vec3d p2 = straight ? Vec3d{p0.x + 2.0 * d.x / 3.0, p0.y + 2.0 * d.y / 3.0, p0.z + 2.0 * d.z / 3.0} : vadd(p3, hb);
    out.reserve(static_cast<size_t>(n) + 1u);
    if (straight || n <= 1u) {
        const f64 denom = static_cast<f64>(std::max(1u, n));
        for (u32 i = 0; i <= n; ++i) {
            const f64 s = static_cast<f64>(i) / denom;
            out.push_back({s, s, bezEval(p0, p1, p2, p3, s), bezDeriv(p0, p1, p2, p3, s)});
        }
        return;
    }

    f64 density[kFastRmfSteps]{};
    spline_sampling::computeOrganicEdgeDensity(d.x, d.y, d.z, ha.x, ha.y, ha.z, hb.x, hb.y, hb.z, density);
    f64 cum[kFastRmfSteps + 1]{};
    cum[0] = 0.0;
    for (u32 i = 0; i < kFastRmfSteps; ++i) cum[i + 1] = density[i];

    const f64 denom = static_cast<f64>(n);
    for (u32 i = 0; i <= n; ++i) {
        const f64 s = static_cast<f64>(i) / denom;
        f64 tBez = 0.0;
        if (i == 0u) {
            tBez = 0.0;
        } else if (i == n) {
            tBez = 1.0;
        } else {
            u32 lo = 0u;
            u32 hi = kFastRmfSteps;
            for (u32 step = 0; step < 4u; ++step) {
                const u32 mid = (lo + hi) >> 1u;
                if (cum[mid] <= s) lo = mid;
                else hi = mid;
            }
            const f64 k0 = cum[lo];
            const f64 k1 = cum[hi];
            const f64 frac = k1 > k0 + 1e-12 ? (s - k0) / (k1 - k0) : 0.0;
            tBez = (static_cast<f64>(lo) + frac) / static_cast<f64>(kFastRmfSteps);
        }
        out.push_back({s, tBez, bezEval(p0, p1, p2, p3, tBez), bezDeriv(p0, p1, p2, p3, tBez)});
    }
}

namespace {

bool cellIsPlanar(const FastPatchCageInput& cage, const FastPatchCellInput& fill) {
    std::vector<Vec3d> pts;
    for (const auto& loop : fill.loops) {
        for (const auto& r : loop) {
            if (r.edge >= cage.edges.size()) continue;
            const auto& e = cage.edges[r.edge];
            const Vec3d& a = cage.vertices[e.a];
            const Vec3d& b = cage.vertices[e.b];
            pts.push_back(a);
            pts.push_back(vadd(a, e.ha));
            pts.push_back(vadd(b, e.hb));
            pts.push_back(b);
        }
    }
    if (pts.size() < 3) return true;
    const Vec3d& o = pts[0];
    f64 bestD2 = 0.0;
    Vec3d far = pts[1];
    for (size_t i = 1; i < pts.size(); ++i) {
        const f64 dx = pts[i].x - o.x;
        const f64 dy = pts[i].y - o.y;
        const f64 dz = pts[i].z - o.z;
        const f64 d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > bestD2) {
            bestD2 = d2;
            far = pts[i];
        }
    }
    const f64 scale = std::sqrt(bestD2);
    if (scale <= 1e-12) return true;
    const Vec3d u = vsub(far, o);
    f64 nx = 0.0, ny = 0.0, nz = 0.0, bestN2 = 0.0;
    for (size_t i = 1; i < pts.size(); ++i) {
        const f64 vx = pts[i].x - o.x;
        const f64 vy = pts[i].y - o.y;
        const f64 vz = pts[i].z - o.z;
        const f64 cx = u.y * vz - u.z * vy;
        const f64 cy = u.z * vx - u.x * vz;
        const f64 cz = u.x * vy - u.y * vx;
        const f64 n2 = cx * cx + cy * cy + cz * cz;
        if (n2 > bestN2) {
            bestN2 = n2;
            nx = cx;
            ny = cy;
            nz = cz;
        }
    }
    if (bestN2 <= 1e-24) return true;
    const f64 invN = 1.0 / std::sqrt(bestN2);
    nx *= invN;
    ny *= invN;
    nz *= invN;
    const f64 tol = std::max(1e-5, scale * 1e-4);
    for (size_t i = 1; i < pts.size(); ++i) {
        const f64 d = std::abs((pts[i].x - o.x) * nx + (pts[i].y - o.y) * ny + (pts[i].z - o.z) * nz);
        if (d > tol) return false;
    }
    return true;
}

struct CollapsedGroup {
    std::vector<FastPatchLoopRef> refs;
    std::array<Vec3d, 4> cp{};
    u32 startVert = 0u;
    u32 endVert = 0u;
};

std::vector<CollapsedGroup> collapseCollinearSides(const FastPatchCageInput& cage, const std::vector<FastPatchLoopRef>& loop) {
    std::vector<CollapsedGroup> groups;
    groups.reserve(loop.size());
    for (const auto& r : loop) {
        const auto& e = cage.edges[r.edge];
        Vec3d cp[4];
        edgeControlPoints(cage, r.edge, r.reversed, cp);
        groups.push_back({
            {r},
            {cp[0], cp[1], cp[2], cp[3]},
            r.reversed ? e.b : e.a,
            r.reversed ? e.a : e.b,
        });
    }
    auto collinear = [](const CollapsedGroup& gA, const CollapsedGroup& gB) {
        const Vec3d& p0 = gA.cp[0];
        const Vec3d& p3 = gB.cp[3];
        const f64 sx = p3.x - p0.x;
        const f64 sy = p3.y - p0.y;
        const f64 sz = p3.z - p0.z;
        const f64 s2 = sx * sx + sy * sy + sz * sz;
        if (s2 <= 1e-18) return false;
        const Vec3d dA = vsub(gA.cp[3], p0);
        const Vec3d dB = vsub(p3, gB.cp[0]);
        if (vdot(dA, dB) <= 0.0) return false;
        const f64 lim = 1e-9 * s2 * s2;
        for (const Vec3d& pt : gA.cp) {
            const f64 dx = pt.x - p0.x, dy = pt.y - p0.y, dz = pt.z - p0.z;
            const f64 cx = dy * sz - dz * sy, cy = dz * sx - dx * sz, cz = dx * sy - dy * sx;
            if (cx * cx + cy * cy + cz * cz > lim) return false;
        }
        for (const Vec3d& pt : gB.cp) {
            const f64 dx = pt.x - p0.x, dy = pt.y - p0.y, dz = pt.z - p0.z;
            const f64 cx = dy * sz - dz * sy, cy = dz * sx - dx * sz, cz = dx * sy - dy * sx;
            if (cx * cx + cy * cy + cz * cz > lim) return false;
        }
        return true;
    };
    bool changed = true;
    while (changed && groups.size() > 2) {
        changed = false;
        for (size_t i = 0; i < groups.size(); ++i) {
            const size_t j = (i + 1) % groups.size();
            if (!collinear(groups[i], groups[j])) continue;
            CollapsedGroup merged;
            merged.refs = groups[i].refs;
            merged.refs.insert(merged.refs.end(), groups[j].refs.begin(), groups[j].refs.end());
            const Vec3d& p0 = groups[i].cp[0];
            const Vec3d& p3 = groups[j].cp[3];
            const f64 dx = p3.x - p0.x, dy = p3.y - p0.y, dz = p3.z - p0.z;
            merged.cp = {
                p0,
                {p0.x + dx / 3.0, p0.y + dy / 3.0, p0.z + dz / 3.0},
                {p0.x + 2.0 * dx / 3.0, p0.y + 2.0 * dy / 3.0, p0.z + 2.0 * dz / 3.0},
                p3,
            };
            merged.startVert = groups[i].startVert;
            merged.endVert = groups[j].endVert;
            if (j == 0) {
                groups.pop_back();
                groups[0] = std::move(merged);
            } else {
                groups[i] = std::move(merged);
                groups.erase(groups.begin() + static_cast<ptrdiff_t>(i + 1));
            }
            changed = true;
            break;
        }
    }
    return groups;
}

bool useFlatCap(const FastPatchCageInput& cage,
                const FastPatchCellInput& fill,
                u32 subdiv,
                bool hasPatchUv,
                const u32* edgeSubdivs,
                size_t edgeCount) {
    if (fill.loops.empty()) return true;
    const auto& loop = fill.loops[0];
    const size_t sides = loop.size();
    if (fill.loops.size() > 1) return true;
    if (fill.grid != FastPatchGridKind::None && !fill.planar) return false;
    if (!cellIsPlanar(cage, fill)) return false;
    if (sides > 5) return true;
    if (subdiv > 0u || hasPatchUv) return false;
    if (sides == 5 || sides == 2) return true;
    if (sides == 3 && edgeSubdivs) {
        size_t gt1 = 0;
        for (const auto& r : loop) {
            if (r.edge < edgeCount && edgeSubdivs[r.edge] > 1u) ++gt1;
        }
        if (gt1 >= 2) return true;
    }
    if (sides == 4 && edgeSubdivs) {
        const u32 n0 = (loop[0].edge < edgeCount && edgeSubdivs[loop[0].edge] > 0u) ? edgeSubdivs[loop[0].edge] : 1u;
        const u32 n1 = (loop[1].edge < edgeCount && edgeSubdivs[loop[1].edge] > 0u) ? edgeSubdivs[loop[1].edge] : 1u;
        const u32 n2 = (loop[2].edge < edgeCount && edgeSubdivs[loop[2].edge] > 0u) ? edgeSubdivs[loop[2].edge] : 1u;
        const u32 n3 = (loop[3].edge < edgeCount && edgeSubdivs[loop[3].edge] > 0u) ? edgeSubdivs[loop[3].edge] : 1u;
        if ((std::max(n0, n2) > 1u && std::max(n1, n3) > 1u) ||
            std::max(n0, n2) > 2u * std::min(n0, n2) ||
            std::max(n1, n3) > 2u * std::min(n1, n3)) {
            return true;
        }
    }
    std::vector<Vec3d> pts, tIn, tOut, corners;
    pts.reserve(sides * 2);
    tIn.reserve(sides);
    tOut.reserve(sides);
    corners.reserve(sides);
    for (size_t k = 0; k < sides; ++k) {
        const auto& r = loop[k];
        const auto& e = cage.edges[r.edge];
        const Vec3d& pa = cage.vertices[e.a];
        const Vec3d& pb = cage.vertices[e.b];
        const Vec3d& p0 = r.reversed ? pb : pa;
        const Vec3d& p3 = r.reversed ? pa : pb;
        const Vec3d& h0 = r.reversed ? e.hb : e.ha;
        const Vec3d& h1 = r.reversed ? e.ha : e.hb;
        const Vec3d p1 = vadd(p0, h0);
        const Vec3d p2 = vadd(p3, h1);
        corners.push_back(p0);
        pts.push_back(p0);
        pts.push_back(bezEval(p0, p1, p2, p3, 0.5));
        tOut.push_back(bezTangent(p0, p1, p2, p3, 0.0));
        tIn.push_back(bezTangent(p0, p1, p2, p3, 1.0));
    }
    f64 nx = 0.0, ny = 0.0, nz = 0.0;
    for (size_t i = 0; i < pts.size(); ++i) {
        const Vec3d& a = pts[i];
        const Vec3d& b = pts[(i + 1) % pts.size()];
        nx += (a.y - b.y) * (a.z + b.z);
        ny += (a.z - b.z) * (a.x + b.x);
        nz += (a.x - b.x) * (a.y + b.y);
    }
    const f64 nL = vhypot(nx, ny, nz);
    if (nL <= 1e-12) return true;
    nx /= nL;
    ny /= nL;
    nz /= nL;
    for (size_t k = 0; k < sides; ++k) {
        const Vec3d& tp = tIn[(k + sides - 1) % sides];
        const Vec3d& tn = tOut[k];
        if (vdot(tp, tn) > 0.92) return true;
        const f64 cx = tp.y * tn.z - tp.z * tn.y;
        const f64 cy = tp.z * tn.x - tp.x * tn.z;
        const f64 cz = tp.x * tn.y - tp.y * tn.x;
        if (cx * nx + cy * ny + cz * nz < -1e-3) return true;
        if (sides >= 3) {
            const Vec3d& pm = corners[(k + sides - 1) % sides];
            const Vec3d& pc = corners[k];
            const Vec3d& pp = corners[(k + 1) % sides];
            const Vec3d u = vsub(pc, pm);
            const Vec3d v = vsub(pp, pc);
            f64 ul = vlen(u);
            f64 vl = vlen(v);
            if (ul == 0.0) ul = 1.0;
            if (vl == 0.0) vl = 1.0;
            const f64 denom = ul * vl;
            const f64 qx = (u.y * v.z - u.z * v.y) / denom;
            const f64 qy = (u.z * v.x - u.x * v.z) / denom;
            const f64 qz = (u.x * v.y - u.y * v.x) / denom;
            if (qx * nx + qy * ny + qz * nz < -1e-3) return true;
        }
    }
    return false;
}

u32 quadTwistMin(const FastPatchCageInput& cage, const std::vector<FastPatchLoopRef>& loop, u32 subdiv) {
    if (subdiv > 0u) return 1u;
    std::array<Vec3d, 4> P{};
    for (size_t k = 0; k < 4; ++k) {
        const auto& e = cage.edges[loop[k].edge];
        P[k] = cage.vertices[loop[k].reversed ? e.b : e.a];
    }
    std::array<Vec3d, 4> norms;
    size_t normCount = 0;
    for (size_t k = 0; k < 4; ++k) {
        const Vec3d& c = P[k];
        const Vec3d& a = P[(k + 1) % 4];
        const Vec3d& b = P[(k + 3) % 4];
        const f64 ux = a.x - c.x, uy = a.y - c.y, uz = a.z - c.z;
        const f64 vx = b.x - c.x, vy = b.y - c.y, vz = b.z - c.z;
        const f64 nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
        const f64 l = vhypot(nx, ny, nz);
        if (l > 0.0 && std::isfinite(l)) norms[normCount++] = {nx / l, ny / l, nz / l};
    }
    constexpr f64 kRadToDeg = 180.0 / 3.14159265358979323846;
    f64 maxAng = 0.0;
    for (size_t i = 0; i < normCount; ++i) {
        for (size_t j = i + 1; j < normCount; ++j) {
            const f64 dp = std::max(-1.0, std::min(1.0, vdot(norms[i], norms[j])));
            const f64 ang = std::acos(dp) * kRadToDeg;
            if (ang > maxAng) maxAng = ang;
        }
    }
    if (maxAng <= 1.0) return 1u;
    const f64 rawAng = cage.approxAngle != 0.0 ? cage.approxAngle : 10.0;
    const f64 angDeg = std::max(1.0, rawAng);
    return std::max(2u, static_cast<u32>(std::ceil(maxAng / angDeg)));
}

bool closedOrient(const FastPatchCageInput& cage, std::vector<u8>& outFlips) {
    const size_t cellCount = cage.fills.size();
    outFlips.assign(cellCount, 0u);
    std::vector<u8> visited(cellCount, 0u);
    std::unordered_map<u32, std::vector<std::pair<u32, u8>>> inc;
    for (size_t ci = 0; ci < cellCount; ++ci) {
        for (const auto& loop : cage.fills[ci].loops) {
            for (const auto& r : loop) {
                inc[r.edge].push_back({static_cast<u32>(ci), r.reversed ? u8{1} : u8{0}});
            }
        }
    }
    std::vector<std::vector<std::pair<u32, u8>>> adj(cellCount);
    for (const auto& [edge, list] : inc) {
        if (list.size() == 2) {
            const auto [a, ra] = list[0];
            const auto [b, rb] = list[1];
            if (a != b) {
                const u8 sameDir = (ra == rb) ? u8{1} : u8{0};
                adj[a].push_back({b, sameDir});
                adj[b].push_back({a, sameDir});
            }
        }
    }
    struct Comp {
        std::vector<u32> cells;
        bool closed = true;
    };
    std::vector<Comp> comps;
    for (size_t seed = 0; seed < cellCount; ++seed) {
        if (visited[seed]) continue;
        Comp comp;
        comp.cells.push_back(static_cast<u32>(seed));
        visited[seed] = 1u;
        for (size_t h = 0; h < comp.cells.size(); ++h) {
            const u32 cur = comp.cells[h];
            for (const auto [nb, xr] : adj[cur]) {
                if (!visited[nb]) {
                    visited[nb] = 1u;
                    outFlips[nb] = static_cast<u8>(outFlips[cur] ^ xr);
                    comp.cells.push_back(nb);
                }
            }
        }
        bool isClosed = true;
        for (u32 ci : comp.cells) {
            for (const auto& loop : cage.fills[ci].loops) {
                for (const auto& r : loop) {
                    auto it = inc.find(r.edge);
                    if (it == inc.end() || it->second.size() != 2) {
                        isClosed = false;
                        break;
                    }
                }
                if (!isClosed) break;
            }
            if (!isClosed) break;
        }
        comp.closed = isClosed;
        comps.push_back(std::move(comp));
    }
    bool allClosed = !comps.empty();
    for (const auto& c : comps) {
        if (!c.closed) {
            allClosed = false;
            break;
        }
    }
    const Vec3d origin = cage.vertices.empty() ? Vec3d{0.0, 0.0, 0.0} : cage.vertices[0];
    auto loopAreaVec = [&](const std::vector<FastPatchLoopRef>& loop, const Vec3d& ref) -> Vec3d {
        std::vector<Vec3d> pts;
        pts.reserve(loop.size() * 4);
        for (const auto& r : loop) {
            Vec3d c[4];
            edgeControlPoints(cage, r.edge, r.reversed, c);
            pts.push_back(c[0]);
            pts.push_back(spline_sampling::cubicPoint(c, 0.25));
            pts.push_back(spline_sampling::cubicPoint(c, 0.5));
            pts.push_back(spline_sampling::cubicPoint(c, 0.75));
        }
        f64 ax = 0.0, ay = 0.0, az = 0.0;
        const size_t m = pts.size();
        for (size_t i = 0; i < m; ++i) {
            const Vec3d p = vsub(pts[i], ref);
            const Vec3d q = vsub(pts[(i + 1) % m], ref);
            ax += p.y * q.z - p.z * q.y;
            ay += p.z * q.x - p.x * q.z;
            az += p.x * q.y - p.y * q.x;
        }
        return {ax * 0.5, ay * 0.5, az * 0.5};
    };
    auto cellVol = [&](u32 ci) -> f64 {
        const auto& fill = cage.fills[ci];
        if (fill.loops.size() > 1) {
            const auto& l0 = fill.loops[0];
            const auto& e0 = cage.edges[l0[0].edge];
            const Vec3d& ref = cage.vertices[l0[0].reversed ? e0.b : e0.a];
            const Vec3d a0 = loopAreaVec(l0, ref);
            f64 nx = a0.x, ny = a0.y, nz = a0.z;
            for (size_t h = 1; h < fill.loops.size(); ++h) {
                const Vec3d ah = loopAreaVec(fill.loops[h], ref);
                const f64 sgn = vdot(ah, a0) > 0.0 ? -1.0 : 1.0;
                nx += sgn * ah.x;
                ny += sgn * ah.y;
                nz += sgn * ah.z;
            }
            const Vec3d r = vsub(ref, origin);
            return (r.x * nx + r.y * ny + r.z * nz) / 3.0;
        }
        const auto& loop = fill.loops[0];
        std::vector<Vec3d> pts;
        pts.reserve(loop.size() * 4);
        for (const auto& r : loop) {
            Vec3d c[4];
            edgeControlPoints(cage, r.edge, r.reversed, c);
            pts.push_back(c[0]);
            pts.push_back(spline_sampling::cubicPoint(c, 0.25));
            pts.push_back(spline_sampling::cubicPoint(c, 0.5));
            pts.push_back(spline_sampling::cubicPoint(c, 0.75));
        }
        const size_t m = pts.size();
        if (m < 3) return 0.0;
        f64 cx = 0.0, cy = 0.0, cz = 0.0;
        for (const auto& p : pts) {
            cx += p.x;
            cy += p.y;
            cz += p.z;
        }
        const f64 invM = 1.0 / static_cast<f64>(m);
        const Vec3d o{cx * invM - origin.x, cy * invM - origin.y, cz * invM - origin.z};
        f64 vol = 0.0;
        for (size_t i = 0; i < m; ++i) {
            const Vec3d a = vsub(pts[i], origin);
            const Vec3d b = vsub(pts[(i + 1) % m], origin);
            vol += (o.x * (a.y * b.z - a.z * b.y) + o.y * (a.z * b.x - a.x * b.z) + o.z * (a.x * b.y - a.y * b.x)) / 6.0;
        }
        return vol;
    };
    for (const auto& comp : comps) {
        if (!comp.closed) continue;
        f64 vol = 0.0;
        for (u32 ci : comp.cells) {
            vol += (outFlips[ci] ? -1.0 : 1.0) * cellVol(ci);
        }
        if (vol < 0.0) {
            for (u32 ci : comp.cells) outFlips[ci] ^= 1u;
        }
    }
    return allClosed;
}

Vec2d pentMVC(f64 x, f64 y, const std::vector<Vec2d>& corners) {
    for (size_t k = 0; k < 5; ++k) {
        const f64 r = std::hypot(kPentVx[k] - x, kPentVy[k] - y);
        if (r < 1e-7) return corners[k];
    }
    f64 w[5]{};
    f64 sum = 0.0;
    for (size_t k = 0; k < 5; ++k) {
        const size_t prev = (k + 4) % 5;
        const size_t next = (k + 1) % 5;
        const f64 vx = kPentVx[k] - x, vy = kPentVy[k] - y, r = std::hypot(vx, vy);
        const f64 px = kPentVx[prev] - x, py = kPentVy[prev] - y, rp = std::hypot(px, py);
        const f64 nx = kPentVx[next] - x, ny = kPentVy[next] - y, rn = std::hypot(nx, ny);
        const f64 c1 = std::max(-1.0, std::min(1.0, (px * vx + py * vy) / (rp * r)));
        const f64 c2 = std::max(-1.0, std::min(1.0, (vx * nx + vy * ny) / (r * rn)));
        const f64 t1 = std::tan(0.5 * std::acos(c1));
        const f64 t2 = std::tan(0.5 * std::acos(c2));
        w[k] = (t1 + t2) / r;
        sum += w[k];
    }
    const f64 denom = sum != 0.0 ? sum : 1.0;
    f64 u = 0.0, v = 0.0;
    for (size_t k = 0; k < 5; ++k) {
        const f64 wk = w[k] / denom;
        u += wk * corners[k].x;
        v += wk * corners[k].y;
    }
    return {u, v};
}

// =============================================================================
// Verbatim vector-backed Earcut port matching index.html L4916-L5206
// =============================================================================

struct EarcutNode {
    u32 i = 0u;
    f64 x = 0.0;
    f64 y = 0.0;
    i32 prev = -1;
    i32 next = -1;
    i32 z = 0;
    i32 prevZ = -1;
    i32 nextZ = -1;
    bool steiner = false;
};

class EarcutSolver {
public:
    std::vector<u32> triangulate(const std::vector<f64>& coords, const std::vector<u32>& holeIndices) {
        nodes_.clear();
        std::vector<u32> triangles;
        const bool hasHoles = !holeIndices.empty();
        const size_t outerLen = hasHoles ? static_cast<size_t>(holeIndices[0]) * 2u : coords.size();
        i32 outerNode = linkedList(coords, 0u, outerLen, true);
        if (outerNode < 0 || nodes_[outerNode].next == nodes_[outerNode].prev) return triangles;

        f64 minX = 0.0, minY = 0.0, maxX = 0.0, maxY = 0.0, invSize = 0.0;
        if (hasHoles) {
            outerNode = eliminateHoles(coords, holeIndices, outerNode);
        }
        if (coords.size() > 160u) {
            minX = maxX = coords[0];
            minY = maxY = coords[1];
            for (size_t e = 2u; e < outerLen; e += 2u) {
                const f64 gx = coords[e];
                const f64 gy = coords[e + 1u];
                if (gx < minX) minX = gx;
                if (gy < minY) minY = gy;
                if (gx > maxX) maxX = gx;
                if (gy > maxY) maxY = gy;
            }
            const f64 span = std::max(maxX - minX, maxY - minY);
            invSize = span != 0.0 ? 32767.0 / span : 0.0;
        }
        earcutLinked(outerNode, triangles, minX, minY, invSize, 0);
        return triangles;
    }

private:
    std::vector<EarcutNode> nodes_;

    i32 insertNode(u32 i, f64 x, f64 y, i32 last) {
        const i32 id = static_cast<i32>(nodes_.size());
        EarcutNode n;
        n.i = i;
        n.x = x;
        n.y = y;
        if (last < 0) {
            n.prev = id;
            n.next = id;
            nodes_.push_back(n);
        } else {
            const i32 nxt = nodes_[last].next;
            n.next = nxt;
            n.prev = last;
            nodes_.push_back(n);
            nodes_[nxt].prev = id;
            nodes_[last].next = id;
        }
        return id;
    }

    void removeNode(i32 p) {
        const i32 prev = nodes_[p].prev;
        const i32 next = nodes_[p].next;
        nodes_[prev].next = next;
        nodes_[next].prev = prev;
        if (nodes_[p].prevZ >= 0) nodes_[nodes_[p].prevZ].nextZ = nodes_[p].nextZ;
        if (nodes_[p].nextZ >= 0) nodes_[nodes_[p].nextZ].prevZ = nodes_[p].prevZ;
    }

    f64 signedArea(const std::vector<f64>& data, size_t start, size_t end) const {
        f64 sum = 0.0;
        for (size_t i = start, j = end - 2u; i < end; i += 2u) {
            sum += (data[j] - data[i]) * (data[i + 1u] + data[j + 1u]);
            j = i;
        }
        return sum;
    }

    f64 area(i32 p, i32 q, i32 r) const {
        const auto& np = nodes_[p];
        const auto& nq = nodes_[q];
        const auto& nr = nodes_[r];
        const f64 a = (nq.y - np.y) * (nr.x - nq.x);
        const f64 b = (nq.x - np.x) * (nr.y - nq.y);
        const f64 o = a - b;
        return std::abs(o) <= 32.0 * std::numeric_limits<f64>::epsilon() * (std::abs(a) + std::abs(b)) ? 0.0 : o;
    }

    bool equals(i32 p1, i32 p2) const {
        return nodes_[p1].x == nodes_[p2].x && nodes_[p1].y == nodes_[p2].y;
    }

    static i32 signVal(f64 num) {
        return num > 0.0 ? 1 : (num < 0.0 ? -1 : 0);
    }

    bool onSegment(i32 p, i32 q, i32 r) const {
        return nodes_[q].x <= std::max(nodes_[p].x, nodes_[r].x) &&
               nodes_[q].x >= std::min(nodes_[p].x, nodes_[r].x) &&
               nodes_[q].y <= std::max(nodes_[p].y, nodes_[r].y) &&
               nodes_[q].y >= std::min(nodes_[p].y, nodes_[r].y);
    }

    bool intersects(i32 p1, i32 q1, i32 p2, i32 q2) const {
        const i32 o1 = signVal(area(p1, q1, p2));
        const i32 o2 = signVal(area(p1, q1, q2));
        const i32 o3 = signVal(area(p2, q2, p1));
        const i32 o4 = signVal(area(p2, q2, q1));
        return (o1 != o2 && o3 != o4) ||
               (o1 == 0 && onSegment(p1, p2, q1)) ||
               (o2 == 0 && onSegment(p1, q2, q1)) ||
               (o3 == 0 && onSegment(p2, p1, q2)) ||
               (o4 == 0 && onSegment(p2, q1, q2));
    }

    static bool pointInTriangle(f64 ax, f64 ay, f64 bx, f64 by, f64 cx, f64 cy, f64 px, f64 py) {
        return (cx - px) * (ay - py) >= (ax - px) * (cy - py) &&
               (ax - px) * (by - py) >= (bx - px) * (ay - py) &&
               (bx - px) * (cy - py) >= (cx - px) * (by - py);
    }

    bool locallyInside(i32 a, i32 b) const {
        const i32 ap = nodes_[a].prev;
        const i32 an = nodes_[a].next;
        return area(ap, a, an) < 0.0
                   ? area(a, b, an) >= 0.0 && area(a, ap, b) >= 0.0
                   : area(a, b, ap) < 0.0 || area(a, an, b) < 0.0;
    }

    bool middleInside(i32 a, i32 b) const {
        i32 p = a;
        bool inside = false;
        const f64 px = (nodes_[a].x + nodes_[b].x) * 0.5;
        const f64 py = (nodes_[a].y + nodes_[b].y) * 0.5;
        do {
            const i32 pn = nodes_[p].next;
            if (((nodes_[p].y > py) != (nodes_[pn].y > py)) &&
                nodes_[pn].y != nodes_[p].y &&
                px < (nodes_[pn].x - nodes_[p].x) * (py - nodes_[p].y) / (nodes_[pn].y - nodes_[p].y) + nodes_[p].x) {
                inside = !inside;
            }
            p = pn;
        } while (p != a);
        return inside;
    }

    bool intersectsPolygon(i32 a, i32 b) const {
        i32 p = a;
        do {
            const i32 pn = nodes_[p].next;
            if (nodes_[p].i != nodes_[a].i && nodes_[pn].i != nodes_[a].i &&
                nodes_[p].i != nodes_[b].i && nodes_[pn].i != nodes_[b].i &&
                intersects(p, pn, a, b)) {
                return true;
            }
            p = pn;
        } while (p != a);
        return false;
    }

    bool isValidDiagonal(i32 a, i32 b) const {
        return nodes_[nodes_[a].next].i != nodes_[b].i &&
               nodes_[nodes_[a].prev].i != nodes_[b].i &&
               !intersectsPolygon(a, b) &&
               ((locallyInside(a, b) && locallyInside(b, a) && middleInside(a, b) &&
                 (area(nodes_[a].prev, a, nodes_[b].prev) != 0.0 || area(a, nodes_[b].prev, b) != 0.0)) ||
                (equals(a, b) && area(nodes_[a].prev, a, nodes_[a].next) > 0.0 &&
                 area(nodes_[b].prev, b, nodes_[b].next) > 0.0));
    }

    bool sectorContainsSector(i32 m, i32 p) const {
        return area(nodes_[m].prev, m, nodes_[p].prev) < 0.0 &&
               area(nodes_[p].next, m, nodes_[m].next) < 0.0;
    }

    static i32 jsToInt32(f64 v) {
        if (!std::isfinite(v) || v == 0.0) return 0;
        const f64 t = std::trunc(v);
        const f64 m = std::fmod(t, 4294967296.0);
        const u32 u = m < 0.0 ? static_cast<u32>(m + 4294967296.0) : static_cast<u32>(m);
        return static_cast<i32>(u);
    }

    static i32 zOrder(f64 x, f64 y, f64 minX, f64 minY, f64 invSize) {
        u32 xi = static_cast<u32>(jsToInt32((x - minX) * invSize));
        u32 yi = static_cast<u32>(jsToInt32((y - minY) * invSize));
        xi = (xi | (xi << 8)) & 0x00FF00FFu;
        xi = (xi | (xi << 4)) & 0x0F0F0F0Fu;
        xi = (xi | (xi << 2)) & 0x33333333u;
        xi = (xi | (xi << 1)) & 0x55555555u;
        yi = (yi | (yi << 8)) & 0x00FF00FFu;
        yi = (yi | (yi << 4)) & 0x0F0F0F0Fu;
        yi = (yi | (yi << 2)) & 0x33333333u;
        yi = (yi | (yi << 1)) & 0x55555555u;
        return static_cast<i32>(xi | (yi << 1));
    }

    i32 linkedList(const std::vector<f64>& data, size_t start, size_t end, bool clockwise) {
        i32 last = -1;
        if (clockwise == (signedArea(data, start, end) > 0.0)) {
            for (size_t i = start; i < end; i += 2u) {
                last = insertNode(static_cast<u32>(i), data[i], data[i + 1u], last);
            }
        } else {
            for (ptrdiff_t i = static_cast<ptrdiff_t>(end) - 2; i >= static_cast<ptrdiff_t>(start); i -= 2) {
                const size_t ui = static_cast<size_t>(i);
                last = insertNode(static_cast<u32>(ui), data[ui], data[ui + 1u], last);
            }
        }
        if (last >= 0 && equals(last, nodes_[last].next)) {
            removeNode(last);
            last = nodes_[last].next;
        }
        return last;
    }

    i32 filterPoints(i32 start, i32 end = -1) {
        if (start < 0) return start;
        if (end < 0) end = start;
        i32 p = start;
        bool again = false;
        do {
            again = false;
            if (!nodes_[p].steiner && (equals(p, nodes_[p].next) || area(nodes_[p].prev, p, nodes_[p].next) == 0.0)) {
                removeNode(p);
                p = end = nodes_[p].prev;
                if (p == nodes_[p].next) break;
                again = true;
            } else {
                p = nodes_[p].next;
            }
        } while (again || p != end);
        return end;
    }

    i32 splitPolygon(i32 a, i32 b) {
        const i32 a2 = static_cast<i32>(nodes_.size());
        EarcutNode na;
        na.i = nodes_[a].i;
        na.x = nodes_[a].x;
        na.y = nodes_[a].y;
        nodes_.push_back(na);

        const i32 b2 = static_cast<i32>(nodes_.size());
        EarcutNode nb;
        nb.i = nodes_[b].i;
        nb.x = nodes_[b].x;
        nb.y = nodes_[b].y;
        nodes_.push_back(nb);

        const i32 an = nodes_[a].next;
        const i32 bp = nodes_[b].prev;
        nodes_[a].next = b;
        nodes_[b].prev = a;
        nodes_[a2].next = an;
        nodes_[an].prev = a2;
        nodes_[b2].next = a2;
        nodes_[a2].prev = b2;
        nodes_[bp].next = b2;
        nodes_[b2].prev = bp;
        return b2;
    }

    void indexCurve(i32 start, f64 minX, f64 minY, f64 invSize) {
        i32 p = start;
        do {
            if (nodes_[p].z == 0) nodes_[p].z = zOrder(nodes_[p].x, nodes_[p].y, minX, minY, invSize);
            nodes_[p].prevZ = nodes_[p].prev;
            nodes_[p].nextZ = nodes_[p].next;
            p = nodes_[p].next;
        } while (p != start);
        nodes_[nodes_[p].prevZ].nextZ = -1;
        nodes_[p].prevZ = -1;
        sortLinked(p);
    }

    i32 sortLinked(i32 list) {
        i32 inSize = 1;
        i32 numMerges = 0;
        do {
            i32 p = list;
            list = -1;
            i32 tail = -1;
            numMerges = 0;
            while (p >= 0) {
                ++numMerges;
                i32 q = p;
                i32 pSize = 0;
                for (i32 i = 0; i < inSize; ++i) {
                    ++pSize;
                    q = nodes_[q].nextZ;
                    if (q < 0) break;
                }
                i32 qSize = inSize;
                while (pSize > 0 || (qSize > 0 && q >= 0)) {
                    i32 e = -1;
                    if (pSize != 0 && (qSize == 0 || q < 0 || nodes_[p].z <= nodes_[q].z)) {
                        e = p;
                        p = nodes_[p].nextZ;
                        --pSize;
                    } else {
                        e = q;
                        q = nodes_[q].nextZ;
                        --qSize;
                    }
                    if (tail >= 0) nodes_[tail].nextZ = e;
                    else list = e;
                    nodes_[e].prevZ = tail;
                    tail = e;
                }
                p = q;
            }
            if (tail >= 0) nodes_[tail].nextZ = -1;
            inSize *= 2;
        } while (numMerges > 1);
        return list;
    }

    bool isEar(i32 ear) const {
        const i32 a = nodes_[ear].prev;
        const i32 b = ear;
        const i32 c = nodes_[ear].next;
        if (area(a, b, c) >= 0.0) return false;
        const f64 ax = nodes_[a].x, bx = nodes_[b].x, cx = nodes_[c].x;
        const f64 ay = nodes_[a].y, by = nodes_[b].y, cy = nodes_[c].y;
        const f64 x0 = std::min({ax, bx, cx});
        const f64 y0 = std::min({ay, by, cy});
        const f64 x1 = std::max({ax, bx, cx});
        const f64 y1 = std::max({ay, by, cy});
        i32 p = nodes_[c].next;
        while (p != a) {
            const auto& np = nodes_[p];
            if (np.x >= x0 && np.x <= x1 && np.y >= y0 && np.y <= y1 &&
                pointInTriangle(ax, ay, bx, by, cx, cy, np.x, np.y) &&
                area(np.prev, p, np.next) >= 0.0) {
                return false;
            }
            p = np.next;
        }
        return true;
    }

    bool isEarHashed(i32 ear, f64 minX, f64 minY, f64 invSize) const {
        const i32 a = nodes_[ear].prev;
        const i32 b = ear;
        const i32 c = nodes_[ear].next;
        if (area(a, b, c) >= 0.0) return false;
        const f64 ax = nodes_[a].x, bx = nodes_[b].x, cx = nodes_[c].x;
        const f64 ay = nodes_[a].y, by = nodes_[b].y, cy = nodes_[c].y;
        const f64 x0 = std::min({ax, bx, cx});
        const f64 y0 = std::min({ay, by, cy});
        const f64 x1 = std::max({ax, bx, cx});
        const f64 y1 = std::max({ay, by, cy});
        const i32 minZ = zOrder(x0, y0, minX, minY, invSize);
        const i32 maxZ = zOrder(x1, y1, minX, minY, invSize);
        i32 p = nodes_[ear].prevZ;
        i32 n = nodes_[ear].nextZ;
        while (p >= 0 && nodes_[p].z >= minZ && n >= 0 && nodes_[n].z <= maxZ) {
            const auto& np = nodes_[p];
            if (np.x >= x0 && np.x <= x1 && np.y >= y0 && np.y <= y1 && p != a && p != c &&
                pointInTriangle(ax, ay, bx, by, cx, cy, np.x, np.y) &&
                area(np.prev, p, np.next) >= 0.0) {
                return false;
            }
            p = np.prevZ;
            const auto& nn = nodes_[n];
            if (nn.x >= x0 && nn.x <= x1 && nn.y >= y0 && nn.y <= y1 && n != a && n != c &&
                pointInTriangle(ax, ay, bx, by, cx, cy, nn.x, nn.y) &&
                area(nn.prev, n, nn.next) >= 0.0) {
                return false;
            }
            n = nn.nextZ;
        }
        while (p >= 0 && nodes_[p].z >= minZ) {
            const auto& np = nodes_[p];
            if (np.x >= x0 && np.x <= x1 && np.y >= y0 && np.y <= y1 && p != a && p != c &&
                pointInTriangle(ax, ay, bx, by, cx, cy, np.x, np.y) &&
                area(np.prev, p, np.next) >= 0.0) {
                return false;
            }
            p = np.prevZ;
        }
        while (n >= 0 && nodes_[n].z <= maxZ) {
            const auto& nn = nodes_[n];
            if (nn.x >= x0 && nn.x <= x1 && nn.y >= y0 && nn.y <= y1 && n != a && n != c &&
                pointInTriangle(ax, ay, bx, by, cx, cy, nn.x, nn.y) &&
                area(nn.prev, n, nn.next) >= 0.0) {
                return false;
            }
            n = nn.nextZ;
        }
        return true;
    }

    i32 cureLocalIntersections(i32 start, std::vector<u32>& triangles) {
        i32 p = start;
        do {
            const i32 a = nodes_[p].prev;
            const i32 b = nodes_[nodes_[p].next].next;
            if (!equals(a, b) && intersects(a, p, nodes_[p].next, b) && locallyInside(a, b) && locallyInside(b, a)) {
                triangles.push_back(nodes_[a].i / 2u);
                triangles.push_back(nodes_[p].i / 2u);
                triangles.push_back(nodes_[b].i / 2u);
                removeNode(p);
                removeNode(nodes_[p].next);
                p = start = b;
            }
            p = nodes_[p].next;
        } while (p != start);
        return filterPoints(p);
    }

    void splitEarcut(i32 start, std::vector<u32>& triangles, f64 minX, f64 minY, f64 invSize) {
        i32 a = start;
        do {
            i32 b = nodes_[nodes_[a].next].next;
            while (b != nodes_[a].prev) {
                if (nodes_[a].i != nodes_[b].i && isValidDiagonal(a, b)) {
                    i32 c = splitPolygon(a, b);
                    a = filterPoints(a, nodes_[a].next);
                    c = filterPoints(c, nodes_[c].next);
                    earcutLinked(a, triangles, minX, minY, invSize, 0);
                    earcutLinked(c, triangles, minX, minY, invSize, 0);
                    return;
                }
                b = nodes_[b].next;
            }
            a = nodes_[a].next;
        } while (a != start);
    }

    void earcutLinked(i32 ear, std::vector<u32>& triangles, f64 minX, f64 minY, f64 invSize, i32 pass) {
        if (ear < 0) return;
        if (pass == 0 && invSize != 0.0) {
            indexCurve(ear, minX, minY, invSize);
        }
        i32 stop = ear;
        while (nodes_[ear].prev != nodes_[ear].next) {
            const i32 prev = nodes_[ear].prev;
            const i32 next = nodes_[ear].next;
            if (invSize != 0.0 ? isEarHashed(ear, minX, minY, invSize) : isEar(ear)) {
                triangles.push_back(nodes_[prev].i / 2u);
                triangles.push_back(nodes_[ear].i / 2u);
                triangles.push_back(nodes_[next].i / 2u);
                removeNode(ear);
                ear = nodes_[next].next;
                stop = nodes_[next].next;
            } else if ((ear = next) == stop) {
                if (pass == 0) {
                    earcutLinked(filterPoints(ear), triangles, minX, minY, invSize, 1);
                } else if (pass == 1) {
                    ear = cureLocalIntersections(filterPoints(ear), triangles);
                    earcutLinked(ear, triangles, minX, minY, invSize, 2);
                } else if (pass == 2) {
                    splitEarcut(ear, triangles, minX, minY, invSize);
                }
                break;
            }
        }
    }

    i32 getLeftmost(i32 start) const {
        i32 p = start;
        i32 leftmost = start;
        do {
            if (nodes_[p].x < nodes_[leftmost].x ||
                (nodes_[p].x == nodes_[leftmost].x && nodes_[p].y < nodes_[leftmost].y)) {
                leftmost = p;
            }
            p = nodes_[p].next;
        } while (p != start);
        return leftmost;
    }

    i32 findHoleBridge(i32 hole, i32 outerNode) const {
        i32 p = outerNode;
        const f64 hx = nodes_[hole].x;
        const f64 hy = nodes_[hole].y;
        f64 qx = -std::numeric_limits<f64>::infinity();
        i32 m = -1;
        do {
            const i32 pn = nodes_[p].next;
            if (hy <= nodes_[p].y && hy >= nodes_[pn].y && nodes_[pn].y != nodes_[p].y) {
                const f64 x = nodes_[p].x + (hy - nodes_[p].y) * (nodes_[pn].x - nodes_[p].x) / (nodes_[pn].y - nodes_[p].y);
                if (x <= hx && x > qx) {
                    qx = x;
                    m = nodes_[p].x < nodes_[pn].x ? p : pn;
                    if (x == hx) return m;
                }
            }
            p = pn;
        } while (p != outerNode);
        if (m < 0) return -1;
        const i32 stop = m;
        const f64 mx = nodes_[m].x;
        const f64 my = nodes_[m].y;
        f64 tanMin = std::numeric_limits<f64>::infinity();
        p = m;
        do {
            if (hx >= nodes_[p].x && nodes_[p].x >= mx && hx != nodes_[p].x &&
                pointInTriangle(hy < my ? hx : qx, hy, mx, my, hy < my ? qx : hx, hy, nodes_[p].x, nodes_[p].y)) {
                const f64 tanVal = std::abs(hy - nodes_[p].y) / (hx - nodes_[p].x);
                if (locallyInside(p, hole) &&
                    (tanVal < tanMin || (tanVal == tanMin && (nodes_[p].x > nodes_[m].x || (nodes_[p].x == nodes_[m].x && sectorContainsSector(m, p)))))) {
                    m = p;
                    tanMin = tanVal;
                }
            }
            p = nodes_[p].next;
        } while (p != stop);
        return m;
    }

    i32 eliminateHole(i32 hole, i32 outerNode) {
        const i32 bridge = findHoleBridge(hole, outerNode);
        if (bridge < 0) return outerNode;
        const i32 bridgeReverse = splitPolygon(bridge, hole);
        filterPoints(bridgeReverse, nodes_[bridgeReverse].next);
        return filterPoints(bridge, nodes_[bridge].next);
    }

    i32 eliminateHoles(const std::vector<f64>& data, const std::vector<u32>& holeIndices, i32 outerNode) {
        std::vector<i32> queue;
        queue.reserve(holeIndices.size());
        for (size_t i = 0; i < holeIndices.size(); ++i) {
            const size_t start = static_cast<size_t>(holeIndices[i]) * 2u;
            const size_t end = (i + 1u < holeIndices.size()) ? static_cast<size_t>(holeIndices[i + 1u]) * 2u : data.size();
            const i32 list = linkedList(data, start, end, false);
            if (list >= 0) {
                if (list == nodes_[list].next) nodes_[list].steiner = true;
                queue.push_back(getLeftmost(list));
            }
        }
        std::sort(queue.begin(), queue.end(), [&](i32 a, i32 b) {
            return nodes_[a].x < nodes_[b].x;
        });
        for (i32 h : queue) {
            outerNode = eliminateHole(h, outerNode);
        }
        return outerNode;
    }
};

struct PlanarCapLoopData {
    std::vector<Vec3d> positions;
    std::vector<u32> verts;
};

struct PlanarCapResult {
    std::vector<u32> indices;
    // Per vertex in unique loop vertices -> global vertex id.
    std::vector<u32> verts;
    std::vector<Vec3d> positions;
};

bool isClassifySurfaceCellFlat(const FastPatchCageInput& cage, const FastPatchCellInput& fill) {
    if (fill.loops.size() != 1 || fill.loops[0].size() != 4) return false;
    std::array<std::array<Vec3d, 4>, 4> edges{};
    std::array<Vec3d, 4> dirs{};
    for (size_t i = 0; i < 4; ++i) {
        const auto& r = fill.loops[0][i];
        edgeControlPoints(cage, r.edge, r.reversed, edges[i].data());
        dirs[i] = vsub(edges[i][3], edges[i][0]);
        const f64 thresh = std::max(1e-30, vdot(dirs[i], dirs[i])) * 1e-10;
        for (const Vec3d& pt : edges[i]) {
            if (vlen(vcross(vsub(pt, edges[i][0]), dirs[i])) > thresh) return false;
        }
    }
    std::array<Vec3d, 4> turns{};
    bool hasNormal = false;
    Vec3d normal{};
    for (size_t i = 0; i < 4; ++i) {
        turns[i] = vcross(dirs[i], dirs[(i + 1) % 4]);
        if (!hasNormal && vlen(turns[i]) > 1e-16) {
            normal = turns[i];
            hasNormal = true;
        }
    }
    if (!hasNormal) return false;
    for (size_t i = 0; i < 4; ++i) {
        if (vdot(turns[i], normal) <= 0.0) return false;
    }
    for (size_t i = 0; i < 4; ++i) {
        const Vec3d ha = vsub(edges[i][1], edges[i][0]);
        const Vec3d hb = vsub(edges[i][2], edges[i][3]);
        if (!spline_sampling::isStraightCubic(edges[i][0], edges[i][3], ha, hb)) return false;
    }
    return true;
}

bool isOuterLoopFolded(const PlanarCapLoopData& loop) {
    const size_t m = loop.positions.size();
    if (m < 4) return false;
    const Vec3d& n0 = loop.positions[0];
    Vec3d r{};
    for (size_t i = 1; i + 1 < m; ++i) {
        const Vec3d s = vcross(vsub(loop.positions[i], n0), vsub(loop.positions[i + 1], n0));
        if (vlen(s) > vlen(r)) r = s;
    }
    int axis = 0;
    for (int i = 1; i < 3; ++i) {
        const f64 ri = i == 1 ? r.y : r.z;
        const f64 ra = axis == 0 ? r.x : (axis == 1 ? r.y : r.z);
        if (std::abs(ri) > std::abs(ra)) axis = i;
    }
    const int a = (axis + 1) % 3;
    const int b = (axis + 2) % 3;
    auto comp = [](const Vec3d& p, int idx) { return idx == 0 ? p.x : (idx == 1 ? p.y : p.z); };
    f64 u = 1e-30;
    for (const auto& p : loop.positions) u = std::max(u, vlen(vsub(p, n0)));
    std::vector<Vec2dLocal> f(m);
    for (size_t i = 0; i < m; ++i) {
        f[i] = {(comp(loop.positions[i], a) - comp(n0, a)) / u, (comp(loop.positions[i], b) - comp(n0, b)) / u};
    }
    auto cross2 = [](const Vec2dLocal& p, const Vec2dLocal& q, const Vec2dLocal& s) {
        return (q.x - p.x) * (s.y - p.y) - (q.y - p.y) * (s.x - p.x);
    };
    constexpr f64 h = 1e-10;
    for (size_t e = 0; e < m; ++e) {
        for (size_t t = e + 2; t < m; ++t) {
            if (e == 0 && t == m - 1) continue;
            const auto& p0 = f[e];
            const auto& p1 = f[(e + 1) % m];
            const auto& q0 = f[t];
            const auto& q1 = f[(t + 1) % m];
            if (std::max(p0.x, p1.x) + h < std::min(q0.x, q1.x) ||
                std::max(q0.x, q1.x) + h < std::min(p0.x, p1.x) ||
                std::max(p0.y, p1.y) + h < std::min(q0.y, q1.y) ||
                std::max(q0.y, q1.y) + h < std::min(p0.y, p1.y)) {
                continue;
            }
            const f64 c1 = cross2(p0, p1, q0);
            const f64 c2 = cross2(p0, p1, q1);
            const f64 c3 = cross2(q0, q1, p0);
            const f64 c4 = cross2(q0, q1, p1);
            if (((c1 > h && c2 < -h) || (c1 < -h && c2 > h)) &&
                ((c3 > h && c4 < -h) || (c3 < -h && c4 > h))) {
                return true;
            }
        }
    }
    return false;
}

bool triangulatePlanarLoopsCore(const std::vector<std::vector<Vec3d>>& loopPositions,
                                const std::vector<std::vector<u32>>& loopVerts,
                                std::vector<u32>& outFlatVerts,
                                std::vector<Vec3d>& outFlatPos,
                                std::vector<u32>& outLocalIndices,
                                std::string* outError,
                                PlanarTriangulationStats* outStats = nullptr,
                                std::vector<Vec2d>* outFlatUv = nullptr) {
    outFlatVerts.clear();
    outFlatPos.clear();
    outLocalIndices.clear();
    if (outStats) *outStats = {};
    if (outFlatUv) outFlatUv->clear();
    if (loopPositions.empty() || loopPositions.size() != loopVerts.size() || loopPositions[0].size() < 3 ||
        loopPositions[0].size() != loopVerts[0].size()) {
        if (outError) *outError = "SurfaceBuilder: planar contour has zero area";
        return false;
    }

    const auto& outerPos = loopPositions[0];
    const Vec3d& f0 = outerPos[0];
    Vec3d d{};
    for (size_t i = 0; i < outerPos.size(); ++i) {
        const Vec3d c = vcross(vsub(outerPos[i], f0), vsub(outerPos[(i + 1) % outerPos.size()], f0));
        d = vadd(d, c);
    }
    if (!(vlen(d) > 0.0) || !vunit(d, d)) {
        if (outError) *outError = "SurfaceBuilder: planar contour has zero area";
        return false;
    }

    auto comp = [](const Vec3d& p, int idx) { return idx == 0 ? p.x : (idx == 1 ? p.y : p.z); };
    int pAxis = 0;
    for (int e = 1; e < 3; ++e) {
        if (std::abs(comp(d, e)) > std::abs(comp(d, pAxis))) pAxis = e;
    }
    const int mAxis = (pAxis + 1) % 3;
    const int gAxis = (pAxis + 2) % 3;
    const f64 M = comp(d, pAxis) < 0.0 ? -1.0 : 1.0;

    f64 vScale = 1e-30;
    size_t totalPts = 0;
    for (size_t li = 0; li < loopPositions.size(); ++li) {
        const auto& lp = loopPositions[li];
        if (lp.size() != loopVerts[li].size()) {
            if (outError) *outError = "SurfaceBuilder: invalid planar loop mapping";
            return false;
        }
        totalPts += lp.size();
        for (const auto& pt : lp) {
            vScale = std::max(vScale, vlen(vsub(pt, f0)));
        }
    }

    std::vector<std::vector<Vec2dLocal>> yLoops(loopPositions.size());
    std::vector<Vec2dLocal> xFlat;
    std::vector<u32> wFlat;
    std::vector<Vec3d> pFlat;
    xFlat.reserve(totalPts);
    wFlat.reserve(totalPts);
    pFlat.reserve(totalPts);
    for (size_t li = 0; li < loopPositions.size(); ++li) {
        const auto& lp = loopPositions[li];
        const auto& lv = loopVerts[li];
        auto& yl = yLoops[li];
        yl.reserve(lp.size());
        for (size_t i = 0; i < lp.size(); ++i) {
            const Vec2dLocal pt{
                (comp(lp[i], mAxis) - comp(f0, mAxis)) / vScale,
                M * (comp(lp[i], gAxis) - comp(f0, gAxis)) / vScale,
            };
            yl.push_back(pt);
            xFlat.push_back(pt);
            wFlat.push_back(lv[i]);
            pFlat.push_back(lp[i]);
        }
    }

    auto signedTri = [&](u32 i0, u32 i1, u32 i2) -> f64 {
        return (xFlat[i1].x - xFlat[i0].x) * (xFlat[i2].y - xFlat[i0].y) -
               (xFlat[i1].y - xFlat[i0].y) * (xFlat[i2].x - xFlat[i0].x);
    };

    std::vector<u32> zMap;
    std::vector<f64> earCoords;
    std::vector<u32> holeIndices;
    u32 offset = 0u;
    u32 earVertOffset = 0u;
    for (size_t li = 0; li < yLoops.size(); ++li) {
        const auto& lp = yLoops[li];
        std::vector<u32> kept(lp.size());
        for (size_t i = 0; i < lp.size(); ++i) kept[i] = static_cast<u32>(i);
        bool again = true;
        while (again && kept.size() > 3) {
            again = false;
            for (size_t r = 0; r < kept.size(); ++r) {
                const auto& s = lp[kept[(r + kept.size() - 1) % kept.size()]];
                const auto& o = lp[kept[r]];
                const auto& a = lp[kept[(r + 1) % kept.size()]];
                const f64 dx = a.x - s.x;
                const f64 dy = a.y - s.y;
                const f64 c2 = dx * dx + dy * dy;
                const f64 u = c2 != 0.0 ? ((o.x - s.x) * dx + (o.y - s.y) * dy) / c2 : -1.0;
                if (u > 0.0 && u < 1.0 && std::abs(dx * (o.y - s.y) - dy * (o.x - s.x)) <= 1e-13 * std::sqrt(c2)) {
                    kept.erase(kept.begin() + static_cast<ptrdiff_t>(r));
                    again = true;
                    break;
                }
            }
        }
        if (kept.size() > 2 && lp[kept.back()].equals(lp[kept.front()])) {
            kept.pop_back();
        }
        if (li > 0) holeIndices.push_back(earVertOffset);
        for (u32 idx : kept) {
            zMap.push_back(offset + idx);
            earCoords.push_back(lp[idx].x);
            earCoords.push_back(lp[idx].y);
        }
        earVertOffset += static_cast<u32>(kept.size());
        offset += static_cast<u32>(lp.size());
    }

    EarcutSolver solver;
    std::vector<u32> rawTris = solver.triangulate(earCoords, holeIndices);
    std::vector<std::array<u32, 3>> E;
    E.reserve(rawTris.size() / 3);
    for (size_t i = 0; i + 2 < rawTris.size(); i += 3) {
        const u32 i0 = zMap[rawTris[i]];
        const u32 i1 = zMap[rawTris[i + 1]];
        const u32 i2 = zMap[rawTris[i + 2]];
        const auto& a = xFlat[i0];
        const auto& b = xFlat[i1];
        const auto& c = xFlat[i2];
        const f64 l = std::max({
            (b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y),
            (c.x - b.x) * (c.x - b.x) + (c.y - b.y) * (c.y - b.y),
            (a.x - c.x) * (a.x - c.x) + (a.y - c.y) * (a.y - c.y),
        });
        if (std::abs(signedTri(i0, i1, i2)) > 1e-12 * l) {
            E.push_back({i0, i1, i2});
        }
    }

    std::vector<u8> usedBeforeSplits(xFlat.size(), 0u);
    u32 usedBeforeSplitsCount = 0u;
    for (const auto& tri : E) {
        for (u32 idx : tri) {
            if (idx < usedBeforeSplits.size() && !usedBeforeSplits[idx]) {
                usedBeforeSplits[idx] = 1u;
                ++usedBeforeSplitsCount;
            }
        }
    }

    FlatMapU64ToU64 boundaryEdgeSet(totalPts);
    u32 bOff = 0u;
    for (const auto& lp : yLoops) {
        const u32 m = static_cast<u32>(lp.size());
        for (u32 t = 0; t < m; ++t) {
            boundaryEdgeSet.insert(packUndirectedEdge(bOff + t, bOff + ((t + 1u) % m)), 1u, true);
        }
        bOff += m;
    }

    struct EdgeUse {
        u32 a = 0u;
        u32 b = 0u;
        u32 count = 0u;
    };
    std::vector<EdgeUse> edgeUses;
    FlatMapU64ToU64 edgeUseMap(E.size() * 2 + 16);
    for (const auto& tri : E) {
        for (int s = 0; s < 3; ++s) {
            const u32 a = tri[s];
            const u32 b = tri[(s + 1) % 3];
            const u64 k = packUndirectedEdge(a, b);
            u64 idx = 0;
            if (edgeUseMap.find(k, &idx)) {
                edgeUses[static_cast<size_t>(idx)].count++;
            } else {
                edgeUseMap.insert(k, static_cast<u64>(edgeUses.size()), false);
                edgeUses.push_back({a, b, 1u});
            }
        }
    }

    std::vector<std::vector<u32>> splits;
    for (const auto& eu : edgeUses) {
        if (eu.count != 1u || boundaryEdgeSet.find(packUndirectedEdge(eu.a, eu.b))) continue;
        const auto& sPt = xFlat[eu.a];
        const auto& rPt = xFlat[eu.b];
        const f64 dx = rPt.x - sPt.x;
        const f64 dy = rPt.y - sPt.y;
        const f64 l2 = dx * dx + dy * dy;
        if (l2 == 0.0) continue;
        const f64 len = std::sqrt(l2);
        std::vector<std::pair<f64, u32>> inside;
        for (u32 e = 0; e < xFlat.size(); ++e) {
            if (e == eu.a || e == eu.b) continue;
            const auto& pt = xFlat[e];
            const f64 o = ((pt.x - sPt.x) * dx + (pt.y - sPt.y) * dy) / l2;
            if (o > 1e-13 && o < 1.0 - 1e-13 && std::abs(signedTri(eu.a, eu.b, e)) <= 1e-13 * len) {
                inside.push_back({o, e});
            }
        }
        if (!inside.empty()) {
            std::sort(inside.begin(), inside.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            std::vector<u32> chain;
            chain.reserve(inside.size() + 2);
            chain.push_back(eu.a);
            for (const auto& p : inside) chain.push_back(p.second);
            chain.push_back(eu.b);
            splits.push_back(std::move(chain));
        }
    }

    for (const auto& chain : splits) {
        const u32 t = chain.front();
        const u32 n = chain.back();
        size_t found = E.size();
        for (size_t i = 0; i < E.size(); ++i) {
            const auto& tri = E[i];
            const bool hasT = tri[0] == t || tri[1] == t || tri[2] == t;
            const bool hasN = tri[0] == n || tri[1] == n || tri[2] == n;
            if (hasT && hasN) {
                found = i;
                break;
            }
        }
        if (found == E.size()) {
            if (outError) *outError = "SurfaceBuilder: missing planar boundary chord";
            return false;
        }
        const auto sTri = E[found];
        const u32 opp = (sTri[0] != t && sTri[0] != n) ? sTri[0] : ((sTri[1] != t && sTri[1] != n) ? sTri[1] : sTri[2]);
        const f64 origA = signedTri(sTri[0], sTri[1], sTri[2]);
        for (size_t k = 0; k + 1 < chain.size(); ++k) {
            std::array<u32, 3> nt = {chain[k], chain[k + 1], opp};
            if (signedTri(nt[0], nt[1], nt[2]) * origA < 0.0) std::swap(nt[0], nt[1]);
            if (k == 0) E[found] = nt;
            else E.push_back(nt);
        }
    }

    f64 expectedArea = 0.0;
    for (size_t li = 0; li < yLoops.size(); ++li) {
        const auto& lp = yLoops[li];
        f64 a = 0.0;
        const size_t m = lp.size();
        for (size_t i = 0; i < m; ++i) {
            const auto& r = lp[i];
            const auto& s = lp[(i + 1) % m];
            a += r.x * s.y - r.y * s.x;
        }
        expectedArea += (li ? -1.0 : 1.0) * std::abs(a) * 0.5;
    }

    f64 triArea = 0.0;
    std::vector<std::pair<u64, u32>> counts;
    FlatMapU64ToU64 countMap(E.size() * 2 + 16);
    for (const auto& tri : E) {
        const f64 s = signedTri(tri[0], tri[1], tri[2]);
        if (!std::isfinite(s) || s == 0.0) {
            if (outError) *outError = "SurfaceBuilder: degenerate planar triangle";
            return false;
        }
        triArea += std::abs(s) * 0.5;
        for (int k = 0; k < 3; ++k) {
            const u64 key = packUndirectedEdge(tri[k], tri[(k + 1) % 3]);
            u64 idx = 0;
            if (countMap.find(key, &idx)) {
                counts[static_cast<size_t>(idx)].second++;
            } else {
                countMap.insert(key, static_cast<u64>(counts.size()), false);
                counts.push_back({key, 1u});
            }
        }
    }

    bool valid = expectedArea > 0.0 && std::abs(triArea - expectedArea) <= std::max(1e-12, 1e-9 * expectedArea);
    if (valid) {
        u32 off = 0u;
        for (const auto& lp : yLoops) {
            const u32 m = static_cast<u32>(lp.size());
            for (u32 i = 0; i < m; ++i) {
                const u64 key = packUndirectedEdge(off + i, off + ((i + 1u) % m));
                u64 idx = 0;
                if (!countMap.find(key, &idx) || counts[static_cast<size_t>(idx)].second != 1u) {
                    valid = false;
                    break;
                }
            }
            if (!valid) break;
            off += m;
        }
    }
    if (valid) {
        for (const auto& [key, cnt] : counts) {
            const u32 want = boundaryEdgeSet.find(key) ? 1u : 2u;
            if (cnt != want) {
                valid = false;
                break;
            }
        }
    }
    if (!valid) {
        if (outError) *outError = "SurfaceBuilder: invalid or intersecting planar contours";
        return false;
    }

    outFlatVerts = std::move(wFlat);
    outFlatPos = std::move(pFlat);
    outLocalIndices.reserve(E.size() * 3);
    for (auto tri : E) {
        if (signedTri(tri[0], tri[1], tri[2]) < 0.0) std::swap(tri[1], tri[2]);
        outLocalIndices.push_back(tri[0]);
        outLocalIndices.push_back(tri[1]);
        outLocalIndices.push_back(tri[2]);
    }
    if (outStats) {
        outStats->preservedCollinearSamples = static_cast<u32>(xFlat.size() - usedBeforeSplitsCount);
        u32 splitCount = 0u;
        for (const auto& chain : splits) {
            if (chain.size() >= 2u) splitCount += static_cast<u32>(chain.size() - 2u);
        }
        outStats->boundaryChordSplits = splitCount;
    }
    if (outFlatUv) {
        outFlatUv->reserve(xFlat.size());
        for (const auto& pt : xFlat) {
            outFlatUv->push_back({pt.x * vScale, pt.y * vScale});
        }
    }
    return true;
}

bool buildPlanarCapTriangulation(const std::vector<PlanarCapLoopData>& loops,
                                 const FastPatchCageInput& cage,
                                 const FastPatchCellInput& fill,
                                 PlanarCapResult& out,
                                 bool& outTryCurvedFallback) {
    out = {};
    outTryCurvedFallback = false;
    if (loops.empty() || loops[0].positions.size() < 3) {
        outTryCurvedFallback = (loops.size() == 1 && !fill.loops.empty() && fill.loops[0].size() >= 2 && fill.loops[0].size() <= 5);
        return false;
    }

    if (loops.size() == 1 && loops[0].verts.size() == 4 && isClassifySurfaceCellFlat(cage, fill)) {
        out.verts = loops[0].verts;
        out.positions = loops[0].positions;
        out.indices = {0u, 1u, 2u, 0u, 2u, 3u};
        return true;
    }

    if (loops.size() == 1 && !fill.loops.empty() && fill.loops[0].size() <= 5 && isOuterLoopFolded(loops[0])) {
        outTryCurvedFallback = (fill.loops[0].size() >= 2);
        return false;
    }

    std::vector<std::vector<Vec3d>> loopPositions;
    std::vector<std::vector<u32>> loopVerts;
    loopPositions.reserve(loops.size());
    loopVerts.reserve(loops.size());
    for (const auto& lp : loops) {
        loopPositions.push_back(lp.positions);
        loopVerts.push_back(lp.verts);
    }
    if (!triangulatePlanarLoopsCore(loopPositions, loopVerts, out.verts, out.positions, out.indices, nullptr)) {
        outTryCurvedFallback = (loops.size() == 1 && !fill.loops.empty() && fill.loops[0].size() >= 2 && fill.loops[0].size() <= 5);
        return false;
    }
    return true;
}

std::string buildSortedEdgeKey(const FastPatchCageInput& cage, const FastPatchCellInput& fill) {
    std::vector<std::string> ids;
    for (const auto& loop : fill.loops) {
        for (const auto& r : loop) {
            if (r.edge < cage.edges.size()) ids.push_back(cage.edges[r.edge].id);
        }
    }
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    std::string key;
    for (size_t i = 0; i < ids.size(); ++i) {
        if (i) key.push_back('|');
        key += ids[i];
    }
    return key;
}

} // namespace

FastPatchWirePackResult packFastPatchWire(const u32* indicesPtr,
                                          u32 triCount,
                                          const u32* cageEdgePairsPtr,
                                          const u32* cageEdgeRefsPtr,
                                          u32 cagePairCount) {
    FastPatchWirePackResult out;
    out.triCount = triCount;

    FlatMapU64ToU64 cageMap(cagePairCount);
    for (u32 i = 0; i < cagePairCount; ++i) {
        const u64 k = packUndirectedEdge(cageEdgePairsPtr[i * 2u], cageEdgePairsPtr[i * 2u + 1u]);
        const u64 ref = (static_cast<u64>(cageEdgeRefsPtr[i * 2u]) << 32) |
                        static_cast<u64>(cageEdgeRefsPtr[i * 2u + 1u]);
        cageMap.insert(k, ref, true);
    }

    const size_t estEdges = (size_t(triCount) * 3 + cagePairCount + 1) / 2;
    FlatMapU64ToU64<false> edgeMap(estEdges);
    out.lines.reserve(estEdges * 2u);
    out.triWireFlags.resize(triCount, 0u);

    u32 uniqueEdges = 0u;
    for (u32 f = 0; f < triCount; ++f) {
        const u32 a = indicesPtr[f * 3u];
        const u32 b = indicesPtr[f * 3u + 1u];
        const u32 c = indicesPtr[f * 3u + 2u];
        const u64 k0 = packUndirectedEdge(b, c);
        const u64 k1 = packUndirectedEdge(c, a);
        const u64 k2 = packUndirectedEdge(a, b);
        u32 mask = 0u;
        if (cageMap.find(k0)) mask |= 1u;
        if (cageMap.find(k1)) mask |= 2u;
        if (cageMap.find(k2)) mask |= 4u;
        out.triWireFlags[f] = mask;

        const u32 eu[3] = {b, c, a};
        const u32 ev[3] = {c, a, b};
        const u64 ek[3] = {k0, k1, k2};
        for (int s = 0; s < 3; ++s) {
            if (edgeMap.insert(ek[s], uniqueEdges, false)) {
                const u32 u = eu[s], v = ev[s];
                out.lines.push_back(u < v ? u : v);
                out.lines.push_back(u < v ? v : u);
                ++uniqueEdges;
            }
        }
    }

    out.uniqueEdges = uniqueEdges;
    const u32 blocks = (uniqueEdges + 31u) / 32u;
    out.wireMasks.assign(1u + static_cast<size_t>(triCount) + static_cast<size_t>(blocks) * 2u, 0u);
    out.wireMasks[0] = 1u;
    if (triCount > 0u) {
        std::memcpy(out.wireMasks.data() + 1u, out.triWireFlags.data(), static_cast<size_t>(triCount) * sizeof(u32));
    }

    std::vector<u32> cageLineIndices;
    cageLineIndices.reserve(static_cast<size_t>(cagePairCount) * 2u);
    out.cageSubEdges.reserve(static_cast<size_t>(cagePairCount) * 3u);
    for (u32 e = 0; e < uniqueEdges; ++e) {
        const u64 k = packUndirectedEdge(out.lines[e * 2u], out.lines[e * 2u + 1u]);
        u64 ref = 0u;
        if (cageMap.find(k, &ref)) {
            out.wireMasks[1u + triCount + (e >> 5u)] |= (1u << (e & 31u));
            cageLineIndices.push_back(e * 2u);
            cageLineIndices.push_back(e * 2u + 1u);
            out.cageSubEdges.push_back(e);
            out.cageSubEdges.push_back(static_cast<u32>(ref >> 32));
            out.cageSubEdges.push_back(static_cast<u32>(ref & 0xffffffffu));
        }
    }

    out.lineStream.resize(5u + cageLineIndices.size(), 0u);
    out.lineStream[0] = static_cast<u32>(cageLineIndices.size());
    out.lineStream[1] = 1u;
    if (!cageLineIndices.empty()) {
        std::memcpy(out.lineStream.data() + 5u, cageLineIndices.data(), cageLineIndices.size() * sizeof(u32));
    }
    return out;
}

bool computeFastPatchHardEdges(const FastPatchCageInput& cage,
                               const u32* edgeSubdivs,
                               u32 edgeCount,
                               const u32* edgeEndpoints,
                               const u32* edgeVertOffset,
                               const FastPatchReuseInput* reuse,
                               std::vector<u32>& outPairs,
                               std::string* outError,
                               std::span<const f64> interior) {
    outPairs.clear();
    if (!edgeSubdivs || !edgeEndpoints || !edgeVertOffset) {
        if (outError) *outError = "Missing edge buffers for hard edge computation";
        return false;
    }
    if (edgeCount < cage.edges.size()) {
        if (outError) *outError = "Edge count mismatch for hard edge computation";
        return false;
    }

    auto edgeVert = [&](u32 eid, bool rev, u32 k) -> u32 {
        const u32 n = edgeSubdivs[eid];
        if (k == 0u) return rev ? edgeEndpoints[eid * 2u + 1u] : edgeEndpoints[eid * 2u];
        if (k == n) return rev ? edgeEndpoints[eid * 2u] : edgeEndpoints[eid * 2u + 1u];
        const u32 idx = rev ? (n - k) : k;
        return edgeVertOffset[eid] + (idx - 1u);
    };

    struct Owner {
        u32 fi = 0u;
        u32 li = 0u;
        u32 ei = 0u;
        bool rev = false;
    };

    const bool partial = (reuse != nullptr);
    std::unordered_set<u32> seams;
    std::vector<u32> fillIndices;
    if (partial) {
        for (u32 ci : reuse->dirtyCells) {
            if (ci < cage.fills.size() && !cage.fills[ci].loops.empty()) {
                for (const auto& r : cage.fills[ci].loops[0]) seams.insert(r.edge);
            }
        }
        if (reuse->incidenceStarts.size() >= static_cast<size_t>(cage.edges.size()) + 1u) {
            std::unordered_set<u32> nearby;
            for (u32 id : seams) {
                const u32 s = reuse->incidenceStarts[id];
                const u32 e = reuse->incidenceStarts[id + 1u];
                for (u32 k = s; k < e && k < reuse->incidenceCells.size(); ++k) {
                    nearby.insert(reuse->incidenceCells[k]);
                }
            }
            fillIndices.assign(nearby.begin(), nearby.end());
            std::sort(fillIndices.begin(), fillIndices.end());
        } else {
            fillIndices.resize(cage.fills.size());
            for (u32 i = 0; i < cage.fills.size(); ++i) fillIndices[i] = i;
        }
    } else {
        fillIndices.resize(cage.fills.size());
        for (u32 i = 0; i < cage.fills.size(); ++i) fillIndices[i] = i;
    }

    std::unordered_map<u32, std::vector<Owner>> ownersMap;
    std::vector<u32> ownerOrder;
    for (u32 fi : fillIndices) {
        if (fi >= cage.fills.size()) continue;
        const auto& fill = cage.fills[fi];
        for (u32 li = 0; li < fill.loops.size(); ++li) {
            const auto& loop = fill.loops[li];
            for (u32 ei = 0; ei < loop.size(); ++ei) {
                const auto& r = loop[ei];
                if (partial && !seams.contains(r.edge)) continue;
                auto [it, inserted] = ownersMap.try_emplace(r.edge);
                if (inserted) ownerOrder.push_back(r.edge);
                it->second.push_back({fi, li, ei, r.reversed});
            }
        }
    }

    std::unordered_map<u32, bool> planarCache;
    std::unordered_map<u32, std::pair<bool, Vec3d>> planeNormalCache;

    auto isPlanarCell = [&](u32 fi) -> bool {
        auto it = planarCache.find(fi);
        if (it != planarCache.end()) return it->second;
        const auto& fill = cage.fills[fi];
        const bool res = fill.loops.size() > 1 || cellIsPlanar(cage, fill);
        planarCache.emplace(fi, res);
        return res;
    };

    auto getPlaneNormal = [&](u32 fi, Vec3d& outN) -> bool {
        auto it = planeNormalCache.find(fi);
        if (it != planeNormalCache.end()) {
            outN = it->second.second;
            return it->second.first;
        }
        const auto& fill = cage.fills[fi];
        std::vector<Vec3d> pts;
        for (const auto& r : fill.loops[0]) {
            Vec3d c[4];
            edgeControlPoints(cage, r.edge, r.reversed, c);
            pts.push_back(c[0]);
            pts.push_back(spline_sampling::cubicPoint(c, 0.25));
            pts.push_back(spline_sampling::cubicPoint(c, 0.5));
            pts.push_back(spline_sampling::cubicPoint(c, 0.75));
        }
        f64 nx = 0.0, ny = 0.0, nz = 0.0;
        for (size_t i = 0; i < pts.size(); ++i) {
            const Vec3d& p = pts[i];
            const Vec3d& q = pts[(i + 1) % pts.size()];
            nx += (p.y - q.y) * (p.z + q.z);
            ny += (p.z - q.z) * (p.x + q.x);
            nz += (p.x - q.x) * (p.y + q.y);
        }
        Vec3d n{};
        const bool ok = vunit({nx, ny, nz}, n);
        planeNormalCache.emplace(fi, std::make_pair(ok, n));
        outN = n;
        return ok;
    };

    auto isQuadTrans = [&](const std::vector<FastPatchLoopRef>& loop) -> bool {
        if (loop.size() != 4) return false;
        Vec3d e0[4], e2[4];
        edgeControlPoints(cage, loop[0].edge, loop[0].reversed, e0);
        edgeControlPoints(cage, loop[2].edge, !loop[2].reversed, e2);
        const Vec3d d0 = vsub(e2[0], e0[0]);
        const f64 sc = std::max({1e-9, vlen(vsub(e0[3], e0[0])), vlen(d0)});
        for (int k = 1; k < 4; ++k) {
            if (vlen(vsub(vsub(e2[k], e0[k]), d0)) > 1e-4 * sc) return false;
        }
        Vec3d e1[4], e3[4];
        edgeControlPoints(cage, loop[1].edge, loop[1].reversed, e1);
        edgeControlPoints(cage, loop[3].edge, !loop[3].reversed, e3);
        const Vec3d d1 = vsub(e1[0], e3[0]);
        for (int k = 1; k < 4; ++k) {
            if (vlen(vsub(vsub(e1[k], e3[k]), d1)) > 1e-4 * sc) return false;
        }
        return true;
    };

    std::vector<std::pair<u32, u32>> pairs;
    if (partial) {
        FlatMapU64ToU64 skip(seams.size() * 4 + 16);
        auto oldVert = [&](u32 i, u32 j) -> u32 {
            if (j == 0u) return edgeVert(i, false, 0u);
            if (j == reuse->oldEdgeSubdivs[i]) return edgeVert(i, false, edgeSubdivs[i]);
            return reuse->oldEdgeVertOffset[i] + j - 1u;
        };
        for (u32 i : seams) {
            if (i >= reuse->oldEdgeSubdivs.size() || i >= reuse->oldEdgeVertOffset.size()) continue;
            const u32 oldN = reuse->oldEdgeSubdivs[i];
            for (u32 j = 0; j < oldN; ++j) {
                skip.insert(packUndirectedEdge(oldVert(i, j), oldVert(i, j + 1u)), 1u, true);
            }
        }
        std::vector<u32> remap;
        bool hasRemap = false;
        if (!reuse->oldEdgeSubdivs.empty() && !reuse->oldEdgeVertOffset.empty()) {
            const u32 first = reuse->oldEdgeVertOffset[0];
            remap.resize(static_cast<size_t>(first) + static_cast<size_t>(reuse->oldKnotCount), 0u);
            for (u32 v = 0; v < first; ++v) remap[v] = v;
            const size_t nEdges = std::min(static_cast<size_t>(edgeCount), reuse->oldEdgeSubdivs.size());
            for (size_t i = 0; i < nEdges; ++i) {
                if (reuse->oldEdgeSubdivs[i] != edgeSubdivs[i]) hasRemap = true;
                else {
                    for (u32 k = 1u; k < edgeSubdivs[i]; ++k) {
                        const u32 ov = oldVert(static_cast<u32>(i), k);
                        if (ov < remap.size()) remap[ov] = edgeVert(static_cast<u32>(i), false, k);
                    }
                }
            }
        }
        for (size_t j = 0; j + 1 < reuse->oldHardEdges.size(); j += 2) {
            const u32 u = reuse->oldHardEdges[j];
            const u32 v = reuse->oldHardEdges[j + 1];
            if (!skip.find(packUndirectedEdge(u, v))) {
                if (hasRemap && u < remap.size() && v < remap.size()) {
                    pairs.push_back({remap[u], remap[v]});
                } else {
                    pairs.push_back({u, v});
                }
            }
        }
    }

    auto gridTangent = [&](const Owner& owner, u32 vertId, Vec3d& outT) -> bool {
        const auto& loop = cage.fills[owner.fi].loops[owner.li];
        const auto& e = cage.edges[loop[owner.ei].edge];
        const ptrdiff_t dir = ((e.a == vertId) != owner.rev) ? -1 : 1;
        const size_t lLen = loop.size();
        const size_t sideIdx = (static_cast<size_t>(owner.ei) + static_cast<size_t>(dir + static_cast<ptrdiff_t>(lLen))) % lLen;
        const auto& side = cage.edges[loop[sideIdx].edge];
        const bool forward = side.a == vertId;
        const Vec3d& handle = forward ? side.ha : side.hb;
        if (vunit(handle, outT)) return true;
        return vunit(vsub(cage.vertices[forward ? side.b : side.a], cage.vertices[vertId]), outT);
    };

    std::vector<f64> fallbackKnots;
    for (u32 segId : ownerOrder) {
        const auto& owners = ownersMap[segId];
        if (owners.size() != 2 || owners[0].fi == owners[1].fi) continue;
        const u32 n = edgeSubdivs[segId];
        if (n == 0u) continue;
        const auto& e = cage.edges[segId];
        const Vec3d& pa = cage.vertices[e.a];
        const Vec3d& pb = cage.vertices[e.b];
        const FastPatchGridKind grid = cage.fills[owners[0].fi].grid;
        if (grid != FastPatchGridKind::None &&
            grid == cage.fills[owners[1].fi].grid &&
            cage.fills[owners[0].fi].loops[0].size() == 4 &&
            cage.fills[owners[1].fi].loops[0].size() == 4) {
            bool valid[2] = {false, false};
            f64 joins[2] = {0.0, 0.0};
            const u32 ends[2] = {e.a, e.b};
            for (int k = 0; k < 2; ++k) {
                Vec3d a{}, b{}, t{}, u{}, v{};
                const Vec3d& h = (k == 0) ? e.ha : e.hb;
                const bool okT = vunit(h, t) || vunit(vsub(pb, pa), t);
                if (okT && gridTangent(owners[0], ends[k], a) && gridTangent(owners[1], ends[k], b) &&
                    vperp(a, t, u) && vperp(b, t, v)) {
                    valid[k] = true;
                    joins[k] = vdot(u, v);
                }
            }
            if (valid[0] && valid[1] && joins[0] < -0.99999999 && joins[1] < -0.99999999) {
                continue;
            }
            if (grid == FastPatchGridKind::Lathe &&
                valid[0] && valid[1] &&
                (joins[0] > -0.9999998 || joins[1] > -0.9999998) &&
                std::abs(joins[0] - joins[1]) < 1e-7) {
                for (u32 j = 0; j < n; ++j) {
                    const u32 u = edgeVert(segId, false, j);
                    const u32 v = edgeVert(segId, false, j + 1u);
                    if (u != v) pairs.push_back(u < v ? std::pair{u, v} : std::pair{v, u});
                }
                continue;
            }
        }

        const bool canonFlip = !isCanonical(pa, pb);
        Vec3d cPts[4];
        edgeControlPoints(cage, segId, canonFlip, cPts);
        Vec3d Ts[kFastRmfSteps + 1]{};
        Vec3d Us[kFastRmfSteps + 1]{};
        Vec3d Ws[kFastRmfSteps + 1]{};
        f64 cum[kFastRmfSteps + 1]{};
        Vec3d prevP = cPts[0];
        Vec3d prevT = bezTangent(cPts[0], cPts[1], cPts[2], cPts[3], 0.0);
        const Vec3d ref = std::abs(prevT.x) < 0.9 ? Vec3d{1.0, 0.0, 0.0} : Vec3d{0.0, 1.0, 0.0};
        Vec3d prevU{0.0, 0.0, 1.0};
        if (!vperp(ref, prevT, prevU)) prevU = {0.0, 0.0, 1.0};
        Ts[0] = prevT;
        Us[0] = prevU;
        Ws[0] = vcross(prevT, prevU);
        cum[0] = 0.0;
        for (u32 i = 1; i <= kFastRmfSteps; ++i) {
            const f64 t = static_cast<f64>(i) / static_cast<f64>(kFastRmfSteps);
            const Vec3d p = bezEval(cPts[0], cPts[1], cPts[2], cPts[3], t);
            const Vec3d T = bezTangent(cPts[0], cPts[1], cPts[2], cPts[3], t);
            const Vec3d v1 = vsub(p, prevP);
            cum[i] = cum[i - 1] + vlen(v1);
            const f64 c1 = vdot(v1, v1);
            Vec3d uL = prevU;
            Vec3d tL = prevT;
            if (c1 > 1e-18) {
                const f64 ku = 2.0 * vdot(v1, prevU) / c1;
                const f64 kt = 2.0 * vdot(v1, prevT) / c1;
                uL = {prevU.x - ku * v1.x, prevU.y - ku * v1.y, prevU.z - ku * v1.z};
                tL = {prevT.x - kt * v1.x, prevT.y - kt * v1.y, prevT.z - kt * v1.z};
            }
            const Vec3d v2 = vsub(T, tL);
            const f64 c2 = vdot(v2, v2);
            Vec3d U = uL;
            if (c2 > 1e-18) {
                const f64 k = 2.0 * vdot(v2, uL) / c2;
                U = {uL.x - k * v2.x, uL.y - k * v2.y, uL.z - k * v2.z};
            }
            if (!vperp(U, T, U)) U = prevU;
            Ts[i] = T;
            Us[i] = U;
            Ws[i] = vcross(T, U);
            prevP = p;
            prevT = T;
            prevU = U;
        }
        const f64 totLen = cum[kFastRmfSteps];
        auto arcToT = [&](f64 sArc) -> f64 {
            if (sArc <= 0.0) return 0.0;
            if (sArc >= 1.0 || totLen <= 1e-12) return sArc >= 1.0 ? 1.0 : sArc;
            const f64 tgt = sArc * totLen;
            for (u32 i = 1; i <= kFastRmfSteps; ++i) {
                if (cum[i] >= tgt) {
                    const f64 dl = cum[i] - cum[i - 1];
                    const f64 f = dl > 1e-12 ? (tgt - cum[i - 1]) / dl : 0.0;
                    return (static_cast<f64>(i - 1) + f) / static_cast<f64>(kFastRmfSteps);
                }
            }
            return 1.0;
        };
        auto rmfAt = [&](f64 t, Vec3d& outT, Vec3d& outU, Vec3d& outW) {
            const f64 x = std::max(0.0, std::min(static_cast<f64>(kFastRmfSteps), t * static_cast<f64>(kFastRmfSteps)));
            const u32 i0 = std::min(kFastRmfSteps - 1u, static_cast<u32>(std::floor(x)));
            const f64 f = x - static_cast<f64>(i0);
            const f64 g = 1.0 - f;
            const Vec3d tInterp{Ts[i0].x * g + Ts[i0 + 1].x * f, Ts[i0].y * g + Ts[i0 + 1].y * f, Ts[i0].z * g + Ts[i0 + 1].z * f};
            if (!vunit(tInterp, outT)) outT = Ts[i0];
            const Vec3d uInterp{Us[i0].x * g + Us[i0 + 1].x * f, Us[i0].y * g + Us[i0 + 1].y * f, Us[i0].z * g + Us[i0 + 1].z * f};
            if (!vperp(uInterp, outT, outU)) outU = Us[i0];
            outW = vcross(outT, outU);
        };

        struct TransverseFn {
            enum class Kind : u8 { None, Planar, QuadTrans, RmfAngle };
            Kind kind = Kind::None;
            Vec3d vec{};
            bool flipSign = false;
            f64 ang0 = 0.0;
            f64 dAng = 0.0;
        };
        auto evalTransverse = [&](const TransverseFn& fn, f64 sArc, Vec3d& outV) -> bool {
            if (fn.kind == TransverseFn::Kind::Planar) {
                Vec3d T{}, U{}, W{};
                rmfAt(arcToT(sArc), T, U, W);
                const Vec3d tLoop = fn.flipSign ? Vec3d{-T.x, -T.y, -T.z} : T;
                return vunit(vcross(fn.vec, tLoop), outV);
            }
            if (fn.kind == TransverseFn::Kind::QuadTrans) {
                Vec3d T{}, U{}, W{};
                rmfAt(arcToT(sArc), T, U, W);
                return vperp(fn.vec, T, outV);
            }
            if (fn.kind == TransverseFn::Kind::RmfAngle) {
                Vec3d T{}, U{}, W{};
                rmfAt(arcToT(sArc), T, U, W);
                const f64 ang = fn.ang0 + fn.dAng * sArc;
                const f64 ca = std::cos(ang);
                const f64 sa = std::sin(ang);
                outV = {U.x * ca + W.x * sa, U.y * ca + W.y * sa, U.z * ca + W.z * sa};
                return true;
            }
            return false;
        };

        std::unordered_map<u32, std::vector<CollapsedGroup>> collapsedCache;
        auto mkTransverse = [&](const Owner& owner) -> TransverseFn {
            TransverseFn fn;
            if (isPlanarCell(owner.fi)) {
                Vec3d N{};
                if (getPlaneNormal(owner.fi, N)) {
                    fn.kind = TransverseFn::Kind::Planar;
                    fn.vec = N;
                    fn.flipSign = (owner.rev != canonFlip);
                }
                return fn;
            }
            auto it = collapsedCache.find(owner.fi);
            if (it == collapsedCache.end()) {
                it = collapsedCache.emplace(owner.fi, collapseCollinearSides(cage, cage.fills[owner.fi].loops[0])).first;
            }
            const auto& groups = it->second;
            const size_t sides = groups.size();
            size_t gIdx = sides;
            for (size_t i = 0; i < sides; ++i) {
                for (const auto& r : groups[i].refs) {
                    if (r.edge == segId) {
                        gIdx = i;
                        break;
                    }
                }
                if (gIdx < sides) break;
            }
            if (gIdx >= sides) return fn;
            const auto& curG = groups[gIdx];
            const auto& prevG = groups[(gIdx + sides - 1) % sides];
            const auto& nextG = groups[(gIdx + 1) % sides];
            const bool sameAsCanon = (owner.rev == canonFlip);
            const Vec3d tPrevEnd = bezTangent(prevG.cp[0], prevG.cp[1], prevG.cp[2], prevG.cp[3], 1.0);
            const Vec3d dStart{-tPrevEnd.x, -tPrevEnd.y, -tPrevEnd.z};
            const Vec3d dEnd = bezTangent(nextG.cp[0], nextG.cp[1], nextG.cp[2], nextG.cp[3], 0.0);
            const Vec3d tL0 = bezTangent(curG.cp[0], curG.cp[1], curG.cp[2], curG.cp[3], 0.0);
            const Vec3d tL1 = bezTangent(curG.cp[0], curG.cp[1], curG.cp[2], curG.cp[3], 1.0);
            Vec3d vStart{}, vEnd{};
            bool okS = vperp(dStart, tL0, vStart);
            bool okE = vperp(dEnd, tL1, vEnd);
            if (!okS || !okE) {
                const Vec3d mid = bezEval(curG.cp[0], curG.cp[1], curG.cp[2], curG.cp[3], 0.5);
                const auto& oppG = groups[(gIdx + sides / 2) % sides];
                const Vec3d oppP = bezEval(oppG.cp[0], oppG.cp[1], oppG.cp[2], oppG.cp[3], 0.5);
                const Vec3d ch = vsub(oppP, mid);
                if (!okS) {
                    if (vperp(ch, tL0, vStart)) okS = true;
                    else if (okE) { vStart = vEnd; okS = true; }
                }
                if (!okE) {
                    if (vperp(ch, tL1, vEnd)) okE = true;
                    else if (okS) { vEnd = vStart; okE = true; }
                }
            }
            if (!okS || !okE) return fn;
            bool allSingle = true;
            for (const auto& g : groups) {
                if (g.refs.size() != 1) { allSingle = false; break; }
            }
            if (sides == 4 && allSingle && isQuadTrans(cage.fills[owner.fi].loops[owner.li])) {
                fn.kind = TransverseFn::Kind::QuadTrans;
                fn.vec = dStart;
                return fn;
            }
            const Vec3d& vc0 = sameAsCanon ? vStart : vEnd;
            const Vec3d& vc1 = sameAsCanon ? vEnd : vStart;
            const f64 a0 = vdot(vc0, Us[0]);
            const f64 b0 = vdot(vc0, Ws[0]);
            const f64 a1 = vdot(vc1, Us[kFastRmfSteps]);
            const f64 b1 = vdot(vc1, Ws[kFastRmfSteps]);
            fn.kind = TransverseFn::Kind::RmfAngle;
            fn.dAng = std::atan2(a0 * b1 - b0 * a1, a0 * a1 + b0 * b1);
            fn.ang0 = std::atan2(b0, a0);
            return fn;
        };

        const TransverseFn fn0 = mkTransverse(owners[0]);
        const TransverseFn fn1 = mkTransverse(owners[1]);
        // Use the same exact row for positions and creases. Standalone or
        // partial crease queries may have no parameter table.
        const size_t base = edgeVertOffset[segId] - cage.vertices.size();
        const bool packed = n > 1 && base < interior.size() && n - 1 <= interior.size() - base;
        std::span<const f64> knots;
        if (!packed && n > 1u) knots = cadEdgeKnots(cage, segId, n, fallbackKnots);
        const auto knot = [&](u32 j) { return packed ? interior[base + j - 1] : knots[j]; };

        auto arcAt = [&](f64 t) -> f64 {
            const f64 z = (canonFlip ? 1.0 - t : t) * static_cast<f64>(kFastRmfSteps);
            const u32 k = std::min(kFastRmfSteps - 1u, static_cast<u32>(std::floor(std::max(0.0, z))));
            const f64 a = totLen > 1e-12
                              ? (cum[k] + (z - static_cast<f64>(k)) * (cum[k + 1] - cum[k])) / totLen
                              : z / static_cast<f64>(kFastRmfSteps);
            return canonFlip ? 1.0 - a : a;
        };

        constexpr f64 kProbes[3] = {0.25, 0.5, 0.75};
        for (u32 j = 0; j < n; ++j) {
            const f64 startArc = j ? arcAt(knot(j)) : 0.0;
            const f64 endArc = (j + 1u < n) ? arcAt(knot(j + 1u)) : 1.0;
            bool hard = false;
            if (fn0.kind == TransverseFn::Kind::None || fn1.kind == TransverseFn::Kind::None) {
                hard = true;
            } else {
                for (f64 p : kProbes) {
                    const f64 sEdge = startArc + (endArc - startArc) * p;
                    const f64 sCanon = canonFlip ? 1.0 - sEdge : sEdge;
                    Vec3d vA{}, vB{};
                    if (!evalTransverse(fn0, sCanon, vA) ||
                        !evalTransverse(fn1, sCanon, vB) ||
                        vdot(vA, vB) >= 0.0 ||
                        vlen(vcross(vA, vB)) > 5e-4) {
                        hard = true;
                        break;
                    }
                }
            }
            if (hard) {
                const u32 u = edgeVert(segId, false, j);
                const u32 v = edgeVert(segId, false, j + 1u);
                if (u != v) pairs.push_back(u < v ? std::pair{u, v} : std::pair{v, u});
            }
        }
    }

    std::sort(pairs.begin(), pairs.end());
    outPairs.reserve(pairs.size() * 2);
    for (size_t i = 0; i < pairs.size(); ++i) {
        if (i == 0 || pairs[i] != pairs[i - 1]) {
            outPairs.push_back(pairs[i].first);
            outPairs.push_back(pairs[i].second);
        }
    }
    return true;
}

static u8 subdivisionCellCode(const FastPatchCageInput& cage, const FastPatchCellInput& fill, bool flat) {
    if (flat) return 255u;
    if (fill.loops.size() == 1 && fill.loops[0].size() == 4)
        return static_cast<u8>(quadTwistMin(cage, fill.loops[0], 0u));
    return 0u;
}

// Both the compiled plan and a warm key can carry an optional 8 MiB knot
// cache. Larger plans still evaluate at the requested resolution, edge by edge.
static constexpr size_t kCachedKnots = 8u * 1024u * 1024u / sizeof(f64);

bool computeFastPatchSubdivKeyData(const FastPatchCageInput& cage,
                                   bool hasPatchUv,
                                   FastPatchSubdivKeyData& outData,
                                   std::string* outError,
                                   const FastPatchReuseInput* prior) {
    outData = {};
    const size_t Ecage = cage.edges.size();
    bool warm = prior && prior->oldKnotCount && prior->oldKnotCount <= kCachedKnots &&
                prior->oldEdgeSubdivs.size() == Ecage && prior->oldEdgeVertOffset.size() == Ecage;
    auto& parameters = outData.parameters;
    if (warm) parameters.reserve(prior->oldKnotCount);
    outData.edgeSubdivs.resize(Ecage);
    std::vector<f64> scratch;
    for (size_t i = 0; i < Ecage; ++i) {
        if (cage.edges[i].a >= cage.vertices.size() || cage.edges[i].b >= cage.vertices.size()) {
            if (outError) *outError = "Edge endpoint vertex index out of bounds";
            return false;
        }
        const auto knots = cadEdgeKnots(cage, static_cast<u32>(i), 0u, scratch);
        outData.edgeSubdivs[i] = static_cast<u32>(std::max<size_t>(1, knots.size() - 1));
        if (warm) {
            warm = prior->oldEdgeSubdivs[i] == outData.edgeSubdivs[i] &&
                   prior->oldEdgeVertOffset[i] == cage.vertices.size() + parameters.size() &&
                   knots.size() - 2 <= prior->oldKnotCount - parameters.size();
            if (warm && knots.size() > 2) parameters.insert(parameters.end(), knots.begin() + 1, knots.end() - 1);
        }
    }
    outData.cellCodes.resize(cage.fills.size(), 0u);
    for (size_t i = 0; i < cage.fills.size(); ++i) {
        const auto& fill = cage.fills[i];
        if (fill.loops.empty()) { warm = false; continue; }
        outData.cellCodes[i] = subdivisionCellCode(cage, fill,
            useFlatCap(cage, fill, 0u, hasPatchUv, outData.edgeSubdivs.data(), Ecage));
    }
    if (!warm || parameters.size() != prior->oldKnotCount) {
        parameters.clear();
        return true;
    }
    std::vector<u32> endpoints(2 * Ecage);
    for (size_t i = 0; i < Ecage; ++i) {
        endpoints[2*i] = cage.edges[i].a;
        endpoints[2*i+1] = cage.edges[i].b;
    }
    return computeFastPatchHardEdges(cage, outData.edgeSubdivs.data(), static_cast<u32>(Ecage),
        endpoints.data(), prior->oldEdgeVertOffset.data(), nullptr, outData.patchHardEdges, outError, parameters);
}

std::vector<u32> earcut2D(const std::vector<f64>& coords, const std::vector<u32>& holeIndices) {
    EarcutSolver solver;
    return solver.triangulate(coords, holeIndices);
}

bool triangulatePlanarLoops3D(const std::vector<std::vector<Vec3d>>& loopPositions,
                              const std::vector<std::vector<u32>>& loopVertexIds,
                              std::vector<u32>& outTriangleIndices,
                              std::string* outError,
                              PlanarTriangulationStats* outStats,
                              std::vector<Vec2d>* outFlatUv) {
    outTriangleIndices.clear();
    if (outStats) *outStats = {};
    if (outFlatUv) outFlatUv->clear();
    std::vector<u32> flatVerts;
    std::vector<Vec3d> flatPos;
    std::vector<u32> localIdx;
    if (!triangulatePlanarLoopsCore(loopPositions, loopVertexIds, flatVerts, flatPos, localIdx, outError, outStats, outFlatUv)) {
        return false;
    }
    outTriangleIndices.reserve(localIdx.size());
    for (u32 idx : localIdx) {
        outTriangleIndices.push_back(flatVerts[idx]);
    }
    return true;
}

bool compileFastPatchTopology(const FastPatchCageInput& cage,
                              const FastPatchCompileOptions& options,
                              FastPatchTopologyResult& out,
                              std::string* outError) {
    out = {};
    const size_t Vcage = cage.vertices.size();
    const size_t Ecage = cage.edges.size();
    const size_t Fcage = cage.fills.size();

    if (!std::isfinite(cage.approxAngle)) {
        if (outError) *outError = "Non-finite FastPatch approxAngle";
        return false;
    }
    if (!std::isfinite(options.lodScale)) {
        if (outError) *outError = "Non-finite FastPatch lodScale";
        return false;
    }
    for (const auto& v : cage.vertices) {
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) {
            if (outError) *outError = "Non-finite FastPatch cage vertex";
            return false;
        }
    }
    for (size_t i = 0; i < Ecage; ++i) {
        if (cage.edges[i].a >= Vcage || cage.edges[i].b >= Vcage) {
            if (outError) *outError = "Edge endpoint vertex index out of bounds";
            return false;
        }
        if (!std::isfinite(cage.edges[i].ha.x) || !std::isfinite(cage.edges[i].ha.y) || !std::isfinite(cage.edges[i].ha.z) ||
            !std::isfinite(cage.edges[i].hb.x) || !std::isfinite(cage.edges[i].hb.y) || !std::isfinite(cage.edges[i].hb.z)) {
            if (outError) *outError = "Non-finite FastPatch edge handle";
            return false;
        }
    }
    for (const auto& fill : cage.fills) {
        if (fill.loops.empty()) {
            if (outError) *outError = "Fill cell has no loops";
            return false;
        }
        for (const auto& loop : fill.loops) {
            for (const auto& r : loop) {
                if (r.edge >= Ecage) {
                    if (outError) *outError = "Fill loop references invalid edge index";
                    return false;
                }
            }
        }
    }

    const FastPatchMode mode = options.mode;
    const bool angular = (mode == FastPatchMode::Cad);
    const u32 rawSubdiv = angular || options.subdiv ? options.subdiv : 6u;
    const f64 lodScale = options.lodScale > 0.0 ? options.lodScale : 1.0;
    const u32 effOrgSubdiv = angular ? 0u : patch_lod::organic(rawSubdiv, lodScale);
    const auto limits = options.available.host ? options.available : patch_lod::resources();
    if (!angular) {
        // A five-sided cell uses five half-width grids.
        const size_t pentagons = std::count_if(cage.fills.begin(), cage.fills.end(),
            [](const auto& fill) { return fill.loops[0].size() == 5; });
        if (!patch_lod::organicFits(rawSubdiv, Fcage + (pentagons + 3) / 4, Ecage, Vcage,
                                    options.hasPatchUv, limits, options.computeWirePack)) {
            if (outError) *outError = "Organic subdivision exceeds index or memory capacity";
            return false;
        }
    }

    const FastPatchReuseInput* reuse = options.reuse;
    const bool hasReuseParams = angular && reuse && !reuse->oldParameters.empty() &&
                                reuse->oldEdgeSubdivs.size() == Ecage &&
                                reuse->oldEdgeVertOffset.size() == Ecage;
    std::unordered_set<u32> dirtyEdges;
    if (hasReuseParams) {
        for (u32 e : reuse->dirtyEdges) dirtyEdges.insert(e);
        for (size_t eid = 0; eid < Ecage; ++eid) {
            if (dirtyEdges.contains(static_cast<u32>(eid))) continue;
            const u32 oldN = reuse->oldEdgeSubdivs[eid];
            if (oldN < 1u) {
                if (outError) *outError = "Invalid FastPatch reuse edge subdivision";
                return false;
            }
            if (angular && oldN > 1u) {
                const u32 oldOff = reuse->oldEdgeVertOffset[eid];
                if (static_cast<size_t>(oldOff) < Vcage) {
                    if (outError) *outError = "Invalid FastPatch reuse parameter offsets";
                    return false;
                }
                const size_t relOff = static_cast<size_t>(oldOff) - Vcage;
                const size_t need = static_cast<size_t>(oldN - 1u);
                if (relOff > reuse->oldParameters.size() || need > reuse->oldParameters.size() - relOff) {
                    if (outError) *outError = "Invalid FastPatch reuse parameter offsets";
                    return false;
                }
                for (size_t j = 0; j < need; ++j) {
                    const f64 tp = reuse->oldParameters[relOff + j];
                    if (!std::isfinite(tp) || tp < 0.0 || tp > 1.0) {
                        if (outError) *outError = "Invalid FastPatch reuse parameter value";
                        return false;
                    }
                }
            }
        }
    }

    // One dense table feeds tessellation, exact crease tests and optional
    // reuse. Endpoints need no storage, including on straight segments.
    std::vector<f64> parameters, scratch;
    std::vector<u32> edgeEndpoints(Ecage * 2);
    std::vector<u32> edgeSubdivs(Ecage);
    std::vector<u32> edgeVertOffset(Ecage);
    u32 boundaryVertCount = static_cast<u32>(Vcage);
    u32 maxEdgeSubdiv = 1u;
    for (size_t i = 0; i < Ecage; ++i) {
        edgeEndpoints[i * 2] = cage.edges[i].a;
        edgeEndpoints[i * 2 + 1] = cage.edges[i].b;
        std::span<const f64> interior;
        u32 n = effOrgSubdiv;
        if (hasReuseParams && !dirtyEdges.contains(static_cast<u32>(i))) {
            n = reuse->oldEdgeSubdivs[i];
            if (n > 1u) interior = std::span{reuse->oldParameters}.subspan(reuse->oldEdgeVertOffset[i] - Vcage, n - 1);
        } else if (angular) {
            const auto knots = cadEdgeKnots(cage, static_cast<u32>(i), 0u, scratch);
            n = static_cast<u32>(knots.size() - 1);
            interior = knots.subspan(1, n - 1);
        }
        if (!n || n - 1u > UINT32_MAX - boundaryVertCount) {
            if (outError) *outError = "FastPatch boundary index overflow";
            return false;
        }
        if (interior.size() > parameters.max_size() - parameters.size()) {
            if (outError) *outError = "FastPatch parameter table exceeds addressable memory";
            return false;
        }
        if (!interior.empty()) parameters.insert(parameters.end(), interior.begin(), interior.end());
        edgeSubdivs[i] = n;
        maxEdgeSubdiv = std::max(maxEdgeSubdiv, n);
        edgeVertOffset[i] = boundaryVertCount;
        boundaryVertCount += n - 1;
    }

    const u64 totalCageSubEdges64 = u64(boundaryVertCount) - Vcage + Ecage;
    if (totalCageSubEdges64 > std::min<u64>(UINT32_MAX / 3, SIZE_MAX / 32)) {
        if (outError) *outError = "FastPatch cage edge index overflow";
        return false;
    }
    const size_t totalCageSubEdges = static_cast<size_t>(totalCageSubEdges64);
    const auto planFits = [&](u64 corners, u64 aliases) {
        if (patch_lod::planFits(corners, aliases, totalCageSubEdges, Fcage, Ecage, Vcage,
                                options.hasPatchUv, limits, options.computeWirePack)) return true;
        if (outError) *outError = "FastPatch exceeds index or memory capacity";
        return false;
    };
    if (!planFits(0, 0)) return false;
    const u32 knotCount = static_cast<u32>(parameters.size());
    std::vector<u32> knotTBits(knotCount, 0u);
    std::vector<u32> knotEdge(knotCount, 0u);
    std::vector<f64> fractions(knotCount, 0.0);

    if (options.computeBoundaryPositions) {
        out.boundaryPositions.resize(boundaryVertCount);
        for (size_t i = 0; i < Vcage; ++i) out.boundaryPositions[i] = cage.vertices[i];
    }

    if (angular) {
        for (size_t eid = 0; eid < Ecage; ++eid) {
            const u32 n = edgeSubdivs[eid];
            if (n <= 1u) continue;
            const u32 base = edgeVertOffset[eid] - static_cast<u32>(Vcage);
            Vec3d cp[4];
            segmentPointsRaw(cage, static_cast<u32>(eid), cp);
            Vec3d last = cp[0];
            f64 len = 0.0;
            for (u32 j = 1; j <= n; ++j) {
                const f64 t = j < n ? parameters[base + j - 1] : 1.0;
                const Vec3d p = (j == n) ? cp[3] : spline_sampling::cubicPoint(cp, t);
                len += vlen(vsub(p, last));
                last = p;
                if (j < n) {
                    const u32 k = base + j - 1;
                    knotTBits[k] = f2u(t);
                    knotEdge[k] = static_cast<u32>(eid);
                    fractions[k] = len;
                    if (options.computeBoundaryPositions) {
                        out.boundaryPositions[edgeVertOffset[eid] + j - 1] = p;
                    }
                }
            }
            if (len > 0.0) {
                for (u32 k = base; k < base + n - 1u; ++k) fractions[k] /= len;
            }
        }
    } else if (options.computeBoundaryPositions) {
        std::vector<EdgeArcSample> samples;
        for (size_t eid = 0; eid < Ecage; ++eid) {
            const u32 n = edgeSubdivs[eid];
            if (n <= 1u) continue;
            const auto& e = cage.edges[eid];
            organicEdgeSamples(cage.vertices[e.a], cage.vertices[e.b], e.ha, e.hb, n, samples);
            for (u32 j = 1; j < n; ++j) {
                out.boundaryPositions[edgeVertOffset[eid] + j - 1] = samples[j].position;
            }
        }
    }

    auto edgeFraction = [&](u32 eid, bool rev, u32 j, u32 n) -> f64 {
        if (!angular || j == 0u || j == n) return static_cast<f64>(j) / static_cast<f64>(std::max(1u, n));
        const u32 idx = edgeVertOffset[eid] - static_cast<u32>(Vcage) + (rev ? (n - j) : j) - 1u;
        const f64 f = fractions[idx];
        return rev ? 1.0 - f : f;
    };

    u32 nextVert = boundaryVertCount;
    auto edgeVert = [&](u32 eid, bool rev, u32 k) -> u32 {
        const u32 n = edgeSubdivs[eid];
        if (k == 0u) return rev ? edgeEndpoints[eid * 2u + 1u] : edgeEndpoints[eid * 2u];
        if (k == n) return rev ? edgeEndpoints[eid * 2u] : edgeEndpoints[eid * 2u + 1u];
        const u32 idx = rev ? (n - k) : k;
        return edgeVertOffset[eid] + (idx - 1u);
    };

    FlatMapU64ToU64<false> cageSubEdgeSet(totalCageSubEdges);
    std::vector<u32> cageEdgePairs;
    std::vector<u32> cageEdgeRefs;
    cageEdgePairs.reserve(totalCageSubEdges * 2);
    cageEdgeRefs.reserve(totalCageSubEdges * 2);
    for (size_t eid = 0; eid < Ecage; ++eid) {
        const u32 n = edgeSubdivs[eid];
        for (u32 k = 0; k < n; ++k) {
            const u32 va = edgeVert(static_cast<u32>(eid), false, k);
            const u32 vb = edgeVert(static_cast<u32>(eid), false, k + 1u);
            cageSubEdgeSet.insert(packUndirectedEdge(va, vb), 1u, true);
            cageEdgePairs.push_back(va);
            cageEdgePairs.push_back(vb);
            cageEdgeRefs.push_back(static_cast<u32>(eid));
            cageEdgeRefs.push_back(k);
        }
    }

    bool closed = true;
    std::vector<u8> flips(Fcage, 0u);
    if (!options.hasRingEdges) {
        closed = closedOrient(cage, flips);
    }

    std::vector<u8> posWritten(boundaryVertCount, 0u);
    std::vector<u32> jobOffsets;
    std::vector<u32> cellDefsList;
    std::vector<u32> cellToFill;
    std::vector<u32> aliasTasksList;
    std::vector<u32> indicesList;
    std::vector<u32> renderIndicesList;
    std::vector<u32> faceRanges(Fcage * 2, 0u);
    std::vector<u32> cellRanges(Fcage * 2, 0u);
    std::vector<f32> uvList;
    std::vector<u32> virtualEdgeEndpoints;

    const bool hasUV = options.hasPatchUv;
    if (!angular && effOrgSubdiv > 1 && std::all_of(cage.fills.begin(), cage.fills.end(),
            [](const auto& f) { return f.loops.size() == 1 && f.loops[0].size() == 4; })) {
        const size_t n = effOrgSubdiv, words = Fcage * n * n * 6;
        aliasTasksList.reserve(Fcage * (n + 1) * (n + 1) * 4);
        indicesList.reserve(words);
        renderIndicesList.reserve(words);
        if (hasUV) uvList.reserve(2 * words);
    }
    std::unordered_map<std::string, size_t> uvKeyMap;
    if (hasUV) {
        for (size_t i = 0; i < options.patchUvByKey.size(); ++i) {
            uvKeyMap.emplace(options.patchUvByKey[i].first, i);
        }
    }

    auto addAlias = [&](u32 ci, u32 v, f64 u, f64 w) -> u32 {
        u32 wp = 0u;
        if (v >= boundaryVertCount) {
            wp = 0x80000000u;
        } else if (!posWritten[v]) {
            posWritten[v] = 1u;
            wp = 0x80000000u;
        }
        const u32 aid = static_cast<u32>(aliasTasksList.size() / 4);
        aliasTasksList.push_back(ci | wp);
        aliasTasksList.push_back(v);
        aliasTasksList.push_back(f2u(u));
        aliasTasksList.push_back(f2u(w));
        return aid;
    };

    auto emitTri = [&](u32 v0, u32 a0, u32 v1, u32 a1, u32 v2, u32 a2, bool flip,
                       const Vec2d* uv0 = nullptr, const Vec2d* uv1 = nullptr, const Vec2d* uv2 = nullptr) {
        if (flip) {
            indicesList.push_back(v0);
            indicesList.push_back(v2);
            indicesList.push_back(v1);
            renderIndicesList.push_back(a0);
            renderIndicesList.push_back(a2);
            renderIndicesList.push_back(a1);
            if (hasUV) {
                uvList.push_back(static_cast<f32>(uv0->x));
                uvList.push_back(static_cast<f32>(uv0->y));
                uvList.push_back(static_cast<f32>(uv2->x));
                uvList.push_back(static_cast<f32>(uv2->y));
                uvList.push_back(static_cast<f32>(uv1->x));
                uvList.push_back(static_cast<f32>(uv1->y));
            }
        } else {
            indicesList.push_back(v0);
            indicesList.push_back(v1);
            indicesList.push_back(v2);
            renderIndicesList.push_back(a0);
            renderIndicesList.push_back(a1);
            renderIndicesList.push_back(a2);
            if (hasUV) {
                uvList.push_back(static_cast<f32>(uv0->x));
                uvList.push_back(static_cast<f32>(uv0->y));
                uvList.push_back(static_cast<f32>(uv1->x));
                uvList.push_back(static_cast<f32>(uv1->y));
                uvList.push_back(static_cast<f32>(uv2->x));
                uvList.push_back(static_cast<f32>(uv2->y));
            }
        }
    };

    struct Chain {
        std::vector<u32> V;
        std::vector<u32> A;
        std::vector<Vec2d> U;
        std::vector<f64> T;
    };

    auto stitchStrip = [&](const Chain& o, const Chain& in, bool flip, size_t trim = 0u) {
        size_t i = trim;
        size_t j = 0;
        const size_t oMax = o.V.size() - 1 - trim;
        const size_t iMax = in.V.size() - 1;
        while (i < oMax || j < iMax) {
            if (j == iMax) {
                emitTri(o.V[i], o.A[i], o.V[i + 1], o.A[i + 1], in.V[j], in.A[j], flip,
                        hasUV ? &o.U[i] : nullptr, hasUV ? &o.U[i + 1] : nullptr, hasUV ? &in.U[j] : nullptr);
                ++i;
            } else if (i == oMax) {
                emitTri(o.V[i], o.A[i], in.V[j + 1], in.A[j + 1], in.V[j], in.A[j], flip,
                        hasUV ? &o.U[i] : nullptr, hasUV ? &in.U[j + 1] : nullptr, hasUV ? &in.U[j] : nullptr);
                ++j;
            } else if (o.T[i] + o.T[i + 1] <= in.T[j] + in.T[j + 1] + 1e-9) {
                emitTri(o.V[i], o.A[i], o.V[i + 1], o.A[i + 1], in.V[j], in.A[j], flip,
                        hasUV ? &o.U[i] : nullptr, hasUV ? &o.U[i + 1] : nullptr, hasUV ? &in.U[j] : nullptr);
                ++i;
            } else {
                emitTri(o.V[i], o.A[i], in.V[j + 1], in.A[j + 1], in.V[j], in.A[j], flip,
                        hasUV ? &o.U[i] : nullptr, hasUV ? &in.U[j + 1] : nullptr, hasUV ? &in.U[j] : nullptr);
                ++j;
            }
        }
    };

    auto getCellUV = [&](size_t ci, const FastPatchCellInput& fill, size_t sides) -> std::vector<Vec2d> {
        if (!hasUV) return {};
        if (ci < options.patchUvByIndex.size() && options.patchUvByIndex[ci].size() >= sides) {
            return options.patchUvByIndex[ci];
        }
        const std::string key = fill.edgeKey.empty() ? buildSortedEdgeKey(cage, fill) : fill.edgeKey;
        auto it = uvKeyMap.find(key);
        if (it != uvKeyMap.end() && options.patchUvByKey[it->second].second.size() >= sides) {
            return options.patchUvByKey[it->second].second;
        }
        std::vector<Vec2d> def(sides);
        for (size_t k = 0; k < sides; ++k) {
            if (sides == 4) {
                constexpr Vec2d q[4] = {{0.0, 0.0}, {1.0, 0.0}, {1.0, 1.0}, {0.0, 1.0}};
                def[k] = q[k];
            } else if (sides == 3) {
                constexpr Vec2d t[3] = {{0.0, 0.0}, {1.0, 0.0}, {0.0, 1.0}};
                def[k] = t[k];
            } else if (sides == 2) {
                constexpr Vec2d d[2] = {{0.0, 0.0}, {1.0, 0.0}};
                def[k] = d[k];
            } else {
                def[k] = {0.5 + 0.45 * kPentVx[k % 5], 0.5 + 0.45 * kPentVy[k % 5]};
            }
        }
        return def;
    };

    std::unordered_map<u32, std::vector<EdgeArcSample>> sampleCache;
    auto sampleEdgeArc = [&](u32 eid) -> const std::vector<EdgeArcSample>& {
        auto it = sampleCache.find(eid);
        if (it != sampleCache.end()) return it->second;
        std::vector<EdgeArcSample> samps;
        const u32 n = edgeSubdivs[eid];
        const auto& e = cage.edges[eid];
        if (mode == FastPatchMode::Cad) {
            const size_t base = edgeVertOffset[eid] - Vcage;
            sampleCadKnots({cage.vertices[e.a], cage.vertices[e.b], e.ha, e.hb},
                           std::span{parameters}.subspan(base, n - 1), samps);
        } else {
            organicEdgeSamples(cage.vertices[e.a], cage.vertices[e.b], e.ha, e.hb, n, samps);
        }
        return sampleCache.emplace(eid, std::move(samps)).first->second;
    };

    std::vector<u32> segOrdinal;
    bool ordBuilt = false;
    auto sweepGrid = [&](const std::vector<FastPatchLoopRef>& loop) -> bool {
        if (loop.size() != 4) return false;
        if (!ordBuilt) {
            segOrdinal.assign(Ecage, 0u);
            for (const auto& q : cage.sequences) {
                for (size_t k = 0; k < q.segments.size(); ++k) {
                    if (q.segments[k] < Ecage) segOrdinal[q.segments[k]] = static_cast<u32>(k);
                }
            }
            ordBuilt = true;
        }
        u32 rows[4];
        for (int i = 0; i < 4; ++i) {
            const u32 sq = cage.edges[loop[i].edge].sequenceIndex;
            if (sq >= cage.sequences.size()) return false;
            rows[i] = sq;
        }
        for (int i = 0; i < 4; ++i) {
            for (int j = i + 1; j < 4; ++j) {
                if (rows[i] == rows[j]) return false;
            }
        }
        auto matches = [&](int i, int j) -> bool {
            const auto& a = cage.sequences[rows[i]];
            const auto& b = cage.sequences[rows[j]];
            const size_t n = a.segments.size();
            if (n != b.segments.size() || a.closed != b.closed) return false;
            const u32 s = segOrdinal[loop[i].edge];
            const u32 t = segOrdinal[loop[j].edge];
            return s == t || s + t + 1u == static_cast<u32>(n);
        };
        return (cage.sequences[rows[0]].segments.size() > 1 || cage.sequences[rows[1]].segments.size() > 1) &&
               matches(0, 2) && matches(1, 3);
    };

    // A stitched disk with B rim vertices and I interior samples uses B + 2I - 2 triangles.
    // Check the running plan before allocating an interior grid, including graded cells.
    const auto gridFits = [&](u64 rim, u64 inside) {
        if (inside > UINT32_MAX - nextVert) {
            if (outError) *outError = "FastPatch interior vertex index overflow";
            return false;
        }
        return planFits(indicesList.size() + 3 * (rim + 2 * inside - 2), aliasTasksList.size() / 4 + rim + inside);
    };

    auto emitCurvedCell = [&](size_t fi, const FastPatchCellInput& fill, bool flip, const std::vector<CollapsedGroup>* groups) {
        const auto& rawLoop = fill.loops[0];
        std::vector<CollapsedGroup> localGroups;
        const std::vector<CollapsedGroup>& gList = groups ? *groups : [&]() -> const std::vector<CollapsedGroup>& {
            localGroups.reserve(rawLoop.size());
            for (const auto& r : rawLoop) {
                const auto& e = cage.edges[r.edge];
                localGroups.push_back({{r}, {}, r.reversed ? e.b : e.a, r.reversed ? e.a : e.b});
            }
            return localGroups;
        }();

        jobOffsets.push_back(static_cast<u32>(aliasTasksList.size() / 4));
        jobOffsets.push_back(static_cast<u32>(indicesList.size()));
        const size_t sides = gList.size();
        const u32 firstTri = static_cast<u32>(indicesList.size() / 3);
        const u32 firstVert = nextVert;
        const u32 ci = static_cast<u32>(cellDefsList.size() / 8);
        u32 packed[5] = {0u, 0u, 0u, 0u, 0u};

        struct SideInfo {
            u32 n = 0u;
            bool merged = false;
            u32 eid = 0u;
            bool rev = false;
            std::vector<u32> cV;
            std::vector<f64> cT;
        };
        std::vector<SideInfo> S(sides);
        bool anyMerged = false;
        for (size_t k = 0; k < sides; ++k) {
            const auto& g = gList[k];
            if (g.refs.size() == 1) {
                const auto& r = g.refs[0];
                const u32 eid = r.edge;
                const bool rev = r.reversed;
                packed[k] = (eid << 1) | (rev ? 1u : 0u);
                S[k].n = edgeSubdivs[eid];
                S[k].merged = false;
                S[k].eid = eid;
                S[k].rev = rev;
            } else {
                anyMerged = true;
                const u32 vEid = static_cast<u32>(Ecage + virtualEdgeEndpoints.size() / 2);
                virtualEdgeEndpoints.push_back(g.startVert);
                virtualEdgeEndpoints.push_back(g.endVert);
                packed[k] = vEid << 1;
                const Vec3d& p0 = cage.vertices[g.startVert];
                const Vec3d& p3 = cage.vertices[g.endVert];
                const f64 sx = p3.x - p0.x, sy = p3.y - p0.y, sz = p3.z - p0.z;
                const f64 s2 = std::max(1e-18, sx * sx + sy * sy + sz * sz);
                for (const auto& r : g.refs) {
                    const u32 eid = r.edge;
                    const bool rev = r.reversed;
                    const u32 rn = edgeSubdivs[eid];
                    const auto& samps = sampleEdgeArc(eid);
                    for (u32 j = S[k].cV.empty() ? 0u : 1u; j <= rn; ++j) {
                        S[k].cV.push_back(edgeVert(eid, rev, j));
                        const Vec3d& pt = samps[rev ? (rn - j) : j].position;
                        const f64 t = ((pt.x - p0.x) * sx + (pt.y - p0.y) * sy + (pt.z - p0.z) * sz) / s2;
                        S[k].cT.push_back(std::max(0.0, std::min(1.0, t)));
                    }
                }
                S[k].cT.front() = 0.0;
                S[k].cT.back() = 1.0;
                S[k].n = static_cast<u32>(S[k].cV.size() - 1);
                S[k].merged = true;
            }
        }
        auto sideVert = [&](size_t k, u32 i) -> u32 {
            return S[k].merged ? S[k].cV[i] : edgeVert(S[k].eid, S[k].rev, i);
        };
        auto sideParam = [&](size_t k, u32 i) -> f64 {
            return S[k].merged ? S[k].cT[i] : edgeFraction(S[k].eid, S[k].rev, i, S[k].n);
        };

        cellDefsList.push_back(static_cast<u32>(sides));
        cellDefsList.push_back(flip ? 1u : 0u);
        cellDefsList.push_back(packed[0]);
        cellDefsList.push_back(packed[1]);
        cellDefsList.push_back(packed[2]);
        cellDefsList.push_back(packed[3]);
        cellDefsList.push_back(packed[4]);
        cellDefsList.push_back((angular && sides == 4 && !anyMerged && sweepGrid(rawLoop)) ? 1u : 0u);
        cellToFill.push_back(static_cast<u32>(fi));

        const std::vector<Vec2d> cUV = getCellUV(fi, fill, sides);

        if (sides == 4) {
            const u32 n0 = S[0].n, n1 = S[1].n, n2 = S[2].n, n3 = S[3].n;
            auto uvQ = [&](f64 u, f64 v) -> Vec2d {
                if (!hasUV) return {};
                return {
                    (1 - u) * (1 - v) * cUV[0].x + u * (1 - v) * cUV[1].x + u * v * cUV[2].x + (1 - u) * v * cUV[3].x,
                    (1 - u) * (1 - v) * cUV[0].y + u * (1 - v) * cUV[1].y + u * v * cUV[2].y + (1 - u) * v * cUV[3].y,
                };
            };
            const bool ruledCell = ((n1 == 1u && n3 == 1u) != (n0 == 1u && n2 == 1u));
            u32 rawTwistMin = 1u;
            if (angular && !ruledCell) {
                if (rawLoop.size() == 4) {
                    // A flat cap may have fallen back to a curved quad.
                    rawTwistMin = out.cellCodes.empty() || out.cellCodes[fi] == 255u
                        ? quadTwistMin(cage, rawLoop, 0u) : out.cellCodes[fi];
                } else {
                    std::vector<FastPatchLoopRef> qRefs;
                    qRefs.reserve(4);
                    for (size_t k = 0; k < 4; ++k) qRefs.push_back(gList[k].refs[0]);
                    rawTwistMin = quadTwistMin(cage, qRefs, 0u);
                }
            }
            const u32 twistMin = (lodScale < 1.0 && rawTwistMin > 1u)
                                     ? std::max(1u, jsRoundPosU32(static_cast<f64>(rawTwistMin) * lodScale))
                                     : rawTwistMin;
            auto interior = [&](u32 n) -> u32 {
                return (angular && n > 1u && lodScale < 1.0)
                           ? std::max(2u, jsRoundPosU32(static_cast<f64>(n) * lodScale))
                           : n;
            };
            const u32 nu = std::max(interior(std::max(n0, n2)), twistMin);
            const u32 nv = std::max(interior(std::max(n1, n3)), twistMin);
            if (angular && !gridFits(u64{n0} + n1 + n2 + n3, u64{nu - 1} * (nv - 1))) return false;
            const u32 cv0[4] = {sideVert(0, 0), sideVert(1, 0), sideVert(2, 0), sideVert(3, 0)};
            const bool regular = (nu > 1u && nv > 1u && !anyMerged && n0 == nu && n2 == nu && n1 == nv && n3 == nv);
            const bool followEdges = (angular && !anyMerged && nu > 1u && nv > 1u && std::max({n0, n1, n2, n3}) > 1u);
            if (followEdges) cellDefsList[ci * 8 + 1] |= 2u;
            const bool graded = followEdges && ((n0 == 1u) != (n2 == 1u)) && ((n1 == 1u) != (n3 == 1u));
            if (graded) cellDefsList[ci * 8 + 1] |= 4u | (n1 == 1u ? 8u : 0u) | (n2 == 1u ? 16u : 0u);
            u32 ca0[4]{};
            Vec2d cuv0[4]{};
            if (!regular) {
                ca0[0] = addAlias(ci, cv0[0], 0.0, 0.0);
                ca0[1] = addAlias(ci, cv0[1], 1.0, 0.0);
                ca0[2] = addAlias(ci, cv0[2], 1.0, 1.0);
                ca0[3] = addAlias(ci, cv0[3], 0.0, 1.0);
                if (hasUV) {
                    cuv0[0] = uvQ(0.0, 0.0);
                    cuv0[1] = uvQ(1.0, 0.0);
                    cuv0[2] = uvQ(1.0, 1.0);
                    cuv0[3] = uvQ(0.0, 1.0);
                }
            }
            auto outerSide = [&](size_t sIdx, size_t cS, size_t cE, auto uFn, auto vFn) -> Chain {
                Chain ch;
                const u32 sn = S[sIdx].n;
                ch.V.reserve(sn + 1);
                ch.A.reserve(sn + 1);
                ch.T.reserve(sn + 1);
                if (hasUV) ch.U.reserve(sn + 1);
                ch.V.push_back(cv0[cS]);
                ch.A.push_back(ca0[cS]);
                ch.T.push_back(0.0);
                if (hasUV) ch.U.push_back(cuv0[cS]);
                for (u32 k = 1u; k < sn; ++k) {
                    const f64 t = sideParam(sIdx, k);
                    const u32 v = sideVert(sIdx, k);
                    const f64 u = uFn(t);
                    const f64 vt = vFn(t);
                    ch.V.push_back(v);
                    ch.A.push_back(addAlias(ci, v, u, vt));
                    if (hasUV) ch.U.push_back(uvQ(u, vt));
                    ch.T.push_back(followEdges ? static_cast<f64>(k) / static_cast<f64>(sn) : t);
                }
                ch.V.push_back(cv0[cE]);
                ch.A.push_back(ca0[cE]);
                ch.T.push_back(1.0);
                if (hasUV) ch.U.push_back(cuv0[cE]);
                return ch;
            };
            auto reverseChain = [&](const Chain& src) -> Chain {
                Chain dst;
                const size_t len = src.V.size();
                dst.V.assign(src.V.rbegin(), src.V.rend());
                dst.A.assign(src.A.rbegin(), src.A.rend());
                if (hasUV) dst.U.assign(src.U.rbegin(), src.U.rend());
                dst.T.resize(len);
                for (size_t i = 0; i < len; ++i) dst.T[i] = 1.0 - src.T[len - 1 - i];
                return dst;
            };

            if (nu == 1u && nv == 1u) {
                const bool b02 = cageSubEdgeSet.find(packUndirectedEdge(cv0[0], cv0[2]));
                const bool b13 = cageSubEdgeSet.find(packUndirectedEdge(cv0[1], cv0[3]));
                if (!b02) {
                    emitTri(cv0[0], ca0[0], cv0[1], ca0[1], cv0[2], ca0[2], flip, hasUV ? &cuv0[0] : nullptr, hasUV ? &cuv0[1] : nullptr, hasUV ? &cuv0[2] : nullptr);
                    emitTri(cv0[0], ca0[0], cv0[2], ca0[2], cv0[3], ca0[3], flip, hasUV ? &cuv0[0] : nullptr, hasUV ? &cuv0[2] : nullptr, hasUV ? &cuv0[3] : nullptr);
                } else if (!b13) {
                    emitTri(cv0[0], ca0[0], cv0[1], ca0[1], cv0[3], ca0[3], flip, hasUV ? &cuv0[0] : nullptr, hasUV ? &cuv0[1] : nullptr, hasUV ? &cuv0[3] : nullptr);
                    emitTri(cv0[1], ca0[1], cv0[2], ca0[2], cv0[3], ca0[3], flip, hasUV ? &cuv0[1] : nullptr, hasUV ? &cuv0[2] : nullptr, hasUV ? &cuv0[3] : nullptr);
                } else {
                    const u32 vc = nextVert++;
                    const u32 ac = addAlias(ci, vc, 0.5, 0.5);
                    const Vec2d uc = uvQ(0.5, 0.5);
                    emitTri(cv0[0], ca0[0], cv0[1], ca0[1], vc, ac, flip, hasUV ? &cuv0[0] : nullptr, hasUV ? &cuv0[1] : nullptr, hasUV ? &uc : nullptr);
                    emitTri(cv0[1], ca0[1], cv0[2], ca0[2], vc, ac, flip, hasUV ? &cuv0[1] : nullptr, hasUV ? &cuv0[2] : nullptr, hasUV ? &uc : nullptr);
                    emitTri(cv0[2], ca0[2], cv0[3], ca0[3], vc, ac, flip, hasUV ? &cuv0[2] : nullptr, hasUV ? &cuv0[3] : nullptr, hasUV ? &uc : nullptr);
                    emitTri(cv0[3], ca0[3], cv0[0], ca0[0], vc, ac, flip, hasUV ? &cuv0[3] : nullptr, hasUV ? &cuv0[0] : nullptr, hasUV ? &uc : nullptr);
                }
            } else if (nv == 1u) {
                const Chain bot = outerSide(0, 0, 1, [](f64 t) { return t; }, [](f64) { return 0.0; });
                const Chain top = reverseChain(outerSide(2, 2, 3, [](f64 t) { return 1.0 - t; }, [](f64) { return 1.0; }));
                stitchStrip(bot, top, flip);
            } else if (nu == 1u) {
                const Chain right = outerSide(1, 1, 2, [](f64) { return 1.0; }, [](f64 t) { return t; });
                const Chain left = reverseChain(outerSide(3, 3, 0, [](f64) { return 0.0; }, [](f64 t) { return 1.0 - t; }));
                stitchStrip(right, left, flip);
            } else if (regular) {
                const u32 nx1 = nu + 1u;
                std::vector<u32> gv(static_cast<size_t>(nx1) * (nv + 1u));
                std::vector<u32> ga(gv.size());
                std::vector<Vec2d> guv(hasUV ? gv.size() : 0);
                for (u32 j = 0; j <= nv; ++j) {
                    for (u32 i = 0; i <= nu; ++i) {
                        u32 v = 0u;
                        if (j == 0u) v = sideVert(0, i);
                        else if (i == nu) v = sideVert(1, j);
                        else if (j == nv) v = sideVert(2, nu - i);
                        else if (i == 0u) v = sideVert(3, nv - j);
                        else v = nextVert++;
                        const size_t idx = static_cast<size_t>(j) * nx1 + i;
                        const f64 u = static_cast<f64>(i) / static_cast<f64>(nu);
                        const f64 vt = static_cast<f64>(j) / static_cast<f64>(nv);
                        gv[idx] = v;
                        ga[idx] = addAlias(ci, v, u, vt);
                        if (hasUV) guv[idx] = uvQ(u, vt);
                    }
                }
                for (u32 j = 0; j < nv; ++j) {
                    for (u32 i = 0; i < nu; ++i) {
                        const size_t a = static_cast<size_t>(j) * nx1 + i;
                        const size_t b = a + 1;
                        const size_t c = b + nx1;
                        const size_t d = a + nx1;
                        emitTri(gv[a], ga[a], gv[b], ga[b], gv[c], ga[c], flip, hasUV ? &guv[a] : nullptr, hasUV ? &guv[b] : nullptr, hasUV ? &guv[c] : nullptr);
                        emitTri(gv[a], ga[a], gv[c], ga[c], gv[d], ga[d], flip, hasUV ? &guv[a] : nullptr, hasUV ? &guv[c] : nullptr, hasUV ? &guv[d] : nullptr);
                    }
                }
            } else {
                Chain outer[4] = {
                    outerSide(0, 0, 1, [](f64 t) { return t; }, [](f64) { return 0.0; }),
                    outerSide(1, 1, 2, [](f64) { return 1.0; }, [](f64 t) { return t; }),
                    outerSide(2, 2, 3, [](f64 t) { return 1.0 - t; }, [](f64) { return 1.0; }),
                    outerSide(3, 3, 0, [](f64) { return 0.0; }, [](f64 t) { return 1.0 - t; }),
                };
                u32 inset = 1u;
                while (graded && 2u * (inset + 1u) <= std::min(nu, nv)) {
                    const u32 w = nu - 2u * inset;
                    const u32 h = nv - 2u * inset;
                    const u32 limit = inset >= 31u ? std::numeric_limits<u32>::max() : (1u << inset);
                    if (w <= limit && h <= limit) break;
                    struct CornerPt { u32 v; u32 a; Vec2d uv; };
                    auto point = [&](f64 i, f64 j) -> CornerPt {
                        const f64 u = i / static_cast<f64>(nu);
                        const f64 t = j / static_cast<f64>(nv);
                        const u32 v = nextVert++;
                        return {v, addAlias(ci, v, u, t), uvQ(u, t)};
                    };
                    const f64 x = static_cast<f64>(nu - inset);
                    const f64 y = static_cast<f64>(nv - inset);
                    const CornerPt corners[4] = {
                        point(static_cast<f64>(inset), static_cast<f64>(inset)),
                        point(x, static_cast<f64>(inset)),
                        point(x, y),
                        point(static_cast<f64>(inset), y),
                    };
                    for (size_t k = 0; k < 4; ++k) {
                        const u32 length = (k % 2u) ? h : w;
                        const u32 total = (k % 2u) ? nv : nu;
                        const u32 sideLim = static_cast<u32>(std::min<u64>(length, static_cast<u64>(S[k].n) * static_cast<u64>(limit)));
                        const u32 n = sideLim;
                        Chain ch;
                        ch.V.reserve(n + 1);
                        ch.A.reserve(n + 1);
                        ch.T.reserve(n + 1);
                        if (hasUV) ch.U.reserve(n + 1);
                        for (u32 j = 0; j <= n; ++j) {
                            const f64 d = static_cast<f64>(length) * static_cast<f64>(j) / static_cast<f64>(n);
                            CornerPt cp{};
                            if (j == 0u) cp = corners[k];
                            else if (j == n) cp = corners[(k + 1) % 4];
                            else if (k == 0) cp = point(static_cast<f64>(inset) + d, static_cast<f64>(inset));
                            else if (k == 1) cp = point(x, static_cast<f64>(inset) + d);
                            else if (k == 2) cp = point(x - d, y);
                            else cp = point(static_cast<f64>(inset), y - d);
                            ch.V.push_back(cp.v);
                            ch.A.push_back(cp.a);
                            if (hasUV) ch.U.push_back(cp.uv);
                            ch.T.push_back((static_cast<f64>(inset) + d) / static_cast<f64>(total));
                        }
                        stitchStrip(outer[k], ch, flip);
                        outer[k] = std::move(ch);
                    }
                    ++inset;
                }
                const u32 iw = nu - inset;
                const u32 ih = nv - inset;
                const u32 width = iw - inset + 1u;
                const u32 height = ih - inset + 1u;
                auto gi = [&](u32 i, u32 j) -> size_t {
                    return static_cast<size_t>(j - inset) * width + (i - inset);
                };
                std::vector<u32> gV(static_cast<size_t>(width) * height);
                std::vector<u32> gA(gV.size());
                std::vector<Vec2d> gU(hasUV ? gV.size() : 0);
                for (u32 j = inset; j <= ih; ++j) {
                    for (u32 i = inset; i <= iw; ++i) {
                        const f64 u = static_cast<f64>(i) / static_cast<f64>(nu);
                        const f64 vt = static_cast<f64>(j) / static_cast<f64>(nv);
                        const u32 v = nextVert++;
                        const size_t k = gi(i, j);
                        gV[k] = v;
                        gA[k] = addAlias(ci, v, u, vt);
                        if (hasUV) gU[k] = uvQ(u, vt);
                    }
                }
                const bool crossDiagonal = graded && ((n0 == 1u) == (n3 == 1u));
                auto emitG = [&](size_t a, size_t b, size_t c) {
                    emitTri(gV[a], gA[a], gV[b], gA[b], gV[c], gA[c], flip,
                            hasUV ? &gU[a] : nullptr, hasUV ? &gU[b] : nullptr, hasUV ? &gU[c] : nullptr);
                };
                for (u32 j = inset; j < ih; ++j) {
                    for (u32 i = inset; i < iw; ++i) {
                        const size_t a = gi(i, j);
                        const size_t b = a + 1;
                        const size_t c = b + width;
                        const size_t d = a + width;
                        if (crossDiagonal) {
                            emitG(a, b, d);
                            emitG(b, c, d);
                        } else {
                            emitG(a, b, c);
                            emitG(a, c, d);
                        }
                    }
                }
                auto buildInner = [&](const auto& pushPts) -> Chain {
                    Chain ch;
                    pushPts(ch);
                    return ch;
                };
                auto pushPt = [&](Chain& ch, u32 i, u32 j, f64 t) {
                    const size_t k = gi(i, j);
                    ch.V.push_back(gV[k]);
                    ch.A.push_back(gA[k]);
                    if (hasUV) ch.U.push_back(gU[k]);
                    ch.T.push_back(t);
                };
                const Chain inner[4] = {
                    buildInner([&](Chain& ch) { for (u32 i = inset; i <= iw; ++i) pushPt(ch, i, inset, static_cast<f64>(i) / nu); }),
                    buildInner([&](Chain& ch) { for (u32 j = inset; j <= ih; ++j) pushPt(ch, iw, j, static_cast<f64>(j) / nv); }),
                    buildInner([&](Chain& ch) { for (i32 i = static_cast<i32>(iw); i >= static_cast<i32>(inset); --i) pushPt(ch, static_cast<u32>(i), ih, 1.0 - static_cast<f64>(i) / nu); }),
                    buildInner([&](Chain& ch) { for (i32 j = static_cast<i32>(ih); j >= static_cast<i32>(inset); --j) pushPt(ch, inset, static_cast<u32>(j), 1.0 - static_cast<f64>(j) / nv); }),
                };
                for (size_t s = 0; s < 4; ++s) stitchStrip(outer[s], inner[s], flip);
            }
        } else if (sides == 3) {
            const u32 n0 = S[0].n, n1 = S[1].n, n2 = S[2].n;
            const bool regular = !anyMerged && n0 == n1 && n1 == n2;
            const u32 median = std::clamp(n0, std::min(n1, n2), std::max(n1, n2));
            if (!regular && median * lodScale > UINT32_MAX) {
                if (outError) *outError = "FastPatch triangle grid exceeds index capacity";
                return false;
            }
            const u32 M = regular ? n0 : std::max(3u, jsRoundPosU32(median * lodScale));
            const u64 inside = M > 2 ? u64{M - 1} * (M - 2) / 2 : 0;
            if (angular && !gridFits(u64{n0} + n1 + n2, inside)) return false;
            auto uvT = [&](f64 w1, f64 w2) -> Vec2d {
                if (!hasUV) return {};
                return {
                    (1 - w1 - w2) * cUV[0].x + w1 * cUV[1].x + w2 * cUV[2].x,
                    (1 - w1 - w2) * cUV[0].y + w1 * cUV[1].y + w2 * cUV[2].y,
                };
            };
            if (regular) {
                if (angular && n0 > 1u) cellDefsList[ci * 8 + 1] |= 2u;
                const u32 m1 = M + 1u;
                std::vector<u32> gv(static_cast<size_t>(m1) * m1, 0u);
                std::vector<u32> ga(gv.size(), 0u);
                std::vector<Vec2d> guv(hasUV ? gv.size() : 0);
                for (u32 j = 0; j <= M; ++j) {
                    for (u32 i = 0; i <= M - j; ++i) {
                        u32 v = 0u;
                        if (j == 0u) v = sideVert(0, i);
                        else if (i + j == M) v = sideVert(1, j);
                        else if (i == 0u) v = sideVert(2, M - j);
                        else v = nextVert++;
                        const size_t idx = static_cast<size_t>(j) * m1 + i;
                        const f64 w1 = j == 0u ? sideParam(0, i) : (i + j == M ? 1.0 - sideParam(1, j) : static_cast<f64>(i) / M);
                        const f64 w2 = i == 0u ? 1.0 - sideParam(2, M - j) : (i + j == M ? sideParam(1, j) : static_cast<f64>(j) / M);
                        gv[idx] = v;
                        ga[idx] = addAlias(ci, v, w1, w2);
                        if (hasUV) guv[idx] = uvT(w1, w2);
                    }
                }
                for (u32 j = 0; j < M; ++j) {
                    for (u32 i = 0; i < M - j; ++i) {
                        const size_t a = static_cast<size_t>(j) * m1 + i;
                        const size_t b = a + 1;
                        const size_t c = a + m1;
                        const size_t d = b + m1;
                        emitTri(gv[a], ga[a], gv[b], ga[b], gv[c], ga[c], flip, hasUV ? &guv[a] : nullptr, hasUV ? &guv[b] : nullptr, hasUV ? &guv[c] : nullptr);
                        if (i + j + 1u < M) {
                            emitTri(gv[b], ga[b], gv[d], ga[d], gv[c], ga[c], flip, hasUV ? &guv[b] : nullptr, hasUV ? &guv[d] : nullptr, hasUV ? &guv[c] : nullptr);
                        }
                    }
                }
            } else if ((n0 == 1u && n1 == 1u) || (n1 == 1u && n2 == 1u) || (n2 == 1u && n0 == 1u)) {
                const size_t s = n0 > 1u ? 0 : (n1 > 1u ? 1 : 2);
                const size_t oppCorner = (s + 2) % 3;
                constexpr f64 kBary[3][2] = {{0.0, 0.0}, {1.0, 0.0}, {0.0, 1.0}};
                const u32 vOpp = sideVert(oppCorner, 0);
                const u32 aOpp = addAlias(ci, vOpp, kBary[oppCorner][0], kBary[oppCorner][1]);
                const Vec2d uvOpp = uvT(kBary[oppCorner][0], kBary[oppCorner][1]);
                const size_t nC = (s + 1) % 3;
                const u32 nS = S[s].n;
                std::vector<u32> sV(nS + 1), sA(nS + 1);
                std::vector<Vec2d> sU(hasUV ? nS + 1 : 0);
                for (u32 k = 0; k <= nS; ++k) {
                    const f64 t = sideParam(s, k);
                    const f64 w1 = kBary[s][0] + (kBary[nC][0] - kBary[s][0]) * t;
                    const f64 w2 = kBary[s][1] + (kBary[nC][1] - kBary[s][1]) * t;
                    const u32 v = sideVert(s, k);
                    sV[k] = v;
                    sA[k] = addAlias(ci, v, w1, w2);
                    if (hasUV) sU[k] = uvT(w1, w2);
                }
                for (u32 k = 0; k < nS; ++k) {
                    emitTri(sV[k], sA[k], sV[k + 1], sA[k + 1], vOpp, aOpp, flip,
                            hasUV ? &sU[k] : nullptr, hasUV ? &sU[k + 1] : nullptr, hasUV ? &uvOpp : nullptr);
                }
            } else {
                const u32 cv[3] = {sideVert(0, 0), sideVert(1, 0), sideVert(2, 0)};
                const u32 ca[3] = {addAlias(ci, cv[0], 0.0, 0.0), addAlias(ci, cv[1], 1.0, 0.0), addAlias(ci, cv[2], 0.0, 1.0)};
                const Vec2d cuv[3] = {uvT(0.0, 0.0), uvT(1.0, 0.0), uvT(0.0, 1.0)};
                auto mkSide = [&](size_t sIdx, size_t cS, size_t cE, auto w1Fn, auto w2Fn) -> Chain {
                    Chain ch;
                    const u32 sn = S[sIdx].n;
                    ch.V.push_back(cv[cS]);
                    ch.A.push_back(ca[cS]);
                    ch.T.push_back(0.0);
                    if (hasUV) ch.U.push_back(cuv[cS]);
                    for (u32 k = 1u; k < sn; ++k) {
                        const f64 t = sideParam(sIdx, k);
                        const u32 v = sideVert(sIdx, k);
                        const f64 w1 = w1Fn(t);
                        const f64 w2 = w2Fn(t);
                        ch.V.push_back(v);
                        ch.A.push_back(addAlias(ci, v, w1, w2));
                        if (hasUV) ch.U.push_back(uvT(w1, w2));
                        ch.T.push_back((angular && !anyMerged) ? static_cast<f64>(k) / sn : t);
                    }
                    ch.V.push_back(cv[cE]);
                    ch.A.push_back(ca[cE]);
                    ch.T.push_back(1.0);
                    if (hasUV) ch.U.push_back(cuv[cE]);
                    return ch;
                };
                const Chain prevRing[3] = {
                    mkSide(0, 0, 1, [](f64 t) { return t; }, [](f64) { return 0.0; }),
                    mkSide(1, 1, 2, [](f64 t) { return 1.0 - t; }, [](f64 t) { return t; }),
                    mkSide(2, 2, 0, [](f64) { return 0.0; }, [](f64 t) { return 1.0 - t; }),
                };
                const u32 stride = M + 1u;
                std::vector<u32> gv(static_cast<size_t>(stride) * M, 0u);
                std::vector<u32> ga(gv.size(), 0u);
                std::vector<Vec2d> gu(hasUV ? gv.size() : 0);
                if (angular && !anyMerged) cellDefsList[ci * 8 + 1] |= 2u;
                for (u32 j = 1; j + 1 < M; ++j) {
                    for (u32 i = 1; i + j < M; ++i) {
                        const size_t k = static_cast<size_t>(j) * stride + i;
                        gv[k] = nextVert++;
                        ga[k] = addAlias(ci, gv[k], static_cast<f64>(i) / M, static_cast<f64>(j) / M);
                        if (hasUV) gu[k] = uvT(static_cast<f64>(i) / M, static_cast<f64>(j) / M);
                    }
                }
                auto emitG = [&](size_t a, size_t b, size_t c) {
                    emitTri(gv[a], ga[a], gv[b], ga[b], gv[c], ga[c], flip,
                            hasUV ? &gu[a] : nullptr, hasUV ? &gu[b] : nullptr, hasUV ? &gu[c] : nullptr);
                };
                for (u32 j = 1; j + 2 < M; ++j) {
                    for (u32 i = 1; i + j + 1 < M; ++i) {
                        const size_t a = static_cast<size_t>(j) * stride + i;
                        const size_t b = a + 1;
                        const size_t c = a + stride;
                        emitG(a, b, c);
                        if (i + j + 2 < M) emitG(b, c + 1, c);
                    }
                }
                const size_t trim = (!anyMerged && std::min({n0, n1, n2}) > 1u) ? 1u : 0u;
                for (size_t k = 0; k < 3; ++k) {
                    Chain inner;
                    for (u32 x = 1; x + 1 < M; ++x) {
                        const size_t idx = (k == 0) ? (stride + x)
                                         : (k == 1) ? (static_cast<size_t>(x) * stride + M - 1u - x)
                                                    : (static_cast<size_t>(M - 1u - x) * stride + 1u);
                        inner.V.push_back(gv[idx]);
                        inner.A.push_back(ga[idx]);
                        if (hasUV) inner.U.push_back(gu[idx]);
                        inner.T.push_back((static_cast<f64>(x) + static_cast<f64>(trim) * 0.5) / static_cast<f64>(M));
                    }
                    if (trim) {
                        const Chain& prev = prevRing[(k + 2) % 3];
                        const size_t j = prev.V.size() - 2;
                        emitTri(prevRing[k].V[0], prevRing[k].A[0], prevRing[k].V[1], prevRing[k].A[1], prev.V[j], prev.A[j], flip,
                                hasUV ? &prevRing[k].U[0] : nullptr, hasUV ? &prevRing[k].U[1] : nullptr, hasUV ? &prev.U[j] : nullptr);
                        emitTri(prev.V[j], prev.A[j], prevRing[k].V[1], prevRing[k].A[1], inner.V[0], inner.A[0], flip,
                                hasUV ? &prev.U[j] : nullptr, hasUV ? &prevRing[k].U[1] : nullptr, hasUV ? &inner.U[0] : nullptr);
                    }
                    stitchStrip(prevRing[k], inner, flip, trim);
                }
            }
        } else if (sides == 5) {
            u32 ns[5] = {S[0].n, S[1].n, S[2].n, S[3].n, S[4].n};
            auto uvPent = [&](f64 x, f64 y) -> Vec2d {
                return hasUV ? pentMVC(x, y, cUV) : Vec2d{};
            };
            const bool uniform = !anyMerged &&
                                 ns[1] == ns[0] && ns[2] == ns[0] && ns[3] == ns[0] && ns[4] == ns[0] &&
                                 (!angular || ns[0] == 1u);
            std::vector<std::array<u32, 5>> schedule;
            u64 inside = 1; // common center
            if (!uniform || ns[0] % 2u != 0u) {
                std::array<u32, 5> ring = {ns[0], ns[1], ns[2], ns[3], ns[4]};
                for (;;) {
                    const auto [small, large] = std::minmax_element(ring.begin(), ring.end());
                    const u32 hi = *large, lo = *small;
                    if (hi <= 1) break;
                    // The longest span decreases strictly, even when all five are equal.
                    const u32 target = std::max(lo == hi ? 1u : lo, hi / 2 + hi % 2);
                    for (u32& n : ring) {
                        n = n >= target / 2 + target % 2 ? target : 2 * n;
                        inside += n;
                    }
                    schedule.push_back(ring);
                }
            }
            if (angular && !gridFits(u64{ns[0]} + ns[1] + ns[2] + ns[3] + ns[4], inside)) return false;
            const u32 vC = nextVert++;
            const u32 aC = addAlias(ci, vC, 0.0, 0.0);
            const Vec2d uvC = uvPent(0.0, 0.0);
            if (uniform && ns[0] % 2u == 0u) {
                const u32 subdiv = ns[0];
                const u32 M = subdiv / 2u;
                f64 mX[5]{}, mY[5]{};
                std::vector<u32> spokeV[5], spokeA[5];
                std::vector<Vec2d> spokeUV[5];
                for (size_t k = 0; k < 5; ++k) {
                    const size_t nk = (k + 1) % 5;
                    mX[k] = 0.5 * (kPentVx[k] + kPentVx[nk]);
                    mY[k] = 0.5 * (kPentVy[k] + kPentVy[nk]);
                    spokeV[k].resize(M + 1);
                    spokeA[k].resize(M + 1);
                    if (hasUV) spokeUV[k].resize(M + 1);
                    spokeV[k][0] = vC;
                    spokeA[k][0] = aC;
                    if (hasUV) spokeUV[k][0] = uvC;
                    for (u32 r = 1; r < M; ++r) {
                        const f64 x = mX[k] * static_cast<f64>(r) / M;
                        const f64 y = mY[k] * static_cast<f64>(r) / M;
                        const u32 v = nextVert++;
                        spokeV[k][r] = v;
                        spokeA[k][r] = addAlias(ci, v, x, y);
                        if (hasUV) spokeUV[k][r] = uvPent(x, y);
                    }
                    const u32 mv = sideVert(k, M);
                    spokeV[k][M] = mv;
                    spokeA[k][M] = addAlias(ci, mv, mX[k], mY[k]);
                    if (hasUV) spokeUV[k][M] = uvPent(mX[k], mY[k]);
                }
                const u32 m1 = M + 1u;
                std::vector<u32> gv(static_cast<size_t>(m1) * m1);
                std::vector<u32> ga(gv.size());
                std::vector<Vec2d> guv(hasUV ? gv.size() : 0);
                for (size_t k = 0; k < 5; ++k) {
                    const size_t prev = (k + 4) % 5;
                    for (u32 t = 0; t <= M; ++t) {
                        for (u32 s = 0; s <= M; ++s) {
                            const size_t idx = static_cast<size_t>(t) * m1 + s;
                            const f64 fs = static_cast<f64>(s) / M;
                            const f64 ft = static_cast<f64>(t) / M;
                            const f64 x = (1 - fs) * (1 - ft) * kPentVx[k] + fs * (1 - ft) * mX[k] + (1 - fs) * ft * mX[prev];
                            const f64 y = (1 - fs) * (1 - ft) * kPentVy[k] + fs * (1 - ft) * mY[k] + (1 - fs) * ft * mY[prev];
                            u32 v = 0u, a = 0u;
                            Vec2d uv{};
                            if (s == M && t == M) { v = vC; a = aC; uv = uvC; }
                            else if (s == M) { v = spokeV[k][M - t]; a = spokeA[k][M - t]; if (hasUV) uv = spokeUV[k][M - t]; }
                            else if (t == M) { v = spokeV[prev][M - s]; a = spokeA[prev][M - s]; if (hasUV) uv = spokeUV[prev][M - s]; }
                            else if (t == 0u) { v = sideVert(k, s); a = addAlias(ci, v, x, y); uv = uvPent(x, y); }
                            else if (s == 0u) { v = sideVert(prev, subdiv - t); a = addAlias(ci, v, x, y); uv = uvPent(x, y); }
                            else { v = nextVert++; a = addAlias(ci, v, x, y); uv = uvPent(x, y); }
                            gv[idx] = v;
                            ga[idx] = a;
                            if (hasUV) guv[idx] = uv;
                        }
                    }
                    for (u32 t = 0; t < M; ++t) {
                        for (u32 s = 0; s < M; ++s) {
                            const size_t a = static_cast<size_t>(t) * m1 + s;
                            const size_t b = a + 1;
                            const size_t c = b + m1;
                            const size_t d = a + m1;
                            emitTri(gv[a], ga[a], gv[b], ga[b], gv[c], ga[c], flip, hasUV ? &guv[a] : nullptr, hasUV ? &guv[b] : nullptr, hasUV ? &guv[c] : nullptr);
                            emitTri(gv[a], ga[a], gv[c], ga[c], gv[d], ga[d], flip, hasUV ? &guv[a] : nullptr, hasUV ? &guv[c] : nullptr, hasUV ? &guv[d] : nullptr);
                        }
                    }
                }
            } else if (uniform && ns[0] == 1u) {
                u32 cv[5]{}, ca[5]{};
                Vec2d cuv[5]{};
                for (size_t k = 0; k < 5; ++k) {
                    cv[k] = sideVert(k, 0);
                    ca[k] = addAlias(ci, cv[k], kPentVx[k], kPentVy[k]);
                    if (hasUV) cuv[k] = uvPent(kPentVx[k], kPentVy[k]);
                }
                for (size_t k = 0; k < 5; ++k) {
                    const size_t nk = (k + 1) % 5;
                    emitTri(cv[k], ca[k], cv[nk], ca[nk], vC, aC, flip, hasUV ? &cuv[k] : nullptr, hasUV ? &cuv[nk] : nullptr, hasUV ? &uvC : nullptr);
                }
            } else {
                u32 cv[5]{}, ca[5]{};
                Vec2d cuv[5]{};
                for (size_t k = 0; k < 5; ++k) {
                    cv[k] = sideVert(k, 0);
                    ca[k] = addAlias(ci, cv[k], kPentVx[k], kPentVy[k]);
                    if (hasUV) cuv[k] = uvPent(kPentVx[k], kPentVy[k]);
                }
                Chain prevRing[5];
                for (size_t k = 0; k < 5; ++k) {
                    const size_t nk = (k + 1) % 5;
                    const u32 n = ns[k];
                    auto& ch = prevRing[k];
                    ch.V.push_back(cv[k]);
                    ch.A.push_back(ca[k]);
                    ch.T.push_back(0.0);
                    if (hasUV) ch.U.push_back(cuv[k]);
                    for (u32 j = 1u; j < n; ++j) {
                        const f64 f = sideParam(k, j);
                        const f64 x = kPentVx[k] + (kPentVx[nk] - kPentVx[k]) * f;
                        const f64 y = kPentVy[k] + (kPentVy[nk] - kPentVy[k]) * f;
                        const u32 v = sideVert(k, j);
                        ch.V.push_back(v);
                        ch.A.push_back(addAlias(ci, v, x, y));
                        if (hasUV) ch.U.push_back(uvPent(x, y));
                        ch.T.push_back(f);
                    }
                    ch.V.push_back(cv[nk]);
                    ch.A.push_back(ca[nk]);
                    ch.T.push_back(1.0);
                    if (hasUV) ch.U.push_back(cuv[nk]);
                }
                const f64 R = static_cast<f64>(schedule.size() + 1);
                for (size_t r = 1; r <= schedule.size(); ++r) {
                    const f64 sc = (R - static_cast<f64>(r)) / R;
                    const auto& rc = schedule[r - 1];
                    u32 rv[5]{}, ra[5]{};
                    Vec2d ruv[5]{};
                    for (size_t k = 0; k < 5; ++k) {
                        const f64 x = sc * kPentVx[k];
                        const f64 y = sc * kPentVy[k];
                        rv[k] = nextVert++;
                        ra[k] = addAlias(ci, rv[k], x, y);
                        if (hasUV) ruv[k] = uvPent(x, y);
                    }
                    Chain nextRing[5];
                    for (size_t k = 0; k < 5; ++k) {
                        const size_t nk = (k + 1) % 5;
                        const u32 cnt = rc[k];
                        auto& ch = nextRing[k];
                        ch.V.push_back(rv[k]);
                        ch.A.push_back(ra[k]);
                        ch.T.push_back(0.0);
                        if (hasUV) ch.U.push_back(ruv[k]);
                        for (u32 j = 1; j < cnt; ++j) {
                            const f64 f = static_cast<f64>(j) / static_cast<f64>(cnt);
                            const f64 x = sc * (kPentVx[k] + (kPentVx[nk] - kPentVx[k]) * f);
                            const f64 y = sc * (kPentVy[k] + (kPentVy[nk] - kPentVy[k]) * f);
                            const u32 v = nextVert++;
                            ch.V.push_back(v);
                            ch.A.push_back(addAlias(ci, v, x, y));
                            if (hasUV) ch.U.push_back(uvPent(x, y));
                            ch.T.push_back(f);
                        }
                        ch.V.push_back(rv[nk]);
                        ch.A.push_back(ra[nk]);
                        ch.T.push_back(1.0);
                        if (hasUV) ch.U.push_back(ruv[nk]);
                        stitchStrip(prevRing[k], ch, flip);
                    }
                    for (size_t k = 0; k < 5; ++k) prevRing[k] = std::move(nextRing[k]);
                }
                Chain center;
                center.V = {vC};
                center.A = {aC};
                center.T = {0.5};
                if (hasUV) center.U = {uvC};
                for (size_t k = 0; k < 5; ++k) stitchStrip(prevRing[k], center, flip);
            }
        } else if (sides == 2) {
            const u32 n0 = S[0].n, n1 = S[1].n;
            const u32 nu = std::max({2u, n0, n1});
            const u32 M = std::max(2u, nu / 2 + nu % 2);
            if (angular && !gridFits(u64{n0} + n1, u64{nu - 1} * (M - 1))) return false;
            const u32 vStart = sideVert(0, 0);
            const u32 vEnd = sideVert(0, n0);
            const u32 aStart = addAlias(ci, vStart, 0.0, 0.5);
            const u32 aEnd = addAlias(ci, vEnd, 1.0, 0.5);
            constexpr f64 kPi = 3.14159265358979323846;
            auto uvDig = [&](f64 u, f64 v) -> Vec2d {
                if (!hasUV) return {};
                if (cUV.size() >= 4) {
                    return {
                        (1 - u) * (1 - v) * cUV[0].x + u * (1 - v) * cUV[1].x + u * v * cUV[2].x + (1 - u) * v * cUV[3].x,
                        (1 - u) * (1 - v) * cUV[0].y + u * (1 - v) * cUV[1].y + u * v * cUV[2].y + (1 - u) * v * cUV[3].y,
                    };
                }
                return {
                    cUV[0].x + (cUV[1].x - cUV[0].x) * u,
                    cUV[0].y + (cUV[1].y - cUV[0].y) * u + (v - 0.5) * 0.25 * std::sin(kPi * u),
                };
            };
            const Vec2d uvS = uvDig(0.0, 0.5);
            const Vec2d uvE = uvDig(1.0, 0.5);
            if (!angular && !anyMerged && n0 == n1 && n0 >= 2u) {
                const u32 cols = n0 - 1u;
                std::vector<std::vector<u32>> colsV(cols, std::vector<u32>(M + 1));
                std::vector<std::vector<u32>> colsA(cols, std::vector<u32>(M + 1));
                std::vector<std::vector<Vec2d>> colsUV(hasUV ? cols : 0, std::vector<Vec2d>(M + 1));
                for (u32 i = 1; i < n0; ++i) {
                    for (u32 j = 0; j <= M; ++j) {
                        u32 v = 0u;
                        if (j == 0u) v = sideVert(0, i);
                        else if (j == M) v = sideVert(1, n0 - i);
                        else v = nextVert++;
                        colsV[i - 1][j] = v;
                        colsA[i - 1][j] = addAlias(ci, v, static_cast<f64>(i) / n0, static_cast<f64>(j) / M);
                        if (hasUV) colsUV[i - 1][j] = uvDig(static_cast<f64>(i) / n0, static_cast<f64>(j) / M);
                    }
                }
                for (u32 j = 0; j < M; ++j) {
                    emitTri(vStart, aStart, colsV[0][j], colsA[0][j], colsV[0][j + 1], colsA[0][j + 1], flip,
                            hasUV ? &uvS : nullptr, hasUV ? &colsUV[0][j] : nullptr, hasUV ? &colsUV[0][j + 1] : nullptr);
                }
                for (u32 i = 0; i + 1 < cols; ++i) {
                    for (u32 j = 0; j < M; ++j) {
                        emitTri(colsV[i][j], colsA[i][j], colsV[i + 1][j], colsA[i + 1][j], colsV[i + 1][j + 1], colsA[i + 1][j + 1], flip,
                                hasUV ? &colsUV[i][j] : nullptr, hasUV ? &colsUV[i + 1][j] : nullptr, hasUV ? &colsUV[i + 1][j + 1] : nullptr);
                        emitTri(colsV[i][j], colsA[i][j], colsV[i + 1][j + 1], colsA[i + 1][j + 1], colsV[i][j + 1], colsA[i][j + 1], flip,
                                hasUV ? &colsUV[i][j] : nullptr, hasUV ? &colsUV[i + 1][j + 1] : nullptr, hasUV ? &colsUV[i][j + 1] : nullptr);
                    }
                }
                const u32 last = cols - 1u;
                for (u32 j = 0; j < M; ++j) {
                    emitTri(colsV[last][j], colsA[last][j], vEnd, aEnd, colsV[last][j + 1], colsA[last][j + 1], flip,
                            hasUV ? &colsUV[last][j] : nullptr, hasUV ? &uvE : nullptr, hasUV ? &colsUV[last][j + 1] : nullptr);
                }
            } else {
                const u32 iw = nu - 1u;
                const u32 ih = M - 1u;
                std::vector<u32> inV(static_cast<size_t>(iw) * ih);
                std::vector<u32> inA(inV.size());
                std::vector<Vec2d> inUV(hasUV ? inV.size() : 0);
                for (u32 j = 0; j < ih; ++j) {
                    for (u32 i = 0; i < iw; ++i) {
                        const size_t idx = static_cast<size_t>(j) * iw + i;
                        const f64 u = static_cast<f64>(i + 1u) / nu;
                        const f64 vt = static_cast<f64>(j + 1u) / M;
                        const u32 v = nextVert++;
                        inV[idx] = v;
                        inA[idx] = addAlias(ci, v, u, vt);
                        if (hasUV) inUV[idx] = uvDig(u, vt);
                    }
                }
                for (u32 j = 0; j + 1 < ih; ++j) {
                    for (u32 i = 0; i + 1 < iw; ++i) {
                        const size_t a = static_cast<size_t>(j) * iw + i;
                        const size_t b = a + 1;
                        const size_t c = b + iw;
                        const size_t d = a + iw;
                        emitTri(inV[a], inA[a], inV[b], inA[b], inV[c], inA[c], flip,
                                hasUV ? &inUV[a] : nullptr, hasUV ? &inUV[b] : nullptr, hasUV ? &inUV[c] : nullptr);
                        emitTri(inV[a], inA[a], inV[c], inA[c], inV[d], inA[d], flip,
                                hasUV ? &inUV[a] : nullptr, hasUV ? &inUV[c] : nullptr, hasUV ? &inUV[d] : nullptr);
                    }
                }
                for (u32 j = 0; j + 1 < ih; ++j) {
                    const size_t a = static_cast<size_t>(j) * iw;
                    const size_t b = static_cast<size_t>(j + 1) * iw;
                    emitTri(vStart, aStart, inV[a], inA[a], inV[b], inA[b], flip,
                            hasUV ? &uvS : nullptr, hasUV ? &inUV[a] : nullptr, hasUV ? &inUV[b] : nullptr);
                    const size_t c = static_cast<size_t>(j) * iw + (iw - 1);
                    const size_t d = static_cast<size_t>(j + 1) * iw + (iw - 1);
                    emitTri(inV[c], inA[c], vEnd, aEnd, inV[d], inA[d], flip,
                            hasUV ? &inUV[c] : nullptr, hasUV ? &uvE : nullptr, hasUV ? &inUV[d] : nullptr);
                }
                Chain o0, o1, i0, i1;
                o0.V.push_back(vStart); o0.A.push_back(aStart); o0.T.push_back(0.0); if (hasUV) o0.U.push_back(uvS);
                for (u32 k = 1; k < n0; ++k) {
                    const f64 u = sideParam(0, k);
                    const u32 v = sideVert(0, k);
                    o0.V.push_back(v); o0.A.push_back(addAlias(ci, v, u, 0.0)); o0.T.push_back(u);
                    if (hasUV) o0.U.push_back(uvDig(u, 0.0));
                }
                o0.V.push_back(vEnd); o0.A.push_back(aEnd); o0.T.push_back(1.0); if (hasUV) o0.U.push_back(uvE);

                o1.V.push_back(vEnd); o1.A.push_back(aEnd); o1.T.push_back(0.0); if (hasUV) o1.U.push_back(uvE);
                for (u32 k = 1; k < n1; ++k) {
                    const f64 t = sideParam(1, k);
                    const u32 v = sideVert(1, k);
                    o1.V.push_back(v); o1.A.push_back(addAlias(ci, v, 1.0 - t, 1.0)); o1.T.push_back(t);
                    if (hasUV) o1.U.push_back(uvDig(1.0 - t, 1.0));
                }
                o1.V.push_back(vStart); o1.A.push_back(aStart); o1.T.push_back(1.0); if (hasUV) o1.U.push_back(uvS);

                for (u32 i = 0; i < iw; ++i) {
                    i0.V.push_back(inV[i]); i0.A.push_back(inA[i]); i0.T.push_back(static_cast<f64>(i + 1) / nu);
                    if (hasUV) i0.U.push_back(inUV[i]);
                }
                for (i32 i = static_cast<i32>(iw) - 1; i >= 0; --i) {
                    const size_t idx = static_cast<size_t>(ih - 1) * iw + static_cast<size_t>(i);
                    i1.V.push_back(inV[idx]); i1.A.push_back(inA[idx]); i1.T.push_back(1.0 - static_cast<f64>(i + 1) / nu);
                    if (hasUV) i1.U.push_back(inUV[idx]);
                }
                stitchStrip(o0, i0, flip);
                stitchStrip(o1, i1, flip);
            }
        }

        faceRanges[fi * 2] = firstTri;
        faceRanges[fi * 2 + 1] = static_cast<u32>(indicesList.size() / 3) - firstTri;
        cellRanges[fi * 2] = firstVert;
        cellRanges[fi * 2 + 1] = nextVert - firstVert;
        return true;
    };

    struct DeferredCap {
        size_t fi = 0;
        bool flip = false;
    };
    std::vector<DeferredCap> deferredFlatCaps;
    if (angular && options.captureSubdivKey) out.cellCodes.resize(Fcage);
    for (size_t fi = 0; fi < Fcage; ++fi) {
        const auto& fill = cage.fills[fi];
        const auto& loop = fill.loops[0];
        const size_t sides = loop.size();
        const bool flip = flips[fi] != 0u;
        const bool flat = useFlatCap(cage, fill, angular ? 0u : effOrgSubdiv, hasUV, edgeSubdivs.data(), Ecage);
        if (!out.cellCodes.empty()) out.cellCodes[fi] = subdivisionCellCode(cage, fill, flat);
        if (!flat && fill.loops.size() == 1) {
            std::vector<CollapsedGroup> groups;
            const bool shouldCollapse = (mode == FastPatchMode::Cad && fill.grid == FastPatchGridKind::None && (sides > 5 || !cellIsPlanar(cage, fill)));
            const std::vector<CollapsedGroup>* gPtr = nullptr;
            if (shouldCollapse) {
                groups = collapseCollinearSides(cage, loop);
                gPtr = &groups;
            }
            const size_t effSides = gPtr ? gPtr->size() : sides;
            if (effSides >= 2 && effSides <= 5) {
                if (!emitCurvedCell(fi, fill, flip, gPtr)) return false;
                continue;
            }
        }
        deferredFlatCaps.push_back({fi, flip});
        faceRanges[fi * 2] = 0u;
        faceRanges[fi * 2 + 1] = 0u;
        cellRanges[fi * 2] = 0u;
        cellRanges[fi * 2 + 1] = 0u;
    }

    for (const auto& cap : deferredFlatCaps) {
        const size_t fi = cap.fi;
        const bool flip = cap.flip;
        const auto& fill = cage.fills[fi];

        std::vector<PlanarCapLoopData> loopsData;
        loopsData.reserve(fill.loops.size());
        bool degenerate = false;
        for (const auto& loop : fill.loops) {
            PlanarCapLoopData ld;
            for (const auto& r : loop) {
                const u32 eid = r.edge;
                const u32 n = edgeSubdivs[eid];
                const auto& samps = sampleEdgeArc(eid);
                for (u32 k = 0; k <= n; ++k) {
                    if (!ld.positions.empty() && k == 0u) continue;
                    const u32 sIdx = r.reversed ? (n - k) : k;
                    const u32 v = edgeVert(eid, r.reversed, k);
                    ld.positions.push_back(samps[sIdx].position);
                    ld.verts.push_back(v);
                }
            }
            if (ld.positions.size() > 1 && vlen(vsub(ld.positions.front(), ld.positions.back())) < 1e-8) {
                ld.positions.pop_back();
                ld.verts.pop_back();
            }
            if (ld.positions.size() < 3) {
                degenerate = true;
                break;
            }
            loopsData.push_back(std::move(ld));
        }

        PlanarCapResult built;
        bool tryCurvedFallback = false;
        if (degenerate) {
            tryCurvedFallback = (fill.loops.size() == 1 && fill.loops[0].size() >= 2 && fill.loops[0].size() <= 5);
        } else {
            buildPlanarCapTriangulation(loopsData, cage, fill, built, tryCurvedFallback);
        }

        if (built.indices.empty()) {
            if (tryCurvedFallback && fill.loops.size() == 1 && fill.loops[0].size() >= 2 && fill.loops[0].size() <= 5) {
                if (!emitCurvedCell(fi, fill, flip, nullptr)) return false;
                continue;
            }
            if (outError) *outError = "SurfaceBuilder: invalid or degenerate planar contour";
            return false;
        }

        jobOffsets.push_back(static_cast<u32>(aliasTasksList.size() / 4));
        jobOffsets.push_back(static_cast<u32>(indicesList.size()));
        const u32 firstTri = static_cast<u32>(indicesList.size() / 3);
        const u32 firstVert = nextVert;
        const u32 capCi = static_cast<u32>(cellDefsList.size() / 8);

        struct CapEdgeInfo {
            u32 eid = 0u;
            f64 frac = 0.0;
            f64 bezT = 0.0;
        };
        std::unordered_map<u32, CapEdgeInfo> bVertToEdge;
        for (const auto& loop : fill.loops) {
            for (const auto& r : loop) {
                const u32 eid = r.edge;
                const u32 n = edgeSubdivs[eid];
                const auto& samps = sampleEdgeArc(eid);
                for (u32 k = 0; k <= n; ++k) {
                    const u32 v = edgeVert(eid, false, k);
                    if (!bVertToEdge.contains(v)) {
                        bVertToEdge.emplace(v, CapEdgeInfo{eid, static_cast<f64>(k) / std::max(1u, n), samps[k].bezierT});
                    }
                }
            }
        }

        const std::vector<u32>& localToGlobal = built.verts;
        u32 nA = 0u, nB = 0u, nC = 0u;
        f64 bestArea = -1.0;
        for (size_t t = 0; t + 2 < built.indices.size(); t += 3) {
            const u32 a = built.indices[t];
            const u32 b = built.indices[t + 1];
            const u32 c = built.indices[t + 2];
            if (!bVertToEdge.contains(localToGlobal[a]) ||
                !bVertToEdge.contains(localToGlobal[b]) ||
                !bVertToEdge.contains(localToGlobal[c])) {
                continue;
            }
            const Vec3d& pa = built.positions[a];
            const Vec3d ux = vsub(built.positions[b], pa);
            const Vec3d vx = vsub(built.positions[c], pa);
            const f64 area = vlen(vcross(ux, vx));
            if (area > bestArea) {
                bestArea = area;
                nA = localToGlobal[a];
                nB = localToGlobal[b];
                nC = localToGlobal[c];
            }
        }
        auto getInfo = [&](u32 v, f64 defF, f64 defT) -> CapEdgeInfo {
            auto it = bVertToEdge.find(v);
            return it != bVertToEdge.end() ? it->second : CapEdgeInfo{0u, defF, defT};
        };
        const CapEdgeInfo infoA = getInfo(nA, 0.0, 0.0);
        const CapEdgeInfo infoB = getInfo(nB, 0.5, 0.5);
        const CapEdgeInfo infoC = getInfo(nC, 1.0, 1.0);
        auto qT = [](f64 t) -> u32 {
            return std::min(65535u, jsRoundPosU32(std::max(0.0, t) * 65535.0));
        };
        cellDefsList.push_back(6u);
        cellDefsList.push_back(flip ? 1u : 0u);
        cellDefsList.push_back(infoA.eid << 1);
        cellDefsList.push_back(infoB.eid << 1);
        cellDefsList.push_back(infoC.eid << 1);
        cellDefsList.push_back(qT(infoA.bezT));
        cellDefsList.push_back(qT(infoB.bezT));
        cellDefsList.push_back(qT(infoC.bezT));
        cellToFill.push_back(static_cast<u32>(fi));

        std::vector<u32> capAliases(localToGlobal.size(), 0u);
        for (size_t lv = 0; lv < localToGlobal.size(); ++lv) {
            const u32 gv = localToGlobal[lv];
            const u32 aid = static_cast<u32>(aliasTasksList.size() / 4);
            if (options.writeAllFlatCapTasks) {
                auto it = bVertToEdge.find(gv);
                if (it != bVertToEdge.end()) {
                    if (gv < boundaryVertCount) posWritten[gv] = 1u;
                    const f64 param = (mode == FastPatchMode::Cad) ? it->second.frac : it->second.bezT;
                    aliasTasksList.push_back(capCi | 0x80000000u);
                    aliasTasksList.push_back(gv);
                    aliasTasksList.push_back(f2u(param));
                    aliasTasksList.push_back(it->second.eid << 1);
                    capAliases[lv] = aid;
                    continue;
                }
            } else if (gv < boundaryVertCount && !posWritten[gv]) {
                auto it = bVertToEdge.find(gv);
                if (it != bVertToEdge.end()) {
                    posWritten[gv] = 1u;
                    aliasTasksList.push_back(capCi | 0x80000000u);
                    aliasTasksList.push_back(gv);
                    aliasTasksList.push_back(f2u(it->second.frac));
                    aliasTasksList.push_back(it->second.eid << 1);
                    capAliases[lv] = aid;
                    continue;
                }
            }
            aliasTasksList.push_back(capCi);
            aliasTasksList.push_back(gv);
            aliasTasksList.push_back(0u);
            aliasTasksList.push_back(0u);
            capAliases[lv] = aid;
        }

        f64 minX = std::numeric_limits<f64>::infinity();
        f64 maxX = -std::numeric_limits<f64>::infinity();
        f64 minY = std::numeric_limits<f64>::infinity();
        f64 maxY = -std::numeric_limits<f64>::infinity();
        if (hasUV) {
            for (const auto& pt : built.positions) {
                if (pt.x < minX) minX = pt.x;
                if (pt.x > maxX) maxX = pt.x;
                if (pt.y < minY) minY = pt.y;
                if (pt.y > maxY) maxY = pt.y;
            }
        }
        const f64 spanX = std::max(1e-6, maxX - minX);
        const f64 spanY = std::max(1e-6, maxY - minY);
        for (size_t t = 0; t + 2 < built.indices.size(); t += 3) {
            const u32 a = built.indices[t];
            const u32 b = built.indices[t + 1];
            const u32 c = built.indices[t + 2];
            Vec2d u0{}, u1{}, u2{};
            if (hasUV) {
                u0 = {(built.positions[a].x - minX) / spanX, (built.positions[a].y - minY) / spanY};
                u1 = {(built.positions[b].x - minX) / spanX, (built.positions[b].y - minY) / spanY};
                u2 = {(built.positions[c].x - minX) / spanX, (built.positions[c].y - minY) / spanY};
            }
            emitTri(localToGlobal[a], capAliases[a], localToGlobal[b], capAliases[b], localToGlobal[c], capAliases[c],
                    flip, hasUV ? &u0 : nullptr, hasUV ? &u1 : nullptr, hasUV ? &u2 : nullptr);
        }

        faceRanges[fi * 2] = firstTri;
        faceRanges[fi * 2 + 1] = static_cast<u32>(indicesList.size() / 3) - firstTri;
        cellRanges[fi * 2] = firstVert;
        cellRanges[fi * 2 + 1] = nextVert - firstVert;
    }

    const u32 vertexCount = nextVert;
    const u32 triangleCount = static_cast<u32>(indicesList.size() / 3);
    const u32 aliasCount = static_cast<u32>(aliasTasksList.size() / 4);
    const u32 gpuCellCount = static_cast<u32>(cellDefsList.size() / 8);

    std::vector<u32> patchHardEdges;
    if (options.computeHardEdges && mode == FastPatchMode::Cad) {
        if (options.hasRingEdges) {
            std::vector<std::pair<u32, u32>> ringPairs;
            for (u32 eid : options.ringEdges) {
                if (eid >= Ecage) continue;
                const u32 n = edgeSubdivs[eid];
                for (u32 k = 0; k < n; ++k) {
                    const u32 a = edgeVert(eid, false, k);
                    const u32 b = edgeVert(eid, false, k + 1u);
                    ringPairs.push_back(a < b ? std::pair{a, b} : std::pair{b, a});
                }
            }
            std::sort(ringPairs.begin(), ringPairs.end());
            patchHardEdges.reserve(ringPairs.size() * 2);
            for (const auto& p : ringPairs) {
                patchHardEdges.push_back(p.first);
                patchHardEdges.push_back(p.second);
            }
        } else {
            const FastPatchReuseInput* hardReuse = (virtualEdgeEndpoints.empty() && deferredFlatCaps.empty()) ? reuse : nullptr;
            if (!computeFastPatchHardEdges(cage, edgeSubdivs.data(), static_cast<u32>(Ecage),
                                           edgeEndpoints.data(), edgeVertOffset.data(), hardReuse,
                                           patchHardEdges, outError, parameters)) {
                return false;
            }
        }
    }

    const f64 avgPatchSize = patch_lod::averageSize(cage.fills, cage.edges, cage.vertices, [](Vec3d p) { return p; });
    const u32 effSubdiv = angular ? std::max(1u, maxEdgeSubdiv) : effOrgSubdiv;

    jobOffsets.push_back(aliasCount);
    jobOffsets.push_back(static_cast<u32>(indicesList.size()));

    bool hasIncidence = false;
    std::vector<u32> incStarts;
    std::vector<u32> incCells;
    if (virtualEdgeEndpoints.empty() && deferredFlatCaps.empty() && jobOffsets.size() == 2u * (gpuCellCount + 1u)) {
        incStarts.assign(Ecage + 1, 0u);
        size_t totalSides = 0;
        for (size_t i = 0; i < cellDefsList.size(); i += 8) {
            const u32 s = cellDefsList[i];
            if (s > 5u) continue;
            totalSides += s;
            for (u32 j = 0; j < s; ++j) incStarts[1 + (cellDefsList[i + 2 + j] >> 1)]++;
        }
        for (size_t i = 1; i <= Ecage; ++i) incStarts[i] += incStarts[i - 1];
        incCells.assign(incStarts[Ecage], 0u);
        std::vector<u32> cursor = incStarts;
        for (size_t i = 0; i < cellDefsList.size(); i += 8) {
            const u32 s = cellDefsList[i];
            if (s > 5u) continue;
            for (u32 j = 0; j < s; ++j) {
                incCells[cursor[cellDefsList[i + 2 + j] >> 1]++] = static_cast<u32>(i / 8);
            }
        }
        if (incCells.size() == totalSides) hasIncidence = true;
        else { incStarts.clear(); incCells.clear(); }
    }

    const size_t tailWords = knotCount > 0u ? 4u * ((2u * Ecage + knotCount + 3u) / 4u) : 0u;
    const size_t taskWords = aliasTasksList.size();
    std::vector<u32> aliasTasks = std::move(aliasTasksList);
    aliasTasks.resize(taskWords + tailWords, 0u);
    if (knotCount > 0u) {
        const u32 start = aliasCount * 4u + static_cast<u32>(Ecage) * 2u;
        for (size_t i = 0; i < Ecage; ++i) {
            aliasTasks[4u * aliasCount + 2u * i] = start + edgeVertOffset[i] - static_cast<u32>(Vcage);
            aliasTasks[4u * aliasCount + 2u * i + 1u] = edgeSubdivs[i];
        }
        if (options.rewriteBoundaryKnotTasks) {
            for (size_t j = 0; j < taskWords; j += 4) {
                const u32 v = aliasTasks[j + 1];
                if ((aliasTasks[j] & 0x80000000u) == 0u || v < Vcage || v >= boundaryVertCount) continue;
                const u32 k = v - static_cast<u32>(Vcage);
                aliasTasks[j] = 0xc0000000u | knotEdge[k];
                aliasTasks[j + 2] = start + k;
            }
        }
        std::memcpy(aliasTasks.data() + start, knotTBits.data(), knotCount * sizeof(u32));
    }

    std::vector<u32> allEdgeEndpoints = std::move(edgeEndpoints);
    if (!virtualEdgeEndpoints.empty()) {
        allEdgeEndpoints.insert(allEdgeEndpoints.end(), virtualEdgeEndpoints.begin(), virtualEdgeEndpoints.end());
    }

    out.mode = mode;
    out.subdiv = effSubdiv;
    out.rawSubdiv = rawSubdiv;
    out.lodScale = lodScale;
    out.maxEdgeSubdiv = maxEdgeSubdiv;
    out.closed = closed;
    out.vertexCount = vertexCount;
    out.boundaryVertCount = boundaryVertCount;
    out.triangleCount = triangleCount;
    out.aliasCount = aliasCount;
    out.gpuCellCount = gpuCellCount;
    out.avgPatchSize = avgPatchSize;
    out.knotCount = knotCount;
    out.hasIncidence = hasIncidence;
    out.baseEdgeCount = static_cast<u32>(Ecage);
    out.virtualEdgeEndpoints = std::move(virtualEdgeEndpoints);
    out.edgeEndpoints = std::move(allEdgeEndpoints);
    out.edgeSubdivs = std::move(edgeSubdivs);
    out.edgeVertOffset = std::move(edgeVertOffset);
    out.cageEdgePairs = std::move(cageEdgePairs);
    out.cageEdgeRefs = std::move(cageEdgeRefs);
    out.patchHardEdges = std::move(patchHardEdges);
    out.cellDefs = std::move(cellDefsList);
    out.cellToFill = std::move(cellToFill);
    out.aliasTasks = std::move(aliasTasks);
    if (options.cacheParameters && knotCount <= kCachedKnots) {
        if (parameters.capacity() > kCachedKnots) parameters.shrink_to_fit();
        out.parameters = std::move(parameters);
    }
    out.incidenceStarts = std::move(incStarts);
    out.incidenceCells = std::move(incCells);
    out.jobOffsets = std::move(jobOffsets);
    out.indices = std::move(indicesList);
    out.renderIndices = std::move(renderIndicesList);
    out.faceRanges = std::move(faceRanges);
    out.cellRanges = std::move(cellRanges);
    out.uv = std::move(uvList);

    if (options.computeWirePack) {
        auto wire = packFastPatchWire(
            out.indices.empty() ? nullptr : out.indices.data(),
            out.triangleCount,
            out.cageEdgePairs.empty() ? nullptr : out.cageEdgePairs.data(),
            out.cageEdgeRefs.empty() ? nullptr : out.cageEdgeRefs.data(),
            static_cast<u32>(out.cageEdgePairs.size() / 2));
        out.uniqueEdges = wire.uniqueEdges;
        out.lines = std::move(wire.lines);
        out.wireMasks = std::move(wire.wireMasks);
        out.triWireFlags = std::move(wire.triWireFlags);
        out.lineStream = std::move(wire.lineStream);
        out.cageSubEdges = std::move(wire.cageSubEdges);
    }

    return true;
}

} // namespace frame::fast_patch
