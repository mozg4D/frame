#pragma once

#include "core/types.hpp"
#include "geometry/gpu_geometry_generator.hpp"
#include "geometry/rmf_ribbon_plan.hpp"
#include "gpu/dx12_context.hpp"

#include <array>
#include <atomic>
#include <deque>
#include <filesystem>
#include <mutex>

namespace frame::render {

// Direct DX12 Compute Queue GPU RMF-Ribbon SplinePatch Generator (SYNC-006).
// Executes csPrepEdges -> csPrepCells -> csEvalAliases asynchronously on Dx12Context::computeQueue()
// directly into a VRAM GpuVertex[] buffer with ZERO CPU readback required for rendering.
class Dx12SplinePatchGenerator final : public IGpuGeometryGenerator {
public:
    static constexpr u32 kDeferredPsoCount = 4u;

    bool init(gpu::Dx12Context& ctx, const std::filesystem::path& shaderDir, bool deferPsos = false);
    void shutdown();

    void compileDeferredPso(u32 index);
    void ensurePipelines();

    const char* name() const override { return "Dx12RmfRibbonSplinePatch"; }

    // IGpuGeometryGenerator contract: decodes SPL1 blob, builds topology plan, dispatches 3-pass RMF-Ribbon
    // directly on DX12 Compute Queue into VRAM (no CPU readback).
    bool dispatchGenerate(const GeneratorInputBlob& input, GpuGeneratedMeshRef& outRef) override;

    // Direct structured dispatch from an already-built RmfRibbonPlan into VRAM GpuVertex[].
    // When `copyToReadback` is true, copies outVerticesBuf_ into the pooled readbackStaging_ buffer in the same ComputeQueue submission.
    bool evaluatePlanOnComputeQueue(const RmfRibbonPlan& plan, f32 posScale, GpuGeneratedMeshRef& outRef, bool copyToReadback = false);

    // Optional diagnostic / meshletization readback from VRAM outVerticesBuf_ into CanonicalMesh (uses pooled readbackStaging_).
    bool readbackToCanonicalMesh(const RmfRibbonPlan& plan, CanonicalMesh& outMesh);

    // Full GPU-accelerated evaluation convenience: builds RmfRibbonPlan (CAD or Organic), dispatches on ComputeQueue,
    // and reads back via pooled readbackStaging_ into a ready-to-meshletize CanonicalMesh.
    bool evaluateCageOnGpu(const SplineCageData& cage,
                           const SplinePatchOptions& options,
                           f32 posScale,
                           CanonicalMesh& outMesh,
                           f64* outGpuMs = nullptr);

    void recordPreview(ID3D12GraphicsCommandList7* cmd, u32 frame, const RmfRibbonDrag& drag,
                       const gpu::GpuBuffer& target, u32 base, bool first);

    const gpu::GpuBuffer& outputVertexBuffer() const { return outVerticesBuf_; }
    u64                   readbackBufferCapacityBytes() const { return readbackStagingCap_; }
    u64                   lastComputeFenceValue() const { return lastComputeFenceVal_; }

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
    void waitComputeIdle();

    gpu::Dx12Context*     ctx_ = nullptr;
    std::filesystem::path shaderDir_;
    std::mutex            psoMutex_;
    std::array<std::atomic<bool>, kDeferredPsoCount> psoReady_{};

    gpu::ComPtr<ID3D12CommandAllocator>     computeAlloc_;
    gpu::ComPtr<ID3D12GraphicsCommandList7> computeCmd_;
    u64                                     lastComputeFenceVal_ = 0;

    gpu::ComPtr<ID3D12PipelineState> psoPrepEdges_;
    gpu::ComPtr<ID3D12PipelineState> psoPrepCells_;
    gpu::ComPtr<ID3D12PipelineState> psoEvalAliases_;
    gpu::ComPtr<ID3D12PipelineState> psoOrganicEval_;

    // Persistent reusable GPU compute & readback buffers (grown monotonically to avoid per-edit churn)
    gpu::GpuBuffer uploadStaging_;   u64 uploadStagingCap_  = 0;
    gpu::GpuBuffer readbackStaging_; u64 readbackStagingCap_ = 0;

    u32  lastAliasCount_ = 0;
    f32  lastPosScale_   = 1.0f;
    bool readbackFresh_  = false;
};

} // namespace frame::render
