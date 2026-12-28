#include "frame_wasm_abi.hpp"
#include "geometry/belt_routing.hpp"
#include "geometry/cage_resolver.hpp"
#include "geometry/clearance_kernel.hpp"
#include "geometry/fast_patch_topology.hpp"
#include "geometry/frame_parametric.hpp"
#include "geometry/mesh_edit.hpp"
#include "geometry/normal_map_kernel.hpp"
#include "geometry/source_accuracy.hpp"
#include "geometry/spline_authoring.hpp"
#include "geometry/spline_bevel.hpp"
#include "geometry/spline_generators.hpp"
#include "geometry/spline_line_cut.hpp"
#include "geometry/spline_outline.hpp"
#include "geometry/spline_outline_cage.hpp"
#include "geometry/spline_primitives.hpp"
#include "geometry/spline_sampling.hpp"
#include "geometry/stock_audit.hpp"
#include "geometry/surface_builder.hpp"
#include "geometry/surface_recognition.hpp"
#include "io/mesh_io.hpp"
#include "io/radiance.hpp"
#include "scene/morph_physics.hpp"
#include "scene/cloner.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/heap.h>
#define FRAME_WASM_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define FRAME_WASM_EXPORT extern "C"
#endif

#ifdef __wasm_simd128__
#include <wasm_simd128.h>
#endif

namespace frame::wasm_abi {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;

inline uint32_t ptrToU32(const void* p) {
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p));
}



// =============================================================================
// Handle Tables
// =============================================================================

uint32_t gNextAccelHandle = 1u;

struct BlasSlot {
    std::vector<float>    nodes;
    std::vector<float>    triGeom;
    std::vector<uint32_t> triShading;
    WasmBlasHeader        header{};
};

struct TlasSlot {
    std::vector<float>    nodes;
    std::vector<uint32_t> order;
    std::vector<int32_t>  parents;
    std::vector<uint8_t>  childSide;
    std::vector<int32_t>  leafNode;
    std::vector<uint8_t>  leafSide;
    WasmTlasHeader        header{};
};

struct DeleteSlot {
    std::vector<float>    vertices;
    std::vector<uint32_t> indices;
    std::vector<float>    uv;
    std::vector<int32_t>  sourceFaces;
    WasmDeleteResultHeader header{};
};

struct PolyEditSlot {
    frame::mesh_edit::web_poly::PolyEditOutput out;
    WasmPolyEditHeader                         header{};
};

struct FastPatchWireSlot {
    frame::fast_patch::FastPatchWirePackResult packed;
    WasmFastPatchWireHeader header{};
};

struct FastPatchPlanSlot {
    frame::fast_patch::FastPatchTopologyResult result;
    WasmFastPatchPlanHeader header{};
};

struct ParsedMeshSlot {
    std::vector<Vec3f> stlPositions; // Directly exposed as packed xyz, no second mesh copy.
    std::vector<float>    vertices;
    std::vector<uint32_t> indices;
    std::vector<float>    uv;
    std::string names;
    std::vector<WasmObjName> libraries;
    std::vector<WasmObjRange> ranges;
    WasmParsedMeshHeader  header{};
};

std::unordered_map<uint32_t, std::unique_ptr<BlasSlot>>          gBlas;
std::unordered_map<uint32_t, std::unique_ptr<TlasSlot>>          gTlas;
std::unordered_map<uint32_t, std::unique_ptr<DeleteSlot>>        gDeletes;
std::unordered_map<uint32_t, std::unique_ptr<PolyEditSlot>>      gPolyEdits;
std::unordered_map<uint32_t, std::unique_ptr<FastPatchWireSlot>> gFastPatchWires;
std::unordered_map<uint32_t, std::unique_ptr<FastPatchPlanSlot>> gFastPatchPlans;
std::unordered_map<uint32_t, std::unique_ptr<ParsedMeshSlot>>    gParsedMeshes;
std::unordered_map<uint32_t, std::unique_ptr<frame::ClonerPathPlan>> gClonerPaths;

// =============================================================================
// Fast Open-Addressed 64-bit Hash Table (zero per-entry heap allocations)
// =============================================================================

inline uint64_t mix64(uint64_t k) {
    k ^= k >> 33;
    k *= 0xff51afd7ed558ccdULL;
    k ^= k >> 33;
    k *= 0xc4ceb9fe1a85ec53ULL;
    k ^= k >> 33;
    return k;
}

struct FlatMapU64ToU64 {
    std::vector<uint64_t> keys;
    std::vector<uint64_t> vals;
    std::vector<uint8_t>  used;
    size_t mask = 0;

    explicit FlatMapU64ToU64(size_t expected) {
        size_t cap = 16;
        const size_t target = expected * 2u + 8u;
        while (cap < target) cap <<= 1u;
        keys.assign(cap, 0u);
        vals.assign(cap, 0u);
        used.assign(cap, 0u);
        mask = cap - 1u;
    }

    // Returns true if newly inserted; updates value on overwrite if overwrite==true.
    inline bool insert(uint64_t k, uint64_t v, bool overwrite, uint64_t* existingOut = nullptr) {
        size_t s = static_cast<size_t>(mix64(k)) & mask;
        while (used[s]) {
            if (keys[s] == k) {
                if (existingOut) *existingOut = vals[s];
                if (overwrite) vals[s] = v;
                return false;
            }
            s = (s + 1u) & mask;
        }
        used[s] = 1u;
        keys[s] = k;
        vals[s] = v;
        return true;
    }

    inline bool find(uint64_t k, uint64_t* out = nullptr) const {
        size_t s = static_cast<size_t>(mix64(k)) & mask;
        while (used[s]) {
            if (keys[s] == k) {
                if (out) *out = vals[s];
                return true;
            }
            s = (s + 1u) & mask;
        }
        return false;
    }
};

// =============================================================================
// Path Tracer Helpers: Binned-SAH Child-Pair BVH2 & Float16 / RGBE
// =============================================================================

inline float boxHalfArea(float x0, float y0, float z0, float x1, float y1, float z1) {
    const float dx = x1 - x0, dy = y1 - y0, dz = z1 - z0;
    return dx * dy + dy * dz + dz * dx;
}

inline uint16_t float32ToFloat16Finite(float v) {
    uint32_t x = 0;
    std::memcpy(&x, &v, 4);
    const uint32_t sign = (x >> 16) & 0x8000u;
    int32_t exp = static_cast<int32_t>((x >> 23) & 0xffu) - 112;
    uint32_t mant = x & 0x007fffffu;
    if (exp <= 0) {
        if (exp < -10) return static_cast<uint16_t>(sign);
        mant = (mant | 0x00800000u) >> (1 - exp);
        return static_cast<uint16_t>(sign | ((mant + 0x00001000u) >> 13));
    }
    if (exp == 143) return static_cast<uint16_t>(mant ? (sign | 0x7e00u) : (sign | 0x7c00u));
    if (exp > 30) return static_cast<uint16_t>(sign | 0x7bffu);
    const uint32_t rounded = (static_cast<uint32_t>(exp) << 10) + ((mant + 0x00001000u) >> 13);
    return static_cast<uint16_t>(rounded >= 0x7c00u ? (sign | 0x7bffu) : (sign | rounded));
}

// =============================================================================
// Shared Polygon Ear-Clipping Triangulator (exact parity with triangulatePolygon)
// =============================================================================

bool triangulatePolygon3D(const float* verts, const uint32_t* polyIds, size_t polyLen,
                          std::vector<uint32_t>& outLocalTris) {
    outLocalTris.clear();
    if (polyLen < 3u) return false;
    if (polyLen == 3u) {
        outLocalTris.push_back(0u);
        outLocalTris.push_back(1u);
        outLocalTris.push_back(2u);
        return true;
    }

    double normal[3] = {0.0, 0.0, 0.0};
    for (size_t i = 0; i < polyLen; ++i) {
        const size_t ia = static_cast<size_t>(polyIds[i]) * 3u;
        const size_t ib = static_cast<size_t>(polyIds[(i + 1u) % polyLen]) * 3u;
        const double ax = verts[ia], ay = verts[ia + 1], az = verts[ia + 2];
        const double bx = verts[ib], by = verts[ib + 1], bz = verts[ib + 2];
        normal[0] += (ay - by) * (az + bz);
        normal[1] += (az - bz) * (ax + bx);
        normal[2] += (ax - bx) * (ay + by);
    }

    uint32_t drops[3] = {0u, 1u, 2u};
    std::sort(drops, drops + 3, [&](uint32_t a, uint32_t b) {
        return std::abs(normal[a]) > std::abs(normal[b]);
    });

    std::vector<double> px(polyLen), py(polyLen);
    std::vector<uint32_t> rem(polyLen);
    std::vector<uint32_t> out;
    out.reserve((polyLen - 2u) * 3u);

    auto cross2 = [&](uint32_t a, uint32_t b, uint32_t c) -> double {
        return (px[b] - px[a]) * (py[c] - py[a]) - (py[b] - py[a]) * (px[c] - px[a]);
    };

    for (uint32_t drop : drops) {
        const uint32_t ax0 = (drop == 0u) ? 1u : 0u;
        const uint32_t ax1 = (drop == 2u) ? 1u : 2u;
        for (size_t i = 0; i < polyLen; ++i) {
            const size_t base = static_cast<size_t>(polyIds[i]) * 3u;
            px[i] = verts[base + ax0];
            py[i] = verts[base + ax1];
        }
        double area2 = 0.0;
        for (size_t i = 0; i < polyLen; ++i) {
            const size_t j = (i + 1u) % polyLen;
            area2 += px[i] * py[j] - py[i] * px[j];
        }
        const double orient = area2 > 0.0 ? 1.0 : (area2 < 0.0 ? -1.0 : 0.0);
        if (orient == 0.0) continue;

        rem.resize(polyLen);
        for (size_t i = 0; i < polyLen; ++i) rem[i] = static_cast<uint32_t>(i);
        out.clear();

        while (rem.size() > 3u) {
            bool clipped = false;
            const size_t n = rem.size();
            for (size_t i = 0; i < n; ++i) {
                const uint32_t a = rem[(i + n - 1u) % n];
                const uint32_t b = rem[i];
                const uint32_t c = rem[(i + 1u) % n];
                if (cross2(a, b, c) * orient <= 1e-14) continue;
                bool contains = false;
                for (size_t r = 0; r < n; ++r) {
                    const uint32_t j = rem[r];
                    if (j == a || j == b || j == c) continue;
                    if ((px[a] == px[j] && py[a] == py[j]) ||
                        (px[b] == px[j] && py[b] == py[j]) ||
                        (px[c] == px[j] && py[c] == py[j])) continue;
                    if (cross2(a, b, j) * orient >= 0.0 &&
                        cross2(b, c, j) * orient >= 0.0 &&
                        cross2(c, a, j) * orient >= 0.0) {
                        contains = true;
                        break;
                    }
                }
                if (contains) continue;
                out.push_back(a);
                out.push_back(b);
                out.push_back(c);
                rem.erase(rem.begin() + static_cast<ptrdiff_t>(i));
                clipped = true;
                break;
            }
            if (!clipped) break;
        }
        if (rem.size() == 3u) {
            out.push_back(rem[0]);
            out.push_back(rem[1]);
            out.push_back(rem[2]);
            outLocalTris = std::move(out);
            return true;
        }
    }
    return false;
}

// =============================================================================
// Fast ASCII & Binary Parsing Utilities for PLY / VTK / OBJ
// =============================================================================

inline bool parseStrictDouble(const char* ptr, size_t len, double& out) {
    if (len == 0u || len >= 127u) return false;
    // Clinger's exact IEEE-754 binary64 fast path: <=15 decimal digits and 0..15 fractional digits
    // has exact numerator (< 2^53) and exact denominator (10^k exact for k <= 22) -> 0 ULP vs strtod.
    {
        size_t i = 0u;
        bool neg = false;
        if (ptr[0] == '-') { neg = true; i = 1u; }
        else if (ptr[0] == '+') { i = 1u; }
        if (i < len) {
            uint64_t mant = 0u;
            uint32_t sigDigits = 0u;
            uint32_t fracDigits = 0u;
            bool seenDot = false;
            bool seenDigit = false;
            bool fastOk = true;
            for (; i < len; ++i) {
                const unsigned char c = static_cast<unsigned char>(ptr[i]);
                if (c >= '0' && c <= '9') {
                    seenDigit = true;
                    const uint32_t d = static_cast<uint32_t>(c - '0');
                    if (mant != 0u || d != 0u) {
                        if (++sigDigits > 15u) { fastOk = false; break; }
                        mant = mant * 10u + d;
                    }
                    if (seenDot) {
                        if (++fracDigits > 15u) { fastOk = false; break; }
                    }
                } else if (c == '.' && !seenDot) {
                    seenDot = true;
                } else {
                    fastOk = false;
                    break;
                }
            }
            if (fastOk && seenDigit) {
                static constexpr double kPow10[16] = {
                    1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7,
                    1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15
                };
                double v = static_cast<double>(mant);
                if (fracDigits > 0u) v /= kPow10[fracDigits];
                out = neg ? -v : v;
                return true;
            }
        }
    }
    char buf[128];
    std::memcpy(buf, ptr, len);
    buf[len] = '\0';
    char* end = nullptr;
    out = std::strtod(buf, &end);
    return end == buf + len && std::isfinite(out);
}

inline bool parseStrictInt64(const char* ptr, size_t len, int64_t& out) {
    if (len == 0u) return false;
    size_t i = 0;
    bool neg = false;
    if (ptr[0] == '-' || ptr[0] == '+') {
        neg = (ptr[0] == '-');
        i = 1;
        if (i >= len) return false;
    }
    uint64_t acc = 0;
    for (; i < len; ++i) {
        const unsigned char c = static_cast<unsigned char>(ptr[i]);
        if (c < '0' || c > '9') return false;
        const uint64_t d = static_cast<uint64_t>(c - '0');
        if (acc > (std::numeric_limits<uint64_t>::max() - d) / 10u) return false;
        acc = acc * 10u + d;
    }
    if (neg) {
        if (acc > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + 1ull) return false;
        out = (acc == static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + 1ull)
                  ? std::numeric_limits<int64_t>::min()
                  : -static_cast<int64_t>(acc);
    } else {
        if (acc > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) return false;
        out = static_cast<int64_t>(acc);
    }
    return true;
}

inline uint16_t loadU16(const uint8_t* p, bool le) {
    uint16_t v = 0;
    std::memcpy(&v, p, 2);
    return le ? v : __builtin_bswap16(v);
}

inline uint32_t loadU32(const uint8_t* p, bool le) {
    uint32_t v = 0;
    std::memcpy(&v, p, 4);
    return le ? v : __builtin_bswap32(v);
}

inline uint64_t loadU64(const uint8_t* p, bool le) {
    uint64_t v = 0;
    std::memcpy(&v, p, 8);
    return le ? v : __builtin_bswap64(v);
}

inline float loadF32(const uint8_t* p, bool le) {
    const uint32_t u = loadU32(p, le);
    float f = 0.0f;
    std::memcpy(&f, &u, 4);
    return f;
}

inline double loadF64(const uint8_t* p, bool le) {
    const uint64_t u = loadU64(p, le);
    double d = 0.0;
    std::memcpy(&d, &u, 8);
    return d;
}

inline std::string_view trimWS(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && static_cast<unsigned char>(s[a]) <= 32u) ++a;
    while (b > a && static_cast<unsigned char>(s[b - 1u]) <= 32u) --b;
    return s.substr(a, b - a);
}

inline void splitWS(std::string_view s, std::vector<std::string_view>& out) {
    out.clear();
    size_t i = 0, n = s.size();
    while (i < n) {
        while (i < n && static_cast<unsigned char>(s[i]) <= 32u) ++i;
        if (i >= n) break;
        const size_t start = i;
        while (i < n && static_cast<unsigned char>(s[i]) > 32u) ++i;
        out.push_back(s.substr(start, i - start));
    }
}

uint32_t storeParsedMesh(std::unique_ptr<ParsedMeshSlot> slot) {
    WasmParsedMeshHeader& h = slot->header;
    h = WasmParsedMeshHeader{};
    h.vertexCount = static_cast<uint32_t>(slot->vertices.size() / 3u);
    h.triCount    = static_cast<uint32_t>(slot->indices.size() / 3u);
    h.verticesPtr = slot->vertices.empty() ? 0u : ptrToU32(slot->vertices.data());
    if (!slot->stlPositions.empty()) {
        static_assert(sizeof(Vec3f) == sizeof(float) * 3u);
        h.vertexCount = static_cast<uint32_t>(slot->stlPositions.size());
        h.verticesPtr = ptrToU32(slot->stlPositions.data());
    }
    h.indicesPtr  = slot->indices.empty() ? 0u : ptrToU32(slot->indices.data());
    h.uvPtr       = slot->uv.empty() ? 0u : ptrToU32(slot->uv.data());
    h.namesPtr = ptrToU32(slot->names.data());
    h.librariesPtr = ptrToU32(slot->libraries.data());
    h.libraryCount = static_cast<uint32_t>(slot->libraries.size());
    h.rangesPtr = ptrToU32(slot->ranges.data());
    h.rangeCount = static_cast<uint32_t>(slot->ranges.size());
    const uint32_t id = gNextAccelHandle++;
    gParsedMeshes.emplace(id, std::move(slot));
    return id;
}

} // namespace

} // namespace frame::wasm_abi

using namespace frame::wasm_abi;

// =============================================================================
// 1. Path Tracer 2-Level Child-Pair BVH2 BLAS Builder
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_bvh_build_blas(
    const float* posPtr, uint32_t posFloatCount,
    const uint32_t* packedNormalsPtr, uint32_t packedNormalsCount,
    const uint32_t* renderIndicesPtr, uint32_t renderIndicesCount,
    const uint32_t* partMetaPtr, uint32_t partCount) {
    setLastError("");
    if (!readableRange(posPtr, posFloatCount, sizeof(float), alignof(float)) ||
        !readableRange(packedNormalsPtr, packedNormalsCount, sizeof(uint32_t), alignof(uint32_t)) ||
        !readableRange(renderIndicesPtr, renderIndicesCount, sizeof(uint32_t), alignof(uint32_t)) ||
        !readableStrideRange(partMetaPtr, static_cast<uint64_t>(partCount), 4u, sizeof(uint32_t), alignof(uint32_t))) {
        setLastError("Invalid BVH BLAS input buffer range");
        return 0u;
    }

    uint64_t totalTris64 = 0;
    for (uint32_t p = 0; p < partCount; ++p) {
        const uint32_t idxOff = partMetaPtr[p * 4u + 1u];
        const uint32_t idxCnt = partMetaPtr[p * 4u + 3u];
        if (idxOff > renderIndicesCount || idxCnt > renderIndicesCount - idxOff) {
            setLastError("BVH BLAS part index range out of bounds");
            return 0u;
        }
        totalTris64 += idxCnt / 3u;
    }
    if (totalTris64 > 100000000ull) {
        setLastError("BVH BLAS triangle count exceeds limit");
        return 0u;
    }
    const uint32_t totalTris = static_cast<uint32_t>(totalTris64);

    auto slot = std::make_unique<BlasSlot>();
    if (totalTris == 0u) {
        slot->nodes.assign(16u, 0.0f);
        slot->triGeom.assign(12u, 0.0f);
        slot->triShading.assign(4u, 0u);
        slot->header.nodeCount = 1u;
        slot->header.triCount = 0u;
        slot->header.isClosed = 0u;
        slot->header.nodesPtr = ptrToU32(slot->nodes.data());
        slot->header.triGeomPtr = ptrToU32(slot->triGeom.data());
        slot->header.triShadingPtr = ptrToU32(slot->triShading.data());
        const uint32_t id = gNextAccelHandle++;
        gBlas.emplace(id, std::move(slot));
        return id;
    }

    const uint32_t vertCount = posFloatCount / 3u;
    std::vector<float> srcV0(static_cast<size_t>(totalTris) * 3u);
    std::vector<float> srcE1(static_cast<size_t>(totalTris) * 3u);
    std::vector<float> srcE2(static_cast<size_t>(totalTris) * 3u);
    std::vector<uint32_t> srcNorm(static_cast<size_t>(totalTris) * 3u);
    std::vector<uint32_t> srcFace(totalTris);
    std::vector<float> bMinX(totalTris), bMinY(totalTris), bMinZ(totalTris);
    std::vector<float> bMaxX(totalTris), bMaxY(totalTris), bMaxZ(totalTris);
    std::vector<float> centX(totalTris), centY(totalTris), centZ(totalTris);
    std::vector<uint32_t> perm(totalTris);

    const float kInf = std::numeric_limits<float>::infinity();
    float gMinX = kInf, gMinY = kInf, gMinZ = kInf;
    float gMaxX = -kInf, gMaxY = -kInf, gMaxZ = -kInf;
    uint32_t edgeSum1 = 0u, edgeSum2 = 0u;
    double signedVol6 = 0.0;
    uint32_t tOut = 0u;

    for (uint32_t p = 0; p < partCount; ++p) {
        const uint32_t packOff  = partMetaPtr[p * 4u + 0u];
        const uint32_t idxOff   = partMetaPtr[p * 4u + 1u];
        const uint32_t faceBase = partMetaPtr[p * 4u + 2u];
        const uint32_t tris     = partMetaPtr[p * 4u + 3u] / 3u;
        if (packOff > packedNormalsCount) {
            setLastError("BVH BLAS packedNormals offset out of bounds");
            return 0u;
        }
        const uint32_t packAvail = packedNormalsCount - packOff;
        const uint32_t* packed = packedNormalsPtr + packOff;
        const uint32_t* indices = renderIndicesPtr + idxOff;

        for (uint32_t f = 0; f < tris; ++f) {
            const uint32_t c = f * 3u;
            const uint32_t a0 = indices[c], a1 = indices[c + 1u], a2 = indices[c + 2u];
            if (a0 * 2u + 1u >= packAvail || a1 * 2u + 1u >= packAvail || a2 * 2u + 1u >= packAvail) {
                setLastError("BVH BLAS render index exceeds packedNormals");
                return 0u;
            }
            const uint32_t lv0 = packed[a0 * 2u], lv1 = packed[a1 * 2u], lv2 = packed[a2 * 2u];
            if (lv0 >= vertCount || lv1 >= vertCount || lv2 >= vertCount) {
                setLastError("BVH BLAS logical vertex index out of bounds");
                return 0u;
            }
            const uint32_t v0 = lv0 * 3u, v1 = lv1 * 3u, v2 = lv2 * 3u;
            const float x0 = posPtr[v0], y0 = posPtr[v0 + 1u], z0 = posPtr[v0 + 2u];
            const float x1 = posPtr[v1], y1 = posPtr[v1 + 1u], z1 = posPtr[v1 + 2u];
            const float x2 = posPtr[v2], y2 = posPtr[v2 + 1u], z2 = posPtr[v2 + 2u];

            const uint32_t triVerts[3] = {lv0, lv1, lv2};
            for (int e = 0; e < 3; ++e) {
                const uint32_t ea = triVerts[e];
                const uint32_t eb = triVerts[(e + 1) % 3];
                const bool fwd = ea < eb;
                const uint32_t lo = fwd ? ea : eb;
                const uint32_t hi = fwd ? eb : ea;
                uint32_t h1 = ((lo ^ 0x9e3779b9u) * 0x85ebca6bu) ^ ((hi ^ 0xc2b2ae35u) * 0x27d4eb2du);
                h1 = (h1 ^ (h1 >> 15)) * 0x2c1b3c6du;
                uint32_t h2 = ((hi ^ 0x517cc1b7u) * 0x1b873593u) ^ ((lo ^ 0x165667b1u) * 0xcc9e2d51u);
                h2 = (h2 ^ (h2 >> 16)) * 0x846ca68bu;
                edgeSum1 += fwd ? h1 : (0u - h1);
                edgeSum2 += fwd ? h2 : (0u - h2);
            }

            const double dx0 = x0, dy0 = y0, dz0 = z0;
            const double dx1 = x1, dy1 = y1, dz1 = z1;
            const double dx2 = x2, dy2 = y2, dz2 = z2;
            signedVol6 += dx0 * (dy1 * dz2 - dz1 * dy2) +
                          dy0 * (dz1 * dx2 - dx1 * dz2) +
                          dz0 * (dx1 * dy2 - dy1 * dx2);

            const size_t o3 = static_cast<size_t>(tOut) * 3u;
            srcV0[o3] = x0; srcV0[o3 + 1u] = y0; srcV0[o3 + 2u] = z0;
            srcE1[o3] = x1 - x0; srcE1[o3 + 1u] = y1 - y0; srcE1[o3 + 2u] = z1 - z0;
            srcE2[o3] = x2 - x0; srcE2[o3 + 1u] = y2 - y0; srcE2[o3 + 2u] = z2 - z0;
            srcNorm[o3]      = packed[a0 * 2u + 1u];
            srcNorm[o3 + 1u] = packed[a1 * 2u + 1u];
            srcNorm[o3 + 2u] = packed[a2 * 2u + 1u];
            srcFace[tOut] = faceBase + f;

            const float mnx = std::min(x0, std::min(x1, x2));
            const float mny = std::min(y0, std::min(y1, y2));
            const float mnz = std::min(z0, std::min(z1, z2));
            const float mxx = std::max(x0, std::max(x1, x2));
            const float mxy = std::max(y0, std::max(y1, y2));
            const float mxz = std::max(z0, std::max(z1, z2));
            bMinX[tOut] = mnx; bMinY[tOut] = mny; bMinZ[tOut] = mnz;
            bMaxX[tOut] = mxx; bMaxY[tOut] = mxy; bMaxZ[tOut] = mxz;
            centX[tOut] = (mnx + mxx) * 0.5f;
            centY[tOut] = (mny + mxy) * 0.5f;
            centZ[tOut] = (mnz + mxz) * 0.5f;
            if (mnx < gMinX) gMinX = mnx; if (mny < gMinY) gMinY = mny; if (mnz < gMinZ) gMinZ = mnz;
            if (mxx > gMaxX) gMaxX = mxx; if (mxy > gMaxY) gMaxY = mxy; if (mxz > gMaxZ) gMaxZ = mxz;
            perm[tOut] = tOut;
            ++tOut;
        }
    }

    constexpr int BINS = 12;
    constexpr uint32_t LEAF_MAX = 4u;
    constexpr float EMPTY_MIN = 1e30f;
    constexpr float EMPTY_MAX = -1e30f;
    constexpr uint32_t EMPTY_CNT = 0xffffffffu;

    int32_t binCount[BINS];
    float binMinX[BINS], binMinY[BINS], binMinZ[BINS];
    float binMaxX[BINS], binMaxY[BINS], binMaxZ[BINS];
    float rightArea[BINS];
    int32_t rightCnt[BINS];

    const size_t maxNodes = std::max<size_t>(1u, static_cast<size_t>(totalTris) * 2u);
    slot->nodes.resize(maxNodes * 16u, 0.0f);
    float* rawNodes = slot->nodes.data();
    auto setWord = [&](size_t idx, uint32_t w) {
        std::memcpy(&rawNodes[idx], &w, 4);
    };

    auto partition = [&](uint32_t start, uint32_t count) -> uint32_t {
        const uint32_t end = start + count;
        float cMinX = kInf, cMinY = kInf, cMinZ = kInf;
        float cMaxX = -kInf, cMaxY = -kInf, cMaxZ = -kInf;
        for (uint32_t i = start; i < end; ++i) {
            const uint32_t id = perm[i];
            const float cx = centX[id], cy = centY[id], cz = centZ[id];
            if (cx < cMinX) cMinX = cx; if (cy < cMinY) cMinY = cy; if (cz < cMinZ) cMinZ = cz;
            if (cx > cMaxX) cMaxX = cx; if (cy > cMaxY) cMaxY = cy; if (cz > cMaxZ) cMaxZ = cz;
        }
        const float ex = cMaxX - cMinX, ey = cMaxY - cMinY, ez = cMaxZ - cMinZ;
        double bestCost = std::numeric_limits<double>::infinity();
        int bestAxis = -1, bestSplit = 0;
        double bestScale = 0.0, bestMin = 0.0;

        for (int axis = 0; axis < 3; ++axis) {
            const double ext = axis == 0 ? ex : (axis == 1 ? ey : ez);
            if (!(ext > 1e-12)) continue;
            const double cMin = axis == 0 ? cMinX : (axis == 1 ? cMinY : cMinZ);
            const double scale = static_cast<double>(BINS) / ext;
            const float* cArr = axis == 0 ? centX.data() : (axis == 1 ? centY.data() : centZ.data());
            for (int b = 0; b < BINS; ++b) {
                binCount[b] = 0;
                binMinX[b] = binMinY[b] = binMinZ[b] = kInf;
                binMaxX[b] = binMaxY[b] = binMaxZ[b] = -kInf;
            }
            for (uint32_t i = start; i < end; ++i) {
                const uint32_t id = perm[i];
                const double bf = (static_cast<double>(cArr[id]) - cMin) * scale;
                int b = std::isfinite(bf) ? static_cast<int>(bf) : 0;
                if (b < 0) b = 0; else if (b >= BINS) b = BINS - 1;
                binCount[b]++;
                const float x0 = bMinX[id], y0 = bMinY[id], z0 = bMinZ[id];
                const float x1 = bMaxX[id], y1 = bMaxY[id], z1 = bMaxZ[id];
                if (x0 < binMinX[b]) binMinX[b] = x0; if (y0 < binMinY[b]) binMinY[b] = y0; if (z0 < binMinZ[b]) binMinZ[b] = z0;
                if (x1 > binMaxX[b]) binMaxX[b] = x1; if (y1 > binMaxY[b]) binMaxY[b] = y1; if (z1 > binMaxZ[b]) binMaxZ[b] = z1;
            }
            float rMinX = kInf, rMinY = kInf, rMinZ = kInf, rMaxX = -kInf, rMaxY = -kInf, rMaxZ = -kInf;
            int32_t rC = 0;
            for (int b = BINS - 1; b > 0; --b) {
                rC += binCount[b];
                if (binCount[b] > 0) {
                    if (binMinX[b] < rMinX) rMinX = binMinX[b]; if (binMinY[b] < rMinY) rMinY = binMinY[b]; if (binMinZ[b] < rMinZ) rMinZ = binMinZ[b];
                    if (binMaxX[b] > rMaxX) rMaxX = binMaxX[b]; if (binMaxY[b] > rMaxY) rMaxY = binMaxY[b]; if (binMaxZ[b] > rMaxZ) rMaxZ = binMaxZ[b];
                }
                rightCnt[b] = rC;
                rightArea[b] = rC > 0 ? boxHalfArea(rMinX, rMinY, rMinZ, rMaxX, rMaxY, rMaxZ) : 0.0f;
            }
            float lMinX = kInf, lMinY = kInf, lMinZ = kInf, lMaxX = -kInf, lMaxY = -kInf, lMaxZ = -kInf;
            int32_t lC = 0;
            for (int b = 0; b < BINS - 1; ++b) {
                lC += binCount[b];
                if (binCount[b] > 0) {
                    if (binMinX[b] < lMinX) lMinX = binMinX[b]; if (binMinY[b] < lMinY) lMinY = binMinY[b]; if (binMinZ[b] < lMinZ) lMinZ = binMinZ[b];
                    if (binMaxX[b] > lMaxX) lMaxX = binMaxX[b]; if (binMaxY[b] > lMaxY) lMaxY = binMaxY[b]; if (binMaxZ[b] > lMaxZ) lMaxZ = binMaxZ[b];
                }
                const int32_t rc = rightCnt[b + 1];
                if (lC > 0 && rc > 0) {
                    const double cost = static_cast<double>(lC) * boxHalfArea(lMinX, lMinY, lMinZ, lMaxX, lMaxY, lMaxZ) +
                                        static_cast<double>(rc) * rightArea[b + 1];
                    if (cost < bestCost) {
                        bestCost = cost; bestAxis = axis; bestSplit = b + 1; bestScale = scale; bestMin = cMin;
                    }
                }
            }
        }

        uint32_t mid = start + (count >> 1u);
        if (bestAxis >= 0) {
            const float* cArr = bestAxis == 0 ? centX.data() : (bestAxis == 1 ? centY.data() : centZ.data());
            int64_t i = start, j = static_cast<int64_t>(end) - 1;
            while (i <= j) {
                const double bf = (static_cast<double>(cArr[perm[i]]) - bestMin) * bestScale;
                int b = std::isfinite(bf) ? static_cast<int>(bf) : 0;
                if (b < 0) b = 0; else if (b >= BINS) b = BINS - 1;
                if (b < bestSplit) {
                    ++i;
                } else {
                    std::swap(perm[i], perm[j]);
                    --j;
                }
            }
            if (i > static_cast<int64_t>(start) && i < static_cast<int64_t>(end)) {
                mid = static_cast<uint32_t>(i);
            }
        }
        return mid;
    };

    auto rangeBounds = [&](uint32_t start, uint32_t count, float out[6]) {
        float x0 = kInf, y0 = kInf, z0 = kInf, x1 = -kInf, y1 = -kInf, z1 = -kInf;
        for (uint32_t i = start, end = start + count; i < end; ++i) {
            const uint32_t id = perm[i];
            if (bMinX[id] < x0) x0 = bMinX[id]; if (bMinY[id] < y0) y0 = bMinY[id]; if (bMinZ[id] < z0) z0 = bMinZ[id];
            if (bMaxX[id] > x1) x1 = bMaxX[id]; if (bMaxY[id] > y1) y1 = bMaxY[id]; if (bMaxZ[id] > z1) z1 = bMaxZ[id];
        }
        out[0] = x0; out[1] = y0; out[2] = z0; out[3] = x1; out[4] = y1; out[5] = z1;
    };

    uint32_t nodeCount = 0u;
    if (totalTris <= LEAF_MAX) {
        nodeCount = 1u;
        rawNodes[0] = gMinX; rawNodes[1] = gMinY; rawNodes[2] = gMinZ; setWord(3, 0u);
        rawNodes[4] = gMaxX; rawNodes[5] = gMaxY; rawNodes[6] = gMaxZ; setWord(7, totalTris);
        rawNodes[8] = EMPTY_MIN; rawNodes[9] = EMPTY_MIN; rawNodes[10] = EMPTY_MIN; setWord(11, 0u);
        rawNodes[12] = EMPTY_MAX; rawNodes[13] = EMPTY_MAX; rawNodes[14] = EMPTY_MAX; setWord(15, EMPTY_CNT);
    } else {
        struct StackItem { uint32_t node, start, count, depth; };
        StackItem stack[128];
        int sp = 0;
        nodeCount = 1u;
        stack[sp++] = {0u, 0u, totalTris, 0u};
        while (sp > 0) {
            const StackItem it = stack[--sp];
            const uint32_t mid = partition(it.start, it.count);
            const uint32_t lStart = it.start, lCount = mid - it.start;
            const uint32_t rStart = mid, rCount = it.start + it.count - mid;
            float lb[6], rb[6];
            rangeBounds(lStart, lCount, lb);
            rangeBounds(rStart, rCount, rb);
            const size_t off = static_cast<size_t>(it.node) * 16u;
            rawNodes[off + 0] = lb[0]; rawNodes[off + 1] = lb[1]; rawNodes[off + 2] = lb[2];
            rawNodes[off + 4] = lb[3]; rawNodes[off + 5] = lb[4]; rawNodes[off + 6] = lb[5];
            if (lCount <= LEAF_MAX || it.depth >= 26u) {
                setWord(off + 3, lStart);
                setWord(off + 7, lCount);
            } else {
                const uint32_t child = nodeCount++;
                setWord(off + 3, child);
                setWord(off + 7, 0u);
                stack[sp++] = {child, lStart, lCount, it.depth + 1u};
            }
            rawNodes[off + 8] = rb[0]; rawNodes[off + 9] = rb[1]; rawNodes[off + 10] = rb[2];
            rawNodes[off + 12] = rb[3]; rawNodes[off + 13] = rb[4]; rawNodes[off + 14] = rb[5];
            if (rCount <= LEAF_MAX || it.depth >= 26u) {
                setWord(off + 11, rStart);
                setWord(off + 15, rCount);
            } else {
                const uint32_t child = nodeCount++;
                setWord(off + 11, child);
                setWord(off + 15, 0u);
                stack[sp++] = {child, rStart, rCount, it.depth + 1u};
            }
        }
    }
    slot->nodes.resize(static_cast<size_t>(nodeCount) * 16u);

    slot->triGeom.resize(static_cast<size_t>(totalTris) * 12u, 0.0f);
    slot->triShading.resize(static_cast<size_t>(totalTris) * 4u, 0u);
    float* tg = slot->triGeom.data();
    uint32_t* ts = slot->triShading.data();
    for (uint32_t i = 0; i < totalTris; ++i) {
        const uint32_t id = perm[i];
        const size_t s3 = static_cast<size_t>(id) * 3u;
        const size_t g = static_cast<size_t>(i) * 12u;
        const size_t sh = static_cast<size_t>(i) * 4u;
        const uint32_t face = srcFace[id];
        tg[g + 0] = srcV0[s3];     tg[g + 1] = srcV0[s3 + 1u]; tg[g + 2] = srcV0[s3 + 2u];
        std::memcpy(&tg[g + 3], &face, 4);
        tg[g + 4] = srcE1[s3];     tg[g + 5] = srcE1[s3 + 1u]; tg[g + 6] = srcE1[s3 + 2u]; tg[g + 7] = 0.0f;
        tg[g + 8] = srcE2[s3];     tg[g + 9] = srcE2[s3 + 1u]; tg[g + 10] = srcE2[s3 + 2u]; tg[g + 11] = 0.0f;
        ts[sh + 0] = srcNorm[s3];  ts[sh + 1] = srcNorm[s3 + 1u]; ts[sh + 2] = srcNorm[s3 + 2u]; ts[sh + 3] = face;
    }

    WasmBlasHeader& h = slot->header;
    h.nodeCount = nodeCount;
    h.triCount = totalTris;
    h.isClosed = (totalTris >= 4u && edgeSum1 == 0u && edgeSum2 == 0u && std::abs(signedVol6) > 1e-6) ? 1u : 0u;
    h.nodesPtr = ptrToU32(slot->nodes.data());
    h.triGeomPtr = ptrToU32(slot->triGeom.data());
    h.triShadingPtr = ptrToU32(slot->triShading.data());
    h.boundsMin[0] = gMinX; h.boundsMin[1] = gMinY; h.boundsMin[2] = gMinZ;
    h.boundsMax[0] = gMaxX; h.boundsMax[1] = gMaxY; h.boundsMax[2] = gMaxZ;

    const uint32_t handle = gNextAccelHandle++;
    gBlas.emplace(handle, std::move(slot));
    return handle;
}

FRAME_WASM_EXPORT const WasmBlasHeader* frame_wasm_bvh_blas_header(uint32_t handle) {
    auto it = gBlas.find(handle);
    return it != gBlas.end() ? &it->second->header : nullptr;
}

FRAME_WASM_EXPORT void frame_wasm_bvh_blas_free(uint32_t handle) {
    gBlas.erase(handle);
}

// =============================================================================
// 2. Path Tracer 2-Level Child-Pair BVH2 TLAS Builder
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_bvh_build_tlas(
    const float* minX, const float* minY, const float* minZ,
    const float* maxX, const float* maxY, const float* maxZ,
    uint32_t count) {
    setLastError("");
    if (count > 0u && (!minX || !minY || !minZ || !maxX || !maxY || !maxZ ||
                       !readableRange(minX, count, sizeof(float), alignof(float)) ||
                       !readableRange(minY, count, sizeof(float), alignof(float)) ||
                       !readableRange(minZ, count, sizeof(float), alignof(float)) ||
                       !readableRange(maxX, count, sizeof(float), alignof(float)) ||
                       !readableRange(maxY, count, sizeof(float), alignof(float)) ||
                       !readableRange(maxZ, count, sizeof(float), alignof(float)))) {
        setLastError("Invalid BVH TLAS input bounds range");
        return 0u;
    }

    auto slot = std::make_unique<TlasSlot>();
    if (count == 0u) {
        slot->nodes.assign(16u, 0.0f);
        slot->parents.assign(1u, -1);
        slot->childSide.assign(1u, 0u);
        WasmTlasHeader& h = slot->header;
        h.nodeCount = 1u;
        h.count = 0u;
        h.nodesPtr = ptrToU32(slot->nodes.data());
        h.parentsPtr = ptrToU32(slot->parents.data());
        h.childSidePtr = ptrToU32(slot->childSide.data());
        const uint32_t id = gNextAccelHandle++;
        gTlas.emplace(id, std::move(slot));
        return id;
    }

    slot->order.resize(count);
    std::vector<float> cx(count), cy(count), cz(count);
    for (uint32_t i = 0; i < count; ++i) {
        slot->order[i] = i;
        cx[i] = (minX[i] + maxX[i]) * 0.5f;
        cy[i] = (minY[i] + maxY[i]) * 0.5f;
        cz[i] = (minZ[i] + maxZ[i]) * 0.5f;
    }
    uint32_t* perm = slot->order.data();

    constexpr int BINS = 12;
    const float kInf = std::numeric_limits<float>::infinity();
    int32_t binCount[BINS];
    float binMinX[BINS], binMinY[BINS], binMinZ[BINS];
    float binMaxX[BINS], binMaxY[BINS], binMaxZ[BINS];
    float rightArea[BINS];
    int32_t rightCnt[BINS];

    const size_t maxNodes = std::max<size_t>(1u, static_cast<size_t>(count) * 2u);
    slot->nodes.assign(maxNodes * 16u, 0.0f);
    slot->parents.assign(maxNodes, -1);
    slot->childSide.assign(maxNodes, 0u);
    slot->leafNode.assign(count, 0);
    slot->leafSide.assign(count, 0u);
    float* nodes = slot->nodes.data();
    auto setWord = [&](size_t idx, uint32_t w) { std::memcpy(&nodes[idx], &w, 4); };

    auto rangeBox = [&](uint32_t s, uint32_t c, float out[6]) {
        float x0 = kInf, y0 = kInf, z0 = kInf, x1 = -kInf, y1 = -kInf, z1 = -kInf;
        for (uint32_t i = s, e = s + c; i < e; ++i) {
            const uint32_t id = perm[i];
            if (minX[id] < x0) x0 = minX[id]; if (minY[id] < y0) y0 = minY[id]; if (minZ[id] < z0) z0 = minZ[id];
            if (maxX[id] > x1) x1 = maxX[id]; if (maxY[id] > y1) y1 = maxY[id]; if (maxZ[id] > z1) z1 = maxZ[id];
        }
        out[0] = x0; out[1] = y0; out[2] = z0; out[3] = x1; out[4] = y1; out[5] = z1;
    };

    uint32_t nodeCount = 1u;
    if (count == 1u) {
        nodes[0] = minX[0]; nodes[1] = minY[0]; nodes[2] = minZ[0]; setWord(3, 0u);
        nodes[4] = maxX[0]; nodes[5] = maxY[0]; nodes[6] = maxZ[0]; setWord(7, 1u);
        nodes[8] = 1e30f; nodes[9] = 1e30f; nodes[10] = 1e30f; setWord(11, 0u);
        nodes[12] = -1e30f; nodes[13] = -1e30f; nodes[14] = -1e30f; setWord(15, 0xffffffffu);
        slot->leafNode[0] = 0;
        slot->leafSide[0] = 0u;
    } else {
        struct StackItem { uint32_t node, start, cnt, dep; };
        StackItem stack[96];
        int sp = 0;
        stack[sp++] = {0u, 0u, count, 0u};
        while (sp > 0) {
            const StackItem it = stack[--sp];
            const uint32_t end = it.start + it.cnt;
            float cMinX = kInf, cMinY = kInf, cMinZ = kInf, cMaxX = -kInf, cMaxY = -kInf, cMaxZ = -kInf;
            for (uint32_t i = it.start; i < end; ++i) {
                const uint32_t id = perm[i];
                if (cx[id] < cMinX) cMinX = cx[id]; if (cy[id] < cMinY) cMinY = cy[id]; if (cz[id] < cMinZ) cMinZ = cz[id];
                if (cx[id] > cMaxX) cMaxX = cx[id]; if (cy[id] > cMaxY) cMaxY = cy[id]; if (cz[id] > cMaxZ) cMaxZ = cz[id];
            }
            double bestCost = std::numeric_limits<double>::infinity();
            int bestAxis = -1, bestSplit = 0;
            double bestScale = 0.0, bestMin = 0.0;
            const float ex = cMaxX - cMinX, ey = cMaxY - cMinY, ez = cMaxZ - cMinZ;
            for (int axis = 0; axis < 3; ++axis) {
                const double ext = axis == 0 ? ex : (axis == 1 ? ey : ez);
                if (!(ext > 1e-12)) continue;
                const double cMin = axis == 0 ? cMinX : (axis == 1 ? cMinY : cMinZ);
                const double scale = static_cast<double>(BINS) / ext;
                const float* cArr = axis == 0 ? cx.data() : (axis == 1 ? cy.data() : cz.data());
                for (int b = 0; b < BINS; ++b) {
                    binCount[b] = 0;
                    binMinX[b] = binMinY[b] = binMinZ[b] = kInf;
                    binMaxX[b] = binMaxY[b] = binMaxZ[b] = -kInf;
                }
                for (uint32_t i = it.start; i < end; ++i) {
                    const uint32_t id = perm[i];
                    const double bf = (static_cast<double>(cArr[id]) - cMin) * scale;
                    int b = std::isfinite(bf) ? static_cast<int>(bf) : 0;
                    if (b < 0) b = 0; else if (b >= BINS) b = BINS - 1;
                    binCount[b]++;
                    if (minX[id] < binMinX[b]) binMinX[b] = minX[id]; if (minY[id] < binMinY[b]) binMinY[b] = minY[id]; if (minZ[id] < binMinZ[b]) binMinZ[b] = minZ[id];
                    if (maxX[id] > binMaxX[b]) binMaxX[b] = maxX[id]; if (maxY[id] > binMaxY[b]) binMaxY[b] = maxY[id]; if (maxZ[id] > binMaxZ[b]) binMaxZ[b] = maxZ[id];
                }
                float r0 = kInf, r1 = kInf, r2 = kInf, r3 = -kInf, r4 = -kInf, r5 = -kInf;
                int32_t rC = 0;
                for (int b = BINS - 1; b > 0; --b) {
                    rC += binCount[b];
                    if (binCount[b] > 0) {
                        if (binMinX[b] < r0) r0 = binMinX[b]; if (binMinY[b] < r1) r1 = binMinY[b]; if (binMinZ[b] < r2) r2 = binMinZ[b];
                        if (binMaxX[b] > r3) r3 = binMaxX[b]; if (binMaxY[b] > r4) r4 = binMaxY[b]; if (binMaxZ[b] > r5) r5 = binMaxZ[b];
                    }
                    rightCnt[b] = rC;
                    rightArea[b] = rC > 0 ? boxHalfArea(r0, r1, r2, r3, r4, r5) : 0.0f;
                }
                float l0 = kInf, l1 = kInf, l2 = kInf, l3 = -kInf, l4 = -kInf, l5 = -kInf;
                int32_t lC = 0;
                for (int b = 0; b < BINS - 1; ++b) {
                    lC += binCount[b];
                    if (binCount[b] > 0) {
                        if (binMinX[b] < l0) l0 = binMinX[b]; if (binMinY[b] < l1) l1 = binMinY[b]; if (binMinZ[b] < l2) l2 = binMinZ[b];
                        if (binMaxX[b] > l3) l3 = binMaxX[b]; if (binMaxY[b] > l4) l4 = binMaxY[b]; if (binMaxZ[b] > l5) l5 = binMaxZ[b];
                    }
                    const int32_t rc = rightCnt[b + 1];
                    if (lC > 0 && rc > 0) {
                        const double cost = static_cast<double>(lC) * boxHalfArea(l0, l1, l2, l3, l4, l5) +
                                            static_cast<double>(rc) * rightArea[b + 1];
                        if (cost < bestCost) {
                            bestCost = cost; bestAxis = axis; bestSplit = b + 1; bestScale = scale; bestMin = cMin;
                        }
                    }
                }
            }
            uint32_t mid = it.start + (it.cnt >> 1u);
            if (bestAxis >= 0) {
                const float* cArr = bestAxis == 0 ? cx.data() : (bestAxis == 1 ? cy.data() : cz.data());
                int64_t i = it.start, j = static_cast<int64_t>(end) - 1;
                while (i <= j) {
                    const double bf = (static_cast<double>(cArr[perm[i]]) - bestMin) * bestScale;
                    int b = std::isfinite(bf) ? static_cast<int>(bf) : 0;
                    if (b < 0) b = 0; else if (b >= BINS) b = BINS - 1;
                    if (b < bestSplit) ++i;
                    else { std::swap(perm[i], perm[j]); --j; }
                }
                if (i > static_cast<int64_t>(it.start) && i < static_cast<int64_t>(end)) mid = static_cast<uint32_t>(i);
            }
            const uint32_t lStart = it.start, lCnt = mid - it.start;
            const uint32_t rStart = mid, rCnt = end - mid;
            float lb[6], rb[6];
            rangeBox(lStart, lCnt, lb);
            rangeBox(rStart, rCnt, rb);
            const size_t off = static_cast<size_t>(it.node) * 16u;
            nodes[off + 0] = lb[0]; nodes[off + 1] = lb[1]; nodes[off + 2] = lb[2];
            nodes[off + 4] = lb[3]; nodes[off + 5] = lb[4]; nodes[off + 6] = lb[5];
            if (lCnt <= 1u || it.dep >= 22u) {
                setWord(off + 3, lStart); setWord(off + 7, lCnt);
                for (uint32_t k = lStart; k < lStart + lCnt; ++k) {
                    slot->leafNode[k] = static_cast<int32_t>(it.node);
                    slot->leafSide[k] = 0u;
                }
            } else {
                const uint32_t child = nodeCount++;
                setWord(off + 3, child); setWord(off + 7, 0u);
                slot->parents[child] = static_cast<int32_t>(it.node);
                slot->childSide[child] = 0u;
                stack[sp++] = {child, lStart, lCnt, it.dep + 1u};
            }
            nodes[off + 8] = rb[0]; nodes[off + 9] = rb[1]; nodes[off + 10] = rb[2];
            nodes[off + 12] = rb[3]; nodes[off + 13] = rb[4]; nodes[off + 14] = rb[5];
            if (rCnt <= 1u || it.dep >= 22u) {
                setWord(off + 11, rStart); setWord(off + 15, rCnt);
                for (uint32_t k = rStart; k < rStart + rCnt; ++k) {
                    slot->leafNode[k] = static_cast<int32_t>(it.node);
                    slot->leafSide[k] = 1u;
                }
            } else {
                const uint32_t child = nodeCount++;
                setWord(off + 11, child); setWord(off + 15, 0u);
                slot->parents[child] = static_cast<int32_t>(it.node);
                slot->childSide[child] = 1u;
                stack[sp++] = {child, rStart, rCnt, it.dep + 1u};
            }
        }
    }

    slot->nodes.resize(static_cast<size_t>(nodeCount) * 16u);
    slot->parents.resize(nodeCount);
    slot->childSide.resize(nodeCount);

    WasmTlasHeader& h = slot->header;
    h.nodeCount = nodeCount;
    h.count = count;
    h.nodesPtr = ptrToU32(slot->nodes.data());
    h.orderPtr = ptrToU32(slot->order.data());
    h.parentsPtr = ptrToU32(slot->parents.data());
    h.childSidePtr = ptrToU32(slot->childSide.data());
    h.leafNodePtr = ptrToU32(slot->leafNode.data());
    h.leafSidePtr = ptrToU32(slot->leafSide.data());

    const uint32_t handle = gNextAccelHandle++;
    gTlas.emplace(handle, std::move(slot));
    return handle;
}

FRAME_WASM_EXPORT const WasmTlasHeader* frame_wasm_bvh_tlas_header(uint32_t handle) {
    auto it = gTlas.find(handle);
    return it != gTlas.end() ? &it->second->header : nullptr;
}

FRAME_WASM_EXPORT void frame_wasm_bvh_tlas_free(uint32_t handle) {
    gTlas.erase(handle);
}

// =============================================================================
// 3. Radiance HDR (.hdr RGBE+RLE) Decoder & Env Float16 + 2D CDF Packer
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_decode_rgbe(const uint8_t* bytesPtr, uint32_t byteLen, uint32_t cameraSample) {
    setLastError("");
    if (!bytesPtr || !readableRange(bytesPtr, byteLen, 1u) || cameraSample > 1) {
        setLastError("Invalid RGBE input bytes");
        return 0u;
    }
    const auto image = frame::io::inspectRadiance({bytesPtr, byteLen}, 8192, 4096);
    if (!image) {
        setLastError("Invalid RGBE header or scanlines");
        return 0u;
    }
    const uint32_t w = cameraSample ? std::min(image->width, 512u) : image->width;
    const uint32_t h = cameraSample ? std::min(image->height, 256u) : image->height;
    const size_t count = static_cast<size_t>(w) * h * 4;
    std::vector<uint8_t> out(8 + count * sizeof(float));
    std::memcpy(out.data(), &w, sizeof(w));
    std::memcpy(out.data() + 4, &h, sizeof(h));
    auto* rgba = reinterpret_cast<float*>(out.data() + 8);
    if (!frame::io::decodeRadiance(*image, {rgba, count}, w, h, 60000.0f)) {
        setLastError("Invalid RGBE pixels");
        return 0u;
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_env_pack_f16_cdf(
    const float* rgbaPtr, uint32_t width, uint32_t height) {
    setLastError("");
    if (!rgbaPtr || width == 0u || height == 0u || width > 8192u || height > 4096u) {
        setLastError("Invalid environment map dimensions");
        return 0u;
    }
    const size_t pixels = static_cast<size_t>(width) * static_cast<size_t>(height);
    if (!readableStrideRange(rgbaPtr, pixels, 4u, sizeof(float), alignof(float))) {
        setLastError("Environment map buffer out of bounds");
        return 0u;
    }
    const size_t halfBytes = pixels * 8u;
    const size_t cdfLen = static_cast<size_t>(height) + pixels;
    const size_t cdfAligned = (cdfLen + 3u) & ~size_t(3u);
    std::vector<uint8_t> out(8u + halfBytes + cdfAligned * 4u, 0u);
    uint16_t* half = reinterpret_cast<uint16_t*>(out.data() + 8u);
    float* cdf = reinterpret_cast<float*>(out.data() + 8u + halfBytes);
    float* marginal = cdf;
    float* conditional = cdf + height;

    double totalWeight = 0.0;
    for (uint32_t y = 0; y < height; ++y) {
        const double sinT = std::max(1e-4, std::sin((static_cast<double>(y) + 0.5) * kPi / static_cast<double>(height)));
        double rowSum = 0.0;
        const size_t rowPx = static_cast<size_t>(y) * static_cast<size_t>(width);
        for (uint32_t x = 0; x < width; ++x) {
            const size_t at = (rowPx + x) * 4u;
            const float fr = std::isfinite(rgbaPtr[at]) ? std::clamp(rgbaPtr[at], 0.0f, 65504.0f) : 0.0f;
            const float fg = std::isfinite(rgbaPtr[at + 1u]) ? std::clamp(rgbaPtr[at + 1u], 0.0f, 65504.0f) : 0.0f;
            const float fb = std::isfinite(rgbaPtr[at + 2u]) ? std::clamp(rgbaPtr[at + 2u], 0.0f, 65504.0f) : 0.0f;
            half[at + 0u] = float32ToFloat16Finite(fr);
            half[at + 1u] = float32ToFloat16Finite(fg);
            half[at + 2u] = float32ToFloat16Finite(fb);
            half[at + 3u] = 0x3c00u;
            const double w = std::max(1e-4, 0.2126 * fr + 0.7152 * fg + 0.0722 * fb) * sinT;
            rowSum += w;
            conditional[rowPx + x] = static_cast<float>(rowSum);
        }
        if (rowSum > 0.0) {
            const float inv = static_cast<float>(1.0 / rowSum);
            for (uint32_t x = 0; x < width; ++x) conditional[rowPx + x] *= inv;
            conditional[rowPx + width - 1u] = 1.0f;
        }
        totalWeight += rowSum;
        marginal[y] = static_cast<float>(totalWeight);
    }
    if (totalWeight > 0.0) {
        const float inv = static_cast<float>(1.0 / totalWeight);
        for (uint32_t y = 0; y < height; ++y) marginal[y] *= inv;
        marginal[height - 1u] = 1.0f;
    }
    std::memcpy(out.data(), &totalWeight, 8u);
    return storeBytesResult(std::move(out));
}

// =============================================================================
// 4. XPBD/Verlet Spline Cage Physics Solver + Polar Local-Star Handle Rotation
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_physics_step(const WasmPhysicsStepDesc* desc) {
    setLastError("");
    if (!desc || !readableRange(desc, 1u, sizeof(WasmPhysicsStepDesc), alignof(WasmPhysicsStepDesc))) {
        setLastError("Invalid physics step descriptor");
        return 0u;
    }
    const uint32_t vCount = desc->vCount;
    const uint32_t eCount = desc->eCount;
    const uint32_t bendCount = desc->bendCount;
    const uint32_t adjDataCount = desc->adjDataCount;
    const uint32_t colCount = desc->colliderCount;
    if (vCount == 0u || !std::isfinite(desc->dt) || desc->dt <= 0.0 ||
        !std::isfinite(desc->gravity[0]) || !std::isfinite(desc->gravity[1]) || !std::isfinite(desc->gravity[2]) ||
        !std::isfinite(desc->damping) || desc->damping < 0.0 ||
        !std::isfinite(desc->stiffness) || !std::isfinite(desc->bendStiffness) ||
        !std::isfinite(desc->followStiffness) ||
        (desc->hasGroundY != 0u && !std::isfinite(desc->groundY))) {
        setLastError("Invalid physics vertex count or parameters");
        return 0u;
    }

    auto* pos         = reinterpret_cast<double*>(static_cast<uintptr_t>(desc->posPtr));
    auto* prevPos     = reinterpret_cast<double*>(static_cast<uintptr_t>(desc->prevPosPtr));
    auto* vel         = reinterpret_cast<double*>(static_cast<uintptr_t>(desc->velPtr));
    const auto* restP = reinterpret_cast<const double*>(static_cast<uintptr_t>(desc->restPosPtr));
    const auto* targP = reinterpret_cast<const double*>(static_cast<uintptr_t>(desc->targetPosPtr));
    const auto* invM  = reinterpret_cast<const double*>(static_cast<uintptr_t>(desc->invMassPtr));
    const auto* edges = reinterpret_cast<const int32_t*>(static_cast<uintptr_t>(desc->edgesPtr));
    const auto* restL = reinterpret_cast<const double*>(static_cast<uintptr_t>(desc->restEdgeLenPtr));
    const auto* restH = reinterpret_cast<const double*>(static_cast<uintptr_t>(desc->restHandlesPtr));
    const auto* bends = reinterpret_cast<const int32_t*>(static_cast<uintptr_t>(desc->bendPairsPtr));
    const auto* bendL = reinterpret_cast<const double*>(static_cast<uintptr_t>(desc->bendRestLenPtr));
    const auto* adjOff = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(desc->adjOffsetsPtr));
    const auto* adjDat = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(desc->adjDataPtr));
    const auto* stars  = reinterpret_cast<const int32_t*>(static_cast<uintptr_t>(desc->starPairsPtr));
    const auto* cols   = reinterpret_cast<const double*>(static_cast<uintptr_t>(desc->collidersPtr));
    auto* outPos       = reinterpret_cast<float*>(static_cast<uintptr_t>(desc->outPosPtr));
    auto* outHandles   = reinterpret_cast<float*>(static_cast<uintptr_t>(desc->outHandlesPtr));
    auto* outStats     = reinterpret_cast<double*>(static_cast<uintptr_t>(desc->outStatsPtr));

    if (!readableStrideRange(pos, static_cast<uint64_t>(vCount), 3u, sizeof(double), alignof(double)) ||
        !readableStrideRange(prevPos, static_cast<uint64_t>(vCount), 3u, sizeof(double), alignof(double)) ||
        !readableStrideRange(vel, static_cast<uint64_t>(vCount), 3u, sizeof(double), alignof(double)) ||
        !readableStrideRange(restP, static_cast<uint64_t>(vCount), 3u, sizeof(double), alignof(double)) ||
        !readableStrideRange(targP, static_cast<uint64_t>(vCount), 3u, sizeof(double), alignof(double)) ||
        !readableRange(invM, vCount, sizeof(double), alignof(double)) ||
        !readableStrideRange(edges, static_cast<uint64_t>(eCount), 2u, sizeof(int32_t), alignof(int32_t)) ||
        !readableRange(restL, eCount, sizeof(double), alignof(double)) ||
        !readableStrideRange(restH, static_cast<uint64_t>(eCount), 6u, sizeof(double), alignof(double)) ||
        !readableStrideRange(bends, static_cast<uint64_t>(bendCount), 2u, sizeof(int32_t), alignof(int32_t)) ||
        !readableRange(bendL, bendCount, sizeof(double), alignof(double)) ||
        !readableRange(adjOff, static_cast<size_t>(vCount) + 1u, sizeof(uint32_t), alignof(uint32_t)) ||
        !readableRange(adjDat, adjDataCount, sizeof(uint32_t), alignof(uint32_t)) ||
        !readableStrideRange(stars, static_cast<uint64_t>(vCount), 2u, sizeof(int32_t), alignof(int32_t)) ||
        !readableStrideRange(cols, static_cast<uint64_t>(colCount), 8u, sizeof(double), alignof(double)) ||
        !readableStrideRange(outPos, static_cast<uint64_t>(vCount), 3u, sizeof(float), alignof(float)) ||
        !readableStrideRange(outHandles, static_cast<uint64_t>(eCount), 6u, sizeof(float), alignof(float)) ||
        !readableRange(outStats, 2u, sizeof(double), alignof(double))) {
        setLastError("Physics buffer pointer out of range");
        return 0u;
    }

    const int32_t vCountI = static_cast<int32_t>(vCount);
    for (uint32_t e = 0; e < eCount; ++e) {
        if (edges[e * 2u] < 0 || edges[e * 2u] >= vCountI || edges[e * 2u + 1u] < 0 || edges[e * 2u + 1u] >= vCountI) {
            setLastError("Physics edge index out of bounds");
            return 0u;
        }
    }
    for (uint32_t b = 0; b < bendCount; ++b) {
        if (bends[b * 2u] < 0 || bends[b * 2u] >= vCountI || bends[b * 2u + 1u] < 0 || bends[b * 2u + 1u] >= vCountI) {
            setLastError("Physics bend pair index out of bounds");
            return 0u;
        }
    }
    if (adjOff[vCount] > adjDataCount) {
        setLastError("Physics adjacency offsets exceed data");
        return 0u;
    }
    for (uint32_t i = 0; i < adjOff[vCount]; ++i) {
        if (adjDat[i] >= vCount) {
            setLastError("Physics adjacency vertex out of bounds");
            return 0u;
        }
    }

    frame::XpbdStepInputs xpbd{};
    xpbd.vCount             = vCount;
    xpbd.eCount             = eCount;
    xpbd.bendCount          = bendCount;
    xpbd.substeps           = std::max(1u, std::min(32u, desc->substeps));
    xpbd.dt                 = desc->dt;
    xpbd.gravity[0]         = desc->gravity[0];
    xpbd.gravity[1]         = desc->gravity[1];
    xpbd.gravity[2]         = desc->gravity[2];
    xpbd.damping            = desc->damping;
    xpbd.stiffness          = desc->stiffness;
    xpbd.bendStiffness      = desc->bendStiffness;
    xpbd.followStiffness    = desc->followStiffness;
    xpbd.hasGroundY         = (desc->hasGroundY != 0u);
    xpbd.groundY            = desc->groundY;
    xpbd.pos                = pos;
    xpbd.prevPos            = prevPos;
    xpbd.vel                = vel;
    xpbd.restPos            = restP;
    xpbd.targetPos          = targP;
    xpbd.invMass            = invM;
    xpbd.edges              = edges;
    xpbd.restEdgeLen        = restL;
    xpbd.restHandles        = restH;
    xpbd.bendPairs          = bends;
    xpbd.bendRestLen        = bendL;
    xpbd.adjOffsets         = adjOff;
    xpbd.adjData            = adjDat;
    xpbd.starPairs          = stars;
    xpbd.packedColliders    = cols;
    xpbd.colliderCount      = colCount;
    xpbd.outPosF32          = outPos;
    xpbd.outHandlesF32      = outHandles;
    xpbd.outKineticEnergy   = &outStats[0];
    xpbd.outMaxDisplacement = &outStats[1];
    frame::stepSplineXpbdAndHandles(xpbd);
    return 1u;
}

// =============================================================================
// 5. Unified Polygon Modeling Kernels (Soft Selection, Delete, Availability, Loop, Boundary, AddPoint, CloseHole, Bridge, LineCut)
// =============================================================================

namespace {

uint32_t storePolyEditResult(frame::mesh_edit::web_poly::PolyEditOutput&& editOut) {
    auto slot = std::make_unique<PolyEditSlot>();
    slot->out = std::move(editOut);
    WasmPolyEditHeader& h = slot->header;
    h.vertexCount   = slot->out.vertexCount;
    h.triCount      = slot->out.triCount;
    h.flags         = (slot->out.unchanged ? 1u : 0u) |
                      (slot->out.interactiveNoOp ? 2u : 0u) |
                      (slot->out.hasCreatedVertex ? 4u : 0u);
    h.createdVertex = slot->out.createdVertex;
    h.verticesPtr   = slot->out.vertices.empty() ? 0u : ptrToU32(slot->out.vertices.data());
    h.indicesPtr    = slot->out.indices.empty() ? 0u : ptrToU32(slot->out.indices.data());
    h.uvPtr         = slot->out.uv.empty() ? 0u : ptrToU32(slot->out.uv.data());
    h.sourceFacesPtr = slot->out.sourceFaces.empty() ? 0u : ptrToU32(slot->out.sourceFaces.data());
    const uint32_t handle = gNextAccelHandle++;
    gPolyEdits.emplace(handle, std::move(slot));
    return handle;
}

} // namespace

FRAME_WASM_EXPORT const WasmPolyEditHeader* frame_wasm_poly_edit_header(uint32_t handle) {
    auto it = gPolyEdits.find(handle);
    return it != gPolyEdits.end() ? &it->second->header : nullptr;
}

FRAME_WASM_EXPORT void frame_wasm_poly_edit_free(uint32_t handle) {
    gPolyEdits.erase(handle);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_soft_selection_weights(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount,
    const uint32_t* seedsPtr, uint32_t seedCount,
    double radius, const double* mat16Ptr) {
    setLastError("");
    if (!readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, idxCount, sizeof(uint32_t), alignof(uint32_t)) ||
        !readableRange(seedsPtr, seedCount, sizeof(uint32_t), alignof(uint32_t)) ||
        (mat16Ptr && !readableRange(mat16Ptr, 16u, sizeof(double), alignof(double)))) {
        setLastError("Soft Selection input buffer out of bounds");
        return 0u;
    }
    std::vector<float> weights;
    std::string err;
    if (!frame::mesh_edit::web_poly::softSelectionWeights(
            posPtr, vertCount, idxPtr, idxCount, seedsPtr, seedCount, radius, mat16Ptr, weights, err)) {
        setLastError(std::move(err));
        return 0u;
    }
    std::vector<uint8_t> out(static_cast<size_t>(vertCount) * sizeof(float));
    if (!weights.empty()) {
        std::memcpy(out.data(), weights.data(), out.size());
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_mesh_delete(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount,
    const float* uvPtr, uint32_t uvFloatCount,
    uint32_t mode, const uint32_t* removeIdsPtr, uint32_t removeCount) {
    setLastError("");
    const uint32_t triCount = idxCount / 3u;
    const bool hasUv = uvPtr != nullptr && uvFloatCount >= static_cast<size_t>(triCount) * 6u;
    const size_t removeWordCount = (mode == 1u) ? static_cast<size_t>(removeCount) * 2u : static_cast<size_t>(removeCount);
    if (!readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, idxCount, sizeof(uint32_t), alignof(uint32_t)) ||
        (hasUv && !readableStrideRange(uvPtr, static_cast<uint64_t>(triCount), 6u, sizeof(float), alignof(float))) ||
        !readableRange(removeIdsPtr, removeWordCount, sizeof(uint32_t), alignof(uint32_t))) {
        setLastError("Invalid mesh delete input buffers");
        return 0u;
    }
    frame::mesh_edit::web_poly::PolyEditOutput editOut;
    std::string err;
    if (!frame::mesh_edit::web_poly::deleteComponents(
            posPtr, vertCount, idxPtr, idxCount, hasUv ? uvPtr : nullptr, uvFloatCount,
            mode, removeIdsPtr, removeCount, editOut, err)) {
        setLastError(std::move(err));
        return 0u;
    }
    auto slot = std::make_unique<DeleteSlot>();
    slot->vertices    = std::move(editOut.vertices);
    slot->indices     = std::move(editOut.indices);
    slot->uv          = std::move(editOut.uv);
    slot->sourceFaces = std::move(editOut.sourceFaces);
    WasmDeleteResultHeader& h = slot->header;
    h.vertexCount    = editOut.vertexCount;
    h.triCount       = editOut.triCount;
    h.unchanged      = editOut.unchanged ? 1u : 0u;
    h.verticesPtr    = slot->vertices.empty() ? 0u : ptrToU32(slot->vertices.data());
    h.indicesPtr     = slot->indices.empty() ? 0u : ptrToU32(slot->indices.data());
    h.uvPtr          = slot->uv.empty() ? 0u : ptrToU32(slot->uv.data());
    h.sourceFacesPtr = slot->sourceFaces.empty() ? 0u : ptrToU32(slot->sourceFaces.data());
    const uint32_t handle = gNextAccelHandle++;
    gDeletes.emplace(handle, std::move(slot));
    return handle;
}

FRAME_WASM_EXPORT const WasmDeleteResultHeader* frame_wasm_mesh_delete_header(uint32_t handle) {
    auto it = gDeletes.find(handle);
    return it != gDeletes.end() ? &it->second->header : nullptr;
}

FRAME_WASM_EXPORT void frame_wasm_mesh_delete_free(uint32_t handle) {
    gDeletes.erase(handle);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_poly_availability(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount) {
    setLastError("");
    if (!readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, idxCount, sizeof(uint32_t), alignof(uint32_t))) {
        setLastError("Invalid polygon availability buffers");
        return 0u;
    }
    bool canClose = false, canBridge = false;
    std::string err;
    if (!frame::mesh_edit::web_poly::availability(posPtr, vertCount, idxPtr, idxCount, canClose, canBridge, err)) {
        setLastError(std::move(err));
        return 0u;
    }
    return 1u | (canClose ? 2u : 0u) | (canBridge ? 4u : 0u);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_poly_loop_or_boundary(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount,
    uint32_t isLoop, uint32_t targetKind, uint32_t targetA, uint32_t targetB) {
    setLastError("");
    if (!readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, idxCount, sizeof(uint32_t), alignof(uint32_t))) {
        setLastError("Invalid polygon topology buffers");
        return 0u;
    }
    frame::mesh_edit::web_poly::LoopOrBoundaryOutput res;
    std::string err;
    if (!frame::mesh_edit::web_poly::loopOrBoundary(
            posPtr, vertCount, idxPtr, idxCount, isLoop != 0u, targetKind, targetA, targetB, res, err)) {
        setLastError(std::move(err));
        return 0u;
    }
    const uint32_t count = static_cast<uint32_t>(res.vertices.size());
    std::vector<uint8_t> out((2u + static_cast<size_t>(count)) * sizeof(uint32_t));
    uint32_t* dst = reinterpret_cast<uint32_t*>(out.data());
    dst[0] = (res.found ? 1u : 0u) | (res.closed ? 2u : 0u);
    dst[1] = count;
    if (count > 0u) {
        std::memcpy(dst + 2u, res.vertices.data(), static_cast<size_t>(count) * sizeof(uint32_t));
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_poly_add_point(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount,
    const float* uvPtr, uint32_t uvFloatCount,
    uint32_t isEdge, uint32_t targetA, uint32_t targetB,
    double param0, double param1, double param2) {
    setLastError("");
    const uint32_t triCount = idxCount / 3u;
    const bool hasUv = uvPtr != nullptr && uvFloatCount >= static_cast<size_t>(triCount) * 6u;
    if (!readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, idxCount, sizeof(uint32_t), alignof(uint32_t)) ||
        (hasUv && !readableStrideRange(uvPtr, static_cast<uint64_t>(triCount), 6u, sizeof(float), alignof(float)))) {
        setLastError("Invalid polygon addPoint buffers");
        return 0u;
    }
    frame::mesh_edit::web_poly::PolyEditOutput editOut;
    std::string err;
    if (!frame::mesh_edit::web_poly::addPoint(
            posPtr, vertCount, idxPtr, idxCount, hasUv ? uvPtr : nullptr, uvFloatCount,
            isEdge != 0u, targetA, targetB, param0, param1, param2, editOut, err)) {
        setLastError(std::move(err));
        return 0u;
    }
    return storePolyEditResult(std::move(editOut));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_poly_close_hole(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount,
    const float* uvPtr, uint32_t uvFloatCount,
    uint32_t flags, uint32_t targetA, uint32_t targetB,
    const uint32_t* selEdgesPtr, uint32_t selEdgePairCount,
    const uint32_t* selVertsPtr, uint32_t selVertCount,
    const uint32_t* selFacesPtr, uint32_t selFaceCount) {
    setLastError("");
    const uint32_t triCount = idxCount / 3u;
    const bool hasUv = uvPtr != nullptr && uvFloatCount >= static_cast<size_t>(triCount) * 6u;
    if (!readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, idxCount, sizeof(uint32_t), alignof(uint32_t)) ||
        (hasUv && !readableStrideRange(uvPtr, static_cast<uint64_t>(triCount), 6u, sizeof(float), alignof(float))) ||
        (selEdgePairCount > 0u && !readableStrideRange(selEdgesPtr, static_cast<uint64_t>(selEdgePairCount), 2u, sizeof(uint32_t), alignof(uint32_t))) ||
        (selVertCount > 0u && !readableRange(selVertsPtr, selVertCount, sizeof(uint32_t), alignof(uint32_t))) ||
        (selFaceCount > 0u && !readableRange(selFacesPtr, selFaceCount, sizeof(uint32_t), alignof(uint32_t)))) {
        setLastError("Invalid polygon closeHole buffers");
        return 0u;
    }
    frame::mesh_edit::web_poly::PolyEditOutput editOut;
    std::string err;
    if (!frame::mesh_edit::web_poly::closeHole(
            posPtr, vertCount, idxPtr, idxCount, hasUv ? uvPtr : nullptr, uvFloatCount,
            flags, targetA, targetB,
            selEdgesPtr, selEdgePairCount, selVertsPtr, selVertCount, selFacesPtr, selFaceCount,
            editOut, err)) {
        setLastError(std::move(err));
        return 0u;
    }
    return storePolyEditResult(std::move(editOut));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_poly_bridge(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount,
    const float* uvPtr, uint32_t uvFloatCount,
    const uint32_t* edgesPtr, uint32_t edgePairCount, uint32_t hasExplicitEdges) {
    setLastError("");
    const uint32_t triCount = idxCount / 3u;
    const bool hasUv = uvPtr != nullptr && uvFloatCount >= static_cast<size_t>(triCount) * 6u;
    if (!readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, idxCount, sizeof(uint32_t), alignof(uint32_t)) ||
        (hasUv && !readableStrideRange(uvPtr, static_cast<uint64_t>(triCount), 6u, sizeof(float), alignof(float))) ||
        (edgePairCount > 0u && !readableStrideRange(edgesPtr, static_cast<uint64_t>(edgePairCount), 2u, sizeof(uint32_t), alignof(uint32_t)))) {
        setLastError("Invalid polygon bridge buffers");
        return 0u;
    }
    frame::mesh_edit::web_poly::PolyEditOutput editOut;
    std::string err;
    if (!frame::mesh_edit::web_poly::bridge(
            posPtr, vertCount, idxPtr, idxCount, hasUv ? uvPtr : nullptr, uvFloatCount,
            edgesPtr, edgePairCount, hasExplicitEdges != 0u, editOut, err)) {
        setLastError(std::move(err));
        return 0u;
    }
    return storePolyEditResult(std::move(editOut));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_poly_line_cut(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount,
    const float* uvPtr, uint32_t uvFloatCount,
    uint32_t flags,
    const double* projOrScreenPtr, uint32_t screenFloatCount,
    const double* linePtr, uint32_t linePointCount,
    const double* visRunsPtr, uint32_t visRunCount,
    const uint32_t* cutFacesPtr, uint32_t cutFaceCount,
    const uint32_t* cutEdgesPtr, uint32_t cutEdgePairCount) {
    setLastError("");
    const uint32_t triCount = idxCount / 3u;
    const bool hasUv = uvPtr != nullptr && uvFloatCount >= static_cast<size_t>(triCount) * 6u;
    const bool hasProj = (flags & 1u) != 0u;
    const bool hasVis  = (flags & 2u) != 0u;
    const size_t projOrScreenDoubles = hasProj ? 22u : static_cast<size_t>(screenFloatCount);
    if (!readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, idxCount, sizeof(uint32_t), alignof(uint32_t)) ||
        (hasUv && !readableStrideRange(uvPtr, static_cast<uint64_t>(triCount), 6u, sizeof(float), alignof(float))) ||
        (projOrScreenDoubles > 0u && !readableRange(projOrScreenPtr, projOrScreenDoubles, sizeof(double), alignof(double))) ||
        (linePointCount > 0u && !readableStrideRange(linePtr, static_cast<uint64_t>(linePointCount), 2u, sizeof(double), alignof(double))) ||
        (visRunCount > 0u && !readableStrideRange(visRunsPtr, static_cast<uint64_t>(visRunCount), 9u, sizeof(double), alignof(double))) ||
        (cutFaceCount > 0u && !readableRange(cutFacesPtr, cutFaceCount, sizeof(uint32_t), alignof(uint32_t))) ||
        (cutEdgePairCount > 0u && !readableStrideRange(cutEdgesPtr, static_cast<uint64_t>(cutEdgePairCount), 2u, sizeof(uint32_t), alignof(uint32_t)))) {
        setLastError("Invalid polygon lineCut buffers");
        return 0u;
    }

    frame::mesh_edit::web_poly::ProjectionParams projParams{};
    if (hasProj && projOrScreenPtr != nullptr) {
        std::memcpy(projParams.matrix, projOrScreenPtr, 12u * sizeof(double));
        std::memcpy(projParams.rect, projOrScreenPtr + 12u, 4u * sizeof(double));
        std::memcpy(projParams.offset, projOrScreenPtr + 16u, 3u * sizeof(double));
        projParams.orthographic = (projOrScreenPtr[19] != 0.0);
        projParams.zoom = projOrScreenPtr[20];
        projParams.focal = projOrScreenPtr[21];
    }

    std::vector<frame::mesh_edit::web_poly::VisibleLineRun> visRuns;
    if (hasVis && visRunCount > 0u && visRunsPtr != nullptr) {
        visRuns.resize(visRunCount);
        for (uint32_t i = 0; i < visRunCount; ++i) {
            const double* r = visRunsPtr + static_cast<size_t>(i) * 9u;
            visRuns[i] = {
                static_cast<uint32_t>(r[0]),
                static_cast<uint32_t>(r[1]),
                r[2], r[3], r[4], r[5], r[6], r[7], r[8]
            };
        }
    }

    frame::mesh_edit::web_poly::PolyEditOutput editOut;
    std::string err;
    if (!frame::mesh_edit::web_poly::lineCut(
            posPtr, vertCount, idxPtr, idxCount, hasUv ? uvPtr : nullptr, uvFloatCount,
            hasProj ? &projParams : nullptr,
            hasProj ? nullptr : projOrScreenPtr, screenFloatCount,
            linePtr, linePointCount,
            hasVis, visRuns.empty() ? nullptr : visRuns.data(), visRunCount,
            cutFacesPtr, cutFaceCount, cutEdgesPtr, cutEdgePairCount,
            editOut, err)) {
        setLastError(std::move(err));
        return 0u;
    }
    return storePolyEditResult(std::move(editOut));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_poly_extrude_faces(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount,
    const float* uvPtr, uint32_t uvFloatCount,
    const uint32_t* facesPtr, uint32_t faceCount,
    double distance, uint32_t hasCustomOffset, const double* customOffset3Ptr) {
    setLastError("");
    const uint32_t triCount = idxCount / 3u;
    const bool hasUv = uvPtr != nullptr && uvFloatCount >= static_cast<size_t>(triCount) * 6u;
    if (!readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, idxCount, sizeof(uint32_t), alignof(uint32_t)) ||
        (hasUv && !readableStrideRange(uvPtr, static_cast<uint64_t>(triCount), 6u, sizeof(float), alignof(float))) ||
        (faceCount > 0u && !readableRange(facesPtr, faceCount, sizeof(uint32_t), alignof(uint32_t))) ||
        (hasCustomOffset && !readableRange(customOffset3Ptr, 3u, sizeof(double), alignof(double)))) {
        setLastError("Invalid polygon extrudeFaces buffers");
        return 0u;
    }
    frame::mesh_edit::web_poly::PolyEditOutput editOut;
    std::string err;
    if (!frame::mesh_edit::web_poly::extrudeFaces(
            posPtr, vertCount, idxPtr, idxCount, hasUv ? uvPtr : nullptr, uvFloatCount,
            facesPtr, faceCount, distance, hasCustomOffset ? customOffset3Ptr : nullptr,
            editOut, err)) {
        setLastError(std::move(err));
        return 0u;
    }
    return storePolyEditResult(std::move(editOut));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_poly_extrude_edges(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount,
    const float* uvPtr, uint32_t uvFloatCount,
    const uint32_t* edgesPtr, uint32_t edgePairCount,
    const double* offset3Ptr,
    uint32_t* outFrontierBytesHandle) {
    setLastError("");
    if (outFrontierBytesHandle) {
        if (!readableRange(outFrontierBytesHandle, 1u, sizeof(uint32_t), alignof(uint32_t))) {
            setLastError("Invalid extrudeEdges output handle pointer");
            return 0u;
        }
        *outFrontierBytesHandle = 0u;
    }
    const uint32_t triCount = idxCount / 3u;
    const bool hasUv = uvPtr != nullptr && uvFloatCount >= static_cast<size_t>(triCount) * 6u;
    if (!readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, idxCount, sizeof(uint32_t), alignof(uint32_t)) ||
        (hasUv && !readableStrideRange(uvPtr, static_cast<uint64_t>(triCount), 6u, sizeof(float), alignof(float))) ||
        (edgePairCount > 0u && !readableStrideRange(edgesPtr, static_cast<uint64_t>(edgePairCount), 2u, sizeof(uint32_t), alignof(uint32_t))) ||
        (offset3Ptr && !readableRange(offset3Ptr, 3u, sizeof(double), alignof(double)))) {
        setLastError("Invalid polygon extrudeEdges buffers");
        return 0u;
    }
    frame::mesh_edit::web_poly::PolyEditOutput editOut;
    std::vector<uint32_t> frontier;
    std::string err;
    if (!frame::mesh_edit::web_poly::extrudeEdges(
            posPtr, vertCount, idxPtr, idxCount, hasUv ? uvPtr : nullptr, uvFloatCount,
            edgesPtr, edgePairCount, offset3Ptr, editOut, &frontier, err)) {
        setLastError(std::move(err));
        return 0u;
    }
    if (outFrontierBytesHandle && !frontier.empty()) {
        std::vector<uint8_t> bytes(frontier.size() * sizeof(uint32_t));
        std::memcpy(bytes.data(), frontier.data(), bytes.size());
        *outFrontierBytesHandle = storeBytesResult(std::move(bytes));
    }
    return storePolyEditResult(std::move(editOut));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_poly_duplicate_faces(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount,
    const float* uvPtr, uint32_t uvFloatCount,
    const uint32_t* facesPtr, uint32_t faceCount) {
    setLastError("");
    const uint32_t triCount = idxCount / 3u;
    const bool hasUv = uvPtr != nullptr && uvFloatCount >= static_cast<size_t>(triCount) * 6u;
    if (!readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, idxCount, sizeof(uint32_t), alignof(uint32_t)) ||
        (hasUv && !readableStrideRange(uvPtr, static_cast<uint64_t>(triCount), 6u, sizeof(float), alignof(float))) ||
        (faceCount > 0u && !readableRange(facesPtr, faceCount, sizeof(uint32_t), alignof(uint32_t)))) {
        setLastError("Invalid polygon duplicateFaces buffers");
        return 0u;
    }
    frame::mesh_edit::web_poly::PolyEditOutput editOut;
    std::string err;
    if (!frame::mesh_edit::web_poly::duplicateFaces(
            posPtr, vertCount, idxPtr, idxCount, hasUv ? uvPtr : nullptr, uvFloatCount,
            facesPtr, faceCount, editOut, nullptr, err)) {
        setLastError(std::move(err));
        return 0u;
    }
    return storePolyEditResult(std::move(editOut));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_poly_auto_weld(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount,
    const float* uvPtr, uint32_t uvFloatCount,
    uint32_t movedVertex, double weldToleranceLocal) {
    setLastError("");
    const uint32_t triCount = idxCount / 3u;
    const bool hasUv = uvPtr != nullptr && uvFloatCount >= static_cast<size_t>(triCount) * 6u;
    if (!readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, idxCount, sizeof(uint32_t), alignof(uint32_t)) ||
        (hasUv && !readableStrideRange(uvPtr, static_cast<uint64_t>(triCount), 6u, sizeof(float), alignof(float)))) {
        setLastError("Invalid polygon autoWeld buffers");
        return 0u;
    }
    frame::mesh_edit::web_poly::PolyEditOutput editOut;
    std::string err;
    if (!frame::mesh_edit::web_poly::autoWeldSingleVertex(
            posPtr, vertCount, idxPtr, idxCount, hasUv ? uvPtr : nullptr, uvFloatCount,
            movedVertex, weldToleranceLocal, editOut, err)) {
        setLastError(std::move(err));
        return 0u;
    }
    return storePolyEditResult(std::move(editOut));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_poly_connect(
    const uint32_t* partDescsU32, uint32_t partCount,
    uint32_t* outMetaBytesHandle) {
    setLastError("");
    if (outMetaBytesHandle) {
        if (!readableRange(outMetaBytesHandle, 1u, sizeof(uint32_t), alignof(uint32_t))) {
            setLastError("Invalid connect output handle pointer");
            return 0u;
        }
        *outMetaBytesHandle = 0u;
    }
    // Each part descriptor is 14 uint32 words (56 bytes):
    // [0] posPtr, [1] vertCount, [2] idxPtr, [3] idxCount,
    // [4] uvPtr, [5] uvFloatCount, [6] matIdsPtr, [7] matIdCount, [8] baseMaterialId,
    // [9] edgeFlagsPtr, [10] edgeFlagCount, [11] cellIdsPtr, [12] cellIdCount, [13] relMatrixPtr
    if (partCount == 0u || !readableStrideRange(partDescsU32, static_cast<uint64_t>(partCount), 14u, sizeof(uint32_t), alignof(uint32_t))) {
        setLastError("Invalid polygon connect descriptors");
        return 0u;
    }
    std::vector<frame::mesh_edit::web_poly::ConnectPartInput> parts;
    parts.reserve(partCount);
    for (uint32_t i = 0; i < partCount; ++i) {
        const uint32_t* d = partDescsU32 + static_cast<size_t>(i) * 14u;
        const auto* posPtr = reinterpret_cast<const float*>(static_cast<uintptr_t>(d[0]));
        const uint32_t vc  = d[1];
        const auto* idxPtr = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(d[2]));
        const uint32_t ic  = d[3];
        const auto* uvPtr  = reinterpret_cast<const float*>(static_cast<uintptr_t>(d[4]));
        const uint32_t uvc = d[5];
        const auto* matPtr = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(d[6]));
        const uint32_t mc  = d[7];
        const uint32_t baseMat = d[8];
        const auto* efPtr  = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(d[9]));
        const uint32_t efc = d[10];
        const auto* ciPtr  = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(d[11]));
        const uint32_t cic = d[12];
        const auto* mxPtr  = reinterpret_cast<const double*>(static_cast<uintptr_t>(d[13]));
        if ((vc > 0u && !readableStrideRange(posPtr, static_cast<uint64_t>(vc), 3u, sizeof(float), alignof(float))) ||
            (ic > 0u && !readableRange(idxPtr, ic, sizeof(uint32_t), alignof(uint32_t))) ||
            (uvPtr && uvc > 0u && !readableRange(uvPtr, uvc, sizeof(float), alignof(float))) ||
            (matPtr && mc > 0u && !readableRange(matPtr, mc, sizeof(uint32_t), alignof(uint32_t))) ||
            (efPtr && efc > 0u && !readableRange(efPtr, efc, sizeof(uint8_t), alignof(uint8_t))) ||
            (ciPtr && cic > 0u && !readableRange(ciPtr, cic, sizeof(uint32_t), alignof(uint32_t))) ||
            (mxPtr && !readableRange(mxPtr, 16u, sizeof(double), alignof(double)))) {
            setLastError("Invalid polygon connect part buffer");
            return 0u;
        }
        frame::mesh_edit::web_poly::ConnectPartInput pi{};
        pi.posPtr = posPtr;
        pi.vertCount = vc;
        pi.idxPtr = idxPtr;
        pi.idxCount = ic;
        pi.uvPtr = uvPtr;
        pi.uvFloatCount = uvc;
        pi.matIdsPtr = matPtr;
        pi.matIdCount = mc;
        pi.baseMaterialId = baseMat;
        pi.edgeFlagsPtr = efPtr;
        pi.edgeFlagCount = efc;
        pi.cellIdsPtr = ciPtr;
        pi.cellIdCount = cic;
        pi.relMatrix16 = mxPtr;
        parts.push_back(pi);
    }
    frame::mesh_edit::web_poly::ConnectOutput conn{};
    std::string err;
    if (!frame::mesh_edit::web_poly::connectMeshes(parts, conn, err)) {
        setLastError(std::move(err));
        return 0u;
    }
    if (outMetaBytesHandle) {
        // Pack metadata: [flags, paletteLen, triMatLen, triEdgeLen, triCellLen] + arrays
        const uint32_t flags = (conn.hasAnyUv ? 1u : 0u) | (conn.hasMultiMat ? 2u : 0u) |
                               (conn.hasAnyEdgeFlags ? 4u : 0u) | (conn.hasAnyCellIds ? 8u : 0u);
        const uint32_t palN  = static_cast<uint32_t>(conn.materialPalette.size());
        const uint32_t tmN   = static_cast<uint32_t>(conn.triMaterialIds.size());
        const uint32_t teN   = static_cast<uint32_t>(conn.triEdgeFlags.size());
        const uint32_t tcN   = static_cast<uint32_t>(conn.triCellIds.size());
        const size_t tmBytes = static_cast<size_t>(tmN) * sizeof(uint16_t);
        const size_t tmPad   = (4u - (tmBytes & 3u)) & 3u;
        const size_t tePad   = (4u - (static_cast<size_t>(teN) & 3u)) & 3u;
        const size_t totalBytes = 20u + static_cast<size_t>(palN) * 4u + tmBytes + tmPad +
                                  static_cast<size_t>(teN) + tePad + static_cast<size_t>(tcN) * 4u;
        std::vector<uint8_t> meta(totalBytes, 0u);
        uint32_t hdr[5] = {flags, palN, tmN, teN, tcN};
        size_t off = 0u;
        std::memcpy(meta.data() + off, hdr, sizeof(hdr)); off += sizeof(hdr);
        if (palN) { std::memcpy(meta.data() + off, conn.materialPalette.data(), static_cast<size_t>(palN) * 4u); off += static_cast<size_t>(palN) * 4u; }
        if (tmN)  { std::memcpy(meta.data() + off, conn.triMaterialIds.data(), tmBytes); off += tmBytes + tmPad; }
        if (teN)  { std::memcpy(meta.data() + off, conn.triEdgeFlags.data(), teN); off += static_cast<size_t>(teN) + tePad; }
        if (tcN)  { std::memcpy(meta.data() + off, conn.triCellIds.data(), static_cast<size_t>(tcN) * 4u); }
        *outMetaBytesHandle = storeBytesResult(std::move(meta));
    }
    return storePolyEditResult(std::move(conn.mesh));
}

FRAME_WASM_EXPORT float frame_wasm_poly_crease_cos(double creaseAngleDeg) {
    return frame::polygonCreaseCos(creaseAngleDeg);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_poly_crease_normals(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount,
    double creaseAngleDeg) {
    setLastError("");
    const uint32_t triCount = idxCount / 3u;
    if (!readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, idxCount, sizeof(uint32_t), alignof(uint32_t))) {
        setLastError("Invalid crease normals input buffers");
        return 0u;
    }
    frame::CanonicalMesh mesh{};
    mesh.positions.resize(vertCount);
    for (uint32_t i = 0; i < vertCount; ++i) {
        mesh.positions[i] = {posPtr[static_cast<size_t>(i) * 3u], posPtr[static_cast<size_t>(i) * 3u + 1u], posPtr[static_cast<size_t>(i) * 3u + 2u]};
    }
    mesh.indices.assign(idxPtr, idxPtr + static_cast<size_t>(triCount) * 3u);
    mesh.creaseAngleDeg = creaseAngleDeg;
    mesh.computeCreaseNormals({});
    // Pack: [outVertCount, outTriCount] + positions (f32*3*V) + normals (f32*3*V) + indices (u32*3*T)
    const uint32_t outV = static_cast<uint32_t>(mesh.positions.size());
    const uint32_t outT = static_cast<uint32_t>(mesh.indices.size() / 3u);
    const size_t totalBytes = 8u + static_cast<size_t>(outV) * 24u + static_cast<size_t>(outT) * 12u;
    std::vector<uint8_t> out(totalBytes, 0u);
    uint32_t hdr[2] = {outV, outT};
    size_t off = 0u;
    std::memcpy(out.data() + off, hdr, 8u); off += 8u;
    for (uint32_t i = 0; i < outV; ++i) {
        const float p[3] = {mesh.positions[i].x, mesh.positions[i].y, mesh.positions[i].z};
        std::memcpy(out.data() + off, p, 12u); off += 12u;
    }
    for (uint32_t i = 0; i < outV; ++i) {
        const auto n = (i < mesh.normals.size()) ? mesh.normals[i] : frame::Vec3f{0.0f, 1.0f, 0.0f};
        const float nv[3] = {n.x, n.y, n.z};
        std::memcpy(out.data() + off, nv, 12u); off += 12u;
    }
    if (outT > 0u) {
        std::memcpy(out.data() + off, mesh.indices.data(), static_cast<size_t>(outT) * 12u);
    }
    return storeBytesResult(std::move(out));
}

// =============================================================================
// 6. Surface Cloner CDF Area Weighting & LCG Triangle Sampling
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_cloner_path_indices(
    double length, double step, double offset, uint32_t closed, double* out) {
    if (!out || !readableRange(out, 2, sizeof(double), alignof(double))) return 0;
    const auto range = frame::clonerPathIndices(length, step, offset, closed != 0);
    if (!range) return 0;
    out[0] = static_cast<double>(range->first);
    out[1] = static_cast<double>(range->second);
    return 1;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_cloner_path_create(
    const double* pointsPtr, uint32_t totalPointFloats,
    const uint32_t* countsPtr, const uint32_t* closedPtr, uint32_t seqCount,
    const double* relativeMat16Ptr, double step, double offset, uint32_t tangent,
    double* outCountPtr) {
    setLastError("");
    if (!outCountPtr || !readableRange(outCountPtr, 1u, sizeof(double), alignof(double)) ||
        !relativeMat16Ptr || !readableRange(relativeMat16Ptr, 16u, sizeof(double), alignof(double)) ||
        !readableRange(pointsPtr, totalPointFloats, sizeof(double), alignof(double)) ||
        !readableRange(countsPtr, seqCount, sizeof(uint32_t), alignof(uint32_t)) ||
        !readableRange(closedPtr, seqCount, sizeof(uint32_t), alignof(uint32_t)) ||
        (totalPointFloats % 3u) != 0u) {
        setLastError("Invalid Cloner spline path input range");
        return 0u;
    }
    frame::Mat4d rel{};
    for (unsigned k = 0; k < 16u; ++k) {
        if (!std::isfinite(relativeMat16Ptr[k])) {
            setLastError("Invalid Cloner spline relative matrix");
            return 0u;
        }
        rel.m[k] = relativeMat16Ptr[k];
    }
    auto plan = std::make_unique<frame::ClonerPathPlan>();
    const char* err = nullptr;
    if (!plan->reset(step, offset, tangent != 0u, 1.0, &err)) {
        setLastError(err ? err : "Cloner spline Step must be finite and positive and Offset finite");
        return 0u;
    }
    uint64_t floatOffset = 0u;
    for (uint32_t s = 0u; s < seqCount; ++s) {
        const uint32_t cnt = countsPtr[s];
        const uint64_t needed = static_cast<uint64_t>(cnt) * 3u;
        if (needed > totalPointFloats - floatOffset) {
            setLastError("Cloner spline polyline point count exceeds input buffer");
            return 0u;
        }
        if (cnt >= 2u && !plan->addPolyline(pointsPtr + floatOffset, cnt, rel, closedPtr[s] != 0u, &err)) {
            setLastError(err ? err : "Cloner spline placement path is invalid");
            return 0u;
        }
        floatOffset += needed;
    }
    if (plan->totalPlacements() > UINT32_MAX) {
        setLastError("Cloner placements exceed the JavaScript array length");
        return 0u;
    }
    *outCountPtr = static_cast<double>(plan->totalPlacements());
    const uint32_t id = gNextAccelHandle++;
    gClonerPaths.emplace(id, std::move(plan));
    return id;
}

FRAME_WASM_EXPORT void frame_wasm_cloner_path_destroy(uint32_t handle) {
    gClonerPaths.erase(handle);
}

// A bounded in-place batch. Mode 3 supplies full surface frames. Mode 4
// supplies spline segment endpoints, cumulative lengths and a sample distance.
// Mode 5 supplies local surface samples + target/cloner matrices. Mode 6 reads
// directly from a cached ClonerPathPlan handle.
FRAME_WASM_EXPORT uint32_t frame_wasm_cloner_placements(
    const double* settings, uint32_t total, uint32_t first, uint32_t stride,
    uint32_t count, double* frames) {
    setLastError("");
    if (!count || !stride || uint64_t(first) + uint64_t(count - 1) * stride >= total ||
        !readableRange(settings, 20, sizeof(double), alignof(double)) || !settings ||
        !readableStrideRange(frames, static_cast<uint64_t>(count), 16u, sizeof(double), alignof(double)) || !frames) {
        setLastError("Invalid Cloner placement range");
        return 0;
    }
    // mode, grid[3], spacing[3], radius, angle, position[3], rotation[3],
    // scale[3], uniform, seed
    for (unsigned k = 0; k < 20; ++k) {
        if (!std::isfinite(settings[k]) || ((k < 4 || k >= 18) &&
            (settings[k] < 0 || settings[k] > UINT32_MAX || settings[k] != std::floor(settings[k])))) {
            setLastError("Invalid Cloner parameters");
            return 0;
        }
    }
    const bool path = settings[0] == 4;
    const bool surfSample = settings[0] == 5;
    const bool pathPlanMode = settings[0] == 6;
    if ((settings[0] != 0 && settings[0] != 2 && settings[0] != 3 && !path && !surfSample && !pathPlanMode) || settings[18] > 1 ||
        (path && settings[1] > 1) ||
        (settings[0] == 0 && (settings[1] * settings[2] * settings[3] != total))) {
        setLastError("Invalid Cloner distribution");
        return 0;
    }
    const frame::ClonerPathPlan* cachedPath = nullptr;
    if (pathPlanMode) {
        const auto it = gClonerPaths.find(static_cast<uint32_t>(settings[1]));
        if (it == gClonerPaths.end() || !it->second || it->second->totalPlacements() != total) {
            setLastError("Invalid Cloner spline path handle");
            return 0;
        }
        cachedPath = it->second.get();
    }
    frame::Mat4d targetWorld{}, invTargetWorld{}, invClonerWorld{};
    if (surfSample) {
        if (!readableRange(settings, 52, sizeof(double), alignof(double))) {
            setLastError("Invalid Cloner surface transform range");
            return 0;
        }
        for (unsigned k = 20; k < 52; ++k) {
            if (!std::isfinite(settings[k])) {
                setLastError("Invalid Cloner surface transform");
                return 0;
            }
        }
        std::memcpy(targetWorld.m, settings + 20, sizeof(targetWorld.m));
        frame::Mat4d clonerWorld{};
        std::memcpy(clonerWorld.m, settings + 36, sizeof(clonerWorld.m));
        invTargetWorld = frame::Mat4d::inverseAffine(targetWorld);
        invClonerWorld = frame::Mat4d::inverseAffine(clonerWorld);
    }
    frame::ClonerParams p;
    p.mode = (path || surfSample || pathPlanMode) ? frame::ClonerMode::Surface : static_cast<frame::ClonerMode>(settings[0]);
    p.countX = static_cast<uint32_t>(settings[1]);
    p.countY = static_cast<uint32_t>(settings[2]);
    p.countZ = static_cast<uint32_t>(settings[3]);
    const auto vec = [&](unsigned k) { return frame::Vec3d{settings[k], settings[k+1], settings[k+2]}; };
    p.spacing = vec(4);
    p.radius = settings[7];
    p.endAngleDeg = settings[8];
    p.randomPos = vec(9);
    p.randomAngleDeg = vec(12);
    p.randomScale = vec(15);
    p.uniformScale = settings[18] != 0;
    p.seed = static_cast<uint32_t>(settings[19]);
    frame::ClonerPlacements plan(p, total, first, stride);
    const bool sampled = p.mode == frame::ClonerMode::Surface;
    for (uint32_t i = 0; i < count; ++i, frames += 16) {
        frame::Mat4d sample;
        if (pathPlanMode) {
            sample = cachedPath->sampleFrame(static_cast<uint64_t>(first) + static_cast<uint64_t>(i) * stride);
        } else if (surfSample) {
            sample = frame::surfaceSampleToClonerFrame(
                targetWorld, invTargetWorld, invClonerWorld,
                {frames[0], frames[1], frames[2]},
                {frames[3], frames[4], frames[5]});
        } else if (path) {
            sample = frame::clonerPathFrame({frames[0], frames[1], frames[2]}, {frames[3], frames[4], frames[5]},
                frames[6], frames[7], frames[8], settings[1] != 0);
        } else if (sampled) std::memcpy(sample.m, frames, sizeof(sample.m));
        const auto frame = plan.next(sampled ? &sample : nullptr);
        std::memcpy(frames, frame.m, sizeof(frame.m));
    }
    return 1;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_surface_sample_areas(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount,
    const double* cols9Ptr) {
    setLastError("");
    const uint32_t triCount = idxCount / 3u;
    if (vertCount == 0u || triCount == 0u || !cols9Ptr ||
        !readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, sizeof(float), alignof(float)) ||
        !readableStrideRange(idxPtr, static_cast<uint64_t>(triCount), 3u, sizeof(uint32_t), alignof(uint32_t)) ||
        !readableRange(cols9Ptr, 9u, sizeof(double), alignof(double))) {
        setLastError("Object Cloner needs a nondegenerate surface");
        return 0u;
    }

    std::vector<uint8_t> out(sizeof(double) * (static_cast<size_t>(triCount) + 1u));
    double* dst = reinterpret_cast<double*>(out.data());
    double total = 0.0;
    const char* err = nullptr;
    if (!frame::computeSurfaceSampleAreas(posPtr, vertCount, idxPtr, triCount, cols9Ptr, total, dst + 1, &err)) {
        setLastError(err ? err : "Object Cloner needs a nondegenerate surface");
        return 0u;
    }
    dst[0] = total;
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_surface_sample_points_range(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount,
    const double* cumulativePtr, uint32_t triCount,
    double totalArea,
    uint32_t firstLo, uint32_t firstHi,
    uint32_t strideLo, uint32_t strideHi,
    uint32_t count, uint32_t seed,
    double* outSamples6,
    uint32_t* outNextSeed) {
    setLastError("");
    const uint64_t first = (static_cast<uint64_t>(firstHi) << 32u) | static_cast<uint64_t>(firstLo);
    const uint64_t stride = (static_cast<uint64_t>(strideHi) << 32u) | static_cast<uint64_t>(strideLo);
    if (!std::isfinite(totalArea) || !(totalArea > 0.0) || triCount == 0u || stride == 0u ||
        triCount > idxCount / 3u ||
        vertCount > std::numeric_limits<size_t>::max() / 3u ||
        triCount > std::numeric_limits<size_t>::max() / 3u ||
        count > std::numeric_limits<size_t>::max() / 6u ||
        !readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, sizeof(float), alignof(float)) ||
        !readableStrideRange(idxPtr, static_cast<uint64_t>(triCount), 3u, sizeof(uint32_t), alignof(uint32_t)) ||
        !readableRange(cumulativePtr, triCount, sizeof(double), alignof(double)) ||
        (count > 0u && (!outSamples6 || !readableStrideRange(outSamples6, static_cast<uint64_t>(count), 6u, sizeof(double), alignof(double)))) ||
        (outNextSeed && !readableRange(outNextSeed, 1u, sizeof(uint32_t), alignof(uint32_t)))) {
        setLastError("Invalid surface sampling inputs");
        return 0u;
    }
    const char* err = nullptr;
    if (!frame::sampleSurfacePointsLcgRange(
            posPtr, vertCount, idxPtr, cumulativePtr, triCount, totalArea,
            first, stride, count, seed, outSamples6, outNextSeed, &err)) {
        setLastError(err ? err : "Invalid surface sampling inputs");
        return 0u;
    }
    return 1u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_surface_sample_points(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount,
    const double* cumulativePtr, uint32_t triCount,
    double totalArea, uint32_t count, uint32_t seed) {
    setLastError("");
    if (!std::isfinite(totalArea) || !(totalArea > 0.0) || triCount == 0u || triCount > idxCount / 3u ||
        !readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, sizeof(float), alignof(float)) ||
        !readableStrideRange(idxPtr, static_cast<uint64_t>(triCount), 3u, sizeof(uint32_t), alignof(uint32_t)) ||
        !readableRange(cumulativePtr, triCount, sizeof(double), alignof(double))) {
        setLastError("Invalid surface sampling inputs");
        return 0u;
    }
    if (static_cast<uint64_t>(count) * 48ull > 512ull * 1024ull * 1024ull) {
        setLastError("Cloner sample storage exceeds addressable bytes");
        return 0u;
    }
    std::vector<uint8_t> out(static_cast<size_t>(count) * 6u * sizeof(double));
    double* dst = reinterpret_cast<double*>(out.data());
    const char* err = nullptr;
    if (count > 0u && !frame::sampleSurfacePointsLcgRange(
            posPtr, vertCount, idxPtr, cumulativePtr, triCount, totalArea, 0u, 1u, count, seed, dst, nullptr, &err)) {
        setLastError(err ? err : "Invalid surface sampling inputs");
        return 0u;
    }
    return storeBytesResult(std::move(out));
}

// =============================================================================
// 7. FastPatch Unique-Edge & Wire-Mask Packer
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_fast_patch_wire_pack(
    const uint32_t* indicesPtr, uint32_t triCount,
    const uint32_t* cageEdgePairsPtr, const uint32_t* cageEdgeRefsPtr, uint32_t cagePairCount) {
    setLastError("");
    if ((triCount > 0u && !readableStrideRange(indicesPtr, static_cast<uint64_t>(triCount), 3u, sizeof(uint32_t), alignof(uint32_t))) ||
        (cagePairCount > 0u && (!readableStrideRange(cageEdgePairsPtr, static_cast<uint64_t>(cagePairCount), 2u, sizeof(uint32_t), alignof(uint32_t)) ||
                                !readableStrideRange(cageEdgeRefsPtr, static_cast<uint64_t>(cagePairCount), 2u, sizeof(uint32_t), alignof(uint32_t))))) {
        setLastError("Invalid FastPatch wire pack buffers");
        return 0u;
    }

    auto slot = std::make_unique<FastPatchWireSlot>();
    slot->packed = frame::fast_patch::packFastPatchWire(
        indicesPtr, triCount, cageEdgePairsPtr, cageEdgeRefsPtr, cagePairCount);

    WasmFastPatchWireHeader& h = slot->header;
    h.uniqueEdges = slot->packed.uniqueEdges;
    h.triCount = slot->packed.triCount;
    h.wireMasksLen = static_cast<uint32_t>(slot->packed.wireMasks.size());
    h.lineStreamLen = static_cast<uint32_t>(slot->packed.lineStream.size());
    h.cageSubEdgeCount = static_cast<uint32_t>(slot->packed.cageSubEdges.size() / 3u);
    h.linesPtr = slot->packed.lines.empty() ? 0u : ptrToU32(slot->packed.lines.data());
    h.triWireFlagsPtr = slot->packed.triWireFlags.empty() ? 0u : ptrToU32(slot->packed.triWireFlags.data());
    h.wireMasksPtr = slot->packed.wireMasks.empty() ? 0u : ptrToU32(slot->packed.wireMasks.data());
    h.lineStreamPtr = slot->packed.lineStream.empty() ? 0u : ptrToU32(slot->packed.lineStream.data());
    h.cageSubEdgesPtr = slot->packed.cageSubEdges.empty() ? 0u : ptrToU32(slot->packed.cageSubEdges.data());

    const uint32_t handle = gNextAccelHandle++;
    gFastPatchWires.emplace(handle, std::move(slot));
    return handle;
}

FRAME_WASM_EXPORT const WasmFastPatchWireHeader* frame_wasm_fast_patch_wire_header(uint32_t handle) {
    auto it = gFastPatchWires.find(handle);
    return it != gFastPatchWires.end() ? &it->second->header : nullptr;
}

FRAME_WASM_EXPORT void frame_wasm_fast_patch_wire_free(uint32_t handle) {
    gFastPatchWires.erase(handle);
}

namespace {

struct FppReader {
    const uint8_t* ptr = nullptr;
    size_t len = 0u;
    size_t pos = 0u;

    bool readBytes(void* dst, size_t n) {
        if (n > len - pos) return false;
        if (n > 0u) std::memcpy(dst, ptr + pos, n);
        pos += n;
        return true;
    }
    bool canReadCount(uint32_t count, size_t minBytes) const {
        return minBytes > 0u && count <= (len - pos) / minBytes;
    }
    bool readU32(uint32_t& out) { return readBytes(&out, sizeof(uint32_t)); }
    bool readF64(double& out) { return readBytes(&out, sizeof(double)); }
};

bool parseFastPatchInput(const uint8_t* data, uint32_t len,
                         frame::fast_patch::FastPatchCageInput& cage,
                         frame::fast_patch::FastPatchCompileOptions& opts,
                         frame::fast_patch::FastPatchReuseInput& reuse,
                         std::string& err) {
    cage = {};
    opts = {};
    reuse = {};
    if (len < 48u || !readableRange(data, len, 1u, 1u)) {
        err = "Truncated FastPatch input header";
        return false;
    }
    FppReader r{data, len, 0u};
    uint32_t magic = 0u, flags = 0u, subdiv = 0u;
    uint32_t vertCount = 0u, edgeCount = 0u, seqCount = 0u, fillCount = 0u, ringEdgeCount = 0u;
    double approxAngle = 10.0, lodScale = 1.0;
    if (!r.readU32(magic) || magic != 0x31505046u ||
        !r.readU32(flags) || !r.readU32(subdiv) ||
        !r.readU32(vertCount) || !r.readU32(edgeCount) ||
        !r.readU32(seqCount) || !r.readU32(fillCount) ||
        !r.readU32(ringEdgeCount) ||
        !r.readF64(approxAngle) || !r.readF64(lodScale)) {
        err = "Invalid FastPatch input header";
        return false;
    }
    if (!std::isfinite(approxAngle) || !std::isfinite(lodScale)) {
        err = "Non-finite FastPatch input scalars";
        return false;
    }
    constexpr size_t kMaxVerts = 8u * 1024u * 1024u;
    if (vertCount > kMaxVerts || edgeCount > kMaxVerts || seqCount > kMaxVerts || fillCount > kMaxVerts || ringEdgeCount > kMaxVerts ||
        !r.canReadCount(vertCount, 24u) || !r.canReadCount(edgeCount, 72u) ||
        !r.canReadCount(seqCount, 8u) || !r.canReadCount(fillCount, 12u) ||
        (opts.hasRingEdges && !r.canReadCount(ringEdgeCount, 4u))) {
        err = "FastPatch input counts exceed limits or buffer";
        return false;
    }

    cage.approxAngle = approxAngle;
    opts.mode = (flags & 1u) ? frame::fast_patch::FastPatchMode::Organic : frame::fast_patch::FastPatchMode::Cad;
    opts.subdiv = subdiv;
    opts.lodScale = lodScale;
    opts.hasPatchUv = (flags & 2u) != 0u;
    opts.hasRingEdges = (flags & 4u) != 0u;
    opts.cacheParameters = (flags & 8u) != 0u;
    const bool hasReuse = (flags & 16u) != 0u;

    cage.vertices.resize(vertCount);
    for (uint32_t i = 0; i < vertCount; ++i) {
        double xyz[3]{};
        if (!r.readBytes(xyz, sizeof(xyz))) { err = "Truncated FastPatch vertices"; return false; }
        cage.vertices[i] = {xyz[0], xyz[1], xyz[2]};
    }

    cage.edges.resize(edgeCount);
    for (uint32_t i = 0; i < edgeCount; ++i) {
        auto& e = cage.edges[i];
        uint32_t seqIdx = 0u, eFlags = 0u;
        double eAngle = 0.0, ha[3]{}, hb[3]{};
        if (!r.readU32(e.a) || !r.readU32(e.b) || !r.readU32(seqIdx) || !r.readU32(eFlags) ||
            !r.readF64(eAngle) || !r.readBytes(ha, sizeof(ha)) || !r.readBytes(hb, sizeof(hb))) {
            err = "Truncated FastPatch edges";
            return false;
        }
        if (e.a >= vertCount || e.b >= vertCount) { err = "FastPatch edge vertex out of bounds"; return false; }
        e.sequenceIndex = (seqIdx == 0xffffffffu) ? frame::kInvalidU32 : seqIdx;
        e.hasApproxAngle = (eFlags & 1u) != 0u;
        e.approxAngle = eAngle;
        e.ha = {ha[0], ha[1], ha[2]};
        e.hb = {hb[0], hb[1], hb[2]};
    }

    cage.sequences.resize(seqCount);
    for (uint32_t i = 0; i < seqCount; ++i) {
        uint32_t closed = 0u, segCnt = 0u;
        if (!r.readU32(closed) || !r.readU32(segCnt) || segCnt > (r.len - r.pos) / sizeof(uint32_t)) {
            err = "Truncated FastPatch sequences";
            return false;
        }
        cage.sequences[i].closed = closed != 0u;
        cage.sequences[i].segments.resize(segCnt);
        if (segCnt > 0u && !r.readBytes(cage.sequences[i].segments.data(), static_cast<size_t>(segCnt) * sizeof(uint32_t))) {
            err = "Truncated FastPatch sequence segments";
            return false;
        }
        for (uint32_t s : cage.sequences[i].segments) {
            if (s >= edgeCount) { err = "FastPatch sequence segment out of bounds"; return false; }
        }
    }

    cage.fills.resize(fillCount);
    for (uint32_t i = 0; i < fillCount; ++i) {
        uint32_t gridKind = 0u, planar = 0u, loopCount = 0u;
        if (!r.readU32(gridKind) || !r.readU32(planar) || !r.readU32(loopCount) ||
            loopCount > 1000000u || !r.canReadCount(loopCount, 4u)) {
            err = "Truncated FastPatch fill header";
            return false;
        }
        auto& fill = cage.fills[i];
        fill.grid = gridKind == 2u ? frame::fast_patch::FastPatchGridKind::Lathe
                  : gridKind == 1u ? frame::fast_patch::FastPatchGridKind::Other
                                   : frame::fast_patch::FastPatchGridKind::None;
        fill.planar = planar != 0u;
        fill.loops.resize(loopCount);
        for (uint32_t li = 0; li < loopCount; ++li) {
            uint32_t refCount = 0u;
            if (!r.readU32(refCount) || refCount > (r.len - r.pos) / 8u) {
                err = "Truncated FastPatch loop";
                return false;
            }
            auto& loop = fill.loops[li];
            loop.resize(refCount);
            for (uint32_t ri = 0; ri < refCount; ++ri) {
                uint32_t eIdx = 0u, rev = 0u;
                if (!r.readU32(eIdx) || !r.readU32(rev) || eIdx >= edgeCount) {
                    err = "Invalid FastPatch loop edge ref";
                    return false;
                }
                loop[ri] = {eIdx, rev != 0u};
            }
        }
    }

    if (opts.hasPatchUv) {
        opts.patchUvByIndex.resize(fillCount);
        for (uint32_t i = 0; i < fillCount; ++i) {
            uint32_t uvCnt = 0u;
            if (!r.readU32(uvCnt) || uvCnt > (r.len - r.pos) / 16u) {
                err = "Truncated FastPatch UV entry";
                return false;
            }
            auto& entry = opts.patchUvByIndex[i];
            entry.resize(uvCnt);
            for (uint32_t k = 0; k < uvCnt; ++k) {
                double uv[2]{};
                if (!r.readBytes(uv, sizeof(uv))) { err = "Truncated FastPatch UV coords"; return false; }
                entry[k] = {uv[0], uv[1]};
            }
        }
    }

    if (opts.hasRingEdges) {
        if (ringEdgeCount > (r.len - r.pos) / sizeof(uint32_t)) {
            err = "Truncated FastPatch ringEdges";
            return false;
        }
        opts.ringEdges.resize(ringEdgeCount);
        if (ringEdgeCount > 0u && !r.readBytes(opts.ringEdges.data(), static_cast<size_t>(ringEdgeCount) * sizeof(uint32_t))) {
            err = "Truncated FastPatch ringEdges";
            return false;
        }
        for (uint32_t eid : opts.ringEdges) {
            if (eid >= edgeCount) { err = "FastPatch ringEdge index out of bounds"; return false; }
        }
    }

    if (hasReuse) {
        uint32_t dirtyEdgeCnt = 0u, dirtyCellCnt = 0u, oldEdgeCnt = 0u, oldKnotCnt = 0u;
        uint32_t oldParamCnt = 0u, oldHardCnt = 0u, incStartsCnt = 0u, incCellsCnt = 0u;
        if (!r.readU32(dirtyEdgeCnt) || !r.readU32(dirtyCellCnt) ||
            !r.readU32(oldEdgeCnt) || !r.readU32(oldKnotCnt) ||
            !r.readU32(oldParamCnt) || !r.readU32(oldHardCnt) ||
            !r.readU32(incStartsCnt) || !r.readU32(incCellsCnt)) {
            err = "Truncated FastPatch reuse header";
            return false;
        }
        auto readU32Vec = [&](std::vector<uint32_t>& dst, uint32_t cnt) -> bool {
            if (cnt > (r.len - r.pos) / sizeof(uint32_t)) return false;
            dst.resize(cnt);
            return cnt == 0u || r.readBytes(dst.data(), static_cast<size_t>(cnt) * sizeof(uint32_t));
        };
        if (!readU32Vec(reuse.dirtyEdges, dirtyEdgeCnt) ||
            !readU32Vec(reuse.dirtyCells, dirtyCellCnt) ||
            !readU32Vec(reuse.oldEdgeSubdivs, oldEdgeCnt) ||
            !readU32Vec(reuse.oldEdgeVertOffset, oldEdgeCnt)) {
            err = "Truncated FastPatch reuse arrays";
            return false;
        }
        reuse.oldKnotCount = oldKnotCnt;
        if (oldParamCnt > (r.len - r.pos) / sizeof(double)) {
            err = "Truncated FastPatch reuse parameters";
            return false;
        }
        reuse.oldParameters.resize(oldParamCnt);
        if (oldParamCnt > 0u && !r.readBytes(reuse.oldParameters.data(), static_cast<size_t>(oldParamCnt) * sizeof(double))) {
            err = "Truncated FastPatch reuse parameters";
            return false;
        }
        if (!readU32Vec(reuse.oldHardEdges, oldHardCnt) ||
            !readU32Vec(reuse.incidenceStarts, incStartsCnt) ||
            !readU32Vec(reuse.incidenceCells, incCellsCnt)) {
            err = "Truncated FastPatch reuse hard/incidence arrays";
            return false;
        }
        opts.reuse = &reuse;
    }

    if (r.pos != r.len) {
        err = "Unexpected trailing bytes in FastPatch input";
        return false;
    }
    return true;
}

} // namespace

// One reusable span: five Float64s per view, then seventeen per occurrence.
// The first scalar of each occurrence is replaced by its selected tier.
FRAME_WASM_EXPORT uint32_t frame_wasm_fast_patch_levels_v1(double* data, uint32_t viewCount, uint32_t rows) {
    using frame::patch_lod::View;
    struct Row {
        double full, average;
        frame::Vec3d lo, hi, x, y, z;
    };
    static_assert(sizeof(View) == 5 * sizeof(double) && sizeof(Row) == 17 * sizeof(double));
    const uint64_t count = 5ull * viewCount + 17ull * rows;
    if (!viewCount || !rows || !readableRange(data, count, sizeof(double), alignof(double))) return 0;
    const std::span<const View> views{reinterpret_cast<const View*>(data), viewCount};
    auto* records = reinterpret_cast<Row*>(data + 5ull * viewCount);
    for (uint32_t i = 0; i < rows; ++i) {
        const auto& r = records[i];
        if (!(r.full >= 1 && r.full <= UINT32_MAX && r.full == std::floor(r.full)) ||
            !std::isfinite(r.average) || r.average < 0) return 0;
    }
    for (uint32_t i = 0; i < rows; ++i) {
        auto& r = records[i];
        const auto scale = std::sqrt(std::max({dot(r.x, r.x), dot(r.y, r.y), dot(r.z, r.z)}));
        r.full = frame::patch_lod::select({static_cast<uint32_t>(r.full), r.average},
            (r.lo + r.hi) * 0.5, length(r.hi - r.lo) * 0.5, scale, views);
    }
    return rows;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_fast_patch_origin_v1(double* bounds) {
    if (!readableRange(bounds, 6u, sizeof(double), alignof(double))) return 0;
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(bounds[i]) || !std::isfinite(bounds[i+3]) || bounds[i] > bounds[i+3]) return 0;
    frame::Vec3d origin{};
    if (!frame::fast_patch::controlOrigin({bounds[0], bounds[1], bounds[2]},
                                          {bounds[3], bounds[4], bounds[5]}, origin)) return 0;
    bounds[0] = origin.x;
    bounds[1] = origin.y;
    bounds[2] = origin.z;
    return 1;
}

// Only touched rows cross the boundary. Read every row before reusing the
// caller's scratch for edge/vertex/cell lists and vec4 evaluation ranges.
FRAME_WASM_EXPORT uint32_t frame_wasm_fast_patch_jobs_v1(uint32_t* p, uint32_t words,
                                                        uint32_t capacity, uint32_t totalCells) {
    using frame::fast_patch::IncidentJobs;
    if (!words || words > capacity || words > IncidentJobs::capacity * (4u + 5u * 5u) ||
        !readableRange(p, capacity, sizeof(uint32_t), alignof(uint32_t))) return 0;
    IncidentJobs jobs;
    for (uint32_t k = 0; k < words;) {
        if (words - k < 4 || !jobs.addEdge(p[k], p[k+1], p[k+2])) return 0;
        const uint32_t n = p[k+3];
        k += 4;
        if (n > (words - k) / 5u) return 0;
        for (uint32_t j = 0; j < n; ++j, k += 5)
            if (p[k] >= totalCells || !jobs.addCell(p[k], p[k+1], p[k+2], p[k+3], p[k+4])) return 0;
    }
    if (!jobs.partial(totalCells)) return 0;
    const uint32_t size = 4 + jobs.edgeCount + jobs.vertexCount + jobs.cellCount + jobs.rangeCount * 4;
    if (size > capacity) return 0;
    p[0] = jobs.edgeCount;
    p[1] = jobs.vertexCount;
    p[2] = jobs.cellCount;
    p[3] = jobs.aliasCount;
    auto* q = std::copy_n(jobs.edges, jobs.edgeCount, p + 4);
    q = std::copy_n(jobs.vertices, jobs.vertexCount, q);
    q = std::copy_n(jobs.cells, jobs.cellCount, q);
    std::copy_n(jobs.ranges, jobs.rangeCount * 4, q);
    return size;
}

// p0, p3 and the two relative handles. kind 0 returns only the CAD
// parameters for a live knot update, 1 and 2 return complete display samples.
FRAME_WASM_EXPORT uint32_t frame_wasm_fast_patch_edge_v1(const double* controls, double angle,
                                                        uint32_t kind, uint32_t count,
                                                        double* output, uint32_t capacity) {
    using namespace frame::fast_patch;
    static_assert(sizeof(EdgeArcSample) == 8 * sizeof(double));
    const uint32_t stride = kind == 0 ? 1 : 8;
    if (kind > 2 || (kind == 2 && count == 0) || !std::isfinite(angle) ||
        !readableRange(controls, 12u, sizeof(double), alignof(double)) ||
        !readableRange(output, capacity, sizeof(double), alignof(double))) return 0;
    if (count && count >= capacity / stride) return count == UINT32_MAX ? 0 : count + 1;
    const auto* pts = reinterpret_cast<const frame::Vec3d*>(controls);
    for (uint32_t i = 0; i < 12; ++i) if (!std::isfinite(controls[i])) return 0;
    if (!kind) {
        std::vector<double> knots;
        cadEdgeKnots(pts[0], pts[1], pts[2], pts[3], angle, count, knots);
        if (knots.size() <= capacity) std::copy(knots.begin(), knots.end(), output);
        return static_cast<uint32_t>(knots.size());
    }
    std::vector<EdgeArcSample> samples;
    if (kind == 1) cadEdgeSamples(pts[0], pts[1], pts[2], pts[3], angle, count, samples);
    else organicEdgeSamples(pts[0], pts[1], pts[2], pts[3], count, samples);
    if (samples.size() <= capacity / stride)
        std::memcpy(output, samples.data(), samples.size() * sizeof(EdgeArcSample));
    return static_cast<uint32_t>(samples.size());
}

FRAME_WASM_EXPORT uint32_t frame_wasm_fast_patch_compile(const uint8_t* inputPtr, uint32_t inputLen) {
    setLastError("");
    frame::fast_patch::FastPatchCageInput cage;
    frame::fast_patch::FastPatchCompileOptions opts;
    frame::fast_patch::FastPatchReuseInput reuse;
    std::string err;
    if (!parseFastPatchInput(inputPtr, inputLen, cage, opts, reuse, err)) {
        setLastError(err);
        return 0u;
    }
    opts.rewriteBoundaryKnotTasks = true;
    opts.computeBoundaryPositions = false;
    opts.computeWirePack = true;
    opts.computeHardEdges = true;

    auto slot = std::make_unique<FastPatchPlanSlot>();
    if (!frame::fast_patch::compileFastPatchTopology(cage, opts, slot->result, &err)) {
        setLastError(err.empty() ? "FastPatch topology compile failed" : err);
        return 0u;
    }

    const auto& res = slot->result;
    WasmFastPatchPlanHeader& h = slot->header;
    h.mode = res.mode == frame::fast_patch::FastPatchMode::Organic ? 1u : 0u;
    h.subdiv = res.subdiv;
    h.rawSubdiv = res.rawSubdiv;
    h.maxEdgeSubdiv = res.maxEdgeSubdiv;
    h.flags = (res.closed ? 1u : 0u) |
              (res.hasIncidence ? 2u : 0u) |
              (!res.uv.empty() ? 4u : 0u) |
              (!res.parameters.empty() ? 8u : 0u);
    h.vertexCount = res.vertexCount;
    h.boundaryVertCount = res.boundaryVertCount;
    h.triangleCount = res.triangleCount;
    h.aliasCount = res.aliasCount;
    h.gpuCellCount = res.gpuCellCount;
    h.uniqueEdges = res.uniqueEdges;
    h.knotCount = res.knotCount;
    h.baseEdgeCount = res.baseEdgeCount;
    h.virtualEdgeCount = static_cast<uint32_t>(res.virtualEdgeEndpoints.size() / 2u);
    h.fillCount = static_cast<uint32_t>(res.faceRanges.size() / 2u);
    h.patchHardEdgesLen = static_cast<uint32_t>(res.patchHardEdges.size());
    h.cellDefsLen = static_cast<uint32_t>(res.cellDefs.size());
    h.aliasTasksLen = static_cast<uint32_t>(res.aliasTasks.size());
    h.wireMasksLen = static_cast<uint32_t>(res.wireMasks.size());
    h.lineStreamLen = static_cast<uint32_t>(res.lineStream.size());
    h.cageSubEdgeCount = static_cast<uint32_t>(res.cageSubEdges.size() / 3u);
    h.incStartsLen = static_cast<uint32_t>(res.incidenceStarts.size());
    h.incCellsLen = static_cast<uint32_t>(res.incidenceCells.size());
    h.jobOffsetsLen = static_cast<uint32_t>(res.jobOffsets.size());
    h.uvLen = static_cast<uint32_t>(res.uv.size());
    h.paramsLen = static_cast<uint32_t>(res.parameters.size());
    h.virtualEdgeEndpointsPtr = res.virtualEdgeEndpoints.empty() ? 0u : ptrToU32(res.virtualEdgeEndpoints.data());
    h.edgeEndpointsPtr = res.edgeEndpoints.empty() ? 0u : ptrToU32(res.edgeEndpoints.data());
    h.edgeSubdivsPtr = res.edgeSubdivs.empty() ? 0u : ptrToU32(res.edgeSubdivs.data());
    h.edgeVertOffsetPtr = res.edgeVertOffset.empty() ? 0u : ptrToU32(res.edgeVertOffset.data());
    h.patchHardEdgesPtr = res.patchHardEdges.empty() ? 0u : ptrToU32(res.patchHardEdges.data());
    h.cellDefsPtr = res.cellDefs.empty() ? 0u : ptrToU32(res.cellDefs.data());
    h.aliasTasksPtr = res.aliasTasks.empty() ? 0u : ptrToU32(res.aliasTasks.data());
    h.indicesPtr = res.indices.empty() ? 0u : ptrToU32(res.indices.data());
    h.renderIndicesPtr = res.renderIndices.empty() ? 0u : ptrToU32(res.renderIndices.data());
    h.linesPtr = res.lines.empty() ? 0u : ptrToU32(res.lines.data());
    h.wireMasksPtr = res.wireMasks.empty() ? 0u : ptrToU32(res.wireMasks.data());
    h.triWireFlagsPtr = res.triWireFlags.empty() ? 0u : ptrToU32(res.triWireFlags.data());
    h.lineStreamPtr = res.lineStream.empty() ? 0u : ptrToU32(res.lineStream.data());
    h.cageSubEdgesPtr = res.cageSubEdges.empty() ? 0u : ptrToU32(res.cageSubEdges.data());
    h.faceRangesPtr = res.faceRanges.empty() ? 0u : ptrToU32(res.faceRanges.data());
    h.cellRangesPtr = res.cellRanges.empty() ? 0u : ptrToU32(res.cellRanges.data());
    h.incStartsPtr = res.incidenceStarts.empty() ? 0u : ptrToU32(res.incidenceStarts.data());
    h.incCellsPtr = res.incidenceCells.empty() ? 0u : ptrToU32(res.incidenceCells.data());
    h.jobOffsetsPtr = res.jobOffsets.empty() ? 0u : ptrToU32(res.jobOffsets.data());
    h.uvPtr = res.uv.empty() ? 0u : ptrToU32(res.uv.data());
    h.paramsPtr = res.parameters.empty() ? 0u : ptrToU32(res.parameters.data());
    h.pad = 0u;
    h.lodScale = res.lodScale;
    h.avgPatchSize = res.avgPatchSize;

    const uint32_t handle = gNextAccelHandle++;
    gFastPatchPlans.emplace(handle, std::move(slot));
    return handle;
}

FRAME_WASM_EXPORT const WasmFastPatchPlanHeader* frame_wasm_fast_patch_plan_header(uint32_t handle) {
    auto it = gFastPatchPlans.find(handle);
    return it != gFastPatchPlans.end() ? &it->second->header : nullptr;
}

FRAME_WASM_EXPORT void frame_wasm_fast_patch_plan_free(uint32_t handle) {
    gFastPatchPlans.erase(handle);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_fast_patch_hard_edges(
    const uint8_t* inputPtr, uint32_t inputLen,
    const uint32_t* edgeSubdivsPtr, uint32_t edgeCount,
    const uint32_t* edgeEndpointsPtr,
    const uint32_t* edgeVertOffsetPtr) {
    setLastError("");
    frame::fast_patch::FastPatchCageInput cage;
    frame::fast_patch::FastPatchCompileOptions opts;
    frame::fast_patch::FastPatchReuseInput reuse;
    std::string err;
    if (!parseFastPatchInput(inputPtr, inputLen, cage, opts, reuse, err)) {
        setLastError(err);
        return 0u;
    }
    if (edgeCount > 0u &&
        (!readableRange(edgeSubdivsPtr, edgeCount, sizeof(uint32_t), alignof(uint32_t)) ||
         !readableStrideRange(edgeEndpointsPtr, static_cast<uint64_t>(edgeCount), 2u, sizeof(uint32_t), alignof(uint32_t)) ||
         !readableRange(edgeVertOffsetPtr, edgeCount, sizeof(uint32_t), alignof(uint32_t)))) {
        setLastError("Invalid FastPatch hard-edge buffers");
        return 0u;
    }
    std::vector<uint32_t> pairs;
    if (!frame::fast_patch::computeFastPatchHardEdges(
            cage, edgeSubdivsPtr, edgeCount, edgeEndpointsPtr, edgeVertOffsetPtr,
            opts.reuse, pairs, &err)) {
        setLastError(err.empty() ? "FastPatch hard-edge computation failed" : err);
        return 0u;
    }
    std::vector<uint8_t> out(pairs.size() * sizeof(uint32_t));
    if (!pairs.empty()) std::memcpy(out.data(), pairs.data(), out.size());
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_fast_patch_subdiv_key(const uint8_t* inputPtr, uint32_t inputLen) {
    setLastError("");
    frame::fast_patch::FastPatchCageInput cage;
    frame::fast_patch::FastPatchCompileOptions opts;
    frame::fast_patch::FastPatchReuseInput reuse;
    std::string err;
    if (!parseFastPatchInput(inputPtr, inputLen, cage, opts, reuse, err)) {
        setLastError(err);
        return 0u;
    }
    frame::fast_patch::FastPatchSubdivKeyData keyData;
    if (!frame::fast_patch::computeFastPatchSubdivKeyData(cage, opts.hasPatchUv, keyData, &err)) {
        setLastError(err.empty() ? "FastPatch subdiv key computation failed" : err);
        return 0u;
    }
    const size_t eBytes = keyData.edgeSubdivs.size() * sizeof(uint32_t);
    const size_t cBytes = keyData.cellCodes.size();
    std::vector<uint8_t> out(eBytes + cBytes);
    if (eBytes > 0u) std::memcpy(out.data(), keyData.edgeSubdivs.data(), eBytes);
    if (cBytes > 0u) std::memcpy(out.data() + eBytes, keyData.cellCodes.data(), cBytes);
    return storeBytesResult(std::move(out));
}

// =============================================================================
// 8. Mesh UV Unwrap (6 Web methods) & UV Stats
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_uv_unwrap_mesh(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t triCount,
    const uint32_t* subsetFacesPtr, uint32_t subsetCount,
    uint32_t method, uint32_t axis, double padding, double scale) {
    setLastError("");
    if (vertCount == 0u || triCount == 0u || !std::isfinite(padding) || !std::isfinite(scale) || !(scale > 0.0) ||
        !readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, sizeof(float), alignof(float)) ||
        !readableStrideRange(idxPtr, static_cast<uint64_t>(triCount), 3u, sizeof(uint32_t), alignof(uint32_t)) ||
        (subsetFacesPtr && !readableRange(subsetFacesPtr, subsetCount, sizeof(uint32_t), alignof(uint32_t)))) {
        setLastError("Invalid UV unwrap inputs");
        return 0u;
    }
    const uint32_t count = subsetFacesPtr ? subsetCount : triCount;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t f = subsetFacesPtr ? subsetFacesPtr[i] : i;
        if (f >= triCount) { setLastError("Invalid face index"); return 0u; }
        if (idxPtr[f * 3u] >= vertCount || idxPtr[f * 3u + 1u] >= vertCount || idxPtr[f * 3u + 2u] >= vertCount) {
            setLastError("UV unwrap mesh index out of bounds");
            return 0u;
        }
    }

    std::vector<uint8_t> out(static_cast<size_t>(count) * 6u * sizeof(float));
    float* dst = reinterpret_cast<float*>(out.data());
    if (count == 0u) return storeBytesResult(std::move(out));

    // method: 0=atlas, 1=box, 2=planar, 3=cylindrical, 4=spherical, 5=grid
    if (method == 5u) {
        const uint32_t cols = std::max(1u, static_cast<uint32_t>(std::ceil(std::sqrt(static_cast<double>(count)))));
        const uint32_t rows = std::max(1u, static_cast<uint32_t>(std::ceil(static_cast<double>(count) / static_cast<double>(cols))));
        const double pad = std::max(0.0, std::min(0.4, padding));
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t col = i % cols, row = i / cols;
            const double u0 = (static_cast<double>(col) + pad) / cols;
            const double u1 = (static_cast<double>(col) + 1.0 - pad) / cols;
            const double v0 = (static_cast<double>(row) + pad) / rows;
            const double v1 = (static_cast<double>(row) + 1.0 - pad) / rows;
            const size_t o = static_cast<size_t>(i) * 6u;
            dst[o + 0] = static_cast<float>(u0); dst[o + 1] = static_cast<float>(v0);
            dst[o + 2] = static_cast<float>(u1); dst[o + 3] = static_cast<float>(v0);
            dst[o + 4] = static_cast<float>((u0 + u1) * 0.5); dst[o + 5] = static_cast<float>(v1);
        }
        return storeBytesResult(std::move(out));
    }

    if (method == 0u) {
        // Atlas: project each triangle to local 2D plane + shelf pack preserving relative 3D scale
        struct Rect { uint32_t idx; double minX, minY, w, h; };
        std::vector<double> charts(static_cast<size_t>(count) * 6u);
        std::vector<Rect> rects(count);
        double totalArea = 0.0;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t f = subsetFacesPtr ? subsetFacesPtr[i] : i;
            double p[3][3];
            for (int k = 0; k < 3; ++k) {
                const size_t vi = static_cast<size_t>(idxPtr[f * 3u + k]) * 3u;
                p[k][0] = posPtr[vi]; p[k][1] = posPtr[vi + 1]; p[k][2] = posPtr[vi + 2];
            }
            double nx = 0, ny = 0, nz = 0;
            for (int k = 0; k < 3; ++k) {
                const int nk = (k + 1) % 3;
                nx += (p[k][1] - p[nk][1]) * (p[k][2] + p[nk][2]);
                ny += (p[k][2] - p[nk][2]) * (p[k][0] + p[nk][0]);
                nz += (p[k][0] - p[nk][0]) * (p[k][1] + p[nk][1]);
            }
            const double cx = (p[0][0] + p[1][0] + p[2][0]) / 3.0;
            const double cy = (p[0][1] + p[1][1] + p[2][1]) / 3.0;
            const double cz = (p[0][2] + p[1][2] + p[2][2]) / 3.0;
            const double nLen = std::sqrt(nx * nx + ny * ny + nz * nz);
            double ax, ay, az, bx, by, bz;
            if (nLen < 1e-12) {
                const double dx = p[1][0] - p[0][0], dy = p[1][1] - p[0][1], dz = p[1][2] - p[0][2];
                const double dl = std::sqrt(dx * dx + dy * dy + dz * dz);
                const double invDl = dl > 0.0 ? 1.0 / dl : 1.0;
                ax = dx * invDl; ay = dy * invDl; az = dz * invDl;
                const double tx = std::abs(ax) < 0.9 ? 1.0 : 0.0, ty = std::abs(ax) < 0.9 ? 0.0 : 1.0;
                bx = -az * ty; by = az * tx; bz = ax * ty - ay * tx;
                const double bl = std::sqrt(bx * bx + by * by + bz * bz);
                const double invBl = bl > 0.0 ? 1.0 / bl : 1.0;
                bx *= invBl; by *= invBl; bz *= invBl;
            } else {
                nx /= nLen; ny /= nLen; nz /= nLen;
                ax = p[1][0] - p[0][0]; ay = p[1][1] - p[0][1]; az = p[1][2] - p[0][2];
                const double ad = ax * nx + ay * ny + az * nz;
                ax -= nx * ad; ay -= ny * ad; az -= nz * ad;
                double aL = std::sqrt(ax * ax + ay * ay + az * az);
                if (aL < 1e-10) {
                    const double tx = std::abs(nx) < 0.9 ? 1.0 : 0.0, ty = std::abs(nx) < 0.9 ? 0.0 : 1.0;
                    ax = -nz * ty; ay = nz * tx; az = nx * ty - ny * tx;
                    aL = std::sqrt(ax * ax + ay * ay + az * az);
                    if (aL == 0.0) aL = 1.0;
                }
                ax /= aL; ay /= aL; az /= aL;
                bx = ny * az - nz * ay; by = nz * ax - nx * az; bz = nx * ay - ny * ax;
            }
            const size_t o = static_cast<size_t>(i) * 6u;
            double minX = std::numeric_limits<double>::infinity(), minY = minX;
            double maxX = -minX, maxY = -minX;
            for (int k = 0; k < 3; ++k) {
                const double rx = p[k][0] - cx, ry = p[k][1] - cy, rz = p[k][2] - cz;
                const double u = rx * ax + ry * ay + rz * az;
                const double v = rx * bx + ry * by + rz * bz;
                charts[o + k * 2] = u;
                charts[o + k * 2 + 1] = v;
                if (u < minX) minX = u; if (u > maxX) maxX = u;
                if (v < minY) minY = v; if (v > maxY) maxY = v;
            }
            const double w = std::max(1e-5, maxX - minX);
            const double h = std::max(1e-5, maxY - minY);
            rects[i] = {i, minX, minY, w, h};
            totalArea += w * h;
        }
        const double targetSide = std::max(1e-4, std::sqrt(totalArea) * 1.18);
        const double padWorld = targetSide * std::max(0.0, std::min(0.2, padding));
        std::stable_sort(rects.begin(), rects.end(), [](const Rect& a, const Rect& b) {
            if (a.h != b.h) return a.h > b.h;
            return a.w > b.w;
        });
        std::vector<double> ox(count), oy(count);
        double x = padWorld, y = padWorld, rowH = 0.0, maxW = padWorld, maxH = padWorld;
        for (const Rect& r : rects) {
            if (x > padWorld && x + r.w + padWorld > targetSide) {
                x = padWorld; y += rowH + padWorld; rowH = 0.0;
            }
            ox[r.idx] = x - r.minX;
            oy[r.idx] = y - r.minY;
            x += r.w + padWorld;
            if (r.h > rowH) rowH = r.h;
            if (x > maxW) maxW = x;
            if (y + rowH + padWorld > maxH) maxH = y + rowH + padWorld;
        }
        const double side = std::max({maxW, maxH, 1e-5});
        const double invSide = 1.0 / side;
        for (uint32_t i = 0; i < count; ++i) {
            const size_t o = static_cast<size_t>(i) * 6u;
            for (int k = 0; k < 3; ++k) {
                dst[o + k * 2]     = static_cast<float>((charts[o + k * 2]     + ox[i]) * invSide);
                dst[o + k * 2 + 1] = static_cast<float>((charts[o + k * 2 + 1] + oy[i]) * invSide);
            }
        }
        return storeBytesResult(std::move(out));
    }

    // Compute global bounding box over subset
    double bMin[3] = {std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
    double bMax[3] = {-std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t f = subsetFacesPtr ? subsetFacesPtr[i] : i;
        for (int k = 0; k < 3; ++k) {
            const size_t vi = static_cast<size_t>(idxPtr[f * 3u + k]) * 3u;
            for (int a = 0; a < 3; ++a) {
                const double v = posPtr[vi + a];
                if (v < bMin[a]) bMin[a] = v;
                if (v > bMax[a]) bMax[a] = v;
            }
        }
    }
    const double center[3] = {(bMin[0] + bMax[0]) * 0.5, (bMin[1] + bMax[1]) * 0.5, (bMin[2] + bMax[2]) * 0.5};
    const double span[3] = {std::max(1e-5, bMax[0] - bMin[0]), std::max(1e-5, bMax[1] - bMin[1]), std::max(1e-5, bMax[2] - bMin[2])};

    if (method == 2u) {
        // Planar: axis 0='x', 1='y', 2='z'
        const int ui = (axis == 0u) ? 2 : 0;
        const int vi = (axis == 1u) ? 2 : 1;
        const double denom = std::max(span[ui], span[vi]) / scale;
        const double pad = std::max(0.0, std::min(0.4, padding));
        const double avail = 1.0 - 2.0 * pad;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t f = subsetFacesPtr ? subsetFacesPtr[i] : i;
            const size_t o = static_cast<size_t>(i) * 6u;
            for (int k = 0; k < 3; ++k) {
                const size_t pIdx = static_cast<size_t>(idxPtr[f * 3u + k]) * 3u;
                const double u = pad + ((posPtr[pIdx + ui] - bMin[ui]) / denom) * avail;
                const double v = pad + (1.0 - (posPtr[pIdx + vi] - bMin[vi]) / denom) * avail;
                dst[o + k * 2] = static_cast<float>(u);
                dst[o + k * 2 + 1] = static_cast<float>(v);
            }
        }
        return storeBytesResult(std::move(out));
    }

    if (method == 1u) {
        // Box 3x2 non-overlapping tiles
        const double pad = std::max(0.0, std::min(0.2, padding));
        const double sMax = std::max({span[0], span[1], span[2]}) / scale;
        const double tw = (1.0 - 4.0 * pad) / 3.0;
        const double th = (1.0 - 3.0 * pad) / 2.0;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t f = subsetFacesPtr ? subsetFacesPtr[i] : i;
            double p[3][3];
            for (int k = 0; k < 3; ++k) {
                const size_t vi = static_cast<size_t>(idxPtr[f * 3u + k]) * 3u;
                p[k][0] = posPtr[vi]; p[k][1] = posPtr[vi + 1]; p[k][2] = posPtr[vi + 2];
            }
            double nx = 0, ny = 0, nz = 0;
            for (int k = 0; k < 3; ++k) {
                const int nk = (k + 1) % 3;
                nx += (p[k][1] - p[nk][1]) * (p[k][2] + p[nk][2]);
                ny += (p[k][2] - p[nk][2]) * (p[k][0] + p[nk][0]);
                nz += (p[k][0] - p[nk][0]) * (p[k][1] + p[nk][1]);
            }
            const double ax = std::abs(nx), ay = std::abs(ny), az = std::abs(nz);
            int tile = 0;
            if (ax >= ay && ax >= az) tile = nx >= 0 ? 0 : 1;
            else if (ay >= az) tile = ny >= 0 ? 2 : 3;
            else tile = nz >= 0 ? 4 : 5;
            const double ox = pad + (tile % 3) * (tw + pad);
            const double oy = pad + (tile / 3) * (th + pad);
            const size_t o = static_cast<size_t>(i) * 6u;
            for (int k = 0; k < 3; ++k) {
                double u, v;
                if (tile == 0)      { u = (bMax[2] - p[k][2]) / sMax; v = (bMax[1] - p[k][1]) / sMax; }
                else if (tile == 1) { u = (p[k][2] - bMin[2]) / sMax; v = (bMax[1] - p[k][1]) / sMax; }
                else if (tile == 2) { u = (p[k][0] - bMin[0]) / sMax; v = (p[k][2] - bMin[2]) / sMax; }
                else if (tile == 3) { u = (p[k][0] - bMin[0]) / sMax; v = (bMax[2] - p[k][2]) / sMax; }
                else if (tile == 4) { u = (p[k][0] - bMin[0]) / sMax; v = (bMax[1] - p[k][1]) / sMax; }
                else                { u = (bMax[0] - p[k][0]) / sMax; v = (bMax[1] - p[k][1]) / sMax; }
                dst[o + k * 2] = static_cast<float>(ox + u * tw);
                dst[o + k * 2 + 1] = static_cast<float>(oy + v * th);
            }
        }
        return storeBytesResult(std::move(out));
    }

    if (method == 3u || method == 4u) {
        // Cylindrical (3) or Spherical (4)
        const int ai = (axis == 0u) ? 0 : (axis == 2u ? 2 : 1);
        const int bi = (ai + 1) % 3, ci = (ai + 2) % 3;
        const bool spherical = (method == 4u);
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t f = subsetFacesPtr ? subsetFacesPtr[i] : i;
            double uu[3], vv[3];
            double minU = std::numeric_limits<double>::infinity(), maxU = -std::numeric_limits<double>::infinity();
            for (int k = 0; k < 3; ++k) {
                const size_t vi = static_cast<size_t>(idxPtr[f * 3u + k]) * 3u;
                const double dx = posPtr[vi + bi] - center[bi];
                const double dy = posPtr[vi + ai] - center[ai];
                const double dz = posPtr[vi + ci] - center[ci];
                double u = std::fmod(std::atan2(dz, dx) / kTwoPi + 1.0, 1.0);
                if (u < 0.0) u += 1.0;
                double v;
                if (spherical) {
                    const double len = std::max(1e-6, std::sqrt(dx * dx + dy * dy + dz * dz));
                    v = 0.5 - std::asin(std::max(-1.0, std::min(1.0, dy / len))) / kPi;
                } else {
                    v = 1.0 - (posPtr[vi + ai] - bMin[ai]) / span[ai];
                }
                uu[k] = u * scale;
                vv[k] = v * scale;
                if (uu[k] < minU) minU = uu[k];
                if (uu[k] > maxU) maxU = uu[k];
            }
            if (maxU - minU > 0.5 * scale) {
                for (int k = 0; k < 3; ++k) if (uu[k] < 0.5 * scale) uu[k] += scale;
            }
            const size_t o = static_cast<size_t>(i) * 6u;
            for (int k = 0; k < 3; ++k) {
                dst[o + k * 2] = static_cast<float>(uu[k]);
                dst[o + k * 2 + 1] = static_cast<float>(vv[k]);
            }
        }
        return storeBytesResult(std::move(out));
    }

    setLastError("Unsupported UV unwrap method");
    return 0u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_uv_stats(const float* uvPtr, uint32_t triCount) {
    setLastError("");
    if (triCount > 0u && (!uvPtr || !readableStrideRange(uvPtr, static_cast<uint64_t>(triCount), 6u, sizeof(float), alignof(float)))) {
        setLastError("Invalid UV stats buffer");
        return 0u;
    }
    std::vector<uint8_t> out(9u * sizeof(double), 0u);
    double* res = reinterpret_cast<double*>(out.data());
    if (triCount == 0u) {
        res[0] = 0.0; res[1] = 0.0; res[2] = 0.0; res[3] = 1.0; res[4] = 1.0;
        return storeBytesResult(std::move(out));
    }

    std::vector<uint32_t> parent(triCount);
    for (uint32_t i = 0; i < triCount; ++i) parent[i] = i;
    auto findRoot = [&](uint32_t x) {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    };
    auto unite = [&](uint32_t a, uint32_t b) {
        a = findRoot(a); b = findRoot(b);
        if (a != b) parent[a] = b;
    };

    FlatMapU64ToU64 vertToIsland(static_cast<size_t>(triCount) * 2u);
    double minU = std::numeric_limits<double>::infinity(), minV = minU;
    double maxU = -minU, maxV = -minU;
    double area = 0.0;
    uint32_t flipped = 0u, outOfRange = 0u;

    for (uint32_t i = 0; i < triCount; ++i) {
        const size_t o = static_cast<size_t>(i) * 6u;
        const double u[3] = {uvPtr[o], uvPtr[o + 2], uvPtr[o + 4]};
        const double v[3] = {uvPtr[o + 1], uvPtr[o + 3], uvPtr[o + 5]};
        double signed2 = 0.0;
        for (int k = 0; k < 3; ++k) {
            const int nk = (k + 1) % 3;
            const double pu = u[k], pv = v[k];
            if (pu < minU) minU = pu; if (pu > maxU) maxU = pu;
            if (pv < minV) minV = pv; if (pv > maxV) maxV = pv;
            if (pu < -1e-5 || pu > 1.0 + 1e-5 || pv < -1e-5 || pv > 1.0 + 1e-5) ++outOfRange;
            signed2 += pu * v[nk] - u[nk] * pv;
            const int32_t qu = static_cast<int32_t>(std::floor(pu * 1e5 + 0.5));
            const int32_t qv = static_cast<int32_t>(std::floor(pv * 1e5 + 0.5));
            const uint64_t vk = (static_cast<uint64_t>(static_cast<uint32_t>(qu)) << 32) |
                                static_cast<uint64_t>(static_cast<uint32_t>(qv));
            uint64_t prev = 0u;
            if (!vertToIsland.insert(vk, i, false, &prev)) {
                unite(static_cast<uint32_t>(prev), i);
            }
        }
        const double signedArea = signed2 * 0.5;
        if (signedArea < -1e-10) ++flipped;
        area += std::abs(signedArea);
    }

    uint32_t islands = 0u;
    for (uint32_t i = 0; i < triCount; ++i) {
        if (findRoot(i) == i) ++islands;
    }
    const bool finiteBounds = std::isfinite(minU);
    res[0] = finiteBounds ? 1.0 : 0.0;
    res[1] = finiteBounds ? minU : 0.0;
    res[2] = finiteBounds ? minV : 0.0;
    res[3] = finiteBounds ? maxU : 1.0;
    res[4] = finiteBounds ? maxV : 1.0;
    res[5] = area;
    res[6] = static_cast<double>(flipped);
    res[7] = static_cast<double>(outOfRange);
    res[8] = static_cast<double>(islands);
    return storeBytesResult(std::move(out));
}

// =============================================================================
// 9. Zero-Copy Web-Contract PLY / VTK / OBJ Importers
// =============================================================================

namespace {

enum class ScalarType : uint8_t {
    Invalid = 0,
    I8, U8, I16, U16, I32, U32, I64, U64, F32, F64
};

struct ScalarSpec {
    ScalarType type = ScalarType::Invalid;
    uint8_t bytes = 0;
    bool isFloat = false;
    bool isUnsigned = false;
    double minVal = 0.0;
    double maxVal = 0.0;
};

ScalarSpec parsePlyScalarType(std::string_view s) {
    if (s == "char" || s == "int8")      return {ScalarType::I8,  1, false, false, -128.0, 127.0};
    if (s == "uchar" || s == "uint8")    return {ScalarType::U8,  1, false, true,  0.0, 255.0};
    if (s == "short" || s == "int16")    return {ScalarType::I16, 2, false, false, -32768.0, 32767.0};
    if (s == "ushort" || s == "uint16")  return {ScalarType::U16, 2, false, true,  0.0, 65535.0};
    if (s == "int" || s == "int32")      return {ScalarType::I32, 4, false, false, -2147483648.0, 2147483647.0};
    if (s == "uint" || s == "uint32")    return {ScalarType::U32, 4, false, true,  0.0, 4294967295.0};
    if (s == "float" || s == "float32")  return {ScalarType::F32, 4, true,  false, 0.0, 0.0};
    if (s == "double" || s == "float64") return {ScalarType::F64, 8, true,  false, 0.0, 0.0};
    return {};
}

ScalarSpec parseVtkScalarType(std::string_view s) {
    if (s == "float")          return {ScalarType::F32, 4, true,  false, 0.0, 0.0};
    if (s == "double")         return {ScalarType::F64, 8, true,  false, 0.0, 0.0};
    if (s == "int" || s == "vtktypeint32") return {ScalarType::I32, 4, false, false, -2147483648.0, 2147483647.0};
    if (s == "unsigned_int")   return {ScalarType::U32, 4, false, true,  0.0, 4294967295.0};
    if (s == "short")          return {ScalarType::I16, 2, false, false, -32768.0, 32767.0};
    if (s == "unsigned_short") return {ScalarType::U16, 2, false, true,  0.0, 65535.0};
    if (s == "char")           return {ScalarType::I8,  1, false, false, -128.0, 127.0};
    if (s == "unsigned_char")  return {ScalarType::U8,  1, false, true,  0.0, 255.0};
    if (s == "vtktypeint64")   return {ScalarType::I64, 8, false, false, -9007199254740991.0, 9007199254740991.0};
    if (s == "vtktypeuint64")  return {ScalarType::U64, 8, false, true,  0.0, 9007199254740991.0};
    return {};
}

inline bool readBinaryScalar(const uint8_t* data, size_t len, size_t& offset, const ScalarSpec& spec, bool le, double& out) {
    if (offset + spec.bytes > len) return false;
    const uint8_t* p = data + offset;
    offset += spec.bytes;
    switch (spec.type) {
    case ScalarType::I8:  out = static_cast<double>(static_cast<int8_t>(p[0])); return true;
    case ScalarType::U8:  out = static_cast<double>(p[0]); return true;
    case ScalarType::I16: out = static_cast<double>(static_cast<int16_t>(loadU16(p, le))); return true;
    case ScalarType::U16: out = static_cast<double>(loadU16(p, le)); return true;
    case ScalarType::I32: out = static_cast<double>(static_cast<int32_t>(loadU32(p, le))); return true;
    case ScalarType::U32: out = static_cast<double>(loadU32(p, le)); return true;
    case ScalarType::I64: {
        const int64_t v = static_cast<int64_t>(loadU64(p, le));
        out = static_cast<double>(v);
        return std::abs(out) <= 9007199254740991.0;
    }
    case ScalarType::U64: {
        const uint64_t v = loadU64(p, le);
        out = static_cast<double>(v);
        return v <= 9007199254740991ull;
    }
    case ScalarType::F32: out = static_cast<double>(loadF32(p, le)); return std::isfinite(out);
    case ScalarType::F64: out = loadF64(p, le); return std::isfinite(out);
    default: return false;
    }
}

inline bool readAsciiToken(const uint8_t* data, size_t len, size_t& at, const char*& ptr, size_t& tlen) {
    while (at < len && data[at] <= 32u) ++at;
    const size_t start = at;
    while (at < len && data[at] > 32u) ++at;
    if (start == at) return false;
    ptr = reinterpret_cast<const char*>(data + start);
    tlen = at - start;
    return true;
}

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_parse_ply(const uint8_t* dataPtr, uint32_t byteLen) {
    setLastError("");
    if (!dataPtr || byteLen == 0u || !readableRange(dataPtr, byteLen, 1u)) {
        setLastError("Missing PLY header");
        return 0u;
    }
    size_t offset = 0u;
    std::vector<std::string_view> headerLines;
    bool foundEnd = false;
    while (offset < byteLen) {
        const void* nl = std::memchr(dataPtr + offset, '\n', byteLen - offset);
        if (!nl) break;
        const size_t end = static_cast<size_t>(static_cast<const uint8_t*>(nl) - dataPtr);
        if (end > 1048576u) { setLastError("Missing PLY header"); return 0u; }
        size_t lineLen = end - offset;
        if (lineLen > 0u && dataPtr[offset + lineLen - 1u] == '\r') --lineLen;
        std::string_view line(reinterpret_cast<const char*>(dataPtr + offset), lineLen);
        headerLines.push_back(line);
        offset = end + 1u;
        if (line == "end_header") { foundEnd = true; break; }
    }
    if (!foundEnd || headerLines.empty()) { setLastError("Missing PLY header"); return 0u; }
    if (headerLines[0] != "ply") { setLastError("Invalid PLY signature"); return 0u; }

    enum class PlyFmt { None, Ascii, BinLE, BinBE } fmt = PlyFmt::None;
    struct PlyProp {
        ScalarSpec type;
        ScalarSpec countType;
        bool isList = false;
        std::string_view name;
        int8_t xyzAxis = -1; // 0=x, 1=y, 2=z (when inside vertex element)
        bool isFaceIndices = false;
    };
    struct PlyElem {
        std::string_view name;
        uint32_t count = 0u;
        bool isVertex = false;
        bool isFace = false;
        std::vector<PlyProp> props;
    };

    std::vector<PlyElem> elements;
    std::vector<std::string_view> tok;
    for (size_t li = 1; li + 1u < headerLines.size(); ++li) {
        splitWS(trimWS(headerLines[li]), tok);
        if (tok.empty() || tok[0] == "comment" || tok[0] == "obj_info") continue;
        if (tok[0] == "format") {
            if (fmt != PlyFmt::None || tok.size() < 3u || tok[2] != "1.0") {
                setLastError("Unsupported PLY format"); return 0u;
            }
            if (tok[1] == "ascii") fmt = PlyFmt::Ascii;
            else if (tok[1] == "binary_little_endian") fmt = PlyFmt::BinLE;
            else if (tok[1] == "binary_big_endian") fmt = PlyFmt::BinBE;
            else { setLastError("Unsupported PLY format"); return 0u; }
        } else if (tok[0] == "element") {
            if (tok.size() < 3u) { setLastError("Invalid PLY element count"); return 0u; }
            int64_t cnt = -1;
            if (!parseStrictInt64(tok[2].data(), tok[2].size(), cnt) || cnt < 0 || cnt > 100000000) {
                setLastError("Invalid PLY element count"); return 0u;
            }
            for (const auto& e : elements) {
                if (e.name == tok[1]) { setLastError("Invalid PLY element count"); return 0u; }
            }
            PlyElem el{};
            el.name = tok[1];
            el.count = static_cast<uint32_t>(cnt);
            el.isVertex = (el.name == "vertex");
            el.isFace = (el.name == "face");
            elements.push_back(std::move(el));
        } else if (tok[0] == "property") {
            if (elements.empty()) { setLastError("PLY property has no element"); return 0u; }
            auto& cur = elements.back();
            PlyProp pr{};
            if (tok.size() >= 2u && tok[1] == "list") {
                if (tok.size() < 5u) { setLastError("Invalid PLY property"); return 0u; }
                pr.isList = true;
                pr.countType = parsePlyScalarType(tok[2]);
                pr.type = parsePlyScalarType(tok[3]);
                pr.name = tok[4];
                if (pr.countType.type == ScalarType::Invalid || pr.countType.isFloat || pr.type.type == ScalarType::Invalid || pr.name.empty()) {
                    setLastError("Invalid PLY property"); return 0u;
                }
            } else {
                if (tok.size() < 3u) { setLastError("Invalid PLY property"); return 0u; }
                pr.type = parsePlyScalarType(tok[1]);
                pr.name = tok[2];
                if (pr.type.type == ScalarType::Invalid || pr.name.empty()) {
                    setLastError("Invalid PLY property"); return 0u;
                }
            }
            for (const auto& existing : cur.props) {
                if (existing.name == pr.name) { setLastError("Invalid PLY property"); return 0u; }
            }
            if (cur.isVertex && !pr.isList) {
                if (pr.name == "x") pr.xyzAxis = 0;
                else if (pr.name == "y") pr.xyzAxis = 1;
                else if (pr.name == "z") pr.xyzAxis = 2;
            }
            if (cur.isFace && pr.isList && (pr.name == "vertex_indices" || pr.name == "vertex_index")) {
                pr.isFaceIndices = true;
            }
            cur.props.push_back(pr);
        }
    }

    const PlyElem* ve = nullptr;
    const PlyElem* fe = nullptr;
    for (const auto& e : elements) {
        if (e.isVertex) ve = &e;
        if (e.isFace) fe = &e;
    }
    if (fmt == PlyFmt::None || !ve || !fe || fe->count == 0u) {
        setLastError("PLY needs vertices and polygon faces"); return 0u;
    }
    bool hasX = false, hasY = false, hasZ = false;
    for (const auto& p : ve->props) {
        if (p.xyzAxis == 0) hasX = true;
        else if (p.xyzAxis == 1) hasY = true;
        else if (p.xyzAxis == 2) hasZ = true;
    }
    uint32_t faceIdxProps = 0u;
    for (const auto& p : fe->props) if (p.isFaceIndices) ++faceIdxProps;
    if (!hasX || !hasY || !hasZ || faceIdxProps != 1u) {
        setLastError("PLY needs vertices and polygon faces"); return 0u;
    }

    const bool ascii = (fmt == PlyFmt::Ascii);
    const bool le = (fmt == PlyFmt::BinLE);
    uint64_t minBytes = 0u;
    for (const auto& e : elements) {
        uint64_t rowMin = 0u;
        for (const auto& p : e.props) {
            rowMin += ascii ? 1u : (p.isList ? p.countType.bytes : p.type.bytes);
        }
        minBytes += static_cast<uint64_t>(e.count) * rowMin;
    }
    if (minBytes > byteLen - offset) {
        setLastError("Truncated PLY elements"); return 0u;
    }

    auto slot = std::make_unique<ParsedMeshSlot>();
    slot->vertices.resize(static_cast<size_t>(ve->count) * 3u, 0.0f);
    std::vector<uint32_t> starts(static_cast<size_t>(fe->count) + 1u, 0u);
    std::vector<uint32_t> faceData;
    faceData.reserve(static_cast<size_t>(fe->count) * 3u);
    uint32_t faceCount = 0u;

    size_t cursor = offset;
    auto readScalar = [&](const ScalarSpec& spec, double& val) -> bool {
        if (ascii) {
            const char* tp = nullptr; size_t tl = 0u;
            if (!readAsciiToken(dataPtr, byteLen, cursor, tp, tl)) {
                setLastError("Truncated PLY"); return false;
            }
            if (!parseStrictDouble(tp, tl, val)) {
                setLastError("Invalid PLY scalar"); return false;
            }
        } else {
            if (cursor + spec.bytes > byteLen) {
                setLastError("Truncated PLY");
                return false;
            }
            if (!readBinaryScalar(dataPtr, byteLen, cursor, spec, le, val)) {
                setLastError("Invalid PLY scalar");
                return false;
            }
        }
        if (!spec.isFloat) {
            if (std::trunc(val) != val || val < spec.minVal || val > spec.maxVal) {
                setLastError("Invalid PLY scalar"); return false;
            }
        }
        return true;
    };

    for (const auto& e : elements) {
        for (uint32_t i = 0; i < e.count; ++i) {
            for (const auto& p : e.props) {
                if (p.isList) {
                    double nVal = 0.0;
                    if (!readScalar(p.countType, nVal)) return 0u;
                    if (nVal < 0.0 || nVal > 1000000.0) { setLastError("Invalid PLY list length"); return 0u; }
                    const uint32_t n = static_cast<uint32_t>(nVal);
                    const uint32_t startUsed = static_cast<uint32_t>(faceData.size());
                    bool valid = (n >= 3u);
                    for (uint32_t j = 0; j < n; ++j) {
                        double vVal = 0.0;
                        if (!readScalar(p.type, vVal)) return 0u;
                        if (p.isFaceIndices) {
                            if (std::trunc(vVal) != vVal || vVal < 0.0 || vVal >= static_cast<double>(ve->count)) {
                                valid = false;
                            } else if (valid) {
                                faceData.push_back(static_cast<uint32_t>(vVal));
                            }
                        }
                    }
                    if (p.isFaceIndices) {
                        if (valid) {
                            starts[faceCount] = startUsed;
                            starts[++faceCount] = static_cast<uint32_t>(faceData.size());
                        } else {
                            faceData.resize(startUsed);
                        }
                    }
                } else {
                    double vVal = 0.0;
                    if (!readScalar(p.type, vVal)) return 0u;
                    if (p.xyzAxis >= 0) {
                        const float f = static_cast<float>(vVal);
                        if (!std::isfinite(f)) { setLastError("PLY coordinate exceeds Float32 range"); return 0u; }
                        slot->vertices[static_cast<size_t>(i) * 3u + static_cast<size_t>(p.xyzAxis)] = f;
                    }
                }
            }
        }
    }

    slot->indices.reserve(static_cast<size_t>(faceCount) * 3u);
    std::vector<uint32_t> localTris;
    for (uint32_t f = 0; f < faceCount; ++f) {
        const uint32_t s0 = starts[f], s1 = starts[f + 1u];
        const uint32_t len = s1 - s0;
        const uint32_t* ids = faceData.data() + s0;
        if (len == 3u) {
            if (ids[0] != ids[1] && ids[1] != ids[2] && ids[0] != ids[2]) {
                slot->indices.push_back(ids[0]); slot->indices.push_back(ids[1]); slot->indices.push_back(ids[2]);
            }
        } else if (len > 3u) {
            if (triangulatePolygon3D(slot->vertices.data(), ids, len, localTris)) {
                for (uint32_t li : localTris) slot->indices.push_back(ids[li]);
            } else {
                for (uint32_t j = 1u; j + 1u < len; ++j) {
                    const uint32_t a = ids[0], b = ids[j], c = ids[j + 1u];
                    if (a != b && b != c && a != c) {
                        slot->indices.push_back(a); slot->indices.push_back(b); slot->indices.push_back(c);
                    }
                }
            }
        }
    }
    if (slot->indices.empty()) {
        setLastError("PLY has no valid polygon faces"); return 0u;
    }
    return storeParsedMesh(std::move(slot));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_parse_vtk(const uint8_t* dataPtr, uint32_t byteLen) {
    setLastError("");
    if (!dataPtr || byteLen == 0u || !readableRange(dataPtr, byteLen, 1u)) {
        setLastError("Truncated VTK");
        return 0u;
    }
    size_t at = 0u;
    auto readLine = [&](std::string_view& out) -> bool {
        if (at >= byteLen) { setLastError("Truncated VTK"); return false; }
        const void* nl = std::memchr(dataPtr + at, '\n', byteLen - at);
        const size_t end = nl ? static_cast<size_t>(static_cast<const uint8_t*>(nl) - dataPtr) : byteLen;
        out = trimWS(std::string_view(reinterpret_cast<const char*>(dataPtr + at), end - at));
        at = std::min<size_t>(end + 1u, byteLen);
        return true;
    };
    auto readNonEmpty = [&](std::string_view& out) -> bool {
        do { if (!readLine(out)) return false; } while (out.empty());
        return true;
    };

    std::string_view line0, line1, line2, line3;
    if (!readLine(line0)) return 0u;
    // Match /^# vtk DataFile Version (\d+(?:\.\d+)?)$/i
    double version = 0.0;
    {
        const std::string_view prefix = "# vtk datafile version ";
        if (line0.size() <= prefix.size()) { setLastError("Invalid VTK signature"); return 0u; }
        for (size_t i = 0; i < prefix.size(); ++i) {
            char c = line0[i];
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            if (c != prefix[i]) { setLastError("Invalid VTK signature"); return 0u; }
        }
        const std::string_view verStr = line0.substr(prefix.size());
        bool dotSeen = false;
        if (verStr.empty() || verStr[0] < '0' || verStr[0] > '9') { setLastError("Invalid VTK signature"); return 0u; }
        for (size_t i = 0; i < verStr.size(); ++i) {
            const char c = verStr[i];
            if (c == '.') {
                if (dotSeen || i + 1u >= verStr.size()) { setLastError("Invalid VTK signature"); return 0u; }
                dotSeen = true;
            } else if (c < '0' || c > '9') {
                setLastError("Invalid VTK signature"); return 0u;
            }
        }
        if (!parseStrictDouble(verStr.data(), verStr.size(), version)) { setLastError("Invalid VTK signature"); return 0u; }
    }
    if (!readLine(line1) || !readLine(line2)) return 0u;
    const bool binary = (line2 == "BINARY");
    if (!binary && line2 != "ASCII") { setLastError("Invalid VTK encoding"); return 0u; }
    if (!readNonEmpty(line3)) return 0u;
    if (line3 != "DATASET POLYDATA") { setLastError("VTK requires POLYDATA"); return 0u; }

    auto parseCount = [&](std::string_view s, uint32_t& out) -> bool {
        if (s.empty()) { setLastError("Invalid VTK count"); return false; }
        for (char c : s) if (c < '0' || c > '9') { setLastError("Invalid VTK count"); return false; }
        int64_t v = 0;
        if (!parseStrictInt64(s.data(), s.size(), v) || v < 0 || v > 100000000 || static_cast<uint64_t>(v) > byteLen) {
            setLastError("Invalid VTK count"); return false;
        }
        out = static_cast<uint32_t>(v);
        return true;
    };

    auto readScalar = [&](const ScalarSpec& spec, double& val) -> bool {
        if (spec.type == ScalarType::Invalid) { setLastError("Unsupported VTK scalar type"); return false; }
        if (binary) {
            if (at + spec.bytes > byteLen) { setLastError("Truncated VTK array"); return false; }
            if (!readBinaryScalar(dataPtr, byteLen, at, spec, false /* big-endian */, val)) {
                setLastError("Invalid VTK scalar"); return false;
            }
        } else {
            const char* tp = nullptr; size_t tl = 0u;
            if (!readAsciiToken(dataPtr, byteLen, at, tp, tl)) { setLastError("Truncated VTK array"); return false; }
            if (!parseStrictDouble(tp, tl, val)) { setLastError("Invalid VTK scalar"); return false; }
        }
        if (!spec.isFloat && (std::trunc(val) != val || std::abs(val) > 9007199254740991.0)) {
            setLastError("Invalid VTK scalar"); return false;
        }
        return true;
    };

    auto slot = std::make_unique<ParsedMeshSlot>();
    bool hasVertices = false;
    uint32_t vertCount = 0u;
    std::vector<std::string_view> tok;
    std::vector<uint32_t> cellIds;
    std::vector<uint32_t> localTris;

    auto emitCell = [&](bool surface, bool isPolygons) {
        if (!surface) return;
        const size_t len = cellIds.size();
        if (len < 3u || len > 1000000u) return;
        if (isPolygons) {
            if (len == 3u) {
                const uint32_t a = cellIds[0], b = cellIds[1], c = cellIds[2];
                if (a != b && b != c && a != c) {
                    slot->indices.push_back(a); slot->indices.push_back(b); slot->indices.push_back(c);
                }
            } else if (triangulatePolygon3D(slot->vertices.data(), cellIds.data(), len, localTris)) {
                for (uint32_t li : localTris) slot->indices.push_back(cellIds[li]);
            } else {
                for (size_t j = 1u; j + 1u < len; ++j) {
                    const uint32_t a = cellIds[0], b = cellIds[j], c = cellIds[j + 1u];
                    if (a != b && b != c && a != c) {
                        slot->indices.push_back(a); slot->indices.push_back(b); slot->indices.push_back(c);
                    }
                }
            }
        } else {
            for (size_t j = 2u; j < len; ++j) {
                const uint32_t a = cellIds[j - 2u + (j & 1u)];
                const uint32_t b = cellIds[j - 1u - (j & 1u)];
                const uint32_t c = cellIds[j];
                if (a != b && b != c && a != c) {
                    slot->indices.push_back(a); slot->indices.push_back(b); slot->indices.push_back(c);
                }
            }
        }
    };

    const ScalarSpec intSpec = parseVtkScalarType("int");
    while (at < byteLen) {
        std::string_view text;
        if (!readLine(text)) return 0u;
        if (text.empty()) continue;
        splitWS(text, tok);
        if (tok.empty()) continue;
        const std::string_view kind = tok[0];
        if (kind == "POINT_DATA" || kind == "CELL_DATA") break;
        if (kind == "POINTS") {
            if (tok.size() < 3u) { setLastError("Invalid VTK points"); return 0u; }
            uint32_t n = 0u;
            if (!parseCount(tok[1], n)) return 0u;
            const ScalarSpec sp = parseVtkScalarType(tok[2]);
            if (hasVertices || n == 0u || sp.type == ScalarType::Invalid ||
                static_cast<uint64_t>(n) * 3u * (binary ? sp.bytes : 1u) > byteLen - at) {
                setLastError("Invalid VTK points"); return 0u;
            }
            hasVertices = true;
            vertCount = n;
            slot->vertices.resize(static_cast<size_t>(n) * 3u);
            for (size_t i = 0; i < slot->vertices.size(); ++i) {
                double val = 0.0;
                if (!readScalar(sp, val)) return 0u;
                const float f = static_cast<float>(val);
                if (!std::isfinite(f)) { setLastError("VTK coordinate exceeds Float32 range"); return 0u; }
                slot->vertices[i] = f;
            }
        } else if (kind == "POLYGONS" || kind == "TRIANGLE_STRIPS" || kind == "LINES" || kind == "VERTICES") {
            if (!hasVertices) { setLastError("VTK cells precede points"); return 0u; }
            if (tok.size() < 3u) { setLastError("Invalid VTK count"); return 0u; }
            uint32_t n = 0u, size = 0u;
            if (!parseCount(tok[1], n) || !parseCount(tok[2], size)) return 0u;
            const bool isPolygons = (kind == "POLYGONS");
            const bool surface = isPolygons || (kind == "TRIANGLE_STRIPS");
            if (version >= 5.0) {
                std::string_view hline;
                if (!readNonEmpty(hline)) return 0u;
                std::vector<std::string_view> htok;
                splitWS(hline, htok);
                if (htok.size() < 2u || htok[0] != "OFFSETS" || n == 0u) { setLastError("Invalid VTK offsets"); return 0u; }
                const ScalarSpec offSpec = parseVtkScalarType(htok[1]);
                if (offSpec.type == ScalarType::Invalid) { setLastError("Invalid VTK offsets"); return 0u; }
                std::vector<uint32_t> offsets(n);
                for (uint32_t i = 0; i < n; ++i) {
                    double v = 0.0;
                    if (!readScalar(offSpec, v)) return 0u;
                    if (std::trunc(v) != v || v < 0.0 || v > static_cast<double>(size) ||
                        (i > 0u && static_cast<uint32_t>(v) < offsets[i - 1u])) {
                        setLastError("Invalid VTK offset"); return 0u;
                    }
                    offsets[i] = static_cast<uint32_t>(v);
                }
                if (offsets[0] != 0u || offsets[n - 1u] != size) { setLastError("Invalid VTK offsets extent"); return 0u; }
                std::string_view cline;
                if (!readNonEmpty(cline)) return 0u;
                std::vector<std::string_view> ctok;
                splitWS(cline, ctok);
                if (ctok.size() < 2u || ctok[0] != "CONNECTIVITY") { setLastError("Invalid VTK connectivity"); return 0u; }
                const ScalarSpec connSpec = parseVtkScalarType(ctok[1]);
                if (connSpec.type == ScalarType::Invalid) { setLastError("Invalid VTK connectivity"); return 0u; }
                for (uint32_t i = 1u; i < n; ++i) {
                    const uint32_t len = offsets[i] - offsets[i - 1u];
                    if (len > 1000000u) { setLastError("VTK cell too large"); return 0u; }
                    cellIds.clear();
                    bool valid = true;
                    for (uint32_t j = 0; j < len; ++j) {
                        double v = 0.0;
                        if (!readScalar(connSpec, v)) return 0u;
                        if (std::trunc(v) != v || v < 0.0 || v >= static_cast<double>(vertCount)) valid = false;
                        else if (valid) cellIds.push_back(static_cast<uint32_t>(v));
                    }
                    if (valid) emitCell(surface, isPolygons);
                }
            } else {
                uint64_t consumed = 0u;
                for (uint32_t i = 0; i < n; ++i) {
                    double lenVal = 0.0;
                    if (!readScalar(intSpec, lenVal)) return 0u;
                    if (std::trunc(lenVal) != lenVal || lenVal < 0.0 || lenVal > 1000000.0 ||
                        consumed + static_cast<uint64_t>(lenVal) + 1u > size) {
                        setLastError("Invalid VTK cell size"); return 0u;
                    }
                    const uint32_t len = static_cast<uint32_t>(lenVal);
                    cellIds.clear();
                    bool valid = true;
                    for (uint32_t j = 0; j < len; ++j) {
                        double v = 0.0;
                        if (!readScalar(intSpec, v)) return 0u;
                        if (std::trunc(v) != v || v < 0.0 || v >= static_cast<double>(vertCount)) valid = false;
                        else if (valid) cellIds.push_back(static_cast<uint32_t>(v));
                    }
                    consumed += static_cast<uint64_t>(len) + 1u;
                    if (valid) emitCell(surface, isPolygons);
                }
                if (consumed != size) { setLastError("Invalid VTK cell extent"); return 0u; }
            }
        } else if (kind == "FIELD") {
            if (tok.size() < 3u) { setLastError("Invalid VTK field"); return 0u; }
            uint32_t n = 0u;
            if (!parseCount(tok[2], n)) return 0u;
            for (uint32_t i = 0; i < n; ++i) {
                std::string_view fline;
                if (!readNonEmpty(fline)) return 0u;
                std::vector<std::string_view> ftok;
                splitWS(fline, ftok);
                if (ftok.size() < 4u) { setLastError("Invalid VTK field"); return 0u; }
                uint32_t c0 = 0u, c1 = 0u;
                if (!parseCount(ftok[1], c0) || !parseCount(ftok[2], c1)) return 0u;
                const uint64_t total = static_cast<uint64_t>(c0) * static_cast<uint64_t>(c1);
                if (total > byteLen - at) { setLastError("Invalid VTK field"); return 0u; }
                const ScalarSpec fsp = parseVtkScalarType(ftok[3]);
                for (uint64_t j = 0; j < total; ++j) {
                    double tmp = 0.0;
                    if (!readScalar(fsp, tmp)) return 0u;
                }
            }
        } else if (kind == "METADATA") {
            std::string_view mline;
            while (at < byteLen) {
                if (!readLine(mline)) return 0u;
                if (mline.empty()) break;
            }
        } else if (hasVertices && !slot->indices.empty()) {
            break;
        } else {
            setLastError("Unsupported VTK geometry directive: " + std::string(kind));
            return 0u;
        }
    }

    if (!hasVertices || slot->indices.empty()) {
        setLastError("VTK has no surface cells"); return 0u;
    }
    return storeParsedMesh(std::move(slot));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_parse_obj(const uint8_t* dataPtr, uint32_t byteLen) {
    setLastError("");
    if (!dataPtr || byteLen == 0u || !readableRange(dataPtr, byteLen, 1u)) {
        setLastError("OBJ has no polygon faces");
        return 0u;
    }

    // Handle backslash line continuations \\\r?\n -> ' ' (only copy if present)
    std::vector<uint8_t> normalized;
    const char* src = reinterpret_cast<const char*>(dataPtr);
    size_t srcLen = byteLen;
    {
        bool hasCont = false;
        for (size_t i = 0; i + 1u < byteLen; ++i) {
            if (dataPtr[i] == '\\' && (dataPtr[i + 1u] == '\n' ||
                                       (dataPtr[i + 1u] == '\r' && i + 2u < byteLen && dataPtr[i + 2u] == '\n'))) {
                hasCont = true;
                break;
            }
        }
        if (hasCont) {
            normalized.reserve(byteLen);
            for (size_t i = 0; i < byteLen; ++i) {
                if (dataPtr[i] == '\\') {
                    if (i + 1u < byteLen && dataPtr[i + 1u] == '\n') {
                        normalized.push_back(' '); i += 1u; continue;
                    }
                    if (i + 2u < byteLen && dataPtr[i + 1u] == '\r' && dataPtr[i + 2u] == '\n') {
                        normalized.push_back(' '); i += 2u; continue;
                    }
                }
                normalized.push_back(dataPtr[i]);
            }
            src = reinterpret_cast<const char*>(normalized.data());
            srcLen = normalized.size();
        }
    }

    struct RawPos { float x, y, z; uint8_t valid; };
    struct RawUv  { float u, v; uint8_t valid; };

    std::vector<RawPos> positions;
    std::vector<RawUv>  texcoords;
    std::vector<int32_t> vertRemap;
    std::string_view activeMtl, previousMtl;
    bool withUV = false;

    auto slot = std::make_unique<ParsedMeshSlot>();
    auto& ranges = slot->ranges;
    auto keepName = [&](std::string_view name) {
        const WasmObjName ref{static_cast<uint32_t>(slot->names.size()), static_cast<uint32_t>(name.size())};
        slot->names.append(name);
        return ref;
    };
    std::vector<std::string_view> tok;
    struct FaceCorner { uint32_t v; bool hasUv; float u, tv; };
    std::vector<FaceCorner> polygon;
    std::vector<uint32_t> polyVerts;
    std::vector<uint32_t> localTris;

    auto resolveIdx = [](std::string_view s, size_t len) -> int64_t {
        if (s.empty()) return -1;
        int64_t n = 0;
        if (!parseStrictInt64(s.data(), s.size(), n) || n == 0) return -1;
        const int64_t idx = n < 0 ? static_cast<int64_t>(len) + n : n - 1;
        if (idx < 0 || static_cast<uint64_t>(idx) >= len) return -1;
        return idx;
    };

    size_t pos = 0u;
    while (pos < srcLen) {
        const void* nl = std::memchr(src + pos, '\n', srcLen - pos);
        const size_t end = nl ? static_cast<size_t>(static_cast<const char*>(nl) - src) : srcLen;
        std::string_view raw(src + pos, end - pos);
        pos = nl ? (end + 1u) : srcLen;

        // Strip comment '#'
        const size_t hashPos = raw.find('#');
        if (hashPos != std::string_view::npos) raw = raw.substr(0u, hashPos);
        const std::string_view line = trimWS(raw);
        if (line.empty()) continue;

        splitWS(line, tok);
        if (tok.empty()) continue;
        const std::string_view kind = tok[0];

        if (kind == "v") {
            double x = 0, y = 0, z = 0;
            if (tok.size() >= 4u &&
                parseStrictDouble(tok[1].data(), tok[1].size(), x) &&
                parseStrictDouble(tok[2].data(), tok[2].size(), y) &&
                parseStrictDouble(tok[3].data(), tok[3].size(), z)) {
                const float fx = static_cast<float>(x), fy = static_cast<float>(y), fz = static_cast<float>(z);
                if (std::isfinite(fx) && std::isfinite(fy) && std::isfinite(fz)) {
                    positions.push_back({fx, fy, fz, 1u});
                } else {
                    positions.push_back({0.0f, 0.0f, 0.0f, 0u});
                }
            } else {
                positions.push_back({0.0f, 0.0f, 0.0f, 0u});
            }
        } else if (kind == "vt") {
            double u = 0, v = 0;
            if (tok.size() >= 3u &&
                parseStrictDouble(tok[1].data(), tok[1].size(), u) &&
                parseStrictDouble(tok[2].data(), tok[2].size(), v)) {
                const float fu = static_cast<float>(u), fv = static_cast<float>(1.0 - v);
                if (std::isfinite(fu) && std::isfinite(fv)) {
                    texcoords.push_back({fu, fv, 1u});
                } else {
                    texcoords.push_back({0.0f, 0.0f, 0u});
                }
            } else {
                texcoords.push_back({0.0f, 0.0f, 0u});
            }
        } else if (kind == "mtllib") {
            if (line.size() > 6u) {
                const std::string_view name = trimWS(line.substr(6u));
                if (!name.empty()) slot->libraries.push_back(keepName(name));
            }
        } else if (kind == "usemtl") {
            activeMtl = line.size() > 6u ? trimWS(line.substr(6u)) : std::string_view{};
        } else if (kind == "f") {
            if (tok.size() < 4u) continue;
            polygon.clear();
            bool ok = true;
            for (size_t i = 1u; i < tok.size(); ++i) {
                const std::string_view part = tok[i];
                const size_t s1 = part.find('/');
                const std::string_view f0 = (s1 == std::string_view::npos) ? part : part.substr(0u, s1);
                const int64_t pi = resolveIdx(f0, positions.size());
                if (pi < 0 || !positions[static_cast<size_t>(pi)].valid) { ok = false; break; }
                bool hasT = false;
                float tu = 0.0f, tv = 0.0f;
                if (s1 != std::string_view::npos) {
                    const size_t s2 = part.find('/', s1 + 1u);
                    const std::string_view f1 = (s2 == std::string_view::npos)
                        ? part.substr(s1 + 1u)
                        : part.substr(s1 + 1u, s2 - s1 - 1u);
                    if (!f1.empty()) {
                        const int64_t ti = resolveIdx(f1, texcoords.size());
                        if (ti >= 0 && texcoords[static_cast<size_t>(ti)].valid) {
                            hasT = true;
                            tu = texcoords[static_cast<size_t>(ti)].u;
                            tv = texcoords[static_cast<size_t>(ti)].v;
                        }
                    }
                }
                polygon.push_back({static_cast<uint32_t>(pi), hasT, tu, tv});
            }
            if (!ok) continue;

            if (vertRemap.size() < positions.size()) vertRemap.resize(positions.size(), -1);
            polyVerts.resize(polygon.size());
            for (size_t i = 0; i < polygon.size(); ++i) {
                if (polygon[i].hasUv && !withUV) {
                    withUV = true;
                    slot->uv.assign(slot->indices.size() * 2u, 0.0f);
                }
                const uint32_t origP = polygon[i].v;
                int32_t mapped = vertRemap[origP];
                if (mapped < 0) {
                    mapped = static_cast<int32_t>(slot->vertices.size() / 3u);
                    vertRemap[origP] = mapped;
                    slot->vertices.push_back(positions[origP].x);
                    slot->vertices.push_back(positions[origP].y);
                    slot->vertices.push_back(positions[origP].z);
                }
                polygon[i].v = static_cast<uint32_t>(mapped);
                polyVerts[i] = static_cast<uint32_t>(mapped);
            }

            const uint32_t triStart = static_cast<uint32_t>(slot->indices.size() / 3u);
            if (!triangulatePolygon3D(slot->vertices.data(), polyVerts.data(), polyVerts.size(), localTris)) {
                localTris.clear();
                for (uint32_t k = 1u; k + 1u < polyVerts.size(); ++k) {
                    if (polyVerts[0] != polyVerts[k] && polyVerts[k] != polyVerts[k + 1u] && polyVerts[0] != polyVerts[k + 1u]) {
                        localTris.push_back(0u); localTris.push_back(k); localTris.push_back(k + 1u);
                    }
                }
            }
            for (uint32_t li : localTris) {
                slot->indices.push_back(polygon[li].v);
                if (withUV) {
                    slot->uv.push_back(polygon[li].hasUv ? polygon[li].u : 0.0f);
                    slot->uv.push_back(polygon[li].hasUv ? polygon[li].tv : 0.0f);
                }
            }
            const uint32_t added = static_cast<uint32_t>(slot->indices.size() / 3u) - triStart;
            if (added > 0u && !activeMtl.empty()) {
                if (!ranges.empty() && previousMtl == activeMtl &&
                    ranges.back().start + ranges.back().count == triStart) {
                    ranges.back().count += added;
                } else {
                    ranges.push_back({triStart, added, keepName(activeMtl)});
                    previousMtl = activeMtl;
                }
            }
        }
    }

    if (slot->indices.empty()) {
        setLastError("OBJ has no polygon faces");
        return 0u;
    }

    return storeParsedMesh(std::move(slot));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_parse_stl(const uint8_t* dataPtr, uint32_t byteLen) {
    setLastError("");
    if (!dataPtr || byteLen < 15u || !readableRange(dataPtr, byteLen, 1u)) {
        setLastError("STL file is too short.");
        return 0u;
    }

    auto slot = std::make_unique<ParsedMeshSlot>();
    std::string error;
    if (!frame::io::decodeStlGeometry({dataPtr, byteLen}, 1.0, frame::io::StlPolicy::WebImport,
                                      slot->stlPositions, slot->indices, &error)) {
        setLastError(error.c_str());
        return 0u;
    }
    return storeParsedMesh(std::move(slot));
}

FRAME_WASM_EXPORT const WasmParsedMeshHeader* frame_wasm_parsed_mesh_header(uint32_t handle) {
    auto it = gParsedMeshes.find(handle);
    return it != gParsedMeshes.end() ? &it->second->header : nullptr;
}

FRAME_WASM_EXPORT void frame_wasm_parsed_mesh_free(uint32_t handle) {
    gParsedMeshes.erase(handle);
}

// =============================================================================
// Shared C++23 Adaptive Spline Sampling & Organic Edge Density Exports
// =============================================================================

static bool loadCp12(const double* cp12, frame::Vec3d out[4]) {
    if (!cp12 || !readableRange(cp12, 12u, sizeof(double), alignof(double))) return false;
    for (int i = 0; i < 4; ++i) {
        out[i] = {cp12[3 * i], cp12[3 * i + 1], cp12[3 * i + 2]};
        if (!std::isfinite(out[i].x) || !std::isfinite(out[i].y) || !std::isfinite(out[i].z)) return false;
    }
    return true;
}

// One in-place scratch row, in millimetres. The input is A, ha, hb, B.
// Copy back the split point, four local handle vectors and the clamped t.
FRAME_WASM_EXPORT uint32_t frame_wasm_spline_split(double* row, double t, uint32_t hasMotionFrames) {
    if (hasMotionFrames > 1u || !readableRange(row, 16u, sizeof(double), alignof(double))) return 0u;
    auto get = [&](size_t i) { return frame::Vec3d{row[i], row[i + 1], row[i + 2]}; };
    frame::spline_authoring::SplitSpan split;
    if (!frame::spline_authoring::splitSpan(get(0), get(3), get(6), get(9), t, 1.0,
                                             hasMotionFrames != 0u, split)) return 0u;
    auto put = [&](size_t i, frame::Vec3d v) { row[i] = v.x; row[i + 1] = v.y; row[i + 2] = v.z; };
    put(0, split.point); put(3, split.leftA); put(6, split.leftB);
    put(9, split.rightA); put(12, split.rightB);
    row[15] = split.t;
    return 1u;
}

// One contiguous scratch block: compact [a,b] indices, vertex-rim ordinals
// (only for projection), then the exact SPL1 cell section.
FRAME_WASM_EXPORT uint32_t frame_wasm_spline_boundaries(uint32_t* rows, uint32_t bytes,
        uint32_t vertices, uint32_t segments, uint32_t vertexCells, uint32_t version) {
    const uint64_t words = uint64_t(segments) * 2 + vertexCells;
    if (version < 3 || version > UINT16_MAX || words * 4 + 4 > bytes ||
        !readableRange(rows, bytes, 1u, alignof(uint32_t))) return 0u;
    const size_t start = static_cast<size_t>(words);
    return frame::resolveSplineCells(vertices, {rows, size_t(segments)*2}, static_cast<uint16_t>(version),
        {reinterpret_cast<uint8_t*>(rows+start), bytes - start*4},
        {rows + size_t(segments)*2, vertexCells}) ? 1u : 0u;
}

// Compact local endpoint pairs in, ordered copy slots and flags out.
FRAME_WASM_EXPORT uint32_t frame_wasm_spline_copy_plan(uint32_t* rows, uint32_t count) {
    if (!count || !readableRange(rows, count, 2u * sizeof(uint32_t), alignof(uint32_t))) return 0u;
    return frame::spline_authoring::planSplineCopies({rows, size_t(count) * 2}) ? 1u : 0u;
}

// Hard and Equal need no strings, vertex positions or unselected handles.
// Rows in spline scratch are [selection slot, hb/ha/in/out, x, y, z].
FRAME_WASM_EXPORT uint32_t frame_wasm_spline_tangent_ends(double* rows, uint32_t count, uint32_t hard) {
    if (!count || hard > 1 || !readableRange(rows, count, 5u * sizeof(double), alignof(double))) return 0u;
    using namespace frame::spline_authoring;
    const auto mode = hard ? TangentMode::Hard : TangentMode::Equal;
    constexpr double epsilon = 1e-12; // millimetres
    std::vector<frame::Vec3d> values(count);
    std::unordered_map<uint32_t, TangentStar> stars;
    stars.reserve(count / 2);
    bool freeEnds = false;
    for (uint32_t i = 0; i < count; ++i) {
        const auto* r = rows + 5u * i;
        if (!(r[0] >= 0 && r[0] <= UINT32_MAX && std::trunc(r[0]) == r[0]) ||
            !(r[1] >= 0 && r[1] <= 3 && std::trunc(r[1]) == r[1]) ||
            !std::isfinite(r[2]) || !std::isfinite(r[3]) || !std::isfinite(r[4])) return 0u;
        const auto side = static_cast<uint32_t>(r[1]);
        if (side >= 2) freeEnds = true;
        else if (freeEnds) return 0u;
        values[i] = {r[2], r[3], r[4]};
        stars[static_cast<uint32_t>(r[0])].add(values[i], (side & 1u) != 0, side < 2, mode, epsilon);
    }
    for (auto& entry : stars) entry.second.finish(epsilon);
    for (const auto& h : values) {
        if (!std::isfinite(h.x) || !std::isfinite(h.y) || !std::isfinite(h.z)) return 0u;
        rows[2] = h.x; rows[3] = h.y; rows[4] = h.z;
        rows += 5;
    }
    return 1u;
}

// In-place Float64 triples in the existing spline scratch area. Each row
// carries the previous driver, current driver and one unselected sibling.
FRAME_WASM_EXPORT uint32_t frame_wasm_spline_carry_handles(double* rows, uint32_t count) {
    if (!count || !readableRange(rows, count, 9u * sizeof(double), alignof(double))) return 0u;
    for (uint32_t i = 0; i < count; ++i, rows += 9) {
        for (unsigned j = 0; j < 9; ++j) if (!std::isfinite(rows[j])) return 0u;
        const frame::spline_authoring::TangentCarry carry(
            {rows[0], rows[1], rows[2]}, {rows[3], rows[4], rows[5]}, 1.0);
        const auto v = carry.apply({rows[6], rows[7], rows[8]});
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) return 0u;
        rows[6] = v.x;
        rows[7] = v.y;
        rows[8] = v.z;
    }
    return 1u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_is_straight(const double* cp12) {
    frame::Vec3d cp[4];
    if (!loadCp12(cp12, cp)) return 0u;
    return frame::spline_sampling::isStraightCubicCp(cp) ? 1u : 0u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_stationary_params(const double* cp12, double* outT, uint32_t cap) {
    setLastError("");
    frame::Vec3d cp[4];
    if (!loadCp12(cp12, cp)) {
        setLastError("Invalid cubic control points");
        return 0u;
    }
    std::vector<double> roots;
    frame::spline_sampling::stationaryParameters(cp, roots);
    const uint32_t count = static_cast<uint32_t>(std::min<size_t>(roots.size(), UINT32_MAX));
    const uint32_t writeCount = std::min(count, cap);
    if (writeCount > 0u) {
        if (!outT || !readableRange(outT, writeCount, sizeof(double), alignof(double))) {
            setLastError("Invalid stationary parameter output buffer");
            return 0u;
        }
        std::memcpy(outT, roots.data(), static_cast<size_t>(writeCount) * sizeof(double));
    }
    return count;
}

FRAME_WASM_EXPORT double frame_wasm_spline_turn_integral(const double* cp12, double lo, double hi, double tol) {
    frame::Vec3d cp[4];
    if (!loadCp12(cp12, cp) || !std::isfinite(lo) || !std::isfinite(hi) || !std::isfinite(tol) || tol <= 0.0) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    return frame::spline_sampling::splineTurnIntegral(cp, lo, hi, tol);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_adaptive_breaks(const double* cp12,
                                                             double angleDeg,
                                                             double* outT,
                                                             uint8_t* outFlags,
                                                             uint32_t cap) {
    setLastError("");
    frame::Vec3d cp[4];
    if (!loadCp12(cp12, cp)) {
        setLastError("Invalid cubic control points");
        return 0u;
    }
    std::vector<frame::spline_sampling::AdaptiveBreak> breaks;
    if (!frame::spline_sampling::adaptiveCubicBreaks(cp, angleDeg, breaks)) {
        setLastError("Adaptive cubic break calculation failed");
        return 0u;
    }
    const uint32_t count = static_cast<uint32_t>(std::min<size_t>(breaks.size(), UINT32_MAX));
    const uint32_t writeCount = std::min(count, cap);
    if (writeCount > 0u) {
        if (!outT || !outFlags ||
            !readableRange(outT, writeCount, sizeof(double), alignof(double)) ||
            !readableRange(outFlags, writeCount, sizeof(uint8_t), 1u)) {
            setLastError("Invalid adaptive break output buffer");
            return 0u;
        }
        for (uint32_t i = 0; i < writeCount; ++i) {
            outT[i] = breaks[i].t;
            outFlags[i] = breaks[i].flags;
        }
    }
    return count;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_organic_edge_density_one(double dx, double dy, double dz,
                                                               double ax, double ay, double az,
                                                               double bx, double by, double bz,
                                                               double* out16) {
    if (!out16 || !readableRange(out16, frame::spline_sampling::kOrganicDensitySteps, sizeof(double), alignof(double))) {
        setLastError("Invalid organic edge density output buffer");
        return 0u;
    }
    frame::spline_sampling::computeOrganicEdgeDensity(dx, dy, dz, ax, ay, az, bx, by, bz, out16);
    return 1u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_organic_edge_density_pack(const float* verts,
                                                                uint32_t vertCount,
                                                                float* edges,
                                                                uint32_t edgeCount,
                                                                uint32_t start,
                                                                uint32_t end) {
    setLastError("");
    if (start >= end || edgeCount == 0u) return 1u;
    if (end > edgeCount) {
        setLastError("Organic edge density range exceeds edge count");
        return 0u;
    }
    const size_t vertsFloats = static_cast<size_t>(vertCount) * 4u;
    const size_t edgesFloats = static_cast<size_t>(edgeCount) * (8u + frame::spline_sampling::kOrganicDensitySteps);
    if (!verts || !edges ||
        vertCount > std::numeric_limits<size_t>::max() / (4u * sizeof(float)) ||
        edgeCount > std::numeric_limits<size_t>::max() / ((8u + frame::spline_sampling::kOrganicDensitySteps) * sizeof(float)) ||
        !readableRange(verts, vertsFloats, sizeof(float), alignof(float)) ||
        !readableRange(edges, edgesFloats, sizeof(float), alignof(float))) {
        setLastError("Invalid organic edge density buffer");
        return 0u;
    }
    if (!frame::spline_sampling::packOrganicEdgeDensities(verts, vertCount, edges, edgeCount, start, end)) {
        setLastError("Organic edge density vertex index out of range");
        return 0u;
    }
    return 1u;
}

// =============================================================================
// Shared C++23 Spline Profile Primitives ("SPR1") & Cage Resolver ("CGR1"/"CGO1")
// =============================================================================
namespace {

struct WireBufWriter {
    std::vector<uint8_t> data;
    void u8v(uint8_t v) { data.push_back(v); }
    void u32v(uint32_t v) {
        const size_t at = data.size();
        data.resize(at + 4u);
        std::memcpy(data.data() + at, &v, 4u);
    }
    void i32v(int32_t v) {
        const size_t at = data.size();
        data.resize(at + 4u);
        std::memcpy(data.data() + at, &v, 4u);
    }
    void f64v(double v) {
        const size_t at = data.size();
        data.resize(at + 8u);
        std::memcpy(data.data() + at, &v, 8u);
    }
    void str(std::string_view s) {
        u32v(static_cast<uint32_t>(s.size()));
        if (!s.empty()) {
            const size_t at = data.size();
            data.resize(at + s.size());
            std::memcpy(data.data() + at, s.data(), s.size());
        }
    }
    void tag(const char t[4]) {
        const size_t at = data.size();
        data.resize(at + 4u);
        std::memcpy(data.data() + at, t, 4u);
    }
};

struct WireBufReader {
    const uint8_t* ptr = nullptr;
    size_t len = 0;
    size_t pos = 0;
    bool need(size_t n) const { return n <= len - pos; }
    bool canReadCount(uint32_t count, size_t minBytes) const { return minBytes > 0u && count <= (len - pos) / minBytes; }
    bool u8v(uint8_t& v) { if (!need(1u)) return false; v = ptr[pos++]; return true; }
    bool u32v(uint32_t& v) { if (!need(4u)) return false; std::memcpy(&v, ptr + pos, 4u); pos += 4u; return true; }
    bool i32v(int32_t& v) { if (!need(4u)) return false; std::memcpy(&v, ptr + pos, 4u); pos += 4u; return true; }
    bool f32v(float& v) { if (!need(4u)) return false; std::memcpy(&v, ptr + pos, 4u); pos += 4u; return true; }
    bool f64v(double& v) { if (!need(8u)) return false; std::memcpy(&v, ptr + pos, 8u); pos += 8u; return true; }
    bool str(std::string& out) {
        uint32_t n = 0;
        if (!u32v(n) || !need(n)) return false;
        out.assign(reinterpret_cast<const char*>(ptr + pos), n);
        pos += n;
        return true;
    }
    bool tag(const char t[4]) {
        if (!need(4u) || std::memcmp(ptr + pos, t, 4u) != 0) return false;
        pos += 4u;
        return true;
    }
};

bool parseCgr1(const uint8_t* ptr, uint32_t len, frame::SplineCageData& cage, frame::cage_resolver::ResolveOptions& opts, std::string& prevKeyStorage, bool& okPrev) {
    okPrev = false;
    WireBufReader r{ptr, len, 0};
    if (!r.tag("CGR1")) return false;
    uint32_t approx = 10, flags = 0, vCount = 0, sCount = 0, qCount = 0;
    if (!r.u32v(approx) || !r.u32v(flags) || !r.u32v(vCount) || !r.u32v(sCount) || !r.u32v(qCount)) return false;
    if (!r.f64v(opts.tolerance) || !r.u32v(opts.curveSamples) || !r.u32v(opts.maxCycleVisits) ||
        !r.u32v(opts.maxCandidates) || !r.u32v(opts.maxSearchNodes)) return false;
    if (flags & 1u) {
        if (!r.str(prevKeyStorage)) return false;
        opts.previousSelectionKey = prevKeyStorage;
        okPrev = true;
    }
    cage = frame::SplineCageData{};
    cage.approxAngle = static_cast<double>(approx);
    if (!r.canReadCount(vCount, 28u) || !r.canReadCount(sCount, 65u) || !r.canReadCount(qCount, 9u)) return false;
    cage.vertices.reserve(vCount);
    for (uint32_t i = 0; i < vCount; ++i) {
        frame::SplineVertex v{};
        if (!r.str(v.id) || !r.f64v(v.pos.x) || !r.f64v(v.pos.y) || !r.f64v(v.pos.z)) return false;
        cage.vertices.push_back(std::move(v));
    }
    cage.segments.reserve(sCount);
    for (uint32_t i = 0; i < sCount; ++i) {
        frame::SplineSegment s{};
        uint8_t sflags = 0;
        double segApprox = 0.0;
        if (!r.u32v(s.a) || !r.u32v(s.b) || !r.u8v(sflags) || !r.f64v(segApprox) ||
            !r.f64v(s.ha.x) || !r.f64v(s.ha.y) || !r.f64v(s.ha.z) ||
            !r.f64v(s.hb.x) || !r.f64v(s.hb.y) || !r.f64v(s.hb.z)) return false;
        if (sflags & 1u) { s.hasBoundary = true; s.boundary = true; }
        if (sflags & 2u) { s.hasSoft = true; s.soft = true; }
        if (sflags & 4u) s.approxAngle = segApprox;
        cage.segments.push_back(std::move(s));
    }
    cage.sequences.reserve(qCount);
    for (uint32_t i = 0; i < qCount; ++i) {
        frame::SplineSequence q{};
        uint8_t closed = 0;
        uint32_t segLen = 0;
        if (!r.u8v(closed) || !r.u32v(q.first) || !r.u32v(segLen) || !r.canReadCount(segLen, 4u)) return false;
        q.closed = (closed != 0u);
        q.segments.resize(segLen);
        for (uint32_t j = 0; j < segLen; ++j) {
            if (!r.u32v(q.segments[j])) return false;
        }
        cage.sequences.push_back(std::move(q));
    }
    return true;
}

void writeResolvedCellList(WireBufWriter& w, const std::vector<frame::cage_resolver::ResolvedCell>& list) {
    w.u32v(static_cast<uint32_t>(list.size()));
    for (const auto& c : list) {
        w.u32v(c.id);
        uint8_t fl = (c.planar ? 1u : 0u) | (c.hasArea ? 2u : 0u);
        w.u8v(fl);
        w.u32v(c.sides);
        w.f64v(c.hasArea ? c.area : 0.0);
        w.u32v(static_cast<uint32_t>(c.loops.size()));
        for (const auto& lp : c.loops) {
            w.u32v(static_cast<uint32_t>(lp.size()));
            for (const auto& ref : lp) {
                w.u32v(ref.edge);
                w.u8v(ref.reversed ? 1u : 0u);
            }
        }
    }
}

void writeU32Vec(WireBufWriter& w, const std::vector<uint32_t>& v) {
    w.u32v(static_cast<uint32_t>(v.size()));
    for (uint32_t x : v) w.u32v(x);
}

void writeCgo1(WireBufWriter& w, const frame::cage_resolver::ResolveResult& res) {
    w.tag("CGO1");
    w.u8v(static_cast<uint8_t>(res.status));
    w.u8v((res.sourceClosed ? 1u : 0u) |
          (res.reusedPrevious ? 2u : 0u) |
          (res.hasRingHardEdges ? 4u : 0u) |
          (res.diagnostics.translatedRings ? 8u : 0u));
    w.str(res.selectionKey);
    writeResolvedCellList(w, res.fills);
    writeResolvedCellList(w, res.discarded);
    writeResolvedCellList(w, res.shell);
    writeU32Vec(w, res.boundaryEdges);
    writeU32Vec(w, res.unusedEdges);
    if (res.hasRingHardEdges) writeU32Vec(w, res.ringHardEdges);
    else w.u32v(0u);

    const auto& d = res.diagnostics;
    uint32_t present = 0u;
    if (d.hasReason) present |= (1u << 0);
    if (d.hasPlanes) present |= (1u << 1);
    if (d.hasPlanarRegions) present |= (1u << 2);
    if (d.hasPlanarHoles) present |= (1u << 3);
    if (d.hasPlanarRule) present |= (1u << 4);
    if (d.hasCycleVisits) present |= (1u << 5);
    if (d.hasCycleSearchComplete) present |= (1u << 6);
    if (d.hasInternalPlanarPartitionsSkipped) present |= (1u << 7);
    if (d.hasCandidates) present |= (1u << 8);
    if (d.hasCandidateCapReached) present |= (1u << 9);
    if (d.hasSearchNodes) present |= (1u << 10);
    if (d.hasSelectionSearchComplete) present |= (1u << 11);
    if (d.hasImprovingSolutions) present |= (1u << 12);
    if (d.hasScore) present |= (1u << 13);
    if (d.hasAmbiguousSelection) present |= (1u << 14);
    if (d.hasUnresolvedBoundary) present |= (1u << 15);
    if (d.hasEulerCharacteristic) present |= (1u << 16);
    if (d.hasComponents) present |= (1u << 17);
    if (d.hasPinchedVertices) present |= (1u << 18);
    if (d.hasVertexManifold) present |= (1u << 19);
    if (d.hasGenus) present |= (1u << 20);
    w.u32v(present);

    uint32_t dflags = 0u;
    if (d.geometricIntersectionCheck) dflags |= (1u << 0);
    if (d.externalShellValidator) dflags |= (1u << 1);
    if (d.cycleSearchComplete) dflags |= (1u << 2);
    if (d.planarCycleShortcut) dflags |= (1u << 3);
    if (d.candidateCapReached) dflags |= (1u << 4);
    if (d.selectionSearchComplete) dflags |= (1u << 5);
    if (d.ambiguousSelection) dflags |= (1u << 6);
    if (d.forcedSelection) dflags |= (1u << 7);
    if (d.searchLimited) dflags |= (1u << 8);
    if (d.partial) dflags |= (1u << 9);
    if (d.selectionReused) dflags |= (1u << 10);
    if (d.vertexManifold) dflags |= (1u << 11);
    if (d.translatedRings) dflags |= (1u << 12);
    w.u32v(dflags);

    w.str(d.reason);
    w.u32v(d.maxCandidateSides);
    w.u32v(d.planes);
    w.u32v(d.planarRegions);
    w.u32v(d.planarHoles);
    w.u32v(d.cycleVisits);
    w.u32v(d.internalPlanarPartitionsSkipped);
    w.u32v(d.candidates);
    w.u32v(d.searchNodes);
    w.u32v(d.improvingSolutions);
    w.f64v(d.score);
    w.u32v(d.ignoredAmbiguousCells);
    w.u32v(d.independentSearches);
    writeU32Vec(w, d.unresolvedBoundary);
    w.i32v(d.eulerCharacteristic);
    w.u32v(d.components);
    w.u32v(d.pinchedVertices);
    w.f64v(d.genus);
    w.u32v(d.coincidentSpans);
}

uint32_t packCgo1(const frame::cage_resolver::ResolveResult& res) {
    WireBufWriter w;
    writeCgo1(w, res);
    return storeBytesResult(std::move(w.data));
}

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_primitive(uint32_t kind,
                                                       const double* params11,
                                                       const char* pulleyProfilePtr,
                                                       uint32_t pulleyProfileLen,
                                                       double approxAngle,
                                                       uint32_t applyOffset) {
    setLastError("");
    if (kind < 1u || kind > 7u || !params11 || !readableRange(params11, 11u, sizeof(double), alignof(double))) {
        setLastError("Invalid spline primitive parameters");
        return 0u;
    }
    if (pulleyProfileLen > 0u && (!pulleyProfilePtr || !readableRange(pulleyProfilePtr, pulleyProfileLen, 1u, 1u))) {
        setLastError("Invalid spline primitive text/profile buffer");
        return 0u;
    }
    frame::spline_primitives::ProfileParams pp{};
    pp.w = params11[0];
    pp.h = params11[1];
    pp.diameter = params11[2];
    pp.faces = params11[3];
    pp.startDiameter = params11[4];
    pp.endDiameter = params11[5];
    pp.turns = params11[6];
    pp.pitch = params11[7];
    pp.teeth = params11[8];
    pp.moduleMm = params11[9];
    pp.boreDiameter = params11[10];
    if (kind == 7u) {
        if (pulleyProfileLen > 0u) pp.text.assign(pulleyProfilePtr, pulleyProfileLen);
        else pp.text.clear();
        pp.textHeight = (std::isfinite(params11[0]) && params11[0] > 0.0) ? params11[0] : 100.0;
    } else if (pulleyProfileLen > 0u) {
        pp.pulleyProfile.assign(pulleyProfilePtr, pulleyProfileLen);
    }
    pp.approximation = approxAngle;
    pp.applyAuthoredOriginOffset = (applyOffset != 0u);
    pp.outputScale = 1.0;

    frame::spline_primitives::BuiltPrimitive built;
    std::string err;
    if (!frame::spline_primitives::buildProfilePrimitive(
            static_cast<frame::spline_primitives::ProfileKind>(kind), pp, built, &err)) {
        setLastError(err.empty() ? "Spline primitive build failed" : err);
        return 0u;
    }

    WireBufWriter w;
    w.tag("SPR1");
    w.u32v(static_cast<uint32_t>(built.cage.version));
    w.u32v(static_cast<uint32_t>(built.cage.approxAngle));
    w.u32v(built.cage.nextId);
    w.u32v(static_cast<uint32_t>(built.cage.vertices.size()));
    w.u32v(static_cast<uint32_t>(built.cage.segments.size()));
    w.u32v(static_cast<uint32_t>(built.cage.sequences.size()));
    for (size_t i = 0; i < built.cage.vertices.size(); ++i) {
        w.u32v(built.vertexIdNums[i]);
        const auto& p = built.cage.vertices[i].pos;
        w.f64v(p.x); w.f64v(p.y); w.f64v(p.z);
    }
    for (size_t i = 0; i < built.cage.segments.size(); ++i) {
        const auto& s = built.cage.segments[i];
        w.u32v(built.segmentIdNums[i]);
        w.u32v(built.vertexIdNums[s.a]);
        w.u32v(built.vertexIdNums[s.b]);
        w.u8v((s.hasSoft && s.soft) ? 1u : 0u);
        w.f64v(s.ha.x); w.f64v(s.ha.y); w.f64v(s.ha.z);
        w.f64v(s.hb.x); w.f64v(s.hb.y); w.f64v(s.hb.z);
    }
    for (size_t i = 0; i < built.cage.sequences.size(); ++i) {
        const auto& q = built.cage.sequences[i];
        w.u32v(built.sequenceIdNums[i]);
        w.u8v(q.closed ? 1u : 0u);
        w.u32v(q.first == frame::kInvalidU32 ? 0xffffffffu : built.vertexIdNums[q.first]);
        w.u32v(static_cast<uint32_t>(q.segments.size()));
        for (uint32_t si : q.segments) w.u32v(built.segmentIdNums[si]);
    }
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_cage_resolve(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid cage resolve input buffer");
        return 0u;
    }
    frame::SplineCageData cage;
    frame::cage_resolver::ResolveOptions opts{};
    std::string prevKey;
    bool hasPrev = false;
    if (!parseCgr1(inPtr, inLen, cage, opts, prevKey, hasPrev)) {
        setLastError("Malformed CGR1 cage payload");
        return 0u;
    }
    frame::cage_resolver::ResolveResult res;
    std::string err;
    if (!frame::cage_resolver::resolveCage(cage, opts, res, &err)) {
        setLastError(err.empty() ? "Cage resolve failed" : err);
        return 0u;
    }
    return packCgo1(res);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_cage_translated_rings(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid translated rings input buffer");
        return 0u;
    }
    frame::SplineCageData cage;
    frame::cage_resolver::ResolveOptions opts{};
    std::string prevKey;
    bool hasPrev = false;
    if (!parseCgr1(inPtr, inLen, cage, opts, prevKey, hasPrev)) {
        setLastError("Malformed CGR1 cage payload");
        return 0u;
    }
    frame::cage_resolver::ResolveResult res;
    if (!frame::cage_resolver::resolveTranslatedRingCells(cage, res)) {
        WireBufWriter w;
        w.tag("CGN0");
        return storeBytesResult(std::move(w.data));
    }
    return packCgo1(res);
}

// =============================================================================
// Shared C++23 Cubic Fit, Planar Outline & Spline Generators
// Protocols: CFT1/CFO1, OLP1/OLO1/OLR1, OLA1/OLP2, SGI1/SGO1/SGN0
// =============================================================================
namespace {

constexpr size_t kMaxSplineLruEntries = 8u;
constexpr size_t kMaxSplineLruBytes = 16u * 1024u * 1024u;

struct OutlineSlot {
    uint32_t handle = 0u;
    size_t bytes = 0u;
    std::unique_ptr<frame::spline_outline::PreparedOutline> prepared;
};

struct ExtrusionPlanSlot {
    uint32_t token = 0u;
    size_t bytes = 0u;
    std::string profileKey; // Empty for orderedExtrusion
    std::unique_ptr<frame::spline_generators::ExtrusionPlan> plan;
};

std::vector<OutlineSlot> gOutlines; // Ordered LRU (front = oldest, back = newest)
size_t gOutlineBytes = 0u;
uint32_t gNextOutlineHandle = 1u;

std::vector<ExtrusionPlanSlot> gExtrusionPlans; // Ordered LRU (front = oldest, back = newest)
size_t gExtrusionPlanBytes = 0u;
uint32_t gNextExtrusionToken = 1u;

void writeRawBytes(WireBufWriter& w, const void* ptr, size_t n) {
    if (n == 0u) return;
    const size_t at = w.data.size();
    w.data.resize(at + n);
    std::memcpy(w.data.data() + at, ptr, n);
}

void writeF32(WireBufWriter& w, float v) {
    writeRawBytes(w, &v, 4u);
}

bool readI32(WireBufReader& r, int32_t& v) {
    if (!r.need(4u)) return false;
    std::memcpy(&v, r.ptr + r.pos, 4u);
    r.pos += 4u;
    return true;
}

size_t estimateOutlineBytes(const frame::spline_outline::PreparedOutline& p) {
    size_t b = sizeof(p);
    for (const auto& path : p.paths) {
        b += path.curves.size() * (sizeof(frame::spline_outline::OutlineInputCurve) + 16u);
    }
    for (const auto& poly : p.polylines) {
        b += poly.p.size() * sizeof(frame::Vec2d) + poly.traces.size() * 64u;
    }
    for (const auto& cl : p.closed) {
        b += cl.p.size() * sizeof(frame::Vec2d) + cl.traces.size() * 64u;
    }
    b += p.source.size() * (sizeof(frame::spline_outline::OutlineSourceCurve) + 32u);
    return b;
}

void writeOutlineStats(WireBufWriter& w, const frame::spline_outline::OutlineStats& s) {
    w.f64v(static_cast<double>(s.disjointGroups));
    w.f64v(static_cast<double>(s.inputEdges));
    w.f64v(static_cast<double>(s.pairTests));
    w.f64v(static_cast<double>(s.crossings));
    w.u32v(s.fitCompactions);
    w.u32v(s.fitRefinements);
    w.u32v(s.inwardHandleShrinks);
    w.f64v(s.sourceMergeTolerance);
    w.str(s.backend);
    w.u32v(s.inputCurves);
    w.u32v(s.outputCurves);
    w.u32v(s.outputContours);
    w.f64v(s.fitTolerance);
    w.f64v(s.sampleTolerance);
    w.f64v(s.milliseconds);
    w.str(s.fixedCubicMethod);
    w.u32v(s.fixedCubicRefined);
    w.u32v(s.fixedCubicSnapped);
    w.f64v(s.fixedCubicProbeError);
    w.u32v(s.fixedCubicRejectedContours);
}

void writeCage(WireBufWriter& w, const frame::SplineCageData& c) {
    w.u32v(static_cast<uint32_t>(c.version));
    w.u32v(c.nextId);
    w.f64v(c.approxAngle);
    w.u32v(static_cast<uint32_t>(c.vertices.size()));
    for (const auto& v : c.vertices) {
        w.str(v.id);
        w.f64v(v.pos.x); w.f64v(v.pos.y); w.f64v(v.pos.z);
    }
    w.u32v(static_cast<uint32_t>(c.segments.size()));
    for (const auto& s : c.segments) {
        w.str(s.id);
        w.u32v(s.a);
        w.u32v(s.b);
        uint8_t fl = 0u;
        if (s.hasSoft) fl |= 1u;
        if (s.soft) fl |= 2u;
        if (s.hasBoundary) fl |= 4u;
        if (s.boundary) fl |= 8u;
        if (s.approxAngle.has_value()) fl |= 16u;
        w.u8v(fl);
        if (s.approxAngle.has_value()) w.f64v(*s.approxAngle);
        w.f64v(s.ha.x); w.f64v(s.ha.y); w.f64v(s.ha.z);
        w.f64v(s.hb.x); w.f64v(s.hb.y); w.f64v(s.hb.z);
        w.str(s.sequence);
    }
    w.u32v(static_cast<uint32_t>(c.sequences.size()));
    for (const auto& q : c.sequences) {
        w.str(q.id);
        w.u8v(q.closed ? 1u : 0u);
        w.u32v(q.first == frame::kInvalidU32 ? 0xffffffffu : q.first);
        w.u32v(static_cast<uint32_t>(q.segments.size()));
        for (uint32_t si : q.segments) w.u32v(si);
    }
    w.u32v(static_cast<uint32_t>(c.freeHandles.size()));
    for (const auto& fh : c.freeHandles) {
        w.u32v(fh.vertex);
        w.f64v(fh.in.x); w.f64v(fh.in.y); w.f64v(fh.in.z);
        w.f64v(fh.out.x); w.f64v(fh.out.y); w.f64v(fh.out.z);
    }
}

bool readCage(WireBufReader& r, frame::SplineCageData& c, std::string* rawSliceOut = nullptr) {
    const size_t startPos = r.pos;
    c = {};
    uint32_t ver = 4u, vCount = 0u, sCount = 0u, qCount = 0u, fhCount = 0u;
    if (!r.u32v(ver) || !r.u32v(c.nextId) || !r.f64v(c.approxAngle) || !std::isfinite(c.approxAngle)) return false;
    c.version = static_cast<uint16_t>(ver);
    if (!r.u32v(vCount) || vCount > 2000000u || !r.canReadCount(vCount, 28u)) return false;
    c.vertices.reserve(vCount);
    for (uint32_t i = 0; i < vCount; ++i) {
        frame::SplineVertex v{};
        if (!r.str(v.id) || !r.f64v(v.pos.x) || !r.f64v(v.pos.y) || !r.f64v(v.pos.z)) return false;
        if (!std::isfinite(v.pos.x) || !std::isfinite(v.pos.y) || !std::isfinite(v.pos.z)) return false;
        c.vertices.push_back(std::move(v));
    }
    if (!r.u32v(sCount) || sCount > 4000000u || !r.canReadCount(sCount, 61u)) return false;
    c.segments.reserve(sCount);
    for (uint32_t i = 0; i < sCount; ++i) {
        frame::SplineSegment s{};
        uint8_t fl = 0u;
        if (!r.str(s.id) || !r.u32v(s.a) || !r.u32v(s.b) || !r.u8v(fl)) return false;
        if (s.a >= vCount || s.b >= vCount) return false;
        s.hasSoft = (fl & 1u) != 0u;
        s.soft = (fl & 2u) != 0u;
        s.hasBoundary = (fl & 4u) != 0u;
        s.boundary = (fl & 8u) != 0u;
        if (fl & 16u) {
            double ang = 0.0;
            if (!r.f64v(ang) || !std::isfinite(ang)) return false;
            s.approxAngle = ang;
        }
        if (!r.f64v(s.ha.x) || !r.f64v(s.ha.y) || !r.f64v(s.ha.z) ||
            !r.f64v(s.hb.x) || !r.f64v(s.hb.y) || !r.f64v(s.hb.z) || !r.str(s.sequence)) return false;
        if (!std::isfinite(s.ha.x) || !std::isfinite(s.ha.y) || !std::isfinite(s.ha.z) ||
            !std::isfinite(s.hb.x) || !std::isfinite(s.hb.y) || !std::isfinite(s.hb.z)) return false;
        c.segments.push_back(std::move(s));
    }
    if (!r.u32v(qCount) || qCount > 2000000u || !r.canReadCount(qCount, 13u)) return false;
    c.sequences.reserve(qCount);
    for (uint32_t i = 0; i < qCount; ++i) {
        frame::SplineSequence q{};
        uint8_t closed = 0u;
        uint32_t first = 0xffffffffu, segLen = 0u;
        if (!r.str(q.id) || !r.u8v(closed) || !r.u32v(first) || !r.u32v(segLen) ||
            segLen > 4000000u || !r.canReadCount(segLen, 4u)) return false;
        if (first != 0xffffffffu && first >= vCount) return false;
        q.closed = (closed != 0u);
        q.first = (first == 0xffffffffu) ? frame::kInvalidU32 : first;
        q.segments.resize(segLen);
        for (uint32_t j = 0; j < segLen; ++j) {
            if (!r.u32v(q.segments[j]) || q.segments[j] >= sCount) return false;
        }
        c.sequences.push_back(std::move(q));
    }
    if (!r.u32v(fhCount) || fhCount > 2000000u || !r.canReadCount(fhCount, 52u)) return false;
    c.freeHandles.reserve(fhCount);
    for (uint32_t i = 0; i < fhCount; ++i) {
        frame::SplineFreeHandle fh{};
        if (!r.u32v(fh.vertex) || fh.vertex >= vCount ||
            !r.f64v(fh.in.x) || !r.f64v(fh.in.y) || !r.f64v(fh.in.z) ||
            !r.f64v(fh.out.x) || !r.f64v(fh.out.y) || !r.f64v(fh.out.z)) return false;
        c.freeHandles.push_back(fh);
    }
    if (rawSliceOut) {
        rawSliceOut->assign(reinterpret_cast<const char*>(r.ptr + startPos), r.pos - startPos);
    }
    return true;
}

void writeResolvedPlan(WireBufWriter& w, const frame::spline_generators::GeneratedCellPlan& p) {
    uint8_t fl = 0u;
    if (p.sourceClosed) fl |= 1u;
    if (p.hasSweepRows) fl |= 2u;
    if (p.cycleSearchComplete) fl |= 4u;
    if (p.candidateCapReached) fl |= 8u;
    if (p.hasSelectionSearchComplete) fl |= 16u;
    if (p.selectionSearchComplete) fl |= 32u;
    if (p.hasForcedSelection) fl |= 64u;
    if (p.forcedSelection) fl |= 128u;
    uint8_t fl2 = 0u;
    if (p.hasGeometricIntersectionCheck) fl2 |= 1u;
    if (p.geometricIntersectionCheck) fl2 |= 2u;
    w.u8v(fl);
    w.u8v(fl2);
    w.str(p.status);
    w.str(p.generatedFamily);
    w.str(p.planarRule);
    w.u32v(p.generatedCells);
    w.u32v(p.constructionSources);
    w.u32v(p.independentSources);
    w.u32v(p.sweepRows);
    w.u32v(static_cast<uint32_t>(p.knownSurfaceKinds.size()));
    for (const auto& [k, v] : p.knownSurfaceKinds) { w.str(k); w.u32v(v); }
    auto writeU32Vec = [&](const std::vector<uint32_t>& vec) {
        w.u32v(static_cast<uint32_t>(vec.size()));
        for (uint32_t x : vec) w.u32v(x);
    };
    writeU32Vec(p.boundaryEdges);
    writeU32Vec(p.unusedEdges);
    writeU32Vec(p.unresolvedBoundary);
    w.u32v(static_cast<uint32_t>(p.fills.size()));
    for (const auto& f : p.fills) {
        w.str(f.id);
        uint8_t ffl = 0u;
        if (f.planar) ffl |= 1u;
        if (f.generated) ffl |= 2u;
        if (f.hasQuad) ffl |= 4u;
        if (f.hasQuad && f.quad.hasW) ffl |= 8u;
        if (f.hasQuad && f.quad.flat) ffl |= 16u;
        w.u8v(ffl);
        w.u8v(static_cast<uint8_t>(f.surfaceKind));
        w.u8v(f.gridKind);
        w.u8v(f.hasQuad ? static_cast<uint8_t>((f.quad.mode & 1u) | ((f.quad.base & 1u) << 1)) : 0u);
        w.u32v(f.sides);
        if (f.hasQuad && f.quad.hasW) {
            for (int k = 0; k < 4; ++k) w.f64v(f.quad.w[k]);
        }
        w.u32v(static_cast<uint32_t>(f.loops.size()));
        for (const auto& lp : f.loops) {
            w.u32v(static_cast<uint32_t>(lp.size()));
            for (const auto& ref : lp) {
                w.u32v(ref.edge);
                w.u8v(ref.reversed ? 1u : 0u);
            }
        }
    }
}

void writeDirectSurface(WireBufWriter& w, const frame::spline_generators::DirectExtrusionSurface& s) {
    w.u32v(s.vertexCount);
    w.u32v(s.triCount);
    w.u32v(s.cells);
    w.u32v(s.independentSources);
    w.u8v(static_cast<uint8_t>((s.profileReused ? 1u : 0u) | (s.hasLocalOrigin ? 2u : 0u)));
    writeF32(w, s.boundsMin.x); writeF32(w, s.boundsMin.y); writeF32(w, s.boundsMin.z);
    writeF32(w, s.boundsMax.x); writeF32(w, s.boundsMax.y); writeF32(w, s.boundsMax.z);
    w.u32v(static_cast<uint32_t>(s.vertices.size()));
    writeRawBytes(w, s.vertices.data(), s.vertices.size() * sizeof(float));
    w.u32v(static_cast<uint32_t>(s.indices.size()));
    writeRawBytes(w, s.indices.data(), s.indices.size() * sizeof(uint32_t));
    w.u32v(static_cast<uint32_t>(s.patchHardEdges.size()));
    if (!s.patchHardEdges.empty()) {
        writeRawBytes(w, s.patchHardEdges.data(), s.patchHardEdges.size() * sizeof(uint32_t));
    }
    if (s.hasLocalOrigin) {
        writeRawBytes(w, &s.localOriginMm.x, 8u);
        writeRawBytes(w, &s.localOriginMm.y, 8u);
        writeRawBytes(w, &s.localOriginMm.z, 8u);
    }
}

uint32_t insertExtrusionPlanLru(frame::spline_generators::ExtrusionPlan&& plan, std::string profileKey) {
    const uint32_t token = gNextExtrusionToken++;
    plan.token = token;
    const size_t bytes = plan.byteSize + profileKey.size();
    if (bytes <= kMaxSplineLruBytes) {
        gExtrusionPlans.push_back({
            token,
            bytes,
            std::move(profileKey),
            std::make_unique<frame::spline_generators::ExtrusionPlan>(std::move(plan)),
        });
        gExtrusionPlanBytes += bytes;
        while (gExtrusionPlans.size() > kMaxSplineLruEntries || gExtrusionPlanBytes > kMaxSplineLruBytes) {
            gExtrusionPlanBytes -= gExtrusionPlans.front().bytes;
            gExtrusionPlans.erase(gExtrusionPlans.begin());
        }
    }
    return token;
}

const frame::spline_generators::ExtrusionPlan* findExtrusionPlanByKey(const std::string& key) {
    if (key.empty()) return nullptr;
    for (size_t i = 0; i < gExtrusionPlans.size(); ++i) {
        if (gExtrusionPlans[i].profileKey == key) {
            if (i + 1u < gExtrusionPlans.size()) {
                ExtrusionPlanSlot slot = std::move(gExtrusionPlans[i]);
                gExtrusionPlans.erase(gExtrusionPlans.begin() + static_cast<ptrdiff_t>(i));
                gExtrusionPlans.push_back(std::move(slot));
            }
            return gExtrusionPlans.back().plan.get();
        }
    }
    return nullptr;
}

const frame::spline_generators::ExtrusionPlan* findExtrusionPlanByToken(uint32_t token) {
    if (!token) return nullptr;
    for (size_t i = 0; i < gExtrusionPlans.size(); ++i) {
        if (gExtrusionPlans[i].token == token) {
            if (i + 1u < gExtrusionPlans.size()) {
                ExtrusionPlanSlot slot = std::move(gExtrusionPlans[i]);
                gExtrusionPlans.erase(gExtrusionPlans.begin() + static_cast<ptrdiff_t>(i));
                gExtrusionPlans.push_back(std::move(slot));
            }
            return gExtrusionPlans.back().plan.get();
        }
    }
    return nullptr;
}

uint32_t packSgn0() {
    WireBufWriter w;
    w.tag("SGN0");
    return storeBytesResult(std::move(w.data));
}

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_cubic_fit(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid cubic fit input buffer");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    uint8_t dim = 0u, flags = 0u;
    int32_t iterations = 6;
    if (!r.tag("CFT1") || !r.u8v(dim) || !r.u8v(flags) || !readI32(r, iterations) || (dim != 2u && dim != 3u)) {
        setLastError("Malformed CFT1 header");
        return 0u;
    }
    const bool hasSeed = (flags & 1u) != 0u;
    std::array<double, 2> seed{};
    uint32_t sampleCount = 0u;
    WireBufWriter w;
    w.tag("CFO1");
    w.u8v(dim);
    if (dim == 2u) {
        frame::Vec2d p0{}, p3{}, ta{}, tb{};
        if (!r.f64v(p0.x) || !r.f64v(p0.y) || !r.f64v(p3.x) || !r.f64v(p3.y) ||
            !r.f64v(ta.x) || !r.f64v(ta.y) || !r.f64v(tb.x) || !r.f64v(tb.y)) {
            setLastError("Malformed CFT1 2D endpoints");
            return 0u;
        }
        if (hasSeed && (!r.f64v(seed[0]) || !r.f64v(seed[1]))) {
            setLastError("Malformed CFT1 2D seed");
            return 0u;
        }
        if (!r.u32v(sampleCount) || sampleCount > 1000000u) {
            setLastError("Invalid CFT1 sample count");
            return 0u;
        }
        std::vector<frame::spline_outline::CubicFitSample2D> samples(sampleCount);
        for (uint32_t i = 0; i < sampleCount; ++i) {
            if (!r.f64v(samples[i].p.x) || !r.f64v(samples[i].p.y) ||
                !r.f64v(samples[i].t) || !r.f64v(samples[i].w)) {
                setLastError("Truncated CFT1 2D samples");
                return 0u;
            }
        }
        const auto res = frame::spline_outline::fitCubic2D(p0, p3, ta, tb, samples, iterations, hasSeed, seed);
        for (int k = 0; k < 4; ++k) { w.f64v(res.cp[k].x); w.f64v(res.cp[k].y); }
        w.f64v(res.lengths[0]); w.f64v(res.lengths[1]);
        w.f64v(res.maxError); w.f64v(res.rmsError);
    } else {
        frame::Vec3d p0{}, p3{}, ta{}, tb{};
        if (!r.f64v(p0.x) || !r.f64v(p0.y) || !r.f64v(p0.z) ||
            !r.f64v(p3.x) || !r.f64v(p3.y) || !r.f64v(p3.z) ||
            !r.f64v(ta.x) || !r.f64v(ta.y) || !r.f64v(ta.z) ||
            !r.f64v(tb.x) || !r.f64v(tb.y) || !r.f64v(tb.z)) {
            setLastError("Malformed CFT1 3D endpoints");
            return 0u;
        }
        if (hasSeed && (!r.f64v(seed[0]) || !r.f64v(seed[1]))) {
            setLastError("Malformed CFT1 3D seed");
            return 0u;
        }
        if (!r.u32v(sampleCount) || sampleCount > 1000000u) {
            setLastError("Invalid CFT1 sample count");
            return 0u;
        }
        std::vector<frame::spline_outline::CubicFitSample3D> samples(sampleCount);
        for (uint32_t i = 0; i < sampleCount; ++i) {
            if (!r.f64v(samples[i].p.x) || !r.f64v(samples[i].p.y) || !r.f64v(samples[i].p.z) ||
                !r.f64v(samples[i].t) || !r.f64v(samples[i].w)) {
                setLastError("Truncated CFT1 3D samples");
                return 0u;
            }
        }
        const auto res = frame::spline_outline::fitCubic3D(p0, p3, ta, tb, samples, iterations, hasSeed, seed);
        for (int k = 0; k < 4; ++k) { w.f64v(res.cp[k].x); w.f64v(res.cp[k].y); w.f64v(res.cp[k].z); }
        w.f64v(res.lengths[0]); w.f64v(res.lengths[1]);
        w.f64v(res.maxError); w.f64v(res.rmsError);
    }
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_outline_prepare(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid outline prepare input buffer");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    double fitTol = -1.0;
    uint32_t pathCount = 0u;
    if (!r.tag("OLP1") || !r.f64v(fitTol) || !r.u32v(pathCount) || pathCount > 100000u) {
        setLastError("Malformed OLP1 header");
        return 0u;
    }
    std::vector<frame::spline_outline::OutlineInputPath> paths;
    paths.reserve(pathCount);
    for (uint32_t i = 0; i < pathCount; ++i) {
        uint8_t closed = 0u;
        uint32_t curveCount = 0u;
        if (!r.u8v(closed) || !r.u32v(curveCount) || curveCount > 500000u) {
            setLastError("Malformed OLP1 path");
            return 0u;
        }
        frame::spline_outline::OutlineInputPath ip;
        ip.closed = (closed != 0u);
        ip.curves.reserve(curveCount);
        for (uint32_t j = 0; j < curveCount; ++j) {
            frame::spline_outline::OutlineInputCurve ic;
            uint8_t soft = 0u;
            if (!r.str(ic.id)) { setLastError("Malformed OLP1 curve id"); return 0u; }
            for (int k = 0; k < 4; ++k) {
                if (!r.f64v(ic.cp[k].x) || !r.f64v(ic.cp[k].y) ||
                    !std::isfinite(ic.cp[k].x) || !std::isfinite(ic.cp[k].y)) {
                    setLastError("Invalid OLP1 curve control point");
                    return 0u;
                }
            }
            if (!r.u8v(soft)) { setLastError("Malformed OLP1 curve flag"); return 0u; }
            ic.soft = (soft != 0u);
            ip.curves.push_back(std::move(ic));
        }
        paths.push_back(std::move(ip));
    }

    frame::spline_outline::PreparedOutline prepared;
    std::string err;
    if (!frame::spline_outline::prepareOutline(paths, fitTol, prepared, &err)) {
        setLastError(err.empty() ? "Outline prepare failed" : err);
        return 0u;
    }

    const uint32_t handle = gNextOutlineHandle++;
    const size_t bytes = estimateOutlineBytes(prepared);
    WireBufWriter w;
    w.tag("OLO1");
    w.u32v(handle);
    w.f64v(prepared.scale);
    w.f64v(prepared.origin.x);
    w.f64v(prepared.origin.y);
    w.f64v(prepared.tol);
    w.f64v(prepared.sampleTolerance);
    writeOutlineStats(w, prepared.stats);

    gOutlines.push_back({
        handle,
        bytes,
        std::make_unique<frame::spline_outline::PreparedOutline>(std::move(prepared)),
    });
    gOutlineBytes += bytes;
    while (gOutlines.size() > kMaxSplineLruEntries || gOutlineBytes > kMaxSplineLruBytes) {
        if (gOutlines.size() <= 1u) break;
        gOutlineBytes -= gOutlines.front().bytes;
        gOutlines.erase(gOutlines.begin());
    }
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_outline_free(uint32_t handle) {
    for (size_t i = 0; i < gOutlines.size(); ++i) {
        if (gOutlines[i].handle == handle) {
            gOutlineBytes -= gOutlines[i].bytes;
            gOutlines.erase(gOutlines.begin() + static_cast<ptrdiff_t>(i));
            return 1u;
        }
    }
    return 0u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_outline_offset(uint32_t handle, double distance, double miterLimit) {
    setLastError("");
    if (!std::isfinite(distance) || !std::isfinite(miterLimit)) {
        setLastError("Outline offset parameters must be finite");
        return 0u;
    }
    size_t idx = gOutlines.size();
    for (size_t i = 0; i < gOutlines.size(); ++i) {
        if (gOutlines[i].handle == handle) { idx = i; break; }
    }
    if (idx == gOutlines.size()) {
        setLastError("OUTLINE_HANDLE_EVICTED");
        return 0u;
    }
    if (idx + 1u < gOutlines.size()) {
        OutlineSlot slot = std::move(gOutlines[idx]);
        gOutlines.erase(gOutlines.begin() + static_cast<ptrdiff_t>(idx));
        gOutlines.push_back(std::move(slot));
    }
    const auto& prepared = *gOutlines.back().prepared;
    frame::spline_outline::OutlineResult res;
    std::string err;
    if (!frame::spline_outline::offsetOutline(prepared, distance, miterLimit > 0.0 ? miterLimit : 4.0, res, &err)) {
        setLastError(err.empty() ? "Outline offset failed" : err);
        return 0u;
    }
    WireBufWriter w;
    w.tag("OLR1");
    w.u32v(static_cast<uint32_t>(res.loops.size()));
    for (const auto& loop : res.loops) {
        w.f64v(loop.area);
        w.u32v(static_cast<uint32_t>(loop.pieces.size()));
        for (const auto& pc : loop.pieces) {
            uint8_t fl = 0u;
            if (pc.straight) fl |= 1u;
            if (pc.hasSourceRange) fl |= 2u;
            if (pc.topologyTrimmed) fl |= 4u;
            w.u8v(fl);
            for (int k = 0; k < 4; ++k) { w.f64v(pc.cp[k].x); w.f64v(pc.cp[k].y); }
            for (int k = 0; k < 4; ++k) { w.f64v(pc.localCp[k].x); w.f64v(pc.localCp[k].y); }
            w.u32v(static_cast<uint32_t>(pc.points.size()));
            for (const auto& p : pc.points) { w.f64v(p.x); w.f64v(p.y); }
            w.str(pc.source);
            w.str(pc.kind);
            if (pc.hasSourceRange) { w.f64v(pc.sourceRange[0]); w.f64v(pc.sourceRange[1]); }
        }
        w.u32v(static_cast<uint32_t>(loop.polyline.size()));
        for (const auto& p : loop.polyline) { w.f64v(p.x); w.f64v(p.y); }
    }
    writeOutlineStats(w, res.stats);
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_outline_arrangement(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid outline arrangement input buffer");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    uint8_t ruleByte = 0u;
    uint32_t pathCount = 0u;
    if (!r.tag("OLA1") || !r.u8v(ruleByte) || ruleByte > 2u || !r.u32v(pathCount) || pathCount > 100000u) {
        setLastError("Malformed OLA1 header");
        return 0u;
    }
    std::vector<frame::spline_outline::OutlinePath> paths;
    paths.reserve(pathCount);
    for (uint32_t i = 0; i < pathCount; ++i) {
        uint8_t closed = 0u;
        uint32_t ptCount = 0u, trCount = 0u;
        if (!r.u8v(closed) || !r.u32v(ptCount) || ptCount > 1000000u) {
            setLastError("Malformed OLA1 path");
            return 0u;
        }
        frame::spline_outline::OutlinePath p;
        p.closed = (closed != 0u);
        p.p.resize(ptCount);
        for (uint32_t j = 0; j < ptCount; ++j) {
            if (!r.f64v(p.p[j].x) || !r.f64v(p.p[j].y) ||
                !std::isfinite(p.p[j].x) || !std::isfinite(p.p[j].y)) {
                setLastError("Invalid OLA1 point");
                return 0u;
            }
        }
        if (!r.u32v(trCount) || trCount > 1000000u) {
            setLastError("Malformed OLA1 trace count");
            return 0u;
        }
        p.traces.resize(trCount);
        for (uint32_t j = 0; j < trCount; ++j) {
            uint8_t present = 0u;
            if (!r.u8v(present)) { setLastError("Malformed OLA1 trace"); return 0u; }
            p.traces[j].present = (present != 0u);
            if (present) {
                if (!r.str(p.traces[j].id) || !r.str(p.traces[j].kind) ||
                    !r.f64v(p.traces[j].t0) || !r.f64v(p.traces[j].t1) || !r.str(p.traces[j].source)) {
                    setLastError("Malformed OLA1 trace body");
                    return 0u;
                }
            }
        }
        paths.push_back(std::move(p));
    }
    frame::spline_outline::OutlineStats stats{};
    std::vector<frame::spline_outline::OutlinePath> outLoops;
    std::string err;
    if (!frame::spline_outline::arrangement(paths, static_cast<frame::spline_outline::FillRule>(ruleByte), stats, outLoops, &err)) {
        setLastError(err.empty() ? "Outline arrangement failed" : err);
        return 0u;
    }
    WireBufWriter w;
    w.tag("OLP2");
    w.u32v(static_cast<uint32_t>(outLoops.size()));
    for (const auto& l : outLoops) {
        w.u8v(l.closed ? 1u : 0u);
        w.u32v(static_cast<uint32_t>(l.p.size()));
        for (const auto& pt : l.p) { w.f64v(pt.x); w.f64v(pt.y); }
        w.u32v(static_cast<uint32_t>(l.traces.size()));
        for (const auto& tr : l.traces) {
            w.u8v(tr.present ? 1u : 0u);
            if (tr.present) {
                w.str(tr.id);
                w.str(tr.kind);
                w.f64v(tr.t0);
                w.f64v(tr.t1);
                w.str(tr.source);
            }
        }
    }
    writeOutlineStats(w, stats);
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_generate(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid spline generate input buffer");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    uint8_t mode = 0u, kind = 0u, flags = 0u, reserved = 0u;
    frame::spline_generators::GeneratorParams params{};
    if (!r.tag("SGI1") || !r.u8v(mode) || !r.u8v(kind) || !r.u8v(flags) || !r.u8v(reserved) ||
        mode > 2u || kind > 3u ||
        !r.f64v(params.extrude.offset) || !r.f64v(params.extrude.startFillet) ||
        !r.f64v(params.extrude.endFillet) || !r.f64v(params.lathe.angleDeg)) {
        setLastError("Malformed SGI1 header");
        return 0u;
    }
    params.kind = static_cast<frame::spline_generators::GeneratorKind>(kind);
    params.direct = (flags & 1u) != 0u;
    params.extrude.startCap = (flags & 2u) != 0u;
    params.extrude.endCap = (flags & 4u) != 0u;
    params.extrude.startRound = (flags & 8u) != 0u;
    params.extrude.endRound = (flags & 16u) != 0u;
    params.lathe.hasAxis = (flags & 32u) != 0u;
    params.sweep.parallelMovement = (flags & 64u) != 0u;
    if (params.lathe.hasAxis) {
        for (int i = 0; i < 16; ++i) {
            if (!r.f64v(params.lathe.axis.m[i]) || !std::isfinite(params.lathe.axis.m[i])) {
                setLastError("Invalid SGI1 axis matrix");
                return 0u;
            }
        }
    }
    uint32_t inputCount = 0u;
    if (!r.u32v(inputCount) || inputCount > 4096u) {
        setLastError("Invalid SGI1 input count");
        return 0u;
    }
    std::vector<frame::SplineCageData> inputs(inputCount);
    std::vector<std::string> inputKeys(inputCount);
    for (uint32_t i = 0; i < inputCount; ++i) {
        if (!readCage(r, inputs[i], &inputKeys[i])) {
            setLastError("Malformed SGI1 input cage");
            return 0u;
        }
    }
    if (inputs.empty()) {
        setLastError("Choose a spline profile");
        return 0u;
    }

    std::string err;
    if (mode == 1u) { // PlanarExtrusionOnly
        frame::spline_generators::DirectExtrusionResult dr;
        const auto* cached = findExtrusionPlanByKey(inputKeys[0]);
        if (!frame::spline_generators::buildPlanarExtrusion(inputs[0], params.extrude, cached, dr, &err) || !dr.ok) {
            return packSgn0();
        }
        uint32_t token = dr.profileToken;
        if (dr.hasNewPlan) token = insertExtrusionPlanLru(std::move(dr.plan), inputKeys[0]);
        WireBufWriter w;
        w.tag("SGO1");
        w.u8v(static_cast<uint8_t>(1u | 8u | 16u | 64u)); // hasCage | hasDirectSurface | hasDelta | hasProfileToken
        writeCage(w, dr.cage);
        writeDirectSurface(w, dr.surface);
        w.f64v(dr.delta.x); w.f64v(dr.delta.y); w.f64v(dr.delta.z);
        w.u32v(token);
        return storeBytesResult(std::move(w.data));
    }

    if (mode == 2u) { // OrderedExtrusion
        frame::spline_generators::DirectExtrusionResult dr;
        if (!frame::spline_generators::buildOrderedExtrusion(inputs[0], params.extrude, dr, &err) || !dr.ok) {
            return packSgn0();
        }
        const uint32_t token = insertExtrusionPlanLru(std::move(dr.plan), std::string{});
        WireBufWriter w;
        w.tag("SGO1");
        w.u8v(static_cast<uint8_t>(8u | 16u | 32u | 64u)); // hasDirectSurface | hasDelta | hasParameters | hasProfileToken
        writeDirectSurface(w, dr.surface);
        w.f64v(dr.delta.x); w.f64v(dr.delta.y); w.f64v(dr.delta.z);
        w.u32v(static_cast<uint32_t>(dr.parameters.size()));
        writeRawBytes(w, dr.parameters.data(), dr.parameters.size() * sizeof(double));
        w.u32v(token);
        return storeBytesResult(std::move(w.data));
    }

    // mode == 0: Generate
    std::vector<const frame::spline_generators::ExtrusionPlan*> cachedPlans;
    const std::vector<const frame::spline_generators::ExtrusionPlan*>* cachedPtr = nullptr;
    if (params.kind == frame::spline_generators::GeneratorKind::Extrude && params.direct) {
        cachedPlans.resize(inputCount, nullptr);
        for (uint32_t i = 0; i < inputCount; ++i) cachedPlans[i] = findExtrusionPlanByKey(inputKeys[i]);
        cachedPtr = &cachedPlans;
    }
    frame::spline_generators::GeneratorOutput out;
    if (!frame::spline_generators::generateSplineCage(params, inputs, out, &err, cachedPtr)) {
        setLastError(err.empty() ? "Spline generation failed" : err);
        return 0u;
    }
    uint32_t token = out.profileToken;
    if (out.hasDirect && out.hasNewPlan && inputCount == 1u) {
        token = insertExtrusionPlanLru(std::move(out.newPlan), inputKeys[0]);
    }
    uint8_t rflags = 1u; // hasCage
    if (out.hasSources) rflags |= 2u;
    if (out.resolved.present) rflags |= 4u;
    if (out.hasDirect) rflags |= 8u;
    if (token != 0u) rflags |= 64u;
    WireBufWriter w;
    w.tag("SGO1");
    w.u8v(rflags);
    writeCage(w, out.cage);
    if (out.hasSources) {
        w.u32v(static_cast<uint32_t>(out.sources.size()));
        for (const auto& sc : out.sources) writeCage(w, sc);
    }
    if (out.resolved.present) writeResolvedPlan(w, out.resolved);
    if (out.hasDirect) writeDirectSurface(w, out.directSurface);
    if (token != 0u) w.u32v(token);
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_extrusion_reuse(uint32_t token, double offset, uint32_t startCap, uint32_t endCap) {
    setLastError("");
    if (!token || !std::isfinite(offset) || std::abs(offset) <= 1e-9) return packSgn0();
    const auto* plan = findExtrusionPlanByToken(token);
    if (!plan) return packSgn0();
    frame::spline_generators::DirectExtrusionSurface surface;
    if (!frame::spline_generators::buildExtrusionSurfaceFromPlan(*plan, offset, startCap != 0u, endCap != 0u, true, surface)) {
        return packSgn0();
    }
    const frame::Vec3d delta = plan->normal * offset;
    WireBufWriter w;
    w.tag("SGO1");
    w.u8v(static_cast<uint8_t>(8u | 16u)); // hasDirectSurface | hasDelta
    writeDirectSurface(w, surface);
    w.f64v(delta.x); w.f64v(delta.y); w.f64v(delta.z);
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_extrusion_plan_free(uint32_t token) {
    for (size_t i = 0; i < gExtrusionPlans.size(); ++i) {
        if (gExtrusionPlans[i].token == token) {
            gExtrusionPlanBytes -= gExtrusionPlans[i].bytes;
            gExtrusionPlans.erase(gExtrusionPlans.begin() + static_cast<ptrdiff_t>(i));
            return 1u;
        }
    }
    return 0u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_param_solid_cage(uint32_t shapeKind,
                                                       const double* params10,
                                                       const char* typePtr,
                                                       uint32_t typeLen,
                                                       const char* sizePtr,
                                                       uint32_t sizeLen,
                                                       uint32_t applyOffset) {
    setLastError("");
    if (shapeKind < 1u || shapeKind > 8u || !params10 ||
        !readableRange(params10, 10u, sizeof(double), alignof(double))) {
        setLastError("Invalid parametric solid parameters");
        return 0u;
    }
    if (typeLen > 0u && (!typePtr || !readableRange(typePtr, typeLen, 1u, 1u))) {
        setLastError("Invalid parametric solid type string");
        return 0u;
    }
    if (sizeLen > 0u && (!sizePtr || !readableRange(sizePtr, sizeLen, 1u, 1u))) {
        setLastError("Invalid parametric solid size string");
        return 0u;
    }
    frame::parametric::ParamSolidDesc desc{};
    switch (shapeKind) {
    case 1u: desc.shape = frame::SplineShapeType::Cube;     break;
    case 2u: desc.shape = frame::SplineShapeType::Cylinder; break;
    case 3u: desc.shape = frame::SplineShapeType::Tube;     break;
    case 4u: desc.shape = frame::SplineShapeType::Sphere;   break;
    case 5u: desc.shape = frame::SplineShapeType::Capsule;  break;
    case 6u: desc.shape = frame::SplineShapeType::Nut;      break;
    case 7u: desc.shape = frame::SplineShapeType::Washer;   break;
    case 8u: desc.shape = frame::SplineShapeType::Bolt;     break;
    default: setLastError("Unsupported parametric solid kind"); return 0u;
    }
    desc.unitScale      = 1.0;
    desc.sizeX          = params10[0];
    desc.sizeY          = params10[1];
    desc.sizeZ          = params10[2];
    desc.diameter       = params10[3];
    desc.outerDiameter  = params10[4];
    desc.innerDiameter  = params10[5];
    desc.height         = params10[6];
    desc.totalHeight    = params10[7];
    desc.boltLength     = params10[8];
    desc.approxAngleDeg = params10[9];
    if (typeLen > 0u) desc.hardwareType.assign(typePtr, typeLen);
    if (sizeLen > 0u) desc.hardwareSize.assign(sizePtr, sizeLen);

    frame::SplineCageData cage{};
    frame::spline_generators::GeneratedCellPlan resolved{};
    if (!frame::parametric::buildParamSolidCageUnified(
            desc, cage, &resolved, applyOffset != 0u, /*populateSourceCells=*/false)) {
        setLastError("Parametric solid cage generation failed");
        return 0u;
    }

    uint8_t rflags = 1u; // hasCage
    if (resolved.present) rflags |= 4u; // hasResolved
    WireBufWriter w;
    w.tag("SGO1");
    w.u8v(rflags);
    writeCage(w, cage);
    if (resolved.present) writeResolvedPlan(w, resolved);
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_font_control_bytes() {
    setLastError("");
    auto bytes = frame::spline_primitives::serializeEmbeddedFontControlBytes();
    return storeBytesResult(std::move(bytes));
}

// Borrow the static catalogue. Only the key and field addresses cross WASM.
// Family and size names passed back by the JS adapter already live in this module.
FRAME_WASM_EXPORT const uint32_t* frame_wasm_hardware_catalog_v1() {
    using namespace frame::parametric;
    static_assert(sizeof(HardwareSize) == 16 && offsetof(HardwareSize, lengthCount) == 12);
    static_assert(sizeof(HardwareFamily) == 40 && offsetof(HardwareFamily, order) == 16 &&
                  offsetof(HardwareFamily, point) == 28 && offsetof(HardwareFamily, angle) == 32);
    static_assert(sizeof(CarPaintPreset) == 16 && offsetof(CarPaintPreset, h) == 4);
    const auto nuts = hardwareFamilies(frame::SplineShapeType::Nut);
    const auto washers = hardwareFamilies(frame::SplineShapeType::Washer);
    const auto bolts = hardwareFamilies(frame::SplineShapeType::Bolt);
    const auto paint = carPaintPresets();
    static const uint32_t view[]{
        ptrToU32(nuts.data()), static_cast<uint32_t>(nuts.size()),
        ptrToU32(washers.data()), static_cast<uint32_t>(washers.size()),
        ptrToU32(bolts.data()), static_cast<uint32_t>(bolts.size()),
        ptrToU32(paint.data()), static_cast<uint32_t>(paint.size()),
        ptrToU32("DIN7380"), ptrToU32("T-slot swivel")
    };
    return view;
}

FRAME_WASM_EXPORT const frame::parametric::HardwareChoice* frame_wasm_hardware_choice_v1(
    uint32_t kind, const char* type, uint32_t typeLen, const char* size, uint32_t sizeLen, double length) {
    using namespace frame::parametric;
    static_assert(sizeof(HardwareChoice) == 16 && offsetof(HardwareChoice, length) == 8);
    if (kind < 6u || kind > 8u ||
        (typeLen && (!type || !readableRange(type, typeLen, 1u, 1u))) ||
        (sizeLen && (!size || !readableRange(size, sizeLen, 1u, 1u)))) {
        setLastError("Invalid hardware selection");
        return nullptr;
    }
    const auto shape = kind == 6u ? frame::SplineShapeType::Nut : kind == 7u ? frame::SplineShapeType::Washer
                                                                         : frame::SplineShapeType::Bolt;
    static HardwareChoice choice{};
    choice = chooseHardware(shape, {typeLen ? type : "", typeLen}, {sizeLen ? size : "", sizeLen}, length, true);
    return &choice;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_hardware_auto_name(uint32_t shapeKind,
                                                         const char* typePtr,
                                                         uint32_t typeLen,
                                                         const char* sizePtr,
                                                         uint32_t sizeLen,
                                                         double boltLengthMm) {
    setLastError("");
    if (typeLen > 0u && (!typePtr || !readableRange(typePtr, typeLen, 1u, 1u))) {
        setLastError("Invalid hardware type buffer");
        return 0u;
    }
    if (sizeLen > 0u && (!sizePtr || !readableRange(sizePtr, sizeLen, 1u, 1u))) {
        setLastError("Invalid hardware size buffer");
        return 0u;
    }
    frame::parametric::ParamSolidDesc desc{};
    switch (shapeKind) {
    case 6u: desc.shape = frame::SplineShapeType::Nut;    break;
    case 7u: desc.shape = frame::SplineShapeType::Washer; break;
    case 8u: desc.shape = frame::SplineShapeType::Bolt;   break;
    default: setLastError("Unsupported hardware auto-name shape kind"); return 0u;
    }
    desc.unitScale = 1.0;
    if (typeLen > 0u) desc.hardwareType.assign(typePtr, typeLen);
    if (sizeLen > 0u) desc.hardwareSize.assign(sizePtr, sizeLen);
    desc.boltLength = boltLengthMm;
    desc.exactBoltLength.record(boltLengthMm, boltLengthMm);
    const std::string name = frame::parametric::hardwareAutoName(desc);
    std::vector<uint8_t> bytes(name.begin(), name.end());
    return storeBytesResult(std::move(bytes));
}

// Replaces standalone tools/stl-simd.c affine kernel inside frame-core.wasm (WASM SIMD128 f64x2).
FRAME_WASM_EXPORT uint32_t frame_wasm_affine_transform(const float* src,
                                                       void* dst,
                                                       uint32_t vertices,
                                                       const double* matrix16,
                                                       uint32_t doubles) {
    setLastError("");
    if (vertices == 0u) return 1u;
    if (!src || !dst || !matrix16 ||
        !readableStrideRange(src, static_cast<uint64_t>(vertices), 3u, sizeof(float), alignof(float)) ||
        !readableRange(matrix16, 16u, sizeof(double), alignof(double))) {
        setLastError("Invalid affine transform input pointers");
        return 0u;
    }
    if (doubles) {
        if (!readableStrideRange(dst, static_cast<uint64_t>(vertices), 3u, sizeof(double), alignof(double))) {
            setLastError("Invalid affine transform Float64 destination");
            return 0u;
        }
    } else {
        if (!readableStrideRange(dst, static_cast<uint64_t>(vertices), 3u, sizeof(float), alignof(float))) {
            setLastError("Invalid affine transform Float32 destination");
            return 0u;
        }
    }
    float* fOut = static_cast<float*>(dst);
    double* dOut = static_cast<double*>(dst);
#ifdef __wasm_simd128__
    const v128_t a = wasm_v128_load(matrix16);
    const v128_t b = wasm_v128_load(matrix16 + 4);
    const v128_t c = wasm_v128_load(matrix16 + 8);
    const v128_t t = wasm_v128_load(matrix16 + 12);
    for (uint32_t i = 0; i < vertices; ++i) {
        const double x = static_cast<double>(src[i * 3u]);
        const double y = static_cast<double>(src[i * 3u + 1u]);
        const double z = static_cast<double>(src[i * 3u + 2u]);
        const v128_t xy = wasm_f64x2_add(
            wasm_f64x2_add(
                wasm_f64x2_add(wasm_f64x2_mul(a, wasm_f64x2_splat(x)),
                               wasm_f64x2_mul(b, wasm_f64x2_splat(y))),
                wasm_f64x2_mul(c, wasm_f64x2_splat(z))),
            t);
        const double zz = matrix16[2] * x + matrix16[6] * y + matrix16[10] * z + matrix16[14];
        if (doubles) {
            wasm_v128_store(dOut + i * 3u, xy);
            dOut[i * 3u + 2u] = zz;
        } else {
            fOut[i * 3u]      = static_cast<float>(wasm_f64x2_extract_lane(xy, 0));
            fOut[i * 3u + 1u] = static_cast<float>(wasm_f64x2_extract_lane(xy, 1));
            fOut[i * 3u + 2u] = static_cast<float>(zz);
        }
    }
#else
    for (uint32_t i = 0; i < vertices; ++i) {
        const double x = static_cast<double>(src[i * 3u]);
        const double y = static_cast<double>(src[i * 3u + 1u]);
        const double z = static_cast<double>(src[i * 3u + 2u]);
        const double ox = matrix16[0] * x + matrix16[4] * y + matrix16[8]  * z + matrix16[12];
        const double oy = matrix16[1] * x + matrix16[5] * y + matrix16[9]  * z + matrix16[13];
        const double oz = matrix16[2] * x + matrix16[6] * y + matrix16[10] * z + matrix16[14];
        if (doubles) {
            dOut[i * 3u]      = ox;
            dOut[i * 3u + 1u] = oy;
            dOut[i * 3u + 2u] = oz;
        } else {
            fOut[i * 3u]      = static_cast<float>(ox);
            fOut[i * 3u + 1u] = static_cast<float>(oy);
            fOut[i * 3u + 2u] = static_cast<float>(oz);
        }
    }
#endif
    return 1u;
}

// =============================================================================
// Phase 3a: Normal Map Kernel, Spline Line Cut, Bevel, Outline Cage, Surface Recognition
// =============================================================================

namespace {

void writeCageCells(WireBufWriter& w,
                    const frame::SplineCageData& c,
                    const std::vector<std::array<std::string, 3>>* triVerts = nullptr) {
    if (triVerts && !triVerts->empty()) {
        w.u8v(2u);
        w.u32v(static_cast<uint32_t>(triVerts->size()));
        for (const auto& t : *triVerts) {
            w.str(t[0]);
            w.str(t[1]);
            w.str(t[2]);
        }
        return;
    }
    if (!c.sourceCells.empty()) {
        w.u8v(1u);
        w.u32v(static_cast<uint32_t>(c.sourceCells.size()));
        for (const auto& cell : c.sourceCells) {
            w.u32v(static_cast<uint32_t>(cell.loops.size()));
            for (const auto& lp : cell.loops) {
                w.u32v(static_cast<uint32_t>(lp.size()));
                for (const auto& ref : lp) {
                    w.u32v(ref.edge);
                    w.u8v(ref.reversed ? 1u : 0u);
                }
            }
        }
        return;
    }
    w.u8v(0u);
}

bool readCageCells(WireBufReader& r, frame::SplineCageData& c) {
    uint8_t mode = 0u;
    if (!r.u8v(mode)) return false;
    c.sourceCells.clear();
    if (mode == 0u) return true;
    if (mode == 1u) {
        size_t used = 0;
        if (!frame::readSplineCells({r.ptr+r.pos, r.len-r.pos}, c, used)) return false;
        r.pos += used;
        return true;
    }
    if (mode == 2u) {
        uint32_t triCount = 0u;
        if (!r.u32v(triCount) || triCount > 4000000u) return false;
        std::string tmp;
        for (uint32_t i = 0; i < triCount * 3u; ++i) {
            if (!r.str(tmp)) return false;
        }
        return true;
    }
    return false;
}

void writeOutlinePlane(WireBufWriter& w, const frame::spline_outline_cage::OutlinePlane& pl) {
    w.f64v(pl.origin.x); w.f64v(pl.origin.y); w.f64v(pl.origin.z);
    w.f64v(pl.normal.x); w.f64v(pl.normal.y); w.f64v(pl.normal.z);
    w.f64v(pl.u.x);      w.f64v(pl.u.y);      w.f64v(pl.u.z);
    w.f64v(pl.v.x);      w.f64v(pl.v.y);      w.f64v(pl.v.z);
    w.f64v(pl.maxError);
    w.f64v(pl.tolerance);
    uint8_t pfl = 0u;
    if (pl.planar) pfl |= 1u;
    if (pl.collinear) pfl |= 2u;
    if (pl.hasScale) pfl |= 4u;
    w.u8v(pfl);
    if (pl.hasScale) w.f64v(pl.scale);
}

void writeOutlineAnalysis(WireBufWriter& w, const frame::spline_outline_cage::OutlineAnalysis& a) {
    w.u8v(a.ok ? 1u : 0u);
    w.str(a.reason);
    w.u32v(static_cast<uint32_t>(a.chains.size()));
    for (const auto& ch : a.chains) {
        w.u8v(ch.closed ? 1u : 0u);
        w.u32v(static_cast<uint32_t>(ch.edges.size()));
        for (const auto& e : ch.edges) {
            w.str(e.id);
            w.u8v(e.reversed ? 1u : 0u);
        }
        w.u32v(static_cast<uint32_t>(ch.vertices.size()));
        for (const auto& vid : ch.vertices) w.str(vid);
    }
    w.u8v(a.hasPlane ? 1u : 0u);
    if (a.hasPlane) writeOutlinePlane(w, a.plane);
}

struct SplineOutlineCageSlot {
    uint32_t handle = 0u;
    size_t   bytes  = 0u;
    std::unique_ptr<frame::spline_outline_cage::PreparedSplineOutline> prepared;
};

constexpr size_t kMaxSplineOutlineCageEntries = 16u;
constexpr size_t kMaxSplineOutlineCageBytes   = 32u * 1024u * 1024u;
std::vector<SplineOutlineCageSlot> gSplineOutlines;
size_t   gSplineOutlineBytes      = 0u;
uint32_t gNextSplineOutlineHandle = 1u;

size_t estimateSplineOutlineBytes(const frame::spline_outline_cage::PreparedSplineOutline& p) {
    size_t b = sizeof(p);
    if (!p.is3D) {
        b += estimateOutlineBytes(p.prepared2D);
    } else {
        for (const auto& c : p.chains3D) {
            b += sizeof(c) + c.vertices.size() * 24u;
            for (const auto& pc : c.pieces) {
                b += sizeof(pc) + pc.frames.size() * sizeof(frame::spline_outline_cage::Frame3D);
            }
        }
    }
    return b;
}

} // namespace

FRAME_WASM_EXPORT const uint32_t* frame_wasm_normal_map_presets_v1() {
    using Recipe = frame::normal_map::NormalMapRecipe;
    static_assert(sizeof(Recipe) == 96 && offsetof(Recipe, mode) == 32 &&
                  offsetof(Recipe, hasRange) == 36 && offsetof(Recipe, hasFeature) == 37 &&
                  offsetof(Recipe, gamma) == 40 && offsetof(Recipe, feature) == 64);
    const auto presets = frame::normal_map::recipes();
    static const uint32_t view[]{ptrToU32(presets.data()), static_cast<uint32_t>(presets.size())};
    return view;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_normal_map_generate(
    const uint8_t* rgbaPtr, uint32_t width, uint32_t height,
    float strength, const char* pathPtr, uint32_t pathLen) {
    setLastError("");
    if (!rgbaPtr || width == 0u || height == 0u ||
        width > 8192u || height > 8192u ||
        !readableStrideRange(rgbaPtr, static_cast<uint64_t>(width) * height, 4u, sizeof(uint8_t), 1u)) {
        setLastError("Invalid normal map input image");
        return 0u;
    }
    if (pathLen > 0u && (!pathPtr || !readableRange(pathPtr, pathLen, 1u, 1u))) {
        setLastError("Invalid normal map path hint");
        return 0u;
    }
    std::string_view hint = (pathPtr && pathLen > 0u) ? std::string_view(pathPtr, pathLen) : std::string_view{};
    std::vector<uint8_t> out;
    if (!frame::normal_map::generateDerivedNormalMapRgba8(
            std::span<const uint8_t>(rgbaPtr, static_cast<size_t>(width) * height * 4u),
            width, height, out, strength, hint) || out.empty()) {
        setLastError("Normal map generation failed");
        return 0u;
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_line_cut(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid spline line cut input buffer");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    uint8_t flags = 0u;
    if (!r.tag("SLC1") || !r.u8v(flags)) {
        setLastError("Malformed SLC1 header");
        return 0u;
    }
    frame::SplineCageData cage{};
    if (!readCage(r, cage, nullptr) || !readCageCells(r, cage)) {
        setLastError("Malformed SLC1 spline cage");
        return 0u;
    }
    frame::spline_line_cut::Options opts{};
    opts.planOnly = (flags & 8u) != 0u;
    opts.hasPlan = (flags & 16u) != 0u;
    opts.hasVisible = (flags & 32u) != 0u;
    opts.hasMotionFrames = (flags & 64u) != 0u;
    if (flags & 1u) {
        for (int i = 0; i < 16; ++i) {
            if (!r.f64v(opts.projection.frame[i]) || !std::isfinite(opts.projection.frame[i])) {
                setLastError("Invalid SLC1 projection matrix");
                return 0u;
            }
        }
        uint8_t ortho = 0u;
        if (!r.f64v(opts.projection.cx) || !r.f64v(opts.projection.cy) || !r.f64v(opts.projection.pixels) ||
            !r.u8v(ortho) || !r.f64v(opts.projection.nearPlane) || !r.f64v(opts.projection.farPlane)) {
            setLastError("Malformed SLC1 projection");
            return 0u;
        }
        opts.projection.ortho = (ortho != 0u);
        uint32_t lineCount = 0u;
        if (!r.u32v(lineCount) || lineCount > 100000u || !r.canReadCount(lineCount, 16u)) {
            setLastError("Invalid SLC1 line point count");
            return 0u;
        }
        opts.line.resize(lineCount);
        for (uint32_t i = 0; i < lineCount; ++i) {
            if (!r.f64v(opts.line[i].x) || !r.f64v(opts.line[i].y)) {
                setLastError("Malformed SLC1 line point");
                return 0u;
            }
        }
    }
    if (flags & 2u) {
        opts.hasSegmentsFilter = true;
        uint32_t cnt = 0u;
        if (!r.u32v(cnt) || cnt > 1000000u || !r.canReadCount(cnt, 4u)) { setLastError("Invalid SLC1 segments"); return 0u; }
        opts.segments.resize(cnt);
        for (uint32_t i = 0; i < cnt; ++i) if (!r.str(opts.segments[i])) { setLastError("Malformed SLC1 segment"); return 0u; }
    }
    if (flags & 4u) {
        opts.hasCellsFilter = true;
        uint32_t cnt = 0u;
        if (!r.u32v(cnt) || cnt > 1000000u || !r.canReadCount(cnt, 4u)) { setLastError("Invalid SLC1 cells"); return 0u; }
        opts.cells.resize(cnt);
        for (uint32_t i = 0; i < cnt; ++i) if (!r.u32v(opts.cells[i])) { setLastError("Malformed SLC1 cell"); return 0u; }
    }
    if (opts.hasPlan) {
        uint32_t ptCount = 0u, hitCount = 0u, brCount = 0u, holeCount = 0u;
        if (!r.u32v(ptCount) || ptCount > 1000000u || !r.canReadCount(ptCount, 24u)) { setLastError("Invalid SLC1 plan points"); return 0u; }
        opts.plan.points.resize(ptCount);
        for (uint32_t i = 0; i < ptCount; ++i) {
            if (!r.f64v(opts.plan.points[i].x) || !r.f64v(opts.plan.points[i].y) || !r.f64v(opts.plan.points[i].z)) {
                setLastError("Malformed SLC1 plan point"); return 0u;
            }
        }
        if (!r.u32v(hitCount) || hitCount > 1000000u || !r.canReadCount(hitCount, 20u)) { setLastError("Invalid SLC1 plan hits"); return 0u; }
        opts.plan.hits.resize(hitCount);
        for (uint32_t i = 0; i < hitCount; ++i) {
            auto& h = opts.plan.hits[i];
            if (!r.str(h.segmentId) || !r.f64v(h.t) || !r.str(h.vertexId) || !r.u32v(h.index) || h.index >= ptCount) {
                setLastError("Malformed SLC1 plan hit"); return 0u;
            }
        }
        if (!r.u32v(brCount) || brCount > 1000000u || !r.canReadCount(brCount, 12u)) { setLastError("Invalid SLC1 plan bridges"); return 0u; }
        opts.plan.bridges.resize(brCount);
        for (uint32_t i = 0; i < brCount; ++i) {
            auto& b = opts.plan.bridges[i];
            if (!r.u32v(b.a) || !r.u32v(b.b) || !r.u32v(b.probe) ||
                b.a >= ptCount || b.b >= ptCount || b.probe >= ptCount) {
                setLastError("Malformed SLC1 plan bridge"); return 0u;
            }
        }
        if (!r.u32v(holeCount) || holeCount > 1000000u || !r.canReadCount(holeCount, 4u)) { setLastError("Invalid SLC1 plan holes"); return 0u; }
        opts.plan.holeEdges.resize(holeCount);
        for (uint32_t i = 0; i < holeCount; ++i) {
            if (!r.str(opts.plan.holeEdges[i])) { setLastError("Malformed SLC1 plan hole"); return 0u; }
        }
    }
    if (opts.hasVisible) {
        uint32_t cnt = 0u;
        if (!r.u32v(cnt) || cnt > 2000000u || !r.canReadCount(cnt, 1u)) { setLastError("Invalid SLC1 visible array"); return 0u; }
        opts.visible.resize(cnt);
        for (uint32_t i = 0; i < cnt; ++i) if (!r.u8v(opts.visible[i])) { setLastError("Malformed SLC1 visible flag"); return 0u; }
    }

    frame::spline_line_cut::Result res{};
    std::string err;
    if (!frame::spline_line_cut::execute(cage, std::move(opts), res, &err)) {
        setLastError(err.empty() ? "Spline Line Cut failed" : err);
        return 0u;
    }

    WireBufWriter w;
    w.tag("SLCO");
    if (res.planOnly) {
        w.u8v(1u);
        w.u32v(static_cast<uint32_t>(res.plan.points.size()));
        for (const auto& p : res.plan.points) { w.f64v(p.x); w.f64v(p.y); w.f64v(p.z); }
        w.u32v(static_cast<uint32_t>(res.plan.hits.size()));
        for (const auto& h : res.plan.hits) {
            w.str(h.segmentId); w.f64v(h.t); w.str(h.vertexId); w.u32v(h.index);
        }
        w.u32v(static_cast<uint32_t>(res.plan.bridges.size()));
        for (const auto& b : res.plan.bridges) { w.u32v(b.a); w.u32v(b.b); w.u32v(b.probe); }
        w.u32v(static_cast<uint32_t>(res.plan.holeEdges.size()));
        for (const auto& he : res.plan.holeEdges) w.str(he);
    } else {
        w.u8v(2u);
        w.u8v(res.changed ? 1u : 0u);
        if (res.changed) {
            writeCage(w, res.data);
            writeCageCells(w, res.data);
        }
        w.u32v(static_cast<uint32_t>(res.vertices.size()));
        for (const auto& v : res.vertices) w.str(v);
        w.u32v(static_cast<uint32_t>(res.segments.size()));
        for (const auto& s : res.segments) w.str(s);
    }
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_bevel(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid spline bevel input buffer");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    uint8_t flags = 0u;
    frame::spline_bevel::BevelArgs args{};
    uint32_t vertCount = 0u, edgeCount = 0u;
    if (!r.tag("SBV1") || !r.u8v(flags) || !r.f64v(args.size) || !r.u32v(vertCount) || vertCount > 1000000u) {
        setLastError("Malformed SBV1 header");
        return 0u;
    }
    args.curve = (flags & 1u) != 0u;
    args.round = (flags & 2u) != 0u;
    args.vertices.resize(vertCount);
    for (uint32_t i = 0; i < vertCount; ++i) {
        if (!r.str(args.vertices[i])) { setLastError("Malformed SBV1 vertex id"); return 0u; }
    }
    if (!r.u32v(edgeCount) || edgeCount > 1000000u) { setLastError("Malformed SBV1 edge count"); return 0u; }
    args.edges.resize(edgeCount);
    for (uint32_t i = 0; i < edgeCount; ++i) {
        if (!r.str(args.edges[i])) { setLastError("Malformed SBV1 edge id"); return 0u; }
    }
    frame::SplineCageData cage{};
    if (!readCage(r, cage, nullptr) || !readCageCells(r, cage)) {
        setLastError("Malformed SBV1 spline cage");
        return 0u;
    }

    frame::spline_bevel::BevelResult res{};
    std::string err;
    if (!frame::spline_bevel::bevelCage(cage, args, res, &err)) {
        setLastError(err.empty() ? "Bevel failed" : err);
        return 0u;
    }

    WireBufWriter w;
    w.tag("SBVO");
    writeCage(w, res.data);
    writeCageCells(w, res.data);
    w.u8v(res.report.curve ? 1u : 0u);
    if (res.report.curve) {
        w.u32v(static_cast<uint32_t>(res.selection.size()));
        for (const auto& s : res.selection) w.str(s);
    }
    w.f64v(res.report.amount);
    w.f64v(res.report.limit);
    w.u32v(res.report.vertices);
    w.u32v(res.report.edges);
    w.u32v(res.report.faces);
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_outline_analyze(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid spline outline analyze buffer");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    uint8_t flags = 0u;
    if (!r.tag("SOA1") || !r.u8v(flags)) { setLastError("Malformed SOA1 header"); return 0u; }
    frame::spline_outline_cage::OutlineOptions opts{};
    if (flags & 1u) {
        frame::Vec3d n{};
        if (!r.f64v(n.x) || !r.f64v(n.y) || !r.f64v(n.z)) { setLastError("Malformed SOA1 normal"); return 0u; }
        opts.normal = n;
    }
    if (flags & 2u) {
        double tol = 0.0;
        if (!r.f64v(tol)) { setLastError("Malformed SOA1 tolerance"); return 0u; }
        opts.tolerance = tol;
    }
    uint32_t segCount = 0u;
    if (!r.u32v(segCount) || segCount > 1000000u) { setLastError("Invalid SOA1 segment count"); return 0u; }
    std::vector<std::string> segIds(segCount);
    for (uint32_t i = 0; i < segCount; ++i) {
        if (!r.str(segIds[i])) { setLastError("Malformed SOA1 segment id"); return 0u; }
    }
    frame::SplineCageData cage{};
    if (!readCage(r, cage, nullptr)) { setLastError("Malformed SOA1 cage"); return 0u; }

    const auto a = frame::spline_outline_cage::analyzeSplineOutline(cage, segIds, opts);
    WireBufWriter w;
    w.tag("SOAO");
    writeOutlineAnalysis(w, a);
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_outline_prepare(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid spline outline prepare buffer");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    uint8_t flags = 0u;
    if (!r.tag("SOP1") || !r.u8v(flags)) { setLastError("Malformed SOP1 header"); return 0u; }
    frame::spline_outline_cage::OutlineOptions opts{};
    if (flags & 1u) {
        frame::Vec3d n{};
        if (!r.f64v(n.x) || !r.f64v(n.y) || !r.f64v(n.z)) { setLastError("Malformed SOP1 normal"); return 0u; }
        opts.normal = n;
    }
    if (flags & 2u) {
        double tol = 0.0;
        if (!r.f64v(tol)) { setLastError("Malformed SOP1 tolerance"); return 0u; }
        opts.tolerance = tol;
    }
    if (flags & 4u) {
        double ft = 0.0;
        if (!r.f64v(ft)) { setLastError("Malformed SOP1 fitTolerance"); return 0u; }
        opts.fitTolerance = ft;
    }
    const bool flexible = (flags & 8u) != 0u;
    uint32_t segCount = 0u;
    if (!r.u32v(segCount) || segCount > 1000000u) { setLastError("Invalid SOP1 segment count"); return 0u; }
    std::vector<std::string> segIds(segCount);
    for (uint32_t i = 0; i < segCount; ++i) {
        if (!r.str(segIds[i])) { setLastError("Malformed SOP1 segment id"); return 0u; }
    }
    frame::SplineCageData cage{};
    if (!readCage(r, cage, nullptr)) { setLastError("Malformed SOP1 cage"); return 0u; }

    frame::spline_outline_cage::PreparedSplineOutline prep{};
    std::string err;
    const bool ok = flexible
        ? frame::spline_outline_cage::prepareSplineOutlineFlexible(cage, segIds, opts, prep, &err)
        : frame::spline_outline_cage::prepareSplineOutlinePlanar(cage, segIds, opts, prep, &err);
    if (!ok) {
        setLastError(err.empty() ? "Outline prepare failed" : err);
        return 0u;
    }

    const uint32_t handle = gNextSplineOutlineHandle++;
    const size_t bytes = estimateSplineOutlineBytes(prep);
    WireBufWriter w;
    w.tag("SOPO");
    w.u32v(handle);
    w.u8v(prep.is3D ? 1u : 0u);
    writeOutlinePlane(w, prep.plane);
    writeOutlineAnalysis(w, prep.analysis);

    gSplineOutlines.push_back({
        handle,
        bytes,
        std::make_unique<frame::spline_outline_cage::PreparedSplineOutline>(std::move(prep)),
    });
    gSplineOutlineBytes += bytes;
    while (gSplineOutlines.size() > kMaxSplineOutlineCageEntries || gSplineOutlineBytes > kMaxSplineOutlineCageBytes) {
        if (gSplineOutlines.size() <= 1u) break;
        gSplineOutlineBytes -= gSplineOutlines.front().bytes;
        gSplineOutlines.erase(gSplineOutlines.begin());
    }
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_outline_free(uint32_t handle) {
    for (size_t i = 0; i < gSplineOutlines.size(); ++i) {
        if (gSplineOutlines[i].handle == handle) {
            gSplineOutlineBytes -= gSplineOutlines[i].bytes;
            gSplineOutlines.erase(gSplineOutlines.begin() + static_cast<ptrdiff_t>(i));
            return 1u;
        }
    }
    return 0u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_outline_apply(uint32_t handle, const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid spline outline apply buffer");
        return 0u;
    }
    const frame::spline_outline_cage::PreparedSplineOutline* cached = nullptr;
    if (handle != 0u) {
        size_t idx = gSplineOutlines.size();
        for (size_t i = 0; i < gSplineOutlines.size(); ++i) {
            if (gSplineOutlines[i].handle == handle) { idx = i; break; }
        }
        if (idx == gSplineOutlines.size()) {
            setLastError("OUTLINE_CAGE_HANDLE_EVICTED");
            return 0u;
        }
        if (idx + 1u < gSplineOutlines.size()) {
            SplineOutlineCageSlot slot = std::move(gSplineOutlines[idx]);
            gSplineOutlines.erase(gSplineOutlines.begin() + static_cast<ptrdiff_t>(idx));
            gSplineOutlines.push_back(std::move(slot));
        }
        cached = gSplineOutlines.back().prepared.get();
    }

    WireBufReader r{inPtr, inLen, 0u};
    double distance = 0.0;
    uint8_t flags = 0u;
    if (!r.tag("SOX1") || !r.f64v(distance) || !r.u8v(flags)) {
        setLastError("Malformed SOX1 header");
        return 0u;
    }
    frame::spline_outline_cage::OutlineOptions opts{};
    if (flags & 1u) {
        frame::Vec3d n{};
        if (!r.f64v(n.x) || !r.f64v(n.y) || !r.f64v(n.z)) { setLastError("Malformed SOX1 normal"); return 0u; }
        opts.normal = n;
    }
    if (flags & 2u) {
        double tol = 0.0;
        if (!r.f64v(tol)) { setLastError("Malformed SOX1 tolerance"); return 0u; }
        opts.tolerance = tol;
    }
    if (flags & 4u) {
        double ft = 0.0;
        if (!r.f64v(ft)) { setLastError("Malformed SOX1 fitTolerance"); return 0u; }
        opts.fitTolerance = ft;
    }
    uint32_t segCount = 0u;
    if (!r.u32v(segCount) || segCount > 1000000u) { setLastError("Invalid SOX1 segment count"); return 0u; }
    std::vector<std::string> segIds(segCount);
    for (uint32_t i = 0; i < segCount; ++i) {
        if (!r.str(segIds[i])) { setLastError("Malformed SOX1 segment id"); return 0u; }
    }
    frame::SplineCageData cage{};
    if (!readCage(r, cage, nullptr)) { setLastError("Malformed SOX1 cage"); return 0u; }

    frame::spline_outline_cage::OutlineApplyResult res{};
    std::string err;
    if (!frame::spline_outline_cage::applySplineOutline(cage, segIds, distance, opts, cached, res, &err)) {
        setLastError(err.empty() ? "Outline apply failed" : err);
        return 0u;
    }

    WireBufWriter w;
    w.tag("SOXO");
    writeCage(w, res.data);
    w.u32v(static_cast<uint32_t>(res.generated.vertices.size()));
    for (const auto& v : res.generated.vertices) w.str(v);
    w.u32v(static_cast<uint32_t>(res.generated.segments.size()));
    for (const auto& s : res.generated.segments) w.str(s);
    w.u32v(static_cast<uint32_t>(res.generated.components.size()));
    for (const auto& c : res.generated.components) {
        w.u8v(c.closed ? 1u : 0u);
        w.u32v(static_cast<uint32_t>(c.vertices.size()));
        for (const auto& v : c.vertices) w.str(v);
        w.u32v(static_cast<uint32_t>(c.segments.size()));
        for (const auto& s : c.segments) w.str(s);
        w.u32v(static_cast<uint32_t>(c.sourceSegments.size()));
        for (const auto& s : c.sourceSegments) w.str(s);
    }
    w.u8v(res.hasPlane ? 1u : 0u);
    if (res.hasPlane) writeOutlinePlane(w, res.plane);
    if (!res.hasReport) {
        w.u8v(0u);
    } else if (!res.report.is3D) {
        w.u8v(1u);
        writeOutlineStats(w, res.report.stats2D);
    } else {
        w.u8v(2u);
        w.str(res.report.backend);
        w.u32v(res.report.inputCurves);
        w.u32v(res.report.outputCurves);
        w.u32v(res.report.offsetCurves);
        w.u32v(res.report.joinCurves);
        w.f64v(res.report.maxFitError);
        w.f64v(res.report.milliseconds);
    }
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_surface_distribute(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount,
    uint32_t count, uint32_t seed) {
    setLastError("");
    if (!posPtr || !idxPtr || vertCount == 0u || idxCount < 3u ||
        !readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, idxCount, sizeof(uint32_t), alignof(uint32_t))) {
        setLastError("Object Cloner needs nondegenerate surface triangles");
        return 0u;
    }
    if (static_cast<uint64_t>(count) * 48ull > 256ull * 1024ull * 1024ull) {
        setLastError("Distribute sample count exceeds memory limit");
        return 0u;
    }
    std::vector<double> samples6;
    std::string err;
    if (!frame::spline_outline_cage::distributeSurfacePoints(posPtr, vertCount, idxPtr, idxCount, count, seed, samples6, &err)) {
        setLastError(err.empty() ? "Surface distribute failed" : err);
        return 0u;
    }
    std::vector<uint8_t> out(samples6.size() * sizeof(double));
    if (!out.empty()) std::memcpy(out.data(), samples6.data(), out.size());
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_surface_recognize(
    const void* posPtr, uint32_t vertCount, uint32_t isF64,
    const uint32_t* idxPtr, uint32_t idxCount,
    const uint8_t* optPtr, uint32_t optLen) {
    setLastError("");
    const size_t coordWidth = isF64 ? sizeof(double) : sizeof(float);
    const size_t coordAlign = isF64 ? alignof(double) : alignof(float);
    if ((vertCount > 0u && (!posPtr || !readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, coordWidth, coordAlign))) ||
        (idxCount > 0u && (!idxPtr || !readableRange(idxPtr, idxCount, sizeof(uint32_t), alignof(uint32_t))))) {
        setLastError("Invalid surface recognition mesh buffers");
        return 0u;
    }
    frame::surface_recognition::RecognitionOptions opts{};
    if (optPtr && optLen > 0u) {
        if (!readableRange(optPtr, optLen, 1u, 1u)) {
            setLastError("Invalid surface recognition options buffer");
            return 0u;
        }
        WireBufReader r{optPtr, optLen, 0u};
        uint8_t flags = 0u;
        if (!r.tag("SRG1") || !r.u8v(flags) ||
            !r.f64v(opts.tolerance) || !r.f64v(opts.assemblyTolerance) ||
            !r.f64v(opts.featureAngle) || !r.u32v(opts.angle)) {
            setLastError("Malformed SRG1 options");
            return 0u;
        }
        opts.splitParts = (flags & 1u) != 0u;
        opts.requireComplete = (flags & 2u) != 0u;
        opts.hasGroups = (flags & 4u) != 0u;
        if (opts.hasGroups) {
            uint32_t gc = 0u;
            if (!r.u32v(gc) || gc > 4000000u) { setLastError("Invalid SRG1 groups"); return 0u; }
            opts.groups.resize(gc);
            for (uint32_t i = 0; i < gc; ++i) {
                if (!readI32(r, opts.groups[i])) { setLastError("Malformed SRG1 group entry"); return 0u; }
            }
        }
    }

    frame::surface_recognition::RecognitionResult res{};
    std::string err;
    const float*  pf32 = isF64 ? nullptr : static_cast<const float*>(posPtr);
    const double* pf64 = isF64 ? static_cast<const double*>(posPtr) : nullptr;
    if (!frame::surface_recognition::recognizeMesh(pf32, pf64, vertCount, idxPtr, idxCount, opts, res, &err)) {
        setLastError(err.empty() ? "Surface recognition failed" : err);
        return 0u;
    }

    WireBufWriter w;
    w.tag("SRGO");
    if (res.hasParts) {
        w.u8v(1u);
        w.u32v(static_cast<uint32_t>(res.parts.size()));
        for (const auto& part : res.parts) {
            writeCage(w, part.data);
            writeCageCells(w, part.data);
            w.u8v(part.closed ? 1u : 0u);
            w.u32v(static_cast<uint32_t>(part.faces.size()));
            if (!part.faces.empty()) {
                writeRawBytes(w, part.faces.data(), part.faces.size() * sizeof(uint32_t));
            }
        }
    } else if (res.hasData) {
        w.u8v(2u);
        writeCage(w, res.data);
        writeCageCells(w, res.data, res.sourceTriangleVertIds.empty() ? nullptr : &res.sourceTriangleVertIds);
    } else {
        w.u8v(0u);
    }

    const auto& rp = res.report;
    w.f64v(rp.tolerance);
    w.u32v(rp.inputTriangles);
    w.u32v(rp.unrecognizedTriangles);
    w.u32v(rp.degenerate);
    w.u32v(rp.duplicates);
    w.u32v(rp.nonManifold);
    w.u32v(rp.planes);
    w.u32v(rp.cylinders);
    w.u32v(rp.cones);
    w.u32v(rp.spheres);
    uint8_t rfl = 0u;
    if (rp.hasRevolvedBands) rfl |= 1u;
    if (rp.hasExtrudedContours) rfl |= 2u;
    if (rp.profileTolerance.has_value()) rfl |= 4u;
    if (rp.hasPlanarLoops) rfl |= 8u;
    if (rp.hasPartsCounts) rfl |= 16u;
    if (rp.candidateSurfaces.present) rfl |= 32u;
    if (rp.sourceTopology.valid) rfl |= 64u;
    w.u8v(rfl);
    if (rp.hasRevolvedBands) w.u32v(rp.revolvedBands);
    if (rp.hasExtrudedContours) w.u32v(rp.extrudedContours);
    if (rp.profileTolerance.has_value()) w.f64v(*rp.profileTolerance);
    w.u32v(rp.vertices);
    w.u32v(rp.segments);
    if (rp.hasPlanarLoops) w.u32v(rp.planarLoops);
    if (rp.hasPartsCounts) { w.u32v(rp.components); w.u32v(rp.recognizedComponents); }
    w.str(rp.fallback);
    w.u32v(rp.retainedTriangles);
    if (rp.candidateSurfaces.present) {
        w.u32v(rp.candidateSurfaces.planes);
        w.u32v(rp.candidateSurfaces.cylinders);
        w.u32v(rp.candidateSurfaces.cones);
        w.u32v(rp.candidateSurfaces.spheres);
    }
    if (rp.sourceTopology.valid) {
        w.u32v(rp.sourceTopology.components);
        writeRawBytes(w, &rp.sourceTopology.eulerCharacteristic, sizeof(int32_t));
    }
    w.u32v(static_cast<uint32_t>(rp.regions.size()));
    for (const auto& rg : rp.regions) {
        w.str(rg.kind);
        w.u32v(rg.triangles);
        w.u8v(rg.error.has_value() ? 1u : 0u);
        if (rg.error.has_value()) w.f64v(*rg.error);
    }
    w.str(rp.reason);
    w.f64v(rp.milliseconds);
    return storeBytesResult(std::move(w.data));
}

// =============================================================================
// Phase 3a-2: Earcut 2D, SurfacePatch, SurfaceBuilder, SplineSurface,
// SourceAccuracy & Canonical Spline Authoring C-ABI
// =============================================================================

namespace {

constexpr size_t kMaxSurfacePatchLruEntries = 64u;
constexpr size_t kMaxSurfacePatchLruBytes = 16u * 1024u * 1024u;

struct SurfacePatchSlot {
    uint32_t handle = 0u;
    size_t bytes = 0u;
    std::unique_ptr<frame::surface_builder::SurfacePatch> patch;
};

std::vector<SurfacePatchSlot> gSurfacePatches; // LRU: front=oldest, back=newest
size_t gSurfacePatchBytes = 0u;
uint32_t gNextSurfacePatchHandle = 1u;

size_t estimateSurfacePatchBytes(const frame::surface_builder::SurfacePatch& p) {
    size_t b = sizeof(p);
    for (const auto& s : p.sides) {
        b += s.crossField.rmf.R.size() * sizeof(double) + s.crossField.rmf.cum.size() * sizeof(double);
    }
    for (const auto& a : p.arcMaps) b += a.size() * sizeof(frame::surface_builder::ArcMapEntry);
    return b + 1024u;
}

uint32_t insertSurfacePatchLru(frame::surface_builder::SurfacePatch&& patch) {
    const uint32_t handle = gNextSurfacePatchHandle++;
    const size_t bytes = estimateSurfacePatchBytes(patch);
    gSurfacePatches.push_back({
        handle,
        bytes,
        std::make_unique<frame::surface_builder::SurfacePatch>(std::move(patch)),
    });
    gSurfacePatchBytes += bytes;
    while (gSurfacePatches.size() > kMaxSurfacePatchLruEntries || gSurfacePatchBytes > kMaxSurfacePatchLruBytes) {
        if (gSurfacePatches.size() <= 1u) break;
        gSurfacePatchBytes -= gSurfacePatches.front().bytes;
        gSurfacePatches.erase(gSurfacePatches.begin());
    }
    return handle;
}

const frame::surface_builder::SurfacePatch* touchSurfacePatch(uint32_t handle) {
    if (!handle) return nullptr;
    for (size_t i = 0; i < gSurfacePatches.size(); ++i) {
        if (gSurfacePatches[i].handle == handle) {
            if (i + 1u < gSurfacePatches.size()) {
                SurfacePatchSlot slot = std::move(gSurfacePatches[i]);
                gSurfacePatches.erase(gSurfacePatches.begin() + static_cast<ptrdiff_t>(i));
                gSurfacePatches.push_back(std::move(slot));
            }
            return gSurfacePatches.back().patch.get();
        }
    }
    return nullptr;
}

bool readCubicEdge(WireBufReader& r, frame::surface_builder::CubicEdge& e) {
    for (int k = 0; k < 4; ++k) {
        if (!r.f64v(e.cp[k].x) || !r.f64v(e.cp[k].y) || !r.f64v(e.cp[k].z)) return false;
    }
    uint32_t pc = 0u;
    if (!r.u32v(pc) || pc > 4096u) return false;
    if (pc > 0u) {
        e.pieces.resize(pc);
        for (uint32_t i = 0; i < pc; ++i) {
            for (int k = 0; k < 4; ++k) {
                if (!r.f64v(e.pieces[i][k].x) || !r.f64v(e.pieces[i][k].y) || !r.f64v(e.pieces[i][k].z)) return false;
            }
        }
        uint32_t kc = 0u;
        if (!r.u32v(kc) || kc > 4097u) return false;
        e.knots.resize(kc);
        for (uint32_t i = 0; i < kc; ++i) {
            if (!r.f64v(e.knots[i])) return false;
        }
    }
    return true;
}

void writeSplineCellReport(WireBufWriter& w, const frame::surface_builder::SplineCellReport& rp) {
    w.str(rp.builder);
    w.str(rp.version);
    w.str(rp.algorithm);
    w.str(rp.method);
    w.str(rp.parameterization);
    w.str(rp.qualityStage);
    w.u32v(rp.sides);
    w.u32v(rp.loops);
    w.u32v(rp.holes);
    w.u32v(rp.boundary);
    w.u32v(rp.interior);
    w.u32v(rp.triangles);
    w.u32v(rp.preservedCollinearSamples);
    w.u32v(rp.boundaryChordSplits);
    w.i32v(rp.angleMax);
    w.i32v(rp.probeBudget);
    w.u32v(rp.probes);
    const uint8_t fl = (rp.boundaryPrecisionLimited ? 1u : 0u) |
                       (rp.limited ? 2u : 0u) |
                       (rp.underresolved ? 4u : 0u) |
                       (rp.qualityGuaranteed ? 8u : 0u);
    w.u8v(fl);
}

void writeTopologyPlane(WireBufWriter& w, const frame::spline_authoring::TopologyPlane& pl) {
    w.f64v(pl.origin.x); w.f64v(pl.origin.y); w.f64v(pl.origin.z);
    w.f64v(pl.normal.x); w.f64v(pl.normal.y); w.f64v(pl.normal.z);
    w.f64v(pl.u.x); w.f64v(pl.u.y); w.f64v(pl.u.z);
    w.f64v(pl.v.x); w.f64v(pl.v.y); w.f64v(pl.v.z);
    w.f64v(pl.maxError);
    w.f64v(pl.tolerance);
    w.u8v(pl.planar ? 1u : 0u);
}

bool readEdgeSamplesMap(WireBufReader& r,
                        uint32_t segCount,
                        std::unordered_map<uint32_t, std::vector<frame::surface_builder::EdgeSamplePoint>>& out) {
    uint32_t count = 0u;
    if (!r.u32v(count) || count > 2000000u) return false;
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t segIdx = 0u, sc = 0u;
        if (!r.u32v(segIdx) || segIdx >= segCount || !r.u32v(sc) || sc > 200000u) return false;
        std::vector<frame::surface_builder::EdgeSamplePoint> list(sc);
        for (uint32_t j = 0; j < sc; ++j) {
            uint8_t fl = 0u;
            if (!r.f64v(list[j].t) ||
                !r.f64v(list[j].p.x) || !r.f64v(list[j].p.y) || !r.f64v(list[j].p.z) ||
                !r.f64v(list[j].tangent.x) || !r.f64v(list[j].tangent.y) || !r.f64v(list[j].tangent.z) ||
                !r.u32v(list[j].index) || !r.u8v(fl)) {
                return false;
            }
            list[j].stationary = (fl & 1u) != 0u;
            list[j].precisionLimited = (fl & 2u) != 0u;
        }
        out.emplace(segIdx, std::move(list));
    }
    return true;
}

bool readCachedPlanarProof(WireBufReader& r, frame::source_accuracy::CachedPlanarProof& cp) {
    uint8_t st = 0u;
    if (!r.u8v(st)) return false;
    cp = {};
    if (st == 0u) return true;
    cp.valid = true;
    if (st == 1u) {
        cp.isUnknown = true;
        return r.str(cp.unknownReason);
    }
    uint8_t m = 0u;
    if (!r.f64v(cp.shape) || !r.f64v(cp.numeric) || !r.u8v(m)) return false;
    cp.matched = (m != 0u);
    return true;
}

void writeCachedPlanarProof(WireBufWriter& w, const frame::source_accuracy::CachedPlanarProof& cp) {
    if (!cp.valid) {
        w.u8v(0u);
    } else if (cp.isUnknown) {
        w.u8v(1u);
        w.str(cp.unknownReason);
    } else {
        w.u8v(2u);
        w.f64v(cp.shape);
        w.f64v(cp.numeric);
        w.u8v(cp.matched ? 1u : 0u);
    }
}

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_earcut_2d(const double* coordsPtr,
                                                uint32_t coordLen,
                                                const uint32_t* holesPtr,
                                                uint32_t holeCount) {
    setLastError("");
    if (coordLen > 0u && (!coordsPtr || !readableRange(coordsPtr, coordLen, sizeof(double), alignof(double)))) {
        setLastError("Invalid earcut coordinates buffer");
        return 0u;
    }
    if (holeCount > 0u && (!holesPtr || !readableRange(holesPtr, holeCount, sizeof(uint32_t), alignof(uint32_t)))) {
        setLastError("Invalid earcut hole indices buffer");
        return 0u;
    }
    std::vector<double> coords(coordsPtr, coordsPtr + coordLen);
    std::vector<uint32_t> holes(holesPtr, holesPtr + holeCount);
    const auto tris = frame::fast_patch::earcut2D(coords, holes);
    std::vector<uint8_t> out(tris.size() * sizeof(uint32_t));
    if (!out.empty()) std::memcpy(out.data(), tris.data(), out.size());
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_surface_patch_create(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid SurfacePatch input buffer");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    uint8_t flags = 0u;
    uint32_t n = 0u;
    if (!r.tag("SPI1") || !r.u8v(flags) || !r.u32v(n) || n > 16u) {
        setLastError("Malformed SPI1 header");
        return 0u;
    }
    std::vector<frame::surface_builder::CubicEdge> edges(n);
    for (uint32_t i = 0; i < n; ++i) {
        if (!readCubicEdge(r, edges[i])) {
            setLastError("Malformed SPI1 edge");
            return 0u;
        }
    }
    frame::surface_builder::SurfacePatchOptions opts{};
    opts.interactive = (flags & 1u) != 0u;
    if (flags & 2u) {
        uint32_t mc = 0u;
        if (!r.u32v(mc) || mc > 16u) { setLastError("Malformed SPI1 arcMaps"); return 0u; }
        opts.arcMaps.resize(mc);
        for (uint32_t i = 0; i < mc; ++i) {
            uint32_t len = 0u;
            if (!r.u32v(len) || len > 100000u) { setLastError("Malformed SPI1 arcMap length"); return 0u; }
            opts.arcMaps[i].resize(len);
            for (uint32_t j = 0; j < len; ++j) {
                if (!r.f64v(opts.arcMaps[i][j].t) || !r.f64v(opts.arcMaps[i][j].bezierT)) {
                    setLastError("Malformed SPI1 arcMap entry");
                    return 0u;
                }
            }
        }
    }

    frame::surface_builder::SurfacePatch patch;
    std::string err;
    if (!frame::surface_builder::SurfacePatch::make(edges, opts, patch, &err)) {
        setLastError(err.empty() ? "SurfacePatch creation failed" : err);
        return 0u;
    }

    WireBufWriter w;
    w.tag("SPO1");
    const uint32_t handle = insertSurfacePatchLru(std::move(patch));
    const auto* stored = gSurfacePatches.back().patch.get();
    w.u32v(handle);
    w.u32v(stored->n);
    const uint8_t rfl = (stored->quadTranslation ? 1u : 0u) | (stored->hasQuadRuled ? 2u : 0u);
    w.u8v(rfl);
    w.u8v(static_cast<uint8_t>(stored->quadRuledBase));
    if (stored->hasQuadRuled) {
        for (int k = 0; k < 4; ++k) w.f64v(stored->quadRuledW[k]);
    }
    for (const auto& d : stored->domain) { w.f64v(d.x); w.f64v(d.y); }
    for (const auto& e : stored->edges) {
        for (int k = 0; k < 4; ++k) { w.f64v(e.cp[k].x); w.f64v(e.cp[k].y); w.f64v(e.cp[k].z); }
        w.u32v(static_cast<uint32_t>(e.pieces.size()));
        for (const auto& pc : e.pieces) {
            for (int k = 0; k < 4; ++k) { w.f64v(pc[k].x); w.f64v(pc[k].y); w.f64v(pc[k].z); }
        }
        if (!e.pieces.empty()) {
            w.u32v(static_cast<uint32_t>(e.knots.size()));
            for (double kn : e.knots) w.f64v(kn);
        }
    }
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_surface_patch_free(uint32_t handle) {
    for (size_t i = 0; i < gSurfacePatches.size(); ++i) {
        if (gSurfacePatches[i].handle == handle) {
            gSurfacePatchBytes -= gSurfacePatches[i].bytes;
            gSurfacePatches.erase(gSurfacePatches.begin() + static_cast<ptrdiff_t>(i));
            return 1u;
        }
    }
    return 0u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_surface_patch_eval(uint32_t handle, double u, double v, double* out3) {
    if (!out3 || !readableRange(out3, 3u, sizeof(double), alignof(double))) {
        setLastError("Invalid output pointer");
        return 0u;
    }
    const auto* p = touchSurfacePatch(handle);
    if (!p) { setLastError("SURFACE_PATCH_HANDLE_EVICTED"); return 0u; }
    p->evaluateInto(u, v, out3);
    return 1u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_surface_patch_diff(uint32_t handle, double u, double v, double* out9) {
    if (!out9 || !readableRange(out9, 9u, sizeof(double), alignof(double))) {
        setLastError("Invalid output pointer");
        return 0u;
    }
    const auto* p = touchSurfacePatch(handle);
    if (!p) { setLastError("SURFACE_PATCH_HANDLE_EVICTED"); return 0u; }
    frame::Vec3d pt{}, du{}, dv{};
    p->differential(u, v, pt, du, dv);
    out9[0] = pt.x; out9[1] = pt.y; out9[2] = pt.z;
    out9[3] = du.x; out9[4] = du.y; out9[5] = du.z;
    out9[6] = dv.x; out9[7] = dv.y; out9[8] = dv.z;
    return 1u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_surface_patch_transverse(uint32_t handle, uint32_t sideIdx, double nativeT, double* out3) {
    if (!out3 || !readableRange(out3, 3u, sizeof(double), alignof(double))) {
        setLastError("Invalid output pointer");
        return 0u;
    }
    const auto* p = touchSurfacePatch(handle);
    if (!p) { setLastError("SURFACE_PATCH_HANDLE_EVICTED"); return 0u; }
    if (sideIdx >= p->n) { setLastError("Side index out of bounds"); return 0u; }
    p->boundaryTransverseInto(sideIdx, nativeT, out3);
    return 1u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_surface_patch_enclosure(uint32_t handle, double* out6) {
    if (!out6 || !readableRange(out6, 6u, sizeof(double), alignof(double))) {
        setLastError("Invalid output pointer");
        return 0u;
    }
    const auto* p = touchSurfacePatch(handle);
    if (!p) { setLastError("SURFACE_PATCH_HANDLE_EVICTED"); return 0u; }
    frame::Vec3d lo{}, hi{};
    if (!p->enclosure(lo, hi)) return 2u;
    out6[0] = lo.x; out6[1] = lo.y; out6[2] = lo.z;
    out6[3] = hi.x; out6[4] = hi.y; out6[5] = hi.z;
    return 1u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_surface_builder_cell(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid SurfaceBuilder cell input");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    uint8_t flags = 0u, axis = 0u;
    int32_t angleMax = 8, probes = 64;
    uint32_t maxVertices = 250000u, n = 0u;
    if (!r.tag("SBC1") || !r.u8v(flags) || !readI32(r, angleMax) || !readI32(r, probes) ||
        !r.u32v(maxVertices) || !r.u8v(axis) || !r.u32v(n) || n > 16u) {
        setLastError("Malformed SBC1 header");
        return 0u;
    }
    frame::surface_builder::SurfaceCellBuildInput input{};
    input.hasSamples = (flags & 1u) != 0u;
    input.fastPaths = (flags & 2u) != 0u;
    input.preview = (flags & 4u) != 0u;
    input.angleMax = angleMax;
    input.probes = probes;
    input.maxVertices = maxVertices;
    input.axis = axis;
    input.edges.resize(n);
    for (uint32_t i = 0; i < n; ++i) {
        if (!readCubicEdge(r, input.edges[i])) { setLastError("Malformed SBC1 edge"); return 0u; }
    }
    // Track key kind (1=string, 2=int) per input sample key string so JS gets back exact type.
    std::unordered_map<std::string, uint8_t> keyKindMap;
    if (input.hasSamples) {
        uint32_t scSides = 0u;
        if (!r.u32v(scSides) || scSides > 16u) { setLastError("Malformed SBC1 samples"); return 0u; }
        input.samples.resize(scSides);
        for (uint32_t si = 0; si < scSides; ++si) {
            uint32_t len = 0u;
            if (!r.u32v(len) || len > 500000u) { setLastError("Malformed SBC1 side samples"); return 0u; }
            input.samples[si].resize(len);
            for (uint32_t j = 0; j < len; ++j) {
                auto& s = input.samples[si][j];
                uint8_t sfl = 0u;
                if (!r.u8v(sfl) || !r.f64v(s.t) ||
                    !r.f64v(s.position.x) || !r.f64v(s.position.y) || !r.f64v(s.position.z)) {
                    setLastError("Malformed SBC1 sample");
                    return 0u;
                }
                s.hasTangent = (sfl & 1u) != 0u;
                if (s.hasTangent) {
                    if (!r.f64v(s.exactTangent.x) || !r.f64v(s.exactTangent.y) || !r.f64v(s.exactTangent.z)) {
                        setLastError("Malformed SBC1 sample tangent");
                        return 0u;
                    }
                }
                const uint8_t kKind = (sfl >> 1u) & 3u;
                if (kKind != 0u) {
                    s.hasKey = true;
                    if (!r.str(s.key)) { setLastError("Malformed SBC1 sample key"); return 0u; }
                    keyKindMap[s.key] = kKind;
                }
                s.stationary = (sfl & 8u) != 0u;
                s.precisionLimited = (sfl & 16u) != 0u;
            }
        }
    }

    frame::surface_builder::SurfaceCellBuildOutput out;
    std::string err;
    if (!frame::surface_builder::buildSurfaceCell(input, out, &err)) {
        setLastError(err.empty() ? "SurfaceBuilder cell build failed" : err);
        return 0u;
    }

    const uint32_t patchHandle = insertSurfacePatchLru(std::move(out.patch));
    const auto* storedPatch = gSurfacePatches.back().patch.get();

    WireBufWriter w;
    w.tag("SBCO");
    w.u32v(patchHandle);
    w.u32v(out.n);
    w.u32v(out.boundaryCount);
    const uint32_t vertCount = static_cast<uint32_t>(out.positions.size() / 3u);
    const uint32_t triCount = static_cast<uint32_t>(out.indices.size() / 3u);
    w.u32v(vertCount);
    w.u32v(triCount);
    w.i32v(out.angleMax);
    w.i32v(out.probeBudget);
    const uint8_t rfl = (out.flat ? 1u : 0u) |
                        (out.limited ? 2u : 0u) |
                        (storedPatch->quadTranslation ? 4u : 0u) |
                        (storedPatch->hasQuadRuled ? 8u : 0u);
    w.u8v(rfl);
    w.u8v(static_cast<uint8_t>(storedPatch->quadRuledBase));
    if (storedPatch->hasQuadRuled) {
        for (int k = 0; k < 4; ++k) w.f64v(storedPatch->quadRuledW[k]);
    }
    w.f64v(out.area);
    w.str(out.algorithm);
    w.str(out.method);
    w.str(out.parameterization);
    for (const auto& d : out.domain) { w.f64v(d.x); w.f64v(d.y); }
    for (const auto& d : storedPatch->domain) { w.f64v(d.x); w.f64v(d.y); }
    writeRawBytes(w, out.positions.data(), out.positions.size() * sizeof(double));
    writeRawBytes(w, out.uv.data(), out.uv.size() * sizeof(double));
    writeRawBytes(w, out.indices.data(), out.indices.size() * sizeof(uint32_t));
    for (uint32_t i = 0; i < out.boundaryCount; ++i) {
        if (!out.boundaryKeyPresent[i]) {
            w.u8v(0u);
        } else {
            auto it = keyKindMap.find(out.boundaryKeys[i]);
            w.u8v(it != keyKindMap.end() ? it->second : 1u);
            w.str(out.boundaryKeys[i]);
        }
    }
    for (uint32_t k = 0; k < out.n; ++k) {
        w.u32v(static_cast<uint32_t>(out.sideIndices[k].size()));
        writeRawBytes(w, out.sideIndices[k].data(), out.sideIndices[k].size() * sizeof(uint32_t));
        w.u32v(static_cast<uint32_t>(out.preparedSides[k].size()));
        for (const auto& ps : out.preparedSides[k]) {
            w.f64v(ps.t); w.f64v(ps.bezierT);
            w.f64v(ps.p.x); w.f64v(ps.p.y); w.f64v(ps.p.z);
            w.f64v(ps.exactTangent.x); w.f64v(ps.exactTangent.y); w.f64v(ps.exactTangent.z);
            w.f64v(ps.s);
            if (!ps.hasKey) {
                w.u8v(0u);
            } else {
                auto it = keyKindMap.find(ps.key);
                w.u8v(it != keyKindMap.end() ? it->second : 1u);
                w.str(ps.key);
            }
        }
    }
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_classify_cell(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid classifySurfaceCell buffer");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    uint8_t planar = 0u;
    if (!r.tag("SCC1") || !r.u8v(planar)) {
        setLastError("Malformed SCC1 header");
        return 0u;
    }
    // Build minimal 4-edge cage from the 4 oriented control point quads
    frame::SplineCageData cage;
    cage.vertices.resize(8);
    cage.segments.resize(4);
    frame::cage_resolver::ResolvedCell fill{};
    fill.planar = (planar != 0u);
    fill.sides = 4u;
    fill.loops.resize(1);
    fill.loops[0].resize(4);
    for (uint32_t i = 0; i < 4u; ++i) {
        frame::Vec3d p[4];
        for (int k = 0; k < 4; ++k) {
            if (!r.f64v(p[k].x) || !r.f64v(p[k].y) || !r.f64v(p[k].z)) {
                setLastError("Malformed SCC1 control points");
                return 0u;
            }
        }
        cage.vertices[2u * i] = {"v" + std::to_string(2u * i), p[0]};
        cage.vertices[2u * i + 1u] = {"v" + std::to_string(2u * i + 1u), p[3]};
        cage.segments[i].id = "s" + std::to_string(i);
        cage.segments[i].a = 2u * i;
        cage.segments[i].b = 2u * i + 1u;
        cage.segments[i].ha = {p[1].x - p[0].x, p[1].y - p[0].y, p[1].z - p[0].z};
        cage.segments[i].hb = {p[2].x - p[3].x, p[2].y - p[3].y, p[2].z - p[3].z};
        fill.loops[0][i] = {i, false};
    }

    frame::surface_builder::ClassifiedQuad q{};
    if (!frame::surface_builder::classifySurfaceCell(cage, fill, q)) {
        WireBufWriter w;
        w.tag("SCC0");
        return storeBytesResult(std::move(w.data));
    }
    WireBufWriter w;
    w.tag("SCCO");
    w.u8v(q.mode);
    w.u8v(q.base);
    w.u8v((q.hasW ? 1u : 0u) | (q.flat ? 2u : 0u));
    if (q.hasW) {
        for (int k = 0; k < 4; ++k) w.f64v(q.w[k]);
    }
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_triangulate_planar(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid planar triangulation input");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    uint8_t wantUv = 0u;
    uint32_t loopCount = 0u;
    if (!r.tag("STP1") || !r.u8v(wantUv) || !r.u32v(loopCount) || loopCount == 0u || loopCount > 100000u) {
        setLastError("Malformed STP1 header");
        return 0u;
    }
    std::vector<std::vector<frame::Vec3d>> lpPos(loopCount);
    std::vector<std::vector<uint32_t>> lpIds(loopCount);
    std::vector<uint32_t> flatIds;
    for (uint32_t li = 0; li < loopCount; ++li) {
        uint32_t len = 0u;
        if (!r.u32v(len) || len > 500000u) { setLastError("Malformed STP1 loop"); return 0u; }
        lpPos[li].resize(len);
        lpIds[li].resize(len);
        for (uint32_t j = 0; j < len; ++j) {
            if (!r.f64v(lpPos[li][j].x) || !r.f64v(lpPos[li][j].y) || !r.f64v(lpPos[li][j].z) || !r.u32v(lpIds[li][j])) {
                setLastError("Truncated STP1 loop vertex");
                return 0u;
            }
            flatIds.push_back(lpIds[li][j]);
        }
    }
    std::vector<uint32_t> tris;
    frame::fast_patch::PlanarTriangulationStats stats{};
    std::vector<frame::Vec2d> flatUv;
    std::string err;
    if (!frame::fast_patch::triangulatePlanarLoops3D(lpPos, lpIds, tris, &err, &stats, wantUv ? &flatUv : nullptr)) {
        setLastError(err.empty() ? "SurfaceBuilder: invalid or intersecting planar contours" : err);
        return 0u;
    }
    WireBufWriter w;
    w.tag("STPO");
    w.u32v(static_cast<uint32_t>(tris.size()));
    writeRawBytes(w, tris.data(), tris.size() * sizeof(uint32_t));
    w.u32v(stats.preservedCollinearSamples);
    w.u32v(stats.boundaryChordSplits);
    w.u32v(wantUv ? static_cast<uint32_t>(flatUv.size()) : 0u);
    if (wantUv) {
        writeRawBytes(w, flatIds.data(), flatIds.size() * sizeof(uint32_t));
        for (const auto& u : flatUv) { w.f64v(u.x); w.f64v(u.y); }
    }
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_orient_surface(const void* posPtr,
                                                            uint32_t vertCount,
                                                            uint32_t isF64,
                                                            uint32_t* idxPtr,
                                                            uint32_t triCount,
                                                            uint32_t closed,
                                                            uint8_t* flipsPtr,
                                                            const int32_t* groupsPtr,
                                                            uint32_t hasGroups,
                                                            double* outReport6) {
    setLastError("");
    const size_t coordW = isF64 ? sizeof(double) : sizeof(float);
    const size_t coordA = isF64 ? alignof(double) : alignof(float);
    if (!posPtr || !idxPtr || !outReport6 ||
        !readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, coordW, coordA) ||
        !readableStrideRange(idxPtr, static_cast<uint64_t>(triCount), 3u, sizeof(uint32_t), alignof(uint32_t)) ||
        !readableRange(outReport6, 6u, sizeof(double), alignof(double))) {
        setLastError("Invalid orientSurface buffers");
        return 0u;
    }
    if (flipsPtr && !readableRange(flipsPtr, triCount, 1u, 1u)) {
        setLastError("Invalid orientSurface flips buffer");
        return 0u;
    }
    if (hasGroups && (!groupsPtr || !readableRange(groupsPtr, triCount, sizeof(int32_t), alignof(int32_t)))) {
        setLastError("Invalid orientSurface groups buffer");
        return 0u;
    }
    frame::surface_builder::OrientSurfaceReport rp{};
    std::string err;
    const bool ok = isF64
        ? frame::surface_builder::orientSurfaceF64(static_cast<const double*>(posPtr), vertCount, idxPtr, triCount,
                                                   closed != 0u, rp, flipsPtr, hasGroups ? groupsPtr : nullptr, &err)
        : frame::surface_builder::orientSurfaceF32(static_cast<const float*>(posPtr), vertCount, idxPtr, triCount,
                                                   closed != 0u, rp, flipsPtr, hasGroups ? groupsPtr : nullptr, &err);
    if (!ok) {
        setLastError(err.empty() ? "Assembled surface is not conforming" : err);
        return 0u;
    }
    outReport6[0] = static_cast<double>(rp.boundaryEdges);
    outReport6[1] = static_cast<double>(rp.nonManifoldEdges);
    outReport6[2] = static_cast<double>(rp.windingErrors);
    outReport6[3] = static_cast<double>(rp.degenerate);
    outReport6[4] = rp.volume;
    outReport6[5] = static_cast<double>(rp.components);
    return 1u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_build_cell(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid buildSplineCell input");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    int32_t angle = 10;
    uint8_t flags = 0u;
    uint32_t fillSides = 0u;
    if (!r.tag("SBL1") || !readI32(r, angle) || !r.u8v(flags) || !r.u32v(fillSides)) {
        setLastError("Malformed SBL1 header");
        return 0u;
    }
    frame::SplineCageData cage;
    if (!readCage(r, cage)) { setLastError("Malformed SBL1 cage"); return 0u; }

    frame::cage_resolver::ResolvedCell fill{};
    fill.planar = (flags & 2u) != 0u;
    fill.sides = fillSides;
    uint32_t loopCount = 0u;
    if (!r.u32v(loopCount) || loopCount > 100000u) { setLastError("Malformed SBL1 loops"); return 0u; }
    fill.loops.resize(loopCount);
    for (uint32_t li = 0; li < loopCount; ++li) {
        uint32_t rc = 0u;
        if (!r.u32v(rc) || rc > 500000u) { setLastError("Malformed SBL1 loop"); return 0u; }
        fill.loops[li].resize(rc);
        for (uint32_t j = 0; j < rc; ++j) {
            uint32_t ei = 0u; uint8_t rev = 0u;
            if (!r.u32v(ei) || ei >= cage.segments.size() || !r.u8v(rev)) {
                setLastError("Malformed SBL1 edge ref");
                return 0u;
            }
            fill.loops[li][j] = {ei, rev != 0u};
        }
    }

    std::unordered_map<uint32_t, std::vector<frame::surface_builder::EdgeSamplePoint>> edgeSamples;
    if (flags & 4u) {
        if (!readEdgeSamplesMap(r, static_cast<uint32_t>(cage.segments.size()), edgeSamples)) {
            setLastError("Malformed SBL1 edge samples");
            return 0u;
        }
    }

    std::unordered_set<uint32_t> wantedCreases;
    if (flags & 8u) {
        uint32_t wc = 0u;
        if (!r.u32v(wc) || wc > 1000000u) { setLastError("Malformed SBL1 crease edges"); return 0u; }
        for (uint32_t i = 0; i < wc; ++i) {
            uint32_t ei = 0u;
            if (!r.u32v(ei)) { setLastError("Truncated SBL1 crease edges"); return 0u; }
            wantedCreases.insert(ei);
        }
    }

    frame::surface_builder::BuildSplineCellOptions opts{};
    opts.angle = angle;
    opts.preview = (flags & 1u) != 0u;
    if (flags & 4u) opts.edgeSamples = &edgeSamples;
    if (flags & 8u) opts.wantedCreaseEdges = &wantedCreases;

    frame::surface_builder::BuiltSplineCell built;
    std::string err;
    if (!frame::surface_builder::buildSplineCell(cage, fill, opts, built, &err)) {
        setLastError(err.empty() ? "SurfaceBuilder: cell build failed" : err);
        return 0u;
    }

    WireBufWriter w;
    w.tag("SBLO");
    const uint32_t vCount = static_cast<uint32_t>(built.positions.size() / 3u);
    const uint32_t iCount = static_cast<uint32_t>(built.indices.size());
    w.u32v(vCount);
    writeRawBytes(w, built.positions.data(), built.positions.size() * sizeof(double));
    w.u32v(iCount);
    writeRawBytes(w, built.indices.data(), built.indices.size() * sizeof(uint32_t));
    w.u32v(static_cast<uint32_t>(built.boundary.size()));
    for (const auto& [k, v] : built.boundary) { w.str(k); w.u32v(v); }
    w.u32v(static_cast<uint32_t>(built.crossTangents.size()));
    for (const auto& [ei, vals] : built.crossTangents) {
        w.u32v(ei);
        w.u32v(static_cast<uint32_t>(vals.size()));
        writeRawBytes(w, vals.data(), vals.size() * sizeof(double));
    }
    w.u8v((built.hasEnclosure ? 1u : 0u) | (built.folded ? 2u : 0u));
    if (built.hasEnclosure) {
        w.f64v(built.enclosureMin.x); w.f64v(built.enclosureMin.y); w.f64v(built.enclosureMin.z);
        w.f64v(built.enclosureMax.x); w.f64v(built.enclosureMax.y); w.f64v(built.enclosureMax.z);
    }
    writeSplineCellReport(w, built.report);
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_build_surface(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid buildSplineSurface input");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    int32_t angle = 10;
    uint8_t flags = 0u;
    if (!r.tag("SBF1") || !readI32(r, angle) || !r.u8v(flags)) {
        setLastError("Malformed SBF1 header");
        return 0u;
    }
    frame::SplineCageData cage;
    if (!readCage(r, cage)) { setLastError("Malformed SBF1 cage"); return 0u; }

    frame::cage_resolver::ResolveResult preResolved{};
    const bool hasPre = (flags & 1u) != 0u;
    if (hasPre) {
        uint8_t st = 0u;
        uint32_t fc = 0u;
        if (!r.u8v(st) || !r.u32v(fc) || fc > 200000u) { setLastError("Malformed SBF1 cells"); return 0u; }
        preResolved.status = static_cast<frame::cage_resolver::ResolveStatus>(st);
        preResolved.fills.resize(fc);
        for (uint32_t i = 0; i < fc; ++i) {
            auto& f = preResolved.fills[i];
            uint8_t pl = 0u;
            uint32_t lc = 0u;
            if (!r.u32v(f.id) || !r.u8v(pl) || !r.u32v(f.sides) || !r.u32v(lc) || lc > 100000u) {
                setLastError("Malformed SBF1 fill");
                return 0u;
            }
            f.planar = (pl != 0u);
            f.loops.resize(lc);
            for (uint32_t li = 0; li < lc; ++li) {
                uint32_t rc = 0u;
                if (!r.u32v(rc) || rc > 500000u) { setLastError("Malformed SBF1 loop"); return 0u; }
                f.loops[li].resize(rc);
                for (uint32_t j = 0; j < rc; ++j) {
                    uint32_t ei = 0u; uint8_t rev = 0u;
                    if (!r.u32v(ei) || ei >= cage.segments.size() || !r.u8v(rev)) {
                        setLastError("Malformed SBF1 edge ref");
                        return 0u;
                    }
                    f.loops[li][j] = {ei, rev != 0u};
                }
            }
        }
    }

    std::unordered_map<uint32_t, std::vector<frame::surface_builder::EdgeSamplePoint>> edgeSamples;
    if (flags & 2u) {
        if (!readEdgeSamplesMap(r, static_cast<uint32_t>(cage.segments.size()), edgeSamples)) {
            setLastError("Malformed SBF1 edge samples");
            return 0u;
        }
    }

    frame::surface_builder::BuiltSplineSurface surf;
    std::string err;
    if (!frame::surface_builder::buildSplineSurfaceFull(
            cage, angle, hasPre ? &preResolved : nullptr, (flags & 2u) ? &edgeSamples : nullptr, surf, &err)) {
        setLastError(err.empty() ? "Surface Builder: build failed" : err);
        return 0u;
    }

    WireBufWriter w;
    w.tag("SBFO");
    w.u32v(static_cast<uint32_t>(surf.positions.size()));
    writeRawBytes(w, surf.positions.data(), surf.positions.size() * sizeof(float));
    w.u32v(static_cast<uint32_t>(surf.indices.size()));
    writeRawBytes(w, surf.indices.data(), surf.indices.size() * sizeof(uint32_t));
    w.u32v(surf.meshValidation.boundaryEdges);
    w.u32v(surf.meshValidation.nonManifoldEdges);
    w.u32v(surf.meshValidation.windingErrors);
    w.u32v(surf.meshValidation.degenerate);
    w.f64v(surf.meshValidation.volume);
    w.u32v(surf.meshValidation.components);
    w.u32v(surf.boundarySamples);
    w.u32v(surf.interiorVertices);
    w.u32v(surf.triangles);
    w.u32v(surf.loops);
    w.u32v(static_cast<uint32_t>(surf.fillReports.size()));
    for (const auto& fr : surf.fillReports) writeSplineCellReport(w, fr);
    w.u8v(hasPre ? 0u : 1u);
    if (!hasPre) writeCgo1(w, surf.cells);
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_source_accuracy(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid sourceAccuracy input");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    uint8_t mode = 0u;
    if (!r.tag("SAC1") || !r.u8v(mode) || mode > 1u) {
        setLastError("Malformed SAC1 header");
        return 0u;
    }
    frame::SplineCageData cage;
    if (!readCage(r, cage)) { setLastError("Malformed SAC1 cage"); return 0u; }

    uint32_t fc = 0u;
    if (!r.u32v(fc) || fc > 200000u) { setLastError("Malformed SAC1 fills"); return 0u; }
    std::vector<frame::cage_resolver::ResolvedCell> fills(fc);
    for (uint32_t i = 0; i < fc; ++i) {
        auto& f = fills[i];
        uint8_t pl = 0u;
        uint32_t lc = 0u;
        if (!r.u32v(f.id) || !r.u8v(pl) || !r.u32v(f.sides) || !r.u32v(lc) || lc > 100000u) {
            setLastError("Malformed SAC1 fill");
            return 0u;
        }
        f.planar = (pl != 0u);
        f.loops.resize(lc);
        for (uint32_t li = 0; li < lc; ++li) {
            uint32_t rc = 0u;
            if (!r.u32v(rc) || rc > 500000u) { setLastError("Malformed SAC1 loop"); return 0u; }
            f.loops[li].resize(rc);
            for (uint32_t j = 0; j < rc; ++j) {
                uint32_t ei = 0u; uint8_t rev = 0u;
                if (!r.u32v(ei) || ei >= cage.segments.size() || !r.u8v(rev)) {
                    setLastError("Malformed SAC1 edge ref");
                    return 0u;
                }
                f.loops[li][j] = {ei, rev != 0u};
            }
        }
    }

    frame::source_accuracy::SourceAccuracyInput accIn{};
    accIn.mode = mode == 0u ? frame::source_accuracy::AccuracyMode::Worker : frame::source_accuracy::AccuracyMode::FastPatch;
    accIn.cage = &cage;
    accIn.fills = &fills;

    if (mode == 1u) {
        uint8_t fpFlags = 0u;
        uint32_t ec = 0u;
        if (!r.u8v(fpFlags) || !r.u32v(ec) || ec > 2000000u) { setLastError("Malformed SAC1 fastPatch"); return 0u; }
        accIn.fpMode = (fpFlags & 1u) ? frame::fast_patch::FastPatchMode::Organic : frame::fast_patch::FastPatchMode::Cad;
        accIn.edgeSubdivs.resize(ec);
        for (uint32_t i = 0; i < ec; ++i) {
            if (!r.u32v(accIn.edgeSubdivs[i])) { setLastError("Truncated SAC1 edgeSubdivs"); return 0u; }
        }
        if (fpFlags & 2u) {
            accIn.hasLocalBounds = true;
            if (!r.f64v(accIn.localBoundsMin.x) || !r.f64v(accIn.localBoundsMin.y) || !r.f64v(accIn.localBoundsMin.z) ||
                !r.f64v(accIn.localBoundsMax.x) || !r.f64v(accIn.localBoundsMax.y) || !r.f64v(accIn.localBoundsMax.z)) {
                setLastError("Malformed SAC1 localBounds");
                return 0u;
            }
        }
        if (fpFlags & 4u) {
            accIn.fpCachedPlanar.resize(fc);
            for (uint32_t i = 0; i < fc; ++i) {
                if (!readCachedPlanarProof(r, accIn.fpCachedPlanar[i])) {
                    setLastError("Malformed SAC1 cached proof");
                    return 0u;
                }
            }
        }
    } else {
        accIn.edgeParams.resize(cage.segments.size());
        for (size_t i = 0; i < cage.segments.size(); ++i) {
            uint32_t pc = 0u;
            if (!r.u32v(pc) || pc > 500000u) { setLastError("Malformed SAC1 edgeParams"); return 0u; }
            accIn.edgeParams[i].resize(pc);
            for (uint32_t j = 0; j < pc; ++j) {
                if (!r.f64v(accIn.edgeParams[i][j])) { setLastError("Truncated SAC1 edgeParams"); return 0u; }
            }
        }
        accIn.fillHasQuad.assign(fc, 0u);
        accIn.fillQuads.resize(fc);
        accIn.workerCells.resize(fc);
        for (uint32_t i = 0; i < fc; ++i) {
            uint8_t hq = 0u;
            if (!r.u8v(hq)) { setLastError("Malformed SAC1 fill quad flag"); return 0u; }
            accIn.fillHasQuad[i] = hq;
            if (hq) {
                auto& q = accIn.fillQuads[i];
                uint8_t qfl = 0u;
                if (!r.u8v(q.mode) || !r.u8v(q.base) || !r.u8v(qfl)) { setLastError("Malformed SAC1 quad"); return 0u; }
                q.hasW = (qfl & 1u) != 0u;
                q.flat = (qfl & 2u) != 0u;
                if (q.hasW) {
                    for (int k = 0; k < 4; ++k) if (!r.f64v(q.w[k])) { setLastError("Malformed SAC1 quad w"); return 0u; }
                }
                for (int e = 0; e < 4; ++e) {
                    for (int k = 0; k < 4; ++k) {
                        if (!r.f64v(q.edges[e][k].x) || !r.f64v(q.edges[e][k].y) || !r.f64v(q.edges[e][k].z)) {
                            setLastError("Malformed SAC1 quad edges");
                            return 0u;
                        }
                    }
                }
            }
            uint8_t hc = 0u;
            if (!r.u8v(hc)) { setLastError("Malformed SAC1 cell flag"); return 0u; }
            if (hc) {
                auto& wc = accIn.workerCells[i];
                wc.hasCell = true;
                uint8_t cfl = 0u;
                if (!r.u8v(cfl)) { setLastError("Malformed SAC1 cell flags"); return 0u; }
                wc.planar = (cfl & 1u) != 0u;
                wc.hasEnclosure = (cfl & 2u) != 0u;
                wc.hasNativeEnclosure = (cfl & 4u) != 0u;
                if (wc.hasEnclosure) {
                    if (!r.f64v(wc.enclosureMin.x) || !r.f64v(wc.enclosureMin.y) || !r.f64v(wc.enclosureMin.z) ||
                        !r.f64v(wc.enclosureMax.x) || !r.f64v(wc.enclosureMax.y) || !r.f64v(wc.enclosureMax.z)) {
                        setLastError("Malformed SAC1 enclosure");
                        return 0u;
                    }
                }
                if (wc.hasNativeEnclosure) {
                    if (!r.f64v(wc.nativeEnclosureMin.x) || !r.f64v(wc.nativeEnclosureMin.y) || !r.f64v(wc.nativeEnclosureMin.z) ||
                        !r.f64v(wc.nativeEnclosureMax.x) || !r.f64v(wc.nativeEnclosureMax.y) || !r.f64v(wc.nativeEnclosureMax.z)) {
                        setLastError("Malformed SAC1 nativeEnclosure");
                        return 0u;
                    }
                }
                if (cfl & 8u) {
                    if (!readCachedPlanarProof(r, wc.cachedPlanar)) { setLastError("Malformed SAC1 cell proof"); return 0u; }
                }
                uint32_t vc = 0u, ic = 0u, bc = 0u;
                if (!r.u32v(vc) || vc > 500000u) { setLastError("Malformed SAC1 cell pos"); return 0u; }
                wc.positions.resize(static_cast<size_t>(vc) * 3u);
                for (size_t k = 0; k < wc.positions.size(); ++k) {
                    if (!r.f64v(wc.positions[k])) { setLastError("Truncated SAC1 cell pos"); return 0u; }
                }
                if (!r.u32v(ic) || ic > 2000000u) { setLastError("Malformed SAC1 cell idx"); return 0u; }
                wc.indices.resize(ic);
                for (uint32_t k = 0; k < ic; ++k) {
                    if (!r.u32v(wc.indices[k])) { setLastError("Truncated SAC1 cell idx"); return 0u; }
                }
                if (!r.u32v(bc) || bc > 500000u) { setLastError("Malformed SAC1 cell boundary"); return 0u; }
                wc.boundary.resize(bc);
                for (uint32_t k = 0; k < bc; ++k) {
                    if (!r.str(wc.boundary[k].first) || !r.u32v(wc.boundary[k].second)) {
                        setLastError("Truncated SAC1 cell boundary");
                        return 0u;
                    }
                }
            }
        }
    }

    const auto res = frame::source_accuracy::computeSourceAccuracy(accIn);
    WireBufWriter w;
    w.tag("SACO");
    const uint8_t rfl = (res.surfaceCertified ? 1u : 0u) |
                        (res.hasErrors ? 2u : 0u) |
                        (res.solidEnvelopeCertified ? 4u : 0u) |
                        (res.closedParameterization ? 8u : 0u) |
                        (res.boundaryMatched ? 16u : 0u) |
                        (res.hasEnclosingDomain ? 32u : 0u) |
                        (res.hasEnclosingError ? 64u : 0u);
    w.u8v(rfl);
    w.f64v(res.surfaceError);
    w.f64v(res.tessellationError);
    w.f64v(res.numericError);
    w.u32v(res.parameterComponents);
    w.str(res.solidBand);
    w.str(res.reason);
    if (res.hasEnclosingDomain) {
        w.f64v(res.enclosingMin.x); w.f64v(res.enclosingMin.y); w.f64v(res.enclosingMin.z);
        w.f64v(res.enclosingMax.x); w.f64v(res.enclosingMax.y); w.f64v(res.enclosingMax.z);
    }
    if (res.hasEnclosingError) w.f64v(res.enclosingError);
    w.u32v(static_cast<uint32_t>(res.coarseReasons.size()));
    for (const auto& cr : res.coarseReasons) w.str(cr);
    w.u32v(static_cast<uint32_t>(res.computedPlanarProofs.size()));
    for (const auto& cp : res.computedPlanarProofs) writeCachedPlanarProof(w, cp);
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_delete_elements(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid deleteSplineElements input");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    uint8_t flags = 0u;
    if (!r.tag("SDL1") || !r.u8v(flags)) { setLastError("Malformed SDL1 header"); return 0u; }
    frame::SplineCageData cage;
    if (!readCage(r, cage)) { setLastError("Malformed SDL1 cage"); return 0u; }
    frame::spline_authoring::DeleteElementsInput req{};
    req.dissolveDegree2 = (flags & 1u) != 0u;
    uint32_t vc = 0u, sc = 0u;
    if (!r.u32v(vc) || vc > 2000000u) { setLastError("Malformed SDL1 vertices"); return 0u; }
    req.vertices.resize(vc);
    for (uint32_t i = 0; i < vc; ++i) if (!r.str(req.vertices[i])) { setLastError("Truncated SDL1 vertices"); return 0u; }
    if (!r.u32v(sc) || sc > 2000000u) { setLastError("Malformed SDL1 segments"); return 0u; }
    req.segments.resize(sc);
    for (uint32_t i = 0; i < sc; ++i) if (!r.str(req.segments[i])) { setLastError("Truncated SDL1 segments"); return 0u; }

    // Only authored v4 cages append the existing oriented-cell payload.
    const bool withCells = r.pos < r.len;
    if (withCells && (!readCageCells(r, cage) || r.pos != r.len)) {
        setLastError("Malformed SDL1 cells");
        return 0u;
    }
    const auto res = frame::spline_authoring::deleteSplineElements(cage, req);
    WireBufWriter w;
    w.tag("SDLO");
    writeCage(w, cage);
    w.u32v(static_cast<uint32_t>(res.vertices.size()));
    for (const auto& v : res.vertices) w.str(v);
    w.u32v(static_cast<uint32_t>(res.segments.size()));
    for (const auto& s : res.segments) w.str(s);
    if (withCells) writeCageCells(w, cage);
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_weld_vertices(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid weldSplineVertices input");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    uint8_t flags = 0u;
    std::string targetId, sourceId;
    if (!r.tag("SWL1") || !r.u8v(flags) || !r.str(targetId) || !r.str(sourceId)) {
        setLastError("Malformed SWL1 header");
        return 0u;
    }
    frame::SplineCageData cage;
    if (!readCage(r, cage) || !readCageCells(r, cage)) { setLastError("Malformed SWL1 cage"); return 0u; }
    const std::string ret = frame::spline_authoring::weldSplineVertices(cage, targetId, sourceId, (flags & 1u) != 0u);
    WireBufWriter w;
    w.tag("SWLO");
    w.str(ret);
    writeCage(w, cage);
    writeCageCells(w, cage);
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_set_soft(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid setSplineSoft input");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    uint8_t flags = 0u;
    // Same cage layout. A distinct tag stops an older WASM from treating Equal as Hard.
    const bool equal = r.tag("SSE1");
    if ((!equal && !r.tag("SSF1")) || !r.u8v(flags) || (equal && flags)) {
        setLastError("Malformed spline tangent header"); return 0u;
    }
    using Mode = frame::spline_authoring::TangentMode;
    const auto mode = equal ? Mode::Equal : (flags & 1u) ? Mode::Soft : Mode::Hard;
    const bool hasAnchor = (flags & 2u) != 0u;
    frame::spline_authoring::SoftAnchor anchor{};
    if (hasAnchor) {
        uint8_t side = 0u;
        if (!r.str(anchor.segmentId) || !r.u8v(side)) { setLastError("Malformed SSF1 anchor"); return 0u; }
        anchor.isStart = (side == 0u);
    }
    uint32_t vc = 0u;
    if (!r.u32v(vc) || vc > 2000000u) { setLastError("Malformed SSF1 vertices"); return 0u; }
    std::vector<std::string> vids(vc);
    for (uint32_t i = 0; i < vc; ++i) if (!r.str(vids[i])) { setLastError("Truncated SSF1 vertices"); return 0u; }
    frame::SplineCageData cage;
    if (!readCage(r, cage)) { setLastError("Malformed SSF1 cage"); return 0u; }
    frame::spline_authoring::editTangentsById(cage, vids, mode, hasAnchor ? &anchor : nullptr);
    WireBufWriter w;
    w.tag("SSFO");
    writeCage(w, cage);
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_set_sequence(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid setSegmentsAsSequence input");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    if (!r.tag("SSQ1")) { setLastError("Malformed SSQ1 header"); return 0u; }
    uint32_t sc = 0u;
    if (!r.u32v(sc) || sc > 2000000u) { setLastError("Malformed SSQ1 segments"); return 0u; }
    std::vector<std::string> sids(sc);
    for (uint32_t i = 0; i < sc; ++i) if (!r.str(sids[i])) { setLastError("Truncated SSQ1 segments"); return 0u; }
    frame::SplineCageData cage;
    if (!readCage(r, cage)) { setLastError("Malformed SSQ1 cage"); return 0u; }
    const bool withCells = r.pos < r.len;
    if (withCells && (!readCageCells(r, cage) || r.pos != r.len)) {
        setLastError("Malformed SSQ1 cells");
        return 0u;
    }
    const auto res = frame::spline_authoring::setSegmentsAsSequence(cage, sids);
    WireBufWriter w;
    w.tag("SSQO");
    w.u8v((res.ok ? 1u : 0u) | (res.closed ? 2u : 0u));
    w.str(res.reason);
    w.str(res.sequence);
    w.u32v(static_cast<uint32_t>(res.segments.size()));
    for (const auto& s : res.segments) w.str(s);
    if (res.ok) writeCage(w, cage);
    if (res.ok && withCells) writeCageCells(w, cage);
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_resolve_topology(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid resolveSplineTopology input");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    if (!r.tag("STO1")) { setLastError("Malformed STO1 header"); return 0u; }
    frame::SplineCageData cage;
    if (!readCage(r, cage)) { setLastError("Malformed STO1 cage"); return 0u; }

    const auto res = frame::spline_authoring::resolveSplineTopology(cage);
    WireBufWriter w;
    w.tag("STOO");
    w.u32v(static_cast<uint32_t>(res.components.size()));
    for (const auto& c : res.components) {
        w.u32v(static_cast<uint32_t>(c.vertices.size()));
        for (const auto& v : c.vertices) w.str(v);
        w.u32v(static_cast<uint32_t>(c.edges.size()));
        for (const auto& e : c.edges) w.str(e);
    }
    auto writeEdgeRef = [&](const frame::spline_authoring::TopologyEdgeRef& e) {
        w.str(e.id); w.str(e.from); w.str(e.to); w.u8v(e.reversed ? 1u : 0u);
    };
    w.u32v(static_cast<uint32_t>(res.contours.size()));
    for (const auto& c : res.contours) {
        w.str(c.id);
        w.u32v(static_cast<uint32_t>(c.vertices.size()));
        for (const auto& v : c.vertices) w.str(v);
        w.u32v(static_cast<uint32_t>(c.edges.size()));
        for (const auto& e : c.edges) writeEdgeRef(e);
        w.u8v((c.planar ? 1u : 0u) | (c.hasPlane ? 2u : 0u));
        if (c.hasPlane) writeTopologyPlane(w, c.plane);
    }
    w.u32v(static_cast<uint32_t>(res.patchCells.size()));
    for (const auto& pc : res.patchCells) {
        w.str(pc.id);
        w.u32v(static_cast<uint32_t>(pc.vertices.size()));
        for (const auto& v : pc.vertices) w.str(v);
        w.u32v(static_cast<uint32_t>(pc.edges.size()));
        for (const auto& e : pc.edges) writeEdgeRef(e);
        w.u32v(static_cast<uint32_t>(pc.loops.size()));
        for (const auto& lp : pc.loops) {
            w.u32v(static_cast<uint32_t>(lp.size()));
            for (const auto& e : lp) writeEdgeRef(e);
        }
        w.u8v((pc.planar ? 1u : 0u) | (pc.hasPlane ? 2u : 0u));
        if (pc.hasPlane) writeTopologyPlane(w, pc.plane);
    }
    w.u32v(static_cast<uint32_t>(res.warnings.size()));
    for (const auto& warn : res.warnings) w.str(warn);
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_validate(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid validateSpline input");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    frame::spline_authoring::RawValidationCage raw{};
    if (!r.tag("SVL1") || !r.f64v(raw.approxAngle)) { setLastError("Malformed SVL1 header"); return 0u; }
    uint32_t vc = 0u, fc = 0u, sc = 0u, qc = 0u;
    if (!r.u32v(vc) || vc > 2000000u) { setLastError("Malformed SVL1 vertices"); return 0u; }
    raw.vertices.resize(vc);
    for (uint32_t i = 0; i < vc; ++i) {
        uint8_t vf = 0u;
        if (!r.str(raw.vertices[i].id) || !r.u8v(vf) ||
            !r.f64v(raw.vertices[i].pos.x) || !r.f64v(raw.vertices[i].pos.y) || !r.f64v(raw.vertices[i].pos.z)) {
            setLastError("Truncated SVL1 vertex");
            return 0u;
        }
        raw.vertices[i].validFinite = (vf != 0u);
    }
    if (!r.u32v(fc) || fc > 2000000u) { setLastError("Malformed SVL1 freeHandles"); return 0u; }
    raw.freeHandles.resize(fc);
    for (uint32_t i = 0; i < fc; ++i) {
        uint8_t vf = 0u;
        if (!r.str(raw.freeHandles[i].vertexId) || !r.u8v(vf)) { setLastError("Truncated SVL1 freeHandle"); return 0u; }
        raw.freeHandles[i].valid = (vf != 0u);
    }
    if (!r.u32v(sc) || sc > 2000000u) { setLastError("Malformed SVL1 segments"); return 0u; }
    raw.segments.resize(sc);
    for (uint32_t i = 0; i < sc; ++i) {
        auto& s = raw.segments[i];
        uint8_t fl = 0u;
        if (!r.str(s.id) || !r.str(s.a) || !r.str(s.b) || !r.u8v(fl) ||
            !r.f64v(s.ha.x) || !r.f64v(s.ha.y) || !r.f64v(s.ha.z) ||
            !r.f64v(s.hb.x) || !r.f64v(s.hb.y) || !r.f64v(s.hb.z)) {
            setLastError("Truncated SVL1 segment");
            return 0u;
        }
        s.validHandles = (fl & 1u) != 0u;
        s.soft = (fl & 2u) != 0u;
        s.hasApproxAngle = (fl & 4u) != 0u;
        if (s.hasApproxAngle && !r.f64v(s.approxAngle)) { setLastError("Truncated SVL1 seg angle"); return 0u; }
    }
    if (!r.u32v(qc) || qc > 2000000u) { setLastError("Malformed SVL1 sequences"); return 0u; }
    raw.sequences.resize(qc);
    for (uint32_t i = 0; i < qc; ++i) {
        auto& q = raw.sequences[i];
        uint8_t fl = 0u;
        uint32_t sl = 0u;
        if (!r.str(q.id) || !r.u8v(fl) || !r.str(q.first) || !r.u32v(sl) || sl > 4000000u) {
            setLastError("Truncated SVL1 sequence");
            return 0u;
        }
        q.closed = (fl & 1u) != 0u;
        q.hasFirst = (fl & 2u) != 0u;
        q.segments.resize(sl);
        for (uint32_t j = 0; j < sl; ++j) if (!r.str(q.segments[j])) { setLastError("Truncated SVL1 seq seg"); return 0u; }
    }

    const auto res = frame::spline_authoring::validateSplineRaw(raw);
    WireBufWriter w;
    w.tag("SVLO");
    w.u8v(res.ok ? 1u : 0u);
    w.u32v(static_cast<uint32_t>(res.errors.size()));
    for (const auto& e : res.errors) w.str(e);
    w.u32v(static_cast<uint32_t>(res.warnings.size()));
    for (const auto& wn : res.warnings) w.str(wn);
    w.u32v(res.vertices);
    w.u32v(res.segments);
    w.u32v(res.sequences);
    w.u32v(res.approximationPoints);
    return storeBytesResult(std::move(w.data));
}

// =============================================================================
// Shared Clearance (Closest Points & Swept Travel), Belt Routing, Stock Audit
// =============================================================================

namespace {

bool readClearanceMeshSet(WireBufReader& r, std::vector<frame::clearance::ClearanceMesh>& out) {
    uint32_t count = 0u;
    if (!r.u32v(count) || count > 200000u) return false;
    out.clear();
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        std::string id, occId;
        frame::Mat4d world = frame::Mat4d::identity();
        double coordScale = 1.0;
        uint32_t vCount = 0u, iCount = 0u;
        if (!r.str(id) || !r.str(occId) || !r.f64v(coordScale)) return false;
        for (int k = 0; k < 16; ++k) if (!r.f64v(world.m[k])) return false;
        if (!r.u32v(vCount) || vCount > 20000000u) return false;
        const size_t posBytes = static_cast<size_t>(vCount) * 3u * sizeof(float);
        if (!r.need(posBytes)) return false;
        std::vector<float> pos(static_cast<size_t>(vCount) * 3u);
        if (posBytes > 0u) std::memcpy(pos.data(), r.ptr + r.pos, posBytes);
        r.pos += posBytes;

        if (!r.u32v(iCount) || iCount > 60000000u) return false;
        const size_t idxBytes = static_cast<size_t>(iCount) * sizeof(uint32_t);
        if (!r.need(idxBytes)) return false;
        std::vector<uint32_t> idx(iCount);
        if (idxBytes > 0u) std::memcpy(idx.data(), r.ptr + r.pos, idxBytes);
        r.pos += idxBytes;

        out.push_back(frame::clearance::buildClearanceMesh(
            std::move(id), std::move(occId), pos.data(), vCount, idx.data(), iCount, world, coordScale));
    }
    return true;
}

bool readStringSet(WireBufReader& r, std::unordered_set<std::string>& out) {
    uint32_t n = 0u;
    if (!r.u32v(n) || n > 1000000u) return false;
    out.clear();
    out.reserve(n);
    for (uint32_t i = 0; i < n; ++i) {
        std::string s;
        if (!r.str(s)) return false;
        out.insert(std::move(s));
    }
    return true;
}

void writeVec3d(WireBufWriter& w, const frame::Vec3d& v) {
    w.f64v(v.x); w.f64v(v.y); w.f64v(v.z);
}

bool readVec3d(WireBufReader& r, frame::Vec3d& v) {
    return r.f64v(v.x) && r.f64v(v.y) && r.f64v(v.z);
}

void writeSweptContact(WireBufWriter& w, const frame::clearance::SweptContact& c) {
    w.u8v((c.hit ? 1u : 0u) | (c.intersecting ? 2u : 0u));
    w.f64v(c.travel);
    w.f64v(c.distance);
    writeVec3d(w, c.pointA);
    writeVec3d(w, c.pointB);
    w.str(c.fromId);
    w.str(c.toId);
    w.str(c.fromOccurrence);
    w.str(c.toOccurrence);
}

void writeCageCellsOnly(WireBufWriter& w, const frame::SplineCageData& c) {
    w.u32v(static_cast<uint32_t>(c.sourceCells.size()));
    for (const auto& cell : c.sourceCells) {
        w.u8v(cell.gridKind);
        w.u8v((cell.hasPlanar ? 1u : 0u) | (cell.planar ? 2u : 0u));
        w.u32v(static_cast<uint32_t>(cell.loops.size()));
        for (const auto& lp : cell.loops) {
            w.u32v(static_cast<uint32_t>(lp.size()));
            for (const auto& ref : lp) {
                w.u32v(ref.edge);
                w.u8v(ref.reversed ? 1u : 0u);
            }
        }
    }
}

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_clearance_closest(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid clearanceClosest input");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    if (!r.tag("CLC1")) { setLastError("Malformed CLC1 header"); return 0u; }
    frame::Vec3d shiftA{};
    std::vector<frame::clearance::ClearanceMesh> setA, setB;
    std::unordered_set<std::string> excludedIds, excludedPairs;
    if (!readVec3d(r, shiftA) ||
        !readClearanceMeshSet(r, setA) ||
        !readClearanceMeshSet(r, setB) ||
        !readStringSet(r, excludedIds) ||
        !readStringSet(r, excludedPairs)) {
        setLastError("Malformed CLC1 payload");
        return 0u;
    }
    uint32_t checked = 0u, excluded = 0u;
    const auto res = frame::clearance::computeClosestPoints(
        setA, setB, shiftA, &excludedIds, &excludedPairs, &checked, &excluded);

    WireBufWriter w;
    w.tag("CLCO");
    w.u8v((res.valid ? 1u : 0u) | (res.intersecting ? 2u : 0u));
    w.f64v(res.distance);
    writeVec3d(w, res.pointA);
    writeVec3d(w, res.pointB);
    w.str(res.idA);
    w.str(res.idB);
    w.str(res.occurrenceA);
    w.str(res.occurrenceB);
    w.u32v(res.triA);
    w.u32v(res.triB);
    w.u32v(checked);
    w.u32v(excluded);
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_clearance_swept(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid clearanceSwept input");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    if (!r.tag("CLS1")) { setLastError("Malformed CLS1 header"); return 0u; }
    frame::clearance::SweptClearanceOptions opts{};
    std::vector<frame::clearance::ClearanceMesh> movingSet, staticSet;
    if (!readVec3d(r, opts.direction) ||
        !r.f64v(opts.travelMin) || !r.f64v(opts.travelMax) ||
        !r.f64v(opts.clearanceMargin) || !r.f64v(opts.tolerance) ||
        !readClearanceMeshSet(r, movingSet) ||
        !readClearanceMeshSet(r, staticSet) ||
        !readStringSet(r, opts.excludedIds) ||
        !readStringSet(r, opts.excludedPairs)) {
        setLastError("Malformed CLS1 payload");
        return 0u;
    }
    const auto res = frame::clearance::computeSweptClearance(movingSet, staticSet, opts);

    WireBufWriter w;
    w.tag("CLSO");
    w.u8v((res.valid ? 1u : 0u) | (res.clear ? 2u : 0u));
    w.u32v(res.pairsChecked);
    w.u32v(res.excludedPairs);
    w.f64v(res.travelMin);
    w.f64v(res.travelMax);
    w.f64v(res.clearanceMargin);
    writeSweptContact(w, res.firstContact);
    writeSweptContact(w, res.minClearance);
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_belt_route(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid beltRoute input");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    if (!r.tag("BLT1")) { setLastError("Malformed BLT1 header"); return 0u; }
    uint8_t flags = 0u, buildMode = 0u;
    frame::belt_routing::BeltRouteInput inp{};
    if (!r.u8v(flags) || !r.u8v(buildMode)) { setLastError("Malformed BLT1 flags"); return 0u; }
    inp.closed             = (flags & 1u) != 0u;
    inp.hasStartAttachment = (flags & 2u) != 0u;
    inp.hasEndAttachment   = (flags & 4u) != 0u;
    if (inp.hasStartAttachment && !readVec3d(r, inp.startAttachment)) { setLastError("Malformed BLT1 start"); return 0u; }
    if (inp.hasEndAttachment && !readVec3d(r, inp.endAttachment)) { setLastError("Malformed BLT1 end"); return 0u; }
    if (!r.f64v(inp.section.width) || !r.f64v(inp.section.backingOffset) || !r.f64v(inp.section.tipOffset) ||
        !r.f64v(inp.initialTwistDeg) || !r.f64v(inp.approxAngleDeg)) {
        setLastError("Malformed BLT1 section");
        return 0u;
    }
    uint32_t rCount = 0u;
    if (!r.u32v(rCount) || rCount > 10000u) { setLastError("Malformed BLT1 roller count"); return 0u; }
    inp.rollers.resize(rCount);
    for (uint32_t i = 0; i < rCount; ++i) {
        auto& rl = inp.rollers[i];
        uint8_t side = 0u;
        int32_t ws = 0;
        if (!r.str(rl.id) || !readVec3d(r, rl.center) || !readVec3d(r, rl.axis) ||
            !r.f64v(rl.pitchRadius) || !r.u8v(side) || !r.i32v(ws) || !r.f64v(rl.twistAfterDeg)) {
            setLastError("Malformed BLT1 roller");
            return 0u;
        }
        rl.side = (side == 1u) ? frame::belt_routing::BeltSide::Back : frame::belt_routing::BeltSide::Tooth;
        rl.wrapSign = ws;
    }

    const auto res = frame::belt_routing::solveBeltRoute(inp);
    frame::SplineCageData cage{};
    bool hasCage = false;
    if (res.ok && buildMode == 1u) {
        hasCage = frame::belt_routing::buildBeltPitchSplineCage(res, inp.approxAngleDeg, cage);
    } else if (res.ok && buildMode == 2u) {
        hasCage = frame::belt_routing::buildBeltSurfaceCage(res, inp.approxAngleDeg, cage);
    }

    WireBufWriter w;
    w.tag("BLTO");
    w.u8v((res.ok ? 1u : 0u) | (res.closed ? 2u : 0u) | (hasCage ? 4u : 0u));
    w.str(res.error);
    w.f64v(res.pitchLengthMm);
    w.f64v(res.totalWrapDeg);
    w.f64v(res.totalArcMm);
    w.f64v(res.totalSpanMm);
    w.f64v(res.section.width);
    w.f64v(res.section.backingOffset);
    w.f64v(res.section.tipOffset);

    w.u32v(static_cast<uint32_t>(res.rollers.size()));
    for (const auto& rl : res.rollers) {
        w.str(rl.id);
        writeVec3d(w, rl.center);
        writeVec3d(w, rl.axis);
        w.f64v(rl.pitchRadius);
        w.u8v(rl.side == frame::belt_routing::BeltSide::Back ? 1u : 0u);
        w.i32v(rl.wrapSign);
        writeVec3d(w, rl.entryPoint);
        writeVec3d(w, rl.exitPoint);
        writeVec3d(w, rl.entryRadial);
        writeVec3d(w, rl.exitRadial);
        w.f64v(rl.wrapAngleDeg);
        w.f64v(rl.arcLengthMm);
    }

    w.u32v(static_cast<uint32_t>(res.spans.size()));
    for (const auto& sp : res.spans) {
        w.str(sp.fromId);
        w.str(sp.toId);
        writeVec3d(w, sp.startPoint);
        writeVec3d(w, sp.endPoint);
        writeVec3d(w, sp.direction);
        w.f64v(sp.lengthMm);
        w.f64v(sp.twistDeg);
        w.u8v(sp.crossed ? 1u : 0u);
        writeVec3d(w, sp.startToothDir);
        writeVec3d(w, sp.endToothDir);
        writeVec3d(w, sp.startWidthDir);
        writeVec3d(w, sp.endWidthDir);
    }

    if (hasCage) {
        writeCage(w, cage);
        writeCageCellsOnly(w, cage);
    }
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_stock_audit(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid stockAudit input");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    if (!r.tag("STK1")) { setLastError("Malformed STK1 header"); return 0u; }
    frame::stock_audit::StockSheetInput inp{};
    uint8_t flags = 0u;
    if (!r.str(inp.id) || !r.str(inp.name) || !r.u8v(flags) ||
        !r.f64v(inp.coordScale) || !r.f64v(inp.cutterAllowanceMm) || !r.f64v(inp.edgeAllowanceMm)) {
        setLastError("Malformed STK1 sheet header");
        return 0u;
    }
    inp.checkSheetEdge = (flags & 1u) != 0u;
    for (int k = 0; k < 16; ++k) if (!r.f64v(inp.worldMatrix.m[k])) { setLastError("Malformed STK1 matrix"); return 0u; }
    if (!readCage(r, inp.sheetCage)) { setLastError("Malformed STK1 sheet cage"); return 0u; }

    uint32_t cCount = 0u;
    if (!r.u32v(cCount) || cCount > 100000u || !r.canReadCount(cCount, 160u)) { setLastError("Malformed STK1 contour count"); return 0u; }
    inp.contours.resize(cCount);
    for (uint32_t i = 0; i < cCount; ++i) {
        auto& ci = inp.contours[i];
        uint32_t cidCount = 0u;
        if (!r.str(ci.id) || !r.str(ci.name) || !r.f64v(ci.coordScale) || !r.u32v(ci.consumerCount) ||
            !r.u32v(cidCount) || !r.canReadCount(cidCount, 4u)) {
            setLastError("Malformed STK1 contour header");
            return 0u;
        }
        ci.consumerIds.resize(cidCount);
        for (uint32_t j = 0; j < cidCount; ++j) if (!r.str(ci.consumerIds[j])) return 0u;
        for (int k = 0; k < 16; ++k) if (!r.f64v(ci.worldMatrix.m[k])) return 0u;
        if (!readCage(r, ci.cage)) { setLastError("Malformed STK1 contour cage"); return 0u; }
    }

    const auto rep = frame::stock_audit::auditStockSheet(inp);

    WireBufWriter w;
    w.tag("STKO");
    w.u8v(rep.ok ? 1u : 0u);
    w.str(rep.error);
    w.str(rep.id);
    w.str(rep.name);
    w.f64v(rep.sheetAreaMm2);
    w.f64v(rep.sheetWidthMm);
    w.f64v(rep.sheetHeightMm);
    w.f64v(rep.installedAreaMm2);
    w.f64v(rep.spareAreaMm2);
    w.f64v(rep.totalUsedAreaMm2);
    w.f64v(rep.wasteAreaMm2);
    w.f64v(rep.installedYieldPct);
    w.f64v(rep.spareYieldPct);
    w.f64v(rep.totalYieldPct);
    w.u32v(rep.installedCount);
    w.u32v(rep.spareCount);
    w.f64v(rep.cutterAllowanceMm);
    w.f64v(rep.edgeAllowanceMm);
    w.f64v(rep.minContourGapMm);

    w.u32v(static_cast<uint32_t>(rep.contours.size()));
    for (const auto& c : rep.contours) {
        w.str(c.id);
        w.str(c.name);
        w.f64v(c.areaMm2);
        w.f64v(c.perimeterMm);
        w.f64v(c.widthMm);
        w.f64v(c.heightMm);
        w.f64v(c.minGapToPeerMm);
        w.f64v(c.minGapToEdgeMm);
        w.u8v((c.consumed ? 1u : 0u) | (c.spare ? 2u : 0u) | (c.outOfBounds ? 4u : 0u));
        w.u32v(c.consumerCount);
        w.u32v(static_cast<uint32_t>(c.consumerIds.size()));
        for (const auto& cid : c.consumerIds) w.str(cid);
    }

    w.u32v(static_cast<uint32_t>(rep.clearanceViolations.size()));
    for (const auto& v : rep.clearanceViolations) {
        w.str(v.kind);
        w.str(v.idA);
        w.str(v.nameA);
        w.str(v.idB);
        w.str(v.nameB);
        w.f64v(v.gapMm);
        w.f64v(v.requiredMm);
        w.u8v(v.overlapping ? 1u : 0u);
        writeVec3d(w, v.pointA);
        writeVec3d(w, v.pointB);
    }
    return storeBytesResult(std::move(w.data));
}
