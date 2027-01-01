#include "geometry/uv_tools.hpp"
#include "core/expansion_budget.hpp"

#include "geometry/clearance_kernel.hpp"
#include "geometry/spline_patch.hpp"
#include "geometry/position_index.hpp"
#include "io/gzip_codec.hpp"
#include <charconv>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace frame::uv_tools {

bool projectMeshUv(std::span<const Vec3f> positions, std::span<const u32> indices,
                   std::span<const Vec2f> uv, bool perCorner, Vec3d origin,
                   std::span<const SplineCageData> patches, std::vector<ProjectedPatch>& out) {
    out.clear();
    if (patches.empty() || uv.size() != (perCorner ? indices.size() : positions.size())) return false;
    clearance::SurfaceProjector projector;
    if (!projector.build(positions, indices)) return false;
    ExpansionBudget heap{ExpansionBudget::remainingBytes()};
    std::vector<std::string_view> keys;
    if (!heap.reserve(out, patches.size())) return false;
    for (const auto& cage : patches) {
        auto& table = out.emplace_back();
        if (cage.sourceCells.empty() || !heap.reserve(table, cage.sourceCells.size())) return false;
        for (const auto& cell : cage.sourceCells) {
            auto& row = table.emplace_back();
            if (cell.loops.empty() || cell.loops.front().empty()) continue;
            const auto& loop = cell.loops.front();
            if (!heap.reserve(row.uv, loop.size()) || !heap.grow(keys, loop.size())) return false;
            keys.clear();
            Vec3d center{};
            size_t keyBytes = loop.size() - 1;
            const auto point = [&](SplineCellEdgeRef ref) {
                const auto& e = cage.segments[ref.edge];
                return cage.vertices[ref.reversed ? e.b : e.a].pos - origin;
            };
            for (auto ref : loop) {
                if (ref.edge >= cage.segments.size()) return false;
                const auto& e = cage.segments[ref.edge];
                if (e.a >= cage.vertices.size() || e.b >= cage.vertices.size() ||
                    e.id.size() > row.key.max_size() - keyBytes) return false;
                center = center + point(ref);
                keys.emplace_back(e.id);
                keyBytes += e.id.size();
            }
            if (!heap.take(keyBytes)) return false;
            row.key.reserve(keyBytes);
            std::sort(keys.begin(), keys.end());
            for (auto id : keys) {
                if (!row.key.empty()) row.key += '|';
                row.key += id;
            }
            const auto size = static_cast<f64>(loop.size());
            center = {center.x / size, center.y / size, center.z / size};
            for (auto ref : loop) {
                // Move just inside the cell to select the correct side of a UV seam.
                Vec3d w;
                const auto f = projector.nearest(point(ref) * .995 + center * .005, w);
                if (f == kInvalidU32) return false;
                const auto corner = [&](size_t k) {
                    const size_t i = size_t(f) * 3 + k;
                    return uv[perCorner ? i : indices[i]];
                };
                const auto a = corner(0), b = corner(1), c = corner(2);
                row.uv.push_back({w.x * a.x + w.y * b.x + w.z * c.x,
                                  w.x * a.y + w.y * b.y + w.z * c.y});
            }
        }
    }
    return true;
}

bool projectUvBox(CanonicalMesh& mesh) {
    const size_t tc = mesh.indices.size() / 3;
    if (!tc || mesh.indices.size() % 3) return false;
    for (const u32 i : mesh.indices) {
        if (i >= mesh.positions.size()) return false;
        const auto p = mesh.positions[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
    }
    std::vector<Vec2f> cornerUvs(tc * 3);
    for (size_t t = 0; t < tc; ++t) {
        const Vec3f& a = mesh.positions[mesh.indices[t * 3 + 0]];
        const Vec3f& b = mesh.positions[mesh.indices[t * 3 + 1]];
        const Vec3f& c = mesh.positions[mesh.indices[t * 3 + 2]];
        const Vec3f n = cross(b - a, c - a);
        const f32 ax = std::abs(n.x), ay = std::abs(n.y), az = std::abs(n.z);

        auto projPt = [&](Vec3f p) -> Vec2f {
            if (ax >= ay && ax >= az) {
                return {(n.x >= 0.0f ? -p.z : p.z), p.y};
            } else if (ay >= ax && ay >= az) {
                return {p.x, (n.y >= 0.0f ? -p.z : p.z)};
            } else {
                return {(n.z >= 0.0f ? p.x : -p.x), p.y};
            }
        };
        cornerUvs[t * 3 + 0] = projPt(a);
        cornerUvs[t * 3 + 1] = projPt(b);
        cornerUvs[t * 3 + 2] = projPt(c);
    }
    mesh.hasAuthoredUv = true;
    mesh.computeCreaseNormals(cornerUvs);
    mesh.recomputeBounds();
    return true;
}

bool projectUvFaces(const UvFaces& f, std::span<Vec2f> triangles, std::span<Vec2d> cells) {
    using enum UnwrapMethod;
    if (f.method > Grid || f.axis > 2 || !std::isfinite(f.padding) || !std::isfinite(f.scale) || f.scale <= 0) return false;
    const bool patch = !f.counts.empty();
    const size_t count = patch ? f.counts.size() : f.subset ? f.subset->size() : f.indices.size() / 3;
    if (patch ? cells.size() != f.corners.size() || f.subset.has_value() :
        f.indices.size() % 3 || triangles.size() != f.indices.size() || count > SIZE_MAX / 3) return false;
    if (!count) return f.corners.empty();

    const auto axis = [](Vec3d p, u32 i) { return i == 0 ? p.x : i == 1 ? p.y : p.z; };
    auto meshCorner = [&](size_t i) {
        const auto p = f.positions[f.indices[i]];
        return Vec3d{p.x, p.y, p.z};
    };
    const auto source = [&](size_t i, size_t off) {
        return f.subset ? size_t((*f.subset)[i]) * 3 : off;
    };
    const bool global = f.method != Grid && f.method != Atlas;
    f64 lo[3]{INFINITY, INFINITY, INFINITY}, hi[3]{-INFINITY, -INFINITY, -INFINITY};
    size_t total = 0;
    for (size_t i = 0; i < count; ++i) {
        const size_t len = patch ? f.counts[i] : 3;
        if (len < 2 || (patch && len > cells.size() - total) ||
            (f.subset && (*f.subset)[i] >= f.indices.size() / 3)) return false;
        const size_t start = source(i, total);
        for (size_t k = start; k < start + len; ++k) {
            if (!patch && f.indices[k] >= f.positions.size()) return false;
            const Vec3d p = patch ? f.corners[k] : meshCorner(k);
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
            if (global) for (u32 a = 0; a < 3; ++a) {
                lo[a] = std::min(lo[a], axis(p, a));
                hi[a] = std::max(hi[a], axis(p, a));
            }
        }
        total += len;
    }
    if (patch && total != cells.size()) return false;
    f64 mid[3]{}, span[3]{};
    if (global) for (u32 a = 0; a < 3; ++a) {
        mid[a] = (hi[a] + lo[a]) * .5;
        span[a] = std::max(1e-5, hi[a] - lo[a]);
    }
    const u32 ai = f.axis, bi = (ai + 1) % 3, ci = (ai + 2) % 3;
    const u32 ui = ai == 0 ? 2 : 0, vi = ai == 1 ? 2 : 1;
    const f64 pad = std::clamp(f.padding, 0., f.method == Box || f.method == Atlas ? .2 : .4);
    const f64 denom = (f.method == Box ? std::max({span[0], span[1], span[2]}) : std::max(span[ui], span[vi])) / f.scale;
    if ((f.method == Planar || f.method == Box) && (!(denom > 0) || !std::isfinite(denom))) return false;
    const size_t cols = static_cast<size_t>(std::ceil(std::sqrt(f64(count)))), rows = 1 + (count - 1) / cols;
    struct Rect { size_t offset, length; f64 x, y, w, h; };
    std::vector<Rect> rects;
    std::vector<Vec2d> atlas;
    f64 area = 0;
    if (f.method == Atlas) {
        if (count > rects.max_size() || (!patch && total > atlas.max_size())) return false;
        const u64 bytes = u64(count) * sizeof(Rect) + (patch ? 0 : u64(total) * sizeof(Vec2d));
        auto heap = ExpansionBudget::forRequest(bytes);
        if (!heap.reserve(rects, count) || (!patch && !heap.reserve(atlas, total))) return false;
        if (!patch) atlas.resize(total);
    }
    bool finite = true;
    auto put = [&](size_t k, Vec2d p) {
        if (patch) cells[k] = p;
        else {
            const Vec2f q{static_cast<f32>(p.x), static_cast<f32>(p.y)};
            finite &= std::isfinite(q.x) && std::isfinite(q.y);
            triangles[k] = q;
        }
    };
    const auto perpendicular = [](Vec3d p) {
        const Vec3d q = cross(p, std::abs(p.x) < .9 ? Vec3d{1, 0, 0} : Vec3d{0, 1, 0});
        const f64 norm = length(q);
        return norm > 0 ? q * (1 / norm) : q;
    };
    size_t off = 0;
    for (size_t i = 0; i < count; ++i) {
        const size_t n = patch ? f.counts[i] : 3, base = source(i, off);
        auto point = [&](size_t k) { return patch ? f.corners[base + k] : meshCorner(base + k); };
        Vec3d normal{}, center{};
        if (f.method == Atlas || f.method == Box) {
            Vec3d a = point(0);
            for (size_t k = 1; k <= n; ++k) {
                const auto b = point(k == n ? 0 : k);
                normal.x += (a.y - b.y) * (a.z + b.z);
                normal.y += (a.z - b.z) * (a.x + b.x);
                normal.z += (a.x - b.x) * (a.y + b.y);
                center = center + a;
                a = b;
            }
        }
        if (f.method == Grid) {
            const f64 col = f64(i % cols), row = f64(i / cols);
            const f64 u0 = (col + pad) / cols, u1 = (col + 1 - pad) / cols;
            const f64 v0 = (row + pad) / rows, v1 = (row + 1 - pad) / rows;
            if (n <= 4) {
                put(base, {u0, n == 2 ? (v0 + v1) * .5 : v0});
                put(base + 1, {u1, n == 2 ? (v0 + v1) * .5 : v0});
                if (n > 2) put(base + 2, {n == 3 ? (u0 + u1) * .5 : u1, v1});
                if (n > 3) put(base + 3, {u0, v1});
            } else for (size_t k = 0; k < n; ++k) {
                const f64 t = -kPiD / 2 + k * 2 * kPiD / n;
                put(base + k, {(u0 + u1) * .5 + std::cos(t) * (u1 - u0) * .48,
                              (v0 + v1) * .5 + std::sin(t) * (v1 - v0) * .48});
            }
        } else if (f.method == Atlas) {
            center = {center.x / n, center.y / n, center.z / n};
            Vec3d u = point(1) - point(0), v{};
            const f64 len = length(normal);
            if (len < 1e-12) {
                if (length(u) > 0) u = u * (1 / length(u));
                v = perpendicular(u);
            } else {
                normal = {normal.x / len, normal.y / len, normal.z / len};
                u = u - normal * dot(u, normal);
                const f64 d = length(u);
                u = d < 1e-10 ? perpendicular(normal) : Vec3d{u.x / d, u.y / d, u.z / d};
                v = cross(normal, u);
            }
            f64 x = INFINITY, y = INFINITY, right = -INFINITY, bottom = -INFINITY;
            for (size_t k = 0; k < n; ++k) {
                const auto p = point(k) - center;
                const Vec2d q{dot(p, u), dot(p, v)};
                if (patch) cells[off + k] = q;
                else atlas[off + k] = q;
                x = std::min(x, q.x); y = std::min(y, q.y);
                right = std::max(right, q.x); bottom = std::max(bottom, q.y);
            }
            const f64 w = std::max(1e-5, right - x), h = std::max(1e-5, bottom - y);
            area += w * h;
            rects.push_back({off, n, x, y, w, h});
        } else if (f.method == Box) {
            const f64 x = std::abs(normal.x), y = std::abs(normal.y), z = std::abs(normal.z);
            const int tile = x >= y && x >= z ? (normal.x >= 0 ? 0 : 1) :
                             y >= z ? (normal.y >= 0 ? 2 : 3) : (normal.z >= 0 ? 4 : 5);
            const f64 tw = (1 - 4 * pad) / 3, th = (1 - 3 * pad) / 2;
            const f64 ox = pad + (tile % 3) * (tw + pad), oy = pad + (tile / 3) * (th + pad);
            for (size_t k = 0; k < n; ++k) {
                const auto p = point(k);
                const f64 u = tile == 0 ? hi[2] - p.z : tile == 1 ? p.z - lo[2] : tile == 5 ? hi[0] - p.x : p.x - lo[0];
                const f64 v = tile == 2 ? p.z - lo[2] : tile == 3 ? hi[2] - p.z : hi[1] - p.y;
                put(base + k, {ox + u / denom * tw, oy + v / denom * th});
            }
        } else if (f.method == Planar) {
            for (size_t k = 0; k < n; ++k) {
                const auto p = point(k);
                put(base + k, {pad + ((axis(p, ui) - lo[ui]) / denom) * (1 - 2 * pad),
                              pad + (1 - (axis(p, vi) - lo[vi]) / denom) * (1 - 2 * pad)});
            }
        } else {
            Vec2d tri[3];
            Vec2d* loop = patch ? cells.data() + off : tri;
            f64 minU = INFINITY, maxU = -INFINITY;
            for (size_t k = 0; k < n; ++k) {
                const auto p = point(k);
                const f64 dx = axis(p, bi) - mid[bi], dy = axis(p, ai) - mid[ai], dz = axis(p, ci) - mid[ci];
                const f64 u = std::fmod(std::atan2(dz, dx) / (2 * kPiD) + 1, 1.) * f.scale;
                const f64 v = f.method == Cylindrical ? 1 - (axis(p, ai) - lo[ai]) / span[ai] :
                    .5 - std::asin(std::clamp(dy / std::max(1e-6, length(Vec3d{dx, dy, dz})), -1., 1.)) / kPiD;
                loop[k] = {u, v * f.scale};
                minU = std::min(minU, u); maxU = std::max(maxU, u);
            }
            const f64 half = .5 * f.scale;
            bool wrap = maxU - minU > half;
            if (wrap) {
                // A triangle touching a pole can span half a turn to within
                // roundoff. Shift the low longitudes only if the span shrinks
                // or stays equal, preserving the authored traversal direction.
                f64 lowMax = minU, highMin = maxU;
                for (size_t k = 0; k < n; ++k) {
                    const f64 u = loop[k].x;
                    if (u < half) lowMax = std::max(lowMax, u);
                    else highMin = std::min(highMin, u);
                }
                wrap = (lowMax + f.scale) - highMin <= maxU - minU;
            }
            for (size_t k = 0; k < n; ++k) {
                if (wrap && loop[k].x < half) loop[k].x += f.scale;
                if (!patch) put(base + k, loop[k]);
            }
        }
        off += n;
    }
    if (f.method == Atlas) {
        // Stable ties preserve authored face order, including identical charts.
        const auto order = [](const Rect& a, const Rect& b) {
            if (a.h != b.h) return a.h > b.h;
            if (a.w != b.w) return a.w > b.w;
            return a.offset < b.offset;
        };
        if (!std::is_sorted(rects.begin(), rects.end(), order)) std::sort(rects.begin(), rects.end(), order);
        const f64 target = std::max(1e-4, std::sqrt(area) * 1.18), gap = target * pad;
        f64 x = gap, y = gap, row = 0, side = 1e-5;
        for (auto& r : rects) {
            if (x > gap && x + r.w + gap > target) { x = gap; y += row + gap; row = 0; }
            r.x = x - r.x; r.y = y - r.y;
            x += r.w + gap;
            row = std::max(row, r.h);
            side = std::max({side, x, y + row + gap});
        }
        for (const auto& r : rects) {
            const size_t base = source(r.offset / 3, r.offset);
            for (size_t k = 0; k < r.length; ++k) {
                const auto p = patch ? cells[r.offset + k] : atlas[r.offset + k];
                put(base + k, {(p.x + r.x) / side, (p.y + r.y) / side});
            }
        }
    }
    if (!patch) return finite;
    for (auto p : cells) if (!std::isfinite(static_cast<f32>(p.x)) || !std::isfinite(static_cast<f32>(p.y))) return false;
    return true;
}

bool measureUv(LoopStats& result, std::span<const Vec2f> triangles,
               std::span<const std::span<const Vec2d>> cells, u64 availableBytes,
               std::span<const u32> indices, f32* coverage) {
    // Borrow the caller's triangle stream or varying-length loops. Slot rows
    // refer back to the original coordinates, so hash collisions are harmless.
    const bool indexed = !indices.empty();
    const bool mesh = indexed || !triangles.empty();
    u64 corners = indexed ? indices.size() : triangles.size();
    if (mesh && (!cells.empty() || corners % 3)) return false;
    const size_t count = mesh ? static_cast<size_t>(corners / 3) : cells.size();
    if (count > kInvalidU32 || corners > kInvalidU32) return false;
    for (const auto loop : cells) {
        if (loop.size() == 1 || loop.size() > kInvalidU32 - corners) return false;
        corners += loop.size();
    }
    if (!corners) {
        result = {{}, {1, 1}};
        if (coverage) *coverage = 0;
        return true;
    }
    const u64 slots = corners + corners / 2 + 1;
    if (slots > std::vector<u32>{}.max_size() || count > std::vector<u32>{}.max_size() ||
        slots + count + (mesh ? 0 : count + corners) > availableBytes / sizeof(u32)) return false;
    std::vector<u32> parent(count), table(static_cast<size_t>(slots), kInvalidU32);
    std::vector<u32> first(mesh ? 0 : count), owner(mesh ? 0 : static_cast<size_t>(corners));
    auto root = [&](u32 i) {
        while (parent[i] != i) { parent[i] = parent[parent[i]]; i = parent[i]; }
        return i;
    };
    const auto corner = [&](u32 row) { return triangles[indexed ? indices[row] : row]; };
    auto point = [&](u32 row) {
        if (mesh) {
            const auto p = corner(row);
            return Vec2d{p.x, p.y};
        }
        const u32 i = owner[row];
        return cells[i][row - first[i]];
    };
    // Keep both quantized coordinates as doubles. int32 aliases unrelated
    // islands beyond 21,475 UV units. At huge exponents compare exact inputs.
    auto quantize = [](f64 v) { return std::floor(v * 1e5 + .5); };
    auto same = [&](f64 key, f64 p, f64 q) { return std::isfinite(key) ? key == quantize(q) : p == q; };
    LoopStats s{{INFINITY, INFINITY}, {-INFINITY, -INFINITY}};
    f64 covered = 0;
    u32 row = 0;
    for (u32 i = 0; i < count; ++i) {
        const auto n = mesh ? 3u : static_cast<u32>(cells[i].size());
        if (!n) continue;
        if (!mesh) first[i] = row;
        parent[i] = i;
        ++s.islands;
        f64 area = 0;
        Vec2d origin{}, last{};
        for (u32 k = 0; k < n; ++k, ++row) {
            if (indexed && indices[row] >= triangles.size()) return false;
            if (!mesh) owner[row] = i;
            const auto p = point(row);
            if (!std::isfinite(p.x) || !std::isfinite(p.y)) return false;
            s.min = {std::min(s.min.x, p.x), std::min(s.min.y, p.y)};
            s.max = {std::max(s.max.x, p.x), std::max(s.max.y, p.y)};
            if (p.x < -1e-5 || p.x > 1.00001 || p.y < -1e-5 || p.y > 1.00001) ++s.outside;
            if (!k) origin = p;
            if (k > 1) area += (last.x - origin.x) * (p.y - origin.y) - (p.x - origin.x) * (last.y - origin.y);
            last = p;
            const f64 u = quantize(p.x), v = quantize(p.y);
            const u64 key = std::bit_cast<u64>(u) ^ std::rotl(std::bit_cast<u64>(v), 31);
            const auto prior = geometry::detail::findRow(table, key, row, [&](u32 j) {
                const auto q = point(j);
                return same(u, p.x, q.x) && same(v, p.y, q.y);
            });
            if (prior != row) {
                const u32 a = root(mesh ? prior / 3 : owner[prior]), b = root(i);
                if (a != b) { parent[a] = b; --s.islands; }
            }
        }
        if (area < -2e-10) ++s.flipped;
        s.area += std::abs(area) * .5;
        if (coverage && mesh) {
            const auto a = corner(row - 3), b = corner(row - 2), c = corner(row - 1);
            const f32 twice = std::abs((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x));
            if (twice >= 1e-10) covered += .5 * twice;
        }
    }
    if (!std::isfinite(s.area)) return false;
    if (coverage) *coverage = static_cast<f32>(covered);
    result = s;
    return true;
}

namespace {
struct TemplatePainter {
    const UvTemplate& l;
    std::vector<u8>& pixels;
    std::vector<Vec2d> points;
    std::vector<f64> hits;

    void blend(u32 x, u32 y, u32 color, f64 coverage = 1) {
        if (coverage <= 0 || !(color >> 24)) return;
        u8* p = pixels.data() + (size_t(y) * l.width + x) * 4;
        if (coverage >= 1 && (color >> 24) == 255) {
            std::memcpy(p, &color, 4);
            return;
        }
        const f64 a = std::min(1., coverage) * (color >> 24), b = p[3] * (1 - a / 255);
        for (unsigned k = 0; k < 3; ++k)
            p[k] = static_cast<u8>(((color >> (8 * k) & 255) * a + p[k] * b) / (a + b) + .5);
        p[3] = static_cast<u8>(a + b + .5);
    }

    // Clip the major axis before iterating. A seam outside the unit square
    // costs at most its on-screen stroke, even for very large UV coordinates.
    static u32 clip(f64 v, u32 limit) { return static_cast<u32>(std::clamp(v, 0., f64(limit))); }
    void stroke(Vec2d a, Vec2d b) {
        const bool vertical = std::abs(b.y - a.y) > std::abs(b.x - a.x);
        if (vertical) { std::swap(a.x, a.y); std::swap(b.x, b.y); }
        if (b.x < a.x) std::swap(a, b);
        const f64 dx = b.x - a.x, dy = b.y - a.y;
        if (!dx) return;
        const u32 w = vertical ? l.height : l.width, h = vertical ? l.width : l.height;
        const f64 r = .5 + .5 * (l.lineWidth > 0 ? l.lineWidth : std::max(1., l.width / 1024.));
        if (std::min(a.y, b.y) - r >= h || std::max(a.y, b.y) + r <= 0) return;
        const f64 slope = dy / dx, norm = std::sqrt(1 + slope * slope);
        const f64 offset = (a.y * b.x - b.y * a.x) / dx;
        for (u32 i = clip(a.x - r, w), end = clip(b.x + r + 1, w); i < end; ++i) {
            const f64 x = i + .5, y = x * slope + offset;
            for (u32 j = clip(y - r * norm, h), stop = clip(y + r * norm + 1, h); j < stop; ++j) {
                const f64 v = j + .5, t = (x - a.x) + (v - a.y) * slope;
                const f64 d = t < 0 ? std::hypot(x - a.x, v - a.y)
                            : t > dx + dy * slope ? std::hypot(x - b.x, v - b.y) : std::abs(y - v) / norm;
                blend(vertical ? j : i, vertical ? i : j, l.ink, r - d);
            }
        }
    }
    void fill(u32 id) {
        u32 color = 0x1fd6e25c;
        if (l.patch) {
            const f64 h = std::fmod(id * 137.508, 360.) / 60;
            auto channel = [h](int n) {
                const f64 k = std::fmod(n + h, 6.);
                return static_cast<u32>(255 * (.55 - .2475 * std::clamp(std::min(k - 1, 3 - k), -1., 1.)) + .5);
            };
            color = 0x3d000000 | channel(0) | (channel(4) << 8) | (channel(2) << 16);
        }
        f64 lo = l.height, hi = 0;
        for (auto p : points) { lo = std::min(lo, p.y); hi = std::max(hi, p.y); }
        for (u32 y = clip(lo, l.height), end = clip(hi + 1, l.height); y < end; ++y) {
            hits.clear();
            const f64 t = y + .5;
            auto a = points.back();
            for (auto b : points) {
                if ((a.y <= t) != (b.y <= t))
                    hits.push_back(a.x + (t - a.y) * (b.x - a.x) / (b.y - a.y));
                a = b;
            }
            std::sort(hits.begin(), hits.end());
            for (size_t i = 1; i < hits.size(); i += 2)
                for (u32 x = clip(hits[i-1] + .5, l.width), stop = clip(hits[i] + .5, l.width); x < stop; ++x)
                    blend(x, y, color);
        }
    }
    void label(u32 id) {
        // 3 x 5 numerals make cell IDs independent of local fonts.
        static constexpr u16 digits[] = {075557, 026227, 071747, 071717, 055711, 074717, 074757, 071111, 075757, 075717};
        char text[10];
        const auto end = std::to_chars(text, text + sizeof(text), id).ptr;
        f64 x = 0, y = 0;
        for (auto p : points) { x += p.x; y += p.y; }
        const u32 scale = std::max(2u, (l.width + 240) / 480);
        x = std::floor(x / points.size() - (end - text) * 2. * scale);
        y = std::floor(y / points.size() - 2.5 * scale);
        if (x >= l.width || y >= l.height || x + (end - text) * 4. * scale <= 0 || y + 5. * scale <= 0) return;
        for (auto p = text; p < end; ++p, x += 4 * scale)
            for (u32 k = 0; k < 15; ++k) if (digits[*p - '0'] & (1u << (14 - k))) {
                const f64 a = x + (k % 3) * scale, b = y + (k / 3) * scale;
                for (u32 j = clip(b, l.height); j < clip(b + scale, l.height); ++j)
                    for (u32 i = clip(a, l.width); i < clip(a + scale, l.width); ++i)
                        blend(i, j, 0xffffffff);
            }
    }

    bool draw(u32& elements) {
        const u64 bytes = u64(l.width) * l.height * 4;
        if (!l.width || !l.height || l.width > INT32_MAX || l.height > INT32_MAX ||
            bytes > pixels.max_size() || !std::isfinite(l.lineWidth) || l.lineWidth < 0) return false;
        if (!l.texture.empty() && (!l.textureWidth || !l.textureHeight ||
            u64(l.textureWidth) * l.textureHeight != l.texture.size() / 4 || l.texture.size() % 4)) return false;
        const size_t n = l.indices.empty() ? l.points.size() : l.indices.size();
        if (!l.patch && (!n || n % 3)) return false;
        pixels.resize(static_cast<size_t>(bytes));
        for (size_t i = 0; i < bytes; i += 4) std::memcpy(pixels.data() + i, &l.background, 4);
        if (!l.texture.empty()) {
            for (u32 y = 0; y < l.height; ++y) {
                const size_t v = ((u64(y) * 2 + 1) * l.textureHeight) / (u64(l.height) * 2);
                for (u32 x = 0; x < l.width; ++x) {
                    const size_t u = ((u64(x) * 2 + 1) * l.textureWidth) / (u64(l.width) * 2);
                    u32 color;
                    std::memcpy(&color, l.texture.data() + (v * l.textureWidth + u) * 4, 4);
                    blend(x, y, color);
                }
            }
        }
        elements = 0;
        size_t offset = 0;
        const size_t count = l.patch ? l.counts.size() : n / 3;
        for (size_t i = 0; i < count; ++i) {
            const size_t len = l.patch ? l.counts[i] : 3;
            if (!len) continue;
            if (len < 2 || len > n - offset) return false;
            points.clear();
            for (size_t k = 0; k < len; ++k, ++offset) {
                const size_t j = l.indices.empty() ? offset : l.indices[offset];
                if (j >= l.points.size()) return false;
                const Vec2f p = l.points[j];
                if (!std::isfinite(p.x) || !std::isfinite(p.y)) return false;
                points.push_back({f64(p.x) * l.width, f64(p.y) * l.height});
            }
            if (l.fill) fill(static_cast<u32>(i));
            auto a = points.back();
            for (auto b : points) { stroke(a, b); a = b; }
            if (l.patch && l.labels) label(static_cast<u32>(i));
            ++elements;
        }
        return offset == n;
    }
};
} // namespace

bool renderUvTemplate(const UvTemplate& layout, std::vector<u8>& png, u32& elements, u64 availableBytes) {
    // Leave space for both the RGBA raster and the encoded scanlines.
    if (layout.width > INT32_MAX || layout.height > INT32_MAX ||
        (u64(layout.width) * 4 + 1) * layout.height > availableBytes / 2) return false;
    std::vector<u8> rgba;
    if (!TemplatePainter{layout, rgba, {}, {}}.draw(elements)) return false;
    png = io::encodeRgbaPng(layout.width, layout.height, rgba, true);
    return !png.empty();
}

} // namespace frame::uv_tools
