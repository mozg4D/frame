#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "gpu/dx12_context.hpp"
#include "gpu/streamline_bridge.hpp"
#include "render/dxr_accel.hpp"
#include "render/visbuf_renderer.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"

#include <array>
#include <atomic>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>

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
    u8                 maxBounces       = 4;
    bool               enableGround     = false;
    bool               showGrid         = true;
    bool               showWireframe    = false;
    bool               showIsoparms     = false;
    bool               enableAtrous     = true;
    u32                maxAccumSamples  = 0u; // 0 = unlimited; >0 stops raytracing once converged while keeping live overlays!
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
    static constexpr u32 kDeferredPsoCount = 4u;

    bool init(gpu::Dx12Context& ctx, const std::filesystem::path& shaderDir, bool deferPsos = false);
    void shutdown();

    void compileDeferredPso(u32 index);
    void ensurePipelines();

    bool isSupported() const { return accel_.isSupported(); }

    // Synchronizes BLASes from uploaded MeshletizedMesh assets sharing VisBufRenderer's MegaVertices[].
    bool syncMeshes(std::span<const MeshletizedMesh> meshes,
                    const VisBufRenderer& visBuf,
                    std::span<const bool> allowUpdateFlags = {},
                    std::span<const u8> activeMeshMask = {});

    // Prunes BLAS VRAM for dead/unreferenced mesh slots without rebuilding surviving BLASes.
    u32  pruneDeadMeshes(std::span<const u8> activeMeshMask);
    bool hasMeshBlas(u32 meshIdx) const { return accel_.hasValidBlas(meshIdx); }

    // In-place ComputeQueue BLAS refit (Morph / Neira / SplinePatch) + invalidates accumulation.
    bool refitMeshBlas(u32 meshIdx, D3D12_GPU_VIRTUAL_ADDRESS vertexVa, u32 vertexCount);

    void resetAccumulation();
    void freeViewport(u32 viewportId, gpu::GpuTexture* takeAccumulation = nullptr);

    // Records TLAS update (only when scene changed!), DXR Path Trace, DLSS-RR/SR or A-Trous denoise,
    // and AgX + Modeling Overlay resolve into `vpTargets.colorTex`.
    // Assumes `visBuf.renderViewport(..., skipShadingAndBlit=true)` has already filled `vpTargets.visBuf`/`depthBuf`
    // and `visBuf.lastFrameConstantsGpu()` for this frame.
    // Returns true if color was produced into `vpTargets.colorTex`; false when skipped (e.g. empty scene / no TLAS).
    bool render(ID3D12GraphicsCommandList7* cmd,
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
    struct PerViewportPtState {
        PathTracerTargets  targets{};
        Mat4f              lastViewProj{};
        Vec3f              lastCamOff{};
        Vec3d              lastGpuOrigin{};
        u64                lastStructRev     = 0;
        u64                lastTransformRev  = 0;
        u64                lastVisRev        = 0;
        u64                lastMatRev        = 0;
        u64                lastLightRev      = 0;
        u64                lastEnvRev        = 0;
        u64                lastMeshRev       = 0;
        u32                lastInstanceCount = 0;
        u32                lastRenderW       = 0;
        u32                lastRenderH       = 0;
        u32                lastOutputW       = 0;
        u32                lastOutputH       = 0;
        PathTracerDenoiser lastDenoiser      = PathTracerDenoiser::AutoDlssRR;
        gpu::DlssQuality   lastDlssQuality   = gpu::DlssQuality::Quality;
        bool               lastGround        = false;
        bool               forceReset        = true;
        u32                sampleIndex       = 0;
        u32                accumulatedSpp    = 0;
    };

    gpu::Dx12Context*     ctx_ = nullptr;
    std::filesystem::path shaderDir_;
    std::mutex            psoMutex_;
    std::array<std::atomic<bool>, 3> psoReady_{};
    DxrAccelManager       accel_;
    std::unordered_map<u32, PerViewportPtState> viewStates_;

    gpu::ComPtr<ID3D12PipelineState> psoPathTrace_;
    gpu::ComPtr<ID3D12PipelineState> psoAtrous_;
    gpu::ComPtr<ID3D12PipelineState> psoResolve_;

    // Shared TLAS tracking (updated at most once per frame across all 4 Quad-View / detached viewports!)
    Vec3d lastTlasGpuOrigin_{};
    u64   lastTlasStructRev_     = 0;
    u64   lastTlasTransformRev_  = 0;
    u64   lastTlasVisRev_        = 0;
    u64   lastTlasMeshRev_       = 0;
    u32   lastTlasInstanceCount_ = 0;
    bool  tlasBuiltOnce_         = false;

    PathTracerStatus status_{};
};

} // namespace frame::render
