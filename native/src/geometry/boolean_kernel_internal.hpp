#pragma once

#include "geometry/boolean_kernel.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace frame::cad::boolean_kernel::detail {

constexpr u32 kU32Max = 0xFFFFFFFFu;
constexpr f64 kInf = std::numeric_limits<f64>::infinity();
constexpr f64 kBoxPadding = 2e-7;

struct Pt2 {
    f64 x = 0.0;
    f64 y = 0.0;
};

struct Bounds3 {
    f64 minx = kInf, miny = kInf, minz = kInf;
    f64 maxx = -kInf, maxy = -kInf, maxz = -kInf;
};

static inline u32 nextPow2(size_t n) {
    size_t x = 16;
    while (x < n) x <<= 1;
    return static_cast<u32>(x);
}

static inline u32 mix32(u32 h, u32 x) {
    h ^= x;
    h *= 2246822507u;
    h ^= h >> 13;
    h *= 3266489909u;
    return h;
}

static inline u32 hashPoint(f64 x, f64 y, f64 z) {
    auto mixDouble = [](u32 h, f64 v) {
        if (v == 0.0) v = 0.0;
        const u64 bits = std::bit_cast<u64>(v);
        h = mix32(h, static_cast<u32>(bits & 0xFFFFFFFFu));
        return mix32(h, static_cast<u32>(bits >> 32));
    };
    u32 h = 2654435769u;
    h = mixDouble(h, x);
    h = mixDouble(h, y);
    return mixDouble(h, z);
}

static inline u32 hash2u(u32 a, u32 b) {
    const u32 h = (a ^ 2654435769u) * 2246822507u;
    return mix32(h, b);
}

static inline u32 hash3u(u32 a, u32 b, u32 c) {
    u32 h = (a ^ 2654435769u) * 2246822507u;
    h = mix32(h, b);
    return mix32(h, c);
}

static inline u64 packUndirected(u32 a, u32 b) {
    const u32 lo = a < b ? a : b;
    const u32 hi = a < b ? b : a;
    return (static_cast<u64>(lo) << 32) | static_cast<u64>(hi);
}

static inline Bounds3 computeBoundsD(const std::vector<f64>& pos) {
    Bounds3 b{};
    for (size_t i = 0; i + 2 < pos.size(); i += 3) {
        const f64 x = pos[i], y = pos[i + 1], z = pos[i + 2];
        if (x < b.minx) b.minx = x;
        if (y < b.miny) b.miny = y;
        if (z < b.minz) b.minz = z;
        if (x > b.maxx) b.maxx = x;
        if (y > b.maxy) b.maxy = y;
        if (z > b.maxz) b.maxz = z;
    }
    return b;
}

static inline Bounds3 computeBoundsF(const std::vector<f32>& pos) {
    Bounds3 b{};
    for (size_t i = 0; i + 2 < pos.size(); i += 3) {
        const f64 x = pos[i], y = pos[i + 1], z = pos[i + 2];
        if (x < b.minx) b.minx = x;
        if (y < b.miny) b.miny = y;
        if (z < b.minz) b.minz = z;
        if (x > b.maxx) b.maxx = x;
        if (y > b.maxy) b.maxy = y;
        if (z > b.maxz) b.maxz = z;
    }
    return b;
}

f64 pointTriangleDistanceSq(f64 px, f64 py, f64 pz,
                            f64 ax, f64 ay, f64 az,
                            f64 bx, f64 by, f64 bz,
                            f64 cx, f64 cy, f64 cz);

struct PointClass {
    int label = -1; // 0 outside, 1 inside, -1 ambiguous
    f64 confidence = 0.0;
};

PointClass classifyPoint(const PreparedMesh& M, f64 px, f64 py, f64 pz);

struct SplitPrepNode {
    f64 x = 0.0;
    f64 y = 0.0;
    bool boundary = false;
    f64 s = 0.0;
};

struct SplitPrepInput {
    int n = 0;
    int K = 0;
    std::array<SplitPrepNode, 11> node{};
    std::array<std::pair<int, int>, 4> seg{};
};

bool splitPrepared(const SplitPrepInput& input, std::vector<std::array<int, 3>>& out);
bool splitPreparedK2(const SplitPrepInput& input, std::vector<std::array<int, 3>>& out);

struct DefectEdgeKey {
    u32 p[6]{}; // sorted pair of Float32 bit-patterns (normalized -0 -> +0)
    bool operator==(const DefectEdgeKey&) const = default;
};

struct DefectEdgeKeyHash {
    size_t operator()(const DefectEdgeKey& k) const noexcept {
        u32 h = 2654435769u;
        for (u32 v : k.p) h = mix32(h, v);
        return static_cast<size_t>(h);
    }
};

struct DefectInfo {
    u32 count = 0;
    u32 absSign = 0;
};

using DefectMap = std::unordered_map<DefectEdgeKey, DefectInfo, DefectEdgeKeyHash>;

DefectMap collectBooleanDefectsD(const std::vector<f64>& positions, const std::vector<u32>& indices);
DefectMap collectBooleanDefectsF(const std::vector<f32>& positions, const std::vector<u32>& indices);

struct CleanFloatResult {
    std::vector<f32> positions;
    std::vector<u32> indices;
    std::vector<u32> triangleMaterials;
    std::vector<i32> triangleSources;
    FloatCheckResult check{};
};

bool inheritedBooleanMesh(const std::vector<f32>& positions,
                          const std::vector<u32>& indices,
                          const std::vector<u32>& triangleMaterials,
                          const std::vector<i32>& triangleSources,
                          const DefectMap& inputDefects,
                          CleanFloatResult& out);

bool cleanBooleanFloatMesh(const std::vector<f32>& positions,
                           const std::vector<u32>& indices,
                           bool expectsClosed,
                           const std::vector<u32>& triangleMaterials,
                           const std::vector<i32>& triangleSources,
                           CleanFloatResult& out,
                           std::string& outError);

} // namespace frame::cad::boolean_kernel::detail
