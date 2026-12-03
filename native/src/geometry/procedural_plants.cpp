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
    void addWoodySleeve(const std::vector<Vec3f>& pts, const std::vector<f32>& rad, u32 sides) {
        if (pts.size() < 2 || sides < 3) return;
        std::vector<std::vector<u32>> rings(pts.size());
        Vec3f prevUp{1.0f, 0.0f, 0.0f};
        for (size_t i = 0; i < pts.size(); ++i) {
            Vec3f t = (i == 0) ? (pts[1] - pts[0])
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
                rings[i][k] = addV(pts[i] + (u * std::cos(ang) + v * std::sin(ang)) * r);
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

} // namespace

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

PlantPreset parsePlantPreset(std::string_view id) {
    for (u8 i = 0; i < static_cast<u8>(PlantPreset::Count); ++i) {
        if (id == plantPresetId(static_cast<PlantPreset>(i))) return static_cast<PlantPreset>(i);
    }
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
    const bool ground = isGroundPreset(params.preset);
    if (growthFrac <= 1e-4f || (ground && densityFrac <= 1e-4f)) {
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
            const u32 fronds = std::max<u32>(3u, static_cast<u32>(std::lround(12.0f * densityFrac * (0.4f + 0.6f * growthFrac))));
            for (u32 i = 0; i < fronds; ++i) {
                const f32 az = (2.0f * kPiF * static_cast<f32>(i)) / static_cast<f32>(fronds) + rng.nextF(-0.22f, 0.22f);
                const f32 elev = rng.nextF(0.42f, 0.88f);
                const Vec3f dir{std::cos(az) * std::cos(elev), std::sin(elev), std::sin(az) * std::cos(elev)};
                const Vec3f side{-std::sin(az), 0.0f, std::cos(az)};
                acc.addBentFoliageCard({0.0f, 0.0f, 0.0f}, dir, side, H * rng.nextF(0.85f, 1.15f), H * 0.28f, H * 0.35f, 5u, 2u);
            }
        } else {
            // Grass / TallGrass / Shrub / Flowers: crossed clumps anchored at Y=0
            const u32 clumps = std::max<u32>(4u, static_cast<u32>(std::lround(18.0f * densityFrac)));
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
                acc.addBentFoliageCard(base, dir, side, H * rng.nextF(0.65f, 1.12f), bladeW, H * rng.nextF(0.08f, 0.25f), 3u, 2u);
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
        acc.addWoodySleeve(spine, radii, 7u);
        const Vec3f crown = spine.back();
        const u32 fronds = std::max<u32>(6u, static_cast<u32>(std::lround(14.0f * densityFrac)));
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
            acc.addWoodySleeve(trunkPts, trunkRad, 6u);

            // Primary branches + crown foliage sprays
            const u32 numBranches = std::max<u32>(
                4u, static_cast<u32>(std::lround((isConifer ? 14.0f : 9.0f) * (0.5f + 0.5f * densityFrac) / std::sqrt(static_cast<f32>(numTrunks)))));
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

                // Foliage spray cards around distal bough (elevated + oblique views)
                const u32 sprays = std::max<u32>(2u, static_cast<u32>(std::lround(4.0f * densityFrac)));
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
