#include "geometry/mesh_unite.hpp"

#include "geometry/retopology.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#ifndef __EMSCRIPTEN__
#include <thread>
#endif
#include <unordered_map>

namespace frame::cad {

namespace {

struct UniteTri {
    Vec3f a, b, c;
    Vec3f n; // unit face normal
    Aabb3f box;
    Vec3f centroid;
};

struct SimpleBvhNode {
    Aabb3f box;
    u32    leftOrStart = 0;
    u32    rightOrCnt  = 0; // high bit 0x80000000 = leaf
    bool isLeaf() const { return (rightOrCnt & 0x80000000u) != 0u; }
    u32  count() const { return rightOrCnt & 0x7FFFFFFFu; }
};

struct OperandSdf {
    std::vector<UniteTri>      tris;
    std::vector<u32>           triOrder;
    std::vector<SimpleBvhNode> nodes;
    Aabb3f                     bounds;

    u32 buildNode(u32 start, u32 end) {
        const u32 idx = static_cast<u32>(nodes.size());
        nodes.push_back({});
        Aabb3f b{}, cb{};
        for (u32 i = start; i < end; ++i) {
            const auto& t = tris[triOrder[i]];
            b.expand(t.box.min);
            b.expand(t.box.max);
            cb.expand(t.centroid);
        }
        nodes[idx].box = b;
        const u32 cnt = end - start;
        if (cnt <= 4) {
            nodes[idx].leftOrStart = start;
            nodes[idx].rightOrCnt  = 0x80000000u | cnt;
            return idx;
        }
        const Vec3f ext = cb.max - cb.min;
        int axis = 0;
        if (ext.y > ext.x && ext.y >= ext.z) axis = 1;
        else if (ext.z > ext.x && ext.z >= ext.y) axis = 2;
        const u32 mid = start + cnt / 2u;
        auto getAxis = [axis](const Vec3f& v) { return axis == 0 ? v.x : (axis == 1 ? v.y : v.z); };
        std::nth_element(triOrder.begin() + start, triOrder.begin() + mid, triOrder.begin() + end,
                         [&](u32 ia, u32 ib) { return getAxis(tris[ia].centroid) < getAxis(tris[ib].centroid); });
        const u32 left  = buildNode(start, mid);
        const u32 right = buildNode(mid, end);
        nodes[idx].leftOrStart = left;
        nodes[idx].rightOrCnt  = right;
        return idx;
    }

    void build() {
        triOrder.resize(tris.size());
        for (u32 i = 0; i < tris.size(); ++i) triOrder[i] = i;
        nodes.clear();
        if (!tris.empty()) {
            buildNode(0, static_cast<u32>(tris.size()));
            bounds = nodes[0].box;
        }
    }

    static f32 distSqPointAabb(const Vec3f& p, const Aabb3f& b) {
        f32 d2 = 0.0f;
        if (p.x < b.min.x) d2 += (b.min.x - p.x) * (b.min.x - p.x);
        else if (p.x > b.max.x) d2 += (p.x - b.max.x) * (p.x - b.max.x);
        if (p.y < b.min.y) d2 += (b.min.y - p.y) * (b.min.y - p.y);
        else if (p.y > b.max.y) d2 += (p.y - b.max.y) * (p.y - b.max.y);
        if (p.z < b.min.z) d2 += (b.min.z - p.z) * (b.min.z - p.z);
        else if (p.z > b.max.z) d2 += (p.z - b.max.z) * (p.z - b.max.z);
        return d2;
    }

    static Vec3f closestPointOnTri(const Vec3f& p, const Vec3f& a, const Vec3f& b, const Vec3f& c) {
        const Vec3f ab = b - a, ac = c - a, ap = p - a;
        const f32 d1 = dot(ab, ap), d2 = dot(ac, ap);
        if (d1 <= 0.0f && d2 <= 0.0f) return a;
        const Vec3f bp = p - b;
        const f32 d3 = dot(ab, bp), d4 = dot(ac, bp);
        if (d3 >= 0.0f && d4 <= d3) return b;
        const f32 vc = d1 * d4 - d3 * d2;
        if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) return a + ab * (d1 / std::max(d1 - d3, 1e-12f));
        const Vec3f cp = p - c;
        const f32 d5 = dot(ab, cp), d6 = dot(ac, cp);
        if (d6 >= 0.0f && d5 <= d6) return c;
        const f32 vb = d5 * d2 - d1 * d6;
        if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) return a + ac * (d2 / std::max(d2 - d6, 1e-12f));
        const f32 va = d3 * d6 - d5 * d4;
        if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
            return b + (c - b) * ((d4 - d3) / std::max((d4 - d3) + (d5 - d6), 1e-12f));
        }
        const f32 denom = 1.0f / std::max(va + vb + vc, 1e-12f);
        return a + ab * (vb * denom) + ac * (vc * denom);
    }

    // Exact signed distance using BVH closest point + solid-angle winding number parity!
    f32 evalSdf(const Vec3f& p, Vec3f* outGrad = nullptr) const {
        if (nodes.empty()) return 1e6f;
        f32 bestD2 = std::numeric_limits<f32>::max();
        Vec3f bestCp = p;
        Vec3f bestN{0, 1, 0};

        u32 stack[64];
        u32 sp = 0;
        stack[sp++] = 0;
        while (sp > 0) {
            const auto& nd = nodes[stack[--sp]];
            if (distSqPointAabb(p, nd.box) >= bestD2) continue;
            if (nd.isLeaf()) {
                const u32 cnt = nd.count();
                for (u32 i = 0; i < cnt; ++i) {
                    const auto& t = tris[triOrder[nd.leftOrStart + i]];
                    const Vec3f cp = closestPointOnTri(p, t.a, t.b, t.c);
                    const Vec3f diff = p - cp;
                    const f32 d2 = dot(diff, diff);
                    if (d2 < bestD2) {
                        bestD2 = d2;
                        bestCp = cp;
                        bestN  = t.n;
                    }
                }
            } else {
                const u32 l = nd.leftOrStart, r = nd.rightOrCnt;
                const f32 dl = distSqPointAabb(p, nodes[l].box);
                const f32 dr = distSqPointAabb(p, nodes[r].box);
                if (dl < dr) {
                    if (dr < bestD2 && sp < 64) stack[sp++] = r;
                    if (dl < bestD2 && sp < 64) stack[sp++] = l;
                } else {
                    if (dl < bestD2 && sp < 64) stack[sp++] = l;
                    if (dr < bestD2 && sp < 64) stack[sp++] = r;
                }
            }
        }

        // Robust inside/outside classification: 3-axis BVH ray parity vote, with exact Van Oosterom–Strackee
        // solid-angle Generalized Winding Number fallback when rays disagree (open / non-watertight meshes!).
        bool inside = false;
        if (p.x >= bounds.min.x && p.x <= bounds.max.x &&
            p.y >= bounds.min.y && p.y <= bounds.max.y &&
            p.z >= bounds.min.z && p.z <= bounds.max.z) {
            auto countRayHits = [&](const Vec3f& dir) -> u32 {
                u32 hits = 0;
                const Vec3f invD{1.0f / dir.x, 1.0f / dir.y, 1.0f / dir.z};
                u32 rsp = 0;
                stack[rsp++] = 0;
                while (rsp > 0) {
                    const auto& nd = nodes[stack[--rsp]];
                    const Vec3f t0 = {(nd.box.min.x - p.x) * invD.x, (nd.box.min.y - p.y) * invD.y, (nd.box.min.z - p.z) * invD.z};
                    const Vec3f t1 = {(nd.box.max.x - p.x) * invD.x, (nd.box.max.y - p.y) * invD.y, (nd.box.max.z - p.z) * invD.z};
                    const f32 tmin = std::max({std::min(t0.x, t1.x), std::min(t0.y, t1.y), std::min(t0.z, t1.z)});
                    const f32 tmax = std::min({std::max(t0.x, t1.x), std::max(t0.y, t1.y), std::max(t0.z, t1.z)});
                    if (tmax < 0.0f || tmin > tmax) continue;

                    if (nd.isLeaf()) {
                        const u32 cnt = nd.count();
                        for (u32 i = 0; i < cnt; ++i) {
                            const auto& tr = tris[triOrder[nd.leftOrStart + i]];
                            const Vec3f e1 = tr.b - tr.a, e2 = tr.c - tr.a;
                            const Vec3f h = cross(dir, e2);
                            const f32 det = dot(e1, h);
                            if (std::abs(det) < 1e-10f) continue;
                            const f32 invDet = 1.0f / det;
                            const Vec3f s = p - tr.a;
                            const f32 u = dot(s, h) * invDet;
                            if (u < 0.0f || u > 1.0f) continue;
                            const Vec3f q = cross(s, e1);
                            const f32 v = dot(dir, q) * invDet;
                            if (v < 0.0f || u + v > 1.0f) continue;
                            const f32 tHit = dot(e2, q) * invDet;
                            if (tHit > 1e-7f) ++hits;
                        }
                    } else {
                        if (rsp + 2 <= 64) {
                            stack[rsp++] = nd.leftOrStart;
                            stack[rsp++] = nd.rightOrCnt;
                        }
                    }
                }
                return hits;
            };
            static const Vec3f kDirs[3] = {
                normalize(Vec3f{1.0f, 0.0001731f, 0.0002317f}),
                normalize(Vec3f{0.0002113f, 1.0f, 0.0001579f}),
                normalize(Vec3f{0.0001937f, 0.0002631f, 1.0f}),
            };
            const u32 h0 = countRayHits(kDirs[0]) & 1u;
            const u32 h1 = countRayHits(kDirs[1]) & 1u;
            if (h0 == h1) {
                inside = (h0 != 0u);
            } else {
                // Disagreement (open shell or grazing edge): compute exact Generalized Winding Number!
                if (tris.size() <= 4096) {
                    f64 omega = 0.0;
                    for (const auto& tr : tris) {
                        const Vec3d va{tr.a.x - p.x, tr.a.y - p.y, tr.a.z - p.z};
                        const Vec3d vb{tr.b.x - p.x, tr.b.y - p.y, tr.b.z - p.z};
                        const Vec3d vc{tr.c.x - p.x, tr.c.y - p.y, tr.c.z - p.z};
                        const f64 la = length(va), lb = length(vb), lc = length(vc);
                        if (la < 1e-10 || lb < 1e-10 || lc < 1e-10) continue;
                        const f64 num = dot(va, cross(vb, vc));
                        const f64 den = la * lb * lc + dot(va, vb) * lc + dot(vb, vc) * la + dot(vc, va) * lb;
                        omega += 2.0 * std::atan2(num, den);
                    }
                    const f64 wn = omega / (4.0 * kPiD);
                    inside = (std::abs(wn) > 0.5);
                } else {
                    const u32 h2 = countRayHits(kDirs[2]) & 1u;
                    inside = ((h0 + h1 + h2) >= 2u);
                }
            }
        }

        const f32 dist = std::sqrt(bestD2);
        if (outGrad) {
            const Vec3f diff = p - bestCp;
            const f32 dl = length(diff);
            *outGrad = (dl > 1e-6f) ? (diff * ((inside ? -1.0f : 1.0f) / dl)) : bestN;
        }
        return inside ? -dist : dist;
    }
};

// Polynomial smooth minimum (C1 smooth union for Unite smoothing > 0)
inline f32 smoothMin(f32 a, f32 b, f32 k) {
    if (k <= 1e-6f) return std::min(a, b);
    const f32 h = std::max(k - std::abs(a - b), 0.0f) / k;
    return std::min(a, b) - h * h * k * 0.25f;
}

} // namespace

bool computeMeshUnite(std::span<const UniteOperand> operands,
                      const UniteParams& params,
                      CanonicalMesh& outMesh) {
    outMesh = CanonicalMesh{};
    outMesh.name = "Unite";
    if (operands.empty()) return false;

    std::vector<OperandSdf> sdfs;
    Aabb3f totalBox{};
    for (const auto& op : operands) {
        if (!op.mesh || op.mesh->indices.size() < 3) continue;
        OperandSdf osdf;
        const bool flipWinding = (op.relativeTransform.determinant3x3() < 0.0);
        const size_t tc = op.mesh->indices.size() / 3;
        osdf.tris.reserve(tc);
        for (size_t t = 0; t < tc; ++t) {
            const u32 i0 = op.mesh->indices[t * 3 + 0];
            const u32 i1 = op.mesh->indices[t * 3 + (flipWinding ? 2 : 1)];
            const u32 i2 = op.mesh->indices[t * 3 + (flipWinding ? 1 : 2)];
            const Vec3d pa = op.relativeTransform.transformPoint({op.mesh->positions[i0].x, op.mesh->positions[i0].y, op.mesh->positions[i0].z});
            const Vec3d pb = op.relativeTransform.transformPoint({op.mesh->positions[i1].x, op.mesh->positions[i1].y, op.mesh->positions[i1].z});
            const Vec3d pc = op.relativeTransform.transformPoint({op.mesh->positions[i2].x, op.mesh->positions[i2].y, op.mesh->positions[i2].z});
            UniteTri tr{};
            tr.a = {static_cast<f32>(pa.x), static_cast<f32>(pa.y), static_cast<f32>(pa.z)};
            tr.b = {static_cast<f32>(pb.x), static_cast<f32>(pb.y), static_cast<f32>(pb.z)};
            tr.c = {static_cast<f32>(pc.x), static_cast<f32>(pc.y), static_cast<f32>(pc.z)};
            const Vec3f cr = cross(tr.b - tr.a, tr.c - tr.a);
            const f32 cl = length(cr);
            if (cl < 1e-10f) continue;
            tr.n = cr * (1.0f / cl);
            tr.box.expand(tr.a); tr.box.expand(tr.b); tr.box.expand(tr.c);
            tr.centroid = (tr.a + tr.b + tr.c) * (1.0f / 3.0f);
            totalBox.expand(tr.box.min);
            totalBox.expand(tr.box.max);
            osdf.tris.push_back(tr);
        }
        if (!osdf.tris.empty()) {
            osdf.build();
            sdfs.push_back(std::move(osdf));
        }
    }
    if (sdfs.empty()) return false;

    // Grid sizing: support up to 256 along longest axis with narrow-band AABB culling & multi-threaded sampling!
    u32 targetMaxCells = std::clamp<u32>(params.resolution, 12u, 256u);
    const f32 smoothR = static_cast<f32>(std::max(params.smoothing, 0.0));
    const Vec3f rawExt = totalBox.max - totalBox.min;
    const f32 longest = std::max({rawExt.x, rawExt.y, rawExt.z, 1e-4f});
    f32 cellSize = longest / static_cast<f32>(targetMaxCells);
    f32 pad = std::max(cellSize * 2.5f, smoothR * 1.5f + cellSize * 2.0f);
    Vec3f origin = totalBox.min - Vec3f{pad, pad, pad};
    Vec3f span   = (totalBox.max + Vec3f{pad, pad, pad}) - origin;

    u32 nx = std::clamp<u32>(static_cast<u32>(std::ceil(span.x / cellSize)) + 1u, 4u, targetMaxCells + 10u);
    u32 ny = std::clamp<u32>(static_cast<u32>(std::ceil(span.y / cellSize)) + 1u, 4u, targetMaxCells + 10u);
    u32 nz = std::clamp<u32>(static_cast<u32>(std::ceil(span.z / cellSize)) + 1u, 4u, targetMaxCells + 10u);
    while (static_cast<u64>(nx) * ny * nz > 24000000ull && targetMaxCells > 24u) {
        targetMaxCells = (targetMaxCells * 3u) / 4u;
        cellSize = longest / static_cast<f32>(targetMaxCells);
        pad = std::max(cellSize * 2.5f, smoothR * 1.5f + cellSize * 2.0f);
        origin = totalBox.min - Vec3f{pad, pad, pad};
        span   = (totalBox.max + Vec3f{pad, pad, pad}) - origin;
        nx = std::clamp<u32>(static_cast<u32>(std::ceil(span.x / cellSize)) + 1u, 4u, targetMaxCells + 10u);
        ny = std::clamp<u32>(static_cast<u32>(std::ceil(span.y / cellSize)) + 1u, 4u, targetMaxCells + 10u);
        nz = std::clamp<u32>(static_cast<u32>(std::ceil(span.z / cellSize)) + 1u, 4u, targetMaxCells + 10u);
    }
    const size_t totalPts = static_cast<size_t>(nx) * ny * nz;

    auto idx3 = [nx, ny](u32 x, u32 y, u32 z) -> size_t {
        return (static_cast<size_t>(z) * ny + y) * nx + x;
    };

    // Precompute per-operand AABBs for O(1) narrow-band exterior culling (skips far-outside BVH traversals!)
    std::vector<Aabb3f> opBoxes(sdfs.size());
    for (size_t k = 0; k < sdfs.size(); ++k) {
        if (!sdfs[k].nodes.empty()) opBoxes[k] = sdfs[k].nodes[0].box;
    }
    const f32 narrowBand = smoothR * 2.5f + cellSize * 3.0f;
    auto boxExteriorDist = [](Vec3f p, const Aabb3f& b) -> f32 {
        const f32 dx = std::max({b.min.x - p.x, 0.0f, p.x - b.max.x});
        const f32 dy = std::max({b.min.y - p.y, 0.0f, p.y - b.max.y});
        const f32 dz = std::max({b.min.z - p.z, 0.0f, p.z - b.max.z});
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };

    // Sample combined signed distance field on grid in parallel across CPU cores!
    std::vector<f32> field(totalPts, 1e6f);
    auto sampleZSlice = [&](u32 z) {
        const f32 pz = origin.z + static_cast<f32>(z) * cellSize;
        for (u32 y = 0; y < ny; ++y) {
            const f32 py = origin.y + static_cast<f32>(y) * cellSize;
            for (u32 x = 0; x < nx; ++x) {
                const Vec3f p{origin.x + static_cast<f32>(x) * cellSize, py, pz};
                f32 minBoxD = 1e30f;
                for (size_t k = 0; k < opBoxes.size(); ++k) {
                    minBoxD = std::min(minBoxD, boxExteriorDist(p, opBoxes[k]));
                }
                if (minBoxD > narrowBand) {
                    field[idx3(x, y, z)] = minBoxD;
                    continue;
                }
                f32 d = (boxExteriorDist(p, opBoxes[0]) > narrowBand) ? boxExteriorDist(p, opBoxes[0]) : sdfs[0].evalSdf(p);
                for (size_t k = 1; k < sdfs.size(); ++k) {
                    const f32 bd = boxExteriorDist(p, opBoxes[k]);
                    const f32 dk = (bd > narrowBand) ? bd : sdfs[k].evalSdf(p);
                    d = smoothMin(d, dk, smoothR);
                }
                field[idx3(x, y, z)] = d;
            }
        }
    };

#ifndef __EMSCRIPTEN__
    const u32 hwThreads = std::max(1u, std::min<u32>(std::thread::hardware_concurrency(), nz));
    if (hwThreads > 1u && totalPts >= 8192u) {
        std::atomic<u32> nextZ{0u};
        std::vector<std::thread> workers;
        workers.reserve(hwThreads);
        for (u32 t = 0; t < hwThreads; ++t) {
            workers.emplace_back([&]() {
                while (true) {
                    const u32 z = nextZ.fetch_add(1u, std::memory_order_relaxed);
                    if (z >= nz) break;
                    sampleZSlice(z);
                }
            });
        }
        for (auto& w : workers) w.join();
    } else
#endif
    {
        for (u32 z = 0; z < nz; ++z) sampleZSlice(z);
    }

    // Optional narrow-band 3D smoothing filter when smoothing > cellSize
    if (smoothR > cellSize * 0.5f) {
        const u32 passes = std::clamp<u32>(static_cast<u32>(std::lround(smoothR / cellSize)), 1u, 4u);
        std::vector<f32> tmp(field.size());
        for (u32 pass = 0; pass < passes; ++pass) {
            tmp = field;
            for (u32 z = 1; z + 1 < nz; ++z) {
                for (u32 y = 1; y + 1 < ny; ++y) {
                    for (u32 x = 1; x + 1 < nx; ++x) {
                        const size_t id = idx3(x, y, z);
                        if (std::abs(field[id]) > smoothR * 2.5f + cellSize * 2.0f) continue;
                        const f32 avg = (field[idx3(x - 1, y, z)] + field[idx3(x + 1, y, z)] +
                                         field[idx3(x, y - 1, z)] + field[idx3(x, y + 1, z)] +
                                         field[idx3(x, y, z - 1)] + field[idx3(x, y, z + 1)] +
                                         field[id] * 2.0f) * 0.125f;
                        tmp[id] = avg;
                    }
                }
            }
            field.swap(tmp);
        }
    }

    // Surface Nets / Dual Contouring vertex placement per sign-changing cell
    const u32 cxN = nx - 1u, cyN = ny - 1u, czN = nz - 1u;
    auto cellIdx = [cxN, cyN](u32 x, u32 y, u32 z) -> size_t {
        return (static_cast<size_t>(z) * cyN + y) * cxN + x;
    };
    std::vector<u32> cellVert(static_cast<size_t>(cxN) * cyN * czN, kInvalidU32);

    static constexpr u32 kCubeEdges[12][2] = {
        {0,1},{2,3},{4,5},{6,7},
        {0,2},{1,3},{4,6},{5,7},
        {0,4},{1,5},{2,6},{3,7}
    };
    static constexpr u32 kCornerOff[8][3] = {
        {0,0,0},{1,0,0},{0,1,0},{1,1,0},
        {0,0,1},{1,0,1},{0,1,1},{1,1,1}
    };

    for (u32 z = 0; z < czN; ++z) {
        for (u32 y = 0; y < cyN; ++y) {
            for (u32 x = 0; x < cxN; ++x) {
                f32 val[8];
                u32 mask = 0;
                for (u32 c = 0; c < 8; ++c) {
                    val[c] = field[idx3(x + kCornerOff[c][0], y + kCornerOff[c][1], z + kCornerOff[c][2])];
                    if (val[c] < 0.0f) mask |= (1u << c);
                }
                if (mask == 0u || mask == 255u) continue;

                // Average exact zero-crossing points on sign-changing edges
                Vec3f acc{0, 0, 0};
                u32 crossings = 0;
                for (u32 e = 0; e < 12; ++e) {
                    const u32 c0 = kCubeEdges[e][0], c1 = kCubeEdges[e][1];
                    const bool s0 = (val[c0] < 0.0f), s1 = (val[c1] < 0.0f);
                    if (s0 == s1) continue;
                    const f32 denom = val[c1] - val[c0];
                    const f32 t = std::abs(denom) > 1e-12f ? std::clamp(-val[c0] / denom, 0.0f, 1.0f) : 0.5f;
                    const Vec3f p0{origin.x + static_cast<f32>(x + kCornerOff[c0][0]) * cellSize,
                                   origin.y + static_cast<f32>(y + kCornerOff[c0][1]) * cellSize,
                                   origin.z + static_cast<f32>(z + kCornerOff[c0][2]) * cellSize};
                    const Vec3f p1{origin.x + static_cast<f32>(x + kCornerOff[c1][0]) * cellSize,
                                   origin.y + static_cast<f32>(y + kCornerOff[c1][1]) * cellSize,
                                   origin.z + static_cast<f32>(z + kCornerOff[c1][2]) * cellSize};
                    acc = acc + (p0 * (1.0f - t) + p1 * t);
                    ++crossings;
                }
                if (crossings == 0) continue;
                Vec3f vp = acc * (1.0f / static_cast<f32>(crossings));

                // True 3x3 Hermite QEF Dual Contouring when !fast (preserves sharp CAD corners & edges!)
                if (!params.fast) {
                    const Vec3f cMin{origin.x + static_cast<f32>(x) * cellSize,
                                     origin.y + static_cast<f32>(y) * cellSize,
                                     origin.z + static_cast<f32>(z) * cellSize};
                    const Vec3f cMax = cMin + Vec3f{cellSize, cellSize, cellSize};

                    // Accumulate A^T A (symmetric 3x3) and A^T b from Hermite (p_k, n_k) at every edge crossing
                    f64 ata[6] = {0, 0, 0, 0, 0, 0}; // xx, xy, xz, yy, yz, zz
                    f64 atb[3] = {0, 0, 0};
                    for (u32 e = 0; e < 12; ++e) {
                        const u32 c0 = kCubeEdges[e][0], c1 = kCubeEdges[e][1];
                        if ((val[c0] < 0.0f) == (val[c1] < 0.0f)) continue;
                        const f32 denom = val[c1] - val[c0];
                        const f32 t = std::abs(denom) > 1e-12f ? std::clamp(-val[c0] / denom, 0.0f, 1.0f) : 0.5f;
                        const Vec3f p0{origin.x + static_cast<f32>(x + kCornerOff[c0][0]) * cellSize,
                                       origin.y + static_cast<f32>(y + kCornerOff[c0][1]) * cellSize,
                                       origin.z + static_cast<f32>(z + kCornerOff[c0][2]) * cellSize};
                        const Vec3f p1{origin.x + static_cast<f32>(x + kCornerOff[c1][0]) * cellSize,
                                       origin.y + static_cast<f32>(y + kCornerOff[c1][1]) * cellSize,
                                       origin.z + static_cast<f32>(z + kCornerOff[c1][2]) * cellSize};
                        const Vec3f pk = p0 * (1.0f - t) + p1 * t;

                        // Evaluate exact analytical SDF gradient (or central difference when smooth-blended)
                        Vec3f nk{0, 1, 0};
                        if (smoothR <= 1e-5f) {
                            f32 bestD = 1e6f;
                            for (const auto& s : sdfs) {
                                Vec3f g{};
                                const f32 d = s.evalSdf(pk, &g);
                                if (d < bestD) { bestD = d; nk = g; }
                            }
                        } else {
                            const f32 eps = cellSize * 0.25f;
                            auto sampleSmoothed = [&](const Vec3f& q) {
                                f32 d = sdfs[0].evalSdf(q);
                                for (size_t k = 1; k < sdfs.size(); ++k) d = smoothMin(d, sdfs[k].evalSdf(q), smoothR);
                                return d;
                            };
                            nk = {sampleSmoothed(pk + Vec3f{eps,0,0}) - sampleSmoothed(pk - Vec3f{eps,0,0}),
                                  sampleSmoothed(pk + Vec3f{0,eps,0}) - sampleSmoothed(pk - Vec3f{0,eps,0}),
                                  sampleSmoothed(pk + Vec3f{0,0,eps}) - sampleSmoothed(pk - Vec3f{0,0,eps})};
                        }
                        const f32 nl = length(nk);
                        if (nl < 1e-6f) continue;
                        nk = nk * (1.0f / nl);

                        // Shift coordinates relative to mass point `vp` for optimal conditioning!
                        const f64 rx = static_cast<f64>(pk.x - vp.x);
                        const f64 ry = static_cast<f64>(pk.y - vp.y);
                        const f64 rz = static_cast<f64>(pk.z - vp.z);
                        const f64 nx_ = nk.x, ny_ = nk.y, nz_ = nk.z;
                        const f64 dPlane = nx_ * rx + ny_ * ry + nz_ * rz;
                        ata[0] += nx_ * nx_; ata[1] += nx_ * ny_; ata[2] += nx_ * nz_;
                        ata[3] += ny_ * ny_; ata[4] += ny_ * nz_; ata[5] += nz_ * nz_;
                        atb[0] += nx_ * dPlane; atb[1] += ny_ * dPlane; atb[2] += nz_ * dPlane;
                    }

                    // Solve symmetric 3x3 QEF via Jacobi eigendecomposition + truncated SVD pseudoinverse
                    // (naturally preserves 1D planes, 2D sharp edges, AND 3D sharp corners without blowing up!)
                    f64 M[3][3] = {
                        {ata[0], ata[1], ata[2]},
                        {ata[1], ata[3], ata[4]},
                        {ata[2], ata[4], ata[5]}
                    };
                    f64 V[3][3] = {{1,0,0},{0,1,0},{0,0,1}};
                    for (int sweep = 0; sweep < 8; ++sweep) {
                        for (int pIdx = 0; pIdx < 3; ++pIdx) {
                            for (int qIdx = pIdx + 1; qIdx < 3; ++qIdx) {
                                const f64 mpq = M[pIdx][qIdx];
                                if (std::abs(mpq) < 1e-12) continue;
                                const f64 tau = (M[qIdx][qIdx] - M[pIdx][pIdx]) / (2.0 * mpq);
                                const f64 tRot = (tau >= 0.0) ? (1.0 / (tau + std::sqrt(1.0 + tau * tau)))
                                                              : (-1.0 / (-tau + std::sqrt(1.0 + tau * tau)));
                                const f64 cRot = 1.0 / std::sqrt(1.0 + tRot * tRot);
                                const f64 sRot = tRot * cRot;
                                for (int k = 0; k < 3; ++k) {
                                    if (k != pIdx && k != qIdx) {
                                        const f64 mkp = M[k][pIdx], mkq = M[k][qIdx];
                                        M[k][pIdx] = M[pIdx][k] = cRot * mkp - sRot * mkq;
                                        M[k][qIdx] = M[qIdx][k] = sRot * mkp + cRot * mkq;
                                    }
                                    const f64 vkp = V[k][pIdx], vkq = V[k][qIdx];
                                    V[k][pIdx] = cRot * vkp - sRot * vkq;
                                    V[k][qIdx] = sRot * vkp + cRot * vkq;
                                }
                                const f64 mpp = M[pIdx][pIdx], mqq = M[qIdx][qIdx];
                                M[pIdx][pIdx] = cRot * cRot * mpp - 2.0 * sRot * cRot * mpq + sRot * sRot * mqq;
                                M[qIdx][qIdx] = sRot * sRot * mpp + 2.0 * sRot * cRot * mpq + cRot * cRot * mqq;
                                M[pIdx][qIdx] = M[qIdx][pIdx] = 0.0;
                            }
                        }
                    }
                    const f64 maxEig = std::max({std::abs(M[0][0]), std::abs(M[1][1]), std::abs(M[2][2]), 1e-12});
                    const f64 svThresh = maxEig * 0.04;
                    f64 dx[3] = {0, 0, 0};
                    for (int k = 0; k < 3; ++k) {
                        if (M[k][k] > svThresh) {
                            const f64 proj = V[0][k] * atb[0] + V[1][k] * atb[1] + V[2][k] * atb[2];
                            const f64 scale = proj / (M[k][k] + 1e-6);
                            dx[0] += V[0][k] * scale;
                            dx[1] += V[1][k] * scale;
                            dx[2] += V[2][k] * scale;
                        }
                    }
                    Vec3f solved{vp.x + static_cast<f32>(dx[0]),
                                 vp.y + static_cast<f32>(dx[1]),
                                 vp.z + static_cast<f32>(dx[2])};
                    if (std::isfinite(solved.x) && std::isfinite(solved.y) && std::isfinite(solved.z)) {
                        vp.x = std::clamp(solved.x, cMin.x, cMax.x);
                        vp.y = std::clamp(solved.y, cMin.y, cMax.y);
                        vp.z = std::clamp(solved.z, cMin.z, cMax.z);
                    }
                }

                const u32 vid = static_cast<u32>(outMesh.positions.size());
                outMesh.positions.push_back(vp);
                cellVert[cellIdx(x, y, z)] = vid;
            }
        }
    }

    if (outMesh.positions.empty()) return false;

    auto emitQuad = [&](u32 a, u32 b, u32 c, u32 d, bool flip) {
        if (a == kInvalidU32 || b == kInvalidU32 || c == kInvalidU32 || d == kInvalidU32) return;
        if (flip) {
            outMesh.indices.push_back(a); outMesh.indices.push_back(c); outMesh.indices.push_back(b);
            outMesh.indices.push_back(a); outMesh.indices.push_back(d); outMesh.indices.push_back(c);
        } else {
            outMesh.indices.push_back(a); outMesh.indices.push_back(b); outMesh.indices.push_back(c);
            outMesh.indices.push_back(a); outMesh.indices.push_back(c); outMesh.indices.push_back(d);
        }
    };

    // Emit dual quads across every interior sign-changing grid edge
    for (u32 z = 1; z < czN; ++z) {
        for (u32 y = 1; y < cyN; ++y) {
            for (u32 x = 0; x < cxN; ++x) {
                const bool s0 = field[idx3(x, y, z)] < 0.0f;
                const bool s1 = field[idx3(x + 1, y, z)] < 0.0f;
                if (s0 != s1) {
                    emitQuad(cellVert[cellIdx(x, y - 1, z - 1)],
                             cellVert[cellIdx(x, y,     z - 1)],
                             cellVert[cellIdx(x, y,     z    )],
                             cellVert[cellIdx(x, y - 1, z    )],
                             !s0);
                }
            }
        }
    }
    for (u32 z = 1; z < czN; ++z) {
        for (u32 y = 0; y < cyN; ++y) {
            for (u32 x = 1; x < cxN; ++x) {
                const bool s0 = field[idx3(x, y, z)] < 0.0f;
                const bool s1 = field[idx3(x, y + 1, z)] < 0.0f;
                if (s0 != s1) {
                    emitQuad(cellVert[cellIdx(x - 1, y, z - 1)],
                             cellVert[cellIdx(x - 1, y, z    )],
                             cellVert[cellIdx(x,     y, z    )],
                             cellVert[cellIdx(x,     y, z - 1)],
                             !s0);
                }
            }
        }
    }
    for (u32 z = 0; z < czN; ++z) {
        for (u32 y = 1; y < cyN; ++y) {
            for (u32 x = 1; x < cxN; ++x) {
                const bool s0 = field[idx3(x, y, z)] < 0.0f;
                const bool s1 = field[idx3(x, y, z + 1)] < 0.0f;
                if (s0 != s1) {
                    emitQuad(cellVert[cellIdx(x - 1, y - 1, z)],
                             cellVert[cellIdx(x,     y - 1, z)],
                             cellVert[cellIdx(x,     y,     z)],
                             cellVert[cellIdx(x - 1, y,     z)],
                             !s0);
                }
            }
        }
    }

    if (outMesh.indices.empty()) return false;

    outMesh.creaseAngleDeg = 44.0f;
    outMesh.computeCreaseNormals();
    outMesh.recomputeBounds();

    // Optional QEM optimization when optimize > 0 (0..100%)
    if (params.optimize > 0) {
        const f32 frac = std::clamp(1.0f - static_cast<f32>(params.optimize) * 0.0085f, 0.15f, 0.98f);
        RetopoParams rp{};
        rp.targetRatio       = frac;
        rp.curvatureWeight   = 2.0f;
        rp.preserveHardEdges = true;
        rp.preserveBoundary  = true;
        CanonicalMesh simplified{};
        if (retopologizeQem(outMesh, rp, simplified) && !simplified.indices.empty()) {
            outMesh = std::move(simplified);
            outMesh.name = "Unite";
        }
    }

    return !outMesh.indices.empty();
}

} // namespace frame::cad
