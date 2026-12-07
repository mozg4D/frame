#pragma once

#include "core/types.hpp"
#include "geometry/quad_spline_patch.hpp"
#include "gpu/dx12_context.hpp"

#include <array>
#include <atomic>
#include <filesystem>
#include <mutex>
#include <vector>

namespace frame::render {

// ============================================================================
// DX12 Compute Solver for Quad-to-SplinePatch (Relaxation + Bezier Fit + G1 Align)
// Caches the full-res triangle BVH in VRAM across interactive `cells` changes so
// scrubbing the Q tag attribute re-uploads only the tiny quad topology buffers.
// ============================================================================
class Dx12QuadPatchSolver {
public:
    static constexpr u32 kDeferredPsoCount = 3u;

    bool init(gpu::Dx12Context& ctx, const std::filesystem::path& shaderDir, bool deferPsos = false);
    void shutdown();

    void compileDeferredPso(u32 index);
    void ensurePipelines();

    [[nodiscard]] bool isReady() const {
        return ctx_ != nullptr && (psoReady_[0].load(std::memory_order_acquire) || !shaderDir_.empty());
    }

    // Upload or reuse cached GPU BVH for `bvhKey` and execute all 3 compute stages on Compute Queue.
    bool solve(u64 bvhCacheKey,
               const cad::QuadPatchGpuBvh& bvh,
               const cad::QuadPatchGpuTopo& topo,
               std::vector<Vec4f>& outRelaxedPos,
               std::vector<Vec4f>& outSegHandles);

    void invalidateBvhCache() { cachedBvhKey_ = 0ull; cachedBvhNodes_ = 0u; cachedBvhTris_ = 0u; }

private:
    void waitComputeIdle();
    void ensureDefaultBuf(gpu::GpuBuffer& buf, u32& cap, u32 needed, u32 stride,
                          D3D12_RESOURCE_FLAGS flags, bool needSrv, bool needUav, const wchar_t* name);
    void ensureUploadBuf(u64 neededBytes);
    void ensureReadbackBuf(u64 neededBytes);

    gpu::Dx12Context*     ctx_ = nullptr;
    std::filesystem::path shaderDir_;
    std::mutex            psoMutex_;
    std::array<std::atomic<bool>, kDeferredPsoCount> psoReady_{};

    gpu::ComPtr<ID3D12CommandAllocator>    computeAlloc_;
    gpu::ComPtr<ID3D12GraphicsCommandList7> computeCmd_;
    gpu::ComPtr<ID3D12Fence>               computeFence_;
    HANDLE                                 computeEvent_ = nullptr;
    u64                                    computeFenceVal_ = 0;

    gpu::ComPtr<ID3D12PipelineState> psoRelax_;
    gpu::ComPtr<ID3D12PipelineState> psoBezierFit_;
    gpu::ComPtr<ID3D12PipelineState> psoG1Align_;

    // Cached BVH VRAM buffers (retained across `cells` scrubs on the same source mesh)
    u64            cachedBvhKey_   = 0ull;
    u32            cachedBvhNodes_ = 0u;
    u32            cachedBvhTris_  = 0u;
    gpu::GpuBuffer bvhNodesBuf_;    u32 bvhNodesCap_ = 0u;
    gpu::GpuBuffer bvhTrisBuf_;     u32 bvhTrisCap_  = 0u;

    // Topology + ping-pong compute buffers (per-buffer capacities prevent ping-pong size mismatch!)
    gpu::GpuBuffer posBuf_[2];      u32 posCap_[2]     = {0u, 0u};
    gpu::GpuBuffer nrmBuf_[2];      u32 nrmCap_[2]     = {0u, 0u};
    gpu::GpuBuffer origPosBuf_;     u32 origPosCap_    = 0u;
    gpu::GpuBuffer vertTopoBuf_;    u32 vertTopoCap_   = 0u;
    gpu::GpuBuffer vertHardBuf_;    u32 vertHardCap_   = 0u;
    gpu::GpuBuffer vertIncCntBuf_;  u32 vertIncCap_    = 0u;
    gpu::GpuBuffer adjBuf_;         u32 adjCap_        = 0u;
    gpu::GpuBuffer diagBuf_;        u32 diagCap_       = 0u;
    gpu::GpuBuffer incSegBuf_;      u32 incSegCap_     = 0u;
    gpu::GpuBuffer segsBuf_;        u32 segsCap_       = 0u;
    gpu::GpuBuffer handlesBuf_[2];  u32 handlesCap_[2] = {0u, 0u};

    // Staging rings
    gpu::GpuBuffer uploadStaging_;   u64 uploadCap_   = 0ull;
    gpu::GpuBuffer readbackStaging_; u64 readbackCap_ = 0ull;
};

} // namespace frame::render
