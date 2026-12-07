#pragma once

#include "core/types.hpp"
#include "geometry/gpu_geometry_generator.hpp"
#include "geometry/rmf_ribbon_plan.hpp"
#include "gpu/dx12_context.hpp"

#include <array>
#include <atomic>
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
    bool evaluatePlanOnComputeQueue(const RmfRibbonPlan& plan, f32 posScale, GpuGeneratedMeshRef& outRef);

    // Optional diagnostic / meshletization readback from VRAM outVerticesBuf_ into CanonicalMesh.
    bool readbackToCanonicalMesh(const RmfRibbonPlan& plan, CanonicalMesh& outMesh);

    // Full GPU-accelerated evaluation convenience: builds RmfRibbonPlan (CAD or Organic), dispatches on ComputeQueue,
    // and reads back into a ready-to-meshletize CanonicalMesh.
    bool evaluateCageOnGpu(const SplineCageData& cage,
                           const SplinePatchOptions& options,
                           f32 posScale,
                           CanonicalMesh& outMesh,
                           f64* outGpuMs = nullptr);

    const gpu::GpuBuffer& outputVertexBuffer() const { return outVerticesBuf_; }

private:
    void ensureBuffer(gpu::GpuBuffer& buf, u32& cap, u32 needed, u32 stride,
                      D3D12_RESOURCE_FLAGS flags, bool needSrv, bool needUav, const wchar_t* name);
    void waitComputeIdle();

    gpu::Dx12Context*     ctx_ = nullptr;
    std::filesystem::path shaderDir_;
    std::mutex            psoMutex_;
    std::array<std::atomic<bool>, kDeferredPsoCount> psoReady_{};

    gpu::ComPtr<ID3D12CommandAllocator>     computeAlloc_;
    gpu::ComPtr<ID3D12GraphicsCommandList7> computeCmd_;
    gpu::ComPtr<ID3D12Fence>                computeFence_;
    HANDLE                                  computeEvent_ = nullptr;
    u64                                     computeFenceVal_ = 0;

    gpu::ComPtr<ID3D12PipelineState> psoPrepEdges_;
    gpu::ComPtr<ID3D12PipelineState> psoPrepCells_;
    gpu::ComPtr<ID3D12PipelineState> psoEvalAliases_;
    gpu::ComPtr<ID3D12PipelineState> psoOrganicEval_;

    // Persistent reusable GPU compute buffers (grown monotonically to avoid per-edit churn)
    gpu::GpuBuffer cageVertsBuf_;   u32 cageVertsCap_   = 0;
    gpu::GpuBuffer cageEdgesBuf_;   u32 cageEdgesCap_   = 0;
    gpu::GpuBuffer edgeTablesBuf_;  u32 edgeTablesCap_  = 0;
    gpu::GpuBuffer cellDefsBuf_;    u32 cellDefsCap_    = 0;
    gpu::GpuBuffer cellPacketsBuf_; u32 cellPacketsCap_ = 0;
    gpu::GpuBuffer aliasTasksBuf_;  u32 aliasTasksCap_  = 0;
    gpu::GpuBuffer aliasMetaBuf_;   u32 aliasMetaCap_   = 0;
    gpu::GpuBuffer outVerticesBuf_; u32 outVerticesCap_ = 0;
    gpu::GpuBuffer uploadStaging_;  u64 uploadStagingCap_ = 0;

    u32 lastAliasCount_ = 0;
    f32 lastPosScale_   = 1.0f;
};

} // namespace frame::render
