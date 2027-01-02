#include "geometry/clearance_kernel.hpp"
#include "core/expansion_budget.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>
#include <queue>
#include <unordered_map>
#include <utility>

namespace frame::clearance {

namespace {

constexpr f64 kInf = std::numeric_limits<f64>::infinity();

struct Box3d {
    Vec3d mn{kInf, kInf, kInf};
    Vec3d mx{-kInf, -kInf, -kInf};

    void expand(const Vec3d& p) {
        if (p.x < mn.x) mn.x = p.x;
        if (p.y < mn.y) mn.y = p.y;
        if (p.z < mn.z) mn.z = p.z;
        if (p.x > mx.x) mx.x = p.x;
        if (p.y > mx.y) mx.y = p.y;
        if (p.z > mx.z) mx.z = p.z;
    }

    void expand(const Box3d& o) {
        if (o.mn.x < mn.x) mn.x = o.mn.x;
        if (o.mn.y < mn.y) mn.y = o.mn.y;
        if (o.mn.z < mn.z) mn.z = o.mn.z;
        if (o.mx.x > mx.x) mx.x = o.mx.x;
        if (o.mx.y > mx.y) mx.y = o.mx.y;
        if (o.mx.z > mx.z) mx.z = o.mx.z;
    }

    Box3d shifted(const Vec3d& d) const {
        return {mn + d, mx + d};
    }

    f64 extentMax() const {
        return std::max({mx.x - mn.x, mx.y - mn.y, mx.z - mn.z});
    }
};

inline f64 safeNorm3(f64 x, f64 y, f64 z) {
    const f64 ax = std::abs(x), ay = std::abs(y), az = std::abs(z);
    const f64 m = std::max({ax, ay, az});
    if (!(m > 0.0) || !std::isfinite(m)) return m;
    const f64 sx = ax / m, sy = ay / m, sz = az / m;
    return m * std::sqrt(sx * sx + sy * sy + sz * sz);
}

inline f64 boxBoxDist(const Box3d& a, const Box3d& b) {
    f64 dx = 0.0;
    if (a.mx.x < b.mn.x) dx = b.mn.x - a.mx.x;
    else if (b.mx.x < a.mn.x) dx = a.mn.x - b.mx.x;

    f64 dy = 0.0;
    if (a.mx.y < b.mn.y) dy = b.mn.y - a.mx.y;
    else if (b.mx.y < a.mn.y) dy = a.mn.y - b.mx.y;

    f64 dz = 0.0;
    if (a.mx.z < b.mn.z) dz = b.mn.z - a.mx.z;
    else if (b.mx.z < a.mn.z) dz = a.mn.z - b.mx.z;

    return safeNorm3(dx, dy, dz);
}

inline f64 distSq(const Vec3d& a, const Vec3d& b) {
    const Vec3d d = a - b;
    return dot(d, d);
}

// Exact closest point on triangle (a, b, c) to point p (Ericson, Real-Time Collision Detection).
Vec3d closestPointOnTriangle(const Vec3d& p, const Vec3d& a, const Vec3d& b, const Vec3d& c,
                            Vec3d* weights = nullptr) {
    const auto result = [&](Vec3d q, f64 v, f64 w) {
        if (weights) *weights = {1. - v - w, v, w};
        return q;
    };
    const Vec3d ab = b - a;
    const Vec3d ac = c - a;
    const Vec3d ap = p - a;
    const f64 d1 = dot(ab, ap);
    const f64 d2 = dot(ac, ap);
    if (d1 <= 0.0 && d2 <= 0.0) return result(a, 0., 0.);

    const Vec3d bp = p - b;
    const f64 d3 = dot(ab, bp);
    const f64 d4 = dot(ac, bp);
    if (d3 >= 0.0 && d4 <= d3) return result(b, 1., 0.);

    const f64 vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) {
        const f64 denom = d1 - d3;
        const f64 v = denom > 0.0 ? (d1 / denom) : 0.0;
        return result(a + ab * v, v, 0.);
    }

    const Vec3d cp = p - c;
    const f64 d5 = dot(ab, cp);
    const f64 d6 = dot(ac, cp);
    if (d6 >= 0.0 && d5 <= d6) return result(c, 0., 1.);

    const f64 vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) {
        const f64 denom = d2 - d6;
        const f64 w = denom > 0.0 ? (d2 / denom) : 0.0;
        return result(a + ac * w, 0., w);
    }

    const f64 va = d3 * d6 - d5 * d4;
    if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) {
        const f64 denom = (d4 - d3) + (d5 - d6);
        const f64 w = denom > 0.0 ? ((d4 - d3) / denom) : 0.0;
        return result(b + (c - b) * w, 1. - w, w);
    }

    const f64 denom = va + vb + vc;
    if (!(denom > 0.0)) return result(a, 0., 0.);
    const f64 invDenom = 1.0 / denom;
    const f64 v = vb * invDenom;
    const f64 w = vc * invDenom;
    return result(a + ab * v + ac * w, v, w);
}

} // namespace

// Exact closest points between segments (p1, q1) and (p2, q2) (Ericson).
Vec2d closestSegmentParameters(Vec3d p1, Vec3d q1, Vec3d p2, Vec3d q2) {
    const Vec3d d1 = q1 - p1;
    const Vec3d d2 = q2 - p2;
    const Vec3d r  = p1 - p2;
    const f64 a = dot(d1, d1);
    const f64 e = dot(d2, d2);
    const f64 f = dot(d2, r);

    f64 s = 0.0;
    f64 t = 0.0;
    const f64 segTolSq = 1e-24;
    if (a <= segTolSq && e <= segTolSq) {
        return {};
    }
    if (a <= segTolSq) {
        s = 0.0;
        t = std::clamp(f / e, 0.0, 1.0);
    } else {
        const f64 c = dot(d1, r);
        if (e <= segTolSq) {
            t = 0.0;
            s = std::clamp(-c / a, 0.0, 1.0);
        } else {
            const f64 b = dot(d1, d2);
            const f64 denom = a * e - b * b;
            if (denom > segTolSq * (a * e)) {
                s = std::clamp((b * f - c * e) / denom, 0.0, 1.0);
            } else {
                s = 0.0;
            }
            t = (b * s + f) / e;
            if (t < 0.0) {
                t = 0.0;
                s = std::clamp(-c / a, 0.0, 1.0);
            } else if (t > 1.0) {
                t = 1.0;
                s = std::clamp((b - c) / a, 0.0, 1.0);
            }
        }
    }
    return {s, t};
}

namespace {

f64 closestPointsSegmentSegment(const Vec3d& p1, const Vec3d& q1,
                                const Vec3d& p2, const Vec3d& q2,
                                Vec3d& c1, Vec3d& c2) {
    const Vec2d st = closestSegmentParameters(p1, q1, p2, q2);
    c1 = p1 + (q1 - p1) * st.x;
    c2 = p2 + (q2 - p2) * st.y;
    return distSq(c1, c2);
}

// Segment (s0, s1) vs triangle (t0, t1, t2) non-coplanar pierce check (Möller-Trumbore).
// Scale-invariant on normalized O(1) coordinates.
bool segmentIntersectsTriangle(const Vec3d& s0, const Vec3d& s1,
                               const Vec3d& t0, const Vec3d& t1, const Vec3d& t2,
                               Vec3d& outPoint) {
    const Vec3d dir = s1 - s0;
    const Vec3d e1  = t1 - t0;
    const Vec3d e2  = t2 - t0;
    const Vec3d pvec = cross(dir, e2);
    const f64 det = dot(e1, pvec);
    const f64 scale = length(dir) * length(cross(e1, e2));
    if (!(scale > 0.0) || std::abs(det) <= 1e-13 * scale) return false;

    const f64 invDet = 1.0 / det;
    const Vec3d tvec = s0 - t0;
    const f64 u = dot(tvec, pvec) * invDet;
    if (u < -1e-11 || u > 1.0 + 1e-11) return false;

    const Vec3d qvec = cross(tvec, e1);
    const f64 v = dot(dir, qvec) * invDet;
    if (v < -1e-11 || (u + v) > 1.0 + 1e-11) return false;

    const f64 t = dot(e2, qvec) * invDet;
    if (t < -1e-11 || t > 1.0 + 1e-11) return false;

    const f64 tc = std::clamp(t, 0.0, 1.0);
    outPoint = s0 + dir * tc;
    return true;
}

bool segmentIntersectsTriangleWorld(const Vec3d& s0, const Vec3d& s1,
                                    const Vec3d& t0, const Vec3d& t1, const Vec3d& t2,
                                    Vec3d& outPoint) {
    const Vec3d d0 = s0 - t0, d1 = s1 - t0, d2 = t1 - t0, d3 = t2 - t0;
    const f64 scale = std::max({
        std::abs(d0.x), std::abs(d0.y), std::abs(d0.z),
        std::abs(d1.x), std::abs(d1.y), std::abs(d1.z),
        std::abs(d2.x), std::abs(d2.y), std::abs(d2.z),
        std::abs(d3.x), std::abs(d3.y), std::abs(d3.z)
    });
    if (!(scale > 0.0) || !std::isfinite(scale)) return false;
    const f64 invS = 1.0 / scale;
    Vec3d normHit{};
    if (!segmentIntersectsTriangle(d0 * invS, d1 * invS, {0.0, 0.0, 0.0}, d2 * invS, d3 * invS, normHit)) {
        return false;
    }
    outPoint = t0 + normHit * scale;
    return true;
}

inline f64 len2(const Vec2d& v) { return std::hypot(v.x, v.y); }

bool pointInTriangle2D(const Vec2d& p, const Vec2d& a, const Vec2d& b, const Vec2d& c) {
    const Vec2d ab = b - a;
    const Vec2d bc = c - b;
    const Vec2d ca = a - c;
    const f64 area2 = std::abs(cross2(ab, c - a));
    const f64 edgeScale = std::max({len2(ab), len2(bc), len2(ca)});
    if (!(area2 > 1e-24 * edgeScale * edgeScale)) return false;
    const f64 d1 = cross2(ab, p - a);
    const f64 d2 = cross2(bc, p - b);
    const f64 d3 = cross2(ca, p - c);
    const f64 tol = 1e-12 * std::max({
        area2,
        len2(ab) * len2(p - a),
        len2(bc) * len2(p - b),
        len2(ca) * len2(p - c)
    });
    const bool hasNeg = (d1 < -tol) || (d2 < -tol) || (d3 < -tol);
    const bool hasPos = (d1 > tol) || (d2 > tol) || (d3 > tol);
    return !(hasNeg && hasPos);
}

bool segmentsIntersect2D(const Vec2d& a0, const Vec2d& a1, const Vec2d& b0, const Vec2d& b1, f64& outT) {
    const Vec2d r = a1 - a0;
    const Vec2d s = b1 - b0;
    const f64 rLen = len2(r);
    const f64 sLen = len2(s);
    const f64 denom = cross2(r, s);
    if (!(rLen > 0.0 && sLen > 0.0) || std::abs(denom) <= 1e-13 * rLen * sLen) return false;
    const Vec2d qp = b0 - a0;
    const f64 t = cross2(qp, s) / denom;
    const f64 u = cross2(qp, r) / denom;
    if (t >= -1e-11 && t <= 1.0 + 1e-11 && u >= -1e-11 && u <= 1.0 + 1e-11) {
        outT = std::clamp(t, 0.0, 1.0);
        return true;
    }
    return false;
}

bool coplanarTrianglesIntersect(const Vec3d a[3], const Vec3d b[3], const Vec3d& normal, Vec3d& outPoint) {
    const f64 ax = std::abs(normal.x), ay = std::abs(normal.y), az = std::abs(normal.z);
    int c0 = 0, c1 = 1;
    if (ax >= ay && ax >= az) { c0 = 1; c1 = 2; }
    else if (ay >= ax && ay >= az) { c0 = 0; c1 = 2; }
    auto proj = [&](const Vec3d& p) -> Vec2d {
        const f64 v[3] = {p.x, p.y, p.z};
        return {v[c0], v[c1]};
    };
    const Vec2d pa[3] = {proj(a[0]), proj(a[1]), proj(a[2])};
    const Vec2d pb[3] = {proj(b[0]), proj(b[1]), proj(b[2])};

    for (int i = 0; i < 3; ++i) {
        if (pointInTriangle2D(pa[i], pb[0], pb[1], pb[2])) {
            outPoint = a[i];
            return true;
        }
        if (pointInTriangle2D(pb[i], pa[0], pa[1], pa[2])) {
            outPoint = b[i];
            return true;
        }
    }
    for (int i = 0; i < 3; ++i) {
        const int i2 = (i + 1) % 3;
        for (int j = 0; j < 3; ++j) {
            const int j2 = (j + 1) % 3;
            f64 t = 0.0;
            if (segmentsIntersect2D(pa[i], pa[i2], pb[j], pb[j2], t)) {
                outPoint = a[i] + (a[i2] - a[i]) * t;
                return true;
            }
        }
    }
    return false;
}

bool trianglesIntersect(const Vec3d a[3], const Vec3d b[3], Vec3d& outPoint) {
    // Check 6 edge-vs-triangle piercings.
    for (int i = 0; i < 3; ++i) {
        if (segmentIntersectsTriangle(a[i], a[(i + 1) % 3], b[0], b[1], b[2], outPoint)) return true;
    }
    for (int j = 0; j < 3; ++j) {
        if (segmentIntersectsTriangle(b[j], b[(j + 1) % 3], a[0], a[1], a[2], outPoint)) return true;
    }
    // Check coplanar overlap with scale-relative plane distance threshold (no false hits on parallel gaps).
    const Vec3d na = cross(a[1] - a[0], a[2] - a[0]);
    const f64 naLen = length(na);
    const f64 maxEdgeA = std::max({length(a[1] - a[0]), length(a[2] - a[0]), length(a[2] - a[1])});
    if (maxEdgeA > 0.0 && naLen > 1e-13 * maxEdgeA * maxEdgeA) {
        const Vec3d n = na * (1.0 / naLen);
        const f64 planeTol = 1e-13 * std::max(maxEdgeA, 1e-30);
        const f64 d0 = std::abs(dot(b[0] - a[0], n));
        const f64 d1 = std::abs(dot(b[1] - a[0], n));
        const f64 d2 = std::abs(dot(b[2] - a[0], n));
        if (d0 <= planeTol && d1 <= planeTol && d2 <= planeTol) {
            if (coplanarTrianglesIntersect(a, b, n, outPoint)) return true;
        }
    }
    return false;
}

inline bool isFiniteVec3(const Vec3d& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

// Flat AABB-BVH over triangles of one mesh or the root boxes of an entire set.
struct TriBvh {
    size_t ordinal = 0;
    static constexpr u32 kLeafMax = 4u;

    struct Node {
        Box3d box;
        u32   left  = 0; // Child node index if count == 0, else first perm index
        u32   right = 0; // Right child node index if count == 0
        u32   count = 0; // > 0 means leaf
    };

    const ClearanceMesh* mesh = nullptr;
    std::vector<Node>    nodes;
    std::vector<u32>     triOrder;
    std::vector<Box3d>   triBoxes;
    Box3d                rootBox;

    // Build only exact root bounds for instances until the pair queue needs
    // their triangle hierarchy. Nearest and sweep then share the same tree.
    bool build(const ClearanceMesh& m, bool boundsOnly = false) {
        mesh = &m;
        const u32 triCount = static_cast<u32>(m.packedIndices.size() / (3 * sizeof(u32)));
        nodes.clear();
        triOrder.clear();
        triBoxes.clear();
        rootBox = Box3d{};
        if (!triCount) return false;
        if (!boundsOnly) {
            triOrder.resize(triCount);
            triBoxes.resize(triCount);
        }

        const u32 vCount = static_cast<u32>(m.vertices.size());
        u32 validCount = 0u;
        for (u32 t = 0; t < triCount; ++t) {
            const u32 i0 = m.index(t * 3u + 0u);
            const u32 i1 = m.index(t * 3u + 1u);
            const u32 i2 = m.index(t * 3u + 2u);
            if (i0 >= vCount || i1 >= vCount || i2 >= vCount) continue;
            const Vec3d& p0 = m.vertices[i0];
            const Vec3d& p1 = m.vertices[i1];
            const Vec3d& p2 = m.vertices[i2];
            if (!isFiniteVec3(p0) || !isFiniteVec3(p1) || !isFiniteVec3(p2)) continue;
            if (boundsOnly) {
                rootBox.expand(p0); rootBox.expand(p1); rootBox.expand(p2);
                continue;
            }
            Box3d b;
            b.expand(p0);
            b.expand(p1);
            b.expand(p2);
            triBoxes[t] = b;
            triOrder[validCount++] = t;
        }
        if (boundsOnly) return rootBox.mn.x <= rootBox.mx.x;
        triOrder.resize(validCount);
        partition();
        return validCount != 0;
    }

    const TriBvh& detail() {
        if (nodes.empty()) build(*mesh);
        return *this;
    }

    void partition() {
        const auto validCount = static_cast<u32>(triOrder.size());
        if (!validCount) return;
        if (validCount <= kLeafMax) {
            for (u32 i : triOrder) rootBox.expand(triBoxes[i]);
            nodes.push_back({rootBox, 0u, 0u, validCount});
            return;
        }
        std::vector<Vec3d> centroids(triBoxes.size());
        for (u32 i : triOrder) centroids[i] = (triBoxes[i].mn + triBoxes[i].mx) * 0.5;
        nodes.reserve(validCount);
        buildRec(0u, validCount, centroids);
        rootBox = nodes.front().box;
    }

    u32 buildRec(u32 start, u32 count, const std::vector<Vec3d>& centroids) {
        const u32 nodeIdx = static_cast<u32>(nodes.size());
        nodes.push_back(Node{});

        Box3d bounds;
        Box3d cBounds;
        for (u32 i = start; i < start + count; ++i) {
            const u32 tid = triOrder[i];
            bounds.expand(triBoxes[tid]);
            cBounds.expand(centroids[tid]);
        }
        nodes[nodeIdx].box = bounds;

        if (count <= kLeafMax) {
            nodes[nodeIdx].left = start;
            nodes[nodeIdx].count = count;
            return nodeIdx;
        }

        const Vec3d ext = cBounds.mx - cBounds.mn;
        int axis = 0;
        if (ext.y > ext.x && ext.y >= ext.z) axis = 1;
        else if (ext.z > ext.x && ext.z > ext.y) axis = 2;

        const f64 maxExt = axis == 0 ? ext.x : (axis == 1 ? ext.y : ext.z);
        u32 mid = start + count / 2u;
        if (maxExt > 0.0) {
            const f64 splitVal = axis == 0
                ? 0.5 * (cBounds.mn.x + cBounds.mx.x)
                : (axis == 1 ? 0.5 * (cBounds.mn.y + cBounds.mx.y) : 0.5 * (cBounds.mn.z + cBounds.mx.z));
            auto it = std::partition(triOrder.begin() + start, triOrder.begin() + start + count,
                [&](u32 tid) {
                    const Vec3d& c = centroids[tid];
                    const f64 v = axis == 0 ? c.x : (axis == 1 ? c.y : c.z);
                    return v < splitVal;
                });
            const u32 splitIdx = static_cast<u32>(it - triOrder.begin());
            // Bound the recursion by actual progress even with extreme outliers.
            // A median split keeps both children useful for the next query.
            const auto quarter = (count + 3u) / 4u;
            if (splitIdx - start >= quarter && start + count - splitIdx >= quarter) {
                mid = splitIdx;
            } else {
                auto coord = [&](u32 tid) {
                    const auto& c = centroids[tid];
                    return axis == 0 ? c.x : axis == 1 ? c.y : c.z;
                };
                std::nth_element(triOrder.begin() + start, triOrder.begin() + mid,
                                 triOrder.begin() + start + count,
                                 [&](u32 a, u32 b) { return coord(a) < coord(b); });
            }
        }

        const u32 leftChild  = buildRec(start, mid - start, centroids);
        const u32 rightChild = buildRec(mid, start + count - mid, centroids);
        nodes[nodeIdx].left  = leftChild;
        nodes[nodeIdx].right = rightChild;
        nodes[nodeIdx].count = 0u;
        return nodeIdx;
    }

    bool empty() const { return nodes.empty(); }
};

struct NodePairItem {
    f64 dist;
    u32 nodeA;
    u32 nodeB;
    bool operator>(const NodePairItem& o) const { return dist > o.dist; }
};

// Exact minimum distance over s in [0, 1] between translating triangle A + s*delta and static triangle B:
// min_{s in [0, 1]} dist(A + s*delta, B) == dist(Prism(A, delta), B).
f64 sweptTriTriDistance(const Vec3d& a0, const Vec3d& a1, const Vec3d& a2,
                        const Vec3d& delta,
                        const Vec3d& b0, const Vec3d& b1, const Vec3d& b2,
                        f64 earlyExitThresh, bool earlyExit) {
    if (delta.x == 0.0 && delta.y == 0.0 && delta.z == 0.0) {
        const ClosestPointsResult r0 = triangleTriangleDistance(a0, a1, a2, b0, b1, b2);
        return r0.valid ? r0.distance : kInf;
    }
    // Check if b0 lies strictly inside the swept triangular prism (then B intersects Prism).
    Vec3d insideHit{};
    if (segmentIntersectsTriangleWorld(b0, b0 - delta, a0, a1, a2, insideHit)) {
        return 0.0;
    }
    const Vec3d p0 = a0 + delta;
    const Vec3d p1 = a1 + delta;
    const Vec3d p2 = a2 + delta;
    const Vec3d faces[8][3] = {
        {a0, a1, a2},
        {p0, p1, p2},
        {a0, a1, p1}, {a0, p1, p0},
        {a1, a2, p2}, {a1, p2, p1},
        {a2, a0, p0}, {a2, p0, p2}
    };
    f64 best = kInf;
    for (int f = 0; f < 8; ++f) {
        const ClosestPointsResult r = triangleTriangleDistance(faces[f][0], faces[f][1], faces[f][2], b0, b1, b2);
        if (!r.valid) continue;
        if (r.intersecting || r.distance == 0.0) return 0.0;
        if (r.distance < best) {
            best = r.distance;
            if (earlyExit && best <= earlyExitThresh) return best;
        }
    }
    return best;
}

// A nearest-point query and a translating prism query share the same
// ordered node traversal. Only a point query needs triangle witnesses.
f64 walkBvhPair(const TriBvh& bvhA, const TriBvh& bvhB, Vec3d shift0,
                f64 upperBoundDist, ClosestPointsResult* nearest,
                Vec3d shift1 = {}, Vec3d delta = {}, bool earlyExitAtBound = false) {
    if (bvhA.empty() || bvhB.empty()) return kInf;
    auto sweptBox = [&](const Box3d& bx) -> Box3d {
        Box3d sb = bx.shifted(shift0);
        if (!nearest) sb.expand(bx.shifted(shift1));
        return sb;
    };

    const f64 limit = earlyExitAtBound ? std::nextafter(upperBoundDist, kInf) : upperBoundDist;
    const f64 rootD = boxBoxDist(sweptBox(bvhA.rootBox), bvhB.rootBox);
    if (rootD >= limit) return kInf;

    f64 bestDist = limit;
    std::priority_queue<NodePairItem, std::vector<NodePairItem>, std::greater<NodePairItem>> pq;
    pq.push({rootD, 0u, 0u});

    const ClearanceMesh& mA = *bvhA.mesh;
    const ClearanceMesh& mB = *bvhB.mesh;

    while (!pq.empty()) {
        const NodePairItem cur = pq.top();
        pq.pop();
        if (cur.dist >= bestDist) break;

        const TriBvh::Node& nA = bvhA.nodes[cur.nodeA];
        const TriBvh::Node& nB = bvhB.nodes[cur.nodeB];
        const bool leafA = (nA.count > 0u);
        const bool leafB = (nB.count > 0u);

        if (leafA && leafB) {
            for (u32 ia = nA.left; ia < nA.left + nA.count; ++ia) {
                const u32 tA = bvhA.triOrder[ia];
                const Box3d tbA = sweptBox(bvhA.triBoxes[tA]);
                const Vec3d a0 = mA.vertices[mA.index(tA * 3u + 0u)] + shift0;
                const Vec3d a1 = mA.vertices[mA.index(tA * 3u + 1u)] + shift0;
                const Vec3d a2 = mA.vertices[mA.index(tA * 3u + 2u)] + shift0;

                for (u32 ib = nB.left; ib < nB.left + nB.count; ++ib) {
                    const u32 tB = bvhB.triOrder[ib];
                    if (boxBoxDist(tbA, bvhB.triBoxes[tB]) >= bestDist) continue;

                    const Vec3d& b0 = mB.vertices[mB.index(tB * 3u + 0u)];
                    const Vec3d& b1 = mB.vertices[mB.index(tB * 3u + 1u)];
                    const Vec3d& b2 = mB.vertices[mB.index(tB * 3u + 2u)];

                    if (nearest) {
                        auto res = triangleTriangleDistance(a0, a1, a2, b0, b1, b2);
                        if (!res.valid || (nearest->valid && res.distance >= bestDist)) continue;
                        *nearest = std::move(res);
                        if (nearest->intersecting) nearest->distance = 0.0;
                        bestDist = nearest->distance;
                    } else {
                        const f64 d = sweptTriTriDistance(a0, a1, a2, delta, b0, b1, b2, upperBoundDist, earlyExitAtBound);
                        if (d >= bestDist) continue;
                        bestDist = d;
                    }
                    if (bestDist == 0.0 || (earlyExitAtBound && bestDist <= upperBoundDist)) return bestDist;
                }
            }
            continue;
        }

        const bool splitA = !leafA && (leafB || nA.box.extentMax() >= nB.box.extentMax());
        if (splitA) {
            const u32 c0 = nA.left;
            const u32 c1 = nA.right;
            const f64 d0 = boxBoxDist(sweptBox(bvhA.nodes[c0].box), nB.box);
            const f64 d1 = boxBoxDist(sweptBox(bvhA.nodes[c1].box), nB.box);
            if (d0 < bestDist) pq.push({d0, c0, cur.nodeB});
            if (d1 < bestDist) pq.push({d1, c1, cur.nodeB});
        } else {
            const u32 c0 = nB.left;
            const u32 c1 = nB.right;
            const Box3d boxA = sweptBox(nA.box);
            const f64 d0 = boxBoxDist(boxA, bvhB.nodes[c0].box);
            const f64 d1 = boxBoxDist(boxA, bvhB.nodes[c1].box);
            if (d0 < bestDist) pq.push({d0, cur.nodeA, c0});
            if (d1 < bestDist) pq.push({d1, cur.nodeA, c1});
        }
    }
    return bestDist;
}

ClosestPointsResult bvhPairDistance(const TriBvh& a, const TriBvh& b, Vec3d shift, f64 limit) {
    ClosestPointsResult best;
    walkBvhPair(a, b, shift, limit, &best);
    if (best.valid) {
        best.occurrenceA = a.ordinal;
        best.occurrenceB = b.ordinal;
    }
    return best;
}

f64 bvhPairSweptMinDist(const TriBvh& a, const TriBvh& b, Vec3d dir, f64 t0, f64 t1,
                        f64 limit, bool earlyExitAtBound) {
    if (t0 > t1) std::swap(t0, t1);
    // Opposite finite endpoints can have an infinite span. Split at zero
    // before multiplying it by a direction with zero components.
    if (!std::isfinite(t1 - t0)) {
        const auto left = walkBvhPair(a, b, dir * t0, limit, nullptr, {}, dir * -t0, earlyExitAtBound);
        if (earlyExitAtBound && left <= limit) return left;
        return std::min(left, walkBvhPair(a, b, {}, limit, nullptr, dir * t1, dir * t1, earlyExitAtBound));
    }
    return walkBvhPair(a, b, dir * t0, limit, nullptr, dir * t1, dir * (t1 - t0), earlyExitAtBound);
}

} // namespace

struct SurfaceProjector::Index {
    std::span<const Vec3f> vertices;
    std::span<const Vec3d> vertices64;
    std::span<const u32> indices;
    TriBvh tree;
    std::vector<Vec3d> local;
    bool mirror = false;
    std::vector<u32> stack;
    Vec3d point(size_t corner) const {
        if (!local.empty()) return local[indices[corner]];
        if (!vertices64.empty()) return vertices64[indices[corner]];
        const auto v = vertices[indices[corner]];
        return {v.x, v.y, v.z};
    }

    template<class AllowFace>
    u32 nearestWhere(Vec3d p, Vec3d& weights, Vec3d* closest, AllowFace&& allow) {
        if (tree.empty() || !isFiniteVec3(p)) return kInvalidU32;
        auto& queue = stack;
        queue.clear();
        const auto distance = [&](const Box3d& b) {
            return distSq(p, {std::clamp(p.x, b.mn.x, b.mx.x), std::clamp(p.y, b.mn.y, b.mx.y),
                              std::clamp(p.z, b.mn.z, b.mx.z)});
        };
        u32 face = kInvalidU32;
        f64 best = kInf;
        queue.push_back(0);
        while (!queue.empty()) {
            const auto& node = tree.nodes[queue.back()];
            queue.pop_back();
            if (distance(node.box) > best) continue;
            if (node.count == 0) {
                const f64 dl = distance(tree.nodes[node.left].box), dr = distance(tree.nodes[node.right].box);
                if (std::max(dl, dr) <= best) queue.push_back(dl <= dr ? node.right : node.left);
                if (std::min(dl, dr) <= best) queue.push_back(dl <= dr ? node.left : node.right);
                continue;
            }
            for (u32 j = 0; j < node.count; ++j) {
                const auto f = tree.triOrder[node.left + j];
                if (!allow(f) || distance(tree.triBoxes[f]) > best) continue;
                const size_t c = size_t(f) * 3;
                Vec3d bary;
                const auto q = closestPointOnTriangle(p, point(c), point(c + 1), point(c + 2), &bary);
                const auto d = distSq(p, q);
                if (d < best || (d == best && f < face)) {
                    best = d;
                    face = f;
                    weights = bary;
                    if (closest) *closest = q;
                }
            }
        }
        return face;
    }
};

SurfaceProjector::SurfaceProjector() = default;
SurfaceProjector::~SurfaceProjector() = default;
SurfaceProjector::SurfaceProjector(SurfaceProjector&&) noexcept = default;

bool SurfaceProjector::build(std::span<const Vec3f> vertices, std::span<const u32> indices,
                             const Mat4d* toLocal) {
    index_.reset();
    if (indices.empty() || indices.size() > UINT32_MAX || indices.size() % 3) return false;
    auto src = std::make_unique<Index>();
    src->vertices = vertices;
    src->indices = indices;
    auto& tree = src->tree;
    const u32 n = static_cast<u32>(indices.size() / 3);
    ExpansionBudget heap{ExpansionBudget::remainingBytes()};
    if (!heap.reserve(tree.triBoxes, n) || !heap.reserve(tree.triOrder, n) ||
        !heap.reserve(tree.nodes, n) || !heap.take(u64(n) * sizeof(Vec3d))) return false;
    if (toLocal) {
        if (!heap.reserve(src->local, vertices.size())) return false;
        for (auto v : vertices) src->local.push_back(toLocal->transformPoint({v.x, v.y, v.z}));
        src->mirror = toLocal->determinant3x3() < 0.;
    }
    for (u32 f = 0; f < n; ++f) {
        auto& box = tree.triBoxes.emplace_back();
        for (size_t k = 0; k < 3; ++k) {
            const size_t c = size_t(f) * 3 + k;
            if (indices[c] >= vertices.size()) return false;
            const auto p = src->point(c);
            if (!isFiniteVec3(p)) return false;
            box.expand(p);
        }
        if (toLocal) {
            const size_t c = size_t(f) * 3;
            const auto a = src->point(c);
            const auto normal = cross(src->point(c + 1) - a, src->point(c + 2) - a);
            if (!(dot(normal, normal) > 0)) continue;
        }
        tree.triOrder.push_back(f);
    }
    tree.partition();
    index_ = std::move(src);
    return true;
}

bool SurfaceProjector::build(std::span<const Vec3d> vertices, std::span<const u32> indices) {
    index_.reset();
    if (indices.empty() || indices.size() > UINT32_MAX || indices.size() % 3) return false;
    auto src = std::make_unique<Index>();
    src->vertices64 = vertices;
    src->indices = indices;
    auto& tree = src->tree;
    const u32 n = static_cast<u32>(indices.size() / 3);
    ExpansionBudget heap{ExpansionBudget::remainingBytes()};
    if (!heap.reserve(tree.triBoxes, n) || !heap.reserve(tree.triOrder, n) ||
        !heap.reserve(tree.nodes, n) || !heap.take(u64(n) * sizeof(Vec3d))) return false;
    for (u32 f = 0; f < n; ++f) {
        auto& box = tree.triBoxes.emplace_back();
        for (size_t k = 0; k < 3; ++k) {
            const size_t c = size_t(f) * 3 + k;
            if (indices[c] >= vertices.size()) return false;
            const auto p = vertices[indices[c]];
            if (!isFiniteVec3(p)) return false;
            box.expand(p);
        }
        tree.triOrder.push_back(f);
    }
    tree.partition();
    index_ = std::move(src);
    return true;
}

u32 SurfaceProjector::nearest(Vec3d p, Vec3d& weights, Vec3d* closest) {
    if (!index_) return kInvalidU32;
    return index_->nearestWhere(p, weights, closest, [](u32) { return true; });
}

bool SurfaceProjector::resolveContact(Vec3d& p, f64 margin) {
    if (!index_ || index_->tree.empty()) return false;
    const auto& bounds = index_->tree.rootBox;
    if (p.x < bounds.mn.x - margin || p.x > bounds.mx.x + margin ||
        p.y < bounds.mn.y - margin || p.y > bounds.mx.y + margin ||
        p.z < bounds.mn.z - margin || p.z > bounds.mx.z + margin) return false;
    Vec3d weights, contact;
    const auto face = nearest(p, weights, &contact);
    if (face == kInvalidU32) return false;
    const size_t c = size_t(face) * 3;
    const auto a = index_->point(c);
    auto normal = cross(index_->point(c + 1) - a, index_->point(c + 2) - a);
    const auto l = length(normal);
    if (!(l > 0)) return false;
    normal = normal * ((index_->mirror ? -1. : 1.) / l);
    const auto delta = p - contact;
    if (dot(delta, normal) >= margin || dot(delta, delta) >= 16. * margin * margin) return false;
    p = contact + normal * margin;
    return true;
}

bool groupParts(std::span<PartRow> rows) {
    if (rows.size() >= kInvalidU32) return false;
    std::vector<u32> pending(rows.size()), order;
    order.reserve(rows.size());
    for (auto& row : rows) {
        row.flags &= (PartRow::Visible | PartRow::ReducedLod);
        if (row.roots[0] != kInvalidU32) row.flags |= PartRow::From;
        if (row.roots[1] != kInvalidU32) row.flags |= PartRow::To;
        if (row.parent == kInvalidU32) continue;
        if (row.parent >= rows.size()) return false;
        ++pending[row.parent];
    }
    for (u32 i = 0; i < rows.size(); ++i) if (!pending[i]) order.push_back(i);
    for (size_t i = 0; i < order.size(); ++i) {
        const auto& child = rows[order[i]];
        if (child.parent == kInvalidU32) continue;
        rows[child.parent].flags |= child.flags & PartRow::Visible;
        if (!--pending[child.parent]) order.push_back(child.parent);
    }
    if (order.size() != rows.size()) return false;
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        auto& child = rows[*it];
        if (child.parent == kInvalidU32) continue;
        const auto& parent = rows[child.parent];
        child.flags |= parent.flags & (PartRow::From | PartRow::To);
        // A root uses hidden occurrences only when its entire subtree is
        // hidden. Explicitly requesting a hidden child still includes it.
        if ((child.flags ^ parent.flags) & PartRow::Visible) continue;
        for (u32 side : {0u, 1u}) child.roots[side] = std::min(child.roots[side], parent.roots[side]);
    }
    for (auto& row : rows) {
        if ((row.flags & PartRow::ReducedLod) && (row.flags & (PartRow::From | PartRow::To))) {
            row.flags |= PartRow::NeedsFullLod;
        }
    }
    return true;
}

QueryPlanStatus planClearanceQuery(const ClearanceQueryOptions& in,
                                   ClearanceQueryPlan& out,
                                   std::string* outError) {
    out = {};
    if (in.sameSingleton && !in.excludeSelf) {
        if (outError) *outError = "Choose two different parts";
        return QueryPlanStatus::InvalidArgument;
    }

    QueryMode mode = in.mode;
    if (mode == QueryMode::Unset) {
        mode = in.hasDirection ? QueryMode::All : QueryMode::Closest;
    }
    const bool wantSweep = in.hasSweep || mode == QueryMode::Swept;
    if (wantSweep && !in.hasSweep) {
        if (outError) *outError = "sweep object with min and max is required for mode:\"swept\"";
        return QueryPlanStatus::InvalidArgument;
    }
    if (in.hasSweep && (!std::isfinite(in.travelMin) || !std::isfinite(in.travelMax))) {
        if (outError) *outError = "sweep.min and sweep.max must be finite numbers (mm)";
        return QueryPlanStatus::InvalidArgument;
    }
    if (in.maxContacts == 0u || in.maxContacts > kMaxSweptContacts) {
        if (outError) *outError = "sweep.maxContacts must be an integer between 1 and 10000";
        return QueryPlanStatus::InvalidArgument;
    }
    if (in.hasDeviationTolerance && (!std::isfinite(in.deviationTolerance) || in.deviationTolerance < 0.0)) {
        if (outError) *outError = "deviationTolerance must be a finite number >= 0 (mm)";
        return QueryPlanStatus::InvalidArgument;
    }
    if (mode == QueryMode::Projection && !in.hasDirection) {
        if (outError) *outError = "direction is required for projection or swept clearance";
        return QueryPlanStatus::InvalidArgument;
    }
    if (wantSweep && !in.hasDirection && !in.hasSweepDirection) {
        if (outError) *outError = "direction is required for projection or swept clearance";
        return QueryPlanStatus::InvalidArgument;
    }
    if (!in.hasDirection && mode == QueryMode::All) {
        mode = QueryMode::Closest;
    }

    Vec3d projUnit{1.0, 0.0, 0.0};
    if (in.hasDirection) {
        projUnit = in.direction;
        if (!normalizeDirection(projUnit)) {
            if (outError) *outError = "Direction must be nonzero and finite";
            return QueryPlanStatus::InvalidArgument;
        }
    }
    Vec3d sweepUnit = projUnit;
    if (in.hasSweepDirection) {
        sweepUnit = in.sweepDirection;
        if (!normalizeDirection(sweepUnit)) {
            if (outError) *outError = "Sweep direction must be nonzero and finite";
            return QueryPlanStatus::InvalidArgument;
        }
    }

    out.resolvedMode          = mode;
    out.hasDirection          = in.hasDirection;
    out.hasSweepDirection     = in.hasSweepDirection;
    out.wantSweep             = wantSweep;
    out.needSurfaces          = (mode != QueryMode::Projection) || wantSweep;
    out.hasDeviationTolerance = in.hasDeviationTolerance;
    out.deviationTolerance    = in.hasDeviationTolerance ? in.deviationTolerance : 0.0;
    out.projectionDirection   = projUnit;
    out.direction             = sweepUnit;
    out.projectionMat         = in.hasDirection ? projectionFrame(projUnit) : Mat4d::identity();
    out.travelMin             = in.hasSweep ? in.travelMin : 0.0;
    out.travelMax             = in.hasSweep ? in.travelMax : 0.0;
    out.clearanceMargin       = std::isfinite(in.clearanceMargin) ? std::max(0.0, in.clearanceMargin) : 0.0;
    out.tolerance             = (std::isfinite(in.tolerance) && in.tolerance > 0.0) ? in.tolerance : 1e-4;
    out.excludeSelf           = in.excludeSelf;
    out.maxContacts           = in.maxContacts;

    for (const auto& s : in.excludedIds)
        if (!s.empty()) out.excludedIds.insert(s);
    auto addPair = [&](const std::string& a, const std::string& b) {
        if (a.empty() || b.empty()) return;
        out.excludedPairs.insert((a <= b) ? (a + "|" + b) : (b + "|" + a));
    };
    for (const auto& [a, b] : in.excludedPairTuples) addPair(a, b);
    for (const auto& raw : in.excludedPairRaw) {
        const size_t bar = raw.find('|');
        if (bar != std::string::npos && bar > 0u && bar + 1u < raw.size()) {
            addPair(raw.substr(0u, bar), raw.substr(bar + 1u));
        } else if (!raw.empty()) {
            out.excludedPairs.insert(raw);
        }
    }
    return QueryPlanStatus::Ok;
}

void projectControlBox(Vec3d unitDir,
                       const Mat4d& worldMm,
                       Vec3d localMin,
                       Vec3d localMax,
                       ProjectionInterval& inOut) {
    if (!isFiniteVec3(unitDir) || !isFiniteVec3(localMin) || !isFiniteVec3(localMax)) return;
    if (localMin.x > localMax.x || localMin.y > localMax.y || localMin.z > localMax.z) return;
    // Exact 8-corner slab projection along unitDir in world millimetres.
    const Vec3d origin = worldMm.transformPoint(localMin);
    const Vec3d dx = {
        worldMm.m[0] * (localMax.x - localMin.x),
        worldMm.m[1] * (localMax.x - localMin.x),
        worldMm.m[2] * (localMax.x - localMin.x)
    };
    const Vec3d dy = {
        worldMm.m[4] * (localMax.y - localMin.y),
        worldMm.m[5] * (localMax.y - localMin.y),
        worldMm.m[6] * (localMax.y - localMin.y)
    };
    const Vec3d dz = {
        worldMm.m[8]  * (localMax.z - localMin.z),
        worldMm.m[9]  * (localMax.z - localMin.z),
        worldMm.m[10] * (localMax.z - localMin.z)
    };
    for (int mask = 0; mask < 8; ++mask) {
        Vec3d p = origin;
        if (mask & 1) p = p + dx;
        if (mask & 2) p = p + dy;
        if (mask & 4) p = p + dz;
        inOut.include(dot(p, unitDir));
    }
}

bool normalizeDirection(Vec3d& d) {
    if (!isFiniteVec3(d)) return false;
    f64 len = safeNorm3(d.x, d.y, d.z);
    if (!std::isnormal(len)) {
        const f64 scale = std::max({std::abs(d.x), std::abs(d.y), std::abs(d.z)});
        if (scale == 0.0) return false;
        d = {d.x / scale, d.y / scale, d.z / scale};
        len = length(d);
    }
    d = d * (1.0 / len);
    return true;
}

Mat4d projectionFrame(Vec3d unit) {
    auto m = Mat4d::identity();
    m.m[0] = unit.x; m.m[4] = unit.y; m.m[8] = unit.z;
    return m;
}

bool selectProjectionCopies(std::span<ProjectionCopy> copies) {
    if (copies.size() > kInvalidU32) return false;
    for (size_t i = 0; i < copies.size(); ++i) {
        const auto& c = copies[i];
        if (!isFiniteVec3(c.row) || !std::isfinite(c.shift) ||
            (c.previous != kInvalidU32 && c.previous >= i)) return false;
    }
    // Equal rows on one source have the same interval up to translation.
    // Carry its two extreme indices forward and retire each consumed pair.
    for (u32 i = 0; i < copies.size(); ++i) {
        auto& c = copies[i];
        const auto prev = std::exchange(c.previous, i);
        c.keep = i;
        if (prev == kInvalidU32) continue;
        auto& p = copies[prev];
        if (p.previous == kInvalidU32 || std::memcmp(&c.row, &p.row, sizeof(c.row))) continue;
        if (copies[p.previous].shift <= c.shift) c.previous = p.previous;
        if (copies[p.keep].shift >= c.shift) c.keep = p.keep;
        p.previous = kInvalidU32;
    }
    // A live pair only refers to its own or earlier rows.
    for (auto& c : copies) {
        const auto hi = std::exchange(c.keep, 0u);
        if (c.previous != kInvalidU32) copies[c.previous].keep = copies[hi].keep = 1;
    }
    return true;
}

void ProjectionInterval::include(f64 value) {
    min = std::min(min, value);
    max = std::max(max, value);
}

void ProjectionInterval::project(std::span<const Vec3d> worldMm, Vec3d unit) {
    for (const auto& point : worldMm) include(dot(point, unit));
}

ProjectedGap measureProjection(ProjectionInterval from, ProjectionInterval to) {
    const f64 gap = to.min - from.max;
    return {gap, from.min - to.max, std::max(0.0, std::min(from.max, to.max) - std::max(from.min, to.min)),
            gap * 0.001, to.min < from.max && from.min < to.max};
}

u32 ClearanceMesh::index(size_t i) const {
    u32 value;
    std::memcpy(&value, packedIndices.data() + i * sizeof(value), sizeof(value));
    return value;
}

ClearanceMesh buildClearanceMesh(std::string id,
                                 const void* positions,
                                 u32 vertexCount,
                                 const void* indices,
                                 u32 indexCount,
                                 const Mat4d& worldMatrix,
                                 f64 coordScale) {
    ClearanceMesh out;
    out.id = std::move(id);
    if (!positions || !indices || vertexCount == 0u || indexCount < 3u) return out;
    // Positions and borrowed indices can be byte aligned after odd-length IDs.
    out.vertices.resize(vertexCount);
    for (size_t i = 0; i < vertexCount; ++i) {
        f32 p[3];
        std::memcpy(p, static_cast<const u8*>(positions) + i * sizeof(p), sizeof(p));
        out.vertices[i] = worldMatrix.transformPoint({p[0], p[1], p[2]}) * coordScale;
    }
    indexCount -= indexCount % 3u;
    out.packedIndices = {static_cast<const u8*>(indices), indexCount * sizeof(u32)};
    return out;
}

ClosestPointsResult triangleTriangleDistance(const Vec3d& a0, const Vec3d& a1, const Vec3d& a2,
                                             const Vec3d& b0, const Vec3d& b1, const Vec3d& b2) {
    ClosestPointsResult out{};
    if (!isFiniteVec3(a0) || !isFiniteVec3(a1) || !isFiniteVec3(a2) ||
        !isFiniteVec3(b0) || !isFiniteVec3(b1) || !isFiniteVec3(b2)) {
        return out;
    }
    const Vec3d rawA[3] = {a0, a1, a2};
    const Vec3d rawB[3] = {b0, b1, b2};
    const Vec3d origin = a0;

    Vec3d da[3], db[3];
    f64 scale = 0.0;
    for (int i = 0; i < 3; ++i) {
        da[i] = rawA[i] - origin;
        db[i] = rawB[i] - origin;
        scale = std::max({scale, std::abs(da[i].x), std::abs(da[i].y), std::abs(da[i].z),
                          std::abs(db[i].x), std::abs(db[i].y), std::abs(db[i].z)});
    }
    if (!std::isfinite(scale)) return out;
    out.valid = true;
    if (scale == 0.0) {
        out.intersecting = true;
        out.distance = 0.0;
        out.pointA = origin;
        out.pointB = origin;
        return out;
    }

    const f64 invScale = 1.0 / scale;
    const Vec3d a[3] = {da[0] * invScale, da[1] * invScale, da[2] * invScale};
    const Vec3d b[3] = {db[0] * invScale, db[1] * invScale, db[2] * invScale};

    Vec3d hitPt{};
    if (trianglesIntersect(a, b, hitPt)) {
        out.intersecting = true;
        out.distance = 0.0;
        out.pointA = origin + hitPt * scale;
        out.pointB = out.pointA;
        return out;
    }

    f64 bestD2 = kInf;
    Vec3d bestA = a[0];
    Vec3d bestB = b[0];

    // 9 edge-edge closest point pairs
    for (int i = 0; i < 3; ++i) {
        const Vec3d& ap0 = a[i];
        const Vec3d& ap1 = a[(i + 1) % 3];
        for (int j = 0; j < 3; ++j) {
            const Vec3d& bp0 = b[j];
            const Vec3d& bp1 = b[(j + 1) % 3];
            Vec3d cA{}, cB{};
            const f64 d2 = closestPointsSegmentSegment(ap0, ap1, bp0, bp1, cA, cB);
            if (d2 < bestD2) {
                bestD2 = d2;
                bestA = cA;
                bestB = cB;
            }
        }
    }

    // 3 vertices of A vs triangle B
    for (int i = 0; i < 3; ++i) {
        const Vec3d q = closestPointOnTriangle(a[i], b[0], b[1], b[2]);
        const f64 d2 = distSq(a[i], q);
        if (d2 < bestD2) {
            bestD2 = d2;
            bestA = a[i];
            bestB = q;
        }
    }

    // 3 vertices of B vs triangle A
    for (int j = 0; j < 3; ++j) {
        const Vec3d p = closestPointOnTriangle(b[j], a[0], a[1], a[2]);
        const f64 d2 = distSq(p, b[j]);
        if (d2 < bestD2) {
            bestD2 = d2;
            bestA = p;
            bestB = b[j];
        }
    }

    if (!std::isfinite(bestD2)) return ClosestPointsResult{};
    const f64 normDist = std::sqrt(std::max(0.0, bestD2));
    out.distance = normDist * scale;
    if (!std::isfinite(out.distance)) return ClosestPointsResult{};
    out.intersecting = (normDist <= 1e-13);
    out.pointA = origin + bestA * scale;
    out.pointB = origin + bestB * scale;
    return out;
}

// The triangle trees, exclusion counts and top-level index serve both
// at-rest and swept queries. IDs can own more than one occurrence.
struct PairQuery {
    using Ids = std::pair<std::string_view, std::string_view>;
    std::vector<TriBvh> moving, fixed;
    TriBvh index;
    std::vector<Ids> ignore;
    u64 total = 0, excluded = 0;

    PairQuery(const std::vector<ClearanceMesh>& setA, const std::vector<ClearanceMesh>& setB,
              const std::unordered_set<std::string>* ids, const std::unordered_set<std::string>* pairs,
              bool excludeSelf = false) {
        if (setA.empty() || setB.empty()) return;
        const auto prepare = [&](const auto& meshes, auto& out) {
            u64 valid = 0;
            out.reserve(meshes.size());
            for (size_t i = 0; i < meshes.size(); ++i) {
                const auto& m = meshes[i];
                auto& tree = out.emplace_back();
                tree.ordinal = i;
                if (tree.build(m, meshes.size() > 1)) {
                    ++valid;
                    if (!ids || !ids->contains(m.id)) continue;
                }
                out.pop_back();
            }
            return valid;
        };
        const u64 a = prepare(setA, moving), b = prepare(setB, fixed);
        total = u64(moving.size()) * fixed.size();
        if (total && ((pairs && !pairs->empty()) || excludeSelf)) {
            std::unordered_map<std::string_view, u64> left, right;
            for (const auto& m : moving) ++left[m.mesh->id];
            for (const auto& m : fixed) ++right[m.mesh->id];
            if (pairs && !pairs->empty()) {
                for (std::string_view key : *pairs) {
                    for (size_t k = key.find('|'); k != key.npos; k = key.find('|', k + 1)) {
                        const auto x = key.substr(0, k), y = key.substr(k + 1);
                        if (left.contains(x) && right.contains(y)) ignore.emplace_back(x, y);
                        if (left.contains(y) && right.contains(x)) ignore.emplace_back(y, x);
                    }
                }
            }
            if (excludeSelf) {
                for (const auto& [id, _] : left) {
                    if (right.contains(id)) ignore.emplace_back(id, id);
                }
            }
            std::sort(ignore.begin(), ignore.end());
            ignore.erase(std::unique(ignore.begin(), ignore.end()), ignore.end());
            for (const auto& [x, y] : ignore) total -= left.at(x) * right.at(y);
        }
        excluded = a * b - total;
        if (!total) return;
        index.triBoxes.reserve(fixed.size());
        for (const auto& mesh : fixed) index.triBoxes.push_back(mesh.rootBox);
        index.triOrder.resize(fixed.size());
        std::iota(index.triOrder.begin(), index.triOrder.end(), 0u);
        index.partition();
    }

    // Merge by (lower bound, moving ordinal, fixed ordinal). Keep one head
    // per moving mesh and materialize only the current row's ordered prefix.
    // Shrinking the bound discards whole branches before triangle queries.
    template<class Limit, class Visit>
    void walk(Vec3d start, Vec3d end, Limit limit, Visit visit) {
        if (!total) return;
        using Item = std::pair<f64, u32>;
        const auto box = [&](u32 i) {
            auto b = moving[i].rootBox.shifted(start);
            b.expand(moving[i].rootBox.shifted(end));
            return b;
        };
        std::vector<Item> prefix;
        prefix.reserve(moving.size());
        for (u32 i = 0; i < moving.size(); ++i)
            prefix.emplace_back(boxBoxDist(box(i), index.rootBox), i);
        std::priority_queue<Item, std::vector<Item>, std::greater<>> rows({}, std::move(prefix));
        while (!rows.empty()) {
            const auto [first, i] = rows.top();
            if (first > limit()) break;
            rows.pop();
            const auto bounds = box(i);
            const auto cutoff = rows.empty() ? kInf : rows.top().first;
            const bool inclusive = rows.empty() || i < rows.top().second;
            f64 next = kInf;
            prefix.clear();
            const auto collect = [&](auto&& self, u32 id, f64 lb) -> void {
                if (lb > limit() || lb >= next) return;
                const auto& node = index.nodes[id];
                if (!node.count) {
                    u32 x = node.left, y = node.right;
                    f64 dx = boxBoxDist(bounds, index.nodes[x].box), dy = boxBoxDist(bounds, index.nodes[y].box);
                    if (dy < dx) { std::swap(x, y); std::swap(dx, dy); }
                    self(self, x, dx);
                    self(self, y, dy);
                    return;
                }
                for (u32 k = node.left; k < node.left + node.count; ++k) {
                    const u32 j = index.triOrder[k];
                    const f64 d = boxBoxDist(bounds, index.triBoxes[j]);
                    if (d < first || d > limit() || d >= next) continue;
                    if (!ignore.empty() && std::binary_search(ignore.begin(), ignore.end(),
                            Ids{moving[i].mesh->id, fixed[j].mesh->id})) continue;
                    if (d < cutoff || (inclusive && d == cutoff)) prefix.emplace_back(d, j);
                    else next = d;
                }
            };
            collect(collect, 0, 0);
            std::sort(prefix.begin(), prefix.end());
            for (const auto& [lb, j] : prefix) {
                if (lb > limit()) break;
                if (!visit(moving[i].detail(), fixed[j].detail(), lb)) return;
            }
            if (next < kInf && next <= limit()) rows.emplace(next, i);
        }
    }
};

static ClosestPointsResult nearestPrepared(PairQuery& query, const Vec3d& shiftA,
                                           u64* outPairsChecked, u64* outExcludedPairs) {
    ClosestPointsResult best;
    u64 checked = 0;
    if (isFiniteVec3(shiftA)) {
        const auto distance = [&] { return best.valid ? best.distance : kInf; };
        query.walk(shiftA, shiftA, distance, [&](const TriBvh& a, const TriBvh& b, f64 lb) {
            if (lb >= distance()) return false;
            ++checked;
            auto r = bvhPairDistance(a, b, shiftA, distance());
            if (r.valid && r.distance < distance()) best = std::move(r);
            return !best.intersecting && distance() != 0.0;
        });
        // Preserve the public count of eligible pairs, except for the
        // documented early return at the first intersecting surface.
        if (!best.intersecting && distance() != 0.0) checked = query.total;
    }
    if (outPairsChecked) *outPairsChecked = checked;
    if (outExcludedPairs) *outExcludedPairs = isFiniteVec3(shiftA) ? query.excluded : 0u;
    return best;
}

ClosestPointsResult computeClosestPoints(const std::vector<ClearanceMesh>& setA,
                                         const std::vector<ClearanceMesh>& setB,
                                         const Vec3d& shiftA,
                                         const std::unordered_set<std::string>* excludedIds,
                                         const std::unordered_set<std::string>* excludedPairs,
                                         u64* outPairsChecked,
                                         u64* outExcludedPairs,
                                         bool excludeSelf) {
    PairQuery query(setA, setB, excludedIds, excludedPairs, excludeSelf);
    return nearestPrepared(query, shiftA, outPairsChecked, outExcludedPairs);
}

SurfaceDeviationResult computeSurfaceDeviation(const std::vector<ClearanceMesh>& setA,
                                               const std::vector<ClearanceMesh>& setB,
                                               const std::unordered_set<std::string>* excludedIds,
                                               const std::unordered_set<std::string>* excludedPairs,
                                               bool excludeSelf,
                                               bool hasTolerance,
                                               f64 tolerance) {
    SurfaceDeviationResult out{};
    if (setA.empty() || setB.empty()) return out;
    if (hasTolerance && (!std::isfinite(tolerance) || tolerance < 0.0)) return out;

    struct MeshSlice {
        size_t ordinal   = 0;
        u32    vertBegin = 0, vertEnd = 0;
        u32    triBegin  = 0, triEnd  = 0;
    };
    struct PreparedSet {
        std::vector<Vec3d>     verts;
        std::vector<u32>       indices;
        std::vector<size_t>    triOcc;
        std::vector<MeshSlice> slices;
    };

    ExpansionBudget heap{ExpansionBudget::remainingBytes()};
    auto prepareSet = [&](const std::vector<ClearanceMesh>& meshes, PreparedSet& dst) -> bool {
        u64 estVerts = 0, estTris = 0;
        for (const auto& m : meshes) {
            if (excludedIds && excludedIds->contains(m.id)) continue;
            estVerts += m.vertices.size();
            estTris += m.packedIndices.size() / (3u * sizeof(u32));
        }
        if (!estTris || estVerts >= kInvalidU32 || estTris > UINT32_MAX / 3u) return false;
        if (!heap.reserve(dst.verts, static_cast<size_t>(estVerts)) ||
            !heap.reserve(dst.indices, static_cast<size_t>(estTris * 3u)) ||
            !heap.reserve(dst.triOcc, static_cast<size_t>(estTris))) {
            return false;
        }
        std::vector<u32> remap;
        for (size_t occ = 0; occ < meshes.size(); ++occ) {
            const auto& m = meshes[occ];
            if (excludedIds && excludedIds->contains(m.id)) continue;
            const u32 triCount = static_cast<u32>(m.packedIndices.size() / (3u * sizeof(u32)));
            const u32 vCount = static_cast<u32>(m.vertices.size());
            if (!triCount || !vCount) continue;
            remap.assign(vCount, kInvalidU32);
            const u32 vBegin = static_cast<u32>(dst.verts.size());
            const u32 tBegin = static_cast<u32>(dst.triOcc.size());
            for (u32 t = 0; t < triCount; ++t) {
                const u32 i0 = m.index(t * 3u + 0u);
                const u32 i1 = m.index(t * 3u + 1u);
                const u32 i2 = m.index(t * 3u + 2u);
                if (i0 >= vCount || i1 >= vCount || i2 >= vCount) continue;
                const Vec3d& p0 = m.vertices[i0];
                const Vec3d& p1 = m.vertices[i1];
                const Vec3d& p2 = m.vertices[i2];
                if (!isFiniteVec3(p0) || !isFiniteVec3(p1) || !isFiniteVec3(p2)) continue;
                auto mapV = [&](u32 idx) -> u32 {
                    u32& slot = remap[idx];
                    if (slot == kInvalidU32) {
                        slot = static_cast<u32>(dst.verts.size());
                        dst.verts.push_back(m.vertices[idx]);
                    }
                    return slot;
                };
                const u32 r0 = mapV(i0);
                const u32 r1 = mapV(i1);
                const u32 r2 = mapV(i2);
                dst.indices.push_back(r0);
                dst.indices.push_back(r1);
                dst.indices.push_back(r2);
                dst.triOcc.push_back(occ);
            }
            const u32 vEnd = static_cast<u32>(dst.verts.size());
            const u32 tEnd = static_cast<u32>(dst.triOcc.size());
            if (tEnd > tBegin) dst.slices.push_back({occ, vBegin, vEnd, tBegin, tEnd});
        }
        return !dst.triOcc.empty();
    };

    PreparedSet prepA, prepB;
    if (!prepareSet(setA, prepA) || !prepareSet(setB, prepB)) return out;

    using Ids = std::pair<std::string_view, std::string_view>;
    std::vector<Ids> ignoreAB;
    if (excludeSelf || (excludedPairs && !excludedPairs->empty())) {
        std::unordered_set<std::string_view> idsA, idsB;
        for (const auto& s : prepA.slices) idsA.insert(setA[s.ordinal].id);
        for (const auto& s : prepB.slices) idsB.insert(setB[s.ordinal].id);
        if (excludedPairs && !excludedPairs->empty()) {
            for (std::string_view key : *excludedPairs) {
                for (size_t k = key.find('|'); k != key.npos; k = key.find('|', k + 1)) {
                    const auto x = key.substr(0, k), y = key.substr(k + 1);
                    if (idsA.contains(x) && idsB.contains(y)) ignoreAB.emplace_back(x, y);
                    if (idsA.contains(y) && idsB.contains(x)) ignoreAB.emplace_back(y, x);
                }
            }
        }
        if (excludeSelf) {
            for (std::string_view id : idsA) {
                if (idsB.contains(id)) ignoreAB.emplace_back(id, id);
            }
        }
        std::sort(ignoreAB.begin(), ignoreAB.end());
        ignoreAB.erase(std::unique(ignoreAB.begin(), ignoreAB.end()), ignoreAB.end());
    }
    auto pairIgnored = [&](std::string_view idA, std::string_view idB) -> bool {
        return !ignoreAB.empty() && std::binary_search(ignoreAB.begin(), ignoreAB.end(), Ids{idA, idB});
    };

    SurfaceProjector projA, projB;
    if (!projA.build(prepA.verts, prepA.indices) || !projB.build(prepB.verts, prepB.indices)) {
        return out;
    }

    f64 sum = 0.0, sumComp = 0.0;
    f64 rmsScale = 0.0, rmsSsq = 0.0;
    auto accumulate = [&](f64 d) {
        const f64 t = sum + d;
        if (std::abs(sum) >= std::abs(d)) sumComp += (sum - t) + d;
        else sumComp += (d - t) + sum;
        sum = t;
        if (d > 0.0) {
            if (d > rmsScale) {
                const f64 r = rmsScale / d;
                rmsSsq = 1.0 + rmsSsq * r * r;
                rmsScale = d;
            } else {
                const f64 r = d / rmsScale;
                rmsSsq += r * r;
            }
        }
    };

    struct PassStats {
        u64    count    = 0;
        f64    maxMm    = 0.0;
        bool   hasWorst = false;
        Vec3d  pointA{};
        Vec3d  pointB{};
        size_t occA     = 0;
        size_t occB     = 0;
    };

    size_t maxTriSpan = 0;
    for (const auto& sl : prepA.slices) maxTriSpan = std::max<size_t>(maxTriSpan, sl.triEnd - sl.triBegin);
    for (const auto& sl : prepB.slices) maxTriSpan = std::max<size_t>(maxTriSpan, sl.triEnd - sl.triBegin);
    std::vector<u64> edges;
    if (maxTriSpan > SIZE_MAX / 3u || !heap.reserve(edges, maxTriSpan * 3u)) return out;

    auto runPass = [&](const PreparedSet& src, const std::vector<ClearanceMesh>& srcMeshes,
                       const PreparedSet& dst, const std::vector<ClearanceMesh>& dstMeshes,
                       SurfaceProjector& dstProj, bool forward) -> PassStats {
        PassStats ps{};
        for (const auto& sl : src.slices) {
            const std::string_view srcId = srcMeshes[sl.ordinal].id;
            bool hasExcl = false;
            if (!ignoreAB.empty()) {
                bool anyAllowed = false;
                for (const auto& dsl : dst.slices) {
                    const std::string_view dstId = dstMeshes[dsl.ordinal].id;
                    const bool blocked = forward ? pairIgnored(srcId, dstId) : pairIgnored(dstId, srcId);
                    if (blocked) hasExcl = true;
                    else anyAllowed = true;
                }
                if (!anyAllowed) continue;
            }

            auto evalPoint = [&](const Vec3d& p) {
                Vec3d weights{}, q{};
                u32 face = dstProj.nearest(p, weights, &q);
                if (face == kInvalidU32) return;
                if (hasExcl) {
                    const std::string_view hitId = dstMeshes[dst.triOcc[face]].id;
                    const bool blocked = forward ? pairIgnored(srcId, hitId) : pairIgnored(hitId, srcId);
                    if (blocked) {
                        face = dstProj.index_->nearestWhere(p, weights, &q, [&](u32 f) {
                            const std::string_view candId = dstMeshes[dst.triOcc[f]].id;
                            return !(forward ? pairIgnored(srcId, candId) : pairIgnored(candId, srcId));
                        });
                        if (face == kInvalidU32) return;
                    }
                }
                const f64 d = safeNorm3(p.x - q.x, p.y - q.y, p.z - q.z);
                if (!std::isfinite(d)) return;
                accumulate(d);
                ++ps.count;
                if (!ps.hasWorst || d > ps.maxMm) {
                    ps.hasWorst = true;
                    ps.maxMm    = d;
                    if (forward) {
                        ps.pointA = p;
                        ps.pointB = q;
                        ps.occA   = sl.ordinal;
                        ps.occB   = dst.triOcc[face];
                    } else {
                        ps.pointA = q;
                        ps.pointB = p;
                        ps.occA   = dst.triOcc[face];
                        ps.occB   = sl.ordinal;
                    }
                }
            };

            // 1. All unique referenced mesh vertices
            for (u32 v = sl.vertBegin; v < sl.vertEnd; ++v) {
                evalPoint(src.verts[v]);
            }

            // 2. All unique undirected edge midpoints
            edges.clear();
            auto addEdge = [&](u32 u, u32 v) {
                if (u == v) return;
                if (u > v) std::swap(u, v);
                edges.push_back((static_cast<u64>(u) << 32) | static_cast<u64>(v));
            };
            for (u32 t = sl.triBegin; t < sl.triEnd; ++t) {
                const u32 i0 = src.indices[static_cast<size_t>(t) * 3u + 0u];
                const u32 i1 = src.indices[static_cast<size_t>(t) * 3u + 1u];
                const u32 i2 = src.indices[static_cast<size_t>(t) * 3u + 2u];
                addEdge(i0, i1);
                addEdge(i1, i2);
                addEdge(i2, i0);
            }
            std::sort(edges.begin(), edges.end());
            edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
            for (u64 key : edges) {
                const Vec3d& va = src.verts[static_cast<u32>(key >> 32)];
                const Vec3d& vb = src.verts[static_cast<u32>(key & 0xffffffffu)];
                evalPoint(va + (vb - va) * 0.5);
            }

            // 3. All triangle centroids
            for (u32 t = sl.triBegin; t < sl.triEnd; ++t) {
                const Vec3d& p0 = src.verts[src.indices[static_cast<size_t>(t) * 3u + 0u]];
                const Vec3d& p1 = src.verts[src.indices[static_cast<size_t>(t) * 3u + 1u]];
                const Vec3d& p2 = src.verts[src.indices[static_cast<size_t>(t) * 3u + 2u]];
                evalPoint(p0 + ((p1 - p0) + (p2 - p0)) * (1.0 / 3.0));
            }
        }
        return ps;
    };

    const PassStats fwd = runPass(prepA, setA, prepB, setB, projB, true);
    const PassStats rev = runPass(prepB, setB, prepA, setA, projA, false);
    const u64 totalSamples = fwd.count + rev.count;
    if (!totalSamples) return out;

    out.valid           = true;
    out.forwardMaxMm    = fwd.maxMm;
    out.reverseMaxMm    = rev.maxMm;
    out.maxDeviationMm  = std::max(fwd.maxMm, rev.maxMm);
    out.sampleCount     = totalSamples;
    out.meanDeviationMm = std::max(0.0, (sum + sumComp) / static_cast<f64>(totalSamples));
    out.rmsDeviationMm  = (rmsScale > 0.0) ? (rmsScale * std::sqrt(rmsSsq / static_cast<f64>(totalSamples))) : 0.0;
    if (rev.hasWorst && (!fwd.hasWorst || rev.maxMm > fwd.maxMm)) {
        out.pointA         = rev.pointA;
        out.pointB         = rev.pointB;
        out.fromOccurrence = rev.occA;
        out.toOccurrence   = rev.occB;
    } else {
        out.pointA         = fwd.pointA;
        out.pointB         = fwd.pointB;
        out.fromOccurrence = fwd.occA;
        out.toOccurrence   = fwd.occB;
    }
    out.withinTolerance = (!hasTolerance || out.maxDeviationMm <= tolerance);
    return out;
}

SweptClearanceResult computeSweptClearance(const std::vector<ClearanceMesh>& movingSet,
                                           const std::vector<ClearanceMesh>& staticSet,
                                           const SweptClearanceOptions& options,
                                           Nearest* atRest) {
    SweptClearanceResult out{};
    Vec3d dir = options.direction;
    if (!normalizeDirection(dir) || !std::isfinite(options.travelMin) || !std::isfinite(options.travelMax) ||
        !std::isfinite(options.clearanceMargin) || !std::isfinite(options.tolerance) || options.tolerance <= 0.0) {
        return out;
    }
    const f64 tStart = options.travelMin;
    const f64 tEnd   = options.travelMax;
    const f64 tLo    = std::min(tStart, tEnd);
    const f64 tHi    = std::max(tStart, tEnd);
    const bool reverseOrder = (tEnd < tStart);
    const f64 margin = std::max(0.0, options.clearanceMargin);
    const f64 tol    = options.tolerance;
    const f64 eps    = std::min(tol, 1e-12);

    out.travelMin = tStart;
    out.travelMax = tEnd;
    out.clearanceMargin = margin;

    PairQuery query(movingSet, staticSet, &options.excludedIds, &options.excludedPairs, options.excludeSelf);
    if (atRest) atRest->closest = nearestPrepared(query, {}, &atRest->checked, &atRest->excluded);
    out.pairsChecked = query.total;
    out.excludedPairs = query.excluded;

    f64 globalMinDist = kInf;
    const auto earlier = [&](f64 t, f64 other) { return reverseOrder ? t > other : t < other; };

    auto evalPairAt = [&](const TriBvh& a, const TriBvh& b, f64 t) -> ClosestPointsResult {
        const ClosestPointsResult res = bvhPairDistance(a, b, dir * t, kInf);
        if (res.valid) out.valid = true;
        return res;
    };

    auto recordGlobalMin = [&](const ClosestPointsResult& res, f64 t) {
        if (!res.valid) return;
        if (!out.minClearance.hit || res.distance < globalMinDist - eps ||
            (std::abs(res.distance - globalMinDist) <= eps && earlier(t, out.minClearance.travel))) {
            globalMinDist = res.distance;
            out.minClearance.hit            = true;
            out.minClearance.intersecting   = res.intersecting;
            out.minClearance.travel         = t;
            out.minClearance.distance       = res.distance;
            out.minClearance.pointA         = res.pointA;
            out.minClearance.pointB         = res.pointB;
            out.minClearance.fromOccurrence = res.occurrenceA;
            out.minClearance.toOccurrence   = res.occurrenceB;
        }
    };

    auto recordFirstContact = [&](const ClosestPointsResult& res, f64 t) {
        if (!res.valid) return;
        if (!out.firstContact.hit || earlier(t, out.firstContact.travel)) {
            out.clear                       = false;
            out.firstContact.hit            = true;
            out.firstContact.intersecting   = res.intersecting;
            out.firstContact.travel         = t;
            out.firstContact.distance       = res.distance;
            out.firstContact.pointA         = res.pointA;
            out.firstContact.pointB         = res.pointB;
            out.firstContact.fromOccurrence = res.occurrenceA;
            out.firstContact.toOccurrence   = res.occurrenceB;
        }
    };

    if (options.maxContacts <= 1u) {
        const auto atStart = [&] { return out.firstContact.hit && out.firstContact.travel == tStart; };
        query.walk(dir * tLo, dir * tHi, [&] { return (atStart() ? globalMinDist : std::max(margin, globalMinDist)) + tol; },
                   [&](const TriBvh& a, const TriBvh& b, f64 sweptLb) {
            // Single-point interval
            if (tHi == tLo) {
                const ClosestPointsResult r0 = evalPairAt(a, b, tStart);
                recordGlobalMin(r0, tStart);
                if (r0.valid && r0.distance <= margin + tol) {
                    recordFirstContact(r0, tStart);
                }
                return globalMinDist != 0.0;
            }

            const ClosestPointsResult rStart = evalPairAt(a, b, tStart);
            const ClosestPointsResult rEnd   = evalPairAt(a, b, tEnd);
            recordGlobalMin(rStart, tStart);
            recordGlobalMin(rEnd, tEnd);

            // Exact continuous collision binary search using swept-prism BVH minimum distance.
            // Converges in O(log(span/tol)) even at arbitrarily shallow grazing angles.
            if (rStart.valid && rStart.distance <= margin + tol) {
                recordFirstContact(rStart, tStart);
            } else if (sweptLb <= margin + tol && !atStart()) {
                const f64 contactThresh = margin + eps;
                auto hasContact = [&](f64 ta, f64 tb) {
                    return bvhPairSweptMinDist(a, b, dir, ta, tb, contactThresh, true) <= contactThresh;
                };
                f64 lo = tStart, hi = out.firstContact.hit ? out.firstContact.travel : tEnd;
                if (hasContact(lo, hi)) {
                    // Refine actual travel coordinates. Offsets from a distant
                    // start lose the low bits at the opposite end of a sweep.
                    while (std::abs(hi - lo) > 0.5 * tol) {
                        const f64 mid = std::midpoint(lo, hi);
                        if (mid == lo || mid == hi) break;
                        if (hasContact(lo, mid)) {
                            hi = mid;
                        } else {
                            lo = mid;
                        }
                    }
                    // Check hi as well so minClearance records exact contact (e.g. dist == 0) when crossing margin.
                    const f64 tMid = std::midpoint(lo, hi);
                    bool recorded = false;
                    for (f64 tCand : {lo, tMid, hi}) {
                        const ClosestPointsResult rc = evalPairAt(a, b, tCand);
                        recordGlobalMin(rc, tCand);
                        if (!recorded && rc.valid && rc.distance <= margin + tol) {
                            recordFirstContact(rc, tCand);
                            recorded = true;
                        }
                    }
                    if (!recorded) {
                        const ClosestPointsResult rc = evalPairAt(a, b, tMid);
                        recordGlobalMin(rc, tMid);
                        if (rc.valid) recordFirstContact(rc, tMid);
                    }
                }
            }

            // Refine exact global minimum clearance for this pair using swept-prism lower bounds.
            if (sweptLb < globalMinDist - tol && rStart.valid && rEnd.valid && globalMinDist > eps) {
                const f64 rootLb = bvhPairSweptMinDist(a, b, dir, tLo, tHi, globalMinDist, false);
                if (rootLb < globalMinDist - tol) {
                    struct MinSeg {
                        f64 lb;
                        f64 a, b;
                        bool operator>(const MinSeg& o) const { return lb > o.lb; }
                    };
                    std::priority_queue<MinSeg, std::vector<MinSeg>, std::greater<MinSeg>> mq;
                    mq.push({rootLb, tLo, tHi});

                    while (!mq.empty()) {
                        const MinSeg seg = mq.top();
                        mq.pop();
                        if (seg.lb >= globalMinDist - tol) break;
                        // Witness coordinates and prism faces round independently.
                        // A nonzero bound within their last bits cannot certify an
                        // improvement. Do not prune an actual crossing on that basis.
                        if (seg.lb > 0) {
                            const auto& p = out.minClearance.pointA;
                            const auto& q = out.minClearance.pointB;
                            const auto axis = (p - q) * (1 / globalMinDist);
                            const auto precision = [&](Vec3d v) {
                                return std::numeric_limits<f64>::epsilon() * (std::abs(v.x * axis.x) +
                                       std::abs(v.y * axis.y) + std::abs(v.z * axis.z));
                            };
                            if (globalMinDist - seg.lb <= precision(p) + precision(q)) break;
                        }
                        if (seg.b - seg.a <= tol) continue;

                        const f64 tMid = std::midpoint(seg.a, seg.b);
                        if (tMid == seg.a || tMid == seg.b) continue;
                        const ClosestPointsResult rm = evalPairAt(a, b, tMid);
                        if (!rm.valid) continue;
                        recordGlobalMin(rm, tMid);
                        if (rm.distance <= margin + tol) {
                            recordFirstContact(rm, tMid);
                        }
                        if (globalMinDist <= eps) break;

                        const f64 lbL = bvhPairSweptMinDist(a, b, dir, seg.a, tMid, globalMinDist, false);
                        if (lbL < globalMinDist - tol) {
                            mq.push({lbL, seg.a, tMid});
                        }
                        const f64 lbR = bvhPairSweptMinDist(a, b, dir, tMid, seg.b, globalMinDist, false);
                        if (lbR < globalMinDist - tol) {
                            mq.push({lbR, tMid, seg.b});
                        }
                    }
                }
            }
            return globalMinDist != 0.0 || out.minClearance.travel != tStart;
        });
        return out;
    }

    // Multi-pair swept assembly evaluation: check every non-excluded pair without
    // early-exiting on the first 0 mm contact, keeping up to `maxContactsCap` entries.
    const u32 maxContactsCap = std::min(options.maxContacts, kMaxSweptContacts);
    const auto isContact = [&](const SweptContact& c) {
        return c.hit || c.distance <= margin + tol;
    };
    const auto contactLess = [&](const SweptContact& x, const SweptContact& y) {
        const bool cx = isContact(x), cy = isContact(y);
        if (cx != cy) return cx;
        if (cx) {
            if (x.travel != y.travel) return earlier(x.travel, y.travel);
            if (x.distance != y.distance) return x.distance < y.distance;
        } else {
            if (x.distance != y.distance) return x.distance < y.distance;
            if (x.travel != y.travel) return earlier(x.travel, y.travel);
        }
        if (x.fromOccurrence != y.fromOccurrence) return x.fromOccurrence < y.fromOccurrence;
        return x.toOccurrence < y.toOccurrence;
    };

    out.contacts.reserve(static_cast<size_t>(std::min<u64>(maxContactsCap, query.total)));
    auto pushContact = [&](const SweptContact& c) {
        if (out.contacts.size() < maxContactsCap) {
            out.contacts.push_back(c);
            std::push_heap(out.contacts.begin(), out.contacts.end(), contactLess);
        } else if (contactLess(c, out.contacts.front())) {
            std::pop_heap(out.contacts.begin(), out.contacts.end(), contactLess);
            out.contacts.back() = c;
            std::push_heap(out.contacts.begin(), out.contacts.end(), contactLess);
        }
    };
    auto distThreshold = [&]() -> f64 {
        if (out.contacts.size() < maxContactsCap) return kInf;
        const auto& worst = out.contacts.front();
        return isContact(worst) ? margin : worst.distance;
    };
    auto walkLimit = [&]() -> f64 {
        const f64 dK = distThreshold();
        if (!std::isfinite(dK)) return kInf;
        return std::max({margin, dK, globalMinDist}) + tol;
    };

    struct MinSeg {
        f64 lb;
        f64 a, b;
        bool operator>(const MinSeg& o) const { return lb > o.lb; }
    };

    query.walk(dir * tLo, dir * tHi, walkLimit, [&](const TriBvh& a, const TriBvh& b, f64 sweptLb) {
        SweptContact pairMin{};
        f64 pairMinDist = kInf;
        auto recordPairMin = [&](const ClosestPointsResult& res, f64 t) {
            if (!res.valid) return;
            recordGlobalMin(res, t);
            if (!pairMin.hit || res.distance < pairMinDist - eps ||
                (std::abs(res.distance - pairMinDist) <= eps && earlier(t, pairMin.travel))) {
                pairMinDist            = res.distance;
                pairMin.hit            = true;
                pairMin.intersecting   = res.intersecting;
                pairMin.travel         = t;
                pairMin.distance       = res.distance;
                pairMin.pointA         = res.pointA;
                pairMin.pointB         = res.pointB;
                pairMin.fromOccurrence = res.occurrenceA;
                pairMin.toOccurrence   = res.occurrenceB;
            }
        };

        SweptContact pairContact{};
        auto recordPairContact = [&](const ClosestPointsResult& res, f64 t) {
            if (!res.valid) return;
            recordFirstContact(res, t);
            if (!pairContact.hit || earlier(t, pairContact.travel)) {
                pairContact.hit            = true;
                pairContact.intersecting   = res.intersecting;
                pairContact.travel         = t;
                pairContact.distance       = res.distance;
                pairContact.pointA         = res.pointA;
                pairContact.pointB         = res.pointB;
                pairContact.fromOccurrence = res.occurrenceA;
                pairContact.toOccurrence   = res.occurrenceB;
            }
        };

        if (tHi == tLo) {
            const ClosestPointsResult r0 = evalPairAt(a, b, tStart);
            recordPairMin(r0, tStart);
            if (r0.valid && r0.distance <= margin + tol) {
                recordPairContact(r0, tStart);
            }
            if (pairContact.hit) {
                pushContact(pairContact);
            } else if (pairMin.hit) {
                SweptContact entry = pairMin;
                entry.hit = false;
                pushContact(entry);
            }
            return true;
        }

        const ClosestPointsResult rStart = evalPairAt(a, b, tStart);
        const ClosestPointsResult rEnd   = evalPairAt(a, b, tEnd);
        recordPairMin(rStart, tStart);
        recordPairMin(rEnd, tEnd);

        // Earliest contact for this pair across [tStart, tEnd].
        if (rStart.valid && rStart.distance <= margin + tol) {
            recordPairContact(rStart, tStart);
        } else if (sweptLb <= margin + tol) {
            const f64 contactThresh = margin + eps;
            auto hasContact = [&](f64 ta, f64 tb) {
                return bvhPairSweptMinDist(a, b, dir, ta, tb, contactThresh, true) <= contactThresh;
            };
            f64 lo = tStart, hi = tEnd;
            if (hasContact(lo, hi)) {
                while (std::abs(hi - lo) > 0.5 * tol) {
                    const f64 mid = std::midpoint(lo, hi);
                    if (mid == lo || mid == hi) break;
                    if (hasContact(lo, mid)) hi = mid;
                    else lo = mid;
                }
                const f64 tMid = std::midpoint(lo, hi);
                bool recorded = false;
                for (f64 tCand : {lo, tMid, hi}) {
                    const ClosestPointsResult rc = evalPairAt(a, b, tCand);
                    recordPairMin(rc, tCand);
                    if (!recorded && rc.valid && rc.distance <= margin + tol) {
                        recordPairContact(rc, tCand);
                        recorded = true;
                    }
                }
                if (!recorded) {
                    const ClosestPointsResult rc = evalPairAt(a, b, tMid);
                    recordPairMin(rc, tMid);
                    if (rc.valid) recordPairContact(rc, tMid);
                }
            }
        }

        // Refine closest approach for non-contact pairs (needed for accurate contact ranking)
        // or global minimum clearance for contacting pairs (e.g. crossing deeper past margin).
        if (!pairContact.hit) {
            const f64 dK = distThreshold();
            const f64 capLimit = std::isfinite(dK) ? std::min(pairMinDist, std::nextafter(dK + tol, kInf)) : pairMinDist;
            if (rStart.valid && rEnd.valid && pairMinDist > eps &&
                sweptLb < pairMinDist - tol && (!std::isfinite(dK) || sweptLb <= dK + tol)) {
                const f64 rootLb = bvhPairSweptMinDist(a, b, dir, tLo, tHi, capLimit, false);
                if (rootLb < pairMinDist - tol && (!std::isfinite(dK) || rootLb <= dK + tol)) {
                    std::priority_queue<MinSeg, std::vector<MinSeg>, std::greater<MinSeg>> mq;
                    mq.push({rootLb, tLo, tHi});
                    while (!mq.empty()) {
                        const MinSeg seg = mq.top();
                        mq.pop();
                        if (seg.lb >= pairMinDist - tol || (std::isfinite(dK) && seg.lb > dK + tol)) break;
                        if (seg.lb > 0 && pairMin.hit && pairMinDist > 0) {
                            const auto& p = pairMin.pointA;
                            const auto& q = pairMin.pointB;
                            const auto axis = (p - q) * (1 / pairMinDist);
                            const auto precision = [&](Vec3d v) {
                                return std::numeric_limits<f64>::epsilon() * (std::abs(v.x * axis.x) +
                                       std::abs(v.y * axis.y) + std::abs(v.z * axis.z));
                            };
                            if (pairMinDist - seg.lb <= precision(p) + precision(q)) break;
                        }
                        if (seg.b - seg.a <= tol) continue;

                        const f64 tMid = std::midpoint(seg.a, seg.b);
                        if (tMid == seg.a || tMid == seg.b) continue;
                        const ClosestPointsResult rm = evalPairAt(a, b, tMid);
                        if (!rm.valid) continue;
                        recordPairMin(rm, tMid);
                        if (rm.distance <= margin + tol) recordPairContact(rm, tMid);
                        if (pairMinDist <= eps) break;

                        const f64 curCap = std::isfinite(dK) ? std::min(pairMinDist, std::nextafter(dK + tol, kInf)) : pairMinDist;
                        const f64 lbL = bvhPairSweptMinDist(a, b, dir, seg.a, tMid, curCap, false);
                        if (lbL < pairMinDist - tol && (!std::isfinite(dK) || lbL <= dK + tol)) {
                            mq.push({lbL, seg.a, tMid});
                        }
                        const f64 lbR = bvhPairSweptMinDist(a, b, dir, tMid, seg.b, curCap, false);
                        if (lbR < pairMinDist - tol && (!std::isfinite(dK) || lbR <= dK + tol)) {
                            mq.push({lbR, tMid, seg.b});
                        }
                    }
                }
            }
        } else if (sweptLb < globalMinDist - tol && rStart.valid && rEnd.valid && globalMinDist > eps) {
            const f64 rootLb = bvhPairSweptMinDist(a, b, dir, tLo, tHi, globalMinDist, false);
            if (rootLb < globalMinDist - tol) {
                std::priority_queue<MinSeg, std::vector<MinSeg>, std::greater<MinSeg>> mq;
                mq.push({rootLb, tLo, tHi});
                while (!mq.empty()) {
                    const MinSeg seg = mq.top();
                    mq.pop();
                    if (seg.lb >= globalMinDist - tol) break;
                    if (seg.lb > 0) {
                        const auto& p = out.minClearance.pointA;
                        const auto& q = out.minClearance.pointB;
                        const auto axis = (p - q) * (1 / globalMinDist);
                        const auto precision = [&](Vec3d v) {
                            return std::numeric_limits<f64>::epsilon() * (std::abs(v.x * axis.x) +
                                   std::abs(v.y * axis.y) + std::abs(v.z * axis.z));
                        };
                        if (globalMinDist - seg.lb <= precision(p) + precision(q)) break;
                    }
                    if (seg.b - seg.a <= tol) continue;

                    const f64 tMid = std::midpoint(seg.a, seg.b);
                    if (tMid == seg.a || tMid == seg.b) continue;
                    const ClosestPointsResult rm = evalPairAt(a, b, tMid);
                    if (!rm.valid) continue;
                    recordPairMin(rm, tMid);
                    if (rm.distance <= margin + tol) recordPairContact(rm, tMid);
                    if (globalMinDist <= eps) break;

                    const f64 lbL = bvhPairSweptMinDist(a, b, dir, seg.a, tMid, globalMinDist, false);
                    if (lbL < globalMinDist - tol) mq.push({lbL, seg.a, tMid});
                    const f64 lbR = bvhPairSweptMinDist(a, b, dir, tMid, seg.b, globalMinDist, false);
                    if (lbR < globalMinDist - tol) mq.push({lbR, tMid, seg.b});
                }
            }
        }

        if (pairContact.hit) {
            pushContact(pairContact);
        } else if (pairMin.hit) {
            SweptContact entry = pairMin;
            entry.hit = (entry.distance <= margin + tol);
            pushContact(entry);
        }
        return true;
    });

    std::sort(out.contacts.begin(), out.contacts.end(), contactLess);
    return out;
}

} // namespace frame::clearance
