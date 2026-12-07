#include "render/dxr_accel.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace frame::render {

namespace {

static_assert(sizeof(D3D12_RAYTRACING_INSTANCE_DESC) == 64);

struct TlasBuildPush {
    u32 instancesSrv;
    u32 blasAddrsSrv;
    u32 outDescsUav;
    u32 instanceCount;
    u32 blasCount;
    u32 pad0;
    u32 pad1;
    u32 pad2;
};
static_assert(sizeof(TlasBuildPush) == 32);

} // namespace

bool DxrAccelManager::init(gpu::Dx12Context& ctx, const std::filesystem::path& shaderDir, bool deferPsos) {
    ctx_       = &ctx;
    shaderDir_ = shaderDir;
    psoReady_.store(false, std::memory_order_relaxed);
    supported_ = ctx.caps().raytracing11;
    if (!supported_) {
        std::printf("[DXR] Hardware Raytracing Tier 1.1 not supported on this adapter.\n");
        return false;
    }

    auto* dev = ctx_->device();
    if (!deferPsos) ensurePipelines();

    DX_CHECK(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE, IID_PPV_ARGS(&computeAlloc_)));
    DX_CHECK(dev->CreateCommandList(
        0, D3D12_COMMAND_LIST_TYPE_COMPUTE, computeAlloc_.Get(), nullptr, IID_PPV_ARGS(&computeCmd_)));
    DX_CHECK(computeCmd_->Close());

    DX_CHECK(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&computeFence_)));
    computeEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    FRAME_ASSERT(computeEvent_ != nullptr);
    return true;
}

void DxrAccelManager::ensurePipelines() {
    if (!supported_ || !ctx_) return;
    if (psoReady_.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(psoMutex_);
    if (psoReady_.load(std::memory_order_relaxed) || !ctx_) return;
    auto* dev     = ctx_->device();
    auto* rootSig = ctx_->globalRootSignature();
    auto bytes = gpu::Dx12Context::loadShaderBinary(shaderDir_ / "dxr_tlas_build.dxil");
    D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature = rootSig;
    desc.CS             = {bytes.data(), bytes.size()};
    DX_CHECK(dev->CreateComputePipelineState(&desc, IID_PPV_ARGS(&psoBuildTlasInstances_)));
    psoBuildTlasInstances_->SetName(L"PsoBuildTlasInstances");
    psoReady_.store(true, std::memory_order_release);
}

void DxrAccelManager::waitComputeIdle() {
    if (!ctx_ || !computeFence_) return;
    const u64 val = ++computeFenceVal_;
    DX_CHECK(ctx_->computeQueue()->Signal(computeFence_.Get(), val));
    if (computeFence_->GetCompletedValue() < val) {
        DX_CHECK(computeFence_->SetEventOnCompletion(val, computeEvent_));
        WaitForSingleObject(computeEvent_, INFINITE);
    }
}

void DxrAccelManager::destroyBlasResources() {
    if (!ctx_) return;
    for (auto& e : blasEntries_) ctx_->destroyBuffer(e.buffer);
    blasEntries_.clear();
    ctx_->destroyBuffer(dxrIndicesBuf_);
    ctx_->destroyBuffer(dxrTriMatsBuf_);
    ctx_->destroyBuffer(rtMeshDescsBuf_);
    ctx_->destroyBuffer(blasAddrsBuf_);
    ctx_->destroyBuffer(blasUpdateScratchBuf_);
}

void DxrAccelManager::destroyTlasResources() {
    if (!ctx_) return;
    if (tlasSrvIndex_ != kInvalidU32) {
        ctx_->bindlessHeap().free(tlasSrvIndex_);
        tlasSrvIndex_ = kInvalidU32;
    }
    ctx_->destroyBuffer(tlasInstancesBuf_);
    ctx_->destroyBuffer(tlasScratchBuf_);
    ctx_->destroyBuffer(tlasResultBuf_);
    tlasCapacity_          = 0;
    lastTlasInstanceCount_ = 0;
    tlasValid_             = false;
}

void DxrAccelManager::shutdown() {
    if (!ctx_) return;
    ctx_->waitIdle();
    waitComputeIdle();

    destroyTlasResources();
    destroyBlasResources();

    psoBuildTlasInstances_.Reset();
    psoReady_.store(false, std::memory_order_relaxed);
    shaderDir_.clear();
    computeCmd_.Reset();
    computeAlloc_.Reset();
    computeFence_.Reset();
    if (computeEvent_) {
        CloseHandle(computeEvent_);
        computeEvent_ = nullptr;
    }
    ctx_       = nullptr;
    supported_ = false;
}

bool DxrAccelManager::buildBlasFromMeshes(std::span<const MeshletizedMesh> meshes,
                                          const gpu::GpuBuffer& megaVerticesBuf,
                                          std::span<const u32> meshVertexBases,
                                          std::span<const bool> allowUpdateFlags) {
    if (!ctx_ || !supported_ || !megaVerticesBuf.valid()) return false;
    const f64 t0 = Clock::nowMs();

    ctx_->waitIdle();
    waitComputeIdle();
    destroyBlasResources();
    tlasValid_ = false;

    const u32 meshCount = static_cast<u32>(meshes.size());
    if (meshCount == 0) {
        stats_ = DxrAccelStats{};
        return true;
    }

    // 1. Unpack exact LOD0 meshlets into flat uint32 triangle indices + packed 8-bit K.faces material slots
    std::vector<u32>         allIndices;
    std::vector<u32>         allTriMatsPacked;
    std::vector<DxrMeshDesc> rtDescs(meshCount);

    for (u32 mIdx = 0; mIdx < meshCount; ++mIdx) {
        const MeshletizedMesh& m = meshes[mIdx];
        const u32 lod0Count = m.lod0MeshletCount > 0 ? m.lod0MeshletCount : static_cast<u32>(m.meshlets.size());

        DxrMeshDesc d{};
        d.indexBase  = static_cast<u32>(allIndices.size());
        d.triMatBase = static_cast<u32>(allTriMatsPacked.size());
        d.vertexBase = (mIdx < meshVertexBases.size()) ? meshVertexBases[mIdx] : 0u;

        std::vector<u8> triSlots;
        for (u32 mlIdx = 0; mlIdx < lod0Count; ++mlIdx) {
            const GpuMeshlet& ml = m.meshlets[mlIdx];
            for (u32 t = 0; t < ml.triangleCount; ++t) {
                const u32 packed = m.meshletTriangles[ml.triangleOffset + t];
                const u32 v0 = m.meshletVertices[ml.vertexOffset + (packed & kTriIdxMask)];
                const u32 v1 = m.meshletVertices[ml.vertexOffset + ((packed >> 8u) & kTriIdxMask)];
                const u32 v2 = m.meshletVertices[ml.vertexOffset + ((packed >> 16u) & kTriIdxMask)];
                const u8  ms = static_cast<u8>((packed >> 24u) & 0xFFu);
                allIndices.push_back(v0);
                allIndices.push_back(v1);
                allIndices.push_back(v2);
                triSlots.push_back(ms);
            }
        }
        d.triCount = static_cast<u32>(triSlots.size());

        const u32 packedWords = (d.triCount + 3u) / 4u;
        for (u32 w = 0; w < packedWords; ++w) {
            u32 word = 0u;
            for (u32 k = 0; k < 4u; ++k) {
                const u32 ti = w * 4u + k;
                if (ti < d.triCount) word |= static_cast<u32>(triSlots[ti]) << (k * 8u);
            }
            allTriMatsPacked.push_back(word);
        }
        rtDescs[mIdx] = d;
    }

    auto makeAndUpload = [&]<typename T>(gpu::GpuBuffer& buf, const std::vector<T>& vec, const wchar_t* name) {
        const u32 count = std::max<u32>(static_cast<u32>(vec.size()), 1u);
        buf = ctx_->createBuffer(static_cast<u64>(count) * sizeof(T), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, name);
        if (!vec.empty()) ctx_->uploadBufferDataSync(buf, 0, vec.data(), vec.size() * sizeof(T));
        ctx_->createBufferSrv(buf, count, sizeof(T), false);
    };
    makeAndUpload(dxrIndicesBuf_,  allIndices,       L"DxrIndices");
    makeAndUpload(dxrTriMatsBuf_,  allTriMatsPacked, L"DxrTriMats");
    makeAndUpload(rtMeshDescsBuf_, rtDescs,          L"DxrMeshDescs");

    // 2. Query prebuild info for every non-empty mesh and allocate temporary build buffers + shared scratch
    auto* dev = ctx_->device();
    blasEntries_.resize(meshCount);

    std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> geomDescs(meshCount);
    std::vector<D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS> inputs(meshCount);
    std::vector<D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO> prebuilds(meshCount);
    std::vector<gpu::GpuBuffer> tempUncompacted(meshCount);

    u64 maxScratchBytes       = 0;
    u64 maxUpdateScratchBytes = 0;
    u32 compactCount          = 0;
    u32 updatableCount        = 0;
    u64 totalUncompacted      = 0;

    for (u32 mIdx = 0; mIdx < meshCount; ++mIdx) {
        const DxrMeshDesc& d = rtDescs[mIdx];
        const u32 vCount = static_cast<u32>(meshes[mIdx].vertices.size());
        if (d.triCount == 0 || vCount == 0) continue;

        const bool allowUpd = (mIdx < allowUpdateFlags.size()) && allowUpdateFlags[mIdx];
        D3D12_RAYTRACING_GEOMETRY_DESC& g = geomDescs[mIdx];
        g.Type                                 = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        g.Flags                                = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
        g.Triangles.Transform3x4               = 0;
        g.Triangles.IndexFormat                = DXGI_FORMAT_R32_UINT;
        g.Triangles.VertexFormat               = DXGI_FORMAT_R32G32B32_FLOAT;
        g.Triangles.IndexCount                 = d.triCount * 3u;
        g.Triangles.VertexCount                = vCount;
        g.Triangles.IndexBuffer                = dxrIndicesBuf_.gpuAddress() + static_cast<u64>(d.indexBase) * sizeof(u32);
        g.Triangles.VertexBuffer.StartAddress  = megaVerticesBuf.gpuAddress() + static_cast<u64>(d.vertexBase) * sizeof(GpuVertex);
        g.Triangles.VertexBuffer.StrideInBytes = sizeof(GpuVertex);

        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS& in = inputs[mIdx];
        in.Type           = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        in.DescsLayout    = D3D12_ELEMENTS_LAYOUT_ARRAY;
        in.NumDescs       = 1;
        in.pGeometryDescs = &geomDescs[mIdx];
        in.Flags          = allowUpd
            ? (D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD |
               D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE)
            : (D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE |
               D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_COMPACTION);

        dev->GetRaytracingAccelerationStructurePrebuildInfo(&in, &prebuilds[mIdx]);
        const u64 resBytes = alignUp(prebuilds[mIdx].ResultDataMaxSizeInBytes, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT);
        const u64 scrBytes = alignUp(prebuilds[mIdx].ScratchDataSizeInBytes, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT);
        const u64 updBytes = alignUp(prebuilds[mIdx].UpdateScratchDataSizeInBytes, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT);

        maxScratchBytes = std::max(maxScratchBytes, scrBytes);
        totalUncompacted += resBytes;

        BlasEntry& entry = blasEntries_[mIdx];
        entry.indexBase          = d.indexBase;
        entry.triCount           = d.triCount;
        entry.vertexCount        = vCount;
        entry.allowUpdate        = allowUpd;
        entry.updateScratchBytes = updBytes;

        constexpr D3D12_RESOURCE_FLAGS kAsFlags =
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS | D3D12_RESOURCE_FLAG_RAYTRACING_ACCELERATION_STRUCTURE;
        if (allowUpd) {
            entry.buffer = ctx_->createBuffer(resBytes, D3D12_HEAP_TYPE_DEFAULT, kAsFlags, L"BlasUpdatable");
            maxUpdateScratchBytes = std::max(maxUpdateScratchBytes, updBytes);
            ++updatableCount;
        } else {
            tempUncompacted[mIdx] = ctx_->createBuffer(resBytes, D3D12_HEAP_TYPE_DEFAULT, kAsFlags, L"BlasTempUncompacted");
            ++compactCount;
        }
    }

    if (maxUpdateScratchBytes > 0) {
        blasUpdateScratchBuf_ = ctx_->createBuffer(
            maxUpdateScratchBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"BlasUpdateScratch");
    }

    gpu::GpuBuffer buildScratch;
    if (maxScratchBytes > 0) {
        buildScratch = ctx_->createBuffer(
            maxScratchBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"BlasBuildScratch");
    }

    // Postbuild compacted size buffer (1 x uint64 per mesh)
    gpu::GpuBuffer postbuildGpu;
    gpu::GpuBuffer postbuildRb;
    if (compactCount > 0) {
        const u64 pbBytes = static_cast<u64>(meshCount) * sizeof(u64);
        postbuildGpu = ctx_->createBuffer(pbBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"BlasPostbuildGpu");
        postbuildRb  = ctx_->createBuffer(pbBytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, L"BlasPostbuildRb");
    }

    // 3. Record all BLAS builds on Async ComputeQueue (serializing shared scratch cleanly)
    if (maxScratchBytes > 0) {
        DX_CHECK(computeAlloc_->Reset());
        DX_CHECK(computeCmd_->Reset(computeAlloc_.Get(), nullptr));

        for (u32 mIdx = 0; mIdx < meshCount; ++mIdx) {
            if (blasEntries_[mIdx].triCount == 0) continue;
            const bool allowUpd = blasEntries_[mIdx].allowUpdate;
            gpu::GpuBuffer& dstBuf = allowUpd ? blasEntries_[mIdx].buffer : tempUncompacted[mIdx];

            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC buildDesc{};
            buildDesc.DestAccelerationStructureData    = dstBuf.gpuAddress();
            buildDesc.Inputs                           = inputs[mIdx];
            buildDesc.ScratchAccelerationStructureData = buildScratch.gpuAddress();

            if (!allowUpd) {
                D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC pbDesc{};
                pbDesc.DestBuffer = postbuildGpu.gpuAddress() + static_cast<u64>(mIdx) * sizeof(u64);
                pbDesc.InfoType   = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_COMPACTED_SIZE;
                computeCmd_->BuildRaytracingAccelerationStructure(&buildDesc, 1, &pbDesc);
            } else {
                computeCmd_->BuildRaytracingAccelerationStructure(&buildDesc, 0, nullptr);
            }

            // Ensure shared buildScratch finishes before the next BLAS reuses it
            auto sb = gpu::Dx12Context::makeBufferBarrier(
                buildScratch.resource.Get(),
                D3D12_BARRIER_SYNC_BUILD_RAYTRACING_ACCELERATION_STRUCTURE,
                D3D12_BARRIER_SYNC_BUILD_RAYTRACING_ACCELERATION_STRUCTURE,
                D3D12_BARRIER_ACCESS_UNORDERED_ACCESS,
                D3D12_BARRIER_ACCESS_UNORDERED_ACCESS);
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&sb, 1}, {});
        }

        if (compactCount > 0) {
            auto pbBar = gpu::Dx12Context::makeBufferBarrier(
                postbuildGpu.resource.Get(),
                D3D12_BARRIER_SYNC_BUILD_RAYTRACING_ACCELERATION_STRUCTURE,
                D3D12_BARRIER_SYNC_COPY,
                D3D12_BARRIER_ACCESS_UNORDERED_ACCESS,
                D3D12_BARRIER_ACCESS_COPY_SOURCE);
            gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&pbBar, 1}, {});
            computeCmd_->CopyResource(postbuildRb.resource.Get(), postbuildGpu.resource.Get());
        }

        DX_CHECK(computeCmd_->Close());
        ID3D12CommandList* lists[] = {computeCmd_.Get()};
        ctx_->computeQueue()->ExecuteCommandLists(1, lists);
        waitComputeIdle();
    }

    // 4. Compact static BLASes into tight VRAM allocations (~40-55% savings!)
    u64 totalCompacted = 0;
    if (compactCount > 0) {
        const auto* compSizes = static_cast<const u64*>(postbuildRb.mapped);
        DX_CHECK(computeAlloc_->Reset());
        DX_CHECK(computeCmd_->Reset(computeAlloc_.Get(), nullptr));

        constexpr D3D12_RESOURCE_FLAGS kAsFlags =
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS | D3D12_RESOURCE_FLAG_RAYTRACING_ACCELERATION_STRUCTURE;

        for (u32 mIdx = 0; mIdx < meshCount; ++mIdx) {
            if (blasEntries_[mIdx].triCount == 0 || blasEntries_[mIdx].allowUpdate) continue;
            const u64 cSize = alignUp(std::max<u64>(compSizes[mIdx], 256ull), D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT);
            blasEntries_[mIdx].buffer = ctx_->createBuffer(cSize, D3D12_HEAP_TYPE_DEFAULT, kAsFlags, L"BlasCompacted");
            computeCmd_->CopyRaytracingAccelerationStructure(
                blasEntries_[mIdx].buffer.gpuAddress(),
                tempUncompacted[mIdx].gpuAddress(),
                D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT);
            totalCompacted += cSize;
        }

        DX_CHECK(computeCmd_->Close());
        ID3D12CommandList* lists[] = {computeCmd_.Get()};
        ctx_->computeQueue()->ExecuteCommandLists(1, lists);
        waitComputeIdle();
    }

    for (u32 mIdx = 0; mIdx < meshCount; ++mIdx) {
        if (blasEntries_[mIdx].allowUpdate && blasEntries_[mIdx].buffer.valid()) {
            totalCompacted += blasEntries_[mIdx].buffer.sizeBytes;
        }
        ctx_->destroyBuffer(tempUncompacted[mIdx]);
    }
    ctx_->destroyBuffer(buildScratch);
    ctx_->destroyBuffer(postbuildGpu);
    ctx_->destroyBuffer(postbuildRb);

    // 5. Upload 64-bit BLAS GPU Virtual Address table (lo/hi uint2 per mesh) for GPU TLAS builder
    std::vector<u64> blasVAs(meshCount, 0ull);
    u32 validBlasCount = 0;
    for (u32 mIdx = 0; mIdx < meshCount; ++mIdx) {
        if (blasEntries_[mIdx].buffer.valid()) {
            blasVAs[mIdx] = blasEntries_[mIdx].buffer.gpuAddress();
            ++validBlasCount;
        }
    }
    blasAddrsBuf_ = ctx_->createBuffer(
        static_cast<u64>(std::max<u32>(meshCount, 1u)) * sizeof(u64),
        D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, L"BlasGpuAddresses");
    ctx_->uploadBufferDataSync(blasAddrsBuf_, 0, blasVAs.data(), blasVAs.size() * sizeof(u64));
    ctx_->createBufferSrv(blasAddrsBuf_, std::max<u32>(meshCount, 1u), sizeof(u64), false);

    stats_.blasCount            = validBlasCount;
    stats_.compactedBlasCount   = compactCount;
    stats_.updatableBlasCount   = updatableCount;
    stats_.blasUncompactedBytes = totalUncompacted;
    stats_.blasCompactedBytes   = totalCompacted;
    stats_.lastBlasBuildMs      = static_cast<f32>(Clock::nowMs() - t0);

    std::printf("[DXR] Built %u BLAS (%u compacted, %u updatable) in %.2f ms | %.2f MB -> %.2f MB (%.0f%% saved)\n",
                validBlasCount, compactCount, updatableCount, stats_.lastBlasBuildMs,
                static_cast<f64>(totalUncompacted) / (1024.0 * 1024.0),
                static_cast<f64>(totalCompacted) / (1024.0 * 1024.0),
                totalUncompacted > 0 ? (100.0 * (1.0 - static_cast<f64>(totalCompacted) / static_cast<f64>(totalUncompacted))) : 0.0);
    return true;
}

bool DxrAccelManager::refitBlasOnComputeQueue(u32 meshIdx,
                                              D3D12_GPU_VIRTUAL_ADDRESS vertexVa,
                                              u32 vertexCount,
                                              u32 vertexStride) {
    if (!ctx_ || !supported_ || meshIdx >= blasEntries_.size()) return false;
    BlasEntry& entry = blasEntries_[meshIdx];
    if (!entry.allowUpdate || !entry.buffer.valid() || entry.triCount == 0) return false;

    const f64 t0 = Clock::nowMs();
    waitComputeIdle();

    if (!blasUpdateScratchBuf_.valid() || blasUpdateScratchBuf_.sizeBytes < entry.updateScratchBytes) {
        ctx_->destroyBuffer(blasUpdateScratchBuf_);
        blasUpdateScratchBuf_ = ctx_->createBuffer(
            std::max<u64>(entry.updateScratchBytes, 256ull),
            D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"BlasUpdateScratch");
    }

    D3D12_RAYTRACING_GEOMETRY_DESC g{};
    g.Type                                 = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
    g.Flags                                = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
    g.Triangles.IndexFormat                = DXGI_FORMAT_R32_UINT;
    g.Triangles.VertexFormat               = DXGI_FORMAT_R32G32B32_FLOAT;
    g.Triangles.IndexCount                 = entry.triCount * 3u;
    g.Triangles.VertexCount                = vertexCount;
    g.Triangles.IndexBuffer                = dxrIndicesBuf_.gpuAddress() + static_cast<u64>(entry.indexBase) * sizeof(u32);
    g.Triangles.VertexBuffer.StartAddress  = vertexVa;
    g.Triangles.VertexBuffer.StrideInBytes = vertexStride;

    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
    desc.DestAccelerationStructureData    = entry.buffer.gpuAddress();
    desc.SourceAccelerationStructureData  = entry.buffer.gpuAddress(); // In-place refit!
    desc.ScratchAccelerationStructureData = blasUpdateScratchBuf_.gpuAddress();
    desc.Inputs.Type                      = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
    desc.Inputs.DescsLayout               = D3D12_ELEMENTS_LAYOUT_ARRAY;
    desc.Inputs.NumDescs                  = 1;
    desc.Inputs.pGeometryDescs            = &g;
    desc.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD |
                        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE |
                        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE;

    DX_CHECK(computeAlloc_->Reset());
    DX_CHECK(computeCmd_->Reset(computeAlloc_.Get(), nullptr));
    computeCmd_->BuildRaytracingAccelerationStructure(&desc, 0, nullptr);
    auto b = gpu::Dx12Context::makeBufferBarrier(
        entry.buffer.resource.Get(),
        D3D12_BARRIER_SYNC_BUILD_RAYTRACING_ACCELERATION_STRUCTURE,
        D3D12_BARRIER_SYNC_ALL,
        D3D12_BARRIER_ACCESS_RAYTRACING_ACCELERATION_STRUCTURE_WRITE,
        D3D12_BARRIER_ACCESS_RAYTRACING_ACCELERATION_STRUCTURE_READ);
    gpu::Dx12Context::emitBarriers(computeCmd_.Get(), {&b, 1}, {});
    DX_CHECK(computeCmd_->Close());

    ID3D12CommandList* lists[] = {computeCmd_.Get()};
    ctx_->computeQueue()->ExecuteCommandLists(1, lists);
    waitComputeIdle();

    stats_.lastBlasRefitMs = static_cast<f32>(Clock::nowMs() - t0);
    return true;
}

void DxrAccelManager::updateTlas(ID3D12GraphicsCommandList7* cmd,
                                 const gpu::GpuBuffer& instancesBuf,
                                 u32 instanceCount,
                                 bool forceFullBuild) {
    if (!ctx_ || !supported_ || !instancesBuf.valid() || !blasAddrsBuf_.valid() || instanceCount == 0) {
        tlasValid_ = false;
        return;
    }

    auto* dev = ctx_->device();
    const u32 blasCount = static_cast<u32>(blasEntries_.size());
    if (blasCount == 0) {
        tlasValid_ = false;
        return;
    }

    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs{};
    inputs.Type        = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    inputs.NumDescs    = instanceCount;
    inputs.Flags       = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE |
                         D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE;

    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO prebuild{};
    dev->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &prebuild);

    const u64 reqResBytes = alignUp(std::max<u64>(prebuild.ResultDataMaxSizeInBytes, 256ull),
                                    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT);
    const u64 reqScrBytes = alignUp(std::max({prebuild.ScratchDataSizeInBytes, prebuild.UpdateScratchDataSizeInBytes, 256ull}),
                                    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT);

    bool needAlloc = (instanceCount > tlasCapacity_) ||
                     !tlasResultBuf_.valid() || (tlasResultBuf_.sizeBytes < reqResBytes) ||
                     !tlasScratchBuf_.valid() || (tlasScratchBuf_.sizeBytes < reqScrBytes);
    if (needAlloc) {
        if (tlasResultBuf_.valid() || tlasInstancesBuf_.valid()) {
            ctx_->waitIdle();
        }
        ctx_->destroyBuffer(tlasInstancesBuf_);
        ctx_->destroyBuffer(tlasScratchBuf_);
        ctx_->destroyBuffer(tlasResultBuf_);

        tlasCapacity_ = std::max(instanceCount, 256u);
        tlasInstancesBuf_ = ctx_->createBuffer(
            static_cast<u64>(tlasCapacity_) * sizeof(D3D12_RAYTRACING_INSTANCE_DESC),
            D3D12_HEAP_TYPE_DEFAULT,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
            L"DxrTlasInstances");
        ctx_->createBufferUav(tlasInstancesBuf_, static_cast<u32>(tlasInstancesBuf_.sizeBytes / 4), 4, true);

        tlasScratchBuf_ = ctx_->createBuffer(
            reqScrBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"DxrTlasScratch");

        tlasResultBuf_ = ctx_->createBuffer(
            reqResBytes,
            D3D12_HEAP_TYPE_DEFAULT,
            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS | D3D12_RESOURCE_FLAG_RAYTRACING_ACCELERATION_STRUCTURE,
            L"DxrTlasResult");

        tlasSrvIndex_ = ctx_->createRaytracingAsSrv(tlasResultBuf_.gpuAddress(), tlasSrvIndex_);
        forceFullBuild = true;
        tlasValid_ = false;
    }

    // 1. Pack D3D12_RAYTRACING_INSTANCE_DESC[] directly on GPU from GpuInstanceData[]
    auto prePack = gpu::Dx12Context::makeBufferBarrier(
        tlasInstancesBuf_.resource.Get(),
        D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
        D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS);
    gpu::Dx12Context::emitBarriers(cmd, {&prePack, 1}, {});

    TlasBuildPush push{};
    push.instancesSrv  = instancesBuf.srvIndex;
    push.blasAddrsSrv  = blasAddrsBuf_.srvIndex;
    push.outDescsUav   = tlasInstancesBuf_.uavIndex;
    push.instanceCount = instanceCount;
    push.blasCount     = blasCount;

    ensurePipelines();
    cmd->SetPipelineState(psoBuildTlasInstances_.Get());
    cmd->SetComputeRoot32BitConstants(0, sizeof(push) / 4, &push, 0);
    cmd->Dispatch((instanceCount + 63u) / 64u, 1u, 1u);

    // 2. Barrier: instance descs -> AS build read, scratch -> UAV
    D3D12_BUFFER_BARRIER preBuild[2]{
        gpu::Dx12Context::makeBufferBarrier(
            tlasInstancesBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_BUILD_RAYTRACING_ACCELERATION_STRUCTURE,
            D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE),
        gpu::Dx12Context::makeBufferBarrier(
            tlasScratchBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_BUILD_RAYTRACING_ACCELERATION_STRUCTURE,
            D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
    };
    gpu::Dx12Context::emitBarriers(cmd, preBuild, {});

    // 3. Build or in-place update TLAS
    const bool doRefit = !forceFullBuild && tlasValid_ && (instanceCount == lastTlasInstanceCount_);
    inputs.InstanceDescs = tlasInstancesBuf_.gpuAddress();
    if (doRefit) {
        inputs.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE;
    }

    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC buildDesc{};
    buildDesc.DestAccelerationStructureData    = tlasResultBuf_.gpuAddress();
    buildDesc.SourceAccelerationStructureData  = doRefit ? tlasResultBuf_.gpuAddress() : 0;
    buildDesc.ScratchAccelerationStructureData = tlasScratchBuf_.gpuAddress();
    buildDesc.Inputs                           = inputs;

    cmd->BuildRaytracingAccelerationStructure(&buildDesc, 0, nullptr);

    auto postBuild = gpu::Dx12Context::makeBufferBarrier(
        tlasResultBuf_.resource.Get(),
        D3D12_BARRIER_SYNC_BUILD_RAYTRACING_ACCELERATION_STRUCTURE,
        D3D12_BARRIER_SYNC_COMPUTE_SHADING,
        D3D12_BARRIER_ACCESS_RAYTRACING_ACCELERATION_STRUCTURE_WRITE,
        D3D12_BARRIER_ACCESS_RAYTRACING_ACCELERATION_STRUCTURE_READ);
    gpu::Dx12Context::emitBarriers(cmd, {&postBuild, 1}, {});

    tlasValid_             = true;
    lastTlasInstanceCount_ = instanceCount;
    stats_.tlasBytes         = tlasResultBuf_.sizeBytes;
    stats_.tlasInstanceCount = instanceCount;
}

} // namespace frame::render
