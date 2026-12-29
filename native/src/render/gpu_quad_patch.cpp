#include "render/gpu_quad_patch.hpp"
#include "geometry/patch_lod.hpp"

#include <algorithm>
#include <cstring>

namespace frame::render {

namespace {

struct QuadPatchPushConstants {
    u32 bvhNodesSrv;
    u32 bvhTrisSrv;
    u32 curPosSrv;
    u32 curNrmSrv;
    u32 origPosSrv;
    u32 vertTopoSrv;
    u32 vertHardSrv;
    u32 aux0Srv;
    u32 aux1Srv;
    u32 segsSrv;
    u32 inHandlesSrv;
    u32 out0Uav;
    u32 out1Uav;
    u32 count;
    u32 bvhNodeCount;
    u32 flags;
};
static_assert(sizeof(QuadPatchPushConstants) == 64);

} // namespace

bool Dx12QuadPatchSolver::init(gpu::Dx12Context& ctx, const std::filesystem::path& shaderDir, bool deferPsos) {
    ctx_       = &ctx;
    shaderDir_ = shaderDir;
    for (auto& f : psoReady_) f.store(false, std::memory_order_relaxed);
    auto* dev = ctx_->device();

    DX_CHECK(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE, IID_PPV_ARGS(&computeAlloc_)));
    DX_CHECK(dev->CreateCommandList(
        0, D3D12_COMMAND_LIST_TYPE_COMPUTE, computeAlloc_.Get(), nullptr, IID_PPV_ARGS(&computeCmd_)));
    DX_CHECK(computeCmd_->Close());

    if (!deferPsos) {
        ensurePipelines();
        return psoRelax_ && psoBezierFit_ && psoG1Align_;
    }
    return true;
}

void Dx12QuadPatchSolver::compileDeferredPso(u32 index) {
    if (index >= kDeferredPsoCount || !ctx_) return;
    if (psoReady_[index].load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(psoMutex_);
    if (psoReady_[index].load(std::memory_order_relaxed) || !ctx_) return;
    auto* dev     = ctx_->device();
    auto* rootSig = ctx_->globalRootSignature();
    auto makePso = [&](const char* dxilName, const wchar_t* debugName) {
        auto bytes = gpu::Dx12Context::loadShaderBinary(shaderDir_ / dxilName);
        if (bytes.empty()) return gpu::ComPtr<ID3D12PipelineState>{};
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = rootSig;
        desc.CS             = {bytes.data(), bytes.size()};
        gpu::ComPtr<ID3D12PipelineState> pso;
        DX_CHECK(dev->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pso)));
        pso->SetName(debugName);
        return pso;
    };
    if (index == 0u)      psoRelax_     = makePso("quad_patch_relax.dxil",  L"PsoQuadPatchRelax");
    else if (index == 1u) psoBezierFit_ = makePso("quad_patch_bezier.dxil", L"PsoQuadPatchBezier");
    else                  psoG1Align_   = makePso("quad_patch_g1.dxil",     L"PsoQuadPatchG1");
    psoReady_[index].store(true, std::memory_order_release);
}

void Dx12QuadPatchSolver::ensurePipelines() {
    for (u32 i = 0u; i < kDeferredPsoCount; ++i) compileDeferredPso(i);
}

void Dx12QuadPatchSolver::waitComputeIdle() {
    if (!ctx_ || !ctx_->computeQueue() || !ctx_->computeFence()) return;
    ctx_->waitForComputeFenceValue(ctx_->signalComputeQueue());
}

void Dx12QuadPatchSolver::shutdown() {
    if (!ctx_) return;
    waitComputeIdle();

    ctx_->destroyBuffer(bvhNodesBuf_);
    ctx_->destroyBuffer(bvhTrisBuf_);
    ctx_->destroyBuffer(posBuf_[0]);
    ctx_->destroyBuffer(posBuf_[1]);
    ctx_->destroyBuffer(nrmBuf_[0]);
    ctx_->destroyBuffer(nrmBuf_[1]);
    ctx_->destroyBuffer(origPosBuf_);
    ctx_->destroyBuffer(vertTopoBuf_);
    ctx_->destroyBuffer(vertHardBuf_);
    ctx_->destroyBuffer(vertIncCntBuf_);
    ctx_->destroyBuffer(adjBuf_);
    ctx_->destroyBuffer(diagBuf_);
    ctx_->destroyBuffer(incSegBuf_);
    ctx_->destroyBuffer(segsBuf_);
    ctx_->destroyBuffer(handlesBuf_[0]);
    ctx_->destroyBuffer(handlesBuf_[1]);
    ctx_->destroyBuffer(uploadStaging_);
    ctx_->destroyBuffer(readbackStaging_);

    bvhNodesCap_ = bvhTrisCap_ = origPosCap_ = 0u;
    posCap_[0] = posCap_[1] = nrmCap_[0] = nrmCap_[1] = handlesCap_[0] = handlesCap_[1] = 0u;
    vertTopoCap_ = vertHardCap_ = vertIncCap_ = adjCap_ = diagCap_ = incSegCap_ = segsCap_ = 0u;
    uploadCap_ = readbackCap_ = 0ull;
    invalidateBvhCache();

    psoRelax_.Reset();
    psoBezierFit_.Reset();
    psoG1Align_.Reset();
    for (auto& f : psoReady_) f.store(false, std::memory_order_relaxed);
    shaderDir_.clear();
    computeCmd_.Reset();
    computeAlloc_.Reset();
    ctx_ = nullptr;
}

bool Dx12QuadPatchSolver::solve(u64 bvhCacheKey,
                                const cad::QuadPatchGpuBvh& bvh,
                                const cad::QuadPatchGpuTopo& topo,
                                std::vector<Vec4f>& outRelaxedPos,
                                std::vector<Vec4f>& outSegHandles) {
    if (!isReady() || bvh.nodes.empty() || bvh.tris.empty() || topo.posScale.empty() || topo.segs.empty()) {
        return false;
    }
    if (bvh.nodes.size() > UINT32_MAX || bvh.tris.size() > UINT32_MAX ||
        topo.posScale.size() > UINT32_MAX || topo.segs.size() > UINT32_MAX / 2 ||
        topo.adjData.size() > UINT32_MAX || topo.diagData.size() > UINT32_MAX ||
        topo.incSegData.size() > UINT32_MAX) return false;
    waitComputeIdle();

    const u32 nodeCount = static_cast<u32>(bvh.nodes.size());
    const u32 triCount  = static_cast<u32>(bvh.tris.size());
    const u32 qv        = static_cast<u32>(topo.posScale.size());
    const u32 numSegs   = static_cast<u32>(topo.segs.size());
    const u32 adjCnt    = std::max<u32>(1u, static_cast<u32>(topo.adjData.size()));
    const u32 diagCnt   = std::max<u32>(1u, static_cast<u32>(topo.diagData.size()));
    const u32 incCnt    = std::max<u32>(1u, static_cast<u32>(topo.incSegData.size()));

    const u64 effectiveKey = (bvh.generationId != 0ull) ? bvh.generationId : bvhCacheKey;
    const bool needBvhUpload = (effectiveKey == 0ull) || (effectiveKey != cachedBvhKey_) ||
                               (cachedBvhNodes_ != nodeCount) || (cachedBvhTris_ != triCount) ||
                               !bvhNodesBuf_.valid() || !bvhTrisBuf_.valid();
    const u64 bBvhNodes = needBvhUpload ? static_cast<u64>(nodeCount) * sizeof(cad::GpuBvhNode) : 0ull;
    const u64 bBvhTris  = needBvhUpload ? static_cast<u64>(triCount) * sizeof(cad::GpuBvhTri) : 0ull;
    const u64 bPos      = static_cast<u64>(qv) * 16ull;
    const u64 bNrm      = static_cast<u64>(qv) * 16ull;
    const u64 bOrig     = static_cast<u64>(qv) * 16ull;
    const u64 bVTopo    = static_cast<u64>(qv) * 16ull;
    const u64 bVHard    = static_cast<u64>(qv) * 16ull;
    const u64 bVInc     = static_cast<u64>(qv) * 4ull;
    const u64 bAdj      = static_cast<u64>(topo.adjData.size()) * 4ull;
    const u64 bDiag     = static_cast<u64>(topo.diagData.size()) * 4ull;
    const u64 bIncSeg   = static_cast<u64>(topo.incSegData.size()) * 4ull;
    const u64 bSegs     = static_cast<u64>(numSegs) * 16ull;

    u64 off = 0ull;
    auto allocOff = [&](u64 sz) -> u64 {
        const u64 cur = alignUp(off, 16ull);
        off = cur + sz;
        return cur;
    };
    const u64 oBvhNodes = allocOff(bBvhNodes);
    const u64 oBvhTris  = allocOff(bBvhTris);
    const u64 oPos      = allocOff(bPos);
    const u64 oNrm      = allocOff(bNrm);
    const u64 oOrig     = allocOff(bOrig);
    const u64 oVTopo    = allocOff(bVTopo);
    const u64 oVHard    = allocOff(bVHard);
    const u64 oVInc     = allocOff(bVInc);
    const u64 oAdj      = allocOff(bAdj);
    const u64 oDiag     = allocOff(bDiag);
    const u64 oIncSeg   = allocOff(bIncSeg);
    const u64 oSegs     = allocOff(bSegs);

    // Check growth of every persistent and staging buffer before replacing any of
    // them. Keep current allocations on a miss and try exact capacities before CPU.
    struct Slot {
        gpu::GpuBuffer& buf;
        u32& cap;
        u32 count, stride;
        bool writable;
        const wchar_t* name;
        u32 next = 0;
    } slots[] = {
        {bvhNodesBuf_, bvhNodesCap_, nodeCount, sizeof(cad::GpuBvhNode), false, L"QpBvhNodes"},
        {bvhTrisBuf_, bvhTrisCap_, triCount, sizeof(cad::GpuBvhTri), false, L"QpBvhTris"},
        {posBuf_[0], posCap_[0], qv, 16u, true, L"QpPos0"},
        {posBuf_[1], posCap_[1], qv, 16u, true, L"QpPos1"},
        {nrmBuf_[0], nrmCap_[0], qv, 16u, true, L"QpNrm0"},
        {nrmBuf_[1], nrmCap_[1], qv, 16u, true, L"QpNrm1"},
        {origPosBuf_, origPosCap_, qv, 16u, false, L"QpOrigPos"},
        {vertTopoBuf_, vertTopoCap_, qv, 16u, false, L"QpVertTopo"},
        {vertHardBuf_, vertHardCap_, qv, 16u, false, L"QpVertHard"},
        {vertIncCntBuf_, vertIncCap_, qv, 4u, false, L"QpVertIncCnt"},
        {adjBuf_, adjCap_, adjCnt, 4u, false, L"QpAdj"},
        {diagBuf_, diagCap_, diagCnt, 4u, false, L"QpDiag"},
        {incSegBuf_, incSegCap_, incCnt, 4u, false, L"QpIncSeg"},
        {segsBuf_, segsCap_, numSegs, 16u, false, L"QpSegs"},
        {handlesBuf_[0], handlesCap_[0], numSegs * 2u, 16u, true, L"QpHandles0"},
        {handlesBuf_[1], handlesCap_[1], numSegs * 2u, 16u, true, L"QpHandles1"},
    };
    const u64 rbPosBytes = bPos, rbHandlesBytes = 2 * bSegs, rbHandlesOff = rbPosBytes;
    const auto limits = patch_lod::resources();
    u64 upload = 0, readback = 0;
    auto fits = [&](bool grow) {
        ExpansionBudget host{limits.host}, device{limits.device};
        auto staging = [&](const gpu::GpuBuffer& buf, u64 cap, u64 needed) -> u64 {
            if (buf.valid() && cap >= needed) return 0;
            return grow ? std::max(needed, cap ? cap * 2 : 262144ull) : needed;
        };
        upload = staging(uploadStaging_, uploadCap_, off);
        readback = staging(readbackStaging_, readbackCap_, rbHandlesOff + rbHandlesBytes);
        if (!host.take(upload) || !host.take(readback)) return false;
        for (auto& s : slots) {
            if (s.buf.valid() && s.cap >= s.count) continue;
            s.next = grow && s.cap <= UINT32_MAX / 2 ? std::max(s.count, s.cap ? 2 * s.cap : 256u) : s.count;
            const u64 bytes = static_cast<u64>(s.next) * s.stride;
            if (bytes > limits.binding || !device.take(alignUp(bytes, D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT))) return false;
        }
        return true;
    };
    if (!fits(true) && !fits(false)) return false;
    for (auto& s : slots) {
        if (!s.next) continue;
        ctx_->destroyBuffer(s.buf);
        s.cap = s.next;
        const auto flags = s.writable ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
        s.buf = ctx_->createBuffer(static_cast<u64>(s.cap) * s.stride, D3D12_HEAP_TYPE_DEFAULT, flags, s.name);
        ctx_->createBufferSrv(s.buf, s.cap, s.stride, false);
        if (s.writable) ctx_->createBufferUav(s.buf, s.cap, s.stride, false);
    }
    if (upload) {
        ctx_->destroyBuffer(uploadStaging_);
        uploadCap_ = upload;
        uploadStaging_ = ctx_->createBuffer(upload, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, L"QpUploadStaging");
    }
    if (readback) {
        ctx_->destroyBuffer(readbackStaging_);
        readbackCap_ = readback;
        readbackStaging_ = ctx_->createBuffer(readback, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, L"QpReadbackStaging");
    }
    auto* dst = static_cast<u8*>(uploadStaging_.mapped);
    if (needBvhUpload) {
        std::memcpy(dst + oBvhNodes, bvh.nodes.data(), static_cast<size_t>(bBvhNodes));
        std::memcpy(dst + oBvhTris,  bvh.tris.data(),  static_cast<size_t>(bBvhTris));
    }
    std::memcpy(dst + oPos,   topo.posScale.data(),     static_cast<size_t>(bPos));
    std::memcpy(dst + oNrm,   topo.nrmLock.data(),      static_cast<size_t>(bNrm));
    std::memcpy(dst + oOrig,  topo.origPos.data(),      static_cast<size_t>(bOrig));
    std::memcpy(dst + oVTopo, topo.vertTopo.data(),     static_cast<size_t>(bVTopo));
    std::memcpy(dst + oVHard, topo.vertHard.data(),     static_cast<size_t>(bVHard));
    std::memcpy(dst + oVInc,  topo.vertIncCount.data(), static_cast<size_t>(bVInc));
    if (bAdj > 0ull)    std::memcpy(dst + oAdj,    topo.adjData.data(),    static_cast<size_t>(bAdj));
    if (bDiag > 0ull)   std::memcpy(dst + oDiag,   topo.diagData.data(),   static_cast<size_t>(bDiag));
    if (bIncSeg > 0ull) std::memcpy(dst + oIncSeg, topo.incSegData.data(), static_cast<size_t>(bIncSeg));
    std::memcpy(dst + oSegs,  topo.segs.data(),         static_cast<size_t>(bSegs));

    DX_CHECK(computeAlloc_->Reset());
    DX_CHECK(computeCmd_->Reset(computeAlloc_.Get(), nullptr));

    ID3D12DescriptorHeap* heaps[] = {ctx_->bindlessHeap().heap()};
    computeCmd_->SetDescriptorHeaps(1, heaps);
    computeCmd_->SetComputeRootSignature(ctx_->globalRootSignature());

    if (needBvhUpload) {
        computeCmd_->CopyBufferRegion(bvhNodesBuf_.resource.Get(), 0, uploadStaging_.resource.Get(), oBvhNodes, bBvhNodes);
        computeCmd_->CopyBufferRegion(bvhTrisBuf_.resource.Get(),  0, uploadStaging_.resource.Get(), oBvhTris,  bBvhTris);
    }
    computeCmd_->CopyBufferRegion(posBuf_[0].resource.Get(),    0, uploadStaging_.resource.Get(), oPos,   bPos);
    computeCmd_->CopyBufferRegion(nrmBuf_[0].resource.Get(),    0, uploadStaging_.resource.Get(), oNrm,   bNrm);
    computeCmd_->CopyBufferRegion(origPosBuf_.resource.Get(),   0, uploadStaging_.resource.Get(), oOrig,  bOrig);
    computeCmd_->CopyBufferRegion(vertTopoBuf_.resource.Get(),  0, uploadStaging_.resource.Get(), oVTopo, bVTopo);
    computeCmd_->CopyBufferRegion(vertHardBuf_.resource.Get(),  0, uploadStaging_.resource.Get(), oVHard, bVHard);
    computeCmd_->CopyBufferRegion(vertIncCntBuf_.resource.Get(),0, uploadStaging_.resource.Get(), oVInc,  bVInc);
    if (bAdj > 0ull)    computeCmd_->CopyBufferRegion(adjBuf_.resource.Get(),    0, uploadStaging_.resource.Get(), oAdj,    bAdj);
    if (bDiag > 0ull)   computeCmd_->CopyBufferRegion(diagBuf_.resource.Get(),   0, uploadStaging_.resource.Get(), oDiag,   bDiag);
    if (bIncSeg > 0ull) computeCmd_->CopyBufferRegion(incSegBuf_.resource.Get(), 0, uploadStaging_.resource.Get(), oIncSeg, bIncSeg);
    computeCmd_->CopyBufferRegion(segsBuf_.resource.Get(),      0, uploadStaging_.resource.Get(), oSegs,  bSegs);

    std::vector<D3D12_BUFFER_BARRIER> preBarriers;
    preBarriers.reserve(18);
    auto addCopyToSrv = [&](ID3D12Resource* r) {
        preBarriers.push_back(gpu::Dx12Context::makeBufferBarrier(
            r, D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_SHADER_RESOURCE));
    };
    auto addCommonToUav = [&](ID3D12Resource* r) {
        preBarriers.push_back(gpu::Dx12Context::makeBufferBarrier(
            r, D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS));
    };
    if (needBvhUpload) {
        addCopyToSrv(bvhNodesBuf_.resource.Get());
        addCopyToSrv(bvhTrisBuf_.resource.Get());
    }
    addCopyToSrv(posBuf_[0].resource.Get());
    addCopyToSrv(nrmBuf_[0].resource.Get());
    addCopyToSrv(origPosBuf_.resource.Get());
    addCopyToSrv(vertTopoBuf_.resource.Get());
    addCopyToSrv(vertHardBuf_.resource.Get());
    addCopyToSrv(vertIncCntBuf_.resource.Get());
    if (bAdj > 0ull)    addCopyToSrv(adjBuf_.resource.Get());
    if (bDiag > 0ull)   addCopyToSrv(diagBuf_.resource.Get());
    if (bIncSeg > 0ull) addCopyToSrv(incSegBuf_.resource.Get());
    addCopyToSrv(segsBuf_.resource.Get());
    addCommonToUav(posBuf_[1].resource.Get());
    addCommonToUav(nrmBuf_[1].resource.Get());
    addCommonToUav(handlesBuf_[0].resource.Get());
    addCommonToUav(handlesBuf_[1].resource.Get());
    gpu::Dx12Context::emitBarriers(computeCmd_.Get(), preBarriers, {});

    // Pass 1: Ping-pong tangential quad relaxation + full-res BVH projection
    ensurePipelines();
    if (!psoRelax_ || !psoBezierFit_ || !psoG1Align_) return false;
    u32 curIdx = 0u;
    const u32 relaxGroups = 1u + (qv - 1u) / 64u;
    auto dispatch2D = [&](u32 groups) {
        if (groups == 0u) return;
        computeCmd_->Dispatch(std::min(groups, 65535u), (groups + 65534u) / 65535u, 1u);
    };
    computeCmd_->SetPipelineState(psoRelax_.Get());
    for (u32 it = 0u; it < topo.relaxIters; ++it) {
        const u32 nxtIdx = 1u - curIdx;
        QuadPatchPushConstants push{};
        push.bvhNodesSrv  = bvhNodesBuf_.srvIndex;
        push.bvhTrisSrv   = bvhTrisBuf_.srvIndex;
        push.curPosSrv    = posBuf_[curIdx].srvIndex;
        push.curNrmSrv    = nrmBuf_[curIdx].srvIndex;
        push.origPosSrv   = origPosBuf_.srvIndex;
        push.vertTopoSrv  = vertTopoBuf_.srvIndex;
        push.vertHardSrv  = vertHardBuf_.srvIndex;
        push.aux0Srv      = adjBuf_.srvIndex;
        push.aux1Srv      = diagBuf_.srvIndex;
        push.out0Uav      = posBuf_[nxtIdx].uavIndex;
        push.out1Uav      = nrmBuf_[nxtIdx].uavIndex;
        push.count        = qv;
        push.bvhNodeCount = nodeCount;
        push.flags        = topo.ultraCoarseSmooth ? 1u : 0u;

        computeCmd_->SetComputeRoot32BitConstants(0, 16, &push, 0);
        dispatch2D(relaxGroups);

        D3D12_BUFFER_BARRIER swapBar[4]{
            gpu::Dx12Context::makeBufferBarrier(posBuf_[nxtIdx].resource.Get(),
                D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE),
            gpu::Dx12Context::makeBufferBarrier(nrmBuf_[nxtIdx].resource.Get(),
                D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE),
            gpu::Dx12Context::makeBufferBarrier(posBuf_[curIdx].resource.Get(),
                D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
            gpu::Dx12Context::makeBufferBarrier(nrmBuf_[curIdx].resource.Get(),
                D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
        };
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), swapBar, {});
        curIdx = nxtIdx;
    }

    // Pass 2: BVH-projected Schneider cubic Bezier handle fit
    {
        QuadPatchPushConstants push{};
        push.bvhNodesSrv  = bvhNodesBuf_.srvIndex;
        push.bvhTrisSrv   = bvhTrisBuf_.srvIndex;
        push.curPosSrv    = posBuf_[curIdx].srvIndex;
        push.curNrmSrv    = nrmBuf_[curIdx].srvIndex;
        push.segsSrv      = segsBuf_.srvIndex;
        push.out0Uav      = handlesBuf_[0].uavIndex;
        push.count        = numSegs;
        push.bvhNodeCount = nodeCount;

        computeCmd_->SetPipelineState(psoBezierFit_.Get());
        computeCmd_->SetComputeRoot32BitConstants(0, 16, &push, 0);
        dispatch2D((numSegs + 63u) / 64u);

        D3D12_BUFFER_BARRIER hBar[1]{
            gpu::Dx12Context::makeBufferBarrier(handlesBuf_[0].resource.Get(),
                D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE),
        };
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), hBar, {});
    }

    // Pass 3: G1 collinear smooth handle alignment
    {
        QuadPatchPushConstants push{};
        push.vertHardSrv  = vertHardBuf_.srvIndex;
        push.aux0Srv      = vertIncCntBuf_.srvIndex;
        push.aux1Srv      = incSegBuf_.srvIndex;
        push.segsSrv      = segsBuf_.srvIndex;
        push.inHandlesSrv = handlesBuf_[0].srvIndex;
        push.out0Uav      = handlesBuf_[1].uavIndex;
        push.count        = qv;

        computeCmd_->SetPipelineState(psoG1Align_.Get());
        computeCmd_->SetComputeRoot32BitConstants(0, 16, &push, 0);
        dispatch2D(relaxGroups);
    }

    // Copy solved positions & aligned handles -> readback staging
    D3D12_BUFFER_BARRIER rbBar[2]{
        gpu::Dx12Context::makeBufferBarrier(posBuf_[curIdx].resource.Get(),
            D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COPY,
            D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_COPY_SOURCE),
        gpu::Dx12Context::makeBufferBarrier(handlesBuf_[1].resource.Get(),
            D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COPY,
            D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_COPY_SOURCE),
    };
    gpu::Dx12Context::emitBarriers(computeCmd_.Get(), rbBar, {});

    computeCmd_->CopyBufferRegion(readbackStaging_.resource.Get(), 0,            posBuf_[curIdx].resource.Get(), 0, rbPosBytes);
    computeCmd_->CopyBufferRegion(readbackStaging_.resource.Get(), rbHandlesOff, handlesBuf_[1].resource.Get(),  0, rbHandlesBytes);

    DX_CHECK(computeCmd_->Close());
    ID3D12CommandList* lists[] = {computeCmd_.Get()};
    ctx_->computeQueue()->ExecuteCommandLists(1, lists);
    waitComputeIdle();

    if (needBvhUpload) {
        cachedBvhKey_   = effectiveKey;
        cachedBvhNodes_ = nodeCount;
        cachedBvhTris_  = triCount;
    }

    const auto* src = static_cast<const u8*>(readbackStaging_.mapped);
    outRelaxedPos.resize(qv);
    outSegHandles.resize(static_cast<size_t>(numSegs) * 2u);
    std::memcpy(outRelaxedPos.data(), src,                static_cast<size_t>(rbPosBytes));
    std::memcpy(outSegHandles.data(), src + rbHandlesOff, static_cast<size_t>(rbHandlesBytes));
    return true;
}

} // namespace frame::render
