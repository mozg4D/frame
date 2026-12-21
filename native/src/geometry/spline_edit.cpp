#include "geometry/spline_edit.hpp"
#include "geometry/mesh_edit.hpp"
#include "geometry/spline_bevel.hpp"
#include "geometry/spline_line_cut.hpp"
#include "geometry/spline_outline_cage.hpp"
#include "geometry/surface_recognition.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace frame::spline_edit {

namespace {

template <typename T>
void insertUniqueSorted(std::vector<T>& v, const T& val) {
    auto it = std::lower_bound(v.begin(), v.end(), val);
    if (it == v.end() || !(*it == val)) v.insert(it, val);
}

template <typename T>
void toggleSorted(std::vector<T>& v, const T& val) {
    auto it = std::lower_bound(v.begin(), v.end(), val);
    if (it != v.end() && *it == val) v.erase(it);
    else v.insert(it, val);
}

std::string nextIdStr(SplineCageData& cage, const char* prefix) {
    return std::string(prefix) + std::to_string(cage.nextId++);
}

Vec3d mapPlane2D(f64 u, f64 v, u8 planeAxis) {
    switch (planeAxis) {
    case 0:  return {0.0, v, u}; // YZ plane
    case 1:  return {u, 0.0, v}; // XZ plane
    case 2:
    default: return {u, v, 0.0}; // XY plane
    }
}

f32 distSqPtToSeg2D(Vec2f p, Vec2f a, Vec2f b, f32& outT) {
    const Vec2f ab = b - a;
    const f32 len2 = ab.x * ab.x + ab.y * ab.y;
    if (len2 < 1e-8f) {
        outT = 0.0f;
        const Vec2f d = p - a;
        return d.x * d.x + d.y * d.y;
    }
    const f32 t = std::clamp(((p.x - a.x) * ab.x + (p.y - a.y) * ab.y) / len2, 0.0f, 1.0f);
    outT = t;
    const Vec2f q = a + ab * t;
    const Vec2f d = p - q;
    return d.x * d.x + d.y * d.y;
}

void rebuildSequenceSegmentList(SplineCageData& cage, u32 oldSegIdx, u32 newSegIdx) {
    for (auto& seq : cage.sequences) {
        for (size_t i = 0; i < seq.segments.size(); ++i) {
            if (seq.segments[i] == oldSegIdx) {
                // Determine direction of oldSegIdx inside sequence
                bool reversedInSeq = false;
                if (i == 0 && seq.first != kInvalidU32) {
                    reversedInSeq = (cage.segments[oldSegIdx].a != seq.first);
                } else if (i > 0) {
                    const auto& prev = cage.segments[seq.segments[i - 1]];
                    // If prev ends at newSeg.b (old cur.b), then cur was traversed reversed
                    if (prev.b == cage.segments[newSegIdx].b || prev.a == cage.segments[newSegIdx].b) {
                        reversedInSeq = true;
                    }
                }
                if (reversedInSeq) {
                    seq.segments.insert(seq.segments.begin() + static_cast<ptrdiff_t>(i), newSegIdx);
                } else {
                    seq.segments.insert(seq.segments.begin() + static_cast<ptrdiff_t>(i + 1), newSegIdx);
                }
                break;
            }
        }
    }
}

// Filtering a closed sequence does not leave an ordered open path: its last
// surviving run can precede its first one. Keep each surviving run connected,
// join that wraparound pair, and give disconnected runs their own identities.
void repairSequenceRuns(SplineCageData& cage) {
    std::vector<SplineSequence> repaired;
    for (auto& seq : cage.sequences) {
        struct Run { u32 first; u32 last; std::vector<u32> segments; };
        std::vector<Run> runs;
        for (size_t i = 0; i < seq.segments.size(); ++i) {
            const u32 si = seq.segments[i];
            if (si >= cage.segments.size()) continue;
            const auto& seg = cage.segments[si];
            if (seg.a >= cage.vertices.size() || seg.b >= cage.vertices.size()) continue;
            if (!runs.empty() && (runs.back().last == seg.a || runs.back().last == seg.b)) {
                auto& run = runs.back();
                run.last = run.last == seg.a ? seg.b : seg.a;
                run.segments.push_back(si);
                continue;
            }
            u32 first = seg.a;
            if (i == 0 && (seq.first == seg.a || seq.first == seg.b)) first = seq.first;
            if (i + 1 < seq.segments.size() && seq.segments[i + 1] < cage.segments.size()) {
                const auto& next = cage.segments[seq.segments[i + 1]];
                const bool atA = next.a == seg.a || next.b == seg.a;
                const bool atB = next.a == seg.b || next.b == seg.b;
                if (atA != atB) first = atA ? seg.b : seg.a;
            }
            runs.push_back({first, first == seg.a ? seg.b : seg.a, {si}});
        }
        if (seq.closed && runs.size() > 1 && runs.back().last == runs.front().first) {
            Run joined = std::move(runs.back());
            runs.pop_back();
            joined.segments.insert(joined.segments.end(), runs.front().segments.begin(), runs.front().segments.end());
            joined.last = runs.front().last;
            runs.front() = std::move(joined);
        }
        for (size_t i = 0; i < runs.size(); ++i) {
            SplineSequence out;
            out.id = i == 0 ? seq.id : nextIdStr(cage, "q");
            out.first = runs[i].first;
            out.closed = runs[i].first == runs[i].last && runs[i].segments.size() >= 2;
            out.segments = std::move(runs[i].segments);
            for (u32 si : out.segments) {
                auto& owner = cage.segments[si].sequence;
                if (owner.empty() || owner == seq.id) owner = out.id;
            }
            repaired.push_back(std::move(out));
        }
    }
    cage.sequences = std::move(repaired);
}

void remapFreeHandles(SplineCageData& cage, const std::vector<u32>& vertRemap) {
    std::vector<SplineFreeHandle> handles;
    handles.reserve(cage.freeHandles.size());
    for (auto handle : cage.freeHandles) {
        if (handle.vertex >= vertRemap.size() || vertRemap[handle.vertex] == kInvalidU32) continue;
        handle.vertex = vertRemap[handle.vertex];
        handles.push_back(handle);
    }
    cage.freeHandles = std::move(handles);
}

} // namespace

void SplineSelection::selectVertex(u32 vIdx, bool add, bool toggle) {
    activeHandle.clear();
    if (!add && !toggle) {
        vertices.clear();
        segments.clear();
    }
    if (toggle) toggleSorted(vertices, vIdx);
    else        insertUniqueSorted(vertices, vIdx);
}

void SplineSelection::selectSegment(u32 sIdx, bool add, bool toggle) {
    activeHandle.clear();
    if (!add && !toggle) {
        vertices.clear();
        segments.clear();
    }
    if (toggle) toggleSorted(segments, sIdx);
    else        insertUniqueSorted(segments, sIdx);
}

void SplineSelection::selectHandle(SplineHandleRef h) {
    activeHandle = h;
}

std::vector<u32> SplineSelection::affectedVertices(const SplineCageData& cage) const {
    std::vector<u32> out = vertices;
    for (u32 si : segments) {
        if (si >= cage.segments.size()) continue;
        insertUniqueSorted(out, cage.segments[si].a);
        insertUniqueSorted(out, cage.segments[si].b);
    }
    return out;
}

// =============================================================================
// Procedural CAD Spline Primitives
// =============================================================================

SplineCageData makeCircleSpline(f64 radius, u8 planeAxis) {
    SplineCageData cage{};
    cage.version = 4;
    const f64 r = std::max(radius, 1e-9);
    const f64 k = r * 0.5522847498307933984; // 4*(sqrt(2)-1)/3 exact cubic Bezier circle constant

    const Vec3d pts[4] = {
        mapPlane2D( r,  0.0, planeAxis),
        mapPlane2D( 0.0, r,  planeAxis),
        mapPlane2D(-r,  0.0, planeAxis),
        mapPlane2D( 0.0,-r,  planeAxis),
    };
    const Vec3d tang[4] = {
        mapPlane2D( 0.0,  k, planeAxis),
        mapPlane2D(-k,  0.0, planeAxis),
        mapPlane2D( 0.0, -k, planeAxis),
        mapPlane2D( k,  0.0, planeAxis),
    };

    for (u32 i = 0; i < 4; ++i) {
        cage.vertices.push_back({nextIdStr(cage, "v"), pts[i]});
    }

    SplineSequence seq{};
    seq.id     = nextIdStr(cage, "q");
    seq.closed = true;
    seq.first  = 0;

    for (u32 i = 0; i < 4; ++i) {
        const u32 j = (i + 1u) % 4u;
        SplineSegment seg{};
        seg.id       = nextIdStr(cage, "s");
        seg.a        = i;
        seg.b        = j;
        seg.ha       = tang[i];
        seg.hb       = -tang[j];
        seg.sequence = seq.id;
        seq.segments.push_back(static_cast<u32>(cage.segments.size()));
        cage.segments.push_back(std::move(seg));
    }
    cage.sequences.push_back(std::move(seq));
    return cage;
}

SplineCageData makeSquareSpline(f64 width, f64 height, f64 cornerRadius, u8 planeAxis) {
    SplineCageData cage{};
    cage.version = 4;
    const f64 hw = std::max(width * 0.5, 1e-9);
    const f64 hh = std::max(height * 0.5, 1e-9);
    const f64 cr = std::clamp(cornerRadius, 0.0, std::min(hw, hh) * 0.99);

    SplineSequence seq{};
    seq.id     = nextIdStr(cage, "q");
    seq.closed = true;
    seq.first  = 0;

    if (cr < 1e-9) {
        const Vec3d pts[4] = {
            mapPlane2D(-hw, -hh, planeAxis),
            mapPlane2D( hw, -hh, planeAxis),
            mapPlane2D( hw,  hh, planeAxis),
            mapPlane2D(-hw,  hh, planeAxis),
        };
        for (u32 i = 0; i < 4; ++i) cage.vertices.push_back({nextIdStr(cage, "v"), pts[i]});
        for (u32 i = 0; i < 4; ++i) {
            SplineSegment seg{};
            seg.id       = nextIdStr(cage, "s");
            seg.a        = i;
            seg.b        = (i + 1u) % 4u;
            seg.sequence = seq.id;
            seq.segments.push_back(static_cast<u32>(cage.segments.size()));
            cage.segments.push_back(std::move(seg));
        }
    } else {
        const f64 k = cr * 0.5522847498307933984;
        struct CornerPt { Vec2d p; Vec2d outH; Vec2d inH; };
        // CCW rounded rectangle with 8 vertices (4 straight edges + 4 cubic arcs)
        const Vec2d pts[8] = {
            {-hw + cr, -hh}, { hw - cr, -hh},
            { hw, -hh + cr}, { hw,  hh - cr},
            { hw - cr,  hh}, {-hw + cr,  hh},
            {-hw,  hh - cr}, {-hw, -hh + cr},
        };
        const Vec2d arcHa[4] = {{ k, 0.0}, {0.0,  k}, {-k, 0.0}, {0.0, -k}};
        const Vec2d arcHb[4] = {{0.0, -k}, { k, 0.0}, {0.0,  k}, {-k, 0.0}};

        for (u32 i = 0; i < 8; ++i) {
            cage.vertices.push_back({nextIdStr(cage, "v"), mapPlane2D(pts[i].x, pts[i].y, planeAxis)});
        }
        for (u32 i = 0; i < 8; ++i) {
            SplineSegment seg{};
            seg.id       = nextIdStr(cage, "s");
            seg.a        = i;
            seg.b        = (i + 1u) % 8u;
            seg.sequence = seq.id;
            if ((i & 1u) == 1u) {
                const u32 cIdx = i >> 1u;
                seg.ha = mapPlane2D(arcHa[cIdx].x, arcHa[cIdx].y, planeAxis);
                seg.hb = mapPlane2D(arcHb[cIdx].x, arcHb[cIdx].y, planeAxis);
            }
            seq.segments.push_back(static_cast<u32>(cage.segments.size()));
            cage.segments.push_back(std::move(seg));
        }
    }

    cage.sequences.push_back(std::move(seq));
    return cage;
}

SplineCageData makeNGonSpline(f64 radius, u32 sides, u8 planeAxis) {
    SplineCageData cage{};
    cage.version = 4;
    const u32 n = std::clamp(sides, 3u, 64u);
    const f64 r = std::max(radius, 1e-9);

    SplineSequence seq{};
    seq.id     = nextIdStr(cage, "q");
    seq.closed = true;
    seq.first  = 0;

    for (u32 i = 0; i < n; ++i) {
        const f64 ang = (2.0 * kPiD * static_cast<f64>(i)) / static_cast<f64>(n);
        cage.vertices.push_back({nextIdStr(cage, "v"), mapPlane2D(r * std::cos(ang), r * std::sin(ang), planeAxis)});
    }
    for (u32 i = 0; i < n; ++i) {
        SplineSegment seg{};
        seg.id       = nextIdStr(cage, "s");
        seg.a        = i;
        seg.b        = (i + 1u) % n;
        seg.sequence = seq.id;
        seq.segments.push_back(static_cast<u32>(cage.segments.size()));
        cage.segments.push_back(std::move(seg));
    }
    cage.sequences.push_back(std::move(seq));
    return cage;
}

SplineCageData makeHelixSpline(f64 radius, f64 height, f64 turns, u32 ptsPerTurn) {
    SplineCageData cage{};
    cage.version = 4;
    const f64 r   = std::max(radius, 1e-4);
    const f64 trn = std::max(turns, 0.25);
    const u32 ppt = std::clamp(ptsPerTurn, 4u, 32u);
    const u32 totalSteps = std::max<u32>(static_cast<u32>(std::ceil(trn * static_cast<f64>(ppt))), 4u);
    const f64 totalAng   = trn * 2.0 * kPiD;
    const f64 dAng       = totalAng / static_cast<f64>(totalSteps);
    const f64 dyPerRad   = height / totalAng;

    SplineSequence seq{};
    seq.id     = nextIdStr(cage, "q");
    seq.closed = false;
    seq.first  = 0;

    std::vector<Vec3d> derivs(totalSteps + 1);
    for (u32 i = 0; i <= totalSteps; ++i) {
        const f64 ang = dAng * static_cast<f64>(i);
        const f64 c   = std::cos(ang);
        const f64 s   = std::sin(ang);
        cage.vertices.push_back({nextIdStr(cage, "v"), {r * c, dyPerRad * ang, r * s}});
        derivs[i] = {-r * s * (dAng / 3.0), dyPerRad * (dAng / 3.0), r * c * (dAng / 3.0)};
    }
    for (u32 i = 0; i < totalSteps; ++i) {
        SplineSegment seg{};
        seg.id       = nextIdStr(cage, "s");
        seg.a        = i;
        seg.b        = i + 1u;
        seg.ha       = derivs[i];
        seg.hb       = -derivs[i + 1u];
        seg.sequence = seq.id;
        seq.segments.push_back(static_cast<u32>(cage.segments.size()));
        cage.segments.push_back(std::move(seg));
    }
    cage.sequences.push_back(std::move(seq));
    return cage;
}

SplineCageData makeLatheProfileSpline(f64 radius, f64 height) {
    SplineCageData cage{};
    cage.version = 4;
    const f64 r = std::max(radius, 0.1);
    const f64 h = std::max(height, 0.2);

    // Classic smooth vase / goblet profile in XY plane (X >= 0, revolves around Y axis)
    const Vec3d pts[5] = {
        {0.0,     0.0,      0.0},
        {r * 0.7, 0.0,      0.0},
        {r * 1.0, h * 0.38, 0.0},
        {r * 0.45,h * 0.76, 0.0},
        {r * 0.65,h,        0.0},
    };
    const Vec3d ha[4] = {
        {r * 0.25, 0.0,      0.0},
        {r * 0.28, h * 0.12, 0.0},
        {-r * 0.05,h * 0.18, 0.0},
        {0.0,      h * 0.10, 0.0},
    };
    const Vec3d hb[4] = {
        {-r * 0.25, 0.0,      0.0},
        {r * 0.08, -h * 0.14, 0.0},
        {r * 0.10, -h * 0.14, 0.0},
        {-r * 0.08,-h * 0.06, 0.0},
    };

    SplineSequence seq{};
    seq.id     = nextIdStr(cage, "q");
    seq.closed = false;
    seq.first  = 0;

    for (u32 i = 0; i < 5; ++i) cage.vertices.push_back({nextIdStr(cage, "v"), pts[i]});
    for (u32 i = 0; i < 4; ++i) {
        SplineSegment seg{};
        seg.id       = nextIdStr(cage, "s");
        seg.a        = i;
        seg.b        = i + 1u;
        seg.ha       = ha[i];
        seg.hb       = hb[i];
        seg.sequence = seq.id;
        seq.segments.push_back(static_cast<u32>(cage.segments.size()));
        cage.segments.push_back(std::move(seg));
    }
    cage.sequences.push_back(std::move(seq));
    return cage;
}

SplineCageData makeArcSpline(f64 radius, f64 startAngleDeg, f64 endAngleDeg, u8 planeAxis) {
    SplineCageData cage{};
    cage.version = 4;
    const f64 r = std::max(radius, 1e-4);
    const f64 a0 = startAngleDeg * (kPiD / 180.0);
    const f64 a1 = endAngleDeg * (kPiD / 180.0);
    const f64 span = a1 - a0;
    const u32 segs = std::clamp<u32>(static_cast<u32>(std::ceil(std::abs(span) / (kPiD * 0.5))), 1u, 16u);
    const f64 dA   = span / static_cast<f64>(segs);
    const f64 k    = r * (4.0 / 3.0) * std::tan(dA * 0.25);

    SplineSequence seq{};
    seq.id     = nextIdStr(cage, "q");
    seq.closed = false;
    seq.first  = 0;

    for (u32 i = 0; i <= segs; ++i) {
        const f64 a = a0 + dA * static_cast<f64>(i);
        cage.vertices.push_back({nextIdStr(cage, "v"), mapPlane2D(r * std::cos(a), r * std::sin(a), planeAxis)});
    }
    for (u32 i = 0; i < segs; ++i) {
        const f64 aa = a0 + dA * static_cast<f64>(i);
        const f64 ab = a0 + dA * static_cast<f64>(i + 1u);
        SplineSegment seg{};
        seg.id       = nextIdStr(cage, "s");
        seg.a        = i;
        seg.b        = i + 1u;
        seg.ha       = mapPlane2D(-k * std::sin(aa),  k * std::cos(aa), planeAxis);
        seg.hb       = mapPlane2D( k * std::sin(ab), -k * std::cos(ab), planeAxis);
        seg.sequence = seq.id;
        seq.segments.push_back(static_cast<u32>(cage.segments.size()));
        cage.segments.push_back(std::move(seg));
    }
    cage.sequences.push_back(std::move(seq));
    return cage;
}

SplineCageData makeSplineWithHole(f64 outerRadius, f64 innerRadius, u8 planeAxis) {
    SplineCageData outer = makeSquareSpline(outerRadius * 2.0, outerRadius * 2.0, outerRadius * 0.18, planeAxis);
    SplineCageData inner = makeCircleSpline(std::min(innerRadius, outerRadius * 0.8), planeAxis);

    const u32 vOff = static_cast<u32>(outer.vertices.size());
    const u32 sOff = static_cast<u32>(outer.segments.size());

    for (auto& v : inner.vertices) {
        v.id = nextIdStr(outer, "v");
        outer.vertices.push_back(std::move(v));
    }
    SplineSequence seq{};
    seq.id     = nextIdStr(outer, "q");
    seq.closed = true;
    seq.first  = vOff;
    for (auto& s : inner.segments) {
        s.id       = nextIdStr(outer, "s");
        s.a       += vOff;
        s.b       += vOff;
        s.sequence = seq.id;
        seq.segments.push_back(static_cast<u32>(outer.segments.size()));
        outer.segments.push_back(std::move(s));
    }
    (void)sOff;
    outer.sequences.push_back(std::move(seq));
    return outer;
}

// =============================================================================
// Cubic Bezier Evaluation, Sampling & Bounds
// =============================================================================

Vec3d evalCubic(Vec3d p0, Vec3d h0Rel, Vec3d h1Rel, Vec3d p1, f64 t) {
    const f64 u  = 1.0 - t;
    const f64 u2 = u * u;
    const f64 t2 = t * t;
    const Vec3d c1 = p0 + h0Rel;
    const Vec3d c2 = p1 + h1Rel;
    return p0 * (u2 * u) + c1 * (3.0 * u2 * t) + c2 * (3.0 * u * t2) + p1 * (t2 * t);
}

Vec3d evalCubicDeriv(Vec3d p0, Vec3d h0Rel, Vec3d h1Rel, Vec3d p1, f64 t) {
    const f64 u = 1.0 - t;
    const Vec3d c1 = p0 + h0Rel;
    const Vec3d c2 = p1 + h1Rel;
    return (c1 - p0) * (3.0 * u * u) + (c2 - c1) * (6.0 * u * t) + (p1 - c2) * (3.0 * t * t);
}

void sampleSegment(const SplineCageData& cage, u32 segIdx, u32 subdiv, std::vector<Vec3d>& outPts) {
    if (segIdx >= cage.segments.size()) return;
    const auto& seg = cage.segments[segIdx];
    if (seg.a >= cage.vertices.size() || seg.b >= cage.vertices.size()) return;
    const Vec3d p0 = cage.vertices[seg.a].pos;
    const Vec3d p1 = cage.vertices[seg.b].pos;
    const bool straight = (dot(seg.ha, seg.ha) < 1e-16 && dot(seg.hb, seg.hb) < 1e-16);
    const u32 steps = straight ? 1u : std::clamp(subdiv, 1u, 64u);
    outPts.reserve(outPts.size() + steps + 1u);
    for (u32 i = 0; i <= steps; ++i) {
        const f64 t = static_cast<f64>(i) / static_cast<f64>(steps);
        outPts.push_back(evalCubic(p0, seg.ha, seg.hb, p1, t));
    }
}

void extractOrderedPolylines(const SplineCageData& cage, u32 subdivPerCurve, std::vector<SampledPolyline>& outPolylines) {
    outPolylines.clear();
    if (cage.segments.empty() || cage.vertices.empty()) return;

    std::vector<u8> segUsed(cage.segments.size(), 0u);

    auto appendOrderedSegs = [&](const std::vector<u32>& segList, u32 startVert, bool closedHint) {
        if (segList.empty()) return;
        SampledPolyline pl{};
        u32 curV = startVert;
        if (curV == kInvalidU32) {
            const auto& s0 = cage.segments[segList[0]];
            if (segList.size() > 1) {
                const auto& s1 = cage.segments[segList[1]];
                curV = (s0.b == s1.a || s0.b == s1.b) ? s0.a : s0.b;
            } else {
                curV = s0.a;
            }
        }
        const u32 firstV = curV;

        for (size_t si = 0; si < segList.size(); ++si) {
            const u32 idx = segList[si];
            if (idx >= cage.segments.size()) continue;
            segUsed[idx] = 1u;
            const auto& seg = cage.segments[idx];
            if (seg.a >= cage.vertices.size() || seg.b >= cage.vertices.size()) continue;

            const bool rev = (curV == seg.b);
            const Vec3d p0 = cage.vertices[rev ? seg.b : seg.a].pos;
            const Vec3d p1 = cage.vertices[rev ? seg.a : seg.b].pos;
            const Vec3d h0 = rev ? seg.hb : seg.ha;
            const Vec3d h1 = rev ? seg.ha : seg.hb;

            const bool straight = (dot(h0, h0) < 1e-16 && dot(h1, h1) < 1e-16);
            const u32 steps = straight ? 1u : std::clamp(subdivPerCurve, 2u, 64u);
            const u32 startStep = pl.points.empty() ? 0u : 1u;
            for (u32 k = startStep; k <= steps; ++k) {
                const f64 t = static_cast<f64>(k) / static_cast<f64>(steps);
                pl.points.push_back(evalCubic(p0, h0, h1, p1, t));
                pl.isKnot.push_back((k == 0u || k == steps) ? 1u : 0u);
            }
            curV = rev ? seg.a : seg.b;
        }

        pl.closed = closedHint || (curV == firstV && pl.points.size() >= 3);
        if (pl.closed && pl.points.size() >= 2) {
            const Vec3d d = pl.points.back() - pl.points.front();
            if (dot(d, d) < 1e-12) {
                pl.points.pop_back();
                if (!pl.isKnot.empty()) pl.isKnot.pop_back();
                if (!pl.isKnot.empty()) pl.isKnot.front() = 1u;
            }
        }
        if (pl.points.size() >= 2) outPolylines.push_back(std::move(pl));
    };

    // 1. Follow authored sequences first
    for (const auto& seq : cage.sequences) {
        if (!seq.segments.empty()) {
            appendOrderedSegs(seq.segments, seq.first, seq.closed);
        }
    }

    // 2. Trace any remaining unsequenced segments into maximal chains/loops
    std::vector<std::vector<u32>> adj(cage.vertices.size());
    for (u32 i = 0; i < cage.segments.size(); ++i) {
        if (segUsed[i]) continue;
        const auto& s = cage.segments[i];
        if (s.a < cage.vertices.size() && s.b < cage.vertices.size()) {
            adj[s.a].push_back(i);
            if (s.b != s.a) adj[s.b].push_back(i);
        }
    }

    auto traceFrom = [&](u32 startSeg, u32 startV) {
        std::vector<u32> chain;
        u32 curSeg = startSeg;
        u32 curV   = startV;
        while (curSeg != kInvalidU32 && !segUsed[curSeg]) {
            segUsed[curSeg] = 1u;
            chain.push_back(curSeg);
            const auto& s = cage.segments[curSeg];
            const u32 nextV = (s.a == curV) ? s.b : s.a;
            curV = nextV;
            u32 nextSeg = kInvalidU32;
            for (u32 cand : adj[curV]) {
                if (!segUsed[cand]) { nextSeg = cand; break; }
            }
            curSeg = nextSeg;
        }
        appendOrderedSegs(chain, startV, curV == startV && chain.size() >= 2);
    };

    // Start open chains at degree-1 vertices first
    for (u32 v = 0; v < cage.vertices.size(); ++v) {
        if (adj[v].size() == 1 && !segUsed[adj[v][0]]) {
            traceFrom(adj[v][0], v);
        }
    }
    // Remaining closed loops
    for (u32 i = 0; i < cage.segments.size(); ++i) {
        if (!segUsed[i]) traceFrom(i, cage.segments[i].a);
    }
}

Aabb3f computeCageAabb(const SplineCageData& cage) {
    Aabb3f box{};
    if (cage.vertices.empty()) {
        box.expand({0.0f, 0.0f, 0.0f});
        return box;
    }
    for (const auto& v : cage.vertices) box.expand(v.pos.toFloat());
    for (const auto& s : cage.segments) {
        if (s.a < cage.vertices.size()) box.expand((cage.vertices[s.a].pos + s.ha).toFloat());
        if (s.b < cage.vertices.size()) box.expand((cage.vertices[s.b].pos + s.hb).toFloat());
    }
    return box;
}

BoundingSphere4f computeCageSphere(const SplineCageData& cage) {
    const Aabb3f box = computeCageAabb(cage);
    const Vec3f c = box.center();
    const f32   r = std::max(box.radius(), 0.25f);
    return {c.x, c.y, c.z, r};
}

// =============================================================================
// Picking & Selection Frame
// =============================================================================

bool vertexHasTangents(const SplineCageData& cage, u32 vertIdx) {
    for (const auto& s : cage.segments) {
        if (s.a == vertIdx && dot(s.ha, s.ha) > 1e-12) return true;
        if (s.b == vertIdx && dot(s.hb, s.hb) > 1e-12) return true;
    }
    return false;
}

SplinePickHit pickSplineControl(const SplineCageData& cage,
                                const SplineSelection& currentSel,
                                const Mat4d& ownerWorld,
                                const ProjectWorldFn& projectWorld,
                                f32 mouseX,
                                f32 mouseY,
                                f32 hitRadiusPx,
                                u8 pickMask) {
    SplinePickHit best{};
    const Vec2f mouse{mouseX, mouseY};
    const f32 maxD2 = hitRadiusPx * hitRadiusPx;

    // 1. Highest priority: Bezier handles attached to currently selected vertices/segments
    if ((pickMask & 1u) != 0u) {
        std::unordered_set<u32> selVertSet(currentSel.vertices.begin(), currentSel.vertices.end());
        for (u32 si : currentSel.segments) {
            if (si < cage.segments.size()) {
                selVertSet.insert(cage.segments[si].a);
                selVertSet.insert(cage.segments[si].b);
            }
        }
        if (currentSel.activeHandle.isValid() && currentSel.activeHandle.segIdx < cage.segments.size()) {
            const auto& s = cage.segments[currentSel.activeHandle.segIdx];
            selVertSet.insert(currentSel.activeHandle.isStart ? s.a : s.b);
        }

        f32 bestHandleD2 = maxD2 * 1.4f;
        for (u32 si = 0; si < cage.segments.size(); ++si) {
            const auto& s = cage.segments[si];
            if (s.a >= cage.vertices.size() || s.b >= cage.vertices.size()) continue;
            auto testHandle = [&](u32 vIdx, Vec3d relH, bool isStart) {
                if (!selVertSet.contains(vIdx)) return;
                if (dot(relH, relH) < 1e-12) return;
                const Vec3d hLocal = cage.vertices[vIdx].pos + relH;
                Vec2f hPx{};
                if (!projectWorld(ownerWorld.transformPoint(hLocal), hPx)) return;
                const Vec2f d = mouse - hPx;
                const f32 d2 = d.x * d.x + d.y * d.y;
                if (d2 < bestHandleD2) {
                    bestHandleD2       = d2;
                    best.kind          = SplinePickKind::Handle;
                    best.index         = si;
                    best.handleIsStart = isStart;
                    best.distPx        = std::sqrt(d2);
                    best.localPos      = hLocal;
                }
            };
            testHandle(s.a, s.ha, true);
            testHandle(s.b, s.hb, false);
        }
        if (best.kind == SplinePickKind::Handle) return best;
    }

    // 2. Second priority: Cage vertices
    if ((pickMask & 2u) != 0u) {
        f32 bestVertD2 = maxD2 * 1.25f;
        for (u32 vi = 0; vi < cage.vertices.size(); ++vi) {
            Vec2f vPx{};
            if (!projectWorld(ownerWorld.transformPoint(cage.vertices[vi].pos), vPx)) continue;
            const Vec2f d = mouse - vPx;
            const f32 d2 = d.x * d.x + d.y * d.y;
            if (d2 < bestVertD2) {
                bestVertD2    = d2;
                best.kind     = SplinePickKind::Vertex;
                best.index    = vi;
                best.distPx   = std::sqrt(d2);
                best.localPos = cage.vertices[vi].pos;
            }
        }
        if (best.kind == SplinePickKind::Vertex) return best;
    }

    // 3. Third priority: Sampled cubic curve segments with 24-step exact screen-space ternary refinement
    if ((pickMask & 4u) != 0u) {
        f32 bestSegD2 = maxD2;
        u32 bestSubK  = 0;
        constexpr u32 kCoarseN = 24u;
        std::vector<Vec3d> pts;
        for (u32 si = 0; si < cage.segments.size(); ++si) {
            pts.clear();
            sampleSegment(cage, si, kCoarseN, pts);
            if (pts.size() < 2) continue;
            const u32 nSeg = static_cast<u32>(pts.size() - 1u);
            for (u32 k = 0; k < nSeg; ++k) {
                Vec2f p0{}, p1{};
                if (!projectWorld(ownerWorld.transformPoint(pts[k]), p0)) continue;
                if (!projectWorld(ownerWorld.transformPoint(pts[k + 1u]), p1)) continue;
                f32 localT = 0.0f;
                const f32 d2 = distSqPtToSeg2D(mouse, p0, p1, localT);
                if (d2 < bestSegD2) {
                    bestSegD2     = d2;
                    best.kind     = SplinePickKind::Segment;
                    best.index    = si;
                    best.segmentT = (static_cast<f64>(k) + static_cast<f64>(localT)) / static_cast<f64>(nSeg);
                    best.distPx   = std::sqrt(d2);
                    bestSubK      = k;
                }
            }
        }
        if (best.kind == SplinePickKind::Segment && best.index < cage.segments.size()) {
            const auto& s = cage.segments[best.index];
            if (s.a < cage.vertices.size() && s.b < cage.vertices.size()) {
                const Vec3d pa = cage.vertices[s.a].pos;
                const Vec3d pb = cage.vertices[s.b].pos;
                f64 lo = std::max(0.0, (static_cast<f64>(bestSubK) - 1.0) / static_cast<f64>(kCoarseN));
                f64 hi = std::min(1.0, (static_cast<f64>(bestSubK) + 2.0) / static_cast<f64>(kCoarseN));
                auto evalScreenD2 = [&](f64 t) -> f64 {
                    Vec2f sp{};
                    if (!projectWorld(ownerWorld.transformPoint(evalCubic(pa, s.ha, s.hb, pb, t)), sp)) return 1e30;
                    const f64 dx = static_cast<f64>(mouse.x - sp.x);
                    const f64 dy = static_cast<f64>(mouse.y - sp.y);
                    return dx * dx + dy * dy;
                };
                for (int it = 0; it < 24; ++it) {
                    const f64 m1 = lo + (hi - lo) * (1.0 / 3.0);
                    const f64 m2 = hi - (hi - lo) * (1.0 / 3.0);
                    if (evalScreenD2(m1) < evalScreenD2(m2)) hi = m2;
                    else lo = m1;
                }
                const f64 refinedT = 0.5 * (lo + hi);
                const f64 refD2 = evalScreenD2(refinedT);
                if (refD2 < 1e29) {
                    best.segmentT = refinedT;
                    best.distPx   = static_cast<f32>(std::sqrt(refD2));
                }
                best.localPos = evalCubic(pa, s.ha, s.hb, pb, best.segmentT);
            }
        }
    }
    return best;
}

bool computeSplineSelectionFrame(const SplineCageData& cage,
                                 const SplineSelection& sel,
                                 const Mat4d& ownerWorld,
                                 Vec3d& outPivotWorld,
                                 bool& outAllowRotateScale) {
    outAllowRotateScale = false;
    if (sel.activeHandle.isValid() && sel.activeHandle.segIdx < cage.segments.size()) {
        const auto& s = cage.segments[sel.activeHandle.segIdx];
        const u32 vi  = sel.activeHandle.isStart ? s.a : s.b;
        if (vi >= cage.vertices.size()) return false;
        const Vec3d hLocal = cage.vertices[vi].pos + (sel.activeHandle.isStart ? s.ha : s.hb);
        outPivotWorld       = ownerWorld.transformPoint(hLocal);
        outAllowRotateScale = false; // Explicit handle drags move the handle point
        return true;
    }

    const auto verts = sel.affectedVertices(cage);
    if (verts.empty()) return false;

    Vec3d sum{0.0, 0.0, 0.0};
    u32 cnt = 0;
    for (u32 vi : verts) {
        if (vi >= cage.vertices.size()) continue;
        sum = sum + cage.vertices[vi].pos;
        ++cnt;
    }
    if (cnt == 0) return false;

    outPivotWorld = ownerWorld.transformPoint(sum * (1.0 / static_cast<f64>(cnt)));
    // Frame contract: lone hard vertex = Move only; lone tangent-bearing spline vertex OR multi-vertex = Move+Rotate+Scale!
    outAllowRotateScale = (cnt > 1) || vertexHasTangents(cage, verts[0]);
    return true;
}

// =============================================================================
// Interactive Cage Mutations
// =============================================================================

void applySplineTransformDelta(SplineCageData& cage,
                               const SplineSelection& sel,
                               std::span<const Vec3d> beforeVertPositions,
                               std::span<const HandlePair> beforeSegHandles,
                               const Mat4d& localDelta,
                               bool breakHandle) {
    if (sel.activeHandle.isValid() && sel.activeHandle.segIdx < cage.segments.size() &&
        sel.activeHandle.segIdx < beforeSegHandles.size()) {
        const u32 si = sel.activeHandle.segIdx;
        const auto& s = cage.segments[si];
        const u32 vi = sel.activeHandle.isStart ? s.a : s.b;
        if (vi < cage.vertices.size() && vi < beforeVertPositions.size()) {
            const Vec3d oldRel = sel.activeHandle.isStart ? beforeSegHandles[si].ha : beforeSegHandles[si].hb;
            const Vec3d oldAbs = beforeVertPositions[vi] + oldRel;
            const Vec3d newAbs = localDelta.transformPoint(oldAbs);
            const Vec3d newRel = newAbs - cage.vertices[vi].pos;
            if (breakHandle) {
                // Mid-drag Ctrl/Shift break: keep sibling handles frozen at their CURRENT dragged state (never snap back!)
                if (sel.activeHandle.isStart) cage.segments[si].ha = newRel;
                else                          cage.segments[si].hb = newRel;
            } else {
                // Smooth coupled drag: restore from pre-drag baseline and apply coherent mirror / multi-branch star rotation!
                for (size_t k = 0; k < std::min(cage.segments.size(), beforeSegHandles.size()); ++k) {
                    cage.segments[k].ha = beforeSegHandles[k].ha;
                    cage.segments[k].hb = beforeSegHandles[k].hb;
                }
                moveSplineHandle(cage, si, sel.activeHandle.isStart, newRel, true);
            }
        }
        return;
    }

    const auto verts = sel.affectedVertices(cage);
    if (verts.empty()) return;

    std::unordered_set<u32> vertSet(verts.begin(), verts.end());
    for (u32 vi : verts) {
        if (vi < cage.vertices.size() && vi < beforeVertPositions.size()) {
            cage.vertices[vi].pos = localDelta.transformPoint(beforeVertPositions[vi]);
        }
    }
    // Transform incident tangent handles by the linear 3x3 part of `localDelta`
    for (size_t si = 0; si < std::min(cage.segments.size(), beforeSegHandles.size()); ++si) {
        if (vertSet.contains(cage.segments[si].a)) {
            cage.segments[si].ha = localDelta.transformVector(beforeSegHandles[si].ha);
        }
        if (vertSet.contains(cage.segments[si].b)) {
            cage.segments[si].hb = localDelta.transformVector(beforeSegHandles[si].hb);
        }
    }
}

bool moveSplineHandle(SplineCageData& cage,
                      u32 segIdx,
                      bool isStart,
                      Vec3d newRelHandle,
                      bool mirrorOpposite) {
    if (segIdx >= cage.segments.size()) return false;
    auto& seg = cage.segments[segIdx];
    const u32 vIdx = isStart ? seg.a : seg.b;
    const Vec3d oldRelHandle = isStart ? seg.ha : seg.hb;
    if (isStart) seg.ha = newRelHandle;
    else         seg.hb = newRelHandle;

    if (mirrorOpposite) {
        const f64 newLen = length(newRelHandle);
        const f64 oldLen = length(oldRelHandle);
        if (newLen > 1e-9) {
            const Vec3d newDir = newRelHandle * (1.0 / newLen);
            struct Sibling { u32 segIdx; bool isStart; };
            std::vector<Sibling> siblings;
            for (u32 i = 0; i < cage.segments.size(); ++i) {
                if (i == segIdx) continue;
                if (cage.segments[i].a == vIdx) siblings.push_back({i, true});
                else if (cage.segments[i].b == vIdx) siblings.push_back({i, false});
            }
            if (oldLen > 1e-9) {
                // Canonical HTML carryTangent contract: rotate & scale all sibling handles (degree-2 AND valence >= 3)
                // preserving length ratios and relative branch angles, including 180-degree flips!
                const f64   lenRatio = newLen / oldLen;
                const Vec3d oldDir   = oldRelHandle * (1.0 / oldLen);
                const Vec3d axis     = cross(oldDir, newDir);
                const f64   sinA     = length(axis);
                const f64   cosA     = std::clamp(dot(oldDir, newDir), -1.0, 1.0);
                auto transformSib = [&](Vec3d v) -> Vec3d {
                    if (length(v) <= 1e-9) return v;
                    Vec3d r = v;
                    if (sinA > 1e-8) {
                        const Vec3d k = axis * (1.0 / sinA);
                        r = v * cosA + cross(k, v) * sinA + k * (dot(k, v) * (1.0 - cosA));
                    } else if (cosA < -0.999999) {
                        const Vec3d ref = (std::abs(oldDir.y) < 0.9) ? Vec3d{0.0, 1.0, 0.0} : Vec3d{1.0, 0.0, 0.0};
                        const Vec3d k   = normalize(cross(oldDir, ref));
                        r = k * (2.0 * dot(k, v)) - v;
                    }
                    return r * lenRatio;
                };
                for (const auto& sib : siblings) {
                    Vec3d& h = sib.isStart ? cage.segments[sib.segIdx].ha : cage.segments[sib.segIdx].hb;
                    if (length(h) > 1e-9) h = transformSib(h);
                }
                for (auto& fh : cage.freeHandles) {
                    if (fh.vertex == vIdx) {
                        if (length(fh.in) > 1e-9)  fh.in  = transformSib(fh.in);
                        if (length(fh.out) > 1e-9) fh.out = transformSib(fh.out);
                    }
                }
            } else if (siblings.size() == 1) {
                Vec3d& pHandle = siblings[0].isStart ? cage.segments[siblings[0].segIdx].ha : cage.segments[siblings[0].segIdx].hb;
                const f64 oldPLen = length(pHandle);
                pHandle = (newDir * -1.0) * (oldPLen > 1e-9 ? oldPLen : newLen);
            }
        }
    }
    return true;
}

bool toggleVertexSmooth(SplineCageData& cage, u32 vertIdx) {
    if (vertIdx >= cage.vertices.size()) return false;

    struct Inc { u32 segIdx; bool isStart; u32 otherVert; };
    std::vector<Inc> incs;
    for (u32 i = 0; i < cage.segments.size(); ++i) {
        if (cage.segments[i].a == vertIdx) incs.push_back({i, true, cage.segments[i].b});
        if (cage.segments[i].b == vertIdx) incs.push_back({i, false, cage.segments[i].a});
    }
    if (incs.empty()) return false;

    if (vertexHasTangents(cage, vertIdx)) {
        // Convert smooth -> hard corner
        for (const auto& inc : incs) {
            if (inc.isStart) cage.segments[inc.segIdx].ha = {0.0, 0.0, 0.0};
            else             cage.segments[inc.segIdx].hb = {0.0, 0.0, 0.0};
        }
        return true;
    }

    // Convert hard corner -> smooth Bezier (Catmull-Rom tangent direction!)
    const Vec3d p = cage.vertices[vertIdx].pos;
    if (incs.size() == 2) {
        const Vec3d p0 = cage.vertices[incs[0].otherVert].pos;
        const Vec3d p1 = cage.vertices[incs[1].otherVert].pos;
        Vec3d dir = p1 - p0;
        const f64 dLen = length(dir);
        if (dLen > 1e-9) {
            dir = dir * (1.0 / dLen);
            const f64 l0 = length(p0 - p) * (1.0 / 3.0);
            const f64 l1 = length(p1 - p) * (1.0 / 3.0);
            if (incs[0].isStart) cage.segments[incs[0].segIdx].ha = -dir * l0;
            else                 cage.segments[incs[0].segIdx].hb = -dir * l0;
            if (incs[1].isStart) cage.segments[incs[1].segIdx].ha =  dir * l1;
            else                 cage.segments[incs[1].segIdx].hb =  dir * l1;
        }
    } else {
        for (const auto& inc : incs) {
            const Vec3d d = (cage.vertices[inc.otherVert].pos - p) * (1.0 / 3.0);
            if (inc.isStart) cage.segments[inc.segIdx].ha = d;
            else             cage.segments[inc.segIdx].hb = d;
        }
    }
    return true;
}

u32 subdivideSegmentAt(SplineCageData& cage, u32 segIdx, f64 t) {
    if (segIdx >= cage.segments.size()) return kInvalidU32;
    t = std::clamp(t, 1e-4, 1.0 - 1e-4);

    const SplineSegment orig = cage.segments[segIdx];
    if (orig.a >= cage.vertices.size() || orig.b >= cage.vertices.size()) return kInvalidU32;

    // Exact de Casteljau cubic Bezier split
    const Vec3d p0 = cage.vertices[orig.a].pos;
    const Vec3d p1 = p0 + orig.ha;
    const Vec3d p3 = cage.vertices[orig.b].pos;
    const Vec3d p2 = p3 + orig.hb;

    const auto lerp3 = [](Vec3d a, Vec3d b, f64 s) -> Vec3d { return a + (b - a) * s; };
    const Vec3d q0 = lerp3(p0, p1, t);
    const Vec3d q1 = lerp3(p1, p2, t);
    const Vec3d q2 = lerp3(p2, p3, t);
    const Vec3d r0 = lerp3(q0, q1, t);
    const Vec3d r1 = lerp3(q1, q2, t);
    const Vec3d m  = lerp3(r0, r1, t);

    const u32 midVert = static_cast<u32>(cage.vertices.size());
    cage.vertices.push_back({nextIdStr(cage, "v"), m});

    // Mutate existing segment into first half [a -> midVert]
    cage.segments[segIdx].b  = midVert;
    cage.segments[segIdx].ha = q0 - p0;
    cage.segments[segIdx].hb = r0 - m;

    // Append second half [midVert -> b]
    SplineSegment seg2 = orig;
    seg2.id = nextIdStr(cage, "s");
    seg2.a  = midVert;
    seg2.b  = orig.b;
    seg2.ha = r1 - m;
    seg2.hb = q2 - p3;
    const u32 newSegIdx = static_cast<u32>(cage.segments.size());
    cage.segments.push_back(std::move(seg2));

    // Update sequences & sourceCells in place so patch topology stays watertight!
    rebuildSequenceSegmentList(cage, segIdx, newSegIdx);
    for (auto& cell : cage.sourceCells) {
        for (auto& loop : cell.loops) {
            for (size_t i = 0; i < loop.size(); ++i) {
                if (loop[i].edge == segIdx) {
                    const bool rev = loop[i].reversed;
                    if (!rev) {
                        loop.insert(loop.begin() + static_cast<ptrdiff_t>(i + 1), SplineCellEdgeRef{newSegIdx, false});
                    } else {
                        loop.insert(loop.begin() + static_cast<ptrdiff_t>(i), SplineCellEdgeRef{newSegIdx, true});
                    }
                    ++i;
                }
            }
        }
    }

    return midVert;
}

u32 appendSplinePoint(SplineCageData& cage,
                      Vec3d localPos,
                      u32 connectFromVert,
                      bool closeLoop,
                      bool autoSmooth) {
    if (connectFromVert == kInvalidU32 || connectFromVert >= cage.vertices.size()) {
        const u32 newV = static_cast<u32>(cage.vertices.size());
        cage.vertices.push_back({nextIdStr(cage, "v"), localPos});
        return newV;
    }

    // Find sequence containing connectFromVert, if any
    i32 seqIdx = -1;
    for (size_t i = 0; i < cage.sequences.size(); ++i) {
        const auto& seq = cage.sequences[i];
        if (seq.first == connectFromVert) { seqIdx = static_cast<i32>(i); break; }
        for (u32 si : seq.segments) {
            if (si < cage.segments.size() && (cage.segments[si].a == connectFromVert || cage.segments[si].b == connectFromVert)) {
                seqIdx = static_cast<i32>(i);
                break;
            }
        }
        if (seqIdx >= 0) break;
    }

    if (closeLoop && seqIdx >= 0) {
        auto& seq = cage.sequences[static_cast<size_t>(seqIdx)];
        if (!seq.closed && seq.first != kInvalidU32 && seq.first != connectFromVert && seq.segments.size() >= 2) {
            SplineSegment seg{};
            seg.id       = nextIdStr(cage, "s");
            seg.a        = connectFromVert;
            seg.b        = seq.first;
            seg.sequence = seq.id;
            const u32 sIdx = static_cast<u32>(cage.segments.size());
            cage.segments.push_back(std::move(seg));
            seq.segments.push_back(sIdx);
            seq.closed = true;
            if (autoSmooth) toggleVertexSmooth(cage, connectFromVert);
            return seq.first;
        }
    }

    const u32 newV = static_cast<u32>(cage.vertices.size());
    cage.vertices.push_back({nextIdStr(cage, "v"), localPos});

    SplineSegment seg{};
    seg.id = nextIdStr(cage, "s");
    seg.a  = connectFromVert;
    seg.b  = newV;
    const u32 sIdx = static_cast<u32>(cage.segments.size());

    if (seqIdx >= 0) {
        seg.sequence = cage.sequences[static_cast<size_t>(seqIdx)].id;
        cage.segments.push_back(std::move(seg));
        cage.sequences[static_cast<size_t>(seqIdx)].segments.push_back(sIdx);
    } else {
        SplineSequence seq{};
        seq.id     = nextIdStr(cage, "q");
        seq.closed = false;
        seq.first  = connectFromVert;
        seg.sequence = seq.id;
        cage.segments.push_back(std::move(seg));
        seq.segments.push_back(sIdx);
        cage.sequences.push_back(std::move(seq));
    }

    if (autoSmooth) toggleVertexSmooth(cage, connectFromVert);
    return newV;
}

std::vector<u32> extrudeSplineSegments(SplineCageData& cage,
                                       std::span<const u32> segIndices,
                                       Vec3d offsetLocal) {
    std::vector<u32> frontierSegs;
    if (segIndices.empty()) return frontierSegs;

    // 1. Collect unique endpoints of selected segments & create extruded copies
    std::unordered_map<u32, u32> oldToNewVert;
    std::unordered_map<u32, u32> sideSegForOldVert;

    auto getOrCreateExtrudedVert = [&](u32 oldV) -> u32 {
        auto it = oldToNewVert.find(oldV);
        if (it != oldToNewVert.end()) return it->second;
        const u32 newV = static_cast<u32>(cage.vertices.size());
        cage.vertices.push_back({nextIdStr(cage, "v"), cage.vertices[oldV].pos + offsetLocal});
        oldToNewVert.emplace(oldV, newV);

        SplineSegment side{};
        side.id = nextIdStr(cage, "s");
        side.a  = oldV;
        side.b  = newV;
        const u32 sideIdx = static_cast<u32>(cage.segments.size());
        cage.segments.push_back(std::move(side));
        sideSegForOldVert.emplace(oldV, sideIdx);
        return newV;
    };

    // 2. For each selected segment, emit frontier segment + quad cell in sourceCells
    for (u32 si : segIndices) {
        if (si >= cage.segments.size()) continue;
        const SplineSegment base = cage.segments[si];
        if (base.a >= cage.vertices.size() || base.b >= cage.vertices.size()) continue;

        const u32 na    = getOrCreateExtrudedVert(base.a);
        const u32 nb    = getOrCreateExtrudedVert(base.b);
        const u32 sideA = sideSegForOldVert[base.a];
        const u32 sideB = sideSegForOldVert[base.b];

        SplineSegment top{};
        top.id = nextIdStr(cage, "s");
        top.a  = na;
        top.b  = nb;
        top.ha = base.ha;
        top.hb = base.hb;
        const u32 topIdx = static_cast<u32>(cage.segments.size());
        cage.segments.push_back(std::move(top));
        frontierSegs.push_back(topIdx);

        // Quad loop: base (a->b), sideB (b->nb), top reversed (nb->na), sideA reversed (na->a)
        SplineCell cell{};
        cell.loops.push_back({
            {si,     false},
            {sideB,  false},
            {topIdx, true},
            {sideA,  true},
        });
        cage.sourceCells.push_back(std::move(cell));
    }

    return frontierSegs;
}

u32 autoWeldSplineVertex(SplineCageData& cage, u32 movedVert, f64 tolerance) {
    if (movedVert >= cage.vertices.size() || cage.vertices.size() < 2) return kInvalidU32;
    // Canonical coordinate-relative spline tolerance when no explicit tolerance is passed (never 2.5% of radius!)
    const f64 tol = (tolerance > 0.0) ? tolerance : std::max(static_cast<f64>(computeCageSphere(cage).r) * 1e-5, 1e-6);
    const f64 tol2 = tol * tol;

    const Vec3d pMoved = cage.vertices[movedVert].pos;
    u32 target = kInvalidU32;
    f64 bestD2 = tol2;
    for (u32 i = 0; i < cage.vertices.size(); ++i) {
        if (i == movedVert) continue;
        const Vec3d d = cage.vertices[i].pos - pMoved;
        const f64 d2 = dot(d, d);
        if (d2 <= bestD2) {
            bestD2 = d2;
            target = i;
        }
    }
    if (target == kInvalidU32) return kInvalidU32;

    // Preserve curved self-lobes connecting movedVert <-> target by splitting at t=0.5 before welding
    {
        std::vector<u32> curvedBridgeSegs;
        for (u32 i = 0; i < cage.segments.size(); ++i) {
            const auto& s = cage.segments[i];
            if ((s.a == movedVert && s.b == target) || (s.a == target && s.b == movedVert)) {
                if (length(cross(s.ha, s.hb)) > 1e-10) curvedBridgeSegs.push_back(i);
            }
        }
        for (u32 si : curvedBridgeSegs) subdivideSegmentAt(cage, si, 0.5);
    }

    // Track which segments originally touched movedVert so stationary spans always win on coincident duplicates
    std::vector<u8> wasMovedSeg(cage.segments.size(), 0u);
    for (size_t i = 0; i < cage.segments.size(); ++i) {
        if (cage.segments[i].a == movedVert || cage.segments[i].b == movedVert) {
            wasMovedSeg[i] = 1u;
        }
    }

    // Preserve freeHandles from movedVert onto target if target has none
    bool targetHasFree = false;
    for (const auto& fh : cage.freeHandles) {
        if (fh.vertex == target) { targetHasFree = true; break; }
    }
    if (!targetHasFree) {
        for (auto& fh : cage.freeHandles) {
            if (fh.vertex == movedVert) fh.vertex = target;
        }
    }

    // Remap movedVert -> target (keeping stationary target position!)
    for (auto& seg : cage.segments) {
        if (seg.a == movedVert) seg.a = target;
        if (seg.b == movedVert) seg.b = target;
    }
    for (auto& seq : cage.sequences) {
        if (seq.first == movedVert) seq.first = target;
    }

    // Identify duplicate coincident spans created by welding movedVert onto target (retain stationary span alone;
    // parallel curved spans with distinct loci are preserved!)
    const f64 spanTol = std::max(tol * 2.0, 1e-6);
    std::vector<u32> dupTarget(cage.segments.size(), kInvalidU32);
    std::vector<u8>  dupFlipped(cage.segments.size(), 0u);
    auto spansCoincident = [&](const SplineSegment& sm, const SplineSegment& ss, bool& outFlipped) -> bool {
        const bool sameDir = (sm.a == ss.a && sm.b == ss.b);
        const bool revDir  = (sm.a == ss.b && sm.b == ss.a);
        if (!sameDir && !revDir) return false;
        const Vec3d pa = cage.vertices[ss.a].pos;
        const Vec3d pb = cage.vertices[ss.b].pos;
        const Vec3d mHa = sameDir ? sm.ha : sm.hb;
        const Vec3d mHb = sameDir ? sm.hb : sm.ha;
        for (int k = 1; k <= 5; ++k) {
            const f64 t = static_cast<f64>(k) / 6.0;
            const Vec3d pm = evalCubic(pa, mHa, mHb, pb, t);
            const Vec3d ps = evalCubic(pa, ss.ha, ss.hb, pb, t);
            if (length(pm - ps) > spanTol) return false;
        }
        outFlipped = revDir && !sameDir;
        return true;
    };
    for (u32 i = 0; i < cage.segments.size(); ++i) {
        if (!wasMovedSeg[i] || cage.segments[i].a == cage.segments[i].b) continue;
        for (u32 j = 0; j < cage.segments.size(); ++j) {
            if (i == j || cage.segments[j].a == cage.segments[j].b) continue;
            if (wasMovedSeg[j] && j > i) continue; // prefer stationary span; if both moved, keep lower index
            if (dupTarget[j] != kInvalidU32) continue;
            bool flipped = false;
            if (spansCoincident(cage.segments[i], cage.segments[j], flipped)) {
                dupTarget[i] = j;
                dupFlipped[i] = flipped ? 1u : 0u;
                break;
            }
        }
    }

    // Remove degenerate zero-length segments (a == b) and coincident duplicates; build segment index remap
    std::vector<u32> segRemap(cage.segments.size(), kInvalidU32);
    std::vector<u8>  segFlip(cage.segments.size(), 0u);
    std::vector<SplineSegment> newSegs;
    newSegs.reserve(cage.segments.size());
    for (u32 i = 0; i < cage.segments.size(); ++i) {
        if (cage.segments[i].a == cage.segments[i].b || dupTarget[i] != kInvalidU32) continue;
        segRemap[i] = static_cast<u32>(newSegs.size());
        newSegs.push_back(std::move(cage.segments[i]));
    }
    for (u32 i = 0; i < dupTarget.size(); ++i) {
        if (dupTarget[i] != kInvalidU32) {
            segRemap[i] = segRemap[dupTarget[i]];
            segFlip[i]  = dupFlipped[i];
        }
    }
    cage.segments = std::move(newSegs);

    // Compact vertices (removing movedVert and any newly orphaned degree-0 vertices other than target)
    std::vector<u8> vertHasSeg(cage.vertices.size(), 0u);
    for (const auto& s : cage.segments) {
        if (s.a < vertHasSeg.size()) vertHasSeg[s.a] = 1u;
        if (s.b < vertHasSeg.size()) vertHasSeg[s.b] = 1u;
    }
    std::vector<u32> vertRemap(cage.vertices.size(), kInvalidU32);
    std::vector<SplineVertex> newVerts;
    newVerts.reserve(cage.vertices.size() - 1);
    for (u32 i = 0; i < cage.vertices.size(); ++i) {
        if (i == movedVert) continue;
        if (i != target && !cage.segments.empty() && !vertHasSeg[i]) continue;
        vertRemap[i] = static_cast<u32>(newVerts.size());
        newVerts.push_back(std::move(cage.vertices[i]));
    }
    cage.vertices = std::move(newVerts);
    const u32 newTarget = vertRemap[target];

    for (auto& s : cage.segments) {
        s.a = vertRemap[s.a];
        s.b = vertRemap[s.b];
    }

    // Remap sequences & sourceCells
    std::vector<SplineSequence> newSeqs;
    for (auto& seq : cage.sequences) {
        std::vector<u32> mapped;
        std::unordered_set<u32> seenInSeq;
        for (u32 si : seq.segments) {
            if (si < segRemap.size() && segRemap[si] != kInvalidU32) {
                if (seenInSeq.insert(segRemap[si]).second) mapped.push_back(segRemap[si]);
            }
        }
        if (mapped.empty()) continue;
        seq.segments = std::move(mapped);
        if (seq.first != kInvalidU32 && seq.first < vertRemap.size()) seq.first = vertRemap[seq.first];
        newSeqs.push_back(std::move(seq));
    }
    cage.sequences = std::move(newSeqs);
    repairSequenceRuns(cage);
    remapFreeHandles(cage, vertRemap);

    std::vector<SplineCell> newCells;
    for (auto& cell : cage.sourceCells) {
        SplineCell outCell{};
        for (auto& loop : cell.loops) {
            std::vector<SplineCellEdgeRef> ml;
            for (const auto& er : loop) {
                if (er.edge < segRemap.size() && segRemap[er.edge] != kInvalidU32) {
                    ml.push_back({segRemap[er.edge], static_cast<bool>(er.reversed ^ (segFlip[er.edge] != 0u))});
                }
            }
            if (ml.size() >= 2) outCell.loops.push_back(std::move(ml));
        }
        if (!outCell.loops.empty()) newCells.push_back(std::move(outCell));
    }
    cage.sourceCells = std::move(newCells);

    return newTarget;
}

u32 duplicateSplineSelection(SplineCageData& cage, SplineSelection& sel) {
    // Frame contract: Spline vertex-group Ctrl copies segments with BOTH endpoints selected
    std::vector<u32> segsToCopy;
    if (!sel.segments.empty()) {
        segsToCopy = sel.segments;
    } else if (sel.vertices.size() >= 2) {
        std::unordered_set<u32> vset(sel.vertices.begin(), sel.vertices.end());
        for (u32 i = 0; i < cage.segments.size(); ++i) {
            if (vset.contains(cage.segments[i].a) && vset.contains(cage.segments[i].b)) {
                segsToCopy.push_back(i);
            }
        }
    }
    if (segsToCopy.empty()) return 0;

    std::unordered_map<u32, u32> vClone;
    auto cloneV = [&](u32 oldV) -> u32 {
        auto it = vClone.find(oldV);
        if (it != vClone.end()) return it->second;
        const u32 nv = static_cast<u32>(cage.vertices.size());
        cage.vertices.push_back({nextIdStr(cage, "v"), cage.vertices[oldV].pos});
        vClone.emplace(oldV, nv);
        return nv;
    };

    SplineSequence newSeq{};
    newSeq.id = nextIdStr(cage, "q");
    newSeq.closed = false;
    std::vector<u32> newSegs;
    newSegs.reserve(segsToCopy.size());

    for (u32 si : segsToCopy) {
        if (si >= cage.segments.size()) continue;
        const SplineSegment src = cage.segments[si];
        SplineSegment dup = src;
        dup.id       = nextIdStr(cage, "s");
        dup.a        = cloneV(src.a);
        dup.b        = cloneV(src.b);
        dup.sequence = newSeq.id;
        if (newSeq.first == kInvalidU32) newSeq.first = dup.a;
        const u32 nsi = static_cast<u32>(cage.segments.size());
        cage.segments.push_back(std::move(dup));
        newSeq.segments.push_back(nsi);
        newSegs.push_back(nsi);
    }
    if (newSegs.size() >= 2 &&
        cage.segments[newSegs.front()].a == cage.segments[newSegs.back()].b) {
        newSeq.closed = true;
    }
    if (!newSeq.segments.empty()) cage.sequences.push_back(std::move(newSeq));
    repairSequenceRuns(cage);

    const bool hadSegs = !sel.segments.empty();
    sel.clear();
    if (hadSegs) {
        sel.segments = newSegs;
    } else {
        for (const auto& [oldV, newV] : vClone) insertUniqueSorted(sel.vertices, newV);
    }
    return static_cast<u32>(newSegs.size());
}

u32 extrudeSplinePatchCells(SplineCageData& cage,
                            std::span<const u32> cellIndices,
                            Vec3d offsetLocal,
                            std::vector<u32>& outNewCells) {
    outNewCells.clear();
    if (cellIndices.empty() || cage.sourceCells.empty()) return 0;

    std::unordered_set<u32> selCells;
    for (u32 ci : cellIndices) {
        if (ci < cage.sourceCells.size()) selCells.insert(ci);
    }
    if (selCells.empty()) return 0;

    // Count how many selected cells touch each segment: count == 1 means PERIMETER edge!
    std::unordered_map<u32, u32> segUseCount;
    std::unordered_set<u32> selVerts;
    for (u32 ci : selCells) {
        const auto& cell = cage.sourceCells[ci];
        if (cell.loops.empty()) continue;
        for (const auto& er : cell.loops[0]) {
            if (er.edge >= cage.segments.size()) continue;
            segUseCount[er.edge]++;
            selVerts.insert(cage.segments[er.edge].a);
            selVerts.insert(cage.segments[er.edge].b);
        }
    }

    // Determine which vertices are strictly interior to selected cells vs on perimeter
    std::unordered_set<u32> perimVerts;
    for (const auto& [segIdx, cnt] : segUseCount) {
        if (cnt == 1u) {
            perimVerts.insert(cage.segments[segIdx].a);
            perimVerts.insert(cage.segments[segIdx].b);
        }
    }

    // Clone perimeter vertices at +offsetLocal, and shift strictly interior selected vertices by +offsetLocal
    std::unordered_map<u32, u32> topVertOf;
    std::unordered_map<u32, u32> railSegOf;
    for (u32 vi : selVerts) {
        if (perimVerts.contains(vi)) {
            const u32 nv = static_cast<u32>(cage.vertices.size());
            cage.vertices.push_back({nextIdStr(cage, "v"), cage.vertices[vi].pos + offsetLocal});
            topVertOf[vi] = nv;

            SplineSegment rail{};
            rail.id = nextIdStr(cage, "s");
            rail.a  = vi;
            rail.b  = nv;
            const u32 rsi = static_cast<u32>(cage.segments.size());
            cage.segments.push_back(std::move(rail));
            railSegOf[vi] = rsi;
        } else {
            cage.vertices[vi].pos = cage.vertices[vi].pos + offsetLocal;
            topVertOf[vi] = vi;
        }
    }

    // Clone perimeter segments onto top cap & emit side wall quad sourceCells!
    std::unordered_map<u32, u32> topSegOf;
    u32 addedWalls = 0;
    for (u32 ci : selCells) {
        auto& cell = cage.sourceCells[ci];
        if (cell.loops.empty()) continue;
        for (auto& er : cell.loops[0]) {
            const u32 oldS = er.edge;
            if (oldS >= cage.segments.size()) continue;
            if (segUseCount[oldS] == 1u) {
                auto itTop = topSegOf.find(oldS);
                u32 newTopS = kInvalidU32;
                if (itTop == topSegOf.end()) {
                    // Whole-cell extrusion removes old planar Border flags so hole walls close (AGENTS.md)
                    cage.segments[oldS].boundary = false;
                    const SplineSegment src = cage.segments[oldS];
                    SplineSegment top = src;
                    top.boundary = false;
                    top.id = nextIdStr(cage, "s");
                    top.a  = topVertOf[src.a];
                    top.b  = topVertOf[src.b];
                    newTopS = static_cast<u32>(cage.segments.size());
                    cage.segments.push_back(std::move(top));
                    topSegOf[oldS] = newTopS;

                    // Side wall quad cell matching oriented edge (u -> v)
                    const u32 u = er.reversed ? src.b : src.a;
                    const u32 v = er.reversed ? src.a : src.b;
                    SplineCell wall{};
                    wall.loops.push_back({
                        {oldS, er.reversed},
                        {railSegOf[v], false},
                        {newTopS, !er.reversed},
                        {railSegOf[u], true}
                    });
                    cage.sourceCells.push_back(std::move(wall));
                    ++addedWalls;
                } else {
                    newTopS = itTop->second;
                }
                er.edge = newTopS;
            }
        }
        outNewCells.push_back(ci);
    }
    return addedWalls;
}

u32 deleteSplineSelection(SplineCageData& cage, SplineSelection& sel, bool dissolveDegree2) {
    if (sel.empty()) return 0;

    // Deleting a lone selected Bezier handle zeroes that handle (canonical HTML contract)
    if (sel.activeHandle.isValid() && sel.vertices.empty() && sel.segments.empty()) {
        if (sel.activeHandle.segIdx < cage.segments.size()) {
            auto& s = cage.segments[sel.activeHandle.segIdx];
            if (sel.activeHandle.isStart) s.ha = {0.0, 0.0, 0.0};
            else                          s.hb = {0.0, 0.0, 0.0};
            sel.activeHandle.clear();
            return 1u;
        }
        return 0u;
    }

    std::unordered_set<u32> delVerts(sel.vertices.begin(), sel.vertices.end());
    std::unordered_set<u32> delSegs(sel.segments.begin(), sel.segments.end());

    // Frame degree-2 run dissolution: deleting vertex-only interior curve knots bridges their 2 incident spans cleanly!
    // Works for single splits (exact de Casteljau inverse), adjacent runs of degree-2 vertices, and closed loops!
    if (dissolveDegree2 && delSegs.empty() && !delVerts.empty()) {
        std::vector<u32> vertsToDissolve(sel.vertices.begin(), sel.vertices.end());
        for (u32 v : vertsToDissolve) {
            if (v >= cage.vertices.size()) continue;
            std::vector<u32> inc;
            for (u32 i = 0; i < cage.segments.size(); ++i) {
                if (delSegs.contains(i)) continue;
                if (cage.segments[i].a == v || cage.segments[i].b == v) inc.push_back(i);
            }
            if (inc.size() != 2) continue;
            u32 s0Idx = inc[0], s1Idx = inc[1];
            // Order (s0Idx, s1Idx) along owning sequence traversal if both belong to the same sequence
            for (const auto& seq : cage.sequences) {
                const size_t n = seq.segments.size();
                if (n < 2) continue;
                for (size_t k = 0; k < n; ++k) {
                    const size_t nk = (k + 1) % n;
                    if (!seq.closed && nk == 0) continue;
                    if (seq.segments[k] == s1Idx && seq.segments[nk] == s0Idx) {
                        std::swap(s0Idx, s1Idx);
                        break;
                    }
                    if (seq.segments[k] == s0Idx && seq.segments[nk] == s1Idx) break;
                }
            }
            const SplineSegment s0 = cage.segments[s0Idx];
            const SplineSegment s1 = cage.segments[s1Idx];
            const u32 u = (s0.a == v) ? s0.b : s0.a;
            const u32 w = (s1.a == v) ? s1.b : s1.a;
            if (u == w) continue;

            // Exact de Casteljau subdivision inversion when tangent handles at v are collinear and nonzero:
            // At split parameter t: left inner handle = -t * Q, right inner handle = +(1-t) * Q,
            // so t = ||inV|| / (||inV|| + ||outV||), and outer handles scale by 1/t and 1/(1-t)!
            const Vec3d haOuter = (s0.a == u) ? s0.ha : s0.hb;
            const Vec3d hbInner = (s0.a == u) ? s0.hb : s0.ha; // points from v back toward u
            const Vec3d haInner = (s1.a == v) ? s1.ha : s1.hb; // points from v forward toward w
            const Vec3d hbOuter = (s1.a == v) ? s1.hb : s1.ha;

            Vec3d newHa = haOuter;
            Vec3d newHb = hbOuter;
            const f64 lenIn  = length(hbInner);
            const f64 lenOut = length(haInner);
            if (lenIn > 1e-12 && lenOut > 1e-12) {
                const Vec3d dirIn  = (-hbInner) * (1.0 / lenIn);
                const Vec3d dirOut = haInner * (1.0 / lenOut);
                if (dot(dirIn, dirOut) > 0.999) {
                    const f64 tSplit = std::clamp(lenIn / (lenIn + lenOut), 1e-6, 1.0 - 1e-6);
                    const Vec3d candHa = haOuter * (1.0 / tSplit);
                    const Vec3d candHb = hbOuter * (1.0 / (1.0 - tSplit));
                    // Verify actual de Casteljau round-trip reconstruction before scaling outer handles
                    // (prevents ballooning regular smooth curves like a 4-vertex Circle!)
                    const Vec3d pU = cage.vertices[u].pos;
                    const Vec3d pV = cage.vertices[v].pos;
                    const Vec3d pW = cage.vertices[w].pos;
                    const Vec3d p1 = pU + candHa;
                    const Vec3d p2 = pW + candHb;
                    const Vec3d q0 = pU + (p1 - pU) * tSplit;
                    const Vec3d q1 = p1 + (p2 - p1) * tSplit;
                    const Vec3d q2 = p2 + (pW - p2) * tSplit;
                    const Vec3d r0 = q0 + (q1 - q0) * tSplit;
                    const Vec3d r1 = q1 + (q2 - q1) * tSplit;
                    const Vec3d m  = r0 + (r1 - r0) * tSplit;
                    const f64 scale = std::max({length(pW - pU), length(pV - pU), length(pW - pV), 1e-3});
                    const f64 tol   = scale * 1e-3;
                    if (length(m - pV) <= tol &&
                        length((r0 - m) - hbInner) <= tol &&
                        length((r1 - m) - haInner) <= tol) {
                        newHa = candHa;
                        newHb = candHb;
                    }
                }
            }

            // Create bridged segment u -> w
            SplineSegment bridge{};
            bridge.id       = nextIdStr(cage, "s");
            bridge.a        = u;
            bridge.b        = w;
            bridge.ha       = newHa;
            bridge.hb       = newHb;
            bridge.sequence = (s0.sequence == s1.sequence) ? s0.sequence : std::string{};
            bridge.hasSoft  = s0.hasSoft || s1.hasSoft;
            bridge.soft     = s0.soft || s1.soft;
            bridge.hasBoundary = s0.hasBoundary || s1.hasBoundary;
            bridge.boundary = s0.boundary || s1.boundary;
            const u32 bridgeIdx = static_cast<u32>(cage.segments.size());
            cage.segments.push_back(std::move(bridge));

            // Replace (s0Idx, s1Idx) pair in sequences cleanly (removing s1Idx immediately so closed loops stay closed!)
            for (auto& seq : cage.sequences) {
                const size_t n = seq.segments.size();
                bool replaced = false;
                for (size_t k = 0; k < n; ++k) {
                    const size_t nk = (k + 1) % n;
                    if (!seq.closed && nk == 0) continue;
                    if ((seq.segments[k] == s0Idx && seq.segments[nk] == s1Idx) ||
                        (seq.segments[k] == s1Idx && seq.segments[nk] == s0Idx)) {
                        seq.segments[k] = bridgeIdx;
                        seq.segments.erase(seq.segments.begin() + static_cast<ptrdiff_t>(nk));
                        if (seq.first == v) seq.first = u;
                        replaced = true;
                        break;
                    }
                }
                if (!replaced) {
                    for (size_t k = 0; k < seq.segments.size(); ++k) {
                        if (seq.segments[k] == s0Idx) { seq.segments[k] = bridgeIdx; break; }
                    }
                }
            }
            for (auto& cell : cage.sourceCells) {
                for (auto& loop : cell.loops) {
                    for (size_t k = 0; k < loop.size(); ++k) {
                        const size_t nk = (k + 1) % loop.size();
                        if ((loop[k].edge == s0Idx && loop[nk].edge == s1Idx) ||
                            (loop[k].edge == s1Idx && loop[nk].edge == s0Idx)) {
                            const u32 startV = loop[k].reversed ? cage.segments[loop[k].edge].b : cage.segments[loop[k].edge].a;
                            loop[k] = {bridgeIdx, startV != u};
                            loop.erase(loop.begin() + static_cast<ptrdiff_t>(nk));
                            break;
                        }
                    }
                }
            }
            delSegs.insert(s0Idx);
            delSegs.insert(s1Idx);
        }
    }

    // Any remaining segment touching a deleted vertex is also deleted
    for (u32 i = 0; i < cage.segments.size(); ++i) {
        if (delVerts.contains(cage.segments[i].a) || delVerts.contains(cage.segments[i].b)) {
            delSegs.insert(i);
        }
    }

    const u32 removedCount = static_cast<u32>(delVerts.size() + delSegs.size());
    if (removedCount == 0) return 0;

    std::vector<u32> segRemap(cage.segments.size(), kInvalidU32);
    std::vector<SplineSegment> newSegs;
    for (u32 i = 0; i < cage.segments.size(); ++i) {
        if (delSegs.contains(i)) continue;
        segRemap[i] = static_cast<u32>(newSegs.size());
        newSegs.push_back(std::move(cage.segments[i]));
    }
    cage.segments = std::move(newSegs);

    // Compact orphaned degree-0 vertices left behind by deleted segments
    if (!delSegs.empty()) {
        std::vector<u8> stillHasSeg(cage.vertices.size(), 0u);
        for (const auto& s : cage.segments) {
            if (s.a < stillHasSeg.size()) stillHasSeg[s.a] = 1u;
            if (s.b < stillHasSeg.size()) stillHasSeg[s.b] = 1u;
        }
        for (u32 i = 0; i < cage.vertices.size(); ++i) {
            if (!stillHasSeg[i]) delVerts.insert(i);
        }
    }

    std::vector<u32> vertRemap(cage.vertices.size(), kInvalidU32);
    std::vector<SplineVertex> newVerts;
    for (u32 i = 0; i < cage.vertices.size(); ++i) {
        if (delVerts.contains(i)) continue;
        vertRemap[i] = static_cast<u32>(newVerts.size());
        newVerts.push_back(std::move(cage.vertices[i]));
    }
    cage.vertices = std::move(newVerts);

    for (auto& s : cage.segments) {
        s.a = vertRemap[s.a];
        s.b = vertRemap[s.b];
    }

    std::vector<SplineSequence> newSeqs;
    for (auto& seq : cage.sequences) {
        std::vector<u32> mapped;
        for (u32 si : seq.segments) {
            if (si < segRemap.size() && segRemap[si] != kInvalidU32) mapped.push_back(segRemap[si]);
        }
        if (mapped.empty()) continue;
        seq.segments = std::move(mapped);
        if (seq.first != kInvalidU32 && seq.first < vertRemap.size() && vertRemap[seq.first] != kInvalidU32) {
            seq.first = vertRemap[seq.first];
        } else {
            seq.first = cage.segments[seq.segments[0]].a;
        }
        newSeqs.push_back(std::move(seq));
    }
    cage.sequences = std::move(newSeqs);
    repairSequenceRuns(cage);
    remapFreeHandles(cage, vertRemap);

    std::vector<SplineCell> newCells;
    for (auto& cell : cage.sourceCells) {
        bool valid = true;
        SplineCell outCell{};
        for (const auto& loop : cell.loops) {
            std::vector<SplineCellEdgeRef> ml;
            for (const auto& er : loop) {
                if (er.edge >= segRemap.size() || segRemap[er.edge] == kInvalidU32) {
                    valid = false;
                    break;
                }
                ml.push_back({segRemap[er.edge], er.reversed});
            }
            if (!valid || ml.size() < 2) { valid = false; break; }
            outCell.loops.push_back(std::move(ml));
        }
        if (valid && !outCell.loops.empty()) newCells.push_back(std::move(outCell));
    }
    cage.sourceCells = std::move(newCells);

    sel.clear();
    return removedCount;
}

// =============================================================================
// Advanced Frame Core Spline Tools (Outline, Bevel, Line Cut, Toggle Border, Handle Equal/Hard)
// =============================================================================

namespace {

void ensureCanonicalCageIds(SplineCageData& cage) {
    u32 maxNum = std::max(cage.nextId, static_cast<u32>(cage.vertices.size() + cage.segments.size() + cage.sequences.size() + 1u));
    std::unordered_set<std::string> seenV, seenS, seenQ;
    for (u32 i = 0; i < cage.vertices.size(); ++i) {
        if (cage.vertices[i].id.empty() || !seenV.insert(cage.vertices[i].id).second) {
            std::string nid = spline_line_cut::nextBase36Id(maxNum, 'v');
            while (!seenV.insert(nid).second) nid = spline_line_cut::nextBase36Id(maxNum, 'v');
            cage.vertices[i].id = std::move(nid);
        }
    }
    for (u32 i = 0; i < cage.segments.size(); ++i) {
        if (cage.segments[i].id.empty() || !seenS.insert(cage.segments[i].id).second) {
            std::string nid = spline_line_cut::nextBase36Id(maxNum, 's');
            while (!seenS.insert(nid).second) nid = spline_line_cut::nextBase36Id(maxNum, 's');
            cage.segments[i].id = std::move(nid);
        }
    }
    for (auto& q : cage.sequences) {
        if (q.id.empty() || !seenQ.insert(q.id).second) {
            std::string nid = spline_line_cut::nextBase36Id(maxNum, 'q');
            while (!seenQ.insert(nid).second) nid = spline_line_cut::nextBase36Id(maxNum, 'q');
            q.id = std::move(nid);
        }
        for (u32 si : q.segments) {
            if (si < cage.segments.size() && cage.segments[si].sequence.empty()) {
                cage.segments[si].sequence = q.id;
            }
        }
    }
    for (u32 i = 0; i < cage.segments.size(); ++i) {
        if (cage.segments[i].sequence.empty()) {
            SplineSequence q{};
            q.id = spline_line_cut::nextBase36Id(maxNum, 'q');
            while (!seenQ.insert(q.id).second) q.id = spline_line_cut::nextBase36Id(maxNum, 'q');
            q.closed = false;
            q.first = cage.segments[i].a;
            q.segments = {i};
            cage.segments[i].sequence = q.id;
            cage.sequences.push_back(std::move(q));
        }
    }
    cage.nextId = std::max(cage.nextId, maxNum);
}

} // namespace

std::vector<u32> outlineSplineSelection(SplineCageData& cage,
                                        std::span<const u32> segIndices,
                                        f64 offsetDist,
                                        bool connectRings) {
    std::vector<u32> newSegs;
    if (segIndices.empty() || !std::isfinite(offsetDist) || std::abs(offsetDist) < 1e-9) return newSegs;

    SplineCageData work = cage;
    ensureCanonicalCageIds(work);

    std::vector<std::string> segIds;
    std::unordered_set<std::string> segIdSet;
    std::vector<u32> origSegs;
    for (u32 si : segIndices) {
        if (si >= work.segments.size()) continue;
        if (segIdSet.insert(work.segments[si].id).second) {
            segIds.push_back(work.segments[si].id);
            origSegs.push_back(si);
        }
    }
    if (segIds.empty()) return newSegs;

    frame::spline_outline_cage::PreparedSplineOutline prepared{};
    frame::spline_outline_cage::OutlineApplyResult res{};
    std::string err;
    if (!frame::spline_outline_cage::prepareSplineOutlineFlexible(work, segIds, {}, prepared, &err) ||
        !frame::spline_outline_cage::applySplineOutline(work, segIds, offsetDist, {}, &prepared, res, &err)) {
        return newSegs;
    }

    SplineCageData out = std::move(res.data);
    std::unordered_map<std::string, u32> vertById, segById;
    for (u32 i = 0; i < out.vertices.size(); ++i) vertById.emplace(out.vertices[i].id, i);
    for (u32 i = 0; i < out.segments.size(); ++i) segById.emplace(out.segments[i].id, i);

    for (const auto& sid : res.generated.segments) {
        auto it = segById.find(sid);
        if (it != segById.end()) newSegs.push_back(it->second);
    }

    if (connectRings && !newSegs.empty()) {
        std::unordered_map<std::string, u32> origVertById;
        for (u32 i = 0; i < work.vertices.size(); ++i) origVertById.emplace(work.vertices[i].id, i);
        std::unordered_map<std::string, std::unordered_set<std::string>> candidates;
        for (const auto& comp : res.generated.components) {
            for (const auto& srcSid : comp.sourceSegments) {
                for (u32 si : origSegs) {
                    if (work.segments[si].id != srcSid) continue;
                    const std::string& va = work.vertices[work.segments[si].a].id;
                    const std::string& vb = work.vertices[work.segments[si].b].id;
                    for (const auto& w : comp.vertices) {
                        candidates[va].insert(w);
                        candidates[vb].insert(w);
                    }
                }
            }
        }
        std::vector<std::string> cornerOrder;
        std::unordered_set<std::string> cornerSeen;
        for (u32 si : origSegs) {
            const std::string& va = work.vertices[work.segments[si].a].id;
            const std::string& vb = work.vertices[work.segments[si].b].id;
            if (cornerSeen.insert(va).second) cornerOrder.push_back(va);
            if (cornerSeen.insert(vb).second) cornerOrder.push_back(vb);
        }

        std::unordered_map<u32, u32> origToCopyV;
        std::unordered_map<u32, u32> bridgeSegByOrigV;
        for (const auto& vid : cornerOrder) {
            auto itOrig = origVertById.find(vid);
            if (itOrig == origVertById.end()) continue;
            const Vec3d p = work.vertices[itOrig->second].pos;

            std::string bestW;
            f64 bestD = std::numeric_limits<f64>::infinity();
            auto evalCand = [&](const std::string& wid) {
                if (wid == vid) return;
                auto itW = vertById.find(wid);
                if (itW == vertById.end()) return;
                const f64 d = length(out.vertices[itW->second].pos - p);
                if (d < bestD) { bestD = d; bestW = wid; }
            };
            auto itC = candidates.find(vid);
            if (itC != candidates.end() && !itC->second.empty()) {
                for (const auto& w : itC->second) evalCand(w);
            } else {
                for (const auto& w : res.generated.vertices) evalCand(w);
            }
            if (bestW.empty()) continue;

            u32 vIdx = kInvalidU32;
            auto itV = vertById.find(vid);
            if (itV != vertById.end()) {
                vIdx = itV->second;
            } else {
                vIdx = static_cast<u32>(out.vertices.size());
                out.vertices.push_back({vid, p});
                vertById.emplace(vid, vIdx);
            }
            const u32 wIdx = vertById.at(bestW);
            origToCopyV[vIdx] = wIdx;

            u32 existingBridge = kInvalidU32;
            for (u32 i = 0; i < out.segments.size(); ++i) {
                if ((out.segments[i].a == vIdx && out.segments[i].b == wIdx) ||
                    (out.segments[i].a == wIdx && out.segments[i].b == vIdx)) {
                    existingBridge = i;
                    break;
                }
            }
            if (existingBridge == kInvalidU32) {
                SplineSequence q{};
                q.id = spline_line_cut::nextBase36Id(out.nextId, 'q');
                q.closed = false;
                q.first = vIdx;
                SplineSegment b{};
                b.id = spline_line_cut::nextBase36Id(out.nextId, 's');
                b.a = vIdx;
                b.b = wIdx;
                b.sequence = q.id;
                existingBridge = static_cast<u32>(out.segments.size());
                q.segments.push_back(existingBridge);
                out.segments.push_back(std::move(b));
                out.sequences.push_back(std::move(q));
            }
            bridgeSegByOrigV[vIdx] = existingBridge;
        }

        // Populate quad sourceCells between original & offset loops when matched 1:1
        for (u32 si : origSegs) {
            auto itSeg = segById.find(work.segments[si].id);
            if (itSeg == segById.end()) continue;
            const u32 origOutSi = itSeg->second;
            const u32 va = out.segments[origOutSi].a;
            const u32 vb = out.segments[origOutSi].b;
            auto itCa = origToCopyV.find(va);
            auto itCb = origToCopyV.find(vb);
            auto itBa = bridgeSegByOrigV.find(va);
            auto itBb = bridgeSegByOrigV.find(vb);
            if (itCa == origToCopyV.end() || itCb == origToCopyV.end() ||
                itBa == bridgeSegByOrigV.end() || itBb == bridgeSegByOrigV.end()) continue;
            const u32 wa = itCa->second;
            const u32 wb = itCb->second;
            u32 genSi = kInvalidU32;
            bool genRev = false;
            for (u32 gsi : newSegs) {
                if (out.segments[gsi].a == wa && out.segments[gsi].b == wb) { genSi = gsi; genRev = true; break; }
                if (out.segments[gsi].a == wb && out.segments[gsi].b == wa) { genSi = gsi; genRev = false; break; }
            }
            if (genSi == kInvalidU32) continue;
            const bool baRev = (out.segments[itBa->second].a != wa);
            const bool bbRev = (out.segments[itBb->second].a != vb);
            SplineCell cell{};
            cell.loops.push_back({
                {origOutSi, false},
                {itBb->second, bbRev},
                {genSi, genRev},
                {itBa->second, baRev}
            });
            out.sourceCells.push_back(std::move(cell));
        }
    }

    cage = std::move(out);
    return newSegs;
}

u32 bevelSplineVertices(SplineCageData& cage,
                        std::span<const u32> vertIndices,
                        f64 radius) {
    if (vertIndices.empty() || !std::isfinite(radius) || radius <= 1e-9) return 0;
    SplineCageData work = cage;
    ensureCanonicalCageIds(work);

    frame::spline_bevel::BevelArgs args{};
    args.curve = true;
    args.size = radius;
    args.round = true;
    std::unordered_set<std::string> seen;
    for (u32 vi : vertIndices) {
        if (vi < work.vertices.size() && seen.insert(work.vertices[vi].id).second) {
            args.vertices.push_back(work.vertices[vi].id);
        }
    }
    if (args.vertices.empty()) return 0;

    frame::spline_bevel::BevelResult res{};
    std::string err;
    if (!frame::spline_bevel::bevelCage(work, args, res, &err)) return 0;
    std::unordered_set<std::string> afterVertIds;
    afterVertIds.reserve(res.data.vertices.size() * 2u + 1u);
    for (const auto& v : res.data.vertices) afterVertIds.insert(v.id);
    u32 beveledCount = 0u;
    for (const auto& vid : args.vertices) {
        if (!afterVertIds.contains(vid)) ++beveledCount;
    }
    if (beveledCount == 0u) return 0;
    cage = std::move(res.data);
    return beveledCount;
}

u32 bevelSplineCageEdges(SplineCageData& cage,
                         std::span<const u32> segIndices,
                         f64 size,
                         bool round) {
    if (!std::isfinite(size) || size <= 1e-9) return 0;
    SplineCageData work = cage;
    ensureCanonicalCageIds(work);

    frame::spline_bevel::BevelArgs args{};
    args.curve = false;
    args.size = size;
    args.round = round;
    std::unordered_set<std::string> seen;
    for (u32 si : segIndices) {
        if (si < work.segments.size() && seen.insert(work.segments[si].id).second) {
            args.edges.push_back(work.segments[si].id);
        }
    }
    frame::spline_bevel::BevelResult res{};
    std::string err;
    if (!frame::spline_bevel::bevelCage(work, args, res, &err)) return 0;
    cage = std::move(res.data);
    return res.report.edges;
}

u32 splineLineCut(SplineCageData& cage,
                  Vec3d cutA,
                  Vec3d cutB,
                  Vec3d viewDir,
                  std::span<const u32> allowedSegments,
                  bool allowCellBridges) {
    return frame::spline_line_cut::executeWorldCut(cage, cutA, cutB, viewDir, allowedSegments, allowCellBridges);
}

bool toggleBorderOnSegments(SplineCageData& cage, std::span<const u32> segIndices) {
    if (segIndices.empty()) return false;
    bool anyUnmarked = false;
    for (u32 si : segIndices) {
        if (si < cage.segments.size() && (!cage.segments[si].hasBoundary || !cage.segments[si].boundary)) {
            anyUnmarked = true;
            break;
        }
    }
    for (u32 si : segIndices) {
        if (si < cage.segments.size()) {
            cage.segments[si].hasBoundary = true;
            cage.segments[si].boundary    = anyUnmarked;
        }
    }
    // Canonical HTML contract: clearing cached sourceCells forces geometric cell re-resolution
    // so toggling Border immediately removes/restores the smaller connected region!
    cage.sourceCells.clear();
    return true;
}

bool equalizeVertexHandles(SplineCageData& cage, u32 vertIdx) {
    if (vertIdx >= cage.vertices.size()) return false;
    std::vector<Vec3d*> nz;
    for (auto& s : cage.segments) {
        if (s.a == vertIdx && length(s.ha) > 1e-9) nz.push_back(&s.ha);
        if (s.b == vertIdx && length(s.hb) > 1e-9) nz.push_back(&s.hb);
    }
    for (auto& fh : cage.freeHandles) {
        if (fh.vertex == vertIdx) {
            if (length(fh.in) > 1e-9)  nz.push_back(&fh.in);
            if (length(fh.out) > 1e-9) nz.push_back(&fh.out);
        }
    }
    if (nz.size() < 2) return false;

    if (nz.size() == 2) {
        // Canonical HTML Equal contract: average opposing vectors (h0 - h1) / 2!
        const Vec3d avg = ((*nz[0]) - (*nz[1])) * 0.5;
        if (length(avg) > 1e-9) {
            *nz[0] = avg;
            *nz[1] = -avg;
            return true;
        }
    }
    f64 avgLen = 0.0;
    for (Vec3d* h : nz) avgLen += length(*h);
    avgLen /= static_cast<f64>(nz.size());
    if (avgLen < 1e-9) return false;
    for (Vec3d* h : nz) {
        const f64 l = length(*h);
        if (l > 1e-9) *h = (*h) * (avgLen / l);
    }
    return true;
}

bool setVertexHandlesHard(SplineCageData& cage, u32 vertIdx) {
    if (vertIdx >= cage.vertices.size()) return false;
    bool any = false;
    for (auto& s : cage.segments) {
        if (s.a == vertIdx) { s.ha = {0, 0, 0}; any = true; }
        if (s.b == vertIdx) { s.hb = {0, 0, 0}; any = true; }
    }
    return any;
}

bool setVertexHandlesSoft(SplineCageData& cage, u32 vertIdx) {
    if (vertIdx >= cage.vertices.size()) return false;
    struct Inc {
        u32 segIdx;
        bool isStart;
        u32 otherVert;
        bool usable = false;
        Vec3d chord{};
        Vec3d dir{};
        f64 len = 0.0;
        Vec3d proj{};
        f64 px = 0.0, py = 0.0, ang = 0.0;
    };
    const Vec3d p = cage.vertices[vertIdx].pos;
    std::vector<Inc> incs;
    for (u32 i = 0; i < cage.segments.size(); ++i) {
        if (cage.segments[i].a == vertIdx) incs.push_back({i, true, cage.segments[i].b});
        if (cage.segments[i].b == vertIdx) incs.push_back({i, false, cage.segments[i].a});
    }
    if (incs.empty()) return false;

    auto safeUnitD = [](Vec3d v) -> Vec3d {
        const f64 l = length(v);
        return (l > 0.0 && std::isfinite(l)) ? (v * (1.0 / l)) : Vec3d{0.0, 0.0, 0.0};
    };
    auto orthoVecD = [&](Vec3d v) -> Vec3d {
        Vec3d t{0.0, 0.0, 0.0};
        if (std::abs(v.x) <= std::abs(v.y) && std::abs(v.x) <= std::abs(v.z)) t.x = 1.0;
        else if (std::abs(v.y) <= std::abs(v.z)) t.y = 1.0;
        else t.z = 1.0;
        return safeUnitD(cross(v, t));
    };

    for (auto& inc : incs) {
        const Vec3d ch = cage.vertices[inc.otherVert].pos - p;
        const f64 chLen = length(ch);
        const Vec3d curH = inc.isStart ? cage.segments[inc.segIdx].ha : cage.segments[inc.segIdx].hb;
        const f64 hLen = length(curH);
        inc.usable = hLen > std::max(1e-6, 1e-8 * chLen);
        inc.chord  = safeUnitD(ch);
        inc.dir    = safeUnitD(inc.usable ? curH : ch);
        inc.len    = inc.usable ? hLen : (chLen / 3.0);
        cage.segments[inc.segIdx].hasSoft = true;
        cage.segments[inc.segIdx].soft    = true;
    }

    // Check if already coplanar & evenly spaced (matches HTML J() no-op check!)
    bool allUsable = true;
    for (const auto& inc : incs) if (!inc.usable) { allUsable = false; break; }
    if (allUsable) {
        if (incs.size() < 2u) return false;
        if (incs.size() == 2u) {
            if (dot(incs[0].dir, incs[1].dir) < 0.0 && length(cross(incs[0].dir, incs[1].dir)) < 1e-12) return false;
        } else {
            Vec3d nBest{0.0, 0.0, 0.0};
            for (size_t i = 1; i < incs.size(); ++i) {
                const Vec3d c = cross(incs[0].dir, incs[i].dir);
                if (dot(c, c) > dot(nBest, nBest)) nBest = c;
            }
            if (dot(nBest, nBest) >= 1e-20) {
                const Vec3d nU = safeUnitD(nBest);
                bool coplanar = true;
                for (const auto& inc : incs) if (std::abs(dot(nU, inc.dir)) > 1e-12) { coplanar = false; break; }
                if (coplanar) {
                    const Vec3d bx = incs[0].dir;
                    const Vec3d by = cross(nU, bx);
                    std::vector<f64> angs;
                    angs.reserve(incs.size());
                    for (const auto& inc : incs) angs.push_back(std::atan2(dot(inc.dir, by), dot(inc.dir, bx)));
                    std::sort(angs.begin(), angs.end());
                    const f64 step = (2.0 * kPiD) / static_cast<f64>(incs.size());
                    bool even = true;
                    for (size_t i = 0; i < angs.size(); ++i) {
                        const f64 diff = (i + 1 < angs.size()) ? (angs[i + 1] - angs[i]) : (angs[0] + 2.0 * kPiD - angs[i]);
                        if (std::abs(diff - step) >= 1e-12) { even = false; break; }
                    }
                    if (even) return false;
                }
            }
        }
    }

    const size_t a = incs.size();
    if (a == 1u) {
        const Vec3d h = incs[0].dir * incs[0].len;
        if (incs[0].isStart) cage.segments[incs[0].segIdx].ha = h;
        else                 cage.segments[incs[0].segIdx].hb = h;
        return true;
    }
    if (a == 2u) {
        Vec3d e = incs[0].dir - incs[1].dir;
        if (dot(e, e) < 1e-20) e = incs[0].chord - incs[1].chord;
        if (dot(e, e) < 1e-20) {
            const Vec3d t = incs[0].dir;
            const Vec3d o0 = incs[0].isStart ? cage.segments[incs[0].segIdx].hb : cage.segments[incs[0].segIdx].ha;
            const Vec3d o1 = incs[1].isStart ? cage.segments[incs[1].segIdx].hb : cage.segments[incs[1].segIdx].ha;
            e = o0 - o1;
            e = e - t * dot(e, t);
            if (dot(e, e) < 1e-20) e = orthoVecD(dot(t, t) > 0.5 ? t : Vec3d{1.0, 0.0, 0.0});
        }
        e = safeUnitD(e);
        if (incs[0].isStart) cage.segments[incs[0].segIdx].ha = e * incs[0].len;
        else                 cage.segments[incs[0].segIdx].hb = e * incs[0].len;
        if (incs[1].isStart) cage.segments[incs[1].segIdx].ha = e * (-incs[1].len);
        else                 cage.segments[incs[1].segIdx].hb = e * (-incs[1].len);
        return true;
    }

    // Valence >= 3: exact HTML J() coplanar tangent-plane PCA + evenly spaced star directions!
    Vec3d mean{0.0, 0.0, 0.0};
    for (const auto& inc : incs) mean = mean + inc.dir * (1.0 / static_cast<f64>(a));
    f64 cov[9] = {};
    for (const auto& inc : incs) {
        const Vec3d d = inc.dir - mean;
        const f64 dv[3] = {d.x, d.y, d.z};
        for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) cov[3 * r + c] += dv[r] * dv[c] / static_cast<f64>(a);
    }
    f64 eigV[9] = {1,0,0, 0,1,0, 0,0,1};
    constexpr int kPairs[3][2] = {{0,1},{0,2},{1,2}};
    for (int iter = 0; iter < 12; ++iter) {
        bool changed = false;
        for (const auto& pr : kPairs) {
            const int r = pr[0], c = pr[1];
            const f64 o = cov[3 * r + c];
            if (std::abs(o) <= 1e-15 * std::max(1.0, std::abs(cov[3 * r + r]) + std::abs(cov[3 * c + c]))) continue;
            changed = true;
            const f64 tau = (cov[3 * c + c] - cov[3 * r + r]) / (2.0 * o);
            const f64 t   = (tau < 0.0 ? -1.0 : 1.0) / (std::abs(tau) + std::hypot(1.0, tau));
            const f64 cs  = 1.0 / std::hypot(1.0, t);
            const f64 sn  = t * cs;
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
        auto projMin = [&](Vec3d v) -> Vec3d {
            Vec3d out{0.0, 0.0, 0.0};
            for (const auto& bv : minSpace) out = out + bv * dot(v, bv);
            return out;
        };
        std::vector<Vec3d> cands{mean};
        for (size_t i = 0; i < a; ++i) cands.push_back(cross(incs[i].dir, incs[(i + 1) % a].dir));
        f64 bestL2 = 0.0;
        for (const auto& cv : cands) {
            const Vec3d pv = projMin(cv);
            const f64 l2 = dot(pv, pv);
            if (l2 > bestL2 + 1e-20) { normal = pv; bestL2 = l2; }
        }
        if (bestL2 < 1e-20) {
            Vec3d seed{1.0, 0.0, 0.0};
            for (const auto& inc : incs) if (dot(inc.dir, inc.dir) > 0.5) { seed = inc.dir; break; }
            normal = projMin(orthoVecD(seed));
            if (dot(normal, normal) < 1e-20) normal = minSpace[0];
        }
    }
    normal = safeUnitD(normal);
    const int domAxis = (std::abs(normal.x) >= std::abs(normal.y) && std::abs(normal.x) >= std::abs(normal.z))
                            ? 0 : (std::abs(normal.y) >= std::abs(normal.z) ? 1 : 2);
    if ((domAxis == 0 && normal.x < 0.0) || (domAxis == 1 && normal.y < 0.0) || (domAxis == 2 && normal.z < 0.0)) {
        normal = normal * -1.0;
    }

    auto projPlane = [&](Vec3d v) -> Vec3d { return v - normal * dot(v, normal); };
    Vec3d uAxis{0.0, 0.0, 0.0};
    for (auto& inc : incs) {
        inc.proj = projPlane(inc.dir);
        if (dot(inc.proj, inc.proj) < 1e-20) inc.proj = projPlane(inc.chord);
        if (dot(inc.proj, inc.proj) > dot(uAxis, uAxis) + 1e-14) uAxis = inc.proj;
    }
    if (dot(uAxis, uAxis) < 1e-20) uAxis = orthoVecD(normal);
    uAxis = safeUnitD(uAxis);
    const Vec3d vAxis = safeUnitD(cross(normal, uAxis));
    for (auto& inc : incs) {
        inc.px  = dot(inc.proj, uAxis);
        inc.py  = dot(inc.proj, vAxis);
        inc.ang = std::atan2(inc.py, inc.px);
    }
    std::sort(incs.begin(), incs.end(), [](const Inc& x, const Inc& y) {
        if (x.ang != y.ang) return x.ang < y.ang;
        if (x.segIdx != y.segIdx) return x.segIdx < y.segIdx;
        return x.isStart < y.isStart;
    });
    const f64 step = (2.0 * kPiD) / static_cast<f64>(a);
    f64 sumC = 0.0, sumS = 0.0;
    for (size_t i = 0; i < a; ++i) {
        const f64 ca = std::cos(static_cast<f64>(i) * step);
        const f64 sa = std::sin(static_cast<f64>(i) * step);
        sumC += incs[i].px * ca + incs[i].py * sa;
        sumS += incs[i].py * ca - incs[i].px * sa;
    }
    const f64 baseAng = (std::hypot(sumC, sumS) > 1e-14) ? std::atan2(sumS, sumC) : incs[0].ang;
    for (size_t i = 0; i < a; ++i) {
        const f64 ang = baseAng + static_cast<f64>(i) * step;
        const Vec3d hDir = uAxis * std::cos(ang) + vAxis * std::sin(ang);
        const Vec3d h = hDir * incs[i].len;
        if (incs[i].isStart) cage.segments[incs[i].segIdx].ha = h;
        else                 cage.segments[incs[i].segIdx].hb = h;
    }
    return true;
}

bool convertMeshToSplinePatch(const CanonicalMesh& mesh,
                              SplineCageData& outCage,
                              f32 creaseAngleDeg) {
    outCage = SplineCageData{};
    outCage.version = 4;
    const u32 tc = static_cast<u32>(mesh.indices.size() / 3);
    if (tc == 0 || mesh.positions.empty()) return false;

    // 1. Unified engineering surface recognition (planes, cylinders, cones, spheres,
    //    translated & revolved solids, multi-component parts) in millimeter scale.
    {
        const u32 vc = static_cast<u32>(mesh.positions.size());
        std::vector<f64> posMm(static_cast<size_t>(vc) * 3u);
        for (u32 i = 0; i < vc; ++i) {
            posMm[static_cast<size_t>(i) * 3u + 0u] = static_cast<f64>(mesh.positions[i].x) * 1000.0;
            posMm[static_cast<size_t>(i) * 3u + 1u] = static_cast<f64>(mesh.positions[i].y) * 1000.0;
            posMm[static_cast<size_t>(i) * 3u + 2u] = static_cast<f64>(mesh.positions[i].z) * 1000.0;
        }
        frame::surface_recognition::RecognitionOptions rOpts{};
        rOpts.featureAngle = std::clamp(static_cast<f64>(creaseAngleDeg), 5.0, 175.0);
        frame::surface_recognition::RecognitionResult rec{};
        std::string recErr;
        if (frame::surface_recognition::recognizeMesh(
                nullptr, posMm.data(), vc, mesh.indices.data(), static_cast<u32>(mesh.indices.size()),
                rOpts, rec, &recErr)) {
            auto scaleCageMmToM = [](SplineCageData& c) {
                for (auto& v : c.vertices) v.pos = v.pos * 0.001;
                for (auto& s : c.segments) { s.ha = s.ha * 0.001; s.hb = s.hb * 0.001; }
                for (auto& fh : c.freeHandles) { fh.in = fh.in * 0.001; fh.out = fh.out * 0.001; }
            };
            SplineCageData cand{};
            bool haveCand = false;
            if (rec.hasData && !rec.data.segments.empty() && rec.report.fallback != "source-triangles") {
                cand = std::move(rec.data);
                scaleCageMmToM(cand);
                haveCand = true;
            } else if (rec.hasParts && !rec.parts.empty()) {
                cand.version = 4;
                cand.approxAngle = 10.0;
                cand.nextId = 1u;
                for (auto& part : rec.parts) {
                    if (part.data.segments.empty()) continue;
                    scaleCageMmToM(part.data);
                    const u32 vOff = static_cast<u32>(cand.vertices.size());
                    const u32 sOff = static_cast<u32>(cand.segments.size());
                    for (auto& v : part.data.vertices) {
                        v.id = spline_line_cut::nextBase36Id(cand.nextId, 'v');
                        cand.vertices.push_back(std::move(v));
                    }
                    std::unordered_map<std::string, std::string> qMap;
                    for (auto& q : part.data.sequences) {
                        const std::string newQid = spline_line_cut::nextBase36Id(cand.nextId, 'q');
                        qMap.emplace(q.id, newQid);
                        q.id = newQid;
                        if (q.first != kInvalidU32) q.first += vOff;
                        for (u32& si : q.segments) si += sOff;
                        cand.sequences.push_back(std::move(q));
                    }
                    for (auto& s : part.data.segments) {
                        s.id = spline_line_cut::nextBase36Id(cand.nextId, 's');
                        s.a += vOff;
                        s.b += vOff;
                        auto qi = qMap.find(s.sequence);
                        if (qi != qMap.end()) s.sequence = qi->second;
                        cand.segments.push_back(std::move(s));
                    }
                }
                haveCand = !cand.segments.empty();
            }
            if (haveCand) {
                if (cand.sourceCells.empty()) cand.sourceCells = resolveSplineCells(cand);
                if (!cand.sourceCells.empty()) {
                    outCage = std::move(cand);
                    return true;
                }
            }
        }
    }

    const auto topo = mesh_edit::LogicalMeshTopology::build(mesh);
    const u32 nv = topo.logicalVertexCount();
    if (nv < 3) return false;

    // Per-triangle face normals & logical corner triples
    std::vector<Vec3d> triNormals(tc, {0.0, 1.0, 0.0});
    std::vector<std::array<u32, 3>> triVerts(tc);
    for (u32 t = 0; t < tc; ++t) {
        const u32 a = topo.vertToLogical[mesh.indices[t * 3 + 0]];
        const u32 b = topo.vertToLogical[mesh.indices[t * 3 + 1]];
        const u32 c = topo.vertToLogical[mesh.indices[t * 3 + 2]];
        triVerts[t] = {a, b, c};
        const Vec3f pa = topo.logicalPositions[a];
        const Vec3f pb = topo.logicalPositions[b];
        const Vec3f pc = topo.logicalPositions[c];
        const Vec3d e1{pb.x - pa.x, pb.y - pa.y, pb.z - pa.z};
        const Vec3d e2{pc.x - pa.x, pc.y - pa.y, pc.z - pa.z};
        const Vec3d n = cross(e1, e2);
        const f64 nl = length(n);
        triNormals[t] = nl > 1e-12 ? (n * (1.0 / nl)) : Vec3d{0.0, 1.0, 0.0};
    }

    // 1. Pair coplanar/smooth adjacent triangles into convex quads (longest/coplanar diagonal first)
    struct PairCand {
        u32 t0;
        u32 t1;
        f64 score;
        std::array<u32, 4> quad;
    };
    std::vector<PairCand> cands;
    cands.reserve(topo.uniqueEdges.size());
    const f64 quadCosMin = std::cos(18.0 * (kPiD / 180.0));

    for (size_t ei = 0; ei < topo.uniqueEdges.size(); ++ei) {
        const auto& inc = topo.edgeIncidentTris[ei];
        if (inc.size() != 2) continue;
        const u32 t0 = inc[0];
        const u32 t1 = inc[1];
        const f64 dp = dot(triNormals[t0], triNormals[t1]);
        if (dp < quadCosMin) continue;

        const mesh_edit::EdgeKey ek = topo.uniqueEdges[ei];
        // Find ordered loop of t0 such that shared edge is (u -> v) in t0, then opposite vertex in t1 is w1
        const auto& v0 = triVerts[t0];
        const auto& v1 = triVerts[t1];
        int ePos0 = -1;
        for (int k = 0; k < 3; ++k) {
            if (mesh_edit::EdgeKey::make(v0[k], v0[(k + 1) % 3]) == ek) { ePos0 = k; break; }
        }
        if (ePos0 < 0) continue;
        const u32 q0 = v0[ePos0];
        const u32 q2 = v0[(ePos0 + 1) % 3];
        const u32 q3 = v0[(ePos0 + 2) % 3];
        u32 q1 = kInvalidU32;
        for (int k = 0; k < 3; ++k) {
            if (v1[k] != q0 && v1[k] != q2) { q1 = v1[k]; break; }
        }
        if (q1 == kInvalidU32 || q1 == q3) continue;

        // Convexity check in face plane
        const Vec3d p0{topo.logicalPositions[q0].x, topo.logicalPositions[q0].y, topo.logicalPositions[q0].z};
        const Vec3d p1{topo.logicalPositions[q1].x, topo.logicalPositions[q1].y, topo.logicalPositions[q1].z};
        const Vec3d p2{topo.logicalPositions[q2].x, topo.logicalPositions[q2].y, topo.logicalPositions[q2].z};
        const Vec3d p3{topo.logicalPositions[q3].x, topo.logicalPositions[q3].y, topo.logicalPositions[q3].z};
        const Vec3d fn = normalize(triNormals[t0] + triNormals[t1]);
        const f64 c0 = dot(cross(p1 - p0, p2 - p1), fn);
        const f64 c1 = dot(cross(p2 - p1, p3 - p2), fn);
        const f64 c2 = dot(cross(p3 - p2, p0 - p3), fn);
        const f64 c3 = dot(cross(p0 - p3, p1 - p0), fn);
        if (!((c0 > 0 && c1 > 0 && c2 > 0 && c3 > 0) || (c0 < 0 && c1 < 0 && c2 < 0 && c3 < 0))) continue;

        // Prefer merging along the diagonal that produces the most rectangular quad
        const f64 diagLen = length(p2 - p0);
        const f64 score = dp * 10.0 + diagLen;
        std::array<u32, 4> q = (c0 > 0) ? std::array<u32, 4>{q0, q1, q2, q3}
                                        : std::array<u32, 4>{q0, q3, q2, q1};
        cands.push_back({t0, t1, score, q});
    }

    std::sort(cands.begin(), cands.end(), [](const PairCand& a, const PairCand& b) { return a.score > b.score; });

    std::vector<u8> triUsed(tc, 0);
    std::vector<std::vector<u32>> polyFaces;
    std::vector<Vec3d> polyNormals;
    polyFaces.reserve(tc);
    polyNormals.reserve(tc);

    for (const auto& c : cands) {
        if (triUsed[c.t0] || triUsed[c.t1]) continue;
        triUsed[c.t0] = 1;
        triUsed[c.t1] = 1;
        polyFaces.push_back({c.quad[0], c.quad[1], c.quad[2], c.quad[3]});
        polyNormals.push_back(normalize(triNormals[c.t0] + triNormals[c.t1]));
    }
    for (u32 t = 0; t < tc; ++t) {
        if (triUsed[t]) continue;
        polyFaces.push_back({triVerts[t][0], triVerts[t][1], triVerts[t][2]});
        polyNormals.push_back(triNormals[t]);
    }

    // 2. Emit logical vertices & unique polygon cage edges + cells
    outCage.vertices.reserve(nv);
    for (u32 v = 0; v < nv; ++v) {
        const Vec3f p = topo.logicalPositions[v];
        outCage.vertices.push_back({"v" + std::to_string(outCage.nextId++), {p.x, p.y, p.z}});
    }

    std::unordered_map<mesh_edit::EdgeKey, u32, mesh_edit::EdgeKeyHash> edgeToSeg;
    std::vector<std::vector<u32>> segIncidentFaces;

    auto getOrAddSeg = [&](u32 a, u32 b, bool& outRev) -> u32 {
        const mesh_edit::EdgeKey ek = mesh_edit::EdgeKey::make(a, b);
        auto it = edgeToSeg.find(ek);
        if (it != edgeToSeg.end()) {
            const auto& s = outCage.segments[it->second];
            outRev = (s.a != a);
            return it->second;
        }
        const u32 si = static_cast<u32>(outCage.segments.size());
        SplineSegment seg{};
        seg.id = "s" + std::to_string(outCage.nextId++);
        seg.a  = a;
        seg.b  = b;
        outCage.segments.push_back(std::move(seg));
        segIncidentFaces.emplace_back();
        edgeToSeg.emplace(ek, si);
        outRev = false;
        return si;
    };

    outCage.sourceCells.reserve(polyFaces.size());
    for (u32 fi = 0; fi < polyFaces.size(); ++fi) {
        const auto& fv = polyFaces[fi];
        if (fv.size() < 3) continue;
        SplineCell cell{};
        std::vector<SplineCellEdgeRef> loop;
        loop.reserve(fv.size());
        for (size_t k = 0; k < fv.size(); ++k) {
            bool rev = false;
            const u32 si = getOrAddSeg(fv[k], fv[(k + 1) % fv.size()], rev);
            loop.push_back({si, rev});
            segIncidentFaces[si].push_back(fi);
        }
        cell.loops.push_back(std::move(loop));
        outCage.sourceCells.push_back(std::move(cell));
    }

    // 3. Mark open boundaries & crease edges (`angle > creaseAngleDeg`) as `boundary = true`
    const f64 creaseCos = std::cos(static_cast<f64>(std::clamp(creaseAngleDeg, 0.0f, 180.0f)) * (kPiD / 180.0));
    std::vector<Vec3d> vertNormals(nv, {0.0, 0.0, 0.0});
    for (u32 fi = 0; fi < polyFaces.size(); ++fi) {
        for (u32 v : polyFaces[fi]) vertNormals[v] = vertNormals[v] + polyNormals[fi];
    }
    for (auto& vn : vertNormals) {
        const f64 l = length(vn);
        vn = l > 1e-12 ? (vn * (1.0 / l)) : Vec3d{0.0, 1.0, 0.0};
    }

    for (u32 si = 0; si < outCage.segments.size(); ++si) {
        const auto& inc = segIncidentFaces[si];
        const bool isOpenBoundary = (inc.size() < 2);
        bool isHard = (inc.size() != 2);
        if (inc.size() == 2) {
            if (dot(polyNormals[inc[0]], polyNormals[inc[1]]) < creaseCos) isHard = true;
        }
        // Only true open mesh boundaries (inc.size() < 2) carry `boundary = true`; closed interior creases stay `soft = false` without `boundary` (BUG-C010).
        outCage.segments[si].hasBoundary = isOpenBoundary;
        outCage.segments[si].boundary    = isOpenBoundary;
        outCage.segments[si].hasSoft     = !isHard;
        outCage.segments[si].soft        = !isHard;

        // Smooth tangent projection onto vertex tangent plane for non-crease edges!
        if (!isHard) {
            auto& seg = outCage.segments[si];
            const Vec3d pa = outCage.vertices[seg.a].pos;
            const Vec3d pb = outCage.vertices[seg.b].pos;
            const Vec3d chord = pb - pa;
            const f64 clen = length(chord);
            if (clen > 1e-9) {
                const Vec3d na = vertNormals[seg.a];
                const Vec3d nb = vertNormals[seg.b];
                Vec3d ta = chord - na * dot(chord, na);
                Vec3d tb = (-chord) - nb * dot(-chord, nb);
                if (length(ta) > 1e-9) seg.ha = normalize(ta) * (clen / 3.0);
                if (length(tb) > 1e-9) seg.hb = normalize(tb) * (clen / 3.0);
            }
        }
        SplineSequence sq{};
        sq.id       = "q" + std::to_string(si);
        sq.closed   = false;
        sq.first    = outCage.segments[si].a;
        sq.segments = {si};
        outCage.segments[si].sequence = sq.id;
        outCage.sequences.push_back(std::move(sq));
    }

    return !outCage.sourceCells.empty();
}

} // namespace frame::spline_edit
