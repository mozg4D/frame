#include "geometry/spline_line_cut.hpp"
#include "geometry/cage_resolver.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace frame::spline_line_cut {

namespace {

struct Proj4 {
    f64 x = 0.0;
    f64 y = 0.0;
    f64 w = 1.0;
    f64 depth = 0.0;
};

Proj4 projectPoint(const Projection& c, const Vec3d& p) {
    const auto& m = c.frame;
    const f64 x = p.x, y = p.y, z = p.z;
    const f64 depth = 3.2 - (m[2] * x + m[6] * y + m[10] * z + m[14]);
    const f64 w = c.ortho ? 1.0 : depth;
    const f64 hx = c.cx * w + (m[0] * x + m[4] * y + m[8] * z + m[12]) * c.pixels;
    const f64 hy = c.cy * w - (m[1] * x + m[5] * y + m[9] * z + m[13]) * c.pixels;
    return {hx, hy, w, depth};
}

Vec3d evalCubic(const std::array<Vec3d, 4>& cp, f64 t) {
    const f64 s = 1.0 - t;
    const f64 s2 = s * s;
    const f64 t2 = t * t;
    return cp[0] * (s * s2) + cp[1] * (3.0 * s2 * t) + cp[2] * (3.0 * s * t2) + cp[3] * (t2 * t);
}

std::string formatPrecision13(f64 v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.13g", v);
    return std::string(buf);
}

std::string undirectedEdgeKey(const std::string& a, const std::string& b) {
    return a < b ? (a + ":" + b) : (b + ":" + a);
}

struct SplitOut {
    std::string vertexId;
    std::string leftId;
    std::string rightId;
    u32         leftIdx = kInvalidU32;
    u32         rightIdx = kInvalidU32;
};

// Exact port of index.html FrameSplineKernel `Q` (`splitSplineSegment`).
bool splitSplineSegmentExact(SplineCageData& data,
                             u32 segIdx,
                             f64 tIn,
                             bool hasMotionFrames,
                             SplitOut& out) {
    if (segIdx >= data.segments.size()) return false;
    const SplineSegment orig = data.segments[segIdx];
    u32 seqIdx = kInvalidU32;
    if (!orig.sequence.empty()) {
        for (u32 i = 0; i < data.sequences.size(); ++i) {
            if (data.sequences[i].id == orig.sequence) {
                seqIdx = i;
                break;
            }
        }
    }
    if (seqIdx == kInvalidU32) {
        for (u32 i = 0; i < data.sequences.size(); ++i) {
            const auto& ss = data.sequences[i].segments;
            if (std::find(ss.begin(), ss.end(), segIdx) != ss.end()) {
                seqIdx = i;
                break;
            }
        }
    }
    if (seqIdx == kInvalidU32) return false;
    if (orig.a >= data.vertices.size() || orig.b >= data.vertices.size()) return false;

    const f64 t = std::clamp(tIn == 0.0 ? 0.0 : (std::isfinite(tIn) && tIn != 0.0 ? tIn : 0.5), 1e-6, 0.999999);
    const Vec3d p0 = data.vertices[orig.a].pos;
    const Vec3d p1 = p0 + orig.ha;
    const Vec3d p3 = data.vertices[orig.b].pos;
    const Vec3d p2 = p3 + orig.hb;
    const bool straight = !hasMotionFrames && length(orig.ha) < 1e-9 && length(orig.hb) < 1e-9;

    auto lerp3 = [](const Vec3d& u, const Vec3d& v, f64 s) -> Vec3d {
        return u + (v - u) * s;
    };
    const Vec3d q0 = lerp3(p0, p1, t);
    const Vec3d q1 = lerp3(p1, p2, t);
    const Vec3d q2 = lerp3(p2, p3, t);
    const Vec3d r0 = lerp3(q0, q1, t);
    const Vec3d r1 = lerp3(q1, q2, t);
    const Vec3d mid = lerp3(r0, r1, t);

    const std::string newVertId = nextBase36Id(data.nextId, 'v');
    const u32 newVertIdx = static_cast<u32>(data.vertices.size());
    data.vertices.push_back({newVertId, mid});

    const std::string rightId = nextBase36Id(data.nextId, 's');
    const u32 rightIdx = static_cast<u32>(data.segments.size());

    SplineSegment leftSeg = orig;
    leftSeg.a = orig.a;
    leftSeg.b = newVertIdx;
    leftSeg.ha = straight ? Vec3d{0.0, 0.0, 0.0} : (q0 - p0);
    leftSeg.hb = straight ? Vec3d{0.0, 0.0, 0.0} : (r0 - mid);

    SplineSegment rightSeg = orig;
    rightSeg.id = rightId;
    rightSeg.a = newVertIdx;
    rightSeg.b = orig.b;
    rightSeg.ha = straight ? Vec3d{0.0, 0.0, 0.0} : (r1 - mid);
    rightSeg.hb = straight ? Vec3d{0.0, 0.0, 0.0} : (q2 - p3);

    data.segments[segIdx] = std::move(leftSeg);
    data.segments.push_back(std::move(rightSeg));

    auto& seqSegs = data.sequences[seqIdx].segments;
    auto it = std::find(seqSegs.begin(), seqSegs.end(), segIdx);
    if (it != seqSegs.end()) {
        seqSegs.insert(it + 1, rightIdx);
    } else {
        seqSegs.push_back(rightIdx);
    }

    for (auto& cell : data.sourceCells) {
        for (auto& loop : cell.loops) {
            std::vector<SplineCellEdgeRef> nextLoop;
            nextLoop.reserve(loop.size() + 2);
            for (const auto& ref : loop) {
                if (ref.edge == segIdx) {
                    if (ref.reversed) {
                        nextLoop.push_back({rightIdx, true});
                        nextLoop.push_back(ref);
                    } else {
                        nextLoop.push_back(ref);
                        nextLoop.push_back({rightIdx, false});
                    }
                } else {
                    nextLoop.push_back(ref);
                }
            }
            loop = std::move(nextLoop);
        }
    }

    out.vertexId = newVertId;
    out.leftId = orig.id;
    out.rightId = rightId;
    out.leftIdx = segIdx;
    out.rightIdx = rightIdx;
    return true;
}

} // namespace

std::string nextBase36Id(u32& nextCounter, char prefix) {
    static constexpr char kDigits[] = "0123456789abcdefghijklmnopqrstuvwxyz";
    u32 n = nextCounter++;
    char buf[16];
    int len = 0;
    if (n == 0u) {
        buf[len++] = '0';
    } else {
        while (n > 0u) {
            buf[len++] = kDigits[n % 36u];
            n /= 36u;
        }
    }
    std::string out;
    out.reserve(static_cast<size_t>(len) + 1u);
    out.push_back(prefix);
    for (int i = len - 1; i >= 0; --i) out.push_back(buf[i]);
    return out;
}

std::vector<f64> cubicBernsteinRoots(const std::array<f64, 4>& vIn) {
    const f64 scale = std::max({std::abs(vIn[0]), std::abs(vIn[1]), std::abs(vIn[2]), std::abs(vIn[3])});
    if (!(scale > 0.0) || !std::isfinite(scale)) return {};
    const std::array<f64, 4> v = {vIn[0] / scale, vIn[1] / scale, vIn[2] / scale, vIn[3] / scale};
    const f64 a = -v[0] + 3.0 * v[1] - 3.0 * v[2] + v[3];
    const f64 b = 3.0 * v[0] - 6.0 * v[1] + 3.0 * v[2];
    const f64 c = 3.0 * (v[1] - v[0]);
    constexpr f64 kEps = 128.0 * std::numeric_limits<f64>::epsilon();
    auto at = [&](f64 t) -> f64 {
        const f64 s = 1.0 - t;
        return s * s * s * v[0] + 3.0 * s * s * t * v[1] + 3.0 * s * t * t * v[2] + t * t * t * v[3];
    };

    std::vector<f64> cuts = {0.0, 1.0};
    const f64 A = 3.0 * a;
    const f64 B = 2.0 * b;
    const f64 C = c;
    if (std::abs(A) < kEps) {
        if (std::abs(B) > kEps) cuts.push_back(-C / B);
    } else {
        const f64 d = B * B - 4.0 * A * C;
        if (d >= 0.0) {
            const f64 q = -0.5 * (B + (B < 0.0 ? -1.0 : 1.0) * std::sqrt(d));
            if (q != 0.0) {
                cuts.push_back(q / A);
                cuts.push_back(C / q);
            } else {
                cuts.push_back(-B / (2.0 * A));
            }
        }
    }

    std::vector<f64> sorted;
    sorted.reserve(cuts.size());
    for (f64 t : cuts) {
        if (t >= 0.0 && t <= 1.0) sorted.push_back(t);
    }
    std::sort(sorted.begin(), sorted.end());

    std::vector<f64> out;
    for (f64 t : sorted) {
        if (std::abs(at(t)) <= kEps) out.push_back(t);
    }
    for (size_t i = 1; i < sorted.size(); ++i) {
        f64 lo = sorted[i - 1];
        f64 hi = sorted[i];
        f64 f = at(lo);
        if (f * at(hi) >= 0.0) continue;
        for (int j = 0; j < 60; ++j) {
            const f64 mid = (lo + hi) * 0.5;
            if (mid == lo || mid == hi) break;
            const f64 g = at(mid);
            if (f * g <= 0.0) {
                hi = mid;
            } else {
                lo = mid;
                f = g;
            }
        }
        out.push_back((lo + hi) * 0.5);
    }
    std::sort(out.begin(), out.end());
    std::vector<f64> filtered;
    filtered.reserve(out.size());
    for (size_t i = 0; i < out.size(); ++i) {
        if (i == 0 || (out[i] - out[i - 1]) > 1e-7) filtered.push_back(out[i]);
    }
    return filtered;
}

bool execute(const SplineCageData& input,
             const Options& options,
             Result& outResult,
             std::string* outError) {
    outResult = Result{};
    if (!isValidSplineCageGeometry(input)) {
        if (outError) *outError = "Invalid spline cage geometry";
        return false;
    }
    for (const auto& lp : options.line) {
        if (!std::isfinite(lp.x) || !std::isfinite(lp.y)) {
            if (outError) *outError = "Non-finite line cut coordinate";
            return false;
        }
    }
    Plan plan;

    if (options.hasPlan) {
        plan = options.plan;
    } else {
        const Projection& c = options.projection;
        const auto& line = options.line;

        std::unordered_set<std::string> allowed;
        if (options.hasSegmentsFilter) {
            for (const auto& s : options.segments) allowed.insert(s);
        }

        struct CurveCache {
            u32 segIdx = 0;
            std::array<Vec3d, 4> cp{};
            std::array<Proj4, 4> h{};
        };
        std::vector<CurveCache> curves(input.segments.size());
        std::unordered_map<std::string, u32> segIdToIdx;
        segIdToIdx.reserve(input.segments.size() * 2u + 1u);
        for (u32 i = 0; i < input.segments.size(); ++i) {
            const auto& s = input.segments[i];
            segIdToIdx.emplace(s.id, i);
            const Vec3d p0 = input.vertices[s.a].pos;
            const Vec3d p3 = input.vertices[s.b].pos;
            curves[i].segIdx = i;
            curves[i].cp = {p0, p0 + s.ha, p3 + s.hb, p3};
            for (int k = 0; k < 4; ++k) curves[i].h[k] = projectPoint(c, curves[i].cp[k]);
        }

        struct EventHit {
            u32         segIdx = 0;
            std::string segmentId;
            f64         t = 0.0;
            std::string vertexId;
            u32         index = 0;
            u32         piece = 0;
            f64         u = 0.0;
            bool        isEvent = false;
        };
        std::vector<EventHit> allHits;
        std::unordered_map<std::string, u32> hitKeys;

        auto addPoint = [&](const Vec3d& p) -> u32 {
            const u32 idx = static_cast<u32>(plan.points.size());
            plan.points.push_back(p);
            return idx;
        };

        for (size_t piece = 0; piece + 1 < line.size(); ++piece) {
            const Vec2d a = line[piece];
            const Vec2d b = line[piece + 1];
            const f64 dx = b.x - a.x;
            const f64 dy = b.y - a.y;
            const f64 len2 = dx * dx + dy * dy;
            if (len2 < 1e-12) continue;

            for (u32 si = 0; si < input.segments.size(); ++si) {
                const auto& seg = input.segments[si];
                if (options.hasSegmentsFilter && !allowed.contains(seg.id)) continue;
                const auto& cc = curves[si];
                const std::array<f64, 4> vals = {
                    (cc.h[0].x - a.x * cc.h[0].w) * dy - (cc.h[0].y - a.y * cc.h[0].w) * dx,
                    (cc.h[1].x - a.x * cc.h[1].w) * dy - (cc.h[1].y - a.y * cc.h[1].w) * dx,
                    (cc.h[2].x - a.x * cc.h[2].w) * dy - (cc.h[2].y - a.y * cc.h[2].w) * dx,
                    (cc.h[3].x - a.x * cc.h[3].w) * dy - (cc.h[3].y - a.y * cc.h[3].w) * dx
                };
                for (f64 t : cubicBernsteinRoots(vals)) {
                    if (t <= 1e-6) t = 0.0;
                    else if (t >= 1.0 - 1e-6) t = 1.0;
                    const Vec3d pt = evalCubic(cc.cp, t);
                    const Proj4 q = projectPoint(c, pt);
                    if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.w) ||
                        !std::isfinite(q.depth) || std::abs(q.w) <= 1e-12) continue;
                    if (q.depth < c.near || q.depth > c.far) continue;
                    const f64 xy0 = q.x / q.w;
                    const f64 xy1 = q.y / q.w;
                    const f64 u = ((xy0 - a.x) * dx + (xy1 - a.y) * dy) / len2;
                    if (u < -1e-7 || u > 1.0 + 1e-7) continue;
                    const std::string vId = (t == 0.0) ? input.vertices[seg.a].id
                                          : (t == 1.0) ? input.vertices[seg.b].id
                                                       : std::string{};
                    const std::string key = !vId.empty() ? ("v:" + vId) : (seg.id + ":" + formatPrecision13(t));
                    u32 index = 0;
                    auto it = hitKeys.find(key);
                    if (it == hitKeys.end()) {
                        index = addPoint(pt);
                        hitKeys.emplace(key, index);
                        allHits.push_back({si, seg.id, t, vId, index, 0u, 0.0, false});
                    } else {
                        index = it->second;
                    }
                    allHits.push_back({si, seg.id, t, vId, index, static_cast<u32>(piece), std::clamp(u, 0.0, 1.0), true});
                }
            }
        }

        // Resolve cells unless caller explicitly passed an empty cells filter.
        std::vector<cage_resolver::ResolvedCell> fills;
        if (!(options.hasCellsFilter && options.cells.empty())) {
            cage_resolver::ResolveResult resolved{};
            cage_resolver::ResolveOptions rOpts{};
            if (cage_resolver::resolveCage(input, rOpts, resolved, nullptr)) {
                if (options.hasCellsFilter) {
                    std::unordered_set<u32> keepCells(options.cells.begin(), options.cells.end());
                    for (u32 i = 0; i < resolved.fills.size(); ++i) {
                        if (keepCells.contains(i)) fills.push_back(std::move(resolved.fills[i]));
                    }
                } else {
                    fills = std::move(resolved.fills);
                }
            }
        }

        std::unordered_set<u32> holeEdgeSet;
        std::vector<std::string> holeEdges;
        for (const auto& fill : fills) {
            for (size_t li = 1; li < fill.loops.size(); ++li) {
                for (const auto& r : fill.loops[li]) {
                    if (r.edge < input.segments.size() && holeEdgeSet.insert(r.edge).second) {
                        holeEdges.push_back(input.segments[r.edge].id);
                    }
                }
            }
        }

        for (const auto& fill : fills) {
            std::unordered_set<u32> fillEdges;
            std::vector<u32> fillEdgeOrder;
            for (const auto& loop : fill.loops) {
                for (const auto& r : loop) {
                    if (fillEdges.insert(r.edge).second) fillEdgeOrder.push_back(r.edge);
                }
            }

            auto inside = [&](const Vec2d& p) -> bool {
                u32 crossings = 0;
                for (const auto& loop : fill.loops) {
                    for (const auto& r : loop) {
                        if (r.edge >= curves.size()) continue;
                        const auto& cc = curves[r.edge];
                        const std::array<f64, 4> level = {
                            cc.h[0].y - p.y * cc.h[0].w,
                            cc.h[1].y - p.y * cc.h[1].w,
                            cc.h[2].y - p.y * cc.h[2].w,
                            cc.h[3].y - p.y * cc.h[3].w
                        };
                        const auto ts = cubicBernsteinRoots(level);
                        auto above = [&](f64 t) -> bool {
                            const f64 u = 1.0 - t;
                            return (u * u * u * level[0] + 3.0 * u * u * t * level[1] +
                                    3.0 * u * t * t * level[2] + t * t * t * level[3]) > 0.0;
                        };
                        for (size_t i = 0; i < ts.size(); ++i) {
                            const f64 t = ts[i];
                            const Proj4 q = projectPoint(c, evalCubic(cc.cp, t));
                            if (q.depth < c.near || q.depth > c.far || (q.x / q.w) <= p.x) continue;
                            const f64 prevT = (i > 0) ? ts[i - 1] : 0.0;
                            const f64 nextT = (i + 1 < ts.size()) ? ts[i + 1] : 1.0;
                            const bool before = (t > 1e-12) && above((prevT + t) * 0.5);
                            const bool after  = (t < 1.0 - 1e-12) && above((t + nextT) * 0.5);
                            if (before != after) ++crossings;
                        }
                    }
                }
                return (crossings & 1u) != 0u;
            };

            bool surfaceBuilt = false;
            CanonicalMesh cellMesh{};
            auto onSurface = [&](const Vec2d& p, Vec3d& outPt) -> bool {
                if (!surfaceBuilt) {
                    surfaceBuilt = true;
                    // Build a minimal single-cell cage and tessellate via shared evaluateSplinePatch.
                    SplineCageData sub{};
                    sub.version = 4;
                    sub.approxAngle = input.approxAngle > 0.0 ? input.approxAngle : 10.0;
                    std::unordered_map<u32, u32> vMap;
                    std::unordered_map<u32, u32> sMap;
                    for (u32 ei : fillEdgeOrder) {
                        if (ei >= input.segments.size()) continue;
                        const auto& seg = input.segments[ei];
                        auto addV = [&](u32 vi) -> u32 {
                            auto it = vMap.find(vi);
                            if (it != vMap.end()) return it->second;
                            const u32 ni = static_cast<u32>(sub.vertices.size());
                            sub.vertices.push_back(input.vertices[vi]);
                            vMap.emplace(vi, ni);
                            return ni;
                        };
                        const u32 na = addV(seg.a);
                        const u32 nb = addV(seg.b);
                        SplineSegment ns = seg;
                        ns.a = na;
                        ns.b = nb;
                        const u32 nsi = static_cast<u32>(sub.segments.size());
                        sub.segments.push_back(std::move(ns));
                        sMap.emplace(ei, nsi);
                    }
                    SplineCell sc{};
                    sc.hasPlanar = true;
                    sc.planar = fill.planar;
                    for (const auto& loop : fill.loops) {
                        std::vector<SplineCellEdgeRef> nl;
                        nl.reserve(loop.size());
                        for (const auto& r : loop) {
                            auto it = sMap.find(r.edge);
                            if (it != sMap.end()) nl.push_back({it->second, r.reversed});
                        }
                        if (!nl.empty()) sc.loops.push_back(std::move(nl));
                    }
                    sub.sourceCells.push_back(std::move(sc));
                    SplinePatchOptions pOpts{};
                    pOpts.mode = SplinePatchMode::Cad;
                    pOpts.subdiv = 16u;
                    pOpts.autoLod = false;
                    pOpts.coordScale = 1.0;
                    evaluateSplinePatch(sub, pOpts, cellMesh, nullptr);
                }

                bool found = false;
                f64 bestDepth = std::numeric_limits<f64>::infinity();
                Vec3d bestPt{};
                auto orient2 = [](const Vec2d& a, const Vec2d& b, const Vec2d& cc) -> f64 {
                    return (b.x - a.x) * (cc.y - a.y) - (b.y - a.y) * (cc.x - a.x);
                };
                for (size_t i = 0; i + 2 < cellMesh.indices.size(); i += 3) {
                    Vec3d loc[3];
                    Proj4 q[3];
                    Vec2d xy[3];
                    for (int k = 0; k < 3; ++k) {
                        const Vec3f pf = cellMesh.positions[cellMesh.indices[i + k]];
                        loc[k] = {pf.x, pf.y, pf.z};
                        q[k] = projectPoint(c, loc[k]);
                        xy[k] = {q[k].x / q[k].w, q[k].y / q[k].w};
                    }
                    const f64 det = orient2(xy[0], xy[1], xy[2]);
                    if (det == 0.0) continue;
                    const f64 b0 = orient2(xy[1], xy[2], p) / det;
                    const f64 b1 = orient2(xy[2], xy[0], p) / det;
                    const f64 b2 = orient2(xy[0], xy[1], p) / det;
                    if (b0 < -1e-9 || b1 < -1e-9 || b2 < -1e-9) continue;
                    const f64 w0 = b0 / q[0].w;
                    const f64 w1 = b1 / q[1].w;
                    const f64 w2 = b2 / q[2].w;
                    const f64 wSum = w0 + w1 + w2;
                    if (wSum == 0.0) continue;
                    const Vec3d pt = (loc[0] * w0 + loc[1] * w1 + loc[2] * w2) * (1.0 / wSum);
                    const f64 z = projectPoint(c, pt).depth;
                    if (z >= c.near && z <= c.far && z < bestDepth) {
                        bestDepth = z;
                        bestPt = pt;
                        found = true;
                    }
                }
                if (found) outPt = bestPt;
                return found;
            };

            struct PlaneCache {
                bool initialized = false;
                bool valid = false;
                Vec3d normal{};
                Proj4 base{};
                std::array<Proj4, 3> axes{};
                f64 d = 0.0;
            } planeCache;

            auto unproject = [&](const Vec2d& p, Vec3d& outPt) -> bool {
                if (!fill.planar) return onSurface(p, outPt);
                if (!planeCache.initialized) {
                    planeCache.initialized = true;
                    std::vector<Vec3d> verts;
                    verts.reserve(fillEdgeOrder.size() * 4u);
                    for (u32 ei : fillEdgeOrder) {
                        if (ei >= curves.size()) continue;
                        for (int k = 0; k < 4; ++k) verts.push_back(curves[ei].cp[k]);
                    }
                    if (verts.size() >= 3u) {
                        const Vec3d origin = verts[0];
                        bool foundN = false;
                        Vec3d normal{};
                        for (size_t i = 1; i < verts.size() && !foundN; ++i) {
                            for (size_t j = i + 1; j < verts.size(); ++j) {
                                const Vec3d n = cross(verts[i] - origin, verts[j] - origin);
                                const f64 sz = length(n);
                                if (sz > 1e-12) {
                                    normal = n * (1.0 / sz);
                                    foundN = true;
                                    break;
                                }
                            }
                        }
                        if (foundN) {
                            planeCache.valid = true;
                            planeCache.normal = normal;
                            planeCache.base = projectPoint(c, {0.0, 0.0, 0.0});
                            planeCache.axes[0] = projectPoint(c, {1.0, 0.0, 0.0});
                            planeCache.axes[1] = projectPoint(c, {0.0, 1.0, 0.0});
                            planeCache.axes[2] = projectPoint(c, {0.0, 0.0, 1.0});
                            planeCache.d = dot(normal, origin);
                        }
                    }
                }
                if (!planeCache.valid) return false;
                auto makeRow = [&](int axis) -> Vec3d {
                    const f64 pAxis = (axis == 0) ? p.x : p.y;
                    const f64 bAxis = (axis == 0) ? planeCache.base.x : planeCache.base.y;
                    const f64 bw = planeCache.base.w;
                    auto comp = [&](const Proj4& q) -> f64 {
                        const f64 qAxis = (axis == 0) ? q.x : q.y;
                        return (qAxis - bAxis) - pAxis * (q.w - bw);
                    };
                    return {comp(planeCache.axes[0]), comp(planeCache.axes[1]), comp(planeCache.axes[2])};
                };
                const Vec3d a = makeRow(0);
                const Vec3d b = makeRow(1);
                const Vec3d bc = cross(b, planeCache.normal);
                const Vec3d ca = cross(planeCache.normal, a);
                const Vec3d ab = cross(a, b);
                const f64 det = dot(a, bc);
                if (std::abs(det) < 1e-15) return false;
                const f64 r0 = p.x * planeCache.base.w - planeCache.base.x;
                const f64 r1 = p.y * planeCache.base.w - planeCache.base.y;
                outPt = (bc * r0 + ca * r1 + ab * planeCache.d) * (1.0 / det);
                return true;
            };

            std::unordered_map<size_t, u32> endpoints;
            constexpr f64 kEps = 128.0 * std::numeric_limits<f64>::epsilon();
            for (size_t piece = 0; piece + 1 < line.size(); ++piece) {
                const Vec2d a = line[piece];
                const Vec2d b = line[piece + 1];
                struct PieceEv { f64 u; u32 index; };
                std::vector<PieceEv> events;
                for (const auto& h : allHits) {
                    if (h.isEvent && h.piece == piece && fillEdges.contains(h.segIdx)) {
                        events.push_back({h.u, h.index});
                    }
                }
                const std::array<std::tuple<f64, size_t, Vec2d>, 2> ends = {{
                    {0.0, piece, a},
                    {1.0, piece + 1, b}
                }};
                for (const auto& [uEnd, key, pEnd] : ends) {
                    bool nearEvent = false;
                    for (const auto& ev : events) {
                        if (std::abs(ev.u - uEnd) < 1e-7) { nearEvent = true; break; }
                    }
                    if (nearEvent || !inside(pEnd)) continue;
                    u32 index = kInvalidU32;
                    auto itEp = endpoints.find(key);
                    if (itEp != endpoints.end()) {
                        index = itEp->second;
                    } else {
                        Vec3d pt{};
                        if (!unproject(pEnd, pt)) continue;
                        bool matchedExisting = false;
                        for (const auto& h : allHits) {
                            if (!h.isEvent || h.piece != piece || std::abs(h.u - uEnd) >= 1e-7) continue;
                            const Vec3d& hp = plan.points[h.index];
                            const f64 tx = kEps * std::max({1.0, std::abs(pt.x), std::abs(hp.x)});
                            const f64 ty = kEps * std::max({1.0, std::abs(pt.y), std::abs(hp.y)});
                            const f64 tz = kEps * std::max({1.0, std::abs(pt.z), std::abs(hp.z)});
                            if (std::abs(pt.x - hp.x) <= tx && std::abs(pt.y - hp.y) <= ty && std::abs(pt.z - hp.z) <= tz) {
                                index = h.index;
                                matchedExisting = true;
                                break;
                            }
                        }
                        if (!matchedExisting) index = addPoint(pt);
                        endpoints.emplace(key, index);
                    }
                    events.push_back({uEnd, index});
                }
                std::sort(events.begin(), events.end(), [](const PieceEv& x, const PieceEv& y) { return x.u < y.u; });
                for (size_t i = 1; i < events.size(); ++i) {
                    const auto& A = events[i - 1];
                    const auto& B = events[i];
                    if (B.u - A.u < 1e-7 || A.index == B.index) continue;
                    const f64 tMid = (A.u + B.u) * 0.5;
                    const Vec2d xy = {a.x + (b.x - a.x) * tMid, a.y + (b.y - a.y) * tMid};
                    if (inside(xy)) {
                        Vec3d midpoint{};
                        if (!unproject(xy, midpoint)) {
                            midpoint = (plan.points[A.index] + plan.points[B.index]) * 0.5;
                        }
                        plan.bridges.push_back({A.index, B.index, addPoint(midpoint)});
                    }
                }
            }
        }

        for (const auto& h : allHits) {
            if (!h.isEvent) {
                plan.hits.push_back({h.segmentId, h.t, h.vertexId, h.index});
            }
        }
        plan.holeEdges = std::move(holeEdges);

        if (options.planOnly) {
            outResult.planOnly = true;
            outResult.plan = std::move(plan);
            return true;
        }
    }

    // Apply plan onto a copy of `input`.
    SplineCageData result = input;
    result.nextId = syncSplineNextId(result);
    std::unordered_map<std::string, u32> segIdToIdx;
    segIdToIdx.reserve(result.segments.size() * 2u + 16u);
    for (u32 i = 0; i < result.segments.size(); ++i) segIdToIdx.emplace(result.segments[i].id, i);

    std::unordered_map<std::string, u32> vertIdToIdx;
    vertIdToIdx.reserve(result.vertices.size() * 2u + 16u);
    for (u32 i = 0; i < result.vertices.size(); ++i) vertIdToIdx.emplace(result.vertices[i].id, i);

    auto isVisible = [&](u32 ptIdx) -> bool {
        if (!options.hasVisible) return true;
        return ptIdx < options.visible.size() && options.visible[ptIdx] != 0u;
    };

    const size_t planPtCount = plan.points.size();
    for (const auto& hit : plan.hits) {
        if (hit.index >= planPtCount) {
            if (outError) *outError = "Line cut plan hit index out of bounds";
            return false;
        }
    }
    for (const auto& bridge : plan.bridges) {
        if (bridge.a >= planPtCount || bridge.b >= planPtCount || bridge.probe >= planPtCount) {
            if (outError) *outError = "Line cut plan bridge index out of bounds";
            return false;
        }
    }

    for (const auto& heId : plan.holeEdges) {
        auto it = segIdToIdx.find(heId);
        if (it != segIdToIdx.end()) {
            result.segments[it->second].hasBoundary = true;
            result.segments[it->second].boundary = true;
        }
    }

    // Preserve first-appearance edge order matching JS Map iteration order.
    std::vector<std::string> edgeOrder;
    std::unordered_map<std::string, std::vector<Hit>> byEdge;
    for (const auto& hit : plan.hits) {
        if (!isVisible(hit.index)) continue;
        auto it = byEdge.find(hit.segmentId);
        if (it == byEdge.end()) {
            edgeOrder.push_back(hit.segmentId);
            byEdge.emplace(hit.segmentId, std::vector<Hit>{hit});
        } else {
            it->second.push_back(hit);
        }
    }

    std::unordered_map<u32, std::string> ptIdxToVertId;
    for (const auto& origId : edgeOrder) {
        auto& list = byEdge[origId];
        std::sort(list.begin(), list.end(), [](const Hit& a, const Hit& b) { return a.t < b.t; });
        std::string curEdgeId = origId;
        f64 previous = 0.0;
        for (const auto& hit : list) {
            if (ptIdxToVertId.contains(hit.index)) continue;
            if (!hit.vertexId.empty()) {
                ptIdxToVertId.emplace(hit.index, hit.vertexId);
                continue;
            }
            auto itSeg = segIdToIdx.find(curEdgeId);
            if (itSeg == segIdToIdx.end()) continue;
            const u32 curSegIdx = itSeg->second;
            f64 t = (hit.t - previous) / (1.0 - previous);
            const auto& e = result.segments[curSegIdx];
            if (previous != 0.0 && !options.hasMotionFrames && length(e.ha) < 1e-9 && length(e.hb) < 1e-9) {
                const Vec3d aPos = result.vertices[e.a].pos;
                const Vec3d v = result.vertices[e.b].pos - aPos;
                const f64 len2 = dot(v, v);
                if (len2 > 0.0) {
                    const f64 u = dot(v, plan.points[hit.index] - aPos) / len2;
                    f64 lo = 0.0, hi = 1.0;
                    for (int it = 0; it < 60; ++it) {
                        const f64 mid = (lo + hi) * 0.5;
                        if (mid * mid * (3.0 - 2.0 * mid) < u) lo = mid;
                        else hi = mid;
                    }
                    t = (lo + hi) * 0.5;
                }
            }
            SplitOut sp{};
            if (!splitSplineSegmentExact(result, curSegIdx, t, options.hasMotionFrames, sp)) {
                if (outError) *outError = "spline segment not found";
                return false;
            }
            vertIdToIdx.emplace(sp.vertexId, static_cast<u32>(result.vertices.size() - 1u));
            segIdToIdx.emplace(sp.rightId, sp.rightIdx);
            ptIdxToVertId.emplace(hit.index, sp.vertexId);
            outResult.vertices.push_back(sp.vertexId);
            curEdgeId = sp.rightId;
            previous = hit.t;
        }
    }

    auto ensureVertex = [&](u32 ptIdx) -> std::string {
        auto it = ptIdxToVertId.find(ptIdx);
        if (it != ptIdxToVertId.end()) return it->second;
        const std::string id = nextBase36Id(result.nextId, 'v');
        const u32 vIdx = static_cast<u32>(result.vertices.size());
        result.vertices.push_back({id, plan.points[ptIdx]});
        vertIdToIdx.emplace(id, vIdx);
        ptIdxToVertId.emplace(ptIdx, id);
        outResult.vertices.push_back(id);
        return id;
    };

    std::unordered_set<std::string> existing;
    existing.reserve(result.segments.size() * 2u + 16u);
    for (const auto& e : result.segments) {
        existing.insert(undirectedEdgeKey(result.vertices[e.a].id, result.vertices[e.b].id));
    }

    for (const auto& bridge : plan.bridges) {
        if (!isVisible(bridge.a) || !isVisible(bridge.b) || !isVisible(bridge.probe)) continue;
        const std::string aId = ensureVertex(bridge.a);
        const std::string bId = ensureVertex(bridge.b);
        const std::string key = undirectedEdgeKey(aId, bId);
        if (aId == bId || existing.contains(key)) continue;
        existing.insert(key);

        const u32 aIdx = vertIdToIdx[aId];
        const u32 bIdx = vertIdToIdx[bId];
        const std::string qId = nextBase36Id(result.nextId, 'q');
        const std::string sId = nextBase36Id(result.nextId, 's');
        const u32 sIdx = static_cast<u32>(result.segments.size());

        SplineSegment seg{};
        seg.id = sId;
        seg.a = aIdx;
        seg.b = bIdx;
        seg.sequence = qId;
        result.segments.push_back(std::move(seg));
        segIdToIdx.emplace(sId, sIdx);

        SplineSequence seq{};
        seq.id = qId;
        seq.closed = false;
        seq.first = aIdx;
        seq.segments = {sIdx};
        result.sequences.push_back(std::move(seq));

        outResult.segments.push_back(sId);
    }

    outResult.changed = !outResult.vertices.empty() || !outResult.segments.empty();
    outResult.data = outResult.changed ? std::move(result) : input;
    outResult.plan = std::move(plan);
    return true;
}

u32 executeWorldCut(SplineCageData& cage,
                    Vec3d cutA,
                    Vec3d cutB,
                    Vec3d viewDir,
                    std::span<const u32> allowedSegments,
                    bool allowCellBridges) {
    auto fin3 = [](const Vec3d& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
    if (!fin3(cutA) || !fin3(cutB) || !fin3(viewDir)) return 0u;
    const Vec3d cutDir = cutB - cutA;
    const f64 cutLen = length(cutDir);
    const f64 viewLen = length(viewDir);
    if (!std::isfinite(cutLen) || cutLen < 1e-6 || !std::isfinite(viewLen) || viewLen < 1e-6) return 0u;
    const Vec3d zAxis = normalize(viewDir);
    const Vec3d xAxisRaw = cutDir - zAxis * dot(cutDir, zAxis);
    const f64 xLen = length(xAxisRaw);
    if (xLen < 1e-6) return 0u;
    const Vec3d xAxis = xAxisRaw * (1.0 / xLen);
    const Vec3d yAxis = normalize(cross(zAxis, xAxis));

    // Build an orthographic projection frame whose view plane is (xAxis, yAxis) looking along -zAxis.
    const Vec3d origin = (cutA + cutB) * 0.5;
    Projection proj{};
    proj.ortho = true;
    proj.pixels = 1.0;
    proj.cx = 0.0;
    proj.cy = 0.0;
    proj.near = -1e9;
    proj.far = 1e9;
    // Column-major 4x4 matrix mapping world point P to (dot(P-O, xAxis), -dot(P-O, yAxis), dot(P-O, zAxis)).
    // Remember projectPoint uses: hx = (m[0]*x + m[4]*y + m[8]*z + m[12]), hy = -(m[1]*x + m[5]*y + m[9]*z + m[13]).
    proj.frame = {
        xAxis.x, yAxis.x, zAxis.x, 0.0,
        xAxis.y, yAxis.y, zAxis.y, 0.0,
        xAxis.z, yAxis.z, zAxis.z, 0.0,
        -dot(origin, xAxis), -dot(origin, yAxis), -dot(origin, zAxis), 1.0
    };

    const Proj4 pA = projectPoint(proj, cutA);
    const Proj4 pB = projectPoint(proj, cutB);

    Options opts{};
    opts.projection = proj;
    opts.line = {{pA.x, pA.y}, {pB.x, pB.y}};
    if (!allowedSegments.empty()) {
        opts.hasSegmentsFilter = true;
        for (u32 si : allowedSegments) {
            if (si < cage.segments.size()) opts.segments.push_back(cage.segments[si].id);
        }
    }
    if (!allowCellBridges || !allowedSegments.empty()) {
        opts.hasCellsFilter = true;
        opts.cells.clear();
    }

    // Ensure unique base-36 IDs and consistent segment.sequence for native cages.
    cage.nextId = syncSplineNextId(cage);
    for (const auto& seq : cage.sequences) {
        for (u32 si : seq.segments) {
            if (si < cage.segments.size() && cage.segments[si].sequence.empty()) {
                cage.segments[si].sequence = seq.id;
            }
        }
    }
    // Ensure every segment belongs to some sequence so splitSplineSegmentExact can splice it.
    std::vector<u8> inSeq(cage.segments.size(), 0u);
    for (const auto& seq : cage.sequences) {
        for (u32 si : seq.segments) if (si < inSeq.size()) inSeq[si] = 1u;
    }
    for (u32 si = 0; si < cage.segments.size(); ++si) {
        if (!inSeq[si]) {
            SplineSequence ns{};
            ns.id = nextBase36Id(cage.nextId, 'q');
            ns.closed = false;
            ns.first = cage.segments[si].a;
            ns.segments = {si};
            cage.segments[si].sequence = ns.id;
            cage.sequences.push_back(std::move(ns));
        }
    }

    Result res{};
    if (!execute(cage, opts, res, nullptr) || !res.changed) return 0u;
    // If input had explicit sourceCells and bridges were created, incorporate new bridge chords into sourceCells.
    const bool hadExplicitCells = !cage.sourceCells.empty();
    const u32 oldSegCount = static_cast<u32>(res.data.segments.size() - res.segments.size());
    cage = std::move(res.data);
    if (hadExplicitCells && !res.segments.empty()) {
        for (u32 si = oldSegCount; si < cage.segments.size(); ++si) {
            insertSplineCellChord(cage, cage.sourceCells, si);
        }
    }
    return !res.vertices.empty() ? static_cast<u32>(res.vertices.size()) : static_cast<u32>(res.segments.size());
}

} // namespace frame::spline_line_cut
