#include "geometry/spline_authoring.hpp"
#include "geometry/spline_id_cage.hpp"

#include "geometry/cage_resolver.hpp"
#include "geometry/spline_sampling.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <queue>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace frame::spline_authoring {

namespace {

constexpr f64 kTwoPi = 6.283185307179586476925286766559;
constexpr f64 kEps = std::numeric_limits<f64>::epsilon();

inline Vec3d vadd(const Vec3d& a, const Vec3d& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3d vsub(const Vec3d& a, const Vec3d& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3d vmul(const Vec3d& a, f64 s) { return {a.x * s, a.y * s, a.z * s}; }
inline f64 vdot(const Vec3d& a, const Vec3d& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3d vcross(const Vec3d& a, const Vec3d& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline f64 vlen(const Vec3d& a) { return std::hypot(a.x, a.y, a.z); }
inline f64 vdist(const Vec3d& a, const Vec3d& b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); }
inline bool isFinitePt(const Vec3d& p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }

inline Vec3d unitSafe(const Vec3d& e) {
    const f64 l = vlen(e);
    return (l > 0.0 && std::isfinite(l)) ? vmul(e, 1.0 / l) : Vec3d{0.0, 0.0, 0.0};
}

inline Vec3d unitEps9(const Vec3d& e) {
    const f64 l = vlen(e);
    return l > 1e-9 ? vmul(e, 1.0 / l) : Vec3d{0.0, 0.0, 0.0};
}

inline Vec3d orthoAxis(const Vec3d& e) {
    Vec3d t{0.0, 0.0, 0.0};
    if (std::abs(e.x) <= std::abs(e.y) && std::abs(e.x) <= std::abs(e.z)) t.x = 1.0;
    else if (std::abs(e.y) <= std::abs(e.z)) t.y = 1.0;
    else t.z = 1.0;
    return unitSafe(vcross(e, t));
}

inline u64 canonF64Bits(f64 v) {
    if (v == 0.0) v = 0.0;
    return std::bit_cast<u64>(v);
}

struct SpanKey {
    std::string loId;
    std::string hiId;
    bool curved = false;
    std::array<u64, 6> handleBits{};

    bool operator==(const SpanKey& o) const = default;
};

struct SpanKeyHash {
    size_t operator()(const SpanKey& k) const {
        size_t h = std::hash<std::string>{}(k.loId);
        h ^= std::hash<std::string>{}(k.hiId) + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
        h ^= static_cast<size_t>(k.curved) + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
        if (k.curved) {
            for (u64 b : k.handleBits) {
                h ^= std::hash<u64>{}(b) + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
            }
        }
        return h;
    }
};

SpanKey makeSpanKey(const SplineCageData& cage, const SplineSegment& seg) {
    const std::string& aId = cage.vertices[seg.a].id;
    const std::string& bId = cage.vertices[seg.b].id;
    const bool forward = aId < bId;
    SpanKey k;
    k.loId = forward ? aId : bId;
    k.hiId = forward ? bId : aId;
    if (!spline_sampling::isStraightCubic(cage.vertices[seg.a].pos, cage.vertices[seg.b].pos, seg.ha, seg.hb)) {
        k.curved = true;
        const Vec3d& h0 = forward ? seg.ha : seg.hb;
        const Vec3d& h1 = forward ? seg.hb : seg.ha;
        k.handleBits = {
            canonF64Bits(h0.x), canonF64Bits(h0.y), canonF64Bits(h0.z),
            canonF64Bits(h1.x), canonF64Bits(h1.y), canonF64Bits(h1.z),
        };
    }
    return k;
}

// Compact deleted segments (marked via `segDeleted[i] != 0`) and orphan vertices,
// repair sequences & update sourceCells.
void compactAndRepair(SplineCageData& cage,
                      const std::vector<u8>& segDeleted,
                      const std::unordered_map<u32, u32>& seqReplacements,
                      const std::unordered_map<u32, std::pair<u32, bool>>& cellSegRemapOverride) {
    // 1. Repair sequences in old segment index space first (matching JS `repairSplineSequences`).
    std::vector<SplineSequence> repairedSeqs;
    std::unordered_map<u32, std::string> segNewSeqId;
    for (const auto& seq : cage.sequences) {
        std::vector<std::vector<u32>> runs;
        u32 lastSeg = kInvalidU32;
        for (u32 oldIdx : seq.segments) {
            u32 curIdx = oldIdx;
            auto itRep = seqReplacements.find(oldIdx);
            if (itRep != seqReplacements.end()) curIdx = itRep->second;
            if (curIdx >= cage.segments.size() || segDeleted[curIdx]) continue;
            const auto& edge = cage.segments[curIdx];
            if (lastSeg == kInvalidU32 || cage.segments[lastSeg].b != edge.a) {
                runs.emplace_back();
            }
            runs.back().push_back(curIdx);
            lastSeg = curIdx;
        }
        if (runs.empty()) continue;
        if (seq.closed && runs.size() > 1u &&
            cage.segments[lastSeg].b == cage.segments[runs[0][0]].a) {
            auto tail = std::move(runs.back());
            runs.pop_back();
            tail.insert(tail.end(), runs[0].begin(), runs[0].end());
            runs[0] = std::move(tail);
        }
        for (size_t i = 0; i < runs.size(); ++i) {
            SplineSequence nextSeq{};
            nextSeq.id = (i == 0u) ? seq.id : nextBase36Id(cage.nextId, 'q');
            nextSeq.segments = std::move(runs[i]);
            for (u32 sid : nextSeq.segments) {
                cage.segments[sid].sequence = nextSeq.id;
            }
            repairedSeqs.push_back(std::move(nextSeq));
        }
    }
    cage.sequences = std::move(repairedSeqs);

    // 2. Cleanup invalid/self-loop/deleted segments (`K(e)`).
    std::vector<u32> segRemap(cage.segments.size(), kInvalidU32);
    std::vector<SplineSegment> newSegs;
    newSegs.reserve(cage.segments.size());
    std::vector<u8> usedVert(cage.vertices.size(), 0u);

    for (u32 i = 0; i < cage.segments.size(); ++i) {
        if (segDeleted[i]) continue;
        const auto& s = cage.segments[i];
        if (s.a >= cage.vertices.size() || s.b >= cage.vertices.size() || s.a == s.b) continue;
        segRemap[i] = static_cast<u32>(newSegs.size());
        usedVert[s.a] = 1u;
        usedVert[s.b] = 1u;
        newSegs.push_back(s);
    }

    // 3. Compact vertices (removing orphans).
    std::vector<u32> vertRemap(cage.vertices.size(), kInvalidU32);
    std::vector<SplineVertex> newVerts;
    newVerts.reserve(cage.vertices.size());
    for (u32 i = 0; i < cage.vertices.size(); ++i) {
        if (!usedVert[i]) continue;
        vertRemap[i] = static_cast<u32>(newVerts.size());
        newVerts.push_back(std::move(cage.vertices[i]));
    }
    for (auto& s : newSegs) {
        s.a = vertRemap[s.a];
        s.b = vertRemap[s.b];
    }

    // 4. Filter & finalize sequences.
    std::vector<SplineSequence> finalSeqs;
    finalSeqs.reserve(cage.sequences.size());
    for (auto& seq : cage.sequences) {
        std::vector<u32> mapped;
        mapped.reserve(seq.segments.size());
        for (u32 oldS : seq.segments) {
            if (oldS < segRemap.size() && segRemap[oldS] != kInvalidU32 &&
                newSegs[segRemap[oldS]].sequence == seq.id) {
                mapped.push_back(segRemap[oldS]);
            }
        }
        if (mapped.empty()) continue;
        seq.segments = std::move(mapped);
        const auto& firstS = newSegs[seq.segments.front()];
        const auto& lastS = newSegs[seq.segments.back()];
        seq.first = firstS.a;
        seq.closed = (seq.segments.size() >= 2u && lastS.b == firstS.a);
        finalSeqs.push_back(std::move(seq));
    }

    // 5. Remap freeHandles.
    std::vector<SplineFreeHandle> newFh;
    newFh.reserve(cage.freeHandles.size());
    std::unordered_set<u32> seenFh;
    for (auto& fh : cage.freeHandles) {
        if (fh.vertex < vertRemap.size() && vertRemap[fh.vertex] != kInvalidU32) {
            const u32 nv = vertRemap[fh.vertex];
            if (seenFh.insert(nv).second) {
                fh.vertex = nv;
                newFh.push_back(fh);
            }
        }
    }

    // 6. Remap sourceCells (for Frame.exe callers that retain sourceCells).
    if (!cage.sourceCells.empty()) {
        std::vector<SplineCell> newCells;
        for (const auto& cell : cage.sourceCells) {
            bool valid = true;
            SplineCell outCell{};
            outCell.gridKind = cell.gridKind;
            outCell.hasPlanar = cell.hasPlanar;
            outCell.planar = cell.planar;
            for (const auto& loop : cell.loops) {
                std::vector<SplineCellEdgeRef> ml;
                for (const auto& er : loop) {
                    u32 mappedEdge = kInvalidU32;
                    bool mappedRev = er.reversed;
                    u32 curOld = er.edge;
                    bool absorbed = false;
                    for (int hop = 0; hop < 4; ++hop) {
                        auto itOv = cellSegRemapOverride.find(curOld);
                        if (itOv == cellSegRemapOverride.end()) break;
                        if (itOv->second.first == kInvalidU32) {
                            absorbed = true;
                            break;
                        }
                        mappedRev = static_cast<bool>(mappedRev ^ itOv->second.second);
                        curOld = itOv->second.first;
                    }
                    if (absorbed) continue;
                    if (curOld < segRemap.size()) mappedEdge = segRemap[curOld];
                    if (mappedEdge == kInvalidU32) {
                        valid = false;
                        break;
                    }
                    if (ml.empty() || ml.back().edge != mappedEdge) {
                        ml.push_back({mappedEdge, mappedRev});
                    }
                }
                if (!valid || ml.size() < 2u) { valid = false; break; }
                outCell.loops.push_back(std::move(ml));
            }
            if (valid && !outCell.loops.empty()) newCells.push_back(std::move(outCell));
        }
        cage.sourceCells = std::move(newCells);
    }

    cage.vertices = std::move(newVerts);
    cage.segments = std::move(newSegs);
    cage.sequences = std::move(finalSeqs);
    cage.freeHandles = std::move(newFh);
}

void mergeEditedSpans(SplineCageData& cage,
                      const std::vector<u32>& changedList,
                      std::vector<u8>& segDeleted,
                      std::unordered_map<u32, std::pair<u32, bool>>& mergedInto) {
    if (changedList.empty()) return;
    std::unordered_set<u32> changedSet(changedList.begin(), changedList.end());
    std::unordered_set<u32> endpoints;
    for (u32 idx : changedList) {
        if (idx >= cage.segments.size() || segDeleted[idx]) continue;
        endpoints.insert(cage.segments[idx].a);
        endpoints.insert(cage.segments[idx].b);
    }
    std::unordered_map<SpanKey, u32, SpanKeyHash> known;
    for (u32 i = 0; i < cage.segments.size(); ++i) {
        if (segDeleted[i] || changedSet.contains(i)) continue;
        const auto& e = cage.segments[i];
        if (endpoints.contains(e.a) && endpoints.contains(e.b)) {
            known[makeSpanKey(cage, e)] = i;
        }
    }
    for (u32 idx : changedList) {
        if (idx >= cage.segments.size() || segDeleted[idx]) continue;
        const auto& edge = cage.segments[idx];
        const SpanKey key = makeSpanKey(cage, edge);
        auto it = known.find(key);
        if (it == known.end()) {
            known.emplace(key, idx);
            continue;
        }
        auto& prior = cage.segments[it->second];
        if (edge.boundary) { prior.hasBoundary = true; prior.boundary = true; }
        if (edge.soft) { prior.hasSoft = true; prior.soft = true; }
        const f64 eAng = edge.approxAngle.value_or(cage.approxAngle);
        const f64 pAng = prior.approxAngle.value_or(cage.approxAngle);
        const f64 minAng = std::min(eAng, pAng);
        if (minAng != pAng) prior.approxAngle = minAng;
        const bool flipped = (edge.a == prior.b && edge.b == prior.a);
        mergedInto[idx] = {it->second, flipped};
        segDeleted[idx] = 1u;
    }
}

std::string canonicalCycleKey(const std::vector<std::string>& verts) {
    if (verts.empty()) return {};
    size_t at = 0;
    for (size_t i = 1; i < verts.size(); ++i) {
        if (verts[i] < verts[at]) at = i;
    }
    std::string a, b;
    for (size_t i = 0; i < verts.size(); ++i) {
        if (i) { a.push_back('|'); b.push_back('|'); }
        a += verts[(at + i) % verts.size()];
        b += verts[(at + verts.size() - i) % verts.size()];
    }
    return a < b ? a : b;
}

bool fitTopologyPlane(const std::vector<Vec3d>& pts, TopologyPlane& out) {
    out = {};
    if (pts.size() < 3u) return false;
    size_t t = 0, n = 0;
    f64 r = 0.0;
    for (int pass = 0; pass < 2; ++pass) {
        t = n;
        r = 0.0;
        for (size_t i = 0; i < pts.size(); ++i) {
            const f64 d = vdist(pts[t], pts[i]);
            if (d > r) { r = d; n = i; }
        }
    }
    if (r < 1e-9) return false;
    const Vec3d axis = vsub(pts[n], pts[t]);
    bool hasNormal = false;
    Vec3d normal{};
    f64 best = 0.0;
    for (const auto& p : pts) {
        const Vec3d c = vcross(axis, vsub(p, pts[t]));
        const f64 sz = vlen(c);
        if (sz > best) { best = sz; normal = c; hasNormal = true; }
    }
    if (!hasNormal || best < 1e-9) return false;
    normal = unitEps9(normal);
    int k = 0;
    const f64 na[3] = {normal.x, normal.y, normal.z};
    for (int i = 1; i < 3; ++i) {
        if (std::abs(na[i]) > std::abs(na[k])) k = i;
    }
    if (na[k] < 0.0) normal = vmul(normal, -1.0);
    Vec3d origin{0.0, 0.0, 0.0};
    for (const auto& p : pts) origin = vadd(origin, p);
    origin = vmul(origin, 1.0 / static_cast<f64>(pts.size()));
    const Vec3d u = unitEps9(axis);
    const Vec3d vv = unitEps9(vcross(normal, u));
    f64 error = 0.0;
    for (const auto& p : pts) error = std::max(error, std::abs(vdot(vsub(p, origin), normal)));
    const f64 tol = std::max(1e-7, 1e-6 * std::max(r, 1.0));
    out = {origin, normal, u, vv, error, tol, error <= tol};
    return true;
}

std::vector<Vec3d> gatherContourControlPoints(const SplineCageData& cage,
                                              const std::unordered_map<std::string, u32>& segById,
                                              const std::vector<TopologyEdgeRef>& edges) {
    std::vector<Vec3d> pts;
    pts.reserve(edges.size() * 3u);
    for (const auto& ref : edges) {
        auto it = segById.find(ref.id);
        if (it == segById.end()) continue;
        const auto& s = cage.segments[it->second];
        const Vec3d& pa = cage.vertices[s.a].pos;
        const Vec3d& pb = cage.vertices[s.b].pos;
        const Vec3d p1 = vadd(pa, s.ha);
        const Vec3d p2 = vadd(pb, s.hb);
        if (ref.reversed) {
            pts.push_back(pb); pts.push_back(p2); pts.push_back(p1);
        } else {
            pts.push_back(pa); pts.push_back(p1); pts.push_back(p2);
        }
    }
    return pts;
}

} // namespace

bool splitSpan(Vec3d a, Vec3d ha, Vec3d hb, Vec3d b, f64 t, f64 unitsPerMm,
               bool hasMotionFrames, SplitSpan& out) {
    if (!isFinitePt(a) || !isFinitePt(b) || !isFinitePt(ha) || !isFinitePt(hb)) return false;
    out.t = std::clamp(std::isnan(t) ? 0.5 : t, 1e-6, 0.999999);
    const auto [left, right] = cubicSplitAt({a, vadd(a, ha), vadd(b, hb), b}, out.t);
    out.point = left[3];
    if (!isFinitePt(out.point)) return false;
    const f64 epsilon = 1e-9 * unitsPerMm;
    if (!hasMotionFrames && vlen(ha) < epsilon && vlen(hb) < epsilon) {
        out.leftA = out.leftB = out.rightA = out.rightB = {};
        return true;
    }
    out.leftA = vsub(left[1], a);
    out.leftB = vsub(left[2], out.point);
    out.rightA = vsub(right[1], out.point);
    out.rightB = vsub(right[2], b);
    return isFinitePt(out.leftA) && isFinitePt(out.leftB) && isFinitePt(out.rightA) && isFinitePt(out.rightB);
}

static std::string base36Id(u32 value, char prefix) {
    char id[8]; // Prefix and at most seven base-36 digits for a u32.
    char* p = id + sizeof id;
    do {
        *--p = "0123456789abcdefghijklmnopqrstuvwxyz"[value % 36u];
        value /= 36u;
    } while (value);
    *--p = prefix;
    return {p, id + sizeof id};
}

std::string nextBase36Id(u32& nextId, char prefix) { return base36Id(nextId++, prefix); }

bool SplitPlan::prepare(u32 adjacent, u32 occupied) {
    if (occupied == 0) {
        if (position == kInvalidU32 || adjacent > 15) return false;
        const bool reversed = position == 0 ? (adjacent & FirstB) != 0 :
            !(adjacent & PrevEndA) && (adjacent & (PrevStartB | PrevEndB));
        position = insertion(position, reversed);
    } else if (occupied == 1) {
        next = right; // The vertex was occupied. Retry at the next ordinal.
    } else if (occupied != 2) return false;
    if (occupied != 2) {
        if (next >= kInvalidU32 - 1) return false;
        vertex = next++;
    }
    if (next == kInvalidU32) return false;
    right = next++;
    return true;
}

u32 SplitPlan::append(SplineCageData& cage, u32 segIdx, f64 t, f64 unitsPerMm, bool preserveHandles) const {
    if (segIdx >= cage.segments.size()) return kInvalidU32;
    auto& left = cage.segments[segIdx];
    if (left.a >= cage.vertices.size() || left.b >= cage.vertices.size()) return kInvalidU32;
    SplitSpan split;
    if (!splitSpan(cage.vertices[left.a].pos, left.ha, left.hb, cage.vertices[left.b].pos,
                   t, unitsPerMm, preserveHandles, split)) return kInvalidU32;
    const u32 mid = static_cast<u32>(cage.vertices.size());
    cage.vertices.push_back({base36Id(vertex, 'v'), split.point});
    auto tail = left;
    tail.id = base36Id(right, 's');
    tail.a = mid;
    tail.ha = split.rightA;
    tail.hb = split.rightB;
    left.b = mid;
    left.ha = split.leftA;
    left.hb = split.leftB;
    cage.segments.push_back(std::move(tail));
    cage.nextId = next;
    return mid;
}

bool planSplitLinks(std::span<u32> links) {
    if (links.size() % 2) return false;
    for (size_t i = 0; i < links.size(); i += 2) {
        auto& at = links[i];
        auto& kind = links[i + 1];
        if (at == kInvalidU32 || kind > 7) return false;
        if (kind < 2) {
            at = SplitPlan::insertion(at, kind != 0);
        } else {
            // Legacy vertex loops encode the current and following vertex
            // as 3*(A/B) + next (0 = A, 1 = B, 2 = other) above the edge codes.
            if (kind == 3 || kind == 5) { ++at; kind = 2; }
            else kind = 3;
        }
    }
    return true;
}

u32 splitSegment(SplineCageData& cage, u32 segIdx, f64 t, f64 unitsPerMm, bool hasMotionFrames) {
    if (segIdx >= cage.segments.size()) return kInvalidU32;
    const auto& edge = cage.segments[segIdx];
    auto seq = std::find_if(cage.sequences.begin(), cage.sequences.end(), [&](const auto& q) {
        return !edge.sequence.empty() && q.id == edge.sequence;
    });
    if (seq == cage.sequences.end()) {
        seq = std::find_if(cage.sequences.begin(), cage.sequences.end(), [&](const auto& q) {
            return std::find(q.segments.begin(), q.segments.end(), segIdx) != q.segments.end();
        });
    }
    if (seq == cage.sequences.end()) return kInvalidU32;
    auto& ids = seq->segments;
    auto at = std::find(ids.begin(), ids.end(), segIdx);
    if (at == ids.end()) return kInvalidU32;
    SplitPlan plan{cage.nextId, static_cast<u32>(at - ids.begin())};
    u32 adjacent = seq->first == edge.b ? SplitPlan::FirstB : 0u;
    if (at != ids.begin()) {
        const u32 prev = *(at - 1);
        if (prev >= cage.segments.size()) return kInvalidU32;
        const auto& p = cage.segments[prev];
        if (p.b == edge.a) adjacent |= SplitPlan::PrevEndA;
        if (p.a == edge.b) adjacent |= SplitPlan::PrevStartB;
        if (p.b == edge.b) adjacent |= SplitPlan::PrevEndB;
    }
    if (!plan.prepare(adjacent)) return kInvalidU32;
    const u32 fIdx = static_cast<u32>(cage.segments.size());
    const u32 mid = plan.append(cage, segIdx, t, unitsPerMm, hasMotionFrames);
    if (mid == kInvalidU32) return kInvalidU32;
    ids.insert(ids.begin() + plan.position, fIdx);
    for (auto& cell : cage.sourceCells) for (auto& loop : cell.loops) {
        for (u32 i = static_cast<u32>(loop.size()); i-- > 0;) {
            const auto ref = loop[i];
            if (ref.edge == segIdx)
                loop.insert(loop.begin() + SplitPlan::insertion(i, ref.reversed), {fIdx, ref.reversed});
        }
    }
    return mid;
}

bool unsplitCubic(const std::array<Vec3d, 4>& left,
                  const std::array<Vec3d, 4>& right,
                  std::array<Vec3d, 4>& out) {
    const Vec3d origin = left[0];
    std::array<Vec3d, 4> L{}, R{};
    f64 scale = 0.0;
    for (int i = 0; i < 4; ++i) {
        L[i] = vsub(left[i], origin);
        R[i] = vsub(right[i], origin);
        scale = std::max({scale, vlen(L[i]), vlen(R[i])});
    }
    const f64 tolerance = 128.0 * kEps * scale;
    std::vector<Vec3d> leftDiff(L.begin(), L.end());
    std::vector<Vec3d> rightDiff(R.begin(), R.end());
    for (int order = 1; order <= 3; ++order) {
        std::vector<Vec3d> nl(leftDiff.size() - 1u), nr(rightDiff.size() - 1u);
        for (size_t i = 0; i < nl.size(); ++i) {
            nl[i] = vsub(leftDiff[i + 1], leftDiff[i]);
            nr[i] = vsub(rightDiff[i + 1], rightDiff[i]);
        }
        leftDiff = std::move(nl);
        rightDiff = std::move(nr);
        const f64 incoming = vlen(leftDiff.back());
        const f64 outgoing = vlen(rightDiff.front());
        if (std::min(incoming, outgoing) <= tolerance) continue;
        const f64 l = std::pow(incoming, 1.0 / static_cast<f64>(order));
        const f64 r = std::pow(outgoing, 1.0 / static_cast<f64>(order));
        const f64 t = l / (l + r);
        if (!(t > 0.0 && t < 1.0)) continue;
        const Vec3d ha = vmul(L[1], 1.0 / t);
        const Vec3d hb = vmul(vsub(R[2], R[3]), 1.0 / (1.0 - t));
        const std::array<Vec3d, 4> cand = {L[0], ha, vadd(R[3], hb), R[3]};
        const auto [p, q] = cubicSplitAt(cand, t);
        bool ok = true;
        for (int k = 0; k < 4; ++k) {
            if (vdist(p[k], L[k]) > tolerance || vdist(q[k], R[k]) > tolerance) {
                ok = false;
                break;
            }
        }
        if (ok) {
            out = {left[0], vadd(left[0], ha), vadd(right[3], hb), right[3]};
            return true;
        }
    }
    return false;
}

DeleteElementsResult deleteSplineElements(SplineCageData& cage, const DeleteElementsInput& input) {
    cage.nextId = syncSplineNextId(cage);
    DeleteElementsResult res;
    std::unordered_map<std::string, u32> vById, sById;
    vById.reserve(cage.vertices.size());
    for (u32 i = 0; i < cage.vertices.size(); ++i) vById.emplace(cage.vertices[i].id, i);
    sById.reserve(cage.segments.size());
    for (u32 i = 0; i < cage.segments.size(); ++i) sById.emplace(cage.segments[i].id, i);

    std::unordered_set<std::string> selectedIdSet;
    std::unordered_set<u32> selected;
    for (const auto& vid : input.vertices) {
        if (selectedIdSet.insert(vid).second) res.vertices.push_back(vid);
        auto it = vById.find(vid);
        if (it != vById.end()) selected.insert(it->second);
    }

    std::unordered_set<std::string> cutIdSet;
    std::unordered_set<u32> cuts;
    std::unordered_set<std::string> removeIdSet;
    std::vector<u8> segDeleted(cage.segments.size(), 0u);
    for (const auto& sid : input.segments) {
        cutIdSet.insert(sid);
        if (removeIdSet.insert(sid).second) res.segments.push_back(sid);
        auto it = sById.find(sid);
        if (it != sById.end()) {
            cuts.insert(it->second);
            segDeleted[it->second] = 1u;
        }
    }

    std::unordered_map<u32, std::vector<u32>> stars;
    for (u32 v : selected) stars.emplace(v, std::vector<u32>{});
    std::vector<u32> starts;
    const u32 origSegCount = static_cast<u32>(cage.segments.size());
    for (u32 i = 0; i < origSegCount; ++i) {
        const auto& edge = cage.segments[i];
        const bool selA = selected.contains(edge.a);
        const bool selB = selected.contains(edge.b);
        if (!selA && !selB) continue;
        if (removeIdSet.insert(edge.id).second) res.segments.push_back(edge.id);
        segDeleted[i] = 1u;
        if (selA) stars[edge.a].push_back(i);
        if (selB) stars[edge.b].push_back(i);
        if (selA != selB) starts.push_back(i);
    }

    std::unordered_set<u32> visited;
    std::unordered_map<u32, u32> replacements;
    std::unordered_map<u32, std::pair<u32, bool>> cellRemapOverride;
    std::vector<u32> created;

    if (input.dissolveDegree2) {
        for (u32 firstIdx : starts) {
            if (visited.contains(firstIdx) || cuts.contains(firstIdx)) continue;
            const SplineSegment first = cage.segments[firstIdx];
            const bool forward = selected.contains(first.b);
            const u32 start = forward ? first.a : first.b;
            u32 edgeIdx = firstIdx;
            u32 end = forward ? first.b : first.a;
            bool boundary = first.boundary;
            bool soft = first.soft;
            f64 angle = first.approxAngle.value_or(cage.approxAngle);
            bool hasCubic = (first.ha.x != 0.0 || first.ha.y != 0.0 || first.ha.z != 0.0 ||
                             first.hb.x != 0.0 || first.hb.y != 0.0 || first.hb.z != 0.0);
            std::array<Vec3d, 4> cubic{};
            if (hasCubic) {
                const Vec3d& pa = cage.vertices[first.a].pos;
                const Vec3d& pb = cage.vertices[first.b].pos;
                cubic = {pa, vadd(pa, first.ha), vadd(pb, first.hb), pb};
                if (!forward) cubic = {cubic[3], cubic[2], cubic[1], cubic[0]};
            }
            std::vector<u32> chainSegs = {firstIdx};
            while (selected.contains(end)) {
                const auto& star = stars[end];
                if (star.size() != 2u) break;
                const u32 nextIdx = (star[0] == edgeIdx) ? star[1] : star[0];
                if (cuts.contains(nextIdx)) break;
                if (hasCubic) {
                    const auto& ns = cage.segments[nextIdx];
                    const Vec3d& na = cage.vertices[ns.a].pos;
                    const Vec3d& nb = cage.vertices[ns.b].pos;
                    std::array<Vec3d, 4> pts = {na, vadd(na, ns.ha), vadd(nb, ns.hb), nb};
                    if (ns.a != end) pts = {pts[3], pts[2], pts[1], pts[0]};
                    std::array<Vec3d, 4> merged{};
                    hasCubic = unsplitCubic(cubic, pts, merged);
                    if (hasCubic) cubic = merged;
                }
                edgeIdx = nextIdx;
                chainSegs.push_back(edgeIdx);
                const auto& cur = cage.segments[edgeIdx];
                end = (cur.a == end) ? cur.b : cur.a;
                boundary = boundary || cur.boundary;
                soft = soft || cur.soft;
                angle = std::min(angle, cur.approxAngle.value_or(cage.approxAngle));
            }
            if (selected.contains(end) || end == start) continue;
            visited.insert(edgeIdx);
            const auto& lastEdge = cage.segments[edgeIdx];
            const Vec3d handle = (lastEdge.a == end) ? lastEdge.ha : lastEdge.hb;
            SplineSegment bridge = first;
            bridge.id = nextBase36Id(cage.nextId, 's');
            if (forward) {
                bridge.b = end;
                bridge.hb = handle;
            } else {
                bridge.a = end;
                bridge.ha = handle;
            }
            if (hasCubic) {
                if (!forward) cubic = {cubic[3], cubic[2], cubic[1], cubic[0]};
                bridge.ha = vsub(cubic[1], cubic[0]);
                bridge.hb = vsub(cubic[2], cubic[3]);
            }
            bridge.hasBoundary = true;
            bridge.boundary = boundary;
            bridge.hasSoft = true;
            bridge.soft = soft;
            bridge.approxAngle = angle;

            const u32 bridgeIdx = static_cast<u32>(cage.segments.size());
            cage.segments.push_back(std::move(bridge));
            segDeleted.push_back(0u);
            replacements[firstIdx] = bridgeIdx;
            created.push_back(bridgeIdx);

            // For sourceCells preservation: map firstIdx -> bridgeIdx and absorb remaining chain segments
            cellRemapOverride[firstIdx] = {bridgeIdx, false};
            for (size_t ci = 1; ci < chainSegs.size(); ++ci) {
                cellRemapOverride[chainSegs[ci]] = {kInvalidU32, false};
            }
        }
    }

    mergeEditedSpans(cage, created, segDeleted, cellRemapOverride);
    compactAndRepair(cage, segDeleted, replacements, cellRemapOverride);
    return res;
}

std::string weldSplineVertices(SplineCageData& cage,
                               const std::string& targetId,
                               const std::string& sourceId,
                               bool hasMotionFrames, f64 unitsPerMm) {
    if (targetId == sourceId) return targetId;
    cage.nextId = syncSplineNextId(cage);
    u32 target = kInvalidU32, source = kInvalidU32;
    for (u32 i = 0; i < cage.vertices.size(); ++i) {
        if (cage.vertices[i].id == targetId) target = i;
        else if (cage.vertices[i].id == sourceId) source = i;
    }
    if (target == kInvalidU32 || source == kInvalidU32) return targetId;

    cage.vertices[source].pos = cage.vertices[target].pos;

    // Split curved self-lobes connecting source and target before welding
    const u32 origSegCount = static_cast<u32>(cage.segments.size());
    for (u32 i = 0; i < origSegCount; ++i) {
        const auto& e = cage.segments[i];
        if (!((e.a == source && e.b == target) || (e.a == target && e.b == source))) continue;
        if (vlen(vcross(e.ha, e.hb)) > 128.0 * kEps * vlen(e.ha) * vlen(e.hb)) {
            splitSegment(cage, i, 0.5, unitsPerMm, hasMotionFrames);
        }
    }

    std::vector<u8> segDeleted(cage.segments.size(), 0u);
    std::vector<u32> changed;
    std::unordered_map<u32, std::pair<u32, bool>> cellRemapOverride;
    for (u32 i = 0; i < cage.segments.size(); ++i) {
        auto& e = cage.segments[i];
        if (e.a != source && e.b != source) continue;
        if (e.a == source) e.a = target;
        if (e.b == source) e.b = target;
        if (e.a == e.b) {
            segDeleted[i] = 1u;
            cellRemapOverride[i] = {kInvalidU32, false};
        } else {
            changed.push_back(i);
        }
    }

    // Migrate freeHandles from source to target if target has none
    bool targetHasFh = false;
    for (const auto& fh : cage.freeHandles) {
        if (fh.vertex == target) { targetHasFh = true; break; }
    }
    if (!targetHasFh) {
        for (auto& fh : cage.freeHandles) {
            if (fh.vertex == source) { fh.vertex = target; break; }
        }
    }

    mergeEditedSpans(cage, changed, segDeleted, cellRemapOverride);
    std::unordered_map<u32, u32> noRep;
    compactAndRepair(cage, segDeleted, noRep, cellRemapOverride);
    return targetId;
}

TangentCarry::TangentCarry(Vec3d before, Vec3d after, f64 unitsPerMm) {
    const f64 a = vlen(before), b = vlen(after), threshold = 1e-12 * unitsPerMm;
    if (a < threshold || b < threshold) return;
    scale = b / a;
    const Vec3d u = before * (1.0 / a), w = after * (1.0 / b);
    cosine = std::clamp(vdot(u, w), -1.0, 1.0);
    axis = vcross(u, w);
    f64 n = vlen(axis);
    if (n < 1e-12) {
        if (cosine > 0.0) {
            cosine = 1.0;
            return;
        }
        // At a reversal the cross product has no preferred axis. Use the
        // authored Web convention so off-axis siblings rotate the same way.
        cosine = -1.0;
        axis = vcross(u, std::abs(u.x) < 0.8 ? Vec3d{1, 0, 0} : Vec3d{0, 1, 0});
        n = vlen(axis);
    } else {
        // The cross product retains small angles even when the dot rounds to 1.
        sine = n;
    }
    axis = axis * (1.0 / n);
}

Vec3d TangentCarry::apply(Vec3d v) const {
    if (cosine == 1.0 && sine == 0.0) return v * scale;
    return (v * cosine + vcross(axis, v) * sine + axis * (vdot(axis, v) * (1.0 - cosine))) * scale;
}

bool setSplineSoft(SplineCageData& cage,
                   const std::vector<std::string>& vertexIds,
                   bool soft,
                   const SoftAnchor* anchor) {
    return editTangentsById(cage, vertexIds, soft ? TangentMode::Soft : TangentMode::Hard, anchor);
}

bool editTangentsById(SplineCageData& cage, const std::vector<std::string>& vertexIds,
                      TangentMode mode, const SoftAnchor* anchor) {
    std::unordered_map<std::string_view, u32> vById;
    vById.reserve(cage.vertices.size());
    for (u32 i = 0; i < cage.vertices.size(); ++i) vById.emplace(cage.vertices[i].id, i);
    std::vector<u32> indices;
    indices.reserve(vertexIds.size());
    for (const auto& id : vertexIds)
        if (auto it = vById.find(id); it != vById.end()) indices.push_back(it->second);
    return editTangents(cage, indices, mode, 1.0, anchor);
}

static bool assignTangent(Vec3d& h, Vec3d value) {
    if (h.x == value.x && h.y == value.y && h.z == value.z) return false;
    h = value;
    return true;
}

bool TangentStar::add(Vec3d& h, bool outgoing, bool connected, TangentMode mode, f64 epsilon) {
    if (mode == TangentMode::Hard) return assignTangent(h, {});
    // A connected side masks its free handle even when the segment is hard.
    bool& occupied = outgoing ? outgoing_ : incoming_;
    if (connected) occupied = true;
    else if (occupied) return false;
    if (vlen(h) > epsilon) handles_.push_back(&h);
    return false;
}

bool TangentStar::finish(f64 epsilon) {
    if (handles_.size() < 2) return false;
    bool changed = false;
    if (handles_.size() == 2) {
        const Vec3d axis = *handles_[0] - *handles_[1];
        if (vlen(axis) < epsilon) return false;
        changed |= assignTangent(*handles_[0], axis * 0.5);
        changed |= assignTangent(*handles_[1], axis * -0.5);
    } else {
        f64 mean = 0.0;
        for (auto* h : handles_) mean += vlen(*h);
        mean /= static_cast<f64>(handles_.size());
        for (auto* h : handles_) {
            const f64 length = vlen(*h);
            if (length != mean) changed |= assignTangent(*h, *h * (mean / length));
        }
    }
    return changed;
}

bool editTangents(SplineCageData& cage, std::span<const u32> vertices, TangentMode mode,
                  f64 unitsPerMm, const SoftAnchor* anchor) {
    bool anyChanged = false;
    if (mode != TangentMode::Soft) {
        const f64 epsilon = 1e-12 * unitsPerMm;
        std::unordered_map<u32, TangentStar> stars;
        stars.reserve(std::min(vertices.size(), cage.vertices.size()));
        for (u32 v : vertices) if (v < cage.vertices.size()) stars.try_emplace(v);
        if (stars.empty()) return false;
        auto visit = [&](u32 v, Vec3d& h, bool outgoing, SplineSegment* segment) {
            auto it = stars.find(v);
            if (it == stars.end()) return;
            if (mode == TangentMode::Hard && segment && (!segment->hasSoft || segment->soft)) {
                segment->hasSoft = true;
                segment->soft = false;
                anyChanged = true;
            }
            anyChanged |= it->second.add(h, outgoing, segment != nullptr, mode, epsilon);
        };
        for (auto& s : cage.segments) {
            visit(s.a, s.ha, true, &s);
            visit(s.b, s.hb, false, &s);
        }
        for (auto& f : cage.freeHandles) {
            visit(f.vertex, f.in, false, nullptr);
            visit(f.vertex, f.out, true, nullptr);
        }
        for (auto& entry : stars) anyChanged |= entry.second.finish(epsilon);
        return anyChanged;
    }

    struct IncRef {
        u32 segIdx = 0u;
        bool isStart = true; // true = "a"/"ha", false = "b"/"hb"
        u32 other = 0u;
        bool usable = false;
        Vec3d chord{};
        Vec3d direction{};
        f64 length = 0.0;
        Vec3d projected{};
        f64 px = 0.0;
        f64 py = 0.0;
        f64 angle = 0.0;
    };

    std::vector<u32> orderedVerts;
    std::unordered_map<u32, std::vector<IncRef>> stars;
    stars.reserve(std::min(vertices.size(), cage.vertices.size()));
    for (u32 v : vertices)
        if (v < cage.vertices.size() && stars.try_emplace(v).second) orderedVerts.push_back(v);
    if (orderedVerts.empty()) return false;

    for (u32 i = 0; i < cage.segments.size(); ++i) {
        const auto& seg = cage.segments[i];
        auto itA = stars.find(seg.a);
        if (itA != stars.end()) itA->second.push_back({i, true, seg.b});
        auto itB = stars.find(seg.b);
        if (itB != stars.end()) itB->second.push_back({i, false, seg.a});
    }

    for (u32 vIdx : orderedVerts) {
        auto& inc = stars[vIdx];
        if (inc.empty()) continue;
        for (const auto& r : inc) {
            auto& segment = cage.segments[r.segIdx];
            if (!segment.hasSoft || !segment.soft) anyChanged = true;
            segment.hasSoft = segment.soft = true;
        }

        const Vec3d& sPos = cage.vertices[vIdx].pos;
        for (auto& r : inc) {
            const Vec3d ch = vsub(cage.vertices[r.other].pos, sPos);
            const f64 chLen = vlen(ch);
            const Vec3d h = r.isStart ? cage.segments[r.segIdx].ha : cage.segments[r.segIdx].hb;
            const f64 hLen = vlen(h);
            r.usable = hLen > std::max(1e-6 * unitsPerMm, 1e-8 * chLen);
            r.chord = unitSafe(ch);
            r.direction = unitSafe(r.usable ? h : ch);
            r.length = r.usable ? hLen : (chLen / 3.0);
        }
        std::sort(inc.begin(), inc.end(), [&](const IncRef& a, const IncRef& b) {
            const auto& sa = cage.segments[a.segIdx].id;
            const auto& sb = cage.segments[b.segIdx].id;
            if (sa != sb) return sa < sb;
            return (a.isStart ? 0 : 1) < (b.isStart ? 0 : 1);
        });

        bool allUsable = true;
        for (const auto& r : inc) if (!r.usable) { allUsable = false; break; }
        if (allUsable) {
            const size_t t = inc.size();
            bool alreadyGood = false;
            if (t < 2u) {
                alreadyGood = true;
            } else if (t == 2u) {
                alreadyGood = (vdot(inc[0].direction, inc[1].direction) < 0.0 &&
                               vlen(vcross(inc[0].direction, inc[1].direction)) < 1e-13);
            } else {
                const Vec3d& n0 = inc[0].direction;
                Vec3d nBest{0.0, 0.0, 0.0};
                for (size_t i = 1; i < t; ++i) {
                    const Vec3d c = vcross(n0, inc[i].direction);
                    if (vdot(c, c) > vdot(nBest, nBest)) nBest = c;
                }
                if (vdot(nBest, nBest) >= 1e-20) {
                    const Vec3d r = unitSafe(nBest);
                    bool coplanar = true;
                    for (const auto& q : inc) {
                        if (std::abs(vdot(r, q.direction)) > 1e-13) { coplanar = false; break; }
                    }
                    if (coplanar) {
                        const Vec3d sVec = vcross(r, n0);
                        std::vector<f64> angs;
                        angs.reserve(t);
                        for (const auto& q : inc) angs.push_back(std::atan2(vdot(q.direction, sVec), vdot(q.direction, n0)));
                        std::sort(angs.begin(), angs.end());
                        const f64 step = kTwoPi / static_cast<f64>(t);
                        bool even = true;
                        for (size_t i = 0; i < t; ++i) {
                            const f64 diff = (i + 1u < t) ? (angs[i + 1u] - angs[i]) : (angs[0] + kTwoPi - angs[i]);
                            if (std::abs(diff - step) >= 1e-13) { even = false; break; }
                        }
                        alreadyGood = even;
                    }
                }
            }
            if (alreadyGood) continue;
        }

        const size_t a = inc.size();
        i32 anchorIdx = -1;
        if (anchor && !anchor->segmentId.empty()) {
            for (size_t i = 0; i < a; ++i) {
                if (cage.segments[inc[i].segIdx].id == anchor->segmentId && inc[i].isStart == anchor->isStart) {
                    anchorIdx = static_cast<i32>(i);
                    break;
                }
            }
        }

        auto writeHandle = [&](const IncRef& r, const Vec3d& v) {
            auto& s = cage.segments[r.segIdx];
            anyChanged |= assignTangent(r.isStart ? s.ha : s.hb, v);
        };

        if (a == 1u) {
            writeHandle(inc[0], vmul(inc[0].direction, inc[0].length));
            continue;
        }
        if (a == 2u) {
            Vec3d dir;
            if (anchorIdx >= 0 && vdot(inc[anchorIdx].direction, inc[anchorIdx].direction) > 0.5) {
                dir = vmul(inc[anchorIdx].direction, anchorIdx == 0 ? 1.0 : -1.0);
            } else {
                dir = vsub(inc[0].direction, inc[1].direction);
            }
            if (vdot(dir, dir) < 1e-20) dir = vsub(inc[0].chord, inc[1].chord);
            if (vdot(dir, dir) < 1e-20) {
                const Vec3d& t = inc[0].direction;
                const Vec3d o0 = inc[0].isStart ? cage.segments[inc[0].segIdx].hb : cage.segments[inc[0].segIdx].ha;
                const Vec3d o1 = inc[1].isStart ? cage.segments[inc[1].segIdx].hb : cage.segments[inc[1].segIdx].ha;
                dir = vsub(o0, o1);
                dir = vsub(dir, vmul(t, vdot(dir, t)));
                // This last candidate is a difference of authored handles,
                // unlike the dimensionless unit directions tested above.
                if (vdot(dir, dir) < 1e-20 * unitsPerMm * unitsPerMm)
                    dir = orthoAxis(vdot(t, t) > 0.5 ? t : Vec3d{1.0, 0.0, 0.0});
            }
            dir = unitSafe(dir);
            writeHandle(inc[0], vmul(dir, inc[0].length));
            writeHandle(inc[1], vmul(dir, -inc[1].length));
            continue;
        }

        // Valence >= 3: 3x3 covariance PCA + 12-sweep Jacobi eigensolver
        Vec3d mean{0.0, 0.0, 0.0};
        for (const auto& q : inc) mean = vadd(mean, vmul(q.direction, 1.0 / static_cast<f64>(a)));
        f64 cov[9]{};
        for (const auto& q : inc) {
            const Vec3d d = vsub(q.direction, mean);
            const f64 dv[3] = {d.x, d.y, d.z};
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) cov[3 * r + c] += dv[r] * dv[c] / static_cast<f64>(a);
            }
        }
        f64 eigV[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        constexpr int kPairs[3][2] = {{0, 1}, {0, 2}, {1, 2}};
        for (int iter = 0; iter < 12; ++iter) {
            bool changed = false;
            for (const auto& pr : kPairs) {
                const int r = pr[0], c = pr[1];
                const f64 o = cov[3 * r + c];
                if (std::abs(o) <= 1e-15 * std::max(1.0, std::abs(cov[3 * r + r]) + std::abs(cov[3 * c + c]))) continue;
                changed = true;
                const f64 tau = (cov[3 * c + c] - cov[3 * r + r]) / (2.0 * o);
                const f64 t = (tau < 0.0 ? -1.0 : 1.0) / (std::abs(tau) + std::hypot(1.0, tau));
                const f64 cs = 1.0 / std::hypot(1.0, t);
                const f64 sn = t * cs;
                cov[3 * r + r] -= t * o;
                cov[3 * c + c] += t * o;
                cov[3 * r + c] = cov[3 * c + r] = 0.0;
                for (int k = 0; k < 3; ++k) {
                    if (k != r && k != c) {
                        const f64 vr = cov[3 * k + r], vc = cov[3 * k + c];
                        cov[3 * k + r] = cov[3 * r + k] = cs * vr - sn * vc;
                        cov[3 * k + c] = cov[3 * c + k] = sn * vr + cs * vc;
                    }
                    const f64 er = eigV[3 * k + r], ec = eigV[3 * k + c];
                    eigV[3 * k + r] = cs * er - sn * ec;
                    eigV[3 * k + c] = sn * er + cs * ec;
                }
            }
            if (!changed) break;
        }

        struct Eig { f64 val; Vec3d vec; };
        std::array<Eig, 3> eigs{{
            {cov[0], {eigV[0], eigV[3], eigV[6]}},
            {cov[4], {eigV[1], eigV[4], eigV[7]}},
            {cov[8], {eigV[2], eigV[5], eigV[8]}},
        }};
        std::sort(eigs.begin(), eigs.end(), [](const Eig& x, const Eig& y) { return x.val < y.val; });
        const f64 tolE = 1e-11 * std::max(1.0, eigs[2].val);
        std::vector<Vec3d> minSpace;
        for (const auto& e : eigs) if (e.val <= eigs[0].val + tolE) minSpace.push_back(e.vec);
        Vec3d normal = eigs[0].vec;
        if (minSpace.size() > 1u) {
            auto projMin = [&](const Vec3d& v) -> Vec3d {
                Vec3d out{0.0, 0.0, 0.0};
                for (const auto& bv : minSpace) out = vadd(out, vmul(bv, vdot(v, bv)));
                return out;
            };
            std::vector<Vec3d> cands;
            cands.reserve(a + 1u);
            cands.push_back(mean);
            for (size_t i = 0; i < a; ++i) cands.push_back(vcross(inc[i].direction, inc[(i + 1u) % a].direction));
            f64 bestL2 = 0.0;
            for (const auto& cv : cands) {
                const Vec3d pv = projMin(cv);
                const f64 l2 = vdot(pv, pv);
                if (l2 > bestL2 + 1e-20) { normal = pv; bestL2 = l2; }
            }
            if (bestL2 < 1e-20) {
                Vec3d seed{1.0, 0.0, 0.0};
                for (const auto& q : inc) if (vdot(q.direction, q.direction) > 0.5) { seed = q.direction; break; }
                normal = projMin(orthoAxis(seed));
                if (vdot(normal, normal) < 1e-20) normal = minSpace[0];
            }
        }
        normal = unitSafe(normal);
        const int domAxis = (std::abs(normal.x) >= std::abs(normal.y) && std::abs(normal.x) >= std::abs(normal.z))
                                ? 0 : (std::abs(normal.y) >= std::abs(normal.z) ? 1 : 2);
        if ((domAxis == 0 && normal.x < 0.0) || (domAxis == 1 && normal.y < 0.0) || (domAxis == 2 && normal.z < 0.0)) {
            normal = vmul(normal, -1.0);
        }

        auto projPlane = [&](const Vec3d& v) { return vsub(v, vmul(normal, vdot(v, normal))); };
        Vec3d uAxis{0.0, 0.0, 0.0};
        for (auto& q : inc) {
            q.projected = projPlane(q.direction);
            if (vdot(q.projected, q.projected) < 1e-20) q.projected = projPlane(q.chord);
            if (vdot(q.projected, q.projected) > vdot(uAxis, uAxis) + 1e-14) uAxis = q.projected;
        }
        if (vdot(uAxis, uAxis) < 1e-20) uAxis = orthoAxis(normal);
        uAxis = unitSafe(uAxis);
        const Vec3d vAxis = unitSafe(vcross(normal, uAxis));

        for (auto& q : inc) {
            q.px = vdot(q.projected, uAxis);
            q.py = vdot(q.projected, vAxis);
            q.angle = std::atan2(q.py, q.px);
        }
        std::sort(inc.begin(), inc.end(), [&](const IncRef& x, const IncRef& y) {
            if (x.angle != y.angle) return x.angle < y.angle;
            const auto& sx = cage.segments[x.segIdx].id;
            const auto& sy = cage.segments[y.segIdx].id;
            if (sx != sy) return sx < sy;
            return (x.isStart ? 0 : 1) < (y.isStart ? 0 : 1);
        });

        const f64 step = kTwoPi / static_cast<f64>(a);
        f64 sumC = 0.0, sumS = 0.0;
        for (size_t i = 0; i < a; ++i) {
            const f64 ca = std::cos(static_cast<f64>(i) * step);
            const f64 sa = std::sin(static_cast<f64>(i) * step);
            sumC += inc[i].px * ca + inc[i].py * sa;
            sumS += inc[i].py * ca - inc[i].px * sa;
        }
        f64 baseAng = std::hypot(sumC, sumS) > 1e-14 ? std::atan2(sumS, sumC) : inc[0].angle;
        if (anchor && !anchor->segmentId.empty()) {
            for (size_t i = 0; i < a; ++i) {
                if (cage.segments[inc[i].segIdx].id == anchor->segmentId && inc[i].isStart == anchor->isStart) {
                    if (vdot(inc[i].projected, inc[i].projected) > 1e-20) {
                        baseAng = inc[i].angle - static_cast<f64>(i) * step;
                    }
                    break;
                }
            }
        }
        for (size_t i = 0; i < a; ++i) {
            const f64 ang = baseAng + static_cast<f64>(i) * step;
            const Vec3d hDir = vadd(vmul(uAxis, std::cos(ang)), vmul(vAxis, std::sin(ang)));
            writeHandle(inc[i], vmul(hDir, inc[i].length));
        }
    }
    return anyChanged;
}

IdCage::IdCage(const SplineCageData& src, bool includeCells) {
    auto& d = *this;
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
        IdSegment ds{};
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
        IdSequence dq{};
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
    if (includeCells && !src.sourceCells.empty()) {
        d.hasSourceCells = true;
        d.sourceCells.reserve(src.sourceCells.size());
        for (const auto& c : src.sourceCells) {
            IdCell dc{};
            dc.gridKind = c.gridKind;
            dc.hasPlanar = c.hasPlanar;
            dc.planar = c.planar;
            dc.loops.reserve(c.loops.size());
            for (const auto& loop : c.loops) {
                std::vector<IdLoopRef> dl;
                dl.reserve(loop.size());
                for (const auto& r : loop) {
                    if (r.edge < src.segments.size()) dl.push_back({src.segments[r.edge].id, r.reversed});
                }
                dc.loops.push_back(std::move(dl));
            }
            d.sourceCells.push_back(std::move(dc));
        }
    }
}

SplineCageData IdCage::toIndexed() const {
    const auto& d = *this;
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

namespace {

// Endpoint slots are local to the selected spans, even in a large cage.
// Walking numeric links keeps order independent of either map's iteration.
struct SequenceGraph {
    struct Ends { u32 a, b; };
    struct Incident { u32 first = kInvalidU32, second = kInvalidU32; bool branch = false; };
    struct Step { u32 edge; bool reversed; };
    std::vector<Ends> edges;
    std::vector<Incident> vertices;
    std::vector<u8> visited;
    bool branched = false;

    void connect(u32 a, u32 b) {
        const auto slot = static_cast<u32>(edges.size());
        edges.push_back({a, b});
        for (u32 v : {a, b}) {
            auto& refs = vertices[v];
            if (refs.first == kInvalidU32) refs.first = slot;
            else if (refs.second == kInvalidU32) refs.second = slot;
            else refs.branch = branched = true;
        }
    }

    // The first unused incident fixes direction on closed paths, including
    // a pair of parallel spans. A visited edge also terminates a short cycle.
    void walk(u32 vertex, std::vector<Step>& steps) {
        while (true) {
            const auto& refs = vertices[vertex];
            const u32 slot = !visited[refs.first] ? refs.first : refs.second;
            if (slot == kInvalidU32 || visited[slot]) return;
            visited[slot] = 1;
            const auto [a, b] = edges[slot];
            const bool reverse = a != vertex;
            steps.push_back({slot, reverse});
            vertex = reverse ? a : b;
        }
    }

    const char* order(std::vector<Step>& steps, bool& closed) {
        if (edges.empty()) return "no-segments";
        if (branched) return "branched-selection";
        u32 ends = 0, start = edges.front().a;
        for (u32 i = 0; i < vertices.size(); ++i) {
            if (vertices[i].second == kInvalidU32 && ++ends == 1) start = i;
        }
        if (ends && ends != 2) return "disconnected-selection";
        steps.reserve(edges.size());
        visited.resize(edges.size());
        walk(start, steps);
        if (steps.size() != edges.size()) return "disconnected-selection";
        closed = ends == 0;
        return nullptr;
    }
};

template<class Cage, class Key>
SetSequenceResult applySequence(Cage& cage, const std::vector<Key>& keys, u32 nextId) {
    SetSequenceResult res;
    std::vector<Key> picked;
    std::unordered_set<Key> selected;
    SequenceGraph graph;
    using Vertex = decltype(cage.segments.at(Key{}).a);
    std::unordered_map<Vertex, u32> slots;
    slots.reserve(keys.size() + 1);
    graph.edges.reserve(keys.size());
    graph.vertices.reserve(keys.size() + 1);
    auto slot = [&](const Vertex& v) {
        const auto [it, inserted] = slots.try_emplace(v, static_cast<u32>(slots.size()));
        if (inserted) graph.vertices.emplace_back();
        return it->second;
    };
    for (const auto& key : keys) {
        if (!selected.insert(key).second) continue;
        picked.push_back(key);
        const auto& s = cage.segments.at(key);
        const u32 a = slot(s.a);
        graph.connect(a, slot(s.b));
    }

    std::vector<SequenceGraph::Step> steps;
    bool closed = false;
    if (const auto* reason = graph.order(steps, closed)) {
        res.reason = reason;
        return res;
    }
    const auto target = cage.segments.at(picked.front()).sequence;
    if (std::none_of(cage.sequences.begin(), cage.sequences.end(), [&](const auto& q) { return q.id == target; })) {
        res.reason = "missing-sequence";
        return res;
    }

    // Validate the whole path before consuming IDs or changing any handle.
    cage.nextId = nextId;
    std::unordered_set<Key> flipped;
    std::vector<Key> ordered;
    ordered.reserve(picked.size());
    res.segments.reserve(picked.size());
    for (const auto [index, reversed] : steps) {
        const auto& key = picked[index];
        auto& s = cage.segments.at(key);
        ordered.push_back(key);
        res.segments.push_back(s.id);
        if (reversed) {
            std::swap(s.a, s.b);
            std::swap(s.ha, s.hb);
            flipped.insert(key);
        }
    }
    if (!flipped.empty()) {
        for (auto& cell : cage.sourceCells) for (auto& loop : cell.loops) for (auto& ref : loop) {
            if (flipped.contains(ref.edge)) ref.reversed = !ref.reversed;
        }
    }

    decltype(cage.sequences) result;
    result.reserve(cage.sequences.size() + 2);
    auto emit = [&](std::string id, std::vector<Key> chain, bool loop) {
        auto& q = result.emplace_back();
        q.id = std::move(id);
        q.closed = loop;
        q.first = cage.segments.at(chain.front()).a;
        q.segments = std::move(chain);
        for (const auto& key : q.segments) cage.segments.at(key).sequence = q.id;
    };
    for (auto& q : cage.sequences) {
        const auto& ids = q.segments;
        const auto hit = std::find_if(ids.begin(), ids.end(), [&](const auto& key) { return selected.contains(key); });
        if (hit == ids.end()) {
            result.push_back(std::move(q));
            continue;
        }
        bool keepId = q.id != target;
        if (!keepId) emit(target, std::move(ordered), closed);

        // A surviving run crossing a closed seam owns the first remaining
        // sequence. Read its tail first, then visit the other runs in order.
        auto end = ids.end();
        std::vector<Key> run;
        if (q.closed && hit != ids.begin()) {
            while (end != hit && !selected.contains(*(end - 1))) --end;
            run.insert(run.end(), end, ids.end());
        }
        auto flush = [&] {
            if (run.empty()) return;
            emit(keepId ? q.id : nextBase36Id(cage.nextId, 'q'), std::move(run), false);
            run.clear();
            keepId = false;
        };
        for (auto it = ids.begin(); it != end; ++it) {
            if (selected.contains(*it)) flush();
            else run.push_back(*it);
        }
        flush();
    }
    cage.sequences = std::move(result);
    res.ok = true;
    res.closed = closed;
    res.sequence = target;
    return res;
}

} // namespace

bool planSplineCopies(std::span<u32> rows) {
    if (rows.empty() || rows.size() % 2 || rows.size() > kInvalidU32) return false;
    const auto count = static_cast<u32>(rows.size() / 2);
    SequenceGraph graph;
    graph.edges.reserve(count);
    graph.vertices.resize(rows.size());
    graph.visited.resize(count);
    for (u32 i = 0; i < count; ++i) {
        const u32 a = rows[2 * i], b = rows[2 * i + 1];
        if (a >= rows.size() || b >= rows.size() || a == b) return false;
        graph.connect(a, b);
    }

    // Set Sequence rejects an entire branched component. Those spans keep
    // their own provisional sequences, including the distant ends of arms.
    std::vector<u8> separate;
    if (graph.branched) {
        separate.resize(count);
        std::vector<u32> pending;
        auto mark = [&](u32 i) {
            if (i != kInvalidU32 && !separate[i]) {
                separate[i] = 1;
                pending.push_back(i);
            }
        };
        for (u32 i = 0; i < count; ++i) {
            const auto [a, b] = graph.edges[i];
            if (graph.vertices[a].branch || graph.vertices[b].branch) mark(i);
        }
        while (!pending.empty()) {
            const auto [a, b] = graph.edges[pending.back()];
            pending.pop_back();
            for (u32 v : {a, b}) {
                mark(graph.vertices[v].first);
                mark(graph.vertices[v].second);
            }
        }
    }

    // Match the first endpoint discovered by insertion-order expansion
    // from the seed. A drop in edge index costs one more sweep. Follow each
    // arm once instead of repeatedly scanning the remaining selection.
    struct End { u32 vertex, sweep, edge; };
    auto follow = [&](u32 seed, u32 v) -> End {
        u32 sweep = 0, prev = seed;
        while (true) {
            const auto& refs = graph.vertices[v];
            if (refs.second == kInvalidU32) return {v, sweep, prev};
            const u32 next = refs.first == prev ? refs.second : refs.first;
            if (next == seed) return {kInvalidU32, 0, 0};
            if (next < prev) ++sweep;
            const auto [a, b] = graph.edges[next];
            v = v == a ? b : a;
            prev = next;
        }
    };
    std::vector<SequenceGraph::Step> steps;
    u32 out = 0;
    for (u32 i = 0; i < count; ++i) {
        if (graph.visited[i]) continue;
        if (graph.branched && separate[i]) {
            rows[out++] = i;
            rows[out++] = i;
            continue;
        }
        const auto [a, b] = graph.edges[i];
        const auto left = follow(i, a);
        const bool closed = left.vertex == kInvalidU32;
        u32 start = a;
        if (!closed) {
            const auto right = follow(i, b);
            start = std::pair{left.sweep, left.edge} <= std::pair{right.sweep, right.edge}
                ? left.vertex : right.vertex;
        }
        steps.clear();
        graph.walk(start, steps);
        for (const auto [edge, reversed] : steps) {
            rows[out++] = edge | (reversed ? kCopyFlag : 0);
            rows[out++] = i | (closed ? kCopyFlag : 0);
        }
    }
    return true;
}

SetSequenceResult setSegmentsAsSequence(SplineCageData& cage,
                                        const std::vector<std::string>& segmentIds) {
    std::unordered_map<std::string_view, u32> byId;
    byId.reserve(cage.segments.size());
    for (u32 i = 0; i < cage.segments.size(); ++i) byId.emplace(cage.segments[i].id, i);
    std::vector<u32> keys;
    keys.reserve(segmentIds.size());
    for (const auto& id : segmentIds) {
        const auto it = byId.find(id);
        if (it != byId.end()) keys.push_back(it->second);
    }
    return applySequence(cage, keys, syncSplineNextId(cage));
}

bool IdCage::setSegmentsAsSequence(const std::vector<std::string>& ids, std::string* reason) {
    std::vector<std::string> keys;
    keys.reserve(ids.size());
    for (const auto& id : ids) if (segments.contains(id)) keys.push_back(id);
    const auto result = applySequence(*this, keys, nextId);
    if (!result.ok && reason) *reason = result.reason;
    return result.ok;
}

SplineTopologyResult resolveSplineTopology(const SplineCageData& cage) {
    SplineTopologyResult res;
    struct AdjItem { std::string sid; u32 segIdx; u32 other; };
    std::vector<std::vector<AdjItem>> adj(cage.vertices.size());
    std::unordered_map<std::string, u32> segById;
    segById.reserve(cage.segments.size());
    for (u32 i = 0; i < cage.segments.size(); ++i) {
        const auto& s = cage.segments[i];
        segById.emplace(s.id, i);
        if (s.a < cage.vertices.size() && s.b < cage.vertices.size()) {
            adj[s.a].push_back({s.id, i, s.b});
            adj[s.b].push_back({s.id, i, s.a});
        }
    }
    for (auto& list : adj) {
        std::sort(list.begin(), list.end(), [](const AdjItem& a, const AdjItem& b) { return a.sid < b.sid; });
    }

    // BFS connected components
    struct CompIdx { std::vector<u32> verts; std::vector<u32> edges; };
    std::vector<CompIdx> comps;
    std::vector<u8> visited(cage.vertices.size(), 0u);
    for (u32 startV = 0; startV < cage.vertices.size(); ++startV) {
        if (visited[startV] || adj[startV].empty()) continue;
        CompIdx ci;
        std::unordered_set<u32> edgeSet;
        std::queue<u32> q;
        visited[startV] = 1u;
        q.push(startV);
        while (!q.empty()) {
            const u32 cur = q.front();
            q.pop();
            ci.verts.push_back(cur);
            for (const auto& a : adj[cur]) {
                if (edgeSet.insert(a.segIdx).second) ci.edges.push_back(a.segIdx);
                if (!visited[a.other]) {
                    visited[a.other] = 1u;
                    q.push(a.other);
                }
            }
        }
        TopologyComponent tc;
        tc.vertices.reserve(ci.verts.size());
        for (u32 v : ci.verts) tc.vertices.push_back(cage.vertices[v].id);
        tc.edges.reserve(ci.edges.size());
        for (u32 e : ci.edges) tc.edges.push_back(cage.segments[e].id);
        res.components.push_back(std::move(tc));
        comps.push_back(std::move(ci));
    }

    auto extractSimpleContour = [&](const CompIdx& c, TopologyContour& outC) -> bool {
        if (c.edges.size() != c.verts.size() || c.verts.empty()) return false;
        for (u32 v : c.verts) if (adj[v].size() != 2u) return false;
        u32 startV = c.verts[0];
        for (u32 v : c.verts) {
            if (cage.vertices[v].id < cage.vertices[startV].id) startV = v;
        }
        std::vector<u32> cycleVerts = {startV};
        std::unordered_set<u32> usedEdges;
        u32 cur = startV;
        u32 prev = kInvalidU32;
        while (usedEdges.size() < c.edges.size()) {
            const AdjItem* pick = nullptr;
            for (const auto& a : adj[cur]) {
                if (!usedEdges.contains(a.segIdx) && a.other != prev) { pick = &a; break; }
            }
            if (!pick) {
                for (const auto& a : adj[cur]) {
                    if (!usedEdges.contains(a.segIdx)) { pick = &a; break; }
                }
            }
            if (!pick) return false;
            usedEdges.insert(pick->segIdx);
            prev = cur;
            cur = pick->other;
            if (cur == startV) break;
            cycleVerts.push_back(cur);
        }
        if (cur != startV || usedEdges.size() != c.edges.size()) return false;

        std::vector<TopologyEdgeRef> edgeRefs;
        edgeRefs.reserve(cycleVerts.size());
        std::unordered_set<u32> used2;
        for (size_t i = 0; i < cycleVerts.size(); ++i) {
            const u32 o = cycleVerts[i];
            const u32 a = cycleVerts[(i + 1u) % cycleVerts.size()];
            const AdjItem* pick = nullptr;
            for (const auto& item : adj[o]) {
                if (item.other == a && !used2.contains(item.segIdx)) { pick = &item; break; }
            }
            if (!pick) return false;
            used2.insert(pick->segIdx);
            const auto& seg = cage.segments[pick->segIdx];
            edgeRefs.push_back({seg.id, cage.vertices[o].id, cage.vertices[a].id, seg.a != o});
        }

        std::vector<std::string> vIds;
        vIds.reserve(cycleVerts.size());
        for (u32 v : cycleVerts) vIds.push_back(cage.vertices[v].id);
        outC.id = "cell:" + canonicalCycleKey(vIds);
        outC.vertices = std::move(vIds);
        outC.edges = std::move(edgeRefs);
        const auto ctrlPts = gatherContourControlPoints(cage, segById, outC.edges);
        outC.hasPlane = fitTopologyPlane(ctrlPts, outC.plane);
        outC.planar = outC.hasPlane && outC.plane.planar;
        return true;
    };

    bool anyNonContour = false;
    for (const auto& c : comps) {
        TopologyContour tc;
        if (extractSimpleContour(c, tc)) {
            res.contours.push_back(std::move(tc));
        } else {
            anyNonContour = true;
        }
    }

    if (anyNonContour) {
        cage_resolver::ResolveOptions rOpts{};
        cage_resolver::ResolveResult rr;
        std::string err;
        if (!cage_resolver::resolveCage(cage, rOpts, rr, &err)) {
            res.warnings.push_back(err.empty() ? "cage cells unresolved" : err);
        } else {
            for (const auto& fill : rr.fills) {
                TopologyPatchCell pc;
                pc.id = std::to_string(fill.id);
                pc.planar = fill.planar;
                pc.loops.resize(fill.loops.size());
                for (size_t li = 0; li < fill.loops.size(); ++li) {
                    pc.loops[li].reserve(fill.loops[li].size());
                    for (const auto& r : fill.loops[li]) {
                        const auto& seg = cage.segments[r.edge];
                        pc.loops[li].push_back({
                            seg.id,
                            cage.vertices[r.reversed ? seg.b : seg.a].id,
                            cage.vertices[r.reversed ? seg.a : seg.b].id,
                            r.reversed,
                        });
                    }
                }
                if (!pc.loops.empty()) {
                    pc.edges = pc.loops[0];
                    pc.vertices.reserve(pc.edges.size());
                    for (const auto& e : pc.edges) pc.vertices.push_back(e.from);
                }
                if (pc.planar) {
                    const auto ctrlPts = gatherContourControlPoints(cage, segById, pc.edges);
                    pc.hasPlane = fitTopologyPlane(ctrlPts, pc.plane);
                }
                res.patchCells.push_back(std::move(pc));
            }
            if (res.patchCells.empty()) res.warnings.push_back("cage cells unresolved");
        }
    }
    return res;
}

namespace {
using ValidationIndex = std::unordered_map<std::string_view, size_t>;
constexpr size_t noRow = size_t(-1);

// Only the wire representation has string references. An indexed cage
// already names the exact row, including when two point positions coincide.
size_t validationRow(const ValidationIndex& ids, const std::string& id, size_t) {
    auto it = ids.find(id);
    return it == ids.end() ? noRow : it->second;
}
size_t validationRow(const ValidationIndex&, u32 row, size_t count) {
    return row < count ? row : noRow;
}

constexpr f64 knotTolerance = 1e-10;
bool sameKnot(Vec3d a, Vec3d b) { return vdist(a, b) <= knotTolerance; }

// Consecutive coincident samples coalesce to the last point of their run.
// Only the first run, the last run and its predecessor can affect the seam.
// Visit them from the two ends without tessellating the interior of a path.
template<class Sample>
bool duplicateSeam(size_t count, f64 closureTolerance, Sample sample) {
    std::vector<spline_sampling::SampledCubicPoint> points;
    std::optional<Vec3d> first, last;
    std::pair<size_t, size_t> firstEnd{};
    for (size_t i = 0; i < count; ++i) {
        sample(i, points);
        size_t k = i ? 1 : 0;
        for (; k < points.size(); ++k) {
            if (first && !sameKnot(*first, points[k].position)) break;
            first = points[k].position;
            firstEnd = {i, k};
        }
        if (k < points.size()) break;
    }
    for (size_t i = count; i-- > firstEnd.first;) {
        sample(i, points);
        for (size_t k = points.size(); k > (i ? 1u : 0u);) {
            const Vec3d p = points[--k].position;
            if (std::pair{i, k} == firstEnd || !first) return false;
            if (!last) {
                if (vdist(*first, p) > closureTolerance) return false;
            } else if (!sameKnot(p, *last)) return sameKnot(p, *first);
            last = p;
        }
    }
    return false;
}

template<class Cage>
SplineValidationResult checkSpline(const Cage& cage, bool report, bool generated) {
    constexpr bool raw = std::is_same_v<Cage, RawValidationCage>;
    SplineValidationResult res;
    ValidationIndex vertices, edges;
    const size_t nv = cage.vertices.size(), ns = cage.segments.size();
    if (!generated) {
        vertices.reserve(nv);
        edges.reserve(ns);
    }
    auto vertex = [&](const auto& id) { return validationRow(vertices, id, nv); };
    auto edge = [&](const auto& id) { return validationRow(edges, id, ns); };
    const auto finiteVertex = [](const auto& v) {
        if constexpr (raw) if (!v.validFinite) return false;
        return isFinitePt(v.pos);
    };
    const auto finiteHandles = [](const auto& s) {
        if constexpr (raw) if (!s.validHandles) return false;
        return isFinitePt(s.ha) && isFinitePt(s.hb);
    };
    for (size_t i = 0; i < nv; ++i) {
        const auto& v = cage.vertices[i];
        if (!generated && !vertices.emplace(v.id, i).second)
            res.errors.push_back("duplicate vertex id " + v.id);
        if (!finiteVertex(v)) res.errors.push_back("vertex " + v.id + " is not finite");
    }
    for (const auto& h : cage.freeHandles) {
        const auto row = [&] {
            if constexpr (raw) return vertex(h.vertexId);
            else return vertex(h.vertex);
        }();
        const auto name = [&]() -> std::string {
            if constexpr (raw) return h.vertexId;
            else return row == noRow ? "<missing>" : cage.vertices[row].id;
        };
        const bool valid = [&] {
            if constexpr (raw) return h.valid;
            else return isFinitePt(h.in) && isFinitePt(h.out);
        }();
        if (row == noRow) res.errors.push_back("free handles reference missing vertex " + name());
        if (!valid) res.errors.push_back("vertex " + name() + " has invalid free handles");
    }
    std::vector<u8> used(nv);
    for (size_t i = 0; i < ns; ++i) {
        const auto& s = cage.segments[i];
        if (!generated && !edges.emplace(s.id, i).second)
            res.errors.push_back("duplicate segment id " + s.id);
        const auto a = vertex(s.a), b = vertex(s.b);
        if (a == noRow || b == noRow) res.errors.push_back("segment " + s.id + " has missing endpoint");
        if (s.a == s.b) res.errors.push_back("segment " + s.id + " is a self loop");
        if (!finiteHandles(s)) res.errors.push_back("segment " + s.id + " has invalid handles");
        if (a != noRow) used[a] = 1;
        if (b != noRow) used[b] = 1;
    }
    for (size_t i = 0; i < nv; ++i) {
        const auto& v = cage.vertices[i];
        if (!used[generated ? i : vertices.at(v.id)]) res.errors.push_back("vertex " + v.id + " is orphaned");
    }
    std::unordered_set<std::string_view> seqIds;
    if (!generated) seqIds.reserve(cage.sequences.size());
    for (const auto& q : cage.sequences) {
        if (!generated && !seqIds.emplace(q.id).second) res.errors.push_back("duplicate sequence id " + q.id);
        if (q.segments.empty()) {
            if (report) res.warnings.push_back("sequence " + q.id + " is empty");
            continue;
        }
        for (const auto& id : q.segments) if (edge(id) == noRow) {
            if constexpr (raw) res.errors.push_back("sequence " + q.id + " references " + id);
            else res.errors.push_back("sequence " + q.id + " references <missing>");
        }
        const auto first = edge(q.segments.front());
        auto prev = first;
        for (size_t j = 1; j < q.segments.size(); ++j) {
            const auto at = edge(q.segments[j]);
            if (prev != noRow && at != noRow && cage.segments[prev].b != cage.segments[at].a)
                res.errors.push_back("sequence " + q.id + " is discontinuous at " + std::to_string(j));
            prev = at;
        }
        if (first == noRow) continue;
        const auto& a = cage.segments[first].a;
        bool badFirst = q.first != a;
        if constexpr (raw) badFirst |= !q.hasFirst;
        if (badFirst) res.errors.push_back("sequence " + q.id + " has invalid first point");
        if (q.closed && prev != noRow && cage.segments[prev].b != a)
            res.errors.push_back("sequence " + q.id + " is not geometrically closed");
    }
    if (!report && !res.errors.empty()) return res;
    const auto angle = cage.approxAngle > 0.0 && std::isfinite(cage.approxAngle) ? cage.approxAngle : 10.0;
    std::vector<spline_sampling::SampledCubicPoint> sampled;
    std::vector<Vec3d> points;
    for (const auto& q : cage.sequences) {
        if (!report && !q.closed) continue;
        auto sample = [&](size_t i, auto& out) {
            out.clear();
            const auto e = edge(q.segments[i]);
            if (e == noRow) return;
            const auto& s = cage.segments[e];
            const auto a = vertex(s.a), b = vertex(s.b);
            if (a == noRow || b == noRow || !finiteHandles(s) ||
                !finiteVertex(cage.vertices[a]) || !finiteVertex(cage.vertices[b])) return;
            f64 degrees;
            if constexpr (raw) degrees = s.hasApproxAngle ? s.approxAngle : angle;
            else degrees = s.approxAngle.value_or(angle);
            if (generated) {
                degrees = std::clamp(spline_sampling::normalizeAngleDeg(degrees), 1., 180.);
            } else if (!std::isfinite(degrees) || degrees <= 0.) degrees = angle;
            spline_sampling::sampleCubicSegment(cage.vertices[a].pos, cage.vertices[b].pos, s.ha, s.hb, degrees, out);
        };
        bool duplicate;
        if (report) {
            points.clear();
            for (size_t i = 0; i < q.segments.size(); ++i) {
                sample(i, sampled);
                for (size_t k = i ? 1 : 0; k < sampled.size(); ++k) {
                    const Vec3d p = sampled[k].position;
                    if (!points.empty() && sameKnot(points.back(), p)) points.back() = p;
                    else points.push_back(p);
                }
            }
            if (q.closed && points.size() > 1 && vdist(points.front(), points.back()) <= 1e-7) points.pop_back();
            for (size_t i = 1; i < points.size(); ++i) {
                if (sameKnot(points[i - 1], points[i]))
                    res.warnings.push_back("sequence " + q.id + " has duplicate approximation points");
            }
            duplicate = q.closed && points.size() > 1 && sameKnot(points.front(), points.back());
            res.approximationPoints += static_cast<u32>(points.size());
        } else {
            duplicate = duplicateSeam(q.segments.size(), generated ? knotTolerance : 1e-7, sample);
        }
        if (duplicate) res.errors.push_back("sequence " + q.id + " duplicates its first approximation point");
    }
    res.ok = res.errors.empty();
    res.vertices = static_cast<u32>(nv);
    res.segments = static_cast<u32>(ns);
    res.sequences = static_cast<u32>(cage.sequences.size());
    return res;
}
} // namespace

SplineValidationResult validateSplineRaw(const RawValidationCage& raw) {
    return checkSpline(raw, true, false);
}

SplineValidationResult validateSpline(const SplineCageData& cage) {
    return checkSpline(cage, true, false);
}

bool validateSplineEdit(const SplineCageData& cage, std::string* error, bool generated) {
    const auto checked = checkSpline(cage, false, generated);
    if (!checked.ok && error) *error = checked.errors.front();
    return checked.ok;
}

u32 applySplineCopyOrExtrude(SplineCageData& cage,
                             const SplineCopyExtrudeArgs& args,
                             SplineExtrudeResult& out,
                             std::string* outError) {
    out = {};
    const u32 nVerts = static_cast<u32>(cage.vertices.size());
    const u32 nSegs  = static_cast<u32>(cage.segments.size());
    std::vector<SplineCell> resolvedCells;
    if (cage.sourceCells.empty() && (!args.selCells.empty() || (args.extrude && !args.appendLegacyWallCells))) {
        resolvedCells = cage_resolver::resolveCageCells(cage);
    }
    const std::vector<SplineCell>& activeCells = cage.sourceCells.empty() ? resolvedCells : cage.sourceCells;
    const u32 nCells = static_cast<u32>(activeCells.size());
    if (args.hasShift && !isFinitePt(args.shiftLocal)) {
        if (outError) *outError = "Extrude shift must be finite";
        return 2u;
    }

    std::vector<u32> edges;
    std::unordered_set<u32> edgeSet;
    std::unordered_set<u32> chosenCells;
    std::vector<u32> chosenCellOrder;

    for (u32 s : args.selSegs) {
        if (s >= nSegs) {
            if (outError) *outError = "Spline segment index out of range";
            return 2u;
        }
        if (edgeSet.insert(s).second) edges.push_back(s);
    }
    for (u32 c : args.selCells) {
        if (c >= nCells) {
            if (outError) *outError = "Spline cell index out of range";
            return 2u;
        }
        if (chosenCells.insert(c).second) chosenCellOrder.push_back(c);
        for (const auto& loop : activeCells[c].loops) {
            for (const auto& er : loop) {
                if (er.edge < nSegs && edgeSet.insert(er.edge).second) {
                    edges.push_back(er.edge);
                }
            }
        }
    }
    for (u32 v : args.selVerts) {
        if (v >= nVerts) {
            if (outError) *outError = "Spline vertex index out of range";
            return 2u;
        }
    }

    if (edges.empty() && args.selVerts.size() >= 2u) {
        std::unordered_set<u32> vset(args.selVerts.begin(), args.selVerts.end());
        for (u32 i = 0; i < nSegs; ++i) {
            const auto& e = cage.segments[i];
            if (vset.contains(e.a) && vset.contains(e.b)) {
                if (edgeSet.insert(i).second) edges.push_back(i);
            }
        }
    }

    if (edges.empty()) {
        return 1u; // NoOp
    }

    if (args.extrude && !args.appendLegacyWallCells) {
        for (u32 ci = 0; ci < nCells; ++ci) {
            const auto& cell = activeCells[ci];
            if (cell.loops.empty()) continue;
            bool allCovered = true;
            for (const auto& loop : cell.loops) {
                for (const auto& er : loop) {
                    if (!edgeSet.contains(er.edge)) { allCovered = false; break; }
                }
                if (!allCovered) break;
            }
            if (allCovered && chosenCells.insert(ci).second) {
                chosenCellOrder.push_back(ci);
            }
        }
    }

    std::vector<u32> plan;
    plan.reserve(2u * edges.size());
    std::unordered_map<u32, u32> planSlot;
    u32 nextPlanSlot = 0u;
    auto internPlan = [&](u32 v) -> u32 {
        auto [it, added] = planSlot.try_emplace(v, nextPlanSlot);
        if (added) ++nextPlanSlot;
        return it->second;
    };
    for (u32 ei : edges) {
        const auto& e = cage.segments[ei];
        if (e.a >= nVerts || e.b >= nVerts) {
            if (outError) *outError = "Spline segment endpoint out of range";
            return 2u;
        }
        plan.push_back(internPlan(e.a));
        plan.push_back(internPlan(e.b));
    }
    if (!planSplineCopies(plan)) {
        if (outError) *outError = "Invalid spline copy plan";
        return 2u;
    }

    // Preserve selVerts order first (including isolated vertices), then remaining edge endpoints in edge order.
    std::vector<u32> vertices;
    std::unordered_map<u32, u32> vSlot;
    auto addVert = [&](u32 v) {
        const auto [it, added] = vSlot.try_emplace(v, static_cast<u32>(vertices.size()));
        if (added) vertices.push_back(v);
        return it->second;
    };
    for (u32 v : args.selVerts) addVert(v);
    for (u32 ei : edges) {
        addVert(cage.segments[ei].a);
        addVert(cage.segments[ei].b);
    }

    if (args.hasShift) {
        for (u32 v : vertices) {
            if (!isFinitePt(cage.vertices[v].pos + args.shiftLocal)) {
                if (outError) *outError = "Extruded vertex position exceeds finite range";
                return 2u;
            }
        }
    }

    SplineCageData work = cage;
    const u32 firstPoint = static_cast<u32>(work.vertices.size());
    const u32 firstEdge  = static_cast<u32>(work.segments.size());
    work.nextId = syncSplineNextId(work);

    work.vertices.reserve(work.vertices.size() + vertices.size());
    for (u32 v : vertices) {
        const Vec3d p = work.vertices[v].pos;
        work.vertices.push_back({nextBase36Id(work.nextId, 'v'), args.hasShift ? (p + args.shiftLocal) : p});
    }

    const size_t freeCount = work.freeHandles.size();
    for (size_t i = 0; i < freeCount; ++i) {
        auto h = work.freeHandles[i];
        if (auto it = vSlot.find(h.vertex); it != vSlot.end()) {
            h.vertex = firstPoint + it->second;
            work.freeHandles.push_back(h);
        }
    }

    std::vector<std::string> owners;
    owners.reserve(edges.size());
    std::vector<std::pair<std::string, std::string>> edgeCopies;
    edgeCopies.reserve(edges.size());
    std::unordered_map<u32, u32> origToCopyEdge;
    origToCopyEdge.reserve(edges.size() * 2u + 1u);

    work.segments.reserve(work.segments.size() + edges.size() + (args.extrude ? vertices.size() : 0u));
    for (u32 idx = 0; idx < static_cast<u32>(edges.size()); ++idx) {
        const u32 ei = edges[idx];
        auto copy = work.segments[ei];
        const std::string origId = copy.id;
        owners.push_back(nextBase36Id(work.nextId, 'q'));
        copy.id = nextBase36Id(work.nextId, 's');
        copy.a  = firstPoint + vSlot.at(copy.a);
        copy.b  = firstPoint + vSlot.at(copy.b);
        const u32 newIdx = firstEdge + idx;
        edgeCopies.emplace_back(origId, copy.id);
        origToCopyEdge.emplace(ei, newIdx);
        work.segments.push_back(std::move(copy));
    }

    u32 lastSeed = kInvalidU32;
    for (size_t i = 0; i < plan.size(); i += 2u) {
        const u32 index = firstEdge + (plan[i] & ~kCopyFlag);
        const u32 seed  = plan[i + 1u] & ~kCopyFlag;
        auto& copy = work.segments[index];
        if (plan[i] & kCopyFlag) {
            std::swap(copy.a, copy.b);
            std::swap(copy.ha, copy.hb);
        }
        if (seed != lastSeed) {
            lastSeed = seed;
            work.sequences.push_back({std::move(owners[seed]), (plan[i + 1u] & kCopyFlag) != 0u, copy.a, {}});
        }
        auto& q = work.sequences.back();
        q.segments.push_back(index);
        copy.sequence = q.id;
    }

    std::vector<std::string> createdEdgeIds;
    createdEdgeIds.reserve(edges.size());
    for (u32 i = 0; i < static_cast<u32>(edges.size()); ++i) {
        createdEdgeIds.push_back(work.segments[firstEdge + i].id);
    }

    std::vector<std::string> createdVertIds;
    createdVertIds.reserve(vertices.size());
    for (u32 i = 0; i < static_cast<u32>(vertices.size()); ++i) {
        createdVertIds.push_back(work.vertices[firstPoint + i].id);
    }

    u32 railCount = 0u;
    if (args.extrude && args.appendLegacyWallCells) {
        const u32 firstRail = static_cast<u32>(work.segments.size());
        for (u32 i = 0; i < static_cast<u32>(vertices.size()); ++i) {
            std::string qid = nextBase36Id(work.nextId, 'q');
            work.segments.push_back({nextBase36Id(work.nextId, 's'), vertices[i], firstPoint + i, {}, {}, qid});
            work.sequences.push_back({std::move(qid), false, vertices[i], {firstRail + i}});
        }
        railCount = static_cast<u32>(vertices.size());
        work.sourceCells.reserve(work.sourceCells.size() + edges.size());
        for (u32 i = 0; i < static_cast<u32>(edges.size()); ++i) {
            const auto& base = work.segments[edges[i]];
            const u32 a = vSlot.at(base.a), b = vSlot.at(base.b);
            const u32 top = firstEdge + i;
            const bool reverseTop = work.segments[top].a == firstPoint + a;
            auto& wall = work.sourceCells.emplace_back();
            wall.loops.push_back({{edges[i], false}, {firstRail + b, false},
                                  {top, reverseTop}, {firstRail + a, true}});
        }
    } else if (args.extrude) {
        struct PerimEntry {
            u32 edge  = 0;
            u32 count = 0;
        };
        std::vector<u32> perimOrder;
        std::unordered_map<u32, PerimEntry> perimeter;
        if (!chosenCellOrder.empty()) {
            for (u32 ci : chosenCellOrder) {
                for (const auto& loop : activeCells[ci].loops) {
                    for (const auto& er : loop) {
                        if (er.edge >= nSegs) continue;
                        auto [it, added] = perimeter.try_emplace(er.edge, PerimEntry{er.edge, 0u});
                        if (added) perimOrder.push_back(er.edge);
                        it->second.count++;
                    }
                }
            }
        } else {
            for (u32 ei : edges) {
                auto [it, added] = perimeter.try_emplace(ei, PerimEntry{ei, 1u});
                if (added) perimOrder.push_back(ei);
            }
        }

        work.sourceCells.clear();
        work.version = 2;

        std::vector<u32> borderVertOrder;
        std::unordered_set<u32> borderVerts;
        std::unordered_set<u32> interiorSegIdx;
        std::vector<std::string> interiorDeleteIds;
        for (u32 ei : perimOrder) {
            const auto& pe = perimeter.at(ei);
            if (pe.count == 1u) {
                if (!chosenCellOrder.empty()) {
                    work.segments[ei].hasBoundary = true;
                    work.segments[ei].boundary = false;
                    if (auto itCopy = origToCopyEdge.find(ei); itCopy != origToCopyEdge.end()) {
                        work.segments[itCopy->second].hasBoundary = true;
                        work.segments[itCopy->second].boundary = false;
                    }
                }
                const u32 va = work.segments[ei].a;
                const u32 vb = work.segments[ei].b;
                if (borderVerts.insert(va).second) borderVertOrder.push_back(va);
                if (borderVerts.insert(vb).second) borderVertOrder.push_back(vb);
            } else {
                interiorSegIdx.insert(ei);
                interiorDeleteIds.push_back(work.segments[ei].id);
            }
        }

        for (u32 bv : borderVertOrder) {
            auto itSlot = vSlot.find(bv);
            if (itSlot == vSlot.end()) continue;
            const u32 topV = firstPoint + itSlot->second;
            std::string qid = nextBase36Id(work.nextId, 'q');
            const u32 railIdx = static_cast<u32>(work.segments.size());
            work.segments.push_back({nextBase36Id(work.nextId, 's'), bv, topV, {}, {}, qid});
            work.sequences.push_back({std::move(qid), false, bv, {railIdx}});
            ++railCount;
        }

        // Remove orphaned base vertices from `vertices` (matching JS usedVertices cleanup) + interior segments.
        std::unordered_set<u32> usedVerts;
        for (u32 si = 0; si < static_cast<u32>(work.segments.size()); ++si) {
            if (interiorSegIdx.contains(si)) continue;
            usedVerts.insert(work.segments[si].a);
            usedVerts.insert(work.segments[si].b);
        }
        DeleteElementsInput del{};
        del.dissolveDegree2 = false;
        del.segments = std::move(interiorDeleteIds);
        for (u32 v : vertices) {
            if (!usedVerts.contains(v)) del.vertices.push_back(work.vertices[v].id);
        }
        deleteSplineElements(work, del);

        if (!chosenCellOrder.empty()) {
            out.capEdges = createdEdgeIds;
        }
    }

    std::unordered_map<std::string, u32> finalSegIdx, finalVertIdx;
    finalSegIdx.reserve(work.segments.size() * 2u + 1u);
    for (u32 i = 0; i < static_cast<u32>(work.segments.size()); ++i) finalSegIdx.emplace(work.segments[i].id, i);
    finalVertIdx.reserve(work.vertices.size() * 2u + 1u);
    for (u32 i = 0; i < static_cast<u32>(work.vertices.size()); ++i) finalVertIdx.emplace(work.vertices[i].id, i);

    out.copiedSegmentIndices.reserve(createdEdgeIds.size());
    for (const auto& sid : createdEdgeIds) {
        if (auto it = finalSegIdx.find(sid); it != finalSegIdx.end()) out.copiedSegmentIndices.push_back(it->second);
    }
    out.copiedVertexIndices.reserve(createdVertIds.size());
    for (const auto& vid : createdVertIds) {
        if (auto it = finalVertIdx.find(vid); it != finalVertIdx.end()) out.copiedVertexIndices.push_back(it->second);
    }

    out.changed         = true;
    out.copiedEdgeCount = static_cast<u32>(edges.size());
    out.railCount       = railCount;
    out.edgeCopies      = std::move(edgeCopies);
    out.nextSelection   = args.vertexMode ? std::move(createdVertIds) : std::move(createdEdgeIds);

    cage = std::move(work);
    return 0u;
}

} // namespace frame::spline_authoring
