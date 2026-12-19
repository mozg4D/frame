#include "render/gpu_spline_patch.hpp"
#include "geometry/pwa_cage.hpp"

#include <algorithm>
#include <cstring>

namespace frame::render {

namespace {

constexpr u32 kRmfEdgeStride = 21u;
constexpr u32 kRmfCellStride = 36u;

struct RmfPushConstants {
    u32 cageVertsSrv;
    u32 cageEdgesSrv;
    u32 edgeTablesBuf;
    u32 cellDefsSrv;
    u32 cellPacketsBuf;
    u32 aliasTasksSrv;
    u32 aliasMetaSrv;
    u32 outVerticesUav;
    u32 edgeCount;
    u32 cellCount;
    u32 aliasCount;
    f32 posScale;
};
static_assert(sizeof(RmfPushConstants) == 48);

} // namespace

bool Dx12SplinePatchGenerator::init(gpu::Dx12Context& ctx, const std::filesystem::path& shaderDir, bool deferPsos) {
    ctx_       = &ctx;
    shaderDir_ = shaderDir;
    for (auto& f : psoReady_) f.store(false, std::memory_order_relaxed);
    auto* dev = ctx_->device();

    DX_CHECK(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE, IID_PPV_ARGS(&computeAlloc_)));
    DX_CHECK(dev->CreateCommandList(
        0, D3D12_COMMAND_LIST_TYPE_COMPUTE, computeAlloc_.Get(), nullptr, IID_PPV_ARGS(&computeCmd_)));
    DX_CHECK(computeCmd_->Close());
    lastComputeFenceVal_ = 0;
    readbackFresh_       = false;

    if (!deferPsos) ensurePipelines();
    return true;
}

void Dx12SplinePatchGenerator::compileDeferredPso(u32 index) {
    if (index >= kDeferredPsoCount || !ctx_) return;
    if (psoReady_[index].load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(psoMutex_);
    if (psoReady_[index].load(std::memory_order_relaxed) || !ctx_) return;
    auto* dev     = ctx_->device();
    auto* rootSig = ctx_->globalRootSignature();
    auto makeComputePso = [&](const char* dxilName, const wchar_t* debugName) {
        auto bytes = gpu::Dx12Context::loadShaderBinary(shaderDir_ / dxilName);
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = rootSig;
        desc.CS             = {bytes.data(), bytes.size()};
        gpu::ComPtr<ID3D12PipelineState> pso;
        DX_CHECK(dev->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pso)));
        pso->SetName(debugName);
        return pso;
    };
    if (index == 0u)      psoPrepEdges_   = makeComputePso("rmf_prep_edges.dxil",   L"PsoRmfPrepEdges");
    else if (index == 1u) psoPrepCells_   = makeComputePso("rmf_prep_cells.dxil",   L"PsoRmfPrepCells");
    else if (index == 2u) psoEvalAliases_ = makeComputePso("rmf_eval_aliases.dxil", L"PsoRmfEvalAliases");
    else                  psoOrganicEval_ = makeComputePso("rmf_organic_eval.dxil", L"PsoRmfOrganicEval");
    psoReady_[index].store(true, std::memory_order_release);
}

void Dx12SplinePatchGenerator::ensurePipelines() {
    for (u32 i = 0u; i < kDeferredPsoCount; ++i) compileDeferredPso(i);
}

void Dx12SplinePatchGenerator::waitComputeIdle() {
    if (!ctx_ || !ctx_->computeQueue() || !ctx_->computeFence()) return;
    if (lastComputeFenceVal_ > 0) {
        ctx_->waitForComputeFenceValue(lastComputeFenceVal_);
    } else {
        ctx_->waitForComputeFenceValue(ctx_->signalComputeQueue());
    }
}

void Dx12SplinePatchGenerator::shutdown() {
    if (!ctx_) return;
    waitComputeIdle();

    ctx_->destroyBuffer(cageVertsBuf_);
    ctx_->destroyBuffer(cageEdgesBuf_);
    ctx_->destroyBuffer(edgeTablesBuf_);
    ctx_->destroyBuffer(cellDefsBuf_);
    ctx_->destroyBuffer(cellPacketsBuf_);
    ctx_->destroyBuffer(aliasTasksBuf_);
    ctx_->destroyBuffer(aliasMetaBuf_);
    ctx_->destroyBuffer(outVerticesBuf_);
    ctx_->destroyBuffer(uploadStaging_);
    ctx_->destroyBuffer(readbackStaging_);

    cageVertsCap_ = cageEdgesCap_ = edgeTablesCap_ = cellDefsCap_ = 0;
    cellPacketsCap_ = aliasTasksCap_ = aliasMetaCap_ = outVerticesCap_ = 0;
    uploadStagingCap_ = readbackStagingCap_ = 0;
    lastComputeFenceVal_ = 0;
    lastAliasCount_      = 0;
    readbackFresh_       = false;

    psoPrepEdges_.Reset();
    psoPrepCells_.Reset();
    psoEvalAliases_.Reset();
    psoOrganicEval_.Reset();
    for (auto& f : psoReady_) f.store(false, std::memory_order_relaxed);
    shaderDir_.clear();
    computeCmd_.Reset();
    computeAlloc_.Reset();
    ctx_ = nullptr;
}

void Dx12SplinePatchGenerator::ensureReadbackBuffer(u64 neededBytes) {
    const u64 req = std::max<u64>(neededBytes, 65536ull);
    if (readbackStaging_.valid() && readbackStagingCap_ >= req) return;
    ctx_->destroyBuffer(readbackStaging_);
    readbackStagingCap_ = std::max<u64>(req, readbackStagingCap_ > 0ull ? readbackStagingCap_ * 2ull : 65536ull);
    readbackStaging_ = ctx_->createBuffer(
        readbackStagingCap_, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, L"RmfVertexReadbackPool");
}

void Dx12SplinePatchGenerator::ensureBuffer(gpu::GpuBuffer& buf,
                                            u32& cap,
                                            u32 needed,
                                            u32 stride,
                                            D3D12_RESOURCE_FLAGS flags,
                                            bool needSrv,
                                            bool needUav,
                                            const wchar_t* name) {
    const u32 req = std::max<u32>(needed, 1u);
    if (buf.valid() && cap >= req) return;
    ctx_->destroyBuffer(buf);
    cap = std::max<u32>(req, cap > 0 ? cap * 2u : 256u);
    buf = ctx_->createBuffer(static_cast<u64>(cap) * stride, D3D12_HEAP_TYPE_DEFAULT, flags, name);
    if (needSrv) ctx_->createBufferSrv(buf, cap, stride, false);
    if (needUav) ctx_->createBufferUav(buf, cap, stride, false);
}

bool Dx12SplinePatchGenerator::dispatchGenerate(const GeneratorInputBlob& input, GpuGeneratedMeshRef& outRef) {
    outRef = GpuGeneratedMeshRef{};
    if (!ctx_ || input.payload.empty()) return false;

    SplineAuthoringBlob blob{};
    if (!decodeSplineBlob(input.payload, blob) || !blob.data.has_value()) {
        return false;
    }
    SplinePatchOptions opts{};
    if (auto m = blob.findStringParam("mode")) {
        opts.mode = (*m == "organic") ? SplinePatchMode::Organic : SplinePatchMode::Cad;
    }
    if (auto sub = blob.findNumberParam("subdivision")) {
        const i32 s = static_cast<i32>(std::lround(*sub));
        if (s > 0) opts.subdiv = static_cast<u32>(std::clamp(s, 1, static_cast<i32>(kFastPatchMaxSubdiv)));
    } else if (auto fs = blob.findNumberParam("fsubdivision")) {
        const i32 s = static_cast<i32>(std::lround(*fs));
        if (s > 0) {
            opts.mode   = SplinePatchMode::Organic;
            opts.subdiv = static_cast<u32>(std::clamp(s, 1, static_cast<i32>(kFastPatchMaxSubdiv)));
        }
    }
    if (auto lod = blob.findBoolParam("auto lod")) opts.autoLod = *lod;

    RmfRibbonPlan plan{};
    if (!buildRmfRibbonPlan(*blob.data, opts, plan)) return false;
    return evaluatePlanOnComputeQueue(plan, 1.0f, outRef);
}

bool Dx12SplinePatchGenerator::evaluatePlanOnComputeQueue(const RmfRibbonPlan& plan,
                                                          f32 posScale,
                                                          GpuGeneratedMeshRef& outRef,
                                                          bool copyToReadback) {
    outRef = GpuGeneratedMeshRef{};
    if (!ctx_ || plan.edgeCount == 0 || plan.cellCount == 0 || plan.aliasCount == 0) return false;

    const f64 t0 = Clock::nowMs();
    if (lastComputeFenceVal_ > 0) {
        ctx_->waitForComputeFenceValue(lastComputeFenceVal_);
    }
    readbackFresh_ = false;

    const u32 cageVertCount  = static_cast<u32>(plan.cageVerts.size());
    const u32 cageEdgeVec4s  = static_cast<u32>(plan.cageEdges.size());
    const u32 edgeTableVec4s = plan.edgeCount * kRmfEdgeStride;
    const u32 cellDefVec4s   = plan.cellCount * 2u;
    const u32 cellPktVec4s   = plan.cellCount * kRmfCellStride;
    const u32 aliasCount     = plan.aliasCount;
    // Angular knot lookup words follow the per-alias dispatch records.
    const u32 taskCount      = static_cast<u32>(plan.aliasTasks.size() / 4);
    if (taskCount < aliasCount) return false;

    ensureBuffer(cageVertsBuf_,   cageVertsCap_,   cageVertCount,  16, D3D12_RESOURCE_FLAG_NONE, true, false, L"RmfCageVerts");
    ensureBuffer(cageEdgesBuf_,   cageEdgesCap_,   cageEdgeVec4s,  16, D3D12_RESOURCE_FLAG_NONE, true, false, L"RmfCageEdges");
    ensureBuffer(edgeTablesBuf_,  edgeTablesCap_,  edgeTableVec4s, 16, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, true, true, L"RmfEdgeTables");
    ensureBuffer(cellDefsBuf_,    cellDefsCap_,    cellDefVec4s,   16, D3D12_RESOURCE_FLAG_NONE, true, false, L"RmfCellDefs");
    ensureBuffer(cellPacketsBuf_, cellPacketsCap_, cellPktVec4s,   16, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, true, true, L"RmfCellPackets");
    ensureBuffer(aliasTasksBuf_,  aliasTasksCap_,  taskCount,     16, D3D12_RESOURCE_FLAG_NONE, true, false, L"RmfAliasTasks");
    ensureBuffer(aliasMetaBuf_,   aliasMetaCap_,   aliasCount,     16, D3D12_RESOURCE_FLAG_NONE, true, false, L"RmfAliasMeta");
    ensureBuffer(outVerticesBuf_, outVerticesCap_, aliasCount,     sizeof(GpuVertex), D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, true, true, L"RmfOutVertices");

    // Pack alias metadata (xy = uv, z = asfloat(edgeFlags), w = 0)
    std::vector<Vec4f> meta(aliasCount);
    for (u32 i = 0; i < aliasCount; ++i) {
        f32 efAsF = 0.0f;
        const u32 ef = i < plan.aliasEdgeFlags.size() ? plan.aliasEdgeFlags[i] : 0u;
        std::memcpy(&efAsF, &ef, sizeof(f32));
        meta[i] = {plan.aliasUvs[i].x, plan.aliasUvs[i].y, efAsF, 0.0f};
    }

    // Single combined upload staging buffer for all 5 CPU->GPU input arrays
    const u64 bVerts = static_cast<u64>(cageVertCount) * 16ull;
    const u64 bEdges = static_cast<u64>(cageEdgeVec4s) * 16ull;
    const u64 bCells = static_cast<u64>(cellDefVec4s)  * 16ull;
    const u64 bTasks = static_cast<u64>(taskCount)    * 16ull;
    const u64 bMeta  = static_cast<u64>(aliasCount)    * 16ull;

    const u64 offVerts = 0;
    const u64 offEdges = alignUp(offVerts + bVerts, 16);
    const u64 offCells = alignUp(offEdges + bEdges, 16);
    const u64 offTasks = alignUp(offCells + bCells, 16);
    const u64 offMeta  = alignUp(offTasks + bTasks, 16);
    const u64 totalUpload = offMeta + bMeta;

    if (!uploadStaging_.valid() || uploadStagingCap_ < totalUpload) {
        ctx_->destroyBuffer(uploadStaging_);
        uploadStagingCap_ = std::max<u64>(totalUpload, 65536ull);
        uploadStaging_ = ctx_->createBuffer(uploadStagingCap_, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, L"RmfUploadStaging");
    }

    auto* dst = static_cast<u8*>(uploadStaging_.mapped);
    std::memcpy(dst + offVerts, plan.cageVerts.data(),  static_cast<size_t>(bVerts));
    std::memcpy(dst + offEdges, plan.cageEdges.data(),  static_cast<size_t>(bEdges));
    std::memcpy(dst + offCells, plan.cellDefs.data(),   static_cast<size_t>(bCells));
    std::memcpy(dst + offTasks, plan.aliasTasks.data(), static_cast<size_t>(bTasks));
    std::memcpy(dst + offMeta,  meta.data(),            static_cast<size_t>(bMeta));

    // Record all 3 RMF-Ribbon passes onto the dedicated DX12 Compute Queue command list!
    DX_CHECK(computeAlloc_->Reset());
    DX_CHECK(computeCmd_->Reset(computeAlloc_.Get(), nullptr));

    ID3D12DescriptorHeap* heaps[] = {ctx_->bindlessHeap().heap()};
    computeCmd_->SetDescriptorHeaps(1, heaps);
    computeCmd_->SetComputeRootSignature(ctx_->globalRootSignature());

    // Copy inputs -> VRAM
    computeCmd_->CopyBufferRegion(cageVertsBuf_.resource.Get(),  0, uploadStaging_.resource.Get(), offVerts, bVerts);
    computeCmd_->CopyBufferRegion(cageEdgesBuf_.resource.Get(),  0, uploadStaging_.resource.Get(), offEdges, bEdges);
    computeCmd_->CopyBufferRegion(cellDefsBuf_.resource.Get(),   0, uploadStaging_.resource.Get(), offCells, bCells);
    computeCmd_->CopyBufferRegion(aliasTasksBuf_.resource.Get(), 0, uploadStaging_.resource.Get(), offTasks, bTasks);
    computeCmd_->CopyBufferRegion(aliasMetaBuf_.resource.Get(),  0, uploadStaging_.resource.Get(), offMeta,  bMeta);

    D3D12_BUFFER_BARRIER preP1[6]{
        gpu::Dx12Context::makeBufferBarrier(cageVertsBuf_.resource.Get(),  D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_SHADER_RESOURCE),
        gpu::Dx12Context::makeBufferBarrier(cageEdgesBuf_.resource.Get(),  D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_SHADER_RESOURCE),
        gpu::Dx12Context::makeBufferBarrier(cellDefsBuf_.resource.Get(),   D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_SHADER_RESOURCE),
        gpu::Dx12Context::makeBufferBarrier(aliasTasksBuf_.resource.Get(), D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_SHADER_RESOURCE),
        gpu::Dx12Context::makeBufferBarrier(aliasMetaBuf_.resource.Get(),  D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_SHADER_RESOURCE),
        gpu::Dx12Context::makeBufferBarrier(edgeTablesBuf_.resource.Get(), D3D12_BARRIER_SYNC_ALL,  D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_COMMON,    D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
    };
    gpu::Dx12Context::emitBarriers(computeCmd_.Get(), preP1, {});

    RmfPushConstants push{};
    push.cageVertsSrv   = cageVertsBuf_.srvIndex;
    push.cageEdgesSrv   = cageEdgesBuf_.srvIndex;
    push.edgeTablesBuf  = edgeTablesBuf_.uavIndex;
    push.cellDefsSrv    = cellDefsBuf_.srvIndex;
    push.cellPacketsBuf = cellPacketsBuf_.uavIndex;
    push.aliasTasksSrv  = aliasTasksBuf_.srvIndex;
    push.aliasMetaSrv   = aliasMetaBuf_.srvIndex;
    push.outVerticesUav = outVerticesBuf_.uavIndex;
    push.edgeCount      = plan.edgeCount;
    push.cellCount      = plan.cellCount;
    push.aliasCount     = aliasCount;
    push.posScale       = posScale;

    if (plan.mode == SplinePatchMode::Organic) {
        compileDeferredPso(3u);
        // SYNC-009 Single-Pass Organic SplinePatch dispatch (Ferguson/Farin/Charrot-Gregory, zero edgeTables/cellPackets!)
        auto preOut = gpu::Dx12Context::makeBufferBarrier(
            outVerticesBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS);
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&preOut, 1}, {});

        computeCmd_->SetPipelineState(psoOrganicEval_.Get());
        computeCmd_->SetComputeRoot32BitConstants(0, sizeof(push) / 4, &push, 0);
        computeCmd_->Dispatch((aliasCount + 127u) / 128u, 1u, 1u);
    } else {
        // Pass 1: csPrepEdges (16-step Bishop/RMF frames + arc lengths)
        compileDeferredPso(0u);
        compileDeferredPso(1u);
        compileDeferredPso(2u);
        computeCmd_->SetPipelineState(psoPrepEdges_.Get());
        computeCmd_->SetComputeRoot32BitConstants(0, sizeof(push) / 4, &push, 0);
        computeCmd_->Dispatch((plan.edgeCount + 63u) / 64u, 1u, 1u);

        D3D12_BUFFER_BARRIER preP2[2]{
            gpu::Dx12Context::makeBufferBarrier(edgeTablesBuf_.resource.Get(),  D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE),
            gpu::Dx12Context::makeBufferBarrier(cellPacketsBuf_.resource.Get(), D3D12_BARRIER_SYNC_ALL,             D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_COMMON,           D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
        };
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), preP2, {});

        // Pass 2: csPrepCells (Cross-field + translation/ruled/tri/digon/pent packets)
        push.edgeTablesBuf = edgeTablesBuf_.srvIndex;
        computeCmd_->SetPipelineState(psoPrepCells_.Get());
        computeCmd_->SetComputeRoot32BitConstants(0, sizeof(push) / 4, &push, 0);
        computeCmd_->Dispatch((plan.cellCount + 63u) / 64u, 1u, 1u);

        D3D12_BUFFER_BARRIER preP3[2]{
            gpu::Dx12Context::makeBufferBarrier(cellPacketsBuf_.resource.Get(), D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE),
            gpu::Dx12Context::makeBufferBarrier(outVerticesBuf_.resource.Get(), D3D12_BARRIER_SYNC_ALL,             D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_COMMON,           D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
        };
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), preP3, {});

        // Pass 3: csEvalAliases -> Direct VRAM GpuVertex[] output!
        push.cellPacketsBuf = cellPacketsBuf_.srvIndex;
        computeCmd_->SetPipelineState(psoEvalAliases_.Get());
        computeCmd_->SetComputeRoot32BitConstants(0, sizeof(push) / 4, &push, 0);
        computeCmd_->Dispatch((aliasCount + 127u) / 128u, 1u, 1u);
    }

    if (copyToReadback) {
        const u64 rbBytes = static_cast<u64>(aliasCount) * sizeof(GpuVertex);
        ensureReadbackBuffer(rbBytes);

        auto preCopy = gpu::Dx12Context::makeBufferBarrier(
            outVerticesBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COPY,
            D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_COPY_SOURCE);
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&preCopy, 1}, {});
        computeCmd_->CopyBufferRegion(readbackStaging_.resource.Get(), 0, outVerticesBuf_.resource.Get(), 0, rbBytes);
        auto postCopy = gpu::Dx12Context::makeBufferBarrier(
            outVerticesBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_ALL,
            D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_SHADER_RESOURCE);
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&postCopy, 1}, {});
    } else {
        auto postOut = gpu::Dx12Context::makeBufferBarrier(
            outVerticesBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_ALL,
            D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE);
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&postOut, 1}, {});
    }

    DX_CHECK(computeCmd_->Close());
    ID3D12CommandList* lists[] = {computeCmd_.Get()};
    ctx_->computeQueue()->ExecuteCommandLists(1, lists);
    lastComputeFenceVal_ = ctx_->signalComputeQueue();
    ctx_->waitForComputeFenceValue(lastComputeFenceVal_);

    lastAliasCount_ = aliasCount;
    lastPosScale_   = posScale;
    readbackFresh_  = copyToReadback;

    // Conservative local sphere from cage control points (zero GPU readback!)
    Aabb3f cageBox{};
    for (const Vec4f& p : plan.cageVerts) {
        cageBox.expand({p.x * posScale, p.y * posScale, p.z * posScale});
    }
    const Vec3f c = cageBox.center();

    outRef.backendHandle  = reinterpret_cast<u64>(outVerticesBuf_.resource.Get());
    outRef.vertexSrvIndex = outVerticesBuf_.srvIndex;
    outRef.vertexCount    = aliasCount;
    outRef.triangleCount  = plan.triCount;
    outRef.cellCount      = plan.cellCount;
    outRef.lastGpuMs      = static_cast<f32>(Clock::nowMs() - t0);
    outRef.localSphere    = {c.x, c.y, c.z, std::max(cageBox.radius() * 1.35f, 0.01f)};
    outRef.valid          = true;
    return true;
}

bool Dx12SplinePatchGenerator::readbackToCanonicalMesh(const RmfRibbonPlan& plan, CanonicalMesh& outMesh) {
    if (!ctx_ || !outVerticesBuf_.valid() || lastAliasCount_ == 0 || plan.aliasCount != lastAliasCount_) return false;
    if (lastComputeFenceVal_ > 0) {
        ctx_->waitForComputeFenceValue(lastComputeFenceVal_);
    }

    const u64 bytes = static_cast<u64>(lastAliasCount_) * sizeof(GpuVertex);
    if (!readbackFresh_ || !readbackStaging_.valid() || readbackStagingCap_ < bytes) {
        ensureReadbackBuffer(bytes);

        DX_CHECK(computeAlloc_->Reset());
        DX_CHECK(computeCmd_->Reset(computeAlloc_.Get(), nullptr));
        auto b0 = gpu::Dx12Context::makeBufferBarrier(
            outVerticesBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY,
            D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_COPY_SOURCE);
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&b0, 1}, {});
        computeCmd_->CopyBufferRegion(readbackStaging_.resource.Get(), 0, outVerticesBuf_.resource.Get(), 0, bytes);
        auto b1 = gpu::Dx12Context::makeBufferBarrier(
            outVerticesBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_ALL,
            D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_SHADER_RESOURCE);
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&b1, 1}, {});
        DX_CHECK(computeCmd_->Close());
        ID3D12CommandList* lists[] = {computeCmd_.Get()};
        ctx_->computeQueue()->ExecuteCommandLists(1, lists);
        lastComputeFenceVal_ = ctx_->signalComputeQueue();
        ctx_->waitForComputeFenceValue(lastComputeFenceVal_);
        readbackFresh_ = true;
    }

    outMesh = CanonicalMesh{};
    outMesh.name = "GpuRmfRibbonSplinePatch";
    outMesh.positions.resize(lastAliasCount_);
    outMesh.normals.resize(lastAliasCount_);
    outMesh.uvs.resize(lastAliasCount_);
    outMesh.vertexEdgeFlags.resize(lastAliasCount_);
    outMesh.indices      = plan.indices;
    outMesh.triCellIds   = plan.triCellIds;
    outMesh.triEdgeFlags = plan.triEdgeFlags;
    outMesh.hasAuthoredUv = plan.hasAuthoredUv;

    const auto* verts = static_cast<const GpuVertex*>(readbackStaging_.mapped);
    for (u32 i = 0; i < lastAliasCount_; ++i) {
        outMesh.positions[i]       = verts[i].pos;
        outMesh.normals[i]         = unpackOctNormal(verts[i].octNormal);
        outMesh.uvs[i]             = verts[i].uv;
        outMesh.vertexEdgeFlags[i] = verts[i].edgeFlags;
    }
    for (const auto& [aid, p] : plan.exactBoundaryPosOverrides) {
        if (aid < outMesh.positions.size()) outMesh.positions[aid] = p * lastPosScale_;
    }
    outMesh.recomputeBounds();
    return true;
}

bool Dx12SplinePatchGenerator::evaluateCageOnGpu(const SplineCageData& cage,
                                                 const SplinePatchOptions& options,
                                                 f32 posScale,
                                                 CanonicalMesh& outMesh,
                                                 f64* outGpuMs) {
    RmfRibbonPlan plan{};
    if (options.mode == SplinePatchMode::Cad && !options.patchUV && !cage.sourceCells.empty()) {
        std::string error;
        if (!cad::buildPwaCadPlan(cage, options, plan, &error)) {
            if (!error.empty()) std::fprintf(stderr, "Frame CAD plan: %s\n", error.c_str());
            return false;
        }
        posScale *= 0.001f;
    } else if (!buildRmfRibbonPlan(cage, options, plan)) return false;
    GpuGeneratedMeshRef ref{};
    if (!evaluatePlanOnComputeQueue(plan, posScale, ref, true)) return false;
    if (outGpuMs) *outGpuMs = static_cast<f64>(ref.lastGpuMs);
    return readbackToCanonicalMesh(plan, outMesh);
}

} // namespace frame::render
