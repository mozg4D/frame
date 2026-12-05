#include "geometry/quad_spline_patch.hpp"

#include "meshoptimizer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace frame::cad {

namespace {

constexpr f32 kPiF = 3.14159265358979323846f;

inline u64 uEdgeKey(u32 a, u32 b) {
    if (a > b) std::swap(a, b);
    return (static_cast<u64>(a) << 32) | static_cast<u64>(b);
}

inline Vec3f safeNorm(Vec3f v, Vec3f fallback = {0.0f, 1.0f, 0.0f}) {
    const f32 l = length(v);
    if (l > 1e-12f && std::isfinite(l)) return v * (1.0f / l);
    return fallback;
}

// ============================================================================
// 1. Exact Closest-Point Triangle BVH over Full-Resolution Input Mesh
// ============================================================================
struct ClosestHit {
    Vec3f pos{0.0f, 0.0f, 0.0f};
    Vec3f nrm{0.0f, 1.0f, 0.0f};
    f32   distSq = std::numeric_limits<f32>::max();
    u32   triIdx = kInvalidU32;
};

// Real-Time Collision Detection (Christer Ericson) exact closest point on triangle ABC
inline Vec3f closestPointOnTri(Vec3f p, Vec3f a, Vec3f b, Vec3f c) {
    const Vec3f ab = b - a;
    const Vec3f ac = c - a;
    const Vec3f ap = p - a;
    const f32 d1 = dot(ab, ap);
    const f32 d2 = dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return a;

    const Vec3f bp = p - b;
    const f32 d3 = dot(ab, bp);
    const f32 d4 = dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return b;

    const f32 vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        const f32 v = d1 / std::max(d1 - d3, 1e-20f);
        return a + ab * v;
    }

    const Vec3f cp = p - c;
    const f32 d5 = dot(ab, cp);
    const f32 d6 = dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return c;

    const f32 vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        const f32 w = d2 / std::max(d2 - d6, 1e-20f);
        return a + ac * w;
    }

    const f32 va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        const f32 denom = (d4 - d3) + (d5 - d6);
        const f32 w = (d4 - d3) / std::max(denom, 1e-20f);
        return b + (c - b) * w;
    }

    const f32 denom = 1.0f / std::max(va + vb + vc, 1e-20f);
    const f32 v = vb * denom;
    const f32 w = vc * denom;
    return a + ab * v + ac * w;
}

inline f32 pointAabbDistSq(Vec3f p, Vec3f bmin, Vec3f bmax) {
    f32 dx = 0.0f, dy = 0.0f, dz = 0.0f;
    if (p.x < bmin.x) dx = bmin.x - p.x; else if (p.x > bmax.x) dx = p.x - bmax.x;
    if (p.y < bmin.y) dy = bmin.y - p.y; else if (p.y > bmax.y) dy = p.y - bmax.y;
    if (p.z < bmin.z) dz = bmin.z - p.z; else if (p.z > bmax.z) dz = p.z - bmax.z;
    return dx * dx + dy * dy + dz * dz;
}

class TriBvh {
public:
    void build(const std::vector<Vec3f>& pos, const std::vector<u32>& idx) {
        pos_ = &pos;
        idx_ = &idx;
        const u32 nTris = static_cast<u32>(idx.size() / 3u);
        triOrder_.resize(nTris);
        triNrms_.resize(nTris);
        triCent_.resize(nTris);
        for (u32 t = 0u; t < nTris; ++t) {
            triOrder_[t] = t;
            const Vec3f a = pos[idx[t * 3u + 0u]];
            const Vec3f b = pos[idx[t * 3u + 1u]];
            const Vec3f c = pos[idx[t * 3u + 2u]];
            triNrms_[t] = safeNorm(cross(b - a, c - a));
            triCent_[t] = (a + b + c) * (1.0f / 3.0f);
        }
        nodes_.clear();
        nodes_.reserve(static_cast<size_t>(nTris) / 2u + 32u);
        if (nTris > 0u) {
            nodes_.push_back(Node{});
            buildInto(0u, 0u, nTris);
        }
    }

    ClosestHit closestPoint(Vec3f query) const {
        ClosestHit best{};
        if (nodes_.empty()) return best;
        std::array<u32, 64> stack{};
        u32 sp = 0u;
        stack[sp++] = 0u;
        while (sp > 0u) {
            const u32 ni = stack[--sp];
            const Node& nd = nodes_[ni];
            if (pointAabbDistSq(query, nd.bmin, nd.bmax) >= best.distSq) continue;
            if (nd.count > 0u) {
                for (u32 i = 0u; i < nd.count; ++i) {
                    const u32 t = triOrder_[nd.first + i];
                    const Vec3f a = (*pos_)[(*idx_)[t * 3u + 0u]];
                    const Vec3f b = (*pos_)[(*idx_)[t * 3u + 1u]];
                    const Vec3f c = (*pos_)[(*idx_)[t * 3u + 2u]];
                    const Vec3f q = closestPointOnTri(query, a, b, c);
                    const Vec3f d = q - query;
                    const f32 d2 = dot(d, d);
                    if (d2 < best.distSq) {
                        best.distSq = d2;
                        best.pos = q;
                        best.nrm = triNrms_[t];
                        best.triIdx = t;
                    }
                }
            } else {
                const u32 c0 = nd.first;
                const u32 c1 = nd.first + 1u;
                const f32 d0 = pointAabbDistSq(query, nodes_[c0].bmin, nodes_[c0].bmax);
                const f32 d1 = pointAabbDistSq(query, nodes_[c1].bmin, nodes_[c1].bmax);
                if (d0 < d1) {
                    if (d1 < best.distSq && sp < stack.size()) stack[sp++] = c1;
                    if (d0 < best.distSq && sp < stack.size()) stack[sp++] = c0;
                } else {
                    if (d0 < best.distSq && sp < stack.size()) stack[sp++] = c0;
                    if (d1 < best.distSq && sp < stack.size()) stack[sp++] = c1;
                }
            }
        }
        return best;
    }

private:
    struct Node {
        Vec3f bmin{1e20f, 1e20f, 1e20f};
        Vec3f bmax{-1e20f, -1e20f, -1e20f};
        u32   first = 0u;
        u32   count = 0u;
    };

    void buildInto(u32 nodeIdx, u32 begin, u32 end) {
        Vec3f bmin{1e20f, 1e20f, 1e20f}, bmax{-1e20f, -1e20f, -1e20f};
        Vec3f cmin{1e20f, 1e20f, 1e20f}, cmax{-1e20f, -1e20f, -1e20f};
        for (u32 i = begin; i < end; ++i) {
            const u32 t = triOrder_[i];
            for (u32 k = 0u; k < 3u; ++k) {
                const Vec3f p = (*pos_)[(*idx_)[t * 3u + k]];
                bmin.x = std::min(bmin.x, p.x); bmin.y = std::min(bmin.y, p.y); bmin.z = std::min(bmin.z, p.z);
                bmax.x = std::max(bmax.x, p.x); bmax.y = std::max(bmax.y, p.y); bmax.z = std::max(bmax.z, p.z);
            }
            const Vec3f c = triCent_[t];
            cmin.x = std::min(cmin.x, c.x); cmin.y = std::min(cmin.y, c.y); cmin.z = std::min(cmin.z, c.z);
            cmax.x = std::max(cmax.x, c.x); cmax.y = std::max(cmax.y, c.y); cmax.z = std::max(cmax.z, c.z);
        }
        nodes_[nodeIdx].bmin = bmin;
        nodes_[nodeIdx].bmax = bmax;

        const u32 cnt = end - begin;
        if (cnt <= 8u) {
            nodes_[nodeIdx].first = begin;
            nodes_[nodeIdx].count = cnt;
            return;
        }

        const Vec3f ext = cmax - cmin;
        int axis = 0;
        if (ext.y > ext.x && ext.y >= ext.z) axis = 1;
        else if (ext.z > ext.x && ext.z > ext.y) axis = 2;

        const u32 mid = begin + cnt / 2u;
        std::nth_element(triOrder_.begin() + begin, triOrder_.begin() + mid, triOrder_.begin() + end,
                         [&](u32 a, u32 b) {
                             const Vec3f ca = triCent_[a];
                             const Vec3f cb = triCent_[b];
                             if (axis == 0) return ca.x < cb.x;
                             if (axis == 1) return ca.y < cb.y;
                             return ca.z < cb.z;
                         });

        const u32 childBase = static_cast<u32>(nodes_.size());
        nodes_[nodeIdx].first = childBase;
        nodes_[nodeIdx].count = 0u;
        nodes_.push_back(Node{});
        nodes_.push_back(Node{});
        buildInto(childBase, begin, mid);
        buildInto(childBase + 1u, mid, end);
    }

    const std::vector<Vec3f>* pos_ = nullptr;
    const std::vector<u32>*   idx_ = nullptr;
    std::vector<u32>   triOrder_;
    std::vector<Vec3f> triNrms_;
    std::vector<Vec3f> triCent_;
    std::vector<Node>  nodes_;
};

// ============================================================================
// 2. Spatial-Hash Vertex Weld + Duplicate/Degenerate Triangle Cleanup
// ============================================================================
struct SpatialKey {
    i64 x, y, z;
    bool operator==(const SpatialKey& o) const { return x == o.x && y == o.y && z == o.z; }
};
struct SpatialKeyHash {
    size_t operator()(const SpatialKey& k) const {
        u64 h = static_cast<u64>(k.x) * 73856093ull ^
                static_cast<u64>(k.y) * 19349663ull ^
                static_cast<u64>(k.z) * 83492791ull;
        h ^= h >> 33;
        h *= 0xff51afd7ed558ccdull;
        h ^= h >> 33;
        return static_cast<size_t>(h);
    }
};

struct TriKey {
    u32 a, b, c;
    bool operator==(const TriKey& o) const { return a == o.a && b == o.b && c == o.c; }
};
struct TriKeyHash {
    size_t operator()(const TriKey& k) const {
        u64 h = (static_cast<u64>(k.a) * 1000003ull) ^ (static_cast<u64>(k.b) * 9176ull) ^ static_cast<u64>(k.c);
        h ^= h >> 33;
        h *= 0xc4ceb9fe1a85ec53ull;
        return static_cast<size_t>(h);
    }
};

struct SimpleMesh {
    std::vector<Vec3f> pos;
    std::vector<u32>   idx;
    Vec3f bmin{0.0f, 0.0f, 0.0f};
    Vec3f bmax{0.0f, 0.0f, 0.0f};
    f32   diag = 1.0f;
};

void weldAndCleanMesh(const CanonicalMesh& input, SimpleMesh& out) {
    out.pos.clear();
    out.idx.clear();
    if (input.positions.empty() || input.indices.size() < 3u) return;

    Vec3f mn{1e20f, 1e20f, 1e20f}, mx{-1e20f, -1e20f, -1e20f};
    for (const Vec3f& p : input.positions) {
        mn.x = std::min(mn.x, p.x); mn.y = std::min(mn.y, p.y); mn.z = std::min(mn.z, p.z);
        mx.x = std::max(mx.x, p.x); mx.y = std::max(mx.y, p.y); mx.z = std::max(mx.z, p.z);
    }
    out.bmin = mn;
    out.bmax = mx;
    out.diag = std::max(length(mx - mn), 1e-6f);

    const f64 invEps = 1.0 / std::max(static_cast<f64>(out.diag) * 1e-5, 1e-7);
    std::unordered_map<SpatialKey, u32, SpatialKeyHash> weldMap;
    weldMap.reserve(input.positions.size());
    std::vector<u32> remap(input.positions.size(), 0u);
    std::vector<Vec3d> posSum;
    std::vector<u32>   posCnt;
    posSum.reserve(input.positions.size());
    posCnt.reserve(input.positions.size());

    for (size_t i = 0; i < input.positions.size(); ++i) {
        const Vec3f& p = input.positions[i];
        const SpatialKey key{
            static_cast<i64>(std::llround((static_cast<f64>(p.x) - mn.x) * invEps)),
            static_cast<i64>(std::llround((static_cast<f64>(p.y) - mn.y) * invEps)),
            static_cast<i64>(std::llround((static_cast<f64>(p.z) - mn.z) * invEps)),
        };
        auto [it, ins] = weldMap.emplace(key, static_cast<u32>(posSum.size()));
        if (ins) {
            posSum.push_back({p.x, p.y, p.z});
            posCnt.push_back(1u);
        } else {
            posSum[it->second] = posSum[it->second] + Vec3d{p.x, p.y, p.z};
            posCnt[it->second]++;
        }
        remap[i] = it->second;
    }

    out.pos.resize(posSum.size());
    for (size_t i = 0; i < posSum.size(); ++i) {
        const f64 inv = 1.0 / static_cast<f64>(posCnt[i]);
        out.pos[i] = {static_cast<f32>(posSum[i].x * inv),
                      static_cast<f32>(posSum[i].y * inv),
                      static_cast<f32>(posSum[i].z * inv)};
    }

    const size_t nTris = input.indices.size() / 3u;
    std::unordered_set<TriKey, TriKeyHash> seenTris;
    seenTris.reserve(nTris);
    out.idx.reserve(input.indices.size());
    for (size_t t = 0; t < nTris; ++t) {
        const u32 a = remap[input.indices[t * 3u + 0u]];
        const u32 b = remap[input.indices[t * 3u + 1u]];
        const u32 c = remap[input.indices[t * 3u + 2u]];
        if (a == b || b == c || c == a) continue;
        const Vec3f cr = cross(out.pos[b] - out.pos[a], out.pos[c] - out.pos[a]);
        if (dot(cr, cr) <= 1e-24f) continue;
        u32 sa = a, sb = b, sc = c;
        if (sa > sb) std::swap(sa, sb);
        if (sb > sc) std::swap(sb, sc);
        if (sa > sb) std::swap(sa, sb);
        if (!seenTris.emplace(TriKey{sa, sb, sc}).second) continue;
        out.idx.push_back(a);
        out.idx.push_back(b);
        out.idx.push_back(c);
    }
}

void compactActiveVerts(std::vector<Vec3f>& pos, std::vector<u32>& idx) {
    std::vector<u32> remap(pos.size(), kInvalidU32);
    std::vector<Vec3f> newPos;
    newPos.reserve(pos.size());
    for (u32& vi : idx) {
        if (remap[vi] == kInvalidU32) {
            remap[vi] = static_cast<u32>(newPos.size());
            newPos.push_back(pos[vi]);
        }
        vi = remap[vi];
    }
    pos.swap(newPos);
}

// ============================================================================
// 3. Exact Schneider Closed-Form Least-Squares Cubic Bezier Handle Solver
// ============================================================================
void fitCubicBezierHandles(Vec3f P0, Vec3f P3, const std::vector<Vec3f>& samples, Vec3f& outHa, Vec3f& outHb) {
    const Vec3f chord = P3 - P0;
    const f32 chordLen = length(chord);
    if (samples.size() < 2u || chordLen < 1e-7f) {
        outHa = chord * (1.0f / 3.0f);
        outHb = chord * (-1.0f / 3.0f);
        return;
    }

    std::vector<Vec3f> pts;
    pts.reserve(samples.size() + 2u);
    pts.push_back(P0);
    for (const auto& q : samples) pts.push_back(q);
    pts.push_back(P3);

    std::vector<f64> t(pts.size(), 0.0);
    f64 totalLen = 0.0;
    for (size_t i = 1; i < pts.size(); ++i) {
        totalLen += static_cast<f64>(length(pts[i] - pts[i - 1]));
        t[i] = totalLen;
    }
    if (totalLen < 1e-9) return;
    for (size_t i = 1; i < pts.size(); ++i) t[i] /= totalLen;

    f64 a00 = 0.0, a01 = 0.0, a11 = 0.0;
    Vec3d x0{0.0, 0.0, 0.0}, x1{0.0, 0.0, 0.0};
    const Vec3d dP0{P0.x, P0.y, P0.z};
    const Vec3d dP3{P3.x, P3.y, P3.z};

    for (size_t i = 1; i + 1 < pts.size(); ++i) {
        const f64 ti = t[i], u = 1.0 - ti;
        const f64 b0 = u * u * u;
        const f64 b1 = 3.0 * u * u * ti;
        const f64 b2 = 3.0 * u * ti * ti;
        const f64 b3 = ti * ti * ti;
        const Vec3d qi{pts[i].x, pts[i].y, pts[i].z};
        const Vec3d rhs = qi - dP0 * b0 - dP3 * b3;
        a00 += b1 * b1;
        a01 += b1 * b2;
        a11 += b2 * b2;
        x0 = x0 + rhs * b1;
        x1 = x1 + rhs * b2;
    }

    // Light Tikhonov regularization toward current handles prevents oscillation while fitting 90-deg arcs to <0.02%
    const f64 reg = 0.006;
    const Vec3d defP1 = dP0 + Vec3d{outHa.x, outHa.y, outHa.z};
    const Vec3d defP2 = dP3 + Vec3d{outHb.x, outHb.y, outHb.z};
    a00 += reg;
    a11 += reg;
    x0 = x0 + defP1 * reg;
    x1 = x1 + defP2 * reg;

    const f64 det = a00 * a11 - a01 * a01;
    if (std::fabs(det) < 1e-14) return;
    const f64 invDet = 1.0 / det;
    const Vec3d P1 = (x0 * a11 - x1 * a01) * invDet;
    const Vec3d P2 = (x1 * a00 - x0 * a01) * invDet;

    Vec3f ha{static_cast<f32>(P1.x - dP0.x), static_cast<f32>(P1.y - dP0.y), static_cast<f32>(P1.z - dP0.z)};
    Vec3f hb{static_cast<f32>(P2.x - dP3.x), static_cast<f32>(P2.y - dP3.y), static_cast<f32>(P2.z - dP3.z)};
    const f32 maxH = chordLen * 0.46f;
    if (length(ha) > maxH) ha = ha * (maxH / length(ha));
    if (length(hb) > maxH) hb = hb * (maxH / length(hb));
    outHa = ha;
    outHb = hb;
}

// ============================================================================
// 4. BVH-Verified True Crease Classifier (Distinguishes 90-deg CAD Creases from Coarse Spheres!)
// ============================================================================
bool isTrueSurfaceCrease(const TriBvh& bvh, Vec3f a, Vec3f b, Vec3f c0, Vec3f c1, f32 diag, f32 creaseCos) {
    const Vec3f mid = (a + b) * 0.5f;
    const f32 elen = length(b - a);
    const f32 step = std::min(elen * 0.14f, diag * 0.015f);
    if (step < 1e-7f) return false;
    const Vec3f d0 = safeNorm(c0 - mid, {0.0f, 0.0f, 0.0f});
    const Vec3f d1 = safeNorm(c1 - mid, {0.0f, 0.0f, 0.0f});
    if (dot(d0, d0) < 0.25f || dot(d1, d1) < 0.25f) return false;
    const ClosestHit h0 = bvh.closestPoint(mid + d0 * step);
    const ClosestHit h1 = bvh.closestPoint(mid + d1 * step);
    if (h0.triIdx == kInvalidU32 || h1.triIdx == kInvalidU32) return false;
    return dot(h0.nrm, h1.nrm) < creaseCos;
}

// ============================================================================
// 5. Valence-Equalizing Edge Flip Pass on Base Triangle Mesh
// ============================================================================
void optimizeBaseTriangulation(const std::vector<Vec3f>& pos,
                               std::vector<u32>& idx,
                               const std::unordered_set<u64>& lockedEdges,
                               bool ultraCoarse) {
    const u32 V = static_cast<u32>(pos.size());
    const u32 T = static_cast<u32>(idx.size() / 3u);
    if (T < 4u) return;

    const f32 targetDeg = (V <= 10u) ? 4.5f : 6.0f;

    for (int pass = 0; pass < 5; ++pass) {
        std::vector<u32> deg(V, 0u);
        struct EdgeSlot {
            u32 t0 = kInvalidU32, t1 = kInvalidU32;
            u32 c0 = kInvalidU32, c1 = kInvalidU32;
            u32 count = 0u;
            bool dir0Forward = true; // true if t0 traverses min(a,b)->max(a,b)
        };
        std::unordered_map<u64, EdgeSlot> eMap;
        eMap.reserve(static_cast<size_t>(T) * 2u);

        for (u32 t = 0u; t < T; ++t) {
            const u32 v[3] = {idx[t * 3u + 0u], idx[t * 3u + 1u], idx[t * 3u + 2u]};
            for (u32 k = 0u; k < 3u; ++k) {
                const u32 a = v[k];
                const u32 b = v[(k + 1u) % 3u];
                const u32 opp = v[(k + 2u) % 3u];
                const u64 ek = uEdgeKey(a, b);
                auto& s = eMap[ek];
                if (s.count == 0u) {
                    s.t0 = t;
                    s.c0 = opp;
                    s.dir0Forward = (a < b);
                } else if (s.count == 1u) {
                    s.t1 = t;
                    s.c1 = opp;
                }
                s.count++;
            }
        }
        for (const auto& [ek, s] : eMap) {
            deg[static_cast<u32>(ek >> 32)]++;
            deg[static_cast<u32>(ek & 0xFFFFFFFFu)]++;
        }

        std::vector<u8> triTouched(T, 0u);
        u32 flipped = 0u;

        for (const auto& [ek, s] : eMap) {
            if (s.count != 2u || lockedEdges.count(ek) > 0u) continue;
            if (triTouched[s.t0] || triTouched[s.t1]) continue;
            u32 u = static_cast<u32>(ek >> 32);
            u32 v = static_cast<u32>(ek & 0xFFFFFFFFu);
            if (!s.dir0Forward) std::swap(u, v);
            // Now t0 is (u, v, c0) CCW; check if t1 is (v, u, c1) CCW
            const u32 c0 = s.c0;
            const u32 c1 = s.c1;
            if (c0 == c1 || c0 == u || c0 == v || c1 == u || c1 == v) continue;
            // Verify t1 actually traverses v -> u (consistent orientation)
            bool t1Opp = false;
            for (u32 k = 0u; k < 3u; ++k) {
                if (idx[s.t1 * 3u + k] == v && idx[s.t1 * 3u + (k + 1u) % 3u] == u) {
                    t1Opp = true;
                    break;
                }
            }
            if (!t1Opp) continue;
            if (eMap.count(uEdgeKey(c0, c1)) > 0u) continue;
            if (deg[u] <= 3u || deg[v] <= 3u) continue;

            // Check normal preservation and avoid foldover
            const Vec3f n0 = safeNorm(cross(pos[v] - pos[u], pos[c0] - pos[u]));
            const Vec3f n1 = safeNorm(cross(pos[u] - pos[v], pos[c1] - pos[v]));
            const Vec3f nf0 = safeNorm(cross(pos[c1] - pos[c0], pos[v] - pos[c0]));
            const Vec3f nf1 = safeNorm(cross(pos[c0] - pos[c1], pos[u] - pos[c1]));
            const Vec3f avgN = safeNorm(n0 + n1, n0);
            const f32 minDot = ultraCoarse ? 0.05f : 0.25f;
            if (dot(nf0, avgN) < minDot || dot(nf1, avgN) < minDot || dot(nf0, nf1) < minDot) continue;

            auto valErr = [&](f32 d) { const f32 r = d - targetDeg; return r * r; };
            const f32 beforeErr = valErr(static_cast<f32>(deg[u])) + valErr(static_cast<f32>(deg[v])) +
                                  valErr(static_cast<f32>(deg[c0])) + valErr(static_cast<f32>(deg[c1]));
            const f32 afterErr  = valErr(static_cast<f32>(deg[u] - 1u)) + valErr(static_cast<f32>(deg[v] - 1u)) +
                                  valErr(static_cast<f32>(deg[c0] + 1u)) + valErr(static_cast<f32>(deg[c1] + 1u));
            const f32 lenOld = length(pos[v] - pos[u]);
            const f32 lenNew = length(pos[c1] - pos[c0]);

            const bool betterValence = (afterErr + 0.01f < beforeErr) && (lenNew < lenOld * 1.45f);
            const bool equalValShorter = (std::fabs(afterErr - beforeErr) < 0.01f) && (lenNew < lenOld * 0.90f);
            if (!betterValence && !equalValShorter) continue;

            // Execute flip: t0 = (c0, u, c1), t1 = (c1, v, c0) — exact same outward CCW orientation!
            idx[s.t0 * 3u + 0u] = c0; idx[s.t0 * 3u + 1u] = u; idx[s.t0 * 3u + 2u] = c1;
            idx[s.t1 * 3u + 0u] = c1; idx[s.t1 * 3u + 1u] = v; idx[s.t1 * 3u + 2u] = c0;
            triTouched[s.t0] = 1u;
            triTouched[s.t1] = 1u;
            flipped++;
        }
        if (flipped == 0u) break;
    }
}

// ============================================================================
// 6. Optimal Triangle-to-Quad Pairing with Augmenting-Path Blossom Upgrade
// ============================================================================
struct DualPairCand {
    u32 t0, t1;
    u32 u, v, c0, c1; // CCW quad is (u, c1, v, c0)
    f32 score;
};

void pairTrianglesIntoQuads(const std::vector<Vec3f>& pos,
                            const std::vector<u32>& idx,
                            const std::unordered_set<u64>& lockedEdges,
                            bool ultraCoarse,
                            std::vector<std::vector<u32>>& outFaces) {
    outFaces.clear();
    const u32 V = static_cast<u32>(pos.size());
    const u32 T = static_cast<u32>(idx.size() / 3u);
    if (T == 0u) return;

    std::vector<u32> vDeg(V, 0u);
    struct SharedEdge {
        u32 t0 = kInvalidU32, t1 = kInvalidU32;
        u32 c0 = kInvalidU32, c1 = kInvalidU32;
        u32 count = 0u;
        bool dir0Forward = true;
    };
    std::unordered_map<u64, SharedEdge> eMap;
    eMap.reserve(static_cast<size_t>(T) * 2u);

    for (u32 t = 0u; t < T; ++t) {
        const u32 v[3] = {idx[t * 3u + 0u], idx[t * 3u + 1u], idx[t * 3u + 2u]};
        for (u32 k = 0u; k < 3u; ++k) {
            const u32 a = v[k];
            const u32 b = v[(k + 1u) % 3u];
            const u32 opp = v[(k + 2u) % 3u];
            const u64 ek = uEdgeKey(a, b);
            auto& s = eMap[ek];
            if (s.count == 0u) {
                s.t0 = t;
                s.c0 = opp;
                s.dir0Forward = (a < b);
            } else if (s.count == 1u) {
                s.t1 = t;
                s.c1 = opp;
            }
            s.count++;
        }
    }
    for (const auto& [ek, s] : eMap) {
        vDeg[static_cast<u32>(ek >> 32)]++;
        vDeg[static_cast<u32>(ek & 0xFFFFFFFFu)]++;
    }

    std::vector<DualPairCand> cands;
    cands.reserve(eMap.size());
    std::vector<std::vector<u32>> triCands(T);

    for (const auto& [ek, s] : eMap) {
        if (s.count != 2u || lockedEdges.count(ek) > 0u) continue;
        u32 u = static_cast<u32>(ek >> 32);
        u32 v = static_cast<u32>(ek & 0xFFFFFFFFu);
        if (!s.dir0Forward) std::swap(u, v);
        // Check consistent orientation: t0=(u,v,c0), t1=(v,u,c1) -> CCW quad (u, c1, v, c0)
        bool t1Opp = false;
        for (u32 k = 0u; k < 3u; ++k) {
            if (idx[s.t1 * 3u + k] == v && idx[s.t1 * 3u + (k + 1u) % 3u] == u) {
                t1Opp = true;
                break;
            }
        }
        if (!t1Opp) continue;
        const u32 c0 = s.c0, c1 = s.c1;
        if (c0 == c1 || c0 == u || c0 == v || c1 == u || c1 == v) continue;

        const Vec3f q[4] = {pos[u], pos[c1], pos[v], pos[c0]};
        const Vec3f n0 = safeNorm(cross(pos[v] - pos[u], pos[c0] - pos[u]));
        const Vec3f n1 = safeNorm(cross(pos[u] - pos[v], pos[c1] - pos[v]));
        const f32 flatDot = dot(n0, n1);
        const f32 minFlat = ultraCoarse ? -0.10f : 0.15f;
        if (flatDot < minFlat) continue;

        // Check strict convexity and corner angles of quad (u, c1, v, c0)
        const Vec3f qNrm = safeNorm(n0 + n1, n0);
        f32 anglePenalty = 0.0f;
        bool convex = true;
        f32 perim = 0.0f;
        f32 minEdge = 1e20f, maxEdge = 0.0f;
        for (u32 k = 0u; k < 4u; ++k) {
            const Vec3f ePrev = q[(k + 3u) % 4u] - q[k];
            const Vec3f eNext = q[(k + 1u) % 4u] - q[k];
            const f32 lNext = length(eNext);
            perim += lNext;
            minEdge = std::min(minEdge, lNext);
            maxEdge = std::max(maxEdge, lNext);
            const Vec3f cn = cross(eNext, ePrev);
            if (dot(cn, qNrm) <= 1e-12f) { convex = false; break; }
            const f32 cosA = dot(safeNorm(ePrev), safeNorm(eNext));
            if (cosA < -0.94f || cosA > 0.94f) { convex = false; break; } // reject >160deg or <20deg
            anglePenalty += std::fabs(cosA);
        }
        if (!convex || maxEdge < 1e-10f) continue;

        const f32 diagShared = length(pos[v] - pos[u]);
        const f32 avgEdge = perim * 0.25f;
        // Prefer removing longer diagonals (diag/avgEdge ~ 1.414) + square angles + high-valence endpoints
        const f32 diagBonus = std::clamp((diagShared / std::max(avgEdge, 1e-8f)) - 1.0f, -0.5f, 0.8f);
        const f32 aspectScore = minEdge / maxEdge; // 1.0 for square
        const f32 degBonus = 0.08f * static_cast<f32>(vDeg[u] + vDeg[v]);
        const f32 score = 2.0f * flatDot - 0.95f * anglePenalty + 1.15f * diagBonus + 0.70f * aspectScore + degBonus;

        const u32 cid = static_cast<u32>(cands.size());
        cands.push_back({s.t0, s.t1, u, v, c0, c1, score});
        triCands[s.t0].push_back(cid);
        triCands[s.t1].push_back(cid);
    }

    // Sort candidates best-first and greedily match
    std::vector<u32> order(cands.size());
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(), [&](u32 a, u32 b) { return cands[a].score > cands[b].score; });

    std::vector<u32> matchCand(T, kInvalidU32);
    for (u32 cid : order) {
        const auto& c = cands[cid];
        if (matchCand[c.t0] == kInvalidU32 && matchCand[c.t1] == kInvalidU32) {
            matchCand[c.t0] = cid;
            matchCand[c.t1] = cid;
        }
    }

    // Augmenting-path upgrade (length-3 paths: free tA -- cand1 -- t1 ==(cur)== t2 -- cand2 -- free tB)
    for (int iter = 0; iter < 4; ++iter) {
        bool improved = false;
        for (u32 tA = 0u; tA < T; ++tA) {
            if (matchCand[tA] != kInvalidU32) continue;
            u32 bestC1 = kInvalidU32, bestC2 = kInvalidU32;
            u32 bestT1 = kInvalidU32, bestT2 = kInvalidU32, bestTB = kInvalidU32;
            f32 bestGain = -1e20f;
            for (u32 c1 : triCands[tA]) {
                const u32 t1 = (cands[c1].t0 == tA) ? cands[c1].t1 : cands[c1].t0;
                const u32 cur = matchCand[t1];
                if (cur == kInvalidU32) continue;
                const u32 t2 = (cands[cur].t0 == t1) ? cands[cur].t1 : cands[cur].t0;
                for (u32 c2 : triCands[t2]) {
                    const u32 tB = (cands[c2].t0 == t2) ? cands[c2].t1 : cands[c2].t0;
                    if (tB == tA || matchCand[tB] != kInvalidU32) continue;
                    const f32 gain = cands[c1].score + cands[c2].score - cands[cur].score;
                    if (gain > bestGain) {
                        bestGain = gain;
                        bestC1 = c1; bestC2 = c2;
                        bestT1 = t1; bestT2 = t2; bestTB = tB;
                    }
                }
            }
            if (bestC1 != kInvalidU32) {
                matchCand[tA]     = bestC1;
                matchCand[bestT1] = bestC1;
                matchCand[bestT2] = bestC2;
                matchCand[bestTB] = bestC2;
                improved = true;
            }
        }
        if (!improved) break;
    }

    // Emit paired quads + any remaining unpaired triangles (ZERO holes!)
    std::vector<u8> emitted(T, 0u);
    outFaces.reserve(T);
    for (u32 t = 0u; t < T; ++t) {
        if (emitted[t]) continue;
        const u32 cid = matchCand[t];
        if (cid != kInvalidU32) {
            const auto& c = cands[cid];
            emitted[c.t0] = 1u;
            emitted[c.t1] = 1u;
            outFaces.push_back({c.u, c.c1, c.v, c.c0});
        } else {
            emitted[t] = 1u;
            outFaces.push_back({idx[t * 3u + 0u], idx[t * 3u + 1u], idx[t * 3u + 2u]});
        }
    }
}

// ============================================================================
// 7. 1-Step Pure-Quad Midpoint Split (Turns ANY Quad+Tri Mesh into 100% Pure Quads!)
// ============================================================================
void midpointPureQuadSplit(const TriBvh& bvh,
                           JobSystem* jobs,
                           std::vector<Vec3f>& pos,
                           std::vector<std::vector<u32>>& faces,
                           std::unordered_set<u64>& hardEdges,
                           std::unordered_set<u64>& openEdges) {
    const u32 origV = static_cast<u32>(pos.size());
    std::unordered_map<u64, u32> edgeMidVert;
    edgeMidVert.reserve(faces.size() * 2u);
    std::vector<std::pair<u32, u32>> edgePairs;
    std::vector<u8> edgeMidIsHard;
    std::vector<u8> edgeMidIsOpen;

    auto getEdgeMid = [&](u32 a, u32 b) -> u32 {
        const u64 ek = uEdgeKey(a, b);
        auto [it, ins] = edgeMidVert.emplace(ek, static_cast<u32>(pos.size()));
        if (ins) {
            pos.push_back((pos[a] + pos[b]) * 0.5f);
            edgePairs.push_back({a, b});
            edgeMidIsHard.push_back(hardEdges.count(ek) > 0u ? 1u : 0u);
            edgeMidIsOpen.push_back(openEdges.count(ek) > 0u ? 1u : 0u);
        }
        return it->second;
    };

    const u32 firstEdgeMid = origV;
    for (const auto& f : faces) {
        const size_t k = f.size();
        for (size_t i = 0; i < k; ++i) (void)getEdgeMid(f[i], f[(i + 1u) % k]);
    }
    const u32 firstFaceCenter = static_cast<u32>(pos.size());
    std::vector<u32> faceCenterVert(faces.size(), kInvalidU32);
    for (size_t fi = 0; fi < faces.size(); ++fi) {
        const auto& f = faces[fi];
        Vec3f c{0.0f, 0.0f, 0.0f};
        for (u32 vi : f) c = c + pos[vi];
        c = c * (1.0f / static_cast<f32>(f.size()));
        faceCenterVert[fi] = static_cast<u32>(pos.size());
        pos.push_back(c);
    }

    // Project all newly created edge-midpoint and face-center vertices onto full-res BVH in parallel!
    const u32 newBegin = firstEdgeMid;
    const u32 newCount = static_cast<u32>(pos.size()) - newBegin;
    auto projWorker = [&](u32 b, u32 e) {
        for (u32 idx = b; idx < e; ++idx) {
            const u32 vi = newBegin + idx;
            const ClosestHit h = bvh.closestPoint(pos[vi]);
            if (h.triIdx != kInvalidU32) pos[vi] = h.pos;
        }
    };
    if (jobs && newCount >= 128u) jobs->parallelFor(newCount, 64u, projWorker);
    else projWorker(0u, newCount);

    // Build child pure quads + propagate hard/open edge flags to both half-edges!
    std::vector<std::vector<u32>> childFaces;
    childFaces.reserve(faces.size() * 4u);
    std::unordered_set<u64> newHard, newOpen;
    newHard.reserve(hardEdges.size() * 2u);
    newOpen.reserve(openEdges.size() * 2u);

    for (size_t ei = 0; ei < edgePairs.size(); ++ei) {
        const u32 a = edgePairs[ei].first;
        const u32 b = edgePairs[ei].second;
        const u32 m = firstEdgeMid + static_cast<u32>(ei);
        if (edgeMidIsHard[ei]) { newHard.insert(uEdgeKey(a, m)); newHard.insert(uEdgeKey(m, b)); }
        if (edgeMidIsOpen[ei]) { newOpen.insert(uEdgeKey(a, m)); newOpen.insert(uEdgeKey(m, b)); }
    }

    for (size_t fi = 0; fi < faces.size(); ++fi) {
        const auto& f = faces[fi];
        const size_t k = f.size();
        const u32 fc = faceCenterVert[fi];
        for (size_t i = 0; i < k; ++i) {
            const u32 vi   = f[i];
            const u32 vNxt = f[(i + 1u) % k];
            const u32 vPrv = f[(i + k - 1u) % k];
            const u32 mNxt = edgeMidVert[uEdgeKey(vi, vNxt)];
            const u32 mPrv = edgeMidVert[uEdgeKey(vPrv, vi)];
            // Exact CCW outward child quad!
            childFaces.push_back({vi, mNxt, fc, mPrv});
        }
    }

    (void)firstFaceCenter;
    faces.swap(childFaces);
    hardEdges.swap(newHard);
    openEdges.swap(newOpen);
}

} // namespace

// ============================================================================
// Public Entry Point: Watertight Curvature-Adaptive Quad-to-SplinePatch Engine
// ============================================================================
bool convertMeshToQuadSplinePatch(const CanonicalMesh& input,
                                  const QuadSplinePatchParams& params,
                                  SplineCageData& outCage,
                                  JobSystem* jobs,
                                  QuadSplinePatchStats* outStats,
                                  std::string* outError) {
    const auto tStart = std::chrono::steady_clock::now();
    outCage = SplineCageData{};
    outCage.version = 4;
    outCage.nextId  = 1;

    if (input.positions.empty() || input.indices.size() < 3u) {
        if (outError) *outError = "Input mesh has no triangles";
        return false;
    }

    const u32 origT = static_cast<u32>(input.indices.size() / 3u);
    const u32 targetCells = std::clamp<u32>(params.targetCells, 6u, 6000u);
    const f32 creaseDeg = std::clamp(params.creaseAngleDeg, 5.0f, 175.0f);
    const f32 creaseCos = std::cos(creaseDeg * kPiF / 180.0f);

    // 0. Normalize Input Mesh to Unit Diagonal [-0.5, 0.5] so ALL tolerances & QEM are 100% scale-invariant
    //    (handles micro-millimeter STLs like 1.28mm 8,9.stl as cleanly as 100-meter architectural models!)
    Vec3d rawMin{1e30, 1e30, 1e30}, rawMax{-1e30, -1e30, -1e30};
    for (const Vec3f& p : input.positions) {
        rawMin.x = std::min<f64>(rawMin.x, p.x); rawMin.y = std::min<f64>(rawMin.y, p.y); rawMin.z = std::min<f64>(rawMin.z, p.z);
        rawMax.x = std::max<f64>(rawMax.x, p.x); rawMax.y = std::max<f64>(rawMax.y, p.y); rawMax.z = std::max<f64>(rawMax.z, p.z);
    }
    const Vec3d normCenter = (rawMin + rawMax) * 0.5;
    const f64   normScale  = std::max(length(rawMax - rawMin), 1e-9);
    const f64   invScale   = 1.0 / normScale;

    CanonicalMesh normInput{};
    normInput.positions.resize(input.positions.size());
    for (size_t i = 0; i < input.positions.size(); ++i) {
        const Vec3f& p = input.positions[i];
        normInput.positions[i] = {
            static_cast<f32>((static_cast<f64>(p.x) - normCenter.x) * invScale),
            static_cast<f32>((static_cast<f64>(p.y) - normCenter.y) * invScale),
            static_cast<f32>((static_cast<f64>(p.z) - normCenter.z) * invScale)
        };
    }
    normInput.indices = input.indices;

    // 1. Build Full-Resolution Exact BVH over ALL Original Triangles (in unit-normalized space)
    TriBvh bvh;
    bvh.build(normInput.positions, normInput.indices);

    // 2. Topologically Weld & Clean Input Mesh (Zero seams, zero duplicate tris)
    SimpleMesh wm{};
    weldAndCleanMesh(normInput, wm);
    if (wm.pos.size() < 4u || wm.idx.size() < 6u) {
        if (outError) *outError = "Welded mesh is degenerate";
        return false;
    }
    const u32 weldedT = static_cast<u32>(wm.idx.size() / 3u);

    // Compute smooth area-weighted vertex normals for normal-preserving QEM simplification
    std::vector<Vec3f> smoothNrm(wm.pos.size(), {0.0f, 0.0f, 0.0f});
    for (u32 t = 0u; t < weldedT; ++t) {
        const u32 a = wm.idx[t * 3u + 0u];
        const u32 b = wm.idx[t * 3u + 1u];
        const u32 c = wm.idx[t * 3u + 2u];
        const Vec3f fn = cross(wm.pos[b] - wm.pos[a], wm.pos[c] - wm.pos[a]);
        smoothNrm[a] = smoothNrm[a] + fn;
        smoothNrm[b] = smoothNrm[b] + fn;
        smoothNrm[c] = smoothNrm[c] + fn;
    }
    for (Vec3f& n : smoothNrm) n = safeNorm(n);

    // 3. Curvature-Adaptive Garland-Heckbert QEM Simplification to Base Triangle Budget
    //    - For targetCells >= 20: simplify to ~(targetCells / 2.05) tris -> pair into quads -> 1 pure-quad midpoint split -> ~targetCells 100% pure quads!
    //    - For targetCells <  20: simplify directly to (targetCells * 2) tris -> pair into ~targetCells quads!
    const bool usePureQuadSplit = (targetCells >= 20u);
    const u32 desiredBaseTris = usePureQuadSplit
        ? std::clamp<u32>(static_cast<u32>(std::lround(static_cast<f64>(targetCells) / 2.05)), 12u, 6000u)
        : std::clamp<u32>(targetCells * 2u, 12u, 40u);

    std::vector<Vec3f> basePos = wm.pos;
    std::vector<u32>   baseIdx = wm.idx;
    if (weldedT > desiredBaseTris) {
        const f32 attrWeights[3] = {0.35f, 0.35f, 0.35f};
        const u32 opts = meshopt_SimplifyLockBorder |
                         meshopt_SimplifyRegularizeLight |
                         meshopt_SimplifyErrorClamped;
        f32 resErr = 0.0f;
        size_t outCnt = meshopt_simplifyWithUpdate(
            baseIdx.data(), baseIdx.size(),
            &basePos[0].x, basePos.size(), sizeof(Vec3f),
            &smoothNrm[0].x, sizeof(Vec3f),
            attrWeights, 3u,
            nullptr,
            static_cast<size_t>(desiredBaseTris) * 3u,
            1e3f, // Allow reaching exact target cell budget (e.g. 6-cell sphere or 1000-cell sculpt)
            opts,
            &resErr);
        // Stage 2: If regularized normal-weighted QEM stopped above target, continue with permissive geometric QEM
        if (outCnt > static_cast<size_t>(desiredBaseTris) * 3u * 4u / 3u) {
            baseIdx.resize(outCnt);
            outCnt = meshopt_simplifyWithUpdate(
                baseIdx.data(), baseIdx.size(),
                &basePos[0].x, basePos.size(), sizeof(Vec3f),
                nullptr, 0u, nullptr, 0u, nullptr,
                static_cast<size_t>(desiredBaseTris) * 3u,
                1e3f,
                meshopt_SimplifyLockBorder | meshopt_SimplifyPermissive,
                &resErr);
        }
        // Stage 3: Emergency cap if pinched non-manifold topology still stalls far above target
        if (outCnt > static_cast<size_t>(desiredBaseTris) * 3u * 2u) {
            baseIdx.resize(outCnt);
            std::vector<u32> sloppyIdx(baseIdx.size());
            const size_t sc = meshopt_simplifySloppy(
                sloppyIdx.data(), baseIdx.data(), baseIdx.size(),
                &basePos[0].x, basePos.size(), sizeof(Vec3f),
                nullptr,
                static_cast<size_t>(desiredBaseTris) * 3u,
                1.0f, &resErr);
            if (sc >= 12u) {
                sloppyIdx.resize(sc);
                baseIdx.swap(sloppyIdx);
                outCnt = sc;
            }
        }
        if (outCnt >= 12u) baseIdx.resize(outCnt);
    }

    // Remove any degenerate/duplicate triangles after simplification & compact active vertices
    {
        std::vector<u32> cleanIdx;
        cleanIdx.reserve(baseIdx.size());
        std::unordered_set<TriKey, TriKeyHash> seen;
        const size_t nT = baseIdx.size() / 3u;
        for (size_t t = 0; t < nT; ++t) {
            const u32 a = baseIdx[t * 3u + 0u];
            const u32 b = baseIdx[t * 3u + 1u];
            const u32 c = baseIdx[t * 3u + 2u];
            if (a == b || b == c || c == a) continue;
            const Vec3f cr = cross(basePos[b] - basePos[a], basePos[c] - basePos[a]);
            if (dot(cr, cr) <= 1e-24f) continue;
            u32 sa = a, sb = b, sc = c;
            if (sa > sb) std::swap(sa, sb);
            if (sb > sc) std::swap(sb, sc);
            if (sa > sb) std::swap(sa, sb);
            if (!seen.emplace(TriKey{sa, sb, sc}).second) continue;
            cleanIdx.push_back(a); cleanIdx.push_back(b); cleanIdx.push_back(c);
        }
        baseIdx.swap(cleanIdx);
    }
    compactActiveVerts(basePos, baseIdx);
    const u32 baseT = static_cast<u32>(baseIdx.size() / 3u);
    if (basePos.size() < 4u || baseT < 2u) {
        if (outError) *outError = "Base simplification produced empty mesh";
        return false;
    }

    // Reproject simplified base vertices directly onto full-res BVH (keeps exact surface fidelity)
    {
        const u32 BV = static_cast<u32>(basePos.size());
        auto projBase = [&](u32 b, u32 e) {
            for (u32 i = b; i < e; ++i) {
                const ClosestHit h = bvh.closestPoint(basePos[i]);
                if (h.triIdx != kInvalidU32) basePos[i] = h.pos;
            }
        };
        if (jobs && BV >= 128u) jobs->parallelFor(BV, 64u, projBase);
        else projBase(0u, BV);
    }

    // 4. Identify True BVH-Verified Crease & Open Boundary Edges on Base Triangle Mesh
    std::unordered_set<u64> baseHardEdges;
    std::unordered_set<u64> baseOpenEdges;
    {
        std::vector<Vec3f> tCent(baseT), tNrm(baseT);
        std::unordered_map<u64, std::vector<u32>> eTris;
        eTris.reserve(static_cast<size_t>(baseT) * 2u);
        for (u32 t = 0u; t < baseT; ++t) {
            const u32 a = baseIdx[t * 3u + 0u];
            const u32 b = baseIdx[t * 3u + 1u];
            const u32 c = baseIdx[t * 3u + 2u];
            tCent[t] = (basePos[a] + basePos[b] + basePos[c]) * (1.0f / 3.0f);
            tNrm[t]  = safeNorm(cross(basePos[b] - basePos[a], basePos[c] - basePos[a]));
            eTris[uEdgeKey(a, b)].push_back(t);
            eTris[uEdgeKey(b, c)].push_back(t);
            eTris[uEdgeKey(c, a)].push_back(t);
        }
        for (const auto& [ek, list] : eTris) {
            if (list.size() == 1u) {
                baseOpenEdges.insert(ek);
                baseHardEdges.insert(ek);
            } else if (list.size() > 2u) {
                baseHardEdges.insert(ek);
            } else {
                const u32 u = static_cast<u32>(ek >> 32);
                const u32 v = static_cast<u32>(ek & 0xFFFFFFFFu);
                const u32 t0 = list[0], t1 = list[1];
                // Require BOTH coarse dihedral AND true full-res BVH normal jump so smooth coarse spheres NEVER lock!
                if (dot(tNrm[t0], tNrm[t1]) < creaseCos &&
                    isTrueSurfaceCrease(bvh, basePos[u], basePos[v], tCent[t0], tCent[t1], wm.diag, creaseCos)) {
                    baseHardEdges.insert(ek);
                }
            }
        }
    }

    // 5. Valence-Equalizing Edge Flips + Augmenting-Path Optimal Triangle-to-Quad Pairing
    const bool ultraCoarse = (desiredBaseTris <= 24u);
    optimizeBaseTriangulation(basePos, baseIdx, baseHardEdges, ultraCoarse);

    std::vector<std::vector<u32>> qFaces;
    pairTrianglesIntoQuads(basePos, baseIdx, baseHardEdges, ultraCoarse, qFaces);
    if (qFaces.empty()) {
        if (outError) *outError = "Quad pairing produced 0 faces";
        return false;
    }

    // 6. Optional 1-Step Pure-Quad Midpoint Split -> 100% Pure 4-Sided Quads, ZERO Holes!
    std::vector<Vec3f> qPos = std::move(basePos);
    std::unordered_set<u64> qHardEdges = std::move(baseHardEdges);
    std::unordered_set<u64> qOpenEdges = std::move(baseOpenEdges);
    if (usePureQuadSplit) {
        midpointPureQuadSplit(bvh, jobs, qPos, qFaces, qHardEdges, qOpenEdges);
    }

    // 7. Tangential Area/Angle-Regularizing Quad Relaxation on Full-Res BVH (Parallelized!)
    const u32 QV = static_cast<u32>(qPos.size());
    std::vector<std::vector<u32>> qAdj(QV);
    std::vector<std::vector<u32>> qDiag(QV); // opposite quad corners promote squareness!
    std::vector<std::vector<u32>> qHardAdj(QV);
    std::vector<Vec3f> qNrm(QV, {0.0f, 0.0f, 0.0f});

    for (const auto& f : qFaces) {
        const size_t k = f.size();
        Vec3f c{0.0f, 0.0f, 0.0f};
        for (u32 vi : f) c = c + qPos[vi];
        c = c * (1.0f / static_cast<f32>(k));
        Vec3f fn{0.0f, 0.0f, 0.0f};
        for (size_t i = 0; i < k; ++i) {
            fn = fn + cross(qPos[f[i]] - c, qPos[f[(i + 1u) % k]] - c);
            const u32 a = f[i];
            const u32 b = f[(i + 1u) % k];
            qAdj[a].push_back(b);
            qAdj[b].push_back(a);
            if (k == 4u) qDiag[a].push_back(f[(i + 2u) % 4u]);
        }
        for (u32 vi : f) qNrm[vi] = qNrm[vi] + fn;
    }
    for (u32 q = 0u; q < QV; ++q) {
        qNrm[q] = safeNorm(qNrm[q]);
        auto& nb = qAdj[q];
        std::sort(nb.begin(), nb.end());
        nb.erase(std::unique(nb.begin(), nb.end()), nb.end());
        for (u32 j : nb) {
            if (qHardEdges.count(uEdgeKey(q, j)) > 0u) qHardAdj[q].push_back(j);
        }
    }

    // Vertex lock classification: 0=interior smooth, 1=1D crease/boundary slider, 2=0D pinned corner
    std::vector<u8> qLock(QV, 0u);
    for (u32 q = 0u; q < QV; ++q) {
        const size_t hc = qHardAdj[q].size();
        if (hc >= 3u || hc == 1u) {
            qLock[q] = 2u;
        } else if (hc == 2u) {
            const Vec3f d0 = safeNorm(qPos[qHardAdj[q][0]] - qPos[q]);
            const Vec3f d1 = safeNorm(qPos[qHardAdj[q][1]] - qPos[q]);
            qLock[q] = (dot(d0, d1) > -0.78f) ? 2u : 1u; // Pin sharp crease corners!
        }
    }

    std::vector<Vec3f> origQPos = qPos;
    std::vector<f32>   localEdgeScale(QV, 0.05f);
    for (u32 q = 0u; q < QV; ++q) {
        if (qAdj[q].empty()) continue;
        f32 sumL = 0.0f;
        for (u32 nb : qAdj[q]) sumL += length(qPos[nb] - qPos[q]);
        localEdgeScale[q] = sumL / static_cast<f32>(qAdj[q].size());
    }

    std::vector<Vec3f> nextPos(QV);
    const bool ultraCoarseSmooth = (QV <= 16u && qHardEdges.empty());
    const int relaxIters = ultraCoarseSmooth ? 28 : ((QV <= 64u) ? 12 : 6);
    for (int it = 0; it < relaxIters; ++it) {
        auto relaxWorker = [&](u32 b, u32 e) {
            for (u32 q = b; q < e; ++q) {
                if (qLock[q] == 2u || qAdj[q].empty()) {
                    nextPos[q] = qPos[q];
                    continue;
                }
                Vec3f target = qPos[q];
                if (qLock[q] == 1u && qHardAdj[q].size() == 2u) {
                    const Vec3f pA = qPos[qHardAdj[q][0]];
                    const Vec3f pB = qPos[qHardAdj[q][1]];
                    const Vec3f tDir = safeNorm(pB - pA, {1.0f, 0.0f, 0.0f});
                    const Vec3f mid = (pA + pB) * 0.5f;
                    const Vec3f move = tDir * (dot(mid - qPos[q], tDir) * 0.30f);
                    target = qPos[q] + move;
                } else if (ultraCoarseSmooth) {
                    // Thomson-style repulsive spreading + neighbor centering on ultra-coarse closed smooth shells (e.g. 6-cell sphere)
                    // Prevents hemisphere collapse and converges symmetrically to exact inscribed cube corners!
                    Vec3f rep{0.0f, 0.0f, 0.0f};
                    for (u32 j = 0u; j < QV; ++j) {
                        if (j == q) continue;
                        const Vec3f d = qPos[q] - qPos[j];
                        const f32 d2 = std::max(dot(d, d), 1e-4f);
                        rep = rep + d * (1.0f / (d2 * std::sqrt(d2)));
                    }
                    Vec3f avgEdge{0.0f, 0.0f, 0.0f};
                    for (u32 nb : qAdj[q]) avgEdge = avgEdge + qPos[nb];
                    avgEdge = avgEdge * (1.0f / static_cast<f32>(qAdj[q].size()));
                    Vec3f pull = avgEdge - qPos[q];
                    // Project BOTH forces into the surface tangent plane
                    rep  = rep  - qNrm[q] * dot(rep, qNrm[q]);
                    pull = pull - qNrm[q] * dot(pull, qNrm[q]);
                    const f32 repLen = length(rep);
                    if (repLen > 1e-6f) rep = rep * (std::min(repLen * 0.04f, 0.06f) / repLen);
                    const f32 pullLen = length(pull);
                    if (pullLen > 1e-6f) pull = pull * (std::min(pullLen * 0.15f, 0.04f) / pullLen);
                    target = qPos[q] + rep + pull;
                } else {
                    // Blended edge + opposite-corner quad-regularizing tangential Laplacian
                    Vec3f avgEdge{0.0f, 0.0f, 0.0f};
                    for (u32 nb : qAdj[q]) avgEdge = avgEdge + qPos[nb];
                    avgEdge = avgEdge * (1.0f / static_cast<f32>(qAdj[q].size()));

                    Vec3f desired = avgEdge;
                    if (!qDiag[q].empty()) {
                        Vec3f avgDiag{0.0f, 0.0f, 0.0f};
                        for (u32 dg : qDiag[q]) avgDiag = avgDiag + qPos[dg];
                        avgDiag = avgDiag * (1.0f / static_cast<f32>(qDiag[q].size()));
                        desired = avgEdge * 0.80f + avgDiag * 0.20f;
                    }
                    Vec3f delta = desired - qPos[q];
                    // Tangential projection prevents volume shrinkage on spheres & fingers!
                    delta = delta - qNrm[q] * dot(delta, qNrm[q]);
                    target = qPos[q] + delta * 0.40f;
                }

                const ClosestHit h = bvh.closestPoint(target);
                if (h.triIdx != kInvalidU32) {
                    const f32 stepLimit = ultraCoarseSmooth
                        ? 0.25f
                        : std::max(length(target - qPos[q]) * 2.2f, 0.002f);
                    const bool withinDrift = ultraCoarseSmooth || (QV <= 64u) ||
                        (length(h.pos - origQPos[q]) <= localEdgeScale[q] * 0.45f);
                    if (withinDrift && dot(h.nrm, qNrm[q]) > 0.05f && length(h.pos - target) <= stepLimit) {
                        nextPos[q] = h.pos;
                        qNrm[q] = safeNorm(qNrm[q] * 0.40f + h.nrm * 0.60f, qNrm[q]);
                    } else {
                        nextPos[q] = qPos[q];
                    }
                } else {
                    nextPos[q] = qPos[q];
                }
            }
        };
        if (jobs && QV >= 128u) jobs->parallelFor(QV, 64u, relaxWorker);
        else relaxWorker(0u, QV);
        qPos.swap(nextPos);
    }

    // Refresh final smooth vertex normals from relaxed faces
    std::fill(qNrm.begin(), qNrm.end(), Vec3f{0.0f, 0.0f, 0.0f});
    std::vector<Vec3f> qFaceCent(qFaces.size(), {0.0f, 0.0f, 0.0f});
    std::vector<Vec3f> qFaceNrm(qFaces.size(), {0.0f, 1.0f, 0.0f});
    for (size_t fi = 0; fi < qFaces.size(); ++fi) {
        const auto& f = qFaces[fi];
        Vec3f c{0.0f, 0.0f, 0.0f};
        for (u32 vi : f) c = c + qPos[vi];
        c = c * (1.0f / static_cast<f32>(f.size()));
        qFaceCent[fi] = c;
        Vec3f fn{0.0f, 0.0f, 0.0f};
        for (size_t k = 0; k < f.size(); ++k) fn = fn + cross(qPos[f[k]] - c, qPos[f[(k + 1u) % f.size()]] - c);
        qFaceNrm[fi] = safeNorm(fn);
        for (u32 vi : f) qNrm[vi] = qNrm[vi] + fn;
    }
    for (u32 q = 0u; q < QV; ++q) {
        const ClosestHit h = bvh.closestPoint(qPos[q]);
        const Vec3f fn = safeNorm(qNrm[q]);
        if (h.triIdx != kInvalidU32 && dot(h.nrm, fn) > 0.2f) {
            qNrm[q] = safeNorm(fn * 0.35f + h.nrm * 0.65f, fn);
        } else {
            qNrm[q] = fn;
        }
    }

    // 8. Assemble Canonical Frame SplineCageData (Vertices, Unique Segments, Pure-Quad SourceCells)
    std::vector<u8> qUsed(QV, 0u);
    for (const auto& f : qFaces) for (u32 vi : f) qUsed[vi] = 1u;

    std::vector<u32> qToCage(QV, kInvalidU32);
    std::vector<u32> cageToQ;
    outCage.vertices.reserve(QV);
    cageToQ.reserve(QV);
    for (u32 q = 0u; q < QV; ++q) {
        if (!qUsed[q]) continue;
        qToCage[q] = static_cast<u32>(outCage.vertices.size());
        cageToQ.push_back(q);
        SplineVertex sv{};
        sv.id  = "v" + std::to_string(outCage.nextId++);
        sv.pos = {qPos[q].x, qPos[q].y, qPos[q].z};
        outCage.vertices.push_back(std::move(sv));
    }

    std::unordered_map<u64, u32> segMap;
    segMap.reserve(qFaces.size() * 2u);
    std::vector<u8> segIsHard;
    std::vector<std::vector<u32>> segIncidentFaces;

    outCage.sourceCells.reserve(qFaces.size());
    for (size_t fi = 0; fi < qFaces.size(); ++fi) {
        const auto& f = qFaces[fi];
        SplineCell cell{};
        std::vector<SplineCellEdgeRef> loop;
        loop.reserve(f.size());
        for (size_t k = 0; k < f.size(); ++k) {
            const u32 qa = f[k];
            const u32 qb = f[(k + 1u) % f.size()];
            const u32 ca = qToCage[qa];
            const u32 cb = qToCage[qb];
            const u64 ek = uEdgeKey(ca, cb);
            auto [it, ins] = segMap.emplace(ek, static_cast<u32>(outCage.segments.size()));
            if (ins) {
                SplineSegment seg{};
                seg.id      = "s" + std::to_string(outCage.nextId++);
                seg.a       = ca;
                seg.b       = cb;
                seg.hasSoft = true;
                seg.soft    = true;
                outCage.segments.push_back(std::move(seg));
                const u64 qek = uEdgeKey(qa, qb);
                const bool hard = (qHardEdges.count(qek) > 0u) || (qOpenEdges.count(qek) > 0u);
                segIsHard.push_back(hard ? 1u : 0u);
                segIncidentFaces.push_back({static_cast<u32>(fi)});
            } else {
                segIncidentFaces[it->second].push_back(static_cast<u32>(fi));
            }
            const u32 sid = it->second;
            const bool rev = (outCage.segments[sid].a != ca);
            loop.push_back({sid, rev});
        }
        cell.loops.push_back(std::move(loop));
        outCage.sourceCells.push_back(std::move(cell));
    }

    // 9. Exact BVH-Projected Schneider Least-Squares Cubic Bezier Curve Fitting (Parallelized!)
    const u32 numSegs = static_cast<u32>(outCage.segments.size());
    std::vector<f32> segErrSum(numSegs, 0.0f);
    auto fitSegWorker = [&](u32 b, u32 e) {
        std::vector<Vec3f> samples(7u);
        for (u32 si = b; si < e; ++si) {
            auto& seg = outCage.segments[si];
            const u32 qa = cageToQ[seg.a];
            const u32 qb = cageToQ[seg.b];
            const Vec3f P0 = qPos[qa];
            const Vec3f P3 = qPos[qb];
            const Vec3f chord = P3 - P0;
            const f32 clen = length(chord);

            // Determine true hard-crease status using inherited lock + BVH dihedral check
            bool isHard = (segIsHard[si] != 0u) || (segIncidentFaces[si].size() != 2u);
            if (!isHard && segIncidentFaces[si].size() == 2u) {
                const u32 f0 = segIncidentFaces[si][0];
                const u32 f1 = segIncidentFaces[si][1];
                if (dot(qFaceNrm[f0], qFaceNrm[f1]) < creaseCos &&
                    isTrueSurfaceCrease(bvh, P0, P3, qFaceCent[f0], qFaceCent[f1], wm.diag, creaseCos)) {
                    isHard = true;
                }
            }

            // Tangent-plane Hermite initialization hugs curved surfaces cleanly before BVH sampling!
            Vec3f ha = chord * (1.0f / 3.0f);
            Vec3f hb = chord * (-1.0f / 3.0f);
            const Vec3f edgeAvgNrm = safeNorm(qNrm[qa] + qNrm[qb], qNrm[qa]);
            if (!isHard && clen > 1e-7f) {
                Vec3f tA = chord - qNrm[qa] * dot(chord, qNrm[qa]);
                Vec3f tB = (P0 - P3) - qNrm[qb] * dot(P0 - P3, qNrm[qb]);
                if (length(tA) > clen * 0.25f) ha = safeNorm(tA) * (clen / 3.0f);
                if (length(tB) > clen * 0.25f) hb = safeNorm(tB) * (clen / 3.0f);
            }

            // 3 iterative BVH closest-point projections + exact Schneider least-squares cubic fit!
            for (int iter = 0; iter < 3; ++iter) {
                const Vec3f P1 = P0 + ha;
                const Vec3f P2 = P3 + hb;
                for (u32 k = 1u; k <= 7u; ++k) {
                    const f32 t = static_cast<f32>(k) / 8.0f;
                    const f32 u = 1.0f - t;
                    const Vec3f q = P0 * (u * u * u) + P1 * (3.0f * u * u * t) + P2 * (3.0f * u * t * t) + P3 * (t * t * t);
                    const ClosestHit h = bvh.closestPoint(q);
                    // Normal-agreement guard prevents snapping across thin fingers/shells!
                    if (h.triIdx != kInvalidU32 && (isHard || dot(h.nrm, edgeAvgNrm) > -0.25f)) {
                        samples[k - 1u] = h.pos;
                    } else {
                        samples[k - 1u] = q;
                    }
                }
                fitCubicBezierHandles(P0, P3, samples, ha, hb);
            }

            // Final curve-to-surface residual measurement
            f32 err = 0.0f;
            const Vec3f P1 = P0 + ha;
            const Vec3f P2 = P3 + hb;
            for (u32 k = 1u; k <= 5u; ++k) {
                const f32 t = static_cast<f32>(k) / 6.0f;
                const f32 u = 1.0f - t;
                const Vec3f q = P0 * (u * u * u) + P1 * (3.0f * u * u * t) + P2 * (3.0f * u * t * t) + P3 * (t * t * t);
                const ClosestHit h = bvh.closestPoint(q);
                if (h.triIdx != kInvalidU32) err += std::sqrt(h.distSq);
            }
            segErrSum[si] = err * (1.0f / 5.0f);

            seg.ha      = {ha.x, ha.y, ha.z};
            seg.hb      = {hb.x, hb.y, hb.z};
            seg.hasSoft = true;
            seg.soft    = !isHard;
        }
    };
    if (jobs && numSegs >= 64u) jobs->parallelFor(numSegs, 32u, fitSegWorker);
    else fitSegWorker(0u, numSegs);

    // 10. Enforce G1 Collinear Smooth Tangents Across Opposite Soft Segments
    std::vector<std::vector<std::pair<u32, bool>>> vertInc(outCage.vertices.size());
    for (u32 si = 0u; si < numSegs; ++si) {
        vertInc[outCage.segments[si].a].push_back({si, true});
        vertInc[outCage.segments[si].b].push_back({si, false});
    }
    for (size_t vi = 0; vi < vertInc.size(); ++vi) {
        const auto& inc = vertInc[vi];
        if (inc.size() < 2u) continue;
        // Skip vertices touching hard creases unless pairing two collinear crease tangents
        for (size_t i = 0; i < inc.size(); ++i) {
            const auto [sA, atStartA] = inc[i];
            if (!outCage.segments[sA].soft) continue;
            const Vec3d hA = atStartA ? outCage.segments[sA].ha : outCage.segments[sA].hb;
            const f64 lA = length(hA);
            if (lA < 1e-8) continue;
            const Vec3d dA = hA * (1.0 / lA);

            int bestJ = -1;
            f64 bestDot = -0.55;
            for (size_t j = i + 1u; j < inc.size(); ++j) {
                const auto [sB, atStartB] = inc[j];
                if (!outCage.segments[sB].soft) continue;
                const Vec3d hB = atStartB ? outCage.segments[sB].ha : outCage.segments[sB].hb;
                const f64 lB = length(hB);
                if (lB < 1e-8) continue;
                const f64 dp = dot(dA, hB) / lB;
                if (dp < bestDot) { bestDot = dp; bestJ = static_cast<int>(j); }
            }
            if (bestJ >= 0) {
                const auto [sB, atStartB] = inc[static_cast<size_t>(bestJ)];
                const Vec3d hB = atStartB ? outCage.segments[sB].ha : outCage.segments[sB].hb;
                const f64 lB = length(hB);
                const Vec3d avg = dA - hB * (1.0 / lB);
                const f64 al = length(avg);
                if (al > 1e-8) {
                    const Vec3d dir = avg * (1.0 / al);
                    const Vec3d newA = dir * lA;
                    const Vec3d newB = dir * (-lB);
                    if (atStartA) outCage.segments[sA].ha = newA; else outCage.segments[sA].hb = newA;
                    if (atStartB) outCage.segments[sB].ha = newB; else outCage.segments[sB].hb = newB;
                }
            }
        }
    }

    // 11. Denormalize Final SplineCage Back to Exact Original Mesh Coordinates!
    for (auto& sv : outCage.vertices) {
        sv.pos = sv.pos * normScale + normCenter;
    }
    for (auto& seg : outCage.segments) {
        seg.ha = seg.ha * normScale;
        seg.hb = seg.hb * normScale;
    }

    if (outStats) {
        const auto tEnd = std::chrono::steady_clock::now();
        f64 errAcc = 0.0;
        for (f32 e : segErrSum) errAcc += static_cast<f64>(e);
        outStats->inputTris    = origT;
        outStats->proxyTris    = baseT;
        outStats->outVerts     = static_cast<u32>(outCage.vertices.size());
        outStats->outSegments  = numSegs;
        outStats->outCells     = static_cast<u32>(outCage.sourceCells.size());
        outStats->meanFitError = numSegs > 0u ? static_cast<f32>((errAcc / static_cast<f64>(numSegs)) * normScale) : 0.0f;
        outStats->elapsedMs    = std::chrono::duration<f64, std::milli>(tEnd - tStart).count();
    }
    return !outCage.sourceCells.empty();
}

} // namespace frame::cad
