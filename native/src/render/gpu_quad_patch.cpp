#include "render/gpu_quad_patch.hpp"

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

    DX_CHECK(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&computeFence_)));
    computeEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    FRAME_ASSERT(computeEvent_ != nullptr);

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
    if (!ctx_ || !computeFence_) return;
    const u64 val = ++computeFenceVal_;
    DX_CHECK(ctx_->computeQueue()->Signal(computeFence_.Get(), val));
    if (computeFence_->GetCompletedValue() < val) {
        DX_CHECK(computeFence_->SetEventOnCompletion(val, computeEvent_));
        WaitForSingleObject(computeEvent_, INFINITE);
    }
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
    computeFence_.Reset();
    if (computeEvent_) {
        CloseHandle(computeEvent_);
        computeEvent_ = nullptr;
    }
    ctx_ = nullptr;
}

void Dx12QuadPatchSolver::ensureDefaultBuf(gpu::GpuBuffer& buf, u32& cap, u32 needed, u32 stride,
                                           D3D12_RESOURCE_FLAGS flags, bool needSrv, bool needUav, const wchar_t* name) {
    const u32 req = std::max<u32>(needed, 1u);
    if (buf.valid() && cap >= req) return;
    ctx_->destroyBuffer(buf);
    cap = std::max<u32>(req, cap > 0u ? cap * 2u : 256u);
    buf = ctx_->createBuffer(static_cast<u64>(cap) * stride, D3D12_HEAP_TYPE_DEFAULT, flags, name);
    if (needSrv) ctx_->createBufferSrv(buf, cap, stride, false);
    if (needUav) ctx_->createBufferUav(buf, cap, stride, false);
}

void Dx12QuadPatchSolver::ensureUploadBuf(u64 neededBytes) {
    const u64 req = std::max<u64>(neededBytes, 65536ull);
    if (uploadStaging_.valid() && uploadCap_ >= req) return;
    ctx_->destroyBuffer(uploadStaging_);
    uploadCap_ = std::max<u64>(req, uploadCap_ > 0ull ? uploadCap_ * 2ull : 262144ull);
    uploadStaging_ = ctx_->createBuffer(uploadCap_, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, L"QpUploadStaging");
}

void Dx12QuadPatchSolver::ensureReadbackBuf(u64 neededBytes) {
    const u64 req = std::max<u64>(neededBytes, 65536ull);
    if (readbackStaging_.valid() && readbackCap_ >= req) return;
    ctx_->destroyBuffer(readbackStaging_);
    readbackCap_ = std::max<u64>(req, readbackCap_ > 0ull ? readbackCap_ * 2ull : 262144ull);
    readbackStaging_ = ctx_->createBuffer(readbackCap_, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, L"QpReadbackStaging");
}

bool Dx12QuadPatchSolver::solve(u64 bvhCacheKey,
                                const cad::QuadPatchGpuBvh& bvh,
                                const cad::QuadPatchGpuTopo& topo,
                                std::vector<Vec4f>& outRelaxedPos,
                                std::vector<Vec4f>& outSegHandles) {
    if (!isReady() || bvh.nodes.empty() || bvh.tris.empty() || topo.posScale.empty() || topo.segs.empty()) {
        return false;
    }
    waitComputeIdle();

    const u32 nodeCount = static_cast<u32>(bvh.nodes.size());
    const u32 triCount  = static_cast<u32>(bvh.tris.size());
    const u32 qv        = static_cast<u32>(topo.posScale.size());
    const u32 numSegs   = static_cast<u32>(topo.segs.size());
    const u32 adjCnt    = std::max<u32>(1u, static_cast<u32>(topo.adjData.size()));
    const u32 diagCnt   = std::max<u32>(1u, static_cast<u32>(topo.diagData.size()));
    const u32 incCnt    = std::max<u32>(1u, static_cast<u32>(topo.incSegData.size()));

    const bool needBvhUpload = (bvhCacheKey == 0ull) || (bvhCacheKey != cachedBvhKey_) ||
                               (cachedBvhNodes_ != nodeCount) || (cachedBvhTris_ != triCount) ||
                               !bvhNodesBuf_.valid() || !bvhTrisBuf_.valid();
    if (needBvhUpload) {
        ensureDefaultBuf(bvhNodesBuf_, bvhNodesCap_, nodeCount, sizeof(cad::GpuBvhNode), D3D12_RESOURCE_FLAG_NONE, true, false, L"QpBvhNodes");
        ensureDefaultBuf(bvhTrisBuf_,  bvhTrisCap_,  triCount,  sizeof(cad::GpuBvhTri),  D3D12_RESOURCE_FLAG_NONE, true, false, L"QpBvhTris");
    }

    ensureDefaultBuf(posBuf_[0],    posCap_[0],   qv,          16u, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, true, true, L"QpPos0");
    ensureDefaultBuf(posBuf_[1],    posCap_[1],   qv,          16u, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, true, true, L"QpPos1");
    ensureDefaultBuf(nrmBuf_[0],    nrmCap_[0],   qv,          16u, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, true, true, L"QpNrm0");
    ensureDefaultBuf(nrmBuf_[1],    nrmCap_[1],   qv,          16u, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, true, true, L"QpNrm1");
    ensureDefaultBuf(origPosBuf_,   origPosCap_,  qv,          16u, D3D12_RESOURCE_FLAG_NONE, true, false, L"QpOrigPos");
    ensureDefaultBuf(vertTopoBuf_,  vertTopoCap_, qv,          16u, D3D12_RESOURCE_FLAG_NONE, true, false, L"QpVertTopo");
    ensureDefaultBuf(vertHardBuf_,  vertHardCap_, qv,          16u, D3D12_RESOURCE_FLAG_NONE, true, false, L"QpVertHard");
    ensureDefaultBuf(vertIncCntBuf_,vertIncCap_,  qv,           4u, D3D12_RESOURCE_FLAG_NONE, true, false, L"QpVertIncCnt");
    ensureDefaultBuf(adjBuf_,       adjCap_,      adjCnt,       4u, D3D12_RESOURCE_FLAG_NONE, true, false, L"QpAdj");
    ensureDefaultBuf(diagBuf_,      diagCap_,     diagCnt,      4u, D3D12_RESOURCE_FLAG_NONE, true, false, L"QpDiag");
    ensureDefaultBuf(incSegBuf_,    incSegCap_,   incCnt,       4u, D3D12_RESOURCE_FLAG_NONE, true, false, L"QpIncSeg");
    ensureDefaultBuf(segsBuf_,      segsCap_,     numSegs,     16u, D3D12_RESOURCE_FLAG_NONE, true, false, L"QpSegs");
    ensureDefaultBuf(handlesBuf_[0],handlesCap_[0],numSegs * 2u,16u, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, true, true, L"QpHandles0");
    ensureDefaultBuf(handlesBuf_[1],handlesCap_[1],numSegs * 2u,16u, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, true, true, L"QpHandles1");

    // Pack combined upload staging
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

    ensureUploadBuf(off);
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

    const u64 rbPosBytes     = static_cast<u64>(qv) * 16ull;
    const u64 rbHandlesBytes = static_cast<u64>(numSegs) * 32ull;
    const u64 rbHandlesOff   = alignUp(rbPosBytes, 16ull);
    ensureReadbackBuf(rbHandlesOff + rbHandlesBytes);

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
    const u32 relaxGroups = (qv + 63u) / 64u;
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
        computeCmd_->Dispatch(relaxGroups, 1, 1);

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
        computeCmd_->Dispatch((numSegs + 63u) / 64u, 1, 1);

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
        computeCmd_->Dispatch(relaxGroups, 1, 1);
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
        cachedBvhKey_   = bvhCacheKey;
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
