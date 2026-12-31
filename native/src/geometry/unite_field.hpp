#pragma once

// Sparse scalar samples of the completed solid. Uniform bricks have no sample allocation.
// Included strictly inside namespace frame::unite_kernel in unite_kernel.cpp.

namespace unite_field {

using Sample = int16_t;
constexpr int B = 8;
constexpr int count = B * B * B;
constexpr int full = 4095;

struct Grid {
    using Brick = std::array<Sample, count>;
    int size[3], tiles[3];
    std::vector<int> map;
    std::vector<std::unique_ptr<Brick>> bricks;

    Grid(int x, int y, int z)
        : size{x, y, z}, tiles{(x + 7) / 8, (y + 7) / 8, (z + 7) / 8},
          map(static_cast<size_t>(tiles[0]) * tiles[1] * tiles[2], -full) {}

    size_t block(int x, int y, int z) const {
        return static_cast<size_t>(x) + static_cast<size_t>(tiles[0]) *
               (static_cast<size_t>(y) + static_cast<size_t>(tiles[1]) * static_cast<size_t>(z));
    }
    static int offset(int x, int y, int z) { return (x & 7) + 8 * (y & 7) + 64 * (z & 7); }

    int value(int x, int y, int z) const {
        if (static_cast<unsigned>(x) >= static_cast<unsigned>(size[0]) ||
            static_cast<unsigned>(y) >= static_cast<unsigned>(size[1]) ||
            static_cast<unsigned>(z) >= static_cast<unsigned>(size[2])) {
            return -full;
        }
        const int m = map[block(x / 8, y / 8, z / 8)];
        return m < 32768 ? m : (*bricks[static_cast<size_t>(m - 32768)])[static_cast<size_t>(offset(x, y, z))];
    }

    Brick& writable(size_t k) {
        int& m = map[k];
        if (m < 32768) {
            auto b = std::make_unique<Brick>();
            b->fill(static_cast<Sample>(m));
            m = 32768 + static_cast<int>(bricks.size());
            bricks.push_back(std::move(b));
        }
        return *bricks[static_cast<size_t>(m - 32768)];
    }

    void put(size_t k, Brick& data) {
        const int v = data[0];
        if (std::all_of(data.begin() + 1, data.end(), [&](int a) { return a == v; })) {
            map[k] = v;
            return;
        }
        writable(k) = data;
    }

    double sample(double x, double y, double z) const {
        const int a = static_cast<int>(std::floor(x));
        const int b = static_cast<int>(std::floor(y));
        const int c = static_cast<int>(std::floor(z));
        x -= a; y -= b; z -= c;
        double v = 0.0;
        for (int k = 0; k < 2; ++k)
            for (int j = 0; j < 2; ++j)
                v += (k ? z : 1.0 - z) * (j ? y : 1.0 - y) *
                     ((1.0 - x) * value(a, b + j, c + k) + x * value(a + 1, b + j, c + k));
        return v;
    }

    bool different(int x, int y, int z, int width, int reach) const {
        const int X = std::min(tiles[0] - 1, (x + width - 1 + reach) / 8);
        const int Y = std::min(tiles[1] - 1, (y + width - 1 + reach) / 8);
        const int Z = std::min(tiles[2] - 1, (z + width - 1 + reach) / 8);
        const int start = map[block(x / 8, y / 8, z / 8)];
        if (start >= 32768) return true;
        if (start > 0 && (x < reach || y < reach || z < reach ||
                          x + width + reach >= size[0] || y + width + reach >= size[1] || z + width + reach >= size[2])) {
            return true;
        }
        for (int c = std::max(0, z - reach) / 8; c <= Z; ++c)
            for (int b = std::max(0, y - reach) / 8; b <= Y; ++b)
                for (int a = std::max(0, x - reach) / 8; a <= X; ++a)
                    if (map[block(a, b, c)] != start) return true;
        return false;
    }

    bool differentBox(int x, int y, int z, int w, int h, int d, int reach) const {
        const int bx0 = std::max(0, (x - reach) >> 3);
        const int by0 = std::max(0, (y - reach) >> 3);
        const int bz0 = std::max(0, (z - reach) >> 3);
        const int bx1 = std::min(tiles[0] - 1, (x + w - 1 + reach) >> 3);
        const int by1 = std::min(tiles[1] - 1, (y + h - 1 + reach) >> 3);
        const int bz1 = std::min(tiles[2] - 1, (z + d - 1 + reach) >> 3);
        const int sx = std::min(tiles[0] - 1, std::max(0, x >> 3));
        const int sy = std::min(tiles[1] - 1, std::max(0, y >> 3));
        const int sz = std::min(tiles[2] - 1, std::max(0, z >> 3));
        const int start = map[block(sx, sy, sz)];
        if (start >= 32768) return true;
        if (start > 0 && (x < reach || y < reach || z < reach ||
                          x + w + reach >= size[0] || y + h + reach >= size[1] || z + d + reach >= size[2])) {
            return true;
        }
        for (int c = bz0; c <= bz1; ++c)
            for (int b = by0; b <= by1; ++b)
                for (int a = bx0; a <= bx1; ++a)
                    if (map[block(a, b, c)] != start) return true;
        return false;
    }

    void fillTileUniform(int px, int py, int pz, int sx, int sy, int sz, int val) {
        const int xEnd = std::min(size[0], px + sx);
        const int yEnd = std::min(size[1], py + sy);
        const int zEnd = std::min(size[2], pz + sz);
        if (xEnd <= px || yEnd <= py || zEnd <= pz) return;
        for (int bz = pz >> 3; bz < tiles[2] && bz <= ((zEnd - 1) >> 3); ++bz)
            for (int by = py >> 3; by < tiles[1] && by <= ((yEnd - 1) >> 3); ++by)
                for (int bx = px >> 3; bx < tiles[0] && bx <= ((xEnd - 1) >> 3); ++bx)
                    map[block(bx, by, bz)] = val;
    }

    void extractTile(int px, int py, int pz, int sx, int sy, int sz, int16_t* dst) const {
        const size_t total = static_cast<size_t>(sx) * static_cast<size_t>(sy) * static_cast<size_t>(sz);
        std::fill_n(dst, total, static_cast<int16_t>(-full));
        const size_t pRow = static_cast<size_t>(sx);
        const size_t pPlane = pRow * static_cast<size_t>(sy);
        const int xEnd = std::min(size[0], px + sx);
        const int yEnd = std::min(size[1], py + sy);
        const int zEnd = std::min(size[2], pz + sz);
        if (xEnd <= px || yEnd <= py || zEnd <= pz) return;
        for (int bz = pz >> 3; bz < tiles[2] && bz <= ((zEnd - 1) >> 3); ++bz) {
            const int z0 = std::max(pz, bz * 8), z1 = std::min(zEnd, (bz + 1) * 8);
            for (int by = py >> 3; by < tiles[1] && by <= ((yEnd - 1) >> 3); ++by) {
                const int y0 = std::max(py, by * 8), y1 = std::min(yEnd, (by + 1) * 8);
                for (int bx = px >> 3; bx < tiles[0] && bx <= ((xEnd - 1) >> 3); ++bx) {
                    const int x0 = std::max(px, bx * 8), x1 = std::min(xEnd, (bx + 1) * 8);
                    const int m = map[block(bx, by, bz)];
                    if (m < 32768) {
                        if (m == -full) continue;
                        for (int z = z0; z < z1; ++z) {
                            const size_t zb = static_cast<size_t>(z - pz) * pPlane;
                            for (int y = y0; y < y1; ++y) {
                                std::fill_n(dst + zb + static_cast<size_t>(y - py) * pRow + static_cast<size_t>(x0 - px),
                                            static_cast<size_t>(x1 - x0), static_cast<int16_t>(m));
                            }
                        }
                    } else {
                        const auto& br = *bricks[static_cast<size_t>(m - 32768)];
                        for (int z = z0; z < z1; ++z) {
                            const size_t zb = static_cast<size_t>(z - pz) * pPlane;
                            const int lz = (z & 7) << 6;
                            for (int y = y0; y < y1; ++y) {
                                int16_t* row = dst + zb + static_cast<size_t>(y - py) * pRow;
                                const int ly = lz | ((y & 7) << 3);
                                for (int x = x0; x < x1; ++x) row[static_cast<size_t>(x - px)] = br[static_cast<size_t>(ly | (x & 7))];
                            }
                        }
                    }
                }
            }
        }
    }

    bool packForGPU(std::vector<int32_t>& out) const {
        const size_t tileCount = static_cast<size_t>(tiles[0]) * static_cast<size_t>(tiles[1]) * static_cast<size_t>(tiles[2]);
        size_t brickCount = 0;
        for (size_t k = 0; k < tileCount; ++k) {
            const int m = map[k];
            if (m >= 32768 || (m != -full && m != full)) ++brickCount;
        }
        const U64 words = 4 + U64(tileCount) + U64(brickCount) * 256;
        ExpansionBudget budget{ExpansionBudget::remainingBytes()};
        if (words > UINT32_MAX || !budget.reserve(out, words)) return false;
        out.resize(static_cast<size_t>(words));
        out[0] = tiles[0]; out[1] = tiles[1]; out[2] = tiles[2];
        out[3] = static_cast<int32_t>(tileCount);
        int32_t nextBrick = 0;
        const size_t dataBase = 4 + tileCount;
        for (size_t k = 0; k < tileCount; ++k) {
            const int m = map[k];
            if (m == -full) {
                out[4 + k] = -1;
            } else if (m == full) {
                out[4 + k] = -2;
            } else if (m >= 32768) {
                const int32_t id = nextBrick++;
                out[4 + k] = id;
                const auto& src = *bricks[static_cast<size_t>(m - 32768)];
                const size_t dst = dataBase + (static_cast<size_t>(id) << 8);
                for (size_t i = 0; i < 512; i += 2) {
                    const uint32_t lo = static_cast<uint16_t>(src[i]);
                    const uint32_t hi = static_cast<uint16_t>(src[i + 1]);
                    out[dst + (i >> 1)] = static_cast<int32_t>(lo | (hi << 16));
                }
            } else {
                const int32_t id = nextBrick++;
                out[4 + k] = id;
                const uint32_t u = static_cast<uint16_t>(static_cast<int16_t>(m));
                const int32_t word = static_cast<int32_t>(u | (u << 16));
                const size_t dst = dataBase + (static_cast<size_t>(id) << 8);
                std::fill_n(out.data() + dst, 256, word);
            }
        }
        return true;
    }

    size_t bytes() const { return map.size() * sizeof(int) + bricks.size() * (sizeof(Brick) + sizeof(void*)); }
};

static inline Sample quantize(double v) {
    return static_cast<Sample>(std::clamp(std::round(v), -static_cast<double>(full), static_cast<double>(full)));
}

// Three-sample full weighting conserves a planar cut's sub-cell phase on the coarser lattice.
static inline std::unique_ptr<Grid> half(const Grid& src) {
    auto out = std::make_unique<Grid>((src.size[0] + 1) / 2, (src.size[1] + 1) / 2, (src.size[2] + 1) / 2);
    for (int z = 0; z < out->size[2]; z += 8)
        for (int y = 0; y < out->size[1]; y += 8)
            for (int x = 0; x < out->size[0]; x += 8) {
                const size_t k = out->block(x / 8, y / 8, z / 8);
                if (!src.different(2 * x, 2 * y, 2 * z, 16, 1)) {
                    out->map[k] = src.value(2 * x, 2 * y, 2 * z);
                    continue;
                }
                Grid::Brick data;
                for (int c = 0; c < 8; ++c)
                    for (int b = 0; b < 8; ++b)
                        for (int a = 0; a < 8; ++a) {
                            int q = 0;
                            for (int j = -1; j <= 1; ++j)
                                for (int i = -1; i <= 1; ++i) {
                                    const int px = 2 * (a + x), py = 2 * (b + y) + i, pz = 2 * (c + z) + j;
                                    q += (1 + (!i)) * (1 + (!j)) * (src.value(px - 1, py, pz) + 2 * src.value(px, py, pz) + src.value(px + 1, py, pz));
                                }
                            data[static_cast<size_t>(a + 8 * b + 64 * c)] = static_cast<Sample>(q / 64);
                        }
                out->put(k, data);
            }
    return out;
}

static inline std::unique_ptr<Grid> restoreDetail(const Grid& raw, const Grid& base, const Grid& smoothed, int step) {
    auto out = std::make_unique<Grid>(raw.size[0], raw.size[1], raw.size[2]);
    const double inv = 1.0 / step;
    for (int z = 0; z < raw.size[2]; z += 8)
        for (int y = 0; y < raw.size[1]; y += 8)
            for (int x = 0; x < raw.size[0]; x += 8) {
                const size_t k = out->block(x / 8, y / 8, z / 8);
                if (!smoothed.different(x / step, y / step, z / step, 8 / step + 2, 1) && !raw.different(x, y, z, 8, 1)) {
                    out->map[k] = smoothed.value(x / step, y / step, z / step);
                    continue;
                }
                Grid::Brick data;
                for (int c = 0; c < 8; ++c)
                    for (int b = 0; b < 8; ++b)
                        for (int a = 0; a < 8; ++a) {
                            const int X = x + a, Y = y + b, Z = z + c;
                            const double px = X * inv, py = Y * inv, pz = Z * inv;
                            double v = smoothed.sample(px, py, pz);
                            const double low = base.sample(px, py, pz);
                            const int fine = raw.value(X, Y, Z);
                            const double retain = std::clamp((std::abs(low) / full - 0.55) / 0.4, 0.0, 1.0);
                            if (low * fine < 0.0 || std::abs(fine) < full) v += retain * (static_cast<double>(fine) - low);
                            data[static_cast<size_t>(a + 8 * b + 64 * c)] = quantize(v);
                        }
                out->put(k, data);
            }
    return out;
}

} // namespace unite_field

struct Volume {
    unite_field::Grid raw;
    std::unique_ptr<unite_field::Grid> filtered;
    std::unique_ptr<unite_field::Grid> coarse, working;
    std::unique_ptr<unite_field::Grid> restoreBase, restoreSmooth;
    int step = 1;
    int restoreStep = 1;
    std::unique_ptr<unite_mdc::HermiteState> hermite;
    const unite_field::Grid& base() const { return coarse ? *coarse : raw; }
    Volume(int x, int y, int z);
    ~Volume();
    const unite_field::Grid& field() const { return filtered ? *filtered : raw; }
};

Volume* begin_volume(int x, int y, int z);
void end_volume(Volume* v);

void volume_slab(Volume* v, const int16_t* field, int first, int layers) {
    if (!v || !field || first < 0 || layers <= 0 || first > v->raw.size[2] || layers > v->raw.size[2] - first) return;
    auto& g = v->raw;
    const int nx = g.size[0], ny = g.size[1];
    for (int z = first; z < first + layers; ++z)
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; x += 8) {
                const auto* src = field + x + static_cast<size_t>(nx) * (y + static_cast<size_t>(ny) * (z - first));
                const int n = std::min(8, nx - x);
                const int sVal = src[0];
                const size_t k = g.block(x / 8, y / 8, z / 8);
                if (!(y & 7) && !(z & 7)) g.map[k] = sVal;
                if (g.map[k] == sVal && std::all_of(src + 1, src + n, [&](int s) { return s == sVal; })) continue;
                auto& b = g.writable(k);
                std::copy_n(src, n, b.begin() + g.offset(x, y, z));
            }
}

int begin_filter(Volume* v, double radius) {
    if (!v) return 1;
    v->filtered.reset();
    v->coarse.reset();
    v->working.reset();
    v->step = 1;
    if (!std::isfinite(radius) || radius <= 0.0) return 1;
    while (radius / v->step > 8.0 && v->step < std::max({v->raw.size[0], v->raw.size[1], v->raw.size[2]})) {
        v->coarse = unite_field::half(v->base());
        v->step *= 2;
    }
    const auto& g = v->base();
    v->working = std::make_unique<unite_field::Grid>(g.size[0], g.size[1], g.size[2]);
    return v->step;
}

int filter_tile(Volume* v, int x, int y, int z, int w, int h, int d, int pad, int16_t* dst) {
    if (!v || !v->working || !dst || w <= 0 || h <= 0 || d <= 0 || pad < 0) return 0;
    const auto& g = v->base();
    if (x < 0 || y < 0 || z < 0 || x >= g.size[0] || y >= g.size[1] || z >= g.size[2]) return 0;
    auto& out = *v->working;
    const int maxX = std::min(g.tiles[0] - 1, (x + w - 1 + pad) / 8);
    const int maxY = std::min(g.tiles[1] - 1, (y + h - 1 + pad) / 8);
    const int maxZ = std::min(g.tiles[2] - 1, (z + d - 1 + pad) / 8);
    const int flat = g.value(x, y, z);
    bool uniform = flat < 0 || (x >= pad && y >= pad && z >= pad &&
                                x + w + pad < g.size[0] && y + h + pad < g.size[1] && z + d + pad < g.size[2]);
    for (int c = std::max(0, z - pad) / 8; c <= maxZ && uniform; ++c)
        for (int b = std::max(0, y - pad) / 8; b <= maxY && uniform; ++b)
            for (int a = std::max(0, x - pad) / 8; a <= maxX; ++a)
                if (g.map[g.block(a, b, c)] != flat) { uniform = false; break; }
    if (uniform) {
        for (int c = z / 8; c < std::min((z + d) / 8, g.tiles[2]); ++c)
            for (int b = y / 8; b < std::min((y + h) / 8, g.tiles[1]); ++b)
                for (int a = x / 8; a < std::min((x + w) / 8, g.tiles[0]); ++a)
                    out.map[out.block(a, b, c)] = flat;
        return 0;
    }
    const int nx = w + 2 * pad, ny = h + 2 * pad;
    for (int c = 0; c < d + 2 * pad; ++c)
        for (int b = 0; b < ny; ++b) {
            const int Y = y + b - pad, Z = z + c - pad;
            auto* row = dst + static_cast<size_t>(nx) * (b + static_cast<size_t>(ny) * c);
            int i = 0;
            while (i < nx) {
                const int X = x + i - pad;
                int len = std::min(8 - (X & 7), nx - i);
                int m = -unite_field::full;
                if (X >= 0 && X < g.size[0] &&
                    static_cast<unsigned>(Y) < static_cast<unsigned>(g.size[1]) &&
                    static_cast<unsigned>(Z) < static_cast<unsigned>(g.size[2])) {
                    len = std::min(len, g.size[0] - X);
                    m = g.map[g.block(X / 8, Y / 8, Z / 8)];
                }
                if (m < 32768) std::fill_n(row + i, len, static_cast<int16_t>(m));
                else std::copy_n(g.bricks[static_cast<size_t>(m - 32768)]->data() + g.offset(X, Y, Z), len, row + i);
                i += len;
            }
        }
    return 1;
}

void accept_filter_tile(Volume* v, int x, int y, int z, int w, int h, int d, const int16_t* src) {
    if (!v || !v->working || !src || x < 0 || y < 0 || z < 0 || w <= 0 || h <= 0 || d <= 0) return;
    auto& g = *v->working;
    for (int c = 0; c < d && c + z < g.size[2]; c += 8)
        for (int b = 0; b < h && b + y < g.size[1]; b += 8)
            for (int a = 0; a < w && a + x < g.size[0]; a += 8) {
                unite_field::Grid::Brick brick;
                for (int k = 0; k < 8; ++k)
                    for (int j = 0; j < 8; ++j)
                        std::copy_n(src + (a + static_cast<size_t>(w) * (b + j + static_cast<size_t>(h) * (c + k))),
                                    8, brick.data() + 8 * j + 64 * k);
                g.put(g.block((a + x) / 8, (b + y) / 8, (c + z) / 8), brick);
            }
}

void finish_filter(Volume* v) {
    if (!v) return;
    if (!v->working) {
        v->coarse.reset();
        v->working.reset();
        v->step = 1;
        return;
    }
    if (v->step == 1) v->filtered = std::move(v->working);
    else if (v->coarse) v->filtered = unite_field::restoreDetail(v->raw, *v->coarse, *v->working, v->step);
    v->coarse.reset();
    v->working.reset();
    v->step = 1;
}

size_t volume_bytes(const Volume* v) {
    if (!v) return 0u;
    return v->raw.bytes() + (v->filtered ? v->filtered->bytes() : 0);
}

int contour_volume(Surface* s, const Volume* v, double ox, double oy, double oz, double pitch, unsigned optimization) {
    if (!s || !v || !std::isfinite(pitch) || !(pitch > 0.0)) return 1;
    const auto& g = v->field();
    const int width = optimization ? unite_contour::blockSize(optimization) : 16;
    const int row = width + 1;
    std::vector<int16_t> samples(static_cast<size_t>(row) * row * row);
    const Axes axes{{ox, oy, oz}, pitch, {nullptr, nullptr, nullptr}};
    std::unique_ptr<unite_contour::Tile> tile;
    if (optimization) {
        const double t = static_cast<double>(optimization) / 100.0;
        tile = std::make_unique<unite_contour::Tile>(*s, samples.data(), row, row, axes, width, 0.006 + 0.64 * t * t, optimization);
    }
    for (int z = 0; z < g.size[2] - 1; z += width)
        for (int y = 0; y < g.size[1] - 1; y += width)
            for (int x = 0; x < g.size[0] - 1; x += width) {
                if (!g.different(x, y, z, width + 1, 0)) continue;
                const int nx = std::min(row, g.size[0] - x);
                const int ny = std::min(row, g.size[1] - y);
                const int nz = std::min(row, g.size[2] - z);
                const int stride = tile ? row : nx;
                const int plane = stride * (tile ? row : ny);
                for (int k = 0; k < nz; ++k)
                    for (int j = 0; j < ny; ++j) {
                        auto* dst = samples.data() + static_cast<size_t>(k) * plane + static_cast<size_t>(j) * stride;
                        for (int i = 0; i < nx;) {
                            const int X = x + i;
                            const int len = std::min(8 - (X & 7), nx - i);
                            const int m = g.map[g.block(X / 8, (y + j) / 8, (z + k) / 8)];
                            if (m < 32768) std::fill_n(dst + i, len, static_cast<int16_t>(m));
                            else std::copy_n(g.bricks[static_cast<size_t>(m - 32768)]->data() + g.offset(X, y + j, z + k), len, dst + i);
                            i += len;
                        }
                    }
                if (tile) {
                    tile->first[0] = x; tile->first[1] = y; tile->first[2] = z;
                    tile->size[0] = nx - 1; tile->size[1] = ny - 1; tile->size[2] = nz - 1;
                    if (!tile->emit()) return 1;
                } else if (regular_grid(s, samples.data(), nx, ny, nz, x, y, z, axes)) {
                    return 1;
                }
            }
    return 0;
}
