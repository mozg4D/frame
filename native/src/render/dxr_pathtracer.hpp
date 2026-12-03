#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "gpu/dx12_context.hpp"
#include "gpu/streamline_bridge.hpp"
#include "render/dxr_accel.hpp"
#include "render/visbuf_renderer.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"

#include <filesystem>
#include <string>

namespace frame::render {

enum class PathTracerDenoiser : u32 {
    AutoDlssRR   = 0, // Use NVIDIA DLSS Ray Reconstruction when available, else Progressive + A-Trous
    DlssSR       = 1, // Use NVIDIA DLSS Super Resolution over Path Tracer
    Progressive  = 2, // Pure unbiased progressive Monte Carlo + low-SPP edge-stopping A-Trous
};

struct PathTracerSettings {
    PathTracerDenoiser denoiser         = PathTracerDenoiser::AutoDlssRR;
    gpu::DlssQuality   dlssQuality      = gpu::DlssQuality::Quality;
    u32                sppPerFrame      = 1;
    u32                maxBounces       = 4;
    bool               enableGround     = true;
    bool               showGrid         = true;
    bool               showWireframe    = false;
    bool               showIsoparms     = false;
    bool               enableAtrous     = true;
    u64                envRevision      = 0;
};

struct PathTracerStatus {
    bool        dxrActive         = false;
    bool        dlssRRActive      = false;
    bool        dlssSRActive      = false;
    u32         renderWidth       = 0;
    u32         renderHeight      = 0;
    u32         outputWidth       = 0;
    u32         outputHeight      = 0;
    u32         accumulatedSpp    = 0;
    u32         sampleIndex       = 0;
    std::string activeDenoiserLabel;
};

struct PathTracerTargets {
    u32  renderW            = 0;
    u32  renderH            = 0;
    u32  outputW            = 0;
    u32  outputH            = 0;
    bool layoutsInitialized = false;

    gpu::GpuTexture noisyHdr;        // R16G16B16A16_FLOAT (renderW x renderH)
    gpu::GpuTexture accumHdr;        // R32G32B32A32_FLOAT (renderW x renderH)
    gpu::GpuTexture atrousTmp;       // R16G16B16A16_FLOAT (renderW x renderH)
    gpu::GpuTexture dlssOut;         // R16G16B16A16_FLOAT (outputW x outputH)
    gpu::GpuTexture diffuseAlbedo;   // R16G16B16A16_FLOAT (renderW x renderH)
    gpu::GpuTexture specularAlbedo;  // R16G16B16A16_FLOAT (renderW x renderH)
    gpu::GpuTexture normalRoughness; // R16G16B16A16_FLOAT (renderW x renderH)
    gpu::GpuTexture ptDepth;         // R32_FLOAT          (renderW x renderH)
    gpu::GpuTexture ptMotion;        // R16G16_FLOAT       (renderW x renderH)
    gpu::GpuTexture specHitDist;     // R16_FLOAT          (renderW x renderH)

    void resize(gpu::Dx12Context& ctx, u32 rW, u32 rH, u32 oW, u32 oH);
    void destroy(gpu::Dx12Context& ctx);
};

// Direct DX12 DXR 1.1 Inline RayQuery Path Tracer + NVIDIA Streamline DLSS-RR / DLSS-SR + Progressive Fallback.
class DxrPathTracer {
public:
    bool init(gpu::Dx12Context& ctx, const std::filesystem::path& shaderDir);
    void shutdown();

    bool isSupported() const { return accel_.isSupported(); }

    // Synchronizes BLASes from uploaded MeshletizedMesh assets sharing VisBufRenderer's MegaVertices[].
    bool syncMeshes(std::span<const MeshletizedMesh> meshes,
                    const VisBufRenderer& visBuf,
                    std::span<const bool> allowUpdateFlags = {});

    // In-place ComputeQueue BLAS refit (Morph / Neira / SplinePatch) + invalidates accumulation.
    bool refitMeshBlas(u32 meshIdx, D3D12_GPU_VIRTUAL_ADDRESS vertexVa, u32 vertexCount);

    void resetAccumulation();

    // Records TLAS update (only when scene changed!), DXR Path Trace, DLSS-RR/SR or A-Trous denoise,
    // and AgX + Modeling Overlay resolve into `vpTargets.colorTex`.
    // Assumes `visBuf.renderViewport(..., skipShadingAndBlit=true)` has already filled `vpTargets.visBuf`/`depthBuf`
    // and `visBuf.lastFrameConstantsGpu()` for this frame.
    void render(ID3D12GraphicsCommandList7* cmd,
                u32 frameIdx,
                ViewportTargets& vpTargets,
                const VisBufRenderer& visBuf,
                const SceneStore& scene,
                const ViewportCamera& camera,
                const PathTracerSettings& settings,
                u32 viewportId = 0);

    const PathTracerStatus& status() const { return status_; }
    const DxrAccelStats&    accelStats() const { return accel_.stats(); }
    DxrAccelManager&        accel() { return accel_; }

    // Deterministic Halton(2,3) jitter matching dxr_pathtrace.slang exactly
    static Vec2f computeHaltonJitterPx(u32 sampleIndex);

private:
    gpu::Dx12Context* ctx_ = nullptr;
    DxrAccelManager   accel_;
    PathTracerTargets ptTargets_;

    gpu::ComPtr<ID3D12PipelineState> psoPathTrace_;
    gpu::ComPtr<ID3D12PipelineState> psoAtrous_;
    gpu::ComPtr<ID3D12PipelineState> psoResolve_;

    // Change-tracking state so cursor hover / selection NEVER restarts accumulation!
    Mat4f              lastViewProj_{};
    Vec3f              lastCamOff_{};
    Vec3d              lastGpuOrigin_{};
    u64                lastStructRev_    = 0;
    u64                lastTransformRev_ = 0;
    u64                lastVisRev_        = 0;
    u64                lastMatRev_        = 0;
    u64                lastLightRev_      = 0;
    u64                lastEnvRev_        = 0;
    u64                lastMeshRev_       = 0;
    u32                lastInstanceCount_ = 0;
    u32                lastRenderW_      = 0;
    u32                lastRenderH_      = 0;
    u32                lastOutputW_      = 0;
    u32                lastOutputH_      = 0;
    PathTracerDenoiser lastDenoiser_     = PathTracerDenoiser::AutoDlssRR;
    gpu::DlssQuality   lastDlssQuality_  = gpu::DlssQuality::Quality;
    bool               lastGround_       = true;
    bool               forceReset_       = true;
    bool               tlasBuiltOnce_    = false;

    u32              sampleIndex_    = 0;
    u32              accumulatedSpp_ = 0;
    PathTracerStatus status_{};
};

} // namespace frame::render
