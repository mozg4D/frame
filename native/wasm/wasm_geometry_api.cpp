#include "frame_wasm_abi.hpp"
#include "frame_core_id.hpp"

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/cad_generators.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/frame_parametric.hpp"
#include "geometry/mesh_boolean.hpp"
#include "geometry/mesh_unite.hpp"
#include "geometry/procedural_plants.hpp"
#include "geometry/quad_spline_patch.hpp"
#include "geometry/retopology.hpp"
#include "geometry/rmf_ribbon_plan.hpp"
#include "geometry/spline_patch.hpp"
#include "geometry/unite_kernel.hpp"
#include "geometry/uv_tools.hpp"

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

struct MeshSlot {
    CanonicalMesh  mesh;
    WasmMeshHeader header{};
};

struct RmfPlanSlot {
    RmfRibbonPlan     plan;
    WasmRmfPlanHeader header{};
};

struct WebPlantSlot {
    plants::WebPlantResult plant;
    WasmWebPlantHeader     header{};
};

std::unordered_map<uint32_t, std::unique_ptr<MeshSlot>>             gMeshes;
std::unordered_map<uint32_t, std::vector<uint8_t>>                  gBytes;
std::unordered_map<uint32_t, std::unique_ptr<RmfPlanSlot>>          gRmfPlans;
std::unordered_map<uint32_t, std::unique_ptr<WebPlantSlot>>         gWebPlants;
std::unordered_map<uint32_t, std::unique_ptr<cad::QuadPatchGpuBvh>> gQuadBvhs;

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
            | (h.triMatIdsPtr ? 8u : 0u);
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

uint32_t storeRmfPlanResult(RmfRibbonPlan&& plan) {
    auto slot = std::make_unique<RmfPlanSlot>();
    slot->plan = std::move(plan);
    const RmfRibbonPlan& p = slot->plan;
    WasmRmfPlanHeader& h = slot->header;
    h = WasmRmfPlanHeader{};
    h.mode              = static_cast<uint32_t>(p.mode);
    h.effectiveSubdiv   = p.effectiveSubdiv;
    h.lodScale          = p.lodScale;
    h.edgeCount         = p.edgeCount;
    h.cellCount         = p.cellCount;
    h.aliasCount        = p.aliasCount;
    h.triCount          = p.triCount;
    h.cageVertsCount    = static_cast<uint32_t>(p.cageVerts.size());
    h.cageVertsPtr      = p.cageVerts.empty() ? 0u : ptrToU32(p.cageVerts.data());
    h.cageEdgesPtr      = p.cageEdges.empty() ? 0u : ptrToU32(p.cageEdges.data());
    h.cellDefsPtr       = p.cellDefs.empty() ? 0u : ptrToU32(p.cellDefs.data());
    h.aliasTasksPtr     = p.aliasTasks.empty() ? 0u : ptrToU32(p.aliasTasks.data());
    h.aliasUvsPtr       = p.aliasUvs.empty() ? 0u : ptrToU32(p.aliasUvs.data());
    h.aliasEdgeFlagsPtr = p.aliasEdgeFlags.empty() ? 0u : ptrToU32(p.aliasEdgeFlags.data());
    h.indicesPtr        = p.indices.empty() ? 0u : ptrToU32(p.indices.data());
    h.triCellIdsPtr     = p.triCellIds.empty() ? 0u : ptrToU32(p.triCellIds.data());
    h.triEdgeFlagsPtr   = p.triEdgeFlags.empty() ? 0u : ptrToU32(p.triEdgeFlags.data());
    const uint32_t id = gNextHandle++;
    gRmfPlans.emplace(id, std::move(slot));
    return id;
}

} // namespace

void setLastError(std::string msg) {
    gLastError = std::move(msg);
}

uint32_t storeBytesResult(std::vector<uint8_t>&& bytes) {
    const uint32_t h = gNextHandle++;
    gBytes.emplace(h, std::move(bytes));
    return h;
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
    return (it != gBytes.end() && !it->second.empty()) ? it->second.data() : nullptr;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_bytes_len(uint32_t handle) {
    auto it = gBytes.find(handle);
    return it != gBytes.end() ? static_cast<uint32_t>(it->second.size()) : 0u;
}

FRAME_WASM_EXPORT void frame_wasm_bytes_free(uint32_t handle) {
    gBytes.erase(handle);
}

FRAME_WASM_EXPORT const WasmRmfPlanHeader* frame_wasm_rmf_plan_header(uint32_t handle) {
    auto it = gRmfPlans.find(handle);
    return it != gRmfPlans.end() ? &it->second->header : nullptr;
}

FRAME_WASM_EXPORT void frame_wasm_rmf_plan_free(uint32_t handle) {
    gRmfPlans.erase(handle);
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

FRAME_WASM_EXPORT uint32_t frame_wasm_unite(
    const WasmUniteOperandDesc* descs, uint32_t operandCount,
    uint32_t resolution, double smoothing, uint32_t optimize, uint32_t fast) {
    gLastError.clear();
    if (!descs || operandCount == 0u) {
        setLastError("Unite requires at least one operand");
        return 0u;
    }
    if (!readableInputRange(descs, operandCount, sizeof(WasmUniteOperandDesc), alignof(WasmUniteOperandDesc))) {
        setLastError("Unite operand descriptors exceed addressable memory");
        return 0u;
    }
    std::vector<CanonicalMesh> owned;
    std::vector<cad::UniteOperand> ops;
    if (operandCount > owned.max_size() || operandCount > ops.max_size()) {
        setLastError("Unite operand count exceeds addressable storage");
        return 0u;
    }
    // Validate descriptor arithmetic before any count-driven allocation.
    for (uint32_t i = 0; i < operandCount; ++i) {
        const auto& d = descs[i];
        const float* pos = reinterpret_cast<const float*>(static_cast<uintptr_t>(d.posPtr));
        const uint32_t* idx = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(d.idxPtr));
        if (!pos || !idx || !d.vertexCount || !d.triCount) {
            setLastError("Invalid input mesh buffers");
            return 0u;
        }
        if (d.triCount > std::numeric_limits<uint32_t>::max() / 3u ||
            !readableInputRange(pos, d.vertexCount, sizeof(Vec3f), alignof(float)) ||
            !readableInputRange(idx, static_cast<size_t>(d.triCount) * 3u, sizeof(u32), alignof(u32))) {
            setLastError("Invalid Unite operand mesh range or triangle count");
            return 0u;
        }
        Mat4d transform;
        const double* xf = d.xformPtr ? reinterpret_cast<const double*>(static_cast<uintptr_t>(d.xformPtr)) : nullptr;
        if (!readMat4d(xf, transform)) return 0u;
    }
    owned.resize(operandCount);
    ops.resize(operandCount);
    for (uint32_t i = 0; i < operandCount; ++i) {
        const auto& d = descs[i];
        const float* pos = reinterpret_cast<const float*>(static_cast<uintptr_t>(d.posPtr));
        const uint32_t* idx = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(d.idxPtr));
        if (!buildInputMesh(pos, d.vertexCount, idx, d.triCount * 3u, 44.0f, owned[i])) return 0u;
        ops[i].mesh = &owned[i];
        const double* xf = d.xformPtr ? reinterpret_cast<const double*>(static_cast<uintptr_t>(d.xformPtr)) : nullptr;
        if (!readMat4d(xf, ops[i].relativeTransform)) return 0u;
        ops[i].baseMaterialId    = d.baseMatId;
    }

    cad::UniteParams params{};
    params.resolution = resolution > 0u ? resolution : 64u;
    params.smoothing  = smoothing;
    params.optimize   = optimize;
    params.fast       = (fast != 0u);

    CanonicalMesh out{};
    if (!cad::computeMeshUnite(ops, params, out)) {
        setLastError("Unite evaluation failed");
        return 0u;
    }
    return storeMeshResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_retopo_qem(
    const float* pos, uint32_t nv, const uint32_t* idx, uint32_t ni,
    const uint32_t* selFaces, uint32_t selFaceCount,
    uint32_t targetTris, float targetRatio, float curvatureWeight,
    double maxDeviation, double smoothRadius, float creaseAngleDeg,
    uint32_t flags, uint32_t smoothIterations) {
    gLastError.clear();
    if (selFaceCount && !readableInputRange(selFaces, selFaceCount, sizeof(u32), alignof(u32))) {
        setLastError("Selected face buffer exceeds addressable memory");
        return 0u;
    }
    for (size_t i = 0; i < selFaceCount; ++i) if (selFaces[i] >= ni / 3u) {
        setLastError("Selected face index is out of bounds");
        return 0u;
    }
    CanonicalMesh in{};
    if (!buildInputMesh(pos, nv, idx, ni, creaseAngleDeg, in)) return 0u;

    cad::RetopoParams p{};
    p.targetTriangles   = targetTris;
    p.targetRatio       = targetRatio;
    p.curvatureWeight   = curvatureWeight;
    p.maxDeviation      = maxDeviation;
    p.smoothRadius      = smoothRadius;
    p.preserveHardEdges = (flags & 1u) != 0u;
    p.preserveBoundary  = (flags & 2u) != 0u;
    p.smoothIterations  = smoothIterations;

    CanonicalMesh out{};
    bool ok = false;
    if (selFaces && selFaceCount > 0u) {
        ok = cad::retopologizeSelectedFaces(in, std::span<const u32>(selFaces, selFaceCount), p, out);
    } else {
        ok = cad::retopologizeQem(in, p, out);
    }
    if (!ok) {
        setLastError("Retopology QEM failed");
        return 0u;
    }
    return storeMeshResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_isotropic_remesh(
    const float* pos, uint32_t nv, const uint32_t* idx, uint32_t ni,
    float targetEdgeLength, uint32_t iterations, float creaseAngleDeg, uint32_t preserveHard) {
    gLastError.clear();
    CanonicalMesh in{};
    if (!buildInputMesh(pos, nv, idx, ni, creaseAngleDeg, in)) return 0u;
    CanonicalMesh out{};
    if (!cad::isotropicRemesh(in, targetEdgeLength, iterations, preserveHard != 0u, out)) {
        setLastError("Isotropic remesh failed");
        return 0u;
    }
    return storeMeshResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_subdivide(
    const float* pos, uint32_t nv, const uint32_t* idx, uint32_t ni,
    uint32_t levels, uint32_t smoothLoop, float creaseAngleDeg) {
    gLastError.clear();
    CanonicalMesh in{};
    if (!buildInputMesh(pos, nv, idx, ni, creaseAngleDeg, in)) return 0u;
    CanonicalMesh out{};
    if (!cad::subdivideMesh(in, levels, smoothLoop != 0u, out)) {
        setLastError("Subdivide failed");
        return 0u;
    }
    return storeMeshResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_taubin_smooth(
    const float* pos, uint32_t nv, const uint32_t* idx, uint32_t ni,
    uint32_t iterations, float lambda, float mu, uint32_t preserveBoundary, float creaseAngleDeg) {
    gLastError.clear();
    CanonicalMesh mesh{};
    if (!buildInputMesh(pos, nv, idx, ni, creaseAngleDeg, mesh)) return 0u;
    if (!cad::smoothMeshTaubin(mesh, iterations, lambda, mu, preserveBoundary != 0u)) {
        setLastError("Taubin smooth failed");
        return 0u;
    }
    return storeMeshResult(std::move(mesh));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_plane_slice(
    const float* pos, uint32_t nv, const uint32_t* idx, uint32_t ni,
    float px, float py, float pz, float nx, float ny, float nz,
    uint32_t discardNeg, uint32_t capCut, float creaseAngleDeg) {
    gLastError.clear();
    CanonicalMesh in{};
    if (!buildInputMesh(pos, nv, idx, ni, creaseAngleDeg, in)) return 0u;
    CanonicalMesh out{};
    const auto result = cad::sliceMeshWithPlane(in, {px, py, pz}, {nx, ny, nz}, discardNeg != 0u, capCut != 0u, out);
    if (result == cad::PlaneSliceResult::Unchanged) return storeMeshResult(std::move(in));
    if (result == cad::PlaneSliceResult::Failed) {
        setLastError("Plane slice failed");
        return 0u;
    }
    return storeMeshResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_patch_eval(
    const uint8_t* spl1Ptr, uint32_t spl1Len,
    uint32_t mode, uint32_t subdiv, float lodScale) {
    gLastError.clear();
    if (!spl1Ptr || spl1Len == 0u) {
        setLastError("Empty SPL1 payload");
        return 0u;
    }
    if (!readableInputRange(spl1Ptr, spl1Len, 1u)) {
        setLastError("Out-of-bounds SPL1 payload");
        return 0u;
    }
    SplineAuthoringBlob blob{};
    std::string err;
    if (!decodeSplineBlob(std::span<const u8>(spl1Ptr, spl1Len), blob, &err)) {
        setLastError(err.empty() ? "Invalid SPL1 blob" : err);
        return 0u;
    }
    if (!blob.data.has_value()) {
        setLastError("SPL1 blob has no cage data");
        return 0u;
    }
    SplinePatchOptions opts{};
    opts.mode     = (mode == 1u) ? SplinePatchMode::Organic : SplinePatchMode::Cad;
    opts.subdiv   = subdiv > 0u ? subdiv : 6u;
    opts.lodScale = lodScale > 0.0f ? lodScale : 1.0f;
    CanonicalMesh out{};
    if (!evaluateSplinePatch(*blob.data, opts, out, &err)) {
        setLastError(err.empty() ? "SplinePatch evaluate failed" : err);
        return 0u;
    }
    return storeMeshResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_patch_rmf_plan(
    const uint8_t* spl1Ptr, uint32_t spl1Len,
    uint32_t mode, uint32_t subdiv, float lodScale) {
    gLastError.clear();
    if (!spl1Ptr || spl1Len == 0u) {
        setLastError("Empty SPL1 payload");
        return 0u;
    }
    if (!readableInputRange(spl1Ptr, spl1Len, 1u)) {
        setLastError("Out-of-bounds SPL1 payload");
        return 0u;
    }
    SplineAuthoringBlob blob{};
    std::string err;
    if (!decodeSplineBlob(std::span<const u8>(spl1Ptr, spl1Len), blob, &err)) {
        setLastError(err.empty() ? "Invalid SPL1 blob" : err);
        return 0u;
    }
    if (!blob.data.has_value()) {
        setLastError("SPL1 blob has no cage data");
        return 0u;
    }
    SplinePatchOptions opts{};
    opts.mode     = (mode == 1u) ? SplinePatchMode::Organic : SplinePatchMode::Cad;
    opts.subdiv   = subdiv > 0u ? subdiv : 6u;
    opts.lodScale = lodScale > 0.0f ? lodScale : 1.0f;
    RmfRibbonPlan plan{};
    if (!buildRmfRibbonPlan(*blob.data, opts, plan, &err)) {
        setLastError(err.empty() ? "RMF Ribbon plan build failed" : err);
        return 0u;
    }
    return storeRmfPlanResult(std::move(plan));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_param_solid_from_spl1(
    const uint8_t* spl1Ptr, uint32_t spl1Len, double mmToSceneScale) {
    gLastError.clear();
    if (!spl1Ptr || spl1Len == 0u) {
        setLastError("Empty SPL1 payload");
        return 0u;
    }
    if (!readableInputRange(spl1Ptr, spl1Len, 1u)) {
        setLastError("Out-of-bounds SPL1 payload");
        return 0u;
    }
    SplineAuthoringBlob blob{};
    std::string err;
    if (!decodeSplineBlob(std::span<const u8>(spl1Ptr, spl1Len), blob, &err)) {
        setLastError(err.empty() ? "Invalid SPL1 blob" : err);
        return 0u;
    }
    if (!parametric::isParamSolidType(blob.type)) {
        setLastError("SPL1 type is not a parametric solid");
        return 0u;
    }
    const auto desc = parametric::paramSolidFromSplineBlob(blob, mmToSceneScale > 0.0 ? mmToSceneScale : 0.001);
    CanonicalMesh out{};
    if (!parametric::generateParamSolid(desc, out)) {
        setLastError("Parametric solid generation failed");
        return 0u;
    }
    return storeMeshResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_uv_project(
    const float* pos, uint32_t nv, const uint32_t* idx, uint32_t ni,
    uint32_t kind, float angleLimitDeg, float margin, float creaseAngleDeg) {
    gLastError.clear();
    CanonicalMesh mesh{};
    if (!buildInputMesh(pos, nv, idx, ni, creaseAngleDeg, mesh)) return 0u;
    uv_tools::UvUnwrapParams up{};
    if (angleLimitDeg > 0.0f) up.angleLimitDeg = angleLimitDeg;
    if (margin >= 0.0f) up.islandMargin = margin;
    const auto k = (kind <= 7u) ? static_cast<uv_tools::UvProjectionKind>(kind) : uv_tools::UvProjectionKind::SmartUnwrap;
    if (!uv_tools::applyUvProjection(mesh, k, up)) {
        setLastError("UV projection failed");
        return 0u;
    }
    return storeMeshResult(std::move(mesh));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_procedural_plant(
    uint32_t preset, uint32_t seed, double dayOfYear,
    double growth, double density, double heightMm, double unitScale) {
    gLastError.clear();
    const auto p = (preset < static_cast<uint32_t>(plants::PlantPreset::Count))
                       ? static_cast<plants::PlantPreset>(preset)
                       : plants::PlantPreset::Oak;
    plants::PlantParams params = plants::defaultPlantParams(p, unitScale > 0.0 ? unitScale : 0.001);
    params.seed = seed;
    if (dayOfYear >= 1.0 && dayOfYear <= 365.0) params.dayOfYear = dayOfYear;
    params.growth = growth;
    params.density = density;
    if (heightMm > 0.0) params.heightMm = heightMm;

    CanonicalMesh out{};
    if (!plants::generateProceduralPlant(params, out, 0u, 1u)) {
        setLastError("Procedural plant generation failed");
        return 0u;
    }
    return storeMeshResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_plant_texture_png(
    uint32_t preset, uint32_t isFoliage, double dayOfYear) {
    gLastError.clear();
    const auto p = (preset < static_cast<uint32_t>(plants::PlantPreset::Count))
                       ? static_cast<plants::PlantPreset>(preset)
                       : plants::PlantPreset::Oak;
    std::vector<u8> png = (isFoliage != 0u)
                              ? plants::generateProceduralFoliagePng(p, dayOfYear)
                              : plants::generateProceduralBarkPng(p);
    if (png.empty()) {
        setLastError("Procedural plant PNG generation failed");
        return 0u;
    }
    return storeBytesResult(std::move(png));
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
    params.trunks          = trunks > 0u ? trunks : 1u;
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

FRAME_WASM_EXPORT uint32_t frame_wasm_quad_patch_bvh(
    const float* pos, uint32_t nv, const uint32_t* idx, uint32_t ni) {
    gLastError.clear();
    CanonicalMesh mesh{};
    if (!buildInputMesh(pos, nv, idx, ni, 44.0f, mesh)) return 0u;
    auto bvh = std::make_unique<cad::QuadPatchGpuBvh>();
    std::string err;
    if (!cad::buildQuadPatchGpuBvh(mesh, *bvh, &err)) {
        setLastError(err.empty() ? "QuadPatch BVH build failed" : err);
        return 0u;
    }
    const uint32_t handle = gNextHandle++;
    gQuadBvhs.emplace(handle, std::move(bvh));
    return handle;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_quad_patch_bvh_bytes(uint32_t bvhHandle) {
    gLastError.clear();
    const auto it = gQuadBvhs.find(bvhHandle);
    if (it == gQuadBvhs.end() || !it->second) {
        setLastError("Invalid QuadPatch BVH handle");
        return 0u;
    }
    const cad::QuadPatchGpuBvh& bvh = *it->second;
    const uint32_t nodeCount = static_cast<uint32_t>(bvh.nodes.size());
    const uint32_t triCount  = static_cast<uint32_t>(bvh.tris.size());
    const size_t nodeBytes   = static_cast<size_t>(nodeCount) * sizeof(cad::GpuBvhNode);
    const size_t triBytes    = static_cast<size_t>(triCount) * sizeof(cad::GpuBvhTri);
    std::vector<uint8_t> out(48u + nodeBytes + triBytes, 0u);
    const uint32_t hdr[4] = {0x56425246u /*"FRBV"*/, 1u, nodeCount, triCount};
    std::memcpy(out.data(), hdr, 16u);
    const double norm[4] = {bvh.normCenter.x, bvh.normCenter.y, bvh.normCenter.z, bvh.normScale};
    std::memcpy(out.data() + 16u, norm, 32u);
    if (nodeBytes > 0u) std::memcpy(out.data() + 48u, bvh.nodes.data(), nodeBytes);
    if (triBytes > 0u)  std::memcpy(out.data() + 48u + nodeBytes, bvh.tris.data(), triBytes);
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT void frame_wasm_quad_patch_bvh_free(uint32_t bvhHandle) {
    gQuadBvhs.erase(bvhHandle);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_quad_patch_topo(
    uint32_t bvhHandle,
    const float* pos, uint32_t nv, const uint32_t* idx, uint32_t ni,
    uint32_t targetCells, float creaseAngleDeg) {
    gLastError.clear();
    CanonicalMesh mesh{};
    if (!buildInputMesh(pos, nv, idx, ni, creaseAngleDeg > 0.0f ? creaseAngleDeg : 40.0f, mesh)) return 0u;

    cad::QuadPatchGpuBvh localBvh;
    const cad::QuadPatchGpuBvh* bvhPtr = nullptr;
    if (bvhHandle != 0u) {
        const auto it = gQuadBvhs.find(bvhHandle);
        if (it != gQuadBvhs.end() && it->second && !it->second->nodes.empty()) {
            bvhPtr = it->second.get();
        }
    }
    std::string err;
    if (!bvhPtr) {
        if (!cad::buildQuadPatchGpuBvh(mesh, localBvh, &err)) {
            setLastError(err.empty() ? "QuadPatch BVH build failed" : err);
            return 0u;
        }
        bvhPtr = &localBvh;
    }

    cad::QuadSplinePatchParams qp{};
    qp.targetCells    = targetCells > 0u ? targetCells : 64u;
    qp.creaseAngleDeg = creaseAngleDeg > 0.0f ? creaseAngleDeg : 40.0f;
    cad::QuadPatchGpuTopo topo{};
    if (!cad::buildQuadPatchGpuTopo(mesh, *bvhPtr, qp, topo, nullptr, &err)) {
        setLastError(err.empty() ? "QuadPatch topology build failed" : err);
        return 0u;
    }

    const uint32_t qv = static_cast<uint32_t>(topo.posScale.size());
    const uint32_t numSegs = static_cast<uint32_t>(topo.segs.size());
    const uint32_t numFaces = static_cast<uint32_t>(topo.faceLoops.size());
    const uint32_t adjCount = static_cast<uint32_t>(topo.adjData.size());
    const uint32_t diagCount = static_cast<uint32_t>(topo.diagData.size());
    const uint32_t incCount = static_cast<uint32_t>(topo.incSegData.size());
    uint32_t faceLoopRefsCount = 0u;
    for (const auto& fl : topo.faceLoops) faceLoopRefsCount += static_cast<uint32_t>(fl.size());

    auto a16 = [](size_t n) -> size_t { return (n + 15u) & ~size_t(15u); };
    const size_t bPosScale  = static_cast<size_t>(qv) * 16u;
    const size_t bNrmLock   = static_cast<size_t>(qv) * 16u;
    const size_t bOrigPos   = static_cast<size_t>(qv) * 16u;
    const size_t bVertTopo  = static_cast<size_t>(qv) * sizeof(cad::GpuQuadVertTopo);
    const size_t bVertHard  = static_cast<size_t>(qv) * sizeof(cad::GpuQuadVertHard);
    const size_t bVertInc   = a16(static_cast<size_t>(std::max<uint32_t>(1u, qv)) * 4u);
    const size_t bAdj       = a16(static_cast<size_t>(std::max<uint32_t>(1u, adjCount)) * 4u);
    const size_t bDiag      = a16(static_cast<size_t>(std::max<uint32_t>(1u, diagCount)) * 4u);
    const size_t bIncSeg    = a16(static_cast<size_t>(std::max<uint32_t>(1u, incCount)) * 4u);
    const size_t bSegs      = static_cast<size_t>(std::max<uint32_t>(1u, numSegs)) * sizeof(cad::GpuQuadSeg);
    const size_t bFaceSizes = a16(static_cast<size_t>(std::max<uint32_t>(1u, numFaces)) * 4u);
    const size_t bFaceRefs  = a16(static_cast<size_t>(std::max<uint32_t>(1u, faceLoopRefsCount)) * 4u);

    const size_t totalBytes = 64u + bPosScale + bNrmLock + bOrigPos + bVertTopo + bVertHard +
                              bVertInc + bAdj + bDiag + bIncSeg + bSegs + bFaceSizes + bFaceRefs;
    std::vector<uint8_t> out(totalBytes, 0u);
    const uint32_t hdr[16] = {
        0x54515246u /*"FRQT"*/, 1u,
        qv, numSegs, numFaces,
        topo.relaxIters, topo.ultraCoarseSmooth ? 1u : 0u,
        adjCount, diagCount, incCount, faceLoopRefsCount, topo.proxyTris,
        0u, 0u, 0u, 0u
    };
    std::memcpy(out.data(), hdr, 64u);

    size_t off = 64u;
    auto writeRaw = [&](const void* src, size_t rawBytes, size_t paddedBytes) {
        if (rawBytes > 0u && src) std::memcpy(out.data() + off, src, rawBytes);
        off += paddedBytes;
    };
    writeRaw(topo.posScale.data(),     topo.posScale.size() * 16u, bPosScale);
    writeRaw(topo.nrmLock.data(),      topo.nrmLock.size() * 16u,  bNrmLock);
    writeRaw(topo.origPos.data(),      topo.origPos.size() * 16u,  bOrigPos);
    writeRaw(topo.vertTopo.data(),     topo.vertTopo.size() * sizeof(cad::GpuQuadVertTopo), bVertTopo);
    writeRaw(topo.vertHard.data(),     topo.vertHard.size() * sizeof(cad::GpuQuadVertHard), bVertHard);
    writeRaw(topo.vertIncCount.data(), topo.vertIncCount.size() * 4u, bVertInc);
    writeRaw(topo.adjData.data(),      topo.adjData.size() * 4u,   bAdj);
    writeRaw(topo.diagData.data(),     topo.diagData.size() * 4u,  bDiag);
    writeRaw(topo.incSegData.data(),   topo.incSegData.size() * 4u, bIncSeg);
    writeRaw(topo.segs.data(),         topo.segs.size() * sizeof(cad::GpuQuadSeg), bSegs);

    std::vector<uint32_t> flSizes;
    std::vector<uint32_t> flRefs;
    flSizes.reserve(numFaces);
    flRefs.reserve(faceLoopRefsCount);
    for (const auto& fl : topo.faceLoops) {
        flSizes.push_back(static_cast<uint32_t>(fl.size()));
        for (const auto& r : fl) {
            flRefs.push_back((r.segIdx << 1u) | (r.rev ? 1u : 0u));
        }
    }
    writeRaw(flSizes.data(), flSizes.size() * 4u, bFaceSizes);
    writeRaw(flRefs.data(),  flRefs.size() * 4u,  bFaceRefs);
    return storeBytesResult(std::move(out));
}

// =============================================================================
// Shared Unite Kernel ABI (replaces legacy embedded frame-unite-wasm)
// =============================================================================

FRAME_WASM_EXPORT int frame_wasm_unite_prepare(
    unite_kernel::V* soup, uint32_t n, uint32_t* levels, uint32_t* stats,
    uint32_t resolution, double* cellSize) {
    return unite_kernel::prepare(soup, n, levels, stats, resolution, cellSize);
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
