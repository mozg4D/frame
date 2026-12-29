#include "geometry/spline_patch.hpp"
#include "geometry/cage_resolver.hpp"
#include "geometry/fast_patch_topology.hpp"
#include "geometry/rmf_ribbon_plan.hpp"
#include "geometry/spline_sampling.hpp"
#include "geometry/surface_builder.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace frame {

namespace {

constexpr const char* kShapeNames[static_cast<size_t>(SplineShapeType::Count)] = {
    "spline", "square", "circle", "polyhedron", "text", "helix", "gear", "pulley",
    "spline_patch", "extrude", "sweep", "lathe", "boolean",
    "cube", "cylinder", "tube", "sphere", "capsule", "nut", "washer", "bolt",
    "render", "instance", "cloner", "symmetry", "target", "unite"
};

struct ByteReader {
    const u8* data = nullptr;
    size_t    size = 0;
    size_t    at   = 0;

    bool need(size_t n) const { return n <= size - at; }
    bool readU8(u8& v) {
        if (!need(1)) return false;
        v = data[at++];
        return true;
    }
    bool readU16(u16& v) {
        if (!need(2)) return false;
        std::memcpy(&v, data + at, 2);
        at += 2;
        return true;
    }
    bool readU32(u32& v) {
        if (!need(4)) return false;
        std::memcpy(&v, data + at, 4);
        at += 4;
        return true;
    }
    bool readF64(f64& v) {
        if (!need(8)) return false;
        std::memcpy(&v, data + at, 8);
        at += 8;
        return std::isfinite(v);
    }
    bool readCount(u32& count, size_t stride) {
        return readU32(count) && count <= (size - at) / stride;
    }
    bool readBool(bool& v) {
        u8 b = 0;
        if (!readU8(b) || b > 1) return false;
        v = b != 0;
        return true;
    }
    bool readString(std::string& s) {
        u16 len = 0;
        if (!readU16(len) || !need(len)) return false;
        s.assign(reinterpret_cast<const char*>(data + at), len);
        at += len;
        return true;
    }
    bool readVec3d(Vec3d& p) {
        return readF64(p.x) && readF64(p.y) && readF64(p.z);
    }
};

struct ByteWriter {
    std::vector<u8>& out;

    void writeU8(u8 v) { out.push_back(v); }
    void writeU16(u16 v) {
        const size_t pos = out.size();
        out.resize(pos + 2);
        std::memcpy(out.data() + pos, &v, 2);
    }
    void writeU32(u32 v) {
        const size_t pos = out.size();
        out.resize(pos + 4);
        std::memcpy(out.data() + pos, &v, 4);
    }
    void writeF64(f64 v) {
        const size_t pos = out.size();
        out.resize(pos + 8);
        std::memcpy(out.data() + pos, &v, 8);
    }
    bool writeString(std::string_view s) {
        if (s.size() > 65535u) return false;
        writeU16(static_cast<u16>(s.size()));
        out.insert(out.end(), reinterpret_cast<const u8*>(s.data()),
                   reinterpret_cast<const u8*>(s.data()) + s.size());
        return true;
    }
    void writeHeader(SplineShapeType type, u16 fields) {
        writeU32(kSplineBlobMagic);
        writeU8(static_cast<u8>(type));
        writeU16(fields);
    }
    bool writeStringValue(std::string_view value) {
        writeU8(1);
        return writeString(value);
    }
    bool writeVec3d(Vec3d p) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
        writeF64(p.x);
        writeF64(p.y);
        writeF64(p.z);
        return true;
    }
};

// Cubic helpers for the Organic evaluator.
inline Vec3f safeUnit(Vec3f v) {
    const f32 l2 = dot(v, v);
    return l2 > 1e-24f ? (v * (1.0f / std::sqrt(l2))) : Vec3f{0.0f, 0.0f, 0.0f};
}

inline Vec3f safeNorm(Vec3f v) {
    const f32 l2 = dot(v, v);
    return l2 > 1e-24f ? (v * (1.0f / std::sqrt(l2))) : Vec3f{0.0f, 1.0f, 0.0f};
}

inline Vec3f mix3(Vec3f a, Vec3f b, f32 t) {
    return a * (1.0f - t) + b * t;
}

inline Vec3f bezEval(Vec3f p0, Vec3f p1, Vec3f p2, Vec3f p3, f32 t) {
    const f32 s = 1.0f - t;
    return p0 * (s * s * s) + p1 * (3.0f * s * s * t) + p2 * (3.0f * s * t * t) + p3 * (t * t * t);
}

inline Vec3f bezDeriv(Vec3f p0, Vec3f p1, Vec3f p2, Vec3f p3, f32 t) {
    const f32 s = 1.0f - t;
    return (p1 - p0) * (3.0f * s * s) + (p2 - p1) * (6.0f * s * t) + (p3 - p2) * (3.0f * t * t);
}

inline Vec3f hermiteEval(Vec3f A, Vec3f B, Vec3f dA, Vec3f dB, f32 s) {
    const f32 s2 = s * s;
    const f32 s3 = s2 * s;
    return A * (2.0f * s3 - 3.0f * s2 + 1.0f) + dA * (s3 - 2.0f * s2 + s)
         + B * (-2.0f * s3 + 3.0f * s2) + dB * (s3 - s2);
}

inline f32 idealSpeed(Vec3f chord, Vec3f dir) {
    const f32 L = length(chord);
    if (L < 1e-12f) return 0.0f;
    const f32 dp = std::clamp(dot(dir, chord) / L, 0.0f, 1.0f);
    return (2.0f * L) / (1.0f + dp);
}

inline Vec3f lagrange5(Vec3f P0, Vec3f P1, Vec3f P2, Vec3f P3, Vec3f P4, f32 s) {
    const f32 x  = 4.0f * s;
    const f32 w0 = (x - 1.0f) * (x - 2.0f) * (x - 3.0f) * (x - 4.0f) * (1.0f / 24.0f);
    const f32 w1 = -x * (x - 2.0f) * (x - 3.0f) * (x - 4.0f) * (1.0f / 6.0f);
    const f32 w2 = x * (x - 1.0f) * (x - 3.0f) * (x - 4.0f) * 0.25f;
    const f32 w3 = -x * (x - 1.0f) * (x - 2.0f) * (x - 4.0f) * (1.0f / 6.0f);
    const f32 w4 = x * (x - 1.0f) * (x - 2.0f) * (x - 3.0f) * (1.0f / 24.0f);
    return P0 * w0 + P1 * w1 + P2 * w2 + P3 * w3 + P4 * w4;
}

constexpr f32 kPentVX[5] = {0.0f, 0.951056516f, 0.587785252f, -0.587785252f, -0.951056516f};
constexpr f32 kPentVY[5] = {-1.0f, -0.309016994f, 0.809016994f, 0.809016994f, -0.309016994f};

struct SurfSample {
    Vec3f pos{};
    Vec3f norm{0.0f, 1.0f, 0.0f};
};

using CellLoop = std::vector<SplineCellEdgeRef>;

u32 cellEdgeStart(const SplineCageData& cage, SplineCellEdgeRef ref) {
    const auto& edge = cage.segments[ref.edge];
    return ref.reversed ? edge.b : edge.a;
}

Vec3d cellCurvePoint(const SplineCageData& cage, SplineCellEdgeRef ref, f64 t) {
    const auto& edge = cage.segments[ref.edge];
    if (ref.reversed) t = 1.0 - t;
    const Vec3d a = cage.vertices[edge.a].pos, b = cage.vertices[edge.b].pos;
    const f64 u = 1.0 - t;
    return a * (u*u*u) + (a + edge.ha) * (3*u*u*t)
         + (b + edge.hb) * (3*u*t*t) + b * (t*t*t);
}

int cellProjectionAxis(const SplineCageData& cage, const CellLoop& loop) {
    const Vec3d origin = cage.vertices[cellEdgeStart(cage, loop.front())].pos;
    Vec3d normal{};
    Vec3d prev = cellCurvePoint(cage, loop.back(), 0.875) - origin;
    for (auto ref : loop) for (u32 k = 0; k < 8; ++k) {
        const Vec3d p = cellCurvePoint(cage, ref, f64(k) / 8.0) - origin;
        normal = normal + cross(prev, p);
        prev = p;
    }
    if (std::abs(normal.x) >= std::abs(normal.y) && std::abs(normal.x) >= std::abs(normal.z)) return 0;
    return std::abs(normal.y) >= std::abs(normal.z) ? 1 : 2;
}

std::array<f64, 2> cellProject(Vec3d p, int axis) {
    if (axis == 0) return {p.y, p.z};
    if (axis == 1) return {p.z, p.x};
    return {p.x, p.y};
}

f64 scalarCubic(const std::array<f64, 4>& c, f64 t) {
    const f64 u = 1.0 - t;
    return u*u*u*c[0] + 3*u*u*t*c[1] + 3*u*t*t*c[2] + t*t*t*c[3];
}

// Split the cubic at its Y extrema. Each resulting interval has at most one
// ray crossing, including arbitrarily small holes; no sampled-polyline fill
// approximation can accidentally classify a chord through a hole as material.
bool cellLoopContains(const SplineCageData& cage, const CellLoop& loop, Vec3d point, int axis) {
    bool inside = false;
    for (auto ref : loop) {
        const auto& edge = cage.segments[ref.edge];
        const Vec3d a = cage.vertices[edge.a].pos - point;
        const Vec3d b = cage.vertices[edge.b].pos - point;
        const std::array<Vec3d, 4> cp{a, a + edge.ha, b + edge.hb, b};
        std::array<f64, 4> x{}, y{};
        for (u32 i = 0; i < 4; ++i) {
            const auto p = cellProject(cp[i], axis);
            x[i] = p[0]; y[i] = p[1];
        }
        const f64 d0 = y[1]-y[0], d1 = y[2]-y[1], d2 = y[3]-y[2];
        const f64 qa = d0 - 2*d1 + d2, qb = 2*(d1-d0), qc = d0;
        const f64 eps = 32 * std::numeric_limits<f64>::epsilon()
                      * std::max({std::abs(qa), std::abs(qb), std::abs(qc)});
        std::array<f64, 4> knots{0.0, 1.0};
        size_t knotCount = 2;
        const auto addRoot = [&](f64 t) { if (t > 0.0 && t < 1.0) knots[knotCount++] = t; };
        if (std::abs(qa) <= eps) {
            if (std::abs(qb) > eps) addRoot(-qc / qb);
        } else {
            const f64 disc = qb*qb - 4*qa*qc;
            if (disc >= 0.0) {
                const f64 q = -0.5 * (qb + std::copysign(std::sqrt(disc), qb));
                addRoot(q / qa);
                if (q != 0.0) addRoot(qc / q);
            }
        }
        std::sort(knots.begin(), knots.begin() + static_cast<ptrdiff_t>(knotCount));
        for (size_t i = 1; i < knotCount; ++i) {
            f64 lo = knots[i-1], hi = knots[i];
            const bool positive = scalarCubic(y, lo) > 0.0;
            if (positive == (scalarCubic(y, hi) > 0.0)) continue;
            for (u32 it = 0; it < 52; ++it) {
                const f64 mid = (lo + hi) * 0.5;
                if ((scalarCubic(y, mid) > 0.0) == positive) lo = mid;
                else hi = mid;
            }
            if (scalarCubic(x, (lo + hi) * 0.5) > 0.0) inside = !inside;
        }
    }
    return inside;
}

f64 cellLoopSignedArea(const SplineCageData& cage, const CellLoop& loop, int axis) {
    const Vec3d origin = cage.vertices[cellEdgeStart(cage, loop.front())].pos;
    // Three-point Gauss integration is exact for the degree-five cubic area
    // integrand. Translation removes cancellation for distant small cages.
    constexpr f64 nodes[]{0.112701665379258311, 0.5, 0.887298334620741689};
    constexpr f64 weights[]{5.0/18.0, 4.0/9.0, 5.0/18.0};
    f64 area = 0.0;
    for (auto ref : loop) {
        const auto& edge = cage.segments[ref.edge];
        const Vec3d a = cage.vertices[edge.a].pos - origin;
        const Vec3d b = cage.vertices[edge.b].pos - origin;
        const std::array<Vec3d, 4> cp{a, a + edge.ha, b + edge.hb, b};
        for (u32 k = 0; k < 3; ++k) {
            const f64 t = nodes[k], u = 1.0 - t;
            const auto p = cellProject(cp[0]*(u*u*u) + cp[1]*(3*u*u*t) + cp[2]*(3*u*t*t) + cp[3]*(t*t*t), axis);
            const auto d = cellProject((cp[1]-cp[0])*(3*u*u) + (cp[2]-cp[1])*(6*u*t) + (cp[3]-cp[2])*(3*t*t), axis);
            area += (ref.reversed ? -1.0 : 1.0) * weights[k] * (p[0]*d[1] - p[1]*d[0]);
        }
    }
    return area * 0.5;
}

using ProjectedCubic = std::array<Vec2d, 4>;

ProjectedCubic cellProjectedCubic(const SplineCageData& cage, u32 si, Vec3d origin, int axis) {
    const auto& edge = cage.segments[si];
    const Vec3d a = cage.vertices[edge.a].pos - origin;
    const Vec3d b = cage.vertices[edge.b].pos - origin;
    ProjectedCubic result;
    const std::array<Vec3d, 4> points{a, a + edge.ha, b + edge.hb, b};
    for (u32 k = 0; k < 4; ++k) {
        const auto p = cellProject(points[k], axis);
        result[k] = {p[0], p[1]};
    }
    return result;
}

std::pair<ProjectedCubic, ProjectedCubic> splitProjectedCubic(const ProjectedCubic& c) {
    const auto a = (c[0]+c[1])*0.5, b = (c[1]+c[2])*0.5, d = (c[2]+c[3])*0.5;
    const auto e = (a+b)*0.5, f = (b+d)*0.5, m = (e+f)*0.5;
    return {{c[0], a, e, m}, {m, f, d, c[3]}};
}

// Conservative Bezier-hull intersection certificate. Only common authored
// endpoints may touch. Unresolved contact at floating-point precision rejects
// the path; midpoint membership alone must never admit a path through a hole.
bool cellCurvesIntersect(const SplineCageData& cage, u32 pathEdge, u32 boundaryEdge, int axis) {
    const auto& a = cage.segments[pathEdge];
    const auto& b = cage.segments[boundaryEdge];
    const Vec3d origin = cage.vertices[a.a].pos;
    const auto ac = cellProjectedCubic(cage, pathEdge, origin, axis);
    const auto bc = cellProjectedCubic(cage, boundaryEdge, origin, axis);
    f64 scale = 0.0;
    for (const auto& c : {ac, bc}) for (auto p : c) scale = std::max({scale, std::abs(p.x), std::abs(p.y)});
    const f64 tolerance = 128 * std::numeric_limits<f64>::epsilon() * scale;
    std::vector<Vec2d> shared;
    if (a.a == b.a || a.a == b.b) shared.push_back(ac[0]);
    if (a.b == b.a || a.b == b.b) shared.push_back(ac[3]);
    struct Pair { ProjectedCubic a, b; u32 depth; Vec2d origin; };
    std::vector<Pair> pending{{ac, bc, 0, {}}};
    const auto bounds = [](const ProjectedCubic& c) {
        std::array<f64, 4> r{c[0].x, c[0].y, c[0].x, c[0].y};
        for (auto p : c) {
            r[0] = std::min(r[0], p.x); r[1] = std::min(r[1], p.y);
            r[2] = std::max(r[2], p.x); r[3] = std::max(r[3], p.y);
        }
        return r;
    };
    while (!pending.empty()) {
        Pair pair = pending.back();
        pending.pop_back();
        auto x = bounds(pair.a), y = bounds(pair.b);
        if (!shared.empty()) {
            // A tangent leaving a shared endpoint has a second-order distance
            // from its boundary. Subdivide relative to that endpoint so the
            // distance is not rounded away by an unrelated opposite endpoint.
            const Vec2d centre{(std::max(x[0], y[0])+std::min(x[2], y[2]))*0.5,
                               (std::max(x[1], y[1])+std::min(x[3], y[3]))*0.5};
            Vec2d nearest = shared.front();
            f64 best = std::numeric_limits<f64>::max();
            for (auto p : shared) {
                const Vec2d d = p - pair.origin - centre;
                const f64 distance = std::max(std::abs(d.x), std::abs(d.y));
                if (distance < best) { best = distance; nearest = p; }
            }
            const Vec2d delta = nearest - pair.origin;
            if (delta.x != 0.0 || delta.y != 0.0) {
                for (auto& p : pair.a) p = p - delta;
                for (auto& p : pair.b) p = p - delta;
                pair.origin = nearest;
                x = bounds(pair.a); y = bounds(pair.b);
            }
        }
        const f64 loX = std::max(x[0], y[0]);
        const f64 loY = std::max(x[1], y[1]);
        const f64 hiX = std::min(x[2], y[2]);
        const f64 hiY = std::min(x[3], y[3]);
        if (loX > hiX || loY > hiY) continue;
        bool endpointOnly = false;
        for (auto absolute : shared) {
            const Vec2d p = absolute - pair.origin;
            endpointOnly |= loX >= p.x-4*tolerance && hiX <= p.x+4*tolerance
                         && loY >= p.y-4*tolerance && hiY <= p.y+4*tolerance;
        }
        if (endpointOnly) continue;
        const f64 spanA = std::max(x[2]-x[0], x[3]-x[1]);
        const f64 spanB = std::max(y[2]-y[0], y[3]-y[1]);
        if (std::max(spanA, spanB) <= tolerance || pair.depth >= 128) return true;
        if (spanA >= spanB) {
            const auto halves = splitProjectedCubic(pair.a);
            pending.push_back({halves.second, pair.b, pair.depth+1, pair.origin});
            pending.push_back({halves.first, pair.b, pair.depth+1, pair.origin});
        } else {
            const auto halves = splitProjectedCubic(pair.b);
            pending.push_back({pair.a, halves.second, pair.depth+1, pair.origin});
            pending.push_back({pair.a, halves.first, pair.depth+1, pair.origin});
        }
    }
    return false;
}

CellLoop cellLoopPath(const CellLoop& loop, size_t from, size_t to) {
    CellLoop result;
    size_t i = from;
    do {
        result.push_back(loop[i]);
        i = (i + 1) % loop.size();
    } while (i != to);
    return result;
}

std::vector<SplineCell> resolveFallbackCells(const SplineCageData& cage) {
    return cage_resolver::resolveCageCells(cage);
}

} // namespace

const char* splineShapeTypeName(SplineShapeType type) {
    const u8 idx = static_cast<u8>(type);
    return idx < static_cast<u8>(SplineShapeType::Count) ? kShapeNames[idx] : "unknown";
}

std::optional<f64> SplineAuthoringBlob::findNumberParam(std::string_view key) const {
    for (const auto& p : params) {
        if (p.key == key && std::holds_alternative<f64>(p.value)) return std::get<f64>(p.value);
    }
    return std::nullopt;
}

std::optional<bool> SplineAuthoringBlob::findBoolParam(std::string_view key) const {
    for (const auto& p : params) {
        if (p.key == key && std::holds_alternative<bool>(p.value)) return std::get<bool>(p.value);
    }
    return std::nullopt;
}

std::optional<std::string> SplineAuthoringBlob::findStringParam(std::string_view key) const {
    for (const auto& p : params) {
        if (p.key == key && std::holds_alternative<std::string>(p.value)) return std::get<std::string>(p.value);
    }
    return std::nullopt;
}

namespace {
// A directed run must end where it started. Two different curves may form a digon.
struct BoundaryPath {
    u32 first = kInvalidU32, last = kInvalidU32;
    bool append(u32 a, u32 b, bool reversed, size_t vertexCount) {
        if (reversed) std::swap(a, b);
        if (a >= vertexCount || b >= vertexCount || a == b) return false;
        if (first == kInvalidU32) first = a;
        else if (last != a) return false;
        last = b;
        return true;
    }
    bool closed(size_t count) const { return count >= 2 && last == first; }
};

struct BoundaryEdges {
    std::span<const SplineSegment> segments;
    std::span<const u32> endpoints;
    size_t size() const { return segments.empty() ? endpoints.size() / 2 : segments.size(); }
    std::pair<u32,u32> operator[](size_t i) const {
        if (segments.empty()) return {endpoints[2*i], endpoints[2*i+1]};
        return {segments[i].a, segments[i].b};
    }
};

// One reader for persisted SPL1 cells, live authoring packets and the browser
// codec. Browser validation streams references without materializing a cage.
bool readBoundaries(ByteReader& br, u16 version, size_t vertexCount, BoundaryEdges edges,
                    std::vector<SplineCell>* cells, std::span<const u32> vertexCells = {},
                    u8* output = nullptr) {
    const bool v3 = version == 3;
    u32 cellCount = 0;
    if (!br.readCount(cellCount, v3 ? 16u : 4u)) return false;
    if (!vertexCells.empty() && (!output || v3 || vertexCells.size() > cellCount)) return false;
    if (cells) cells->resize(cellCount);
    const auto key = [](u32 a, u32 b) {
        return (static_cast<u64>(std::min(a, b)) << 32) | std::max(a, b);
    };
    std::unordered_map<u64, u32> pairs;
    if ((v3 && cellCount) || !vertexCells.empty()) {
        pairs.reserve(edges.size());
        for (u32 i = 0; i < edges.size(); ++i) {
            const auto [a,b] = edges[i];
            pairs[key(a,b)] = i; // Preserve the last parallel edge for v3.
        }
    }
    std::unordered_set<u32> seen;
    for (u32 i = 0; i < cellCount; ++i) {
        const bool project = !vertexCells.empty() && vertexCells.front() == i;
        if (project) vertexCells = vertexCells.subspan(1);
        u32 loops = 1;
        if (!v3 && !br.readCount(loops, 4u)) return false;
        if (!loops || (project && loops != 1)) return false;
        if (cells) (*cells)[i].loops.resize(loops);
        for (u32 j = 0; j < loops; ++j) {
            u32 count = 0;
            if (!br.readCount(count, v3 ? 4u : 5u)) return false;
            auto* loop = cells ? &(*cells)[i].loops[j] : nullptr;
            if (loop) loop->resize(count);
            BoundaryPath path;
            const auto accept = [&](u32 k, SplineCellEdgeRef ref) {
                if (ref.edge >= edges.size()) return false;
                const auto [a,b] = edges[ref.edge];
                if (!path.append(a,b,ref.reversed,vertexCount)) return false;
                if (loop) (*loop)[k] = ref;
                return true;
            };
            if (v3 || project) {
                const size_t start = br.at;
                const auto vertex = [&](u32& v) {
                    u8 pad = 0;
                    return br.readU32(v) && v < vertexCount && (!project || (br.readU8(pad) && !pad));
                };
                u32 first = 0;
                if (count < 3 || !vertex(first)) return false;
                u32 a = first;
                seen.clear();
                for (u32 k = 0; k < count; ++k) {
                    u32 b = first;
                    if (k+1 < count && !vertex(b)) return false;
                    if (v3 && !seen.insert(a).second) return false;
                    const auto pair = pairs.find(key(a,b));
                    if (pair == pairs.end()) return false;
                    const u32 edge = pair->second;
                    const bool reversed = edges[edge].first != a;
                    if (!accept(k, {edge, reversed})) return false;
                    if (v3 && output) {
                        // Legacy indices occupy four bytes each. A compact slot
                        // carries the resolved segment and its orientation back
                        // in the same scratch space, never in persisted SPL1.
                        const u32 packed = (edge << 1u) | static_cast<u32>(reversed);
                        std::memcpy(output + start + size_t(k) * 4, &packed, sizeof(packed));
                    } else if (project) {
                        u8* p = output + start + size_t(k) * 5;
                        std::memcpy(p, &edge, sizeof(edge));
                        p[4] = static_cast<u8>(reversed);
                    }
                    a = b;
                }
            } else {
                for (u32 k = 0; k < count; ++k) {
                    SplineCellEdgeRef ref;
                    if (!br.readU32(ref.edge) || !br.readBool(ref.reversed) || !accept(k,ref)) return false;
                }
            }
            if (!path.closed(count)) return false;
        }
    }
    return vertexCells.empty();
}
} // namespace

bool readSplineCells(std::span<const u8> bytes, SplineCageData& cage, size_t& used) {
    ByteReader br{bytes.data(),bytes.size()};
    if (!readBoundaries(br, 4u, cage.vertices.size(), {cage.segments,{}}, &cage.sourceCells))
        return false;
    used = br.at;
    return true;
}

bool resolveSplineCells(u32 vertexCount, std::span<const u32> endpoints, u16 version,
                        std::span<u8> bytes, std::span<const u32> vertexCells) {
    if ((endpoints.size() & 1u) || version < 3 ||
        (version == 3 && (!vertexCells.empty() || endpoints.size() > kInvalidU32))) return false;
    ByteReader br{bytes.data(),bytes.size()};
    return readBoundaries(br, version, vertexCount, {{},endpoints}, nullptr, vertexCells, bytes.data()) &&
           br.at == br.size;
}

bool validSplineBoundaries(const SplineCageData& cage) {
    for (const auto& cell : cage.sourceCells) {
        if (cell.loops.empty()) return false;
        for (const auto& loop : cell.loops) {
            BoundaryPath path;
            for (const auto ref : loop) {
                if (ref.edge >= cage.segments.size()) return false;
                const auto& edge = cage.segments[ref.edge];
                if (!path.append(edge.a,edge.b,ref.reversed,cage.vertices.size())) return false;
            }
            if (!path.closed(loop.size())) return false;
        }
    }
    return true;
}

bool decodeSplineBlob(std::span<const u8> bytes, SplineAuthoringBlob& out, std::string* outError) {
    out = SplineAuthoringBlob{};
    ByteReader br{bytes.data(), bytes.size(), 0};

    u32 magic = 0;
    u8 typeRaw = 0;
    u16 paramCount = 0;
    if (!br.readU32(magic) || magic != kSplineBlobMagic) {
        if (outError) *outError = "Unsupported spline blob magic (expected SPL1)";
        return false;
    }
    if (!br.readU8(typeRaw) || typeRaw >= static_cast<u8>(SplineShapeType::Count)) {
        if (outError) *outError = "Unknown spline shape type";
        return false;
    }
    out.type = static_cast<SplineShapeType>(typeRaw);

    if (!br.readU16(paramCount) || paramCount > (br.size - br.at) / 4) {
        if (outError) *outError = "Invalid spline parameter count";
        return false;
    }
    out.params.reserve(paramCount);
    std::unordered_set<std::string_view> keys;
    for (u16 i = 0; i < paramCount; ++i) {
        std::string key;
        u8 kind = 0;
        if (!br.readString(key) || !br.readU8(kind)) {
            if (outError) *outError = "Truncated spline parameter";
            return false;
        }
        SplineParamEntry entry{};
        entry.key = std::move(key);
        if (kind == 0) {
            f64 num = 0.0;
            if (!br.readF64(num) || !std::isfinite(num)) return false;
            entry.value = num;
        } else if (kind == 1) {
            std::string str;
            if (!br.readString(str)) return false;
            entry.value = std::move(str);
        } else if (kind == 2) {
            bool b = false;
            if (!br.readBool(b)) return false;
            entry.value = b;
        } else {
            if (outError) *outError = "Invalid spline parameter kind";
            return false;
        }
        out.params.push_back(std::move(entry));
        if (!keys.insert(out.params.back().key).second) {
            if (outError) *outError = "Duplicate spline parameter";
            return false;
        }
    }

    bool hasData = false;
    if (!br.readBool(hasData)) {
        if (outError) *outError = "Truncated spline data flag";
        return false;
    }
    if (!hasData) {
        if (br.at != bytes.size()) {
            if (outError) *outError = "Trailing bytes in spline blob";
            return false;
        }
        return true;
    }

    SplineCageData cage{};
    if (!br.readU16(cage.version) || !br.readU32(cage.nextId) || !br.readF64(cage.approxAngle)) {
        if (outError) *outError = "Truncated spline cage header";
        return false;
    }
    if (!std::isfinite(cage.approxAngle) || cage.approxAngle <= 0.0) {
        if (outError) *outError = "Invalid spline approxAngle";
        return false;
    }

    u32 vertCount = 0;
    if (!br.readCount(vertCount, 26u)) return false;
    cage.vertices.resize(vertCount);
    std::unordered_set<std::string> seenVertIds;
    seenVertIds.reserve(vertCount);
    for (u32 i = 0; i < vertCount; ++i) {
        if (!br.readString(cage.vertices[i].id) || !br.readVec3d(cage.vertices[i].pos)) {
            if (outError) *outError = "Truncated spline vertex";
            return false;
        }
        const auto& vp = cage.vertices[i].pos;
        if (cage.vertices[i].id.empty() || !seenVertIds.insert(cage.vertices[i].id).second ||
            !std::isfinite(vp.x) || !std::isfinite(vp.y) || !std::isfinite(vp.z)) {
            if (outError) *outError = "Invalid spline vertex";
            return false;
        }
    }

    u32 segCount = 0;
    if (!br.readCount(segCount, 61u)) return false;
    cage.segments.resize(segCount);
    std::unordered_set<std::string> seenSegIds;
    seenSegIds.reserve(segCount);
    for (u32 i = 0; i < segCount; ++i) {
        auto& s = cage.segments[i];
        u8 flags = 0;
        if (!br.readString(s.id) || !br.readU32(s.a) || !br.readU32(s.b) ||
            !br.readVec3d(s.ha) || !br.readVec3d(s.hb) || !br.readString(s.sequence) || !br.readU8(flags)) {
            if (outError) *outError = "Truncated spline segment";
            return false;
        }
        if (s.id.empty() || !seenSegIds.insert(s.id).second ||
            s.a >= vertCount || s.b >= vertCount || s.a == s.b || flags > 31u ||
            !std::isfinite(s.ha.x) || !std::isfinite(s.ha.y) || !std::isfinite(s.ha.z) ||
            !std::isfinite(s.hb.x) || !std::isfinite(s.hb.y) || !std::isfinite(s.hb.z)) {
            if (outError) *outError = "Invalid spline segment";
            return false;
        }
        s.hasSoft     = (flags & 1u) != 0;
        s.soft        = (flags & 2u) != 0;
        s.hasBoundary = (flags & 4u) != 0;
        s.boundary    = (flags & 8u) != 0;
        if (flags & 16u) {
            f64 ang = 0.0;
            if (!br.readF64(ang) || !std::isfinite(ang) || ang <= 0.0) {
                if (outError) *outError = "Invalid spline segment approxAngle";
                return false;
            }
            s.approxAngle = ang;
        }
    }

    u32 seqCount = 0;
    if (!br.readCount(seqCount, 11u)) return false;
    cage.sequences.resize(seqCount);
    std::unordered_set<std::string> seenSeqIds;
    seenSeqIds.reserve(seqCount);
    for (u32 i = 0; i < seqCount; ++i) {
        auto& q = cage.sequences[i];
        u32 refCount = 0;
        if (!br.readString(q.id) || !br.readBool(q.closed) || !br.readU32(q.first) || !br.readCount(refCount, 4u)) {
            if (outError) *outError = "Truncated spline sequence";
            return false;
        }
        if (!q.id.empty() && !seenSeqIds.insert(q.id).second) {
            if (outError) *outError = "Duplicate spline sequence ID";
            return false;
        }
        if (q.first != kInvalidU32 && q.first >= vertCount) return false;
        q.segments.resize(refCount);
        for (u32 j = 0; j < refCount; ++j) {
            if (!br.readU32(q.segments[j]) || q.segments[j] >= segCount) return false;
        }
    }

    u32 fhCount = 0;
    if (!br.readCount(fhCount, 52u)) return false;
    cage.freeHandles.resize(fhCount);
    for (u32 i = 0; i < fhCount; ++i) {
        auto& fh = cage.freeHandles[i];
        if (!br.readU32(fh.vertex) || fh.vertex >= vertCount || !br.readVec3d(fh.in) || !br.readVec3d(fh.out)) {
            if (outError) *outError = "Truncated spline free handle";
            return false;
        }
        if (!std::isfinite(fh.in.x) || !std::isfinite(fh.in.y) || !std::isfinite(fh.in.z) ||
            !std::isfinite(fh.out.x) || !std::isfinite(fh.out.y) || !std::isfinite(fh.out.z)) {
            if (outError) *outError = "Non-finite spline free handle";
            return false;
        }
    }

    if (cage.version >= 3 && !readBoundaries(br, cage.version, vertCount, {cage.segments,{}}, &cage.sourceCells)) {
        if (outError) *outError = "Invalid authored surface boundary";
        return false;
    }
    if (br.at != bytes.size()) {
        if (outError) *outError = "Trailing garbage in spline blob";
        return false;
    }
    // Vertex rims now have oriented references, including in live inspection.
    if (cage.version == 3) cage.version = 4;
    out.data = std::move(cage);
    return true;
}

bool encodeTargetBlob(Guid128 object, std::vector<u8>& outBytes) {
    outBytes.clear();
    outBytes.reserve(object.isValid() ? 51 : 8);
    ByteWriter bw{outBytes};
    bw.writeHeader(SplineShapeType::Target, object.isValid() ? 1 : 0);
    if (object.isValid() && (!bw.writeString("object") || !bw.writeStringValue(object.toHex()))) return false;
    bw.writeU8(0);
    return true;
}

bool encodeSplineBlob(SplineShapeType type, std::span<const SplineParamEntry> params,
                      const SplineCageData* cage, f64 scale, std::vector<u8>& outBytes, std::string* outError) {
    outBytes.clear();
    ByteWriter bw{outBytes};
    if (params.size() > UINT16_MAX) {
        if (outError) *outError = "Too many spline parameters";
        return false;
    }
    bw.writeHeader(type, static_cast<u16>(params.size()));
    for (const auto& p : params) {
        if (!bw.writeString(p.key)) return false;
        if (std::holds_alternative<f64>(p.value)) {
            const f64 v = std::get<f64>(p.value);
            if (!std::isfinite(v)) return false;
            bw.writeU8(0);
            bw.writeF64(v);
        } else if (std::holds_alternative<std::string>(p.value)) {
            if (!bw.writeStringValue(std::get<std::string>(p.value))) return false;
        } else {
            bw.writeU8(2);
            bw.writeU8(std::get<bool>(p.value) ? 1u : 0u);
        }
    }

    bw.writeU8(cage ? 1u : 0u);
    if (!cage) return true;
    if (!validSplineBoundaries(*cage)) {
        if (outError) *outError = "Invalid authored surface boundary";
        return false;
    }

    // Authoring normally supplies stable IDs and complete sequences. Only
    // procedural or imported cages needing repairs require writable storage.
    std::optional<SplineCageData> repaired;
    const auto writable = [&]() -> SplineCageData& {
        if (!repaired) repaired.emplace(*cage);
        return *repaired;
    };
    {
        const auto& d = *cage;
        std::unordered_set<std::string_view> ids;
        auto identify = [&](auto member, char prefix) {
            const auto& elements = d.*member;
            ids.clear();
            ids.reserve(elements.size());
            for (size_t i = 0; i < elements.size(); ++i) {
                const auto& id = elements[i].id;
                if (id.empty()) {
                    auto& name = (writable().*member)[i].id;
                    name = prefix + std::to_string(i + 1u);
                    while (ids.contains(name)) name += '_';
                    ids.insert(name);
                } else if (!ids.insert(id).second) {
                    if (outError) *outError = prefix == 'v' ? "Duplicate spline vertex ID" : "Duplicate spline segment ID";
                    return false;
                }
            }
            return true;
        };
        if (!identify(&SplineCageData::vertices, 'v') || !identify(&SplineCageData::segments, 's')) return false;

        ids.clear();
        std::vector<u8> owned(d.segments.size());
        size_t accepted = 0;
        for (size_t i = 0; i < d.sequences.size(); ++i) {
            const auto& q = d.sequences[i];
            if (q.id.empty() || ids.contains(q.id)) continue;
            if (q.first != kInvalidU32 && q.first >= d.vertices.size()) continue;
            u32 prev = q.first;
            size_t matched = 0;
            for (u32 si : q.segments) {
                if (si >= d.segments.size() || owned[si]) break;
                const auto& s = d.segments[si];
                if (s.a != prev || s.a >= d.vertices.size() || s.sequence != q.id) break;
                prev = s.b;
                owned[si] = 1;
                ++matched;
            }
            if (matched != q.segments.size() || (q.closed && prev != q.first)) {
                for (size_t k = 0; k < matched; ++k) owned[q.segments[k]] = 0;
                continue;
            }
            ids.insert(q.id);
            if (accepted != i) writable().sequences[accepted] = q;
            ++accepted;
        }
        if (accepted != d.sequences.size()) writable().sequences.resize(accepted);
        // Synthesize canonical sequences for any unowned segments (e.g. DXF/SVG/procedural cages).
        u32 nextSeqIdx = 1u;
        for (u32 i = 0; i < static_cast<u32>(d.segments.size()); ++i) {
            if (owned[i]) continue;
            std::string qid = "q" + std::to_string(nextSeqIdx++);
            while (ids.contains(qid)) qid = "q" + std::to_string(nextSeqIdx++);
            auto& fixed = writable();
            SplineSequence sq{};
            sq.id    = qid;
            sq.first = d.segments[i].a;
            u32 cur  = i;
            u32 endV = d.segments[i].b;
            for (;;) {
                owned[cur] = 1u;
                fixed.segments[cur].sequence = qid;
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
            fixed.sequences.push_back(std::move(sq));
        }
    }

    const auto& d = repaired ? *repaired : *cage;
    const auto writeVector = [&](Vec3d v) {
        return bw.writeVec3d(scale == 1000.0 ? splineMillimetres(v) : v * scale);
    };
    const u16 ver = (!d.sourceCells.empty() || d.version >= 3) ? 4u : (d.version ? d.version : 2u);
    bw.writeU16(ver);
    bw.writeU32(d.nextId ? d.nextId : static_cast<u32>(d.vertices.size() + d.segments.size() + d.sequences.size() + 1u));
    bw.writeF64(d.approxAngle);

    bw.writeU32(static_cast<u32>(d.vertices.size()));
    for (const auto& v : d.vertices) {
        if (!bw.writeString(v.id) || !writeVector(v.pos)) return false;
    }
    bw.writeU32(static_cast<u32>(d.segments.size()));
    for (const auto& s : d.segments) {
        if (s.a >= d.vertices.size() || s.b >= d.vertices.size() || s.a == s.b || !bw.writeString(s.id)) return false;
        bw.writeU32(s.a);
        bw.writeU32(s.b);
        if (!writeVector(s.ha) || !writeVector(s.hb) || !bw.writeString(s.sequence)) return false;
        u8 flags = 0;
        if (s.hasSoft)     flags |= static_cast<u8>(1u | (s.soft ? 2u : 0u));
        if (s.hasBoundary) flags |= static_cast<u8>(4u | (s.boundary ? 8u : 0u));
        if (s.approxAngle.has_value()) flags |= 16u;
        bw.writeU8(flags);
        if (s.approxAngle.has_value()) bw.writeF64(*s.approxAngle);
    }
    bw.writeU32(static_cast<u32>(d.sequences.size()));
    for (const auto& q : d.sequences) {
        if (!bw.writeString(q.id)) return false;
        bw.writeU8(q.closed ? 1u : 0u);
        bw.writeU32(q.first);
        bw.writeU32(static_cast<u32>(q.segments.size()));
        for (u32 si : q.segments) bw.writeU32(si);
    }
    bw.writeU32(static_cast<u32>(d.freeHandles.size()));
    for (const auto& fh : d.freeHandles) {
        if (fh.vertex >= d.vertices.size()) return false;
        bw.writeU32(fh.vertex);
        if (!writeVector(fh.in) || !writeVector(fh.out)) return false;
    }
    if (ver >= 4) {
        bw.writeU32(static_cast<u32>(d.sourceCells.size()));
        for (const auto& cell : d.sourceCells) {
            bw.writeU32(static_cast<u32>(cell.loops.size()));
            for (const auto& loop : cell.loops) {
                bw.writeU32(static_cast<u32>(loop.size()));
                for (const auto& ref : loop) {
                    bw.writeU32(ref.edge);
                    bw.writeU8(ref.reversed ? 1u : 0u);
                }
            }
        }
    }
    return true;
}

std::vector<SplineCell> resolveSplineCells(const SplineCageData& cage) {
    return !cage.sourceCells.empty() ? cage.sourceCells : resolveFallbackCells(cage);
}

namespace {

bool insertSplineCellPath(const SplineCageData& cage, std::vector<SplineCell>& cells,
                          std::span<const SplineCellEdgeRef> path) {
    if (path.empty()) return false;
    std::unordered_set<u32> pathEdges;
    u32 start = kInvalidU32, end = kInvalidU32;
    for (auto ref : path) {
        if (ref.edge >= cage.segments.size() || !pathEdges.insert(ref.edge).second) return false;
        const auto& edge = cage.segments[ref.edge];
        if (edge.a >= cage.vertices.size() || edge.b >= cage.vertices.size()) return false;
        const u32 a = ref.reversed ? edge.b : edge.a;
        const u32 b = ref.reversed ? edge.a : edge.b;
        if (start == kInvalidU32) start = a;
        else if (a != end) return false;
        end = b;
    }
    if (start == end) return false;
    CellLoop reversedPath;
    reversedPath.reserve(path.size());
    for (auto it = path.rbegin(); it != path.rend(); ++it) reversedPath.push_back({it->edge, !it->reversed});
    for (size_t ci = 0; ci < cells.size(); ++ci) {
        const auto& cell = cells[ci];
        if (cell.loops.empty() || cell.loops[0].empty()) continue;
        size_t la = cell.loops.size(), lb = cell.loops.size(), ia = 0, ib = 0;
        bool used = false;
        for (size_t li = 0; li < cell.loops.size(); ++li) {
            for (size_t k = 0; k < cell.loops[li].size(); ++k) {
                const auto ref = cell.loops[li][k];
                if (ref.edge >= cage.segments.size()) { used = true; break; }
                used |= pathEdges.contains(ref.edge);
                const u32 vertex = cellEdgeStart(cage, ref);
                if (vertex == start) { la = li; ia = k; }
                if (vertex == end) { lb = li; ib = k; }
            }
        }
        if (used || la == cell.loops.size() || lb == cell.loops.size()) continue;
        const int axis = cellProjectionAxis(cage, cell.loops[0]);
        bool inside = true;
        for (auto ref : path) {
            const Vec3d midpoint = cellCurvePoint(cage, ref, 0.5);
            inside &= cellLoopContains(cage, cell.loops[0], midpoint, axis);
            for (size_t li = 1; li < cell.loops.size(); ++li)
                inside &= !cellLoopContains(cage, cell.loops[li], midpoint, axis);
            if (!inside) break;
            for (const auto& loop : cell.loops) for (auto boundary : loop)
                inside &= !cellCurvesIntersect(cage, ref.edge, boundary.edge, axis);
            if (!inside) break;
        }
        if (!inside) continue;

        if (la != lb) {
            // A cut from outer boundary to a hole opens that hole into the
            // same oriented boundary. A later chord can split this weakly
            // simple loop into the two real filled regions.
            const bool reversed = la > lb;
            if (reversed) { std::swap(la, lb); std::swap(ia, ib); }
            CellLoop joined = cellLoopPath(cell.loops[la], ia, ia);
            const auto forward = reversed ? std::span<const SplineCellEdgeRef>(reversedPath) : path;
            const auto backward = reversed ? path : std::span<const SplineCellEdgeRef>(reversedPath);
            joined.insert(joined.end(), forward.begin(), forward.end());
            const auto inner = cellLoopPath(cell.loops[lb], ib, ib);
            joined.insert(joined.end(), inner.begin(), inner.end());
            joined.insert(joined.end(), backward.begin(), backward.end());
            SplineCell replacement = cell;
            replacement.loops[la] = std::move(joined);
            replacement.loops.erase(replacement.loops.begin() + static_cast<ptrdiff_t>(lb));
            cells[ci] = std::move(replacement);
            return true;
        }
        if (ia == ib) continue;
        SplineCell left, right;
        left.loops.push_back(cellLoopPath(cell.loops[la], ia, ib));
        left.loops[0].insert(left.loops[0].end(), reversedPath.begin(), reversedPath.end());
        right.loops.push_back(cellLoopPath(cell.loops[la], ib, ia));
        right.loops[0].insert(right.loops[0].end(), path.begin(), path.end());
        if (la != 0) {
            // A path across the mouth of a concave hole separates a material
            // pocket. The opposite-wound loop remains a hole of the main cell.
            const f64 outerArea = cellLoopSignedArea(cage, cell.loops[0], axis);
            const bool leftOuter = cellLoopSignedArea(cage, left.loops[0], axis) * outerArea > 0.0;
            const bool rightOuter = cellLoopSignedArea(cage, right.loops[0], axis) * outerArea > 0.0;
            if (leftOuter == rightOuter) continue;
            if (!leftOuter) std::swap(left, right);
            SplineCell main;
            main.loops.push_back(cell.loops[0]);
            for (size_t li = 1; li < cell.loops.size(); ++li) {
                if (li == la) { main.loops.push_back(std::move(right.loops[0])); continue; }
                if (cell.loops[li].empty()) continue;
                const Vec3d sample = cellCurvePoint(cage, cell.loops[li][0], 0.5);
                auto& target = cellLoopContains(cage, left.loops[0], sample, axis) ? left : main;
                target.loops.push_back(cell.loops[li]);
            }
            cells[ci] = std::move(main);
            cells.push_back(std::move(left));
            return true;
        }
        for (size_t li = 1; li < cell.loops.size(); ++li) {
            if (cell.loops[li].empty()) continue;
            const Vec3d sample = cellCurvePoint(cage, cell.loops[li][0], 0.5);
            auto& target = cellLoopContains(cage, left.loops[0], sample, axis) ? left : right;
            target.loops.push_back(cell.loops[li]);
        }
        cells[ci] = std::move(left);
        cells.push_back(std::move(right));
        return true;
    }
    return false;
}

} // namespace

void connectSplineCellPaths(SplineCageData& cage, size_t firstEdge) {
    if (cage.sourceCells.empty() || firstEdge >= cage.segments.size()) return;
    std::vector<u8> boundary(cage.vertices.size());
    for (const auto& cell : cage.sourceCells) for (const auto& loop : cell.loops) for (auto ref : loop) {
        if (ref.edge >= firstEdge) return;
        const auto& e = cage.segments[ref.edge];
        boundary[e.a] = boundary[e.b] = 1;
    }
    // The planner emits oriented spans in stroke order per cell. Split at
    // successive boundary hits. A gap or a loose end leaves an open span.
    CellLoop path;
    for (size_t i = firstEdge; i < cage.segments.size(); ++i) {
        const auto& e = cage.segments[i];
        if (!path.empty() && cage.segments[path.back().edge].b != e.a) path.clear();
        if (path.empty() && !boundary[e.a]) continue;
        path.push_back({static_cast<u32>(i), false});
        if (!boundary[e.b]) continue;
        if (insertSplineCellPath(cage, cage.sourceCells, path)) {
            for (auto ref : path) boundary[cage.segments[ref.edge].a] = 1;
        }
        path.clear();
    }
}

namespace {

struct OrgEdgeCD {
    Vec3f d0{};
    Vec3f d1{};
};

inline void orgShiftEdge(const Vec3f c[4], Vec3f refP, Vec3f outPts[4]) {
    outPts[0] = c[0] - refP;
    outPts[1] = c[1] - refP;
    outPts[2] = c[2] - refP;
    outPts[3] = c[3] - refP;
}

inline Vec3f orgLoadB0(const Vec3f cPrev[4], const Vec3f cCur[4]) {
    const Vec3f p0  = cCur[0];
    const Vec3f raw = cPrev[2] - p0;
    const Vec3f ch  = cPrev[0] - p0;
    return length(raw) > 1e-6f * std::max(1e-12f, length(ch)) ? raw : (ch * (1.0f / 3.0f));
}

inline Vec3f orgLoadB3(const Vec3f cCur[4], const Vec3f cNext[4]) {
    const Vec3f p3  = cCur[3];
    const Vec3f raw = cNext[1] - p3;
    const Vec3f ch  = cNext[3] - p3;
    return length(raw) > 1e-6f * std::max(1e-12f, length(ch)) ? raw : (ch * (1.0f / 3.0f));
}

inline OrgEdgeCD orgEdgeCD(const Vec3f cPrev[4], const Vec3f cCur[4], const Vec3f cNext[4], const Vec3f cOpp[4] = nullptr) {
    const Vec3f p0 = cCur[0], p1 = cCur[1], p2 = cCur[2], p3 = cCur[3];
    const f32 ch   = std::max(1e-12f, length(p3 - p0));
    const Vec3f a0 = p1 - p0, a1 = p2 - p1, a3 = p3 - p2;
    const Vec3f t0Fallback = length(p2 - p0) > 1e-6f * ch ? (p2 - p0) : (p3 - p0);
    const Vec3f t3Fallback = length(p3 - p1) > 1e-6f * ch ? (p3 - p1) : (p3 - p0);
    const Vec3f T0 = safeUnit(length(a0) > 1e-6f * ch ? a0 : t0Fallback);
    const Vec3f T3 = safeUnit(length(a3) > 1e-6f * ch ? a3 : t3Fallback);

    const Vec3f b0 = orgLoadB0(cPrev, cCur);
    const Vec3f b3 = orgLoadB3(cCur, cNext);

    const Vec3f g0Raw = b0 - T0 * dot(b0, T0);
    const f32   h0    = length(g0Raw);
    const Vec3f g0    = h0 > 1e-7f * std::max(1.0f, ch) ? (g0Raw * (1.0f / std::max(h0, 1e-20f))) : Vec3f{0, 0, 0};
    const Vec3f g3Raw = b3 - T3 * dot(b3, T3);
    const f32   h3    = length(g3Raw);
    const Vec3f g3    = h3 > 1e-7f * std::max(1.0f, ch) ? (g3Raw * (1.0f / std::max(h3, 1e-20f))) : Vec3f{0, 0, 0};

    const f32  a0Len = length(a0), a3Len = length(a3);
    const bool hasA0 = a0Len > 1e-6f * std::max(1.0f, ch);
    const bool hasA3 = a3Len > 1e-6f * std::max(1.0f, ch);
    const f32  k0    = hasA0 ? (dot(b0, T0) / std::max(a0Len, 1e-20f)) : 0.0f;
    const f32  k3    = hasA3 ? (dot(b3, T3) / std::max(a3Len, 1e-20f)) : 0.0f;
    const Vec3f res0 = hasA0 ? Vec3f{0, 0, 0} : (T0 * dot(b0, T0));
    const Vec3f res3 = hasA3 ? Vec3f{0, 0, 0} : (T3 * dot(b3, T3));

    if (!cOpp) {
        OrgEdgeCD cd{};
        cd.d0 = (a1 * (2.0f * k0) + a0 * k3 + g0 * h0 + g3 * h0 + g0 * h3 + res0 * 2.0f + res3) * (1.0f / 3.0f);
        cd.d1 = (a3 * k0 + a1 * (2.0f * k3) + g3 * h0 + g0 * h3 + g3 * h3 + res0 + res3 * 2.0f) * (1.0f / 3.0f);
        return cd;
    }

    const f32 hLin = 0.5f * (h0 + h3);
    f32 hm = hLin;
    if (h0 > 1e-7f * std::max(1.0f, ch) && h3 > 1e-7f * std::max(1.0f, ch)) {
        const Vec3f ch0 = cOpp[3] - p0;
        const Vec3f ch1 = cOpp[0] - p3;
        const Vec3f chM = bezEval(cOpp[0], cOpp[1], cOpp[2], cOpp[3], 0.5f) - bezEval(p0, p1, p2, p3, 0.5f);
        const Vec3f gMid = safeUnit(g0 + g3);
        if (length(gMid) > 0.5f) {
            auto idealSpd = [](Vec3f cVec, Vec3f dir) -> f32 {
                const f32 Lc = length(cVec);
                if (Lc < 1e-12f) return 0.0f;
                const f32 dp = std::clamp(dot(dir, cVec) / Lc, 0.0f, 1.0f);
                return (2.0f * Lc) / (1.0f + dp);
            };
            const f32 id0 = idealSpd(ch0, safeUnit(b0)) * (1.0f / 3.0f);
            const f32 id1 = idealSpd(ch1, safeUnit(b3)) * (1.0f / 3.0f);
            const f32 idM = idealSpd(chM, gMid) * (1.0f / 3.0f);
            const f32 tau0 = (id0 > 1e-6f) ? std::clamp(length(b0) / std::max(id0, 1e-12f), 0.1f, 2.5f) : 1.0f;
            const f32 tau1 = (id1 > 1e-6f) ? std::clamp(length(b3) / std::max(id1, 1e-12f), 0.1f, 2.5f) : 1.0f;
            const f32 hTarget = 0.5f * (tau0 + tau1) * idM;
            hm = std::clamp(2.0f * hTarget - hLin, 0.25f * hLin, 3.0f * std::max(h0, h3));
        }
    }

    OrgEdgeCD cd{};
    cd.d0 = (a1 * (2.0f * k0) + a0 * k3 + g0 * (2.0f * hm) + g3 * h0 + res0 * 2.0f + res3) * (1.0f / 3.0f);
    cd.d1 = (a3 * k0 + a1 * (2.0f * k3) + g0 * h3 + g3 * (2.0f * hm) + res0 + res3 * 2.0f) * (1.0f / 3.0f);
    return cd;
}

SurfSample evalOrgQuadCpu(const Vec3f raw0[4], const Vec3f raw1[4], const Vec3f raw2[4], const Vec3f raw3[4], f32 uIn, f32 vIn, f32 flipSign) {
    const Vec3f refP = raw0[0];
    Vec3f c0[4], c1[4], c2[4], c3[4];
    orgShiftEdge(raw0, refP, c0);
    orgShiftEdge(raw1, refP, c1);
    orgShiftEdge(raw2, refP, c2);
    orgShiftEdge(raw3, refP, c3);

    const OrgEdgeCD cd0 = orgEdgeCD(c3, c0, c1, c2);
    const OrgEdgeCD cd1 = orgEdgeCD(c0, c1, c2, c3);
    const OrgEdgeCD cd2 = orgEdgeCD(c1, c2, c3, c0);
    const OrgEdgeCD cd3 = orgEdgeCD(c2, c3, c0, c1);

    const Vec3f p00 = c0[0], p10 = c0[1], p20 = c0[2];
    const Vec3f p30 = c1[0], p31 = c1[1], p32 = c1[2];
    const Vec3f p33 = c2[0], p23 = c2[1], p13 = c2[2];
    const Vec3f p03 = c3[0], p02 = c3[1], p01 = c3[2];

    const Vec3f d10 = cd0.d0, d20 = cd0.d1;
    const Vec3f d11 = cd1.d0, d21 = cd1.d1;
    const Vec3f d12 = cd2.d0, d22 = cd2.d1;
    const Vec3f d13 = cd3.d0, d23 = cd3.d1;

    const Vec3f f11v = p10 + d10, f21v = p20 + d20;
    const Vec3f f21u = p31 + d11, f22u = p32 + d21;
    const Vec3f f22v = p23 + d12, f12v = p13 + d22;
    const Vec3f f12u = p02 + d13, f11u = p01 + d23;

    const f32 u = std::clamp(uIn, 0.0f, 1.0f);
    const f32 v = std::clamp(vIn, 0.0f, 1.0f);
    const f32 um = 1.0f - u, vm = 1.0f - v;
    const f32 bu0 = um * um * um, bu1 = 3.0f * um * um * u, bu2 = 3.0f * um * u * u, bu3 = u * u * u;
    const f32 bv0 = vm * vm * vm, bv1 = 3.0f * vm * vm * v, bv2 = 3.0f * vm * v * v, bv3 = v * v * v;
    const f32 dbu0 = -3.0f * um * um, dbu1 = 3.0f * um * (1.0f - 3.0f * u), dbu2 = 3.0f * u * (2.0f - 3.0f * u), dbu3 = 3.0f * u * u;
    const f32 dbv0 = -3.0f * vm * vm, dbv1 = 3.0f * vm * (1.0f - 3.0f * v), dbv2 = 3.0f * v * (2.0f - 3.0f * v), dbv3 = 3.0f * v * v;

    const f32 s00 = std::max(u + v, 1e-12f);
    const f32 s10 = std::max(um + v, 1e-12f);
    const f32 s11 = std::max(um + vm, 1e-12f);
    const f32 s01 = std::max(u + vm, 1e-12f);

    const Vec3f q11 = (f11v * u + f11u * v) * (1.0f / s00);
    const Vec3f q21 = (f21v * um + f21u * v) * (1.0f / s10);
    const Vec3f q22 = (f22v * um + f22u * vm) * (1.0f / s11);
    const Vec3f q12 = (f12v * u + f12u * vm) * (1.0f / s01);

    const Vec3f row0 = p00 * bu0 + p10 * bu1 + p20 * bu2 + p30 * bu3;
    const Vec3f row1 = p01 * bu0 + q11 * bu1 + q21 * bu2 + p31 * bu3;
    const Vec3f row2 = p02 * bu0 + q12 * bu1 + q22 * bu2 + p32 * bu3;
    const Vec3f row3 = p03 * bu0 + p13 * bu1 + p23 * bu2 + p33 * bu3;
    const Vec3f pos  = refP + row0 * bv0 + row1 * bv1 + row2 * bv2 + row3 * bv3;

    Vec3f du{0, 0, 0}, dv{0, 0, 0};
    if (v <= 1e-6f) {
        du = bezDeriv(p00, p10, p20, p30, u);
        dv = bezEval(orgLoadB0(c3, c0), d10, d20, orgLoadB3(c0, c1), u) * 3.0f;
    } else if (v >= 1.0f - 1e-6f) {
        du = bezDeriv(p03, p13, p23, p33, u);
        dv = bezEval(orgLoadB3(c2, c3), d22, d12, orgLoadB0(c1, c2), u) * -3.0f;
    } else if (u <= 1e-6f) {
        dv = bezDeriv(p00, p01, p02, p03, v);
        du = bezEval(orgLoadB3(c3, c0), d23, d13, orgLoadB0(c2, c3), v) * 3.0f;
    } else if (u >= 1.0f - 1e-6f) {
        dv = bezDeriv(p30, p31, p32, p33, v);
        du = bezEval(orgLoadB0(c0, c1), d11, d21, orgLoadB3(c1, c2), v) * -3.0f;
    } else {
        const Vec3f dq11u = (f11v - f11u) * (v / (s00 * s00));
        const Vec3f dq11v = (f11u - f11v) * (u / (s00 * s00));
        const Vec3f dq21u = (f21u - f21v) * (v / (s10 * s10));
        const Vec3f dq21v = (f21u - f21v) * (um / (s10 * s10));
        const Vec3f dq22u = (f22u - f22v) * (vm / (s11 * s11));
        const Vec3f dq22v = (f22v - f22u) * (um / (s11 * s11));
        const Vec3f dq12u = (f12v - f12u) * (vm / (s01 * s01));
        const Vec3f dq12v = (f12v - f12u) * (u / (s01 * s01));

        const Vec3f drow0u = p00 * dbu0 + p10 * dbu1 + p20 * dbu2 + p30 * dbu3;
        const Vec3f drow1u = p01 * dbu0 + q11 * dbu1 + q21 * dbu2 + p31 * dbu3 + dq11u * bu1 + dq21u * bu2;
        const Vec3f drow2u = p02 * dbu0 + q12 * dbu1 + q22 * dbu2 + p32 * dbu3 + dq12u * bu1 + dq22u * bu2;
        const Vec3f drow3u = p03 * dbu0 + p13 * dbu1 + p23 * dbu2 + p33 * dbu3;
        du = drow0u * bv0 + drow1u * bv1 + drow2u * bv2 + drow3u * bv3;
        dv = row0 * dbv0 + row1 * dbv1 + row2 * dbv2 + row3 * dbv3
           + (dq11v * bu1 + dq21v * bu2) * bv1 + (dq12v * bu1 + dq22v * bu2) * bv2;
    }
    return {pos, safeNorm(cross(du, dv)) * flipSign};
}

inline Vec3f evalOrgTriPosRawCpu(const Vec3f c0[4], const Vec3f c1[4], const Vec3f c2[4],
                                 const OrgEdgeCD& cd0, const OrgEdgeCD& cd1, const OrgEdgeCD& cd2, f32 w1, f32 w2) {
    const f32 w0 = std::max(0.0f, 1.0f - w1 - w2);
    const Vec3f p300 = c0[0], p210 = c0[1], p120 = c0[2];
    const Vec3f p030 = c1[0], p021 = c1[1], p012 = c1[2];
    const Vec3f p003 = c2[0], p102 = c2[1], p201 = c2[2];

    const Vec3f c0a = ((p210 + cd0.d0) * 3.0f - p201) * 0.5f;
    const Vec3f c0b = ((p120 + cd0.d1) * 3.0f - p021) * 0.5f;
    const Vec3f c1a = ((p021 + cd1.d0) * 3.0f - p120) * 0.5f;
    const Vec3f c1b = ((p012 + cd1.d1) * 3.0f - p102) * 0.5f;
    const Vec3f c2a = ((p102 + cd2.d0) * 3.0f - p012) * 0.5f;
    const Vec3f c2b = ((p201 + cd2.d1) * 3.0f - p210) * 0.5f;

    const Vec3f C0 = (c0a * w0 + c0b * w1) * (1.0f / std::max(w0 + w1, 1e-12f));
    const Vec3f C1 = (c1a * w1 + c1b * w2) * (1.0f / std::max(w1 + w2, 1e-12f));
    const Vec3f C2 = (c2a * w2 + c2b * w0) * (1.0f / std::max(w2 + w0, 1e-12f));
    const f32 W0 = (w0 * w1) * (w0 * w1);
    const f32 W1 = (w1 * w2) * (w1 * w2);
    const f32 W2 = (w2 * w0) * (w2 * w0);
    const f32 Wsum = W0 + W1 + W2;
    const Vec3f C = (Wsum > 1e-24f)
        ? ((C0 * W0 + C1 * W1 + C2 * W2) * (1.0f / std::max(Wsum, 1e-24f)))
        : ((c0a + c0b + c1a + c1b + c2a + c2b) * (1.0f / 6.0f));

    const f32 w02 = w0 * w0, w12 = w1 * w1, w22 = w2 * w2;
    return p300 * (w02 * w0) + p030 * (w12 * w1) + p003 * (w22 * w2)
         + (p210 * (w02 * w1) + p120 * (w0 * w12) + p021 * (w12 * w2)
          + p012 * (w1 * w22) + p102 * (w22 * w0) + p201 * (w2 * w02)) * 3.0f
         + C * (6.0f * w0 * w1 * w2);
}

SurfSample evalOrgTriCpu(const Vec3f raw0[4], const Vec3f raw1[4], const Vec3f raw2[4], f32 w1In, f32 w2In, f32 flipSign) {
    const Vec3f refP = raw0[0];
    Vec3f c0[4], c1[4], c2[4];
    orgShiftEdge(raw0, refP, c0);
    orgShiftEdge(raw1, refP, c1);
    orgShiftEdge(raw2, refP, c2);
    const OrgEdgeCD cd0 = orgEdgeCD(c2, c0, c1);
    const OrgEdgeCD cd1 = orgEdgeCD(c0, c1, c2);
    const OrgEdgeCD cd2 = orgEdgeCD(c1, c2, c0);

    const f32 w1 = std::max(0.0f, w1In), w2 = std::max(0.0f, w2In), w0 = std::max(0.0f, 1.0f - w1 - w2);
    const Vec3f pos = refP + evalOrgTriPosRawCpu(c0, c1, c2, cd0, cd1, cd2, w1, w2);

    Vec3f n{0, 0, 0};
    if (w2 <= 1e-5f) {
        const Vec3f tU = bezDeriv(c0[0], c0[1], c0[2], c1[0], w1);
        const Vec3f tV = bezEval(orgLoadB0(c2, c0), cd0.d0, cd0.d1, orgLoadB3(c0, c1), w1) * 3.0f;
        n = cross(tU, tV);
    } else if (w0 <= 1e-5f) {
        const Vec3f tU = bezDeriv(c1[0], c1[1], c1[2], c2[0], w2);
        const Vec3f tV = bezEval(orgLoadB0(c0, c1), cd1.d0, cd1.d1, orgLoadB3(c1, c2), w2) * 3.0f;
        n = cross(tU, tV);
    } else if (w1 <= 1e-5f) {
        const Vec3f tU = bezDeriv(c2[0], c2[1], c2[2], c0[0], w0);
        const Vec3f tV = bezEval(orgLoadB0(c1, c2), cd2.d0, cd2.d1, orgLoadB3(c2, c0), w0) * 3.0f;
        n = cross(tU, tV);
    } else {
        const f32 h = std::min(1e-3f, 0.25f * std::min({w0, w1, w2}));
        const Vec3f du = evalOrgTriPosRawCpu(c0, c1, c2, cd0, cd1, cd2, w1 + h, w2)
                       - evalOrgTriPosRawCpu(c0, c1, c2, cd0, cd1, cd2, w1 - h, w2);
        const Vec3f dv = evalOrgTriPosRawCpu(c0, c1, c2, cd0, cd1, cd2, w1, w2 + h)
                       - evalOrgTriPosRawCpu(c0, c1, c2, cd0, cd1, cd2, w1, w2 - h);
        n = cross(du, dv);
    }
    return {pos, safeNorm(n) * flipSign};
}

SurfSample evalOrgDigonCpu(const Vec3f c0[4], const Vec3f c1[4], f32 uIn, f32 vIn, f32 flipSign) {
    const f32 u = std::clamp(uIn, 0.0f, 1.0f);
    const f32 v = std::clamp(vIn, 0.0f, 1.0f);
    // Edge 1 runs reversed from end back to start, so evaluate c1 at (1 - u)
    const Vec3f pA = bezEval(c0[0], c0[1], c0[2], c0[3], u);
    const Vec3f pB = bezEval(c1[0], c1[1], c1[2], c1[3], 1.0f - u);
    const Vec3f dA = bezDeriv(c0[0], c0[1], c0[2], c0[3], u);
    const Vec3f dB = -bezDeriv(c1[0], c1[1], c1[2], c1[3], 1.0f - u);
    const Vec3f pos = pA * (1.0f - v) + pB * v;
    const Vec3f du  = dA * (1.0f - v) + dB * v;
    const Vec3f dv  = pB - pA;
    Vec3f n = cross(du, dv) * flipSign;
    if (dot(n, n) < 1e-18f) n = Vec3f{0.0f, 1.0f, 0.0f};
    return {pos, safeNorm(n)};
}

inline Vec3f evalOrgPentPosCpu(const Vec3f ec[5][4], f32 x, f32 y, Vec3f refP,
                               const surface_builder::SurfacePatch& map) {
    constexpr f32 scaleL = 1.051462224f;
    constexpr f32 alphaH = 2.472135955f;
    f32 d[5]{};
    f32 minD = 1e9f;
    int minK = 0;
    for (int i = 0; i < 5; ++i) {
        const int j = (i + 1) % 5;
        const f32 ax = kPentVX[i], ay = kPentVY[i], bx = kPentVX[j], by = kPentVY[j];
        d[i] = std::abs(((ay - by) * x + (bx - ax) * y + (ax * by - bx * ay)) * scaleL);
        if (d[i] < minD) { minD = d[i]; minK = i; }
    }
    if (minD < 1e-5f) {
        const f32 dp = d[(minK + 4) % 5], dn = d[(minK + 1) % 5];
        const auto s = static_cast<f32>(map.mapArcToBez(minK, dp / std::max(dp + dn, 1e-12f)));
        return bezEval(ec[minK][0], ec[minK][1], ec[minK][2], ec[minK][3], s);
    }
    Vec3f acc{0, 0, 0};
    f32 sumW = 0.0f;
    for (int k = 0; k < 5; ++k) {
        const int prev = (k + 4) % 5, next = (k + 1) % 5;
        const int opp0 = (k + 3) % 5, opp1 = (k + 2) % 5;
        const f32 w = (d[next] * d[next]) * (d[opp1] * d[opp1]) * (d[opp0] * d[opp0]);
        const auto s = static_cast<f32>(map.mapArcToBez(k, d[prev] / std::max(d[prev] + d[next], 1e-12f)));
        const f32 d2 = d[opp1], d3 = d[opp0];
        const f32 h = d[k] / std::max(d[k] + alphaH * (d2 * d3) / std::max(d2 + d3, 1e-12f), 1e-12f);

        Vec3f eCur[4], ePrev[4], eNext[4], eOpp0[4], eOpp1[4];
        orgShiftEdge(ec[k], refP, eCur);
        orgShiftEdge(ec[prev], refP, ePrev);
        orgShiftEdge(ec[next], refP, eNext);
        orgShiftEdge(ec[opp0], refP, eOpp0);
        orgShiftEdge(ec[opp1], refP, eOpp1);
        const OrgEdgeCD cd = orgEdgeCD(ePrev, eCur, eNext);

        const Vec3f A = bezEval(eCur[0], eCur[1], eCur[2], eCur[3], s);
        const Vec3f opP0 = eOpp0[3];
        const Vec3f opP1 = bezEval(eOpp0[0], eOpp0[1], eOpp0[2], opP0, 0.5f);
        const Vec3f opP2 = eOpp0[0];
        const Vec3f opP3 = bezEval(eOpp1[0], eOpp1[1], eOpp1[2], opP2, 0.5f);
        const Vec3f opP4 = eOpp1[0];
        const Vec3f B = lagrange5(opP0, opP1, opP2, opP3, opP4, s);

        const Vec3f chord = B - A;
        const Vec3f rawDA = bezEval(orgLoadB0(ePrev, eCur), cd.d0, cd.d1, orgLoadB3(eCur, eNext), s) * 3.0f;
        const Vec3f dirA  = safeNorm(rawDA);
        const Vec3f dA    = dirA * idealSpeed(chord, dirA);

        const Vec3f dB0  = safeNorm(ePrev[0] - ePrev[1]);
        const Vec3f dB1  = safeNorm(eNext[3] - eNext[2]);
        const Vec3f dirB = safeNorm(mix3(dB0, dB1, s));
        const Vec3f dB   = dirB * idealSpeed(-chord, -dirB);

        const Vec3f Rk = hermiteEval(A, B, dA, dB, h);
        acc = acc + Rk * w;
        sumW += w;
    }
    return refP + acc * (1.0f / std::max(sumW, 1e-24f));
}

SurfSample evalOrgPentCpu(const Vec3f ec[5][4], f32 x, f32 y, f32 flipSign,
                          const surface_builder::SurfacePatch& map) {
    constexpr f32 scaleL = 1.051462224f;
    const Vec3f refP = ec[0][0];
    f32 d[5]{};
    f32 minD = 1e9f;
    int minK = 0;
    for (int i = 0; i < 5; ++i) {
        const int j = (i + 1) % 5;
        const f32 ax = kPentVX[i], ay = kPentVY[i], bx = kPentVX[j], by = kPentVY[j];
        d[i] = std::abs(((ay - by) * x + (bx - ax) * y + (ax * by - bx * ay)) * scaleL);
        if (d[i] < minD) { minD = d[i]; minK = i; }
    }
    const Vec3f pos = evalOrgPentPosCpu(ec, x, y, refP, map);
    Vec3f n{0, 0, 0};
    if (minD <= 1e-4f) {
        const int k = minK, prev = (k + 4) % 5, next = (k + 1) % 5;
        const auto s = static_cast<f32>(map.mapArcToBez(k, d[prev] / std::max(d[prev] + d[next], 1e-12f)));
        Vec3f eCur[4], ePrev[4], eNext[4];
        orgShiftEdge(ec[k], refP, eCur);
        orgShiftEdge(ec[prev], refP, ePrev);
        orgShiftEdge(ec[next], refP, eNext);
        const OrgEdgeCD cd = orgEdgeCD(ePrev, eCur, eNext);
        const Vec3f tU = bezDeriv(eCur[0], eCur[1], eCur[2], eCur[3], s);
        const Vec3f tV = bezEval(orgLoadB0(ePrev, eCur), cd.d0, cd.d1, orgLoadB3(eCur, eNext), s) * 3.0f;
        n = cross(tU, tV);
    } else {
        const f32 h = std::min(2e-3f, 0.25f * minD);
        const Vec3f du = evalOrgPentPosCpu(ec, x + h, y, refP, map) - evalOrgPentPosCpu(ec, x - h, y, refP, map);
        const Vec3f dv = evalOrgPentPosCpu(ec, x, y + h, refP, map) - evalOrgPentPosCpu(ec, x, y - h, refP, map);
        n = cross(du, dv);
    }
    return {pos, safeNorm(n) * flipSign};
}

// Alias coordinates are grid fractions. Recover the same parameter on a
// curved rim as the compute dispatch before interpolating interior rows.
struct RibbonCell {
    const RmfRibbonPlan& plan;
    const u32* def = nullptr;
    surface_builder::SurfacePatch patch{};
    std::vector<surface_builder::CubicEdge> edges{};
    Vec3f cp[5][4]{};

    int revolution = -1;
    Vec3d axis{};
    f64 axial = 0, radial = 0;

    // A rotation must carry all four profile controls, not just the endpoints.
    bool rotated(u32 side) {
        const auto& a = edges[side].cp;
        const auto& arc = edges[side + 1].cp;
        const auto& b = edges[side + 2].cp;
        const auto& back = edges[(side + 3) % 4].cp;
        const auto chord = arc[3] - arc[0], h = arc[1] - arc[0], g = arc[3] - arc[2];
        const f64 d2 = dot(chord, chord), h2 = dot(h, h);
        const auto cr = cross(h, g);
        const f64 area = length(cr);
        if (d2 < 1e-20 || area < 1e-5 * d2 || !h2) return false;
        axis = cr * (1.0 / area);
        axial = dot(h, chord) / d2;
        radial = -dot(h, cross(axis, chord)) / d2;
        const f64 eps = 2e-5 * std::max(length(a[3] - a[0]), std::sqrt(d2));
        if (axial <= 0 || radial <= 0 || std::abs(dot(axis, chord)) > eps ||
            length(g - (chord * axial + cross(axis, chord) * radial)) > eps) return false;
        const auto other = back[0] - back[3], skew = cross(axis, other) * radial;
        if (length((back[2] - back[3]) - (other * axial - skew)) > eps ||
            length((back[0] - back[1]) - (other * axial + skew)) > eps) return false;
        const f64 cs = dot(h, g) / h2, sn = area / h2;
        if (std::abs(3 * std::sqrt(h2 / d2) * (1 + std::sqrt(std::max(0.0, 0.5 + 0.5 * cs))) - 2) > 0.001) return false;
        for (u32 j = 0; j < 3; ++j) {
            const auto d = a[j] - a[3];
            const auto v = d * cs + cross(axis, d) * sn + axis * (dot(axis, d) * (1 - cs));
            if (length((b[3 - j] - b[0]) - v) > eps) return false;
        }
        return true;
    }

    Vec3d position(f64 u, f64 v) const {
        const auto edge = [&](u32 i, f64 s) {
            return surface_builder::cubicEdgePoint(edges[i], patch.mapArcToBez(i, s));
        };
        if (revolution >= 0) {
            const u32 r = static_cast<u32>(revolution);
            const auto s = r ? v : u, t = r ? 1 - u : v;
            const auto a = edge(r, s), b = edge(r + 2, 1 - s), d = b - a, skew = cross(axis, d) * radial;
            const Vec3d p[]{a, a + d * axial - skew, b - d * axial - skew, b};
            return spline_sampling::cubicPoint(p, patch.mapArcToBez(r + 1, t));
        }
        if (def[0] == 4 && def[7] == 1 && !patch.quadTranslation && !patch.hasQuadRuled) {
            const auto blend = [](Vec3d a, Vec3d b, f64 t) { return a + (b - a) * t; };
            const auto& a = edges[0].cp;
            const auto& b = edges[2].cp;
            return blend(edge(0, u), edge(2, 1 - u), v) + blend(edge(3, 1 - v), edge(1, v), u)
                 - blend(blend(a[0], a[3], u), blend(b[3], b[0], u), v);
        }
        return patch.evaluate(u, v);
    }

    bool prepare(const SplineCageData& cage, f64 scale, const u32* cell, std::string* error) {
        if (def == cell) return true;
        def = cell;
        const auto sides = def[0];
        const bool organic = plan.mode == SplinePatchMode::Organic;
        edges.resize(sides);
        for (u32 k = 0; k < sides; ++k) {
            const u32 packed = def[k + 2], e = packed >> 1;
            const auto& pair = plan.cageEdges;
            const auto a = cage.vertices[std::bit_cast<u32>(pair[2 * e].w)].pos * scale;
            const auto b = cage.vertices[std::bit_cast<u32>(pair[2 * e + 1].w)].pos * scale;
            // A virtual edge spans a chain of straight segments.
            Vec3d ha{}, hb{};
            if (e < cage.segments.size()) {
                ha = cage.segments[e].ha * scale;
                hb = cage.segments[e].hb * scale;
            }
            const f64 tol = 1e-6 * length(b - a);
            if (length(ha) <= tol && length(hb) <= tol) {
                ha = (b - a) * (1.0 / 3.0);
                hb = -ha;
            }
            auto& pts = edges[k].cp;
            pts = {a, a + ha, b + hb, b};
            if (packed & 1u) std::reverse(pts.begin(), pts.end());
            for (u32 j = 0; j < 4; ++j) cp[k][j] = pts[j].toFloat();
        }
        revolution = -1;
        if (!organic) {
            if (sides == 4) revolution = rotated(0) ? 0 : rotated(1) ? 1 : -1;
            if (revolution < 0 && !surface_builder::SurfacePatch::make(edges, {.fastPatch = true}, patch, error)) return false;
        }
        patch.hasArcMaps = true;
        patch.arcMaps.resize(sides);
        for (u32 k = 0; k < sides; ++k) {
            const u32 packed = def[k + 2];
            auto& table = patch.arcMaps[k];
            constexpr u32 steps = fast_patch::kFastRmfSteps;
            static_assert(steps == spline_sampling::kOrganicDensitySteps);
            table.resize(steps + 1);
            const auto& edge = edges[k];
            auto last = edge.cp[0];
            f64 lengthSoFar = 0.0;
            for (u32 j = 1; j <= steps; ++j) {
                const f64 t = static_cast<f64>(j) / steps;
                if (organic) {
                    const auto i = packed & 1 ? steps - j : j;
                    const auto row = 2 * plan.edgeCount + 4 * (packed >> 1);
                    const f64 f = i ? std::bit_cast<std::array<f32, 4>>(
                        plan.cageEdges[row + (i - 1) / 4])[(i - 1) % 4] : 0.0;
                    table[j] = {packed & 1 ? 1.0 - f : f, t};
                } else {
                    const auto point = surface_builder::cubicEdgePoint(edge, t);
                    lengthSoFar += length(point - last);
                    table[j] = {lengthSoFar, t};
                    last = point;
                }
            }
            if (!organic) for (auto& q : table) q.t = lengthSoFar > 0 ? q.t / lengthSoFar : q.bezierT;
        }
        return true;
    }

    f64 fraction(u32 side, f64 q) const {
        if (plan.mode == SplinePatchMode::Organic) return patch.mapArcToBez(side, q);
        if (q <= 0 || q >= 1) return q;
        const auto packed = def[2 + side];
        const auto e = static_cast<size_t>(4) * plan.aliasCount + (packed & ~1u);
        if (e + 1 >= plan.aliasTasks.size()) return q;
        const auto n = plan.aliasTasks[e + 1];
        if (n <= 1) return q;
        const bool reverse = (packed & 1u) != 0;
        const f64 z = (reverse ? 1.0 - q : q) * n;
        const u32 j = std::min(static_cast<u32>(z), n - 1);
        const auto offset = plan.aliasTasks[e] + j;
        const f64 a = j ? std::bit_cast<f32>(plan.aliasTasks[offset - 1]) : 0;
        const f64 b = j + 1 < n ? std::bit_cast<f32>(plan.aliasTasks[offset]) : 1;
        const f64 t = std::lerp(a, b, z - j);
        const f64 x = (reverse ? 1.0 - t : t) * (patch.arcMaps[side].size() - 1);
        const auto i = std::min(static_cast<size_t>(x), patch.arcMaps[side].size() - 2);
        return std::lerp(patch.arcMaps[side][i].t, patch.arcMaps[side][i + 1].t, x - i);
    }

    Vec2d triangle(f64 u, f64 v) const {
        if (v <= 1e-6) return {fraction(0, u), v};
        if (u + v >= 0.999999) { v = fraction(1, v); return {1 - v, v}; }
        if (u <= 1e-6) return {u, 1 - fraction(2, 1 - v)};
        const f64 b[3]{1 - u - v, u, v};
        f64 mid[3], score[3], row[3]{};
        for (u32 k = 0; k < 3; ++k) mid[k] = fraction(k, 0.5) - 0.5;
        for (u32 k = 0; k < 3; ++k) score[k] = -mid[k] * mid[(k + 2) % 3];
        const auto k = static_cast<u32>(std::max_element(score, score + 3) - score);
        const auto left = (k + 1) % 3, right = (k + 2) % 3;
        const auto f = std::clamp((score[k] - std::max({0.0, score[left], score[right]}) - 0.0001) / 0.0039, 0.0, 1.0);
        if (f < 1) {
            const auto sum = std::max(b[0] * u + u * v + v * b[0], 1e-8);
            f64 shift[3];
            for (u32 i = 0; i < 3; ++i) {
                const auto next = b[(i + 1) % 3], span = b[i] + next, q = next / std::max(span, 1e-8);
                shift[i] = (fraction(i, q) - q) * span * b[i] * next / sum;
            }
            u += shift[0] - shift[1];
            v += shift[1] - shift[2];
        }
        if (!f) return {u, v};
        const auto r = b[left] + b[right], q = fraction(left, b[right] / std::max(r, 1e-8));
        auto h = std::lerp(fraction(k, r), 1 - fraction(right, 1 - r), q);
        const auto first = safeNorm(cp[k][1] - cp[k][0]), last = safeNorm(cp[right][2] - cp[right][3]);
        const auto scale = std::max(0.65f, length(mix3(first, last, static_cast<f32>(q))));
        const auto falloff = (1 - h) * (1 - h);
        h += h * (1 / scale - 1) * falloff * falloff;
        row[k] = 1 - h;
        row[left] = h * (1 - q);
        row[right] = h * q;
        const auto w = f * f * (3 - 2 * f);
        return {std::lerp(u, row[1], w), std::lerp(v, row[2], w)};
    }

    Vec2d grid(f64 u, f64 v) const {
        const auto sides = def[0], flags = def[1];
        const bool organic = plan.mode == SplinePatchMode::Organic;
        if (!organic && !(flags & 2u)) return {u, v};
        if (sides == 3) return triangle(u, v);
        if (sides == 2) return {std::lerp(fraction(0, u), 1 - fraction(1, 1 - u), v), v};
        if (sides != 4) return {u, v};
        if (!organic && (flags & 4u)) {
            const bool ru = flags & 8u, rv = flags & 16u;
            const auto ramp = [](f64 x, f64 y, f64 t, bool rev) {
                const auto q = rev ? 1 - x : x;
                if ((rev ? 1 - t : t) <= q) return t;
                return std::lerp(x, t, std::lerp(q - 0.5 * q * q, 1.0, y * y * y * y));
            };
            return {ramp(u, rv ? 1 - v : v, rv ? fraction(0, u) : 1 - fraction(2, 1 - u), ru),
                    ramp(v, ru ? 1 - u : u, ru ? 1 - fraction(3, 1 - v) : fraction(1, v), rv)};
        }
        return {std::lerp(fraction(0, u), 1 - fraction(2, 1 - u), v),
                std::lerp(1 - fraction(3, 1 - v), fraction(1, v), u)};
    }
};

} // namespace

bool evaluateSplinePatch(const SplineCageData& cage, const SplinePatchOptions& options,
                         CanonicalMesh& outMesh, std::string* outError) {
    outMesh = {};
    RmfRibbonPlan plan;
    if (!buildRmfRibbonPlan(cage, options, plan, outError)) return false;
    if (plan.indices.empty()) {
        if (outError) *outError = "SplinePatch produced zero triangles";
        return false;
    }
    const bool organic = plan.mode == SplinePatchMode::Organic;
    const auto scale = options.coordScale > 0 ? options.coordScale : 1.0;
    const auto invScale = static_cast<f32>(1.0 / scale);
    // The same alias tasks, triangle order, source-cell IDs, seams and UVs
    // back both compute and CPU consumers. Only interior positions need evaluation.
    CanonicalMesh mesh;
    mesh.name = "SplinePatch";
    mesh.positions.resize(plan.aliasCount);
    mesh.indices = std::move(plan.indices);
    mesh.vertexEdgeFlags = std::move(plan.aliasEdgeFlags);
    mesh.triEdgeFlags = std::move(plan.triEdgeFlags);
    mesh.triCellIds = std::move(plan.triCellIds);
    mesh.patchHardEdges = std::move(plan.patchHardEdges);
    mesh.uvs = std::move(plan.aliasUvs);
    mesh.hasAuthoredUv = plan.hasAuthoredUv;
    for (const auto& [id, p] : plan.exactBoundaryPosOverrides) mesh.positions[id] = p * invScale;
    RibbonCell cell{plan};
    if (organic) {
        mesh.normals.resize(plan.aliasCount);
        for (size_t k = 0; k < plan.cellDefs.size(); k += 8) {
            if (plan.cellDefs[k] != 6) continue;
            // Caps have only rim aliases. Other cells supply analytic normals below.
            mesh.computeSmoothNormals();
            break;
        }
    }
    for (u32 i = 0; i < plan.aliasCount; ++i) {
        const auto* task = &plan.aliasTasks[4ull * i];
        const auto* def = &plan.cellDefs[8ull * (task[0] & 0x7fffffffu)];
        if (!organic && mesh.vertexEdgeFlags[i]) continue;
        if (def[0] == 6u) continue; // Flat caps use exact rim positions.
        if (!cell.prepare(cage, scale, def, outError)) return false;
        const auto uv = cell.grid(std::bit_cast<f32>(task[2]), std::bit_cast<f32>(task[3]));
        if (!organic) {
            mesh.positions[i] = cell.position(uv.x, uv.y).toFloat() * invScale;
        } else {
            const auto [u, v] = uv.toFloat();
            const auto flip = def[1] & 1u ? -1.0f : 1.0f;
            const auto& c = cell.cp;
            const auto sample = def[0] == 4 ? evalOrgQuadCpu(c[0], c[1], c[2], c[3], u, v, flip)
                              : def[0] == 3 ? evalOrgTriCpu(c[0], c[1], c[2], u, v, flip)
                              : def[0] == 5 ? evalOrgPentCpu(c, u, v, flip, cell.patch)
                                            : evalOrgDigonCpu(c[0], c[1], u, v, flip);
            if (!mesh.vertexEdgeFlags[i]) mesh.positions[i] = sample.pos * invScale;
            mesh.normals[i] = sample.norm;
        }
    }
    if (!organic) mesh.computePatchAliasNormals(*mesh.patchHardEdges);
    mesh.recomputeBounds();
    outMesh = std::move(mesh);
    return true;
}

bool readSplinePatchSettings(const SplineAuthoringBlob& blob, SplinePatchMode& mode, u32& subdiv, bool& autoLod) {
    if (auto m = blob.findStringParam("mode"))
        mode = *m == "organic" ? SplinePatchMode::Organic : SplinePatchMode::Cad;
    if (auto n = blob.findNumberParam("subdivision")) {
        if (!patch_lod::validSubdivision(*n)) return false;
        subdiv = static_cast<u32>(*n);
    } else if (auto legacy = blob.findNumberParam("fsubdivision"); legacy && *legacy != 0) {
        if (!patch_lod::validSubdivision(*legacy)) return false;
        mode = SplinePatchMode::Organic;
        subdiv = static_cast<u32>(*legacy);
    }
    if (auto lod = blob.findBoolParam("auto lod")) autoLod = *lod;
    return true;
}

bool SplinePatchGenerator::generate(const GeneratorInputBlob& input, CanonicalMesh& outMesh) const {
    if (input.payload.empty()) return false;
    SplineAuthoringBlob blob{};
    if (!decodeSplineBlob(input.payload, blob)) return false;
    if (!blob.data.has_value()) return false;

    SplinePatchOptions opts{};
    if (!readSplinePatchSettings(blob, opts.mode, opts.subdiv, opts.autoLod)) return false;

    return evaluateSplinePatch(*blob.data, opts, outMesh);
}

SplineCageData makeTestCurvedCubeCage(f32 halfExtent, f32 bulge) {
    SplineCageData d{};
    d.version = 4;
    d.approxAngle = 10.0;

    // 8 cube corners
    const f64 h = static_cast<f64>(halfExtent);
    const Vec3d corners[8] = {
        {-h, -h, -h}, {+h, -h, -h}, {+h, +h, -h}, {-h, +h, -h},
        {-h, -h, +h}, {+h, -h, +h}, {+h, +h, +h}, {-h, +h, +h}
    };
    for (int i = 0; i < 8; ++i) {
        d.vertices.push_back({"v" + std::to_string(i), corners[i]});
    }

    // 12 edges with outward tangent handles creating a smooth rounded pillow-cube
    const u32 edges[12][2] = {
        {0, 1}, {1, 2}, {2, 3}, {3, 0}, // back (-Z)
        {4, 5}, {5, 6}, {6, 7}, {7, 4}, // front (+Z)
        {0, 4}, {1, 5}, {2, 6}, {3, 7}  // connecting Z
    };
    const f64 b = static_cast<f64>(bulge) * h;
    for (int i = 0; i < 12; ++i) {
        const u32 a = edges[i][0], c = edges[i][1];
        const Vec3d pa = corners[a], pb = corners[c];
        const Vec3d dir = pb - pa;
        const Vec3d midDir = normalize((pa + pb) * 0.5);
        SplineSegment seg{};
        seg.id = "e" + std::to_string(i);
        seg.a  = a;
        seg.b  = c;
        seg.ha = dir * (1.0 / 3.0) + midDir * b;
        seg.hb = (-dir) * (1.0 / 3.0) + midDir * b;
        seg.sequence = "q" + std::to_string(i);
        seg.hasSoft = true;
        seg.soft = true;
        d.segments.push_back(seg);
        d.sequences.push_back({seg.sequence, false, a, {static_cast<u32>(i)}});
    }

    // 6 quad faces with consistent outward winding
    auto addQuad = [&](std::array<SplineCellEdgeRef, 4> refs) {
        SplineCell cell{};
        cell.loops.push_back({refs[0], refs[1], refs[2], refs[3]});
        d.sourceCells.push_back(std::move(cell));
    };
    addQuad({{{4, false}, {5, false}, {6, false}, {7, false}}});   // +Z
    addQuad({{{3, true},  {2, true},  {1, true},  {0, true}}});    // -Z
    addQuad({{{1, false}, {10, false},{5, true},  {9, true}}});    // +X
    addQuad({{{8, false}, {7, true},  {11, true}, {3, false}}});   // -X
    addQuad({{{2, false}, {11, false},{6, true},  {10, true}}});   // +Y
    addQuad({{{0, false}, {9, false}, {4, true},  {8, true}}});    // -Y
    d.nextId = 32;
    return d;
}

} // namespace frame
