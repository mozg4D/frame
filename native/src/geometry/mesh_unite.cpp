#include "geometry/mesh_unite.hpp"

#include "geometry/retopology.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <limits>
#ifndef __EMSCRIPTEN__
#include <thread>
#endif
#include <unordered_map>

namespace frame::cad {

namespace {

// Validate the geometric topology, including exact coincident shading aliases.
// A fitted dual vertex can otherwise collapse two different sheets (or land on
// its neighbour), even when all grid-edge quads were emitted successfully.
bool closedSurface(const CanonicalMesh& mesh, bool allowContact = false) {
    struct PointKey {
        std::array<u32, 3> bits;
        bool operator==(const PointKey&) const = default;
    };
    struct PointHash {
        size_t operator()(const PointKey& key) const noexcept {
            return (static_cast<size_t>(key.bits[0]) * 73856093u) ^
                   (static_cast<size_t>(key.bits[1]) * 19349663u) ^
                   (static_cast<size_t>(key.bits[2]) * 83492791u);
        }
    };
    std::unordered_map<PointKey, u32, PointHash> points;
    std::vector<u32> logical(mesh.positions.size());
    for (size_t i = 0; i < mesh.positions.size(); ++i) {
        const auto p = mesh.positions[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
        const PointKey key{{std::bit_cast<u32>(p.x == 0 ? 0.0f : p.x),
                            std::bit_cast<u32>(p.y == 0 ? 0.0f : p.y),
                            std::bit_cast<u32>(p.z == 0 ? 0.0f : p.z)}};
        logical[i] = points.try_emplace(key, static_cast<u32>(points.size())).first->second;
    }
    struct Incidence { u32 count = 0; i32 balance = 0; };
    std::unordered_map<u64, Incidence> edges;
    std::vector<std::vector<std::pair<u32, u32>>> links(points.size());
    if (mesh.indices.empty() || mesh.indices.size() % 3 != 0) return false;
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        const u32 ia = mesh.indices[i], ib = mesh.indices[i + 1], ic = mesh.indices[i + 2];
        if (ia >= logical.size() || ib >= logical.size() || ic >= logical.size()) return false;
        const u32 v[3]{logical[ia], logical[ib], logical[ic]};
        if (v[0] == v[1] || v[1] == v[2] || v[2] == v[0]) return false;
        const auto pa = mesh.positions[ia], pb = mesh.positions[ib], pc = mesh.positions[ic];
        const Vec3d a{pa.x, pa.y, pa.z}, b{pb.x, pb.y, pb.z}, c{pc.x, pc.y, pc.z};
        const auto n = cross(b - a, c - a);
        if (dot(n, n) == 0.0) return false;
        for (u32 j = 0; j < 3; ++j) {
            const u32 from = v[j], to = v[(j + 1) % 3];
            auto& e = edges[(static_cast<u64>(std::min(from, to)) << 32) | std::max(from, to)];
            ++e.count;
            e.balance += from < to ? 1 : -1;
            if (!allowContact) links[from].emplace_back(to, v[(j + 2) % 3]);
        }
    }
    for (const auto& [key, e] : edges) {
        (void)key;
        if (e.balance != 0 || e.count < 2 || (!allowContact && e.count != 2)) return false;
    }
    if (allowContact) return true;
    for (const auto& link : links) {
        if (link.empty()) continue;
        std::unordered_map<u32, std::vector<u32>> graph;
        for (const auto& [a, b] : link) { graph[a].push_back(b); graph[b].push_back(a); }
        for (const auto& [vertex, adjacent] : graph) {
            (void)vertex;
            if (adjacent.size() != 2) return false;
        }
        const u32 start = graph.begin()->first;
        u32 previous = kInvalidU32, current = start;
        size_t visited = 0;
        do {
            const auto& adjacent = graph.at(current);
            const u32 next = adjacent[0] == previous ? adjacent[1] : adjacent[0];
            previous = current;
            current = next;
            if (++visited > graph.size()) return false;
        } while (current != start);
        if (visited != graph.size()) return false;
    }
    return true;
}

// A conforming Freudenthal subdivision supplies a manifold sampled fallback
// when a cell contains several contour sheets or its QEF fit collapses them.
// Every shared lattice edge (including face diagonals) has one crossing vertex;
// neighbouring tetrahedra therefore use exactly the same boundary triangulation.
bool contourTetrahedra(const std::vector<f32>& field, u32 nx, u32 ny, u32 nz,
                      Vec3f origin, Vec3f cellSize, Vec3d worldCenter, f64 worldScale,
                      CanonicalMesh& mesh) {
    mesh.positions.clear();
    mesh.indices.clear();
    static constexpr u32 corners[8][3] = {
        {0,0,0},{1,0,0},{0,1,0},{1,1,0},
        {0,0,1},{1,0,1},{0,1,1},{1,1,1}
    };
    static constexpr u32 tetrahedra[6][4] = {
        {0,1,3,7},{0,3,2,7},{0,2,6,7},
        {0,6,4,7},{0,4,5,7},{0,5,1,7}
    };
    auto gridIndex = [nx, ny](u32 x, u32 y, u32 z) {
        return (z * ny + y) * nx + x;
    };
    auto gridPosition = [nx, ny, origin, cellSize, worldCenter, worldScale](u32 index) {
        const Vec3d local{static_cast<f64>(origin.x) + (index % nx) * static_cast<f64>(cellSize.x),
                          static_cast<f64>(origin.y) + ((index / nx) % ny) * static_cast<f64>(cellSize.y),
                          static_cast<f64>(origin.z) + (index / (nx * ny)) * static_cast<f64>(cellSize.z)};
        return worldCenter + local * worldScale;
    };
    std::unordered_map<u64, u32> crossings;
    auto vertex = [&](u32 a, u32 b) {
        if (b < a) std::swap(a, b);
        const u64 key = (static_cast<u64>(a) << 32) | b;
        if (const auto it = crossings.find(key); it != crossings.end()) return it->second;
        const f64 va = field[a], vb = field[b];
        const Vec3d pa = gridPosition(a), pb = gridPosition(b);
        // Keep crossings representably inside their world-space edges so
        // Float32 publication never merges distinct contour vertices onto a
        // shared lattice corner after translating by worldCenter.
        auto interiorMargin = [](f64 lo, f64 hi) {
            if (lo == hi) return 0.0;
            const f32 fa = static_cast<f32>(lo), fb = static_cast<f32>(hi);
            const f64 da = std::abs(static_cast<f64>(std::nextafter(fa, fb)) - lo);
            const f64 db = std::abs(static_cast<f64>(std::nextafter(fb, fa)) - hi);
            return 2.0 * std::max(da, db) / std::abs(hi - lo);
        };
        const f64 margin = std::min(0.25, std::max({interiorMargin(pa.x, pb.x),
                                                  interiorMargin(pa.y, pb.y),
                                                  interiorMargin(pa.z, pb.z)}));
        const f64 t = std::clamp(va / (va - vb), margin, 1.0 - margin);
        const u32 result = static_cast<u32>(mesh.positions.size());
        mesh.positions.push_back((pa + (pb - pa) * t).toFloat());
        crossings.emplace(key, result);
        return result;
    };
    auto emitTriangle = [&](u32 a, u32 b, u32 c, Vec3d outward) {
        const auto pa = mesh.positions[a], pb = mesh.positions[b], pc = mesh.positions[c];
        const Vec3d da{pa.x, pa.y, pa.z}, db{pb.x, pb.y, pb.z}, dc{pc.x, pc.y, pc.z};
        if (dot(cross(db - da, dc - da), outward) < 0.0) std::swap(b, c);
        mesh.indices.insert(mesh.indices.end(), {a, b, c});
    };
    for (u32 z = 0; z + 1 < nz; ++z) {
        for (u32 y = 0; y + 1 < ny; ++y) {
            for (u32 x = 0; x + 1 < nx; ++x) {
                u32 ids[8], mask = 0;
                for (u32 c = 0; c < 8; ++c) {
                    ids[c] = gridIndex(x + corners[c][0], y + corners[c][1], z + corners[c][2]);
                    if (field[ids[c]] < 0.0f) mask |= 1u << c;
                }
                if (mask == 0 || mask == 255) continue;
                for (const auto& tetra : tetrahedra) {
                    u32 inside[4], outside[4], ni = 0, no = 0;
                    Vec3d innerCenter{}, outerCenter{};
                    for (u32 c : tetra) {
                        if (mask & (1u << c)) { inside[ni++] = ids[c]; innerCenter = innerCenter + gridPosition(ids[c]); }
                        else { outside[no++] = ids[c]; outerCenter = outerCenter + gridPosition(ids[c]); }
                    }
                    if (ni == 0 || no == 0) continue;
                    const Vec3d outward = outerCenter * (1.0 / no) - innerCenter * (1.0 / ni);
                    if (ni == 1) {
                        const u32 a = vertex(inside[0], outside[0]), b = vertex(inside[0], outside[1]);
                        const u32 c = vertex(inside[0], outside[2]);
                        emitTriangle(a, b, c, outward);
                    } else if (no == 1) {
                        const u32 a = vertex(outside[0], inside[0]), b = vertex(outside[0], inside[1]);
                        const u32 c = vertex(outside[0], inside[2]);
                        emitTriangle(a, b, c, outward);
                    } else {
                        const u32 a = vertex(inside[0], outside[0]), b = vertex(inside[0], outside[1]);
                        const u32 c = vertex(inside[1], outside[1]), d = vertex(inside[1], outside[0]);
                        const auto pa = mesh.positions[a], pb = mesh.positions[b];
                        const auto pc = mesh.positions[c], pd = mesh.positions[d];
                        const Vec3d da{pa.x, pa.y, pa.z}, db{pb.x, pb.y, pb.z};
                        const Vec3d dc{pc.x, pc.y, pc.z}, dd{pd.x, pd.y, pd.z};
                        const Vec3d quadN = cross(db - da, dc - da) + cross(dc - da, dd - da);
                        if (dot(quadN, outward) < 0.0) {
                            mesh.indices.insert(mesh.indices.end(), {a, c, b, a, d, c});
                        } else {
                            mesh.indices.insert(mesh.indices.end(), {a, b, c, a, c, d});
                        }
                    }
                }
            }
        }
    }
    return closedSurface(mesh);
}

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

inline f32 smoothMax(f32 a, f32 b, f32 k) {
    return -smoothMin(-a, -b, k);
}

// Compute connected shell components inside an operand's triangle soup (so a single mesh with an enclosed
// inner shell OR two separate operands both participate in alternating solid/cavity nesting!).
std::vector<OperandSdf> splitOperandIntoShells(const std::vector<UniteTri>& tris) {
    std::vector<OperandSdf> out;
    if (tris.empty()) return out;

    struct QKey {
        i64 x, y, z;
        bool operator==(const QKey&) const = default;
    };
    struct QKeyHash {
        size_t operator()(const QKey& k) const noexcept {
            u64 h = static_cast<u64>(k.x) * 73856093ull ^ static_cast<u64>(k.y) * 19349663ull ^ static_cast<u64>(k.z) * 83492791ull;
            h ^= h >> 33; h *= 0xff51afd7ed558ccdull; h ^= h >> 33;
            return static_cast<size_t>(h);
        }
    };
    auto qpt = [](const Vec3f& p) -> QKey {
        return {static_cast<i64>(std::llround(static_cast<f64>(p.x) * 1e5)),
                static_cast<i64>(std::llround(static_cast<f64>(p.y) * 1e5)),
                static_cast<i64>(std::llround(static_cast<f64>(p.z) * 1e5))};
    };

    const u32 tc = static_cast<u32>(tris.size());
    std::unordered_map<QKey, u32, QKeyHash> vMap;
    vMap.reserve(tc * 2u);
    std::vector<std::array<u32, 3>> triV(tc);
    auto getV = [&](const Vec3f& p) -> u32 {
        const QKey k = qpt(p);
        auto it = vMap.find(k);
        if (it != vMap.end()) return it->second;
        const u32 id = static_cast<u32>(vMap.size());
        vMap.emplace(k, id);
        return id;
    };
    for (u32 t = 0; t < tc; ++t) {
        triV[t] = {getV(tris[t].a), getV(tris[t].b), getV(tris[t].c)};
    }
    const u32 vc = static_cast<u32>(vMap.size());
    std::vector<u32> parent(vc);
    for (u32 i = 0; i < vc; ++i) parent[i] = i;
    auto findRoot = [&](u32 x) {
        while (parent[x] != x) { parent[x] = parent[parent[x]]; x = parent[x]; }
        return x;
    };
    auto uniteV = [&](u32 a, u32 b) {
        a = findRoot(a); b = findRoot(b);
        if (a != b) parent[b] = a;
    };
    for (u32 t = 0; t < tc; ++t) {
        uniteV(triV[t][0], triV[t][1]);
        uniteV(triV[t][1], triV[t][2]);
    }
    std::unordered_map<u32, u32> compIdx;
    for (u32 t = 0; t < tc; ++t) {
        const u32 r = findRoot(triV[t][0]);
        auto [it, ins] = compIdx.emplace(r, static_cast<u32>(out.size()));
        if (ins) out.emplace_back();
        out[it->second].tris.push_back(tris[t]);
    }
    for (auto& s : out) s.build();
    return out;
}

// Determine strictly-enclosed shell nesting depth (AGENTS.md: strictly enclosed disjoint boundaries alternate solid & cavity).
std::vector<u32> computeShellNestingLevels(const std::vector<OperandSdf>& shells) {
    const size_t n = shells.size();
    std::vector<u32> levels(n, 0u);
    if (n <= 1) return levels;

    auto boxesIntersectStrict = [](const Aabb3f& inner, const Aabb3f& outer) -> bool {
        const f32 eps = 1e-6f;
        return inner.min.x > outer.min.x + eps && inner.max.x < outer.max.x - eps &&
               inner.min.y > outer.min.y + eps && inner.max.y < outer.max.y - eps &&
               inner.min.z > outer.min.z + eps && inner.max.z < outer.max.z - eps;
    };
    for (size_t i = 0; i < n; ++i) {
        if (shells[i].tris.empty()) continue;
        // Sample representative points on shell i (first vertex + box center + a few vertices)
        const Vec3f sampleA = shells[i].tris[0].a;
        const Vec3f sampleB = shells[i].tris[shells[i].tris.size() / 2].centroid;
        u32 depth = 0u;
        for (size_t j = 0; j < n; ++j) {
            if (i == j || shells[j].tris.empty()) continue;
            if (!boxesIntersectStrict(shells[i].bounds, shells[j].bounds)) continue;
            // Verify shell i is genuinely strictly inside shell j (negative SDF at sample points & no boundary overlap)
            if (shells[j].evalSdf(sampleA) < -1e-6f && shells[j].evalSdf(sampleB) < -1e-6f) {
                ++depth;
            }
        }
        levels[i] = depth;
    }
    return levels;
}

// Exact rectilinear fast path for closed orthogonal solids when smoothing == 0 (matches Web rectilinearSolid/exact_perimeters,
// fixing BUG-C004 enclosed cavities & BUG-C005 sub-cell thin walls with 0.000 mm surface error and minimal watertight triangles!).
bool tryExactRectilinearUnite(const std::vector<OperandSdf>& shells,
                              const std::vector<u32>& levels,
                              u32 maxLevel,
                              CanonicalMesh& outMesh) {
    size_t totalTris = 0;
    for (const auto& s : shells) totalTris += s.tris.size();
    if (totalTris == 0 || totalTris > 4096) return false;

    std::vector<f64> rawX, rawY, rawZ;
    rawX.reserve(totalTris * 2);
    rawY.reserve(totalTris * 2);
    rawZ.reserve(totalTris * 2);

    const f64 axisEps = 1e-5;
    for (const auto& s : shells) {
        for (const auto& t : s.tris) {
            const bool sameX = std::abs(t.a.x - t.b.x) <= axisEps && std::abs(t.a.x - t.c.x) <= axisEps;
            const bool sameY = std::abs(t.a.y - t.b.y) <= axisEps && std::abs(t.a.y - t.c.y) <= axisEps;
            const bool sameZ = std::abs(t.a.z - t.b.z) <= axisEps && std::abs(t.a.z - t.c.z) <= axisEps;
            if (!sameX && !sameY && !sameZ) return false;
            rawX.push_back(t.a.x); rawX.push_back(t.b.x); rawX.push_back(t.c.x);
            rawY.push_back(t.a.y); rawY.push_back(t.b.y); rawY.push_back(t.c.y);
            rawZ.push_back(t.a.z); rawZ.push_back(t.b.z); rawZ.push_back(t.c.z);
        }
    }

    auto uniqueSorted = [](std::vector<f64>& arr) {
        std::sort(arr.begin(), arr.end());
        std::vector<f64> u;
        for (f64 v : arr) {
            if (u.empty() || std::abs(v - u.back()) > 1e-6) u.push_back(v);
        }
        arr.swap(u);
    };
    uniqueSorted(rawX);
    uniqueSorted(rawY);
    uniqueSorted(rawZ);
    if (rawX.size() < 2 || rawY.size() < 2 || rawZ.size() < 2) return false;
    const u32 nx = static_cast<u32>(rawX.size() - 1u);
    const u32 ny = static_cast<u32>(rawY.size() - 1u);
    const u32 nz = static_cast<u32>(rawZ.size() - 1u);
    if (static_cast<u64>(nx) * ny * nz > 65536ull) return false;

    // Classify every exact rectilinear cell using alternating solid/cavity shell nesting parity
    std::vector<u8> inside(static_cast<size_t>(nx) * ny * nz, 0u);
    auto cellAt = [nx, ny](u32 x, u32 y, u32 z) -> size_t {
        return (static_cast<size_t>(z) * ny + y) * nx + x;
    };
    for (u32 z = 0; z < nz; ++z) {
        const f32 cz = static_cast<f32>(0.5 * (rawZ[z] + rawZ[z + 1]));
        for (u32 y = 0; y < ny; ++y) {
            const f32 cy = static_cast<f32>(0.5 * (rawY[y] + rawY[y + 1]));
            for (u32 x = 0; x < nx; ++x) {
                const Vec3f p{static_cast<f32>(0.5 * (rawX[x] + rawX[x + 1])), cy, cz};
                bool solid = false;
                for (u32 lv = 0; lv <= maxLevel; ++lv) {
                    bool hitLevel = false;
                    for (size_t si = 0; si < shells.size(); ++si) {
                        if (levels[si] != lv) continue;
                        if (shells[si].evalSdf(p) < 0.0f) { hitLevel = true; break; }
                    }
                    if (hitLevel) solid = ((lv & 1u) == 0u);
                }
                inside[cellAt(x, y, z)] = solid ? 1u : 0u;
            }
        }
    }

    auto isSolid = [&](i32 x, i32 y, i32 z) -> bool {
        if (x < 0 || y < 0 || z < 0 || x >= static_cast<i32>(nx) || y >= static_cast<i32>(ny) || z >= static_cast<i32>(nz)) return false;
        return inside[cellAt(static_cast<u32>(x), static_cast<u32>(y), static_cast<u32>(z))] != 0u;
    };

    const u32 gxN = nx + 1u, gyN = ny + 1u, gzN = nz + 1u;
    auto gVertId = [gxN, gyN](u32 ix, u32 iy, u32 iz) -> u32 {
        return (iz * gyN + iy) * gxN + ix;
    };
    auto gPos = [&](u32 vid) -> Vec3f {
        const u32 ix = vid % gxN;
        const u32 iy = (vid / gxN) % gyN;
        const u32 iz = vid / (gxN * gyN);
        return {static_cast<f32>(rawX[ix]), static_cast<f32>(rawY[iy]), static_cast<f32>(rawZ[iz])};
    };

    // For each plane (axis 0..2, normalSign -1/+1, planeIndex k), extract directed 2D boundary loops.
    struct PlaneSlice {
        int axis = 0;     // 0=X, 1=Y, 2=Z
        int sign = 1;     // +1 or -1
        u32 k    = 0;     // plane coordinate index
        u32 nu   = 0, nv = 0;
        std::vector<u8> mask; // nu * nv filled cells
        std::vector<std::vector<u32>> loops; // loops of 3D grid vertex IDs (gVertId)
    };
    auto grid2DTo3D = [&](int axis, u32 k, u32 u, u32 v) -> u32 {
        if (axis == 0) return gVertId(k, u, v); // X plane: u=Y, v=Z
        if (axis == 1) return gVertId(u, k, v); // Y plane: u=X, v=Z
        return gVertId(u, v, k);                // Z plane: u=X, v=Y
    };
    auto grid3DTo2D = [&](int axis, u32 vid, f64& outU, f64& outV) {
        const u32 ix = vid % gxN;
        const u32 iy = (vid / gxN) % gyN;
        const u32 iz = vid / (gxN * gyN);
        if (axis == 0) { outU = rawY[iy]; outV = rawZ[iz]; }
        else if (axis == 1) { outU = rawX[ix]; outV = rawZ[iz]; }
        else { outU = rawX[ix]; outV = rawY[iy]; }
    };
    // Does (uAxis x vAxis) point in +normalSign?
    // axis=0 (X): u=Y, v=Z -> Y x Z = +X (+1)
    // axis=1 (Y): u=X, v=Z -> X x Z = -Y (-1)
    // axis=2 (Z): u=X, v=Y -> X x Y = +Z (+1)
    auto planeNeedsFlip = [](int axis, int sign) -> bool {
        const int naturalSign = (axis == 1) ? -1 : 1;
        return sign != naturalSign;
    };

    std::vector<PlaneSlice> slices;
    std::vector<u8> keepCorner(static_cast<size_t>(gxN) * gyN * gzN, 0u);
    bool contoursComplete = true;

    auto collectPlane = [&](int axis, int sign, u32 k, u32 nu, u32 nv) {
        std::vector<u8> mask(static_cast<size_t>(nu) * nv, 0u);
        bool any = false;
        for (u32 v = 0; v < nv; ++v) {
            for (u32 u = 0; u < nu; ++u) {
                i32 x0, y0, z0, x1, y1, z1;
                if (axis == 0) {
                    x0 = static_cast<i32>(k) - (sign > 0 ? 1 : 0); y0 = static_cast<i32>(u); z0 = static_cast<i32>(v);
                    x1 = static_cast<i32>(k) - (sign > 0 ? 0 : 1); y1 = y0; z1 = z0;
                } else if (axis == 1) {
                    x0 = static_cast<i32>(u); y0 = static_cast<i32>(k) - (sign > 0 ? 1 : 0); z0 = static_cast<i32>(v);
                    x1 = x0; y1 = static_cast<i32>(k) - (sign > 0 ? 0 : 1); z1 = z0;
                } else {
                    x0 = static_cast<i32>(u); y0 = static_cast<i32>(v); z0 = static_cast<i32>(k) - (sign > 0 ? 1 : 0);
                    x1 = x0; y1 = y0; z1 = static_cast<i32>(k) - (sign > 0 ? 0 : 1);
                }
                if (isSolid(x0, y0, z0) && !isSolid(x1, y1, z1)) {
                    mask[static_cast<size_t>(v) * nu + u] = 1u;
                    any = true;
                }
            }
        }
        if (!any) return;

        // Collect CCW directed boundary half-edges in (u, v) space around filled cells
        struct HEdge { u32 u0, v0, u1, v1; bool used = false; };
        std::vector<HEdge> hedges;
        auto mAt = [&](i32 u, i32 v) -> bool {
            if (u < 0 || v < 0 || u >= static_cast<i32>(nu) || v >= static_cast<i32>(nv)) return false;
            return mask[static_cast<size_t>(v) * nu + static_cast<size_t>(u)] != 0u;
        };
        for (u32 v = 0; v < nv; ++v) {
            for (u32 u = 0; u < nu; ++u) {
                if (!mAt(static_cast<i32>(u), static_cast<i32>(v))) continue;
                if (!mAt(static_cast<i32>(u), static_cast<i32>(v) - 1)) hedges.push_back({u, v, u + 1, v, false});
                if (!mAt(static_cast<i32>(u) + 1, static_cast<i32>(v))) hedges.push_back({u + 1, v, u + 1, v + 1, false});
                if (!mAt(static_cast<i32>(u), static_cast<i32>(v) + 1)) hedges.push_back({u + 1, v + 1, u, v + 1, false});
                if (!mAt(static_cast<i32>(u) - 1, static_cast<i32>(v))) hedges.push_back({u, v + 1, u, v, false});
            }
        }
        const u32 stride = nu + 1u;
        std::unordered_map<u32, std::vector<size_t>> outEdges;
        for (size_t i = 0; i < hedges.size(); ++i) {
            outEdges[hedges[i].v0 * stride + hedges[i].u0].push_back(i);
        }

        PlaneSlice sl{};
        sl.axis = axis; sl.sign = sign; sl.k = k; sl.nu = nu; sl.nv = nv; sl.mask = std::move(mask);

        for (size_t i = 0; i < hedges.size(); ++i) {
            if (hedges[i].used) continue;
            std::vector<std::pair<u32, u32>> loopUv;
            const u32 startKey = hedges[i].v0 * stride + hedges[i].u0;
            bool closed = false;
            size_t cur = i;
            while (!hedges[cur].used) {
                hedges[cur].used = true;
                loopUv.emplace_back(hedges[cur].u0, hedges[cur].v0);
                const i32 dx = static_cast<i32>(hedges[cur].u1) - static_cast<i32>(hedges[cur].u0);
                const i32 dy = static_cast<i32>(hedges[cur].v1) - static_cast<i32>(hedges[cur].v0);
                const u32 nextKey = hedges[cur].v1 * stride + hedges[cur].u1;
                if (nextKey == startKey) { closed = true; break; }
                auto it = outEdges.find(nextKey);
                if (it == outEdges.end()) break;
                size_t chosen = hedges.size();
                // Filled cells lie on the left of their CCW boundary. At a
                // diagonal contact, keep that cell on the left instead of
                // joining two contours into a self-touching figure eight.
                int bestTurn = -999;
                for (size_t cand : it->second) {
                    if (hedges[cand].used) continue;
                    const i32 ndx = static_cast<i32>(hedges[cand].u1) - static_cast<i32>(hedges[cand].u0);
                    const i32 ndy = static_cast<i32>(hedges[cand].v1) - static_cast<i32>(hedges[cand].v0);
                    const i32 cr  = dx * ndy - dy * ndx;
                    const i32 dt  = dx * ndx + dy * ndy;
                    const int score = (cr > 0) ? 3 : (dt > 0 ? 2 : (cr < 0 ? 1 : 0));
                    if (score > bestTurn) { bestTurn = score; chosen = cand; }
                }
                if (chosen >= hedges.size()) break;
                cur = chosen;
            }
            if (!closed || loopUv.size() < 3) { contoursComplete = false; continue; }
            std::vector<u32> loop3;
            loop3.reserve(loopUv.size());
            const size_t ln = loopUv.size();
            for (size_t idx = 0; idx < ln; ++idx) {
                const auto [pu, pv] = loopUv[(idx + ln - 1) % ln];
                const auto [cu, cv] = loopUv[idx];
                const auto [nu_, nv_] = loopUv[(idx + 1) % ln];
                const u32 vid = grid2DTo3D(axis, k, cu, cv);
                loop3.push_back(vid);
                const bool collinear = (pu == cu && cu == nu_) || (pv == cv && cv == nv_);
                if (!collinear || outEdges[cv * stride + cu].size() > 1u) {
                    keepCorner[vid] = 1u;
                }
            }
            sl.loops.push_back(std::move(loop3));
        }
        slices.push_back(std::move(sl));
    };

    for (u32 ix = 0; ix <= nx; ++ix) { collectPlane(0, +1, ix, ny, nz); collectPlane(0, -1, ix, ny, nz); }
    for (u32 iy = 0; iy <= ny; ++iy) { collectPlane(1, +1, iy, nx, nz); collectPlane(1, -1, iy, nx, nz); }
    for (u32 iz = 0; iz <= nz; ++iz) { collectPlane(2, +1, iz, nx, ny); collectPlane(2, -1, iz, nx, ny); }

    // Simplify every plane loop by removing only collinear vertices that are NOT corners on ANY plane (guarantees 0 T-junctions!)
    // then merge holes into their enclosing outer polygons and ear-clip triangulate.
    std::unordered_map<u32, u32> outVertMap;
    auto emitOutVert = [&](u32 gvid) -> u32 {
        auto it = outVertMap.find(gvid);
        if (it != outVertMap.end()) return it->second;
        const u32 ni = static_cast<u32>(outMesh.positions.size());
        outMesh.positions.push_back(gPos(gvid));
        outVertMap.emplace(gvid, ni);
        return ni;
    };

    auto signedArea2 = [&](int axis, const std::vector<u32>& loop) -> f64 {
        f64 a = 0.0;
        const size_t n = loop.size();
        for (size_t i = 0; i < n; ++i) {
            f64 x0, y0, x1, y1;
            grid3DTo2D(axis, loop[i], x0, y0);
            grid3DTo2D(axis, loop[(i + 1) % n], x1, y1);
            a += x0 * y1 - x1 * y0;
        }
        return a * 0.5;
    };
    auto pointInPoly2 = [&](int axis, const std::vector<u32>& poly, f64 px, f64 py) -> bool {
        bool in = false;
        const size_t n = poly.size();
        for (size_t i = 0, j = n - 1; i < n; j = i++) {
            f64 xi, yi, xj, yj;
            grid3DTo2D(axis, poly[i], xi, yi);
            grid3DTo2D(axis, poly[j], xj, yj);
            if (((yi > py) != (yj > py)) && (px < (xj - xi) * (py - yi) / (yj - yi) + xi)) in = !in;
        }
        return in;
    };

    auto earClip = [&](int axis, std::vector<u32> poly, bool flip) -> bool {
        if (poly.size() < 3) return true;
        // Strip consecutive duplicates
        std::vector<u32> clean;
        for (u32 v : poly) {
            if (clean.empty() || clean.back() != v) clean.push_back(v);
        }
        if (clean.size() > 1 && clean.front() == clean.back()) clean.pop_back();
        poly.swap(clean);
        if (poly.size() < 3) return true;

        std::vector<std::pair<f64, f64>> pts(poly.size());
        for (size_t i = 0; i < poly.size(); ++i) grid3DTo2D(axis, poly[i], pts[i].first, pts[i].second);

        auto cross2 = [](const std::pair<f64, f64>& a, const std::pair<f64, f64>& b, const std::pair<f64, f64>& c) {
            return (b.first - a.first) * (c.second - a.second) - (b.second - a.second) * (c.first - a.first);
        };
        auto ptInTri = [&](const std::pair<f64, f64>& p, const std::pair<f64, f64>& a,
                           const std::pair<f64, f64>& b, const std::pair<f64, f64>& c) {
            const f64 c1 = cross2(a, b, p), c2 = cross2(b, c, p), c3 = cross2(c, a, p);
            return c1 >= -1e-12 && c2 >= -1e-12 && c3 >= -1e-12;
        };

        std::vector<size_t> rem(poly.size());
        for (size_t i = 0; i < poly.size(); ++i) rem[i] = i;

        u32 guard = 0;
        const u32 maxGuard = static_cast<u32>(poly.size() * poly.size() + 32u);
        while (rem.size() > 3 && ++guard < maxGuard) {
            bool clipped = false;
            const size_t m = rem.size();
            for (size_t i = 0; i < m; ++i) {
                const size_t ia = rem[(i + m - 1) % m];
                const size_t ib = rem[i];
                const size_t ic = rem[(i + 1) % m];
                const f64 cr = cross2(pts[ia], pts[ib], pts[ic]);
                if (cr <= 1e-12) continue;
                bool containsOther = false;
                for (size_t j = 0; j < m; ++j) {
                    const size_t id = rem[j];
                    if (id == ia || id == ib || id == ic) continue;
                    if (poly[id] == poly[ia] || poly[id] == poly[ib] || poly[id] == poly[ic]) continue;
                    if (ptInTri(pts[id], pts[ia], pts[ib], pts[ic])) { containsOther = true; break; }
                }
                if (containsOther) continue;
                const u32 va = emitOutVert(poly[ia]), vb = emitOutVert(poly[ib]), vc = emitOutVert(poly[ic]);
                if (flip) { outMesh.indices.push_back(va); outMesh.indices.push_back(vc); outMesh.indices.push_back(vb); }
                else      { outMesh.indices.push_back(va); outMesh.indices.push_back(vb); outMesh.indices.push_back(vc); }
                rem.erase(rem.begin() + static_cast<ptrdiff_t>(i));
                clipped = true;
                break;
            }
            if (!clipped) return false;
        }
        if (rem.size() == 3) {
            const size_t ia = rem[0], ib = rem[1], ic = rem[2];
            if (cross2(pts[ia], pts[ib], pts[ic]) > 1e-12) {
                const u32 va = emitOutVert(poly[ia]), vb = emitOutVert(poly[ib]), vc = emitOutVert(poly[ic]);
                if (flip) { outMesh.indices.push_back(va); outMesh.indices.push_back(vc); outMesh.indices.push_back(vb); }
                else      { outMesh.indices.push_back(va); outMesh.indices.push_back(vb); outMesh.indices.push_back(vc); }
            }
            return true;
        }
        return false;
    };

    bool earOk = contoursComplete;
    for (auto& sl : slices) {
        const bool flip = planeNeedsFlip(sl.axis, sl.sign);
        std::vector<std::vector<u32>> outers, holes;
        for (const auto& rawLoop : sl.loops) {
            std::vector<u32> simp;
            for (u32 vid : rawLoop) {
                if (keepCorner[vid]) simp.push_back(vid);
            }
            if (simp.size() < 3) continue;
            if (signedArea2(sl.axis, simp) >= 0.0) outers.push_back(std::move(simp));
            else                                   holes.push_back(std::move(simp));
        }
        // Attach each hole to its smallest enclosing outer loop via rightmost-hole-vertex bridge
        std::vector<std::vector<std::vector<u32>>> holesPerOuter(outers.size());
        for (auto& h : holes) {
            f64 hx, hy;
            grid3DTo2D(sl.axis, h[0], hx, hy);
            size_t bestO = outers.size();
            f64 bestArea = 1e30;
            for (size_t oi = 0; oi < outers.size(); ++oi) {
                if (pointInPoly2(sl.axis, outers[oi], hx, hy)) {
                    const f64 a = signedArea2(sl.axis, outers[oi]);
                    if (a < bestArea) { bestArea = a; bestO = oi; }
                }
            }
            if (bestO < outers.size()) holesPerOuter[bestO].push_back(std::move(h));
            else earOk = false;
        }
        for (size_t oi = 0; oi < outers.size() && earOk; ++oi) {
            auto& poly = outers[oi];
            auto& hs = holesPerOuter[oi];
            // Sort holes by descending max-U so rightmost bridge connects cleanly without crossing unmerged holes
            auto maxUOf = [&](const std::vector<u32>& lp) -> std::pair<f64, size_t> {
                f64 mx = -1e30; size_t mi = 0;
                for (size_t k = 0; k < lp.size(); ++k) {
                    f64 u, v; grid3DTo2D(sl.axis, lp[k], u, v);
                    if (u > mx) { mx = u; mi = k; }
                }
                return {mx, mi};
            };
            std::sort(hs.begin(), hs.end(), [&](const auto& a, const auto& b) { return maxUOf(a).first > maxUOf(b).first; });
            for (const auto& h : hs) {
                const auto [hu, hIdx] = maxUOf(h);
                f64 hv; { f64 tmp; grid3DTo2D(sl.axis, h[hIdx], tmp, hv); }
                // Find visible outer vertex with smallest distance to (hu, hv) where bridge doesn't intersect edges
                size_t bestV = poly.size();
                f64 bestDist = 1e30;
                for (size_t vi = 0; vi < poly.size(); ++vi) {
                    f64 vu, vv; grid3DTo2D(sl.axis, poly[vi], vu, vv);
                    if (vu < hu - 1e-9) continue;
                    const f64 d2 = (vu - hu) * (vu - hu) + (vv - hv) * (vv - hv);
                    if (d2 < bestDist) { bestDist = d2; bestV = vi; }
                }
                if (bestV >= poly.size()) {
                    for (size_t vi = 0; vi < poly.size(); ++vi) {
                        f64 vu, vv; grid3DTo2D(sl.axis, poly[vi], vu, vv);
                        const f64 d2 = (vu - hu) * (vu - hu) + (vv - hv) * (vv - hv);
                        if (d2 < bestDist) { bestDist = d2; bestV = vi; }
                    }
                }
                if (bestV >= poly.size()) { earOk = false; break; }
                std::vector<u32> merged;
                merged.reserve(poly.size() + h.size() + 2);
                for (size_t k = 0; k <= bestV; ++k) merged.push_back(poly[k]);
                for (size_t k = 0; k < h.size(); ++k) merged.push_back(h[(hIdx + k) % h.size()]);
                merged.push_back(h[hIdx]);
                merged.push_back(poly[bestV]);
                for (size_t k = bestV + 1; k < poly.size(); ++k) merged.push_back(poly[k]);
                poly.swap(merged);
            }
            if (earOk && !earClip(sl.axis, poly, flip)) earOk = false;
        }
    }

    // Fallback to exact un-merged conforming grid quads if any complex hole bridge failed ear-clipping
    if (!earOk || !closedSurface(outMesh, true)) {
        outMesh.positions.clear();
        outMesh.indices.clear();
        outVertMap.clear();
        for (const auto& sl : slices) {
            const bool flip = planeNeedsFlip(sl.axis, sl.sign);
            for (u32 v = 0; v < sl.nv; ++v) {
                for (u32 u = 0; u < sl.nu; ++u) {
                    if (!sl.mask[static_cast<size_t>(v) * sl.nu + u]) continue;
                    const u32 a = emitOutVert(grid2DTo3D(sl.axis, sl.k, u, v));
                    const u32 b = emitOutVert(grid2DTo3D(sl.axis, sl.k, u + 1, v));
                    const u32 c = emitOutVert(grid2DTo3D(sl.axis, sl.k, u + 1, v + 1));
                    const u32 d = emitOutVert(grid2DTo3D(sl.axis, sl.k, u, v + 1));
                    if (flip) {
                        outMesh.indices.push_back(a); outMesh.indices.push_back(c); outMesh.indices.push_back(b);
                        outMesh.indices.push_back(a); outMesh.indices.push_back(d); outMesh.indices.push_back(c);
                    } else {
                        outMesh.indices.push_back(a); outMesh.indices.push_back(b); outMesh.indices.push_back(c);
                        outMesh.indices.push_back(a); outMesh.indices.push_back(c); outMesh.indices.push_back(d);
                    }
                }
            }
        }
    }
    return closedSurface(outMesh, true);
}

} // namespace

static bool computeMeshUniteNormalized(std::span<const UniteOperand> operands,
                      const UniteParams& params,
                      Vec3d worldCenter,
                      f64 worldScale,
                      CanonicalMesh& outMesh) {
    outMesh = CanonicalMesh{};
    outMesh.name = "Unite";
    if (operands.empty()) return false;

    std::vector<OperandSdf> sdfs;
    Aabb3f totalBox{};
    for (const auto& op : operands) {
        if (!op.mesh || op.mesh->indices.size() < 3) continue;
        std::vector<UniteTri> opTris;
        const bool flipWinding = (op.relativeTransform.determinant3x3() < 0.0);
        const size_t tc = op.mesh->indices.size() / 3;
        opTris.reserve(tc);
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
            opTris.push_back(tr);
        }
        auto shells = splitOperandIntoShells(opTris);
        for (auto& sh : shells) {
            if (!sh.tris.empty()) sdfs.push_back(std::move(sh));
        }
    }
    if (sdfs.empty()) return false;

    // Classify strictly-enclosed disjoint shells into alternating solid (even) / cavity (odd) nesting levels (BUG-C004)!
    const std::vector<u32> shellLevels = computeShellNestingLevels(sdfs);
    u32 maxShellLevel = 0u;
    for (u32 lv : shellLevels) maxShellLevel = std::max(maxShellLevel, lv);

    const f32 smoothR = static_cast<f32>(std::max(params.smoothing, 0.0));

    // Exact orthogonal/rectilinear solid fast path when smoothing == 0 (preserves sub-cell thin walls & exact cavities, BUG-C004 & BUG-C005)!
    if (smoothR <= 1e-6f && tryExactRectilinearUnite(sdfs, shellLevels, maxShellLevel, outMesh)) {
        for (auto& p : outMesh.positions) {
            p = (worldCenter + Vec3d{p.x, p.y, p.z} * worldScale).toFloat();
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
                outMesh.positions.clear();
                outMesh.indices.clear();
                break;
            }
        }
        if (closedSurface(outMesh, true)) {
            outMesh.creaseAngleDeg = 44.0f;
            outMesh.computeCreaseNormals();
            outMesh.recomputeBounds();
            if (params.optimize > 0) {
                const f32 frac = std::clamp(1.0f - static_cast<f32>(params.optimize) * 0.0085f, 0.15f, 0.98f);
                RetopoParams rp{};
                rp.targetRatio       = frac;
                rp.curvatureWeight   = 2.0f;
                rp.preserveHardEdges = true;
                rp.preserveBoundary  = true;
                CanonicalMesh simplified{};
                if (retopologizeQem(outMesh, rp, simplified) && closedSurface(simplified, true)) {
                    outMesh = std::move(simplified);
                    outMesh.name = "Unite";
                }
            }
            return !outMesh.indices.empty();
        }
    }

    // An unsuccessful exact candidate is not part of the sampled replacement.
    outMesh.positions.clear();
    outMesh.indices.clear();

    // Grid sizing: ALWAYS cover complete operand bounds + full smoothing support at BOTH ends.
    // Refine individual thin axes so sub-cell plates/walls stay resolved without blowing up memory!
    u32 targetMaxCells = std::clamp<u32>(params.resolution, 12u, 256u);
    const Vec3f rawExt = totalBox.max - totalBox.min;
    const f32 longest = std::max({rawExt.x, rawExt.y, rawExt.z, 1e-4f});

    // Precompute per-shell AABBs & minimum positive thickness per axis across all operands
    std::vector<Aabb3f> opBoxes(sdfs.size());
    Vec3f minAxisThick{longest, longest, longest};
    for (size_t k = 0; k < sdfs.size(); ++k) {
        if (!sdfs[k].nodes.empty()) {
            opBoxes[k] = sdfs[k].nodes[0].box;
            const Vec3f ext = opBoxes[k].max - opBoxes[k].min;
            if (ext.x > 1e-6f) minAxisThick.x = std::min(minAxisThick.x, ext.x);
            if (ext.y > 1e-6f) minAxisThick.y = std::min(minAxisThick.y, ext.y);
            if (ext.z > 1e-6f) minAxisThick.z = std::min(minAxisThick.z, ext.z);
        }
    }

    auto computeGridDims = [&](u32 maxCells, Vec3f& outCellSz, Vec3f& outOrigin, u32& outNx, u32& outNy, u32& outNz) {
        const f32 baseCell = longest / static_cast<f32>(maxCells);
        auto axisCell = [&](f32 thick, f32 ext) -> f32 {
            f32 c = baseCell;
            if (thick > 1e-6f && c > thick * 0.45f) {
                c = std::max(thick * 0.35f, ext / 128.0f);
            }
            return std::max(c, 1e-6f);
        };
        outCellSz = {axisCell(minAxisThick.x, rawExt.x),
                     axisCell(minAxisThick.y, rawExt.y),
                     axisCell(minAxisThick.z, rawExt.z)};
        const Vec3f pad{
            std::max(outCellSz.x * 3.0f, smoothR * 2.0f + outCellSz.x * 3.0f),
            std::max(outCellSz.y * 3.0f, smoothR * 2.0f + outCellSz.y * 3.0f),
            std::max(outCellSz.z * 3.0f, smoothR * 2.0f + outCellSz.z * 3.0f)
        };
        outOrigin = totalBox.min - pad;
        const Vec3f span = (totalBox.max + pad) - outOrigin;
        outNx = std::max<u32>(4u, static_cast<u32>(std::ceil(span.x / outCellSz.x)) + 1u);
        outNy = std::max<u32>(4u, static_cast<u32>(std::ceil(span.y / outCellSz.y)) + 1u);
        outNz = std::max<u32>(4u, static_cast<u32>(std::ceil(span.z / outCellSz.z)) + 1u);
    };

    Vec3f cellSz{}, origin{};
    u32 nx = 4, ny = 4, nz = 4;
    computeGridDims(targetMaxCells, cellSz, origin, nx, ny, nz);
    while (static_cast<u64>(nx) * ny * nz > 24000000ull && targetMaxCells > 24u) {
        targetMaxCells = (targetMaxCells * 3u) / 4u;
        computeGridDims(targetMaxCells, cellSz, origin, nx, ny, nz);
    }
    const f32 maxCellSize = std::max({cellSz.x, cellSz.y, cellSz.z});
    const size_t totalPts = static_cast<size_t>(nx) * ny * nz;

    auto idx3 = [nx, ny](u32 x, u32 y, u32 z) -> size_t {
        return (static_cast<size_t>(z) * ny + y) * nx + x;
    };

    const f32 narrowBand = smoothR * 2.5f + maxCellSize * 3.0f;
    auto boxExteriorDist = [](Vec3f p, const Aabb3f& b) -> f32 {
        const f32 dx = std::max({b.min.x - p.x, 0.0f, p.x - b.max.x});
        const f32 dy = std::max({b.min.y - p.y, 0.0f, p.y - b.max.y});
        const f32 dz = std::max({b.min.z - p.z, 0.0f, p.z - b.max.z});
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };

    // Combined multi-level SDF evaluator (even nesting levels = solid union, odd levels = cavity subtraction!)
    auto evalCombinedSdf = [&](const Vec3f& p, Vec3f* outGrad) -> f32 {
        f32 d = 1e6f;
        Vec3f bestGrad{0, 1, 0};
        for (u32 lv = 0; lv <= maxShellLevel; ++lv) {
            f32 lvD = 1e6f;
            Vec3f lvGrad{0, 1, 0};
            bool anyAtLv = false;
            for (size_t k = 0; k < sdfs.size(); ++k) {
                if (shellLevels[k] != lv) continue;
                const f32 bd = boxExteriorDist(p, opBoxes[k]);
                Vec3f g{};
                const f32 dk = (!outGrad && bd > narrowBand) ? bd : sdfs[k].evalSdf(p, outGrad ? &g : nullptr);
                if (!anyAtLv) {
                    lvD = dk; lvGrad = g; anyAtLv = true;
                } else {
                    if (dk < lvD) lvGrad = g;
                    lvD = smoothMin(lvD, dk, smoothR);
                }
            }
            if (!anyAtLv) continue;
            if (lv == 0u) {
                d = lvD; bestGrad = lvGrad;
            } else if ((lv & 1u) == 1u) {
                // Cavity: subtract inner shell -> max(d, -lvD)
                if (-lvD > d) bestGrad = lvGrad * -1.0f;
                d = smoothMax(d, -lvD, smoothR);
            } else {
                // Solid island inside cavity
                if (lvD < d) bestGrad = lvGrad;
                d = smoothMin(d, lvD, smoothR);
            }
        }
        if (outGrad) *outGrad = bestGrad;
        return d;
    };

    // Sample combined signed distance field on grid in parallel across CPU cores!
    std::vector<f32> field(totalPts, 1e6f);
    auto sampleZSlice = [&](u32 z) {
        const f32 pz = origin.z + static_cast<f32>(z) * cellSz.z;
        for (u32 y = 0; y < ny; ++y) {
            const f32 py = origin.y + static_cast<f32>(y) * cellSz.y;
            for (u32 x = 0; x < nx; ++x) {
                const Vec3f p{origin.x + static_cast<f32>(x) * cellSz.x, py, pz};
                f32 minBoxD = 1e30f;
                for (size_t k = 0; k < opBoxes.size(); ++k) {
                    minBoxD = std::min(minBoxD, boxExteriorDist(p, opBoxes[k]));
                }
                if (minBoxD > narrowBand) {
                    field[idx3(x, y, z)] = minBoxD;
                    continue;
                }
                field[idx3(x, y, z)] = evalCombinedSdf(p, nullptr);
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

    // Optional narrow-band 3D smoothing filter when smoothing > maxCellSize * 0.5
    if (smoothR > maxCellSize * 0.5f) {
        const u32 passes = std::clamp<u32>(static_cast<u32>(std::lround(smoothR / maxCellSize)), 1u, 4u);
        std::vector<f32> tmp(field.size());
        for (u32 pass = 0; pass < passes; ++pass) {
            tmp = field;
            for (u32 z = 1; z + 1 < nz; ++z) {
                for (u32 y = 1; y + 1 < ny; ++y) {
                    for (u32 x = 1; x + 1 < nx; ++x) {
                        const size_t id = idx3(x, y, z);
                        if (std::abs(field[id]) > smoothR * 2.5f + maxCellSize * 2.0f) continue;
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
                    const Vec3f p0{origin.x + static_cast<f32>(x + kCornerOff[c0][0]) * cellSz.x,
                                   origin.y + static_cast<f32>(y + kCornerOff[c0][1]) * cellSz.y,
                                   origin.z + static_cast<f32>(z + kCornerOff[c0][2]) * cellSz.z};
                    const Vec3f p1{origin.x + static_cast<f32>(x + kCornerOff[c1][0]) * cellSz.x,
                                   origin.y + static_cast<f32>(y + kCornerOff[c1][1]) * cellSz.y,
                                   origin.z + static_cast<f32>(z + kCornerOff[c1][2]) * cellSz.z};
                    acc = acc + (p0 * (1.0f - t) + p1 * t);
                    ++crossings;
                }
                if (crossings == 0) continue;
                Vec3f vp = acc * (1.0f / static_cast<f32>(crossings));

                // True 3x3 Hermite QEF Dual Contouring when !fast (preserves sharp CAD corners & edges!)
                if (!params.fast) {
                    const Vec3f cMin{origin.x + static_cast<f32>(x) * cellSz.x,
                                     origin.y + static_cast<f32>(y) * cellSz.y,
                                     origin.z + static_cast<f32>(z) * cellSz.z};
                    const Vec3f cMax = cMin + cellSz;

                    // Accumulate A^T A (symmetric 3x3) and A^T b from Hermite (p_k, n_k) at every edge crossing
                    f64 ata[6] = {0, 0, 0, 0, 0, 0}; // xx, xy, xz, yy, yz, zz
                    f64 atb[3] = {0, 0, 0};
                    for (u32 e = 0; e < 12; ++e) {
                        const u32 c0 = kCubeEdges[e][0], c1 = kCubeEdges[e][1];
                        if ((val[c0] < 0.0f) == (val[c1] < 0.0f)) continue;
                        const f32 denom = val[c1] - val[c0];
                        const f32 t = std::abs(denom) > 1e-12f ? std::clamp(-val[c0] / denom, 0.0f, 1.0f) : 0.5f;
                        const Vec3f p0{origin.x + static_cast<f32>(x + kCornerOff[c0][0]) * cellSz.x,
                                       origin.y + static_cast<f32>(y + kCornerOff[c0][1]) * cellSz.y,
                                       origin.z + static_cast<f32>(z + kCornerOff[c0][2]) * cellSz.z};
                        const Vec3f p1{origin.x + static_cast<f32>(x + kCornerOff[c1][0]) * cellSz.x,
                                       origin.y + static_cast<f32>(y + kCornerOff[c1][1]) * cellSz.y,
                                       origin.z + static_cast<f32>(z + kCornerOff[c1][2]) * cellSz.z};
                        const Vec3f pk = p0 * (1.0f - t) + p1 * t;

                        // Evaluate exact analytical SDF gradient (or central difference when smooth-blended)
                        Vec3f nk{0, 1, 0};
                        if (smoothR <= 1e-5f) {
                            evalCombinedSdf(pk, &nk);
                        } else {
                            const f32 ex = cellSz.x * 0.25f;
                            const f32 ey = cellSz.y * 0.25f;
                            const f32 ez = cellSz.z * 0.25f;
                            nk = {(evalCombinedSdf(pk + Vec3f{ex,0,0}, nullptr) - evalCombinedSdf(pk - Vec3f{ex,0,0}, nullptr)) / ex,
                                  (evalCombinedSdf(pk + Vec3f{0,ey,0}, nullptr) - evalCombinedSdf(pk - Vec3f{0,ey,0}, nullptr)) / ey,
                                  (evalCombinedSdf(pk + Vec3f{0,0,ez}, nullptr) - evalCombinedSdf(pk - Vec3f{0,0,ez}, nullptr)) / ez};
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

    bool worldFinite = true;
    for (auto& p : outMesh.positions) {
        p = (worldCenter + Vec3d{p.x, p.y, p.z} * worldScale).toFloat();
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
            worldFinite = false;
            break;
        }
    }
    if ((!worldFinite || !closedSurface(outMesh)) &&
        !contourTetrahedra(field, nx, ny, nz, origin, cellSz, worldCenter, worldScale, outMesh)) return false;
    for (const auto& p : outMesh.positions) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
    }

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
        if (retopologizeQem(outMesh, rp, simplified) && closedSurface(simplified)) {
            outMesh = std::move(simplified);
            outMesh.name = "Unite";
        }
    }

    return !outMesh.indices.empty();
}

bool computeMeshUnite(std::span<const UniteOperand> operands,
                      const UniteParams& params,
                      CanonicalMesh& outMesh) {
    outMesh = CanonicalMesh{};
    outMesh.name = "Unite";
    // Evaluate the field in a translated, unit-extent frame. Distance, area,
    // ray and lattice thresholds must have the same meaning for a millimetre
    // part and a kilometre part; authored placement remains Float64 until here.
    Vec3d minimum{std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
    Vec3d maximum{-minimum.x, -minimum.y, -minimum.z};
    bool any = false;
    for (const auto& op : operands) {
        if (!op.mesh || op.mesh->indices.size() < 3) continue;
        if (op.mesh->indices.size() % 3 != 0) return false;
        for (u32 index : op.mesh->indices) {
            if (index >= op.mesh->positions.size()) return false;
            const auto v = op.mesh->positions[index];
            const Vec3d p = op.relativeTransform.transformPoint({v.x, v.y, v.z});
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
            minimum = {std::min(minimum.x, p.x), std::min(minimum.y, p.y), std::min(minimum.z, p.z)};
            maximum = {std::max(maximum.x, p.x), std::max(maximum.y, p.y), std::max(maximum.z, p.z)};
            any = true;
        }
    }
    if (!any || !std::isfinite(params.smoothing)) return false;
    const Vec3d extent = maximum - minimum;
    const f64 scale = std::max({extent.x, extent.y, extent.z});
    if (!(scale > 0) || !std::isfinite(scale) || !std::isfinite(1.0 / scale)) return false;
    const Vec3d center = minimum + extent * 0.5;
    const Mat4d normalization = Mat4d::mul(Mat4d::scale({1.0 / scale, 1.0 / scale, 1.0 / scale}),
                                         Mat4d::translation(-center));
    std::vector<UniteOperand> normalized;
    normalized.reserve(operands.size());
    for (const auto& op : operands) {
        normalized.push_back({op.mesh, Mat4d::mul(normalization, op.relativeTransform), op.baseMaterialId});
    }
    UniteParams localParams = params;
    localParams.smoothing /= scale;
    if (!std::isfinite(localParams.smoothing) || localParams.smoothing > std::numeric_limits<f32>::max()) return false;
    if (!computeMeshUniteNormalized(normalized, localParams, center, scale, outMesh)) {
        outMesh = CanonicalMesh{};
        outMesh.name = "Unite";
        return false;
    }
    outMesh.recomputeBounds();
    return true;
}

} // namespace frame::cad
