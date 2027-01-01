#include "render/dxr_accel.hpp"
#include "render/visbuf_renderer.hpp"
#include "render/mesh_stream.hpp"
#include "render/shader_source.hpp"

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

constexpr auto kAsFlags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS |
                          D3D12_RESOURCE_FLAG_RAYTRACING_ACCELERATION_STRUCTURE;

u64 alignedAs(u64 bytes) {
    return alignUp(bytes, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT);
}

D3D12_RAYTRACING_GEOMETRY_DESC triangles(const gpu::GpuBuffer& indices, u32 indexBase, u32 triCount,
                                        D3D12_GPU_VIRTUAL_ADDRESS vertexVa, u32 vertexCount, u32 stride) {
    D3D12_RAYTRACING_GEOMETRY_DESC g{};
    g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
    g.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
    g.Triangles.IndexFormat = DXGI_FORMAT_R32_UINT;
    g.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
    g.Triangles.IndexCount = triCount * 3u;
    g.Triangles.VertexCount = vertexCount;
    g.Triangles.IndexBuffer = indices.gpuAddress() + u64(indexBase) * sizeof(u32);
    g.Triangles.VertexBuffer.StartAddress = vertexVa;
    g.Triangles.VertexBuffer.StrideInBytes = stride;
    return g;
}

using BlasInputs = D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS;
BlasInputs blasInputs(const D3D12_RAYTRACING_GEOMETRY_DESC& geometry, bool dynamic) {
    BlasInputs in{};
    in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
    in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    in.NumDescs = 1;
    in.pGeometryDescs = &geometry;
    in.Flags = dynamic
        ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD |
          D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE
        : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE |
          D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_COMPACTION;
    return in;
}

void recordBlas(ID3D12GraphicsCommandList7* cmd, const gpu::GpuBuffer& scratch, const gpu::GpuBuffer& output,
                BlasInputs in, bool refit, D3D12_GPU_VIRTUAL_ADDRESS compactedSize = 0) {
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
    desc.DestAccelerationStructureData = output.gpuAddress();
    desc.ScratchAccelerationStructureData = scratch.gpuAddress();
    desc.Inputs = in;
    if (refit) {
        desc.SourceAccelerationStructureData = desc.DestAccelerationStructureData;
        desc.Inputs.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE;
    }
    constexpr auto build = D3D12_BARRIER_SYNC_BUILD_RAYTRACING_ACCELERATION_STRUCTURE;
    constexpr auto write = D3D12_BARRIER_ACCESS_RAYTRACING_ACCELERATION_STRUCTURE_WRITE;
    constexpr auto read = D3D12_BARRIER_ACCESS_RAYTRACING_ACCELERATION_STRUCTURE_READ;
    const D3D12_BUFFER_BARRIER before[] = {
        gpu::Dx12Context::makeBufferBarrier(scratch.resource.Get(), D3D12_BARRIER_SYNC_ALL, build,
            D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
        gpu::Dx12Context::makeBufferBarrier(output.resource.Get(), D3D12_BARRIER_SYNC_ALL, build,
            D3D12_BARRIER_ACCESS_COMMON, refit ? write | read : write)
    };
    gpu::Dx12Context::emitBarriers(cmd, before, {});
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC info{};
    info.DestBuffer = compactedSize;
    info.InfoType = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_COMPACTED_SIZE;
    cmd->BuildRaytracingAccelerationStructure(&desc, compactedSize ? 1u : 0u, compactedSize ? &info : nullptr);
    auto after = gpu::Dx12Context::makeBufferBarrier(output.resource.Get(), build, D3D12_BARRIER_SYNC_ALL, write, read);
    gpu::Dx12Context::emitBarriers(cmd, {&after, 1}, {});
}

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

    if (!deferPsos) ensurePipelines();

    nextComputeSlot_ = 0;
    return true;
}

void DxrAccelManager::ensurePipelines() {
    if (!supported_ || !ctx_) return;
    if (psoReady_.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(psoMutex_);
    if (psoReady_.load(std::memory_order_relaxed) || !ctx_) return;
    psoBuildTlasInstances_ = makeComputePso(*ctx_, shaderDir_ / "dxr_tlas_build.dxil", L"PsoBuildTlasInstances");
    psoReady_.store(true, std::memory_order_release);
}

void DxrAccelManager::waitComputeIdle() {
    if (!ctx_ || !ctx_->computeQueue() || !ctx_->computeFence()) return;
    ctx_->waitForComputeFenceValue(ctx_->signalComputeQueue());
}

void DxrAccelManager::destroyBlasResources() {
    if (!ctx_) return;
    for (auto& e : blasEntries_) ctx_->destroyBuffer(e.buffer);
    blasEntries_.clear();
    meshStorageRevision_ = 0;
    ctx_->destroyBuffer(dxrIndicesBuf_);
    ctx_->destroyBuffer(dxrTriMatsBuf_);
    ctx_->destroyBuffer(rtMeshDescsBuf_);
    ctx_->destroyBuffer(blasAddrsBuf_);
    ctx_->destroyBuffer(blasScratch_);
}

void DxrAccelManager::destroyTlasResources() {
    if (!ctx_) return;
    if (tlasSrvIndex_ != kInvalidU32) {
        ctx_->deferFreeBindlessDescriptor(tlasSrvIndex_);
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

    destroyTlasResources();
    destroyBlasResources();

    psoBuildTlasInstances_.Reset();
    psoReady_.store(false, std::memory_order_relaxed);
    shaderDir_.clear();
    for (auto& slot : computeSlots_) {
        slot.cmd.Reset();
        slot.alloc.Reset();
    }
    nextComputeSlot_ = 0;
    ctx_       = nullptr;
    supported_ = false;
}

void DxrAccelManager::ensureBlasScratch(u64 bytes) {
    if (blasScratch_.valid() && blasScratch_.sizeBytes >= bytes) return;
    ctx_->destroyBuffer(blasScratch_);
    blasScratch_ = ctx_->createBuffer(bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                      L"BlasScratch");
}

DxrAccelManager::ComputeCmdSlot& DxrAccelManager::beginBlasWork() {
    // Pending uploads and earlier ray queries must finish before a slot can
    // be overwritten. Queue ordering leaves the UI thread free to continue.
    ctx_->flushStagedUploads();
    DX_CHECK(ctx_->computeQueue()->Wait(ctx_->directFence(), ctx_->signalDirectQueue()));
    auto& slot = computeSlots_[nextComputeSlot_++ % computeSlots_.size()];
    if (!slot.alloc) {
        auto* dev = ctx_->device();
        DX_CHECK(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE, IID_PPV_ARGS(&slot.alloc)));
        DX_CHECK(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COMPUTE, slot.alloc.Get(), nullptr,
                                       IID_PPV_ARGS(&slot.cmd)));
        return slot;
    }
    if (ctx_->computeFence()->GetCompletedValue() < slot.fenceValue)
        ctx_->waitForComputeFenceValue(slot.fenceValue);
    DX_CHECK(slot.alloc->Reset());
    DX_CHECK(slot.cmd->Reset(slot.alloc.Get(), nullptr));
    return slot;
}

void DxrAccelManager::submitBlasWork(ComputeCmdSlot& slot, bool readSizes) {
    DX_CHECK(slot.cmd->Close());
    ID3D12CommandList* lists[] = {slot.cmd.Get()};
    ctx_->computeQueue()->ExecuteCommandLists(1, lists);
    slot.fenceValue = ctx_->signalComputeQueue();
    if (readSizes) ctx_->waitForComputeFenceValue(slot.fenceValue);
    else DX_CHECK(ctx_->directQueue()->Wait(ctx_->computeFence(), slot.fenceValue));
}

bool DxrAccelManager::buildBlasFromMeshes(std::span<const MeshletizedMesh> meshes,
                                          const VisBufRenderer& visBuf,
                                          std::span<const bool> allowUpdateFlags,
                                          std::span<const u8> activeMeshMask,
                                          std::span<const u32> deformed) {
    const auto& vertices = visBuf.verticesBuf();
    const auto& bases = visBuf.meshVertexBases();
    const auto revisions = visBuf.meshContentRevisions();
    if (!ctx_ || !supported_ || !vertices.valid() || meshes.size() != bases.size() ||
        meshes.size() != revisions.size()) return false;
    const f64 t0 = Clock::nowMs();
    const auto meshCount = static_cast<u32>(meshes.size());
    const bool reset = meshStorageRevision_ != visBuf.meshStorageRevision() || meshCount != blasEntries_.size();
    const bool positionsOnly = !deformed.empty();
    if (positionsOnly && (reset || topologyRevision_ != visBuf.meshUploadRevision())) return false;
    stats_.lastBlasBuildCount = 0;
    stats_.lastBlasRefitCount = 0;
    stats_.lastTriangleUpload = 0;
    if (reset) {
        ctx_->waitIdle();
        waitComputeIdle();
        destroyBlasResources();
        stats_ = {};
        tlasValid_ = false;
        blasEntries_.resize(meshCount);
    }
    if (!meshCount) {
        stats_ = {};
        return true;
    }

    // Four triangles per material word. Their twelve indices share the
    // same placement, including the spare capacity of an edited slot.
    constexpr u32 indicesPerWord = 12;
    struct Change {
        u32 slot;
        u32 sourceWord;
        MeshRange room;
        DxrMeshDesc desc;
        bool refit = false;
        u32 words() const { return (desc.triCount + 3u) / 4u; }
    };
    std::vector<Change> changes;
    std::vector<u32> indices, materials;
    std::vector<size_t> growing;
    auto range = [&](size_t slot) {
        const auto& e = blasEntries_[slot];
        return MeshRange{e.indexBase / indicesPerWord, e.capacityWords};
    };
    if (reset || positionsOnly) changes.reserve(positionsOnly ? deformed.size() : meshCount);
    const size_t candidates = positionsOnly ? deformed.size() : meshCount;
    for (size_t k = 0; k < candidates; ++k) {
        const u32 slot = positionsOnly ? deformed[k] : static_cast<u32>(k);
        if (positionsOnly && (slot >= meshCount || (k && deformed[k - 1] >= slot))) return false;
        const auto& m = meshes[slot];
        const auto& entry = blasEntries_[slot];
        const bool live = (activeMeshMask.empty() || (slot < activeMeshMask.size() && activeMeshMask[slot])) &&
                          !m.vertices.empty() && !m.meshlets.empty();
        if (positionsOnly && (!live || !entry.buffer.valid() || m.vertices.size() != entry.vertexCount)) return false;
        if (!reset && (live ? entry.buffer.valid() && entry.revision == revisions[slot] : !entry.buffer.valid()))
            continue;
        auto& row = changes.emplace_back(Change{slot, static_cast<u32>(materials.size()), range(slot), {}});
        if (!live) continue;
        auto& d = row.desc;
        d.vertexBase = bases[slot];
        if (positionsOnly) {
            d.triCount = entry.triCount;
            row.refit = entry.allowUpdate;
            continue;
        }
        const u32 count = m.lod0MeshletCount ? m.lod0MeshletCount : static_cast<u32>(m.meshlets.size());
        for (u32 j = 0; j < count; ++j) {
            const auto& ml = m.meshlets[j];
            for (u32 t = 0; t < ml.triangleCount; ++t) {
                const u32 packed = m.meshletTriangles[ml.triangleOffset + t];
                for (u32 corner = 0; corner < 3u; ++corner)
                    indices.push_back(m.meshletVertices[ml.vertexOffset + ((packed >> (8u * corner)) & kTriIdxMask)]);
                if (!(d.triCount & 3u)) materials.push_back(0);
                materials.back() |= (packed >> 24u) << (8u * (d.triCount & 3u));
                ++d.triCount;
            }
        }
        if (materials.size() > UINT32_MAX / indicesPerWord) return false;
        indices.resize(indicesPerWord * materials.size());
        if (reset) row.room = {row.sourceWord, row.words()};
        else if (row.words() > row.room.capacity) growing.push_back(changes.size() - 1);
    }
    if (changes.empty()) return true;

    u32 words = reset ? static_cast<u32>(materials.size()) : 0;
    if (!growing.empty() && !growMeshRanges(meshCount, growing,
            [&](size_t i) { return changes[i].slot; },
            [&](size_t i) { return changes[i].words(); }, range,
            [&](size_t i, MeshRange room) { changes[i].room = room; }, words))
        return false;
    if (words > UINT32_MAX / indicesPerWord) return false;
    auto ensure = [&](gpu::GpuBuffer& buf, u32 elements, u32 stride, const wchar_t* name) {
        if (!buf.valid() || buf.sizeBytes < u64(elements) * stride)
            allocateMeshStream(*ctx_, buf, meshStorageBytes(elements, stride), stride, false, name);
    };
    ensure(dxrIndicesBuf_, words * indicesPerWord, sizeof(u32), L"DxrIndices");
    ensure(dxrTriMatsBuf_, words, sizeof(u32), L"DxrTriMats");
    ensure(rtMeshDescsBuf_, meshCount, sizeof(DxrMeshDesc), L"DxrMeshDescs");
    ensure(blasAddrsBuf_, meshCount, sizeof(u64), L"BlasGpuAddresses");

    const u32 count = static_cast<u32>(changes.size());
    std::vector<DxrMeshDesc> descriptors;
    if (reset) descriptors.reserve(count);
    for (auto& row : changes) {
        auto& d = row.desc;
        d.indexBase = row.room.base * indicesPerWord;
        d.triMatBase = row.room.base;
        if (positionsOnly) continue;
        if (reset) {
            descriptors.push_back(d);
        } else {
            if (d.triCount) {
                ctx_->queueBufferUpload(dxrIndicesBuf_, u64(d.indexBase) * sizeof(u32),
                    indices.data() + size_t(row.sourceWord) * indicesPerWord, u64(d.triCount) * 3u * sizeof(u32));
                ctx_->queueBufferUpload(dxrTriMatsBuf_, u64(d.triMatBase) * sizeof(u32),
                    materials.data() + row.sourceWord, u64(row.words()) * sizeof(u32));
            }
            ctx_->queueBufferUpload(rtMeshDescsBuf_, u64(row.slot) * sizeof(d), &d, sizeof(d));
        }
        stats_.lastTriangleUpload += d.triCount;
    }
    if (reset) {
        if (!indices.empty()) ctx_->uploadBufferDataSync(dxrIndicesBuf_, 0, indices.data(), indices.size() * sizeof(u32));
        if (!materials.empty()) ctx_->uploadBufferDataSync(dxrTriMatsBuf_, 0, materials.data(), materials.size() * sizeof(u32));
        ctx_->uploadBufferDataSync(rtMeshDescsBuf_, 0, descriptors.data(), descriptors.size() * sizeof(DxrMeshDesc));
    }
    tlasValid_ = false;

    std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> geometry(count);
    std::vector<D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS> inputs(count);
    std::vector<gpu::GpuBuffer> tempUncompacted(count);
    u64 maxScratchBytes = 0;
    u32 compactCount = 0;
    for (u32 i = 0; i < count; ++i) {
        const auto& row = changes[i];
        const auto slot = row.slot;
        auto& entry = blasEntries_[slot];
        const auto& d = row.desc;
        if (!row.refit && entry.buffer.valid()) {
            --stats_.blasCount;
            if (entry.allowUpdate) --stats_.updatableBlasCount;
            else --stats_.compactedBlasCount;
            stats_.blasUncompactedBytes -= entry.buildBytes;
            stats_.blasCompactedBytes -= entry.buffer.sizeBytes;
        }
        if (!d.triCount) {
            ctx_->destroyBuffer(entry.buffer);
            entry = {};
            continue;
        }
        // A replacement can change topology even with identical counts. Never
        // use PERFORM_UPDATE here. Static geometry is compacted on first use.
        const bool dynamic = entry.buffer.valid() || (slot < allowUpdateFlags.size() && allowUpdateFlags[slot]);
        entry.vertexCount = static_cast<u32>(meshes[slot].vertices.size());
        entry.triCount = d.triCount;
        entry.indexBase = d.indexBase;
        entry.capacityWords = row.room.capacity;
        entry.revision = revisions[slot];
        entry.allowUpdate = dynamic;
        geometry[i] = triangles(dxrIndicesBuf_, entry.indexBase, entry.triCount,
            vertices.gpuAddress() + u64(d.vertexBase) * sizeof(GpuVertex), entry.vertexCount, sizeof(GpuVertex));
        inputs[i] = blasInputs(geometry[i], dynamic);
        if (row.refit) {
            maxScratchBytes = std::max(maxScratchBytes, entry.updateScratchBytes);
            ++stats_.lastBlasRefitCount;
            continue;
        }
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO size{};
        ctx_->device()->GetRaytracingAccelerationStructurePrebuildInfo(&inputs[i], &size);
        entry.buildBytes = alignedAs(size.ResultDataMaxSizeInBytes);
        entry.updateScratchBytes = alignedAs(size.UpdateScratchDataSizeInBytes);
        maxScratchBytes = std::max(maxScratchBytes, alignedAs(size.ScratchDataSizeInBytes));
        if (dynamic) {
            maxScratchBytes = std::max(maxScratchBytes, entry.updateScratchBytes);
            if (!entry.buffer.valid() || entry.buffer.sizeBytes < entry.buildBytes) {
                ctx_->destroyBuffer(entry.buffer);
                entry.buffer = ctx_->createBuffer(entry.buildBytes, D3D12_HEAP_TYPE_DEFAULT, kAsFlags, L"BlasUpdatable");
            }
        } else {
            tempUncompacted[i] = ctx_->createBuffer(entry.buildBytes, D3D12_HEAP_TYPE_DEFAULT, kAsFlags, L"BlasTempUncompacted");
            ++compactCount;
        }
        ++stats_.lastBlasBuildCount;
    }
    gpu::GpuBuffer sizes, readback;
    if (compactCount) {
        const u64 bytes = u64(count) * sizeof(u64);
        sizes = ctx_->createBuffer(bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"BlasSizes");
        readback = ctx_->createBuffer(bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, L"BlasSizesReadback");
    }
    if (maxScratchBytes) {
        ensureBlasScratch(maxScratchBytes);
        auto& batch = beginBlasWork();
        auto* cmd = batch.cmd.Get();
        for (u32 i = 0; i < count; ++i) {
            auto& e = blasEntries_[changes[i].slot];
            if (e.triCount) recordBlas(cmd, blasScratch_, e.allowUpdate ? e.buffer : tempUncompacted[i],
                inputs[i], changes[i].refit, e.allowUpdate ? 0ull : sizes.gpuAddress() + u64(i) * sizeof(u64));
        }
        if (compactCount) {
            auto toCopy = gpu::Dx12Context::makeBufferBarrier(sizes.resource.Get(),
                D3D12_BARRIER_SYNC_BUILD_RAYTRACING_ACCELERATION_STRUCTURE, D3D12_BARRIER_SYNC_COPY,
                D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_COPY_SOURCE);
            gpu::Dx12Context::emitBarriers(cmd, {&toCopy, 1}, {});
            cmd->CopyResource(readback.resource.Get(), sizes.resource.Get());
        }
        submitBlasWork(batch, compactCount != 0);
    }
    if (compactCount) {
        const auto* bytes = static_cast<const u64*>(readback.mapped);
        auto& batch = beginBlasWork();
        for (u32 i = 0; i < count; ++i) {
            if (!tempUncompacted[i].valid()) continue;
            auto& e = blasEntries_[changes[i].slot];
            e.buffer = ctx_->createBuffer(alignedAs(bytes[i]), D3D12_HEAP_TYPE_DEFAULT, kAsFlags, L"BlasCompacted");
            batch.cmd->CopyRaytracingAccelerationStructure(e.buffer.gpuAddress(), tempUncompacted[i].gpuAddress(),
                D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT);
        }
        submitBlasWork(batch, false);
        for (auto& b : tempUncompacted) ctx_->destroyBuffer(b);
        ctx_->destroyBuffer(sizes);
        ctx_->destroyBuffer(readback);
    }

    // The direct queue waits for the complete batch before it can consume
    // the new addresses, including zero entries for removed geometry.
    std::vector<u64> addresses;
    if (reset) addresses.reserve(meshCount);
    for (const auto& row : changes) {
        if (row.refit) continue;
        const auto& b = blasEntries_[row.slot].buffer;
        const u64 address = b.valid() ? b.gpuAddress() : 0;
        if (reset) addresses.push_back(address);
        else ctx_->queueBufferUpload(blasAddrsBuf_, u64(row.slot) * sizeof(u64), &address, sizeof(address));
    }
    if (reset) ctx_->uploadBufferDataSync(blasAddrsBuf_, 0, addresses.data(), addresses.size() * sizeof(u64));
    meshStorageRevision_ = visBuf.meshStorageRevision();
    topologyRevision_ = visBuf.meshUploadRevision();
    for (const auto& row : changes) {
        if (row.refit) continue;
        const auto& e = blasEntries_[row.slot];
        if (!e.buffer.valid()) continue;
        ++stats_.blasCount;
        if (e.allowUpdate) ++stats_.updatableBlasCount;
        else ++stats_.compactedBlasCount;
        stats_.blasUncompactedBytes += e.buildBytes;
        stats_.blasCompactedBytes += e.buffer.sizeBytes;
    }
    auto& elapsed = positionsOnly ? stats_.lastBlasRefitMs : stats_.lastBlasBuildMs;
    elapsed = static_cast<f32>(Clock::nowMs() - t0);
    return true;
}

u32 DxrAccelManager::pruneDeadBlases(std::span<const u8> activeMeshMask) {
    if (!ctx_ || !supported_ || blasEntries_.empty()) return 0u;
    u32 pruned = 0u;
    const u64 zeroVa = 0ull;
    for (u32 mIdx = 0; mIdx < static_cast<u32>(blasEntries_.size()); ++mIdx) {
        const bool isActive = mIdx < activeMeshMask.size() && activeMeshMask[mIdx] != 0u;
        if (isActive) continue;
        BlasEntry& entry = blasEntries_[mIdx];
        if (!entry.buffer.valid()) continue;

        if (stats_.blasCount > 0u) --stats_.blasCount;
        if (entry.allowUpdate) {
            if (stats_.updatableBlasCount > 0u) --stats_.updatableBlasCount;
        } else {
            if (stats_.compactedBlasCount > 0u) --stats_.compactedBlasCount;
        }
        if (stats_.blasCompactedBytes >= entry.buffer.sizeBytes) {
            stats_.blasCompactedBytes -= entry.buffer.sizeBytes;
        } else {
            stats_.blasCompactedBytes = 0ull;
        }

        stats_.blasUncompactedBytes -= entry.buildBytes;
        ctx_->destroyBuffer(entry.buffer);
        entry = BlasEntry{};

        if (blasAddrsBuf_.valid() && static_cast<u64>(mIdx + 1u) * sizeof(u64) <= blasAddrsBuf_.sizeBytes) {
            ctx_->queueBufferUpload(blasAddrsBuf_, static_cast<u64>(mIdx) * sizeof(u64), &zeroVa, sizeof(u64));
        }
        ++pruned;
    }
    if (pruned > 0u) {
        tlasValid_ = false;
    }
    return pruned;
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
    const u32 tlasGroups = (instanceCount + 63u) / 64u;
    cmd->Dispatch(std::min(tlasGroups, 65535u), (tlasGroups + 65534u) / 65535u, 1u);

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
