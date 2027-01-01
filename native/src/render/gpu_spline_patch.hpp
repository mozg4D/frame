#pragma once

#include "core/types.hpp"
#include "geometry/rmf_ribbon_plan.hpp"
#include "gpu/dx12_context.hpp"

#include <array>
#include <atomic>
#include <deque>
#include <filesystem>
#include <mutex>

namespace frame::render {

// Held drags write directly into the visible vertex buffer. A committed
// surface evaluates the same plan once and reads it back for meshlet packing.
class Dx12SplinePatchGenerator final {
public:
    static constexpr u32 kDeferredPsoCount = 4u;

    bool init(gpu::Dx12Context& ctx, const std::filesystem::path& shaderDir, bool deferPsos = false);
    void shutdown();

    void compileDeferredPso(u32 index);
    void ensurePipelines();

    bool evaluate(RmfRibbonWork& work, CanonicalMesh& outMesh);
    void recordPreview(ID3D12GraphicsCommandList7* cmd, u32 frame, const RmfRibbonDrag& drag,
                       const gpu::GpuBuffer& target, u32 base, bool first);

    u64                   readbackBufferCapacityBytes() const { return readbackStagingCap_; }

private:
    // Independent workspaces keep a queued Direct preview separate from a
    // canonical compute evaluation (save, release, Undo or a new scene).
    struct Workspace {
        gpu::GpuBuffer points, edges, cells, tasks, meta, edgeTables, cellPackets;
    } full_, preview_;
    std::deque<std::shared_ptr<const RmfRibbonLayout>> layouts_;
    size_t layoutBytes_ = 0;
    gpu::GpuBuffer outVerticesBuf_;
    void ensureBuffer(gpu::GpuBuffer& buf, u32 needed, const wchar_t* name,
                      bool uav = false, u32 stride = 16);
    void recordPlan(ID3D12GraphicsCommandList7* cmd, const RmfRibbonPlan& plan, f32 posScale,
                    std::span<const Vec4f> meta, const gpu::GpuBuffer& output,
                    u32 vertexBase = kInvalidU32, u32 frameIndex = 0, bool first = true);
    void ensureReadbackBuffer(u64 neededBytes);

    gpu::Dx12Context*     ctx_ = nullptr;
    std::filesystem::path shaderDir_;
    std::mutex            psoMutex_;
    std::array<std::atomic<bool>, kDeferredPsoCount> psoReady_{};

    gpu::ComPtr<ID3D12CommandAllocator>     computeAlloc_;
    gpu::ComPtr<ID3D12GraphicsCommandList7> computeCmd_;

    gpu::ComPtr<ID3D12PipelineState> psoPrepEdges_;
    gpu::ComPtr<ID3D12PipelineState> psoPrepCells_;
    gpu::ComPtr<ID3D12PipelineState> psoEvalAliases_;
    gpu::ComPtr<ID3D12PipelineState> psoOrganicEval_;

    // Persistent reusable GPU compute & readback buffers (grown monotonically to avoid per-edit churn)
    gpu::GpuBuffer uploadStaging_;   u64 uploadStagingCap_  = 0;
    gpu::GpuBuffer readbackStaging_; u64 readbackStagingCap_ = 0;
};

} // namespace frame::render
