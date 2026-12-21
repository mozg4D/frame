#pragma once

#include "core/types.hpp"
#include "geometry/mesh_unite.hpp"
#include "gpu/dx12_context.hpp"

#include <array>
#include <atomic>
#include <filesystem>
#include <mutex>

namespace frame::render {

// DirectX 12 Compute Queue GPU Unite Evaluator (Phase 5d).
// Runs the exact same 5 single-source Slang compute shader modules (17 DXIL cs_6_6 entry points)
// that power WebGPU FrameUnite in index.html:
//   1. frame_unite_raster.slang  (small, large [ExecuteIndirect], scan, pack)
//   2. frame_unite_filter.slang  (seed, extend, blurX, blurY, blurZ)
//   3. frame_unite_restore.slang (restore)
//   4. frame_unite_qef.slang     (solveQef)
//   5. frame_unite_relax.slang   (relaxInit, relaxPrepare, relaxPropose, relaxProject,
//                                 relaxValidateVerts, relaxValidateTris)
class Dx12UniteEvaluator final : public cad::UniteGpuBackend {
public:
    static constexpr u32 kDeferredPsoCount = 17u;

    bool init(gpu::Dx12Context& ctx, const std::filesystem::path& shaderDir, bool deferPsos = false);
    void shutdown();

    void compileDeferredPso(u32 index);
    void ensurePipelines();
    bool isInitialized() const { return ctx_ != nullptr; }

    // cad::UniteGpuBackend overrides (thread-safe, pooled monotonically grown VRAM buffers).
    bool rasterizeVolume(unite_kernel::Volume* volume,
                         std::span<const f32> triangles,
                         std::span<const cad::UniteLevelRange> ranges,
                         const f32 origin[3],
                         f32 inv,
                         const int dims[3],
                         int fp,
                         bool& outHermiteOverflow) override;

    bool smoothVolume(unite_kernel::Volume* volume,
                      const int dims[3],
                      f64 radiusCells) override;

    bool solveQefBatch(const f32* qefData,
                       const u32* qefMeta,
                       u32 count,
                       f32* outSolved) override;

    bool relaxMesh(std::vector<f32>& positions,
                   std::span<const u32> indices,
                   const u8* vertexClass,
                   const u8* vertexLocks,
                   const i32* packedField,
                   u32 packedFieldLen,
                   const int dims[3],
                   const f32 origin[3],
                   f32 pitch,
                   const cad::UniteRelaxOptions& opts) override;

    u64 lastDispatchCount() const { return lastDispatchCount_; }

private:
    struct BufView {
        ID3D12Resource* res         = nullptr;
        u32             numElements = 0u;
        u32             stride      = 4u;
    };

    void waitComputeIdle();
    void resetPerSubmissionState();
    void ensureGpuBuffer(gpu::GpuBuffer& buf, u64 neededBytes, D3D12_RESOURCE_FLAGS flags, const wchar_t* name);
    void ensureUploadBuffer(gpu::GpuBuffer& buf, u64 neededBytes, const wchar_t* name);
    void ensureReadbackBuffer(gpu::GpuBuffer& buf, u64 neededBytes, const wchar_t* name);
    D3D12_GPU_VIRTUAL_ADDRESS writeCbv(const void* data, size_t sizeBytes);
    void bindDescriptorTables(ID3D12GraphicsCommandList7* cmd,
                              const std::array<BufView, 3>& srvs,
                              const std::array<BufView, 7>& uavs);
    void clearBufferZero(ID3D12GraphicsCommandList7* cmd, ID3D12Resource* res, u64 sizeBytes);
    void submitAndWait();

    gpu::Dx12Context*     ctx_ = nullptr;
    std::filesystem::path shaderDir_;
    std::mutex            psoMutex_;
    std::mutex            evalMutex_;
    std::array<std::atomic<bool>, kDeferredPsoCount> psoReady_{};

    gpu::ComPtr<ID3D12CommandAllocator>     computeAlloc_;
    gpu::ComPtr<ID3D12GraphicsCommandList7> computeCmd_;
    gpu::ComPtr<ID3D12RootSignature>        rootSig_;
    gpu::ComPtr<ID3D12CommandSignature>     dispatchIndirectSig_;
    gpu::ComPtr<ID3D12DescriptorHeap>       gpuHeap_;
    gpu::ComPtr<ID3D12DescriptorHeap>       cpuClearHeap_;
    u32                                     descInc_        = 0u;
    u32                                     gpuDescCursor_  = 0u;
    u32                                     cpuClearCursor_ = 0u;
    u64                                     lastComputeFenceVal_ = 0u;
    u64                                     lastDispatchCount_   = 0u;

    std::array<gpu::ComPtr<ID3D12PipelineState>, kDeferredPsoCount> psos_{};

    // Pooled reusable upload / CBV / readback buffers
    gpu::GpuBuffer cbvRing_;
    u64            cbvCursor_ = 0u;
    gpu::GpuBuffer uploadBuf_;
    gpu::GpuBuffer readbackBuf_;
    gpu::GpuBuffer hermiteReadbackBuf_;
    gpu::GpuBuffer smallReadbackBuf_;

    // Pooled VRAM compute buffers (reused across calls to eliminate per-dispatch allocation churn)
    gpu::GpuBuffer triBuf_;
    gpu::GpuBuffer eventsBuf_;
    gpu::GpuBuffer stateBuf_;
    gpu::GpuBuffer tasksBuf_;
    gpu::GpuBuffer taskIndirectBuf_;
    gpu::GpuBuffer packedBuf_;
    gpu::GpuBuffer hermiteOutBuf_;
    gpu::GpuBuffer hermiteHeadBuf_;
    gpu::GpuBuffer rayRangesBuf_;

    gpu::GpuBuffer filterSrcBuf_;
    gpu::GpuBuffer filterABuf_;
    gpu::GpuBuffer filterBBuf_;
    gpu::GpuBuffer filterCBuf_;
    gpu::GpuBuffer filterOutBuf_;

    gpu::GpuBuffer restoreRawBuf_;
    gpu::GpuBuffer restoreBaseBuf_;
    gpu::GpuBuffer restoreSmoothBuf_;
    gpu::GpuBuffer restoreOutBuf_;

    gpu::GpuBuffer qefDataBuf_;
    gpu::GpuBuffer qefMetaBuf_;
    gpu::GpuBuffer qefOutBuf_;

    gpu::GpuBuffer relaxPosABuf_;
    gpu::GpuBuffer relaxPosBBuf_;
    gpu::GpuBuffer relaxPropBuf_;
    gpu::GpuBuffer relaxRefNormBuf_;
    gpu::GpuBuffer relaxNormBuf_;
    gpu::GpuBuffer relaxStateBuf_;
    gpu::GpuBuffer relaxAdjBuf_;
    gpu::GpuBuffer relaxIdxBuf_;
    gpu::GpuBuffer relaxFieldBuf_;
    gpu::GpuBuffer relaxStatusBuf_;
};

} // namespace frame::render
