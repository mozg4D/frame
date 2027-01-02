#include "geometry/spline_edit.hpp"
#include "core/expansion_budget.hpp"
#include "geometry/spline_authoring.hpp"
#include "geometry/spline_sampling.hpp"
#include "geometry/spline_bevel.hpp"
#include "geometry/spline_outline_cage.hpp"
#include "geometry/surface_recognition.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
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
    const f64 r = (std::isfinite(radius) && radius > 1e-9) ? radius : 1e-9;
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
    const f64 hw = (std::isfinite(width) && width * 0.5 > 1e-9) ? (width * 0.5) : 1e-9;
    const f64 hh = (std::isfinite(height) && height * 0.5 > 1e-9) ? (height * 0.5) : 1e-9;
    const f64 cr = std::isfinite(cornerRadius) ? std::clamp(cornerRadius, 0.0, std::min(hw, hh) * 0.99) : 0.0;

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
    outer.sequences.push_back(std::move(seq));
    return outer;
}

// =============================================================================
// Cubic Bezier Evaluation, Sampling & Bounds
// =============================================================================

Vec3d evalCubic(Vec3d p0, Vec3d h0Rel, Vec3d h1Rel, Vec3d p1, f64 t) {
    const Vec3d cp[4] = {p0, p0 + h0Rel, p1 + h1Rel, p1};
    return spline_sampling::cubicPoint(cp, t);
}

void SplineSampleCache::sync(const SplineCageData& cage, u64 currentRevision) {
    if (vertexCount != cage.vertices.size() || edgeCount != cage.segments.size()) {
        curves.clear();
        membership.clear();
        vertexCount = cage.vertices.size();
        edgeCount = cage.segments.size();
    }
    if (revision != currentRevision) {
        membership.clear();
        revision = currentRevision;
    }
}

std::span<const fast_patch::EdgeArcSample> SplineDisplay::segment(u32 edge) const {
    if (edge >= cage.segments.size()) return {};
    const auto& s = cage.segments[edge];
    if (s.a >= cage.vertices.size() || s.b >= cage.vertices.size()) return {};
    const Vec3d a = cage.vertices[s.a].pos, b = cage.vertices[s.b].pos;
    const auto& [refined, organic] = plan;
    const u32 n = plan.resolve(edge < refined.size() ? refined[edge] : 0u, organic).count;
    if (n <= 1 && (n == 1 || spline_sampling::isStraightCubic(a, b, s.ha, s.hb))) {
        if (!cache.curves.empty()) cache.curves.erase(edge);
        cache.line = {{{0., 0., a}, {1., 1., b}}};
        return cache.line;
    }
    const f64 angle = organic ? 0. : spline_sampling::segmentAngle(cage, s);
    auto& row = cache.curves[edge];
    auto& pts = row.points;
    // A drag can change controls before the next scene revision.
    if (!pts.empty() && row.a == s.a && row.b == s.b &&
        SplineDisplayControls{{a, b, s.ha, s.hb}, angle, f64(n)} ==
        SplineDisplayControls{{pts.front().position, pts.back().position, row.ha, row.hb}, row.angle, f64(row.count)})
        return pts;
    if (n && u64(n) + 1 > pts.capacity()) {
        if (n == UINT32_MAX) return {};
        if (!allocation) allocation.emplace();
        if (!allocation->reserve(pts, u64(n) + 1)) return {};
    }
    if (organic) fast_patch::organicEdgeSamples(a, b, s.ha, s.hb, n, pts);
    else fast_patch::cadEdgeSamples(a, b, s.ha, s.hb, angle, n, pts);
    row.a = s.a;
    row.b = s.b;
    row.ha = s.ha;
    row.hb = s.hb;
    row.count = n;
    row.angle = angle;
    return pts;
}

// Exact Float32 GPU coordinates, unsigned endpoint order, both signs of
// zero canonicalized. The same hash is consumed by the WGSL highlight pass.
void SplineWireProbe::start(u32 mask, const Mat4d* transform) {
    if (transform) for (size_t i = 0; i < 6; i += 3) {
        const auto p = transform->transformPoint({std::bit_cast<f32>(words[i]),
                                                  std::bit_cast<f32>(words[i + 1]),
                                                  std::bit_cast<f32>(words[i + 2])});
        words[i] = std::bit_cast<u32>(f32(p.x));
        words[i + 1] = std::bit_cast<u32>(f32(p.y));
        words[i + 2] = std::bit_cast<u32>(f32(p.z));
    }
    for (u32& x : words) if (x == 0x80000000u) x = 0;
    if (words[3] < words[0] || (words[3] == words[0] &&
        (words[4] < words[1] || (words[4] == words[1] && words[5] < words[2]))))
        for (size_t i = 0; i < 3; ++i) std::swap(words[i], words[i + 3]);
    u32 hash = 2166136261u;
    for (u32 x : words) hash = (hash ^ x) * 16777619u;
    slot = hash & mask;
    first = slot + 1;
}

bool SplineWireProbe::visit(std::span<u32, 8> row, u32 mask, bool insert) {
    if (!row[3]) {
        if (insert) {
            std::copy_n(words.data(), 3, row.data());
            std::copy_n(words.data() + 3, 3, row.data() + 4);
            row[3] = 1;
        } else slot = UINT32_MAX;
    } else if (!std::equal(words.begin(), words.begin() + 3, row.begin()) ||
               !std::equal(words.begin() + 3, words.end(), row.begin() + 4)) {
        slot = (slot + 1) & mask;
        return slot + 1 != first;
    }
    first = 0;
    return true;
}

// Fast Patch supplies (cage edge, span) pairs in the draw stream's exact
// order. Coarser or finer tiers borrow the last available span at the rim.
bool SplineWireProbe::linkPatch(std::span<u32> out, std::span<const u32> refs,
                                std::span<const u32> ranges, std::span<const u32> slots, u32 mask) {
    if (refs.size() % 2 || ranges.size() % 2 || out.size() != refs.size()/2 + 1) return false;
    for (size_t i = 0; i < ranges.size(); i += 2)
        if (ranges[i] > slots.size() || ranges[i+1] > slots.size()-ranges[i]) return false;
    for (size_t i = 0; i < refs.size(); i += 2)
        if (refs[i] >= ranges.size()/2) return false;
    for (u32 slot : slots) if (slot > mask) return false;
    for (size_t i = 0; i < refs.size(); i += 2) {
        const size_t j = size_t(refs[i])*2;
        const u32 first = ranges[j], count = ranges[j+1];
        const u32 slot = count ? slots[first + std::min(refs[i+1],count-1)] : 0;
        out[i/2] = slot + 1;
    }
    out.back() = mask;
    return true;
}

std::span<const u8> SplineDisplay::cellEdges() const {
    if (cache.membership.size() == cage.segments.size()) return cache.membership;
    cache.membership.assign(cage.segments.size(), 0u);
    const auto mark = [&](const auto& cells) {
        for (const auto& cell : cells) for (const auto& ring : cell.loops)
            for (const auto& ref : ring) if (ref.edge < cache.membership.size()) cache.membership[ref.edge] = 1;
    };
    if (cage.sourceCells.empty()) mark(resolveSplineCells(cage));
    else mark(cage.sourceCells);
    return cache.membership;
}

Aabb3f computeCageAabb(const SplineCageData& cage) {
    const auto box = cage.controlBounds();
    return box.valid() ? Aabb3f{box.min.toFloat(), box.max.toFloat()} : Aabb3f{{}, {}};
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

SplinePickHit pickSplineControl(const SplineDisplay& display,
                                const SplineSelection& currentSel,
                                const Mat4d& ownerWorld,
                                const ProjectWorldFn& projectWorld,
                                f32 mouseX,
                                f32 mouseY,
                                f32 hitRadiusPx,
                                u8 pickMask) {
    const auto& cage = display.cage;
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

    // Coarse display chords nominate a span. The same projected-cubic
    // refinement used by the web viewport handles the final measurement.
    if ((pickMask & 4u) != 0u) {
        const Vec2d cursor{mouseX, mouseY};
        f64 bestSegD2 = maxD2;
        f64 lo = 0., hi = 1.;
        for (u32 si = 0; si < cage.segments.size(); ++si) {
            const auto pts = display.segment(si);
            if (pts.size() < 2) continue;
            const size_t spans = pts.size() - 1;
            Vec2f a{}, b{};
            bool visible = projectWorld(ownerWorld.transformPoint(pts.front().position), a);
            for (size_t k = 0; k < spans; ++k) {
                const bool next = projectWorld(ownerWorld.transformPoint(pts[k + 1].position), b);
                if (visible && next) {
                    const f64 d2 = spline_sampling::chordDistanceSquared(cursor, {a.x, a.y}, {b.x, b.y});
                    if (d2 < bestSegD2) {
                        bestSegD2 = d2;
                        best.index = si;
                        lo = k ? pts[k - 1].bezierT : 0.;
                        hi = pts[std::min(spans, k + 2)].bezierT;
                    }
                }
                a = b;
                visible = next;
            }
        }
        if (best.index != kInvalidU32) {
            const auto& s = cage.segments[best.index];
            const Vec3d pa = cage.vertices[s.a].pos, pb = cage.vertices[s.b].pos;
            const Vec3d cp[4] = {pa, pa + s.ha, pb + s.hb, pb};
            const auto hit = spline_sampling::refineCubic(cp, cursor, lo, hi, [&](Vec3d p) {
                Vec2f screen{};
                const bool visible = projectWorld(ownerWorld.transformPoint(p), screen);
                return Vec3d{screen.x, screen.y, visible ? 1. : 0.};
            });
            if (hit.distance > hitRadiusPx) return {};
            best.kind = SplinePickKind::Segment;
            best.segmentT = hit.t;
            best.distPx = static_cast<f32>(hit.distance);
            best.localPos = hit.point;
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

bool ControlDrag::bind(const SplineCageData& cage, const SplineSelection& sel) {
    vertices.clear();
    positions.clear();
    ends.clear();
    free.clear();
    handle = sel.activeHandle;
    if (handle.isValid()) {
        if (handle.segIdx >= cage.segments.size()) return false;
        const auto& e = cage.segments[handle.segIdx];
        vertices.push_back(handle.isStart ? e.a : e.b);
    } else {
        vertices = sel.affectedVertices(cage);
    }
    if (vertices.empty()) return false;
    for (const u32 v : vertices) {
        if (v >= cage.vertices.size()) return false;
        positions.push_back(cage.vertices[v].pos);
    }
    const auto selected = [&](u32 v) { return std::binary_search(vertices.begin(), vertices.end(), v); };
    for (size_t k = 0; k < cage.freeHandles.size(); ++k)
        if (selected(cage.freeHandles[k].vertex)) free.emplace_back(k, cage.freeHandles[k]);
    for (u32 i = 0; i < cage.segments.size(); ++i) {
        const auto& e = cage.segments[i];
        if (selected(e.a)) ends.push_back({i, e.a, true, e.ha});
        if (selected(e.b)) ends.push_back({i, e.b, false, e.hb});
    }
    if (handle.isValid()) {
        auto active = std::find_if(ends.begin(), ends.end(), [&](const End& e) {
            return e.edge == handle.segIdx && e.start == handle.isStart;
        });
        if (active == ends.end()) return false;
        std::iter_swap(active, ends.begin());
    }
    return true;
}

bool ControlDrag::valid(const SplineCageData& cage) const {
    if (vertices.empty() || positions.size() != vertices.size() || (handle.isValid() && ends.empty())) return false;
    for (const u32 v : vertices) if (v >= cage.vertices.size()) return false;
    for (const auto& e : ends) {
        if (e.edge >= cage.segments.size()) return false;
        const auto& seg = cage.segments[e.edge];
        if ((e.start ? seg.a : seg.b) != e.anchor) return false;
    }
    for (const auto& [k, f] : free)
        if (k >= cage.freeHandles.size() || cage.freeHandles[k].vertex != f.vertex) return false;
    return true;
}

bool ControlDrag::relatch(const SplineCageData& cage) {
    if (!handle.isValid() || !valid(cage)) return false;
    for (auto& e : ends) e.value = e.start ? cage.segments[e.edge].ha : cage.segments[e.edge].hb;
    for (auto& [k, f] : free) f = cage.freeHandles[k];
    return true;
}

bool ControlDrag::setHandle(SplineCageData& cage, Vec3d value, bool breakHandle) const {
    if (!handle.isValid() || !valid(cage)) return false;
    auto& seg = cage.segments[handle.segIdx];
    (handle.isStart ? seg.ha : seg.hb) = value;
    if (!breakHandle) {
        const spline_authoring::TangentCarry carry(ends.front().value, value, 0.001);
        for (const auto& e : ends) {
            if (e.edge == handle.segIdx) continue;
            auto& sibling = cage.segments[e.edge];
            (e.start ? sibling.ha : sibling.hb) = carry.apply(e.value);
        }
        for (const auto& [k, f] : free) {
            cage.freeHandles[k].in = carry.apply(f.in);
            cage.freeHandles[k].out = carry.apply(f.out);
        }
    }
    return true;
}

bool ControlDrag::apply(SplineCageData& cage, const Mat4d& delta, bool breakHandle) const {
    const spline_authoring::ControlTransform motion{delta, 1.0};
    if (handle.isValid()) {
        if (ends.empty() || positions.empty()) return false;
        return setHandle(cage, motion.handle(positions.front(), ends.front().value), breakHandle);
    }
    if (!valid(cage)) return false;
    for (size_t i = 0; i < vertices.size(); ++i)
        cage.vertices[vertices[i]].pos = motion.point(positions[i]);
    for (const auto& e : ends) {
        auto& seg = cage.segments[e.edge];
        (e.start ? seg.ha : seg.hb) = motion.vector(e.value);
    }
    for (const auto& [k, f] : free) {
        cage.freeHandles[k].in = motion.vector(f.in);
        cage.freeHandles[k].out = motion.vector(f.out);
    }
    return true;
}

bool ControlDrag::unchanged(const SplineCageData& cage, const SplineCageData& original) const {
    if (!valid(cage) || !valid(original)) return false;
    const auto same = [](Vec3d a, Vec3d b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
    for (const u32 v : vertices)
        if (!same(cage.vertices[v].pos, original.vertices[v].pos)) return false;
    for (const auto& e : ends) {
        const auto& a = cage.segments[e.edge];
        const auto& b = original.segments[e.edge];
        if (!same(e.start ? a.ha : a.hb, e.start ? b.ha : b.hb) ||
            a.hasSoft != b.hasSoft || a.soft != b.soft) return false;
    }
    for (const auto& [k, f] : free) {
        const auto& a = cage.freeHandles[k];
        const auto& b = original.freeHandles[k];
        if (!same(a.in, b.in) || !same(a.out, b.out)) return false;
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

u32 subdivideSegmentAt(SplineCageData& cage, u32 segIdx, f64 t, u32 connect) {
    const u32 oldNext = cage.nextId;
    cage.nextId = syncSplineNextId(cage);
    const u32 vertex = spline_authoring::splitSegment(cage, segIdx, t, 0.001, false, connect);
    if (vertex == kInvalidU32) cage.nextId = oldNext;
    return vertex;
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

    ensureCanonicalCageIds(cage);
    const std::string targetId = cage.vertices[target].id;
    const std::string sourceId = cage.vertices[movedVert].id;
    spline_authoring::weldSplineVertices(cage, targetId, sourceId, false, 0.001);
    for (u32 i = 0; i < cage.vertices.size(); ++i) {
        if (cage.vertices[i].id == targetId) return i;
    }
    return kInvalidU32;
}

u32 duplicateSplineSelection(SplineCageData& cage, SplineSelection& sel) {
    spline_authoring::SplineCopyExtrudeArgs args{};
    const bool byEdge = !sel.segments.empty();
    args.extrude = false;
    args.vertexMode = !byEdge;
    if (byEdge) args.selSegs = sel.segments;
    else        args.selVerts = sel.vertices;
    spline_authoring::SplineExtrudeResult res{};
    if (spline_authoring::applySplineCopyOrExtrude(cage, args, res) != 0u || !res.changed) return 0u;
    sel.clear();
    if (byEdge) sel.segments = std::move(res.copiedSegmentIndices);
    else        sel.vertices = std::move(res.copiedVertexIndices);
    return res.copiedEdgeCount;
}

std::vector<u32> extrudeSplineSegments(SplineCageData& cage,
                                       std::span<const u32> segIndices,
                                       Vec3d offsetLocal) {
    spline_authoring::SplineCopyExtrudeArgs args{};
    args.extrude = true;
    args.hasShift = true;
    args.appendLegacyWallCells = true;
    args.shiftLocal = offsetLocal;
    args.selSegs = segIndices;
    spline_authoring::SplineExtrudeResult res{};
    if (spline_authoring::applySplineCopyOrExtrude(cage, args, res) != 0u || !res.changed) return {};
    return std::move(res.copiedSegmentIndices);
}

u32 extrudeSplinePatchCells(SplineCageData& cage,
                            std::span<const u32> cellIndices,
                            Vec3d offsetLocal,
                            std::vector<u32>& outNewCells) {
    outNewCells.clear();
    if (cellIndices.empty()) return 0u;
    const std::vector<SplineCell> resolved = cage.sourceCells.empty() ? resolveSplineCells(cage) : cage.sourceCells;
    if (resolved.empty()) return 0u;
    std::vector<u32> validCells;
    std::unordered_set<u32> seen;
    for (u32 ci : cellIndices) {
        if (ci < resolved.size() && seen.insert(ci).second) validCells.push_back(ci);
    }
    if (validCells.empty()) return 0u;

    ensureCanonicalCageIds(cage);
    spline_authoring::SplineCopyExtrudeArgs args{};
    args.extrude = true;
    args.hasShift = true;
    args.appendLegacyWallCells = false;
    args.shiftLocal = offsetLocal;
    args.selCells = validCells;
    spline_authoring::SplineExtrudeResult res{};
    if (spline_authoring::applySplineCopyOrExtrude(cage, args, res) != 0u || !res.changed) return 0u;
    std::unordered_set<u32> capSegSet(res.copiedSegmentIndices.begin(), res.copiedSegmentIndices.end());
    const std::vector<SplineCell> afterCells = resolveSplineCells(cage);
    for (u32 ci = 0; ci < afterCells.size(); ++ci) {
        bool allCap = !afterCells[ci].loops.empty();
        for (const auto& lp : afterCells[ci].loops) {
            for (const auto& er : lp) {
                if (!capSegSet.contains(er.edge)) { allCap = false; break; }
            }
            if (!allCap) break;
        }
        if (allCap) outNewCells.push_back(ci);
    }
    return res.railCount;
}

u32 deleteSplineSelection(SplineCageData& cage, SplineSelection& sel, bool dissolveDegree2) {
    if (sel.empty()) return 0;

    const bool onlyHandle = sel.vertices.empty() && sel.segments.empty();
    if (onlyHandle && sel.activeHandle.segIdx >= cage.segments.size()) return 0;
    if (!onlyHandle) ensureCanonicalCageIds(cage);
    const spline_authoring::HandleTarget handle{
        sel.activeHandle.segIdx, static_cast<u8>(sel.activeHandle.isStart ? 0 : 1)};
    const auto res = spline_authoring::deleteSplineElements(cage,
        {sel.vertices, sel.segments, dissolveDegree2, {&handle, onlyHandle ? 1u : 0u}});
    sel.clear();
    return static_cast<u32>(res.vertices.size() + res.segments.size() + res.zeroed);
}

// =============================================================================
// Advanced Frame Core Spline Tools (Outline, Bevel, Line Cut, Toggle Border, Handle Equal/Hard)
// =============================================================================

void ensureCanonicalCageIds(SplineCageData& cage) {
    u32 maxNum = std::max(cage.nextId, static_cast<u32>(cage.vertices.size() + cage.segments.size() + cage.sequences.size() + 1u));
    std::unordered_set<std::string> seenV, seenS, seenQ;
    for (u32 i = 0; i < cage.vertices.size(); ++i) {
        if (cage.vertices[i].id.empty() || !seenV.insert(cage.vertices[i].id).second) {
            std::string nid = spline_authoring::nextBase36Id(maxNum, 'v');
            while (!seenV.insert(nid).second) nid = spline_authoring::nextBase36Id(maxNum, 'v');
            cage.vertices[i].id = std::move(nid);
        }
    }
    for (u32 i = 0; i < cage.segments.size(); ++i) {
        if (cage.segments[i].id.empty() || !seenS.insert(cage.segments[i].id).second) {
            std::string nid = spline_authoring::nextBase36Id(maxNum, 's');
            while (!seenS.insert(nid).second) nid = spline_authoring::nextBase36Id(maxNum, 's');
            cage.segments[i].id = std::move(nid);
        }
    }
    for (auto& q : cage.sequences) {
        if (q.id.empty() || !seenQ.insert(q.id).second) {
            std::string nid = spline_authoring::nextBase36Id(maxNum, 'q');
            while (!seenQ.insert(nid).second) nid = spline_authoring::nextBase36Id(maxNum, 'q');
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
            q.id = spline_authoring::nextBase36Id(maxNum, 'q');
            while (!seenQ.insert(q.id).second) q.id = spline_authoring::nextBase36Id(maxNum, 'q');
            q.closed = false;
            q.first = cage.segments[i].a;
            q.segments = {i};
            cage.segments[i].sequence = q.id;
            cage.sequences.push_back(std::move(q));
        }
    }
    cage.nextId = std::max(cage.nextId, maxNum);
}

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

    frame::spline_outline_cage::OutlineOptions opts{};
    opts.inner = connectRings;
    frame::spline_outline_cage::PreparedSplineOutline prepared{};
    frame::spline_outline_cage::OutlineApplyResult res{};
    std::string err;
    if (!frame::spline_outline_cage::prepareSplineOutline(work, segIds, opts, prepared, &err) ||
        !frame::spline_outline_cage::applySplineOutline(work, segIds, offsetDist, opts.inner, prepared, res, &err)) {
        return newSegs;
    }

    SplineCageData out = std::move(res.data);
    std::unordered_map<std::string, u32> segById;
    segById.reserve(out.segments.size() * 2u + 1u);
    for (u32 i = 0; i < out.segments.size(); ++i) segById.emplace(out.segments[i].id, i);

    for (const auto& sid : res.generated.segments) {
        auto it = segById.find(sid);
        if (it != segById.end()) newSegs.push_back(it->second);
    }

    cage = std::move(out);
    return newSegs;
}

u32 bevelSplineVertices(SplineCageData& cage,
                        std::span<const u32> vertIndices,
                        f64 radius,
                        bool round) {
    if (vertIndices.empty() || !std::isfinite(radius) || radius <= 1e-9) return 0;
    SplineCageData work = cage;
    ensureCanonicalCageIds(work);

    frame::spline_bevel::BevelArgs args{};
    args.curve = true;
    args.size = radius;
    args.round = round;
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

bool setVertexHandles(SplineCageData& cage, std::span<const u32> vertices, TangentMode mode) {
    if (vertices.empty()) return false;
    if (mode == TangentMode::Soft) ensureCanonicalCageIds(cage);
    return spline_authoring::editTangents(cage, vertices, mode, 0.001);
}

bool convertMeshToSplinePatch(const CanonicalMesh& mesh, MeshToPatchPlan& out) {
    namespace sr = surface_recognition;
    out = {};
    if (mesh.indices.empty() || mesh.indices.size() % 3 || mesh.indices.size() > UINT32_MAX ||
        mesh.positions.empty() || mesh.positions.size() > UINT32_MAX ||
        std::ranges::any_of(mesh.indices, [&](u32 v) { return v >= mesh.positions.size(); })) return false;
    const u32 nv = static_cast<u32>(mesh.positions.size());
    const u32 nc = static_cast<u32>(mesh.indices.size());
    sr::RecognitionResult rec;
    {
        std::vector<f64> mm;
        if (!ExpansionBudget{ExpansionBudget::remainingBytes()}.reserve(mm, u64(nv) * 3)) return false;
        for (const auto& p : mesh.positions) {
            mm.push_back(p.x * 1000.);
            mm.push_back(p.y * 1000.);
            mm.push_back(p.z * 1000.);
        }
        if (!sr::recognizeMesh(nullptr, mm.data(), nv, mesh.indices.data(), nc, rec)) return false;
    }
    out.batches = std::move(rec.batches);
    for (auto& batch : out.batches) for (auto& cage : batch) {
        rescaleSplineCage(cage, 0.001);
        if (mesh.hasLocalOrigin()) for (auto& v : cage.vertices) v.pos = v.pos + mesh.localOrigin;
    }
    if (rec.accepted.empty()) return true;
    const auto& accepted = rec.accepted;

    // Compact the original logical rows, not UV and normal aliases. Rebuild
    // shading rows from the exact authored UV of each surviving corner.
    sr::MeshRemainder rest;
    std::span<const u32> indices = mesh.indices;
    std::vector<u32> logical;
    if (!mesh.sourceRows.extra.empty() && mesh.hasSourceRows()) {
        logical.reserve(nc);
        for (u32 v : mesh.indices) logical.push_back(mesh.sourceRows.source(v));
        indices = logical;
    }
    if (!sr::buildRemainder(nv, indices, accepted, rest)) return false;
    auto& cm = out.remainder;
    cm.name = "Unrecognized";
    cm.localOrigin = mesh.localOrigin;
    cm.creaseAngleDeg = mesh.creaseAngleDeg;
    cm.hasCustomUvProjection = mesh.hasCustomUvProjection;
    cm.uvProjectionMatrix = mesh.uvProjectionMatrix;
    cm.hasAuthoredUv = mesh.hasAuthoredUv;
    cm.indices = std::move(rest.indices);
    cm.positions.reserve(rest.sourceVertices.size());
    for (u32 v : rest.sourceVertices) cm.positions.push_back(mesh.positions[v]);
    std::vector<f32> uv;
    if (cm.hasAuthoredUv) {
        if (mesh.uvs.size() != nv) return false;
        uv.reserve(cm.indices.size() * 2);
        for (u32 f : rest.faces) for (size_t k = 0; k < 3; ++k) {
            const auto& pair = mesh.uvs[mesh.indices[size_t(f) * 3 + k]];
            uv.push_back(pair.x);
            uv.push_back(pair.y);
        }
    }
    const auto remap = [&](const auto& original, auto& compact) {
        if (original.size() != accepted.size()) return;
        compact.reserve(rest.faces.size());
        for (u32 f : rest.faces) compact.push_back(original[f]);
    };
    remap(mesh.triEdgeFlags, cm.triEdgeFlags);
    remap(mesh.triCellIds, cm.triCellIds);
    remap(mesh.triMaterialIds, cm.triMaterialIds);
    cm.materialPalette = mesh.materialPalette;
    cm.captureSourceRows();
    cm.computeCreaseNormalsPreservingRows(uv);
    cm.recomputeBounds();
    out.sourceFaces.assign(rest.faces.begin(), rest.faces.end());
    return true;
}

} // namespace frame::spline_edit
