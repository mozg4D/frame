#include "frame_wasm_abi.hpp"
#include "frame_core_id.hpp"

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/cad_generators.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/mesh_boolean.hpp"
#include "geometry/procedural_plants.hpp"
#include "geometry/unite_kernel.hpp"
#include "io/web_io.hpp"

#include <cstdlib>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <unordered_map>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/heap.h>
#define FRAME_WASM_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define FRAME_WASM_EXPORT extern "C"
#endif

static_assert(sizeof(frame::Vec2f) == 8, "Vec2f must be tightly packed 2xf32");
static_assert(sizeof(frame::Vec3f) == 12, "Vec3f must be tightly packed 3xf32");
static_assert(sizeof(frame::Vec4f) == 16, "Vec4f must be tightly packed 4xf32");

namespace frame::wasm_abi {

namespace {

std::string gLastError;
uint32_t gNextHandle = 1u;

struct BytesSlot {
    std::vector<uint8_t> bytes;
    std::unique_ptr<io::GltfDocument> gltf;
};

struct MeshSlot {
    CanonicalMesh  mesh;
    WasmMeshHeader header{};
};

struct WebPlantSlot {
    plants::WebPlantResult plant;
    WasmWebPlantHeader     header{};
};

std::unordered_map<uint32_t, std::unique_ptr<MeshSlot>>             gMeshes;
std::unordered_map<uint32_t, BytesSlot>                             gBytes;
std::unordered_map<uint32_t, std::unique_ptr<WebPlantSlot>>         gWebPlants;

inline uint32_t ptrToU32(const void* p) {
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p));
}

bool readableInputRange(const void* ptr, size_t count, size_t width, size_t alignment = 1u) {
    if (!ptr) return count == 0u;
    if (count > std::numeric_limits<size_t>::max() / width) return false;
    const uintptr_t start = reinterpret_cast<uintptr_t>(ptr);
    const size_t bytes = count * width;
    if (start % alignment != 0u) return false;
#ifdef __EMSCRIPTEN__
    const size_t heapSize = emscripten_get_heap_size();
    return start <= heapSize && bytes <= heapSize - start;
#else
    return bytes <= UINTPTR_MAX - start;
#endif
}

bool readMat4d(const double* m16, Mat4d& mat) {
    mat = Mat4d::identity();
    if (!m16) return true;
    if (!readableInputRange(m16, 16u, sizeof(double), alignof(double))) {
        setLastError("Transform buffer exceeds addressable memory");
        return false;
    }
    std::memcpy(mat.m, m16, sizeof(mat.m));
    for (double value : mat.m) if (!std::isfinite(value)) {
        setLastError("Transform contains non-finite values");
        return false;
    }
    return true;
}

bool buildInputMesh(const float* pos, uint32_t nv,
                    const uint32_t* idx, uint32_t ni,
                    float creaseAngleDeg,
                    CanonicalMesh& out) {
    if (!pos || !idx || nv == 0 || ni < 3 || (ni % 3u) != 0u) {
        setLastError("Invalid input mesh buffers");
        return false;
    }
    if (!readableInputRange(pos, nv, sizeof(Vec3f), alignof(float)) ||
        !readableInputRange(idx, ni, sizeof(u32), alignof(u32))) {
        setLastError("Input mesh buffers exceed addressable memory");
        return false;
    }
    for (size_t i = 0; i < static_cast<size_t>(nv) * 3u; ++i) {
        if (!std::isfinite(pos[i])) {
            setLastError("Input mesh contains non-finite coordinates");
            return false;
        }
    }
    for (size_t i = 0; i < ni; ++i) {
        if (idx[i] >= nv) {
            setLastError("Input mesh index is out of bounds");
            return false;
        }
    }
    out = CanonicalMesh{};
    out.creaseAngleDeg = creaseAngleDeg > 0.0f ? creaseAngleDeg : 44.0f;
    out.positions.resize(nv);
    std::memcpy(out.positions.data(), pos, sizeof(Vec3f) * nv);
    out.indices.resize(ni);
    std::memcpy(out.indices.data(), idx, sizeof(u32) * ni);
    out.recomputeBounds();
    return true;
}

void fillMeshHeader(MeshSlot& slot) {
    CanonicalMesh& m = slot.mesh;
    if (m.normals.size() != m.positions.size()) {
        m.computeCreaseNormals();
    }
    m.recomputeBounds();
    WasmMeshHeader& h = slot.header;
    h = WasmMeshHeader{};
    h.vertexCount = static_cast<uint32_t>(m.positions.size());
    h.triCount    = static_cast<uint32_t>(m.indices.size() / 3u);
    h.posPtr      = m.positions.empty() ? 0u : ptrToU32(m.positions.data());
    h.normPtr     = m.normals.empty() ? 0u : ptrToU32(m.normals.data());
    h.uvPtr       = (m.uvs.size() == m.positions.size() && !m.uvs.empty()) ? ptrToU32(m.uvs.data()) : 0u;
    h.idxPtr      = m.indices.empty() ? 0u : ptrToU32(m.indices.data());
    h.triEdgeFlagsPtr = (m.triEdgeFlags.size() == h.triCount && !m.triEdgeFlags.empty()) ? ptrToU32(m.triEdgeFlags.data()) : 0u;
    h.triCellIdsPtr   = (m.triCellIds.size() == h.triCount && !m.triCellIds.empty()) ? ptrToU32(m.triCellIds.data()) : 0u;
    h.triMatIdsPtr    = (m.triMaterialIds.size() == h.triCount && !m.triMaterialIds.empty()) ? ptrToU32(m.triMaterialIds.data()) : 0u;
    h.flags = (m.hasAuthoredUv ? 1u : 0u)
            | (h.triEdgeFlagsPtr ? 2u : 0u)
            | (h.triCellIdsPtr ? 4u : 0u)
            | (h.triMatIdsPtr ? 8u : 0u)
            | (m.triMaterialIds.wide() ? 16u : 0u);
    h.boundsMin[0] = m.bounds.min.x; h.boundsMin[1] = m.bounds.min.y; h.boundsMin[2] = m.bounds.min.z;
    h.boundsMax[0] = m.bounds.max.x; h.boundsMax[1] = m.bounds.max.y; h.boundsMax[2] = m.bounds.max.z;
    h.signedVolume = cad::computeSignedMeshVolume(m);
}

uint32_t storeMeshResult(CanonicalMesh&& mesh) {
    auto slot = std::make_unique<MeshSlot>();
    slot->mesh = std::move(mesh);
    fillMeshHeader(*slot);
    const uint32_t h = gNextHandle++;
    gMeshes.emplace(h, std::move(slot));
    return h;
}

} // namespace

void setLastError(std::string msg) {
    gLastError = std::move(msg);
}

uint32_t storeBytesResult(std::vector<uint8_t>&& bytes) {
    const uint32_t h = gNextHandle++;
    gBytes.emplace(h, BytesSlot{std::move(bytes), {}});
    return h;
}

std::unique_ptr<io::GltfDocument>* gltfDocumentSlot(uint32_t handle) {
    auto it = gBytes.find(handle);
    return it == gBytes.end() ? nullptr : &it->second.gltf;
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

FRAME_WASM_EXPORT const WasmMeshHeader* frame_wasm_mesh_header(uint32_t handle) {
    auto it = gMeshes.find(handle);
    return it != gMeshes.end() ? &it->second->header : nullptr;
}

FRAME_WASM_EXPORT void frame_wasm_mesh_free(uint32_t handle) {
    gMeshes.erase(handle);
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

FRAME_WASM_EXPORT uint32_t frame_wasm_boolean(
    const float* posA, uint32_t nvA, const uint32_t* idxA, uint32_t niA, const double* xformA16,
    const float* posB, uint32_t nvB, const uint32_t* idxB, uint32_t niB, const double* xformB16,
    uint32_t opCode, float creaseAngleDeg) {
    gLastError.clear();
    cad::BooleanInput input{};
    if (!readMat4d(xformA16, input.xformA) || !readMat4d(xformB16, input.xformB)) return 0u;
    CanonicalMesh meshA{}, meshB{};
    if (!buildInputMesh(posA, nvA, idxA, niA, creaseAngleDeg, meshA)) return 0u;
    if (!buildInputMesh(posB, nvB, idxB, niB, creaseAngleDeg, meshB)) return 0u;

    input.meshA  = &meshA;
    input.meshB  = &meshB;
    input.op     = (opCode <= 2u) ? static_cast<cad::BooleanOp>(opCode) : cad::BooleanOp::Subtract;

    CanonicalMesh out{};
    out.creaseAngleDeg = meshA.creaseAngleDeg;
    if (!cad::computeMeshBoolean(input, out)) {
        setLastError("Boolean evaluation failed");
        return 0u;
    }
    return storeMeshResult(std::move(out));
}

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
// Shared Unite Kernel ABI (replaces legacy embedded frame-unite-wasm)
// =============================================================================

FRAME_WASM_EXPORT int frame_wasm_unite_prepare(
    unite_kernel::V* soup, uint32_t n, uint32_t* levels, uint32_t* stats,
    uint32_t resolution, double* cellSize) {
    return unite_kernel::prepare(soup, n, levels, stats, resolution, cellSize);
}

FRAME_WASM_EXPORT int frame_wasm_unite_admit_v1(
    uint32_t resolution, double dx, double dy, double dz, uint32_t bindingBytes) {
    return unite_kernel::grid_fits(resolution, dx, dy, dz, bindingBytes);
}

FRAME_WASM_EXPORT int frame_wasm_unite_prepare_raster(
    unite_kernel::V* soup, uint32_t n, uint32_t* levels, uint32_t resolution,
    double cellSize, uint32_t bindingBytes, unite_kernel::RasterLayout* layout) {
    return layout && unite_kernel::prepare_raster(soup, n, levels, resolution, cellSize, bindingBytes, *layout);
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

FRAME_WASM_EXPORT void frame_wasm_unite_resize_surface(unite_kernel::Surface* s, uint32_t points, uint32_t indices) {
    unite_kernel::resize_surface(s, points, indices);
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

FRAME_WASM_EXPORT void frame_wasm_unite_volume_clear_hermite(unite_kernel::Volume* v) {
    unite_kernel::volume_clear_hermite(v);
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

FRAME_WASM_EXPORT void frame_wasm_unite_solve_qef_batch(
    const float* qefData, const uint32_t* qefMeta, uint32_t count, float* outSolved) {
    unite_kernel::solve_qef_batch(qefData, qefMeta, count, outSolved);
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

FRAME_WASM_EXPORT uint32_t frame_wasm_unite_prepare_relax(
    unite_kernel::Volume* v, const float* vertices, uint32_t nv, const uint32_t* indices, uint32_t ni,
    const uint8_t* vertexClass, double smoothing, double pitch) {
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
