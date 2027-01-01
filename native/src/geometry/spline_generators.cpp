#if defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

#include "geometry/spline_generators.hpp"

#include "core/expansion_budget.hpp"

#include "geometry/cage_resolver.hpp"
#include "geometry/fast_patch_topology.hpp"
#include "geometry/spline_authoring.hpp"
#include "geometry/spline_outline.hpp"
#include "geometry/spline_sampling.hpp"
#include "geometry/surface_builder.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numeric>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace frame::spline_generators {
namespace {

constexpr f64 kEps = std::numeric_limits<f64>::epsilon();
constexpr f64 kDegToRad = kPiD / 180.0;
constexpr f64 kRoundQuarterKappa = 1.3333333333333333 * 0.41421356237309503; // 4/3 * tan(pi/8)

inline f64 hypot2(f64 a, f64 b) {
    const f64 ma = std::abs(a);
    const f64 mb = std::abs(b);
    const f64 hi = ma >= mb ? ma : mb;
    if (hi == 0.0) return 0.0;
    const f64 lo = ma >= mb ? mb : ma;
    const f64 r = lo / hi;
    return hi * std::sqrt(1.0 + r * r);
}

inline f64 hypot3(f64 a, f64 b, f64 c) {
    const f64 ma = std::abs(a);
    const f64 mb = std::abs(b);
    const f64 mc = std::abs(c);
    f64 hi = ma >= mb ? ma : mb;
    if (mc > hi) hi = mc;
    if (hi == 0.0) return 0.0;
    if (!std::isfinite(hi)) return std::hypot(a, std::hypot(b, c));
    const f64 r0 = a / hi;
    const f64 r1 = b / hi;
    const f64 r2 = c / hi;
    f64 sum = 0.0;
    f64 comp = 0.0;
    const f64 vals[3] = {r0 * r0, r1 * r1, r2 * r2};
    for (int i = 0; i < 3; ++i) {
        const f64 s = vals[i];
        const f64 t = sum + s;
        comp += std::abs(sum) >= std::abs(s) ? (sum - t) + s : (s - t) + sum;
        sum = t;
    }
    return hi * std::sqrt(sum + comp);
}

inline f64 hypot4(f64 a, f64 b, f64 c, f64 d) {
    return std::sqrt(a * a + b * b + c * c + d * d);
}

inline f64 len3(Vec3d v) { return hypot3(v.x, v.y, v.z); }
inline f64 dist3(Vec3d a, Vec3d b) { return len3(a - b); }
inline f64 lenSq3(Vec3d v) { return dot(v, v); }
inline Vec3d unit3(Vec3d v) {
    const f64 l = len3(v);
    return l > 0.0 ? (v * (1.0 / l)) : Vec3d{0.0, 0.0, 0.0};
}
inline Vec3d mix3(Vec3d a, Vec3d b, f64 t) { return a + (b - a) * t; }
inline bool finite3(Vec3d v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
inline f64 clampAngleDeg(f64 raw) {
    const f64 v = std::isfinite(raw) && raw != 0.0 ? raw : 10.0;
    const f64 r = std::floor(v + 0.5);
    return std::max(1.0, std::min(180.0, r));
}

inline f64 segApproxAngle(const SplineCageData& cage, u32 segIdx) {
    if (segIdx < cage.segments.size() && cage.segments[segIdx].approxAngle.has_value()) {
        return clampAngleDeg(*cage.segments[segIdx].approxAngle);
    }
    return clampAngleDeg(cage.approxAngle);
}

inline void copyApprox(const SplineCageData& src, u32 srcSeg, SplineCageData& dst, u32 dstSeg) {
    const auto& s = src.segments[srcSeg];
    if (s.approxAngle.has_value() && std::isfinite(*s.approxAngle)) {
        dst.segments[dstSeg].approxAngle = clampAngleDeg(*s.approxAngle);
    } else if (std::isfinite(src.approxAngle)) {
        dst.segments[dstSeg].approxAngle = clampAngleDeg(src.approxAngle);
    }
}

SplineCageData makeEmptyCage(f64 approxAngle = 10.0) {
    SplineCageData c;
    c.version = 4;
    c.nextId = 1;
    c.approxAngle = clampAngleDeg(approxAngle);
    return c;
}

u32 addVertex(SplineCageData& c, Vec3d pos) {
    const u32 idx = static_cast<u32>(c.vertices.size());
    SplineVertex v;
    v.id = spline_authoring::nextBase36Id(c.nextId, 'v');
    v.pos = pos;
    c.vertices.push_back(std::move(v));
    return idx;
}

u32 addSequence(SplineCageData& c, bool closed) {
    const u32 idx = static_cast<u32>(c.sequences.size());
    SplineSequence q;
    q.id = spline_authoring::nextBase36Id(c.nextId, 'q');
    q.closed = closed;
    q.first = kInvalidU32;
    c.sequences.push_back(std::move(q));
    return idx;
}

u32 addSegment(SplineCageData& c, u32 seqIdx, u32 a, u32 b, Vec3d ha = {}, Vec3d hb = {}) {
    const u32 idx = static_cast<u32>(c.segments.size());
    SplineSegment s;
    s.id = spline_authoring::nextBase36Id(c.nextId, 's');
    s.a = a;
    s.b = b;
    s.ha = ha;
    s.hb = hb;
    s.sequence = c.sequences[seqIdx].id;
    s.hasSoft = true;
    s.soft = false;
    c.segments.push_back(std::move(s));
    auto& q = c.sequences[seqIdx];
    if (q.segments.empty()) q.first = a;
    q.segments.push_back(idx);
    return idx;
}

inline std::array<Vec3d, 4> segmentCp(const SplineCageData& c, u32 segIdx) {
    const auto& s = c.segments[segIdx];
    const Vec3d pa = c.vertices[s.a].pos;
    const Vec3d pb = c.vertices[s.b].pos;
    return {pa, pa + s.ha, pb + s.hb, pb};
}

inline std::array<Vec3d, 4> reverseCp(const std::array<Vec3d, 4>& cp) {
    return {cp[3], cp[2], cp[1], cp[0]};
}

// Construction spans can be unsequenced. Keep the cubic parameterization
// even for hard spans, without inspecting unrelated cells or the whole graph.
bool splitConstructionSpan(SplineCageData& data, u32 id, f64 t, std::string* error) {
    const u32 tail = static_cast<u32>(data.segments.size());
    spline_authoring::ControlInsert edit{};
    if (edit.append(data, id, t, 1.0, true) == kInvalidU32) {
        if (error) *error = "Invalid construction span or exhausted spline IDs";
        return false;
    }
    for (auto& q : data.sequences) if (q.id == data.segments[id].sequence) {
        const auto at = std::find(q.segments.begin(), q.segments.end(), id);
        if (at != q.segments.end()) q.segments.insert(at + 1, tail);
        break;
    }
    return true;
}

template<class Name>
void appendCage(SplineCageData& dst, const SplineCageData& src, const Name& name,
                const Mat4d* relative, bool includeHandles) {
    const u32 vBase = static_cast<u32>(dst.vertices.size());
    const u32 sBase = static_cast<u32>(dst.segments.size());
    if (!relative) {
        dst.vertices.reserve(dst.vertices.size() + src.vertices.size());
        dst.segments.reserve(dst.segments.size() + src.segments.size());
        dst.sequences.reserve(dst.sequences.size() + src.sequences.size());
    }
    for (const auto& v : src.vertices) {
        dst.vertices.push_back({name('v', v.id), relative ? relative->transformPoint(v.pos) : v.pos});
    }
    for (const auto& s : src.segments) {
        auto& edge = dst.segments.emplace_back(s);
        edge.id = name('s', s.id);
        edge.a += vBase;
        edge.b += vBase;
        if (relative) {
            edge.ha = relative->transformVector(edge.ha);
            edge.hb = relative->transformVector(edge.hb);
        } else if (!s.sequence.empty()) edge.sequence = name('q', s.sequence);
        if (!edge.approxAngle && src.approxAngle != dst.approxAngle) edge.approxAngle = src.approxAngle;
    }
    for (const auto& q : src.sequences) {
        auto& sequence = dst.sequences.emplace_back(q);
        sequence.id = name('q', q.id);
        if (sequence.first != kInvalidU32) sequence.first += vBase;
        for (u32& si : sequence.segments) {
            si += sBase;
            if (relative && si < dst.segments.size()) dst.segments[si].sequence = sequence.id;
        }
    }
    if (includeHandles) for (auto handle : src.freeHandles) {
        handle.vertex += vBase;
        if (relative) {
            handle.in = relative->transformVector(handle.in);
            handle.out = relative->transformVector(handle.out);
        }
        dst.freeHandles.push_back(handle);
    }
}

void appendPrefixedCage(SplineCageData& dst, const SplineCageData& src, const std::string& prefix,
                        bool includeHandles = false) {
    appendCage(dst, src, [&](char, const std::string& id) { return prefix + id; }, nullptr, includeHandles);
}

Vec3d transformPointaffine(const Mat4d& m, Vec3d p) {
    const f64 w = m.m[3] * p.x + m.m[7] * p.y + m.m[11] * p.z + m.m[15];
    const f64 iw = w != 0.0 ? 1.0 / w : 1.0;
    return {
        (m.m[0] * p.x + m.m[4] * p.y + m.m[8] * p.z + m.m[12]) * iw,
        (m.m[1] * p.x + m.m[5] * p.y + m.m[9] * p.z + m.m[13]) * iw,
        (m.m[2] * p.x + m.m[6] * p.y + m.m[10] * p.z + m.m[14]) * iw,
    };
}

Vec3d transformVectorLinear(const Mat4d& m, Vec3d v) {
    return {
        m.m[0] * v.x + m.m[4] * v.y + m.m[8] * v.z,
        m.m[1] * v.x + m.m[5] * v.y + m.m[9] * v.z,
        m.m[2] * v.x + m.m[6] * v.y + m.m[10] * v.z,
    };
}

void transformWholeCage(SplineCageData& cage, const Mat4d& m) {
    for (auto& v : cage.vertices) v.pos = transformPointaffine(m, v.pos);
    for (auto& s : cage.segments) {
        s.ha = transformVectorLinear(m, s.ha);
        s.hb = transformVectorLinear(m, s.hb);
    }
}

bool invertMat4d(const Mat4d& src, Mat4d& out) {
    const f64* m = src.m;
    f64 inv[16];
    inv[0] = m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
    inv[4] = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
    inv[8] = m[4]*m[9]*m[15] - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14] + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
    inv[1] = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
    inv[5] = m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
    inv[9] = -m[0]*m[9]*m[15] + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
    inv[13] = m[0]*m[9]*m[14] - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
    inv[2] = m[1]*m[6]*m[15] - m[1]*m[7]*m[14] - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7] - m[13]*m[3]*m[6];
    inv[6] = -m[0]*m[6]*m[15] + m[0]*m[7]*m[14] + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7] + m[12]*m[3]*m[6];
    inv[10] = m[0]*m[5]*m[15] - m[0]*m[7]*m[13] - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7] - m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14] + m[0]*m[6]*m[13] + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6] + m[12]*m[2]*m[5];
    inv[3] = -m[1]*m[6]*m[11] + m[1]*m[7]*m[10] + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7] + m[9]*m[3]*m[6];
    inv[7] = m[0]*m[6]*m[11] - m[0]*m[7]*m[10] - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7] - m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11] + m[0]*m[7]*m[9] + m[4]*m[1]*m[11] - m[4]*m[3]*m[9] - m[8]*m[1]*m[7] + m[8]*m[3]*m[5];
    inv[15] = m[0]*m[5]*m[10] - m[0]*m[6]*m[9] - m[4]*m[1]*m[10] + m[4]*m[2]*m[9] + m[8]*m[1]*m[6] - m[8]*m[2]*m[5];
    const f64 det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
    if (std::abs(det) < 1e-30 || !std::isfinite(det)) return false;
    const f64 invDet = 1.0 / det;
    for (int i = 0; i < 16; ++i) out.m[i] = inv[i] * invDet;
    return true;
}

// Quaternion matching index.html (setFromUnitVectors 1e-12 threshold, slerp 1e-6).
struct Quat {
    f64 x = 0.0, y = 0.0, z = 0.0, w = 1.0;

    Quat& normalize() {
        const f64 l = hypot4(x, y, z, w);
        const f64 d = l != 0.0 ? l : 1.0;
        x /= d; y /= d; z /= d; w /= d;
        return *this;
    }

    static Quat fromAxisAngle(Vec3d axis, f64 angle) {
        const f64 s = std::sin(angle * 0.5);
        return {axis.x * s, axis.y * s, axis.z * s, std::cos(angle * 0.5)};
    }

    static Quat fromUnitVectors(Vec3d a, Vec3d b) {
        const f64 n = dot(a, b) + 1.0;
        Quat q;
        if (n < 1e-12) {
            if (std::abs(a.x) > std::abs(a.z)) {
                q = {-a.y, a.x, 0.0, 0.0};
            } else {
                q = {0.0, -a.z, a.y, 0.0};
            }
        } else {
            q = {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x, n};
        }
        return q.normalize();
    }

    Quat& slerp(const Quat& target, f64 t) {
        f64 cosHalf = x * target.x + y * target.y + z * target.z + w * target.w;
        const f64 sign = cosHalf < 0.0 ? -1.0 : 1.0;
        cosHalf = std::abs(cosHalf);
        const f64 halfTheta = std::acos(std::min(1.0, cosHalf));
        const f64 sinHalf = std::sin(halfTheta);
        const f64 a = sinHalf > 1e-6 ? std::sin((1.0 - t) * halfTheta) / sinHalf : 1.0 - t;
        const f64 b = (sinHalf > 1e-6 ? std::sin(t * halfTheta) / sinHalf : t) * sign;
        x = a * x + b * target.x;
        y = a * y + b * target.y;
        z = a * z + b * target.z;
        w = a * w + b * target.w;
        return normalize();
    }

    Vec3d apply(Vec3d v) const {
        const f64 sx = 2.0 * (y * v.z - z * v.y);
        const f64 sy = 2.0 * (z * v.x - x * v.z);
        const f64 sz = 2.0 * (x * v.y - y * v.x);
        return {
            v.x + w * sx + y * sz - z * sy,
            v.y + w * sy + z * sx - x * sz,
            v.z + w * sz + x * sy - y * sx,
        };
    }
};

Vec3d applyAxisAngle(Vec3d v, Vec3d axis, f64 angle) {
    return Quat::fromAxisAngle(axis, angle).apply(v);
}

// =============================================================================
// Topology helpers matching index.html se / re / ee / te / gt / Mt
// =============================================================================

struct CycleEdgeRef {
    u32  id = 0;
    u32  from = 0;
    u32  to = 0;
    bool reversed = false;
};

struct TopologyCycle {
    std::string id;
    std::vector<u32> vertices;
    std::vector<CycleEdgeRef> edges;
    bool planar = false;
    bool hasPlane = false;
    FittedPlane plane{};
};

struct TopologyComponent {
    std::vector<u32> vertices;
    std::vector<u32> edges;
};

struct SplineTopology {
    std::vector<TopologyComponent> components;
    std::vector<TopologyCycle> contours;
    std::vector<TopologyCycle> planarContours;
    std::vector<std::string> warnings;
};

std::string canonicalCycleId(const std::vector<std::string>& names) {
    if (names.empty()) return {};
    size_t at = 0;
    for (size_t i = 1; i < names.size(); ++i) {
        if (names[i] < names[at]) at = i;
    }
    std::string a, b;
    for (size_t i = 0; i < names.size(); ++i) {
        if (i) { a.push_back('|'); b.push_back('|'); }
        a += names[(at + i) % names.size()];
        b += names[(at + names.size() - i) % names.size()];
    }
    return a < b ? a : b;
}

std::vector<Vec3d> cycleControlPoints(const SplineCageData& c, const TopologyCycle& cyc) {
    std::vector<Vec3d> out;
    out.reserve(cyc.edges.size() * 3u);
    for (const auto& er : cyc.edges) {
        auto cp = segmentCp(c, er.id);
        if (er.reversed) cp = reverseCp(cp);
        out.push_back(cp[0]);
        out.push_back(cp[1]);
        out.push_back(cp[2]);
    }
    return out;
}

struct AdjEntry {
    u32 sid = 0;
    u32 other = 0;
};

bool extractSimpleCycle(const SplineCageData& c,
                        const TopologyComponent& comp,
                        const std::vector<std::vector<AdjEntry>>& adj,
                        TopologyCycle& out) {
    if (comp.edges.size() != comp.vertices.size()) return false;
    for (u32 v : comp.vertices) {
        if (adj[v].size() != 2u) return false;
    }
    if (comp.vertices.empty()) return false;
    u32 start = comp.vertices[0];
    for (u32 v : comp.vertices) {
        if (c.vertices[v].id < c.vertices[start].id) start = v;
    }
    std::vector<u32> verts;
    verts.push_back(start);
    std::unordered_set<u32> visitedEdges;
    u32 cur = start;
    u32 prev = kInvalidU32;
    while (visitedEdges.size() < comp.edges.size()) {
        const AdjEntry* next = nullptr;
        for (const auto& e : adj[cur]) {
            if (!visitedEdges.count(e.sid) && e.other != prev) { next = &e; break; }
        }
        if (!next) {
            for (const auto& e : adj[cur]) {
                if (!visitedEdges.count(e.sid)) { next = &e; break; }
            }
        }
        if (!next) return false;
        visitedEdges.insert(next->sid);
        prev = cur;
        cur = next->other;
        if (cur == start) break;
        verts.push_back(cur);
    }
    if (cur != start || visitedEdges.size() != comp.edges.size()) return false;
    std::vector<CycleEdgeRef> edges;
    std::unordered_set<u32> used;
    std::vector<std::string> vertNames;
    vertNames.reserve(verts.size());
    for (size_t i = 0; i < verts.size(); ++i) {
        const u32 o = verts[i];
        const u32 a = verts[(i + 1u) % verts.size()];
        vertNames.push_back(c.vertices[o].id);
        const AdjEntry* found = nullptr;
        for (const auto& e : adj[o]) {
            if (e.other == a && !used.count(e.sid)) { found = &e; break; }
        }
        if (!found) return false;
        used.insert(found->sid);
        edges.push_back({found->sid, o, a, c.segments[found->sid].a != o});
    }
    out.id = "cell:" + canonicalCycleId(vertNames);
    out.vertices = std::move(verts);
    out.edges = std::move(edges);
    return true;
}

SplineTopology resolveSplineTopology(const SplineCageData& c) {
    SplineTopology topo;
    std::vector<std::vector<AdjEntry>> adj(c.vertices.size());
    for (u32 i = 0; i < static_cast<u32>(c.segments.size()); ++i) {
        const auto& s = c.segments[i];
        if (s.a >= c.vertices.size() || s.b >= c.vertices.size()) continue;
        adj[s.a].push_back({i, s.b});
        adj[s.b].push_back({i, s.a});
    }
    for (auto& list : adj) {
        std::sort(list.begin(), list.end(), [&](const AdjEntry& x, const AdjEntry& y) {
            return c.segments[x.sid].id < c.segments[y.sid].id;
        });
    }
    std::vector<u8> visited(c.vertices.size(), 0);
    for (u32 seed = 0; seed < static_cast<u32>(c.vertices.size()); ++seed) {
        if (visited[seed] || adj[seed].empty()) continue;
        TopologyComponent comp;
        std::unordered_set<u32> edgeSet;
        std::vector<u32> queue;
        queue.push_back(seed);
        visited[seed] = 1;
        size_t head = 0;
        while (head < queue.size()) {
            const u32 v = queue[head++];
            comp.vertices.push_back(v);
            for (const auto& e : adj[v]) {
                edgeSet.insert(e.sid);
                if (!visited[e.other]) {
                    visited[e.other] = 1;
                    queue.push_back(e.other);
                }
            }
        }
        comp.edges.assign(edgeSet.begin(), edgeSet.end());
        topo.components.push_back(std::move(comp));
    }
    for (const auto& comp : topo.components) {
        TopologyCycle cyc;
        if (extractSimpleCycle(c, comp, adj, cyc)) {
            const auto pts = cycleControlPoints(c, cyc);
            if (pts.size() >= 3u) {
                cyc.plane = fitPlaneNe(pts);
                cyc.hasPlane = true;
                cyc.planar = cyc.plane.planar;
            }
            if (cyc.planar) topo.planarContours.push_back(cyc);
            topo.contours.push_back(std::move(cyc));
        }
    }
    return topo;
}

struct OrderedChain {
    bool closed = false;
    std::vector<u32> vertices;
    std::vector<CycleEdgeRef> edges;
};

bool orderedSequenceChain(const SplineCageData& c, const SplineSequence& q, OrderedChain& out, std::string* outError = nullptr) {
    out = {};
    out.closed = q.closed;
    if (q.segments.empty()) return true;
    const auto& r = c.segments[q.segments[0]];
    const auto* s = q.segments.size() > 1 ? &c.segments[q.segments[1]] : nullptr;
    u32 o = r.a;
    u32 a = r.b;
    if (s && s->a != a && s->b != a && (s->a == o || s->b == o)) {
        o = r.b;
        a = r.a;
    }
    out.vertices.push_back(o);
    out.vertices.push_back(a);
    out.edges.push_back({q.segments[0], o, a, r.a != o});
    u32 cur = a;
    for (size_t i = 1; i < q.segments.size(); ++i) {
        const u32 sid = q.segments[i];
        const auto& seg = c.segments[sid];
        u32 next = kInvalidU32;
        if (seg.a == cur) next = seg.b;
        else if (seg.b == cur) next = seg.a;
        else {
            if (outError) *outError = "Sweep path segments must form one ordered chain";
            return false;
        }
        out.edges.push_back({sid, cur, next, seg.a != cur});
        out.vertices.push_back(next);
        cur = next;
    }
    if (q.closed && out.vertices.size() > 1 && out.vertices.back() == out.vertices.front()) {
        out.vertices.pop_back();
    }
    return true;
}

// Port of index.html Mt(data).
std::vector<OrderedChain> extractGraphChains(const SplineCageData& c) {
    std::vector<std::vector<u32>> adj(c.vertices.size());
    for (u32 i = 0; i < static_cast<u32>(c.segments.size()); ++i) {
        const auto& s = c.segments[i];
        adj[s.a].push_back(i);
        adj[s.b].push_back(i);
    }
    std::vector<u8> used(c.segments.size(), 0);
    std::vector<OrderedChain> chains;
    auto trace = [&](u32 startSeg, u32 startVert) {
        OrderedChain ch;
        ch.vertices.push_back(startVert);
        u32 cur = startVert;
        u32 s = startSeg;
        while (s != kInvalidU32 && !used[s]) {
            used[s] = 1;
            const auto& seg = c.segments[s];
            const u32 next = seg.a == cur ? seg.b : seg.a;
            ch.edges.push_back({s, cur, next, seg.a != cur});
            ch.vertices.push_back(next);
            cur = next;
            if (cur == startVert || adj[cur].size() != 2u) break;
            u32 nxtSeg = kInvalidU32;
            for (u32 cand : adj[cur]) {
                if (!used[cand]) { nxtSeg = cand; break; }
            }
            s = nxtSeg;
        }
        ch.closed = ch.vertices.size() > 1 && ch.vertices.back() == startVert;
        if (ch.closed) ch.vertices.pop_back();
        chains.push_back(std::move(ch));
    };
    for (u32 v = 0; v < static_cast<u32>(c.vertices.size()); ++v) {
        if (adj[v].size() != 2u) {
            for (u32 s : adj[v]) {
                if (!used[s]) trace(s, v);
            }
        }
    }
    for (const auto& q : c.sequences) {
        for (u32 s : q.segments) {
            if (s < c.segments.size() && !used[s]) trace(s, c.segments[s].a);
        }
    }
    for (u32 s = 0; s < static_cast<u32>(c.segments.size()); ++s) {
        if (!used[s]) trace(s, c.segments[s].a);
    }
    return chains;
}

// =============================================================================
// Constructed surfaces
// =============================================================================

using LoopRefList = std::vector<SplineCellEdgeRef>;

struct PendingFace {
    std::vector<LoopRefList> loops;
    bool hasPlanar = false;
    bool planar = false;
    u8 gridKind = 0; // 0 = none, 1 = sweep, 2 = lathe
    bool hasPlaneNormal = false;
    Vec3d planeNormal{};
};

void reverseWinding(std::span<SplineCellEdgeRef> loop) {
    std::reverse(loop.begin(), loop.end());
    for (auto& ref : loop) ref.reversed = !ref.reversed;
}

LoopRefList reverseLoopRefs(LoopRefList loop) {
    reverseWinding(loop);
    return loop;
}

int normalSign(Vec3d normal) {
    for (const f64 v : {normal.x, normal.y, normal.z})
        if (std::abs(v) > 1e-12) return v < 0.0 ? -1 : 1;
    return 0;
}

Vec3d loopAreaNormal(const SplineCageData& c, const LoopRefList& loop) {
    static const f64 q = std::sqrt(3.0 / 5.0);
    const f64 nodes[3] = {(1.0 - q) * 0.5, 0.5, (1.0 + q) * 0.5};
    const f64 weights[3] = {5.0 / 18.0, 4.0 / 9.0, 5.0 / 18.0};
    const Vec3d origin = c.vertices[c.segments[loop[0].edge].a].pos;
    Vec3d sum{0.0, 0.0, 0.0};
    for (const auto& ref : loop) {
        auto cp = segmentCp(c, ref.edge);
        if (ref.reversed) cp = reverseCp(cp);
        for (int k = 0; k < 4; ++k) cp[k] = cp[k] - origin;
        for (int i = 0; i < 3; ++i) {
            const Vec3d v = cross(spline_sampling::cubicPoint(cp.data(), nodes[i]),
                                  spline_sampling::cubicDerivative(cp.data(), nodes[i]));
            sum = sum + v * weights[i];
        }
    }
    return sum;
}

bool orientCapLoops(const SplineCageData& c, std::vector<LoopRefList> loops, bool planar, PendingFace& out) {
    if (loops.empty()) return false;
    out = {};
    out.hasPlanar = true;
    out.planar = planar;
    if (!planar) {
        out.loops = std::move(loops);
        return true;
    }
    const Vec3d n = loopAreaNormal(c, loops[0]);
    const int sign = normalSign(n);
    if (!sign) return false;
    const bool flip = sign < 0;
    if (flip) reverseWinding(loops[0]);
    const Vec3d outer = flip ? -n : n;
    for (size_t i = 1; i < loops.size(); ++i) {
        if (dot(loopAreaNormal(c, loops[i]), outer) > 0.0) {
            reverseWinding(loops[i]);
        }
    }
    out.loops = std::move(loops);
    out.hasPlaneNormal = true;
    out.planeNormal = outer;
    return true;
}

bool resolveSourceCaps(const SplineCageData& profile, cage_resolver::ResolveResult& out) {
    return cage_resolver::resolveCage(profile, {}, out);
}

bool buildMappedCaps(const SplineCageData& data,
                     const std::vector<cage_resolver::ResolvedCell>& source,
                     const std::vector<std::optional<LoopRefList>>& edgeMap,
                     std::vector<PendingFace>& outFaces) {
    outFaces.clear();
    for (const auto& f : source) {
        std::vector<LoopRefList> loops;
        loops.reserve(f.loops.size());
        for (const auto& loop : f.loops) {
            LoopRefList mappedLoop;
            mappedLoop.reserve(loop.size());
            for (const auto& ref : loop) {
                if (ref.edge >= edgeMap.size() || !edgeMap[ref.edge].has_value()) return false;
                const auto& m = *edgeMap[ref.edge];
                const auto first = mappedLoop.size();
                mappedLoop.insert(mappedLoop.end(), m.begin(), m.end());
                if (ref.reversed) reverseWinding(std::span(mappedLoop).subspan(first));
            }
            loops.push_back(std::move(mappedLoop));
        }
        PendingFace face;
        if (!orientCapLoops(data, std::move(loops), f.planar, face)) return false;
        outFaces.push_back(std::move(face));
    }
    return true;
}

struct RingCapSpec {
    std::unordered_set<u32> sources;
    LoopRefList refs;
};

bool buildRingCaps(const SplineCageData& data,
                   const std::vector<cage_resolver::ResolvedCell>& source,
                   const std::vector<RingCapSpec>& rings,
                   std::vector<PendingFace>& outFaces) {
    outFaces.clear();
    for (const auto& f : source) {
        std::vector<LoopRefList> loops;
        for (const auto& loop : f.loops) {
            int matchIdx = -1;
            int matchCount = 0;
            for (size_t r = 0; r < rings.size(); ++r) {
                bool hit = false;
                for (const auto& ref : loop) {
                    if (rings[r].sources.count(ref.edge)) { hit = true; break; }
                }
                if (hit) { matchIdx = static_cast<int>(r); ++matchCount; }
            }
            if (matchCount != 1) return false;
            loops.push_back(rings[matchIdx].refs);
        }
        PendingFace face;
        if (!orientCapLoops(data, std::move(loops), f.planar, face)) return false;
        outFaces.push_back(std::move(face));
    }
    return true;
}

// On a valid surface each edge can have at most two incident faces. A
// repeated face must therefore be the first owner of every one of the new
// face's distinct edges. Equal cardinality proves equality without sorting.
struct FaceMatch {
    u32 owner = kInvalidU32;
    size_t count = 0;

    void add(u32 previous) noexcept {
        if (count == 0) owner = previous;
        else if (owner != previous) owner = kInvalidU32;
        ++count;
    }

    bool duplicate(const std::vector<PendingFace>& faces) const noexcept {
        if (owner == kInvalidU32) return false;
        size_t edges = 0;
        for (const auto& loop : faces[owner].loops) edges += loop.size();
        return edges == count;
    }
};

bool buildBoundaryCaps(const SplineCageData& data,
                       const std::vector<PendingFace>& faces,
                       std::vector<PendingFace>& outFaces) {
    outFaces.clear();
    struct Edge {
        u32 owner = kInvalidU32;
        u32 cap = kInvalidU32;
        bool shared = false;
    };
    std::vector<Edge> edges(data.segments.size());
    for (u32 i = 0; i < faces.size(); ++i) {
        for (const auto& loop : faces[i].loops) {
            for (const auto& ref : loop) {
                if (ref.edge >= edges.size()) return false;
                auto& e = edges[ref.edge];
                e.shared = e.owner != kInvalidU32;
                e.owner = i;
            }
        }
    }

    // Both arrays follow source order. The index of each boundary segment
    // is also its index in the projected cage.
    std::vector<u32> singleEdges;
    std::vector<u32> vertices(data.vertices.size(), kInvalidU32);
    for (u32 i = 0; i < edges.size(); ++i) {
        if (edges[i].shared || edges[i].owner == kInvalidU32) continue;
        singleEdges.push_back(i);
        vertices[data.segments[i].a] = vertices[data.segments[i].b] = 0;
    }
    if (singleEdges.empty()) return true;
    SplineCageData sub = makeEmptyCage(data.approxAngle);
    for (u32 i = 0; i < vertices.size(); ++i) {
        if (vertices[i] == kInvalidU32) continue;
        vertices[i] = static_cast<u32>(sub.vertices.size());
        sub.vertices.push_back(data.vertices[i]);
    }
    sub.segments.reserve(singleEdges.size());
    for (u32 edge : singleEdges) {
        auto& segment = sub.segments.emplace_back(data.segments[edge]);
        segment.a = vertices[segment.a];
        segment.b = vertices[segment.b];
        segment.sequence.clear();
    }

    cage_resolver::ResolveResult plan;
    if (!resolveSourceCaps(sub, plan)) return false;
    // The vertex remap is dead. Reuse it for membership of the current cap.
    std::fill(vertices.begin(), vertices.end(), kInvalidU32);
    for (u32 i = 0; i < plan.fills.size(); ++i) {
        auto& f = plan.fills[i];
        FaceMatch match;
        for (auto& loop : f.loops) {
            for (auto& ref : loop) {
                ref.edge = singleEdges[ref.edge];
                auto& edge = edges[ref.edge];
                match.add(edge.cap == i ? kInvalidU32 : edge.owner);
                edge.cap = i;
                const auto& segment = data.segments[ref.edge];
                vertices[segment.a] = vertices[segment.b] = i;
            }
        }
        if (match.duplicate(faces)) continue;
        bool chordFound = false;
        for (u32 e = 0; e < edges.size(); ++e) {
            if (edges[e].cap == i) continue;
            const auto& segment = data.segments[e];
            if (vertices[segment.a] == i && vertices[segment.b] == i) {
                chordFound = true;
                break;
            }
        }
        if (chordFound) continue;
        PendingFace face;
        if (orientCapLoops(data, std::move(f.loops), f.planar, face)) outFaces.push_back(std::move(face));
    }
    return true;
}

bool finishConstructedSurface(const SplineCageData& data,
                              std::vector<PendingFace>& input,
                              const char* family,
                              GeneratedCellPlan& outPlan) {
    outPlan = {};
    if (data.vertices.empty() || input.empty()) return false;
    Vec3d lo{std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
    Vec3d hi{-lo.x, -lo.y, -lo.z};
    for (const auto& v : data.vertices) {
        lo.x = std::min(lo.x, v.pos.x); lo.y = std::min(lo.y, v.pos.y); lo.z = std::min(lo.z, v.pos.z);
        hi.x = std::max(hi.x, v.pos.x); hi.y = std::max(hi.y, v.pos.y); hi.z = std::max(hi.z, v.pos.z);
    }
    const f64 span = std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z});
    const f64 planarTolerance = 1e-7 * (span != 0.0 ? span : 1.0);

    // An edge stores its two incident faces and one next link per face.
    // The first use carries its direction until the second establishes parity.
    struct Link {
        u32 owner[2] = {kInvalidU32, kInvalidU32};
        u32 next[2]{};
        u8 parity = 0;
        bool cut = false;
    };
    struct State {
        u32 head = kInvalidU32;
        u32 region = kInvalidU32;
        i8 flip = -1;
        bool keep = true;
    };
    std::vector<Link> links(data.segments.size());
    std::vector<State> state(input.size());
    std::vector<Vec3d> controls;
    auto startVertex = [&](const SplineCellEdgeRef& ref) {
        const auto& edge = data.segments[ref.edge];
        return ref.reversed ? edge.b : edge.a;
    };
    auto firstCorner = [&](LoopRefList& loop) {
        return std::min_element(loop.begin(), loop.end(), [&](const auto& a, const auto& b) {
            return startVertex(a) < startVertex(b);
        });
    };

    // All callers hand over their temporary construction loops. Filter and
    // orient them in place, then move just the selected loops into the plan.
    for (u32 i = 0; i < input.size(); ++i) {
        auto& face = input[i];
        if (face.loops.empty()) return false;
        FaceMatch match;
        controls.clear();
        for (auto& loop : face.loops) {
            std::erase_if(loop, [&](const auto& r) { return r.edge >= links.size(); });
            if (loop.size() < 2u) return false;
            if (!face.hasPlanar) controls.reserve(loop.size() * 4u);
            u32 end = startVertex(loop.front());
            for (const auto& ref : loop) {
                auto& link = links[ref.edge];
                if (link.owner[0] == i || link.owner[1] != kInvalidU32 || end != startVertex(ref)) return false;
                const auto& edge = data.segments[ref.edge];
                end = ref.reversed ? edge.a : edge.b;
                match.add(link.owner[0]);
                if (link.owner[0] == kInvalidU32) {
                    link.owner[0] = i;
                    link.parity = ref.reversed;
                } else {
                    link.owner[1] = i;
                    link.parity = link.parity == static_cast<u8>(ref.reversed);
                    link.cut = edge.boundary;
                }
                if (!face.hasPlanar) {
                    const auto cp = segmentCp(data, ref.edge);
                    controls.insert(controls.end(), cp.begin(), cp.end());
                }
            }
            if (end != startVertex(loop.front())) return false;
        }
        if (match.duplicate(input)) return false;
        if (!face.hasPlanar) {
            const auto plane = fitPlaneNe(controls);
            face.planar = plane.maxError <= planarTolerance && plane.tolerance > 0.0;
        }
        if (!face.planar) {
            auto& loop = face.loops.front();
            if (!cage_resolver::hasSpatialDomain(face.loops)) return false;
            std::rotate(loop.begin(), firstCorner(loop), loop.end());
        }
    }

    // Prepend in descending edge order. The resulting ascending traversal
    // preserves which face wins when two orientation witnesses compare equal.
    bool sourceClosed = true;
    for (size_t e = links.size(); e-- > 0;) {
        auto& link = links[e];
        if (link.owner[1] == kInvalidU32) {
            sourceClosed = false;
            continue;
        }
        for (u32 side : {0u, 1u}) {
            auto& head = state[link.owner[side]].head;
            link.next[side] = head;
            head = static_cast<u32>(e);
        }
    }
    auto neighbors = [&](u32 face, auto visit) {
        for (u32 e = state[face].head; e != kInvalidU32;) {
            const auto& link = links[e];
            const u32 side = link.owner[0] == face ? 0u : 1u;
            if (!visit(link.owner[side ^ 1u], link)) return false;
            e = link.next[side];
        }
        return true;
    };
    auto witness = [&](const PendingFace& face) {
        std::array<u32, 3> best{kInvalidU32, kInvalidU32, kInvalidU32};
        for (const auto& loop : face.loops) {
            u32 prev = loop.back().edge;
            for (const auto& ref : loop) {
                const auto [a, b] = std::minmax(prev, ref.edge);
                best = std::min(best, std::array<u32, 3>{startVertex(ref), a, b});
                prev = ref.edge;
            }
        }
        return best;
    };

    std::vector<u32> component, stack;
    component.reserve(input.size());
    stack.reserve(input.size());
    size_t survivors = input.size();
    for (u32 first = 0; first < input.size(); ++first) {
        if (state[first].flip >= 0) continue;
        component.clear();
        stack.push_back(first);
        state[first].flip = 0;
        bool planar = false, hasCut = false;
        while (!stack.empty()) {
            const u32 face = stack.back();
            stack.pop_back();
            component.push_back(face);
            planar |= input[face].planar;
            if (!neighbors(face, [&](u32 next, const Link& link) {
                hasCut |= link.cut;
                const i8 wanted = static_cast<i8>(state[face].flip ^ link.parity);
                if (state[next].flip >= 0) return state[next].flip == wanted;
                state[next].flip = wanted;
                stack.push_back(next);
                return true;
            })) return false;
        }

        u32 seed = kInvalidU32;
        std::array<u32, 3> best{};
        for (const u32 i : component) {
            if (planar && !input[i].planar) continue;
            const auto score = witness(input[i]);
            if (seed == kInvalidU32 || score < best) { seed = i; best = score; }
        }
        auto& face = input[seed];
        auto& loop = face.loops.front();
        const bool reversed = state[seed].flip != 0;
        // Use the exact oriented control order for area integration, including
        // its choice of origin. The component parity is applied only at output.
        const bool orientLoop = reversed && !(face.planar && face.hasPlaneNormal);
        if (orientLoop) reverseWinding(loop);
        bool flip;
        if (face.planar) {
            const Vec3d n = face.hasPlaneNormal
                ? (reversed ? -face.planeNormal : face.planeNormal)
                : loopAreaNormal(data, loop);
            const int sign = normalSign(n);
            if (!sign) return false;
            flip = sign < 0;
        } else {
            const auto at = firstCorner(loop);
            flip = at->edge > (at == loop.begin() ? loop.back() : *(at - 1)).edge;
        }
        if (orientLoop) reverseWinding(loop);
        if (flip) for (u32 i : component) state[i].flip ^= 1;
        if (!hasCut) continue;

        // Only shared boundary edges can disconnect a component. Keep the
        // unique largest region, or none when the largest regions tie.
        u32 winner = kInvalidU32;
        size_t largest = 0;
        for (const u32 start : component) {
            if (state[start].region != kInvalidU32) continue;
            stack.push_back(start);
            state[start].region = start;
            size_t count = 0;
            while (!stack.empty()) {
                const u32 current = stack.back();
                stack.pop_back();
                ++count;
                neighbors(current, [&](u32 next, const Link& link) {
                    if (!link.cut && state[next].region == kInvalidU32) {
                        state[next].region = start;
                        stack.push_back(next);
                    }
                    return true;
                });
            }
            if (count > largest) { largest = count; winner = start; }
            else if (count == largest) winner = kInvalidU32;
        }
        for (const u32 i : component) {
            state[i].keep = state[i].region == winner;
            if (!state[i].keep) --survivors;
        }
    }
    if (!survivors) return false;

    constexpr std::array kindNames{"general", "planar", "quad", "translation", "ruled"};
    std::array<u32, kindNames.size()> kindCounts{};
    outPlan.fills.reserve(survivors);
    for (u32 i = 0; i < input.size(); ++i) {
        if (!state[i].keep) continue;
        auto& face = outPlan.fills.emplace_back();
        face.id = std::to_string(i);
        face.planar = input[i].planar;
        face.loops = std::move(input[i].loops);
        if (state[i].flip) for (auto& loop : face.loops) reverseWinding(loop);
        face.sides = static_cast<u32>(face.loops.front().size());
        face.generated = true;
        face.gridKind = input[i].gridKind;
        face.hasQuad = classifySurfaceCell(data, face.loops, face.planar, face.quad);
        if (face.hasQuad) {
            face.surfaceKind = face.quad.mode == 0 ? SurfaceKindTag::Translation : SurfaceKindTag::Ruled;
        } else if (face.planar) {
            face.surfaceKind = SurfaceKindTag::Planar;
        } else if (face.sides == 4u) {
            face.surfaceKind = SurfaceKindTag::Quad;
        }
        ++kindCounts[static_cast<size_t>(face.surfaceKind)];
    }
    for (u32 id = 0; id < links.size(); ++id) {
        const auto& link = links[id];
        const auto kept = [&](u32 i) { return i != kInvalidU32 && state[i].keep; };
        const int count = kept(link.owner[0]) + kept(link.owner[1]);
        if (link.cut && count == 2) outPlan.unresolvedBoundary.push_back(id);
        if (count == 1) outPlan.boundaryEdges.push_back(id);
        else if (count == 0) outPlan.unusedEdges.push_back(id);
    }
    const bool hasDiscarded = survivors != input.size();
    outPlan.present = true;
    outPlan.sourceClosed = sourceClosed;
    outPlan.status = (sourceClosed && !hasDiscarded && outPlan.unresolvedBoundary.empty())
        ? "closed-candidate" : "surface-open";
    outPlan.generatedFamily = family;
    outPlan.generatedCells = static_cast<u32>(outPlan.fills.size());
    outPlan.hasForcedSelection = true;
    outPlan.forcedSelection = true;
    outPlan.planarRule = "even-odd";
    outPlan.hasGeometricIntersectionCheck = true;
    outPlan.geometricIntersectionCheck = false;

    for (size_t i = 0; i < kindCounts.size(); ++i)
        if (kindCounts[i]) outPlan.knownSurfaceKinds.emplace_back(kindNames[i], kindCounts[i]);
    std::sort(outPlan.knownSurfaceKinds.begin(), outPlan.knownSurfaceKinds.end());
    return true;
}

bool finishExtrusionSurface(const SplineCageData& profile,
                            SplineCageData& data,
                            const std::vector<struct ExtrudeCopyRecord>& copies,
                            bool startCap,
                            bool endCap,
                            GeneratedCellPlan& outPlan);

struct ExtrudeCopyRecord {
    std::vector<u32> spanSources;
    std::vector<u32> bottomEdges;
    std::vector<u32> topEdges;
    std::vector<std::vector<u32>> profiles;
    std::vector<u32> rails;
};

bool finishExtrusionSurface(const SplineCageData& profile,
                            SplineCageData& data,
                            const std::vector<ExtrudeCopyRecord>& copies,
                            bool startCap,
                            bool endCap,
                            GeneratedCellPlan& outPlan) {
    cage_resolver::ResolveResult source;
    if (!resolveSourceCaps(profile, source)) return false;
    std::vector<PendingFace> faces;
    for (const auto& copy : copies) {
        const size_t count = copy.spanSources.size();
        const size_t levels = copy.profiles.size();
        for (size_t level = 0; level + 1 < levels; ++level) {
            for (size_t i = 0; i < count; ++i) {
                PendingFace pf;
                pf.loops.push_back({
                    {copy.profiles[level][i], false},
                    {copy.rails[((i + 1u) % count) * (levels - 1u) + level], false},
                    {copy.profiles[level + 1u][i], true},
                    {copy.rails[i * (levels - 1u) + level], true},
                });
                faces.push_back(std::move(pf));
            }
        }
    }
    for (int endIdx = 0; endIdx < 2; ++endIdx) {
        const bool isStart = endIdx == 0;
        const bool capEnabled = isStart ? startCap : endCap;
        if (!capEnabled) {
            for (const auto& copy : copies) {
                const auto& edges = isStart ? copy.bottomEdges : copy.topEdges;
                for (u32 e : edges) {
                    data.segments[e].hasBoundary = true;
                    data.segments[e].boundary = true;
                }
            }
        }
        std::vector<RingCapSpec> rings;
        for (const auto& copy : copies) {
            RingCapSpec r;
            r.sources.insert(copy.spanSources.begin(), copy.spanSources.end());
            const auto& edges = isStart ? copy.bottomEdges : copy.topEdges;
            for (u32 e : edges) r.refs.push_back({e, false});
            rings.push_back(std::move(r));
        }
        std::vector<PendingFace> caps;
        if (!buildRingCaps(data, source.fills, rings, caps)) return false;
        faces.insert(faces.end(), std::make_move_iterator(caps.begin()), std::make_move_iterator(caps.end()));
    }
    return finishConstructedSurface(data, faces, "extrude", outPlan);
}

// =============================================================================
// Extrude (ue, nt, tt)
// =============================================================================

struct ExtrudeLevelSpec {
    f64 inset = 0.0;
    f64 z = 0.0;
    std::vector<std::array<Vec3d, 4>> curves;
};

struct ExtrudeComposeSpec {
    TopologyCycle cycle;
    Vec3d normal{};
    std::vector<ExtrudeLevelSpec> levels;
};

bool composeExtrudeContourCage(const SplineCageData& profile,
                               std::vector<ExtrudeComposeSpec>& specs,
                               const ExtrudeGenOptions& opts,
                               SplineCageData& outData,
                               GeneratedCellPlan& outPlan,
                               std::string* outError) {
    bool hasAny = false;
    Vec3d firstPt{};
    f64 maxExtent = 1.0;
    for (const auto& sp : specs) {
        for (const auto& lv : sp.levels) {
            for (const auto& cp : lv.curves) {
                for (const auto& p : cp) {
                    if (!hasAny) { firstPt = p; hasAny = true; }
                    else maxExtent = std::max(maxExtent, dist3(p, firstPt));
                }
            }
        }
    }
    const f64 tol = std::max(1e-9, 1e-10 * maxExtent);

    struct Piece {
        CycleEdgeRef ref;
        f64 t0 = 0.0;
        f64 t1 = 1.0;
        std::vector<std::array<Vec3d, 4>> curves;
    };

    outData = makeEmptyCage(profile.approxAngle);
    std::vector<ExtrudeCopyRecord> copies;
    copies.reserve(specs.size());

    for (auto& sp : specs) {
        std::vector<Piece> pieces;
        pieces.reserve(sp.cycle.edges.size());
        for (size_t n = 0; n < sp.cycle.edges.size(); ++n) {
            Piece pc;
            pc.ref = sp.cycle.edges[n];
            for (const auto& lv : sp.levels) pc.curves.push_back(lv.curves[n]);
            pieces.push_back(std::move(pc));
        }
        if (sp.levels.size() > 1u && pieces.size() == 2u) {
            std::vector<Piece> split;
            split.reserve(4);
            for (const auto& pc : pieces) {
                std::vector<std::array<Vec3d, 4>> leftC, rightC;
                leftC.reserve(pc.curves.size());
                rightC.reserve(pc.curves.size());
                for (const auto& cv : pc.curves) {
                    const auto [l, r] = spline_authoring::cubicSplitAt(cv, 0.5);
                    leftC.push_back(l);
                    rightC.push_back(r);
                }
                split.push_back({pc.ref, 0.0, 0.5, std::move(leftC)});
                split.push_back({pc.ref, 0.5, 1.0, std::move(rightC)});
            }
            pieces = std::move(split);
        }

        struct RingOut {
            std::vector<u32> verts;
            std::vector<u32> edges;
        };
        std::vector<RingOut> rings;
        rings.reserve(sp.levels.size());
        for (size_t lv = 0; lv < sp.levels.size(); ++lv) {
            const u32 seq = addSequence(outData, true);
            RingOut ro;
            ro.verts.reserve(pieces.size());
            ro.edges.reserve(pieces.size());
            for (const auto& pc : pieces) ro.verts.push_back(addVertex(outData, pc.curves[lv][0]));
            for (size_t i = 0; i < pieces.size(); ++i) {
                const auto& pc = pieces[i];
                const auto& cv = pc.curves[lv];
                const u32 va = ro.verts[i];
                const u32 vb = ro.verts[(i + 1u) % pieces.size()];
                if (dist3(cv[3], outData.vertices[vb].pos) > std::max(tol, 1e-7 * maxExtent)) {
                    if (outError) *outError = "Extrude profile has disconnected cubic pieces";
                    return false;
                }
                const u32 seg = addSegment(outData, seq, va, vb, cv[1] - cv[0], cv[2] - cv[3]);
                outData.segments[seg].hasSoft = true;
                outData.segments[seg].soft = profile.segments[pc.ref.id].soft;
                copyApprox(profile, pc.ref.id, outData, seg);
                ro.edges.push_back(seg);
            }
            rings.push_back(std::move(ro));
        }

        std::vector<u32> rails;
        const f64 railAngle = clampAngleDeg(profile.approxAngle);
        for (size_t i = 0; i < pieces.size(); ++i) {
            const u32 seq = addSequence(outData, false);
            for (size_t u = 0; u + 1 < rings.size(); ++u) {
                const u32 va = rings[u].verts[i];
                const u32 vb = rings[u + 1u].verts[i];
                const Vec3d pa = outData.vertices[va].pos;
                const Vec3d pb = outData.vertices[vb].pos;
                const Vec3d d = pb - pa;
                if (len3(d) <= tol) {
                    if (outError) *outError = "Extrude generated a collapsed rail";
                    return false;
                }
                Vec3d ha = d * (1.0 / 3.0);
                Vec3d hb = d * (-1.0 / 3.0);
                const auto& lvA = sp.levels[u];
                const auto& lvB = sp.levels[u + 1u];
                const bool roundStart = opts.startRound && lvA.inset > tol && lvB.inset <= tol;
                const bool roundEnd = opts.endRound && lvA.inset <= tol && lvB.inset > tol;
                if (roundStart || roundEnd) {
                    const f64 inset = roundStart ? lvA.inset : lvB.inset;
                    const Vec3d s = (roundStart ? pa : pb) - sp.normal * (roundStart ? lvA.z : lvB.z)
                                  - ((roundStart ? pb : pa) - sp.normal * (roundStart ? lvB.z : lvA.z));
                    if (roundStart) {
                        ha = s * (-kRoundQuarterKappa);
                        hb = sp.normal * (-inset * kRoundQuarterKappa);
                    } else {
                        ha = sp.normal * (inset * kRoundQuarterKappa);
                        hb = s * (-kRoundQuarterKappa);
                    }
                }
                const u32 seg = addSegment(outData, seq, va, vb, ha, hb);
                outData.segments[seg].hasSoft = true;
                outData.segments[seg].soft = true;
                copyApprox(profile, pieces[i].ref.id, outData, seg);
                if (roundStart || roundEnd) {
                    outData.segments[seg].approxAngle = railAngle;
                }
                rails.push_back(seg);
            }
        }

        ExtrudeCopyRecord rec;
        for (const auto& pc : pieces) rec.spanSources.push_back(pc.ref.id);
        rec.bottomEdges = rings[0].edges;
        rec.topEdges = rings.back().edges;
        for (const auto& r : rings) rec.profiles.push_back(r.edges);
        rec.rails = std::move(rails);
        copies.push_back(std::move(rec));
    }

    if (!spline_authoring::validateSplineEdit(outData, outError, true)) return false;
    stripStraightHandles(outData);
    finishExtrusionSurface(profile, outData, copies, opts.startCap, opts.endCap, outPlan);
    return true;
}

bool buildExtrudeContourCage(const SplineCageData& profile,
                             Vec3d offsetVec,
                             const ExtrudeGenOptions& opts,
                             SplineCageData& outData,
                             GeneratedCellPlan& outPlan,
                             std::string* outError) {
    if (!finite3(offsetVec)) {
        if (outError) *outError = "Extrude offset must be a finite 3D vector";
        return false;
    }
    const auto topo = resolveSplineTopology(profile);
    if (topo.planarContours.empty()) {
        if (outError) *outError = "Extrude needs at least one closed planar contour";
        return false;
    }
    for (const auto& c : topo.contours) {
        if (!c.planar) {
            if (outError) *outError = "Extrude profile must be planar";
            return false;
        }
    }
    const f64 dist = len3(offsetVec);
    std::vector<ExtrudeComposeSpec> specs;
    specs.reserve(topo.planarContours.size());
    for (const auto& cyc : topo.planarContours) {
        if (dist > 1e-9 && std::abs(dot(cyc.plane.normal, offsetVec)) < 1e-9 * dist) {
            if (outError) *outError = "Extrude offset lies in the profile plane";
            return false;
        }
        std::vector<std::array<Vec3d, 4>> curves;
        curves.reserve(cyc.edges.size());
        for (const auto& er : cyc.edges) {
            auto cp = segmentCp(profile, er.id);
            if (er.reversed) cp = reverseCp(cp);
            curves.push_back(cp);
        }
        ExtrudeComposeSpec sp;
        sp.cycle = cyc;
        sp.normal = dist > 1e-9 ? (offsetVec * (1.0 / dist)) : cyc.plane.normal;
        sp.levels.push_back({0.0, 0.0, curves});
        if (dist > 1e-9) {
            std::vector<std::array<Vec3d, 4>> topCurves = curves;
            for (auto& cp : topCurves) {
                for (auto& p : cp) p = p + offsetVec;
            }
            sp.levels.push_back({0.0, dist, std::move(topCurves)});
        }
        specs.push_back(std::move(sp));
    }
    return composeExtrudeContourCage(profile, specs, opts, outData, outPlan, outError);
}

// Both planar and spatial extrusions have the same authored ring IDs, rail
// order and control handles. Build the second ring in its final storage.
bool appendExtrusionRings(const SplineCageData& profile, Vec3d delta,
                          SplineCageData& cage, std::string* error) {
    const u64 vertices = profile.vertices.size(), spans = profile.segments.size();
    const u64 sequences = profile.sequences.size();
    cage = makeEmptyCage(profile.approxAngle);
    ExpansionBudget budget{ExpansionBudget::remainingBytes()};
    if (vertices * 2u + cage.nextId > kInvalidU32 || spans * 2u + vertices > kInvalidU32 ||
        sequences * 2u + vertices > kInvalidU32 ||
        !budget.reserve(cage.vertices, vertices * 2u) ||
        !budget.reserve(cage.segments, spans * 2u + vertices) ||
        !budget.reserve(cage.sequences, sequences * 2u + vertices)) {
        if (error) *error = "Extrusion exceeds available control storage";
        return false;
    }
    appendPrefixedCage(cage, profile, "bottom:");
    appendPrefixedCage(cage, profile, "top:");
    for (size_t i = profile.vertices.size(); i < cage.vertices.size(); ++i) {
        if (!ExtrusionPlan::translateControl(cage.vertices[i].pos, delta)) {
            if (error) *error = "Extruded control must be finite";
            return false;
        }
    }
    return true;
}

u32 appendExtrusionRail(SplineCageData& cage, u32 bottom, u32 top, bool boundary) {
    const u32 sequence = addSequence(cage, false);
    const u32 id = addSegment(cage, sequence, bottom, top);
    cage.segments[id].hasBoundary = true;
    cage.segments[id].boundary = boundary;
    return id;
}

bool buildOpenExtrudeCage(const SplineCageData& profile,
                          Vec3d offsetVec,
                          const ExtrudeGenOptions& opts,
                          SplineCageData& outData,
                          GeneratedCellPlan& outPlan,
                          std::string* outError) {
    if (!std::isfinite(offsetVec.x) || !std::isfinite(offsetVec.y) || !std::isfinite(offsetVec.z)) {
        if (outError) *outError = "Extrude offset must be finite";
        return false;
    }
    if (len3(offsetVec) <= 1e-9) {
        outData = profile;
        outPlan = {};
        return true;
    }
    if (!appendExtrusionRings(profile, offsetVec, outData, outError)) return false;
    const u32 nSeg = static_cast<u32>(profile.segments.size());
    const u32 nVert = static_cast<u32>(profile.vertices.size());

    std::vector<u32> degree(nVert, 0);
    for (const auto& e : profile.segments) {
        ++degree[e.a];
        ++degree[e.b];
    }
    std::vector<u32> rails(nVert, kInvalidU32);
    for (u32 v = 0; v < nVert; ++v) {
        if (degree[v] == 0u) continue;
        rails[v] = appendExtrusionRail(outData, v, nVert + v, degree[v] == 1u);
    }
    stripStraightHandles(outData);
    std::vector<PendingFace> faces;
    for (u32 i = 0; i < nSeg; ++i) {
        const auto& e = profile.segments[i];
        PendingFace pf;
        pf.loops.push_back({
            {i, false},
            {rails[e.b], false},
            {nSeg + i, true},
            {rails[e.a], true},
        });
        faces.push_back(std::move(pf));
    }
    cage_resolver::ResolveResult srcCaps;
    if (resolveSourceCaps(profile, srcCaps)) {
        for (int endIdx = 0; endIdx < 2; ++endIdx) {
            const bool isBottom = endIdx == 0;
            if (!(isBottom ? opts.startCap : opts.endCap)) {
                for (u32 i = 0; i < nSeg; ++i) {
                    const u32 eIdx = isBottom ? i : (nSeg + i);
                    outData.segments[eIdx].hasBoundary = true;
                    outData.segments[eIdx].boundary = true;
                }
            }
            std::vector<std::optional<LoopRefList>> map(nSeg);
            for (u32 i = 0; i < nSeg; ++i) {
                map[i] = LoopRefList{{isBottom ? i : (nSeg + i), false}};
            }
            std::vector<PendingFace> caps;
            if (buildMappedCaps(outData, srcCaps.fills, map, caps)) {
                faces.insert(faces.end(), std::make_move_iterator(caps.begin()), std::make_move_iterator(caps.end()));
            }
        }
    }
    finishConstructedSurface(outData, faces, "extrude", outPlan);
    if (outError) outError->clear();
    return true;
}

bool pointInPoly2D(Vec2d pt, const std::vector<Vec2d>& poly) {
    bool inside = false;
    const size_t n = poly.size();
    for (size_t r = 0, s = n - 1u; r < n; s = r++) {
        const Vec2d a = poly[r];
        const Vec2d b = poly[s];
        if ((b.y > pt.y) != (a.y > pt.y) &&
            pt.x < b.x + (pt.y - b.y) * (a.x - b.x) / (a.y - b.y)) {
            inside = !inside;
        }
    }
    return inside;
}

bool buildExtrudeFilletCage(const SplineCageData& profile,
                            const ExtrudeGenOptions& opts,
                            SplineCageData& outData,
                            GeneratedCellPlan& outPlan,
                            std::string* outError) {
    const auto topo = resolveSplineTopology(profile);
    if (topo.planarContours.empty()) {
        if (outError) *outError = "Extrude profile must contain a closed planar contour";
        return false;
    }
    const f64 offsetMag = std::abs(opts.offset);
    if (offsetMag <= 1e-9) {
        if (outError) *outError = "Extrude offset must be non-zero";
        return false;
    }
    const f64 fSize = std::min(std::max(0.0, opts.startCap ? opts.startFillet : 0.0), 0.5 * offsetMag);
    const f64 dSize = std::min(std::max(0.0, opts.endCap ? opts.endFillet : 0.0), 0.5 * offsetMag);

    // Collect unique segment IDs in sorted ID order (matching JS nt).
    std::set<std::string> segNameSet;
    std::unordered_map<std::string, u32> segNameToIdx;
    for (const auto& cyc : topo.planarContours) {
        for (const auto& er : cyc.edges) {
            segNameSet.insert(profile.segments[er.id].id);
            segNameToIdx[profile.segments[er.id].id] = er.id;
        }
    }
    std::vector<u32> selected;
    for (const auto& nm : segNameSet) selected.push_back(segNameToIdx[nm]);

    // Build chains over selected segments.
    std::unordered_set<u32> selSet(selected.begin(), selected.end());
    std::unordered_map<std::string, std::vector<u32>> adjByName;
    for (u32 sid : selected) {
        const auto& s = profile.segments[sid];
        adjByName[profile.vertices[s.a].id].push_back(sid);
        adjByName[profile.vertices[s.b].id].push_back(sid);
    }
    for (auto& [k, v] : adjByName) {
        std::sort(v.begin(), v.end(), [&](u32 a, u32 b) { return profile.segments[a].id < profile.segments[b].id; });
        if (v.size() > 2u) {
            if (outError) *outError = "Outline: branched-selection";
            return false;
        }
    }
    std::unordered_set<u32> usedEdges;
    std::vector<OrderedChain> chains;
    auto walkChain = [&](const std::string& startName) {
        OrderedChain ch;
        std::string cur = startName;
        for (;;) {
            auto it = adjByName.find(cur);
            if (it == adjByName.end()) break;
            u32 pick = kInvalidU32;
            for (u32 sid : it->second) {
                if (selSet.count(sid) && !usedEdges.count(sid)) { pick = sid; break; }
            }
            if (pick == kInvalidU32) break;
            usedEdges.insert(pick);
            const auto& s = profile.segments[pick];
            const bool rev = profile.vertices[s.a].id != cur;
            const u32 fromV = rev ? s.b : s.a;
            const u32 toV = rev ? s.a : s.b;
            ch.edges.push_back({pick, fromV, toV, rev});
            if (ch.vertices.empty()) ch.vertices.push_back(fromV);
            ch.vertices.push_back(toV);
            cur = profile.vertices[toV].id;
            if (cur == startName) break;
        }
        ch.closed = ch.edges.size() > 1u && cur == startName;
        if (ch.closed && !ch.vertices.empty()) ch.vertices.pop_back();
        chains.push_back(std::move(ch));
    };
    std::vector<std::string> openStarts;
    for (const auto& [nm, list] : adjByName) {
        if (list.size() == 1u) openStarts.push_back(nm);
    }
    std::sort(openStarts.begin(), openStarts.end());
    for (const auto& nm : openStarts) {
        bool avail = false;
        for (u32 sid : adjByName[nm]) if (!usedEdges.count(sid)) avail = true;
        if (avail) walkChain(nm);
    }
    while (usedEdges.size() < selected.size()) {
        u32 nextSeg = kInvalidU32;
        for (u32 sid : selected) if (!usedEdges.count(sid)) { nextSeg = sid; break; }
        const auto& s = profile.segments[nextSeg];
        const std::string& na = profile.vertices[s.a].id;
        const std::string& nb = profile.vertices[s.b].id;
        walkChain(na < nb ? na : nb);
    }

    std::vector<Vec3d> allPts;
    for (const auto& ch : chains) {
        for (const auto& er : ch.edges) {
            const auto cp = segmentCp(profile, er.id);
            allPts.insert(allPts.end(), cp.begin(), cp.end());
        }
    }
    if (allPts.empty()) {
        if (outError) *outError = "Outline: degenerate-selection";
        return false;
    }
    const Vec3d hintNormal = unit3(topo.planarContours[0].plane.normal);
    Vec3d centroid{};
    for (const auto& p : allPts) centroid = centroid + p;
    centroid = centroid * (1.0 / static_cast<f64>(allPts.size()));
    f64 radius = 1.0;
    for (const auto& p : allPts) radius = std::max(radius, dist3(p, centroid));
    const f64 planeTol = std::max(1e-7, 1e-6 * radius);
    f64 maxPlaneErr = 0.0;
    for (const auto& p : allPts) maxPlaneErr = std::max(maxPlaneErr, std::abs(dot(p - centroid, hintNormal)));
    if (maxPlaneErr > planeTol) {
        if (outError) *outError = "Outline: non-planar-selection";
        return false;
    }
    const Vec3d axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    int minAxis = 0;
    for (int i = 1; i < 3; ++i) {
        if (std::abs(dot(hintNormal, axes[i])) < std::abs(dot(hintNormal, axes[minAxis]))) minAxis = i;
    }
    const Vec3d refAxis = axes[minAxis];
    const Vec3d uAxis = unit3(refAxis - hintNormal * dot(refAxis, hintNormal));
    const Vec3d vAxis = unit3(cross(hintNormal, uAxis));
    const Vec3d planeOrigin = hintNormal * dot(allPts[0], hintNormal);

    auto project2D = [&](Vec3d p) -> Vec2d {
        const Vec3d d = p - planeOrigin;
        return {dot(d, uAxis), dot(d, vAxis)};
    };
    std::vector<spline_outline::OutlineInputPath> inputPaths;
    inputPaths.reserve(chains.size());
    for (const auto& ch : chains) {
        spline_outline::OutlineInputPath ip;
        ip.closed = ch.closed;
        for (const auto& er : ch.edges) {
            auto cp = segmentCp(profile, er.id);
            if (er.reversed) cp = reverseCp(cp);
            spline_outline::OutlineInputCurve ic;
            ic.id = profile.segments[er.id].id;
            for (int k = 0; k < 4; ++k) ic.cp[k] = project2D(cp[k]);
            ic.soft = profile.segments[er.id].soft;
            ip.curves.push_back(std::move(ic));
        }
        inputPaths.push_back(std::move(ip));
    }

    spline_outline::PreparedOutline prepared;
    if (!spline_outline::prepareOutline(inputPaths, -1.0, prepared, outError)) return false;

    const Vec3d normal = hintNormal * (opts.offset < 0.0 ? -1.0 : 1.0);
    auto lift3D = [&](Vec2d p, f64 z) -> Vec3d {
        return planeOrigin + uAxis * p.x + vAxis * p.y + normal * z;
    };

    struct ProfileCurve2D {
        u32 segIdx = 0;
        std::string id;
        std::array<Vec2d, 4> cp{};
    };
    std::vector<std::vector<ProfileCurve2D>> loops2D(prepared.paths.size());
    std::vector<std::vector<Vec2d>> flatPolys(prepared.paths.size());
    const f64 flatTol = prepared.tol * prepared.scale;
    for (size_t i = 0; i < prepared.paths.size(); ++i) {
        for (const auto& ic : prepared.paths[i].curves) {
            std::array<Vec2d, 4> wcp{};
            for (int k = 0; k < 4; ++k) wcp[k] = prepared.toWorld(ic.cp[k]);
            loops2D[i].push_back({segNameToIdx[ic.id], ic.id, wcp});
            std::vector<spline_outline::FlattenedPoint2D> flat;
            if (!spline_outline::flattenCubic2D(wcp, flatTol, flat, outError)) return false;
            for (size_t j = 0; j + 1 < flat.size(); ++j) flatPolys[i].push_back(flat[j].p);
        }
    }
    for (size_t i = 0; i < loops2D.size(); ++i) {
        int depth = 0;
        if (!flatPolys[i].empty()) {
            const Vec2d probe = flatPolys[i][0];
            for (size_t j = 0; j < loops2D.size(); ++j) {
                if (i != j && pointInPoly2D(probe, flatPolys[j])) ++depth;
            }
        }
        const f64 area = spline_outline::polygonArea2D(flatPolys[i]);
        if ((area > 0.0) != (depth % 2 == 0)) {
            std::reverse(loops2D[i].begin(), loops2D[i].end());
            for (auto& c : loops2D[i]) {
                c.cp = {c.cp[3], c.cp[2], c.cp[1], c.cp[0]};
            }
        }
    }

    const f64 insetTolerance = std::max(1e-7, 8.0 * prepared.tol * prepared.scale);
    Vec2d bmin{std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
    Vec2d bmax{-bmin.x, -bmin.y};
    for (const auto& poly : flatPolys) {
        for (const auto& p : poly) {
            bmin.x = std::min(bmin.x, p.x); bmin.y = std::min(bmin.y, p.y);
            bmax.x = std::max(bmax.x, p.x); bmax.y = std::max(bmax.y, p.y);
        }
    }

    auto validateInset = [&](const spline_outline::OutlineResult& res, f64 size) -> bool {
        for (const auto& loop : res.loops) {
            for (const auto& piece : loop.pieces) {
                for (f64 param : {0.0, 0.5}) {
                    const Vec2d pt = spline_outline::evalCubic2D(piece.cp, param);
                    bool inside = false;
                    f64 dist2 = std::numeric_limits<f64>::infinity();
                    for (const auto& poly : flatPolys) {
                        const size_t n = poly.size();
                        for (size_t j = 0; j < n; ++j) {
                            const Vec2d a = poly[j];
                            const Vec2d b = poly[(j + 1u) % n];
                            const f64 dx = b.x - a.x;
                            const f64 dy = b.y - a.y;
                            const f64 l2 = dx * dx + dy * dy;
                            const f64 t = l2 != 0.0 ? std::max(0.0, std::min(1.0, ((pt.x - a.x) * dx + (pt.y - a.y) * dy) / l2)) : 0.0;
                            const f64 ex = pt.x - a.x - t * dx;
                            const f64 ey = pt.y - a.y - t * dy;
                            dist2 = std::min(dist2, ex * ex + ey * ey);
                            if ((a.y > pt.y) != (b.y > pt.y) && pt.x < a.x + (pt.y - a.y) * dx / dy) {
                                inside = !inside;
                            }
                        }
                    }
                    const f64 dist = std::sqrt(dist2);
                    if ((!inside && dist > insetTolerance) || dist + insetTolerance < size) {
                        if (outError) *outError = "Extrude bevel is too large: the inset cap leaves the profile's filled region";
                        return false;
                    }
                }
            }
        }
        return true;
    };

    std::unordered_map<f64, spline_outline::OutlineResult> offsetCache;
    auto getOffset = [&](f64 size, const spline_outline::OutlineResult*& outRes) -> bool {
        auto it = offsetCache.find(size);
        if (it == offsetCache.end()) {
            const f64 minDim = std::min(bmax.x - bmin.x, bmax.y - bmin.y);
            if (size > 0.5 * minDim + insetTolerance) {
                if (outError) *outError = "Extrude bevel is too large: the inset cap collapses";
                return false;
            }
            spline_outline::OutlineResult res;
            if (!spline_outline::offsetOutline(prepared, -size, 4.0, res, outError)) return false;
            if (!validateInset(res, size)) return false;
            it = offsetCache.emplace(size, std::move(res)).first;
        }
        outRes = &it->second;
        return true;
    };

    struct RunGroup {
        std::string id;
        std::vector<std::array<Vec2d, 4>> curves;
    };
    using InsetMap = std::unordered_map<size_t, std::vector<RunGroup>>;
    auto mapInset = [&](const spline_outline::OutlineResult& res, InsetMap& outMap) -> bool {
        if (res.loops.size() != loops2D.size()) return false;
        outMap.clear();
        for (const auto& loop : res.loops) {
            std::unordered_set<std::string> srcIds;
            for (const auto& pc : loop.pieces) {
                if (segNameToIdx.count(pc.source)) srcIds.insert(pc.source);
            }
            if (srcIds.empty()) return false;
            int foundLoop = -1;
            for (size_t i = 0; i < loops2D.size(); ++i) {
                bool all = true;
                for (const auto& sid : srcIds) {
                    bool hit = false;
                    for (const auto& c : loops2D[i]) if (c.id == sid) { hit = true; break; }
                    if (!hit) { all = false; break; }
                }
                if (all) { foundLoop = static_cast<int>(i); break; }
            }
            if (foundLoop < 0 || outMap.count(static_cast<size_t>(foundLoop))) return false;
            auto pieces = loop.pieces;
            size_t firstAuth = 0;
            for (size_t i = 0; i < pieces.size(); ++i) {
                if (segNameToIdx.count(pieces[i].source)) { firstAuth = i; break; }
            }
            std::rotate(pieces.begin(), pieces.begin() + static_cast<ptrdiff_t>(firstAuth), pieces.end());
            std::vector<RunGroup> groups;
            for (const auto& pc : pieces) {
                if (groups.empty() || (groups.back().id != pc.source && segNameToIdx.count(pc.source))) {
                    groups.push_back({pc.source, {pc.cp}});
                } else {
                    groups.back().curves.push_back(pc.cp);
                }
            }
            if (groups.size() > 1u && groups.front().id == groups.back().id) {
                auto merged = groups.back().curves;
                merged.insert(merged.end(), groups.front().curves.begin(), groups.front().curves.end());
                groups.front().curves = std::move(merged);
                groups.pop_back();
            }
            std::vector<int> order;
            std::unordered_set<int> seenOrder;
            for (const auto& g : groups) {
                int idx = -1;
                for (size_t i = 0; i < loops2D[foundLoop].size(); ++i) {
                    if (loops2D[foundLoop][i].id == g.id) { idx = static_cast<int>(i); break; }
                }
                if (idx < 0 || seenOrder.count(idx)) return false;
                seenOrder.insert(idx);
                order.push_back(idx);
            }
            int drops = 0;
            for (size_t i = 0; i < order.size(); ++i) {
                if (order[(i + 1u) % order.size()] <= order[i]) ++drops;
            }
            if (drops != 1) return false;
            outMap[static_cast<size_t>(foundLoop)] = std::move(groups);
        }
        return true;
    };

    InsetMap startMap, endMap;
    bool hasStart = false, hasEnd = false;
    if (fSize > 0.0) {
        const spline_outline::OutlineResult* r = nullptr;
        if (!getOffset(fSize, r)) return false;
        if (!mapInset(*r, startMap)) {
            if (outError) *outError = "Extrude bevel is too large: the inset cap changes topology and can no longer remain one planar contour set";
            return false;
        }
        hasStart = true;
    }
    if (dSize > 0.0) {
        const spline_outline::OutlineResult* r = nullptr;
        if (!getOffset(dSize, r)) return false;
        if (!mapInset(*r, endMap)) {
            if (outError) *outError = "Extrude bevel is too large: the inset cap changes topology and can no longer remain one planar contour set";
            return false;
        }
        hasEnd = true;
    }

    auto hasAnchor = [](const InsetMap& map, size_t loopIdx, const std::string& id) {
        auto it = map.find(loopIdx);
        if (it == map.end()) return false;
        for (const auto& g : it->second) if (g.id == id) return true;
        return false;
    };
    bool anchorsOk = true;
    for (size_t D = 0; D < loops2D.size() && anchorsOk; ++D) {
        size_t kept = 0;
        for (const auto& c : loops2D[D]) {
            if ((!hasStart || hasAnchor(startMap, D, c.id)) && (!hasEnd || hasAnchor(endMap, D, c.id))) {
                ++kept;
            }
        }
        if (kept < 2u) anchorsOk = false;
    }
    if (!anchorsOk) {
        if (outError) *outError = "Extrude bevel is too large: the inset cap changes topology and can no longer remain one planar contour set";
        return false;
    }

    struct ArcGroup {
        std::vector<std::array<Vec2d, 4>> curves;
        std::vector<f64> knots;
    };
    auto makeArcGroup = [](std::vector<std::array<Vec2d, 4>> curves) -> ArcGroup {
        std::vector<f64> lens;
        f64 total = 0.0;
        for (const auto& c : curves) {
            f64 l = 0.0;
            Vec2d prev = c[0];
            for (int r = 1; r <= 16; ++r) {
                const Vec2d s = spline_outline::evalCubic2D(c, static_cast<f64>(r) / 16.0);
                l += hypot2(s.x - prev.x, s.y - prev.y);
                prev = s;
            }
            lens.push_back(l);
            total += l;
        }
        ArcGroup ag;
        ag.curves = std::move(curves);
        ag.knots.push_back(0.0);
        for (f64 l : lens) ag.knots.push_back(ag.knots.back() + (total != 0.0 ? l / total : 0.0));
        ag.knots.back() = 1.0;
        return ag;
    };
    auto sliceGroup = [](const ArcGroup& ag, f64 t0, f64 t1) -> std::array<Vec2d, 4> {
        size_t r = 0;
        while (r + 1u < ag.curves.size() && t0 >= ag.knots[r + 1u] - 1e-10) ++r;
        const f64 s = ag.knots[r];
        const f64 o = ag.knots[r + 1u];
        const f64 denom = (o - s);
        const f64 u0 = std::max(0.0, std::min(1.0, (t0 - s) / denom));
        const f64 u1 = std::max(0.0, std::min(1.0, (t1 - s) / denom));
        return spline_outline::sliceCubic2D(ag.curves[r], u0, u1);
    };

    std::vector<ExtrudeComposeSpec> composeSpecs;
    for (size_t D = 0; D < loops2D.size(); ++D) {
        const auto& B = loops2D[D];
        std::vector<RunGroup> baseGroups;
        for (const auto& c : B) baseGroups.push_back({c.id, {c.cp}});
        std::vector<std::string> anchors;
        for (const auto& c : B) {
            if ((!hasStart || hasAnchor(startMap, D, c.id)) && (!hasEnd || hasAnchor(endMap, D, c.id))) {
                anchors.push_back(c.id);
            }
        }
        if (anchors.size() < 2u) {
            if (outError) *outError = "Extrude: offset has too few stable correspondence anchors";
            return false;
        }
        auto buildGroups = [&](const std::vector<RunGroup>& rg) -> std::vector<ArcGroup> {
            std::vector<ArcGroup> out;
            out.reserve(anchors.size());
            for (size_t n = 0; n < anchors.size(); ++n) {
                const std::string& t = anchors[n];
                const std::string& r = anchors[(n + 1u) % anchors.size()];
                size_t s = 0;
                for (size_t i = 0; i < rg.size(); ++i) if (rg[i].id == t) { s = i; break; }
                std::vector<std::array<Vec2d, 4>> merged;
                size_t a = s;
                do {
                    merged.insert(merged.end(), rg[a].curves.begin(), rg[a].curves.end());
                    a = (a + 1u) % rg.size();
                } while (rg[a].id != r && a != s);
                out.push_back(makeArcGroup(std::move(merged)));
            }
            return out;
        };
        struct LevelWork {
            f64 inset = 0.0;
            f64 z = 0.0;
            std::vector<ArcGroup> groups;
            std::vector<std::array<Vec3d, 4>> curves;
        };
        std::vector<LevelWork> levels;
        auto pushLevel = [&](f64 inset, f64 z, const std::vector<RunGroup>& rg) {
            if (!levels.empty() && levels.back().inset == inset && levels.back().z == z) return;
            levels.push_back({inset, z, buildGroups(rg), {}});
        };
        pushLevel(fSize, 0.0, hasStart ? startMap[D] : baseGroups);
        pushLevel(0.0, fSize, baseGroups);
        pushLevel(0.0, offsetMag - dSize, baseGroups);
        pushLevel(dSize, offsetMag, hasEnd ? endMap[D] : baseGroups);

        std::vector<CycleEdgeRef> edges;
        for (size_t Q = 0; Q < anchors.size(); ++Q) {
            std::vector<f64> knots;
            for (const auto& lv : levels) {
                knots.insert(knots.end(), lv.groups[Q].knots.begin(), lv.groups[Q].knots.end());
            }
            std::sort(knots.begin(), knots.end());
            std::vector<f64> uniq;
            for (f64 k : knots) {
                if (uniq.empty() || k - uniq.back() > 1e-9) uniq.push_back(k);
            }
            const u32 sid = segNameToIdx[anchors[Q]];
            for (size_t X = 0; X + 1 < uniq.size(); ++X) {
                edges.push_back({sid, 0u, 0u, false});
                for (auto& lv : levels) {
                    const auto c2 = sliceGroup(lv.groups[Q], uniq[X], uniq[X + 1u]);
                    std::array<Vec3d, 4> c3{};
                    for (int k = 0; k < 4; ++k) c3[k] = lift3D(c2[k], lv.z);
                    lv.curves.push_back(c3);
                }
            }
        }
        ExtrudeComposeSpec sp;
        sp.cycle.id = std::to_string(D);
        sp.cycle.edges = std::move(edges);
        sp.normal = normal;
        for (auto& lv : levels) sp.levels.push_back({lv.inset, lv.z, std::move(lv.curves)});
        composeSpecs.push_back(std::move(sp));
    }

    return composeExtrudeContourCage(profile, composeSpecs, opts, outData, outPlan, outError);
}

// =============================================================================
// Direct planar extrusion
// =============================================================================

bool buildExtrusionCageDirect(const SplineCageData& profile,
                              Vec3d delta,
                              const ExtrudeGenOptions& opts,
                              std::span<const u32> ends,
                              SplineCageData& outData, std::string* outError) {
    if (!appendExtrusionRings(profile, delta, outData, outError)) return false;
    const u32 nSeg = static_cast<u32>(profile.segments.size());
    const u32 nVert = static_cast<u32>(profile.vertices.size());
    for (u32 i = 0; i < nSeg; ++i) {
        if (!opts.startCap) {
            outData.segments[i].hasBoundary = true;
            outData.segments[i].boundary = true;
        }
        if (!opts.endCap) {
            outData.segments[nSeg + i].hasBoundary = true;
            outData.segments[nSeg + i].boundary = true;
        }
    }
    for (u32 v = 0; v < nVert; ++v) {
        const bool boundary = !ends.empty() && ends.front() == v;
        appendExtrusionRail(outData, v, nVert + v, boundary);
        if (boundary) ends = ends.subspan(1);
    }
    return true;
}

// =============================================================================
// Lathe (lt)
// =============================================================================

inline Vec3d rotateY(Vec3d p, f64 angle) {
    const f64 c = std::cos(angle);
    const f64 s = std::sin(angle);
    return {c * p.x + s * p.z, p.y, -s * p.x + c * p.z};
}

bool buildLatheCage(const SplineCageData& input,
                    const LatheGenOptions& opts,
                    SplineCageData& outData,
                    GeneratedCellPlan& outPlan,
                    std::string* outError) {
    outPlan = {};
    SplineCageData profile = input;
    f64 scale = 1.0;
    for (const auto& v : profile.vertices) {
        scale = std::max({scale, std::abs(v.pos.x), std::abs(v.pos.y), std::abs(v.pos.z)});
    }
    Mat4d axisInv{};
    if (opts.hasAxis) {
        for (int i = 12; i < 15; ++i) scale = std::max(scale, std::abs(opts.axis.m[i]));
        if (!invertMat4d(opts.axis, axisInv)) {
            if (outError) *outError = "Lathe axis matrix is singular";
            return false;
        }
        transformWholeCage(profile, axisInv);
    }
    const f64 angleDeg = std::max(0.0, std::min(360.0, std::isfinite(opts.angleDeg) ? opts.angleDeg : 0.0));
    if (angleDeg <= 1e-7) {
        if (outError) *outError = "Lathe angle must be greater than zero";
        return false;
    }
    const f64 totalRad = angleDeg * kDegToRad;
    const bool full = (angleDeg == 360.0);
    const u32 h = static_cast<u32>(std::max(1.0, std::ceil(angleDeg / 90.0 - 1e-10)));
    const u32 f = full ? h : (h + 1u);

    if (profile.segments.empty()) {
        if (outError) *outError = "Lathe needs a non-empty spline profile";
        return false;
    }
    for (const auto& e : profile.segments) {
        if (e.a >= profile.vertices.size() || e.b >= profile.vertices.size()) {
            if (outError) *outError = "Lathe input segment references out-of-range vertex";
            return false;
        }
    }
    std::vector<Vec3d> origCtrl;
    origCtrl.reserve(profile.segments.size() * 4u);
    f64 maxAbs = scale;
    for (u32 i = 0; i < static_cast<u32>(profile.segments.size()); ++i) {
        const auto cp = segmentCp(profile, i);
        for (const auto& p : cp) {
            origCtrl.push_back(p);
            maxAbs = std::max({maxAbs, std::abs(p.x), std::abs(p.y), std::abs(p.z)});
        }
    }
    const f64 m = 64.0 * kEps * maxAbs;
    auto onAxis = [&](Vec3d p) { return hypot2(p.x, p.z) <= m; };
    auto segOnAxis = [&](const std::array<Vec3d, 4>& cp) {
        return onAxis(cp[0]) && onAxis(cp[1]) && onAxis(cp[2]) && onAxis(cp[3]);
    };

    if (!full) {
        const u32 origSegCount = static_cast<u32>(profile.segments.size());
        for (u32 i = 0; i < origSegCount; ++i) {
            const auto cp = segmentCp(profile, i);
            if (onAxis(cp[0]) && onAxis(cp[3]) && !segOnAxis(cp)) {
                f64 bestT = 0.5;
                f64 bestR = -1.0;
                for (f64 t : {0.25, 0.5, 0.75}) {
                    const Vec3d p = spline_sampling::cubicPoint(cp.data(), t);
                    const f64 r = hypot2(p.x, p.z);
                    if (r > bestR) { bestR = r; bestT = t; }
                }
                if (!splitConstructionSpan(profile, i, bestT, outError)) return false;
            }
        }
    }

    const f64 approxAngle = std::max(1.0, std::floor((std::isfinite(profile.approxAngle) && profile.approxAngle != 0.0 ? profile.approxAngle : 10.0) + 0.5));
    std::vector<u32> degree(profile.vertices.size(), 0);
    for (const auto& e : profile.segments) {
        ++degree[e.a];
        ++degree[e.b];
    }
    std::unordered_set<u32> boundaryVerts;
    for (u32 v = 0; v < static_cast<u32>(profile.vertices.size()); ++v) {
        if (degree[v] == 1u) boundaryVerts.insert(v);
    }

    outData = makeEmptyCage(approxAngle);
    std::unordered_map<std::string, u32> vertCache;
    std::unordered_set<u32> usedAxisSegs;
    std::vector<u32> activeVerts;
    std::unordered_set<u32> activeVertSet;
    std::vector<std::optional<SplineCellEdgeRef>> profileCopies(static_cast<size_t>(f) * profile.segments.size());
    std::vector<std::optional<SplineCellEdgeRef>> axisCopies(profile.segments.size());
    std::vector<u32> angularCopies(profile.vertices.size() * static_cast<size_t>(h), kInvalidU32);

    auto getVert = [&](u32 station, u32 vIdx) -> u32 {
        const Vec3d p = profile.vertices[vIdx].pos;
        const bool isAx = onAxis(p);
        const std::string key = (isAx ? std::string("axis") : std::to_string(station)) + ":" + std::to_string(vIdx);
        auto it = vertCache.find(key);
        if (it == vertCache.end()) {
            const Vec3d pos = isAx ? Vec3d{0.0, p.y, 0.0} : rotateY(p, totalRad * static_cast<f64>(station) / static_cast<f64>(h));
            const u32 nv = addVertex(outData, pos);
            it = vertCache.emplace(key, nv).first;
        }
        return it->second;
    };

    for (u32 t = 0; t < f; ++t) {
        const f64 ang = totalRad * static_cast<f64>(t) / static_cast<f64>(h);
        for (const auto& q : profile.sequences) {
            OrderedChain ch;
            if (!orderedSequenceChain(profile, q, ch, outError)) return false;
            bool allOffAxis = true;
            for (const auto& er : ch.edges) {
                if (segOnAxis(segmentCp(profile, er.id))) { allOffAxis = false; break; }
            }
            u32 curSeq = kInvalidU32;
            u32 prevEnd = kInvalidU32;
            for (const auto& er : ch.edges) {
                const auto& srcSeg = profile.segments[er.id];
                const bool isAx = segOnAxis(segmentCp(profile, er.id));
                if (isAx && (full || usedAxisSegs.count(er.id))) {
                    curSeq = kInvalidU32;
                    prevEnd = kInvalidU32;
                    continue;
                }
                if (isAx) usedAxisSegs.insert(er.id);
                const u32 d = getVert(t, er.from);
                const u32 p = getVert(t, er.to);
                if (d == p) continue;
                if (curSeq == kInvalidU32 || prevEnd != d) {
                    curSeq = addSequence(outData, q.closed && allOffAxis);
                }
                const Vec3d ha = rotateY(er.reversed ? srcSeg.hb : srcSeg.ha, ang);
                const Vec3d hb = rotateY(er.reversed ? srcSeg.ha : srcSeg.hb, ang);
                const u32 nv = addSegment(outData, curSeq, d, p, ha, hb);
                outData.segments[nv].hasSoft = true;
                outData.segments[nv].soft = srcSeg.soft;
                copyApprox(profile, er.id, outData, nv);
                profileCopies[static_cast<size_t>(t) * profile.segments.size() + er.id] = SplineCellEdgeRef{nv, er.reversed};
                if (isAx) axisCopies[er.id] = SplineCellEdgeRef{nv, er.reversed};
                prevEnd = p;
                if (activeVertSet.insert(er.from).second) activeVerts.push_back(er.from);
                if (activeVertSet.insert(er.to).second) activeVerts.push_back(er.to);
            }
        }
    }
    for (u32 vIdx : activeVerts) {
        if (onAxis(profile.vertices[vIdx].pos)) continue;
        const u32 seq = addSequence(outData, full);
        for (u32 e = 0; e < h; ++e) {
            const u32 next = full ? ((e + 1u) % f) : (e + 1u);
            const f64 s = totalRad * static_cast<f64>(e) / static_cast<f64>(h);
            const f64 o = totalRad * static_cast<f64>(e + 1u) / static_cast<f64>(h);
            const f64 a = (4.0 / 3.0) * std::tan((o - s) * 0.25);
            const u32 c = getVert(e, vIdx);
            const u32 u = getVert(next, vIdx);
            const Vec3d dc = outData.vertices[c].pos;
            const Vec3d du = outData.vertices[u].pos;
            const u32 seg = addSegment(outData, seq, c, u, {dc.z * a, 0.0, -dc.x * a}, {-du.z * a, 0.0, du.x * a});
            angularCopies[static_cast<size_t>(vIdx) * h + e] = seg;
            outData.segments[seg].hasSoft = true;
            outData.segments[seg].soft = true;
            if (boundaryVerts.count(vIdx)) {
                outData.segments[seg].hasBoundary = true;
                outData.segments[seg].boundary = true;
            }
            outData.segments[seg].approxAngle = approxAngle;
        }
    }
    outData.sequences.erase(
        std::remove_if(outData.sequences.begin(), outData.sequences.end(),
                       [](const SplineSequence& q) { return q.segments.empty(); }),
        outData.sequences.end());
    if (!spline_authoring::validateSplineEdit(outData, outError, true)) return false;
    if (opts.hasAxis) transformWholeCage(outData, opts.axis);
    stripStraightHandles(outData);

    bool flatY = true;
    for (const auto& pt : origCtrl) {
        if (std::abs(pt.y - origCtrl[0].y) > m) { flatY = false; break; }
    }
    if (flatY) return true;

    auto ringRef = [&](u32 station, u32 segId) -> std::optional<SplineCellEdgeRef> {
        const auto& pc = profileCopies[static_cast<size_t>(station) * profile.segments.size() + segId];
        return pc.has_value() ? pc : axisCopies[segId];
    };
    auto railRef = [&](u32 vertId, u32 station, bool rev) -> std::optional<SplineCellEdgeRef> {
        const u32 seg = angularCopies[static_cast<size_t>(vertId) * h + station];
        if (seg == kInvalidU32) return std::nullopt;
        return SplineCellEdgeRef{seg, rev};
    };

    std::vector<PendingFace> faces;
    for (u32 id = 0; id < static_cast<u32>(profile.segments.size()); ++id) {
        if (segOnAxis(segmentCp(profile, id))) continue;
        const auto& edge = profile.segments[id];
        for (u32 st = 0; st < h; ++st) {
            const u32 next = full ? ((st + 1u) % f) : (st + 1u);
            const auto a = ringRef(st, id);
            const auto b = ringRef(next, id);
            if (!a.has_value() || !b.has_value()) continue;
            LoopRefList loop;
            loop.push_back(*a);
            if (auto r = railRef(edge.b, st, false)) loop.push_back(*r);
            loop.push_back({b->edge, !b->reversed});
            if (auto r = railRef(edge.a, st, true)) loop.push_back(*r);
            PendingFace pf;
            pf.gridKind = 2; // Lathe
            pf.loops.push_back(std::move(loop));
            faces.push_back(std::move(pf));
        }
    }
    if (!full) {
        cage_resolver::ResolveResult source;
        if (!resolveSourceCaps(profile, source)) return true;
        for (u32 st : {0u, f - 1u}) {
            std::vector<std::optional<LoopRefList>> map(profile.segments.size());
            for (u32 id = 0; id < static_cast<u32>(profile.segments.size()); ++id) {
                const auto rr = ringRef(st, id);
                if (rr.has_value()) map[id] = LoopRefList{*rr};
            }
            std::vector<PendingFace> caps;
            if (!buildMappedCaps(outData, source.fills, map, caps)) return true;
            faces.insert(faces.end(), std::make_move_iterator(caps.begin()), std::make_move_iterator(caps.end()));
        }
    }
    if (!boundaryVerts.empty()) {
        std::vector<PendingFace> extra;
        if (!buildBoundaryCaps(outData, faces, extra)) return true;
        faces.insert(faces.end(), std::make_move_iterator(extra.begin()), std::make_move_iterator(extra.end()));
    }
    finishConstructedSurface(outData, faces, "lathe", outPlan);
    return true;
}

// =============================================================================
// Sweep (xt)
// =============================================================================

inline f64 sweepCompare(f64 a, f64 b) {
    return std::abs(a - b) <= 16.0 * kEps * std::max(std::abs(a), std::abs(b)) ? 0.0 : (a - b);
}

inline f64 comparePoint(Vec3d p, Vec3d q) {
    if (f64 c = sweepCompare(p.x, q.x); c != 0.0) return c;
    if (f64 c = sweepCompare(p.y, q.y); c != 0.0) return c;
    return sweepCompare(p.z, q.z);
}

inline f64 controlPolyLen(const std::array<Vec3d, 4>& cp) {
    return dist3(cp[0], cp[1]) + dist3(cp[1], cp[2]) + dist3(cp[2], cp[3]);
}

using Mat3Cols = std::array<Vec3d, 3>;

inline Vec3d sweepApply(const Mat3Cols& cols, Vec3d p) {
    return cols[0] * p.x + cols[1] * p.y + cols[2] * p.z;
}

struct SweepFrame {
    Vec3d p{};
    Vec3d t{};
    Vec3d n{};
    Vec3d b{};
    f64 station = 0.0;
    bool hasBend = false;
    bool sharedTurn = false;
    Vec3d bend{};
    f64 stretch = 1.0;
    Mat3Cols columns{};
};

struct SweepSpanInfo {
    bool line = false;
    bool transported = false;
    std::array<Mat3Cols, 2> handles{};
};

struct SweepStrip {
    std::vector<SweepFrame> frames;
    std::vector<std::array<Vec3d, 4>> curves;
    std::vector<CycleEdgeRef> edges;
    std::vector<u32> ids;
    size_t firstIndex = 0;
    Mat3Cols makeColumns(const SweepFrame* f, const std::array<Vec3d, 3>& cols) const {
        const auto& first = frames[firstIndex];
        const Vec3d basis[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        Mat3Cols out{};
        for (int k = 0; k < 3; ++k) {
            Vec3d v = cols[0] * dot(basis[k], first.n)
                    + cols[1] * dot(basis[k], first.b)
                    + cols[2] * dot(basis[k], first.t);
            if (f && f->hasBend) v = v + f->bend * ((f->stretch - 1.0) * dot(v, f->bend));
            out[k] = v;
        }
        return out;
    }
};

struct SweepField {
    std::vector<SweepStrip> strips;
    f64 strength = 0.0;
};

struct SweepAxis {
    SplineCageData data;
    std::vector<OrderedChain> chains;
    std::vector<Vec3d> controls;
    f64 extent = 0.0;
    std::vector<u32> vertexOrder;
    std::unordered_map<u32, Vec3d> vertices;
    std::unordered_set<u32> ends;
    Vec3d center{};
    bool hasNormal = false;
    Vec3d normal{};
    SweepField field;
    std::unordered_map<u32, Mat3Cols> frames;
    std::unordered_map<u32, SweepSpanInfo> spans;
    std::unordered_map<u32, std::unordered_map<u32, SplineCellEdgeRef>> copies;

    // Once the geometric joint is known the field and the RMF residual
    // check share these same relative control points.
    void centerControls(Vec3d joint) {
        for (auto& p : controls) {
            p = p - joint;
            extent = std::max(extent, len3(p));
        }
    }
};

bool initSweepAxis(SplineCageData src, SweepAxis& out, std::string* outError) {
    out = {};
    out.data = std::move(src);
    out.chains = extractGraphChains(out.data);
    bool changed = false;
    for (const auto& chain : out.chains) {
        if (!chain.closed || chain.edges.size() != 2u) continue;
        for (const auto& e : chain.edges) if (!splitConstructionSpan(out.data, e.id, 0.5, outError)) return false;
        changed = true;
    }
    if (changed) out.chains = extractGraphChains(out.data);
    if (out.chains.empty()) {
        if (outError) *outError = "Sweep needs two splines with segments";
        return false;
    }
    for (const auto& chain : out.chains) {
        for (u32 id : chain.vertices) {
            if (!out.vertices.count(id)) {
                out.vertexOrder.push_back(id);
                out.vertices[id] = out.data.vertices[id].pos;
            }
        }
        for (const auto& e : chain.edges) {
            const auto cp = segmentCp(out.data, e.id);
            out.controls.insert(out.controls.end(), cp.begin(), cp.end());
        }
        if (!chain.closed && !chain.vertices.empty()) {
            out.ends.insert(chain.vertices.front());
            out.ends.insert(chain.vertices.back());
        }
    }
    if (out.controls.empty()) {
        if (outError) *outError = "Sweep needs two splines with segments";
        return false;
    }
    Vec3d lo = out.controls[0], hi = out.controls[0];
    for (const auto& p : out.controls) {
        lo.x = std::min(lo.x, p.x); lo.y = std::min(lo.y, p.y); lo.z = std::min(lo.z, p.z);
        hi.x = std::max(hi.x, p.x); hi.y = std::max(hi.y, p.y); hi.z = std::max(hi.z, p.z);
    }
    out.center = mix3(lo, hi, 0.5);
    const FittedPlane pl = fitPlaneNe(out.controls);
    if (pl.planar) {
        out.hasNormal = true;
        out.normal = pl.normal;
    }
    return true;
}

std::pair<Vec3d, bool> sweepJoint(const SweepAxis& left, const SweepAxis& right) {
    std::vector<Vec3d> L, R;
    for (u32 id : left.vertexOrder) L.push_back(left.vertices.at(id));
    L.push_back(left.center);
    for (u32 id : right.vertexOrder) R.push_back(right.vertices.at(id));
    R.push_back(right.center);
    f64 distance = std::numeric_limits<f64>::infinity();
    bool hasJoint = false, centered = false;
    Vec3d joint{};
    for (const auto& p : L) {
        for (const auto& q : R) {
            const f64 d = dist3(p, q);
            const f64 order = hasJoint ? sweepCompare(d, distance) : -1.0;
            if (order > 0.0) continue;
            const Vec3d mid = (p + q) * 0.5;
            if (order < 0.0 || comparePoint(mid, joint) < 0.0) {
                joint = mid;
                distance = d;
                centered = comparePoint(p, left.center) == 0;
                hasJoint = true;
            }
        }
    }
    return {joint, centered};
}

OrderedChain reverseChain(const OrderedChain& ch, bool keepFirst) {
    OrderedChain out;
    out.closed = ch.closed;
    if (keepFirst) {
        out.vertices.push_back(ch.vertices[0]);
        for (size_t i = ch.vertices.size(); i > 1; --i) out.vertices.push_back(ch.vertices[i - 1u]);
    } else {
        for (size_t i = ch.vertices.size(); i > 0; --i) out.vertices.push_back(ch.vertices[i - 1u]);
    }
    for (size_t i = ch.edges.size(); i > 0; --i) {
        const auto& e = ch.edges[i - 1u];
        out.edges.push_back({e.id, e.to, e.from, !e.reversed});
    }
    return out;
}

void distributeSweepTurns(std::vector<SweepFrame>& frames, f64 radius) {
    const size_t n = frames.size();
    bool crowded = false;
    for (size_t i = 1; i < n; ++i) {
        const auto& a = frames[i - 1];
        const auto& b = frames[i];
        const f64 stretch = std::max(a.stretch, b.stretch);
        // A miter needs r*tan(angle/2) on either side. A rotation can
        // move any profile control by at most r*|a.t-b.t| between rings.
        const f64 travel2 = radius * radius * std::max(lenSq3(a.t - b.t), stretch * stretch - 1.0);
        if (travel2 >= lenSq3(b.p - a.p)) {
            crowded = true;
            break;
        }
    }
    if (!crowded) return;

    struct Chord { Vec3d dir; f64 length; };
    std::vector<Chord> chords;
    chords.reserve(n - 1);
    for (size_t i = 1; i < n; ++i) {
        const Vec3d p = frames[i].p - frames[i - 1].p;
        const f64 length = len3(p);
        chords.push_back({length > 0 ? p * (1.0 / length) : Vec3d{}, length});
    }
    std::vector<std::pair<f64, size_t>> order;
    order.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        auto& f = frames[i];
        const auto& a = chords[i ? i - 1 : i];
        const auto& b = chords[i + 1 < n ? i : i - 1];
        const Vec3d sum = a.dir + b.dir;
        const f64 width = lenSq3(sum);
        order.emplace_back(width, i);
        // Use the geometric bisector if a handle turns back or the
        // miter would extend beyond its neighbouring station.
        const f64 run = std::min(a.length, b.length);
        if (width > 0 && (dot(a.dir, f.t) <= 0 || dot(b.dir, f.t) <= 0 ||
            radius * radius * lenSq3(a.dir - b.dir) > run * run * width)) {
            f.t = unit3(sum);
            f.sharedTurn = true;
            f.hasBend = false;
        }
    }
    // Carry the tightest corner outwards. A rotation through x reaches
    // r*sin(x) along the section normal. The span projected on the new
    // normal is start*cos(x) + lateral*sin(x).
    std::sort(order.begin(), order.end());
    std::vector<bool> fixed(n);
    auto carry = [&](size_t i, size_t k) {
        if (fixed[k]) return false;
        const auto& span = chords[std::min(i, k)];
        const Vec3d a = frames[i].t, b = frames[k].t;
        const Vec3d axis = cross(a, b);
        const f64 sine = len3(axis);
        const f64 start = dot(a, span.dir) * span.length;
        const f64 end = dot(b, span.dir) * span.length;
        if (start <= 0 || sine == 0) return false;
        if (std::atan2(sine, dot(a, b)) * radius <= start && sine * radius <= end) return false;
        const Vec3d pole = axis * (1.0 / sine);
        const f64 lateral = dot(cross(pole, a), span.dir) * span.length;
        const f64 turn = std::min(start / radius, std::atan2(start, radius - lateral));
        Vec3d target = unit3(applyAxisAngle(a, pole, turn));
        if (k > 0 && k + 1 < n) {
            // Keep the section facing into the following span too.
            const auto& next = chords[k < i ? k - 1 : k];
            const f64 side = dot(next.dir, target);
            if (side < 0) target = target - next.dir * (2.0 * side);
        }
        frames[k].t = target;
        frames[i].hasBend = frames[k].hasBend = false;
        frames[i].sharedTurn = frames[k].sharedTurn = true;
        fixed[k] = true;
        return true;
    };
    for (const auto& corner : order) {
        const auto i = corner.second;
        if (fixed[i]) continue;
        fixed[i] = true;
        for (size_t j = i; j > 0 && carry(j, j - 1); --j) {}
        for (size_t j = i; j + 1 < n && carry(j, j + 1); ++j) {}
    }
}

SweepStrip buildSweepChain(const SweepAxis& axis, const OrderedChain& chain, Vec3d joint, f64 radius) {
    auto cmpVert = [&](u32 s, u32 t) -> f64 {
        const Vec3d ps = axis.vertices.at(s);
        const Vec3d pt = axis.vertices.at(t);
        if (f64 c = sweepCompare(dist3(ps, joint), dist3(pt, joint)); c != 0.0) return c;
        return comparePoint(ps, pt);
    };
    OrderedChain order = chain;
    if (chain.closed) {
        size_t at = 0;
        for (size_t i = 1; i < chain.vertices.size(); ++i) {
            if (cmpVert(chain.vertices[at], chain.vertices[i]) > 0.0) at = i;
        }
        std::rotate(order.vertices.begin(), order.vertices.begin() + static_cast<ptrdiff_t>(at), order.vertices.end());
        std::rotate(order.edges.begin(), order.edges.begin() + static_cast<ptrdiff_t>(at), order.edges.end());
        if (order.vertices.size() >= 2u && cmpVert(order.vertices[1], order.vertices.back()) > 0.0) {
            order = reverseChain(order, true);
        }
    } else if (cmpVert(chain.vertices.front(), chain.vertices.back()) > 0.0) {
        order = reverseChain(order, false);
    }

    SweepStrip strip;
    strip.ids = order.vertices;
    strip.edges = order.edges;
    strip.curves.reserve(order.edges.size());
    std::vector<std::array<Vec3d, 2>> dirs;
    f64 total = 0.0;
    for (const auto& e : order.edges) {
        auto cp = segmentCp(axis.data, e.id);
        if (e.reversed) cp = reverseCp(cp);
        dirs.push_back({unit3(spline_sampling::cubicTangent(cp, 0.0)), unit3(spline_sampling::cubicTangent(cp, 1.0))});
        total += controlPolyLen(cp);
        strip.curves.push_back(cp);
    }
    if (total == 0.0) total = 1.0;

    f64 dist = 0.0;
    strip.frames.reserve(order.vertices.size());
    for (size_t j = 0; j < order.vertices.size(); ++j) {
        const bool hasIn = j > 0 || chain.closed;
        const bool hasOut = j < dirs.size() || chain.closed;
        const Vec3d in = hasIn ? dirs[j ? (j - 1u) : (dirs.size() - 1u)][1] : Vec3d{};
        const Vec3d out = hasOut ? dirs[j < dirs.size() ? j : 0u][0] : Vec3d{};
        Vec3d t = (hasIn ? in : out) + (hasOut ? out : in);
        const f64 bisectorLength = len3(t);
        t = bisectorLength > 0.0 ? t * (1.0 / bisectorLength) : (hasOut ? out : in);
        SweepFrame f;
        f.p = axis.vertices.at(order.vertices[j]);
        f.t = t;
        f.station = dist / total;
        if (hasIn && hasOut && bisectorLength > 0.0 && dot(in, out) < 1.0 - 1e-10) {
            f.hasBend = true;
            f.bend = unit3(out - in);
            // |in + out| = 2*cos(angle/2), stable even near a reversal.
            f.stretch = 2.0 / bisectorLength;
        }
        if (j < strip.curves.size()) dist += controlPolyLen(strip.curves[j]);
        strip.frames.push_back(f);
    }

    if (radius > 0.0 && !chain.closed) distributeSweepTurns(strip.frames, radius);
    Vec3d normal = axis.hasNormal ? axis.normal : Vec3d{0.0, 0.0, 1.0};
    if (std::abs(dot(normal, strip.frames[0].t)) > 0.9999) normal = {1.0, 0.0, 0.0};
    normal = unit3(normal - strip.frames[0].t * dot(normal, strip.frames[0].t));
    for (size_t j = 0; j < strip.frames.size(); ++j) {
        auto& f = strip.frames[j];
        if (j > 0) normal = Quat::fromUnitVectors(strip.frames[j - 1u].t, f.t).apply(normal);
        normal = unit3(normal - f.t * dot(normal, f.t));
        f.n = normal;
        f.b = unit3(cross(f.t, f.n));
    }
    if (chain.closed) {
        const auto& first = strip.frames.front();
        const auto& last = strip.frames.back();
        const Vec3d end = Quat::fromUnitVectors(last.t, first.t).apply(last.n);
        const f64 twist = std::atan2(dot(first.t, cross(end, first.n)), dot(end, first.n));
        for (auto& f : strip.frames) {
            f.n = applyAxisAngle(f.n, f.t, twist * f.station);
            f.b = unit3(cross(f.t, f.n));
        }
    }
    size_t anchorIdx = 0;
    for (size_t i = 1; i < order.vertices.size(); ++i) {
        if (cmpVert(order.vertices[anchorIdx], order.vertices[i]) > 0.0) anchorIdx = i;
    }
    strip.firstIndex = anchorIdx;
    return strip;
}

SweepField buildSweepFields(const SweepAxis& axis, const SweepAxis& other, Vec3d joint,
                            bool tangent, bool carrySection = false) {
    SweepField field;
    const f64 radius = carrySection ? other.extent : 0.0;
    f64 reach = 0.0;
    for (const auto& chain : axis.chains) {
        SweepStrip strip = buildSweepChain(axis, chain, joint, radius);
        for (auto& f : strip.frames) f.columns = strip.makeColumns(&f, {f.n, f.b, f.t});
        if (tangent && !carrySection) {
            for (size_t j = 0; j < strip.edges.size(); ++j) {
                const auto& f = strip.frames[j];
                const auto& h = strip.frames[(j + 1u) % strip.frames.size()];
                const Vec3d dir = h.p - f.p;
                const f64 len = len3(dir);
                if (len <= 1e-10) continue;
                const Vec3d d0 = h.columns[0] - f.columns[0];
                const Vec3d d1 = h.columns[1] - f.columns[1];
                const Vec3d d2 = h.columns[2] - f.columns[2];
                if (chain.closed) reach = std::max(reach, len3(h.t - f.t) / len * other.extent);
                for (const auto& p : other.controls) {
                    const Vec3d deltaRot = d0 * p.x + d1 * p.y + d2 * p.z;
                    if (chain.closed) {
                        reach = std::max(reach, len3(deltaRot) / len);
                    } else {
                        const f64 along = dot(deltaRot, dir) / (len * len);
                        const f64 perp = len3(deltaRot - dir * along) / len;
                        reach = std::max(reach, std::max(-along, perp));
                    }
                }
            }
        }
        field.strips.push_back(std::move(strip));
    }
    field.strength = !tangent ? 0.0 : carrySection ? 1.0 :
        std::max(0.0, std::min({1.0, 0.75 / std::max(0.75, reach), 2.0 - reach}));
    return field;
}

struct RmfSample {
    Vec3d t{}, n{}, b{};
};

RmfSample evalSweepRmf(const SweepFrame& start, const SweepFrame& finish, const std::array<Vec3d, 4>& cp, f64 c) {
    if (c <= 0.0) return {start.t, start.n, start.b};
    if (c >= 1.0) return {finish.t, finish.n, finish.b};
    auto tangentAt = [&](f64 u) { return unit3(spline_sampling::cubicTangent(cp, u)); };
    Vec3d h = tangentAt(c);
    if (lenSq3(h) < 1e-20) h = unit3(mix3(start.t, finish.t, c));
    Quat f = Quat::fromUnitVectors(tangentAt(0.0), start.t);
    const Quat d = Quat::fromUnitVectors(tangentAt(1.0), finish.t);
    f.slerp(d, c);
    h = unit3(f.apply(h));
    auto project = [&](const SweepFrame& sf) {
        const Vec3d n = Quat::fromUnitVectors(sf.t, h).apply(sf.n);
        return unit3(n - h * dot(n, h));
    };
    const Vec3d m = project(start);
    const Vec3d g = project(finish);
    const f64 ang = std::atan2(dot(h, cross(m, g)), dot(m, g));
    const Vec3d bn = applyAxisAngle(m, h, ang * c);
    return {h, bn, unit3(cross(h, bn))};
}

struct RmfFit {
    std::array<std::array<Vec3d, 2>, 3> handles{}; // [0=n,1=b,2=t][0=h1,1=h2]
    std::vector<std::array<f64, 9>> residuals;
};

RmfFit fitSweepRmf(const std::array<Vec3d, 4>& cp, const SweepFrame& start, const SweepFrame& finish, bool wantResiduals) {
    RmfFit fit;
    std::array<std::array<Vec3d, 2>, 3> c{};
    struct NodeSample { f64 u; RmfSample frame; };
    std::vector<NodeSample> saved;
    if (wantResiduals) saved.reserve(16);
    const Vec3d sAxes[3] = {start.n, start.b, start.t};
    const Vec3d fAxes[3] = {finish.n, finish.b, finish.t};
    for (const auto& [u, w] : spline_outline::kGauss16) {
        const f64 l = 1.0 - u;
        const f64 h = 3.0 * l * l * u;
        const f64 f = 3.0 * l * u * u;
        const f64 d = u * u * (3.0 - 2.0 * u);
        const RmfSample rs = evalSweepRmf(start, finish, cp, u);
        if (wantResiduals) saved.push_back({u, rs});
        const Vec3d rAxes[3] = {rs.n, rs.b, rs.t};
        for (int e = 0; e < 3; ++e) {
            const Vec3d diff = rAxes[e] + sAxes[e] * (d - 1.0) - fAxes[e] * d;
            c[e][0] = c[e][0] + diff * (w * h);
            c[e][1] = c[e][1] + diff * (w * f);
        }
    }
    for (int e = 0; e < 3; ++e) {
        fit.handles[e][0] = sAxes[e] + c[e][0] * (80.0 / 3.0) - c[e][1] * 20.0;
        fit.handles[e][1] = fAxes[e] - c[e][0] * 20.0 + c[e][1] * (80.0 / 3.0);
    }
    const bool alignedStart = dot(start.t, unit3(spline_sampling::cubicTangent(cp, 0.0))) > 1.0 - 1e-10;
    const bool alignedEnd = dot(finish.t, unit3(spline_sampling::cubicTangent(cp, 1.0))) > 1.0 - 1e-10;
    if (alignedStart && alignedEnd) {
        constexpr f64 e = 3.0 / 35.0;
        const f64 n = 9.0 * dot(start.t, finish.t) / 140.0;
        const f64 denom = e * e - n * n;
        for (int a = 0; a < 2; ++a) {
            const f64 ci = dot(start.t, c[a][0]);
            const f64 cu = dot(finish.t, c[a][1]);
            fit.handles[a][0] = sAxes[a] + start.t * ((e * ci - n * cu) / denom);
            fit.handles[a][1] = fAxes[a] + finish.t * ((e * cu - n * ci) / denom);
        }
    }
    if (wantResiduals) {
        fit.residuals.reserve(saved.size());
        for (const auto& [u, rs] : saved) {
            const f64 s = 1.0 - u;
            const Vec3d rAxes[3] = {rs.n, rs.b, rs.t};
            std::array<f64, 9> mat{};
            for (int i = 0; i < 3; ++i) {
                const Vec3d err = rAxes[i]
                                - sAxes[i] * (s * s * s)
                                - fit.handles[i][0] * (3.0 * s * s * u)
                                - fit.handles[i][1] * (3.0 * s * u * u)
                                - fAxes[i] * (u * u * u);
                mat[3 * i + 0] = err.x;
                mat[3 * i + 1] = err.y;
                mat[3 * i + 2] = err.z;
            }
            fit.residuals.push_back(mat);
        }
    }
    return fit;
}

std::vector<u32> computeSweepOffsets(SweepAxis& axis, const SweepAxis& other) {
    const f64 strength = axis.field.strength;
    std::vector<u32> split;
    const Vec3d basis[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (const auto& strip : axis.field.strips) {
        const auto& first = strip.frames[strip.firstIndex];
        Quat align{};
        if (strength != 0.0 && other.hasNormal) {
            Vec3d target = first.t;
            if (dot(other.normal, target) < 0.0) target = -target;
            align.slerp(Quat::fromUnitVectors(other.normal, target), 1.0 - other.field.strength);
        }
        auto makeField = [&](const Mat3Cols& cols) -> Mat3Cols {
            Mat3Cols out{};
            for (int k = 0; k < 3; ++k) {
                const Vec3d q = align.apply(basis[k]);
                const Vec3d rot = cols[0] * q.x + cols[1] * q.y + cols[2] * q.z;
                out[k] = mix3(q, rot, strength) - basis[k];
            }
            return out;
        };
        for (size_t j = 0; j < strip.ids.size(); ++j) {
            axis.frames[strip.ids[j]] = makeField(strip.frames[j].columns);
        }
        for (size_t j = 0; j < strip.edges.size(); ++j) {
            const auto& e = strip.edges[j];
            const auto& cp = strip.curves[j];
            const auto& start = strip.frames[j];
            const auto& finish = strip.frames[(j + 1u) % strip.frames.size()];
            const Vec3d chord = cp[3] - cp[0];
            const f64 chordL2 = lenSq3(chord);
            const bool isLine = len3(cross(cp[1] - cp[0], chord)) <= 1e-11 * chordL2 &&
                                len3(cross(cp[2] - cp[0], chord)) <= 1e-11 * chordL2;
            std::array<Mat3Cols, 2> handles{};
            const bool transported = start.sharedTurn || finish.sharedTurn;
            if (transported) {
                // A rigid section rotates even on a straight span. Use
                // the cubic circular arc controls for each frame column.
                const Vec3d pole = cross(start.t, finish.t);
                const f64 angle = std::atan2(len3(pole), dot(start.t, finish.t));
                const Vec3d h = unit3(pole) * (4.0 / 3.0 * std::tan(angle / 4.0));
                const auto control = [&](const SweepFrame& f, Vec3d k) {
                    return makeField(strip.makeColumns(nullptr, {
                        f.n + cross(k, f.n), f.b + cross(k, f.b), f.t + cross(k, f.t)}));
                };
                handles = {control(start, h), control(finish, -h)};
            } else if (strength == 0.0 || isLine) {
                handles[0] = axis.frames.at(e.from);
                handles[1] = axis.frames.at(e.to);
            } else {
                // The control polygon bounds the total turn of its Bézier curve.
                // With both corners below 45 degrees the residual test cannot fire.
                const auto gentle = [](Vec3d a, Vec3d b) {
                    const f64 d = dot(a, b);
                    return d > 0 && 2 * d * d > lenSq3(a) * lenSq3(b);
                };
                const Vec3d middle = cp[2] - cp[1];
                const bool refine = !(gentle(cp[1] - cp[0], middle) && gentle(middle, cp[3] - cp[2])) &&
                    spline_sampling::splineTurnIntegral(cp.data(), 0.0, 1.0, 1e-5) > kPiD * 0.5 + 1e-5;
                const RmfFit fit = fitSweepRmf(cp, start, finish, refine);
                if (refine) {
                    std::vector<Vec3d> samples;
                    samples.reserve(other.controls.size());
                    for (const auto& p : other.controls) {
                        const Vec3d q = align.apply(p);
                        samples.push_back({dot(q, first.n), dot(q, first.b), dot(q, first.t)});
                    }
                    bool needsSplit = false;
                    const f64 lim = 0.005 * other.extent + 1e-12;
                    for (const auto& m : fit.residuals) {
                        for (const auto& s : samples) {
                            const f64 err = hypot3(m[0] * s.x + m[3] * s.y + m[6] * s.z,
                                                   m[1] * s.x + m[4] * s.y + m[7] * s.z,
                                                   m[2] * s.x + m[5] * s.y + m[8] * s.z) * strength;
                            if (err > lim) { needsSplit = true; break; }
                        }
                        if (needsSplit) break;
                    }
                    if (needsSplit) split.push_back(e.id);
                }
                for (int k = 0; k < 2; ++k) {
                    handles[k] = makeField(strip.makeColumns(nullptr, {fit.handles[0][k], fit.handles[1][k], fit.handles[2][k]}));
                }
            }
            if (e.reversed) std::swap(handles[0], handles[1]);
            axis.spans[e.id] = {isLine, transported, handles};
        }
    }
    return split;
}

bool buildSweepCage(const SplineCageData& left,
                    const SplineCageData& right,
                    const SweepGenOptions& opts,
                    SplineCageData& outData,
                    GeneratedCellPlan& outPlan,
                    std::string* outError) {
    outPlan = {};
    SweepAxis U, V;
    if (!initSweepAxis(left, U, outError) || !initSweepAxis(right, V, outError)) return false;
    // Resolve any closed field before deciding how its open partner moves.
    const bool swap = V.ends.empty() && !U.ends.empty();
    auto& first = swap ? V : U;
    auto& second = swap ? U : V;
    const auto [joint, centered] = sweepJoint(first, second);
    U.centerControls(joint);
    V.centerControls(joint);
    const bool tangent = !opts.parallelMovement;
    auto refine = [&](SweepAxis& axis, const std::vector<u32>& spans) {
        if (spans.empty()) return true;
        SplineCageData next = std::move(axis.data);
        for (u32 id : spans) {
            const auto original = segmentCp(next, id);
            const auto tail = static_cast<u32>(next.segments.size());
            if (!splitConstructionSpan(next, id, 0.5, outError)) return false;
            const auto unchanged = [&](u32 e) {
                const auto half = segmentCp(next, e);
                return std::equal(half.begin(), half.end(), original.begin(), [](Vec3d a, Vec3d b) {
                    return a.x == b.x && a.y == b.y && a.z == b.z;
                });
            };
            if (unchanged(id) || unchanged(tail)) {
                if (outError) *outError = "Sweep cannot resolve the bend at coordinate precision";
                return false;
            }
        }
        if (!initSweepAxis(std::move(next), axis, outError)) return false;
        axis.centerControls(joint);
        return true;
    };
    for (;;) {
        first.field = buildSweepFields(first, second, joint, tangent);
        // A rail through a planar section's center carries a rigid section.
        // A joint on its rim instead anchors two offset fields at that point.
        const bool carrier = centered && tangent && first.chains.size() == 1 && first.chains[0].closed &&
            first.hasNormal && first.field.strength == 0.0 && second.chains.size() == 1 && !second.chains[0].closed;
        second.field = buildSweepFields(second, first, joint, tangent, carrier);
        U.frames.clear(); U.spans.clear();
        V.frames.clear(); V.spans.clear();
        const auto su = computeSweepOffsets(U, V);
        const auto sv = computeSweepOffsets(V, U);
        if (su.empty() && sv.empty()) break;
        if (!refine(U, su) || !refine(V, sv)) return false;
    }

    const SweepSampling sampling = sweepSampling(left, right);
    outData = makeEmptyCage(sampling.angle);
    std::unordered_map<u64, u32> pairs;
    auto pairKey = [](u32 s, u32 t) -> u64 { return (static_cast<u64>(s) << 32) | t; };
    for (u32 s : U.vertexOrder) {
        const Vec3d p = U.vertices.at(s);
        for (u32 t : V.vertexOrder) {
            const Vec3d q = V.vertices.at(t);
            const Vec3d offset = sweepApply(U.frames.at(s), q - joint) + sweepApply(V.frames.at(t), p - joint);
            pairs[pairKey(s, t)] = addVertex(outData, p + q - joint + offset);
        }
    }

    auto emit = [&](SweepAxis& axis, const SweepAxis& other, f64 angle, auto&& vertexFn) {
        for (u32 id : other.vertexOrder) axis.copies[id] = {};
        for (const auto& chain : axis.chains) {
            std::vector<u32> seqIds;
            seqIds.reserve(other.vertexOrder.size());
            for (size_t i = 0; i < other.vertexOrder.size(); ++i) seqIds.push_back(addSequence(outData, chain.closed));
            for (const auto& span : chain.edges) {
                const auto& e = axis.data.segments[span.id];
                const auto& info = axis.spans.at(span.id);
                struct RowSample {
                    u32 s = 0, t = 0;
                    std::array<Vec3d, 2> h{};
                    Vec3d ab{};
                    u32 id = 0;
                    u32 q = 0;
                    std::array<Vec3d, 2> refs{};
                };
                std::vector<RowSample> samples;
                samples.reserve(other.vertexOrder.size());
                std::array<f64, 2> factors{1.0, 1.0};
                std::array<f64, 2> scale{1.0, 1.0};
                std::array<bool, 2> fallback{false, false};
                const bool straight = info.line && !info.transported;
                const bool fitHandles = !info.line && axis.field.strength != 0.0;
                const Vec3d run = (axis.data.vertices[e.b].pos - axis.data.vertices[e.a].pos) * (1.0 / 3.0);
                for (size_t ri = 0; ri < other.vertexOrder.size(); ++ri) {
                    const u32 id = other.vertexOrder[ri];
                    const Vec3d p = other.vertices.at(id);
                    const u32 s = vertexFn(e.a, id);
                    const u32 t = vertexFn(e.b, id);
                    const Vec3d a = outData.vertices[s].pos;
                    const Vec3d b = outData.vertices[t].pos;
                    const Vec3d ab = b - a;
                    const f64 l2 = lenSq3(ab);
                    const Mat3Cols& otherF = other.frames.at(id);
                    std::array<Vec3d, 2> refs{e.ha + sweepApply(otherF, e.ha), e.hb + sweepApply(otherF, e.hb)};
                    if (info.line && info.transported) refs = {run, -run};
                    std::array<Vec3d, 2> h{};
                    for (int k = 0; k < 2; ++k) {
                        if (straight) { h[k] = {}; continue; }
                        const Mat3Cols& base = axis.frames.at(k ? e.b : e.a);
                        const Mat3Cols delta{
                            info.handles[k][0] - base[0],
                            info.handles[k][1] - base[1],
                            info.handles[k][2] - base[2],
                        };
                        const Vec3d fitted = refs[k] + sweepApply(delta, p - joint);
                        const f64 sign = k ? -1.0 : 1.0;
                        if (fitHandles && l2 > 1e-18) {
                            if (sign * dot(refs[k], ab) <= 0.0 && sign * dot(fitted, ab) < 0.0) fallback[k] = true;
                            scale[k] = std::min(scale[k], 0.45 * std::sqrt(l2 / std::max(1e-30, lenSq3(refs[k]))));
                        }
                        h[k] = fitted;
                    }
                    samples.push_back({s, t, h, ab, id, seqIds[ri], refs});
                }
                for (auto& sm : samples) {
                    const f64 l2 = lenSq3(sm.ab);
                    if (!fitHandles || l2 < 1e-18) continue;
                    for (int k = 0; k < 2; ++k) {
                        const f64 sign = k ? -1.0 : 1.0;
                        const Vec3d ref = fallback[k] ? (sm.ab * (sign / 3.0)) : (sm.refs[k] * scale[k]);
                        sm.refs[k] = ref;
                        const f64 target = sign * dot(ref, sm.ab);
                        const f64 speed = sign * dot(sm.h[k], sm.ab);
                        if (target <= 0.0) continue;
                        const f64 mn = 0.25 * target;
                        const f64 mx = 0.45 * l2;
                        if (speed < mn || speed > mx) {
                            factors[k] = std::min(factors[k], ((speed < mn ? mn : mx) - target) / (speed - target));
                        }
                        const f64 dist = len3(sm.h[k]);
                        const f64 limit = 0.48 * std::sqrt(l2);
                        if (dist > limit) {
                            const f64 base = len3(ref);
                            factors[k] = std::min(factors[k], (limit - base) / (dist - base));
                        }
                    }
                }
                for (auto& sm : samples) {
                    for (int k = 0; k < 2; ++k) {
                        if (factors[k] < 1.0) sm.h[k] = mix3(sm.refs[k], sm.h[k], factors[k]);
                    }
                    const bool rev = span.reversed;
                    const u32 key = rev
                        ? addSegment(outData, sm.q, sm.t, sm.s, sm.h[1], sm.h[0])
                        : addSegment(outData, sm.q, sm.s, sm.t, sm.h[0], sm.h[1]);
                    outData.segments[key].hasSoft = true;
                    outData.segments[key].soft = e.soft;
                    outData.segments[key].hasBoundary = true;
                    outData.segments[key].boundary = e.boundary || (!chain.closed && other.ends.count(sm.id));
                    if (sampling.uniform) outData.segments[key].approxAngle = angle;
                    else copyApprox(axis.data, span.id, outData, key);
                    axis.copies[sm.id][span.id] = {key, rev};
                }
            }
        }
    };

    emit(U, V, sampling.u, [&](u32 s, u32 t) { return pairs.at(pairKey(s, t)); });
    const u32 sweepRows = static_cast<u32>(outData.sequences.size());
    const u32 uEdges = static_cast<u32>(outData.segments.size());
    emit(V, U, sampling.v, [&](u32 t, u32 s) { return pairs.at(pairKey(s, t)); });

    auto opp = [](SplineCellEdgeRef r) { return SplineCellEdgeRef{r.edge, !r.reversed}; };
    std::vector<PendingFace> faces;
    for (u32 ui = 0; ui < static_cast<u32>(U.data.segments.size()); ++ui) {
        const auto& u = U.data.segments[ui];
        for (u32 vi = 0; vi < static_cast<u32>(V.data.segments.size()); ++vi) {
            const auto& v = V.data.segments[vi];
            PendingFace pf;
            pf.gridKind = 1; // Sweep
            pf.loops.push_back({
                U.copies.at(v.a).at(ui),
                V.copies.at(u.b).at(vi),
                opp(U.copies.at(v.b).at(ui)),
                opp(V.copies.at(u.a).at(vi)),
            });
            faces.push_back(std::move(pf));
        }
    }

    auto appendCaps = [&](const SweepAxis& axis, const SweepAxis& other) -> bool {
        bool hasClosed = false;
        for (const auto& q : axis.chains) if (q.closed) { hasClosed = true; break; }
        if (other.ends.empty() || !hasClosed) return true;
        cage_resolver::ResolveResult source;
        if (!resolveSourceCaps(axis.data, source)) return false;
        for (u32 id : other.vertexOrder) {
            if (!other.ends.count(id)) continue;
            std::vector<std::optional<LoopRefList>> map(axis.data.segments.size());
            const auto& copyMap = axis.copies.at(id);
            for (const auto& [k, r] : copyMap) map[k] = LoopRefList{r};
            std::vector<PendingFace> caps;
            if (!buildMappedCaps(outData, source.fills, map, caps)) return false;
            faces.insert(faces.end(), std::make_move_iterator(caps.begin()), std::make_move_iterator(caps.end()));
        }
        return true;
    };

    if (!spline_authoring::validateSplineEdit(outData, outError, true)) return false;
    stripStraightHandles(outData);
    if (appendCaps(U, V) && appendCaps(V, U) && finishConstructedSurface(outData, faces, "sweep", outPlan)) {
        if (sampling.uniform) outPlan.sweepUEdges = uEdges;
        outPlan.sweepRows = sweepRows;
    }
    return true;
}

void scaleCageInPlace(SplineCageData& c, f64 s) {
    for (auto& v : c.vertices) v.pos = v.pos * s;
    for (auto& seg : c.segments) {
        seg.ha = seg.ha * s;
        seg.hb = seg.hb * s;
    }
    for (auto& fh : c.freeHandles) {
        fh.in = fh.in * s;
        fh.out = fh.out * s;
    }
}

void offsetCellEdges(auto& cell, u32 offset) {
    for (auto& loop : cell.loops) for (auto& ref : loop) ref.edge += offset;
}

void appendSourceFace(GeneratedCellPlan& out, GeneratedFace&& face, size_t source, size_t index, u32 offset) {
    face.id = "source:" + std::to_string(source) + ":" + std::to_string(index);
    offsetCellEdges(face, offset);
    out.fills.push_back(std::move(face));
}

} // namespace

// =============================================================================
// Public API
// =============================================================================

SweepSampling sweepSampling(const SplineCageData& left, const SplineCageData& right) {
    const auto base = [](f64 a) { return std::isfinite(a) && a > 0.0 ? a : 10.0; };
    const auto uniform = [](const SplineCageData& c) {
        return std::isfinite(c.approxAngle) && std::all_of(c.segments.begin(), c.segments.end(), [&](const auto& e) {
            return !e.approxAngle || *e.approxAngle == c.approxAngle;
        });
    };
    return {clampAngleDeg(std::min(base(left.approxAngle), base(right.approxAngle))),
            clampAngleDeg(left.approxAngle), clampAngleDeg(right.approxAngle),
            uniform(left) && uniform(right)};
}

FittedPlane fitPlaneNe(std::span<const Vec3d> points) {
    FittedPlane out{};
    if (points.size() < 3u) return out;
    size_t t = 0, n = 0;
    f64 r = 0.0;
    for (int pass = 0; pass < 2; ++pass) {
        t = n;
        r = 0.0;
        for (size_t i = 0; i < points.size(); ++i) {
            const f64 d = dist3(points[t], points[i]);
            if (d > r) { r = d; n = i; }
        }
    }
    if (r < 1e-9) return out;
    const Vec3d axis = points[n] - points[t];
    Vec3d normal{};
    f64 best = 0.0;
    for (const auto& p : points) {
        const Vec3d c = cross(axis, p - points[t]);
        const f64 sz = len3(c);
        if (sz > best) { best = sz; normal = c; }
    }
    if (best < 1e-9) return out;
    normal = unit3(normal);
    const f64 nc[3] = {normal.x, normal.y, normal.z};
    int k = 0;
    for (int i = 1; i < 3; ++i) if (std::abs(nc[i]) > std::abs(nc[k])) k = i;
    if (nc[k] < 0.0) normal = -normal;
    Vec3d origin{};
    for (const auto& p : points) origin = origin + p;
    origin = origin * (1.0 / static_cast<f64>(points.size()));
    const Vec3d u = unit3(axis);
    const Vec3d v = unit3(cross(normal, u));
    f64 error = 0.0;
    for (const auto& p : points) error = std::max(error, std::abs(dot(p - origin, normal)));
    const f64 tol = std::max(1e-7, 1e-6 * std::max(r, 1.0));
    out.origin = origin;
    out.normal = normal;
    out.u = u;
    out.v = v;
    out.maxError = error;
    out.tolerance = tol;
    out.planar = error <= tol;
    return out;
}

Vec3d profileNormal(const SplineCageData& cage) {
    if (cage.vertices.empty()) return {0.0, 0.0, 1.0};
    std::vector<Vec3d> pts;
    pts.reserve(cage.vertices.size());
    for (const auto& v : cage.vertices) pts.push_back(v.pos);
    const FittedPlane pl = fitPlaneNe(pts);
    if (pl.planar) return pl.normal;
    // Collinear anchors (in particular, a two-arc loop) do not determine
    // a plane. Use the Bezier controls if the whole profile is planar.
    // Keep the original covariance fallback for spatial curves and lines.
    if (pl.tolerance == 0.0 && !cage.segments.empty()) {
        const auto count = pts.size();
        for (const auto& s : cage.segments) {
            if (s.a >= count || s.b >= count) continue;
            pts.push_back(cage.vertices[s.a].pos + s.ha);
            pts.push_back(cage.vertices[s.b].pos + s.hb);
        }
        const FittedPlane controls = fitPlaneNe(pts);
        if (controls.planar) return controls.normal;
        pts.resize(count);
    }
    Vec3d center{};
    const f64 invN = 1.0 / static_cast<f64>(pts.size());
    for (const auto& p : pts) center = center + p * invN;
    f64 cov[9]{};
    f64 basis[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    for (const auto& p : pts) {
        const f64 d[3] = {p.x - center.x, p.y - center.y, p.z - center.z};
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                cov[i * 3 + j] += d[i] * d[j];
    }
    const int pairs[3][2] = {{0, 1}, {0, 2}, {1, 2}};
    for (int pass = 0; pass < 16; ++pass) {
        bool changed = false;
        for (const auto& pr : pairs) {
            const int a = pr[0], b = pr[1];
            const f64 ab = cov[a * 3 + b];
            if (std::abs(ab) <= 1e-15 * std::max(1.0, std::abs(cov[a * 3 + a]) + std::abs(cov[b * 3 + b]))) continue;
            changed = true;
            const f64 tau = (cov[b * 3 + b] - cov[a * 3 + a]) / (2.0 * ab);
            const f64 t = (tau < 0.0 ? -1.0 : 1.0) / (std::abs(tau) + hypot2(1.0, tau));
            const f64 c = 1.0 / hypot2(1.0, t);
            const f64 sn = t * c;
            cov[a * 3 + a] -= t * ab;
            cov[b * 3 + b] += t * ab;
            cov[a * 3 + b] = cov[b * 3 + a] = 0.0;
            for (int k = 0; k < 3; ++k) {
                if (k != a && k != b) {
                    const f64 x = cov[k * 3 + a], y = cov[k * 3 + b];
                    cov[k * 3 + a] = cov[a * 3 + k] = c * x - sn * y;
                    cov[k * 3 + b] = cov[b * 3 + k] = sn * x + c * y;
                }
                const f64 x = basis[k * 3 + a], y = basis[k * 3 + b];
                basis[k * 3 + a] = c * x - sn * y;
                basis[k * 3 + b] = sn * x + c * y;
            }
        }
        if (!changed) break;
    }
    Vec3d normal{basis[0], basis[3], basis[6]};
    f64 thickness = std::numeric_limits<f64>::infinity();
    for (int i = 0; i < 3; ++i) {
        const Vec3d ax{basis[i], basis[3 + i], basis[6 + i]};
        f64 lo = std::numeric_limits<f64>::infinity();
        f64 hi = -lo;
        for (const auto& p : pts) {
            const f64 q = dot(p - center, ax);
            lo = std::min(lo, q);
            hi = std::max(hi, q);
        }
        if (hi - lo < thickness) { thickness = hi - lo; normal = ax; }
    }
    const f64 nc[3] = {normal.x, normal.y, normal.z};
    int k = 0;
    for (int i = 1; i < 3; ++i) if (std::abs(nc[i]) > std::abs(nc[k])) k = i;
    return nc[k] < 0.0 ? -normal : normal;
}

void stripStraightHandles(SplineCageData& cage) {
    for (auto& seg : cage.segments) {
        if (seg.a >= cage.vertices.size() || seg.b >= cage.vertices.size()) continue;
        if (spline_sampling::isStraightCubic(cage.vertices[seg.a].pos, cage.vertices[seg.b].pos, seg.ha, seg.hb)) {
            seg.ha = {};
            seg.hb = {};
            seg.hasSoft = true;
            seg.soft = false;
        }
    }
}

void CageConnection::append(SplineCageData& dst, const SplineCageData& src, const Mat4d& relative) {
    auto allocate = [&](char type, const std::string& id) {
        auto& used = type == 'v' ? vertexIds_ : type == 's' ? segmentIds_ : sequenceIds_;
        if (!id.empty() && used.insert(id).second) return id;
        std::string unique;
        do { unique = type + std::to_string(nextId_++); } while (!used.insert(unique).second);
        return unique;
    };
    if (dst.vertices.empty()) dst.approxAngle = src.approxAngle;
    const auto segmentBase = dst.segments.size(), sequenceBase = dst.sequences.size();
    appendCage(dst, src, allocate, &relative, true);
    // A detached span can still reference a named sequence. Map it once using
    // the original IDs so collisions cannot redirect a later sequence.
    size_t owned = 0;
    for (const auto& q : src.sequences) owned += q.segments.size();
    if (owned < src.segments.size() && !src.sequences.empty()) {
        std::unordered_map<std::string_view, size_t> renamed;
        for (size_t i = 0; i < src.sequences.size(); ++i) {
            const auto& id = src.sequences[i].id;
            if (!id.empty() && id != dst.sequences[sequenceBase + i].id) renamed.emplace(id, sequenceBase + i);
        }
        for (size_t i = 0; i < src.segments.size(); ++i) {
            auto& id = dst.segments[segmentBase + i].sequence;
            if (id != src.segments[i].sequence) continue;
            if (auto it = renamed.find(id); it != renamed.end()) id = dst.sequences[it->second].id;
        }
    }
    dst.nextId = std::max(dst.nextId, src.nextId);
}

SplineCageData mergeSplineCages(std::span<const SplineCageData> parts) {
    SplineCageData out;
    if (!parts.empty()) out.approxAngle = std::max(1.0, std::round(parts.front().approxAngle));
    size_t vertices = 0, segments = 0, sequences = 0, handles = 0;
    for (const auto& part : parts) {
        vertices += part.vertices.size();
        segments += part.segments.size();
        sequences += part.sequences.size();
        handles += part.freeHandles.size();
    }
    out.vertices.reserve(vertices);
    out.segments.reserve(segments);
    out.sequences.reserve(sequences);
    out.freeHandles.reserve(handles);
    for (size_t i = 0; i < parts.size(); ++i) {
        appendPrefixedCage(out, parts[i], "c" + std::to_string(i) + ":", true);
    }
    return out;
}

SplineCageData mergePatchSources(std::span<SplineCageData> sources) {
    if (sources.size() == 1) return std::move(sources.front());
    auto result = mergeSplineCages(sources);
    u32 offset = 0;
    size_t count = 0;
    for (const auto& source : sources) count += source.sourceCells.size();
    result.sourceCells.reserve(count);
    for (auto& source : sources) {
        for (auto& cell : source.sourceCells) {
            offsetCellEdges(cell, offset);
            result.sourceCells.push_back(std::move(cell));
        }
        offset += static_cast<u32>(source.segments.size());
    }
    return result;
}

bool classifySurfaceCell(const SplineCageData& cage,
                         const std::vector<std::vector<SplineCellEdgeRef>>& loops,
                         bool planar,
                         GeneratedQuadDescriptor& outQuad) {
    if (loops.size() != 1u || loops[0].size() != 4u) return false;
    surface_builder::ClassifiedQuad quad;
    for (size_t i = 0; i < 4; ++i) {
        const auto& ref = loops[0][i];
        const auto cp = segmentCp(cage, ref.edge);
        quad.edges[i] = ref.reversed ? reverseCp(cp) : cp;
    }
    if (!surface_builder::classifyQuad(quad, planar, len3)) return false;
    outQuad = {quad.mode, quad.base, quad.hasW, quad.hasW ? quad.w : std::array<f64, 4>{}, quad.flat};
    return true;
}

namespace {

std::vector<u8> computeHardProfileVerts(const SplineCageData& profile) {
    const size_t nv = profile.vertices.size();
    std::vector<std::vector<u32>> inc(nv);
    for (u32 si = 0; si < static_cast<u32>(profile.segments.size()); ++si) {
        const auto& s = profile.segments[si];
        if (s.a < nv) inc[s.a].push_back(si);
        if (s.b < nv && s.b != s.a) inc[s.b].push_back(si);
    }
    std::vector<u8> hard(nv, 0u);
    for (u32 v = 0; v < static_cast<u32>(nv); ++v) {
        if (inc[v].size() != 2u) {
            hard[v] = (inc[v].size() > 2u) ? 1u : 0u;
            continue;
        }
        const u32 s0 = inc[v][0], s1 = inc[v][1];
        const auto cp0 = segmentCp(profile, s0);
        const auto cp1 = segmentCp(profile, s1);
        const Vec3d tIn = (profile.segments[s0].b == v)
            ? unit3(spline_sampling::cubicTangent(cp0, 1.0))
            : (unit3(spline_sampling::cubicTangent(cp0, 0.0)) * -1.0);
        const Vec3d tOut = (profile.segments[s1].a == v)
            ? unit3(spline_sampling::cubicTangent(cp1, 0.0))
            : (unit3(spline_sampling::cubicTangent(cp1, 1.0)) * -1.0);
        const bool smooth = lenSq3(tIn) > 0.5 && lenSq3(tOut) > 0.5 &&
                            dot(tIn, tOut) > 0.0 && len3(cross(tIn, tOut)) <= 1e-4;
        hard[v] = smooth ? 0u : 1u;
    }
    return hard;
}

} // namespace

bool ExtrusionPlan::translateControl(Vec3d& point, Vec3d delta) noexcept {
    point = point + delta;
    return finite3(point);
}

bool ExtrudeGenOptions::supportsPlan() const noexcept {
    return std::isfinite(offset) && std::isfinite(startFillet) && std::isfinite(endFillet) &&
           !(startCap && startFillet != 0.0) && !(endCap && endFillet != 0.0) &&
           std::abs(offset) > 1e-9;
}

bool buildExtrusionSurfaceFromPlan(const ExtrusionPlan& plan,
                                   f64 offset,
                                   bool startCap,
                                   bool endCap,
                                   bool reused,
                                   DirectExtrusionSurface& outSurface) {
    outSurface = {};
    if (!std::isfinite(offset) || !std::isfinite(plan.normal.x) ||
        !std::isfinite(plan.normal.y) || !std::isfinite(plan.normal.z) ||
        plan.positions.size() % 3u || plan.indices.size() % 3u || plan.walls.size() % 2u) {
        return false;
    }
    const size_t count = plan.positions.size() / 3u;
    const u64 indices = static_cast<u64>(plan.indices.size()) * (u64{startCap} + u64{endCap})
                      + static_cast<u64>(plan.walls.size()) * 3u;
    if (!count || count > kInvalidU32 / 2u || indices / 3u > kInvalidU32 ||
        indices > outSurface.indices.max_size() || count > outSurface.vertices.max_size() / 6u)
        return false;
    for (u32 idx : plan.indices) {
        if (idx >= count) return false;
    }
    // A planar profile is a collection of chains and rings (degree <= 2).
    // Index each undirected edge by its lower vertex, then emit hard pairs
    // directly in lexicographic order. No hash set or per-offset sort.
    std::vector<std::array<u32, 2>> higher;
    ExpansionBudget budget{ExpansionBudget::remainingBytes()};
    if (!budget.reserve(higher, count) ||
        !budget.reserve(outSurface.vertices, count * 6ull) ||
        !budget.reserve(outSurface.indices, indices) ||
        !budget.reserve(outSurface.triEdgeFlags, indices / 3u)) return false;
    higher.resize(count, {kInvalidU32, kInvalidU32});
    u64 rim = 0;
    for (size_t i = 0; i < plan.walls.size(); i += 2u) {
        const auto [a, b] = std::minmax(plan.walls[i], plan.walls[i + 1u]);
        if (b >= count || a == b) return false;
        auto& [first, second] = higher[a];
        if (b == first || b == second) continue;
        if (second != kInvalidU32) return false;
        second = std::max(first, b);
        first = std::min(first, b);
        ++rim;
    }
    const auto hard = [&](u32 v) {
        return v < plan.isHardCornerVertex.size() && plan.isHardCornerVertex[v] != 0;
    };
    u64 vertical = 0;
    for (u32 v = 0; v < count; ++v) vertical += hard(v);
    const u64 hardIds = 2ull * (vertical + rim * (u64{startCap} + u64{endCap}));
    if (!budget.reserve(outSurface.patchHardEdges, hardIds)) return false;
    const Vec3d delta = plan.offsetVector(offset);
    if (!std::isfinite(delta.x) || !std::isfinite(delta.y) || !std::isfinite(delta.z)) return false;
    const bool reverse = offset < 0.0;
    outSurface.vertices.resize(count * 6u);
    Vec3d minMm{std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
    Vec3d maxMm{-minMm.x, -minMm.y, -minMm.z};
    const f64 d[3] = {delta.x, delta.y, delta.z};
    for (size_t at = 0; at < plan.positions.size(); at += 3u) {
        const f64 x0 = plan.positions[at + 0], y0 = plan.positions[at + 1], z0 = plan.positions[at + 2];
        const f64 x1 = x0 + d[0], y1 = y0 + d[1], z1 = z0 + d[2];
        if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(z0) ||
            !std::isfinite(x1) || !std::isfinite(y1) || !std::isfinite(z1)) {
            outSurface = {};
            return false;
        }
        minMm.x = std::min({minMm.x, x0, x1}); maxMm.x = std::max({maxMm.x, x0, x1});
        minMm.y = std::min({minMm.y, y0, y1}); maxMm.y = std::max({maxMm.y, y0, y1});
        minMm.z = std::min({minMm.z, z0, z1}); maxMm.z = std::max({maxMm.z, z0, z1});
    }
    Vec3d originMm{};
    const bool rebase = fast_patch::controlOrigin(minMm, maxMm, originMm);
    const f64 oArr[3] = {originMm.x, originMm.y, originMm.z};
    outSurface.hasLocalOrigin = rebase;
    outSurface.localOriginMm = originMm;
    Vec3f bmin{std::numeric_limits<f32>::infinity(), std::numeric_limits<f32>::infinity(), std::numeric_limits<f32>::infinity()};
    Vec3f bmax{-bmin.x, -bmin.y, -bmin.z};
    for (size_t at = 0; at < plan.positions.size(); at += 3u) {
        for (int k = 0; k < 3; ++k) {
            const f64 x = plan.positions[at + k];
            const f64 y = x + d[k];
            const f32 fx = static_cast<f32>(x - oArr[k]);
            const f32 fy = static_cast<f32>(y - oArr[k]);
            if (!std::isfinite(fx) || !std::isfinite(fy)) {
                outSurface = {};
                return false;
            }
            outSurface.vertices[at + k] = fx;
            outSurface.vertices[plan.positions.size() + at + k] = fy;
            if (k == 0) { bmin.x = std::min({bmin.x, fx, fy}); bmax.x = std::max({bmax.x, fx, fy}); }
            else if (k == 1) { bmin.y = std::min({bmin.y, fx, fy}); bmax.y = std::max({bmax.y, fx, fy}); }
            else { bmin.z = std::min({bmin.z, fx, fy}); bmax.z = std::max({bmax.z, fx, fy}); }
        }
    }
    auto isRim = [&](u32 a, u32 b) {
        if (a > b) std::swap(a, b);
        return higher[a][0] == b || higher[a][1] == b;
    };
    auto tri = [&](u32 a, u32 b, u32 c, u8 mask) {
        outSurface.indices.push_back(a);
        outSurface.indices.push_back(reverse ? c : b);
        outSurface.indices.push_back(reverse ? b : c);
        if (reverse) {
            mask = static_cast<u8>((mask & 1u) | ((mask & 2u) << 1u) | ((mask & 4u) >> 1u));
        }
        outSurface.triEdgeFlags.push_back(mask);
    };
    for (size_t i = 0; i < plan.indices.size(); i += 3u) {
        const u32 a = plan.indices[i], b = plan.indices[i + 1u], c = plan.indices[i + 2u];
        const bool eBC = isRim(b, c);
        const bool eCA = isRim(c, a);
        const bool eAB = isRim(a, b);
        if (startCap) {
            // Triangle (v0=a, v1=c, v2=b): bit0=(c,b), bit1=(b,a), bit2=(a,c)
            const u8 mask = static_cast<u8>((eBC ? 1u : 0u) | (eAB ? 2u : 0u) | (eCA ? 4u : 0u));
            tri(a, c, b, mask);
        }
        if (endCap) {
            // Triangle (v0=a', v1=b', v2=c'): bit0=(b,c), bit1=(c,a), bit2=(a,b)
            const u8 mask = static_cast<u8>((eBC ? 1u : 0u) | (eCA ? 2u : 0u) | (eAB ? 4u : 0u));
            tri(a + static_cast<u32>(count), b + static_cast<u32>(count), c + static_cast<u32>(count), mask);
        }
    }
    for (size_t i = 0; i < plan.walls.size(); i += 2u) {
        const u32 a = plan.walls[i], b = plan.walls[i + 1u];
        const bool cornerA = (a < plan.isCornerVertex.size()) && (plan.isCornerVertex[a] != 0u);
        const bool cornerB = (b < plan.isCornerVertex.size()) && (plan.isCornerVertex[b] != 0u);
        // Tri 1: (v0=a, v1=b, v2=bTop) -> bit0=(b,bTop) vertical at b, bit1=diagonal(0), bit2=(a,b) bottom rim
        tri(a, b, b + static_cast<u32>(count), static_cast<u8>((cornerB ? 1u : 0u) | 4u));
        // Tri 2: (v0=a, v1=bTop, v2=aTop) -> bit0=(bTop,aTop) top rim, bit1=(aTop,a) vertical at a, bit2=diagonal(0)
        tri(a, b + static_cast<u32>(count), a + static_cast<u32>(count), static_cast<u8>(1u | (cornerA ? 2u : 0u)));
    }
    const u32 n = static_cast<u32>(count);
    auto pair = [&](u32 a, u32 b) {
        outSurface.patchHardEdges.push_back(a);
        outSurface.patchHardEdges.push_back(b);
    };
    for (u32 a = 0; a < n; ++a) {
        if (startCap) for (u32 b : higher[a]) if (b != kInvalidU32) pair(a, b);
        if (hard(a)) pair(a, a + n);
    }
    if (endCap) {
        for (u32 a = 0; a < n; ++a)
            for (u32 b : higher[a]) if (b != kInvalidU32) pair(a + n, b + n);
    }
    outSurface.boundsMin = bmin;
    outSurface.boundsMax = bmax;
    outSurface.cells = plan.cells - (2u - static_cast<u32>(startCap) - static_cast<u32>(endCap)) * plan.capCells;
    outSurface.vertexCount = static_cast<u32>(outSurface.vertices.size() / 3u);
    outSurface.triCount = static_cast<u32>(outSurface.indices.size() / 3u);
    outSurface.profileReused = reused;
    outSurface.independentSources = 1u;
    return true;
}

namespace {
// Consecutive closed contours already define a unique traversal. For open
// chains, partitions or authored boundaries the general resolver owns it.
bool hasOrderedContours(const SplineCageData& profile, std::span<const u32> degree) {
    if (profile.segments.empty() || profile.vertices.size() != profile.segments.size()) return false;
    for (u32 d : degree) if (d != 2u) return false;
    size_t expected = 0;
    for (const auto& contour : profile.sequences) {
        if (!contour.closed || contour.segments.size() < 2u) return false;
        u32 vertex = contour.first;
        for (const u32 edge : contour.segments) {
            if (edge != expected++ || edge >= profile.segments.size()) return false;
            const auto& e = profile.segments[edge];
            if (e.a != vertex || e.boundary || e.a == e.b) return false;
            vertex = e.b;
        }
        if (vertex != contour.first) return false;
    }
    return expected == profile.segments.size();
}

bool orderedCaps(const SplineCageData& profile, const FittedPlane& plane,
                 const ExtrusionPlan& plan, std::span<const std::vector<u32>> edgeIds,
                 std::vector<cage_resolver::ResolvedCell>& fills) {
    std::vector<cage_resolver::PlanarNestRegion> regions(profile.sequences.size());
    std::vector<LoopRefList> loops(regions.size());
    Vec3d lo = profile.vertices.front().pos, hi = lo;
    for (const auto& v : profile.vertices) {
        lo = {std::min(lo.x, v.pos.x), std::min(lo.y, v.pos.y), std::min(lo.z, v.pos.z)};
        hi = {std::max(hi.x, v.pos.x), std::max(hi.y, v.pos.y), std::max(hi.z, v.pos.z)};
    }
    const auto eps = cage_resolver::ResolveOptions{}.tolerance * std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z});
    for (u32 i = 0; i < regions.size(); ++i) {
        auto& region = regions[i];
        region.component = i;
        const auto& ids = profile.sequences[i].segments;
        auto& loop = loops[i];
        loop.reserve(ids.size());
        auto& poly = region.poly;
        poly.reserve(ids.size());
        for (const auto edge : ids) {
            loop.push_back({edge, false});
            const auto& samples = edgeIds[edge];
            for (size_t k = 0; k + 1 < samples.size(); ++k) {
                const size_t at = 3ull * samples[k];
                const auto p = Vec3d{plan.positions[at], plan.positions[at+1], plan.positions[at+2]} - plane.origin;
                poly.push_back({dot(p, plane.u), dot(p, plane.v)});
            }
        }
        f64 twiceArea = 0.0;
        for (size_t k = 1; k + 1 < poly.size(); ++k) {
            const auto a = poly[k] - poly[0], b = poly[k + 1] - poly[0];
            twiceArea += a.x * b.y - b.x * a.y;
        }
        region.area = std::abs(twiceArea) * 0.5;
        if (!(region.area > eps * eps)) return false;
        if (twiceArea < 0) {
            // Like the resolver, start at the first edge in either direction.
            std::reverse(loop.begin() + 1, loop.end());
            for (auto& ref : loop) ref.reversed = true;
        }
    }
    std::vector<std::vector<u32>> children;
    cage_resolver::nestPlanarRegions(regions, children, eps);
    for (u32 i = 0; i < regions.size(); ++i) {
        bool hole = false;
        for (i32 parent = regions[i].parent; parent >= 0; parent = regions[parent].parent) hole = !hole;
        if (hole) continue;
        auto& cell = fills.emplace_back();
        cell.loops.push_back(std::move(loops[i]));
        for (const u32 child : children[i]) cell.loops.push_back(reverseLoopRefs(loops[child]));
    }
    return true;
}

struct DirectExtrusionResult {
    SplineCageData cage;
    DirectExtrusionSurface surface;
};

bool buildPlanarExtrusion(const SplineCageData& profile,
                          const ExtrudeGenOptions& opts,
                          const ExtrusionPlan* cachedPlan,
                          ExtrusionPlan* retainPlan,
                          DirectExtrusionResult& out,
                          std::string* outError) {
    if (!opts.supportsPlan()) return false;

    ExtrusionPlan plan;
    if (!cachedPlan) {
        std::vector<Vec3d> points;
        if (profile.segments.size() > points.max_size() / 4u) return false;
        points.reserve(4u * profile.segments.size());
        for (u32 i = 0; i < static_cast<u32>(profile.segments.size()); ++i) {
            const auto cp = segmentCp(profile, i);
            points.insert(points.end(), cp.begin(), cp.end());
        }
        const FittedPlane plane = fitPlaneNe(points);
        if (!plane.planar || dot(profileNormal(profile), plane.normal) < 1.0 - 1e-12) return false;
        f64 scale = 1.0;
        for (const auto& p : points) scale = std::max({scale, std::abs(p.x), std::abs(p.y), std::abs(p.z)});
        if (plane.maxError > 128.0 * kEps * scale) return false;

        cage_resolver::ResolveResult resolved;
        std::vector<u32> degree(profile.vertices.size(), 0);
        for (const auto& e : profile.segments) {
            if (e.a < degree.size()) ++degree[e.a];
            if (e.b < degree.size()) ++degree[e.b];
        }
        for (u32 d : degree) if (d > 2u) return false;
        const bool ordered = hasOrderedContours(profile, degree) &&
            cage_resolver::axisAlignedProfile(profile.segments.size(), [&](size_t i) { return points.data() + 4u * i; });
        std::vector<u32> unfilled;
        if (!ordered) {
            if (!resolveSourceCaps(profile, resolved)) return false;

            std::vector<u32> uses(profile.segments.size(), 0);
            for (const auto& f : resolved.fills) {
                for (const auto& loop : f.loops) {
                    for (const auto& ref : loop) {
                        if (ref.edge < uses.size()) ++uses[ref.edge];
                    }
                }
            }
            for (u32 i = 0; i < static_cast<u32>(uses.size()); ++i) {
                if (uses[i] == 0u) unfilled.push_back(i);
                else if (uses[i] != 1u) return false;
            }
            std::unordered_set<u32> incoming, outgoing;
            std::unordered_map<u32, std::vector<u32>> unfilledAdj;
            for (u32 id : unfilled) {
                const auto& e = profile.segments[id];
                if (outgoing.count(e.a) || incoming.count(e.b)) return false;
                outgoing.insert(e.a);
                incoming.insert(e.b);
                unfilledAdj[e.a].push_back(id);
                unfilledAdj[e.b].push_back(id);
            }
            std::unordered_set<u32> seen;
            for (u32 seed : unfilled) {
                if (seen.count(seed)) continue;
                bool open = false;
                std::vector<u32> stack{seed};
                while (!stack.empty()) {
                    const u32 id = stack.back();
                    stack.pop_back();
                    if (!seen.insert(id).second) continue;
                    const auto& e = profile.segments[id];
                    for (u32 v : {e.a, e.b}) {
                        if (degree[v] == 1u) open = true;
                        auto it = unfilledAdj.find(v);
                        if (it != unfilledAdj.end()) {
                            for (u32 nxt : it->second) if (!seen.count(nxt)) stack.push_back(nxt);
                        }
                    }
                }
                if (!open) return false;
            }
        }

        // A vertex owns one sample, interior knots belong to exactly one edge.
        // Keep their first-seen order for cap triangles and face-varying data.
        std::vector<u32> vertexIds(profile.vertices.size(), kInvalidU32);
        std::vector<std::vector<u32>> edgeIds(profile.segments.size());
        spline_sampling::AdaptiveBatch scratch;
        const auto hard = computeHardProfileVerts(profile);
        plan.positions.reserve(3u * profile.vertices.size());
        plan.isCornerVertex.reserve(profile.vertices.size());
        plan.isHardCornerVertex.reserve(profile.vertices.size());
        if (retainPlan) plan.knots.reserve(profile.segments.size());
        auto point = [&](u32 index) -> Vec3d {
            const size_t i = static_cast<size_t>(index) * 3u;
            return {plan.positions[i], plan.positions[i + 1], plan.positions[i + 2]};
        };
        for (u32 id = 0; id < profile.segments.size(); ++id) {
            const auto& edge = profile.segments[id];
            const auto cp = segmentCp(profile, id);
            const auto samples = spline_sampling::segmentKnots(
                cp.data(), edge.ha, edge.hb, segApproxAngle(profile, id), scratch);
            if (samples.size() < 2u) return false;
            auto& ids = edgeIds[id];
            ids.reserve(samples.size());
            for (size_t i = 0; i < samples.size(); ++i) {
                const u32 v = i == 0 ? edge.a : i + 1 == samples.size() ? edge.b : kInvalidU32;
                const bool corner = v != kInvalidU32;
                u32 index = corner ? vertexIds[v] : kInvalidU32;
                if (index == kInvalidU32) {
                    if (plan.isCornerVertex.size() >= kInvalidU32 / 2u ||
                        plan.positions.size() > plan.positions.max_size() - 3u) return false;
                    const Vec3d pos = spline_sampling::cubicPoint(cp.data(), samples[i].t);
                    index = static_cast<u32>(plan.isCornerVertex.size());
                    if (corner) vertexIds[v] = index;
                    plan.positions.insert(plan.positions.end(), {pos.x, pos.y, pos.z});
                    plan.isCornerVertex.push_back(static_cast<u8>(corner));
                    plan.isHardCornerVertex.push_back(static_cast<u8>(corner && hard[v] != 0));
                }
                if (i) {
                    if (dist3(point(ids.back()), point(index)) == 0.0) return false;
                    if (retainPlan) plan.knots.push_back(samples[i].t);
                }
                ids.push_back(index);
            }
        }

        if (ordered && !orderedCaps(profile, plane, plan, edgeIds, resolved.fills)) return false;
        for (const auto& fill : resolved.fills) {
            std::vector<std::vector<Vec3d>> loopPos;
            std::vector<std::vector<u32>> loopIds;
            for (const auto& loop : fill.loops) {
                std::vector<Vec3d> lp;
                std::vector<u32> li;
                for (const auto& ref : loop) {
                    const auto& ids = edgeIds[ref.edge];
                    for (size_t j = 0; j + 1u < ids.size(); ++j) {
                        const u32 index = ids[ref.reversed ? ids.size() - 1u - j : j];
                        lp.push_back(point(index));
                        li.push_back(index);
                    }
                }
                if (lp.size() < 3u) return false;
                loopPos.push_back(std::move(lp));
                loopIds.push_back(std::move(li));
            }
            std::vector<u32> cellTris;
            // Intersecting contours have no direct cap. They remain editable
            // cage geometry just like open or nonplanar construction profiles.
            if (!fast_patch::triangulatePlanarLoops3D(loopPos, loopIds, cellTris)) return false;
            i32 sign = 0;
            for (size_t i = 0; i + 2u < cellTris.size() && sign == 0; i += 3u) {
                const Vec3d a = point(cellTris[i]);
                const Vec3d b = point(cellTris[i + 1u]);
                const Vec3d c = point(cellTris[i + 2u]);
                const f64 d = dot(cross(b - a, c - a), plane.normal);
                if (std::abs(d) > 1e-18) sign = d > 0.0 ? 1 : -1;
            }
            if (sign == 0) return false;
            for (size_t i = 0; i + 2u < cellTris.size(); i += 3u) {
                plan.indices.push_back(cellTris[i]);
                plan.indices.push_back(sign > 0 ? cellTris[i + 1u] : cellTris[i + 2u]);
                plan.indices.push_back(sign > 0 ? cellTris[i + 2u] : cellTris[i + 1u]);
            }
            for (const auto& loop : fill.loops) {
                for (const auto& ref : loop) {
                    const auto& ids = edgeIds[ref.edge];
                    const bool rev = ref.reversed != (sign < 0);
                    for (size_t i = 1; i < ids.size(); ++i) {
                        const size_t at = rev ? ids.size() - i : i;
                        plan.walls.push_back(ids[rev ? at : at - 1]);
                        plan.walls.push_back(ids[rev ? at - 1 : at]);
                    }
                }
            }
        }
        for (u32 id : unfilled) {
            const auto& ids = edgeIds[id];
            for (size_t i = 1; i < ids.size(); ++i) {
                plan.walls.push_back(ids[i - 1u]);
                plan.walls.push_back(ids[i]);
            }
        }
        plan.normal = plane.normal;
        for (u32 v = 0; v < static_cast<u32>(degree.size()); ++v) {
            if (degree[v] == 1u) plan.ends.push_back(v);
        }
        const u64 cells = profile.segments.size() + 2ull * resolved.fills.size();
        if (cells > kInvalidU32) return false;
        plan.cells = static_cast<u32>(cells);
        plan.capCells = static_cast<u32>(resolved.fills.size());
    }

    const auto& used = cachedPlan ? *cachedPlan : plan;
    if (!buildExtrusionSurfaceFromPlan(used, opts.offset, opts.startCap, opts.endCap,
                                       cachedPlan != nullptr, out.surface)) {
        if (outError) *outError = "Extrusion surface exceeds representable geometry or available storage";
        return false;
    }
    if (!buildExtrusionCageDirect(profile, used.offsetVector(opts.offset), opts, used.ends, out.cage, outError))
        return false;
    if (retainPlan && !cachedPlan) {
        plan.controls.reserve(profile.vertices.size());
        for (const auto& vertex : profile.vertices) plan.controls.push_back(vertex.pos);
        *retainPlan = std::move(plan);
    }
    return true;
}
} // namespace

static bool generateSingleCage(const GeneratorParams& params,
                               std::span<const SplineCageData> inputs,
                               SplineCageData& outCage,
                               GeneratedCellPlan& outPlan,
                               std::string* outError) {
    outPlan = {};
    if (params.kind == GeneratorKind::SplinePatch) {
        outCage = mergeSplineCages(inputs);
        outCage.version = 2; // Independent faces are transient, never authored.
        if (!params.resolvePatch) return true;
        outPlan.present = true;
        outPlan.independentSources = static_cast<u32>(inputs.size());
        u32 offset = 0;
        for (size_t i = 0; i < inputs.size(); ++i) {
            cage_resolver::ResolveResult plan;
            if (!cage_resolver::resolveCage(inputs[i], {}, plan, outError)) return false;
            for (size_t j = 0; j < plan.fills.size(); ++j) {
                auto& cell = plan.fills[j];
                GeneratedFace face;
                face.planar = cell.planar;
                face.sides = cell.sides;
                face.hasArea = cell.hasArea;
                face.omitArea = plan.diagnostics.translatedRings;
                face.area = cell.area;
                face.loops = std::move(cell.loops);
                appendSourceFace(outPlan, std::move(face), i, j, offset);
            }
            offset += static_cast<u32>(inputs[i].segments.size());
        }
        return true;
    }
    if (params.kind == GeneratorKind::Lathe) {
        return buildLatheCage(inputs[0], params.lathe, outCage, outPlan, outError);
    }
    if (params.kind == GeneratorKind::Sweep) {
        if (inputs.size() < 2u) {
            if (outError) *outError = "Sweep needs two splines";
            return false;
        }
        return buildSweepCage(inputs[0], inputs[1], params.sweep, outCage, outPlan, outError);
    }
    // Extrude
    const auto& r = inputs[0];
    const auto topo = resolveSplineTopology(r);
    const Vec3d offsetVec = profileNormal(r) * params.extrude.offset;
    const f64 startSize = params.extrude.startCap ? params.extrude.startFillet : 0.0;
    const f64 endSize = params.extrude.endCap ? params.extrude.endFillet : 0.0;
    if (startSize != 0.0 || endSize != 0.0) {
        ExtrudeGenOptions fo = params.extrude;
        fo.startFillet = startSize;
        fo.endFillet = endSize;
        return buildExtrudeFilletCage(r, fo, outCage, outPlan, outError);
    }
    if (!topo.planarContours.empty()) {
        return buildExtrudeContourCage(r, offsetVec, params.extrude, outCage, outPlan, outError);
    }
    return buildOpenExtrudeCage(r, offsetVec, params.extrude, outCage, outPlan, outError);
}

bool generateSplineCage(const GeneratorParams& params,
                        std::span<const SplineCageData> inputs,
                        GeneratorOutput& out,
                        std::string* outError,
                        std::span<const ExtrusionPlan* const> cachedPlans,
                        ExtrusionPlan* retainPlan) {
    out = {};
    if (inputs.empty() && params.kind != GeneratorKind::SplinePatch) {
        if (outError) *outError = "Choose a spline profile";
        return false;
    }
    if (params.kind == GeneratorKind::Extrude) {
        if (!std::isfinite(params.extrude.offset) || !std::isfinite(params.extrude.startFillet) ||
            !std::isfinite(params.extrude.endFillet)) {
            if (outError) *outError = "Extrude parameters must be finite";
            return false;
        }
    } else if (params.kind == GeneratorKind::Lathe) {
        if (!std::isfinite(params.lathe.angleDeg)) {
            if (outError) *outError = "Lathe angle must be finite";
            return false;
        }
    }
    for (const auto& c : inputs) {
        for (const auto& v : c.vertices) {
            if (!finite3(v.pos)) {
                if (outError) *outError = "Generator input contains non-finite vertices";
                return false;
            }
        }
        for (const auto& s : c.segments) {
            if (s.a >= c.vertices.size() || s.b >= c.vertices.size()) {
                if (outError) *outError = "Generator input segment references out-of-range vertex";
                return false;
            }
            if (!finite3(s.ha) || !finite3(s.hb)) {
                if (outError) *outError = "Generator input contains non-finite handles";
                return false;
            }
            if (s.approxAngle.has_value() && !std::isfinite(*s.approxAngle)) {
                if (outError) *outError = "Generator input contains non-finite segment approxAngle";
                return false;
            }
        }
    }
    if (params.kind == GeneratorKind::Extrude && params.direct) {
        std::vector<DirectExtrusionResult> parts;
        parts.reserve(inputs.size());
        bool allDirect = true;
        for (size_t i = 0; i < inputs.size(); ++i) {
            const ExtrusionPlan* cached = i < cachedPlans.size() ? cachedPlans[i] : nullptr;
            DirectExtrusionResult dr;
            std::string error;
            if (!buildPlanarExtrusion(inputs[i], params.extrude, cached,
                                      inputs.size() == 1u ? retainPlan : nullptr, dr, &error)) {
                if (!error.empty()) {
                    if (outError) *outError = std::move(error);
                    return false;
                }
                allDirect = false;
                break;
            }
            parts.push_back(std::move(dr));
        }
        if (allDirect && !parts.empty()) {
            out.hasDirect = true;
            if (parts.size() == 1u) {
                out.cage = std::move(parts[0].cage);
                out.directSurface = std::move(parts[0].surface);
                return true;
            }
            Vec3f bmin{std::numeric_limits<f32>::infinity(), std::numeric_limits<f32>::infinity(), std::numeric_limits<f32>::infinity()};
            Vec3f bmax{-bmin.x, -bmin.y, -bmin.z};
            Vec3d wMin{std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
            Vec3d wMax{-wMin.x, -wMin.y, -wMin.z};
            bool anyHasLo = false;
            u64 totalV = 0, totalI = 0, totalHard = 0, cells = 0;
            bool allReused = true;
            for (const auto& p : parts) {
                if (p.surface.hasLocalOrigin) anyHasLo = true;
                wMin.x = std::min(wMin.x, static_cast<f64>(p.surface.boundsMin.x) + p.surface.localOriginMm.x);
                wMin.y = std::min(wMin.y, static_cast<f64>(p.surface.boundsMin.y) + p.surface.localOriginMm.y);
                wMin.z = std::min(wMin.z, static_cast<f64>(p.surface.boundsMin.z) + p.surface.localOriginMm.z);
                wMax.x = std::max(wMax.x, static_cast<f64>(p.surface.boundsMax.x) + p.surface.localOriginMm.x);
                wMax.y = std::max(wMax.y, static_cast<f64>(p.surface.boundsMax.y) + p.surface.localOriginMm.y);
                wMax.z = std::max(wMax.z, static_cast<f64>(p.surface.boundsMax.z) + p.surface.localOriginMm.z);
                totalV += p.surface.vertices.size();
                totalI += p.surface.indices.size();
                totalHard += p.surface.patchHardEdges.size();
                cells += p.surface.cells;
                if (!p.surface.profileReused) allReused = false;
            }
            Vec3d mergedLo{};
            const bool mergedHasLo = fast_patch::controlOrigin(wMin, wMax, mergedLo);
            out.directSurface.hasLocalOrigin = mergedHasLo;
            out.directSurface.localOriginMm = mergedLo;
            ExpansionBudget budget{ExpansionBudget::remainingBytes()};
            if (totalV / 3u > kInvalidU32 || totalI / 3u > kInvalidU32 || cells > kInvalidU32 ||
                !budget.reserve(out.directSurface.vertices, totalV) ||
                !budget.reserve(out.directSurface.indices, totalI) ||
                !budget.reserve(out.directSurface.triEdgeFlags, totalI / 3u) ||
                !budget.reserve(out.directSurface.patchHardEdges, totalHard) ||
                !budget.reserve(out.sources, parts.size())) {
                if (outError) *outError = "Combined extrusion exceeds available storage";
                return false;
            }
            for (auto& p : parts) {
                const u32 baseV = static_cast<u32>(out.directSurface.vertices.size() / 3u);
                if (mergedHasLo || anyHasLo) {
                    const f64 sx = p.surface.localOriginMm.x - mergedLo.x;
                    const f64 sy = p.surface.localOriginMm.y - mergedLo.y;
                    const f64 sz = p.surface.localOriginMm.z - mergedLo.z;
                    for (size_t vi = 0; vi + 2u < p.surface.vertices.size(); vi += 3u) {
                        const f32 nx = static_cast<f32>(static_cast<f64>(p.surface.vertices[vi + 0]) + sx);
                        const f32 ny = static_cast<f32>(static_cast<f64>(p.surface.vertices[vi + 1]) + sy);
                        const f32 nz = static_cast<f32>(static_cast<f64>(p.surface.vertices[vi + 2]) + sz);
                        out.directSurface.vertices.push_back(nx);
                        out.directSurface.vertices.push_back(ny);
                        out.directSurface.vertices.push_back(nz);
                        bmin.x = std::min(bmin.x, nx); bmin.y = std::min(bmin.y, ny); bmin.z = std::min(bmin.z, nz);
                        bmax.x = std::max(bmax.x, nx); bmax.y = std::max(bmax.y, ny); bmax.z = std::max(bmax.z, nz);
                    }
                } else {
                    out.directSurface.vertices.insert(out.directSurface.vertices.end(),
                                                      p.surface.vertices.begin(), p.surface.vertices.end());
                    bmin.x = std::min(bmin.x, p.surface.boundsMin.x);
                    bmin.y = std::min(bmin.y, p.surface.boundsMin.y);
                    bmin.z = std::min(bmin.z, p.surface.boundsMin.z);
                    bmax.x = std::max(bmax.x, p.surface.boundsMax.x);
                    bmax.y = std::max(bmax.y, p.surface.boundsMax.y);
                    bmax.z = std::max(bmax.z, p.surface.boundsMax.z);
                }
                for (u32 idx : p.surface.indices) out.directSurface.indices.push_back(idx + baseV);
                out.directSurface.triEdgeFlags.insert(out.directSurface.triEdgeFlags.end(),
                                                      p.surface.triEdgeFlags.begin(), p.surface.triEdgeFlags.end());
                // Each source owns a disjoint range of vertices and sorted pairs.
                for (const u32 v : p.surface.patchHardEdges) out.directSurface.patchHardEdges.push_back(v + baseV);
                out.sources.push_back(std::move(p.cage));
            }
            out.hasSources = true;
            out.directSurface.boundsMin = bmin;
            out.directSurface.boundsMax = bmax;
            out.directSurface.cells = static_cast<u32>(cells);
            out.directSurface.vertexCount = static_cast<u32>(out.directSurface.vertices.size() / 3u);
            out.directSurface.triCount = static_cast<u32>(out.directSurface.indices.size() / 3u);
            out.directSurface.profileReused = allReused;
            out.directSurface.independentSources = static_cast<u32>(parts.size());
            out.cage = mergeSplineCages(out.sources);
            return true;
        }
    }

    const bool independent = (params.kind == GeneratorKind::Extrude || params.kind == GeneratorKind::Lathe) &&
                             inputs.size() > 1u;
    if (independent) {
        const char* family = params.kind == GeneratorKind::Lathe ? "lathe" : "extrude";
        out.resolved.present = true;
        out.resolved.independentSources = static_cast<u32>(inputs.size());
        u32 offset = 0;
        out.sources.reserve(inputs.size());
        for (size_t i = 0; i < inputs.size(); ++i) {
            SplineCageData sc;
            GeneratedCellPlan sp;
            if (!generateSingleCage(params, {&inputs[i], 1}, sc, sp, outError)) return false;
            if (sp.generatedFamily == family) ++out.resolved.constructionSources;
            for (size_t j = 0; j < sp.fills.size(); ++j) {
                appendSourceFace(out.resolved, std::move(sp.fills[j]), i, j, offset);
            }
            offset += static_cast<u32>(sc.segments.size());
            out.sources.push_back(std::move(sc));
        }
        out.hasSources = true;
        out.cage = mergeSplineCages(out.sources);
        if (out.resolved.constructionSources == inputs.size()) out.resolved.generatedFamily = family;
        return true;
    }

    return generateSingleCage(params, inputs, out.cage, out.resolved, outError);
}

bool buildGeneratorCageMeters(const CageGenerator& gen,
                              std::span<const SplineCageData> inputsMeters,
                              SplineCageData& outCageMeters,
                              std::string* outError,
                              CanonicalMesh* outPlanarMeters) {
    const bool sweep = gen.type == SplineShapeType::Sweep;
    const bool lathe = gen.type == SplineShapeType::Lathe;
    if (inputsMeters.empty() || (sweep && inputsMeters.size() != 2u) ||
        (!sweep && !lathe && gen.type != SplineShapeType::Extrude)) {
        if (outError) *outError = "Invalid generator or spline input count";
        return false;
    }

    auto normalizeSequences = [](SplineCageData& d) {
        std::unordered_set<std::string> seenQ;
        std::vector<u8> owned(d.segments.size(), 0u);
        std::vector<SplineSequence> validSeqs;
        validSeqs.reserve(d.sequences.size());
        for (const auto& q : d.sequences) {
            if (q.segments.empty() || q.id.empty() || seenQ.contains(q.id)) continue;
            bool ok = true;
            u32 prevB = kInvalidU32;
            std::vector<u32> tmpUsed;
            for (u32 si : q.segments) {
                if (si >= d.segments.size() || owned[si]) { ok = false; break; }
                const auto& s = d.segments[si];
                if (s.a >= d.vertices.size() || s.b >= d.vertices.size() || s.a == s.b) { ok = false; break; }
                if (s.sequence != q.id) { ok = false; break; }
                if (prevB != kInvalidU32 && prevB != s.a) { ok = false; break; }
                prevB = s.b;
                tmpUsed.push_back(si);
            }
            if (!ok) continue;
            const u32 firstV = d.segments[q.segments.front()].a;
            if (q.first != firstV) continue;
            if (q.closed && prevB != firstV) continue;
            seenQ.insert(q.id);
            for (u32 si : tmpUsed) owned[si] = 1u;
            validSeqs.push_back(q);
        }
        u32 nextSeqIdx = 1u;
        for (u32 i = 0; i < static_cast<u32>(d.segments.size()); ++i) {
            if (owned[i]) continue;
            if (d.segments[i].a >= d.vertices.size() || d.segments[i].b >= d.vertices.size() ||
                d.segments[i].a == d.segments[i].b) continue;
            std::string qid = "q" + std::to_string(nextSeqIdx++);
            while (seenQ.contains(qid)) qid = "q" + std::to_string(nextSeqIdx++);
            seenQ.insert(qid);
            SplineSequence sq{};
            sq.id = qid;
            sq.first = d.segments[i].a;
            u32 cur = i;
            u32 endV = d.segments[i].b;
            for (;;) {
                owned[cur] = 1u;
                d.segments[cur].sequence = qid;
                sq.segments.push_back(cur);
                endV = d.segments[cur].b;
                if (endV == sq.first) { sq.closed = true; break; }
                u32 nextSeg = kInvalidU32;
                for (u32 j = cur + 1u; j < static_cast<u32>(d.segments.size()); ++j) {
                    if (!owned[j] && d.segments[j].a == endV && d.segments[j].a != d.segments[j].b) {
                        nextSeg = j;
                        break;
                    }
                }
                if (nextSeg == kInvalidU32) break;
                cur = nextSeg;
            }
            validSeqs.push_back(std::move(sq));
        }
        d.sequences = std::move(validSeqs);
        if (d.nextId == 0u) d.nextId = static_cast<u32>(d.vertices.size() + d.segments.size() + d.sequences.size() + 1u);
    };

    std::vector<SplineCageData> scaledInputs(inputsMeters.begin(), inputsMeters.end());
    for (auto& c : scaledInputs) {
        normalizeSequences(c);
        scaleCageInPlace(c, 1000.0);
    }

    GeneratorParams params{};
    params.kind = sweep ? GeneratorKind::Sweep : lathe ? GeneratorKind::Lathe : GeneratorKind::Extrude;
    params.direct = (outPlanarMeters != nullptr);
    const auto& ep = gen.extrude;
    params.extrude.offset = ep.offsetMm();
    params.extrude.startFillet = ep.startMm();
    params.extrude.endFillet = ep.endMm();
    params.extrude.startCap = ep.capStart;
    params.extrude.endCap = ep.capEnd;
    params.extrude.startRound = ep.startBevelRound;
    params.extrude.endRound = ep.endBevelRound;
    params.lathe.angleDeg = gen.lathe.angleDeg;
    const Mat4d identity = Mat4d::identity();
    if (lathe && std::memcmp(gen.latheAxis.m, identity.m, sizeof(identity.m)) != 0) {
        params.lathe.hasAxis = true;
        params.lathe.axis = gen.latheAxis;
        for (int i = 12; i < 15; ++i) params.lathe.axis.m[i] *= 1000.0;
    }
    params.sweep.parallelMovement = gen.sweep.parallelMovement;

    GeneratorOutput genOut;
    if (!generateSplineCage(params, scaledInputs, genOut, outError)) return false;

    if (outPlanarMeters && genOut.hasDirect && !genOut.directSurface.indices.empty()) {
        CanonicalMesh mesh;
        const size_t nVerts = genOut.directSurface.vertices.size() / 3u;
        mesh.positions.resize(nVerts);
        for (size_t i = 0; i < nVerts; ++i) {
            mesh.positions[i] = {
                genOut.directSurface.vertices[i * 3u] * 0.001f,
                genOut.directSurface.vertices[i * 3u + 1u] * 0.001f,
                genOut.directSurface.vertices[i * 3u + 2u] * 0.001f,
            };
        }
        mesh.indices = std::move(genOut.directSurface.indices);
        if (genOut.directSurface.triEdgeFlags.size() == mesh.indices.size() / 3u) {
            mesh.triEdgeFlags = std::move(genOut.directSurface.triEdgeFlags);
        }
        for (u32 idx : mesh.indices) {
            if (idx >= mesh.positions.size()) return false;
        }
        mesh.computePatchHardNormals(genOut.directSurface.patchHardEdges);
        if (genOut.directSurface.hasLocalOrigin) {
            mesh.localOrigin = genOut.directSurface.localOriginMm * 0.001;
        }
        mesh.recomputeBounds();
        *outPlanarMeters = std::move(mesh);
        return true;
    }

    std::vector<SplineCell> sourceCells;
    if (genOut.resolved.present && !genOut.resolved.fills.empty()) {
        sourceCells.reserve(genOut.resolved.fills.size());
        for (auto& f : genOut.resolved.fills) {
            SplineCell cell;
            cell.loops = std::move(f.loops);
            cell.gridKind = f.gridKind;
            cell.hasPlanar = true;
            cell.planar = f.planar;
            sourceCells.push_back(std::move(cell));
        }
    } else {
        sourceCells = cage_resolver::resolveCageCells(genOut.cage);
    }
    if (outPlanarMeters && sourceCells.empty()) {
        if (outError) *outError = "Generator produced no surface cells";
        return false;
    }

    scaleCageInPlace(genOut.cage, 0.001);
    genOut.cage.sourceCells = std::move(sourceCells);
    outCageMeters = std::move(genOut.cage);
    return true;
}

} // namespace frame::spline_generators
