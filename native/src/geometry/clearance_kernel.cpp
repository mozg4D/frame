#include "geometry/clearance_kernel.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <queue>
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
Vec3d closestPointOnTriangle(const Vec3d& p, const Vec3d& a, const Vec3d& b, const Vec3d& c) {
    const Vec3d ab = b - a;
    const Vec3d ac = c - a;
    const Vec3d ap = p - a;
    const f64 d1 = dot(ab, ap);
    const f64 d2 = dot(ac, ap);
    if (d1 <= 0.0 && d2 <= 0.0) return a;

    const Vec3d bp = p - b;
    const f64 d3 = dot(ab, bp);
    const f64 d4 = dot(ac, bp);
    if (d3 >= 0.0 && d4 <= d3) return b;

    const f64 vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) {
        const f64 denom = d1 - d3;
        const f64 v = denom > 0.0 ? (d1 / denom) : 0.0;
        return a + ab * v;
    }

    const Vec3d cp = p - c;
    const f64 d5 = dot(ab, cp);
    const f64 d6 = dot(ac, cp);
    if (d6 >= 0.0 && d5 <= d6) return c;

    const f64 vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) {
        const f64 denom = d2 - d6;
        const f64 w = denom > 0.0 ? (d2 / denom) : 0.0;
        return a + ac * w;
    }

    const f64 va = d3 * d6 - d5 * d4;
    if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) {
        const f64 denom = (d4 - d3) + (d5 - d6);
        const f64 w = denom > 0.0 ? ((d4 - d3) / denom) : 0.0;
        return b + (c - b) * w;
    }

    const f64 denom = va + vb + vc;
    if (!(denom > 0.0)) return a;
    const f64 invDenom = 1.0 / denom;
    const f64 v = vb * invDenom;
    const f64 w = vc * invDenom;
    return a + ab * v + ac * w;
}

// Exact closest points between segments (p1, q1) and (p2, q2) (Ericson).
f64 closestPointsSegmentSegment(const Vec3d& p1, const Vec3d& q1,
                                const Vec3d& p2, const Vec3d& q2,
                                Vec3d& c1, Vec3d& c2) {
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
        c1 = p1;
        c2 = p2;
        return distSq(c1, c2);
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
    c1 = p1 + d1 * s;
    c2 = p2 + d2 * t;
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

// Flat AABB-BVH over triangles of one ClearanceMesh.
struct TriBvh {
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

    void build(const ClearanceMesh& m) {
        mesh = &m;
        const u32 triCount = static_cast<u32>(m.indices.size() / 3u);
        nodes.clear();
        triOrder.clear();
        triBoxes.clear();
        rootBox = Box3d{};
        if (triCount == 0u) return;

        triOrder.resize(triCount);
        triBoxes.resize(triCount);
        std::vector<Vec3d> centroids(triCount);

        const u32 vCount = static_cast<u32>(m.vertices.size());
        u32 validCount = 0u;
        for (u32 t = 0; t < triCount; ++t) {
            const u32 i0 = m.indices[t * 3u + 0u];
            const u32 i1 = m.indices[t * 3u + 1u];
            const u32 i2 = m.indices[t * 3u + 2u];
            if (i0 >= vCount || i1 >= vCount || i2 >= vCount) continue;
            const Vec3d& p0 = m.vertices[i0];
            const Vec3d& p1 = m.vertices[i1];
            const Vec3d& p2 = m.vertices[i2];
            if (!isFiniteVec3(p0) || !isFiniteVec3(p1) || !isFiniteVec3(p2)) continue;
            Box3d b;
            b.expand(p0);
            b.expand(p1);
            b.expand(p2);
            triBoxes[t] = b;
            centroids[t] = (b.mn + b.mx) * 0.5;
            triOrder[validCount++] = t;
            rootBox.expand(b);
        }
        triOrder.resize(validCount);
        if (validCount == 0u) return;

        nodes.reserve(validCount * 2u);
        buildRec(0u, validCount, centroids, 0u);
    }

    u32 buildRec(u32 start, u32 count, const std::vector<Vec3d>& centroids, u32 depth) {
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

        if (count <= kLeafMax || depth >= 32u) {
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
            if (splitIdx > start && splitIdx < start + count) {
                mid = splitIdx;
            }
        }

        const u32 leftChild  = buildRec(start, mid - start, centroids, depth + 1u);
        const u32 rightChild = buildRec(mid, start + count - mid, centroids, depth + 1u);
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

// Evaluates exact closest points between bvhA (shifted by shiftA) and bvhB, pruned by upperBoundDist.
ClosestPointsResult bvhPairDistance(const TriBvh& bvhA, const TriBvh& bvhB,
                                    const Vec3d& shiftA, f64 upperBoundDist = kInf) {
    ClosestPointsResult best{};
    if (bvhA.empty() || bvhB.empty()) return best;

    const Box3d rootA = bvhA.rootBox.shifted(shiftA);
    const f64 rootD = boxBoxDist(rootA, bvhB.rootBox);
    if (rootD >= upperBoundDist) return best;

    f64 bestDist = upperBoundDist;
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
                const Box3d tbA = bvhA.triBoxes[tA].shifted(shiftA);
                const Vec3d a0 = mA.vertices[mA.indices[tA * 3u + 0u]] + shiftA;
                const Vec3d a1 = mA.vertices[mA.indices[tA * 3u + 1u]] + shiftA;
                const Vec3d a2 = mA.vertices[mA.indices[tA * 3u + 2u]] + shiftA;

                for (u32 ib = nB.left; ib < nB.left + nB.count; ++ib) {
                    const u32 tB = bvhB.triOrder[ib];
                    if (boxBoxDist(tbA, bvhB.triBoxes[tB]) >= bestDist) continue;

                    const Vec3d& b0 = mB.vertices[mB.indices[tB * 3u + 0u]];
                    const Vec3d& b1 = mB.vertices[mB.indices[tB * 3u + 1u]];
                    const Vec3d& b2 = mB.vertices[mB.indices[tB * 3u + 2u]];

                    const ClosestPointsResult res = triangleTriangleDistance(a0, a1, a2, b0, b1, b2);
                    if (!res.valid) continue;
                    if (!best.valid || res.distance < bestDist) {
                        bestDist         = res.distance;
                        best             = res;
                        best.idA         = mA.id;
                        best.idB         = mB.id;
                        best.occurrenceA = mA.occurrenceId;
                        best.occurrenceB = mB.occurrenceId;
                        best.triA        = tA;
                        best.triB        = tB;
                        if (best.intersecting || bestDist == 0.0) {
                            best.distance = 0.0;
                            return best;
                        }
                    }
                }
            }
            continue;
        }

        const bool splitA = !leafA && (leafB || nA.box.extentMax() >= nB.box.extentMax());
        if (splitA) {
            const u32 c0 = nA.left;
            const u32 c1 = nA.right;
            const f64 d0 = boxBoxDist(bvhA.nodes[c0].box.shifted(shiftA), nB.box);
            const f64 d1 = boxBoxDist(bvhA.nodes[c1].box.shifted(shiftA), nB.box);
            if (d0 < bestDist) pq.push({d0, c0, cur.nodeB});
            if (d1 < bestDist) pq.push({d1, c1, cur.nodeB});
        } else {
            const u32 c0 = nB.left;
            const u32 c1 = nB.right;
            const Box3d boxA = nA.box.shifted(shiftA);
            const f64 d0 = boxBoxDist(boxA, bvhB.nodes[c0].box);
            const f64 d1 = boxBoxDist(boxA, bvhB.nodes[c1].box);
            if (d0 < bestDist) pq.push({d0, cur.nodeA, c0});
            if (d1 < bestDist) pq.push({d1, cur.nodeA, c1});
        }
    }
    return best;
}

// Exact minimum distance over s in [0, 1] between translating triangle A + s*delta and static triangle B:
// min_{s in [0, 1]} dist(A + s*delta, B) == dist(Prism(A, delta), B).
f64 sweptTriTriDistance(const Vec3d& a0, const Vec3d& a1, const Vec3d& a2,
                        const Vec3d& delta,
                        const Vec3d& b0, const Vec3d& b1, const Vec3d& b2,
                        f64 earlyExitThresh, bool earlyExit) {
    if (!(safeNorm3(delta.x, delta.y, delta.z) > 1e-15)) {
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

// Exact minimum distance over t in [min(t0, t1), max(t0, t1)] between translating bvhA and static bvhB.
f64 bvhPairSweptMinDist(const TriBvh& bvhA, const TriBvh& bvhB,
                        const Vec3d& dir, f64 t0, f64 t1,
                        f64 upperBoundDist, bool earlyExitAtBound) {
    if (bvhA.empty() || bvhB.empty()) return kInf;
    const f64 tLo = std::min(t0, t1);
    const f64 tHi = std::max(t0, t1);
    const Vec3d shift0 = dir * tLo;
    const Vec3d shift1 = dir * tHi;
    const Vec3d delta  = dir * (tHi - tLo);
    auto sweptBox = [&](const Box3d& bx) -> Box3d {
        Box3d sb = bx.shifted(shift0);
        sb.expand(bx.shifted(shift1));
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
                const Vec3d a0 = mA.vertices[mA.indices[tA * 3u + 0u]] + shift0;
                const Vec3d a1 = mA.vertices[mA.indices[tA * 3u + 1u]] + shift0;
                const Vec3d a2 = mA.vertices[mA.indices[tA * 3u + 2u]] + shift0;

                for (u32 ib = nB.left; ib < nB.left + nB.count; ++ib) {
                    const u32 tB = bvhB.triOrder[ib];
                    if (boxBoxDist(tbA, bvhB.triBoxes[tB]) >= bestDist) continue;

                    const Vec3d& b0 = mB.vertices[mB.indices[tB * 3u + 0u]];
                    const Vec3d& b1 = mB.vertices[mB.indices[tB * 3u + 1u]];
                    const Vec3d& b2 = mB.vertices[mB.indices[tB * 3u + 2u]];

                    const f64 d = sweptTriTriDistance(a0, a1, a2, delta, b0, b1, b2, upperBoundDist, earlyExitAtBound);
                    if (d < bestDist) {
                        bestDist = d;
                        if (bestDist == 0.0) return 0.0;
                        if (earlyExitAtBound && bestDist <= upperBoundDist) return bestDist;
                    }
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

bool isPairExcluded(const std::string& idA, const std::string& idB,
                    const std::unordered_set<std::string>* excludedIds,
                    const std::unordered_set<std::string>* excludedPairs) {
    if (excludedIds && !excludedIds->empty()) {
        if (excludedIds->count(idA) || excludedIds->count(idB)) return true;
    }
    if (excludedPairs && !excludedPairs->empty()) {
        std::string k1;
        k1.reserve(idA.size() + 1u + idB.size());
        k1 += idA;
        k1.push_back('|');
        k1 += idB;
        if (excludedPairs->count(k1)) return true;
        std::string k2;
        k2.reserve(idB.size() + 1u + idA.size());
        k2 += idB;
        k2.push_back('|');
        k2 += idA;
        if (excludedPairs->count(k2)) return true;
    }
    return false;
}

} // namespace

ClearanceMesh buildClearanceMesh(std::string id,
                                 std::string occurrenceId,
                                 const f32* positions,
                                 u32 vertexCount,
                                 const u32* indices,
                                 u32 indexCount,
                                 const Mat4d& worldMatrix,
                                 f64 coordScale) {
    ClearanceMesh out;
    out.id = std::move(id);
    out.occurrenceId = std::move(occurrenceId);
    if (!positions || !indices || vertexCount == 0u || indexCount < 3u) return out;
    out.vertices.resize(vertexCount);
    for (u32 i = 0; i < vertexCount; ++i) {
        const Vec3d p{
            static_cast<f64>(positions[i * 3u + 0u]),
            static_cast<f64>(positions[i * 3u + 1u]),
            static_cast<f64>(positions[i * 3u + 2u])
        };
        out.vertices[i] = worldMatrix.transformPoint(p) * coordScale;
    }
    const u32 usable = (indexCount / 3u) * 3u;
    out.indices.assign(indices, indices + usable);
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

ClosestPointsResult computeClosestPoints(const std::vector<ClearanceMesh>& setA,
                                         const std::vector<ClearanceMesh>& setB,
                                         const Vec3d& shiftA,
                                         const std::unordered_set<std::string>* excludedIds,
                                         const std::unordered_set<std::string>* excludedPairs,
                                         u32* outPairsChecked,
                                         u32* outExcludedPairs) {
    ClosestPointsResult globalBest{};
    u32 checked = 0u;
    u32 excluded = 0u;
    if (!isFiniteVec3(shiftA)) {
        if (outPairsChecked) *outPairsChecked = 0u;
        if (outExcludedPairs) *outExcludedPairs = 0u;
        return globalBest;
    }

    std::vector<TriBvh> bvhA(setA.size());
    std::vector<TriBvh> bvhB(setB.size());
    for (size_t i = 0; i < setA.size(); ++i) bvhA[i].build(setA[i]);
    for (size_t j = 0; j < setB.size(); ++j) bvhB[j].build(setB[j]);

    struct MeshPair {
        f64    lb;
        size_t i;
        size_t j;
    };
    std::vector<MeshPair> pairs;
    pairs.reserve(setA.size() * setB.size());
    for (size_t i = 0; i < setA.size(); ++i) {
        if (bvhA[i].empty()) continue;
        const Box3d boxA = bvhA[i].rootBox.shifted(shiftA);
        for (size_t j = 0; j < setB.size(); ++j) {
            if (bvhB[j].empty()) continue;
            if (isPairExcluded(setA[i].id, setB[j].id, excludedIds, excludedPairs)) {
                ++excluded;
                continue;
            }
            pairs.push_back({boxBoxDist(boxA, bvhB[j].rootBox), i, j});
        }
    }
    std::sort(pairs.begin(), pairs.end(), [](const MeshPair& x, const MeshPair& y) {
        return x.lb < y.lb;
    });

    f64 bestDist = kInf;
    for (const auto& mp : pairs) {
        ++checked;
        if (mp.lb >= bestDist) continue;
        const ClosestPointsResult res = bvhPairDistance(bvhA[mp.i], bvhB[mp.j], shiftA, bestDist);
        if (res.valid) {
            if (!globalBest.valid || res.distance < bestDist) {
                bestDist = res.distance;
                globalBest = res;
                if (globalBest.intersecting || bestDist == 0.0) break;
            }
        }
    }

    if (outPairsChecked) *outPairsChecked = checked;
    if (outExcludedPairs) *outExcludedPairs = excluded;
    return globalBest;
}

SweptClearanceResult computeSweptClearance(const std::vector<ClearanceMesh>& movingSet,
                                           const std::vector<ClearanceMesh>& staticSet,
                                           const SweptClearanceOptions& options) {
    SweptClearanceResult out{};
    if (!std::isfinite(options.direction.x) || !std::isfinite(options.direction.y) || !std::isfinite(options.direction.z) ||
        !std::isfinite(options.travelMin) || !std::isfinite(options.travelMax) ||
        !std::isfinite(options.clearanceMargin) || !std::isfinite(options.tolerance)) {
        return out;
    }
    const f64 dirLen = safeNorm3(options.direction.x, options.direction.y, options.direction.z);
    if (!(dirLen > 1e-12) || !std::isfinite(dirLen)) return out;
    const Vec3d dir = options.direction * (1.0 / dirLen);

    const f64 tStart = options.travelMin;
    const f64 tEnd   = options.travelMax;
    const f64 tLo    = std::min(tStart, tEnd);
    const f64 tHi    = std::max(tStart, tEnd);
    const bool reverseOrder = (tEnd < tStart);
    const f64 margin = std::max(0.0, options.clearanceMargin);
    const f64 tol    = std::clamp(options.tolerance, 1e-6, 1.0);

    out.travelMin = tStart;
    out.travelMax = tEnd;
    out.clearanceMargin = margin;

    std::vector<TriBvh> bvhA(movingSet.size());
    std::vector<TriBvh> bvhB(staticSet.size());
    for (size_t i = 0; i < movingSet.size(); ++i) bvhA[i].build(movingSet[i]);
    for (size_t j = 0; j < staticSet.size(); ++j) bvhB[j].build(staticSet[j]);

    struct SweptPair {
        f64    sweptLb;
        size_t i;
        size_t j;
    };
    std::vector<SweptPair> pairs;
    pairs.reserve(movingSet.size() * staticSet.size());

    for (size_t i = 0; i < movingSet.size(); ++i) {
        if (bvhA[i].empty()) continue;
        Box3d sweptBoxA = bvhA[i].rootBox.shifted(dir * tLo);
        sweptBoxA.expand(bvhA[i].rootBox.shifted(dir * tHi));
        for (size_t j = 0; j < staticSet.size(); ++j) {
            if (bvhB[j].empty()) continue;
            if (isPairExcluded(movingSet[i].id, staticSet[j].id, &options.excludedIds, &options.excludedPairs)) {
                ++out.excludedPairs;
                continue;
            }
            const f64 lb = boxBoxDist(sweptBoxA, bvhB[j].rootBox);
            pairs.push_back({lb, i, j});
        }
    }

    if (pairs.empty()) return out;

    std::sort(pairs.begin(), pairs.end(), [](const SweptPair& x, const SweptPair& y) {
        return x.sweptLb < y.sweptLb;
    });

    out.valid = false;
    f64 globalMinDist = kInf;
    f64 bestContactProgress = kInf; // Progress from tStart along travel direction (0 .. |tEnd - tStart|)

    auto progressOf = [&](f64 t) -> f64 {
        return reverseOrder ? (tStart - t) : (t - tStart);
    };

    auto evalPairAt = [&](const TriBvh& a, const TriBvh& b, f64 t) -> ClosestPointsResult {
        const ClosestPointsResult res = bvhPairDistance(a, b, dir * t, kInf);
        if (res.valid) out.valid = true;
        return res;
    };

    auto recordGlobalMin = [&](const ClosestPointsResult& res, f64 t) {
        if (!res.valid) return;
        if (!out.minClearance.hit || res.distance < globalMinDist - 1e-12 ||
            (std::abs(res.distance - globalMinDist) <= 1e-12 && progressOf(t) < progressOf(out.minClearance.travel))) {
            globalMinDist = res.distance;
            out.minClearance.hit            = true;
            out.minClearance.intersecting   = res.intersecting;
            out.minClearance.travel         = t;
            out.minClearance.distance       = res.distance;
            out.minClearance.pointA         = res.pointA;
            out.minClearance.pointB         = res.pointB;
            out.minClearance.fromId         = res.idA;
            out.minClearance.toId           = res.idB;
            out.minClearance.fromOccurrence = res.occurrenceA;
            out.minClearance.toOccurrence   = res.occurrenceB;
        }
    };

    auto recordFirstContact = [&](const ClosestPointsResult& res, f64 t) {
        if (!res.valid) return;
        const f64 prog = progressOf(t);
        if (!out.firstContact.hit || prog < bestContactProgress) {
            bestContactProgress             = prog;
            out.clear                       = false;
            out.firstContact.hit            = true;
            out.firstContact.intersecting   = res.intersecting;
            out.firstContact.travel         = t;
            out.firstContact.distance       = res.distance;
            out.firstContact.pointA         = res.pointA;
            out.firstContact.pointB         = res.pointB;
            out.firstContact.fromId         = res.idA;
            out.firstContact.toId           = res.idB;
            out.firstContact.fromOccurrence = res.occurrenceA;
            out.firstContact.toOccurrence   = res.occurrenceB;
        }
    };

    for (const auto& sp : pairs) {
        ++out.pairsChecked;
        // Skip pairs whose swept AABB lower bound already exceeds BOTH margin and globalMinDist.
        if (sp.sweptLb > globalMinDist + tol && sp.sweptLb > margin + tol) continue;

        const TriBvh& a = bvhA[sp.i];
        const TriBvh& b = bvhB[sp.j];

        // Single-point interval
        if (tHi - tLo <= 1e-12) {
            const ClosestPointsResult r0 = evalPairAt(a, b, tStart);
            recordGlobalMin(r0, tStart);
            if (r0.valid && r0.distance <= margin + tol) {
                recordFirstContact(r0, tStart);
            }
            continue;
        }

        const ClosestPointsResult rStart = evalPairAt(a, b, tStart);
        const ClosestPointsResult rEnd   = evalPairAt(a, b, tEnd);
        recordGlobalMin(rStart, tStart);
        recordGlobalMin(rEnd, tEnd);

        // Exact continuous collision binary search using swept-prism BVH minimum distance.
        // Converges in O(log(span/tol)) even at arbitrarily shallow grazing angles.
        if (rStart.valid && rStart.distance <= margin + tol) {
            recordFirstContact(rStart, tStart);
        } else if (sp.sweptLb <= margin + tol && bestContactProgress > 0.0) {
            const f64 span = std::min(std::abs(tEnd - tStart), bestContactProgress);
            const f64 stepSign = reverseOrder ? -1.0 : 1.0;
            const f64 contactThresh = margin + 1e-12;
            auto hasContact = [&](f64 s0, f64 s1) -> bool {
                const f64 ta = tStart + stepSign * s0;
                const f64 tb = tStart + stepSign * s1;
                return bvhPairSweptMinDist(a, b, dir, ta, tb, contactThresh, true) <= contactThresh;
            };
            if (hasContact(0.0, span)) {
                f64 lo = 0.0;
                f64 hi = span;
                for (u32 iter = 0u; iter < 64u && (hi - lo) > 0.5 * tol; ++iter) {
                    const f64 mid = 0.5 * (lo + hi);
                    if (hasContact(lo, mid)) {
                        hi = mid;
                    } else {
                        lo = mid;
                    }
                }
                // Check hi as well so minClearance records exact contact (e.g. dist == 0) when crossing margin.
                const f64 candS[3] = {lo, 0.5 * (lo + hi), hi};
                bool recorded = false;
                for (f64 cs : candS) {
                    const f64 tCand = tStart + stepSign * cs;
                    const ClosestPointsResult rc = evalPairAt(a, b, tCand);
                    recordGlobalMin(rc, tCand);
                    if (!recorded && rc.valid && rc.distance <= margin + tol) {
                        recordFirstContact(rc, tCand);
                        recorded = true;
                    }
                }
                if (!recorded) {
                    const f64 tMid = tStart + stepSign * (0.5 * (lo + hi));
                    const ClosestPointsResult rc = evalPairAt(a, b, tMid);
                    recordGlobalMin(rc, tMid);
                    if (rc.valid) recordFirstContact(rc, tMid);
                }
            }
        }

        // Refine exact global minimum clearance for this pair using swept-prism lower bounds.
        if (sp.sweptLb < globalMinDist - tol && rStart.valid && rEnd.valid && globalMinDist > 1e-12) {
            const f64 rootLb = bvhPairSweptMinDist(a, b, dir, tLo, tHi, globalMinDist, false);
            if (rootLb < globalMinDist - tol) {
                struct MinSeg {
                    f64 lb;
                    f64 a, b;
                    bool operator>(const MinSeg& o) const { return lb > o.lb; }
                };
                std::priority_queue<MinSeg, std::vector<MinSeg>, std::greater<MinSeg>> mq;
                mq.push({rootLb, tLo, tHi});

                constexpr u32 kMaxMinIters = 128u;
                u32 iter = 0u;
                while (!mq.empty() && iter < kMaxMinIters) {
                    const MinSeg seg = mq.top();
                    mq.pop();
                    if (seg.lb >= globalMinDist - tol) break;
                    if (seg.b - seg.a <= tol) continue;

                    const f64 tMid = 0.5 * (seg.a + seg.b);
                    const ClosestPointsResult rm = evalPairAt(a, b, tMid);
                    ++iter;
                    if (!rm.valid) continue;
                    recordGlobalMin(rm, tMid);
                    if (rm.distance <= margin + tol) {
                        recordFirstContact(rm, tMid);
                    }
                    if (globalMinDist <= 1e-12) break;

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
    }

    return out;
}

} // namespace frame::clearance
