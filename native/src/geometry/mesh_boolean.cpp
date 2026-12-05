#include "geometry/mesh_boolean.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#ifndef __EMSCRIPTEN__
#include <thread>
#endif
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace frame::cad {

namespace {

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
        nodes[nodeIdx].areaCentroid  = (wAccum > 1e-18) ? (cAccum * (1.0 / wAccum)) : box.center();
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
        if (la < 1e-12 || lb < 1e-12 || lc < 1e-12) return 0.0;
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
                if (dist > 3.5 * nd.radius && dist > 1e-6) {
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
                    if (std::abs(ndot) < 0.995) continue;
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
                    if (std::abs(denom) < 1e-18) continue;
                    const f64 invD = 1.0 / denom;
                    const f64 u = (d11 * d20 - d01 * d21) * invD;
                    const f64 v = (d00 * d21 - d01 * d20) * invD;
                    if (u >= -1e-4 && v >= -1e-4 && (u + v) <= 1.0 + 1e-4) {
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
        b.uAxis = (len0 > 1e-12) ? (e0 * (1.0 / len0)) : Vec3d{1.0, 0.0, 0.0};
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

// Clips a 2D line segment against a convex 2D polygon; returns true if segment has positive overlap inside polygon
bool segmentOverlapsConvexPoly(Vec2d s0, Vec2d s1, const std::vector<PolyVert2D>& poly, f64 eps) {
    f64 tMin = 0.0, tMax = 1.0;
    const Vec2d dir = s1 - s0;
    const size_t n = poly.size();
    for (size_t i = 0; i < n; ++i) {
        const Vec2d a = poly[i].p2;
        const Vec2d b = poly[(i + 1) % n].p2;
        const Vec2d e = b - a;
        // Left inward normal for CCW polygon: (-e.y, e.x)
        const Vec2d inN{-e.y, e.x};
        const f64 num = dot(inN, s0 - a) + eps * length(e);
        const f64 den = dot(inN, dir);
        if (std::abs(den) < 1e-14) {
            if (num < 0.0) return false;
        } else {
            const f64 t = -num / den;
            if (den > 0.0) tMin = std::max(tMin, t);
            else           tMax = std::min(tMax, t);
            if (tMin > tMax + 1e-9) return false;
        }
    }
    return tMax > tMin + 1e-7;
}

// Splits convex polygon `poly` by infinite line passing through (l0 -> l1) into left & right convex polygons
bool splitConvexPolyByLine(const std::vector<PolyVert2D>& poly,
                           Vec2d l0,
                           Vec2d l1,
                           f64 eps,
                           std::vector<PolyVert2D>& outPos,
                           std::vector<PolyVert2D>& outNeg) {
    const Vec2d dir = l1 - l0;
    const f64 len = length(dir);
    if (len < eps) return false;
    const Vec2d n{-dir.y / len, dir.x / len};

    std::vector<f64> dists(poly.size());
    bool hasPos = false, hasNeg = false;
    for (size_t i = 0; i < poly.size(); ++i) {
        dists[i] = dot(poly[i].p2 - l0, n);
        if (dists[i] > eps)  hasPos = true;
        if (dists[i] < -eps) hasNeg = true;
    }
    if (!hasPos || !hasNeg) return false;

    outPos.clear();
    outNeg.clear();

    auto lerpV = [](const PolyVert2D& a, const PolyVert2D& b, f64 t) -> PolyVert2D {
        return {
            a.p2 + (b.p2 - a.p2) * t,
            a.pos3 + (b.pos3 - a.pos3) * t,
            a.uv + (b.uv - a.uv) * static_cast<f32>(t)
        };
    };

    const size_t cnt = poly.size();
    for (size_t i = 0; i < cnt; ++i) {
        const size_t j = (i + 1) % cnt;
        const PolyVert2D& va = poly[i];
        const PolyVert2D& vb = poly[j];
        const f64 da = dists[i];
        const f64 db = dists[j];

        if (da >= -eps) outPos.push_back(va);
        if (da <=  eps) outNeg.push_back(va);

        if ((da > eps && db < -eps) || (da < -eps && db > eps)) {
            const f64 t = da / (da - db);
            const PolyVert2D mid = lerpV(va, vb, t);
            outPos.push_back(mid);
            outNeg.push_back(mid);
        }
    }

    auto dedupPoly = [eps](std::vector<PolyVert2D>& pv) {
        std::vector<PolyVert2D> clean;
        clean.reserve(pv.size());
        for (const auto& v : pv) {
            if (clean.empty() || length(v.p2 - clean.back().p2) > eps * 0.5) clean.push_back(v);
        }
        if (clean.size() >= 2 && length(clean.front().p2 - clean.back().p2) <= eps * 0.5) clean.pop_back();
        pv = std::move(clean);
    };
    dedupPoly(outPos);
    dedupPoly(outNeg);
    return outPos.size() >= 3 && outNeg.size() >= 3;
}

void splitTriangleByOpponents(const BoolTri& host,
                              const std::vector<u32>& oppIndices,
                              const std::vector<BoolTri>& oppTris,
                              f64 eps,
                              std::vector<BoolTri>& outPieces) {
    const TriPlaneBasis basis = TriPlaneBasis::fromTri(host);
    std::vector<std::pair<Vec2d, Vec2d>> cutSegs;
    for (u32 oi : oppIndices) {
        collectCutSegmentsOnHost(host, basis, oppTris[oi], eps, cutSegs);
    }
    if (cutSegs.empty()) {
        outPieces.push_back(host);
        return;
    }

    std::vector<std::vector<PolyVert2D>> polys;
    polys.push_back({
        {basis.proj(host.v[0]), host.v[0], host.uv[0]},
        {basis.proj(host.v[1]), host.v[1], host.uv[1]},
        {basis.proj(host.v[2]), host.v[2], host.uv[2]},
    });

    // Guard cap so adversarial sliver fans stay bounded and instant
    constexpr size_t kMaxSubPolys = 128;
    std::vector<PolyVert2D> posHalf, negHalf;

    for (const auto& [s0, s1] : cutSegs) {
        if (polys.size() >= kMaxSubPolys) break;
        std::vector<std::vector<PolyVert2D>> nextPolys;
        nextPolys.reserve(polys.size() + 4);
        for (auto& poly : polys) {
            if (nextPolys.size() < kMaxSubPolys &&
                segmentOverlapsConvexPoly(s0, s1, poly, eps * 2.0) &&
                splitConvexPolyByLine(poly, s0, s1, eps, posHalf, negHalf)) {
                nextPolys.push_back(posHalf);
                nextPolys.push_back(negHalf);
            } else {
                nextPolys.push_back(std::move(poly));
            }
        }
        polys = std::move(nextPolys);
    }

    // Fan-triangulate each convex sub-polygon
    for (const auto& poly : polys) {
        if (poly.size() < 3) continue;
        for (size_t i = 1; i + 1 < poly.size(); ++i) {
            const Vec3d& a = poly[0].pos3;
            const Vec3d& b = poly[i].pos3;
            const Vec3d& c = poly[i + 1].pos3;
            const Vec3d cr = cross(b - a, c - a);
            if (dot(cr, cr) < eps * eps * eps * eps) continue;
            BoolTri bt{};
            bt.v[0] = a; bt.v[1] = b; bt.v[2] = c;
            bt.uv[0] = poly[0].uv; bt.uv[1] = poly[i].uv; bt.uv[2] = poly[i + 1].uv;
            bt.matSlot    = host.matSlot;
            bt.srcOperand = host.srcOperand;
            bt.edgeFlags  = 0u;
            bt.recomputeMeta();
            outPieces.push_back(bt);
        }
    }
}

void extractTransformedTris(const CanonicalMesh& src,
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
        if (length(cross(bt.v[1] - bt.v[0], bt.v[2] - bt.v[0])) < 1e-12) continue;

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

bool computeMeshBoolean(const BooleanInput& input, CanonicalMesh& outMesh) {
    outMesh = CanonicalMesh{};
    outMesh.name = std::string("Boolean_") + booleanOpLabel(input.op);
    if (!input.meshA || !input.meshB) return false;

    std::vector<u32> combinedPalette;
    std::unordered_map<u32, u16> matToSlot;
    std::vector<BoolTri> trisA, trisB;
    extractTransformedTris(*input.meshA, input.xformA, input.baseMatA, 0u, combinedPalette, matToSlot, trisA);
    extractTransformedTris(*input.meshB, input.xformB, input.baseMatB, 1u, combinedPalette, matToSlot, trisB);
    if (trisA.empty() || trisB.empty()) return false;

    AabbD boxA{}, boxB{}, sceneBox{};
    for (const auto& t : trisA) { boxA.expand(t.bmin); boxA.expand(t.bmax); sceneBox.expand(t.bmin); sceneBox.expand(t.bmax); }
    for (const auto& t : trisB) { boxB.expand(t.bmin); boxB.expand(t.bmax); sceneBox.expand(t.bmin); sceneBox.expand(t.bmax); }
    const f64 scale = std::max(sceneBox.radius(), 1e-3);
    const f64 eps   = scale * 1e-5;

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

        // 1. Split A's triangles against intersecting triangles of B, and vice versa (parallelized across CPU cores!)
        std::vector<BoolTri> piecesA, piecesB;
        auto splitParallel = [&](const std::vector<BoolTri>& src, const TriBvh& oppBvh,
                                 const std::vector<BoolTri>& oppTris, std::vector<BoolTri>& outPieces) {
            outPieces.clear();
            outPieces.reserve(src.size() * 2);
#ifndef __EMSCRIPTEN__
            const u32 hw = std::max(1u, std::min<u32>(std::thread::hardware_concurrency(), static_cast<u32>(src.size() / 64u)));
            if (hw > 1u) {
                std::vector<std::vector<BoolTri>> locals(hw);
                std::vector<std::thread> workers;
                workers.reserve(hw);
                const size_t chunk = (src.size() + hw - 1u) / hw;
                for (u32 wi = 0; wi < hw; ++wi) {
                    const size_t b = wi * chunk;
                    const size_t e = std::min(src.size(), b + chunk);
                    workers.emplace_back([&, wi, b, e]() {
                        std::vector<u32> ov;
                        locals[wi].reserve((e - b) * 2u);
                        for (size_t i = b; i < e; ++i) {
                            ov.clear();
                            oppBvh.queryOverlap({src[i].bmin, src[i].bmax}, eps * 2.0, ov);
                            if (ov.empty()) locals[wi].push_back(src[i]);
                            else            splitTriangleByOpponents(src[i], ov, oppTris, eps, locals[wi]);
                        }
                    });
                }
                for (auto& w : workers) w.join();
                for (auto& lv : locals) outPieces.insert(outPieces.end(), lv.begin(), lv.end());
                return;
            }
#endif
            std::vector<u32> overlapBuf;
            for (const auto& t : src) {
                overlapBuf.clear();
                oppBvh.queryOverlap({t.bmin, t.bmax}, eps * 2.0, overlapBuf);
                if (overlapBuf.empty()) outPieces.push_back(t);
                else                    splitTriangleByOpponents(t, overlapBuf, oppTris, eps, outPieces);
            }
        };

        splitParallel(trisA, bvhB, trisB, piecesA);
        splitParallel(trisB, bvhA, trisA, piecesB);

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

#ifndef __EMSCRIPTEN__
        const size_t totalPieces = piecesA.size() + piecesB.size();
        const u32 hwC = std::max(1u, std::min<u32>(std::thread::hardware_concurrency(), static_cast<u32>(totalPieces / 128u)));
        if (hwC > 1u) {
            std::vector<std::thread> workers;
            workers.reserve(hwC);
            const size_t chunkA = (piecesA.size() + hwC - 1u) / hwC;
            const size_t chunkB = (piecesB.size() + hwC - 1u) / hwC;
            for (u32 wi = 0; wi < hwC; ++wi) {
                workers.emplace_back([&, wi]() {
                    const size_t ba = wi * chunkA, ea = std::min(piecesA.size(), ba + chunkA);
                    if (ba < ea) runClassifyA(ba, ea);
                    const size_t bb = wi * chunkB, eb = std::min(piecesB.size(), bb + chunkB);
                    if (bb < eb) runClassifyB(bb, eb);
                });
            }
            for (auto& w : workers) w.join();
        } else
#endif
        {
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

    auto weldVertex = [&](Vec3d p) -> u32 {
        const i64 cx = static_cast<i64>(std::llround(p.x * invGrid));
        const i64 cy = static_cast<i64>(std::llround(p.y * invGrid));
        const i64 cz = static_cast<i64>(std::llround(p.z * invGrid));
        const f64 maxD2 = weldEps * weldEps * 4.0;
        for (i64 dx = -1; dx <= 1; ++dx) {
            for (i64 dy = -1; dy <= 1; ++dy) {
                for (i64 dz = -1; dz <= 1; ++dz) {
                    auto it = weldBuckets.find(packCell(cx + dx, cy + dy, cz + dz));
                    if (it == weldBuckets.end()) continue;
                    for (u32 idx : it->second) {
                        const Vec3f& existing = outMesh.positions[idx];
                        const Vec3d d = p - Vec3d{existing.x, existing.y, existing.z};
                        if (dot(d, d) <= maxD2) return idx;
                    }
                }
            }
        }
        const u32 idx = static_cast<u32>(outMesh.positions.size());
        outMesh.positions.push_back(p.toFloat());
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
        const u32 i0 = weldVertex(t.v[0]);
        const u32 i1 = weldVertex(t.v[1]);
        const u32 i2 = weldVertex(t.v[2]);
        if (i0 == i1 || i1 == i2 || i2 == i0) continue;
        const Vec3f e1 = outMesh.positions[i1] - outMesh.positions[i0];
        const Vec3f e2 = outMesh.positions[i2] - outMesh.positions[i0];
        const Vec3f cr = cross(e1, e2);
        const f32   l2 = dot(cr, cr);
        if (l2 < 1e-14f) continue;

        outMesh.indices.push_back(i0);
        outMesh.indices.push_back(i1);
        outMesh.indices.push_back(i2);
        cornerUvs.push_back(t.uv[0]);
        cornerUvs.push_back(t.uv[1]);
        cornerUvs.push_back(t.uv[2]);
        triOperands.push_back(t.srcOperand);
        triNormals.push_back(cr / std::sqrt(l2));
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
            Aabb3f openBox{};
            for (const auto& [ek, cnt] : edgeCount) {
                if (cnt == 2u) continue;
                openEdgeSet.insert(ek);
                const u32 u = static_cast<u32>(ek >> 32);
                const u32 v = static_cast<u32>(ek & 0xFFFFFFFFull);
                if (openVertSet.insert(u).second) { openVerts.push_back(u); openBox.expand(outMesh.positions[u]); }
                if (openVertSet.insert(v).second) { openVerts.push_back(v); openBox.expand(outMesh.positions[v]); }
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

            auto findCollinearSplit = [&](u32 va, u32 vb, u32 vc, u32& outVert, f64& outT) -> bool {
                const Vec3f paF = outMesh.positions[va];
                const Vec3f pbF = outMesh.positions[vb];
                const Vec3d pa{paF.x, paF.y, paF.z};
                const Vec3d pb{pbF.x, pbF.y, pbF.z};
                const Vec3d ab = pb - pa;
                const f64 lenSq = dot(ab, ab);
                if (lenSq <= weldEps * weldEps * 16.0) return false;
                const f64 len = std::sqrt(lenSq);
                const f64 tol = std::max(weldEps * 4.0, len * 2e-5);
                const f64 tolSq = tol * tol;
                const f32 pad = static_cast<f32>(tol);
                const f32 minX = std::min(paF.x, pbF.x) - pad, maxX = std::max(paF.x, pbF.x) + pad;
                const f32 minY = std::min(paF.y, pbF.y) - pad, maxY = std::max(paF.y, pbF.y) + pad;
                const f32 minZ = std::min(paF.z, pbF.z) - pad, maxZ = std::max(paF.z, pbF.z) + pad;
                if (maxX < openBox.min.x || minX > openBox.max.x ||
                    maxY < openBox.min.y || minY > openBox.max.y ||
                    maxZ < openBox.min.z || minZ > openBox.max.z) return false;

                f64 bestDistFromMid = 1.0;
                bool found = false;
                for (u32 cand : openVerts) {
                    if (cand == va || cand == vb || cand == vc) continue;
                    const Vec3f pf = outMesh.positions[cand];
                    if (pf.x < minX || pf.x > maxX || pf.y < minY || pf.y > maxY || pf.z < minZ || pf.z > maxZ) continue;
                    const Vec3d p{pf.x, pf.y, pf.z};
                    const Vec3d ap = p - pa;
                    const f64 t = dot(ap, ab) / lenSq;
                    if (t <= 1e-5 || t >= 1.0 - 1e-5) continue;
                    if (t * len <= tol || (1.0 - t) * len <= tol) continue;
                    const Vec3d proj = pa + ab * t;
                    const Vec3d diff = p - proj;
                    if (dot(diff, diff) <= tolSq) {
                        const f64 dm = std::abs(t - 0.5);
                        if (!found || dm < bestDistFromMid) {
                            bestDistFromMid = dm;
                            outVert = cand;
                            outT = t;
                            found = true;
                        }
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
        const f32 cosHard = std::cos(44.0f * (kPiF / 180.0f));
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
        for (const auto& [ek, refs] : edgeMap) {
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

    outMesh.hasAuthoredUv  = input.meshA->hasAuthoredUv || input.meshB->hasAuthoredUv;
    outMesh.creaseAngleDeg = 44.0f;
    outMesh.computeCreaseNormals(cornerUvs);
    outMesh.recomputeBounds();
    return true;
}

} // namespace frame::cad
