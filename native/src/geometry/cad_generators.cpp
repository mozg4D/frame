#include "geometry/cad_generators.hpp"

#include "geometry/spline_edit.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <unordered_set>

namespace frame::cad {

namespace {

f64 signedArea2D(const std::vector<Vec2d>& poly) {
    if (poly.size() < 3) return 0.0;
    f64 a = 0.0;
    for (size_t i = 0; i < poly.size(); ++i) {
        const Vec2d& p = poly[i];
        const Vec2d& q = poly[(i + 1) % poly.size()];
        a += p.x * q.y - q.x * p.y;
    }
    return 0.5 * a;
}

bool pointInPoly2D(Vec2d p, const std::vector<Vec2d>& poly) {
    bool inside = false;
    const size_t n = poly.size();
    for (size_t i = 0, j = n - 1; i < n; j = i++) {
        const Vec2d& a = poly[i];
        const Vec2d& b = poly[j];
        const bool intersect = ((a.y > p.y) != (b.y > p.y)) &&
                               (p.x < (b.x - a.x) * (p.y - a.y) / ((b.y - a.y) + 1e-30) + a.x);
        if (intersect) inside = !inside;
    }
    return inside;
}

bool pointInTri2D(Vec2d p, Vec2d a, Vec2d b, Vec2d c, f64 scale = 1.0) {
    const f64 tol = 1e-10 * scale * scale;
    const f64 c1 = cross2(b - a, p - a);
    const f64 c2 = cross2(c - b, p - b);
    const f64 c3 = cross2(a - c, p - c);
    return (c1 >= -tol && c2 >= -tol && c3 >= -tol);
}

bool pointInClosedTriUnoriented2D(Vec2d p, Vec2d a, Vec2d b, Vec2d c, f64 areaTol) {
    const f64 c1 = cross2(b - a, p - a);
    const f64 c2 = cross2(c - b, p - b);
    const f64 c3 = cross2(a - c, p - c);
    const bool hasNeg = (c1 < -areaTol) || (c2 < -areaTol) || (c3 < -areaTol);
    const bool hasPos = (c1 > areaTol) || (c2 > areaTol) || (c3 > areaTol);
    return !(hasNeg && hasPos);
}

bool segsIntersectProper2D(Vec2d a, Vec2d b, Vec2d c, Vec2d d, f64 scale = 1.0) {
    const f64 tol = 1e-10 * scale * scale;
    const f64 d1 = cross2(b - a, c - a);
    const f64 d2 = cross2(b - a, d - a);
    const f64 d3 = cross2(d - c, a - c);
    const f64 d4 = cross2(d - c, b - c);
    return ((d1 > tol && d2 < -tol) || (d1 < -tol && d2 > tol)) &&
           ((d3 > tol && d4 < -tol) || (d3 < -tol && d4 > tol));
}

// Ear-clipping triangulation of a single simple CCW polygon (indices into `verts`)
void earClipSimpleCCW(const std::vector<Vec2d>& verts,
                      std::vector<u32> ring,
                      std::vector<u32>& outTris,
                      f64 scale = 1.0) {
    if (ring.size() < 3) return;
    const f64 areaTol = 1e-12 * scale * scale;
    const f64 coinTol = 1e-10 * scale;
    u32 guard = static_cast<u32>(ring.size() * ring.size()) + 16u;
    while (ring.size() > 3 && guard-- > 0) {
        bool earFound = false;
        const size_t n = ring.size();
        for (size_t i = 0; i < n; ++i) {
            const u32 ia = ring[(i + n - 1) % n];
            const u32 ib = ring[i];
            const u32 ic = ring[(i + 1) % n];
            const Vec2d& a = verts[ia];
            const Vec2d& b = verts[ib];
            const Vec2d& c = verts[ic];
            if (cross2(b - a, c - a) <= areaTol) continue;

            bool containsOther = false;
            for (size_t k = 0; k < n; ++k) {
                const u32 ik = ring[k];
                if (ik == ia || ik == ib || ik == ic) continue;
                const Vec2d& p = verts[ik];
                // Skip coincident bridge vertices
                if (length(p - a) < coinTol || length(p - b) < coinTol || length(p - c) < coinTol) continue;
                if (pointInTri2D(p, a, b, c, scale)) {
                    containsOther = true;
                    break;
                }
            }
            if (containsOther) continue;

            outTris.push_back(ia);
            outTris.push_back(ib);
            outTris.push_back(ic);
            ring.erase(ring.begin() + static_cast<ptrdiff_t>(i));
            earFound = true;
            break;
        }
        if (!earFound) {
            // Degenerate/collinear fallback: clip best positive-area corner
            size_t bestI = 0;
            f64 bestArea = -1e30;
            const size_t n2 = ring.size();
            for (size_t i = 0; i < n2; ++i) {
                const f64 a2 = cross2(verts[ring[i]] - verts[ring[(i + n2 - 1) % n2]],
                                      verts[ring[(i + 1) % n2]] - verts[ring[(i + n2 - 1) % n2]]);
                if (a2 > bestArea) { bestArea = a2; bestI = i; }
            }
            outTris.push_back(ring[(bestI + n2 - 1) % n2]);
            outTris.push_back(ring[bestI]);
            outTris.push_back(ring[(bestI + 1) % n2]);
            ring.erase(ring.begin() + static_cast<ptrdiff_t>(bestI));
        }
    }
    if (ring.size() == 3) {
        outTris.push_back(ring[0]);
        outTris.push_back(ring[1]);
        outTris.push_back(ring[2]);
    }
}

// Compute robust best-fit orthonormal plane basis (origin, uAxis, vAxis, normal) for 3D polylines
void computeBestFitPlane(const std::vector<spline_edit::SampledPolyline>& polylines,
                         Vec3d& outOrigin,
                         Vec3d& outU,
                         Vec3d& outV,
                         Vec3d& outNormal) {
    Vec3d sum{0.0, 0.0, 0.0};
    size_t totalPts = 0;
    for (const auto& pl : polylines) {
        for (const auto& p : pl.points) { sum = sum + p; ++totalPts; }
    }
    outOrigin = totalPts > 0 ? (sum * (1.0 / static_cast<f64>(totalPts))) : Vec3d{0.0, 0.0, 0.0};

    // Newell's method across all loops for robust normal even on non-convex shapes
    Vec3d n{0.0, 0.0, 0.0};
    for (const auto& pl : polylines) {
        if (pl.points.size() < 3) continue;
        Vec3d loopN{0.0, 0.0, 0.0};
        for (size_t i = 0; i < pl.points.size(); ++i) {
            const Vec3d& a = pl.points[i];
            const Vec3d& b = pl.points[(i + 1) % pl.points.size()];
            loopN.x += (a.y - b.y) * (a.z + b.z);
            loopN.y += (a.z - b.z) * (a.x + b.x);
            loopN.z += (a.x - b.x) * (a.y + b.y);
        }
        if (dot(loopN, loopN) > dot(n, n)) n = loopN;
    }

    if (length(n) < 1e-8) {
        outNormal = {0.0, 0.0, 1.0};
    } else {
        outNormal = normalize(n);
    }

    // Match index.html profileNormal / ne(): canonicalize plane normal so its largest-magnitude component is positive!
    {
        int maxAxis = 0;
        if (std::abs(outNormal.y) > std::abs(outNormal.x)) maxAxis = 1;
        const f64 curMax = (maxAxis == 0) ? std::abs(outNormal.x) : std::abs(outNormal.y);
        if (std::abs(outNormal.z) > curMax) maxAxis = 2;
        const f64 domComp = (maxAxis == 0) ? outNormal.x : ((maxAxis == 1) ? outNormal.y : outNormal.z);
        if (domComp < 0.0) outNormal = -outNormal;
    }

    // Choose clean canonical U/V axes matching XY/XZ/YZ when axis-aligned
    if (std::abs(outNormal.z) > 0.999) {
        const f64 s = outNormal.z >= 0.0 ? 1.0 : -1.0;
        outNormal = {0.0, 0.0, s};
        outU = {1.0, 0.0, 0.0};
        outV = {0.0, s, 0.0};
    } else if (std::abs(outNormal.y) > 0.999) {
        const f64 s = outNormal.y >= 0.0 ? 1.0 : -1.0;
        outNormal = {0.0, s, 0.0};
        outU = {1.0, 0.0, 0.0};
        outV = {0.0, 0.0, -s};
    } else {
        const Vec3d ref = (std::abs(outNormal.y) < 0.9) ? Vec3d{0.0, 1.0, 0.0} : Vec3d{1.0, 0.0, 0.0};
        outU = normalize(cross(ref, outNormal));
        outV = normalize(cross(outNormal, outU));
    }
}

// Computes mitered 2D inward offset loop (inset > 0 shrinks CCW outer loops, expands CW hole loops!)
std::vector<Vec2d> offsetLoop2D(const std::vector<Vec2d>& loop, f64 inset) {
    const size_t n = loop.size();
    std::vector<Vec2d> out(n);
    if (n < 3 || std::abs(inset) < 1e-9) return loop;

    for (size_t i = 0; i < n; ++i) {
        const Vec2d& pPrev = loop[(i + n - 1) % n];
        const Vec2d& pCur  = loop[i];
        const Vec2d& pNext = loop[(i + 1) % n];

        Vec2d e0 = pCur - pPrev;
        Vec2d e1 = pNext - pCur;
        const f64 l0 = length(e0);
        const f64 l1 = length(e1);
        if (l0 < 1e-10 || l1 < 1e-10) {
            out[i] = pCur;
            continue;
        }
        e0 = e0 * (1.0 / l0);
        e1 = e1 * (1.0 / l1);

        // Left-hand inward normal for CCW outer (and outward-into-material for CW hole!)
        const Vec2d n0{-e0.y, e0.x};
        const Vec2d n1{-e1.y, e1.x};
        Vec2d bis = n0 + n1;
        const f64 bLen = length(bis);
        if (bLen < 1e-8) {
            out[i] = pCur + n0 * inset;
        } else {
            bis = bis * (1.0 / bLen);
            const f64 cosHalf = std::max(dot(bis, n0), 0.35); // Clamp miter spike at sharp corners
            out[i] = pCur + bis * (inset / cosHalf);
        }
    }
    return out;
}

Vec2d cleanAndNormalizePoly(std::vector<Vec2d>& pts, std::vector<u8>* isKnot = nullptr, std::vector<u32>* origIdx = nullptr, f64 dedupEps = 1e-9) {
    std::vector<Vec2d> dedup;
    std::vector<u8>    dedupK;
    std::vector<u32>   dedupO;
    dedup.reserve(pts.size());
    const bool hasK = (isKnot && isKnot->size() == pts.size());
    const bool hasO = (origIdx && origIdx->size() == pts.size());
    if (hasK) dedupK.reserve(pts.size());
    if (hasO) dedupO.reserve(pts.size());
    for (size_t i = 0; i < pts.size(); ++i) {
        const auto& p = pts[i];
        if (dedup.empty() || length(p - dedup.back()) > dedupEps) {
            dedup.push_back(p);
            if (hasK) dedupK.push_back((*isKnot)[i]);
            if (hasO) dedupO.push_back((*origIdx)[i]);
        } else if (hasK && (*isKnot)[i]) {
            dedupK.back() = 1u;
        }
    }
    if (dedup.size() >= 2 && length(dedup.front() - dedup.back()) < dedupEps) {
        if (hasK && dedupK.back()) dedupK.front() = 1u;
        dedup.pop_back();
        if (hasK) dedupK.pop_back();
        if (hasO) dedupO.pop_back();
    }
    pts = std::move(dedup);
    if (hasK) *isKnot = std::move(dedupK);
    if (hasO) *origIdx = std::move(dedupO);
    return pts.empty() ? Vec2d{} : pts[0];
}

inline u8 flipTriEdgeMask(u8 ef) {
    // Swapping (v1 <-> v2): bit0(bc) stays bit0, bit1(ca) <-> bit2(ab)
    return static_cast<u8>((ef & 1u) | ((ef & 2u) << 1u) | ((ef & 4u) >> 1u));
}

bool cageIsFinite(const SplineCageData& c) {
    for (const auto& v : c.vertices) {
        if (!std::isfinite(v.pos.x) || !std::isfinite(v.pos.y) || !std::isfinite(v.pos.z)) return false;
    }
    for (const auto& s : c.segments) {
        if (!std::isfinite(s.ha.x) || !std::isfinite(s.ha.y) || !std::isfinite(s.ha.z) ||
            !std::isfinite(s.hb.x) || !std::isfinite(s.hb.y) || !std::isfinite(s.hb.z)) return false;
    }
    return true;
}

bool validTriScaleRel(Vec3f a, Vec3f b, Vec3f c) {
    const Vec3d ab{static_cast<f64>(b.x) - a.x, static_cast<f64>(b.y) - a.y, static_cast<f64>(b.z) - a.z};
    const Vec3d ac{static_cast<f64>(c.x) - a.x, static_cast<f64>(c.y) - a.y, static_cast<f64>(c.z) - a.z};
    const Vec3d nd = cross(ab, ac);
    const f64 n2 = dot(nd, nd);
    const f64 maxE2 = std::max(dot(ab, ab), dot(ac, ac));
    return (maxE2 > 0.0) && std::isfinite(n2) && (n2 > maxE2 * maxE2 * 1e-18);
}

} // namespace

bool triangulatePolygons2D(const std::vector<std::vector<Vec2d>>& rawLoops,
                           std::vector<Vec2d>& outVerts,
                           std::vector<u32>& outTriIndices,
                           std::vector<u8>* outTriEdgeFlags,
                           std::vector<u32>* outVertOrigIdx) {
    outVerts.clear();
    outTriIndices.clear();
    if (outTriEdgeFlags) outTriEdgeFlags->clear();
    if (outVertOrigIdx)  outVertOrigIdx->clear();

    struct LoopInfo {
        std::vector<Vec2d> pts;
        std::vector<u32>   origIdx;
        f64                absArea = 0.0;
        u32                depth   = 0;
        i32                parent  = -1;
        u32                baseIdx = 0;
    };

    Vec2d bMin{std::numeric_limits<f64>::max(), std::numeric_limits<f64>::max()};
    Vec2d bMax{-std::numeric_limits<f64>::max(), -std::numeric_limits<f64>::max()};
    for (const auto& lp : rawLoops) {
        for (const auto& p : lp) {
            if (!std::isfinite(p.x) || !std::isfinite(p.y)) return false;
            bMin.x = std::min(bMin.x, p.x); bMin.y = std::min(bMin.y, p.y);
            bMax.x = std::max(bMax.x, p.x); bMax.y = std::max(bMax.y, p.y);
        }
    }
    if (bMin.x > bMax.x) return false;
    const f64 triScale = std::max({bMax.x - bMin.x, bMax.y - bMin.y, 1e-12});
    const f64 dedupTol = 1e-9 * triScale;
    const f64 areaMin  = 1e-14 * triScale * triScale;
    const f64 areaTol  = 1e-10 * triScale * triScale;

    std::vector<LoopInfo> loops;
    u32 flatBase = 0u;
    for (auto lp : rawLoops) {
        const u32 rawSize = static_cast<u32>(lp.size());
        std::vector<u32> oi(rawSize);
        for (u32 k = 0; k < rawSize; ++k) oi[k] = flatBase + k;
        flatBase += rawSize;
        cleanAndNormalizePoly(lp, nullptr, &oi, dedupTol);
        if (lp.size() < 3) continue;
        const f64 area = signedArea2D(lp);
        if (std::abs(area) < areaMin) continue;
        LoopInfo info{};
        info.pts     = std::move(lp);
        info.origIdx = std::move(oi);
        info.absArea = std::abs(area);
        loops.push_back(std::move(info));
    }
    if (loops.empty()) return false;

    // Sort descending by area so outer loops come before inner holes
    std::sort(loops.begin(), loops.end(), [](const LoopInfo& a, const LoopInfo& b) {
        return a.absArea > b.absArea;
    });

    // Determine containment hierarchy (even depth = solid outer CCW, odd depth = hole CW)
    for (size_t i = 0; i < loops.size(); ++i) {
        for (size_t j = 0; j < i; ++j) {
            if (pointInPoly2D(loops[i].pts[0], loops[j].pts)) {
                loops[i].depth++;
                loops[i].parent = static_cast<i32>(j); // Smallest enclosing loop because sorted descending!
            }
        }
        const f64 area = signedArea2D(loops[i].pts);
        const bool wantCCW = ((loops[i].depth & 1u) == 0u);
        if ((wantCCW && area < 0.0) || (!wantCCW && area > 0.0)) {
            std::reverse(loops[i].pts.begin(), loops[i].pts.end());
            std::reverse(loops[i].origIdx.begin(), loops[i].origIdx.end());
        }
        loops[i].baseIdx = static_cast<u32>(outVerts.size());
        for (size_t k = 0; k < loops[i].pts.size(); ++k) {
            outVerts.push_back(loops[i].pts[k]);
            if (outVertOrigIdx) outVertOrigIdx->push_back(loops[i].origIdx[k]);
        }
    }

    // For each outer loop (even depth), bridge its direct odd-depth holes into one simple CCW ring
    for (size_t oi = 0; oi < loops.size(); ++oi) {
        if ((loops[oi].depth & 1u) != 0u) continue;

        std::vector<u32> ring;
        ring.reserve(loops[oi].pts.size());
        for (u32 k = 0; k < loops[oi].pts.size(); ++k) ring.push_back(loops[oi].baseIdx + k);

        // Collect direct child holes & sort them by rightmost vertex X descending (guarantees clean visibility bridge!)
        struct HoleEntry {
            size_t loopIdx;
            u32    rightmostLocal;
            f64    maxX;
        };
        std::vector<HoleEntry> holes;
        for (size_t hi = 0; hi < loops.size(); ++hi) {
            if (loops[hi].parent != static_cast<i32>(oi)) continue;
            u32 bestK = 0;
            f64 maxX = -std::numeric_limits<f64>::max();
            for (u32 k = 0; k < loops[hi].pts.size(); ++k) {
                if (loops[hi].pts[k].x > maxX) { maxX = loops[hi].pts[k].x; bestK = k; }
            }
            holes.push_back({hi, bestK, maxX});
        }
        std::sort(holes.begin(), holes.end(), [](const HoleEntry& a, const HoleEntry& b) {
            return a.maxX > b.maxX;
        });

        for (const auto& h : holes) {
            const auto& hl = loops[h.loopIdx];
            const u32 holeStartV = hl.baseIdx + h.rightmostLocal;
            const Vec2d hm = outVerts[holeStartV];

            // Eberly's horizontal +X ray visibility bridge guaranteed not to cross any hole or outer edge.
            auto chooseRingPosForVertex = [&](u32 targetV) -> size_t {
                auto angCCW = [](Vec2d from, Vec2d to) -> f64 {
                    f64 a = std::atan2(cross2(from, to), dot(from, to));
                    if (a < 0.0) a += 2.0 * kPiD;
                    return a;
                };
                const size_t rn = ring.size();
                size_t bestPos = 0;
                bool foundPos = false;
                bool foundInCone = false;
                f64 bestCenterDist = std::numeric_limits<f64>::max();
                const Vec2d cur = outVerts[targetV];
                const Vec2d dir = hm - cur;
                for (size_t ri = 0; ri < rn; ++ri) {
                    if (ring[ri] != targetV) continue;
                    const Vec2d vPrev = outVerts[ring[(ri + rn - 1u) % rn]] - cur;
                    const Vec2d vNext = outVerts[ring[(ri + 1u) % rn]] - cur;
                    f64 wedge = angCCW(vNext, vPrev);
                    if (wedge <= 1e-12) wedge = 2.0 * kPiD;
                    const f64 dAng = angCCW(vNext, dir);
                    const bool inCone = (dAng <= wedge + 1e-9);
                    const f64 centerDist = std::abs(dAng - 0.5 * wedge);
                    if (!foundPos || (inCone && !foundInCone) || (inCone == foundInCone && centerDist < bestCenterDist)) {
                        foundPos = true;
                        foundInCone = inCone;
                        bestCenterDist = centerDist;
                        bestPos = ri;
                    }
                }
                return bestPos;
            };

            size_t bestRingPos = 0;
            bool foundVisible = false;
            const size_t rn = ring.size();
            f64 bestX = std::numeric_limits<f64>::max();
            Vec2d hitI{};
            bool hitIsVertex = false;
            u32 hitVert = 0u;
            u32 hitEdgeA = 0u, hitEdgeB = 0u;

            for (size_t ei = 0; ei < rn; ++ei) {
                const u32 ea = ring[ei];
                const u32 eb = ring[(ei + 1u) % rn];
                const Vec2d a = outVerts[ea];
                const Vec2d b = outVerts[eb];
                if (std::abs(b.y - a.y) <= dedupTol * 1e-3) {
                    if (std::abs(a.y - hm.y) <= dedupTol && std::max(a.x, b.x) >= hm.x - dedupTol) {
                        const f64 xInt = std::max(hm.x, std::min(a.x, b.x));
                        if (xInt < bestX - dedupTol) {
                            bestX = xInt;
                            hitI = {xInt, hm.y};
                            foundVisible = true;
                            if (length(a - hitI) <= dedupTol) { hitIsVertex = true; hitVert = ea; }
                            else if (length(b - hitI) <= dedupTol) { hitIsVertex = true; hitVert = eb; }
                            else { hitIsVertex = false; hitEdgeA = ea; hitEdgeB = eb; }
                        }
                    }
                    continue;
                }
                if ((a.y <= hm.y && b.y >= hm.y) || (b.y <= hm.y && a.y >= hm.y)) {
                    const f64 t = std::clamp((hm.y - a.y) / (b.y - a.y), 0.0, 1.0);
                    const f64 xInt = a.x + t * (b.x - a.x);
                    if (xInt < hm.x - dedupTol) continue;
                    if (xInt < bestX - dedupTol) {
                        bestX = xInt;
                        hitI = {xInt, hm.y};
                        foundVisible = true;
                        if (length(a - hitI) <= dedupTol) { hitIsVertex = true; hitVert = ea; }
                        else if (length(b - hitI) <= dedupTol) { hitIsVertex = true; hitVert = eb; }
                        else { hitIsVertex = false; hitEdgeA = ea; hitEdgeB = eb; }
                    }
                }
            }

            if (foundVisible) {
                u32 targetV = hitVert;
                if (!hitIsVertex) {
                    const Vec2d pa = outVerts[hitEdgeA];
                    const Vec2d pb = outVerts[hitEdgeB];
                    const bool pickA = (pa.x > pb.x) || (pa.x == pb.x && pa.y > pb.y);
                    const u32 pVert = pickA ? hitEdgeA : hitEdgeB;
                    const Vec2d P = pickA ? pa : pb;

                    f64 bestAng = std::numeric_limits<f64>::max();
                    f64 bestDist = std::numeric_limits<f64>::max();
                    bool foundReflex = false;
                    bool foundAny = false;
                    u32 bestCand = pVert;
                    for (size_t ri = 0; ri < rn; ++ri) {
                        const u32 rvIdx = ring[ri];
                        if (rvIdx == pVert) continue;
                        const Vec2d R = outVerts[rvIdx];
                        if (R.x < hm.x - dedupTol || length(R - hm) <= dedupTol) continue;
                        if (!pointInClosedTriUnoriented2D(R, hm, hitI, P, areaTol)) continue;
                        const Vec2d vPrev = outVerts[ring[(ri + rn - 1u) % rn]];
                        const Vec2d vNext = outVerts[ring[(ri + 1u) % rn]];
                        const bool isReflex = (cross2(R - vPrev, vNext - R) < -areaTol);
                        const f64 ang = std::atan2(std::abs(R.y - hm.y), R.x - hm.x);
                        const f64 d = length(R - hm);
                        if (!foundAny || (isReflex && !foundReflex) ||
                            (isReflex == foundReflex && (ang < bestAng - 1e-12 || (std::abs(ang - bestAng) <= 1e-12 && d < bestDist)))) {
                            foundAny = true;
                            foundReflex = isReflex;
                            bestAng = ang;
                            bestDist = d;
                            bestCand = rvIdx;
                        }
                    }
                    targetV = bestCand;
                }
                bestRingPos = chooseRingPosForVertex(targetV);
            } else {
                // Safe degenerate fallback: require rv.x >= hm.x, non-crossing vs ring and hole, midpoint inside outer and outside hole.
                f64 bestDist = std::numeric_limits<f64>::max();
                const size_t hn = hl.pts.size();
                for (size_t ri = 0; ri < rn; ++ri) {
                    const Vec2d rv = outVerts[ring[ri]];
                    if (rv.x < hm.x - dedupTol) continue;
                    const f64 dist = length(rv - hm);
                    bool blocked = false;
                    for (size_t ei = 0; ei < rn; ++ei) {
                        const u32 ea = ring[ei], eb = ring[(ei + 1u) % rn];
                        if (ea == ring[ri] || eb == ring[ri]) continue;
                        if (segsIntersectProper2D(hm, rv, outVerts[ea], outVerts[eb], triScale)) { blocked = true; break; }
                    }
                    if (!blocked) {
                        for (size_t hi = 0; hi < hn; ++hi) {
                            const u32 ha = hl.baseIdx + static_cast<u32>(hi);
                            const u32 hb = hl.baseIdx + static_cast<u32>((hi + 1u) % hn);
                            if (ha == holeStartV || hb == holeStartV) continue;
                            if (segsIntersectProper2D(hm, rv, outVerts[ha], outVerts[hb], triScale)) { blocked = true; break; }
                        }
                    }
                    const Vec2d mid = (hm + rv) * 0.5;
                    if (!blocked && pointInPoly2D(mid, loops[oi].pts) && !pointInPoly2D(mid, hl.pts) && dist < bestDist) {
                        bestDist = dist;
                        bestRingPos = ri;
                        foundVisible = true;
                    }
                }
                if (!foundVisible) {
                    for (size_t ri = 0; ri < rn; ++ri) {
                        const f64 dist = length(outVerts[ring[ri]] - hm);
                        if (dist < bestDist) { bestDist = dist; bestRingPos = ri; }
                    }
                }
            }

            // Splice hole ring into outer ring at bestRingPos via zero-area bridge
            const u32 bridgeOuterV = ring[bestRingPos];
            std::vector<u32> splice;
            splice.reserve(hl.pts.size() + 2);
            for (u32 k = 0; k < hl.pts.size(); ++k) {
                splice.push_back(hl.baseIdx + ((h.rightmostLocal + k) % static_cast<u32>(hl.pts.size())));
            }
            splice.push_back(holeStartV);
            splice.push_back(bridgeOuterV);
            ring.insert(ring.begin() + static_cast<ptrdiff_t>(bestRingPos + 1), splice.begin(), splice.end());
        }

        earClipSimpleCCW(outVerts, std::move(ring), outTriIndices, triScale);
    }

    if (outTriEdgeFlags && !outTriIndices.empty()) {
        std::unordered_set<u64> boundaryEdges;
        boundaryEdges.reserve(outVerts.size() * 2u);
        auto edgeKey = [](u32 a, u32 b) -> u64 {
            const u32 lo = std::min(a, b);
            const u32 hi = std::max(a, b);
            return (static_cast<u64>(lo) << 32u) | static_cast<u64>(hi);
        };
        for (const auto& lp : loops) {
            const u32 m = static_cast<u32>(lp.pts.size());
            for (u32 k = 0; k < m; ++k) {
                boundaryEdges.insert(edgeKey(lp.baseIdx + k, lp.baseIdx + ((k + 1u) % m)));
            }
        }
        const size_t triCount = outTriIndices.size() / 3u;
        outTriEdgeFlags->reserve(triCount);
        for (size_t t = 0; t < triCount; ++t) {
            const u32 i0 = outTriIndices[t * 3u + 0u];
            const u32 i1 = outTriIndices[t * 3u + 1u];
            const u32 i2 = outTriIndices[t * 3u + 2u];
            u8 ef = 0u;
            if (boundaryEdges.contains(edgeKey(i1, i2))) ef |= 1u; // bc opp v0
            if (boundaryEdges.contains(edgeKey(i2, i0))) ef |= 2u; // ca opp v1
            if (boundaryEdges.contains(edgeKey(i0, i1))) ef |= 4u; // ab opp v2
            outTriEdgeFlags->push_back(ef);
        }
    }

    return !outTriIndices.empty();
}

// =============================================================================
// 1. Parametric Extrude (with holes & rounded/chamfered bevels)
// =============================================================================

bool generateExtrude(const SplineCageData& profileCage,
                     const ExtrudeParams& params,
                     CanonicalMesh& outMesh) {
    outMesh = CanonicalMesh{};
    outMesh.name = "Extrude";

    if (!cageIsFinite(profileCage) ||
        !std::isfinite(params.depth) || !std::isfinite(params.bevelSize) ||
        !std::isfinite(params.startBevelSize) || !std::isfinite(params.endBevelSize) ||
        (params.hasCustomDir && (!std::isfinite(params.customDir.x) ||
                                 !std::isfinite(params.customDir.y) ||
                                 !std::isfinite(params.customDir.z)))) {
        return false;
    }

    std::vector<spline_edit::SampledPolyline> polylines;
    spline_edit::extractOrderedPolylines(profileCage, std::clamp(params.subdivPerCurve, 2u, 48u), polylines);
    if (polylines.empty()) return false;

    Vec3d origin{}, uAxis{}, vAxis{}, normal{};
    computeBestFitPlane(polylines, origin, uAxis, vAxis, normal);

    struct OrientedLoop { std::vector<Vec2d> pts; std::vector<u8> isKnot; f64 absArea; u32 depth; };
    struct OpenChain    { std::vector<Vec3d> pts; std::vector<u8> isKnot; };
    std::vector<OrientedLoop> oriented;
    std::vector<OpenChain>    openChains;
    for (const auto& pl : polylines) {
        if (pl.points.size() < 2) continue;
        if (!pl.closed) {
            OpenChain oc{};
            oc.pts = pl.points;
            oc.isKnot = (pl.isKnot.size() == pl.points.size())
                            ? pl.isKnot
                            : std::vector<u8>(pl.points.size(), 1u);
            openChains.push_back(std::move(oc));
            continue;
        }
        if (pl.points.size() < 3) continue;
        std::vector<Vec2d> lp;
        std::vector<u8>    lk;
        lp.reserve(pl.points.size());
        lk.reserve(pl.points.size());
        const bool hasK = (pl.isKnot.size() == pl.points.size());
        for (size_t i = 0; i < pl.points.size(); ++i) {
            const Vec3d rel = pl.points[i] - origin;
            lp.push_back({dot(rel, uAxis), dot(rel, vAxis)});
            lk.push_back(hasK ? pl.isKnot[i] : 1u);
        }
        cleanAndNormalizePoly(lp, &lk);
        if (lp.size() >= 3) {
            const f64 area = std::abs(signedArea2D(lp));
            if (area > 1e-10) oriented.push_back({std::move(lp), std::move(lk), area, 0});
        }
    }
    if (oriented.empty() && openChains.empty()) return false;

    const Vec3d extrudeDir = (params.hasCustomDir && length(params.customDir) > 1e-8)
                                 ? normalize(params.customDir)
                                 : normal;
    const f64 depthAbs  = std::max(std::abs(params.depth), 1e-4);
    const f64 depthSign = params.depth >= 0.0 ? 1.0 : -1.0;

    if (oriented.empty()) {
        // Open spline extrusion -> ribbon walls along extrudeDir (matches canonical HTML openProfile!)
        outMesh = CanonicalMesh{};
        outMesh.name = "Extrude";
        std::vector<Vec2f> cornerUvs;
        const Vec3d delta = extrudeDir * (depthAbs * depthSign);
        for (const auto& ch : openChains) {
            if (ch.pts.size() < 2) continue;
            f64 arc = 0.0;
            for (size_t i = 0; i + 1 < ch.pts.size(); ++i) {
                const Vec3d a0 = ch.pts[i];
                const Vec3d a1 = ch.pts[i + 1];
                const f64 segL = length(a1 - a0);
                if (segL <= 1e-9) continue;
                const Vec3f p00 = a0.toFloat();
                const Vec3f p10 = a1.toFloat();
                const Vec3f p11 = (a1 + delta).toFloat();
                const Vec3f p01 = (a0 + delta).toFloat();
                const f32 u0 = static_cast<f32>(arc);
                const f32 u1 = static_cast<f32>(arc + segL);
                arc += segL;
                const f32 v1 = static_cast<f32>(depthAbs);
                const bool k0 = (i < ch.isKnot.size() && ch.isKnot[i] != 0u) || i == 0;
                const bool k1 = (i + 1 < ch.isKnot.size() && ch.isKnot[i + 1] != 0u) || (i + 2 == ch.pts.size());
                const u32 b0 = static_cast<u32>(outMesh.positions.size());
                outMesh.positions.push_back(p00); outMesh.positions.push_back(p10); outMesh.positions.push_back(p11);
                outMesh.indices.push_back(b0); outMesh.indices.push_back(b0 + 1); outMesh.indices.push_back(b0 + 2);
                cornerUvs.push_back({u0, 0.0f}); cornerUvs.push_back({u1, 0.0f}); cornerUvs.push_back({u1, v1});
                outMesh.triEdgeFlags.push_back(static_cast<u8>((k1 ? 1u : 0u) | 4u));
                const u32 b1 = static_cast<u32>(outMesh.positions.size());
                outMesh.positions.push_back(p00); outMesh.positions.push_back(p11); outMesh.positions.push_back(p01);
                outMesh.indices.push_back(b1); outMesh.indices.push_back(b1 + 1); outMesh.indices.push_back(b1 + 2);
                cornerUvs.push_back({u0, 0.0f}); cornerUvs.push_back({u1, v1}); cornerUvs.push_back({u0, v1});
                outMesh.triEdgeFlags.push_back(static_cast<u8>(1u | (k0 ? 2u : 0u)));
            }
        }
        if (outMesh.indices.empty()) return false;
        outMesh.creaseAngleDeg = 44.0f;
        outMesh.computeCreaseNormals(cornerUvs);
        outMesh.hasAuthoredUv = false;
        outMesh.recomputeBounds();
        return true;
    }

    // Orient outer loops CCW and hole loops CW so bevel inset works uniformly
    std::sort(oriented.begin(), oriented.end(), [](const OrientedLoop& a, const OrientedLoop& b) {
        return a.absArea > b.absArea;
    });
    for (size_t i = 0; i < oriented.size(); ++i) {
        for (size_t j = 0; j < i; ++j) {
            if (pointInPoly2D(oriented[i].pts[0], oriented[j].pts)) oriented[i].depth++;
        }
        const f64 a = signedArea2D(oriented[i].pts);
        const bool wantCCW = ((oriented[i].depth & 1u) == 0u);
        if ((wantCCW && a < 0.0) || (!wantCCW && a > 0.0)) {
            std::reverse(oriented[i].pts.begin(), oriented[i].pts.end());
            std::reverse(oriented[i].isKnot.begin(), oriented[i].isKnot.end());
        }
    }

    // Build cross-section Z/inset rings along extrusion depth (supports independent start/end fillets & custom dir!)
    f64 maxBevel = std::min(depthAbs * 0.45, std::sqrt(oriented[0].absArea) * 0.25);
    if (oriented.size() > 1) {
        f64 minWallSq = std::numeric_limits<f64>::max();
        for (size_t i = 0; i < oriented.size(); ++i) {
            for (size_t j = i + 1; j < oriented.size(); ++j) {
                if (((oriented[i].depth ^ oriented[j].depth) & 1u) == 0u) continue;
                for (const Vec2d& pa : oriented[i].pts) {
                    for (const Vec2d& pb : oriented[j].pts) {
                        const Vec2d d = pa - pb;
                        const f64 d2 = d.x * d.x + d.y * d.y;
                        if (d2 < minWallSq) minWallSq = d2;
                    }
                }
            }
        }
        if (minWallSq < std::numeric_limits<f64>::max()) {
            maxBevel = std::min(maxBevel, std::sqrt(minWallSq) * 0.45);
        }
    }

    const f64 rawStartBev = (params.startBevelSize >= 0.0) ? params.startBevelSize : params.bevelSize;
    const f64 rawEndBev   = (params.endBevelSize   >= 0.0) ? params.endBevelSize   : params.bevelSize;
    f64 startBev = params.capStart ? std::clamp(rawStartBev, 0.0, maxBevel) : 0.0;
    f64 endBev   = params.capEnd   ? std::clamp(rawEndBev,   0.0, maxBevel) : 0.0;
    if (startBev + endBev > depthAbs * 0.90) {
        const f64 s = (depthAbs * 0.90) / std::max(startBev + endBev, 1e-9);
        startBev *= s;
        endBev   *= s;
    }
    const u32 roundSegs = std::clamp(params.bevelSegments, 1u, 8u);
    const u32 startSegs = (startBev > 1e-5) ? (params.startBevelRound ? roundSegs : 1u) : 0u;
    const u32 endSegs   = (endBev   > 1e-5) ? (params.endBevelRound   ? roundSegs : 1u) : 0u;

    struct RingSpec { f64 z; f64 inset; };
    std::vector<RingSpec> rings;
    if (startSegs == 0u) {
        rings.push_back({0.0, 0.0});
    } else {
        for (u32 k = 0; k <= startSegs; ++k) {
            const f64 t   = static_cast<f64>(k) / static_cast<f64>(startSegs);
            const f64 ang = (0.5 * kPiD) * t;
            const f64 z   = params.startBevelRound ? (startBev * (1.0 - std::cos(ang))) : (startBev * t);
            const f64 ins = params.startBevelRound ? (startBev * (1.0 - std::sin(ang))) : (startBev * (1.0 - t));
            rings.push_back({z, ins});
        }
    }
    if (endSegs == 0u) {
        rings.push_back({depthAbs, 0.0});
    } else {
        for (u32 k = 0; k <= endSegs; ++k) {
            const f64 t   = static_cast<f64>(k) / static_cast<f64>(endSegs);
            const f64 ang = (0.5 * kPiD) * t;
            const f64 z   = params.endBevelRound ? ((depthAbs - endBev) + endBev * std::sin(ang))
                                                 : ((depthAbs - endBev) + endBev * t);
            const f64 ins = params.endBevelRound ? (endBev * (1.0 - std::cos(ang))) : (endBev * t);
            // Avoid zero-length duplicate ring when startBev + endBev == depthAbs
            if (rings.empty() || std::abs(z - rings.back().z) > 1e-7 || std::abs(ins - rings.back().inset) > 1e-7) {
                rings.push_back({z, ins});
            }
        }
    }

    auto toWorld3D = [&](Vec2d p2, f64 z) -> Vec3f {
        const Vec3d p = origin + uAxis * p2.x + vAxis * p2.y + extrudeDir * (z * depthSign);
        return p.toFloat();
    };

    const bool flipExtrudeWinding = dot(cross(uAxis, vAxis), extrudeDir * depthSign) < 0.0;
    std::vector<Vec2f> cornerUvs;
    auto pushTri = [&](Vec3f a, Vec3f b, Vec3f c, Vec2f uva, Vec2f uvb, Vec2f uvc, u8 edgeMask) {
        if (flipExtrudeWinding) {
            std::swap(b, c);
            std::swap(uvb, uvc);
            edgeMask = flipTriEdgeMask(edgeMask);
        }
        const u32 base = static_cast<u32>(outMesh.positions.size());
        outMesh.positions.push_back(a);
        outMesh.positions.push_back(b);
        outMesh.positions.push_back(c);
        outMesh.indices.push_back(base + 0);
        outMesh.indices.push_back(base + 1);
        outMesh.indices.push_back(base + 2);
        outMesh.triEdgeFlags.push_back(edgeMask);
        cornerUvs.push_back(uva);
        cornerUvs.push_back(uvb);
        cornerUvs.push_back(uvc);
    };

    auto isSeamRing = [&](size_t r) -> bool {
        if (r == 0u || r + 1u == rings.size()) return true;
        if (startSegs > 0u && r == startSegs) return true;
        if (endSegs > 0u && r + endSegs + 1u == rings.size()) return true;
        return false;
    };

    // 1. Side & bevel walls for every loop
    for (const auto& ol : oriented) {
        const size_t n = ol.pts.size();
        // Arc-length parameterization for clean wall UVs
        std::vector<f64> arcU(n + 1, 0.0);
        for (size_t i = 0; i < n; ++i) {
            arcU[i + 1] = arcU[i] + length(ol.pts[(i + 1) % n] - ol.pts[i]);
        }

        std::vector<std::vector<Vec2d>> ringLoops(rings.size());
        for (size_t r = 0; r < rings.size(); ++r) {
            ringLoops[r] = offsetLoop2D(ol.pts, rings[r].inset);
        }

        for (size_t r = 0; r + 1 < rings.size(); ++r) {
            const f32 v0 = static_cast<f32>(rings[r].z);
            const f32 v1 = static_cast<f32>(rings[r + 1].z);
            const bool botSeam = isSeamRing(r);
            const bool topSeam = isSeamRing(r + 1);
            for (size_t i = 0; i < n; ++i) {
                const size_t j = (i + 1) % n;
                const Vec3f p00 = toWorld3D(ringLoops[r][i],     rings[r].z);
                const Vec3f p10 = toWorld3D(ringLoops[r][j],     rings[r].z);
                const Vec3f p11 = toWorld3D(ringLoops[r + 1][j], rings[r + 1].z);
                const Vec3f p01 = toWorld3D(ringLoops[r + 1][i], rings[r + 1].z);

                const f32 u0 = static_cast<f32>(arcU[i]);
                const f32 u1 = static_cast<f32>(arcU[i + 1]);
                const bool knotI = (i < ol.isKnot.size() && ol.isKnot[i] != 0u);
                const bool knotJ = (j < ol.isKnot.size() && ol.isKnot[j] != 0u);
                // tri1=(p00,p10,p11): bc=(p10,p11) railJ -> bit0, ca=(p11,p00) diag -> 0, ab=(p00,p10) bot -> bit2
                const u8 m1 = static_cast<u8>((knotJ ? 1u : 0u) | (botSeam ? 4u : 0u));
                // tri2=(p00,p11,p01): bc=(p11,p01) top -> bit0, ca=(p01,p00) railI -> bit1, ab=(p00,p11) diag -> 0
                const u8 m2 = static_cast<u8>((topSeam ? 1u : 0u) | (knotI ? 2u : 0u));
                pushTri(p00, p10, p11, {u0, v0}, {u1, v0}, {u1, v1}, m1);
                pushTri(p00, p11, p01, {u0, v0}, {u1, v1}, {u0, v1}, m2);
            }
        }
    }

    // 2. Start & End caps (using innermost bevel inset loops!)
    auto emitCap = [&](f64 z, f64 inset, bool flipWinding) {
        std::vector<std::vector<Vec2d>> capLoops;
        capLoops.reserve(oriented.size());
        for (const auto& ol : oriented) capLoops.push_back(offsetLoop2D(ol.pts, inset));

        std::vector<Vec2d> capVerts;
        std::vector<u32>   capTris;
        std::vector<u8>    capEdges;
        if (!triangulatePolygons2D(capLoops, capVerts, capTris, &capEdges)) return;

        for (size_t t = 0; t + 2 < capTris.size(); t += 3) {
            const Vec2d& a2 = capVerts[capTris[t + 0]];
            const Vec2d& b2 = capVerts[capTris[t + (flipWinding ? 2 : 1)]];
            const Vec2d& c2 = capVerts[capTris[t + (flipWinding ? 1 : 2)]];
            u8 ef = (t / 3 < capEdges.size()) ? capEdges[t / 3] : 0u;
            if (flipWinding) ef = flipTriEdgeMask(ef);
            pushTri(toWorld3D(a2, z), toWorld3D(b2, z), toWorld3D(c2, z),
                    a2.toFloat(), b2.toFloat(), c2.toFloat(), ef);
        }
    };

    if (params.capStart) emitCap(rings.front().z, rings.front().inset, true);
    if (params.capEnd)   emitCap(rings.back().z,  rings.back().inset,  false);

    // Also extrude any open chains alongside closed loops in the same spline
    if (!openChains.empty()) {
        const Vec3d delta = extrudeDir * (depthAbs * depthSign);
        for (const auto& ch : openChains) {
            if (ch.pts.size() < 2) continue;
            f64 arc = 0.0;
            for (size_t i = 0; i + 1 < ch.pts.size(); ++i) {
                const Vec3d a0 = ch.pts[i];
                const Vec3d a1 = ch.pts[i + 1];
                const f64 segL = length(a1 - a0);
                if (segL <= 1e-9) continue;
                const f32 u0 = static_cast<f32>(arc);
                const f32 u1 = static_cast<f32>(arc + segL);
                arc += segL;
                const f32 v1 = static_cast<f32>(depthAbs);
                const bool k0 = (i < ch.isKnot.size() && ch.isKnot[i] != 0u) || i == 0;
                const bool k1 = (i + 1 < ch.isKnot.size() && ch.isKnot[i + 1] != 0u) || (i + 2 == ch.pts.size());
                pushTri(a0.toFloat(), a1.toFloat(), (a1 + delta).toFloat(),
                        {u0, 0.0f}, {u1, 0.0f}, {u1, v1}, static_cast<u8>((k1 ? 1u : 0u) | 4u));
                pushTri(a0.toFloat(), (a1 + delta).toFloat(), (a0 + delta).toFloat(),
                        {u0, 0.0f}, {u1, v1}, {u0, v1}, static_cast<u8>(1u | (k0 ? 2u : 0u)));
            }
        }
    }

    if (outMesh.indices.empty()) return false;
    outMesh.creaseAngleDeg = 44.0f;
    outMesh.computeCreaseNormals(cornerUvs);
    outMesh.hasAuthoredUv  = false;
    outMesh.recomputeBounds();
    return true;
}

// =============================================================================
// 2. Parametric Lathe / Revolution
// =============================================================================

bool generateLathe(const SplineCageData& profileCage,
                   const LatheParams& params,
                   CanonicalMesh& outMesh) {
    outMesh = CanonicalMesh{};
    outMesh.name = "Lathe";

    if (!cageIsFinite(profileCage) || !std::isfinite(params.angleDeg)) return false;

    std::vector<spline_edit::SampledPolyline> polylines;
    spline_edit::extractOrderedPolylines(profileCage, std::clamp(params.subdivPerCurve, 2u, 48u), polylines);
    if (polylines.empty()) return false;

    const u32 segs      = std::clamp(params.segments, 3u, 128u);
    const f64 angleDeg  = std::clamp(params.angleDeg, 1.0, 360.0);
    const bool full360  = (angleDeg >= 359.999);
    const f64 totalRad  = angleDeg * (kPiD / 180.0);

    auto revolvePt = [&](Vec3d p, f64 ang) -> Vec3f {
        const f64 c = std::cos(ang);
        const f64 s = std::sin(ang);
        switch (params.axis) {
        case 0: // Revolve around X (profile in XY)
            return {static_cast<f32>(p.x),
                    static_cast<f32>(p.y * c - p.z * s),
                    static_cast<f32>(p.y * s + p.z * c)};
        case 2: // Revolve around Z (profile in XZ)
            return {static_cast<f32>(p.x * c - p.y * s),
                    static_cast<f32>(p.x * s + p.y * c),
                    static_cast<f32>(p.z)};
        case 1:
        default: // Revolve around Y (profile in XY)
            return {static_cast<f32>(p.x * c + p.z * s),
                    static_cast<f32>(p.y),
                    static_cast<f32>(-p.x * s + p.z * c)};
        }
    };

    auto radiusFromAxis = [&](Vec3d p) -> f64 {
        switch (params.axis) {
        case 0:  return std::hypot(p.y, p.z);
        case 2:  return std::hypot(p.x, p.y);
        case 1:
        default: return std::hypot(p.x, p.z);
        }
    };

    std::vector<Vec2f> cornerUvs;
    auto pushTri = [&](Vec3f a, Vec3f b, Vec3f c, Vec2f uva, Vec2f uvb, Vec2f uvc, u8 edgeMask) {
        if (!validTriScaleRel(a, b, c)) return;
        const u32 base = static_cast<u32>(outMesh.positions.size());
        outMesh.positions.push_back(a);
        outMesh.positions.push_back(b);
        outMesh.positions.push_back(c);
        outMesh.indices.push_back(base + 0);
        outMesh.indices.push_back(base + 1);
        outMesh.indices.push_back(base + 2);
        outMesh.triEdgeFlags.push_back(edgeMask);
        cornerUvs.push_back(uva);
        cornerUvs.push_back(uvb);
        cornerUvs.push_back(uvc);
    };

    const u32 meridianStep = std::max(1u, (segs + 2u) / 4u);
    auto isMeridianSeam = [&](u32 s) -> bool {
        if (s == 0u || (!full360 && s == segs)) return true;
        return (s % meridianStep) == 0u;
    };

    for (const auto& pl : polylines) {
        const size_t np = pl.points.size();
        if (np < 2) continue;

        f64 maxProfRad = 0.0;
        for (const auto& pt : pl.points) maxProfRad = std::max(maxProfRad, radiusFromAxis(pt));
        const f64 poleEps = std::min(1e-5, maxProfRad * 1e-4);

        // Compute normalized V arc length along profile
        std::vector<f64> arcV(np, 0.0);
        for (size_t i = 1; i < np; ++i) arcV[i] = arcV[i - 1] + length(pl.points[i] - pl.points[i - 1]);
        const f64 invArc = arcV.back() > 1e-12 ? (1.0 / arcV.back()) : 1.0;

        const size_t segLimit = pl.closed ? np : (np - 1);
        for (u32 s = 0; s < segs; ++s) {
            const f64 u0   = static_cast<f64>(s) / static_cast<f64>(segs);
            const f64 u1   = static_cast<f64>(s + 1u) / static_cast<f64>(segs);
            const f64 ang0 = totalRad * u0;
            const f64 ang1 = full360 && (s + 1u == segs) ? 0.0 : (totalRad * u1);
            const bool seam0 = isMeridianSeam(s);
            const bool seam1 = isMeridianSeam(full360 && (s + 1u == segs) ? 0u : (s + 1u));

            for (size_t i = 0; i < segLimit; ++i) {
                const size_t j = (i + 1) % np;
                const Vec3d& pa = pl.points[i];
                const Vec3d& pb = pl.points[j];
                const f32 v0 = static_cast<f32>(arcV[i] * invArc);
                const f32 v1 = static_cast<f32>((j == 0 ? arcV.back() : arcV[j]) * invArc);

                const bool poleA = (radiusFromAxis(pa) < poleEps);
                const bool poleB = (radiusFromAxis(pb) < poleEps);
                if (poleA && poleB) continue;

                const bool knotA = (pl.isKnot.size() != np) || (pl.isKnot[i] != 0u);
                const bool knotB = (pl.isKnot.size() != np) || (pl.isKnot[j] != 0u);

                const Vec3f p00 = revolvePt(pa, ang0);
                const Vec3f p10 = revolvePt(pa, ang1);
                const Vec3f p11 = revolvePt(pb, ang1);
                const Vec3f p01 = revolvePt(pb, ang0);

                if (poleA) {
                    // (p00, p11, p01): bc=(p11,p01) latB->bit0, ca=(p01,p00) mer0->bit1, ab=(p00,p11) mer1->bit2
                    const u8 m = static_cast<u8>((knotB ? 1u : 0u) | (seam0 ? 2u : 0u) | (seam1 ? 4u : 0u));
                    pushTri(p00, p11, p01, {static_cast<f32>(0.5 * (u0 + u1)), v0}, {static_cast<f32>(u1), v1}, {static_cast<f32>(u0), v1}, m);
                } else if (poleB) {
                    // (p00, p10, p01): bc=(p10,p01) mer1->bit0, ca=(p01,p00) mer0->bit1, ab=(p00,p10) latA->bit2
                    const u8 m = static_cast<u8>((seam1 ? 1u : 0u) | (seam0 ? 2u : 0u) | (knotA ? 4u : 0u));
                    pushTri(p00, p10, p01, {static_cast<f32>(u0), v0}, {static_cast<f32>(u1), v0}, {static_cast<f32>(0.5 * (u0 + u1)), v1}, m);
                } else {
                    // tri1=(p00,p10,p11): bc=mer1->bit0, ca=diag->0, ab=latA->bit2
                    // tri2=(p00,p11,p01): bc=latB->bit0, ca=mer0->bit1, ab=diag->0
                    const u8 m1 = static_cast<u8>((seam1 ? 1u : 0u) | (knotA ? 4u : 0u));
                    const u8 m2 = static_cast<u8>((knotB ? 1u : 0u) | (seam0 ? 2u : 0u));
                    pushTri(p00, p10, p11, {static_cast<f32>(u0), v0}, {static_cast<f32>(u1), v0}, {static_cast<f32>(u1), v1}, m1);
                    pushTri(p00, p11, p01, {static_cast<f32>(u0), v0}, {static_cast<f32>(u1), v1}, {static_cast<f32>(u0), v1}, m2);
                }
            }
        }

        // End caps for partial lathe revolutions when profile is closed (works on XY, YZ, XZ & arbitrary tilted planes!)
        if (!full360 && params.capEnds && pl.closed && np >= 3) {
            Vec3d pOrig{}, pU{}, pV{}, pN{};
            std::vector<spline_edit::SampledPolyline> oneLoop{pl};
            computeBestFitPlane(oneLoop, pOrig, pU, pV, pN);
            std::vector<Vec2d> cap2D;
            std::vector<Vec3d> cap3D;
            cap2D.reserve(np);
            cap3D.reserve(np);
            for (const auto& p : pl.points) {
                const Vec3d rel = p - pOrig;
                cap2D.push_back({dot(rel, pU), dot(rel, pV)});
                cap3D.push_back(p);
            }
            const bool reversedCap = (signedArea2D(cap2D) < 0.0);
            if (reversedCap) {
                std::reverse(cap2D.begin(), cap2D.end());
                std::reverse(cap3D.begin(), cap3D.end());
            }
            std::vector<Vec2d> cVerts;
            std::vector<u32>   cTris;
            std::vector<u8>    cEdges;
            std::vector<u32>   cOrigIdx;
            if (triangulatePolygons2D({cap2D}, cVerts, cTris, &cEdges, &cOrigIdx)) {
                auto mapPt = [&](u32 idx) -> Vec3d {
                    const u32 orig = (idx < cOrigIdx.size()) ? cOrigIdx[idx] : idx;
                    if (orig < cap3D.size()) return cap3D[orig];
                    const Vec2d q = cVerts[idx];
                    return pOrig + pU * q.x + pV * q.y;
                };
                // Wall boundary at ang=0 runs pl[j]->pl[i], so start cap needs pl[i]->pl[j] (flip iff reversedCap).
                // Wall boundary at ang=totalRad runs pl[i]->pl[j], so end cap needs pl[j]->pl[i] (flip iff !reversedCap).
                for (size_t t = 0; t + 2 < cTris.size(); t += 3) {
                    const u32 ia = cTris[t + 0], ib = cTris[t + 1], ic = cTris[t + 2];
                    const Vec2d a = cVerts[ia], b = cVerts[ib], c = cVerts[ic];
                    const Vec3d pa = mapPt(ia), pb = mapPt(ib), pc = mapPt(ic);
                    const u8 ef = (t / 3 < cEdges.size()) ? cEdges[t / 3] : 0u;
                    const u8 efFlip = flipTriEdgeMask(ef);
                    if (reversedCap) {
                        pushTri(revolvePt(pa, 0.0), revolvePt(pc, 0.0), revolvePt(pb, 0.0),
                                a.toFloat(), c.toFloat(), b.toFloat(), efFlip);
                        pushTri(revolvePt(pa, totalRad), revolvePt(pb, totalRad), revolvePt(pc, totalRad),
                                a.toFloat(), b.toFloat(), c.toFloat(), ef);
                    } else {
                        pushTri(revolvePt(pa, 0.0), revolvePt(pb, 0.0), revolvePt(pc, 0.0),
                                a.toFloat(), b.toFloat(), c.toFloat(), ef);
                        pushTri(revolvePt(pa, totalRad), revolvePt(pc, totalRad), revolvePt(pb, totalRad),
                                a.toFloat(), c.toFloat(), b.toFloat(), efFlip);
                    }
                }
            }
        }
    }

    if (outMesh.indices.empty()) return false;
    outMesh.creaseAngleDeg = 44.0f;
    outMesh.computeCreaseNormals(cornerUvs);
    outMesh.hasAuthoredUv  = false;
    outMesh.recomputeBounds();
    return true;
}

// =============================================================================
// 3. Parametric RMF (Double-Reflection Bishop Frame) Sweep
// =============================================================================

bool generateSweep(const SplineCageData& profileCage,
                   const SplineCageData& pathCage,
                   const SweepParams& params,
                   CanonicalMesh& outMesh) {
    outMesh = CanonicalMesh{};
    outMesh.name = "Sweep";

    if (!cageIsFinite(profileCage) || !cageIsFinite(pathCage) ||
        !std::isfinite(params.twistDeg) || !std::isfinite(params.scaleStart) || !std::isfinite(params.scaleEnd)) {
        return false;
    }

    std::vector<spline_edit::SampledPolyline> profLines;
    std::vector<spline_edit::SampledPolyline> pathLines;
    spline_edit::extractOrderedPolylines(profileCage, std::clamp(params.profileSubdiv, 2u, 48u), profLines);
    const u32 pathSubdiv = std::clamp(params.pathSubdiv, 2u, 64u);
    spline_edit::extractOrderedPolylines(pathCage, pathSubdiv, pathLines);
    if (profLines.empty() || pathLines.empty()) return false;

    // Subdivide straight/coarse path polylines when twist or taper requires dense intermediate rings!
    if (std::abs(params.twistDeg) > 1e-6) {
        const u32 minRings = std::clamp<u32>(
            std::max<u32>(pathSubdiv, static_cast<u32>(std::ceil(std::abs(params.twistDeg) / 3.0))),
            8u, 256u);
        for (auto& pl : pathLines) {
            const size_t origN = pl.points.size();
            const size_t origSegs = pl.closed ? origN : (origN > 0 ? origN - 1 : 0);
            if (origN < 2 || origSegs >= minRings) continue;
            std::vector<f64> cum(origSegs + 1, 0.0);
            for (size_t i = 0; i < origSegs; ++i) {
                cum[i + 1] = cum[i] + length(pl.points[(i + 1) % origN] - pl.points[i]);
            }
            const f64 totalL = cum.back();
            if (totalL < 1e-12) continue;
            std::vector<Vec3d> resampled;
            const u32 outCount = pl.closed ? minRings : (minRings + 1u);
            resampled.reserve(outCount);
            size_t seg = 0;
            for (u32 k = 0; k < outCount; ++k) {
                const f64 targetL = (static_cast<f64>(k) / static_cast<f64>(minRings)) * totalL;
                while (seg + 1 < origSegs && cum[seg + 1] < targetL) ++seg;
                const f64 segL = std::max(cum[seg + 1] - cum[seg], 1e-12);
                const f64 frac = std::clamp((targetL - cum[seg]) / segL, 0.0, 1.0);
                const Vec3d& a = pl.points[seg];
                const Vec3d& b = pl.points[(seg + 1) % origN];
                resampled.push_back(a + (b - a) * frac);
            }
            pl.points = std::move(resampled);
        }
    }

    // Project profile(s) into local 2D cross-section coordinates
    Vec3d profOrig{}, profU{}, profV{}, profN{};
    computeBestFitPlane(profLines, profOrig, profU, profV, profN);
    // Preserve authored profile pivot (0,0,0) projected into profile plane when enabled (Frame Sweep contract!)
    const Vec3d refOrigin = params.preserveProfilePivot
                                ? (profOrig - profU * dot(profOrig, profU) - profV * dot(profOrig, profV))
                                : profOrig;

    std::vector<std::vector<Vec2d>> profiles2D;
    std::vector<std::vector<u8>>    profileKnots;
    std::vector<bool> profileClosed;
    for (const auto& pl : profLines) {
        if (pl.points.size() < 2) continue;
        std::vector<Vec2d> p2;
        std::vector<u8>    pk;
        p2.reserve(pl.points.size());
        pk.reserve(pl.points.size());
        const bool hasK = (pl.isKnot.size() == pl.points.size());
        for (size_t i = 0; i < pl.points.size(); ++i) {
            const Vec3d rel = pl.points[i] - refOrigin;
            p2.push_back({dot(rel, profU), dot(rel, profV)});
            pk.push_back(hasK ? pl.isKnot[i] : 1u);
        }
        if (pl.closed && p2.size() >= 3 && signedArea2D(p2) < 0.0) {
            std::reverse(p2.begin(), p2.end());
            std::reverse(pk.begin(), pk.end());
        }
        profiles2D.push_back(std::move(p2));
        profileKnots.push_back(std::move(pk));
        profileClosed.push_back(pl.closed);
    }
    if (profiles2D.empty()) return false;

    std::vector<Vec2f> cornerUvs;
    auto pushTri = [&](Vec3f a, Vec3f b, Vec3f c, Vec2f uva, Vec2f uvb, Vec2f uvc, u8 edgeMask) {
        if (!validTriScaleRel(a, b, c)) return;
        const u32 base = static_cast<u32>(outMesh.positions.size());
        outMesh.positions.push_back(a);
        outMesh.positions.push_back(b);
        outMesh.positions.push_back(c);
        outMesh.indices.push_back(base + 0);
        outMesh.indices.push_back(base + 1);
        outMesh.indices.push_back(base + 2);
        outMesh.triEdgeFlags.push_back(edgeMask);
        cornerUvs.push_back(uva);
        cornerUvs.push_back(uvb);
        cornerUvs.push_back(uvc);
    };

    // Sweep across ALL paths in pathCage (multi-path Sweep + closed-path RMF holonomy twist closure!)
    for (const auto& path : pathLines) {
        const size_t m = path.points.size();
        if (m < 2) continue;

        struct RmfFrame {
            Vec3d pos;
            Vec3d t;
            Vec3d r;
            Vec3d s;
            f64   arc;
        };
        std::vector<RmfFrame> frames(m);

        auto calcTangent = [&](size_t i) -> Vec3d {
            if (path.closed) {
                const Vec3d prev = path.points[(i + m - 1) % m];
                const Vec3d next = path.points[(i + 1) % m];
                return normalize(next - prev);
            }
            if (i == 0)     return normalize(path.points[1] - path.points[0]);
            if (i + 1 == m) return normalize(path.points[m - 1] - path.points[m - 2]);
            return normalize(path.points[i + 1] - path.points[i - 1]);
        };

        auto transportRmf = [](const RmfFrame& prev, Vec3d nextPos, Vec3d nextT) -> Vec3d {
            const Vec3d v1 = nextPos - prev.pos;
            const f64 c1 = dot(v1, v1);
            if (c1 < 1e-24) return prev.r;
            const Vec3d rL = prev.r - v1 * (2.0 * dot(v1, prev.r) / c1);
            const Vec3d tL = prev.t - v1 * (2.0 * dot(v1, prev.t) / c1);
            const Vec3d v2 = nextT - tL;
            const f64 c2 = dot(v2, v2);
            Vec3d rNext = (c2 > 1e-24) ? (rL - v2 * (2.0 * dot(v2, rL) / c2)) : rL;
            return normalize(rNext - nextT * dot(rNext, nextT));
        };

        frames[0].pos = path.points[0];
        frames[0].t   = calcTangent(0);
        const Vec3d refUp = (std::abs(frames[0].t.y) < 0.9) ? Vec3d{0.0, 1.0, 0.0} : Vec3d{1.0, 0.0, 0.0};
        frames[0].r   = normalize(cross(refUp, frames[0].t));
        frames[0].s   = normalize(cross(frames[0].t, frames[0].r));
        frames[0].arc = 0.0;

        for (size_t i = 0; i + 1 < m; ++i) {
            frames[i + 1].pos = path.points[i + 1];
            frames[i + 1].t   = calcTangent(i + 1);
            frames[i + 1].arc = frames[i].arc + length(frames[i + 1].pos - frames[i].pos);
            if (params.parallelMovement) {
                frames[i + 1].r = frames[0].r;
                frames[i + 1].s = frames[0].s;
            } else {
                frames[i + 1].r = transportRmf(frames[i], frames[i + 1].pos, frames[i + 1].t);
                frames[i + 1].s = normalize(cross(frames[i + 1].t, frames[i + 1].r));
            }
        }

        const f64 closeSegLen = path.closed ? length(frames[0].pos - frames.back().pos) : 0.0;
        const f64 totalArc    = std::max(frames.back().arc + closeSegLen, 1e-6);

        // Closed-path RMF holonomy twist distribution: eliminates any frame-rotation discontinuity across seam (m-1 -> 0)!
        if (!params.parallelMovement && path.closed && m >= 3) {
            const Vec3d rClose = transportRmf(frames.back(), frames[0].pos, frames[0].t);
            const f64 cosH = std::clamp(dot(rClose, frames[0].r), -1.0, 1.0);
            const f64 sinH = dot(cross(rClose, frames[0].r), frames[0].t);
            const f64 holoAngle = std::atan2(sinH, cosH);
            if (std::abs(holoAngle) > 1e-6) {
                for (size_t i = 1; i < m; ++i) {
                    const f64 a = holoAngle * (frames[i].arc / totalArc);
                    const f64 ca = std::cos(a), sa = std::sin(a);
                    const Vec3d rNew = frames[i].r * ca + frames[i].s * sa;
                    frames[i].r = normalize(rNew);
                    frames[i].s = normalize(cross(frames[i].t, frames[i].r));
                }
            }
        }

        const f64 twistRad = params.twistDeg * (kPiD / 180.0);

        auto evalRingPt = [&](size_t fi, Vec2d p2) -> Vec3f {
            const auto& fr = frames[fi];
            const f64 frac = fr.arc / totalArc;
            const f64 sc   = params.scaleStart + (params.scaleEnd - params.scaleStart) * frac;
            const f64 tw   = twistRad * frac;
            const f64 ct   = std::cos(tw);
            const f64 st   = std::sin(tw);
            const f64 rx   = (p2.x * ct - p2.y * st) * sc;
            const f64 ry   = (p2.x * st + p2.y * ct) * sc;
            return (fr.pos + fr.r * rx + fr.s * ry).toFloat();
        };

        const size_t pathSegs = path.closed ? m : (m - 1);
        for (size_t pi = 0; pi < profiles2D.size(); ++pi) {
            const auto& prof = profiles2D[pi];
            const size_t np  = prof.size();
            const size_t profSegs = profileClosed[pi] ? np : (np - 1);

            std::vector<f64> profArc(np + 1, 0.0);
            for (size_t i = 0; i < profSegs; ++i) {
                profArc[i + 1] = profArc[i] + length(prof[(i + 1) % np] - prof[i]);
            }

            for (size_t fi = 0; fi < pathSegs; ++fi) {
                const size_t fj = (fi + 1) % m;
                const f32 v0 = static_cast<f32>(frames[fi].arc);
                const f32 v1 = static_cast<f32>(fj == 0 ? (frames.back().arc + closeSegLen) : frames[fj].arc);
                const bool ring0 = (fi == 0u) || (path.isKnot.size() == m && path.isKnot[fi] != 0u);
                const bool ring1 = (!path.closed && fj + 1u == m) || (path.isKnot.size() == m && path.isKnot[fj] != 0u);

                for (size_t i = 0; i < profSegs; ++i) {
                    const size_t j = (i + 1) % np;
                    const Vec3f p00 = evalRingPt(fi, prof[i]);
                    const Vec3f p10 = evalRingPt(fi, prof[j]);
                    const Vec3f p11 = evalRingPt(fj, prof[j]);
                    const Vec3f p01 = evalRingPt(fj, prof[i]);
                    const f32 u0 = static_cast<f32>(profArc[i]);
                    const f32 u1 = static_cast<f32>(profArc[i + 1]);
                    const bool kI = (i < profileKnots[pi].size() && profileKnots[pi][i] != 0u);
                    const bool kJ = (j < profileKnots[pi].size() && profileKnots[pi][j] != 0u);
                    const u8 m1 = static_cast<u8>((kJ ? 1u : 0u) | (ring0 ? 4u : 0u));
                    const u8 m2 = static_cast<u8>((ring1 ? 1u : 0u) | (kI ? 2u : 0u));
                    pushTri(p00, p10, p11, {u0, v0}, {u1, v0}, {u1, v1}, m1);
                    pushTri(p00, p11, p01, {u0, v0}, {u1, v1}, {u0, v1}, m2);
                }
            }
        }

        // Optional start/end caps for open paths with closed profiles
        if (params.capEnds && !path.closed) {
            std::vector<std::vector<Vec2d>> closedLoops;
            for (size_t pi = 0; pi < profiles2D.size(); ++pi) {
                if (profileClosed[pi] && profiles2D[pi].size() >= 3) closedLoops.push_back(profiles2D[pi]);
            }
            std::vector<Vec2d> cVerts;
            std::vector<u32>   cTris;
            std::vector<u8>    cEdges;
            if (!closedLoops.empty() && triangulatePolygons2D(closedLoops, cVerts, cTris, &cEdges)) {
                for (size_t t = 0; t + 2 < cTris.size(); t += 3) {
                    const Vec2d a = cVerts[cTris[t + 0]];
                    const Vec2d b = cVerts[cTris[t + 1]];
                    const Vec2d c = cVerts[cTris[t + 2]];
                    const u8 ef = (t / 3 < cEdges.size()) ? cEdges[t / 3] : 0u;
                    pushTri(evalRingPt(0, a), evalRingPt(0, c), evalRingPt(0, b), a.toFloat(), c.toFloat(), b.toFloat(), flipTriEdgeMask(ef));
                    pushTri(evalRingPt(m - 1, a), evalRingPt(m - 1, b), evalRingPt(m - 1, c), a.toFloat(), b.toFloat(), c.toFloat(), ef);
                }
            }
        }
    }

    if (outMesh.indices.empty()) return false;
    outMesh.creaseAngleDeg = 44.0f;
    outMesh.computeCreaseNormals(cornerUvs);
    outMesh.hasAuthoredUv  = false;
    outMesh.recomputeBounds();
    return true;
}

} // namespace frame::cad
