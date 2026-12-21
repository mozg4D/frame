#include "render/gpu_unite.hpp"

#include "geometry/unite_kernel.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace frame::render {

namespace {

enum UnitePsoIndex : u32 {
    kPsoSmall = 0u,
    kPsoLarge = 1u,
    kPsoScan = 2u,
    kPsoPack = 3u,
    kPsoSeed = 4u,
    kPsoExtend = 5u,
    kPsoBlurX = 6u,
    kPsoBlurY = 7u,
    kPsoBlurZ = 8u,
    kPsoRestore = 9u,
    kPsoSolveQef = 10u,
    kPsoRelaxInit = 11u,
    kPsoRelaxPrepare = 12u,
    kPsoRelaxPropose = 13u,
    kPsoRelaxProject = 14u,
    kPsoRelaxValVerts = 15u,
    kPsoRelaxValTris = 16u,
};

struct PsoSpec {
    const char*    dxilName;
    const wchar_t* debugName;
};

constexpr std::array<PsoSpec, Dx12UniteEvaluator::kDeferredPsoCount> kPsoSpecs = {{
    {"unite_small.dxil",           L"PsoUniteSmall"},
    {"unite_large.dxil",           L"PsoUniteLarge"},
    {"unite_scan.dxil",            L"PsoUniteScan"},
    {"unite_pack.dxil",            L"PsoUnitePack"},
    {"unite_seed.dxil",            L"PsoUniteSeed"},
    {"unite_extend.dxil",          L"PsoUniteExtend"},
    {"unite_blur_x.dxil",          L"PsoUniteBlurX"},
    {"unite_blur_y.dxil",          L"PsoUniteBlurY"},
    {"unite_blur_z.dxil",          L"PsoUniteBlurZ"},
    {"unite_restore.dxil",         L"PsoUniteRestore"},
    {"unite_solve_qef.dxil",       L"PsoUniteSolveQef"},
    {"unite_relax_init.dxil",      L"PsoUniteRelaxInit"},
    {"unite_relax_prepare.dxil",   L"PsoUniteRelaxPrepare"},
    {"unite_relax_propose.dxil",   L"PsoUniteRelaxPropose"},
    {"unite_relax_project.dxil",   L"PsoUniteRelaxProject"},
    {"unite_relax_val_verts.dxil", L"PsoUniteRelaxValVerts"},
    {"unite_relax_val_tris.dxil",  L"PsoUniteRelaxValTris"},
}};

constexpr u32 kGpuHeapCap     = 4096u;
constexpr u32 kCpuClearCap    = 256u;
constexpr u64 kCbvRingBytes   = 256ull * 1024ull; // 1024 x 256B constant buffer slots per submission
constexpr u64 kMaxStorageCap  = 128ull * 1024ull * 1024ull;

struct UniteRasterParamsGpu {
    u32 dims[4];
    f32 origin[4];
    u32 mode[4];
};
static_assert(sizeof(UniteRasterParamsGpu) == 48);

struct UniteFilterSettingsGpu {
    u32 dims[4];
    u32 output[4];
    f32 weights[20];
    f32 support[4];
};
static_assert(sizeof(UniteFilterSettingsGpu) == 128);

struct UniteRestoreParamsGpu {
    u32 tileOrigin[4];
    u32 tileSize[4];
    u32 coarseDims[4];
    f32 invStep[4];
};
static_assert(sizeof(UniteRestoreParamsGpu) == 64);

struct UniteQefParamsGpu {
    u32 count;
    u32 pad0;
    u32 pad1;
    u32 pad2;
};
static_assert(sizeof(UniteQefParamsGpu) == 16);

struct UniteRelaxParamsGpu {
    u32 counts[4];
    u32 dims[4];
    f32 origin[4];
    f32 fieldInfo[4];
    f32 relaxA[4];
    f32 relaxB[4];
    u32 relaxC[4];
};
static_assert(sizeof(UniteRelaxParamsGpu) == 112);

inline void dispatch2D(ID3D12GraphicsCommandList7* cmd, u32 items, u32 groupSize = 64u) {
    if (items == 0u) return;
    const u32 groups = (items + groupSize - 1u) / groupSize;
    const u32 gx = std::min(groups, 65535u);
    const u32 gy = (groups + 65534u) / 65535u;
    cmd->Dispatch(gx, gy, 1u);
}

inline D3D12_BUFFER_BARRIER uavToUav(ID3D12Resource* res) {
    return gpu::Dx12Context::makeBufferBarrier(
        res,
        D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
        D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS);
}

inline D3D12_BUFFER_BARRIER copyToSrv(ID3D12Resource* res) {
    return gpu::Dx12Context::makeBufferBarrier(
        res,
        D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
        D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_SHADER_RESOURCE);
}

inline D3D12_BUFFER_BARRIER copyToUav(ID3D12Resource* res) {
    return gpu::Dx12Context::makeBufferBarrier(
        res,
        D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
        D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS);
}

inline D3D12_BUFFER_BARRIER uavToCopySrc(ID3D12Resource* res) {
    return gpu::Dx12Context::makeBufferBarrier(
        res,
        D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COPY,
        D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_COPY_SOURCE);
}

inline D3D12_BUFFER_BARRIER commonToUav(ID3D12Resource* res) {
    return gpu::Dx12Context::makeBufferBarrier(
        res,
        D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
        D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS);
}

inline D3D12_BUFFER_BARRIER commonToCopySrc(ID3D12Resource* res) {
    return gpu::Dx12Context::makeBufferBarrier(
        res,
        D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY,
        D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_SOURCE);
}

inline D3D12_BUFFER_BARRIER commonToCopyDst(ID3D12Resource* res) {
    return gpu::Dx12Context::makeBufferBarrier(
        res,
        D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY,
        D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_DEST);
}

} // namespace

bool Dx12UniteEvaluator::init(gpu::Dx12Context& ctx, const std::filesystem::path& shaderDir, bool deferPsos) {
    ctx_       = &ctx;
    shaderDir_ = shaderDir;
    for (auto& f : psoReady_) f.store(false, std::memory_order_relaxed);
    auto* dev = ctx_->device();
    if (!dev || !ctx_->computeQueue()) {
        ctx_ = nullptr;
        return false;
    }

    DX_CHECK(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE, IID_PPV_ARGS(&computeAlloc_)));
    DX_CHECK(dev->CreateCommandList(
        0, D3D12_COMMAND_LIST_TYPE_COMPUTE, computeAlloc_.Get(), nullptr, IID_PPV_ARGS(&computeCmd_)));
    DX_CHECK(computeCmd_->Close());
    lastComputeFenceVal_ = 0u;
    lastDispatchCount_   = 0u;

    // Single unified root signature covering all 17 Unite compute shaders:
    //   param 0: root CBV b0
    //   param 1: SRV table t0..t2
    //   param 2: UAV table u0..u6
    D3D12_DESCRIPTOR_RANGE1 srvRange{};
    srvRange.RangeType          = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srvRange.NumDescriptors     = 3u;
    srvRange.BaseShaderRegister = 0u;
    srvRange.RegisterSpace      = 0u;
    srvRange.Flags              = D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE | D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE;
    srvRange.OffsetInDescriptorsFromTableStart = 0u;

    D3D12_DESCRIPTOR_RANGE1 uavRange{};
    uavRange.RangeType          = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    uavRange.NumDescriptors     = 7u;
    uavRange.BaseShaderRegister = 0u;
    uavRange.RegisterSpace      = 0u;
    uavRange.Flags              = D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE | D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE;
    uavRange.OffsetInDescriptorsFromTableStart = 0u;

    D3D12_ROOT_PARAMETER1 rootParams[3]{};
    rootParams[0].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_CBV;
    rootParams[0].Descriptor.ShaderRegister = 0u;
    rootParams[0].Descriptor.RegisterSpace  = 0u;
    rootParams[0].Descriptor.Flags          = D3D12_ROOT_DESCRIPTOR_FLAG_DATA_VOLATILE;
    rootParams[0].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;

    rootParams[1].ParameterType    = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rootParams[1].DescriptorTable  = {1u, &srvRange};
    rootParams[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    rootParams[2].ParameterType    = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rootParams[2].DescriptorTable  = {1u, &uavRange};
    rootParams[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_VERSIONED_ROOT_SIGNATURE_DESC rsDesc{};
    rsDesc.Version                = D3D_ROOT_SIGNATURE_VERSION_1_1;
    rsDesc.Desc_1_1.NumParameters = 3u;
    rsDesc.Desc_1_1.pParameters   = rootParams;
    rsDesc.Desc_1_1.Flags         = D3D12_ROOT_SIGNATURE_FLAG_NONE;

    // Use ID3D12DeviceConfiguration::SerializeVersionedRootSignature from the already-created device
    // so standalone Frame.exe (embedded Agility SDK 621 via DeviceFactory) never triggers a .\D3D12\ lookup (0x887E0003).
    gpu::ComPtr<ID3DBlob> sigBlob, errBlob;
    gpu::ComPtr<ID3D12DeviceConfiguration> devConfig;
    HRESULT hr = E_FAIL;
    if (SUCCEEDED(dev->QueryInterface(IID_PPV_ARGS(&devConfig))) && devConfig) {
        hr = devConfig->SerializeVersionedRootSignature(&rsDesc, &sigBlob, &errBlob);
    } else {
        hr = D3D12SerializeVersionedRootSignature(&rsDesc, &sigBlob, &errBlob);
    }
    if (FAILED(hr)) {
        if (errBlob) std::fprintf(stderr, "Dx12UniteEvaluator rootSig error: %s\n", static_cast<const char*>(errBlob->GetBufferPointer()));
        DX_CHECK(hr);
    }
    DX_CHECK(dev->CreateRootSignature(0, sigBlob->GetBufferPointer(), sigBlob->GetBufferSize(), IID_PPV_ARGS(&rootSig_)));
    rootSig_->SetName(L"UniteComputeRootSig");

    // Command signature for ExecuteIndirect Dispatch (`large` pass)
    D3D12_INDIRECT_ARGUMENT_DESC argDesc{};
    argDesc.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
    D3D12_COMMAND_SIGNATURE_DESC csDesc{};
    csDesc.ByteStride       = sizeof(D3D12_DISPATCH_ARGUMENTS);
    csDesc.NumArgumentDescs = 1u;
    csDesc.pArgumentDescs   = &argDesc;
    DX_CHECK(dev->CreateCommandSignature(&csDesc, nullptr, IID_PPV_ARGS(&dispatchIndirectSig_)));
    dispatchIndirectSig_->SetName(L"UniteDispatchIndirectSig");

    // Private shader-visible descriptor heap + CPU clear descriptor heap
    descInc_ = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_DESCRIPTOR_HEAP_DESC gpuHeapDesc{};
    gpuHeapDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    gpuHeapDesc.NumDescriptors = kGpuHeapCap;
    gpuHeapDesc.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    DX_CHECK(dev->CreateDescriptorHeap(&gpuHeapDesc, IID_PPV_ARGS(&gpuHeap_)));
    gpuHeap_->SetName(L"UniteGpuDescHeap");

    D3D12_DESCRIPTOR_HEAP_DESC cpuHeapDesc{};
    cpuHeapDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    cpuHeapDesc.NumDescriptors = kCpuClearCap;
    cpuHeapDesc.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    DX_CHECK(dev->CreateDescriptorHeap(&cpuHeapDesc, IID_PPV_ARGS(&cpuClearHeap_)));
    cpuClearHeap_->SetName(L"UniteCpuClearHeap");

    cbvRing_ = ctx_->createBuffer(kCbvRingBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, L"UniteCbvRing");

    if (!deferPsos) ensurePipelines();
    return true;
}

void Dx12UniteEvaluator::compileDeferredPso(u32 index) {
    if (index >= kDeferredPsoCount || !ctx_) return;
    if (psoReady_[index].load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(psoMutex_);
    if (psoReady_[index].load(std::memory_order_relaxed) || !ctx_) return;
    auto* dev = ctx_->device();
    const auto& spec = kPsoSpecs[index];
    auto bytes = gpu::Dx12Context::loadShaderBinary(shaderDir_ / spec.dxilName);
    D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature = rootSig_.Get();
    desc.CS             = {bytes.data(), bytes.size()};
    gpu::ComPtr<ID3D12PipelineState> pso;
    DX_CHECK(dev->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pso)));
    pso->SetName(spec.debugName);
    psos_[index] = std::move(pso);
    psoReady_[index].store(true, std::memory_order_release);
}

void Dx12UniteEvaluator::ensurePipelines() {
    for (u32 i = 0u; i < kDeferredPsoCount; ++i) compileDeferredPso(i);
}

void Dx12UniteEvaluator::waitComputeIdle() {
    if (!ctx_ || !ctx_->computeQueue() || !ctx_->computeFence()) return;
    if (lastComputeFenceVal_ > 0u) {
        ctx_->waitForComputeFenceValue(lastComputeFenceVal_);
    } else {
        ctx_->waitForComputeFenceValue(ctx_->signalComputeQueue());
    }
}

void Dx12UniteEvaluator::shutdown() {
    if (!ctx_) return;
    std::lock_guard<std::mutex> evalLock(evalMutex_);
    waitComputeIdle();

    auto destroy = [&](gpu::GpuBuffer& b) { ctx_->destroyBuffer(b); };
    destroy(cbvRing_);
    destroy(uploadBuf_);
    destroy(readbackBuf_);
    destroy(hermiteReadbackBuf_);
    destroy(smallReadbackBuf_);

    destroy(triBuf_);
    destroy(eventsBuf_);
    destroy(stateBuf_);
    destroy(tasksBuf_);
    destroy(taskIndirectBuf_);
    destroy(packedBuf_);
    destroy(hermiteOutBuf_);
    destroy(hermiteHeadBuf_);
    destroy(rayRangesBuf_);

    destroy(filterSrcBuf_);
    destroy(filterABuf_);
    destroy(filterBBuf_);
    destroy(filterCBuf_);
    destroy(filterOutBuf_);

    destroy(restoreRawBuf_);
    destroy(restoreBaseBuf_);
    destroy(restoreSmoothBuf_);
    destroy(restoreOutBuf_);

    destroy(qefDataBuf_);
    destroy(qefMetaBuf_);
    destroy(qefOutBuf_);

    destroy(relaxPosABuf_);
    destroy(relaxPosBBuf_);
    destroy(relaxPropBuf_);
    destroy(relaxRefNormBuf_);
    destroy(relaxNormBuf_);
    destroy(relaxStateBuf_);
    destroy(relaxAdjBuf_);
    destroy(relaxIdxBuf_);
    destroy(relaxFieldBuf_);
    destroy(relaxStatusBuf_);

    for (auto& p : psos_) p.Reset();
    for (auto& f : psoReady_) f.store(false, std::memory_order_relaxed);
    gpuHeap_.Reset();
    cpuClearHeap_.Reset();
    dispatchIndirectSig_.Reset();
    rootSig_.Reset();
    computeCmd_.Reset();
    computeAlloc_.Reset();
    shaderDir_.clear();
    lastComputeFenceVal_ = 0u;
    ctx_ = nullptr;
}

void Dx12UniteEvaluator::resetPerSubmissionState() {
    gpuDescCursor_  = 0u;
    cpuClearCursor_ = 0u;
    cbvCursor_      = 0u;
}

void Dx12UniteEvaluator::ensureGpuBuffer(gpu::GpuBuffer& buf, u64 neededBytes, D3D12_RESOURCE_FLAGS flags, const wchar_t* name) {
    const u64 req = alignUp(std::max<u64>(neededBytes, 256ull), 256ull);
    if (buf.valid() && buf.sizeBytes >= req) return;
    ctx_->destroyBuffer(buf);
    const u64 alloc = std::max<u64>(req, buf.sizeBytes > 0ull ? std::min<u64>(buf.sizeBytes * 2ull, kMaxStorageCap) : 4096ull);
    buf = ctx_->createBuffer(std::max(req, alloc), D3D12_HEAP_TYPE_DEFAULT, flags, name);
}

void Dx12UniteEvaluator::ensureUploadBuffer(gpu::GpuBuffer& buf, u64 neededBytes, const wchar_t* name) {
    const u64 req = alignUp(std::max<u64>(neededBytes, 4096ull), 256ull);
    if (buf.valid() && buf.sizeBytes >= req) return;
    ctx_->destroyBuffer(buf);
    const u64 alloc = std::max<u64>(req, buf.sizeBytes > 0ull ? buf.sizeBytes * 2ull : 65536ull);
    buf = ctx_->createBuffer(alloc, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, name);
}

void Dx12UniteEvaluator::ensureReadbackBuffer(gpu::GpuBuffer& buf, u64 neededBytes, const wchar_t* name) {
    const u64 req = alignUp(std::max<u64>(neededBytes, 4096ull), 256ull);
    if (buf.valid() && buf.sizeBytes >= req) return;
    ctx_->destroyBuffer(buf);
    const u64 alloc = std::max<u64>(req, buf.sizeBytes > 0ull ? buf.sizeBytes * 2ull : 65536ull);
    buf = ctx_->createBuffer(alloc, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, name);
}

D3D12_GPU_VIRTUAL_ADDRESS Dx12UniteEvaluator::writeCbv(const void* data, size_t sizeBytes) {
    const u64 aligned = alignUp(std::max<u64>(sizeBytes, 16ull), 256ull);
    FRAME_ASSERT(cbvCursor_ + aligned <= kCbvRingBytes);
    auto* dst = static_cast<u8*>(cbvRing_.mapped) + cbvCursor_;
    std::memcpy(dst, data, sizeBytes);
    const D3D12_GPU_VIRTUAL_ADDRESS addr = cbvRing_.gpuAddress() + cbvCursor_;
    cbvCursor_ += aligned;
    return addr;
}

void Dx12UniteEvaluator::bindDescriptorTables(ID3D12GraphicsCommandList7* cmd,
                                              const std::array<BufView, 3>& srvs,
                                              const std::array<BufView, 7>& uavs) {
    FRAME_ASSERT(gpuDescCursor_ + 10u <= kGpuHeapCap);
    auto* dev = ctx_->device();
    const D3D12_CPU_DESCRIPTOR_HANDLE cpuBase = gpuHeap_->GetCPUDescriptorHandleForHeapStart();
    const D3D12_GPU_DESCRIPTOR_HANDLE gpuBase = gpuHeap_->GetGPUDescriptorHandleForHeapStart();

    const u32 srvStart = gpuDescCursor_;
    for (u32 i = 0u; i < 3u; ++i) {
        D3D12_CPU_DESCRIPTOR_HANDLE h{cpuBase.ptr + static_cast<SIZE_T>(gpuDescCursor_++) * descInc_};
        D3D12_SHADER_RESOURCE_VIEW_DESC d{};
        d.ViewDimension           = D3D12_SRV_DIMENSION_BUFFER;
        d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if (srvs[i].res && srvs[i].numElements > 0u) {
            d.Format                     = DXGI_FORMAT_UNKNOWN;
            d.Buffer.FirstElement        = 0u;
            d.Buffer.NumElements         = srvs[i].numElements;
            d.Buffer.StructureByteStride = srvs[i].stride;
            d.Buffer.Flags               = D3D12_BUFFER_SRV_FLAG_NONE;
            dev->CreateShaderResourceView(srvs[i].res, &d, h);
        } else {
            d.Format              = DXGI_FORMAT_R32_UINT;
            d.Buffer.FirstElement = 0u;
            d.Buffer.NumElements  = 1u;
            d.Buffer.Flags        = D3D12_BUFFER_SRV_FLAG_NONE;
            dev->CreateShaderResourceView(nullptr, &d, h);
        }
    }

    const u32 uavStart = gpuDescCursor_;
    for (u32 i = 0u; i < 7u; ++i) {
        D3D12_CPU_DESCRIPTOR_HANDLE h{cpuBase.ptr + static_cast<SIZE_T>(gpuDescCursor_++) * descInc_};
        D3D12_UNORDERED_ACCESS_VIEW_DESC d{};
        d.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        if (uavs[i].res && uavs[i].numElements > 0u) {
            d.Format                     = DXGI_FORMAT_UNKNOWN;
            d.Buffer.FirstElement        = 0u;
            d.Buffer.NumElements         = uavs[i].numElements;
            d.Buffer.StructureByteStride = uavs[i].stride;
            d.Buffer.Flags               = D3D12_BUFFER_UAV_FLAG_NONE;
            dev->CreateUnorderedAccessView(uavs[i].res, nullptr, &d, h);
        } else {
            d.Format              = DXGI_FORMAT_R32_UINT;
            d.Buffer.FirstElement = 0u;
            d.Buffer.NumElements  = 1u;
            d.Buffer.Flags        = D3D12_BUFFER_UAV_FLAG_NONE;
            dev->CreateUnorderedAccessView(nullptr, nullptr, &d, h);
        }
    }

    D3D12_GPU_DESCRIPTOR_HANDLE srvGpu{gpuBase.ptr + static_cast<UINT64>(srvStart) * descInc_};
    D3D12_GPU_DESCRIPTOR_HANDLE uavGpu{gpuBase.ptr + static_cast<UINT64>(uavStart) * descInc_};
    cmd->SetComputeRootDescriptorTable(1u, srvGpu);
    cmd->SetComputeRootDescriptorTable(2u, uavGpu);
}

void Dx12UniteEvaluator::clearBufferZero(ID3D12GraphicsCommandList7* cmd, ID3D12Resource* res, u64 sizeBytes) {
    if (!res || sizeBytes == 0ull) return;
    FRAME_ASSERT(gpuDescCursor_ + 1u <= kGpuHeapCap);
    FRAME_ASSERT(cpuClearCursor_ + 1u <= kCpuClearCap);
    auto* dev = ctx_->device();
    const u32 numWords = static_cast<u32>((sizeBytes + 3ull) / 4ull);

    D3D12_UNORDERED_ACCESS_VIEW_DESC d{};
    d.Format              = DXGI_FORMAT_R32_TYPELESS;
    d.ViewDimension       = D3D12_UAV_DIMENSION_BUFFER;
    d.Buffer.FirstElement = 0u;
    d.Buffer.NumElements  = numWords;
    d.Buffer.Flags        = D3D12_BUFFER_UAV_FLAG_RAW;

    const u32 gSlot = gpuDescCursor_++;
    const u32 cSlot = cpuClearCursor_++;
    D3D12_CPU_DESCRIPTOR_HANDLE gCpu{gpuHeap_->GetCPUDescriptorHandleForHeapStart().ptr + static_cast<SIZE_T>(gSlot) * descInc_};
    D3D12_GPU_DESCRIPTOR_HANDLE gGpu{gpuHeap_->GetGPUDescriptorHandleForHeapStart().ptr + static_cast<UINT64>(gSlot) * descInc_};
    D3D12_CPU_DESCRIPTOR_HANDLE cCpu{cpuClearHeap_->GetCPUDescriptorHandleForHeapStart().ptr + static_cast<SIZE_T>(cSlot) * descInc_};

    dev->CreateUnorderedAccessView(res, nullptr, &d, gCpu);
    dev->CreateUnorderedAccessView(res, nullptr, &d, cCpu);

    static constexpr UINT kZero[4] = {0u, 0u, 0u, 0u};
    cmd->ClearUnorderedAccessViewUint(gGpu, cCpu, res, kZero, 0u, nullptr);
}

void Dx12UniteEvaluator::submitAndWait() {
    DX_CHECK(computeCmd_->Close());
    ID3D12CommandList* lists[] = {computeCmd_.Get()};
    ctx_->computeQueue()->ExecuteCommandLists(1u, lists);
    lastComputeFenceVal_ = ctx_->signalComputeQueue();
    ctx_->waitForComputeFenceValue(lastComputeFenceVal_);
}

// =============================================================================
// Stage 2: Directional Solid Rasterization + Hermite Crossings (4 DXIL entries)
// =============================================================================
bool Dx12UniteEvaluator::rasterizeVolume(unite_kernel::Volume* volume,
                                         std::span<const f32> triangles,
                                         std::span<const cad::UniteLevelRange> ranges,
                                         const f32 origin[3],
                                         f32 inv,
                                         const int dims[3],
                                         int fp,
                                         bool& outHermiteOverflow) {
    if (!ctx_ || !volume || triangles.empty() || ranges.empty()) return false;
    std::lock_guard<std::mutex> lock(evalMutex_);
    for (u32 i = kPsoSmall; i <= kPsoPack; ++i) compileDeferredPso(i);

    const u32 nx = static_cast<u32>(dims[0]);
    const u32 ny = static_cast<u32>(dims[1]);
    const u32 nz = static_cast<u32>(dims[2]);
    if (nx < 4u || ny < 4u || nz < 2u) return false;
    const u64 plane = static_cast<u64>(nx) * static_cast<u64>(ny);
    constexpr u32 kHalo  = 2u;
    constexpr u32 kExtra = 2u * kHalo + 1u;

    const u64 slabBudgetBytes = std::min<u64>(108ull * 1024ull * 1024ull, kMaxStorageCap);
    const i64 rawBudgetDepth = static_cast<i64>(slabBudgetBytes / std::max<u64>(plane * 12ull, 1ull)) - static_cast<i64>(kExtra);
    const u32 budgetDepth = static_cast<u32>(std::max<i64>(1, rawBudgetDepth));
    const u32 maxDepth = std::min<u32>(nz - 1u, budgetDepth >= 8u ? 8u * (budgetDepth / 8u) : budgetDepth);
    const u64 capacity = plane * static_cast<u64>(maxDepth + kExtra);
    if (capacity * 12ull > kMaxStorageCap) return false;

    const u64 maxRays = std::max<u64>(plane, static_cast<u64>(std::max(nx, ny)) * static_cast<u64>(maxDepth + kExtra));
    const u32 maxHermiteRecords = static_cast<u32>(std::min<u64>(
        kMaxStorageCap / 12ull,
        std::max<u64>(262144ull, std::min<u64>(1048576ull, plane * 3ull))));

    const u32 chunkFacesMax = static_cast<u32>(kMaxStorageCap / 36ull);
    u32 maxChunkCount = 1u;
    for (const auto& r : ranges) {
        if (r.count > 0u) maxChunkCount = std::max(maxChunkCount, std::min(r.count, chunkFacesMax));
    }

    const u64 bytesPerSlab = 4ull * ((capacity + 1ull) / 2ull);
    const u64 tasksBytes   = 20ull + 4ull * static_cast<u64>(maxChunkCount);

    ensureGpuBuffer(triBuf_,          static_cast<u64>(maxChunkCount) * 36ull, D3D12_RESOURCE_FLAG_NONE, L"UniteTriangles");
    ensureGpuBuffer(eventsBuf_,       capacity * 12ull,                        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"UniteEvents");
    ensureGpuBuffer(stateBuf_,        capacity * 4ull,                         D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"UniteState");
    ensureGpuBuffer(tasksBuf_,        tasksBytes,                              D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"UniteTasks");
    ensureGpuBuffer(taskIndirectBuf_, 256ull,                                  D3D12_RESOURCE_FLAG_NONE, L"UniteTaskIndirect");
    ensureGpuBuffer(packedBuf_,       bytesPerSlab,                            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"UnitePacked");
    ensureGpuBuffer(hermiteOutBuf_,   static_cast<u64>(maxHermiteRecords) * 12ull, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"UniteHermiteOut");
    ensureGpuBuffer(hermiteHeadBuf_,  256ull,                                  D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"UniteHermiteHead");
    ensureGpuBuffer(rayRangesBuf_,    maxRays * 12ull,                         D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"UniteRayRanges");

    // Upload buffer holds: [0..19] taskReset, [32..39] hermiteHeadReset, [256..] all source triangles (if single-chunkable) or per-chunk.
    const u64 triTotalBytes = static_cast<u64>(triangles.size()) * sizeof(f32);
    const bool singleUploadAllTris = (triTotalBytes <= kMaxStorageCap);
    ensureUploadBuffer(uploadBuf_, 256ull + (singleUploadAllTris ? triTotalBytes : static_cast<u64>(maxChunkCount) * 36ull), L"UniteRasterUpload");
    ensureReadbackBuffer(readbackBuf_,        bytesPerSlab, L"UniteSlabReadback");
    ensureReadbackBuffer(hermiteReadbackBuf_, static_cast<u64>(maxHermiteRecords) * 12ull, L"UniteHermiteReadback");
    ensureReadbackBuffer(smallReadbackBuf_,   256ull, L"UniteSmallReadback");

    auto* upBytes = static_cast<u8*>(uploadBuf_.mapped);
    const u32 taskReset[5]       = {0u, 1u, 1u, 0u, 0u};
    const u32 hermiteReset[2]    = {0u, maxHermiteRecords};
    std::memcpy(upBytes + 0,  taskReset,    sizeof(taskReset));
    std::memcpy(upBytes + 32, hermiteReset, sizeof(hermiteReset));

    // If all triangles fit in triBuf_ at once (the common case up to 3.55M triangles!), upload once before slab loop.
    if (singleUploadAllTris) {
        ensureGpuBuffer(triBuf_, triTotalBytes, D3D12_RESOURCE_FLAG_NONE, L"UniteTriangles");
        std::memcpy(upBytes + 256, triangles.data(), static_cast<size_t>(triTotalBytes));
        DX_CHECK(computeAlloc_->Reset());
        DX_CHECK(computeCmd_->Reset(computeAlloc_.Get(), nullptr));
        auto bPre = commonToCopyDst(triBuf_.resource.Get());
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bPre, 1}, {});
        computeCmd_->CopyBufferRegion(triBuf_.resource.Get(), 0, uploadBuf_.resource.Get(), 256, triTotalBytes);
        auto bPost = copyToSrv(triBuf_.resource.Get());
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bPost, 1}, {});
        submitAndWait();
    }

    outHermiteOverflow = false;
    u64 dispatches = 0u;

    for (u32 first = 0u; first + 1u < nz; first += maxDepth) {
        const u32 depth  = std::min<u32>(maxDepth, (nz - 1u) - first);
        const u32 localZ = depth + kExtra;
        const u32 nCells = static_cast<u32>(plane * static_cast<u64>(localZ));
        const u32 layers = (first + depth == nz - 1u) ? (depth + 1u) : depth;
        const u32 rayCounts[3] = {ny * localZ, nx * localZ, static_cast<u32>(plane)};

        // Reset command list for this slab
        resetPerSubmissionState();
        DX_CHECK(computeAlloc_->Reset());
        DX_CHECK(computeCmd_->Reset(computeAlloc_.Get(), nullptr));
        ID3D12DescriptorHeap* heaps[] = {gpuHeap_.Get()};
        computeCmd_->SetDescriptorHeaps(1u, heaps);
        computeCmd_->SetComputeRootSignature(rootSig_.Get());

        // Reset hermiteHead = [0, maxHermiteRecords]
        {
            D3D12_BUFFER_BARRIER pre[5]{
                commonToCopyDst(hermiteHeadBuf_.resource.Get()),
                commonToUav(hermiteOutBuf_.resource.Get()),
                commonToUav(packedBuf_.resource.Get()),
                commonToUav(eventsBuf_.resource.Get()),
                commonToUav(rayRangesBuf_.resource.Get()),
            };
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), pre, {});
            computeCmd_->CopyBufferRegion(hermiteHeadBuf_.resource.Get(), 0, uploadBuf_.resource.Get(), 32, 8);
            auto bHead = copyToUav(hermiteHeadBuf_.resource.Get());
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bHead, 1}, {});
        }

        for (const auto& range : ranges) {
            if (range.count == 0u) continue;

            // Clear stateBuf to 0
            {
                auto bPre = gpu::Dx12Context::makeBufferBarrier(
                    stateBuf_.resource.Get(),
                    D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_CLEAR_UNORDERED_ACCESS_VIEW,
                    D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS);
                gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bPre, 1}, {});
                clearBufferZero(computeCmd_.Get(), stateBuf_.resource.Get(), static_cast<u64>(nCells) * 4ull);
                auto bPost = gpu::Dx12Context::makeBufferBarrier(
                    stateBuf_.resource.Get(),
                    D3D12_BARRIER_SYNC_CLEAR_UNORDERED_ACCESS_VIEW, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                    D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS);
                gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bPost, 1}, {});
            }

            D3D12_GPU_VIRTUAL_ADDRESS axis0Cbv = 0;

            for (u32 axis = 0u; axis < 3u; ++axis) {
                // Clear eventsBuf and rayRangesBuf
                {
                    D3D12_BUFFER_BARRIER bClrPre[2]{
                        gpu::Dx12Context::makeBufferBarrier(eventsBuf_.resource.Get(),
                            D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_CLEAR_UNORDERED_ACCESS_VIEW,
                            D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
                        gpu::Dx12Context::makeBufferBarrier(rayRangesBuf_.resource.Get(),
                            D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_CLEAR_UNORDERED_ACCESS_VIEW,
                            D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
                    };
                    gpu::Dx12Context::emitBarriers(computeCmd_.Get(), bClrPre, {});
                    clearBufferZero(computeCmd_.Get(), eventsBuf_.resource.Get(), static_cast<u64>(nCells) * 12ull);
                    clearBufferZero(computeCmd_.Get(), rayRangesBuf_.resource.Get(), static_cast<u64>(rayCounts[axis]) * 12ull);
                    D3D12_BUFFER_BARRIER bClrPost[2]{
                        gpu::Dx12Context::makeBufferBarrier(eventsBuf_.resource.Get(),
                            D3D12_BARRIER_SYNC_CLEAR_UNORDERED_ACCESS_VIEW, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                            D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
                        gpu::Dx12Context::makeBufferBarrier(rayRangesBuf_.resource.Get(),
                            D3D12_BARRIER_SYNC_CLEAR_UNORDERED_ACCESS_VIEW, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                            D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
                    };
                    gpu::Dx12Context::emitBarriers(computeCmd_.Get(), bClrPost, {});
                }

                const u32 mode0 = (axis & 3u) | ((layers & 32767u) << 2u) | ((depth & 32767u) << 17u);
                D3D12_GPU_VIRTUAL_ADDRESS scanCbv = 0;

                for (u32 chunkFirst = 0u; chunkFirst < range.count; chunkFirst += chunkFacesMax) {
                    const u32 chunkCount = std::min(chunkFacesMax, range.count - chunkFirst);
                    const u32 globalTriStart = range.first + chunkFirst;

                    // If triangles are huge (>128MB) or range.first != 0, we create an SRV at FirstElement = globalTriStart * 9
                    // when singleUploadAllTris is true (ZERO copy per chunk!), or upload chunk otherwise.
                    u32 triFirstElem = 0u;
                    if (!singleUploadAllTris) {
                        // Flush pending work before overwriting uploadBuf_ if needed
                        const u64 cBytes = static_cast<u64>(chunkCount) * 36ull;
                        std::memcpy(upBytes + 256, triangles.data() + static_cast<size_t>(globalTriStart) * 9u, static_cast<size_t>(cBytes));
                        auto bTPre = gpu::Dx12Context::makeBufferBarrier(triBuf_.resource.Get(),
                            D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COPY,
                            D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_COPY_DEST);
                        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bTPre, 1}, {});
                        computeCmd_->CopyBufferRegion(triBuf_.resource.Get(), 0, uploadBuf_.resource.Get(), 256, cBytes);
                        auto bTPost = copyToSrv(triBuf_.resource.Get());
                        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bTPost, 1}, {});
                    } else {
                        triFirstElem = globalTriStart * 9u;
                    }

                    UniteRasterParamsGpu params{};
                    params.dims[0]   = nx;
                    params.dims[1]   = ny;
                    params.dims[2]   = localZ;
                    params.dims[3]   = chunkCount;
                    params.origin[0] = origin[0];
                    params.origin[1] = origin[1];
                    params.origin[2] = origin[2];
                    params.origin[3] = inv;
                    params.mode[0]   = mode0;
                    params.mode[1]   = static_cast<u32>(fp);
                    params.mode[2]   = first + 6u - kHalo;
                    params.mode[3]   = range.level;
                    const D3D12_GPU_VIRTUAL_ADDRESS cbvAddr = writeCbv(&params, sizeof(params));
                    if (chunkFirst == 0u) {
                        scanCbv = cbvAddr;
                        if (axis == 0u) axis0Cbv = cbvAddr;
                    }

                    // Reset tasks header [0, 1, 1, 0, 0]
                    {
                        auto bPre = commonToCopyDst(tasksBuf_.resource.Get());
                        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bPre, 1}, {});
                        computeCmd_->CopyBufferRegion(tasksBuf_.resource.Get(), 0, uploadBuf_.resource.Get(), 0, 20);
                        auto bPost = copyToUav(tasksBuf_.resource.Get());
                        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bPost, 1}, {});
                    }

                    // Bind tables with custom FirstElement for triBuf_ so nested levels share one VRAM buffer!
                    FRAME_ASSERT(gpuDescCursor_ + 10u <= kGpuHeapCap);
                    auto* dev = ctx_->device();
                    const D3D12_CPU_DESCRIPTOR_HANDLE cpuBase = gpuHeap_->GetCPUDescriptorHandleForHeapStart();
                    const D3D12_GPU_DESCRIPTOR_HANDLE gpuBase = gpuHeap_->GetGPUDescriptorHandleForHeapStart();
                    const u32 srvStart = gpuDescCursor_;
                    {
                        D3D12_SHADER_RESOURCE_VIEW_DESC td{};
                        td.Format                     = DXGI_FORMAT_UNKNOWN;
                        td.ViewDimension              = D3D12_SRV_DIMENSION_BUFFER;
                        td.Shader4ComponentMapping    = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                        td.Buffer.FirstElement        = triFirstElem;
                        td.Buffer.NumElements         = chunkCount * 9u;
                        td.Buffer.StructureByteStride = 4u;
                        dev->CreateShaderResourceView(triBuf_.resource.Get(), &td,
                            {cpuBase.ptr + static_cast<SIZE_T>(gpuDescCursor_++) * descInc_});
                        for (u32 k = 1u; k < 3u; ++k) {
                            D3D12_SHADER_RESOURCE_VIEW_DESC nd{};
                            nd.Format = DXGI_FORMAT_R32_UINT; nd.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
                            nd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; nd.Buffer.NumElements = 1u;
                            dev->CreateShaderResourceView(nullptr, &nd, {cpuBase.ptr + static_cast<SIZE_T>(gpuDescCursor_++) * descInc_});
                        }
                    }
                    const std::array<BufView, 7> uavs = {{
                        {eventsBuf_.resource.Get(),      nCells,                          12u}, // u0
                        {stateBuf_.resource.Get(),       nCells,                           4u}, // u1
                        {tasksBuf_.resource.Get(),       5u + chunkCount,                  4u}, // u2
                        {packedBuf_.resource.Get(),      (nCells + 1u) / 2u,               4u}, // u3
                        {hermiteOutBuf_.resource.Get(),  maxHermiteRecords * 3u,           4u}, // u4
                        {hermiteHeadBuf_.resource.Get(), 2u,                               4u}, // u5
                        {rayRangesBuf_.resource.Get(),   rayCounts[axis],                 12u}, // u6
                    }};
                    const u32 uavStart = gpuDescCursor_;
                    for (u32 i = 0u; i < 7u; ++i) {
                        D3D12_UNORDERED_ACCESS_VIEW_DESC ud{};
                        ud.ViewDimension              = D3D12_UAV_DIMENSION_BUFFER;
                        ud.Format                     = DXGI_FORMAT_UNKNOWN;
                        ud.Buffer.FirstElement        = 0u;
                        ud.Buffer.NumElements         = uavs[i].numElements;
                        ud.Buffer.StructureByteStride = uavs[i].stride;
                        dev->CreateUnorderedAccessView(uavs[i].res, nullptr, &ud,
                            {cpuBase.ptr + static_cast<SIZE_T>(gpuDescCursor_++) * descInc_});
                    }

                    computeCmd_->SetComputeRootConstantBufferView(0u, cbvAddr);
                    computeCmd_->SetComputeRootDescriptorTable(1u, {gpuBase.ptr + static_cast<UINT64>(srvStart) * descInc_});
                    computeCmd_->SetComputeRootDescriptorTable(2u, {gpuBase.ptr + static_cast<UINT64>(uavStart) * descInc_});

                    // 1. small
                    computeCmd_->SetPipelineState(psos_[kPsoSmall].Get());
                    dispatch2D(computeCmd_.Get(), chunkCount);
                    ++dispatches;

                    // Copy tasks[0..2] -> taskIndirectBuf_ for ExecuteIndirect(large)
                    {
                        D3D12_BUFFER_BARRIER bIndPre[2]{
                            uavToCopySrc(tasksBuf_.resource.Get()),
                            commonToCopyDst(taskIndirectBuf_.resource.Get()),
                        };
                        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), bIndPre, {});
                        computeCmd_->CopyBufferRegion(taskIndirectBuf_.resource.Get(), 0, tasksBuf_.resource.Get(), 0, 12);
                        D3D12_BUFFER_BARRIER bIndPost[4]{
                            gpu::Dx12Context::makeBufferBarrier(taskIndirectBuf_.resource.Get(),
                                D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_EXECUTE_INDIRECT,
                                D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_INDIRECT_ARGUMENT),
                            gpu::Dx12Context::makeBufferBarrier(tasksBuf_.resource.Get(),
                                D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                                D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
                            uavToUav(eventsBuf_.resource.Get()),
                            uavToUav(rayRangesBuf_.resource.Get()),
                        };
                        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), bIndPost, {});
                    }

                    // 2. large (ExecuteIndirect!)
                    computeCmd_->SetPipelineState(psos_[kPsoLarge].Get());
                    computeCmd_->ExecuteIndirect(dispatchIndirectSig_.Get(), 1u, taskIndirectBuf_.resource.Get(), 0, nullptr, 0);
                    ++dispatches;

                    D3D12_BUFFER_BARRIER bPostLarge[2]{
                        uavToUav(eventsBuf_.resource.Get()),
                        uavToUav(rayRangesBuf_.resource.Get()),
                    };
                    gpu::Dx12Context::emitBarriers(computeCmd_.Get(), bPostLarge, {});
                }

                // 3. scan
                computeCmd_->SetComputeRootConstantBufferView(0u, scanCbv);
                computeCmd_->SetPipelineState(psos_[kPsoScan].Get());
                dispatch2D(computeCmd_.Get(), rayCounts[axis]);
                ++dispatches;

                D3D12_BUFFER_BARRIER bPostScan[3]{
                    uavToUav(stateBuf_.resource.Get()),
                    uavToUav(hermiteOutBuf_.resource.Get()),
                    uavToUav(hermiteHeadBuf_.resource.Get()),
                };
                gpu::Dx12Context::emitBarriers(computeCmd_.Get(), bPostScan, {});
            }

            // 4. pack (using axis=0 CBV so mode.w = range.level)
            computeCmd_->SetComputeRootConstantBufferView(0u, axis0Cbv);
            computeCmd_->SetPipelineState(psos_[kPsoPack].Get());
            dispatch2D(computeCmd_.Get(), (nCells + 1u) / 2u);
            ++dispatches;

            auto bPack = uavToUav(packedBuf_.resource.Get());
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bPack, 1}, {});
        }

        // Copy slab field + hermite head + hermite records to readback
        const u64 length     = plane * static_cast<u64>(depth + 1u);
        const u64 copyBytes  = 4ull * ((length + 1ull) / 2ull);
        const u64 packedOff  = 2ull * static_cast<u64>(kHalo) * plane;
        const u64 hermBytes  = static_cast<u64>(maxHermiteRecords) * 12ull;
        {
            D3D12_BUFFER_BARRIER bRbPre[3]{
                uavToCopySrc(packedBuf_.resource.Get()),
                uavToCopySrc(hermiteHeadBuf_.resource.Get()),
                uavToCopySrc(hermiteOutBuf_.resource.Get()),
            };
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), bRbPre, {});
            computeCmd_->CopyBufferRegion(readbackBuf_.resource.Get(), 0, packedBuf_.resource.Get(), packedOff, copyBytes);
            computeCmd_->CopyBufferRegion(smallReadbackBuf_.resource.Get(), 0, hermiteHeadBuf_.resource.Get(), 0, 8);
            computeCmd_->CopyBufferRegion(hermiteReadbackBuf_.resource.Get(), 0, hermiteOutBuf_.resource.Get(), 0, hermBytes);
            D3D12_BUFFER_BARRIER bRbPost[3]{
                gpu::Dx12Context::makeBufferBarrier(packedBuf_.resource.Get(), D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_COMMON),
                gpu::Dx12Context::makeBufferBarrier(hermiteHeadBuf_.resource.Get(), D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_COMMON),
                gpu::Dx12Context::makeBufferBarrier(hermiteOutBuf_.resource.Get(), D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_COMMON),
            };
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), bRbPost, {});
        }

        submitAndWait();

        const auto* fieldPtr = static_cast<const int16_t*>(readbackBuf_.mapped);
        unite_kernel::volume_slab(volume, fieldPtr, static_cast<int>(first), static_cast<int>(layers));

        const auto* headPtr = static_cast<const u32*>(smallReadbackBuf_.mapped);
        const u32 totalHermite = headPtr[0];
        const bool overflow = totalHermite > maxHermiteRecords;
        if (overflow) outHermiteOverflow = true;
        const u32 kept = std::min(totalHermite, maxHermiteRecords);
        if (kept > 0u || overflow) {
            const auto* hPtr = static_cast<const u32*>(hermiteReadbackBuf_.mapped);
            unite_kernel::volume_ingest_hermite(volume, hPtr, kept * 3u, overflow ? 1 : 0);
        }
    }

    lastDispatchCount_ += dispatches;
    return true;
}

// =============================================================================
// Stage 3: Metric Distance Field Filter + Coarse-to-Fine Restore (6 DXIL entries)
// =============================================================================
bool Dx12UniteEvaluator::smoothVolume(unite_kernel::Volume* volume,
                                      const int dims[3],
                                      f64 radiusCells) {
    if (!ctx_ || !volume) return false;
    std::lock_guard<std::mutex> lock(evalMutex_);
    for (u32 i = kPsoSeed; i <= kPsoRestore; ++i) compileDeferredPso(i);

    const int step = unite_kernel::begin_filter(volume, radiusCells);
    if (radiusCells <= 0.0) return true;

    const int working[3] = {
        (dims[0] + step - 1) / step,
        (dims[1] + step - 1) / step,
        (dims[2] + step - 1) / step,
    };
    const f64 support    = std::min(8.0, radiusCells / static_cast<f64>(step));
    const int r          = static_cast<int>(std::ceil(support));
    const int iterations = static_cast<int>(std::ceil(std::sqrt(3.0) * static_cast<f64>(r + 2))) + 1;
    const int pad        = std::max(r + iterations + 2, static_cast<int>(std::ceil(2.0 * support)) + 4);
    constexpr int kWidth = 96;

    const int limit[3] = {
        std::min(kWidth, 8 * ((working[0] + 7) / 8)),
        std::min(kWidth, 8 * ((working[1] + 7) / 8)),
        std::min(kWidth, 8 * ((working[2] + 7) / 8)),
    };
    const u64 capCells = static_cast<u64>(limit[0] + 2 * pad) *
                         static_cast<u64>(limit[1] + 2 * pad) *
                         static_cast<u64>(limit[2] + 2 * pad);
    const u64 outCells = static_cast<u64>(limit[0]) * static_cast<u64>(limit[1]) * static_cast<u64>(limit[2]);

    ensureGpuBuffer(filterSrcBuf_, capCells * 2ull, D3D12_RESOURCE_FLAG_NONE, L"UniteFilterSrc");
    ensureGpuBuffer(filterABuf_,   capCells * 4ull, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"UniteFilterA");
    ensureGpuBuffer(filterBBuf_,   capCells * 4ull, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"UniteFilterB");
    ensureGpuBuffer(filterCBuf_,   capCells * 4ull, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"UniteFilterC");
    ensureGpuBuffer(filterOutBuf_, outCells * 2ull, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"UniteFilterOut");
    ensureUploadBuffer(uploadBuf_, capCells * 2ull, L"UniteFilterUpload");
    ensureReadbackBuffer(readbackBuf_, outCells * 2ull, L"UniteFilterReadback");

    UniteFilterSettingsGpu settings{};
    std::vector<f64> wAcc(static_cast<size_t>(r) + 2u, 0.0);
    f64 wSum = 0.0;
    for (int j = 0; j < 48; ++j) {
        const f64 t  = static_cast<f64>(2 * j + 1) / 48.0 - 1.0;
        const f64 at = std::abs(t * support);
        const int a  = static_cast<int>(std::floor(at));
        const f64 d  = at - static_cast<f64>(a);
        const f64 w  = 1.0 - t * t;
        wSum += w;
        wAcc[static_cast<size_t>(a)] += w * (1.0 - d);
        if (d != 0.0) wAcc[static_cast<size_t>(a + 1)] += w * d;
    }
    for (int k = 0; k <= r && k < 20; ++k) {
        settings.weights[k] = static_cast<f32>(wAcc[static_cast<size_t>(k)] / (wSum * (k ? 2.0 : 1.0)));
    }
    settings.support[0] = static_cast<f32>(support);
    settings.support[1] = static_cast<f32>(r + 2);
    settings.support[2] = static_cast<f32>(step);
    settings.support[3] = static_cast<f32>(r);

    std::vector<int16_t> tileSrc;
    u64 dispatches = 0u;

    for (int tz = 0; tz < working[2]; tz += kWidth) {
        for (int ty = 0; ty < working[1]; ty += kWidth) {
            for (int tx = 0; tx < working[0]; tx += kWidth) {
                const int sz[3] = {
                    std::min(kWidth, 8 * ((working[0] - tx + 7) / 8)),
                    std::min(kWidth, 8 * ((working[1] - ty + 7) / 8)),
                    std::min(kWidth, 8 * ((working[2] - tz + 7) / 8)),
                };
                const int sh[3] = {sz[0] + 2 * pad, sz[1] + 2 * pad, sz[2] + 2 * pad};
                const u32 nPad  = static_cast<u32>(sh[0]) * static_cast<u32>(sh[1]) * static_cast<u32>(sh[2]);
                const u32 nOut  = static_cast<u32>(sz[0]) * static_cast<u32>(sz[1]) * static_cast<u32>(sz[2]);
                tileSrc.resize(nPad);
                if (!unite_kernel::filter_tile(volume, tx, ty, tz, sz[0], sz[1], sz[2], pad, tileSrc.data())) {
                    continue;
                }

                const u64 srcBytes = static_cast<u64>(nPad) * 2ull;
                const u64 outBytes = static_cast<u64>(nOut) * 2ull;
                std::memcpy(uploadBuf_.mapped, tileSrc.data(), static_cast<size_t>(srcBytes));

                settings.dims[0]   = static_cast<u32>(sh[0]);
                settings.dims[1]   = static_cast<u32>(sh[1]);
                settings.dims[2]   = static_cast<u32>(sh[2]);
                settings.dims[3]   = nPad;
                settings.output[0] = static_cast<u32>(sz[0]);
                settings.output[1] = static_cast<u32>(sz[1]);
                settings.output[2] = static_cast<u32>(sz[2]);
                settings.output[3] = static_cast<u32>(pad);

                resetPerSubmissionState();
                DX_CHECK(computeAlloc_->Reset());
                DX_CHECK(computeCmd_->Reset(computeAlloc_.Get(), nullptr));
                ID3D12DescriptorHeap* heaps[] = {gpuHeap_.Get()};
                computeCmd_->SetDescriptorHeaps(1u, heaps);
                computeCmd_->SetComputeRootSignature(rootSig_.Get());

                const D3D12_GPU_VIRTUAL_ADDRESS cbvAddr = writeCbv(&settings, sizeof(settings));
                computeCmd_->SetComputeRootConstantBufferView(0u, cbvAddr);

                // Upload padded source tile
                {
                    D3D12_BUFFER_BARRIER pre[5]{
                        commonToCopyDst(filterSrcBuf_.resource.Get()),
                        commonToUav(filterABuf_.resource.Get()),
                        commonToUav(filterBBuf_.resource.Get()),
                        commonToUav(filterCBuf_.resource.Get()),
                        commonToUav(filterOutBuf_.resource.Get()),
                    };
                    gpu::Dx12Context::emitBarriers(computeCmd_.Get(), pre, {});
                    computeCmd_->CopyBufferRegion(filterSrcBuf_.resource.Get(), 0, uploadBuf_.resource.Get(), 0, srcBytes);
                    auto post = copyToSrv(filterSrcBuf_.resource.Get());
                    gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&post, 1}, {});
                }

                auto bindPing = [&](int g) {
                    const std::array<BufView, 3> srvs = {{{filterSrcBuf_.resource.Get(), (nPad + 1u) / 2u, 4u}, {}, {}}};
                    ID3D12Resource* f0 = (g == 0) ? filterABuf_.resource.Get() : filterBBuf_.resource.Get();
                    ID3D12Resource* f1 = (g == 0) ? filterBBuf_.resource.Get() : filterABuf_.resource.Get();
                    const std::array<BufView, 7> uavs = {{
                        {f0, nPad, 4u},
                        {f1, nPad, 4u},
                        {filterCBuf_.resource.Get(), nPad, 4u},
                        {filterOutBuf_.resource.Get(), (nOut + 1u) / 2u, 4u},
                        {}, {}, {},
                    }};
                    bindDescriptorTables(computeCmd_.Get(), srvs, uavs);
                };

                // seed (group 0)
                bindPing(0);
                computeCmd_->SetPipelineState(psos_[kPsoSeed].Get());
                dispatch2D(computeCmd_.Get(), nPad);
                ++dispatches;
                {
                    auto b = uavToUav(filterABuf_.resource.Get());
                    gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&b, 1}, {});
                }

                // extend x iterations (ping-pong)
                computeCmd_->SetPipelineState(psos_[kPsoExtend].Get());
                for (int k = 0; k < iterations; ++k) {
                    bindPing(k & 1);
                    dispatch2D(computeCmd_.Get(), nPad);
                    ++dispatches;
                    ID3D12Resource* dstRes = ((k & 1) == 0) ? filterBBuf_.resource.Get() : filterABuf_.resource.Get();
                    auto b = uavToUav(dstRes);
                    gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&b, 1}, {});
                }

                // blurX -> blurY -> blurZ
                const int group = iterations & 1;
                bindPing(group);
                ID3D12Resource* blurXDst = (group == 0) ? filterBBuf_.resource.Get() : filterABuf_.resource.Get();

                computeCmd_->SetPipelineState(psos_[kPsoBlurX].Get());
                dispatch2D(computeCmd_.Get(), nPad);
                ++dispatches;
                {
                    auto b = uavToUav(blurXDst);
                    gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&b, 1}, {});
                }

                computeCmd_->SetPipelineState(psos_[kPsoBlurY].Get());
                dispatch2D(computeCmd_.Get(), nPad);
                ++dispatches;
                {
                    auto b = uavToUav(filterCBuf_.resource.Get());
                    gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&b, 1}, {});
                }

                computeCmd_->SetPipelineState(psos_[kPsoBlurZ].Get());
                dispatch2D(computeCmd_.Get(), nOut / 2u);
                ++dispatches;

                // Readback filtered tile
                {
                    auto bPre = uavToCopySrc(filterOutBuf_.resource.Get());
                    gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bPre, 1}, {});
                    computeCmd_->CopyBufferRegion(readbackBuf_.resource.Get(), 0, filterOutBuf_.resource.Get(), 0, outBytes);
                    auto bPost = gpu::Dx12Context::makeBufferBarrier(filterOutBuf_.resource.Get(),
                        D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_ALL,
                        D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_COMMON);
                    gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bPost, 1}, {});
                }

                submitAndWait();
                const auto* filteredPtr = static_cast<const int16_t*>(readbackBuf_.mapped);
                unite_kernel::accept_filter_tile(volume, tx, ty, tz, sz[0], sz[1], sz[2], filteredPtr);
            }
        }
    }

    if (step <= 1) {
        unite_kernel::finish_filter(volume);
        lastDispatchCount_ += dispatches;
        return true;
    }

    // Coarse-to-fine detail restoration (frame_unite_restore.slang)
    int workingDims[3] = {};
    unite_kernel::volume_begin_restore(volume, workingDims);
    const int32_t* basePacked   = unite_kernel::volume_restore_base_packed(volume);
    const u32      baseLen      = unite_kernel::volume_restore_base_len(volume);
    const int32_t* smoothPacked = unite_kernel::volume_restore_smooth_packed(volume);
    const u32      smoothLen    = unite_kernel::volume_restore_smooth_len(volume);

    constexpr int kRWidth = 128;
    const int rLimit[3] = {
        std::min(kRWidth, 8 * ((dims[0] + 7) / 8)),
        std::min(kRWidth, 8 * ((dims[1] + 7) / 8)),
        std::min(kRWidth, 8 * ((dims[2] + 7) / 8)),
    };
    const u64 rOutMax = static_cast<u64>(rLimit[0]) * static_cast<u64>(rLimit[1]) * static_cast<u64>(rLimit[2]);
    const u64 baseBytes   = static_cast<u64>(baseLen) * 4ull;
    const u64 smoothBytes = static_cast<u64>(smoothLen) * 4ull;

    ensureGpuBuffer(restoreRawBuf_,    rOutMax * 2ull, D3D12_RESOURCE_FLAG_NONE, L"UniteRestoreRaw");
    ensureGpuBuffer(restoreBaseBuf_,   baseBytes,      D3D12_RESOURCE_FLAG_NONE, L"UniteRestoreBase");
    ensureGpuBuffer(restoreSmoothBuf_, smoothBytes,    D3D12_RESOURCE_FLAG_NONE, L"UniteRestoreSmooth");
    ensureGpuBuffer(restoreOutBuf_,    rOutMax * 2ull, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"UniteRestoreOut");
    ensureUploadBuffer(uploadBuf_, std::max<u64>(rOutMax * 2ull, baseBytes + smoothBytes + 256ull), L"UniteRestoreUpload");
    ensureReadbackBuffer(readbackBuf_, rOutMax * 2ull, L"UniteRestoreReadback");

    // Upload coarse base & smooth packed fields once
    {
        auto* dst = static_cast<u8*>(uploadBuf_.mapped);
        const u64 offSmooth = alignUp(baseBytes, 16ull);
        std::memcpy(dst, basePacked, static_cast<size_t>(baseBytes));
        std::memcpy(dst + offSmooth, smoothPacked, static_cast<size_t>(smoothBytes));
        DX_CHECK(computeAlloc_->Reset());
        DX_CHECK(computeCmd_->Reset(computeAlloc_.Get(), nullptr));
        D3D12_BUFFER_BARRIER pre[2]{commonToCopyDst(restoreBaseBuf_.resource.Get()), commonToCopyDst(restoreSmoothBuf_.resource.Get())};
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), pre, {});
        computeCmd_->CopyBufferRegion(restoreBaseBuf_.resource.Get(), 0, uploadBuf_.resource.Get(), 0, baseBytes);
        computeCmd_->CopyBufferRegion(restoreSmoothBuf_.resource.Get(), 0, uploadBuf_.resource.Get(), offSmooth, smoothBytes);
        D3D12_BUFFER_BARRIER post[2]{copyToSrv(restoreBaseBuf_.resource.Get()), copyToSrv(restoreSmoothBuf_.resource.Get())};
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), post, {});
        submitAndWait();
    }

    std::vector<int16_t> rawTile;
    for (int tz = 0; tz < dims[2]; tz += kRWidth) {
        for (int ty = 0; ty < dims[1]; ty += kRWidth) {
            for (int tx = 0; tx < dims[0]; tx += kRWidth) {
                const int sz[3] = {
                    std::min(kRWidth, 8 * ((dims[0] - tx + 7) / 8)),
                    std::min(kRWidth, 8 * ((dims[1] - ty + 7) / 8)),
                    std::min(kRWidth, 8 * ((dims[2] - tz + 7) / 8)),
                };
                const u32 total = static_cast<u32>(sz[0]) * static_cast<u32>(sz[1]) * static_cast<u32>(sz[2]);
                rawTile.resize(total);
                if (!unite_kernel::volume_restore_tile(volume, tx, ty, tz, sz[0], sz[1], sz[2], rawTile.data())) {
                    continue;
                }
                const u64 tileBytes = static_cast<u64>(total) * 2ull;
                std::memcpy(uploadBuf_.mapped, rawTile.data(), static_cast<size_t>(tileBytes));

                UniteRestoreParamsGpu rp{};
                rp.tileOrigin[0] = static_cast<u32>(tx);
                rp.tileOrigin[1] = static_cast<u32>(ty);
                rp.tileOrigin[2] = static_cast<u32>(tz);
                rp.tileOrigin[3] = static_cast<u32>(step);
                rp.tileSize[0]   = static_cast<u32>(sz[0]);
                rp.tileSize[1]   = static_cast<u32>(sz[1]);
                rp.tileSize[2]   = static_cast<u32>(sz[2]);
                rp.tileSize[3]   = total;
                rp.coarseDims[0] = static_cast<u32>(workingDims[0]);
                rp.coarseDims[1] = static_cast<u32>(workingDims[1]);
                rp.coarseDims[2] = static_cast<u32>(workingDims[2]);
                rp.coarseDims[3] = 0u;
                rp.invStep[0]    = 1.0f / static_cast<f32>(step);

                resetPerSubmissionState();
                DX_CHECK(computeAlloc_->Reset());
                DX_CHECK(computeCmd_->Reset(computeAlloc_.Get(), nullptr));
                ID3D12DescriptorHeap* heaps[] = {gpuHeap_.Get()};
                computeCmd_->SetDescriptorHeaps(1u, heaps);
                computeCmd_->SetComputeRootSignature(rootSig_.Get());

                D3D12_BUFFER_BARRIER pre[2]{commonToCopyDst(restoreRawBuf_.resource.Get()), commonToUav(restoreOutBuf_.resource.Get())};
                gpu::Dx12Context::emitBarriers(computeCmd_.Get(), pre, {});
                computeCmd_->CopyBufferRegion(restoreRawBuf_.resource.Get(), 0, uploadBuf_.resource.Get(), 0, tileBytes);
                auto bRaw = copyToSrv(restoreRawBuf_.resource.Get());
                gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bRaw, 1}, {});

                const std::array<BufView, 3> srvs = {{
                    {restoreRawBuf_.resource.Get(),    total / 2u, 4u},
                    {restoreBaseBuf_.resource.Get(),   baseLen,    4u},
                    {restoreSmoothBuf_.resource.Get(), smoothLen,  4u},
                }};
                const std::array<BufView, 7> uavs = {{
                    {restoreOutBuf_.resource.Get(), total / 2u, 4u},
                    {}, {}, {}, {}, {}, {},
                }};
                bindDescriptorTables(computeCmd_.Get(), srvs, uavs);
                computeCmd_->SetComputeRootConstantBufferView(0u, writeCbv(&rp, sizeof(rp)));
                computeCmd_->SetPipelineState(psos_[kPsoRestore].Get());
                dispatch2D(computeCmd_.Get(), total / 2u);
                ++dispatches;

                auto bPre = uavToCopySrc(restoreOutBuf_.resource.Get());
                gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bPre, 1}, {});
                computeCmd_->CopyBufferRegion(readbackBuf_.resource.Get(), 0, restoreOutBuf_.resource.Get(), 0, tileBytes);
                auto bPost = gpu::Dx12Context::makeBufferBarrier(restoreOutBuf_.resource.Get(),
                    D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_ALL,
                    D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_COMMON);
                gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bPost, 1}, {});

                submitAndWait();
                unite_kernel::accept_filter_tile(volume, tx, ty, tz, sz[0], sz[1], sz[2], static_cast<const int16_t*>(readbackBuf_.mapped));
            }
        }
    }

    unite_kernel::volume_finish_restore(volume);
    lastDispatchCount_ += dispatches;
    return true;
}

// =============================================================================
// Stage 4a: Chunked GPU 27-Active-Set Clamped 3x3 Jacobi SVD QEF Solver
// =============================================================================
bool Dx12UniteEvaluator::solveQefBatch(const f32* qefData,
                                       const u32* qefMeta,
                                       u32 count,
                                       f32* outSolved) {
    if (!ctx_) return false;
    if (count == 0u) return true;
    if (!qefData || !qefMeta || !outSolved) return false;
    std::lock_guard<std::mutex> lock(evalMutex_);
    compileDeferredPso(kPsoSolveQef);

    constexpr u32 kMaxChunk = 96u * 1024u * 1024u / 64u;
    const u32 allocCount = std::min(count, kMaxChunk);
    const u64 maxDataB = static_cast<u64>(allocCount) * 64ull;
    const u64 maxMetaB = static_cast<u64>(allocCount) * 16ull;
    const u64 maxOutB  = static_cast<u64>(allocCount) * 32ull;

    ensureGpuBuffer(qefDataBuf_, maxDataB, D3D12_RESOURCE_FLAG_NONE, L"UniteQefData");
    ensureGpuBuffer(qefMetaBuf_, maxMetaB, D3D12_RESOURCE_FLAG_NONE, L"UniteQefMeta");
    ensureGpuBuffer(qefOutBuf_,  maxOutB,  D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"UniteQefOut");
    ensureUploadBuffer(uploadBuf_, alignUp(maxDataB, 16ull) + maxMetaB, L"UniteQefUpload");
    ensureReadbackBuffer(readbackBuf_, maxOutB, L"UniteQefReadback");

    u64 dispatches = 0u;
    for (u32 offset = 0u; offset < count; offset += allocCount) {
        const u32 n = std::min(allocCount, count - offset);
        const u64 dataB = static_cast<u64>(n) * 64ull;
        const u64 metaB = static_cast<u64>(n) * 16ull;
        const u64 outB  = static_cast<u64>(n) * 32ull;
        const u64 offMeta = alignUp(dataB, 16ull);

        auto* dst = static_cast<u8*>(uploadBuf_.mapped);
        std::memcpy(dst,           qefData + static_cast<size_t>(offset) * 16u, static_cast<size_t>(dataB));
        std::memcpy(dst + offMeta, qefMeta + static_cast<size_t>(offset) * 4u,  static_cast<size_t>(metaB));

        resetPerSubmissionState();
        DX_CHECK(computeAlloc_->Reset());
        DX_CHECK(computeCmd_->Reset(computeAlloc_.Get(), nullptr));
        ID3D12DescriptorHeap* heaps[] = {gpuHeap_.Get()};
        computeCmd_->SetDescriptorHeaps(1u, heaps);
        computeCmd_->SetComputeRootSignature(rootSig_.Get());

        D3D12_BUFFER_BARRIER pre[3]{
            commonToCopyDst(qefDataBuf_.resource.Get()),
            commonToCopyDst(qefMetaBuf_.resource.Get()),
            commonToUav(qefOutBuf_.resource.Get()),
        };
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), pre, {});
        computeCmd_->CopyBufferRegion(qefDataBuf_.resource.Get(), 0, uploadBuf_.resource.Get(), 0, dataB);
        computeCmd_->CopyBufferRegion(qefMetaBuf_.resource.Get(), 0, uploadBuf_.resource.Get(), offMeta, metaB);
        D3D12_BUFFER_BARRIER post[2]{copyToSrv(qefDataBuf_.resource.Get()), copyToSrv(qefMetaBuf_.resource.Get())};
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), post, {});

        const std::array<BufView, 3> srvs = {{
            {qefDataBuf_.resource.Get(), n * 16u, 4u},
            {qefMetaBuf_.resource.Get(), n * 4u,  4u},
            {},
        }};
        const std::array<BufView, 7> uavs = {{
            {qefOutBuf_.resource.Get(), n * 8u, 4u},
            {}, {}, {}, {}, {}, {},
        }};
        bindDescriptorTables(computeCmd_.Get(), srvs, uavs);

        UniteQefParamsGpu qp{n, 0u, 0u, 0u};
        computeCmd_->SetComputeRootConstantBufferView(0u, writeCbv(&qp, sizeof(qp)));
        computeCmd_->SetPipelineState(psos_[kPsoSolveQef].Get());
        dispatch2D(computeCmd_.Get(), n);
        ++dispatches;

        auto bPre = uavToCopySrc(qefOutBuf_.resource.Get());
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bPre, 1}, {});
        computeCmd_->CopyBufferRegion(readbackBuf_.resource.Get(), 0, qefOutBuf_.resource.Get(), 0, outB);
        auto bPost = gpu::Dx12Context::makeBufferBarrier(qefOutBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_ALL,
            D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_COMMON);
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bPost, 1}, {});

        submitAndWait();
        std::memcpy(outSolved + static_cast<size_t>(offset) * 8u, readbackBuf_.mapped, static_cast<size_t>(outB));
    }

    lastDispatchCount_ += dispatches;
    return true;
}

// =============================================================================
// Stage 5: 6-Pass Backtracking SDF Relaxation with Rollback
// =============================================================================
bool Dx12UniteEvaluator::relaxMesh(std::vector<f32>& positions,
                                   std::span<const u32> indices,
                                   const u8* vertexClass,
                                   const u8* vertexLocks,
                                   const i32* packedField,
                                   u32 packedFieldLen,
                                   const int dims[3],
                                   const f32 origin[3],
                                   f32 pitch,
                                   const cad::UniteRelaxOptions& opts) {
    if (!ctx_ || !packedField || packedFieldLen == 0u || opts.iterations == 0u) return false;
    const u32 nv = static_cast<u32>(positions.size() / 3u);
    const u32 nt = static_cast<u32>(indices.size() / 3u);
    if (nv == 0u || nt == 0u) return true;

    std::lock_guard<std::mutex> lock(evalMutex_);
    for (u32 i = kPsoRelaxInit; i <= kPsoRelaxValTris; ++i) compileDeferredPso(i);

    // Build CSR adjacency buffer matching FrameUnite.buildAdjacencyCSR exactly:
    //   [0..nv] offsets, [nv+1..3*nv] constraintNeighbors (0xffffffff), [3*nv+1..] unique neighbors
    std::vector<u32> rawOffsets(static_cast<size_t>(nv) + 1u, 0u);
    for (u32 idx : indices) {
        if (idx >= nv) return false;
        rawOffsets[static_cast<size_t>(idx) + 1u] += 2u;
    }
    for (u32 v = 0u; v < nv; ++v) rawOffsets[v + 1u] += rawOffsets[v];
    std::vector<u32> rawNeighbors(rawOffsets[nv]);
    std::vector<u32> cursor = rawOffsets;
    for (u32 t = 0u; t < nt; ++t) {
        const u32 tri[3] = {indices[3u * t], indices[3u * t + 1u], indices[3u * t + 2u]};
        for (u32 k = 0u; k < 3u; ++k) {
            const u32 v = tri[k];
            rawNeighbors[cursor[v]++] = tri[(k + 1u) % 3u];
            rawNeighbors[cursor[v]++] = tri[(k + 2u) % 3u];
        }
    }
    u64 totalUnique = 0u;
    for (u32 v = 0u; v < nv; ++v) {
        const u32 beg = rawOffsets[v], end = rawOffsets[v + 1u];
        std::sort(rawNeighbors.begin() + beg, rawNeighbors.begin() + end);
        u32 prev = kInvalidU32;
        for (u32 i = beg; i < end; ++i) {
            if (rawNeighbors[i] != v && rawNeighbors[i] != prev) { ++totalUnique; prev = rawNeighbors[i]; }
        }
    }
    const u32 baseOffset = 3u * nv + 1u;
    std::vector<u32> adjBuf(static_cast<size_t>(baseOffset) + static_cast<size_t>(totalUnique), 0xFFFFFFFFu);
    u32 writePos = baseOffset;
    for (u32 v = 0u; v < nv; ++v) {
        adjBuf[v] = writePos;
        u32 prev = kInvalidU32;
        for (u32 i = rawOffsets[v]; i < rawOffsets[v + 1u]; ++i) {
            const u32 val = rawNeighbors[i];
            if (val != v && val != prev) { adjBuf[writePos++] = val; prev = val; }
        }
    }
    adjBuf[nv] = writePos;

    std::vector<u32> vertexState(nv);
    std::vector<f32> refInit(static_cast<size_t>(nv) * 4u, 0.0f);
    for (u32 v = 0u; v < nv; ++v) {
        u32 cls = vertexClass ? static_cast<u32>(vertexClass[v]) : 2u;
        if (vertexLocks && vertexLocks[v]) cls = 0u;
        vertexState[v] = cls & 3u;
        refInit[static_cast<size_t>(v) * 4u + 3u] = 1.0e38f;
    }

    const u64 posBytes    = static_cast<u64>(nv) * 12ull;
    const u64 normBytes   = static_cast<u64>(nv) * 16ull;
    const u64 stateBytes  = static_cast<u64>(nv) * 4ull;
    const u64 adjBytes    = static_cast<u64>(adjBuf.size()) * 4ull;
    const u64 idxBytes    = static_cast<u64>(indices.size()) * 4ull;
    const u64 fieldBytes  = static_cast<u64>(packedFieldLen) * 4ull;
    constexpr u64 kStatusBytes = 40ull;

    ensureGpuBuffer(relaxPosABuf_,    posBytes,     D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"UniteRelaxPosA");
    ensureGpuBuffer(relaxPosBBuf_,    posBytes,     D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"UniteRelaxPosB");
    ensureGpuBuffer(relaxPropBuf_,    posBytes,     D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"UniteRelaxProposal");
    ensureGpuBuffer(relaxRefNormBuf_, normBytes,    D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"UniteRelaxRefNorm");
    ensureGpuBuffer(relaxNormBuf_,    normBytes,    D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"UniteRelaxNorm");
    ensureGpuBuffer(relaxStateBuf_,   stateBytes,   D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"UniteRelaxState");
    ensureGpuBuffer(relaxAdjBuf_,     adjBytes,     D3D12_RESOURCE_FLAG_NONE, L"UniteRelaxAdj");
    ensureGpuBuffer(relaxIdxBuf_,     idxBytes,     D3D12_RESOURCE_FLAG_NONE, L"UniteRelaxIdx");
    ensureGpuBuffer(relaxFieldBuf_,   fieldBytes,   D3D12_RESOURCE_FLAG_NONE, L"UniteRelaxField");
    ensureGpuBuffer(relaxStatusBuf_,  256ull,       D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"UniteRelaxStatus");

    const u64 offZero   = 0ull;
    const u64 offPos    = 64ull;
    const u64 offRef    = alignUp(offPos + posBytes, 16ull);
    const u64 offState  = alignUp(offRef + normBytes, 16ull);
    const u64 offAdj    = alignUp(offState + stateBytes, 16ull);
    const u64 offIdx    = alignUp(offAdj + adjBytes, 16ull);
    const u64 offField  = alignUp(offIdx + idxBytes, 16ull);
    const u64 totalUp   = offField + fieldBytes;
    ensureUploadBuffer(uploadBuf_, totalUp, L"UniteRelaxUpload");
    ensureReadbackBuffer(readbackBuf_, posBytes, L"UniteRelaxPosReadback");
    ensureReadbackBuffer(smallReadbackBuf_, 256ull, L"UniteRelaxStatusReadback");

    auto* up = static_cast<u8*>(uploadBuf_.mapped);
    std::memset(up + offZero, 0, 40);
    std::memcpy(up + offPos,   positions.data(),   static_cast<size_t>(posBytes));
    std::memcpy(up + offRef,   refInit.data(),     static_cast<size_t>(normBytes));
    std::memcpy(up + offState, vertexState.data(), static_cast<size_t>(stateBytes));
    std::memcpy(up + offAdj,   adjBuf.data(),      static_cast<size_t>(adjBytes));
    std::memcpy(up + offIdx,   indices.data(),     static_cast<size_t>(idxBytes));
    std::memcpy(up + offField, packedField,        static_cast<size_t>(fieldBytes));

    UniteRelaxParamsGpu rp{};
    rp.counts[0]    = nv;
    rp.counts[1]    = nt;
    rp.counts[2]    = 0u; // fieldMode = packed grid
    rp.counts[3]    = 0u; // curveMode = none
    rp.dims[0]      = static_cast<u32>(dims[0]);
    rp.dims[1]      = static_cast<u32>(dims[1]);
    rp.dims[2]      = static_cast<u32>(dims[2]);
    rp.dims[3]      = 0u;
    rp.origin[0]    = origin[0];
    rp.origin[1]    = origin[1];
    rp.origin[2]    = origin[2];
    rp.origin[3]    = 1.0f / pitch;
    rp.fieldInfo[0] = pitch;
    rp.relaxA[0]    = opts.damping;
    rp.relaxA[1]    = opts.normalAgreement;
    rp.relaxA[2]    = 0.5f; // curvatureWeight
    rp.relaxA[3]    = opts.epsilonMm;
    rp.relaxB[0]    = opts.projTolMm;
    rp.relaxB[1]    = opts.minAreaRatio;
    rp.relaxB[2]    = opts.maxStepMm;
    rp.relaxB[3]    = 1.0f; // scale
    rp.relaxC[0]    = opts.projIters;
    rp.relaxC[1]    = 1u; // retainFailedProposals = true (matches FrameUnite.run!)
    rp.relaxC[2]    = 0u;
    rp.relaxC[3]    = 0u;

    auto bindRelax = [&](u32 ping) {
        ID3D12Resource* pA = (ping == 0u) ? relaxPosABuf_.resource.Get() : relaxPosBBuf_.resource.Get();
        ID3D12Resource* pB = (ping == 0u) ? relaxPosBBuf_.resource.Get() : relaxPosABuf_.resource.Get();
        const std::array<BufView, 3> srvs = {{
            {relaxAdjBuf_.resource.Get(),   static_cast<u32>(adjBuf.size()), 4u},
            {relaxIdxBuf_.resource.Get(),   nt * 3u,                         4u},
            {relaxFieldBuf_.resource.Get(), packedFieldLen,                  4u},
        }};
        const std::array<BufView, 7> uavs = {{
            {pA,                             nv * 3u, 4u},
            {pB,                             nv * 3u, 4u},
            {relaxPropBuf_.resource.Get(),   nv * 3u, 4u},
            {relaxRefNormBuf_.resource.Get(),nv,     16u},
            {relaxNormBuf_.resource.Get(),   nv,     16u},
            {relaxStateBuf_.resource.Get(),  nv,      4u},
            {relaxStatusBuf_.resource.Get(), 10u,     4u},
        }};
        bindDescriptorTables(computeCmd_.Get(), srvs, uavs);
    };

    u64 dispatches = 0u;

    // Upload inputs + run relaxInit
    {
        resetPerSubmissionState();
        DX_CHECK(computeAlloc_->Reset());
        DX_CHECK(computeCmd_->Reset(computeAlloc_.Get(), nullptr));
        ID3D12DescriptorHeap* heaps[] = {gpuHeap_.Get()};
        computeCmd_->SetDescriptorHeaps(1u, heaps);
        computeCmd_->SetComputeRootSignature(rootSig_.Get());

        D3D12_BUFFER_BARRIER pre[10]{
            commonToCopyDst(relaxPosABuf_.resource.Get()),
            commonToUav(relaxPosBBuf_.resource.Get()),
            commonToUav(relaxPropBuf_.resource.Get()),
            commonToCopyDst(relaxRefNormBuf_.resource.Get()),
            commonToUav(relaxNormBuf_.resource.Get()),
            commonToCopyDst(relaxStateBuf_.resource.Get()),
            commonToCopyDst(relaxAdjBuf_.resource.Get()),
            commonToCopyDst(relaxIdxBuf_.resource.Get()),
            commonToCopyDst(relaxFieldBuf_.resource.Get()),
            commonToCopyDst(relaxStatusBuf_.resource.Get()),
        };
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), pre, {});
        computeCmd_->CopyBufferRegion(relaxPosABuf_.resource.Get(),    0, uploadBuf_.resource.Get(), offPos,   posBytes);
        computeCmd_->CopyBufferRegion(relaxRefNormBuf_.resource.Get(), 0, uploadBuf_.resource.Get(), offRef,   normBytes);
        computeCmd_->CopyBufferRegion(relaxStateBuf_.resource.Get(),   0, uploadBuf_.resource.Get(), offState, stateBytes);
        computeCmd_->CopyBufferRegion(relaxAdjBuf_.resource.Get(),     0, uploadBuf_.resource.Get(), offAdj,   adjBytes);
        computeCmd_->CopyBufferRegion(relaxIdxBuf_.resource.Get(),     0, uploadBuf_.resource.Get(), offIdx,   idxBytes);
        computeCmd_->CopyBufferRegion(relaxFieldBuf_.resource.Get(),   0, uploadBuf_.resource.Get(), offField, fieldBytes);
        computeCmd_->CopyBufferRegion(relaxStatusBuf_.resource.Get(),  0, uploadBuf_.resource.Get(), offZero,  kStatusBytes);

        D3D12_BUFFER_BARRIER post[7]{
            copyToUav(relaxPosABuf_.resource.Get()),
            copyToUav(relaxRefNormBuf_.resource.Get()),
            copyToUav(relaxStateBuf_.resource.Get()),
            copyToSrv(relaxAdjBuf_.resource.Get()),
            copyToSrv(relaxIdxBuf_.resource.Get()),
            copyToSrv(relaxFieldBuf_.resource.Get()),
            copyToUav(relaxStatusBuf_.resource.Get()),
        };
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), post, {});

        bindRelax(0u);
        computeCmd_->SetComputeRootConstantBufferView(0u, writeCbv(&rp, sizeof(rp)));
        computeCmd_->SetPipelineState(psos_[kPsoRelaxInit].Get());
        dispatch2D(computeCmd_.Get(), nv);
        ++dispatches;

        auto bRef = uavToUav(relaxRefNormBuf_.resource.Get());
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bRef, 1}, {});
        submitAndWait();
    }

    u32 ping = 0u;
    u32 acceptedIterations = 0u;
    u32 lastFail = 0u;

    for (u32 it = 0u; it < opts.iterations; ++it) {
        rp.relaxC[2] = it;

        // relaxPrepare + relaxPropose
        {
            resetPerSubmissionState();
            DX_CHECK(computeAlloc_->Reset());
            DX_CHECK(computeCmd_->Reset(computeAlloc_.Get(), nullptr));
            ID3D12DescriptorHeap* heaps[] = {gpuHeap_.Get()};
            computeCmd_->SetDescriptorHeaps(1u, heaps);
            computeCmd_->SetComputeRootSignature(rootSig_.Get());

            auto bStPre = commonToCopyDst(relaxStatusBuf_.resource.Get());
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bStPre, 1}, {});
            computeCmd_->CopyBufferRegion(relaxStatusBuf_.resource.Get(), 8, uploadBuf_.resource.Get(), offZero, 12);
            auto bStPost = copyToUav(relaxStatusBuf_.resource.Get());
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bStPost, 1}, {});

            bindRelax(ping);
            computeCmd_->SetComputeRootConstantBufferView(0u, writeCbv(&rp, sizeof(rp)));

            computeCmd_->SetPipelineState(psos_[kPsoRelaxPrepare].Get());
            dispatch2D(computeCmd_.Get(), nv);
            ++dispatches;
            D3D12_BUFFER_BARRIER bPrep[3]{
                uavToUav(relaxNormBuf_.resource.Get()),
                uavToUav(relaxStateBuf_.resource.Get()),
                uavToUav(relaxStatusBuf_.resource.Get()),
            };
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), bPrep, {});

            computeCmd_->SetPipelineState(psos_[kPsoRelaxPropose].Get());
            dispatch2D(computeCmd_.Get(), nv);
            ++dispatches;
            auto bProp = uavToUav(relaxPropBuf_.resource.Get());
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bProp, 1}, {});
            submitAndWait();
        }

        f32 scale = 1.0f;
        bool accepted = false;
        for (u32 att = 0u; att < opts.maxBacktracks; ++att) {
            rp.relaxC[3] = att;
            rp.relaxB[3] = scale;

            resetPerSubmissionState();
            DX_CHECK(computeAlloc_->Reset());
            DX_CHECK(computeCmd_->Reset(computeAlloc_.Get(), nullptr));
            ID3D12DescriptorHeap* heaps[] = {gpuHeap_.Get()};
            computeCmd_->SetDescriptorHeaps(1u, heaps);
            computeCmd_->SetComputeRootSignature(rootSig_.Get());

            auto bStPre = commonToCopyDst(relaxStatusBuf_.resource.Get());
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bStPre, 1}, {});
            computeCmd_->CopyBufferRegion(relaxStatusBuf_.resource.Get(), 0,  uploadBuf_.resource.Get(), offZero, 4);
            computeCmd_->CopyBufferRegion(relaxStatusBuf_.resource.Get(), 20, uploadBuf_.resource.Get(), offZero, 12);
            auto bStPost = copyToUav(relaxStatusBuf_.resource.Get());
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bStPost, 1}, {});

            bindRelax(ping);
            computeCmd_->SetComputeRootConstantBufferView(0u, writeCbv(&rp, sizeof(rp)));

            ID3D12Resource* posBRes = (ping == 0u) ? relaxPosBBuf_.resource.Get() : relaxPosABuf_.resource.Get();
            computeCmd_->SetPipelineState(psos_[kPsoRelaxProject].Get());
            dispatch2D(computeCmd_.Get(), nv);
            ++dispatches;
            D3D12_BUFFER_BARRIER bProj[2]{uavToUav(posBRes), uavToUav(relaxStatusBuf_.resource.Get())};
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), bProj, {});

            computeCmd_->SetPipelineState(psos_[kPsoRelaxValVerts].Get());
            dispatch2D(computeCmd_.Get(), nv);
            ++dispatches;
            D3D12_BUFFER_BARRIER bValV[2]{uavToUav(relaxStateBuf_.resource.Get()), uavToUav(relaxStatusBuf_.resource.Get())};
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), bValV, {});

            computeCmd_->SetPipelineState(psos_[kPsoRelaxValTris].Get());
            dispatch2D(computeCmd_.Get(), nt);
            ++dispatches;
            auto bRbPre = uavToCopySrc(relaxStatusBuf_.resource.Get());
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bRbPre, 1}, {});
            computeCmd_->CopyBufferRegion(smallReadbackBuf_.resource.Get(), 0, relaxStatusBuf_.resource.Get(), 0, kStatusBytes);
            auto bRbPost = gpu::Dx12Context::makeBufferBarrier(relaxStatusBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_ALL,
                D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_COMMON);
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bRbPost, 1}, {});

            submitAndWait();
            const auto* st = static_cast<const u32*>(smallReadbackBuf_.mapped);
            lastFail = st[0];
            if (lastFail == 0u) {
                accepted = true;
                ping = 1u - ping;
                ++acceptedIterations;
                break;
            }
            scale *= 0.5f;
        }

        if (!accepted) {
            // Re-validate retained state matching FrameUnite.relaxMeshGPU
            resetPerSubmissionState();
            DX_CHECK(computeAlloc_->Reset());
            DX_CHECK(computeCmd_->Reset(computeAlloc_.Get(), nullptr));
            ID3D12DescriptorHeap* heaps[] = {gpuHeap_.Get()};
            computeCmd_->SetDescriptorHeaps(1u, heaps);
            computeCmd_->SetComputeRootSignature(rootSig_.Get());

            ID3D12Resource* posARes = (ping == 0u) ? relaxPosABuf_.resource.Get() : relaxPosBBuf_.resource.Get();
            ID3D12Resource* posBRes = (ping == 0u) ? relaxPosBBuf_.resource.Get() : relaxPosABuf_.resource.Get();
            D3D12_BUFFER_BARRIER pre[3]{
                commonToCopyDst(relaxStatusBuf_.resource.Get()),
                commonToCopySrc(posARes),
                commonToCopyDst(posBRes),
            };
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), pre, {});
            computeCmd_->CopyBufferRegion(relaxStatusBuf_.resource.Get(), 0,  uploadBuf_.resource.Get(), offZero, 4);
            computeCmd_->CopyBufferRegion(relaxStatusBuf_.resource.Get(), 20, uploadBuf_.resource.Get(), offZero, 12);
            computeCmd_->CopyBufferRegion(posBRes, 0, posARes, 0, posBytes);
            D3D12_BUFFER_BARRIER post[3]{
                copyToUav(relaxStatusBuf_.resource.Get()),
                gpu::Dx12Context::makeBufferBarrier(posARes, D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
                copyToUav(posBRes),
            };
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), post, {});

            bindRelax(ping);
            computeCmd_->SetComputeRootConstantBufferView(0u, writeCbv(&rp, sizeof(rp)));
            computeCmd_->SetPipelineState(psos_[kPsoRelaxValVerts].Get());
            dispatch2D(computeCmd_.Get(), nv);
            ++dispatches;
            D3D12_BUFFER_BARRIER bValV[2]{uavToUav(relaxStateBuf_.resource.Get()), uavToUav(relaxStatusBuf_.resource.Get())};
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), bValV, {});

            computeCmd_->SetPipelineState(psos_[kPsoRelaxValTris].Get());
            dispatch2D(computeCmd_.Get(), nt);
            ++dispatches;
            auto bRbPre = uavToCopySrc(relaxStatusBuf_.resource.Get());
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bRbPre, 1}, {});
            computeCmd_->CopyBufferRegion(smallReadbackBuf_.resource.Get(), 0, relaxStatusBuf_.resource.Get(), 0, kStatusBytes);
            auto bRbPost = gpu::Dx12Context::makeBufferBarrier(relaxStatusBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_ALL,
                D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_COMMON);
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bRbPost, 1}, {});

            submitAndWait();
            lastFail = static_cast<const u32*>(smallReadbackBuf_.mapped)[0];
        }
    }

    if (acceptedIterations > 0u && lastFail == 0u) {
        DX_CHECK(computeAlloc_->Reset());
        DX_CHECK(computeCmd_->Reset(computeAlloc_.Get(), nullptr));
        ID3D12Resource* finalPos = (ping == 0u) ? relaxPosABuf_.resource.Get() : relaxPosBBuf_.resource.Get();
        auto bPre = commonToCopySrc(finalPos);
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bPre, 1}, {});
        computeCmd_->CopyBufferRegion(readbackBuf_.resource.Get(), 0, finalPos, 0, posBytes);
        auto bPost = gpu::Dx12Context::makeBufferBarrier(finalPos,
            D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_ALL,
            D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_COMMON);
        gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&bPost, 1}, {});
        submitAndWait();
        std::memcpy(positions.data(), readbackBuf_.mapped, static_cast<size_t>(posBytes));
    }

    lastDispatchCount_ += dispatches;
    return true;
}

} // namespace frame::render
