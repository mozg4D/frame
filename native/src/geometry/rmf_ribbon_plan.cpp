#include "geometry/rmf_ribbon_plan.hpp"

#include "geometry/cad_generators.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace frame {

namespace {

constexpr u32 kFastRmfSteps = 16u;

u32 f2u(f32 v) {
    u32 u = 0;
    std::memcpy(&u, &v, sizeof(u32));
    return u;
}

f32 u2f(u32 u) {
    f32 v = 0.0f;
    std::memcpy(&v, &u, sizeof(u32));
    return v;
}

// Regular pentagon unit circle vertices (exact match to index.html FAST_PENT_VX / VY)
constexpr f32 kPentVx[5] = {0.0f, 0.951056516f, 0.587785252f, -0.587785252f, -0.951056516f};
constexpr f32 kPentVy[5] = {-1.0f, -0.309016994f, 0.809016994f, 0.809016994f, -0.309016994f};

bool isStraightSegment(const SplineCageData& cage, const SplineSegment& seg) {
    if (seg.a >= cage.vertices.size() || seg.b >= cage.vertices.size()) return true;
    const Vec3d d = cage.vertices[seg.b].pos - cage.vertices[seg.a].pos;
    const f64 ch = length(d);
    if (ch <= 1e-12) return true;
    const f64 tol = 1e-6 * ch;
    if (length(seg.ha) <= tol && length(seg.hb) <= tol) return true;
    const Vec3d dir = d * (1.0 / ch);
    const f64 pa = dot(seg.ha, dir);
    const f64 pb = dot(seg.hb, -dir);
    const Vec3d perpA = seg.ha - dir * pa;
    const Vec3d perpB = seg.hb + dir * pb;
    return length(perpA) <= 1e-4 * ch && length(perpB) <= 1e-4 * ch && pa >= 0.0 && pb >= 0.0;
}

std::array<Vec3d, 4> orientedCubicCP(const SplineCageData& cage, const SplineCellEdgeRef& ref) {
    const auto& seg = cage.segments[std::min<u32>(ref.edge, static_cast<u32>(cage.segments.size() - 1))];
    const Vec3d pa = cage.vertices[seg.a].pos;
    const Vec3d pb = cage.vertices[seg.b].pos;
    const f64 ch = length(pb - pa);
    const bool st = (ch > 1e-12 && length(seg.ha) <= 1e-6 * ch && length(seg.hb) <= 1e-6 * ch);
    const Vec3d p1 = st ? (pa + (pb - pa) * (1.0 / 3.0)) : (pa + seg.ha);
    const Vec3d p2 = st ? (pa + (pb - pa) * (2.0 / 3.0)) : (pb + seg.hb);
    if (ref.reversed) return {pb, p2, p1, pa};
    return {pa, p1, p2, pb};
}

Vec3d bezEvalD(const std::array<Vec3d, 4>& c, f64 t) {
    const f64 s = 1.0 - t;
    return c[0] * (s * s * s) + c[1] * (3.0 * s * s * t) + c[2] * (3.0 * s * t * t) + c[3] * (t * t * t);
}

Vec3d bezDerivD(const std::array<Vec3d, 4>& c, f64 t) {
    const f64 s = 1.0 - t;
    return (c[1] - c[0]) * (3.0 * s * s) + (c[2] - c[1]) * (6.0 * s * t) + (c[3] - c[2]) * (3.0 * t * t);
}

Vec3d bezTangentD(const std::array<Vec3d, 4>& c, f64 t) {
    Vec3d d = bezDerivD(c, t);
    f64 l = length(d);
    if (l > 1e-12) return d * (1.0 / l);
    d = (t < 0.5) ? (c[2] - c[0]) : (c[3] - c[1]);
    l = length(d);
    if (l > 1e-12) return d * (1.0 / l);
    d = c[3] - c[0];
    l = length(d);
    return l > 1e-12 ? d * (1.0 / l) : Vec3d{1.0, 0.0, 0.0};
}

// SYNC-009 exact match to index.html fastPatchEdgeSubdiv
u32 computeCadEdgeSubdiv(const SplineCageData& cage, u32 edgeIdx, f32 lodScale) {
    const auto& seg = cage.segments[edgeIdx];
    if (seg.a >= cage.vertices.size() || seg.b >= cage.vertices.size()) return 1u;
    if (isStraightSegment(cage, seg)) return 1u;
    const auto cp = orientedCubicCP(cage, {edgeIdx, false});
    Vec3d prevT = bezTangentD(cp, 0.0);
    f64 turnRad = 0.0;
    for (u32 i = 1; i <= kFastRmfSteps; ++i) {
        const Vec3d curT = bezTangentD(cp, static_cast<f64>(i) / static_cast<f64>(kFastRmfSteps));
        const f64 dp = std::clamp(dot(prevT, curT), -1.0, 1.0);
        turnRad += std::acos(dp);
        prevT = curT;
    }
    const f64 turnDeg = turnRad * (180.0 / kPiD);
    if (turnDeg < 0.5) return 1u;
    const f64 angDeg = std::clamp(seg.approxAngle.value_or(cage.approxAngle > 0.0 ? cage.approxAngle : 10.0), 1.0, 90.0);
    u32 n = std::max<u32>(2u, static_cast<u32>(std::ceil(std::max(0.0, turnDeg - 0.05) / angDeg)));
    if (lodScale < 0.999f) {
        n = std::max<u32>(1u, static_cast<u32>(std::lround(static_cast<f64>(n) * static_cast<f64>(lodScale))));
    }
    return std::clamp<u32>(n, 1u, kFastPatchMaxSubdiv);
}

bool cellIsPlanar(const SplineCageData& cage, const SplineCell& cell) {
    std::vector<Vec3d> pts;
    for (const auto& loop : cell.loops) {
        for (const auto& ref : loop) {
            if (ref.edge >= cage.segments.size()) continue;
            const auto cp = orientedCubicCP(cage, ref);
            pts.push_back(cp[0]);
            pts.push_back(cp[1]);
            pts.push_back(cp[2]);
            pts.push_back(cp[3]);
        }
    }
    if (pts.size() < 3) return true;
    const Vec3d o = pts[0];
    f64 bestD2 = 0.0;
    Vec3d farP = pts[1];
    for (size_t i = 1; i < pts.size(); ++i) {
        const Vec3d d = pts[i] - o;
        const f64 d2 = dot(d, d);
        if (d2 > bestD2) { bestD2 = d2; farP = pts[i]; }
    }
    const f64 scale = std::sqrt(bestD2);
    if (scale <= 1e-12) return true;
    const Vec3d u = farP - o;
    Vec3d bestN{0, 0, 0};
    f64 bestN2 = 0.0;
    for (size_t i = 1; i < pts.size(); ++i) {
        const Vec3d c = cross(u, pts[i] - o);
        const f64 n2 = dot(c, c);
        if (n2 > bestN2) { bestN2 = n2; bestN = c; }
    }
    if (bestN2 <= 1e-24) return true;
    const Vec3d n = bestN * (1.0 / std::sqrt(bestN2));
    const f64 tol = std::max(1e-5, scale * 1e-4);
    for (size_t i = 1; i < pts.size(); ++i) {
        if (std::abs(dot(pts[i] - o, n)) > tol) return false;
    }
    return true;
}

// SYNC-009 exact match to index.html fastPatchApplyNormalTwistSubdivs
void applyNormalTwistSubdivs(const SplineCageData& cage,
                             const std::vector<SplineCell>& cells,
                             std::vector<u32>& edgeSubdivs,
                             f32 lodScale) {
    for (const auto& cell : cells) {
        if (cell.loops.size() != 1 || cell.loops[0].size() != 4) continue;
        if (cellIsPlanar(cage, cell)) continue;
        const auto& loop = cell.loops[0];
        std::array<std::array<Vec3d, 4>, 4> E{
            orientedCubicCP(cage, loop[0]),
            orientedCubicCP(cage, loop[1]),
            orientedCubicCP(cage, loop[2]),
            orientedCubicCP(cage, loop[3])
        };
        for (u32 k = 0; k < 4; ++k) {
            const u32 eid = loop[k].edge;
            if (eid >= cage.segments.size()) continue;
            const auto& cur  = E[k];
            const auto& opp  = E[(k + 2) & 3];
            const auto& prev = E[(k + 3) & 3];
            const auto& next = E[(k + 1) & 3];

            bool hasPrevN = false;
            Vec3d prevN{0, 0, 0};
            f64 chordTurnRad = 0.0;
            for (u32 i = 0; i <= 4; ++i) {
                const f64 s = static_cast<f64>(i) * 0.25;
                const Vec3d pt = bezEvalD(cur, s);
                const Vec3d op = bezEvalD(opp, 1.0 - s);
                const Vec3d ch = op - pt;
                const f64 chL = length(ch);
                if (chL <= 1e-12) continue;
                const Vec3d T = bezTangentD(cur, s);
                const Vec3d cr = cross(T, ch);
                const f64 crL = length(cr);
                if (crL <= 1e-4 * chL) continue;
                const Vec3d cu = cr * (1.0 / crL);
                if (hasPrevN) {
                    chordTurnRad += std::acos(std::clamp(dot(prevN, cu), -1.0, 1.0));
                }
                prevN = cu;
                hasPrevN = true;
            }

            f64 handleTurnRad = 0.0;
            const Vec3d d0 = bezDerivD(prev, 1.0);
            const Vec3d d1 = bezDerivD(next, 0.0);
            const f64 d0L = length(d0), d1L = length(d1);
            if (d0L > 1e-9 && d1L > 1e-9) {
                const Vec3d T0 = bezTangentD(cur, 0.0);
                const Vec3d T1 = bezTangentD(cur, 1.0);
                const Vec3d n0 = cross(T0, -d0);
                const Vec3d n1 = cross(T1, d1);
                const f64 n0L = length(n0), n1L = length(n1);
                if (n0L > 1e-4 * d0L && n1L > 1e-4 * d1L) {
                    handleTurnRad = std::acos(std::clamp(dot(n0 * (1.0 / n0L), n1 * (1.0 / n1L)), -1.0, 1.0));
                }
            }

            const f64 twistDeg = std::max(chordTurnRad, handleTurnRad) * (180.0 / kPiD);
            if (twistDeg <= 2.0) continue;
            const auto& seg = cage.segments[eid];
            const f64 angDeg = std::clamp(seg.approxAngle.value_or(cage.approxAngle > 0.0 ? cage.approxAngle : 10.0), 1.0, 90.0);
            u32 nTwist = std::max<u32>(2u, static_cast<u32>(std::ceil(std::max(0.0, twistDeg - 0.05) / angDeg)));
            if (lodScale < 0.999f) {
                nTwist = std::max<u32>(1u, static_cast<u32>(std::lround(static_cast<f64>(nTwist) * static_cast<f64>(lodScale))));
            }
            nTwist = std::clamp<u32>(nTwist, 1u, kFastPatchMaxSubdiv);
            if (nTwist > edgeSubdivs[eid]) edgeSubdivs[eid] = nTwist;
        }
    }
}

bool shouldUseFlatCap(const SplineCageData& cage,
                      const SplineCell& cell,
                      SplinePatchMode mode,
                      const std::vector<u32>& edgeSubdivs,
                      bool hasPatchUv) {
    if (cell.loops.empty()) return false;
    const auto& loop = cell.loops[0];
    const u32 sides = static_cast<u32>(loop.size());
    if (cell.loops.size() > 1) return true;
    if (sides > 5) return true;
    if (!cellIsPlanar(cage, cell)) return false;
    if (mode == SplinePatchMode::Organic || hasPatchUv) return false;

    // Planar 4-sided cell with strongly mismatched opposite edge subdivs -> clean boundary-only flat cap
    if (sides == 4) {
        const u32 n0 = edgeSubdivs[loop[0].edge], n1 = edgeSubdivs[loop[1].edge];
        const u32 n2 = edgeSubdivs[loop[2].edge], n3 = edgeSubdivs[loop[3].edge];
        if (std::max(n0, n2) > 2u * std::min(n0, n2) || std::max(n1, n3) > 2u * std::min(n1, n3)) {
            return true;
        }
    }

    // Check smooth 180-deg corners (circles/stadiums) or concave/reflex corners
    std::vector<Vec3d> pts, corners, tIn, tOut;
    pts.reserve(sides * 2);
    corners.reserve(sides);
    tIn.reserve(sides);
    tOut.reserve(sides);
    for (u32 k = 0; k < sides; ++k) {
        const auto cp = orientedCubicCP(cage, loop[k]);
        corners.push_back(cp[0]);
        pts.push_back(cp[0]);
        pts.push_back(bezEvalD(cp, 0.5));
        tOut.push_back(bezTangentD(cp, 0.0));
        tIn.push_back(bezTangentD(cp, 1.0));
    }
    Vec3d nAcc{0, 0, 0};
    for (size_t i = 0; i < pts.size(); ++i) {
        const Vec3d& a = pts[i];
        const Vec3d& b = pts[(i + 1) % pts.size()];
        nAcc.x += (a.y - b.y) * (a.z + b.z);
        nAcc.y += (a.z - b.z) * (a.x + b.x);
        nAcc.z += (a.x - b.x) * (a.y + b.y);
    }
    const f64 nL = length(nAcc);
    if (nL <= 1e-12) return true;
    const Vec3d n = nAcc * (1.0 / nL);
    for (u32 k = 0; k < sides; ++k) {
        const Vec3d& tp = tIn[(k + sides - 1) % sides];
        const Vec3d& tn = tOut[k];
        if (dot(tp, tn) > 0.92) return true;
        if (dot(cross(tp, tn), n) < -1e-3) return true;
        if (sides >= 3) {
            const Vec3d& pm = corners[(k + sides - 1) % sides];
            const Vec3d& pc = corners[k];
            const Vec3d& pp = corners[(k + 1) % sides];
            const Vec3d u = pc - pm, v = pp - pc;
            const f64 ul = std::max(length(u), 1e-12), vl = std::max(length(v), 1e-12);
            if (dot(cross(u, v) * (1.0 / (ul * vl)), n) < -1e-3) return true;
        }
    }
    return false;
}

} // namespace

bool buildRmfRibbonPlan(const SplineCageData& cage,
                        const SplinePatchOptions& options,
                        RmfRibbonPlan& outPlan,
                        std::string* outError) {
    outPlan = RmfRibbonPlan{};
    outPlan.mode     = options.mode;
    outPlan.lodScale = std::clamp(options.lodScale, 0.125f, 1.0f);

    if (cage.vertices.empty() || cage.segments.empty()) {
        if (outError) *outError = "SplineCageData has no vertices or segments";
        return false;
    }

    std::vector<SplineCell> fallbackCells;
    std::vector<SplineCell> cells = !cage.sourceCells.empty()
                                        ? cage.sourceCells
                                        : resolveSplineCells(cage);
    if (cells.empty()) {
        if (outError) *outError = "SplineCageData resolved zero cells";
        return false;
    }

    // Compute closed-shell outward orientation BEFORE collinear straight-edge merging replaces
    // shared original segment IDs with synthetic per-cell segment IDs!
    const size_t numCells = cells.size();
    std::vector<u32> cellFlips(numCells, 0u);
    {
        const u32 origEdgeCount = static_cast<u32>(cage.segments.size());
        struct Inc { u32 cell; bool rev; };
        std::vector<std::vector<Inc>> edgeInc(origEdgeCount);
        for (size_t ci = 0; ci < numCells; ++ci) {
            for (const auto& lp : cells[ci].loops) {
                for (const auto& ref : lp) {
                    if (ref.edge < origEdgeCount) edgeInc[ref.edge].push_back({static_cast<u32>(ci), ref.reversed});
                }
            }
        }
        std::vector<u8> visited(numCells, 0);
        std::vector<u32> queue;
        queue.reserve(numCells);
        const Vec3d refOrigin = cage.vertices[0].pos;
        for (size_t seed = 0; seed < numCells; ++seed) {
            if (visited[seed] || cells[seed].loops.empty()) continue;
            visited[seed] = 1;
            cellFlips[seed] = 0;
            queue.clear();
            queue.push_back(static_cast<u32>(seed));
            size_t head = 0;
            while (head < queue.size()) {
                const u32 cur = queue[head++];
                for (const auto& lp : cells[cur].loops) {
                    for (const auto& ref : lp) {
                        if (ref.edge >= origEdgeCount) continue;
                        const bool curEffRev = ref.reversed ^ (cellFlips[cur] != 0);
                        for (const auto& nb : edgeInc[ref.edge]) {
                            if (visited[nb.cell]) continue;
                            visited[nb.cell] = 1;
                            const bool wantRev = !curEffRev;
                            cellFlips[nb.cell] = (nb.rev != wantRev) ? 1u : 0u;
                            queue.push_back(nb.cell);
                        }
                    }
                }
            }
            bool isClosedComp = true;
            for (u32 c : queue) {
                for (const auto& lp : cells[c].loops) {
                    for (const auto& ref : lp) {
                        if (ref.edge < origEdgeCount && edgeInc[ref.edge].size() != 2) { isClosedComp = false; break; }
                    }
                    if (!isClosedComp) break;
                }
                if (!isClosedComp) break;
            }
            if (isClosedComp) {
                f64 vol6 = 0.0;
                for (u32 c : queue) {
                    if (cells[c].loops.empty() || cells[c].loops[0].empty()) continue;
                    const auto firstCp = orientedCubicCP(cage, cells[c].loops[0][0]);
                    const Vec3d faceRef = firstCp[0] - refOrigin;
                    Vec3d areaVec2{0.0, 0.0, 0.0};
                    for (const auto& lp : cells[c].loops) {
                        std::vector<Vec3d> pts;
                        pts.reserve(lp.size() * 2u);
                        for (const auto& r : lp) {
                            const auto cp = orientedCubicCP(cage, r);
                            pts.push_back(cp[0] - refOrigin);
                            pts.push_back(bezEvalD(cp, 0.5) - refOrigin);
                        }
                        const size_t m = pts.size();
                        if (m < 3u) continue;
                        for (size_t k = 0; k < m; ++k) {
                            areaVec2 = areaVec2 + cross(pts[k] - faceRef, pts[(k + 1u) % m] - faceRef);
                        }
                    }
                    const bool fl = cellFlips[c] != 0;
                    vol6 += dot(faceRef, fl ? -areaVec2 : areaVec2);
                }
                if (vol6 < 0.0) {
                    for (u32 c : queue) cellFlips[c] ^= 1u;
                }
            }
        }
    }

    // Merge consecutive collinear straight edges on non-planar >5-sided spatial cells
    // (matches index.html L2274-2278 so e.g. S6 spatial faces evaluate as 4/5-sided curved patches!),
    // while retaining the exact ordered chain of original segments per side for watertight T-junction-free stitching!
    SplineCageData workCageStorage;
    const SplineCageData* activeCagePtr = &cage;
    auto ensureWorkCage = [&]() -> SplineCageData& {
        if (activeCagePtr == &cage) {
            workCageStorage = cage;
            activeCagePtr = &workCageStorage;
        }
        return workCageStorage;
    };
    std::vector<std::vector<std::vector<SplineCellEdgeRef>>> cellSideOrigRefs(cells.size());
    for (size_t ci = 0; ci < cells.size(); ++ci) {
        auto& cell = cells[ci];
        if (cell.loops.size() != 1u || cell.loops[0].size() <= 5u) continue;
        if (cellIsPlanar(*activeCagePtr, cell)) continue;
        auto& lp = cell.loops[0];
        auto& sideRefs = cellSideOrigRefs[ci];
        sideRefs.resize(lp.size());
        for (size_t k = 0; k < lp.size(); ++k) sideRefs[k] = {lp[k]};
        bool merged = true;
        while (merged && lp.size() > 2u) {
            merged = false;
            for (size_t i = 0; i < lp.size(); ++i) {
                const size_t j = (i + 1u) % lp.size();
                const auto& r0 = lp[i];
                const auto& r1 = lp[j];
                if (r0.edge >= activeCagePtr->segments.size() || r1.edge >= activeCagePtr->segments.size()) continue;
                const auto& s0 = activeCagePtr->segments[r0.edge];
                const auto& s1 = activeCagePtr->segments[r1.edge];
                if (!isStraightSegment(*activeCagePtr, s0) || !isStraightSegment(*activeCagePtr, s1)) continue;
                const u32 va = r0.reversed ? s0.b : s0.a;
                const u32 vm = r0.reversed ? s0.a : s0.b;
                const u32 vm2 = r1.reversed ? s1.b : s1.a;
                const u32 vb = r1.reversed ? s1.a : s1.b;
                if (vm != vm2 || va == vb) continue;
                const Vec3d pa = activeCagePtr->vertices[va].pos;
                const Vec3d pm = activeCagePtr->vertices[vm].pos;
                const Vec3d pb = activeCagePtr->vertices[vb].pos;
                const Vec3d d0 = pm - pa;
                const Vec3d d1 = pb - pm;
                const Vec3d span = pb - pa;
                const f64 spanLen = length(span);
                if (spanLen <= 1e-12 || dot(d0, d1) <= 0.0) continue;
                if (length(cross(pm - pa, span)) > 1e-6 * spanLen * spanLen) continue;
                auto& wc = ensureWorkCage();
                SplineSegment syn{};
                syn.a = va;
                syn.b = vb;
                const u32 synIdx = static_cast<u32>(wc.segments.size());
                wc.segments.push_back(syn);
                const SplineCellEdgeRef mergedRef{synIdx, false};
                if (j == 0u) {
                    auto chain = std::move(sideRefs[i]);
                    chain.insert(chain.end(), sideRefs[0].begin(), sideRefs[0].end());
                    sideRefs.pop_back();
                    sideRefs[0] = std::move(chain);
                    lp.pop_back();
                    lp[0] = mergedRef;
                } else {
                    sideRefs[i].insert(sideRefs[i].end(), sideRefs[j].begin(), sideRefs[j].end());
                    sideRefs.erase(sideRefs.begin() + static_cast<ptrdiff_t>(j));
                    lp[i] = mergedRef;
                    lp.erase(lp.begin() + static_cast<ptrdiff_t>(j));
                }
                merged = true;
                break;
            }
        }
    }
    const SplineCageData& evalCage = *activeCagePtr;

    const u32 scaledReq = static_cast<u32>(std::max<long>(
        1l, std::lround(static_cast<f64>(options.subdiv) * static_cast<f64>(outPlan.lodScale))));
    const u32 fsubdiv = clampSplinePatchSubdiv(scaledReq, cells.size());
    outPlan.effectiveSubdiv = fsubdiv;

    // 1. Pack cage vertices & edges
    outPlan.cageVerts.reserve(evalCage.vertices.size());
    for (const auto& v : evalCage.vertices) {
        outPlan.cageVerts.push_back({static_cast<f32>(v.pos.x), static_cast<f32>(v.pos.y), static_cast<f32>(v.pos.z), 0.0f});
    }

    const u32 edgeCount = static_cast<u32>(evalCage.segments.size());
    outPlan.edgeCount = edgeCount;
    outPlan.cageEdges.reserve(static_cast<size_t>(edgeCount) * 2u);
    std::vector<u32> edgeSubdivs(edgeCount, fsubdiv);

    for (u32 ei = 0; ei < edgeCount; ++ei) {
        const auto& seg = evalCage.segments[ei];
        const u32 aIdx = std::min<u32>(seg.a, static_cast<u32>(evalCage.vertices.size() - 1));
        const u32 bIdx = std::min<u32>(seg.b, static_cast<u32>(evalCage.vertices.size() - 1));
        outPlan.cageEdges.push_back({static_cast<f32>(seg.ha.x), static_cast<f32>(seg.ha.y), static_cast<f32>(seg.ha.z), u2f(aIdx)});
        outPlan.cageEdges.push_back({static_cast<f32>(seg.hb.x), static_cast<f32>(seg.hb.y), static_cast<f32>(seg.hb.z), u2f(bIdx)});

        if (options.mode == SplinePatchMode::Organic) {
            edgeSubdivs[ei] = fsubdiv;
        } else {
            edgeSubdivs[ei] = computeCadEdgeSubdiv(evalCage, ei, outPlan.lodScale);
        }
    }

    // CAD-only normal-twist refinement along straight/gentle edges on non-planar quads
    if (options.mode == SplinePatchMode::Cad) {
        applyNormalTwistSubdivs(evalCage, cells, edgeSubdivs, outPlan.lodScale);
    }

    std::vector<u8> aliasSideMask; // Exact per-alias cell side bitmask (bits 0..4) for zero-false-diagonal triEdgeFlags!

    auto addAlias = [&](u32 gpuCellIdx, f32 u, f32 v, Vec2f uv, u32 edgeFlag,
                        bool isFlatCap = false, u32 packedEdgeForCap = 0u, u8 sideMask = 0u) -> u32 {
        const u32 aid = static_cast<u32>(outPlan.aliasUvs.size());
        outPlan.aliasTasks.push_back(gpuCellIdx | 0x80000000u);
        outPlan.aliasTasks.push_back(aid);
        outPlan.aliasTasks.push_back(f2u(u));
        outPlan.aliasTasks.push_back(isFlatCap ? packedEdgeForCap : f2u(v));
        outPlan.aliasUvs.push_back(uv);
        outPlan.aliasEdgeFlags.push_back(edgeFlag);
        aliasSideMask.push_back(sideMask);
        return aid;
    };

    u32 currentOrigCellIdx = 0u;
    auto emitTri = [&](u32 a0, u32 a1, u32 a2, bool flip, i32 explicitEdgeMask = -1) {
        const u32 v0 = a0;
        const u32 v1 = flip ? a2 : a1;
        const u32 v2 = flip ? a1 : a2;
        outPlan.indices.push_back(v0);
        outPlan.indices.push_back(v1);
        outPlan.indices.push_back(v2);
        outPlan.triCellIds.push_back(currentOrigCellIdx);

        u8 tef = 0u;
        if (explicitEdgeMask >= 0) {
            tef = static_cast<u8>(explicitEdgeMask);
        } else {
            const u8 m0 = aliasSideMask[v0];
            const u8 m1 = aliasSideMask[v1];
            const u8 m2 = aliasSideMask[v2];
            if ((m1 & m2) != 0u) tef |= 1u; // bc (opposite v0)
            if ((m2 & m0) != 0u) tef |= 2u; // ca (opposite v1)
            if ((m0 & m1) != 0u) tef |= 4u; // ab (opposite v2)
        }
        outPlan.triEdgeFlags.push_back(tef);
    };

    // Symmetric midpoint watertight CCW strip stitcher between outer & inner chains
    auto stitchStrip = [&](const std::vector<u32>& oA, const std::vector<f32>& oT,
                           const std::vector<u32>& iA, const std::vector<f32>& iT,
                           bool flip) {
        size_t i = 0, j = 0;
        const size_t oMax = oA.size() - 1;
        const size_t iMax = iA.size() - 1;
        while (i < oMax || j < iMax) {
            bool advO = false;
            if (j == iMax) advO = true;
            else if (i < oMax) {
                const f32 midO = 0.5f * (oT[i] + oT[i + 1]);
                const f32 midI = 0.5f * (iT[j] + iT[j + 1]);
                advO = (midO <= midI + 1e-6f);
            }
            if (advO) {
                emitTri(oA[i], oA[i + 1], iA[j], flip);
                ++i;
            } else {
                emitTri(oA[i], iA[j + 1], iA[j], flip);
                ++j;
            }
        }
    };

    const bool hasPatchUv = (options.patchUV != nullptr);
    outPlan.hasAuthoredUv = hasPatchUv;

    // 3. Emit GPU cellDefs & aliasTasks for every cell
    for (size_t fi = 0; fi < numCells; ++fi) {
        currentOrigCellIdx = static_cast<u32>(fi);
        const auto& cell = cells[fi];
        if (cell.loops.empty() || cell.loops[0].size() < 2) continue;
        const auto& loop = cell.loops[0];
        const u32 sides = static_cast<u32>(loop.size());
        const u32 flip  = cellFlips[fi];

        const bool useFlatCap = shouldUseFlatCap(evalCage, cell, options.mode, edgeSubdivs, hasPatchUv);

        if (!useFlatCap && sides >= 2 && sides <= 5) {
            const u32 ci = outPlan.cellCount++;
            u32 packed[5]{0, 0, 0, 0, 0};
            u32 ns[5]{1, 1, 1, 1, 1};
            for (u32 k = 0; k < sides; ++k) {
                const u32 eid = std::min<u32>(loop[k].edge, edgeCount - 1u);
                packed[k] = (eid << 1u) | (loop[k].reversed ? 1u : 0u);
                ns[k] = std::max<u32>(1u, edgeSubdivs[eid]);
            }
            outPlan.cellDefs.push_back(sides);
            outPlan.cellDefs.push_back(flip);
            outPlan.cellDefs.push_back(packed[0]);
            outPlan.cellDefs.push_back(packed[1]);
            outPlan.cellDefs.push_back(packed[2]);
            outPlan.cellDefs.push_back(packed[3]);
            outPlan.cellDefs.push_back(packed[4]);
            outPlan.cellDefs.push_back(0u);

            if (sides == 4) {
                const auto& origRefs4 = cellSideOrigRefs[fi];
                bool hasMergedSide = false;
                u32 effSideN[4] = {ns[0], ns[1], ns[2], ns[3]};
                if (origRefs4.size() == 4u) {
                    for (u32 s = 0; s < 4u; ++s) {
                        if (origRefs4[s].size() > 1u) {
                            hasMergedSide = true;
                            u32 tot = 0u;
                            for (const auto& r : origRefs4[s]) tot += std::max<u32>(1u, edgeSubdivs[std::min<u32>(r.edge, edgeCount - 1u)]);
                            effSideN[s] = std::max<u32>(1u, tot);
                        }
                    }
                }
                const u32 n0 = effSideN[0], n1 = effSideN[1], n2 = effSideN[2], n3 = effSideN[3];
                const u32 nu = std::max(n0, n2);
                const u32 nv = std::max(n1, n3);

                if (!hasMergedSide && nu == 1 && nv == 1) {
                    const u32 a0 = addAlias(ci, 0.0f, 0.0f, {0.0f, 0.0f}, 1u, false, 0u, (1u << 0) | (1u << 3));
                    const u32 a1 = addAlias(ci, 1.0f, 0.0f, {1.0f, 0.0f}, 1u, false, 0u, (1u << 0) | (1u << 1));
                    const u32 a2 = addAlias(ci, 1.0f, 1.0f, {1.0f, 1.0f}, 1u, false, 0u, (1u << 1) | (1u << 2));
                    const u32 a3 = addAlias(ci, 0.0f, 1.0f, {0.0f, 1.0f}, 1u, false, 0u, (1u << 2) | (1u << 3));
                    emitTri(a0, a1, a2, flip != 0);
                    emitTri(a0, a2, a3, flip != 0);
                } else if (!hasMergedSide && nv == 1 && nu <= 2u * std::min(n0, n2)) {
                    // 1-row narrow strip preservation (max <= 2*min)
                    std::vector<u32> bA, tA;
                    std::vector<f32> bT, tT;
                    for (u32 i = 0; i <= n0; ++i) {
                        const f32 u = static_cast<f32>(i) / static_cast<f32>(n0);
                        const u8 sm = static_cast<u8>((1u << 0) | (i == 0 ? (1u << 3) : 0u) | (i == n0 ? (1u << 1) : 0u));
                        bA.push_back(addAlias(ci, u, 0.0f, {u, 0.0f}, 1u, false, 0u, sm));
                        bT.push_back(u);
                    }
                    for (u32 i = 0; i <= n2; ++i) {
                        const f32 u = static_cast<f32>(i) / static_cast<f32>(n2);
                        const u8 sm = static_cast<u8>((1u << 2) | (i == 0 ? (1u << 3) : 0u) | (i == n2 ? (1u << 1) : 0u));
                        tA.push_back(addAlias(ci, u, 1.0f, {u, 1.0f}, 1u, false, 0u, sm));
                        tT.push_back(u);
                    }
                    stitchStrip(bA, bT, tA, tT, flip != 0);
                } else if (!hasMergedSide && nu == 1 && nv <= 2u * std::min(n1, n3)) {
                    std::vector<u32> rA, lA;
                    std::vector<f32> rT, lT;
                    for (u32 j = 0; j <= n1; ++j) {
                        const f32 v = static_cast<f32>(j) / static_cast<f32>(n1);
                        const u8 sm = static_cast<u8>((1u << 1) | (j == 0 ? (1u << 0) : 0u) | (j == n1 ? (1u << 2) : 0u));
                        rA.push_back(addAlias(ci, 1.0f, v, {1.0f, v}, 1u, false, 0u, sm));
                        rT.push_back(v);
                    }
                    for (u32 j = 0; j <= n3; ++j) {
                        const f32 v = static_cast<f32>(j) / static_cast<f32>(n3);
                        const u8 sm = static_cast<u8>((1u << 3) | (j == 0 ? (1u << 0) : 0u) | (j == n3 ? (1u << 2) : 0u));
                        lA.push_back(addAlias(ci, 0.0f, v, {0.0f, v}, 1u, false, 0u, sm));
                        lT.push_back(v);
                    }
                    stitchStrip(rA, rT, lA, lT, flip != 0);
                } else if (!hasMergedSide && n0 == nu && n2 == nu && n1 == nv && n3 == nv) {
                    const u32 nx1 = nu + 1u;
                    std::vector<u32> grid(static_cast<size_t>(nx1) * (nv + 1u));
                    for (u32 j = 0; j <= nv; ++j) {
                        const f32 v = static_cast<f32>(j) / static_cast<f32>(nv);
                        for (u32 i = 0; i <= nu; ++i) {
                            const f32 u = static_cast<f32>(i) / static_cast<f32>(nu);
                            const u8 sm = static_cast<u8>((j == 0 ? (1u << 0) : 0u) | (i == nu ? (1u << 1) : 0u) |
                                                          (j == nv ? (1u << 2) : 0u) | (i == 0 ? (1u << 3) : 0u));
                            const u32 ef = sm != 0u ? 1u : 0u;
                            grid[static_cast<size_t>(j) * nx1 + i] = addAlias(ci, u, v, {u, v}, ef, false, 0u, sm);
                        }
                    }
                    for (u32 j = 0; j < nv; ++j) {
                        for (u32 i = 0; i < nu; ++i) {
                            const u32 a = grid[static_cast<size_t>(j) * nx1 + i];
                            const u32 b = grid[static_cast<size_t>(j) * nx1 + i + 1];
                            const u32 c = grid[static_cast<size_t>(j + 1) * nx1 + i + 1];
                            const u32 d = grid[static_cast<size_t>(j + 1) * nx1 + i];
                            emitTri(a, b, c, flip != 0);
                            emitTri(a, c, d, flip != 0);
                        }
                    }
                } else {
                    // Progressive 2:1 concentric-ring quad transitions for mismatched or collinearly merged non-planar CAD quads
                    const u32 effNu = std::clamp(nu, 2u, kFastPatchMaxSubdiv);
                    const u32 effNv = std::clamp(nv, 2u, kFastPatchMaxSubdiv);
                    const u32 iw = effNu - 1u, ih = effNv - 1u;
                    std::vector<u32> inA(static_cast<size_t>(iw) * ih);
                    for (u32 j = 0; j < ih; ++j) {
                        const f32 v = static_cast<f32>(j + 1u) / static_cast<f32>(effNv);
                        for (u32 i = 0; i < iw; ++i) {
                            const f32 u = static_cast<f32>(i + 1u) / static_cast<f32>(effNu);
                            inA[static_cast<size_t>(j) * iw + i] = addAlias(ci, u, v, {u, v}, 0u);
                        }
                    }
                    for (u32 j = 0; j + 1 < ih; ++j) {
                        for (u32 i = 0; i + 1 < iw; ++i) {
                            const u32 a = inA[static_cast<size_t>(j) * iw + i];
                            const u32 b = inA[static_cast<size_t>(j) * iw + i + 1];
                            const u32 c = inA[static_cast<size_t>(j + 1) * iw + i + 1];
                            const u32 d = inA[static_cast<size_t>(j + 1) * iw + i];
                            emitTri(a, b, c, flip != 0);
                            emitTri(a, c, d, flip != 0);
                        }
                    }
                    const u32 ca[4] = {
                        addAlias(ci, 0.0f, 0.0f, {0.0f, 0.0f}, 1u, false, 0u, (1u << 0) | (1u << 3)),
                        addAlias(ci, 1.0f, 0.0f, {1.0f, 0.0f}, 1u, false, 0u, (1u << 0) | (1u << 1)),
                        addAlias(ci, 1.0f, 1.0f, {1.0f, 1.0f}, 1u, false, 0u, (1u << 1) | (1u << 2)),
                        addAlias(ci, 0.0f, 1.0f, {0.0f, 1.0f}, 1u, false, 0u, (1u << 2) | (1u << 3)),
                    };
                    auto evalOrigExactF = [&](const SplineCellEdgeRef& ref, u32 step, u32 totalSteps) -> Vec3f {
                        const auto& seg = evalCage.segments[std::min<u32>(ref.edge, edgeCount - 1u)];
                        const u32 cs = ref.reversed ? (totalSteps - step) : step;
                        if (cs == 0u) return evalCage.vertices[seg.a].pos.toFloat();
                        if (cs >= totalSteps) return evalCage.vertices[seg.b].pos.toFloat();
                        const Vec3d pa = evalCage.vertices[seg.a].pos;
                        const Vec3d pb = evalCage.vertices[seg.b].pos;
                        const f64 ch = length(pb - pa);
                        const bool st = (ch > 1e-12 && length(seg.ha) <= 1e-6 * ch && length(seg.hb) <= 1e-6 * ch);
                        const Vec3d p1 = st ? (pa + (pb - pa) * (1.0 / 3.0)) : (pa + seg.ha);
                        const Vec3d p2 = st ? (pa + (pb - pa) * (2.0 / 3.0)) : (pb + seg.hb);
                        const f64 tt = static_cast<f64>(cs) / static_cast<f64>(totalSteps);
                        const f64 ss = 1.0 - tt;
                        return (pa * (ss * ss * ss) + p1 * (3.0 * ss * ss * tt) + p2 * (3.0 * ss * tt * tt) + pb * (tt * tt * tt)).toFloat();
                    };
                    auto buildOuter = [&](u32 sideIdx, u32 sideN, u32 c0, u32 c1, u8 sideBit, auto uvFn) {
                        std::vector<u32> a{ca[c0]};
                        std::vector<f32> t{0.0f};
                        if (origRefs4.size() == 4u && origRefs4[sideIdx].size() > 1u) {
                            const auto& refs = origRefs4[sideIdx];
                            const auto cpStart = orientedCubicCP(evalCage, refs.front());
                            const auto cpEnd   = orientedCubicCP(evalCage, refs.back());
                            const Vec3d pa = cpStart[0], pb = cpEnd[3];
                            const Vec3d chord = pb - pa;
                            const f64 len2 = std::max(dot(chord, chord), 1e-24);
                            for (size_t ri = 0; ri < refs.size(); ++ri) {
                                const auto& origR = refs[ri];
                                const u32 sub = std::max<u32>(1u, edgeSubdivs[std::min<u32>(origR.edge, edgeCount - 1u)]);
                                const auto cp = orientedCubicCP(evalCage, origR);
                                const u32 kStart = (ri == 0u) ? 1u : 0u;
                                for (u32 k = kStart; k < sub; ++k) {
                                    const Vec3d pt = bezEvalD(cp, static_cast<f64>(k) / static_cast<f64>(sub));
                                    const f32 s = static_cast<f32>(std::clamp(dot(pt - pa, chord) / len2, 0.0, 1.0));
                                    const Vec2f p = uvFn(s);
                                    const u32 aid = addAlias(ci, p.x, p.y, p, 1u, false, 0u, sideBit);
                                    outPlan.exactBoundaryPosOverrides.push_back({aid, evalOrigExactF(origR, k, sub)});
                                    a.push_back(aid);
                                    t.push_back(s);
                                }
                            }
                        } else {
                            for (u32 k = 1; k < sideN; ++k) {
                                const f32 s = static_cast<f32>(k) / static_cast<f32>(sideN);
                                const Vec2f p = uvFn(s);
                                a.push_back(addAlias(ci, p.x, p.y, p, 1u, false, 0u, sideBit));
                                t.push_back(s);
                            }
                        }
                        a.push_back(ca[c1]);
                        t.push_back(1.0f);
                        return std::pair{std::move(a), std::move(t)};
                    };
                    auto [s0A, s0T] = buildOuter(0, n0, 0, 1, 1u << 0, [](f32 s) { return Vec2f{s, 0.0f}; });
                    auto [s1A, s1T] = buildOuter(1, n1, 1, 2, 1u << 1, [](f32 s) { return Vec2f{1.0f, s}; });
                    auto [s2A, s2T] = buildOuter(2, n2, 2, 3, 1u << 2, [](f32 s) { return Vec2f{1.0f - s, 1.0f}; });
                    auto [s3A, s3T] = buildOuter(3, n3, 3, 0, 1u << 3, [](f32 s) { return Vec2f{0.0f, 1.0f - s}; });

                    std::vector<u32> i0A, i1A, i2A, i3A;
                    std::vector<f32> i0T, i1T, i2T, i3T;
                    for (u32 i = 0; i < iw; ++i) { i0A.push_back(inA[i]); i0T.push_back(static_cast<f32>(i + 1u) / static_cast<f32>(effNu)); }
                    for (u32 j = 0; j < ih; ++j) { i1A.push_back(inA[j * iw + (iw - 1)]); i1T.push_back(static_cast<f32>(j + 1u) / static_cast<f32>(effNv)); }
                    for (u32 i = 0; i < iw; ++i) { i2A.push_back(inA[(ih - 1) * iw + (iw - 1 - i)]); i2T.push_back(static_cast<f32>(i + 1u) / static_cast<f32>(effNu)); }
                    for (u32 j = 0; j < ih; ++j) { i3A.push_back(inA[(ih - 1 - j) * iw]); i3T.push_back(static_cast<f32>(j + 1u) / static_cast<f32>(effNv)); }

                    // Insert progressive 2:1 intermediate transition strip when side subdiv ratio exceeds 2:1
                    auto stitchProgressive = [&](const std::vector<u32>& outA, const std::vector<f32>& outT,
                                                 const std::vector<u32>& inRingA, const std::vector<f32>& inRingT,
                                                 auto midUvFn) {
                        const size_t nOut = outA.size() - 1;
                        const size_t nIn  = std::max<size_t>(1, inRingA.size());
                        if (nOut > 2 * nIn + 2 && nIn >= 2) {
                            const size_t midN = (nOut + nIn) / 2;
                            std::vector<u32> mA;
                            std::vector<f32> mT;
                            mA.reserve(midN + 1);
                            mT.reserve(midN + 1);
                            for (size_t k = 0; k <= midN; ++k) {
                                const f32 s = static_cast<f32>(k) / static_cast<f32>(midN);
                                const Vec2f uv = midUvFn(s);
                                mA.push_back(addAlias(ci, uv.x, uv.y, uv, 0u));
                                mT.push_back(s);
                            }
                            stitchStrip(outA, outT, mA, mT, flip != 0);
                            stitchStrip(mA, mT, inRingA, inRingT, flip != 0);
                        } else {
                            stitchStrip(outA, outT, inRingA, inRingT, flip != 0);
                        }
                    };

                    const f32 du = 0.5f / static_cast<f32>(effNu);
                    const f32 dv = 0.5f / static_cast<f32>(effNv);
                    stitchProgressive(s0A, s0T, i0A, i0T, [dv](f32 s) { return Vec2f{s, dv}; });
                    stitchProgressive(s1A, s1T, i1A, i1T, [du](f32 s) { return Vec2f{1.0f - du, s}; });
                    stitchProgressive(s2A, s2T, i2A, i2T, [dv](f32 s) { return Vec2f{1.0f - s, 1.0f - dv}; });
                    stitchProgressive(s3A, s3T, i3A, i3T, [du](f32 s) { return Vec2f{du, 1.0f - s}; });
                }
            } else if (sides == 3) {
                const u32 n0 = ns[0], n1 = ns[1], n2 = ns[2];
                if (n0 == n1 && n1 == n2) {
                    const u32 n = n0;
                    std::vector<std::vector<u32>> rows(n + 1u);
                    for (u32 j = 0; j <= n; ++j) {
                        rows[j].resize(n - j + 1u);
                        for (u32 i = 0; i <= n - j; ++i) {
                            const f32 w1 = static_cast<f32>(i) / static_cast<f32>(n);
                            const f32 w2 = static_cast<f32>(j) / static_cast<f32>(n);
                            const u8 sm = static_cast<u8>((j == 0 ? (1u << 0) : 0u) | (i + j == n ? (1u << 1) : 0u) | (i == 0 ? (1u << 2) : 0u));
                            const u32 ef = sm != 0u ? 1u : 0u;
                            rows[j][i] = addAlias(ci, w1, w2, {w1, w2}, ef, false, 0u, sm);
                        }
                    }
                    for (u32 j = 0; j < n; ++j) {
                        for (u32 i = 0; i < n - j; ++i) {
                            emitTri(rows[j][i], rows[j][i + 1], rows[j + 1][i], flip != 0);
                            if (i + 1 < n - j) {
                                emitTri(rows[j][i + 1], rows[j + 1][i + 1], rows[j + 1][i], flip != 0);
                            }
                        }
                    }
                } else {
                    const Vec2f cBary[3] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}};
                    const u32 ca[3] = {
                        addAlias(ci, 0.0f, 0.0f, {0.0f, 0.0f}, 1u, false, 0u, (1u << 0) | (1u << 2)),
                        addAlias(ci, 1.0f, 0.0f, {1.0f, 0.0f}, 1u, false, 0u, (1u << 0) | (1u << 1)),
                        addAlias(ci, 0.0f, 1.0f, {0.0f, 1.0f}, 1u, false, 0u, (1u << 1) | (1u << 2)),
                    };
                    std::array<std::vector<u32>, 3> prevA;
                    std::array<std::vector<f32>, 3> prevT;
                    for (u32 k = 0; k < 3u; ++k) {
                        const u32 nk = (k + 1u) % 3u;
                        const u32 cnt = ns[k];
                        prevA[k].push_back(ca[k]);
                        prevT[k].push_back(0.0f);
                        for (u32 j = 1u; j < cnt; ++j) {
                            const f32 f = static_cast<f32>(j) / static_cast<f32>(cnt);
                            const f32 w1 = cBary[k].x + (cBary[nk].x - cBary[k].x) * f;
                            const f32 w2 = cBary[k].y + (cBary[nk].y - cBary[k].y) * f;
                            prevA[k].push_back(addAlias(ci, w1, w2, {w1, w2}, 1u, false, 0u, static_cast<u8>(1u << k)));
                            prevT[k].push_back(f);
                        }
                        prevA[k].push_back(ca[nk]);
                        prevT[k].push_back(1.0f);
                    }
                    std::vector<std::array<u32, 3>> schedule;
                    std::array<u32, 3> cur{n0, n1, n2};
                    while (schedule.size() < 16u) {
                        const u32 hi = std::max({cur[0], cur[1], cur[2]});
                        const u32 lo = std::min({cur[0], cur[1], cur[2]});
                        if (hi <= 1u) break;
                        const u32 mid = std::max(lo, (hi + 1u) / 2u);
                        std::array<u32, 3> nxt{};
                        for (u32 k = 0; k < 3u; ++k) {
                            nxt[k] = (hi == lo) ? std::max<u32>(1u, (cur[k] + 1u) / 2u)
                                                : (cur[k] > mid ? std::max(mid, (cur[k] + 1u) / 2u) : std::min(mid, cur[k] * 2u));
                        }
                        if (nxt == cur) break;
                        cur = nxt;
                        schedule.push_back(cur);
                        if (cur[0] == 1u && cur[1] == 1u && cur[2] == 1u) break;
                    }
                    const u32 R = static_cast<u32>(schedule.size()) + 1u;
                    for (u32 r = 1u; r <= schedule.size(); ++r) {
                        const f32 sc = static_cast<f32>(R - r) / static_cast<f32>(R);
                        const auto& rc = schedule[r - 1u];
                        Vec2f pC[3];
                        u32 ra[3];
                        for (u32 k = 0; k < 3u; ++k) {
                            pC[k] = {1.0f / 3.0f + (cBary[k].x - 1.0f / 3.0f) * sc,
                                     1.0f / 3.0f + (cBary[k].y - 1.0f / 3.0f) * sc};
                            ra[k] = addAlias(ci, pC[k].x, pC[k].y, pC[k], 0u);
                        }
                        std::array<std::vector<u32>, 3> nextA;
                        std::array<std::vector<f32>, 3> nextT;
                        for (u32 k = 0; k < 3u; ++k) {
                            const u32 nk = (k + 1u) % 3u;
                            const u32 cnt = rc[k];
                            nextA[k].push_back(ra[k]);
                            nextT[k].push_back(0.0f);
                            for (u32 j = 1u; j < cnt; ++j) {
                                const f32 f = static_cast<f32>(j) / static_cast<f32>(cnt);
                                const f32 w1 = pC[k].x + (pC[nk].x - pC[k].x) * f;
                                const f32 w2 = pC[k].y + (pC[nk].y - pC[k].y) * f;
                                nextA[k].push_back(addAlias(ci, w1, w2, {w1, w2}, 0u));
                                nextT[k].push_back(f);
                            }
                            nextA[k].push_back(ra[nk]);
                            nextT[k].push_back(1.0f);
                            stitchStrip(prevA[k], prevT[k], nextA[k], nextT[k], flip != 0);
                        }
                        prevA = std::move(nextA);
                        prevT = std::move(nextT);
                    }
                    const u32 vc = addAlias(ci, 1.0f / 3.0f, 1.0f / 3.0f, {1.0f / 3.0f, 1.0f / 3.0f}, 0u);
                    const std::vector<u32> cArr{vc};
                    const std::vector<f32> cT{0.5f};
                    for (u32 k = 0; k < 3u; ++k) stitchStrip(prevA[k], prevT[k], cArr, cT, flip != 0);
                }
            } else if (sides == 2) {
                const u32 nu = std::max({ns[0], ns[1], 2u});
                const u32 nv = std::max<u32>(options.mode == SplinePatchMode::Organic ? fsubdiv : std::min(fsubdiv, nu), 2u);
                const u32 aStart = addAlias(ci, 0.0f, 0.5f, {0.0f, 0.5f}, 1u, false, 0u, (1u << 0) | (1u << 1));
                const u32 aEnd   = addAlias(ci, 1.0f, 0.5f, {1.0f, 0.5f}, 1u, false, 0u, (1u << 0) | (1u << 1));
                std::vector<std::vector<u32>> cols(nu - 1u);
                for (u32 i = 1; i < nu; ++i) {
                    const f32 u = static_cast<f32>(i) / static_cast<f32>(nu);
                    cols[i - 1].resize(nv + 1u);
                    for (u32 j = 0; j <= nv; ++j) {
                        const f32 v = static_cast<f32>(j) / static_cast<f32>(nv);
                        const u8 sm = static_cast<u8>((j == 0 ? (1u << 0) : 0u) | (j == nv ? (1u << 1) : 0u));
                        const u32 ef = sm != 0u ? 1u : 0u;
                        cols[i - 1][j] = addAlias(ci, u, v, {u, v}, ef, false, 0u, sm);
                    }
                }
                for (u32 j = 0; j < nv; ++j) emitTri(aStart, cols[0][j], cols[0][j + 1], flip != 0);
                for (u32 i = 0; i + 2 < nu; ++i) {
                    for (u32 j = 0; j < nv; ++j) {
                        emitTri(cols[i][j], cols[i + 1][j], cols[i + 1][j + 1], flip != 0);
                        emitTri(cols[i][j], cols[i + 1][j + 1], cols[i][j + 1], flip != 0);
                    }
                }
                for (u32 j = 0; j < nv; ++j) emitTri(cols.back()[j], aEnd, cols.back()[j + 1], flip != 0);
            } else if (sides == 5) {
                const bool uniformPent = (ns[0] == ns[1] && ns[1] == ns[2] && ns[2] == ns[3] && ns[3] == ns[4]);
                const u32 centerAlias = addAlias(ci, 0.0f, 0.0f, {0.5f, 0.5f}, 0u);
                if (uniformPent) {
                    const u32 n = std::max<u32>(ns[0], 1u);
                    std::vector<std::vector<u32>> rings(n + 1u);
                    rings[0] = {centerAlias};
                    for (u32 r = 1; r <= n; ++r) {
                        const f32 rf = static_cast<f32>(r) / static_cast<f32>(n);
                        rings[r].reserve(5u * r);
                        for (u32 side = 0; side < 5u; ++side) {
                            const u32 next = (side + 1u) % 5u;
                            const u32 prev = (side + 4u) % 5u;
                            for (u32 k = 0; k < r; ++k) {
                                const f32 t = static_cast<f32>(k) / static_cast<f32>(r);
                                const f32 px = rf * (kPentVx[side] * (1.0f - t) + kPentVx[next] * t);
                                const f32 py = rf * (kPentVy[side] * (1.0f - t) + kPentVy[next] * t);
                                const Vec2f uv{0.5f + 0.45f * px, 0.5f + 0.45f * py};
                                const u8 sm = (r == n)
                                                  ? static_cast<u8>((1u << side) | (k == 0 ? (1u << prev) : 0u))
                                                  : 0u;
                                rings[r].push_back(addAlias(ci, px, py, uv, r == n ? 1u : 0u, false, 0u, sm));
                            }
                        }
                    }
                    for (u32 s = 0; s < 5u; ++s) emitTri(centerAlias, rings[1][s], rings[1][(s + 1u) % 5u], flip != 0);
                    for (u32 r = 2; r <= n; ++r) {
                        const u32 prevTotal = 5u * (r - 1u);
                        const u32 curTotal  = 5u * r;
                        for (u32 side = 0; side < 5u; ++side) {
                            for (u32 k = 0; k < r; ++k) {
                                const u32 o0 = rings[r][(side * r + k) % curTotal];
                                const u32 o1 = rings[r][(side * r + k + 1u) % curTotal];
                                const u32 i0 = rings[r - 1][(side * (r - 1u) + std::min(k, r - 1u)) % prevTotal];
                                emitTri(i0, o0, o1, flip != 0);
                                if (k + 1u < r) {
                                    const u32 i1 = rings[r - 1][(side * (r - 1u) + k + 1u) % prevTotal];
                                    emitTri(i0, o1, i1, flip != 0);
                                }
                            }
                        }
                    }
                } else {
                    // Progressive <=2:1 per-side concentric rings from perimeter inward (exact parity with index.html!)
                    u32 ca[5];
                    for (u32 k = 0; k < 5u; ++k) {
                        const u32 prev = (k + 4u) % 5u;
                        const u8 sm = static_cast<u8>((1u << k) | (1u << prev));
                        ca[k] = addAlias(ci, kPentVx[k], kPentVy[k], {0.5f + 0.45f * kPentVx[k], 0.5f + 0.45f * kPentVy[k]}, 1u, false, 0u, sm);
                    }
                    std::array<std::vector<u32>, 5> prevA;
                    std::array<std::vector<f32>, 5> prevT;
                    for (u32 k = 0; k < 5u; ++k) {
                        const u32 nk = (k + 1u) % 5u;
                        const u32 cnt = std::max<u32>(1u, ns[k]);
                        prevA[k].push_back(ca[k]);
                        prevT[k].push_back(0.0f);
                        for (u32 j = 1u; j < cnt; ++j) {
                            const f32 f = static_cast<f32>(j) / static_cast<f32>(cnt);
                            const f32 px = kPentVx[k] + (kPentVx[nk] - kPentVx[k]) * f;
                            const f32 py = kPentVy[k] + (kPentVy[nk] - kPentVy[k]) * f;
                            prevA[k].push_back(addAlias(ci, px, py, {0.5f + 0.45f * px, 0.5f + 0.45f * py}, 1u, false, 0u, static_cast<u8>(1u << k)));
                            prevT[k].push_back(f);
                        }
                        prevA[k].push_back(ca[nk]);
                        prevT[k].push_back(1.0f);
                    }
                    std::vector<std::array<u32, 5>> schedule;
                    std::array<u32, 5> cur{ns[0], ns[1], ns[2], ns[3], ns[4]};
                    while (schedule.size() < 16u) {
                        const u32 hi = std::max({cur[0], cur[1], cur[2], cur[3], cur[4]});
                        const u32 lo = std::min({cur[0], cur[1], cur[2], cur[3], cur[4]});
                        if (hi <= 1u) break;
                        const u32 mid = std::max(lo, (hi + 1u) / 2u);
                        std::array<u32, 5> nxt{};
                        for (u32 k = 0; k < 5u; ++k) {
                            nxt[k] = (hi == lo) ? std::max<u32>(1u, (cur[k] + 1u) / 2u)
                                                : (cur[k] > mid ? std::max(mid, (cur[k] + 1u) / 2u) : std::min(mid, cur[k] * 2u));
                        }
                        if (nxt == cur) break;
                        cur = nxt;
                        schedule.push_back(cur);
                        if (cur[0] == 1u && cur[1] == 1u && cur[2] == 1u && cur[3] == 1u && cur[4] == 1u) break;
                    }
                    const u32 R = static_cast<u32>(schedule.size()) + 1u;
                    for (u32 r = 1u; r <= schedule.size(); ++r) {
                        const f32 sc = static_cast<f32>(R - r) / static_cast<f32>(R);
                        const auto& rc = schedule[r - 1u];
                        u32 ra[5];
                        for (u32 k = 0; k < 5u; ++k) {
                            const f32 px = sc * kPentVx[k], py = sc * kPentVy[k];
                            ra[k] = addAlias(ci, px, py, {0.5f + 0.45f * px, 0.5f + 0.45f * py}, 0u);
                        }
                        std::array<std::vector<u32>, 5> nextA;
                        std::array<std::vector<f32>, 5> nextT;
                        for (u32 k = 0; k < 5u; ++k) {
                            const u32 nk = (k + 1u) % 5u;
                            const u32 cnt = rc[k];
                            nextA[k].push_back(ra[k]);
                            nextT[k].push_back(0.0f);
                            for (u32 j = 1u; j < cnt; ++j) {
                                const f32 f = static_cast<f32>(j) / static_cast<f32>(cnt);
                                const f32 px = sc * (kPentVx[k] + (kPentVx[nk] - kPentVx[k]) * f);
                                const f32 py = sc * (kPentVy[k] + (kPentVy[nk] - kPentVy[k]) * f);
                                nextA[k].push_back(addAlias(ci, px, py, {0.5f + 0.45f * px, 0.5f + 0.45f * py}, 0u));
                                nextT[k].push_back(f);
                            }
                            nextA[k].push_back(ra[nk]);
                            nextT[k].push_back(1.0f);
                            stitchStrip(prevA[k], prevT[k], nextA[k], nextT[k], flip != 0);
                        }
                        prevA = std::move(nextA);
                        prevT = std::move(nextT);
                    }
                    const std::vector<u32> cArr{centerAlias};
                    const std::vector<f32> cT{0.5f};
                    for (u32 k = 0; k < 5u; ++k) stitchStrip(prevA[k], prevT[k], cArr, cT, flip != 0);
                }
            }
        } else {
            // Flat cap (6+-sided, planar mismatched quad, circular/concave cap, OR flat cap WITH HOLES!)
            struct CapSample {
                Vec3d pt{};
                u32   packedEdge = 0;
                f32   param      = 0.0f;
            };
            std::vector<std::vector<CapSample>> loopSamples;
            loopSamples.reserve(cell.loops.size());
            for (const auto& lp : cell.loops) {
                std::vector<CapSample> ls;
                for (const auto& r : lp) {
                    const u32 eid = std::min<u32>(r.edge, edgeCount - 1u);
                    const u32 pk  = (eid << 1u) | (r.reversed ? 1u : 0u);
                    const u32 sub = std::max<u32>(1u, edgeSubdivs[eid]);
                    const auto cp = orientedCubicCP(evalCage, r);
                    for (u32 k = 0; k < sub; ++k) {
                        const f32 t = static_cast<f32>(k) / static_cast<f32>(sub);
                        ls.push_back({bezEvalD(cp, static_cast<f64>(t)), pk, t});
                    }
                }
                if (ls.size() >= 3) loopSamples.push_back(std::move(ls));
            }
            if (loopSamples.empty()) continue;

            const auto& outer = loopSamples[0];
            const size_t m0 = outer.size();

            // Best-fit plane from outer loop Newell normal
            Vec3d nAcc{0, 0, 0};
            for (size_t k = 0; k < m0; ++k) {
                const Vec3d& a = outer[k].pt;
                const Vec3d& b = outer[(k + 1) % m0].pt;
                nAcc.x += (a.y - b.y) * (a.z + b.z);
                nAcc.y += (a.z - b.z) * (a.x + b.x);
                nAcc.z += (a.x - b.x) * (a.y + b.y);
            }
            if (length(nAcc) <= 1e-18) continue;
            const Vec3d capN = normalize(nAcc);
            const Vec3d axU  = normalize(std::abs(capN.x) < 0.8 ? cross(capN, {1, 0, 0}) : cross(capN, {0, 1, 0}));
            const Vec3d axV  = cross(capN, axU);
            const Vec3d orig = outer[0].pt;

            std::vector<std::vector<Vec2d>> loops2D;
            std::vector<CapSample> flatSamples;
            f64 minX = 1e30, maxX = -1e30, minY = 1e30, maxY = -1e30;
            for (const auto& ls : loopSamples) {
                std::vector<Vec2d> l2;
                l2.reserve(ls.size());
                for (const auto& s : ls) {
                    const Vec3d d = s.pt - orig;
                    const Vec2d p{dot(d, axU), dot(d, axV)};
                    minX = std::min(minX, p.x); maxX = std::max(maxX, p.x);
                    minY = std::min(minY, p.y); maxY = std::max(maxY, p.y);
                    l2.push_back(p);
                    flatSamples.push_back(s);
                }
                loops2D.push_back(std::move(l2));
            }

            std::vector<Vec2d> triVerts2D;
            std::vector<u32>   triIndices;
            std::vector<u8>    capEdges;
            std::vector<u32>   vertOrigIdx;
            if (!cad::triangulatePolygons2D(loops2D, triVerts2D, triIndices, &capEdges, &vertOrigIdx) ||
                triIndices.size() < 3u || vertOrigIdx.size() != triVerts2D.size()) {
                continue;
            }

            // Pick 3 reference points from the largest-area CCW cap triangle so GPU cross(p1-p0, p2-p0)
            // ALWAYS agrees with +capN and is never collinear or reflex-inverted!
            size_t bestTri = 0;
            f64    bestArea2 = -1.0;
            for (size_t t = 0; t + 2 < triIndices.size(); t += 3) {
                const Vec2d& a = triVerts2D[triIndices[t + 0]];
                const Vec2d& b = triVerts2D[triIndices[t + 1]];
                const Vec2d& c = triVerts2D[triIndices[t + 2]];
                const f64 area2 = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
                if (area2 > bestArea2) { bestArea2 = area2; bestTri = t; }
            }
            const CapSample& rs0 = flatSamples[vertOrigIdx[triIndices[bestTri + 0]]];
            const CapSample& rs1 = flatSamples[vertOrigIdx[triIndices[bestTri + 1]]];
            const CapSample& rs2 = flatSamples[vertOrigIdx[triIndices[bestTri + 2]]];

            const u32 ci = outPlan.cellCount++;
            outPlan.cellDefs.push_back(6u);
            outPlan.cellDefs.push_back(flip);
            outPlan.cellDefs.push_back(rs0.packedEdge);
            outPlan.cellDefs.push_back(rs1.packedEdge);
            outPlan.cellDefs.push_back(rs2.packedEdge);
            outPlan.cellDefs.push_back(static_cast<u32>(std::clamp(std::lround(rs0.param * 65535.0), 0l, 65535l)));
            outPlan.cellDefs.push_back(static_cast<u32>(std::clamp(std::lround(rs1.param * 65535.0), 0l, 65535l)));
            outPlan.cellDefs.push_back(static_cast<u32>(std::clamp(std::lround(rs2.param * 65535.0), 0l, 65535l)));

            const f64 span = std::max({maxX - minX, maxY - minY, 1e-6});
            std::vector<u32> capAliases(triVerts2D.size());
            for (size_t k = 0; k < triVerts2D.size(); ++k) {
                const CapSample& src = flatSamples[vertOrigIdx[k]];
                const Vec2f uv{
                    static_cast<f32>((triVerts2D[k].x - minX) / span),
                    static_cast<f32>((triVerts2D[k].y - minY) / span)
                };
                capAliases[k] = addAlias(ci, src.param, 0.0f, uv, 1u, true, src.packedEdge);
            }
            for (size_t t = 0; t + 2 < triIndices.size(); t += 3) {
                u8 tef = (t / 3 < capEdges.size()) ? capEdges[t / 3] : 0u;
                if (flip) {
                    // Swapping (v1 <-> v2): bit0(bc) stays bit0, bit1(ca) <-> bit2(ab)
                    tef = static_cast<u8>((tef & 1u) | ((tef & 2u) << 1u) | ((tef & 4u) >> 1u));
                }
                emitTri(capAliases[triIndices[t]], capAliases[triIndices[t + 1]], capAliases[triIndices[t + 2]], flip != 0, static_cast<i32>(tef));
            }
        }
    }

    outPlan.aliasCount = static_cast<u32>(outPlan.aliasUvs.size());
    outPlan.triCount   = static_cast<u32>(outPlan.indices.size() / 3u);
    if (outPlan.aliasCount == 0 || outPlan.triCount == 0) {
        if (outError) *outError = "RmfRibbonPlan generated empty geometry";
        return false;
    }
    return true;
}

} // namespace frame
