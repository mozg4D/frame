#include "geometry/spline_bevel.hpp"
#include "geometry/cage_resolver.hpp"
#include "geometry/spline_authoring.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <queue>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace frame::spline_bevel {

namespace {

inline f64 dist3(Vec3d a, Vec3d b) {
    return length(b - a);
}

inline Vec3d norm3(Vec3d v) {
    const f64 l = length(v);
    return l > 1e-12 ? (v * (1.0 / l)) : Vec3d{0.0, 0.0, 0.0};
}

inline Vec3d lerp3(Vec3d a, Vec3d b, f64 t) {
    return a + (b - a) * t;
}

inline Vec3d cubicPoint(const std::array<Vec3d, 4>& cp, f64 t) {
    const f64 s = 1.0 - t;
    const f64 s2 = s * s;
    const f64 t2 = t * t;
    return cp[0] * (s * s2) + cp[1] * (3.0 * s2 * t) + cp[2] * (3.0 * s * t2) + cp[3] * (t2 * t);
}

inline Vec3d cubicDerivative(const std::array<Vec3d, 4>& cp, f64 t) {
    const f64 s = 1.0 - t;
    return (cp[1] - cp[0]) * (3.0 * s * s) + (cp[2] - cp[1]) * (6.0 * s * t) + (cp[3] - cp[2]) * (3.0 * t * t);
}

inline std::array<Vec3d, 4> reverseCp(const std::array<Vec3d, 4>& cp) {
    return {cp[3], cp[2], cp[1], cp[0]};
}

// =============================================================================
// Arc-length table (exact 5-pt Gauss-Legendre, 64 panels, 34-iter bisection)
// =============================================================================

struct ArcTable {
    bool isStraight = false;
    f64  total = 0.0;
    std::array<Vec3d, 4> cp{};
    std::array<f64, 65>  cum{};

    static f64 integrate(const std::array<Vec3d, 4>& c, f64 a, f64 b) {
        static constexpr f64 kX[5] = {
            0.0, 0.5384693101056831, -0.5384693101056831, 0.906179845938664, -0.906179845938664
        };
        static constexpr f64 kW[5] = {
            0.5688888888888889, 0.4786286704993665, 0.4786286704993665, 0.2369268850561891, 0.2369268850561891
        };
        const f64 m = (a + b) * 0.5;
        const f64 h = (b - a) * 0.5;
        f64 s = 0.0;
        for (int i = 0; i < 5; ++i) s += kW[i] * length(cubicDerivative(c, m + h * kX[i]));
        return s * h;
    }

    static ArcTable buildGauss(const std::array<Vec3d, 4>& c) {
        ArcTable out{};
        out.isStraight = false;
        out.cp = c;
        out.cum[0] = 0.0;
        for (int i = 0; i < 64; ++i) {
            out.cum[i + 1] = out.cum[i] + integrate(c, static_cast<f64>(i) / 64.0, static_cast<f64>(i + 1) / 64.0);
        }
        out.total = out.cum[64];
        return out;
    }

    static ArcTable buildForEdgeBevel(const std::array<Vec3d, 4>& c) {
        if (dist3(c[0], c[1]) == 0.0 && dist3(c[2], c[3]) == 0.0) {
            ArcTable out{};
            out.isStraight = true;
            out.cp = c;
            out.total = dist3(c[0], c[3]);
            return out;
        }
        return buildGauss(c);
    }

    f64 parameter(f64 distance) const {
        if (distance <= 0.0) return 0.0;
        if (distance >= total) return 1.0;
        if (isStraight) {
            return 0.5 - std::sin(std::asin(std::clamp(1.0 - 2.0 * distance / total, -1.0, 1.0)) / 3.0);
        }
        int lo = 0, hi = 64;
        while (hi - lo > 1) {
            const int m = (hi + lo) >> 1;
            if (cum[m] < distance) lo = m;
            else hi = m;
        }
        const f64 a = static_cast<f64>(lo) / 64.0;
        f64 l = a;
        f64 r = static_cast<f64>(hi) / 64.0;
        for (int j = 0; j < 34; ++j) {
            const f64 m = (l + r) * 0.5;
            if (cum[lo] + integrate(cp, a, m) < distance) l = m;
            else r = m;
        }
        return (l + r) * 0.5;
    }
};

// =============================================================================
// String-keyed mutable spline graph (matches JS object-map semantics 1:1)
// =============================================================================

struct DynSeg {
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

struct DynSeq {
    std::string id;
    bool closed = false;
    std::string first;
    std::vector<std::string> segments;
};

struct DynLoopRef {
    std::string edge;
    bool reversed = false;
};

struct DynCell {
    std::vector<std::vector<DynLoopRef>> loops;
    u8   gridKind = 0;
    bool hasPlanar = false;
    bool planar = false;
};

struct DynCage {
    u16 version = 2;
    u32 nextId = 1;
    f64 approxAngle = 10.0;

    std::vector<std::string> vertOrder;
    std::unordered_map<std::string, Vec3d> vertices;

    std::vector<std::string> segOrder;
    std::unordered_map<std::string, DynSeg> segments;

    std::vector<DynSeq> sequences;
    std::unordered_map<std::string, std::pair<Vec3d, Vec3d>> freeHandles;

    bool hasSourceCells = false;
    std::vector<DynCell> sourceCells;

    std::string nextIdStr(char prefix) {
        return spline_authoring::nextBase36Id(nextId, prefix);
    }

    std::string addVertex(Vec3d p) {
        const std::string id = nextIdStr('v');
        vertOrder.push_back(id);
        vertices[id] = p;
        return id;
    }

    void setVertex(const std::string& id, Vec3d p) {
        if (!vertices.contains(id)) vertOrder.push_back(id);
        vertices[id] = p;
    }

    void deleteVertex(const std::string& id) {
        vertices.erase(id);
        freeHandles.erase(id);
    }

    std::string addSequence(bool closed = false) {
        DynSeq q{};
        q.id = nextIdStr('q');
        q.closed = closed;
        sequences.push_back(std::move(q));
        return sequences.back().id;
    }

    std::string addSegment(const std::string& seqId,
                           const std::string& a,
                           const std::string& b,
                           Vec3d ha = {},
                           Vec3d hb = {}) {
        DynSeq* seq = (!sequences.empty() && sequences.back().id == seqId) ? &sequences.back() : nullptr;
        if (!seq) {
            for (auto& q : sequences) {
                if (q.id == seqId) { seq = &q; break; }
            }
        }
        if (!seq) return {};
        const std::string sid = nextIdStr('s');
        DynSeg s{};
        s.id = sid;
        s.a = a;
        s.b = b;
        s.ha = ha;
        s.hb = hb;
        s.sequence = seqId;
        segOrder.push_back(sid);
        segments.emplace(sid, std::move(s));
        seq->segments.push_back(sid);
        if (seq->first.empty()) seq->first = a;
        return sid;
    }

    std::string addIndependentSegment(const std::string& a,
                                      const std::string& b,
                                      Vec3d ha = {},
                                      Vec3d hb = {},
                                      bool soft = false) {
        if (a == b || !vertices.contains(a) || !vertices.contains(b)) return {};
        const std::string q = addSequence(false);
        const std::string sid = addSegment(q, a, b, ha, hb);
        if (!sid.empty() && soft) {
            segments[sid].hasSoft = true;
            segments[sid].soft = true;
        }
        return sid;
    }

    std::array<Vec3d, 4> segPoints(const std::string& sid) const {
        const auto& s = segments.at(sid);
        const Vec3d p0 = vertices.at(s.a);
        const Vec3d p3 = vertices.at(s.b);
        return {p0, p0 + s.ha, p3 + s.hb, p3};
    }

    void cleanup() {
        std::unordered_set<std::string> used;
        std::vector<std::string> nextSegOrder;
        nextSegOrder.reserve(segOrder.size());
        for (const auto& sid : segOrder) {
            auto it = segments.find(sid);
            if (it == segments.end()) continue;
            const auto& s = it->second;
            if (!vertices.contains(s.a) || !vertices.contains(s.b) || s.a == s.b) {
                segments.erase(it);
                continue;
            }
            used.insert(s.a);
            used.insert(s.b);
            nextSegOrder.push_back(sid);
        }
        segOrder = std::move(nextSegOrder);

        std::vector<DynSeq> nextSeqs;
        for (auto& q : sequences) {
            std::vector<std::string> kept;
            for (const auto& sid : q.segments) {
                auto it = segments.find(sid);
                if (it != segments.end() && it->second.sequence == q.id) kept.push_back(sid);
            }
            q.segments = std::move(kept);
            if (!q.segments.empty()) {
                const auto& first = segments.at(q.segments.front());
                const auto& last  = segments.at(q.segments.back());
                q.first = first.a;
                q.closed = q.segments.size() >= 2 && last.b == first.a;
                nextSeqs.push_back(std::move(q));
            }
        }
        sequences = std::move(nextSeqs);

        std::vector<std::string> nextVertOrder;
        nextVertOrder.reserve(vertOrder.size());
        for (const auto& vid : vertOrder) {
            if (used.contains(vid) && vertices.contains(vid)) {
                nextVertOrder.push_back(vid);
            } else {
                vertices.erase(vid);
                freeHandles.erase(vid);
            }
        }
        vertOrder = std::move(nextVertOrder);
    }

    bool setSegmentsAsSequence(const std::vector<std::string>& idsIn, std::string* outReason = nullptr) {
        std::vector<std::string> n;
        std::unordered_set<std::string> seen;
        for (const auto& id : idsIn) {
            if (segments.contains(id) && seen.insert(id).second) n.push_back(id);
        }
        if (n.empty()) {
            if (outReason) *outReason = "no-segments";
            return false;
        }
        const std::unordered_set<std::string> r(n.begin(), n.end());
        // Preserve insertion order for vertex adjacency map (matching JS Map).
        std::vector<std::string> adjKeys;
        std::unordered_map<std::string, std::vector<std::string>> adj;
        auto addAdj = [&](const std::string& v, const std::string& sid) {
            auto it = adj.find(v);
            if (it == adj.end()) {
                adjKeys.push_back(v);
                adj.emplace(v, std::vector<std::string>{sid});
            } else {
                it->second.push_back(sid);
            }
        };
        for (const auto& sid : n) {
            const auto& s = segments.at(sid);
            addAdj(s.a, sid);
            addAdj(s.b, sid);
        }
        std::vector<std::string> deg1;
        for (const auto& v : adjKeys) {
            const auto& list = adj.at(v);
            if (list.size() > 2u) {
                if (outReason) *outReason = "branched-selection";
                return false;
            }
            if (list.size() == 1u) deg1.push_back(v);
        }
        if (deg1.size() != 0u && deg1.size() != 2u) {
            if (outReason) *outReason = "disconnected-selection";
            return false;
        }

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
            std::string nextSid;
            for (const auto& cand : adj.at(cur)) {
                if (!usedSeg.contains(cand)) { nextSid = cand; break; }
            }
            if (nextSid.empty()) break;
            const auto& s = segments.at(nextSid);
            const bool rev = (s.a != cur);
            ordered.push_back(nextSid);
            flipped.push_back(rev);
            usedSeg.insert(nextSid);
            cur = rev ? s.a : s.b;
        }
        if (ordered.size() != n.size()) {
            if (outReason) *outReason = "disconnected-selection";
            return false;
        }

        const bool isClosed = deg1.empty() && cur == startV;
        bool foundTargetSeq = false;
        for (const auto& q : sequences) {
            if (q.id == targetSeqId) { foundTargetSeq = true; break; }
        }
        if (!foundTargetSeq) {
            if (outReason) *outReason = "missing-sequence";
            return false;
        }

        std::unordered_set<std::string> flippedIds;
        for (size_t i = 0; i < ordered.size(); ++i) {
            if (flipped[i]) {
                auto& s = segments.at(ordered[i]);
                std::swap(s.a, s.b);
                std::swap(s.ha, s.hb);
                flippedIds.insert(ordered[i]);
            }
        }
        if (!flippedIds.empty() && hasSourceCells) {
            for (auto& cell : sourceCells) {
                for (auto& loop : cell.loops) {
                    for (auto& er : loop) {
                        if (flippedIds.contains(er.edge)) er.reversed = !er.reversed;
                    }
                }
            }
        }

        auto splitRemaining = [&](const DynSeq& q) -> std::vector<std::vector<std::string>> {
            std::vector<std::vector<std::string>> pieces;
            std::vector<std::string> run;
            for (const auto& sid : q.segments) {
                if (r.contains(sid)) {
                    if (!run.empty()) { pieces.push_back(std::move(run)); run.clear(); }
                } else {
                    run.push_back(sid);
                }
            }
            if (!run.empty()) pieces.push_back(std::move(run));
            if (q.closed && pieces.size() > 1 && !r.contains(q.segments.front()) && !r.contains(q.segments.back())) {
                auto tail = std::move(pieces.back());
                pieces.pop_back();
                tail.insert(tail.end(), pieces[0].begin(), pieces[0].end());
                pieces[0] = std::move(tail);
            }
            return pieces;
        };

        std::vector<DynSeq> nextSeqs;
        for (auto q : sequences) {
            bool touches = false;
            for (const auto& sid : q.segments) {
                if (r.contains(sid)) { touches = true; break; }
            }
            if (!touches) {
                nextSeqs.push_back(std::move(q));
                continue;
            }
            auto pieces = splitRemaining(q);
            if (q.id == targetSeqId) {
                q.segments = ordered;
                q.closed = isClosed;
                q.first = segments.at(ordered[0]).a;
                for (const auto& sid : ordered) segments.at(sid).sequence = q.id;
                nextSeqs.push_back(std::move(q));
                for (auto& piece : pieces) {
                    DynSeq nq{};
                    nq.id = nextIdStr('q');
                    nq.segments = std::move(piece);
                    nq.closed = false;
                    nq.first = segments.at(nq.segments[0]).a;
                    for (const auto& sid : nq.segments) segments.at(sid).sequence = nq.id;
                    nextSeqs.push_back(std::move(nq));
                }
            } else if (!pieces.empty()) {
                q.segments = std::move(pieces[0]);
                q.closed = false;
                q.first = segments.at(q.segments[0]).a;
                for (const auto& sid : q.segments) segments.at(sid).sequence = q.id;
                nextSeqs.push_back(std::move(q));
                for (size_t pi = 1; pi < pieces.size(); ++pi) {
                    DynSeq nq{};
                    nq.id = nextIdStr('q');
                    nq.segments = std::move(pieces[pi]);
                    nq.closed = false;
                    nq.first = segments.at(nq.segments[0]).a;
                    for (const auto& sid : nq.segments) segments.at(sid).sequence = nq.id;
                    nextSeqs.push_back(std::move(nq));
                }
            }
        }
        sequences = std::move(nextSeqs);
        return true;
    }

    void coalesceNonbranchedComponents() {
        std::unordered_map<std::string, std::vector<std::string>> adj;
        for (const auto& sid : segOrder) {
            auto it = segments.find(sid);
            if (it == segments.end()) continue;
            adj[it->second.a].push_back(sid);
            adj[it->second.b].push_back(sid);
        }
        std::vector<std::string> sortedSegs = segOrder;
        std::sort(sortedSegs.begin(), sortedSegs.end());
        std::unordered_set<std::string> visited;
        for (const auto& start : sortedSegs) {
            if (!segments.contains(start) || visited.contains(start)) continue;
            std::vector<std::string> comp;
            std::queue<std::string> q;
            visited.insert(start);
            q.push(start);
            while (!q.empty()) {
                std::string sid = std::move(q.front());
                q.pop();
                auto it = segments.find(sid);
                if (it == segments.end()) continue;
                comp.push_back(sid);
                for (const auto& v : {it->second.a, it->second.b}) {
                    for (const auto& nxt : adj[v]) {
                        if (visited.insert(nxt).second) q.push(nxt);
                    }
                }
            }
            std::unordered_set<std::string> verts;
            for (const auto& sid : comp) {
                const auto& s = segments.at(sid);
                verts.insert(s.a);
                verts.insert(s.b);
            }
            bool ok = comp.size() > 1u;
            if (ok) {
                for (const auto& v : verts) {
                    if (adj[v].size() > 2u) { ok = false; break; }
                }
            }
            if (ok) setSegmentsAsSequence(comp);
        }
    }
};

DynCage toDynCage(const SplineCageData& src) {
    DynCage d{};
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
        if (s.a >= src.vertices.size() || s.b >= src.vertices.size()) continue;
        DynSeg ds{};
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
        DynSeq dq{};
        dq.id = q.id;
        dq.closed = q.closed;
        dq.first = (q.first != kInvalidU32 && q.first < src.vertices.size()) ? src.vertices[q.first].id : std::string{};
        dq.segments.reserve(q.segments.size());
        for (u32 si : q.segments) {
            if (si < src.segments.size()) dq.segments.push_back(src.segments[si].id);
        }
        d.sequences.push_back(std::move(dq));
    }
    for (const auto& fh : src.freeHandles) {
        if (fh.vertex < src.vertices.size()) {
            d.freeHandles[src.vertices[fh.vertex].id] = {fh.in, fh.out};
        }
    }
    if (!src.sourceCells.empty()) {
        d.hasSourceCells = true;
        d.sourceCells.reserve(src.sourceCells.size());
        for (const auto& c : src.sourceCells) {
            DynCell dc{};
            dc.gridKind = c.gridKind;
            dc.hasPlanar = c.hasPlanar;
            dc.planar = c.planar;
            dc.loops.reserve(c.loops.size());
            for (const auto& loop : c.loops) {
                std::vector<DynLoopRef> dl;
                dl.reserve(loop.size());
                for (const auto& r : loop) {
                    if (r.edge < src.segments.size()) dl.push_back({src.segments[r.edge].id, r.reversed});
                }
                dc.loops.push_back(std::move(dl));
            }
            d.sourceCells.push_back(std::move(dc));
        }
    }
    return d;
}

SplineCageData fromDynCage(const DynCage& d) {
    SplineCageData out{};
    out.version = d.version;
    out.nextId = d.nextId;
    out.approxAngle = d.approxAngle;

    std::unordered_map<std::string, u32> vIdx;
    vIdx.reserve(d.vertOrder.size() * 2u + 1u);
    for (const auto& vid : d.vertOrder) {
        auto it = d.vertices.find(vid);
        if (it == d.vertices.end() || vIdx.contains(vid)) continue;
        vIdx.emplace(vid, static_cast<u32>(out.vertices.size()));
        out.vertices.push_back({vid, it->second});
    }

    std::unordered_map<std::string, u32> sIdx;
    sIdx.reserve(d.segOrder.size() * 2u + 1u);
    for (const auto& sid : d.segOrder) {
        auto it = d.segments.find(sid);
        if (it == d.segments.end() || sIdx.contains(sid)) continue;
        const auto& ds = it->second;
        auto ia = vIdx.find(ds.a);
        auto ib = vIdx.find(ds.b);
        if (ia == vIdx.end() || ib == vIdx.end()) continue;
        SplineSegment s{};
        s.id = ds.id;
        s.a = ia->second;
        s.b = ib->second;
        s.ha = ds.ha;
        s.hb = ds.hb;
        s.sequence = ds.sequence;
        s.hasSoft = ds.hasSoft;
        s.soft = ds.soft;
        s.hasBoundary = ds.hasBoundary;
        s.boundary = ds.boundary;
        s.approxAngle = ds.approxAngle;
        sIdx.emplace(sid, static_cast<u32>(out.segments.size()));
        out.segments.push_back(std::move(s));
    }

    out.sequences.reserve(d.sequences.size());
    for (const auto& dq : d.sequences) {
        SplineSequence q{};
        q.id = dq.id;
        q.closed = dq.closed;
        auto fi = vIdx.find(dq.first);
        q.first = (fi != vIdx.end()) ? fi->second : kInvalidU32;
        q.segments.reserve(dq.segments.size());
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

    if (d.hasSourceCells) {
        out.sourceCells.reserve(d.sourceCells.size());
        for (const auto& dc : d.sourceCells) {
            SplineCell c{};
            c.gridKind = dc.gridKind;
            c.hasPlanar = dc.hasPlanar;
            c.planar = dc.planar;
            c.loops.reserve(dc.loops.size());
            for (const auto& dl : dc.loops) {
                std::vector<SplineCellEdgeRef> loop;
                loop.reserve(dl.size());
                for (const auto& r : dl) {
                    auto si = sIdx.find(r.edge);
                    if (si != sIdx.end()) loop.push_back({si->second, r.reversed});
                }
                c.loops.push_back(std::move(loop));
            }
            out.sourceCells.push_back(std::move(c));
        }
    }
    return out;
}

// =============================================================================
// Part 1: Spline Vertex Bevel (applySplineVertexBevels)
// =============================================================================

bool runVertexBevel(const SplineCageData& input,
                    const BevelArgs& args,
                    BevelResult& outResult,
                    std::string* outError) {
    const DynCage data = toDynCage(input);
    const f64 radius = (std::isfinite(args.size) && args.size > 0.0) ? args.size : 0.0;

    std::vector<std::string> targets;
    if (!args.vertices.empty()) {
        std::set<std::string> uniq(args.vertices.begin(), args.vertices.end());
        targets.assign(uniq.begin(), uniq.end());
    } else {
        std::set<std::string> uniq(data.vertOrder.begin(), data.vertOrder.end());
        targets.assign(uniq.begin(), uniq.end());
    }

    if (radius == 0.0 || targets.empty()) {
        outResult.data = input;
        std::unordered_set<std::string> origVerts(data.vertOrder.begin(), data.vertOrder.end());
        std::unordered_set<std::string> reqVerts(args.vertices.begin(), args.vertices.end());
        for (const auto& v : outResult.data.vertices) {
            if (!origVerts.contains(v.id) || reqVerts.contains(v.id)) outResult.selection.push_back(v.id);
        }
        outResult.report.curve = true;
        outResult.report.amount = radius;
        outResult.report.vertices = static_cast<u32>(outResult.data.vertices.size());
        return true;
    }

    struct Arm {
        std::string sid;
        char        side = 'a';
        std::string other;
    };
    std::unordered_map<std::string, std::vector<Arm>> adjacency;
    for (const auto& sid : data.segOrder) {
        const auto& s = data.segments.at(sid);
        adjacency[s.a].push_back({sid, 'a', s.b});
        adjacency[s.b].push_back({sid, 'b', s.a});
    }

    std::unordered_map<std::string, ArcTable> tables;
    auto getArc = [&](const std::string& sid) -> const ArcTable& {
        auto it = tables.find(sid);
        if (it != tables.end()) return it->second;
        return tables.emplace(sid, ArcTable::buildGauss(data.segPoints(sid))).first->second;
    };

    struct WalkStep {
        std::string sid;
        char        side = 'a';
        f64         length = 0.0;
    };
    struct WalkPath {
        std::vector<WalkStep> steps;
        f64  distance = 0.0;
        bool terminal = true;
        i32  blockerIdx = -1;
    };
    struct Front {
        std::string sid;
        char        side = 'a';
        f64         distance = 0.0;
        f64         t = 0.0;
        bool        valid = false;
    };
    struct PlanVertex {
        std::string vid;
        std::vector<Arm> arms;
        std::vector<WalkPath> paths;
        std::vector<Front> fronts;
        bool round = true;
        f64  requested = 0.0;
        f64  trim = 0.0;
        bool active = true;
        u32  revision = 0;
        bool limited = false;
    };

    std::vector<PlanVertex> group;
    std::unordered_map<std::string, i32> byVertex;
    for (const auto& vid : targets) {
        auto itA = adjacency.find(vid);
        if (!data.vertices.contains(vid) || itA == adjacency.end() || itA->second.size() != 2u || byVertex.contains(vid)) {
            continue;
        }
        bool validLen = true;
        for (const auto& a : itA->second) {
            if (!(getArc(a.sid).total > 1e-10)) { validLen = false; break; }
        }
        if (!validLen) continue;
        const i32 idx = static_cast<i32>(group.size());
        PlanVertex pv{};
        pv.vid = vid;
        pv.arms = itA->second;
        pv.round = args.round;
        pv.requested = radius;
        group.push_back(std::move(pv));
        byVertex.emplace(vid, idx);
    }

    for (size_t gi = 0; gi < group.size(); ++gi) {
        auto& q = group[gi];
        q.paths.reserve(q.arms.size());
        for (const auto& arm : q.arms) {
            const f64 L = getArc(arm.sid).total;
            WalkPath wp{};
            if (!(L > 1e-10)) {
                wp.distance = 0.0;
                wp.terminal = true;
                wp.blockerIdx = -1;
            } else {
                const auto& s = data.segments.at(arm.sid);
                const std::string nextV = (arm.side == 'a') ? s.b : s.a;
                auto itB = byVertex.find(nextV);
                const i32 bIdx = (itB != byVertex.end()) ? itB->second : -1;
                wp.steps.push_back({arm.sid, arm.side, L});
                wp.distance = L;
                wp.terminal = (bIdx < 0);
                wp.blockerIdx = bIdx;
            }
            q.paths.push_back(std::move(wp));
        }
    }

    struct HeapEv {
        f64 time = 0.0;
        i32 qIdx = -1;
        i32 side = 0;
        u32 qrev = 0;
        i32 bIdx = -1;
        u32 brev = 0;
    };
    std::vector<HeapEv> heap;
    auto heapPush = [&](const HeapEv& e) {
        size_t i = heap.size();
        heap.push_back(e);
        while (i > 0u) {
            const size_t p = (i - 1u) >> 1u;
            if (heap[p].time <= e.time) break;
            heap[i] = heap[p];
            i = p;
        }
        heap[i] = e;
    };
    auto heapPop = [&]() -> HeapEv {
        const HeapEv e = heap[0];
        const HeapEv last = heap.back();
        heap.pop_back();
        if (!heap.empty()) {
            size_t i = 0;
            while (i * 2u + 1u < heap.size()) {
                size_t k = i * 2u + 1u;
                if (k + 1u < heap.size() && heap[k + 1u].time < heap[k].time) ++k;
                if (heap[k].time >= last.time) break;
                heap[i] = heap[k];
                i = k;
            }
            heap[i] = last;
        }
        return e;
    };

    f64 time = 0.0;
    auto eventTime = [&](i32 qIdx, const WalkPath& path) -> f64 {
        const i32 bIdx = path.blockerIdx;
        const f64 D = path.distance;
        if (bIdx < 0) return D;
        if (bIdx == qIdx) return D * 0.5;
        const bool bActive = group[bIdx].active;
        const f64 bm = bActive ? time : group[bIdx].trim;
        const f64 rate = 1.0 + (bActive ? 1.0 : 0.0);
        return time + std::max(0.0, D - time - bm) / rate;
    };
    auto schedule = [&](i32 qIdx) {
        const auto& q = group[qIdx];
        if (!q.active) return;
        for (i32 side = 0; side < static_cast<i32>(q.paths.size()); ++side) {
            const auto& path = q.paths[side];
            const f64 at = eventTime(qIdx, path);
            if (at <= radius + 1e-12) {
                const u32 brev = (path.blockerIdx >= 0) ? group[path.blockerIdx].revision : 0u;
                heapPush({at, qIdx, side, q.revision, path.blockerIdx, brev});
            }
        }
    };

    for (i32 gi = 0; gi < static_cast<i32>(group.size()); ++gi) schedule(gi);
    while (!heap.empty()) {
        const HeapEv e = heapPop();
        auto& q = group[e.qIdx];
        const u32 curBRev = (e.bIdx >= 0) ? group[e.bIdx].revision : 0u;
        if (!q.active || q.revision != e.qrev || curBRev != e.brev) continue;
        const f64 actual = eventTime(e.qIdx, q.paths[e.side]);
        if (actual > e.time + 1e-9) { schedule(e.qIdx); continue; }
        time = std::max(time, actual);
        bool anyStopped = false;
        auto stopVertex = [&](i32 idx) {
            if (idx < 0 || !group[idx].active) return;
            group[idx].trim = std::min(radius, std::max(0.0, time));
            group[idx].active = false;
            ++group[idx].revision;
            anyStopped = true;
        };
        stopVertex(e.qIdx);
        if (e.bIdx >= 0 && e.bIdx != e.qIdx && group[e.bIdx].active) {
            const f64 D = q.paths[e.side].distance;
            if (time + time >= D - 1e-9) stopVertex(e.bIdx);
        }
        if (anyStopped) {
            for (i32 gi = 0; gi < static_cast<i32>(group.size()); ++gi) {
                if (group[gi].active) {
                    ++group[gi].revision;
                    schedule(gi);
                }
            }
        }
    }
    for (auto& q : group) {
        if (q.active) { q.trim = radius; q.active = false; ++q.revision; }
        q.limited = q.trim < radius - 1e-10;
    }

    std::vector<i32> chosenOrder;
    std::unordered_set<std::string> chosenSet;
    for (i32 gi = 0; gi < static_cast<i32>(group.size()); ++gi) {
        if (group[gi].trim > 1e-10) {
            chosenOrder.push_back(gi);
            chosenSet.insert(group[gi].vid);
        }
    }
    if (chosenOrder.empty()) {
        outResult.data = input;
        std::unordered_set<std::string> origVerts(data.vertOrder.begin(), data.vertOrder.end());
        std::unordered_set<std::string> reqVerts(args.vertices.begin(), args.vertices.end());
        for (const auto& v : outResult.data.vertices) {
            if (!origVerts.contains(v.id) || reqVerts.contains(v.id)) outResult.selection.push_back(v.id);
        }
        outResult.report.curve = true;
        outResult.report.amount = radius;
        outResult.report.vertices = static_cast<u32>(outResult.data.vertices.size());
        return true;
    }

    DynCage out = data;
    struct Consumption { f64 a = 0.0; f64 b = 0.0; };
    std::unordered_map<std::string, Consumption> consumption;
    auto take = [&](const std::string& sid, char side, f64 d) {
        auto& c = consumption[sid];
        if (side == 'a') c.a = std::max(c.a, d);
        else             c.b = std::max(c.b, d);
    };

    for (i32 gi : chosenOrder) {
        auto& q = group[gi];
        q.fronts.clear();
        for (const auto& path : q.paths) {
            f64 remain = q.trim;
            Front front{};
            const WalkStep* last = nullptr;
            for (const auto& step : path.steps) {
                last = &step;
                const f64 eps = std::max(1e-10, step.length * 1e-12);
                if (remain <= step.length + eps) {
                    const f64 d = std::clamp(remain, 0.0, step.length);
                    take(step.sid, step.side, d);
                    const auto& A = getArc(step.sid);
                    const f64 t = (step.side == 'a') ? A.parameter(d) : A.parameter(A.total - d);
                    front = {step.sid, step.side, d, t, true};
                    remain = 0.0;
                    break;
                }
                take(step.sid, step.side, step.length);
                remain -= step.length;
            }
            if (!front.valid && last) {
                front = {last->sid, last->side, last->length, (last->side == 'a' ? 1.0 : 0.0), true};
            }
            q.fronts.push_back(front);
        }
    }

    struct CutRef {
        std::string vertex;
        f64         t = 0.0;
        std::string sid;
        char        side = 'a';
        bool        valid = false;
    };
    std::unordered_map<std::string, CutRef> cutSide;
    auto cutKey = [](const std::string& sid, char side) { return sid + ":" + side; };

    for (const auto& sid : data.segOrder) {
        auto itU = consumption.find(sid);
        if (itU == consumption.end()) continue;
        const auto& s = data.segments.at(sid);
        const auto cp = data.segPoints(sid);
        const auto& arc = getArc(sid);
        const f64 L = arc.total;
        const f64 eps = std::max(1e-10, L * 1e-12);
        const f64 da = std::min(L, itU->second.a);
        const f64 db = std::min(L, itU->second.b);
        if (L - da - db <= eps) {
            std::string vid;
            f64 t = 0.0;
            if (da <= eps) { vid = s.a; t = 0.0; }
            else if (db <= eps) { vid = s.b; t = 1.0; }
            else {
                t = arc.parameter(std::clamp(da, 0.0, L));
                vid = out.addVertex(cubicPoint(cp, t));
            }
            if (da > eps) cutSide[cutKey(sid, 'a')] = {vid, t, sid, 'a', true};
            if (db > eps) cutSide[cutKey(sid, 'b')] = {vid, t, sid, 'b', true};
            out.segments.erase(sid);
            continue;
        }
        const f64 ta = da > eps ? arc.parameter(da) : 0.0;
        const f64 tb = db > eps ? arc.parameter(L - db) : 1.0;
        const auto subcp = cubicSubsegment(cp, ta, tb);
        const std::string av = da > eps ? out.addVertex(subcp[0]) : s.a;
        const std::string bv = db > eps ? out.addVertex(subcp[3]) : s.b;
        if (da > eps) cutSide[cutKey(sid, 'a')] = {av, ta, sid, 'a', true};
        if (db > eps) cutSide[cutKey(sid, 'b')] = {bv, tb, sid, 'b', true};
        auto& e = out.segments.at(sid);
        e.a = av;
        e.b = bv;
        e.ha = subcp[1] - subcp[0];
        e.hb = subcp[2] - subcp[3];
        if (splineHandlesDescribeLine(cp[0], cp[3], s.ha, s.hb)) {
            e.ha = {0.0, 0.0, 0.0};
            e.hb = {0.0, 0.0, 0.0};
            e.hasSoft = true;
            e.soft = false;
        }
    }

    auto endpoint = [&](const Front& front) -> CutRef {
        if (!front.valid) return {};
        auto it = cutSide.find(cutKey(front.sid, front.side));
        if (it != cutSide.end()) return it->second;
        const auto& s = data.segments.at(front.sid);
        const auto& A = getArc(front.sid);
        const f64 eps = std::max(1e-10, A.total * 1e-12);
        if (front.distance <= eps) {
            return {front.side == 'a' ? s.a : s.b, front.side == 'a' ? 0.0 : 1.0, front.sid, front.side, true};
        }
        if (A.total - front.distance <= eps) {
            return {front.side == 'a' ? s.b : s.a, front.side == 'a' ? 1.0 : 0.0, front.sid, front.side, true};
        }
        return {};
    };

    struct CornerJoin { std::string sid; std::string from; };
    std::unordered_map<std::string, CornerJoin> cornerJoins;
    std::vector<std::string> joinSeqOrder;
    std::unordered_map<std::string, std::vector<std::string>> joins;

    for (i32 gi : chosenOrder) {
        const auto& q = group[gi];
        if (q.fronts.size() != 2u) continue;
        const CutRef a = endpoint(q.fronts[0]);
        const CutRef b = endpoint(q.fronts[1]);
        if (!a.valid || !b.valid || a.vertex == b.vertex) continue;

        Vec3d ha{0.0, 0.0, 0.0}, hb{0.0, 0.0, 0.0};
        if (q.round) {
            const CutRef refs[2] = {a, b};
            Vec3d rays[2];
            for (int k = 0; k < 2; ++k) {
                const Vec3d t = robustCubicTangent(data.segPoints(refs[k].sid), refs[k].t);
                rays[k] = (refs[k].side == 'a') ? t : (t * -1.0);
            }
            const f64 turn = std::acos(std::clamp(-dot(rays[0], rays[1]), -1.0, 1.0));
            const f64 chord = dist3(out.vertices.at(a.vertex), out.vertices.at(b.vertex));
            const f64 c4 = std::cos(turn * 0.25);
            const f64 denom = 3.0 * c4 * c4;
            const f64 h = chord / (denom != 0.0 ? denom : 1.0);
            ha = rays[0] * (-h);
            hb = rays[1] * (-h);
        }

        const std::string sid = out.addIndependentSegment(a.vertex, b.vertex, ha, hb, q.round);
        if (sid.empty()) continue;
        cornerJoins[q.vid] = {sid, a.sid};

        std::unordered_set<std::string> srcSegIds;
        std::vector<const DynSeg*> srcSegs;
        for (const auto& p : q.paths) {
            for (const auto& st : p.steps) {
                if (srcSegIds.insert(st.sid).second) {
                    auto itS = data.segments.find(st.sid);
                    if (itS != data.segments.end()) srcSegs.push_back(&itS->second);
                }
            }
        }
        std::unordered_set<std::string> seqSet;
        for (const auto* xs : srcSegs) {
            if (!xs->sequence.empty()) seqSet.insert(xs->sequence);
        }
        if (seqSet.size() == 1u) {
            const std::string seqId = *seqSet.begin();
            if (!joins.contains(seqId)) joinSeqOrder.push_back(seqId);
            joins[seqId].push_back(sid);
        }

        auto& e = out.segments.at(sid);
        bool allBoundary = true;
        if (!srcSegs.empty()) {
            for (const auto* xs : srcSegs) if (!xs->boundary) { allBoundary = false; break; }
        } else {
            for (const auto& arm : q.arms) if (!data.segments.at(arm.sid).boundary) { allBoundary = false; break; }
        }
        e.hasBoundary = true;
        e.boundary = allBoundary;
        f64 minAng = data.approxAngle;
        for (const auto* xs : srcSegs) {
            if (xs->approxAngle.has_value() && *xs->approxAngle > 0.0) {
                minAng = std::min(minAng, *xs->approxAngle);
            }
        }
        e.approxAngle = minAng;
        if (splineHandlesDescribeLine(out.vertices.at(e.a), out.vertices.at(e.b), e.ha, e.hb)) {
            e.ha = {0.0, 0.0, 0.0};
            e.hb = {0.0, 0.0, 0.0};
            e.hasSoft = true;
            e.soft = false;
        }
        out.deleteVertex(q.vid);
    }

    if (data.hasSourceCells) {
        out.hasSourceCells = true;
        out.sourceCells.clear();
        out.sourceCells.reserve(data.sourceCells.size());
        for (const auto& cell : data.sourceCells) {
            DynCell nc = cell;
            nc.loops.clear();
            for (const auto& loop : cell.loops) {
                std::vector<DynLoopRef> nl;
                for (const auto& r : loop) {
                    const auto& old = data.segments.at(r.edge);
                    const std::string& endV = r.reversed ? old.a : old.b;
                    if (out.segments.contains(r.edge)) nl.push_back(r);
                    auto itJ = cornerJoins.find(endV);
                    if (itJ != cornerJoins.end()) {
                        nl.push_back({itJ->second.sid, itJ->second.from != r.edge});
                    }
                }
                nc.loops.push_back(std::move(nl));
            }
            out.sourceCells.push_back(std::move(nc));
        }
    }

    std::vector<std::vector<std::vector<std::string>>> cellStarts;
    if (out.hasSourceCells) {
        cellStarts.resize(out.sourceCells.size());
        for (size_t i = 0; i < out.sourceCells.size(); ++i) {
            cellStarts[i].resize(out.sourceCells[i].loops.size());
            for (size_t j = 0; j < out.sourceCells[i].loops.size(); ++j) {
                cellStarts[i][j].reserve(out.sourceCells[i].loops[j].size());
                for (const auto& r : out.sourceCells[i].loops[j]) {
                    const auto& s = out.segments.at(r.edge);
                    cellStarts[i][j].push_back(r.reversed ? s.b : s.a);
                }
            }
        }
    }

    out.cleanup();

    for (const auto& seqId : joinSeqOrder) {
        const auto& extra = joins.at(seqId);
        std::vector<std::string> ids;
        for (const auto& q : data.sequences) {
            if (q.id == seqId) {
                for (const auto& s : q.segments) {
                    if (out.segments.contains(s)) ids.push_back(s);
                }
                break;
            }
        }
        ids.insert(ids.end(), extra.begin(), extra.end());
        if (ids.size() > 1u) {
            std::string reason;
            if (!out.setSegmentsAsSequence(ids, &reason)) {
                if (outError) *outError = "Bevel sequence: " + reason;
                return false;
            }
        }
    }

    out.coalesceNonbranchedComponents();
    out.cleanup();

    if (out.hasSourceCells) {
        for (size_t i = 0; i < out.sourceCells.size(); ++i) {
            for (size_t j = 0; j < out.sourceCells[i].loops.size(); ++j) {
                for (size_t k = 0; k < out.sourceCells[i].loops[j].size(); ++k) {
                    auto& r = out.sourceCells[i].loops[j][k];
                    r.reversed = (out.segments.at(r.edge).a != cellStarts[i][j][k]);
                }
            }
        }
    }

    // Restore loose vertices (not used by any input segment and not beveled).
    std::unordered_set<std::string> inputUsedVerts;
    for (const auto& sid : data.segOrder) {
        const auto& s = data.segments.at(sid);
        inputUsedVerts.insert(s.a);
        inputUsedVerts.insert(s.b);
    }
    for (const auto& vid : data.vertOrder) {
        if (!chosenSet.contains(vid) && !inputUsedVerts.contains(vid)) {
            out.setVertex(vid, data.vertices.at(vid));
            auto itFh = data.freeHandles.find(vid);
            if (itFh != data.freeHandles.end()) out.freeHandles[vid] = itFh->second;
        }
    }

    outResult.data = fromDynCage(out);
    std::unordered_set<std::string> reqVerts(args.vertices.begin(), args.vertices.end());
    for (const auto& v : outResult.data.vertices) {
        if (!data.vertices.contains(v.id) || reqVerts.contains(v.id)) {
            outResult.selection.push_back(v.id);
        }
    }
    outResult.report.curve = true;
    outResult.report.amount = radius;
    outResult.report.vertices = static_cast<u32>(outResult.data.vertices.size());
    return true;
}

// =============================================================================
// Part 2: 3D Spline Cage Edge Bevel (prepareEdgeBevel + applyEdgeBevel + finish)
// =============================================================================

struct EbEdge {
    std::string id;
    std::string a;
    std::string b;
    std::array<Vec3d, 4> cp{};
    std::array<Vec3d, 4> canonical{};
    bool profile = false;
    bool boundary = false;
    std::optional<f64> approxAngle;
    std::string source;
};

struct EbLoopRef {
    std::string edge;
    bool reversed = false;
};

struct EbFace {
    std::string id;
    std::string kind = "source";
    std::string planarGroup;
    bool hole = false;
    std::string source;
    std::string sourceFace;
    std::vector<std::string> vertices;
    std::vector<std::string> edges;
    std::vector<EbLoopRef>   loop;
};

static std::array<Vec3d, 4> edgeBevelProfile(Vec3d a, Vec3d b, Vec3d center, bool round) {
    if (!round) return {a, a, b, b};
    const Vec3d u = norm3(center - a);
    const Vec3d v = norm3(center - b);
    const f64 turn = std::acos(std::clamp(-dot(u, v), -1.0, 1.0));
    const f64 c4 = std::cos(turn * 0.25);
    const f64 h = dist3(a, b) / (3.0 * c4 * c4);
    return {a, a + u * std::min(h, dist3(a, center) * 0.95), b + v * std::min(h, dist3(b, center) * 0.95), b};
}

bool runEdgeBevel(const SplineCageData& input,
                  const BevelArgs& args,
                  BevelResult& outResult,
                  std::string* outError) {
    auto fail = [&](const char* msg) -> bool {
        if (outError) *outError = msg;
        return false;
    };

    const DynCage srcCage = toDynCage(input);

    // 1. bevelSource(data)
    std::vector<std::string> srcVertOrder = srcCage.vertOrder;
    std::unordered_map<std::string, Vec3d> srcVerts = srcCage.vertices;
    std::vector<std::string> srcEdgeOrder = srcCage.segOrder;
    std::unordered_map<std::string, EbEdge> srcEdges;
    for (const auto& sid : srcCage.segOrder) {
        const auto& s = srcCage.segments.at(sid);
        EbEdge e{};
        e.id = s.id;
        e.a = s.a;
        e.b = s.b;
        e.cp = srcCage.segPoints(sid);
        e.boundary = s.boundary;
        e.approxAngle = s.approxAngle;
        srcEdges.emplace(sid, std::move(e));
    }

    std::vector<EbFace> faces;
    if (srcCage.hasSourceCells) {
        for (size_t i = 0; i < srcCage.sourceCells.size(); ++i) {
            const auto& cell = srcCage.sourceCells[i];
            for (size_t li = 0; li < cell.loops.size(); ++li) {
                const auto& loop = cell.loops[li];
                EbFace f{};
                f.id = "cell:" + std::to_string(i) + ":" + std::to_string(li);
                if (cell.loops.size() > 1u) {
                    f.planarGroup = "cell:" + std::to_string(i);
                    f.hole = li > 0u;
                }
                for (const auto& r : loop) {
                    const auto& e = srcEdges.at(r.edge);
                    f.vertices.push_back(r.reversed ? e.b : e.a);
                    f.edges.push_back(r.edge);
                }
                faces.push_back(std::move(f));
            }
        }
    } else {
        cage_resolver::ResolveResult resolved{};
        cage_resolver::ResolveOptions rOpts{};
        std::string rErr;
        if (!cage_resolver::resolveCage(input, rOpts, resolved, &rErr)) {
            if (outError) *outError = rErr.empty() ? "Bevel: failed to resolve surface cells" : rErr;
            return false;
        }
        for (size_t i = 0; i < resolved.fills.size(); ++i) {
            const auto& cell = resolved.fills[i];
            for (size_t li = 0; li < cell.loops.size(); ++li) {
                const auto& loop = cell.loops[li];
                EbFace f{};
                f.id = "cell:" + std::to_string(i) + ":" + std::to_string(li);
                if (cell.loops.size() > 1u) {
                    f.planarGroup = "cell:" + std::to_string(i);
                    f.hole = li > 0u;
                }
                for (const auto& r : loop) {
                    const std::string& eid = input.segments[r.edge].id;
                    const auto& e = srcEdges.at(eid);
                    f.vertices.push_back(r.reversed ? e.b : e.a);
                    f.edges.push_back(eid);
                }
                faces.push_back(std::move(f));
            }
        }
    }

    // 2. prepareEdgeBevel(source, selected)
    std::vector<std::string> chosenOrder;
    std::unordered_set<std::string> chosen;
    const auto& selList = !args.edges.empty() ? args.edges : srcEdgeOrder;
    for (const auto& id : selList) {
        if (!srcEdges.contains(id)) return fail("Bevel: unknown selected edge");
        if (chosen.insert(id).second) chosenOrder.push_back(id);
    }
    if (chosen.empty()) return fail("Bevel: select edges first");

    for (const auto& f : faces) {
        if (f.vertices.size() < 3u) {
            for (const auto& id : f.edges) {
                if (chosen.contains(id)) return fail("Bevel: subdivide a two-edge surface cell before beveling it");
            }
        }
    }

    std::unordered_map<std::string, ArcTable> arcs;
    std::unordered_set<std::string> usedVertices;
    std::unordered_map<std::string, u32> degree;
    std::unordered_map<std::string, u32> selectedDegree;
    std::unordered_map<std::string, std::vector<std::string>> vertexEdges;

    for (const auto& eid : srcEdgeOrder) {
        const auto& e = srcEdges.at(eid);
        usedVertices.insert(e.a);
        usedVertices.insert(e.b);
        for (const auto& v : {e.a, e.b}) {
            ++degree[v];
            if (chosen.contains(e.id)) ++selectedDegree[v];
            vertexEdges[v].push_back(e.id);
        }
        arcs.emplace(e.id, ArcTable::buildForEdgeBevel(e.cp));
    }

    struct RawInc { size_t fi; std::string from; };
    std::unordered_map<std::string, std::vector<RawInc>> rawInc;
    for (size_t fi = 0; fi < faces.size(); ++fi) {
        const auto& f = faces[fi];
        for (size_t i = 0; i < f.edges.size(); ++i) {
            if (!srcEdges.contains(f.edges[i])) return fail("Bevel: missing face edge");
            rawInc[f.edges[i]].push_back({fi, f.vertices[i]});
        }
    }

    std::vector<std::string> touchOrder;
    std::unordered_set<std::string> touch;
    for (const auto& id : chosenOrder) {
        auto it = rawInc.find(id);
        if (it == rawInc.end() || it->second.empty()) return fail("Bevel: the selected edge must belong to a surface cell");
        if (it->second.size() > 2u) return fail("Bevel: an edge shared by more than two faces is not supported");
        const auto& e = srcEdges.at(id);
        if (touch.insert(e.a).second) touchOrder.push_back(e.a);
        if (touch.insert(e.b).second) touchOrder.push_back(e.b);
    }

    auto faceNormal = [&](const EbFace& f) -> Vec3d {
        std::vector<Vec3d> pts;
        pts.reserve(f.vertices.size());
        for (const auto& v : f.vertices) pts.push_back(srcVerts.at(v));
        Vec3d n{0.0, 0.0, 0.0};
        for (size_t i = 0; i < pts.size(); ++i) {
            n = n + cross(pts[i] - pts[0], pts[(i + 1u) % pts.size()] - pts[0]);
        }
        if (length(n) < 1e-12) {
            pts.clear();
            for (size_t i = 0; i < f.edges.size(); ++i) {
                const auto& e = srcEdges.at(f.edges[i]);
                const auto cp = (e.a == f.vertices[i]) ? e.cp : reverseCp(e.cp);
                pts.push_back(cp[0]);
                pts.push_back(cp[1]);
                pts.push_back(cp[2]);
            }
            n = {0.0, 0.0, 0.0};
            for (size_t i = 0; i < pts.size(); ++i) {
                n = n + cross(pts[i] - pts[0], pts[(i + 1u) % pts.size()] - pts[0]);
            }
        }
        return f.hole ? (n * -1.0) : n;
    };

    std::vector<Vec3d> normals(faces.size());
    std::vector<std::string> planeGroupOrder;
    std::unordered_map<std::string, std::vector<size_t>> planeGroups;
    for (size_t i = 0; i < faces.size(); ++i) {
        normals[i] = faceNormal(faces[i]);
        if (!faces[i].planarGroup.empty()) {
            if (!planeGroups.contains(faces[i].planarGroup)) planeGroupOrder.push_back(faces[i].planarGroup);
            planeGroups[faces[i].planarGroup].push_back(i);
        }
    }

    std::vector<int> signs(faces.size(), 0);
    for (size_t seed = 0; seed < faces.size(); ++seed) {
        if (signs[seed] != 0) continue;
        signs[seed] = 1;
        std::vector<size_t> queue = {seed};
        for (size_t qi = 0; qi < queue.size(); ++qi) {
            const size_t fi = queue[qi];
            const auto& f = faces[fi];
            if (!f.planarGroup.empty()) {
                for (size_t other : planeGroups[f.planarGroup]) {
                    if (other == fi) continue;
                    const int sign = signs[fi] * (dot(normals[fi], normals[other]) < 0.0 ? -1 : 1);
                    if (signs[other] != 0) {
                        if (signs[other] != sign) return fail("Bevel: inconsistent planar hole orientation");
                    } else {
                        signs[other] = sign;
                        queue.push_back(other);
                    }
                }
            }
            for (const auto& id : f.edges) {
                const auto& inc = rawInc[id];
                if (inc.size() != 2u) continue;
                const RawInc* own = nullptr;
                const RawInc* other = nullptr;
                for (const auto& x : inc) {
                    if (x.fi == fi && !own) own = &x;
                    else if (x.fi != fi && !other) other = &x;
                }
                if (!own || !other) return fail("Bevel: repeated face edge");
                const int sign = signs[fi] * (own->from == other->from ? -1 : 1);
                if (signs[other->fi] != 0) {
                    if (signs[other->fi] != sign) return fail("Bevel: non-orientable surface");
                } else {
                    signs[other->fi] = sign;
                    queue.push_back(other->fi);
                }
            }
        }
    }
    for (size_t i = 0; i < faces.size(); ++i) {
        if (signs[i] < 0) {
            std::reverse(faces[i].vertices.begin() + 1, faces[i].vertices.end());
            std::reverse(faces[i].edges.begin(), faces[i].edges.end());
        }
    }

    auto evKey = [](const std::string& eId, const std::string& vId) { return eId + "\x1f" + vId; };
    auto rayAt = [&](const EbEdge& e, const std::string& v) -> Vec3d {
        return robustCubicTangent(e.a == v ? e.cp : reverseCp(e.cp), 0.0);
    };

    f64 scale = std::numeric_limits<f64>::infinity();
    for (const auto& id : chosenOrder) scale = std::min(scale, arcs.at(id).total);

    struct Constraint {
        std::vector<std::pair<std::string, f64>> terms;
        f64 distance = 0.0;
    };
    std::vector<Constraint> constraints;
    auto constrain = [&](const std::vector<std::pair<std::string, f64>>& terms, f64 distance) {
        std::vector<std::string> order;
        std::unordered_map<std::string, f64> sum;
        for (const auto& [v, rate] : terms) {
            if (!touch.contains(v)) continue;
            if (!sum.contains(v)) order.push_back(v);
            sum[v] += rate;
        }
        std::vector<std::pair<std::string, f64>> entries;
        bool anyPos = false;
        for (const auto& v : order) {
            const f64 r = sum[v];
            if (std::abs(r) > 1e-10) {
                entries.emplace_back(v, r);
                if (r > 0.0) anyPos = true;
            }
        }
        if (anyPos && distance > 0.0) constraints.push_back({std::move(entries), distance});
    };

    struct Corner {
        std::string v;
        std::string prev;
        std::string next;
        bool A = false;
        bool B = false;
        bool hasDelta = false;
        Vec3d delta{};
        bool hasAlong = false;
        f64  along = 0.0;
        bool hasJoin = false;
        std::array<Vec3d, 2> join{};
        bool terminal = false;
    };
    struct IncRef { size_t fi; size_t i; std::string from; std::string to; };

    std::unordered_map<std::string, f64> cuts;
    std::vector<std::vector<Corner>> corners(faces.size());
    std::unordered_map<std::string, std::vector<IncRef>> incidence;

    for (size_t fi = 0; fi < faces.size(); ++fi) {
        const auto& f = faces[fi];
        const Vec3d normal = faceNormal(f);
        const size_t fn = f.vertices.size();
        corners[fi].resize(fn);
        for (size_t i = 0; i < fn; ++i) {
            const std::string& v = f.vertices[i];
            const std::string& prev = f.edges[(i + fn - 1u) % fn];
            const std::string& next = f.edges[i];
            const bool A = chosen.contains(prev);
            const bool B = chosen.contains(next);
            Corner c{};
            c.v = v; c.prev = prev; c.next = next; c.A = A; c.B = B;
            if (A || B) {
                const Vec3d a = rayAt(srcEdges.at(prev), v);
                const Vec3d b = rayAt(srcEdges.at(next), v);
                const f64 s = length(cross(a, b));
                const f64 cosv = dot(a, b);
                if (A && B) {
                    if (s < 1e-7 && cosv < 0.0) {
                        const Vec3d n = norm3(normal);
                        if (length(n) < 0.5) return fail("Bevel: cannot determine a tangent plane");
                        c.hasDelta = true;
                        c.delta = norm3(cross(n, b));
                    } else if (s < 1e-7) {
                        return fail("Bevel: coincident edge tangents");
                    } else {
                        c.hasAlong = true;
                        c.along = (dot(cross(a, b), normal) > 0.0 ? -1.0 : 1.0) / s;
                        c.hasDelta = true;
                        c.delta = (a + b) * c.along;
                        if (c.along < 0.0) {
                            const Vec3d nu = norm3(normal);
                            c.hasJoin = true;
                            c.join[0] = norm3(cross(nu, a * -1.0));
                            c.join[1] = norm3(cross(nu, b));
                        }
                    }
                } else {
                    if (s < 1e-7 && cosv < 0.0) {
                        c.terminal = true;
                        c.hasDelta = true;
                        c.delta = norm3(cross(norm3(normal), b));
                    } else if (s < 1e-7) {
                        return fail("Bevel: coincident edge tangents");
                    } else if (dot(cross(a, b), normal) > 1e-8 * length(normal)) {
                        c.terminal = true;
                        c.hasDelta = true;
                        c.delta = norm3(cross(norm3(normal), A ? (a * -1.0) : b));
                    } else {
                        const std::string& edge = A ? next : prev;
                        const std::string k = evKey(edge, v);
                        cuts[k] = std::max(cuts[k], 1.0 / s);
                    }
                }
            }
            corners[fi][i] = std::move(c);
        }
        for (size_t i = 0; i < fn; ++i) {
            incidence[f.edges[i]].push_back({fi, i, f.vertices[i], f.vertices[(i + 1u) % fn]});
        }
    }

    std::unordered_set<std::string> terminalVertices;
    for (const auto& row : corners) {
        for (const auto& c : row) if (c.terminal) terminalVertices.insert(c.v);
    }
    for (const auto& id : chosenOrder) {
        const auto& se = srcEdges.at(id);
        for (const auto& v : {se.a, se.b}) {
            if (selectedDegree[v] != 1u || degree[v] < 4u || terminalVertices.contains(v)) continue;
            for (const auto& eid : vertexEdges[v]) {
                if (!chosen.contains(eid) && incidence.contains(eid)) {
                    const std::string k = evKey(eid, v);
                    cuts[k] = std::max(cuts[k], 1.0);
                }
            }
        }
    }

    auto displacement = [&](const Corner& c, bool isPrev) -> Vec3d {
        if (c.hasJoin) return c.join[isPrev ? 0 : 1];
        if (c.hasDelta) return c.delta;
        if (c.A || c.B) {
            const std::string& eid = c.A ? c.next : c.prev;
            auto it = cuts.find(evKey(eid, c.v));
            const f64 rate = (it != cuts.end()) ? it->second : 0.0;
            return rayAt(srcEdges.at(eid), c.v) * rate;
        }
        return {0.0, 0.0, 0.0};
    };

    for (auto& row : corners) {
        for (auto& c : row) {
            if (!c.hasJoin) continue;
            for (int j = 0; j < 2; ++j) {
                const std::string& id = (j == 0) ? c.prev : c.next;
                const Vec3d axis = rayAt(srcEdges.at(id), c.v);
                const f64 at = dot(c.join[j], axis);
                f64 station = at;
                for (const auto& ref : incidence[id]) {
                    const size_t oi = (ref.from == c.v) ? ref.i : ((ref.i + 1u) % corners[ref.fi].size());
                    const Corner& other = corners[ref.fi][oi];
                    if (&other == &c) continue;
                    station = std::max(station, dot(displacement(other, other.prev == id), axis));
                }
                c.join[j] = c.join[j] + axis * (station - at);
            }
        }
    }

    for (const auto& eid : srcEdgeOrder) {
        const auto& e = srcEdges.at(eid);
        const f64 ca = cuts.contains(evKey(e.id, e.a)) ? cuts[evKey(e.id, e.a)] : 0.0;
        const f64 cb = cuts.contains(evKey(e.id, e.b)) ? cuts[evKey(e.id, e.b)] : 0.0;
        constrain({{e.a, ca}, {e.b, cb}}, arcs.at(e.id).total);
    }
    for (const auto& row : corners) {
        for (size_t i = 0; i < row.size(); ++i) {
            const auto& a = row[i];
            const auto& b = row[(i + 1u) % row.size()];
            const auto& e = srcEdges.at(a.next);
            const f64 L = dist3(srcVerts.at(e.a), srcVerts.at(e.b));
            if (!chosen.contains(e.id) || L < 1e-12) continue;
            const Vec3d direction = (srcVerts.at(b.v) - srcVerts.at(a.v)) * (1.0 / L);
            constrain({{a.v, dot(displacement(a, false), direction)},
                       {b.v, -dot(displacement(b, true), direction)}}, L);
        }
    }

    // Planar group contour collision constraints
    for (const auto& gKey : planeGroupOrder) {
        const auto& group = planeGroups[gKey];
        if (group.size() <= 1u) continue;
        struct ContSample { Vec3d p; Vec3d da; Vec3d db; };
        struct ContEdge {
            bool moving = false;
            std::string va, vb;
            std::array<ContSample, 33> samples{};
        };
        std::vector<std::vector<ContEdge>> contours(group.size());
        for (size_t gi = 0; gi < group.size(); ++gi) {
            const size_t fi = group[gi];
            const auto& f = faces[fi];
            contours[gi].resize(f.edges.size());
            for (size_t i = 0; i < f.edges.size(); ++i) {
                const auto& eid = f.edges[i];
                const auto& e = srcEdges.at(eid);
                const auto& a = corners[fi][i];
                const auto& b = corners[fi][(i + 1u) % f.edges.size()];
                const auto cp = (e.a == a.v) ? e.cp : reverseCp(e.cp);
                const bool moving = chosen.contains(eid);
                const Vec3d da = moving ? displacement(a, false) : Vec3d{0.0, 0.0, 0.0};
                const Vec3d db = moving ? displacement(b, true)  : Vec3d{0.0, 0.0, 0.0};
                const Vec3d chord = cp[3] - cp[0];
                const f64 L2 = dot(chord, chord);
                const f64 ra = (L2 != 0.0) ? (-dot(chord, da) / L2) : 0.0;
                const f64 rb = (L2 != 0.0) ? (-dot(chord, db) / L2) : 0.0;
                auto& ce = contours[gi][i];
                ce.moving = moving;
                ce.va = a.v;
                ce.vb = b.v;
                for (int j = 0; j < 33; ++j) {
                    const f64 t = static_cast<f64>(j) / 32.0;
                    const f64 u = 1.0 - t;
                    const f64 B1 = 3.0 * u * u * t;
                    const f64 B2 = 3.0 * u * t * t;
                    const Vec3d H = (cp[1] - cp[0]) * B1 + (cp[2] - cp[3]) * B2;
                    ce.samples[j] = {
                        cubicPoint(cp, t),
                        da * (u * u * u + B1) + H * ra,
                        db * (B2 + t * t * t) + H * rb
                    };
                }
            }
        }
        for (size_t i = 0; i < contours.size(); ++i) {
            for (size_t j = 0; j < contours.size(); ++j) {
                if (i == j) continue;
                for (const auto& a : contours[i]) {
                    if (!a.moving) continue;
                    for (const auto& b : contours[j]) {
                        for (const auto& A : a.samples) {
                            for (int k = 0; k + 1 < 33; ++k) {
                                const auto& B = b.samples[k];
                                const auto& C = b.samples[k + 1];
                                const Vec3d v = C.p - B.p;
                                const f64 L2 = dot(v, v);
                                const f64 t = (L2 != 0.0) ? std::clamp(dot(A.p - B.p, v) / L2, 0.0, 1.0) : 0.0;
                                const Vec3d D = lerp3(B.p, C.p, t) - A.p;
                                const f64 distance = length(D);
                                if (distance < scale * 1e-10) continue;
                                const Vec3d N = D * (1.0 / distance);
                                constrain({
                                    {a.va,  dot(A.da, N)},
                                    {a.vb,  dot(A.db, N)},
                                    {b.va, -dot(lerp3(B.da, C.da, t), N)},
                                    {b.vb, -dot(lerp3(B.db, C.db, t), N)}
                                }, distance);
                            }
                        }
                    }
                }
            }
        }
    }

    if (!std::isfinite(scale) || !(scale > 0.0)) return fail("Bevel: degenerate selected edges");

    struct FrontPt { std::string v; Vec3d p; Vec3d d; };
    struct FaceFront { Vec3d normal; std::vector<FrontPt> points; };
    std::vector<FaceFront> faceFronts;
    faceFronts.reserve(faces.size());
    for (size_t fi = 0; fi < faces.size(); ++fi) {
        FaceFront ff{};
        ff.normal = norm3(faceNormal(faces[fi]));
        for (const auto& c : corners[fi]) {
            auto cutDelta = [&](const std::string& eid) -> Vec3d {
                auto it = cuts.find(evKey(eid, c.v));
                const f64 rate = (it != cuts.end()) ? it->second : 0.0;
                return rayAt(srcEdges.at(eid), c.v) * rate;
            };
            std::vector<Vec3d> vecs;
            if (c.hasJoin) { vecs = {c.join[0], c.join[1]}; }
            else if (c.terminal) {
                vecs = c.A ? std::vector<Vec3d>{c.delta, cutDelta(c.next)}
                           : std::vector<Vec3d>{cutDelta(c.prev), c.delta};
            } else if (c.A && c.B) {
                vecs = {c.delta};
            } else if (c.A || c.B) {
                vecs = {cutDelta(c.A ? c.next : c.prev)};
            } else {
                vecs = {cutDelta(c.prev), cutDelta(c.next)};
            }
            for (size_t vi = 0; vi < vecs.size(); ++vi) {
                if (vi == 0 || dist3(vecs[vi], vecs[vi - 1]) > 1e-10) {
                    ff.points.push_back({c.v, srcVerts.at(c.v), vecs[vi]});
                }
            }
        }
        faceFronts.push_back(std::move(ff));
    }

    std::unordered_map<std::string, f64> widths;
    std::unordered_set<std::string> active = touch;
    f64 time = 0.0;
    while (!active.empty()) {
        f64 next = std::numeric_limits<f64>::infinity();
        std::vector<std::vector<std::pair<std::string, f64>>> contacts;
        for (const auto& q : constraints) {
            f64 rate = 0.0, fixed = 0.0;
            for (const auto& [v, r] : q.terms) {
                if (active.contains(v)) rate += r;
                else fixed += r * widths[v];
            }
            if (rate <= 1e-10) continue;
            const f64 at = std::max(time, (q.distance - fixed) / rate);
            const f64 eps = 1e-9 * std::max(scale, at);
            if (at < next - eps) { next = at; contacts = {q.terms}; }
            else if (std::abs(at - next) <= eps) contacts.push_back(q.terms);
        }

        for (const auto& face : faceFronts) {
            const size_t n = face.points.size();
            std::vector<FrontPt> pts(n);
            for (size_t i = 0; i < n; ++i) {
                const auto& q = face.points[i];
                const bool act = active.contains(q.v);
                pts[i] = {q.v, act ? q.p : (q.p + q.d * widths[q.v]), act ? q.d : Vec3d{0.0, 0.0, 0.0}};
            }
            for (size_t i = 0; i < n; ++i) {
                for (size_t j = 0; j < n; ++j) {
                    const size_t k = (j + 1u) % n;
                    if (i == j || i == k) continue;
                    const auto& X = pts[i];
                    const auto& A = pts[j];
                    const auto& B = pts[k];
                    if (!active.contains(X.v) && !active.contains(A.v) && !active.contains(B.v)) continue;
                    const Vec3d U = B.p - A.p;
                    const Vec3d V = X.p - A.p;
                    const Vec3d du = B.d - A.d;
                    const Vec3d dv = X.d - A.d;
                    const f64 a = dot(cross(du, dv), face.normal);
                    const f64 b = dot(cross(du, V) + cross(U, dv), face.normal);
                    const f64 cc = dot(cross(U, V), face.normal);
                    f64 roots[2];
                    int nRoots = 0;
                    if (std::abs(a) > 1e-12) {
                        f64 D = b * b - 4.0 * a * cc;
                        if (std::abs(D) <= 1e-12 * (b * b + std::abs(4.0 * a * cc))) D = 0.0;
                        if (D >= 0.0) {
                            const f64 qv = -0.5 * (b + (b < 0.0 ? -1.0 : 1.0) * std::sqrt(D));
                            if (qv != 0.0) {
                                roots[nRoots++] = qv / a;
                                roots[nRoots++] = cc / qv;
                            } else {
                                roots[nRoots++] = -b / (2.0 * a);
                            }
                        }
                    } else if (std::abs(b) > 1e-12) {
                        roots[nRoots++] = -cc / b;
                    }
                    const f64 eps = scale * 1e-9;
                    for (int ri = 0; ri < nRoots; ++ri) {
                        const f64 at = roots[ri];
                        if (!(at > eps) || at < time - eps || at > next + eps) continue;
                        const Vec3d P = X.p + X.d * at;
                        const Vec3d Q = A.p + A.d * at;
                        const Vec3d R = B.p + B.d * at;
                        const Vec3d D = R - Q;
                        const f64 L2 = dot(D, D);
                        const f64 t = (L2 != 0.0) ? (dot(P - Q, D) / L2) : -1.0;
                        if (t < -1e-8 || t > 1.0 + 1e-8 || length(cross(P - Q, D)) > std::max(eps * std::sqrt(L2), 1e-8)) continue;
                        std::vector<std::string> owners;
                        if (t <= 1e-8) owners = {X.v, A.v};
                        else if (t >= 1.0 - 1e-8) owners = {X.v, B.v};
                        else owners = {X.v, A.v, B.v};
                        std::vector<std::pair<std::string, f64>> evTerms;
                        std::unordered_set<std::string> seenO;
                        for (const auto& ov : owners) {
                            if (active.contains(ov) && seenO.insert(ov).second) evTerms.emplace_back(ov, 1.0);
                        }
                        if (evTerms.empty()) continue;
                        if (at < next - eps) { next = std::max(time, at); contacts = {std::move(evTerms)}; }
                        else contacts.push_back(std::move(evTerms));
                    }
                }
            }
        }
        if (!std::isfinite(next)) {
            for (const auto& v : active) widths[v] = std::numeric_limits<f64>::infinity();
            break;
        }
        time = next;
        std::unordered_set<std::string> stops;
        for (const auto& q : contacts) {
            for (const auto& [v, r] : q) {
                if (r > 1e-10 && active.contains(v)) stops.insert(v);
            }
        }
        if (stops.empty()) break;
        for (const auto& v : stops) { widths[v] = time; active.erase(v); }
    }

    f64 maxArc = scale;
    for (const auto& [_, a] : arcs) maxArc = std::max(maxArc, a.total);
    const f64 fallback = maxArc * 64.0;
    f64 limit = 0.0;
    f64 firstContact = std::numeric_limits<f64>::infinity();
    for (const auto& v : touchOrder) {
        const f64 w = widths.contains(v) ? widths[v] : std::numeric_limits<f64>::infinity();
        if (std::isfinite(w)) firstContact = std::min(firstContact, w);
        limit = std::max(limit, std::isfinite(w) ? w : fallback);
    }

    // 3. applyEdgeBevel(prepared, size, { round })
    const f64 amount = std::min(limit, std::max(0.0, std::isfinite(args.size) ? args.size : 0.0));
    std::vector<std::string> outVOrder;
    std::unordered_map<std::string, Vec3d> V;
    std::vector<std::string> outEOrder;
    std::unordered_map<std::string, EbEdge> E;
    std::vector<EbFace> F;
    std::vector<std::string> generatedEdges;

    if (amount == 0.0) {
        outVOrder = srcVertOrder;
        V = srcVerts;
        outEOrder = srcEdgeOrder;
        E = srcEdges;
        F = faces;
    } else {
        auto widthOf = [&](const std::string& v) -> f64 {
            auto it = widths.find(v);
            return (it != widths.end()) ? std::min(amount, it->second) : amount;
        };
        const f64 eps = scale * 1e-8;

        // Union-find body grouping
        std::unordered_map<std::string, std::string> ufParent;
        for (const auto& v : srcVertOrder) ufParent[v] = v;
        auto ufRoot = [&](const std::string& vIn) -> std::string {
            std::string v = vIn;
            while (ufParent[v] != v) {
                ufParent[v] = ufParent[ufParent[v]];
                v = ufParent[v];
            }
            return v;
        };
        for (const auto& eid : srcEdgeOrder) {
            const auto& e = srcEdges.at(eid);
            ufParent[ufRoot(e.a)] = ufRoot(e.b);
        }
        std::unordered_map<std::string, std::string> pgFirst;
        for (const auto& f : faces) {
            if (!f.planarGroup.empty() && !f.vertices.empty()) {
                auto it = pgFirst.find(f.planarGroup);
                if (it != pgFirst.end()) ufParent[ufRoot(f.vertices[0])] = ufRoot(it->second);
                else pgFirst.emplace(f.planarGroup, f.vertices[0]);
            }
        }

        struct BucketEntry { std::string id; Vec3d p; };
        std::unordered_map<std::string, std::string> vertexBodies;
        std::unordered_map<std::string, std::vector<BucketEntry>> buckets;
        auto cellCoords = [&](Vec3d p) -> std::array<i64, 3> {
            return {static_cast<i64>(std::floor(p.x / eps)),
                    static_cast<i64>(std::floor(p.y / eps)),
                    static_cast<i64>(std::floor(p.z / eps))};
        };
        auto bucketKey = [](const std::string& body, i64 x, i64 y, i64 z) -> std::string {
            return body + ":" + std::to_string(x) + ":" + std::to_string(y) + ":" + std::to_string(z);
        };
        auto regVert = [&](const std::string& id, Vec3d p, const std::string& body) {
            vertexBodies[id] = body;
            const auto k = cellCoords(p);
            buckets[bucketKey(body, k[0], k[1], k[2])].push_back({id, p});
        };
        for (const auto& v : srcVertOrder) regVert(v, srcVerts.at(v), ufRoot(v));

        auto putV = [&](const std::string& id, Vec3d p) {
            if (!V.contains(id)) outVOrder.push_back(id);
            V[id] = p;
        };
        auto originalV = [&](const std::string& v) -> std::string {
            if (!V.contains(v)) putV(v, srcVerts.at(v));
            return v;
        };
        auto nodeV = [&](const std::string& id, Vec3d p, const std::string& owner) -> std::string {
            const std::string body = ufRoot(owner);
            const auto k = cellCoords(p);
            for (i64 dx = -1; dx <= 1; ++dx)
                for (i64 dy = -1; dy <= 1; ++dy)
                    for (i64 dz = -1; dz <= 1; ++dz) {
                        auto it = buckets.find(bucketKey(body, k[0] + dx, k[1] + dy, k[2] + dz));
                        if (it == buckets.end()) continue;
                        for (const auto& q : it->second) {
                            if (dist3(q.p, p) <= eps) {
                                if (!V.contains(q.id)) putV(q.id, q.p);
                                return q.id;
                            }
                        }
                    }
            putV(id, p);
            regVert(id, p, body);
            return id;
        };

        std::unordered_map<std::string, std::string> cutNodes;
        auto cutV = [&](const std::string& id, const std::string& v) -> std::string {
            const std::string k = evKey(id, v);
            auto itR = cuts.find(k);
            if (itR == cuts.end() || itR->second == 0.0) return originalV(v);
            auto itC = cutNodes.find(k);
            if (itC != cutNodes.end()) return itC->second;
            const auto& e = srcEdges.at(id);
            const auto& arc = arcs.at(id);
            const f64 d = itR->second * widthOf(v);
            const f64 t = arc.parameter(e.a == v ? d : (arc.total - d));
            const std::string n = nodeV("bevel:cut:" + k, cubicPoint(e.cp, t), v);
            cutNodes.emplace(k, n);
            return n;
        };

        std::unordered_map<std::string, std::vector<std::string>> edgeRegistry;
        u32 serial = 0;
        auto addEdge = [&](const std::string& a,
                           const std::string& b,
                           const std::array<Vec3d, 4>* cpPtr,
                           bool isProfile,
                           bool isBoundary,
                           std::optional<f64> approxAngle,
                           const std::string& keepId,
                           const std::string& sourceId) -> std::string {
            if (a == b) return {};
            const std::array<Vec3d, 4> cp = cpPtr ? *cpPtr : std::array<Vec3d, 4>{V.at(a), V.at(a), V.at(b), V.at(b)};
            const bool forward = a < b;
            const auto canonical = forward ? cp : reverseCp(cp);
            const std::string k = forward ? (a + "\x1f" + b) : (b + "\x1f" + a);
            auto itReg = edgeRegistry.find(k);
            if (itReg != edgeRegistry.end()) {
                for (const auto& eid : itReg->second) {
                    auto itE = E.find(eid);
                    if (itE == E.end()) continue;
                    bool same = true;
                    for (int i = 0; i < 4; ++i) {
                        if (dist3(itE->second.canonical[i], canonical[i]) >= scale * 1e-10) { same = false; break; }
                    }
                    if (same) {
                        if (isProfile) itE->second.profile = true;
                        if (approxAngle.has_value() && (!itE->second.approxAngle.has_value() || *approxAngle < *itE->second.approxAngle)) {
                            itE->second.approxAngle = approxAngle;
                        }
                        return eid;
                    }
                }
            }
            const bool useKeep = !keepId.empty() && !E.contains(keepId);
            const std::string id = useKeep ? keepId : ("bevel:e" + std::to_string(serial++));
            EbEdge e{};
            e.id = id; e.a = a; e.b = b; e.cp = cp; e.canonical = canonical;
            e.profile = isProfile; e.boundary = isBoundary; e.approxAngle = approxAngle; e.source = sourceId;
            outEOrder.push_back(id);
            E.emplace(id, std::move(e));
            edgeRegistry[k].push_back(id);
            if (keepId.empty()) generatedEdges.push_back(id);
            return id;
        };

        auto makeRef = [&](const std::string& id, const std::string& from) -> EbLoopRef {
            return {id, E.at(id).a != from};
        };
        auto revRef = [](const EbLoopRef& r) -> EbLoopRef { return {r.edge, !r.reversed}; };
        auto refStart = [&](const EbLoopRef& r) -> const std::string& {
            const auto& e = E.at(r.edge);
            return r.reversed ? e.b : e.a;
        };
        auto refEnd = [&](const EbLoopRef& r) -> const std::string& {
            const auto& e = E.at(r.edge);
            return r.reversed ? e.a : e.b;
        };

        std::vector<std::string> capOrder;
        std::unordered_map<std::string, std::vector<EbLoopRef>> caps;
        auto addCapEdge = [&](const std::string& v, const EbLoopRef& r) {
            if (r.edge.empty()) return;
            if (!caps.contains(v)) capOrder.push_back(v);
            caps[v].push_back(revRef(r));
        };

        auto addFaceRaw = [&](const std::vector<EbLoopRef>& rawLoop, EbFace meta) {
            std::vector<EbLoopRef> loop;
            for (const auto& r : rawLoop) if (!r.edge.empty()) loop.push_back(r);
            if (loop.size() < 2u) return;
            if (meta.id.empty()) meta.id = "bevel:f" + std::to_string(serial++);
            meta.vertices.clear();
            meta.edges.clear();
            for (const auto& r : loop) {
                meta.vertices.push_back(refStart(r));
                meta.edges.push_back(r.edge);
            }
            meta.loop = std::move(loop);
            F.push_back(std::move(meta));
        };

        // Corner paths per face
        std::vector<std::vector<std::vector<std::string>>> paths(faces.size());
        for (size_t fi = 0; fi < faces.size(); ++fi) {
            const auto& row = corners[fi];
            paths[fi].resize(row.size());
            for (size_t i = 0; i < row.size(); ++i) {
                const auto& c = row[i];
                if (c.terminal) {
                    const Vec3d p = srcVerts.at(c.v) + c.delta * widthOf(c.v);
                    const std::string n = nodeV("bevel:corner:" + std::to_string(fi) + ":" + std::to_string(i), p, c.v);
                    const std::string shared = cutV(c.A ? c.next : c.prev, c.v);
                    paths[fi][i] = c.A ? std::vector<std::string>{n, shared} : std::vector<std::string>{shared, n};
                } else if (c.A && c.B) {
                    if (c.hasJoin) {
                        for (int j = 0; j < 2; ++j) {
                            const Vec3d p = srcVerts.at(c.v) + c.join[j] * widthOf(c.v);
                            paths[fi][i].push_back(nodeV("bevel:corner:" + std::to_string(fi) + ":" + std::to_string(i) + ":" + std::to_string(j), p, c.v));
                        }
                    } else {
                        Vec3d p = srcVerts.at(c.v) + c.delta * widthOf(c.v);
                        if (c.hasAlong && c.along > 0.0) {
                            auto atEdge = [&](const std::string& eid) -> Vec3d {
                                const auto& e = srcEdges.at(eid);
                                const auto& A = arcs.at(eid);
                                const f64 d = c.along * widthOf(c.v);
                                return cubicPoint(e.cp, A.parameter(e.a == c.v ? d : (A.total - d)));
                            };
                            p = atEdge(c.prev) + atEdge(c.next) - srcVerts.at(c.v);
                        }
                        paths[fi][i] = {nodeV("bevel:corner:" + std::to_string(fi) + ":" + std::to_string(i), p, c.v)};
                    }
                } else if (c.A || c.B) {
                    paths[fi][i] = {cutV(c.A ? c.next : c.prev, c.v)};
                } else {
                    const std::string c0 = cutV(c.prev, c.v);
                    const std::string c1 = cutV(c.next, c.v);
                    if (c0 == c1) paths[fi][i] = {c0};
                    else paths[fi][i] = {c0, c1};
                }
            }
        }

        struct Rail { std::string a, b, id; };
        std::unordered_map<std::string, Rail> rails;
        auto railKey = [](size_t fi, size_t i) { return std::to_string(fi) + ":" + std::to_string(i); };

        for (size_t fi = 0; fi < faces.size(); ++fi) {
            const auto& f = faces[fi];
            std::vector<EbLoopRef> loop;
            const size_t fn = f.vertices.size();
            for (size_t i = 0; i < fn; ++i) {
                const auto& path = paths[fi][i];
                const std::string& v = f.vertices[i];
                for (size_t j = 0; j + 1u < path.size(); ++j) {
                    const std::string& a = path[j];
                    const std::string& b = path[j + 1u];
                    const Vec3d center = corners[fi][i].hasJoin
                        ? (srcVerts.at(v) + corners[fi][i].delta * widthOf(v))
                        : srcVerts.at(v);
                    const auto prof = edgeBevelProfile(V.at(a), V.at(b), center, args.round);
                    const std::string id = addEdge(a, b, &prof, true, false, std::nullopt, {}, {});
                    if (!id.empty()) {
                        const EbLoopRef r = makeRef(id, a);
                        loop.push_back(r);
                        addCapEdge(v, r);
                    }
                }
                const size_t ni = (i + 1u) % fn;
                const std::string& a = path.back();
                const std::string& b = paths[fi][ni].front();
                const auto& s = srcEdges.at(f.edges[i]);
                std::array<Vec3d, 4> cp{};
                bool boundary = s.boundary;
                std::string keepId;
                if (chosen.contains(s.id)) {
                    boundary = false;
                    const bool forward = (s.a == v);
                    const auto old = forward ? s.cp : reverseCp(s.cp);
                    const auto& arc = arcs.at(s.id);
                    const f64 da = std::max(0.0, dot(V.at(a) - old[0], robustCubicTangent(old, 0.0)));
                    const f64 db = std::max(0.0, -dot(V.at(b) - old[3], robustCubicTangent(old, 1.0)));
                    const f64 t0 = arc.parameter(forward ? da : db);
                    const f64 t1 = arc.parameter(arc.total - (forward ? db : da));
                    auto trim = cubicSubsegment(s.cp, t0, t1);
                    if (!forward) trim = reverseCp(trim);
                    const f64 ratio = dist3(V.at(a), V.at(b)) / std::max(dist3(trim[0], trim[3]), scale * 1e-12);
                    if (splineHandlesDescribeLine(old[0], old[3], old[1] - old[0], old[2] - old[3])) {
                        cp = {V.at(a), V.at(a), V.at(b), V.at(b)};
                    } else {
                        cp = {V.at(a), V.at(a) + (trim[1] - trim[0]) * ratio, V.at(b) + (trim[2] - trim[3]) * ratio, V.at(b)};
                    }
                } else {
                    const auto& arc = arcs.at(s.id);
                    const f64 da = (cuts.contains(evKey(s.id, s.a)) ? cuts[evKey(s.id, s.a)] : 0.0) * widthOf(s.a);
                    const f64 db = (cuts.contains(evKey(s.id, s.b)) ? cuts[evKey(s.id, s.b)] : 0.0) * widthOf(s.b);
                    cp = cubicSubsegment(s.cp, arc.parameter(da), arc.parameter(arc.total - db));
                    if (s.a != v) cp = reverseCp(cp);
                    keepId = s.id;
                    if (splineHandlesDescribeLine(s.cp[0], s.cp[3], s.cp[1] - s.cp[0], s.cp[2] - s.cp[3])) {
                        cp = {V.at(a), V.at(a), V.at(b), V.at(b)};
                    }
                }
                const std::string id = addEdge(a, b, &cp, false, boundary, s.approxAngle, keepId, s.id);
                if (!id.empty()) loop.push_back(makeRef(id, a));
                if (chosen.contains(s.id)) rails[railKey(fi, i)] = {a, b, id};
            }
            EbFace meta = f;
            meta.kind = "source";
            addFaceRaw(loop, std::move(meta));
        }

        struct ProfileFrame { std::string segId; std::string vertId; };
        std::unordered_map<std::string, ProfileFrame> profileFrames;

        for (const auto& id : chosenOrder) {
            const auto& inc = incidence[id];
            const auto& q = inc[0];
            const auto& s = srcEdges.at(id);
            const Rail A = rails.at(railKey(q.fi, q.i));
            Rail B{};
            if (inc.size() == 2u) {
                const auto& p = inc[1];
                const Rail r = rails.at(railKey(p.fi, p.i));
                B = {r.b, r.a, r.id};
            } else {
                const std::string a = originalV(q.from);
                const std::string b = originalV(q.to);
                const auto cp = (s.a == a) ? s.cp : reverseCp(s.cp);
                const std::string bid = addEdge(a, b, &cp, false, s.boundary, std::nullopt, id, id);
                B = {a, b, bid};
            }
            const auto profX = edgeBevelProfile(V.at(A.a), V.at(B.a), srcVerts.at(q.from), args.round);
            const auto profY = edgeBevelProfile(V.at(B.b), V.at(A.b), srcVerts.at(q.to), args.round);
            const std::string x = addEdge(A.a, B.a, &profX, true, false, s.approxAngle, {}, {});
            const std::string y = addEdge(B.b, A.b, &profY, true, false, s.approxAngle, {}, {});
            if (args.round && inc.size() == 2u) {
                if (!x.empty()) profileFrames[x] = {id, q.from};
                if (!y.empty()) profileFrames[y] = {id, q.to};
            }
            std::vector<EbLoopRef> stripLoop;
            if (!A.id.empty()) stripLoop.push_back(makeRef(A.id, A.b));
            if (!x.empty())    stripLoop.push_back(makeRef(x, A.a));
            if (!B.id.empty()) stripLoop.push_back(makeRef(B.id, B.a));
            if (!y.empty())    stripLoop.push_back(makeRef(y, B.b));
            EbFace sm{};
            sm.kind = "strip";
            sm.source = id;
            addFaceRaw(stripLoop, std::move(sm));
            if (!x.empty()) addCapEdge(q.from, makeRef(x, A.a));
            if (!y.empty()) addCapEdge(q.to, makeRef(y, B.b));
        }

        // Vertex cap loops
        for (const auto& v : capOrder) {
            std::vector<EbLoopRef> pending;
            for (const auto& r : caps[v]) {
                auto it = std::find_if(pending.begin(), pending.end(), [&](const EbLoopRef& q) {
                    return q.edge == r.edge && q.reversed != r.reversed;
                });
                if (it != pending.end()) pending.erase(it);
                else pending.push_back(r);
            }
            std::vector<std::string> outKeys, inKeys;
            std::unordered_map<std::string, int> incoming, outgoing;
            for (const auto& r : pending) {
                const auto& st = refStart(r);
                const auto& en = refEnd(r);
                if (!outgoing.contains(st)) outKeys.push_back(st);
                if (!incoming.contains(en)) inKeys.push_back(en);
                ++outgoing[st];
                ++incoming[en];
            }
            std::vector<std::string> starts, ends;
            for (const auto& x : outKeys) if (outgoing[x] > incoming[x]) starts.push_back(x);
            for (const auto& x : inKeys)  if (incoming[x] > outgoing[x]) ends.push_back(x);
            if (starts.size() == 1u && ends.size() == 1u) {
                const std::string cid = addEdge(ends[0], starts[0], nullptr, false, false, std::nullopt, {}, {});
                if (!cid.empty()) pending.push_back(makeRef(cid, ends[0]));
            }
            while (!pending.empty()) {
                std::vector<EbLoopRef> loop;
                loop.push_back(pending.front());
                pending.erase(pending.begin());
                const std::string first = refStart(loop[0]);
                std::string last = refEnd(loop[0]);
                while (last != first) {
                    auto it = std::find_if(pending.begin(), pending.end(), [&](const EbLoopRef& r) {
                        return refStart(r) == last;
                    });
                    if (it == pending.end()) return fail("Bevel: open vertex junction");
                    EbLoopRef r = *it;
                    pending.erase(it);
                    last = refEnd(r);
                    loop.push_back(std::move(r));
                }
                if (loop.size() == 2u) {
                    const size_t keepIdx = E.at(loop[0].edge).profile ? 0u : (E.at(loop[1].edge).profile ? 1u : 0u);
                    const size_t dropIdx = 1u - keepIdx;
                    const std::string keepId = loop[keepIdx].edge;
                    const std::string dropId = loop[dropIdx].edge;
                    if (keepId != dropId) {
                        for (auto& f : F) {
                            for (size_t i = 0; i < f.edges.size(); ++i) {
                                if (f.edges[i] == dropId) {
                                    f.edges[i] = keepId;
                                    f.loop[i] = makeRef(keepId, f.vertices[i]);
                                }
                            }
                        }
                        E.erase(dropId);
                    }
                } else {
                    EbFace cm{};
                    cm.kind = "cap";
                    cm.source = v;
                    addFaceRaw(loop, std::move(cm));
                }
            }
        }

        if (args.round) {
            std::unordered_set<std::string> capEdges;
            for (const auto& f : F) if (f.kind == "cap") for (const auto& eid : f.edges) capEdges.insert(eid);
            for (const auto& [id, pf] : profileFrames) {
                auto itE = E.find(id);
                if (itE == E.end() || !capEdges.contains(id)) continue;
                auto& e = itE->second;
                const auto& s = srcEdges.at(pf.segId);
                const bool forward = (s.a == pf.vertId);
                const auto old = forward ? s.cp : reverseCp(s.cp);
                const Vec3d axis = robustCubicTangent(old, 0.0);
                const auto& arc = arcs.at(s.id);
                const f64 setback = std::max(0.0, dot(lerp3(e.cp[0], e.cp[3], 0.5) - old[0], axis));
                const Vec3d center = cubicPoint(s.cp, arc.parameter(forward ? setback : (arc.total - setback)));
                e.cp = edgeBevelProfile(e.cp[0], e.cp[3], center, true);
                e.canonical = (e.a < e.b) ? e.cp : reverseCp(e.cp);
            }
        }

        for (const auto& eid : srcEdgeOrder) {
            if (!incidence.contains(eid)) {
                const auto& e = srcEdges.at(eid);
                originalV(e.a);
                originalV(e.b);
                addEdge(e.a, e.b, &e.cp, e.profile, e.boundary, e.approxAngle, e.id, e.source);
            }
        }
        std::unordered_set<std::string> looseVertices;
        for (const auto& v : srcVertOrder) {
            if (!usedVertices.contains(v)) {
                originalV(v);
                looseVertices.insert(v);
            }
        }

        // 4. finishEdgeBevelTopology
        std::unordered_set<std::string> generated(generatedEdges.begin(), generatedEdges.end());
        const bool contacts = amount >= firstContact - eps;
        if (contacts) {
            std::unordered_map<std::string, std::vector<std::string>> split;
            const std::vector<std::string> snapEOrder = outEOrder;
            for (const auto& eid : snapEOrder) {
                auto itE = E.find(eid);
                if (itE == E.end()) continue;
                const EbEdge eCopy = itE->second;
                if (eCopy.a == eCopy.b) continue;
                const auto& cp = eCopy.cp;
                const Vec3d delta = cp[3] - cp[0];
                const f64 L2 = dot(delta, delta);
                const bool straight = splineHandlesDescribeLine(cp[0], cp[3], cp[1] - cp[0], cp[2] - cp[3]);
                Vec3d bmin = cp[0], bmax = cp[0];
                for (int k = 1; k < 4; ++k) {
                    bmin.x = std::min(bmin.x, cp[k].x); bmin.y = std::min(bmin.y, cp[k].y); bmin.z = std::min(bmin.z, cp[k].z);
                    bmax.x = std::max(bmax.x, cp[k].x); bmax.y = std::max(bmax.y, cp[k].y); bmax.z = std::max(bmax.z, cp[k].z);
                }
                bmin = bmin - Vec3d{eps, eps, eps};
                bmax = bmax + Vec3d{eps, eps, eps};

                struct Knot { std::string v; f64 t; };
                std::vector<Knot> knots;
                const std::string bodyA = vertexBodies[eCopy.a];
                for (const auto& vid : outVOrder) {
                    auto itV = V.find(vid);
                    if (itV == V.end() || vid == eCopy.a || vid == eCopy.b) continue;
                    if (vertexBodies[vid] != bodyA) continue;
                    const Vec3d p = itV->second;
                    if (p.x < bmin.x || p.x > bmax.x || p.y < bmin.y || p.y > bmax.y || p.z < bmin.z || p.z > bmax.z) continue;
                    f64 t = 0.0;
                    if (straight) {
                        if (!(L2 > 0.0)) continue;
                        const f64 fraction = dot(p - cp[0], delta) / L2;
                        if (!(fraction > 1e-9 && fraction < 1.0 - 1e-9) || dist3(p, lerp3(cp[0], cp[3], fraction)) > eps) continue;
                        f64 lo = 0.0, hi = 1.0;
                        for (int it = 0; it < 45; ++it) {
                            const f64 mid = (lo + hi) * 0.5;
                            if (dot(cubicPoint(cp, mid) - cp[0], delta) / L2 < fraction) lo = mid;
                            else hi = mid;
                        }
                        t = (lo + hi) * 0.5;
                    } else {
                        f64 best = std::numeric_limits<f64>::infinity();
                        t = 0.0;
                        for (int it = 0; it <= 24; ++it) {
                            const f64 tt = static_cast<f64>(it) / 24.0;
                            const f64 d = dist3(p, cubicPoint(cp, tt));
                            if (d < best) { best = d; t = tt; }
                        }
                        for (int it = 0; it < 12; ++it) {
                            const Vec3d q = cubicPoint(cp, t) - p;
                            const Vec3d d = cubicDerivative(cp, t);
                            const Vec3d dd = ((cp[2] - cp[1] * 2.0 + cp[0]) * (1.0 - t) + (cp[3] - cp[2] * 2.0 + cp[1]) * t) * 6.0;
                            const f64 den = dot(d, d) + dot(q, dd);
                            if (std::abs(den) < 1e-20) break;
                            t = std::clamp(t - dot(q, d) / den, 0.0, 1.0);
                        }
                        if (!(t > 1e-9 && t < 1.0 - 1e-9) || dist3(p, cubicPoint(cp, t)) > eps) continue;
                    }
                    knots.push_back({vid, t});
                }
                if (knots.empty()) continue;
                std::sort(knots.begin(), knots.end(), [](const Knot& x, const Knot& y) { return x.t < y.t; });
                std::vector<Knot> chain;
                chain.push_back({eCopy.a, 0.0});
                for (const auto& k : knots) chain.push_back(k);
                chain.push_back({eCopy.b, 1.0});
                std::vector<std::string> ids;
                for (size_t i = 0; i + 1u < chain.size(); ++i) {
                    const std::string pid = (i == 0u) ? eCopy.id : (eCopy.id + ":contact:" + std::to_string(i));
                    EbEdge part = eCopy;
                    part.id = pid;
                    part.a = chain[i].v;
                    part.b = chain[i + 1u].v;
                    part.cp = cubicSubsegment(cp, chain[i].t, chain[i + 1u].t);
                    part.cp[0] = V.at(part.a);
                    part.cp[3] = V.at(part.b);
                    if (!E.contains(pid)) outEOrder.push_back(pid);
                    E[pid] = std::move(part);
                    ids.push_back(pid);
                    if (generated.contains(eCopy.id)) generated.insert(pid);
                }
                split[eCopy.id] = std::move(ids);
            }

            for (auto& f : F) {
                std::vector<EbLoopRef> nextLoop;
                for (const auto& r : f.loop) {
                    auto itS = split.find(r.edge);
                    if (itS == split.end()) {
                        nextLoop.push_back(r);
                    } else {
                        auto ids = itS->second;
                        if (r.reversed) std::reverse(ids.begin(), ids.end());
                        for (const auto& id : ids) nextLoop.push_back({id, r.reversed});
                    }
                }
                f.loop = std::move(nextLoop);
                f.vertices.clear();
                f.edges.clear();
                for (const auto& r : f.loop) {
                    f.vertices.push_back(refStart(r));
                    f.edges.push_back(r.edge);
                }
            }
        }

        // Deduplicate edges
        struct PairEntry { std::string id; std::array<Vec3d, 4> cp; bool linear; };
        std::unordered_map<std::string, std::vector<PairEntry>> byPair;
        std::unordered_map<std::string, std::string> edgeMap;
        std::vector<std::string> nextEOrder;
        for (const auto& eid : outEOrder) {
            auto itE = E.find(eid);
            if (itE == E.end()) continue;
            const auto& e = itE->second;
            if (e.a == e.b) { E.erase(itE); continue; }
            const std::string key = (e.a < e.b) ? (e.a + "\x1f" + e.b) : (e.b + "\x1f" + e.a);
            const auto cp = (e.a < e.b) ? e.cp : reverseCp(e.cp);
            const bool linear = splineHandlesDescribeLine(cp[0], cp[3], cp[1] - cp[0], cp[2] - cp[3]);
            auto& list = byPair[key];
            std::string sameId;
            for (const auto& q : list) {
                bool match = (linear && q.linear);
                if (!match) {
                    match = true;
                    for (int i = 0; i < 4; ++i) {
                        if (dist3(q.cp[i], cp[i]) > eps) { match = false; break; }
                    }
                }
                if (match) { sameId = q.id; break; }
            }
            if (!sameId.empty()) {
                edgeMap[eid] = sameId;
                if (e.profile) E[sameId].profile = true;
                if (generated.contains(eid)) generated.insert(sameId);
                E.erase(itE);
            } else {
                list.push_back({eid, cp, linear});
                edgeMap[eid] = eid;
                nextEOrder.push_back(eid);
            }
        }
        outEOrder = std::move(nextEOrder);

        std::vector<EbFace> rebuilt;
        auto addFaceClean = [&](auto&& self, EbFace f, std::vector<EbLoopRef> loop) -> void {
            std::vector<EbLoopRef> filt;
            for (const auto& r : loop) if (E.contains(r.edge)) filt.push_back(r);
            loop = std::move(filt);
            bool changed = true;
            while (changed && !loop.empty()) {
                changed = false;
                for (size_t i = 0; i < loop.size(); ++i) {
                    const size_t j = (i + 1u) % loop.size();
                    if (i != j && loop[i].edge == loop[j].edge && loop[i].reversed != loop[j].reversed) {
                        if (j == 0u) {
                            loop.pop_back();
                            loop.erase(loop.begin());
                        } else {
                            loop.erase(loop.begin() + static_cast<ptrdiff_t>(i),
                                       loop.begin() + static_cast<ptrdiff_t>(i + 2u));
                        }
                        changed = true;
                        break;
                    }
                }
            }
            if (loop.size() < 2u) return;
            std::unordered_map<std::string, size_t> seen;
            for (size_t i = 0; i < loop.size(); ++i) {
                const std::string& v = refStart(loop[i]);
                auto it = seen.find(v);
                if (it != seen.end()) {
                    const size_t at = it->second;
                    std::vector<EbLoopRef> part(loop.begin() + static_cast<ptrdiff_t>(at),
                                                loop.begin() + static_cast<ptrdiff_t>(i));
                    std::vector<EbLoopRef> rest;
                    rest.insert(rest.end(), loop.begin(), loop.begin() + static_cast<ptrdiff_t>(at));
                    rest.insert(rest.end(), loop.begin() + static_cast<ptrdiff_t>(i), loop.end());
                    EbFace fp = f;
                    fp.id = f.id + ":part:" + std::to_string(i);
                    if (fp.sourceFace.empty()) fp.sourceFace = f.id;
                    self(self, std::move(fp), std::move(part));
                    self(self, std::move(f), std::move(rest));
                    return;
                }
                seen.emplace(v, i);
            }
            std::vector<Vec3d> pts;
            pts.reserve(loop.size() * 4u);
            for (const auto& r : loop) {
                const auto& ecp = E.at(r.edge).cp;
                for (int k = 0; k < 4; ++k) pts.push_back(ecp[k]);
            }
            const Vec3d A = pts[0];
            Vec3d B = A;
            for (const auto& p : pts) if (dist3(p, A) > dist3(B, A)) B = p;
            const f64 abDist = dist3(B, A);
            if (abDist <= eps) return;
            bool collinear = true;
            for (const auto& p : pts) {
                if (length(cross(B - A, p - A)) > eps * abDist) { collinear = false; break; }
            }
            if (collinear) return;
            f.vertices.clear();
            f.edges.clear();
            for (const auto& r : loop) {
                f.vertices.push_back(refStart(r));
                f.edges.push_back(r.edge);
            }
            f.loop = std::move(loop);
            rebuilt.push_back(std::move(f));
        };

        std::vector<std::string> grpOrder;
        std::unordered_map<std::string, std::vector<EbFace>> grpMap;
        for (const auto& f : F) {
            std::vector<EbLoopRef> loop;
            for (size_t i = 0; i < f.loop.size(); ++i) {
                auto itM = edgeMap.find(f.loop[i].edge);
                if (itM != edgeMap.end() && E.contains(itM->second)) {
                    loop.push_back({itM->second, E.at(itM->second).a != f.vertices[i]});
                }
            }
            if (!f.planarGroup.empty()) {
                if (!grpMap.contains(f.planarGroup)) grpOrder.push_back(f.planarGroup);
                EbFace fc = f;
                fc.loop = std::move(loop);
                grpMap[f.planarGroup].push_back(std::move(fc));
            } else {
                addFaceClean(addFaceClean, f, std::move(loop));
            }
        }

        for (const auto& gk : grpOrder) {
            auto& grp = grpMap[gk];
            std::vector<EbLoopRef> pending;
            const EbFace* base = &grp[0];
            for (const auto& f : grp) if (!f.hole) { base = &f; break; }
            bool cancelled = false;
            for (const auto& f : grp) {
                for (const auto& r : f.loop) {
                    auto it = std::find_if(pending.begin(), pending.end(), [&](const EbLoopRef& q) {
                        return q.edge == r.edge && q.reversed != r.reversed;
                    });
                    if (it == pending.end()) pending.push_back(r);
                    else { pending.erase(it); cancelled = true; }
                }
            }
            if (!cancelled) {
                for (auto& f : grp) addFaceClean(addFaceClean, f, f.loop);
                continue;
            }
            std::vector<std::vector<EbLoopRef>> loops;
            while (!pending.empty()) {
                std::vector<EbLoopRef> loop;
                loop.push_back(pending.front());
                pending.erase(pending.begin());
                const std::string first = refStart(loop[0]);
                while (refEnd(loop.back()) != first) {
                    const std::string target = refEnd(loop.back());
                    auto it = std::find_if(pending.begin(), pending.end(), [&](const EbLoopRef& r) {
                        return refStart(r) == target;
                    });
                    if (it == pending.end()) return fail("Bevel: contact left an open contour");
                    loop.push_back(*it);
                    pending.erase(it);
                }
                loops.push_back(std::move(loop));
            }
            for (size_t i = 0; i < loops.size(); ++i) {
                EbFace nf = *base;
                if (i > 0u) nf.id = base->id + ":contact:" + std::to_string(i);
                nf.sourceFace = base->id;
                nf.planarGroup.clear();
                nf.hole = false;
                addFaceClean(addFaceClean, std::move(nf), std::move(loops[i]));
            }
        }

        std::unordered_set<std::string> usedEdges;
        for (const auto& f : rebuilt) for (const auto& eid : f.edges) usedEdges.insert(eid);
        std::unordered_set<std::string> anyFaceEdge;
        for (const auto& f : F) {
            for (const auto& eid : f.edges) {
                anyFaceEdge.insert(eid);
                auto itM = edgeMap.find(eid);
                if (itM != edgeMap.end()) anyFaceEdge.insert(itM->second);
            }
        }
        std::vector<std::string> finalEOrder;
        for (const auto& eid : outEOrder) {
            if (!E.contains(eid)) continue;
            if (!usedEdges.contains(eid) && anyFaceEdge.contains(eid)) { E.erase(eid); continue; }
            finalEOrder.push_back(eid);
        }
        outEOrder = std::move(finalEOrder);

        std::unordered_set<std::string> liveVerts;
        for (const auto& eid : outEOrder) {
            const auto& e = E.at(eid);
            liveVerts.insert(e.a);
            liveVerts.insert(e.b);
        }
        std::vector<std::string> finalVOrder;
        for (const auto& vid : outVOrder) {
            if (!V.contains(vid)) continue;
            if (!liveVerts.contains(vid) && !looseVertices.contains(vid)) { V.erase(vid); continue; }
            finalVOrder.push_back(vid);
        }
        outVOrder = std::move(finalVOrder);

        // Manifold validation
        std::unordered_map<std::string, std::vector<bool>> fInc;
        for (const auto& f : rebuilt) {
            for (const auto& r : f.loop) fInc[r.edge].push_back(r.reversed);
        }
        for (const auto& [_, dirs] : fInc) {
            if (dirs.size() > 2u || (dirs.size() == 2u && dirs[0] == dirs[1])) {
                return fail("Bevel: opposing surfaces intersect at this size");
            }
        }

        F = std::move(rebuilt);
        std::vector<std::string> finalGen;
        for (const auto& eid : outEOrder) {
            if (generated.contains(eid)) finalGen.push_back(eid);
        }
        generatedEdges = std::move(finalGen);
    }

    // 5. Build output SplineCageData (version = 4)
    DynCage outCage{};
    outCage.version = 4;
    outCage.nextId = 1;
    outCage.approxAngle = std::max(1.0, std::round(input.approxAngle > 0.0 ? input.approxAngle : 10.0));

    std::unordered_map<std::string, std::string> vMap;
    for (const auto& id : outVOrder) {
        auto it = V.find(id);
        if (it == V.end()) continue;
        vMap.emplace(id, outCage.addVertex(it->second));
    }

    std::unordered_map<std::string, std::string> eMap;
    for (const auto& eid : outEOrder) {
        auto it = E.find(eid);
        if (it == E.end()) continue;
        const auto& e = it->second;
        const std::string& a = vMap.at(e.a);
        const std::string& b = vMap.at(e.b);
        if (a == b) continue;
        const std::string q = outCage.addSequence(false);
        const std::string sid = outCage.addSegment(q, a, b, e.cp[1] - e.cp[0], e.cp[2] - e.cp[3]);
        eMap.emplace(eid, sid);
    }

    std::vector<std::string> outGrpOrder;
    std::unordered_map<std::string, std::vector<const EbFace*>> outGrps;
    for (const auto& f : F) {
        const std::string key = !f.planarGroup.empty() ? f.planarGroup : f.id;
        if (!outGrps.contains(key)) outGrpOrder.push_back(key);
        outGrps[key].push_back(&f);
    }

    outCage.hasSourceCells = true;
    for (const auto& key : outGrpOrder) {
        auto grp = outGrps[key];
        std::stable_sort(grp.begin(), grp.end(), [](const EbFace* a, const EbFace* b) {
            return static_cast<int>(a->hole) < static_cast<int>(b->hole);
        });
        DynCell cell{};
        for (const auto* f : grp) {
            std::vector<DynLoopRef> loop;
            loop.reserve(f->edges.size());
            for (size_t i = 0; i < f->edges.size(); ++i) {
                const auto& eid = f->edges[i];
                auto itM = eMap.find(eid);
                if (itM == eMap.end()) continue;
                loop.push_back({itM->second, E.at(eid).a != f->vertices[i]});
            }
            cell.loops.push_back(std::move(loop));
        }
        outCage.sourceCells.push_back(std::move(cell));
    }

    outResult.data = fromDynCage(outCage);
    outResult.report.curve = false;
    outResult.report.amount = amount;
    outResult.report.limit = limit;
    outResult.report.edges = static_cast<u32>(generatedEdges.size());
    outResult.report.faces = static_cast<u32>(F.size());
    return true;
}

} // namespace

Vec3d robustCubicTangent(const std::array<Vec3d, 4>& points, f64 t) {
    if (t == 0.0) {
        for (int i = 1; i < 4; ++i) {
            const Vec3d d = points[i] - points[0];
            const f64 L = length(d);
            if (L > 1e-12) return d * (1.0 / L);
        }
    }
    if (t == 1.0) {
        for (int i = 2; i >= 0; --i) {
            const Vec3d d = points[3] - points[i];
            const f64 L = length(d);
            if (L > 1e-12) return d * (1.0 / L);
        }
    }
    Vec3d d = cubicDerivative(points, t);
    if (length(d) > 1e-9) return norm3(d);
    constexpr f64 step = 1e-4;
    const Vec3d a = cubicPoint(points, std::max(0.0, t - step));
    const Vec3d b = cubicPoint(points, std::min(1.0, t + step));
    d = b - a;
    return length(d) > 1e-9 ? norm3(d) : norm3(points[3] - points[0]);
}

bool splineHandlesDescribeLine(Vec3d a, Vec3d b, Vec3d ha, Vec3d hb, f64 tolerance) {
    const f64 x = b.x - a.x;
    const f64 y = b.y - a.y;
    const f64 z = b.z - a.z;
    const f64 l2 = x * x + y * y + z * z;
    if (!(l2 > 0.0) || !std::isfinite(l2)) return false;
    const f64 t0 = (ha.x * x + ha.y * y + ha.z * z) / l2;
    const f64 t1 = 1.0 + (hb.x * x + hb.y * y + hb.z * z) / l2;
    const f64 slack = tolerance > 0.0 ? tolerance : 1e-12;
    if (t0 < -slack || t1 > 1.0 + slack || t0 > t1 + slack) return false;
    const f64 epsilon = tolerance > 0.0 ? tolerance : (128.0 * std::numeric_limits<f64>::epsilon());
    const f64 limit = epsilon * epsilon * l2;
    auto parallel = [&](Vec3d h) -> bool {
        const f64 cx = y * h.z - z * h.y;
        const f64 cy = z * h.x - x * h.z;
        const f64 cz = x * h.y - y * h.x;
        return (cx * cx + cy * cy + cz * cz) <= limit * std::max(l2, h.x * h.x + h.y * h.y + h.z * h.z);
    };
    return parallel(ha) && parallel(hb);
}

std::pair<std::array<Vec3d, 4>, std::array<Vec3d, 4>> cubicSplitAt(const std::array<Vec3d, 4>& points, f64 t) {
    const Vec3d a = lerp3(points[0], points[1], t);
    const Vec3d b = lerp3(points[1], points[2], t);
    const Vec3d c = lerp3(points[2], points[3], t);
    const Vec3d d = lerp3(a, b, t);
    const Vec3d e = lerp3(b, c, t);
    const Vec3d m = lerp3(d, e, t);
    return {{{points[0], a, d, m}}, {{m, e, c, points[3]}}};
}

std::array<Vec3d, 4> cubicSubsegment(const std::array<Vec3d, 4>& points, f64 t0, f64 t1) {
    t0 = std::clamp(t0, 0.0, 1.0);
    t1 = std::clamp(t1, t0, 1.0);
    if (t0 <= 1e-9 && t1 >= 1.0 - 1e-9) return points;
    const auto left = cubicSplitAt(points, t1).first;
    return t0 <= 1e-9 ? left : cubicSplitAt(left, t0 / std::max(t1, 1e-9)).second;
}

bool bevelCage(const SplineCageData& input,
               const BevelArgs& args,
               BevelResult& outResult,
               std::string* outError) {
    outResult = BevelResult{};
    if (!std::isfinite(args.size) || args.size < 0.0) {
        if (outError) *outError = "Bevel size must be finite and non-negative";
        return false;
    }
    if (!isValidSplineCageGeometry(input)) {
        if (outError) *outError = "Invalid spline cage geometry";
        return false;
    }
    if (args.curve) return runVertexBevel(input, args, outResult, outError);
    return runEdgeBevel(input, args, outResult, outError);
}

} // namespace frame::spline_bevel
