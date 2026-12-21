#pragma once

// Global contour fitting. The edge link and oriented triangle checks protect
// tunnels and adjoining sheets when eliminating a crossing shared by tiles.
// Included strictly inside namespace frame::unite_kernel in unite_kernel.cpp.

namespace unite_surface {

static inline U nextCorner(U c) { return c % 3 == 2 ? c - 2 : c + 1; }
static inline U prevCorner(U c) { return c % 3 == 0 ? c + 2 : c - 1; }

struct Rings {
    std::vector<U> head, next;
    explicit Rings(size_t n, const std::vector<U>& t) : head(n, none), next(t.size()) {
        for (U i = 0; i < static_cast<U>(t.size()); ++i) {
            next[i] = head[t[i]];
            head[t[i]] = i;
        }
    }
};

struct Features {
    std::vector<V> face;
    std::vector<unsigned char> sharp;
    Features(const std::vector<V>& p, const std::vector<U>& t) : face(t.size() / 3), sharp(p.size()) {
        measure(p, t);
    }
    void measure(const std::vector<V>& p, const std::vector<U>& t) {
        std::vector<V> axis(p.size());
        for (U i = 0; i < static_cast<U>(t.size()); i += 3) {
            const D n = unit(normal(p[t[i]], p[t[i + 1]], p[t[i + 2]]));
            face[i / 3] = vertex(n);
            for (int j = 0; j < 3; ++j) {
                auto& a = axis[t[i + j]];
                a = vertex(add(val(a), n));
            }
        }
        for (auto& a : axis) a = vertex(unit(val(a)));
        constexpr double cone = 0.9271838545667874; // cos(22 degrees)
        for (U i = 0; i < static_cast<U>(t.size()); ++i) {
            if (dot(val(face[i / 3]), val(axis[t[i]])) < cone) sharp[t[i]] = 1;
        }
    }
};

struct Quadric {
    float xx = 0, yy = 0, zz = 0, xy = 0, xz = 0, yz = 0, bx = 0, by = 0, bz = 0, c = 0, w = 0;
    void plane(D n) {
        xx += static_cast<float>(n.x * n.x); yy += static_cast<float>(n.y * n.y); zz += static_cast<float>(n.z * n.z);
        xy += static_cast<float>(n.x * n.y); xz += static_cast<float>(n.x * n.z); yz += static_cast<float>(n.y * n.z);
        w += 1.0f;
    }
    D product(D d) const {
        return {xx * d.x + xy * d.y + xz * d.z,
                xy * d.x + yy * d.y + yz * d.z,
                xz * d.x + yz * d.y + zz * d.z};
    }
    double error(D d) const {
        return dot(d, product(d)) + 2.0 * (bx * d.x + by * d.y + bz * d.z) + c;
    }
    void absorb(const Quadric& q, D displacement) {
        const D ad = q.product(displacement);
        c += static_cast<float>(q.error(displacement));
        bx += q.bx + static_cast<float>(ad.x);
        by += q.by + static_cast<float>(ad.y);
        bz += q.bz + static_cast<float>(ad.z);
        xx += q.xx; yy += q.yy; zz += q.zz; xy += q.xy; xz += q.xz; yz += q.yz; w += q.w;
    }
};

struct Reference {
    const unite_field::Grid* grid;
    D origin;
    double pitch;
    bool fits(D point, D nrm, double limit) const {
        const D u = scale(sub(point, origin), 1.0 / pitch);
        const int x = static_cast<int>(std::floor(u.x));
        const int y = static_cast<int>(std::floor(u.y));
        const int z = static_cast<int>(std::floor(u.z));
        const double t[] = {u.x - x, u.y - y, u.z - z};
        double d = 0.0;
        D g{};
        for (int k = 0; k < 2; ++k)
            for (int j = 0; j < 2; ++j)
                for (int i = 0; i < 2; ++i) {
                    const double f = grid->value(x + i, y + j, z + k);
                    const double a = i ? t[0] : 1.0 - t[0];
                    const double b = j ? t[1] : 1.0 - t[1];
                    const double c = k ? t[2] : 1.0 - t[2];
                    d += a * b * c * f;
                    g.x += (i ? 1.0 : -1.0) * b * c * f;
                    g.y += a * (j ? 1.0 : -1.0) * c * f;
                    g.z += a * b * (k ? 1.0 : -1.0) * f;
                }
        const double lenSq = dot(g, g), align = dot(g, nrm);
        if (lenSq <= 1.0 || d * d > limit * limit * lenSq || align >= 0.0 || align * align < 0.65 * lenSq * dot(nrm, nrm)) {
            return false;
        }
        if (d * d <= 0.025 * 0.025 * lenSq) return true;
        const D foot = sub(u, scale(g, d / lenSq));
        const D axis = unit(g);
        const D tangent = unit(cross(axis, std::abs(axis.x) < 0.8 ? D{1, 0, 0} : D{0, 1, 0}));
        const D second = cross(axis, tangent);
        for (D v : {tangent, second}) {
            for (double sign : {-1.5, 1.5}) {
                const D probe = add(foot, scale(v, sign));
                if (std::abs(grid->sample(probe.x, probe.y, probe.z)) > 0.04 * unite_field::full) return true;
            }
        }
        return false;
    }
};

static inline U optimize(std::vector<V>& p, std::vector<U>& t, Rings& rings, const Features& f,
                         const Reference& reference, unsigned percent) {
    const double pitch = reference.pitch;
    size_t remaining = t.size() / 3;
    if (remaining <= 4) return 0;
    std::vector<Quadric> quadrics(p.size());
    std::vector<U> degree(p.size()), marked(p.size(), none);
    for (U i = 0; i < static_cast<U>(t.size()); ++i) {
        quadrics[t[i]].plane(val(f.face[i / 3]));
        ++degree[t[i]];
    }
    const double inv = 1.0 / pitch;
    const double tolerance = percent ? 0.006 + 0.64 * std::pow(static_cast<double>(percent) / 100.0, 2.0) : 1.e-6;
    const double tolerance2 = tolerance * tolerance;
    const double sampleLimit = std::min(0.18, tolerance);
    U collapsed = 0, stamp = 0;
    for (U pass = 0; pass < 12 && remaining > 4; ++pass) {
        const U previous = collapsed;
        for (U k = 0; k < static_cast<U>(p.size()) && remaining > 4; ++k) {
            const U a = (pass % 2) ? static_cast<U>(p.size() - 1 - k) : k;
            if (degree[a] < 3 || degree[a] > 40) continue;
            const D point = val(p[a]);
            U b = none;
            double best = kInf;
            for (U edge = rings.head[a]; edge != none; edge = rings.next[edge]) {
                if (t[edge] == none) continue;
                const U candidate = t[nextCorner(edge)];
                if (degree[candidate] > 40 || (f.sharp[a] && !f.sharp[candidate])) continue;
                const D d = scale(sub(val(p[candidate]), point), inv);
                const double error = std::max(0.0, quadrics[a].error(d)) / quadrics[a].w;
                if (error > (f.sharp[a] ? 1.e-12 : tolerance2)) continue;
                const double score = error + 1.e-5 * dot(d, d);
                if (score < best) { best = score; b = candidate; }
            }
            if (b == none) continue;
            U opposite[2]{}, removed[2]{}, uses = 0;
            bool safe = true;
            ++stamp;
            for (U edge = rings.head[a]; edge != none; edge = rings.next[edge]) {
                if (t[edge] == none) continue;
                const U u = t[nextCorner(edge)], v = t[prevCorner(edge)];
                marked[u] = marked[v] = stamp;
                if (u == b || v == b) {
                    if (uses == 2) { safe = false; break; }
                    opposite[uses] = (u == b) ? v : u;
                    removed[uses++] = edge - edge % 3;
                    continue;
                }
                const D old = normal(p[a], p[u], p[v]), now = normal(p[b], p[u], p[v]);
                const double alignment = dot(old, now);
                if (alignment <= 1.e-4 * dot(old, old) || alignment * alignment < 0.25 * dot(old, old) * dot(now, now)) {
                    safe = false; break;
                }
                const D d = sub(val(p[b]), point);
                const double shift2 = std::pow(dot(old, d), 2.0) / (dot(old, old) * pitch * pitch);
                if (shift2 > (f.sharp[a] ? 1.e-12 : tolerance2)) { safe = false; break; }
                if (shift2 > 1.e-12) {
                    const D dest = val(p[b]), left = val(p[u]), right = val(p[v]);
                    if (!reference.grid ||
                        !reference.fits(scale(add(add(dest, left), right), 1.0 / 3.0), now, sampleLimit) ||
                        !reference.fits(scale(add(dest, left), 0.5), now, sampleLimit) ||
                        !reference.fits(scale(add(dest, right), 0.5), now, sampleLimit)) {
                        safe = false; break;
                    }
                }
            }
            if (!safe || uses != 2 || opposite[0] == opposite[1] || (degree[a] == 3 && degree[b] == 3)) continue;
            for (U edge = rings.head[b]; edge != none; edge = rings.next[edge]) {
                if (t[edge] != none) {
                    const U v = t[nextCorner(edge)];
                    if (marked[v] == stamp && v != opposite[0] && v != opposite[1]) { safe = false; break; }
                }
            }
            if (!safe) continue;
            for (U i : removed) t[i] = t[i + 1] = t[i + 2] = none;
            for (U edge = rings.head[a]; edge != none;) {
                const U next = rings.next[edge];
                if (t[edge] != none) {
                    t[edge] = b;
                    rings.next[edge] = rings.head[b];
                    rings.head[b] = edge;
                }
                edge = next;
            }
            rings.head[a] = none;
            degree[b] = degree[b] + degree[a] - 4;
            degree[a] = 0;
            --degree[opposite[0]];
            --degree[opposite[1]];
            quadrics[b].absorb(quadrics[a], scale(sub(val(p[b]), point), inv));
            remaining -= 2;
            ++collapsed;
        }
        if (previous == collapsed) break;
    }
    if (collapsed) compact(p, t);
    return collapsed;
}

static inline U improveDiagonals(const std::vector<V>& p, std::vector<U>& t, const Reference& field, bool curved) {
    std::vector<unsigned char> used(p.size());
    U changed = 0;
    auto shape = [](D n, D e, D f) {
        const D g = sub(e, f);
        const double sum = dot(e, e) + dot(f, f) + dot(g, g);
        return dot(n, n) / (sum * sum);
    };
    for (int pass = 0; pass < 4; ++pass) {
        Rings rings(p.size(), t);
        std::fill(used.begin(), used.end(), static_cast<unsigned char>(0));
        const U before = changed;
        for (U c = 0; c < static_cast<U>(t.size()); ++c) {
            const U a = t[c], b = t[nextCorner(c)], l = t[prevCorner(c)];
            if (a >= b || used[a] || used[b] || used[l]) continue;
            U mate = rings.head[b];
            while (mate != none && t[nextCorner(mate)] != a) mate = rings.next[mate];
            if (mate == none) continue;
            const U r = t[prevCorner(mate)];
            if (used[r] || l == r) continue;
            const D A = val(p[a]), B = val(p[b]), L = val(p[l]), R = val(p[r]);
            const D ab = sub(B, A), al = sub(L, A), br = sub(R, B);
            const D left = cross(ab, al), right = cross(scale(ab, -1.0), br);
            const double ll = dot(left, left), rr = dot(right, right), both = dot(left, right);
            if (both <= 0.0 || both * both < 0.97 * ll * rr) continue;
            const double previous = std::min(shape(left, ab, al), shape(right, scale(ab, -1.0), br));
            if (previous > 0.04) continue;
            const D lr = sub(R, L), lb = sub(B, L), ra = sub(A, R);
            const D n = cross(lr, lb), m = cross(scale(lr, -1.0), ra);
            if (dot(n, left) <= 0.0 || dot(m, right) <= 0.0) continue;
            const double nextVal = std::min(shape(n, lr, lb), shape(m, scale(lr, -1.0), ra));
            if (nextVal < previous * 1.35) continue;
            bool exists = false;
            for (U e = rings.head[l]; e != none; e = rings.next[e]) {
                if (t[nextCorner(e)] == r) { exists = true; break; }
            }
            if (exists) continue;
            const double h = dot(left, sub(R, A));
            const double offset = h * h / (ll * field.pitch * field.pitch);
            if (offset > 1.e-12) {
                if (!curved || offset > 0.025 * 0.025 || !field.grid ||
                    !field.fits(scale(add(L, R), 0.5), n, 0.04) ||
                    !field.fits(scale(add(add(L, R), B), 1.0 / 3.0), n, 0.04) ||
                    !field.fits(scale(add(add(L, R), A), 1.0 / 3.0), m, 0.04)) {
                    continue;
                }
            }
            t[c] = l; t[nextCorner(c)] = r; t[prevCorner(c)] = b;
            t[mate] = r; t[nextCorner(mate)] = l; t[prevCorner(mate)] = a;
            used[a] = used[b] = used[l] = used[r] = 1;
            ++changed;
        }
        if (changed == before) break;
    }
    return changed;
}

#include "geometry/unite_regions.hpp"

} // namespace unite_surface

unsigned refine_contour(Surface* s, const Volume* volume, double ox, double oy, double oz,
                        double pitch, unsigned percent, U* regionCounts) {
    if (regionCounts) regionCounts[0] = regionCounts[1] = 0;
    if (s->indices.empty()) return 0;
    using namespace unite_surface;
    auto& p = s->vertices.points;
    auto& t = s->indices;
    if (!s->referenceFaces) s->referenceFaces = static_cast<U>(t.size() / 3);
    const Reference field{volume ? &volume->field() : nullptr, {ox, oy, oz}, pitch};
    unsigned removed, planar;
    {
        RegionMesher regions(p, t, field, percent);
        regions.simplifyPlanes();
        planar = regions.planarRemoved;
    }
    {
        Rings ring(p.size(), t);
        Features features(p, t);
        removed = optimize(p, t, ring, features, field, percent);
    }
    {
        RegionMesher regions(p, t, field, percent);
        regions.build();
        if (regionCounts) {
            regionCounts[0] = planar + regions.planarRemoved;
            regionCounts[1] = regions.stripRemoved;
        }
    }
    improveDiagonals(p, t, field, percent > 0);
    return removed;
}
