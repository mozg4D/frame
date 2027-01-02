#include "frame_wasm_abi.hpp"
#include "frame_core_id.hpp"

#include "core/types.hpp"
#include "core/expansion_budget.hpp"
#include "core/sha256.hpp"
#include <algorithm>
#include <cstring>
#include <limits>
#include <type_traits>
#include "geometry/clearance_kernel.hpp"
#include "geometry/procedural_plants.hpp"
#include "geometry/unite_kernel.hpp"
#include "io/web_io.hpp"
#include "io/polygon_import.hpp"

#include <cstdlib>
#include <cmath>
#include <memory>
#include <unordered_map>
#include <vector>

namespace frame::wasm_abi {

namespace {

std::string gLastError;
uint32_t gNextHandle = 1u;

struct BytesSlot {
    std::vector<uint8_t> bytes;
    std::unique_ptr<io::GltfDocument> gltf;
    std::unique_ptr<io::PolygonInput> polygon;
    std::unique_ptr<clearance::ClearanceQueryPlan> clearancePlan;
};

struct WebPlantSlot {
    plants::WebPlantResult plant;
    WasmWebPlantHeader     header{};
};

std::unordered_map<uint32_t, BytesSlot>                             gBytes;
std::unordered_map<uint32_t, std::unique_ptr<WebPlantSlot>>         gWebPlants;

inline uint32_t ptrToU32(const void* p) {
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p));
}

} // namespace

void setLastError(std::string msg) {
    gLastError = std::move(msg);
}

uint32_t storeBytesResult(std::vector<uint8_t>&& bytes) {
    // A long-lived readback or file lease may survive a wrap of the shared counter.
    for (;;) {
        const uint32_t h = gNextHandle++;
        if (!h) continue;
        const auto [it, inserted] = gBytes.try_emplace(h);
        if (!inserted) continue;
        it->second.bytes = std::move(bytes);
        return h;
    }
}

std::unique_ptr<io::GltfDocument>* gltfDocumentSlot(uint32_t handle) {
    auto it = gBytes.find(handle);
    return it == gBytes.end() ? nullptr : &it->second.gltf;
}

std::unique_ptr<io::PolygonInput>* polygonInputSlot(uint32_t handle) {
    auto it = gBytes.find(handle);
    return it == gBytes.end() ? nullptr : &it->second.polygon;
}

std::unique_ptr<clearance::ClearanceQueryPlan>* clearancePlanSlot(uint32_t handle) {
    auto it = gBytes.find(handle);
    return it == gBytes.end() ? nullptr : &it->second.clearancePlan;
}

} // namespace frame::wasm_abi

using namespace frame;
using namespace frame::wasm_abi;

// =============================================================================
// Core Memory & Diagnostics
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_abi_version() {
    return kAbiVersion;
}

// Keep the fixed-size stream state with its caller. Interrupted exports
// leave no digest handles or retained buffers in the module.
FRAME_WASM_EXPORT uint32_t frame_wasm_sha256_update(
    const u8* state, u32 stateLen, const u8* bytes, u32 len, u32 finish) {
    static_assert(std::is_trivially_copyable_v<Sha256>);
    if ((stateLen && (stateLen != sizeof(Sha256) || !readableRange(state, stateLen, 1u))) ||
        (len && !readableRange(bytes, len, 1u)) || finish > 1u) {
        setLastError("Invalid SHA-256 buffer");
        return 0;
    }
    Sha256 hash;
    if (stateLen) std::memcpy(&hash, state, stateLen);
    hash.update({bytes, len});
    if (finish) {
        const auto text = hash.hex();
        return storeBytesResult({text.begin(), text.end()});
    }
    std::vector<u8> out(sizeof(hash));
    std::memcpy(out.data(), &hash, out.size());
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT const char* frame_wasm_core_source_id() {
    return frame::coreSourceId;
}

FRAME_WASM_EXPORT void* frame_wasm_alloc(uint32_t bytes) {
    return std::malloc(bytes > 0 ? bytes : 1u);
}

FRAME_WASM_EXPORT void frame_wasm_free(void* ptr) {
    std::free(ptr);
}

FRAME_WASM_EXPORT const char* frame_wasm_last_error_ptr() {
    return gLastError.c_str();
}

FRAME_WASM_EXPORT uint32_t frame_wasm_last_error_len() {
    return static_cast<uint32_t>(gLastError.size());
}

FRAME_WASM_EXPORT const uint8_t* frame_wasm_bytes_ptr(uint32_t handle) {
    auto it = gBytes.find(handle);
    return (it != gBytes.end() && !it->second.bytes.empty()) ? it->second.bytes.data() : nullptr;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_bytes_len(uint32_t handle) {
    auto it = gBytes.find(handle);
    return it != gBytes.end() ? static_cast<uint32_t>(it->second.bytes.size()) : 0u;
}

FRAME_WASM_EXPORT void frame_wasm_bytes_free(uint32_t handle) {
    gBytes.erase(handle);
}

// =============================================================================
// Geometry Kernels
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_plant_admit_v1(
    uint32_t preset, double heightMm, double trunks, double branching, double coniferShape,
    double growth, double density, uint32_t seed, double spread, double crookedness, double trunkThickness) {
    if (preset >= static_cast<uint32_t>(plants::PlantPreset::Count) ||
        !(trunks >= 1.0 && trunks <= UINT32_MAX && std::floor(trunks) == trunks)) return 0;
    plants::PlantParams p;
    p.preset = static_cast<plants::PlantPreset>(preset);
    p.heightMm = heightMm;
    p.trunks = static_cast<u32>(trunks);
    p.branching = branching;
    p.coniferShape = coniferShape;
    p.growth = growth;
    p.density = density;
    p.seed = seed;
    p.spread = spread;
    p.crookedness = crookedness;
    p.trunkThickness = trunkThickness;
    return plants::plantExpansionFits(p);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_plant_build_web(
    uint32_t preset, uint32_t seed, uint32_t trunks, uint32_t withPreview,
    double heightMm, double spread, double coniferShape, double branching,
    double crookedness, double trunkThickness, double growth, double dayOfYear,
    double twigThickness, double density, double leafSlenderness, double unitScale) {
    gLastError.clear();
    const auto p = (preset < static_cast<uint32_t>(plants::PlantPreset::Count))
                       ? static_cast<plants::PlantPreset>(preset)
                       : plants::PlantPreset::Oak;
    plants::PlantParams params = plants::defaultPlantParams(p, unitScale > 0.0 ? unitScale : 1.0);
    params.seed            = seed;
    params.trunks          = trunks;
    params.heightMm        = heightMm;
    params.spread          = spread;
    params.coniferShape    = coniferShape;
    params.branching       = branching;
    params.crookedness     = crookedness;
    params.trunkThickness  = trunkThickness;
    params.growth          = growth;
    params.dayOfYear       = dayOfYear;
    params.twigThickness   = twigThickness;
    params.density         = density;
    params.leafSlenderness = leafSlenderness;

    auto slot = std::make_unique<WebPlantSlot>();
    if (!plants::generateProceduralPlantWeb(params, withPreview != 0u, slot->plant)) {
        setLastError("Procedural Web plant generation failed");
        return 0u;
    }
    WasmWebPlantHeader& h = slot->header;
    h.vertexCount       = slot->plant.vertexCount;
    h.triCount          = slot->plant.triCount;
    h.woodTriCount      = slot->plant.woodTriCount;
    h.previewFloatCount = static_cast<uint32_t>(slot->plant.preview.size());
    h.flags             = (slot->plant.empty ? 1u : 0u) | (slot->plant.hasPreview ? 2u : 0u);
    h.verticesPtr       = slot->plant.vertices.empty() ? 0u : ptrToU32(slot->plant.vertices.data());
    h.indicesPtr        = slot->plant.indices.empty()  ? 0u : ptrToU32(slot->plant.indices.data());
    h.uvPtr             = slot->plant.uv.empty()       ? 0u : ptrToU32(slot->plant.uv.data());
    h.previewPtr        = slot->plant.preview.empty()  ? 0u : ptrToU32(slot->plant.preview.data());
    h.diameter          = slot->plant.diameter;

    const uint32_t handle = gNextHandle++;
    gWebPlants.emplace(handle, std::move(slot));
    return handle;
}

FRAME_WASM_EXPORT const WasmWebPlantHeader* frame_wasm_plant_web_header(uint32_t handle) {
    const auto it = gWebPlants.find(handle);
    return it != gWebPlants.end() ? &it->second->header : nullptr;
}

FRAME_WASM_EXPORT void frame_wasm_plant_web_free(uint32_t handle) {
    gWebPlants.erase(handle);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_plant_bark_pixels() {
    gLastError.clear();
    std::vector<u8> color, normal;
    plants::generateProceduralBarkPixels(color, normal);
    std::vector<u8> packed;
    packed.reserve(color.size() + normal.size());
    packed.insert(packed.end(), color.begin(), color.end());
    packed.insert(packed.end(), normal.begin(), normal.end());
    return storeBytesResult(std::move(packed));
}

// =============================================================================
// Shared Unite kernel ABI
// =============================================================================

// Unified Unite worker prepare: Float64 AABB, Floating Origin rebase threshold,
// reflection winding flip, Float64->Float32 soup transform, plus optional full
// unite_kernel::prepare + unite_kernel::prepare_raster when bindingBytes > 0.
FRAME_WASM_EXPORT uint32_t frame_wasm_unite_prepare_v1(
    const float* positions, uint32_t posFloatCount,
    const uint32_t* indices, uint32_t indexCount,
    const WasmUnitePartDesc* parts, uint32_t partCount,
    uint32_t resolution, uint32_t bindingBytes) {
    setLastError("");
    if ((posFloatCount % 3u) != 0u ||
        !readableRange(positions, posFloatCount, sizeof(float), alignof(float)) ||
        !readableRange(indices, indexCount, sizeof(uint32_t), alignof(uint32_t)) ||
        !readableRange(parts, partCount, sizeof(WasmUnitePartDesc), alignof(WasmUnitePartDesc))) {
        setLastError("Invalid polygon coordinates");
        return 0u;
    }

    const uint32_t totalVerts = posFloatCount / 3u;
    uint64_t totalFaces64 = 0u;
    uint32_t maxPartVerts = 0u;
    for (uint32_t pi = 0u; pi < partCount; ++pi) {
        const auto& p = parts[pi];
        if (p.iCount < 3u) continue;
        if ((p.iCount % 3u) != 0u ||
            p.vOffset > totalVerts || p.vCount > totalVerts - p.vOffset ||
            p.iOffset > indexCount || p.iCount > indexCount - p.iOffset) {
            setLastError("Invalid polygon coordinates");
            return 0u;
        }
        totalFaces64 += p.iCount / 3u;
        if (totalFaces64 > UINT32_MAX) {
            setLastError("Unite exceeds grid precision, memory or GPU buffer capacity");
            return 0u;
        }
        if (p.vCount > maxPartVerts) maxPartVerts = p.vCount;
    }
    const uint32_t inputFaces = static_cast<uint32_t>(totalFaces64);

    // Pass 1: Float64 mm bounds for Floating Origin decision before narrowing to Float32.
    double bboxLo[3] = {
        std::numeric_limits<double>::infinity(),
        std::numeric_limits<double>::infinity(),
        std::numeric_limits<double>::infinity(),
    };
    double bboxHi[3] = {
        -std::numeric_limits<double>::infinity(),
        -std::numeric_limits<double>::infinity(),
        -std::numeric_limits<double>::infinity(),
    };
    bool hasVert = false;
    for (uint32_t pi = 0u; pi < partCount; ++pi) {
        const auto& p = parts[pi];
        if (p.iCount < 3u) continue;
        const float* pos = positions + static_cast<size_t>(p.vOffset) * 3u;
        const double* m = p.worldMat;
        for (uint32_t vi = 0u; vi < p.vCount; ++vi) {
            const double x = static_cast<double>(pos[static_cast<size_t>(vi) * 3u + 0u]);
            const double y = static_cast<double>(pos[static_cast<size_t>(vi) * 3u + 1u]);
            const double z = static_cast<double>(pos[static_cast<size_t>(vi) * 3u + 2u]);
            for (int k = 0; k < 3; ++k) {
                const double v = m[k] * x + m[k + 4] * y + m[k + 8] * z + m[k + 12];
                if (!std::isfinite(v)) {
                    setLastError("Invalid polygon coordinates");
                    return 0u;
                }
                if (v < bboxLo[k]) bboxLo[k] = v;
                if (v > bboxHi[k]) bboxHi[k] = v;
            }
            hasVert = true;
        }
    }

    const double extentMm = hasVert
        ? std::max({bboxHi[0] - bboxLo[0], bboxHi[1] - bboxLo[1], bboxHi[2] - bboxLo[2]})
        : 0.0;
    const double approxCellMm = resolution > 0u
        ? (extentMm / static_cast<double>(resolution))
        : std::numeric_limits<double>::infinity();
    const double maxAbsMm = hasVert
        ? std::max({std::abs(bboxLo[0]), std::abs(bboxHi[0]),
                    std::abs(bboxLo[1]), std::abs(bboxHi[1]),
                    std::abs(bboxLo[2]), std::abs(bboxHi[2])})
        : 0.0;
    const bool needsRebase = std::isfinite(approxCellMm) && approxCellMm > 0.0 &&
        (maxAbsMm * 1.1920928955078125e-7 > approxCellMm * 1e-3);
    const double rebaseOrigin[3] = {
        needsRebase ? (bboxLo[0] * 0.5 + bboxHi[0] * 0.5) : 0.0,
        needsRebase ? (bboxLo[1] * 0.5 + bboxHi[1] * 0.5) : 0.0,
        needsRebase ? (bboxLo[2] * 0.5 + bboxHi[2] * 0.5) : 0.0,
    };
    if (!std::isfinite(rebaseOrigin[0]) || !std::isfinite(rebaseOrigin[1]) || !std::isfinite(rebaseOrigin[2])) {
        setLastError("Invalid polygon coordinates");
        return 0u;
    }

    const uint64_t soupBytes = static_cast<uint64_t>(inputFaces) * 3u * sizeof(unite_kernel::V);
    const uint64_t levelBytes = bindingBytes > 0u ? static_cast<uint64_t>(inputFaces) * sizeof(uint32_t) : 0u;
    const uint64_t tempVertBytes = static_cast<uint64_t>(maxPartVerts) * sizeof(unite_kernel::V);
    if (soupBytes > std::vector<uint8_t>{}.max_size() - sizeof(WasmUnitePrepareHeader) ||
        !ExpansionBudget{ExpansionBudget::remainingBytes()}.take(soupBytes + levelBytes + tempVertBytes)) {
        setLastError("Unite exceeds grid precision, memory or GPU buffer capacity");
        return 0u;
    }

    // Pass 2: Float64 vertex transform into rebased Float32 triangle soup with reflection flip.
    std::vector<unite_kernel::V> soup(static_cast<size_t>(inputFaces) * 3u);
    std::vector<unite_kernel::V> transformed;
    transformed.reserve(maxPartVerts);
    size_t outCursor = 0u;
    for (uint32_t pi = 0u; pi < partCount; ++pi) {
        const auto& p = parts[pi];
        if (p.iCount < 3u) continue;
        const double* m = p.worldMat;
        const double det = m[0] * (m[5] * m[10] - m[6] * m[9])
                         - m[4] * (m[1] * m[10] - m[2] * m[9])
                         + m[8] * (m[1] * m[6]  - m[2] * m[5]);
        const bool flipped = det < 0.0;
        const double tx = m[12] - rebaseOrigin[0];
        const double ty = m[13] - rebaseOrigin[1];
        const double tz = m[14] - rebaseOrigin[2];
        if (!std::isfinite(tx) || !std::isfinite(ty) || !std::isfinite(tz)) {
            setLastError("Invalid polygon coordinates");
            return 0u;
        }
        const float* pos = positions + static_cast<size_t>(p.vOffset) * 3u;
        transformed.resize(p.vCount);
        for (uint32_t vi = 0u; vi < p.vCount; ++vi) {
            const double x = static_cast<double>(pos[static_cast<size_t>(vi) * 3u + 0u]);
            const double y = static_cast<double>(pos[static_cast<size_t>(vi) * 3u + 1u]);
            const double z = static_cast<double>(pos[static_cast<size_t>(vi) * 3u + 2u]);
            const double vx = m[0] * x + m[4] * y + m[8] * z + tx;
            const double vy = m[1] * x + m[5] * y + m[9] * z + ty;
            const double vz = m[2] * x + m[6] * y + m[10] * z + tz;
            if (!std::isfinite(vx) || !std::isfinite(vy) || !std::isfinite(vz)) {
                setLastError("Invalid polygon coordinates");
                return 0u;
            }
            const float fx = static_cast<float>(vx);
            const float fy = static_cast<float>(vy);
            const float fz = static_cast<float>(vz);
            if (!std::isfinite(fx) || !std::isfinite(fy) || !std::isfinite(fz)) {
                setLastError("Invalid polygon coordinates");
                return 0u;
            }
            transformed[vi] = {fx, fy, fz};
        }
        const uint32_t* idx = indices + p.iOffset;
        for (uint32_t i = 0u; i < p.iCount; i += 3u) {
            const uint32_t i0 = idx[i + 0u];
            const uint32_t i1 = idx[i + (flipped ? 2u : 1u)];
            const uint32_t i2 = idx[i + (flipped ? 1u : 2u)];
            if (i0 >= p.vCount || i1 >= p.vCount || i2 >= p.vCount) {
                setLastError("Invalid polygon coordinates");
                return 0u;
            }
            soup[outCursor++] = transformed[i0];
            soup[outCursor++] = transformed[i1];
            soup[outCursor++] = transformed[i2];
        }
    }
    std::vector<unite_kernel::V>().swap(transformed);

    WasmUnitePrepareHeader hdr{};
    hdr.magic = 0x31504E55u;
    hdr.flags = (needsRebase ? 1u : 0u) | (hasVert ? 4u : 0u);
    hdr.inputFaces = inputFaces;
    hdr.retainedFaces = inputFaces;
    hdr.rangesOffset = static_cast<uint32_t>(sizeof(WasmUnitePrepareHeader));
    hdr.rebaseOrigin[0] = rebaseOrigin[0];
    hdr.rebaseOrigin[1] = rebaseOrigin[1];
    hdr.rebaseOrigin[2] = rebaseOrigin[2];
    if (hasVert) {
        for (int k = 0; k < 3; ++k) {
            hdr.bboxLo[k] = bboxLo[k];
            hdr.bboxHi[k] = bboxHi[k];
        }
    }

    std::vector<uint32_t> levels;
    if (bindingBytes > 0u) {
        levels.assign(inputFaces, 0u);
        unite_kernel::V dummyV{};
        uint32_t dummyL = 0u;
        double cellSize = 0.0;
        const int status = unite_kernel::prepare(
            inputFaces ? soup.data() : &dummyV, inputFaces,
            inputFaces ? levels.data() : &dummyL,
            hdr.stats, resolution, &cellSize);
        if (status != 0) {
            setLastError(status == -3 ? "Ambiguous shell nesting" : "Invalid polygon coordinates");
            return 0u;
        }
        hdr.cellSize = cellSize;
        hdr.retainedFaces = hdr.stats[0];
        if (hdr.retainedFaces > 0u) {
            unite_kernel::RasterLayout layout{};
            if (!unite_kernel::prepare_raster(
                    soup.data(), hdr.retainedFaces, levels.data(),
                    resolution, cellSize, bindingBytes, layout)) {
                setLastError("Unite exceeds grid precision, memory or GPU buffer capacity");
                return 0u;
            }
            hdr.flags |= 2u;
            hdr.dims[0] = layout.dims[0];
            hdr.dims[1] = layout.dims[1];
            hdr.dims[2] = layout.dims[2];
            hdr.fp = layout.fp;
            hdr.gridOrigin[0] = layout.origin[0];
            hdr.gridOrigin[1] = layout.origin[1];
            hdr.gridOrigin[2] = layout.origin[2];
            hdr.invCellSize = layout.inv;
            hdr.maxDepth = layout.slab.depth;
            hdr.maxHermiteRecords = layout.slab.hermiteRecords;
            hdr.rangeCount = layout.rangeCount;
        }
    }

    const uint64_t rangesBytes = static_cast<uint64_t>(hdr.rangeCount) * sizeof(uint32_t);
    const uint64_t triBytes = static_cast<uint64_t>(hdr.retainedFaces) * 3u * sizeof(unite_kernel::V);
    const uint64_t totalOutBytes = static_cast<uint64_t>(sizeof(WasmUnitePrepareHeader)) + rangesBytes + triBytes;
    if (totalOutBytes > UINT32_MAX || totalOutBytes > std::vector<uint8_t>{}.max_size() ||
        !ExpansionBudget{ExpansionBudget::remainingBytes()}.take(totalOutBytes)) {
        setLastError("Unite exceeds grid precision, memory or GPU buffer capacity");
        return 0u;
    }

    hdr.trianglesOffset = static_cast<uint32_t>(sizeof(WasmUnitePrepareHeader) + rangesBytes);
    std::vector<uint8_t> out(static_cast<size_t>(totalOutBytes));
    std::memcpy(out.data(), &hdr, sizeof(hdr));
    if (hdr.rangeCount > 0u) {
        std::memcpy(out.data() + hdr.rangesOffset, levels.data(), static_cast<size_t>(rangesBytes));
    }
    std::vector<uint32_t>().swap(levels);
    if (hdr.retainedFaces > 0u) {
        std::memcpy(out.data() + hdr.trianglesOffset, soup.data(), static_cast<size_t>(triBytes));
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT int frame_wasm_unite_admit_v1(
    uint32_t resolution, double dx, double dy, double dz, uint32_t bindingBytes) {
    return unite_kernel::grid_fits(resolution, dx, dy, dz, bindingBytes);
}

FRAME_WASM_EXPORT unite_kernel::Surface* frame_wasm_unite_begin_surface() {
    return unite_kernel::begin_surface();
}

FRAME_WASM_EXPORT void frame_wasm_unite_end_surface(unite_kernel::Surface* s) {
    unite_kernel::end_surface(s);
}

FRAME_WASM_EXPORT void frame_wasm_unite_surface_counts(const unite_kernel::Surface* s, uint32_t* stats) {
    unite_kernel::surface_counts(s, stats);
}

FRAME_WASM_EXPORT void frame_wasm_unite_perimeter_counts(const unite_kernel::Surface* s, uint32_t* p) {
    unite_kernel::perimeter_counts(s, p);
}

FRAME_WASM_EXPORT unite_kernel::V* frame_wasm_unite_surface_vertices(unite_kernel::Surface* s) {
    return unite_kernel::surface_vertices_mut(s);
}

FRAME_WASM_EXPORT uint32_t* frame_wasm_unite_surface_indices(unite_kernel::Surface* s) {
    return unite_kernel::surface_indices_mut(s);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_unite_resize_surface(unite_kernel::Surface* s, uint32_t points, uint32_t indices) {
    return unite_kernel::resize_surface(s, points, indices);
}

FRAME_WASM_EXPORT void frame_wasm_unite_finish_surface(unite_kernel::Surface* s, double pitch, uint32_t* stats) {
    unite_kernel::finish_surface(s, pitch, stats);
}

FRAME_WASM_EXPORT int frame_wasm_unite_contour_slab(
    unite_kernel::Surface* s, const int16_t* field, int nx, int ny, int nz, int firstZ,
    double ox, double oy, double oz, double pitch, unsigned optimize,
    const double* xs, const double* ys, const double* zs) {
    return unite_kernel::contour_slab(s, field, nx, ny, nz, firstZ, ox, oy, oz, pitch, optimize, xs, ys, zs);
}

FRAME_WASM_EXPORT unite_kernel::Volume* frame_wasm_unite_begin_volume(int x, int y, int z) {
    return unite_kernel::begin_volume(x, y, z);
}

FRAME_WASM_EXPORT void frame_wasm_unite_end_volume(unite_kernel::Volume* v) {
    unite_kernel::end_volume(v);
}

FRAME_WASM_EXPORT void frame_wasm_unite_volume_slab(
    unite_kernel::Volume* v, const int16_t* field, int first, int layers) {
    unite_kernel::volume_slab(v, field, first, layers);
}

FRAME_WASM_EXPORT int frame_wasm_unite_begin_filter(unite_kernel::Volume* v, double radius) {
    return unite_kernel::begin_filter(v, radius);
}

FRAME_WASM_EXPORT int frame_wasm_unite_filter_tile(
    unite_kernel::Volume* v, int x, int y, int z, int w, int h, int d, int pad, int16_t* dst) {
    return unite_kernel::filter_tile(v, x, y, z, w, h, d, pad, dst);
}

FRAME_WASM_EXPORT void frame_wasm_unite_accept_filter_tile(
    unite_kernel::Volume* v, int x, int y, int z, int w, int h, int d, const int16_t* src) {
    unite_kernel::accept_filter_tile(v, x, y, z, w, h, d, src);
}

FRAME_WASM_EXPORT void frame_wasm_unite_finish_filter(unite_kernel::Volume* v) {
    unite_kernel::finish_filter(v);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_unite_volume_bytes(const unite_kernel::Volume* v) {
    return static_cast<uint32_t>(unite_kernel::volume_bytes(v));
}

FRAME_WASM_EXPORT int frame_wasm_unite_contour_volume(
    unite_kernel::Surface* s, const unite_kernel::Volume* v,
    double ox, double oy, double oz, double pitch, unsigned optimization) {
    return unite_kernel::contour_volume(s, v, ox, oy, oz, pitch, optimization);
}

FRAME_WASM_EXPORT unsigned frame_wasm_unite_refine_contour(
    unite_kernel::Surface* s, const unite_kernel::Volume* volume,
    double ox, double oy, double oz, double pitch, unsigned percent, uint32_t* regionCounts) {
    return unite_kernel::refine_contour(s, volume, ox, oy, oz, pitch, percent, regionCounts);
}

FRAME_WASM_EXPORT void frame_wasm_unite_volume_ingest_hermite(
    unite_kernel::Volume* v, const uint32_t* words, uint32_t wordCount, int overflow) {
    unite_kernel::volume_ingest_hermite(v, words, wordCount, overflow);
}

FRAME_WASM_EXPORT int frame_wasm_unite_volume_hermite_overflow(const unite_kernel::Volume* v) {
    return unite_kernel::volume_hermite_overflow(v);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_unite_prepare_hermite(
    unite_kernel::Volume* v, double ox, double oy, double oz, double pitch) {
    return unite_kernel::prepare_hermite(v, ox, oy, oz, pitch);
}

FRAME_WASM_EXPORT const float* frame_wasm_unite_hermite_qef_data(const unite_kernel::Volume* v) {
    return unite_kernel::hermite_qef_data(v);
}

FRAME_WASM_EXPORT const uint32_t* frame_wasm_unite_hermite_qef_meta(const unite_kernel::Volume* v) {
    return unite_kernel::hermite_qef_meta(v);
}

FRAME_WASM_EXPORT int frame_wasm_unite_finish_hermite(
    unite_kernel::Volume* v, unite_kernel::Surface* s, const float* solved,
    double ox, double oy, double oz, double pitch,
    unsigned optimize, int fast, uint32_t* outMetrics) {
    return unite_kernel::finish_hermite(v, s, solved, ox, oy, oz, pitch, optimize, fast, outMetrics);
}

FRAME_WASM_EXPORT int frame_wasm_unite_volume_begin_restore(unite_kernel::Volume* v, int* outWorkingDims) {
    return unite_kernel::volume_begin_restore(v, outWorkingDims);
}

FRAME_WASM_EXPORT const int32_t* frame_wasm_unite_volume_restore_base_packed(const unite_kernel::Volume* v) {
    return unite_kernel::volume_restore_base_packed(v);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_unite_volume_restore_base_len(const unite_kernel::Volume* v) {
    return unite_kernel::volume_restore_base_len(v);
}

FRAME_WASM_EXPORT const int32_t* frame_wasm_unite_volume_restore_smooth_packed(const unite_kernel::Volume* v) {
    return unite_kernel::volume_restore_smooth_packed(v);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_unite_volume_restore_smooth_len(const unite_kernel::Volume* v) {
    return unite_kernel::volume_restore_smooth_len(v);
}

FRAME_WASM_EXPORT int frame_wasm_unite_volume_restore_tile(
    unite_kernel::Volume* v, int x, int y, int z, int w, int h, int d, int16_t* dst) {
    return unite_kernel::volume_restore_tile(v, x, y, z, w, h, d, dst);
}

FRAME_WASM_EXPORT void frame_wasm_unite_volume_finish_restore(unite_kernel::Volume* v) {
    unite_kernel::volume_finish_restore(v);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_unite_relax_input(
    u32 n, const u32* indices, u32 count, const u8* classes, const u8* locks,
    const u32* edges, const u32* flags, u32 edgeCount, const float* stepCaps) {
    if (!readableRange(indices, count, sizeof(u32), alignof(u32)) ||
        (classes && !readableRange(classes, n, 1)) || (locks && !readableRange(locks, n, 1)) ||
        !readableRange(edges, edgeCount, 2 * sizeof(u32), alignof(u32)) ||
        !readableRange(flags, edgeCount, sizeof(u32), alignof(u32)) ||
        (stepCaps && !readableRange(stepCaps, n, sizeof(float), alignof(float)))) {
        setLastError("Invalid relaxation buffers");
        return 0;
    }
    unite_kernel::RelaxInput input;
    if (const char* error = unite_kernel::build_relax_input(input, n, {indices, count}, classes, locks,
            true, {edges, size_t(edgeCount) * 2}, {flags, edgeCount}, stepCaps)) {
        setLastError(error);
        return 0;
    }
    return storeBytesResult(std::move(input.bytes));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_unite_prepare_relax(
    unite_kernel::Volume* v, const float* vertices, uint32_t nv, const uint32_t* indices, uint32_t ni,
    const uint8_t* vertexClass, double smoothing, double pitch) {
    if (!readableRange(vertices, nv, 3 * sizeof(float), alignof(float)) ||
        !readableRange(indices, ni, sizeof(u32), alignof(u32)) ||
        (vertexClass && !readableRange(vertexClass, nv, 1))) return 0;
    return unite_kernel::prepare_relax(v, vertices, nv, indices, ni, vertexClass, smoothing, pitch);
}

FRAME_WASM_EXPORT const uint8_t* frame_wasm_unite_relax_vertex_class(const unite_kernel::Volume* v) {
    return unite_kernel::relax_vertex_class(v);
}

FRAME_WASM_EXPORT const uint8_t* frame_wasm_unite_relax_vertex_locks(const unite_kernel::Volume* v) {
    return unite_kernel::relax_vertex_locks(v);
}

FRAME_WASM_EXPORT const int32_t* frame_wasm_unite_relax_packed_field(const unite_kernel::Volume* v) {
    return unite_kernel::relax_packed_field(v);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_unite_relax_packed_field_len(const unite_kernel::Volume* v) {
    return unite_kernel::relax_packed_field_len(v);
}
