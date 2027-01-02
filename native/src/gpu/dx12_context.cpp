#include "gpu/dx12_context.hpp"
#include "gpu/streamline_bridge.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace frame::gpu {

void checkHr(HRESULT hr, const char* expr, const char* file, int line) {
    if (FAILED(hr)) {
        std::fflush(stdout);
        std::fprintf(stderr, "[DX12 ERROR] %s:%d: %s failed (HRESULT=0x%08X)\n",
                     file, line, expr, static_cast<unsigned>(hr));
        std::fflush(stderr);
        std::abort();
    }
}

// =============================================================================
// DescriptorAllocator
// =============================================================================

void DescriptorAllocator::init(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, u32 capacity, bool shaderVisible) {
    D3D12_DESCRIPTOR_HEAP_DESC desc{};
    desc.Type           = type;
    desc.NumDescriptors = capacity;
    desc.Flags          = shaderVisible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    DX_CHECK(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap_)));

    cpuStart_      = heap_->GetCPUDescriptorHandleForHeapStart();
    gpuStart_      = shaderVisible ? heap_->GetGPUDescriptorHandleForHeapStart() : D3D12_GPU_DESCRIPTOR_HANDLE{};
    increment_     = device->GetDescriptorHandleIncrementSize(type);
    capacity_      = capacity;
    nextFree_      = 0;
    shaderVisible_ = shaderVisible;
    freeList_.clear();
}

void DescriptorAllocator::shutdown() {
    heap_.Reset();
    freeList_.clear();
    nextFree_ = 0;
    capacity_ = 0;
}

u32 DescriptorAllocator::allocate() {
    if (!freeList_.empty()) {
        const u32 idx = freeList_.back();
        freeList_.pop_back();
        return idx;
    }
    FRAME_ASSERT_MSG(nextFree_ < capacity_, "Descriptor heap capacity exhausted");
    return nextFree_++;
}

void DescriptorAllocator::free(u32 index) {
    if (index == kInvalidU32 || index >= capacity_) return;
    freeList_.push_back(index);
}

D3D12_CPU_DESCRIPTOR_HANDLE DescriptorAllocator::cpu(u32 index) const {
    return {cpuStart_.ptr + static_cast<SIZE_T>(index) * increment_};
}

D3D12_GPU_DESCRIPTOR_HANDLE DescriptorAllocator::gpu(u32 index) const {
    FRAME_ASSERT(shaderVisible_);
    return {gpuStart_.ptr + static_cast<UINT64>(index) * increment_};
}

// =============================================================================
// GpuProfiler
// =============================================================================

void GpuProfiler::init(ID3D12Device* device, ID3D12CommandQueue* queue) {
    u64 freq = 1;
    DX_CHECK(queue->GetTimestampFrequency(&freq));
    ticksToMs_ = 1000.0 / static_cast<f64>(freq);

    D3D12_QUERY_HEAP_DESC qd{};
    qd.Type  = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qd.Count = kMaxTimestamps * kFramesInFlight;
    DX_CHECK(device->CreateQueryHeap(&qd, IID_PPV_ARGS(&queryHeap_)));

    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width            = sizeof(u64) * kMaxTimestamps * kFramesInFlight;
    rd.Height           = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels        = 1;
    rd.SampleDesc.Count = 1;
    rd.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    DX_CHECK(device->CreateCommittedResource(
        &hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readbackBuf_)));
    DX_CHECK(readbackBuf_->Map(0, nullptr, reinterpret_cast<void**>(&mapped_)));
}

void GpuProfiler::shutdown() {
    if (readbackBuf_ && mapped_) {
        readbackBuf_->Unmap(0, nullptr);
        mapped_ = nullptr;
    }
    readbackBuf_.Reset();
    queryHeap_.Reset();
}

void GpuProfiler::beginFrame(ID3D12GraphicsCommandList* cmd, u32 frameIdx) {
    frames_[frameIdx].count = 0;
    mark(cmd, frameIdx, "FrameStart");
}

u32 GpuProfiler::mark(ID3D12GraphicsCommandList* cmd, u32 frameIdx, const char* label) {
    FrameMarks& fm = frames_[frameIdx];
    if (fm.count >= kMaxTimestamps) return fm.count - 1;
    const u32 localIdx = fm.count++;
    fm.labels[localIdx] = label;
    const u32 globalIdx = frameIdx * kMaxTimestamps + localIdx;
    cmd->EndQuery(queryHeap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, globalIdx);
    return localIdx;
}

void GpuProfiler::resolve(ID3D12GraphicsCommandList* cmd, u32 frameIdx) {
    const u32 count = frames_[frameIdx].count;
    if (count == 0) return;
    const u32 base = frameIdx * kMaxTimestamps;
    cmd->ResolveQueryData(
        queryHeap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, base, count, readbackBuf_.Get(), base * sizeof(u64));
}

void GpuProfiler::readCompleted(u32 frameIdx) {
    const FrameMarks& fm = frames_[frameIdx];
    if (!mapped_ || fm.count < 2) return;
    const u64* ts = mapped_ + static_cast<size_t>(frameIdx) * kMaxTimestamps;
    resolvedTimings_.clear();
    for (u32 i = 1; i < fm.count; ++i) {
        const u64 delta = ts[i] >= ts[i - 1] ? (ts[i] - ts[i - 1]) : 0;
        resolvedTimings_.push_back({fm.labels[i], static_cast<f32>(static_cast<f64>(delta) * ticksToMs_)});
    }
    const u64 totalDelta = ts[fm.count - 1] >= ts[0] ? (ts[fm.count - 1] - ts[0]) : 0;
    totalGpuMs_ = static_cast<f32>(static_cast<f64>(totalDelta) * ticksToMs_);
}

// =============================================================================
// Dx12Context::GpuHeapAllocator
// =============================================================================

void Dx12Context::GpuHeapAllocator::init(ID3D12Device10* device) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& pool : pools_) {
        for (auto& block : pool.blocks) {
            block.heap.Reset();
            block.capacity  = 0;
            block.freeBytes = 0;
            block.freeRanges.clear();
        }
        pool.blocks.clear();
    }
    device_ = device;

    pools_[kPoolDefaultBuffers] = {
        D3D12_HEAP_TYPE_DEFAULT,
        D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS | D3D12_HEAP_FLAG_CREATE_NOT_ZEROED,
        L"FrameHeap_DefaultBuffers",
        {}
    };
    pools_[kPoolUploadBuffers] = {
        D3D12_HEAP_TYPE_UPLOAD,
        D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS | D3D12_HEAP_FLAG_CREATE_NOT_ZEROED,
        L"FrameHeap_UploadBuffers",
        {}
    };
    pools_[kPoolReadbackBuffers] = {
        D3D12_HEAP_TYPE_READBACK,
        D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS | D3D12_HEAP_FLAG_CREATE_NOT_ZEROED,
        L"FrameHeap_ReadbackBuffers",
        {}
    };
    pools_[kPoolDefaultTextures] = {
        D3D12_HEAP_TYPE_DEFAULT,
        D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES | D3D12_HEAP_FLAG_CREATE_NOT_ZEROED,
        L"FrameHeap_DefaultTextures",
        {}
    };
    pools_[kPoolDefaultRtDsTex] = {
        D3D12_HEAP_TYPE_DEFAULT,
        D3D12_HEAP_FLAG_ALLOW_ONLY_RT_DS_TEXTURES | D3D12_HEAP_FLAG_CREATE_NOT_ZEROED,
        L"FrameHeap_DefaultRtDsTex",
        {}
    };
}

void Dx12Context::GpuHeapAllocator::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& pool : pools_) {
        for (auto& block : pool.blocks) {
            block.heap.Reset();
            block.capacity  = 0;
            block.freeBytes = 0;
            block.freeRanges.clear();
        }
        pool.blocks.clear();
    }
    device_ = nullptr;
}

u32 Dx12Context::GpuHeapAllocator::selectPool(D3D12_HEAP_TYPE heapType, bool isBuffer, bool isRtDs) {
    if (isBuffer) {
        switch (heapType) {
            case D3D12_HEAP_TYPE_DEFAULT:  return kPoolDefaultBuffers;
            case D3D12_HEAP_TYPE_UPLOAD:   return kPoolUploadBuffers;
            case D3D12_HEAP_TYPE_READBACK: return kPoolReadbackBuffers;
            default:                       return kInvalidU32;
        }
    }
    if (heapType == D3D12_HEAP_TYPE_DEFAULT) {
        return isRtDs ? kPoolDefaultRtDsTex : kPoolDefaultTextures;
    }
    return kInvalidU32;
}

bool Dx12Context::GpuHeapAllocator::trySuballocate(u32 poolIndex,
                                                   u64 size,
                                                   u64 alignment,
                                                   GpuAllocation& outAlloc,
                                                   ComPtr<ID3D12Heap>& outHeap) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!device_ || poolIndex >= kPoolCount) return false;
    Pool& pool = pools_[poolIndex];

    // Best-fit search across active blocks in this pool (preferring smallest fitting range / exact fit).
    u32    bestBlockIdx      = kInvalidU32;
    size_t bestRangeIdx      = 0;
    u64    bestRangeSize     = UINT64_MAX;
    u64    bestAlignedOffset = 0;
    u64    bestPadding       = 0;

    for (u32 b = 0; b < static_cast<u32>(pool.blocks.size()); ++b) {
        const HeapBlock& block = pool.blocks[b];
        if (!block.active() || block.freeBytes < size) continue;
        for (size_t r = 0; r < block.freeRanges.size(); ++r) {
            const FreeRange& fr = block.freeRanges[r];
            if (fr.size < size) continue;
            const u64 rem     = fr.offset & (alignment - 1ull);
            const u64 padding = (rem == 0ull) ? 0ull : (alignment - rem);
            if (padding > fr.size || (fr.size - padding) < size) continue;
            if (fr.size < bestRangeSize) {
                bestBlockIdx      = b;
                bestRangeIdx      = r;
                bestRangeSize     = fr.size;
                bestAlignedOffset = fr.offset + padding;
                bestPadding       = padding;
                if (padding == 0ull && fr.size == size) break;
            }
        }
        if (bestBlockIdx != kInvalidU32 && bestPadding == 0ull && bestRangeSize == size) break;
    }

    if (bestBlockIdx == kInvalidU32) {
        D3D12_HEAP_DESC hd{};
        hd.SizeInBytes                     = kBlockSizeBytes;
        hd.Properties.Type                 = pool.heapType;
        hd.Properties.CPUPageProperty      = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
        hd.Properties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
        hd.Properties.CreationNodeMask     = 1;
        hd.Properties.VisibleNodeMask      = 1;
        hd.Alignment                       = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
        hd.Flags                           = pool.heapFlags;

        ComPtr<ID3D12Heap> newHeap;
        if (FAILED(device_->CreateHeap(&hd, IID_PPV_ARGS(&newHeap))) || !newHeap) {
            return false;
        }
        if (pool.debugName) newHeap->SetName(pool.debugName);

        // Reuse an inactive block slot if previously reclaimed so live blockIndex handles stay stable.
        u32 slotIdx = kInvalidU32;
        for (u32 b = 0; b < static_cast<u32>(pool.blocks.size()); ++b) {
            if (!pool.blocks[b].active()) {
                slotIdx = b;
                break;
            }
        }
        if (slotIdx == kInvalidU32) {
            FRAME_ASSERT(pool.blocks.size() < static_cast<size_t>(kInvalidU32));
            slotIdx = static_cast<u32>(pool.blocks.size());
            pool.blocks.emplace_back();
        }

        HeapBlock& newBlock = pool.blocks[slotIdx];
        newBlock.heap       = std::move(newHeap);
        newBlock.capacity   = kBlockSizeBytes;
        newBlock.freeBytes  = kBlockSizeBytes;
        newBlock.freeRanges.clear();
        newBlock.freeRanges.push_back(FreeRange{0ull, kBlockSizeBytes});

        bestBlockIdx      = slotIdx;
        bestRangeIdx      = 0;
        bestAlignedOffset = 0ull;
        bestPadding       = 0ull;
    }

    HeapBlock& block   = pool.blocks[bestBlockIdx];
    FreeRange& fr      = block.freeRanges[bestRangeIdx];
    const u64 trailing = fr.size - bestPadding - size;

    if (bestPadding == 0ull && trailing == 0ull) {
        block.freeRanges.erase(block.freeRanges.begin() + static_cast<std::ptrdiff_t>(bestRangeIdx));
    } else if (bestPadding == 0ull) {
        fr.offset = bestAlignedOffset + size;
        fr.size   = trailing;
    } else if (trailing == 0ull) {
        fr.size = bestPadding;
    } else {
        fr.size = bestPadding;
        block.freeRanges.insert(
            block.freeRanges.begin() + static_cast<std::ptrdiff_t>(bestRangeIdx + 1),
            FreeRange{bestAlignedOffset + size, trailing});
    }

    block.freeBytes -= size;

    outAlloc.poolIndex  = poolIndex;
    outAlloc.blockIndex = bestBlockIdx;
    outAlloc.offset     = bestAlignedOffset;
    outAlloc.size       = size;
    outHeap             = block.heap;
    return true;
}

HRESULT Dx12Context::GpuHeapAllocator::createResource(D3D12_HEAP_TYPE heapType,
                                                      const D3D12_RESOURCE_DESC1& desc,
                                                      D3D12_BARRIER_LAYOUT initialLayout,
                                                      const D3D12_CLEAR_VALUE* clearValue,
                                                      ComPtr<ID3D12Resource>& outResource,
                                                      GpuAllocation& outAllocation) {
    outResource.Reset();
    outAllocation.reset();
    if (!device_) return E_FAIL;

    auto createCommitted = [&]() -> HRESULT {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type                 = heapType;
        hp.CPUPageProperty      = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
        hp.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
        hp.CreationNodeMask     = 1;
        hp.VisibleNodeMask      = 1;
        return device_->CreateCommittedResource3(
            &hp,
            D3D12_HEAP_FLAG_CREATE_NOT_ZEROED,
            &desc,
            initialLayout,
            clearValue,
            nullptr,
            0,
            nullptr,
            IID_PPV_ARGS(&outResource));
    };

    const bool isBuffer = (desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER);
    const bool isRtDs   = !isBuffer &&
        ((desc.Flags & (D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)) != 0);

    // RT/DS textures always use committed allocations so viewport resize immediately returns VRAM to the OS.
    if (isRtDs) {
        return createCommitted();
    }

    const u32 poolIndex = selectPool(heapType, isBuffer, isRtDs);
    if (poolIndex == kInvalidU32) {
        return createCommitted();
    }

    D3D12_RESOURCE_ALLOCATION_INFO1 allocInfo1{};
    const D3D12_RESOURCE_ALLOCATION_INFO allocInfo =
        device_->GetResourceAllocationInfo2(0, 1, &desc, &allocInfo1);
    if (allocInfo.SizeInBytes == UINT64_MAX || allocInfo.SizeInBytes == 0) {
        return createCommitted();
    }

    const u64 alignment = (allocInfo.Alignment != 0)
        ? allocInfo.Alignment
        : static_cast<u64>(D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT);
    const bool pow2Align = (alignment & (alignment - 1ull)) == 0ull;

    if (allocInfo.SizeInBytes >= kDedicatedThreshold ||
        !pow2Align ||
        alignment > static_cast<u64>(D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT)) {
        return createCommitted();
    }

    GpuAllocation alloc{};
    ComPtr<ID3D12Heap> heap;
    if (!trySuballocate(poolIndex, allocInfo.SizeInBytes, alignment, alloc, heap)) {
        return createCommitted();
    }

    const HRESULT hr = device_->CreatePlacedResource2(
        heap.Get(),
        alloc.offset,
        &desc,
        initialLayout,
        clearValue,
        0,
        nullptr,
        IID_PPV_ARGS(&outResource));
    if (FAILED(hr)) {
        heap.Reset();
        free(alloc);
        return createCommitted();
    }

    outAllocation = alloc;
    return S_OK;
}

void Dx12Context::GpuHeapAllocator::free(const GpuAllocation& alloc) {
    if (!alloc.valid()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (alloc.poolIndex >= kPoolCount) return;
    Pool& pool = pools_[alloc.poolIndex];
    if (alloc.blockIndex >= pool.blocks.size()) return;
    HeapBlock& block = pool.blocks[alloc.blockIndex];
    if (!block.active()) return;

    FRAME_ASSERT(alloc.offset <= block.capacity && alloc.size <= block.capacity - alloc.offset);
    const u64 begin = alloc.offset;
    const u64 end   = alloc.offset + alloc.size;

    auto it = std::lower_bound(
        block.freeRanges.begin(),
        block.freeRanges.end(),
        begin,
        [](const FreeRange& r, u64 off) { return r.offset < off; });

    if (it != block.freeRanges.begin()) {
        const auto prev = it - 1;
        FRAME_ASSERT_MSG(prev->offset + prev->size <= begin, "GpuHeapAllocator double-free or overlap (prev)");
    }
    if (it != block.freeRanges.end()) {
        FRAME_ASSERT_MSG(end <= it->offset, "GpuHeapAllocator double-free or overlap (next)");
    }

    const bool mergePrev = (it != block.freeRanges.begin()) && ((it - 1)->offset + (it - 1)->size == begin);
    const bool mergeNext = (it != block.freeRanges.end()) && (end == it->offset);

    if (mergePrev && mergeNext) {
        (it - 1)->size += alloc.size + it->size;
        block.freeRanges.erase(it);
    } else if (mergePrev) {
        (it - 1)->size += alloc.size;
    } else if (mergeNext) {
        it->offset = begin;
        it->size  += alloc.size;
    } else {
        block.freeRanges.insert(it, FreeRange{begin, alloc.size});
    }

    block.freeBytes += alloc.size;
    FRAME_ASSERT(block.freeBytes <= block.capacity);

    // Reclaim empty blocks when another empty block exists (at most 1 empty warm block per pool)
    // or another block already has >= kDedicatedThreshold free space, returning peak VRAM to Windows.
    if (block.isEmpty()) {
        bool releaseThisBlock = false;
        for (u32 i = 0; i < static_cast<u32>(pool.blocks.size()); ++i) {
            if (i == alloc.blockIndex) continue;
            const HeapBlock& other = pool.blocks[i];
            if (other.active() && (other.isEmpty() || other.freeBytes >= kDedicatedThreshold)) {
                releaseThisBlock = true;
                break;
            }
        }
        if (releaseThisBlock) {
            block.heap.Reset();
            block.capacity  = 0;
            block.freeBytes = 0;
            block.freeRanges.clear();
        }
    }
}

// =============================================================================
// Dx12Context
// =============================================================================

bool Dx12Context::init(const Dx12InitOptions& opts) {
    if (initialized_) return true;

    // IMPORTANT: When loading Agility SDK 621 from an absolute cache directory (standalone single-file Frame.exe),
    // call D3D12GetInterface(CLSID_D3D12SDKConfiguration) + CreateDeviceFactory BEFORE any global D3D12 call
    // (such as D3D12GetDebugInterface), otherwise d3d12.dll tries to bind the PE-exported .\D3D12\ path first!
    if (!opts.agilitySdkDir.empty()) {
        ComPtr<ID3D12SDKConfiguration1> sdkConfig;
        const HRESULT ihr = D3D12GetInterface(CLSID_D3D12SDKConfiguration, IID_PPV_ARGS(&sdkConfig));
        if (SUCCEEDED(ihr) && sdkConfig) {
            std::wstring wDir = opts.agilitySdkDir.wstring();
            wchar_t shortBuf[MAX_PATH]{};
            if (const DWORD sn = GetShortPathNameW(wDir.c_str(), shortBuf, MAX_PATH); sn > 0u && sn < MAX_PATH) {
                wDir.assign(shortBuf, sn);
            }
            if (!wDir.empty() && wDir.back() != L'\\' && wDir.back() != L'/') wDir.push_back(L'\\');
            const int needed = WideCharToMultiByte(CP_ACP, 0, wDir.c_str(), -1, nullptr, 0, nullptr, nullptr);
            if (needed > 1) {
                std::string ansiDir(static_cast<size_t>(needed - 1), '\0');
                WideCharToMultiByte(CP_ACP, 0, wDir.c_str(), -1, ansiDir.data(), needed, nullptr, nullptr);
                const HRESULT fhr = sdkConfig->CreateDeviceFactory(621u, ansiDir.c_str(), IID_PPV_ARGS(&deviceFactory_));
                if (SUCCEEDED(fhr) && deviceFactory_) {
                    std::printf("[DX12] Loaded Agility SDK 621 via DeviceFactory (%s)\n", ansiDir.c_str());
                } else {
                    std::fprintf(stderr, "[DX12] CreateDeviceFactory(621, '%s') failed (HRESULT=0x%08X)\n",
                                 ansiDir.c_str(), static_cast<unsigned>(fhr));
                    deviceFactory_.Reset();
                }
            }
        } else {
            std::fprintf(stderr, "[DX12] D3D12GetInterface(ID3D12SDKConfiguration1) failed (HRESULT=0x%08X)\n",
                         static_cast<unsigned>(ihr));
        }
    }

    if (opts.enableDebugLayer) {
        ComPtr<ID3D12Debug6> debug6;
        HRESULT dhr = deviceFactory_
            ? deviceFactory_->GetConfigurationInterface(CLSID_D3D12Debug, IID_PPV_ARGS(&debug6))
            : D3D12GetDebugInterface(IID_PPV_ARGS(&debug6));
        if (SUCCEEDED(dhr)) {
            debug6->EnableDebugLayer();
            if (opts.enableGpuValidation) {
                debug6->SetEnableGPUBasedValidation(TRUE);
            }
            std::printf("[DX12] Debug Layer enabled (ID3D12Debug6, GPU validation=%d)\n", opts.enableGpuValidation ? 1 : 0);
        } else {
            ComPtr<ID3D12Debug> debug0;
            dhr = deviceFactory_
                ? deviceFactory_->GetConfigurationInterface(CLSID_D3D12Debug, IID_PPV_ARGS(&debug0))
                : D3D12GetDebugInterface(IID_PPV_ARGS(&debug0));
            if (SUCCEEDED(dhr)) {
                debug0->EnableDebugLayer();
                std::printf("[DX12] Debug Layer enabled (ID3D12Debug)\n");
            } else {
                std::printf("[DX12] Debug Layer unavailable (HRESULT=0x%08X - Windows Graphics Tools optional feature not installed)\n",
                            static_cast<unsigned>(dhr));
            }
        }
    }

    // Enable DRED (Device Removed Extended Data) for post-mortem GPU crash diagnostics
    ComPtr<ID3D12DeviceRemovedExtendedDataSettings1> dred;
    const HRESULT dredHr = deviceFactory_
        ? deviceFactory_->GetConfigurationInterface(CLSID_D3D12DeviceRemovedExtendedData, IID_PPV_ARGS(&dred))
        : D3D12GetDebugInterface(IID_PPV_ARGS(&dred));
    if (SUCCEEDED(dredHr) && dred) {
        dred->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
        dred->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
    }

    UINT factoryFlags = opts.enableDebugLayer ? DXGI_CREATE_FACTORY_DEBUG : 0;
    if (FAILED(CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&factory_)))) {
        // Fallback when Windows Graphics Tools optional feature (dxgidebug.dll) is not installed;
        // D3D12 Agility SDK's bundled d3d12SDKLayers.dll still provides full D3D12 debug validation!
        const HRESULT fhr = CreateDXGIFactory2(0, IID_PPV_ARGS(&factory_));
        if (FAILED(fhr)) {
            char buf[256];
            std::snprintf(buf, sizeof(buf), "Failed to create DXGI Factory (HRESULT=0x%08X).", static_cast<unsigned>(fhr));
            lastError_ = buf;
            std::fprintf(stderr, "[DX12] %s\n", lastError_.c_str());
            return false;
        }
    }

    BOOL allowTearing = FALSE;
    if (SUCCEEDED(factory_->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allowTearing, sizeof(allowTearing)))) {
        caps_.tearingSupported = (allowTearing == TRUE);
    }

    // Select highest-performance hardware adapter (e.g. RTX 3060)
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter4> cand;
        if (factory_->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&cand)) == DXGI_ERROR_NOT_FOUND) {
            break;
        }
        DXGI_ADAPTER_DESC3 desc{};
        cand->GetDesc3(&desc);
        if (desc.Flags & DXGI_ADAPTER_FLAG3_SOFTWARE) continue;
        const HRESULT chr = deviceFactory_
            ? deviceFactory_->CreateDevice(cand.Get(), D3D_FEATURE_LEVEL_12_1, IID_PPV_ARGS(&device_))
            : D3D12CreateDevice(cand.Get(), D3D_FEATURE_LEVEL_12_1, IID_PPV_ARGS(&device_));
        if (SUCCEEDED(chr)) {
            adapter_ = cand;
            char narrowName[256]{};
            WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, narrowName, sizeof(narrowName), nullptr, nullptr);
            caps_.adapterName        = narrowName;
            caps_.dedicatedVramBytes = desc.DedicatedVideoMemory;
            caps_.vendorId           = desc.VendorId;
            caps_.deviceId           = desc.DeviceId;
            break;
        }
    }

    if (!device_) {
        lastError_ = "No DirectX 12 (Feature Level 12.1) hardware GPU was found.\n"
                     "Please update your graphics driver or use the web version of Frame.";
        std::fprintf(stderr, "[DX12] Failed to create D3D12Device10 on any hardware adapter.\n");
        return false;
    }

    // Query capabilities (Mesh Shaders, Enhanced Barriers, DXR 1.1, SM 6.6+)
    D3D12_FEATURE_DATA_D3D12_OPTIONS7 opt7{};
    if (SUCCEEDED(device_->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7, &opt7, sizeof(opt7)))) {
        caps_.meshShaders = (opt7.MeshShaderTier >= D3D12_MESH_SHADER_TIER_1);
    }
    D3D12_FEATURE_DATA_D3D12_OPTIONS12 opt12{};
    if (SUCCEEDED(device_->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS12, &opt12, sizeof(opt12)))) {
        caps_.enhancedBarriers = (opt12.EnhancedBarriersSupported == TRUE);
    }
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 opt5{};
    if (SUCCEEDED(device_->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &opt5, sizeof(opt5)))) {
        caps_.raytracing11 = (opt5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1);
    }
    D3D12_FEATURE_DATA_SHADER_MODEL sm{D3D_SHADER_MODEL_6_9};
    if (SUCCEEDED(device_->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &sm, sizeof(sm)))) {
        caps_.shaderModelMajor = (sm.HighestShaderModel >> 4) & 0xF;
        caps_.shaderModelMinor = sm.HighestShaderModel & 0xF;
    }

    std::printf("[DX12] Adapter: %s (%.1f GB VRAM) | SM %u.%u | MeshShaders=%d | EnhancedBarriers=%d | DXR1.1=%d | Tearing=%d\n",
                caps_.adapterName.c_str(),
                static_cast<f64>(caps_.dedicatedVramBytes) / (1024.0 * 1024.0 * 1024.0),
                caps_.shaderModelMajor,
                caps_.shaderModelMinor,
                caps_.meshShaders ? 1 : 0,
                caps_.enhancedBarriers ? 1 : 0,
                caps_.raytracing11 ? 1 : 0,
                caps_.tearingSupported ? 1 : 0);

    if (!caps_.meshShaders) {
        char buf[512];
        std::snprintf(buf, sizeof(buf),
                      "GPU '%s' (SM %u.%u) does not support DirectX 12 Mesh Shaders.\n"
                      "Frame Native DX12 requires a DirectX 12 Ultimate GPU (NVIDIA RTX 20/30/40/50, AMD RX 6000/7000/9000, Intel Arc) and up-to-date GPU drivers.",
                      caps_.adapterName.c_str(), caps_.shaderModelMajor, caps_.shaderModelMinor);
        lastError_ = buf;
        std::fprintf(stderr, "[DX12] %s\n", lastError_.c_str());
        return false;
    }
    if (!caps_.enhancedBarriers) {
        char buf[512];
        std::snprintf(buf, sizeof(buf),
                      "GPU '%s' / Windows D3D12 runtime does not support Enhanced Barriers.\n"
                      "Please update Windows and your graphics driver to the latest version.",
                      caps_.adapterName.c_str());
        lastError_ = buf;
        std::fprintf(stderr, "[DX12] %s\n", lastError_.c_str());
        return false;
    }

    // Print all D3D12 Debug Layer messages directly to stderr and break on severe errors
    if (opts.enableDebugLayer) {
        ComPtr<ID3D12InfoQueue1> iq;
        if (SUCCEEDED(device_.As(&iq))) {
            DWORD cookie = 0;
            iq->RegisterMessageCallback(
                [](D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY sev, D3D12_MESSAGE_ID id, LPCSTR desc, void*) {
                    if (sev <= D3D12_MESSAGE_SEVERITY_WARNING) {
                        const char* tag = (sev == D3D12_MESSAGE_SEVERITY_WARNING) ? "WARN" : "ERR";
                        std::fprintf(stderr, "[D3D12 %s #%d] %s\n", tag, static_cast<int>(id), desc ? desc : "");
                        std::fflush(stderr);
                    }
                },
                D3D12_MESSAGE_CALLBACK_FLAG_NONE,
                nullptr,
                &cookie);
        }
    }

    // Attach NVIDIA Streamline (Manual Hooking: keep native device for heap allocation/barriers, proxy only queue/swapchain hooks)
    streamline_ = opts.streamline;
    if (streamline_ && streamline_->caps().initialized) {
        if (streamline_->attachDevice(adapter_.Get(), device_.Get())) {
            IDXGIFactory* pf = factory_.Get();
            pf->AddRef();
            if (streamline_->upgradeInterface(reinterpret_cast<void**>(&pf))) {
                proxyFactory_.Attach(static_cast<IDXGIFactory7*>(pf));
            } else {
                pf->Release();
            }

            ID3D12Device* pd = device_.Get();
            pd->AddRef();
            if (streamline_->upgradeInterface(reinterpret_cast<void**>(&pd))) {
                proxyDevice_.Attach(pd);
            } else {
                pd->Release();
            }
        }
    }

    // Create 3 Hardware Queues (Direct via SL proxy hook if active + Async Compute + Copy)
    auto makeQueue = [&](D3D12_COMMAND_LIST_TYPE type, const wchar_t* name, ComPtr<ID3D12CommandQueue>& out, bool useSlHook) {
        D3D12_COMMAND_QUEUE_DESC qd{};
        qd.Type     = type;
        qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
        ID3D12Device* devForQueue = (useSlHook && proxyDevice_) ? proxyDevice_.Get() : static_cast<ID3D12Device*>(device_.Get());
        DX_CHECK(devForQueue->CreateCommandQueue(&qd, IID_PPV_ARGS(&out)));
        out->SetName(name);
    };
    makeQueue(D3D12_COMMAND_LIST_TYPE_DIRECT,  L"FrameDirectQueue",  directQueue_,  true);
    nativeDirectQueue_ = directQueue_.Get();
    if (streamline_ && streamline_->isReady() && proxyDevice_) {
        void* rawNativeQueue = nullptr;
        if (streamline_->getNativeInterface(directQueue_.Get(), &rawNativeQueue) && rawNativeQueue) {
            nativeDirectQueue_ = static_cast<ID3D12CommandQueue*>(rawNativeQueue);
        }
    }
    makeQueue(D3D12_COMMAND_LIST_TYPE_COMPUTE, L"FrameComputeQueue", computeQueue_, false);
    makeQueue(D3D12_COMMAND_LIST_TYPE_COPY,    L"FrameCopyQueue",    copyQueue_,    false);

    // Initialize custom DX12 ID3D12Heap sub-allocator
    heapAllocator_.init(device_.Get());

    // Unified Descriptor Heaps (SM 6.6 Bindless)
    cbvSrvUavHeap_.init(device_.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 65536, true);
    rtvHeap_.init(device_.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 512, false);
    dsvHeap_.init(device_.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 256, false);

    createGlobalRootSignature();

    // Multi-queue synchronization fences (Direct, Async Compute, DMA Copy)
    nextFenceValue_             = 1;
    lastSignaledDirectFence_    = 0;
    nextComputeFenceValue_      = 1;
    lastSignaledComputeFence_   = 0;
    nextCopyFenceValue_         = 1;
    lastSignaledCopyFence_      = 0;
    frameRecordingMask_         = 0;
    activeFrameIdx_             = 0;
    utilityUploadOffset_        = 0;
    utilityFenceValue_          = 0;
    utilityRecording_           = false;
    activeStagedCopySlot_       = kInvalidU32;

    DX_CHECK(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&directFence_)));
    fenceEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    FRAME_ASSERT(fenceEvent_ != nullptr);

    DX_CHECK(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&computeFence_)));
    computeFenceEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    FRAME_ASSERT(computeFenceEvent_ != nullptr);

    DX_CHECK(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&copyFence_)));
    copyFenceEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    FRAME_ASSERT(copyFenceEvent_ != nullptr);

    // Per-frame command allocators + upload rings (64 MB primary ring per frame + chained overflow pages)
    constexpr u64 kFrameUploadRingBytes = 64ull * 1024ull * 1024ull;
    for (u32 i = 0; i < kFramesInFlight; ++i) {
        frameCmds_[i].fenceValue   = 0;
        frameCmds_[i].uploadOffset = 0;
        frameCmds_[i].overflowPages.clear();
        DX_CHECK(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&frameCmds_[i].allocator)));
        DX_CHECK(device_->CreateCommandList(
            0, D3D12_COMMAND_LIST_TYPE_DIRECT, frameCmds_[i].allocator.Get(), nullptr, IID_PPV_ARGS(&frameCmds_[i].cmdList)));
        DX_CHECK(frameCmds_[i].cmdList->Close());
        frameCmds_[i].uploadRing = createBuffer(
            kFrameUploadRingBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, L"FrameUploadRing");
    }

    // One-shot sync upload command list
    DX_CHECK(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&uploadAlloc_)));
    DX_CHECK(device_->CreateCommandList(
        0, D3D12_COMMAND_LIST_TYPE_DIRECT, uploadAlloc_.Get(), nullptr, IID_PPV_ARGS(&uploadCmd_)));
    DX_CHECK(uploadCmd_->Close());

    // Dedicated utility command list (pickPixelSync / marqueeSelectSync / readbackColorRgbaSync)
    constexpr u64 kUtilityUploadRingBytes = 64ull * 1024ull;
    DX_CHECK(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&utilityAlloc_)));
    DX_CHECK(device_->CreateCommandList(
        0, D3D12_COMMAND_LIST_TYPE_DIRECT, utilityAlloc_.Get(), nullptr, IID_PPV_ARGS(&utilityCmd_)));
    DX_CHECK(utilityCmd_->Close());
    utilityUploadRing_ = createBuffer(
        kUtilityUploadRingBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, L"UtilityUploadRing");

    profiler_.init(device_.Get(), directQueue_.Get());

    initialized_ = true;
    return true;
}

void Dx12Context::shutdown() {
    if (!initialized_) return;
    frameRecordingMask_ = 0;
    utilityRecording_   = false;
    waitIdle();
    {
        std::lock_guard<std::mutex> lock(deferredMutex_);
        reclaimDeferredResourcesLocked(true);
    }

    profiler_.shutdown();
    for (u32 i = 0; i < kFramesInFlight; ++i) {
        for (auto& p : frameCmds_[i].overflowPages) releaseBufferImmediate(p.buffer);
        frameCmds_[i].overflowPages.clear();
        releaseBufferImmediate(frameCmds_[i].uploadRing);
        frameCmds_[i].cmdList.Reset();
        frameCmds_[i].allocator.Reset();
        frameCmds_[i].fenceValue   = 0;
        frameCmds_[i].uploadOffset = 0;
    }
    for (auto& slot : stagedCopyPool_) {
        for (auto& p : slot.overflowPages) releaseBufferImmediate(p.buffer);
        slot.overflowPages.clear();
        releaseBufferImmediate(slot.uploadRing);
        slot.cmdList.Reset();
        slot.allocator.Reset();
    }
    stagedCopyPool_.clear();
    activeStagedCopySlot_ = kInvalidU32;

    for (auto& p : utilityOverflowPages_) releaseBufferImmediate(p.buffer);
    utilityOverflowPages_.clear();
    releaseBufferImmediate(utilityUploadRing_);
    utilityCmd_.Reset();
    utilityAlloc_.Reset();
    utilityUploadOffset_ = 0;
    utilityFenceValue_   = 0;

    uploadCmd_.Reset();
    uploadAlloc_.Reset();

    if (copyFenceEvent_) {
        CloseHandle(copyFenceEvent_);
        copyFenceEvent_ = nullptr;
    }
    copyFence_.Reset();
    if (computeFenceEvent_) {
        CloseHandle(computeFenceEvent_);
        computeFenceEvent_ = nullptr;
    }
    computeFence_.Reset();
    if (fenceEvent_) {
        CloseHandle(fenceEvent_);
        fenceEvent_ = nullptr;
    }
    directFence_.Reset();
    globalRootSig_.Reset();

    dsvHeap_.shutdown();
    rtvHeap_.shutdown();
    cbvSrvUavHeap_.shutdown();

    heapAllocator_.shutdown();
    copyQueue_.Reset();
    computeQueue_.Reset();
    nativeDirectQueue_ = nullptr;
    directQueue_.Reset();
    proxyDevice_.Reset();
    proxyFactory_.Reset();
    // Streamline MUST shut down before destroying D3D12 device & DXGI factory!
    if (streamline_) {
        streamline_->shutdown();
        streamline_ = nullptr;
    }
    device_.Reset();
    deviceFactory_.Reset();
    adapter_.Reset();
    factory_.Reset();
    initialized_ = false;
}

void Dx12Context::createGlobalRootSignature() {
    // Parameter 0: 16 x 32-bit Root Constants at b0 (64 bytes of bindless indices & pass flags)
    // Parameter 1: 1 Root CBV at b1 (FrameConstants)
    D3D12_ROOT_PARAMETER1 params[2]{};
    params[0].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.ShaderRegister = 0;
    params[0].Constants.RegisterSpace  = 0;
    params[0].Constants.Num32BitValues = 16;
    params[0].ShaderVisibility         = D3D12_SHADER_VISIBILITY_ALL;

    params[1].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[1].Descriptor.ShaderRegister = 1;
    params[1].Descriptor.RegisterSpace  = 0;
    params[1].Descriptor.Flags          = D3D12_ROOT_DESCRIPTOR_FLAG_DATA_STATIC_WHILE_SET_AT_EXECUTE;
    params[1].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;

    // 4 Static Samplers: s0 LinearClamp, s1 PointClamp, s2 Anisotropic16Wrap, s3 MinFilterClamp (Hi-Z)
    D3D12_STATIC_SAMPLER_DESC samplers[4]{};
    auto fillSampler = [](D3D12_STATIC_SAMPLER_DESC& s, UINT reg, D3D12_FILTER f, D3D12_TEXTURE_ADDRESS_MODE addr, UINT maxAniso = 1) {
        s.Filter           = f;
        s.AddressU         = addr;
        s.AddressV         = addr;
        s.AddressW         = addr;
        s.MaxAnisotropy    = maxAniso;
        s.ComparisonFunc   = D3D12_COMPARISON_FUNC_NEVER;
        s.BorderColor      = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
        s.MinLOD           = 0.0f;
        s.MaxLOD           = D3D12_FLOAT32_MAX;
        s.ShaderRegister   = reg;
        s.RegisterSpace    = 0;
        s.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    };
    fillSampler(samplers[0], 0, D3D12_FILTER_MIN_MAG_MIP_LINEAR,        D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
    fillSampler(samplers[1], 1, D3D12_FILTER_MIN_MAG_MIP_POINT,         D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
    fillSampler(samplers[2], 2, D3D12_FILTER_ANISOTROPIC,               D3D12_TEXTURE_ADDRESS_MODE_WRAP, 16);
    fillSampler(samplers[3], 3, D3D12_FILTER_MINIMUM_MIN_MAG_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);

    D3D12_VERSIONED_ROOT_SIGNATURE_DESC desc{};
    desc.Version                    = D3D_ROOT_SIGNATURE_VERSION_1_1;
    desc.Desc_1_1.NumParameters     = _countof(params);
    desc.Desc_1_1.pParameters       = params;
    desc.Desc_1_1.NumStaticSamplers = _countof(samplers);
    desc.Desc_1_1.pStaticSamplers   = samplers;
    desc.Desc_1_1.Flags             = D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED;

    // Use ID3D12DeviceConfiguration::SerializeVersionedRootSignature from the already-created device
    // (Microsoft Independent Devices spec) so standalone Frame.exe serializes through the same
    // ID3D12DeviceFactory / Agility SDK 621 instance instead of triggering a global .\D3D12\ lookup (0x887E0003).
    ComPtr<ID3DBlob> blob, err;
    ComPtr<ID3D12DeviceConfiguration> devConfig;
    HRESULT hr = E_FAIL;
    if (SUCCEEDED(device_.As(&devConfig)) && devConfig) {
        hr = devConfig->SerializeVersionedRootSignature(&desc, &blob, &err);
    } else {
        hr = D3D12SerializeVersionedRootSignature(&desc, &blob, &err);
    }
    if (FAILED(hr)) {
        if (err) std::fprintf(stderr, "[DX12 RootSig] %s\n", static_cast<const char*>(err->GetBufferPointer()));
        DX_CHECK(hr);
    }
    DX_CHECK(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&globalRootSig_)));
    globalRootSig_->SetName(L"FrameGlobalBindlessRootSig");
}

u64 Dx12Context::signalDirectQueue() {
    const u64 val = nextFenceValue_++;
    DX_CHECK(directQueue_->Signal(directFence_.Get(), val));
    lastSignaledDirectFence_ = val;
    return val;
}

void Dx12Context::waitForFenceValue(u64 value) {
    if (value == 0 || !directFence_) return;
    if (directFence_->GetCompletedValue() < value) {
        DX_CHECK(directFence_->SetEventOnCompletion(value, fenceEvent_));
        WaitForSingleObject(fenceEvent_, INFINITE);
    }
}

u64 Dx12Context::signalComputeQueue() {
    const u64 val = nextComputeFenceValue_++;
    DX_CHECK(computeQueue_->Signal(computeFence_.Get(), val));
    lastSignaledComputeFence_ = val;
    return val;
}

void Dx12Context::waitForComputeFenceValue(u64 value) {
    if (value == 0 || !computeFence_) return;
    if (computeFence_->GetCompletedValue() < value) {
        DX_CHECK(computeFence_->SetEventOnCompletion(value, computeFenceEvent_));
        WaitForSingleObject(computeFenceEvent_, INFINITE);
    }
}

u64 Dx12Context::signalCopyQueue() {
    const u64 val = nextCopyFenceValue_++;
    DX_CHECK(copyQueue_->Signal(copyFence_.Get(), val));
    lastSignaledCopyFence_ = val;
    return val;
}

void Dx12Context::waitForCopyFenceValue(u64 value) {
    if (value == 0 || !copyFence_) return;
    if (copyFence_->GetCompletedValue() < value) {
        DX_CHECK(copyFence_->SetEventOnCompletion(value, copyFenceEvent_));
        WaitForSingleObject(copyFenceEvent_, INFINITE);
    }
}

void Dx12Context::waitIdle() {
    if (!device_) return;
    if (activeStagedCopySlot_ != kInvalidU32) {
        flushStagedUploads();
    }
    const u64 dVal = (directQueue_  && directFence_)  ? signalDirectQueue()  : 0;
    const u64 cVal = (computeQueue_ && computeFence_) ? signalComputeQueue() : 0;
    const u64 pVal = (copyQueue_    && copyFence_)    ? signalCopyQueue()    : 0;
    waitForFenceValue(dVal);
    waitForComputeFenceValue(cVal);
    waitForCopyFenceValue(pVal);

    // Reclaim completed overflow upload pages on idle slots
    for (u32 i = 0; i < kFramesInFlight; ++i) {
        if ((frameRecordingMask_ & (1u << i)) == 0u && !frameCmds_[i].overflowPages.empty()) {
            for (auto& p : frameCmds_[i].overflowPages) releaseBufferImmediate(p.buffer);
            frameCmds_[i].overflowPages.clear();
        }
    }
    for (u32 i = 0; i < stagedCopyPool_.size(); ++i) {
        if (i != activeStagedCopySlot_ && !stagedCopyPool_[i].overflowPages.empty()) {
            for (auto& p : stagedCopyPool_[i].overflowPages) releaseBufferImmediate(p.buffer);
            stagedCopyPool_[i].overflowPages.clear();
        }
    }
    if (!utilityRecording_ && !utilityOverflowPages_.empty()) {
        for (auto& p : utilityOverflowPages_) releaseBufferImmediate(p.buffer);
        utilityOverflowPages_.clear();
    }
    reclaimDeferredResources();
}

void Dx12Context::releaseBufferImmediate(GpuBuffer& buf) {
    if (buf.resource && buf.mapped) {
        buf.resource->Unmap(0, nullptr);
        buf.mapped = nullptr;
    }
    if (buf.srvIndex != kInvalidU32) {
        cbvSrvUavHeap_.free(buf.srvIndex);
        buf.srvIndex = kInvalidU32;
    }
    if (buf.uavIndex != kInvalidU32) {
        cbvSrvUavHeap_.free(buf.uavIndex);
        buf.uavIndex = kInvalidU32;
    }
    buf.resource.Reset();
    heapAllocator_.free(buf.allocation);
    buf.allocation.reset();
    buf.sizeBytes = 0;
}

void Dx12Context::releaseTextureImmediate(GpuTexture& tex) {
    if (tex.srvIndex != kInvalidU32) { cbvSrvUavHeap_.free(tex.srvIndex); tex.srvIndex = kInvalidU32; }
    if (tex.uavIndex != kInvalidU32) { cbvSrvUavHeap_.free(tex.uavIndex); tex.uavIndex = kInvalidU32; }
    if (tex.rtvIndex != kInvalidU32) { rtvHeap_.free(tex.rtvIndex);       tex.rtvIndex = kInvalidU32; }
    if (tex.dsvIndex != kInvalidU32) { dsvHeap_.free(tex.dsvIndex);       tex.dsvIndex = kInvalidU32; }
    for (u32 idx : tex.mipSrvIndices) cbvSrvUavHeap_.free(idx);
    for (u32 idx : tex.mipUavIndices) cbvSrvUavHeap_.free(idx);
    tex.mipSrvIndices.clear();
    tex.mipUavIndices.clear();
    tex.resource.Reset();
    heapAllocator_.free(tex.allocation);
    tex.allocation.reset();
    tex.width = tex.height = 0;
}

void Dx12Context::releaseRetiredItemImmediate(RetiredItem& item) {
    if (item.resource && item.mapped) {
        item.resource->Unmap(0, nullptr);
        item.mapped = nullptr;
    }
    if (item.srvIndex != kInvalidU32) { cbvSrvUavHeap_.free(item.srvIndex); item.srvIndex = kInvalidU32; }
    if (item.uavIndex != kInvalidU32) { cbvSrvUavHeap_.free(item.uavIndex); item.uavIndex = kInvalidU32; }
    if (item.rtvIndex != kInvalidU32) { rtvHeap_.free(item.rtvIndex);       item.rtvIndex = kInvalidU32; }
    if (item.dsvIndex != kInvalidU32) { dsvHeap_.free(item.dsvIndex);       item.dsvIndex = kInvalidU32; }
    for (u32 idx : item.extraCbvSrvUavIndices) cbvSrvUavHeap_.free(idx);
    item.extraCbvSrvUavIndices.clear();
    item.resource.Reset();
    heapAllocator_.free(item.allocation);
    item.allocation.reset();
}

void Dx12Context::computeRetirementFencesLocked(u64& outDirect, u64& outCompute, u64& outCopy) const {
    outDirect  = hasOpenDirectRecordingLocked() ? nextFenceValue_ : lastSignaledDirectFence_;
    outCompute = lastSignaledComputeFence_;
    outCopy    = lastSignaledCopyFence_;
}

bool Dx12Context::areFencesCompletedLocked(u64 directVal, u64 computeVal, u64 copyVal) const {
    if (directVal > 0 && (!directFence_ || directFence_->GetCompletedValue() < directVal)) return false;
    if (computeVal > 0 && (!computeFence_ || computeFence_->GetCompletedValue() < computeVal)) return false;
    if (copyVal > 0 && (!copyFence_ || copyFence_->GetCompletedValue() < copyVal)) return false;
    return true;
}

void Dx12Context::reclaimDeferredResourcesLocked(bool forceAll) {
    if (deferredRetireQueue_.empty()) return;
    size_t writeIdx = 0;
    for (size_t i = 0; i < deferredRetireQueue_.size(); ++i) {
        RetiredItem& item = deferredRetireQueue_[i];
        if (forceAll || areFencesCompletedLocked(item.directFence, item.computeFence, item.copyFence)) {
            releaseRetiredItemImmediate(item);
        } else {
            if (writeIdx != i) deferredRetireQueue_[writeIdx] = std::move(item);
            ++writeIdx;
        }
    }
    deferredRetireQueue_.resize(writeIdx);
}

void Dx12Context::reclaimDeferredResources() {
    std::lock_guard<std::mutex> lock(deferredMutex_);
    reclaimDeferredResourcesLocked(false);
}

u32 Dx12Context::pendingDeferredRetirementCount() const {
    std::lock_guard<std::mutex> lock(deferredMutex_);
    return static_cast<u32>(deferredRetireQueue_.size());
}

void Dx12Context::deferFreeBindlessDescriptor(u32 index) {
    if (index == kInvalidU32) return;
    std::lock_guard<std::mutex> lock(deferredMutex_);
    reclaimDeferredResourcesLocked(false);
    u64 dVal = 0, cVal = 0, pVal = 0;
    computeRetirementFencesLocked(dVal, cVal, pVal);
    if (!hasOpenDirectRecordingLocked() && areFencesCompletedLocked(dVal, cVal, pVal)) {
        cbvSrvUavHeap_.free(index);
        return;
    }
    RetiredItem item{};
    item.srvIndex     = index;
    item.directFence  = dVal;
    item.computeFence = cVal;
    item.copyFence    = pVal;
    deferredRetireQueue_.push_back(std::move(item));
}

void Dx12Context::deferFreeRtvDescriptor(u32 index) {
    if (index == kInvalidU32) return;
    std::lock_guard<std::mutex> lock(deferredMutex_);
    reclaimDeferredResourcesLocked(false);
    u64 dVal = 0, cVal = 0, pVal = 0;
    computeRetirementFencesLocked(dVal, cVal, pVal);
    if (!hasOpenDirectRecordingLocked() && areFencesCompletedLocked(dVal, cVal, pVal)) {
        rtvHeap_.free(index);
        return;
    }
    RetiredItem item{};
    item.rtvIndex     = index;
    item.directFence  = dVal;
    item.computeFence = cVal;
    item.copyFence    = pVal;
    deferredRetireQueue_.push_back(std::move(item));
}

void Dx12Context::deferFreeDsvDescriptor(u32 index) {
    if (index == kInvalidU32) return;
    std::lock_guard<std::mutex> lock(deferredMutex_);
    reclaimDeferredResourcesLocked(false);
    u64 dVal = 0, cVal = 0, pVal = 0;
    computeRetirementFencesLocked(dVal, cVal, pVal);
    if (!hasOpenDirectRecordingLocked() && areFencesCompletedLocked(dVal, cVal, pVal)) {
        dsvHeap_.free(index);
        return;
    }
    RetiredItem item{};
    item.dsvIndex     = index;
    item.directFence  = dVal;
    item.computeFence = cVal;
    item.copyFence    = pVal;
    deferredRetireQueue_.push_back(std::move(item));
}

GpuBuffer Dx12Context::createBuffer(u64 sizeBytes, D3D12_HEAP_TYPE heapType, D3D12_RESOURCE_FLAGS flags, const wchar_t* debugName) {
    reclaimDeferredResources();
    GpuBuffer out{};
    out.sizeBytes = std::max<u64>(sizeBytes, 16);
    if (flags & D3D12_RESOURCE_FLAG_RAYTRACING_ACCELERATION_STRUCTURE) {
        out.sizeBytes = alignUp(out.sizeBytes, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT);
    }

    D3D12_RESOURCE_DESC1 rd{};
    rd.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Alignment        = 0;
    rd.Width            = out.sizeBytes;
    rd.Height           = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels        = 1;
    rd.Format           = DXGI_FORMAT_UNKNOWN;
    rd.SampleDesc.Count = 1;
    rd.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    rd.Flags            = flags;

    DX_CHECK(heapAllocator_.createResource(
        heapType,
        rd,
        D3D12_BARRIER_LAYOUT_UNDEFINED,
        nullptr,
        out.resource,
        out.allocation));

    if (debugName) out.resource->SetName(debugName);

    if (heapType == D3D12_HEAP_TYPE_UPLOAD || heapType == D3D12_HEAP_TYPE_READBACK) {
        D3D12_RANGE readRange = (heapType == D3D12_HEAP_TYPE_UPLOAD) ? D3D12_RANGE{0, 0} : D3D12_RANGE{0, out.sizeBytes};
        DX_CHECK(out.resource->Map(0, &readRange, &out.mapped));
    }
    return out;
}

void Dx12Context::createBufferSrv(GpuBuffer& buf, u32 numElements, u32 byteStride, bool rawByteAddress) {
    if (buf.srvIndex == kInvalidU32) buf.srvIndex = cbvSrvUavHeap_.allocate();
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.ViewDimension           = D3D12_SRV_DIMENSION_BUFFER;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    if (rawByteAddress) {
        srv.Format                     = DXGI_FORMAT_R32_TYPELESS;
        srv.Buffer.NumElements         = static_cast<UINT>(buf.sizeBytes / 4);
        srv.Buffer.StructureByteStride = 0;
        srv.Buffer.Flags               = D3D12_BUFFER_SRV_FLAG_RAW;
    } else {
        srv.Format                     = DXGI_FORMAT_UNKNOWN;
        srv.Buffer.NumElements         = numElements;
        srv.Buffer.StructureByteStride = byteStride;
        srv.Buffer.Flags               = D3D12_BUFFER_SRV_FLAG_NONE;
    }
    device_->CreateShaderResourceView(buf.resource.Get(), &srv, cbvSrvUavHeap_.cpu(buf.srvIndex));
}

void Dx12Context::createBufferUav(GpuBuffer& buf, u32 numElements, u32 byteStride, bool rawByteAddress) {
    if (buf.uavIndex == kInvalidU32) buf.uavIndex = cbvSrvUavHeap_.allocate();
    D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
    uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
    if (rawByteAddress) {
        uav.Format                     = DXGI_FORMAT_R32_TYPELESS;
        uav.Buffer.NumElements         = static_cast<UINT>(buf.sizeBytes / 4);
        uav.Buffer.StructureByteStride = 0;
        uav.Buffer.Flags               = D3D12_BUFFER_UAV_FLAG_RAW;
    } else {
        uav.Format                     = DXGI_FORMAT_UNKNOWN;
        uav.Buffer.NumElements         = numElements;
        uav.Buffer.StructureByteStride = byteStride;
        uav.Buffer.Flags               = D3D12_BUFFER_UAV_FLAG_NONE;
    }
    device_->CreateUnorderedAccessView(buf.resource.Get(), nullptr, &uav, cbvSrvUavHeap_.cpu(buf.uavIndex));
}

u32 Dx12Context::createRaytracingAsSrv(D3D12_GPU_VIRTUAL_ADDRESS location, u32 existingSrv) {
    const u32 slot = (existingSrv != kInvalidU32) ? existingSrv : cbvSrvUavHeap_.allocate();
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format                                   = DXGI_FORMAT_UNKNOWN;
    srv.ViewDimension                            = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
    srv.Shader4ComponentMapping                  = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.RaytracingAccelerationStructure.Location = location;
    device_->CreateShaderResourceView(nullptr, &srv, cbvSrvUavHeap_.cpu(slot));
    return slot;
}

void Dx12Context::destroyBuffer(GpuBuffer& buf) {
    if (!buf.resource && !buf.allocation.valid() && buf.srvIndex == kInvalidU32 && buf.uavIndex == kInvalidU32) {
        buf.mapped    = nullptr;
        buf.sizeBytes = 0;
        return;
    }
    std::lock_guard<std::mutex> lock(deferredMutex_);
    reclaimDeferredResourcesLocked(false);
    u64 dVal = 0, cVal = 0, pVal = 0;
    computeRetirementFencesLocked(dVal, cVal, pVal);
    if (!hasOpenDirectRecordingLocked() && areFencesCompletedLocked(dVal, cVal, pVal)) {
        releaseBufferImmediate(buf);
        return;
    }
    RetiredItem item{};
    item.resource     = std::move(buf.resource);
    item.allocation   = buf.allocation;
    buf.allocation.reset();
    item.mapped       = buf.mapped;
    item.srvIndex     = buf.srvIndex;
    item.uavIndex     = buf.uavIndex;
    item.directFence  = dVal;
    item.computeFence = cVal;
    item.copyFence    = pVal;
    deferredRetireQueue_.push_back(std::move(item));

    buf.mapped    = nullptr;
    buf.srvIndex  = kInvalidU32;
    buf.uavIndex  = kInvalidU32;
    buf.sizeBytes = 0;
}

GpuTexture Dx12Context::createTexture2D(u32 width,
                                        u32 height,
                                        DXGI_FORMAT format,
                                        D3D12_RESOURCE_FLAGS flags,
                                        u32 mipLevels,
                                        const D3D12_CLEAR_VALUE* clearValue,
                                        const wchar_t* debugName) {
    reclaimDeferredResources();
    GpuTexture out{};
    out.format    = format;
    out.width     = width;
    out.height    = height;
    out.mipLevels = mipLevels;

    D3D12_RESOURCE_DESC1 rd{};
    rd.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width            = width;
    rd.Height           = height;
    rd.DepthOrArraySize = 1;
    rd.MipLevels        = static_cast<UINT16>(mipLevels);
    rd.Format           = format;
    rd.SampleDesc.Count = 1;
    rd.Layout           = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    rd.Flags            = flags;

    D3D12_BARRIER_LAYOUT initialLayout = D3D12_BARRIER_LAYOUT_COMMON;
    if (flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL) {
        initialLayout = D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE;
    } else if (flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) {
        initialLayout = D3D12_BARRIER_LAYOUT_RENDER_TARGET;
    }

    DX_CHECK(heapAllocator_.createResource(
        D3D12_HEAP_TYPE_DEFAULT,
        rd,
        initialLayout,
        clearValue,
        out.resource,
        out.allocation));

    if (debugName) out.resource->SetName(debugName);
    return out;
}

void Dx12Context::destroyTexture(GpuTexture& tex) {
    if (!tex.resource && !tex.allocation.valid() &&
        tex.srvIndex == kInvalidU32 && tex.uavIndex == kInvalidU32 &&
        tex.rtvIndex == kInvalidU32 && tex.dsvIndex == kInvalidU32 &&
        tex.mipSrvIndices.empty() && tex.mipUavIndices.empty()) {
        tex.width = tex.height = 0;
        return;
    }
    std::lock_guard<std::mutex> lock(deferredMutex_);
    reclaimDeferredResourcesLocked(false);
    u64 dVal = 0, cVal = 0, pVal = 0;
    computeRetirementFencesLocked(dVal, cVal, pVal);
    if (!hasOpenDirectRecordingLocked() && areFencesCompletedLocked(dVal, cVal, pVal)) {
        releaseTextureImmediate(tex);
        return;
    }
    RetiredItem item{};
    item.resource   = std::move(tex.resource);
    item.allocation = tex.allocation;
    tex.allocation.reset();
    item.srvIndex   = tex.srvIndex;
    item.uavIndex   = tex.uavIndex;
    item.rtvIndex   = tex.rtvIndex;
    item.dsvIndex   = tex.dsvIndex;
    item.extraCbvSrvUavIndices.reserve(tex.mipSrvIndices.size() + tex.mipUavIndices.size());
    item.extraCbvSrvUavIndices.insert(item.extraCbvSrvUavIndices.end(), tex.mipSrvIndices.begin(), tex.mipSrvIndices.end());
    item.extraCbvSrvUavIndices.insert(item.extraCbvSrvUavIndices.end(), tex.mipUavIndices.begin(), tex.mipUavIndices.end());
    item.directFence  = dVal;
    item.computeFence = cVal;
    item.copyFence    = pVal;
    deferredRetireQueue_.push_back(std::move(item));

    tex.srvIndex = kInvalidU32;
    tex.uavIndex = kInvalidU32;
    tex.rtvIndex = kInvalidU32;
    tex.dsvIndex = kInvalidU32;
    tex.mipSrvIndices.clear();
    tex.mipUavIndices.clear();
    tex.width = tex.height = 0;
}

void Dx12Context::uploadBufferDataSync(GpuBuffer& dstBuffer, u64 dstOffset, const void* data, u64 sizeBytes) {
    if (sizeBytes == 0 || !dstBuffer.valid()) return;
    flushStagedUploads();

    GpuBuffer staging = createBuffer(sizeBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, L"SyncUploadStaging");
    std::memcpy(staging.mapped, data, static_cast<size_t>(sizeBytes));

    DX_CHECK(uploadAlloc_->Reset());
    DX_CHECK(uploadCmd_->Reset(uploadAlloc_.Get(), nullptr));

    D3D12_BUFFER_BARRIER pre = makeBufferBarrier(
        dstBuffer.resource.Get(),
        D3D12_BARRIER_SYNC_ALL,
        D3D12_BARRIER_SYNC_COPY,
        D3D12_BARRIER_ACCESS_COMMON,
        D3D12_BARRIER_ACCESS_COPY_DEST);
    emitBarriers(uploadCmd_.Get(), {&pre, 1}, {});

    uploadCmd_->CopyBufferRegion(dstBuffer.resource.Get(), dstOffset, staging.resource.Get(), 0, sizeBytes);

    D3D12_BUFFER_BARRIER bb = makeBufferBarrier(
        dstBuffer.resource.Get(),
        D3D12_BARRIER_SYNC_COPY,
        D3D12_BARRIER_SYNC_ALL,
        D3D12_BARRIER_ACCESS_COPY_DEST,
        D3D12_BARRIER_ACCESS_SHADER_RESOURCE);
    emitBarriers(uploadCmd_.Get(), {&bb, 1}, {});

    DX_CHECK(uploadCmd_->Close());
    ID3D12CommandList* lists[] = {uploadCmd_.Get()};
    directQueue_->ExecuteCommandLists(1, lists);
    waitForFenceValue(signalDirectQueue());

    releaseBufferImmediate(staging);
}

void Dx12Context::uploadTexture2DMipsSync(GpuTexture& dstTex, std::span<const std::span<const u8>> mipRgba8Data) {
    if (!dstTex.valid() || mipRgba8Data.empty()) return;
    flushStagedUploads();
    const UINT numMips = static_cast<UINT>(std::min<size_t>(mipRgba8Data.size(), dstTex.mipLevels));
    const D3D12_RESOURCE_DESC desc = dstTex.resource->GetDesc();

    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(numMips);
    std::vector<UINT> numRows(numMips);
    std::vector<UINT64> rowSizes(numMips);
    UINT64 totalBytes = 0;
    device_->GetCopyableFootprints(&desc, 0, numMips, 0, footprints.data(), numRows.data(), rowSizes.data(), &totalBytes);

    GpuBuffer staging = createBuffer(totalBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, L"SyncTexUploadStaging");
    u8* baseDst = static_cast<u8*>(staging.mapped);

    for (UINT m = 0; m < numMips; ++m) {
        const auto& src = mipRgba8Data[m];
        const UINT rows = numRows[m];
        const UINT64 copyRowBytes = std::min<UINT64>(rowSizes[m], src.size() / std::max<UINT>(rows, 1u));
        u8* dstMip = baseDst + footprints[m].Offset;
        for (UINT r = 0; r < rows; ++r) {
            std::memcpy(dstMip + static_cast<size_t>(r) * footprints[m].Footprint.RowPitch,
                        src.data() + static_cast<size_t>(r) * static_cast<size_t>(copyRowBytes),
                        static_cast<size_t>(copyRowBytes));
        }
    }

    DX_CHECK(uploadAlloc_->Reset());
    DX_CHECK(uploadCmd_->Reset(uploadAlloc_.Get(), nullptr));

    D3D12_TEXTURE_BARRIER pre = makeTextureBarrier(
        dstTex.resource.Get(),
        D3D12_BARRIER_SYNC_NONE, D3D12_BARRIER_SYNC_COPY,
        D3D12_BARRIER_ACCESS_NO_ACCESS, D3D12_BARRIER_ACCESS_COPY_DEST,
        D3D12_BARRIER_LAYOUT_COMMON, D3D12_BARRIER_LAYOUT_COPY_DEST);
    emitBarriers(uploadCmd_.Get(), {}, {&pre, 1});

    for (UINT m = 0; m < numMips; ++m) {
        D3D12_TEXTURE_COPY_LOCATION dstLoc{};
        dstLoc.pResource        = dstTex.resource.Get();
        dstLoc.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dstLoc.SubresourceIndex = m;

        D3D12_TEXTURE_COPY_LOCATION srcLoc{};
        srcLoc.pResource       = staging.resource.Get();
        srcLoc.Type            = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        srcLoc.PlacedFootprint = footprints[m];

        uploadCmd_->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);
    }

    D3D12_TEXTURE_BARRIER post = makeTextureBarrier(
        dstTex.resource.Get(),
        D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_ALL_SHADING,
        D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
        D3D12_BARRIER_LAYOUT_COPY_DEST, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE);
    emitBarriers(uploadCmd_.Get(), {}, {&post, 1});

    DX_CHECK(uploadCmd_->Close());
    ID3D12CommandList* lists[] = {uploadCmd_.Get()};
    directQueue_->ExecuteCommandLists(1, lists);
    waitForFenceValue(signalDirectQueue());

    releaseBufferImmediate(staging);
}

u32 Dx12Context::acquireStagedCopySlot() {
    if (activeStagedCopySlot_ != kInvalidU32) return activeStagedCopySlot_;

    const u64 completed = directFence_ ? directFence_->GetCompletedValue() : 0;
    u32 chosen = kInvalidU32;
    for (u32 i = 0; i < stagedCopyPool_.size(); ++i) {
        if (stagedCopyPool_[i].fenceValue <= completed) {
            chosen = i;
            break;
        }
    }

    constexpr u32 kMaxStagedCopySlots = 8u;
    constexpr u64 kStagedCopyRingBytes = 4ull * 1024ull * 1024ull;
    if (chosen == kInvalidU32) {
        if (stagedCopyPool_.size() < kMaxStagedCopySlots) {
            StagedCopySlot slot{};
            DX_CHECK(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&slot.allocator)));
            DX_CHECK(device_->CreateCommandList(
                0, D3D12_COMMAND_LIST_TYPE_DIRECT, slot.allocator.Get(), nullptr, IID_PPV_ARGS(&slot.cmdList)));
            DX_CHECK(slot.cmdList->Close());
            slot.uploadRing = createBuffer(
                kStagedCopyRingBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, L"StagedCopyUploadRing");
            chosen = static_cast<u32>(stagedCopyPool_.size());
            stagedCopyPool_.push_back(std::move(slot));
        } else {
            // Pool bounded at 8 slots; wait only on the oldest in-flight slot
            u32 oldestIdx = 0;
            u64 oldestFv  = stagedCopyPool_[0].fenceValue;
            for (u32 i = 1; i < stagedCopyPool_.size(); ++i) {
                if (stagedCopyPool_[i].fenceValue < oldestFv) {
                    oldestFv  = stagedCopyPool_[i].fenceValue;
                    oldestIdx = i;
                }
            }
            waitForFenceValue(oldestFv);
            chosen = oldestIdx;
        }
    }

    StagedCopySlot& slot = stagedCopyPool_[chosen];
    for (auto& p : slot.overflowPages) releaseBufferImmediate(p.buffer);
    slot.overflowPages.clear();
    slot.uploadOffset = 0;
    slot.copies.clear();
    slot.uniqueTargets.clear();
    activeStagedCopySlot_ = chosen;
    return chosen;
}

void Dx12Context::queueBufferUpload(GpuBuffer& dstBuffer, u64 dstOffset, const void* data, u64 sizeBytes) {
    if (sizeBytes == 0 || !data || !dstBuffer.valid()) return;

    // If a frame command list is actively recording, record directly onto it using the frame upload ring
    if (frameRecordingMask_ != 0u) {
        auto alloc = allocFrameUpload(activeFrameIdx_, sizeBytes, 16);
        std::memcpy(alloc.cpu, data, static_cast<size_t>(sizeBytes));
        auto* cmd = frameCmds_[activeFrameIdx_].cmdList.Get();
        D3D12_BUFFER_BARRIER pre = makeBufferBarrier(
            dstBuffer.resource.Get(),
            D3D12_BARRIER_SYNC_ALL,
            D3D12_BARRIER_SYNC_COPY,
            D3D12_BARRIER_ACCESS_COMMON,
            D3D12_BARRIER_ACCESS_COPY_DEST);
        emitBarriers(cmd, {&pre, 1}, {});
        cmd->CopyBufferRegion(dstBuffer.resource.Get(), dstOffset, alloc.resource, alloc.offset, sizeBytes);
        D3D12_BUFFER_BARRIER post = makeBufferBarrier(
            dstBuffer.resource.Get(),
            D3D12_BARRIER_SYNC_COPY,
            D3D12_BARRIER_SYNC_ALL,
            D3D12_BARRIER_ACCESS_COPY_DEST,
            D3D12_BARRIER_ACCESS_SHADER_RESOURCE);
        emitBarriers(cmd, {&post, 1}, {});
        return;
    }

    const u32 slotIdx = acquireStagedCopySlot();
    StagedCopySlot& slot = stagedCopyPool_[slotIdx];
    TempAllocation alloc = allocFromRingWithOverflow(
        slot.uploadRing,
        slot.uploadOffset,
        slot.overflowPages,
        sizeBytes,
        16ull,
        4ull * 1024ull * 1024ull,
        L"StagedCopyOverflowPage");
    std::memcpy(alloc.cpu, data, static_cast<size_t>(sizeBytes));

    ID3D12Resource* dstRes = dstBuffer.resource.Get();
    slot.copies.push_back({dstRes, dstOffset, alloc.resource, alloc.offset, sizeBytes});
    if (std::find(slot.uniqueTargets.begin(), slot.uniqueTargets.end(), dstRes) == slot.uniqueTargets.end()) {
        slot.uniqueTargets.push_back(dstRes);
    }
}

void Dx12Context::BufferGrowth::record(ID3D12GraphicsCommandList7* cmd) const {
    auto src = makeBufferBarrier(source, D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY,
                                 D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_SOURCE);
    emitBarriers(cmd, {&src, 1}, {});
    cmd->CopyBufferRegion(destination, 0, source, 0, bytes);
    auto dst = makeBufferBarrier(destination, D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_ALL,
                                 D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_SHADER_RESOURCE);
    emitBarriers(cmd, {&dst, 1}, {});
}

void Dx12Context::preserveBuffer(const GpuBuffer& source, const GpuBuffer& destination) {
    FRAME_ASSERT(source.sizeBytes < destination.sizeBytes);
    BufferGrowth move{source.resource.Get(), destination.resource.Get(), source.sizeBytes};
    if (frameRecordingMask_) {
        move.record(frameCmds_[activeFrameIdx_].cmdList.Get());
        return;
    }
    // A repeated resize must observe all writes to the previous allocation.
    if (activeStagedCopySlot_ != kInvalidU32 && !stagedCopyPool_[activeStagedCopySlot_].copies.empty())
        flushStagedUploads();
    const auto index = acquireStagedCopySlot();
    stagedCopyPool_[index].growth.push_back(move);
}

u64 Dx12Context::flushStagedUploads() {
    if (activeStagedCopySlot_ == kInvalidU32) return lastSignaledDirectFence_;
    const u32 slotIdx = activeStagedCopySlot_;
    activeStagedCopySlot_ = kInvalidU32;

    StagedCopySlot& slot = stagedCopyPool_[slotIdx];
    if (slot.copies.empty() && slot.growth.empty()) return lastSignaledDirectFence_;

    DX_CHECK(slot.allocator->Reset());
    DX_CHECK(slot.cmdList->Reset(slot.allocator.Get(), nullptr));
    for (const auto& move : slot.growth) move.record(slot.cmdList.Get());
    slot.growth.clear();

    std::vector<D3D12_BUFFER_BARRIER> barriers;
    barriers.reserve(slot.uniqueTargets.size());
    for (ID3D12Resource* dstRes : slot.uniqueTargets) {
        barriers.push_back(makeBufferBarrier(
            dstRes,
            D3D12_BARRIER_SYNC_ALL,
            D3D12_BARRIER_SYNC_COPY,
            D3D12_BARRIER_ACCESS_COMMON,
            D3D12_BARRIER_ACCESS_COPY_DEST));
    }
    emitBarriers(slot.cmdList.Get(), barriers, {});

    for (const StagedBufferCopy& c : slot.copies) {
        slot.cmdList->CopyBufferRegion(c.dstResource, c.dstOffset, c.srcResource, c.srcOffset, c.sizeBytes);
    }

    barriers.clear();
    for (ID3D12Resource* dstRes : slot.uniqueTargets) {
        barriers.push_back(makeBufferBarrier(
            dstRes,
            D3D12_BARRIER_SYNC_COPY,
            D3D12_BARRIER_SYNC_ALL,
            D3D12_BARRIER_ACCESS_COPY_DEST,
            D3D12_BARRIER_ACCESS_SHADER_RESOURCE));
    }
    emitBarriers(slot.cmdList.Get(), barriers, {});

    DX_CHECK(slot.cmdList->Close());
    ID3D12CommandList* lists[] = {slot.cmdList.Get()};
    directQueue_->ExecuteCommandLists(1, lists);
    slot.fenceValue = signalDirectQueue();
    slot.copies.clear();
    slot.uniqueTargets.clear();
    return slot.fenceValue;
}

ID3D12GraphicsCommandList7* Dx12Context::beginFrameCommands(u32 frameIdx) {
    FRAME_ASSERT(frameIdx < kFramesInFlight);
    flushStagedUploads();

    FrameCmd& fc = frameCmds_[frameIdx];
    waitForFenceValue(fc.fenceValue);
    if (!fc.overflowPages.empty()) {
        for (auto& p : fc.overflowPages) releaseBufferImmediate(p.buffer);
        fc.overflowPages.clear();
    }
    reclaimDeferredResources();
    profiler_.readCompleted(frameIdx);

    fc.uploadOffset = 0;
    DX_CHECK(fc.allocator->Reset());
    DX_CHECK(fc.cmdList->Reset(fc.allocator.Get(), nullptr));

    frameRecordingMask_ |= (1u << frameIdx);
    activeFrameIdx_ = frameIdx;

    ID3D12DescriptorHeap* heaps[] = {cbvSrvUavHeap_.heap()};
    fc.cmdList->SetDescriptorHeaps(1, heaps);
    fc.cmdList->SetGraphicsRootSignature(globalRootSig_.Get());
    fc.cmdList->SetComputeRootSignature(globalRootSig_.Get());

    profiler_.beginFrame(fc.cmdList.Get(), frameIdx);
    return fc.cmdList.Get();
}

u64 Dx12Context::submitFrameCommands(u32 frameIdx) {
    FRAME_ASSERT(frameIdx < kFramesInFlight);
    FrameCmd& fc = frameCmds_[frameIdx];
    profiler_.resolve(fc.cmdList.Get(), frameIdx);
    DX_CHECK(fc.cmdList->Close());
    frameRecordingMask_ &= ~(1u << frameIdx);

    ID3D12CommandList* lists[] = {fc.cmdList.Get()};
    directQueue_->ExecuteCommandLists(1, lists);
    fc.fenceValue = signalDirectQueue();
    return fc.fenceValue;
}

ID3D12GraphicsCommandList7* Dx12Context::beginUtilityCommands() {
    FRAME_ASSERT(!utilityRecording_);
    flushStagedUploads();
    waitForFenceValue(utilityFenceValue_);
    if (!utilityOverflowPages_.empty()) {
        for (auto& p : utilityOverflowPages_) releaseBufferImmediate(p.buffer);
        utilityOverflowPages_.clear();
    }

    utilityUploadOffset_ = 0;
    DX_CHECK(utilityAlloc_->Reset());
    DX_CHECK(utilityCmd_->Reset(utilityAlloc_.Get(), nullptr));
    utilityRecording_ = true;

    ID3D12DescriptorHeap* heaps[] = {cbvSrvUavHeap_.heap()};
    utilityCmd_->SetDescriptorHeaps(1, heaps);
    utilityCmd_->SetGraphicsRootSignature(globalRootSig_.Get());
    utilityCmd_->SetComputeRootSignature(globalRootSig_.Get());
    return utilityCmd_.Get();
}

u64 Dx12Context::submitUtilityCommandsSync() {
    FRAME_ASSERT(utilityRecording_);
    DX_CHECK(utilityCmd_->Close());
    utilityRecording_ = false;

    ID3D12CommandList* lists[] = {utilityCmd_.Get()};
    directQueue_->ExecuteCommandLists(1, lists);
    utilityFenceValue_ = signalDirectQueue();
    waitForFenceValue(utilityFenceValue_);

    if (!utilityOverflowPages_.empty()) {
        for (auto& p : utilityOverflowPages_) releaseBufferImmediate(p.buffer);
        utilityOverflowPages_.clear();
    }
    reclaimDeferredResources();
    return utilityFenceValue_;
}

Dx12Context::TempAllocation Dx12Context::allocFromRingWithOverflow(GpuBuffer& ring,
                                                                   u64& ringOffset,
                                                                   std::vector<OverflowUploadPage>& overflowPages,
                                                                   u64 sizeBytes,
                                                                   u64 alignment,
                                                                   u64 minOverflowPageBytes,
                                                                   const wchar_t* overflowDebugName) {
    const u64 align = std::max<u64>(alignment, 1ull);
    const u64 req   = std::max<u64>(sizeBytes, 1ull);

    if (overflowPages.empty() && ring.valid()) {
        const u64 offset = alignUp(ringOffset, align);
        if (offset + req <= ring.sizeBytes) {
            ringOffset = offset + req;
            TempAllocation a{};
            a.cpu      = static_cast<u8*>(ring.mapped) + offset;
            a.gpu      = ring.gpuAddress() + offset;
            a.resource = ring.resource.Get();
            a.offset   = offset;
            return a;
        }
    }

    if (!overflowPages.empty()) {
        OverflowUploadPage& cur = overflowPages.back();
        const u64 pageOff = alignUp(cur.offset, align);
        if (pageOff + req <= cur.buffer.sizeBytes) {
            cur.offset = pageOff + req;
            TempAllocation a{};
            a.cpu      = static_cast<u8*>(cur.buffer.mapped) + pageOff;
            a.gpu      = cur.buffer.gpuAddress() + pageOff;
            a.resource = cur.buffer.resource.Get();
            a.offset   = pageOff;
            return a;
        }
    }

    const u64 pageBytes = std::max<u64>(alignUp(req + align, 65536ull), minOverflowPageBytes);
    OverflowUploadPage page{};
    page.buffer = createBuffer(pageBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, overflowDebugName);
    const u64 pageOff = alignUp(0ull, align);
    page.offset = pageOff + req;
    TempAllocation a{};
    a.cpu      = static_cast<u8*>(page.buffer.mapped) + pageOff;
    a.gpu      = page.buffer.gpuAddress() + pageOff;
    a.resource = page.buffer.resource.Get();
    a.offset   = pageOff;
    overflowPages.push_back(std::move(page));
    return a;
}

Dx12Context::TempAllocation Dx12Context::allocFrameUpload(u32 frameIdx, u64 sizeBytes, u64 alignment) {
    FRAME_ASSERT(frameIdx < kFramesInFlight);
    FrameCmd& fc = frameCmds_[frameIdx];
    return allocFromRingWithOverflow(
        fc.uploadRing,
        fc.uploadOffset,
        fc.overflowPages,
        sizeBytes,
        alignment,
        16ull * 1024ull * 1024ull,
        L"FrameUploadOverflowPage");
}

Dx12Context::TempAllocation Dx12Context::allocUtilityUpload(u64 sizeBytes, u64 alignment) {
    return allocFromRingWithOverflow(
        utilityUploadRing_,
        utilityUploadOffset_,
        utilityOverflowPages_,
        sizeBytes,
        alignment,
        1ull * 1024ull * 1024ull,
        L"UtilityUploadOverflowPage");
}

u32 Dx12Context::frameOverflowPageCount(u32 frameIdx) const {
    if (frameIdx >= kFramesInFlight) return 0;
    return static_cast<u32>(frameCmds_[frameIdx].overflowPages.size());
}

u64 Dx12Context::frameUploadOffset(u32 frameIdx) const {
    if (frameIdx >= kFramesInFlight) return 0;
    return frameCmds_[frameIdx].uploadOffset;
}

D3D12_BUFFER_BARRIER Dx12Context::makeBufferBarrier(ID3D12Resource* res,
                                                    D3D12_BARRIER_SYNC syncBefore,
                                                    D3D12_BARRIER_SYNC syncAfter,
                                                    D3D12_BARRIER_ACCESS accessBefore,
                                                    D3D12_BARRIER_ACCESS accessAfter) {
    D3D12_BUFFER_BARRIER b{};
    b.SyncBefore   = syncBefore;
    b.SyncAfter    = syncAfter;
    b.AccessBefore = accessBefore;
    b.AccessAfter  = accessAfter;
    b.pResource    = res;
    b.Offset       = 0;
    b.Size         = UINT64_MAX;
    return b;
}

D3D12_TEXTURE_BARRIER Dx12Context::makeTextureBarrier(ID3D12Resource* res,
                                                      D3D12_BARRIER_SYNC syncBefore,
                                                      D3D12_BARRIER_SYNC syncAfter,
                                                      D3D12_BARRIER_ACCESS accessBefore,
                                                      D3D12_BARRIER_ACCESS accessAfter,
                                                      D3D12_BARRIER_LAYOUT layoutBefore,
                                                      D3D12_BARRIER_LAYOUT layoutAfter,
                                                      u32 mipLevel) {
    D3D12_TEXTURE_BARRIER b{};
    b.SyncBefore   = syncBefore;
    b.SyncAfter    = syncAfter;
    b.AccessBefore = accessBefore;
    b.AccessAfter  = accessAfter;
    b.LayoutBefore = layoutBefore;
    b.LayoutAfter  = layoutAfter;
    b.pResource    = res;
    if (mipLevel == kInvalidU32) {
        b.Subresources.IndexOrFirstMipLevel = 0xFFFFFFFFu; // All subresources
    } else {
        b.Subresources.IndexOrFirstMipLevel = mipLevel;
        b.Subresources.NumMipLevels         = 1;
        b.Subresources.FirstArraySlice      = 0;
        b.Subresources.NumArraySlices       = 1;
        b.Subresources.FirstPlane           = 0;
        b.Subresources.NumPlanes            = 1;
    }
    return b;
}

void Dx12Context::emitBarriers(ID3D12GraphicsCommandList7* cmd,
                               std::span<const D3D12_BUFFER_BARRIER> bufBarriers,
                               std::span<const D3D12_TEXTURE_BARRIER> texBarriers) {
    D3D12_BARRIER_GROUP groups[2]{};
    u32 count = 0;
    if (!bufBarriers.empty()) {
        groups[count].Type           = D3D12_BARRIER_TYPE_BUFFER;
        groups[count].NumBarriers    = static_cast<UINT32>(bufBarriers.size());
        groups[count].pBufferBarriers = bufBarriers.data();
        ++count;
    }
    if (!texBarriers.empty()) {
        groups[count].Type            = D3D12_BARRIER_TYPE_TEXTURE;
        groups[count].NumBarriers     = static_cast<UINT32>(texBarriers.size());
        groups[count].pTextureBarriers = texBarriers.data();
        ++count;
    }
    if (count > 0) cmd->Barrier(count, groups);
}

} // namespace frame::gpu
