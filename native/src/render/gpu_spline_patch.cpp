#include "render/gpu_spline_patch.hpp"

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
    u32 previewBase;
};
static_assert(sizeof(RmfPushConstants) == 52);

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

    layouts_.clear();
    layoutBytes_ = 0;
    for (auto* w : {&full_, &preview_}) {
        for (auto* buffer : {&w->points, &w->edges, &w->cells, &w->tasks, &w->meta, &w->edgeTables, &w->cellPackets})
            ctx_->destroyBuffer(*buffer);
    }
    ctx_->destroyBuffer(outVerticesBuf_);
    ctx_->destroyBuffer(uploadStaging_);
    ctx_->destroyBuffer(readbackStaging_);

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

void Dx12SplinePatchGenerator::ensureBuffer(gpu::GpuBuffer& buf, u32 needed, const wchar_t* name,
                                            bool uav, u32 stride) {
    const u32 cap = static_cast<u32>(buf.sizeBytes / stride);
    if (buf.valid() && cap >= needed) return;
    ctx_->destroyBuffer(buf);
    const u32 count = std::max(needed, cap ? 2u * cap : 256u);
    buf = ctx_->createBuffer(static_cast<u64>(count) * stride, D3D12_HEAP_TYPE_DEFAULT,
                             uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE, name);
    ctx_->createBufferSrv(buf, count, stride, false);
    if (uav) ctx_->createBufferUav(buf, count, stride);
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

void Dx12SplinePatchGenerator::recordPlan(ID3D12GraphicsCommandList7* cmd,
                                          const RmfRibbonPlan& plan, f32 posScale,
                                          std::span<const Vec4f> meta, const gpu::GpuBuffer& output,
                                          u32 vertexBase, u32 frameIndex, bool first) {
    const bool preview = vertexBase != kInvalidU32;
    Workspace& w = preview ? preview_ : full_;
    const u32 aliasCount = plan.aliasCount;
    ensureBuffer(w.points, static_cast<u32>(plan.cageVerts.size()), L"RmfCageVerts");
    ensureBuffer(w.edges, static_cast<u32>(plan.cageEdges.size()), L"RmfCageEdges");
    ensureBuffer(w.cells, 2u * plan.cellCount, L"RmfCellDefs");
    ensureBuffer(w.tasks, static_cast<u32>(plan.aliasTasks.size() / 4u), L"RmfAliasTasks");
    ensureBuffer(w.meta, static_cast<u32>(meta.size()), L"RmfAliasMeta");
    if (plan.mode == SplinePatchMode::Cad) {
        ensureBuffer(w.edgeTables, plan.edgeCount * kRmfEdgeStride, L"RmfEdgeTables", true);
        ensureBuffer(w.cellPackets, plan.cellCount * kRmfCellStride, L"RmfCellPackets", true);
    }

    // Use the Direct frame's upload ring for a held gesture. The destination
    // IDs and cell definitions stay resident until the next gesture.
    struct Upload { gpu::GpuBuffer* target; std::span<const std::byte> data; u64 skip = 0; };
    const u64 fixed = first ? 0ull : 16ull * aliasCount;
    const Upload inputs[] = {
        {&w.points, std::as_bytes(std::span(plan.cageVerts))},
        {&w.edges, std::as_bytes(std::span(plan.cageEdges))},
        {&w.cells, first ? std::as_bytes(std::span(plan.cellDefs)) : std::span<const std::byte>{}},
        {&w.tasks, std::as_bytes(std::span(plan.aliasTasks)).subspan(fixed), fixed},
        {&w.meta, std::as_bytes(meta)}
    };
    u64 bytes = 0;
    for (const auto& in : inputs) bytes += in.data.size();
    gpu::Dx12Context::TempAllocation stage;
    if (preview) {
        stage = ctx_->allocFrameUpload(frameIndex, bytes, 16);
    } else {
        if (!uploadStaging_.valid() || uploadStagingCap_ < bytes) {
            ctx_->destroyBuffer(uploadStaging_);
            uploadStagingCap_ = std::max<u64>(bytes, 65536ull);
            uploadStaging_ = ctx_->createBuffer(uploadStagingCap_, D3D12_HEAP_TYPE_UPLOAD,
                                                D3D12_RESOURCE_FLAG_NONE, L"RmfUploadStaging");
        }
        stage.cpu = uploadStaging_.mapped;
        stage.resource = uploadStaging_.resource.Get();
    }
    ID3D12DescriptorHeap* heaps[] = {ctx_->bindlessHeap().heap()};
    cmd->SetDescriptorHeaps(1, heaps);
    cmd->SetComputeRootSignature(ctx_->globalRootSignature());
    D3D12_BUFFER_BARRIER barriers[6]{};
    u32 count = 0;
    u64 offset = 0;
    for (const auto& in : inputs) {
        if (in.data.empty()) continue;
        auto* dst = in.target->resource.Get();
        std::memcpy(static_cast<u8*>(stage.cpu) + offset, in.data.data(), in.data.size());
        cmd->CopyBufferRegion(dst, in.skip, stage.resource, stage.offset + offset, in.data.size());
        offset += in.data.size();
        barriers[count++] = gpu::Dx12Context::makeBufferBarrier(dst, D3D12_BARRIER_SYNC_COPY,
            D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_SHADER_RESOURCE);
    }
    if (plan.mode == SplinePatchMode::Cad) {
        barriers[count++] = gpu::Dx12Context::makeBufferBarrier(w.edgeTables.resource.Get(),
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS);
    }
    gpu::Dx12Context::emitBarriers(cmd, {barriers, count}, {});

    RmfPushConstants push{};
    push.cageVertsSrv   = w.points.srvIndex;
    push.cageEdgesSrv   = w.edges.srvIndex;
    push.edgeTablesBuf  = w.edgeTables.uavIndex;
    push.cellDefsSrv    = w.cells.srvIndex;
    push.cellPacketsBuf = w.cellPackets.uavIndex;
    push.aliasTasksSrv  = w.tasks.srvIndex;
    push.aliasMetaSrv   = w.meta.srvIndex;
    push.outVerticesUav = output.uavIndex;
    push.edgeCount      = plan.edgeCount;
    push.cellCount      = plan.cellCount;
    push.aliasCount     = aliasCount;
    push.posScale       = posScale;
    push.previewBase    = vertexBase;

    auto dispatch2D = [&](u32 groups) {
        if (groups == 0u) return;
        const u32 gx = std::min(groups, 65535u);
        const u32 gy = (groups + 65534u) / 65535u;
        cmd->Dispatch(gx, gy, 1u);
    };

    if (plan.mode == SplinePatchMode::Organic) {
        compileDeferredPso(3u);
        // SYNC-009 Single-Pass Organic SplinePatch dispatch (Ferguson/Farin/Charrot-Gregory, zero edgeTables/cellPackets!)
        auto preOut = gpu::Dx12Context::makeBufferBarrier(
            output.resource.Get(),
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS);
        gpu::Dx12Context::emitBarriers(cmd, {&preOut, 1}, {});

        cmd->SetPipelineState(psoOrganicEval_.Get());
        cmd->SetComputeRoot32BitConstants(0, sizeof(push) / 4, &push, 0);
        dispatch2D((aliasCount + 127u) / 128u);
    } else {
        // Pass 1: csPrepEdges (16-step Bishop/RMF frames + arc lengths)
        compileDeferredPso(0u);
        compileDeferredPso(1u);
        compileDeferredPso(2u);
        cmd->SetPipelineState(psoPrepEdges_.Get());
        cmd->SetComputeRoot32BitConstants(0, sizeof(push) / 4, &push, 0);
        dispatch2D((plan.edgeCount + 63u) / 64u);

        D3D12_BUFFER_BARRIER preP2[2]{
            gpu::Dx12Context::makeBufferBarrier(w.edgeTables.resource.Get(),  D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE),
            gpu::Dx12Context::makeBufferBarrier(w.cellPackets.resource.Get(), D3D12_BARRIER_SYNC_ALL,             D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_COMMON,           D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
        };
        gpu::Dx12Context::emitBarriers(cmd, preP2, {});

        // Pass 2: csPrepCells (Cross-field + translation/ruled/tri/digon/pent packets)
        push.edgeTablesBuf = w.edgeTables.srvIndex;
        cmd->SetPipelineState(psoPrepCells_.Get());
        cmd->SetComputeRoot32BitConstants(0, sizeof(push) / 4, &push, 0);
        dispatch2D((plan.cellCount + 63u) / 64u);

        D3D12_BUFFER_BARRIER preP3[2]{
            gpu::Dx12Context::makeBufferBarrier(w.cellPackets.resource.Get(), D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE),
            gpu::Dx12Context::makeBufferBarrier(output.resource.Get(), D3D12_BARRIER_SYNC_ALL,             D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_COMMON,           D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
        };
        gpu::Dx12Context::emitBarriers(cmd, preP3, {});

        // Pass 3: csEvalAliases -> Direct VRAM GpuVertex[] output!
        push.cellPacketsBuf = w.cellPackets.srvIndex;
        cmd->SetPipelineState(psoEvalAliases_.Get());
        cmd->SetComputeRoot32BitConstants(0, sizeof(push) / 4, &push, 0);
        dispatch2D((aliasCount + 127u) / 128u);
    }
}

void Dx12SplinePatchGenerator::recordPreview(ID3D12GraphicsCommandList7* cmd, u32 frame,
                                             const RmfRibbonDrag& drag, const gpu::GpuBuffer& target,
                                             u32 base, bool first) {
    FRAME_ASSERT(drag.ready && cmd && ctx_ && target.uavIndex != kInvalidU32);
    FRAME_ASSERT((u64(base) + drag.aliasLimit) * sizeof(GpuVertex) <= target.sizeBytes);
    recordPlan(cmd, drag.plan, 0.001f, drag.boundary, target, base, frame, first);
    auto finish = gpu::Dx12Context::makeBufferBarrier(target.resource.Get(),
        D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_ALL,
        D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE);
    gpu::Dx12Context::emitBarriers(cmd, {&finish, 1}, {});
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

    const u32 aliasCount = plan.aliasCount;
    if (plan.aliasTasks.size() < size_t(aliasCount) * 4u || plan.aliasUvs.size() < aliasCount) return false;
    ensureBuffer(outVerticesBuf_, aliasCount, L"RmfOutVertices", true, sizeof(GpuVertex));

    // Pack alias metadata (xy = uv, z = asfloat(edgeFlags), w = 0)
    std::vector<Vec4f> meta(aliasCount);
    for (u32 i = 0; i < aliasCount; ++i) {
        f32 efAsF = 0.0f;
        const u32 ef = i < plan.aliasEdgeFlags.size() ? plan.aliasEdgeFlags[i] : 0u;
        std::memcpy(&efAsF, &ef, sizeof(f32));
        meta[i] = {plan.aliasUvs[i].x, plan.aliasUvs[i].y, efAsF, 0.0f};
    }

    DX_CHECK(computeAlloc_->Reset());
    DX_CHECK(computeCmd_->Reset(computeAlloc_.Get(), nullptr));
    recordPlan(computeCmd_.Get(), plan, posScale, meta, outVerticesBuf_);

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
    SplinePatchOptions planOpts = options;
    planOpts.coordScale = 1000.0;
    // Consume the same rows that were just uploaded. Keep a bounded FIFO
    // across meshes and let old scene summaries release their references.
    RmfRibbonLayout layout;
    auto* retain = options.outLayout && options.lodScale == 1.0f ? &layout : nullptr;
    std::string error;
    if (!buildRmfRibbonPlan(cage, planOpts, plan, &error, retain)) {
        if (!error.empty()) std::fprintf(stderr, "Frame CAD plan: %s\n", error.c_str());
        return false;
    }
    posScale *= 0.001f;
    GpuGeneratedMeshRef ref{};
    if (!evaluatePlanOnComputeQueue(plan, posScale, ref, true)) return false;
    if (outGpuMs) *outGpuMs = static_cast<f64>(ref.lastGpuMs);
    if (!readbackToCanonicalMesh(plan, outMesh)) return false;
    if (retain && layout.gpuCellCount) {
        layout.cellDefs = std::move(plan.cellDefs);
        layout.aliasTasks = std::move(plan.aliasTasks);
        constexpr size_t budget = 8u << 20;
        const size_t bytes = layout.bytes();
        if (bytes <= budget) {
            while (layoutBytes_ + bytes > budget) {
                layoutBytes_ -= layouts_.front()->bytes();
                layouts_.pop_front();
            }
            layouts_.push_back(std::make_shared<RmfRibbonLayout>(std::move(layout)));
            layoutBytes_ += bytes;
            *options.outLayout = layouts_.back();
        }
    }
    return true;
}

} // namespace frame::render
