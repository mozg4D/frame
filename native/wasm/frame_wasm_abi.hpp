#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/heap.h>
#define FRAME_WASM_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define FRAME_WASM_EXPORT extern "C"
#endif

namespace frame::io { struct GltfDocument; struct PolygonInput; }
namespace frame::clearance { struct ClearanceQueryPlan; }

namespace frame::wasm_abi {

constexpr uint32_t kAbiVersion = 1u;

// Path Tracer 2-level Child-Pair BVH2 BLAS result
struct alignas(8) WasmBlasHeader {
    uint32_t nodeCount;
    uint32_t triCount;
    uint32_t winding;       // ShellWinding: open, outward, inward
    uint32_t nodesPtr;      // f32[nodeCount * 16]
    uint32_t triGeomPtr;    // f32[triCount * 12]
    uint32_t triShadingPtr; // u32[triCount * 4]
    float    boundsMin[3];
    float    boundsMax[3];
};
static_assert(sizeof(WasmBlasHeader) == 48);

// Path Tracer 2-level Child-Pair BVH2 TLAS result (with refit links)
struct alignas(8) WasmTlasHeader {
    uint32_t nodeCount;
    uint32_t count;
    uint32_t nodesPtr;     // f32[nodeCount * 16]
    uint32_t orderPtr;     // u32[count]
    uint32_t parentsPtr;   // i32[nodeCount]
    uint32_t childSidePtr; // u8[nodeCount]
    uint32_t leafNodePtr;  // i32[count]
    uint32_t leafSidePtr;  // u8[count]
};
static_assert(sizeof(WasmTlasHeader) == 32);

// Polygon mesh delete + compaction result
struct alignas(8) WasmDeleteResultHeader {
    uint32_t vertexCount;
    uint32_t triCount;
    uint32_t unchanged;      // 1 if no triangles were removed
    uint32_t verticesPtr;    // f32[vertexCount * 3]
    uint32_t indicesPtr;     // u32[triCount * 3]
    uint32_t uvPtr;          // f32[triCount * 6] (0 if no input uv)
    uint32_t sourceFacesPtr; // i32[triCount]
    uint32_t pad;
};
static_assert(sizeof(WasmDeleteResultHeader) == 32);

// Unified Polygon Kernel edit result (delete, addPoint, closeHole, bridge, lineCut)
struct alignas(8) WasmPolyEditHeader {
    uint32_t vertexCount;
    uint32_t triCount;
    uint32_t flags;          // bit0=unchanged, bit1=interactiveNoOp, bit2=hasCreatedVertex
    int32_t  createdVertex;  // >= 0 when flags & 4, else -1
    uint32_t verticesPtr;    // f32[vertexCount * 3]
    uint32_t indicesPtr;     // u32[triCount * 3]
    uint32_t uvPtr;          // f32[triCount * 6] (0 if no input uv)
    uint32_t sourceFacesPtr; // i32[triCount]
};
static_assert(sizeof(WasmPolyEditHeader) == 32);

// Full FastPatch CAD/Organic topology compile result
struct alignas(8) WasmFastPatchPlanHeader {
    uint32_t mode;                    // 0 = cad, 1 = organic
    uint32_t subdiv;
    uint32_t rawSubdiv;
    uint32_t maxEdgeSubdiv;
    uint32_t flags;                   // bit0=closed, bit1=hasIncidence, bit2=hasUv, bit3=hasParams, bit4=shifted, bit5=refinedBoundary
    uint32_t vertexCount;
    uint32_t boundaryVertCount;
    uint32_t triangleCount;
    uint32_t aliasCount;
    uint32_t gpuCellCount;
    uint32_t uniqueEdges;
    uint32_t knotCount;
    uint32_t baseEdgeCount;
    uint32_t virtualEdgeCount;
    uint32_t fillCount;
    uint32_t patchHardEdgesLen;
    uint32_t cellDefsLen;
    uint32_t aliasTasksLen;
    uint32_t wireMasksLen;
    uint32_t lineStreamLen;
    uint32_t incStartsLen;
    uint32_t incCellsLen;
    uint32_t jobOffsetsLen;
    uint32_t uvLen;
    uint32_t paramsLen;
    uint32_t controlsPtr;             // optional Float32 vertex and edge rows
    uint32_t edgeEndpointsPtr;        // u32[(baseEdgeCount + virtualEdgeCount) * 2]
    uint32_t edgeSubdivsPtr;          // u32[baseEdgeCount]
    uint32_t edgeVertOffsetPtr;       // u32[baseEdgeCount]
    uint32_t patchHardEdgesPtr;       // u32[patchHardEdgesLen]
    uint32_t cellDefsPtr;             // u32[cellDefsLen]
    uint32_t aliasTasksPtr;           // u32[aliasTasksLen]
    uint32_t indicesPtr;              // u32[triangleCount * 3]
    uint32_t renderIndicesPtr;        // u32[triangleCount * 3]
    uint32_t linesPtr;                // u32[uniqueEdges * 2]
    uint32_t wireMasksPtr;            // u32[wireMasksLen]
    uint32_t lineStreamPtr;           // u32[lineStreamLen]
    uint32_t cageSubEdgesPtr;         // u32[lineStream[0]], (edge, span) in draw order
    uint32_t faceRangesPtr;           // u32[fillCount * 2]
    uint32_t cellRangesPtr;           // u32[fillCount * 2]
    uint32_t incStartsPtr;            // u32[incStartsLen]
    uint32_t incCellsPtr;             // u32[incCellsLen]
    uint32_t jobOffsetsPtr;           // u32[jobOffsetsLen]
    uint32_t uvPtr;                   // f32[uvLen]
    uint32_t paramsPtr;               // f64[paramsLen]
    uint32_t cellCodesPtr;            // optional u8[fillCount], CAD subdivision key
    double   lodScale;
    double   avgPatchSize;
    double   controlBounds[9];        // min, max, local origin
};
static_assert(sizeof(WasmFastPatchPlanHeader) == 272);

// Direct WebGPU-layout procedural plant result (FramePlants.makePlant)
struct alignas(8) WasmWebPlantHeader {
    uint32_t vertexCount;
    uint32_t triCount;
    uint32_t woodTriCount;
    uint32_t previewFloatCount;
    uint32_t flags;          // bit0 = empty, bit1 = hasPreview
    uint32_t verticesPtr;    // f32[vertexCount * 3]
    uint32_t indicesPtr;     // u32[triCount * 3]
    uint32_t uvPtr;          // f32[triCount * 6]
    uint32_t previewPtr;     // f32[previewFloatCount]
    uint32_t pad;
    double   diameter;
};
static_assert(sizeof(WasmWebPlantHeader) == 48);

// Unified CSG Boolean part descriptor, session header and result header
struct alignas(4) WasmBooleanPartDesc {
    uint32_t posPtr;      // f32[3 * vertexCount]
    uint32_t vertexCount;
    uint32_t idxPtr;      // u32[indexCount]
    uint32_t indexCount;
    uint32_t matPtr;      // u32[indexCount / 3] (0 if none)
    uint32_t matrixPtr;   // f64[16] column-major (0 if identity)
    uint32_t flags;       // bit0 = hasMatrix
};
static_assert(sizeof(WasmBooleanPartDesc) == 28);

struct alignas(4) WasmBooleanSessionHeader {
    uint32_t needFilter;  // 1 if GPU pair-grid boxes are ready, 0 otherwise
    uint32_t boxesAPtr;   // u32[boxesALen]
    uint32_t boxesALen;
    uint32_t boxesBPtr;   // u32[boxesBLen]
    uint32_t boxesBLen;
    uint32_t pad;
};
static_assert(sizeof(WasmBooleanSessionHeader) == 24);

struct alignas(8) WasmBooleanResultHeader {
    int32_t  rc;
    uint32_t vertexCount;
    uint32_t indexCount;
    uint32_t seamVertexCount;
    uint32_t seamIndexCount;
    uint32_t displayEdgeCount;
    uint32_t posPtr;
    uint32_t idxPtr;
    uint32_t matPtr;
    uint32_t srcPtr;
    uint32_t seamPosPtr;
    uint32_t seamIdxPtr;
    uint32_t displayEdgesPtr;
    uint32_t reportPtr;         // Live BooleanReport, borrowed until result release
    uint32_t reportOffsetsPtr;  // Static u16 offsets for the numeric fields
    uint32_t localOriginPtr;    // Optional f64[3]
};
static_assert(sizeof(WasmBooleanResultHeader) == 64);

// Unite worker part descriptor + prepared result header (frame_wasm_unite_prepare_v1)
struct alignas(8) WasmUnitePartDesc {
    uint32_t vOffset;      // vertex offset into packed positions (float offset = vOffset * 3)
    uint32_t vCount;       // vertex count in this part
    uint32_t iOffset;      // element offset into packed indices (u32)
    uint32_t iCount;       // index count in this part (< 3 skipped; otherwise multiple of 3)
    double   worldMat[16]; // column-major Float64 4x4 matrix in mm
};
static_assert(sizeof(WasmUnitePartDesc) == 144 && alignof(WasmUnitePartDesc) == 8);

struct alignas(8) WasmUnitePrepareHeader {
    uint32_t magic;             // 0x31504E55u ("UNP1")
    uint32_t flags;             // bit0 = needsRebase, bit1 = hasRaster, bit2 = hasVert
    uint32_t inputFaces;        // total input triangles across parts with iCount >= 3
    uint32_t retainedFaces;     // stats[0] when bindingBytes > 0, else inputFaces
    uint32_t stats[13];         // unite_kernel::prepare stats[0..12]
    int32_t  dims[3];           // RasterLayout::dims
    int32_t  fp;                // RasterLayout::fp
    float    gridOrigin[3];     // RasterLayout::origin
    float    invCellSize;       // RasterLayout::inv
    uint32_t maxDepth;          // RasterLayout::slab.depth
    uint32_t maxHermiteRecords; // RasterLayout::slab.hermiteRecords
    uint32_t rangeCount;        // RasterLayout::rangeCount
    uint32_t trianglesOffset;   // byte offset to f32[retainedFaces * 9]
    uint32_t rangesOffset;      // byte offset to u32[rangeCount] (200)
    double   cellSize;          // unite_kernel::prepare cellSize
    double   rebaseOrigin[3];   // Float64 Floating Origin mm [x, y, z]
    double   bboxLo[3];         // Float64 AABB min mm
    double   bboxHi[3];         // Float64 AABB max mm
};
static_assert(sizeof(WasmUnitePrepareHeader) == 200 && alignof(WasmUnitePrepareHeader) == 8);

// Path Tracer scene helper binary headers (frame_wasm_pathtracer_scene_v1)
struct alignas(8) PtEmissiveHeader {
    uint32_t magic;            // 0x4D455450u ("PTEM")
    uint32_t matCount;         // number of materials
    uint32_t matStride;        // floats per material (>= 4; 32 for raw matArray.data)
    uint32_t meshCount;        // unique BLAS meshes in mesh table
    uint32_t occCount;         // emissive occurrences in occurrence table
    uint32_t maxEmissiveTris;  // GPU buffer triangle cap (0 = budget only)
    uint32_t triGeomCount;     // total f32 count in triGeom pool (multiple of 12)
    uint32_t triShadingCount;  // total u32 count in triShading pool (multiple of 4)
    uint32_t faceMatWordCount; // total u32 count in faceMat words pool
    uint32_t flags;            // reserved (must be 0)
    uint32_t matOffset;        // byte offset to f32[matCount * matStride]
    uint32_t meshTableOffset;  // byte offset to PtEmissiveMeshDesc[meshCount]
    uint32_t occTableOffset;   // byte offset to PtEmissiveOccDesc[occCount] (8-byte aligned)
    uint32_t triGeomOffset;    // byte offset to f32[triGeomCount]
    uint32_t triShadingOffset; // byte offset to u32[triShadingCount]
    uint32_t faceMatOffset;    // byte offset to u32[faceMatWordCount]
};
static_assert(sizeof(PtEmissiveHeader) == 64 && alignof(PtEmissiveHeader) == 8);

struct alignas(4) PtEmissiveMeshDesc {
    uint32_t triGeomStart;    // start triangle index in triGeom pool (* 12 f32)
    uint32_t triShadingStart; // start triangle index in triShading pool (* 4 u32)
    uint32_t triCount;        // triangles in this BLAS
    uint32_t reserved;        // must be 0
};
static_assert(sizeof(PtEmissiveMeshDesc) == 16 && alignof(PtEmissiveMeshDesc) == 4);

struct alignas(8) PtEmissiveOccDesc {
    uint32_t meshIndex;     // index into mesh table (< meshCount)
    uint32_t slot;          // instanceMeta[i].slot
    uint32_t triOffset;     // occ.triOffset
    uint32_t baseMat;       // occ.baseMat
    uint32_t faceMatStart;  // u32 word offset into faceMat pool
    uint32_t flags;         // bit0 = hasFaceMat, bit1 = wideFaceMat
    uint32_t faceMatWords;  // available u32 words in faceMat pool for this occurrence
    uint32_t reserved;      // must be 0
    double   worldMat[16];  // occ.world column-major Float64 4x4
};
static_assert(sizeof(PtEmissiveOccDesc) == 160 && alignof(PtEmissiveOccDesc) == 8);

struct alignas(4) PtTlasRefitHeader {
    uint32_t magic;          // 0x52545450u ("PTTR")
    uint32_t nodeCount;      // TLAS node count (each 16 f32 = 64 bytes)
    uint32_t instanceCount;  // TLAS instance count
    uint32_t flags;          // bit0: 0 = u8 dirtyLeafFlags[instanceCount] + leafNode[k], 1 = u32 dirtyNodeIds[dirtyCount]
    uint32_t dirtyCount;     // u32 count when flags & 1 (ignored when flags == 0)
    uint32_t nodesOffset;    // byte offset to IN-OUT f32[nodeCount * 16]
    uint32_t orderOffset;    // byte offset to u32[instanceCount]
    uint32_t parentsOffset;  // byte offset to i32[nodeCount]
    uint32_t leafNodeOffset; // byte offset to i32[instanceCount] (may be 0 when flags & 1)
    uint32_t dirtyOffset;    // byte offset to dirty flags/ids
    uint32_t boundsOffset;   // byte offset to 6 contiguous f32[instanceCount] arrays: minX..maxZ
    uint32_t reserved;       // must be 0
};
static_assert(sizeof(PtTlasRefitHeader) == 48 && alignof(PtTlasRefitHeader) == 4);

// Internal shared helpers between wasm_geometry_api.cpp, wasm_core_io_api.cpp, wasm_web_accel_api.cpp and wasm_boolean_api.cpp
void setLastError(std::string msg);
uint32_t storeBytesResult(std::vector<uint8_t>&& bytes);
std::unique_ptr<io::GltfDocument>* gltfDocumentSlot(uint32_t handle);
std::unique_ptr<io::PolygonInput>* polygonInputSlot(uint32_t handle);
std::unique_ptr<clearance::ClearanceQueryPlan>* clearancePlanSlot(uint32_t handle);

inline bool readableRange(const void* ptr, uint64_t count, size_t width = 1u, size_t alignment = 1u) {
    if (!ptr) return count == 0u;
    if (alignment > 1u && (reinterpret_cast<uintptr_t>(ptr) % alignment) != 0u) return false;
    if (count == 0u) return true;
    if (width == 0u) return false;
    const uint64_t maxSize = std::numeric_limits<size_t>::max();
    if (count > maxSize / width) return false;
    const uintptr_t start = reinterpret_cast<uintptr_t>(ptr);
    const size_t bytes = static_cast<size_t>(count) * width;
#ifdef __EMSCRIPTEN__
    const size_t heapSize = emscripten_get_heap_size();
    return start <= heapSize && bytes <= heapSize - start;
#else
    return bytes <= UINTPTR_MAX - start;
#endif
}

inline bool readableStrideRange(const void* ptr, uint64_t count, uint64_t stride,
                                size_t width, size_t alignment = 1u) {
    if (stride == 0u) {
        return !ptr ? true : (alignment <= 1u || (reinterpret_cast<uintptr_t>(ptr) % alignment) == 0u);
    }
    const uint64_t maxSize = std::numeric_limits<size_t>::max();
    if (count > maxSize / stride) return false;
    return readableRange(ptr, count * stride, width, alignment);
}

} // namespace frame::wasm_abi
