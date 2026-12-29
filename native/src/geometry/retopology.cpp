#include "geometry/retopology.hpp"

#include "geometry/cad_generators.hpp"
#include "geometry/mesh_edit.hpp"
#include "geometry/triangle_rings.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace frame::cad {

namespace {

// Symmetric 4x4 Garland-Heckbert Quadric Matrix (10 unique doubles)
struct SymQuadric {
    f64 q[10]{}; // a00, a01, a02, a03, a11, a12, a13, a22, a23, a33

    static SymQuadric fromPlane(f64 a, f64 b, f64 c, f64 d, f64 weight = 1.0) {
        SymQuadric s{};
        s.q[0] = weight * a * a; s.q[1] = weight * a * b; s.q[2] = weight * a * c; s.q[3] = weight * a * d;
        s.q[4] = weight * b * b; s.q[5] = weight * b * c; s.q[6] = weight * b * d;
        s.q[7] = weight * c * c; s.q[8] = weight * c * d;
        s.q[9] = weight * d * d;
        return s;
    }

    SymQuadric operator+(const SymQuadric& o) const {
        SymQuadric r{};
        for (int i = 0; i < 10; ++i) r.q[i] = q[i] + o.q[i];
        return r;
    }
    SymQuadric& operator+=(const SymQuadric& o) {
        for (int i = 0; i < 10; ++i) q[i] += o.q[i];
        return *this;
    }
    SymQuadric operator*(f64 s) const {
        SymQuadric r{};
        for (int i = 0; i < 10; ++i) r.q[i] = q[i] * s;
        return r;
    }

    f64 evaluate(Vec3d p) const {
        const f64 x = p.x, y = p.y, z = p.z;
        return q[0]*x*x + 2.0*q[1]*x*y + 2.0*q[2]*x*z + 2.0*q[3]*x +
               q[4]*y*y + 2.0*q[5]*y*z + 2.0*q[6]*y +
               q[7]*z*z + 2.0*q[8]*z + q[9];
    }

    // Solves Q3x3 * p = -b; falls back to best of (v0, v1, midpoint) if ill-conditioned
    Vec3d optimalPosition(Vec3d v0, Vec3d v1) const {
        const f64 a00 = q[0], a01 = q[1], a02 = q[2];
        const f64 a11 = q[4], a12 = q[5], a22 = q[7];
        const f64 det = a00 * (a11 * a22 - a12 * a12) -
                        a01 * (a01 * a22 - a12 * a02) +
                        a02 * (a01 * a12 - a11 * a02);
        const f64 trace = std::abs(a00) + std::abs(a11) + std::abs(a22);
        if (trace > 1e-30 && std::abs(det) > trace * trace * trace * 1e-10) {
            const f64 invD = 1.0 / det;
            const f64 c00 =  (a11 * a22 - a12 * a12);
            const f64 c01 = -(a01 * a22 - a12 * a02);
            const f64 c02 =  (a01 * a12 - a11 * a02);
            const f64 c11 =  (a00 * a22 - a02 * a02);
            const f64 c12 = -(a00 * a12 - a01 * a02);
            const f64 c22 =  (a00 * a11 - a01 * a01);
            const f64 bx = -q[3], by = -q[6], bz = -q[8];
            const Vec3d sol{
                (c00 * bx + c01 * by + c02 * bz) * invD,
                (c01 * bx + c11 * by + c12 * bz) * invD,
                (c02 * bx + c12 * by + c22 * bz) * invD
            };
            // Sanity bound: reject wild far-away extrapolations on near-degenerate wedges
            const f64 edgeLen = std::max(length(v1 - v0), 1e-12);
            if (length(sol - (v0 + v1) * 0.5) < edgeLen * 2.0) return sol;
        }
        const Vec3d mid = (v0 + v1) * 0.5;
        const f64 e0 = evaluate(v0), e1 = evaluate(v1), em = evaluate(mid);
        if (em <= e0 && em <= e1) return mid;
        return (e0 <= e1) ? v0 : v1;
    }
};

// Lightweight Closest-Point Surface BVH for Isotropic Remesh reprojection
struct SurfaceProjector {
    struct Tri {
        Vec3f a, b, c;
        Aabb3f box;
    };
    struct Node {
        Aabb3f box;
        u32    left = kInvalidU32, right = kInvalidU32;
        u32    first = 0, count = 0;
    };
    std::vector<Tri>  tris;
    std::vector<u32>  order;
    std::vector<Node> nodes;

    void build(const CanonicalMesh& mesh) {
        tris.clear();
        nodes.clear();
        const size_t tc = mesh.indices.size() / 3;
        tris.reserve(tc);
        for (size_t t = 0; t < tc; ++t) {
            Tri tr{};
            tr.a = mesh.positions[mesh.indices[t * 3 + 0]];
            tr.b = mesh.positions[mesh.indices[t * 3 + 1]];
            tr.c = mesh.positions[mesh.indices[t * 3 + 2]];
            tr.box.expand(tr.a); tr.box.expand(tr.b); tr.box.expand(tr.c);
            tris.push_back(tr);
        }
        order.resize(tris.size());
        for (u32 i = 0; i < tris.size(); ++i) order[i] = i;
        if (!tris.empty()) {
            nodes.reserve(tris.size() * 2);
            buildNode(0, static_cast<u32>(tris.size()));
        }
    }

    u32 buildNode(u32 start, u32 count) {
        const u32 idx = static_cast<u32>(nodes.size());
        nodes.emplace_back();
        Aabb3f box{};
        for (u32 i = 0; i < count; ++i) {
            const auto& tb = tris[order[start + i]].box;
            box.expand(tb.min); box.expand(tb.max);
        }
        nodes[idx].box = box;
        if (count <= 8) {
            nodes[idx].first = start;
            nodes[idx].count = count;
            return idx;
        }
        const Vec3f ext = box.max - box.min;
        int axis = (ext.y > ext.x && ext.y >= ext.z) ? 1 : (ext.z > ext.x && ext.z >= ext.y ? 2 : 0);
        const u32 mid = start + count / 2;
        std::nth_element(order.begin() + start, order.begin() + mid, order.begin() + start + count,
                         [&](u32 a, u32 b) {
                             const Vec3f ca = tris[a].box.center();
                             const Vec3f cb = tris[b].box.center();
                             return (axis == 0 ? ca.x < cb.x : (axis == 1 ? ca.y < cb.y : ca.z < cb.z));
                         });
        const u32 l = buildNode(start, mid - start);
        const u32 r = buildNode(mid, start + count - mid);
        nodes[idx].left = l; nodes[idx].right = r;
        return idx;
    }

    static f64 distanceSq(Vec3f p, Vec3f q) {
        const f64 x = f64(p.x) - q.x, y = f64(p.y) - q.y, z = f64(p.z) - q.z;
        return x * x + y * y + z * z;
    }
    template<class T = f32> static T boxDistSq(const Aabb3f& b, Vec3f p) {
        const T dx = std::max({b.min.x - T(p.x), T(0), T(p.x) - b.max.x});
        const T dy = std::max({b.min.y - T(p.y), T(0), T(p.y) - b.max.y});
        const T dz = std::max({b.min.z - T(p.z), T(0), T(p.z) - b.max.z});
        return dx * dx + dy * dy + dz * dz;
    }

    // Christer Ericson exact closest point on triangle
    static Vec3f closestPointOnTri(Vec3f p, Vec3f a, Vec3f b, Vec3f c) {
        const Vec3f ab = b - a, ac = c - a, ap = p - a;
        const f32 d1 = dot(ab, ap), d2 = dot(ac, ap);
        if (d1 <= 0.0f && d2 <= 0.0f) return a;
        const Vec3f bp = p - b;
        const f32 d3 = dot(ab, bp), d4 = dot(ac, bp);
        if (d3 >= 0.0f && d4 <= d3) return b;
        const f32 vc = d1 * d4 - d3 * d2;
        if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) return a + ab * (d1 / (d1 - d3));
        const Vec3f cp = p - c;
        const f32 d5 = dot(ab, cp), d6 = dot(ac, cp);
        if (d6 >= 0.0f && d5 <= d6) return c;
        const f32 vb = d5 * d2 - d1 * d6;
        if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) return a + ac * (d2 / (d2 - d6));
        const f32 va = d3 * d6 - d5 * d4;
        if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
        const f32 denom = 1.0f / std::max(va + vb + vc, 1e-20f);
        return a + ab * (vb * denom) + ac * (vc * denom);
    }

    Vec3f project(Vec3f p) const {
        if (nodes.empty()) return p;
        Vec3f bestPt = p;
        f32 bestD2 = std::numeric_limits<f32>::max();
        u32 stack[64];
        u32 sp = 0;
        stack[sp++] = 0;
        while (sp > 0) {
            const Node& nd = nodes[stack[--sp]];
            if (boxDistSq(nd.box, p) >= bestD2) continue;
            if (nd.count > 0) {
                for (u32 i = 0; i < nd.count; ++i) {
                    const Tri& tr = tris[order[nd.first + i]];
                    const Vec3f q = closestPointOnTri(p, tr.a, tr.b, tr.c);
                    const Vec3f d = q - p;
                    const f32 d2 = dot(d, d);
                    if (d2 < bestD2) { bestD2 = d2; bestPt = q; }
                }
            } else {
                const f32 dl = boxDistSq(nodes[nd.left].box, p);
                const f32 dr = boxDistSq(nodes[nd.right].box, p);
                if (dl < dr) {
                    if (dr < bestD2 && sp < 63) stack[sp++] = nd.right;
                    if (dl < bestD2 && sp < 63) stack[sp++] = nd.left;
                } else {
                    if (dl < bestD2 && sp < 63) stack[sp++] = nd.left;
                    if (dr < bestD2 && sp < 63) stack[sp++] = nd.right;
                }
            }
        }
        return bestPt;
    }

    // Fast exact upper-bound predicate: returns true iff dist(p, mesh)^2 <= maxDistSq
    bool withinDistSq(Vec3f p, f64 maxDistSq) const {
        if (nodes.empty()) return true;
        u32 stack[64];
        u32 sp = 0;
        stack[sp++] = 0;
        while (sp > 0) {
            const Node& nd = nodes[stack[--sp]];
            if (boxDistSq<f64>(nd.box, p) > maxDistSq) continue;
            if (nd.count > 0) {
                for (u32 i = 0; i < nd.count; ++i) {
                    const Tri& tr = tris[order[nd.first + i]];
                    const Vec3f q = closestPointOnTri(p, tr.a, tr.b, tr.c);
                    if (distanceSq(q, p) <= maxDistSq) return true;
                }
            } else {
                const f64 dl = boxDistSq<f64>(nodes[nd.left].box, p);
                const f64 dr = boxDistSq<f64>(nodes[nd.right].box, p);
                if (dl < dr) {
                    if (dr <= maxDistSq && sp < 63) stack[sp++] = nd.right;
                    if (dl <= maxDistSq && sp < 63) stack[sp++] = nd.left;
                } else {
                    if (dl <= maxDistSq && sp < 63) stack[sp++] = nd.left;
                    if (dr <= maxDistSq && sp < 63) stack[sp++] = nd.right;
                }
            }
        }
        return false;
    }
};

inline bool isFiniteVec3f(const Vec3f& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool allReferencedPositionsFinite(const CanonicalMesh& mesh) {
    for (const u32 vi : mesh.indices) {
        if (vi >= mesh.positions.size() || !isFiniteVec3f(mesh.positions[vi])) return false;
    }
    return true;
}

// A UV or crease seam must collapse as one geometric edge. Preserve the
// first source row at each exact position and never weld nearby surfaces.
void joinProxySeams(std::span<const Vec3f> p, std::vector<u32>& indices) {
    auto hash = [p](u32 i) {
        auto bits = [](f32 v) { return v == 0 ? 0u : std::bit_cast<u32>(v); };
        // Mix the high mantissa and exponent bits too. On regular grids
        // thousands of coordinates can have precisely the same low bits.
        u64 h = bits(p[i].x) * 0x9e3779b97f4a7c15ull;
        h ^= bits(p[i].y) * 0xbf58476d1ce4e5b9ull;
        h ^= bits(p[i].z) * 0x94d049bb133111ebull;
        return static_cast<size_t>(h ^ (h >> 32));
    };
    auto equal = [p](u32 a, u32 b) {
        return p[a].x == p[b].x && p[a].y == p[b].y && p[a].z == p[b].z;
    };
    std::unordered_set<u32, decltype(hash), decltype(equal)> rows(p.size(), hash, equal);
    std::vector<u32> remap(p.size());
    for (u32 i = 0; i < p.size(); ++i) remap[i] = *rows.insert(i).first;
    for (auto& i : indices) i = remap[i];
}

} // namespace

// Endpoint-only QEM for temporary geometry. Use the editor's quadrics, but
// batch independent collapses instead of allocating a full editable mesh,
// interpolating UVs, splitting normals or moving any original position.
void reduceProxy(std::span<const Vec3f> p, std::vector<u32>& indices, u32 target, ProxyPurpose purpose) {
    using geometry::nextCorner;
    using geometry::prevCorner;
    if (indices.size() / 3 <= target) return;
    const bool display = purpose == ProxyPurpose::Silhouette;
    if (display) joinProxySeams(p, indices);
    auto point = [&](u32 v) { return Vec3d{p[v].x, p[v].y, p[v].z}; };
    std::vector<SymQuadric> q(p.size());
    std::vector<u32> weight(p.size()), mark(p.size(), kInvalidU32);
    std::vector<u8> boundary(p.size());
    Aabb3f box{};
    size_t count = 0;
    for (size_t i = 0; i < indices.size(); i += 3) {
        const u32 a = indices[i], b = indices[i + 1], c = indices[i + 2];
        const auto face = cross(point(b) - point(a), point(c) - point(a));
        const auto len = length(face);
        if (!(len > 0)) continue;
        const auto n = face * (1.0 / len);
        const auto plane = SymQuadric::fromPlane(n.x, n.y, n.z, -dot(n, point(a)));
        for (u32 v : {a, b, c}) {
            if (!weight[v]++) box.expand(p[v]);
            q[v] += plane;
            indices[count++] = v;
        }
    }
    indices.resize(count);
    if (count / 3 <= target) return;
    const auto extent = box.max - box.min;
    const double limit = 0.12 * std::max({extent.x, extent.y, extent.z});
    // Favor short edges on flat regions. Silhouette vertices have no
    // subsequent projection and relaxation, so penalize long moves more.
    const double lengthPenalty = display ? 0.01 : 0.001;
    struct Collapse { u32 a, b; f64 cost; };
    std::vector<Collapse> candidates;
    candidates.reserve(p.size());
    std::vector<u8> touched(p.size());
    std::vector<u32> active;
    active.reserve(p.size());
    bool first = true, keepBorder = false, alternatives = false;
    bool deferExpensive = !display;
    while (indices.size() / 3 > target) {
        geometry::TriangleRings rings(p.size(), indices);
        if (first) {
            // An unmatched directed edge is a boundary. Penalize movement
            // across it, including on completely flat sheets.
            for (u32 a = 0; a < p.size(); ++a) {
                if (rings.head[a] == kInvalidU32) continue;
                active.push_back(a);
                for (u32 i = rings.head[a]; i != kInvalidU32; i = rings.next[i])
                    mark[indices[nextCorner(i)]] = a;
                for (u32 i = rings.head[a]; i != kInvalidU32; i = rings.next[i]) {
                    const u32 b = indices[prevCorner(i)];
                    if (mark[b] == a) continue;
                    boundary[a] = boundary[b] = 1;
                    const auto edge = point(b) - point(a);
                    const auto wall = normalize(cross(edge, cross(edge, point(indices[nextCorner(i)]) - point(a))));
                    const auto plane = SymQuadric::fromPlane(wall.x, wall.y, wall.z, -dot(wall, point(a)), 100);
                    q[a] += plane;
                    q[b] += plane;
                }
            }
            // A triangulated disk needs at least B - 2 faces for B boundary
            // vertices. Lock them whenever the requested patch permits it.
            keepBorder = !display && std::count(boundary.begin(), boundary.end(), u8{1}) <= target + 2;
            first = false;
        }
        candidates.clear();
        std::erase_if(active, [&](u32 a) { return rings.head[a] == kInvalidU32; });
        for (u32 a : active) {
            if (boundary[a] && keepBorder) continue;
            Collapse best{a, kInvalidU32, std::numeric_limits<f64>::infinity()};
            for (u32 i = rings.head[a]; i != kInvalidU32; i = rings.next[i]) {
                const u32 b = indices[nextCorner(i)];
                if (boundary[a] && !boundary[b]) continue;
                const auto delta = point(b) - point(a);
                const double error = std::max(0.0, q[a].evaluate(point(b))) / weight[a];
                if (display && error > limit * limit) continue;
                const double cost = error + lengthPenalty * dot(delta, delta);
                if (alternatives) candidates.push_back({a, b, cost});
                else if (cost < best.cost) best = {a, b, cost};
            }
            if (best.b != kInvalidU32) candidates.push_back(best);
        }
        std::sort(candidates.begin(), candidates.end(), [](const Collapse& a, const Collapse& b) {
            if (a.cost != b.cost) return a.cost < b.cost;
            return a.a != b.a ? a.a < b.a : a.b < b.b;
        });
        if (candidates.empty()) break;
        // Defer outlying costs (e.g. sheet corners) while cheaper edges
        // can still collapse. Retry without this preference if stalled.
        const size_t rank = (candidates.size() - 1) * 7 / 10;
        const double cutoff = deferExpensive && !alternatives ? candidates[rank].cost * 1.5
                                                             : std::numeric_limits<double>::infinity();
        std::fill(touched.begin(), touched.end(), u8{0});
        std::fill(mark.begin(), mark.end(), kInvalidU32);
        size_t remaining = indices.size() / 3;
        for (const auto& [a, b, cost] : candidates) {
            if (remaining <= target || cost > cutoff) break;
            if (touched[a] || touched[b]) continue;
            // Only the faces on this edge may vanish. Reject folds,
            // non-manifold links and tetrahedra collapsing to double faces.
            u32 opposite[2]{}, uses = 0, degreeA = 0, degreeB = 0;
            bool safe = true;
            for (u32 i = rings.head[a]; i != kInvalidU32; i = rings.next[i]) {
                if (indices[i] == kInvalidU32) continue;
                ++degreeA;
                const u32 u = indices[nextCorner(i)], v = indices[prevCorner(i)];
                mark[u] = mark[v] = a;
                if (u == b || v == b) {
                    if (uses == 2) { safe = false; break; }
                    opposite[uses++] = u == b ? v : u;
                } else {
                    const auto old = cross(point(u) - point(a), point(v) - point(a));
                    const auto now = cross(point(u) - point(b), point(v) - point(b));
                    const double alignment = dot(old, now);
                    if (alignment <= 1e-4 * dot(old, old) ||
                        alignment * alignment < 0.04 * dot(old, old) * dot(now, now)) { safe = false; break; }
                }
            }
            if (!safe || !uses || (uses == 2 && (opposite[0] == opposite[1] || boundary[a]))) continue;
            for (u32 i = rings.head[b]; i != kInvalidU32; i = rings.next[i]) {
                if (indices[i] == kInvalidU32) continue;
                ++degreeB;
                for (u32 v : {indices[nextCorner(i)], indices[prevCorner(i)]})
                    if (mark[v] == a && v != opposite[0] && (uses == 1 || v != opposite[1])) safe = false;
                if (!safe) break;
            }
            if (!safe || (degreeA <= uses + 1 && degreeB <= uses + 1)) continue;
            for (u32 i = rings.head[a]; i != kInvalidU32; i = rings.next[i]) {
                if (indices[i] == kInvalidU32) continue;
                if (indices[nextCorner(i)] == b || indices[prevCorner(i)] == b)
                    indices[i] = indices[nextCorner(i)] = indices[prevCorner(i)] = kInvalidU32;
                else indices[i] = b;
            }
            touched[a] = touched[b] = 1;
            q[b] += q[a];
            weight[b] += weight[a];
            remaining -= uses;
        }
        // The nearest neighbor may fail the link or normal test. Consider
        // the other incident edges once the remaining list fits in scratch.
        const size_t previous = indices.size() / 3;
        if (remaining == previous && deferExpensive) {
            deferExpensive = false;
            continue;
        }
        if (remaining == previous && (alternatives || indices.size() > p.size())) break;
        alternatives = indices.size() <= p.size() && previous - remaining <= previous / 8;
        std::erase(indices, kInvalidU32);
    }

    // Hundreds of disconnected foliage cards cannot collapse into one
    // another. For sub-10px display only, sample whole islands. Preserve
    // the six extremes, then prefer more surface per remaining vertex.
    if (!display || indices.size() <= 2 * kMaxMeshletVertices) return;
    geometry::TriangleRings rings(p.size(), indices);
    std::fill(mark.begin(), mark.end(), kInvalidU32);
    std::fill(touched.begin(), touched.end(), u8{0});
    struct Island { u32 seed, rows; f64 coverage; };
    std::vector<Island> islands;
    std::array<u32, 6> extreme;
    extreme.fill(indices.front());
    for (u32 seed : indices) {
        if (mark[seed] != kInvalidU32) continue;
        active.clear();
        active.push_back(seed);
        mark[seed] = seed;
        f64 area = 0;
        for (size_t j = 0; j < active.size(); ++j) {
            // A large connected surface needs its full topology.
            if (active.size() > kMaxMeshletVertices) return;
            const u32 a = active[j];
            if (p[a].x < p[extreme[0]].x) extreme[0] = a;
            if (p[a].x > p[extreme[1]].x) extreme[1] = a;
            if (p[a].y < p[extreme[2]].y) extreme[2] = a;
            if (p[a].y > p[extreme[3]].y) extreme[3] = a;
            if (p[a].z < p[extreme[4]].z) extreme[4] = a;
            if (p[a].z > p[extreme[5]].z) extreme[5] = a;
            for (u32 i = rings.head[a]; i != kInvalidU32; i = rings.next[i]) {
                const u32 b = indices[nextCorner(i)];
                if (mark[b] == kInvalidU32) {
                    mark[b] = seed;
                    active.push_back(b);
                }
                if (i % 3 == 0) area += length(cross(point(b) - point(a), point(indices[i + 2]) - point(a)));
            }
        }
        islands.push_back({seed, static_cast<u32>(active.size()), area / static_cast<f64>(active.size())});
    }
    for (u32 v : extreme) touched[mark[v]] = 1;
    // A face with three new rows can leave two slots unused per group.
    u32 budget = 2 * (kMaxMeshletVertices - 2);
    const size_t top = std::min<size_t>(islands.size(), budget / 3);
    std::partial_sort(islands.begin(), islands.begin() + top, islands.end(), [&](const Island& a, const Island& b) {
        if (touched[a.seed] != touched[b.seed]) return touched[a.seed] > touched[b.seed];
        return a.coverage != b.coverage ? a.coverage > b.coverage : a.seed < b.seed;
    });
    for (size_t i = 0; i < top; ++i) {
        const auto& island = islands[i];
        if (island.rows > budget) {
            if (touched[island.seed]) return;
            continue;
        }
        budget -= island.rows;
        touched[island.seed] = 1;
    }
    std::erase_if(indices, [&](u32 v) { return !touched[mark[v]]; });
}

// =============================================================================
// 1. Curvature-Guided QEM Retopology
// =============================================================================

bool retopologizeQem(const CanonicalMesh& input,
                     const RetopoParams& params,
                     CanonicalMesh& outMesh) {
    if (!std::isfinite(params.targetRatio) || !std::isfinite(params.curvatureWeight) ||
        !std::isfinite(params.maxDeviation) || params.maxDeviation < 0 ||
        !std::isfinite(params.smoothRadius) || params.smoothRadius < 0 ||
        !allReferencedPositionsFinite(input)) {
        return false;
    }
    const u32 origTriCount = static_cast<u32>(input.indices.size() / 3);
    if (origTriCount < 4) {
        outMesh = input;
        return origTriCount > 0;
    }

    const u32 targetTris = (params.targetTriangles > 0)
                               ? std::clamp(params.targetTriangles, 4u, origTriCount)
                               : std::max(4u, static_cast<u32>(std::lround(static_cast<f64>(origTriCount) * std::clamp(params.targetRatio, 0.02f, 1.0f))));
    if (targetTris >= origTriCount && (!params.smoothIterations || params.maxDeviation == 0)) {
        outMesh = input;
        if (params.smoothIterations > 0) smoothMeshTaubin(outMesh, params.smoothIterations);
        return true;
    }

    const auto topo = mesh_edit::LogicalMeshTopology::build(input);
    const u32 nv = topo.logicalVertexCount();
    if (nv < 4) { outMesh = input; return true; }

    struct QVert {
        Vec3d      pos{};
        Vec2f      uv{};
        SymQuadric quadric{};
        f64        curvScale = 1.0;
        u32        version   = 0;
        bool       alive     = true;
        bool       locked    = false;
        std::vector<u32>   tris;
        std::vector<Vec3f> origSamples;
    };
    struct QTri {
        u32  v[3]{};
        u32  matSlot = 0;
        bool alive   = true;
        std::vector<Vec3f> origSamples;
    };

    const bool useMaxDev = params.maxDeviation > 0;
    SurfaceProjector origBvh{};
    if (useMaxDev) origBvh.build(input);

    std::vector<QVert> verts(nv);
    const bool hasUvs = (input.uvs.size() == input.positions.size());
    for (u32 v = 0; v < nv; ++v) {
        const Vec3f& p = topo.logicalPositions[v];
        verts[v].pos = {p.x, p.y, p.z};
        if (hasUvs && !topo.logicalToAliases[v].empty()) {
            verts[v].uv = input.uvs[topo.logicalToAliases[v][0]];
        }
    }

    // Scale-invariant area normalization so 1 mm and 100 m meshes behave identically (BUG-C026)
    const f64 meshScale = std::max<f64>(static_cast<f64>(input.sphere.r), 1e-9);
    const f64 minArea2  = std::max(1e-24, meshScale * meshScale * 1e-16);

    std::vector<QTri> tris(origTriCount);
    std::vector<Vec3d> faceNormals(origTriCount);
    std::vector<f64>   triAreas(origTriCount, 0.0);
    f64 totalArea = 0.0;
    u32 validTriCount = 0;
    for (u32 t = 0; t < origTriCount; ++t) {
        const u32 a = topo.vertToLogical[input.indices[t * 3 + 0]];
        const u32 b = topo.vertToLogical[input.indices[t * 3 + 1]];
        const u32 c = topo.vertToLogical[input.indices[t * 3 + 2]];
        tris[t].v[0] = a; tris[t].v[1] = b; tris[t].v[2] = c;
        tris[t].matSlot = (t < input.triMaterialIds.size()) ? input.triMaterialIds[t] : 0u;
        if (a == b || b == c || c == a) { tris[t].alive = false; continue; }

        const Vec3d cr = cross(verts[b].pos - verts[a].pos, verts[c].pos - verts[a].pos);
        const f64 area2 = length(cr);
        if (area2 < minArea2) { tris[t].alive = false; continue; }
        faceNormals[t] = cr * (1.0 / area2);
        triAreas[t]    = area2 * 0.5;
        totalArea     += triAreas[t];
        ++validTriCount;
        if (useMaxDev) {
            const Vec3f pa = topo.logicalPositions[a];
            const Vec3f pb = topo.logicalPositions[b];
            const Vec3f pc = topo.logicalPositions[c];
            tris[t].origSamples.reserve(7);
            tris[t].origSamples.push_back(pa);
            tris[t].origSamples.push_back(pb);
            tris[t].origSamples.push_back(pc);
            tris[t].origSamples.push_back((pa + pb) * 0.5f);
            tris[t].origSamples.push_back((pb + pc) * 0.5f);
            tris[t].origSamples.push_back((pc + pa) * 0.5f);
            tris[t].origSamples.push_back((pa + pb + pc) * (1.0f / 3.0f));
        }
    }
    const f64 avgArea    = (validTriCount > 0) ? std::max(totalArea / static_cast<f64>(validTriCount), minArea2) : 1.0;
    const f64 invAvgArea = 1.0 / avgArea;
    for (u32 t = 0; t < origTriCount; ++t) {
        if (!tris[t].alive) continue;
        const u32 a = tris[t].v[0], b = tris[t].v[1], c = tris[t].v[2];
        const Vec3d& n = faceNormals[t];
        const f64 d = -dot(n, verts[a].pos);
        const SymQuadric q = SymQuadric::fromPlane(n.x, n.y, n.z, d, triAreas[t] * invAvgArea);
        verts[a].quadric += q;
        verts[b].quadric += q;
        verts[c].quadric += q;
        verts[a].tris.push_back(t);
        verts[b].tris.push_back(t);
        verts[c].tris.push_back(t);
    }

    // Discrete mean curvature per vertex (normalized umbrella Laplacian) -> concentrates budget in high-curvature fillets!
    if (params.curvatureWeight > 1e-4f) {
        std::vector<Vec3d> nbSum(nv, {0.0, 0.0, 0.0});
        std::vector<u32>   nbCnt(nv, 0u);
        for (const auto& e : topo.uniqueEdges) {
            nbSum[e.a] = nbSum[e.a] + verts[e.b].pos; nbCnt[e.a]++;
            nbSum[e.b] = nbSum[e.b] + verts[e.a].pos; nbCnt[e.b]++;
        }
        const f64 invScale = 1.0 / meshScale;
        for (u32 v = 0; v < nv; ++v) {
            if (nbCnt[v] == 0) continue;
            const Vec3d lap = (nbSum[v] * (1.0 / static_cast<f64>(nbCnt[v]))) - verts[v].pos;
            const f64 k = std::clamp(length(lap) * invScale * 12.0, 0.0, 8.0);
            verts[v].curvScale = 1.0 + static_cast<f64>(params.curvatureWeight) * k;
            verts[v].quadric   = verts[v].quadric * verts[v].curvScale;
        }
    }

    // Add boundary & hard-crease penalty planes (preserves CAD sharp edges > creaseAngleDeg!)
    const f64 cosCrease = std::cos(static_cast<f64>(input.creaseAngleDeg) * (kPiD / 180.0));
    for (size_t ei = 0; ei < topo.uniqueEdges.size(); ++ei) {
        const auto& e   = topo.uniqueEdges[ei];
        const auto& inc = topo.edgeIncidentTris[ei];
        const bool isBoundary = (inc.size() == 1);
        if (isBoundary && params.lockBoundaryVertices) {
            verts[e.a].locked = true;
            verts[e.b].locked = true;
        }
        bool isCrease = false;
        if (params.preserveHardEdges && inc.size() == 2 && tris[inc[0]].alive && tris[inc[1]].alive) {
            if (dot(faceNormals[inc[0]], faceNormals[inc[1]]) < cosCrease) isCrease = true;
        }
        if ((isBoundary && params.preserveBoundary) || isCrease) {
            const Vec3d eDir = normalize(verts[e.b].pos - verts[e.a].pos);
            const f64 eLen = length(verts[e.b].pos - verts[e.a].pos);
            const Vec3d fN = tris[inc[0]].alive ? faceNormals[inc[0]] : Vec3d{0.0, 1.0, 0.0};
            const Vec3d wallN = normalize(cross(eDir, fN));
            const f64 d = -dot(wallN, verts[e.a].pos);
            const f64 weight = (eLen * eLen * invAvgArea) * (isBoundary ? 40.0 : 12.0);
            const SymQuadric pq = SymQuadric::fromPlane(wallN.x, wallN.y, wallN.z, d, weight);
            verts[e.a].quadric += pq;
            verts[e.b].quadric += pq;
        }
    }

    struct EdgeCandidate {
        f64   cost;
        u32   a, b;
        u32   verA, verB;
        Vec3d targetPos;
        bool operator>(const EdgeCandidate& o) const {
            if (cost != o.cost) return cost > o.cost;
            if (a != o.a) return a > o.a;
            if (b != o.b) return b > o.b;
            if (verA != o.verA) return verA > o.verA;
            return verB > o.verB;
        }
    };

    std::priority_queue<EdgeCandidate, std::vector<EdgeCandidate>, std::greater<EdgeCandidate>> pq;

    auto pushEdge = [&](u32 a, u32 b) {
        if (a == b || !verts[a].alive || !verts[b].alive) return;
        if (verts[a].locked && verts[b].locked) return;
        if (a > b) std::swap(a, b);
        const SymQuadric q = verts[a].quadric + verts[b].quadric;
        Vec3d opt{};
        if (verts[a].locked)      opt = verts[a].pos;
        else if (verts[b].locked) opt = verts[b].pos;
        else                      opt = q.optimalPosition(verts[a].pos, verts[b].pos);
        const f64 rawCost = q.evaluate(opt);
        const f64 cost = (rawCost <= 1e-15) ? 0.0 : rawCost;
        pq.push({cost, a, b, verts[a].version, verts[b].version, opt});
    };

    for (const auto& e : topo.uniqueEdges) pushEdge(e.a, e.b);

    u32 liveTris = 0;
    for (const auto& tr : tris) if (tr.alive) ++liveTris;

    // Scale-invariant normal-flip & sliver guard (BUG-C026)
    auto wouldFlipNormal = [&](u32 movedV, u32 keepV, Vec3d newPos) -> bool {
        for (u32 ti : verts[movedV].tris) {
            const auto& tr = tris[ti];
            if (!tr.alive) continue;
            if (tr.v[0] == keepV || tr.v[1] == keepV || tr.v[2] == keepV) continue;
            const Vec3d oldA = verts[tr.v[0]].pos;
            const Vec3d oldB = verts[tr.v[1]].pos;
            const Vec3d oldC = verts[tr.v[2]].pos;
            const Vec3d oldN = cross(oldB - oldA, oldC - oldA);
            const Vec3d newA = (tr.v[0] == movedV) ? newPos : oldA;
            const Vec3d newB = (tr.v[1] == movedV) ? newPos : oldB;
            const Vec3d newC = (tr.v[2] == movedV) ? newPos : oldC;
            const Vec3d newN = cross(newB - newA, newC - newA);
            const f64 oldL = length(oldN);
            const f64 newL = length(newN);
            if (newL <= oldL * 1e-4 || newL <= minArea2) return true;
            if (dot(oldN, newN) <= oldL * newL * 0.2) return true;
        }
        return false;
    };

    // Strict topological Link Condition guard so edge collapses never create non-manifold edges or pinched shells (BUG-C014)
    auto violatesLinkCondition = [&](u32 a, u32 b) -> bool {
        u32 sharedTris = 0;
        std::vector<u32> nbsA, nbsB;
        nbsA.reserve(verts[a].tris.size() * 2);
        nbsB.reserve(verts[b].tris.size() * 2);
        for (u32 ti : verts[a].tris) {
            const auto& tr = tris[ti];
            if (!tr.alive) continue;
            if (tr.v[0] == b || tr.v[1] == b || tr.v[2] == b) ++sharedTris;
            for (int k = 0; k < 3; ++k) {
                const u32 v = tr.v[k];
                if (v != a && v != b) nbsA.push_back(v);
            }
        }
        if (sharedTris != 1u && sharedTris != 2u) return true;
        for (u32 ti : verts[b].tris) {
            const auto& tr = tris[ti];
            if (!tr.alive) continue;
            for (int k = 0; k < 3; ++k) {
                const u32 v = tr.v[k];
                if (v != a && v != b) nbsB.push_back(v);
            }
        }
        std::sort(nbsA.begin(), nbsA.end());
        nbsA.erase(std::unique(nbsA.begin(), nbsA.end()), nbsA.end());
        std::sort(nbsB.begin(), nbsB.end());
        nbsB.erase(std::unique(nbsB.begin(), nbsB.end()), nbsB.end());
        if (nbsA.size() <= 2u && nbsB.size() <= 2u) return true; // Prevent collapsing a tetrahedron into double faces

        u32 commonNbs = 0;
        size_t ia = 0, ib = 0;
        while (ia < nbsA.size() && ib < nbsB.size()) {
            if (nbsA[ia] < nbsB[ib]) ++ia;
            else if (nbsB[ib] < nbsA[ia]) ++ib;
            else { ++commonNbs; ++ia; ++ib; }
        }
        if (commonNbs != sharedTris) return true;

        if (sharedTris == 2u) {
            auto isVertOnBoundary = [&](u32 v) -> bool {
                std::vector<u32> edgeNbs;
                edgeNbs.reserve(verts[v].tris.size() * 2);
                for (u32 ti : verts[v].tris) {
                    const auto& tr = tris[ti];
                    if (!tr.alive) continue;
                    for (int k = 0; k < 3; ++k) {
                        if (tr.v[k] != v) edgeNbs.push_back(tr.v[k]);
                    }
                }
                std::sort(edgeNbs.begin(), edgeNbs.end());
                for (size_t i = 0; i < edgeNbs.size(); ) {
                    size_t j = i + 1;
                    while (j < edgeNbs.size() && edgeNbs[j] == edgeNbs[i]) ++j;
                    if ((j - i) == 1u) return true;
                    i = j;
                }
                return false;
            };
            if (isVertOnBoundary(a) && isVertOnBoundary(b)) return true;
        }
        return false;
    };

    // Exact bidirectional model-space surface deviation guard (tracks all original surface samples per live triangle!)
    // Compute in f64 even for tiny requested deviations. No two finite f32 points
    // can be farther apart than the diagonal of the representable position cube.
    const f64 radius = std::min(params.maxDeviation, 4.0 * std::numeric_limits<f32>::max());
    const f64 maxDevSq = radius * radius;
    const f64 strictDevSq = maxDevSq * 0.96;
    struct PendingSampleReassign { u32 triIdx; Vec3f pt; };
    std::vector<PendingSampleReassign> pendingReassign;

    auto exceedsMaxDeviation = [&](u32 a, u32 b, Vec3d newPos) -> bool {
        pendingReassign.clear();
        if (!useMaxDev) return false;
        const Vec3f newPf = newPos.toFloat();
        if (!origBvh.withinDistSq(newPf, strictDevSq)) return true;

        struct RingTri { u32 ti; Vec3f p0, p1, p2; };
        std::vector<RingTri> ring;
        std::vector<u32> affectedTris;
        ring.reserve(verts[a].tris.size() + verts[b].tris.size());
        affectedTris.reserve(verts[a].tris.size() + verts[b].tris.size());

        auto collectAffected = [&](u32 v, u32 other) {
            for (u32 ti : verts[v].tris) {
                const auto& tr = tris[ti];
                if (!tr.alive) continue;
                affectedTris.push_back(ti);
                if (tr.v[0] == other || tr.v[1] == other || tr.v[2] == other) continue;
                const Vec3f p0 = (tr.v[0] == v) ? newPf : verts[tr.v[0]].pos.toFloat();
                const Vec3f p1 = (tr.v[1] == v) ? newPf : verts[tr.v[1]].pos.toFloat();
                const Vec3f p2 = (tr.v[2] == v) ? newPf : verts[tr.v[2]].pos.toFloat();
                ring.push_back({ti, p0, p1, p2});
            }
        };
        collectAffected(a, b);
        collectAffected(b, a);
        if (ring.empty()) return false;
        std::sort(affectedTris.begin(), affectedTris.end());
        affectedTris.erase(std::unique(affectedTris.begin(), affectedTris.end()), affectedTris.end());

        // 1. Forward check: dense barycentric grid (order-4 = 15 points per surviving ring triangle) -> origBvh
        for (const auto& rt : ring) {
            for (int iu = 0; iu <= 4; ++iu) {
                for (int iv = 0; iv <= 4 - iu; ++iv) {
                    const int iw = 4 - iu - iv;
                    if (iu == 4 || iv == 4 || iw == 4) continue; // vertices already checked / unchanged
                    const f32 fu = static_cast<f32>(iu) * 0.25f;
                    const f32 fv = static_cast<f32>(iv) * 0.25f;
                    const f32 fw = static_cast<f32>(iw) * 0.25f;
                    const Vec3f q = rt.p0 * fu + rt.p1 * fv + rt.p2 * fw;
                    if (!origBvh.withinDistSq(q, strictDevSq)) return true;
                }
            }
        }

        // 2. Reverse check: EVERY original sample owned by ANY affected triangle must project within maxDeviation
        //    to at least one surviving triangle in `ring`!
        for (u32 ti : affectedTris) {
            for (const Vec3f& sp : tris[ti].origSamples) {
                f64 bestD2 = std::numeric_limits<f64>::infinity();
                u32 bestTri = ring[0].ti;
                for (const auto& rt : ring) {
                    const Vec3f cp = SurfaceProjector::closestPointOnTri(sp, rt.p0, rt.p1, rt.p2);
                    const f64 d2 = SurfaceProjector::distanceSq(cp, sp);
                    if (d2 < bestD2) { bestD2 = d2; bestTri = rt.ti; }
                }
                if (bestD2 > strictDevSq) return true;
                pendingReassign.push_back({bestTri, sp});
            }
        }
        return false;
    };

    while (liveTris > targetTris && !pq.empty()) {
        const EdgeCandidate cand = pq.top();
        pq.pop();
        const u32 a = cand.a, b = cand.b;
        if (!verts[a].alive || !verts[b].alive) continue;
        if (verts[a].locked && verts[b].locked) continue;
        if (verts[a].version != cand.verA || verts[b].version != cand.verB) continue;
        if (violatesLinkCondition(a, b)) continue;
        if (wouldFlipNormal(a, b, cand.targetPos) || wouldFlipNormal(b, a, cand.targetPos)) continue;
        if (exceedsMaxDeviation(a, b, cand.targetPos)) continue;

        // Collapse b -> a
        const f64 lenAB = length(verts[b].pos - verts[a].pos);
        const f32 tUv = (lenAB > 1e-12) ? static_cast<f32>(std::clamp(length(cand.targetPos - verts[a].pos) / lenAB, 0.0, 1.0)) : 0.5f;
        verts[a].pos = cand.targetPos;
        if (verts[b].locked) {
            verts[a].locked = true;
            verts[a].uv     = verts[b].uv;
        } else if (!verts[a].locked) {
            verts[a].uv = verts[a].uv + (verts[b].uv - verts[a].uv) * tUv;
        }
        verts[a].quadric += verts[b].quadric;
        verts[a].version++;
        verts[b].alive = false;
        if (useMaxDev) {
            for (u32 ti : verts[a].tris) tris[ti].origSamples.clear();
            for (u32 ti : verts[b].tris) tris[ti].origSamples.clear();
            for (const auto& pr : pendingReassign) {
                tris[pr.triIdx].origSamples.push_back(pr.pt);
            }
        }

        // Remap b's triangles to a and remove degenerate triangles
        for (u32 ti : verts[b].tris) {
            auto& tr = tris[ti];
            if (!tr.alive) continue;
            for (int k = 0; k < 3; ++k) if (tr.v[k] == b) tr.v[k] = a;
            if (tr.v[0] == tr.v[1] || tr.v[1] == tr.v[2] || tr.v[2] == tr.v[0]) {
                tr.alive = false;
                if (liveTris > 0) --liveTris;
            } else {
                verts[a].tris.push_back(ti);
            }
        }
        verts[b].tris.clear();

        // Compact & deduplicate verts[a].tris and re-enqueue affected neighbor edges
        std::sort(verts[a].tris.begin(), verts[a].tris.end());
        verts[a].tris.erase(std::unique(verts[a].tris.begin(), verts[a].tris.end()), verts[a].tris.end());
        std::vector<u32> nbs;
        nbs.reserve(verts[a].tris.size() * 2);
        std::vector<u32> cleanT;
        cleanT.reserve(verts[a].tris.size());
        for (u32 ti : verts[a].tris) {
            if (!tris[ti].alive) continue;
            cleanT.push_back(ti);
            for (int k = 0; k < 3; ++k) if (tris[ti].v[k] != a) nbs.push_back(tris[ti].v[k]);
        }
        verts[a].tris = std::move(cleanT);
        std::sort(nbs.begin(), nbs.end());
        nbs.erase(std::unique(nbs.begin(), nbs.end()), nbs.end());
        for (u32 nb : nbs) pushEdge(a, nb);
    }

    // Emit clean CanonicalMesh
    outMesh = CanonicalMesh{};
    outMesh.name           = input.name.empty() ? "Retopo" : (input.name + "_Retopo");
    outMesh.creaseAngleDeg = input.creaseAngleDeg;
    outMesh.hasAuthoredUv  = input.hasAuthoredUv;
    outMesh.localOrigin    = input.localOrigin;
    outMesh.materialPalette = input.materialPalette;

    std::vector<u32> remap(nv, kInvalidU32);
    std::vector<Vec2f> cornerUvs;
    for (const auto& tr : tris) {
        if (!tr.alive) continue;
        u32 idx[3]{};
        for (int k = 0; k < 3; ++k) {
            const u32 lv = tr.v[k];
            if (remap[lv] == kInvalidU32) {
                remap[lv] = static_cast<u32>(outMesh.positions.size());
                outMesh.positions.push_back(verts[lv].pos.toFloat());
            }
            idx[k] = remap[lv];
        }
        if (idx[0] == idx[1] || idx[1] == idx[2] || idx[2] == idx[0]) continue;
        outMesh.indices.push_back(idx[0]);
        outMesh.indices.push_back(idx[1]);
        outMesh.indices.push_back(idx[2]);
        if (hasUvs) {
            cornerUvs.push_back(verts[tr.v[0]].uv);
            cornerUvs.push_back(verts[tr.v[1]].uv);
            cornerUvs.push_back(verts[tr.v[2]].uv);
        }
        if (!outMesh.materialPalette.empty()) outMesh.triMaterialIds.push_back(tr.matSlot);
    }

    if (outMesh.indices.empty()) return false;
    if (params.smoothIterations > 0) {
        if (!useMaxDev) {
            outMesh.computeCreaseNormals(cornerUvs);
            outMesh.recomputeBounds();
            smoothMeshTaubin(outMesh, params.smoothIterations);
            return true;
        }
        // Deviation-bounded post-smoothing: only accept per-vertex Taubin moves that preserve bidirectional maxDeviation!
        const f64 smoothDevSq = maxDevSq * 0.90;
        auto vertMoveOk = [&](u32 lv, Vec3d candPos) -> bool {
            const Vec3f candF = candPos.toFloat();
            if (!origBvh.withinDistSq(candF, smoothDevSq)) return false;
            struct RT { Vec3f p0, p1, p2; };
            std::vector<RT> ring;
            ring.reserve(verts[lv].tris.size());
            for (u32 ti : verts[lv].tris) {
                const auto& tr = tris[ti];
                if (!tr.alive) continue;
                const Vec3f p0 = (tr.v[0] == lv) ? candF : verts[tr.v[0]].pos.toFloat();
                const Vec3f p1 = (tr.v[1] == lv) ? candF : verts[tr.v[1]].pos.toFloat();
                const Vec3f p2 = (tr.v[2] == lv) ? candF : verts[tr.v[2]].pos.toFloat();
                ring.push_back({p0, p1, p2});
                for (int iu = 0; iu <= 6; ++iu) {
                    for (int iv = 0; iv <= 6 - iu; ++iv) {
                        const int iw = 6 - iu - iv;
                        if (iu == 6 || iv == 6 || iw == 6) continue;
                        const Vec3f q = p0 * (iu / 6.0f) + p1 * (iv / 6.0f) + p2 * (iw / 6.0f);
                        if (!origBvh.withinDistSq(q, smoothDevSq)) return false;
                    }
                }
            }
            for (u32 ti : verts[lv].tris) {
                for (const Vec3f& sp : tris[ti].origSamples) {
                    f64 bestD2 = std::numeric_limits<f64>::infinity();
                    for (const auto& rt : ring) {
                        const Vec3f cp = SurfaceProjector::closestPointOnTri(sp, rt.p0, rt.p1, rt.p2);
                        bestD2 = std::min(bestD2, SurfaceProjector::distanceSq(cp, sp));
                    }
                    if (bestD2 > smoothDevSq) return false;
                }
            }
            return true;
        };
        auto doPass = [&](f64 weight) {
            std::vector<Vec3d> targets(nv);
            for (u32 lv = 0; lv < nv; ++lv) {
                if (!verts[lv].alive || verts[lv].locked) { targets[lv] = verts[lv].pos; continue; }
                Vec3d sum{0, 0, 0};
                u32 cnt = 0;
                std::unordered_set<u32> nbs;
                for (u32 ti : verts[lv].tris) {
                    if (!tris[ti].alive) continue;
                    for (int k = 0; k < 3; ++k) if (tris[ti].v[k] != lv && nbs.insert(tris[ti].v[k]).second) {
                        sum = sum + verts[tris[ti].v[k]].pos;
                        ++cnt;
                    }
                }
                targets[lv] = cnt > 0 ? (verts[lv].pos + (sum * (1.0 / static_cast<f64>(cnt)) - verts[lv].pos) * weight) : verts[lv].pos;
            }
            for (u32 lv = 0; lv < nv; ++lv) {
                if (!verts[lv].alive || verts[lv].locked) continue;
                const Vec3d base = verts[lv].pos;
                const Vec3d delta = targets[lv] - base;
                if (dot(delta, delta) < 1e-24) continue;
                for (f64 alpha : {1.0, 0.5, 0.25, 0.1}) {
                    const Vec3d cand = base + delta * alpha;
                    if (vertMoveOk(lv, cand)) { verts[lv].pos = cand; break; }
                }
            }
        };
        for (u32 it = 0; it < params.smoothIterations; ++it) {
            doPass(0.45);
            doPass(-0.47);
        }
        for (u32 lv = 0; lv < nv; ++lv) {
            if (remap[lv] != kInvalidU32) outMesh.positions[remap[lv]] = verts[lv].pos.toFloat();
        }
    }
    outMesh.computeCreaseNormals(cornerUvs);
    outMesh.recomputeBounds();
    return true;
}

bool retopologizeSelectedFaces(const CanonicalMesh& input,
                               std::span<const u32> selectedFaces,
                               const RetopoParams& params,
                               CanonicalMesh& outMesh) {
    if (input.positions.empty() || input.indices.size() < 3 || !allReferencedPositionsFinite(input)) {
        return false;
    }
    if (selectedFaces.empty()) {
        return retopologizeQem(input, params, outMesh);
    }
    const u32 tc = static_cast<u32>(input.indices.size() / 3u);
    std::vector<u8> isSel(tc, 0u);
    u32 selCount = 0;
    for (u32 fi : selectedFaces) {
        if (fi < tc && !isSel[fi]) { isSel[fi] = 1u; ++selCount; }
    }
    if (selCount == 0 || selCount >= tc) {
        return retopologizeQem(input, params, outMesh);
    }

    // Build selected submesh preserving UVs & K.faces material palette
    const bool hasUv   = (input.hasAuthoredUv && input.uvs.size() == input.positions.size());
    const bool hasMats = (input.triMaterialIds.size() == tc);
    CanonicalMesh sub{};
    sub.name           = input.name + "_Sel";
    sub.creaseAngleDeg = input.creaseAngleDeg;
    sub.hasAuthoredUv  = hasUv;
    sub.localOrigin    = input.localOrigin;
    sub.materialPalette = input.materialPalette;
    std::unordered_map<u32, u32> vRemap;
    auto addSubV = [&](u32 srcV) -> u32 {
        auto it = vRemap.find(srcV);
        if (it != vRemap.end()) return it->second;
        const u32 nv = static_cast<u32>(sub.positions.size());
        sub.positions.push_back(input.positions[srcV]);
        if (hasUv) sub.uvs.push_back(input.uvs[srcV]);
        vRemap.emplace(srcV, nv);
        return nv;
    };
    for (u32 t = 0; t < tc; ++t) {
        if (!isSel[t]) continue;
        sub.indices.push_back(addSubV(input.indices[t * 3 + 0]));
        sub.indices.push_back(addSubV(input.indices[t * 3 + 1]));
        sub.indices.push_back(addSubV(input.indices[t * 3 + 2]));
        if (hasMats) sub.triMaterialIds.push_back(input.triMaterialIds[t]);
    }
    sub.recomputeBounds();

    // Simplify selected submesh with lockBoundaryVertices=true so perimeter seam vertices stay bit-identical!
    RetopoParams subP = params;
    subP.preserveBoundary     = true;
    subP.lockBoundaryVertices = true;
    CanonicalMesh simplifiedSub{};
    if (!retopologizeQem(sub, subP, simplifiedSub) || simplifiedSub.indices.empty()) {
        return false;
    }

    // Recombine untouched faces + simplified selected faces cleanly into outMesh
    outMesh = CanonicalMesh{};
    outMesh.name            = input.name;
    outMesh.creaseAngleDeg  = input.creaseAngleDeg;
    outMesh.hasAuthoredUv   = hasUv;
    outMesh.localOrigin     = input.localOrigin;
    outMesh.materialPalette = input.materialPalette;

    std::vector<Vec2f> cornerUvs;
    auto appendTri = [&](Vec3f a, Vec3f b, Vec3f c, Vec2f uva, Vec2f uvb, Vec2f uvc, u32 matSlot) {
        const u32 base = static_cast<u32>(outMesh.positions.size());
        outMesh.positions.push_back(a); outMesh.positions.push_back(b); outMesh.positions.push_back(c);
        outMesh.indices.push_back(base); outMesh.indices.push_back(base + 1); outMesh.indices.push_back(base + 2);
        if (hasUv) { cornerUvs.push_back(uva); cornerUvs.push_back(uvb); cornerUvs.push_back(uvc); }
        if (hasMats) outMesh.triMaterialIds.push_back(matSlot);
    };
    for (u32 t = 0; t < tc; ++t) {
        if (isSel[t]) continue;
        const u32 i0 = input.indices[t * 3 + 0], i1 = input.indices[t * 3 + 1], i2 = input.indices[t * 3 + 2];
        appendTri(input.positions[i0], input.positions[i1], input.positions[i2],
                  hasUv ? input.uvs[i0] : Vec2f{}, hasUv ? input.uvs[i1] : Vec2f{}, hasUv ? input.uvs[i2] : Vec2f{},
                  hasMats ? input.triMaterialIds[t] : 0u);
    }
    const bool subUv   = (simplifiedSub.hasAuthoredUv && simplifiedSub.uvs.size() == simplifiedSub.positions.size());
    const bool subMats = (simplifiedSub.triMaterialIds.size() == simplifiedSub.indices.size() / 3u);
    for (size_t t = 0; t < simplifiedSub.indices.size() / 3u; ++t) {
        const u32 i0 = simplifiedSub.indices[t * 3 + 0], i1 = simplifiedSub.indices[t * 3 + 1], i2 = simplifiedSub.indices[t * 3 + 2];
        appendTri(simplifiedSub.positions[i0], simplifiedSub.positions[i1], simplifiedSub.positions[i2],
                  subUv ? simplifiedSub.uvs[i0] : Vec2f{}, subUv ? simplifiedSub.uvs[i1] : Vec2f{}, subUv ? simplifiedSub.uvs[i2] : Vec2f{},
                  subMats ? simplifiedSub.triMaterialIds[t] : 0u);
    }

    if (hasUv) outMesh.computeCreaseNormals(cornerUvs);
    else       outMesh.computeCreaseNormals();
    outMesh.recomputeBounds();
    return !outMesh.indices.empty();
}

// =============================================================================
// 2. Isotropic Remeshing with BVH Surface Reprojection
// =============================================================================

bool isotropicRemesh(const CanonicalMesh& input,
                     f32 targetEdgeLength,
                     u32 iterations,
                     bool preserveHardEdges,
                     CanonicalMesh& outMesh) {
    if (input.indices.size() < 3 || !std::isfinite(targetEdgeLength) || !allReferencedPositionsFinite(input)) {
        return false;
    }

    SurfaceProjector projector;
    projector.build(input);

    // Start from welded logical positions
    const auto initTopo = mesh_edit::LogicalMeshTopology::build(input);
    std::vector<Vec3f> pos = initTopo.logicalPositions;
    std::vector<std::array<u32, 3>> tris;
    const size_t origTc = input.indices.size() / 3;
    tris.reserve(origTc);
    for (size_t t = 0; t < origTc; ++t) {
        const u32 a = initTopo.vertToLogical[input.indices[t * 3 + 0]];
        const u32 b = initTopo.vertToLogical[input.indices[t * 3 + 1]];
        const u32 c = initTopo.vertToLogical[input.indices[t * 3 + 2]];
        if (a != b && b != c && c != a) tris.push_back({a, b, c});
    }
    if (tris.empty()) return false;

    // Auto target edge length from mean edge length if <= 0
    f32 L = targetEdgeLength;
    if (L <= 1e-5f) {
        f64 sumL = 0.0;
        for (const auto& t : tris) {
            sumL += length(pos[t[1]] - pos[t[0]]) + length(pos[t[2]] - pos[t[1]]) + length(pos[t[0]] - pos[t[2]]);
        }
        L = static_cast<f32>(sumL / static_cast<f64>(tris.size() * 3));
    }
    if (!std::isfinite(L) || L <= 1e-9f) return false;
    const f32 highL = L * (4.0f / 3.0f);
    const f32 cosCrease = std::cos(static_cast<f32>(input.creaseAngleDeg) * (kPiF / 180.0f));
    const u32 iters = std::clamp(iterations, 1u, 8u);

    for (u32 iter = 0; iter < iters; ++iter) {
        // 1. Split edges longer than 4/3 * L via midpoint subdivision (with cap against runaway)
        if (tris.size() < 60000) {
            std::unordered_map<mesh_edit::EdgeKey, u32, mesh_edit::EdgeKeyHash> splitMid;
            std::vector<std::array<u32, 3>> nextTris;
            nextTris.reserve(tris.size() * 2);

            auto getSplit = [&](u32 u, u32 v) -> u32 {
                if (length(pos[v] - pos[u]) <= highL) return kInvalidU32;
                const auto ek = mesh_edit::EdgeKey::make(u, v);
                auto it = splitMid.find(ek);
                if (it != splitMid.end()) return it->second;
                const u32 nv = static_cast<u32>(pos.size());
                pos.push_back(projector.project((pos[u] + pos[v]) * 0.5f));
                splitMid.emplace(ek, nv);
                return nv;
            };

            for (const auto& t : tris) {
                const u32 m01 = getSplit(t[0], t[1]);
                const u32 m12 = getSplit(t[1], t[2]);
                const u32 m20 = getSplit(t[2], t[0]);
                const int cnt = (m01 != kInvalidU32) + (m12 != kInvalidU32) + (m20 != kInvalidU32);
                if (cnt == 0) {
                    nextTris.push_back(t);
                } else if (cnt == 3) {
                    nextTris.push_back({t[0], m01, m20});
                    nextTris.push_back({m01, t[1], m12});
                    nextTris.push_back({m20, m12, t[2]});
                    nextTris.push_back({m01, m12, m20});
                } else if (cnt == 1) {
                    if (m01 != kInvalidU32) { nextTris.push_back({t[0], m01, t[2]}); nextTris.push_back({m01, t[1], t[2]}); }
                    else if (m12 != kInvalidU32) { nextTris.push_back({t[0], t[1], m12}); nextTris.push_back({t[0], m12, t[2]}); }
                    else { nextTris.push_back({t[0], t[1], m20}); nextTris.push_back({m20, t[1], t[2]}); }
                } else {
                    // 2 split edges -> 3 clean triangles
                    if (m01 == kInvalidU32) {
                        nextTris.push_back({t[2], m20, m12});
                        nextTris.push_back({t[0], t[1], m12});
                        nextTris.push_back({t[0], m12, m20});
                    } else if (m12 == kInvalidU32) {
                        nextTris.push_back({t[0], m01, m20});
                        nextTris.push_back({m01, t[1], t[2]});
                        nextTris.push_back({m01, t[2], m20});
                    } else {
                        nextTris.push_back({t[1], m12, m01});
                        nextTris.push_back({t[2], t[0], m01});
                        nextTris.push_back({t[2], m01, m12});
                    }
                }
            }
            tris = std::move(nextTris);
        }

        // 2. Tangential Laplacian relaxation + BVH reprojection (locking boundary & hard-crease vertices!)
        const size_t vc = pos.size();
        std::vector<Vec3f> avgNb(vc, {0.0f, 0.0f, 0.0f});
        std::vector<u32>   cntNb(vc, 0u);
        std::vector<Vec3f> vNorm(vc, {0.0f, 0.0f, 0.0f});
        std::vector<u8>    pinned(vc, 0u);

        std::unordered_map<mesh_edit::EdgeKey, std::vector<Vec3f>, mesh_edit::EdgeKeyHash> edgeNormals;
        for (const auto& t : tris) {
            const Vec3f fn = normalize(cross(pos[t[1]] - pos[t[0]], pos[t[2]] - pos[t[0]]));
            vNorm[t[0]] = vNorm[t[0]] + fn;
            vNorm[t[1]] = vNorm[t[1]] + fn;
            vNorm[t[2]] = vNorm[t[2]] + fn;
            for (int e = 0; e < 3; ++e) {
                const u32 a = t[e], b = t[(e + 1) % 3];
                avgNb[a] = avgNb[a] + pos[b]; cntNb[a]++;
                avgNb[b] = avgNb[b] + pos[a]; cntNb[b]++;
                edgeNormals[mesh_edit::EdgeKey::make(a, b)].push_back(fn);
            }
        }
        for (const auto& [ek, fns] : edgeNormals) {
            if (fns.size() == 1 || (preserveHardEdges && fns.size() >= 2 && dot(fns[0], fns[1]) < cosCrease)) {
                pinned[ek.a] = 1u;
                pinned[ek.b] = 1u;
            }
        }

        std::vector<Vec3f> nextPos = pos;
        for (size_t v = 0; v < vc; ++v) {
            if (pinned[v] || cntNb[v] == 0) continue;
            const Vec3f q = avgNb[v] * (1.0f / static_cast<f32>(cntNb[v]));
            const Vec3f n = normalize(vNorm[v]);
            const Vec3f diff = q - pos[v];
            // Project relaxation step onto tangent plane, then reproject onto exact reference surface!
            const Vec3f tang = diff - n * dot(diff, n);
            nextPos[v] = projector.project(pos[v] + tang * 0.5f);
        }
        pos = std::move(nextPos);
    }

    outMesh = CanonicalMesh{};
    outMesh.name           = input.name.empty() ? "Remesh" : (input.name + "_Remesh");
    outMesh.creaseAngleDeg = input.creaseAngleDeg;
    outMesh.localOrigin    = input.localOrigin;
    outMesh.positions      = std::move(pos);
    outMesh.indices.reserve(tris.size() * 3);
    for (const auto& t : tris) {
        outMesh.indices.push_back(t[0]);
        outMesh.indices.push_back(t[1]);
        outMesh.indices.push_back(t[2]);
    }
    outMesh.computeCreaseNormals();
    outMesh.recomputeBounds();
    return !outMesh.indices.empty();
}

// =============================================================================
// 3. 1-to-4 Subdivision (Flat CAD or Smooth Loop)
// =============================================================================

bool subdivideMesh(const CanonicalMesh& input,
                   u32 levels,
                   bool smoothLoop,
                   CanonicalMesh& outMesh) {
    if (input.positions.empty() || input.indices.size() < 3 ||
        !std::isfinite(input.creaseAngleDeg) || !allReferencedPositionsFinite(input)) {
        return false;
    }
    CanonicalMesh cur = input;
    const u32 lvls = std::clamp(levels, 1u, 3u);

    for (u32 lv = 0; lv < lvls; ++lv) {
        const auto topo = mesh_edit::LogicalMeshTopology::build(cur);
        const u32 nv = topo.logicalVertexCount();
        const size_t tc = cur.indices.size() / 3;
        const bool hasUvs = (cur.uvs.size() == cur.positions.size());

        std::vector<Vec3f> newPos = topo.logicalPositions;

        // Edge adjacency for Loop rules (opposite vertices)
        struct EdgeAdj {
            u32 opp[2]   = {kInvalidU32, kInvalidU32};
            u32 count    = 0;
            u32 midVert  = kInvalidU32;
            bool crease  = false;
        };
        std::unordered_map<mesh_edit::EdgeKey, EdgeAdj, mesh_edit::EdgeKeyHash> edgeMap;
        std::vector<Vec3f> triNorm(tc);
        for (size_t t = 0; t < tc; ++t) {
            const u32 a = topo.vertToLogical[cur.indices[t * 3 + 0]];
            const u32 b = topo.vertToLogical[cur.indices[t * 3 + 1]];
            const u32 c = topo.vertToLogical[cur.indices[t * 3 + 2]];
            triNorm[t] = normalize(cross(topo.logicalPositions[b] - topo.logicalPositions[a],
                                         topo.logicalPositions[c] - topo.logicalPositions[a]));
            const u32 vs[3] = {a, b, c};
            for (int e = 0; e < 3; ++e) {
                auto& ea = edgeMap[mesh_edit::EdgeKey::make(vs[e], vs[(e + 1) % 3])];
                if (ea.count < 2) ea.opp[ea.count] = vs[(e + 2) % 3];
                ea.count++;
            }
        }

        const f32 cosCrease = std::cos(static_cast<f32>(cur.creaseAngleDeg) * (kPiF / 180.0f));
        for (size_t ei = 0; ei < topo.uniqueEdges.size(); ++ei) {
            auto& ea = edgeMap[topo.uniqueEdges[ei]];
            const auto& inc = topo.edgeIncidentTris[ei];
            if (inc.size() == 1 || (inc.size() == 2 && dot(triNorm[inc[0]], triNorm[inc[1]]) < cosCrease)) {
                ea.crease = true;
            }
        }

        // Loop even-vertex update
        if (smoothLoop) {
            std::vector<std::vector<u32>> nbs(nv);
            std::vector<std::vector<u32>> creaseNbs(nv);
            for (const auto& [ek, ea] : edgeMap) {
                nbs[ek.a].push_back(ek.b); nbs[ek.b].push_back(ek.a);
                if (ea.crease) { creaseNbs[ek.a].push_back(ek.b); creaseNbs[ek.b].push_back(ek.a); }
            }
            for (u32 v = 0; v < nv; ++v) {
                if (creaseNbs[v].size() == 2) {
                    newPos[v] = topo.logicalPositions[v] * 0.75f +
                                (topo.logicalPositions[creaseNbs[v][0]] + topo.logicalPositions[creaseNbs[v][1]]) * 0.125f;
                } else if (creaseNbs[v].empty() && nbs[v].size() >= 3) {
                    const u32 k = static_cast<u32>(nbs[v].size());
                    const f32 beta = (k == 3) ? (3.0f / 16.0f) : (3.0f / (8.0f * static_cast<f32>(k)));
                    Vec3f sum{0.0f, 0.0f, 0.0f};
                    for (u32 nb : nbs[v]) sum = sum + topo.logicalPositions[nb];
                    newPos[v] = topo.logicalPositions[v] * (1.0f - static_cast<f32>(k) * beta) + sum * beta;
                }
            }
        }

        // Create odd edge vertices
        for (auto& [ek, ea] : edgeMap) {
            Vec3f mp = (topo.logicalPositions[ek.a] + topo.logicalPositions[ek.b]) * 0.5f;
            if (smoothLoop && !ea.crease && ea.count == 2 && ea.opp[0] != kInvalidU32 && ea.opp[1] != kInvalidU32) {
                mp = (topo.logicalPositions[ek.a] + topo.logicalPositions[ek.b]) * (3.0f / 8.0f) +
                     (topo.logicalPositions[ea.opp[0]] + topo.logicalPositions[ea.opp[1]]) * (1.0f / 8.0f);
            }
            ea.midVert = static_cast<u32>(newPos.size());
            newPos.push_back(mp);
        }

        CanonicalMesh next{};
        next.name            = cur.name;
        next.creaseAngleDeg  = cur.creaseAngleDeg;
        next.hasAuthoredUv   = cur.hasAuthoredUv;
        next.localOrigin     = cur.localOrigin;
        next.materialPalette = cur.materialPalette;
        next.positions       = std::move(newPos);
        next.indices.reserve(tc * 12);
        std::vector<Vec2f> cornerUvs;
        if (hasUvs) cornerUvs.reserve(tc * 12);
        if (!cur.triMaterialIds.empty()) next.triMaterialIds.reserve(tc * 4);

        for (size_t t = 0; t < tc; ++t) {
            const u32 ia = cur.indices[t * 3 + 0];
            const u32 ib = cur.indices[t * 3 + 1];
            const u32 ic = cur.indices[t * 3 + 2];
            const u32 a = topo.vertToLogical[ia];
            const u32 b = topo.vertToLogical[ib];
            const u32 c = topo.vertToLogical[ic];
            const u32 mab = edgeMap[mesh_edit::EdgeKey::make(a, b)].midVert;
            const u32 mbc = edgeMap[mesh_edit::EdgeKey::make(b, c)].midVert;
            const u32 mca = edgeMap[mesh_edit::EdgeKey::make(c, a)].midVert;
            const u32 mSlot = (t < cur.triMaterialIds.size()) ? cur.triMaterialIds[t] : 0u;

            const Vec2f uvA  = hasUvs ? cur.uvs[ia] : Vec2f{0.0f, 0.0f};
            const Vec2f uvB  = hasUvs ? cur.uvs[ib] : Vec2f{0.0f, 0.0f};
            const Vec2f uvC  = hasUvs ? cur.uvs[ic] : Vec2f{0.0f, 0.0f};
            const Vec2f uvAB = (uvA + uvB) * 0.5f;
            const Vec2f uvBC = (uvB + uvC) * 0.5f;
            const Vec2f uvCA = (uvC + uvA) * 0.5f;
            const Vec2f subUv[4][3] = {
                {uvA,  uvAB, uvCA},
                {uvAB, uvB,  uvBC},
                {uvCA, uvBC, uvC},
                {uvAB, uvBC, uvCA}
            };

            const u32 sub[4][3] = {{a, mab, mca}, {mab, b, mbc}, {mca, mbc, c}, {mab, mbc, mca}};
            for (int k = 0; k < 4; ++k) {
                next.indices.push_back(sub[k][0]);
                next.indices.push_back(sub[k][1]);
                next.indices.push_back(sub[k][2]);
                if (hasUvs) {
                    cornerUvs.push_back(subUv[k][0]);
                    cornerUvs.push_back(subUv[k][1]);
                    cornerUvs.push_back(subUv[k][2]);
                }
                if (!cur.triMaterialIds.empty()) next.triMaterialIds.push_back(mSlot);
            }
        }
        next.computeCreaseNormals(cornerUvs);
        next.recomputeBounds();
        cur = std::move(next);
    }

    outMesh = std::move(cur);
    return true;
}

// =============================================================================
// 4. Taubin Volume-Preserving Smooth
// =============================================================================

bool smoothMeshTaubin(CanonicalMesh& mesh,
                      u32 iterations,
                      f32 lambda,
                      f32 mu,
                      bool preserveBoundary) {
    if (mesh.positions.empty() || mesh.indices.size() < 3 ||
        !std::isfinite(lambda) || !std::isfinite(mu) ||
        !allReferencedPositionsFinite(mesh)) {
        return false;
    }
    const auto topo = mesh_edit::LogicalMeshTopology::build(mesh);
    const u32 nv = topo.logicalVertexCount();

    std::vector<std::vector<u32>> nbs(nv);
    std::vector<u8> isBound(nv, 0u);
    for (size_t ei = 0; ei < topo.uniqueEdges.size(); ++ei) {
        const auto& e = topo.uniqueEdges[ei];
        nbs[e.a].push_back(e.b);
        nbs[e.b].push_back(e.a);
        if (preserveBoundary && topo.edgeIncidentTris[ei].size() == 1) {
            isBound[e.a] = 1u;
            isBound[e.b] = 1u;
        }
    }

    std::vector<Vec3f> pos = topo.logicalPositions;
    std::vector<Vec3f> tmp(nv);

    auto laplacianPass = [&](f32 factor) {
        for (u32 v = 0; v < nv; ++v) {
            if (isBound[v] || nbs[v].empty()) { tmp[v] = pos[v]; continue; }
            Vec3f sum{0.0f, 0.0f, 0.0f};
            for (u32 nb : nbs[v]) sum = sum + pos[nb];
            const Vec3f avg = sum * (1.0f / static_cast<f32>(nbs[v].size()));
            tmp[v] = pos[v] + (avg - pos[v]) * factor;
        }
        pos.swap(tmp);
    };

    for (u32 i = 0; i < iterations; ++i) {
        laplacianPass(lambda);
        laplacianPass(mu);
    }

    // Write smoothed logical positions back to all shading aliases (preserving UVs & K.faces!)
    for (u32 v = 0; v < nv; ++v) {
        for (u32 alias : topo.logicalToAliases[v]) {
            mesh.positions[alias] = pos[v];
        }
    }
    mesh_edit::recomputeCreaseNormalsPreservingUvs(mesh);
    return true;
}

// =============================================================================
// 5. Polygon Line Cut / Plane Slice
// =============================================================================

PlaneSliceResult sliceMeshWithPlane(const CanonicalMesh& input,
                                    Vec3f planePoint,
                                    Vec3f planeNormal,
                                    bool discardNegativeHalf,
                                    bool capCut,
                                    CanonicalMesh& outMesh,
                                    std::vector<i32>* outSourceFaces) {
    if (outSourceFaces) outSourceFaces->clear();
    if (input.indices.size() < 3 || !isFiniteVec3f(planePoint) || !isFiniteVec3f(planeNormal) ||
        length(planeNormal) <= 1e-12f || !allReferencedPositionsFinite(input)) {
        return PlaneSliceResult::Failed;
    }
    const Vec3f n = normalize(planeNormal);
    const f32 scale = (std::isfinite(input.sphere.r) && input.sphere.r > 0.0f) ? input.sphere.r : 1.0f;
    const f32 eps = std::max(scale * 1e-5f, 1e-9f);
    const f64 sAreaEps = static_cast<f64>(scale) * static_cast<f64>(scale) * 1e-7;
    const f32 areaEps2 = static_cast<f32>(std::max(1e-34, sAreaEps * sAreaEps));
    // Use the same tolerance as clipSide. A plane touching the retained
    // surface must not reconstruct its triangles, append "_Cut" or cap it twice.
    bool negative = false, positive = false;
    for (const u32 vi : input.indices) {
        const f32 distance = dot(input.positions[vi] - planePoint, n);
        negative |= distance < -eps;
        positive |= distance > eps;
        if (negative && (discardNegativeHalf || positive)) break;
    }
    if (!negative || (!discardNegativeHalf && !positive)) return PlaneSliceResult::Unchanged;
    const bool hasUvs = (input.uvs.size() == input.positions.size());

    outMesh = CanonicalMesh{};
    outMesh.name            = input.name.empty() ? "Sliced" : (input.name + "_Cut");
    outMesh.creaseAngleDeg  = input.creaseAngleDeg;
    outMesh.hasAuthoredUv   = input.hasAuthoredUv;
    outMesh.localOrigin     = input.localOrigin;
    outMesh.materialPalette = input.materialPalette;

    std::vector<Vec2f> cornerUvs;
    struct CutSeg { Vec3f a, b; i32 srcFace = -1; u32 mSlot = 0u; };
    std::vector<CutSeg> cutSegments;

    auto emitTri = [&](Vec3f a, Vec3f b, Vec3f c, Vec2f uva, Vec2f uvb, Vec2f uvc, u32 mSlot, i32 srcFace) {
        const Vec3f cr = cross(b - a, c - a);
        if (dot(cr, cr) < areaEps2) return;
        const u32 base = static_cast<u32>(outMesh.positions.size());
        outMesh.positions.push_back(a);
        outMesh.positions.push_back(b);
        outMesh.positions.push_back(c);
        outMesh.indices.push_back(base + 0);
        outMesh.indices.push_back(base + 1);
        outMesh.indices.push_back(base + 2);
        if (hasUvs) {
            cornerUvs.push_back(uva);
            cornerUvs.push_back(uvb);
            cornerUvs.push_back(uvc);
        }
        if (!outMesh.materialPalette.empty()) outMesh.triMaterialIds.push_back(mSlot);
        if (outSourceFaces) outSourceFaces->push_back(srcFace);
    };

    struct VData { Vec3f p; Vec2f uv; };
    // Canonical symmetric edge-plane intersection in f64 so adjacent triangles sharing an edge
    // produce BITWISE-IDENTICAL Vec3f intersection positions regardless of traversal direction!
    auto canonEdgeIntersect = [](const VData& va, f32 da, const VData& vb, f32 db) -> VData {
        auto lessP = [](Vec3f x, Vec3f y) {
            if (x.x != y.x) return x.x < y.x;
            if (x.y != y.y) return x.y < y.y;
            return x.z < y.z;
        };
        const VData& p0 = lessP(va.p, vb.p) ? va : vb;
        const VData& p1 = lessP(va.p, vb.p) ? vb : va;
        const f64 d0    = lessP(va.p, vb.p) ? static_cast<f64>(da) : static_cast<f64>(db);
        const f64 d1    = lessP(va.p, vb.p) ? static_cast<f64>(db) : static_cast<f64>(da);
        const f64 denom = d0 - d1;
        const f64 t     = (std::abs(denom) > 1e-18) ? std::clamp(d0 / denom, 0.0, 1.0) : 0.5;
        const Vec3d posD{
            static_cast<f64>(p0.p.x) + (static_cast<f64>(p1.p.x) - static_cast<f64>(p0.p.x)) * t,
            static_cast<f64>(p0.p.y) + (static_cast<f64>(p1.p.y) - static_cast<f64>(p0.p.y)) * t,
            static_cast<f64>(p0.p.z) + (static_cast<f64>(p1.p.z) - static_cast<f64>(p0.p.z)) * t
        };
        const Vec2f uv{
            static_cast<f32>(static_cast<f64>(p0.uv.x) + (static_cast<f64>(p1.uv.x) - static_cast<f64>(p0.uv.x)) * t),
            static_cast<f32>(static_cast<f64>(p0.uv.y) + (static_cast<f64>(p1.uv.y) - static_cast<f64>(p0.uv.y)) * t)
        };
        return {posD.toFloat(), uv};
    };

    auto clipSide = [&](const VData v[3], const f32 d[3], f32 sign, std::vector<VData>& poly, Vec3f& segA, Vec3f& segB, bool& hasSeg) {
        poly.clear();
        std::vector<u8> onPlane;
        onPlane.reserve(4);
        bool hasStrictPos = false;
        for (int i = 0; i < 3; ++i) {
            const int j = (i + 1) % 3;
            const f32 di = d[i] * sign;
            const f32 dj = d[j] * sign;
            if (di > eps) hasStrictPos = true;
            if (di >= -eps) {
                poly.push_back(v[i]);
                onPlane.push_back(di <= eps ? 1u : 0u);
            }
            if ((di > eps && dj < -eps) || (di < -eps && dj > eps)) {
                poly.push_back(canonEdgeIntersect(v[i], d[i], v[j], d[j]));
                onPlane.push_back(1u);
            }
        }
        hasSeg = false;
        if (hasStrictPos && poly.size() >= 3) {
            const size_t m = poly.size();
            for (size_t k = 0; k < m; ++k) {
                const size_t nk = (k + 1) % m;
                if (onPlane[k] && onPlane[nk] && length(poly[nk].p - poly[k].p) > eps * 0.5f) {
                    segA = poly[k].p;
                    segB = poly[nk].p;
                    hasSeg = true;
                    break;
                }
            }
        }
    };

    const size_t tc = input.indices.size() / 3;
    std::vector<VData> polyPos, polyNeg;
    for (size_t t = 0; t < tc; ++t) {
        const u32 i0 = input.indices[t * 3 + 0];
        const u32 i1 = input.indices[t * 3 + 1];
        const u32 i2 = input.indices[t * 3 + 2];
        const u32 mSlot = (t < input.triMaterialIds.size()) ? input.triMaterialIds[t] : 0u;
        const VData v[3] = {
            {input.positions[i0], hasUvs ? input.uvs[i0] : Vec2f{}},
            {input.positions[i1], hasUvs ? input.uvs[i1] : Vec2f{}},
            {input.positions[i2], hasUvs ? input.uvs[i2] : Vec2f{}},
        };
        const f32 d[3] = {dot(v[0].p - planePoint, n), dot(v[1].p - planePoint, n), dot(v[2].p - planePoint, n)};

        Vec3f sA{}, sB{};
        bool hasSeg = false;
        clipSide(v, d, +1.0f, polyPos, sA, sB, hasSeg);
        if (hasSeg && discardNegativeHalf && capCut) cutSegments.push_back({sA, sB, static_cast<i32>(t), mSlot});

        for (size_t k = 1; k + 1 < polyPos.size(); ++k) {
            emitTri(polyPos[0].p, polyPos[k].p, polyPos[k + 1].p, polyPos[0].uv, polyPos[k].uv, polyPos[k + 1].uv, mSlot, static_cast<i32>(t));
        }
        if (!discardNegativeHalf) {
            Vec3f dummyA{}, dummyB{};
            bool dummyHas = false;
            clipSide(v, d, -1.0f, polyNeg, dummyA, dummyB, dummyHas);
            for (size_t k = 1; k + 1 < polyNeg.size(); ++k) {
                emitTri(polyNeg[0].p, polyNeg[k].p, polyNeg[k + 1].p, polyNeg[0].uv, polyNeg[k].uv, polyNeg[k + 1].uv, mSlot, static_cast<i32>(t));
            }
        }
    }

    // Optional watertight cross-section cap when discarding negative half (reuses exact clipped 3D seam positions!)
    if (discardNegativeHalf && capCut && cutSegments.size() >= 3) {
        const Vec3f ref = (std::abs(n.y) < 0.9f) ? Vec3f{0.0f, 1.0f, 0.0f} : Vec3f{1.0f, 0.0f, 0.0f};
        const Vec3f uAx = normalize(cross(ref, n));
        const Vec3f vAx = normalize(cross(n, uAx));

        // Chain cut segments into closed 3D loops keeping the exact clipped Vec3f endpoints
        std::vector<u8> used(cutSegments.size(), 0u);
        std::vector<std::vector<Vec2d>> loops2D;
        std::vector<Vec3f> allCap3D;
        std::vector<std::pair<i32, u32>> allCapMeta;
        for (size_t i = 0; i < cutSegments.size(); ++i) {
            if (used[i]) continue;
            used[i] = 1u;
            const std::pair<i32, u32> initMeta{cutSegments[i].srcFace, cutSegments[i].mSlot};
            std::vector<Vec3f> chain{cutSegments[i].a, cutSegments[i].b};
            std::vector<std::pair<i32, u32>> chainMeta{initMeta, initMeta};
            bool extended = true;
            while (extended) {
                extended = false;
                for (size_t j = 0; j < cutSegments.size(); ++j) {
                    if (used[j]) continue;
                    const std::pair<i32, u32> segMeta{cutSegments[j].srcFace, cutSegments[j].mSlot};
                    if (length(cutSegments[j].a - chain.back()) < eps * 10.0f) {
                        chain.push_back(cutSegments[j].b);
                        chainMeta.push_back(segMeta);
                        used[j] = 1u; extended = true; break;
                    } else if (length(cutSegments[j].b - chain.back()) < eps * 10.0f) {
                        chain.push_back(cutSegments[j].a);
                        chainMeta.push_back(segMeta);
                        used[j] = 1u; extended = true; break;
                    }
                }
            }
            if (chain.size() >= 4 && length(chain.back() - chain.front()) < eps * 10.0f) {
                chain.pop_back();
                chainMeta.pop_back();
            }
            if (chain.size() >= 3) {
                std::vector<Vec2d> lp;
                lp.reserve(chain.size());
                for (const Vec3f& p : chain) {
                    const Vec3f rel = p - planePoint;
                    lp.push_back({dot(rel, uAx), dot(rel, vAx)});
                }
                // Ensure outer loop is CCW in (uAx, vAx) for ear-clipping while keeping 1:1 correspondence with chain
                f64 area2 = 0.0;
                for (size_t k = 0; k < lp.size(); ++k) {
                    const auto& a = lp[k];
                    const auto& b = lp[(k + 1) % lp.size()];
                    area2 += a.x * b.y - b.x * a.y;
                }
                if (area2 < 0.0) {
                    std::reverse(lp.begin(), lp.end());
                    std::reverse(chain.begin(), chain.end());
                    std::reverse(chainMeta.begin(), chainMeta.end());
                }
                for (const Vec3f& p : chain) allCap3D.push_back(p);
                for (const auto& md : chainMeta) allCapMeta.push_back(md);
                loops2D.push_back(std::move(lp));
            }
        }

        std::vector<Vec2d> capV;
        std::vector<u32>   capT;
        std::vector<u32>   capOrigIdx;
        if (triangulatePolygons2D(loops2D, capV, capT, nullptr, &capOrigIdx)) {
            auto mapOrig = [&](u32 idx) -> u32 {
                return (idx < capOrigIdx.size()) ? capOrigIdx[idx] : idx;
            };
            auto mapCapPt = [&](u32 idx) -> Vec3f {
                const u32 orig = mapOrig(idx);
                if (orig < allCap3D.size()) return allCap3D[orig];
                const Vec2d q = capV[idx];
                return planePoint + uAx * static_cast<f32>(q.x) + vAx * static_cast<f32>(q.y);
            };
            // Cap normal faces -n (outward from the positive half!)
            for (size_t t = 0; t + 2 < capT.size(); t += 3) {
                const u32 ia = capT[t + 0], ib = capT[t + 2], ic = capT[t + 1];
                const u32 oa = mapOrig(ia), ob = mapOrig(ib), oc = mapOrig(ic);
                std::pair<i32, u32> triMeta{-1, u32{0u}};
                if (oa < allCapMeta.size()) triMeta = allCapMeta[oa];
                else if (ob < allCapMeta.size()) triMeta = allCapMeta[ob];
                else if (oc < allCapMeta.size()) triMeta = allCapMeta[oc];
                else if (!allCapMeta.empty()) triMeta = allCapMeta.front();
                emitTri(mapCapPt(ia), mapCapPt(ib), mapCapPt(ic),
                        capV[ia].toFloat(), capV[ib].toFloat(), capV[ic].toFloat(), triMeta.second, triMeta.first);
            }
        }
    }

    if (outMesh.indices.empty()) return PlaneSliceResult::Failed;
    outMesh.computeCreaseNormals(cornerUvs);
    outMesh.recomputeBounds();
    return PlaneSliceResult::Sliced;
}

} // namespace frame::cad
