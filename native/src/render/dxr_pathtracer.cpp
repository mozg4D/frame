#include "render/dxr_pathtracer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace frame::render {

namespace {

struct PathTracePush {
    u32 tlasSrv;
    u32 rtMeshDescsSrv;
    u32 dxrIndicesSrv;
    u32 dxrTriMatsSrv;

    u32 noisyHdrUav;
    u32 accumUav;
    u32 diffuseAlbedoUav;
    u32 specularAlbedoUav;

    u32 normalRoughUav;
    u32 ptDepthUav;
    u32 ptMotionUav;
    u32 specHitDistUav;

    u32 renderW;
    u32 renderH;
    u32 sampleIndex;
    u32 flagsAndSpp;
};
static_assert(sizeof(PathTracePush) == 64);

struct ResolvePush {
    u32 hdrInputSrv;
    u32 normalRoughSrv;
    u32 ptDepthSrv;
    u32 diffAlbedoSrv;
    u32 dstUav;
    u32 inW;
    u32 inH;
    u32 outW;
    u32 outH;
    u32 stepSize;
    u32 accumSamples;
    u32 flags;
};
static_assert(sizeof(ResolvePush) == 48);

f32 haltonSeqCpu(u32 index, u32 baseVal) {
    f32 f = 1.0f;
    f32 r = 0.0f;
    u32 i = index;
    while (i > 0u) {
        f /= static_cast<f32>(baseVal);
        r += f * static_cast<f32>(i % baseVal);
        i /= baseVal;
    }
    return r;
}

gpu::GpuTexture createStorageTex(gpu::Dx12Context& ctx, u32 w, u32 h, DXGI_FORMAT fmt, const wchar_t* name) {
    gpu::GpuTexture t = ctx.createTexture2D(w, h, fmt, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, 1, nullptr, name);
    t.srvIndex = ctx.bindlessHeap().allocate();
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format                  = fmt;
    srv.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels     = 1;
    ctx.device()->CreateShaderResourceView(t.resource.Get(), &srv, ctx.bindlessHeap().cpu(t.srvIndex));

    t.uavIndex = ctx.bindlessHeap().allocate();
    D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
    uav.Format        = fmt;
    uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    ctx.device()->CreateUnorderedAccessView(t.resource.Get(), nullptr, &uav, ctx.bindlessHeap().cpu(t.uavIndex));
    return t;
}

bool mat4AlmostEqual(const Mat4f& a, const Mat4f& b, f32 eps = 1e-6f) {
    for (int i = 0; i < 16; ++i) {
        if (std::abs(a.m[i] - b.m[i]) > eps) return false;
    }
    return true;
}

bool vec3AlmostEqual(Vec3f a, Vec3f b, f32 eps = 1e-6f) {
    return std::abs(a.x - b.x) <= eps && std::abs(a.y - b.y) <= eps && std::abs(a.z - b.z) <= eps;
}

} // namespace

// =============================================================================
// PathTracerTargets
// =============================================================================

void PathTracerTargets::destroy(gpu::Dx12Context& ctx) {
    ctx.destroyTexture(noisyHdr);
    ctx.destroyTexture(accumHdr);
    ctx.destroyTexture(atrousTmp);
    ctx.destroyTexture(dlssOut);
    ctx.destroyTexture(diffuseAlbedo);
    ctx.destroyTexture(specularAlbedo);
    ctx.destroyTexture(normalRoughness);
    ctx.destroyTexture(ptDepth);
    ctx.destroyTexture(ptMotion);
    ctx.destroyTexture(specHitDist);
    renderW = renderH = outputW = outputH = 0;
    layoutsInitialized = false;
}

void PathTracerTargets::resize(gpu::Dx12Context& ctx, u32 rW, u32 rH, u32 oW, u32 oH) {
    if (rW == 0 || rH == 0 || oW == 0 || oH == 0) return;
    if (renderW == rW && renderH == rH && outputW == oW && outputH == oH && noisyHdr.valid()) return;

    ctx.waitIdle();
    destroy(ctx);

    renderW = rW;
    renderH = rH;
    outputW = oW;
    outputH = oH;

    noisyHdr        = createStorageTex(ctx, rW, rH, DXGI_FORMAT_R16G16B16A16_FLOAT, L"PtNoisyHdr");
    accumHdr        = createStorageTex(ctx, rW, rH, DXGI_FORMAT_R32G32B32A32_FLOAT, L"PtAccumHdr");
    atrousTmp       = createStorageTex(ctx, rW, rH, DXGI_FORMAT_R16G16B16A16_FLOAT, L"PtAtrousTmp");
    dlssOut         = createStorageTex(ctx, oW, oH, DXGI_FORMAT_R16G16B16A16_FLOAT, L"PtDlssOutHdr");
    diffuseAlbedo   = createStorageTex(ctx, rW, rH, DXGI_FORMAT_R16G16B16A16_FLOAT, L"PtDiffuseAlbedo");
    specularAlbedo  = createStorageTex(ctx, rW, rH, DXGI_FORMAT_R16G16B16A16_FLOAT, L"PtSpecularAlbedo");
    normalRoughness = createStorageTex(ctx, rW, rH, DXGI_FORMAT_R16G16B16A16_FLOAT, L"PtNormalRoughness");
    ptDepth         = createStorageTex(ctx, rW, rH, DXGI_FORMAT_R32_FLOAT,          L"PtReverseZDepth");
    ptMotion        = createStorageTex(ctx, rW, rH, DXGI_FORMAT_R16G16_FLOAT,       L"PtMotionVectors");
    specHitDist     = createStorageTex(ctx, rW, rH, DXGI_FORMAT_R16_FLOAT,          L"PtSpecHitDist");
    layoutsInitialized = false;
}

// =============================================================================
// DxrPathTracer
// =============================================================================

Vec2f DxrPathTracer::computeHaltonJitterPx(u32 sampleIndex) {
    const u32 phase = (sampleIndex % 16u) + 1u;
    return {haltonSeqCpu(phase, 2u) - 0.5f, haltonSeqCpu(phase, 3u) - 0.5f};
}

bool DxrPathTracer::init(gpu::Dx12Context& ctx, const std::filesystem::path& shaderDir) {
    ctx_ = &ctx;
    if (!accel_.init(ctx, shaderDir)) {
        return false;
    }

    auto* dev     = ctx_->device();
    auto* rootSig = ctx_->globalRootSignature();

    auto makeComputePso = [&](const char* dxilName, const wchar_t* debugName) {
        auto bytes = gpu::Dx12Context::loadShaderBinary(shaderDir / dxilName);
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = rootSig;
        desc.CS             = {bytes.data(), bytes.size()};
        gpu::ComPtr<ID3D12PipelineState> pso;
        DX_CHECK(dev->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pso)));
        pso->SetName(debugName);
        return pso;
    };

    psoPathTrace_ = makeComputePso("dxr_pathtrace.dxil",  L"PsoDxrPathTrace");
    psoAtrous_    = makeComputePso("dxr_atrous.dxil",     L"PsoPtAtrousDenoise");
    psoResolve_   = makeComputePso("dxr_resolve.dxil",    L"PsoPtResolveOverlay");
    forceReset_   = true;
    return true;
}

void DxrPathTracer::shutdown() {
    if (!ctx_) return;
    ctx_->waitIdle();
    if (auto* sl = ctx_->streamline(); sl && sl->isReady()) {
        sl->freeViewportResources(0);
    }
    ptTargets_.destroy(*ctx_);
    accel_.shutdown();
    psoPathTrace_.Reset();
    psoAtrous_.Reset();
    psoResolve_.Reset();
    ctx_ = nullptr;
}

bool DxrPathTracer::syncMeshes(std::span<const MeshletizedMesh> meshes,
                               const VisBufRenderer& visBuf,
                               std::span<const bool> allowUpdateFlags) {
    if (!ctx_ || !accel_.isSupported()) return false;
    const bool ok = accel_.buildBlasFromMeshes(meshes, visBuf.verticesBuf(), visBuf.meshVertexBases(), allowUpdateFlags);
    lastMeshRev_   = visBuf.meshUploadRevision();
    tlasBuiltOnce_ = false;
    forceReset_    = true;
    return ok;
}

bool DxrPathTracer::refitMeshBlas(u32 meshIdx, D3D12_GPU_VIRTUAL_ADDRESS vertexVa, u32 vertexCount) {
    if (!ctx_ || !accel_.isSupported()) return false;
    const bool ok = accel_.refitBlasOnComputeQueue(meshIdx, vertexVa, vertexCount);
    if (ok) {
        tlasBuiltOnce_ = false; // Force TLAS rebuild/refit next render
        forceReset_    = true;
    }
    return ok;
}

void DxrPathTracer::resetAccumulation() {
    forceReset_     = true;
    accumulatedSpp_ = 0;
}

void DxrPathTracer::render(ID3D12GraphicsCommandList7* cmd,
                           u32 frameIdx,
                           ViewportTargets& vpTargets,
                           const VisBufRenderer& visBuf,
                           const SceneStore& scene,
                           const ViewportCamera& camera,
                           const PathTracerSettings& settings,
                           u32 viewportId) {
    status_ = PathTracerStatus{};
    const u32 activeInstCount = visBuf.uploadedInstanceCount() > 0 ? visBuf.uploadedInstanceCount() : scene.count();
    if (!ctx_ || !accel_.isSupported() || vpTargets.width == 0 || vpTargets.height == 0 || activeInstCount == 0) {
        return;
    }

    auto& prof = ctx_->profiler();
    auto* sl   = ctx_->streamline();

    const u32 outW = vpTargets.width;
    const u32 outH = vpTargets.height;

    // 1. Decide active denoiser & optimal render resolution (DLSS-RR > DLSS-SR > Progressive + A-Trous)
    // Note: Streamline DLSS motion reprojection assumes perspective; Orthographic uses clean Progressive + A-Trous!
    bool wantDlssRR = !camera.isOrtho() &&
                      (settings.denoiser == PathTracerDenoiser::AutoDlssRR) &&
                      (settings.dlssQuality != gpu::DlssQuality::Off) &&
                      sl && sl->isReady() && sl->caps().dlssRRSupported;
    bool wantDlssSR = !camera.isOrtho() && !wantDlssRR &&
                      (settings.denoiser == PathTracerDenoiser::DlssSR) &&
                      (settings.dlssQuality != gpu::DlssQuality::Off) &&
                      sl && sl->isReady() && sl->caps().dlssSupported;

    u32 renderW = outW;
    u32 renderH = outH;
    if (wantDlssRR) {
        if (!sl->queryOptimalRenderSize(settings.dlssQuality, true, outW, outH, renderW, renderH)) {
            wantDlssRR = false;
            renderW = outW;
            renderH = outH;
        }
    } else if (wantDlssSR) {
        if (!sl->queryOptimalRenderSize(settings.dlssQuality, false, outW, outH, renderW, renderH)) {
            wantDlssSR = false;
            renderW = outW;
            renderH = outH;
        }
    }

    // Resize PT render targets if output or DLSS scale changed (waitIdle + SL free resources safely)
    if (ptTargets_.renderW != renderW || ptTargets_.renderH != renderH ||
        ptTargets_.outputW != outW || ptTargets_.outputH != outH) {
        if (sl && sl->isReady()) {
            ctx_->waitIdle();
            sl->freeViewportResources(viewportId);
        }
        ptTargets_.resize(*ctx_, renderW, renderH, outW, outH);
        forceReset_ = true;
    }

    // 2. Detect scene / camera / settings mutations (cursor hover & selection intentionally excluded!)
    const bool structChanged    = (scene.structureRevision()  != lastStructRev_) ||
                                  (scene.visibilityRevision() != lastVisRev_) ||
                                  (visBuf.meshUploadRevision() != lastMeshRev_) ||
                                  (activeInstCount != lastInstanceCount_);
    const bool originChanged    = (scene.gpuOrigin().x != lastGpuOrigin_.x) ||
                                  (scene.gpuOrigin().y != lastGpuOrigin_.y) ||
                                  (scene.gpuOrigin().z != lastGpuOrigin_.z);
    const bool transformChanged = (scene.transformRevision() != lastTransformRev_) || originChanged;
    const bool matChanged       = (scene.materialRevision()  != lastMatRev_) || (scene.lightRevision() != lastLightRev_) ||
                                  (settings.envRevision != lastEnvRev_);
    const bool camChanged       = !mat4AlmostEqual(camera.viewProjCameraRel(), lastViewProj_) ||
                                  !vec3AlmostEqual(camera.cameraOffsetFromGpuOrigin(), lastCamOff_);
    const bool cfgChanged       = (renderW != lastRenderW_) || (renderH != lastRenderH_) ||
                                  (outW != lastOutputW_) || (outH != lastOutputH_) ||
                                  (settings.denoiser != lastDenoiser_) ||
                                  (settings.dlssQuality != lastDlssQuality_) ||
                                  (settings.enableGround != lastGround_);

    const bool tlasDirty = !tlasBuiltOnce_ || structChanged || transformChanged;
    const bool resetNow  = forceReset_ || structChanged || transformChanged || matChanged || camChanged || cfgChanged;

    if (resetNow) {
        accumulatedSpp_ = 0;
    }

    // 3. Build or refit TLAS only when scene geometry/transforms/visibility actually changed!
    if (tlasDirty) {
        accel_.updateTlas(cmd, visBuf.instancesBuf(), activeInstCount, !tlasBuiltOnce_ || structChanged || originChanged);
        tlasBuiltOnce_ = accel_.hasTlas();
        prof.mark(cmd, frameIdx, "DxrTLAS");
    }
    if (!accel_.hasTlas()) return;

    const u32 spp = std::clamp(settings.sppPerFrame, 1u, 16u);
    const bool useAccum = (!wantDlssRR && !wantDlssSR);
    if (useAccum) {
        accumulatedSpp_ += spp;
    } else {
        accumulatedSpp_ = resetNow ? spp : std::min(accumulatedSpp_ + spp, 9999u);
    }

    const D3D12_BARRIER_LAYOUT prevLayout =
        ptTargets_.layoutsInitialized ? D3D12_BARRIER_LAYOUT_SHADER_RESOURCE : D3D12_BARRIER_LAYOUT_COMMON;
    const D3D12_BARRIER_ACCESS prevAccess =
        ptTargets_.layoutsInitialized ? D3D12_BARRIER_ACCESS_SHADER_RESOURCE : D3D12_BARRIER_ACCESS_COMMON;

    // 4. Transition PT outputs -> UNORDERED_ACCESS & dispatch Hardware DXR 1.1 Path Tracer
    {
        D3D12_TEXTURE_BARRIER prePt[8]{
            gpu::Dx12Context::makeTextureBarrier(ptTargets_.noisyHdr.resource.Get(),        D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING, prevAccess, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, prevLayout, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS),
            gpu::Dx12Context::makeTextureBarrier(ptTargets_.accumHdr.resource.Get(),        D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING, prevAccess, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, prevLayout, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS),
            gpu::Dx12Context::makeTextureBarrier(ptTargets_.diffuseAlbedo.resource.Get(),   D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING, prevAccess, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, prevLayout, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS),
            gpu::Dx12Context::makeTextureBarrier(ptTargets_.specularAlbedo.resource.Get(),  D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING, prevAccess, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, prevLayout, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS),
            gpu::Dx12Context::makeTextureBarrier(ptTargets_.normalRoughness.resource.Get(), D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING, prevAccess, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, prevLayout, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS),
            gpu::Dx12Context::makeTextureBarrier(ptTargets_.ptDepth.resource.Get(),         D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING, prevAccess, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, prevLayout, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS),
            gpu::Dx12Context::makeTextureBarrier(ptTargets_.ptMotion.resource.Get(),        D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING, prevAccess, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, prevLayout, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS),
            gpu::Dx12Context::makeTextureBarrier(ptTargets_.specHitDist.resource.Get(),     D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING, prevAccess, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, prevLayout, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS),
        };
        gpu::Dx12Context::emitBarriers(cmd, {}, prePt);
    }

    PathTracePush ptPush{};
    ptPush.tlasSrv           = accel_.tlasSrvIndex();
    ptPush.rtMeshDescsSrv    = accel_.rtMeshDescsSrv();
    ptPush.dxrIndicesSrv     = accel_.dxrIndicesSrv();
    ptPush.dxrTriMatsSrv     = accel_.dxrTriMatsSrv();
    ptPush.noisyHdrUav       = ptTargets_.noisyHdr.uavIndex;
    ptPush.accumUav          = ptTargets_.accumHdr.uavIndex;
    ptPush.diffuseAlbedoUav  = ptTargets_.diffuseAlbedo.uavIndex;
    ptPush.specularAlbedoUav = ptTargets_.specularAlbedo.uavIndex;
    ptPush.normalRoughUav    = ptTargets_.normalRoughness.uavIndex;
    ptPush.ptDepthUav        = ptTargets_.ptDepth.uavIndex;
    ptPush.ptMotionUav       = ptTargets_.ptMotion.uavIndex;
    ptPush.specHitDistUav    = ptTargets_.specHitDist.uavIndex;
    ptPush.renderW           = renderW;
    ptPush.renderH           = renderH;
    ptPush.sampleIndex       = sampleIndex_;
    ptPush.flagsAndSpp       = (spp & 0xFFu) |
                               (resetNow ? (1u << 8u) : 0u) |
                               (useAccum ? (1u << 9u) : 0u) |
                               (settings.enableGround ? (1u << 10u) : 0u) |
                               ((std::clamp(settings.maxBounces, 2u, 12u) & 0xFFu) << 16u);

    cmd->SetComputeRootConstantBufferView(1, visBuf.lastFrameConstantsGpu());
    cmd->SetPipelineState(psoPathTrace_.Get());
    cmd->SetComputeRoot32BitConstants(0, sizeof(ptPush) / 4, &ptPush, 0);
    cmd->Dispatch((renderW + 7u) / 8u, (renderH + 7u) / 8u, 1u);
    prof.mark(cmd, frameIdx, "DxrPathTrace");

    // Transition all PT outputs -> SHADER_RESOURCE (exact SRV state expected by DLSS-RR / A-Trous / Resolve!)
    {
        D3D12_TEXTURE_BARRIER postPt[8]{
            gpu::Dx12Context::makeTextureBarrier(ptTargets_.noisyHdr.resource.Get(),        D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_ALL_SHADING, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
            gpu::Dx12Context::makeTextureBarrier(ptTargets_.accumHdr.resource.Get(),        D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_ALL_SHADING, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
            gpu::Dx12Context::makeTextureBarrier(ptTargets_.diffuseAlbedo.resource.Get(),   D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_ALL_SHADING, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
            gpu::Dx12Context::makeTextureBarrier(ptTargets_.specularAlbedo.resource.Get(),  D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_ALL_SHADING, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
            gpu::Dx12Context::makeTextureBarrier(ptTargets_.normalRoughness.resource.Get(), D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_ALL_SHADING, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
            gpu::Dx12Context::makeTextureBarrier(ptTargets_.ptDepth.resource.Get(),         D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_ALL_SHADING, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
            gpu::Dx12Context::makeTextureBarrier(ptTargets_.ptMotion.resource.Get(),        D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_ALL_SHADING, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
            gpu::Dx12Context::makeTextureBarrier(ptTargets_.specHitDist.resource.Get(),     D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_ALL_SHADING, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
        };
        gpu::Dx12Context::emitBarriers(cmd, {}, postPt);
    }

    // 5. Denoise / Upscale via NVIDIA Streamline (DLSS-RR or DLSS-SR) OR Progressive + Edge-Stopping A-Trous
    u32 finalHdrSrv = useAccum ? ptTargets_.accumHdr.srvIndex : ptTargets_.noisyHdr.srvIndex;
    u32 finalHdrW   = renderW;
    u32 finalHdrH   = renderH;
    bool dlssRROk   = false;
    bool dlssSROk   = false;

    const Vec2f jitterPx = computeHaltonJitterPx(sampleIndex_);
    gpu::DlssCameraParams slCam{};
    slCam.viewCameraRel             = camera.viewCameraRel();
    slCam.projReverseZ              = camera.projReverseZ();
    slCam.invProjReverseZ           = Mat4f::inverse(camera.projReverseZ());
    slCam.prevViewProjCameraRel     = camera.prevViewProjCameraRel();
    slCam.invViewProjCameraRel      = camera.invViewProjCameraRel();
    slCam.cameraOffsetGpuOrigin     = camera.cameraOffsetFromGpuOrigin();
    slCam.prevCameraOffsetGpuOrigin = camera.prevCameraOffsetFromGpuOrigin();
    slCam.cameraRight               = camera.right();
    slCam.cameraUp                  = camera.up();
    slCam.cameraForward             = camera.forward();
    slCam.nearPlane                 = camera.nearPlane();
    slCam.farPlane                  = 100000.0f;
    slCam.fovYRad                   = camera.fovYRad();
    slCam.aspect                    = static_cast<f32>(outW) / static_cast<f32>(std::max(outH, 1u));
    slCam.jitterPx                  = jitterPx;
    // Reset temporal DLSS history on scene/material/resize/mode changes, NOT on smooth camera orbit!
    slCam.reset                     = forceReset_ || structChanged || matChanged || cfgChanged;

    if (wantDlssRR) {
        auto outToUav = gpu::Dx12Context::makeTextureBarrier(
            ptTargets_.dlssOut.resource.Get(),
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            prevAccess, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS,
            prevLayout, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS);
        gpu::Dx12Context::emitBarriers(cmd, {}, {&outToUav, 1});

        gpu::DlssRRInputs rrIn{};
        rrIn.noisyColor      = ptTargets_.noisyHdr.resource.Get();
        rrIn.outputColor     = ptTargets_.dlssOut.resource.Get();
        rrIn.depth           = ptTargets_.ptDepth.resource.Get();
        rrIn.motionVectors   = ptTargets_.ptMotion.resource.Get();
        rrIn.diffuseAlbedo   = ptTargets_.diffuseAlbedo.resource.Get();
        rrIn.specularAlbedo  = ptTargets_.specularAlbedo.resource.Get();
        rrIn.normalRoughness = ptTargets_.normalRoughness.resource.Get();
        rrIn.specHitDistance = ptTargets_.specHitDist.resource.Get();
        rrIn.renderWidth     = renderW;
        rrIn.renderHeight    = renderH;
        rrIn.outputWidth     = outW;
        rrIn.outputHeight    = outH;
        rrIn.quality         = settings.dlssQuality;
        rrIn.camera          = slCam;

        dlssRROk = sl->evaluateDlssRR(*ctx_, cmd, viewportId, rrIn);
        cmd->SetComputeRootConstantBufferView(1, visBuf.lastFrameConstantsGpu());

        auto outToSrv = gpu::Dx12Context::makeTextureBarrier(
            ptTargets_.dlssOut.resource.Get(),
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
            D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE);
        gpu::Dx12Context::emitBarriers(cmd, {}, {&outToSrv, 1});

        if (dlssRROk) {
            finalHdrSrv = ptTargets_.dlssOut.srvIndex;
            finalHdrW   = outW;
            finalHdrH   = outH;
            prof.mark(cmd, frameIdx, "DLSS-RR");
        }
    } else if (wantDlssSR) {
        auto outToUav = gpu::Dx12Context::makeTextureBarrier(
            ptTargets_.dlssOut.resource.Get(),
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            prevAccess, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS,
            prevLayout, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS);
        gpu::Dx12Context::emitBarriers(cmd, {}, {&outToUav, 1});

        gpu::DlssSRInputs srIn{};
        srIn.inputColor    = ptTargets_.noisyHdr.resource.Get();
        srIn.outputColor   = ptTargets_.dlssOut.resource.Get();
        srIn.depth         = ptTargets_.ptDepth.resource.Get();
        srIn.motionVectors = ptTargets_.ptMotion.resource.Get();
        srIn.renderWidth   = renderW;
        srIn.renderHeight  = renderH;
        srIn.outputWidth   = outW;
        srIn.outputHeight  = outH;
        srIn.quality       = settings.dlssQuality;
        srIn.hdrInput      = true;
        srIn.camera        = slCam;

        dlssSROk = sl->evaluateDlssSR(*ctx_, cmd, viewportId, srIn);
        cmd->SetComputeRootConstantBufferView(1, visBuf.lastFrameConstantsGpu());

        auto outToSrv = gpu::Dx12Context::makeTextureBarrier(
            ptTargets_.dlssOut.resource.Get(),
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
            D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE);
        gpu::Dx12Context::emitBarriers(cmd, {}, {&outToSrv, 1});

        if (dlssSROk) {
            finalHdrSrv = ptTargets_.dlssOut.srvIndex;
            finalHdrW   = outW;
            finalHdrH   = outH;
            prof.mark(cmd, frameIdx, "DLSS-SR");
        }
    }

    // Progressive fallback low-SPP edge-stopping A-Trous spatial filter (2 passes: step 1 & step 2)
    if (!dlssRROk && !dlssSROk && settings.enableAtrous && accumulatedSpp_ <= 20u) {
        // Ensure dlssOut & atrousTmp are in known layouts
        auto tmpToUav = gpu::Dx12Context::makeTextureBarrier(
            ptTargets_.atrousTmp.resource.Get(),
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            prevAccess, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS,
            prevLayout, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS);
        gpu::Dx12Context::emitBarriers(cmd, {}, {&tmpToUav, 1});

        ResolvePush ap{};
        ap.hdrInputSrv    = finalHdrSrv;
        ap.normalRoughSrv = ptTargets_.normalRoughness.srvIndex;
        ap.ptDepthSrv     = ptTargets_.ptDepth.srvIndex;
        ap.diffAlbedoSrv  = ptTargets_.diffuseAlbedo.srvIndex;
        ap.dstUav         = ptTargets_.atrousTmp.uavIndex;
        ap.inW            = renderW;
        ap.inH            = renderH;
        ap.outW           = renderW;
        ap.outH           = renderH;
        ap.stepSize       = 1u;
        ap.accumSamples   = std::max(accumulatedSpp_, 1u);

        cmd->SetPipelineState(psoAtrous_.Get());
        cmd->SetComputeRoot32BitConstants(0, sizeof(ap) / 4, &ap, 0);
        cmd->Dispatch((renderW + 7u) / 8u, (renderH + 7u) / 8u, 1u);

        D3D12_TEXTURE_BARRIER midAt[2]{
            gpu::Dx12Context::makeTextureBarrier(ptTargets_.atrousTmp.resource.Get(), D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
            gpu::Dx12Context::makeTextureBarrier(ptTargets_.noisyHdr.resource.Get(),  D3D12_BARRIER_SYNC_ALL_SHADING,     D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,  D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE,  D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS),
        };
        gpu::Dx12Context::emitBarriers(cmd, {}, midAt);

        ap.hdrInputSrv = ptTargets_.atrousTmp.srvIndex;
        ap.dstUav      = ptTargets_.noisyHdr.uavIndex;
        ap.stepSize    = 2u;
        cmd->SetComputeRoot32BitConstants(0, sizeof(ap) / 4, &ap, 0);
        cmd->Dispatch((renderW + 7u) / 8u, (renderH + 7u) / 8u, 1u);

        auto pongToSrv = gpu::Dx12Context::makeTextureBarrier(
            ptTargets_.noisyHdr.resource.Get(),
            D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
            D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE);
        gpu::Dx12Context::emitBarriers(cmd, {}, {&pongToSrv, 1});

        finalHdrSrv = ptTargets_.noisyHdr.srvIndex;
        prof.mark(cmd, frameIdx, "PtAtrous");
    } else if (!ptTargets_.layoutsInitialized) {
        // Initialize unused helper texture layouts to SHADER_RESOURCE so next frame's prevLayout is always exact
        std::vector<D3D12_TEXTURE_BARRIER> initBars;
        if (!wantDlssRR && !wantDlssSR) {
            initBars.push_back(gpu::Dx12Context::makeTextureBarrier(
                ptTargets_.dlssOut.resource.Get(), D3D12_BARRIER_SYNC_NONE, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_NO_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
                D3D12_BARRIER_LAYOUT_COMMON, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE));
        }
        initBars.push_back(gpu::Dx12Context::makeTextureBarrier(
            ptTargets_.atrousTmp.resource.Get(), D3D12_BARRIER_SYNC_NONE, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_NO_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
            D3D12_BARRIER_LAYOUT_COMMON, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE));
        gpu::Dx12Context::emitBarriers(cmd, {}, initBars);
    }
    if (!ptTargets_.layoutsInitialized && !wantDlssRR && !wantDlssSR && settings.enableAtrous && accumulatedSpp_ <= 20u) {
        auto initDlss = gpu::Dx12Context::makeTextureBarrier(
            ptTargets_.dlssOut.resource.Get(), D3D12_BARRIER_SYNC_NONE, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_NO_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
            D3D12_BARRIER_LAYOUT_COMMON, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE);
        gpu::Dx12Context::emitBarriers(cmd, {}, {&initDlss, 1});
    }
    ptTargets_.layoutsInitialized = true;

    // 6. Final AgX Tonemap + Modeling Overlays (Render+Wire, Selection/Hover Rim, World Grid) -> vpTargets.colorTex
    {
        D3D12_TEXTURE_BARRIER preRes[3]{
            gpu::Dx12Context::makeTextureBarrier(vpTargets.visBuf.resource.Get(),   D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
            gpu::Dx12Context::makeTextureBarrier(vpTargets.depthBuf.resource.Get(), D3D12_BARRIER_SYNC_DEPTH_STENCIL, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
            gpu::Dx12Context::makeTextureBarrier(vpTargets.colorTex.resource.Get(), D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS),
        };
        gpu::Dx12Context::emitBarriers(cmd, {}, preRes);
    }

    ResolvePush rp{};
    rp.hdrInputSrv    = finalHdrSrv;
    rp.normalRoughSrv = ptTargets_.normalRoughness.srvIndex;
    rp.ptDepthSrv     = ptTargets_.ptDepth.srvIndex;
    rp.diffAlbedoSrv  = ptTargets_.diffuseAlbedo.srvIndex;
    rp.dstUav         = vpTargets.colorTex.uavIndex;
    rp.inW            = finalHdrW;
    rp.inH            = finalHdrH;
    rp.outW           = outW;
    rp.outH           = outH;
    rp.stepSize       = 0u;
    rp.accumSamples   = accumulatedSpp_;
    rp.flags          = 1u | (settings.showWireframe ? 2u : 0u) | (settings.showGrid ? 4u : 0u) | (settings.showIsoparms ? 8u : 0u);

    cmd->SetComputeRootConstantBufferView(1, visBuf.lastFrameConstantsGpu());
    cmd->SetPipelineState(psoResolve_.Get());
    cmd->SetComputeRoot32BitConstants(0, sizeof(rp) / 4, &rp, 0);
    cmd->Dispatch((outW + 7u) / 8u, (outH + 7u) / 8u, 1u);

    {
        D3D12_TEXTURE_BARRIER postRes[3]{
            gpu::Dx12Context::makeTextureBarrier(vpTargets.visBuf.resource.Get(),   D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET),
            gpu::Dx12Context::makeTextureBarrier(vpTargets.depthBuf.resource.Get(), D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_DEPTH_STENCIL, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE),
            gpu::Dx12Context::makeTextureBarrier(vpTargets.colorTex.resource.Get(), D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_RENDER_TARGET),
        };
        gpu::Dx12Context::emitBarriers(cmd, {}, postRes);
    }
    prof.mark(cmd, frameIdx, "PtResolve");

    // 7. Update change-tracking and live status telemetry
    lastViewProj_    = camera.viewProjCameraRel();
    lastCamOff_      = camera.cameraOffsetFromGpuOrigin();
    lastGpuOrigin_   = scene.gpuOrigin();
    lastStructRev_   = scene.structureRevision();
    lastTransformRev_ = scene.transformRevision();
    lastVisRev_        = scene.visibilityRevision();
    lastMatRev_        = scene.materialRevision();
    lastLightRev_      = scene.lightRevision();
    lastEnvRev_        = settings.envRevision;
    lastMeshRev_       = visBuf.meshUploadRevision();
    lastInstanceCount_ = activeInstCount;
    lastRenderW_     = renderW;
    lastRenderH_     = renderH;
    lastOutputW_     = outW;
    lastOutputH_     = outH;
    lastDenoiser_    = settings.denoiser;
    lastDlssQuality_ = settings.dlssQuality;
    lastGround_      = settings.enableGround;
    forceReset_      = false;
    ++sampleIndex_;

    status_.dxrActive      = true;
    status_.dlssRRActive   = dlssRROk;
    status_.dlssSRActive   = dlssSROk;
    status_.renderWidth    = renderW;
    status_.renderHeight   = renderH;
    status_.outputWidth    = outW;
    status_.outputHeight   = outH;
    status_.accumulatedSpp = accumulatedSpp_;
    status_.sampleIndex    = sampleIndex_;
    if (dlssRROk) {
        status_.activeDenoiserLabel = std::string("DLSS-RR ") + gpu::dlssQualityLabel(settings.dlssQuality);
    } else if (dlssSROk) {
        status_.activeDenoiserLabel = std::string("DLSS-SR ") + gpu::dlssQualityLabel(settings.dlssQuality);
    } else {
        status_.activeDenoiserLabel = (accumulatedSpp_ <= 20u && settings.enableAtrous) ? "Prog+A-Trous" : "Progressive";
    }
}

} // namespace frame::render
