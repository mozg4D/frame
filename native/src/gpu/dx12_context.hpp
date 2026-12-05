#pragma once

#include "core/types.hpp"

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <D3D12MemAlloc.h>

#include <array>
#include <filesystem>
#include <string>
#include <vector>

// Must be placed once in every executable's main translation unit so Windows loads Agility SDK 621.
#define FRAME_EXPORT_DX12_AGILITY_SDK()                                         \
    extern "C" {                                                                \
    __declspec(dllexport) extern const UINT D3D12SDKVersion = 621;              \
    __declspec(dllexport) extern const char* D3D12SDKPath   = ".\\D3D12\\";     \
    }

namespace frame::gpu {

class StreamlineBridge;

using Microsoft::WRL::ComPtr;

constexpr u32 kFramesInFlight = 2;

void checkHr(HRESULT hr, const char* expr, const char* file, int line);
#define DX_CHECK(expr) ::frame::gpu::checkHr((expr), #expr, __FILE__, __LINE__)

struct GpuCapabilities {
    std::string adapterName;
    u64  dedicatedVramBytes = 0;
    u32  vendorId           = 0;
    u32  deviceId           = 0;
    bool meshShaders        = false;
    bool enhancedBarriers   = false;
    bool raytracing11       = false;
    bool tearingSupported   = false;
    u32  shaderModelMajor   = 0;
    u32  shaderModelMinor   = 0;
};

class DescriptorAllocator {
public:
    void init(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, u32 capacity, bool shaderVisible);
    void shutdown();

    u32 allocate();
    void free(u32 index);

    D3D12_CPU_DESCRIPTOR_HANDLE cpu(u32 index) const;
    D3D12_GPU_DESCRIPTOR_HANDLE gpu(u32 index) const;
    ID3D12DescriptorHeap* heap() const { return heap_.Get(); }
    u32 capacity() const { return capacity_; }

private:
    ComPtr<ID3D12DescriptorHeap> heap_;
    D3D12_CPU_DESCRIPTOR_HANDLE  cpuStart_{};
    D3D12_GPU_DESCRIPTOR_HANDLE  gpuStart_{};
    u32                          increment_ = 0;
    u32                          capacity_  = 0;
    u32                          nextFree_  = 0;
    bool                         shaderVisible_ = false;
    std::vector<u32>             freeList_;
};

struct GpuBuffer {
    ComPtr<ID3D12Resource>       resource;
    ComPtr<D3D12MA::Allocation>  allocation;
    u64                          sizeBytes = 0;
    u32                          srvIndex  = kInvalidU32;
    u32                          uavIndex  = kInvalidU32;
    void*                        mapped    = nullptr;

    D3D12_GPU_VIRTUAL_ADDRESS gpuAddress() const {
        return resource ? resource->GetGPUVirtualAddress() : 0;
    }
    bool valid() const { return resource != nullptr; }
};

struct GpuTexture {
    ComPtr<ID3D12Resource>       resource;
    ComPtr<D3D12MA::Allocation>  allocation;
    DXGI_FORMAT                  format   = DXGI_FORMAT_UNKNOWN;
    u32                          width    = 0;
    u32                          height   = 0;
    u32                          mipLevels = 1;
    u32                          srvIndex = kInvalidU32;
    u32                          uavIndex = kInvalidU32;
    u32                          rtvIndex = kInvalidU32;
    u32                          dsvIndex = kInvalidU32;
    std::vector<u32>             mipSrvIndices;
    std::vector<u32>             mipUavIndices;

    bool valid() const { return resource != nullptr; }
};

// Lightweight GPU pass timestamp profiler
class GpuProfiler {
public:
    static constexpr u32 kMaxTimestamps = 32;

    void init(ID3D12Device* device, ID3D12CommandQueue* queue);
    void shutdown();

    void beginFrame(ID3D12GraphicsCommandList* cmd, u32 frameIdx);
    u32  mark(ID3D12GraphicsCommandList* cmd, u32 frameIdx, const char* label);
    void resolve(ID3D12GraphicsCommandList* cmd, u32 frameIdx);

    // Readback timestamps from the completed frame slot
    void readCompleted(u32 frameIdx);

    struct PassTiming {
        const char* name = "";
        f32         ms   = 0.0f;
    };

    const std::vector<PassTiming>& timings() const { return resolvedTimings_; }
    f32 totalGpuMs() const { return totalGpuMs_; }

private:
    ComPtr<ID3D12QueryHeap> queryHeap_;
    ComPtr<ID3D12Resource>  readbackBuf_;
    u64*                    mapped_ = nullptr;
    f64                     ticksToMs_ = 0.0;

    struct FrameMarks {
        u32 count = 0;
        std::array<const char*, kMaxTimestamps> labels{};
    };
    std::array<FrameMarks, kFramesInFlight> frames_{};
    std::vector<PassTiming> resolvedTimings_;
    f32 totalGpuMs_ = 0.0f;
};

struct Dx12InitOptions {
    bool                  enableDebugLayer    = false;
    bool                  enableGpuValidation = false;
    StreamlineBridge*     streamline          = nullptr; // Optional: already initEarly()'d Streamline bridge
    std::filesystem::path agilitySdkDir;                 // Optional: absolute dir containing Agility SDK 621 D3D12Core.dll
};

class Dx12Context {
public:
    bool init(const Dx12InitOptions& opts);
    void shutdown();

    void waitIdle();
    void waitForFenceValue(u64 value);
    u64  signalDirectQueue();

    // Direct DX12 accessors (no RHI indirection)
    IDXGIFactory7*       factory() const { return factory_.Get(); }
    IDXGIFactory7*       swapChainFactory() const { return proxyFactory_ ? proxyFactory_.Get() : factory_.Get(); }
    IDXGIAdapter4*       adapter() const { return adapter_.Get(); }
    ID3D12Device10*      device() const { return device_.Get(); }
    StreamlineBridge*    streamline() const { return streamline_; }
    ID3D12CommandQueue*  directQueue() const { return directQueue_.Get(); }
    ID3D12CommandQueue*  nativeDirectQueue() const { return nativeDirectQueue_ ? nativeDirectQueue_ : directQueue_.Get(); }
    ID3D12CommandQueue*  computeQueue() const { return computeQueue_.Get(); }
    ID3D12CommandQueue*  copyQueue() const { return copyQueue_.Get(); }
    D3D12MA::Allocator*  allocator() const { return allocator_.Get(); }
    ID3D12RootSignature* globalRootSignature() const { return globalRootSig_.Get(); }

    DescriptorAllocator& bindlessHeap() { return cbvSrvUavHeap_; }
    DescriptorAllocator& rtvHeap()      { return rtvHeap_; }
    DescriptorAllocator& dsvHeap()      { return dsvHeap_; }
    GpuProfiler&         profiler()     { return profiler_; }
    const GpuCapabilities& caps() const { return caps_; }
    const std::string&     lastError() const { return lastError_; }

    // Resource creation helpers
    GpuBuffer createBuffer(u64 sizeBytes,
                           D3D12_HEAP_TYPE heapType,
                           D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE,
                           const wchar_t* debugName = nullptr);

    void createBufferSrv(GpuBuffer& buf, u32 numElements, u32 byteStride, bool rawByteAddress = false);
    void createBufferUav(GpuBuffer& buf, u32 numElements, u32 byteStride, bool rawByteAddress = false);
    u32  createRaytracingAsSrv(D3D12_GPU_VIRTUAL_ADDRESS location, u32 existingSrv = kInvalidU32);
    void destroyBuffer(GpuBuffer& buf);

    GpuTexture createTexture2D(u32 width,
                               u32 height,
                               DXGI_FORMAT format,
                               D3D12_RESOURCE_FLAGS flags,
                               u32 mipLevels = 1,
                               const D3D12_CLEAR_VALUE* clearValue = nullptr,
                               const wchar_t* debugName = nullptr);
    void destroyTexture(GpuTexture& tex);

    // Synchronous upload helpers (for mesh/texture asset initialization)
    void uploadBufferDataSync(GpuBuffer& dstBuffer, u64 dstOffset, const void* data, u64 sizeBytes);
    void uploadTexture2DMipsSync(GpuTexture& dstTex, std::span<const std::span<const u8>> mipRgba8Data);

    // Shader DXIL loader helper
    static std::vector<u8> loadShaderBinary(const std::filesystem::path& path);

    // Frame command list lifecycle (direct queue)
    ID3D12GraphicsCommandList7* beginFrameCommands(u32 frameIdx);
    u64                         submitFrameCommands(u32 frameIdx);

    // Enhanced Barrier convenience wrappers (Agility SDK 621)
    static D3D12_BUFFER_BARRIER makeBufferBarrier(ID3D12Resource* res,
                                                  D3D12_BARRIER_SYNC syncBefore,
                                                  D3D12_BARRIER_SYNC syncAfter,
                                                  D3D12_BARRIER_ACCESS accessBefore,
                                                  D3D12_BARRIER_ACCESS accessAfter);

    static D3D12_TEXTURE_BARRIER makeTextureBarrier(ID3D12Resource* res,
                                                    D3D12_BARRIER_SYNC syncBefore,
                                                    D3D12_BARRIER_SYNC syncAfter,
                                                    D3D12_BARRIER_ACCESS accessBefore,
                                                    D3D12_BARRIER_ACCESS accessAfter,
                                                    D3D12_BARRIER_LAYOUT layoutBefore,
                                                    D3D12_BARRIER_LAYOUT layoutAfter,
                                                    u32 mipLevel = kInvalidU32);

    static void emitBarriers(ID3D12GraphicsCommandList7* cmd,
                             std::span<const D3D12_BUFFER_BARRIER> bufBarriers,
                             std::span<const D3D12_TEXTURE_BARRIER> texBarriers);

    // Per-frame linear constant/upload buffer allocator (reset at beginFrameCommands)
    struct TempAllocation {
        void*                     cpu = nullptr;
        D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
        ID3D12Resource*           resource = nullptr;
        u64                       offset = 0;
    };
    TempAllocation allocFrameUpload(u32 frameIdx, u64 sizeBytes, u64 alignment = 256);

private:
    void createGlobalRootSignature();

    ComPtr<IDXGIFactory7>        factory_;
    ComPtr<IDXGIFactory7>        proxyFactory_;
    ComPtr<IDXGIAdapter4>        adapter_;
    ComPtr<ID3D12DeviceFactory>  deviceFactory_;
    ComPtr<ID3D12Device10>       device_;
    ComPtr<ID3D12Device>         proxyDevice_;
    StreamlineBridge*            streamline_ = nullptr;
    ComPtr<ID3D12CommandQueue>   directQueue_;
    ID3D12CommandQueue*          nativeDirectQueue_ = nullptr; // Non-owning native queue unwrapped from SL proxy directQueue_
    ComPtr<ID3D12CommandQueue>   computeQueue_;
    ComPtr<ID3D12CommandQueue>   copyQueue_;
    ComPtr<D3D12MA::Allocator>   allocator_;
    ComPtr<ID3D12RootSignature>  globalRootSig_;

    ComPtr<ID3D12Fence>          directFence_;
    HANDLE                       fenceEvent_ = nullptr;
    u64                          nextFenceValue_ = 1;

    struct FrameCmd {
        ComPtr<ID3D12CommandAllocator>     allocator;
        ComPtr<ID3D12GraphicsCommandList7> cmdList;
        u64                                fenceValue = 0;
        GpuBuffer                          uploadRing;
        u64                                uploadOffset = 0;
    };
    std::array<FrameCmd, kFramesInFlight> frameCmds_{};

    // Dedicated one-shot upload allocator for sync uploads
    ComPtr<ID3D12CommandAllocator>     uploadAlloc_;
    ComPtr<ID3D12GraphicsCommandList7> uploadCmd_;

    DescriptorAllocator cbvSrvUavHeap_;
    DescriptorAllocator rtvHeap_;
    DescriptorAllocator dsvHeap_;
    GpuProfiler         profiler_;
    GpuCapabilities     caps_{};
    std::string         lastError_;
    bool                initialized_ = false;
};

} // namespace frame::gpu
