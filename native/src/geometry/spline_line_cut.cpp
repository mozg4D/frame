#include "geometry/spline_line_cut.hpp"
#include "geometry/spline_authoring.hpp"
#include "geometry/cage_resolver.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string_view>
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
    const f64 depth = c.eyeZ - (m[2] * x + m[6] * y + m[10] * z + m[14]);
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

} // namespace

std::string nextBase36Id(u32& nextCounter, char prefix) {
    return spline_authoring::nextBase36Id(nextCounter, prefix);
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
             Options options,
             Result& outResult,
             std::string* outError) {
    outResult = Result{};
    if (!isValidSplineCageGeometry(input) || !std::isfinite(options.unitsPerMm) || !(options.unitsPerMm > 0)) {
        if (outError) *outError = "Invalid spline cage geometry";
        return false;
    }
    for (const auto& lp : options.line) {
        if (!std::isfinite(lp.x) || !std::isfinite(lp.y)) {
            if (outError) *outError = "Non-finite line cut coordinate";
            return false;
        }
    }
    Plan& plan = options.plan;
    if (!options.hasPlan) {
        const Projection& c = options.projection;
        const auto& line = options.line;
        if (line.size() < 2 || line.size() > 1000 || !std::isfinite(c.cx) || !std::isfinite(c.cy) ||
            !std::isfinite(c.pixels) || !(c.pixels > 0) || !std::isfinite(c.eyeZ) ||
            !std::isfinite(c.near) || !std::isfinite(c.far) || c.far <= c.near ||
            !std::all_of(c.frame.begin(), c.frame.end(), [](f64 a) { return std::isfinite(a); })) {
            if (outError) *outError = "Invalid line cut projection or screen polyline";
            return false;
        }

        // Resolve cells unless caller explicitly passed an empty cells filter.
        std::vector<cage_resolver::ResolvedCell> fills;
        if (!options.hasSegmentsFilter && !(options.hasCellsFilter && options.cells.empty())) {
            cage_resolver::ResolveResult resolved{};
            cage_resolver::ResolveOptions rOpts{};
            rOpts.tolerance *= options.unitsPerMm;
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

        // Index the restriction once, keeping [] distinct from an omitted filter.
        std::vector<u8> eligible;
        if (options.hasSegmentsFilter) {
            std::unordered_set<std::string_view> allowed(options.segments.begin(), options.segments.end());
            eligible.resize(input.segments.size());
            for (u32 i = 0; i < input.segments.size(); ++i) {
                eligible[i] = allowed.erase(input.segments[i].id) != 0;
            }
            if (!allowed.empty()) {
                if (outError) *outError = "Unknown spline segment";
                return false;
            }
        } else if (options.hasCellsFilter && !options.cells.empty()) {
            eligible.resize(input.segments.size());
            for (const auto& fill : fills) for (const auto& loop : fill.loops) {
                for (const auto& ref : loop) if (ref.edge < eligible.size()) eligible[ref.edge] = 1;
            }
        }

        struct CurveCache {
            std::array<Vec3d, 4> cp{};
            std::array<Proj4, 4> h{};
        };
        auto project = [&](const SplineSegment& s, CurveCache& cc) {
            const Vec3d p0 = input.vertices[s.a].pos;
            const Vec3d p3 = input.vertices[s.b].pos;
            cc.cp = {p0, p0 + s.ha, p3 + s.hb, p3};
            for (int k = 0; k < 4; ++k) cc.h[k] = projectPoint(c, cc.cp[k]);
        };
        // A two-point cut on a curve visits each eligible segment exactly once.
        std::vector<CurveCache> curves;
        if (!fills.empty() || line.size() > 2) {
            curves.resize(input.segments.size());
            for (u32 i = 0; i < curves.size(); ++i) {
                if (eligible.empty() || eligible[i]) project(input.segments[i], curves[i]);
            }
        }
        CurveCache single;

        struct EventHit { u32 segIdx, index, piece; f64 u; };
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
                if (!eligible.empty() && !eligible[si]) continue;
                if (curves.empty()) project(seg, single);
                const auto& cc = curves.empty() ? single : curves[si];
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
                    const std::string key = !vId.empty() ? ("v:" + vId) : (std::to_string(si) + ":" + formatPrecision13(t));
                    u32 index = 0;
                    auto it = hitKeys.find(key);
                    if (it == hitKeys.end()) {
                        index = addPoint(pt);
                        hitKeys.emplace(key, index);
                        plan.hits.push_back({seg.id, t, vId, index});
                    } else {
                        index = it->second;
                    }
                    if (!fills.empty()) allHits.push_back({si, index, static_cast<u32>(piece), std::clamp(u, 0.0, 1.0)});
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
                                if (sz > 1e-12 * options.unitsPerMm * options.unitsPerMm) {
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
                    if (h.piece == piece && fillEdges.contains(h.segIdx)) {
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
                            if (h.piece != piece || std::abs(h.u - uEnd) >= 1e-7) continue;
                            const Vec3d& hp = plan.points[h.index];
                            const f64 tx = kEps * std::max({options.unitsPerMm, std::abs(pt.x), std::abs(hp.x)});
                            const f64 ty = kEps * std::max({options.unitsPerMm, std::abs(pt.y), std::abs(hp.y)});
                            const f64 tz = kEps * std::max({options.unitsPerMm, std::abs(pt.z), std::abs(hp.z)});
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

        plan.holeEdges = std::move(holeEdges);

        if (options.planOnly) {
            outResult.planOnly = true;
            outResult.plan = std::move(plan);
            return true;
        }
    }

    auto isVisible = [&](u32 ptIdx) -> bool {
        if (!options.hasVisible) return true;
        return ptIdx < options.visible.size() && options.visible[ptIdx] != 0u;
    };

    const size_t planPtCount = plan.points.size();
    if ((options.hasVisible && options.visible.size() != planPtCount) ||
        !std::all_of(plan.points.begin(), plan.points.end(), [](Vec3d p) {
            return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
        })) {
        if (outError) *outError = "Invalid line cut points or visibility";
        return false;
    }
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

    const bool split = std::any_of(plan.hits.begin(), plan.hits.end(), [&](const Hit& h) {
        return h.vertexId.empty() && isVisible(h.index);
    });
    const bool connect = std::any_of(plan.bridges.begin(), plan.bridges.end(), [&](const Bridge& b) {
        return isVisible(b.a) && isVisible(b.b) && isVisible(b.probe);
    });
    if (!split && !connect) return true;

    // The command and the visibility round trip both keep the original immutable.
    // A miss above has neither an inverse nor an output cage.
    SplineCageData result = input;
    result.nextId = syncSplineNextId(result);
    std::unordered_map<std::string_view, u32> edges;
    edges.reserve(input.segments.size());
    for (u32 i = 0; i < input.segments.size(); ++i) edges.emplace(input.segments[i].id, i);
    for (const auto& id : plan.holeEdges) {
        const auto it = edges.find(id);
        if (it != edges.end()) {
            auto& e = result.segments[it->second];
            e.hasBoundary = e.boundary = true;
        }
    }

    // Index immutable input IDs only. Additional halves are addressed by their
    // new ordinal. Reallocation during a split cannot invalidate this index.
    std::vector<u32> order;
    std::unordered_map<u32, std::vector<const Hit*>> groups;
    for (const auto& hit : plan.hits) {
        if (!isVisible(hit.index)) continue;
        const auto it = edges.find(hit.segmentId);
        if (it == edges.end() || !std::isfinite(hit.t) || hit.t < 0 || hit.t > 1) {
            if (outError) *outError = "Invalid line cut segment";
            return false;
        }
        auto& group = groups[it->second];
        if (group.empty()) order.push_back(it->second);
        group.push_back(&hit);
    }

    std::vector<u32> vertices(planPtCount, kInvalidU32);
    for (u32 current : order) {
        auto& list = groups[current];
        std::sort(list.begin(), list.end(), [](const Hit* a, const Hit* b) { return a->t < b->t; });
        f64 previous = 0.0;
        for (const Hit* entry : list) {
            const auto& hit = *entry;
            u32& vertex = vertices[hit.index];
            if (vertex != kInvalidU32) continue;
            auto& e = result.segments[current];
            if (!hit.vertexId.empty()) {
                vertex = hit.t == 0.0 ? e.a : e.b;
                if (result.vertices[vertex].id != hit.vertexId) {
                    if (outError) *outError = "Invalid line cut endpoint";
                    return false;
                }
                continue;
            }
            f64 t = (hit.t - previous) / (1.0 - previous);
            if (previous != 0.0 && !options.hasMotionFrames &&
                length(e.ha) < 1e-9 * options.unitsPerMm && length(e.hb) < 1e-9 * options.unitsPerMm) {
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
            if (e.sequence.empty()) {
                for (const auto& q : result.sequences) {
                    if (std::find(q.segments.begin(), q.segments.end(), current) != q.segments.end()) {
                        e.sequence = q.id;
                        break;
                    }
                }
                if (e.sequence.empty()) {
                    if (result.nextId == kInvalidU32) {
                        if (outError) *outError = "Exhausted spline IDs";
                        return false;
                    }
                    SplineSequence q{};
                    q.id = e.sequence = nextBase36Id(result.nextId, 'q');
                    q.first = e.a;
                    q.segments.push_back(current);
                    result.sequences.push_back(std::move(q));
                }
            }
            vertex = spline_authoring::splitSegment(result, current, t, options.unitsPerMm, options.hasMotionFrames);
            if (vertex == kInvalidU32) {
                if (outError) *outError = "Invalid spline subdivision";
                return false;
            }
            current = static_cast<u32>(result.segments.size() - 1u);
            outResult.vertices.push_back(result.vertices[vertex].id);
            previous = hit.t;
        }
    }

    if (connect) {
        const auto key = [](u32 a, u32 b) { return (static_cast<u64>(std::min(a,b)) << 32u) | std::max(a,b); };
        std::unordered_set<u64> existing;
        existing.reserve(result.segments.size() + plan.bridges.size());
        for (const auto& e : result.segments) existing.insert(key(e.a, e.b));

        auto ensureVertex = [&](u32 pt) {
            u32& index = vertices[pt];
            if (index == kInvalidU32) {
                index = static_cast<u32>(result.vertices.size());
                result.vertices.push_back({nextBase36Id(result.nextId, 'v'), plan.points[pt]});
                outResult.vertices.push_back(result.vertices.back().id);
            }
            return index;
        };
        const size_t firstBridge = result.segments.size();
        for (const auto& b : plan.bridges) {
            if (b.a == b.b || !isVisible(b.a) || !isVisible(b.b) || !isVisible(b.probe)) continue;
            if (vertices[b.a] != kInvalidU32 && vertices[b.b] != kInvalidU32 &&
                (vertices[b.a] == vertices[b.b] || existing.contains(key(vertices[b.a], vertices[b.b])))) continue;
            const u32 required = 2u + (vertices[b.a] == kInvalidU32) + (vertices[b.b] == kInvalidU32);
            if (result.nextId > kInvalidU32 - required) {
                if (outError) *outError = "Exhausted spline IDs";
                return false;
            }
            const u32 aIdx = ensureVertex(b.a), bIdx = ensureVertex(b.b);
            existing.insert(key(aIdx, bIdx));
            const u32 si = static_cast<u32>(result.segments.size());
            SplineSequence q{};
            q.id = nextBase36Id(result.nextId, 'q');
            q.first = aIdx;
            q.segments.push_back(si);
            SplineSegment e{};
            e.id = nextBase36Id(result.nextId, 's');
            e.a = aIdx;
            e.b = bIdx;
            e.sequence = q.id;
            outResult.segments.push_back(e.id);
            result.segments.push_back(std::move(e));
            result.sequences.push_back(std::move(q));
        }
        connectSplineCellPaths(result, firstBridge);
    }
    outResult.changed = !outResult.vertices.empty() || !outResult.segments.empty();
    if (outResult.changed) outResult.data = std::move(result);
    return true;
}

} // namespace frame::spline_line_cut
