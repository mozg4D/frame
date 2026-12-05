#include "geometry/procedural_plants.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace frame::plants {

namespace {

struct PlantRng {
    u32 s = 29u;
    explicit PlantRng(u32 seed) : s(seed ? seed * 747796405u + 2891336453u : 0x9E3779B9u) {}
    u32 nextU32() {
        u32 x = s;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        s = x;
        return x;
    }
    f32 nextF(f32 lo = 0.0f, f32 hi = 1.0f) {
        return lo + (hi - lo) * (static_cast<f32>(nextU32() & 0x00FFFFFFu) / static_cast<f32>(0x01000000u));
    }
};

struct PlantMeshAccum {
    std::vector<Vec3f> pos;
    std::vector<u32>   idx;
    std::vector<Vec2f> cornerUvs;
    std::vector<u8>    triMatSlot; // 0 = bark, 1 = foliage

    u32 addV(Vec3f p) {
        const u32 id = static_cast<u32>(pos.size());
        pos.push_back(p);
        return id;
    }

    void addTri(u32 a, u32 b, u32 c, Vec2f ua, Vec2f ub, Vec2f uc, u8 slot) {
        idx.push_back(a); idx.push_back(b); idx.push_back(c);
        cornerUvs.push_back(ua); cornerUvs.push_back(ub); cornerUvs.push_back(uc);
        triMatSlot.push_back(slot);
    }

    // Tapered woody sleeve along polyline `pts` with radii `rad` (open sleeves grounded at Y=0!)
    void addWoodySleeve(const std::vector<Vec3f>& pts, const std::vector<f32>& rad, u32 sides,
                        bool groundedBase = false, f32 basePhaseRad = 0.0f) {
        if (pts.size() < 2 || sides < 3) return;
        std::vector<std::vector<u32>> rings(pts.size());
        Vec3f prevUp{std::cos(basePhaseRad), 0.0f, std::sin(basePhaseRad)};
        for (size_t i = 0; i < pts.size(); ++i) {
            Vec3f t = (i == 0 && groundedBase) ? Vec3f{0.0f, 1.0f, 0.0f}
                    : (i == 0) ? (pts[1] - pts[0])
                    : (i + 1 == pts.size() ? (pts[i] - pts[i - 1]) : (pts[i + 1] - pts[i - 1]));
            t = normalize(t);
            if (length(t) < 1e-5f) t = {0.0f, 1.0f, 0.0f};
            Vec3f u = prevUp - t * dot(prevUp, t);
            if (length(u) < 1e-4f) {
                u = std::abs(t.x) < 0.8f ? cross(t, {1, 0, 0}) : cross(t, {0, 1, 0});
            }
            u = normalize(u);
            prevUp = u;
            const Vec3f v = cross(t, u);
            const f32 r = std::max(rad[i], 1e-4f);
            rings[i].resize(sides);
            for (u32 k = 0; k < sides; ++k) {
                const f32 ang = (2.0f * kPiF * static_cast<f32>(k)) / static_cast<f32>(sides);
                Vec3f p = pts[i] + (u * std::cos(ang) + v * std::sin(ang)) * r;
                if (i == 0 && groundedBase) p.y = 0.0f;
                rings[i][k] = addV(p);
            }
        }
        for (size_t i = 0; i + 1 < pts.size(); ++i) {
            const f32 v0 = static_cast<f32>(i) / static_cast<f32>(pts.size() - 1);
            const f32 v1 = static_cast<f32>(i + 1) / static_cast<f32>(pts.size() - 1);
            for (u32 k = 0; k < sides; ++k) {
                const u32 nk = (k + 1u) % sides;
                const f32 u0 = static_cast<f32>(k) / static_cast<f32>(sides);
                const f32 u1 = static_cast<f32>(k + 1u) / static_cast<f32>(sides);
                addTri(rings[i][k], rings[i][nk], rings[i + 1][nk], {u0, v0}, {u1, v0}, {u1, v1}, 0u);
                addTri(rings[i][k], rings[i + 1][nk], rings[i + 1][k], {u0, v0}, {u1, v1}, {u0, v1}, 0u);
            }
        }
    }

    // Bent, width-subdivided foliage card / frond / leaf spray (slot = 1)
    void addBentFoliageCard(Vec3f origin, Vec3f dir, Vec3f sideDir, f32 len, f32 width, f32 droop, u32 segsL = 3u, u32 segsW = 2u) {
        Vec3f fwd = normalize(dir);
        Vec3f right = sideDir - fwd * dot(sideDir, fwd);
        if (length(right) < 1e-4f) right = std::abs(fwd.y) < 0.9f ? cross(fwd, {0, 1, 0}) : cross(fwd, {1, 0, 0});
        right = normalize(right);
        const Vec3f up = normalize(cross(right, fwd));

        std::vector<u32> grid((segsL + 1u) * (segsW + 1u));
        for (u32 i = 0; i <= segsL; ++i) {
            const f32 s = static_cast<f32>(i) / static_cast<f32>(segsL);
            const f32 taper = std::sin(s * kPiF * 0.92f + 0.08f);
            const f32 bendY = -droop * s * s;
            const Vec3f spine = origin + fwd * (s * len) + up * bendY;
            for (u32 j = 0; j <= segsW; ++j) {
                const f32 t = static_cast<f32>(j) / static_cast<f32>(segsW);
                const f32 wOff = (t - 0.5f) * width * taper;
                const f32 cup  = (1.0f - 4.0f * (t - 0.5f) * (t - 0.5f)) * width * 0.08f;
                grid[i * (segsW + 1u) + j] = addV(spine + right * wOff + up * cup);
            }
        }
        for (u32 i = 0; i < segsL; ++i) {
            const f32 v0 = static_cast<f32>(i) / static_cast<f32>(segsL);
            const f32 v1 = static_cast<f32>(i + 1) / static_cast<f32>(segsL);
            for (u32 j = 0; j < segsW; ++j) {
                const f32 u0 = static_cast<f32>(j) / static_cast<f32>(segsW);
                const f32 u1 = static_cast<f32>(j + 1) / static_cast<f32>(segsW);
                const u32 a = grid[i * (segsW + 1u) + j];
                const u32 b = grid[i * (segsW + 1u) + j + 1u];
                const u32 c = grid[(i + 1u) * (segsW + 1u) + j + 1u];
                const u32 d = grid[(i + 1u) * (segsW + 1u) + j];
                addTri(a, b, c, {u0, v0}, {u1, v0}, {u1, v1}, 1u);
                addTri(a, c, d, {u0, v0}, {u1, v1}, {u0, v1}, 1u);
            }
        }
    }
};

bool isGroundPreset(PlantPreset p) {
    return static_cast<u8>(p) >= static_cast<u8>(PlantPreset::Fern);
}

bool isEvergreenPreset(PlantPreset p) {
    return p == PlantPreset::Spruce || p == PlantPreset::Pine || p == PlantPreset::Palm ||
           p == PlantPreset::Fern   || p == PlantPreset::Grass || p == PlantPreset::TallGrass;
}

// Self-contained WASM-clean uncompressed RGBA PNG encoder (valid zlib stored blocks + CRC32 + Adler32)
std::vector<u8> encodeRgbaPng(u32 w, u32 h, const std::vector<u8>& rgba) {
    auto putBE32 = [](std::vector<u8>& dst, u32 v) {
        dst.push_back(static_cast<u8>((v >> 24) & 0xFFu));
        dst.push_back(static_cast<u8>((v >> 16) & 0xFFu));
        dst.push_back(static_cast<u8>((v >>  8) & 0xFFu));
        dst.push_back(static_cast<u8>( v        & 0xFFu));
    };
    auto crc32 = [](const u8* data, size_t len) -> u32 {
        u32 c = 0xFFFFFFFFu;
        for (size_t i = 0; i < len; ++i) {
            c ^= data[i];
            for (int b = 0; b < 8; ++b) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        }
        return c ^ 0xFFFFFFFFu;
    };
    auto appendChunk = [&](std::vector<u8>& dst, const char type[4], const std::vector<u8>& payload) {
        putBE32(dst, static_cast<u32>(payload.size()));
        const size_t typeOff = dst.size();
        dst.insert(dst.end(), type, type + 4);
        dst.insert(dst.end(), payload.begin(), payload.end());
        putBE32(dst, crc32(dst.data() + typeOff, 4 + payload.size()));
    };

    // Build raw filtered scanlines (filter byte 0 per row)
    const size_t rowBytes = 1u + static_cast<size_t>(w) * 4u;
    std::vector<u8> raw(rowBytes * h, 0u);
    for (u32 y = 0; y < h; ++y) {
        raw[y * rowBytes] = 0u;
        std::copy_n(&rgba[static_cast<size_t>(y) * w * 4u], static_cast<size_t>(w) * 4u, &raw[y * rowBytes + 1u]);
    }

    // Wrap raw scanlines in valid zlib stored blocks (max 65535 bytes per block) + Adler-32
    std::vector<u8> zlib;
    zlib.reserve(raw.size() + 64);
    zlib.push_back(0x78u);
    zlib.push_back(0x01u);
    u32 s1 = 1u, s2 = 0u;
    for (u8 b : raw) { s1 = (s1 + b) % 65521u; s2 = (s2 + s1) % 65521u; }
    size_t pos = 0;
    while (pos < raw.size()) {
        const size_t blk = std::min<size_t>(65535u, raw.size() - pos);
        const bool last  = (pos + blk >= raw.size());
        zlib.push_back(last ? 0x01u : 0x00u);
        const u16 len16 = static_cast<u16>(blk);
        const u16 nlen  = static_cast<u16>(~len16);
        zlib.push_back(static_cast<u8>(len16 & 0xFFu));
        zlib.push_back(static_cast<u8>((len16 >> 8) & 0xFFu));
        zlib.push_back(static_cast<u8>(nlen & 0xFFu));
        zlib.push_back(static_cast<u8>((nlen >> 8) & 0xFFu));
        zlib.insert(zlib.end(), raw.begin() + static_cast<ptrdiff_t>(pos),
                    raw.begin() + static_cast<ptrdiff_t>(pos + blk));
        pos += blk;
    }
    putBE32(zlib, (s2 << 16) | s1);

    std::vector<u8> png = {0x89u, 'P', 'N', 'G', 0x0Du, 0x0Au, 0x1Au, 0x0Au};
    std::vector<u8> ihdr;
    putBE32(ihdr, w);
    putBE32(ihdr, h);
    ihdr.push_back(8u); // bit depth
    ihdr.push_back(6u); // RGBA
    ihdr.push_back(0u); ihdr.push_back(0u); ihdr.push_back(0u);
    appendChunk(png, "IHDR", ihdr);
    appendChunk(png, "IDAT", zlib);
    appendChunk(png, "IEND", {});
    return png;
}

f32 hash2(int x, int y) {
    u32 h = static_cast<u32>(x) * 374761393u + static_cast<u32>(y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return static_cast<f32>((h ^ (h >> 16)) & 0xFFFFu) / 65535.0f;
}

f32 valueNoise2(f32 x, f32 y) {
    const int xi = static_cast<int>(std::floor(x));
    const int yi = static_cast<int>(std::floor(y));
    const f32 fx = x - static_cast<f32>(xi);
    const f32 fy = y - static_cast<f32>(yi);
    const f32 ux = fx * fx * (3.0f - 2.0f * fx);
    const f32 uy = fy * fy * (3.0f - 2.0f * fy);
    const f32 a = hash2(xi, yi),     b = hash2(xi + 1, yi);
    const f32 c = hash2(xi, yi + 1), d = hash2(xi + 1, yi + 1);
    return (a + (b - a) * ux) * (1.0f - uy) + (c + (d - c) * ux) * uy;
}

} // namespace

PlantSeasonColors computePlantSeason(PlantPreset preset, f64 dayOfYear) {
    PlantSeasonColors out{};
    out.isEvergreen = isEvergreenPreset(preset);
    const f32 day = static_cast<f32>(std::clamp(dayOfYear, 1.0, 365.0));

    // Species-specific bark color
    if (preset == PlantPreset::Birch)       out.barkRgb = {0.82f, 0.80f, 0.76f};
    else if (preset == PlantPreset::Pine)   out.barkRgb = {0.42f, 0.28f, 0.19f};
    else if (preset == PlantPreset::Palm)   out.barkRgb = {0.46f, 0.37f, 0.27f};
    else if (preset == PlantPreset::Spruce) out.barkRgb = {0.32f, 0.23f, 0.17f};
    else                                    out.barkRgb = {0.34f, 0.25f, 0.18f};

    // Base lush summer color per species
    Vec3f summer{0.23f, 0.42f, 0.15f};
    if (preset == PlantPreset::Spruce)         summer = {0.13f, 0.29f, 0.16f};
    else if (preset == PlantPreset::Pine)      summer = {0.17f, 0.33f, 0.17f};
    else if (preset == PlantPreset::Birch)     summer = {0.30f, 0.50f, 0.18f};
    else if (preset == PlantPreset::Willow)    summer = {0.32f, 0.48f, 0.20f};
    else if (preset == PlantPreset::Palm)      summer = {0.22f, 0.44f, 0.14f};
    else if (preset == PlantPreset::Grass || preset == PlantPreset::TallGrass) summer = {0.28f, 0.47f, 0.16f};
    else if (preset == PlantPreset::Lavender)  summer = {0.46f, 0.32f, 0.68f};
    else if (preset == PlantPreset::Poppy)     summer = {0.72f, 0.16f, 0.14f};
    else if (preset == PlantPreset::Daisy)     summer = {0.86f, 0.86f, 0.78f};
    else if (preset == PlantPreset::Iris)      summer = {0.38f, 0.28f, 0.72f};

    if (out.isEvergreen) {
        out.foliageRgb = summer;
        out.foliageDensity = 1.0f;
        return out;
    }

    // Deciduous seasonal cycle: Winter (bare) -> Spring (fresh green bud) -> Summer -> Autumn (gold/crimson) -> Winter
    if (day < 75.0f || day > 325.0f) {
        out.foliageDensity = 0.0f; // Deep winter: bare branches!
        out.foliageRgb = {0.42f, 0.28f, 0.14f};
    } else if (day < 135.0f) {
        const f32 t = (day - 75.0f) / 60.0f; // 0..1 spring bud-out
        out.foliageDensity = 0.25f + 0.75f * t;
        const Vec3f springBud{0.44f, 0.62f, 0.20f};
        out.foliageRgb = springBud * (1.0f - t) + summer * t;
    } else if (day <= 255.0f) {
        out.foliageDensity = 1.0f;
        out.foliageRgb = summer;
    } else {
        const f32 t = (day - 255.0f) / 70.0f; // 0..1 autumn senescence & leaf drop
        out.foliageDensity = std::clamp(1.0f - 0.85f * t * t, 0.12f, 1.0f);
        const Vec3f gold{0.76f, 0.56f, 0.12f};
        const Vec3f crimson{0.62f, 0.22f, 0.10f};
        if (t < 0.55f) {
            const f32 k = t / 0.55f;
            out.foliageRgb = summer * (1.0f - k) + gold * k;
        } else {
            const f32 k = (t - 0.55f) / 0.45f;
            out.foliageRgb = gold * (1.0f - k) + crimson * k;
        }
    }
    return out;
}

std::vector<u8> generateProceduralBarkPng(PlantPreset preset) {
    constexpr u32 kSz = 128u;
    std::vector<u8> rgba(static_cast<size_t>(kSz) * kSz * 4u);
    const PlantSeasonColors sc = computePlantSeason(preset, 172.0);
    const bool isBirch = (preset == PlantPreset::Birch);

    for (u32 y = 0; y < kSz; ++y) {
        const f32 v = static_cast<f32>(y) / static_cast<f32>(kSz);
        for (u32 x = 0; x < kSz; ++x) {
            const f32 u = static_cast<f32>(x) / static_cast<f32>(kSz);
            f32 shade = 0.85f;
            if (isBirch) {
                // White birch paper bark with dark horizontal lenticels
                const f32 base = 0.86f + 0.12f * valueNoise2(u * 12.0f, v * 20.0f);
                const f32 lent = valueNoise2(u * 6.0f, v * 42.0f);
                shade = (lent > 0.78f) ? 0.22f : base;
            } else {
                // Vertical fibrous bark ridges
                const f32 f1 = valueNoise2(u * 28.0f, v * 6.0f);
                const f32 f2 = valueNoise2(u * 56.0f + 7.0f, v * 14.0f);
                shade = 0.55f + 0.55f * (0.65f * f1 + 0.35f * f2);
            }
            const size_t o = (static_cast<size_t>(y) * kSz + x) * 4u;
            rgba[o + 0] = static_cast<u8>(std::clamp(sc.barkRgb.x * shade, 0.0f, 1.0f) * 255.0f);
            rgba[o + 1] = static_cast<u8>(std::clamp(sc.barkRgb.y * shade, 0.0f, 1.0f) * 255.0f);
            rgba[o + 2] = static_cast<u8>(std::clamp(sc.barkRgb.z * shade, 0.0f, 1.0f) * 255.0f);
            rgba[o + 3] = 255u;
        }
    }
    return encodeRgbaPng(kSz, kSz, rgba);
}

std::vector<u8> generateProceduralFoliagePng(PlantPreset preset, f64 dayOfYear) {
    constexpr u32 kSz = 128u;
    std::vector<u8> rgba(static_cast<size_t>(kSz) * kSz * 4u, 0u);
    const PlantSeasonColors sc = computePlantSeason(preset, dayOfYear);
    const bool isNeedle = (preset == PlantPreset::Spruce || preset == PlantPreset::Pine);
    const bool isBlade  = (preset == PlantPreset::Grass || preset == PlantPreset::TallGrass);
    const bool isFrond  = (preset == PlantPreset::Palm || preset == PlantPreset::Fern);

    for (u32 y = 0; y < kSz; ++y) {
        const f32 v = static_cast<f32>(y) / static_cast<f32>(kSz - 1u); // 0 = base, 1 = tip
        for (u32 x = 0; x < kSz; ++x) {
            const f32 u = static_cast<f32>(x) / static_cast<f32>(kSz - 1u);
            const f32 cx = (u - 0.5f) * 2.0f; // -1..1
            bool inside = false;
            f32 shade = 0.9f;

            if (isBlade) {
                const f32 halfW = (1.0f - v * 0.92f) * 0.65f;
                inside = (std::abs(cx) < halfW);
                shade = 0.78f + 0.30f * v - 0.12f * std::abs(cx);
            } else if (isFrond) {
                // Pinnate frond: central stem + angled side leaflets
                const bool stem = std::abs(cx) < 0.06f && v > 0.02f && v < 0.96f;
                const f32 env = std::sin(v * kPiF) * 0.92f;
                const f32 rib = std::fmod(v * 14.0f - std::abs(cx) * 2.2f + 10.0f, 1.0f);
                inside = stem || (std::abs(cx) < env && rib > 0.28f && rib < 0.85f);
                shade = stem ? 0.72f : (0.82f + 0.26f * valueNoise2(u * 18.0f, v * 18.0f));
            } else if (isNeedle) {
                // Conifer needle spray radiating along branchlet
                const f32 env = std::sin(std::clamp(v * 1.05f, 0.0f, 1.0f) * kPiF) * 0.95f;
                const f32 rib = std::fmod(v * 22.0f - std::abs(cx) * 3.5f + 20.0f, 1.0f);
                inside = (std::abs(cx) < 0.07f) || (std::abs(cx) < env && rib > 0.35f);
                shade = 0.74f + 0.34f * valueNoise2(u * 24.0f, v * 24.0f);
            } else {
                // Deciduous / flower clustered leaf spray (central twig + 5 overlapping pointed leaves!)
                const bool stem = std::abs(cx) < 0.035f && v < 0.82f;
                struct LeafDisk { f32 lx, ly, rx, ry, ang; };
                static constexpr LeafDisk kLeaves[5] = {
                    { 0.00f, 0.78f, 0.28f, 0.22f,  0.00f},
                    {-0.38f, 0.54f, 0.30f, 0.20f, -0.55f},
                    { 0.38f, 0.54f, 0.30f, 0.20f,  0.55f},
                    {-0.34f, 0.26f, 0.28f, 0.19f, -0.75f},
                    { 0.34f, 0.26f, 0.28f, 0.19f,  0.75f},
                };
                inside = stem;
                for (int li = 0; li < 5; ++li) {
                    const auto& lf = kLeaves[li];
                    const f32 dx = cx - lf.lx, dy = v - lf.ly;
                    const f32 ca = std::cos(lf.ang), sa = std::sin(lf.ang);
                    const f32 rx = (dx * ca - dy * sa) / lf.rx;
                    const f32 ry = (dx * sa + dy * ca) / lf.ry;
                    // Pointed leaf silhouette
                    const f32 d2 = rx * rx + ry * ry * (1.0f + 0.35f * std::abs(rx));
                    if (d2 <= 1.0f) {
                        inside = true;
                        const f32 vein = 1.0f - 0.14f * std::exp(-std::abs(rx) * 14.0f);
                        shade = (0.82f + 0.24f * (1.0f - d2) + 0.12f * valueNoise2(u * 16.0f, v * 16.0f)) * vein;
                    }
                }
            }

            const size_t o = (static_cast<size_t>(y) * kSz + x) * 4u;
            // Always write tinted RGB even in transparent border pixels to prevent dark halo on bilinear filtering!
            rgba[o + 0] = static_cast<u8>(std::clamp(sc.foliageRgb.x * shade, 0.0f, 1.0f) * 255.0f);
            rgba[o + 1] = static_cast<u8>(std::clamp(sc.foliageRgb.y * shade, 0.0f, 1.0f) * 255.0f);
            rgba[o + 2] = static_cast<u8>(std::clamp(sc.foliageRgb.z * shade, 0.0f, 1.0f) * 255.0f);
            rgba[o + 3] = inside ? 255u : 0u;
        }
    }
    return encodeRgbaPng(kSz, kSz, rgba);
}

const char* plantPresetId(PlantPreset p) {
    static constexpr const char* kIds[16] = {
        "bush", "spruce", "oak", "poplar", "pine", "birch", "palm", "willow",
        "fern", "shrub", "grass", "tall-grass", "daisy", "poppy", "lavender", "iris"
    };
    return kIds[std::min<u8>(static_cast<u8>(p), 15u)];
}

const char* plantPresetDisplayName(PlantPreset p) {
    static constexpr const char* kNames[16] = {
        "Large Bush", "Spruce", "Oak", "Poplar", "Pine", "Birch", "Palm", "Willow",
        "Fern", "Shrub", "Grass", "Tall Grass", "Daisies", "Poppies", "Lavender", "Irises"
    };
    return kNames[std::min<u8>(static_cast<u8>(p), 15u)];
}

bool tryParsePlantPreset(std::string_view id, PlantPreset& out) {
    if (id.empty()) return false;
    std::string norm;
    norm.reserve(id.size());
    for (char c : id) {
        if (c == '_' || c == ' ') norm.push_back('-');
        else norm.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    for (u8 i = 0; i < static_cast<u8>(PlantPreset::Count); ++i) {
        if (norm == plantPresetId(static_cast<PlantPreset>(i))) {
            out = static_cast<PlantPreset>(i);
            return true;
        }
    }
    return false;
}

PlantPreset parsePlantPreset(std::string_view id) {
    PlantPreset out = PlantPreset::Oak;
    if (tryParsePlantPreset(id, out)) return out;
    return PlantPreset::Oak;
}

PlantParams defaultPlantParams(PlantPreset preset, f64 unitScale) {
    PlantParams p{};
    p.preset = preset;
    p.unitScale = unitScale;
    switch (preset) {
    case PlantPreset::Oak:       p.heightMm = 10000; p.trunks = 1; p.spread = 86; p.coniferShape = 0;   p.branching = 76; p.crookedness = 61; p.trunkThickness = 74; p.seed = 29; break;
    case PlantPreset::Poplar:    p.heightMm = 17000; p.trunks = 1; p.spread = 19; p.coniferShape = 0;   p.branching = 79; p.crookedness = 29; p.trunkThickness = 43; p.seed = 63; break;
    case PlantPreset::Bush:      p.heightMm =  2900; p.trunks = 7; p.spread = 95; p.coniferShape = 0;   p.branching = 83; p.crookedness = 66; p.trunkThickness = 23; p.seed = 14; break;
    case PlantPreset::Spruce:    p.heightMm = 12000; p.trunks = 1; p.spread = 47; p.coniferShape = 100; p.branching = 74; p.crookedness = 18; p.trunkThickness = 41; p.seed = 38; break;
    case PlantPreset::Pine:      p.heightMm = 15500; p.trunks = 1; p.spread = 68; p.coniferShape = 100; p.branching = 55; p.crookedness = 47; p.trunkThickness = 49; p.seed = 52; break;
    case PlantPreset::Birch:     p.heightMm = 13000; p.trunks = 1; p.spread = 41; p.coniferShape = 0;   p.branching = 69; p.crookedness = 24; p.trunkThickness = 31; p.seed = 75; break;
    case PlantPreset::Palm:      p.heightMm =  8500; p.trunks = 1; p.spread = 65; p.coniferShape = 0;   p.branching = 46; p.crookedness = 37; p.trunkThickness = 43; p.seed = 91; break;
    case PlantPreset::Willow:    p.heightMm =  9500; p.trunks = 1; p.spread = 96; p.coniferShape = 0;   p.branching = 93; p.crookedness = 65; p.trunkThickness = 69; p.seed = 81; break;
    case PlantPreset::Fern:      p.heightMm =   850; p.seed = 11; break;
    case PlantPreset::Shrub:     p.heightMm =  1250; p.seed = 19; break;
    case PlantPreset::Grass:     p.heightMm =   310; p.seed = 23; break;
    case PlantPreset::TallGrass: p.heightMm =  1450; p.seed = 31; break;
    case PlantPreset::Daisy:     p.heightMm =   520; p.seed = 41; break;
    case PlantPreset::Poppy:     p.heightMm =   730; p.seed = 47; break;
    case PlantPreset::Lavender:  p.heightMm =   840; p.seed = 53; break;
    case PlantPreset::Iris:      p.heightMm =   695; p.seed = 59; break;
    default: break;
    }
    return p;
}

bool generateProceduralPlant(const PlantParams& params,
                             CanonicalMesh& outMesh,
                             u32 barkMaterialId,
                             u32 foliageMaterialId) {
    outMesh = CanonicalMesh{};
    outMesh.name = plantPresetDisplayName(params.preset);

    // Frame contract: Zero Growth or zero ground-plant Density produces empty geometry!
    const f32 growthFrac  = static_cast<f32>(std::clamp(params.growth, 0.0, 100.0) * 0.01);
    const f32 densityFrac = static_cast<f32>(std::clamp(params.density, 0.0, 100.0) * 0.01);
    const PlantSeasonColors season = computePlantSeason(params.preset, params.dayOfYear);
    const f32 effFoliageDensity = densityFrac * season.foliageDensity;
    const bool ground = isGroundPreset(params.preset);
    if (growthFrac <= 1e-4f || (ground && effFoliageDensity <= 1e-4f)) {
        outMesh.recomputeBounds();
        return true;
    }

    PlantRng rng(params.seed);
    PlantMeshAccum acc;
    const f32 H = static_cast<f32>(std::max(params.heightMm, 50.0) * params.unitScale) * (0.15f + 0.85f * growthFrac);
    const f32 spreadF = static_cast<f32>(std::clamp(params.spread, 10.0, 100.0) * 0.01);
    const f32 crookF  = static_cast<f32>(std::clamp(params.crookedness, 0.0, 100.0) * 0.01);
    const f32 thickF  = static_cast<f32>(std::clamp(params.trunkThickness, 10.0, 100.0) * 0.01);

    if (ground) {
        // Ground presets: NO woody sleeves, fixed soil anchor at Y=0!
        if (params.preset == PlantPreset::Fern) {
            const u32 fronds = std::max<u32>(3u, static_cast<u32>(std::lround(12.0f * effFoliageDensity * (0.4f + 0.6f * growthFrac))));
            for (u32 i = 0; i < fronds; ++i) {
                const f32 az = (2.0f * kPiF * static_cast<f32>(i)) / static_cast<f32>(fronds) + rng.nextF(-0.22f, 0.22f);
                const f32 elev = rng.nextF(0.42f, 0.88f);
                const Vec3f dir{std::cos(az) * std::cos(elev), std::sin(elev), std::sin(az) * std::cos(elev)};
                const Vec3f side{-std::sin(az), 0.0f, std::cos(az)};
                acc.addBentFoliageCard({0.0f, 0.0f, 0.0f}, dir, side, H * rng.nextF(0.85f, 1.15f), H * 0.28f, H * 0.35f, 5u, 2u);
            }
        } else {
            // Grass / TallGrass / Shrub / Flowers: crossed clumps anchored at Y=0
            const u32 clumps = std::max<u32>(4u, static_cast<u32>(std::lround(18.0f * effFoliageDensity)));
            const f32 footprint = H * (params.preset == PlantPreset::Shrub ? 0.55f : 0.32f);
            for (u32 i = 0; i < clumps; ++i) {
                const f32 r = std::sqrt(rng.nextF(0.0f, 1.0f)) * footprint;
                const f32 a = rng.nextF(0.0f, 2.0f * kPiF);
                const Vec3f base{r * std::cos(a), 0.0f, r * std::sin(a)};
                const f32 az = rng.nextF(0.0f, 2.0f * kPiF);
                const f32 tilt = rng.nextF(0.08f, 0.48f);
                const Vec3f dir{std::cos(az) * std::sin(tilt), std::cos(tilt), std::sin(az) * std::sin(tilt)};
                const Vec3f side{-std::sin(az), 0.0f, std::cos(az)};
                const f32 bladeW = (params.preset == PlantPreset::Grass || params.preset == PlantPreset::TallGrass)
                                       ? H * 0.07f : H * 0.22f;
                const f32 bladeLen = H * rng.nextF(0.65f, 1.12f);
                const f32 bladeDroop = H * rng.nextF(0.08f, 0.25f);
                acc.addBentFoliageCard(base, dir, side, bladeLen, bladeW, bladeDroop, 3u, 2u);
            }
        }
    } else if (params.preset == PlantPreset::Palm) {
        // Palm: curved tapering trunk + crownshaft + evenly arching fronds!
        const u32 steps = 9u;
        std::vector<Vec3f> spine(steps + 1);
        std::vector<f32> radii(steps + 1);
        const f32 baseR = H * 0.042f * (0.6f + 0.6f * thickF);
        const f32 leanA = rng.nextF(0.0f, 2.0f * kPiF);
        const f32 leanMag = H * 0.14f * crookF;
        for (u32 i = 0; i <= steps; ++i) {
            const f32 t = static_cast<f32>(i) / static_cast<f32>(steps);
            spine[i] = {std::cos(leanA) * leanMag * t * t, H * 0.85f * t, std::sin(leanA) * leanMag * t * t};
            radii[i] = baseR * (1.0f - 0.58f * t);
        }
        acc.addWoodySleeve(spine, radii, 7u, true);
        const Vec3f crown = spine.back();
        const u32 fronds = (effFoliageDensity > 1e-4f)
                               ? std::max<u32>(6u, static_cast<u32>(std::lround(14.0f * effFoliageDensity)))
                               : 0u;
        for (u32 i = 0; i < fronds; ++i) {
            const f32 az = (2.0f * kPiF * static_cast<f32>(i)) / static_cast<f32>(fronds) + rng.nextF(-0.12f, 0.12f);
            const f32 elev = rng.nextF(0.15f, 0.72f);
            const Vec3f dir{std::cos(az) * std::cos(elev), std::sin(elev), std::sin(az) * std::cos(elev)};
            const Vec3f side{-std::sin(az), 0.0f, std::cos(az)};
            acc.addBentFoliageCard(crown, dir, side, H * 0.38f, H * 0.14f, H * 0.22f, 5u, 2u);
        }
    } else {
        // Woody trees (Oak, Pine, Spruce, Birch, Poplar, Willow, Bush)
        const u32 numTrunks = std::clamp(params.trunks, 1u, 7u);
        const bool isConifer = (params.coniferShape > 50.0);
        const f32 branchF = static_cast<f32>(std::clamp(params.branching, 10.0, 100.0) * 0.01);
        const f32 baseR = H * (params.preset == PlantPreset::Bush ? 0.025f : 0.045f) * (0.5f + 0.7f * thickF);

        for (u32 ti = 0; ti < numTrunks; ++ti) {
            const f32 trunkAz = (numTrunks == 1) ? 0.0f : (2.0f * kPiF * static_cast<f32>(ti) / static_cast<f32>(numTrunks));
            const f32 trunkSpread = (numTrunks == 1) ? 0.0f : 0.28f;
            const u32 segs = 6u;
            std::vector<Vec3f> trunkPts(segs + 1);
            std::vector<f32> trunkRad(segs + 1);
            Vec3f cur{0.0f, 0.0f, 0.0f};
            for (u32 s = 0; s <= segs; ++s) {
                const f32 t = static_cast<f32>(s) / static_cast<f32>(segs);
                if (s > 0) {
                    cur.x += (std::cos(trunkAz) * trunkSpread + rng.nextF(-0.12f, 0.12f) * crookF) * (H / static_cast<f32>(segs));
                    cur.y = H * (isConifer ? 0.92f : 0.62f) * t;
                    cur.z += (std::sin(trunkAz) * trunkSpread + rng.nextF(-0.12f, 0.12f) * crookF) * (H / static_cast<f32>(segs));
                }
                trunkPts[s] = cur;
                trunkRad[s] = baseR * (1.0f - 0.78f * t);
            }
            const f32 basePhase = (numTrunks == 1) ? 0.0f : (static_cast<f32>(ti) * (2.0f * kPiF / (6.0f * static_cast<f32>(numTrunks))));
            acc.addWoodySleeve(trunkPts, trunkRad, 6u, true, basePhase);

            // Primary branches + seasonal crown foliage sprays (0 sprays in deep winter on deciduous trees!)
            const u32 numBranches = std::max<u32>(
                4u, static_cast<u32>(std::lround((isConifer ? 14.0f : 9.0f) * (0.4f + 0.6f * branchF) / std::sqrt(static_cast<f32>(numTrunks)))));
            for (u32 bi = 0; bi < numBranches; ++bi) {
                const f32 bt = isConifer ? (0.18f + 0.78f * static_cast<f32>(bi) / static_cast<f32>(numBranches))
                                         : (0.42f + 0.58f * static_cast<f32>(bi) / static_cast<f32>(numBranches));
                const size_t idx0 = std::min<size_t>(segs - 1, static_cast<size_t>(bt * static_cast<f32>(segs)));
                const f32 frac = bt * static_cast<f32>(segs) - static_cast<f32>(idx0);
                const Vec3f bOrigin = trunkPts[idx0] * (1.0f - frac) + trunkPts[idx0 + 1] * frac;
                const f32 az = static_cast<f32>(bi) * 2.3999632f + rng.nextF(-0.25f, 0.25f); // golden angle whorls!
                const f32 elev = isConifer ? rng.nextF(-0.15f, 0.25f) : rng.nextF(0.25f, 0.95f);
                const f32 taperByH = isConifer ? (1.1f - 0.85f * bt) : (0.55f + 0.45f * std::sin(bt * kPiF));
                const f32 bLen = H * 0.38f * spreadF * taperByH * rng.nextF(0.75f, 1.15f);
                const Vec3f bDir = normalize(Vec3f{std::cos(az) * std::cos(elev), std::sin(elev), std::sin(az) * std::cos(elev)});
                const Vec3f bMid = bOrigin + bDir * (bLen * 0.55f) + Vec3f{0.0f, bLen * 0.08f, 0.0f};
                const Vec3f bEnd = bOrigin + bDir * bLen + Vec3f{0.0f, params.preset == PlantPreset::Willow ? -bLen * 0.35f : bLen * 0.06f, 0.0f};

                const f32 br0 = trunkRad[idx0] * 0.58f;
                acc.addWoodySleeve({bOrigin, bMid, bEnd}, {br0, br0 * 0.55f, br0 * 0.2f}, 4u);

                if (effFoliageDensity <= 1e-4f) continue; // Bare winter branches!

                // Foliage spray cards around distal bough (elevated + oblique views)
                const u32 sprays = std::max<u32>(1u, static_cast<u32>(std::lround(4.0f * effFoliageDensity)));
                for (u32 si = 0; si < sprays; ++si) {
                    const f32 st = 0.55f + 0.45f * static_cast<f32>(si) / static_cast<f32>(sprays);
                    const Vec3f spPos = bOrigin * (1.0f - st) + bEnd * st;
                    const f32 saz = az + rng.nextF(-1.4f, 1.4f);
                    const f32 sel = rng.nextF(-0.25f, 0.85f);
                    const Vec3f sDir{std::cos(saz) * std::cos(sel), std::sin(sel), std::sin(saz) * std::cos(sel)};
                    const Vec3f sSide{-std::sin(saz), rng.nextF(-0.3f, 0.3f), std::cos(saz)};
                    const f32 cardLen = H * (isConifer ? 0.20f : 0.24f) * (0.6f + 0.5f * taperByH);
                    const f32 cardW   = cardLen * (isConifer ? 0.65f : 0.88f);
                    acc.addBentFoliageCard(spPos, sDir, sSide, cardLen, cardW,
                                           params.preset == PlantPreset::Willow ? cardLen * 0.55f : cardLen * 0.14f, 3u, 2u);
                }
            }
        }
    }

    outMesh.positions      = std::move(acc.pos);
    outMesh.indices        = std::move(acc.idx);
    outMesh.creaseAngleDeg = 44.0f;
    outMesh.hasAuthoredUv  = true;

    if (barkMaterialId != kInvalidU32 || foliageMaterialId != kInvalidU32) {
        outMesh.materialPalette = {barkMaterialId, foliageMaterialId};
        outMesh.triMaterialIds.resize(acc.triMatSlot.size());
        for (size_t i = 0; i < acc.triMatSlot.size(); ++i) {
            outMesh.triMaterialIds[i] = static_cast<u16>(acc.triMatSlot[i] + 1u);
        }
    }

    outMesh.computeCreaseNormals(acc.cornerUvs);
    outMesh.recomputeBounds();
    return true;
}

} // namespace frame::plants
