#pragma once

#include "core/math.hpp"
#include "core/types.hpp"

#include <d3d12.h>
#include <dxgi1_6.h>

#include <filesystem>
#include <string>

namespace sl {
struct FrameToken;
}

namespace frame::gpu {

class Dx12Context;

enum class DlssQuality : u32 {
    Off         = 0,
    DLAA        = 1,
    Quality     = 2,
    Balanced    = 3,
    Performance = 4,
};

inline const char* dlssQualityLabel(DlssQuality q) {
    switch (q) {
    case DlssQuality::Off:         return "Off";
    case DlssQuality::DLAA:        return "DLAA";
    case DlssQuality::Quality:     return "Quality";
    case DlssQuality::Balanced:    return "Balanced";
    case DlssQuality::Performance: return "Perf";
    default:                       return "Off";
    }
}

struct StreamlineCaps {
    bool loaded             = false;
    bool initialized        = false;
    bool dlssSupported      = false;
    bool dlssRRSupported    = false;
    bool reflexSupported    = false;
    bool pclSupported       = false;
    bool dlssGSupported     = false; // Auto-detected on RTX 40/50
    bool reflexLowLatencyOk = false;
    std::string statusSummary;
};

struct DlssCameraParams {
    Mat4f viewCameraRel;          // Column-major World(camera-rel) -> View
    Mat4f projReverseZ;           // Column-major View -> Clip (Reverse-Z)
    Mat4f invProjReverseZ;        // Column-major Clip -> View
    Mat4f prevViewProjCameraRel;  // Column-major previous frame ViewProj (camera-rel)
    Mat4f invViewProjCameraRel;   // Column-major current Clip -> World(camera-rel)
    Vec3f cameraOffsetGpuOrigin;
    Vec3f prevCameraOffsetGpuOrigin;
    Vec3f cameraRight;
    Vec3f cameraUp;
    Vec3f cameraForward;
    f32   nearPlane  = 0.05f;
    f32   farPlane   = 100000.0f;
    f32   fovYRad    = 0.785398f;
    f32   aspect     = 1.7777f;
    Vec2f jitterPx{};             // Pixel-space subpixel jitter offset
    bool  reset      = false;
};

struct DlssRRInputs {
    ID3D12Resource* noisyColor       = nullptr; // Render-res linear HDR radiance (R16G16B16A16_FLOAT)
    ID3D12Resource* outputColor      = nullptr; // Output-res denoised HDR color (R16G16B16A16_FLOAT)
    ID3D12Resource* depth            = nullptr; // Render-res Reverse-Z depth (R32_FLOAT)
    ID3D12Resource* motionVectors    = nullptr; // Render-res UV-space motion vectors (R16G16_FLOAT)
    ID3D12Resource* diffuseAlbedo    = nullptr; // Render-res linear diffuse albedo (R16G16B16A16_FLOAT)
    ID3D12Resource* specularAlbedo   = nullptr; // Render-res EnvBRDFApprox2 specular albedo (R16G16B16A16_FLOAT)
    ID3D12Resource* normalRoughness  = nullptr; // Render-res packed WorldNormal.xyz + LinearRoughness.w (R16G16B16A16_FLOAT)
    ID3D12Resource* specHitDistance  = nullptr; // Optional render-res specular hit distance (R16_FLOAT)

    u32         renderWidth  = 0;
    u32         renderHeight = 0;
    u32         outputWidth  = 0;
    u32         outputHeight = 0;
    DlssQuality quality      = DlssQuality::Quality;
    DlssCameraParams camera{};
};

struct DlssSRInputs {
    ID3D12Resource* inputColor    = nullptr;
    ID3D12Resource* outputColor   = nullptr;
    ID3D12Resource* depth         = nullptr;
    ID3D12Resource* motionVectors = nullptr;
    u32             renderWidth   = 0;
    u32             renderHeight  = 0;
    u32             outputWidth   = 0;
    u32             outputHeight  = 0;
    DlssQuality     quality       = DlssQuality::Quality;
    bool            hdrInput      = true;
    DlssCameraParams camera{};
};

// Dynamic Manual-Hooking NVIDIA Streamline v2.14.16 Bridge:
// - Loads `sl.interposer.dll` dynamically from the executable directory with graceful runtime fallback on non-RTX GPUs.
// - Supports DLSS Ray Reconstruction (DLSS-RR), DLSS Super Resolution (DLSS SR), NVIDIA Reflex + PCL, and RTX 40/50 DLSS-G detection.
// - Uses Manual Hooking (`eUseManualHooking`) so Agility SDK 621, D3D12MA, and Enhanced Barriers run on native ID3D12Device10.
class StreamlineBridge {
public:
    ~StreamlineBridge();

    // Must be called BEFORE creating D3D12 device / swapchain. Safe to call even if SL DLLs are absent.
    bool initEarly(const std::filesystem::path& pluginDir, bool enableVerboseLog = false);

    // Must be called immediately after creating ID3D12Device10 on `adapter`.
    bool attachDevice(IDXGIAdapter4* adapter, ID3D12Device10* nativeDevice);

    // Must be called BEFORE destroying ID3D12Device / IDXGIFactory (after GPU waitIdle and swapchain release!).
    void shutdown();

    // Manual hooking helper: upgrades a base DXGI/D3D12 interface pointer in-place to an SL proxy.
    bool upgradeInterface(void** baseInterface) const;

    // Extracts the underlying native D3D12/DXGI interface pointer from an SL proxy (non-owning; does not AddRef).
    bool getNativeInterface(void* proxyInterface, void** outNativeInterface) const;

    const StreamlineCaps& caps() const { return caps_; }
    bool isReady() const { return caps_.initialized && deviceAttached_; }

    // Per-frame token & Reflex / PCL latency lifecycle
    bool beginFrame(u32 frameIndex, bool runReflexSleep);
    void markSimulationEnd();
    void markRenderSubmitStart();
    void markRenderSubmitEnd();
    void markPresentStart();
    void markPresentEnd();

    // Reflex Low Latency configuration (0=Off, 1=On, 2=On+Boost)
    void setReflexMode(u32 mode);
    u32  reflexMode() const { return reflexMode_; }

    // Queries optimal render dimensions for DLSS-RR or DLSS SR
    bool queryOptimalRenderSize(DlssQuality quality,
                                bool useRayReconstruction,
                                u32 outputW,
                                u32 outputH,
                                u32& outRenderW,
                                u32& outRenderH) const;

    // Evaluates DLSS Ray Reconstruction (DLSS-RR) on `cmd` and restores Frame's bindless heap & global root signature.
    bool evaluateDlssRR(Dx12Context& ctx,
                        ID3D12GraphicsCommandList7* cmd,
                        u32 viewportId,
                        const DlssRRInputs& in);

    // Evaluates DLSS Super Resolution (DLSS SR) on `cmd` and restores Frame's bindless heap & global root signature.
    bool evaluateDlssSR(Dx12Context& ctx,
                        ID3D12GraphicsCommandList7* cmd,
                        u32 viewportId,
                        const DlssSRInputs& in);

    void freeViewportResources(u32 viewportId);

    u64 estimatedDlssRRVramBytes(u32 viewportId) const;

private:
    bool setCommonConstants(u32 viewportId, const DlssCameraParams& cam) const;

    struct Impl;
    Impl*          impl_           = nullptr;
    StreamlineCaps caps_{};
    bool           deviceAttached_ = false;
    u32            reflexMode_     = 1; // Default On
};

} // namespace frame::gpu
