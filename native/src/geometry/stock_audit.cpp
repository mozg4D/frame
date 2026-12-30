#include "geometry/stock_audit.hpp"
#include "geometry/spline_sampling.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace frame::stock_audit {

namespace {

constexpr f64 kInf = std::numeric_limits<f64>::infinity();

struct Box2d {
    Vec2d mn{kInf, kInf};
    Vec2d mx{-kInf, -kInf};
    void expand(const Vec2d& p) {
        if (p.x < mn.x) mn.x = p.x;
        if (p.y < mn.y) mn.y = p.y;
        if (p.x > mx.x) mx.x = p.x;
        if (p.y > mx.y) mx.y = p.y;
    }
    void expand(const Box2d& o) {
        if (o.mn.x < mn.x) mn.x = o.mn.x;
        if (o.mn.y < mn.y) mn.y = o.mn.y;
        if (o.mx.x > mx.x) mx.x = o.mx.x;
        if (o.mx.y > mx.y) mx.y = o.mx.y;
    }
};

inline f64 box2DistSq(const Box2d& a, const Box2d& b) {
    f64 dx = 0.0;
    if (a.mx.x < b.mn.x) dx = b.mn.x - a.mx.x;
    else if (b.mx.x < a.mn.x) dx = a.mn.x - b.mx.x;
    f64 dy = 0.0;
    if (a.mx.y < b.mn.y) dy = b.mn.y - a.mx.y;
    else if (b.mx.y < a.mn.y) dy = a.mn.y - b.mx.y;
    return dx * dx + dy * dy;
}

struct Loop2d {
    std::vector<Vec2d> pts;
    Box2d              box;
    f64                signedArea = 0.0;
    f64                perimeter  = 0.0;
};

struct Shape2d {
    std::vector<Loop2d> loops;
    Box2d               box;
    f64                 areaMm2     = 0.0;
    f64                 perimeterMm = 0.0;
};

struct SheetPlane {
    Vec3d origin{};
    Vec3d u{1.0, 0.0, 0.0};
    Vec3d v{0.0, 0.0, 1.0};
    Vec3d n{0.0, 1.0, 0.0};

    Vec2d project(const Vec3d& p) const {
        const Vec3d d = p - origin;
        return {dot(d, u), dot(d, v)};
    }

    Vec3d unproject(const Vec2d& p) const {
        return origin + u * p.x + v * p.y;
    }
};

// Even-odd ray-cast test of point p against a single closed polygon loop.
bool pointInLoopEvenOdd(const Vec2d& p, const std::vector<Vec2d>& loop) {
    const size_t n = loop.size();
    if (n < 3u) return false;
    bool inside = false;
    for (size_t i = 0, j = n - 1u; i < n; j = i++) {
        const Vec2d& a = loop[i];
        const Vec2d& b = loop[j];
        if (((a.y > p.y) != (b.y > p.y)) &&
            (p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x)) {
            inside = !inside;
        }
    }
    return inside;
}

// Even-odd point-in-shape test across all loops of a shape (properly handles holes!).
bool pointInShapeEvenOdd(const Vec2d& p, const Shape2d& s) {
    if (p.x < s.box.mn.x - 1e-9 || p.x > s.box.mx.x + 1e-9 ||
        p.y < s.box.mn.y - 1e-9 || p.y > s.box.mx.y + 1e-9) {
        return false;
    }
    bool inside = false;
    for (const auto& lp : s.loops) {
        if (p.x < lp.box.mn.x - 1e-9 || p.x > lp.box.mx.x + 1e-9 ||
            p.y < lp.box.mn.y - 1e-9 || p.y > lp.box.mx.y + 1e-9) {
            continue;
        }
        if (pointInLoopEvenOdd(p, lp.pts)) inside = !inside;
    }
    return inside;
}

// Strict interior test (points lying within eps of any boundary edge return false).
f64 pointToSegmentDistSq2D(const Vec2d& p, const Vec2d& a, const Vec2d& b, Vec2d& outClosest) {
    const Vec2d ab = b - a;
    const f64 lenSq = dot(ab, ab);
    f64 t = 0.0;
    if (lenSq > 1e-24) {
        t = std::clamp(dot(p - a, ab) / lenSq, 0.0, 1.0);
    }
    outClosest = a + ab * t;
    const Vec2d d = p - outClosest;
    return dot(d, d);
}

f64 pointToShapeEdgeDist(const Vec2d& p, const Shape2d& s, Vec2d& outClosest) {
    f64 bestD2 = kInf;
    Vec2d bestPt = p;
    for (const auto& lp : s.loops) {
        const size_t n = lp.pts.size();
        for (size_t i = 0; i < n; ++i) {
            Vec2d c{};
            const f64 d2 = pointToSegmentDistSq2D(p, lp.pts[i], lp.pts[(i + 1u) % n], c);
            if (d2 < bestD2) {
                bestD2 = d2;
                bestPt = c;
            }
        }
    }
    outClosest = bestPt;
    return std::sqrt(std::max(0.0, bestD2));
}

bool segmentsStrictlyCross2D(const Vec2d& a0, const Vec2d& a1,
                             const Vec2d& b0, const Vec2d& b1,
                             Vec2d& outPt) {
    const Vec2d r = a1 - a0;
    const Vec2d s = b1 - b0;
    const f64 denom = cross2(r, s);
    if (std::abs(denom) <= 1e-13) return false;
    const Vec2d qp = b0 - a0;
    const f64 t = cross2(qp, s) / denom;
    const f64 u = cross2(qp, r) / denom;
    if (t > 1e-9 && t < 1.0 - 1e-9 && u > 1e-9 && u < 1.0 - 1e-9) {
        outPt = a0 + r * t;
        return true;
    }
    return false;
}

f64 segmentSegmentDistSq2D(const Vec2d& a0, const Vec2d& a1,
                           const Vec2d& b0, const Vec2d& b1,
                           Vec2d& cA, Vec2d& cB) {
    // Check intersection first
    const Vec2d r = a1 - a0;
    const Vec2d s = b1 - b0;
    const f64 denom = cross2(r, s);
    if (std::abs(denom) > 1e-14) {
        const Vec2d qp = b0 - a0;
        const f64 t = cross2(qp, s) / denom;
        const f64 u = cross2(qp, r) / denom;
        if (t >= 0.0 && t <= 1.0 && u >= 0.0 && u <= 1.0) {
            cA = a0 + r * t;
            cB = cA;
            return 0.0;
        }
    }
    f64 bestD2 = kInf;
    Vec2d tmp{};
    f64 d2 = pointToSegmentDistSq2D(a0, b0, b1, tmp);
    if (d2 < bestD2) { bestD2 = d2; cA = a0; cB = tmp; }
    d2 = pointToSegmentDistSq2D(a1, b0, b1, tmp);
    if (d2 < bestD2) { bestD2 = d2; cA = a1; cB = tmp; }
    d2 = pointToSegmentDistSq2D(b0, a0, a1, tmp);
    if (d2 < bestD2) { bestD2 = d2; cA = tmp; cB = b0; }
    d2 = pointToSegmentDistSq2D(b1, a0, a1, tmp);
    if (d2 < bestD2) { bestD2 = d2; cA = tmp; cB = b1; }
    return bestD2;
}

// Compute an interior witness point for a loop (for even-odd nesting classification).
Vec2d loopWitnessPoint(const Loop2d& lp) {
    const size_t n = lp.pts.size();
    if (n < 3u) return n > 0u ? lp.pts[0] : Vec2d{};
    const f64 orient = lp.signedArea >= 0.0 ? 1.0 : -1.0;
    // Try midpoint of an edge nudged slightly inward along the inward normal
    for (size_t i = 0; i < n; ++i) {
        const Vec2d& a = lp.pts[i];
        const Vec2d& b = lp.pts[(i + 1u) % n];
        const Vec2d e = b - a;
        const f64 el = length(e);
        if (el <= 1e-9) continue;
        const Vec2d mid = (a + b) * 0.5;
        const Vec2d inN{-e.y / el * orient, e.x / el * orient};
        const f64 eps = std::min(1e-3, el * 0.05);
        const Vec2d cand = mid + inN * eps;
        if (pointInLoopEvenOdd(cand, lp.pts)) return cand;
    }
    // Fallback to centroid
    Vec2d sum{};
    for (const auto& p : lp.pts) sum = sum + p;
    return sum * (1.0 / static_cast<f64>(n));
}

bool isFiniteVec3(const Vec3d& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

void collectSegmentTouchParams(const Vec2d& a0, const Vec2d& a1,
                               const Vec2d& b0, const Vec2d& b1,
                               std::vector<f64>& outTs) {
    const Vec2d r = a1 - a0;
    const f64 r2 = dot(r, r);
    if (r2 <= 1e-24) return;
    const Vec2d s = b1 - b0;
    const f64 denom = cross2(r, s);
    if (std::abs(denom) > 1e-13 * std::sqrt(r2 * std::max(dot(s, s), 1e-24))) {
        const Vec2d qp = b0 - a0;
        const f64 t = cross2(qp, s) / denom;
        const f64 u = cross2(qp, r) / denom;
        if (t > 1e-9 && t < 1.0 - 1e-9 && u >= -1e-9 && u <= 1.0 + 1e-9) {
            outTs.push_back(t);
        }
    } else {
        Vec2d c{};
        for (const Vec2d& bp : {b0, b1}) {
            if (pointToSegmentDistSq2D(bp, a0, a1, c) <= 1e-12) {
                const f64 t = dot(bp - a0, r) / r2;
                if (t > 1e-9 && t < 1.0 - 1e-9) outTs.push_back(t);
            }
        }
    }
}

bool sampleCageWorld3D(const SplineCageData& rawCage, const Mat4d& worldMatrix, f64 coordScale,
                       std::vector<std::vector<Vec3d>>& outClosedLoops) {
    outClosedLoops.clear();
    if (rawCage.vertices.empty() || rawCage.segments.empty() || !std::isfinite(coordScale) || coordScale <= 0.0) {
        return false;
    }

    SplineCageData cage = rawCage;
    // Use tight sampling for accurate curved stock areas & clearances
    cage.approxAngle = std::clamp(std::min(std::isfinite(cage.approxAngle) && cage.approxAngle > 0.0 ? cage.approxAngle : 5.0, 3.0), 0.5, 10.0);

    std::vector<spline_edit::SampledPolyline> paths;
    if (!spline_sampling::sampleSplineCagePaths(cage, 1.0, paths)) return false;

    for (const auto& path : paths) {
        if (path.points.size() < 3u) continue;
        // Accept explicitly closed loops OR geometrically closed polylines
        const bool geomClosed = length(path.points.front() - path.points.back()) <= 1e-4;
        if (!path.closed && !geomClosed) continue;

        std::vector<Vec3d> loop;
        loop.reserve(path.points.size());
        for (const auto& pt : path.points) {
            const Vec3d wp = worldMatrix.transformPoint(pt * coordScale);
            if (!isFiniteVec3(wp)) return false;
            if (!loop.empty() && length(wp - loop.back()) <= 1e-7) continue;
            loop.push_back(wp);
        }
        if (loop.size() >= 2u && length(loop.front() - loop.back()) <= 1e-6) {
            loop.pop_back();
        }
        if (loop.size() >= 3u) {
            outClosedLoops.push_back(std::move(loop));
        }
    }
    return !outClosedLoops.empty();
}

SheetPlane fitSheetPlane(const std::vector<std::vector<Vec3d>>& sheetLoops) {
    SheetPlane plane{};
    if (sheetLoops.empty()) return plane;

    // Pick largest loop by Newell normal magnitude.
    Vec3d bestNormal{0.0, 1.0, 0.0};
    f64 bestArea2 = -1.0;
    Vec3d centroid{};
    for (const auto& lp : sheetLoops) {
        Vec3d n{};
        Vec3d sum{};
        const size_t m = lp.size();
        for (size_t i = 0; i < m; ++i) {
            const Vec3d& a = lp[i];
            const Vec3d& b = lp[(i + 1u) % m];
            n.x += (a.y - b.y) * (a.z + b.z);
            n.y += (a.z - b.z) * (a.x + b.x);
            n.z += (a.x - b.x) * (a.y + b.y);
            sum = sum + a;
        }
        const f64 mag = length(n);
        if (mag > bestArea2) {
            bestArea2 = mag;
            if (mag > 1e-12) bestNormal = n * (1.0 / mag);
            centroid = sum * (1.0 / static_cast<f64>(m));
        }
    }

    plane.origin = centroid;
    plane.n = bestNormal;
    // Choose a deterministic tangent basis aligned with world X / Z where possible
    Vec3d ref{1.0, 0.0, 0.0};
    if (std::abs(dot(ref, plane.n)) > 0.9) ref = {0.0, 0.0, 1.0};
    plane.u = normalize(ref - plane.n * dot(ref, plane.n));
    plane.v = normalize(cross(plane.n, plane.u));
    return plane;
}

Shape2d buildShape2D(const std::vector<std::vector<Vec3d>>& loops3D, const SheetPlane& plane) {
    Shape2d shape{};
    shape.loops.reserve(loops3D.size());
    for (const auto& lp3 : loops3D) {
        Loop2d lp2{};
        lp2.pts.reserve(lp3.size());
        for (const auto& p3 : lp3) {
            const Vec2d p2 = plane.project(p3);
            lp2.pts.push_back(p2);
            lp2.box.expand(p2);
        }
        f64 area2 = 0.0;
        f64 perim = 0.0;
        const size_t n = lp2.pts.size();
        for (size_t i = 0; i < n; ++i) {
            const Vec2d& a = lp2.pts[i];
            const Vec2d& b = lp2.pts[(i + 1u) % n];
            area2 += a.x * b.y - a.y * b.x;
            perim += length(b - a);
        }
        lp2.signedArea = 0.5 * area2;
        lp2.perimeter  = perim;
        if (std::abs(lp2.signedArea) <= 1e-9) continue;
        shape.box.expand(lp2.box);
        shape.perimeterMm += perim;
        shape.loops.push_back(std::move(lp2));
    }

    // Even-odd net area: a loop nested inside an even number of other loops adds area; odd subtracts (hole).
    f64 netArea = 0.0;
    for (size_t i = 0; i < shape.loops.size(); ++i) {
        const Vec2d w = loopWitnessPoint(shape.loops[i]);
        u32 depth = 0u;
        for (size_t j = 0; j < shape.loops.size(); ++j) {
            if (i == j) continue;
            if (std::abs(shape.loops[j].signedArea) <= std::abs(shape.loops[i].signedArea)) continue;
            if (pointInLoopEvenOdd(w, shape.loops[j].pts)) ++depth;
        }
        const f64 a = std::abs(shape.loops[i].signedArea);
        netArea += ((depth & 1u) == 0u) ? a : -a;
    }
    shape.areaMm2 = std::max(0.0, netArea);
    return shape;
}

struct ShapeDistResult {
    f64   gapMm       = 0.0;
    bool  overlapping = false;
    Vec2d pointA{};
    Vec2d pointB{};
};

ShapeDistResult shapeToShapeDistance(const Shape2d& a, const Shape2d& b) {
    ShapeDistResult out{};
    // 1. Check strict boundary crossing OR interior containment (even-odd aware so nested-in-hole parts are valid!)
    if (box2DistSq(a.box, b.box) <= 1e-12) {
        for (const auto& la : a.loops) {
            const size_t na = la.pts.size();
            for (const auto& lb : b.loops) {
                if (box2DistSq(la.box, lb.box) > 1e-12) continue;
                const size_t nb = lb.pts.size();
                for (size_t i = 0; i < na; ++i) {
                    const Vec2d& a0 = la.pts[i];
                    const Vec2d& a1 = la.pts[(i + 1u) % na];
                    for (size_t j = 0; j < nb; ++j) {
                        Vec2d hit{};
                        if (segmentsStrictlyCross2D(a0, a1, lb.pts[j], lb.pts[(j + 1u) % nb], hit)) {
                            out.overlapping = true;
                            out.gapMm = 0.0;
                            out.pointA = hit;
                            out.pointB = hit;
                            return out;
                        }
                    }
                }
            }
        }
        // Check if an interior witness of A lies strictly inside B (or vice versa)
        for (const auto& la : a.loops) {
            const Vec2d wa = loopWitnessPoint(la);
            if (pointInShapeEvenOdd(wa, a) && pointInShapeEvenOdd(wa, b)) {
                Vec2d cB{};
                if (pointToShapeEdgeDist(wa, b, cB) > 1e-6) {
                    out.overlapping = true;
                    out.gapMm = 0.0;
                    out.pointA = wa;
                    out.pointB = wa;
                    return out;
                }
            }
        }
        for (const auto& lb : b.loops) {
            const Vec2d wb = loopWitnessPoint(lb);
            if (pointInShapeEvenOdd(wb, b) && pointInShapeEvenOdd(wb, a)) {
                Vec2d cA{};
                if (pointToShapeEdgeDist(wb, a, cA) > 1e-6) {
                    out.overlapping = true;
                    out.gapMm = 0.0;
                    out.pointA = wb;
                    out.pointB = wb;
                    return out;
                }
            }
        }
        // Catch vertex-meeting overlaps where edge-0 witnesses stay disjoint and no edges strictly cross.
        auto checkVertsAndMidpoints = [&](const Shape2d& src, const Shape2d& dst) -> bool {
            std::vector<f64> ts;
            for (const auto& lp : src.loops) {
                const size_t nl = lp.pts.size();
                for (size_t i = 0; i < nl; ++i) {
                    const Vec2d& p0 = lp.pts[i];
                    if (pointInShapeEvenOdd(p0, dst)) {
                        Vec2d c{};
                        if (pointToShapeEdgeDist(p0, dst, c) > 1e-6) {
                            out.overlapping = true;
                            out.gapMm = 0.0;
                            out.pointA = p0;
                            out.pointB = p0;
                            return true;
                        }
                    }
                    const Vec2d& p1 = lp.pts[(i + 1u) % nl];
                    Box2d eb; eb.expand(p0); eb.expand(p1);
                    ts.clear();
                    ts.push_back(0.0);
                    ts.push_back(1.0);
                    for (const auto& dlp : dst.loops) {
                        if (box2DistSq(eb, dlp.box) > 1e-12) continue;
                        const size_t dn = dlp.pts.size();
                        for (size_t j = 0; j < dn; ++j) {
                            collectSegmentTouchParams(p0, p1, dlp.pts[j], dlp.pts[(j + 1u) % dn], ts);
                        }
                    }
                    std::sort(ts.begin(), ts.end());
                    for (size_t k = 0; k + 1u < ts.size(); ++k) {
                        if (ts[k + 1u] - ts[k] <= 1e-7) continue;
                        const Vec2d mid = p0 + (p1 - p0) * (0.5 * (ts[k] + ts[k + 1u]));
                        if (pointInShapeEvenOdd(mid, dst)) {
                            Vec2d c{};
                            if (pointToShapeEdgeDist(mid, dst, c) > 1e-6) {
                                out.overlapping = true;
                                out.gapMm = 0.0;
                                out.pointA = mid;
                                out.pointB = mid;
                                return true;
                            }
                        }
                    }
                }
            }
            return false;
        };
        if (checkVertsAndMidpoints(a, b) || checkVertsAndMidpoints(b, a)) return out;
    }

    // 2. Minimum segment-to-segment distance across all loops
    f64 bestD2 = kInf;
    Vec2d bestA{}, bestB{};
    for (const auto& la : a.loops) {
        const size_t na = la.pts.size();
        for (const auto& lb : b.loops) {
            if (box2DistSq(la.box, lb.box) >= bestD2) continue;
            const size_t nb = lb.pts.size();
            for (size_t i = 0; i < na; ++i) {
                const Vec2d& a0 = la.pts[i];
                const Vec2d& a1 = la.pts[(i + 1u) % na];
                Box2d segBoxA;
                segBoxA.expand(a0);
                segBoxA.expand(a1);
                if (box2DistSq(segBoxA, lb.box) >= bestD2) continue;
                for (size_t j = 0; j < nb; ++j) {
                    Vec2d cA{}, cB{};
                    const f64 d2 = segmentSegmentDistSq2D(a0, a1, lb.pts[j], lb.pts[(j + 1u) % nb], cA, cB);
                    if (d2 < bestD2) {
                        bestD2 = d2;
                        bestA = cA;
                        bestB = cB;
                        if (bestD2 == 0.0) break;
                    }
                }
                if (bestD2 == 0.0) break;
            }
            if (bestD2 == 0.0) break;
        }
        if (bestD2 == 0.0) break;
    }

    out.gapMm = std::sqrt(std::max(0.0, bestD2));
    out.pointA = bestA;
    out.pointB = bestB;
    return out;
}

} // namespace

StockSheetReport auditStockSheet(const StockSheetInput& input) {
    StockSheetReport rep{};
    rep.id = input.id;
    rep.name = input.name;
    if (!std::isfinite(input.cutterAllowanceMm) || !std::isfinite(input.edgeAllowanceMm) ||
        !std::isfinite(input.coordScale) || input.coordScale <= 0.0) {
        rep.error = "Stock audit allowances and coordScale must be finite";
        return rep;
    }
    rep.cutterAllowanceMm = std::max(0.0, input.cutterAllowanceMm);
    rep.edgeAllowanceMm   = std::max(0.0, input.edgeAllowanceMm);

    std::vector<std::vector<Vec3d>> sheetLoops3D;
    if (!sampleCageWorld3D(input.sheetCage, input.worldMatrix, input.coordScale, sheetLoops3D)) {
        rep.error = "Stock sheet spline contains no closed boundary loops";
        return rep;
    }

    const SheetPlane plane = fitSheetPlane(sheetLoops3D);
    const Shape2d sheetShape = buildShape2D(sheetLoops3D, plane);
    if (!(sheetShape.areaMm2 > 1e-6)) {
        rep.error = "Stock sheet spline has zero enclosed area";
        return rep;
    }

    rep.sheetAreaMm2  = sheetShape.areaMm2;
    rep.sheetWidthMm  = sheetShape.box.mx.x - sheetShape.box.mn.x;
    rep.sheetHeightMm = sheetShape.box.mx.y - sheetShape.box.mn.y;

    const size_t n = input.contours.size();
    std::vector<Shape2d> shapes(n);
    rep.contours.resize(n);

    for (size_t i = 0; i < n; ++i) {
        const auto& cin = input.contours[i];
        auto& cout = rep.contours[i];
        cout.id = cin.id;
        cout.name = cin.name;
        cout.consumerCount = cin.consumerCount;
        cout.consumerIds = cin.consumerIds;
        cout.consumed = (cin.consumerCount > 0u);
        cout.minGapToPeerMm = -1.0;

        std::vector<std::vector<Vec3d>> cLoops3D;
        if (!sampleCageWorld3D(cin.cage, cin.worldMatrix, cin.coordScale, cLoops3D)) continue;

        shapes[i] = buildShape2D(cLoops3D, plane);
        cout.areaMm2     = shapes[i].areaMm2;
        cout.perimeterMm = shapes[i].perimeterMm;
        if (!shapes[i].loops.empty()) {
            cout.widthMm  = shapes[i].box.mx.x - shapes[i].box.mn.x;
            cout.heightMm = shapes[i].box.mx.y - shapes[i].box.mn.y;
        }
        cout.spare = (!cout.consumed && cout.areaMm2 > 1e-6);

        if (cout.consumed) {
            rep.installedAreaMm2 += cout.areaMm2;
            ++rep.installedCount;
        } else if (cout.spare) {
            rep.spareAreaMm2 += cout.areaMm2;
            ++rep.spareCount;
        }

        // Check contour containment inside sheet & distance to sheet border
        if (!shapes[i].loops.empty()) {
            bool anyOutside = false;
            Vec2d outsidePt{};
            Vec2d closestBorderPt{};
            f64 maxOutsideDist = 0.0;
            f64 minEdgeDistSq = kInf;
            Vec2d bestContourEdgePt{};
            Vec2d bestSheetEdgePt{};
            std::vector<f64> edgeTs;

            for (const auto& lp : shapes[i].loops) {
                const size_t m = lp.pts.size();
                for (size_t pi = 0; pi < m; ++pi) {
                    const Vec2d& pt = lp.pts[pi];
                    const Vec2d& ptNext = lp.pts[(pi + 1u) % m];
                    Vec2d borderPt{};
                    const f64 ed = pointToShapeEdgeDist(pt, sheetShape, borderPt);
                    if (!pointInShapeEvenOdd(pt, sheetShape) && ed > 1e-4) {
                        anyOutside = true;
                        if (ed > maxOutsideDist) {
                            maxOutsideDist = ed;
                            outsidePt = pt;
                            closestBorderPt = borderPt;
                        }
                    }
                    Box2d segBox; segBox.expand(pt); segBox.expand(ptNext);
                    edgeTs.clear();
                    edgeTs.push_back(0.0);
                    edgeTs.push_back(1.0);
                    for (const auto& slp : sheetShape.loops) {
                        const size_t sm = slp.pts.size();
                        if (box2DistSq(segBox, slp.box) < minEdgeDistSq) {
                            for (size_t sj = 0; sj < sm; ++sj) {
                                Vec2d cA{}, cB{};
                                const f64 d2 = segmentSegmentDistSq2D(pt, ptNext, slp.pts[sj], slp.pts[(sj + 1u) % sm], cA, cB);
                                if (d2 < minEdgeDistSq) {
                                    minEdgeDistSq = d2;
                                    bestContourEdgePt = cA;
                                    bestSheetEdgePt = cB;
                                }
                            }
                        }
                        if (box2DistSq(segBox, slp.box) <= 1e-12) {
                            for (size_t sj = 0; sj < sm; ++sj) {
                                const Vec2d& s0 = slp.pts[sj];
                                const Vec2d& s1 = slp.pts[(sj + 1u) % sm];
                                Vec2d hit{};
                                if (segmentsStrictlyCross2D(pt, ptNext, s0, s1, hit)) {
                                    anyOutside = true;
                                    if (maxOutsideDist <= 0.0) {
                                        outsidePt = hit;
                                        closestBorderPt = hit;
                                    }
                                }
                                collectSegmentTouchParams(pt, ptNext, s0, s1, edgeTs);
                            }
                        }
                    }
                    // Catch edges straddling a concave sheet bay through reflex vertices.
                    std::sort(edgeTs.begin(), edgeTs.end());
                    for (size_t k = 0; k + 1u < edgeTs.size(); ++k) {
                        if (edgeTs[k + 1u] - edgeTs[k] <= 1e-7) continue;
                        const Vec2d mid = pt + (ptNext - pt) * (0.5 * (edgeTs[k] + edgeTs[k + 1u]));
                        if (!pointInShapeEvenOdd(mid, sheetShape)) {
                            Vec2d mp{};
                            const f64 md = pointToShapeEdgeDist(mid, sheetShape, mp);
                            if (md > 1e-4) {
                                anyOutside = true;
                                if (md > maxOutsideDist) {
                                    maxOutsideDist = md;
                                    outsidePt = mid;
                                    closestBorderPt = mp;
                                }
                            }
                        }
                    }
                }
                const Vec2d cw = loopWitnessPoint(lp);
                if (pointInShapeEvenOdd(cw, shapes[i]) && !pointInShapeEvenOdd(cw, sheetShape)) {
                    Vec2d mp{};
                    const f64 md = pointToShapeEdgeDist(cw, sheetShape, mp);
                    if (md > 1e-4) {
                        anyOutside = true;
                        if (md > maxOutsideDist) {
                            maxOutsideDist = md;
                            outsidePt = cw;
                            closestBorderPt = mp;
                        }
                    }
                }
            }
            // Catch reflex sheet vertices and interior sheet holes enveloped by this contour.
            for (const auto& slp : sheetShape.loops) {
                for (const Vec2d& sv : slp.pts) {
                    if (pointInShapeEvenOdd(sv, shapes[i])) {
                        Vec2d cp{};
                        const f64 cd = pointToShapeEdgeDist(sv, shapes[i], cp);
                        if (cd > 1e-4) {
                            anyOutside = true;
                            if (cd > maxOutsideDist) {
                                maxOutsideDist = cd;
                                outsidePt = sv;
                                closestBorderPt = sv;
                            }
                        }
                    }
                }
                const Vec2d hw = loopWitnessPoint(slp);
                if (!pointInShapeEvenOdd(hw, sheetShape) && pointInShapeEvenOdd(hw, shapes[i])) {
                    Vec2d hp{};
                    const f64 hd = pointToShapeEdgeDist(hw, sheetShape, hp);
                    anyOutside = true;
                    if (hd > maxOutsideDist) {
                        maxOutsideDist = hd;
                        outsidePt = hw;
                        closestBorderPt = hp;
                    }
                }
            }
            const f64 minEdgeDist = std::sqrt(std::max(0.0, minEdgeDistSq));

            if (anyOutside) {
                cout.outOfBounds = true;
                cout.minGapToEdgeMm = -maxOutsideDist;
                StockClearanceViolation v{};
                v.kind = "out-of-bounds";
                v.idA = cout.id;
                v.nameA = cout.name;
                v.idB = rep.id;
                v.nameB = rep.name;
                v.gapMm = -maxOutsideDist;
                v.requiredMm = rep.edgeAllowanceMm;
                v.overlapping = true;
                v.pointA = plane.unproject(outsidePt);
                v.pointB = plane.unproject(closestBorderPt);
                rep.clearanceViolations.push_back(std::move(v));
            } else {
                cout.minGapToEdgeMm = std::isfinite(minEdgeDist) ? minEdgeDist : 0.0;
                if (input.checkSheetEdge && rep.edgeAllowanceMm > 0.0 &&
                    cout.minGapToEdgeMm < rep.edgeAllowanceMm - 1e-5) {
                    StockClearanceViolation v{};
                    v.kind = "contour-edge";
                    v.idA = cout.id;
                    v.nameA = cout.name;
                    v.idB = rep.id;
                    v.nameB = rep.name;
                    v.gapMm = cout.minGapToEdgeMm;
                    v.requiredMm = rep.edgeAllowanceMm;
                    v.overlapping = false;
                    v.pointA = plane.unproject(bestContourEdgePt);
                    v.pointB = plane.unproject(bestSheetEdgePt);
                    rep.clearanceViolations.push_back(std::move(v));
                }
            }
        }
    }

    // Pairwise contour-to-contour clearance check
    f64 globalMinGap = kInf;
    for (size_t i = 0; i < n; ++i) {
        if (shapes[i].loops.empty()) continue;
        for (size_t j = i + 1u; j < n; ++j) {
            if (shapes[j].loops.empty()) continue;
            const ShapeDistResult sd = shapeToShapeDistance(shapes[i], shapes[j]);
            if (sd.gapMm < globalMinGap) globalMinGap = sd.gapMm;
            if (rep.contours[i].minGapToPeerMm < 0.0 || sd.gapMm < rep.contours[i].minGapToPeerMm) {
                rep.contours[i].minGapToPeerMm = sd.gapMm;
            }
            if (rep.contours[j].minGapToPeerMm < 0.0 || sd.gapMm < rep.contours[j].minGapToPeerMm) {
                rep.contours[j].minGapToPeerMm = sd.gapMm;
            }
            if (sd.overlapping || (rep.cutterAllowanceMm > 0.0 && sd.gapMm < rep.cutterAllowanceMm - 1e-5)) {
                StockClearanceViolation v{};
                v.kind = "contour-contour";
                v.idA = rep.contours[i].id;
                v.nameA = rep.contours[i].name;
                v.idB = rep.contours[j].id;
                v.nameB = rep.contours[j].name;
                v.gapMm = sd.gapMm;
                v.requiredMm = rep.cutterAllowanceMm;
                v.overlapping = sd.overlapping;
                v.pointA = plane.unproject(sd.pointA);
                v.pointB = plane.unproject(sd.pointB);
                rep.clearanceViolations.push_back(std::move(v));
            }
        }
    }

    rep.minContourGapMm = std::isfinite(globalMinGap) ? globalMinGap : -1.0;
    rep.totalUsedAreaMm2 = rep.installedAreaMm2 + rep.spareAreaMm2;
    rep.wasteAreaMm2 = std::max(0.0, rep.sheetAreaMm2 - rep.totalUsedAreaMm2);
    rep.installedYieldPct = (rep.installedAreaMm2 / rep.sheetAreaMm2) * 100.0;
    rep.spareYieldPct     = (rep.spareAreaMm2 / rep.sheetAreaMm2) * 100.0;
    rep.totalYieldPct     = (rep.totalUsedAreaMm2 / rep.sheetAreaMm2) * 100.0;
    rep.ok = true;
    return rep;
}

StockAuditBatchReport auditStockBatch(std::span<const StockSheetInput> sheets,
                                      f64 cutterAllowanceMm,
                                      f64 edgeAllowanceMm,
                                      bool checkSheetEdge) {
    StockAuditBatchReport out{};
    if (!std::isfinite(cutterAllowanceMm) || cutterAllowanceMm < 0.0 ||
        !std::isfinite(edgeAllowanceMm) || edgeAllowanceMm < 0.0) {
        out.error = "cutterAllowance and edgeAllowance must be finite and nonnegative";
        return out;
    }
    out.cutterAllowanceMm = cutterAllowanceMm;
    out.edgeAllowanceMm   = edgeAllowanceMm;
    out.sheets.reserve(sheets.size());

    for (const auto& sheet : sheets) {
        StockSheetInput inp = sheet;
        inp.cutterAllowanceMm = cutterAllowanceMm;
        inp.edgeAllowanceMm   = edgeAllowanceMm;
        inp.checkSheetEdge    = checkSheetEdge;
        auto rep = auditStockSheet(inp);
        if (!rep.ok) continue;

        const u32 sheetIdx = static_cast<u32>(out.sheets.size());
        out.summary.sheetAreaMm2     += rep.sheetAreaMm2;
        out.summary.installedAreaMm2 += rep.installedAreaMm2;
        out.summary.spareAreaMm2     += rep.spareAreaMm2;
        out.summary.installedCount   += rep.installedCount;
        out.summary.spareCount       += rep.spareCount;
        out.summary.violationCount   += static_cast<u32>(rep.clearanceViolations.size());

        for (u32 ci = 0; ci < static_cast<u32>(rep.contours.size()); ++ci) {
            if (rep.contours[ci].spare) out.spares.push_back({sheetIdx, ci});
        }
        for (u32 vi = 0; vi < static_cast<u32>(rep.clearanceViolations.size()); ++vi) {
            out.clearanceViolations.push_back({sheetIdx, vi});
        }
        out.sheets.push_back(std::move(rep));
    }

    out.summary.sheetCount       = static_cast<u32>(out.sheets.size());
    out.summary.totalUsedAreaMm2 = out.summary.installedAreaMm2 + out.summary.spareAreaMm2;
    out.summary.wasteAreaMm2     = std::max(0.0, out.summary.sheetAreaMm2 - out.summary.totalUsedAreaMm2);
    if (out.summary.sheetAreaMm2 > 0.0) {
        out.summary.installedYieldPct = (out.summary.installedAreaMm2 / out.summary.sheetAreaMm2) * 100.0;
        out.summary.spareYieldPct     = (out.summary.spareAreaMm2 / out.summary.sheetAreaMm2) * 100.0;
        out.summary.totalYieldPct     = (out.summary.totalUsedAreaMm2 / out.summary.sheetAreaMm2) * 100.0;
    }
    out.ok = true;
    return out;
}

} // namespace frame::stock_audit
