#pragma once

#include <cstdint>
#include <string>
#include <vector>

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
    uint32_t triMatIdsPtr;    // u16[triCount] (0 if absent)
    uint32_t flags;           // bit0=hasAuthoredUv, bit1=hasTriEdgeFlags, bit2=hasTriCellIds, bit3=hasTriMatIds
    float    boundsMin[3];
    float    boundsMax[3];
    double   signedVolume;
};
static_assert(sizeof(WasmMeshHeader) == 72);

// Flat POD header describing an RmfRibbonPlan ready for direct WebGPU upload (frame-fast-patch-wgsl)
struct alignas(8) WasmRmfPlanHeader {
    uint32_t mode;            // 0 = CAD, 1 = Organic
    uint32_t effectiveSubdiv;
    float    lodScale;
    uint32_t edgeCount;
    uint32_t cellCount;
    uint32_t aliasCount;
    uint32_t triCount;
    uint32_t cageVertsCount;  // Vec4f count
    uint32_t cageVertsPtr;    // f32[4 * cageVertsCount]
    uint32_t cageEdgesPtr;    // f32[8 * edgeCount] (2 * Vec4f per edge)
    uint32_t cellDefsPtr;     // u32[8 * cellCount]
    uint32_t aliasTasksPtr;   // u32[4 * aliasCount]
    uint32_t aliasUvsPtr;     // f32[2 * aliasCount]
    uint32_t aliasEdgeFlagsPtr; // u32[aliasCount]
    uint32_t indicesPtr;      // u32[3 * triCount]
    uint32_t triCellIdsPtr;   // u32[triCount]
    uint32_t triEdgeFlagsPtr; // u8[triCount]
    uint32_t pad;
};
static_assert(sizeof(WasmRmfPlanHeader) == 72);

// Operand descriptor passed from JS into frame_wasm_unite
struct alignas(4) WasmUniteOperandDesc {
    uint32_t posPtr;    // f32[3 * vertexCount]
    uint32_t vertexCount;
    uint32_t idxPtr;    // u32[3 * triCount]
    uint32_t triCount;
    uint32_t xformPtr;  // f64[16] column-major Mat4d (0 = identity)
    uint32_t baseMatId; // 0xFFFFFFFF = inherit
};
static_assert(sizeof(WasmUniteOperandDesc) == 24);

// Flat imported scene descriptor for zero-copy multi-mesh transfer to WebGPU
struct alignas(8) WasmFlatSceneHeader {
    uint32_t entityCount;
    uint32_t meshCount;
    uint32_t materialCount;
    uint32_t assetCount;
    uint32_t evaluatedSplines;
    uint32_t importedFaceMasks;
    float    boundsMin[3];
    float    boundsMax[3];
};

// Internal shared helpers between wasm_geometry_api.cpp and wasm_core_io_api.cpp
void setLastError(std::string msg);
uint32_t storeBytesResult(std::vector<uint8_t>&& bytes);

} // namespace frame::wasm_abi
