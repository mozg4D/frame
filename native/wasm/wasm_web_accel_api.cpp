#include "frame_wasm_abi.hpp"
#include "core/expansion_budget.hpp"
#include "geometry/cage_resolver.hpp"
#include "editor/clearance_measurement.hpp"
#include "geometry/fast_patch_topology.hpp"
#include "geometry/frame_parametric.hpp"
#include "geometry/mesh_edit.hpp"
#include "geometry/mesh_incidence.hpp"
#include "geometry/patch_mask.hpp"
#include "geometry/quad_spline_patch.hpp"
#include "scene/material_aliases.hpp"
#include "scene/material.hpp"
#include "../shaders/shared/frame_studio.h"
#include "geometry/source_accuracy.hpp"
#include "geometry/spline_authoring.hpp"
#include "geometry/spline_bevel.hpp"
#include "geometry/spline_edit.hpp"
#include "geometry/spline_generators.hpp"
#include "geometry/spline_line_cut.hpp"
#include "geometry/spline_outline.hpp"
#include "geometry/spline_outline_cage.hpp"
#include "geometry/spline_primitives.hpp"
#include "geometry/spline_font.hpp"
#include "geometry/ui_surface.hpp"
#include "geometry/ui_tooltip.hpp"
#include "geometry/ui_lcd.hpp"
#include "geometry/spline_sampling.hpp"
#include "editor/creation_edit.hpp"
#include "io/hash_codec.hpp"
#include "editor/command_bus.hpp"
#include "editor/spline_ops_edit.hpp"
#include "geometry/surface_builder.hpp"
#include "geometry/surface_recognition.hpp"
#include "geometry/uv_tools.hpp"
#include "io/mesh_io.hpp"
#include "io/gltf_io.hpp"
#include "io/radiance.hpp"
#include "scene/morph_math.hpp"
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
#include <list>
#include <deque>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace frame::wasm_abi {

namespace {

constexpr double kPi = 3.14159265358979323846;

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

struct FastPatchPlanSlot {
    frame::fast_patch::FastPatchTopologyResult result;
    WasmFastPatchPlanHeader header{};
    std::vector<frame::Vec4f> controls;
};

std::unordered_map<uint32_t, std::unique_ptr<BlasSlot>>          gBlas;
std::unordered_map<uint32_t, std::unique_ptr<TlasSlot>>          gTlas;
std::unordered_map<uint32_t, std::unique_ptr<DeleteSlot>>        gDeletes;
std::unordered_map<uint32_t, std::unique_ptr<PolyEditSlot>>      gPolyEdits;
std::unordered_map<uint32_t, std::unique_ptr<FastPatchPlanSlot>> gFastPatchPlans;
std::unordered_map<uint32_t, std::unique_ptr<frame::ClonerPathPlan>> gClonerPaths;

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
    if (totalTris64 > std::vector<float>{}.max_size() / (2u * 16u)) {
        setLastError("BVH BLAS nodes exceed addressable storage");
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
        slot->header.winding = 0u;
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
    frame::geometry::OpticalVolume volume;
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

            volume.add({x0, y0, z0}, {x1, y1, z1}, {x2, y2, z2});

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
    h.winding = static_cast<uint32_t>(volume.winding());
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
// 2b. Path Tracer Scene Kernels (mode 0=emissive, 1=tlas_refit, 2=blas_refit_order)
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_pathtracer_scene_v1(
    uint32_t mode, uint8_t* data, uint32_t bytes) {
    setLastError("");
    auto subrangeOk = [bytes](uint32_t off, uint64_t count, size_t elemBytes, size_t align) noexcept -> bool {
        if (align > 1u && (off % align) != 0u) return false;
        if (off > bytes) return false;
        if (count == 0u) return true;
        return count <= static_cast<uint64_t>(bytes - off) / elemBytes;
    };

    if (mode == 0u) {
        // Mode 0: Emissive triangle CDF & total power (matches rebuildEmissiveTris 1:1)
        if (!data || bytes < sizeof(PtEmissiveHeader) ||
            !readableRange(data, bytes, 1u, alignof(double))) {
            setLastError("Invalid pathtracer emissive input buffer");
            return 0u;
        }
        PtEmissiveHeader hdr{};
        std::memcpy(&hdr, data, sizeof(hdr));
        if (hdr.magic != 0x4D455450u || hdr.flags != 0u || hdr.matStride < 4u ||
            (hdr.triGeomCount % 12u) != 0u || (hdr.triShadingCount % 4u) != 0u ||
            !subrangeOk(hdr.matOffset, static_cast<uint64_t>(hdr.matCount) * hdr.matStride, sizeof(float), alignof(float)) ||
            !subrangeOk(hdr.meshTableOffset, hdr.meshCount, sizeof(PtEmissiveMeshDesc), alignof(PtEmissiveMeshDesc)) ||
            !subrangeOk(hdr.occTableOffset, hdr.occCount, sizeof(PtEmissiveOccDesc), alignof(PtEmissiveOccDesc)) ||
            !subrangeOk(hdr.triGeomOffset, hdr.triGeomCount, sizeof(float), alignof(float)) ||
            !subrangeOk(hdr.triShadingOffset, hdr.triShadingCount, sizeof(uint32_t), alignof(uint32_t)) ||
            !subrangeOk(hdr.faceMatOffset, hdr.faceMatWordCount, sizeof(uint32_t), alignof(uint32_t))) {
            setLastError("Malformed pathtracer emissive packet");
            return 0u;
        }

        const auto* matData = reinterpret_cast<const float*>(data + hdr.matOffset);
        const auto* meshes = reinterpret_cast<const PtEmissiveMeshDesc*>(data + hdr.meshTableOffset);
        const auto* occs = reinterpret_cast<const PtEmissiveOccDesc*>(data + hdr.occTableOffset);
        const auto* triGeomPool = reinterpret_cast<const float*>(data + hdr.triGeomOffset);
        const auto* triShadingPool = reinterpret_cast<const uint32_t*>(data + hdr.triShadingOffset);
        const auto* faceMatPool = reinterpret_cast<const uint32_t*>(data + hdr.faceMatOffset);
        const uint32_t totalTgTris = hdr.triGeomCount / 12u;
        const uint32_t totalTsTris = hdr.triShadingCount / 4u;

        for (uint32_t mi = 0u; mi < hdr.meshCount; ++mi) {
            const auto& md = meshes[mi];
            if (md.reserved != 0u ||
                md.triGeomStart > totalTgTris || md.triCount > totalTgTris - md.triGeomStart ||
                md.triShadingStart > totalTsTris || md.triCount > totalTsTris - md.triShadingStart) {
                setLastError("Invalid pathtracer emissive mesh descriptor");
                return 0u;
            }
        }
        uint64_t upperTris = 0u;
        for (uint32_t oi = 0u; oi < hdr.occCount; ++oi) {
            const auto& od = occs[oi];
            if (od.reserved != 0u || (od.flags & ~3u) != 0u || od.meshIndex >= hdr.meshCount) {
                setLastError("Invalid pathtracer emissive occurrence descriptor");
                return 0u;
            }
            if ((od.flags & 1u) != 0u &&
                (od.faceMatStart > hdr.faceMatWordCount || od.faceMatWords > hdr.faceMatWordCount - od.faceMatStart)) {
                setLastError("Invalid pathtracer face material range");
                return 0u;
            }
            upperTris += meshes[od.meshIndex].triCount;
        }

        if (upperTris == 0u) {
            std::vector<uint8_t> empty(16u, 0u);
            return storeBytesResult(std::move(empty));
        }

        struct EmissiveRec {
            uint32_t slot;
            uint32_t tri;
            double   power;
        };
        static_assert(sizeof(EmissiveRec) == 16);

        frame::ExpansionBudget budget{frame::ExpansionBudget::remainingBytes()};
        std::vector<EmissiveRec> recs;
        double total = 0.0;

        for (uint32_t oi = 0u; oi < hdr.occCount; ++oi) {
            const auto& occ = occs[oi];
            const auto& mesh = meshes[occ.meshIndex];
            const float* tgBase = triGeomPool + static_cast<size_t>(mesh.triGeomStart) * 12u;
            const uint32_t* tsBase = triShadingPool + static_cast<size_t>(mesh.triShadingStart) * 4u;
            const bool hasFm = (occ.flags & 1u) != 0u;
            const bool wideFm = (occ.flags & 2u) != 0u;
            const uint32_t* fmWords = hasFm ? (faceMatPool + occ.faceMatStart) : nullptr;
            const double* w = occ.worldMat;

            for (uint32_t t = 0u; t < mesh.triCount; ++t) {
                uint32_t mid = occ.baseMat;
                if (hasFm) {
                    const uint32_t face = tsBase[static_cast<size_t>(t) * 4u + 3u];
                    if (wideFm) {
                        if (face >= occ.faceMatWords) {
                            setLastError("Pathtracer face material index out of bounds");
                            return 0u;
                        }
                        mid = fmWords[face];
                    } else {
                        const uint32_t wi = face >> 1u;
                        if (wi >= occ.faceMatWords) {
                            setLastError("Pathtracer face material index out of bounds");
                            return 0u;
                        }
                        mid = (fmWords[wi] >> ((face & 1u) * 16u)) & 0xffffu;
                    }
                }
                if (mid >= hdr.matCount) continue;
                const size_t k = static_cast<size_t>(mid) * hdr.matStride;
                const double lum = (0.2126 * static_cast<double>(matData[k]) +
                                    0.7152 * static_cast<double>(matData[k + 1u]) +
                                    0.0722 * static_cast<double>(matData[k + 2u])) *
                                   static_cast<double>(matData[k + 3u]);
                if (!(lum > 1e-5)) continue;

                const size_t g = static_cast<size_t>(t) * 12u;
                const double x = static_cast<double>(tgBase[g + 4u]);
                const double y = static_cast<double>(tgBase[g + 5u]);
                const double z = static_cast<double>(tgBase[g + 6u]);
                const double u = static_cast<double>(tgBase[g + 8u]);
                const double v = static_cast<double>(tgBase[g + 9u]);
                const double d = static_cast<double>(tgBase[g + 10u]);
                const double ax = w[0] * x + w[4] * y + w[8] * z;
                const double ay = w[1] * x + w[5] * y + w[9] * z;
                const double az = w[2] * x + w[6] * y + w[10] * z;
                const double bx = w[0] * u + w[4] * v + w[8] * d;
                const double by = w[1] * u + w[5] * v + w[9] * d;
                const double bz = w[2] * u + w[6] * v + w[10] * d;
                const double nx = ay * bz - az * by;
                const double ny = az * bx - ax * bz;
                const double nz = ax * by - ay * bx;
                const double area = 0.5 * std::sqrt(nx * nx + ny * ny + nz * nz);
                if (!(area > 1e-10)) continue;

                if (hdr.maxEmissiveTris > 0u && recs.size() >= hdr.maxEmissiveTris) {
                    setLastError("Emissive triangles exceed the GPU buffer size");
                    return 0u;
                }
                if (recs.size() == recs.capacity()) {
                    const size_t nextCap = std::max<size_t>(256u, recs.capacity() * 2u);
                    if (nextCap > recs.max_size() ||
                        !budget.take(static_cast<uint64_t>(nextCap - recs.capacity()) * sizeof(EmissiveRec))) {
                        setLastError("Emissive triangles exceed the GPU buffer size");
                        return 0u;
                    }
                    recs.reserve(nextCap);
                }
                const double power = area * lum;
                recs.push_back({occ.slot, occ.triOffset + t, power});
                total += power;
            }
        }

        const uint32_t count = static_cast<uint32_t>(recs.size());
        const uint64_t outBytes = 16ull + static_cast<uint64_t>(count) * 16ull;
        if (outBytes > UINT32_MAX || outBytes > std::vector<uint8_t>{}.max_size() || !budget.take(outBytes)) {
            setLastError("Emissive triangles exceed the GPU buffer size");
            return 0u;
        }
        std::vector<uint8_t> out(static_cast<size_t>(outBytes), 0u);
        std::memcpy(out.data() + 0u, &total, 8u);
        std::memcpy(out.data() + 8u, &count, 4u);
        double sum = 0.0;
        for (uint32_t i = 0u; i < count; ++i) {
            const double p = recs[i].power;
            sum += p;
            const float prob = static_cast<float>(p / total);
            const float cdf = (i == count - 1u) ? 1.0f : static_cast<float>(sum / total);
            uint8_t* dst = out.data() + 16u + static_cast<size_t>(i) * 16u;
            std::memcpy(dst + 0u,  &recs[i].slot, 4u);
            std::memcpy(dst + 4u,  &recs[i].tri,  4u);
            std::memcpy(dst + 8u,  &prob,         4u);
            std::memcpy(dst + 12u, &cdf,          4u);
        }
        return storeBytesResult(std::move(out));
    }

    if (mode == 1u) {
        // Mode 1: Bottom-up O(moved) binary TLAS AABB refit (matches updateInstancesAndTLAS 1:1)
        if (!data || bytes < sizeof(PtTlasRefitHeader) ||
            !readableRange(data, bytes, 1u, alignof(uint32_t))) {
            setLastError("Invalid pathtracer TLAS refit input buffer");
            return 0u;
        }
        PtTlasRefitHeader hdr{};
        std::memcpy(&hdr, data, sizeof(hdr));
        if (hdr.magic != 0x52545450u || (hdr.flags & ~1u) != 0u || hdr.reserved != 0u ||
            hdr.nodeCount == 0u || hdr.instanceCount == 0u) {
            setLastError("Malformed pathtracer TLAS refit header");
            return 0u;
        }
        const bool byNodeIds = (hdr.flags & 1u) != 0u;
        const uint64_t nodesBytes = static_cast<uint64_t>(hdr.nodeCount) * 64ull;
        const uint64_t orderBytes = static_cast<uint64_t>(hdr.instanceCount) * 4ull;
        const uint64_t parentsBytes = static_cast<uint64_t>(hdr.nodeCount) * 4ull;
        const uint64_t leafNodeBytes = byNodeIds ? 0ull : static_cast<uint64_t>(hdr.instanceCount) * 4ull;
        const uint64_t dirtyBytes = byNodeIds ? static_cast<uint64_t>(hdr.dirtyCount) * 4ull : static_cast<uint64_t>(hdr.instanceCount);
        const uint64_t boundsBytes = static_cast<uint64_t>(hdr.instanceCount) * 24ull;

        if (!subrangeOk(hdr.nodesOffset, static_cast<uint64_t>(hdr.nodeCount) * 16u, sizeof(float), alignof(float)) ||
            !subrangeOk(hdr.orderOffset, hdr.instanceCount, sizeof(uint32_t), alignof(uint32_t)) ||
            !subrangeOk(hdr.parentsOffset, hdr.nodeCount, sizeof(int32_t), alignof(int32_t)) ||
            (!byNodeIds && !subrangeOk(hdr.leafNodeOffset, hdr.instanceCount, sizeof(int32_t), alignof(int32_t))) ||
            (byNodeIds
                ? !subrangeOk(hdr.dirtyOffset, hdr.dirtyCount, sizeof(uint32_t), alignof(uint32_t))
                : !subrangeOk(hdr.dirtyOffset, hdr.instanceCount, sizeof(uint8_t), 1u)) ||
            !subrangeOk(hdr.boundsOffset, static_cast<uint64_t>(hdr.instanceCount) * 6u, sizeof(float), alignof(float))) {
            setLastError("Malformed pathtracer TLAS refit subranges");
            return 0u;
        }
        auto disjoint = [](uint64_t a0, uint64_t aLen, uint64_t b0, uint64_t bLen) noexcept -> bool {
            if (aLen == 0u || bLen == 0u) return true;
            return a0 + aLen <= b0 || b0 + bLen <= a0;
        };
        if (!disjoint(hdr.nodesOffset, nodesBytes, 0u, sizeof(PtTlasRefitHeader)) ||
            !disjoint(hdr.nodesOffset, nodesBytes, hdr.orderOffset, orderBytes) ||
            !disjoint(hdr.nodesOffset, nodesBytes, hdr.parentsOffset, parentsBytes) ||
            !disjoint(hdr.nodesOffset, nodesBytes, hdr.leafNodeOffset, leafNodeBytes) ||
            !disjoint(hdr.nodesOffset, nodesBytes, hdr.dirtyOffset, dirtyBytes) ||
            !disjoint(hdr.nodesOffset, nodesBytes, hdr.boundsOffset, boundsBytes)) {
            setLastError("Overlapping pathtracer TLAS refit buffers");
            return 0u;
        }

        frame::ExpansionBudget budget{frame::ExpansionBudget::remainingBytes()};
        if (!budget.take(static_cast<uint64_t>(hdr.nodeCount) * 5ull + 4ull)) {
            setLastError("TLAS refit scratch exceeds available memory");
            return 0u;
        }

        auto* nodes = reinterpret_cast<float*>(data + hdr.nodesOffset);
        const auto* order = reinterpret_cast<const uint32_t*>(data + hdr.orderOffset);
        const auto* parents = reinterpret_cast<const int32_t*>(data + hdr.parentsOffset);
        const auto* bounds = reinterpret_cast<const float*>(data + hdr.boundsOffset);
        const float* minX = bounds;
        const float* minY = bounds + hdr.instanceCount;
        const float* minZ = bounds + static_cast<size_t>(hdr.instanceCount) * 2u;
        const float* maxX = bounds + static_cast<size_t>(hdr.instanceCount) * 3u;
        const float* maxY = bounds + static_cast<size_t>(hdr.instanceCount) * 4u;
        const float* maxZ = bounds + static_cast<size_t>(hdr.instanceCount) * 5u;

        std::vector<uint8_t> visited(hdr.nodeCount, 0u);
        std::vector<uint32_t> toUpdate;

        if (byNodeIds) {
            const auto* dirtyIds = reinterpret_cast<const uint32_t*>(data + hdr.dirtyOffset);
            for (uint32_t i = 0u; i < hdr.dirtyCount; ++i) {
                const uint32_t nd = dirtyIds[i];
                if (nd >= hdr.nodeCount) {
                    setLastError("Invalid TLAS dirty node index");
                    return 0u;
                }
                if (!visited[nd]) {
                    visited[nd] = 1u;
                    toUpdate.push_back(nd);
                }
            }
        } else {
            const auto* leafNode = reinterpret_cast<const int32_t*>(data + hdr.leafNodeOffset);
            const uint8_t* dirtyFlags = data + hdr.dirtyOffset;
            for (uint32_t k = 0u; k < hdr.instanceCount; ++k) {
                if (dirtyFlags[k] == 0u) continue;
                const int32_t nd = leafNode[k];
                if (nd < 0 || static_cast<uint32_t>(nd) >= hdr.nodeCount) {
                    setLastError("Invalid TLAS leaf node index");
                    return 0u;
                }
                const uint32_t uNd = static_cast<uint32_t>(nd);
                if (!visited[uNd]) {
                    visited[uNd] = 1u;
                    toUpdate.push_back(uNd);
                }
            }
        }

        const size_t seedCount = toUpdate.size();
        for (size_t si = 0u; si < seedCount; ++si) {
            int32_t p = parents[toUpdate[si]];
            uint32_t hops = 0u;
            while (p >= 0) {
                if (static_cast<uint32_t>(p) >= hdr.nodeCount || ++hops > hdr.nodeCount) {
                    setLastError("Invalid TLAS parent link");
                    return 0u;
                }
                const uint32_t up = static_cast<uint32_t>(p);
                if (visited[up]) break;
                visited[up] = 1u;
                toUpdate.push_back(up);
                p = parents[up];
            }
        }

        std::sort(toUpdate.begin(), toUpdate.end(), std::greater<uint32_t>{});
        const float kInf = std::numeric_limits<float>::infinity();
        for (const uint32_t nIdx : toUpdate) {
            const size_t off = static_cast<size_t>(nIdx) * 16u;
            for (uint32_t side = 0u; side < 2u; ++side) {
                const size_t sOff = off + static_cast<size_t>(side) * 8u;
                uint32_t child = 0u, cnt = 0u;
                std::memcpy(&child, nodes + sOff + 3u, 4u);
                std::memcpy(&cnt, nodes + sOff + 7u, 4u);
                if (cnt == 0xffffffffu) continue;
                float x0 = kInf, y0 = kInf, z0 = kInf, x1 = -kInf, y1 = -kInf, z1 = -kInf;
                if (cnt > 0u) {
                    if (child > hdr.instanceCount || cnt > hdr.instanceCount - child) {
                        setLastError("Invalid TLAS leaf instance range");
                        return 0u;
                    }
                    for (uint32_t k = child; k < child + cnt; ++k) {
                        const uint32_t id = order[k];
                        if (id >= hdr.instanceCount) {
                            setLastError("Invalid TLAS order index");
                            return 0u;
                        }
                        if (minX[id] < x0) x0 = minX[id];
                        if (minY[id] < y0) y0 = minY[id];
                        if (minZ[id] < z0) z0 = minZ[id];
                        if (maxX[id] > x1) x1 = maxX[id];
                        if (maxY[id] > y1) y1 = maxY[id];
                        if (maxZ[id] > z1) z1 = maxZ[id];
                    }
                } else {
                    if (child >= hdr.nodeCount) {
                        setLastError("Invalid TLAS child node index");
                        return 0u;
                    }
                    const size_t cOff = static_cast<size_t>(child) * 16u;
                    uint32_t cCnt0 = 0u, cCnt1 = 0u;
                    std::memcpy(&cCnt0, nodes + cOff + 7u, 4u);
                    std::memcpy(&cCnt1, nodes + cOff + 15u, 4u);
                    if (cCnt0 != 0xffffffffu) {
                        x0 = nodes[cOff + 0u]; y0 = nodes[cOff + 1u]; z0 = nodes[cOff + 2u];
                        x1 = nodes[cOff + 4u]; y1 = nodes[cOff + 5u]; z1 = nodes[cOff + 6u];
                    }
                    if (cCnt1 != 0xffffffffu) {
                        if (nodes[cOff + 8u]  < x0) x0 = nodes[cOff + 8u];
                        if (nodes[cOff + 9u]  < y0) y0 = nodes[cOff + 9u];
                        if (nodes[cOff + 10u] < z0) z0 = nodes[cOff + 10u];
                        if (nodes[cOff + 12u] > x1) x1 = nodes[cOff + 12u];
                        if (nodes[cOff + 13u] > y1) y1 = nodes[cOff + 13u];
                        if (nodes[cOff + 14u] > z1) z1 = nodes[cOff + 14u];
                    }
                }
                nodes[sOff + 0u] = x0; nodes[sOff + 1u] = y0; nodes[sOff + 2u] = z0;
                nodes[sOff + 4u] = x1; nodes[sOff + 5u] = y1; nodes[sOff + 6u] = z1;
            }
        }

        const uint32_t updatedCount = static_cast<uint32_t>(toUpdate.size());
        std::vector<uint8_t> out(4u + static_cast<size_t>(updatedCount) * 4u);
        std::memcpy(out.data(), &updatedCount, 4u);
        if (updatedCount > 0u) {
            std::memcpy(out.data() + 4u, toUpdate.data(), static_cast<size_t>(updatedCount) * 4u);
        }
        return storeBytesResult(std::move(out));
    }

    if (mode == 2u) {
        // Mode 2: BFS bottom-up BLAS refit order & level ranges (matches prepareBlasRefitData 1:1)
        if (!data || bytes < 64u || (bytes % 64u) != 0u ||
            !readableRange(data, bytes, 1u, alignof(uint32_t))) {
            setLastError("Invalid pathtracer BLAS nodes buffer");
            return 0u;
        }
        const uint32_t nCount = bytes / 64u;
        frame::ExpansionBudget budget{frame::ExpansionBudget::remainingBytes()};
        if (!budget.take(static_cast<uint64_t>(nCount) * 17ull + 8ull)) {
            setLastError("BLAS refit order exceeds available memory");
            return 0u;
        }

        const auto* words = reinterpret_cast<const uint32_t*>(data);
        std::vector<uint8_t> seen(nCount, 0u);
        std::vector<uint32_t> bfs;
        bfs.reserve(nCount);
        struct LevelSpan {
            uint32_t start;
            uint32_t count;
        };
        std::vector<LevelSpan> levels;

        bfs.push_back(0u);
        seen[0u] = 1u;
        uint32_t levelStart = 0u;
        while (levelStart < static_cast<uint32_t>(bfs.size())) {
            const uint32_t levelEnd = static_cast<uint32_t>(bfs.size());
            levels.push_back({levelStart, levelEnd - levelStart});
            for (uint32_t idx = levelStart; idx < levelEnd; ++idx) {
                const uint32_t ni = bfs[idx];
                const size_t off = static_cast<size_t>(ni) * 16u;
                if (words[off + 7u] == 0u) {
                    const uint32_t c = words[off + 3u];
                    if (c >= nCount || seen[c]) {
                        setLastError("Invalid BLAS child node index");
                        return 0u;
                    }
                    seen[c] = 1u;
                    bfs.push_back(c);
                }
                if (words[off + 15u] == 0u) {
                    const uint32_t c = words[off + 11u];
                    if (c >= nCount || seen[c]) {
                        setLastError("Invalid BLAS child node index");
                        return 0u;
                    }
                    seen[c] = 1u;
                    bfs.push_back(c);
                }
            }
            levelStart = levelEnd;
        }

        const uint32_t levelCount = static_cast<uint32_t>(levels.size());
        const uint64_t outBytes = 8ull + static_cast<uint64_t>(nCount) * 4ull + static_cast<uint64_t>(levelCount) * 8ull;
        if (outBytes > UINT32_MAX || outBytes > std::vector<uint8_t>{}.max_size()) {
            setLastError("BLAS refit order exceeds addressable storage");
            return 0u;
        }
        std::vector<uint8_t> out(static_cast<size_t>(outBytes), 0u);
        std::memcpy(out.data() + 0u, &nCount, 4u);
        std::memcpy(out.data() + 4u, &levelCount, 4u);
        uint8_t* orderOut = out.data() + 8u;
        uint8_t* rangesOut = out.data() + 8u + static_cast<size_t>(nCount) * 4u;
        uint32_t at = 0u;
        for (uint32_t ri = 0u; ri < levelCount; ++ri) {
            const auto& lv = levels[levelCount - 1u - ri];
            std::memcpy(rangesOut + static_cast<size_t>(ri) * 8u + 0u, &at, 4u);
            std::memcpy(rangesOut + static_cast<size_t>(ri) * 8u + 4u, &lv.count, 4u);
            std::memcpy(orderOut + static_cast<size_t>(at) * 4u, bfs.data() + lv.start,
                        static_cast<size_t>(lv.count) * 4u);
            at += lv.count;
        }
        return storeBytesResult(std::move(out));
    }

    setLastError("Unknown pathtracer scene mode");
    return 0u;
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
    const auto image = frame::io::inspectRadiance({bytesPtr, byteLen});
    if (!image) {
        setLastError("Invalid RGBE header or scanlines");
        return 0u;
    }
    const uint32_t w = cameraSample ? std::min(image->width, 512u) : image->width;
    const uint32_t h = cameraSample ? std::min(image->height, 256u) : image->height;
    const uint64_t pixels = uint64_t(w) * h;
    frame::ExpansionBudget budget{std::min<uint64_t>(frame::ExpansionBudget::available(), std::vector<uint8_t>{}.max_size())};
    if (!budget.take(uint64_t(byteLen) + 8) || pixels > budget.remaining / (4 * sizeof(float))) {
        setLastError("RGBE output exceeds available memory");
        return 0u;
    }
    const size_t count = static_cast<size_t>(pixels) * 4;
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

FRAME_WASM_EXPORT const frame::studio::FrameStudioPanel* frame_wasm_pt_panels() {
    static_assert(sizeof(frame::studio::FrameStudioPanel) == 10 * sizeof(double));
    return frame::studio::frameStudioPanels;
}

// 0 = supplied linear pixels, 1 = studio, 2 = sky under authored lights, 3 = black.
FRAME_WASM_EXPORT uint32_t frame_wasm_env_pack_f16_cdf(
    const float* rgbaPtr, uint32_t width, uint32_t height, uint32_t mode) {
    setLastError("");
    const uint64_t pixelCount = uint64_t(width) * height;
    const auto budget = std::min<frame::u64>(frame::ExpansionBudget::available(), std::vector<uint8_t>{}.max_size());
    if (!pixelCount || mode > 3 || pixelCount > budget / 12u ||
        (!mode && (!rgbaPtr || !readableStrideRange(rgbaPtr, pixelCount, 4u, sizeof(float), alignof(float)))) ||
        8u + pixelCount * 8u + ((height + pixelCount + 3u) & ~uint64_t(3u)) * 4u +
            (mode == 1 ? uint64_t(width) * sizeof(frame::Vec2d) : pixelCount * (mode ? 0u : 16u)) > budget) {
        setLastError("Environment map buffer out of bounds");
        return 0u;
    }
    const size_t pixels = static_cast<size_t>(pixelCount);
    const size_t halfBytes = pixels * 8u;
    const size_t cdfLen = static_cast<size_t>(height) + pixels;
    const size_t cdfAligned = (cdfLen + 3u) & ~size_t(3u);
    std::vector<uint8_t> out(8u + halfBytes + cdfAligned * 4u, 0u);
    uint16_t* half = reinterpret_cast<uint16_t*>(out.data() + 8u);
    float* cdf = reinterpret_cast<float*>(out.data() + 8u + halfBytes);
    float* marginal = cdf;
    float* conditional = cdf + height;

    std::vector<frame::Vec2d> azimuth(mode == 1 ? width : 0u);
    for (uint32_t x = 0; x < azimuth.size(); ++x) {
        const double phi = ((x + 0.5) / width - 0.5) * kPi * 2;
        azimuth[x] = {std::cos(phi), std::sin(phi)};
    }
    double totalWeight = 0.0;
    for (uint32_t y = 0; y < height; ++y) {
        const double theta = (y + 0.5) * kPi / height, radius = std::sin(theta);
        const double sinT = std::max(1e-4, radius);
        const double dy = mode == 1 || mode == 2 ? std::cos(theta) : 0;
        const auto sky = mode == 1 || mode == 2 ? frame::studio::frameStudioSky(dy) : frame::Vec3d{};
        double rowSum = 0.0;
        const size_t rowPx = static_cast<size_t>(y) * static_cast<size_t>(width);
        for (uint32_t x = 0; x < width; ++x) {
            const size_t at = (rowPx + x) * 4u;
            float fr, fg, fb;
            if (!mode) {
                auto channel = [](float c) { return std::isfinite(c) ? std::clamp(c, 0.0f, 65504.0f) : 0.0f; };
                fr = channel(rgbaPtr[at]);
                fg = channel(rgbaPtr[at + 1u]);
                fb = channel(rgbaPtr[at + 2u]);
            } else {
                auto rgb = sky;
                if (mode == 1)
                    rgb = frame::studio::frameAddStudioPanels(sky, {azimuth[x].x * radius, dy, azimuth[x].y * radius});
                fr = static_cast<float>(rgb.x);
                fg = static_cast<float>(rgb.y);
                fb = static_cast<float>(rgb.z);
            }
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
    double* projOrScreenPtr, uint32_t screenFloatCount,
    const double* linePtr, uint32_t linePointCount,
    const void* visRunsPtr, uint32_t visRunCount,
    const uint32_t* cutFacesPtr, uint32_t cutFaceCount,
    const uint32_t* cutEdgesPtr, uint32_t cutEdgePairCount) {
    setLastError("");
    using frame::mesh_edit::web_poly::LineVisibility;
    using frame::mesh_edit::web_poly::VisibleLineRun;
    static_assert(sizeof(LineVisibility) == 80 && sizeof(VisibleLineRun) == 32);
    if (linePointCount < 2u || !readableStrideRange(linePtr, linePointCount, 2u, sizeof(double), alignof(double))) {
        setLastError("Invalid Line Cut path");
        return 0u;
    }
    // The same path is borrowed across visibility dispatches. No mesh readback
    // is needed to request sample positions or fold the returned face IDs.
    if (flags == 4u) {
        if (!readableRange(projOrScreenPtr, 1u, sizeof(LineVisibility), alignof(LineVisibility)) ||
            (visRunCount && !readableRange(visRunsPtr, visRunCount, sizeof(uint32_t), alignof(uint32_t)))) {
            setLastError("Invalid Line Cut visibility buffers");
            return 0u;
        }
        LineVisibility state;
        std::memcpy(&state, projOrScreenPtr, sizeof(state));
        std::vector<uint8_t> bytes;
        if (!frame::mesh_edit::web_poly::lineVisibilityBatch(state, {linePtr, size_t(linePointCount) * 2u},
                {static_cast<const uint32_t*>(visRunsPtr), visRunCount}, bytes)) {
            setLastError("Invalid Line Cut visibility or insufficient storage");
            return 0u;
        }
        if (visRunCount) std::memcpy(projOrScreenPtr, &state, sizeof(state));
        return storeBytesResult(std::move(bytes));
    }
    const uint32_t triCount = idxCount / 3u;
    const bool hasUv = uvPtr != nullptr && uvFloatCount >= static_cast<size_t>(triCount) * 6u;
    const bool hasProj = (flags & 1u) != 0u;
    const bool hasVis  = (flags & 2u) != 0u;
    const size_t projOrScreenDoubles = hasProj ? 22u : static_cast<size_t>(screenFloatCount);
    if (!readableStrideRange(posPtr, static_cast<uint64_t>(vertCount), 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, idxCount, sizeof(uint32_t), alignof(uint32_t)) ||
        (hasUv && !readableStrideRange(uvPtr, static_cast<uint64_t>(triCount), 6u, sizeof(float), alignof(float))) ||
        (projOrScreenDoubles > 0u && !readableRange(projOrScreenPtr, projOrScreenDoubles, sizeof(double), alignof(double))) ||
        flags > 3u ||
        (visRunCount && !readableRange(visRunsPtr, visRunCount, sizeof(VisibleLineRun), alignof(VisibleLineRun))) ||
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

    frame::mesh_edit::web_poly::PolyEditOutput editOut;
    std::string err;
    if (!frame::mesh_edit::web_poly::lineCut(
            posPtr, vertCount, idxPtr, idxCount, hasUv ? uvPtr : nullptr, uvFloatCount,
            hasProj ? &projParams : nullptr,
            hasProj ? nullptr : projOrScreenPtr, screenFloatCount,
            linePtr, linePointCount,
            hasVis, static_cast<const VisibleLineRun*>(visRunsPtr), visRunCount,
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
                               (conn.hasAnyEdgeFlags ? 4u : 0u) | (conn.hasAnyCellIds ? 8u : 0u) |
                               (conn.triMaterialIds.wide() ? 16u : 0u);
        const uint32_t palN  = static_cast<uint32_t>(conn.materialPalette.size());
        const uint32_t tmN   = static_cast<uint32_t>(conn.triMaterialIds.size());
        const uint32_t teN   = static_cast<uint32_t>(conn.triEdgeFlags.size());
        const uint32_t tcN   = static_cast<uint32_t>(conn.triCellIds.size());
        const size_t tmBytes = conn.triMaterialIds.byteSize();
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

// In-place batches of complete occurrence matrices. Mode 5 reads local surface
// samples and the two owner frames, mode 6 reads a cached spline path.
FRAME_WASM_EXPORT uint32_t frame_wasm_cloner_placements(
    const double* settings, uint32_t total, uint32_t first, uint32_t stride,
    uint32_t count, double* frames, const double* sourceFrame) {
    setLastError("");
    if (!count || !stride || uint64_t(first) + uint64_t(count - 1) * stride >= total ||
        (sourceFrame && !readableRange(sourceFrame, 16, sizeof(double), alignof(double))) ||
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
    const bool surfSample = settings[0] == 5;
    const bool pathPlanMode = settings[0] == 6;
    if ((settings[0] != 0 && settings[0] != 2 && !surfSample && !pathPlanMode) || settings[18] > 1 ||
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
        if (!frame::Mat4d::tryInverseAffine(targetWorld, invTargetWorld) ||
            !frame::Mat4d::tryInverseAffine(clonerWorld, invClonerWorld)) {
            setLastError("Singular Cloner surface transform");
            return 0;
        }
    }
    frame::ClonerParams p;
    p.mode = (surfSample || pathPlanMode) ? frame::ClonerMode::Surface : static_cast<frame::ClonerMode>(settings[0]);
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
    frame::Mat4d source;
    if (sourceFrame) std::memcpy(source.m, sourceFrame, sizeof(source.m));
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
        }
        frame::Mat4d frame;
        if (!plan.next(source, frame, sampled ? &sample : nullptr)) {
            setLastError("Cloner occurrence transform is not finite");
            return 0;
        }
        std::memcpy(frames, frame.m, sizeof(frame.m));
    }
    return 1;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_surface_sample_areas(
    const float* positions, uint32_t vertices, const uint32_t* indices, uint32_t triangles,
    const double* columns, double* cumulative) {
    if (!vertices || !triangles ||
        !readableStrideRange(positions, vertices, 3u, sizeof(float), alignof(float)) ||
        !readableStrideRange(indices, triangles, 3u, sizeof(uint32_t), alignof(uint32_t)) ||
        !readableRange(columns, 9u, sizeof(double), alignof(double)) ||
        !readableRange(cumulative, triangles, sizeof(double), alignof(double))) {
        setLastError("Object Cloner needs a nondegenerate surface");
        return 0;
    }
    double total;
    const char* error = nullptr;
    if (!frame::computeSurfaceSampleAreas(positions, vertices, indices, triangles, columns, total, cumulative, &error)) {
        setLastError(error);
        return 0;
    }
    return 1;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_surface_sample_points_range(
    const float* positions, uint32_t vertices, const uint32_t* indices, uint32_t triangles,
    const double* cumulative, uint32_t firstLo, uint32_t firstHi, uint32_t count, uint32_t seed, double* samples) {
    if (!vertices || !triangles ||
        !readableStrideRange(positions, vertices, 3u, sizeof(float), alignof(float)) ||
        !readableStrideRange(indices, triangles, 3u, sizeof(uint32_t), alignof(uint32_t)) ||
        !readableRange(cumulative, triangles, sizeof(double), alignof(double)) ||
        !readableStrideRange(samples, count, 6u, sizeof(double), alignof(double))) {
        setLastError("Invalid surface sampling inputs");
        return 0;
    }
    const uint64_t first = (uint64_t(firstHi) << 32) | firstLo;
    const char* error = nullptr;
    const frame::SurfaceSampleSource sources[] = {
        {positions, vertices, indices, triangles, cumulative, cumulative[triangles - 1u]}
    };
    if (!frame::sampleSurfacePointsLcgRange(sources, first, 1u, count, seed, samples, nullptr, &error)) {
        setLastError(error);
        return 0;
    }
    return 1u;
}

namespace {

bool patchLimits(frame::patch_lod::Resources& limits, double bytes, double binding) {
    if (!(bytes >= 0 && bytes <= 0x1p53 && binding >= 0 && binding <= 0x1p53)) return false;
    if (bytes) {
        const auto held = frame::ExpansionBudget::available() - limits.host;
        limits.total = bytes > held ? static_cast<uint64_t>(bytes) - held : 0;
    }
    if (binding) limits.binding = static_cast<uint64_t>(binding);
    return true;
}

struct FppReader {
    const uint8_t* ptr = nullptr;
    size_t len = 0u;
    size_t pos = 0u;
    frame::ExpansionBudget heap{frame::ExpansionBudget::remainingBytes()};

    bool readBytes(void* dst, size_t n) {
        if (n > len - pos) return false;
        if (n > 0u) std::memcpy(dst, ptr + pos, n);
        pos += n;
        return true;
    }
    template<class T>
    bool resize(std::vector<T>& values, uint32_t count, size_t wireBytes) {
        if (count > (len - pos) / wireBytes || count > values.max_size() ||
            !heap.take(uint64_t{count} * sizeof(T))) return false;
        values.resize(count);
        return true;
    }
    template<class T>
    bool readArray(std::vector<T>& values, uint32_t count) {
        return resize(values, count, sizeof(T)) && readBytes(values.data(), values.size() * sizeof(T));
    }
    bool readArray(std::span<const uint32_t>& values, uint32_t count) {
        if (count > (len - pos) / sizeof(uint32_t) ||
            (reinterpret_cast<uintptr_t>(ptr + pos) % alignof(uint32_t)) != 0) return false;
        values = {reinterpret_cast<const uint32_t*>(ptr + pos), count};
        pos += values.size_bytes();
        return true;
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
    cage.approxAngle = approxAngle;
    opts.mode = (flags & 1u) ? frame::fast_patch::FastPatchMode::Organic : frame::fast_patch::FastPatchMode::Cad;
    opts.subdiv = subdiv;
    opts.lodScale = lodScale;
    opts.hasPatchUv = (flags & 2u) != 0u;
    opts.hasRingEdges = (flags & 4u) != 0u;
    opts.cacheParameters = (flags & 8u) != 0u;
    opts.captureSubdivKey = (flags & 32u) != 0u;
    const bool hasReuse = (flags & 16u) != 0u;

    // Check the whole mandatory wire layout before the first allocation.
    // Charge the decoded arrays, including nested rows.
    const uint64_t minimum = 24ull * vertCount + 72ull * edgeCount + 8ull * seqCount +
        (opts.hasPatchUv ? 16ull : 12ull) * fillCount + (opts.hasRingEdges ? 4ull * ringEdgeCount : 0) +
        (hasReuse ? 32u : 0u);
    if (minimum > len - r.pos || !r.resize(cage.vertices, vertCount, 24u) ||
        !r.resize(cage.edges, edgeCount, 72u) || !r.resize(cage.sequences, seqCount, 8u) ||
        !r.resize(cage.fills, fillCount, 12u) ||
        (opts.hasPatchUv && !r.resize(opts.patchUvByIndex, fillCount, 4u))) {
        err = "FastPatch input exceeds packet or heap capacity";
        return false;
    }
    for (uint32_t i = 0; i < vertCount; ++i) {
        double xyz[3]{};
        if (!r.readBytes(xyz, sizeof(xyz))) { err = "Truncated FastPatch vertices"; return false; }
        cage.vertices[i] = {xyz[0], xyz[1], xyz[2]};
    }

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

    for (uint32_t i = 0; i < seqCount; ++i) {
        uint32_t closed = 0u, segCnt = 0u;
        if (!r.readU32(closed) || !r.readU32(segCnt) || !r.readArray(cage.sequences[i].segments, segCnt)) {
            err = "FastPatch sequences exceed packet or heap capacity";
            return false;
        }
        cage.sequences[i].closed = closed != 0u;
        for (uint32_t s : cage.sequences[i].segments) {
            if (s >= edgeCount) { err = "FastPatch sequence segment out of bounds"; return false; }
        }
    }

    for (uint32_t i = 0; i < fillCount; ++i) {
        uint32_t gridKind = 0u, planar = 0u, loopCount = 0u;
        if (!r.readU32(gridKind) || !r.readU32(planar) || !r.readU32(loopCount) ||
            !r.resize(cage.fills[i].loops, loopCount, 4u)) {
            err = "Truncated FastPatch fill header";
            return false;
        }
        auto& fill = cage.fills[i];
        fill.grid = gridKind == 2u ? frame::fast_patch::FastPatchGridKind::Lathe
                  : gridKind == 1u ? frame::fast_patch::FastPatchGridKind::Other
                                   : frame::fast_patch::FastPatchGridKind::None;
        fill.planar = planar != 0u;
        for (uint32_t li = 0; li < loopCount; ++li) {
            uint32_t refCount = 0u;
            if (!r.readU32(refCount) || !r.resize(fill.loops[li], refCount, 8u)) {
                err = "Truncated FastPatch loop";
                return false;
            }
            auto& loop = fill.loops[li];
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
        for (uint32_t i = 0; i < fillCount; ++i) {
            uint32_t uvCnt = 0u;
            if (!r.readU32(uvCnt) || !r.resize(opts.patchUvByIndex[i], uvCnt, 16u)) {
                err = "Truncated FastPatch UV entry";
                return false;
            }
            auto& entry = opts.patchUvByIndex[i];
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
        if (!r.readArray(opts.ringEdges, ringEdgeCount)) {
            err = "FastPatch ring edges exceed packet or heap capacity";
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
        reuse.oldKnotCount = oldKnotCnt;
        if (!r.readArray(reuse.dirtyEdges, dirtyEdgeCnt) || !r.readArray(reuse.dirtyCells, dirtyCellCnt) ||
            !r.readArray(reuse.oldEdgeSubdivs, oldEdgeCnt) || !r.readArray(reuse.oldEdgeVertOffset, oldEdgeCnt) ||
            !r.readArray(reuse.oldParameters, oldParamCnt) || !r.readArray(reuse.oldHardEdges, oldHardCnt) ||
            !r.readArray(reuse.incidenceStarts, incStartsCnt) || !r.readArray(reuse.incidenceCells, incCellsCnt)) {
            err = "FastPatch reuse data exceeds packet or heap capacity";
            return false;
        }
        opts.reuse = &reuse;
    }

    opts.available.host = r.heap.remaining;
    if (!opts.available.host) { err = "FastPatch input exhausts the available heap"; return false; }
    if (r.pos != r.len) {
        err = "Unexpected trailing bytes in FastPatch input";
        return false;
    }
    return true;
}

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_fast_patch_admit_v1(double n, uint32_t cells,
        uint32_t edges, uint32_t vertices, uint32_t uv, double bytes, double binding) {
    using namespace frame::patch_lod;
    Resources limits{.host = frame::ExpansionBudget::remainingBytes()};
    if (!validSubdivision(n) || !patchLimits(limits, bytes, binding)) return 0;
    return organicFits(static_cast<uint32_t>(n), cells, edges, vertices, uv != 0, limits);
}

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

// Live edits carry Float64 positions and handles, global endpoint IDs,
// optional sorted vertex IDs and aligned output rows in one allocation.
FRAME_WASM_EXPORT uint32_t frame_wasm_fast_patch_controls_v1(
    uint32_t* p, uint32_t words, uint32_t nv, uint32_t ne, uint32_t flags) {
    using namespace frame::fast_patch;
    static_assert(sizeof(ControlBounds) == 9 * sizeof(double) && sizeof(frame::Vec3d) == 3 * sizeof(double));
    static_assert(sizeof(frame::Vec4f) == 4 * sizeof(float) && alignof(frame::Vec4f) == alignof(uint32_t));
    const bool organic = flags & 1u, sparse = flags & 2u, fit = flags & 4u, morph = flags & 8u;
    const uint32_t angles = fit && !organic ? ne : 0;
    const uint64_t need = 18ull + (sparse ? 11ull : 10ull) * nv + (organic ? 38ull : 22ull) * ne + 2ull * angles;
    if (flags & ~15u || (sparse && (!nv || fit || morph)) || words < need ||
        morph != (words != need) || (words - need) % 8u ||
        !readableRange(p, words, sizeof(uint32_t), alignof(double))) return 0;
    auto* bounds = reinterpret_cast<ControlBounds*>(p);
    auto* positions = reinterpret_cast<frame::Vec3d*>(p + 18);
    auto* ends = p + 18 + 6 * nv + 12 * ne;
    const uint32_t ids = sparse ? nv : 0;
    const auto* angleRows = reinterpret_cast<const double*>(ends + 2 * ne);
    auto* output = ends + 2 * ne + ids + 2 * angles;
    if (morph) {
        // Each four-double pose header is followed by its relative control deltas.
        // Apply directly to the existing transient Float64 upload before rebasing.
        const size_t controls = nv + 2u * ne;
        const auto* cursor = reinterpret_cast<const double*>(output);
        output += words - need;
        const auto* end = reinterpret_cast<const double*>(output);
        while (cursor < end) {
            const double size = cursor[3];
            if (!(size >= 0 && size <= (end - cursor) / 4 - 1 && size == std::trunc(size))) return 0;
            const auto count = static_cast<size_t>(size);
            bool valid = true;
            if (!frame::morph_math::applyLinearSplinePose(cursor[0], cursor[1], cursor[2], count,
                [&](size_t j) -> frame::morph_math::SplineDelta {
                    const auto* row = cursor + 4 + j * 4;
                    const double id = row[0];
                    if (!(id >= 0 && id < controls && id == std::trunc(id))) {
                        valid = false;
                        return {};
                    }
                    return {positions + static_cast<size_t>(id), {row[1], row[2], row[3]}};
                }) || !valid) return 0;
            cursor += 4 + count * 4;
        }
        for (size_t i = 0; i < controls; ++i)
            if (!frame::morph_math::displayPoint(positions[i], 1.)) return 0;
    }
    const PatchControls input{{positions, nv}, {ends, 2 * ne}, {}, {positions + nv, 2 * ne},
                              {ends + 2 * ne, ids}, organic, {angleRows, angles}};
    auto* out = reinterpret_cast<frame::Vec4f*>(output);
    if (!packControls(input, {out, nv}, {out + nv, input.edgeRows()}, bounds, fit)) return 0;
    return bounds->shifted() ? 2u : 1u;
}

// Only touched rows cross the boundary. Read every row before reusing the
// caller's scratch for edge/vertex/cell lists and vec4 evaluation ranges.
// A larger result reports its exact length without overwriting the source.
FRAME_WASM_EXPORT uint32_t frame_wasm_fast_patch_jobs_v1(uint32_t* p, uint32_t words,
                                                        uint32_t capacity, uint32_t totalCells,
                                                        uint32_t storageWords) {
    using frame::fast_patch::IncidentJobs;
    if (!words || words > capacity || storageWords < 4 ||
        !readableRange(p, capacity, sizeof(uint32_t), alignof(uint32_t))) return 0;
    auto& jobs = IncidentJobs::begin();
    for (uint32_t k = 0; k < words;) {
        if (words - k < 4 || !jobs.addEdge(p[k], p[k+1], p[k+2])) return 0;
        const uint32_t n = p[k+3];
        k += 4;
        if (n > (words - k) / 5u) return 0;
        for (uint32_t j = 0; j < n; ++j, k += 5)
            if (p[k] >= totalCells || !jobs.addCell(p[k], p[k+1], p[k+2], p[k+3], p[k+4])) return 0;
    }
    if (!jobs.partial(totalCells)) return 0;
    const uint64_t ranges = jobs.rangeCount * 4;
    const uint64_t size = 4 + ranges + jobs.edges.size() + jobs.vertices.size() + jobs.cells.size();
    if (size > UINT32_MAX / sizeof(uint32_t) ||
        std::max<uint64_t>({ranges, jobs.edges.size(), jobs.cells.size()}) > storageWords - 4u) return 0;
    const auto required = static_cast<uint32_t>(size);
    if (required > capacity) return required;
    p[0] = static_cast<uint32_t>(jobs.edges.size());
    p[1] = static_cast<uint32_t>(jobs.vertices.size());
    p[2] = static_cast<uint32_t>(jobs.cells.size());
    p[3] = jobs.aliasCount;
    auto* q = std::copy(jobs.edges.begin(), jobs.edges.end(), p + 4);
    q = std::copy(jobs.vertices.begin(), jobs.vertices.end(), q);
    for (const auto& cell : jobs.cells) *q++ = cell.id;
    jobs.writeRanges(q);
    return required;
}

// P0, P3, both relative handles, angle and fixed subdivision count.
// A live CAD update batches rows and emits only their interior parameters.
// Display and authoring packets return five doubles per point. For multiple
// edges the packet starts with a point count per edge. Supplied knots occupy
// the start of each edge's own output span. A short packet returns the total
// required point count. Its contents must be discarded before retrying.
using DisplayControls = frame::spline_edit::SplineDisplayControls;

struct WasmSplineSampleRow : DisplayControls {
    static bool validCount(double n) { return n >= 0 && n <= UINT32_MAX && n == std::floor(n); }
    bool valid() const {
        if (!std::isfinite(angle) || !validCount(count)) return false;
        for (const auto& p : points)
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
        return true;
    }
};
// The browser owns sample objects. Hashes select candidates only. Every
// candidate, even one retained after eviction, must pass the same exact
// controls comparison as SplineDisplay::segment.
struct WasmDisplayMatch {
    WasmSplineSampleRow value;
    DisplayControls prior;
    double tag, count, kind;
};
FRAME_WASM_EXPORT uint32_t frame_wasm_spline_display_v1(WasmDisplayMatch* rows, uint32_t count, uint32_t kind,
                                                        uint32_t cache, uint32_t knots) {
    static_assert(sizeof(WasmDisplayMatch) == 31 * sizeof(double));
    if (!count || (kind != 1 && kind != 2 && kind != 4 && kind != 5) ||
        !readableRange(rows, count, sizeof(*rows), alignof(double))) return 0;
    const std::span requests{rows, count};
    for (const auto& row : requests)
        if (!WasmSplineSampleRow::validCount(row.count) || (kind != 1 && row.count != 0) ||
            !(cache ? row.value.valid() : WasmSplineSampleRow::validCount(row.value.count)) ||
            (kind == 2 ? row.value.count == 0 : kind > 2 && row.value.count != 0)) return 0;
    for (auto& row : requests) {
        const uint32_t n = uint32_t(row.value.count);
        const auto plan = frame::SplineDisplayPlan::resolve(kind == 1 ? n : 0, kind == 2 ? n : 0, uint32_t(row.count), knots);
        row.kind = plan.replay ? 3. : kind;
        row.count = plan.count;
        if (!cache) continue;
        if (row.tag != 0 && row.value == row.prior) { row.tag = 0; continue; }
        uint64_t hash = 0x9e3779b97f4a7c15ULL ^ kind;
        for (const auto word : std::bit_cast<std::array<uint64_t, 14>>(row.value))
            hash = std::rotl(hash ^ word, 17) * 0x9e3779b185ebca87ULL;
        row.tag = double((hash >> 12) + 1);
    }
    return 1;
}
FRAME_WASM_EXPORT uint32_t frame_wasm_spline_samples_v1(const WasmSplineSampleRow* controls, uint32_t rows,
                                                        uint32_t kind, double* output, uint32_t capacity) {
    using namespace frame::fast_patch;
    static_assert(sizeof(EdgeArcSample) == 5 * sizeof(double) && sizeof(WasmSplineSampleRow) == 14 * sizeof(double));
    if (!rows || kind > 5 ||
        !readableRange(controls, rows, sizeof(*controls), alignof(double)) ||
        !readableRange(output, capacity, sizeof(double), alignof(double))) return 0;
    const uint64_t input = reinterpret_cast<uintptr_t>(controls), out = reinterpret_cast<uintptr_t>(output);
    if (out < input + sizeof(*controls) * rows && input < out + sizeof(double) * capacity) return 0;
    frame::spline_sampling::AdaptiveBatch batch;
    std::vector<double> scratch;
    if (!kind) {
        uint32_t written = 0;
        for (uint32_t i = 0; i < rows; ++i) {
            const auto& row = controls[i];
            if (!row.valid() || row.count < 2 || row.count - 1 > capacity - written) return 0;
            const auto count = static_cast<uint32_t>(row.count);
            const auto& pts = row.points;
            const auto knots = cadEdgeKnots(pts[0], pts[1], pts[2], pts[3], row.angle, count, scratch, batch);
            std::copy_n(knots.data() + 1, count - 1, output + written);
            written += count - 1;
        }
        return written;
    }
    constexpr uint32_t stride = 5;
    const uint32_t prefix = rows > 1 ? rows : 0;
    const uint32_t room = capacity >= prefix ? (capacity - prefix) / stride : 0;
    const bool replay = kind == 3 || kind == 4;
    uint64_t fixed = 0;
    for (uint32_t r = 0; r < rows; ++r) {
        const auto& row = controls[r];
        if (!row.valid() || (kind == 5 ? row.count != 0 : kind >= 2 && row.count == 0)) return 0;
        if (row.count) fixed += static_cast<uint64_t>(row.count) + 1;
    }
    if (fixed > UINT32_MAX) return 0;
    if (replay) {
        if (fixed > room) return static_cast<uint32_t>(fixed);
        const double* t = output + prefix;
        for (uint32_t r = 0; r < rows; ++r) {
            const auto n = static_cast<uint32_t>(controls[r].count);
            if (t[0] != 0.0 || t[n] != 1.0) return 0;
            for (uint32_t i = 1; i <= n; ++i) if (!(t[i] > t[i - 1])) return 0;
            t += stride * (n + 1);
        }
    }
    std::vector<frame::spline_sampling::SampledCubicPoint> authored;
    std::vector<EdgeArcSample> organic;
    uint32_t total = 0;
    for (uint32_t r = 0; r < rows; ++r) {
        const auto& row = controls[r];
        const auto count = static_cast<uint32_t>(row.count);
        const auto& pts = row.points;
        std::span<const double> knots;
        size_t n = static_cast<size_t>(count) + 1;
        if (kind == 5) {
            if (!frame::spline_sampling::sampleCubicSegment(pts[0], pts[1], pts[2], pts[3], row.angle, authored)) return 0;
            n = authored.size();
        } else if (kind == 1 && (!count || static_cast<uint64_t>(total) + n <= room)) {
            knots = cadEdgeKnots(pts[0], pts[1], pts[2], pts[3], row.angle, count, scratch, batch);
            n = knots.size();
        }
        if (n > UINT32_MAX - total) return 0;
        if (total + n <= room) {
            if (prefix) output[r] = static_cast<double>(n);
            double* dst = output + prefix + stride * total;
            if (kind == 5) {
                for (const auto& s : authored) {
                    *dst++ = s.t;
                    *dst++ = s.flags;
                    *dst++ = s.position.x;
                    *dst++ = s.position.y;
                    *dst++ = s.position.z;
                }
            } else if (kind == 2) {
                organicEdgeSamples(pts[0], pts[1], pts[2], pts[3], count, organic);
                std::memcpy(dst, organic.data(), n * sizeof(EdgeArcSample));
            } else {
                if (replay) knots = {dst, n};
                // A replay expands in place, so consume its knots in reverse.
                const CadEdgeSampler curve{pts[0], pts[1], pts[2], pts[3]};
                for (size_t i = n; i--;) {
                    const auto sample = curve.sample(knots[i], kind == 4);
                    std::memcpy(dst + stride * i, &sample, sizeof(sample));
                }
            }
        }
        total += static_cast<uint32_t>(n);
    }
    return total;
}

// Build in a transient packet. Projected queries retain only unresolved
// source lines and transfer their next contiguous candidate windows.
FRAME_WASM_EXPORT uint32_t frame_wasm_spline_wire_v1(uint32_t* words, uint32_t count, uint32_t slots, uint32_t phase,
                                                     uint32_t* cells, uint32_t width) {
    using frame::spline_edit::SplineWireProbe;
    if (slots < 2 || !std::has_single_bit(slots)) return 0;
    const auto mask = slots - 1;
    if (phase == 3) {
        // [line count, span references, line ranges, slots] compacts in place.
        if (!readableRange(words, 1, 4, 4)) return 0;
        const uint32_t lines = words[0];
        if (!readableRange(words, 1ull + 2ull*count + 2ull*width + lines, 4, 4)) return 0;
        const auto* refs = words + 1;
        const auto* ranges = refs + 2*count;
        return SplineWireProbe::linkPatch({words, count+1}, {refs, 2*count}, {ranges, 2*width},
                                          {ranges + 2*width, lines}, mask);
    }
    if (!count) return 0;
    if (!phase) {
        if (count > slots / 2 ||
            !readableRange(words, uint64_t(count) * 6 + uint64_t(slots) * 8, 4, 4)) return 0;
        auto* table = words + count * 6;
        std::fill_n(table, slots * 8, 0u);
        for (uint32_t i = 0; i < count; ++i) {
            SplineWireProbe request;
            std::copy_n(words + i * 6, 6, request.words.begin());
            request.start(mask, nullptr);
            while (request.first)
                if (!request.visit(std::span<uint32_t, 8>(table + request.slot * 8, 8), mask, true)) return 0;
            words[i] = request.slot;
        }
    } else if (phase == 1) {
        if (!readableRange(words, 32 + uint64_t(count) * 8, 4, 8)) return 0;
        frame::Mat4d matrix;
        std::memcpy(matrix.m, words, sizeof(matrix.m));
        auto* requests = reinterpret_cast<SplineWireProbe*>(words + 32);
        for (auto& q : std::span{requests, count}) q.start(mask, &matrix);
    } else {
        static_assert(sizeof(SplineWireProbe) == 32);
        if (phase != 2 || !width || width > slots ||
            !readableRange(words, count, 32, 4) ||
            !readableRange(cells, uint64_t(count) * width, 32, 4)) return 0;
        const uint64_t a = reinterpret_cast<uintptr_t>(words), b = reinterpret_cast<uintptr_t>(cells);
        if (a < b + uint64_t(count) * width * 32 && b < a + uint64_t(count) * 32) return 0;
        for (auto& q : std::span{reinterpret_cast<SplineWireProbe*>(words), count}) {
            if (q.slot >= slots || !q.first || q.first > slots) return 0;
            for (uint32_t k = 0; k < width && q.first; ++k)
                if (!q.visit(std::span<uint32_t, 8>(cells + k * 8, 8), mask, false)) return 0;
            cells += width * 8;
        }
    }
    return 1;
}

static uint32_t compilePatchPlan(const frame::fast_patch::FastPatchCageInput& cage,
                                 frame::fast_patch::FastPatchCompileOptions& opts,
                                 double bytes, double binding, bool controls) {
    std::string err;
    if (!patchLimits(opts.available, bytes, binding)) {
        setLastError("Invalid FastPatch device limits");
        return 0u;
    }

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
              (!res.parameters.empty() ? 8u : 0u) |
              (res.refinedBoundary ? 32u : 0u);
    h.vertexCount = res.vertexCount;
    h.boundaryVertCount = res.boundaryVertCount;
    h.triangleCount = res.triangleCount;
    h.aliasCount = res.aliasCount;
    h.gpuCellCount = res.gpuCellCount;
    h.uniqueEdges = res.uniqueEdges;
    h.knotCount = res.knotCount;
    h.baseEdgeCount = res.baseEdgeCount;
    h.virtualEdgeCount = static_cast<uint32_t>(res.edgeEndpoints.size() / 2u) - res.baseEdgeCount;
    h.fillCount = static_cast<uint32_t>(res.faceRanges.size() / 2u);
    h.patchHardEdgesLen = static_cast<uint32_t>(res.patchHardEdges.size());
    h.cellDefsLen = static_cast<uint32_t>(res.cellDefs.size());
    h.aliasTasksLen = static_cast<uint32_t>(res.aliasTasks.size());
    h.wireMasksLen = static_cast<uint32_t>(res.wireMasks.size());
    h.lineStreamLen = static_cast<uint32_t>(res.lineStream.size());
    h.incStartsLen = static_cast<uint32_t>(res.incidenceStarts.size());
    h.incCellsLen = static_cast<uint32_t>(res.incidenceCells.size());
    h.jobOffsetsLen = static_cast<uint32_t>(res.jobOffsets.size());
    h.uvLen = static_cast<uint32_t>(res.uv.size());
    h.paramsLen = static_cast<uint32_t>(res.parameters.size());
    if (controls) {
        const frame::fast_patch::PatchControls in{cage.vertices, res.edgeEndpoints, cage.edges, {}, {}, h.mode != 0};
        const uint64_t rows = uint64_t{cage.vertices.size()} + in.edgeRows();
        if (rows > slot->controls.max_size() || rows * sizeof(frame::Vec4f) > frame::ExpansionBudget::remainingBytes()) {
            setLastError("FastPatch controls exceed available memory");
            return 0u;
        }
        slot->controls.resize(static_cast<size_t>(rows));
        frame::fast_patch::ControlBounds bounds{};
        std::span packed{slot->controls};
        const size_t v = cage.vertices.size();
        bounds.origin = frame::fast_patch::controlOrigin(cage, !h.mode);
        if (!frame::fast_patch::packControls(in, packed.first(v), packed.subspan(v), &bounds)) {
            setLastError("Invalid FastPatch controls");
            return 0u;
        }
        if (bounds.shifted()) h.flags |= 16u;
        std::memcpy(h.controlBounds, &bounds, sizeof(bounds));
        h.controlsPtr = ptrToU32(packed.data());
    }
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
    h.lineStreamPtr = res.lineStream.empty() ? 0u : ptrToU32(res.lineStream.data());
    h.cageSubEdgesPtr = res.cageSubEdges.empty() ? 0u : ptrToU32(res.cageSubEdges.data());
    h.faceRangesPtr = res.faceRanges.empty() ? 0u : ptrToU32(res.faceRanges.data());
    h.cellRangesPtr = res.cellRanges.empty() ? 0u : ptrToU32(res.cellRanges.data());
    h.incStartsPtr = res.incidenceStarts.empty() ? 0u : ptrToU32(res.incidenceStarts.data());
    h.incCellsPtr = res.incidenceCells.empty() ? 0u : ptrToU32(res.incidenceCells.data());
    h.jobOffsetsPtr = res.jobOffsets.empty() ? 0u : ptrToU32(res.jobOffsets.data());
    h.uvPtr = res.uv.empty() ? 0u : ptrToU32(res.uv.data());
    h.paramsPtr = res.parameters.empty() ? 0u : ptrToU32(res.parameters.data());
    h.cellCodesPtr = res.cellCodes.empty() ? 0u : ptrToU32(res.cellCodes.data());
    h.lodScale = res.lodScale;
    h.avgPatchSize = res.avgPatchSize;

    for (;;) {
        const uint32_t handle = gNextAccelHandle++;
        if (handle && gFastPatchPlans.try_emplace(handle, std::move(slot)).second) return handle;
    }
}

FRAME_WASM_EXPORT uint32_t frame_wasm_fast_patch_compile(const uint8_t* inputPtr, uint32_t inputLen,
        double bytes, double binding, uint32_t controls) {
    setLastError("");
    frame::fast_patch::FastPatchCageInput cage;
    frame::fast_patch::FastPatchCompileOptions opts;
    frame::fast_patch::FastPatchReuseInput reuse;
    std::string err;
    if (!parseFastPatchInput(inputPtr, inputLen, cage, opts, reuse, err)) {
        setLastError(err);
        return 0u;
    }
    return compilePatchPlan(cage, opts, bytes, binding, controls != 0);
}

FRAME_WASM_EXPORT const WasmFastPatchPlanHeader* frame_wasm_fast_patch_plan_header(uint32_t handle) {
    auto it = gFastPatchPlans.find(handle);
    return it != gFastPatchPlans.end() ? &it->second->header : nullptr;
}

FRAME_WASM_EXPORT void frame_wasm_fast_patch_plan_free(uint32_t handle) {
    gFastPatchPlans.erase(handle);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_fast_patch_hard_edges_v2(
    const uint8_t* inputPtr, uint32_t inputLen,
    const uint32_t* edgeEndpointsPtr) {
    setLastError("");
    frame::fast_patch::FastPatchCageInput cage;
    frame::fast_patch::FastPatchCompileOptions opts;
    frame::fast_patch::FastPatchReuseInput reuse;
    std::string err;
    if (!parseFastPatchInput(inputPtr, inputLen, cage, opts, reuse, err)) {
        setLastError(err);
        return 0u;
    }
    // FPP1 owns each input row through the synchronous computation. WASM
    // memory growth may replace JS views, but the linear addresses stay valid.
    const size_t count = cage.edges.size();
    if (reuse.oldEdgeSubdivs.size() != count || reuse.oldEdgeVertOffset.size() != count ||
        (count && !readableStrideRange(edgeEndpointsPtr, count, 2u, sizeof(uint32_t), alignof(uint32_t)))) {
        setLastError("Invalid FastPatch hard-edge buffers");
        return 0u;
    }
    for (size_t i = 0; i < count; ++i) {
        const uint32_t n = reuse.oldEdgeSubdivs[i];
        const uint64_t knots = uint64_t{n} + 1;
        if (!n || n - 1 > UINT32_MAX - reuse.oldEdgeVertOffset[i] ||
            (reuse.oldParameters.empty() && n > 1 &&
             (knots > reuse.oldParameters.max_size() || knots * sizeof(double) > opts.available.host))) {
            setLastError("Invalid FastPatch subdivision row");
            return 0u;
        }
    }
    // Keep vertex IDs in the settled mesh's address space. The local
    // parameter rows are packed in this call's (possibly sparse) edge order.
    std::vector<uint32_t> starts;
    if (!reuse.oldParameters.empty()) {
        if (count > opts.available.host / sizeof(uint32_t) || count > starts.max_size()) {
            setLastError("FastPatch parameter offsets exceed available memory");
            return 0u;
        }
        starts.resize(count);
        size_t pos = 0;
        for (size_t i = 0; i < count; ++i) {
            const uint32_t n = reuse.oldEdgeSubdivs[i];
            if (n - 1 > reuse.oldParameters.size() - pos) {
                setLastError("Truncated FastPatch parameter row");
                return 0u;
            }
            starts[i] = static_cast<uint32_t>(pos);
            double prev = 0.;
            for (uint32_t k = 1; k < n; ++k) {
                const double t = reuse.oldParameters[pos++];
                if (!(t >= prev && t <= 1.)) {
                    setLastError("Invalid FastPatch parameter");
                    return 0u;
                }
                prev = t;
            }
        }
        if (pos != reuse.oldParameters.size()) {
            setLastError("Trailing FastPatch parameters");
            return 0u;
        }
    }
    std::vector<uint32_t> pairs;
    bool unchanged = false;
    if (!frame::fast_patch::computeFastPatchHardEdges(
            cage, reuse.oldEdgeSubdivs.data(), static_cast<uint32_t>(count),
            edgeEndpointsPtr, reuse.oldEdgeVertOffset.data(),
            reuse.dirtyCells.empty() ? nullptr : &reuse, pairs, &err,
            reuse.oldParameters, &unchanged, starts)) {
        setLastError(err.empty() ? "FastPatch hard-edge computation failed" : err);
        return 0u;
    }
    // A missing row retains the previously published partition. A row with
    // zero words explicitly clears it when the last sharp seam is smoothed.
    if (unchanged) return storeBytesResult({});
    const auto words = static_cast<uint32_t>(pairs.size());
    std::vector<uint8_t> out((pairs.size() + 1) * sizeof(uint32_t));
    std::memcpy(out.data(), &words, sizeof(words));
    if (words) std::memcpy(out.data() + sizeof(words), pairs.data(), pairs.size() * sizeof(uint32_t));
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
    if (!frame::fast_patch::computeFastPatchSubdivKeyData(cage, opts.hasPatchUv, keyData, &err, opts.reuse)) {
        setLastError(err.empty() ? "FastPatch subdiv key computation failed" : err);
        return 0u;
    }
    const size_t eBytes = keyData.edgeSubdivs.size() * sizeof(uint32_t);
    const size_t cBytes = keyData.cellCodes.size();
    // Warm updates append the previous layout's worth of exact knots and fresh crease pairs.
    const size_t pBytes = keyData.parameters.size() * sizeof(double);
    const size_t hBytes = keyData.patchHardEdges.size() * sizeof(uint32_t);
    const size_t pOffset = pBytes ? (eBytes + cBytes + 7u) & ~size_t{7u} : eBytes + cBytes;
    // This complete snapshot already owns the exact per-edge angles.
    const auto origin = frame::fast_patch::controlOrigin(cage);
    static_assert(sizeof(origin) == 3 * sizeof(double));
    std::vector<uint8_t> out(sizeof(origin) + pOffset + pBytes + hBytes);
    std::memcpy(out.data(), &origin, sizeof(origin));
    auto* rows = out.data() + sizeof(origin);
    if (eBytes) std::memcpy(rows, keyData.edgeSubdivs.data(), eBytes);
    if (cBytes) std::memcpy(rows + eBytes, keyData.cellCodes.data(), cBytes);
    if (pBytes) std::memcpy(rows + pOffset, keyData.parameters.data(), pBytes);
    if (hBytes) std::memcpy(rows + pOffset + pBytes, keyData.patchHardEdges.data(), hBytes);
    return storeBytesResult(std::move(out));
}

// =============================================================================
// 8. UV statistics
// =============================================================================

static uint32_t uvStatsResult(std::span<const frame::Vec2f> triangles,
    std::span<const std::span<const frame::Vec2d>> loops, uint64_t available) {
    frame::uv_tools::LoopStats s;
    if (available < 9 * sizeof(double) || !frame::uv_tools::measureUv(s, triangles, loops, available)) {
        setLastError("Invalid UV coordinates or insufficient memory for statistics");
        return 0;
    }
    const double values[] = {double(s.islands != 0), s.min.x, s.min.y, s.max.x, s.max.y, s.area,
                             double(s.flipped), double(s.outside), double(s.islands)};
    std::vector<uint8_t> out(sizeof(values));
    std::memcpy(out.data(), values, sizeof(values));
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_uv_stats(const frame::Vec2f* points, uint32_t triCount) {
    setLastError("");
    if (!readableStrideRange(points, uint64_t(triCount), 3u, sizeof(*points), alignof(frame::Vec2f))) {
        setLastError("Invalid UV stats buffer");
        return 0;
    }
    return uvStatsResult({points, size_t(triCount) * 3}, {}, frame::ExpansionBudget::remainingBytes());
}

FRAME_WASM_EXPORT uint32_t frame_wasm_uv_cell_stats(const frame::Vec2d* points, uint32_t n,
    const uint32_t* counts, uint32_t cellCount) {
    setLastError("");
    if (!readableRange(points, n, sizeof(*points), alignof(frame::Vec2d)) ||
        !readableRange(counts, cellCount, sizeof(*counts), alignof(uint32_t))) {
        setLastError("Invalid UV cell statistics buffers");
        return 0;
    }
    size_t at = 0, used = 0;
    for (size_t i = 0; i < cellCount; ++i) {
        if (!counts[i]) continue;
        if (counts[i] < 2 || counts[i] > n - at) { setLastError("Invalid UV cell size"); return 0; }
        at += counts[i];
        ++used;
    }
    if (at != n) { setLastError("Invalid UV cell count"); return 0; }
    frame::ExpansionBudget heap{frame::ExpansionBudget::remainingBytes()};
    std::vector<std::span<const frame::Vec2d>> loops;
    if (used > loops.max_size() || !heap.take(uint64_t(used) * sizeof(loops.front()))) {
        setLastError("Insufficient memory for UV cells");
        return 0;
    }
    loops.reserve(used);
    at = 0;
    for (size_t i = 0; i < cellCount; ++i) if (counts[i]) {
        loops.emplace_back(points + at, counts[i]);
        at += counts[i];
    }
    return uvStatsResult({}, loops, heap.remaining);
}

// Modes 0 and 1 return three doubles. Part and cage tints also return the
// selected triplet, followed by two RGB8 words for the segment batches.
FRAME_WASM_EXPORT int32_t frame_wasm_color(uint32_t mode, double a, double b, double c,
                                            double* out, uint32_t keyLength) {
    using namespace frame;
    using namespace frame::color;
    constexpr size_t tintBytes = 6 * sizeof(double) + 2 * sizeof(u32);
    if (mode > 3 || (mode != 2 && keyLength) ||
        !readableRange(out, tintBytes + uint64_t(keyLength) * sizeof(u16), 1, alignof(double))) return 0;
    Vec3d value;
    if (mode == 0) value = frameHslToSrgb(a, b, c);
    else if (mode == 1) value = frameSrgbToHsl(a, b, c);
    else if (mode == 2) {
        const auto* key = reinterpret_cast<const u16*>(reinterpret_cast<const u8*>(out) + tintBytes);
        u32 seed = 2166136261u;
        for (u32 i = 0; i < keyLength; ++i) seed = (seed ^ key[i]) * 16777619u;
        value = framePartTint({a, b, c}, seed);
    } else value = kFrameSurfaceCageColor;
    out[0] = value.x;
    out[1] = value.y;
    out[2] = value.z;
    if (mode >= 2) {
        const auto selected = frameSelectedLineTint(value);
        out[3] = selected.x;
        out[4] = selected.y;
        out[5] = selected.z;
        const auto pack = [](Vec3d v) {
            return packRgba8(static_cast<u8>(v.x * 255. + .5), static_cast<u8>(v.y * 255. + .5),
                             static_cast<u8>(v.z * 255. + .5), 0);
        };
        const u32 packed[]{pack(value), pack(selected)};
        std::memcpy(out + 6, packed, sizeof(packed));
    }
    return 1;
}

// Compact authored parameters and layer IDs in place. Solid uses the 28-word
// layout with an empty first record. PT uses 32 words and a shaded default.
FRAME_WASM_EXPORT int32_t frame_wasm_material_profiles(uint8_t* data, uint32_t count, uint32_t path) {
    struct Source { frame::material_aliases::Params values; uint32_t layers[frame::kMapSlotCount]; };
    static_assert(sizeof(Source) == 192);
    const size_t stride = path ? 128 : 112;
    if (path > 1 || !readableRange(data, stride + uint64_t(count) * (sizeof(Source) + path), 1, alignof(Source))) return -1;
    const uint8_t* maps = data + stride + count * sizeof(Source);
    if (!path) std::memset(data, 0, stride);
    frame::MaterialRecord record;
    int32_t combined = 0;
    for (uint32_t i = path ? 0 : 1; i <= count; ++i) {
        Source row{};
        if (i) {
            std::memcpy(&row, data + stride + (i - 1) * sizeof(Source), sizeof(Source));
            if (!record.applyParamsArray(row.values)) return -1;
        }
        const auto m = frame::GpuMaterial::from(record);
        const auto& c = m.baseColorAndEmissive;
        const auto& s = m.surfaceParams;
        const auto& a = m.alphaNormalParams;
        const auto& o = m.opticalParams;
        float out[32]{c.x,c.y,c.z,c.w, s.x,s.y,s.z,s.w,
                      0,0,0,0,0,0,0,0, 0,0,0,0, o.w,a.x,a.y,a.z,a.w,o.z,o.x,o.y};
        for (int k = 0; k < 8; ++k) out[8 + k] = static_cast<float>(row.layers[k]);
        for (int k = 0; k < 4; ++k) out[16 + k] = static_cast<float>(m.channels[k]);
        if (path) {
            const auto links = i ? maps[i - 1] : 0;
            const bool alpha = (links & 1) || (record.alphaMode != 1 && (links & 2));
            const bool mask = record.alphaMode == 2;
            uint32_t flags = mask && (record.opac > 0 || alpha) ? 1u : alpha ? 2u : 0u;
            if (!mask && record.opac > 0) flags |= 4;
            if (std::ranges::any_of(row.layers, [](auto x){return x != 0;})) flags |= 8;
            if (record.emm > 0 || (links & 4)) flags |= 16;
            if ((links & 8) && record.opacityChannel == 3) flags |= 32;
            combined |= flags;
            out[6] = static_cast<float>(record.opac / 100.);
            out[20] = a.x; out[21] = a.y; out[22] = o.w; out[25] = 0; out[28] = o.z;
            out[29] = std::bit_cast<float>(flags);
        }
        std::memcpy(data + i * stride, out, stride);
    }
    return combined;
}

FRAME_WASM_EXPORT int32_t frame_wasm_glb_pixels(uint8_t* data, uint32_t pixels, uint32_t op, uint32_t lanes) {
    if (!readableRange(data, pixels, 8, 1)) return -1;
    for (uint32_t i = 0; i < pixels; ++i)
        frame::gltf_channels::write(data + 4 * i, data + 4 * (pixels + i), op, lanes);
    return 0;
}

// One borrowed slot vector is updated in authored order. The mask is a
// word-aligned slice of a GPU readback; a truncated tail leaves slots intact.
FRAME_WASM_EXPORT int32_t frame_wasm_overlay_faces(uint32_t* data, uint32_t count, uint32_t first,
                                                   uint32_t words, uint32_t value) {
    if (!count) return 0;
    if (first >= 32 || !readableRange(data, uint64_t(count) + words, 4, 4)) return -1;
    frame::patch_mask::overlay(std::span<const uint32_t>(data + count, words), first,
                               std::span<uint32_t>(data, count), value);
    return 0;
}

// Range rows [first,count,id] and Boolean per-face IDs share first-use
// grouping. Reuse the ID field as a reverse link, with one temporary mask for
// the entire batch. Groups after the input are [id, lastRow + 1, rowCount].
FRAME_WASM_EXPORT int32_t frame_wasm_material_masks(uint32_t* data, uint32_t rows, uint32_t faces,
                                                    uint32_t base, uint32_t registry, uint32_t cursor) {
    using namespace frame;
    const auto words = (u64(faces) + 31) / 32;
    const auto stride = registry ? 1u : 3u;
    const auto groups = registry ? std::min(rows, registry) : rows;
    const auto size = u64(rows) * stride + u64(groups) * 3 + words;
    if (!rows || !faces || (registry && rows != faces) || !readableRange(data, size, 4, 4)) return -1;
    auto* table = data + rows * stride;
    if (cursor == kInvalidU32) {
        std::unordered_map<u32, u32> used;
        for (u32 i = 0; i < rows; ++i) {
            auto* item = data + stride * i;
            const u32 id = item[stride - 1];
            if (id == kInvalidU32 || id == base || (registry ? id >= registry : !item[1])) continue;
            if (!registry && u64(item[0]) + item[1] > faces) return -1;
            const auto [it, added] = used.try_emplace(id, static_cast<u32>(used.size()));
            auto* group = table + 3 * it->second;
            if (added) { group[0] = id; group[1] = group[2] = 0; }
            item[stride - 1] = group[1];
            group[1] = i + 1;
            ++group[2];
        }
        return static_cast<int32_t>(used.size());
    }
    if (cursor >= groups) return -1;
    auto mask = std::span<u8>(reinterpret_cast<u8*>(table + 3 * groups), size_t(words) * 4);
    std::ranges::fill(mask, u8{});
    const auto* group = table + 3 * cursor;
    u32 row = group[1];
    for (u32 i = 0; i < group[2]; ++i) {
        if (!row || row > rows) return -1;
        const auto* item = data + (row - 1) * stride;
        if (registry) patch_mask::visit<true>({row - 1, 1}, mask);
        else {
            if (u64(item[0]) + item[1] > faces) return -1;
            patch_mask::visit<true>({item[0], item[1]}, mask);
        }
        const auto prev = item[stride - 1];
        if (prev >= row) return -1;
        row = prev;
    }
    return row ? -1 : 0;
}

FRAME_WASM_EXPORT int32_t frame_wasm_patch_mask(const frame::patch_mask::Range* layout, uint32_t length,
    uint8_t* bits, uint32_t bytes, uint32_t* cells, uint32_t count, uint32_t capture) {
    if (!readableRange(layout, length, sizeof(*layout), alignof(frame::patch_mask::Range)) ||
        !readableRange(bits, bytes, 1) || !readableRange(cells, count, 4, alignof(uint32_t))) return -1;
    if (!capture) return frame::patch_mask::paint({layout, length}, {cells, count}, {bits, bytes}) ? 0 : -1;
    std::vector<uint32_t> selected;
    if (!frame::patch_mask::capture({layout, length}, {bits, bytes}, selected)) return 0;
    if (selected.size() > count) return -1;
    std::copy(selected.begin(), selected.end(), cells);
    return static_cast<int32_t>(selected.size());
}

FRAME_WASM_EXPORT uint32_t frame_wasm_uv_template(
    const frame::Vec2f* points, uint32_t pointCount, const uint32_t* counts, uint32_t cellCount,
    uint32_t width, uint32_t height, uint32_t background, uint32_t ink, double lineWidth, uint32_t flags,
    const uint8_t* texture, uint32_t textureWidth, uint32_t textureHeight) {
    setLastError("");
    const uint64_t texels = uint64_t(textureWidth) * textureHeight;
    if ((flags & ~7u) || (!(flags & 4u) && cellCount) || (!textureWidth != !textureHeight) ||
        !readableRange(points, pointCount, sizeof(*points), alignof(frame::Vec2f)) ||
        !readableRange(counts, cellCount, sizeof(*counts), alignof(uint32_t)) ||
        !readableRange(texture, texels, 4)) {
        setLastError("Invalid UV template buffers");
        return 0;
    }
    frame::uv_tools::UvTemplate layout{width, height, background, ink, lineWidth,
        bool(flags & 1), bool(flags & 2), bool(flags & 4), {points, pointCount}, {}, {counts, cellCount},
        {texture, static_cast<size_t>(texels * 4)}, textureWidth, textureHeight};
    const uint64_t available = frame::ExpansionBudget::available();
    const uint64_t used = uint64_t(pointCount) * sizeof(*points) + uint64_t(cellCount) * sizeof(*counts) + texels * 4;
    std::vector<uint8_t> png;
    uint32_t elements;
    if (used >= available || !frame::uv_tools::renderUvTemplate(layout, png, elements, available - used)) {
        setLastError("Invalid UV layout or insufficient memory for template");
        return 0;
    }
    return storeBytesResult(std::move(png));
}

// =============================================================================
// 9. Polygon file readers
// =============================================================================

FRAME_WASM_EXPORT bool frame_wasm_write_stl(const frame::Mat4d* world, const frame::Vec3f* points,
                                              uint32_t count, uint8_t* out) {
    if (!count || !readableRange(world, 1, sizeof(frame::Mat4d), alignof(frame::Mat4d)) ||
        !readableRange(points, count, 3*sizeof(frame::Vec3f), alignof(frame::Vec3f)) || !readableRange(out, count, 50)) return false;
    return frame::io::writeStlTriangles({points, size_t(count)*3}, {}, *world, 1.0, {out, size_t(count)*50});
}

// =============================================================================
// Shared C++23 Adaptive Spline Sampling & Organic Edge Density Exports
// =============================================================================

// A common list of parameters followed by absolute control quads. The
// output positions follow in span-major order in the same scratch packet.
FRAME_WASM_EXPORT uint32_t frame_wasm_spline_points_v1(double* row, uint32_t spans, uint32_t n) {
    if (!spans || !n) return 0;
    const uint64_t input = n + 12ull * spans, count = static_cast<uint64_t>(n) * spans;
    if (count > UINT32_MAX || !readableRange(row, input + 3 * count, sizeof(double), alignof(double))) return 0;
    for (size_t i = 0; i < input; ++i) if (!std::isfinite(row[i])) return 0;
    const auto* cp = reinterpret_cast<const frame::Vec3d*>(row + n);
    auto* output = reinterpret_cast<frame::Vec3d*>(row + input);
    for (uint32_t i = 0; i < spans; ++i, cp += 4)
        for (uint32_t j = 0; j < n; ++j) *output++ = frame::spline_sampling::cubicPoint(cp, row[j]);
    return 1;
}

// A, B, relative handles, projection, projected display points, then the
// matching cubic parameters. Return a refined hit over all candidate chords.
FRAME_WASM_EXPORT uint32_t frame_wasm_spline_pick_v1(double* row, uint32_t count,
        double x, double y, double distance, double depth) {
    using namespace frame;
    if (count < 2 || !readableRange(row, 32ull + 4ull * count, sizeof(double), alignof(double))) return 0;
    const auto* pts = reinterpret_cast<const Vec3d*>(row);
    const Vec3d cp[4] = {pts[0], pts[0] + pts[2], pts[1] + pts[3], pts[1]};
    spline_line_cut::Projection camera;
    std::copy_n(row + 12, 16, camera.frame.begin());
    camera.cx = row[28]; camera.cy = row[29]; camera.pixels = row[30]; camera.ortho = row[31] != 0.;
    const auto project = [&](Vec3d p) {
        const auto q = spline_line_cut::projectPoint(camera, p);
        return q.depth > 0. ? Vec3d{q.x / q.w, q.y / q.w, q.depth} : Vec3d{};
    };
    const bool uniform = count > 2 && std::all_of(row + 6, row + 12, [](double v) { return v == 0.; });
    const double* screen = row + 32;
    const double* knots = screen + 3 * count;
    const auto parameter = [&](double t) {
        // A hard line is displayed at uniform distances but split with its
        // authored coincident endpoint handles. Invert 3t^2 - 2t^3.
        return uniform ? 0.5 - std::sin(std::asin(1. - 2. * t) / 3.) : t;
    };
    bool found = false;
    const Vec2d cursor{x,y};
    for (uint32_t i = 1; i < count; ++i, screen += 3) {
        if (!(spline_sampling::chordDistanceSquared(cursor, {screen[0], screen[1]},
                                                   {screen[3], screen[4]}) <= 12. * 12.)) continue;
        const auto q = spline_sampling::refineCubic(cp, cursor, parameter(knots[i - 1]), parameter(knots[i]), project);
        if (!(q.screen.z > 0. && (q.distance < distance - 1e-3 ||
              (std::abs(q.distance - distance) <= 1e-3 && q.screen.z < depth)))) continue;
        found = true;
        row[0] = q.t; row[1] = distance = q.distance;
        row[2] = q.point.x; row[3] = q.point.y; row[4] = q.point.z;
        row[5] = q.screen.x; row[6] = q.screen.y; row[7] = depth = q.screen.z;
    }
    return found;
}

// A, ha, hb, B in millimetres. The next ten words hold the counter,
// sequence site and four output key slots. Vertex ordinals are local to
// this edit (0/1 endpoints, 2 another vertex, 3 the new midpoint).
FRAME_WASM_EXPORT uint32_t frame_wasm_spline_insert_v1(double* row, double parameter,
        uint32_t flags, uint32_t words, uint32_t occupied) {
    using namespace frame::spline_authoring;
    using frame::kInvalidU32;
    using frame::u32;
    if (flags > 2 || words < 10 || words > UINT32_MAX / 4u - 32u ||
        !readableRange(row, 32u + words, sizeof(u32), alignof(double))) return 0;
    auto* data = reinterpret_cast<u32*>(row + 16);
    ControlInsert edit{};
    edit.next = data[0];
    if (occupied) {
        // A stale counter can collide with a browser dictionary entry.
        // Keep the computed controls and retry only the affected key suffix.
        std::copy_n(data + 6, edit.keys.size(), edit.keys.begin());
        if (!edit.retryKey(occupied - 1)) return 0;
    } else if (flags == 2) {
        if ((words - 10) % 2) return 0;
        if (data[5] > 1) return 0;
        edit.link = {0, data[5]};
        for (u32 i = 10; i < words; i += 2) edit.link.observe(data[i], data[i + 1]);
        if (!edit.reserveKeys()) return 0;
    } else {
        if ((words - 10) % 3) return 0;
        const auto get = [&](u32 i) { return frame::Vec3d{row[i], row[i + 1], row[i + 2]}; };
        u32 left = 1, right = 0;
        frame::Vec3d ha = get(3), hb = get(6), ra{}, rb{};
        const SplitSite site{data[1], data[2], data[3], data[4], data[5]};
        if (!edit.split({left, ha, hb}, {right, ra, rb}, get(0), get(9), 3, site, parameter, 1., flags != 0)) return 0;
        for (u32 i = 10; i < words; i += 3) {
            const auto a = data[i + 1], b = data[i + 2];
            if (data[i] == kInvalidU32) return 0;
            if (a == kInvalidU32) {
                if (b > 1) return 0;
                data[i] = ControlInsert::insertion(data[i], b != 0);
                data[i + 1] = b;
            } else {
                // A vertex rim also contains incident pairs not on this edge.
                if (a > 1 || b > 2) return 0;
                data[i + 1] = b == 1 - a ? 2 : 3;
                ++data[i];
            }
        }
        const auto put = [&](u32 i, frame::Vec3d v) { row[i] = v.x; row[i + 1] = v.y; row[i + 2] = v.z; };
        put(0, edit.point); put(3, ha); put(6, hb); put(9, ra); put(12, rb);
        row[15] = edit.t;
        data[1] = edit.position;
        data[2] = left;
        data[3] = right;
    }
    if (!occupied) {
        data[4] = edit.link.a;
        data[5] = edit.link.b;
    }
    data[0] = edit.next;
    std::copy(edit.keys.begin(), edit.keys.end(), data + 6);
    return 1;
}

// Hard and Equal need no strings, vertex positions or unselected handles.
// Rows in spline scratch are [slot, side, x, y, z]. Side 0/1/2/3 is hb/ha/in/out.
// Connected ends carry the authored hard flag in bit 2 in both directions.
FRAME_WASM_EXPORT uint32_t frame_wasm_spline_tangent_ends(double* rows, uint32_t count, uint32_t hard) {
    if (!count || hard > 1 || !readableRange(rows, count, 5u * sizeof(double), alignof(double))) return 0u;
    using namespace frame::spline_authoring;
    const auto mode = hard ? TangentMode::Hard : TangentMode::Equal;
    constexpr double epsilon = 1e-12; // millimetres
    struct End { frame::Vec3d value; bool hard; };
    std::vector<End> ends(count);
    std::unordered_map<uint32_t, TangentStar> stars;
    stars.reserve(count / 2);
    bool freeEnds = false, changed = false;
    for (uint32_t i = 0; i < count; ++i) {
        const auto* r = rows + 5u * i;
        if (!(r[0] >= 0 && r[0] <= UINT32_MAX && std::trunc(r[0]) == r[0]) ||
            !(r[1] >= 0 && r[1] <= 5 && std::trunc(r[1]) == r[1]) ||
            !std::isfinite(r[2]) || !std::isfinite(r[3]) || !std::isfinite(r[4])) return 0u;
        const auto side = static_cast<uint32_t>(r[1]) & 3u;
        if (side >= 2) freeEnds = true;
        else if (freeEnds) return 0u;
        auto& end = ends[i];
        end = {{r[2], r[3], r[4]}, r[1] >= 4};
        changed |= stars[static_cast<uint32_t>(r[0])].add(end.value, (side & 1u) != 0, side < 2,
                                                          end.hard, mode, epsilon);
    }
    for (auto& entry : stars) changed |= entry.second.finish(epsilon);
    if (!changed) return 1u;
    for (const auto& [h, isHard] : ends) {
        if (!std::isfinite(h.x) || !std::isfinite(h.y) || !std::isfinite(h.z)) return 0u;
        rows[1] = (static_cast<uint32_t>(rows[1]) & 3u) | (isHard ? 4u : 0u);
        rows[2] = h.x; rows[3] = h.y; rows[4] = h.z;
        rows += 5;
    }
    return 2u;
}

// A translation or full affine delta, followed by positions, relative
// vectors, then individually selected [handle, anchor] pairs.
FRAME_WASM_EXPORT uint32_t frame_wasm_spline_transform_v1(double* rows, uint32_t width, uint32_t points,
                                                          uint32_t vectors, uint32_t handles, double scale) {
    static_assert(sizeof(frame::Vec3d) == 3 * sizeof(double));
    const uint64_t size = width + 3ull * points + 3ull * vectors + 6ull * handles;
    if ((width != 3 && width != 16) || size == width || !(scale > 0.0) || !std::isfinite(scale) ||
        !readableRange(rows, size, sizeof(double), alignof(double))) return 0;
    frame::Mat4d delta;
    if (width == 3) delta = frame::Mat4d::translation({rows[0], rows[1], rows[2]});
    else std::copy_n(rows, 16, delta.m);
    for (double x : delta.m) if (!std::isfinite(x)) return 0;
    const frame::spline_authoring::ControlTransform motion{delta, scale};
    auto* p = reinterpret_cast<frame::Vec3d*>(rows + width);
    const auto finite = [](frame::Vec3d v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    };
    for (uint32_t i = 0; i < points; ++i, ++p)
        if (!finite(*p = motion.point(*p))) return 0;
    for (uint32_t i = 0; i < vectors; ++i, ++p)
        if (!finite(*p = motion.vector(*p))) return 0;
    for (uint32_t i = 0; i < handles; ++i, p += 2)
        if (!finite(*p = motion.handle(p[1], *p))) return 0;
    return 1;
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
    bool f64v(double& v) { if (!need(8u)) return false; std::memcpy(&v, ptr + pos, 8u); pos += 8u; return true; }
    bool str(std::string& out, frame::ExpansionBudget* budget = nullptr) {
        uint32_t n = 0;
        if (!u32v(n) || !need(n) || (budget && n > out.capacity() && !budget->take(uint64_t(n) + 1))) return false;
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

} // namespace

// WebGPU readback resources have identity only in the browser. The plan
// uses stable host IDs to share byte layouts across occurrences, even when
// their material bindings differ. Emitted vertices are streamed by range.
namespace {
struct GlbSession {
    using Writer = frame::io::GlbWriter;
    struct Batch {
        uint32_t mesh, aliases, corners, mode;
        Writer::Streams attributes{};
        std::vector<uint32_t> indexViews;
        frame::gltf_channels::Projection projection;
    };
    Writer writer;
    std::vector<Batch> batches;
    uint32_t image = 0;

    bool read(WireBufReader& r, WireBufWriter& out) {
        using namespace frame;
        struct Source {
            MaterialRecord material;
            u32 direct = kInvalidU32, cubic = kInvalidU32;
            u8 flags = 0;
        };
        u32 count;
        if (!r.tag("GLB1") || !r.u32v(count) || !r.canReadCount(count, 41)) return false;
        std::vector<Source> sources;
        std::vector<f64> params;
        for (u32 i = 0; i < count; ++i) {
            auto& source = sources.emplace_back();
            auto& m = source.material;
            u32 n;
            if (!r.str(m.name) || !r.u32v(n) || !r.canReadCount(n, 8)) return false;
            if (n) {
                params.resize(n);
                std::memcpy(params.data(), r.ptr + r.pos, n * sizeof(f64));
                r.pos += n * sizeof(f64);
                if (!m.applyParamsArray(params)) return false;
            }
            for (auto& id : m.mapAssets) if (!r.u32v(id)) return false;
            if (!r.u8v(source.flags)) return false;
            if (source.flags & 2) m.normalY = 1;
        }
        auto matrix = [&](Mat4d& mat) {
            if (!r.need(sizeof(mat.m))) return false;
            std::memcpy(mat.m, r.ptr + r.pos, sizeof(mat.m)); r.pos += sizeof(mat.m);
            return std::ranges::all_of(mat.m, [](double x) { return std::isfinite(x); });
        };
        u32 nodes;
        if (!r.u32v(nodes) || !r.canReadCount(nodes, 136)) return false;
        for (u32 i = 0; i < nodes; ++i) {
            u32 parent;
            std::string name;
            Mat4d local;
            if (!r.u32v(parent) || !r.str(name) || !matrix(local) ||
                !writer.node(std::move(name), local, parent, true)) return false;
        }
        using Layout = std::tuple<u32, u32, u32, std::array<f64, 16>, std::vector<u32>>;
        std::map<Layout, u32> layouts;
        std::unordered_map<u32, std::vector<Writer::Primitive>> bindings;
        std::vector<u32> owners;
        if (!r.u32v(count) || !r.canReadCount(count, 29)) return false;
        std::vector<u32> materials;
        for (u32 i = 0; i < count; ++i) {
            u32 node, geometry, aliases, corners, uv, offset, faces;
            u8 flags;
            if (!r.u32v(node) || node >= nodes || !r.u32v(geometry) || !r.u32v(aliases) || !aliases ||
                !r.u32v(corners) || !corners || corners % 3 || !r.u32v(uv) || !r.u32v(offset) || !r.u8v(flags)) return false;
            Mat4d projection{};
            if ((flags & 1) && !matrix(projection)) return false;
            if (!r.u32v(faces) || (faces && faces != corners / 3) || !r.canReadCount(faces, 4)) return false;
            std::vector<u32> lengths;
            materials.clear();
            bool textured = false;
            for (u32 f = 0; f < std::max(1u, faces); ++f) {
                u32 id;
                if (!r.u32v(id) || id >= sources.size()) return false;
                if (!materials.empty() && materials.back() == id) { lengths.back() += 3; continue; }
                materials.push_back(id);
                lengths.push_back(faces ? 3 : corners);
                textured |= (sources[id].flags & 4) != 0;
            }
            const bool cubic = !uv && textured;
            if (cubic && !(flags & 1)) return false;
            auto [it, first] = layouts.try_emplace(
                Layout{geometry, uv, offset, cubic ? std::to_array(projection.m) : std::array<f64, 16>{}, std::move(lengths)},
                static_cast<u32>(batches.size()));
            if (first) {
                auto& batch = batches.emplace_back();
                batch.mesh = i; batch.aliases = aliases; batch.corners = corners;
                batch.mode = uv ? 1u : cubic ? 2u : 0u;
                if (cubic && !batch.projection.set(projection)) return false;
                if (!writer.attributes(batch.attributes, uv ? corners : aliases, uv || cubic)) return false;
                for (const auto length : std::get<4>(it->first)) {
                    const auto index = writer.indices(length);
                    if (index == kInvalidU32) return false;
                    batch.indexViews.push_back(index);
                }
            }
            const auto& batch = batches[it->second];
            if (batch.aliases != aliases || batch.corners != corners) return false;
            auto& primitives = bindings[node];
            if (primitives.empty()) owners.push_back(node);
            for (size_t g = 0; g < materials.size(); ++g) {
                auto& source = sources[materials[g]];
                const auto& m = source.material;
                const bool flipped = cubic && m.mapAssets[kMapNormal] != kInvalidU32;
                auto& id = flipped ? source.cubic : source.direct;
                if (id == kInvalidU32) {
                    auto plan = gltf_channels::plan(m, flipped, source.flags & 1);
                    // Generated browser normal maps were already acquired with
                    // the settled material readback. A missing source stays absent.
                    if (plan.normal.kind() >= gltf_channels::Derive) plan.normal = {};
                    id = writer.material(m, plan, m.mapAssets[kMapEmission]);
                }
                primitives.push_back({batch.attributes, batch.indexViews[g], id});
            }
        }
        if (r.pos != r.len || batches.empty()) return false;
        std::map<std::vector<Writer::Primitive>, u32> shared;
        for (const auto owner : owners) {
            auto& primitives = bindings[owner];
            const auto [it, added] = shared.try_emplace(primitives, static_cast<u32>(writer.meshes.size()));
            if (added) writer.meshes.push_back(std::move(primitives));
            writer.nodes[owner].mesh = it->second;
        }
        out.u32v(static_cast<u32>(batches.size()));
        out.u32v(static_cast<u32>(writer.textures.size()));
        for (const auto& batch : batches) { out.u32v(batch.mesh); out.u32v(batch.mode); }
        for (const auto& texture : writer.textures) {
            out.u32v(texture.recipe.op);
            for (const auto src : texture.recipe.src) out.u32v(src);
        }
        return true;
    }
};

std::unordered_map<uint32_t, std::unique_ptr<GlbSession>> glbSessions;
} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_glb_writer(uint32_t op, uint32_t handle, const uint8_t* data, uint32_t len, uint32_t size) {
    if (!readableRange(data, len)) return 0;
    if (!op) {
        auto session = std::make_unique<GlbSession>();
        WireBufReader r{data, len};
        WireBufWriter plan;
        if (!session->read(r, plan)) { setLastError("Invalid or oversized GLB scene"); return 0; }
        const auto id = storeBytesResult(std::move(plan.data));
        glbSessions.emplace(id, std::move(session));
        return id;
    }
    auto it = glbSessions.find(handle);
    if (it == glbSessions.end()) return 0;
    auto& s = *it->second;
    if (op == 1) {
        std::string uri;
        if (!size && len) uri.assign(reinterpret_cast<const char*>(data), len);
        if (!s.writer.image(s.image, {data, len}, size, std::move(uri))) return 0;
        ++s.image;
        return 1u + ((0u - size) & 3u);
    }
    if (op == 2) {
        std::vector<uint8_t> header;
        if (s.image != s.writer.textures.size() ||
            std::ranges::any_of(s.batches, [&](const auto& b) {
                const auto& a = s.writer.accessors[b.attributes.position];
                return a.filled != a.count;
            }) || !s.writer.finish(header)) { setLastError("Incomplete or oversized GLB document"); return 0; }
        return storeBytesResult(std::move(header));
    }
    if (op != 3) return 0;
    glbSessions.erase(it);
    return 1;
}

FRAME_WASM_EXPORT int32_t frame_wasm_glb_stream(uint32_t handle, uint32_t batch, uint8_t* data, uint32_t points, uint32_t count) {
    using namespace frame;
    const auto it = glbSessions.find(handle);
    if (it == glbSessions.end() || batch >= it->second->batches.size() || !points || !count) return -1;
    auto& s = *it->second;
    auto& b = s.batches[batch];
    const auto prefix = u64(points) * 12 + u64(b.aliases) * 8;
    const auto bytes = prefix + u64(count) * (b.mode == 1 ? 28 : b.mode == 2 ? 32 : 24);
    if (!readableRange(data, bytes, 1, 4)) return -1;
    auto* packed = reinterpret_cast<u32*>(data + points * 12);
    auto* index = reinterpret_cast<u32*>(data + prefix);
    const auto n = b.mode == 1 ? count : 0u;
    auto* p = reinterpret_cast<Vec3f*>(index + n);
    return s.writer.vertices(b.attributes, {reinterpret_cast<const Vec3f*>(data), points}, {},
                             {packed, size_t(b.aliases) * 2}, {index, n}, p, p + count,
                             reinterpret_cast<Vec2f*>(p + count * 2), n ? index : nullptr,
                             b.mode == 2 ? &b.projection : nullptr, count) ? 0 : -1;
}

namespace {

bool parseCgr1(const uint8_t* ptr, uint32_t len, frame::SplineCageData& cage, frame::cage_resolver::ResolveOptions& opts, std::string& prevKeyStorage) {
    WireBufReader r{ptr, len, 0};
    if (!r.tag("CGR1")) return false;
    uint32_t approx = 10, flags = 0, vCount = 0, sCount = 0, qCount = 0;
    if (!r.u32v(approx) || !r.u32v(flags) || !r.u32v(vCount) || !r.u32v(sCount) || !r.u32v(qCount)) return false;
    if (flags & 1u) {
        if (!r.str(prevKeyStorage)) return false;
        opts.previousSelectionKey = prevKeyStorage;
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

void writeCellLoops(WireBufWriter& w, const std::vector<std::vector<frame::SplineCellEdgeRef>>& loops) {
    w.u32v(static_cast<uint32_t>(loops.size()));
    for (const auto& loop : loops) {
        w.u32v(static_cast<uint32_t>(loop.size()));
        for (const auto ref : loop) {
            w.u32v(ref.edge);
            w.u8v(ref.reversed ? 1u : 0u);
        }
    }
}

void writeResolvedCellList(WireBufWriter& w, const std::vector<frame::cage_resolver::ResolvedCell>& list) {
    w.u32v(static_cast<uint32_t>(list.size()));
    for (const auto& c : list) {
        w.u32v(c.id);
        uint8_t fl = (c.planar ? 1u : 0u) | (c.hasArea ? 2u : 0u);
        w.u8v(fl);
        w.u32v(c.sides);
        w.f64v(c.hasArea ? c.area : 0.0);
        writeCellLoops(w, c.loops);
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
          (res.diagnostics.translatedRings ? 8u : 0u) |
          (res.reusableByConnectivity() ? 16u : 0u));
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
    if (d.hasInternalPlanarPartitionsSkipped) present |= (1u << 7);
    if (d.hasCandidates) present |= (1u << 8);
    if (d.hasSearchNodes) present |= (1u << 10);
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
    if (d.planarCycleShortcut) dflags |= (1u << 3);
    if (d.ambiguousSelection) dflags |= (1u << 6);
    if (d.forcedSelection) dflags |= (1u << 7);
    if (d.partial) dflags |= (1u << 9);
    if (d.selectionReused) dflags |= (1u << 10);
    if (d.vertexManifold) dflags |= (1u << 11);
    if (d.translatedRings) dflags |= (1u << 12);
    w.u32v(dflags);

    w.str(d.reason);
    w.u8v(static_cast<uint8_t>(frame::cage_resolver::spatialDomains.size()));
    for (const auto sides : frame::cage_resolver::spatialDomains) w.u8v(sides);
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

uint32_t packCgo1(const frame::cage_resolver::ResolveResult& res, WireBufWriter w = {}) {
    writeCgo1(w, res);
    return storeBytesResult(std::move(w.data));
}

uint32_t resolveCageBytes(const frame::SplineCageData& cage, const frame::cage_resolver::ResolveOptions& opts,
                          WireBufWriter w = {}) {
    frame::cage_resolver::ResolveResult res;
    std::string err;
    if (!frame::cage_resolver::resolveCage(cage, opts, res, &err)) {
        setLastError(err.empty() ? "Cage resolve failed" : err);
        return 0u;
    }
    return packCgo1(res, std::move(w));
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
    // Header + packed vertex/segment records and sequence indices.
    w.data.reserve(28 + 28 * built.cage.vertices.size() + 65 * built.cage.segments.size() + 13 * built.cage.sequences.size());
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
    if (!parseCgr1(inPtr, inLen, cage, opts, prevKey)) {
        setLastError("Malformed CGR1 cage payload");
        return 0u;
    }
    return resolveCageBytes(cage, opts);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_cage_ring_candidate(uint32_t sequences) {
    return frame::cage_resolver::translatedRingCandidate(sequences);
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
    if (!parseCgr1(inPtr, inLen, cage, opts, prevKey)) {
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
// Spline generators (SGI1, SGO1, SGN0) and shared cage records
// =============================================================================
namespace {

using frame::spline_generators::ExtrusionPlan;

// Cache by exact input bytes and by the handle used for offset-only edits.
// std::list keeps owned key bytes and plan addresses stable while entries move.
struct ExtrusionPlanSlot {
    uint32_t token;
    size_t bytes;
    std::string profile;
    ExtrusionPlan plan;
};

using PlanList = std::list<ExtrusionPlanSlot>;
PlanList gExtrusionPlans;
std::unordered_map<std::string_view, PlanList::iterator> gProfiles;
std::unordered_map<uint32_t, PlanList::iterator> gPlanTokens;
size_t gExtrusionPlanBytes = 0;
uint32_t gNextExtrusionToken = 1;

void writeRawBytes(WireBufWriter& w, const void* ptr, size_t n) {
    if (n == 0u) return;
    const size_t at = w.data.size();
    w.data.resize(at + n);
    std::memcpy(w.data.data() + at, ptr, n);
}

void writeF32(WireBufWriter& w, float v) {
    writeRawBytes(w, &v, 4u);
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

void writeCage(WireBufWriter& w, const frame::SplineCageData& c, bool sampling = true) {
    w.u32v(static_cast<uint32_t>(c.version));
    w.u32v(c.nextId);
    w.f64v(sampling ? c.approxAngle : 0.0);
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
        if (sampling && s.approxAngle) fl |= 16u;
        w.u8v(fl);
        if (fl & 16u) w.f64v(*s.approxAngle);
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

// Retain only the two input nets, in the exact order and units read from SGI1.
// Uniform angles can move between the cage and individual segments.
void writeSweepKey(WireBufWriter& w, const frame::spline_generators::SweepGenOptions& opts,
                   std::span<const frame::SplineCageData> inputs) {
    w.u8v(opts.parallelMovement);
    for (const auto& input : inputs) writeCage(w, input, false);
}

bool readCage(WireBufReader& r, frame::SplineCageData& c, std::string_view* rawSliceOut = nullptr) {
    const size_t startPos = r.pos;
    c = {};
    uint32_t ver = 4u, vCount = 0u, sCount = 0u, qCount = 0u, fhCount = 0u;
    if (!r.u32v(ver) || ver > UINT16_MAX || !r.u32v(c.nextId) || !r.f64v(c.approxAngle) || !std::isfinite(c.approxAngle)) return false;
    c.version = static_cast<uint16_t>(ver);
    if (!r.u32v(vCount) || !r.canReadCount(vCount, 28u)) return false;
    c.vertices.reserve(vCount);
    for (uint32_t i = 0; i < vCount; ++i) {
        frame::SplineVertex v{};
        if (!r.str(v.id) || !r.f64v(v.pos.x) || !r.f64v(v.pos.y) || !r.f64v(v.pos.z)) return false;
        if (!std::isfinite(v.pos.x) || !std::isfinite(v.pos.y) || !std::isfinite(v.pos.z)) return false;
        c.vertices.push_back(std::move(v));
    }
    if (!r.u32v(sCount) || !r.canReadCount(sCount, 65u)) return false;
    c.segments.reserve(sCount);
    for (uint32_t i = 0; i < sCount; ++i) {
        frame::SplineSegment s{};
        uint8_t fl = 0u;
        if (!r.str(s.id) || !r.u32v(s.a) || !r.u32v(s.b) || !r.u8v(fl) || fl > 31) return false;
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
    if (!r.u32v(qCount) || !r.canReadCount(qCount, 13u)) return false;
    c.sequences.reserve(qCount);
    for (uint32_t i = 0; i < qCount; ++i) {
        frame::SplineSequence q{};
        uint8_t closed = 0u;
        uint32_t first = 0xffffffffu, segLen = 0u;
        if (!r.str(q.id) || !r.u8v(closed) || closed > 1 || !r.u32v(first) || !r.u32v(segLen) ||
            !r.canReadCount(segLen, 4u)) return false;
        if (first != 0xffffffffu && first >= vCount) return false;
        q.closed = (closed != 0u);
        q.first = (first == 0xffffffffu) ? frame::kInvalidU32 : first;
        q.segments.resize(segLen);
        for (uint32_t j = 0; j < segLen; ++j) {
            if (!r.u32v(q.segments[j]) || q.segments[j] >= sCount) return false;
        }
        c.sequences.push_back(std::move(q));
    }
    if (!r.u32v(fhCount) || !r.canReadCount(fhCount, 52u)) return false;
    c.freeHandles.reserve(fhCount);
    for (uint32_t i = 0; i < fhCount; ++i) {
        frame::SplineFreeHandle fh{};
        if (!r.u32v(fh.vertex) || fh.vertex >= vCount ||
            !r.f64v(fh.in.x) || !r.f64v(fh.in.y) || !r.f64v(fh.in.z) ||
            !r.f64v(fh.out.x) || !r.f64v(fh.out.y) || !r.f64v(fh.out.z)) return false;
        if (!std::isfinite(fh.in.x) || !std::isfinite(fh.in.y) || !std::isfinite(fh.in.z) ||
            !std::isfinite(fh.out.x) || !std::isfinite(fh.out.y) || !std::isfinite(fh.out.z)) return false;
        c.freeHandles.push_back(fh);
    }
    if (rawSliceOut) {
        *rawSliceOut = {reinterpret_cast<const char*>(r.ptr + startPos), r.pos - startPos};
    }
    return true;
}

void writeResolvedPlan(WireBufWriter& w, const frame::spline_generators::GeneratedCellPlan& p) {
    uint8_t fl = 0u;
    if (p.sourceClosed) fl |= 1u;
    if (p.sweepRows) fl |= 2u;
    if (p.hasForcedSelection) fl |= 64u;
    if (p.forcedSelection) fl |= 128u;
    uint8_t fl2 = 0u;
    if (p.hasGeometricIntersectionCheck) fl2 |= 1u;
    if (p.geometricIntersectionCheck) fl2 |= 2u;
    if (p.sweepUEdges) fl2 |= 4u;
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
        if (f.hasArea) ffl |= 32u;
        if (f.omitArea) ffl |= 64u;
        w.u8v(ffl);
        w.u8v(static_cast<uint8_t>(f.surfaceKind));
        w.u8v(f.gridKind);
        w.u8v(f.hasQuad ? static_cast<uint8_t>((f.quad.mode & 1u) | ((f.quad.base & 1u) << 1)) : 0u);
        w.u32v(f.sides);
        if (f.hasArea) w.f64v(f.area);
        if (f.hasQuad && f.quad.hasW) {
            for (int k = 0; k < 4; ++k) w.f64v(f.quad.w[k]);
        }
        writeCellLoops(w, f.loops);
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

const ExtrusionPlanSlot* retainExtrusionPlan(ExtrusionPlan& plan, std::string_view key) {
    constexpr size_t capacity = 16u * 1024u * 1024u;
    auto storage = [](const auto& v) { return static_cast<uint64_t>(v.capacity()) * sizeof(v[0]); };
    const uint64_t bytes =
        sizeof(ExtrusionPlanSlot) + key.size() + storage(plan.positions) +
        storage(plan.isCornerVertex) + storage(plan.isHardCornerVertex) +
        storage(plan.indices) + storage(plan.walls) + storage(plan.ends) +
        storage(plan.knots) + storage(plan.controls) +
        sizeof(decltype(gPlanTokens)::value_type) + sizeof(decltype(gProfiles)::value_type);
    if (bytes > capacity || !gNextExtrusionToken) return nullptr;
    while (gExtrusionPlanBytes + bytes > capacity) {
        const auto& old = gExtrusionPlans.front();
        gExtrusionPlanBytes -= old.bytes;
        gProfiles.erase(old.profile);
        gPlanTokens.erase(old.token);
        gExtrusionPlans.pop_front();
    }
    const auto slot = gExtrusionPlans.emplace(gExtrusionPlans.end(), gNextExtrusionToken++,
        static_cast<size_t>(bytes), std::string(key), std::move(plan));
    gProfiles.emplace(slot->profile, slot);
    gPlanTokens.emplace(slot->token, slot);
    gExtrusionPlanBytes += slot->bytes;
    return &*slot;
}

template<class Index, class Key>
const ExtrusionPlanSlot* touchExtrusionPlan(const Index& index, const Key& key) {
    const auto it = index.find(key);
    if (it == index.end()) return nullptr;
    const auto slot = it->second;
    gExtrusionPlans.splice(gExtrusionPlans.end(), gExtrusionPlans, slot);
    return &*slot;
}

uint32_t packSgn0() {
    WireBufWriter w;
    w.tag("SGN0");
    return storeBytesResult(std::move(w.data));
}

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_generate(uint8_t* inPtr, uint32_t inLen,
        uint32_t buildPatch, double bytes, double binding) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid spline generate input buffer");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    uint8_t head = 0u, kind = 0u, flags = 0u, reserved = 0u;
    frame::spline_generators::GeneratorParams params{};
    if (!r.tag("SGI1") || !r.u8v(head) || !r.u8v(kind) || !r.u8v(flags) || !r.u8v(reserved) ||
        head > 1u || reserved != 0u || kind > 3u ||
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
    params.resolvePatch = (flags & 128u) != 0u;
    if (params.lathe.hasAxis) {
        for (int i = 0; i < 16; ++i) {
            if (!r.f64v(params.lathe.axis.m[i]) || !std::isfinite(params.lathe.axis.m[i])) {
                setLastError("Invalid SGI1 axis matrix");
                return 0u;
            }
        }
    }
    uint32_t inputCount = 0u;
    if (!r.u32v(inputCount) || !r.canReadCount(inputCount, 32u)) {
        setLastError("Invalid SGI1 input count");
        return 0u;
    }
    if (head && (params.kind != frame::spline_generators::GeneratorKind::Sweep || buildPatch)) {
        setLastError("Invalid SGI1 Sweep update");
        return 0u;
    }
    std::vector<frame::SplineCageData> inputs(inputCount);
    const bool cacheProfiles = params.kind == frame::spline_generators::GeneratorKind::Extrude &&
                               params.direct && params.extrude.supportsPlan();
    std::vector<std::string_view> inputKeys(cacheProfiles ? inputCount : 0u);
    for (uint32_t i = 0; i < inputCount; ++i) {
        if (!readCage(r, inputs[i], cacheProfiles ? &inputKeys[i] : nullptr)) {
            setLastError("Malformed SGI1 input cage");
            return 0u;
        }
    }
    if (head) {
        if (inputCount != 2u) return packSgn0();
        const auto angles = frame::spline_generators::sweepSampling(inputs[0], inputs[1]);
        if (!angles.uniform) return packSgn0();
        WireBufWriter w;
        w.data.reserve(r.pos);
        writeSweepKey(w, params.sweep, inputs);
        if (r.len - r.pos != w.data.size() || std::memcmp(r.ptr + r.pos, w.data.data(), w.data.size()))
            return packSgn0();
        w.data.clear();
        w.f64v(angles.angle);
        w.f64v(angles.u);
        w.f64v(angles.v);
        return storeBytesResult(std::move(w.data));
    }
    std::vector<const ExtrusionPlan*> cached(inputKeys.size());
    const bool single = inputKeys.size() == 1;
    uint32_t token = 0;
    for (size_t i = 0; i < inputKeys.size(); ++i) {
        if (const auto* slot = touchExtrusionPlan(gProfiles, inputKeys[i])) {
            cached[i] = &slot->plan;
            if (single) token = slot->token;
        }
    }
    std::string err;
    ExtrusionPlan pending;
    frame::spline_generators::GeneratorOutput out;
    if (!frame::spline_generators::generateSplineCage(params, inputs, out, &err, cached,
                                                       single && !token ? &pending : nullptr)) {
        setLastError(err.empty() ? "Spline generation failed" : err);
        return 0u;
    }

    const ExtrusionPlan* display = nullptr;
    if (out.hasDirect && single) {
        display = cached.front();
        if (!display) {
            if (const auto* slot = retainExtrusionPlan(pending, inputKeys.front())) {
                token = slot->token;
                display = &slot->plan;
            } else display = &pending;
        }
    }
    uint8_t rflags = 1u; // hasCage
    if (out.hasSources) rflags |= 2u;
    if (out.resolved.present) rflags |= 4u;
    if (out.hasDirect) rflags |= 8u;
    if (display) rflags |= 32u;
    if (display && token) rflags |= 64u;
    WireBufWriter w;
    w.tag("SGO1");
    w.u8v(rflags);
    writeCage(w, out.cage);
    if (out.hasSources) {
        w.u32v(static_cast<uint32_t>(out.sources.size()));
        for (const auto& sc : out.sources) writeCage(w, sc);
    }
    if (inputCount != 2u) out.resolved.sweepUEdges = 0;
    if (out.resolved.present) writeResolvedPlan(w, out.resolved);
    if (out.resolved.sweepUEdges) {
        w.u32v(out.resolved.sweepUEdges);
        w.u32v(static_cast<uint32_t>(out.cage.segments.size()));
        writeSweepKey(w, params.sweep, inputs);
    }
    if (out.hasDirect) writeDirectSurface(w, out.directSurface);
    if (display) {
        // Match the authored segment stream exactly: bottom, top, then straight rails.
        const uint64_t count = 2ull * display->knots.size() + display->controls.size();
        if (count * sizeof(double) + 8u + w.data.size() > w.data.max_size()) {
            setLastError("Extrusion display exceeds addressable bytes");
            return 0u;
        }
        w.u32v(static_cast<uint32_t>(count));
        for (unsigned ring = 0; ring < 2; ++ring)
            writeRawBytes(w, display->knots.data(), display->knots.size() * sizeof(double));
        for (size_t i = 0; i < display->controls.size(); ++i) w.f64v(1.0);
        if (token) w.u32v(token);
    }

    // Display generators already own an ordered, resolved cage. Consume it
    // directly, with the same control and cell binding as the DX12 planner.
    uint32_t plan = 0;
    if (buildPatch && !out.hasDirect && out.resolved.present && !out.resolved.fills.empty()) {
        frame::fast_patch::FastPatchCageInput cage;
        cage.readControls(out.cage, 1.0, false);
        cage.fills.reserve(out.resolved.fills.size());
        for (auto& f : out.resolved.fills) cage.addCell(std::move(f.loops), f.gridKind, f.planar);
        frame::fast_patch::FastPatchCompileOptions opts;
        opts.cacheParameters = true;
        opts.captureSubdivKey = true;
        plan = compilePatchPlan(cage, opts, bytes, binding, true);
        if (!plan) return 0;
    }
    const uint32_t handle = storeBytesResult(std::move(w.data));
    if (!handle && plan) gFastPatchPlans.erase(plan);
    // Return the plan and control count in the consumed SGI1 header.
    if (buildPatch && handle) {
        const uint32_t result[] = {plan, static_cast<uint32_t>(out.cage.vertices.size())};
        std::memcpy(inPtr, result, sizeof(result));
    }
    return handle;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_extrusion_reuse(uint32_t token, double offset, uint32_t startCap,
                                                      uint32_t endCap, double startFillet, double endFillet) {
    setLastError("");
    frame::spline_generators::ExtrudeGenOptions options;
    options.offset = offset;
    options.startCap = startCap != 0;
    options.endCap = endCap != 0;
    options.startFillet = startFillet;
    options.endFillet = endFillet;
    if (!token || !options.supportsPlan()) return packSgn0();
    const auto* slot = touchExtrusionPlan(gPlanTokens, token);
    if (!slot) return packSgn0();
    const auto& plan = slot->plan;
    frame::spline_generators::DirectExtrusionSurface surface;
    if (!frame::spline_generators::buildExtrusionSurfaceFromPlan(
            plan, offset, options.startCap, options.endCap, true, surface)) {
        setLastError("Invalid extrusion surface");
        return 0;
    }
    WireBufWriter w;
    w.tag("SGO1");
    w.u8v(static_cast<uint8_t>(8u | 16u)); // surface and updated top controls
    writeDirectSurface(w, surface);
    const uint64_t values = 3ull * plan.controls.size();
    if (values * sizeof(double) + 4u + w.data.size() > w.data.max_size()) {
        setLastError("Extrusion controls exceed addressable bytes");
        return 0u;
    }
    w.u32v(static_cast<uint32_t>(values));
    if (!plan.emitTopControls(offset, [&](const frame::Vec3d& point) {
            w.f64v(point.x); w.f64v(point.y); w.f64v(point.z);
        })) {
        setLastError("Invalid extrusion control");
        return 0u;
    }
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_param_solid_cage(uint32_t shapeKind,
                                                       const double* params10,
                                                       const char* typePtr,
                                                       uint32_t typeLen,
                                                       const char* sizePtr,
                                                       uint32_t sizeLen,
                                                       uint32_t options) {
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
            desc, cage, &resolved, (options & 1u) != 0u, /*populateSourceCells=*/false)) {
        setLastError("Parametric solid cage generation failed");
        return 0u;
    }

    uint8_t rflags = 1u; // hasCage
    if (resolved.present) rflags |= 4u; // hasResolved
    else if (options & 2u) rflags |= 128u; // Append CGO1 before returning the cage to the worker.
    WireBufWriter w;
    w.tag("SGO1");
    w.u8v(rflags);
    writeCage(w, cage);
    if (resolved.present) writeResolvedPlan(w, resolved);
    else if (rflags & 128u) return resolveCageBytes(cage, {}, std::move(w));
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_font_needed(const char* text, uint32_t size) {
    return text && size && frame::spline_font::usesSupplement({text, size});
}

// A successful install pins this one allocation for the WASM instance.
// Failure (including a duplicate install) leaves ownership with the caller.
FRAME_WASM_EXPORT uint32_t frame_wasm_spline_font_install(const uint8_t* p, uint32_t size) {
    if (!p || size != frame::spline_font::kSupplementSize || frame::spline_font::hasSupplement()) return 0;
    return frame::spline_font::installSupplement({p, size}) ? 1u : 0u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_ui_stripes(const uint8_t* rgba,uint32_t size) {
    if (!rgba || size!=48*24*4) return 0;
    return frame::ui::textStripeOrder(rgba,48,24);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_ui_icons(uint8_t* data,uint32_t size) {
    constexpr uint32_t stride=1024*3*4;
    if (!data || size%stride) return 0;
    frame::ui::packIconRows<false>(data,stride,data,size/stride);
    return size/3*2;
}

FRAME_WASM_EXPORT const float* frame_wasm_ui_name_tip(const char* bytes,uint32_t size,
        float x,float y,float width,float height,float scale) {
    using namespace frame::ui;
    static NameTipRect rect;
    if (!bytes || !size || !(scale>0 && width>0 && height>0)) return nullptr;
    rect=nameTipRect({bytes,size},{x*scale,y*scale},{width*scale,height*scale},scale);
    return &rect.x;
}

// A paint submission borrows typed input and returns (quads,count,pages,
// pageCount,needsFont). The browser copies these views directly to the existing device
// before the next call into the module. No live DOM or serialized paint list.
FRAME_WASM_EXPORT const uint32_t* frame_wasm_ui_paint(frame::ui::Widget* input,uint32_t n,
        const char* bytes,uint32_t size,float width,float height,float scale) {
    using namespace frame::ui;
    static Surface surface;
    static bool installed=false;
    static std::vector<uint32_t> pages;
    static uint32_t out[5];
    if ((n && !input) || (!bytes && size) || !(width>0 && height>0 && scale>0)) return nullptr;
    if (installed!=frame::spline_font::hasSupplement()) {
        surface.atlas.clear();
        installed=frame::spline_font::hasSupplement();
    }
    surface.paint({input,n},{bytes,size},width,height,scale);
    pages.clear();
    for(auto& p:surface.atlas.pages()) {
        pages.insert(pages.end(),{uint32_t(uintptr_t(p.pixels.data())),p.x0,p.y0,p.x1,p.y1});
        p.clean();
    }
    out[0]=uint32_t(uintptr_t(surface.quads.data()));out[1]=uint32_t(surface.quads.size());
    out[2]=uint32_t(uintptr_t(pages.data()));out[3]=uint32_t(pages.size()/5);
    out[4]=!installed && surface.atlas.needsSupplement();
    return out;
}

// The eleven rows are desktop link, file actions, tree, tabs, manager,
// two model rows, tools, timeline, units and transform fields. All geometry
// crosses the host boundary in a single call, only when a split changes.
FRAME_WASM_EXPORT const float* frame_wasm_ui_sidebar(float width,float height,float wanted,
        float link,float file,float tabs,float model,float tools,float toolbar,
        float timeline,float units,float hud) {
    using namespace frame::ui;
    static Layout layout;
    static std::array<PixelRect,11> rows;
    static_assert(sizeof(PixelRect)==4*sizeof(float));
    const auto split=sidebarLimits(height,link+file+tabs+model+tools+toolbar+timeline+units+hud);
    const float sizes[]={link,file,split.tree(wanted),tabs,0,model,tools,toolbar,timeline,units,hud};
    layout.clear();
    layout.append(frame::kInvalidU32,{});
    for(unsigned j=0;j<rows.size();++j){
        LayoutStyle child;
        child.heightDip=sizes[j];
        child.flexShrink=0;
        if(j==4){child.flexGrow=1;child.minHeightDip=split.manager;}
        layout.append(0,child);
    }
    layout.solve(width,height);
    for(unsigned j=0;j<rows.size();++j) rows[j]=layout.rect(j+1);
    return &rows[0].x;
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
    static_assert(offsetof(HardwareChoice, length) == 8 && offsetof(HardwareChoice, unrecognizedType) == 16 &&
                  sizeof(HardwareChoice::unrecognizedType) == 1);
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

// Host buffers may hold Float32 geometry or Float64 authoring coordinates.
// Both are staged in binary64, transformed in place and rounded on final output.
FRAME_WASM_EXPORT uint32_t frame_wasm_affine_transform(
    double* xyz, uint32_t vertices, const double* matrix16) {
    if (!readableStrideRange(xyz, vertices, 3u, sizeof(double), alignof(double)) ||
        !readableRange(matrix16, 16u, sizeof(double), alignof(double))) return 0;
    frame::Mat4d transform;
    std::memcpy(transform.m, matrix16, sizeof(transform.m));
    for (uint32_t i = 0; i < vertices; ++i, xyz += 3) {
        const auto p = transform.transformPoint({xyz[0], xyz[1], xyz[2]});
        xyz[0] = p.x;
        xyz[1] = p.y;
        xyz[2] = p.z;
    }
    return 1;
}

// =============================================================================
// Phase 3a: Normal Map Kernel, Spline Line Cut, Bevel, Outline Cage, Surface Recognition
// =============================================================================

namespace {

void writeCageCells(WireBufWriter& w, const frame::SplineCageData& c) {
    w.u8v(!c.sourceCells.empty());
    if (c.sourceCells.empty()) return;
    w.u32v(static_cast<uint32_t>(c.sourceCells.size()));
    for (const auto& cell : c.sourceCells) {
        writeCellLoops(w, cell.loops);
    }
}

bool readCageCells(WireBufReader& r, frame::SplineCageData& c, std::span<const uint32_t> vertexCells = {}) {
    uint8_t present = 0u;
    if (!r.u8v(present) || present > 1) return false;
    c.sourceCells.clear();
    if (!present) return vertexCells.empty();
    size_t used = 0;
    if (!frame::readSplineCells({r.ptr + r.pos, r.len - r.pos}, c, used, vertexCells)) return false;
    r.pos += used;
    return true;
}

// The editor packet uses named shapes and the same typed cages as live tools.
// Only encodeSplineBlob and decodeSplineBlob know the persisted record layout.
bool readEditorShape(WireBufReader& r, frame::SplineAuthoringBlob& shape, std::string& error) {
    using namespace frame;
    std::string name;
    u32 count;
    if (!r.str(name) || !r.u32v(count) || !r.canReadCount(count, 5u)) return false;
    u8 id = 0;
    while (id < static_cast<u8>(SplineShapeType::Count) && name != splineShapeTypeName(static_cast<SplineShapeType>(id))) ++id;
    if (id == static_cast<u8>(SplineShapeType::Count)) return false;
    shape.type = static_cast<SplineShapeType>(id);
    shape.params.resize(count);
    for (auto& p : shape.params) {
        u8 kind;
        if (!r.str(p.key) || !r.u8v(kind)) return false;
        if (kind == 0) {
            if (!r.f64v(std::get<f64>(p.value))) return false;
        } else if (kind <= 2) {
            p.value = kind == 2;
        } else if (kind != 3 || !r.str(p.value.emplace<std::string>())) return false;
    }
    if (count) {
        using namespace editor::creation;
        const auto defaults = creationDefaultsForType(parseCanonicalType(name));
        // Without an explicit fast flag a positive Unite radius is a legacy percentage.
        const bool keepFast = shape.type == SplineShapeType::Unite && shape.findNumberParam("smoothing").value_or(0) > 0;
        std::erase_if(shape.params, [&](const SplineParamEntry& p) {
            if (keepFast && p.key == "fast") return false;
            for (const auto& d : defaults) {
                if (d.key != p.key) continue;
                using editor::fields::ValueKind;
                if (const auto* n = std::get_if<f64>(&p.value)) return d.kind == ValueKind::Number && *n == d.numVal;
                if (const auto* b = std::get_if<bool>(&p.value)) return d.kind == ValueKind::Boolean && *b == d.boolVal;
                const auto text = shape.type == SplineShapeType::Render && d.key == "environment"
                    ? hash::kOmittedCameraEnvironment : d.strVal;
                return (d.kind == ValueKind::String || d.kind == ValueKind::Enum) && std::get<std::string>(p.value) == text;
            }
            return false;
        });
    }
    if (r.pos == r.len) return true;
    auto& cage = shape.data.emplace();
    if (!readCage(r, cage) || !r.u32v(count) || !r.canReadCount(count, sizeof(u32))) return false;
    std::vector<u32> vertexCells(count);
    for (auto& i : vertexCells) if (!r.u32v(i)) return false;
    if (!readCageCells(r, cage, vertexCells)) {
        error = "Invalid authored surface boundary";
        return false;
    }
    return r.pos == r.len;
}

bool writeEditorShape(WireBufWriter& w, frame::SplineAuthoringBlob& shape) {
    using namespace frame;
    using namespace editor::fields;
    // Project older patch settings for editing before dropping unknown keys.
    // Untouched HASH owners retain their original record bytes.
    if (shape.type == SplineShapeType::SplinePatch && !shape.findNumberParam("subdivision") &&
        shape.findNumberParam("fsubdivision")) {
        SplinePatchMode mode = SplinePatchMode::Cad;
        u32 subdivisions = 0;
        bool autoLod = true;
        if (!readSplinePatchSettings(shape, mode, subdivisions, autoLod)) return false;
        if (subdivisions) {
            std::erase_if(shape.params, [](const auto& p) { return p.key == "mode" || p.key == "subdivision"; });
            shape.params.emplace_back("mode", std::string(mode == SplinePatchMode::Organic ? "organic" : "cad"));
            shape.params.emplace_back("subdivision", static_cast<f64>(subdivisions));
        }
    }
    const std::string_view name = splineShapeTypeName(shape.type);
    w.str(name);
    const size_t countAt = w.data.size();
    w.u32v(0);
    u32 count = 0;
    for (const auto& p : shape.params) {
        const auto* spec = findNativeParam(name, p.key);
        // Reference fields belong to creation, not the writable fields list.
        if (!spec && !(shape.type == SplineShapeType::SplinePatch && p.key == "angle approximation") &&
            !(p.key == "object" && editor::creation::isCanonicalParamKey(editor::creation::parseCanonicalType(name), p.key))) continue;
        const auto* number = std::get_if<f64>(&p.value);
        const auto* str = std::get_if<std::string>(&p.value);
        std::string_view text = str ? std::string_view(*str) : std::string_view{};
        if (shape.type == SplineShapeType::Render) {
            if (p.key == "renderer" && (text == "Cached GI" || text == "Interactive GI" || text == "Interactive PI"))
                text = "Path tracer";
            if ((p.key == "samples" || p.key == "fov") &&
                (!number || validateNumericValue(spec->flags & kFieldHasMin, spec->minVal, spec->flags & kFieldHasMax,
                    spec->maxVal, spec->flags & kFieldIsInteger, *number) != FieldStatus::Ok)) return false;
        }
        // Hardware labels have dynamic choices. Keep unknown strings for the catalogue warning.
        if (spec && spec->kind == ValueKind::Enum && (!str || (!spec->staticChoices.empty() &&
            std::ranges::find(spec->staticChoices, text) == spec->staticChoices.end()))) continue;
        w.str(p.key);
        if (number) { w.u8v(0); w.f64v(*number); }
        else if (str) { w.u8v(3); w.str(text); }
        else w.u8v(std::get<bool>(p.value) ? 2 : 1);
        ++count;
    }
    std::memcpy(w.data.data() + countAt, &count, sizeof(count));
    if (shape.data) {
        writeCage(w, *shape.data);
        writeCageCells(w, *shape.data);
    }
    return true;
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

struct OutlineSession {
    frame::SplineCageData cage;
    std::vector<std::string> ids;
    frame::spline_outline_cage::OutlineOptions options;
    frame::spline_outline_cage::PreparedSplineOutline prepared;
};

// Each worker owns its live gestures. A handle stays valid until released.
std::unordered_map<uint32_t, OutlineSession> gSplineOutlines;
uint32_t gNextSplineOutlineHandle = 1u;

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_shape_v1(uint32_t decode, const uint8_t* input, uint32_t bytes) {
    using namespace frame;
    if (decode > 1 || !input || !readableRange(input, bytes)) {
        setLastError("Invalid spline property buffer");
        return 0;
    }
    SplineAuthoringBlob shape{};
    std::string error;
    WireBufWriter w;
    if (decode) {
        bool unsupported = false;
        if (!decodeSplineBlob({input, bytes}, shape, &error, &unsupported)) {
            setLastError(error.empty() ? "Invalid spline property" : std::move(error));
            // An empty lease distinguishes an unknown format from a corrupt record.
            return unsupported ? storeBytesResult({}) : 0;
        }
        w.data.reserve(bytes);
        if (!writeEditorShape(w, shape)) {
            setLastError(shape.type == SplineShapeType::Render ? "Invalid Camera parameter" : "Invalid patch subdivision");
            return 0;
        }
    } else {
        WireBufReader r{input, bytes};
        if (!readEditorShape(r, shape, error)) {
            setLastError(error.empty() ? "Invalid spline shape" : std::move(error));
            return 0;
        }
        w.data.reserve(bytes);
        if (!encodeSplineBlob(shape, w.data, &error)) {
            setLastError(error.empty() ? "Invalid spline property" : std::move(error));
            return 0;
        }
    }
    return storeBytesResult(std::move(w.data));
}

// Target references are frequent in scene-wide saves. Use the editor's scratch
// lease for the fixed-width ID and the result, without a separate handle.
FRAME_WASM_EXPORT uint32_t frame_wasm_spline_target_v1(uint8_t* inOut, uint32_t capacity) {
    using namespace frame;
    constexpr size_t width = 32;
    if (!inOut || capacity < width || !readableRange(inOut, capacity)) return 0;
    // The synchronous call shares the same per-module lifetime as the editor scratch.
    static SplineParamEntry ref{"object", std::string(width, '\0')};
    static std::vector<u8> bytes;
    std::memcpy(std::get<std::string>(ref.value).data(), inOut, width);
    if (!encodeSplineBlob(SplineShapeType::Target, {&ref,1}, nullptr, 1., bytes) || bytes.size() > capacity) return 0;
    std::memcpy(inOut, bytes.data(), bytes.size());
    return static_cast<u32>(bytes.size());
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
    frame::ExpansionBudget budget{frame::ExpansionBudget::remainingBytes()};
    auto readRows = [&](uint32_t& count, size_t width, auto& rows) {
        if (!r.u32v(count) || !r.canReadCount(count, width) || !budget.reserve(rows, count)) return false;
        rows.resize(count);
        return true;
    };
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
        if (!readRows(lineCount, 16u, opts.line)) {
            setLastError("Invalid SLC1 line point count");
            return 0u;
        }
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
        if (!readRows(cnt, 4u, opts.segments)) { setLastError("Invalid SLC1 segments"); return 0u; }
        for (uint32_t i = 0; i < cnt; ++i) if (!r.str(opts.segments[i], &budget)) { setLastError("Malformed SLC1 segment"); return 0u; }
    }
    if (flags & 4u) {
        opts.hasCellsFilter = true;
        uint32_t cnt = 0u;
        if (!readRows(cnt, 4u, opts.cells)) { setLastError("Invalid SLC1 cells"); return 0u; }
        for (uint32_t i = 0; i < cnt; ++i) if (!r.u32v(opts.cells[i])) { setLastError("Malformed SLC1 cell"); return 0u; }
    }
    if (opts.hasPlan) {
        uint32_t ptCount = 0u, hitCount = 0u, brCount = 0u, holeCount = 0u;
        if (!readRows(ptCount, 24u, opts.plan.points)) { setLastError("Invalid SLC1 plan points"); return 0u; }
        for (uint32_t i = 0; i < ptCount; ++i) {
            if (!r.f64v(opts.plan.points[i].x) || !r.f64v(opts.plan.points[i].y) || !r.f64v(opts.plan.points[i].z)) {
                setLastError("Malformed SLC1 plan point"); return 0u;
            }
        }
        if (!readRows(hitCount, 20u, opts.plan.hits)) { setLastError("Invalid SLC1 plan hits"); return 0u; }
        for (uint32_t i = 0; i < hitCount; ++i) {
            auto& h = opts.plan.hits[i];
            if (!r.str(h.segmentId, &budget) || !r.f64v(h.t) || !r.str(h.vertexId, &budget) || !r.u32v(h.index) || h.index >= ptCount) {
                setLastError("Malformed SLC1 plan hit"); return 0u;
            }
        }
        if (!readRows(brCount, 12u, opts.plan.bridges)) { setLastError("Invalid SLC1 plan bridges"); return 0u; }
        for (uint32_t i = 0; i < brCount; ++i) {
            auto& b = opts.plan.bridges[i];
            if (!r.u32v(b.a) || !r.u32v(b.b) || !r.u32v(b.probe) ||
                b.a >= ptCount || b.b >= ptCount || b.probe >= ptCount) {
                setLastError("Malformed SLC1 plan bridge"); return 0u;
            }
        }
        if (!readRows(holeCount, 4u, opts.plan.holeEdges)) { setLastError("Invalid SLC1 plan holes"); return 0u; }
        for (uint32_t i = 0; i < holeCount; ++i) {
            if (!r.str(opts.plan.holeEdges[i], &budget)) { setLastError("Malformed SLC1 plan hole"); return 0u; }
        }
    }
    if (opts.hasVisible) {
        uint32_t cnt = 0u;
        if (!readRows(cnt, 1u, opts.visible)) { setLastError("Invalid SLC1 visible array"); return 0u; }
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
    if (!r.tag("SBV1") || !r.u8v(flags) || !r.f64v(args.size) || !r.u32v(vertCount) || !r.canReadCount(vertCount, 4u)) {
        setLastError("Malformed SBV1 header");
        return 0u;
    }
    args.curve = (flags & 1u) != 0u;
    args.round = (flags & 2u) != 0u;
    args.vertices.resize(vertCount);
    for (uint32_t i = 0; i < vertCount; ++i) {
        if (!r.str(args.vertices[i])) { setLastError("Malformed SBV1 vertex id"); return 0u; }
    }
    if (!r.u32v(edgeCount) || !r.canReadCount(edgeCount, 4u)) { setLastError("Malformed SBV1 edge count"); return 0u; }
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

static bool readOutlineInput(const uint8_t* ptr, uint32_t len, OutlineSession& input) {
    if (!ptr || !readableRange(ptr, len, 1u, 1u)) return false;
    WireBufReader r{ptr, len, 0u};
    uint8_t flags = 0u;
    if (!r.tag("SOP1") || !r.u8v(flags) || flags > 7u) return false;
    auto& options = input.options;
    if (flags & 1u) {
        frame::Vec3d n{};
        if (!r.f64v(n.x) || !r.f64v(n.y) || !r.f64v(n.z)) return false;
        options.normal = n;
    }
    if ((flags & 2u) && !r.f64v(options.tolerance.emplace())) return false;
    if ((flags & 4u) && !r.f64v(options.fitTolerance.emplace())) return false;
    uint32_t count = 0;
    if (!r.u32v(count) || !r.canReadCount(count, sizeof(uint32_t))) return false;
    input.ids.resize(count);
    for (auto& id : input.ids) if (!r.str(id)) return false;
    return readCage(r, input.cage, nullptr) && r.pos == r.len;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_outline_analyze(const uint8_t* ptr, uint32_t len) {
    OutlineSession input;
    if (!readOutlineInput(ptr, len, input)) { setLastError("Malformed outline input"); return 0u; }
    WireBufWriter w;
    w.tag("SOAO");
    writeOutlineAnalysis(w, frame::spline_outline_cage::analyzeSplineOutline(input.cage, input.ids, input.options));
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_outline_prepare(const uint8_t* ptr, uint32_t len) {
    OutlineSession input;
    if (!readOutlineInput(ptr, len, input)) { setLastError("Malformed outline input"); return 0u; }
    std::string error;
    if (!frame::spline_outline_cage::prepareSplineOutline(input.cage, input.ids, input.options, input.prepared, &error)) {
        setLastError(error.empty() ? "Outline prepare failed" : error);
        return 0u;
    }
    while (!gNextSplineOutlineHandle || gSplineOutlines.contains(gNextSplineOutlineHandle))
        ++gNextSplineOutlineHandle;
    const auto handle = gNextSplineOutlineHandle++;
    gSplineOutlines.emplace(handle, std::move(input));
    return handle;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_outline_free(uint32_t handle) {
    return static_cast<uint32_t>(gSplineOutlines.erase(handle));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_outline_apply(uint32_t handle, double distance, uint32_t inner) {
    const auto it = gSplineOutlines.find(handle);
    if (it == gSplineOutlines.end()) { setLastError("Invalid outline handle"); return 0u; }
    const auto& input = it->second;
    frame::spline_outline_cage::OutlineApplyResult res{};
    std::string error;
    if (!frame::spline_outline_cage::applySplineOutline(input.cage, input.ids, distance, inner != 0u,
                                                        input.prepared, res, &error)) {
        setLastError(error.empty() ? "Outline apply failed" : error);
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

FRAME_WASM_EXPORT uint32_t frame_wasm_quad_patch_cage_v1(
    const float* pos, uint32_t vertices, const uint32_t* indices, uint32_t count,
    double creaseAngle, double cells) {
    setLastError("");
    using Params = frame::cad::QuadSplinePatchParams;
    const uint64_t wire = uint64_t(vertices) * 3 * sizeof(float) + uint64_t(count) * sizeof(uint32_t);
    if (!Params::validTarget(cells) || !std::isfinite(creaseAngle) || !Params::inputFits(vertices, count, wire * 2) ||
        !readableStrideRange(pos, vertices, 3, sizeof(float), alignof(float)) ||
        !readableRange(indices, count, sizeof(uint32_t), alignof(uint32_t))) {
        setLastError("Invalid Quad Patch mesh, target or memory requirement");
        return 0;
    }
    frame::CanonicalMesh mesh;
    mesh.assignScaledPositions({pos, size_t(vertices) * 3}, .001);
    mesh.indices.assign(indices, indices + count);
    mesh.creaseAngleDeg = creaseAngle;
    const auto params = Params::forMesh(mesh, static_cast<uint32_t>(cells));
    frame::SplineCageData cage;
    std::string error;
    if (!frame::cad::convertMeshToQuadSplinePatch(mesh, params, cage, nullptr, nullptr, &error)) {
        setLastError(error.empty() ? "Quad Patch conversion failed" : error);
        return 0;
    }
    frame::rescaleSplineCage(cage, 1000.);
    WireBufWriter w;
    w.tag("QPC1");
    w.u32v(params.subdiv);
    writeCage(w, cage);
    writeCageCells(w, cage);
    return storeBytesResult(std::move(w.data));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_surface_recognize(
    const void* posPtr, uint32_t vertCount, uint32_t format,
    const uint32_t* idxPtr, uint32_t idxCount,
    const uint8_t* optPtr, uint32_t optLen,
    const frame::Vec2f* uvPtr, uint32_t uvCount) {
    setLastError("");
    namespace sr = frame::surface_recognition;
    const bool isF64 = (format & 1u) != 0, corners = (format & 2u) != 0;
    const size_t stride = isF64 ? sizeof(double) : sizeof(float);
    const bool project = uvPtr || uvCount;
    const bool quad = optLen != 0;
    static_assert(sizeof(frame::Vec3f) == 12 && sizeof(frame::Vec2f) == 8 && sizeof(frame::Vec2d) == 16);
    if (format > 3u || !vertCount || !readableStrideRange(posPtr, vertCount, 3u, stride, stride) ||
        (idxCount && !readableRange(idxPtr, idxCount, sizeof(uint32_t), alignof(uint32_t))) ||
        (project && (isF64 || !idxCount || uvCount != idxCount ||
                     !readableRange(uvPtr, uvCount, sizeof(*uvPtr), alignof(frame::Vec2f)))) ||
        (quad && (!project || !readableRange(optPtr, optLen, 1u, 1u)))) {
        setLastError("Invalid surface recognition buffers");
        return 0u;
    }

    sr::RecognitionResult plan;
    std::vector<frame::SplineCageData> patches;
    WireBufWriter w;
    if (quad) {
        WireBufReader r{optPtr, optLen, 0u};
        uint32_t count = 0;
        if (!r.u32v(count) || !count || !r.canReadCount(count, 33u) ||
            !frame::ExpansionBudget{frame::ExpansionBudget::remainingBytes()}.reserve(patches, count)) {
            setLastError("Invalid recognition UV buffers");
            return 0u;
        }
        for (uint32_t i = 0; i < count; ++i) {
            auto& cage = patches.emplace_back();
            if (!readCage(r, cage) || !readCageCells(r, cage)) {
                setLastError("Invalid recognition UV cage");
                return 0u;
            }
        }
        if (r.pos != r.len) { setLastError("Unexpected recognition UV data"); return 0u; }
    } else {
        std::string err;
        const auto* f32 = isF64 ? nullptr : static_cast<const float*>(posPtr);
        const auto* f64 = isF64 ? static_cast<const double*>(posPtr) : nullptr;
        if (!sr::recognizeMesh(f32, f64, vertCount, idxCount ? idxPtr : nullptr, idxCount, plan, &err)) {
            setLastError(err.empty() ? "Surface recognition failed" : err);
            return 0u;
        }
        sr::MeshRemainder rest;
        if (!plan.accepted.empty() && !sr::buildRemainder(vertCount, {idxPtr, idxCount}, plan.accepted, rest)) {
            setLastError("Invalid or unrepresentable recognition remainder");
            return 0u;
        }
        const uint64_t row = 3u * stride;
        const uint64_t bytes = 16 + row * rest.sourceVertices.size() +
            uint64_t(rest.indices.size()) * (corners ? 8 : 4);
        if (!frame::ExpansionBudget{frame::ExpansionBudget::remainingBytes()}.reserve(w.data, bytes)) {
            setLastError("Recognition remainder exceeds available storage");
            return 0u;
        }
        w.tag("SRG2");
        w.u32v(plan.faceted ? 1u : 0u);
        w.u32v(static_cast<uint32_t>(rest.sourceVertices.size()));
        w.u32v(static_cast<uint32_t>(rest.faces.size()));
        for (uint32_t v : rest.sourceVertices)
            writeRawBytes(w, static_cast<const uint8_t*>(posPtr) + v * row, static_cast<size_t>(row));
        writeRawBytes(w, rest.indices.data(), rest.indices.size() * sizeof(uint32_t));
        if (corners) for (uint32_t f : rest.faces) for (uint32_t k = 1; k <= 3; ++k) w.u32v(3 * f + k);

        w.u32v(static_cast<uint32_t>(plan.batches.size()));
        if (project) patches.reserve(plan.batches.size());
        for (auto& batch : plan.batches) {
            w.u32v(static_cast<uint32_t>(batch.size()));
            for (const auto& cage : batch) writeCage(w, cage);
            if (project) patches.push_back(frame::spline_generators::mergePatchSources(batch));
        }
        plan = {};
    }
    if (project) {
        std::vector<frame::uv_tools::ProjectedPatch> projected;
        if (!frame::uv_tools::projectMeshUv({static_cast<const frame::Vec3f*>(posPtr), vertCount},
                {idxPtr, idxCount}, {uvPtr, uvCount}, true, {}, patches, projected)) {
            setLastError("Recognition UV projection failed");
            return 0u;
        }
        patches.clear();
        uint64_t bytes = w.data.size() + uint64_t(projected.size()) * 4;
        for (const auto& patch : projected) for (const auto& row : patch)
            bytes += 8 + row.key.size() + uint64_t(row.uv.size()) * sizeof(frame::Vec2d);
        if (!frame::ExpansionBudget{frame::ExpansionBudget::remainingBytes()}.reserve(w.data, bytes)) {
            setLastError("Recognition UVs exceed available storage");
            return 0u;
        }
        for (const auto& patch : projected) {
            w.u32v(static_cast<uint32_t>(patch.size()));
            for (const auto& row : patch) {
                w.str(row.key);
                w.u32v(static_cast<uint32_t>(row.uv.size()));
                writeRawBytes(w, row.uv.data(), row.uv.size() * sizeof(frame::Vec2d));
            }
        }
    }
    return storeBytesResult(std::move(w.data));
}

// =============================================================================
// Spline surface construction, source accuracy and authoring
// =============================================================================

namespace {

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

bool readEdgeSamplesMap(WireBufReader& r,
                        uint32_t segCount,
                        std::unordered_map<uint32_t, std::vector<frame::surface_builder::EdgeSamplePoint>>& out) {
    uint32_t count = 0u;
    if (!r.u32v(count) || count > segCount || !r.canReadCount(count, 8u)) return false;
    frame::ExpansionBudget heap{frame::ExpansionBudget::remainingBytes()};
    if (!heap.take(uint64_t(count) * (sizeof(*out.begin()) + 3u * sizeof(void*)))) return false;
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t segIdx = 0u, sc = 0u;
        if (!r.u32v(segIdx) || segIdx >= segCount || !r.u32v(sc) || sc < 2u ||
            !r.canReadCount(sc, 33u)) return false;
        auto [it, inserted] = out.try_emplace(segIdx);
        auto& list = it->second;
        if (!inserted || !heap.reserve(list, sc)) return false;
        list.resize(sc);
        for (auto& q : list) {
            uint8_t limited = 0u;
            if (!r.f64v(q.t) || !r.f64v(q.p.x) || !r.f64v(q.p.y) || !r.f64v(q.p.z) ||
                !r.u8v(limited) || limited > 1u) return false;
            q.precisionLimited = limited != 0u;
        }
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

static bool classifySplineControls(frame::surface_builder::ClassifiedQuad& quad, bool planar) {
    // Match the cage representation with relative Float64 endpoint handles.
    for (auto& p : quad.edges) {
        p[1] = p[0] + (p[1] - p[0]);
        p[2] = p[3] + (p[2] - p[3]);
    }
    return frame::surface_builder::classifyQuad(quad, planar);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_surface_kinds(const double* rows, uint32_t count, uint32_t* out) {
    if (!readableRange(rows, count, 49u * sizeof(double), alignof(double)) ||
        !readableRange(out, 3u, sizeof(uint32_t), alignof(uint32_t))) return 0;
    uint32_t flat = 0, translated = 0, ruled = 0;
    for (uint32_t i = 0; i < count; ++i) {
        frame::surface_builder::ClassifiedQuad quad;
        const bool planar = *rows++ != 0;
        for (auto& edge : quad.edges) for (auto& p : edge) {
            p = {rows[0], rows[1], rows[2]};
            rows += 3;
        }
        if (!classifySplineControls(quad, planar)) continue;
        if (quad.flat) ++flat;
        else if (quad.mode == 0u) ++translated;
        else ++ruled;
    }
    out[0] = flat;
    out[1] = translated;
    out[2] = ruled;
    return 1;
}

static bool readSurfaceFills(WireBufReader& r, const frame::SplineCageData& cage,
                             std::vector<frame::cage_resolver::ResolvedCell>& fills,
                             frame::ExpansionBudget& heap) {
    uint32_t count = 0;
    if (!r.u32v(count) || !r.canReadCount(count, 13) || !heap.reserve(fills, count)) return false;
    fills.resize(count);
    for (auto& f : fills) {
        uint8_t planar = 0;
        if (!r.u32v(f.id) || !r.u8v(planar) || !r.u32v(f.sides) || !r.u32v(count) ||
            !r.canReadCount(count, 4) || !heap.reserve(f.loops, count)) return false;
        f.planar = planar != 0;
        f.loops.resize(count);
        for (auto& loop : f.loops) {
            if (!r.u32v(count) || !r.canReadCount(count, 5) || !heap.reserve(loop, count)) return false;
            loop.resize(count);
            for (auto& ref : loop) {
                uint8_t reversed = 0;
                if (!r.u32v(ref.edge) || ref.edge >= cage.segments.size() || !r.u8v(reversed)) return false;
                ref.reversed = reversed != 0;
            }
        }
    }
    return true;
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
    if (!r.tag("SBF2") || !r.i32v(angle) || !r.u8v(flags) || flags > 3u) {
        setLastError("Malformed SBF2 header");
        return 0u;
    }
    frame::SplineCageData cage;
    if (!readCage(r, cage)) { setLastError("Malformed SBF2 cage"); return 0u; }

    frame::cage_resolver::ResolveResult preResolved{};
    const bool hasPre = (flags & 1u) != 0u;
    if (hasPre) {
        uint8_t st = 0u;
        frame::ExpansionBudget heap{frame::ExpansionBudget::remainingBytes()};
        if (!r.u8v(st) || st > 2 || !readSurfaceFills(r, cage, preResolved.fills, heap)) {
            setLastError("Invalid SBF2 cells");
            return 0u;
        }
        preResolved.status = static_cast<frame::cage_resolver::ResolveStatus>(st);
    }

    std::unordered_map<uint32_t, std::vector<frame::surface_builder::EdgeSamplePoint>> edgeSamples;
    if (flags & 2u) {
        if (!readEdgeSamplesMap(r, static_cast<uint32_t>(cage.segments.size()), edgeSamples)) {
            setLastError("Malformed SBF2 edge samples");
            return 0u;
        }
    }

    if (r.pos != r.len) { setLastError("Unexpected SBF2 data"); return 0u; }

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
    if (!r.tag("SAC2")) { setLastError("Malformed SAC2 header"); return 0u; }
    frame::SplineCageData cage;
    if (!readCage(r, cage)) { setLastError("Malformed SAC2 cage"); return 0u; }

    frame::ExpansionBudget heap{frame::ExpansionBudget::remainingBytes()};
    std::vector<frame::cage_resolver::ResolvedCell> fills;
    if (!readSurfaceFills(r, cage, fills, heap)) { setLastError("Invalid SAC2 fills"); return 0u; }

    frame::source_accuracy::SourceAccuracyInput accIn{};
    accIn.cage = &cage;
    accIn.fills = &fills;

    uint8_t flags = 0;
    uint32_t edges = 0;
    if (!r.u8v(flags) || (flags & ~7u) || !r.u32v(edges) || edges != cage.segments.size() ||
        !r.canReadCount(edges, 4) || !heap.reserve(accIn.edgeSubdivs, edges)) {
        setLastError("Invalid SAC2 edge subdivisions");
        return 0u;
    }
    accIn.fpMode = (flags & 1u) ? frame::fast_patch::FastPatchMode::Organic : frame::fast_patch::FastPatchMode::Cad;
    accIn.edgeSubdivs.resize(edges);
    for (auto& n : accIn.edgeSubdivs) {
        if (!r.u32v(n)) { setLastError("Truncated SAC2 edge subdivisions"); return 0u; }
    }
    if (flags & 2u) {
        accIn.hasLocalBounds = true;
        if (!r.f64v(accIn.localBoundsMin.x) || !r.f64v(accIn.localBoundsMin.y) || !r.f64v(accIn.localBoundsMin.z) ||
            !r.f64v(accIn.localBoundsMax.x) || !r.f64v(accIn.localBoundsMax.y) || !r.f64v(accIn.localBoundsMax.z)) {
            setLastError("Malformed SAC2 local bounds");
            return 0u;
        }
    }
    if (flags & 4u) {
        if (!r.need(fills.size()) || !heap.reserve(accIn.fpCachedPlanar, fills.size())) {
            setLastError("Invalid SAC2 proof count");
            return 0u;
        }
        accIn.fpCachedPlanar.resize(fills.size());
        for (auto& proof : accIn.fpCachedPlanar) {
            if (!readCachedPlanarProof(r, proof)) {
                setLastError("Malformed SAC2 cached proof");
                return 0u;
            }
        }
    }
    if (r.pos != r.len) { setLastError("Unexpected SAC2 data"); return 0u; }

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
    using namespace frame::editor::spline_ops;
    uint8_t flags, mode;
    std::vector<uint32_t> vertices, segments, cells;
    std::vector<HandleTarget> handles;
    const auto indices = [&](std::vector<uint32_t>& out) {
        uint32_t n;
        if (!r.u32v(n) || !r.canReadCount(n, 4u)) return false;
        out.resize(n);
        if (n) std::memcpy(out.data(), r.ptr + r.pos, n * sizeof(uint32_t));
        r.pos += n * sizeof(uint32_t);
        return true;
    };
    uint32_t count;
    if (!r.tag("SDL2") || !r.u8v(flags) || (flags & ~15u) || !r.u8v(mode) || mode > 3 ||
        !indices(vertices) || !indices(segments) || !indices(cells) ||
        !r.u32v(count) || !r.canReadCount(count, 5u)) {
        setLastError("Malformed SDL2 request");
        return 0u;
    }
    handles.resize(count);
    for (auto& h : handles) { r.u32v(h.index); r.u8v(h.kind); }
    frame::SplineCageData cage;
    if (!readCage(r, cage)) { setLastError("Malformed SDL2 cage"); return 0u; }

    // Visible cells need not match authored source cells. Only the latter
    // participate in reindexing and publication of the resulting cage.
    if (!readCageCells(r, cage)) { setLastError("Malformed SDL2 cells"); return 0u; }
    const auto topology = buildCageTopology(cage);
    if (((flags & 8u) && !readCageCells(r, cage)) || r.pos != r.len) {
        setLastError("Malformed SDL2 source cells"); return 0u;
    }
    DeleteOpPlan plan;
    std::string error;
    const auto status = planSplineDelete(topology.view(), flags & 2u, flags & 4u, static_cast<ElemMode>(mode),
                                         vertices, segments, cells, handles, plan, &error);
    WireBufWriter w;
    w.tag("SDLO");
    w.u8v(static_cast<uint8_t>(status));
    if (status != Status::Ok) {
        w.str(error);
        return storeBytesResult(std::move(w.data));
    }
    const auto res = frame::spline_authoring::deleteSplineElements(cage,
        {plan.deleteVertices, plan.deleteSegments, bool(flags & 1u), plan.zeroHandles});
    w.u8v((shouldRemoveEmptyOwner(static_cast<uint32_t>(cage.segments.size())) ? 1u : 0u) |
          (plan.clearComponentSelection ? 2u : 0u));
    w.u32v(static_cast<uint32_t>(res.vertices.size()));
    for (const auto& v : res.vertices) w.str(v);
    w.u32v(static_cast<uint32_t>(res.segments.size()));
    for (const auto& s : res.segments) w.str(s);
    writeCage(w, cage);
    writeCageCells(w, cage);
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
        setLastError("Invalid Soft tangent input");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    uint32_t count;
    if (!r.tag("SST2") || !r.u32v(count) || !count || !r.canReadCount(count, 4u)) {
        setLastError("Malformed SST2 vertices"); return 0u;
    }
    std::vector<uint32_t> vertices(count);
    std::memcpy(vertices.data(), r.ptr + r.pos, count * sizeof(uint32_t));
    r.pos += count * sizeof(uint32_t);
    frame::SplineCageData cage;
    if (!readCage(r, cage) || r.pos != r.len ||
        std::ranges::any_of(vertices, [&](auto v) { return v >= cage.vertices.size(); })) {
        setLastError("Malformed SST2 cage"); return 0u;
    }
    const bool changed = frame::spline_authoring::editTangents(
        cage, vertices, frame::spline_authoring::TangentMode::Soft, 1.0);
    WireBufWriter w;
    w.tag("SSFO");
    w.u32v(changed ? static_cast<uint32_t>(cage.segments.size()) : 0u);
    if (changed) {
        // Segment order matches the borrowed host rows. No IDs or vertices on return.
        w.data.reserve(w.data.size() + cage.segments.size() * 7u * sizeof(double));
        for (const auto& edge : cage.segments) {
            w.f64v(edge.soft ? 1.0 : 0.0);
            w.f64v(edge.ha.x); w.f64v(edge.ha.y); w.f64v(edge.ha.z);
            w.f64v(edge.hb.x); w.f64v(edge.hb.y); w.f64v(edge.hb.z);
        }
    }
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
    if (!r.u32v(sc) || !r.canReadCount(sc, 4u)) { setLastError("Malformed SSQ1 segments"); return 0u; }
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
    if (!r.u32v(vc) || !r.canReadCount(vc, 29u)) { setLastError("Malformed SVL1 vertices"); return 0u; }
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
    if (!r.u32v(fc) || !r.canReadCount(fc, 5u)) { setLastError("Malformed SVL1 freeHandles"); return 0u; }
    raw.freeHandles.resize(fc);
    for (uint32_t i = 0; i < fc; ++i) {
        uint8_t vf = 0u;
        if (!r.str(raw.freeHandles[i].vertexId) || !r.u8v(vf)) { setLastError("Truncated SVL1 freeHandle"); return 0u; }
        raw.freeHandles[i].valid = (vf != 0u);
    }
    if (!r.u32v(sc) || !r.canReadCount(sc, 61u)) { setLastError("Malformed SVL1 segments"); return 0u; }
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
    if (!r.u32v(qc) || !r.canReadCount(qc, 13u)) { setLastError("Malformed SVL1 sequences"); return 0u; }
    raw.sequences.resize(qc);
    for (uint32_t i = 0; i < qc; ++i) {
        auto& q = raw.sequences[i];
        uint8_t fl = 0u;
        uint32_t sl = 0u;
        if (!r.str(q.id) || !r.u8v(fl) || !r.str(q.first) || !r.u32v(sl) || !r.canReadCount(sl, 4u)) {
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
// Shared Clearance (Closest Points & Swept Travel)
// =============================================================================

namespace {

bool readVec3d(WireBufReader& r, frame::Vec3d& v) {
    return r.f64v(v.x) && r.f64v(v.y) && r.f64v(v.z);
}

bool readMeasuredPart(WireBufReader& r, frame::editor::MeasuredPart& out,
                      const frame::clearance::ClearanceQueryPlan& plan, bool projectReadback,
                      frame::ExpansionBudget& budget) {
    using namespace frame;
    if (plan.hasDirection && !projectReadback) {
        if (!r.f64v(out.min) || !r.f64v(out.max)) return false;
        if (out.min != std::numeric_limits<double>::infinity() ||
            out.max != -std::numeric_limits<double>::infinity()) {
            if (!std::isfinite(out.min) || !std::isfinite(out.max) || out.empty()) return false;
        }
    }
    uint32_t boxes;
    if (!r.u32v(boxes)) return false;
    out.conservative = boxes != 0;
    if (plan.hasDirection) {
        if (!r.canReadCount(boxes, 22 * sizeof(double))) return false;
        for (uint32_t i = 0; i < boxes; ++i) {
            Mat4d world{};
            Vec3d lo{}, hi{};
            for (auto& v : world.m) if (!r.f64v(v)) return false;
            if (!readVec3d(r, lo) || !readVec3d(r, hi)) return false;
            clearance::projectControlBox(plan.projectionDirection, world, lo, hi, out);
        }
    }
    if (!plan.needSurfaces) {
        uint32_t lo, hi;
        if (!r.u32v(lo) || !r.u32v(hi)) return false;
        out.vertices = (uint64_t(hi) << 32) | lo;
        return true;
    }
    uint32_t count;
    if (!r.u32v(count) || !r.canReadCount(count, 3 * sizeof(uint32_t) + 16 * sizeof(double))) return false;
    struct Source { const uint8_t *pos, *idx; uint32_t vertices, indices; };
    std::vector<Source> sources;
    if ((count > 1 && !budget.reserve(sources, count)) || !budget.reserve(out.meshes, count)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        std::string id;
        frame::Mat4d world{};
        Source src{};
        if (!r.str(id, &budget)) return false;
        for (double& v : world.m) if (!r.f64v(v)) return false;
        if (!r.u32v(src.vertices)) return false;
        // UINT32_MAX positions cannot fit in a WASM packet. That marker and
        // an earlier ordinal borrow the same untransformed source blocks.
        if (src.vertices == UINT32_MAX) {
            uint32_t prev;
            if (!r.u32v(prev) || prev >= sources.size()) return false;
            src = sources[prev];
        } else {
            if (!r.canReadCount(src.vertices, 3 * sizeof(float))) return false;
            src.pos = r.ptr + r.pos;
            r.pos += size_t(src.vertices) * 3 * sizeof(float);
            if (!r.u32v(src.indices) || !r.canReadCount(src.indices, sizeof(uint32_t))) return false;
            src.idx = r.ptr + r.pos;
            r.pos += size_t(src.indices) * sizeof(uint32_t);
        }
        if (!src.vertices || src.indices < 3u || src.indices % 3u ||
            src.vertices > std::vector<Vec3d>().max_size() ||
            !budget.take(uint64_t(src.vertices) * sizeof(Vec3d))) return false;
        if (count > 1) sources.push_back(src);
        out.vertices += src.vertices;
        out.appendSurface(std::move(id), src.pos, src.vertices, src.idx, src.indices, world, 1.0,
                          projectReadback ? &plan.projectionDirection : nullptr);
    }
    return true;
}

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_clearance_measure_v1(uint32_t handle, const uint8_t* data, uint32_t len) {
    setLastError("");
    auto* slot = clearancePlanSlot(handle);
    if (!slot || !*slot) { setLastError("Missing clearance plan"); return 0; }
    auto plan = std::move(*slot); // Single-use, including rejected readbacks.
    if (!data || !readableRange(data, len)) { setLastError("Invalid clearance input"); return 0; }
    WireBufReader r{data, len};
    frame::editor::MeasuredPart a, b;
    frame::ExpansionBudget budget{plan->needSurfaces ? frame::ExpansionBudget::remainingBytes() : 0};
    uint8_t projectReadback;
    if (!r.tag("CLM1") || !r.u8v(projectReadback) || projectReadback > 1 ||
        (projectReadback && !(plan->needSurfaces && plan->hasDirection)) ||
        !readMeasuredPart(r, a, *plan, projectReadback != 0, budget) ||
        !readMeasuredPart(r, b, *plan, projectReadback != 0, budget) || r.pos != r.len) {
        setLastError("Invalid clearance readback");
        return 0;
    }
    const bool wantDeviation = plan->resolvedMode == frame::clearance::QueryMode::Deviation;
    const size_t fields = 8u + (plan->hasDirection ? 16u : 0u) +
                          (plan->needSurfaces ? 24u : 0u) +
                          (plan->wantSweep ? 38u : 0u) +
                          (wantDeviation ? 20u : 0u);
    using frame::editor::MissingPart;
    if (plan->wantSweep && plan->maxContacts > 1u) {
        auto result = frame::editor::measureGap(*plan, a, b, frame::editor::reply::Record(24u), [](auto&, bool) {});
        if (result.missing != MissingPart::None) {
            setLastError(result.missing == MissingPart::From ? "NO_GEOMETRY:from" : "NO_GEOMETRY:to");
            return 0;
        }
        std::vector<uint8_t> tape;
        if (!frame::hash::flattenFrameValueToTape(result.fields, tape)) {
            setLastError("Failed to encode clearance result");
            return 0;
        }
        return storeBytesResult(std::move(tape));
    }
    auto result = frame::editor::measureGap(*plan, a, b, frame::hash::FrameRecordTape(fields), [](auto&, bool) {});
    if (result.missing != MissingPart::None) {
        setLastError(result.missing == MissingPart::From ? "NO_GEOMETRY:from" : "NO_GEOMETRY:to");
        return 0;
    }
    return storeBytesResult(std::move(result.fields));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_extrude_v1(const uint8_t* inPtr, uint32_t inLen) {
    setLastError("");
    if (!inPtr || !readableRange(inPtr, inLen, 1u, 1u)) {
        setLastError("Invalid splineExtrude input");
        return 0u;
    }
    WireBufReader r{inPtr, inLen, 0u};
    uint8_t flags = 0u, p1 = 0u, p2 = 0u, p3 = 0u;
    frame::Vec3d shift{};
    if (!r.tag("SEX1") || !r.u8v(flags) || !r.u8v(p1) || !r.u8v(p2) || !r.u8v(p3) ||
        !readVec3d(r, shift)) {
        setLastError("Malformed SEX1 header");
        return 0u;
    }
    frame::SplineCageData cage{};
    if (!readCage(r, cage, nullptr) || !readCageCells(r, cage)) {
        setLastError("Malformed SEX1 cage");
        return 0u;
    }
    auto readU32List = [&](std::vector<uint32_t>& out) -> bool {
        uint32_t n = 0u;
        if (!r.u32v(n) || !r.canReadCount(n, 4u)) return false;
        out.resize(n);
        for (uint32_t i = 0; i < n; ++i) if (!r.u32v(out[i])) return false;
        return true;
    };
    std::vector<uint32_t> selV, selS, selC;
    if (!readU32List(selV) || !readU32List(selS) || !readU32List(selC) || r.pos != r.len) {
        setLastError("Malformed SEX1 selection lists");
        return 0u;
    }

    frame::editor::spline_ops::SplineCopyExtrudeArgs args{};
    args.extrude    = (flags & 1u) != 0u;
    args.vertexMode = (flags & 2u) != 0u;
    args.hasShift   = (flags & 4u) != 0u;
    args.shiftLocal = shift;
    args.selVerts   = selV;
    args.selSegs    = selS;
    args.selCells   = selC;

    frame::editor::spline_ops::SplineExtrudeResult res{};
    std::string err;
    const auto st = frame::editor::spline_ops::applySplineCopyOrExtrude(cage, args, res, &err);

    WireBufWriter w;
    w.tag("SEXO");
    w.u32v(static_cast<uint32_t>(st));
    w.u8v(res.changed ? 1u : 0u);
    w.str(err);
    writeCage(w, cage);
    writeCageCells(w, cage);
    w.u32v(res.railCount);
    w.u32v(static_cast<uint32_t>(res.edgeCopies.size()));
    for (const auto& [origId, copyId] : res.edgeCopies) {
        w.str(origId);
        w.str(copyId);
    }
    w.u32v(static_cast<uint32_t>(res.capEdges.size()));
    for (const auto& id : res.capEdges) w.str(id);
    w.u32v(static_cast<uint32_t>(res.nextSelection.size()));
    for (const auto& id : res.nextSelection) w.str(id);
    return storeBytesResult(std::move(w.data));
}
