#include "geometry/mesh_boolean.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace frame::cad {

namespace {

// Test area against arithmetic roundoff, not a length expressed in world units.
// A fixed area cutoff drops valid seams when the same model is scaled down.
bool hasTriangleArea(Vec3d a, Vec3d b, Vec3d c) {
    const Vec3d u = b - a, v = c - a;
    const Vec3d n = cross(u, v);
    const f64 productScale = length(u) * length(v);
    const f64 roundoff = 32.0 * std::numeric_limits<f64>::epsilon() * productScale;
    return length(n) > roundoff;
}

bool finitePublicationPosition(Vec3d p) {
    constexpr f64 limit = static_cast<f64>(std::numeric_limits<f32>::max());
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
        std::abs(p.x) <= limit && std::abs(p.y) <= limit && std::abs(p.z) <= limit;
}

struct BoolTri {
    Vec3d v[3]{};
    Vec2f uv[3]{};
    u16   matSlot = 0; // 1-based slot into combined materialPalette (0 = default)
    u8    srcOperand = 0; // 0 = operand A, 1 = operand B
    u8    edgeFlags  = 0; // preserved per-triangle 3-bit cage/seam mask
    Vec3d normal{};
    Vec3d bmin{};
    Vec3d bmax{};

    void recomputeMeta() {
        normal = normalize(cross(v[1] - v[0], v[2] - v[0]));
        bmin = {std::min({v[0].x, v[1].x, v[2].x}), std::min({v[0].y, v[1].y, v[2].y}), std::min({v[0].z, v[1].z, v[2].z})};
        bmax = {std::max({v[0].x, v[1].x, v[2].x}), std::max({v[0].y, v[1].y, v[2].y}), std::max({v[0].z, v[1].z, v[2].z})};
    }
};

struct AabbD {
    Vec3d min{+1e30, +1e30, +1e30};
    Vec3d max{-1e30, -1e30, -1e30};

    void expand(Vec3d p) {
        min.x = std::min(min.x, p.x); min.y = std::min(min.y, p.y); min.z = std::min(min.z, p.z);
        max.x = std::max(max.x, p.x); max.y = std::max(max.y, p.y); max.z = std::max(max.z, p.z);
    }
    void expandBox(const AabbD& b) { expand(b.min); expand(b.max); }
    Vec3d center() const { return (min + max) * 0.5; }
    f64   radius() const { return length((max - min) * 0.5); }

    bool overlaps(const AabbD& o, f64 eps) const {
        return (min.x <= o.max.x + eps && max.x + eps >= o.min.x) &&
               (min.y <= o.max.y + eps && max.y + eps >= o.min.y) &&
               (min.z <= o.max.z + eps && max.z + eps >= o.min.z);
    }

    bool containsPoint(Vec3d p, f64 eps) const {
        return p.x >= min.x - eps && p.x <= max.x + eps &&
               p.y >= min.y - eps && p.y <= max.y + eps &&
               p.z >= min.z - eps && p.z <= max.z + eps;
    }
};

// Fast Winding Number & Overlap AABB BVH
struct TriBvh {
    struct Node {
        AabbD box{};
        Vec3d areaNormalSum{};
        Vec3d areaCentroid{};
        f64   radius = 0.0;
        u32   left   = kInvalidU32;
        u32   right  = kInvalidU32;
        u32   first  = 0;
        u32   count  = 0;
    };

    const std::vector<BoolTri>* tris = nullptr;
    std::vector<u32>            order;
    std::vector<Node>           nodes;

    void build(const std::vector<BoolTri>& t) {
        tris = &t;
        order.resize(t.size());
        for (u32 i = 0; i < t.size(); ++i) order[i] = i;
        nodes.clear();
        if (t.empty()) return;
        nodes.reserve(t.size() * 2);
        buildNode(0, static_cast<u32>(t.size()));
    }

    u32 buildNode(u32 start, u32 count) {
        const u32 nodeIdx = static_cast<u32>(nodes.size());
        nodes.emplace_back();

        AabbD box{};
        Vec3d anSum{0.0, 0.0, 0.0};
        Vec3d cAccum{0.0, 0.0, 0.0};
        f64   wAccum = 0.0;

        for (u32 i = 0; i < count; ++i) {
            const BoolTri& tr = (*tris)[order[start + i]];
            box.expand(tr.bmin);
            box.expand(tr.bmax);
            const Vec3d an = cross(tr.v[1] - tr.v[0], tr.v[2] - tr.v[0]) * 0.5;
            const f64 area = length(an);
            anSum  = anSum + an;
            cAccum = cAccum + ((tr.v[0] + tr.v[1] + tr.v[2]) * (area / 3.0));
            wAccum += area;
        }

        nodes[nodeIdx].box           = box;
        nodes[nodeIdx].areaNormalSum = anSum;
        nodes[nodeIdx].areaCentroid  = (wAccum > 0.0) ? (cAccum * (1.0 / wAccum)) : box.center();
        nodes[nodeIdx].radius        = box.radius();

        if (count <= 8) {
            nodes[nodeIdx].first = start;
            nodes[nodeIdx].count = count;
            return nodeIdx;
        }

        const Vec3d ext = box.max - box.min;
        int axis = 0;
        if (ext.y > ext.x && ext.y >= ext.z) axis = 1;
        else if (ext.z > ext.x && ext.z >= ext.y) axis = 2;

        const u32 mid = start + count / 2;
        std::nth_element(order.begin() + start, order.begin() + mid, order.begin() + start + count,
                         [&](u32 a, u32 b) {
                             const auto& ta = (*tris)[a];
                             const auto& tb = (*tris)[b];
                             const f64 ca = (axis == 0) ? (ta.bmin.x + ta.bmax.x) : (axis == 1 ? (ta.bmin.y + ta.bmax.y) : (ta.bmin.z + ta.bmax.z));
                             const f64 cb = (axis == 0) ? (tb.bmin.x + tb.bmax.x) : (axis == 1 ? (tb.bmin.y + tb.bmax.y) : (tb.bmin.z + tb.bmax.z));
                             return ca < cb;
                         });

        const u32 l = buildNode(start, mid - start);
        const u32 r = buildNode(mid, start + count - mid);
        nodes[nodeIdx].left  = l;
        nodes[nodeIdx].right = r;
        return nodeIdx;
    }

    static f64 triSolidAngle(Vec3d p, Vec3d a, Vec3d b, Vec3d c) {
        const Vec3d da = a - p;
        const Vec3d db = b - p;
        const Vec3d dc = c - p;
        const f64 la = length(da);
        const f64 lb = length(db);
        const f64 lc = length(dc);
        if (la == 0.0 || lb == 0.0 || lc == 0.0) return 0.0;
        const f64 num = dot(da, cross(db, dc));
        const f64 den = la * lb * lc + dot(da, db) * lc + dot(db, dc) * la + dot(dc, da) * lb;
        return 2.0 * std::atan2(num, den);
    }

    f64 windingNumber(Vec3d p) const {
        if (nodes.empty()) return 0.0;
        f64 sumOmega = 0.0;
        u32 stack[64];
        u32 sp = 0;
        stack[sp++] = 0;
        while (sp > 0) {
            const Node& nd = nodes[stack[--sp]];
            if (nd.count > 0) {
                for (u32 i = 0; i < nd.count; ++i) {
                    const BoolTri& tr = (*tris)[order[nd.first + i]];
                    sumOmega += triSolidAngle(p, tr.v[0], tr.v[1], tr.v[2]);
                }
            } else {
                const Vec3d toC = nd.areaCentroid - p;
                const f64 dist  = length(toC);
                // Far-field monopole dipole approximation (Jacobson et al. SIGGRAPH 2018)
                if (dist > 3.5 * nd.radius && dist > 0.0) {
                    sumOmega += dot(nd.areaNormalSum, toC) / (dist * dist * dist);
                } else {
                    if (nd.right != kInvalidU32 && sp < 63) stack[sp++] = nd.right;
                    if (nd.left  != kInvalidU32 && sp < 63) stack[sp++] = nd.left;
                }
            }
        }
        return sumOmega / (4.0 * kPiD);
    }

    void queryOverlap(const AabbD& qbox, f64 eps, std::vector<u32>& outTriIndices) const {
        if (nodes.empty()) return;
        u32 stack[64];
        u32 sp = 0;
        stack[sp++] = 0;
        while (sp > 0) {
            const Node& nd = nodes[stack[--sp]];
            if (!nd.box.overlaps(qbox, eps)) continue;
            if (nd.count > 0) {
                for (u32 i = 0; i < nd.count; ++i) {
                    const u32 ti = order[nd.first + i];
                    const BoolTri& tr = (*tris)[ti];
                    AabbD tb{tr.bmin, tr.bmax};
                    if (tb.overlaps(qbox, eps)) outTriIndices.push_back(ti);
                }
            } else {
                if (nd.right != kInvalidU32 && sp < 63) stack[sp++] = nd.right;
                if (nd.left  != kInvalidU32 && sp < 63) stack[sp++] = nd.left;
            }
        }
    }

    // Detects if point `p` with normal `n` lies strictly on a coplanar face of this mesh
    // Returns: 0 = not coplanar, +1 = coplanar same normal, -1 = coplanar opposite normal
    int detectCoplanar(Vec3d p, Vec3d n, f64 eps) const {
        if (nodes.empty()) return 0;
        AabbD q{p - Vec3d{eps, eps, eps}, p + Vec3d{eps, eps, eps}};
        u32 stack[64];
        u32 sp = 0;
        stack[sp++] = 0;
        while (sp > 0) {
            const Node& nd = nodes[stack[--sp]];
            if (!nd.box.overlaps(q, eps)) continue;
            if (nd.count > 0) {
                for (u32 i = 0; i < nd.count; ++i) {
                    const BoolTri& tr = (*tris)[order[nd.first + i]];
                    const f64 ndot = dot(n, tr.normal);
                    if (std::abs(ndot) < 1.0 - 1e-10) continue;
                    const f64 planeDist = std::abs(dot(p - tr.v[0], tr.normal));
                    if (planeDist > eps * 4.0) continue;

                    // Point-in-triangle barycentric check in 3D
                    const Vec3d e0 = tr.v[1] - tr.v[0];
                    const Vec3d e1 = tr.v[2] - tr.v[0];
                    const Vec3d vp = p - tr.v[0];
                    const f64 d00 = dot(e0, e0);
                    const f64 d01 = dot(e0, e1);
                    const f64 d11 = dot(e1, e1);
                    const f64 d20 = dot(vp, e0);
                    const f64 d21 = dot(vp, e1);
                    const f64 denom = d00 * d11 - d01 * d01;
                    if (denom <= 0.0) continue;
                    const f64 invD = 1.0 / denom;
                    const f64 u = (d11 * d20 - d01 * d21) * invD;
                    const f64 v = (d00 * d21 - d01 * d20) * invD;
                    const f64 baryEps = eps / std::sqrt(std::max(d00, d11));
                    if (u >= -baryEps && v >= -baryEps && (u + v) <= 1.0 + baryEps) {
                        return ndot > 0.0 ? +1 : -1;
                    }
                }
            } else {
                if (nd.right != kInvalidU32 && sp < 63) stack[sp++] = nd.right;
                if (nd.left  != kInvalidU32 && sp < 63) stack[sp++] = nd.left;
            }
        }
        return 0;
    }
};

struct TriPlaneBasis {
    Vec3d origin;
    Vec3d uAxis;
    Vec3d vAxis;
    Vec3d normal;

    static TriPlaneBasis fromTri(const BoolTri& t) {
        TriPlaneBasis b{};
        b.origin = t.v[0];
        b.normal = t.normal;
        Vec3d e0 = t.v[1] - t.v[0];
        const f64 len0 = length(e0);
        b.uAxis = (len0 > 0.0) ? (e0 * (1.0 / len0)) : Vec3d{1.0, 0.0, 0.0};
        b.vAxis = normalize(cross(b.normal, b.uAxis));
        return b;
    }

    Vec2d proj(Vec3d p) const {
        const Vec3d rel = p - origin;
        return {dot(rel, uAxis), dot(rel, vAxis)};
    }
};

struct PolyVert2D {
    Vec2d p2{};
    Vec3d pos3{};
    Vec2f uv{};
};

f64 orient2D(Vec2d a, Vec2d b, Vec2d c) {
    const Vec2d u = b - a, v = c - a;
    return u.x * v.y - u.y * v.x;
}

f64 orientRoundoff2D(Vec2d a, Vec2d b, Vec2d c) {
    const Vec2d u = b - a, v = c - a;
    return 32.0 * std::numeric_limits<f64>::epsilon() *
        (std::abs(u.x * v.y) + std::abs(u.y * v.x));
}

// Small, face-local constrained triangulation. Extending every intersection
// segment to an infinite line produces artificial sliver fans where adjacent
// opponent facets are almost coplanar. Insert the actual endpoints, then
// retriangulate the crossed triangle corridor on either side of each segment.
// The constraints are split at intersections before insertion, so a corridor
// never removes a previously accepted constraint.
struct FaceTriangulation {
    struct Triangle { u32 v[3]; };
    std::vector<PolyVert2D> vertices;
    std::vector<Triangle> triangles{{{0, 1, 2}}};
    std::unordered_set<u64> constraints;
    f64 eps = 0.0;

    static u64 edgeKey(u32 a, u32 b) {
        return (static_cast<u64>(std::min(a, b)) << 32) | std::max(a, b);
    }

    bool insertPoint(u32 id) {
        const Vec2d p = vertices[id].p2;
        auto edgeSplitPositive = [&](u64 splitKey, bool allowZero) -> bool {
            bool foundAny = false;
            for (const Triangle& tr : triangles) {
                for (int e = 0; e < 3; ++e) {
                    if (edgeKey(tr.v[e], tr.v[(e + 1) % 3]) != splitKey) continue;
                    foundAny = true;
                    const Vec2d a = vertices[tr.v[e]].p2;
                    const Vec2d b = vertices[tr.v[(e + 1) % 3]].p2;
                    const Vec2d c = vertices[tr.v[(e + 2) % 3]].p2;
                    const f64 o1 = orient2D(a, p, c);
                    const f64 o2 = orient2D(p, b, c);
                    if (allowZero) {
                        if (o1 < 0.0 || o2 < 0.0) return false;
                    } else {
                        if (o1 <= 0.0 || o2 <= 0.0) return false;
                    }
                    break;
                }
            }
            return foundAny;
        };

        // Pass 1: exact strict interior or non-inverting edge split (zero folded triangles!)
        size_t bestTri = triangles.size();
        int bestOnEdge = -1;
        f64 bestMinDist = -std::numeric_limits<f64>::infinity();
        for (size_t t = 0; t < triangles.size(); ++t) {
            const Triangle old = triangles[t];
            const Vec2d p0 = vertices[old.v[0]].p2, p1 = vertices[old.v[1]].p2, p2 = vertices[old.v[2]].p2;
            const f64 o[3] = {orient2D(p0, p1, p), orient2D(p1, p2, p), orient2D(p2, p0, p)};
            if (o[0] < 0.0 || o[1] < 0.0 || o[2] < 0.0) continue;
            f64 minDist = std::numeric_limits<f64>::infinity();
            int onEdge = -1;
            f64 bestEdgeAbs = std::numeric_limits<f64>::infinity();
            for (int e = 0; e < 3; ++e) {
                const Vec2d a = vertices[old.v[e]].p2, b = vertices[old.v[(e + 1) % 3]].p2;
                const f64 len = length(b - a);
                if (len <= 0.0) { minDist = -1.0; break; }
                const f64 dist = o[e] / len;
                if (dist < minDist) minDist = dist;
                if (dist <= eps && dist < bestEdgeAbs) {
                    const u64 ek = edgeKey(old.v[e], old.v[(e + 1) % 3]);
                    if (edgeSplitPositive(ek, o[e] == 0.0)) {
                        bestEdgeAbs = dist;
                        onEdge = e;
                    }
                }
            }
            if (minDist < 0.0) continue;
            if (onEdge < 0 && (o[0] == 0.0 || o[1] == 0.0 || o[2] == 0.0)) continue;
            if (minDist > bestMinDist) {
                bestMinDist = minDist;
                bestTri = t;
                bestOnEdge = onEdge;
            }
        }
        // Pass 2: tolerance fallback for host boundary points with tiny negative roundoff
        if (bestTri == triangles.size()) {
            for (size_t t = 0; t < triangles.size(); ++t) {
                const Triangle old = triangles[t];
                bool inside = true;
                int onEdge = -1;
                f64 minDist = std::numeric_limits<f64>::infinity();
                f64 bestEdgeAbs = std::numeric_limits<f64>::infinity();
                for (int e = 0; e < 3; ++e) {
                    const Vec2d a = vertices[old.v[e]].p2, b = vertices[old.v[(e + 1) % 3]].p2;
                    const f64 len = length(b - a);
                    if (len <= 0.0) { inside = false; break; }
                    const f64 dist = orient2D(a, b, p) / len;
                    if (dist < -eps) { inside = false; break; }
                    if (dist < minDist) minDist = dist;
                    if (std::abs(dist) <= eps && std::abs(dist) < bestEdgeAbs) {
                        const u64 ek = edgeKey(old.v[e], old.v[(e + 1) % 3]);
                        if (edgeSplitPositive(ek, true)) {
                            bestEdgeAbs = std::abs(dist);
                            onEdge = e;
                        }
                    }
                }
                if (!inside) continue;
                if (minDist > bestMinDist) {
                    bestMinDist = minDist;
                    bestTri = t;
                    bestOnEdge = onEdge;
                }
            }
        }
        if (bestTri == triangles.size()) return false;
        const Triangle old = triangles[bestTri];
        if (bestOnEdge < 0) {
            triangles[bestTri] = {{old.v[0], old.v[1], id}};
            triangles.push_back({{old.v[1], old.v[2], id}});
            triangles.push_back({{old.v[2], old.v[0], id}});
        } else {
            const u64 split = edgeKey(old.v[bestOnEdge], old.v[(bestOnEdge + 1) % 3]);
            const size_t count = triangles.size();
            for (size_t j = 0; j < count; ++j) {
                const Triangle tr = triangles[j];
                for (int e = 0; e < 3; ++e) {
                    if (edgeKey(tr.v[e], tr.v[(e + 1) % 3]) != split) continue;
                    const u32 a = tr.v[e], b = tr.v[(e + 1) % 3], c = tr.v[(e + 2) % 3];
                    triangles[j] = {{a, id, c}};
                    triangles.push_back({{id, b, c}});
                    break;
                }
            }
        }
        return true;
    }

    bool triangulateLoop(std::vector<u32> loop, std::vector<Triangle>& out) const {
        if (loop.size() < 3) return true;
        f64 area = 0.0;
        for (size_t i = 1; i + 1 < loop.size(); ++i)
            area += orient2D(vertices[loop[0]].p2, vertices[loop[i]].p2, vertices[loop[i + 1]].p2);
        if (area < 0.0) std::reverse(loop.begin(), loop.end());
        while (loop.size() > 3) {
            size_t best = loop.size();
            f64 bestQuality = -1.0;
            for (size_t i = 0; i < loop.size(); ++i) {
                const size_t before = (i + loop.size() - 1) % loop.size(), after = (i + 1) % loop.size();
                const Vec2d a = vertices[loop[before]].p2, b = vertices[loop[i]].p2, c = vertices[loop[after]].p2;
                const f64 ar = orient2D(a, b, c);
                if (ar <= orientRoundoff2D(a, b, c)) continue;
                bool blocked = false;
                for (size_t k = 0; k < loop.size(); ++k) {
                    if (k == before || k == i || k == after) continue;
                    const Vec2d p = vertices[loop[k]].p2;
                    if (orient2D(a, b, p) >= -orientRoundoff2D(a, b, p) &&
                        orient2D(b, c, p) >= -orientRoundoff2D(b, c, p) &&
                        orient2D(c, a, p) >= -orientRoundoff2D(c, a, p)) { blocked = true; break; }
                }
                if (blocked) continue;
                f64 quality = ar / (dot(b - a, b - a) + dot(c - b, c - b) + dot(a - c, a - c));
                if (loop.size() == 4) {
                    const size_t other = (after + 1) % 4;
                    const Vec2d d = vertices[loop[other]].p2;
                    const f64 remAr = orient2D(a, c, d);
                    if (remAr <= orientRoundoff2D(a, c, d)) continue;
                    const f64 remQ = remAr / (dot(c - a, c - a) + dot(d - c, d - c) + dot(a - d, a - d));
                    quality = std::min(quality, remQ);
                }
                if (best == loop.size() || quality > bestQuality + 1e-12 * std::abs(bestQuality)) {
                    bestQuality = quality;
                    best = i;
                }
            }
            if (best == loop.size()) return false;
            out.push_back({{loop[(best + loop.size() - 1) % loop.size()], loop[best], loop[(best + 1) % loop.size()]}});
            loop.erase(loop.begin() + best);
        }
        if (orient2D(vertices[loop[0]].p2, vertices[loop[1]].p2, vertices[loop[2]].p2) <= 0.0) return false;
        out.push_back({{loop[0], loop[1], loop[2]}});
        return true;
    }

    bool insertConstraint(u32 a, u32 b, u32 depth = 0u) {
        if (a == b || depth > 64u) return a == b;
        const u64 requested = edgeKey(a, b);
        for (const Triangle& tr : triangles)
            for (int e = 0; e < 3; ++e)
                if (edgeKey(tr.v[e], tr.v[(e + 1) % 3]) == requested) {
                    constraints.insert(requested);
                    return true;
                }
        const Vec2d pa = vertices[a].p2, pb = vertices[b].p2;
        const Vec2d ab = pb - pa;
        const f64 abLenSq = dot(ab, ab);
        if (abLenSq <= 0.0) return true;
        // If an intermediate vertex sits collinearly on open segment (a, b),
        // split the constraint at the closest such vertex so corridor tracing
        // never passes through a triangulation vertex.
        u32 splitMid = kInvalidU32;
        f64 bestMidT = 2.0;
        for (u32 w = 0; w < vertices.size(); ++w) {
            if (w == a || w == b) continue;
            const Vec2d pw = vertices[w].p2;
            const f64 t = dot(pw - pa, ab) / abLenSq;
            if (t <= 0.0 || t >= 1.0) continue;
            const f64 o = std::abs(orient2D(pa, pb, pw));
            const f64 tol = orientRoundoff2D(pa, pb, pw);
            if (o <= tol && t < bestMidT) {
                bestMidT = t;
                splitMid = w;
            }
        }
        if (splitMid != kInvalidU32) {
            return insertConstraint(a, splitMid, depth + 1u) && insertConstraint(splitMid, b, depth + 1u);
        }
        // Identify the crossed corridor topologically: every triangle sharing
        // an edge (u, v) properly crossed by open segment (a, b).
        std::vector<bool> crossed(triangles.size(), false);
        auto edgeCrossed = [&](u32 u, u32 v) -> bool {
            if (u == a || u == b || v == a || v == b) return false;
            const Vec2d pu = vertices[u].p2, pv = vertices[v].p2;
            const f64 sU = orient2D(pa, pb, pu), sV = orient2D(pa, pb, pv);
            if (!((sU > 0.0 && sV < 0.0) || (sU < 0.0 && sV > 0.0))) return false;
            const f64 sA = orient2D(pu, pv, pa), sB = orient2D(pu, pv, pb);
            return (sA > 0.0 && sB < 0.0) || (sA < 0.0 && sB > 0.0);
        };
        struct Edge { u32 a = 0, b = 0, count = 0; };
        std::unordered_map<u64, Edge> boundary;
        bool anyCrossed = false;
        for (size_t t = 0; t < triangles.size(); ++t) {
            const Triangle& tr = triangles[t];
            bool hit = false;
            for (int e = 0; e < 3; ++e) {
                if (edgeCrossed(tr.v[e], tr.v[(e + 1) % 3])) { hit = true; break; }
            }
            if (!hit) continue;
            crossed[t] = true;
            anyCrossed = true;
            for (int e = 0; e < 3; ++e) {
                const u32 x = tr.v[e], y = tr.v[(e + 1) % 3];
                auto& edge = boundary[edgeKey(x, y)];
                edge.a = x; edge.b = y; ++edge.count;
            }
        }
        if (!anyCrossed) return false;
        std::unordered_map<u32, u32> next;
        for (const auto& [key, edge] : boundary) {
            if (edge.count == 1 && !next.emplace(edge.a, edge.b).second) return false;
        }
        auto trace = [&](u32 from, u32 to, std::vector<u32>& loop) {
            loop.push_back(from);
            for (size_t i = 0; i < next.size(); ++i) {
                const auto at = next.find(loop.back());
                if (at == next.end()) return false;
                loop.push_back(at->second);
                if (at->second == to) return true;
            }
            return false;
        };
        std::vector<u32> left, right;
        if (!trace(a, b, left) || !trace(b, a, right)) return false;
        // Collect any triangulation vertex strictly enclosed by the crossed
        // corridor (all its incident edges are internal to `crossed`) and any
        // previously inserted constraint whose edge was enclosed inside `crossed`.
        std::unordered_set<u32> lostVerts;
        std::vector<std::pair<u32, u32>> lostConstraints;
        for (size_t t = 0; t < triangles.size(); ++t) {
            if (!crossed[t]) continue;
            for (int e = 0; e < 3; ++e) {
                const u32 v = triangles[t].v[e];
                if (v != a && v != b && !next.contains(v)) lostVerts.insert(v);
            }
        }
        if (!lostVerts.empty()) {
            for (const auto& [key, edge] : boundary) {
                if (edge.count == 2 && constraints.contains(key) &&
                    (lostVerts.contains(edge.a) || lostVerts.contains(edge.b))) {
                    lostConstraints.emplace_back(edge.a, edge.b);
                }
            }
        }
        std::vector<Triangle> result;
        result.reserve(triangles.size());
        for (size_t t = 0; t < triangles.size(); ++t) if (!crossed[t]) result.push_back(triangles[t]);
        if (!triangulateLoop(std::move(left), result) || !triangulateLoop(std::move(right), result)) return false;
        triangles = std::move(result);
        constraints.insert(requested);
        std::vector<u32> lostVertsList(lostVerts.begin(), lostVerts.end());
        std::sort(lostVertsList.begin(), lostVertsList.end());
        std::sort(lostConstraints.begin(), lostConstraints.end());
        for (u32 v : lostVertsList) {
            if (!insertPoint(v)) return false;
        }
        for (const auto& [ca, cb] : lostConstraints) {
            if (!insertConstraint(ca, cb, depth + 1u)) return false;
        }
        return true;
    }
};

// Computes 2D segment(s) where opponent triangle `opp` cuts triangle `host` (projected into host's 2D plane)
void collectCutSegmentsOnHost(const BoolTri& host,
                              const TriPlaneBasis& basis,
                              const BoolTri& opp,
                              f64 eps,
                              std::vector<std::pair<Vec2d, Vec2d>>& outSegs) {
    const f64 d0 = dot(opp.v[0] - host.v[0], host.normal);
    const f64 d1 = dot(opp.v[1] - host.v[0], host.normal);
    const f64 d2 = dot(opp.v[2] - host.v[0], host.normal);

    const bool allPos = (d0 > eps && d1 > eps && d2 > eps);
    const bool allNeg = (d0 < -eps && d1 < -eps && d2 < -eps);
    if (allPos || allNeg) return;

    // Coplanar case: emit all 3 edges of `opp` projected onto host's plane
    if (std::abs(d0) <= eps && std::abs(d1) <= eps && std::abs(d2) <= eps) {
        for (int e = 0; e < 3; ++e) {
            const Vec2d a = basis.proj(opp.v[e]);
            const Vec2d b = basis.proj(opp.v[(e + 1) % 3]);
            if (length(b - a) > eps) outSegs.emplace_back(a, b);
        }
        return;
    }

    // Transverse plane intersection: find the 2 intersection points of `opp`'s edges with `host`'s plane
    Vec3d pts[4];
    int nPts = 0;
    const f64 d[3] = {d0, d1, d2};
    for (int e = 0; e < 3; ++e) {
        const int next = (e + 1) % 3;
        if (std::abs(d[e]) <= eps) {
            pts[nPts++] = opp.v[e];
        } else if ((d[e] > eps && d[next] < -eps) || (d[e] < -eps && d[next] > eps)) {
            const f64 t = d[e] / (d[e] - d[next]);
            pts[nPts++] = opp.v[e] + (opp.v[next] - opp.v[e]) * t;
        }
    }
    if (nPts < 2) return;

    // Pick farthest pair among collected points
    Vec2d bestA{}, bestB{};
    f64 bestD2 = eps * eps;
    for (int i = 0; i < nPts; ++i) {
        const Vec2d pi = basis.proj(pts[i]);
        for (int j = i + 1; j < nPts; ++j) {
            const Vec2d pj = basis.proj(pts[j]);
            const Vec2d diff = pj - pi;
            const f64 distSq = dot(diff, diff);
            if (distSq > bestD2) {
                bestD2 = distSq;
                bestA  = pi;
                bestB  = pj;
            }
        }
    }
    if (bestD2 > eps * eps) {
        outSegs.emplace_back(bestA, bestB);
    }
}

bool splitTriangleByOpponents(const BoolTri& host,
                              const std::vector<u32>& oppIndices,
                              const std::vector<BoolTri>& oppTris,
                              f64 eps,
                              std::vector<BoolTri>& outPieces) {
    const TriPlaneBasis basis = TriPlaneBasis::fromTri(host);
    std::vector<std::pair<Vec2d, Vec2d>> cutSegs;
    for (u32 oi : oppIndices) collectCutSegmentsOnHost(host, basis, oppTris[oi], eps, cutSegs);
    if (cutSegs.empty()) { outPieces.push_back(host); return true; }

    FaceTriangulation face;
    face.eps = eps;
    for (int i = 0; i < 3; ++i) face.vertices.push_back({basis.proj(host.v[i]), host.v[i], host.uv[i]});
    const Vec2d p0 = face.vertices[0].p2, p1 = face.vertices[1].p2, p2 = face.vertices[2].p2;
    const f64 hostArea = orient2D(p0, p1, p2);
    if (hostArea <= 0.0) return false;
    auto addPoint = [&](Vec2d p) -> u32 {
        for (u32 i = 0; i < face.vertices.size(); ++i) {
            const Vec2d d = p - face.vertices[i].p2;
            if (dot(d, d) <= eps * eps) return i;
        }
        // Snap points lying within eps of a host boundary edge directly onto
        // that edge so floating-point noise never creates concave boundary dents.
        for (int e = 0; e < 3; ++e) {
            const Vec2d a = face.vertices[e].p2, b = face.vertices[(e + 1) % 3].p2;
            const Vec2d ab = b - a;
            const f64 lenSq = dot(ab, ab);
            if (lenSq <= 0.0) continue;
            if (std::abs(orient2D(a, b, p)) <= eps * std::sqrt(lenSq)) {
                const f64 t = std::clamp(dot(p - a, ab) / lenSq, 0.0, 1.0);
                p = a + ab * t;
                for (u32 i = 0; i < face.vertices.size(); ++i) {
                    const Vec2d d = p - face.vertices[i].p2;
                    if (dot(d, d) <= eps * eps) return i;
                }
                break;
            }
        }
        const f64 b = orient2D(p0, p, p2) / hostArea;
        const f64 c = orient2D(p0, p1, p) / hostArea;
        const Vec3d pos = host.v[0] + (host.v[1] - host.v[0]) * b + (host.v[2] - host.v[0]) * c;
        const Vec2f uv = host.uv[0] + (host.uv[1] - host.uv[0]) * static_cast<f32>(b) +
            (host.uv[2] - host.uv[0]) * static_cast<f32>(c);
        face.vertices.push_back({p, pos, uv});
        return static_cast<u32>(face.vertices.size() - 1);
    };
    std::vector<std::pair<u32, u32>> cuts;
    cuts.reserve(cutSegs.size());
    for (const auto& [a, b] : cutSegs) {
        f64 lo = 0.0, hi = 1.0;
        bool miss = false;
        for (int e = 0; e < 3; ++e) {
            const Vec2d x = face.vertices[e].p2, y = face.vertices[(e + 1) % 3].p2;
            f64 da = orient2D(x, y, a), db = orient2D(x, y, b);
            const f64 tolerance = eps * length(y - x);
            if (std::abs(da) <= tolerance) da = 0.0;
            if (std::abs(db) <= tolerance) db = 0.0;
            if (da < 0.0 && db < 0.0) { miss = true; break; }
            if (da < 0.0) lo = std::max(lo, da / (da - db));
            if (db < 0.0) hi = std::min(hi, da / (da - db));
            if (lo >= hi) { miss = true; break; }
        }
        if (miss || hi <= lo) continue;
        const u32 ia = addPoint(a + (b - a) * lo), ib = addPoint(a + (b - a) * hi);
        if (ia != ib) cuts.emplace_back(ia, ib);
    }
    if (cuts.empty()) { outPieces.push_back(host); return true; }
    // Coplanar operand edges may cross one another inside this face. All
    // constraints use the same intersection vertex before any is inserted.
    for (size_t i = 0; i < cuts.size(); ++i) {
        const Vec2d a = face.vertices[cuts[i].first].p2, b = face.vertices[cuts[i].second].p2;
        const Vec2d u = b - a;
        for (size_t j = i + 1; j < cuts.size(); ++j) {
            const Vec2d c = face.vertices[cuts[j].first].p2, d = face.vertices[cuts[j].second].p2;
            const Vec2d v = d - c;
            const f64 den = u.x * v.y - u.y * v.x;
            const f64 denError = 32.0 * std::numeric_limits<f64>::epsilon() *
                (std::abs(u.x * v.y) + std::abs(u.y * v.x));
            if (std::abs(den) <= denError) continue;
            const Vec2d w = c - a;
            const f64 t = (w.x * v.y - w.y * v.x) / den;
            const f64 q = (w.x * u.y - w.y * u.x) / den;
            if (t > 0.0 && t < 1.0 && q > 0.0 && q < 1.0) addPoint(a + u * t);
        }
    }
    for (u32 i = 3; i < face.vertices.size(); ++i) if (!face.insertPoint(i)) return false;
    std::unordered_set<u64> inserted;
    for (const auto& [ia, ib] : cuts) {
        const Vec2d a = face.vertices[ia].p2, b = face.vertices[ib].p2, ab = b - a;
        const f64 lenSq = dot(ab, ab), len = std::sqrt(lenSq);
        std::vector<std::pair<f64, u32>> along;
        for (u32 i = 0; i < face.vertices.size(); ++i) {
            const Vec2d p = face.vertices[i].p2;
            const f64 t = dot(p - a, ab) / lenSq;
            if (t < -eps / len || t > 1.0 + eps / len || std::abs(orient2D(a, b, p)) > eps * len) continue;
            along.emplace_back(t, i);
        }
        std::sort(along.begin(), along.end());
        for (size_t j = 1; j < along.size(); ++j) {
            const u32 x = along[j - 1].second, y = along[j].second;
            if (x != y && inserted.insert(FaceTriangulation::edgeKey(x, y)).second &&
                !face.insertConstraint(x, y)) return false;
        }
    }
    // Repair any remaining collinear sliver triangles by flipping their longest
    // unconstrained diagonal with the adjacent face-local triangle.
    for (int pass = 0; pass < 8; ++pass) {
        bool flipped = false;
        for (size_t ti = 0; ti < face.triangles.size(); ++ti) {
            const auto tr = face.triangles[ti];
            if (hasTriangleArea(face.vertices[tr.v[0]].pos3, face.vertices[tr.v[1]].pos3, face.vertices[tr.v[2]].pos3)) continue;
            int bestE = 0;
            f64 bestLenSq = -1.0;
            for (int e = 0; e < 3; ++e) {
                const Vec2d d = face.vertices[tr.v[(e + 1) % 3]].p2 - face.vertices[tr.v[e]].p2;
                const f64 l2 = dot(d, d);
                if (l2 > bestLenSq) { bestLenSq = l2; bestE = e; }
            }
            const u32 u = tr.v[bestE], v = tr.v[(bestE + 1) % 3], w = tr.v[(bestE + 2) % 3];
            const u64 ek = FaceTriangulation::edgeKey(u, v);
            if (inserted.contains(ek)) continue;
            for (size_t tj = 0; tj < face.triangles.size(); ++tj) {
                if (tj == ti) continue;
                const auto ot = face.triangles[tj];
                int matchE = -1;
                for (int e = 0; e < 3; ++e) {
                    if (ot.v[e] == v && ot.v[(e + 1) % 3] == u) { matchE = e; break; }
                }
                if (matchE < 0) continue;
                const u32 d = ot.v[(matchE + 2) % 3];
                if (d == w) break;
                const FaceTriangulation::Triangle n1{{u, d, w}};
                const FaceTriangulation::Triangle n2{{d, v, w}};
                if (orient2D(face.vertices[n1.v[0]].p2, face.vertices[n1.v[1]].p2, face.vertices[n1.v[2]].p2) > 0.0 &&
                    orient2D(face.vertices[n2.v[0]].p2, face.vertices[n2.v[1]].p2, face.vertices[n2.v[2]].p2) > 0.0 &&
                    hasTriangleArea(face.vertices[n1.v[0]].pos3, face.vertices[n1.v[1]].pos3, face.vertices[n1.v[2]].pos3) &&
                    hasTriangleArea(face.vertices[n2.v[0]].pos3, face.vertices[n2.v[1]].pos3, face.vertices[n2.v[2]].pos3)) {
                    face.triangles[ti] = n1;
                    face.triangles[tj] = n2;
                    flipped = true;
                }
                break;
            }
        }
        if (!flipped) break;
    }
    for (const auto& tr : face.triangles) {
        BoolTri piece{};
        for (int i = 0; i < 3; ++i) {
            piece.v[i] = face.vertices[tr.v[i]].pos3;
            piece.uv[i] = face.vertices[tr.v[i]].uv;
        }
        if (!hasTriangleArea(piece.v[0], piece.v[1], piece.v[2])) return false;
        piece.matSlot = host.matSlot;
        piece.srcOperand = host.srcOperand;
        for (int e = 0; e < 3; ++e) {
            const Vec2d a = face.vertices[tr.v[e]].p2, b = face.vertices[tr.v[(e + 1) % 3]].p2;
            for (int h = 0; h < 3; ++h) {
                const u8 sourceBit = static_cast<u8>(1u << ((h + 2) % 3));
                if (!(host.edgeFlags & sourceBit)) continue;
                const Vec2d x = face.vertices[h].p2, y = face.vertices[(h + 1) % 3].p2;
                if (std::abs(orient2D(x, y, a)) <= eps * length(y - x) &&
                    std::abs(orient2D(x, y, b)) <= eps * length(y - x))
                    piece.edgeFlags |= static_cast<u8>(1u << ((e + 2) % 3));
            }
        }
        piece.recomputeMeta();
        outPieces.push_back(piece);
    }
    return true;
}

bool extractTransformedTris(const CanonicalMesh& src,
                            const Mat4d& xform,
                            u32 baseMatId,
                            u8 srcOperand,
                            std::vector<u32>& combinedPalette,
                            std::unordered_map<u32, u16>& matToSlot,
                            std::vector<BoolTri>& outTris) {
    auto resolveGlobalMatSlot = [&](u32 globalMatId) -> u16 {
        if (globalMatId == kInvalidU32) return 0u;
        auto it = matToSlot.find(globalMatId);
        if (it != matToSlot.end()) return it->second;
        if (combinedPalette.size() >= 254) return 0u;
        combinedPalette.push_back(globalMatId);
        const u16 slot = static_cast<u16>(combinedPalette.size());
        matToSlot.emplace(globalMatId, slot);
        return slot;
    };

    const bool flipWinding = (xform.determinant3x3() < 0.0);
    const bool hasUvs = (src.uvs.size() == src.positions.size());
    const size_t triCount = src.indices.size() / 3;
    const bool hasEdgeFlags = (src.triEdgeFlags.size() == triCount);
    outTris.reserve(triCount);

    for (size_t t = 0; t < triCount; ++t) {
        const u32 i0 = src.indices[t * 3 + 0];
        const u32 i1 = src.indices[t * 3 + (flipWinding ? 2 : 1)];
        const u32 i2 = src.indices[t * 3 + (flipWinding ? 1 : 2)];
        if (i0 >= src.positions.size() || i1 >= src.positions.size() || i2 >= src.positions.size()) continue;

        BoolTri bt{};
        bt.v[0] = xform.transformPoint({src.positions[i0].x, src.positions[i0].y, src.positions[i0].z});
        bt.v[1] = xform.transformPoint({src.positions[i1].x, src.positions[i1].y, src.positions[i1].z});
        bt.v[2] = xform.transformPoint({src.positions[i2].x, src.positions[i2].y, src.positions[i2].z});
        for (const Vec3d p : bt.v) if (!finitePublicationPosition(p)) return false;
        if (!hasTriangleArea(bt.v[0], bt.v[1], bt.v[2])) continue;

        bt.uv[0] = hasUvs ? src.uvs[i0] : Vec2f{0.0f, 0.0f};
        bt.uv[1] = hasUvs ? src.uvs[i1] : Vec2f{0.0f, 0.0f};
        bt.uv[2] = hasUvs ? src.uvs[i2] : Vec2f{0.0f, 0.0f};

        u32 gMat = baseMatId;
        if (t < src.triMaterialIds.size() && src.triMaterialIds[t] > 0) {
            const size_t pIdx = static_cast<size_t>(src.triMaterialIds[t] - 1u);
            if (pIdx < src.materialPalette.size()) gMat = src.materialPalette[pIdx];
        }
        bt.matSlot    = resolveGlobalMatSlot(gMat);
        bt.srcOperand = srcOperand;
        if (hasEdgeFlags) {
            u8 ef = src.triEdgeFlags[t];
            if (flipWinding) {
                // Swapped v1 and v2 => ca (bit 1) and ab (bit 2) swap; bc (bit 0) stays
                ef = static_cast<u8>((ef & 1u) | ((ef & 2u) << 1u) | ((ef & 4u) >> 1u));
            }
            bt.edgeFlags = ef;
        }
        bt.recomputeMeta();
        outTris.push_back(bt);
    }
    return true;
}

} // namespace

f64 computeSignedMeshVolume(const CanonicalMesh& mesh) {
    f64 vol6 = 0.0;
    const size_t tc = mesh.indices.size() / 3;
    for (size_t t = 0; t < tc; ++t) {
        const Vec3f& a = mesh.positions[mesh.indices[t * 3 + 0]];
        const Vec3f& b = mesh.positions[mesh.indices[t * 3 + 1]];
        const Vec3f& c = mesh.positions[mesh.indices[t * 3 + 2]];
        const Vec3d da{a.x, a.y, a.z}, db{b.x, b.y, b.z}, dc{c.x, c.y, c.z};
        vol6 += dot(da, cross(db, dc));
    }
    return vol6 / 6.0;
}

bool computeMeshBoolean(const BooleanInput& input, CanonicalMesh& outMesh, JobSystem* jobs) {
    outMesh = CanonicalMesh{};
    outMesh.name = std::string("Boolean_") + booleanOpLabel(input.op);
    if (!input.meshA || !input.meshB) return false;
    const f32 creaseDeg = std::clamp(input.meshA->creaseAngleDeg, 0.0f, 180.0f);
    outMesh.creaseAngleDeg = creaseDeg;

    std::vector<u32> combinedPalette;
    std::unordered_map<u32, u16> matToSlot;
    std::vector<BoolTri> trisA, trisB;
    if (!extractTransformedTris(*input.meshA, input.xformA, input.baseMatA, 0u, combinedPalette, matToSlot, trisA) ||
        !extractTransformedTris(*input.meshB, input.xformB, input.baseMatB, 1u, combinedPalette, matToSlot, trisB)) return false;
    if (trisA.empty() || trisB.empty()) return false;

    AabbD boxA{}, boxB{}, sceneBox{};
    for (const auto& t : trisA) { boxA.expand(t.bmin); boxA.expand(t.bmax); sceneBox.expand(t.bmin); sceneBox.expand(t.bmax); }
    for (const auto& t : trisB) { boxB.expand(t.bmin); boxB.expand(t.bmax); sceneBox.expand(t.bmin); sceneBox.expand(t.bmax); }
    const f64 scale = sceneBox.radius();
    const f64 coordinateScale = std::max({scale, std::abs(sceneBox.min.x), std::abs(sceneBox.min.y),
        std::abs(sceneBox.min.z), std::abs(sceneBox.max.x), std::abs(sceneBox.max.y), std::abs(sceneBox.max.z)});
    const f64 eps = std::max(scale * 1e-10, coordinateScale * 64.0 * std::numeric_limits<f64>::epsilon());

    std::vector<BoolTri> kept;
    const bool aabbDisjoint = !boxA.overlaps(boxB, eps * 4.0);
    if (aabbDisjoint) {
        // O(N) AABB-disjoint Boolean fast path (zero BVH or winding queries!)
        if (input.op == BooleanOp::Intersect) {
            outMesh.recomputeBounds();
            return true;
        } else if (input.op == BooleanOp::Subtract) {
            kept = std::move(trisA);
        } else {
            kept.reserve(trisA.size() + trisB.size());
            kept.insert(kept.end(), trisA.begin(), trisA.end());
            kept.insert(kept.end(), trisB.begin(), trisB.end());
        }
    } else {
        TriBvh bvhA, bvhB;
        bvhA.build(trisA);
        bvhB.build(trisB);

        // 1. Split A's triangles against intersecting triangles of B, and vice versa (parallelized via JobSystem!)
        JobSystem& jobPool = jobs ? *jobs : JobSystem::shared();
        std::vector<BoolTri> piecesA, piecesB;
        auto splitParallel = [&](const std::vector<BoolTri>& src, const TriBvh& oppBvh,
                                 const std::vector<BoolTri>& oppTris, std::vector<BoolTri>& outPieces) {
            outPieces.clear();
            outPieces.reserve(src.size() * 2);
            constexpr u32 kSplitChunkTris = 64u;
            const u32 numChunks = static_cast<u32>((src.size() + kSplitChunkTris - 1u) / kSplitChunkTris);
            if (numChunks > 1u && jobPool.threadCount() > 1u) {
                std::atomic<bool> splitOk{true};
                std::vector<std::vector<BoolTri>> locals(numChunks);
                jobPool.parallelFor(numChunks, 1u, [&](u32 cb, u32 ce) {
                    std::vector<u32> ov;
                    for (u32 ci = cb; ci < ce; ++ci) {
                        if (!splitOk.load(std::memory_order_relaxed)) return;
                        const size_t b = static_cast<size_t>(ci) * kSplitChunkTris;
                        const size_t e = std::min(src.size(), b + kSplitChunkTris);
                        locals[ci].reserve((e - b) * 2u);
                        for (size_t i = b; i < e; ++i) {
                            ov.clear();
                            oppBvh.queryOverlap({src[i].bmin, src[i].bmax}, eps * 2.0, ov);
                            std::sort(ov.begin(), ov.end());
                            if (ov.empty()) locals[ci].push_back(src[i]);
                            else if (!splitTriangleByOpponents(src[i], ov, oppTris, eps, locals[ci])) {
                                splitOk.store(false, std::memory_order_relaxed);
                                break;
                            }
                        }
                    }
                });
                if (!splitOk.load(std::memory_order_relaxed)) return false;
                for (auto& lv : locals) outPieces.insert(outPieces.end(), lv.begin(), lv.end());
                return true;
            }
            std::vector<u32> overlapBuf;
            for (const auto& t : src) {
                overlapBuf.clear();
                oppBvh.queryOverlap({t.bmin, t.bmax}, eps * 2.0, overlapBuf);
                std::sort(overlapBuf.begin(), overlapBuf.end());
                if (overlapBuf.empty()) outPieces.push_back(t);
                else if (!splitTriangleByOpponents(t, overlapBuf, oppTris, eps, outPieces)) return false;
            }
            return true;
        };

        if (!splitParallel(trisA, bvhB, trisB, piecesA) || !splitParallel(trisB, bvhA, trisA, piecesB)) return false;

        // 2. Classify each piece via Fast Generalized Winding Number + Coplanar Tie-Breaking (parallelized!)
        std::vector<u8> keepA(piecesA.size(), 0u);
        std::vector<u8> keepB(piecesB.size(), 0u); // 0=drop, 1=keep, 2=keep+flip
        auto runClassifyA = [&](size_t b, size_t e) {
            for (size_t i = b; i < e; ++i) {
                const auto& p = piecesA[i];
                const Vec3d centroid = (p.v[0] + p.v[1] + p.v[2]) * (1.0 / 3.0);
                const int copl = bvhB.detectCoplanar(centroid, p.normal, eps * 4.0);
                bool keep = false;
                if (copl != 0) {
                    if (input.op == BooleanOp::Union)          keep = (copl > 0);
                    else if (input.op == BooleanOp::Subtract)  keep = (copl < 0);
                    else                                       keep = (copl > 0);
                } else {
                    const bool insideB = (bvhB.windingNumber(centroid) > 0.5);
                    if (input.op == BooleanOp::Union)          keep = !insideB;
                    else if (input.op == BooleanOp::Subtract)  keep = !insideB;
                    else                                       keep =  insideB;
                }
                keepA[i] = keep ? 1u : 0u;
            }
        };
        auto runClassifyB = [&](size_t b, size_t e) {
            for (size_t i = b; i < e; ++i) {
                const auto& p = piecesB[i];
                const Vec3d centroid = (p.v[0] + p.v[1] + p.v[2]) * (1.0 / 3.0);
                const int copl = bvhA.detectCoplanar(centroid, p.normal, eps * 4.0);
                if (copl != 0) continue;
                const bool insideA = (bvhA.windingNumber(centroid) > 0.5);
                if (input.op == BooleanOp::Union)         keepB[i] = !insideA ? 1u : 0u;
                else if (input.op == BooleanOp::Subtract) keepB[i] = insideA ? 2u : 0u;
                else                                      keepB[i] = insideA ? 1u : 0u;
            }
        };

        const size_t totalPieces = piecesA.size() + piecesB.size();
        if (totalPieces >= 256u && jobPool.threadCount() > 1u) {
            const u32 countA = static_cast<u32>(piecesA.size());
            jobPool.parallelFor( static_cast<u32>(totalPieces), 128u, [&](u32 b, u32 e) {
                if (b < countA) {
                    runClassifyA(b, std::min(e, countA));
                }
                if (e > countA) {
                    const u32 bb = (b > countA) ? (b - countA) : 0u;
                    runClassifyB(bb, e - countA);
                }
            });
        } else {
            runClassifyA(0, piecesA.size());
            runClassifyB(0, piecesB.size());
        }

        kept.reserve(piecesA.size() + piecesB.size());
        for (size_t i = 0; i < piecesA.size(); ++i) {
            if (keepA[i]) kept.push_back(piecesA[i]);
        }
        for (size_t i = 0; i < piecesB.size(); ++i) {
            if (!keepB[i]) continue;
            BoolTri outT = piecesB[i];
            if (keepB[i] == 2u) {
                std::swap(outT.v[1], outT.v[2]);
                std::swap(outT.uv[1], outT.uv[2]);
                outT.edgeFlags = static_cast<u8>((outT.edgeFlags & 1u) | ((outT.edgeFlags & 2u) << 1u) | ((outT.edgeFlags & 4u) >> 1u));
                outT.recomputeMeta();
            }
            kept.push_back(outT);
        }
    }

    if (kept.empty()) {
        outMesh.recomputeBounds();
        return true;
    }

    // 3. Weld coincident seam vertices within relative epsilon (27-neighbor hash) and emit CanonicalMesh preserving UVs & K.faces
    const f64 weldEps = eps * 2.5;
    const f64 invGrid = 1.0 / weldEps;
    auto packCell = [](i64 cx, i64 cy, i64 cz) -> u64 {
        const u64 ux = static_cast<u64>(cx) & 0x1FFFFFull;
        const u64 uy = static_cast<u64>(cy) & 0x1FFFFFull;
        const u64 uz = static_cast<u64>(cz) & 0x1FFFFFull;
        return ux | (uy << 21) | (uz << 42);
    };

    std::unordered_map<u64, std::vector<u32>> weldBuckets;
    weldBuckets.reserve(kept.size() * 2);
    struct FloatPosition {
        u32 x, y, z;
        bool operator==(const FloatPosition&) const = default;
    };
    struct FloatPositionHash {
        size_t operator()(const FloatPosition& p) const {
            return (static_cast<size_t>(p.x) * 73856093u) ^
                (static_cast<size_t>(p.y) * 19349663u) ^ (static_cast<size_t>(p.z) * 83492791u);
        }
    };
    auto floatPositionKey = [](Vec3f p) {
        return FloatPosition{std::bit_cast<u32>(p.x == 0 ? 0.0f : p.x),
            std::bit_cast<u32>(p.y == 0 ? 0.0f : p.y), std::bit_cast<u32>(p.z == 0 ? 0.0f : p.z)};
    };
    std::unordered_map<FloatPosition, u32, FloatPositionHash> roundedVertices;
    roundedVertices.reserve(kept.size() * 2);
    std::vector<Vec3d> seamPositions;
    seamPositions.reserve(kept.size() * 2);

    auto weldVertex = [&](Vec3d p) -> u32 {
        const Vec3f rounded = p.toFloat();
        const FloatPosition key = floatPositionKey(rounded);
        if (const auto found = roundedVertices.find(key); found != roundedVertices.end()) return found->second;
        const Vec3d local = p - sceneBox.min;
        const i64 cx = static_cast<i64>(std::llround(local.x * invGrid));
        const i64 cy = static_cast<i64>(std::llround(local.y * invGrid));
        const i64 cz = static_cast<i64>(std::llround(local.z * invGrid));
        const f64 maxD2 = weldEps * weldEps;
        for (i64 dx = -1; dx <= 1; ++dx) {
            for (i64 dy = -1; dy <= 1; ++dy) {
                for (i64 dz = -1; dz <= 1; ++dz) {
                    auto it = weldBuckets.find(packCell(cx + dx, cy + dy, cz + dz));
                    if (it == weldBuckets.end()) continue;
                    for (u32 idx : it->second) {
                        const Vec3d d = p - seamPositions[idx];
                        if (dot(d, d) <= maxD2) {
                            roundedVertices.emplace(key, idx);
                            return idx;
                        }
                    }
                }
            }
        }
        const u32 idx = static_cast<u32>(outMesh.positions.size());
        outMesh.positions.push_back(rounded);
        roundedVertices.emplace(key, idx);
        seamPositions.push_back(p);
        weldBuckets[packCell(cx, cy, cz)].push_back(idx);
        return idx;
    };

    std::vector<Vec2f> cornerUvs;
    std::vector<u8>    triOperands;
    std::vector<Vec3f> triNormals;
    cornerUvs.reserve(kept.size() * 3);
    triOperands.reserve(kept.size());
    triNormals.reserve(kept.size());
    outMesh.indices.reserve(kept.size() * 3);
    outMesh.triEdgeFlags.reserve(kept.size());

    const bool anyPalette = !combinedPalette.empty();
    if (anyPalette) {
        outMesh.materialPalette = std::move(combinedPalette);
        outMesh.triMaterialIds.reserve(kept.size());
    }

    for (const auto& t : kept) {
        for (const Vec3d p : t.v) if (!finitePublicationPosition(p)) {
            outMesh = CanonicalMesh{};
            return false;
        }
        const u32 i0 = weldVertex(t.v[0]);
        const u32 i1 = weldVertex(t.v[1]);
        const u32 i2 = weldVertex(t.v[2]);
        if (i0 == i1 || i1 == i2 || i2 == i0) continue;
        const Vec3d a = seamPositions[i0], b = seamPositions[i1], c = seamPositions[i2];
        if (!hasTriangleArea(a, b, c)) continue;
        const auto fa = outMesh.positions[i0], fb = outMesh.positions[i1], fc = outMesh.positions[i2];
        if (!hasTriangleArea({fa.x, fa.y, fa.z}, {fb.x, fb.y, fb.z}, {fc.x, fc.y, fc.z})) continue;
        const Vec3d cr = cross(b - a, c - a);

        outMesh.indices.push_back(i0);
        outMesh.indices.push_back(i1);
        outMesh.indices.push_back(i2);
        cornerUvs.push_back(t.uv[0]);
        cornerUvs.push_back(t.uv[1]);
        cornerUvs.push_back(t.uv[2]);
        triOperands.push_back(t.srcOperand);
        triNormals.push_back(normalize(cr).toFloat());
        outMesh.triEdgeFlags.push_back(t.edgeFlags);
        if (anyPalette) outMesh.triMaterialIds.push_back(t.matSlot);
    }

    if (outMesh.indices.empty()) {
        outMesh.positions.clear();
        outMesh.normals.clear();
        outMesh.uvs.clear();
        outMesh.triEdgeFlags.clear();
        outMesh.triMaterialIds.clear();
        outMesh.materialPalette.clear();
        outMesh.recomputeBounds();
        return true;
    }

    // 3b. Conforming collinear T-junction split pass (BUG-C028)
    // Splits any triangle edge containing an existing welded vertex collinearly inside (0, 1)
    // so Boolean outputs produce closed, conforming triangle topology across Native & WASM.
    {
        auto edgeKey = [](u32 a, u32 b) -> u64 {
            const u32 lo = std::min(a, b), hi = std::max(a, b);
            return (static_cast<u64>(lo) << 32) | static_cast<u64>(hi);
        };
        for (int pass = 0; pass < 4; ++pass) {
            const size_t tc = outMesh.indices.size() / 3u;
            std::unordered_map<u64, u32> edgeCount;
            edgeCount.reserve(tc * 2);
            for (size_t t = 0; t < tc; ++t) {
                const u32 a = outMesh.indices[t * 3 + 0];
                const u32 b = outMesh.indices[t * 3 + 1];
                const u32 c = outMesh.indices[t * 3 + 2];
                edgeCount[edgeKey(a, b)]++;
                edgeCount[edgeKey(b, c)]++;
                edgeCount[edgeKey(c, a)]++;
            }
            std::vector<u32> openVerts;
            std::unordered_set<u32> openVertSet;
            std::unordered_set<u64> openEdgeSet;
            AabbD openBox{};
            for (const auto& [ek, cnt] : edgeCount) {
                if (cnt == 2u) continue;
                openEdgeSet.insert(ek);
                const u32 u = static_cast<u32>(ek >> 32);
                const u32 v = static_cast<u32>(ek & 0xFFFFFFFFull);
                if (openVertSet.insert(u).second) { openVerts.push_back(u); openBox.expand(seamPositions[u]); }
                if (openVertSet.insert(v).second) { openVerts.push_back(v); openBox.expand(seamPositions[v]); }
            }
            if (openVerts.empty()) break;

            struct WorkTri {
                u32   idx[3];
                Vec2f uv[3];
                u8    operand;
                Vec3f normal;
                u8    edgeFlags;
                u16   matSlot;
            };
            std::vector<WorkTri> outTris;
            outTris.reserve(tc + openVerts.size() * 2);
            bool anySplit = false;

            // Flat point-AABB BVH over openVerts so collinear edge queries run in O(log K) instead of O(K)
            struct OpenVertBvhNode {
                Vec3d bmin{};
                Vec3d bmax{};
                u32   first = 0; // child0 when count == 0, else start in bvhVerts[]
                u32   count = 0;
            };
            std::vector<u32> bvhVerts = openVerts;
            std::vector<OpenVertBvhNode> bvhNodes;
            const bool useOpenBvh = (bvhVerts.size() > 32u);
            if (useOpenBvh) {
                bvhNodes.reserve(bvhVerts.size() / 4u + 8u);
                bvhNodes.push_back(OpenVertBvhNode{});
                auto buildPtBvh = [&](auto& self, u32 nodeIdx, u32 begin, u32 end) -> void {
                    Vec3d mn{+1e300, +1e300, +1e300}, mx{-1e300, -1e300, -1e300};
                    for (u32 i = begin; i < end; ++i) {
                        const Vec3d& p = seamPositions[bvhVerts[i]];
                        mn.x = std::min(mn.x, p.x); mn.y = std::min(mn.y, p.y); mn.z = std::min(mn.z, p.z);
                        mx.x = std::max(mx.x, p.x); mx.y = std::max(mx.y, p.y); mx.z = std::max(mx.z, p.z);
                    }
                    bvhNodes[nodeIdx].bmin = mn;
                    bvhNodes[nodeIdx].bmax = mx;
                    const u32 cnt = end - begin;
                    if (cnt <= 16u) {
                        bvhNodes[nodeIdx].first = begin;
                        bvhNodes[nodeIdx].count = cnt;
                        return;
                    }
                    const Vec3d ext = mx - mn;
                    int axis = 0;
                    if (ext.y > ext.x && ext.y >= ext.z) axis = 1;
                    else if (ext.z > ext.x && ext.z > ext.y) axis = 2;
                    const u32 mid = begin + cnt / 2u;
                    std::nth_element(bvhVerts.begin() + begin, bvhVerts.begin() + mid, bvhVerts.begin() + end,
                                     [&](u32 a, u32 b) {
                                         const Vec3d& pa = seamPositions[a];
                                         const Vec3d& pb = seamPositions[b];
                                         return axis == 0 ? (pa.x < pb.x) : (axis == 1 ? (pa.y < pb.y) : (pa.z < pb.z));
                                     });
                    const u32 childBase = static_cast<u32>(bvhNodes.size());
                    bvhNodes[nodeIdx].first = childBase;
                    bvhNodes[nodeIdx].count = 0u;
                    bvhNodes.push_back(OpenVertBvhNode{});
                    bvhNodes.push_back(OpenVertBvhNode{});
                    self(self, childBase, begin, mid);
                    self(self, childBase + 1u, mid, end);
                };
                buildPtBvh(buildPtBvh, 0u, 0u, static_cast<u32>(bvhVerts.size()));
            }

            auto findCollinearSplit = [&](u32 va, u32 vb, u32 vc, u32& outVert, f64& outT) -> bool {
                const Vec3d pa = seamPositions[va];
                const Vec3d pb = seamPositions[vb];
                const Vec3d ab = pb - pa;
                const f64 lenSq = dot(ab, ab);
                if (lenSq <= weldEps * weldEps * 16.0) return false;
                const f64 len = std::sqrt(lenSq);
                const f64 tol = weldEps * 4.0;
                const f64 tolSq = tol * tol;
                const f64 minX = std::min(pa.x, pb.x) - tol, maxX = std::max(pa.x, pb.x) + tol;
                const f64 minY = std::min(pa.y, pb.y) - tol, maxY = std::max(pa.y, pb.y) + tol;
                const f64 minZ = std::min(pa.z, pb.z) - tol, maxZ = std::max(pa.z, pb.z) + tol;
                if (maxX < openBox.min.x || minX > openBox.max.x ||
                    maxY < openBox.min.y || minY > openBox.max.y ||
                    maxZ < openBox.min.z || minZ > openBox.max.z) return false;

                f64 bestDistFromMid = 1.0;
                bool found = false;
                auto testCandidate = [&](u32 cand) {
                    if (cand == va || cand == vb || cand == vc) return;
                    const Vec3d p = seamPositions[cand];
                    if (p.x < minX || p.x > maxX || p.y < minY || p.y > maxY || p.z < minZ || p.z > maxZ) return;
                    const Vec3d ap = p - pa;
                    const f64 t = dot(ap, ab) / lenSq;
                    if (t <= 0.0 || t >= 1.0) return;
                    if (t * len <= tol || (1.0 - t) * len <= tol) return;
                    const Vec3d proj = pa + ab * t;
                    const Vec3d diff = p - proj;
                    if (dot(diff, diff) <= tolSq) {
                        // The publication format is Float32. A split which
                        // collapses or flips either child after conversion is
                        // not a conforming edge split.
                        const auto af = outMesh.positions[va], bf = outMesh.positions[vb];
                        const auto cf = outMesh.positions[vc], pf = outMesh.positions[cand];
                        const Vec3d a{af.x, af.y, af.z}, b{bf.x, bf.y, bf.z};
                        const Vec3d c{cf.x, cf.y, cf.z}, q{pf.x, pf.y, pf.z};
                        const Vec3d n = cross(b - a, c - a);
                        if (!hasTriangleArea(a, q, c) || !hasTriangleArea(q, b, c) ||
                            dot(cross(q - a, c - a), n) <= 0.0 ||
                            dot(cross(b - q, c - q), n) <= 0.0) return;
                        const f64 dm = std::abs(t - 0.5);
                        if (!found || dm < bestDistFromMid - 1e-15 ||
                            (std::abs(dm - bestDistFromMid) <= 1e-15 && cand < outVert)) {
                            bestDistFromMid = dm;
                            outVert = cand;
                            outT = t;
                            found = true;
                        }
                    }
                };

                if (!useOpenBvh) {
                    for (u32 cand : openVerts) testCandidate(cand);
                    return found;
                }

                auto slabClip = [](f64 p0, f64 d, f64 boxMin, f64 boxMax, f64& t0, f64& t1) -> bool {
                    if (std::abs(d) <= 1e-18) return p0 >= boxMin && p0 <= boxMax;
                    const f64 invD = 1.0 / d;
                    f64 s0 = (boxMin - p0) * invD;
                    f64 s1 = (boxMax - p0) * invD;
                    if (s0 > s1) std::swap(s0, s1);
                    t0 = std::max(t0, s0);
                    t1 = std::min(t1, s1);
                    return t0 <= t1;
                };

                u32 nodeStack[64];
                u32 sp = 0;
                nodeStack[sp++] = 0u;
                while (sp > 0u) {
                    const OpenVertBvhNode& node = bvhNodes[nodeStack[--sp]];
                    if (maxX < node.bmin.x - tol || minX > node.bmax.x + tol ||
                        maxY < node.bmin.y - tol || minY > node.bmax.y + tol ||
                        maxZ < node.bmin.z - tol || minZ > node.bmax.z + tol) continue;
                    f64 st0 = 0.0, st1 = 1.0;
                    if (!slabClip(pa.x, ab.x, node.bmin.x - tol, node.bmax.x + tol, st0, st1) ||
                        !slabClip(pa.y, ab.y, node.bmin.y - tol, node.bmax.y + tol, st0, st1) ||
                        !slabClip(pa.z, ab.z, node.bmin.z - tol, node.bmax.z + tol, st0, st1)) continue;
                    if (node.count > 0u) {
                        for (u32 i = 0; i < node.count; ++i) testCandidate(bvhVerts[node.first + i]);
                    } else if (sp + 2u <= 64u) {
                        nodeStack[sp++] = node.first + 1u;
                        nodeStack[sp++] = node.first;
                    }
                }
                return found;
            };

            std::vector<WorkTri> stack;
            stack.reserve(16);
            const bool checkAllEdges = (openVerts.size() <= 256u);
            for (size_t t = 0; t < tc; ++t) {
                WorkTri wt{};
                wt.idx[0] = outMesh.indices[t * 3 + 0];
                wt.idx[1] = outMesh.indices[t * 3 + 1];
                wt.idx[2] = outMesh.indices[t * 3 + 2];
                wt.uv[0]  = cornerUvs[t * 3 + 0];
                wt.uv[1]  = cornerUvs[t * 3 + 1];
                wt.uv[2]  = cornerUvs[t * 3 + 2];
                wt.operand   = triOperands[t];
                wt.normal    = triNormals[t];
                wt.edgeFlags = outMesh.triEdgeFlags[t];
                wt.matSlot   = anyPalette ? outMesh.triMaterialIds[t] : 0u;

                stack.clear();
                stack.push_back(wt);
                u32 splitGuard = 0;
                while (!stack.empty()) {
                    const WorkTri cur = stack.back();
                    stack.pop_back();
                    bool didSplit = false;
                    if (splitGuard < 32u) {
                        static constexpr int kE[3][3] = {{0, 1, 2}, {1, 2, 0}, {2, 0, 1}};
                        for (int ei = 0; ei < 3; ++ei) {
                            const u32 va = cur.idx[kE[ei][0]];
                            const u32 vb = cur.idx[kE[ei][1]];
                            const u32 vc = cur.idx[kE[ei][2]];
                            if (!checkAllEdges && !openEdgeSet.contains(edgeKey(va, vb))) continue;
                            u32 splitV = kInvalidU32;
                            f64 splitT = 0.5;
                            if (findCollinearSplit(va, vb, vc, splitV, splitT)) {
                                const Vec2f uvM = cur.uv[kE[ei][0]] + (cur.uv[kE[ei][1]] - cur.uv[kE[ei][0]]) * static_cast<f32>(splitT);
                                WorkTri t1 = cur, t2 = cur;
                                if (ei == 0) { // ab (v0->v1), bit 4
                                    t1.idx[1] = splitV; t1.uv[1] = uvM; t1.edgeFlags = cur.edgeFlags & (2u | 4u);
                                    t2.idx[0] = splitV; t2.uv[0] = uvM; t2.edgeFlags = cur.edgeFlags & (1u | 4u);
                                } else if (ei == 1) { // bc (v1->v2), bit 1
                                    t1.idx[2] = splitV; t1.uv[2] = uvM; t1.edgeFlags = cur.edgeFlags & (1u | 4u);
                                    t2.idx[1] = splitV; t2.uv[1] = uvM; t2.edgeFlags = cur.edgeFlags & (1u | 2u);
                                } else { // ca (v2->v0), bit 2
                                    t1.idx[0] = splitV; t1.uv[0] = uvM; t1.edgeFlags = cur.edgeFlags & (1u | 2u);
                                    t2.idx[2] = splitV; t2.uv[2] = uvM; t2.edgeFlags = cur.edgeFlags & (2u | 4u);
                                }
                                stack.push_back(t2);
                                stack.push_back(t1);
                                ++splitGuard;
                                anySplit = true;
                                didSplit = true;
                                break;
                            }
                        }
                    }
                    if (!didSplit) outTris.push_back(cur);
                }
            }
            if (!anySplit) break;

            outMesh.indices.clear();
            cornerUvs.clear();
            triOperands.clear();
            triNormals.clear();
            outMesh.triEdgeFlags.clear();
            if (anyPalette) outMesh.triMaterialIds.clear();
            outMesh.indices.reserve(outTris.size() * 3);
            cornerUvs.reserve(outTris.size() * 3);
            triOperands.reserve(outTris.size());
            triNormals.reserve(outTris.size());
            outMesh.triEdgeFlags.reserve(outTris.size());
            if (anyPalette) outMesh.triMaterialIds.reserve(outTris.size());
            for (const auto& tr : outTris) {
                outMesh.indices.push_back(tr.idx[0]);
                outMesh.indices.push_back(tr.idx[1]);
                outMesh.indices.push_back(tr.idx[2]);
                cornerUvs.push_back(tr.uv[0]);
                cornerUvs.push_back(tr.uv[1]);
                cornerUvs.push_back(tr.uv[2]);
                triOperands.push_back(tr.operand);
                triNormals.push_back(tr.normal);
                outMesh.triEdgeFlags.push_back(tr.edgeFlags);
                if (anyPalette) outMesh.triMaterialIds.push_back(tr.matSlot);
            }
        }
    }

    // 4. Tag Boolean intersection seams (edges shared between operand A and B) and hard crease edges (> creaseAngle)
    {
        const size_t tc = outMesh.indices.size() / 3;
        const f32 cosHard = std::cos(creaseDeg * (kPiF / 180.0f));
        struct EdgeRef { u32 tri = 0; u8 bit = 0; };
        std::unordered_map<u64, std::vector<EdgeRef>> edgeMap;
        edgeMap.reserve(tc * 2);
        auto edgeKey = [](u32 a, u32 b) -> u64 {
            const u32 lo = std::min(a, b), hi = std::max(a, b);
            return (static_cast<u64>(lo) << 32) | static_cast<u64>(hi);
        };
        for (size_t t = 0; t < tc; ++t) {
            const u32 a = outMesh.indices[t * 3 + 0];
            const u32 b = outMesh.indices[t * 3 + 1];
            const u32 c = outMesh.indices[t * 3 + 2];
            edgeMap[edgeKey(b, c)].push_back({static_cast<u32>(t), 1u}); // opp v0 = bc
            edgeMap[edgeKey(c, a)].push_back({static_cast<u32>(t), 2u}); // opp v1 = ca
            edgeMap[edgeKey(a, b)].push_back({static_cast<u32>(t), 4u}); // opp v2 = ab
        }
        // Validate the exact publication edges, including directed incidence.
        // Existing open/nonmanifold source edges may survive or be subdivided;
        // an arbitrary new gap must not be reported as a successful Boolean.
        struct InheritedEdge { Vec3d a, b; size_t count; int balance; };
        std::vector<InheritedEdge> inheritedEdges;
        bool inheritedLoaded = false;
        auto loadInheritedEdges = [&]() {
            if (inheritedLoaded) return;
            inheritedLoaded = true;
            auto collect = [&](const std::vector<BoolTri>& source) {
                std::unordered_map<FloatPosition, u32, FloatPositionHash> ids;
                std::vector<Vec3d> positions;
                struct Incidence { size_t count = 0; int balance = 0; };
                std::unordered_map<u64, Incidence> edges;
                for (const BoolTri& tr : source) {
                    u32 v[3];
                    for (int c = 0; c < 3; ++c) {
                        const Vec3f p = tr.v[c].toFloat();
                        auto [at, added] = ids.emplace(floatPositionKey(p), static_cast<u32>(positions.size()));
                        if (added) positions.push_back({p.x, p.y, p.z});
                        v[c] = at->second;
                    }
                    for (int e = 0; e < 3; ++e) {
                        const u32 a = v[e], b = v[(e + 1) % 3];
                        auto& use = edges[edgeKey(a, b)];
                        ++use.count; use.balance += a < b ? 1 : -1;
                    }
                }
                for (const auto& [key, use] : edges) if (use.count != 2 || use.balance != 0)
                    inheritedEdges.push_back({positions[static_cast<u32>(key >> 32)],
                        positions[static_cast<u32>(key)], use.count, use.balance});
            };
            collect(trisA.empty() ? kept : trisA); // disjoint Subtract moves A into kept
            collect(trisB);
        };
        auto liesOnSourceEdge = [&](Vec3d p, const InheritedEdge& e) {
            const Vec3d ab = e.b - e.a;
            const f64 lenSq = dot(ab, ab);
            if (lenSq == 0.0) return false;
            const f64 coordinate = std::max({length(ab), std::abs(e.a.x), std::abs(e.a.y), std::abs(e.a.z),
                std::abs(e.b.x), std::abs(e.b.y), std::abs(e.b.z)});
            const f64 tolerance = coordinate * 4.0 * std::numeric_limits<f32>::epsilon();
            const f64 t = dot(p - e.a, ab) / lenSq;
            if (t < -tolerance / std::sqrt(lenSq) || t > 1.0 + tolerance / std::sqrt(lenSq)) return false;
            return length(p - (e.a + ab * t)) <= tolerance;
        };
        for (const auto& [ek, refs] : edgeMap) {
            int balance[2]{};
            size_t counts[2]{};
            for (const EdgeRef& r : refs) {
                const int e = r.bit == 4u ? 0 : (r.bit == 1u ? 1 : 2);
                const u32 a = outMesh.indices[r.tri * 3 + e], b = outMesh.indices[r.tri * 3 + (e + 1) % 3];
                ++counts[triOperands[r.tri]];
                balance[triOperands[r.tri]] += a < b ? 1 : -1;
            }
            if (refs.size() != 2 || balance[0] + balance[1] != 0) {
                // Regularized unions can contain two closed shells touching
                // along an edge. Their own directed incidences remain paired.
                const bool contact = input.op == BooleanOp::Union && counts[0] == 2 && counts[1] == 2 &&
                    balance[0] == 0 && balance[1] == 0;
                if (!contact) {
                    loadInheritedEdges();
                    const auto af = outMesh.positions[static_cast<u32>(ek >> 32)];
                    const auto bf = outMesh.positions[static_cast<u32>(ek)];
                    const Vec3d a{af.x, af.y, af.z}, b{bf.x, bf.y, bf.z};
                    size_t inheritedCount = 0;
                    int inheritedBalance = 0;
                    for (const auto& edge : inheritedEdges) if (liesOnSourceEdge(a, edge) && liesOnSourceEdge(b, edge)) {
                        inheritedCount += edge.count;
                        inheritedBalance += std::abs(edge.balance);
                    }
                    if (refs.size() > inheritedCount || std::abs(balance[0] + balance[1]) > inheritedBalance) {
                        outMesh = CanonicalMesh{};
                        return false;
                    }
                }
            }
            bool markSeam = (refs.size() != 2);
            if (!markSeam && refs.size() == 2) {
                const u32 t0 = refs[0].tri, t1 = refs[1].tri;
                if (triOperands[t0] != triOperands[t1] || dot(triNormals[t0], triNormals[t1]) < cosHard) {
                    markSeam = true;
                }
            }
            if (markSeam) {
                for (const EdgeRef& r : refs) outMesh.triEdgeFlags[r.tri] |= r.bit;
            }
        }
    }

    const bool preservedUv = input.meshA->hasAuthoredUv || input.meshB->hasAuthoredUv;
    outMesh.creaseAngleDeg = creaseDeg;
    outMesh.computeCreaseNormals(preservedUv ? std::span<const Vec2f>(cornerUvs) : std::span<const Vec2f>{});
    outMesh.hasAuthoredUv  = preservedUv;
    outMesh.recomputeBounds();
    auto finite3 = [](Vec3f p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); };
    bool finiteOutput = finite3(outMesh.bounds.min) && finite3(outMesh.bounds.max) &&
        std::isfinite(outMesh.sphere.x) && std::isfinite(outMesh.sphere.y) &&
        std::isfinite(outMesh.sphere.z) && std::isfinite(outMesh.sphere.r);
    for (Vec3f p : outMesh.positions) finiteOutput = finiteOutput && finite3(p);
    for (Vec3f n : outMesh.normals) finiteOutput = finiteOutput && finite3(n);
    for (Vec2f uv : outMesh.uvs) finiteOutput = finiteOutput && std::isfinite(uv.x) && std::isfinite(uv.y);
    if (!finiteOutput) { outMesh = CanonicalMesh{}; return false; }
    return true;
}

} // namespace frame::cad
