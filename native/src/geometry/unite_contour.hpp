#pragma once

// Fit single-sheet patches directly to the crossings of the implicit boundary.
// A failed fit subdivides its spatial block. Unit cells retain the saddle decider.
// Included strictly inside namespace frame::unite_kernel in unite_kernel.cpp.

namespace unite_contour {

using unite_surface::add;
using unite_surface::scale;
using unite_surface::unit;

struct Bounds { int lo[3], hi[3]; };
struct Segment { int edge, neighbor; };
struct Patch {
    std::vector<Segment> loop;
    std::vector<int> outline;
    D center, normal;
};

// One face per unit-cell contour loop. Its interior has no edges yet. Shared
// LDI crossings can be eliminated along the sheet before choosing diagonals.
struct CrossingFace {
    int v[12], slots, count;
    D n;
    int ring(int* out, int from = -1, int to = -1) const {
        int m = 0;
        for (int i = 0; i < slots; ++i) {
            if (v[i] >= 0) {
                const int e = (v[i] == from) ? to : v[i];
                if (!m || e != out[m - 1]) out[m++] = e;
            }
        }
        if (m > 1 && out[0] == out[m - 1]) --m;
        return m;
    }
};

struct Planes {
    double xx = 0, yy = 0, zz = 0, xy = 0, xz = 0, yz = 0, x = 0, y = 0, z = 0, c = 0, w = 0;
    void sample(D n, D p) {
        const double h = dot(n, p);
        xx += n.x * n.x; yy += n.y * n.y; zz += n.z * n.z;
        xy += n.x * n.y; xz += n.x * n.z; yz += n.y * n.z;
        x -= n.x * h; y -= n.y * h; z -= n.z * h; c += h * h; w += 1.0;
    }
    double error(D p) const {
        return std::max(0.0, c + p.x * (xx * p.x + 2.0 * (xy * p.y + xz * p.z + x))
                               + p.y * (yy * p.y + 2.0 * (yz * p.z + y))
                               + p.z * (zz * p.z + 2.0 * z));
    }
    void absorb(const Planes& b) {
        xx += b.xx; yy += b.yy; zz += b.zz; xy += b.xy; xz += b.xz; yz += b.yz;
        x += b.x; y += b.y; z += b.z; c += b.c; w += b.w;
    }
};

struct Tile {
    Surface& surface;
    const int16_t* field;
    const Axes& axes;
    int row, plane, first[3]{}, size[3]{}, stride[3], gridStride[3];
    double tolerance;
    unsigned strength;
    std::vector<unsigned char> masks;
    std::vector<int> owner, stamp, link, neighbor, used, boundary;
    std::vector<D> positions;
    std::vector<V> world;
    std::vector<Patch> patches;
    std::vector<CrossingFace> faces;
    std::vector<int> head, incidence, marks, emitted;
    std::vector<unsigned char> locked, border;
    std::vector<Planes> planes;
    std::vector<U64> edgeKeys;
    std::vector<unsigned char> edgeDirections;
    std::vector<size_t> occupied;
    int generation = 0;
    D origin{};

    Tile(Surface& s, const int16_t* f, int nx, int ny, const Axes& a, int block, double error, unsigned percent)
        : surface(s), field(f), axes(a), row(nx), plane(nx * ny),
          stride{1, block + 1, (block + 1) * (block + 1)},
          gridStride{1, nx, nx * ny}, tolerance(error), strength(percent) {
        const size_t n = static_cast<size_t>(stride[2]) * static_cast<size_t>(block + 1);
        masks.resize(n); owner.resize(n); stamp.resize(3 * n); link.resize(3 * n); neighbor.resize(3 * n);
        positions.resize(3 * n); world.resize(3 * n); head.resize(3 * n); marks.resize(3 * n); emitted.resize(3 * n);
        locked.resize(3 * n); border.resize(3 * n); planes.resize(3 * n);
    }

    int index(int x, int y, int z) const { return x + stride[1] * y + stride[2] * z; }

    void values(int x, int y, int z, int* f) const {
        const auto* p = field + x + y * row + z * plane;
        for (int i = 0; i < 8; ++i) f[i] = p[corners[i][0] + corners[i][1] * row + corners[i][2] * plane];
    }

    int cut(int x, int y, int z, int edge) {
        const int axis = edge / 4;
        const auto a = corners[edges[edge][0]];
        const int xyz[] = {x + a[0], y + a[1], z + a[2]};
        const int key = 3 * index(xyz[0], xyz[1], xyz[2]) + axis;
        if (stamp[key] != generation) {
            stamp[key] = generation;
            used.push_back(key);
            link[key] = -1;
        }
        if (std::isnan(positions[key].x)) {
            const auto* p = field + xyz[0] + row * xyz[1] + plane * xyz[2];
            const double t = fraction(*p, p[gridStride[axis]]);
            double v[3];
            for (int k = 0; k < 3; ++k) v[k] = axes.coordinate(k, first[k] + xyz[k], k == axis ? t : 0.0);
            const D point{v[0], v[1], v[2]};
            world[key] = unite_surface::vertex(point);
            positions[key] = scale(sub(point, origin), 1.0 / axes.pitch);
        }
        return key;
    }

    bool fit(const Bounds& b) {
        const auto& tbl = getTables();
        ++generation; used.clear(); boundary.clear();
        int cells = 0, cornersTotal = 0, rays[3]{};
        for (int z = b.lo[2]; z < b.hi[2]; ++z)
            for (int y = b.lo[1]; y < b.hi[1]; ++y)
                for (int x = b.lo[0]; x < b.hi[0]; ++x) {
                    const int mask = masks[index(x, y, z)];
                    if (!mask) continue;
                    const auto& p = tbl.patterns[mask];
                    if (!p.simple) return false;
                    ++cells; cornersTotal += p.count;
                    int ids[12];
                    for (int j = 0; j < p.count; ++j) {
                        const int edge = p.loop[j];
                        ids[j] = cut(x, y, z, edge);
                        rays[edge / 4] |= (mask & (1 << edges[edge][0])) ? 1 : 2;
                    }
                    const int xyz[] = {x, y, z};
                    for (int j = 0; j < p.count; ++j) {
                        const int next = (j + 1) % p.count;
                        const int side = tbl.commonSide[p.loop[j]][p.loop[next]];
                        const int axis = 2 - side / 2;
                        const int step = (side & 1) ? 1 : -1;
                        if (xyz[axis] != ((side & 1) ? b.hi[axis] - 1 : b.lo[axis])) continue;
                        const int start = ids[j];
                        if (link[start] >= 0) return false;
                        link[start] = ids[next];
                        boundary.push_back(start);
                        const int adjacent = xyz[axis] + step;
                        neighbor[start] = (adjacent < 0 || adjacent >= size[axis]) ? -1 : index(x, y, z) + step * stride[axis];
                    }
                }
        if (cells < 3 || boundary.size() < 3 ||
            static_cast<int>(used.size()) - (cornersTotal + static_cast<int>(boundary.size())) / 2 + cells != 1) {
            return false;
        }
        int seed = boundary[0], e = seed, count = 0;
        D areaVec{}, center{};
        do {
            const int next = link[e];
            if (next < 0 || ++count > static_cast<int>(boundary.size())) return false;
            areaVec = add(areaVec, cross(positions[e], positions[next]));
            e = next;
        } while (e != seed);
        if (count != static_cast<int>(boundary.size())) return false;
        const D n = unit(areaVec);
        int axis = 0;
        for (int k = 1; k < 3; ++k) if (std::abs(at(n, k)) > std::abs(at(n, axis))) axis = k;
        if (std::abs(at(n, axis)) < 0.5 || rays[axis] == 3 || !rays[axis]) return false;
        for (int id : used) center = add(center, positions[id]);
        center = scale(center, 1.0 / static_cast<double>(used.size()));
        double nearest = kInf, offset = 0.0, lo = 0.0, hi = 0.0;
        const double fitError = std::min(tolerance, 0.045);
        for (int id : used) {
            const D v = sub(positions[id], center);
            const double d = dot(v, n);
            lo = std::min(lo, d); hi = std::max(hi, d);
            if (hi - lo > fitError) return false;
            const double radial = dot(v, v) - d * d;
            if (radial < nearest) { nearest = radial; offset = d; }
        }
        center = add(center, scale(n, offset));
        for (int id : boundary) {
            const D u = sub(positions[id], center), v = sub(positions[link[id]], center);
            if (dot(cross(u, v), n) <= 1e-10) return false;
        }
        const int label = static_cast<int>(patches.size());
        patches.emplace_back();
        auto& patch = patches.back();
        patch.center = center; patch.normal = n; patch.loop.reserve(static_cast<size_t>(count));
        e = seed;
        do { patch.loop.push_back({e, neighbor[e]}); e = link[e]; } while (e != seed);
        for (int z = b.lo[2]; z < b.hi[2]; ++z)
            for (int y = b.lo[1]; y < b.hi[1]; ++y)
                for (int x = b.lo[0]; x < b.hi[0]; ++x) owner[index(x, y, z)] = label;
        surface.fittedCells += static_cast<U>(cells);
        ++surface.patches;
        surface.regular += static_cast<U>(cells);
        return true;
    }

    void simplify(const Patch& p, std::vector<int>& out, int a, int b) {
        const int count = static_cast<int>(p.loop.size());
        const int u = p.loop[a % count].edge, v = p.loop[b % count].edge;
        if (b > a + 1) {
            const D A = positions[std::min(u, v)], B = positions[std::max(u, v)], ab = sub(B, A);
            const double l = dot(ab, ab);
            double worst = tolerance * tolerance * 0.0625;
            int split = -1, id = INT32_MAX;
            for (int j = a + 1; j < b; ++j) {
                const int key = p.loop[j % count].edge;
                const D d = sub(positions[key], A);
                const D delta = sub(d, scale(ab, l > 0.0 ? std::clamp(dot(d, ab) / l, 0.0, 1.0) : 0.0));
                const double error = dot(delta, delta);
                if (error > worst || (split >= 0 && error == worst && key < id)) {
                    worst = error; split = j; id = key;
                }
            }
            if (split >= 0) {
                simplify(p, out, a, split);
                simplify(p, out, split, b);
                return;
            }
        }
        out.push_back(u);
    }

    bool outline(Patch& p) {
        const auto& loop = p.loop;
        const int count = static_cast<int>(loop.size());
        std::vector<int> anchors;
        for (int i = 0; i < count; ++i) {
            const int a = loop[(i + count - 1) % count].neighbor;
            const int b = loop[i].neighbor;
            if (a < 0 || b < 0 || owner[a] < 0 || owner[b] < 0 || owner[a] != owner[b]) anchors.push_back(i);
        }
        if (anchors.size() < 3) return false;
        for (size_t j = 0; j < anchors.size(); ++j) {
            simplify(p, p.outline, anchors[j], j + 1 < anchors.size() ? anchors[j + 1] : anchors[0] + count);
        }
        for (size_t i = 0; i < p.outline.size(); ++i) {
            const D a = sub(positions[p.outline[i]], p.center);
            const D b = sub(positions[p.outline[(i + 1) % p.outline.size()]], p.center);
            if (dot(cross(a, b), p.normal) <= 1e-10) return false;
        }
        return true;
    }

    bool triangulate(Patch& p, bool simplified) {
        if (!simplified) {
            p.outline.clear();
            for (auto v : p.loop) p.outline.push_back(v.edge);
        }
        const auto& loop = p.outline;
        const int count = static_cast<int>(loop.size());
        auto tri = [&](V a, V b, V c) {
            const D n = unite_surface::normal(a, b, c);
            if (!(dot(n, p.normal) > 0.0)) return false;
            for (V q : {a, b, c}) surface.indices.push_back(surface.vertices.insert(q));
            return true;
        };
        if (count == 3) return tri(world[loop[0]], world[loop[1]], world[loop[2]]);
        if (count == 4) {
            auto quadArea = [&](int i) {
                const D a = positions[loop[i]], b = positions[loop[(i + 1) % 4]], c = positions[loop[(i + 2) % 4]];
                return dot(cross(sub(b, a), sub(c, a)), p.normal);
            };
            const double ac = std::min(quadArea(0), quadArea(2));
            const double bd = std::min(quadArea(1), quadArea(3));
            const int i = ac >= bd ? 0 : 1;
            if (std::max(ac, bd) > 1e-9) {
                return tri(world[loop[i]], world[loop[(i + 1) % 4]], world[loop[(i + 2) % 4]]) &&
                       tri(world[loop[i]], world[loop[(i + 2) % 4]], world[loop[(i + 3) % 4]]);
            }
        }
        const V center = unite_surface::vertex(add(origin, scale(p.center, axes.pitch)));
        for (int i = 0; i < count; ++i) {
            if (!tri(center, world[loop[i]], world[loop[(i + 1) % count]])) return false;
        }
        return true;
    }

    D area(const int* ring, int count) const {
        D a{}, o = positions[ring[0]];
        for (int j = 2; j < count; ++j) a = add(a, cross(sub(positions[ring[j - 1]], o), sub(positions[ring[j]], o)));
        return a;
    }

    int published(int e) {
        if (emitted[e] < 0) emitted[e] = static_cast<int>(surface.vertices.insert(world[e]));
        return emitted[e];
    }

    int fan(const int* ring, int count, D n) const {
        int best = -1;
        double quality = 0.0;
        for (int a = 0; a < count; ++a) {
            const D o = val(world[ring[a]]);
            double q = kInf;
            for (int k = 2; k < count; ++k) {
                if (k < count - 1 && (border[ring[a]] & border[ring[(a + k) % count]])) { q = 0.0; break; }
                const D b = sub(val(world[ring[(a + k - 1) % count]]), o);
                const D c = sub(val(world[ring[(a + k) % count]]), o);
                const double turn = dot(cross(b, c), n);
                if (!(turn > 0.0)) { q = 0.0; break; }
                q = std::min(q, turn / (dot(b, b) + dot(c, c) + dot(sub(b, c), sub(b, c))));
            }
            if (q > quality) { quality = q; best = a; }
        }
        return best;
    }

    bool graph() {
        const auto& tbl = getTables();
        faces.clear(); incidence.clear(); ++generation; used.clear();
        for (int z = 0; z < size[2]; ++z)
            for (int y = 0; y < size[1]; ++y)
                for (int x = 0; x < size[0]; ++x) {
                    const int mask = masks[index(x, y, z)];
                    if (!mask) continue;
                    const auto& p = tbl.patterns[mask];
                    auto crossing = [&](int edge) {
                        const size_t old = used.size();
                        const int e = cut(x, y, z, edge);
                        if (used.size() != old) {
                            const auto a = corners[edges[edge][0]];
                            const int v[] = {x + a[0], y + a[1], z + a[2]};
                            head[e] = emitted[e] = -1;
                            border[e] = 0; marks[e] = 0; planes[e] = {};
                            for (int k = 0; k < 3; ++k) {
                                if (k != edge / 4 && (v[k] == 0 || v[k] == size[k])) {
                                    border[e] |= static_cast<unsigned char>(1u << (2 * k + (v[k] != 0)));
                                }
                            }
                            locked[e] = border[e] != 0;
                        }
                        return e;
                    };
                    if (!p.simple) {
                        for (int k = 0; k < 12; ++k) {
                            if (((mask >> edges[k][0]) ^ (mask >> edges[k][1])) & 1) locked[crossing(k)] = 1;
                        }
                        Cell cell{first[0] + x, first[1] + y, first[2] + z, axes, {}, {}, {}, {}, {}, surface};
                        values(x, y, z, cell.f);
                        const auto before = surface.indices.size();
                        cell.build(mask);
                        if (cell.invalid) return false;
                        surface.referenceFaces += static_cast<U>((surface.indices.size() - before) / 3);
                        continue;
                    }
                    const int id = static_cast<int>(faces.size());
                    faces.emplace_back();
                    auto& face = faces.back();
                    face.count = face.slots = p.count;
                    incidence.resize(static_cast<size_t>(12) * static_cast<size_t>(id + 1));
                    for (int k = 0; k < p.count; ++k) {
                        const int e = crossing(p.loop[k]);
                        face.v[k] = e;
                        const int slot = 12 * id + k;
                        incidence[slot] = head[e];
                        head[e] = slot;
                    }
                    face.n = unit(area(face.v, face.count));
                    for (int k = 0; k < face.slots; ++k) {
                        const int e = face.v[k];
                        planes[e].sample(face.n, positions[e]);
                    }
                    ++surface.regular;
                    surface.referenceFaces += static_cast<U>(p.count - 2);
                }
        const double t = static_cast<double>(strength) / 100.0;
        const double limit = 0.012 + 0.29 * t, limit2 = limit * limit;
        const double span = 1.0 + 5.0 * t;
        const int target = static_cast<int>(static_cast<double>(used.size()) * t);
        const int num = static_cast<int>(used.size());
        int removed = 0, serial = 0;
        for (int pass = 0; pass < 6 && removed < target; ++pass) {
            const int prior = removed;
            for (int i = 0; i < num && removed < target; ++i) {
                const int a = used[(pass % 2) ? (num - 1 - i) : i];
                if (locked[a] || head[a] < 0) continue;
                int adjacent[40], count = 0;
                bool eligible = true;
                const int tag = ++serial;
                for (int slot = head[a]; slot >= 0; slot = incidence[slot]) {
                    const auto& f = faces[slot / 12];
                    if (!f.count) continue;
                    int pos = slot % 12;
                    do { pos = (pos + 1) % f.slots; } while (f.v[pos] < 0);
                    const int b = f.v[pos];
                    if (marks[b] == tag || count == 40) { eligible = false; break; }
                    marks[b] = tag; adjacent[count++] = b;
                }
                if (!eligible || count < 3) continue;
                int b = -1;
                double best = kInf;
                for (int j = 0; j < count; ++j) {
                    const int v = adjacent[j];
                    if (locked[v]) continue;
                    const D d = sub(positions[v], positions[a]);
                    const double length = dot(d, d);
                    if (length > span * span) continue;
                    double cost = planes[a].error(positions[v]) / planes[a].w;
                    if (cost > limit2) continue;
                    cost += 0.0004 * length;
                    if (cost < best) { best = cost; b = v; }
                }
                if (b < 0) continue;
                int touches = 0, opposite[2] = {-1, -1}, ring[12];
                bool safe = true;
                for (int slot = head[a]; slot >= 0 && safe; slot = incidence[slot]) {
                    const auto& f = faces[slot / 12];
                    if (!f.count) continue;
                    const int m = f.ring(ring, a, b);
                    if (m != f.count) {
                        if (touches == 2) { safe = false; break; }
                        if (m == 2) opposite[touches] = (ring[0] == b) ? ring[1] : ring[0];
                        ++touches;
                    } else if (std::count(ring, ring + m, b) > 1) {
                        safe = false; break;
                    }
                    if (m < 3) continue;
                    const D d = sub(positions[b], positions[a]);
                    if (std::abs(dot(f.n, d)) > 2.0 * limit) { safe = false; break; }
                    for (int j = 0; j < m; ++j) {
                        const D u = sub(positions[ring[(j + 1) % m]], positions[ring[j]]);
                        const D v = sub(positions[ring[(j + 2) % m]], positions[ring[(j + 1) % m]]);
                        if (dot(cross(u, v), f.n) < -1e-9) { safe = false; break; }
                    }
                    if (safe && fan(ring, m, f.n) < 0) safe = false;
                }
                if (!safe || touches != 2 || (opposite[0] >= 0 && opposite[0] == opposite[1])) continue;
                int degree = 0;
                for (int slot = head[b]; slot >= 0; slot = incidence[slot]) {
                    const auto& f = faces[slot / 12];
                    if (!f.count) continue;
                    int pos = slot % 12;
                    do { pos = (pos + 1) % f.slots; } while (f.v[pos] < 0);
                    const int v = f.v[pos];
                    ++degree;
                    if (marks[v] == tag && v != opposite[0] && v != opposite[1]) { safe = false; break; }
                }
                if (!safe || degree > 40 || (degree == 3 && count == 3 && opposite[0] >= 0 && opposite[1] >= 0)) continue;
                for (int slot = head[a]; slot >= 0;) {
                    const int next = incidence[slot];
                    auto& f = faces[slot / 12];
                    if (f.count) {
                        if (std::find(f.v, f.v + f.slots, b) != f.v + f.slots) {
                            f.v[slot % 12] = -1;
                            if (--f.count == 2) f.count = 0;
                        } else {
                            f.v[slot % 12] = b;
                            incidence[slot] = head[b];
                            head[b] = slot;
                        }
                    }
                    slot = next;
                }
                head[a] = -1;
                planes[b].absorb(planes[a]);
                ++removed;
            }
            if (removed == prior) break;
        }
        surface.omittedCrossings += static_cast<U>(removed);
        for (const auto& f : faces) {
            if (f.count) {
                int ring[12];
                const int m = f.ring(ring);
                int anchor = fan(ring, m, f.n);
                if (anchor < 0) anchor = 0;
                for (int j = 2; j < m; ++j) {
                    const int a = ring[anchor], b = ring[(anchor + j - 1) % m], c = ring[(anchor + j) % m];
                    const D n = unite_surface::normal(world[a], world[b], world[c]);
                    if (!(dot(n, n) > 0.0)) return false;
                    for (int e : {a, b, c}) surface.indices.push_back(static_cast<U>(published(e)));
                }
            }
        }
        return true;
    }

    bool validBoundary(size_t start) {
        auto& indices = surface.indices;
        auto& points = surface.vertices.points;
        const size_t length = capacity((indices.size() - start) * 2 + 1);
        if (edgeKeys.size() < length) {
            edgeKeys.resize(length);
            edgeDirections.resize(length);
        }
        occupied.clear();
        struct Clear {
            std::vector<unsigned char>& directions;
            std::vector<size_t>& slots;
            ~Clear() { for (size_t i : slots) directions[i] = 0; }
        } clear{edgeDirections, occupied};
        for (size_t i = start; i < indices.size(); i += 3) {
            for (int j = 0; j < 3; ++j) {
                const U a = indices[i + j], b = indices[i + (j + 1) % 3];
                if (a == b) return false;
                const U64 key = (U64(std::min(a, b)) << 32) | std::max(a, b);
                const unsigned char d = a < b ? 1 : 2;
                size_t k = mix(key) & (length - 1);
                while (edgeDirections[k] && edgeKeys[k] != key) k = (k + 1) & (length - 1);
                if (edgeDirections[k] & d) return false;
                if (!edgeDirections[k]) { edgeKeys[k] = key; occupied.push_back(k); }
                edgeDirections[k] |= d;
            }
        }
        float lo[3], hi[3];
        for (int k = 0; k < 3; ++k) {
            lo[k] = static_cast<float>(axes.coordinate(k, first[k]));
            hi[k] = static_cast<float>(axes.coordinate(k, first[k] + size[k]));
        }
        for (size_t k : occupied) {
            const auto a = points[edgeKeys[k] >> 32], b = points[static_cast<U>(edgeKeys[k])];
            const bool isBorder = (a.x == b.x && (a.x == lo[0] || a.x == hi[0])) ||
                                  (a.y == b.y && (a.y == lo[1] || a.y == hi[1])) ||
                                  (a.z == b.z && (a.z == lo[2] || a.z == hi[2]));
            if (isBorder == (edgeDirections[k] == 3)) return false;
        }
        return true;
    }

    bool uniform() {
        for (int z = 0; z < size[2]; ++z)
            for (int y = 0; y < size[1]; ++y)
                for (int x = 0; x < size[0]; ++x) {
                    const int mask = masks[index(x, y, z)];
                    if (!mask) continue;
                    Cell cell{first[0] + x, first[1] + y, first[2] + z, axes, {}, {}, {}, {}, {}, surface};
                    values(x, y, z, cell.f);
                    const auto before = surface.indices.size();
                    cell.build(mask);
                    if (cell.invalid) return false;
                    surface.referenceFaces += static_cast<U>((surface.indices.size() - before) / 3);
                }
        return true;
    }

    bool build() {
        const auto& tbl = getTables();
        patches.clear();
        bool active = false;
        for (int z = 0; z < size[2]; ++z)
            for (int y = 0; y < size[1]; ++y) {
                const auto* p = field + z * plane + y * row;
                auto side = [&](int x) {
                    return static_cast<int>(p[x] > 0) |
                           (static_cast<int>(p[x + row] > 0) << 1) |
                           (static_cast<int>(p[x + plane] > 0) << 2) |
                           (static_cast<int>(p[x + plane + row] > 0) << 3);
                };
                int left = side(0);
                for (int x = 0; x < size[0]; ++x) {
                    const int right = side(x + 1), id = index(x, y, z);
                    masks[id] = 0;
                    if ((left | right) != 0 && (left & right) != 15) {
                        const int mask = (left & 1) | ((right & 1) << 1) | ((right & 2) << 1) | ((left & 2) << 2) |
                                         ((left & 4) << 2) | ((right & 4) << 3) | ((right & 8) << 3) | ((left & 8) << 4);
                        masks[id] = static_cast<unsigned char>(mask);
                        owner[id] = -1;
                        active = true;
                    }
                    left = right;
                }
            }
        if (!active) return true;
        std::fill(positions.begin(), positions.end(), D{kNan, 0.0, 0.0});
        origin = {axes.coordinate(0, first[0]), axes.coordinate(1, first[1]), axes.coordinate(2, first[2])};
        if (!strength) return uniform();
        const Bounds bounds{{0, 0, 0}, {size[0], size[1], size[2]}};
        if (!fit(bounds)) return graph();
        bool simplified = true;
        for (auto& p : patches) if (!outline(p)) { simplified = false; break; }
        for (auto& p : patches) if (!triangulate(p, simplified)) return false;
        for (int z = 0; z < size[2]; ++z)
            for (int y = 0; y < size[1]; ++y)
                for (int x = 0; x < size[0]; ++x) {
                    const int id = index(x, y, z), mask = masks[id];
                    if (!mask) continue;
                    const auto& pattern = tbl.patterns[mask];
                    if (pattern.simple) surface.referenceFaces += static_cast<U>(pattern.count - 2);
                    if (owner[id] >= 0) continue;
                    Cell cell{first[0] + x, first[1] + y, first[2] + z, axes, {}, {}, {}, {}, {}, surface};
                    values(x, y, z, cell.f);
                    const size_t before = surface.indices.size();
                    cell.build(mask);
                    if (cell.invalid) return false;
                    if (!pattern.simple) surface.referenceFaces += static_cast<U>((surface.indices.size() - before) / 3);
                }
        return true;
    }

    bool emit() {
        auto& s = surface;
        const size_t start = s.indices.size();
        const U regular = s.regular, ambiguous = s.ambiguous, raw = s.referenceFaces;
        const U prevPatches = s.patches, cells = s.fittedCells, omitted = s.omittedCrossings;
        if (!build() || (start != s.indices.size() && !validBoundary(start))) {
            s.indices.resize(start);
            s.regular = regular; s.ambiguous = ambiguous; s.referenceFaces = raw;
            s.patches = prevPatches; s.fittedCells = cells; s.omittedCrossings = omitted;
            ++s.fallbackTiles;
            if (!uniform()) return false;
        }
        return true;
    }
};

static inline int blockSize(unsigned strength) { return strength < 20 ? 2 : (strength < 45 ? 4 : (strength < 65 ? 8 : 16)); }

static inline int adaptive(Surface& s, const int16_t* f, int nx, int ny, int nz, int firstZ, const Axes& axes, unsigned strength) {
    const int block = blockSize(strength);
    const double t = static_cast<double>(strength) / 100.0;
    Tile tile(s, f, nx, ny, axes, block, 0.006 + 0.64 * t * t, strength);
    for (int z = 0; z < nz - 1; z += block)
        for (int y = 0; y < ny - 1; y += block)
            for (int x = 0; x < nx - 1; x += block) {
                tile.field = f + static_cast<size_t>(z) * nx * ny + static_cast<size_t>(y) * nx + x;
                tile.first[0] = x; tile.first[1] = y; tile.first[2] = firstZ + z;
                tile.size[0] = std::min(block, nx - 1 - x);
                tile.size[1] = std::min(block, ny - 1 - y);
                tile.size[2] = std::min(block, nz - 1 - z);
                if (!tile.emit()) return 1;
            }
    return 0;
}

} // namespace unite_contour
