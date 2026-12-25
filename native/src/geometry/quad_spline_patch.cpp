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
// 1. Exact Closest-Point Query on Flat GPU BVH (Identical Math to WGSL/Slang!)
// ============================================================================
struct ClosestHit {
    Vec3f pos{0.0f, 0.0f, 0.0f};
    Vec3f nrm{0.0f, 1.0f, 0.0f};
    f32   distSq = std::numeric_limits<f32>::max();
    u32   triIdx = kInvalidU32;
};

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

ClosestHit queryFlatBvh(const QuadPatchGpuBvh& bvh, Vec3f query) {
    ClosestHit best{};
    if (bvh.nodes.empty()) return best;
    std::array<u32, 64> stack{};
    u32 sp = 0u;
    stack[sp++] = 0u;
    while (sp > 0u) {
        const u32 ni = stack[--sp];
        const GpuBvhNode& nd = bvh.nodes[ni];
        if (pointAabbDistSq(query, {nd.bminX, nd.bminY, nd.bminZ}, {nd.bmaxX, nd.bmaxY, nd.bmaxZ}) >= best.distSq) {
            continue;
        }
        if (nd.count > 0u) {
            for (u32 i = 0u; i < nd.count; ++i) {
                const u32 t = nd.first + i;
                const GpuBvhTri& tr = bvh.tris[t];
                const Vec3f q = closestPointOnTri(query, {tr.ax, tr.ay, tr.az}, {tr.bx, tr.by, tr.bz}, {tr.cx, tr.cy, tr.cz});
                const Vec3f d = q - query;
                const f32 d2 = dot(d, d);
                if (d2 < best.distSq) {
                    best.distSq = d2;
                    best.pos    = q;
                    best.nrm    = {tr.nx, tr.ny, tr.nz};
                    best.triIdx = t;
                }
            }
        } else {
            const u32 c0 = nd.first;
            const u32 c1 = nd.first + 1u;
            const GpuBvhNode& n0 = bvh.nodes[c0];
            const GpuBvhNode& n1 = bvh.nodes[c1];
            const f32 d0 = pointAabbDistSq(query, {n0.bminX, n0.bminY, n0.bminZ}, {n0.bmaxX, n0.bmaxY, n0.bmaxZ});
            const f32 d1 = pointAabbDistSq(query, {n1.bminX, n1.bminY, n1.bminZ}, {n1.bmaxX, n1.bmaxY, n1.bmaxZ});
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
    f32 diag = 1.0f;
};

bool allIndicesValid(const CanonicalMesh& input) {
    const size_t vc = input.positions.size();
    const size_t usable = (input.indices.size() / 3u) * 3u;
    for (size_t i = 0u; i < usable; ++i) {
        if (input.indices[i] >= vc) return false;
    }
    return true;
}

void weldNormalizedMesh(const CanonicalMesh& input, Vec3d normCenter, f64 normScale, SimpleMesh& out) {
    out.pos.clear();
    out.idx.clear();
    if (input.positions.empty() || input.indices.size() < 3u || !allIndicesValid(input)) return;

    const f64 invScale = 1.0 / std::max(normScale, 1e-9);
    out.diag = 1.0f;

    const f64 invEps = 1.0 / 1e-5; // Exact scale-invariant weld in unit-diagonal space!
    std::unordered_map<SpatialKey, u32, SpatialKeyHash> weldMap;
    weldMap.reserve(input.positions.size());
    std::vector<u32> remap(input.positions.size(), 0u);
    std::vector<Vec3d> posSum;
    std::vector<u32>   posCnt;
    posSum.reserve(input.positions.size());
    posCnt.reserve(input.positions.size());

    for (size_t i = 0; i < input.positions.size(); ++i) {
        const Vec3f& p = input.positions[i];
        const f64 nx = (static_cast<f64>(p.x) - normCenter.x) * invScale;
        const f64 ny = (static_cast<f64>(p.y) - normCenter.y) * invScale;
        const f64 nz = (static_cast<f64>(p.z) - normCenter.z) * invScale;
        const SpatialKey key{
            static_cast<i64>(std::llround(nx * invEps)),
            static_cast<i64>(std::llround(ny * invEps)),
            static_cast<i64>(std::llround(nz * invEps)),
        };
        auto [it, ins] = weldMap.emplace(key, static_cast<u32>(posSum.size()));
        if (ins) {
            posSum.push_back({nx, ny, nz});
            posCnt.push_back(1u);
        } else {
            posSum[it->second] = posSum[it->second] + Vec3d{nx, ny, nz};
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
void fitCubicBezierHandles(Vec3f P0, Vec3f P3, const std::array<Vec3f, 7>& samples, Vec3f& outHa, Vec3f& outHb) {
    const Vec3f chord = P3 - P0;
    const f32 chordLen = length(chord);
    if (chordLen < 1e-7f) {
        outHa = chord * (1.0f / 3.0f);
        outHb = chord * (-1.0f / 3.0f);
        return;
    }

    std::array<Vec3f, 9> pts{};
    pts[0] = P0;
    for (u32 i = 0u; i < 7u; ++i) pts[i + 1u] = samples[i];
    pts[8] = P3;

    std::array<f32, 9> t{};
    f32 totalLen = 0.0f;
    for (u32 i = 1u; i < 9u; ++i) {
        totalLen += length(pts[i] - pts[i - 1u]);
        t[i] = totalLen;
    }
    if (totalLen < 1e-7f) return;
    const f32 invTot = 1.0f / totalLen;
    for (u32 i = 1u; i < 9u; ++i) t[i] *= invTot;

    f32 a00 = 0.0f, a01 = 0.0f, a11 = 0.0f;
    Vec3f x0{0.0f, 0.0f, 0.0f}, x1{0.0f, 0.0f, 0.0f};
    for (u32 i = 1u; i < 8u; ++i) {
        const f32 ti = t[i], u = 1.0f - ti;
        const f32 b0 = u * u * u;
        const f32 b1 = 3.0f * u * u * ti;
        const f32 b2 = 3.0f * u * ti * ti;
        const f32 b3 = ti * ti * ti;
        const Vec3f rhs = pts[i] - P0 * b0 - P3 * b3;
        a00 += b1 * b1;
        a01 += b1 * b2;
        a11 += b2 * b2;
        x0 = x0 + rhs * b1;
        x1 = x1 + rhs * b2;
    }

    const f32 reg = 0.006f;
    const Vec3f defP1 = P0 + outHa;
    const Vec3f defP2 = P3 + outHb;
    a00 += reg;
    a11 += reg;
    x0 = x0 + defP1 * reg;
    x1 = x1 + defP2 * reg;

    const f32 det = a00 * a11 - a01 * a01;
    if (std::fabs(det) < 1e-10f) return;
    const f32 invDet = 1.0f / det;
    const Vec3f P1 = (x0 * a11 - x1 * a01) * invDet;
    const Vec3f P2 = (x1 * a00 - x0 * a01) * invDet;

    Vec3f ha = P1 - P0;
    Vec3f hb = P2 - P3;
    const f32 maxH = chordLen * 0.46f;
    if (length(ha) > maxH) ha = ha * (maxH / length(ha));
    if (length(hb) > maxH) hb = hb * (maxH / length(hb));
    outHa = ha;
    outHb = hb;
}

bool isTrueSurfaceCrease(const QuadPatchGpuBvh& bvh, Vec3f a, Vec3f b, Vec3f c0, Vec3f c1, f32 creaseCos) {
    const Vec3f mid = (a + b) * 0.5f;
    const f32 elen = length(b - a);
    const f32 step = std::min(elen * 0.14f, 0.015f);
    if (step < 1e-7f) return false;
    const Vec3f d0 = safeNorm(c0 - mid, {0.0f, 0.0f, 0.0f});
    const Vec3f d1 = safeNorm(c1 - mid, {0.0f, 0.0f, 0.0f});
    if (dot(d0, d0) < 0.25f || dot(d1, d1) < 0.25f) return false;
    const ClosestHit h0 = queryFlatBvh(bvh, mid + d0 * step);
    const ClosestHit h1 = queryFlatBvh(bvh, mid + d1 * step);
    if (h0.triIdx == kInvalidU32 || h1.triIdx == kInvalidU32) return false;
    return dot(h0.nrm, h1.nrm) < creaseCos;
}

// ============================================================================
// 4. Valence-Equalizing Edge Flips + Augmenting-Path Quad Pairing + Pure-Quad Split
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
            bool dir0Forward = true;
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
            const u32 c0 = s.c0;
            const u32 c1 = s.c1;
            if (c0 == c1 || c0 == u || c0 == v || c1 == u || c1 == v) continue;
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

            idx[s.t0 * 3u + 0u] = c0; idx[s.t0 * 3u + 1u] = u; idx[s.t0 * 3u + 2u] = c1;
            idx[s.t1 * 3u + 0u] = c1; idx[s.t1 * 3u + 1u] = v; idx[s.t1 * 3u + 2u] = c0;
            triTouched[s.t0] = 1u;
            triTouched[s.t1] = 1u;
            flipped++;
        }
        if (flipped == 0u) break;
    }
}

struct DualPairCand {
    u32 t0, t1;
    u32 u, v, c0, c1;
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
            if (cosA < -0.94f || cosA > 0.94f) { convex = false; break; }
            anglePenalty += std::fabs(cosA);
        }
        if (!convex || maxEdge < 1e-10f) continue;

        const f32 diagShared = length(pos[v] - pos[u]);
        const f32 avgEdge = perim * 0.25f;
        const f32 diagBonus = std::clamp((diagShared / std::max(avgEdge, 1e-8f)) - 1.0f, -0.5f, 0.8f);
        const f32 aspectScore = minEdge / maxEdge;
        const f32 degBonus = 0.08f * static_cast<f32>(vDeg[u] + vDeg[v]);
        const f32 score = 2.0f * flatDot - 0.95f * anglePenalty + 1.15f * diagBonus + 0.70f * aspectScore + degBonus;

        const u32 cid = static_cast<u32>(cands.size());
        cands.push_back({s.t0, s.t1, u, v, c0, c1, score});
        triCands[s.t0].push_back(cid);
        triCands[s.t1].push_back(cid);
    }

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

void midpointPureQuadSplit(const QuadPatchGpuBvh& bvh,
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
    std::vector<u32> faceCenterVert(faces.size(), kInvalidU32);
    for (size_t fi = 0; fi < faces.size(); ++fi) {
        const auto& f = faces[fi];
        Vec3f c{0.0f, 0.0f, 0.0f};
        for (u32 vi : f) c = c + pos[vi];
        c = c * (1.0f / static_cast<f32>(f.size()));
        faceCenterVert[fi] = static_cast<u32>(pos.size());
        pos.push_back(c);
    }

    const u32 newCount = static_cast<u32>(pos.size()) - firstEdgeMid;
    auto projWorker = [&](u32 b, u32 e) {
        for (u32 idx = b; idx < e; ++idx) {
            const u32 vi = firstEdgeMid + idx;
            const ClosestHit h = queryFlatBvh(bvh, pos[vi]);
            if (h.triIdx != kInvalidU32) pos[vi] = h.pos;
        }
    };
    if (jobs && newCount >= 128u) jobs->parallelFor(newCount, 64u, projWorker);
    else projWorker(0u, newCount);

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
            childFaces.push_back({vi, mNxt, fc, mPrv});
        }
    }

    faces.swap(childFaces);
    hardEdges.swap(newHard);
    openEdges.swap(newOpen);
}

} // namespace

namespace {

bool allPositionsFinite(const CanonicalMesh& mesh) {
    for (const Vec3f& p : mesh.positions) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
    }
    return true;
}

} // namespace

// ============================================================================
// Stage 1A: Build Unit-Normalized Flat GPU BVH (Cacheable Per Mesh Revision!)
// ============================================================================
bool buildQuadPatchGpuBvh(const CanonicalMesh& input, QuadPatchGpuBvh& outBvh, std::string* outError) {
    outBvh = QuadPatchGpuBvh{};
    if (input.positions.empty() || input.indices.size() < 3u) {
        if (outError) *outError = "Input mesh has no triangles";
        return false;
    }
    if (!allPositionsFinite(input)) {
        if (outError) *outError = "Input mesh contains non-finite vertex positions";
        return false;
    }
    if (!allIndicesValid(input)) {
        if (outError) *outError = "Input mesh has out-of-range triangle indices";
        return false;
    }

    Vec3d rawMin{1e30, 1e30, 1e30}, rawMax{-1e30, -1e30, -1e30};
    for (const Vec3f& p : input.positions) {
        rawMin.x = std::min<f64>(rawMin.x, p.x); rawMin.y = std::min<f64>(rawMin.y, p.y); rawMin.z = std::min<f64>(rawMin.z, p.z);
        rawMax.x = std::max<f64>(rawMax.x, p.x); rawMax.y = std::max<f64>(rawMax.y, p.y); rawMax.z = std::max<f64>(rawMax.z, p.z);
    }
    outBvh.normCenter = (rawMin + rawMax) * 0.5;
    outBvh.normScale  = std::max(length(rawMax - rawMin), 1e-9);
    const f64 invScale = 1.0 / outBvh.normScale;

    const u32 nTris = static_cast<u32>(input.indices.size() / 3u);
    outBvh.origTris = nTris;

    std::vector<Vec3f> nPos(input.positions.size());
    for (size_t i = 0; i < input.positions.size(); ++i) {
        const Vec3f& p = input.positions[i];
        nPos[i] = {
            static_cast<f32>((static_cast<f64>(p.x) - outBvh.normCenter.x) * invScale),
            static_cast<f32>((static_cast<f64>(p.y) - outBvh.normCenter.y) * invScale),
            static_cast<f32>((static_cast<f64>(p.z) - outBvh.normCenter.z) * invScale)
        };
    }

    std::vector<u32>   triOrder(nTris);
    std::vector<Vec3f> triCent(nTris);
    std::vector<Vec3f> triNrm(nTris);
    for (u32 t = 0u; t < nTris; ++t) {
        triOrder[t] = t;
        const Vec3f a = nPos[input.indices[t * 3u + 0u]];
        const Vec3f b = nPos[input.indices[t * 3u + 1u]];
        const Vec3f c = nPos[input.indices[t * 3u + 2u]];
        triCent[t] = (a + b + c) * (1.0f / 3.0f);
        triNrm[t]  = safeNorm(cross(b - a, c - a));
    }

    outBvh.nodes.clear();
    outBvh.nodes.reserve(static_cast<size_t>(nTris) / 2u + 32u);
    outBvh.nodes.push_back(GpuBvhNode{});

    auto buildInto = [&](auto& self, u32 nodeIdx, u32 begin, u32 end) -> void {
        Vec3f bmin{1e20f, 1e20f, 1e20f}, bmax{-1e20f, -1e20f, -1e20f};
        Vec3f cmin{1e20f, 1e20f, 1e20f}, cmax{-1e20f, -1e20f, -1e20f};
        for (u32 i = begin; i < end; ++i) {
            const u32 t = triOrder[i];
            for (u32 k = 0u; k < 3u; ++k) {
                const Vec3f p = nPos[input.indices[t * 3u + k]];
                bmin.x = std::min(bmin.x, p.x); bmin.y = std::min(bmin.y, p.y); bmin.z = std::min(bmin.z, p.z);
                bmax.x = std::max(bmax.x, p.x); bmax.y = std::max(bmax.y, p.y); bmax.z = std::max(bmax.z, p.z);
            }
            const Vec3f c = triCent[t];
            cmin.x = std::min(cmin.x, c.x); cmin.y = std::min(cmin.y, c.y); cmin.z = std::min(cmin.z, c.z);
            cmax.x = std::max(cmax.x, c.x); cmax.y = std::max(cmax.y, c.y); cmax.z = std::max(cmax.z, c.z);
        }
        outBvh.nodes[nodeIdx].bminX = bmin.x; outBvh.nodes[nodeIdx].bminY = bmin.y; outBvh.nodes[nodeIdx].bminZ = bmin.z;
        outBvh.nodes[nodeIdx].bmaxX = bmax.x; outBvh.nodes[nodeIdx].bmaxY = bmax.y; outBvh.nodes[nodeIdx].bmaxZ = bmax.z;

        const u32 cnt = end - begin;
        if (cnt <= 8u) {
            outBvh.nodes[nodeIdx].first = begin;
            outBvh.nodes[nodeIdx].count = cnt;
            return;
        }

        const Vec3f ext = cmax - cmin;
        int axis = 0;
        if (ext.y > ext.x && ext.y >= ext.z) axis = 1;
        else if (ext.z > ext.x && ext.z > ext.y) axis = 2;

        const u32 mid = begin + cnt / 2u;
        std::nth_element(triOrder.begin() + begin, triOrder.begin() + mid, triOrder.begin() + end,
                         [&](u32 a, u32 b) {
                             const Vec3f ca = triCent[a], cb = triCent[b];
                             if (axis == 0) return ca.x < cb.x;
                             if (axis == 1) return ca.y < cb.y;
                             return ca.z < cb.z;
                         });

        const u32 childBase = static_cast<u32>(outBvh.nodes.size());
        outBvh.nodes[nodeIdx].first = childBase;
        outBvh.nodes[nodeIdx].count = 0u;
        outBvh.nodes.push_back(GpuBvhNode{});
        outBvh.nodes.push_back(GpuBvhNode{});
        self(self, childBase, begin, mid);
        self(self, childBase + 1u, mid, end);
    };
    buildInto(buildInto, 0u, 0u, nTris);

    // Pre-order GPU triangles directly in leaf order (zero indirection on GPU!)
    outBvh.tris.resize(nTris);
    for (u32 i = 0u; i < nTris; ++i) {
        const u32 t = triOrder[i];
        const Vec3f a = nPos[input.indices[t * 3u + 0u]];
        const Vec3f b = nPos[input.indices[t * 3u + 1u]];
        const Vec3f c = nPos[input.indices[t * 3u + 2u]];
        const Vec3f n = triNrm[t];
        outBvh.tris[i] = {a.x, a.y, a.z, n.x, b.x, b.y, b.z, n.y, c.x, c.y, c.z, n.z};
    }
    static std::atomic<u64> sNextQuadPatchBvhGen{1ull};
    outBvh.generationId = sNextQuadPatchBvhGen.fetch_add(1ull, std::memory_order_relaxed);
    return true;
}

// ============================================================================
// Stage 1B: Curvature-Adaptive Quad Topology -> GPU Storage Buffers
// ============================================================================
bool buildQuadPatchGpuTopo(const CanonicalMesh& input,
                           const QuadPatchGpuBvh& bvh,
                           const QuadSplinePatchParams& params,
                           QuadPatchGpuTopo& outTopo,
                           JobSystem* jobs,
                           std::string* outError) {
    outTopo = QuadPatchGpuTopo{};
    outTopo.normCenter = bvh.normCenter;
    outTopo.normScale  = bvh.normScale;
    outTopo.inputTris  = bvh.origTris;

    const u32 targetCells = std::clamp<u32>(params.targetCells, 6u, 6000u);
    if (!std::isfinite(params.creaseAngleDeg)) {
        if (outError) *outError = "Non-finite creaseAngleDeg";
        return false;
    }
    const f32 creaseDeg   = std::clamp(params.creaseAngleDeg, 5.0f, 175.0f);
    const f32 creaseCos   = std::cos(creaseDeg * kPiF / 180.0f);

    SimpleMesh wm{};
    weldNormalizedMesh(input, bvh.normCenter, bvh.normScale, wm);
    if (wm.pos.size() < 4u || wm.idx.size() < 6u) {
        if (outError) *outError = "Welded mesh is degenerate";
        return false;
    }
    const u32 weldedT = static_cast<u32>(wm.idx.size() / 3u);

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
            1e3f,
            opts,
            &resErr);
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
    outTopo.proxyTris = baseT;
    if (basePos.size() < 4u || baseT < 2u) {
        if (outError) *outError = "Base simplification produced empty mesh";
        return false;
    }

    {
        const u32 BV = static_cast<u32>(basePos.size());
        auto projBase = [&](u32 b, u32 e) {
            for (u32 i = b; i < e; ++i) {
                const ClosestHit h = queryFlatBvh(bvh, basePos[i]);
                if (h.triIdx != kInvalidU32) basePos[i] = h.pos;
            }
        };
        if (jobs && BV >= 128u) jobs->parallelFor(BV, 64u, projBase);
        else projBase(0u, BV);
    }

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
                if (dot(tNrm[t0], tNrm[t1]) < creaseCos &&
                    isTrueSurfaceCrease(bvh, basePos[u], basePos[v], tCent[t0], tCent[t1], creaseCos)) {
                    baseHardEdges.insert(ek);
                }
            }
        }
    }

    const bool ultraCoarse = (desiredBaseTris <= 24u);
    optimizeBaseTriangulation(basePos, baseIdx, baseHardEdges, ultraCoarse);

    std::vector<std::vector<u32>> qFaces;
    pairTrianglesIntoQuads(basePos, baseIdx, baseHardEdges, ultraCoarse, qFaces);
    if (qFaces.empty()) {
        if (outError) *outError = "Quad pairing produced 0 faces";
        return false;
    }

    std::vector<Vec3f> qPos = std::move(basePos);
    std::unordered_set<u64> qHardEdges = std::move(baseHardEdges);
    std::unordered_set<u64> qOpenEdges = std::move(baseOpenEdges);
    const bool hasNonQuadFace = std::any_of(qFaces.begin(), qFaces.end(),
        [](const std::vector<u32>& f) { return f.size() != 4u; });
    if (usePureQuadSplit || hasNonQuadFace) {
        midpointPureQuadSplit(bvh, jobs, qPos, qFaces, qHardEdges, qOpenEdges);
    }

    // Compact only vertices used by qFaces so QV matches SplineCageData vertices 1:1!
    std::vector<u32> oldToNew(qPos.size(), kInvalidU32);
    std::vector<Vec3f> usedPos;
    usedPos.reserve(qPos.size());
    for (auto& f : qFaces) {
        for (u32& vi : f) {
            if (oldToNew[vi] == kInvalidU32) {
                oldToNew[vi] = static_cast<u32>(usedPos.size());
                usedPos.push_back(qPos[vi]);
            }
            vi = oldToNew[vi];
        }
    }
    auto remapEdgeSet = [&](std::unordered_set<u64>& s) {
        std::unordered_set<u64> out;
        out.reserve(s.size());
        for (u64 ek : s) {
            const u32 a = static_cast<u32>(ek >> 32);
            const u32 b = static_cast<u32>(ek & 0xFFFFFFFFu);
            if (a < oldToNew.size() && b < oldToNew.size() &&
                oldToNew[a] != kInvalidU32 && oldToNew[b] != kInvalidU32) {
                out.insert(uEdgeKey(oldToNew[a], oldToNew[b]));
            }
        }
        s.swap(out);
    };
    remapEdgeSet(qHardEdges);
    remapEdgeSet(qOpenEdges);
    qPos.swap(usedPos);

    const u32 QV = static_cast<u32>(qPos.size());
    std::vector<std::vector<u32>> qAdj(QV), qDiag(QV), qHardAdj(QV);
    std::vector<Vec3f> qNrm(QV, {0.0f, 0.0f, 0.0f});
    std::vector<Vec3f> qFaceCent(qFaces.size(), {0.0f, 0.0f, 0.0f});
    std::vector<Vec3f> qFaceNrm(qFaces.size(), {0.0f, 1.0f, 0.0f});

    for (size_t fi = 0; fi < qFaces.size(); ++fi) {
        const auto& f = qFaces[fi];
        const size_t k = f.size();
        Vec3f c{0.0f, 0.0f, 0.0f};
        for (u32 vi : f) c = c + qPos[vi];
        c = c * (1.0f / static_cast<f32>(k));
        qFaceCent[fi] = c;
        Vec3f fn{0.0f, 0.0f, 0.0f};
        for (size_t i = 0; i < k; ++i) {
            fn = fn + cross(qPos[f[i]] - c, qPos[f[(i + 1u) % k]] - c);
            const u32 a = f[i], b = f[(i + 1u) % k];
            qAdj[a].push_back(b);
            qAdj[b].push_back(a);
            if (k == 4u) qDiag[a].push_back(f[(i + 2u) % 4u]);
        }
        qFaceNrm[fi] = safeNorm(fn);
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

    // Build unique segments and face loops
    std::unordered_map<u64, u32> segMap;
    segMap.reserve(qFaces.size() * 2u);
    std::vector<std::vector<u32>> segIncidentFaces;
    outTopo.faceLoops.resize(qFaces.size());

    for (size_t fi = 0; fi < qFaces.size(); ++fi) {
        const auto& f = qFaces[fi];
        auto& loop = outTopo.faceLoops[fi];
        loop.reserve(f.size());
        for (size_t k = 0; k < f.size(); ++k) {
            const u32 a = f[k], b = f[(k + 1u) % f.size()];
            const u64 ek = uEdgeKey(a, b);
            auto [it, ins] = segMap.emplace(ek, static_cast<u32>(outTopo.segs.size()));
            if (ins) {
                const bool hard = (qHardEdges.count(ek) > 0u) || (qOpenEdges.count(ek) > 0u);
                outTopo.segs.push_back({a, b, hard ? 1u : 0u, 0u});
                segIncidentFaces.push_back({static_cast<u32>(fi)});
            } else {
                segIncidentFaces[it->second].push_back(static_cast<u32>(fi));
            }
            const u32 sid = it->second;
            const bool rev = (outTopo.segs[sid].a != a);
            loop.push_back({sid, rev});
        }
    }

    // Finalize segment hard flags using true BVH dihedral check
    for (size_t si = 0; si < outTopo.segs.size(); ++si) {
        auto& sg = outTopo.segs[si];
        if (sg.isHard != 0u || segIncidentFaces[si].size() != 2u) {
            sg.isHard = 1u;
            continue;
        }
        const u32 f0 = segIncidentFaces[si][0];
        const u32 f1 = segIncidentFaces[si][1];
        if (dot(qFaceNrm[f0], qFaceNrm[f1]) < creaseCos &&
            isTrueSurfaceCrease(bvh, qPos[sg.a], qPos[sg.b], qFaceCent[f0], qFaceCent[f1], creaseCos)) {
            sg.isHard = 1u;
        }
    }

    // Pack flat CSR vertex adjacency & incident segment lists for GPU compute shaders
    std::vector<std::vector<u32>> vertInc(QV);
    for (u32 si = 0u; si < static_cast<u32>(outTopo.segs.size()); ++si) {
        vertInc[outTopo.segs[si].a].push_back((si << 1u) | 1u);
        vertInc[outTopo.segs[si].b].push_back((si << 1u) | 0u);
    }

    outTopo.posScale.resize(QV);
    outTopo.nrmLock.resize(QV);
    outTopo.origPos.resize(QV);
    outTopo.vertTopo.resize(QV);
    outTopo.vertHard.resize(QV);
    outTopo.vertIncCount.resize(QV);

    for (u32 q = 0u; q < QV; ++q) {
        f32 sumL = 0.0f;
        for (u32 nb : qAdj[q]) sumL += length(qPos[nb] - qPos[q]);
        const f32 edgeScale = qAdj[q].empty() ? 0.05f : (sumL / static_cast<f32>(qAdj[q].size()));

        u32 lockType = 0u;
        u32 h0 = kInvalidU32, h1 = kInvalidU32;
        const size_t hc = qHardAdj[q].size();
        if (hc >= 3u || hc == 1u) {
            lockType = 2u;
        } else if (hc == 2u) {
            h0 = qHardAdj[q][0];
            h1 = qHardAdj[q][1];
            const Vec3f d0 = safeNorm(qPos[h0] - qPos[q]);
            const Vec3f d1 = safeNorm(qPos[h1] - qPos[q]);
            lockType = (dot(d0, d1) > -0.78f) ? 2u : 1u;
        }

        outTopo.posScale[q] = {qPos[q].x, qPos[q].y, qPos[q].z, edgeScale};
        outTopo.nrmLock[q]  = {qNrm[q].x, qNrm[q].y, qNrm[q].z, static_cast<f32>(lockType)};
        outTopo.origPos[q]  = {qPos[q].x, qPos[q].y, qPos[q].z, 0.0f};

        const u32 aStart = static_cast<u32>(outTopo.adjData.size());
        outTopo.adjData.insert(outTopo.adjData.end(), qAdj[q].begin(), qAdj[q].end());
        const u32 dStart = static_cast<u32>(outTopo.diagData.size());
        outTopo.diagData.insert(outTopo.diagData.end(), qDiag[q].begin(), qDiag[q].end());
        const u32 iStart = static_cast<u32>(outTopo.incSegData.size());
        outTopo.incSegData.insert(outTopo.incSegData.end(), vertInc[q].begin(), vertInc[q].end());

        outTopo.vertTopo[q]     = {aStart, static_cast<u32>(qAdj[q].size()), dStart, static_cast<u32>(qDiag[q].size())};
        outTopo.vertHard[q]     = {h0, h1, lockType, iStart};
        outTopo.vertIncCount[q] = static_cast<u32>(vertInc[q].size());
    }

    outTopo.ultraCoarseSmooth = (QV <= 16u && qHardEdges.empty());
    outTopo.relaxIters        = outTopo.ultraCoarseSmooth ? 28u : ((QV <= 64u) ? 12u : 6u);
    return true;
}

// ============================================================================
// Stage 2 (CPU Reference Solver — Bit-Identical Logic to WGSL & Slang GPU Shaders)
// ============================================================================
void solveQuadPatchCpu(const QuadPatchGpuBvh& bvh,
                       const QuadPatchGpuTopo& topo,
                       JobSystem* jobs,
                       std::vector<Vec4f>& outRelaxedPos,
                       std::vector<Vec4f>& outSegHandles) {
    const u32 QV = static_cast<u32>(topo.posScale.size());
    const u32 numSegs = static_cast<u32>(topo.segs.size());
    std::vector<Vec4f> curPos = topo.posScale;
    std::vector<Vec4f> curNrm = topo.nrmLock;
    std::vector<Vec4f> nxtPos(QV);
    std::vector<Vec4f> nxtNrm(QV);

    // Pass 1: Tangential quad relaxation + full-res BVH projection
    for (u32 it = 0u; it < topo.relaxIters; ++it) {
        auto relaxWorker = [&](u32 b, u32 e) {
            for (u32 q = b; q < e; ++q) {
                const Vec3f pq{curPos[q].x, curPos[q].y, curPos[q].z};
                const f32 edgeScale = curPos[q].w;
                const Vec3f nq{curNrm[q].x, curNrm[q].y, curNrm[q].z};
                const auto& vt = topo.vertTopo[q];
                const auto& vh = topo.vertHard[q];
                if (vh.lockType == 2u || vt.adjCount == 0u) {
                    nxtPos[q] = curPos[q];
                    nxtNrm[q] = curNrm[q];
                    continue;
                }
                Vec3f target = pq;
                if (vh.lockType == 1u && vh.hardNb0 < QV && vh.hardNb1 < QV) {
                    const Vec3f pA{curPos[vh.hardNb0].x, curPos[vh.hardNb0].y, curPos[vh.hardNb0].z};
                    const Vec3f pB{curPos[vh.hardNb1].x, curPos[vh.hardNb1].y, curPos[vh.hardNb1].z};
                    const Vec3f tDir = safeNorm(pB - pA, {1.0f, 0.0f, 0.0f});
                    const Vec3f mid  = (pA + pB) * 0.5f;
                    target = pq + tDir * (dot(mid - pq, tDir) * 0.30f);
                } else if (topo.ultraCoarseSmooth) {
                    Vec3f rep{0.0f, 0.0f, 0.0f};
                    for (u32 j = 0u; j < QV; ++j) {
                        if (j == q) continue;
                        const Vec3f d = pq - Vec3f{curPos[j].x, curPos[j].y, curPos[j].z};
                        const f32 d2 = std::max(dot(d, d), 1e-4f);
                        rep = rep + d * (1.0f / (d2 * std::sqrt(d2)));
                    }
                    Vec3f avgEdge{0.0f, 0.0f, 0.0f};
                    for (u32 k = 0u; k < vt.adjCount; ++k) {
                        const u32 nb = topo.adjData[vt.adjStart + k];
                        avgEdge = avgEdge + Vec3f{curPos[nb].x, curPos[nb].y, curPos[nb].z};
                    }
                    avgEdge = avgEdge * (1.0f / static_cast<f32>(vt.adjCount));
                    Vec3f pull = avgEdge - pq;
                    rep  = rep  - nq * dot(rep, nq);
                    pull = pull - nq * dot(pull, nq);
                    const f32 repLen  = length(rep);
                    if (repLen > 1e-6f) rep = rep * (std::min(repLen * 0.04f, 0.06f) / repLen);
                    const f32 pullLen = length(pull);
                    if (pullLen > 1e-6f) pull = pull * (std::min(pullLen * 0.15f, 0.04f) / pullLen);
                    target = pq + rep + pull;
                } else {
                    Vec3f avgEdge{0.0f, 0.0f, 0.0f};
                    for (u32 k = 0u; k < vt.adjCount; ++k) {
                        const u32 nb = topo.adjData[vt.adjStart + k];
                        avgEdge = avgEdge + Vec3f{curPos[nb].x, curPos[nb].y, curPos[nb].z};
                    }
                    avgEdge = avgEdge * (1.0f / static_cast<f32>(vt.adjCount));
                    Vec3f desired = avgEdge;
                    if (vt.diagCount > 0u) {
                        Vec3f avgDiag{0.0f, 0.0f, 0.0f};
                        for (u32 k = 0u; k < vt.diagCount; ++k) {
                            const u32 dg = topo.diagData[vt.diagStart + k];
                            avgDiag = avgDiag + Vec3f{curPos[dg].x, curPos[dg].y, curPos[dg].z};
                        }
                        avgDiag = avgDiag * (1.0f / static_cast<f32>(vt.diagCount));
                        desired = avgEdge * 0.80f + avgDiag * 0.20f;
                    }
                    Vec3f delta = desired - pq;
                    delta = delta - nq * dot(delta, nq);
                    target = pq + delta * 0.40f;
                }

                const ClosestHit h = queryFlatBvh(bvh, target);
                if (h.triIdx != kInvalidU32) {
                    const f32 stepLimit = topo.ultraCoarseSmooth
                        ? 0.25f
                        : std::max(length(target - pq) * 2.2f, 0.002f);
                    const Vec3f origP{topo.origPos[q].x, topo.origPos[q].y, topo.origPos[q].z};
                    const bool withinDrift = topo.ultraCoarseSmooth || (QV <= 64u) ||
                        (length(h.pos - origP) <= edgeScale * 0.45f);
                    if (withinDrift && dot(h.nrm, nq) > 0.05f && length(h.pos - target) <= stepLimit) {
                        const Vec3f nn = safeNorm(nq * 0.40f + h.nrm * 0.60f, nq);
                        nxtPos[q] = {h.pos.x, h.pos.y, h.pos.z, edgeScale};
                        nxtNrm[q] = {nn.x, nn.y, nn.z, curNrm[q].w};
                    } else {
                        nxtPos[q] = curPos[q];
                        nxtNrm[q] = curNrm[q];
                    }
                } else {
                    nxtPos[q] = curPos[q];
                    nxtNrm[q] = curNrm[q];
                }
            }
        };
        if (jobs && QV >= 128u) jobs->parallelFor(QV, 64u, relaxWorker);
        else relaxWorker(0u, QV);
        curPos.swap(nxtPos);
        curNrm.swap(nxtNrm);
    }

    // Pass 2: BVH-projected Schneider least-squares cubic Bezier handle fitting
    outSegHandles.resize(static_cast<size_t>(numSegs) * 2u);
    auto fitWorker = [&](u32 b, u32 e) {
        std::array<Vec3f, 7> samples{};
        for (u32 si = b; si < e; ++si) {
            const GpuQuadSeg& sg = topo.segs[si];
            const Vec3f P0{curPos[sg.a].x, curPos[sg.a].y, curPos[sg.a].z};
            const Vec3f P3{curPos[sg.b].x, curPos[sg.b].y, curPos[sg.b].z};
            const Vec3f nA{curNrm[sg.a].x, curNrm[sg.a].y, curNrm[sg.a].z};
            const Vec3f nB{curNrm[sg.b].x, curNrm[sg.b].y, curNrm[sg.b].z};
            const Vec3f chord = P3 - P0;
            const f32 clen = length(chord);
            const bool isHard = (sg.isHard != 0u);

            Vec3f ha = chord * (1.0f / 3.0f);
            Vec3f hb = chord * (-1.0f / 3.0f);
            const Vec3f edgeAvgNrm = safeNorm(nA + nB, nA);
            if (!isHard && clen > 1e-7f) {
                const Vec3f tA = chord - nA * dot(chord, nA);
                const Vec3f tB = (P0 - P3) - nB * dot(P0 - P3, nB);
                if (length(tA) > clen * 0.25f) ha = safeNorm(tA) * (clen / 3.0f);
                if (length(tB) > clen * 0.25f) hb = safeNorm(tB) * (clen / 3.0f);
            }

            for (int iter = 0; iter < 3; ++iter) {
                const Vec3f P1 = P0 + ha;
                const Vec3f P2 = P3 + hb;
                for (u32 k = 1u; k <= 7u; ++k) {
                    const f32 t = static_cast<f32>(k) * 0.125f;
                    const f32 u = 1.0f - t;
                    const Vec3f q = P0 * (u * u * u) + P1 * (3.0f * u * u * t) + P2 * (3.0f * u * t * t) + P3 * (t * t * t);
                    const ClosestHit h = queryFlatBvh(bvh, q);
                    if (h.triIdx != kInvalidU32 && (isHard || dot(h.nrm, edgeAvgNrm) > -0.25f)) {
                        samples[k - 1u] = h.pos;
                    } else {
                        samples[k - 1u] = q;
                    }
                }
                fitCubicBezierHandles(P0, P3, samples, ha, hb);
            }
            outSegHandles[si * 2u + 0u] = {ha.x, ha.y, ha.z, 0.0f};
            outSegHandles[si * 2u + 1u] = {hb.x, hb.y, hb.z, 0.0f};
        }
    };
    if (jobs && numSegs >= 64u) jobs->parallelFor(numSegs, 32u, fitWorker);
    else fitWorker(0u, numSegs);

    // Pass 3: G1 collinear smooth tangent alignment across opposite soft segments
    std::vector<Vec4f> alignedHandles = outSegHandles;
    auto g1Worker = [&](u32 b, u32 e) {
        for (u32 vi = b; vi < e; ++vi) {
            const u32 cnt   = topo.vertIncCount[vi];
            const u32 start = topo.vertHard[vi].incStart;
            if (cnt < 2u) continue;
            for (u32 i = 0u; i < cnt; ++i) {
                const u32 packedA = topo.incSegData[start + i];
                const u32 sA = packedA >> 1u;
                const u32 atStartA = packedA & 1u;
                if (topo.segs[sA].isHard != 0u) continue;
                const Vec4f hA4 = outSegHandles[sA * 2u + (atStartA ? 0u : 1u)];
                const Vec3f hA{hA4.x, hA4.y, hA4.z};
                const f32 lA = length(hA);
                if (lA < 1e-7f) continue;
                const Vec3f dA = hA * (1.0f / lA);

                int bestJ = -1;
                f32 bestDot = -0.55f;
                for (u32 j = 0u; j < cnt; ++j) {
                    if (j == i) continue;
                    const u32 packedB = topo.incSegData[start + j];
                    const u32 sB = packedB >> 1u;
                    const u32 atStartB = packedB & 1u;
                    if (topo.segs[sB].isHard != 0u) continue;
                    const Vec4f hB4 = outSegHandles[sB * 2u + (atStartB ? 0u : 1u)];
                    const Vec3f hB{hB4.x, hB4.y, hB4.z};
                    const f32 lB = length(hB);
                    if (lB < 1e-7f) continue;
                    const f32 dp = dot(dA, hB) / lB;
                    if (dp < bestDot) { bestDot = dp; bestJ = static_cast<int>(j); }
                }
                if (bestJ >= 0) {
                    const u32 packedB = topo.incSegData[start + static_cast<u32>(bestJ)];
                    const u32 sB = packedB >> 1u;
                    const u32 atStartB = packedB & 1u;
                    const Vec4f hB4 = outSegHandles[sB * 2u + (atStartB ? 0u : 1u)];
                    const Vec3f hB{hB4.x, hB4.y, hB4.z};
                    const f32 lB = length(hB);
                    const Vec3f avg = dA - hB * (1.0f / lB);
                    const f32 al = length(avg);
                    if (al > 1e-7f) {
                        const Vec3f newA = avg * (lA / al);
                        alignedHandles[sA * 2u + (atStartA ? 0u : 1u)] = {newA.x, newA.y, newA.z, 0.0f};
                    }
                }
            }
        }
    };
    if (jobs && QV >= 128u) jobs->parallelFor(QV, 64u, g1Worker);
    else g1Worker(0u, QV);

    outRelaxedPos.swap(curPos);
    outSegHandles.swap(alignedHandles);
}

// ============================================================================
// Stage 3: Assemble & Denormalize Native Frame SplineCageData (SPL1)
// ============================================================================
bool assembleQuadSplinePatch(const QuadPatchGpuTopo& topo,
                             const std::vector<Vec4f>& solvedPos,
                             const std::vector<Vec4f>& solvedHandles,
                             SplineCageData& outCage) {
    outCage = SplineCageData{};
    outCage.version = 4;
    outCage.nextId  = 1;

    const u32 QV = static_cast<u32>(topo.posScale.size());
    const u32 numSegs = static_cast<u32>(topo.segs.size());
    if (solvedPos.size() < QV || solvedHandles.size() < static_cast<size_t>(numSegs) * 2u) {
        return false;
    }

    outCage.vertices.reserve(QV);
    for (u32 q = 0u; q < QV; ++q) {
        SplineVertex sv{};
        sv.id  = "v" + std::to_string(outCage.nextId++);
        sv.pos = Vec3d{solvedPos[q].x, solvedPos[q].y, solvedPos[q].z} * topo.normScale + topo.normCenter;
        outCage.vertices.push_back(std::move(sv));
    }

    outCage.segments.reserve(numSegs);
    for (u32 si = 0u; si < numSegs; ++si) {
        const GpuQuadSeg& sg = topo.segs[si];
        const Vec4f ha = solvedHandles[si * 2u + 0u];
        const Vec4f hb = solvedHandles[si * 2u + 1u];
        SplineSegment seg{};
        seg.id      = "s" + std::to_string(outCage.nextId++);
        seg.a       = sg.a;
        seg.b       = sg.b;
        seg.ha      = Vec3d{ha.x, ha.y, ha.z} * topo.normScale;
        seg.hb      = Vec3d{hb.x, hb.y, hb.z} * topo.normScale;
        seg.hasSoft = true;
        seg.soft    = (sg.isHard == 0u);
        outCage.segments.push_back(std::move(seg));
    }

    outCage.sourceCells.reserve(topo.faceLoops.size());
    for (const auto& fl : topo.faceLoops) {
        SplineCell cell{};
        std::vector<SplineCellEdgeRef> loop;
        loop.reserve(fl.size());
        for (const auto& r : fl) loop.push_back({r.segIdx, r.rev});
        cell.loops.push_back(std::move(loop));
        outCage.sourceCells.push_back(std::move(cell));
    }
    outCage.nextId = syncSplineNextId(outCage);
    return !outCage.sourceCells.empty();
}

// ============================================================================
// End-to-End Entry Point (GPU Compute Solver Callback + Automatic CPU Fallback)
// ============================================================================
bool convertMeshToQuadSplinePatch(const CanonicalMesh& input,
                                  const QuadSplinePatchParams& params,
                                  SplineCageData& outCage,
                                  JobSystem* jobs,
                                  QuadSplinePatchStats* outStats,
                                  std::string* outError,
                                  const QuadPatchGpuSolveFn& gpuSolver,
                                  const QuadPatchGpuBvh* cachedBvh) {
    const auto tStart = std::chrono::steady_clock::now();
    if (!allPositionsFinite(input)) {
        if (outError) *outError = "Input mesh contains non-finite vertex positions";
        return false;
    }
    if (!allIndicesValid(input)) {
        if (outError) *outError = "Input mesh has out-of-range triangle indices";
        return false;
    }
    QuadPatchGpuBvh localBvh;
    const QuadPatchGpuBvh* bvhPtr = cachedBvh;
    if (!bvhPtr || bvhPtr->nodes.empty()) {
        if (!buildQuadPatchGpuBvh(input, localBvh, outError)) return false;
        bvhPtr = &localBvh;
    }

    QuadPatchGpuTopo topo;
    if (!buildQuadPatchGpuTopo(input, *bvhPtr, params, topo, jobs, outError)) return false;

    std::vector<Vec4f> solvedPos, solvedHandles;
    bool gpuOk = false;
    if (gpuSolver) {
        gpuOk = gpuSolver(*bvhPtr, topo, solvedPos, solvedHandles);
    }
    if (!gpuOk) {
        solveQuadPatchCpu(*bvhPtr, topo, jobs, solvedPos, solvedHandles);
    }

    if (!assembleQuadSplinePatch(topo, solvedPos, solvedHandles, outCage)) {
        if (outError) *outError = "Failed to assemble SplinePatch cage";
        return false;
    }

    if (outStats) {
        const auto tEnd = std::chrono::steady_clock::now();
        outStats->inputTris    = topo.inputTris;
        outStats->proxyTris    = topo.proxyTris;
        outStats->outVerts     = static_cast<u32>(outCage.vertices.size());
        outStats->outSegments  = static_cast<u32>(outCage.segments.size());
        outStats->outCells     = static_cast<u32>(outCage.sourceCells.size());
        outStats->meanFitError = 0.0f;
        outStats->elapsedMs    = std::chrono::duration<f64, std::milli>(tEnd - tStart).count();
    }
    return true;
}

} // namespace frame::cad
