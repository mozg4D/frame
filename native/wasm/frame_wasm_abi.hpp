#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/heap.h>
#endif

namespace frame::io { struct GltfDocument; }

namespace frame::wasm_abi {

constexpr uint32_t kAbiVersion = 1u;

// Format IDs shared between C++ WASM and JS host
enum FormatId : uint32_t {
    kFormatHash = 0,
    kFormatStl  = 1,
    kFormatObj  = 2,
    kFormatGlb  = 3,
    kFormatStep = 4,
    kFormatPly  = 5,
    kFormatVtk  = 6,
    kFormat3mf  = 7,
    kFormatSvg  = 8,
    kFormatDxf  = 9,
    kFormatGltf = 10,
};

// Flat POD header describing a CanonicalMesh owned in WASM linear memory.
// All pointers are 32-bit byte offsets inside WASM linear memory.
struct alignas(8) WasmMeshHeader {
    uint32_t vertexCount;
    uint32_t triCount;
    uint32_t posPtr;          // f32[3 * vertexCount]
    uint32_t normPtr;         // f32[3 * vertexCount]
    uint32_t uvPtr;           // f32[2 * vertexCount] (0 if absent)
    uint32_t idxPtr;          // u32[3 * triCount]
    uint32_t triEdgeFlagsPtr; // u8[triCount] (0 if absent)
    uint32_t triCellIdsPtr;   // u32[triCount] (0 if absent)
    uint32_t triMatIdsPtr;    // u16[triCount], or u32 when flags bit 4 is set (0 if absent)
    uint32_t flags;           // bit0=hasAuthoredUv, bit1=hasTriEdgeFlags, bit2=hasTriCellIds, bit3=hasTriMatIds
    float    boundsMin[3];
    float    boundsMax[3];
    double   signedVolume;
};
static_assert(sizeof(WasmMeshHeader) == 72);

// Path Tracer 2-level Child-Pair BVH2 BLAS result
struct alignas(8) WasmBlasHeader {
    uint32_t nodeCount;
    uint32_t triCount;
    uint32_t isClosed;      // 0 or 1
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

// XPBD/Verlet Spline Cage Physics step descriptor
struct alignas(8) WasmPhysicsStepDesc {
    uint32_t vCount;
    uint32_t eCount;
    uint32_t bendCount;
    uint32_t adjDataCount;
    uint32_t colliderCount;
    uint32_t posPtr;          // f64[3 * vCount] (in/out)
    uint32_t prevPosPtr;      // f64[3 * vCount] (in/out)
    uint32_t velPtr;          // f64[3 * vCount] (in/out)
    uint32_t restPosPtr;      // f64[3 * vCount] (in)
    uint32_t targetPosPtr;    // f64[3 * vCount] (in)
    uint32_t invMassPtr;      // f64[vCount] (in)
    uint32_t edgesPtr;        // i32[2 * eCount] (in)
    uint32_t restEdgeLenPtr;  // f64[eCount] (in)
    uint32_t restHandlesPtr;  // f64[6 * eCount] (in)
    uint32_t bendPairsPtr;    // i32[2 * bendCount] (in)
    uint32_t bendRestLenPtr;  // f64[bendCount] (in)
    uint32_t adjOffsetsPtr;   // u32[vCount + 1] (in)
    uint32_t adjDataPtr;      // u32[adjDataCount] (in)
    uint32_t starPairsPtr;    // i32[2 * vCount] (in, -1 if none)
    uint32_t collidersPtr;    // f64[8 * colliderCount] (in)
    uint32_t outPosPtr;       // f32[3 * vCount] (out)
    uint32_t outHandlesPtr;   // f32[6 * eCount] (out)
    uint32_t outStatsPtr;     // f64[2] (out: [kineticEnergy, maxDisp])
    uint32_t substeps;
    uint32_t hasGroundY;
    int32_t  batch;            // 0=full frame, <0=partial, >0=final. dt/substeps stays fixed.
    double   dt;
    double   gravity[3];
    double   damping;
    double   stiffness;
    double   bendStiffness;
    double   followStiffness;
    double   groundY;
};
static_assert(sizeof(WasmPhysicsStepDesc) == 176);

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

// FastPatch unique-edge / wire-mask / line-stream pack result
struct alignas(8) WasmFastPatchWireHeader {
    uint32_t uniqueEdges;
    uint32_t triCount;
    uint32_t wireMasksLen;
    uint32_t lineStreamLen;
    uint32_t cageSubEdgeCount;
    uint32_t linesPtr;         // u32[uniqueEdges * 2]
    uint32_t triWireFlagsPtr;  // u32[triCount]
    uint32_t wireMasksPtr;     // u32[wireMasksLen]
    uint32_t lineStreamPtr;    // u32[lineStreamLen]
    uint32_t cageSubEdgesPtr;  // u32[cageSubEdgeCount * 3] = (edgeIdx, eid, k)
};
static_assert(sizeof(WasmFastPatchWireHeader) == 40);

// Full FastPatch CAD/Organic topology compile result
struct alignas(8) WasmFastPatchPlanHeader {
    uint32_t mode;                    // 0 = cad, 1 = organic
    uint32_t subdiv;
    uint32_t rawSubdiv;
    uint32_t maxEdgeSubdiv;
    uint32_t flags;                   // bit0=closed, bit1=hasIncidence, bit2=hasUv, bit3=hasParams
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
    uint32_t cageSubEdgeCount;
    uint32_t incStartsLen;
    uint32_t incCellsLen;
    uint32_t jobOffsetsLen;
    uint32_t uvLen;
    uint32_t paramsLen;
    uint32_t virtualEdgeEndpointsPtr; // u32[virtualEdgeCount * 2]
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
    uint32_t triWireFlagsPtr;         // u32[triangleCount]
    uint32_t lineStreamPtr;           // u32[lineStreamLen]
    uint32_t cageSubEdgesPtr;         // u32[cageSubEdgeCount * 3]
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
};
static_assert(sizeof(WasmFastPatchPlanHeader) == 208);

// Zero-copy Web-contract mesh importer result (PLY / VTK / OBJ / STL)
struct alignas(8) WasmParsedMeshHeader {
    uint32_t vertexCount;
    uint32_t triCount;
    uint32_t verticesPtr;   // f32[vertexCount * 3]
    uint32_t indicesPtr;    // u32[triCount * 3]
    uint32_t uvPtr;         // f32[triCount * 6] (0 if no UV)
    uint32_t namesPtr;      // Owned UTF-8 names, addressed by offset until the handle is freed
    uint32_t librariesPtr;  // WasmObjName[libraryCount]
    uint32_t libraryCount;
    uint32_t rangesPtr;     // WasmObjRange[rangeCount]
    uint32_t rangeCount;
};
struct WasmObjName { uint32_t offset, length; };
struct WasmObjRange { uint32_t start, count; WasmObjName material; };
static_assert(sizeof(WasmParsedMeshHeader) == 40);
static_assert(sizeof(WasmObjName) == 8 && sizeof(WasmObjRange) == 16);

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

// Internal shared helpers between wasm_geometry_api.cpp, wasm_core_io_api.cpp, wasm_web_accel_api.cpp and wasm_boolean_api.cpp
void setLastError(std::string msg);
uint32_t storeBytesResult(std::vector<uint8_t>&& bytes);
std::unique_ptr<io::GltfDocument>* gltfDocumentSlot(uint32_t handle);

inline bool readableRange(const void* ptr, uint64_t count, size_t width, size_t alignment = 1u) {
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
