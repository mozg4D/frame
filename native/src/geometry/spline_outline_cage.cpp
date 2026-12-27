#if defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

#include "geometry/spline_outline_cage.hpp"
#include "geometry/spline_bevel.hpp"
#include "geometry/spline_authoring.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace frame::spline_outline_cage {

namespace {

inline f64 hypot3(f64 a, f64 b, f64 c) {
    const f64 ma = std::abs(a), mb = std::abs(b), mc = std::abs(c);
    f64 hi = ma >= mb ? ma : mb;
    if (mc > hi) hi = mc;
    if (hi == 0.0) return 0.0;
    if (!std::isfinite(hi)) return std::hypot(a, std::hypot(b, c));
    const f64 r0 = a / hi, r1 = b / hi, r2 = c / hi;
    f64 sum = 0.0, comp = 0.0;
    const f64 vals[3] = {r0 * r0, r1 * r1, r2 * r2};
    for (int i = 0; i < 3; ++i) {
        const f64 s = vals[i];
        const f64 t = sum + s;
        comp += std::abs(sum) >= std::abs(s) ? (sum - t) + s : (s - t) + sum;
        sum = t;
    }
    return hi * std::sqrt(sum + comp);
}
inline f64 len3(Vec3d a) { return hypot3(a.x, a.y, a.z); }
inline f64 dist3(Vec3d a, Vec3d b) { return len3(b - a); }
inline f64 dist2(Vec2d a, Vec2d b) { return std::hypot(b.x - a.x, b.y - a.y); }
inline Vec3d norm3(Vec3d v) {
    const f64 l = len3(v);
    return l > 0.0 ? (v * (1.0 / l)) : Vec3d{0.0, 0.0, 0.0};
}
inline Vec3d cubicPoint(const std::array<Vec3d, 4>& cp, f64 t) {
    const f64 s = 1.0 - t;
    const f64 s2 = s * s;
    const f64 t2 = t * t;
    return cp[0] * (s * s2) + cp[1] * (3.0 * s2 * t) + cp[2] * (3.0 * s * t2) + cp[3] * (t2 * t);
}

struct GraphResult {
    bool                     ok = false;
    std::string              reason;
    std::vector<SplineChain> chains;
};

struct CageLookup {
    std::unordered_map<std::string, u32> segById;
    std::unordered_map<std::string, u32> vertById;
    explicit CageLookup(const SplineCageData& d) {
        segById.reserve(d.segments.size() * 2u + 1u);
        for (u32 i = 0; i < d.segments.size(); ++i) segById.emplace(d.segments[i].id, i);
        vertById.reserve(d.vertices.size() * 2u + 1u);
        for (u32 i = 0; i < d.vertices.size(); ++i) vertById.emplace(d.vertices[i].id, i);
    }
    bool segPoints(const SplineCageData& d, const std::string& sid, std::array<Vec3d, 4>& out) const {
        auto it = segById.find(sid);
        if (it == segById.end()) return false;
        const auto& s = d.segments[it->second];
        if (s.a >= d.vertices.size() || s.b >= d.vertices.size()) return false;
        const Vec3d p0 = d.vertices[s.a].pos;
        const Vec3d p3 = d.vertices[s.b].pos;
        out = {p0, p0 + s.ha, p3 + s.hb, p3};
        return true;
    }
    bool orientedSegPoints(const SplineCageData& d, const ChainEdge& e, std::array<Vec3d, 4>& out) const {
        if (!segPoints(d, e.id, out)) return false;
        if (e.reversed) out = {out[3], out[2], out[1], out[0]};
        return true;
    }
};

GraphResult selectedSplineChains(const SplineCageData& data,
                                 const CageLookup& lk,
                                 const std::vector<std::string>& segmentIds) {
    if (!isValidSplineCageGeometry(data)) return {false, "invalid-geometry", {}};
    std::set<std::string> uniq;
    for (const auto& sid : segmentIds) {
        if (lk.segById.contains(sid)) uniq.insert(sid);
    }
    if (uniq.empty()) return {false, "no-segments", {}};
    std::vector<std::string> ids(uniq.begin(), uniq.end());
    std::unordered_set<std::string> chosen(ids.begin(), ids.end());

    std::unordered_map<std::string, std::vector<std::string>> adj;
    for (const auto& sid : ids) {
        const auto& s = data.segments[lk.segById.at(sid)];
        adj[data.vertices[s.a].id].push_back(sid);
        adj[data.vertices[s.b].id].push_back(sid);
    }
    for (auto& [_, list] : adj) std::sort(list.begin(), list.end());

    std::unordered_set<std::string> visited;
    std::vector<SplineChain> chains;

    auto walk = [&](const std::string& start) -> SplineChain {
        SplineChain ch{};
        ch.vertices.push_back(start);
        std::string cur = start;
        for (;;) {
            std::string nextSid;
            auto it = adj.find(cur);
            if (it != adj.end()) {
                for (const auto& x : it->second) {
                    if (chosen.contains(x) && !visited.contains(x)) { nextSid = x; break; }
                }
            }
            if (nextSid.empty()) break;
            visited.insert(nextSid);
            const auto& s = data.segments[lk.segById.at(nextSid)];
            const std::string& va = data.vertices[s.a].id;
            const std::string& vb = data.vertices[s.b].id;
            const bool rev = (va != cur);
            const std::string& next = rev ? va : vb;
            ch.edges.push_back({nextSid, rev});
            ch.vertices.push_back(next);
            cur = next;
            if (cur == start || adj[cur].size() != 2u) break;
        }
        ch.closed = ch.edges.size() > 1u && cur == start;
        if (ch.closed) ch.vertices.pop_back();
        return ch;
    };

    std::vector<std::string> endpoints;
    for (const auto& [vid, list] : adj) {
        if (list.size() != 2u) endpoints.push_back(vid);
    }
    std::sort(endpoints.begin(), endpoints.end());
    for (const auto& start : endpoints) {
        for (;;) {
            bool hasUnvisited = false;
            for (const auto& sid : adj[start]) {
                if (!visited.contains(sid)) { hasUnvisited = true; break; }
            }
            if (!hasUnvisited) break;
            chains.push_back(walk(start));
        }
    }
    while (visited.size() < ids.size()) {
        std::string seedSid;
        for (const auto& x : ids) {
            if (!visited.contains(x)) { seedSid = x; break; }
        }
        const auto& s = data.segments[lk.segById.at(seedSid)];
        const std::string& va = data.vertices[s.a].id;
        const std::string& vb = data.vertices[s.b].id;
        const std::string& start = (va < vb) ? va : vb;
        chains.push_back(walk(start));
    }

    size_t totalEdges = 0;
    for (const auto& c : chains) {
        if (c.edges.empty()) return {false, "disconnected-selection", {}};
        totalEdges += c.edges.size();
    }
    if (totalEdges != ids.size()) return {false, "disconnected-selection", {}};
    return {true, {}, std::move(chains)};
}

struct SpanRes { size_t ai = 0; size_t bi = 0; f64 best = 0.0; };

SpanRes splineSpan(const std::vector<Vec3d>& points) {
    size_t ai = 0, bi = 0;
    f64 best = 0.0;
    for (int pass = 0; pass < 2; ++pass) {
        ai = bi;
        best = 0.0;
        for (size_t i = 0; i < points.size(); ++i) {
            const f64 d = dist3(points[ai], points[i]);
            if (d > best) { best = d; bi = i; }
        }
    }
    return {ai, bi, best};
}

Vec3d leastAlignedAxis(Vec3d v) {
    std::array<Vec3d, 3> axes = {{{1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, {0.0, 0.0, 1.0}}};
    std::stable_sort(axes.begin(), axes.end(), [&](const Vec3d& a, const Vec3d& b) {
        return std::abs(dot(v, a)) < std::abs(dot(v, b));
    });
    return axes[0];
}

std::optional<OutlinePlane> stableLinePlane(const std::vector<Vec3d>& points,
                                            const std::optional<Vec3d>& preferredNormal = std::nullopt) {
    if (points.empty()) return std::nullopt;
    const auto sp = splineSpan(points);
    if (sp.best < 1e-9) return std::nullopt;
    const Vec3d u = norm3(points[sp.bi] - points[sp.ai]);
    Vec3d normal{};
    bool hasPref = preferredNormal.has_value() && length(*preferredNormal) > 0.0;
    if (hasPref) normal = norm3(*preferredNormal);
    if (!hasPref || length(cross(u, normal)) < 1e-7) {
        normal = norm3(cross(u, leastAlignedAxis(u)));
    } else {
        normal = norm3(normal - u * dot(normal, u));
    }
    int dom = 0;
    if (std::abs(normal.y) > std::abs(normal.x)) dom = 1;
    if (std::abs(normal.z) > (dom == 0 ? std::abs(normal.x) : std::abs(normal.y))) dom = 2;
    const f64 domVal = (dom == 0) ? normal.x : (dom == 1 ? normal.y : normal.z);
    if (!preferredNormal.has_value() && domVal < 0.0) normal = normal * -1.0;

    Vec3d sum{};
    for (const auto& p : points) sum = sum + p;
    const f64 invN = static_cast<f64>(points.size());
    const Vec3d origin = {sum.x / invN, sum.y / invN, sum.z / invN};
    const Vec3d v = norm3(cross(normal, u));
    OutlinePlane pl{};
    pl.origin = origin;
    pl.normal = normal;
    pl.u = u;
    pl.v = v;
    pl.maxError = 0.0;
    pl.tolerance = std::max(1e-7, sp.best * 1e-6);
    pl.planar = true;
    pl.collinear = true;
    return pl;
}

std::optional<OutlinePlane> deterministicPlane(const std::vector<Vec3d>& points) {
    if (points.size() < 3u) return std::nullopt;
    const auto sp = splineSpan(points);
    if (sp.best < 1e-9) return std::nullopt;
    const Vec3d axis = points[sp.bi] - points[sp.ai];
    f64 crossBest = -1.0;
    Vec3d normal{};
    for (size_t i = 0; i < points.size(); ++i) {
        const Vec3d d = points[i] - points[sp.ai];
        const Vec3d c = {
            axis.y * d.z - axis.z * d.y,
            axis.z * d.x - axis.x * d.z,
            axis.x * d.y - axis.y * d.x
        };
        const f64 n = len3(c);
        if (n > crossBest) { crossBest = n; normal = c; }
    }
    if (crossBest < 1e-9) return std::nullopt;
    normal = norm3(normal);
    int dom = 0;
    if (std::abs(normal.y) > std::abs(normal.x)) dom = 1;
    if (std::abs(normal.z) > (dom == 0 ? std::abs(normal.x) : std::abs(normal.y))) dom = 2;
    const f64 domVal = (dom == 0) ? normal.x : (dom == 1 ? normal.y : normal.z);
    if (domVal < 0.0) normal = normal * -1.0;

    Vec3d sum{};
    for (const auto& p : points) sum = sum + p;
    const f64 invN = static_cast<f64>(points.size());
    const Vec3d origin = {sum.x / invN, sum.y / invN, sum.z / invN};
    const Vec3d u = norm3(axis);
    const Vec3d v = norm3({
        normal.y * u.z - normal.z * u.y,
        normal.z * u.x - normal.x * u.z,
        normal.x * u.y - normal.y * u.x
    });
    const f64 scale = std::max(sp.best, 1.0);
    f64 maxError = 0.0;
    for (const auto& p : points) maxError = std::max(maxError, std::abs(dot(p - origin, normal)));
    const f64 tolerance = std::max(1e-7, scale * 1e-6);

    OutlinePlane pl{};
    pl.origin = origin;
    pl.normal = normal;
    pl.u = u;
    pl.v = v;
    pl.maxError = maxError;
    pl.tolerance = tolerance;
    pl.planar = maxError <= tolerance;
    pl.collinear = false;
    return pl;
}

// =============================================================================
// String-keyed mutable spline graph for exact ID & key-order parity
// =============================================================================

struct OutSeg {
    std::string id;
    std::string a;
    std::string b;
    Vec3d ha{};
    Vec3d hb{};
    std::string sequence;
    bool hasSoft = false;
    bool soft = false;
    bool hasBoundary = false;
    bool boundary = false;
    std::optional<f64> approxAngle;
};

struct OutSeq {
    std::string id;
    bool closed = false;
    std::string first;
    std::vector<std::string> segments;
};

struct OutCage {
    u16 version = 2;
    u32 nextId = 1;
    f64 approxAngle = 10.0;
    std::vector<std::string> vertOrder;
    std::unordered_map<std::string, Vec3d> vertices;
    std::vector<std::string> segOrder;
    std::unordered_map<std::string, OutSeg> segments;
    std::vector<OutSeq> sequences;
    std::unordered_map<std::string, std::pair<Vec3d, Vec3d>> freeHandles;

    std::string nextIdStr(char prefix) { return spline_authoring::nextBase36Id(nextId, prefix); }

    std::string addVertex(Vec3d p) {
        const std::string id = nextIdStr('v');
        vertOrder.push_back(id);
        vertices[id] = p;
        return id;
    }

    std::string addSequence(bool closed = false) {
        OutSeq q{};
        q.id = nextIdStr('q');
        q.closed = closed;
        sequences.push_back(std::move(q));
        return sequences.back().id;
    }

    std::string addSegment(const std::string& seqId, const std::string& a, const std::string& b, Vec3d ha, Vec3d hb) {
        OutSeq* seq = (!sequences.empty() && sequences.back().id == seqId) ? &sequences.back() : nullptr;
        if (!seq) {
            for (auto& q : sequences) if (q.id == seqId) { seq = &q; break; }
        }
        if (!seq) return {};
        const std::string sid = nextIdStr('s');
        OutSeg s{};
        s.id = sid; s.a = a; s.b = b; s.ha = ha; s.hb = hb; s.sequence = seqId;
        segOrder.push_back(sid);
        segments.emplace(sid, std::move(s));
        seq->segments.push_back(sid);
        if (seq->first.empty()) seq->first = a;
        return sid;
    }

    bool setSegmentsAsSequence(const std::vector<std::string>& idsIn, std::string* outReason = nullptr) {
        std::vector<std::string> n;
        std::unordered_set<std::string> seen;
        for (const auto& id : idsIn) if (segments.contains(id) && seen.insert(id).second) n.push_back(id);
        if (n.empty()) { if (outReason) *outReason = "no-segments"; return false; }
        const std::unordered_set<std::string> r(n.begin(), n.end());
        std::vector<std::string> adjKeys;
        std::unordered_map<std::string, std::vector<std::string>> adj;
        auto addAdj = [&](const std::string& v, const std::string& sid) {
            if (!adj.contains(v)) adjKeys.push_back(v);
            adj[v].push_back(sid);
        };
        for (const auto& sid : n) {
            const auto& s = segments.at(sid);
            addAdj(s.a, sid); addAdj(s.b, sid);
        }
        std::vector<std::string> deg1;
        for (const auto& v : adjKeys) {
            if (adj[v].size() > 2u) { if (outReason) *outReason = "branched-selection"; return false; }
            if (adj[v].size() == 1u) deg1.push_back(v);
        }
        if (deg1.size() != 0u && deg1.size() != 2u) { if (outReason) *outReason = "disconnected-selection"; return false; }
        const auto& firstSeg = segments.at(n[0]);
        const std::string targetSeqId = firstSeg.sequence;
        std::string startV;
        if (std::find(deg1.begin(), deg1.end(), firstSeg.a) != deg1.end()) startV = firstSeg.a;
        else if (std::find(deg1.begin(), deg1.end(), firstSeg.b) != deg1.end()) startV = firstSeg.b;
        else if (!deg1.empty()) startV = deg1[0];
        else startV = firstSeg.a;

        std::vector<std::string> ordered;
        std::vector<bool> flipped;
        std::unordered_set<std::string> usedSeg;
        std::string cur = startV;
        while (ordered.size() < n.size()) {
            std::string nxt;
            for (const auto& cand : adj[cur]) if (!usedSeg.contains(cand)) { nxt = cand; break; }
            if (nxt.empty()) break;
            const auto& s = segments.at(nxt);
            const bool rev = (s.a != cur);
            ordered.push_back(nxt); flipped.push_back(rev);
            usedSeg.insert(nxt);
            cur = rev ? s.a : s.b;
        }
        if (ordered.size() != n.size()) { if (outReason) *outReason = "disconnected-selection"; return false; }
        const bool isClosed = deg1.empty() && cur == startV;
        bool hasSeq = false;
        for (const auto& q : sequences) if (q.id == targetSeqId) { hasSeq = true; break; }
        if (!hasSeq) { if (outReason) *outReason = "missing-sequence"; return false; }

        for (size_t i = 0; i < ordered.size(); ++i) {
            if (flipped[i]) {
                auto& s = segments.at(ordered[i]);
                std::swap(s.a, s.b); std::swap(s.ha, s.hb);
            }
        }
        auto splitRem = [&](const OutSeq& q) -> std::vector<std::vector<std::string>> {
            std::vector<std::vector<std::string>> pieces;
            std::vector<std::string> run;
            for (const auto& sid : q.segments) {
                if (r.contains(sid)) { if (!run.empty()) { pieces.push_back(std::move(run)); run.clear(); } }
                else run.push_back(sid);
            }
            if (!run.empty()) pieces.push_back(std::move(run));
            if (q.closed && pieces.size() > 1u && !r.contains(q.segments.front()) && !r.contains(q.segments.back())) {
                auto tail = std::move(pieces.back()); pieces.pop_back();
                tail.insert(tail.end(), pieces[0].begin(), pieces[0].end());
                pieces[0] = std::move(tail);
            }
            return pieces;
        };
        std::vector<OutSeq> nextSeqs;
        for (auto q : sequences) {
            bool touches = false;
            for (const auto& sid : q.segments) if (r.contains(sid)) { touches = true; break; }
            if (!touches) { nextSeqs.push_back(std::move(q)); continue; }
            auto pieces = splitRem(q);
            if (q.id == targetSeqId) {
                q.segments = ordered; q.closed = isClosed; q.first = segments.at(ordered[0]).a;
                for (const auto& sid : ordered) segments.at(sid).sequence = q.id;
                nextSeqs.push_back(std::move(q));
                for (auto& piece : pieces) {
                    OutSeq nq{}; nq.id = nextIdStr('q'); nq.segments = std::move(piece); nq.closed = false;
                    nq.first = segments.at(nq.segments[0]).a;
                    for (const auto& sid : nq.segments) segments.at(sid).sequence = nq.id;
                    nextSeqs.push_back(std::move(nq));
                }
            } else if (!pieces.empty()) {
                q.segments = std::move(pieces[0]); q.closed = false; q.first = segments.at(q.segments[0]).a;
                for (const auto& sid : q.segments) segments.at(sid).sequence = q.id;
                nextSeqs.push_back(std::move(q));
                for (size_t pi = 1; pi < pieces.size(); ++pi) {
                    OutSeq nq{}; nq.id = nextIdStr('q'); nq.segments = std::move(pieces[pi]); nq.closed = false;
                    nq.first = segments.at(nq.segments[0]).a;
                    for (const auto& sid : nq.segments) segments.at(sid).sequence = nq.id;
                    nextSeqs.push_back(std::move(nq));
                }
            }
        }
        sequences = std::move(nextSeqs);
        return true;
    }

    bool validate(std::string* outError) const {
        for (const auto& sid : segOrder) {
            auto it = segments.find(sid);
            if (it == segments.end()) continue;
            const auto& s = it->second;
            if (!vertices.contains(s.a) || !vertices.contains(s.b) || s.a == s.b) {
                if (outError) *outError = "invalid spline segment endpoints";
                return false;
            }
        }
        for (const auto& q : sequences) {
            for (size_t i = 0; i < q.segments.size(); ++i) {
                auto it = segments.find(q.segments[i]);
                if (it == segments.end()) {
                    if (outError) *outError = "missing sequence segment";
                    return false;
                }
                if (i > 0u) {
                    const auto& prev = segments.at(q.segments[i - 1u]);
                    if (prev.b != it->second.a) {
                        if (outError) *outError = "disjoint sequence";
                        return false;
                    }
                }
            }
            if (q.closed && !q.segments.empty()) {
                const auto& first = segments.at(q.segments.front());
                const auto& last = segments.at(q.segments.back());
                if (last.b != first.a) {
                    if (outError) *outError = "closed sequence not closed";
                    return false;
                }
            }
        }
        return true;
    }
};

OutCage toOutCage(const SplineCageData& src) {
    OutCage d{};
    d.version = src.version;
    d.nextId = syncSplineNextId(src);
    d.approxAngle = src.approxAngle > 0.0 ? src.approxAngle : 10.0;
    d.vertOrder.reserve(src.vertices.size());
    for (const auto& v : src.vertices) {
        d.vertOrder.push_back(v.id);
        d.vertices[v.id] = v.pos;
    }
    d.segOrder.reserve(src.segments.size());
    for (const auto& s : src.segments) {
        OutSeg ds{};
        ds.id = s.id;
        ds.a = src.vertices[s.a].id;
        ds.b = src.vertices[s.b].id;
        ds.ha = s.ha;
        ds.hb = s.hb;
        ds.sequence = s.sequence;
        ds.hasSoft = s.hasSoft;
        ds.soft = s.soft;
        ds.hasBoundary = s.hasBoundary;
        ds.boundary = s.boundary;
        ds.approxAngle = s.approxAngle;
        d.segOrder.push_back(s.id);
        d.segments.emplace(s.id, std::move(ds));
    }
    d.sequences.reserve(src.sequences.size());
    for (const auto& q : src.sequences) {
        OutSeq dq{};
        dq.id = q.id;
        dq.closed = q.closed;
        dq.first = (q.first != kInvalidU32 && q.first < src.vertices.size()) ? src.vertices[q.first].id : std::string{};
        dq.segments.reserve(q.segments.size());
        for (u32 si : q.segments) if (si < src.segments.size()) dq.segments.push_back(src.segments[si].id);
        d.sequences.push_back(std::move(dq));
    }
    for (const auto& fh : src.freeHandles) {
        if (fh.vertex < src.vertices.size()) d.freeHandles[src.vertices[fh.vertex].id] = {fh.in, fh.out};
    }
    return d;
}

SplineCageData fromOutCage(const OutCage& d) {
    SplineCageData out{};
    out.version = d.version;
    out.nextId = d.nextId;
    out.approxAngle = d.approxAngle;
    std::unordered_map<std::string, u32> vIdx;
    for (const auto& vid : d.vertOrder) {
        auto it = d.vertices.find(vid);
        if (it == d.vertices.end() || vIdx.contains(vid)) continue;
        vIdx.emplace(vid, static_cast<u32>(out.vertices.size()));
        out.vertices.push_back({vid, it->second});
    }
    std::unordered_map<std::string, u32> sIdx;
    for (const auto& sid : d.segOrder) {
        auto it = d.segments.find(sid);
        if (it == d.segments.end() || sIdx.contains(sid)) continue;
        const auto& ds = it->second;
        auto ia = vIdx.find(ds.a);
        auto ib = vIdx.find(ds.b);
        if (ia == vIdx.end() || ib == vIdx.end()) continue;
        SplineSegment s{};
        s.id = ds.id; s.a = ia->second; s.b = ib->second;
        s.ha = ds.ha; s.hb = ds.hb; s.sequence = ds.sequence;
        s.hasSoft = ds.hasSoft; s.soft = ds.soft;
        s.hasBoundary = ds.hasBoundary; s.boundary = ds.boundary;
        s.approxAngle = ds.approxAngle;
        sIdx.emplace(sid, static_cast<u32>(out.segments.size()));
        out.segments.push_back(std::move(s));
    }
    for (const auto& dq : d.sequences) {
        SplineSequence q{};
        q.id = dq.id; q.closed = dq.closed;
        auto fi = vIdx.find(dq.first);
        q.first = (fi != vIdx.end()) ? fi->second : kInvalidU32;
        for (const auto& sid : dq.segments) {
            auto si = sIdx.find(sid);
            if (si != sIdx.end()) q.segments.push_back(si->second);
        }
        out.sequences.push_back(std::move(q));
    }
    for (const auto& vid : d.vertOrder) {
        auto it = d.freeHandles.find(vid);
        auto iv = vIdx.find(vid);
        if (it != d.freeHandles.end() && iv != vIdx.end()) {
            out.freeHandles.push_back({iv->second, it->second.first, it->second.second});
        }
    }
    return out;
}

bool dropRedundantOutlineHandles(OutCage& data, OutSeg& e) {
    if (!spline_bevel::splineHandlesDescribeLine(data.vertices.at(e.a), data.vertices.at(e.b), e.ha, e.hb, 1e-7)) {
        return false;
    }
    e.ha = {0.0, 0.0, 0.0};
    e.hb = {0.0, 0.0, 0.0};
    e.hasSoft = true;
    e.soft = false;
    return true;
}

void simplifyOutlineLines(OutCage& data, GeneratedInfo& generated) {
    std::unordered_set<std::string> made(generated.segments.begin(), generated.segments.end());
    std::vector<std::string> pending;
    std::unordered_set<std::string> vertices;
    for (const auto& c : generated.components) {
        for (const auto& v : c.vertices) {
            if (vertices.insert(v).second) pending.push_back(v);
        }
    }
    // Insertion-ordered set per vertex to match JS Set iteration order!
    std::unordered_map<std::string, std::vector<std::string>> incident;
    auto incAdd = [&](const std::string& v, const std::string& eid) {
        auto& list = incident[v];
        if (std::find(list.begin(), list.end(), eid) == list.end()) list.push_back(eid);
    };
    auto incDel = [&](const std::string& v, const std::string& eid) {
        auto it = incident.find(v);
        if (it == incident.end()) return;
        it->second.erase(std::remove(it->second.begin(), it->second.end(), eid), it->second.end());
    };
    for (const auto& sid : data.segOrder) {
        auto it = data.segments.find(sid);
        if (it == data.segments.end()) continue;
        incAdd(it->second.a, sid);
        incAdd(it->second.b, sid);
    }

    std::unordered_set<std::string> removed;
    for (size_t i = 0; i < pending.size(); ++i) {
        const std::string v = pending[i];
        if (!vertices.contains(v)) continue;
        const auto itInc = incident.find(v);
        if (itInc == incident.end() || itInc->second.size() != 2u) continue;
        const std::string id0 = itInc->second[0];
        const std::string id1 = itInc->second[1];
        if (!made.contains(id0) || !made.contains(id1)) continue;
        OutSeg* a = &data.segments.at(id0);
        OutSeg* b = &data.segments.at(id1);
        if (a->a == v) std::swap(a, b);
        if (a->b != v || b->a != v || a->a == b->b) continue;
        if (!spline_bevel::splineHandlesDescribeLine(data.vertices.at(a->a), data.vertices.at(a->b), a->ha, a->hb) ||
            !spline_bevel::splineHandlesDescribeLine(data.vertices.at(b->a), data.vertices.at(b->b), b->ha, b->hb)) {
            continue;
        }
        const Vec3d A = data.vertices.at(a->a);
        const Vec3d B = data.vertices.at(v);
        const Vec3d C = data.vertices.at(b->b);
        const Vec3d ab = B - A;
        const Vec3d bc = C - B;
        const Vec3d ac = C - A;
        const f64 L = length(ac);
        const f64 t = (L != 0.0) ? (dot(ab, ac) / (L * L)) : 0.0;
        if (!(t > 0.0 && t < 1.0) || length(B - (A + ac * t)) > std::max(1e-10, L * 1e-10) || dot(ab, bc) <= 0.0) {
            continue;
        }
        const std::string bId = b->id;
        const std::string aId = a->id;
        const std::string aStart = a->a;
        const std::string bEnd = b->b;
        incident[v].clear();
        incDel(bEnd, bId);
        incAdd(bEnd, aId);
        a->b = bEnd;
        a->ha = {0.0, 0.0, 0.0};
        a->hb = {0.0, 0.0, 0.0};
        a->hasSoft = true;
        a->soft = false;
        data.segments.erase(bId);
        data.vertices.erase(v);
        data.freeHandles.erase(v);
        removed.insert(bId);
        vertices.erase(v);
        pending.push_back(aStart);
        pending.push_back(bEnd);
    }
    if (removed.empty()) return;
    for (auto& q : data.sequences) {
        q.segments.erase(std::remove_if(q.segments.begin(), q.segments.end(),
                                        [&](const std::string& id) { return removed.contains(id); }),
                         q.segments.end());
    }
    generated.vertices.erase(std::remove_if(generated.vertices.begin(), generated.vertices.end(),
                                            [&](const std::string& v) { return !vertices.contains(v); }),
                             generated.vertices.end());
    generated.segments.erase(std::remove_if(generated.segments.begin(), generated.segments.end(),
                                            [&](const std::string& id) { return removed.contains(id); }),
                             generated.segments.end());
    for (auto& c : generated.components) {
        c.segments.erase(std::remove_if(c.segments.begin(), c.segments.end(),
                                        [&](const std::string& id) { return removed.contains(id); }),
                         c.segments.end());
        c.vertices.clear();
        for (const auto& id : c.segments) c.vertices.push_back(data.segments.at(id).a);
    }
}

// =============================================================================
// 3D Spatial Bishop Ribbon Outline helpers
// =============================================================================

std::array<Vec3d, 4> sliceCubic3D(const std::array<Vec3d, 4>& cp, f64 a, f64 b) {
    if (b < a) {
        auto r = sliceCubic3D(cp, b, a);
        return {r[3], r[2], r[1], r[0]};
    }
    auto q = cp;
    if (b < 1.0) q = spline_bevel::cubicSplitAt(q, b).first;
    if (a > 0.0) q = spline_bevel::cubicSplitAt(q, a / b).second;
    return q;
}

spline_outline::OutlinePath reverseTracePath3D(const spline_outline::OutlinePath& path) {
    const size_t n = path.p.size();
    spline_outline::OutlinePath out{};
    out.closed = path.closed;
    out.p.assign(path.p.rbegin(), path.p.rend());
    out.traces.resize(n);
    for (size_t i = 0; i < n; ++i) {
        const size_t srcIdx = (n - 2u - i + n) % n;
        if (srcIdx < path.traces.size() && path.traces[srcIdx].present) {
            out.traces[i] = path.traces[srcIdx];
            std::swap(out.traces[i].t0, out.traces[i].t1);
        }
    }
    return out;
}

struct Rec3D {
    std::array<Vec3d, 4> cp{};
    std::string          source;
    bool                 soft = false;
    std::optional<f64>   approxAngle;
    std::string          kind;
    std::string          startVid;
    std::string          endVid;
    size_t               traceId = 0;
    f64                  t0 = 0.0;
    f64                  t1 = 1.0;
};

struct Fit3D {
    std::array<Vec3d, 4> cp{};
    f64 maxError = 0.0;
};

Fit3D fitSplineOutline3DRange(const std::vector<Frame3D>& F, f64 distance) {
    const f64 ta = F.front().t;
    const f64 tb = F.back().t;
    const f64 span = std::max(1e-12, tb - ta);
    std::vector<Vec3d> Q(F.size());
    for (size_t i = 0; i < F.size(); ++i) Q[i] = F[i].P + F[i].N * distance;
    const Vec3d P0 = Q.front();
    const Vec3d P3 = Q.back();
    auto endpoint = [&](bool end) -> Vec3d {
        const size_t n = Q.size();
        if (n < 3u) return norm3(P3 - P0);
        const size_t i = end ? (n - 1u) : 0u;
        const size_t j = end ? (n - 2u) : 1u;
        const size_t k = end ? (n - 3u) : 2u;
        const f64 a = (F[j].t - F[i].t) / span;
        const f64 b = (F[k].t - F[i].t) / span;
        const Vec3d d = Q[i] * (-(a + b) / (a * b)) + Q[j] * (b / (a * (b - a))) - Q[k] * (a / (b * (b - a)));
        return norm3(d);
    };
    std::vector<spline_outline::CubicFitSample3D> samples;
    if (Q.size() > 2u) {
        samples.reserve(Q.size() - 2u);
        for (size_t i = 1; i + 1u < Q.size(); ++i) {
            samples.push_back({Q[i], (F[i].t - ta) / span, 1.0});
        }
    }
    const auto fit = spline_outline::fitCubic3D(P0, P3, endpoint(false), endpoint(true), samples, 6, false, {});
    return {fit.cp, fit.maxError};
}

std::vector<Fit3D> fitSplineOutline3DCubics(const Piece3D& piece, f64 distance) {
    bool constN = true;
    for (const auto& f : piece.frames) {
        if (dist3(f.N, piece.frames[0].N) >= 1e-12) { constN = false; break; }
    }
    if (constN && spline_bevel::splineHandlesDescribeLine(
            piece.cp[0], piece.cp[3], piece.cp[1] - piece.cp[0], piece.cp[2] - piece.cp[3])) {
        const Vec3d shift = piece.frames[0].N * distance;
        return {{{piece.cp[0] + shift, piece.cp[1] + shift, piece.cp[2] + shift, piece.cp[3] + shift}, 0.0}};
    }
    return {fitSplineOutline3DRange(piece.frames, distance)};
}

std::vector<std::vector<Rec3D>> cleanupOutline3DRecords(const std::vector<Rec3D>& records,
                                                        const PreparedSplineOutline& prepared,
                                                        f64 distance) {
    if (records.empty()) return {records};
    const auto& pl = prepared.plane;
    auto project = [&](Vec3d p) -> Vec2d {
        const Vec3d d = p - pl.origin;
        return {dot(d, pl.u), dot(d, pl.v)};
    };
    const f64 tol = std::max({prepared.scale * 2e-7, std::abs(distance) * 2e-7, 1e-9});
    const f64 sampleTol = std::max({prepared.scale * 8e-4, std::abs(distance) * 0.02, 1e-6});

    std::vector<Rec3D> base = records;
    for (size_t i = 0; i < base.size(); ++i) base[i].traceId = i;

    struct Smp { f64 t; Vec3d P; Vec2d p2; };
    auto sampleRec = [&](const Rec3D& r) -> std::vector<Smp> {
        const f64 chord = std::max(dist3(r.cp[0], r.cp[3]), 1e-12);
        const f64 poly = dist3(r.cp[0], r.cp[1]) + dist3(r.cp[1], r.cp[2]) + dist3(r.cp[2], r.cp[3]);
        const bool isLine = r.kind == "join" || r.kind == "cap" ||
            spline_bevel::splineHandlesDescribeLine(r.cp[0], r.cp[3], r.cp[1] - r.cp[0], r.cp[2] - r.cp[3]);
        const int count = isLine ? 1 : std::clamp(static_cast<int>(std::ceil(12.0 * std::max(1.0, poly / chord))), 8, 40);
        std::vector<Smp> out;
        out.reserve(static_cast<size_t>(count) + 1u);
        for (int i = 0; i <= count; ++i) {
            const f64 t = static_cast<f64>(i) / static_cast<f64>(count);
            const Vec3d P = (count == 1) ? (i ? r.cp[3] : r.cp[0]) : cubicPoint(r.cp, t);
            out.push_back({t, P, project(P)});
        }
        return out;
    };

    std::vector<Vec2d> verts;
    std::vector<spline_outline::OutlineTrace> traces;
    for (const auto& rec : base) {
        auto samples = sampleRec(rec);
        if (samples.size() < 2u) continue;
        if (verts.empty()) verts.push_back(samples[0].p2);
        else if (dist2(verts.back(), samples[0].p2) <= sampleTol) samples[0].p2 = verts.back();
        for (size_t i = 0; i + 1u < samples.size(); ++i) {
            if (dist2(samples[i].p2, samples[i + 1u].p2) <= tol) continue;
            spline_outline::OutlineTrace tr{};
            tr.present = true;
            tr.id = std::to_string(rec.traceId);
            tr.kind = (rec.kind == "source") ? "source" : "curve";
            tr.t0 = samples[i].t;
            tr.t1 = samples[i + 1u].t;
            traces.push_back(std::move(tr));
            verts.push_back(samples[i + 1u].p2);
        }
    }
    if (traces.size() < 3u || verts.size() < 4u) return {records};
    if (dist2(verts.front(), verts.back()) <= sampleTol) {
        verts.back() = verts.front();
    } else {
        spline_outline::OutlineTrace tr{};
        tr.present = true;
        tr.id = std::to_string(base.back().traceId);
        tr.kind = "join";
        tr.t0 = 1.0;
        tr.t1 = 1.0;
        traces.push_back(std::move(tr));
        verts.push_back(verts.front());
    }

    spline_outline::OutlinePath path{};
    path.closed = true;
    path.p.assign(verts.begin(), verts.end() - 1);
    path.traces = std::move(traces);
    const f64 area = spline_outline::polygonArea2D(path.p);
    spline_outline::FillRule rule = spline_outline::FillRule::Positive;
    if (area < 0.0) path = reverseTracePath3D(path);
    else if (std::abs(area) <= tol * tol * 4.0) rule = spline_outline::FillRule::NonZero;

    spline_outline::OutlineStats st{};
    std::vector<spline_outline::OutlinePath> loops;
    if (!spline_outline::arrangement({path}, rule, st, loops, nullptr)) return {records};
    if (loops.empty()) return {};

    const f64 snapTol = std::max({sampleTol * 4.0, prepared.scale * 1e-4, std::abs(distance) * 4e-4, 1e-7});
    std::vector<std::vector<Rec3D>> out;
    for (const auto& loop : loops) {
        struct ParsedTr { size_t id; f64 t0; f64 t1; };
        std::vector<ParsedTr> trList;
        for (const auto& tr : loop.traces) {
            if (!tr.present || tr.id.empty()) continue;
            size_t tid = 0;
            bool okId = true;
            for (char ch : tr.id) {
                if (ch < '0' || ch > '9') { okId = false; break; }
                tid = tid * 10u + static_cast<size_t>(ch - '0');
            }
            if (!okId || tid >= base.size() || !std::isfinite(tr.t0) || !std::isfinite(tr.t1) || std::abs(tr.t1 - tr.t0) <= 1e-9) {
                continue;
            }
            trList.push_back({tid, tr.t0, tr.t1});
        }
        if (trList.empty()) continue;
        if (trList.size() > 1u) {
            size_t cut = 0;
            for (size_t i = 0; i < trList.size(); ++i) {
                const auto& prev = trList[(i + trList.size() - 1u) % trList.size()];
                const auto& cur  = trList[i];
                if (prev.id != cur.id || std::abs(prev.t1 - cur.t0) > 1e-7) { cut = i; break; }
            }
            if (cut > 0u) std::rotate(trList.begin(), trList.begin() + static_cast<ptrdiff_t>(cut), trList.end());
        }
        std::vector<Rec3D> recs;
        for (const auto& tr : trList) {
            const auto& src = base[tr.id];
            if (!recs.empty() && recs.back().traceId == src.traceId && std::abs(recs.back().t1 - tr.t0) <= 1e-7) {
                recs.back().t1 = tr.t1;
                recs.back().cp = sliceCubic3D(src.cp, recs.back().t0, recs.back().t1);
                continue;
            }
            Rec3D nr = src;
            nr.cp = sliceCubic3D(src.cp, tr.t0, tr.t1);
            nr.t0 = tr.t0;
            nr.t1 = tr.t1;
            recs.push_back(std::move(nr));
        }
        if (recs.size() < 2u) continue;
        bool valid = true;
        for (size_t i = 0; i < recs.size(); ++i) {
            const auto& a = recs[i];
            const auto& b = recs[(i + 1u) % recs.size()];
            if (dist3(a.cp[3], b.cp[0]) > snapTol) { valid = false; break; }
        }
        if (!valid) continue;
        for (size_t i = 0; i < recs.size(); ++i) {
            auto& a = recs[i];
            auto& b = recs[(i + 1u) % recs.size()];
            const Vec3d M = (a.cp[3] + b.cp[0]) * 0.5;
            a.cp[3] = M;
            b.cp[0] = M;
        }
        for (auto& r : recs) {
            const auto& src = base[r.traceId];
            auto matchV = [&](Vec3d p) -> std::string {
                if (dist3(p, src.cp[0]) <= snapTol) return src.startVid;
                if (dist3(p, src.cp[3]) <= snapTol) return src.endVid;
                return {};
            };
            r.startVid = matchV(r.cp[0]);
            r.endVid = matchV(r.cp[3]);
        }
        out.push_back(std::move(recs));
    }
    return out.empty() ? std::vector<std::vector<Rec3D>>{records} : out;
}

bool prepareSplineOutline3D(const SplineCageData& data,
                            const std::vector<std::string>& segmentIds,
                            const OutlineOptions& options,
                            PreparedSplineOutline& outPrepared,
                            std::string* outError) {
    CageLookup lk(data);
    auto graph = selectedSplineChains(data, lk, segmentIds);
    if (!graph.ok) {
        if (outError) *outError = "Outline: " + graph.reason;
        return false;
    }
    std::vector<Vec3d> all;
    for (const auto& chain : graph.chains) {
        for (const auto& e : chain.edges) {
            std::array<Vec3d, 4> cp{};
            if (lk.orientedSegPoints(data, e, cp)) {
                for (int k = 0; k < 4; ++k) all.push_back(cp[k]);
            }
        }
    }
    if (all.empty()) {
        if (outError) *outError = "Outline: no curves";
        return false;
    }
    Vec3d lo{std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
    Vec3d hi{-std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity()};
    for (const auto& q : all) {
        lo.x = std::min(lo.x, q.x); lo.y = std::min(lo.y, q.y); lo.z = std::min(lo.z, q.z);
        hi.x = std::max(hi.x, q.x); hi.y = std::max(hi.y, q.y); hi.z = std::max(hi.z, q.z);
    }
    const f64 scale = std::max({1e-9, hi.x - lo.x, hi.y - lo.y, hi.z - lo.z});
    const Vec3d origin = (lo + hi) * 0.5;

    Vec3d ref{};
    bool hasRef = options.normal.has_value() && length(*options.normal) > 1e-10;
    if (hasRef) {
        ref = norm3(*options.normal);
    } else {
        const auto a = analyzeSplineOutline(data, segmentIds);
        ref = a.hasPlane ? norm3(a.plane.normal) : Vec3d{0.0, 0.0, 1.0};
    }

    auto rotateAxis = [](Vec3d v, Vec3d axis, f64 angle) -> Vec3d {
        const f64 c = std::cos(angle);
        const f64 sn = std::sin(angle);
        const f64 d = dot(axis, v);
        return v * c + cross(axis, v) * sn + axis * (d * (1.0 - c));
    };
    auto projectUnit = [](Vec3d v, Vec3d T, Vec3d& out) -> bool {
        const Vec3d q = v - T * dot(v, T);
        const f64 L = length(q);
        if (L > 1e-12) { out = q * (1.0 / L); return true; }
        return false;
    };
    auto seedSide = [&](Vec3d T) -> Vec3d {
        Vec3d q{};
        if (projectUnit(cross(ref, T), T, q)) return q;
        if (projectUnit(cross(leastAlignedAxis(T), T), T, q)) return q;
        return {1.0, 0.0, 0.0};
    };
    auto transport = [&](Vec3d N, Vec3d A, Vec3d B) -> Vec3d {
        A = norm3(A);
        B = norm3(B);
        const Vec3d ax = cross(A, B);
        const f64 sn = length(ax);
        const f64 co = std::clamp(dot(A, B), -1.0, 1.0);
        Vec3d q = (sn < 1e-10) ? (co >= 0.0 ? N : (N * -1.0))
                               : rotateAxis(N, ax * (1.0 / sn), std::atan2(sn, co));
        Vec3d out{};
        return projectUnit(q, B, out) ? out : seedSide(B);
    };
    auto signedAngle = [](Vec3d a, Vec3d b, Vec3d axis) -> f64 {
        return std::atan2(dot(axis, cross(a, b)), std::clamp(dot(a, b), -1.0, 1.0));
    };

    outPrepared = PreparedSplineOutline{};
    outPrepared.is3D = true;
    outPrepared.scale = scale;
    outPrepared.referenceNormal = ref;

    for (const auto& chain : graph.chains) {
        Chain3D c3{};
        c3.closed = chain.closed;
        c3.vertices = chain.vertices;
        c3.pieces.reserve(chain.edges.size());
        for (const auto& e : chain.edges) {
            const auto& src = data.segments[lk.segById.at(e.id)];
            Piece3D pc{};
            pc.id = e.id;
            lk.orientedSegPoints(data, e, pc.cp);
            pc.soft = src.soft;
            pc.approxAngle = src.approxAngle;
            pc.startVid = e.reversed ? data.vertices[src.b].id : data.vertices[src.a].id;
            pc.endVid   = e.reversed ? data.vertices[src.a].id : data.vertices[src.b].id;
            c3.pieces.push_back(std::move(pc));
        }

        bool hasPrevT = false;
        Vec3d prevT{}, prevN{}, prevP{};
        f64 arc = 0.0;
        std::vector<std::pair<size_t, size_t>> flatRefs;
        for (size_t pi = 0; pi < c3.pieces.size(); ++pi) {
            auto& piece = c3.pieces[pi];
            const f64 chord = std::max(1e-12, dist3(piece.cp[0], piece.cp[3]));
            const f64 poly = dist3(piece.cp[0], piece.cp[1]) + dist3(piece.cp[1], piece.cp[2]) + dist3(piece.cp[2], piece.cp[3]);
            const int count = std::clamp(static_cast<int>(std::ceil(18.0 * std::max(1.0, poly / chord))), 18, 48);
            piece.frames.reserve(static_cast<size_t>(count) + 1u);
            for (int j = 0; j <= count; ++j) {
                const f64 t = static_cast<f64>(j) / static_cast<f64>(count);
                const Vec3d P = cubicPoint(piece.cp, t);
                const Vec3d T = spline_bevel::robustCubicTangent(piece.cp, t);
                const Vec3d N = hasPrevT ? transport(prevN, prevT, T) : seedSide(T);
                if (hasPrevT) arc += dist3(prevP, P);
                piece.frames.push_back({t, P, T, N, arc});
                flatRefs.emplace_back(pi, piece.frames.size() - 1u);
                prevT = T; prevN = N; prevP = P; hasPrevT = true;
            }
        }
        if (chain.closed && flatRefs.size() > 2u && arc > 1e-12) {
            const auto& first = c3.pieces[flatRefs.front().first].frames[flatRefs.front().second];
            const auto& last  = c3.pieces[flatRefs.back().first].frames[flatRefs.back().second];
            const Vec3d wrapped = transport(last.N, last.T, first.T);
            const f64 twist = signedAngle(wrapped, first.N, first.T);
            if (std::abs(twist) > 1e-10) {
                for (const auto& [pi, fi] : flatRefs) {
                    auto& f = c3.pieces[pi].frames[fi];
                    const f64 ang = twist * (f.s / arc);
                    Vec3d rot{};
                    if (projectUnit(rotateAxis(f.N, f.T, ang), f.T, rot)) f.N = rot;
                }
            }
        }
        c3.arcLength = arc;
        outPrepared.chains3D.push_back(std::move(c3));
    }

    auto projectAxis = [&](Vec3d axis, Vec3d& out) -> bool {
        const Vec3d q = axis - ref * dot(axis, ref);
        const f64 L = length(q);
        if (L > 1e-12) { out = q * (1.0 / L); return true; }
        return false;
    };
    const f64 ext[3] = {hi.x - lo.x, hi.y - lo.y, hi.z - lo.z};
    std::array<int, 3> axIdx = {0, 1, 2};
    std::stable_sort(axIdx.begin(), axIdx.end(), [&](int a, int b) { return ext[a] > ext[b]; });
    auto basisAxis = [](int i) -> Vec3d { return i == 0 ? Vec3d{1, 0, 0} : (i == 1 ? Vec3d{0, 1, 0} : Vec3d{0, 0, 1}); };

    Vec3d u{1.0, 0.0, 0.0};
    if (!projectAxis(basisAxis(axIdx[0]), u) &&
        !projectAxis(basisAxis(axIdx[1]), u) &&
        !projectAxis(basisAxis(axIdx[2]), u)) {
        const Vec3d alt = std::abs(ref.z) < 0.9 ? Vec3d{0, 0, 1} : Vec3d{0, 1, 0};
        if (!projectUnit(cross(alt, ref), ref, u)) u = {1.0, 0.0, 0.0};
    }
    Vec3d v = norm3(cross(ref, u));
    if (length(v) < 1e-12) {
        if (!projectAxis({1, 0, 0}, u) && !projectAxis({0, 1, 0}, u)) u = {1, 0, 0};
        v = norm3(cross(ref, u));
    }
    Vec3d tmp{};
    if (projectUnit(u, ref, tmp)) u = tmp;
    if (projectUnit(v, ref, tmp)) v = tmp;

    OutlinePlane pl{};
    pl.origin = origin;
    pl.normal = ref;
    pl.u = u;
    pl.v = v;
    pl.maxError = 0.0;
    pl.tolerance = std::max(1e-7, scale * 1e-6);
    pl.planar = false;
    pl.hasScale = true;
    pl.scale = scale;

    outPrepared.plane = pl;
    outPrepared.analysis.ok = true;
    outPrepared.analysis.chains = std::move(graph.chains);
    outPrepared.analysis.hasPlane = true;
    outPrepared.analysis.plane = pl;
    return true;
}

bool applySplineOutline3D(const SplineCageData& data,
                          f64 distance,
                          const PreparedSplineOutline& prepared,
                          OutlineApplyResult& outResult,
                          std::string* outError) {
    OutCage out = toOutCage(data);
    GeneratedInfo generated{};
    std::unordered_set<std::string> selectedIds;
    std::unordered_set<std::string> selectedVertices;
    for (const auto& c : prepared.chains3D) {
        if (c.closed) continue;
        for (const auto& p : c.pieces) {
            selectedIds.insert(p.id);
            selectedVertices.insert(p.startVid);
            selectedVertices.insert(p.endVid);
        }
    }
    const f64 joinTol = std::max({prepared.scale * 2e-7, std::abs(distance) * 2e-7, 1e-9});
    f64 maxError = 0.0;
    u32 curveCount = 0;
    u32 joinCount = 0;

    if (!selectedIds.empty()) {
        for (const auto& chain : prepared.analysis.chains) {
            if (chain.closed) continue;
            std::vector<std::string> eids;
            eids.reserve(chain.edges.size());
            for (const auto& e : chain.edges) eids.push_back(e.id);
            std::string reason;
            if (!out.setSegmentsAsSequence(eids, &reason)) {
                if (outError) *outError = "Outline: " + reason;
                return false;
            }
        }
        for (const auto& sid : selectedIds) out.segments.erase(sid);
        out.sequences.erase(std::remove_if(out.sequences.begin(), out.sequences.end(), [&](const OutSeq& q) {
            for (const auto& sid : q.segments) if (selectedIds.contains(sid)) return true;
            return false;
        }), out.sequences.end());
    }

    auto lineCp = [](Vec3d a, Vec3d b) -> std::array<Vec3d, 4> { return {a, a, b, b}; };

    auto offsetRecords = [&](const Chain3D& chain) -> std::vector<Rec3D> {
        std::vector<Rec3D> records;
        for (const auto& piece : chain.pieces) {
            for (const auto& fit : fitSplineOutline3DCubics(piece, distance)) {
                maxError = std::max(maxError, fit.maxError);
                Rec3D rec{};
                rec.cp = fit.cp;
                rec.source = piece.id;
                rec.soft = piece.soft;
                rec.approxAngle = piece.approxAngle;
                rec.kind = "offset";
                if (!records.empty()) {
                    auto& prev = records.back();
                    const Vec3d a = prev.cp[3], b = rec.cp[0];
                    if (dist3(a, b) <= joinTol) {
                        const Vec3d q = (a + b) * 0.5;
                        prev.cp[3] = q;
                        rec.cp[0] = q;
                    } else {
                        Rec3D jr{}; jr.cp = lineCp(a, b); jr.kind = "join";
                        records.push_back(std::move(jr));
                        ++joinCount;
                    }
                }
                records.push_back(std::move(rec));
                ++curveCount;
            }
        }
        if (chain.closed && !records.empty()) {
            const Vec3d a = records.back().cp[3], b = records.front().cp[0];
            if (dist3(a, b) <= joinTol) {
                const Vec3d q = (a + b) * 0.5;
                records.back().cp[3] = q;
                records.front().cp[0] = q;
            } else {
                Rec3D jr{}; jr.cp = lineCp(a, b); jr.kind = "join";
                records.push_back(std::move(jr));
                ++joinCount;
            }
        }
        return records;
    };

    auto emitClosed = [&](std::vector<Rec3D> records) {
        if (records.empty()) return;
        const std::string qId = out.addSequence(true);
        std::vector<std::string> segments, vertices;
        std::unordered_set<std::string> seenV, seenSrc;
        std::vector<std::string> srcSegs;
        std::string firstVid, prevVid;
        for (size_t i = 0; i < records.size(); ++i) {
            auto& r = records[i];
            std::string startVid = (!r.startVid.empty() && out.vertices.contains(r.startVid)) ? r.startVid : prevVid;
            if (startVid.empty()) {
                startVid = out.addVertex(r.cp[0]);
                generated.vertices.push_back(startVid);
            }
            if (firstVid.empty()) firstVid = startVid;
            std::string endVid = (!r.endVid.empty() && out.vertices.contains(r.endVid)) ? r.endVid : std::string{};
            if (endVid.empty()) {
                if (i + 1u == records.size() && dist3(r.cp[3], out.vertices.at(firstVid)) <= joinTol) {
                    endVid = firstVid;
                } else {
                    endVid = out.addVertex(r.cp[3]);
                    generated.vertices.push_back(endVid);
                }
            }
            r.cp[0] = out.vertices.at(startVid);
            r.cp[3] = out.vertices.at(endVid);
            const std::string sid = out.addSegment(qId, startVid, endVid, r.cp[1] - r.cp[0], r.cp[2] - r.cp[3]);
            if (r.approxAngle.has_value()) out.segments.at(sid).approxAngle = r.approxAngle;
            out.segments.at(sid).hasSoft = true;
            out.segments.at(sid).soft = r.soft;
            generated.segments.push_back(sid);
            segments.push_back(sid);
            if (seenV.insert(startVid).second) vertices.push_back(startVid);
            if (!r.source.empty() && seenSrc.insert(r.source).second) srcSegs.push_back(r.source);
            prevVid = endVid;
        }
        generated.components.push_back({true, std::move(vertices), std::move(segments), std::move(srcSegs)});
    };

    for (const auto& chain : prepared.chains3D) {
        const auto offRaw = offsetRecords(chain);
        if (chain.closed) {
            for (auto& lr : cleanupOutline3DRecords(offRaw, prepared, distance)) emitClosed(std::move(lr));
            continue;
        }
        if (chain.pieces.empty() || offRaw.empty()) continue;
        std::vector<Rec3D> records;
        for (const auto& piece : chain.pieces) {
            Rec3D sr{};
            sr.cp = piece.cp;
            sr.source = piece.id;
            sr.soft = piece.soft;
            sr.approxAngle = piece.approxAngle;
            sr.kind = "source";
            sr.startVid = piece.startVid;
            sr.endVid = piece.endVid;
            records.push_back(std::move(sr));
        }
        {
            Rec3D cap1{};
            cap1.cp = lineCp(records.back().cp[3], offRaw.back().cp[3]);
            cap1.kind = "cap";
            cap1.startVid = chain.pieces.back().endVid;
            records.push_back(std::move(cap1));
        }
        for (size_t i = offRaw.size(); i-- > 0;) {
            Rec3D rev = offRaw[i];
            rev.cp = {rev.cp[3], rev.cp[2], rev.cp[1], rev.cp[0]};
            records.push_back(std::move(rev));
        }
        {
            Rec3D cap2{};
            cap2.cp = lineCp(offRaw.front().cp[0], chain.pieces.front().cp[0]);
            cap2.kind = "cap";
            cap2.endVid = chain.pieces.front().startVid;
            records.push_back(std::move(cap2));
        }
        for (auto& lr : cleanupOutline3DRecords(records, prepared, distance)) emitClosed(std::move(lr));
    }

    std::unordered_set<std::string> used;
    for (const auto& [_, s] : out.segments) { used.insert(s.a); used.insert(s.b); }
    for (const auto& v : selectedVertices) {
        if (!used.contains(v)) { out.vertices.erase(v); out.freeHandles.erase(v); }
    }
    for (const auto& sid : generated.segments) {
        auto it = out.segments.find(sid);
        if (it != out.segments.end()) dropRedundantOutlineHandles(out, it->second);
    }
    simplifyOutlineLines(out, generated);
    std::string vErr;
    if (!out.validate(&vErr)) {
        if (outError) *outError = "Outline: " + vErr;
        return false;
    }

    outResult = OutlineApplyResult{};
    outResult.data = fromOutCage(out);
    outResult.generated = std::move(generated);
    outResult.hasPlane = true;
    outResult.plane = prepared.plane;
    outResult.hasReport = true;
    outResult.report.is3D = true;
    outResult.report.backend = "offset-3d-bishop-cubic-r54-sparse-cleanup";
    for (const auto& c : prepared.chains3D) outResult.report.inputCurves += static_cast<u32>(c.pieces.size());
    outResult.report.outputCurves = static_cast<u32>(outResult.generated.segments.size());
    outResult.report.offsetCurves = curveCount;
    outResult.report.joinCurves = joinCount;
    outResult.report.maxFitError = maxError;
    return true;
}

} // namespace

OutlineAnalysis analyzeSplineOutline(const SplineCageData& data,
                                     const std::vector<std::string>& segmentIds,
                                     const OutlineOptions& options) {
    if (!isValidSplineCageGeometry(data)) {
        OutlineAnalysis out{};
        out.ok = false;
        out.reason = "invalid-geometry";
        return out;
    }
    if (options.normal.has_value() &&
        (!std::isfinite(options.normal->x) || !std::isfinite(options.normal->y) || !std::isfinite(options.normal->z))) {
        OutlineAnalysis out{};
        out.ok = false;
        out.reason = "invalid-normal";
        return out;
    }
    CageLookup lk(data);
    auto graph = selectedSplineChains(data, lk, segmentIds);
    if (!graph.ok) {
        OutlineAnalysis out{};
        out.ok = false;
        out.reason = graph.reason;
        return out;
    }
    std::vector<Vec3d> points;
    for (const auto& chain : graph.chains) {
        for (const auto& edge : chain.edges) {
            std::array<Vec3d, 4> cp{};
            if (lk.segPoints(data, edge.id, cp)) {
                for (int k = 0; k < 4; ++k) points.push_back(cp[k]);
            }
        }
    }

    std::optional<OutlinePlane> plane;
    if (options.normal.has_value() && length(*options.normal) > 1e-9) {
        const Vec3d n = norm3(*options.normal);
        Vec3d sum{};
        for (const auto& p : points) sum = sum + p;
        const f64 nPts = static_cast<f64>(std::max<size_t>(1u, points.size()));
        const Vec3d origin = {sum.x / nPts, sum.y / nPts, sum.z / nPts};
        f64 scale = 1.0;
        f64 maxError = 0.0;
        for (const auto& p : points) {
            scale = std::max(scale, dist3(p, origin));
            maxError = std::max(maxError, std::abs(dot(p - origin, n)));
        }
        const f64 tol = (options.tolerance.has_value() && std::isfinite(*options.tolerance))
                            ? std::max(1e-9, *options.tolerance)
                            : std::max(1e-7, scale * 1e-6);
        Vec3d u{};
        bool hasU = false;
        f64 best = 0.0;
        for (const auto& p : points) {
            const Vec3d q = p - origin;
            const Vec3d proj = q - n * dot(q, n);
            const f64 l = length(proj);
            if (l > best) { best = l; u = norm3(proj); hasU = true; }
        }
        if (!hasU) {
            u = norm3(cross(leastAlignedAxis(n), n));
        }
        OutlinePlane pl{};
        pl.origin = origin;
        pl.normal = n;
        pl.u = u;
        pl.v = norm3(cross(n, u));
        pl.maxError = maxError;
        pl.tolerance = tol;
        pl.planar = maxError <= tol;
        plane = pl;
    } else {
        plane = deterministicPlane(points);
        if (!plane.has_value()) plane = stableLinePlane(points);
    }

    if (plane.has_value() && plane->planar) {
        const Vec3d n = plane->normal;
        const Vec3d axis = leastAlignedAxis(n);
        const Vec3d u = norm3(axis - n * dot(axis, n));
        plane->origin = n * dot(points[0], n);
        plane->u = u;
        plane->v = norm3(cross(n, u));
    }

    OutlineAnalysis out{};
    out.chains = std::move(graph.chains);
    if (!plane.has_value()) {
        out.ok = false;
        out.reason = "degenerate-selection";
        out.hasPlane = false;
        return out;
    }
    out.hasPlane = true;
    out.plane = *plane;
    if (plane->planar) {
        out.ok = true;
    } else {
        out.ok = false;
        out.reason = "non-planar-selection";
    }
    return out;
}

bool prepareSplineOutlinePlanar(const SplineCageData& data,
                                const std::vector<std::string>& segmentIds,
                                const OutlineOptions& options,
                                PreparedSplineOutline& outPrepared,
                                std::string* outError) {
    OutlineAnalysis analysis = analyzeSplineOutline(data, segmentIds, options);
    if (!analysis.ok) {
        if (outError) *outError = "Outline: " + analysis.reason;
        return false;
    }
    CageLookup lk(data);
    const auto& pl = analysis.plane;
    auto project = [&](Vec3d p) -> Vec2d {
        const Vec3d d = p - pl.origin;
        return {dot(d, pl.u), dot(d, pl.v)};
    };
    std::vector<spline_outline::OutlineInputPath> paths;
    paths.reserve(analysis.chains.size());
    for (const auto& chain : analysis.chains) {
        spline_outline::OutlineInputPath p{};
        p.closed = chain.closed;
        p.curves.reserve(chain.edges.size());
        for (const auto& e : chain.edges) {
            std::array<Vec3d, 4> cp3{};
            lk.orientedSegPoints(data, e, cp3);
            spline_outline::OutlineInputCurve c{};
            c.id = e.id;
            for (int k = 0; k < 4; ++k) c.cp[k] = project(cp3[k]);
            c.soft = data.segments[lk.segById.at(e.id)].soft;
            p.curves.push_back(std::move(c));
        }
        paths.push_back(std::move(p));
    }
    const f64 fitTol = (options.fitTolerance.has_value() && std::isfinite(*options.fitTolerance)) ? *options.fitTolerance : -1.0;
    outPrepared = PreparedSplineOutline{};
    outPrepared.is3D = false;
    outPrepared.plane = pl;
    outPrepared.analysis = std::move(analysis);
    return spline_outline::prepareOutline(paths, fitTol, outPrepared.prepared2D, outError);
}

bool prepareSplineOutlineFlexible(const SplineCageData& data,
                                  const std::vector<std::string>& segmentIds,
                                  const OutlineOptions& options,
                                  PreparedSplineOutline& outPrepared,
                                  std::string* outError) {
    const OutlineAnalysis natural = analyzeSplineOutline(data, segmentIds, {});
    CageLookup lk(data);
    std::unordered_map<std::string, u32> degree;
    bool hasBranch = false;
    for (const auto& id : segmentIds) {
        auto it = lk.segById.find(id);
        if (it == lk.segById.end()) continue;
        const auto& s = data.segments[it->second];
        if (s.a >= data.vertices.size() || s.b >= data.vertices.size()) continue;
        if (++degree[data.vertices[s.a].id] > 2u) hasBranch = true;
        if (++degree[data.vertices[s.b].id] > 2u) hasBranch = true;
    }
    if (natural.ok && hasBranch) {
        OutlineOptions opts3D = options;
        if (!opts3D.normal.has_value()) opts3D.normal = natural.plane.normal;
        return prepareSplineOutline3D(data, segmentIds, opts3D, outPrepared, outError);
    }
    if (natural.ok) {
        OutlinePlane pl = natural.plane;
        if (natural.plane.collinear && options.normal.has_value()) {
            std::vector<Vec3d> pts;
            for (const auto& id : segmentIds) {
                std::array<Vec3d, 4> cp{};
                if (lk.segPoints(data, id, cp)) {
                    for (int k = 0; k < 4; ++k) pts.push_back(cp[k]);
                }
            }
            if (auto lp = stableLinePlane(pts, options.normal)) pl = *lp;
        }
        OutlineOptions pOpts{};
        pOpts.normal = pl.normal;
        pOpts.tolerance = pl.tolerance;
        pOpts.fitTolerance = options.fitTolerance;
        return prepareSplineOutlinePlanar(data, segmentIds, pOpts, outPrepared, outError);
    }
    if (natural.reason != "non-planar-selection") {
        if (outError) *outError = "Outline: " + natural.reason;
        return false;
    }
    OutlineOptions opts3D = options;
    if (!opts3D.normal.has_value() && natural.hasPlane) opts3D.normal = natural.plane.normal;
    return prepareSplineOutline3D(data, segmentIds, opts3D, outPrepared, outError);
}

bool applySplineOutline(const SplineCageData& data,
                        const std::vector<std::string>& segmentIds,
                        f64 distance,
                        const OutlineOptions& options,
                        const PreparedSplineOutline* cached,
                        OutlineApplyResult& outResult,
                        std::string* outError) {
    if (!std::isfinite(distance)) {
        if (outError) *outError = "Outline: distance must be finite";
        return false;
    }
    if (!isValidSplineCageGeometry(data)) {
        if (outError) *outError = "Outline: invalid spline cage geometry";
        return false;
    }
    if (options.normal.has_value() &&
        (!std::isfinite(options.normal->x) || !std::isfinite(options.normal->y) || !std::isfinite(options.normal->z))) {
        if (outError) *outError = "Outline: invalid preferred normal";
        return false;
    }
    if (std::abs(distance) < 1e-12) {
        outResult = OutlineApplyResult{};
        outResult.data = data;
        outResult.hasPlane = false;
        return true;
    }
    if (cached && cached->is3D) {
        return applySplineOutline3D(data, distance, *cached, outResult, outError);
    }
    PreparedSplineOutline localPrep{};
    const PreparedSplineOutline* prep = cached;
    if (!prep) {
        if (!prepareSplineOutlinePlanar(data, segmentIds, options, localPrep, outError)) return false;
        prep = &localPrep;
    }

    spline_outline::OutlineResult offsetRes{};
    if (!spline_outline::offsetOutline(prep->prepared2D, distance, 4.0, offsetRes, outError)) return false;

    const auto& pl = prep->plane;
    auto lift = [&](Vec2d p) -> Vec3d {
        return pl.origin + (pl.u * p.x + pl.v * p.y);
    };

    CageLookup lk(data);
    OutCage out = toOutCage(data);
    std::unordered_set<std::string> openIds;
    std::vector<std::string> openVertOrder;
    std::unordered_set<std::string> openVertices;
    for (const auto& c : prep->analysis.chains) {
        if (c.closed) continue;
        for (const auto& e : c.edges) openIds.insert(e.id);
        for (const auto& v : c.vertices) {
            if (openVertices.insert(v).second) openVertOrder.push_back(v);
        }
    }
    if (!openIds.empty()) {
        for (const auto& c : prep->analysis.chains) {
            if (c.closed) continue;
            std::vector<std::string> eids;
            eids.reserve(c.edges.size());
            for (const auto& e : c.edges) eids.push_back(e.id);
            std::string reason;
            if (!out.setSegmentsAsSequence(eids, &reason)) {
                if (outError) *outError = "Outline: " + reason;
                return false;
            }
        }
        for (const auto& sid : openIds) out.segments.erase(sid);
        out.sequences.erase(std::remove_if(out.sequences.begin(), out.sequences.end(), [&](const OutSeq& q) {
            for (const auto& sid : q.segments) if (openIds.contains(sid)) return true;
            return false;
        }), out.sequences.end());
    }

    constexpr f64 kSameEps = 64.0 * std::numeric_limits<f64>::epsilon();
    auto samePosition = [](Vec3d a, Vec3d b) -> bool {
        return std::abs(a.x - b.x) <= kSameEps * std::max({1.0, std::abs(a.x), std::abs(b.x)}) &&
               std::abs(a.y - b.y) <= kSameEps * std::max({1.0, std::abs(a.y), std::abs(b.y)}) &&
               std::abs(a.z - b.z) <= kSameEps * std::max({1.0, std::abs(a.z), std::abs(b.z)});
    };

    GeneratedInfo generated{};
    for (const auto& loop : offsetRes.loops) {
        std::vector<std::array<Vec3d, 4>> curves(loop.pieces.size());
        for (size_t i = 0; i < loop.pieces.size(); ++i) {
            for (int k = 0; k < 4; ++k) curves[i][k] = lift(loop.pieces[i].cp[k]);
        }
        const std::string qId = out.addSequence(true);
        std::vector<std::string> V;
        V.reserve(curves.size());
        for (const auto& c : curves) {
            std::string found;
            for (const auto& vid : openVertOrder) {
                auto itV = out.vertices.find(vid);
                if (itV != out.vertices.end() && samePosition(itV->second, c[0])) {
                    found = vid;
                    break;
                }
            }
            if (!found.empty()) {
                V.push_back(found);
            } else {
                const std::string v = out.addVertex(c[0]);
                generated.vertices.push_back(v);
                V.push_back(v);
            }
        }
        std::vector<std::string> segs;
        segs.reserve(curves.size());
        for (size_t i = 0; i < curves.size(); ++i) {
            auto cp = curves[i];
            const size_t j = (i + 1u) % curves.size();
            cp[3] = out.vertices.at(V[j]);
            const std::string sid = out.addSegment(qId, V[i], V[j], cp[1] - cp[0], cp[2] - cp[3]);
            const std::string& srcId = loop.pieces[i].source;
            auto itSrc = lk.segById.find(srcId);
            if (itSrc != lk.segById.end()) {
                const auto& srcSeg = data.segments[itSrc->second];
                if (srcSeg.approxAngle.has_value()) out.segments.at(sid).approxAngle = srcSeg.approxAngle;
                out.segments.at(sid).hasSoft = true;
                out.segments.at(sid).soft = srcSeg.soft;
            } else {
                out.segments.at(sid).hasSoft = true;
                out.segments.at(sid).soft = false;
            }
            generated.segments.push_back(sid);
            segs.push_back(sid);
        }
        std::vector<std::string> srcSegs;
        std::unordered_set<std::string> seenSrc;
        for (const auto& piece : loop.pieces) {
            if (lk.segById.contains(piece.source) && seenSrc.insert(piece.source).second) {
                srcSegs.push_back(piece.source);
            }
        }
        generated.components.push_back({true, std::move(V), std::move(segs), std::move(srcSegs)});
    }

    std::unordered_set<std::string> used;
    for (const auto& [_, s] : out.segments) { used.insert(s.a); used.insert(s.b); }
    for (const auto& v : openVertOrder) {
        if (!used.contains(v)) { out.vertices.erase(v); out.freeHandles.erase(v); }
    }
    for (const auto& sid : generated.segments) {
        auto it = out.segments.find(sid);
        if (it != out.segments.end()) dropRedundantOutlineHandles(out, it->second);
    }
    simplifyOutlineLines(out, generated);
    offsetRes.stats.outputCurves = static_cast<u32>(generated.segments.size());
    std::string vErr;
    if (!out.validate(&vErr)) {
        if (outError) *outError = "Outline: " + vErr;
        return false;
    }

    outResult = OutlineApplyResult{};
    outResult.data = fromOutCage(out);
    outResult.generated = std::move(generated);
    outResult.hasPlane = true;
    outResult.plane = pl;
    outResult.hasReport = true;
    outResult.report.is3D = false;
    outResult.report.stats2D = std::move(offsetRes.stats);
    return true;
}

bool distributeSurfacePoints(const f32* posPtr,
                             u32 vertCount,
                             const u32* idxPtr,
                             u32 idxCount,
                             u32 count,
                             u32 seed,
                             std::vector<f64>& outSamples6,
                             std::string* outError) {
    const u32 triCount = idxCount / 3u;
    if (!posPtr || !idxPtr || vertCount == 0u || triCount == 0u) {
        if (outError) *outError = "Object Cloner needs nondegenerate surface triangles";
        return false;
    }
    std::vector<f64> cumulative(triCount);
    f64 total = 0.0;
    for (u32 t = 0; t < triCount; ++t) {
        const u32 i0 = idxPtr[t * 3u + 0u];
        const u32 i1 = idxPtr[t * 3u + 1u];
        const u32 i2 = idxPtr[t * 3u + 2u];
        if (i0 >= vertCount || i1 >= vertCount || i2 >= vertCount) {
            if (outError) *outError = "Invalid triangle index";
            return false;
        }
        const Vec3d a{posPtr[i0 * 3u], posPtr[i0 * 3u + 1u], posPtr[i0 * 3u + 2u]};
        const Vec3d b{posPtr[i1 * 3u], posPtr[i1 * 3u + 1u], posPtr[i1 * 3u + 2u]};
        const Vec3d c{posPtr[i2 * 3u], posPtr[i2 * 3u + 1u], posPtr[i2 * 3u + 2u]};
        total += length(cross(b - a, c - a)) * 0.5;
        cumulative[t] = total;
    }
    if (!(total > 0.0) || !std::isfinite(total)) {
        if (outError) *outError = "Object Cloner needs nondegenerate surface triangles";
        return false;
    }
    auto nextRand = [&]() -> f64 {
        seed = static_cast<u32>(seed * 1664525u + 1013904223u);
        return static_cast<f64>(seed) / 4294967296.0;
    };
    outSamples6.resize(static_cast<size_t>(count) * 6u);
    for (u32 i = 0; i < count; ++i) {
        const f64 area = (static_cast<f64>(i) + nextRand()) / static_cast<f64>(count) * total;
        u32 lo = 0u, hi = triCount - 1u;
        while (lo < hi) {
            const u32 m = (lo + hi) >> 1u;
            if (cumulative[m] < area) lo = m + 1u;
            else hi = m;
        }
        const u32 i0 = idxPtr[lo * 3u + 0u];
        const u32 i1 = idxPtr[lo * 3u + 1u];
        const u32 i2 = idxPtr[lo * 3u + 2u];
        const Vec3d a{posPtr[i0 * 3u], posPtr[i0 * 3u + 1u], posPtr[i0 * 3u + 2u]};
        const Vec3d b{posPtr[i1 * 3u], posPtr[i1 * 3u + 1u], posPtr[i1 * 3u + 2u]};
        const Vec3d c{posPtr[i2 * 3u], posPtr[i2 * 3u + 1u], posPtr[i2 * 3u + 2u]};
        const f64 u = std::sqrt(nextRand());
        const f64 v = nextRand();
        const Vec3d pt = a * (1.0 - u) + b * (u * (1.0 - v)) + c * (u * v);
        const Vec3d n = norm3(cross(b - a, c - a));
        const size_t o = static_cast<size_t>(i) * 6u;
        outSamples6[o + 0] = pt.x; outSamples6[o + 1] = pt.y; outSamples6[o + 2] = pt.z;
        outSamples6[o + 3] = n.x;  outSamples6[o + 4] = n.y;  outSamples6[o + 5] = n.z;
    }
    return true;
}

} // namespace frame::spline_outline_cage
