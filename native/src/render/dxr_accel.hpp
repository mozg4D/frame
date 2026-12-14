#pragma once

#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "gpu/dx12_context.hpp"

#include <atomic>
#include <filesystem>
#include <mutex>
#include <span>
#include <vector>

namespace frame::render {

// 16-byte per-mesh raytracing lookup table entry (maps BLAS PrimitiveIndex -> canonical vertices & K.faces material slot)
struct DxrMeshDesc {
    u32 indexBase  = 0; // Offset into flat uint32 dxrIndices[] (3 indices per triangle)
    u32 triMatBase = 0; // Offset into packed uint32 dxrTriMats[] (4 x u8 material slots per u32)
    u32 triCount   = 0;
    u32 vertexBase = 0; // Offset into shared VisBufRenderer MegaVertices[] (zero vertex duplication!)
};
static_assert(sizeof(DxrMeshDesc) == 16);

struct DxrAccelStats {
    u32 blasCount           = 0;
    u32 compactedBlasCount  = 0;
    u32 updatableBlasCount  = 0;
    u64 blasUncompactedBytes = 0;
    u64 blasCompactedBytes  = 0;
    u64 tlasBytes           = 0;
    u32 tlasInstanceCount   = 0;
    f32 lastBlasBuildMs     = 0.0f;
    f32 lastBlasRefitMs     = 0.0f;
};

// Direct DX12 DXR 1.1 Acceleration Structure Manager:
// - Builds compacted static BLAS (ALLOW_COMPACTION, ~40-55% VRAM savings) and updatable BLAS (ALLOW_UPDATE)
//   directly over VisBufRenderer's shared MegaVertices[] buffer (zero vertex memory duplication!).
// - Supports in-place GPU BLAS Refit on the dedicated Async ComputeQueue (for Morph / Neira / SplinePatch).
// - Builds/updates two-level Floating Origin TLAS (Float3x4 relative to gpuOrigin) via GPU compute shader.
class DxrAccelManager {
public:
    bool init(gpu::Dx12Context& ctx, const std::filesystem::path& shaderDir, bool deferPsos = false);
    void shutdown();
    void ensurePipelines();

    bool isSupported() const { return supported_; }
    bool hasTlas() const { return tlasValid_ && tlasSrvIndex_ != kInvalidU32; }

    // Builds BLASes for all uploaded meshes sharing `megaVerticesBuf` (LOD0 exact canonical geometry + K.faces slots).
    // When `activeMeshMask` is non-empty, slots with `activeMeshMask[mIdx] == 0` are skipped without allocating BLAS VRAM.
    bool buildBlasFromMeshes(std::span<const MeshletizedMesh> meshes,
                             const gpu::GpuBuffer& megaVerticesBuf,
                             std::span<const u32> meshVertexBases,
                             std::span<const bool> allowUpdateFlags = {},
                             std::span<const u8> activeMeshMask = {});

    // Releases BLAS VRAM immediately (via fence-deferred retirement) for any mesh slot with `activeMeshMask[mIdx] == 0`
    // and zeroes its GPU virtual address entry in `blasAddrsBuf_` without rebuilding surviving BLASes.
    u32  pruneDeadBlases(std::span<const u8> activeMeshMask);
    bool hasValidBlas(u32 meshIdx) const {
        return meshIdx < blasEntries_.size() && blasEntries_[meshIdx].buffer.valid();
    }

    // In-place BLAS refit on Async ComputeQueue for dynamic/deformable meshes built with allowUpdate=true.
    bool refitBlasOnComputeQueue(u32 meshIdx,
                                 D3D12_GPU_VIRTUAL_ADDRESS vertexVa,
                                 u32 vertexCount,
                                 u32 vertexStride = sizeof(GpuVertex));

    // Records GPU TLAS instance packing + TLAS build/refit onto `cmd` (direct queue).
    void updateTlas(ID3D12GraphicsCommandList7* cmd,
                    const gpu::GpuBuffer& instancesBuf,
                    u32 instanceCount,
                    bool forceFullBuild);

    u32 tlasSrvIndex() const { return tlasSrvIndex_; }
    u32 rtMeshDescsSrv() const { return rtMeshDescsBuf_.srvIndex; }
    u32 dxrIndicesSrv() const { return dxrIndicesBuf_.srvIndex; }
    u32 dxrTriMatsSrv() const { return dxrTriMatsBuf_.srvIndex; }
    const DxrAccelStats& stats() const { return stats_; }

private:
    struct ComputeCmdSlot {
        gpu::ComPtr<ID3D12CommandAllocator>     alloc;
        gpu::ComPtr<ID3D12GraphicsCommandList7> cmd;
        u64                                     fenceValue = 0;
    };

    void waitComputeIdle();
    u32  acquireRefitCmdSlot();
    void destroyBlasResources();
    void destroyTlasResources();

    struct BlasEntry {
        gpu::GpuBuffer buffer;
        u32            indexBase   = 0;
        u32            triCount    = 0;
        u32            vertexCount = 0;
        bool           allowUpdate = false;
        u64            updateScratchBytes = 0;
    };

    gpu::Dx12Context*     ctx_       = nullptr;
    bool                  supported_ = false;
    std::filesystem::path shaderDir_;
    std::mutex            psoMutex_;
    std::atomic<bool>     psoReady_{false};

    gpu::ComPtr<ID3D12PipelineState> psoBuildTlasInstances_;

    // Dedicated ComputeQueue command list for full BLAS build/compaction + pooled slots for non-blocking in-place refits
    gpu::ComPtr<ID3D12CommandAllocator>     computeAlloc_;
    gpu::ComPtr<ID3D12GraphicsCommandList7> computeCmd_;
    std::vector<ComputeCmdSlot>             refitCmdPool_;

    // Geometry lookup tables for RayQuery hit shading
    gpu::GpuBuffer         dxrIndicesBuf_;   // StructuredBuffer<uint> (3 * totalTris)
    gpu::GpuBuffer         dxrTriMatsBuf_;   // StructuredBuffer<uint> (4 x u8 slots packed per u32)
    gpu::GpuBuffer         rtMeshDescsBuf_;  // StructuredBuffer<DxrMeshDesc>
    gpu::GpuBuffer         blasAddrsBuf_;    // StructuredBuffer<uint2> (lo/hi 64-bit BLAS VAs)
    std::vector<BlasEntry> blasEntries_;
    gpu::GpuBuffer         blasUpdateScratchBuf_;

    // TLAS resources
    gpu::GpuBuffer tlasInstancesBuf_; // Raw UAV/SRV: D3D12_RAYTRACING_INSTANCE_DESC[cap]
    gpu::GpuBuffer tlasScratchBuf_;
    gpu::GpuBuffer tlasResultBuf_;
    u32            tlasCapacity_          = 0;
    u32            lastTlasInstanceCount_ = 0;
    u32            tlasSrvIndex_          = kInvalidU32;
    bool           tlasValid_             = false;

    DxrAccelStats  stats_{};
};

} // namespace frame::render
