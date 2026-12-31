#include "geometry/procedural_plants.hpp"
#include "core/rounding.hpp"
#include "io/gzip_codec.hpp"
#include "core/expansion_budget.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace frame::plants {

namespace {

constexpr f64 kPiD = 3.1415926535897932384626433832795;
constexpr f64 kTau = 2.0 * kPiD;
const f64 kGolden = kPiD * (3.0 - std::sqrt(5.0));
const f64 kCreaseMinCos = std::cos(43.8 * kPiD / 180.0);
constexpr u32 kFoliageSize = 384u;

inline int roundInt(f64 x) { return static_cast<int>(roundTiesUp(x)); }

inline f64 sat(f64 x) { return std::clamp(x, 0.0, 1.0); }
inline f32 satF(f32 x) { return std::clamp(x, 0.0f, 1.0f); }

inline f64 lerpD(f64 a, f64 b, f64 t) { return a + (b - a) * t; }
inline f32 lerpF(f32 a, f32 b, f32 t) { return a + (b - a) * t; }

inline f64 easeD(f64 a, f64 b, f64 x) {
    const f64 v = sat((x - a) / (b - a));
    return v * v * (3.0 - 2.0 * v);
}

inline f32 smoothstepF(f32 e0, f32 e1, f32 x) {
    const f32 t = satF((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

inline f32 fractF(f32 x) { return x - std::floor(x); }

// Bit-exact match to index.html noise(seed, id, channel) using unsigned 32-bit wrap!
inline f64 plantNoise(u32 seed, u32 id, u32 channel) {
    u32 n = ((seed + 1u) * 0x369dea0fu) ^ ((id + 1u) * 0x1f123bb5u) ^ ((channel + 11u) * 0x05491333u);
    n = (n ^ (n >> 16)) * 0x7feb352du;
    n = (n ^ (n >> 15)) * 0x846ca68bu;
    return static_cast<f64>(n ^ (n >> 16)) / 4294967296.0;
}

inline f64 broadRandom(i32 seed, i32 prop, i32 salt = 0) {
    u32 n = (static_cast<u32>((seed ^ salt) + 1) * 0x1f123bb5u) ^
            (static_cast<u32>(prop + 11) * 0x05491333u);
    n = (n ^ (n >> 16)) * 0x7feb352du;
    n = (n ^ (n >> 15)) * 0x846ca68bu;
    return static_cast<f64>(n ^ (n >> 16)) / 4294967296.0;
}

inline Vec3d azimuthD(f64 a) { return {std::cos(a), 0.0, std::sin(a)}; }

inline Vec3d normD(Vec3d a) {
    const f64 m = std::hypot(a.x, std::hypot(a.y, a.z));
    return (m > 1e-18) ? (a * (1.0 / m)) : Vec3d{0.0, 0.0, 0.0};
}

inline Vec3d mix3D(Vec3d a, Vec3d b, f64 t) {
    return {lerpD(a.x, b.x, t), lerpD(a.y, b.y, t), lerpD(a.z, b.z, t)};
}

inline bool isGroundPreset(PlantPreset p) {
    return static_cast<u8>(p) >= static_cast<u8>(PlantPreset::Fern);
}

inline bool isFlowerPreset(PlantPreset p) {
    return p == PlantPreset::Daisy || p == PlantPreset::Poppy ||
           p == PlantPreset::Lavender || p == PlantPreset::Iris;
}

inline bool isStagedFoliagePreset(PlantPreset p) {
    return p == PlantPreset::TallGrass || isFlowerPreset(p);
}

inline bool isEvergreenPreset(PlantPreset p) {
    return p == PlantPreset::Spruce || p == PlantPreset::Pine || p == PlantPreset::Palm ||
           p == PlantPreset::Fern || p == PlantPreset::Grass || p == PlantPreset::TallGrass;
}

inline bool usesGardenFoliagePreset(PlantPreset p) {
    return p == PlantPreset::Palm || (isGroundPreset(p) && p != PlantPreset::Shrub);
}

// ============================================================================
// Sleeve mesh builders (exact match to index.html openSleeve / shadeSleeve)
// ============================================================================
struct SleevePattern {
    std::vector<u16> ids;
    std::vector<u16> pairs;
};

SleevePattern buildSleevePattern(u32 sides, u32 rings) {
    SleevePattern pat;
    auto ringIdx = [sides](u32 j, i32 i) -> u16 {
        return static_cast<u16>(j * sides + static_cast<u32>((i + static_cast<i32>(sides)) % static_cast<i32>(sides)));
    };
    pat.ids.reserve(static_cast<size_t>(rings - 1u) * sides * 6u);
    for (u32 j = 0; j + 1u < rings; ++j) {
        for (u32 i = 0; i < sides; ++i) {
            const i32 mid = static_cast<i32>(i + (j & 1u));
            pat.ids.push_back(ringIdx(j, static_cast<i32>(i)));
            pat.ids.push_back(ringIdx(j, static_cast<i32>(i) + 1));
            pat.ids.push_back(ringIdx(j + 1u, mid));
            pat.ids.push_back(ringIdx(j, static_cast<i32>(i)));
            pat.ids.push_back(ringIdx(j + 1u, mid));
            pat.ids.push_back(ringIdx(j + 1u, mid - 1));
        }
    }
    const u32 n = sides * rings;
    std::unordered_map<u32, u16> open;
    open.reserve(pat.ids.size());
    for (u32 t = 0; t < pat.ids.size(); t += 3u) {
        for (u32 e = 0; e < 3u; ++e) {
            const u32 a = pat.ids[t + e];
            const u32 b = pat.ids[t + (e + 1u) % 3u];
            const u32 k = std::min(a, b) * n + std::max(a, b);
            auto it = open.find(k);
            if (it != open.end()) {
                pat.pairs.push_back(it->second);
                pat.pairs.push_back(static_cast<u16>(t));
                open.erase(it);
            } else {
                open.emplace(k, static_cast<u16>(t));
            }
        }
    }
    return pat;
}

struct OpenSleeveSurface {
    std::vector<f64> pos; // 3 * rings * sides
    SleevePattern    pattern;
};

OpenSleeveSurface openSleeve(const std::vector<Vec3d>& points,
                             const std::vector<f64>& radii,
                             u32 sides,
                             bool grounded = false) {
    const size_t nPts = points.size();
    const Vec3d up{0.0, 1.0, 0.0};
    std::vector<Vec3d> tangents(nPts);
    for (size_t i = 0; i < nPts; ++i) {
        if (i == 0) {
            tangents[i] = grounded ? up : normD(points[1] - points[0]);
        } else if (i + 1 == nPts) {
            tangents[i] = normD(points[i] - points[i - 1]);
        } else {
            tangents[i] = normD(normD(points[i] - points[i - 1]) + normD(points[i + 1] - points[i]));
        }
    }

    OpenSleeveSurface out;
    out.pattern = buildSleevePattern(sides, static_cast<u32>(nPts));
    out.pos.resize(nPts * sides * 3u);

    const Vec3d refAxis = std::abs(tangents[0].x) < 0.8 ? Vec3d{1.0, 0.0, 0.0} : up;
    Vec3d u = normD(cross(refAxis, tangents[0]));
    for (size_t i = 0; i < nPts; ++i) {
        const Vec3d& p = points[i];
        const f64 r = radii[i];
        const Vec3d& axis = tangents[i];
        u = normD(u - axis * dot(u, axis));
        const Vec3d v = cross(axis, u);
        for (u32 j = 0; j < sides; ++j) {
            const f64 phase = kTau * (static_cast<f64>(j) + ((i & 1u) ? 0.5 : 0.0)) / static_cast<f64>(sides);
            const f64 c = r * std::cos(phase);
            const f64 s = r * std::sin(phase);
            const size_t at = (i * sides + j) * 3u;
            out.pos[at + 0] = p.x + u.x * c + v.x * s;
            out.pos[at + 1] = p.y + u.y * c + v.y * s;
            out.pos[at + 2] = p.z + u.z * c + v.z * s;
        }
    }
    return out;
}

struct ShadedSleeve {
    std::vector<f32> pos;
    std::vector<u16> ids;
    f64              worstCos = 1.0;
};

ShadedSleeve shadeSleeve(const OpenSleeveSurface& surf, f64 scale) {
    ShadedSleeve out;
    out.ids = surf.pattern.ids;
    out.pos.resize(surf.pos.size());
    for (size_t i = 0; i < surf.pos.size(); ++i) {
        out.pos[i] = static_cast<f32>(surf.pos[i] * scale);
    }
    std::vector<f32> face(out.ids.size(), 0.0f);
    for (size_t t = 0; t < out.ids.size(); t += 3u) {
        const size_t a = out.ids[t] * 3u, b = out.ids[t + 1u] * 3u, c = out.ids[t + 2u] * 3u;
        const f64 dx = out.pos[b] - out.pos[a], dy = out.pos[b + 1] - out.pos[a + 1], dz = out.pos[b + 2] - out.pos[a + 2];
        const f64 ex = out.pos[c] - out.pos[a], ey = out.pos[c + 1] - out.pos[a + 1], ez = out.pos[c + 2] - out.pos[a + 2];
        const f64 nx = dy * ez - dz * ey, ny = dz * ex - dx * ez, nz = dx * ey - dy * ex;
        const f64 m = std::hypot(nx, std::hypot(ny, nz));
        const f64 inv = m > 0.0 ? (1.0 / m) : 0.0;
        face[t + 0] = static_cast<f32>(nx * inv);
        face[t + 1] = static_cast<f32>(ny * inv);
        face[t + 2] = static_cast<f32>(nz * inv);
    }
    out.worstCos = 1.0;
    for (size_t i = 0; i < surf.pattern.pairs.size(); i += 2u) {
        const u16 a = surf.pattern.pairs[i], b = surf.pattern.pairs[i + 1u];
        const f64 d = static_cast<f64>(face[a]) * face[b] +
                      static_cast<f64>(face[a + 1]) * face[b + 1] +
                      static_cast<f64>(face[a + 2]) * face[b + 2];
        out.worstCos = std::min(out.worstCos, d);
    }
    return out;
}

// ============================================================================
// Foliage Shader Texture Generators (HTML broadGenerator + needlePatches + materialWGSL)
// ============================================================================
struct Shape16 {
    f32 ends[4]{};
    f32 profile[4]{};
    f32 appearance[4]{};
    f32 pose[4]{};
};

struct BroadPathNode {
    f64 t = 0.0;
    f64 x = 0.0, y = 0.0;
    f64 dx = 0.0, dy = 0.0;
    f64 length = 0.0;
    f64 ax = 0.0, ay = 0.0;
    f64 radius = 1.0;
};

struct BroadShoot {
    std::vector<BroadPathNode> path;
    i32 seed = 0;
    f64 length = 0.0;
    f64 birth = 0.0;
    f64 span = 0.0;
    f64 radius = 1.0;
    f64 order = 0.0;
    f64 activation = 0.0;
    i32 leafCount = 0;
    f64 leafStart = 0.0;
    f64 leafScale = 1.0;
};

struct BroadLeaf {
    f64 rx = 0.0, ry = 0.0;
    f64 ax = 0.0, ay = 0.0;
    f64 fullLength = 0.0;
    f64 maxLength = 0.0;
    f64 petiole = 0.0;
    f64 projectedScale = 1.0;
    f64 rank = 0.0;
    f64 birth = 0.0;
    f64 sprout = 0.0;
    f64 fall = 0.0;
    f64 widthFactor = 1.0;
    f64 color = 0.0;
    f64 order = 0.0;
    f64 grain = 0.0;
    f64 pose[4]{};
};

struct BroadRestTemplate {
    size_t pathSize = 0;
    i32 leafCount = 0;
};

f64 broadTaper(f64 t) { return lerpD(0.12, 1.0, std::pow(1.0 - t, 0.87)); }

std::vector<BroadPathNode> makeBroadBranchPath(f64 sx, f64 sy, f64 ex, f64 ey, int segments, f64 angularity, i32 seed) {
    const f64 dirX = ex - sx, dirY = ey - sy;
    const f64 dirLen = std::hypot(dirX, dirY);
    const f64 uX = dirLen > 0.0 ? dirX / dirLen : 0.0;
    const f64 uY = dirLen > 0.0 ? dirY / dirLen : 0.0;
    const f64 acX = -dirY, acY = dirX;

    std::vector<BroadPathNode> path;
    path.reserve(static_cast<size_t>(segments + 1));
    path.push_back({0.0, sx, sy, 0.0, 0.0, 0.0, 0.0, 0.0, 1.0});
    for (int i = 1; i < segments; ++i) {
        const f64 t = (static_cast<f64>(i) + (broadRandom(seed, 29 + i) - 0.5) * 0.52) / static_cast<f64>(segments);
        const f64 elbow = (broadRandom(seed, 48 + i) * 2.0 - 1.0) * angularity * 0.105 *
                          std::pow(std::sin(kPiD * t), 0.65);
        const f64 px = std::clamp(sx + dirX * t + acX * elbow, 0.012, 0.988);
        const f64 py = std::clamp(sy + dirY * t + acY * elbow, 0.012, 0.988);
        path.push_back({t, px, py, 0.0, 0.0, 0.0, 0.0, 0.0, 1.0});
    }
    path.push_back({1.0, ex, ey, 0.0, 0.0, 0.0, 0.0, 0.0, 1.0});
    for (size_t i = 1; i < path.size(); ++i) {
        const auto& a = path[i - 1];
        auto& b = path[i];
        b.dx = b.x - a.x;
        b.dy = b.y - a.y;
        b.length = std::hypot(b.dx, b.dy);
        b.ax = b.length > 0.0 ? b.dx / b.length : uX;
        b.ay = b.length > 0.0 ? b.dy / b.length : uY;
        b.radius = broadTaper(b.t);
    }
    return path;
}

void sampleBroadPath(const std::vector<BroadPathNode>& path, f64 t, f64& ox, f64& oy, f64& oax, f64& oay) {
    size_t i = 1;
    while (i + 1 < path.size() && path[i].t < t) ++i;
    const auto& a = path[i - 1];
    const auto& b = path[i];
    const f64 den = (b.t - a.t);
    const f64 frac = (std::abs(den) > 1e-18) ? ((t - a.t) / den) : 0.0;
    ox = a.x + b.dx * frac;
    oy = a.y + b.dy * frac;
    oax = b.ax;
    oay = b.ay;
}

f64 broadFitLength(f64 ox, f64 oy, f64 dx, f64 dy, f64 length, f64 margin) {
    if (dx > 0.00001)  length = std::min(length, (1.0 - margin - ox) / dx);
    if (dx < -0.00001) length = std::min(length, (margin - ox) / dx);
    if (dy > 0.00001)  length = std::min(length, (1.0 - margin - oy) / dy);
    if (dy < -0.00001) length = std::min(length, (margin - oy) / dy);
    return std::max(0.0, length);
}

void rotate2D(f64 x, f64 y, f64 angle, f64& ox, f64& oy) {
    const f64 c = std::cos(angle), s = std::sin(angle);
    ox = x * c - y * s;
    oy = x * s + y * c;
}

std::vector<BroadShoot> makeBroadShoots(
    f64 branchiness, f64 angularity,
    const std::unordered_map<i32, BroadRestTemplate>* rest) {
    std::vector<BroadShoot> shoots;
    BroadShoot mainS{};
    mainS.path = makeBroadBranchPath(0.0, 0.0, 0.891, 0.896, 7, angularity, 19);
    mainS.seed = 19;
    mainS.birth = 0.0;
    mainS.span = 0.76;
    mainS.radius = 1.0;
    mainS.order = 0.46;
    mainS.activation = 0.0;
    mainS.leafCount = 14;
    mainS.leafStart = 0.16;
    mainS.leafScale = 0.85;
    shoots.push_back(std::move(mainS));

    auto addSideShoot = [&](size_t parentIdx, f64 t, f64 ax, f64 ay, f64 tx, f64 ty,
                            i32 seed, bool secondary, f64 activation) -> i64 {
        const f64 len = std::hypot(tx - ax, ty - ay);
        const BroadRestTemplate* tmpl = nullptr;
        if (rest) {
            auto it = rest->find(seed);
            if (it != rest->end()) tmpl = &it->second;
            if (!tmpl || len < 0.0001) return -1;
        } else if (len < 0.035) {
            return -1;
        }
        const int segs = tmpl ? static_cast<int>(tmpl->pathSize - 1)
                              : std::clamp(static_cast<int>(std::llround(len * 9.0)), 2, 5);
        const BroadShoot& parent = shoots[parentIdx];
        BroadShoot s{};
        s.path = makeBroadBranchPath(ax, ay, tx, ty, segs, angularity, seed);
        s.seed = seed;
        s.length = len;
        s.activation = activation;
        s.birth = parent.birth + parent.span * t + 0.035;
        s.span = secondary ? lerpD(0.11, 0.21, sat(len / 0.25)) : lerpD(0.15, 0.30, sat(len / 0.62));
        s.radius = parent.radius * broadTaper(t) * lerpD(0.38, 0.69, broadRandom(seed, 19));
        s.order = parent.order + lerpD(-0.023, 0.032, broadRandom(seed, 20));
        s.leafStart = secondary ? 0.22 : 0.19;
        s.leafScale = secondary ? 0.67 : lerpD(1.05, 0.82, t);
        s.leafCount = tmpl ? tmpl->leafCount
                           : (secondary ? 5 : std::clamp(static_cast<int>(std::llround(len * 25.0)), 5, 16));
        shoots.push_back(std::move(s));
        return static_cast<i64>(shoots.size() - 1u);
    };

    static constexpr f64 kPriorities[13] = {
        0.67, 0.08, 0.21, 0.73, 0.12, 0.11, 0.34, 0.16, 0.87, 0.27, 0.47, 0.93, 0.62
    };
    for (int i = 0; i < 13; ++i) {
        if (branchiness <= kPriorities[i]) continue;
        const i32 seed = i + 3;
        const f64 t = lerpD(0.137, 0.907, (static_cast<f64>(i) + broadRandom(seed, 11) * 0.63) / 13.0);
        const f64 side = (i % 2) ? 1.0 : -1.0;
        const f64 outward = lerpD(0.37, 0.922, easeD(0.11, 0.51, t)) + (broadRandom(seed, 12) - 0.5) * 0.068;
        const f64 inward = lerpD(0.079, 0.79, easeD(0.34, 0.94, t)) + (broadRandom(seed, 16) - 0.5) * 0.052;
        const f64 tipX = side > 0.0 ? inward : outward;
        const f64 tipY = side > 0.0 ? outward : inward;
        f64 ancX = 0.0, ancY = 0.0, dummyAx = 0.0, dummyAy = 0.0;
        sampleBroadPath(shoots[0].path, t, ancX, ancY, dummyAx, dummyAy);
        const i64 sIdx = addSideShoot(0, t, ancX, ancY, tipX, tipY, seed, false, kPriorities[i]);
        if (sIdx < 0) continue;
        const f64 shootLen = shoots[static_cast<size_t>(sIdx)].length;
        for (int j = 0; j < 3; ++j) {
            const i32 twigSeed = seed * 97 + j;
            const f64 activation = std::max(kPriorities[i], lerpD(0.29, 0.96, broadRandom(twigSeed, 14)));
            if (branchiness <= activation) continue;
            const f64 at = 0.30 + 0.60 * (static_cast<f64>(j) + broadRandom(twigSeed, 15) * 0.5) / 3.0;
            f64 ax = 0.0, ay = 0.0, axisX = 0.0, axisY = 0.0;
            sampleBroadPath(shoots[static_cast<size_t>(sIdx)].path, at, ax, ay, axisX, axisY);
            const f64 sign = (j % 2) ? side : -side;
            f64 dirX = 0.0, dirY = 0.0;
            rotate2D(axisX, axisY, sign * lerpD(0.65, 1.39, broadRandom(twigSeed, 17)), dirX, dirY);
            const f64 reach = broadFitLength(ax, ay, dirX, dirY, shootLen * lerpD(0.25, 0.45, broadRandom(twigSeed, 21)), 0.061);
            addSideShoot(static_cast<size_t>(sIdx), at, ax, ay, ax + dirX * reach, ay + dirY * reach, twigSeed, true, activation);
        }
    }
    return shoots;
}

std::vector<Shape16> buildBroadDeciduousShapes(
    f64 day, f64 branchiness, f64 angularity, f64 thickness, f64 thinness, f64 density) {
    constexpr f64 growth = 1.0;
    const bool withLeaves = (density > 0.0 && day > 88.0 && day < 327.0);

    std::unordered_map<i32, BroadRestTemplate> restMap;
    {
        auto restShoots = makeBroadShoots(1.0, 0.54, nullptr);
        for (const auto& s : restShoots) {
            restMap.emplace(s.seed, BroadRestTemplate{s.path.size(), s.leafCount});
        }
    }
    auto shoots = makeBroadShoots(branchiness, angularity, &restMap);
    std::stable_sort(shoots.begin(), shoots.end(), [](const BroadShoot& a, const BroadShoot& b) {
        return a.order < b.order;
    });

    struct Part {
        bool isShoot = true;
        f64 order = 0.0;
        BroadShoot shoot;
        BroadLeaf leaf;
    };
    std::vector<Part> parts;
    parts.reserve(shoots.size() * 14u);
    for (const auto& s : shoots) {
        Part p{};
        p.isShoot = true;
        p.order = s.order;
        p.shoot = s;
        parts.push_back(std::move(p));
    }
    if (withLeaves) {
        auto makeLeafPart = [](const BroadShoot& shoot, f64 t, f64 side, i32 seed, f64 scale, bool terminal) {
            f64 rootX = 0.0, rootY = 0.0, rAx = 0.0, rAy = 0.0;
            sampleBroadPath(shoot.path, t, rootX, rootY, rAx, rAy);
            const f64 angle = terminal ? 0.16 : lerpD(0.53, 1.43, broadRandom(seed, 3));
            f64 axisX = 0.0, axisY = 0.0;
            rotate2D(rAx, rAy, side * angle, axisX, axisY);
            const f64 pitch = std::clamp(lerpD(-0.35, 0.42, broadRandom(seed, 25)) +
                                             (broadRandom(shoot.seed, 26) - 0.5) * 0.31 + (t - 0.5) * 0.16,
                                         -0.68, 0.70);
            const f64 roll = std::clamp(side * lerpD(0.08, 0.73, broadRandom(seed, 22)) +
                                            (broadRandom(shoot.seed, 23) - 0.5) * 0.48 +
                                            (broadRandom(seed, 24) - 0.5) * 0.22,
                                        -1.14, 1.14);
            const f64 cosPitch = std::cos(pitch), cosRoll = std::cos(roll);
            const f64 petiole = lerpD(0.11, 0.23, broadRandom(seed, 5));
            const f64 projectedScale = lerpD(cosPitch, 1.0, petiole);
            const f64 fullLength = scale * lerpD(0.064, 0.146, broadRandom(seed, 4));
            const f64 maxLength = broadFitLength(rootX, rootY, axisX, axisY, fullLength * projectedScale, 0.025) / projectedScale;
            BroadLeaf lf{};
            lf.rx = rootX; lf.ry = rootY;
            lf.ax = axisX; lf.ay = axisY;
            lf.fullLength = fullLength;
            lf.maxLength = maxLength;
            lf.petiole = petiole;
            lf.projectedScale = projectedScale;
            lf.rank = broadRandom(seed, 0);
            lf.birth = shoot.birth + shoot.span * t;
            lf.sprout = 88.0 + broadRandom(seed, 1) * 43.0;
            lf.fall = 267.0 + broadRandom(seed, 2) * 60.0;
            lf.widthFactor = lerpD(0.84, 1.15, broadRandom(seed, 6)) / std::sqrt(cosRoll);
            lf.color = broadRandom(seed, 7);
            lf.order = shoot.order - 0.033 + 0.23 * broadRandom(seed, 8);
            lf.grain = broadRandom(seed, 9);
            lf.pose[0] = cosPitch;
            lf.pose[1] = std::sin(pitch);
            lf.pose[2] = cosRoll;
            lf.pose[3] = std::sin(roll);
            Part p{};
            p.isShoot = false;
            p.order = lf.order;
            p.leaf = lf;
            return p;
        };
        for (const auto& s : shoots) {
            const i32 base = s.seed * 31;
            for (int i = 0; i < s.leafCount; ++i) {
                const i32 seed = base + i + 2;
                const f64 t = lerpD(s.leafStart, 0.974, (static_cast<f64>(i) + broadRandom(seed, 10) * 0.75) / s.leafCount);
                parts.push_back(makeLeafPart(s, t, ((i + s.seed) % 2) ? 1.0 : -1.0, seed, s.leafScale, false));
            }
            parts.push_back(makeLeafPart(s, 1.0, 1.0, base + 1, s.leafScale * 0.89, true));
        }
        std::stable_sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) {
            return a.order < b.order;
        });
    }

    const f64 trunkRadius = lerpD(0.003, 0.024, std::pow(thickness, 1.18)) * lerpD(0.52, 1.0, growth);
    const f64 widthRatio = lerpD(0.37, 0.12, thinness);
    std::vector<Shape16> out;
    out.reserve(parts.size() * 2u);
    auto pushWood = [&](f64 ax, f64 ay, f64 bx, f64 by, f64 r0, f64 r1, f64 shade, f64 phase, bool tip) {
        Shape16 s{};
        s.ends[0] = static_cast<f32>(ax); s.ends[1] = static_cast<f32>(ay);
        s.ends[2] = static_cast<f32>(bx); s.ends[3] = static_cast<f32>(by);
        s.profile[0] = static_cast<f32>(r0); s.profile[1] = static_cast<f32>(r1);
        s.profile[2] = 0.0f; s.profile[3] = tip ? 1.0f : 0.0f;
        s.appearance[0] = static_cast<f32>(shade); s.appearance[1] = static_cast<f32>(phase);
        s.pose[0] = 1.0f; s.pose[1] = 0.0f; s.pose[2] = 1.0f; s.pose[3] = 0.0f;
        out.push_back(s);
    };

    for (const auto& part : parts) {
        if (part.isShoot) {
            const BroadShoot& s = part.shoot;
            const f64 len = sat((growth - s.birth) / s.span);
            const f64 radius = s.radius * trunkRadius;
            const f64 shade = broadRandom(s.seed, 13);
            f64 distance = 0.0;
            for (size_t i = 1; i < s.path.size() && s.path[i - 1].t < len; ++i) {
                const auto& a = s.path[i - 1];
                const auto& b = s.path[i];
                if (b.length <= 0.0) continue;
                const f64 to = std::min(len, b.t);
                const f64 frac = (to - a.t) / (b.t - a.t);
                const bool finalSeg = (len <= b.t);
                const f64 tipScale = (finalSeg && len < 1.0) ? 0.38 : 1.0;
                const f64 tipRadius = (to == b.t) ? b.radius : broadTaper(to);
                pushWood(a.x, a.y, a.x + b.dx * frac, a.y + b.dy * frac,
                         radius * a.radius, radius * tipRadius * tipScale, shade, distance, finalSeg);
                distance += b.length * frac;
            }
            continue;
        }
        const BroadLeaf& lf = part.leaf;
        if (lf.rank >= density || day <= lf.sprout || day >= lf.fall || growth <= lf.birth) continue;
        const f64 spring = easeD(lf.sprout, lf.sprout + 25.0, day);
        const f64 autumn = easeD(lf.fall - 47.0, lf.fall - 7.0, day);
        const f64 len = std::min(lf.maxLength, lf.fullLength * spring * easeD(0.0, 0.16, growth - lf.birth));
        if (len < 0.004) continue;
        const f64 stalkLen = len * lf.petiole;
        const f64 tipLen = len * lf.projectedScale;
        const f64 sx = lf.rx + lf.ax * stalkLen, sy = lf.ry + lf.ay * stalkLen;
        const f64 tx = lf.rx + lf.ax * tipLen, ty = lf.ry + lf.ay * tipLen;
        const f64 stemR = std::max(0.00032, len * 0.011);
        const f64 width = len * widthRatio * lf.widthFactor;
        pushWood(lf.rx, lf.ry, sx, sy, stemR, stemR * 0.51, lf.color, 0.0, true);
        Shape16 ls{};
        ls.ends[0] = static_cast<f32>(sx); ls.ends[1] = static_cast<f32>(sy);
        ls.ends[2] = static_cast<f32>(tx); ls.ends[3] = static_cast<f32>(ty);
        ls.profile[0] = static_cast<f32>(width); ls.profile[1] = static_cast<f32>(width);
        ls.profile[2] = 1.0f; ls.profile[3] = static_cast<f32>(thinness);
        ls.appearance[0] = static_cast<f32>(lf.color); ls.appearance[1] = static_cast<f32>(spring);
        ls.appearance[2] = static_cast<f32>(autumn); ls.appearance[3] = static_cast<f32>(lf.grain);
        for (int k = 0; k < 4; ++k) ls.pose[k] = static_cast<f32>(lf.pose[k]);
        out.push_back(ls);
    }
    return out;
}

std::vector<Shape16> buildNeedlePatchShapes(int variant, f64 day, f64 density, f64 slender, f64 thickness) {
    std::vector<Shape16> wood, needles;
    auto rnd = [variant](i32 id, i32 k) -> f64 { return plantNoise(823 + variant * 51, id, k); };
    auto uvPt = [](f64 t, f64 s) -> Vec2f { return {static_cast<f32>(t + 0.5 * s), static_cast<f32>(t - 0.5 * s)}; };
    auto bend = [variant](f64 t) -> f64 { return 0.033 * (variant ? 1.0 : -1.0) * std::sin(t * kPiD); };
    const f64 summer = 0.5 + 0.5 * std::cos((day - 174.0) * kTau / 365.0);

    auto shaft = [&](Vec2f a, Vec2f b, f64 r0, f64 r1, i32 id) {
        const f64 gain = 0.57 + thickness;
        Shape16 s{};
        s.ends[0] = a.x; s.ends[1] = a.y; s.ends[2] = b.x; s.ends[3] = b.y;
        s.profile[0] = static_cast<f32>(r0 * gain);
        s.profile[1] = static_cast<f32>(r1 * gain);
        s.profile[2] = 0.0f; s.profile[3] = 1.0f;
        s.appearance[0] = static_cast<f32>(0.26 + rnd(id, 3) * 0.36);
        s.pose[0] = 1.0f; s.pose[1] = 0.0f; s.pose[2] = 1.0f; s.pose[3] = 0.0f;
        wood.push_back(s);
    };
    auto spray = [&](Vec2f a, Vec2f b, int count, f64 size, i32 id) {
        const f64 vx = b.x - a.x, vy = b.y - a.y;
        const f64 m = std::hypot(vx, vy);
        if (m <= 1e-12) return;
        const f64 x = vx / m, y = vy / m;
        for (int i = 0; i < count; ++i) {
            for (int j = 0; j < 2; ++j) {
                const i32 key = id * 241 + i * 2 + j;
                if (rnd(key, 9) > density) continue;
                const f64 t = (static_cast<f64>(i) + 0.2 + 0.39 * rnd(key, 0)) / count;
                const f64 mf = variant ? (0.16 + 0.83 * t) : t;
                const f64 rx = lerpD(a.x, b.x, mf), ry = lerpD(a.y, b.y, mf);
                const f64 angle = variant ? ((i % 2 ? 1.0 : -1.0) * (0.43 + 0.72 * rnd(id * 241 + i, 1) + j * 0.18))
                                          : ((j ? 1.0 : -1.0) * (0.48 + 0.80 * rnd(key, 1)));
                const f64 c = std::cos(angle), sn = std::sin(angle);
                const f64 dx = x * c - y * sn, dy = y * c + x * sn;
                const f64 len = size * (variant ? 1.72 : 1.0) * (0.63 + 0.54 * rnd(key, 2)) * (1.0 - 0.39 * t);
                const f64 tx = rx + dx * len, ty = ry + dy * len;
                if (tx <= 0.003 || tx >= 0.997 || ty <= 0.003 || ty >= 0.997) continue;
                const f64 pitch = (rnd(key, 4) - 0.5) * 0.9;
                const f64 roll = (rnd(key, 5) - 0.5) * 1.86;
                const f64 width = len * lerpD(variant ? 0.069 : 0.177, variant ? 0.032 : 0.069, slender);
                Shape16 s{};
                s.ends[0] = static_cast<f32>(rx); s.ends[1] = static_cast<f32>(ry);
                s.ends[2] = static_cast<f32>(tx); s.ends[3] = static_cast<f32>(ty);
                s.profile[0] = static_cast<f32>(width); s.profile[1] = static_cast<f32>(width);
                s.profile[2] = 2.0f; s.profile[3] = 0.0f;
                s.appearance[0] = static_cast<f32>(rnd(key, 6));
                s.appearance[1] = static_cast<f32>(summer);
                s.appearance[2] = static_cast<f32>(t);
                s.appearance[3] = static_cast<f32>(rnd(key, 7));
                s.pose[0] = static_cast<f32>(std::cos(pitch));
                s.pose[1] = static_cast<f32>(std::sin(pitch));
                s.pose[2] = static_cast<f32>(std::cos(roll));
                s.pose[3] = static_cast<f32>(std::sin(roll));
                needles.push_back(s);
            }
        }
    };

    for (int i = 0; i < 7; ++i) {
        const f64 a = static_cast<f64>(i) / 7.0, b = static_cast<f64>(i + 1) / 7.0;
        const Vec2f from = uvPt(a, bend(a));
        const Vec2f to = uvPt(0.982 * b, bend(b));
        const Vec2f root = i ? uvPt(0.982 * a, bend(a)) : from;
        shaft(root, to, lerpD(0.008, 0.001, a), lerpD(0.008, 0.001, b), i);
        if (!variant || i >= 4) spray(root, to, 10, 0.045 * (1.0 - 0.40 * a), i + 10);
    }
    const int forks = variant ? 7 : 10;
    for (int i = 0; i < forks; ++i) {
        for (int j = 0; j < 2; ++j) {
            const i32 id = 32 + i * 2 + j;
            const f64 t = variant ? (0.14 + 0.115 * i + 0.06 * rnd(id, 0)) : (0.075 + 0.083 * i + 0.025 * rnd(id, 0));
            const f64 sg = j ? 1.0 : -1.0;
            const Vec2f root = uvPt(t, bend(t));
            const f64 tipT = std::min(0.973, t + 0.08 + (variant ? 0.13 : 0.067) * rnd(id, 1));
            const f64 width = std::min(2.0 * std::min(tipT, 1.0 - tipT) - 0.053,
                                       (0.25 + 0.58 * std::pow(std::sin(kPiD * t), 0.64)) * (0.83 + 0.15 * rnd(id, 2)));
            const Vec2f tip = uvPt(tipT, sg * width);
            Vec2f middle{lerpF(root.x, tip.x, 0.53f) - 0.018f, lerpF(root.y, tip.y, 0.53f) - 0.018f};
            shaft(root, middle, 0.0048, 0.003, id);
            shaft(middle, tip, 0.003, 0.0008, id + 1);
            spray(root, middle, 12, 0.073, id + 80);
            spray(middle, tip, 13, 0.066, id + 160);
            for (int k = 0; k < 4; ++k) {
                const f64 at = (static_cast<f64>(k) + 0.85) / 5.0;
                const Vec2f base = (at < 0.53)
                                       ? Vec2f{lerpF(root.x, middle.x, static_cast<f32>(at / 0.53)),
                                               lerpF(root.y, middle.y, static_cast<f32>(at / 0.53))}
                                       : Vec2f{lerpF(middle.x, tip.x, static_cast<f32>((at - 0.53) / 0.47)),
                                               lerpF(middle.y, tip.y, static_cast<f32>((at - 0.53) / 0.47))};
                const f64 u = lerpD(t, tipT, at) + 0.065 + 0.045 * rnd(id, k + 6);
                const f64 side = lerpD(bend(t), sg * width, at) + (k % 2 ? -1.0 : 1.0) * sg * (0.034 + 0.045 * rnd(id, k + 12));
                const Vec2f end = uvPt(u, side);
                if (end.x < 0.025f || end.x > 0.975f || end.y < 0.025f || end.y > 0.975f) continue;
                shaft(base, end, 0.0021, 0.00065, id + k);
                spray(base, end, 8, 0.047, id * 7 + k + 255);
            }
        }
    }
    wood.insert(wood.end(), needles.begin(), needles.end());
    return wood;
}

inline f32 wgslHash(f32 cx, f32 cy) {
    f32 px = fractF(cx * 0.1031f);
    f32 py = fractF(cy * 0.1031f);
    f32 pz = fractF(cx * 0.1031f);
    const f32 d = px * (py + 33.33f) + py * (pz + 33.33f) + pz * (px + 33.33f);
    px += d; py += d; pz += d;
    return fractF((px + py) * pz);
}

inline f32 wgslGrain(f32 x, f32 y) {
    const f32 cx = std::floor(x), cy = std::floor(y);
    const f32 fx = x - cx, fy = y - cy;
    const f32 tx = fx * fx * (3.0f - 2.0f * fx);
    const f32 ty = fy * fy * (3.0f - 2.0f * fy);
    const f32 a = lerpF(wgslHash(cx, cy), wgslHash(cx + 1.0f, cy), tx);
    const f32 b = lerpF(wgslHash(cx, cy + 1.0f), wgslHash(cx + 1.0f, cy + 1.0f), tx);
    return lerpF(a, b, ty);
}

inline f32 wgslRidge(f32 phase, f32 sharpness) {
    const f32 d = fractF(phase + 0.5f) - 0.5f;
    const f32 q = std::max(0.0f, 1.0f - sharpness * d * d);
    const f32 q2 = q * q;
    return q2 * q2;
}

inline u8 linearToSrgb8(f32 c) {
    const f32 clamped = satF(c);
    const f32 srgb = (clamped <= 0.0031308f) ? (12.92f * clamped) : (1.055f * std::pow(clamped, 1.0f / 2.4f) - 0.055f);
    return static_cast<u8>(std::clamp(std::lround(srgb * 255.0f), 0l, 255l));
}

std::vector<Shape16> buildCanopyFoliageShapes(const PlantParams& p) {
    const f64 density = p.density / 100.0;
    const f64 thinness = p.leafSlenderness / 100.0;
    const f64 thickness = p.twigThickness / 100.0;
    const f64 conifer = easeD(16.0, 89.0, p.coniferShape);

    std::vector<Shape16> shapes;
    if (conifer > 0.0) {
        auto needles = buildNeedlePatchShapes(p.preset == PlantPreset::Pine ? 1 : 0,
                                              p.dayOfYear, density * conifer, thinness, thickness);
        shapes.insert(shapes.end(), needles.begin(), needles.end());
    }
    if (conifer < 1.0) {
        auto dec = buildBroadDeciduousShapes(
            p.dayOfYear,
            p.preset == PlantPreset::Shrub ? 0.92 : 0.81,
            0.58,
            thickness,
            thinness,
            (p.preset == PlantPreset::Shrub ? 0.90 : density) * (1.0 - conifer));
        shapes.insert(shapes.end(), dec.begin(), dec.end());
    }
    return shapes;
}

std::vector<u8> rasterizeWgslFoliagePng(const PlantParams& p) {
    const std::vector<Shape16> shapes = buildCanopyFoliageShapes(p);

    constexpr u32 S = kFoliageSize;
    const f32 texel = 1.0f / static_cast<f32>(S);
    const f32 bladeForm = (p.preset == PlantPreset::Oak) ? 1.0f
                          : (p.preset == PlantPreset::Poplar) ? 2.0f
                          : (p.preset == PlantPreset::Shrub) ? 3.0f : 0.0f;

    std::vector<Vec4f> accum(static_cast<size_t>(S) * S, Vec4f{0.0f, 0.0f, 0.0f, 0.0f});

    for (const Shape16& s : shapes) {
        const f32 abx = s.ends[2] - s.ends[0];
        const f32 aby = s.ends[3] - s.ends[1];
        const f32 abLen = std::hypot(abx, aby);
        if (abLen <= 1e-7f) continue;
        const f32 axX = abx / abLen, axY = aby / abLen;

        // Exact WGSL surfaceFrame: f0 = tangent.xy, f1 = bitangent.xy
        const f32 f0x = axX * s.pose[0], f0y = axY * s.pose[0];
        const f32 acX = -axY, acY = axX;
        const f32 f1x = acX * s.pose[2] - axX * s.pose[1] * s.pose[3];
        const f32 f1y = acY * s.pose[2] - axY * s.pose[1] * s.pose[3];
        const f32 det = f0x * f1y - f0y * f1x;
        if (std::abs(det) < 1e-7f) continue;
        const f32 invDet = 1.0f / det;

        const f32 len = abLen / s.pose[0];
        const f32 invLen = 1.0f / len;
        const f32 rad = std::max(s.profile[0], s.profile[1]);

        f32 lxMin = 0.0f, lxMax = len, lyMin = 0.0f, lyMax = 0.0f;
        if (s.profile[2] != 1.0f) {
            const f32 pad = rad + 2.5f * texel;
            lxMin = -pad;
            lxMax = len + pad;
            lyMin = -(rad + 3.5f * texel);
            lyMax = +(rad + 3.5f * texel);
        } else {
            const f32 centerAbs = rad * std::abs(s.appearance[3] - 0.5f) * 0.52f;
            lxMin = -3.0f * texel;
            lxMax = len + 3.0f * texel;
            lyMin = -(rad * 1.25f + centerAbs + 3.5f * texel);
            lyMax = +(rad * 1.25f + centerAbs + 3.5f * texel);
        }

        // Compute conservative screen-space pixel bounding box from the 4 corners!
        f32 uMin = 1e9f, uMax = -1e9f, vMin = 1e9f, vMax = -1e9f;
        const f32 xs[2] = {lxMin, lxMax};
        const f32 ys[2] = {lyMin, lyMax};
        for (int ix = 0; ix < 2; ++ix) {
            for (int iy = 0; iy < 2; ++iy) {
                const f32 u = s.ends[0] + xs[ix] * f0x + ys[iy] * f1x;
                const f32 v = s.ends[1] + xs[ix] * f0y + ys[iy] * f1y;
                uMin = std::min(uMin, u); uMax = std::max(uMax, u);
                vMin = std::min(vMin, v); vMax = std::max(vMax, v);
            }
        }
        const i32 px0 = std::max(0, static_cast<i32>(std::floor(uMin * S)));
        const i32 px1 = std::min(static_cast<i32>(S) - 1, static_cast<i32>(std::ceil(uMax * S)));
        const i32 py0 = std::max(0, static_cast<i32>(std::floor((1.0f - vMax) * S)));
        const i32 py1 = std::min(static_cast<i32>(S) - 1, static_cast<i32>(std::ceil((1.0f - vMin) * S)));

        const f32 dLxDx = (texel * f1y) * invDet;
        const f32 dLyDx = (-texel * f0y) * invDet;
        const f32 dLxDy = (texel * f1x) * invDet;
        const f32 dLyDy = (-texel * f0x) * invDet;

        auto evalBladeDist = [&](f32 lx, f32 ly, f32& outProfileW, f32& outT, f32& outY) -> f32 {
            outT = std::clamp(lx * invLen, 0.0f, 1.0f);
            f32 lobe = std::pow(std::max(0.0f, std::sin(static_cast<f32>(kPiD) * std::pow(outT, 0.79f))), 0.82f);
            if (bladeForm == 1.0f) {
                const f32 lobes = 0.70f + 0.30f * std::cos((4.8f * outT + s.appearance[3] * 0.12f) * static_cast<f32>(kTau));
                lobe *= lerpF(1.0f, lobes, smoothstepF(0.04f, 0.22f, outT) * (1.0f - smoothstepF(0.80f, 1.0f, outT)));
            } else if (bladeForm == 2.0f) {
                lobe = std::min(lobe, 1.22f * std::min(outT / 0.24f, (1.0f - outT) / 0.76f));
            }
            const f32 teeth = 1.0f + 0.057f * std::sin((12.0f * outT + s.appearance[3]) * static_cast<f32>(kTau) + std::sin(outT * 19.0f));
            const f32 spine = s.profile[0] * (s.appearance[3] - 0.5f) * 0.52f * std::sin(static_cast<f32>(kPiD) * outT);
            outProfileW = s.profile[0] * lobe * teeth;
            outY = ly - spine;
            return std::max(std::abs(outY) - outProfileW, std::max(-lx, lx - len));
        };

        for (i32 py = py0; py <= py1; ++py) {
            const f32 v = 1.0f - (static_cast<f32>(py) + 0.5f) * texel;
            const f32 dv = v - s.ends[1];
            for (i32 px = px0; px <= px1; ++px) {
                const f32 u = (static_cast<f32>(px) + 0.5f) * texel;
                const f32 du = u - s.ends[0];
                const f32 lx = (du * f1y - dv * f1x) * invDet;
                const f32 ly = (-du * f0y + dv * f0x) * invDet;

                Vec4f src{0.0f, 0.0f, 0.0f, 0.0f};
                if (s.profile[2] == 0.0f) {
                    const f32 x = std::clamp(lx, 0.0f, len);
                    const f32 radius = lerpF(s.profile[0], s.profile[1], x * invLen);
                    const f32 aa = 0.75f * texel;
                    const f32 dist = std::hypot(lx - x, ly);
                    const f32 alpha = smoothstepF(-aa, aa, dist + radius) - smoothstepF(-aa, aa, dist - radius);
                    if (alpha <= 0.0f) continue;
                    const f32 uu = std::clamp(ly / std::max(radius, 1e-6f), -1.0f, 1.0f);
                    const f32 phase = s.appearance[0] * 50.0f;
                    const f32 axial = lx + s.appearance[1];
                    const f32 fiber = wgslGrain(uu * 10.0f + phase, axial * 37.0f);
                    const f32 pore = wgslGrain(uu * 24.0f - phase, axial * 185.0f);
                    const f32 gMix = fiber * 0.70f + pore * 0.30f;
                    const f32 cr = lerpF(0.030f, 0.155f, gMix);
                    const f32 cg = lerpF(0.022f, 0.114f, gMix);
                    const f32 cb = lerpF(0.016f, 0.078f, gMix);
                    src = {cr * alpha, cg * alpha, cb * alpha, alpha};
                } else if (s.profile[2] == 2.0f) {
                    const f32 t = std::clamp(lx * invLen, 0.0f, 1.0f);
                    const f32 wNeedle = s.profile[0] * (0.26f + 0.74f * std::sin(static_cast<f32>(kPiD) * std::pow(t, 0.79f)));
                    const f32 d = std::max(std::abs(ly) - wNeedle, std::max(-lx, lx - len));
                    const f32 feather = 0.7f * texel;
                    const f32 cover = 1.0f - smoothstepF(-feather, feather, d);
                    if (cover <= 0.0f) continue;
                    const f32 r = std::clamp(ly / std::max(wNeedle, 0.0001f), -1.0f, 1.0f);
                    const f32 lit = 0.70f + 0.29f * (1.0f - std::abs(r)) + 0.15f * t;
                    const f32 cr = lerpF(0.040f, 0.109f, s.appearance[0]) * lit;
                    const f32 cg = lerpF(0.084f, 0.177f, s.appearance[0]) * lit;
                    const f32 cb = lerpF(0.053f, 0.101f, s.appearance[0]) * lit;
                    src = {cr * cover, cg * cover, cb * cover, cover};
                } else {
                    f32 pw = 0.0f, t = 0.0f, y = 0.0f;
                    const f32 dist = evalBladeDist(lx, ly, pw, t, y);
                    f32 dp1 = 0.0f, dt1 = 0.0f, dy1 = 0.0f;
                    f32 dp2 = 0.0f, dt2 = 0.0f, dy2 = 0.0f;
                    const f32 distX = evalBladeDist(lx + dLxDx, ly + dLyDx, dp1, dt1, dy1);
                    const f32 distY = evalBladeDist(lx + dLxDy, ly + dLyDy, dp2, dt2, dy2);
                    const f32 fwidthDist = std::abs(distX - dist) + std::abs(distY - dist);
                    const f32 aa = std::max(0.45f * texel, 0.5f * fwidthDist);
                    const f32 alpha = 1.0f - smoothstepF(-aa, aa, dist);
                    if (alpha <= 0.0f) continue;

                    const f32 seed = s.appearance[3];
                    const f32 width = s.profile[0];
                    const f32 thin = s.profile[3];
                    const f32 section = std::clamp(y / std::max(pw, width * 0.04f), -1.04f, 1.04f);
                    const f32 edge = std::abs(section);
                    const f32 envelope = std::sin(static_cast<f32>(kPiD) * t);
                    const f32 rib = std::exp(-std::abs(y) / std::max(width * 0.046f, 0.00035f)) * envelope;
                    const f32 veinCount = lerpF(7.1f, 10.0f, seed);
                    const f32 stagger = (0.14f + 0.34f * seed) * section;
                    const f32 rows = t * veinCount - edge * (1.21f + 0.84f * t) + stagger + seed * 0.48f;
                    const f32 veins = wgslRidge(rows, 59.5f);
                    const f32 vein = veins * smoothstepF(0.0f, 0.18f, edge) * (1.0f - smoothstepF(0.58f, 1.0f, edge)) * envelope;

                    const f32 fleck = wgslGrain(lx * 898.0f + seed * 80.0f, ly * 898.0f + seed * 80.0f);
                    const f32 mottle = wgslGrain(t * 9.0f, ly / std::max(width, 1e-6f) * 3.4f + seed * 73.0f);
                    const f32 sr = lerpF(0.114f, 0.263f, s.appearance[0]);
                    const f32 sg = lerpF(0.254f, 0.407f, s.appearance[0]);
                    const f32 sb = lerpF(0.058f, 0.125f, s.appearance[0]);
                    const f32 fr = lerpF(0.720f, 0.890f, seed);
                    const f32 fg = lerpF(0.299f, 0.711f, seed);
                    const f32 fb = lerpF(0.079f, 0.235f, seed);
                    const f32 autumn = satF(s.appearance[2] + (mottle - 0.5f) * 0.41f * std::sin(static_cast<f32>(kPiD) * s.appearance[2]));
                    const f32 cr = lerpF(lerpF(0.37f, sr, s.appearance[1]), fr, autumn);
                    const f32 cg = lerpF(lerpF(0.49f, sg, s.appearance[1]), fg, autumn);
                    const f32 cb = lerpF(lerpF(0.145f, sb, s.appearance[1]), fb, autumn);
                    const f32 veinsGain = 0.22f * rib + 0.11f * vein;
                    const f32 variation = 0.84f + 0.16f * mottle + 0.097f * fleck - edge * 0.09f;
                    const f32 shrubMul = (bladeForm == 3.0f) ? 0.66f : 1.0f;
                    (void)thin;
                    const f32 pr = (cr * variation + veinsGain * 0.20f) * shrubMul;
                    const f32 pg = (cg * variation + veinsGain * 0.23f) * shrubMul;
                    const f32 pb = (cb * variation + veinsGain * 0.11f) * shrubMul;
                    src = {pr * alpha, pg * alpha, pb * alpha, alpha};
                }

                Vec4f& dst = accum[static_cast<size_t>(py) * S + static_cast<size_t>(px)];
                const f32 invA = 1.0f - src.w;
                dst.x = src.x + dst.x * invA;
                dst.y = src.y + dst.y * invA;
                dst.z = src.z + dst.z * invA;
                dst.w = src.w + dst.w * invA;
            }
        }
    }

    std::vector<u8> rgba(static_cast<size_t>(S) * S * 4u, 0u);
    for (size_t i = 0; i < accum.size(); ++i) {
        const f32 a = satF(accum[i].w);
        if (a <= 0.0f) continue;
        const f32 invA = 1.0f / std::max(a, 0.001f);
        rgba[i * 4u + 0u] = linearToSrgb8(accum[i].x * invA);
        rgba[i * 4u + 1u] = linearToSrgb8(accum[i].y * invA);
        rgba[i * 4u + 2u] = linearToSrgb8(accum[i].z * invA);
        rgba[i * 4u + 3u] = static_cast<u8>(std::clamp(std::lround(a * 255.0f), 0l, 255l));
    }
    return io::encodeRgbaPng(S, S, rgba);
}

// ============================================================================
// CPU 2D Canvas Rasterizer for gardenFoliage (Fern, Palm, Grass, TallGrass, Flowers)
// ============================================================================
struct Vec2d2 { f64 x = 0.0, y = 0.0; };

struct CanvasBuffer {
    u32 side = kFoliageSize;
    std::vector<Vec4f> px; // premultiplied sRGB [0..1]
    i32 clipX0 = 0, clipY0 = 0, clipX1 = 0, clipY1 = 0;
    f64 txOffX = 0.0, txOffY = 0.0, txScale = static_cast<f64>(kFoliageSize);

    explicit CanvasBuffer(u32 s) : side(s), px(static_cast<size_t>(s) * s, Vec4f{0, 0, 0, 0}), clipX1(s), clipY1(s) {}

    Vec2f toPixel(Vec2d2 p) const {
        return {static_cast<f32>(txOffX + p.x * txScale), static_cast<f32>(txOffY - p.y * txScale)};
    }

    void overPixel(i32 x, i32 y, Vec3f srgb, f32 cov) {
        if (cov <= 0.0f || x < clipX0 || x >= clipX1 || y < clipY0 || y >= clipY1) return;
        const f32 a = satF(cov);
        Vec4f& d = px[static_cast<size_t>(y) * side + static_cast<size_t>(x)];
        const f32 invA = 1.0f - a;
        d.x = srgb.x * a + d.x * invA;
        d.y = srgb.y * a + d.y * invA;
        d.z = srgb.z * a + d.z * invA;
        d.w = a + d.w * invA;
    }

    static Vec3f hexRgb(const char* hex) {
        auto hval = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return 0;
        };
        const int r = hval(hex[1]) * 16 + hval(hex[2]);
        const int g = hval(hex[3]) * 16 + hval(hex[4]);
        const int b = hval(hex[5]) * 16 + hval(hex[6]);
        return {r / 255.0f, g / 255.0f, b / 255.0f};
    }

    static Vec3f hslRgb(f64 h, f64 s, f64 l) {
        const f64 hh = std::fmod(std::fmod(h, 360.0) + 360.0, 360.0) / 360.0;
        const f64 ss = std::clamp(s * 0.01, 0.0, 1.0);
        const f64 ll = std::clamp(l * 0.01, 0.0, 1.0);
        auto hue2 = [](f64 p, f64 q, f64 t) -> f64 {
            if (t < 0.0) t += 1.0;
            if (t > 1.0) t -= 1.0;
            if (t < 1.0 / 6.0) return p + (q - p) * 6.0 * t;
            if (t < 0.5) return q;
            if (t < 2.0 / 3.0) return p + (q - p) * (2.0 / 3.0 - t) * 6.0;
            return p;
        };
        f64 r = ll, g = ll, b = ll;
        if (ss > 1e-6) {
            const f64 q = ll < 0.5 ? ll * (1.0 + ss) : ll + ss - ll * ss;
            const f64 p = 2.0 * ll - q;
            r = hue2(p, q, hh + 1.0 / 3.0);
            g = hue2(p, q, hh);
            b = hue2(p, q, hh - 1.0 / 3.0);
        }
        return {static_cast<f32>(r), static_cast<f32>(g), static_cast<f32>(b)};
    }

    void strokeQuadBezier(Vec2d2 a, Vec2d2 b, Vec2d2 c, f64 widthNorm, Vec3f color) {
        constexpr int N = 12;
        std::array<Vec2f, N + 1> pts{};
        f32 minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
        for (int i = 0; i <= N; ++i) {
            const f64 t = static_cast<f64>(i) / N;
            const f64 u = 1.0 - t;
            const Vec2d2 p{u * u * a.x + 2.0 * u * t * b.x + t * t * c.x,
                           u * u * a.y + 2.0 * u * t * b.y + t * t * c.y};
            pts[i] = toPixel(p);
            minX = std::min(minX, pts[i].x); maxX = std::max(maxX, pts[i].x);
            minY = std::min(minY, pts[i].y); maxY = std::max(maxY, pts[i].y);
        }
        const f32 halfW = std::max(static_cast<f32>(widthNorm * 0.5 * txScale), 0.35f);
        const f32 pad = halfW + 1.5f;
        const i32 x0 = std::max(clipX0, static_cast<i32>(std::floor(minX - pad)));
        const i32 x1 = std::min(clipX1 - 1, static_cast<i32>(std::ceil(maxX + pad)));
        const i32 y0 = std::max(clipY0, static_cast<i32>(std::floor(minY - pad)));
        const i32 y1 = std::min(clipY1 - 1, static_cast<i32>(std::ceil(maxY + pad)));
        for (i32 py = y0; py <= y1; ++py) {
            const f32 y = static_cast<f32>(py) + 0.5f;
            for (i32 pxIdx = x0; pxIdx <= x1; ++pxIdx) {
                const f32 x = static_cast<f32>(pxIdx) + 0.5f;
                f32 minD2 = 1e9f;
                for (int i = 0; i < N; ++i) {
                    const f32 dx = pts[i + 1].x - pts[i].x, dy = pts[i + 1].y - pts[i].y;
                    const f32 l2 = dx * dx + dy * dy;
                    const f32 proj = l2 > 1e-8f ? std::clamp(((x - pts[i].x) * dx + (y - pts[i].y) * dy) / l2, 0.0f, 1.0f) : 0.0f;
                    const f32 qx = pts[i].x + dx * proj - x, qy = pts[i].y + dy * proj - y;
                    minD2 = std::min(minD2, qx * qx + qy * qy);
                }
                const f32 dist = std::sqrt(minD2) - halfW;
                const f32 cov = 1.0f - smoothstepF(-0.65f, 0.65f, dist);
                overPixel(pxIdx, py, color, cov);
            }
        }
    }

    void fillBlade(Vec2d2 a, Vec2d2 b, f64 width, f64 curve, Vec3f cBase, Vec3f cTip) {
        const f64 dx = b.x - a.x, dy = b.y - a.y;
        const f64 d = std::hypot(dx, dy);
        if (d <= 1e-9) return;
        const f64 u = -dy / d, v = dx / d;
        const Vec2d2 p0 = a;
        const Vec2d2 p1{a.x + 0.26 * dx + u * (width + curve), a.y + 0.26 * dy + v * (width + curve)};
        const Vec2d2 p2{a.x + 0.76 * dx + u * (width * 0.62 + curve), a.y + 0.76 * dy + v * (width * 0.62 + curve)};
        const Vec2d2 p3 = b;
        const Vec2d2 q1{a.x + 0.64 * dx + u * (curve - width * 0.56), a.y + 0.64 * dy + v * (curve - width * 0.56)};
        const Vec2d2 q2{a.x + 0.21 * dx + u * (curve - width), a.y + 0.21 * dy + v * (curve - width)};

        constexpr int M = 10;
        std::array<Vec2f, M * 2> poly{};
        auto evalC = [](Vec2d2 c0, Vec2d2 c1, Vec2d2 c2, Vec2d2 c3, f64 t) -> Vec2d2 {
            const f64 s = 1.0 - t;
            const f64 b0 = s * s * s, b1 = 3.0 * s * s * t, b2 = 3.0 * s * t * t, b3 = t * t * t;
            return {b0 * c0.x + b1 * c1.x + b2 * c2.x + b3 * c3.x,
                    b0 * c0.y + b1 * c1.y + b2 * c2.y + b3 * c3.y};
        };
        f32 minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
        for (int i = 0; i < M; ++i) {
            poly[i] = toPixel(evalC(p0, p1, p2, p3, static_cast<f64>(i) / M));
            poly[M + i] = toPixel(evalC(p3, q1, q2, p0, static_cast<f64>(i) / M));
        }
        for (const auto& pt : poly) {
            minX = std::min(minX, pt.x); maxX = std::max(maxX, pt.x);
            minY = std::min(minY, pt.y); maxY = std::max(maxY, pt.y);
        }
        const Vec2f pa = toPixel(a), pb = toPixel(b);
        const f32 gdx = pb.x - pa.x, gdy = pb.y - pa.y;
        const f32 gLen2 = std::max(gdx * gdx + gdy * gdy, 1e-6f);

        const i32 x0 = std::max(clipX0, static_cast<i32>(std::floor(minX - 1.5f)));
        const i32 x1 = std::min(clipX1 - 1, static_cast<i32>(std::ceil(maxX + 1.5f)));
        const i32 y0 = std::max(clipY0, static_cast<i32>(std::floor(minY - 1.5f)));
        const i32 y1 = std::min(clipY1 - 1, static_cast<i32>(std::ceil(maxY + 1.5f)));

        constexpr int PN = M * 2;
        for (i32 py = y0; py <= y1; ++py) {
            const f32 y = static_cast<f32>(py) + 0.5f;
            for (i32 pxIdx = x0; pxIdx <= x1; ++pxIdx) {
                const f32 x = static_cast<f32>(pxIdx) + 0.5f;
                bool inside = false;
                f32 minD2 = 1e9f;
                for (int i = 0, j = PN - 1; i < PN; j = i++) {
                    const Vec2f& pi = poly[i];
                    const Vec2f& pj = poly[j];
                    if (((pi.y > y) != (pj.y > y)) &&
                        (x < (pj.x - pi.x) * (y - pi.y) / (pj.y - pi.y) + pi.x)) {
                        inside = !inside;
                    }
                    const f32 ex = pj.x - pi.x, ey = pj.y - pi.y;
                    const f32 l2 = ex * ex + ey * ey;
                    const f32 pr = l2 > 1e-8f ? std::clamp(((x - pi.x) * ex + (y - pi.y) * ey) / l2, 0.0f, 1.0f) : 0.0f;
                    const f32 qx = pi.x + ex * pr - x, qy = pi.y + ey * pr - y;
                    minD2 = std::min(minD2, qx * qx + qy * qy);
                }
                const f32 sd = (inside ? -1.0f : 1.0f) * std::sqrt(minD2);
                const f32 cov = 1.0f - smoothstepF(-0.6f, 0.6f, sd);
                if (cov <= 0.0f) continue;
                const f32 gt = std::clamp(((x - pa.x) * gdx + (y - pa.y) * gdy) / gLen2, 0.0f, 1.0f);
                const Vec3f c{lerpF(cBase.x, cTip.x, gt), lerpF(cBase.y, cTip.y, gt), lerpF(cBase.z, cTip.z, gt)};
                overPixel(pxIdx, py, c, cov);
            }
        }
    }

    void fillDisk(f64 cx, f64 cy, f64 rx, f64 ry, Vec3f color) {
        if (rx <= 1e-8 || ry <= 1e-8) return;
        const Vec2f c = toPixel({cx, cy});
        const f32 prx = static_cast<f32>(rx * txScale), pry = static_cast<f32>(ry * txScale);
        const i32 x0 = std::max(clipX0, static_cast<i32>(std::floor(c.x - prx - 1.5f)));
        const i32 x1 = std::min(clipX1 - 1, static_cast<i32>(std::ceil(c.x + prx + 1.5f)));
        const i32 y0 = std::max(clipY0, static_cast<i32>(std::floor(c.y - pry - 1.5f)));
        const i32 y1 = std::min(clipY1 - 1, static_cast<i32>(std::ceil(c.y + pry + 1.5f)));
        for (i32 py = y0; py <= y1; ++py) {
            const f32 dy = (static_cast<f32>(py) + 0.5f - c.y) / pry;
            for (i32 pxIdx = x0; pxIdx <= x1; ++pxIdx) {
                const f32 dx = (static_cast<f32>(pxIdx) + 0.5f - c.x) / prx;
                const f32 r = std::hypot(dx, dy);
                const f32 grad = std::max(std::hypot(dx / prx, dy / pry), 1e-4f);
                const f32 pxDist = (r - 1.0f) / grad;
                const f32 cov = 1.0f - smoothstepF(-0.6f, 0.6f, pxDist);
                overPixel(pxIdx, py, color, cov);
            }
        }
    }
};

std::vector<u8> rasterizeGardenFoliagePng(const PlantParams& p) {
    const bool staged = isStagedFoliagePreset(p.preset);
    const u32 side = kFoliageSize * (staged ? 2u : 1u);
    CanvasBuffer canvas(side);
    const bool palm = (p.preset == PlantPreset::Palm);
    const f64 season = 0.5 + 0.5 * std::cos((p.dayOfYear - 174.0) * kTau / 365.0);

    auto randG = [](i32 i, i32 k) -> f64 { return plantNoise(213, i, k); };
    auto green = [&](i32 id, f64 value = 0.0) -> Vec3f {
        const f64 dry = 1.0 - season;
        const f64 shade = randG(id, 12);
        return CanvasBuffer::hslRgb(
            lerpD(palm ? 91.0 : 98.0, 49.0, dry * 0.88 + shade * 0.11),
            25.0 + 18.0 * shade,
            19.0 + 14.0 * shade + 8.0 * dry + value);
    };

    auto drawBloom = [&](f64 cx, f64 cy, f64 bScale, i32 id) {
        auto tp = [&](f64 x, f64 y) -> Vec2d2 { return {cx + x * bScale, cy + y * bScale}; };
        const f64 tilt = 0.39 + randG(id, 15) * 0.56;
        const f64 phase = randG(id, 9) * kTau;
        if (p.preset == PlantPreset::Lavender) {
            canvas.strokeQuadBezier(tp(0.0, -0.041), tp(-0.004, 0.041), tp(0.009, 0.119), 0.004 * bScale, green(id));
            for (int row = 0; row < 8; ++row) {
                for (int fIdx = 0; fIdx < 2; ++fIdx) {
                    const f64 flip = (fIdx == 0) ? -1.0 : 1.0;
                    const f64 t = static_cast<f64>(row) / 8.0;
                    const f64 reach = 0.045 * (1.0 - 0.67 * t);
                    const f64 ax = 0.008 * t, ay = 0.105 * t;
                    canvas.fillBlade(tp(ax, ay), tp(ax + reach * flip, ay + 0.013),
                                     0.013 * (1.0 - 0.48 * t) * bScale, flip * 0.004 * bScale,
                                     CanvasBuffer::hexRgb("#4f4955"),
                                     CanvasBuffer::hexRgb((row % 2) ? "#95869c" : "#82768d"));
                }
            }
            return;
        }
        if (p.preset == PlantPreset::Iris) {
            for (int petal = 0; petal < 3; ++petal) {
                const f64 a = petal * kTau / 3.0 + phase;
                const f64 sd = std::cos(a), lift = std::sin(a);
                canvas.fillBlade(tp(0, 0), tp(0.067 * sd, 0.049 + 0.039 * lift), 0.037 * bScale, 0.012 * sd * bScale,
                                 CanvasBuffer::hexRgb("#b6a8c1"), CanvasBuffer::hexRgb("#69557e"));
                canvas.fillBlade(tp(0, 0), tp(0.103 * sd, -0.036 + 0.034 * lift), 0.031 * bScale, -0.009 * sd * bScale,
                                 CanvasBuffer::hexRgb("#9685a6"), CanvasBuffer::hexRgb("#594e70"));
                canvas.strokeQuadBezier(tp(0, -0.004), tp(0.020 * sd, -0.007), tp(0.040 * sd, -0.014 + 0.014 * lift),
                                        0.006 * bScale, CanvasBuffer::hexRgb("#b09b6e"));
            }
            return;
        }
        const bool daisy = (p.preset == PlantPreset::Daisy);
        const int count = daisy ? 13 : 4;
        const f64 r = (daisy ? 0.071 : 0.093) * (0.82 + 0.27 * randG(id, 14));
        for (int k = 0; k < count; ++k) {
            const f64 a = phase + k * kTau / count;
            const f64 sd = std::cos(a), lift = std::sin(a);
            canvas.fillBlade(tp(0, 0), tp(r * sd, r * tilt * lift + (daisy ? 0.0 : 0.020)),
                             (daisy ? 0.017 : r * 0.60) * bScale, r * sd * 0.09 * bScale,
                             CanvasBuffer::hexRgb(daisy ? "#c7c4b1" : "#743833"),
                             CanvasBuffer::hexRgb(daisy ? (k % 2 ? "#deddd1" : "#d4d1c4") : (k % 2 ? "#aa5f52" : "#b76a59")));
        }
        canvas.fillDisk(cx, cy, r * (daisy ? 0.27 : 0.23) * bScale, r * 0.22 * tilt * bScale,
                        CanvasBuffer::hexRgb(daisy ? "#ac762c" : "#352e32"));
        for (int k = 0; k < 10; ++k) {
            const f64 a = k * kGolden, d = r * 0.17 * std::sqrt(static_cast<f64>(k) / 10.0);
            canvas.fillDisk(cx + std::cos(a) * d * bScale, cy + std::sin(a) * d * tilt * bScale,
                            0.0026 * bScale, 0.0022 * bScale,
                            CanvasBuffer::hexRgb(daisy ? "#c49b55" : "#766b54"));
        }
    };

    if (palm || p.preset == PlantPreset::Fern) {
        canvas.txOffX = 0.0;
        canvas.txOffY = static_cast<f64>(kFoliageSize);
        auto axisFn = [palm](f64 t) -> Vec2d2 {
            const f64 v = lerpD(palm ? 0.021 : 0.0, 0.964, t), s = std::sin(kPiD * t);
            return {v + 0.022 * s, v - 0.026 * s};
        };
        const int count = palm ? 24 : 16;
        canvas.strokeQuadBezier(axisFn(0.0), {0.52, 0.45}, axisFn(1.0), palm ? 0.017 : 0.012,
                                CanvasBuffer::hexRgb(palm ? "#68713d" : "#687848"));
        for (int i = 0; i < count; ++i) {
            for (int sign : {-1, 1}) {
                const i32 id = i * 2 + (sign + 1) / 2;
                if (palm && randG(id, 8) >= p.density / 100.0) continue;
                const f64 f = (static_cast<f64>(i) + 0.28 + (sign + 1) * 0.14 + 0.18 * randG(id, 0)) / count;
                const f64 t = lerpD(palm ? 0.21 : 0.115, 0.97, f);
                const Vec2d2 root = axisFn(t);
                const f64 reach = (palm ? 0.34 : 0.38) *
                                  (palm ? std::pow(std::sin(kPiD * std::pow(f, 0.81)), 0.83)
                                        : ((0.39 + 0.70 * std::pow(std::sin(kPiD * std::pow(f, 0.70)), 0.8)) * (1.0 - 0.65 * f))) *
                                  (0.90 + 0.12 * randG(id, 3));
                const f64 advance = (palm ? 0.09 : 0.115) * (1.0 - 0.55 * f);
                const Vec2d2 tip{root.x + advance + reach * sign, root.y + advance - reach * sign};
                if (palm) {
                    canvas.fillBlade(root, tip, 0.014 * (0.85 + 0.25 * randG(id, 5)), 0.019 * sign, green(id), green(id, 11.0));
                    canvas.strokeQuadBezier(root, {(root.x + tip.x) * 0.5 + 0.007, (root.y + tip.y) * 0.5 + 0.007},
                                            tip, 0.0016, green(id, 16.0));
                } else {
                    auto pinna = [&](f64 u) -> Vec2d2 {
                        return {lerpD(root.x, tip.x, u) + 0.013 * std::sin(kPiD * u),
                                lerpD(root.y, tip.y, u) + 0.013 * std::sin(kPiD * u)};
                    };
                    const f64 dx = tip.x - root.x, dy = tip.y - root.y, d = std::hypot(dx, dy);
                    if (d <= 1e-9) continue;
                    const Vec2d2 across{-dy / d, dx / d};
                    canvas.fillBlade(root, tip, 0.010 + 0.014 * (1.0 - f), 0.009 * sign, green(id, -4.0), green(id, 4.0));
                    const int pairs = static_cast<int>(std::llround(6.0 + reach * 16.0));
                    for (int k = 0; k < pairs; ++k) {
                        for (int flank : {-1, 1}) {
                            const f64 at = (static_cast<f64>(k) + 0.20 + 0.18 * (flank + 1)) / pairs;
                            const Vec2d2 a = pinna(at);
                            const f64 w = (0.021 + 0.032 * (1.0 - f)) * std::pow(1.0 - at, 0.64) *
                                          (0.76 + 0.24 * std::sin(kPiD * at));
                            const Vec2d2 end = pinna(std::min(1.0, at + 0.15));
                            canvas.fillBlade(a, {end.x + flank * across.x * w, end.y + flank * across.y * w},
                                             (0.010 + 0.008 * (1.0 - f)) * (1.0 - 0.54 * at),
                                             flank * 0.003, green(id, -5.0), green(id, 3.0 + (k % 3)));
                        }
                    }
                }
            }
        }
    } else {
        const bool grass = (p.preset == PlantPreset::Grass || p.preset == PlantPreset::TallGrass);
        const bool tall = (p.preset == PlantPreset::TallGrass);
        const int count = grass ? (tall ? 17 : 36) : 7;
        for (int stage = 0; stage < (staged ? 4 : 1); ++stage) {
            const i32 ox = (stage & 1) * static_cast<i32>(kFoliageSize);
            const i32 oy = (stage >> 1) * static_cast<i32>(kFoliageSize);
            canvas.txOffX = static_cast<f64>(ox);
            canvas.txOffY = static_cast<f64>(oy + static_cast<i32>(kFoliageSize));
            canvas.clipX0 = ox; canvas.clipY0 = oy;
            canvas.clipX1 = ox + static_cast<i32>(kFoliageSize);
            canvas.clipY1 = oy + static_cast<i32>(kFoliageSize);

            for (int i = 0; i < count; ++i) {
                const Vec2d2 root{0.06 + 0.88 * (static_cast<f64>(i) + randG(i, 1)) / count, 0.0};
                const f64 reach = (randG(i, 0) - 0.5) * (grass ? 0.45 : 0.19);
                Vec2d2 top{std::clamp(root.x + reach, 0.025, 0.975),
                           (grass && !tall ? 0.36 : 0.52) + (grass && !tall ? 0.58 : 0.35) * randG(i, 2)};
                const Vec2d2 mid{lerpD(root.x, top.x, 0.24), lerpD(root.y, top.y, 0.60)};
                if (grass) {
                    const f64 width = (tall ? 0.020 : 0.019) * (0.49 + randG(i, 4));
                    canvas.fillBlade(root, top, width, reach * 0.31, green(i, -6.0), green(i, tall ? 8.0 : 13.0));
                    canvas.strokeQuadBezier(root, mid, top, 0.0015, green(i, 9.0));
                    if (tall && stage >= 2 && i % 3 == 0) {
                        const int kMax = (stage == 2) ? 4 : 8;
                        for (int k = 0; k < kMax; ++k) {
                            const f64 at = 0.73 + k * 0.030;
                            const Vec2d2 b{lerpD(mid.x, top.x, at), lerpD(mid.y, top.y, at)};
                            canvas.fillBlade(b, {b.x + (k % 2 ? -1.0 : 1.0) * (0.032 - 0.002 * k),
                                                 b.y + 0.035 + randG(i * 8 + k, 5) * 0.016},
                                             0.008, 0.005, CanvasBuffer::hexRgb("#82704e"), CanvasBuffer::hexRgb("#b4a27c"));
                        }
                    }
                    continue;
                }
                const f64 rise = top.y - root.y;
                const bool sword = (p.preset == PlantPreset::Iris);
                const f64 stalk = (stage == 0) ? 0.16 : (stage == 1 ? 0.56 : (stage == 2 ? 0.85 : 1.0));
                top.y = root.y + stalk * rise;
                if (stage) {
                    canvas.strokeQuadBezier(root, {mid.x, root.y + stalk * (mid.y - root.y)}, top, 0.005, green(i, -2.0));
                }
                const int leaves = sword ? 5 : (p.preset == PlantPreset::Lavender ? 7 : 4);
                for (int k = 0; k < leaves; ++k) {
                    const f64 flip = (k % 2) ? -1.0 : 1.0;
                    const f64 f = (static_cast<f64>(k) + 0.35) / leaves;
                    const f64 t = stage ? (sword ? 0.13 : 0.08 + 0.52 * f) : 0.0;
                    const Vec2d2 a{lerpD(root.x, top.x, t), root.y + stalk * rise * t};
                    const Vec2d2 b{std::clamp(a.x + flip * (0.052 + 0.06 * randG(i * 8 + k, 10)), 0.014, 0.986),
                                   a.y + rise * (sword ? 0.58 : 0.14 + 0.12 * randG(i * 8 + k, 11))};
                    canvas.fillBlade(a, b, p.preset == PlantPreset::Poppy ? 0.023 : 0.012,
                                     flip * 0.021, green(i, -4.0), green(i, 8.0));
                }
                if (season > 0.30 && stage) {
                    if (stage == 1) {
                        canvas.fillBlade({top.x, top.y - 0.016}, {top.x + 0.011, top.y + 0.034}, 0.016, 0.004,
                                         green(i, -4.0), green(i, 5.0));
                    } else {
                        const f64 bScale = (stage == 2) ? (0.52 + 0.18 * randG(i, 11)) : 1.0;
                        drawBloom(top.x, top.y, bScale, i);
                    }
                }
            }
        }
    }

    std::vector<u8> rgba(static_cast<size_t>(side) * side * 4u, 0u);
    for (size_t i = 0; i < canvas.px.size(); ++i) {
        const f32 a = satF(canvas.px[i].w);
        if (a <= 0.0f) continue;
        const f32 invA = 1.0f / std::max(a, 0.001f);
        rgba[i * 4u + 0u] = static_cast<u8>(std::clamp(std::lround(canvas.px[i].x * invA * 255.0f), 0l, 255l));
        rgba[i * 4u + 1u] = static_cast<u8>(std::clamp(std::lround(canvas.px[i].y * invA * 255.0f), 0l, 255l));
        rgba[i * 4u + 2u] = static_cast<u8>(std::clamp(std::lround(canvas.px[i].z * invA * 255.0f), 0l, 255l));
        rgba[i * 4u + 3u] = static_cast<u8>(std::clamp(std::lround(a * 255.0f), 0l, 255l));
    }
    return io::encodeRgbaPng(side, side, rgba);
}

void buildBarkRgbaPixels(std::vector<u8>& color, std::vector<u8>& normal) {
    constexpr u32 size = 192u;
    std::vector<f32> height(size * size, 0.0f);
    color.assign(size * size * 4u, 255u);
    normal.assign(size * size * 4u, 255u);

    auto grain = [](f64 x, f64 y, i32 nx, i32 ny, i32 seed) -> f64 {
        const f64 xx = x * nx, yy = y * ny;
        const i32 ix = static_cast<i32>(std::floor(xx));
        const i32 iy = static_cast<i32>(std::floor(yy));
        const f64 a = easeD(0.0, 1.0, xx - ix);
        const f64 b = easeD(0.0, 1.0, yy - iy);
        auto at = [&](i32 i, i32 j) -> f64 {
            return plantNoise(seed, ((ix + i) % nx + nx) % nx, ((iy + j) % ny + ny) % ny);
        };
        return lerpD(lerpD(at(0, 0), at(1, 0), a), lerpD(at(0, 1), at(1, 1), a), b);
    };

    for (u32 y = 0; y < size; ++y) {
        for (u32 x = 0; x < size; ++x) {
            const f64 u = static_cast<f64>(x) / size;
            const f64 v = static_cast<f64>(y) / size;
            const f64 w = u + 0.039 * grain(u, v, 5, 3, 11) + 0.012 * grain(u, v, 11, 8, 8);
            const f64 furrow = std::abs(2.0 * grain(w, v, 19, 4, 13) - 1.0);
            const f64 fibre = grain(w, v, 63, 9, 4);
            const f64 fine = grain(u, v, 89, 59, 17);
            const f64 h = 0.64 * easeD(0.08, 0.48, furrow) + 0.23 * fibre + 0.13 * fine;
            const size_t i = static_cast<size_t>(y) * size + x;
            const size_t o = i * 4u;
            height[i] = static_cast<f32>(h);
            color[o + 0] = static_cast<u8>(static_cast<i32>(69.0 + 32.0 * h + 2.0 * fine) & 0xFF);
            color[o + 1] = static_cast<u8>(static_cast<i32>(58.0 + 29.0 * h + 2.0 * fine) & 0xFF);
            color[o + 2] = static_cast<u8>(static_cast<i32>(49.0 + 23.0 * h + 2.0 * fine) & 0xFF);
            color[o + 3] = 255u;
        }
    }
    auto atH = [&](i32 x, i32 y) -> f64 {
        const u32 wx = static_cast<u32>((x + static_cast<i32>(size)) % static_cast<i32>(size));
        const u32 wy = static_cast<u32>((y + static_cast<i32>(size)) % static_cast<i32>(size));
        return static_cast<f64>(height[static_cast<size_t>(wy) * size + wx]);
    };
    for (i32 y = 0; y < static_cast<i32>(size); ++y) {
        for (i32 x = 0; x < static_cast<i32>(size); ++x) {
            const f64 nx = 0.55 * (atH(x - 1, y) - atH(x + 1, y));
            const f64 ny = 0.55 * (atH(x, y - 1) - atH(x, y + 1));
            const f64 inv = 1.0 / std::hypot(nx, ny, 1.0);
            const size_t o = static_cast<size_t>(y * static_cast<i32>(size) + x) * 4u;
            normal[o + 0] = static_cast<u8>(std::clamp(roundInt((0.5 + 0.5 * nx * inv) * 255.0), 0, 255));
            normal[o + 1] = static_cast<u8>(std::clamp(roundInt((0.5 + 0.5 * ny * inv) * 255.0), 0, 255));
            normal[o + 2] = static_cast<u8>(std::clamp(roundInt((0.5 + 0.5 * inv) * 255.0), 0, 255));
            normal[o + 3] = 255u;
        }
    }
}

struct BarkTextures {
    std::vector<u8> colorPng;
    std::vector<u8> normalPng;
};

const BarkTextures& getCachedBarkTextures() {
    static const BarkTextures kBark = []() -> BarkTextures {
        constexpr u32 size = 192u;
        std::vector<u8> color, normal;
        buildBarkRgbaPixels(color, normal);
        return {io::encodeRgbaPng(size, size, color), io::encodeRgbaPng(size, size, normal)};
    }();
    return kBark;
}

std::string fmtKeyNum(f64 v) {
    const f64 rounded = std::round(v);
    if (std::abs(v - rounded) < 1e-6) {
        return std::to_string(static_cast<i64>(rounded));
    }
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.2f", v);
    return std::string(buf);
}

} // namespace

PlantSeasonColors computePlantSeason(PlantPreset preset, f64 dayOfYear) {
    PlantSeasonColors out{};
    out.isEvergreen = isEvergreenPreset(preset);
    const f32 day = static_cast<f32>(std::clamp(dayOfYear, 1.0, 365.0));

    out.barkRgb = {0.34f, 0.27f, 0.22f};

    Vec3f summer{0.23f, 0.42f, 0.15f};
    if (preset == PlantPreset::Spruce) summer = {0.13f, 0.29f, 0.16f};
    else if (preset == PlantPreset::Pine) summer = {0.17f, 0.33f, 0.17f};
    else if (preset == PlantPreset::Birch) summer = {0.30f, 0.50f, 0.18f};
    else if (preset == PlantPreset::Willow) summer = {0.32f, 0.48f, 0.20f};
    else if (preset == PlantPreset::Palm) summer = {0.22f, 0.44f, 0.14f};
    else if (preset == PlantPreset::Grass || preset == PlantPreset::TallGrass) summer = {0.28f, 0.47f, 0.16f};
    else if (preset == PlantPreset::Lavender) summer = {0.46f, 0.32f, 0.68f};
    else if (preset == PlantPreset::Poppy) summer = {0.72f, 0.16f, 0.14f};
    else if (preset == PlantPreset::Daisy) summer = {0.86f, 0.86f, 0.78f};
    else if (preset == PlantPreset::Iris) summer = {0.38f, 0.28f, 0.72f};

    if (out.isEvergreen) {
        out.foliageRgb = summer;
        out.foliageDensity = 1.0f;
        return out;
    }

    if (day < 88.0f || day > 327.0f) {
        out.foliageDensity = 0.0f;
        out.foliageRgb = {0.42f, 0.28f, 0.14f};
    } else if (day < 135.0f) {
        const f32 t = (day - 88.0f) / 47.0f;
        out.foliageDensity = 0.25f + 0.75f * t;
        const Vec3f springBud{0.44f, 0.62f, 0.20f};
        out.foliageRgb = springBud * (1.0f - t) + summer * t;
    } else if (day <= 255.0f) {
        out.foliageDensity = 1.0f;
        out.foliageRgb = summer;
    } else {
        const f32 t = (day - 255.0f) / 72.0f;
        out.foliageDensity = std::clamp(1.0f - 0.85f * t * t, 0.12f, 1.0f);
        const Vec3f gold{0.76f, 0.56f, 0.12f};
        const Vec3f crimson{0.62f, 0.22f, 0.10f};
        out.foliageRgb = (t < 0.55f) ? (summer * (1.0f - t / 0.55f) + gold * (t / 0.55f))
                                     : (gold * (1.0f - (t - 0.55f) / 0.45f) + crimson * ((t - 0.55f) / 0.45f));
    }
    return out;
}

std::string computePlantFoliageKey(const PlantParams& params) {
    const std::string form = plantPresetId(params.preset);
    const std::string category = (params.preset == PlantPreset::Fern) ? "pinnate"
                                 : (usesGardenFoliagePreset(params.preset) && params.preset != PlantPreset::Palm) ? "grounded"
                                                                                                                : "canopy";
    std::string key = category + "/" + form + "/" + fmtKeyNum(params.dayOfYear);
    if (params.preset == PlantPreset::Palm) {
        key += "/" + fmtKeyNum(params.density);
    }
    if (!usesGardenFoliagePreset(params.preset)) {
        const f64 effDens = (isGroundPreset(params.preset) && params.coniferShape <= 16.0) ? 1.0 : params.density;
        key += "/" + fmtKeyNum(params.coniferShape) + "/" + fmtKeyNum(effDens) +
               "/" + fmtKeyNum(params.leafSlenderness) + "/" + fmtKeyNum(params.twigThickness);
    }
    return key;
}

std::vector<u8> generateProceduralBarkPng(PlantPreset /*preset*/) {
    return getCachedBarkTextures().colorPng;
}

std::vector<u8> generateProceduralBarkNormalPng(PlantPreset /*preset*/) {
    return getCachedBarkTextures().normalPng;
}

std::vector<u8> generateProceduralFoliagePng(const PlantParams& params) {
    const std::string key = computePlantFoliageKey(params);
    struct CacheEntry { std::string key; std::vector<u8> png; u64 stamp = 0u; };
    static std::mutex s_cacheMutex;
    static std::array<CacheEntry, 12> s_cache{};
    static u64 s_clock = 0u;
    {
        std::lock_guard<std::mutex> lock(s_cacheMutex);
        for (auto& e : s_cache) {
            if (!e.key.empty() && e.key == key) {
                e.stamp = ++s_clock;
                return e.png;
            }
        }
    }

    std::vector<u8> png = usesGardenFoliagePreset(params.preset)
                              ? rasterizeGardenFoliagePng(params)
                              : rasterizeWgslFoliagePng(params);

    {
        std::lock_guard<std::mutex> lock(s_cacheMutex);
        for (auto& e : s_cache) {
            if (!e.key.empty() && e.key == key) {
                e.stamp = ++s_clock;
                return png;
            }
        }
        size_t slot = 0u;
        u64 oldest = std::numeric_limits<u64>::max();
        for (size_t i = 0; i < s_cache.size(); ++i) {
            if (s_cache[i].key.empty()) { slot = i; break; }
            if (s_cache[i].stamp < oldest) { oldest = s_cache[i].stamp; slot = i; }
        }
        s_cache[slot].key = key;
        s_cache[slot].png = png;
        s_cache[slot].stamp = ++s_clock;
    }
    return png;
}

std::vector<u8> generateProceduralFoliagePng(PlantPreset preset, f64 dayOfYear) {
    PlantParams pp = defaultPlantParams(preset, 0.001);
    pp.dayOfYear = dayOfYear;
    return generateProceduralFoliagePng(pp);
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
    case PlantPreset::Oak:       p.heightMm = 10000; p.trunks = 1; p.spread = 86; p.coniferShape = 0;   p.branching = 76; p.crookedness = 61; p.trunkThickness = 74; p.leafSlenderness = 40; p.seed = 29; break;
    case PlantPreset::Poplar:    p.heightMm = 17000; p.trunks = 1; p.spread = 19; p.coniferShape = 0;   p.branching = 79; p.crookedness = 29; p.trunkThickness = 43; p.leafSlenderness = 40; p.seed = 63; break;
    case PlantPreset::Bush:      p.heightMm =  2900; p.trunks = 7; p.spread = 95; p.coniferShape = 0;   p.branching = 83; p.crookedness = 66; p.trunkThickness = 23; p.leafSlenderness = 40; p.seed = 14; break;
    case PlantPreset::Spruce:    p.heightMm = 12000; p.trunks = 1; p.spread = 47; p.coniferShape = 100; p.branching = 74; p.crookedness = 18; p.trunkThickness = 41; p.leafSlenderness = 40; p.seed = 38; break;
    case PlantPreset::Pine:      p.heightMm = 15500; p.trunks = 1; p.spread = 68; p.coniferShape = 100; p.branching = 55; p.crookedness = 47; p.trunkThickness = 49; p.leafSlenderness = 40; p.seed = 52; break;
    case PlantPreset::Birch:     p.heightMm = 13000; p.trunks = 1; p.spread = 41; p.coniferShape = 0;   p.branching = 69; p.crookedness = 24; p.trunkThickness = 31; p.leafSlenderness = 65; p.seed = 75; break;
    case PlantPreset::Palm:      p.heightMm =  8500; p.trunks = 1; p.spread = 65; p.coniferShape = 0;   p.branching = 46; p.crookedness = 37; p.trunkThickness = 43; p.leafSlenderness = 40; p.seed = 91; break;
    case PlantPreset::Willow:    p.heightMm =  9500; p.trunks = 1; p.spread = 96; p.coniferShape = 0;   p.branching = 93; p.crookedness = 65; p.trunkThickness = 69; p.leafSlenderness = 86; p.seed = 81; break;
    case PlantPreset::Fern:      p.heightMm =   850; p.seed = 19; break;
    case PlantPreset::Shrub:     p.heightMm =  1250; p.trunks = 6; p.spread = 72; p.branching = 58; p.trunkThickness = 16; p.seed = 19; break;
    case PlantPreset::Grass:     p.heightMm =   310; p.seed = 19; break;
    case PlantPreset::TallGrass: p.heightMm =  1450; p.seed = 19; break;
    case PlantPreset::Daisy:     p.heightMm =   520; p.seed = 19; break;
    case PlantPreset::Poppy:     p.heightMm =   730; p.seed = 19; break;
    case PlantPreset::Lavender:  p.heightMm =   840; p.seed = 19; break;
    case PlantPreset::Iris:      p.heightMm =   695; p.seed = 19; break;
    default: break;
    }
    return p;
}

void generateProceduralBarkPixels(std::vector<u8>& outColorRgba,
                                  std::vector<u8>& outNormalRgba) {
    buildBarkRgbaPixels(outColorRgba, outNormalRgba);
}

// Count the same branches the generator will visit. The upper bound includes
// every potentially visible arm before age, random fans and shadow pruning.
struct PlantPlan {
    int limbs = 0, tiers = 0, sprays = 0;
    u32 shoots = 0;

    bool admit(const PlantParams& p) {
        if (p.preset >= PlantPreset::Count || !p.trunks || !(p.heightMm > 0) ||
            !(p.heightMm <= std::numeric_limits<f32>::max()) ||
            !std::isfinite(p.branching) || !std::isfinite(p.coniferShape) ||
            !std::isfinite(p.growth) || !std::isfinite(p.density)) return false;
        const f64 density = std::clamp(p.density, 0.0, 100.0);
        const f64 age = std::clamp(p.growth, 0.0, 100.0) / 100.0;
        if (age == 0 || (isGroundPreset(p.preset) && !density)) return true;
        const f64 height = p.heightMm * p.unitScale * age;
        if (!(height >= std::numeric_limits<f32>::min() && height <= std::numeric_limits<f32>::max())) return false;
        const f64 b = std::clamp(p.branching, 0.0, 100.0) / 100.0;
        const u64 n = p.trunks;
        u64 rings = 0, cards = 0;
        if (p.preset == PlantPreset::Shrub) {
            shoots = std::max(1u, static_cast<u32>(std::ceil(n * density / 100.0)));
            sprays = std::max(1, static_cast<int>(std::ceil((5.0 + 5.0 * b) * density / 100.0)));
            cards = static_cast<u64>(shoots) * sprays;
        } else if (isGroundPreset(p.preset)) {
            cards = 32; // At most 16 two-sided clumps or 14 fronds, independent of trunks.
        } else {
            rings = n * (n == 1 ? 8 : 6);
            const f64 habit = std::clamp(p.coniferShape, 0.0, 100.0) / 100.0;
            const f64 broad = 1.0 - easeD(0.32, 0.89, habit), pine = easeD(0.16, 0.86, habit);
            if (p.preset == PlantPreset::Palm) {
                cards = n * 24;
            } else {
                if (broad > 0.025) {
                    limbs = std::max(1, roundInt((5.0 + 8.0 * b) * broad / (1.0 + 0.52 * (n - 1))));
                    const u64 forks = n <= 2 ? n * ((limbs + 1) / 2) : (limbs > 1 ? 1 : 0);
                    rings += n * limbs * 4 + forks * 3;
                    cards += n * (limbs * (12 + 4) + 11 + 5 + 6) + forks * 5;
                }
                if (pine > 0.025 && p.preset == PlantPreset::Pine) {
                    tiers = roundInt(4.0 + 4.0 * b);
                    rings += n * tiers * 6 * 3;
                    cards += n * (tiers * 6 * 4 + 6);
                } else if (pine > 0.025) {
                    tiers = std::max(2, roundInt((6.0 + 8.0 * b) * pine / (1.0 + 0.25 * (n - 1))));
                    const int rays = std::max(3, roundInt((4.0 + 3.5 * b) / (1.0 + 0.13 * (n - 1))));
                    cards += n * (tiers * rays * 3 + 8);
                }
            }
        }
        // A sleeve ring refines to 16 sides, a bent card to six spans.
        // Cover staging + output, six UV corners per vertex, vector growth and preview.
        const u64 vertices = 16 * rings + 12 * cards;
        constexpr u64 bytes = 2 * (2 * sizeof(Vec3d) + sizeof(Vec3f) + sizeof(Vec2d) +
                                   6 * (sizeof(u32) + 2 * sizeof(f32))) + sizeof(Vec3f) * 3;
        return vertices <= UINT32_MAX / 6 && vertices <= ExpansionBudget::available() / bytes;
    }
};

bool plantExpansionFits(const PlantParams& params) {
    if (!PlantPlan{}.admit(params)) return false;
    if (params.heightMm <= std::sqrt(static_cast<f64>(std::numeric_limits<f32>::max()))) return true;
    // A valid height can have wider branches. In the overflow range evaluate
    // their actual millimetre coordinates before publishing either host's edit.
    auto mm = params;
    mm.unitScale = 1.0;
    WebPlantResult result;
    return generateProceduralPlantWeb(mm, true, result);
}

bool generateProceduralPlantWeb(const PlantParams& params,
                                bool withPreview,
                                WebPlantResult& out) {
    out = {};
    PlantPlan plan;
    if (!plan.admit(params) ||
        !std::isfinite(params.spread) || !std::isfinite(params.crookedness) ||
        !std::isfinite(params.trunkThickness) ||
        !std::isfinite(params.dayOfYear) || !std::isfinite(params.twigThickness) ||
        !std::isfinite(params.leafSlenderness) ||
        !std::isfinite(params.unitScale) || !(params.unitScale > 0.0) ||
        !std::isfinite(params.creaseAngleDeg)) {
        return false;
    }
    const f64 age = std::clamp(params.growth, 0.0, 100.0) / 100.0;
    const f64 densPct = std::clamp(params.density, 0.0, 100.0);
    const bool ground = isGroundPreset(params.preset);
    const bool fern = (params.preset == PlantPreset::Fern);
    if (!(age > 0.0) || (ground && !(densPct > 0.0))) {
        out.empty = true;
        return true;
    }

    struct SleeveEntry {
        std::vector<Vec3d> points;
        std::vector<f64> radii;
        bool grounded = false;
        OpenSleeveSurface surface;
    };
    struct CardRecord {
        Vec3d root;
        i32 layer = 0;
        Vec3d dir;
        i32 spans = 2;
        Vec3d side;
        f64 twist = 0.0;
        Vec3d normal;
        f64 cup = 0.0;
    };
    struct PatchQuad {
        Vec3d c[4];
    };

    std::vector<SleeveEntry> sleeves;
    std::vector<CardRecord> cards;
    std::vector<PatchQuad> patchCards;
    std::vector<i32> patchStages;

    auto rand = [seed = params.seed](u32 id, u32 k) -> f64 {
        return plantNoise(seed, id, k);
    };
    auto appendSleeve = [&](std::vector<Vec3d> pts, std::vector<f64> rad, bool grounded = false) {
        OpenSleeveSurface surf = openSleeve(pts, rad, 6u, grounded);
        sleeves.push_back({std::move(pts), std::move(rad), grounded, std::move(surf)});
    };
    auto sampleStem = [](const std::vector<Vec3d>& path, f64 t) -> Vec3d {
        const f64 x = sat(t) * static_cast<f64>(path.size() - 1u);
        const size_t i = std::min(path.size() - 2u, static_cast<size_t>(std::floor(x)));
        return mix3D(path[i], path[i + 1u], x - static_cast<f64>(i));
    };
    auto pushCard = [&](Vec3d root, Vec3d direction, f64 len, f64 width, f64 roll, f64 bend, f64 twist, i32 layer, u32 id) {
        const Vec3d f = normD(direction);
        const Vec3d horizontal = (std::abs(f.y) > 0.9999) ? azimuthD(rand(id, 95) * kTau) : normD(cross({0.0, 1.0, 0.0}, f));
        const Vec3d upper = normD(cross(f, horizontal));
        const Vec3d side = horizontal * std::cos(roll) + upper * std::sin(roll);
        const Vec3d normal = normD(cross(f, side));
        const i32 rawSpans = 2 * std::min(3, std::max(1, static_cast<i32>(std::ceil(std::atan(4.0 * std::abs(bend)) / (fern ? (kPiD / 12.0) : (kPiD / 7.0))))));
        const f64 cup = (fern || params.preset == PlantPreset::Palm)
                            ? 0.0
                            : ((bend < 0.0 ? -1.0 : 1.0) * (layer >= 2 ? (0.035 + 0.045 * rand(id, 96)) : (0.045 + 0.075 * rand(id, 96))));
        cards.push_back({root, layer, f * len, rawSpans, side * (len * width), len * twist, normal * (len * bend), len * cup});
    };
    auto leafFan = [&](Vec3d root, Vec3d heading, f64 size, f64 width, u32 id, i32 layer, f64 exposure) {
        const f64 slope = lerpD(-0.46, 0.88, rand(id, 83)) + 0.20 * exposure;
        const Vec3d direction{heading.x, slope, heading.z};
        const f64 roll = (rand(id, 84) < 0.5 ? -1.0 : 1.0) * std::acos(lerpD(0.48, 0.98, rand(id, 88)));
        const f64 arch = (0.13 + 0.055 * rand(id, 85)) * (rand(id, 86) < 0.24 ? -1.0 : 1.0);
        pushCard(root, direction, size, width, roll, arch, (rand(id, 87) - 0.5) * 0.28, layer, id);
    };

    const u32 nTrunks = params.trunks;
    const f64 spread = std::clamp(params.spread, 0.0, 100.0) / 100.0;
    const f64 habit = std::clamp(params.coniferShape, 0.0, 100.0) / 100.0;
    const f64 branchiness = std::clamp(params.branching, 0.0, 100.0) / 100.0;
    const f64 kink = std::clamp(params.crookedness, 0.0, 100.0) / 100.0;
    const f64 thick = std::clamp(params.trunkThickness, 0.0, 100.0) / 100.0;
    const f64 broad = 1.0 - easeD(0.32, 0.89, habit);
    const f64 pine = easeD(0.16, 0.86, habit);
    const f64 clump = (nTrunks > 1) ? (1.0 - 1.0 / nTrunks) : 0.0;

    const bool patch = ground && !fern && params.preset != PlantPreset::Shrub;
    if (patch) {
        const bool isGrass = (params.preset == PlantPreset::Grass);
        const bool isFlower = isFlowerPreset(params.preset);
        const int maxClumps = isGrass ? 16 : 9;
        const int count = static_cast<int>(std::ceil(densPct / 100.0 * maxClumps));
        const f64 phase = rand(0, 1) * kTau;
        const f64 span = isGrass ? 1.8 : (params.preset == PlantPreset::Iris ? 0.84 : 1.0);
        for (int id = 0; id < count; ++id) {
            const f64 x = (std::fmod(rand(0, 20) + 0.754877666 * id, 1.0) - 0.5) * span;
            const f64 z = (std::fmod(rand(0, 21) + 0.569840291 * id, 1.0) - 0.5) * span;
            const Vec3d root{x, 0.0, z};
            const f64 start = 0.12 * rand(id, 12);
            const f64 stage = sat((age - start) / (1.0 - start));
            const f64 height = id ? lerpD(0.62, 0.96, rand(id, 4)) * (isFlower ? (0.69 + 0.31 * stage) : 1.0) : 1.0;
            const f64 angle = phase + id * kGolden;
            const f64 width = (isGrass ? 0.63 : (params.preset == PlantPreset::Iris ? 0.45 : 0.41)) * (0.85 + 0.28 * rand(id, 5));
            for (int side = 0; side < 2; ++side) {
                const Vec3d across = azimuthD(angle + side * kPiD * 0.5) * (width * 0.5);
                const Vec3d top = root + Vec3d{0.0, height, 0.0} +
                                  azimuthD(angle + 1.0) * (height * (isFlower ? lerpD(0.02, 0.10, stage) : 0.14) * (rand(id, 7) - 0.27));
                patchCards.push_back({root - across, root + across, top + across, top - across});
                patchStages.push_back(stage < 0.32 ? 0 : (stage < 0.57 ? 1 : (stage < 0.78 ? 2 : 3)));
            }
        }
    } else if (fern) {
        const int count = static_cast<int>(std::ceil(14.0 * densPct / 100.0));
        for (int i = 0; i < count; ++i) {
            const Vec3d dir = azimuthD(i * kGolden + rand(3, 1) * kTau + (rand(i, 1) - 0.5) * 0.45);
            const f64 tier = std::fmod(i * 0.618033989 + 0.18, 1.0);
            const Vec3d root = dir * (0.012 + 0.018 * rand(i, 2));
            const f64 open = easeD(0.035 + 0.13 * tier, 0.76 + 0.17 * tier, age);
            const f64 elev = lerpD(1.36 + 0.12 * tier, std::atan(lerpD(0.075, 1.32, tier)), open);
            const Vec3d heading{dir.x * std::cos(elev), std::sin(elev), dir.z * std::cos(elev)};
            const f64 len = lerpD(1.17, 0.85, tier) * (0.91 + 0.17 * rand(i, 3)) * lerpD(0.64 + 0.30 * tier, 1.0, open);
            pushCard(root, heading, len, lerpD(0.075, 0.31, open), (rand(i, 5) - 0.5) * 0.53,
                     lerpD(0.06, 0.19, open), (rand(i, 6) - 0.5) * 0.12 * open, i % 2, i);
        }
    } else if (params.preset == PlantPreset::Shrub) {
        const f64 phase = rand(3, 1) * kTau;
        for (u32 i = 0; i < plan.shoots; ++i) {
            const f64 angle = phase + i * kGolden;
            const f64 ring = std::sqrt(std::fmod(rand(3, 2) + i * 0.754877666, 1.0));
            const Vec3d base = azimuthD(angle) * (ring * (0.12 + 0.22 * spread));
            for (int j = 0; j < plan.sprays; ++j) {
                const u32 id = 103 + i * 64 + j;
                const f64 bearing = angle + j * kGolden + (rand(id, 2) - 0.5) * 0.55;
                const Vec3d root = base + azimuthD(bearing) * (0.025 + 0.065 * rand(id, 3));
                const f64 open = easeD(0.04 + 0.13 * rand(id, 4), 0.70 + 0.23 * rand(id, 6), age);
                const f64 tall = 0.65 + 0.31 * rand(id, 5) + 0.12 * (1.0 - ring);
                const f64 reach = (0.20 + 0.51 * spread) * (0.46 + 0.62 * rand(id, 7) + 0.16 * ring);
                const Vec3d outD = azimuthD(angle + 0.95 * std::sin(bearing - angle));
                const f64 slope = lerpD(1.40, std::atan2(tall, reach), open);
                const f64 horiz = std::cos(slope);
                const Vec3d heading{outD.x * horiz, std::sin(slope), outD.z * horiz};
                const f64 vigor = lerpD(0.54 + 0.40 * rand(id, 8), 1.0, open);
                const f64 len = j == 0 ? 1.0 : (0.43 + 0.48 * rand(id, 9));
                pushCard(root, heading, std::hypot(tall, reach) * vigor * len, lerpD(0.13, 0.32, open),
                         (rand(id, 10) - 0.5) * 1.38, (0.125 + 0.065 * kink) * open,
                         0.09 * (rand(id, 11) - 0.5), j % 2, id);
            }
        }
    } else {
        for (u32 stem = 0; stem < nTrunks; ++stem) {
            const u32 id = 100 + stem * 4000;
            const f64 phase = rand(11, 1) * kTau + stem * kGolden + (rand(id, 2) - 0.5) * 0.32;
            const Vec3d rad = azimuthD(phase), side = azimuthD(phase + kPiD * 0.5);
            const f64 ring = (nTrunks == 1) ? 0.0 : std::sqrt(static_cast<f64>(stem) / (nTrunks - 1));
            const f64 leader = (stem == 0) ? 1.0 : lerpD(0.71, 0.96, rand(id, 3)) * (1.0 - 0.15 * ring * broad * spread);
            const f64 dome = lerpD(0.92, 0.72, ring * ring) * (0.97 + 0.055 * rand(id, 7));
            const f64 stature = lerpD(leader, dome, broad * spread * clump);
            const f64 top = stature * lerpD(0.87, 0.995, pine);
            const f64 spreadBase = (nTrunks == 1) ? 0.0 : (0.014 + 0.083 * spread) * ring;
            const Vec3d base = rad * spreadBase;
            const f64 lean = ((nTrunks == 1) ? (0.025 + 0.12 * spread * spread * broad)
                                             : (0.036 + ring * (0.14 + (0.42 + 0.19 * broad) * spread))) * (1.0 - 0.55 * pine);
            const f64 wobble = (0.005 + 0.043 * kink) * (params.preset == PlantPreset::Pine ? 0.82 : (1.0 - 0.72 * pine));
            const f64 stemRadius = ((params.preset == PlantPreset::Pine) ? 0.019 * (0.51 + thick) : (0.012 + 0.028 * thick)) *
                                   stature * lerpD(0.38, 1.0, age) / std::sqrt(1.0 + 0.39 * (nTrunks - 1));
            const int steps = (nTrunks == 1) ? 7 : 5;
            std::vector<Vec3d> path;
            std::vector<f64> radii;
            path.reserve(static_cast<size_t>(steps + 1));
            radii.reserve(static_cast<size_t>(steps + 1));
            static constexpr f64 kPalmTail[3] = {0.14, 0.065, 0.0};
            for (int j = 0; j <= steps; ++j) {
                const f64 t = (params.preset == PlantPreset::Palm && j >= steps - 2)
                                  ? (1.0 - kPalmTail[j - steps + 2])
                                  : (static_cast<f64>(j) / steps);
                const f64 elbow = std::sin(kPiD * t) * (2.0 * rand(id, 5) - 1.0) +
                                  0.42 * std::sin(kTau * t) * (2.0 * rand(id, 6) - 1.0);
                const f64 joint = 0.024 * kink * (1.0 - 0.74 * pine) * std::sin(kPiD * t) * stature;
                Vec3d point = base + rad * (lean * t * (0.55 + 0.45 * t) + wobble * std::sin(kPiD * t) * (2.0 * rand(id, 4) - 1.0) +
                                            joint * (2.0 * rand(id + 20, j) - 1.0));
                point = point + side * (wobble * elbow + joint * (2.0 * rand(id + 21, j) - 1.0));
                point.y = top * t;
                path.push_back(point);
                const f64 taper = (params.preset == PlantPreset::Palm)
                                      ? ((0.74 + 0.26 * std::pow(1.0 - t, 5.0)) * (1.0 - 0.97 * easeD(0.85, 1.0, t)))
                                      : (0.055 + 0.945 * std::pow(1.0 - t, 0.82));
                radii.push_back(stemRadius * taper * (1.0 + 0.13 * std::pow(1.0 - t, 7.0)));
            }
            appendSleeve(path, radii, true);

            if (params.preset == PlantPreset::Palm) {
                for (int i = 0; i < 23; ++i) {
                    const f64 tier = static_cast<f64>(i) / 22.0;
                    const f64 angle = phase + i * kGolden;
                    Vec3d dir = azimuthD(angle);
                    dir.y = lerpD(-0.62, 1.20, std::pow(tier, 1.5)) + (rand(i, 53) - 0.5) * 0.37;
                    const f64 len = (0.37 + 0.25 * spread) * lerpD(1.10, 0.62, tier) * (0.86 + 0.25 * rand(i, 54));
                    pushCard(sampleStem(path, 0.81 + 0.17 * tier), dir, len, 0.40,
                             (rand(i, 55) - 0.5) * 0.80, 0.35 - 0.07 * tier, 0.09 * (rand(i, 56) - 0.5), i % 2, i);
                }
                Vec3d spear = azimuthD(phase + 0.8);
                spear.y = 4.0;
                pushCard(path[path.size() - 2u], spear, 0.21, 0.17, 0.18, 0.06, 0.01, 1, id + 2300);
                continue;
            }

            const f64 narrow = 1.0 - spread;
            const f64 multi = 1.0 / std::sqrt(1.0 + 0.40 * (nTrunks - 1));
            if (broad > 0.025) {
                const int limbs = plan.limbs;
                for (int i = 0; i < limbs; ++i) {
                    const u32 limb = id + 60 + 48 * i;
                    const f64 q = (static_cast<f64>(i) + 0.23 + 0.42 * rand(limb, 0)) / limbs;
                    const f64 t = lerpD(nTrunks == 1 ? 0.22 : 0.12, 0.91, q);
                    const Vec3d start = sampleStem(path, t);
                    const f64 mature = easeD(0.035 + 0.41 * t, 0.35 + 0.47 * t, age);
                    if (mature < 0.055) continue;
                    const f64 spiral = phase + (i + 1) * kGolden + (rand(limb, 1) - 0.5) * 0.75;
                    const f64 a = spiral + clump * ring * 0.72 * std::sin(phase - spiral);
                    const Vec3d radial = azimuthD(a), across = azimuthD(a + kPiD * 0.5);
                    const f64 crown = (0.45 + 0.55 * std::pow(std::sin(kPiD * (0.17 + 0.78 * q)), 0.8)) * (1.0 - 0.27 * q);
                    const f64 reach = (0.075 + 0.57 * spread) * crown * (0.83 + 0.29 * rand(limb, 4)) * stature * (0.72 + 0.28 * multi) * broad * mature;
                    const f64 rise = (0.12 + 0.25 * narrow + 0.16 * rand(limb, 3) + 0.13 * spread * (1.0 - clump) * (i % 3 == 1 ? 1.0 : 0.0)) *
                                     (1.0 - 0.44 * q) * stature * broad * mature;
                    const f64 crooked = (rand(limb, 5) - 0.5) * 0.72 * kink;
                    const f64 r = stemRadius * (0.57 - 0.33 * t) * (0.8 + 0.28 * rand(limb, 6)) * std::sqrt(broad) * mature;
                    std::vector<Vec3d> limbPath;
                    std::vector<f64> limbR;
                    for (int j = 0; j <= 3; ++j) {
                        const f64 u = static_cast<f64>(j) / 3.0;
                        Vec3d at = start + radial * (reach * u) + across * (reach * crooked * std::sin(kPiD * u));
                        at.y += rise * (1.16 * u - 0.16 * u * u + 0.13 * std::sin(kTau * u) * spread) -
                                (params.preset == PlantPreset::Willow ? 0.30 * reach * u * u : 0.0);
                        limbPath.push_back(at);
                        limbR.push_back(r * std::pow(1.0 - 0.91 * u, 0.9));
                    }
                    appendSleeve(limbPath, limbR);

                    const int sprays = roundInt((5.0 + 7.0 * branchiness) * (0.79 + 0.21 * multi));
                    for (int j = 0; j < sprays; ++j) {
                        const u32 bud = limb + j + 10;
                        const f64 f = (static_cast<f64>(j) + 0.38 + 0.28 * rand(bud, 1)) / sprays;
                        const f64 onset = lerpD(0.20, 1.0, f);
                        const Vec3d anchor = sampleStem(limbPath, onset);
                        const f64 da = ((j % 2) ? 1.0 : -1.0) * (0.28 + 0.96 * rand(bud, 2)) * (1.0 - 0.26 * f);
                        const Vec3d dir = azimuthD(a + da);
                        const f64 size = (0.165 + 0.15 * spread) * (0.72 + 0.44 * rand(bud, 4)) * (1.0 - 0.24 * q) * stature * (0.80 + 0.20 * multi) * broad * mature;
                        leafFan(anchor, dir, size, 0.39 + rand(bud, 6) * 0.20, bud, rand(bud, 10) < 0.5 ? 0 : 1, 0.18 + 0.72 * f);
                        if (j % 3 == 1 && branchiness > 0.35) {
                            const Vec3d tip = sampleStem(limbPath, std::min(1.0, onset + 0.065));
                            leafFan(tip, azimuthD(a + da + ((j % 2) ? 0.68 : -0.68)), size * 0.71, 0.47, bud + 9000, j % 2, 0.87);
                        }
                    }
                    if (spread * broad > 0.38 && (nTrunks <= 2 ? i % 2 == 0 : (stem == 0 && i == 1)) && q < 0.88) {
                        const u32 fork = limb + 34;
                        const Vec3d fBase = sampleStem(limbPath, 0.43);
                        const f64 turn = a + ((i % 4) ? 1.0 : -1.0) * (0.69 + 0.32 * rand(fork, 0));
                        const Vec3d dir = azimuthD(turn);
                        const f64 len = reach * (0.61 + 0.21 * rand(fork, 1));
                        Vec3d fTop = fBase + dir * len;
                        fTop.y += (0.78 + 0.48 * rand(fork, 2)) * rise;
                        Vec3d mid = mix3D(fBase, fTop, 0.54);
                        mid.y -= 0.035 * len;
                        const std::vector<Vec3d> forkPath{fBase, mid, fTop};
                        appendSleeve(forkPath, {r * 0.49, r * 0.29, r * 0.065});
                        for (int j = 0; j < 5; ++j) {
                            const u32 bid = fork + j + 1;
                            const Vec3d fRoot = sampleStem(forkPath, 0.22 + 0.18 * j);
                            const Vec3d fOut = azimuthD(turn + ((j % 2) ? 1.0 : -1.0) * (0.32 + 0.52 * rand(bid, 3)));
                            leafFan(fRoot, fOut, (0.185 + 0.095 * rand(bid, 5)) * stature * broad * mature, 0.46, bid, j % 2, 0.38 + 0.11 * j);
                        }
                    }
                }
                const int apex = roundInt((5.0 + 6.0 * branchiness) * broad * (0.44 + 0.56 * multi));
                for (int j = 0; j < apex; ++j) {
                    const u32 bud = id + 760 + j;
                    const f64 a = phase + j * kGolden;
                    const Vec3d anchor = sampleStem(path, lerpD(0.67, 1.0, (j + 0.5) / std::max(apex, 1)));
                    leafFan(anchor, azimuthD(a), (0.16 + 0.11 * spread) * (0.8 + 0.4 * rand(bud, 2)) * stature * broad * lerpD(0.22, 1.0, age),
                            0.47, bud, rand(bud, 3) < 0.5 ? 0 : 1, 0.84);
                }
                if (nTrunks > 1 && stem > 0) {
                    const int cIn = roundInt((3.0 + 2.0 * branchiness) * broad);
                    for (int j = 0; j < cIn; ++j) {
                        const u32 bud = id + 840 + j;
                        const f64 t = 0.47 + 0.089 * j;
                        const f64 heading = phase + kPiD + ((j % 2) ? 1.0 : -1.0) * (0.47 + 0.83 * rand(bud, 0));
                        leafFan(sampleStem(path, t), azimuthD(heading), (0.19 + 0.11 * spread) * stature * broad * lerpD(0.12, 1.0, age), 0.51, bud, j % 2, 0.34);
                    }
                }
                if (nTrunks > 1) {
                    const int cLow = roundInt((4.0 + 2.0 * branchiness) * broad);
                    for (int j = 0; j < cLow; ++j) {
                        const u32 bud = id + 820 + j;
                        const f64 at = lerpD(0.09, 0.55, (j + 0.4) / 6.0);
                        const Vec3d dir = azimuthD(phase + ((j % 2) ? 1.0 : -1.0) * (0.32 + 0.88 * rand(bud, 0)));
                        leafFan(sampleStem(path, at), dir, (0.22 + 0.22 * spread) * broad * stature * lerpD(0.16, 1.0, age), 0.51, bud, j % 2, 0.38);
                    }
                }
            }

            if (params.preset == PlantPreset::Pine && pine > 0.025) {
                const int tiers = plan.tiers;
                const f64 crownBase = lerpD(0.22, 0.45, age);
                for (int i = 0; i < tiers; ++i) {
                    const f64 q = static_cast<f64>(i) / std::max(tiers - 1, 1);
                    const u32 tier = id + 1200 + i * 90;
                    const f64 level = lerpD(crownBase, 0.94, q);
                    const int rays = roundInt(lerpD(4.8, 3.4, q) + rand(tier, 1));
                    for (int j = 0; j < rays; ++j) {
                        const u32 bud = tier + j * 12;
                        const f64 angle = phase + i * kGolden + kTau * (j + 0.34 * (rand(bud, 1) - 0.5)) / rays;
                        const f64 t = level + (rand(bud, 2) - 0.5) * 0.064;
                        const Vec3d start = sampleStem(path, t);
                        const f64 mature = lerpD(0.18, 1.0, easeD(0.08 + 0.24 * t, 0.42 + 0.35 * t, age));
                        const f64 reach = (0.145 + 0.205 * spread) * (0.85 + 0.27 * std::sin(kPiD * q) - 0.55 * q * q) * (0.71 + 0.48 * rand(bud, 3)) * stature * mature;
                        const Vec3d dir = azimuthD(angle), sweep = azimuthD(angle + (rand(bud, 4) - 0.5) * 0.78);
                        Vec3d elbow = start + dir * (0.44 * reach);
                        Vec3d tip = elbow + sweep * (0.56 * reach);
                        elbow.y += reach * lerpD(-0.17, 0.13, q);
                        tip.y += reach * (0.13 + 0.20 * q + 0.14 * rand(bud, 5));
                        const f64 radius = stemRadius * lerpD(0.34, 0.12, q) * mature;
                        const std::vector<Vec3d> bough{start, mix3D(mix3D(start, elbow, 0.5), mix3D(elbow, tip, 0.5), 0.5), tip};
                        appendSleeve(bough, {radius, radius * 0.54, radius * 0.10});
                        static constexpr f64 kF[4] = {0.38, 0.59, 0.81, 1.0};
                        static constexpr f64 kH[4] = {0.81, -0.82, 0.49, -0.30};
                        for (int k = 0; k < 4; ++k) {
                            const Vec3d at = sampleStem(bough, kF[k]);
                            Vec3d heading = azimuthD(angle + kH[k] + (rand(bud + k, 6) - 0.5) * 0.53);
                            heading.y = 0.14 + 0.45 * q + 0.29 * rand(bud + k, 7);
                            pushCard(at, heading, reach * (0.46 + 0.21 * rand(bud + k, 8)), 0.43 + (k % 2) * 0.055,
                                     ((k % 2) ? 1.0 : -1.0) * (0.28 + 0.52 * rand(bud + k, 9)),
                                     -0.16 - 0.023 * rand(bud + k, 10), 0.027, 2 + (k % 2), bud + k);
                        }
                    }
                }
                for (int i = 0; i < 6; ++i) {
                    Vec3d heading = azimuthD(phase + kGolden * i);
                    heading.y = 1.1 + 0.18 * i;
                    pushCard(sampleStem(path, 0.94 + i * 0.01), heading, 0.14 * stature * lerpD(0.26, 1.0, age), 0.38,
                             ((i % 2) ? 1.0 : -1.0) * (0.16 + 0.18 * rand(id + 2400 + i, 3)),
                             -0.145, 0.04, 2 + (i % 2), id + 2400 + i);
                }
            } else if (pine > 0.025) {
                const int tiers = plan.tiers;
                const bool spruce = (params.preset == PlantPreset::Spruce);
                const f64 sapling = spruce ? (1.0 - easeD(0.16, 0.60, age)) : 0.0;
                const f64 visible = spruce ? lerpD(std::min(static_cast<f64>(tiers), 1.85 + 1.65 * easeD(0.0, 0.09, age)),
                                                   static_cast<f64>(tiers), easeD(0.0, 0.82, age))
                                           : static_cast<f64>(tiers);
                const int maxVisible = static_cast<int>(std::ceil(visible));
                for (int i = 0; i < maxVisible && static_cast<f64>(i) < visible; ++i) {
                    const u32 tier = id + 1200 + i * 103;
                    const f64 q = std::min(1.0, (i + 0.18) / visible);
                    const f64 t = lerpD(spruce ? 0.155 : 0.44, 0.989, q);
                    const f64 mature = spruce ? easeD(0.0, 0.90, visible - i) : easeD(0.02 + 0.29 * t, 0.30 + 0.40 * t, age);
                    if (mature < 0.045) continue;
                    const int rays = std::max(3, roundInt((4.0 + 3.5 * branchiness - q * 2.0 + (spruce ? 1.4 * q * q : 0.0)) / (1.0 + 0.13 * (nTrunks - 1))));
                    for (int j = 0; j < rays; ++j) {
                        const u32 bud = tier + 3 * j;
                        const f64 at = t + (rand(bud, 0) - 0.5) * 0.049;
                        const f64 angle = phase + i * kGolden + kTau * (j + 0.24 * (rand(bud, 1) - 0.5)) / rays;
                        const Vec3d anchor = sampleStem(path, at);
                        Vec3d dir = azimuthD(angle);
                        dir.y = (spruce ? (lerpD(-0.16, 0.16, std::pow(q, 3.0)) + (0.58 + 0.30 * q) * sapling) : lerpD(0.11, 0.66, q * q)) + 0.12 * (rand(bud, 2) - 0.5);
                        const f64 crown = spruce ? std::pow(1.0 - 0.89 * q, 0.78) : (0.70 + 0.32 * std::sin(kPiD * q) - 0.63 * std::pow(q, 5.0));
                        const f64 size = (0.14 + 0.45 * spread) * crown * (0.87 + 0.22 * rand(bud, 3)) * stature * pine * mature;
                        const f64 roll = ((j % 2) ? 1.0 : -1.0) * (spruce ? (0.09 + 0.21 * rand(bud, 5)) : (0.14 + 0.28 * rand(bud, 5)));
                        const f64 bend = -(0.145 + 0.055 * rand(bud, 7));
                        pushCard(anchor, dir, size, 0.44 + (rand(bud, 4) - 0.5) * 0.14, roll, bend, 0.08 * (rand(bud, 6) - 0.5), 2 + ((j + i) % 2), bud);
                        const int fans = (branchiness > 0.54 && q < 0.95 && rand(bud, 11) < multi) ? 2 : ((branchiness > 0.19 && rand(bud, 12) < 0.41 + 0.59 * multi) ? 1 : 0);
                        for (int k = 0; k < fans; ++k) {
                            const f64 f = (k == 0) ? 0.25 : 0.48;
                            const Vec3d forward = normD(dir);
                            const Vec3d horizontal = normD(cross({0.0, 1.0, 0.0}, forward));
                            const Vec3d sideV = horizontal * std::cos(roll) + cross(forward, horizontal) * std::sin(roll);
                            const Vec3d origin = anchor + forward * (size * f) + normD(cross(forward, sideV)) * (bend * size * 4.0 * f * (1.0 - f));
                            const f64 sign = ((j + k) % 2) ? 1.0 : -1.0;
                            Vec3d lateral = azimuthD(angle + sign * (0.40 + 0.41 * rand(bud, k + 8)));
                            lateral.y = lerpD(spruce ? -0.27 : -0.53, spruce ? 0.07 : 0.35, q) + 0.58 * sapling + 0.11 * (rand(bud, k + 14) - 0.5);
                            pushCard(origin, lateral, size * (k ? 0.63 : 0.80) * (1.0 - 0.58 * sapling), 0.49,
                                     sign * (spruce ? (0.11 + 0.23 * rand(bud, k + 9)) : (0.18 + 0.30 * rand(bud, k + 9))),
                                     -(0.132 + 0.042 * rand(bud, k + 12)), sign * (0.045 + 0.035 * rand(bud, k + 13)),
                                     2 + ((j + i + k + 1) % 2), bud + k + 1);
                        }
                    }
                }
                const int topN = spruce ? 8 : 5;
                for (int j = 0; j < topN; ++j) {
                    Vec3d dir = azimuthD(phase + j * kGolden);
                    dir.y = 1.25 + (j % 5) * 0.47;
                    const f64 at = lerpD(0.921 + j * 0.010, 0.62 + j * 0.046, sapling);
                    const f64 size = lerpD(0.085 * lerpD(0.19, 1.0, age), 0.15, sapling) * stature * pine;
                    const u32 tid = id + 2450 + j;
                    pushCard(sampleStem(path, at), dir, size, 0.31,
                             ((j % 2) ? 1.0 : -1.0) * (0.10 + 0.18 * rand(tid, 5)),
                             -(0.125 + 0.03 * rand(tid, 6)), 0.04 * (rand(tid, 7) - 0.5), 2 + (j % 2), tid);
                }
            }
        }
    }

    f64 high = 0.0;
    auto measureY = [&](f64 y) { high = std::max(high, y); };
    for (const auto& s : sleeves) {
        for (size_t j = 1; j < s.surface.pos.size(); j += 3u) measureY(s.surface.pos[j]);
    }
    for (const auto& q : patchCards) {
        for (int c = 0; c < 4; ++c) measureY(q.c[c].y);
    }

    std::vector<Vec3d> cardPts;
    std::vector<std::array<f64, 2>> cardUV;
    std::vector<u32> cardIndices;
    std::vector<size_t> cardRanges;
    std::vector<std::array<u32, 4>> footprints;
    cardRanges.reserve(cards.size() + 1u);
    cardRanges.push_back(0);
    if (withPreview) footprints.reserve(cards.size());

    for (const CardRecord& cr : cards) {
        const Vec3d up = normD(cross(cr.dir, cr.side));
        const f64 halfAngle = (params.preset == PlantPreset::Palm)
                                  ? 2.0 * std::atan2(2.0 * std::hypot(cr.normal.x, cr.normal.y, cr.normal.z),
                                                     std::hypot(cr.dir.x, cr.dir.y, cr.dir.z))
                                  : 0.0;
        const f64 sinHalf = std::sin(halfAngle), cosHalf = std::cos(halfAngle);
        auto addCardV = [&](f64 t, f64 s, f64 chord, f64 bend) -> u32 {
            const f64 u = t - s * 0.5, v = t + s * 0.5;
            const f64 warp = cr.twist * s * t + cr.cup * s * s;
            const Vec3d p = cr.root + cr.dir * chord + cr.side * s + cr.normal * bend + up * warp;
            measureY(p.y);
            const u32 idx = static_cast<u32>(cardPts.size());
            cardPts.push_back(p);
            const bool odd = (cr.layer % 2) != 0;
            cardUV.push_back({odd ? v : u, 1.0 - (odd ? u : v)});
            return idx;
        };
        const u32 baseV = addCardV(0.0, 0.0, 0.0, 0.0);
        for (i32 j = 1; j < cr.spans; ++j) {
            const f64 t = static_cast<f64>(j) / cr.spans;
            const f64 r = 2.0 * std::min(t, 1.0 - t);
            const f64 ang = (2.0 * t - 1.0) * halfAngle;
            const f64 chord = (halfAngle != 0.0) ? (0.5 + 0.5 * std::sin(ang) / sinHalf) : t;
            const f64 bend = (halfAngle != 0.0) ? ((std::cos(ang) - cosHalf) / (1.0 - cosHalf)) : (4.0 * t * (1.0 - t));
            const u32 left = addCardV(t, -r, chord, bend);
            addCardV(t, +r, chord, bend);
            if (j == 1) {
                cardIndices.push_back(baseV); cardIndices.push_back(left); cardIndices.push_back(left + 1u);
            } else {
                cardIndices.push_back(left - 2u); cardIndices.push_back(left); cardIndices.push_back(left - 1u);
                cardIndices.push_back(left - 1u); cardIndices.push_back(left); cardIndices.push_back(left + 1u);
            }
        }
        const u32 tipV = addCardV(1.0, 0.0, 1.0, 0.0);
        cardIndices.push_back(tipV - 2u); cardIndices.push_back(tipV); cardIndices.push_back(tipV - 1u);
        cardRanges.push_back(cardPts.size());
        if (withPreview) {
            const u32 sp = static_cast<u32>(cr.spans);
            footprints.push_back({baseV, baseV + sp - 1u, tipV, baseV + sp});
        }
    }

    if (high <= 1e-18) {
        out.empty = true;
        return true;
    }

    const f64 heightWorld = params.heightMm * params.unitScale;
    if (!std::isfinite(heightWorld) || !std::isfinite(static_cast<f32>(heightWorld))) {
        out = {};
        return false;
    }
    const f64 scale = heightWorld * age / high;
    if (!std::isfinite(scale) || !std::isfinite(static_cast<f32>(scale))) {
        out = {};
        return false;
    }

    std::vector<f64> positionsF64;
    auto& indices = out.indices;
    auto& uvOut = out.uv;

    // 1. Woody sleeves (bark slot = 0)
    for (const auto& s : sleeves) {
        u32 sides = 6u;
        ShadedSleeve shell = shadeSleeve(s.surface, scale);
        for (u32 count : {8u, 10u, 12u, 16u}) {
            if (shell.worstCos >= kCreaseMinCos) break;
            sides = count;
            shell = shadeSleeve(openSleeve(s.points, s.radii, sides, s.grounded), scale);
        }
        const u32 offset = static_cast<u32>(positionsF64.size() / 3u);
        for (f32 val : shell.pos) positionsF64.push_back(static_cast<f64>(val));

        std::vector<f64> heightArr(1, 0.0);
        for (size_t i = 0; i + 1u < s.points.size(); ++i) {
            const Vec3d d = s.points[i + 1u] - s.points[i];
            heightArr.push_back(heightArr.back() + std::hypot(d.x, d.y, d.z));
        }
        const f64 circumference = kTau * s.radii[0];
        const size_t nVerts = shell.pos.size() / 3u;
        std::vector<f64> coordU(nVerts), coordV(nVerts);
        for (size_t i = 0; i < nVerts; ++i) {
            const size_t ring = i / sides, j = i % sides;
            coordU[i] = (static_cast<f64>(j) + ((ring & 1u) ? 0.5 : 0.0)) / sides;
            coordV[i] = heightArr[ring] / circumference;
        }
        for (size_t t = 0; t < shell.ids.size(); t += 3u) {
            const u16 tri[3] = {shell.ids[t], shell.ids[t + 1u], shell.ids[t + 2u]};
            f64 us[3] = {coordU[tri[0]], coordU[tri[1]], coordU[tri[2]]};
            if (std::max({us[0], us[1], us[2]}) - std::min({us[0], us[1], us[2]}) > 0.5) {
                for (int k = 0; k < 3; ++k) {
                    if (us[k] < 0.5) us[k] += 1.0;
                }
            }
            for (int k = 0; k < 3; ++k) {
                indices.push_back(offset + tri[k]);
                uvOut.push_back(static_cast<f32>(us[k] * 2.0));
                uvOut.push_back(static_cast<f32>(coordV[tri[k]] * 2.0));
            }
        }
    }

    const u32 wood = static_cast<u32>(indices.size() / 3u);
    const u32 cardBase = static_cast<u32>(positionsF64.size() / 3u);

    // 2. Curved foliage cards (foliage slot = 1)
    for (size_t ci = 0; ci < cards.size(); ++ci) {
        const f64 dx = ground ? (cards[ci].root.x * (heightWorld - scale)) : 0.0;
        const f64 dz = ground ? (cards[ci].root.z * (heightWorld - scale)) : 0.0;
        for (size_t j = cardRanges[ci]; j < cardRanges[ci + 1u]; ++j) {
            Vec3d& cp = cardPts[j];
            cp.x = cp.x * scale + dx;
            cp.y = std::max(0.0, cp.y) * scale;
            cp.z = cp.z * scale + dz;
            positionsF64.push_back(cp.x);
            positionsF64.push_back(cp.y);
            positionsF64.push_back(cp.z);
        }
    }
    for (u32 j : cardIndices) {
        indices.push_back(cardBase + j);
        uvOut.push_back(static_cast<f32>(cardUV[j][0]));
        uvOut.push_back(static_cast<f32>(cardUV[j][1]));
    }

    // 3. Staged/ground crossed patch quads (foliage slot = 1)
    const bool staged = isStagedFoliagePreset(params.preset);
    for (size_t i = 0; i < patchCards.size(); ++i) {
        const u32 at = static_cast<u32>(positionsF64.size() / 3u);
        for (int k = 0; k < 4; ++k) {
            const Vec3d& cp = patchCards[i].c[k];
            positionsF64.push_back(cp.x * heightWorld);
            positionsF64.push_back(cp.y * scale);
            positionsF64.push_back(cp.z * heightWorld);
        }
        static constexpr int kQuadIdx[6] = {0, 1, 2, 0, 2, 3};
        const bool flipU = (i % 2u) != 0u;
        const i32 stage = patchStages[i];
        for (int m = 0; m < 6; ++m) {
            const int j = kQuadIdx[m];
            indices.push_back(at + static_cast<u32>(j));
            const f64 u = (j == 1 || j == 2) ? 1.0 : 0.0;
            const f64 x = flipU ? (1.0 - u) : u;
            const f64 y = (j < 2) ? 1.0 : 0.0;
            if (staged) {
                uvOut.push_back(static_cast<f32>(((stage & 1) + x) * 0.5));
                uvOut.push_back(static_cast<f32>(((stage >> 1) + y) * 0.5));
            } else {
                uvOut.push_back(static_cast<f32>(x));
                uvOut.push_back(static_cast<f32>(y));
            }
        }
    }

    // 4. Optional <12px Solid preview & bounding sphere diameter (1:1 makePlantPreview)
    f64 radiusSquared = 0.0;
    if (withPreview && !patch) {
        out.hasPreview = true;
        std::vector<Vec3d> prevPos;
        std::vector<std::array<f64, 2>> prevUvs;
        struct PrevTri { u32 a, b, c, face; };
        std::vector<PrevTri> prevTris;

        auto pushPrevV = [&](Vec3d pt, f64 u, f64 v, f64 units) -> u32 {
            const u32 id = static_cast<u32>(prevPos.size());
            prevPos.push_back({pt.x * units, std::max(0.0, pt.y) * units, pt.z * units});
            prevUvs.push_back({u, v});
            return id;
        };

        for (const auto& s : sleeves) {
            const size_t last = s.points.size() - 1u;
            std::vector<size_t> steps;
            if (last >= 5u) {
                steps = {0u, static_cast<size_t>(roundInt(static_cast<f64>(last) * 0.5)), last};
            } else {
                steps = {0u, last};
            }
            const Vec3d axis = normD(s.points[last] - s.points[0]);
            const Vec3d ref = (std::abs(axis.x) < 0.8) ? Vec3d{1.0, 0.0, 0.0} : Vec3d{0.0, 1.0, 0.0};
            const Vec3d side = normD(cross(ref, axis));
            const Vec3d other = cross(axis, side);
            const u32 base = static_cast<u32>(prevPos.size());
            const Vec3d start = s.points[0];
            const f64 circumference = kTau * s.radii[0];
            for (size_t idx : steps) {
                for (int j = 0; j <= 3; ++j) {
                    const f64 a = static_cast<f64>(j % 3) * kTau / 3.0;
                    Vec3d pt = s.points[idx] + side * (std::cos(a) * s.radii[idx]) + other * (std::sin(a) * s.radii[idx]);
                    if (idx == 0u && s.grounded) pt.y = 0.0;
                    pushPrevV(pt, static_cast<f64>(j) / 3.0, dot(s.points[idx] - start, axis) / circumference, scale);
                }
            }
            for (size_t si = 1u; si < steps.size(); ++si) {
                for (u32 j = 0u; j < 3u; ++j) {
                    const u32 a = base + static_cast<u32>((si - 1u) * 4u) + j;
                    const u32 b = a + 4u;
                    prevTris.push_back({a, a + 1u, b + 1u, 0u});
                    prevTris.push_back({a, b + 1u, b, 0u});
                }
            }
        }

        const size_t nCards = footprints.size();
        const size_t sampleCount = std::min<size_t>(nCards, 28u);
        for (size_t i = 0; i < sampleCount; ++i) {
            const size_t pick = static_cast<size_t>(std::floor((static_cast<f64>(i) + 0.5) * static_cast<f64>(nCards) / static_cast<f64>(sampleCount)));
            const auto& corners = footprints[pick];
            const u32 base = static_cast<u32>(prevPos.size());
            for (u32 cj : corners) {
                pushPrevV(cardPts[cj], cardUV[cj][0], cardUV[cj][1], 1.0);
            }
            prevTris.push_back({base, base + 1u, base + 2u, wood});
            prevTris.push_back({base, base + 2u, base + 3u, wood});
        }

        out.preview.resize(prevTris.size() * 27u, 0.0f);
        for (size_t i = 0; i < prevTris.size(); ++i) {
            const PrevTri& tr = prevTris[i];
            const Vec3d& pa = prevPos[tr.a];
            const Vec3d n = normD(cross(prevPos[tr.b] - pa, prevPos[tr.c] - pa));
            const u32 ids[3] = {tr.a, tr.b, tr.c};
            for (size_t c = 0; c < 3u; ++c) {
                const u32 vid = ids[c];
                const size_t at = i * 27u + c * 9u;
                out.preview[at + 0] = static_cast<f32>(prevPos[vid].x);
                out.preview[at + 1] = static_cast<f32>(prevPos[vid].y);
                out.preview[at + 2] = static_cast<f32>(prevPos[vid].z);
                out.preview[at + 3] = static_cast<f32>(n.x);
                out.preview[at + 4] = static_cast<f32>(n.y);
                out.preview[at + 5] = static_cast<f32>(n.z);
                out.preview[at + 6] = static_cast<f32>(prevUvs[vid][0]);
                out.preview[at + 7] = static_cast<f32>(prevUvs[vid][1]);
                std::memcpy(&out.preview[at + 8], &tr.face, sizeof(u32));
            }
        }

        const f64 midHeight = heightWorld * age * 0.5;
        for (size_t i = 0; i < positionsF64.size(); i += 3u) {
            const f64 x = positionsF64[i];
            const f64 y = positionsF64[i + 1u] - midHeight;
            const f64 z = positionsF64[i + 2u];
            radiusSquared = std::max(radiusSquared, x * x + y * y + z * z);
        }
    }

    out.vertices.resize(positionsF64.size());
    for (size_t i = 0; i < positionsF64.size(); ++i) {
        const f32 v = static_cast<f32>(positionsF64[i]);
        if (!std::isfinite(v)) {
            out = {};
            return false;
        }
        out.vertices[i] = v;
    }
    for (f32 uv : out.uv) {
        if (!std::isfinite(uv)) {
            out = {};
            return false;
        }
    }
    out.vertexCount = static_cast<u32>(positionsF64.size() / 3u);
    out.triCount = static_cast<u32>(indices.size() / 3u);
    out.woodTriCount = wood;
    out.diameter = 2.0 * std::sqrt(radiusSquared);
    if (!std::isfinite(out.diameter)) {
        out = {};
        return false;
    }
    if (out.hasPreview) {
        for (size_t i = 0; i + 8u < out.preview.size(); i += 9u) {
            for (size_t k = 0; k < 8u; ++k) {
                if (!std::isfinite(out.preview[i + k])) {
                    out = {};
                    return false;
                }
            }
        }
    }
    return true;
}

bool generateProceduralPlant(const PlantParams& params,
                             CanonicalMesh& outMesh,
                             u32 barkMaterialId,
                             u32 foliageMaterialId) {
    outMesh = CanonicalMesh{};
    outMesh.name = plantPresetDisplayName(params.preset);

    WebPlantResult web;
    if (!generateProceduralPlantWeb(params, false, web)) return false;
    if (web.empty || web.triCount == 0u) {
        outMesh.recomputeBounds();
        return true;
    }

    outMesh.positions.resize(web.vertexCount);
    for (u32 v = 0; v < web.vertexCount; ++v) {
        outMesh.positions[v] = {web.vertices[v * 3u], web.vertices[v * 3u + 1u], web.vertices[v * 3u + 2u]};
    }
    outMesh.indices = std::move(web.indices);

    std::vector<Vec2f> cornerUvs(static_cast<size_t>(web.triCount) * 3u);
    for (size_t i = 0; i < cornerUvs.size(); ++i) {
        cornerUvs[i] = {web.uv[i * 2u], web.uv[i * 2u + 1u]};
    }

    outMesh.creaseAngleDeg = std::clamp(params.creaseAngleDeg, 0.0, 180.0);
    outMesh.hasAuthoredUv = true;

    if (barkMaterialId != kInvalidU32 && foliageMaterialId != kInvalidU32) {
        outMesh.materialPalette = {barkMaterialId, foliageMaterialId};
        outMesh.triMaterialIds.assign(web.triCount, 2u);
        outMesh.triMaterialIds.fill(0, std::min(web.triCount, web.woodTriCount), 1u);
    } else if (foliageMaterialId != kInvalidU32) {
        outMesh.materialPalette = {foliageMaterialId};
        outMesh.triMaterialIds.assign(web.triCount, 1u);
    } else if (barkMaterialId != kInvalidU32) {
        outMesh.materialPalette = {barkMaterialId};
        outMesh.triMaterialIds.assign(web.triCount, 1u);
    }

    outMesh.computeCreaseNormals(cornerUvs);
    outMesh.recomputeBounds();
    return true;
}

std::vector<f32> generateCanopyFoliageShapes(const PlantParams& params) {
    const std::vector<Shape16> shapes = buildCanopyFoliageShapes(params);
    std::vector<f32> out(shapes.size() * 16u);
    if (!shapes.empty()) {
        std::memcpy(out.data(), shapes.data(), shapes.size() * sizeof(Shape16));
    }
    return out;
}

std::vector<u8> generateGardenFoliagePng(const PlantParams& params) {
    return rasterizeGardenFoliagePng(params);
}

} // namespace frame::plants
