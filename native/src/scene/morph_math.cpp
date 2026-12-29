#include "scene/morph_math.hpp"
#include "scene/animation_eval.hpp"
#include "scene/animation.hpp"
#include "core/expansion_budget.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace frame::morph_math {

namespace {

inline f64 norm3(Vec3d v) {
    return std::hypot(v.x, v.y, v.z);
}

inline Vec3d unit3(Vec3d v) {
    const f64 n = norm3(v);
    const f64 inv = (n != 0.0) ? (1.0 / n) : 1.0;
    return {v.x * inv, v.y * inv, v.z * inv};
}

inline f64 norm4(const std::array<f64, 4>& q) {
    const f64 m = std::max({std::abs(q[0]), std::abs(q[1]), std::abs(q[2]), std::abs(q[3])});
    if (m == 0.0) return 0.0;
    const f64 a = q[0] / m, b = q[1] / m, c = q[2] / m, d = q[3] / m;
    return m * std::sqrt(a * a + b * b + c * c + d * d);
}

inline std::array<f64, 4> unit4(const std::array<f64, 4>& q) {
    const f64 n = norm4(q);
    const f64 inv = (n != 0.0) ? (1.0 / n) : 1.0;
    return {q[0] * inv, q[1] * inv, q[2] * inv, q[3] * inv};
}

inline f64 vecComp(Vec3d v, int axis) {
    return axis == 0 ? v.x : (axis == 1 ? v.y : v.z);
}

inline i32 jsRoundToI32(f64 x) {
    return static_cast<i32>(std::floor(x + 0.5));
}

// Exact Gauss-Jordan linear system solver with partial pivoting (`FrameMorphMath.solve`)
bool solveLinearGJ(std::vector<std::vector<f64>>& M, std::vector<f64>& out) {
    const size_t n = M.size();
    out.assign(n, 0.0);
    for (size_t k = 0; k < n; ++k) {
        size_t p = k;
        for (size_t j = k + 1; j < n; ++j) {
            if (std::abs(M[j][k]) > std::abs(M[p][k])) p = j;
        }
        if (std::abs(M[p][k]) < 1e-14) return false;
        if (p != k) std::swap(M[p], M[k]);
        const f64 v = M[k][k];
        for (size_t j = k; j <= n; ++j) M[k][j] /= v;
        for (size_t i = 0; i < n; ++i) {
            if (i != k) {
                const f64 f = M[i][k];
                for (size_t j = k; j <= n; ++j) M[i][j] -= f * M[k][j];
            }
        }
    }
    for (size_t i = 0; i < n; ++i) out[i] = M[i][n];
    return true;
}


inline bool isHandlePointId(std::string_view id) {
    return id.starts_with("h:") || id.starts_with("f:");
}

std::string joinSupportIds(const std::vector<std::string>& ids) {
    std::string s;
    for (size_t i = 0; i < ids.size(); ++i) {
        if (i > 0u) s.push_back('|');
        s += ids[i];
    }
    return s;
}

template<class Edge, class Handle>
void visitReferenceLinks(const ReferenceData& data, Edge edge, Handle handle) {
    for (const auto& e : data.segments) {
        edge(e.a, e.b);
        handle(e.a, "h:" + e.id + ":ha");
        handle(e.b, "h:" + e.id + ":hb");
    }
    for (const auto& fh : data.freeHandles) {
        if (fh.hasIn)  handle(fh.vertexId, "f:" + fh.vertexId + ":in");
        if (fh.hasOut) handle(fh.vertexId, "f:" + fh.vertexId + ":out");
    }
}

// Insertion-ordered adjacency graph matching `FrameMorphMath.adjacency`
struct AdjacencyGraph {
    std::vector<std::vector<u32>> adj;
};

AdjacencyGraph buildAdjacency(const ReferenceData& data, const PointMap& pm) {
    AdjacencyGraph g{};
    g.adj.resize(pm.size());
    std::vector<std::unordered_set<u32>> seen(pm.size());
    auto addEdge = [&](const std::string& x, const std::string& y) {
        auto ix = pm.lookup.find(x);
        auto iy = pm.lookup.find(y);
        if (ix == pm.lookup.end() || iy == pm.lookup.end()) return;
        const u32 ux = ix->second, uy = iy->second;
        if (seen[ux].insert(uy).second) g.adj[ux].push_back(uy);
        if (seen[uy].insert(ux).second) g.adj[uy].push_back(ux);
    };
    visitReferenceLinks(data, addEdge, addEdge);
    return g;
}

std::vector<u8> computeReachableMask(const ReferenceData& data, const PointMap& pm,
                                     const std::vector<u32>& seedSlots) {
    const AdjacencyGraph g = buildAdjacency(data, pm);
    std::vector<u8> seen(pm.size(), 0u);
    std::vector<u32> queue;
    queue.reserve(seedSlots.size() * 2u);
    for (u32 s : seedSlots) {
        if (s < pm.size() && !seen[s]) {
            seen[s] = 1u;
            queue.push_back(s);
        }
    }
    for (size_t i = 0; i < queue.size(); ++i) {
        for (u32 nb : g.adj[queue[i]]) {
            if (!seen[nb]) {
                seen[nb] = 1u;
                queue.push_back(nb);
            }
        }
    }
    return seen;
}

// =============================================================================
// Cubic Bezier Track Sampling (`frameSampleCurveComponent` / `frameSegmentControl`)
// =============================================================================

inline f64 cubicNumber(f64 a, f64 b, f64 c, f64 d, f64 t) {
    const f64 s = 1.0 - t;
    return s * s * s * a + 3.0 * s * s * t * b + 3.0 * s * t * t * c + t * t * t * d;
}

inline f64 bezierTime(f64 a, f64 b, f64 c, f64 d, f64 f) {
    return anim::solveBezierTime(a, b, c, d, f);
}

inline bool keyHasAxis(const PoseCurveKey& k, u8 axis) {
    for (u8 a : k.axes) if (a == axis) return true;
    return false;
}

inline bool keyAxisSoft(const PoseCurveKey& k, int axis) {
    return k.modesSoft[static_cast<size_t>(axis)];
}

f64 autoSlopeAxis(const std::vector<const PoseCurveKey*>& keys, size_t i, int axis) {
    if (i == 0u || i + 1u >= keys.size()) return 0.0;
    const f64 a = static_cast<f64>(keys[i - 1u]->frame);
    const f64 f = static_cast<f64>(keys[i]->frame);
    const f64 b = static_cast<f64>(keys[i + 1u]->frame);
    const f64 v = vecComp(keys[i]->v, axis);
    const f64 left  = (v - vecComp(keys[i - 1u]->v, axis)) / (f - a);
    const f64 right = (vecComp(keys[i + 1u]->v, axis) - v) / (b - f);
    if (!std::isfinite(left) || !std::isfinite(right) || left * right <= 0.0) return 0.0;
    const f64 w1 = 2.0 * (b - f) + (f - a);
    const f64 w2 = (b - f) + 2.0 * (f - a);
    return (w1 + w2) / (w1 / left + w2 / right);
}

f64 keySlopeAxis(const std::vector<const PoseCurveKey*>& keys, size_t i, int axis) {
    const size_t a = (i > 0u) ? (i - 1u) : 0u;
    const size_t b = (i + 1u < keys.size()) ? (i + 1u) : (keys.size() - 1u);
    if (a == b) return 0.0;
    const f64 fa = static_cast<f64>(keys[a]->frame);
    const f64 fb = static_cast<f64>(keys[b]->frame);
    return (vecComp(keys[b]->v, axis) - vecComp(keys[a]->v, axis)) / (fb - fa);
}

f64 sampleCurveAxis(const PoseCurveTrack& track, f64 frame, int axis) {
    std::vector<const PoseCurveKey*> keys;
    keys.reserve(track.keys.size());
    for (const auto& k : track.keys) {
        if (keyHasAxis(k, static_cast<u8>(axis))) keys.push_back(&k);
    }
    if (keys.empty()) return vecComp(track.base, axis);
    if (frame <= static_cast<f64>(keys.front()->frame)) return vecComp(keys.front()->v, axis);
    if (frame >= static_cast<f64>(keys.back()->frame))  return vecComp(keys.back()->v, axis);

    size_t lo = 0u, hi = keys.size() - 1u;
    while (hi - lo > 1u) {
        const size_t mid = (lo + hi) >> 1u;
        if (static_cast<f64>(keys[mid]->frame) <= frame) lo = mid;
        else hi = mid;
    }

    const PoseCurveKey& ka = *keys[lo];
    const PoseCurveKey& kb = *keys[lo + 1u];
    const f64 fa = static_cast<f64>(ka.frame);
    const f64 fb = static_cast<f64>(kb.frame);
    const f64 va = vecComp(ka.v, axis);
    const f64 vb = vecComp(kb.v, axis);
    const f64 span = fb - fa;
    const u8 bit = static_cast<u8>(1u << axis);
    const bool aa = ka.autoFlags[static_cast<size_t>(axis)];
    const bool ab = kb.autoFlags[static_cast<size_t>(axis)];
    const bool sa = keyAxisSoft(ka, axis);
    const bool sb = keyAxisSoft(kb, axis);

    f64 da = !sa ? 0.0 : (aa ? (span / 3.0) : std::max(0.0, (ka.toutMask & bit) ? ka.tout[static_cast<size_t>(axis)] : (span / 3.0)));
    f64 db = !sb ? 0.0 : (ab ? (span / 3.0) : std::max(0.0, (kb.tinMask & bit)  ? kb.tin[static_cast<size_t>(axis)]  : (span / 3.0)));
    f64 ha = !sa ? 0.0 : (aa ? (autoSlopeAxis(keys, lo, axis) * da)
                             : ((ka.houtMask & bit) ? ka.hout[static_cast<size_t>(axis)] : (keySlopeAxis(keys, lo, axis) * da)));
    f64 hb = !sb ? 0.0 : (ab ? (-autoSlopeAxis(keys, lo + 1u, axis) * db)
                             : ((kb.hinMask & bit)  ? kb.hin[static_cast<size_t>(axis)]  : (-keySlopeAxis(keys, lo + 1u, axis) * db)));
    if (da + db > span) {
        const f64 scale = span / (da + db);
        da *= scale;
        db *= scale;
        ha *= scale;
        hb *= scale;
    }
    const f64 u = bezierTime(fa, fa + da, fb - db, fb, frame);
    return cubicNumber(va, va + ha, vb + hb, vb, u);
}

// =============================================================================
// Compiled Fast Evaluator (dense u32 point slots, zero string hashing in loop)
// =============================================================================

struct CompiledAnchor {
    std::vector<u32> slots;
    std::vector<f64> weights;
    bool             hasOffset = false;
    Vec3d            offset{0.0, 0.0, 0.0};
};

struct CompiledFrame {
    CompiledAnchor     anchor;
    std::array<u32, 3> axes{kInvalidU32, kInvalidU32, kInvalidU32};
};

struct CompiledRegion {
    std::vector<u32>   ids;
    std::string        supportKey;
    CompiledFrame      frame;
    bool               referenceFrame = false;
    std::array<f64, 4> r{0.0, 0.0, 0.0, 1.0};
    Vec3d              t{0.0, 0.0, 0.0};
    Vec3d              s{1.0, 1.0, 1.0};
};

struct CompiledKey {
    f64                         q = 0.0;
    f64                         slopeIn = 1.0;
    f64                         slopeOut = 1.0;
    std::vector<CompiledRegion> regions;
};

struct CompiledTransformGroup {
    std::vector<u32> ids;
    CompiledFrame    frame;
    std::vector<u32> framePointSlots; // axes + anchor slots for posed basis
};

// Precomputed native curve evaluation data using dense slot indices
struct CompiledNativeChannel {
    // Maps each control slot -> how to reconstruct its point from PoseCurveTrack indices:
    // kind 0: vertex -> trackA = pointTrackIdx
    // kind 1: segment handle -> trackA = vertexPointTrackIdx, trackB = handleTrackIdx
    // kind 2: free handle -> trackA = vertexPointTrackIdx, trackB = handleTrackIdx
    struct SlotSource {
        u8  kind   = 255u;
        u32 trackA = kInvalidU32;
        u32 trackB = kInvalidU32;
    };
    PoseTracksResult                  tracksRes;
    std::vector<SlotSource>           slotSources;
    std::vector<u32>                  affectedSlots;
    std::vector<CompiledTransformGroup> groups;
};

struct CompiledMorph {
    f64                                minVal = 0.0;
    f64                                maxVal = 1.0;
    f64                                value  = 0.0;
    InterpKind                         interp = InterpKind::Arc;
    bool                               nativeCurves = false;
    bool                               directDeltas = false;
    bool                               relativeHandles = false;
    std::vector<std::pair<u32, Vec3d>> deltas;
    std::vector<CompiledKey>           keys;
    CompiledNativeChannel              nativeData;
};

struct CompiledModel {
    PointMap                   refMap;
    std::vector<u8>            inOut; // 1 = slot present in `out`
    std::vector<CompiledMorph> morphs;
    std::vector<std::vector<u32>> handles;
};

u32 lookupSlot(const PointMap& pm, const std::string& id) {
    auto it = pm.lookup.find(id);
    return (it != pm.lookup.end()) ? it->second : kInvalidU32;
}

CompiledFrame compileFrame(const MorphFrame& f, const PointMap& pm) {
    CompiledFrame cf{};
    for (size_t i = 0; i < 3u; ++i) cf.axes[i] = lookupSlot(pm, f.axes[i]);
    const size_t n = std::min(f.anchor.ids.size(), f.anchor.w.size());
    cf.anchor.slots.resize(n);
    cf.anchor.weights.resize(n);
    for (size_t i = 0; i < n; ++i) {
        cf.anchor.slots[i]   = lookupSlot(pm, f.anchor.ids[i]);
        cf.anchor.weights[i] = f.anchor.w[i];
    }
    cf.anchor.hasOffset = f.anchor.hasOffset;
    cf.anchor.offset    = f.anchor.offset;
    return cf;
}

MorphBasis evalCompiledBasis(const CompiledFrame& f, const std::vector<Vec3d>& pts, const std::vector<u8>* validMask) {
    MorphBasis b{};
    const u32 i0 = f.axes[0], i1 = f.axes[1], i2 = f.axes[2];
    if (i0 >= pts.size() || i1 >= pts.size() || i2 >= pts.size()) return b;
    if (validMask && (!(*validMask)[i0] || !(*validMask)[i1] || !(*validMask)[i2])) return b;
    const Vec3d pa = pts[i0], pb = pts[i1], pc = pts[i2];
    const Vec3d ab = pb - pa;
    const f64 rawLen = norm3(ab);
    Vec3d x = unit3(ab);
    if (norm3(x) < 0.5) x = {1.0, 0.0, 0.0};
    Vec3d z = unit3(cross(x, pc - pa));
    if (norm3(z) < 0.5) {
        z = unit3(cross(x, std::abs(x.y) < 0.9 ? Vec3d{0.0, 1.0, 0.0} : Vec3d{0.0, 0.0, 1.0}));
    }
    Vec3d o{0.0, 0.0, 0.0};
    for (size_t i = 0; i < f.anchor.slots.size(); ++i) {
        const u32 s = f.anchor.slots[i];
        if (s < pts.size() && (!validMask || (*validMask)[s])) {
            o = o + pts[s] * f.anchor.weights[i];
        }
    }
    if (f.anchor.hasOffset) {
        f64 scale = 1.0;
        if (f.anchor.slots.size() > 1u) {
            const u32 s0 = f.anchor.slots[0], s1 = f.anchor.slots[1];
            if (s0 < pts.size() && s1 < pts.size()) {
                scale = norm3(pts[s1] - pts[s0]);
            }
        }
        o = o + f.anchor.offset * scale;
    }
    b.o = o;
    b.x = x;
    b.y = cross(z, x);
    b.z = z;
    b.length = std::max(1e-9, rawLen);
    return b;
}

struct EvalRegionItem {
    const CompiledRegion* src = nullptr;
    std::array<f64, 4>    r{0.0, 0.0, 0.0, 1.0};
    Vec3d                 t{0.0, 0.0, 0.0};
    Vec3d                 s{1.0, 1.0, 1.0};
    bool                  hasLinear = false;
    std::array<f64, 4>    linAr{0.0, 0.0, 0.0, 1.0}, linBr{0.0, 0.0, 0.0, 1.0};
    Vec3d                 linAt{0.0, 0.0, 0.0}, linBt{0.0, 0.0, 0.0};
    Vec3d                 linAs{1.0, 1.0, 1.0}, linBs{1.0, 1.0, 1.0};
    f64                   linU = 0.0;
};

void interpolateCompiledKeys(const CompiledMorph& m, f64 q, std::vector<EvalRegionItem>& outItems) {
    outItems.clear();
    if (m.keys.empty()) return;
    for (const auto& k : m.keys) {
        if (std::abs(k.q - q) < 1e-12) {
            outItems.reserve(k.regions.size());
            for (const auto& r : k.regions) {
                EvalRegionItem item{};
                item.src = &r;
                item.r   = r.r;
                item.t   = r.t;
                item.s   = r.s;
                outItems.push_back(item);
            }
            return;
        }
    }

    std::vector<size_t> order(m.keys.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return m.keys[a].q < m.keys[b].q;
    });

    size_t aIdx = order.front(), bIdx = order.back();
    for (size_t i = 0; i + 1u < order.size(); ++i) {
        if (q >= m.keys[order[i]].q && q <= m.keys[order[i + 1u]].q) {
            aIdx = order[i];
            bIdx = order[i + 1u];
            break;
        }
    }
    if (q <= m.keys[order.front()].q) aIdx = bIdx = order.front();
    if (q >= m.keys[order.back()].q)  aIdx = bIdx = order.back();

    const CompiledKey& ka = m.keys[aIdx];
    const CompiledKey& kb = m.keys[bIdx];
    f64 t = (aIdx == bIdx) ? 0.0 : (q - ka.q) / (kb.q - ka.q);
    if (m.interp == InterpKind::Spline) {
        const f64 u = t;
        const f64 u2 = u * u, u3 = u2 * u;
        t = -2.0 * u3 + 3.0 * u2 + (u3 - 2.0 * u2 + u) * ka.slopeOut + (u3 - u2) * kb.slopeIn;
    }

    struct Pair {
        const CompiledRegion* a = nullptr;
        const CompiledRegion* b = nullptr;
    };
    std::vector<Pair> pairs;
    std::unordered_map<std::string, size_t> pairLookup;
    auto collectSide = [&](const std::vector<CompiledRegion>& regs, bool sideA) {
        std::unordered_map<std::string, u32> counts;
        for (const auto& r : regs) {
            const u32 occ = counts[r.supportKey]++;
            std::string k = r.supportKey;
            k.push_back('\x1f');
            k += std::to_string(occ);
            auto [it, inserted] = pairLookup.emplace(std::move(k), pairs.size());
            if (inserted) pairs.push_back({});
            if (sideA) pairs[it->second].a = &r;
            else       pairs[it->second].b = &r;
        }
    };
    collectSide(ka.regions, true);
    collectSide(kb.regions, false);

    outItems.reserve(pairs.size());
    for (const auto& pr : pairs) {
        const CompiledRegion* src = pr.a ? pr.a : pr.b;
        if (!src) continue;
        const std::array<f64, 4> ar = pr.a ? pr.a->r : std::array<f64, 4>{0.0, 0.0, 0.0, 1.0};
        const std::array<f64, 4> br = pr.b ? pr.b->r : std::array<f64, 4>{0.0, 0.0, 0.0, 1.0};
        const Vec3d at = pr.a ? pr.a->t : Vec3d{0.0, 0.0, 0.0};
        const Vec3d bt = pr.b ? pr.b->t : Vec3d{0.0, 0.0, 0.0};
        const Vec3d as = pr.a ? pr.a->s : Vec3d{1.0, 1.0, 1.0};
        const Vec3d bs = pr.b ? pr.b->s : Vec3d{1.0, 1.0, 1.0};

        EvalRegionItem item{};
        item.src = src;
        item.r   = slerpQuat(ar, br, t);
        item.t   = at + (bt - at) * t;
        item.s   = as + (bs - as) * t;
        if (m.interp == InterpKind::Linear) {
            item.hasLinear = true;
            item.linAr = ar; item.linBr = br;
            item.linAt = at; item.linBt = bt;
            item.linAs = as; item.linBs = bs;
            item.linU  = t;
        }
        outItems.push_back(item);
    }
}

void applyCompiledRegion(std::vector<Vec3d>& outPts,
                         const std::vector<u8>& inOut,
                         const std::vector<Vec3d>& refPts,
                         const EvalRegionItem& item) {
    if (!item.src) return;
    const CompiledRegion& r = *item.src;
    const auto& basisSrc = r.referenceFrame ? refPts : outPts;
    const MorphBasis b = evalCompiledBasis(r.frame, basisSrc, r.referenceFrame ? nullptr : &inOut);
    const Vec3d bx = b.x, by = b.y, bz = b.z, bo = b.o;

    struct WorldOp { f64 m[9]; Vec3d t; };
    auto buildOp = [&](const std::array<f64, 4>& qRot, Vec3d tVec, Vec3d sVec) -> WorldOp {
        const Vec3d c0 = toWorldBasis(rotateByQuat({sVec.x, 0.0, 0.0}, qRot), b);
        const Vec3d c1 = toWorldBasis(rotateByQuat({0.0, sVec.y, 0.0}, qRot), b);
        const Vec3d c2 = toWorldBasis(rotateByQuat({0.0, 0.0, sVec.z}, qRot), b);
        const Vec3d tr = toWorldBasis(tVec * b.length, b);
        WorldOp op{};
        op.m[0] = c0.x * bx.x + c1.x * by.x + c2.x * bz.x;
        op.m[1] = c0.x * bx.y + c1.x * by.y + c2.x * bz.y;
        op.m[2] = c0.x * bx.z + c1.x * by.z + c2.x * bz.z;
        op.m[3] = c0.y * bx.x + c1.y * by.x + c2.y * bz.x;
        op.m[4] = c0.y * bx.y + c1.y * by.y + c2.y * bz.y;
        op.m[5] = c0.y * bx.z + c1.y * by.z + c2.y * bz.z;
        op.m[6] = c0.z * bx.x + c1.z * by.x + c2.z * bz.x;
        op.m[7] = c0.z * bx.y + c1.z * by.y + c2.z * bz.y;
        op.m[8] = c0.z * bx.z + c1.z * by.z + c2.z * bz.z;
        op.t = bo + tr;
        return op;
    };

    WorldOp wop{};
    if (item.hasLinear) {
        const WorldOp wa = buildOp(item.linAr, item.linAt, item.linAs);
        const WorldOp wc = buildOp(item.linBr, item.linBt, item.linBs);
        const f64 u = item.linU, v = 1.0 - u;
        for (int k = 0; k < 9; ++k) wop.m[k] = wa.m[k] * v + wc.m[k] * u;
        wop.t = wa.t * v + wc.t * u;
    } else {
        wop = buildOp(item.r, item.t, item.s);
    }

    for (u32 slot : r.ids) {
        if (slot >= outPts.size() || !inOut[slot]) continue;
        const Vec3d qPt = outPts[slot];
        const f64 dx = qPt.x - bo.x, dy = qPt.y - bo.y, dz = qPt.z - bo.z;
        outPts[slot] = {
            wop.t.x + wop.m[0] * dx + wop.m[1] * dy + wop.m[2] * dz,
            wop.t.y + wop.m[3] * dx + wop.m[4] * dy + wop.m[5] * dz,
            wop.t.z + wop.m[6] * dx + wop.m[7] * dy + wop.m[8] * dz,
        };
    }
}

void compileNativeChannel(const ReferenceData& reference,
                          const MorphChannel& ch,
                          const PointMap& pm,
                          CompiledNativeChannel& out) {
    out.tracksRes = buildPoseTracks(reference, ch);
    std::unordered_map<std::string, u32> trackByPath;
    trackByPath.reserve(out.tracksRes.tracks.size() * 2u);
    for (size_t i = 0; i < out.tracksRes.tracks.size(); ++i) {
        trackByPath.emplace(out.tracksRes.tracks[i].path, static_cast<u32>(i));
    }
    auto findTrack = [&](const std::string& p) -> u32 {
        auto it = trackByPath.find(p);
        return (it != trackByPath.end()) ? it->second : kInvalidU32;
    };

    out.slotSources.assign(pm.size(), {});
    for (const auto& [vid, _] : reference.vertices) {
        const u32 s = lookupSlot(pm, vid);
        if (s < pm.size()) {
            out.slotSources[s] = {0u, findTrack("point:" + vid), kInvalidU32};
        }
    }
    for (const auto& seg : reference.segments) {
        const u32 sHa = lookupSlot(pm, "h:" + seg.id + ":ha");
        const u32 sHb = lookupSlot(pm, "h:" + seg.id + ":hb");
        if (sHa < pm.size()) {
            out.slotSources[sHa] = {1u, findTrack("point:" + seg.a), findTrack("handle:" + seg.id + ":ha")};
        }
        if (sHb < pm.size()) {
            out.slotSources[sHb] = {1u, findTrack("point:" + seg.b), findTrack("handle:" + seg.id + ":hb")};
        }
    }
    for (const auto& fh : reference.freeHandles) {
        if (fh.hasIn) {
            const u32 sIn = lookupSlot(pm, "f:" + fh.vertexId + ":in");
            if (sIn < pm.size()) {
                out.slotSources[sIn] = {2u, findTrack("point:" + fh.vertexId), findTrack("handle:free:" + fh.vertexId + ":in")};
            }
        }
        if (fh.hasOut) {
            const u32 sOut = lookupSlot(pm, "f:" + fh.vertexId + ":out");
            if (sOut < pm.size()) {
                out.slotSources[sOut] = {2u, findTrack("point:" + fh.vertexId), findTrack("handle:free:" + fh.vertexId + ":out")};
            }
        }
    }

    out.affectedSlots.reserve(out.tracksRes.affected.size());
    for (const auto& aid : out.tracksRes.affected) {
        const u32 s = lookupSlot(pm, aid);
        if (s < pm.size()) out.affectedSlots.push_back(s);
    }

    out.groups.reserve(ch.transformGroups.size());
    for (const auto& g : ch.transformGroups) {
        CompiledTransformGroup cg{};
        cg.frame = compileFrame(g.frame, pm);
        cg.ids.reserve(g.ids.size());
        for (const auto& id : g.ids) {
            const u32 s = lookupSlot(pm, id);
            if (s < pm.size()) cg.ids.push_back(s);
        }
        for (u32 ax : cg.frame.axes) if (ax < pm.size()) cg.framePointSlots.push_back(ax);
        for (u32 an : cg.frame.anchor.slots) if (an < pm.size()) cg.framePointSlots.push_back(an);
        out.groups.push_back(std::move(cg));
    }
}

void evaluateCompiledNative(const CompiledMorph& m, f64 q,
                            std::vector<Vec3d>& outPts,
                            const std::vector<u8>& inOut,
                            const std::vector<Vec3d>& refPts) {
    const auto& nd = m.nativeData;
    const f64 span = m.maxVal - m.minVal;
    const f64 f = (std::abs(span) > 1e-18) ? ((q - m.minVal) / span * 100.0) : 0.0;

    const size_t nTracks = nd.tracksRes.tracks.size();
    std::vector<u8> trackCached(nTracks, 0u);
    std::vector<Vec3d> trackVal(nTracks);
    auto getTrack = [&](u32 ti) -> std::pair<bool, Vec3d> {
        if (ti >= nTracks) return {false, {0.0, 0.0, 0.0}};
        if (!trackCached[ti]) {
            trackVal[ti] = samplePoseTrack(nd.tracksRes.tracks[ti], f);
            trackCached[ti] = 1u;
        }
        return {true, trackVal[ti]};
    };

    const size_t nPts = refPts.size();
    std::vector<u8> ptCached(nPts, 0u);
    std::vector<u8> ptValid(nPts, 0u);
    std::vector<Vec3d> ptVal(nPts);
    auto getPoint = [&](u32 slot) -> std::pair<bool, Vec3d> {
        if (slot >= nPts) return {false, {0.0, 0.0, 0.0}};
        if (!ptCached[slot]) {
            ptCached[slot] = 1u;
            const auto& src = nd.slotSources[slot];
            if (src.kind == 0u) {
                auto [ok, v] = getTrack(src.trackA);
                ptValid[slot] = ok ? 1u : 0u;
                ptVal[slot] = v;
            } else if (src.kind == 1u || src.kind == 2u) {
                auto [okA, vA] = getTrack(src.trackA);
                auto [okB, vB] = getTrack(src.trackB);
                ptValid[slot] = (okA && okB) ? 1u : 0u;
                ptVal[slot] = vA + vB;
            }
        }
        return {ptValid[slot] != 0u, ptVal[slot]};
    };

    std::vector<u8> transformed(nPts, 0u);
    if (!nd.groups.empty()) {
        std::vector<Vec3d> posedPts(nPts);
        std::vector<u8> posedValid(nPts, 0u);
        for (const auto& g : nd.groups) {
            bool anyInOut = false;
            for (u32 s : g.ids) {
                if (s < nPts && inOut[s]) { anyInOut = true; break; }
            }
            if (!anyInOut) continue;
            for (u32 fs : g.framePointSlots) {
                auto [ok, pv] = getPoint(fs);
                posedValid[fs] = ok ? 1u : 0u;
                posedPts[fs] = pv;
            }
            const MorphBasis a = evalCompiledBasis(g.frame, refPts, nullptr);
            const MorphBasis b = evalCompiledBasis(g.frame, posedPts, &posedValid);
            auto warp = [&](Vec3d p) -> Vec3d {
                return b.o + toWorldBasis(toLocalBasis(p - a.o, a), b);
            };
            for (u32 s : g.ids) {
                if (s >= nPts || !inOut[s]) continue;
                auto [ok, p] = getPoint(s);
                if (!ok) continue;
                outPts[s] = warp(outPts[s]) + (p - warp(refPts[s]));
                transformed[s] = 1u;
            }
        }
    }

    for (u32 s : nd.affectedSlots) {
        if (s >= nPts || !inOut[s] || transformed[s]) continue;
        auto [ok, p] = getPoint(s);
        if (ok) {
            outPts[s] = outPts[s] + (p - refPts[s]);
        }
    }
}

// Direct spline deltas are local offsets. PointMap stores absolute handle
// points, so moving an endpoint must carry each incident handle along.
std::vector<std::vector<u32>> linkedHandles(const MorphModel& model, const PointMap& points) {
    if (std::none_of(model.morphs.begin(), model.morphs.end(),
        [](const auto& m) { return m.directDeltas && m.relativeHandles; })) return {};
    std::vector<std::vector<u32>> out(model.reference.vertices.size());
    visitReferenceLinks(model.reference, [](const auto&, const auto&) {},
        [&](const std::string& vertex, const std::string& handle) {
            const auto v = lookupSlot(points, vertex), h = lookupSlot(points, handle);
            if (v < out.size() && h < points.size()) out[v].push_back(h);
        });
    return out;
}

CompiledModel compileModel(const MorphModel& model, bool compileNative) {
    CompiledModel cm{};
    cm.refMap = extractPoints(model.reference);
    cm.handles = linkedHandles(model, cm.refMap);
    if (model.hasSubsetPoints) {
        cm.inOut.assign(cm.refMap.size(), 0u);
        for (const auto& sid : model.subsetPoints) {
            const u32 s = lookupSlot(cm.refMap, sid);
            if (s < cm.inOut.size()) cm.inOut[s] = 1u;
        }
    } else {
        cm.inOut.assign(cm.refMap.size(), 1u);
    }

    cm.morphs.resize(model.morphs.size());
    for (size_t i = 0; i < model.morphs.size(); ++i) {
        const auto& src = model.morphs[i];
        auto& dst = cm.morphs[i];
        dst.minVal = src.minVal;
        dst.maxVal = src.maxVal;
        dst.value  = src.value;
        dst.interp = src.interpolation;
        dst.nativeCurves = src.nativeCurves;
        dst.directDeltas = src.directDeltas;
        dst.relativeHandles = src.relativeHandles;
        if (src.directDeltas && !src.deltas.empty()) {
            dst.deltas.reserve(src.deltas.size());
            for (const auto& [id, d] : src.deltas) {
                const u32 s = lookupSlot(cm.refMap, id);
                if (s < cm.refMap.size()) dst.deltas.emplace_back(s, d);
            }
        }
        dst.keys.reserve(src.keys.size());
        for (const auto& k : src.keys) {
            CompiledKey ck{};
            ck.q = k.q;
            ck.slopeIn  = k.hasSlopeIn  ? k.slopeIn  : 1.0;
            ck.slopeOut = k.hasSlopeOut ? k.slopeOut : 1.0;
            ck.regions.reserve(k.regions.size());
            for (const auto& r : k.regions) {
                CompiledRegion cr{};
                cr.supportKey = r.supportKey.empty() ? joinSupportIds(r.ids) : r.supportKey;
                cr.ids.reserve(r.ids.size());
                for (const auto& id : r.ids) {
                    const u32 s = lookupSlot(cm.refMap, id);
                    if (s < cm.refMap.size()) cr.ids.push_back(s);
                }
                cr.frame = compileFrame(r.frame, cm.refMap);
                cr.referenceFrame = r.referenceFrame;
                cr.r = r.r;
                cr.t = r.t;
                cr.s = r.s;
                ck.regions.push_back(std::move(cr));
            }
            dst.keys.push_back(std::move(ck));
        }
        if (compileNative && src.nativeCurves) {
            compileNativeChannel(model.reference, src, cm.refMap, dst.nativeData);
        }
    }
    return cm;
}

template<class F>
void visitSparseTerms(const CompiledModel& model, const CompiledMorph& m, F term) {
    for (const auto& [slot, d] : m.deltas) {
        if (model.inOut[slot]) term(slot, d);
        if (m.relativeHandles && slot < model.handles.size())
            for (u32 h : model.handles[slot]) if (model.inOut[h]) term(h, d);
    }
}

void evaluateCompiled(const CompiledModel& cm,
                      std::span<const f64> values,
                      std::vector<Vec3d>& outPts,
                      std::vector<EvalRegionItem>& scratchItems) {
    outPts = cm.refMap.pts;
    for (size_t i = 0; i < cm.morphs.size(); ++i) {
        const auto& m = cm.morphs[i];
        const f64 rawQ = (i < values.size()) ? values[i] : m.value;
        const f64 q = std::isfinite(rawQ) ? rawQ : 0.0;
        if (m.nativeCurves) {
            evaluateCompiledNative(m, q, outPts, cm.inOut, cm.refMap.pts);
        } else if (m.directDeltas && !m.deltas.empty()) {
            if (q != 0.) {
                visitSparseTerms(cm, m, [&](u32 s, Vec3d d) { outPts[s] = outPts[s] + d * q; });
            }
        } else {
            interpolateCompiledKeys(m, q, scratchItems);
            for (const auto& item : scratchItems) {
                applyCompiledRegion(outPts, cm.inOut, cm.refMap.pts, item);
            }
        }
    }
}

struct CompiledSubset {
    CompiledModel    model;
    std::vector<u32> activeIndices;
    std::vector<u32> targetSlots;
};

CompiledSubset buildInverseSubset(const MorphModel& tag, std::span<const InverseTarget> targets) {
    CompiledSubset out{};
    const PointMap refMap = extractPoints(tag.reference);
    const auto handles = linkedHandles(tag, refMap);
    const size_t nPts = refMap.size();
    std::vector<u8> needed(nPts, 0u);
    std::vector<u32> targetSeeds;
    targetSeeds.reserve(targets.size());
    out.targetSlots.resize(targets.size(), kInvalidU32);
    for (size_t ti = 0; ti < targets.size(); ++ti) {
        const u32 s = lookupSlot(refMap, targets[ti].id);
        out.targetSlots[ti] = s;
        if (s < nPts) {
            needed[s] = 1u;
            targetSeeds.push_back(s);
        }
    }
    const std::vector<u8> reach = computeReachableMask(tag.reference, refMap, targetSeeds);

    MorphModel subsetTag{};
    subsetTag.reference = tag.reference;
    subsetTag.morphs.resize(tag.morphs.size());

    std::vector<u32> indicesRev;
    for (size_t i = tag.morphs.size(); i-- > 0u;) {
        const auto& m = tag.morphs[i];
        for (const auto& g : m.transformGroups) {
            bool hit = false;
            for (const auto& id : g.ids) {
                const u32 s = lookupSlot(refMap, id);
                if (s < nPts && needed[s]) { hit = true; break; }
            }
            if (hit) {
                for (const auto& ax : g.frame.axes) {
                    const u32 s = lookupSlot(refMap, ax);
                    if (s < nPts) needed[s] = 1u;
                }
                for (const auto& an : g.frame.anchor.ids) {
                    const u32 s = lookupSlot(refMap, an);
                    if (s < nPts) needed[s] = 1u;
                }
            }
        }

        if (m.nativeCurves) {
            bool active = false;
            for (const auto& k : m.keys) {
                for (const auto& r : k.regions) {
                    for (const auto& id : r.ids) {
                        const u32 s = lookupSlot(refMap, id);
                        if (s < nPts && needed[s]) { active = true; break; }
                    }
                    if (active) break;
                }
                if (active) break;
            }
            if (active) indicesRev.push_back(static_cast<u32>(i));
            subsetTag.morphs[i] = m;
            continue;
        }

        if (m.directDeltas && !m.deltas.empty()) {
            MorphChannel pruned = m;
            pruned.deltas.clear();
            bool active = false;
            for (const auto& [id, d] : m.deltas) {
                const u32 s = lookupSlot(refMap, id);
                if (m.relativeHandles && s < handles.size())
                    for (u32 h : handles[s]) if (needed[h]) { needed[s] = 1u; break; }
                if (s < nPts && needed[s]) {
                    pruned.deltas.emplace_back(id, d);
                    if (reach[s]) active = true;
                }
            }
            if (active) indicesRev.push_back(static_cast<u32>(i));
            subsetTag.morphs[i] = std::move(pruned);
            continue;
        }

        bool grew = true;
        while (grew) {
            grew = false;
            for (const auto& k : m.keys) {
                for (const auto& r : k.regions) {
                    bool hit = false;
                    for (const auto& id : r.ids) {
                        const u32 s = lookupSlot(refMap, id);
                        if (s < nPts && needed[s]) { hit = true; break; }
                    }
                    if (hit) {
                        for (const auto& ax : r.frame.axes) {
                            const u32 s = lookupSlot(refMap, ax);
                            if (s < nPts && !needed[s]) { needed[s] = 1u; grew = true; }
                        }
                        for (const auto& an : r.frame.anchor.ids) {
                            const u32 s = lookupSlot(refMap, an);
                            if (s < nPts && !needed[s]) { needed[s] = 1u; grew = true; }
                        }
                    }
                }
            }
        }

        MorphChannel pruned = m;
        pruned.keys.clear();
        pruned.keys.reserve(m.keys.size());
        bool active = false;
        for (const auto& k : m.keys) {
            MorphKey pk{};
            pk.q = k.q;
            pk.hasSlopeIn = k.hasSlopeIn;
            pk.slopeIn = k.slopeIn;
            pk.hasSlopeOut = k.hasSlopeOut;
            pk.slopeOut = k.slopeOut;
            for (const auto& r : k.regions) {
                std::vector<std::string> keptIds;
                for (const auto& id : r.ids) {
                    const u32 s = lookupSlot(refMap, id);
                    if (s < nPts && needed[s]) {
                        keptIds.push_back(id);
                        if (reach[s]) active = true;
                    }
                }
                if (!keptIds.empty()) {
                    MorphRegion pr = r;
                    pr.supportKey = r.supportKey.empty() ? joinSupportIds(r.ids) : r.supportKey;
                    pr.ids = std::move(keptIds);
                    pk.regions.push_back(std::move(pr));
                }
            }
            pruned.keys.push_back(std::move(pk));
        }
        if (active) indicesRev.push_back(static_cast<u32>(i));
        subsetTag.morphs[i] = std::move(pruned);
    }

    subsetTag.hasSubsetPoints = true;
    for (size_t s = 0; s < nPts; ++s) {
        if (needed[s]) subsetTag.subsetPoints.push_back(refMap.ids[s]);
    }
    std::reverse(indicesRev.begin(), indicesRev.end());
    out.activeIndices = std::move(indicesRev);
    out.model = compileModel(subsetTag, true);
    return out;
}

InverseResult runLocalInverse(const CompiledSubset& subset,
                              const std::vector<f64>& initialValues,
                              std::span<const InverseTarget> targets,
                              const InverseOptions& options) {
    const auto& cm = subset.model;
    const auto& indices = subset.activeIndices;
    std::vector<Vec3d> evalPts;
    std::vector<EvalRegionItem> scratchItems;
    if (targets.size() > std::vector<f64>{}.max_size() / 3u)
        return {.failure = "Morph residuals exceed addressable storage"};
    const size_t resLen = targets.size() * 3u;
    const size_t mAct = indices.size();
    const bool dual = mAct > resLen;
    const size_t n = std::min(mAct, resLen), width = std::max(mAct, resLen);
    ExpansionBudget budget{ExpansionBudget::available()};
    const auto take = [&](size_t count, u64 bytes) {
        return !count || (bytes <= budget.remaining / count && budget.take(count * bytes));
    };
    if (!take(initialValues.size(), 8u * sizeof(f64)) ||
        !take(resLen, 3u * sizeof(f64)) ||
        !take(cm.refMap.size(), sizeof(Vec3d)))
        return {.failure = "Morph solve exceeds available storage"};
    std::vector<f64> values = initialValues;

    auto gather = [&](std::vector<f64>& res, bool derivative) {
        res.resize(resLen);
        for (size_t ti = 0; ti < targets.size(); ++ti) {
            const u32 slot = subset.targetSlots[ti];
            const Vec3d target = derivative ? Vec3d{} : targets[ti].position;
            const Vec3d p = (slot < evalPts.size() && cm.inOut[slot]) ? evalPts[slot] : target;
            const Vec3d d = (p - target) * (targets[ti].weight * options.residualScale);
            res[ti * 3u + 0u] = d.x;
            res[ti * 3u + 1u] = d.y;
            res[ti * 3u + 2u] = d.z;
        }
    };
    auto evalResidual = [&](const std::vector<f64>& q, std::vector<f64>& res) {
        evaluateCompiled(cm, q, evalPts, scratchItems);
        gather(res, false);
    };
    auto dotVec = [](const std::vector<f64>& a, const std::vector<f64>& b) -> f64 {
        f64 s = 0.0;
        for (size_t i = 0; i < a.size(); ++i) s += a[i] * b[i];
        return s;
    };

    std::vector<f64> residual;
    evalResidual(values, residual);
    f64 cost = dotVec(residual, residual);

    if (!std::isfinite(cost)) return {.failure = "Morph residual exceeds numeric range"};
    if (indices.empty()) {
        return {std::move(values), 0u, std::sqrt(cost), false, 0u, false, 0u};
    }

    const f64 tolerance = options.tolerance, damping = options.damping;
    if (std::sqrt(cost) <= tolerance || !options.iterations)
        return {std::move(values), 0u, std::sqrt(cost), std::sqrt(cost) <= tolerance, static_cast<u32>(mAct)};
    u32 iterations = 0u;
    using Row = std::vector<f64>;
    if (!take(n, 2u * sizeof(Row) + (u64(width) + n + 1u) * sizeof(f64)))
        return {.failure = "Morph solve exceeds available storage"};
    std::vector<Row> jacobian(n), system(n);
    for (size_t a = 0; a < n; ++a) {
        jacobian[a].resize(width);
        system[a].resize(n + 1u);
    }
    Row qs, resTmp, stepVec(mAct), nextVals, candRes, y;

    // For a pure sparse Linear rig, J is constant and each authored delta
    // is the derivative. Reuse the same endpoint-to-handle links as evaluation.
    const bool linear = std::all_of(cm.morphs.begin(), cm.morphs.end(), [](const auto& m) {
        return !m.nativeCurves && (m.keys.empty() || (m.directDeltas && !m.deltas.empty()));
    });
    f64 maxColDot = 0.;
    for (; iterations < options.iterations && std::sqrt(cost) > tolerance; ++iterations) {
        if (!linear || !iterations) {
            maxColDot = 0.;
            if (linear) std::fill(evalPts.begin(), evalPts.end(), Vec3d{});
            else qs = values;
            for (size_t j = 0; j < mAct; ++j) {
                const u32 mi = indices[j];
                const auto& m = cm.morphs[mi];
                f64 invStep = 1.;
                if (linear) {
                    visitSparseTerms(cm, m, [&](u32 s, Vec3d d) { evalPts[s] = evalPts[s] + d; });
                    gather(resTmp, true);
                    visitSparseTerms(cm, m, [&](u32 s, Vec3d) { evalPts[s] = {}; });
                } else {
                    const f64 step = 1e-4 * std::max(1.0, m.maxVal - m.minVal);
                    qs[mi] += step;
                    evalResidual(qs, resTmp);
                    qs[mi] = values[mi];
                    invStep = 1. / step;
                }
                f64 cDot = 0.;
                for (size_t k = 0; k < resLen; ++k) {
                    const f64 v = linear ? resTmp[k] : (resTmp[k] - residual[k]) * invStep;
                    (dual ? jacobian[k][j] : jacobian[j][k]) = v;
                    cDot += v * v;
                }
                maxColDot = std::max(maxColDot, cDot);
            }
        }

        const f64 lambda = std::max(damping, maxColDot * 0.0001);
        if (!(lambda > 0.) || !std::isfinite(lambda)) break;
        // Solve the smaller damped least-squares system. With many channels
        // and few targets use x = z + J^T y, lambda z = -damping (q - q0),
        // (J J^T + lambda I)y = -r - J z. This keeps the original pose prior.
        if (dual) {
            for (size_t j = 0; j < mAct; ++j) {
                const u32 mi = indices[j];
                stepVec[j] = -(damping / lambda) * (values[mi] - initialValues[mi]);
            }
        }
        for (size_t a = 0; a < n; ++a) {
            for (size_t b = 0; b <= a; ++b)
                system[a][b] = system[b][a] = dotVec(jacobian[a], jacobian[b]) + (a == b ? lambda : 0.);
            if (dual) system[a][n] = -residual[a] - dotVec(jacobian[a], stepVec);
            else {
                const u32 mi = indices[a];
                system[a][n] = -dotVec(jacobian[a], residual) - damping * (values[mi] - initialValues[mi]);
            }
        }
        if (!solveLinearGJ(system, dual ? y : stepVec)) break;
        if (dual) for (size_t a = 0; a < n; ++a)
            for (size_t j = 0; j < mAct; ++j) stepVec[j] += jacobian[a][j] * y[a];

        f64 maxNormStep = 1e-9;
        for (size_t j = 0; j < mAct; ++j) {
            const u32 mi = indices[j];
            const f64 span = std::max(1e-9, cm.morphs[mi].maxVal - cm.morphs[mi].minVal);
            const f64 ns = std::abs(stepVec[j]) / span;
            if (ns > maxNormStep) maxNormStep = ns;
        }
        const f64 stepScale = std::min(1.0, 0.25 / maxNormStep);

        bool accepted = false;
        for (f64 alpha = 1.0; alpha >= 1.0 / 128.0; alpha *= 0.5) {
            nextVals = values;
            for (size_t j = 0; j < mAct; ++j) {
                const u32 mi = indices[j];
                const f64 lo = cm.morphs[mi].minVal;
                const f64 hi = cm.morphs[mi].maxVal;
                nextVals[mi] = std::max(lo, std::min(hi, nextVals[mi] + alpha * stepVec[j] * stepScale));
            }
            evalResidual(nextVals, candRes);
            const f64 c = dotVec(candRes, candRes);
            if (c < cost - 1e-12) {
                values = nextVals;
                residual = candRes;
                cost = c;
                accepted = true;
                break;
            }
        }
        if (!accepted) break;
    }

    const f64 err = std::sqrt(cost);
    return {std::move(values), iterations, err, err <= tolerance, static_cast<u32>(mAct), false, 0u};
}

// =============================================================================
// Skeleton Helpers (exact port of index.html `morph.importSkeleton` math)
// =============================================================================

std::array<f64, 16> mat4Identity() {
    return {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
}

std::array<f64, 16> mat4Mul(const std::array<f64, 16>& a, const std::array<f64, 16>& b) {
    std::array<f64, 16> o{};
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            o[col * 4 + row] =
                a[0 * 4 + row] * b[col * 4 + 0] +
                a[1 * 4 + row] * b[col * 4 + 1] +
                a[2 * 4 + row] * b[col * 4 + 2] +
                a[3 * 4 + row] * b[col * 4 + 3];
        }
    }
    return o;
}

bool mat4Finite(const std::array<f64, 16>& m) {
    for (f64 v : m) if (!std::isfinite(v)) return false;
    return true;
}


std::array<f64, 4> gltfQuatSlerp(std::array<f64, 4> a, std::array<f64, 4> b, f64 t) {
    f64 cosV = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    if (cosV < 0.0) {
        cosV = -cosV;
        b = {-b[0], -b[1], -b[2], -b[3]};
    }
    f64 s0 = 1.0 - t, s1 = t;
    if (1.0 - cosV > 1e-5) {
        const f64 th = std::acos(std::min(1.0, cosV));
        const f64 sn = std::sin(th);
        s0 = std::sin((1.0 - t) * th) / sn;
        s1 = std::sin(t * th) / sn;
    }
    return unit4({
        a[0] * s0 + b[0] * s1,
        a[1] * s0 + b[1] * s1,
        a[2] * s0 + b[2] * s1,
        a[3] * s0 + b[3] * s1,
    });
}

std::array<f64, 4> sampleGltfSampler(const SkeletonSampler& sp, f64 time, bool isQuat) {
    const size_t n = sp.times.size();
    const size_t c = std::min<size_t>(sp.comps, 4u);
    std::array<f64, 4> out = isQuat ? std::array<f64, 4>{0.0, 0.0, 0.0, 1.0} : std::array<f64, 4>{0.0, 0.0, 0.0, 0.0};
    if (n == 0u || c == 0u) return out;
    const bool cubic = (sp.interpolation == GltfSamplerInterp::CubicSpline);
    const size_t stride = cubic ? (c * 3u) : c;
    const size_t valOff = cubic ? c : 0u;
    auto readAt = [&](size_t idx) -> std::array<f64, 4> {
        std::array<f64, 4> r = isQuat ? std::array<f64, 4>{0.0, 0.0, 0.0, 1.0} : std::array<f64, 4>{0.0, 0.0, 0.0, 0.0};
        const size_t base = idx * stride + valOff;
        for (size_t k = 0; k < c && base + k < sp.values.size(); ++k) r[k] = sp.values[base + k];
        return r;
    };
    auto normIfQuat = [&](std::array<f64, 4> v) -> std::array<f64, 4> {
        return isQuat ? unit4(v) : v;
    };
    if (time <= sp.times[0] || n == 1u) return normIfQuat(readAt(0u));
    if (time >= sp.times[n - 1u])       return normIfQuat(readAt(n - 1u));
    size_t lo = 0u, hi = n - 1u;
    while (hi - lo > 1u) {
        const size_t mid = (lo + hi) >> 1u;
        if (sp.times[mid] <= time) lo = mid;
        else hi = mid;
    }
    if (sp.interpolation == GltfSamplerInterp::Step) return normIfQuat(readAt(lo));
    const f64 dt = sp.times[hi] - sp.times[lo];
    if (!(dt > 0)) return normIfQuat(readAt(lo));
    const f64 t = (time - sp.times[lo]) / dt;
    if (cubic) {
        const f64 t2 = t * t, t3 = t2 * t;
        const f64 h00 = 2.0 * t3 - 3.0 * t2 + 1.0;
        const f64 h10 = t3 - 2.0 * t2 + t;
        const f64 h01 = -2.0 * t3 + 3.0 * t2;
        const f64 h11 = t3 - t2;
        for (size_t k = 0; k < c; ++k) {
            const size_t oLo = lo * stride, oHi = hi * stride;
            const f64 v0 = (oLo + c + k < sp.values.size()) ? sp.values[oLo + c + k] : 0.0;
            const f64 b0 = ((oLo + 2u * c + k < sp.values.size()) ? sp.values[oLo + 2u * c + k] : 0.0) * dt;
            const f64 a1 = ((oHi + k < sp.values.size()) ? sp.values[oHi + k] : 0.0) * dt;
            const f64 v1 = (oHi + c + k < sp.values.size()) ? sp.values[oHi + c + k] : 0.0;
            out[k] = h00 * v0 + h10 * b0 + h01 * v1 + h11 * a1;
        }
        return normIfQuat(out);
    }
    const auto a = readAt(lo), b = readAt(hi);
    if (isQuat) return gltfQuatSlerp(a, b, t);
    for (size_t k = 0; k < c; ++k) out[k] = a[k] + (b[k] - a[k]) * t;
    return out;
}

// Resolve hierarchy and validate channel references once per clip, then
// update only animated components in the same storage at each sample.
struct SkeletonWorkspace {
    std::vector<SkeletonNode> nodes;
    std::vector<size_t> order;
    bool prepare(const SkeletonBakeInput& in) {
        const size_t n = in.nodes.size();
        if (in.meshNodeIndex < -1 || (in.meshNodeIndex >= 0 && size_t(in.meshNodeIndex) >= n))
            return false;
        std::vector<u8> state(n);
        std::vector<size_t> chain;
        order.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            size_t v = i;
            while (state[v] != 2) {
                if (state[v]) return false;
                state[v] = 1;
                chain.push_back(v);
                const i32 p = in.nodes[v].parent;
                if (p == -1) break;
                if (p < 0 || size_t(p) >= n) return false;
                v = size_t(p);
            }
            while (!chain.empty()) {
                state[chain.back()] = 2;
                order.push_back(chain.back());
                chain.pop_back();
            }
        }
        if (in.hasAnimation) for (const auto& ch : in.animation.channels) {
            if (ch.node < 0 || size_t(ch.node) >= n ||
                ch.sampler < 0 || size_t(ch.sampler) >= in.animation.samplers.size()) return false;
            const auto& sp = in.animation.samplers[ch.sampler];
            const u32 components = ch.path == GltfChannelPath::Rotation ? 4u : 3u;
            if (sp.comps != components || sp.times.empty() ||
                u64(sp.times.size()) * components * (sp.interpolation == GltfSamplerInterp::CubicSpline ? 3u : 1u)
                    != sp.values.size()) return false;
            f64 prev = -1;
            for (f64 t : sp.times) {
                if (!(t >= 0 && t > prev && std::isfinite(t))) return false;
                prev = t;
            }
        }
        nodes = in.nodes;
        return true;
    }
};

std::array<f64, 16> skeletonLocal(const SkeletonNode& nd) {
    if (nd.hasMatrix) return nd.matrix;
    const auto q = unit4(nd.r);
    const f64 x = q[0], y = q[1], z = q[2], w = q[3];
    std::array<f64, 16> m;
    m[0] = (1.0 - 2.0 * (y * y + z * z)) * nd.s.x;
    m[1] = (2.0 * (x * y + z * w))       * nd.s.x;
    m[2] = (2.0 * (x * z - y * w))       * nd.s.x;
    m[3] = 0.0;
    m[4] = (2.0 * (x * y - z * w))       * nd.s.y;
    m[5] = (1.0 - 2.0 * (x * x + z * z)) * nd.s.y;
    m[6] = (2.0 * (y * z + x * w))       * nd.s.y;
    m[7] = 0.0;
    m[8]  = (2.0 * (x * z + y * w))       * nd.s.z;
    m[9]  = (2.0 * (y * z - x * w))       * nd.s.z;
    m[10] = (1.0 - 2.0 * (x * x + y * y)) * nd.s.z;
    m[11] = 0.0;
    m[12] = nd.t.x;
    m[13] = nd.t.y;
    m[14] = nd.t.z;
    m[15] = 1.0;
    return m;
}

bool evaluateSkeletonMatrices(const SkeletonBakeInput& in, SkeletonWorkspace& work,
                              bool hasTime, f64 timeSec,
                              std::vector<std::array<f64, 16>>& outWorld,
                              std::vector<std::array<f64, 16>>& outJointMats) {
    const size_t nCount = in.nodes.size();
    if (in.hasAnimation && hasTime) {
        for (const auto& ch : in.animation.channels) {
            auto& nd = work.nodes[ch.node];
            nd.hasMatrix = false;
            const auto v = sampleGltfSampler(in.animation.samplers[ch.sampler], timeSec,
                                             ch.path == GltfChannelPath::Rotation);
            if (ch.path == GltfChannelPath::Translation)
                nd.t = {v[0] * in.units, v[1] * in.units, v[2] * in.units};
            else if (ch.path == GltfChannelPath::Rotation) nd.r = v;
            else nd.s = {v[0], v[1], v[2]};
        }
    }
    outWorld.resize(nCount);
    for (size_t v : work.order) {
        const auto& nd = work.nodes[v];
        auto local = skeletonLocal(nd);
        outWorld[v] = nd.parent < 0 ? local : mat4Mul(outWorld[nd.parent], local);
    }

    std::array<f64, 16> invMesh = mat4Identity();
    if (in.meshNodeIndex >= 0 && static_cast<size_t>(in.meshNodeIndex) < nCount) {
        const auto& wm = outWorld[static_cast<size_t>(in.meshNodeIndex)];
        Mat4d m{}, inv{};
        std::copy(wm.begin(), wm.end(), m.m);
        if (!mat4Finite(wm) || !Mat4d::tryInverseAffine(m, inv)) return false;
        std::copy_n(inv.m, 16, invMesh.begin());
    }

    const size_t jCount = in.skin.joints.size();
    outJointMats.resize(jCount);
    for (size_t j = 0; j < jCount; ++j) {
        const i32 ni = in.skin.joints[j];
        if (ni < 0 || static_cast<size_t>(ni) >= nCount) return false;
        const auto& jw = outWorld[static_cast<size_t>(ni)];
        const auto ibm = (j < in.skin.inverseBindMatrices.size()) ? in.skin.inverseBindMatrices[j] : mat4Identity();
        const auto jm = mat4Mul(invMesh, mat4Mul(jw, ibm));
        if (!mat4Finite(jm)) return false;
        outJointMats[j] = jm;
    }
    return true;
}

std::string formatCoordKey12(Vec3d p) {
    auto fmt = [](f64 v) -> std::string {
        if (v == 0.0) v = 0.0;
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.12g", v);
        return std::string(buf);
    };
    return fmt(p.x) + "," + fmt(p.y) + "," + fmt(p.z);
}

} // namespace

// =============================================================================
// Public API Implementations
// =============================================================================

std::string mathKeyFromRaw(std::string_view key) {
    if (key.starts_with("v:")) return std::string(key.substr(2));
    if (key.starts_with("ha:") || key.starts_with("hb:")) {
        return "h:" + std::string(key.substr(3)) + ":" + std::string(key.substr(0, 2));
    }
    if (key.starts_with("fi:")) return "f:" + std::string(key.substr(3)) + ":in";
    if (key.starts_with("fo:")) return "f:" + std::string(key.substr(3)) + ":out";
    return std::string(key);
}

std::string fieldKeyFromRaw(std::string_view key) {
    if (key.starts_with("v:")) return "point:" + std::string(key.substr(2));
    if (key.starts_with("ha:") || key.starts_with("hb:")) {
        return "handle:" + std::string(key.substr(3)) + ":" + std::string(key.substr(0, 2));
    }
    if (key.starts_with("fi:")) return "handle:free:" + std::string(key.substr(3)) + ":in";
    if (key.starts_with("fo:")) return "handle:free:" + std::string(key.substr(3)) + ":out";
    return "point:" + std::string(key);
}

PointMap extractPoints(const ReferenceData& data) {
    PointMap out{};
    out.reserve(data.vertices.size() + data.segments.size() * 2u + data.freeHandles.size() * 2u);
    for (const auto& [id, p] : data.vertices) {
        out.set(id, p);
    }
    for (const auto& e : data.segments) {
        const Vec3d* pa = out.find(e.a);
        const Vec3d* pb = out.find(e.b);
        if (pa) out.set("h:" + e.id + ":ha", *pa + e.ha);
        if (pb) out.set("h:" + e.id + ":hb", *pb + e.hb);
    }
    for (const auto& fh : data.freeHandles) {
        const Vec3d* pv = out.find(fh.vertexId);
        if (!pv) continue;
        if (fh.hasIn)  out.set("f:" + fh.vertexId + ":in",  *pv + fh.in);
        if (fh.hasOut) out.set("f:" + fh.vertexId + ":out", *pv + fh.out);
    }
    return out;
}

void putPoints(ReferenceData& data, const PointMap& p) {
    auto snapHandle = [](Vec3d control, Vec3d vertex) -> Vec3d {
        const Vec3d delta = control - vertex;
        const f64 maxMag = std::max({
            1.0,
            std::abs(control.x), std::abs(control.y), std::abs(control.z),
            std::abs(vertex.x),  std::abs(vertex.y),  std::abs(vertex.z),
        });
        const f64 eps = 32.0 * std::numeric_limits<f64>::epsilon() * maxMag;
        return (norm3(delta) <= eps) ? Vec3d{0.0, 0.0, 0.0} : delta;
    };
    std::unordered_map<std::string, Vec3d> vPos;
    vPos.reserve(data.vertices.size() * 2u);
    for (auto& [id, vp] : data.vertices) {
        if (const Vec3d* np = p.find(id)) vp = *np;
        vPos[id] = vp;
    }
    for (auto& e : data.segments) {
        if (const Vec3d* ha = p.find("h:" + e.id + ":ha")) {
            auto it = vPos.find(e.a);
            if (it != vPos.end()) e.ha = snapHandle(*ha, it->second);
        }
        if (const Vec3d* hb = p.find("h:" + e.id + ":hb")) {
            auto it = vPos.find(e.b);
            if (it != vPos.end()) e.hb = snapHandle(*hb, it->second);
        }
    }
    for (auto& fh : data.freeHandles) {
        auto it = vPos.find(fh.vertexId);
        if (it == vPos.end()) continue;
        if (fh.hasIn) {
            if (const Vec3d* fi = p.find("f:" + fh.vertexId + ":in")) fh.in = snapHandle(*fi, it->second);
        }
        if (fh.hasOut) {
            if (const Vec3d* fo = p.find("f:" + fh.vertexId + ":out")) fh.out = snapHandle(*fo, it->second);
        }
    }
}

std::array<f64, 4> axisAngleQuat(Vec3d axis, f64 degrees) {
    const Vec3d a = unit3(axis);
    const f64 h = degrees * kPiD / 360.0;
    const f64 sh = std::sin(h);
    return {a.x * sh, a.y * sh, a.z * sh, std::cos(h)};
}

Vec3d rotateByQuat(Vec3d p, const std::array<f64, 4>& q) {
    const Vec3d u{q[0], q[1], q[2]};
    const Vec3d v = cross(u, p) * 2.0;
    return p + v * q[3] + cross(u, v);
}

std::array<f64, 4> slerpQuat(std::array<f64, 4> a, std::array<f64, 4> b, f64 t) {
    f64 d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    if (d < 0.0) {
        b = {-b[0], -b[1], -b[2], -b[3]};
        d = -d;
    }
    if (d > 0.9995) {
        return unit4({
            a[0] + (b[0] - a[0]) * t,
            a[1] + (b[1] - a[1]) * t,
            a[2] + (b[2] - a[2]) * t,
            a[3] + (b[3] - a[3]) * t,
        });
    }
    const f64 h = std::acos(std::min(1.0, d));
    const f64 s = std::sin(h);
    const f64 wa = std::sin((1.0 - t) * h) / s;
    const f64 wb = std::sin(t * h) / s;
    return {
        a[0] * wa + b[0] * wb,
        a[1] * wa + b[1] * wb,
        a[2] * wa + b[2] * wb,
        a[3] * wa + b[3] * wb,
    };
}

std::array<f64, 9> polarRotation3x3ColMajor(const f64 m[16]) {
    f64 r00 = m[0], r10 = m[1], r20 = m[2];
    f64 r01 = m[4], r11 = m[5], r21 = m[6];
    f64 r02 = m[8], r12 = m[9], r22 = m[10];
    const f64 det = r00 * (r11 * r22 - r12 * r21)
                  - r01 * (r10 * r22 - r12 * r20)
                  + r02 * (r10 * r21 - r11 * r20);
    if (!std::isfinite(det) || std::abs(det) < 1e-10) {
        return {1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
    }
    if (det < 0.0) {
        r00 = -r00; r10 = -r10; r20 = -r20;
        r01 = -r01; r11 = -r11; r21 = -r21;
        r02 = -r02; r12 = -r12; r22 = -r22;
    }
    for (int it = 0; it < 6; ++it) {
        const f64 c00 = r11 * r22 - r12 * r21, c01 = r12 * r20 - r10 * r22, c02 = r10 * r21 - r11 * r20;
        const f64 c10 = r02 * r21 - r01 * r22, c11 = r00 * r22 - r02 * r20, c12 = r01 * r20 - r00 * r21;
        const f64 c20 = r01 * r12 - r02 * r11, c21 = r02 * r10 - r00 * r12, c22 = r00 * r11 - r01 * r10;
        const f64 d = r00 * c00 + r01 * c01 + r02 * c02;
        if (!std::isfinite(d) || std::abs(d) < 1e-12) break;
        const f64 inv = 0.5 / d;
        r00 = 0.5 * r00 + c00 * inv; r01 = 0.5 * r01 + c01 * inv; r02 = 0.5 * r02 + c02 * inv;
        r10 = 0.5 * r10 + c10 * inv; r11 = 0.5 * r11 + c11 * inv; r12 = 0.5 * r12 + c12 * inv;
        r20 = 0.5 * r20 + c20 * inv; r21 = 0.5 * r21 + c21 * inv; r22 = 0.5 * r22 + c22 * inv;
    }
    return {r00, r10, r20, r01, r11, r21, r02, r12, r22};
}

bool computeAnchor(const PointMap& p, Vec3d center,
                   std::span<const std::string> preferred,
                   MorphAnchor& outAnchor, std::string* outError) {
    outAnchor = {};
    std::vector<u32> slots;
    slots.reserve(preferred.size() + p.size());
    std::vector<u8> seen(p.size(), 0u);
    for (const auto& pid : preferred) {
        auto it = p.lookup.find(pid);
        if (it != p.lookup.end() && !seen[it->second]) {
            seen[it->second] = 1u;
            slots.push_back(it->second);
        }
    }
    for (u32 i = 0; i < p.size(); ++i) {
        if (!seen[i]) {
            seen[i] = 1u;
            slots.push_back(i);
        }
    }
    if (slots.empty()) {
        if (outError) *outError = "Morph needs control points";
        return false;
    }
    std::stable_sort(slots.begin(), slots.end(), [&](u32 a, u32 b) {
        return norm3(p.pts[a] - center) < norm3(p.pts[b] - center);
    });

    const u32 sa = slots[0];
    const Vec3d pa = p.pts[sa];
    u32 sb = sa;
    for (u32 s : slots) {
        if (norm3(p.pts[s] - pa) > 1e-8) { sb = s; break; }
    }
    const Vec3d pb = p.pts[sb];
    const Vec3d ab = pb - pa;
    u32 sc = sb;
    for (u32 s : slots) {
        if (norm3(cross(ab, p.pts[s] - pa)) > 1e-8) { sc = s; break; }
    }
    const Vec3d pc = p.pts[sc];
    const Vec3d abc = cross(ab, pc - pa);
    u32 sd = kInvalidU32;
    for (u32 s : slots) {
        if (std::abs(dot(p.pts[s] - pa, abc)) > 1e-8) { sd = s; break; }
    }

    std::vector<u32> basisSlots{sa, sb, sc};
    if (sd != kInvalidU32) basisSlots.push_back(sd);

    const size_t dim = basisSlots.size() - 1u;
    std::vector<Vec3d> v(dim);
    for (size_t k = 0; k < dim; ++k) v[k] = p.pts[basisSlots[k + 1u]] - pa;
    const Vec3d rhs = center - pa;

    std::vector<std::vector<f64>> M(dim, std::vector<f64>(dim + 1u, 0.0));
    for (size_t i = 0; i < dim; ++i) {
        for (size_t j = 0; j < dim; ++j) M[i][j] = dot(v[i], v[j]);
        M[i][dim] = dot(v[i], rhs);
    }
    std::vector<f64> coeff;
    if (solveLinearGJ(M, coeff)) {
        outAnchor.ids.reserve(basisSlots.size());
        outAnchor.w.reserve(basisSlots.size());
        f64 sum = 0.0;
        for (f64 c : coeff) sum += c;
        outAnchor.ids.push_back(p.ids[sa]);
        outAnchor.w.push_back(1.0 - sum);
        for (size_t k = 0; k < dim; ++k) {
            outAnchor.ids.push_back(p.ids[basisSlots[k + 1u]]);
            outAnchor.w.push_back(coeff[k]);
        }
        outAnchor.hasOffset = false;
        return true;
    }

    const f64 len = norm3(ab);
    if (len > 1e-8) {
        const f64 k = dot(rhs, ab) / (len * len);
        const Vec3d residual = rhs - ab * k;
        outAnchor.ids = {p.ids[sa], p.ids[sb]};
        outAnchor.w   = {1.0 - k, k};
        outAnchor.hasOffset = true;
        outAnchor.offset = residual * (1.0 / len);
        return true;
    }

    outAnchor.ids = {p.ids[sa]};
    outAnchor.w   = {1.0};
    outAnchor.hasOffset = true;
    outAnchor.offset = rhs;
    return true;
}

Vec3d evalAnchorPoint(const MorphAnchor& a, const PointMap& p) {
    Vec3d out{0.0, 0.0, 0.0};
    const size_t n = std::min(a.ids.size(), a.w.size());
    for (size_t i = 0; i < n; ++i) {
        if (const Vec3d* pt = p.find(a.ids[i])) out = out + (*pt) * a.w[i];
    }
    if (a.hasOffset) {
        f64 scale = 1.0;
        if (a.ids.size() > 1u) {
            const Vec3d* p0 = p.find(a.ids[0]);
            const Vec3d* p1 = p.find(a.ids[1]);
            if (p0 && p1) scale = norm3(*p1 - *p0);
        }
        out = out + a.offset * scale;
    }
    return out;
}

bool computeFrame(const PointMap& p, Vec3d center,
                  std::span<const std::string> excluded,
                  std::span<const std::string> allIdsOverride,
                  MorphFrame& outFrame, std::string* outError) {
    outFrame = {};
    std::vector<u32> ids;
    if (!allIdsOverride.empty()) {
        ids.reserve(allIdsOverride.size());
        for (const auto& id : allIdsOverride) {
            auto it = p.lookup.find(id);
            if (it != p.lookup.end()) ids.push_back(it->second);
        }
    } else {
        ids.reserve(p.size());
        for (u32 i = 0; i < p.size(); ++i) {
            if (!isHandlePointId(p.ids[i])) ids.push_back(i);
        }
    }
    std::vector<u8> exclMask(p.size(), 0u);
    for (const auto& ex : excluded) {
        auto it = p.lookup.find(ex);
        if (it != p.lookup.end()) exclMask[it->second] = 1u;
    }
    std::vector<u32> outside;
    outside.reserve(ids.size());
    for (u32 s : ids) if (!exclMask[s]) outside.push_back(s);
    std::vector<u32> pool = (outside.size() >= 3u) ? std::move(outside) : std::move(ids);
    if (pool.empty()) {
        if (outError) *outError = "Morph needs control points";
        return false;
    }
    std::stable_sort(pool.begin(), pool.end(), [&](u32 a, u32 b) {
        return norm3(p.pts[a] - center) < norm3(p.pts[b] - center);
    });
    const u32 sa = pool[0];
    const Vec3d pa = p.pts[sa];
    u32 sb = sa;
    for (u32 s : pool) {
        if (norm3(p.pts[s] - pa) > 1e-7) { sb = s; break; }
    }
    const Vec3d ab = p.pts[sb] - pa;
    u32 sc = sb;
    for (u32 s : pool) {
        if (norm3(cross(ab, p.pts[s] - pa)) > 1e-7) { sc = s; break; }
    }
    if (!computeAnchor(p, center, {}, outFrame.anchor, outError)) return false;
    outFrame.axes = {p.ids[sa], p.ids[sb], p.ids[sc]};
    return true;
}

MorphBasis computeBasis(const MorphFrame& f, const PointMap& p) {
    MorphBasis b{};
    const Vec3d* pa = p.find(f.axes[0]);
    const Vec3d* pb = p.find(f.axes[1]);
    const Vec3d* pc = p.find(f.axes[2]);
    if (!pa || !pb || !pc) return b;
    const Vec3d ab = *pb - *pa;
    const f64 rawLen = norm3(ab);
    Vec3d x = unit3(ab);
    if (norm3(x) < 0.5) x = {1.0, 0.0, 0.0};
    Vec3d z = unit3(cross(x, *pc - *pa));
    if (norm3(z) < 0.5) {
        z = unit3(cross(x, std::abs(x.y) < 0.9 ? Vec3d{0.0, 1.0, 0.0} : Vec3d{0.0, 0.0, 1.0}));
    }
    b.o = evalAnchorPoint(f.anchor, p);
    b.x = x;
    b.y = cross(z, x);
    b.z = z;
    b.length = std::max(1e-9, rawLen);
    return b;
}

Vec3d toLocalBasis(Vec3d v, const MorphBasis& b) {
    return {dot(v, b.x), dot(v, b.y), dot(v, b.z)};
}

Vec3d toWorldBasis(Vec3d v, const MorphBasis& b) {
    return b.x * v.x + b.y * v.y + b.z * v.z;
}

bool buildRegion(const PointMap& p,
                 std::span<const std::string> rawIds,
                 const RegionTransformInput& transform,
                 std::span<const std::string> allIdsOverride,
                 MorphRegion& outRegion, std::string* outError) {
    outRegion = {};
    std::vector<std::string> ids;
    ids.reserve(rawIds.size());
    std::unordered_set<std::string> seen;
    for (const auto& id : rawIds) {
        if (p.contains(id) && seen.insert(id).second) ids.push_back(id);
    }
    if (ids.empty()) {
        if (outError) *outError = "Empty Morph selection";
        return false;
    }
    const Vec3d center = transform.hasCenter ? transform.center : *p.find(ids[0]);
    MorphFrame f{};
    if (!computeFrame(p, center, ids, allIdsOverride, f, outError)) return false;
    const MorphBasis b = computeBasis(f, p);
    const Vec3d localAxis = toLocalBasis(transform.axis, b);
    outRegion.ids = std::move(ids);
    outRegion.supportKey = joinSupportIds(outRegion.ids);
    outRegion.frame = std::move(f);
    outRegion.referenceFrame = transform.referenceFrame;
    outRegion.r = axisAngleQuat(localAxis, transform.angleDeg);
    outRegion.t = toLocalBasis(transform.position, b) * (1.0 / b.length);
    outRegion.s = transform.scale;
    return true;
}

RigidFitResult fitRigid(const PointMap& p, const PointMap& target,
                        std::span<const std::string> ids) {
    RigidFitResult res{};
    if (ids.empty()) return res;

    Vec3d a{0.0, 0.0, 0.0}, b{0.0, 0.0, 0.0};
    for (const auto& id : ids) {
        if (const Vec3d* pa = p.find(id))      a = a + *pa;
        if (const Vec3d* pb = target.find(id)) b = b + *pb;
    }
    const f64 invN = 1.0 / static_cast<f64>(ids.size());
    a = a * invN;
    b = b * invN;

    f64 S[3][3] = {};
    for (const auto& id : ids) {
        const Vec3d* pa = p.find(id);
        const Vec3d* pb = target.find(id);
        if (!pa || !pb) continue;
        const Vec3d x = *pa - a;
        const Vec3d y = *pb - b;
        const f64 xv[3] = {x.x, x.y, x.z};
        const f64 yv[3] = {y.x, y.y, y.z};
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) S[i][j] += xv[i] * yv[j];
        }
    }

    const f64 xx = S[0][0], xy = S[0][1], xz = S[0][2];
    const f64 yx = S[1][0], yy = S[1][1], yz = S[1][2];
    const f64 zx = S[2][0], zy = S[2][1], zz = S[2][2];

    f64 N[4][4] = {
        {xx + yy + zz, yz - zy,        zx - xz,        xy - yx},
        {yz - zy,      xx - yy - zz,   xy + yx,        zx + xz},
        {zx - xz,      xy + yx,       -xx + yy - zz,   yz + zy},
        {xy - yx,      zx + xz,        yz + zy,       -xx - yy + zz},
    };
    f64 V[4][4] = {
        {1,0,0,0}, {0,1,0,0}, {0,0,1,0}, {0,0,0,1}
    };

    for (int k = 0; k < 48; ++k) {
        int u = 0, v = 1;
        for (int i = 0; i < 4; ++i) {
            for (int j = i + 1; j < 4; ++j) {
                if (std::abs(N[i][j]) > std::abs(N[u][v])) { u = i; v = j; }
            }
        }
        if (std::abs(N[u][v]) < 1e-12) break;
        const f64 t = 0.5 * std::atan2(2.0 * N[u][v], N[v][v] - N[u][u]);
        const f64 c = std::cos(t), s = std::sin(t);
        for (int i = 0; i < 4; ++i) {
            const f64 x = N[i][u], y = N[i][v];
            N[i][u] = c * x - s * y;
            N[i][v] = s * x + c * y;
            const f64 va = V[i][u], vb = V[i][v];
            V[i][u] = c * va - s * vb;
            V[i][v] = s * va + c * vb;
        }
        for (int i = 0; i < 4; ++i) {
            const f64 x = N[u][i], y = N[v][i];
            N[u][i] = c * x - s * y;
            N[v][i] = s * x + c * y;
        }
    }

    int bestK = 0;
    for (int i = 1; i < 4; ++i) if (N[i][i] > N[bestK][bestK]) bestK = i;
    const std::array<f64, 4> q{V[1][bestK], V[2][bestK], V[3][bestK], V[0][bestK]};

    f64 error = 0.0;
    for (const auto& id : ids) {
        const Vec3d* pa = p.find(id);
        const Vec3d* pb = target.find(id);
        if (!pa || !pb) continue;
        const f64 d = norm3((b + rotateByQuat(*pa - a, q)) - *pb);
        if (d > error) error = d;
    }
    res.center = a;
    res.rotation = q;
    res.translation = b - a;
    res.error = error;
    return res;
}

bool capturePoseKey(const ReferenceData& reference,
                    const PointMap& target,
                    f64 q,
                    MorphKey& outKey,
                    std::string* outError) {
    outKey = {};
    outKey.q = q;
    const PointMap ref = extractPoints(reference);
    std::vector<std::string> allIds;
    allIds.reserve(ref.size());
    f64 maxNorm = 1e-7;
    for (size_t i = 0; i < ref.size(); ++i) {
        if (!isHandlePointId(ref.ids[i])) allIds.push_back(ref.ids[i]);
        const f64 d = norm3(ref.pts[i]);
        if (d > maxNorm) maxNorm = d;
    }
    const f64 eps = maxNorm * 1e-7;

    std::vector<u32> movedSlots;
    std::vector<u8> movedMask(ref.size(), 0u);
    std::vector<u8> todoMask(ref.size(), 0u);
    for (u32 i = 0; i < ref.size(); ++i) {
        const Vec3d* tp = target.find(ref.ids[i]);
        if (tp && norm3(ref.pts[i] - *tp) > eps) {
            movedSlots.push_back(i);
            movedMask[i] = 1u;
            todoMask[i] = 1u;
        }
    }

    // Collect stationary non-handle controls so multi-component poses never anchor
    // one rigid component's basis on another component that moves in the same key.
    std::vector<std::string> stationaryIds;
    std::vector<u32> stationarySlots;
    stationaryIds.reserve(ref.size());
    stationarySlots.reserve(ref.size());
    for (u32 i = 0; i < ref.size(); ++i) {
        if (!movedMask[i] && !isHandlePointId(ref.ids[i])) {
            stationaryIds.push_back(ref.ids[i]);
            stationarySlots.push_back(i);
        }
    }
    bool hasNonCollinearStationary = false;
    if (stationarySlots.size() >= 3u) {
        const Vec3d pa = ref.pts[stationarySlots[0]];
        u32 sb = stationarySlots[0];
        for (u32 s : stationarySlots) {
            if (norm3(ref.pts[s] - pa) > 1e-7) { sb = s; break; }
        }
        if (sb != stationarySlots[0]) {
            const Vec3d ab = ref.pts[sb] - pa;
            for (u32 s : stationarySlots) {
                if (norm3(cross(ab, ref.pts[s] - pa)) > 1e-7) {
                    hasNonCollinearStationary = true;
                    break;
                }
            }
        }
    }

    const AdjacencyGraph adj = buildAdjacency(reference, ref);
    size_t scanIdx = 0u;
    while (true) {
        while (scanIdx < movedSlots.size() && !todoMask[movedSlots[scanIdx]]) ++scanIdx;
        if (scanIdx >= movedSlots.size()) break;
        const u32 first = movedSlots[scanIdx++];
        todoMask[first] = 0u;
        std::vector<u32> compSlots{first};
        for (size_t i = 0; i < compSlots.size(); ++i) {
            for (u32 nb : adj.adj[compSlots[i]]) {
                if (todoMask[nb]) {
                    todoMask[nb] = 0u;
                    compSlots.push_back(nb);
                }
            }
        }
        std::vector<std::string> compIds;
        compIds.reserve(compSlots.size());
        for (u32 s : compSlots) compIds.push_back(ref.ids[s]);

        const RigidFitResult f = fitRigid(ref, target, compIds);
        if (f.error < eps * 5.0) {
            RegionTransformInput tr{};
            tr.hasCenter = true;
            tr.center = f.center;
            tr.position = f.translation;
            MorphRegion r{};
            const bool hasOtherMoved = (compSlots.size() < movedSlots.size());
            if (hasOtherMoved && hasNonCollinearStationary) {
                std::vector<u8> inComp(ref.size(), 0u);
                for (u32 s : compSlots) inComp[s] = 1u;
                PointMap safeRef{};
                safeRef.reserve(ref.size());
                for (u32 i = 0; i < ref.size(); ++i) {
                    if (!movedMask[i] || inComp[i]) safeRef.set(ref.ids[i], ref.pts[i]);
                }
                if (!buildRegion(safeRef, compIds, tr, stationaryIds, r, outError)) return false;
            } else {
                if (hasOtherMoved) tr.referenceFrame = true;
                if (!buildRegion(ref, compIds, tr, allIds, r, outError)) return false;
            }
            const MorphBasis b = computeBasis(r.frame, ref);
            const Vec3d axisLocal = toLocalBasis({f.rotation[0], f.rotation[1], f.rotation[2]}, b);
            r.r = {axisLocal.x, axisLocal.y, axisLocal.z, f.rotation[3]};
            outKey.regions.push_back(std::move(r));
        } else {
            for (const auto& id : compIds) {
                const Vec3d* rp = ref.find(id);
                const Vec3d* tp = target.find(id);
                if (!rp || !tp) continue;
                RegionTransformInput tr{};
                tr.hasCenter = true;
                tr.center = *rp;
                tr.position = *tp - *rp;
                tr.referenceFrame = true;
                MorphRegion r{};
                std::array<std::string, 1> one{id};
                if (!buildRegion(ref, one, tr, allIds, r, outError)) return false;
                outKey.regions.push_back(std::move(r));
            }
        }
    }
    return true;
}

void adaptModel(MorphModel& model, const ReferenceData& next) {
    const PointMap old = extractPoints(model.reference);
    const PointMap fresh = extractPoints(next);
    if (fresh.empty()) {
        for (auto& m : model.morphs) {
            for (auto& k : m.keys) k.regions.clear();
        }
        model.reference = next;
        return;
    }

    const AdjacencyGraph adj = buildAdjacency(next, fresh);
    std::vector<u32> newSlots;
    for (u32 i = 0; i < fresh.size(); ++i) {
        if (!old.contains(fresh.ids[i])) newSlots.push_back(i);
    }

    for (auto& m : model.morphs) {
        for (auto& k : m.keys) {
            for (auto& r : k.regions) {
                std::unordered_set<std::string> original(r.ids.begin(), r.ids.end());
                for (u32 newSlot : newSlots) {
                    std::unordered_set<u32> visited;
                    visited.insert(newSlot);
                    std::vector<u32> queue{newSlot};
                    std::vector<std::string> oldNeighbors;
                    for (size_t i = 0; i < queue.size() && i < 32u; ++i) {
                        for (u32 nb : adj.adj[queue[i]]) {
                            if (!visited.insert(nb).second) continue;
                            if (old.contains(fresh.ids[nb])) oldNeighbors.push_back(fresh.ids[nb]);
                            else queue.push_back(nb);
                        }
                    }
                    if (!oldNeighbors.empty()) {
                        bool allInOrig = true;
                        for (const auto& onb : oldNeighbors) {
                            if (original.find(onb) == original.end()) { allInOrig = false; break; }
                        }
                        if (allInOrig) r.ids.push_back(fresh.ids[newSlot]);
                    }
                }

                std::vector<std::string> surviving;
                surviving.reserve(r.ids.size());
                for (const auto& id : r.ids) {
                    if (fresh.contains(id)) surviving.push_back(id);
                }
                r.ids = std::move(surviving);
                r.supportKey = joinSupportIds(r.ids);

                bool frameBroken = false;
                for (const auto& ax : r.frame.axes) {
                    if (!fresh.contains(ax)) { frameBroken = true; break; }
                }
                if (!frameBroken) {
                    for (const auto& an : r.frame.anchor.ids) {
                        if (!fresh.contains(an)) { frameBroken = true; break; }
                    }
                }
                if (frameBroken) {
                    const MorphBasis bOld = computeBasis(r.frame, old);
                    const Vec3d center = evalAnchorPoint(r.frame.anchor, old);
                    MorphFrame nf{};
                    if (computeFrame(fresh, center, r.ids, {}, nf)) {
                        r.frame = std::move(nf);
                        const MorphBasis bNew = computeBasis(r.frame, fresh);
                        const Vec3d rAxis = toLocalBasis(toWorldBasis({r.r[0], r.r[1], r.r[2]}, bOld), bNew);
                        r.r = {rAxis.x, rAxis.y, rAxis.z, r.r[3]};
                        r.t = toLocalBasis(toWorldBasis(r.t * bOld.length, bOld), bNew) * (1.0 / bNew.length);
                    }
                }
            }
            k.regions.erase(
                std::remove_if(k.regions.begin(), k.regions.end(),
                               [](const MorphRegion& r) { return r.ids.empty(); }),
                k.regions.end());
        }
    }
    model.reference = next;
}

AdaptPolygonResult adaptPolygonModel(const MorphModel& beforeModel,
                                     std::span<const std::string> beforeVertexIds,
                                     std::span<const f32> positions,
                                     std::span<const u32> indices) {
    AdaptPolygonResult out{};
    const size_t vCount = positions.size() / 3u;
    std::unordered_map<std::string, std::string> coordToOldId;
    std::unordered_set<std::string> oldVertSet;
    coordToOldId.reserve(beforeModel.reference.vertices.size() * 2u);
    oldVertSet.reserve(beforeModel.reference.vertices.size() * 2u);
    for (const auto& [id, p] : beforeModel.reference.vertices) {
        oldVertSet.insert(id);
        coordToOldId.try_emplace(formatCoordKey12(p), id);
    }

    out.vertexIds.reserve(vCount);
    out.nextReference.vertices.reserve(vCount);
    std::unordered_set<std::string> usedIds;
    usedIds.reserve(vCount * 2u);

    const bool sameCount = (beforeVertexIds.size() == vCount);
    for (size_t i = 0; i < vCount; ++i) {
        const Vec3d pt{
            static_cast<f64>(positions[i * 3u + 0u]),
            static_cast<f64>(positions[i * 3u + 1u]),
            static_cast<f64>(positions[i * 3u + 2u]),
        };
        std::string id;
        if (sameCount) {
            id = beforeVertexIds[i];
        } else {
            auto it = coordToOldId.find(formatCoordKey12(pt));
            if (it != coordToOldId.end() && usedIds.find(it->second) == usedIds.end()) {
                id = it->second;
            }
        }
        if (id.empty()) {
            id = "p" + std::to_string(i);
            while (usedIds.find(id) != usedIds.end() || oldVertSet.find(id) != oldVertSet.end()) {
                id.push_back('n');
            }
        }
        usedIds.insert(id);
        out.vertexIds.push_back(id);
        out.nextReference.vertices.emplace_back(id, pt);
    }

    std::unordered_set<std::string> seenEdges;
    seenEdges.reserve(indices.size());
    for (size_t i = 0; i + 2u < indices.size(); i += 3u) {
        for (size_t k = 0; k < 3u; ++k) {
            const u32 ia = indices[i + k];
            const u32 ib = indices[i + ((k + 1u) % 3u)];
            if (ia >= vCount || ib >= vCount || ia == ib) continue;
            const std::string& sa = out.vertexIds[ia];
            const std::string& sb = out.vertexIds[ib];
            const std::string key = (sa < sb) ? (sa + ":" + sb) : (sb + ":" + sa);
            if (seenEdges.insert(key).second) {
                out.nextReference.segments.push_back({key, sa, sb, {0.0, 0.0, 0.0}, {0.0, 0.0, 0.0}});
            }
        }
    }

    MorphModel adapted = beforeModel;
    adaptModel(adapted, out.nextReference);
    // Filter direct linear deltas to surviving vertex IDs
    for (auto& m : adapted.morphs) {
        if (m.directDeltas && !m.deltas.empty()) {
            std::vector<std::pair<std::string, Vec3d>> kept;
            kept.reserve(m.deltas.size());
            for (const auto& [k, d] : m.deltas) {
                if (usedIds.find(k) != usedIds.end()) kept.emplace_back(k, d);
            }
            m.deltas = std::move(kept);
        }
    }
    out.morphs = std::move(adapted.morphs);
    return out;
}

PoseTracksResult buildPoseTracks(const ReferenceData& reference, const MorphChannel& channel) {
    PoseTracksResult result{};

    auto extractDataFields = [](const ReferenceData& data) {
        std::vector<std::pair<std::string, Vec3d>> out;
        out.reserve(data.vertices.size() + data.segments.size() * 2u + data.freeHandles.size() * 2u);
        for (const auto& [id, p] : data.vertices) {
            out.emplace_back("point:" + id, p);
        }
        for (const auto& s : data.segments) {
            out.emplace_back("handle:" + s.id + ":ha", s.ha);
            out.emplace_back("handle:" + s.id + ":hb", s.hb);
        }
        for (const auto& fh : data.freeHandles) {
            if (fh.hasIn)  out.emplace_back("handle:free:" + fh.vertexId + ":in",  fh.in);
            if (fh.hasOut) out.emplace_back("handle:free:" + fh.vertexId + ":out", fh.out);
        }
        return out;
    };

    const auto baseFields = extractDataFields(reference);
    const f64 span = channel.maxVal - channel.minVal;

    // Single non-native pose model for evaluating posed keys at any q
    MorphModel singleModel{};
    singleModel.reference = reference;
    MorphChannel nonNative = channel;
    nonNative.nativeCurves = false;
    singleModel.morphs.push_back(std::move(nonNative));
    const CompiledModel compiledSingle = compileModel(singleModel, false);
    std::vector<Vec3d> tmpPts;
    std::vector<EvalRegionItem> tmpItems;

    auto evalFieldsAtQ = [&](f64 q) -> std::unordered_map<std::string, Vec3d> {
        const f64 qArr[1] = {q};
        evaluateCompiled(compiledSingle, qArr, tmpPts, tmpItems);
        PointMap pm = compiledSingle.refMap;
        pm.pts = tmpPts;
        ReferenceData posedRef = reference;
        putPoints(posedRef, pm);
        const auto pf = extractDataFields(posedRef);
        std::unordered_map<std::string, Vec3d> map;
        map.reserve(pf.size() * 2u);
        for (const auto& [k, v] : pf) map.emplace(k, v);
        return map;
    };

    // Insertion-ordered pose frame cache
    std::vector<i32> poseFramesOrder;
    std::unordered_map<i32, std::unordered_map<std::string, Vec3d>> posesByFrame;
    for (const auto& k : channel.keys) {
        const i32 f = (std::abs(span) > 1e-18) ? jsRoundToI32((k.q - channel.minVal) / span * 100.0) : 0;
        if (posesByFrame.find(f) == posesByFrame.end()) poseFramesOrder.push_back(f);
        posesByFrame[f] = evalFieldsAtQ(k.q);
    }

    std::unordered_map<std::string, const MorphCurveMetaEntry*> metaLookup;
    metaLookup.reserve(channel.curveMeta.size() * 2u);
    for (const auto& entry : channel.curveMeta) {
        metaLookup.emplace(entry.path, &entry);
    }

    std::unordered_set<std::string> animatedPaths;
    result.tracks.reserve(baseFields.size());
    for (const auto& [path, base] : baseFields) {
        PoseCurveTrack tr{};
        tr.path = path;
        tr.base = base;

        auto mit = metaLookup.find(path);
        const MorphCurveMetaEntry* metaEntry = (mit != metaLookup.end()) ? mit->second : nullptr;

        if (metaEntry) {
            std::unordered_map<i32, size_t> frameIdx;
            tr.keys.reserve(metaEntry->keys.size());
            for (const auto& mk : metaEntry->keys) {
                const i32 f = mk.frame;
                auto pit = posesByFrame.find(f);
                if (pit == posesByFrame.end()) {
                    const f64 q = channel.minVal + (static_cast<f64>(f) / 100.0) * span;
                    pit = posesByFrame.emplace(f, evalFieldsAtQ(q)).first;
                }
                auto vit = pit->second.find(path);
                const Vec3d val = (vit != pit->second.end()) ? vit->second : base;

                PoseCurveKey pk{};
                pk.frame = f;
                pk.v = val;
                if (mk.hasAxes) pk.axes = mk.axes;
                if (mk.hasInterp) pk.interpSoft = mk.interpSoft;
                if (mk.hasModes) pk.modesSoft = mk.modesSoft;
                if (mk.hasAuto) pk.autoFlags = mk.autoFlags;
                pk.tinMask  = mk.hasTin  ? mk.tinMask  : 0u;
                pk.tin      = mk.tin;
                pk.toutMask = mk.hasTout ? mk.toutMask : 0u;
                pk.tout     = mk.tout;
                pk.hinMask  = mk.hasHin  ? mk.hinMask  : 0u;
                pk.hin      = mk.hin;
                pk.houtMask = mk.hasHout ? mk.houtMask : 0u;
                pk.hout     = mk.hout;
                // Store whether key explicitly had tin/tout/hin/hout by using high bit 0x80 temporarily
                if (mk.hasTin)  pk.tinMask  |= 0x80u;
                if (mk.hasTout) pk.toutMask |= 0x80u;
                if (mk.hasHin)  pk.hinMask  |= 0x80u;
                if (mk.hasHout) pk.houtMask |= 0x80u;

                auto [fit, inserted] = frameIdx.emplace(f, tr.keys.size());
                if (inserted) tr.keys.push_back(std::move(pk));
                else tr.keys[fit->second] = std::move(pk);
            }
        } else {
            tr.keys.reserve(poseFramesOrder.size());
            for (i32 f : poseFramesOrder) {
                auto pit = posesByFrame.find(f);
                auto vit = pit->second.find(path);
                const Vec3d val = (vit != pit->second.end()) ? vit->second : base;
                PoseCurveKey pk{};
                pk.frame = f;
                pk.v = val;
                pk.tinMask = 0u;
                pk.toutMask = 0u;
                pk.hinMask = 0u;
                pk.houtMask = 0u;
                tr.keys.push_back(std::move(pk));
            }
        }

        std::sort(tr.keys.begin(), tr.keys.end(), [](const PoseCurveKey& a, const PoseCurveKey& b) {
            return a.frame < b.frame;
        });

        for (size_t i = 0; i < tr.keys.size(); ++i) {
            auto& k = tr.keys[i];
            const f64 f = static_cast<f64>(k.frame);
            const bool hasPrev = (i > 0u);
            const bool hasNext = (i + 1u < tr.keys.size());
            const f64 a = hasPrev ? static_cast<f64>(tr.keys[i - 1u].frame) : f;
            const f64 b = hasNext ? static_cast<f64>(tr.keys[i + 1u].frame) : f;
            const f64 tin  = (f - a) / 3.0;
            const f64 tout = (b - f) / 3.0;
            Vec3d slope{0.0, 0.0, 0.0};
            if (hasPrev && hasNext && (b - a) != 0.0) {
                slope = (tr.keys[i + 1u].v - tr.keys[i - 1u].v) * (1.0 / (b - a));
            }
            if ((k.tinMask & 0x80u) == 0u) {
                k.tin = {tin, tin, tin};
                k.tinMask = 7u;
            } else {
                k.tinMask &= 7u;
            }
            if ((k.toutMask & 0x80u) == 0u) {
                k.tout = {tout, tout, tout};
                k.toutMask = 7u;
            } else {
                k.toutMask &= 7u;
            }
            if ((k.hinMask & 0x80u) == 0u) {
                k.hin = {-slope.x * tin, -slope.y * tin, -slope.z * tin};
                k.hinMask = 7u;
            } else {
                k.hinMask &= 7u;
            }
            if ((k.houtMask & 0x80u) == 0u) {
                k.hout = {slope.x * tout, slope.y * tout, slope.z * tout};
                k.houtMask = 7u;
            } else {
                k.houtMask &= 7u;
            }
        }

        if (!tr.keys.empty()) animatedPaths.insert(path);
        result.tracks.push_back(std::move(tr));
    }

    for (const auto& [id, _] : reference.vertices) {
        if (animatedPaths.find("point:" + id) != animatedPaths.end()) {
            result.affected.push_back(id);
        }
    }
    for (const auto& s : reference.segments) {
        if (animatedPaths.find("handle:" + s.id + ":ha") != animatedPaths.end() ||
            animatedPaths.find("point:" + s.a) != animatedPaths.end()) {
            result.affected.push_back("h:" + s.id + ":ha");
        }
        if (animatedPaths.find("handle:" + s.id + ":hb") != animatedPaths.end() ||
            animatedPaths.find("point:" + s.b) != animatedPaths.end()) {
            result.affected.push_back("h:" + s.id + ":hb");
        }
    }
    for (const auto& fh : reference.freeHandles) {
        const bool ptAnim = animatedPaths.find("point:" + fh.vertexId) != animatedPaths.end();
        if (fh.hasIn && (ptAnim || animatedPaths.find("handle:free:" + fh.vertexId + ":in") != animatedPaths.end())) {
            result.affected.push_back("f:" + fh.vertexId + ":in");
        }
        if (fh.hasOut && (ptAnim || animatedPaths.find("handle:free:" + fh.vertexId + ":out") != animatedPaths.end())) {
            result.affected.push_back("f:" + fh.vertexId + ":out");
        }
    }
    return result;
}

Vec3d samplePoseTrack(const PoseCurveTrack& track, f64 frame) {
    return {
        sampleCurveAxis(track, frame, 0),
        sampleCurveAxis(track, frame, 1),
        sampleCurveAxis(track, frame, 2),
    };
}

bool displayPoint(Vec3d point, f64 unitsPerMm) {
    const f64 limit = std::numeric_limits<f32>::max() * unitsPerMm;
    return std::abs(point.x) <= limit && std::abs(point.y) <= limit && std::abs(point.z) <= limit;
}

static bool evaluateInto(const MorphModel& model, PointMap& out, std::span<const f64> values,
                         std::optional<f64> displayUnits) {
    CompiledModel cm = compileModel(model, true);
    std::vector<Vec3d> outPts;
    std::vector<EvalRegionItem> scratch;
    evaluateCompiled(cm, values, outPts, scratch);
    // Polygon shaders add a Float32 offset to a rest buffer in millimetres.
    // Check both quantities before the host can replace published geometry.
    if (displayUnits) {
        for (size_t i = 0; i < outPts.size(); ++i)
            if (!displayPoint(outPts[i], *displayUnits) ||
                !displayPoint(outPts[i] - cm.refMap.pts[i], *displayUnits)) return false;
    }
    if (!model.hasSubsetPoints) {
        cm.refMap.pts = std::move(outPts);
        out = std::move(cm.refMap);
    } else {
        out.clear();
        out.reserve(model.subsetPoints.size());
        for (const auto& sid : model.subsetPoints) {
            const u32 s = lookupSlot(cm.refMap, sid);
            if (s < outPts.size()) out.set(sid, outPts[s]);
        }
    }
    return true;
}

PointMap evaluateModel(const MorphModel& model, std::span<const f64> values) {
    PointMap out;
    evaluateInto(model, out, values, std::nullopt);
    return out;
}

bool evaluateForDisplay(const MorphModel& model, PointMap& out, f64 unitsPerMm, std::span<const f64> values) {
    for (size_t i = 0; i < model.morphs.size(); ++i)
        if (!std::isfinite(i < values.size() ? values[i] : model.morphs[i].value)) return false;
    return evaluateInto(model, out, values, unitsPerMm);
}

InverseResult solveInverse(const MorphModel& model,
                           std::span<const InverseTarget> targets,
                           const InverseOptions& options) {
    InverseOptions safeOpts = options;
    safeOpts.tolerance = (std::isfinite(options.tolerance) && options.tolerance > 0.0) ? options.tolerance : 1e-6;
    safeOpts.damping   = (std::isfinite(options.damping) && options.damping >= 0.0) ? options.damping : 1e-4;

    std::vector<f64> original(model.morphs.size(), 0.0);
    for (size_t i = 0; i < model.morphs.size(); ++i) {
        if (!std::isfinite(model.morphs[i].value)) return {.failure = "Morph solve requires finite weights"};
        original[i] = model.morphs[i].value;
    }

    if (targets.empty()) {
        return {std::move(original), 0u, 0.0, false, 0u, false, 0u};
    }
    for (const auto& t : targets) {
        if (!std::isfinite(t.position.x) || !std::isfinite(t.position.y) || !std::isfinite(t.position.z) ||
            !std::isfinite(t.weight)) {
            return {.failure = "Morph solve requires finite targets"};
        }
    }

    const CompiledSubset subset = buildInverseSubset(model, targets);
    const InverseResult first = runLocalInverse(subset, original, targets, safeOpts);
    if (first.failure || first.error <= safeOpts.tolerance || first.active == 0u || !safeOpts.restart) {
        return first;
    }

    std::vector<u32> restartIndices;
    const size_t nAct = subset.activeIndices.size();
    const size_t take = std::min<size_t>(4u, nAct);
    restartIndices.reserve(take);
    for (size_t k = 0; k < take; ++k) {
        restartIndices.push_back(subset.activeIndices[nAct - 1u - k]);
    }

    auto distSq = [&](const InverseResult& r) -> f64 {
        f64 s = 0.0;
        for (size_t j = 0; j < original.size() && j < r.values.size(); ++j) {
            const f64 d = r.values[j] - original[j];
            s += d * d;
        }
        return s;
    };

    InverseResult best = first;
    for (u32 mi : restartIndices) {
        const f64 lo = model.morphs[mi].minVal;
        const f64 hi = model.morphs[mi].maxVal;
        for (f64 sign : {1.0, -1.0}) {
            std::vector<f64> seeded = original;
            seeded[mi] = std::max(lo, std::min(hi, original[mi] + sign * (hi - lo) * 0.1));
            const InverseResult cand = runLocalInverse(subset, seeded, targets, safeOpts);
            if (cand.failure) return cand;
            if (cand.error < best.error - 1e-6 ||
                (cand.error <= options.tolerance && best.error <= options.tolerance && distSq(cand) < distSq(best))) {
                best = cand;
            }
        }
    }
    best.hasRestarts = true;
    best.restarts = static_cast<u32>(restartIndices.size() * 2u);
    return best;
}

// Resolve output cardinality before allocating pose arrays. Key indices are
// integer partitions of a binary64-safe interval, so large frameStart values
// cannot collapse neighbouring samples or silently overwrite a key.
static const char* skeletonSchedule(const SkeletonBakeInput& input, u32& count, std::vector<f64>& frames) {
    const SkeletonSampling s = input.sampling.value_or(SkeletonSampling{});
    const auto frame = [](f64 v) { return v >= 0 && v <= TimelineState::maxExactFrame && std::floor(v) == v; };
    if (!(s.duration >= 0 && s.fps > 0) || !std::isfinite(s.duration) || !std::isfinite(s.fps) ||
        !frame(s.frameStart) || (s.frameEnd != -1 && (!frame(s.frameEnd) || s.frameEnd < s.frameStart)))
        return "Invalid skeleton timing";
    for (f64 t : input.sampleTimes)
        if (!(t >= 0 && std::isfinite(t))) return "Invalid skeleton sample time";
    const f64 ticks = std::round(s.duration * s.fps);
    f64 samples = input.sampleTimes.empty() ? s.samples : static_cast<f64>(input.sampleTimes.size());
    if (samples == 0 && input.sampling) samples = std::max(2.0, ticks + 1);
    if (!(samples >= 1 && samples <= UINT32_MAX && std::floor(samples) == samples))
        return "Invalid skeleton sample count";
    count = static_cast<u32>(samples);
    const u64 vertices = input.targetPositions.size(), handles = 2ull * input.targetSegments.size();
    if (vertices + handles > UINT32_MAX) return "Skeleton target exceeds index range";

    // Dense sample upper bound: typed deltas plus transport, authored data
    // and history, up to five tent keys per pose. Account for variable IDs.
    using Delta = std::pair<std::string, Vec3d>;
    u64 payload = sizeof(SkeletonBakedPose) + sizeof(Delta) * (vertices + handles);
    for (const auto& id : input.targetVertexIds) payload += id.size() + 2;
    for (const auto& seg : input.targetSegments) payload += 2 * (seg.id.size() + 3);
    const u64 perPose = 3 * payload + (s.keyframes ? 5 * sizeof(Keyframe) : 0);
    ExpansionBudget budget{ExpansionBudget::available()};
    if (!budget.take(u64(input.nodes.size()) * (sizeof(SkeletonNode) + 16*sizeof(f64) + 2*sizeof(size_t))) ||
        !budget.take(u64(input.skin.joints.size()) * (16*sizeof(f64) + sizeof(Vec3d) + sizeof(i32))) ||
        !budget.take(vertices * (4 * (sizeof(f32) + sizeof(u32)) +
          (input.isSpline ? sizeof(Vec3d) + 9 * sizeof(f64) : 0))) ||
        count > budget.remaining / perPose) return "Skeleton bake exceeds memory capacity";
    if (!s.keyframes) return nullptr;
    const f64 duration = s.frameEnd >= 0 ? s.frameEnd - s.frameStart : std::max(samples - 1, ticks);
    if (!(duration >= samples - 1 && duration <= TimelineState::maxExactFrame - s.frameStart))
        return "Skeleton samples require distinct representable key frames";
    const u64 begin = static_cast<u64>(s.frameStart), span = static_cast<u64>(duration);
    const u64 intervals = std::max(1u, count - 1);
    frames.reserve(count);
    for (u64 i = 0; i < count; ++i) {
        const u64 offset = (span / intervals) * i + ((span % intervals) * i + intervals / 2) / intervals;
        frames.push_back(static_cast<f64>(begin + offset));
    }
    return nullptr;
}

SkeletonBakeResult bakeSkeletonPoses(const SkeletonBakeInput& input) {
    SkeletonBakeResult res{};
    const size_t vCount = input.targetPositions.size();
    const size_t jCount = input.skin.joints.size();
    if (vCount == 0u || jCount == 0u) return {.error = "Skeleton requires vertices and joints"};
    u32 samples = 0;
    res.error = skeletonSchedule(input, samples, res.frames);
    if (res.error) return res;
    SkeletonWorkspace work;
    if (!work.prepare(input)) return {.error = "Invalid skeleton hierarchy or channels"};

    // Unit-normalized tolerances so mm (units=1000) and meters (units=1) match physically.
    const f64 uScale = (std::isfinite(input.units) && input.units > 0.0) ? (input.units / 1000.0) : 1.0;
    const f64 uScale2 = uScale * uScale;
    const f64 exactBreakD2 = 1e-8 * uScale2;
    const f64 boneSoftD2   = 1e-3 * uScale2;
    const f64 deltaEps2    = 1e-12 * uScale2;
    const f64 handleEps2   = 1e-16 * uScale2;
    const f64 edgeLenEps   = 1e-8 * uScale;
    const auto representable = [uScale](Vec3d v) { return displayPoint(v, uScale); };

    // 1. Compute per-vertex skin joints/weights (direct, nearest-source, or bone-segment IDW)
    const size_t srcVertCount = input.hasSourceSkin ? (input.sourceSkin.positions.size() / 3u) : 0u;
    const bool directMatch = !input.isSpline && srcVertCount == vCount &&
                             input.sourceSkin.joints.size() == vCount * 4u &&
                             input.sourceSkin.weights.size() == vCount * 4u;
    std::vector<u32> skinJoints(directMatch ? 0 : vCount * 4u, 0u);
    std::vector<f32> skinWeights(directMatch ? 0 : vCount * 4u, 0.0f);
    if (!directMatch && srcVertCount > 0u &&
        input.sourceSkin.joints.size() >= srcVertCount * 4u &&
        input.sourceSkin.weights.size() >= srcVertCount * 4u) {
        const auto& sv = input.sourceSkin.positions;
        for (size_t i = 0; i < vCount; ++i) {
            const f64 px = input.targetPositions[i].x;
            const f64 py = input.targetPositions[i].y;
            const f64 pz = input.targetPositions[i].z;
            size_t bestIdx = 0u;
            f64 bestD2 = std::numeric_limits<f64>::infinity();
            for (size_t j = 0; j < srcVertCount; ++j) {
                const f64 dx = static_cast<f64>(sv[j * 3u + 0u]) - px;
                const f64 dy = static_cast<f64>(sv[j * 3u + 1u]) - py;
                const f64 dz = static_cast<f64>(sv[j * 3u + 2u]) - pz;
                const f64 d2 = dx * dx + dy * dy + dz * dz;
                if (d2 < bestD2) {
                    bestD2 = d2;
                    bestIdx = j;
                    if (d2 < exactBreakD2) break;
                }
            }
            for (size_t k = 0; k < 4u; ++k) {
                skinJoints[i * 4u + k]  = input.sourceSkin.joints[bestIdx * 4u + k];
                skinWeights[i * 4u + k] = input.sourceSkin.weights[bestIdx * 4u + k];
            }
        }
    } else if (!directMatch) {
        std::vector<std::array<f64, 16>> restWorld, restJointMats;
        if (!evaluateSkeletonMatrices(input, work, false, 0.0, restWorld, restJointMats))
            return {.error = "Invalid skeleton rest transform"};
        std::vector<Vec3d> jPos(jCount);
        std::vector<i32> jParent(jCount, -1), jointOf(restWorld.size(), -1);
        for (size_t j = 0; j < jCount; ++j) jointOf[input.skin.joints[j]] = static_cast<i32>(j);
        for (size_t j = 0; j < jCount; ++j) {
            const auto node = input.skin.joints[j];
            jPos[j] = {restWorld[node][12], restWorld[node][13], restWorld[node][14]};
            const auto parent = input.nodes[node].parent;
            if (parent >= 0 && static_cast<size_t>(parent) < jointOf.size()) jParent[j] = jointOf[parent];
        }
        for (size_t i = 0; i < vCount; ++i) {
            std::array<std::pair<u32, f64>, 4> scores{};
            const Vec3d p = input.targetPositions[i];
            for (size_t j = 0; j < jCount; ++j) {
                const Vec3d a = jPos[j];
                const i32 pi = jParent[j];
                f64 d2 = 0.0;
                if (pi >= 0) {
                    const Vec3d b = jPos[static_cast<size_t>(pi)];
                    const Vec3d ab = a - b;
                    const f64 ab2 = dot(ab, ab);
                    const f64 t = (ab2 > 1e-12 * uScale2) ? std::clamp(dot(p - b, ab) / ab2, 0.0, 1.0) : 0.0;
                    const Vec3d q = b + ab * t - p;
                    d2 = dot(q, q);
                } else {
                    const Vec3d d = a - p;
                    d2 = dot(d, d);
                }
                // glTF stores four contributors. Keep the stable descending
                // prefix without sorting and allocating every joint per vertex.
                std::pair<u32, f64> score{static_cast<u32>(j), 1.0 / (d2 + boneSoftD2)};
                if (score.second > scores.back().second) {
                    size_t k = scores.size() - 1;
                    while (k && score.second > scores[k - 1].second) {
                        scores[k] = scores[k - 1];
                        --k;
                    }
                    scores[k] = score;
                }
            }
            const size_t topN = std::min<size_t>(4u, jCount);
            f64 sum = 0.0;
            for (size_t k = 0; k < topN; ++k) sum += scores[k].second;
            if (sum == 0.0) sum = 1.0;
            for (size_t k = 0; k < topN; ++k) {
                skinJoints[i * 4u + k]  = scores[k].first;
                skinWeights[i * 4u + k] = static_cast<f32>(scores[k].second / sum);
            }
        }
    }

    // 2. Bake each sample time
    res.poses.resize(samples);
    std::vector<std::array<f64, 16>> worldMats, jointMats;
    std::vector<Vec3d> newPos;
    std::vector<std::array<f64, 9>> rotMats;
    if (input.isSpline) {
        newPos.resize(vCount);
        rotMats.resize(vCount);
    }

    for (u32 si = 0; si < samples; ++si) {
        const f64 t = !input.sampleTimes.empty() ? input.sampleTimes[si] :
            (samples == 1 ? 1.0 : static_cast<f64>(si) / (samples - 1)) * input.sampling->duration;
        if (!evaluateSkeletonMatrices(input, work, true, t, worldMats, jointMats))
            return {.error = "Invalid animated skeleton transform"};
        auto& outPose = res.poses[si];

        for (size_t i = 0; i < vCount; ++i) {
            f64 bm[16] = {};
            const size_t base = i * 4u;
            for (size_t k = 0; k < 4u; ++k) {
                const f64 w = directMatch ? input.sourceSkin.weights[base + k] : skinWeights[base + k];
                if (w <= 1e-12) continue;
                const u32 ji = directMatch ? input.sourceSkin.joints[base + k] : skinJoints[base + k];
                if (ji >= jointMats.size()) return {.error = "Invalid skin joint"};
                const auto& jm = jointMats[ji];
                for (int m = 0; m < 16; ++m) bm[m] += jm[m] * w;
            }
            const Vec3d p = input.targetPositions[i];
            const Vec3d np{
                bm[0] * p.x + bm[4] * p.y + bm[8]  * p.z + bm[12],
                bm[1] * p.x + bm[5] * p.y + bm[9]  * p.z + bm[13],
                bm[2] * p.x + bm[6] * p.y + bm[10] * p.z + bm[14],
            };
            if (!representable(np) || !representable(np - p)) return {.error = "Skeleton point exceeds Float32 range"};
            if (input.isSpline) {
                newPos[i] = np;
                rotMats[i] = polarRotation3x3ColMajor(bm);
            }
            const Vec3d d = np - p;
            if (dot(d, d) > deltaEps2) {
                outPose.points.emplace_back(static_cast<u32>(i), d);
            }
        }

        if (input.isSpline) {
            for (const auto& seg : input.targetSegments) {
                if (seg.aIdx >= vCount || seg.bIdx >= vCount) continue;
                const f64 l0 = norm3(input.targetPositions[seg.bIdx] - input.targetPositions[seg.aIdx]);
                const f64 l1 = norm3(newPos[seg.bIdx] - newPos[seg.aIdx]);
                const f64 scaleRatio = (l0 > edgeLenEps) ? (l1 / l0) : 1.0;

                auto emitHandle = [&](const char* prefix, Vec3d h, const std::array<f64, 9>& R) {
                    if (dot(h, h) <= handleEps2) return true;
                    const Vec3d nh{
                        (R[0] * h.x + R[3] * h.y + R[6] * h.z) * scaleRatio,
                        (R[1] * h.x + R[4] * h.y + R[7] * h.z) * scaleRatio,
                        (R[2] * h.x + R[5] * h.y + R[8] * h.z) * scaleRatio,
                    };
                    const Vec3d dh = nh - h;
                    if (!representable(nh) || !representable(dh)) return false;
                    if (dot(dh, dh) > deltaEps2) outPose.handles.emplace_back(std::string(prefix) + seg.id, dh);
                    return true;
                };
                if (!emitHandle("ha:", seg.ha, rotMats[seg.aIdx]) || !emitHandle("hb:", seg.hb, rotMats[seg.bIdx]))
                    return {.error = "Skeleton handle exceeds Float32 range"};
            }
        }
    }
    return res;
}

} // namespace frame::morph_math
