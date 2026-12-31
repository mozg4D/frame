// Shared C++23 Unite kernel compiled into both Frame.exe and the embedded WASM core.
// Prepare polygon soup for directional solid rasterization, sparse volume filtering,
// adaptive contouring, and region/QEM contour refinement.
#include "geometry/unite_kernel.hpp"
#include "core/expansion_budget.hpp"
#include <bit>
#include "geometry/triangle_rings.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <numeric>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace frame::unite_kernel {

namespace unite_mdc {
struct HermiteState;
}

namespace {

constexpr U none = ~U(0);
constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kNan = std::numeric_limits<double>::quiet_NaN();

struct D { double x, y, z; };
struct F { U v[3]; };

static inline D val(V a) { return {a.x, a.y, a.z}; }
static inline D sub(D a, D b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static inline D cross(D a, D b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static inline double dot(D a, D b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline double at(D a, int k) { return k == 0 ? a.x : (k == 1 ? a.y : a.z); }
static inline U bits(float x) { U b; std::memcpy(&b, &x, 4); return x == 0.0f ? 0u : b; }
static inline U64 mix(U64 v) {
    v ^= v >> 30; v *= 0xbf58476d1ce4e5b9ULL;
    v ^= v >> 27; v *= 0x94d049bb133111ebULL;
    return v ^ (v >> 31);
}
static inline size_t capacity(size_t n) { size_t s = 16; while (s < n) s *= 2; return s; }
static inline U64 hash3(U a, U b, U c) { return mix((U64(a) << 32) | b) ^ mix(c); }

struct Vertices {
    std::vector<V> points;
    std::vector<U> slots;
    explicit Vertices(size_t guess) : slots(capacity(guess * 2), none) { points.reserve(guess); }
    static U64 hash(V p) { return hash3(bits(p.x), bits(p.y), bits(p.z)); }
    U insert(V p) {
        if (slots.empty() || points.size() * 4 >= slots.size() * 3) {
            slots.assign(slots.empty() ? capacity(2 * points.size() + 1) : slots.size() * 2, none);
            for (U j = 0; j < static_cast<U>(points.size()); ++j) {
                size_t k = hash(points[j]) & (slots.size() - 1);
                while (slots[k] != none) k = (k + 1) & (slots.size() - 1);
                slots[k] = j;
            }
        }
        size_t k = hash(p) & (slots.size() - 1);
        for (;; k = (k + 1) & (slots.size() - 1)) {
            const U j = slots[k];
            if (j == none) {
                slots[k] = static_cast<U>(points.size());
                points.push_back(p);
                return slots[k];
            }
            const auto q = points[j];
            if (p.x == q.x && p.y == q.y && p.z == q.z) return j;
        }
    }
};

struct ParitySets {
    std::vector<U> parent, size;
    std::vector<uint8_t> parity;
    explicit ParitySets(U n) : parent(n), size(n, 1), parity(n, 0) {
        std::iota(parent.begin(), parent.end(), 0u);
    }
    U find(U x) {
        if (parent[x] != x) {
            const U p = parent[x];
            parent[x] = find(p);
            parity[x] ^= parity[p];
        }
        return parent[x];
    }
    bool join(U a, U b, uint8_t rel) {
        U p = find(a), q = find(b);
        rel ^= static_cast<uint8_t>(parity[a] ^ parity[b]);
        if (p == q) return rel == 0;
        if (size[p] < size[q]) std::swap(p, q);
        parent[q] = p;
        parity[q] = rel;
        size[p] += size[q];
        return true;
    }
};

struct Edge { U64 key; U faceDir; };

struct Box {
    D lo{kInf, kInf, kInf}, hi{-kInf, -kInf, -kInf};
    void add(D q) {
        lo = {std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z)};
        hi = {std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z)};
    }
    double span() const { return std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z}); }
    bool contains(const Box& b) const {
        return lo.x <= b.lo.x && lo.y <= b.lo.y && lo.z <= b.lo.z &&
               hi.x >= b.hi.x && hi.y >= b.hi.y && hi.z >= b.hi.z;
    }
    bool overlaps(const Box& b) const {
        return lo.x <= b.hi.x && lo.y <= b.hi.y && lo.z <= b.hi.z &&
               b.lo.x <= hi.x && b.lo.y <= hi.y && b.lo.z <= hi.z;
    }
};

struct Shell {
    Box box;
    std::vector<U> faces;
    double sixVolume = 0.0, alignedArea = 0.0;
    U broken = 0, depth = 0;
    bool reversed = false;
};

using Triangle = std::array<D, 3>;

struct Geometry {
    const std::vector<V>& p;
    const std::vector<F>& f;
    Triangle tri(U id) const { const auto t = f[id]; return {val(p[t.v[0]]), val(p[t.v[1]]), val(p[t.v[2]])}; }
    Box box(U id) const { Box b; for (auto q : tri(id)) b.add(q); return b; }
};

// Conservative triangle SAT, including in-plane separating axes for coplanar faces.
static bool touch(const Triangle& a, const Triangle& b, bool guarded = false) {
    auto sep = [&](D axis) {
        double amin = kInf, amax = -kInf, bmin = kInf, bmax = -kInf;
        for (auto p : a) { const double s = dot(sub(p, a[0]), axis); amin = std::min(amin, s); amax = std::max(amax, s); }
        for (auto p : b) { const double s = dot(sub(p, a[0]), axis); bmin = std::min(bmin, s); bmax = std::max(bmax, s); }
        double margin = 0.0;
        if (guarded) {
            for (const auto& t : {a, b}) {
                for (D q : t) {
                    const D d = sub(q, a[0]);
                    margin = std::max(margin, std::abs(d.x * axis.x) + std::abs(d.y * axis.y) + std::abs(d.z * axis.z));
                }
            }
            margin *= 1.e-12;
        }
        return amax + margin < bmin || bmax + margin < amin;
    };
    D e[3], f[3];
    for (int i = 0; i < 3; ++i) {
        e[i] = sub(a[(i + 1) % 3], a[i]);
        f[i] = sub(b[(i + 1) % 3], b[i]);
    }
    const D n = cross(e[0], e[1]), m = cross(f[0], f[1]);
    if (sep(n) || sep(m)) return false;
    for (auto i : e) {
        if (sep(cross(n, i))) return false;
        for (auto j : f) if (sep(cross(i, j))) return false;
    }
    for (auto j : f) if (sep(cross(m, j))) return false;
    return true;
}

struct Node { Box box; U start = 0, end = 0, left = none, right = none; };

struct Tree {
    const Geometry& g;
    std::vector<U> ids;
    std::vector<Node> nodes;
    Tree(const Geometry& g_, const Shell& s) : g(g_), ids(s.faces) {
        nodes.reserve(ids.size() / 3 + 8);
        build(0, static_cast<U>(ids.size()));
    }
    U build(U l, U r) {
        const U i = static_cast<U>(nodes.size());
        nodes.push_back({});
        Box b;
        for (U k = l; k < r; ++k) { const auto t = g.box(ids[k]); b.add(t.lo); b.add(t.hi); }
        nodes[i].box = b; nodes[i].start = l; nodes[i].end = r;
        if (r - l <= 12) return i;
        const D d = sub(b.hi, b.lo);
        const int axis = (d.x > d.y && d.x > d.z) ? 0 : (d.y > d.z ? 1 : 2);
        auto center = [&](U j) { const auto t = g.tri(j); return at(t[0], axis) + at(t[1], axis) + at(t[2], axis); };
        const U h = l + (r - l) / 2;
        std::nth_element(ids.begin() + l, ids.begin() + h, ids.begin() + r,
                         [&](U a, U c) { return center(a) < center(c); });
        const U left = build(l, h), right = build(h, r);
        nodes[i].left = left; nodes[i].right = right;
        return i;
    }
    bool hits(U i, const Triangle& t, const Box& b) const {
        const auto& n = nodes[i];
        if (!n.box.overlaps(b)) return false;
        if (n.left != none) return hits(n.left, t, b) || hits(n.right, t, b);
        for (U k = n.start; k < n.end; ++k) if (touch(t, g.tri(ids[k]))) return true;
        return false;
    }
    int ray(U i, D p) const {
        const auto& n = nodes[i];
        const auto b = n.box;
        if (b.hi.x <= p.x || p.y < b.lo.y || p.y > b.hi.y || p.z < b.lo.z || p.z > b.hi.z) return 0;
        if (n.left != none) return ray(n.left, p) + ray(n.right, p);
        int count = 0;
        for (U k = n.start; k < n.end; ++k) {
            auto t = g.tri(ids[k]);
            auto edge = [](D a, D bPt, D q) { return (bPt.y - a.y) * (q.z - a.z) - (bPt.z - a.z) * (q.y - a.y); };
            double areaVal = edge(t[0], t[1], t[2]);
            if (areaVal == 0.0) continue;
            if (areaVal < 0.0) { std::swap(t[1], t[2]); areaVal = -areaVal; }
            double w[3];
            bool in = true;
            for (int j = 0; j < 3; ++j) {
                const D a = t[(j + 1) % 3], bPt = t[(j + 2) % 3];
                w[j] = edge(a, bPt, p);
                if (w[j] < 0.0 || (w[j] == 0.0 && !(bPt.z > a.z || (bPt.z == a.z && bPt.y < a.y)))) {
                    in = false;
                    break;
                }
            }
            if (in && w[0] * (t[0].x - p.x) + w[1] * (t[1].x - p.x) + w[2] * (t[2].x - p.x) > 0.0) ++count;
        }
        return count;
    }
    bool inside(const Shell& inner) const {
        const auto first = g.tri(inner.faces.front());
        const D p{(first[0].x + first[1].x + first[2].x) / 3.0,
                  (first[0].y + first[1].y + first[2].y) / 3.0,
                  (first[0].z + first[1].z + first[2].z) / 3.0};
        return (ray(0, p) & 1) != 0;
    }
    bool contacts(const Shell& other) const {
        for (U j : other.faces) {
            const auto t = g.tri(j);
            Box b;
            for (auto q : t) b.add(q);
            if (hits(0, t, b)) return true;
        }
        return false;
    }
};

constexpr int corners[8][3] = {
    {0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0},
    {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}
};
constexpr int edges[12][2] = {
    {0, 1}, {3, 2}, {4, 5}, {7, 6}, {0, 3}, {1, 2},
    {4, 7}, {5, 6}, {0, 4}, {1, 5}, {2, 6}, {3, 7}
};
// Counterclockwise when seen from outside the cube.
constexpr int sides[6][4] = {
    {0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4},
    {3, 7, 6, 2}, {0, 4, 7, 3}, {1, 2, 6, 5}
};

struct Pattern { int count = 0; int loop[12]{}; bool simple = false; };

struct Tables {
    int sideEdges[6][4]{};
    int commonSide[12][12]{};
    Pattern patterns[256];
    Tables() {
        for (int s = 0; s < 6; ++s)
            for (int j = 0; j < 4; ++j) {
                const int a = sides[s][j], b = sides[s][(j + 1) % 4];
                for (int e = 0; e < 12; ++e) {
                    if ((a == edges[e][0] && b == edges[e][1]) || (a == edges[e][1] && b == edges[e][0])) sideEdges[s][j] = e;
                }
            }
        for (int s = 0; s < 6; ++s)
            for (int a : sideEdges[s])
                for (int b : sideEdges[s]) if (a != b) commonSide[a][b] = s;
        for (int mask = 1; mask < 255; ++mask) {
            int next[12];
            std::fill(next, next + 12, -1);
            bool ambiguous = false;
            int segmentCount = 0, first = -1;
            for (int s = 0; s < 6; ++s) {
                int enter = -1, exit = -1, hits = 0;
                for (int j = 0; j < 4; ++j) {
                    const bool a = (mask & (1 << sides[s][j])) != 0;
                    const bool b = (mask & (1 << sides[s][(j + 1) % 4])) != 0;
                    if (a == b) continue;
                    ++hits;
                    const int edge = sideEdges[s][j];
                    if (b) enter = edge; else exit = edge;
                }
                if (hits == 4) { ambiguous = true; break; }
                if (hits == 2) { next[enter] = exit; first = enter; ++segmentCount; }
            }
            if (ambiguous || first < 0) continue;
            auto& p = patterns[mask];
            int edge = first;
            do { p.loop[p.count++] = edge; edge = next[edge]; } while (edge != first && edge >= 0 && p.count < 12);
            p.simple = (edge == first && p.count == segmentCount);
        }
    }
};

static const Tables& getTables() {
    static const Tables t;
    return t;
}

static inline double fraction(double a, double b) {
    return std::clamp(std::abs(a) / (std::abs(a) + std::abs(b)), 1.0 / 96.0, 95.0 / 96.0);
}

struct Axes {
    D origin;
    double pitch;
    const double* knots[3];
    double coordinate(int axis, int i, double t = 0.0) const {
        if (!knots[axis]) return at(origin, axis) + pitch * (i + t);
        const auto* k = knots[axis];
        return t == 0.0 ? k[i] : (t == 1.0 ? k[i + 1] : k[i] + t * (k[i + 1] - k[i]));
    }
};

} // namespace

struct Surface {
    Vertices vertices{4096};
    std::vector<U> indices;
    U perimeterCells = 0, perimeterPatches = 0, perimeterHoles = 0, perimeterInterior = 0, perimeterRimSkipped = 0;
    U regular = 0, ambiguous = 0, referenceFaces = 0, patches = 0, fittedCells = 0, omittedCrossings = 0, fallbackTiles = 0;
};

bool valid_resolution(double resolution) {
    return resolution >= 1 && resolution <= maxResolution && resolution == std::trunc(resolution);
}

SlabLayout slab_layout(U nx, U ny, U nz, U bindingBytes) {
    if (!nx || !ny || nz < 2 || nx > maxGridAxis || ny > maxGridAxis || nz > maxGridAxis) return {};
    constexpr U extra = 5; // two halo layers each side and the shared grid plane
    const U64 plane = U64(nx) * ny;
    if (plane * (1 + extra) * 12 > bindingBytes) return {};
    const U64 layers = std::min(108u << 20, bindingBytes) / (plane * 12);
    const U budget = layers > extra ? static_cast<U>(layers - extra) : 1;
    // Depth and the final depth + 1 layer count share two 15-bit mode fields.
    const U depth = std::min({nz - 1, maxGridAxis - 2, budget >= 8 ? budget / 8 * 8 : budget});
    const U records = std::min(bindingBytes / 12, std::clamp<U>(static_cast<U>(3 * plane), 262144, 1048576));
    return {depth, records};
}

static bool volumeFits(int x, int y, int z, U64 scratch = 0) {
    if (x <= 0 || y <= 0 || z <= 0 || x > int(maxGridAxis) || y > int(maxGridAxis) || z > int(maxGridAxis)) return false;
    const U64 blocks = U64((x + 7) / 8) * ((y + 7) / 8) * ((z + 7) / 8);
    // Each 8^3 brick is one signed map word and up to 256 packed sample words.
    // Check the worst address and the decoded working set before allocating.
    constexpr U64 brick = 512 * sizeof(int16_t) + sizeof(int) + sizeof(void*);
    return blocks <= (UINT32_MAX - 4) / 257 && blocks * brick + scratch <= ExpansionBudget::available();
}

static bool planGrid(const double lo[3], const double hi[3], U retained, U groups, U resolution,
                     double cellSize, U bindingBytes, RasterLayout& layout) {
    if (!valid_resolution(resolution) || !(cellSize > 0) || !std::isfinite(cellSize) ||
        1.0 / cellSize > std::numeric_limits<float>::max()) return false;
    constexpr double jitter[] = {2.37109375, 2.5234375, 2.69921875};
    layout.inv = static_cast<float>(1.0 / cellSize);
    if (!(layout.inv > 0)) return false;
    U extent = 0;
    for (U k = 0; k < 3; ++k) {
        const double base = lo[k] - cellSize * jitter[k];
        if (!(std::abs(base) <= std::numeric_limits<float>::max())) return false;
        layout.origin[k] = static_cast<float>(base);
        const double size = std::ceil((hi[k] - layout.origin[k]) * layout.inv) + 4;
        if (!(size >= 4 && size <= resolution + 12 && size <= maxGridAxis)) return false;
        layout.dims[k] = static_cast<int>(size);
        extent = std::max(extent, static_cast<U>(size));
    }
    layout.fp = static_cast<int>(std::bit_floor(std::max(1u, 30000u / extent)));
    const auto [x, y, z] = layout.dims;
    layout.slab = slab_layout(x, y, z, bindingBytes);
    const U64 capacity = U64(x) * y * (layout.slab.depth + 5);
    const U64 working = capacity * (sizeof(U) + sizeof(int16_t)) +
                        U64(retained) * 3 * sizeof(V) + U64(groups) * 2 * sizeof(U);
    return layout.slab.depth && volumeFits(x, y, z, working);
}

bool grid_fits(U resolution, double dx, double dy, double dz, U bindingBytes) {
    if (!valid_resolution(resolution) || !(dx >= 0 && dy >= 0 && dz >= 0)) return false;
    const double extent = std::max({dx, dy, dz});
    if (!extent) return true;
    const double lo[3]{}, hi[3]{dx, dy, dz};
    RasterLayout plan{};
    return planGrid(lo, hi, 0, 0, resolution, extent / resolution, bindingBytes, plan);
}

bool prepare_raster(V* soup, U retained, U* levels, U resolution, double cellSize,
                    U bindingBytes, RasterLayout& layout, std::vector<float>* output) {
    layout = {};
    if (!soup || !retained || !levels || U64(retained) * 3 * sizeof(V) > ExpansionBudget::available()) return false;
    double lo[3]{kInf, kInf, kInf}, hi[3]{-kInf, -kInf, -kInf};
    U groups = 1;
    for (U i = 0; i < retained; ++i) {
        if (levels[i] >= retained) return false;
        groups = std::max(groups, levels[i] + 1);
        for (U j = 0; j < 3; ++j) {
            const V& p = soup[size_t(i) * 3 + j];
            lo[0] = std::min<double>(lo[0], p.x); hi[0] = std::max<double>(hi[0], p.x);
            lo[1] = std::min<double>(lo[1], p.y); hi[1] = std::max<double>(hi[1], p.y);
            lo[2] = std::min<double>(lo[2], p.z); hi[2] = std::max<double>(hi[2], p.z);
        }
    }
    if (!planGrid(lo, hi, retained, groups, resolution, cellSize, bindingBytes, layout)) return false;
    layout.rangeCount = groups;
    static_assert(sizeof(V) == 3 * sizeof(float));
    const size_t length = size_t(retained) * 9;
    if (groups == 1) {
        levels[0] = retained;
        if (output) {
            output->resize(length);
            std::memcpy(output->data(), soup, length * sizeof(float));
        }
        return true;
    }
    std::vector<U> counts(groups), next(groups);
    for (U i = 0; i < retained; ++i) ++counts[levels[i]];
    std::exclusive_scan(counts.begin(), counts.end(), next.begin(), 0u);
    std::vector<float> sorted;
    auto& dst = output ? *output : sorted;
    dst.resize(length);
    for (U i = 0; i < retained; ++i)
        std::memcpy(dst.data() + 9 * size_t(next[levels[i]]++), soup + 3 * size_t(i), 3 * sizeof(V));
    std::copy(counts.begin(), counts.end(), levels);
    if (!output) std::memcpy(soup, sorted.data(), length * sizeof(float));
    return true;
}

int prepare(V* soup, U n, U* levels, U* stats, U resolution, double* cellSize) {
    if (cellSize) *cellSize = 0.0;
    if (!soup || !levels || !stats || !cellSize || !valid_resolution(resolution)) return -2;
    Vertices vt(n / 2 + 8);
    std::vector<F> faces, keys;
    faces.reserve(n);
    keys.reserve(n);
    std::vector<U> seen(capacity(size_t(n) * 2 + 1), none);
    for (U i = 0; i < n; ++i) {
        V* a = soup + size_t(i) * 3;
        for (int j = 0; j < 3; ++j) {
            if (!std::isfinite(a[j].x) || !std::isfinite(a[j].y) || !std::isfinite(a[j].z)) return -2;
        }
        const auto nrm = cross(sub(val(a[1]), val(a[0])), sub(val(a[2]), val(a[0])));
        if (dot(nrm, nrm) == 0.0) { ++stats[2]; continue; }
        F f{{vt.insert(a[0]), vt.insert(a[1]), vt.insert(a[2])}}, key = f;
        std::sort(key.v, key.v + 3);
        size_t k = hash3(key.v[0], key.v[1], key.v[2]) & (seen.size() - 1);
        while (seen[k] != none && std::memcmp(keys[seen[k]].v, key.v, 12) != 0) k = (k + 1) & (seen.size() - 1);
        if (seen[k] != none) { ++stats[1]; continue; }
        seen[k] = static_cast<U>(faces.size());
        faces.push_back(f);
        keys.push_back(key);
    }
    std::vector<U>().swap(seen);
    std::vector<F>().swap(keys);
    std::vector<U>().swap(vt.slots);
    const U count = static_cast<U>(faces.size());
    stats[0] = count;
    if (!count) return 0;
    std::vector<Edge> edgeList;
    edgeList.reserve(size_t(count) * 3);
    for (U i = 0; i < count; ++i) {
        for (int j = 0; j < 3; ++j) {
            const U a = faces[i].v[j], b = faces[i].v[(j + 1) % 3];
            const U dir = a < b ? 1u : 0u;
            edgeList.push_back({(U64(std::min(a, b)) << 32) | std::max(a, b), i * 2 + dir});
        }
    }
    std::sort(edgeList.begin(), edgeList.end(), [](Edge a, Edge b) { return a.key < b.key; });
    ParitySets sets(count);
    std::vector<uint8_t> broken(count, 0);
    for (size_t i = 0; i < edgeList.size();) {
        size_t j = i + 1;
        while (j < edgeList.size() && edgeList[j].key == edgeList[i].key) ++j;
        const U a = edgeList[i].faceDir;
        if (j == i + 2) {
            const U b = edgeList[i + 1].faceDir;
            if (!sets.join(a / 2, b / 2, static_cast<uint8_t>(1u ^ (a & 1u) ^ (b & 1u)))) {
                broken[a / 2] = 1;
                ++stats[5];
            }
        } else {
            ++stats[j == i + 1 ? 3 : 4];
            for (size_t k = i; k < j; ++k) broken[edgeList[k].faceDir / 2] = 1;
        }
        i = j;
    }
    std::vector<Edge>().swap(edgeList);
    const Geometry g{vt.points, faces};
    std::vector<U> shellOf(count, none);
    std::vector<Shell> shells;
    for (U i = 0; i < count; ++i) {
        const U parent = sets.find(i);
        if (shellOf[parent] == none) { shellOf[parent] = static_cast<U>(shells.size()); shells.emplace_back(); }
        Shell& s = shells[shellOf[parent]];
        const auto t = g.tri(i);
        const D base = s.faces.empty() ? t[0] : val(vt.points[faces[s.faces[0]].v[0]]);
        const auto nrm = cross(sub(t[1], t[0]), sub(t[2], t[0]));
        const double sign = sets.parity[i] ? -1.0 : 1.0;
        s.sixVolume += sign * dot(sub(t[0], base), nrm);
        s.alignedArea += sign * std::sqrt(dot(nrm, nrm));
        for (auto q : t) s.box.add(q);
        s.broken += broken[i];
        s.faces.push_back(i);
    }
    stats[6] = static_cast<U>(shells.size());
    std::vector<size_t> closed;
    for (size_t i = 0; i < shells.size(); ++i) {
        if (!shells[i].broken) { ++stats[7]; closed.push_back(i); }
    }
    ParitySets clusters(static_cast<U>(shells.size()));
    std::vector<std::unique_ptr<Tree>> trees(shells.size());
    auto tree = [&](U i) -> Tree& {
        if (!trees[i]) trees[i] = std::make_unique<Tree>(g, shells[i]);
        return *trees[i];
    };
    std::vector<std::pair<U, U>> enclosed;
    std::sort(closed.begin(), closed.end(), [&](size_t a, size_t b) { return shells[a].box.lo.x < shells[b].box.lo.x; });
    for (size_t k = 0; k < closed.size(); ++k) {
        for (size_t l = k + 1; l < closed.size(); ++l) {
            U a = static_cast<U>(closed[k]), b = static_cast<U>(closed[l]);
            if (shells[b].box.lo.x > shells[a].box.hi.x) break;
            if (!shells[a].box.overlaps(shells[b].box)) continue;
            if (shells[a].faces.size() < shells[b].faces.size()) std::swap(a, b);
            if (tree(a).contacts(shells[b])) { clusters.join(a, b, 0); continue; }
            auto nest = [&](U outer, U inner) {
                if (!shells[outer].box.contains(shells[inner].box)) return;
                ++stats[10];
                if (tree(outer).inside(shells[inner])) enclosed.emplace_back(outer, inner);
            };
            nest(a, b);
            nest(b, a);
        }
    }
    std::vector<std::vector<U>> children(shells.size());
    std::vector<U> indegree(shells.size(), 0), depth(shells.size(), 0), queue;
    for (auto [a, b] : enclosed) {
        const U outer = clusters.find(a), inner = clusters.find(b);
        if (outer != inner) { children[outer].push_back(inner); ++indegree[inner]; }
    }
    for (U i = 0; i < static_cast<U>(shells.size()); ++i) if (!indegree[i]) queue.push_back(i);
    for (size_t i = 0; i < queue.size(); ++i) {
        for (U child : children[queue[i]]) {
            depth[child] = std::max(depth[child], depth[queue[i]] + 1);
            if (--indegree[child] == 0) queue.push_back(child);
        }
    }
    if (queue.size() != shells.size()) return -3;
    std::vector<Box> bounds(shells.size()), openBounds;
    Box inputBounds;
    for (U i = 0; i < static_cast<U>(shells.size()); ++i) {
        const U root = clusters.find(i);
        const auto& b = shells[i].box;
        bounds[root].add(b.lo); bounds[root].add(b.hi);
        inputBounds.add(b.lo); inputBounds.add(b.hi);
        if (shells[i].broken) openBounds.push_back(b);
        shells[i].depth = depth[root];
    }
    *cellSize = inputBounds.span() / static_cast<double>(resolution);
    std::vector<bool> discard(shells.size(), false);
    for (U root : queue) {
        if (clusters.find(root) != root) continue;
        if (!discard[root] && !shells[root].broken && depth[root] % 2 == 0 && bounds[root].span() < *cellSize) {
            const bool uncertain = std::any_of(openBounds.begin(), openBounds.end(),
                                               [&](const Box& b) { return b.overlaps(bounds[root]); });
            if (!uncertain) { discard[root] = true; ++stats[11]; }
        }
        if (discard[root]) for (U child : children[root]) discard[child] = true;
    }
    for (U i = 0; i < static_cast<U>(shells.size()); ++i) {
        auto& s = shells[i];
        if (discard[clusters.find(i)]) {
            for (U j : s.faces) levels[j] = none;
            stats[12] += static_cast<U>(s.faces.size());
            continue;
        }
        const bool cavity = (s.depth % 2) != 0;
        if (cavity) ++stats[8];
        s.reversed = s.broken ? (s.alignedArea < 0.0) : (s.sixVolume < 0.0);
        for (U j : s.faces) {
            levels[j] = s.depth;
            const bool flip = (sets.parity[j] != 0) != s.reversed;
            if (flip) ++stats[9];
            auto f = faces[j];
            if (flip) std::swap(f.v[1], f.v[2]);
            for (int k = 0; k < 3; ++k) soup[size_t(j) * 3 + k] = vt.points[f.v[k]];
        }
    }
    if (stats[12]) {
        U kept = 0;
        for (U j = 0; j < count; ++j) {
            if (levels[j] != none) {
                if (kept != j) {
                    std::memcpy(soup + size_t(kept) * 3, soup + size_t(j) * 3, 3 * sizeof(V));
                    levels[kept] = levels[j];
                }
                ++kept;
            }
        }
        stats[0] = kept;
    }
    return 0;
}

#include "geometry/unite_surface.hpp"

namespace {

struct Cell {
    int x, y, z;
    const Axes& axes;
    int f[8];
    V cut[12], spoke[8];
    bool ready[12]{}, spokeReady[8]{};
    Surface& layer;
    bool invalid = false;

    V world(double dx, double dy, double dz) const {
        return {static_cast<float>(axes.coordinate(0, x, dx)),
                static_cast<float>(axes.coordinate(1, y, dy)),
                static_cast<float>(axes.coordinate(2, z, dz))};
    }
    V crossing(int e) {
        if (!ready[e]) {
            const int a = edges[e][0], b = edges[e][1];
            const double t = fraction(f[a], f[b]);
            cut[e] = world(corners[a][0] + t * (corners[b][0] - corners[a][0]),
                           corners[a][1] + t * (corners[b][1] - corners[a][1]),
                           corners[a][2] + t * (corners[b][2] - corners[a][2]));
            ready[e] = true;
        }
        return cut[e];
    }
    V radial(int a, double center) {
        if (!spokeReady[a]) {
            const double t = fraction(center, f[a]);
            spoke[a] = world(0.5 + t * (corners[a][0] - 0.5),
                             0.5 + t * (corners[a][1] - 0.5),
                             0.5 + t * (corners[a][2] - 0.5));
            spokeReady[a] = true;
        }
        return spoke[a];
    }
    void tri(V a, V b, V c) {
        const auto n = cross(sub(val(b), val(a)), sub(val(c), val(a)));
        if (!(dot(n, n) > 0.0)) { invalid = true; return; }
        for (V p : {a, b, c}) layer.indices.push_back(layer.vertices.insert(p));
    }
    void polygon(const V* v, int count, bool forward) {
        for (int i = 2; i < count; ++i) {
            if (forward) tri(v[0], v[i - 1], v[i]); else tri(v[0], v[i], v[i - 1]);
        }
    }
    void build(int mask) {
        const auto& tbl = getTables();
        const auto& p = tbl.patterns[mask];
        if (p.simple) {
            ++layer.regular;
            const V a = crossing(p.loop[0]);
            V b = crossing(p.loop[1]);
            for (int j = 2; j < p.count; ++j) {
                const V c = crossing(p.loop[j]);
                tri(a, b, c);
                b = c;
            }
            return;
        }
        ++layer.ambiguous;
        double center = 0.0;
        for (int i : f) center += i;
        center /= 8.0;
        if (center == 0.0) center = 1.0;
        const bool desired = center < 0.0;
        for (int s = 0; s < 6; ++s) {
            const int* v = sides[s];
            const int* es = tbl.sideEdges[s];
            int count = 0;
            bool keep[4];
            for (int j = 0; j < 4; ++j) { keep[j] = ((f[v[j]] > 0) == desired); count += keep[j] ? 1 : 0; }
            if (!count) continue;
            if (count == 2 && keep[0] == keep[2]) {
                const int p0 = f[v[0]] * f[v[2]], p1 = f[v[1]] * f[v[3]];
                const bool connectedPositive = (p0 == p1) || ((p0 > p1) == (f[v[0]] > 0));
                if (connectedPositive != desired) {
                    for (int j = 0; j < 4; ++j) {
                        if (keep[j]) {
                            const V t[3] = {radial(v[j], center), crossing(es[j]), crossing(es[(j + 3) % 4])};
                            polygon(t, 3, center > 0.0);
                        }
                    }
                    continue;
                }
            }
            int anchor = 0;
            while (!keep[anchor]) ++anchor;
            V points[8];
            int n = 0;
            for (int step = 0; step < 4; ++step) {
                const int j = (anchor + step) % 4;
                if (keep[j]) points[n++] = radial(v[j], center);
                if (keep[j] != keep[(j + 1) % 4]) points[n++] = crossing(es[j]);
            }
            polygon(points, n, center > 0.0);
        }
    }
};

} // namespace

Surface* begin_surface() { return new Surface(); }
void end_surface(Surface* s) { delete s; }
const V* surface_vertices(const Surface* s) { return s ? s->vertices.points.data() : nullptr; }
V* surface_vertices_mut(Surface* s) { return s ? s->vertices.points.data() : nullptr; }
const U* surface_indices(const Surface* s) { return s ? s->indices.data() : nullptr; }
U* surface_indices_mut(Surface* s) { return s ? s->indices.data() : nullptr; }

void surface_counts(const Surface* s, U* stats) {
    if (!s || !stats) return;
    stats[0] = static_cast<U>(s->vertices.points.size());
    stats[1] = static_cast<U>(s->indices.size());
    stats[2] = s->regular;
    stats[3] = s->ambiguous;
}

void perimeter_counts(const Surface* s, U* p) {
    if (!s || !p) return;
    p[0] = s->perimeterPatches;
    p[1] = s->perimeterHoles;
    p[2] = s->perimeterCells;
    p[3] = s->perimeterInterior;
    p[4] = s->perimeterRimSkipped;
}

#include "geometry/unite_contour.hpp"

namespace {

static int regular_grid(Surface* s, const int16_t* field, int nx, int ny, int nz,
                        int firstX, int firstY, int firstZ, const Axes& axes) {
    const int plane = nx * ny;
    for (int z = 0; z < nz - 1; ++z)
        for (int y = 0; y < ny - 1; ++y) {
            const auto* row = field + static_cast<size_t>(z) * plane + static_cast<size_t>(y) * nx;
            auto sideMask = [&](int x) {
                return static_cast<int>(row[x] > 0) |
                       (static_cast<int>(row[x + nx] > 0) << 1) |
                       (static_cast<int>(row[x + plane] > 0) << 2) |
                       (static_cast<int>(row[x + plane + nx] > 0) << 3);
            };
            int left = sideMask(0);
            for (int x = 0; x < nx - 1; ++x) {
                const int right = sideMask(x + 1);
                if ((left | right) != 0 && (left & right) != 15) {
                    const auto* q = row + x;
                    Cell c{firstX + x, firstY + y, firstZ + z, axes,
                           {q[0], q[1], q[nx + 1], q[nx], q[plane], q[plane + 1], q[plane + nx + 1], q[plane + nx]},
                           {}, {}, {}, {}, *s};
                    int mask = 0;
                    for (int k = 0; k < 8; ++k) mask |= static_cast<int>(c.f[k] > 0) << k;
                    c.build(mask);
                    if (c.invalid) return 1;
                }
                left = right;
            }
        }
    return 0;
}

} // namespace

int contour_slab(Surface* s, const int16_t* field, int nx, int ny, int nz, int firstZ,
                 double ox, double oy, double oz, double pitch, unsigned optimize,
                 const double* xs, const double* ys, const double* zs) {
    if (!s || !field || nx < 2 || ny < 2 || nz < 2 ||
        !std::isfinite(ox) || !std::isfinite(oy) || !std::isfinite(oz) ||
        !std::isfinite(pitch) || !(pitch > 0.0)) return 1;
    const Axes axes{{ox, oy, oz}, pitch, {xs, ys, zs}};
    if (optimize) return unite_contour::adaptive(*s, field, nx, ny, nz, firstZ, axes, optimize);
    return regular_grid(s, field, nx, ny, nz, 0, 0, firstZ, axes);
}

const char* build_relax_input(RelaxInput& out, U n, std::span<const U> indices,
                              const uint8_t* classes, const uint8_t* locks, bool gpu,
                              std::span<const U> edgeIndices, std::span<const U> edgeFlags,
                              const float* stepCaps) {
    if (indices.size() % 3 || indices.size() > UINT32_MAX) return "Relaxation requires indexed triangles";
    if (edgeIndices.size() != U64(edgeFlags.size()) * 2 || edgeIndices.size() > UINT32_MAX)
        return "Edge-constraint buffer size mismatch";

    // The shader expects n+1 absolute offsets, two constraint neighbors per
    // vertex and sorted, distinct neighbors. Scatter in place, then compact.
    const U64 base = U64(n) * 3 + 1;
    const U64 words = base + indices.size() * U64(2);
    const U64 classBytes = (U64(n) + 3) & ~U64(3);
    const U64 prefix = classBytes + U64(n) * (gpu ? 5 : 1) * sizeof(U);
    const U64 bytes = prefix + words * sizeof(U);
    if (words > UINT32_MAX || bytes > out.bytes.max_size() || bytes > ExpansionBudget::remainingBytes())
        return "Relaxation topology does not fit in memory";
    out.bytes.assign(static_cast<size_t>(bytes), 0);
    auto* cls = out.bytes.data();
    auto* state = reinterpret_cast<U*>(cls + classBytes);
    out.vertexState = {state, n};
    out.reference = {reinterpret_cast<float*>(state + n), gpu ? size_t(n) * 4 : 0};
    auto* adj = reinterpret_cast<U*>(cls + prefix);
    for (U v : indices) {
        if (v >= n) return "Relaxation index outside vertex buffer";
        adj[v] += 2;
    }
    adj[0] += static_cast<U>(base);
    for (U v = 1; v <= n; ++v) adj[v] += adj[v - 1];
    for (size_t i = 0; i < indices.size(); i += 3) {
        for (U k = 0; k < 3; ++k) {
            U& end = adj[indices[i + k]];
            adj[--end] = indices[i + (k + 1) % 3];
            adj[--end] = indices[i + (k + 2) % 3];
        }
    }
    U write = static_cast<U>(base);
    for (U v = 0; v < n; ++v) {
        const U first = adj[v], end = adj[v + 1];
        std::sort(adj + first, adj + end);
        adj[v] = write;
        U prev = none;
        for (U i = first; i < end; ++i) {
            const U value = adj[i];
            if (value != v && value != prev) adj[write++] = value;
            prev = value;
        }
        cls[v] = locks && locks[v] ? 0 : classes ? classes[v] : 2;
        if (gpu) out.reference[size_t(v) * 4 + 3] = stepCaps ? stepCaps[v] : 1.0e38f;
    }
    adj[n] = write;
    auto* constraints = adj + n + 1;
    std::fill_n(constraints, size_t(n) * 2, none);
    for (size_t e = 0; e < edgeFlags.size(); ++e) {
        if (!edgeFlags[e]) continue;
        const U a = edgeIndices[e * 2], b = edgeIndices[e * 2 + 1];
        if (a >= n || b >= n) return "Invalid constrained edge";
        if (state[a] < 2) constraints[2 * a + state[a]] = b;
        if (state[b] < 2) constraints[2 * b + state[b]] = a;
        ++state[a];
        ++state[b];
        for (U v : {a, b}) cls[v] = (edgeFlags[e] & 8u) || !cls[v] ? 0 : 1;
    }
    for (U v = 0; v < n; ++v) {
        const U degree = state[v];
        if (degree && degree != 2) cls[v] = 0;
        if (cls[v] > 2) return "Unknown vertex constraint class";
        state[v] = cls[v] | (std::min(15u, degree) << 4);
    }
    out.adjacency = {adj, write};
    out.bytes.resize(static_cast<size_t>(prefix + U64(write) * sizeof(U)));
    return nullptr;
}

#include "geometry/unite_field.hpp"
#include "geometry/unite_quality.hpp"
#include "geometry/unite_mdc.hpp"

Volume::Volume(int x, int y, int z) : raw(x, y, z) {}
Volume::~Volume() = default;
Volume* begin_volume(int x, int y, int z) {
    if (!volumeFits(x, y, z)) return nullptr;
    return new Volume(x, y, z);
}
void end_volume(Volume* v) { delete v; }

} // namespace frame::unite_kernel
