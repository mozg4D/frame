#include "render/gpu_spline_patch.hpp"
#include "render/shader_source.hpp"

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

    if (!deferPsos) ensurePipelines();
    return true;
}

void Dx12SplinePatchGenerator::compileDeferredPso(u32 index) {
    if (index >= kDeferredPsoCount || !ctx_) return;
    if (psoReady_[index].load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(psoMutex_);
    if (psoReady_[index].load(std::memory_order_relaxed) || !ctx_) return;
    if (index == 0u)      psoPrepEdges_   = makeComputePso(*ctx_, shaderDir_ / "rmf_prep_edges.dxil",   L"PsoRmfPrepEdges");
    else if (index == 1u) psoPrepCells_   = makeComputePso(*ctx_, shaderDir_ / "rmf_prep_cells.dxil",   L"PsoRmfPrepCells");
    else if (index == 2u) psoEvalAliases_ = makeComputePso(*ctx_, shaderDir_ / "rmf_eval_aliases.dxil", L"PsoRmfEvalAliases");
    else                  psoOrganicEval_ = makeComputePso(*ctx_, shaderDir_ / "rmf_organic_eval.dxil", L"PsoRmfOrganicEval");
    psoReady_[index].store(true, std::memory_order_release);
}

void Dx12SplinePatchGenerator::ensurePipelines() {
    for (u32 i = 0u; i < kDeferredPsoCount; ++i) compileDeferredPso(i);
}

void Dx12SplinePatchGenerator::shutdown() {
    if (!ctx_) return;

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
    const size_t fixedMeta = first || !preview ? 0u : sizeof(Vec4f) * RmfRibbonDrag::lookupRows(aliasCount);
    const Upload inputs[] = {
        {&w.points, std::as_bytes(std::span(plan.cageVerts))},
        {&w.edges, std::as_bytes(std::span(plan.cageEdges))},
        {&w.cells, first ? std::as_bytes(std::span(plan.cellDefs)) : std::span<const std::byte>{}},
        {&w.tasks, std::as_bytes(std::span(plan.aliasTasks)).subspan(fixed), fixed},
        {&w.meta, std::as_bytes(meta).subspan(fixedMeta), fixedMeta}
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

bool Dx12SplinePatchGenerator::evaluate(RmfRibbonWork& work, CanonicalMesh& outMesh) {
    auto& plan = work.plan;
    constexpr f32 posScale = 0.001f;
    if (!ctx_ || plan.edgeCount == 0 || plan.cellCount == 0 || plan.aliasCount == 0) return false;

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

    {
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
    }

    DX_CHECK(computeCmd_->Close());
    ID3D12CommandList* lists[] = {computeCmd_.Get()};
    ctx_->computeQueue()->ExecuteCommandLists(1, lists);
    ctx_->waitForComputeFenceValue(ctx_->signalComputeQueue());

    outMesh = CanonicalMesh{};
    outMesh.name = "GpuRmfRibbonSplinePatch";
    outMesh.positions.resize(aliasCount);
    outMesh.normals.resize(aliasCount);
    outMesh.uvs.resize(aliasCount);
    outMesh.vertexEdgeFlags.resize(aliasCount);
    outMesh.indices      = std::move(plan.indices);
    outMesh.patchHardEdges = std::move(plan.patchHardEdges);
    outMesh.triCellIds   = std::move(plan.triCellIds);
    outMesh.triEdgeFlags = std::move(plan.triEdgeFlags);
    outMesh.hasAuthoredUv = plan.hasAuthoredUv;

    const auto* verts = static_cast<const GpuVertex*>(readbackStaging_.mapped);
    for (u32 i = 0; i < aliasCount; ++i) {
        outMesh.positions[i]       = verts[i].pos;
        outMesh.normals[i]         = unpackOctNormal(verts[i].octNormal);
        outMesh.uvs[i]             = verts[i].uv;
        outMesh.vertexEdgeFlags[i] = verts[i].edgeFlags;
    }
    for (const auto& [aid, p] : plan.exactBoundaryPosOverrides) {
        if (aid < outMesh.positions.size()) outMesh.positions[aid] = p * posScale;
    }
    outMesh.recomputeBounds();
    auto& layout = work.layout;
    if (work.destination && layout.gpuCellCount) {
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
            *work.destination = layouts_.back();
        }
    }
    return true;
}

} // namespace frame::render
