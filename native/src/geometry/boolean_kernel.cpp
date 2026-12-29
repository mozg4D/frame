// Core primitives of the unified C++23 CSG Boolean kernel:
// mesh preparation/repair, serialization, lazy ray BVH & voting,
// PSLG constrained triangulation, fast face-split patterns,
// exact Float32 validation/cleanup, and exact Isoparms display edges.
#include "geometry/boolean_kernel_internal.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace frame::cad::boolean_kernel {

using namespace detail;

namespace {

static inline f64 nowMs() {
    using clock = std::chrono::steady_clock;
    return std::chrono::duration<f64, std::milli>(clock::now().time_since_epoch()).count();
}

static inline u32 floatBitsNorm(f32 v) {
    if (v == 0.0f) v = 0.0f;
    return std::bit_cast<u32>(v);
}

static inline DefectEdgeKey makeDefectKey(f32 ax, f32 ay, f32 az, f32 bx, f32 by, f32 bz) {
    const std::array<u32, 3> pa{floatBitsNorm(ax), floatBitsNorm(ay), floatBitsNorm(az)};
    const std::array<u32, 3> pb{floatBitsNorm(bx), floatBitsNorm(by), floatBitsNorm(bz)};
    DefectEdgeKey k{};
    if (pa <= pb) {
        k.p[0] = pa[0]; k.p[1] = pa[1]; k.p[2] = pa[2];
        k.p[3] = pb[0]; k.p[4] = pb[1]; k.p[5] = pb[2];
    } else {
        k.p[0] = pb[0]; k.p[1] = pb[1]; k.p[2] = pb[2];
        k.p[3] = pa[0]; k.p[4] = pa[1]; k.p[5] = pa[2];
    }
    return k;
}

// 7 normalized probe directions for shell nesting orientation
static const std::array<f64, 21>& getNestDirs() {
    static const std::array<f64, 21> dirs = []() {
        static constexpr f64 raw[7][3] = {
            { 1.0,  0.1732050807568877,  0.317837245195782 },
            { 0.2718281828459045,  1.0,  0.4142135623730951 },
            { 0.6180339887498948,  0.233,  1.0 },
            {-1.0,  0.3819660112501052,  0.271 },
            { 0.7071067811865476, -1.0,  0.2236067977499789 },
            { 0.347,  0.6180339887498948, -1.0 },
            { 1.0,  1.0,  0.5773502691896258 },
        };
        std::array<f64, 21> out{};
        for (int i = 0; i < 7; ++i) {
            const f64 n = std::hypot(raw[i][0], raw[i][1], raw[i][2]);
            const f64 inv = n > 0.0 ? 1.0 / n : 1.0;
            out[i * 3 + 0] = raw[i][0] * inv;
            out[i * 3 + 1] = raw[i][1] * inv;
            out[i * 3 + 2] = raw[i][2] * inv;
        }
        return out;
    }();
    return dirs;
}

// 15 probe directions for point-in-solid classification
static constexpr f64 kClassifyDirs[45] = {
    1.0, 0.1732050807568877, 0.317837245195782,
    0.2718281828459045, 1.0, 0.4142135623730951,
    0.6180339887498948, 0.233, 1.0,
    -1.0, 0.3819660112501052, 0.271,
    0.7071067811865476, -1.0, 0.2236067977499789,
    0.347, 0.6180339887498948, -1.0,
    1.0, 1.0, 0.5773502691896258,
    1.0, -0.7548776662466927, 0.5698402909980532,
    -0.4384471871911697, 1.0, 0.8982444017039272,
    0.9238795325112867, 0.3826834323650898, -0.611,
    -0.8090169943749475, 0.5877852522924731, 0.431,
    0.30901699437494745, -0.9510565162951535, 0.733,
    0.5773502691896258, 0.5773502691896258, 0.5773502691896258,
    -0.2672612419124244, 0.5345224838248488, 0.8017837257372732,
    0.8728715609439696, -0.4364357804719848, 0.2182178902359924,
};

static int shellRayVoteFlat(const std::vector<f64>& pos,
                            const std::vector<u32>& faceV,
                            const std::vector<u32>& compFaces,
                            u32 start, u32 end,
                            f64 ox, f64 oy, f64 oz,
                            f64 dx, f64 dy, f64 dz) {
    int hits = 0;
    constexpr f64 eps = 1e-11;
    for (u32 q = start; q < end; ++q) {
        const u32 fi = compFaces[q];
        const size_t o = static_cast<size_t>(fi) * 3u;
        const size_t ia = static_cast<size_t>(faceV[o]) * 3u;
        const size_t ib = static_cast<size_t>(faceV[o + 1]) * 3u;
        const size_t ic = static_cast<size_t>(faceV[o + 2]) * 3u;
        const f64 ax = pos[ia], ay = pos[ia + 1], az = pos[ia + 2];
        const f64 e1x = pos[ib] - ax, e1y = pos[ib + 1] - ay, e1z = pos[ib + 2] - az;
        const f64 e2x = pos[ic] - ax, e2y = pos[ic + 1] - ay, e2z = pos[ic + 2] - az;
        const f64 px = dy * e2z - dz * e2y;
        const f64 py = dz * e2x - dx * e2z;
        const f64 pz = dx * e2y - dy * e2x;
        const f64 det = e1x * px + e1y * py + e1z * pz;
        if (std::abs(det) < 1e-14) continue;
        const f64 inv = 1.0 / det;
        const f64 sx = ox - ax, sy = oy - ay, sz = oz - az;
        const f64 u = (sx * px + sy * py + sz * pz) * inv;
        if (u < -eps || u > 1.0 + eps) continue;
        const f64 qx = sy * e1z - sz * e1y;
        const f64 qy = sz * e1x - sx * e1z;
        const f64 qz = sx * e1y - sy * e1x;
        const f64 v = (dx * qx + dy * qy + dz * qz) * inv;
        if (!(v < -eps || u + v > 1.0 + eps || (e2x * qx + e2y * qy + e2z * qz) * inv <= 1e-10)) {
            if (u < eps || v < eps || 1.0 - u - v < eps) return -1;
            ++hits;
        }
    }
    return hits & 1;
}

static std::pair<bool, bool> pointInsideShellFlat(const std::vector<f64>& pos,
                                                  const std::vector<u32>& faceV,
                                                  const std::vector<u32>& compFaces,
                                                  u32 start, u32 end,
                                                  f64 px, f64 py, f64 pz) {
    int yes = 0, no = 0;
    const auto& dirs = getNestDirs();
    for (size_t i = 0; i < dirs.size(); i += 3) {
        const int r = shellRayVoteFlat(pos, faceV, compFaces, start, end, px, py, pz,
                                       dirs[i], dirs[i + 1], dirs[i + 2]);
        if (r >= 0) {
            if (r) ++yes; else ++no;
        }
    }
    return {yes > no, (yes + no >= 3) && (yes != no)};
}

struct EdgeIncidence {
    std::vector<u32> tokens;
    std::vector<u32> off;
    std::vector<u32> adjFace;
    std::vector<u8> adjDiff;
};

static EdgeIncidence buildEdgeIncidence(const std::vector<u32>& faceV, u32 faceCount, PreparedStats& stats) {
    const u32 cap = nextPow2(static_cast<size_t>(faceCount) * 6u + 8u);
    const u32 mask = cap - 1u;
    std::vector<u32> first(cap, 0u);
    std::vector<u32> second(cap, 0u);
    EdgeIncidence out{};
    out.tokens.resize(faceV.size(), 0u);
    for (u32 i = 0; i < static_cast<u32>(faceV.size()); i += 3u) {
        for (u32 k = 0; k < 3u; ++k) {
            const u32 corner = i + k;
            const u32 a = faceV[corner];
            const u32 b = faceV[i + (k + 1u) % 3u];
            u32 slot = hash2u(std::min(a, b), std::max(a, b)) & mask;
            while (first[slot]) {
                const u32 c = first[slot] - 1u;
                const u32 x = faceV[c];
                const u32 y = faceV[c + (c % 3u == 2u ? 0u : 1u) - (c % 3u == 2u ? 2u : 0u)];
                if ((x == a && y == b) || (x == b && y == a)) break;
                slot = (slot + 1u) & mask;
            }
            if (!first[slot]) first[slot] = corner + 1u;
            else second[slot] = second[slot] ? first[slot] : (corner + 1u);
            out.tokens[corner] = first[slot] - 1u;
        }
    }
    out.off.assign(faceCount + 1u, 0u);
    for (u32 s = 0; s < cap; ++s) {
        if (first[s]) {
            if (!second[s]) {
                ++stats.boundaryEdges;
            } else if (second[s] == first[s]) {
                ++stats.nonManifoldEdges;
            } else {
                ++out.off[(first[s] - 1u) / 3u + 1u];
                ++out.off[(second[s] - 1u) / 3u + 1u];
            }
        }
    }
    for (u32 f = 0; f < faceCount; ++f) out.off[f + 1u] += out.off[f];
    std::vector<u32> cur(out.off.begin(), out.off.begin() + faceCount);
    out.adjFace.resize(out.off[faceCount]);
    out.adjDiff.resize(out.off[faceCount]);
    for (u32 s = 0; s < cap; ++s) {
        if (second[s] && second[s] != first[s]) {
            const u32 i = first[s] - 1u, j = second[s] - 1u;
            const u32 a = i / 3u, b = j / 3u;
            const u8 same = faceV[i] == faceV[j] ? 1u : 0u;
            const u32 atA = cur[a]++, atB = cur[b]++;
            out.adjFace[atA] = b; out.adjFace[atB] = a;
            out.adjDiff[atA] = same; out.adjDiff[atB] = same;
        }
    }
    return out;
}

static std::vector<u32> analyzeAndRepairFlat(const std::vector<f64>& pos,
                                             std::vector<u32>& faceV,
                                             u32 faceCount,
                                             PreparedStats& stats) {
    auto edges = buildEdgeIncidence(faceV, faceCount, stats);
    auto reverseFace = [&](u32 f) {
        const size_t o = static_cast<size_t>(f) * 3u;
        std::swap(faceV[o + 1], faceV[o + 2]);
        std::swap(edges.tokens[o], edges.tokens[o + 2]);
        ++stats.windingRepairs;
    };
    std::vector<i8> flip(faceCount, -1);
    std::vector<u32> queue(faceCount);
    std::vector<u32> compFaces(faceCount);
    std::vector<u32> compOff(faceCount + 1u, 0u);
    u32 compCount = 0u, write = 0u;
    for (u32 root = 0; root < faceCount; ++root) {
        if (flip[root] >= 0) continue;
        const u32 start = write;
        u32 qh = 0u, qt = 0u, ones = 0u;
        queue[qt++] = root;
        flip[root] = 0;
        while (qh < qt) {
            const u32 f = queue[qh++];
            compFaces[write++] = f;
            if (flip[f]) ++ones;
            for (u32 k = edges.off[f]; k < edges.off[f + 1u]; ++k) {
                const u32 g = edges.adjFace[k];
                const i8 want = static_cast<i8>(flip[f] ^ static_cast<i8>(edges.adjDiff[k]));
                if (flip[g] < 0) {
                    flip[g] = want;
                    queue[qt++] = g;
                } else if (flip[g] != want) {
                    ++stats.windingConflicts;
                }
            }
        }
        if (ones * 2u > write - start) {
            for (u32 k = start; k < write; ++k) flip[compFaces[k]] ^= 1;
        }
        compOff[compCount++] = start;
        compOff[compCount] = write;
    }
    for (u32 f = 0; f < faceCount; ++f) {
        if (flip[f] > 0) reverseFace(f);
    }
    stats.quality = (stats.boundaryEdges || stats.nonManifoldEdges || stats.windingConflicts) ? 1u : 0u;
    if (stats.quality == 0u && compCount > 0u) {
        std::vector<f64> lo(static_cast<size_t>(compCount) * 3u, kInf);
        std::vector<f64> hi(static_cast<size_t>(compCount) * 3u, -kInf);
        std::vector<f64> probe(static_cast<size_t>(compCount) * 3u, 0.0);
        std::vector<f64> v6(compCount, 0.0);
        for (u32 ci = 0; ci < compCount; ++ci) {
            f64 sv = 0.0;
            for (u32 k = compOff[ci]; k < compOff[ci + 1u]; ++k) {
                const u32 fi = compFaces[k];
                const size_t o = static_cast<size_t>(fi) * 3u;
                const size_t ia = static_cast<size_t>(faceV[o]) * 3u;
                const size_t ib = static_cast<size_t>(faceV[o + 1]) * 3u;
                const size_t ic = static_cast<size_t>(faceV[o + 2]) * 3u;
                const f64 ax = pos[ia], ay = pos[ia + 1], az = pos[ia + 2];
                const f64 bx = pos[ib], by = pos[ib + 1], bz = pos[ib + 2];
                const f64 cx = pos[ic], cy = pos[ic + 1], cz = pos[ic + 2];
                sv += ax * (by * cz - bz * cy) + ay * (bz * cx - bx * cz) + az * (bx * cy - by * cx);
                if (compCount > 1u) {
                    const size_t b = static_cast<size_t>(ci) * 3u;
                    if (k == compOff[ci]) {
                        probe[b] = (ax + bx + cx) / 3.0;
                        probe[b + 1] = (ay + by + cy) / 3.0;
                        probe[b + 2] = (az + bz + cz) / 3.0;
                    }
                    lo[b] = std::min({lo[b], ax, bx, cx});
                    lo[b + 1] = std::min({lo[b + 1], ay, by, cy});
                    lo[b + 2] = std::min({lo[b + 2], az, bz, cz});
                    hi[b] = std::max({hi[b], ax, bx, cx});
                    hi[b + 1] = std::max({hi[b + 1], ay, by, cy});
                    hi[b + 2] = std::max({hi[b + 2], az, bz, cz});
                }
            }
            v6[ci] = sv;
        }
        for (u32 ci = 0; ci < compCount; ++ci) {
            u32 depth = 0u;
            const size_t b0 = static_cast<size_t>(ci) * 3u;
            const f64 px = probe[b0], py = probe[b0 + 1], pz = probe[b0 + 2];
            for (u32 cj = 0; cj < compCount; ++cj) {
                if (ci == cj) continue;
                const size_t b = static_cast<size_t>(cj) * 3u;
                const f64 sc = std::max({1.0, std::abs(lo[b]), std::abs(lo[b + 1]), std::abs(lo[b + 2]),
                                         std::abs(hi[b]), std::abs(hi[b + 1]), std::abs(hi[b + 2])});
                const f64 eps = sc * 1e-12;
                if (px <= lo[b] - eps || px >= hi[b] + eps ||
                    py <= lo[b + 1] - eps || py >= hi[b + 1] + eps ||
                    pz <= lo[b + 2] - eps || pz >= hi[b + 2] + eps) {
                    continue;
                }
                const auto [inside, certain] = pointInsideShellFlat(pos, faceV, compFaces, compOff[cj], compOff[cj + 1u], px, py, pz);
                if (inside) ++depth;
                if (!certain) ++stats.shellNestingAmbiguous;
            }
            const bool wantNegative = (depth & 1u) != 0u;
            const bool haveNegative = v6[ci] < 0.0;
            if (wantNegative != haveNegative) {
                for (u32 k = compOff[ci]; k < compOff[ci + 1u]; ++k) reverseFace(compFaces[k]);
            }
        }
        if (stats.shellNestingAmbiguous) stats.quality = 1u;
    }
    return edges.tokens;
}

template <typename ScalarT>
static bool prepareMeshFlatImpl(const ScalarT* positions, u32 vertexCount,
                                const u32* indices, u32 indexCount,
                                const u32* faceMaterials,
                                PreparedMesh& out,
                                bool profile) {
    const f64 t0 = profile ? nowMs() : 0.0;
    const u32 inputVertices = vertexCount;
    const u32 inputTriangles = indexCount / 3u;
    out = PreparedMesh{};
    PreparedStats& stats = out.stats;
    stats.inputVertices = inputVertices;
    stats.inputTriangles = inputTriangles;

    std::vector<u32> remap(inputVertices, kU32Max);
    std::vector<f64> posStore(static_cast<size_t>(inputVertices) * 3u, 0.0);
    const u32 pcap = nextPow2(static_cast<size_t>(inputVertices) * 2u + 8u);
    const u32 pmask = pcap - 1u;
    std::vector<u32> pslot(pcap, 0u);
    u32 pcount = 0u;
    f64 minX = kInf, minY = kInf, minZ = kInf;
    f64 maxX = -kInf, maxY = -kInf, maxZ = -kInf;

    for (u32 i = 0; i < inputVertices; ++i) {
        f64 x = static_cast<f64>(positions[static_cast<size_t>(i) * 3u + 0u]);
        f64 y = static_cast<f64>(positions[static_cast<size_t>(i) * 3u + 1u]);
        f64 z = static_cast<f64>(positions[static_cast<size_t>(i) * 3u + 2u]);
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) continue;
        if (x == 0.0) x = 0.0;
        if (y == 0.0) y = 0.0;
        if (z == 0.0) z = 0.0;
        u32 s = hashPoint(x, y, z) & pmask;
        u32 id = kU32Max;
        while (pslot[s]) {
            const size_t q = static_cast<size_t>(pslot[s] - 1u) * 3u;
            if (posStore[q] == x && posStore[q + 1] == y && posStore[q + 2] == z) {
                id = pslot[s] - 1u;
                break;
            }
            s = (s + 1u) & pmask;
        }
        if (id == kU32Max) {
            id = pcount++;
            const size_t q = static_cast<size_t>(id) * 3u;
            posStore[q] = x; posStore[q + 1] = y; posStore[q + 2] = z;
            pslot[s] = id + 1u;
            if (x < minX) minX = x;
            if (y < minY) minY = y;
            if (z < minZ) minZ = z;
            if (x > maxX) maxX = x;
            if (y > maxY) maxY = y;
            if (z > maxZ) maxZ = z;
        }
        remap[i] = id;
    }
    stats.weldedVertices = pcount;

    const f64 extent = (pcount > 0u) ? std::max({maxX - minX, maxY - minY, maxZ - minZ}) : 0.0;
    if (!std::isfinite(extent)) return false;
    const f64 scale = (extent > 0.0) ? extent : 1.0;
    const f64 areaEps = scale * scale * 1e-14;
    const f64 areaEps2 = areaEps * areaEps;
    std::vector<u32> faceStore(static_cast<size_t>(inputTriangles) * 3u, 0u);
    std::vector<u32> faceMaterialStore(inputTriangles, 0u);
    std::vector<u32> sourceFaces(inputTriangles, 0u);
    const u32 tcap = nextPow2(static_cast<size_t>(inputTriangles) * 2u + 8u);
    const u32 tmask = tcap - 1u;
    std::vector<u8> used(tcap, 0u);
    std::vector<u32> ka(tcap, 0u), kb(tcap, 0u), kc(tcap, 0u);
    u32 faceCount = 0u;

    for (u32 t = 0; t < inputTriangles; ++t) {
        const size_t io = static_cast<size_t>(t) * 3u;
        const u32 ia = indices[io], ib = indices[io + 1], ic = indices[io + 2];
        if (ia >= inputVertices || ib >= inputVertices || ic >= inputVertices ||
            remap[ia] == kU32Max || remap[ib] == kU32Max || remap[ic] == kU32Max) {
            ++stats.droppedDegenerate;
            continue;
        }
        const u32 a = remap[ia], b = remap[ib], c = remap[ic];
        if (a == b || b == c || c == a) {
            ++stats.droppedDegenerate;
            continue;
        }
        const size_t ao = static_cast<size_t>(a) * 3u;
        const size_t bo = static_cast<size_t>(b) * 3u;
        const size_t co = static_cast<size_t>(c) * 3u;
        const f64 abx = posStore[bo] - posStore[ao], aby = posStore[bo + 1] - posStore[ao + 1], abz = posStore[bo + 2] - posStore[ao + 2];
        const f64 acx = posStore[co] - posStore[ao], acy = posStore[co + 1] - posStore[ao + 1], acz = posStore[co + 2] - posStore[ao + 2];
        const f64 nx = aby * acz - abz * acy;
        const f64 ny = abz * acx - abx * acz;
        const f64 nz = abx * acy - aby * acx;
        if (nx * nx + ny * ny + nz * nz <= areaEps2) {
            ++stats.droppedDegenerate;
            continue;
        }
        u32 sa = a, sb = b, sc = c;
        if (sa > sb) std::swap(sa, sb);
        if (sb > sc) std::swap(sb, sc);
        if (sa > sb) std::swap(sa, sb);
        u32 s = hash3u(sa, sb, sc) & tmask;
        while (used[s] && !(ka[s] == sa && kb[s] == sb && kc[s] == sc)) s = (s + 1u) & tmask;
        if (used[s]) {
            ++stats.droppedDuplicate;
            continue;
        }
        used[s] = 1u; ka[s] = sa; kb[s] = sb; kc[s] = sc;
        const size_t fo = static_cast<size_t>(faceCount) * 3u;
        faceStore[fo] = a; faceStore[fo + 1] = b; faceStore[fo + 2] = c;
        faceMaterialStore[faceCount] = faceMaterials ? faceMaterials[t] : 0u;
        sourceFaces[faceCount] = t;
        ++faceCount;
    }
    stats.keptTriangles = faceCount;

    posStore.resize(static_cast<size_t>(pcount) * 3u);
    faceStore.resize(static_cast<size_t>(faceCount) * 3u);
    faceMaterialStore.resize(faceCount);
    sourceFaces.resize(faceCount);

    std::vector<u32> tokens = analyzeAndRepairFlat(posStore, faceStore, faceCount, stats);

    std::vector<u32> edgeIds(tokens.size(), 0u);
    u32 edgeCount = 0u;
    for (size_t i = 0; i < tokens.size(); ++i) {
        const u32 tok = tokens[i];
        if (!edgeIds[tok]) edgeIds[tok] = ++edgeCount;
        tokens[i] = edgeIds[tok] - 1u;
    }
    out.pos = std::move(posStore);
    out.triV = std::move(faceStore);
    out.triE = std::move(tokens);
    out.triFace.resize(faceCount);
    for (u32 f = 0; f < faceCount; ++f) out.triFace[f] = f;
    out.faceMaterial = std::move(faceMaterialStore);
    out.sourceFaces = std::move(sourceFaces);
    out.faceCount = faceCount;
    out.edgeCount = edgeCount;
    if (profile) stats.timingTotalMs = nowMs() - t0;
    return true;
}

static RayNode makeRayNode(const PreparedMesh& M, const std::vector<u32>& ids, u32 start, u32 end) {
    RayNode nd{};
    nd.min[0] = nd.min[1] = nd.min[2] = kInf;
    nd.max[0] = nd.max[1] = nd.max[2] = -kInf;
    for (u32 i = start; i < end; ++i) {
        const size_t f = static_cast<size_t>(ids[i]) * 3u;
        for (size_t k = 0; k < 3u; ++k) {
            const size_t v = static_cast<size_t>(M.triV[f + k]) * 3u;
            const f64 x = M.pos[v], y = M.pos[v + 1], z = M.pos[v + 2];
            if (x < nd.min[0]) nd.min[0] = x;
            if (y < nd.min[1]) nd.min[1] = y;
            if (z < nd.min[2]) nd.min[2] = z;
            if (x > nd.max[0]) nd.max[0] = x;
            if (y > nd.max[1]) nd.max[1] = y;
            if (z > nd.max[2]) nd.max[2] = z;
        }
    }
    nd.start = start;
    nd.end = end;
    return nd;
}

static void splitRayNode(const PreparedMesh& M, RayTree& tree, u32 nodeIdx) {
    const u32 start = tree.nodes[nodeIdx].start;
    const u32 end = tree.nodes[nodeIdx].end;
    int axis = 0;
    for (int k = 1; k < 3; ++k) {
        if (tree.nodes[nodeIdx].max[k] - tree.nodes[nodeIdx].min[k] >
            tree.nodes[nodeIdx].max[axis] - tree.nodes[nodeIdx].min[axis]) {
            axis = k;
        }
    }
    const f64 middle = (tree.nodes[nodeIdx].min[axis] + tree.nodes[nodeIdx].max[axis]) * 0.5;
    i64 left = static_cast<i64>(start);
    i64 right = static_cast<i64>(end) - 1;
    while (left <= right) {
        const size_t f = static_cast<size_t>(tree.ids[static_cast<size_t>(left)]) * 3u;
        const f64 c = (M.pos[static_cast<size_t>(M.triV[f]) * 3u + axis] +
                       M.pos[static_cast<size_t>(M.triV[f + 1]) * 3u + axis] +
                       M.pos[static_cast<size_t>(M.triV[f + 2]) * 3u + axis]) / 3.0;
        if (c < middle) {
            ++left;
        } else {
            std::swap(tree.ids[static_cast<size_t>(left)], tree.ids[static_cast<size_t>(right)]);
            --right;
        }
    }
    const u32 split = (left == static_cast<i64>(start) || left == static_cast<i64>(end))
                          ? ((start + end) >> 1)
                          : static_cast<u32>(left);
    const i32 lIdx = static_cast<i32>(tree.nodes.size());
    tree.nodes.push_back(makeRayNode(M, tree.ids, start, split));
    const i32 rIdx = static_cast<i32>(tree.nodes.size());
    tree.nodes.push_back(makeRayNode(M, tree.ids, split, end));
    tree.nodes[nodeIdx].left = lIdx;
    tree.nodes[nodeIdx].right = rIdx;
}

// --- PSLG 2D helpers ---

static inline f64 orient2d(const Pt2& a, const Pt2& b, const Pt2& c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

static f64 area2Poly(const std::vector<Pt2>& p, const std::vector<u32>& poly) {
    f64 s = 0.0;
    const size_t n = poly.size();
    for (size_t i = 0; i < n; ++i) {
        const Pt2& a = p[poly[i]];
        const Pt2& b = p[poly[(i + 1) % n]];
        s += a.x * b.y - a.y * b.x;
    }
    return s;
}

static bool properIntersect2d(const Pt2& a, const Pt2& b, const Pt2& c, const Pt2& d, f64 eps = 0.0) {
    auto side = [eps](const Pt2& p0, const Pt2& p1, const Pt2& p2) -> int {
        const f64 x = (p1.x - p0.x) * (p2.y - p0.y);
        const f64 y = (p1.y - p0.y) * (p2.x - p0.x);
        const f64 value = x - y;
        const f64 bound = std::max(eps, (std::abs(x) + std::abs(y)) * std::numeric_limits<f64>::epsilon() * 4.0);
        return value > bound ? 1 : (value < -bound ? -1 : 0);
    };
    return side(a, b, c) * side(a, b, d) < 0 && side(c, d, a) * side(c, d, b) < 0;
}

static bool pointInPoly2d(const Pt2& q, const std::vector<Pt2>& p, const std::vector<u32>& poly, f64 areaEps, f64 linEps) {
    bool inside = false;
    const size_t n = poly.size();
    for (size_t i = 0, j = n - 1; i < n; j = i++) {
        const Pt2& a = p[poly[j]];
        const Pt2& b = p[poly[i]];
        if (std::abs(orient2d(a, b, q)) < areaEps &&
            q.x >= std::min(a.x, b.x) - linEps && q.x <= std::max(a.x, b.x) + linEps &&
            q.y >= std::min(a.y, b.y) - linEps && q.y <= std::max(a.y, b.y) + linEps) {
            return true;
        }
        if ((a.y > q.y) != (b.y > q.y) && q.x < (b.x - a.x) * (q.y - a.y) / (b.y - a.y) + a.x) {
            inside = !inside;
        }
    }
    return inside;
}

static inline std::array<u32, 3> ccwTri(u32 a, u32 b, u32 c, const std::vector<Pt2>& p) {
    if (orient2d(p[a], p[b], p[c]) < 0.0) std::swap(b, c);
    return {a, b, c};
}

static inline u32 oppVert(const std::array<u32, 3>& t, u32 u, u32 v) {
    return (t[0] != u && t[0] != v) ? t[0] : ((t[1] != u && t[1] != v) ? t[1] : t[2]);
}

static inline bool pointOnSegment2(const Pt2& q, const Pt2& a, const Pt2& b, f64 eps, f64 boxEps) {
    return q.x >= std::min(a.x, b.x) - boxEps && q.x <= std::max(a.x, b.x) + boxEps &&
           q.y >= std::min(a.y, b.y) - boxEps && q.y <= std::max(a.y, b.y) + boxEps &&
           std::abs(orient2d(a, b, q)) <= eps;
}

static inline bool pointInTriInclusive2(const Pt2& q, const Pt2& a, const Pt2& b, const Pt2& c, f64 eps) {
    return orient2d(a, b, q) >= -eps && orient2d(b, c, q) >= -eps && orient2d(c, a, q) >= -eps;
}

static std::vector<std::array<u32, 3>> earClipSimpleOuter(const std::vector<Pt2>& p,
                                                          std::vector<u32> poly,
                                                          f64 eps) {
    const i32 m = static_cast<i32>(poly.size());
    if (m < 3) return {};
    if (area2Poly(p, poly) < 0.0) std::reverse(poly.begin(), poly.end());
    if (m == 3) {
        if (std::abs(orient2d(p[poly[0]], p[poly[1]], p[poly[2]])) > eps) {
            return {ccwTri(poly[0], poly[1], poly[2], p)};
        }
        return {};
    }
    std::vector<i32> prev(m), next(m), blocker(m, -1);
    std::vector<u8> active(m, 1u);
    std::vector<i8> isEar(m, 0);
    std::vector<std::vector<i32>> blockedBy(m);
    for (i32 i = 0; i < m; ++i) {
        prev[i] = (i + m - 1) % m;
        next[i] = (i + 1) % m;
    }
    std::vector<i32> heap;
    heap.reserve(static_cast<size_t>(m) * 3u + 4u);
    auto pushEar = [&](i32 v) {
        heap.push_back(v);
        size_t i = heap.size() - 1;
        while (i > 0) {
            const size_t j = (i - 1) >> 1;
            if (heap[j] <= v) break;
            heap[i] = heap[j];
            i = j;
        }
        heap[i] = v;
    };
    auto popEar = [&]() -> i32 {
        const i32 top = heap[0];
        const i32 last = heap.back();
        heap.pop_back();
        if (!heap.empty()) {
            size_t i = 0;
            const size_t n = heap.size();
            while (i * 2 + 1 < n) {
                size_t j = i * 2 + 1;
                if (j + 1 < n && heap[j + 1] < heap[j]) ++j;
                if (last <= heap[j]) break;
                heap[i] = heap[j];
                i = j;
            }
            heap[i] = last;
        }
        return top;
    };
    auto classify = [&](i32 bi) {
        const i32 ai = prev[bi], ci = next[bi];
        const u32 a = poly[ai], b = poly[bi], c = poly[ci];
        const Pt2& pa = p[a]; const Pt2& pb = p[b]; const Pt2& pc = p[c];
        if (orient2d(pa, pb, pc) <= eps) { isEar[bi] = 0; blocker[bi] = -1; return; }
        const f64 minX = std::min({pa.x, pb.x, pc.x}), maxX = std::max({pa.x, pb.x, pc.x});
        const f64 minY = std::min({pa.y, pb.y, pc.y}), maxY = std::max({pa.y, pb.y, pc.y});
        for (i32 ki = next[ci]; ki != ai; ki = next[ki]) {
            const u32 q = poly[ki];
            if (q == a || q == b || q == c) continue;
            const Pt2& pq = p[q];
            if (pq.x < minX || pq.x > maxX || pq.y < minY || pq.y > maxY) continue;
            if (orient2d(pa, pb, pq) > eps && orient2d(pb, pc, pq) > eps && orient2d(pc, pa, pq) > eps) {
                isEar[bi] = 0;
                blocker[bi] = ki;
                blockedBy[ki].push_back(bi);
                return;
            }
        }
        isEar[bi] = 1;
        blocker[bi] = -1;
        pushEar(bi);
    };
    for (i32 i = 0; i < m; ++i) classify(i);
    std::vector<std::array<u32, 3>> out;
    out.reserve(static_cast<size_t>(m) - 2u);
    i32 rem = m;
    while (rem > 3) {
        i32 ear = -1;
        while (!heap.empty()) {
            const i32 cand = popEar();
            if (active[cand] && isEar[cand] == 1) { ear = cand; break; }
        }
        if (ear < 0) return {};
        const i32 ai = prev[ear], ci = next[ear];
        out.push_back(ccwTri(poly[ai], poly[ear], poly[ci], p));
        active[ear] = 0; isEar[ear] = 0;
        next[ai] = ci; prev[ci] = ai;
        --rem;
        if (rem == 3) break;
        if (!blockedBy[ear].empty()) {
            auto wait = std::move(blockedBy[ear]);
            blockedBy[ear].clear();
            for (i32 qi : wait) {
                if (qi != ai && qi != ci && active[qi] && isEar[qi] == 0 && blocker[qi] == ear) classify(qi);
            }
        }
        classify(ai);
        classify(ci);
    }
    i32 f0 = 0;
    while (!active[f0]) ++f0;
    const i32 f1 = next[f0], f2 = next[f1];
    if (std::abs(orient2d(p[poly[f0]], p[poly[f1]], p[poly[f2]])) > eps) {
        out.push_back(ccwTri(poly[f0], poly[f1], poly[f2], p));
    }
    return out;
}

template <typename OnModify>
static bool insertPointPslg(std::vector<std::array<u32, 3>>& ts,
                            const std::vector<Pt2>& p,
                            u32 pi,
                            f64 eps,
                            f64 boxEps,
                            const std::vector<u32>* candidates,
                            OnModify&& onModify) {
    i32 first = -1, second = -1;
    u32 u = 0, v = 0;
    const size_t n = candidates ? candidates->size() : ts.size();
    const Pt2& qp = p[pi];
    for (size_t ci = 0; ci < n; ++ci) {
        const u32 f = candidates ? (*candidates)[ci] : static_cast<u32>(ci);
        const auto& t = ts[f];
        for (int k = 0; k < 3; ++k) {
            const u32 a = t[k], b = t[(k + 1) % 3];
            if (first < 0) {
                const u32 lo = std::min(a, b), hi = std::max(a, b);
                if (lo == pi || hi == pi || !pointOnSegment2(qp, p[lo], p[hi], eps, boxEps)) continue;
                u = lo; v = hi; first = static_cast<i32>(f);
            } else if ((a == u && b == v) || (a == v && b == u)) {
                if (second >= 0) return false;
                second = static_cast<i32>(f);
            }
        }
    }
    if (first >= 0) {
        const u32 x = oppVert(ts[first], u, v);
        const u32 y = second >= 0 ? oppVert(ts[second], u, v) : kU32Max;
        ts[first] = ccwTri(u, pi, x, p);
        if (second >= 0) ts[second] = ccwTri(pi, u, y, p);
        const u32 n0 = static_cast<u32>(ts.size());
        ts.push_back(ccwTri(pi, v, x, p));
        i32 n1 = -1;
        if (second >= 0) {
            n1 = static_cast<i32>(ts.size());
            ts.push_back(ccwTri(v, pi, y, p));
        }
        onModify(static_cast<u32>(first));
        if (second >= 0) onModify(static_cast<u32>(second));
        onModify(n0);
        if (n1 >= 0) onModify(static_cast<u32>(n1));
        return true;
    }
    for (size_t ci = 0; ci < n; ++ci) {
        const u32 ti = candidates ? (*candidates)[ci] : static_cast<u32>(ci);
        const auto& t = ts[ti];
        if (!pointInTriInclusive2(qp, p[t[0]], p[t[1]], p[t[2]], eps)) continue;
        const f64 o0 = std::abs(orient2d(p[t[0]], p[t[1]], qp));
        const f64 o1 = std::abs(orient2d(p[t[1]], p[t[2]], qp));
        const f64 o2 = std::abs(orient2d(p[t[2]], p[t[0]], qp));
        if (!(o0 <= eps || o1 <= eps || o2 <= eps)) {
            const u32 t0 = t[0], t1 = t[1], t2 = t[2];
            ts[ti] = ccwTri(t0, t1, pi, p);
            const u32 n0 = static_cast<u32>(ts.size());
            ts.push_back(ccwTri(t1, t2, pi, p));
            const u32 n1 = static_cast<u32>(ts.size());
            ts.push_back(ccwTri(t2, t0, pi, p));
            onModify(ti); onModify(n0); onModify(n1);
            return true;
        }
    }
    return false;
}

static std::vector<std::array<u32, 3>> seedFromOuterAndPoints(const std::vector<Pt2>& p,
                                                              std::span<const u32> outer) {
    const i32 m = static_cast<i32>(outer.size());
    if (m < 3) return {};
    f64 minx = p[outer[0]].x, maxx = minx, miny = p[outer[0]].y, maxy = miny;
    for (i32 i = 1; i < m; ++i) {
        const Pt2& q = p[outer[i]];
        if (q.x < minx) minx = q.x;
        if (q.x > maxx) maxx = q.x;
        if (q.y < miny) miny = q.y;
        if (q.y > maxy) maxy = q.y;
    }
    f64 scale = std::max(maxx - minx, maxy - miny);
    if (scale <= 0.0) scale = 1.0;
    const f64 eps = scale * scale * 1e-13;
    const f64 boxEps = std::max(eps, scale * 1e-13);

    std::vector<i32> prev(m), next(m);
    for (i32 i = 0; i < m; ++i) {
        prev[i] = (i + m - 1) % m;
        next[i] = (i + 1) % m;
    }
    i32 rem = m, head = 0, cur = 0, clean = 0;
    while (rem > 3 && clean < rem) {
        const i32 a = prev[cur], c = next[cur];
        if (std::abs(orient2d(p[outer[a]], p[outer[cur]], p[outer[c]])) <= eps) {
            next[a] = c; prev[c] = a; --rem;
            if (cur == head) { head = c; cur = c; clean = 0; }
            else { cur = a; clean = std::max(0, clean - 1); }
        } else {
            cur = c; ++clean;
        }
    }
    std::vector<u32> simple(rem);
    for (i32 i = 0, v = head; i < rem; ++i, v = next[v]) simple[i] = outer[v];
    auto ts = earClipSimpleOuter(p, std::move(simple), eps);
    if (ts.empty()) return {};

    std::vector<u8> used(p.size(), 0u);
    for (const auto& t : ts) used[t[0]] = used[t[1]] = used[t[2]] = 1u;
    size_t toInsert = 0;
    for (u8 u : used) if (!u) ++toInsert;
    if (!toInsert) return ts;

    auto noop = [](u32) {};
    if (toInsert < 24 && ts.size() < 64) {
        for (u32 q : outer) if (!used[q]) { if (!insertPointPslg(ts, p, q, eps, boxEps, nullptr, noop)) return {}; used[q] = 1u; }
        for (u32 q = 0; q < static_cast<u32>(p.size()); ++q) if (!used[q]) { if (!insertPointPslg(ts, p, q, eps, boxEps, nullptr, noop)) return {}; used[q] = 1u; }
        return ts;
    }

    f64 gx0 = minx, gx1 = maxx, gy0 = miny, gy1 = maxy;
    for (const Pt2& q : p) {
        if (q.x < gx0) gx0 = q.x;
        if (q.x > gx1) gx1 = q.x;
        if (q.y < gy0) gy0 = q.y;
        if (q.y > gy1) gy1 = q.y;
    }
    const i32 G = std::min(48, std::max(8, static_cast<i32>(std::ceil(std::sqrt(static_cast<f64>(p.size()))))));
    const f64 invX = gx1 > gx0 ? static_cast<f64>(G) / (gx1 - gx0) : 0.0;
    const f64 invY = gy1 > gy0 ? static_cast<f64>(G) / (gy1 - gy0) : 0.0;
    std::vector<std::vector<u32>> cells(static_cast<size_t>(G) * static_cast<size_t>(G));
    std::vector<u32> triGen, seen, large, cands;
    u32 stamp = 0u;
    auto cellX = [&](f64 x) -> i32 {
        const i32 c = static_cast<i32>(std::floor((x - gx0) * invX));
        return c < 0 ? 0 : (c >= G ? G - 1 : c);
    };
    auto cellY = [&](f64 y) -> i32 {
        const i32 c = static_cast<i32>(std::floor((y - gy0) * invY));
        return c < 0 ? 0 : (c >= G ? G - 1 : c);
    };
    auto registerTri = [&](u32 f) {
        if (f >= triGen.size()) triGen.resize(f + 1u, 0u);
        const u32 gen = ++triGen[f];
        const auto& t = ts[f];
        const Pt2& a = p[t[0]]; const Pt2& b = p[t[1]]; const Pt2& c = p[t[2]];
        const i32 x0 = cellX(std::min({a.x, b.x, c.x}) - boxEps);
        const i32 x1 = cellX(std::max({a.x, b.x, c.x}) + boxEps);
        const i32 y0 = cellY(std::min({a.y, b.y, c.y}) - boxEps);
        const i32 y1 = cellY(std::max({a.y, b.y, c.y}) + boxEps);
        if ((x1 - x0 + 1) * (y1 - y0 + 1) > 16) {
            large.push_back(f); large.push_back(gen);
            if (large.size() > 160) {
                std::vector<u32> nextL;
                nextL.reserve(large.size());
                for (size_t i = 0; i < large.size(); i += 2) {
                    if (triGen[large[i]] == large[i + 1]) {
                        nextL.push_back(large[i]); nextL.push_back(large[i + 1]);
                    }
                }
                large.swap(nextL);
            }
            return;
        }
        for (i32 cy = y0; cy <= y1; ++cy) {
            const size_t row = static_cast<size_t>(cy) * static_cast<size_t>(G);
            for (i32 cx = x0; cx <= x1; ++cx) {
                auto& cell = cells[row + static_cast<size_t>(cx)];
                cell.push_back(f); cell.push_back(gen);
            }
        }
    };
    for (u32 f = 0; f < static_cast<u32>(ts.size()); ++f) registerTri(f);
    auto insertWithGrid = [&](u32 pi) -> bool {
        const Pt2& qp = p[pi];
        const auto& cell = cells[static_cast<size_t>(cellY(qp.y)) * static_cast<size_t>(G) + static_cast<size_t>(cellX(qp.x))];
        cands.clear();
        if (seen.size() < ts.size()) seen.resize(ts.size(), 0u);
        const u32 st = ++stamp;
        for (size_t i = 0; i < large.size(); i += 2) {
            const u32 f = large[i];
            if (f < triGen.size() && triGen[f] == large[i + 1] && seen[f] != st) { seen[f] = st; cands.push_back(f); }
        }
        for (size_t i = 0; i < cell.size(); i += 2) {
            const u32 f = cell[i];
            if (f < triGen.size() && triGen[f] == cell[i + 1] && seen[f] != st) { seen[f] = st; cands.push_back(f); }
        }
        std::sort(cands.begin(), cands.end());
        return insertPointPslg(ts, p, pi, eps, boxEps, &cands, registerTri);
    };
    for (u32 q : outer) if (!used[q]) { if (!insertWithGrid(q)) return {}; used[q] = 1u; }
    for (u32 q = 0; q < static_cast<u32>(p.size()); ++q) if (!used[q]) { if (!insertWithGrid(q)) return {}; used[q] = 1u; }
    return ts;
}

struct ConstraintEdgeEntry {
    u32 u = 0, v = 0;
    std::vector<u32> corners;
};

struct ConstraintIndex {
    std::unordered_map<u64, ConstraintEdgeEntry> edges;
    std::unordered_set<u64> constraints;
    std::vector<std::pair<u32, u32>> looseConstraints;
    std::vector<std::vector<u32>> vFaces;
};

static void indexConstraintTriangle(ConstraintIndex& idx, const std::array<u32, 3>& tri, u32 face, bool add) {
    for (u32 k = 0; k < 3u; ++k) {
        const u32 a = tri[k], b = tri[(k + 1u) % 3u];
        const u64 id = packUndirected(a, b);
        const u32 corner = face * 3u + k;
        auto& vf = idx.vFaces[a];
        if (add) {
            vf.push_back(face);
            auto it = idx.edges.find(id);
            if (it == idx.edges.end()) {
                ConstraintEdgeEntry ent{std::min(a, b), std::max(a, b), {corner}};
                idx.edges.emplace(id, std::move(ent));
            } else {
                auto& cs = it->second.corners;
                auto pos = cs.end();
                while (pos != cs.begin() && *(pos - 1) > corner) --pos;
                cs.insert(pos, corner);
            }
        } else {
            for (size_t i = 0; i < vf.size(); ++i) {
                if (vf[i] == face) { vf[i] = vf.back(); vf.pop_back(); break; }
            }
            auto it = idx.edges.find(id);
            if (it != idx.edges.end()) {
                auto& cs = it->second.corners;
                for (size_t i = 0; i < cs.size(); ++i) {
                    if (cs[i] == corner) { cs.erase(cs.begin() + static_cast<ptrdiff_t>(i)); break; }
                }
                if (cs.empty()) idx.edges.erase(it);
            }
        }
    }
}

static bool insertConstraintPslg(std::vector<std::array<u32, 3>>& ts,
                                 const std::vector<Pt2>& p,
                                 u32 a, u32 b,
                                 ConstraintIndex& idx) {
    if (a == b) return false;
    const u64 target = packUndirected(a, b);
    if (idx.edges.find(target) != idx.edges.end()) {
        idx.constraints.insert(target);
        return true;
    }
    auto crossesTarget = [&](u32 u, u32 v) {
        return u != a && u != b && v != a && v != b && properIntersect2d(p[a], p[b], p[u], p[v]);
    };
    for (const auto& [q, r] : idx.looseConstraints) {
        if (q != a && q != b && r != a && r != b && properIntersect2d(p[a], p[b], p[q], p[r])) return false;
    }
    struct QueueEdge { u32 u, v, firstCorner; };
    std::vector<QueueEdge> queue;
    i32 curFace = -1;
    u32 curU = 0, curV = 0;
    for (u32 f : idx.vFaces[a]) {
        const auto& t = ts[f];
        const u32 u = t[0] == a ? t[1] : (t[1] == a ? t[2] : t[0]);
        const u32 v = t[0] == a ? t[2] : (t[1] == a ? t[0] : t[1]);
        if (crossesTarget(u, v)) { curFace = static_cast<i32>(f); curU = u; curV = v; break; }
    }
    if (curFace < 0) return false;
    bool reachedB = false;
    const size_t maxSteps = ts.size() + 1u;
    for (size_t step = 0; step < maxSteps; ++step) {
        const u64 id = packUndirected(curU, curV);
        auto it = idx.edges.find(id);
        if (it == idx.edges.end() || it->second.corners.size() != 2u || idx.constraints.contains(id)) return false;
        queue.push_back({it->second.u, it->second.v, it->second.corners[0]});
        const u32 f0 = it->second.corners[0] / 3u, f1 = it->second.corners[1] / 3u;
        const u32 nextFace = (static_cast<i32>(f0) == curFace) ? f1 : f0;
        const u32 w = oppVert(ts[nextFace], curU, curV);
        if (w == b) { reachedB = true; break; }
        if (crossesTarget(curU, w)) { curFace = static_cast<i32>(nextFace); curV = w; }
        else if (crossesTarget(curV, w)) { curFace = static_cast<i32>(nextFace); curU = w; }
        else return false;
    }
    if (!reachedB) return false;
    std::sort(queue.begin(), queue.end(), [](const QueueEdge& s, const QueueEdge& t) {
        return s.firstCorner < t.firstCorner;
    });

    const size_t limit = std::max<size_t>(64u, ts.size() * ts.size() * 2u);
    size_t stalled = 0;
    for (size_t head = 0; head < queue.size() && head < limit && idx.edges.find(target) == idx.edges.end(); ++head) {
        if (stalled > queue.size() - head + 1u) break;
        const u32 u = queue[head].u, v = queue[head].v;
        const u64 id = packUndirected(u, v);
        auto it = idx.edges.find(id);
        if (it == idx.edges.end() || it->second.corners.size() != 2u || idx.constraints.contains(id) || !crossesTarget(u, v)) continue;
        const u32 f = it->second.corners[0] / 3u, g = it->second.corners[1] / 3u;
        const u32 x = oppVert(ts[f], u, v), y = oppVert(ts[g], u, v);
        const u64 nk = packUndirected(x, y);
        if (x == y || idx.constraints.contains(nk) || idx.edges.find(nk) != idx.edges.end() ||
            !properIntersect2d(p[u], p[v], p[x], p[y])) {
            queue.push_back({u, v, 0u});
            ++stalled;
            continue;
        }
        bool crosses = false;
        for (const auto& [q, r] : idx.looseConstraints) {
            if (q != x && q != y && r != x && r != y && properIntersect2d(p[x], p[y], p[q], p[r])) {
                crosses = true;
                break;
            }
        }
        if (crosses) {
            queue.push_back({u, v, 0u});
            ++stalled;
            continue;
        }
        stalled = 0;
        indexConstraintTriangle(idx, ts[f], f, false);
        indexConstraintTriangle(idx, ts[g], g, false);
        ts[f] = ccwTri(x, y, u, p);
        ts[g] = ccwTri(y, x, v, p);
        indexConstraintTriangle(idx, ts[f], f, true);
        indexConstraintTriangle(idx, ts[g], g, true);
        if (crossesTarget(x, y)) queue.push_back({x, y, 0u});
    }
    if (idx.edges.find(target) == idx.edges.end()) return false;
    idx.constraints.insert(target);
    return true;
}

// --- Fast prepared face-split helpers (K=1..4) ---

static inline f64 orient2Node(const SplitPrepNode& a, const SplitPrepNode& b, const SplitPrepNode& c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}
static inline f64 dist2Node(const SplitPrepNode& a, const SplitPrepNode& b) {
    const f64 dx = a.x - b.x, dy = a.y - b.y;
    return dx * dx + dy * dy;
}
static inline bool onSegNode(const SplitPrepNode& p, const SplitPrepNode& a, const SplitPrepNode& b, f64 e) {
    return std::abs(orient2Node(a, b, p)) <= e &&
           p.x >= std::min(a.x, b.x) - e && p.x <= std::max(a.x, b.x) + e &&
           p.y >= std::min(a.y, b.y) - e && p.y <= std::max(a.y, b.y) + e;
}
static inline bool unsafeSegs(const SplitPrepNode& a, const SplitPrepNode& b,
                              const SplitPrepNode& c, const SplitPrepNode& d, f64 e) {
    const f64 a1 = orient2Node(a, b, c), a2 = orient2Node(a, b, d);
    const f64 c1 = orient2Node(c, d, a), c2 = orient2Node(c, d, b);
    if (((a1 > e && a2 < -e) || (a1 < -e && a2 > e)) &&
        ((c1 > e && c2 < -e) || (c1 < -e && c2 > e))) return true;
    return onSegNode(c, a, b, e) || onSegNode(d, a, b, e) || onSegNode(a, c, d, e) || onSegNode(b, c, d, e);
}
static int indexOfInt(const std::vector<int>& v, int x) {
    for (size_t i = 0; i < v.size(); ++i) if (v[i] == x) return static_cast<int>(i);
    return -1;
}
static bool splitChordPoly(std::vector<std::vector<int>>& ps, int a, int b) {
    if (ps.empty() || ps.size() >= 8) return false;
    int f = -1, ia = -1, ib = -1;
    for (size_t k = 0; k < ps.size(); ++k) {
        const int x2 = indexOfInt(ps[k], a), y2 = indexOfInt(ps[k], b);
        if (x2 < 0 || y2 < 0) continue;
        const int n = static_cast<int>(ps[k].size());
        const int d = (x2 - y2 + n) % n;
        if (!(d == 1 || d == n - 1)) {
            if (f >= 0) return false;
            f = static_cast<int>(k); ia = x2; ib = y2;
        }
    }
    if (f < 0) return false;
    const auto q = ps[f];
    const int n = static_cast<int>(q.size());
    std::vector<int> x, y;
    int i = ia;
    x.push_back(q[i]);
    while (i != ib) { i = (i + 1) % n; x.push_back(q[i]); }
    i = ib;
    y.push_back(q[i]);
    while (i != ia) { i = (i + 1) % n; y.push_back(q[i]); }
    ps[f] = std::move(x);
    ps.push_back(std::move(y));
    return true;
}
static bool fanPoly(const std::vector<int>& p, const SplitPrepInput& input, std::vector<std::array<int, 3>>& out) {
    const int n = static_cast<int>(p.size());
    if (n < 3) return false;
    if (n == 3) {
        if (orient2Node(input.node[p[0]], input.node[p[1]], input.node[p[2]]) <= 1e-13) return false;
        out.push_back({p[0], p[1], p[2]});
        return true;
    }
    int root = -1;
    f64 best = -1e300;
    for (int z = 0; z < n; ++z) {
        f64 mn = 1e300;
        for (int j = 1; j + 1 < n; ++j) {
            mn = std::min(mn, orient2Node(input.node[p[z]], input.node[p[(z + j) % n]], input.node[p[(z + j + 1) % n]]));
        }
        if (mn > best) { best = mn; root = z; }
    }
    if (best <= 1e-13) return false;
    for (int j = 1; j + 1 < n; ++j) {
        out.push_back({p[root], p[(root + j) % n], p[(root + j + 1) % n]});
    }
    return true;
}
static f64 polyAreaNode(const std::vector<int>& p, const SplitPrepInput& input) {
    f64 s = 0.0;
    const size_t n = p.size();
    for (size_t i = 0; i < n; ++i) {
        const auto& a = input.node[p[i]];
        const auto& b = input.node[p[(i + 1) % n]];
        s += a.x * b.y - a.y * b.x;
    }
    return s;
}
static bool earPoly(std::vector<int> p, const SplitPrepInput& input, std::vector<std::array<int, 3>>& out) {
    if (p.size() < 3 || p.size() > 16) return false;
    if (polyAreaNode(p, input) < 0.0) std::reverse(p.begin(), p.end());
    int g = 0;
    while (p.size() > 3 && g++ < 64) {
        bool cut = false;
        const size_t n = p.size();
        for (size_t i = 0; i < n; ++i) {
            const int a = p[(i + n - 1) % n], b = p[i], c = p[(i + 1) % n];
            const auto& A = input.node[a]; const auto& B = input.node[b]; const auto& C = input.node[c];
            if (orient2Node(A, B, C) <= 1e-13) continue;
            bool block = false;
            for (int q : p) {
                if (q != a && q != b && q != c) {
                    const auto& P = input.node[q];
                    if (orient2Node(A, B, P) >= -1e-13 && orient2Node(B, C, P) >= -1e-13 && orient2Node(C, A, P) >= -1e-13) {
                        block = true;
                        break;
                    }
                }
            }
            if (!block) {
                out.push_back({a, b, c});
                p.erase(p.begin() + static_cast<ptrdiff_t>(i));
                cut = true;
                break;
            }
        }
        if (!cut) return false;
    }
    if (p.size() != 3 || orient2Node(input.node[p[0]], input.node[p[1]], input.node[p[2]]) <= 1e-13) return false;
    out.push_back({p[0], p[1], p[2]});
    return true;
}
static bool arcPoly(const std::vector<int>& p, int a, int b, std::vector<int>& x) {
    int i = indexOfInt(p, a), ib = indexOfInt(p, b);
    const int n = static_cast<int>(p.size());
    if (n < 2 || i < 0 || ib < 0) return false;
    x.clear();
    x.push_back(a);
    for (int g = 0; i != ib && g <= n; ++g) {
        i = (i + 1) % n;
        x.push_back(p[i]);
    }
    return i == ib;
}
static bool splitPathPoly(std::vector<std::vector<int>>& ps, const std::vector<int>& path) {
    if (path.size() < 2 || path.size() > 6 || ps.empty() || ps.size() >= 8) return false;
    const int a = path.front(), b = path.back();
    int f = -1;
    for (size_t i = 0; i < ps.size(); ++i) {
        if (indexOfInt(ps[i], a) >= 0 && indexOfInt(ps[i], b) >= 0) {
            if (f >= 0) return false;
            f = static_cast<int>(i);
        }
    }
    if (f < 0) return false;
    const auto q = ps[f];
    std::vector<int> ab, ba;
    if (!arcPoly(q, a, b, ab) || !arcPoly(q, b, a, ba)) return false;
    if (path.size() == 2) {
        const int ia = indexOfInt(q, a), ib = indexOfInt(q, b), n = static_cast<int>(q.size());
        const int d = (ia - ib + n) % n;
        if (d == 1 || d == n - 1) return false;
    }
    for (int i = static_cast<int>(path.size()) - 2; i >= 1; --i) ab.push_back(path[i]);
    for (size_t i = 1; i + 1 < path.size(); ++i) ba.push_back(path[i]);
    ps[f] = std::move(ab);
    ps.push_back(std::move(ba));
    return true;
}

static bool flatTriangle(std::span<const f32> p, size_t a, size_t b, size_t c) {
    auto delta = [&](size_t v, size_t axis) { return static_cast<f64>(p[v*3 + axis]) - p[a*3 + axis]; };
    const f64 x = delta(b, 0), y = delta(b, 1), z = delta(b, 2);
    const f64 X = delta(c, 0), Y = delta(c, 1), Z = delta(c, 2);
    return y * Z == z * Y && z * X == x * Z && x * Y == y * X;
}

static bool conformBooleanBoundary(CleanFloatResult& mesh, bool exact) {
    const auto& p = mesh.positions;
    const auto& ix = mesh.indices;
    const u32 F = static_cast<u32>(ix.size() / 3u);
    struct BEdge { u32 a = 0, b = 0, count = 0; };
    std::unordered_map<u64, BEdge> edges;
    edges.reserve(static_cast<size_t>(F) * 2u);
    for (u32 f = 0; f < F; ++f) {
        for (u32 k = 0; k < 3u; ++k) {
            const u32 a = ix[static_cast<size_t>(f) * 3u + k];
            const u32 b = ix[static_cast<size_t>(f) * 3u + (k + 1u) % 3u];
            const u64 key = packUndirected(a, b);
            auto it = edges.find(key);
            if (it != edges.end()) ++it->second.count;
            else edges.emplace(key, BEdge{a, b, 1u});
        }
    }
    std::vector<BEdge> boundary;
    for (const auto& [k, e] : edges) if (e.count == 1u) boundary.push_back(e);
    if (boundary.empty()) return false;

    std::unordered_set<u32> vertSet;
    std::vector<u32> vertices;
    for (const auto& e : boundary) {
        if (vertSet.insert(e.a).second) vertices.push_back(e.a);
        if (vertSet.insert(e.b).second) vertices.push_back(e.b);
    }
    // Query the narrowest axis interval of each edge, then test exact incidence in 3D.
    std::array<std::vector<u32>, 3> sorted;
    for (size_t k = 0; k < 3; ++k) {
        sorted[k] = vertices;
        std::sort(sorted[k].begin(), sorted[k].end(), [&](size_t a, size_t b) { return p[a*3+k] < p[b*3+k]; });
    }
    const Bounds3 B = computeBoundsF(p);
    const f64 eps = exact ? 0.0 : std::max({B.maxx - B.minx, B.maxy - B.miny, B.maxz - B.minz}) * 2e-7;

    std::unordered_map<u64, std::vector<u32>> splits;
    for (const auto& e : boundary) {
        const size_t a = static_cast<size_t>(e.a) * 3u;
        const size_t b = static_cast<size_t>(e.b) * 3u;
        const f64 dx = static_cast<f64>(p[b]) - static_cast<f64>(p[a]);
        const f64 dy = static_cast<f64>(p[b + 1]) - static_cast<f64>(p[a + 1]);
        const f64 dz = static_cast<f64>(p[b + 2]) - static_cast<f64>(p[a + 2]);
        const f64 L = dx * dx + dy * dy + dz * dz;
        if (L == 0.0) continue;
        std::vector<std::pair<f64, u32>> pts;
        const f64 endpointGuard = exact ? 0.0 : 1e-7;
        std::span<const u32> candidates(vertices);
        for (size_t k = 0; k < 3; ++k) {
            const auto& ids = sorted[k];
            const auto lo = std::lower_bound(ids.begin(), ids.end(), std::min(p[a+k], p[b+k]) - eps,
                [&](size_t v, f64 value) { return p[v*3+k] < value; });
            const auto hi = std::upper_bound(lo, ids.end(), std::max(p[a+k], p[b+k]) + eps,
                [&](f64 value, size_t v) { return value < p[v*3+k]; });
            if (static_cast<size_t>(hi - lo) < candidates.size()) candidates = {lo, hi};
        }
        for (u32 v : candidates) {
            if (v == e.a || v == e.b) continue;
            const size_t at = static_cast<size_t>(v) * 3u;
            const f64 vx = static_cast<f64>(p[at]) - static_cast<f64>(p[a]);
            const f64 vy = static_cast<f64>(p[at + 1]) - static_cast<f64>(p[a + 1]);
            const f64 vz = static_cast<f64>(p[at + 2]) - static_cast<f64>(p[a + 2]);
            const f64 t = (vx * dx + vy * dy + vz * dz) / L;
            if (t <= endpointGuard || t >= 1.0 - endpointGuard) continue;
            bool onLine = false;
            if (exact) {
                onLine = (vy * dz - vz * dy == 0.0) && (vz * dx - vx * dz == 0.0) && (vx * dy - vy * dx == 0.0);
            } else {
                onLine = std::hypot(vx - t * dx, vy - t * dy, vz - t * dz) <= eps;
            }
            if (onLine) pts.emplace_back(t, v);
        }
        if (!pts.empty()) {
            std::sort(pts.begin(), pts.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
            std::vector<u32> ids;
            ids.reserve(pts.size());
            for (const auto& q : pts) ids.push_back(q.second);
            const u64 dirKey = (static_cast<u64>(e.a) << 32) | static_cast<u64>(e.b);
            splits.emplace(dirKey, std::move(ids));
        }
    }
    if (splits.empty()) return false;

    std::vector<u32> outIx, outMats;
    std::vector<i32> outSrcs;
    outIx.reserve(ix.size() + splits.size() * 6u);
    outMats.reserve(F + splits.size() * 2u);
    outSrcs.reserve(F + splits.size() * 2u);

    for (u32 f = 0; f < F; ++f) {
        const u32 tri[3] = {ix[static_cast<size_t>(f) * 3u], ix[static_cast<size_t>(f) * 3u + 1u], ix[static_cast<size_t>(f) * 3u + 2u]};
        std::vector<u32> poly;
        for (int k = 0; k < 3; ++k) {
            const u32 a = tri[k], b = tri[(k + 1) % 3];
            poly.push_back(a);
            const u64 dirKey = (static_cast<u64>(a) << 32) | static_cast<u64>(b);
            if (auto it = splits.find(dirKey); it != splits.end()) {
                poly.insert(poly.end(), it->second.begin(), it->second.end());
            }
        }
        if (poly.size() == 3u) {
            outIx.push_back(tri[0]); outIx.push_back(tri[1]); outIx.push_back(tri[2]);
            outMats.push_back(mesh.triangleMaterials[f]);
            outSrcs.push_back(f < mesh.triangleSources.size() ? mesh.triangleSources[f] : 0);
        } else {
            const size_t ax = static_cast<size_t>(tri[0]) * 3u;
            const size_t bx = static_cast<size_t>(tri[1]) * 3u;
            const size_t cx = static_cast<size_t>(tri[2]) * 3u;
            const f64 ux = p[bx] - p[ax], uy = p[bx + 1] - p[ax + 1], uz = p[bx + 2] - p[ax + 2];
            const f64 vx = p[cx] - p[ax], vy = p[cx + 1] - p[ax + 1], vz = p[cx + 2] - p[ax + 2];
            const f64 nx = std::abs(uy * vz - uz * vy);
            const f64 ny = std::abs(uz * vx - ux * vz);
            const f64 nz = std::abs(ux * vy - uy * vx);
            const int drop = (nx >= ny && nx >= nz) ? 0 : (ny >= nz ? 1 : 2);
            const int ax0 = drop == 0 ? 1 : 0;
            const int ax1 = drop == 2 ? 1 : 2;
            std::vector<f64> xy(poly.size() * 2u);
            std::vector<Pt2> pts(poly.size());
            std::vector<u32> outer(poly.size());
            for (size_t i = 0; i < poly.size(); ++i) {
                const size_t vo = static_cast<size_t>(poly[i]) * 3u;
                xy[i * 2u] = p[vo + ax0];
                xy[i * 2u + 1u] = p[vo + ax1];
                pts[i] = {p[vo + ax0], p[vo + ax1]};
                outer[i] = static_cast<u32>(i);
            }
            const bool rev = area2Poly(pts, outer) < 0.0;
            if (rev) std::reverse(outer.begin(), outer.end());
            const PslgResult tr = triangulatePSLGCore(xy, outer, {});
            if (!tr.ok) return false;
            for (const auto& t : tr.tris) {
                u32 q0 = poly[t[0]], q1 = poly[t[1]], q2 = poly[t[2]];
                if (rev) std::swap(q1, q2);
                outIx.push_back(q0); outIx.push_back(q1); outIx.push_back(q2);
                outMats.push_back(mesh.triangleMaterials[f]);
                outSrcs.push_back(f < mesh.triangleSources.size() ? mesh.triangleSources[f] : 0);
            }
        }
    }
    FloatCheckResult chk{};
    if (!booleanFloatMeshCheck(p, outIx, true, chk)) return false;
    mesh.check = std::move(chk);
    mesh.indices = std::move(outIx);
    mesh.triangleMaterials = std::move(outMats);
    mesh.triangleSources = std::move(outSrcs);
    mesh.check.conformedEdges = static_cast<u32>(splits.size());
    return true;
}

} // namespace

// =============================================================================
// detail implementations
// =============================================================================

namespace detail {

f64 pointTriangleDistanceSq(f64 px, f64 py, f64 pz,
                            f64 ax, f64 ay, f64 az,
                            f64 bx, f64 by, f64 bz,
                            f64 cx, f64 cy, f64 cz) {
    const f64 abx = bx - ax, aby = by - ay, abz = bz - az;
    const f64 acx = cx - ax, acy = cy - ay, acz = cz - az;
    const f64 apx = px - ax, apy = py - ay, apz = pz - az;
    const f64 d1 = abx * apx + aby * apy + abz * apz;
    const f64 d2 = acx * apx + acy * apy + acz * apz;
    if (d1 <= 0.0 && d2 <= 0.0) return apx * apx + apy * apy + apz * apz;
    const f64 bpx = px - bx, bpy = py - by, bpz = pz - bz;
    const f64 d3 = abx * bpx + aby * bpy + abz * bpz;
    const f64 d4 = acx * bpx + acy * bpy + acz * bpz;
    if (d3 >= 0.0 && d4 <= d3) return bpx * bpx + bpy * bpy + bpz * bpz;
    const f64 vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) {
        const f64 v2 = d1 / (d1 - d3);
        const f64 dx2 = px - (ax + v2 * abx), dy2 = py - (ay + v2 * aby), dz2 = pz - (az + v2 * abz);
        return dx2 * dx2 + dy2 * dy2 + dz2 * dz2;
    }
    const f64 cpx = px - cx, cpy = py - cy, cpz = pz - cz;
    const f64 d5 = abx * cpx + aby * cpy + abz * cpz;
    const f64 d6 = acx * cpx + acy * cpy + acz * cpz;
    if (d6 >= 0.0 && d5 <= d6) return cpx * cpx + cpy * cpy + cpz * cpz;
    const f64 vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) {
        const f64 w2 = d2 / (d2 - d6);
        const f64 dx2 = px - (ax + w2 * acx), dy2 = py - (ay + w2 * acy), dz2 = pz - (az + w2 * acz);
        return dx2 * dx2 + dy2 * dy2 + dz2 * dz2;
    }
    const f64 va = d3 * d6 - d5 * d4;
    if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) {
        const f64 w2 = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        const f64 dx2 = px - (bx + w2 * (cx - bx)), dy2 = py - (by + w2 * (cy - by)), dz2 = pz - (bz + w2 * (cz - bz));
        return dx2 * dx2 + dy2 * dy2 + dz2 * dz2;
    }
    const f64 den = 1.0 / (va + vb + vc);
    const f64 v = vb * den, w = vc * den;
    const f64 dx = px - (ax + abx * v + acx * w);
    const f64 dy = py - (ay + aby * v + acy * w);
    const f64 dz = pz - (az + abz * v + acz * w);
    return dx * dx + dy * dy + dz * dz;
}

PointClass classifyPoint(const PreparedMesh& M, f64 px, f64 py, f64 pz) {
    int yes = 0, no = 0;
    for (int i = 0; i < 45; i += 3) {
        const int v = rayVote(M, px, py, pz, kClassifyDirs[i], kClassifyDirs[i + 1], kClassifyDirs[i + 2]);
        if (v >= 0) {
            if (v) ++yes; else ++no;
        }
    }
    const int n = yes + no;
    if (n < 5) return {-1, 0.0};
    const f64 confidence = static_cast<f64>(std::abs(yes - no)) / static_cast<f64>(n);
    return {yes > no ? 1 : 0, confidence};
}

bool splitPrepared(const SplitPrepInput& input, std::vector<std::array<int, 3>>& out) {
    out.clear();
    const int K = input.K;
    if (K < 1 || K > 4) return false;
    for (int i = 0; i < K; ++i) {
        const auto [sa, sb] = input.seg[i];
        if (sa == sb || dist2Node(input.node[sa], input.node[sb]) <= 1e-22) return false;
        for (int j = 0; j < i; ++j) {
            const auto [ta, tb] = input.seg[j];
            if ((sa == ta && sb == tb) || (sa == tb && sb == ta)) return false;
        }
    }
    std::array<u8, 11> used{};
    for (int i = 0; i < K; ++i) { used[input.seg[i].first] = 1; used[input.seg[i].second] = 1; }
    for (int i = 0; i < input.n; ++i) if (used[i]) {
        for (int j = i + 1; j < input.n; ++j) if (used[j] && dist2Node(input.node[i], input.node[j]) <= 1e-22) return false;
    }
    for (int i = 0; i < K; ++i) {
        for (int j = i + 1; j < K; ++j) {
            const auto [sa, sb] = input.seg[i];
            const auto [ta, tb] = input.seg[j];
            int ns = 0, sh = 255;
            if (sa == ta || sa == tb) { ++ns; sh = sa; }
            if (sb == ta || sb == tb) { ++ns; sh = sb; }
            if (ns > 1) return false;
            if (ns) {
                const int a = sa == sh ? sb : sa, b = ta == sh ? tb : ta;
                const auto& S = input.node[sh]; const auto& A = input.node[a]; const auto& B = input.node[b];
                if (std::abs(orient2Node(S, A, B)) <= 1e-11) {
                    const f64 x0 = A.x - S.x, x1 = A.y - S.y, y0 = B.x - S.x, y1 = B.y - S.y;
                    if (x0 * y0 + x1 * y1 > 0.0) return false;
                }
            } else if (unsafeSegs(input.node[sa], input.node[sb], input.node[ta], input.node[tb], 1e-11)) {
                return false;
            }
        }
    }
    std::vector<std::pair<f64, int>> bo{{0.0, 0}, {1.0, 1}, {2.0, 2}};
    for (int i = 3; i < input.n; ++i) if (used[i] && input.node[i].boundary) bo.emplace_back(input.node[i].s, i);
    std::sort(bo.begin(), bo.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<int> cyc;
    cyc.reserve(bo.size());
    for (const auto& q : bo) cyc.push_back(q.second);

    std::array<u8, 11> deg{};
    std::array<std::vector<int>, 11> adj{};
    for (int i = 0; i < K; ++i) {
        const int a = input.seg[i].first, b = input.seg[i].second;
        ++deg[a]; ++deg[b]; adj[a].push_back(b); adj[b].push_back(a);
    }
    bool allB = true;
    for (int i = 0; i < input.n; ++i) if (used[i]) allB = allB && input.node[i].boundary;
    if (allB) {
        std::vector<std::vector<int>> ps2{cyc};
        for (int i = 0; i < K; ++i) if (!splitChordPoly(ps2, input.seg[i].first, input.seg[i].second)) return false;
        for (const auto& p : ps2) if (!fanPoly(p, input, out)) return false;
        return static_cast<int>(ps2.size()) == K + 1;
    }
    if (K >= 3) {
        int h = -1, nh = 0, nused = 0;
        for (int i = 0; i < input.n; ++i) if (used[i]) {
            ++nused;
            if (deg[i] == K) { h = i; ++nh; }
        }
        if (nh == 1 && nused == K + 1 && !input.node[h].boundary) {
            bool ok = true;
            for (int i = 0; i < input.n; ++i) if (used[i] && i != h) ok = ok && (deg[i] == 1 && input.node[i].boundary);
            if (ok) {
                for (size_t i = 0; i < cyc.size(); ++i) out.push_back({cyc[i], cyc[(i + 1) % cyc.size()], h});
                return true;
            }
        }
    }
    for (int i = 0; i < input.n; ++i) {
        if (used[i] && (deg[i] > 2 || (!input.node[i].boundary && deg[i] != 2) || (deg[i] == 1 && !input.node[i].boundary))) {
            return false;
        }
    }
    std::array<u8, 11> seen{};
    std::vector<std::vector<int>> paths;
    for (int root = 0; root < input.n; ++root) if (used[root] && !seen[root]) {
        std::vector<int> st{root}, comp;
        seen[root] = 1;
        while (!st.empty()) {
            const int x = st.back(); st.pop_back();
            comp.push_back(x);
            for (int y : adj[x]) if (!seen[y]) { seen[y] = 1; st.push_back(y); }
        }
        int start = -1, ends = 0;
        for (int x : comp) if (deg[x] == 1) { start = x; ++ends; }
        if (ends != 2) return false;
        std::vector<int> path;
        int prev = -1, cur = start;
        for (;;) {
            path.push_back(cur);
            int nx = -1, nc = 0;
            for (int y : adj[cur]) if (y != prev) { nx = y; ++nc; }
            if (!nc) break;
            if (nc != 1) return false;
            prev = cur; cur = nx;
        }
        if (path.size() != comp.size() || !input.node[path.front()].boundary || !input.node[path.back()].boundary) return false;
        for (size_t z = 1; z + 1 < path.size(); ++z) if (input.node[path[z]].boundary) return false;
        paths.push_back(std::move(path));
    }
    auto rank = [&](int id) { return indexOfInt(cyc, id); };
    std::sort(paths.begin(), paths.end(), [&](const std::vector<int>& a, const std::vector<int>& b) {
        int a0 = rank(a.front()), a1 = rank(a.back()), b0 = rank(b.front()), b1 = rank(b.back());
        if (a0 > a1) std::swap(a0, a1);
        if (b0 > b1) std::swap(b0, b1);
        return a0 == b0 ? (a1 < b1) : (a0 < b0);
    });
    if (paths.size() > 4) return false;
    std::vector<std::vector<int>> ps{cyc};
    for (const auto& p : paths) if (!splitPathPoly(ps, p)) return false;
    for (const auto& p : ps) if (!earPoly(p, input, out)) return false;
    return ps.size() == paths.size() + 1;
}

bool splitPreparedK2(const SplitPrepInput& input, std::vector<std::array<int, 3>>& out) {
    out.clear();
    if (input.K != 2) return false;
    const auto [s0a, s0b] = input.seg[0];
    const auto [s1a, s1b] = input.seg[1];
    if (s0a == s0b || s1a == s1b ||
        dist2Node(input.node[s0a], input.node[s0b]) <= 1e-22 ||
        dist2Node(input.node[s1a], input.node[s1b]) <= 1e-22) return false;
    if ((s0a == s1a && s0b == s1b) || (s0a == s1b && s0b == s1a)) return false;
    std::vector<int> uniq;
    for (int q : {s0a, s0b, s1a, s1b}) if (indexOfInt(uniq, q) < 0) uniq.push_back(q);
    for (size_t i = 0; i < uniq.size(); ++i)
        for (size_t j = i + 1; j < uniq.size(); ++j)
            if (dist2Node(input.node[uniq[i]], input.node[uniq[j]]) <= 1e-22) return false;
    int sh = 255, ns = 0;
    if (s0a == s1a || s0a == s1b) { sh = s0a; ++ns; }
    if (s0b == s1a || s0b == s1b) { sh = s0b; ++ns; }
    if (ns > 1) return false;
    if (ns) {
        const int a = s0a == sh ? s0b : s0a, b = s1a == sh ? s1b : s1a;
        const auto& S = input.node[sh]; const auto& A = input.node[a]; const auto& B = input.node[b];
        if (std::abs(orient2Node(S, A, B)) <= 1e-11) {
            const f64 x0 = A.x - S.x, x1 = A.y - S.y, y0 = B.x - S.x, y1 = B.y - S.y;
            if (x0 * y0 + x1 * y1 > 0.0) return false;
        }
    } else if (unsafeSegs(input.node[s0a], input.node[s0b], input.node[s1a], input.node[s1b], 1e-11)) {
        return false;
    }
    if (uniq.size() == 3 && ns == 1 && !input.node[sh].boundary) {
        const int a = s0a == sh ? s0b : s0a, b = s1a == sh ? s1b : s1a;
        if (!input.node[a].boundary || !input.node[b].boundary) return false;
        std::vector<std::pair<f64, int>> bo2{{0.0, 0}, {1.0, 1}, {2.0, 2}};
        for (int q : {a, b}) if (q > 2) bo2.emplace_back(input.node[q].s, q);
        std::sort(bo2.begin(), bo2.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
        for (size_t i = 0; i < bo2.size(); ++i) {
            out.push_back({bo2[i].second, bo2[(i + 1) % bo2.size()].second, sh});
        }
        return true;
    }
    for (int q : uniq) if (!input.node[q].boundary) return false;
    std::vector<std::pair<f64, int>> bo{{0.0, 0}, {1.0, 1}, {2.0, 2}};
    for (int q : uniq) if (q > 2) bo.emplace_back(input.node[q].s, q);
    std::sort(bo.begin(), bo.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
    std::vector<int> cyc;
    for (const auto& x : bo) cyc.push_back(x.second);
    std::vector<std::vector<int>> ps{std::move(cyc)};
    if (!splitChordPoly(ps, s0a, s0b) || !splitChordPoly(ps, s1a, s1b) || ps.size() != 3) return false;
    for (const auto& p : ps) if (!fanPoly(p, input, out)) return false;
    return true;
}

template <typename ScalarT>
static DefectMap collectDefectsImpl(const std::vector<ScalarT>& positions, const std::vector<u32>& indices) {
    struct EdgeAcc { u32 count = 0; i32 sign = 0; u32 a = 0; u32 b = 0; };
    std::unordered_map<u64, EdgeAcc> edges;
    edges.reserve(indices.size());
    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        for (size_t k = 0; k < 3; ++k) {
            const u32 a = indices[i + k], b = indices[i + (k + 1) % 3];
            auto& v = edges[packUndirected(a, b)];
            if (v.count == 0u) { v.a = a; v.b = b; }
            ++v.count;
            v.sign += (a < b ? 1 : -1);
        }
    }
    DefectMap defects;
    for (const auto& [k, v] : edges) {
        (void)k;
        if (v.count != 2u || v.sign != 0) {
            const size_t ao = static_cast<size_t>(v.a) * 3u;
            const size_t bo = static_cast<size_t>(v.b) * 3u;
            const DefectEdgeKey dk = makeDefectKey(
                static_cast<f32>(positions[ao]), static_cast<f32>(positions[ao + 1]), static_cast<f32>(positions[ao + 2]),
                static_cast<f32>(positions[bo]), static_cast<f32>(positions[bo + 1]), static_cast<f32>(positions[bo + 2]));
            defects[dk] = {v.count, static_cast<u32>(std::abs(v.sign))};
        }
    }
    return defects;
}

DefectMap collectBooleanDefectsD(const std::vector<f64>& positions, const std::vector<u32>& indices) {
    return collectDefectsImpl(positions, indices);
}
DefectMap collectBooleanDefectsF(const std::vector<f32>& positions, const std::vector<u32>& indices) {
    return collectDefectsImpl(positions, indices);
}

bool inheritedBooleanMesh(const std::vector<f32>& positions,
                          const std::vector<u32>& indices,
                          const std::vector<u32>& triangleMaterials,
                          const std::vector<i32>& triangleSources,
                          const DefectMap& inputDefects,
                          CleanFloatResult& out) {
    if (inputDefects.empty()) return false;
    const DefectMap defects = collectBooleanDefectsF(positions, indices);
    bool unoriented = false;
    for (const auto& [k, info] : inputDefects) {
        (void)k;
        if (info.count > 2u) { unoriented = true; break; }
    }
    u32 orientationWarnings = 0, inheritedDefects = 0, boundaryEdges = 0, nonManifoldEdges = 0, newDefects = 0;
    for (const auto& [key, info] : defects) {
        if (info.count == 1u) ++boundaryEdges;
        else if (info.count > 2u) ++nonManifoldEdges;
        auto it = inputDefects.find(key);
        if (it != inputDefects.end() && it->second.count == info.count && (it->second.absSign == info.absSign || unoriented)) {
            ++inheritedDefects;
            continue;
        }
        if (unoriented && info.count == 2u && info.absSign != 0u) {
            ++orientationWarnings;
            continue;
        }
        ++newDefects;
    }
    out.positions = positions;
    out.indices = indices;
    out.triangleMaterials = triangleMaterials.size() == indices.size() / 3u
                                ? triangleMaterials
                                : std::vector<u32>(indices.size() / 3u, 0u);
    out.triangleSources = triangleSources;
    out.check = FloatCheckResult{};
    out.check.ok = true;
    out.check.hasInheritedDefects = true;
    out.check.inheritedDefects = inheritedDefects;
    out.check.newDefectCount = newDefects;
    out.check.orientationWarnings = orientationWarnings;
    out.check.boundaryEdges = boundaryEdges;
    out.check.nonManifoldEdges = nonManifoldEdges;
    out.check.topologyValid = defects.empty();
    out.check.fastPath = true;
    return true;
}

bool cleanBooleanFloatMesh(const std::vector<f32>& positions,
                           const std::vector<u32>& indices,
                           bool expectsClosed,
                           const std::vector<u32>& triangleMaterials,
                           const std::vector<i32>& triangleSources,
                           CleanFloatResult& out,
                           std::string& outError) {
    FloatCheckResult exact{};
    if (booleanFloatMeshCheck(positions, indices, expectsClosed, exact)) {
        out.positions = positions;
        out.indices = indices;
        out.triangleMaterials = triangleMaterials.size() == indices.size() / 3u
                                    ? triangleMaterials
                                    : std::vector<u32>(indices.size() / 3u, 0u);
        out.triangleSources = triangleSources;
        out.check = std::move(exact);
        return true;
    }
    const u32 count = static_cast<u32>(positions.size() / 3u);
    const Bounds3 b = computeBoundsF(positions);
    const f64 extent = std::max({1.0, b.maxx - b.minx, b.maxy - b.miny, b.maxz - b.minz});

    auto packCell = [](i64 cx, i64 cy, i64 cz) -> u64 {
        const u64 ux = static_cast<u64>(cx) & 0x1FFFFFull;
        const u64 uy = static_cast<u64>(cy) & 0x1FFFFFull;
        const u64 uz = static_cast<u64>(cz) & 0x1FFFFFull;
        return ux | (uy << 21) | (uz << 42);
    };

    auto attempt = [&](f64 tolerance) -> CleanFloatResult {
        std::vector<u32> remap(count, 0u);
        std::vector<f32> cleanPositions;
        cleanPositions.reserve(positions.size());
        std::unordered_map<u64, std::vector<u32>> cells;
        if (tolerance) cells.reserve(count);
        else cleanPositions = positions;
        const f64 tolSq = tolerance * tolerance;
        for (u32 i = 0; i < count; ++i) {
            const f64 x = positions[static_cast<size_t>(i) * 3u];
            const f64 y = positions[static_cast<size_t>(i) * 3u + 1u];
            const f64 z = positions[static_cast<size_t>(i) * 3u + 2u];
            if (!tolerance) {
                remap[i] = i;
                continue;
            }
            const i64 cx = static_cast<i64>(std::floor(x / tolerance));
            const i64 cy = static_cast<i64>(std::floor(y / tolerance));
            const i64 cz = static_cast<i64>(std::floor(z / tolerance));
            i32 rep = -1;
            f64 best2 = tolSq;
            for (i64 dx = -1; dx <= 1; ++dx)
                for (i64 dy = -1; dy <= 1; ++dy)
                    for (i64 dz = -1; dz <= 1; ++dz) {
                        auto it = cells.find(packCell(cx + dx, cy + dy, cz + dz));
                        if (it == cells.end()) continue;
                        for (u32 q : it->second) {
                            const size_t at = static_cast<size_t>(q) * 3u;
                            const f64 ux = cleanPositions[at] - x, uy = cleanPositions[at + 1] - y, uz = cleanPositions[at + 2] - z;
                            const f64 d = ux * ux + uy * uy + uz * uz;
                            if (d <= best2) { best2 = d; rep = static_cast<i32>(q); }
                        }
                    }
            if (rep < 0) {
                rep = static_cast<i32>(cleanPositions.size() / 3u);
                cleanPositions.push_back(static_cast<f32>(x));
                cleanPositions.push_back(static_cast<f32>(y));
                cleanPositions.push_back(static_cast<f32>(z));
                cells[packCell(cx, cy, cz)].push_back(static_cast<u32>(rep));
            }
            remap[i] = static_cast<u32>(rep);
        }

        struct TriKey {
            u32 a, b, c;
            bool operator==(const TriKey&) const = default;
        };
        struct TriKeyHash {
            size_t operator()(const TriKey& k) const noexcept { return static_cast<size_t>(hash3u(k.a, k.b, k.c)); }
        };
        struct TriRec { size_t at; int parity; };
        std::unordered_map<TriKey, TriRec, TriKeyHash> triangles;
        triangles.reserve(indices.size() / 3u);
        std::vector<u32> cleanIndices, cleanMaterials;
        std::vector<i32> cleanSources;
        cleanIndices.reserve(indices.size());
        cleanMaterials.reserve(indices.size() / 3u);
        cleanSources.reserve(indices.size() / 3u);
        u32 droppedDegenerate = 0u, droppedDuplicate = 0u;

        for (size_t i = 0; i + 2 < indices.size(); i += 3) {
            const u32 a = remap[indices[i]], b = remap[indices[i + 1]], c = remap[indices[i + 2]];
            if (flatTriangle(cleanPositions, a, b, c)) { ++droppedDegenerate; continue; }
            u32 s0 = a, s1 = b, s2 = c;
            int parity = 1;
            if (s0 > s1) { std::swap(s0, s1); parity = -parity; }
            if (s1 > s2) { std::swap(s1, s2); parity = -parity; }
            if (s0 > s1) { std::swap(s0, s1); parity = -parity; }
            const TriKey tk{s0, s1, s2};
            auto it = triangles.find(tk);
            if (it != triangles.end()) {
                if (it->second.parity != parity) {
                    const size_t at = it->second.at;
                    cleanIndices[at] = cleanIndices[at + 1] = cleanIndices[at + 2] = kU32Max;
                    triangles.erase(it);
                    droppedDuplicate += 2u;
                } else {
                    ++droppedDuplicate;
                }
                continue;
            }
            triangles.emplace(tk, TriRec{cleanIndices.size(), parity});
            cleanIndices.push_back(a); cleanIndices.push_back(b); cleanIndices.push_back(c);
            const size_t fi = i / 3u;
            cleanMaterials.push_back(fi < triangleMaterials.size() ? triangleMaterials[fi] : 0u);
            cleanSources.push_back(fi < triangleSources.size() ? triangleSources[fi] : 0);
        }

        std::vector<u32> keptIndices, keptMaterials;
        std::vector<i32> keptSources;
        keptIndices.reserve(cleanIndices.size());
        keptMaterials.reserve(cleanMaterials.size());
        keptSources.reserve(cleanSources.size());
        for (size_t i = 0, t = 0; i < cleanIndices.size(); i += 3, ++t) {
            if (cleanIndices[i] != kU32Max) {
                keptIndices.push_back(cleanIndices[i]);
                keptIndices.push_back(cleanIndices[i + 1]);
                keptIndices.push_back(cleanIndices[i + 2]);
                keptMaterials.push_back(cleanMaterials[t]);
                keptSources.push_back(cleanSources[t]);
            }
        }
        std::vector<u8> used(cleanPositions.size() / 3u, 0u);
        for (u32 idx : keptIndices) used[idx] = 1u;
        std::vector<u32> compactMap(used.size(), 0u);
        std::vector<f32> compactPositions;
        compactPositions.reserve(cleanPositions.size());
        for (size_t i = 0; i < used.size(); ++i) {
            if (used[i]) {
                compactMap[i] = static_cast<u32>(compactPositions.size() / 3u);
                compactPositions.push_back(cleanPositions[i * 3u]);
                compactPositions.push_back(cleanPositions[i * 3u + 1u]);
                compactPositions.push_back(cleanPositions[i * 3u + 2u]);
            }
        }
        for (u32& idx : keptIndices) idx = compactMap[idx];

        struct EAcc { u32 cnt = 0; i32 sign = 0; };
        std::unordered_map<u64, EAcc> edges;
        edges.reserve(keptIndices.size());
        for (size_t i = 0; i < keptIndices.size(); i += 3) {
            for (size_t e = 0; e < 3; ++e) {
                const u32 a = keptIndices[i + e], b = keptIndices[i + (e + 1) % 3];
                auto& ent = edges[packUndirected(a, b)];
                ++ent.cnt;
                ent.sign += (a < b ? 1 : -1);
            }
        }
        u32 boundaryEdges = 0u, nonManifoldEdges = 0u, orientationWarnings = 0u;
        for (const auto& [k, ent] : edges) {
            (void)k;
            if (ent.cnt == 1u) ++boundaryEdges;
            else if (ent.cnt > 2u) ++nonManifoldEdges;
            else if (ent.sign != 0) ++orientationWarnings;
        }

        CleanFloatResult res{};
        res.positions = std::move(compactPositions);
        res.indices = std::move(keptIndices);
        res.triangleMaterials = std::move(keptMaterials);
        res.triangleSources = std::move(keptSources);
        res.check.ok = true;
        res.check.weldedVertices = count - static_cast<u32>(res.positions.size() / 3u);
        res.check.droppedDegenerate = droppedDegenerate;
        res.check.droppedDuplicate = droppedDuplicate;
        res.check.boundaryEdges = boundaryEdges;
        res.check.nonManifoldEdges = nonManifoldEdges;
        res.check.orientationWarnings = orientationWarnings;
        res.check.tolerance = tolerance;
        res.check.topologyValid = !boundaryEdges && !nonManifoldEdges && !orientationWarnings;
        res.check.fastPath = false;
        return res;
    };

    bool hasBest = false;
    CleanFloatResult best{};
    for (f64 factor : {0.0, 5e-6, 1e-5, 2e-5, 5e-5, 1e-4}) {
        // A triangle can collapse to a line on transfer. Split the opposite
        // edge at its middle vertex before considering any tolerance weld.
        if (!factor && !exact.droppedDegenerate) continue;
        CleanFloatResult cand = attempt(factor ? std::max(1e-7, extent * factor) : 0.0);
        if (!indices.empty() && cand.indices.empty()) continue;
        if (expectsClosed && cand.check.boundaryEdges > 0u && !cand.check.nonManifoldEdges) {
            if (conformBooleanBoundary(cand, !factor)) {
                out = std::move(cand);
                return true;
            }
        }
        const u64 candScore = static_cast<u64>(cand.check.nonManifoldEdges) * 1000000ull + cand.check.boundaryEdges;
        const u64 bestScore = hasBest ? (static_cast<u64>(best.check.nonManifoldEdges) * 1000000ull + best.check.boundaryEdges) : ~0ull;
        if (!hasBest || candScore < bestScore) {
            best = std::move(cand);
            hasBest = true;
            if (best.check.topologyValid) {
                out = std::move(best);
                return true;
            }
        }
    }
    if (!hasBest) {
        outError = "Boolean Float32 cleanup would collapse the entire surface";
        return false;
    }
    out = std::move(best);
    return true;
}

} // namespace detail

// =============================================================================
// Public API implementations in boolean_kernel.cpp
// =============================================================================

bool prepareMeshFlat(const f32* positions, u32 vertexCount,
                     const u32* indices, u32 indexCount,
                     const u32* faceMaterials,
                     PreparedMesh& out,
                     bool profile) {
    return prepareMeshFlatImpl(positions, vertexCount, indices, indexCount, faceMaterials, out, profile);
}

bool prepareMeshFlatD(const f64* positions, u32 vertexCount,
                      const u32* indices, u32 indexCount,
                      const u32* faceMaterials,
                      PreparedMesh& out,
                      bool profile) {
    return prepareMeshFlatImpl(positions, vertexCount, indices, indexCount, faceMaterials, out, profile);
}

std::vector<u8> serializePreparedMesh(const PreparedMesh& m) {
    const u32 vCount = m.vertexCount();
    const u32 fCount = m.faceCount;
    const size_t headerBytes = 4u * 4u + sizeof(PreparedStats);
    const size_t total = headerBytes
        + static_cast<size_t>(vCount) * 3u * sizeof(f64)
        + static_cast<size_t>(fCount) * 3u * sizeof(u32) // triV
        + static_cast<size_t>(fCount) * 3u * sizeof(u32) // triE
        + static_cast<size_t>(fCount) * sizeof(u32)      // faceMaterial
        + static_cast<size_t>(fCount) * sizeof(u32);     // sourceFaces
    std::vector<u8> buf(total, 0u);
    size_t off = 0;
    auto writeRaw = [&](const void* src, size_t len) {
        if (len) std::memcpy(buf.data() + off, src, len);
        off += len;
    };
    const u32 hdr[4] = {0x4D504246u /*"FBPM"*/, vCount, fCount, m.edgeCount};
    writeRaw(hdr, sizeof(hdr));
    writeRaw(&m.stats, sizeof(PreparedStats));
    writeRaw(m.pos.data(), static_cast<size_t>(vCount) * 3u * sizeof(f64));
    writeRaw(m.triV.data(), static_cast<size_t>(fCount) * 3u * sizeof(u32));
    writeRaw(m.triE.data(), static_cast<size_t>(fCount) * 3u * sizeof(u32));
    writeRaw(m.faceMaterial.data(), static_cast<size_t>(fCount) * sizeof(u32));
    writeRaw(m.sourceFaces.data(), static_cast<size_t>(fCount) * sizeof(u32));
    return buf;
}

bool deserializePreparedMesh(std::span<const u8> bytes, PreparedMesh& out) {
    const size_t headerBytes = 4u * 4u + sizeof(PreparedStats);
    if (bytes.size() < headerBytes) return false;
    u32 hdr[4]{};
    std::memcpy(hdr, bytes.data(), sizeof(hdr));
    if (hdr[0] != 0x4D504246u) return false;
    const u32 vCount = hdr[1], fCount = hdr[2], eCount = hdr[3];
    const size_t rem = bytes.size() - headerBytes;
    const size_t posPerV = 3u * sizeof(f64);
    const size_t bytesPerF = 8u * sizeof(u32);
    if (static_cast<size_t>(vCount) > rem / posPerV) return false;
    const size_t posBytes = static_cast<size_t>(vCount) * posPerV;
    if (static_cast<size_t>(fCount) > (rem - posBytes) / bytesPerF) return false;
    if (rem - posBytes != static_cast<size_t>(fCount) * bytesPerF) return false;
    out = PreparedMesh{};
    size_t off = sizeof(hdr);
    auto readRaw = [&](void* dst, size_t len) {
        if (len) std::memcpy(dst, bytes.data() + off, len);
        off += len;
    };
    readRaw(&out.stats, sizeof(PreparedStats));
    out.pos.resize(static_cast<size_t>(vCount) * 3u);
    out.triV.resize(static_cast<size_t>(fCount) * 3u);
    out.triE.resize(static_cast<size_t>(fCount) * 3u);
    out.faceMaterial.resize(fCount);
    out.sourceFaces.resize(fCount);
    readRaw(out.pos.data(), out.pos.size() * sizeof(f64));
    readRaw(out.triV.data(), out.triV.size() * sizeof(u32));
    readRaw(out.triE.data(), out.triE.size() * sizeof(u32));
    readRaw(out.faceMaterial.data(), out.faceMaterial.size() * sizeof(u32));
    readRaw(out.sourceFaces.data(), out.sourceFaces.size() * sizeof(u32));
    for (f64 v : out.pos) {
        if (!std::isfinite(v)) { out = PreparedMesh{}; return false; }
    }
    for (u32 vi : out.triV) {
        if (vi >= vCount) { out = PreparedMesh{}; return false; }
    }
    for (u32 ei : out.triE) {
        if (ei >= eCount) { out = PreparedMesh{}; return false; }
    }
    out.triFace.resize(fCount);
    for (u32 f = 0; f < fCount; ++f) out.triFace[f] = f;
    out.faceCount = fCount;
    out.edgeCount = eCount;
    return true;
}

FaceTopo buildFaceTopo(const PreparedMesh& M, u32 off) {
    FaceTopo T{};
    std::vector<u32> first(M.edgeCount, 0u);
    T.adj.assign(M.triE.size(), -1);
    T.triV = &M.triV;
    T.off = off;
    for (size_t i = 0; i < M.triE.size(); ++i) {
        const u32 edge = M.triE[i];
        if (edge >= M.edgeCount) continue;
        const i64 corner = static_cast<i64>(first[edge]) - 1;
        if (corner < 0) {
            first[edge] = static_cast<u32>(i + 1u);
        } else if (T.adj[static_cast<size_t>(corner)] < 0) {
            T.adj[static_cast<size_t>(corner)] = static_cast<i32>(i / 3u);
            T.adj[i] = static_cast<i32>(corner / 3);
        }
    }
    return T;
}

i32 edgeNeighbor(const FaceTopo& T, u32 a, u32 b, u32 face) {
    const size_t start = static_cast<size_t>(face) * 3u;
    const u32 aa = a - T.off, bb = b - T.off;
    for (size_t k = 0; k < 3u; ++k) {
        const u32 u = (*T.triV)[start + k], v = (*T.triV)[start + (k + 1u) % 3u];
        if ((u == aa && v == bb) || (u == bb && v == aa)) return T.adj[start + k];
    }
    return -1;
}

RayTree& ensureRayTree(const PreparedMesh& M) {
    if (!M.hasRayTree) {
        M.rayTree.ids.resize(M.faceCount);
        for (u32 i = 0; i < M.faceCount; ++i) M.rayTree.ids[i] = i;
        M.rayTree.nodes.clear();
        if (M.faceCount > 0u) {
            M.rayTree.nodes.push_back(makeRayNode(M, M.rayTree.ids, 0u, M.faceCount));
        }
        M.hasRayTree = true;
    }
    return M.rayTree;
}

std::vector<std::pair<u32, u32>> queryRayLeaves(const PreparedMesh& M,
                                                f64 ox, f64 oy, f64 oz,
                                                f64 dx, f64 dy, f64 dz) {
    std::vector<std::pair<u32, u32>> out;
    if (M.faceCount == 0u) return out;
    RayTree& tree = ensureRayTree(M);
    std::vector<u32> stack{0u};
    const f64 ix = 1.0 / dx, iy = 1.0 / dy, iz = 1.0 / dz;
    while (!stack.empty()) {
        const u32 idx = stack.back();
        stack.pop_back();
        const RayNode& node = tree.nodes[idx];
        f64 a = (node.min[0] - ox - 1e-12) * ix, b = (node.max[0] - ox + 1e-12) * ix;
        f64 lo = a < b ? a : b, hi = a < b ? b : a;
        if (lo < 0.0) lo = 0.0;
        a = (node.min[1] - oy - 1e-12) * iy; b = (node.max[1] - oy + 1e-12) * iy;
        f64 c = a < b ? a : b, d = a < b ? b : a;
        if (c > lo) lo = c;
        if (d < hi) hi = d;
        a = (node.min[2] - oz - 1e-12) * iz; b = (node.max[2] - oz + 1e-12) * iz;
        c = a < b ? a : b; d = a < b ? b : a;
        if (c > lo) lo = c;
        if (d < hi) hi = d;
        if (lo > hi) continue;
        if (node.left < 0 && node.end - node.start > 24u) {
            splitRayNode(M, tree, idx);
        }
        const RayNode& updated = tree.nodes[idx];
        if (updated.left < 0) out.emplace_back(updated.start, updated.end);
        else {
            stack.push_back(static_cast<u32>(updated.left));
            stack.push_back(static_cast<u32>(updated.right));
        }
    }
    return out;
}

int rayVote(const PreparedMesh& M, f64 ox, f64 oy, f64 oz, f64 dx, f64 dy, f64 dz) {
    const f64 dl = std::max(std::hypot(dx, dy, dz), 1e-30);
    dx /= dl; dy /= dl; dz /= dl;
    int hits = 0;
    constexpr f64 eps = 1e-11;
    const bool useTree = M.faceCount >= 2048u;
    std::vector<std::pair<u32, u32>> leaves;
    if (useTree) leaves = queryRayLeaves(M, ox, oy, oz, dx, dy, dz);
    else leaves.emplace_back(0u, M.faceCount);
    const auto& tv = M.triV;
    const auto& p = M.pos;
    for (const auto& [start, end] : leaves) {
        for (u32 i = start; i < end; ++i) {
            const u32 t = useTree ? M.rayTree.ids[i] : i;
            const size_t o = static_cast<size_t>(t) * 3u;
            const size_t ia = static_cast<size_t>(tv[o]) * 3u;
            const size_t ib = static_cast<size_t>(tv[o + 1]) * 3u;
            const size_t ic = static_cast<size_t>(tv[o + 2]) * 3u;
            const f64 ax = p[ia], ay = p[ia + 1], az = p[ia + 2];
            const f64 e1x = p[ib] - ax, e1y = p[ib + 1] - ay, e1z = p[ib + 2] - az;
            const f64 e2x = p[ic] - ax, e2y = p[ic + 1] - ay, e2z = p[ic + 2] - az;
            const f64 px = dy * e2z - dz * e2y;
            const f64 py = dz * e2x - dx * e2z;
            const f64 pz = dx * e2y - dy * e2x;
            const f64 det = e1x * px + e1y * py + e1z * pz;
            if (std::abs(det) < 1e-14) continue;
            const f64 inv = 1.0 / det;
            const f64 sx = ox - ax, sy = oy - ay, sz = oz - az;
            const f64 u = (sx * px + sy * py + sz * pz) * inv;
            if (u < -eps || u > 1.0 + eps) continue;
            const f64 qx = sy * e1z - sz * e1y;
            const f64 qy = sz * e1x - sx * e1z;
            const f64 qz = sx * e1y - sy * e1x;
            const f64 v = (dx * qx + dy * qy + dz * qz) * inv;
            if (!(v < -eps || u + v > 1.0 + eps || (e2x * qx + e2y * qy + e2z * qz) * inv <= 1e-10)) {
                if (u < eps || v < eps || 1.0 - u - v < eps) return -1;
                ++hits;
            }
        }
    }
    return hits & 1;
}

PslgResult triangulatePSLGCore(std::span<const f64> xyInterleaved,
                               std::span<const u32> outer,
                               std::span<const u32> segPairs) {
    PslgResult res{};
    const size_t nPts = xyInterleaved.size() / 2u;
    if (nPts < 3u || outer.size() < 3u) return res;
    for (f64 v : xyInterleaved) {
        if (!std::isfinite(v)) return res;
    }
    for (u32 v : outer) {
        if (v >= nPts) return res;
    }
    if ((segPairs.size() % 2u) != 0u) return res;
    for (u32 v : segPairs) {
        if (v >= nPts) return res;
    }
    std::vector<Pt2> p(nPts);
    for (size_t i = 0; i < nPts; ++i) p[i] = {xyInterleaved[i * 2u], xyInterleaved[i * 2u + 1u]};
    auto ts = seedFromOuterAndPoints(p, outer);
    if (ts.empty()) return res;

    if (!segPairs.empty()) {
        ConstraintIndex index{};
        index.vFaces.resize(nPts);
        for (u32 f = 0; f < static_cast<u32>(ts.size()); ++f) indexConstraintTriangle(index, ts[f], f, true);
        for (size_t i = 0; i < outer.size(); ++i) {
            const u32 a = outer[i], b = outer[(i + 1) % outer.size()];
            const u64 ek = packUndirected(a, b);
            index.constraints.insert(ek);
            if (index.edges.find(ek) == index.edges.end()) {
                index.looseConstraints.emplace_back(std::min(a, b), std::max(a, b));
            }
        }
        for (size_t i = 0; i + 1 < segPairs.size(); i += 2) {
            if (!insertConstraintPslg(ts, p, segPairs[i], segPairs[i + 1], index)) return res;
        }
    }

    f64 minx = p[outer[0]].x, maxx = minx, miny = p[outer[0]].y, maxy = miny;
    for (size_t i = 1; i < outer.size(); ++i) {
        const Pt2& pt = p[outer[i]];
        if (pt.x < minx) minx = pt.x;
        if (pt.x > maxx) maxx = pt.x;
        if (pt.y < miny) miny = pt.y;
        if (pt.y > maxy) maxy = pt.y;
    }
    f64 scale = std::max(maxx - minx, maxy - miny);
    if (scale == 0.0) scale = 1.0;
    const f64 areaEps = scale * scale * 1e-13;
    const f64 linEps = scale * 1e-13;
    std::vector<u32> outerVec(outer.begin(), outer.end());
    res.tris.reserve(ts.size());
    for (const auto& t : ts) {
        const Pt2 c{(p[t[0]].x + p[t[1]].x + p[t[2]].x) / 3.0, (p[t[0]].y + p[t[1]].y + p[t[2]].y) / 3.0};
        if (pointInPoly2d(c, p, outerVec, areaEps, linEps)) res.tris.push_back(t);
    }
    res.ok = true;
    return res;
}

bool booleanFloatMeshCheck(std::span<const f32> positions,
                           std::span<const u32> indices,
                           bool expectsClosed,
                           FloatCheckResult& out) {
    out = FloatCheckResult{};
    if (positions.size() % 3u != 0u || indices.size() % 3u != 0u) return false;
    const u32 V = static_cast<u32>(positions.size() / 3u);
    const u32 cap = nextPow2(static_cast<size_t>(V) * 2u);
    const u32 mask = cap - 1u;
    std::vector<u32> slots(cap, 0u);
    f64 mn[3] = {kInf, kInf, kInf};
    f64 mx[3] = {-kInf, -kInf, -kInf};
    for (u32 v = 0; v < V; ++v) {
        const size_t at = static_cast<size_t>(v) * 3u;
        const f32 x = positions[at], y = positions[at + 1], z = positions[at + 2];
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return false;
        u32 slot = hashPoint(x == 0.0f ? 0.0 : x, y == 0.0f ? 0.0 : y, z == 0.0f ? 0.0 : z) & mask;
        while (slots[slot]) {
            const size_t j = static_cast<size_t>(slots[slot] - 1u) * 3u;
            if (positions[j] == x && positions[j + 1] == y && positions[j + 2] == z) return false;
            slot = (slot + 1u) & mask;
        }
        slots[slot] = v + 1u;
        for (int k = 0; k < 3; ++k) {
            const f64 val = positions[at + k];
            if (val < mn[k]) mn[k] = val;
            if (val > mx[k]) mx[k] = val;
        }
    }
    std::vector<u32> first(V, 0u);
    std::vector<u32> next(indices.size(), 0u);
    for (i64 i = static_cast<i64>(indices.size()) - 3; i >= 0; i -= 3) {
        const u32 a = indices[static_cast<size_t>(i)];
        const u32 b = indices[static_cast<size_t>(i) + 1u];
        const u32 c = indices[static_cast<size_t>(i) + 2u];
        if (a == b || b == c || c == a || a >= V || b >= V || c >= V) return false;
        if (flatTriangle(positions, a, b, c)) { ++out.droppedDegenerate; return false; }
        for (u32 k = 0; k < 3u; ++k) {
            const u32 u = indices[static_cast<size_t>(i) + k];
            const u32 v = indices[static_cast<size_t>(i) + (k + 1u) % 3u];
            const u32 lo = std::min(u, v);
            const u32 corner = static_cast<u32>(i) + k;
            next[corner] = first[lo];
            first[lo] = corner + 1u;
        }
    }
    std::vector<u32> owners(V, 0u), third(V, 0u);
    std::vector<u8> directions(V, 0u);
    std::vector<u32> repeatCorners((indices.size() + 31u) / 32u, 0u);
    u32 boundaryEdges = 0u;
    for (u32 lo = 0; lo < V; ++lo) {
        for (u32 entry = first[lo]; entry;) {
            const u32 corner = entry - 1u;
            const u32 k = corner % 3u;
            const u32 face = corner - k;
            const u32 a = indices[corner];
            const u32 b = indices[face + (k + 1u) % 3u];
            const u32 c = indices[face + (k + 2u) % 3u];
            const u32 hi = std::max(a, b);
            const u8 dir = (a == lo) ? 1u : 2u;
            if (owners[hi] != lo + 1u) {
                owners[hi] = lo + 1u;
                third[hi] = c;
                directions[hi] = dir;
                ++boundaryEdges;
            } else {
                if ((directions[hi] & dir) || third[hi] == c) return false;
                directions[hi] |= dir;
                --boundaryEdges;
                repeatCorners[corner >> 5] |= (1u << (corner & 31u));
            }
            entry = next[corner];
        }
    }
    if (expectsClosed && boundaryEdges > 0u) return false;
    const f64 extent = std::max({1.0, mx[0] - mn[0], mx[1] - mn[1], mx[2] - mn[2]});
    out.ok = true;
    out.boundaryEdges = boundaryEdges;
    out.tolerance = std::max(1e-7, extent * 5e-6);
    out.topologyValid = (boundaryEdges == 0u);
    out.fastPath = true;
    out.repeatCorners = std::move(repeatCorners);
    return true;
}

std::vector<u32> booleanDisplayEdges(std::span<const f32> positions,
                                     std::span<const u32> indices,
                                     std::span<const f32> cagePoints,
                                     std::span<const u32> cageLines,
                                     std::span<const f32> seamPositions,
                                     std::span<const u32> seamIndices,
                                     const std::vector<u32>* repeatCorners) {
    struct Guide {
        f64 start[3];
        f64 end[3];
        f64 delta[3];
        int axis = 0;
        f64 error[3];
        f64 min[3];
        f64 max[3];
    };
    constexpr f64 roundoff = 1.0 / 4194304.0; // 2^-22
    const f64 minimum = std::ldexp(1.0, -149); // 2^-149
    std::vector<Guide> guides;
    auto addGuide = [&](std::span<const f32> p, u32 a, u32 b) {
        const size_t ao = static_cast<size_t>(a) * 3u, bo = static_cast<size_t>(b) * 3u;
        if (ao + 2 >= p.size() || bo + 2 >= p.size()) return;
        Guide g{};
        for (int k = 0; k < 3; ++k) {
            g.start[k] = p[ao + k];
            g.end[k] = p[bo + k];
            g.delta[k] = g.end[k] - g.start[k];
        }
        int axis = 0;
        for (int k = 1; k < 3; ++k) if (std::abs(g.delta[k]) > std::abs(g.delta[axis])) axis = k;
        if (g.delta[axis] == 0.0) return;
        g.axis = axis;
        for (int k = 0; k < 3; ++k) {
            g.error[k] = std::max(minimum, std::max(std::abs(g.start[k]), std::abs(g.end[k])) * roundoff);
            g.min[k] = std::min(g.start[k], g.end[k]) - g.error[k];
            g.max[k] = std::max(g.start[k], g.end[k]) + g.error[k];
        }
        guides.push_back(g);
    };
    for (size_t i = 0; i + 1 < cageLines.size(); i += 2) {
        const u32 base = cageLines[i], cnt = cageLines[i + 1];
        if (base > cagePoints.size() / 3 || cnt > cagePoints.size() / 3 - base) continue;
        for (u32 k = 1; k < cnt; ++k) addGuide(cagePoints, base + k - 1u, base + k);
    }
    for (size_t i = 0; i + 1 < seamIndices.size(); i += 2) {
        addGuide(seamPositions, seamIndices[i], seamIndices[i + 1]);
    }
    if (guides.empty()) return {};

    std::vector<u32> order(guides.size());
    for (u32 i = 0; i < static_cast<u32>(guides.size()); ++i) order[i] = i;
    struct BvhNode {
        f64 min[3]{};
        f64 max[3]{};
        u32 start = 0, end = 0;
        i32 left = -1, right = -1;
    };
    std::vector<BvhNode> nodes;
    nodes.reserve(guides.size() / 4u + 8u);
    auto build = [&](auto& self, u32 start, u32 end) -> i32 {
        BvhNode nd{};
        nd.min[0] = nd.min[1] = nd.min[2] = kInf;
        nd.max[0] = nd.max[1] = nd.max[2] = -kInf;
        for (u32 i = start; i < end; ++i) {
            const Guide& g = guides[order[i]];
            for (int k = 0; k < 3; ++k) {
                if (g.min[k] < nd.min[k]) nd.min[k] = g.min[k];
                if (g.max[k] > nd.max[k]) nd.max[k] = g.max[k];
            }
        }
        nd.start = start; nd.end = end;
        const i32 idx = static_cast<i32>(nodes.size());
        nodes.push_back(nd);
        if (end - start > 16u) {
            int axis = 0;
            for (int k = 1; k < 3; ++k) {
                if (nd.max[k] - nd.min[k] > nd.max[axis] - nd.min[axis]) axis = k;
            }
            const f64 middle = (nd.min[axis] + nd.max[axis]) * 0.5;
            i64 left = static_cast<i64>(start), right = static_cast<i64>(end) - 1;
            while (left <= right) {
                const Guide& g = guides[order[static_cast<size_t>(left)]];
                if ((g.start[axis] + g.end[axis]) * 0.5 < middle) ++left;
                else {
                    std::swap(order[static_cast<size_t>(left)], order[static_cast<size_t>(right)]);
                    --right;
                }
            }
            const u32 split = (left == static_cast<i64>(start) || left == static_cast<i64>(end))
                                  ? ((start + end) >> 1)
                                  : static_cast<u32>(left);
            const i32 lIdx = self(self, start, split);
            const i32 rIdx = self(self, split, end);
            nodes[idx].left = lIdx;
            nodes[idx].right = rIdx;
        }
        return idx;
    };
    build(build, 0u, static_cast<u32>(order.size()));

    auto onGuide = [&](size_t offset, const Guide& g) -> bool {
        const f64 t = (static_cast<f64>(positions[offset + g.axis]) - g.start[g.axis]) / g.delta[g.axis];
        const f64 pad = g.error[g.axis] / std::abs(g.delta[g.axis]);
        if (t < -pad || t > 1.0 + pad) return false;
        for (int k = 0; k < 3; ++k) {
            if (std::abs(static_cast<f64>(positions[offset + k]) - (g.start[k] + g.delta[k] * t)) > g.error[k]) return false;
        }
        return true;
    };

    const bool useRepeat = repeatCorners && !repeatCorners->empty();
    std::unordered_set<u64> seen;
    if (!useRepeat) seen.reserve(indices.size());
    std::vector<u32> out;
    std::vector<i32> stack;
    stack.reserve(64);
    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        for (size_t k = 0; k < 3; ++k) {
            const size_t corner = i + k;
            if (useRepeat && (((*repeatCorners)[corner >> 5] >> (corner & 31u)) & 1u)) continue;
            const u32 a = indices[corner], b = indices[i + (k + 1) % 3];
            if (!useRepeat) {
                if (!seen.insert(packUndirected(a, b)).second) continue;
            }
            const size_t a0 = static_cast<size_t>(a) * 3u, b0 = static_cast<size_t>(b) * 3u;
            const f64 ax = positions[a0], ay = positions[a0 + 1], az = positions[a0 + 2];
            const f64 bx = positions[b0], by = positions[b0 + 1], bz = positions[b0 + 2];
            const f64 loX = ax < bx ? ax : bx, hiX = ax < bx ? bx : ax;
            const f64 loY = ay < by ? ay : by, hiY = ay < by ? by : ay;
            const f64 loZ = az < bz ? az : bz, hiZ = az < bz ? bz : az;
            stack.clear();
            stack.push_back(0);
            while (!stack.empty()) {
                const BvhNode& n = nodes[stack.back()];
                stack.pop_back();
                if (loX < n.min[0] || hiX > n.max[0] || loY < n.min[1] || hiY > n.max[1] || loZ < n.min[2] || hiZ > n.max[2]) continue;
                if (n.left >= 0) {
                    stack.push_back(n.left);
                    stack.push_back(n.right);
                    continue;
                }
                bool found = false;
                for (u32 j = n.start; j < n.end; ++j) {
                    const Guide& g = guides[order[j]];
                    if (onGuide(a0, g) && onGuide(b0, g)) { found = true; break; }
                }
                if (found) {
                    out.push_back(a);
                    out.push_back(b);
                    stack.clear();
                }
            }
        }
    }
    return out;
}

} // namespace frame::cad::boolean_kernel
