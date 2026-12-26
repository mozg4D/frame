#if defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

#include "geometry/spline_generators.hpp"

#include "geometry/cage_resolver.hpp"
#include "geometry/fast_patch_topology.hpp"
#include "geometry/spline_outline.hpp"
#include "geometry/spline_sampling.hpp"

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
inline bool same3(Vec3d a, Vec3d b, f64 tol = 1e-10) { return dist3(a, b) <= tol; }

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

std::string toBase36(u32 v) {
    static constexpr char kDigits[] = "0123456789abcdefghijklmnopqrstuvwxyz";
    if (v == 0u) return "0";
    char buf[16];
    int n = 0;
    while (v > 0u) {
        buf[n++] = kDigits[v % 36u];
        v /= 36u;
    }
    std::string out(n, '\0');
    for (int i = 0; i < n; ++i) out[i] = buf[n - 1 - i];
    return out;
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
    v.id = "v" + toBase36(c.nextId++);
    v.pos = pos;
    c.vertices.push_back(std::move(v));
    return idx;
}

u32 addSequence(SplineCageData& c, bool closed) {
    const u32 idx = static_cast<u32>(c.sequences.size());
    SplineSequence q;
    q.id = "q" + toBase36(c.nextId++);
    q.closed = closed;
    q.first = kInvalidU32;
    c.sequences.push_back(std::move(q));
    return idx;
}

u32 addSegment(SplineCageData& c, u32 seqIdx, u32 a, u32 b, Vec3d ha = {}, Vec3d hb = {}) {
    const u32 idx = static_cast<u32>(c.segments.size());
    SplineSegment s;
    s.id = "s" + toBase36(c.nextId++);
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

inline std::pair<std::array<Vec3d, 4>, std::array<Vec3d, 4>> splitCubic3(const std::array<Vec3d, 4>& e, f64 t) {
    const Vec3d n = mix3(e[0], e[1], t);
    const Vec3d r = mix3(e[1], e[2], t);
    const Vec3d s = mix3(e[2], e[3], t);
    const Vec3d o = mix3(n, r, t);
    const Vec3d a = mix3(r, s, t);
    const Vec3d i = mix3(o, a, t);
    return {{{e[0], n, o, i}}, {{i, a, s, e[3]}}};
}

inline Vec3d cubicEval3(const std::array<Vec3d, 4>& cp, f64 t) {
    const f64 s = 1.0 - t;
    return cp[0] * (s * s * s) + cp[1] * (3.0 * s * s * t) + cp[2] * (3.0 * s * t * t) + cp[3] * (t * t * t);
}

inline Vec3d cubicDeriv3(const std::array<Vec3d, 4>& cp, f64 t) {
    const f64 s = 1.0 - t;
    return (cp[1] - cp[0]) * (3.0 * s * s) + (cp[2] - cp[1]) * (6.0 * s * t) + (cp[3] - cp[2]) * (3.0 * t * t);
}

// Exact port of index.html SurfacePatch.tangentVector (for single cubic Bezier).
Vec3d surfacePatchTangentVector(const std::array<Vec3d, 4>& c, f64 t) {
    const Vec3d d = cubicDeriv3(c, t);
    if (lenSq3(d) > 1e-24) return d;
    if (t <= 1e-12) {
        for (int i = 1; i < 4; ++i) {
            const Vec3d v = c[i] - c[0];
            if (lenSq3(v) > 1e-24) return v;
        }
    } else if (t >= 1.0 - 1e-12) {
        for (int i = 2; i >= 0; --i) {
            const Vec3d v = c[3] - c[i];
            if (lenSq3(v) > 1e-24) return v;
        }
    } else {
        const f64 u = 1.0 - t;
        const Vec3d v = ((c[2] - c[1] * 2.0 + c[0]) * u + (c[3] - c[2] * 2.0 + c[1]) * t) * 6.0;
        if (lenSq3(v) > 1e-24) return v;
    }
    return c[3] - c[0];
}

// Exact port of index.html Q(data, segId, t) splitting a segment in-place.
void splitSegmentInPlace(SplineCageData& data, u32 segIdx, f64 t) {
    const auto cp = segmentCp(data, segIdx);
    const auto [left, right] = splitCubic3(cp, t);
    const u32 oldB = data.segments[segIdx].b;
    const std::string seqId = data.segments[segIdx].sequence;
    const bool soft = data.segments[segIdx].soft;
    const bool hasSoft = data.segments[segIdx].hasSoft;
    const bool boundary = data.segments[segIdx].boundary;
    const bool hasBoundary = data.segments[segIdx].hasBoundary;
    const std::optional<f64> approx = data.segments[segIdx].approxAngle;

    const u32 midV = addVertex(data, left[3]);
    data.segments[segIdx].b = midV;
    data.segments[segIdx].ha = left[1] - left[0];
    data.segments[segIdx].hb = left[2] - left[3];

    const u32 newSegIdx = static_cast<u32>(data.segments.size());
    SplineSegment ns;
    ns.id = "s" + toBase36(data.nextId++);
    ns.a = midV;
    ns.b = oldB;
    ns.ha = right[1] - right[0];
    ns.hb = right[2] - right[3];
    ns.sequence = seqId;
    ns.hasSoft = hasSoft;
    ns.soft = soft;
    ns.hasBoundary = hasBoundary;
    ns.boundary = boundary;
    ns.approxAngle = approx;
    data.segments.push_back(std::move(ns));

    for (auto& q : data.sequences) {
        if (q.id == seqId) {
            auto it = std::find(q.segments.begin(), q.segments.end(), segIdx);
            if (it != q.segments.end()) q.segments.insert(it + 1, newSegIdx);
            break;
        }
    }
}

void appendPrefixedCage(SplineCageData& dst, const SplineCageData& src, const std::string& prefix) {
    const u32 vBase = static_cast<u32>(dst.vertices.size());
    const u32 sBase = static_cast<u32>(dst.segments.size());
    dst.vertices.reserve(dst.vertices.size() + src.vertices.size());
    for (const auto& v : src.vertices) {
        SplineVertex nv = v;
        nv.id = prefix + v.id;
        dst.vertices.push_back(std::move(nv));
    }
    dst.segments.reserve(dst.segments.size() + src.segments.size());
    for (const auto& s : src.segments) {
        SplineSegment ns = s;
        ns.id = prefix + s.id;
        ns.a = vBase + s.a;
        ns.b = vBase + s.b;
        if (!ns.sequence.empty()) ns.sequence = prefix + ns.sequence;
        dst.segments.push_back(std::move(ns));
    }
    dst.sequences.reserve(dst.sequences.size() + src.sequences.size());
    for (const auto& q : src.sequences) {
        SplineSequence nq = q;
        nq.id = prefix + q.id;
        if (nq.first != kInvalidU32) nq.first = vBase + nq.first;
        for (u32& si : nq.segments) si = sBase + si;
        dst.sequences.push_back(std::move(nq));
    }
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
// ConstructedSurface (index.html:5221-5599)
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

LoopRefList reverseLoopRefs(const LoopRefList& loop) {
    LoopRefList out(loop.size());
    for (size_t i = 0; i < loop.size(); ++i) {
        const auto& r = loop[loop.size() - 1u - i];
        out[i] = {r.edge, !r.reversed};
    }
    return out;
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
            const Vec3d v = cross(cubicEval3(cp, nodes[i]), cubicDeriv3(cp, nodes[i]));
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
    const f64 nc[3] = {n.x, n.y, n.z};
    int axis = -1;
    for (int i = 0; i < 3; ++i) {
        if (std::abs(nc[i]) > 1e-12) { axis = i; break; }
    }
    if (axis < 0) return false;
    const bool flip = nc[axis] < 0.0;
    if (flip) loops[0] = reverseLoopRefs(loops[0]);
    const Vec3d outer = flip ? -n : n;
    for (size_t i = 1; i < loops.size(); ++i) {
        if (dot(loopAreaNormal(c, loops[i]), outer) > 0.0) {
            loops[i] = reverseLoopRefs(loops[i]);
        }
    }
    out.loops = std::move(loops);
    out.hasPlaneNormal = true;
    out.planeNormal = outer;
    return true;
}

bool resolveSourceCaps(const SplineCageData& profile, cage_resolver::ResolveResult& out) {
    cage_resolver::ResolveOptions opts;
    std::string err;
    if (!cage_resolver::resolveCage(profile, opts, out, &err)) return false;
    if (out.diagnostics.candidateCapReached) return false;
    if (out.diagnostics.hasCycleSearchComplete && !out.diagnostics.cycleSearchComplete) return false;
    return true;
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
            for (const auto& ref : loop) {
                if (ref.edge >= edgeMap.size() || !edgeMap[ref.edge].has_value()) return false;
                const auto& m = *edgeMap[ref.edge];
                if (ref.reversed) {
                    const auto rev = reverseLoopRefs(m);
                    mappedLoop.insert(mappedLoop.end(), rev.begin(), rev.end());
                } else {
                    mappedLoop.insert(mappedLoop.end(), m.begin(), m.end());
                }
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

std::string sortedEdgeKey(std::vector<u32> ids) {
    std::sort(ids.begin(), ids.end());
    std::string k;
    for (size_t i = 0; i < ids.size(); ++i) {
        if (i) k.push_back('|');
        k += std::to_string(ids[i]);
    }
    return k;
}

bool buildBoundaryCaps(const SplineCageData& data,
                       const std::vector<PendingFace>& faces,
                       std::vector<PendingFace>& outFaces) {
    outFaces.clear();
    std::unordered_map<u32, u32> used;
    std::unordered_set<std::string> existing;
    for (const auto& f : faces) {
        std::vector<u32> ids;
        for (const auto& loop : f.loops) {
            for (const auto& ref : loop) {
                ++used[ref.edge];
                ids.push_back(ref.edge);
            }
        }
        existing.insert(sortedEdgeKey(std::move(ids)));
    }
    std::vector<u32> singleEdges;
    for (const auto& [edge, count] : used) {
        if (count == 1u) singleEdges.push_back(edge);
    }
    if (singleEdges.empty()) return true;
    std::sort(singleEdges.begin(), singleEdges.end());

    // Build subgraph preserving original ordering.
    std::unordered_set<u32> selected(singleEdges.begin(), singleEdges.end());
    std::unordered_map<u32, u32> vertRemap;
    std::vector<u32> subToOrigEdge;
    SplineCageData sub = makeEmptyCage(data.approxAngle);
    for (u32 eIdx = 0; eIdx < static_cast<u32>(data.segments.size()); ++eIdx) {
        if (!selected.count(eIdx)) continue;
        const auto& e = data.segments[eIdx];
        for (u32 ov : {e.a, e.b}) {
            if (!vertRemap.count(ov)) {
                const u32 nv = static_cast<u32>(sub.vertices.size());
                vertRemap[ov] = nv;
                sub.vertices.push_back(data.vertices[ov]);
            }
        }
    }
    // JS preserves original Object.entries(data.vertices) order for sub.vertices.
    sub.vertices.clear();
    vertRemap.clear();
    for (u32 vIdx = 0; vIdx < static_cast<u32>(data.vertices.size()); ++vIdx) {
        bool needed = false;
        for (u32 eIdx : singleEdges) {
            if (data.segments[eIdx].a == vIdx || data.segments[eIdx].b == vIdx) { needed = true; break; }
        }
        if (needed) {
            vertRemap[vIdx] = static_cast<u32>(sub.vertices.size());
            sub.vertices.push_back(data.vertices[vIdx]);
        }
    }
    for (u32 eIdx : singleEdges) {
        SplineSegment ns = data.segments[eIdx];
        ns.a = vertRemap[ns.a];
        ns.b = vertRemap[ns.b];
        ns.sequence.clear();
        sub.segments.push_back(std::move(ns));
        subToOrigEdge.push_back(eIdx);
    }

    cage_resolver::ResolveResult plan;
    if (!resolveSourceCaps(sub, plan)) return false;

    for (const auto& f : plan.fills) {
        std::vector<u32> edgeIds;
        std::unordered_set<u32> edgeIdSet;
        std::unordered_set<u32> boundaryVerts;
        std::vector<LoopRefList> mappedLoops;
        for (const auto& loop : f.loops) {
            LoopRefList ml;
            for (const auto& ref : loop) {
                const u32 oe = subToOrigEdge[ref.edge];
                edgeIds.push_back(oe);
                edgeIdSet.insert(oe);
                boundaryVerts.insert(data.segments[oe].a);
                boundaryVerts.insert(data.segments[oe].b);
                ml.push_back({oe, ref.reversed});
            }
            mappedLoops.push_back(std::move(ml));
        }
        if (existing.count(sortedEdgeKey(edgeIds))) continue;
        bool chordFound = false;
        for (u32 eIdx = 0; eIdx < static_cast<u32>(data.segments.size()); ++eIdx) {
            if (edgeIdSet.count(eIdx)) continue;
            const auto& e = data.segments[eIdx];
            if (boundaryVerts.count(e.a) && boundaryVerts.count(e.b)) {
                chordFound = true;
                break;
            }
        }
        if (chordFound) continue;
        PendingFace face;
        if (orientCapLoops(data, std::move(mappedLoops), f.planar, face)) {
            outFaces.push_back(std::move(face));
        }
    }
    return true;
}

bool finishConstructedSurface(const SplineCageData& data,
                              const std::vector<PendingFace>& input,
                              const char* family,
                              GeneratedCellPlan& outPlan) {
    outPlan = {};
    if (data.vertices.empty()) return false;
    Vec3d lo{std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
    Vec3d hi{-lo.x, -lo.y, -lo.z};
    for (const auto& v : data.vertices) {
        lo.x = std::min(lo.x, v.pos.x); lo.y = std::min(lo.y, v.pos.y); lo.z = std::min(lo.z, v.pos.z);
        hi.x = std::max(hi.x, v.pos.x); hi.y = std::max(hi.y, v.pos.y); hi.z = std::max(hi.z, v.pos.z);
    }
    const f64 span = std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z});
    const f64 planarTolerance = 1e-7 * (span != 0.0 ? span : 1.0);

    std::vector<GeneratedFace> faces;
    std::vector<bool> hasCachedNormal;
    std::vector<Vec3d> cachedNormal;
    std::unordered_set<std::string> unique;
    std::vector<std::vector<std::pair<u32, u8>>> incidence(data.segments.size());

    for (const auto& src : input) {
        std::vector<LoopRefList> loops;
        loops.reserve(src.loops.size());
        for (const auto& l : src.loops) {
            LoopRefList fl;
            for (const auto& r : l) {
                if (r.edge < data.segments.size()) fl.push_back(r);
            }
            if (fl.size() < 2u) return false;
            loops.push_back(std::move(fl));
        }
        if (loops.empty()) return false;
        std::unordered_set<u32> used;
        std::vector<u32> usedVec;
        for (const auto& loop : loops) {
            for (size_t j = 0; j < loop.size(); ++j) {
                const auto& ref = loop[j];
                const auto& edge = data.segments[ref.edge];
                const auto& next = loop[(j + 1u) % loop.size()];
                const auto& following = data.segments[next.edge];
                if (used.count(ref.edge)) return false;
                const u32 endV = ref.reversed ? edge.a : edge.b;
                const u32 startNext = next.reversed ? following.b : following.a;
                if (endV != startNext) return false;
                used.insert(ref.edge);
                usedVec.push_back(ref.edge);
            }
        }
        const std::string key = sortedEdgeKey(std::move(usedVec));
        if (unique.count(key)) return false;
        unique.insert(key);

        bool planar = false;
        if (src.hasPlanar) {
            planar = src.planar;
        } else {
            std::vector<Vec3d> pts;
            for (const auto& loop : loops) {
                for (const auto& ref : loop) {
                    const auto cp = segmentCp(data, ref.edge);
                    pts.insert(pts.end(), cp.begin(), cp.end());
                }
            }
            const FittedPlane pl = fitPlaneNe(pts);
            planar = pl.maxError <= planarTolerance && pts.size() >= 3u && pl.tolerance > 0.0;
        }
        if (!planar && (loops.size() != 1u || loops[0].size() > 5u)) return false;
        if (!planar) {
            for (auto& loop : loops) {
                size_t at = 0;
                for (size_t j = 1; j < loop.size(); ++j) {
                    const auto& e = data.segments[loop[j].edge];
                    const auto& f = data.segments[loop[at].edge];
                    const u32 vj = loop[j].reversed ? e.b : e.a;
                    const u32 va = loop[at].reversed ? f.b : f.a;
                    if (vj < va) at = j;
                }
                if (at) std::rotate(loop.begin(), loop.begin() + static_cast<ptrdiff_t>(at), loop.end());
            }
        }
        const u32 faceIdx = static_cast<u32>(faces.size());
        GeneratedFace face;
        face.id = std::to_string(faceIdx);
        face.planar = planar;
        face.sides = static_cast<u32>(loops[0].size());
        face.loops = std::move(loops);
        face.surfaceKind = planar ? SurfaceKindTag::Planar
                         : (face.sides == 4u ? SurfaceKindTag::Quad : SurfaceKindTag::General);
        face.generated = true;
        face.gridKind = src.gridKind;
        hasCachedNormal.push_back(src.hasPlaneNormal);
        cachedNormal.push_back(src.planeNormal);
        for (const auto& loop : face.loops) {
            for (const auto& ref : loop) {
                incidence[ref.edge].push_back({faceIdx, static_cast<u8>(ref.reversed ? 1 : 0)});
            }
        }
        faces.push_back(std::move(face));
    }
    if (faces.empty()) return false;
    for (const auto& list : incidence) {
        if (list.size() > 2u) return false;
    }

    std::vector<std::vector<std::pair<u32, u8>>> adj(faces.size());
    for (const auto& list : incidence) {
        if (list.size() == 2u) {
            const auto& a = list[0];
            const auto& b = list[1];
            const u8 parity = a.second == b.second ? 1u : 0u;
            adj[a.first].push_back({b.first, parity});
            adj[b.first].push_back({a.first, parity});
        }
    }
    std::vector<i8> flips(faces.size(), -1);
    std::vector<std::vector<u32>> components;
    for (u32 i = 0; i < static_cast<u32>(faces.size()); ++i) {
        if (flips[i] >= 0) continue;
        std::vector<u32> comp;
        std::vector<u32> stack{i};
        flips[i] = 0;
        while (!stack.empty()) {
            const u32 f = stack.back();
            stack.pop_back();
            comp.push_back(f);
            for (const auto& [next, parity] : adj[f]) {
                const i8 wanted = static_cast<i8>(flips[f] ^ parity);
                if (flips[next] < 0) {
                    flips[next] = wanted;
                    stack.push_back(next);
                } else if (flips[next] != wanted) {
                    return false;
                }
            }
        }
        components.push_back(std::move(comp));
    }

    auto witness = [&](const GeneratedFace& face) -> std::array<u32, 3> {
        bool has = false;
        std::array<u32, 3> best{};
        for (const auto& loop : face.loops) {
            const size_t n = loop.size();
            for (size_t i = 0; i < n; ++i) {
                const auto& ref = loop[i];
                const auto& edge = data.segments[ref.edge];
                const u32 vert = ref.reversed ? edge.b : edge.a;
                const u32 a = ref.edge;
                const u32 b = loop[(i + n - 1u) % n].edge;
                const std::array<u32, 3> score{vert, std::min(a, b), std::max(a, b)};
                if (!has || score < best) { best = score; has = true; }
            }
        }
        return best;
    };

    for (const auto& comp : components) {
        std::vector<u32> planarPool;
        for (u32 i : comp) if (faces[i].planar) planarPool.push_back(i);
        const auto& pool = planarPool.empty() ? comp : planarPool;
        u32 seed = pool[0];
        auto best = witness(faces[seed]);
        for (u32 i : pool) {
            const auto score = witness(faces[i]);
            if (score < best) { seed = i; best = score; }
        }
        const LoopRefList loop = flips[seed] ? reverseLoopRefs(faces[seed].loops[0]) : faces[seed].loops[0];
        bool flip = false;
        if (faces[seed].planar) {
            const Vec3d n = hasCachedNormal[seed]
                ? (flips[seed] ? -cachedNormal[seed] : cachedNormal[seed])
                : loopAreaNormal(data, loop);
            const f64 nc[3] = {n.x, n.y, n.z};
            int axis = -1;
            for (int k = 0; k < 3; ++k) if (std::abs(nc[k]) > 1e-12) { axis = k; break; }
            if (axis < 0) return false;
            flip = nc[axis] < 0.0;
        } else {
            size_t at = 0;
            for (size_t i = 1; i < loop.size(); ++i) {
                const auto& a = data.segments[loop[i].edge];
                const auto& b = data.segments[loop[at].edge];
                const u32 vi = loop[i].reversed ? a.b : a.a;
                const u32 va = loop[at].reversed ? b.b : b.a;
                if (vi < va) at = i;
            }
            flip = loop[at].edge > loop[(at + loop.size() - 1u) % loop.size()].edge;
        }
        if (flip) {
            for (u32 i : comp) flips[i] ^= 1;
        }
    }

    for (size_t i = 0; i < faces.size(); ++i) {
        if (flips[i]) {
            for (auto& l : faces[i].loops) l = reverseLoopRefs(l);
        }
    }

    std::vector<u8> keep(faces.size(), 1);
    for (const auto& comp : components) {
        std::unordered_set<u32> pending(comp.begin(), comp.end());
        std::vector<std::vector<u32>> regions;
        while (!pending.empty()) {
            const u32 start = *pending.begin();
            pending.erase(start);
            std::vector<u32> region;
            std::vector<u32> stack{start};
            while (!stack.empty()) {
                const u32 i = stack.back();
                stack.pop_back();
                region.push_back(i);
                for (const auto& loop : faces[i].loops) {
                    for (const auto& ref : loop) {
                        if (data.segments[ref.edge].boundary) continue;
                        for (const auto& [j, _] : incidence[ref.edge]) {
                            if (pending.erase(j)) stack.push_back(j);
                        }
                    }
                }
            }
            regions.push_back(std::move(region));
        }
        if (regions.size() > 1u) {
            std::sort(regions.begin(), regions.end(), [](const auto& a, const auto& b) {
                return a.size() > b.size();
            });
            for (u32 i : comp) keep[i] = 0;
            if (regions[0].size() > regions[1].size()) {
                for (u32 i : regions[0]) keep[i] = 1;
            }
        }
    }

    std::vector<GeneratedFace> fills;
    for (size_t i = 0; i < faces.size(); ++i) {
        if (keep[i]) fills.push_back(std::move(faces[i]));
    }
    if (fills.empty()) return false;

    for (auto& f : fills) {
        GeneratedQuadDescriptor q;
        if (classifySurfaceCell(data, f.loops, f.planar, q)) {
            f.hasQuad = true;
            f.quad = q;
            f.surfaceKind = q.mode == 0 ? SurfaceKindTag::Translation : SurfaceKindTag::Ruled;
        }
    }

    std::vector<u32> counts(data.segments.size(), 0);
    for (const auto& f : fills) {
        for (const auto& loop : f.loops) {
            for (const auto& ref : loop) ++counts[ref.edge];
        }
    }
    bool sourceClosed = true;
    for (u32 id = 0; id < static_cast<u32>(data.segments.size()); ++id) {
        if (incidence[id].size() != 2u) sourceClosed = false;
        if (data.segments[id].boundary && counts[id] == 2u) outPlan.unresolvedBoundary.push_back(id);
        if (counts[id] == 1u) outPlan.boundaryEdges.push_back(id);
        else if (counts[id] == 0u) outPlan.unusedEdges.push_back(id);
    }
    const bool hasDiscarded = fills.size() != faces.size();
    outPlan.present = true;
    outPlan.sourceClosed = sourceClosed;
    outPlan.status = (sourceClosed && !hasDiscarded && outPlan.unresolvedBoundary.empty())
        ? "closed-candidate" : "surface-open";
    outPlan.generatedFamily = family;
    outPlan.generatedCells = static_cast<u32>(fills.size());
    outPlan.cycleSearchComplete = true;
    outPlan.candidateCapReached = false;
    outPlan.hasSelectionSearchComplete = true;
    outPlan.selectionSearchComplete = true;
    outPlan.hasForcedSelection = true;
    outPlan.forcedSelection = true;
    outPlan.planarRule = "even-odd";
    outPlan.hasGeometricIntersectionCheck = true;
    outPlan.geometricIntersectionCheck = false;

    std::unordered_map<std::string, u32> kindCounts;
    auto kindName = [](SurfaceKindTag k) -> const char* {
        switch (k) {
            case SurfaceKindTag::Planar: return "planar";
            case SurfaceKindTag::Quad: return "quad";
            case SurfaceKindTag::Translation: return "translation";
            case SurfaceKindTag::Ruled: return "ruled";
            default: return "general";
        }
    };
    for (const auto& f : fills) ++kindCounts[kindName(f.surfaceKind)];
    for (const auto& kv : kindCounts) outPlan.knownSurfaceKinds.push_back(kv);
    std::sort(outPlan.knownSurfaceKinds.begin(), outPlan.knownSurfaceKinds.end());
    outPlan.fills = std::move(fills);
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
                    const auto [l, r] = splitCubic3(cv, 0.5);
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

    if (!validateSplineCage(outData, outError)) return false;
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

bool buildOpenExtrudeCage(const SplineCageData& profile,
                          Vec3d offsetVec,
                          const SplineTopology& /*topo*/,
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
    outData = makeEmptyCage(profile.approxAngle);
    SplineCageData top = profile;
    for (auto& v : top.vertices) v.pos = v.pos + offsetVec;
    appendPrefixedCage(outData, profile, "bottom:");
    appendPrefixedCage(outData, top, "top:");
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
        const u32 q = addSequence(outData, false);
        const u32 seg = addSegment(outData, q, v, nVert + v);
        outData.segments[seg].hasBoundary = true;
        outData.segments[seg].boundary = (degree[v] == 1u);
        rails[v] = seg;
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
// Direct Planar Extrusion (orderedExtrusion, planarExtrusion, extrusionMesh)
// =============================================================================

inline bool directExtrusionSettings(const ExtrudeGenOptions& opts) {
    return std::isfinite(opts.offset) && std::isfinite(opts.startFillet) && std::isfinite(opts.endFillet) &&
           !((opts.startCap && opts.startFillet != 0.0) || (opts.endCap && opts.endFillet != 0.0)) &&
           std::abs(opts.offset) > 1e-9;
}

std::vector<spline_sampling::SampledCubicPoint> sampleSeg(const SplineCageData& c, u32 segIdx) {
    const auto& s = c.segments[segIdx];
    std::vector<spline_sampling::SampledCubicPoint> pts;
    spline_sampling::sampleCubicSegment(c.vertices[s.a].pos, c.vertices[s.b].pos, s.ha, s.hb, segApproxAngle(c, segIdx), pts);
    return pts;
}

bool buildExtrusionCageDirect(const SplineCageData& profile,
                              Vec3d delta,
                              const ExtrudeGenOptions& opts,
                              const std::vector<u32>& ends,
                              SplineCageData& outData) {
    outData = makeEmptyCage(profile.approxAngle);
    SplineCageData top = profile;
    for (auto& v : top.vertices) v.pos = v.pos + delta;
    appendPrefixedCage(outData, profile, "bottom:");
    appendPrefixedCage(outData, top, "top:");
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
    std::unordered_set<u32> endSet(ends.begin(), ends.end());
    for (u32 v = 0; v < nVert; ++v) {
        const u32 q = addSequence(outData, false);
        const u32 seg = addSegment(outData, q, v, nVert + v);
        outData.segments[seg].hasBoundary = true;
        outData.segments[seg].boundary = endSet.count(v) != 0u;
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
                    const Vec3d p = cubicEval3(cp, t);
                    const f64 r = hypot2(p.x, p.z);
                    if (r > bestR) { bestR = r; bestT = t; }
                }
                splitSegmentInPlace(profile, i, bestT);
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
    if (!validateSplineCage(outData, outError)) return false;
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
    Vec3d bend{};
    f64 stretch = 1.0;
    Mat3Cols columns{};
};

struct SweepSpanInfo {
    bool line = false;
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
};

bool initSweepAxis(const SplineCageData& src, SweepAxis& out, std::string* outError) {
    out = {};
    out.data = src;
    for (const auto& chain : extractGraphChains(out.data)) {
        if (chain.closed && chain.edges.size() == 2u) {
            for (const auto& e : chain.edges) splitSegmentInPlace(out.data, e.id, 0.5);
        }
    }
    out.chains = extractGraphChains(out.data);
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

Vec3d sweepJoint(const SweepAxis& left, const SweepAxis& right) {
    std::vector<Vec3d> L, R;
    for (u32 id : left.vertexOrder) L.push_back(left.vertices.at(id));
    L.push_back(left.center);
    for (u32 id : right.vertexOrder) R.push_back(right.vertices.at(id));
    R.push_back(right.center);
    f64 distance = std::numeric_limits<f64>::infinity();
    bool hasJoint = false;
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
                hasJoint = true;
            }
        }
    }
    return joint;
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

SweepStrip buildSweepChain(const SweepAxis& axis, const OrderedChain& chain, Vec3d joint) {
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
        dirs.push_back({unit3(surfacePatchTangentVector(cp, 0.0)), unit3(surfacePatchTangentVector(cp, 1.0))});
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
        if (lenSq3(t) < 1e-18) t = hasOut ? out : in;
        t = unit3(t);
        SweepFrame f;
        f.p = axis.vertices.at(order.vertices[j]);
        f.t = t;
        f.station = dist / total;
        if (hasIn && hasOut && dot(in, out) < 1.0 - 1e-10) {
            f.hasBend = true;
            f.bend = unit3(out - in);
            f.stretch = std::min(4.0, 1.0 / std::max(1e-8, dot(t, in)));
        }
        if (j < strip.curves.size()) dist += controlPolyLen(strip.curves[j]);
        strip.frames.push_back(f);
    }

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

SweepField buildSweepFields(const SweepAxis& axis, const SweepAxis& other, Vec3d joint, bool tangent) {
    SweepField field;
    std::vector<Vec3d> displaced;
    displaced.reserve(other.controls.size());
    for (const auto& p : other.controls) displaced.push_back(p - joint);
    f64 reach = 0.0;
    for (const auto& chain : axis.chains) {
        SweepStrip strip = buildSweepChain(axis, chain, joint);
        for (auto& f : strip.frames) f.columns = strip.makeColumns(&f, {f.n, f.b, f.t});
        if (tangent) {
            for (size_t j = 0; j < strip.edges.size(); ++j) {
                const auto& f = strip.frames[j];
                const auto& h = strip.frames[(j + 1u) % strip.frames.size()];
                const Vec3d dir = h.p - f.p;
                const f64 len = len3(dir);
                if (len <= 1e-10) continue;
                const Vec3d d0 = h.columns[0] - f.columns[0];
                const Vec3d d1 = h.columns[1] - f.columns[1];
                const Vec3d d2 = h.columns[2] - f.columns[2];
                const f64 turnRate = chain.closed ? (len3(h.t - f.t) / len) : 0.0;
                for (const auto& p : displaced) {
                    const Vec3d deltaRot = d0 * p.x + d1 * p.y + d2 * p.z;
                    if (chain.closed) {
                        reach = std::max(reach, std::max(len3(deltaRot) / len, turnRate * len3(p)));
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
    field.strength = tangent ? std::max(0.0, std::min({1.0, 0.75 / std::max(0.75, reach), 2.0 - reach})) : 0.0;
    return field;
}

struct RmfSample {
    Vec3d t{}, n{}, b{};
};

RmfSample evalSweepRmf(const SweepFrame& start, const SweepFrame& finish, const std::array<Vec3d, 4>& cp, f64 c) {
    if (c <= 0.0) return {start.t, start.n, start.b};
    if (c >= 1.0) return {finish.t, finish.n, finish.b};
    auto tangentAt = [&](f64 u) { return unit3(surfacePatchTangentVector(cp, u)); };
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
    const bool alignedStart = dot(start.t, unit3(surfacePatchTangentVector(cp, 0.0))) > 1.0 - 1e-10;
    const bool alignedEnd = dot(finish.t, unit3(surfacePatchTangentVector(cp, 1.0))) > 1.0 - 1e-10;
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

std::vector<u32> computeSweepOffsets(SweepAxis& axis, const SweepAxis& other, Vec3d joint) {
    const f64 strength = axis.field.strength;
    std::vector<u32> split;
    std::vector<Vec3d> offsets;
    offsets.reserve(other.controls.size());
    f64 extent = 0.0;
    for (const auto& p : other.controls) {
        const Vec3d d = p - joint;
        offsets.push_back(d);
        extent = std::max(extent, len3(d));
    }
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
            if (strength == 0.0 || isLine) {
                handles[0] = axis.frames.at(e.from);
                handles[1] = axis.frames.at(e.to);
            } else {
                const Vec3d rawCp[4] = {cp[0], cp[1], cp[2], cp[3]};
                const f64 turn = spline_sampling::splineTurnIntegral(rawCp, 0.0, 1.0, 1e-5);
                const bool refine = turn > (kPiD * 0.5 + 1e-5);
                const RmfFit fit = fitSweepRmf(cp, start, finish, refine);
                if (refine) {
                    std::vector<Vec3d> samples;
                    samples.reserve(offsets.size());
                    for (const auto& p : offsets) {
                        const Vec3d q = align.apply(p);
                        samples.push_back({dot(q, first.n), dot(q, first.b), dot(q, first.t)});
                    }
                    bool needsSplit = false;
                    const f64 lim = 0.005 * extent + 1e-12;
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
            axis.spans[e.id] = {isLine, handles};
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
    const Vec3d joint = sweepJoint(U, V);
    const bool tangent = !opts.parallelMovement;
    for (int pass = 0; pass <= 8; ++pass) {
        U.field = buildSweepFields(U, V, joint, tangent);
        V.field = buildSweepFields(V, U, joint, tangent);
        U.frames.clear(); U.spans.clear();
        V.frames.clear(); V.spans.clear();
        const auto su = computeSweepOffsets(U, V, joint);
        const auto sv = computeSweepOffsets(V, U, joint);
        if ((su.empty() && sv.empty()) || pass == 8) break;
        if (!su.empty()) {
            SplineCageData next = U.data;
            for (u32 id : su) splitSegmentInPlace(next, id, 0.5);
            if (!initSweepAxis(next, U, outError)) return false;
        }
        if (!sv.empty()) {
            SplineCageData next = V.data;
            for (u32 id : sv) splitSegmentInPlace(next, id, 0.5);
            if (!initSweepAxis(next, V, outError)) return false;
        }
    }

    const f64 la = (std::isfinite(left.approxAngle) && left.approxAngle > 0.0) ? left.approxAngle : 10.0;
    const f64 ra = (std::isfinite(right.approxAngle) && right.approxAngle > 0.0) ? right.approxAngle : 10.0;
    const f64 angle = std::min(la, ra);
    outData = makeEmptyCage(angle);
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

    auto emit = [&](SweepAxis& axis, const SweepAxis& other, auto&& vertexFn) {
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
                    std::array<Vec3d, 2> h{};
                    for (int k = 0; k < 2; ++k) {
                        if (info.line) { h[k] = {}; continue; }
                        const Mat3Cols& base = axis.frames.at(k ? e.b : e.a);
                        const Mat3Cols delta{
                            info.handles[k][0] - base[0],
                            info.handles[k][1] - base[1],
                            info.handles[k][2] - base[2],
                        };
                        const Vec3d fitted = refs[k] + sweepApply(delta, p - joint);
                        const f64 sign = k ? -1.0 : 1.0;
                        if (l2 > 1e-18) {
                            if (sign * dot(refs[k], ab) <= 0.0 && sign * dot(fitted, ab) < 0.0) fallback[k] = true;
                            scale[k] = std::min(scale[k], 0.45 * std::sqrt(l2 / std::max(1e-30, lenSq3(refs[k]))));
                        }
                        h[k] = fitted;
                    }
                    samples.push_back({s, t, h, ab, id, seqIds[ri], refs});
                }
                for (auto& sm : samples) {
                    const f64 l2 = lenSq3(sm.ab);
                    if (info.line || axis.field.strength == 0.0 || l2 < 1e-18) continue;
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
                    copyApprox(axis.data, span.id, outData, key);
                    axis.copies[sm.id][span.id] = {key, rev};
                }
            }
        }
    };

    emit(U, V, [&](u32 s, u32 t) { return pairs.at(pairKey(s, t)); });
    const u32 sweepRows = static_cast<u32>(outData.sequences.size());
    emit(V, U, [&](u32 t, u32 s) { return pairs.at(pairKey(s, t)); });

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

    if (!validateSplineCage(outData, outError)) return false;
    stripStraightHandles(outData);
    if (appendCaps(U, V) && appendCaps(V, U) && finishConstructedSurface(outData, faces, "sweep", outPlan)) {
        outPlan.hasSweepRows = true;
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

void mergeResolvedPlans(const std::vector<GeneratedCellPlan>& plans,
                        const std::vector<SplineCageData>& sources,
                        const char* family,
                        GeneratedCellPlan& out) {
    out = {};
    out.present = true;
    bool allSameFamily = true;
    u32 constructionCount = 0;
    bool allCycles = true;
    bool anyCap = false;
    u32 segOffset = 0;
    for (size_t i = 0; i < plans.size(); ++i) {
        const auto& p = plans[i];
        if (p.generatedFamily == family) ++constructionCount;
        else allSameFamily = false;
        if (!p.cycleSearchComplete) allCycles = false;
        if (p.candidateCapReached) anyCap = true;
        for (size_t j = 0; j < p.fills.size(); ++j) {
            GeneratedFace nf = p.fills[j];
            nf.id = "source:" + std::to_string(i) + ":" + std::to_string(j);
            for (auto& loop : nf.loops) {
                for (auto& ref : loop) ref.edge += segOffset;
            }
            out.fills.push_back(std::move(nf));
        }
        segOffset += static_cast<u32>(sources[i].segments.size());
    }
    if (allSameFamily && family && *family) out.generatedFamily = family;
    out.constructionSources = constructionCount;
    out.independentSources = static_cast<u32>(sources.size());
    out.cycleSearchComplete = allCycles;
    out.candidateCapReached = anyCap;
}

} // namespace

// =============================================================================
// Public API
// =============================================================================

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

bool isStraightSegment(Vec3d p0, Vec3d p3, Vec3d ha, Vec3d hb) {
    const f64 sx = p3.x - p0.x, sy = p3.y - p0.y, sz = p3.z - p0.z;
    const f64 l2 = sx * sx + sy * sy + sz * sz;
    if (!(l2 > 0.0 && std::isfinite(l2))) return false;
    const f64 la = (ha.x * sx + ha.y * sy + ha.z * sz) / l2;
    const f64 lb = 1.0 + (hb.x * sx + hb.y * sy + hb.z * sz) / l2;
    if (la < -1e-12 || lb > 1.0 + 1e-12 || la > lb + 1e-12) return false;
    constexpr f64 u = 128.0 * kEps;
    const f64 h = u * u * l2;
    auto collin = [&](Vec3d e) {
        const f64 cx = sy * e.z - sz * e.y;
        const f64 cy = sz * e.x - sx * e.z;
        const f64 cz = sx * e.y - sy * e.x;
        return cx * cx + cy * cy + cz * cz <= h * std::max(l2, e.x * e.x + e.y * e.y + e.z * e.z);
    };
    return collin(ha) && collin(hb);
}

void stripStraightHandles(SplineCageData& cage) {
    for (auto& seg : cage.segments) {
        if (seg.a >= cage.vertices.size() || seg.b >= cage.vertices.size()) continue;
        if (isStraightSegment(cage.vertices[seg.a].pos, cage.vertices[seg.b].pos, seg.ha, seg.hb)) {
            seg.ha = {};
            seg.hb = {};
            seg.hasSoft = true;
            seg.soft = false;
        }
    }
}

bool validateSplineCage(const SplineCageData& cage, std::string* outError) {
    auto fail = [&](const std::string& msg) {
        if (outError) *outError = msg;
        return false;
    };
    const u32 nv = static_cast<u32>(cage.vertices.size());
    const u32 ns = static_cast<u32>(cage.segments.size());
    std::vector<u8> used(nv, 0);
    for (u32 i = 0; i < nv; ++i) {
        if (!finite3(cage.vertices[i].pos)) return fail("vertex " + cage.vertices[i].id + " is not finite");
    }
    for (const auto& fh : cage.freeHandles) {
        if (fh.vertex >= nv) return fail("free handles reference missing vertex");
        if (!finite3(fh.in) || !finite3(fh.out)) return fail("vertex has invalid free handles");
    }
    for (u32 i = 0; i < ns; ++i) {
        const auto& s = cage.segments[i];
        if (s.a >= nv || s.b >= nv) return fail("segment " + s.id + " has missing endpoint");
        if (s.a == s.b) return fail("segment " + s.id + " is a self loop");
        if (!finite3(s.ha) || !finite3(s.hb)) return fail("segment " + s.id + " has invalid handles");
        used[s.a] = 1;
        used[s.b] = 1;
    }
    for (u32 i = 0; i < nv; ++i) {
        if (!used[i]) return fail("vertex " + cage.vertices[i].id + " is orphaned");
    }
    for (const auto& q : cage.sequences) {
        if (q.segments.empty()) continue;
        for (u32 sid : q.segments) {
            if (sid >= ns) return fail("sequence " + q.id + " references missing segment");
        }
        for (size_t i = 1; i < q.segments.size(); ++i) {
            if (cage.segments[q.segments[i - 1u]].b != cage.segments[q.segments[i]].a) {
                return fail("sequence " + q.id + " is discontinuous at " + std::to_string(i));
            }
        }
        const auto& firstSeg = cage.segments[q.segments.front()];
        const auto& lastSeg = cage.segments[q.segments.back()];
        if (q.first != firstSeg.a) return fail("sequence " + q.id + " has invalid first point");
        if (q.closed && lastSeg.b != firstSeg.a) return fail("sequence " + q.id + " is not geometrically closed");

        std::vector<Vec3d> approxPts;
        for (size_t ti = 0; ti < q.segments.size(); ++ti) {
            const auto pts = sampleSeg(cage, q.segments[ti]);
            for (size_t pi = (ti ? 1u : 0u); pi < pts.size(); ++pi) {
                const Vec3d p = pts[pi].position;
                if (!approxPts.empty() && same3(approxPts.back(), p, 1e-10)) approxPts.back() = p;
                else approxPts.push_back(p);
            }
        }
        if (q.closed && approxPts.size() > 1u && same3(approxPts.front(), approxPts.back(), 1e-10)) {
            approxPts.pop_back();
        }
        if (q.closed && approxPts.size() > 1u && same3(approxPts.front(), approxPts.back(), 1e-10)) {
            return fail("sequence " + q.id + " duplicates its first approximation point");
        }
    }
    return true;
}

SplineCageData mergeSplineCages(std::span<const SplineCageData> parts) {
    SplineCageData out = makeEmptyCage(parts.empty() ? 10.0 : parts[0].approxAngle);
    for (size_t i = 0; i < parts.size(); ++i) {
        appendPrefixedCage(out, parts[i], "c" + std::to_string(i) + ":");
    }
    return out;
}

bool classifySurfaceCell(const SplineCageData& cage,
                         const std::vector<std::vector<SplineCellEdgeRef>>& loops,
                         bool planar,
                         GeneratedQuadDescriptor& outQuad) {
    if (loops.size() != 1u || loops[0].size() != 4u) return false;
    std::array<std::array<Vec3d, 4>, 4> edges{};
    for (int i = 0; i < 4; ++i) {
        auto cp = segmentCp(cage, loops[0][i].edge);
        if (loops[0][i].reversed) cp = reverseCp(cp);
        edges[i] = cp;
    }
    if (planar) {
        std::array<Vec3d, 4> dirs{};
        for (int i = 0; i < 4; ++i) dirs[i] = edges[i][3] - edges[i][0];
        bool straightOk = true;
        for (int i = 0; i < 4 && straightOk; ++i) {
            const f64 thresh = std::max(1e-30, lenSq3(dirs[i])) * 1e-10;
            for (int k = 0; k < 4; ++k) {
                if (len3(cross(edges[i][k] - edges[i][0], dirs[i])) > thresh) {
                    straightOk = false;
                    break;
                }
            }
        }
        if (!straightOk) return false;
        std::array<Vec3d, 4> turns{};
        bool hasNormal = false;
        Vec3d normal{};
        for (int i = 0; i < 4; ++i) {
            turns[i] = cross(dirs[i], dirs[(i + 1) % 4]);
            if (!hasNormal && len3(turns[i]) > 1e-16) {
                normal = turns[i];
                hasNormal = true;
            }
        }
        if (!hasNormal) return false;
        bool convex = true;
        for (int i = 0; i < 4; ++i) if (dot(turns[i], normal) <= 0.0) { convex = false; break; }
        if (!convex) return false;
        bool allStraight = true;
        for (int i = 0; i < 4; ++i) {
            if (!isStraightSegment(edges[i][0], edges[i][3], edges[i][1] - edges[i][0], edges[i][2] - edges[i][3])) {
                allStraight = false;
                break;
            }
        }
        if (allStraight) {
            outQuad = {1, 0, true, {0.0, 0.0, 1.0, 1.0}, true};
            return true;
        }
    }
    bool translate = true;
    for (int i = 0; i < 2 && translate; ++i) {
        const auto& A = edges[i];
        const auto& B = edges[i + 2];
        const Vec3d D = B[3] - A[0];
        const f64 sc = std::max({len3(D), len3(A[3] - A[0]), 1e-30});
        for (int k = 0; k < 4; ++k) {
            if (len3((B[3 - k] - A[k]) - D) > sc * 1e-12) { translate = false; break; }
        }
    }
    if (translate) {
        if (!planar) {
            bool ok = false;
            for (int i = 0; i < 2 && !ok; ++i) {
                const auto& line = edges[i];
                const Vec3d axis = line[3] - line[0];
                const f64 l2 = lenSq3(axis);
                if (l2 < 1e-24) continue;
                const f64 sl = std::sqrt(l2);
                bool onLine = true;
                for (int k = 0; k < 4; ++k) {
                    const Vec3d rel = line[k] - line[0];
                    if (len3(rel - axis * (dot(rel, axis) / l2)) > sl * 1e-11) { onLine = false; break; }
                }
                if (!onLine) continue;
                const auto& curve = edges[1 - i];
                const f64 sc = std::max({len3(curve[3] - curve[0]), sl, 1.0});
                bool ortho = true;
                for (int k = 0; k < 4; ++k) {
                    if (std::abs(dot(curve[k] - curve[0], axis)) > sc * sl * 1e-11) { ortho = false; break; }
                }
                if (ortho) ok = true;
            }
            if (!ok) return false;
        }
        outQuad = {0, 0, false, {}, false};
        return true;
    }
    if (!planar) return false;
    auto checkLine = [](const std::array<Vec3d, 4>& e, std::array<f64, 4>& w) -> bool {
        const Vec3d d = e[3] - e[0];
        const f64 l2 = lenSq3(d);
        if (l2 <= 1e-24) return false;
        const f64 sl = std::sqrt(l2);
        for (int k = 0; k < 4; ++k) w[k] = dot(e[k] - e[0], d) / l2;
        if (w[1] < -1e-12 || w[2] > 1.0 + 1e-12 || w[2] < w[1]) return false;
        for (int k = 0; k < 4; ++k) {
            if (len3((e[k] - e[0]) - d * w[k]) > sl * 1e-10) return false;
        }
        return true;
    };
    for (int base = 0; base < 2; ++base) {
        std::array<f64, 4> a{}, b{};
        if (checkLine(edges[(base + 1) % 4], a) && checkLine(reverseCp(edges[(base + 3) % 4]), b)) {
            bool match = true;
            for (int k = 0; k < 4; ++k) if (std::abs(a[k] - b[k]) >= 1e-10) match = false;
            if (match) {
                outQuad = {1, static_cast<u8>(base), true, a, false};
                return true;
            }
        }
    }
    return false;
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
            ? unit3(surfacePatchTangentVector(cp0, 1.0))
            : (unit3(surfacePatchTangentVector(cp0, 0.0)) * -1.0);
        const Vec3d tOut = (profile.segments[s1].a == v)
            ? unit3(surfacePatchTangentVector(cp1, 0.0))
            : (unit3(surfacePatchTangentVector(cp1, 1.0)) * -1.0);
        const bool smooth = lenSq3(tIn) > 0.5 && lenSq3(tOut) > 0.5 &&
                            dot(tIn, tOut) > 0.0 && len3(cross(tIn, tOut)) <= 1e-4;
        hard[v] = smooth ? 0u : 1u;
    }
    return hard;
}

} // namespace

bool buildExtrusionSurfaceFromPlan(const ExtrusionPlan& plan,
                                   f64 offset,
                                   bool startCap,
                                   bool endCap,
                                   bool reused,
                                   DirectExtrusionSurface& outSurface) {
    outSurface = {};
    if (!std::isfinite(offset) || !std::isfinite(plan.normal.x) ||
        !std::isfinite(plan.normal.y) || !std::isfinite(plan.normal.z) ||
        (plan.positions.size() % 3u) != 0u) {
        return false;
    }
    const size_t count = plan.positions.size() / 3u;
    if (count == 0u) return false;
    for (u32 idx : plan.indices) {
        if (idx >= count) return false;
    }
    for (u32 idx : plan.walls) {
        if (idx >= count) return false;
    }
    const Vec3d delta = plan.normal * offset;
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
    const f64 maxAbsMm = std::max({std::abs(minMm.x), std::abs(minMm.y), std::abs(minMm.z),
                                   std::abs(maxMm.x), std::abs(maxMm.y), std::abs(maxMm.z)});
    const f64 extMm = std::max({maxMm.x - minMm.x, maxMm.y - minMm.y, maxMm.z - minMm.z});
    const bool rebase = (maxAbsMm * 1.1920928955078125e-7 > std::max(extMm, 1e-3) * 1e-4);
    const Vec3d originMm = rebase ? ((minMm + maxMm) * 0.5) : Vec3d{0.0, 0.0, 0.0};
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
    const size_t totalIdx = plan.indices.size() * (static_cast<size_t>(startCap) + static_cast<size_t>(endCap))
                          + plan.walls.size() * 3u;
    outSurface.indices.reserve(totalIdx);
    outSurface.triEdgeFlags.reserve(totalIdx / 3u);
    auto edgeKey = [](u32 u, u32 v) -> u64 {
        if (u > v) std::swap(u, v);
        return (static_cast<u64>(u) << 32u) | static_cast<u64>(v);
    };
    std::unordered_set<u64> wallEdges;
    wallEdges.reserve(plan.walls.size());
    for (size_t i = 0; i + 1u < plan.walls.size(); i += 2u) {
        wallEdges.insert(edgeKey(plan.walls[i], plan.walls[i + 1u]));
    }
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
        const bool eBC = wallEdges.contains(edgeKey(b, c));
        const bool eCA = wallEdges.contains(edgeKey(c, a));
        const bool eAB = wallEdges.contains(edgeKey(a, b));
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
    // Emit exact tangent-collinearity hard edge pairs: cap rims (cap-to-wall) + kinked vertical rails.
    std::vector<std::pair<u32, u32>> hardPairs;
    hardPairs.reserve(plan.walls.size() * 2u);
    auto pushHard = [&](u32 u, u32 v) {
        if (u != v) hardPairs.push_back(u < v ? std::pair{u, v} : std::pair{v, u});
    };
    const u32 countU32 = static_cast<u32>(count);
    for (size_t i = 0; i < plan.walls.size(); i += 2u) {
        const u32 a = plan.walls[i], b = plan.walls[i + 1u];
        if (startCap) pushHard(a, b);
        if (endCap) pushHard(a + countU32, b + countU32);
        if (a < plan.isHardCornerVertex.size() && plan.isHardCornerVertex[a] != 0u) {
            pushHard(a, a + countU32);
        }
        if (b < plan.isHardCornerVertex.size() && plan.isHardCornerVertex[b] != 0u) {
            pushHard(b, b + countU32);
        }
    }
    std::sort(hardPairs.begin(), hardPairs.end());
    hardPairs.erase(std::unique(hardPairs.begin(), hardPairs.end()), hardPairs.end());
    outSurface.patchHardEdges.reserve(hardPairs.size() * 2u);
    for (const auto& [u, v] : hardPairs) {
        outSurface.patchHardEdges.push_back(u);
        outSurface.patchHardEdges.push_back(v);
    }
    outSurface.boundsMin = bmin;
    outSurface.boundsMax = bmax;
    outSurface.cells = plan.cells - (2u - static_cast<u32>(startCap) - static_cast<u32>(endCap)) * static_cast<u32>(plan.ranges.size());
    outSurface.vertexCount = static_cast<u32>(outSurface.vertices.size() / 3u);
    outSurface.triCount = static_cast<u32>(outSurface.indices.size() / 3u);
    outSurface.profileReused = reused;
    outSurface.independentSources = 1u;
    return true;
}

bool buildPlanarExtrusion(const SplineCageData& profile,
                          const ExtrudeGenOptions& opts,
                          const ExtrusionPlan* cachedPlan,
                          DirectExtrusionResult& out,
                          std::string* outError) {
    out = {};
    if (!directExtrusionSettings(opts)) return false;

    const ExtrusionPlan* planPtr = cachedPlan;
    bool reused = (cachedPlan != nullptr);
    if (!planPtr) {
        std::vector<Vec3d> points;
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
        if (!resolveSourceCaps(profile, resolved)) return false;

        std::vector<u32> uses(profile.segments.size(), 0);
        for (const auto& f : resolved.fills) {
            for (const auto& loop : f.loops) {
                for (const auto& ref : loop) {
                    if (ref.edge < uses.size()) ++uses[ref.edge];
                }
            }
        }
        std::vector<u32> degree(profile.vertices.size(), 0);
        for (const auto& e : profile.segments) {
            if (e.a < degree.size()) ++degree[e.a];
            if (e.b < degree.size()) ++degree[e.b];
        }
        for (u32 d : degree) if (d > 2u) return false;
        std::vector<u32> unfilled;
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

        std::vector<std::vector<spline_sampling::SampledCubicPoint>> samples(profile.segments.size());
        for (u32 i = 0; i < static_cast<u32>(profile.segments.size()); ++i) {
            samples[i] = sampleSeg(profile, i);
            if (samples[i].size() < 2u) return false;
            for (size_t j = 1; j < samples[i].size(); ++j) {
                if (dist3(samples[i][j].position, samples[i][j - 1u].position) == 0.0) return false;
            }
        }

        const std::vector<u8> hardProfileVert = computeHardProfileVerts(profile);
        ExtrusionPlan plan;
        std::unordered_map<std::string, u32> keyMap;
        auto pushPt = [&](const std::string& key, Vec3d p, bool isCorner, bool isHardCorner) -> u32 {
            auto it = keyMap.find(key);
            if (it != keyMap.end()) {
                if (isCorner && it->second < plan.isCornerVertex.size()) {
                    plan.isCornerVertex[it->second] = 1u;
                }
                if (isHardCorner && it->second < plan.isHardCornerVertex.size()) {
                    plan.isHardCornerVertex[it->second] = 1u;
                }
                return it->second;
            }
            const u32 id = static_cast<u32>(plan.positions.size() / 3u);
            plan.positions.push_back(p.x);
            plan.positions.push_back(p.y);
            plan.positions.push_back(p.z);
            plan.isCornerVertex.push_back(isCorner ? 1u : 0u);
            plan.isHardCornerVertex.push_back(isHardCorner ? 1u : 0u);
            keyMap[key] = id;
            return id;
        };
        std::vector<std::vector<u32>> edgeIds(profile.segments.size());
        for (u32 id = 0; id < static_cast<u32>(profile.segments.size()); ++id) {
            const auto& e = profile.segments[id];
            const auto& list = samples[id];
            edgeIds[id].reserve(list.size());
            for (size_t i = 0; i < list.size(); ++i) {
                std::string k;
                bool isCorner = false;
                bool isHardCorner = false;
                if (i == 0u) {
                    k = "v:" + std::to_string(e.a);
                    isCorner = true;
                    isHardCorner = (e.a < hardProfileVert.size()) && (hardProfileVert[e.a] != 0u);
                } else if (i + 1u == list.size()) {
                    k = "v:" + std::to_string(e.b);
                    isCorner = true;
                    isHardCorner = (e.b < hardProfileVert.size()) && (hardProfileVert[e.b] != 0u);
                } else {
                    k = "s:" + std::to_string(id) + ":" + std::to_string(i);
                }
                edgeIds[id].push_back(pushPt(k, list[i].position, isCorner, isHardCorner));
            }
        }

        for (const auto& fill : resolved.fills) {
            std::vector<std::vector<Vec3d>> loopPos;
            std::vector<std::vector<u32>> loopIds;
            for (const auto& loop : fill.loops) {
                std::vector<Vec3d> lp;
                std::vector<u32> li;
                for (const auto& ref : loop) {
                    const auto& list = samples[ref.edge];
                    const auto& ids = edgeIds[ref.edge];
                    if (ref.reversed) {
                        for (size_t j = list.size() - 1u; j > 0; --j) {
                            lp.push_back(list[j].position);
                            li.push_back(ids[j]);
                        }
                    } else {
                        for (size_t j = 0; j + 1u < list.size(); ++j) {
                            lp.push_back(list[j].position);
                            li.push_back(ids[j]);
                        }
                    }
                }
                if (lp.size() < 3u) return false;
                loopPos.push_back(std::move(lp));
                loopIds.push_back(std::move(li));
            }
            std::vector<u32> cellTris;
            std::string triErr;
            if (!fast_patch::triangulatePlanarLoops3D(loopPos, loopIds, cellTris, &triErr)) {
                if (outError) *outError = triErr;
                return false;
            }
            auto getPos = [&](u32 idx) -> Vec3d {
                return {plan.positions[idx * 3u], plan.positions[idx * 3u + 1u], plan.positions[idx * 3u + 2u]};
            };
            i32 sign = 0;
            for (size_t i = 0; i + 2u < cellTris.size() && sign == 0; i += 3u) {
                const Vec3d a = getPos(cellTris[i]);
                const Vec3d b = getPos(cellTris[i + 1u]);
                const Vec3d c = getPos(cellTris[i + 2u]);
                const f64 d = dot(cross(b - a, c - a), plane.normal);
                if (std::abs(d) > 1e-18) sign = d > 0.0 ? 1 : -1;
            }
            if (sign == 0) return false;
            const u32 start = static_cast<u32>(plan.indices.size() / 3u);
            for (size_t i = 0; i + 2u < cellTris.size(); i += 3u) {
                plan.indices.push_back(cellTris[i]);
                plan.indices.push_back(sign > 0 ? cellTris[i + 1u] : cellTris[i + 2u]);
                plan.indices.push_back(sign > 0 ? cellTris[i + 2u] : cellTris[i + 1u]);
            }
            plan.ranges.push_back({start, static_cast<u32>(plan.indices.size() / 3u) - start});
            for (const auto& loop : fill.loops) {
                for (const auto& ref : loop) {
                    auto ids = edgeIds[ref.edge];
                    if (ref.reversed != (sign < 0)) std::reverse(ids.begin(), ids.end());
                    for (size_t i = 1; i < ids.size(); ++i) {
                        plan.walls.push_back(ids[i - 1u]);
                        plan.walls.push_back(ids[i]);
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
        plan.cells = static_cast<u32>(profile.segments.size() + 2u * resolved.fills.size());
        plan.byteSize = plan.positions.size() * sizeof(f64) + plan.isCornerVertex.size() + (plan.indices.size() + plan.walls.size()) * sizeof(u32);
        out.plan = std::move(plan);
        out.hasNewPlan = true;
        planPtr = &out.plan;
    }

    out.delta = planPtr->normal * opts.offset;
    buildExtrusionCageDirect(profile, out.delta, opts, planPtr->ends, out.cage);
    buildExtrusionSurfaceFromPlan(*planPtr, opts.offset, opts.startCap, opts.endCap, reused, out.surface);
    out.profileToken = planPtr->token;
    out.ok = true;
    return true;
}

bool buildOrderedExtrusion(const SplineCageData& profile,
                           const ExtrudeGenOptions& opts,
                           DirectExtrusionResult& out,
                           std::string* outError) {
    out = {};
    if (!directExtrusionSettings(opts)) return false;
    std::vector<u8> usedVerts(profile.vertices.size(), 0);
    std::vector<u8> usedEdges(profile.segments.size(), 0);
    std::vector<Vec3d> points;
    size_t edgeCount = 0;
    for (const auto& q : profile.sequences) {
        if (!q.closed || q.segments.size() < 2u || q.first == kInvalidU32) return false;
        u32 v = q.first;
        for (u32 sid : q.segments) {
            if (sid >= profile.segments.size() || v >= profile.vertices.size()) return false;
            const auto& e = profile.segments[sid];
            if (e.boundary || e.a != v || usedVerts[v] || usedEdges[sid]) return false;
            const auto cp = segmentCp(profile, sid);
            if (dist3(cp[0], cp[3]) <= 1e-9) return false;
            points.insert(points.end(), cp.begin(), cp.end());
            usedEdges[sid] = 1;
            usedVerts[v] = 1;
            ++edgeCount;
            v = e.b;
        }
        if (v != q.first) return false;
    }
    if (edgeCount == 0u || edgeCount != profile.segments.size()) return false;
    const FittedPlane plane = fitPlaneNe(points);
    if (!plane.planar || dot(profileNormal(profile), plane.normal) < 1.0 - 1e-12) return false;
    f64 scale = 1.0;
    for (const auto& p : points) scale = std::max({scale, std::abs(p.x), std::abs(p.y), std::abs(p.z)});
    if (plane.maxError > 128.0 * kEps * scale) return false;

    const std::vector<u8> hardProfileVert = computeHardProfileVerts(profile);
    std::vector<cage_resolver::PlanarNestRegion> regions;
    std::vector<std::vector<u32>> regionKeys;
    std::vector<std::vector<Vec3d>> regionPos3;
    ExtrusionPlan plan;
    f64 minX = std::numeric_limits<f64>::infinity(), minY = minX, maxX = -minX, maxY = -minX;
    for (const auto& q : profile.sequences) {
        std::vector<Vec3d> pos3;
        std::vector<u32> keys;
        std::vector<Vec2d> poly;
        for (u32 sid : q.segments) {
            const auto& seg = profile.segments[sid];
            const auto list = sampleSeg(profile, sid);
            if (list.size() < 2u) return false;
            for (size_t i = 0; i + 1u < list.size(); ++i) {
                const Vec3d p = list[i].position;
                if (dist3(p, list[i + 1u].position) == 0.0) return false;
                out.parameters.push_back(list[i + 1u].t);
                const u32 vid = static_cast<u32>(plan.positions.size() / 3u);
                keys.push_back(vid);
                plan.positions.push_back(p.x);
                plan.positions.push_back(p.y);
                plan.positions.push_back(p.z);
                plan.isCornerVertex.push_back(i == 0u ? 1u : 0u);
                const bool isHardCorner = (i == 0u) && (seg.a < hardProfileVert.size()) && (hardProfileVert[seg.a] != 0u);
                plan.isHardCornerVertex.push_back(isHardCorner ? 1u : 0u);
                pos3.push_back(p);
                const Vec3d rel = p - plane.origin;
                const f64 x = dot(rel, plane.u);
                const f64 y = dot(rel, plane.v);
                poly.push_back({x, y});
                minX = std::min(minX, x); minY = std::min(minY, y);
                maxX = std::max(maxX, x); maxY = std::max(maxY, y);
            }
        }
        if (poly.size() < 3u) return false;
        f64 area2 = 0.0;
        for (size_t i = 1; i + 1u < poly.size(); ++i) {
            const Vec2d a = poly[0], b = poly[i], c = poly[i + 1u];
            area2 += (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
        }
        if (area2 < 0.0) {
            std::reverse(keys.begin(), keys.end());
            std::reverse(pos3.begin(), pos3.end());
            std::reverse(poly.begin(), poly.end());
        }
        cage_resolver::PlanarNestRegion reg;
        reg.component = static_cast<u32>(regions.size());
        reg.poly = std::move(poly);
        reg.area = std::abs(area2) * 0.5;
        regions.push_back(std::move(reg));
        regionKeys.push_back(std::move(keys));
        regionPos3.push_back(std::move(pos3));
    }
    const f64 eps = std::max(maxX - minX, maxY - minY) * 1e-7;
    for (const auto& r : regions) if (r.area <= eps * eps) return false;

    std::vector<std::vector<u32>> children;
    cage_resolver::nestPlanarRegions(regions, children, eps);

    for (size_t r = 0; r < regions.size(); ++r) {
        int depth = 0;
        for (i32 p = regions[r].parent; p >= 0; p = regions[p].parent) ++depth;
        const auto& ids = regionKeys[r];
        for (size_t i = 0; i < ids.size(); ++i) {
            const u32 a = ids[i];
            const u32 b = ids[(i + 1u) % ids.size()];
            if (depth % 2) { plan.walls.push_back(b); plan.walls.push_back(a); }
            else { plan.walls.push_back(a); plan.walls.push_back(b); }
        }
        if (depth % 2) continue;
        std::vector<std::vector<Vec3d>> loopPos{regionPos3[r]};
        std::vector<std::vector<u32>> loopIds{regionKeys[r]};
        for (u32 cIdx : children[r]) {
            loopPos.push_back(regionPos3[cIdx]);
            loopIds.push_back(regionKeys[cIdx]);
        }
        const u32 start = static_cast<u32>(plan.indices.size() / 3u);
        std::vector<u32> regTris;
        std::string triErr;
        if (!fast_patch::triangulatePlanarLoops3D(loopPos, loopIds, regTris, &triErr)) {
            if (outError) *outError = triErr;
            return false;
        }
        plan.indices.insert(plan.indices.end(), regTris.begin(), regTris.end());
        plan.ranges.push_back({start, static_cast<u32>(plan.indices.size() / 3u) - start});
    }
    plan.normal = plane.normal;
    plan.cells = static_cast<u32>(edgeCount + 2u * plan.ranges.size());
    plan.byteSize = plan.positions.size() * sizeof(f64) + plan.isCornerVertex.size() + (plan.indices.size() + plan.walls.size()) * sizeof(u32);
    out.delta = plan.normal * opts.offset;
    buildExtrusionSurfaceFromPlan(plan, opts.offset, opts.startCap, opts.endCap, false, out.surface);
    out.plan = std::move(plan);
    out.hasNewPlan = true;
    out.ok = true;
    return true;
}

static bool generateSingleCage(const GeneratorParams& params,
                               std::span<const SplineCageData> inputs,
                               SplineCageData& outCage,
                               GeneratedCellPlan& outPlan,
                               std::string* outError) {
    outPlan = {};
    if (inputs.empty()) {
        if (outError) *outError = "Choose a spline profile";
        return false;
    }
    if (params.kind == GeneratorKind::SplinePatch) {
        outCage = mergeSplineCages(inputs);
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
    return buildOpenExtrudeCage(r, offsetVec, topo, params.extrude, outCage, outPlan, outError);
}

bool generateSplineCage(const GeneratorParams& params,
                        std::span<const SplineCageData> inputs,
                        GeneratorOutput& out,
                        std::string* outError,
                        const std::vector<const ExtrusionPlan*>* cachedPlans) {
    out = {};
    if (inputs.empty()) {
        if (outError) *outError = "Choose a spline profile";
        return false;
    }
    auto fin3 = [](const Vec3d& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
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
            if (!fin3(v.pos)) {
                if (outError) *outError = "Generator input contains non-finite vertices";
                return false;
            }
        }
        for (const auto& s : c.segments) {
            if (s.a >= c.vertices.size() || s.b >= c.vertices.size()) {
                if (outError) *outError = "Generator input segment references out-of-range vertex";
                return false;
            }
            if (!fin3(s.ha) || !fin3(s.hb)) {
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
            const ExtrusionPlan* cached = (cachedPlans && i < cachedPlans->size()) ? (*cachedPlans)[i] : nullptr;
            DirectExtrusionResult dr;
            std::string dummyErr;
            if (!buildPlanarExtrusion(inputs[i], params.extrude, cached, dr, &dummyErr)) {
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
                out.profileToken = parts[0].profileToken;
                out.hasNewPlan = parts[0].hasNewPlan;
                if (parts[0].hasNewPlan) out.newPlan = std::move(parts[0].plan);
                return true;
            }
            Vec3f bmin{std::numeric_limits<f32>::infinity(), std::numeric_limits<f32>::infinity(), std::numeric_limits<f32>::infinity()};
            Vec3f bmax{-bmin.x, -bmin.y, -bmin.z};
            Vec3d wMin{std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
            Vec3d wMax{-wMin.x, -wMin.y, -wMin.z};
            bool anyHasLo = false;
            size_t totalV = 0, totalI = 0;
            u32 cells = 0;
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
                cells += p.surface.cells;
                if (!p.surface.profileReused) allReused = false;
            }
            const f64 mMaxAbs = std::max({std::abs(wMin.x), std::abs(wMin.y), std::abs(wMin.z),
                                          std::abs(wMax.x), std::abs(wMax.y), std::abs(wMax.z)});
            const f64 mExt = std::max({wMax.x - wMin.x, wMax.y - wMin.y, wMax.z - wMin.z});
            const bool mergedHasLo = (mMaxAbs * 1.1920928955078125e-7 > std::max(mExt, 1e-3) * 1e-4);
            const Vec3d mergedLo = mergedHasLo ? ((wMin + wMax) * 0.5) : Vec3d{0.0, 0.0, 0.0};
            out.directSurface.hasLocalOrigin = mergedHasLo;
            out.directSurface.localOriginMm = mergedLo;
            out.directSurface.vertices.reserve(totalV);
            out.directSurface.indices.reserve(totalI);
            out.directSurface.triEdgeFlags.reserve(totalI / 3u);
            std::vector<std::pair<u32, u32>> mergedHard;
            for (const auto& p : parts) {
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
                for (size_t hi = 0; hi + 1u < p.surface.patchHardEdges.size(); hi += 2u) {
                    const u32 a = p.surface.patchHardEdges[hi] + baseV;
                    const u32 b = p.surface.patchHardEdges[hi + 1u] + baseV;
                    mergedHard.push_back(a < b ? std::pair{a, b} : std::pair{b, a});
                }
                out.sources.push_back(p.cage);
            }
            std::sort(mergedHard.begin(), mergedHard.end());
            mergedHard.erase(std::unique(mergedHard.begin(), mergedHard.end()), mergedHard.end());
            out.directSurface.patchHardEdges.reserve(mergedHard.size() * 2u);
            for (const auto& [a, b] : mergedHard) {
                out.directSurface.patchHardEdges.push_back(a);
                out.directSurface.patchHardEdges.push_back(b);
            }
            out.hasSources = true;
            out.directSurface.boundsMin = bmin;
            out.directSurface.boundsMax = bmax;
            out.directSurface.cells = cells;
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
        std::vector<GeneratedCellPlan> plans;
        plans.reserve(inputs.size());
        out.sources.reserve(inputs.size());
        for (size_t i = 0; i < inputs.size(); ++i) {
            SplineCageData sc;
            GeneratedCellPlan sp;
            if (!generateSingleCage(params, {&inputs[i], 1}, sc, sp, outError)) return false;
            out.sources.push_back(std::move(sc));
            plans.push_back(std::move(sp));
        }
        out.hasSources = true;
        out.cage = mergeSplineCages(out.sources);
        const char* fam = params.kind == GeneratorKind::Lathe ? "lathe" : "extrude";
        mergeResolvedPlans(plans, out.sources, fam, out.resolved);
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
    const auto fillet = [&](f64 value) { return (value < 0.0 ? ep.bevelSize : value) * 1000.0; };
    params.extrude.offset = ep.depth * 1000.0;
    params.extrude.startFillet = fillet(ep.startBevelSize);
    params.extrude.endFillet = fillet(ep.endBevelSize);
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
        for (const auto& f : genOut.resolved.fills) {
            SplineCell cell;
            cell.loops = f.loops;
            cell.gridKind = f.gridKind;
            cell.hasPlanar = true;
            cell.planar = f.planar;
            sourceCells.push_back(std::move(cell));
        }
    } else {
        cage_resolver::ResolveResult rr;
        bool ok = genOut.hasDirect && cage_resolver::resolveTranslatedRingCells(genOut.cage, rr);
        if (!ok) {
            cage_resolver::ResolveOptions ropts;
            ok = cage_resolver::resolveCage(genOut.cage, ropts, rr, nullptr);
        }
        if (ok && !rr.fills.empty()) {
            sourceCells.reserve(rr.fills.size());
            for (const auto& f : rr.fills) {
                SplineCell cell;
                cell.loops = f.loops;
                cell.hasPlanar = true;
                cell.planar = f.planar;
                sourceCells.push_back(std::move(cell));
            }
        }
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
