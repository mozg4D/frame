#include "render/visbuf_renderer.hpp"
#include "render/gpu_spline_patch.hpp"
#include "scene/lighting.hpp"

#include <d3dx12/d3dx12_pipeline_state_stream.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace frame::render {

namespace {

// Must match shaders/common.slang FrameConstants byte-for-byte!
struct alignas(16) GpuFrameConstants {
    Mat4f viewProjCameraRel;
    Mat4f invViewProjCameraRel;
    Mat4f prevViewProjCameraRel;
    Mat4f viewCameraRel;
    Mat4f prevViewCameraRel;

    Vec4f frustumPlanes[6];

    Vec4f cameraOffsetGpuOrigin;
    Vec4f prevCameraOffsetGpuOrigin;
    Vec4f cameraWorldPosFrac;
    Vec4f viewportSize;
    Vec4f hizParams;
    Vec4f projParams;

    u32 counts[4];
    u32 bindless0[4];
    u32 bindless1[4];
    u32 bindless2[4];
    u32 bindless3[4];
    u32 bindless4[4];
};
static_assert(sizeof(GpuFrameConstants) == 608);

struct CullPushConstants {
    u32 drawMeshletsUav;
    u32 largeItemsUav;
    u32 largeItemsSrv;
    u32 countersUav;
    u32 occludedListUav;
    u32 occludedListSrv;
    u32 indirectArgsUav;
    u32 passIndex;
    u32 stageIndex;
    u32 maxOccluded;
    u32 maxLargeItems;
    u32 lodFlags;
    u32 instStart;
    u32 instEnd;
    u32 mlSliceStart;
    u32 mlSliceLimit;
};
static_assert(sizeof(CullPushConstants) == 64);

struct VisMeshPushConstants {
    u32 drawMeshletsSrv;
    u32 countersSrv;
    u32 passIndex;
    u32 pad;
};

struct HizPushConstants {
    u32 srcSrv;
    u32 dstUav;
    u32 srcWidth;
    u32 srcHeight;
    u32 dstWidth;
    u32 dstHeight;
    u32 pad0;
    u32 pad1;
};

struct PickPushConstants {
    u32 pickResultUav;
    u32 cursorX;
    u32 cursorY;
    u32 pad;
};

struct MarqueePushConstants {
    u32 visBufSrv;
    u32 instancesSrv;
    u32 bitsUav;
    u32 outEntitiesUav;
    u32 minX;
    u32 minY;
    u32 maxX;
    u32 maxY;
    u32 instanceCount;
    u32 maxOut;
    u32 wordCount;
    u32 pad0;
};

struct WboitCompositePushConstants {
    u32 accumSrv;
    u32 revealSrv;
    u32 colorUav;
    u32 pad;
};

struct LineMeshPushConstants {
    u32 drawMeshletsSrv;
    u32 countersSrv;
    u32 passIndex;
    u32 flags;
};

struct WorldLinePushConstants {
    u32 lineVertsSrv;
    u32 vertexCount;
    u32 pad0;
    u32 pad1;
};

u32 prevPow2(u32 v) {
    if (v <= 1) return 1;
    u32 p = 1;
    while ((p << 1) <= v) p <<= 1;
    return p;
}

u32 calcMipCount(u32 w, u32 h) {
    u32 m = 1;
    u32 d = std::max(w, h);
    while (d > 1) {
        d >>= 1;
        ++m;
    }
    return m;
}

} // namespace

// =============================================================================
// ViewportTargets
// =============================================================================

void ViewportTargets::destroy(gpu::Dx12Context& ctx) {
    ctx.destroyTexture(visBuf);
    ctx.destroyTexture(depthBuf);
    if (depthRoDsv != kInvalidU32) {
        ctx.deferFreeDsvDescriptor(depthRoDsv);
        depthRoDsv = kInvalidU32;
    }
    ctx.destroyTexture(wireDepthBuf);
    ctx.destroyTexture(hizTex);
    ctx.destroyTexture(colorTex);
    colorInitialized = false;
    ctx.destroyTexture(motionTex);
    ctx.destroyTexture(wboitAccum);
    ctx.destroyTexture(wboitReveal);
    ctx.destroyTexture(bgCacheColor);
    ctx.destroyTexture(bgCacheDepth);
    ctx.destroyTexture(bgCacheVis);
    width = height = hizW = hizH = hizMips = 0;
    hizValid = false;
    hizInitialized = false;
    visBufValid = false;
    visBufCamPoseValid = false;
    bgCacheValid = false;
}

void ViewportTargets::ensureWboitTargets(gpu::Dx12Context& ctx) {
    if (width == 0 || height == 0) return;
    if (wboitAccum.valid() && wboitReveal.valid()) return;
    auto* dev = ctx.device();

    D3D12_CLEAR_VALUE accumClear{};
    accumClear.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    wboitAccum = ctx.createTexture2D(
        width, height, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, 1, &accumClear, L"WboitAccum");
    wboitAccum.rtvIndex = ctx.rtvHeap().allocate();
    dev->CreateRenderTargetView(wboitAccum.resource.Get(), nullptr, ctx.rtvHeap().cpu(wboitAccum.rtvIndex));
    wboitAccum.srvIndex = ctx.bindlessHeap().allocate();
    D3D12_SHADER_RESOURCE_VIEW_DESC aSrv{};
    aSrv.Format                  = DXGI_FORMAT_R16G16B16A16_FLOAT;
    aSrv.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
    aSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    aSrv.Texture2D.MipLevels     = 1;
    dev->CreateShaderResourceView(wboitAccum.resource.Get(), &aSrv, ctx.bindlessHeap().cpu(wboitAccum.srvIndex));

    D3D12_CLEAR_VALUE revClear{};
    revClear.Format   = DXGI_FORMAT_R16_FLOAT;
    revClear.Color[0] = revClear.Color[1] = revClear.Color[2] = revClear.Color[3] = 1.0f;
    wboitReveal = ctx.createTexture2D(
        width, height, DXGI_FORMAT_R16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, 1, &revClear, L"WboitReveal");
    wboitReveal.rtvIndex = ctx.rtvHeap().allocate();
    dev->CreateRenderTargetView(wboitReveal.resource.Get(), nullptr, ctx.rtvHeap().cpu(wboitReveal.rtvIndex));
    wboitReveal.srvIndex = ctx.bindlessHeap().allocate();
    D3D12_SHADER_RESOURCE_VIEW_DESC rSrv{};
    rSrv.Format                  = DXGI_FORMAT_R16_FLOAT;
    rSrv.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
    rSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    rSrv.Texture2D.MipLevels     = 1;
    dev->CreateShaderResourceView(wboitReveal.resource.Get(), &rSrv, ctx.bindlessHeap().cpu(wboitReveal.srvIndex));
}

void ViewportTargets::ensureBgCacheTargets(gpu::Dx12Context& ctx) {
    if (width == 0 || height == 0) return;
    if (bgCacheColor.valid() && bgCacheDepth.valid() && bgCacheVis.valid()) return;
    bgCacheColor = ctx.createTexture2D(
        width, height, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE, 1, nullptr, L"BgCacheColor");
    bgCacheDepth = ctx.createTexture2D(
        width, height, DXGI_FORMAT_R32_TYPELESS, D3D12_RESOURCE_FLAG_NONE, 1, nullptr, L"BgCacheDepth");
    bgCacheVis = ctx.createTexture2D(
        width, height, DXGI_FORMAT_R32G32_UINT, D3D12_RESOURCE_FLAG_NONE, 1, nullptr, L"BgCacheVis");
    bgCacheValid = false;
}

void ViewportTargets::ensureWireDepthTarget(gpu::Dx12Context& ctx) {
    if (width == 0 || height == 0) return;
    if (wireDepthBuf.valid()) return;
    auto* dev = ctx.device();
    D3D12_CLEAR_VALUE depthClear{};
    depthClear.Format               = DXGI_FORMAT_D32_FLOAT;
    depthClear.DepthStencil.Depth   = 0.0f;
    depthClear.DepthStencil.Stencil = 0;
    wireDepthBuf = ctx.createTexture2D(
        width, height, DXGI_FORMAT_R32_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, 1, &depthClear, L"WireDepthBuf");
    wireDepthBuf.dsvIndex = ctx.dsvHeap().allocate();
    D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
    dsv.Format        = DXGI_FORMAT_D32_FLOAT;
    dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    dev->CreateDepthStencilView(wireDepthBuf.resource.Get(), &dsv, ctx.dsvHeap().cpu(wireDepthBuf.dsvIndex));
}

void ViewportTargets::resize(gpu::Dx12Context& ctx, u32 w, u32 h) {
    if (w == 0 || h == 0) return;
    if (width == w && height == h && visBuf.valid()) return;

    ctx.waitIdle();
    destroy(ctx);

    width  = w;
    height = h;
    hizW   = std::max(1u, prevPow2(w));
    hizH   = std::max(1u, prevPow2(h));
    hizMips = calcMipCount(hizW, hizH);

    auto* dev = ctx.device();

    // 1. 64-bit Visibility Buffer (R32G32_UINT)
    D3D12_CLEAR_VALUE visClear{};
    visClear.Format = DXGI_FORMAT_R32G32_UINT;
    visClear.Color[0] = visClear.Color[1] = visClear.Color[2] = visClear.Color[3] = 0.0f;
    visBuf = ctx.createTexture2D(
        w, h, DXGI_FORMAT_R32G32_UINT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, 1, &visClear, L"VisBuf");
    visBuf.rtvIndex = ctx.rtvHeap().allocate();
    dev->CreateRenderTargetView(visBuf.resource.Get(), nullptr, ctx.rtvHeap().cpu(visBuf.rtvIndex));
    visBuf.srvIndex = ctx.bindlessHeap().allocate();
    D3D12_SHADER_RESOURCE_VIEW_DESC visSrv{};
    visSrv.Format                    = DXGI_FORMAT_R32G32_UINT;
    visSrv.ViewDimension             = D3D12_SRV_DIMENSION_TEXTURE2D;
    visSrv.Shader4ComponentMapping   = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    visSrv.Texture2D.MipLevels       = 1;
    dev->CreateShaderResourceView(visBuf.resource.Get(), &visSrv, ctx.bindlessHeap().cpu(visBuf.srvIndex));

    // 2. Reverse-Z Depth Buffer (R32_TYPELESS -> D32_FLOAT DSV + R32_FLOAT SRV)
    D3D12_CLEAR_VALUE depthClear{};
    depthClear.Format               = DXGI_FORMAT_D32_FLOAT;
    depthClear.DepthStencil.Depth   = 0.0f; // Reverse-Z far = 0.0
    depthClear.DepthStencil.Stencil = 0;
    depthBuf = ctx.createTexture2D(
        w, h, DXGI_FORMAT_R32_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, 1, &depthClear, L"DepthBuf");
    depthBuf.dsvIndex = ctx.dsvHeap().allocate();
    D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
    dsv.Format        = DXGI_FORMAT_D32_FLOAT;
    dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    dev->CreateDepthStencilView(depthBuf.resource.Get(), &dsv, ctx.dsvHeap().cpu(depthBuf.dsvIndex));
    depthRoDsv = ctx.dsvHeap().allocate();
    dsv.Flags  = D3D12_DSV_FLAG_READ_ONLY_DEPTH;
    dev->CreateDepthStencilView(depthBuf.resource.Get(), &dsv, ctx.dsvHeap().cpu(depthRoDsv));
    depthBuf.srvIndex = ctx.bindlessHeap().allocate();
    D3D12_SHADER_RESOURCE_VIEW_DESC depthSrv{};
    depthSrv.Format                  = DXGI_FORMAT_R32_FLOAT;
    depthSrv.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
    depthSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    depthSrv.Texture2D.MipLevels     = 1;
    dev->CreateShaderResourceView(depthBuf.resource.Get(), &depthSrv, ctx.bindlessHeap().cpu(depthBuf.srvIndex));

    // 3. Hi-Z Pyramid (R32_FLOAT full mip chain)
    hizTex = ctx.createTexture2D(
        hizW, hizH, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, hizMips, nullptr, L"HiZPyramid");
    hizTex.srvIndex = ctx.bindlessHeap().allocate();
    D3D12_SHADER_RESOURCE_VIEW_DESC fullHizSrv{};
    fullHizSrv.Format                  = DXGI_FORMAT_R32_FLOAT;
    fullHizSrv.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
    fullHizSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    fullHizSrv.Texture2D.MipLevels     = hizMips;
    dev->CreateShaderResourceView(hizTex.resource.Get(), &fullHizSrv, ctx.bindlessHeap().cpu(hizTex.srvIndex));

    hizTex.mipSrvIndices.resize(hizMips);
    hizTex.mipUavIndices.resize(hizMips);
    for (u32 m = 0; m < hizMips; ++m) {
        hizTex.mipSrvIndices[m] = ctx.bindlessHeap().allocate();
        D3D12_SHADER_RESOURCE_VIEW_DESC msrv{};
        msrv.Format                      = DXGI_FORMAT_R32_FLOAT;
        msrv.ViewDimension               = D3D12_SRV_DIMENSION_TEXTURE2D;
        msrv.Shader4ComponentMapping     = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        msrv.Texture2D.MostDetailedMip   = m;
        msrv.Texture2D.MipLevels         = 1;
        dev->CreateShaderResourceView(hizTex.resource.Get(), &msrv, ctx.bindlessHeap().cpu(hizTex.mipSrvIndices[m]));

        hizTex.mipUavIndices[m] = ctx.bindlessHeap().allocate();
        D3D12_UNORDERED_ACCESS_VIEW_DESC muav{};
        muav.Format             = DXGI_FORMAT_R32_FLOAT;
        muav.ViewDimension      = D3D12_UAV_DIMENSION_TEXTURE2D;
        muav.Texture2D.MipSlice = m;
        dev->CreateUnorderedAccessView(hizTex.resource.Get(), nullptr, &muav, ctx.bindlessHeap().cpu(hizTex.mipUavIndices[m]));
    }

    // 4. Shaded Color Output (R8G8B8A8_UNORM UAV + RTV so Native UI can composite directly onto it)
    colorTex = ctx.createTexture2D(
        w, h, DXGI_FORMAT_R8G8B8A8_UNORM,
        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
        1, nullptr, L"ShadedColor");
    colorTex.uavIndex = ctx.bindlessHeap().allocate();
    D3D12_UNORDERED_ACCESS_VIEW_DESC cuav{};
    cuav.Format        = DXGI_FORMAT_R8G8B8A8_UNORM;
    cuav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    dev->CreateUnorderedAccessView(colorTex.resource.Get(), nullptr, &cuav, ctx.bindlessHeap().cpu(colorTex.uavIndex));
    colorTex.rtvIndex = ctx.rtvHeap().allocate();
    dev->CreateRenderTargetView(colorTex.resource.Get(), nullptr, ctx.rtvHeap().cpu(colorTex.rtvIndex));

    // 5. Motion Vectors (R16G16_FLOAT UAV, DLSS-RR ready)
    motionTex = ctx.createTexture2D(
        w, h, DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, 1, nullptr, L"MotionVectors");
    motionTex.uavIndex = ctx.bindlessHeap().allocate();
    D3D12_UNORDERED_ACCESS_VIEW_DESC mvuav{};
    mvuav.Format        = DXGI_FORMAT_R16G16_FLOAT;
    mvuav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    dev->CreateUnorderedAccessView(motionTex.resource.Get(), nullptr, &mvuav, ctx.bindlessHeap().cpu(motionTex.uavIndex));

    hizValid = false;
    hizInitialized = false;
    visBufValid = false;
}

// =============================================================================
// VisBufRenderer
// =============================================================================

bool VisBufRenderer::init(gpu::Dx12Context& ctx, const std::filesystem::path& shaderDir, bool deferSecondaryPsos) {
    ctx_       = &ctx;
    shaderDir_ = shaderDir;
    for (auto& f : deferredReady_) f.store(false, std::memory_order_relaxed);
    createPipelines(shaderDir, deferSecondaryPsos);
    createWorkingBuffers();
    return true;
}

void VisBufRenderer::shutdown() {
    if (!ctx_) return;
    ctx_->waitIdle();

    ctx_->destroyBuffer(meshesBuf_);
    ctx_->destroyBuffer(verticesBuf_);
    ctx_->destroyBuffer(meshletsBuf_);
    ctx_->destroyBuffer(meshletVertsBuf_);
    ctx_->destroyBuffer(meshletTrisBuf_);
    ctx_->destroyBuffer(meshMatTableBuf_);
    ctx_->destroyBuffer(instancesBuf_);
    ctx_->destroyBuffer(lightsBuf_);
    ctx_->destroyBuffer(drawMeshletsBuf_);
    ctx_->destroyBuffer(largeItemsBuf_);
    ctx_->destroyBuffer(occludedListBuf_);
    ctx_->destroyBuffer(countersBuf_);
    ctx_->destroyBuffer(indirectArgsBuf_);
    ctx_->destroyBuffer(zero48Buf_);
    ctx_->destroyBuffer(pickResultBuf_);
    ctx_->destroyBuffer(syncPickReadback_);
    ctx_->destroyBuffer(componentReadback_);
    componentPixels_ = {};
    componentFence_ = 0;
    ctx_->destroyBuffer(colorReadbackBuf_);
    ctx_->destroyBuffer(marqueeBitsBuf_);
    ctx_->destroyBuffer(marqueeOutBuf_);
    ctx_->destroyBuffer(marqueeReadbackBuf_);
    ctx_->destroyBuffer(worldLinesBuf_);
    ctx_->destroyBuffer(perspGuidesBuf_);
    worldLinesCap_ = 0;
    for (auto& rb : readbackBufs_) ctx_->destroyBuffer(rb);

    cmdSigDispatchMesh_.Reset();
    cmdSigDispatchCompute_.Reset();
    psoCullInstances_.Reset();
    psoCullLargeMeshlets_.Reset();
    psoFinalizeIndirect_.Reset();
    psoVisBufMesh_.Reset();
    psoVisBufMeshFiltered_.Reset();
    psoVisBufMeshCutout_.Reset();
    psoVisBufWboit_.Reset();
    psoWboitComposite_.Reset();
    psoLineMeshSeeThrough_.Reset();
    psoLineMeshSolidIso_.Reset();
    psoWorldLinesDepth_.Reset();
    psoWorldLinesNoDepth_.Reset();
    psoHizMip0_.Reset();
    psoHizDownsample_.Reset();
    psoVisBufShade_.Reset();
    psoPick_.Reset();
    psoMarqueeClear_.Reset();
    psoMarqueeSelect_.Reset();
    // Scene-active shader feature flags (cached on upload/sync/material rev -> ZERO cost on 500k opaque orbit!)
    meshMaterialPalettes_.clear();
    meshVertexBases_.clear();
    meshVertexCounts_.clear();
    uploadedMeshDescs_.clear();
    meshCapacity_.clear();
    meshEnd_ = {};
    meshStaticFlags_.clear();
    meshResidentMask_.clear();
    cachedMeshMatKind_.clear();
    cachedCpuInstances_.clear();
    worklistPages_.clear();
    worklistPagesDirty_       = true;
    cachedPagesInstanceCount_ = 0u;

    for (auto& f : deferredReady_) f.store(false, std::memory_order_relaxed);
    shaderDir_.clear();
    ctx_ = nullptr;
}

void VisBufRenderer::compileDeferredPso(u32 index) {
    ensureDeferredPso(index);
}

void VisBufRenderer::ensureDeferredPsos() {
    for (u32 i = 0u; i < kDeferredPsoCount; ++i) ensureDeferredPso(i);
}

void VisBufRenderer::ensureDeferredPso(u32 index) {
    if (index >= kDeferredPsoCount || !ctx_) return;
    if (deferredReady_[index].load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(psoMutex_);
    if (deferredReady_[index].load(std::memory_order_relaxed) || !ctx_) return;

    auto* dev     = ctx_->device();
    auto* rootSig = ctx_->globalRootSignature();

    auto makeComputePso = [&](const char* dxilName, const wchar_t* debugName) {
        auto bytes = gpu::Dx12Context::loadShaderBinary(shaderDir_ / dxilName);
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = rootSig;
        desc.CS             = {bytes.data(), bytes.size()};
        gpu::ComPtr<ID3D12PipelineState> pso;
        DX_CHECK(dev->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pso)));
        pso->SetName(debugName);
        return pso;
    };

    auto makeBaseMeshDesc = [&]() {
        D3DX12_MESH_SHADER_PIPELINE_STATE_DESC psoDesc{};
        psoDesc.pRootSignature                        = rootSig;
        psoDesc.AS                                    = {nullptr, 0};
        psoDesc.BlendState                            = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
        psoDesc.SampleMask                            = UINT_MAX;
        psoDesc.RasterizerState                       = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
        psoDesc.RasterizerState.CullMode              = D3D12_CULL_MODE_NONE;
        psoDesc.RasterizerState.FrontCounterClockwise = TRUE;
        psoDesc.DepthStencilState                     = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
        psoDesc.DepthStencilState.DepthEnable         = TRUE;
        psoDesc.DepthStencilState.DepthWriteMask      = D3D12_DEPTH_WRITE_MASK_ALL;
        psoDesc.DepthStencilState.DepthFunc           = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        psoDesc.PrimitiveTopologyType                 = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        psoDesc.NumRenderTargets                      = 1;
        psoDesc.RTVFormats[0]                         = DXGI_FORMAT_R32G32_UINT;
        psoDesc.DSVFormat                             = DXGI_FORMAT_D32_FLOAT;
        psoDesc.SampleDesc                            = {1, 0};
        return psoDesc;
    };

    switch (index) {
    case 0u: {
        auto msFiltBytes = gpu::Dx12Context::loadShaderBinary(shaderDir_ / "visbuf_ms_filtered.dxil");
        auto psFiltBytes = gpu::Dx12Context::loadShaderBinary(shaderDir_ / "visbuf_ps_filtered.dxil");
        auto psoDesc = makeBaseMeshDesc();
        psoDesc.MS = {msFiltBytes.data(), msFiltBytes.size()};
        psoDesc.PS = {psFiltBytes.data(), psFiltBytes.size()};
        auto psoFiltStream = CD3DX12_PIPELINE_STATE_STREAM2(psoDesc);
        D3D12_PIPELINE_STATE_STREAM_DESC filtStreamDesc{sizeof(psoFiltStream), &psoFiltStream};
        DX_CHECK(dev->CreatePipelineState(&filtStreamDesc, IID_PPV_ARGS(&psoVisBufMeshFiltered_)));
        psoVisBufMeshFiltered_->SetName(L"PsoVisBufDirectMeshShaderFiltered");
        break;
    }
    case 1u: {
        auto msFiltBytes   = gpu::Dx12Context::loadShaderBinary(shaderDir_ / "visbuf_ms_filtered.dxil");
        auto psCutoutBytes = gpu::Dx12Context::loadShaderBinary(shaderDir_ / "visbuf_ps_cutout.dxil");
        auto psoDesc = makeBaseMeshDesc();
        psoDesc.MS = {msFiltBytes.data(), msFiltBytes.size()};
        psoDesc.PS = {psCutoutBytes.data(), psCutoutBytes.size()};
        auto psoCutoutStream = CD3DX12_PIPELINE_STATE_STREAM2(psoDesc);
        D3D12_PIPELINE_STATE_STREAM_DESC cutoutStreamDesc{sizeof(psoCutoutStream), &psoCutoutStream};
        DX_CHECK(dev->CreatePipelineState(&cutoutStreamDesc, IID_PPV_ARGS(&psoVisBufMeshCutout_)));
        psoVisBufMeshCutout_->SetName(L"PsoVisBufDirectMeshShaderCutout");
        break;
    }
    case 2u: {
        auto msFiltBytes  = gpu::Dx12Context::loadShaderBinary(shaderDir_ / "visbuf_ms_filtered.dxil");
        auto psWboitBytes = gpu::Dx12Context::loadShaderBinary(shaderDir_ / "visbuf_ps_wboit.dxil");
        auto wboitDesc = makeBaseMeshDesc();
        wboitDesc.MS = {msFiltBytes.data(), msFiltBytes.size()};
        wboitDesc.PS = {psWboitBytes.data(), psWboitBytes.size()};
        wboitDesc.BlendState.IndependentBlendEnable = TRUE;
        auto& rt0 = wboitDesc.BlendState.RenderTarget[0];
        rt0.BlendEnable           = TRUE;
        rt0.SrcBlend              = D3D12_BLEND_ONE;
        rt0.DestBlend             = D3D12_BLEND_ONE;
        rt0.BlendOp               = D3D12_BLEND_OP_ADD;
        rt0.SrcBlendAlpha         = D3D12_BLEND_ONE;
        rt0.DestBlendAlpha        = D3D12_BLEND_ONE;
        rt0.BlendOpAlpha          = D3D12_BLEND_OP_ADD;
        rt0.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        auto& rt1 = wboitDesc.BlendState.RenderTarget[1];
        rt1.BlendEnable           = TRUE;
        rt1.SrcBlend              = D3D12_BLEND_ZERO;
        rt1.DestBlend             = D3D12_BLEND_INV_SRC_COLOR;
        rt1.BlendOp               = D3D12_BLEND_OP_ADD;
        rt1.SrcBlendAlpha         = D3D12_BLEND_ZERO;
        rt1.DestBlendAlpha        = D3D12_BLEND_INV_SRC_ALPHA;
        rt1.BlendOpAlpha          = D3D12_BLEND_OP_ADD;
        rt1.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        wboitDesc.DepthStencilState.DepthEnable    = TRUE;
        wboitDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        wboitDesc.DepthStencilState.DepthFunc      = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        wboitDesc.NumRenderTargets = 2;
        wboitDesc.RTVFormats[0]    = DXGI_FORMAT_R16G16B16A16_FLOAT;
        wboitDesc.RTVFormats[1]    = DXGI_FORMAT_R16_FLOAT;
        auto wboitStream = CD3DX12_PIPELINE_STATE_STREAM2(wboitDesc);
        D3D12_PIPELINE_STATE_STREAM_DESC wboitStreamDesc{sizeof(wboitStream), &wboitStream};
        DX_CHECK(dev->CreatePipelineState(&wboitStreamDesc, IID_PPV_ARGS(&psoVisBufWboit_)));
        psoVisBufWboit_->SetName(L"PsoVisBufWboit");
        break;
    }
    case 3u:
        psoWboitComposite_ = makeComputePso("visbuf_wboit_composite.dxil", L"PsoWboitComposite");
        break;
    case 4u: {
        auto lineMsBytes = gpu::Dx12Context::loadShaderBinary(shaderDir_ / "line_mesh_ms.dxil");
        auto linePsBytes = gpu::Dx12Context::loadShaderBinary(shaderDir_ / "line_mesh_ps.dxil");
        D3DX12_MESH_SHADER_PIPELINE_STATE_DESC lineDesc{};
        lineDesc.pRootSignature                     = rootSig;
        lineDesc.AS                                 = {nullptr, 0};
        lineDesc.MS                                 = {lineMsBytes.data(), lineMsBytes.size()};
        lineDesc.PS                                 = {linePsBytes.data(), linePsBytes.size()};
        lineDesc.BlendState                         = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
        lineDesc.BlendState.RenderTarget[0].BlendEnable = FALSE;
        lineDesc.SampleMask                         = UINT_MAX;
        lineDesc.RasterizerState                    = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
        lineDesc.RasterizerState.CullMode           = D3D12_CULL_MODE_NONE;
        lineDesc.DepthStencilState                  = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
        lineDesc.DepthStencilState.DepthEnable      = TRUE;
        lineDesc.DepthStencilState.DepthWriteMask   = D3D12_DEPTH_WRITE_MASK_ALL;
        lineDesc.DepthStencilState.DepthFunc        = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        lineDesc.PrimitiveTopologyType              = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
        lineDesc.NumRenderTargets                   = 1;
        lineDesc.RTVFormats[0]                      = DXGI_FORMAT_R8G8B8A8_UNORM;
        lineDesc.DSVFormat                          = DXGI_FORMAT_D32_FLOAT;
        lineDesc.SampleDesc                         = {1, 0};
        auto lineStream = CD3DX12_PIPELINE_STATE_STREAM2(lineDesc);
        D3D12_PIPELINE_STATE_STREAM_DESC lineStreamDesc{sizeof(lineStream), &lineStream};
        DX_CHECK(dev->CreatePipelineState(&lineStreamDesc, IID_PPV_ARGS(&psoLineMeshSeeThrough_)));
        psoLineMeshSeeThrough_->SetName(L"PsoLineMeshSeeThrough");
        break;
    }
    case 5u:
        psoMarqueeClear_ = makeComputePso("marquee_clear.dxil", L"PsoMarqueeClear");
        break;
    case 6u:
        psoMarqueeSelect_ = makeComputePso("marquee_select.dxil", L"PsoMarqueeSelect");
        break;
    }
    deferredReady_[index].store(true, std::memory_order_release);
}

void VisBufRenderer::createPipelines(const std::filesystem::path& shaderDir, bool deferSecondaryPsos) {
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

    psoCullInstances_     = makeComputePso("cull_instances.dxil",      L"PsoCullInstances");
    psoCullLargeMeshlets_ = makeComputePso("cull_large_meshlets.dxil", L"PsoCullLargeMeshlets");
    psoFinalizeIndirect_  = makeComputePso("finalize_indirect.dxil",   L"PsoFinalizeIndirect");
    psoHizMip0_           = makeComputePso("hiz_mip0.dxil",            L"PsoHizMip0");
    psoHizDownsample_     = makeComputePso("hiz_downsample.dxil",      L"PsoHizDownsample");
    psoVisBufShade_       = makeComputePso("visbuf_shade.dxil",        L"PsoVisBufShade");
    psoPick_              = makeComputePso("pick.dxil",                L"PsoPick");

    // 1. Pure Fast-Path Direct Mesh Shader + Visibility Buffer PSO (ZERO material reads, 12B VisPrimOut!)
    auto msBytes = gpu::Dx12Context::loadShaderBinary(shaderDir / "visbuf_ms.dxil");
    auto psBytes = gpu::Dx12Context::loadShaderBinary(shaderDir / "visbuf_ps.dxil");

    D3DX12_MESH_SHADER_PIPELINE_STATE_DESC psoDesc{};
    psoDesc.pRootSignature = rootSig;
    psoDesc.AS             = {nullptr, 0};
    psoDesc.MS             = {msBytes.data(), msBytes.size()};
    psoDesc.PS             = {psBytes.data(), psBytes.size()};

    psoDesc.BlendState                        = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
    psoDesc.SampleMask                        = UINT_MAX;
    psoDesc.RasterizerState                   = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
    psoDesc.RasterizerState.CullMode          = D3D12_CULL_MODE_NONE;
    psoDesc.RasterizerState.FrontCounterClockwise = TRUE;

    psoDesc.DepthStencilState                 = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
    psoDesc.DepthStencilState.DepthEnable     = TRUE;
    psoDesc.DepthStencilState.DepthWriteMask  = D3D12_DEPTH_WRITE_MASK_ALL;
    psoDesc.DepthStencilState.DepthFunc       = D3D12_COMPARISON_FUNC_GREATER_EQUAL; // Reverse-Z!

    psoDesc.PrimitiveTopologyType             = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    psoDesc.NumRenderTargets                  = 1;
    psoDesc.RTVFormats[0]                     = DXGI_FORMAT_R32G32_UINT;
    psoDesc.DSVFormat                         = DXGI_FORMAT_D32_FLOAT;
    psoDesc.SampleDesc                        = {1, 0};

    auto psoStream = CD3DX12_PIPELINE_STATE_STREAM2(psoDesc);
    D3D12_PIPELINE_STATE_STREAM_DESC streamDesc{sizeof(psoStream), &psoStream};
    DX_CHECK(dev->CreatePipelineState(&streamDesc, IID_PPV_ARGS(&psoVisBufMesh_)));
    psoVisBufMesh_->SetName(L"PsoVisBufDirectMeshShader");

    // 5. Native 1px Hardware Line-List Mesh Shader PSO (Solid Classified Cage Isoparms; See-Through deferred)
    {
        auto lineMsBytes = gpu::Dx12Context::loadShaderBinary(shaderDir / "line_mesh_ms.dxil");
        auto linePsBytes = gpu::Dx12Context::loadShaderBinary(shaderDir / "line_mesh_ps.dxil");
        D3DX12_MESH_SHADER_PIPELINE_STATE_DESC lineDesc{};
        lineDesc.pRootSignature = rootSig;
        lineDesc.AS             = {nullptr, 0};
        lineDesc.MS             = {lineMsBytes.data(), lineMsBytes.size()};
        lineDesc.PS             = {linePsBytes.data(), linePsBytes.size()};
        lineDesc.BlendState     = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
        auto& rt0 = lineDesc.BlendState.RenderTarget[0];
        rt0.BlendEnable           = TRUE;
        rt0.SrcBlend              = D3D12_BLEND_SRC_ALPHA;
        rt0.DestBlend             = D3D12_BLEND_INV_SRC_ALPHA;
        rt0.BlendOp               = D3D12_BLEND_OP_ADD;
        rt0.SrcBlendAlpha         = D3D12_BLEND_ONE;
        rt0.DestBlendAlpha        = D3D12_BLEND_INV_SRC_ALPHA;
        rt0.BlendOpAlpha          = D3D12_BLEND_OP_ADD;
        rt0.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        lineDesc.SampleMask              = UINT_MAX;
        lineDesc.RasterizerState         = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
        lineDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        lineDesc.DepthStencilState       = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
        lineDesc.DepthStencilState.DepthEnable    = FALSE;
        lineDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        lineDesc.PrimitiveTopologyType   = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
        lineDesc.NumRenderTargets        = 1;
        lineDesc.RTVFormats[0]           = DXGI_FORMAT_R8G8B8A8_UNORM;
        lineDesc.DSVFormat               = DXGI_FORMAT_UNKNOWN;
        lineDesc.SampleDesc              = {1, 0};

        // Solid+Isoparms classified cage overlay (uses SRV VisBuf+Depth certification inside PS -> zero Z-bias!)
        auto isoStream = CD3DX12_PIPELINE_STATE_STREAM2(lineDesc);
        D3D12_PIPELINE_STATE_STREAM_DESC isoStreamDesc{sizeof(isoStream), &isoStream};
        DX_CHECK(dev->CreatePipelineState(&isoStreamDesc, IID_PPV_ARGS(&psoLineMeshSolidIso_)));
        psoLineMeshSolidIso_->SetName(L"PsoLineMeshSolidIso");
    }

    if (!deferSecondaryPsos) {
        ensureDeferredPsos();
    }

    // 6. 3D Depth-Tested World Line-List PSO (for dangling SplinePatch spans & 3D editable cages)
    {
        auto wlVsBytes = gpu::Dx12Context::loadShaderBinary(shaderDir / "line_world_vs.dxil");
        auto wlPsBytes = gpu::Dx12Context::loadShaderBinary(shaderDir / "line_world_ps.dxil");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC wlDesc{};
        wlDesc.pRootSignature = rootSig;
        wlDesc.VS             = {wlVsBytes.data(), wlVsBytes.size()};
        wlDesc.PS             = {wlPsBytes.data(), wlPsBytes.size()};
        wlDesc.BlendState     = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
        auto& rt0 = wlDesc.BlendState.RenderTarget[0];
        rt0.BlendEnable           = TRUE;
        rt0.SrcBlend              = D3D12_BLEND_SRC_ALPHA;
        rt0.DestBlend             = D3D12_BLEND_INV_SRC_ALPHA;
        rt0.BlendOp               = D3D12_BLEND_OP_ADD;
        rt0.SrcBlendAlpha         = D3D12_BLEND_ONE;
        rt0.DestBlendAlpha        = D3D12_BLEND_INV_SRC_ALPHA;
        rt0.BlendOpAlpha          = D3D12_BLEND_OP_ADD;
        rt0.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        wlDesc.SampleMask         = UINT_MAX;
        wlDesc.RasterizerState    = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
        wlDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        wlDesc.DepthStencilState  = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
        wlDesc.DepthStencilState.DepthEnable    = TRUE;
        wlDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        wlDesc.DepthStencilState.DepthFunc      = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        wlDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
        wlDesc.NumRenderTargets      = 1;
        wlDesc.RTVFormats[0]         = DXGI_FORMAT_R8G8B8A8_UNORM;
        wlDesc.DSVFormat             = DXGI_FORMAT_D32_FLOAT;
        wlDesc.SampleDesc            = {1, 0};
        DX_CHECK(dev->CreateGraphicsPipelineState(&wlDesc, IID_PPV_ARGS(&psoWorldLinesDepth_)));
        psoWorldLinesDepth_->SetName(L"PsoWorldLinesDepth");

        D3D12_GRAPHICS_PIPELINE_STATE_DESC wlNoDepthDesc = wlDesc;
        wlNoDepthDesc.DepthStencilState.DepthEnable = FALSE;
        wlNoDepthDesc.DSVFormat                     = DXGI_FORMAT_UNKNOWN;
        DX_CHECK(dev->CreateGraphicsPipelineState(&wlNoDepthDesc, IID_PPV_ARGS(&psoWorldLinesNoDepth_)));
        psoWorldLinesNoDepth_->SetName(L"PsoWorldLinesNoDepth");
    }

    // Command signatures for ExecuteIndirect(DispatchMesh) and ExecuteIndirect(Dispatch)
    {
        D3D12_INDIRECT_ARGUMENT_DESC arg{};
        arg.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH_MESH;
        D3D12_COMMAND_SIGNATURE_DESC sig{};
        sig.ByteStride       = sizeof(D3D12_DISPATCH_MESH_ARGUMENTS);
        sig.NumArgumentDescs = 1;
        sig.pArgumentDescs   = &arg;
        DX_CHECK(dev->CreateCommandSignature(&sig, nullptr, IID_PPV_ARGS(&cmdSigDispatchMesh_)));
    }
    {
        D3D12_INDIRECT_ARGUMENT_DESC arg{};
        arg.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
        D3D12_COMMAND_SIGNATURE_DESC sig{};
        sig.ByteStride       = sizeof(D3D12_DISPATCH_ARGUMENTS);
        sig.NumArgumentDescs = 1;
        sig.pArgumentDescs   = &arg;
        DX_CHECK(dev->CreateCommandSignature(&sig, nullptr, IID_PPV_ARGS(&cmdSigDispatchCompute_)));
    }
}

void VisBufRenderer::createWorkingBuffers() {
    // 8 bytes per DrawMeshlet * 4M = 32 MB
    drawMeshletsBuf_ = ctx_->createBuffer(
        static_cast<u64>(kMaxDrawMeshlets) * 8ull, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"DrawMeshlets");
    ctx_->createBufferSrv(drawMeshletsBuf_, kMaxDrawMeshlets, 8, false);
    ctx_->createBufferUav(drawMeshletsBuf_, kMaxDrawMeshlets, 8, false);

    // 16 bytes per LargeMeshItem * 256k = 4 MB
    largeItemsBuf_ = ctx_->createBuffer(
        static_cast<u64>(kMaxLargeItems) * 16ull, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"LargeMeshItems");
    ctx_->createBufferSrv(largeItemsBuf_, kMaxLargeItems, 16, false);
    ctx_->createBufferUav(largeItemsBuf_, kMaxLargeItems, 16, false);

    // Occluded retest list (4 MB)
    occludedListBuf_ = ctx_->createBuffer(
        static_cast<u64>(kMaxOccludedList) * sizeof(u32), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"OccludedRetestList");
    ctx_->createBufferSrv(occludedListBuf_, kMaxOccludedList, sizeof(u32), false);
    ctx_->createBufferUav(occludedListBuf_, kMaxOccludedList, sizeof(u32), false);

    // 96-byte raw counters buffer (48B active page [0..44] + 48B frame totals [48..92])
    countersBuf_ = ctx_->createBuffer(
        96, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"CullCounters");
    ctx_->createBufferSrv(countersBuf_, 24, 4, true);
    ctx_->createBufferUav(countersBuf_, 24, 4, true);

    // 80-byte raw ExecuteIndirect args buffer (5 x 16B slots)
    indirectArgsBuf_ = ctx_->createBuffer(
        80, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"IndirectArgs");
    ctx_->createBufferUav(indirectArgsBuf_, 20, 4, true);

    // Static 96-byte zero upload buffer for fast GPU counter reset
    zero48Buf_ = ctx_->createBuffer(96, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, L"Zero96");
    std::memset(zero48Buf_.mapped, 0, 96);

    // 32-byte GPU PickResult buffer + 32-byte sync readback buffer
    pickResultBuf_ = ctx_->createBuffer(
        sizeof(PickResultCpu), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"PickResult");
    ctx_->createBufferUav(pickResultBuf_, 1, sizeof(PickResultCpu), false);
    syncPickReadback_ = ctx_->createBuffer(
        sizeof(PickResultCpu), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, L"SyncPickReadback");

    // One hovered detached pane can share the main frame slot without overwriting its pick or stats.
    for (u32 i = 0; i < gpu::kFramesInFlight; ++i) {
        readbackBufs_[i] = ctx_->createBuffer(kDetachedPickOffset + sizeof(PickResultCpu), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, L"FrameReadback");
        readbackWritten_[i] = false;
        navigation_[i] = {};
        readbackPageCount_[i] = 1u;
    }

    // Dedicated 18-vertex buffer for exact HTML perspective XZ [-1,1]m guide grid + positive 1m RGB axes
    perspGuidesBuf_ = ctx_->createBuffer(
        18ull * sizeof(WorldLineVertex), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, L"PerspGuidesBuf");
    ctx_->createBufferSrv(perspGuidesBuf_, 18u, sizeof(WorldLineVertex), false);

    // Dynamic scene lights & instances buffers (pre-allocate tiny 64-slot instance buffer so empty/isolated scenes clear & shade the CAD grid!)
    ensureInstancesBuffer(1u);
    ensureLightsBuffer(kInitialSceneLights);
    activeLightCount_ = studioLightCount_ = 0;
}

void VisBufRenderer::ensureInstancesBuffer(u32 minCapacity) {
    if (instancesBuf_.valid() && minCapacity <= instanceCapacity_) return;
    if (instancesBuf_.valid()) {
        ctx_->destroyBuffer(instancesBuf_);
    }
    const u32 initialCap = (minCapacity <= 64u && instanceCapacity_ == 0u) ? 64u : 65536u;
    instanceCapacity_ = std::max(minCapacity, std::max(initialCap, instanceCapacity_ * 2u));
    instancesBuf_ = ctx_->createBuffer(
        static_cast<u64>(instanceCapacity_) * sizeof(GpuInstanceData),
        D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_FLAG_NONE,
        L"GpuInstances");
    ctx_->createBufferSrv(instancesBuf_, instanceCapacity_, sizeof(GpuInstanceData), false);
}

void VisBufRenderer::ensureLightsBuffer(u32 minCapacity) {
    if (lightsBuf_.valid() && minCapacity <= lightsCapacity_) return;
    if (lightsBuf_.valid()) {
        ctx_->destroyBuffer(lightsBuf_);
    }
    lightsCapacity_ = std::max(minCapacity, std::max(kInitialSceneLights, lightsCapacity_ * 2u));
    lightsBuf_ = ctx_->createBuffer(
        static_cast<u64>(lightsCapacity_) * sizeof(GpuSceneLight),
        D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_FLAG_NONE,
        L"SceneLights");
    ctx_->createBufferSrv(lightsBuf_, lightsCapacity_, sizeof(GpuSceneLight), false);
}

static u8 packMeshDescriptor(GpuMeshDesc& d, const MeshletizedMesh& m) {
    d.meshletCount        = m.lod0MeshletCount > 0 ? m.lod0MeshletCount : static_cast<u32>(m.meshlets.size());
    d.totalTriangles      = m.totalTriangles;
    d.lod1MeshletOffset   = m.lod1MeshletOffset;
    d.lod1CountAndFlags   = (m.lod1MeshletCount & 0xFFFFu) |
                            (m.isClosedSolid ? kMeshClosedSolidFlag : 0u) |
                            (m.hasAuthoredUv ? kMeshHasAuthoredUvFlag : 0u) |
                            (m.hasCurvatureMask ? kMeshHasCurvatureMaskFlag : 0u) |
                            (m.hasSoftWeights ? kMeshHasSoftWeightsFlag : 0u);
    d.matTableCount       = static_cast<u32>(m.materialTable.size());
    d.curvBendInvMax      = m.curvBendInvMax;
    d.curvGaussInvMax     = m.curvGaussInvMax;
    packMeshUvProjection(m.hasCustomUvProjection, m.uvProjectionMatrix, d);
    u8 sFlags = m.hasSoftWeights ? 1u : 0u;
    for (u32 pt : m.meshletTriangles) {
        if ((pt & kTriHasEdgeMaskBit) != 0u) {
            sFlags |= 2u;
            break;
        }
    }
    return sFlags;
}

void VisBufRenderer::uploadMeshes(std::span<const MeshletizedMesh> meshes, std::span<const u8> activeMeshMask) {
    previewMesh_ = kInvalidU32;
    previewMeshlets_.clear();
    ++pickGeometryRevision_;
    ctx_->waitIdle();
    ctx_->destroyBuffer(meshesBuf_);
    ctx_->destroyBuffer(verticesBuf_);
    ctx_->destroyBuffer(meshletsBuf_);
    ctx_->destroyBuffer(meshletVertsBuf_);
    ctx_->destroyBuffer(meshletTrisBuf_);
    ctx_->destroyBuffer(meshMatTableBuf_);

    std::vector<GpuMeshDesc> allDescs;
    std::vector<GpuVertex>   allVerts;
    std::vector<GpuMeshlet>  allMeshlets;
    std::vector<u32>         allMlVerts;
    std::vector<u32>         allMlTris;
    std::vector<u32>         allMatTable;

    meshCapacity_.assign(meshes.size(), {});
    allDescs.reserve(meshes.size());
    meshVertexBases_.clear();
    meshVertexBases_.reserve(meshes.size());
    meshVertexCounts_.clear();
    meshVertexCounts_.reserve(meshes.size());
    meshMaterialPalettes_.clear();
    meshMaterialPalettes_.reserve(meshes.size());
    meshStaticFlags_.clear();
    meshStaticFlags_.reserve(meshes.size());
    meshResidentMask_.clear();
    meshResidentMask_.reserve(meshes.size());
    for (size_t mi = 0; mi < meshes.size(); ++mi) {
        const auto& m = meshes[mi];
        const bool isSlotActive = activeMeshMask.empty() ||
                                  (mi < activeMeshMask.size() && activeMeshMask[mi] != 0u);
        GpuMeshDesc d{};
        d.vertexBase          = static_cast<u32>(allVerts.size());
        d.meshletBase         = static_cast<u32>(allMeshlets.size());
        d.meshletVertexBase   = static_cast<u32>(allMlVerts.size());
        d.meshletTriangleBase = static_cast<u32>(allMlTris.size());
        d.matTableBase        = static_cast<u32>(allMatTable.size());
        if (!isSlotActive || m.vertices.empty() || m.meshlets.empty()) {
            packMeshUvProjection(false, Mat4d::identity(), d);
            allDescs.push_back(d);
            meshVertexBases_.push_back(d.vertexBase);
            meshVertexCounts_.push_back(0u);
            meshMaterialPalettes_.emplace_back();
            meshStaticFlags_.push_back(0u);
            meshResidentMask_.push_back(0u);
            continue;
        }
        meshVertexBases_.push_back(d.vertexBase);
        meshVertexCounts_.push_back(static_cast<u32>(m.vertices.size()));
        const u8 sFlags = packMeshDescriptor(d, m);
        allDescs.push_back(d);
        meshMaterialPalettes_.push_back(m.materialTable);
        meshCapacity_[mi] = {static_cast<u32>(m.vertices.size()), static_cast<u32>(m.meshlets.size()),
            static_cast<u32>(m.meshletVertices.size()), static_cast<u32>(m.meshletTriangles.size()),
            static_cast<u32>(m.materialTable.size() + m.materialHigh.size())};
        meshStaticFlags_.push_back(sFlags);
        meshResidentMask_.push_back(1u);

        allVerts.insert(allVerts.end(), m.vertices.begin(), m.vertices.end());
        allMeshlets.insert(allMeshlets.end(), m.meshlets.begin(), m.meshlets.end());
        allMlVerts.insert(allMlVerts.end(), m.meshletVertices.begin(), m.meshletVertices.end());
        allMlTris.insert(allMlTris.end(), m.meshletTriangles.begin(), m.meshletTriangles.end());
        allMatTable.insert(allMatTable.end(), m.materialTable.begin(), m.materialTable.end());
        allMatTable.insert(allMatTable.end(), m.materialHigh.begin(), m.materialHigh.end());
    }
    sceneFlagsDirty_ = true;

    meshEnd_ = {static_cast<u32>(allVerts.size()), static_cast<u32>(allMeshlets.size()),
        static_cast<u32>(allMlVerts.size()), static_cast<u32>(allMlTris.size()), static_cast<u32>(allMatTable.size())};
    auto makeAndUpload = [&]<typename T>(gpu::GpuBuffer& buf, const std::vector<T>& vec, const wchar_t* name) {
        // Keep at least half a placement page available per geometry stream.
        // Rounded allocation costs at most one extra page per stream for the scene.
        constexpr u64 page = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
        const u64 size = std::max<u64>(vec.size(), 1) * sizeof(T);
        const u64 spare = std::is_same_v<T, GpuMeshDesc> ? 0 : page / 2;
        const u64 aligned = (size + spare + page - 1) / page * page;
        const auto count = static_cast<u32>(std::min<u64>(aligned / sizeof(T), UINT32_MAX));
        constexpr bool vertices = std::is_same_v<T, GpuVertex>;
        buf = ctx_->createBuffer(static_cast<u64>(count) * sizeof(T), D3D12_HEAP_TYPE_DEFAULT,
                                 vertices ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE, name);
        if constexpr (vertices) ctx_->createBufferUav(buf, count, sizeof(T));
        if (!vec.empty()) {
            ctx_->uploadBufferDataSync(buf, 0, vec.data(), vec.size() * sizeof(T));
        }
        ctx_->createBufferSrv(buf, count, sizeof(T), false);
    };

    makeAndUpload(meshesBuf_,       allDescs,    L"MegaMeshes");
    makeAndUpload(verticesBuf_,     allVerts,    L"MegaVertices");
    makeAndUpload(meshletsBuf_,     allMeshlets, L"MegaMeshlets");
    makeAndUpload(meshletVertsBuf_, allMlVerts,  L"MegaMeshletVerts");
    makeAndUpload(meshletTrisBuf_,  allMlTris,   L"MegaMeshletTris");
    makeAndUpload(meshMatTableBuf_, allMatTable, L"MegaMeshMatTable");
    uploadedMeshDescs_ = std::move(allDescs);
    worklistPagesDirty_ = true;
    ++meshUploadRevision_;

    std::printf("[VisBuf] Uploaded %zu meshes | %zu verts | %zu meshlets | %.2f MB geometry\n",
                meshes.size(),
                allVerts.size(),
                allMeshlets.size(),
                static_cast<f64>(allVerts.size() * sizeof(GpuVertex) +
                                 allMeshlets.size() * sizeof(GpuMeshlet) +
                                 allMlVerts.size() * sizeof(u32) +
                                 allMlTris.size() * sizeof(u32)) / (1024.0 * 1024.0));
}

// Plan every range before staging the first byte. A failed fit requests a
// compact upload. Repeated shrink/grow edits keep their largest resident range.
bool VisBufRenderer::replaceMesh(u32 slot, const MeshletizedMesh& mesh) {
    if (!ctx_ || previewMesh_ != kInvalidU32 || !isMeshResident(slot) ||
        mesh.vertices.empty() || mesh.meshlets.empty()) return false;
    auto desc = uploadedMeshDescs_[slot];
    auto cap = meshCapacity_[slot], end = meshEnd_;
    auto fit = [](const gpu::GpuBuffer& buf, size_t stride, size_t n, u32& base, u32& room, u32& tail) {
        if (n <= room) return true;
        if (base + room != tail) base = tail;
        const u64 stop = u64(base) + n;
        if (stop > buf.sizeBytes / stride || stop > UINT32_MAX) return false;
        tail = static_cast<u32>(stop);
        room = static_cast<u32>(n);
        return true;
    };
    if (!fit(verticesBuf_, sizeof(GpuVertex), mesh.vertices.size(), desc.vertexBase, cap.vertices, end.vertices) ||
        !fit(meshletsBuf_, sizeof(GpuMeshlet), mesh.meshlets.size(), desc.meshletBase, cap.meshlets, end.meshlets) ||
        !fit(meshletVertsBuf_, sizeof(u32), mesh.meshletVertices.size(), desc.meshletVertexBase, cap.links, end.links) ||
        !fit(meshletTrisBuf_, sizeof(u32), mesh.meshletTriangles.size(), desc.meshletTriangleBase, cap.triangles, end.triangles) ||
        !fit(meshMatTableBuf_, sizeof(u32), mesh.materialTable.size() + mesh.materialHigh.size(),
             desc.matTableBase, cap.materials, end.materials)) return false;

    meshStaticFlags_[slot] = packMeshDescriptor(desc, mesh);
    meshMaterialPalettes_[slot] = mesh.materialTable;
    meshVertexBases_[slot] = desc.vertexBase;
    meshVertexCounts_[slot] = static_cast<u32>(mesh.vertices.size());
    meshCapacity_[slot] = cap;
    meshEnd_ = end;
    uploadedMeshDescs_[slot] = desc;
    auto upload = [&]<class T>(gpu::GpuBuffer& dst, u64 start, const std::vector<T>& data) {
        ctx_->queueBufferUpload(dst, start * sizeof(T), data.data(), data.size() * sizeof(T));
    };
    upload(verticesBuf_, desc.vertexBase, mesh.vertices);
    upload(meshletsBuf_, desc.meshletBase, mesh.meshlets);
    upload(meshletVertsBuf_, desc.meshletVertexBase, mesh.meshletVertices);
    upload(meshletTrisBuf_, desc.meshletTriangleBase, mesh.meshletTriangles);
    upload(meshMatTableBuf_, desc.matTableBase, mesh.materialTable);
    upload(meshMatTableBuf_, desc.matTableBase + mesh.materialTable.size(), mesh.materialHigh);
    ctx_->queueBufferUpload(meshesBuf_, u64(slot) * sizeof(desc), &desc, sizeof(desc));
    sceneFlagsDirty_ = worklistPagesDirty_ = true;
    ++meshUploadRevision_;
    ++pickGeometryRevision_;
    return true;
}

// Only meshlets using a changed alias lack a trustworthy cone and sphere.
// Mark those headers once for the gesture. CPU meshlets remain canonical.
bool VisBufRenderer::beginSplinePreview(u32 mi, const RmfRibbonDrag& drag, const MeshletizedMesh& mesh) {
    if (!ctx_ || previewMesh_ != kInvalidU32 || !drag.ready || drag.ranges.empty() ||
        mi >= meshVertexCounts_.size() || mi >= uploadedMeshDescs_.size() || !meshResidentMask_[mi] ||
        meshVertexCounts_[mi] != drag.aliasLimit || verticesBuf_.uavIndex == kInvalidU32 ||
        mesh.vertices.size() != drag.aliasLimit || mesh.lod0MeshletCount != uploadedMeshDescs_[mi].meshletCount ||
        !mesh.lod0MeshletCount || mesh.meshlets.size() < mesh.lod0MeshletCount) return false;
    std::vector<u64> changed((mesh.vertices.size() + 63) / 64);
    for (const auto& [first, count] : drag.ranges) {
        if (u64(first) + count > mesh.vertices.size()) return false;
        for (u32 i = first; i < first + count; ++i) changed[i / 64] |= 1ull << (i % 64);
    }
    previewMeshlets_.clear();
    for (u32 id = 0; id < mesh.lod0MeshletCount; ++id) {
        const GpuMeshlet& m = mesh.meshlets[id];
        if (u64(m.vertexOffset) + m.vertexCount > mesh.meshletVertices.size()) return false;
        for (u32 k = 0; k < m.vertexCount; ++k) {
            const u32 v = mesh.meshletVertices[m.vertexOffset + k];
            if (v >= drag.aliasLimit) return false;
            if (changed[v / 64] & (1ull << (v % 64))) {
                previewMeshlets_.push_back(id);
                break;
            }
        }
    }
    if (previewMeshlets_.empty()) return false;
    previewMesh_ = mi;
    const f32 skip = -1.0f;
    for (const u32 id : previewMeshlets_) {
        const u64 offset = u64(uploadedMeshDescs_[mi].meshletBase + id) * sizeof(GpuMeshlet);
        ctx_->queueBufferUpload(meshletsBuf_, offset + offsetof(GpuMeshlet, boundRadius), &skip, sizeof(skip));
    }
    return true;
}

void VisBufRenderer::drawSplinePreview(ID3D12GraphicsCommandList7* cmd, u32 frame,
                                        Dx12SplinePatchGenerator& generator, const RmfRibbonDrag& drag, bool first) {
    if (previewMesh_ == kInvalidU32) return;
    ++pickGeometryRevision_;
    generator.recordPreview(cmd, frame, drag, verticesBuf_, meshVertexBases_[previewMesh_], first);
}

bool VisBufRenderer::endSplinePreview(const RmfRibbonDrag& drag, std::span<const MeshletizedMesh> meshes) {
    const u32 mi = previewMesh_;
    previewMesh_ = kInvalidU32;
    if (mi == kInvalidU32) return true; // A complete upload already replaced the preview.
    ++pickGeometryRevision_;
    if (mi >= meshes.size() || meshes[mi].vertices.size() != drag.aliasLimit ||
        meshes[mi].meshlets.size() < uploadedMeshDescs_[mi].meshletCount) return false;
    const auto& mesh = meshes[mi];
    for (const auto& [first, count] : drag.ranges) {
        const u64 offset = u64(meshVertexBases_[mi] + first) * sizeof(GpuVertex);
        ctx_->queueBufferUpload(verticesBuf_, offset, mesh.vertices.data() + first, u64(count) * sizeof(GpuVertex));
    }
    for (const u32 id : previewMeshlets_) {
        const u64 offset = u64(uploadedMeshDescs_[mi].meshletBase + id) * sizeof(GpuMeshlet);
        ctx_->queueBufferUpload(meshletsBuf_, offset + offsetof(GpuMeshlet, boundRadius),
                                &mesh.meshlets[id].boundRadius, sizeof(f32));
    }
    previewMeshlets_.clear();
    return true;
}

bool VisBufRenderer::updateMeshVerticesInPlace(u32 meshIdx, const MeshletizedMesh& mesh, bool updateSoftFlag, bool updateMeshletBounds) {
    ++pickGeometryRevision_;
    if (!ctx_ || !verticesBuf_.valid() || meshIdx >= meshVertexBases_.size() || meshIdx >= meshVertexCounts_.size()) {
        return false;
    }
    if (mesh.vertices.size() != meshVertexCounts_[meshIdx]) {
        return false;
    }
    if (!mesh.vertices.empty()) {
        const u64 byteOff = static_cast<u64>(meshVertexBases_[meshIdx]) * sizeof(GpuVertex);
        ctx_->queueBufferUpload(verticesBuf_, byteOff, mesh.vertices.data(), mesh.vertices.size() * sizeof(GpuVertex));
    }
    if (updateMeshletBounds && meshIdx < uploadedMeshDescs_.size() && meshletsBuf_.valid()) {
        const GpuMeshDesc& d = uploadedMeshDescs_[meshIdx];
        const u32 expectedMl = d.meshletCount + (d.lod1CountAndFlags & 0xFFFFu);
        if (!mesh.meshlets.empty() && mesh.meshlets.size() == expectedMl) {
            ctx_->queueBufferUpload(meshletsBuf_,
                                    static_cast<u64>(d.meshletBase) * sizeof(GpuMeshlet),
                                    mesh.meshlets.data(),
                                    mesh.meshlets.size() * sizeof(GpuMeshlet));
        }
    }
    if (meshIdx < uploadedMeshDescs_.size() && meshesBuf_.valid()) {
        GpuMeshDesc nextDesc = uploadedMeshDescs_[meshIdx];
        if (updateSoftFlag) {
            if (mesh.hasSoftWeights) nextDesc.lod1CountAndFlags |= kMeshHasSoftWeightsFlag;
            else                     nextDesc.lod1CountAndFlags &= ~kMeshHasSoftWeightsFlag;
            if (meshIdx < meshStaticFlags_.size()) {
                const u8 prevFlags = meshStaticFlags_[meshIdx];
                if (mesh.hasSoftWeights) meshStaticFlags_[meshIdx] |= 1u;
                else                     meshStaticFlags_[meshIdx] &= ~static_cast<u8>(1u);
                if (meshStaticFlags_[meshIdx] != prevFlags) sceneFlagsDirty_ = true;
            }
        }
        if (mesh.hasAuthoredUv) nextDesc.lod1CountAndFlags |= kMeshHasAuthoredUvFlag;
        else                    nextDesc.lod1CountAndFlags &= ~kMeshHasAuthoredUvFlag;
        nextDesc.curvBendInvMax  = mesh.curvBendInvMax;
        nextDesc.curvGaussInvMax = mesh.curvGaussInvMax;
        packMeshUvProjection(mesh.hasCustomUvProjection, mesh.uvProjectionMatrix, nextDesc);

        if (std::memcmp(&nextDesc, &uploadedMeshDescs_[meshIdx], sizeof(GpuMeshDesc)) != 0) {
            uploadedMeshDescs_[meshIdx] = nextDesc;
            ctx_->queueBufferUpload(meshesBuf_, static_cast<u64>(meshIdx) * sizeof(GpuMeshDesc), &uploadedMeshDescs_[meshIdx], sizeof(GpuMeshDesc));
        }
    }
    return true;
}

bool VisBufRenderer::updateMeshVerticesFromGpuBuffer(u32 meshIdx,
                                                     const gpu::GpuBuffer& srcGpuVertices,
                                                     u32 vertexCount,
                                                     std::span<const GpuMeshlet> updatedMeshlets,
                                                     u64 waitComputeFenceVal) {
    ++pickGeometryRevision_;
    if (!ctx_ || !verticesBuf_.valid() || !srcGpuVertices.valid() ||
        meshIdx >= meshVertexBases_.size() || meshIdx >= meshVertexCounts_.size()) {
        return false;
    }
    if (vertexCount != meshVertexCounts_[meshIdx] ||
        srcGpuVertices.sizeBytes < static_cast<u64>(vertexCount) * sizeof(GpuVertex)) {
        return false;
    }
    if (waitComputeFenceVal > 0 && ctx_->computeFence()) {
        DX_CHECK(ctx_->directQueue()->Wait(ctx_->computeFence(), waitComputeFenceVal));
    }
    if (vertexCount > 0) {
        const u64 byteOff = static_cast<u64>(meshVertexBases_[meshIdx]) * sizeof(GpuVertex);
        ctx_->queueGpuBufferCopy(verticesBuf_, byteOff, srcGpuVertices, 0ull, static_cast<u64>(vertexCount) * sizeof(GpuVertex));
    }
    if (!updatedMeshlets.empty() && meshIdx < uploadedMeshDescs_.size() && meshletsBuf_.valid()) {
        const GpuMeshDesc& d = uploadedMeshDescs_[meshIdx];
        const u32 expectedMl = d.meshletCount + (d.lod1CountAndFlags & 0xFFFFu);
        if (updatedMeshlets.size() == expectedMl) {
            ctx_->queueBufferUpload(meshletsBuf_,
                                    static_cast<u64>(d.meshletBase) * sizeof(GpuMeshlet),
                                    updatedMeshlets.data(),
                                    updatedMeshlets.size() * sizeof(GpuMeshlet));
        }
    }
    return true;
}

bool VisBufRenderer::updateMeshMaterialTableInPlace(u32 mi, const MeshletizedMesh& mesh, bool slotsChanged) {
    if (!ctx_ || !isMeshResident(mi)) return false;
    auto& d = uploadedMeshDescs_[mi];
    const auto& table = mesh.materialTable;
    if (table.size() + mesh.materialHigh.size() > meshCapacity_[mi].materials) return replaceMesh(mi, mesh);
    if (d.matTableCount != table.size()) {
        d.matTableCount = static_cast<u32>(table.size());
        ctx_->queueBufferUpload(meshesBuf_, u64(mi) * sizeof(d), &d, sizeof(d));
    }
    auto upload = [&](gpu::GpuBuffer& dst, u64 start, const std::vector<u32>& words) {
        ctx_->queueBufferUpload(dst, start * sizeof(u32), words.data(), words.size() * sizeof(u32));
    };
    meshMaterialPalettes_[mi] = table;
    upload(meshMatTableBuf_, d.matTableBase, table);
    if (slotsChanged) {
        upload(meshletTrisBuf_, d.meshletTriangleBase, mesh.meshletTriangles);
        upload(meshMatTableBuf_, d.matTableBase + table.size(), mesh.materialHigh);
    }
    ++pickGeometryRevision_;
    sceneFlagsDirty_ = true;
    return true;
}

bool VisBufRenderer::updateMeshUvProjectionInPlace(u32 meshIdx, bool hasCustom, const Mat4d& localProj) {
    if (!ctx_ || !meshesBuf_.valid() || meshIdx >= uploadedMeshDescs_.size()) return false;
    packMeshUvProjection(hasCustom, localProj, uploadedMeshDescs_[meshIdx]);
    ctx_->queueBufferUpload(meshesBuf_, static_cast<u64>(meshIdx) * sizeof(GpuMeshDesc),
                            &uploadedMeshDescs_[meshIdx], sizeof(GpuMeshDesc));
    return true;
}

void VisBufRenderer::renderWorldLinesOverlay(ID3D12GraphicsCommandList7* cmd,
                                             u32 frameIdx,
                                             ViewportTargets& targets,
                                             std::span<const WorldLineVertex> worldLines) {
    if (!ctx_ || !cmd || worldLines.size() < 2u || targets.width == 0 || targets.height == 0) return;
    if (!psoWorldLinesDepth_ || lastFrameConstantsGpu_ == 0ull) return;
    const u32 lvCount = static_cast<u32>(worldLines.size()) & ~1u;
    if (lvCount < 2u) return;

    if (!worldLinesBuf_.valid() || worldLinesCap_ < lvCount) {
        ctx_->destroyBuffer(worldLinesBuf_);
        worldLinesCap_ = std::max({lvCount, worldLinesCap_ * 2u, 4096u});
        worldLinesBuf_ = ctx_->createBuffer(
            static_cast<u64>(worldLinesCap_) * sizeof(WorldLineVertex),
            D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, L"WorldLinesBuf");
        ctx_->createBufferSrv(worldLinesBuf_, worldLinesCap_, sizeof(WorldLineVertex), false);
    }
    const u64 bytes = static_cast<u64>(lvCount) * sizeof(WorldLineVertex);
    auto ul = ctx_->allocFrameUpload(frameIdx, bytes, 16);
    std::memcpy(ul.cpu, worldLines.data(), static_cast<size_t>(bytes));

    auto wlPre = gpu::Dx12Context::makeBufferBarrier(
        worldLinesBuf_.resource.Get(),
        D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY,
        D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_DEST);
    gpu::Dx12Context::emitBarriers(cmd, {&wlPre, 1}, {});
    cmd->CopyBufferRegion(worldLinesBuf_.resource.Get(), 0, ul.resource, ul.offset, bytes);

    auto wlPost = gpu::Dx12Context::makeBufferBarrier(
        worldLinesBuf_.resource.Get(),
        D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_VERTEX_SHADING,
        D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_SHADER_RESOURCE);
    auto depthToRo = gpu::Dx12Context::makeTextureBarrier(
        targets.depthBuf.resource.Get(),
        D3D12_BARRIER_SYNC_DEPTH_STENCIL, D3D12_BARRIER_SYNC_DEPTH_STENCIL,
        D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_READ,
        D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_READ);
    gpu::Dx12Context::emitBarriers(cmd, {&wlPost, 1}, {&depthToRo, 1});

    ID3D12DescriptorHeap* heaps[] = {ctx_->bindlessHeap().heap()};
    cmd->SetDescriptorHeaps(1, heaps);
    cmd->SetGraphicsRootSignature(ctx_->globalRootSignature());
    const VisBufRenderer& visBuf = *this;
    cmd->SetGraphicsRootConstantBufferView(1, visBuf.lastFrameConstantsGpu());

    D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<f32>(targets.width), static_cast<f32>(targets.height), 0.0f, 1.0f};
    D3D12_RECT scissor{0, 0, static_cast<LONG>(targets.width), static_cast<LONG>(targets.height)};
    const D3D12_CPU_DESCRIPTOR_HANDLE colorRtv = ctx_->rtvHeap().cpu(targets.colorTex.rtvIndex);
    const D3D12_CPU_DESCRIPTOR_HANDLE dsvRo    = ctx_->dsvHeap().cpu(targets.depthRoDsv);

    cmd->RSSetViewports(1, &vp);
    cmd->RSSetScissorRects(1, &scissor);
    cmd->OMSetRenderTargets(1, &colorRtv, FALSE, &dsvRo);
    cmd->SetPipelineState(psoWorldLinesDepth_.Get());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
    WorldLinePushConstants wlPush{worldLinesBuf_.srvIndex, lvCount, 0u, 0u};
    cmd->SetGraphicsRoot32BitConstants(0, sizeof(wlPush) / 4, &wlPush, 0);
    cmd->DrawInstanced(lvCount, 1u, 0u, 0u);

    auto depthToWrite = gpu::Dx12Context::makeTextureBarrier(
        targets.depthBuf.resource.Get(),
        D3D12_BARRIER_SYNC_DEPTH_STENCIL, D3D12_BARRIER_SYNC_DEPTH_STENCIL,
        D3D12_BARRIER_ACCESS_DEPTH_STENCIL_READ, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE,
        D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_READ, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE);
    gpu::Dx12Context::emitBarriers(cmd, {}, {&depthToWrite, 1});
}

namespace {
inline u32 packGuideRgba8(f32 r, f32 g, f32 b, f32 a = 1.0f) {
    const u32 rb = static_cast<u32>(std::clamp(std::lround(r * 255.0f), 0l, 255l));
    const u32 gb = static_cast<u32>(std::clamp(std::lround(g * 255.0f), 0l, 255l));
    const u32 bb = static_cast<u32>(std::clamp(std::lround(b * 255.0f), 0l, 255l));
    const u32 ab = static_cast<u32>(std::clamp(std::lround(a * 255.0f), 0l, 255l));
    return rb | (gb << 8u) | (bb << 16u) | (ab << 24u);
}

inline std::array<WorldLineVertex, 18> buildHtmlPerspectiveGuides(Vec3d gpuOrigin) {
    // Exact index.html frameViewportGuides() contract (world mm -> native meters: 1000 mm = 1.0 m):
    // - 6 XZ grid lines on Y = 0 for offset in {-1, 0, +1}, color = [0.21, 0.22, 0.23] * (20 / 29), alpha = 1
    // - 3 positive 1m axes from origin: +X=(0.75,0.25,0.25), +Y=(0.25,0.62,0.32), +Z=(0.30,0.50,0.85)
    constexpr f32 kScale = 20.0f / 29.0f;
    const u32 gridCol = packGuideRgba8(0.21f * kScale, 0.22f * kScale, 0.23f * kScale, 1.0f);
    const u32 axisX   = packGuideRgba8(0.75f, 0.25f, 0.25f, 1.0f);
    const u32 axisY   = packGuideRgba8(0.25f, 0.62f, 0.32f, 1.0f);
    const u32 axisZ   = packGuideRgba8(0.30f, 0.50f, 0.85f, 1.0f);

    std::array<WorldLineVertex, 18> out{};
    size_t idx = 0;
    auto pushLine = [&](Vec3d a, Vec3d b, u32 col) {
        out[idx++] = {Vec3f{static_cast<f32>(a.x - gpuOrigin.x), static_cast<f32>(a.y - gpuOrigin.y), static_cast<f32>(a.z - gpuOrigin.z)}, col};
        out[idx++] = {Vec3f{static_cast<f32>(b.x - gpuOrigin.x), static_cast<f32>(b.y - gpuOrigin.y), static_cast<f32>(b.z - gpuOrigin.z)}, col};
    };
    for (f64 offset : {-1.0, 0.0, 1.0}) {
        pushLine({-1.0, 0.0, offset}, {1.0, 0.0, offset}, gridCol);
        pushLine({offset, 0.0, -1.0}, {offset, 0.0, 1.0}, gridCol);
    }
    pushLine({0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}, axisX);
    pushLine({0.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, axisY);
    pushLine({0.0, 0.0, 0.0}, {0.0, 0.0, 1.0}, axisZ);
    return out;
}
} // namespace

void VisBufRenderer::renderPerspectiveGuidesOverlay(ID3D12GraphicsCommandList7* cmd,
                                                    u32 frameIdx,
                                                    ViewportTargets& targets,
                                                    Vec3d gpuOrigin,
                                                    bool useDepth) {
    if (!ctx_ || !cmd || !perspGuidesBuf_.valid() || targets.width == 0 || targets.height == 0) return;
    if (!psoWorldLinesDepth_ || !psoWorldLinesNoDepth_ || lastFrameConstantsGpu_ == 0ull) return;

    const auto guides = buildHtmlPerspectiveGuides(gpuOrigin);
    const u64 bytes = sizeof(guides);
    auto ul = ctx_->allocFrameUpload(frameIdx, bytes, 16);
    std::memcpy(ul.cpu, guides.data(), static_cast<size_t>(bytes));

    auto pgPre = gpu::Dx12Context::makeBufferBarrier(
        perspGuidesBuf_.resource.Get(),
        D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY,
        D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_DEST);
    gpu::Dx12Context::emitBarriers(cmd, {&pgPre, 1}, {});
    cmd->CopyBufferRegion(perspGuidesBuf_.resource.Get(), 0, ul.resource, ul.offset, bytes);

    auto pgPost = gpu::Dx12Context::makeBufferBarrier(
        perspGuidesBuf_.resource.Get(),
        D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_VERTEX_SHADING,
        D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_SHADER_RESOURCE);
    if (useDepth) {
        auto depthToRo = gpu::Dx12Context::makeTextureBarrier(
            targets.depthBuf.resource.Get(),
            D3D12_BARRIER_SYNC_DEPTH_STENCIL, D3D12_BARRIER_SYNC_DEPTH_STENCIL,
            D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_READ,
            D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_READ);
        gpu::Dx12Context::emitBarriers(cmd, {&pgPost, 1}, {&depthToRo, 1});
    } else {
        gpu::Dx12Context::emitBarriers(cmd, {&pgPost, 1}, {});
    }

    ID3D12DescriptorHeap* heaps[] = {ctx_->bindlessHeap().heap()};
    cmd->SetDescriptorHeaps(1, heaps);
    cmd->SetGraphicsRootSignature(ctx_->globalRootSignature());
    cmd->SetGraphicsRootConstantBufferView(1, lastFrameConstantsGpu_);

    D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<f32>(targets.width), static_cast<f32>(targets.height), 0.0f, 1.0f};
    D3D12_RECT scissor{0, 0, static_cast<LONG>(targets.width), static_cast<LONG>(targets.height)};
    const D3D12_CPU_DESCRIPTOR_HANDLE colorRtv = ctx_->rtvHeap().cpu(targets.colorTex.rtvIndex);
    const D3D12_CPU_DESCRIPTOR_HANDLE dsvRo    = ctx_->dsvHeap().cpu(targets.depthRoDsv);

    cmd->RSSetViewports(1, &vp);
    cmd->RSSetScissorRects(1, &scissor);
    cmd->OMSetRenderTargets(1, &colorRtv, FALSE, useDepth ? &dsvRo : nullptr);
    cmd->SetPipelineState(useDepth ? psoWorldLinesDepth_.Get() : psoWorldLinesNoDepth_.Get());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
    WorldLinePushConstants wlPush{perspGuidesBuf_.srvIndex, 18u, 0u, 0u};
    cmd->SetGraphicsRoot32BitConstants(0, sizeof(wlPush) / 4, &wlPush, 0);
    cmd->DrawInstanced(18u, 1u, 0u, 0u);

    if (useDepth) {
        auto depthToWrite = gpu::Dx12Context::makeTextureBarrier(
            targets.depthBuf.resource.Get(),
            D3D12_BARRIER_SYNC_DEPTH_STENCIL, D3D12_BARRIER_SYNC_DEPTH_STENCIL,
            D3D12_BARRIER_ACCESS_DEPTH_STENCIL_READ, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE,
            D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_READ, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE);
        gpu::Dx12Context::emitBarriers(cmd, {}, {&depthToWrite, 1});
    }
}

u8 VisBufRenderer::classifyInstanceActiveMask(const GpuInstanceData& inst,
                                              const MaterialSystem* materials) const {
    if ((inst.flagsAndMaterial & kEntityVisible) == 0u || inst.meshIndex == kInvalidU32) return 0u;
    u8 mask = 0u; // bit0=trans, bit1=cutout, bit2=curv
    if ((inst.flagsAndMaterial & (kEntityCurvatureBend | kEntityCurvatureGaussian)) != 0u) mask |= 4u;
    if ((inst.flagsAndMaterial & kGpuInstanceOverrideMeshMats) == 0u &&
        inst.meshIndex < cachedMeshMatKind_.size()) mask |= cachedMeshMatKind_[inst.meshIndex];
    if ((inst.flagsAndMaterial & kEntityUseMaterialId) != 0u) {
        if (materials) {
            const u32 mid = (inst.flagsAndMaterial >> 8u) & 0xFFFFFFu;
            if (materials->isMaterialTransparent(mid)) mask |= 1u;
            if (materials->isMaterialCutout(mid))      mask |= 2u;
        }
    } else {
        const u32 inlineMatType = (inst.flagsAndMaterial >> 24u) & 0xFFu;
        if (inlineMatType == 1u) mask |= 1u;
    }
    return mask;
}

void VisBufRenderer::syncInstances(ID3D12GraphicsCommandList7* cmd,
                                   u32 frameIdx,
                                   const std::vector<GpuInstanceData>& cpuInstances,
                                   bool fullUpload,
                                   const std::vector<u32>& dirtySlots,
                                   const MaterialSystem* materials) {
    const u32 count = static_cast<u32>(cpuInstances.size());
    navigation_[frameIdx] = {};
    componentPixels_ = {};
    componentFence_ = 0;
    if (fullUpload || !dirtySlots.empty() || count != uploadedInstanceCount_) ++pickGeometryRevision_;
    uploadedInstanceCount_ = count;
    if (count == 0) {
        if (!cachedCpuInstances_.empty()) {
            cachedCpuInstances_.clear();
            activeTransCount_ = activeCutoutCount_ = activeCurvCount_ = 0u;
            sceneFlagsDirty_ = true;
            worklistPagesDirty_ = true;
        }
        return;
    }

    // Grow instance buffer if needed
    if (!instancesBuf_.valid() || count > instanceCapacity_) {
        ensureInstancesBuffer(count);
        fullUpload = true;
    }

    // Never emit tens/hundreds of thousands of individual CopyBufferRegion commands in one list
    // (can stall the GPU command processor / trigger TDR on bulk edits like Ctrl+A transforms!)
    if (!fullUpload && !dirtySlots.empty() &&
        (dirtySlots.size() > 4096u || dirtySlots.size() * 4u >= count)) {
        fullUpload = true;
    }

    if (fullUpload) {
        cachedCpuInstances_ = cpuInstances;
        sceneFlagsDirty_ = true;
        worklistPagesDirty_ = true;
        const u64 bytes = static_cast<u64>(count) * sizeof(GpuInstanceData);
        auto alloc = ctx_->allocFrameUpload(frameIdx, bytes, 16);
        std::memcpy(alloc.cpu, cpuInstances.data(), static_cast<size_t>(bytes));
        cmd->CopyBufferRegion(instancesBuf_.resource.Get(), 0, alloc.resource, alloc.offset, bytes);

        auto bb = gpu::Dx12Context::makeBufferBarrier(
            instancesBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_COPY,
            D3D12_BARRIER_SYNC_ALL_SHADING,
            D3D12_BARRIER_ACCESS_COPY_DEST,
            D3D12_BARRIER_ACCESS_SHADER_RESOURCE);
        gpu::Dx12Context::emitBarriers(cmd, {&bb, 1}, {});
        return;
    }

    if (!dirtySlots.empty()) {
        const u64 matRev = materials ? materials->syncedRevision() : 0u;
        const bool canIncremental = !sceneFlagsDirty_ &&
                                    (cachedCpuInstances_.size() == cpuInstances.size()) &&
                                    (materials == lastFlagsMaterials_) &&
                                    (matRev == sceneFlagsMatRev_) &&
                                    (cachedMeshMatKind_.size() == meshStaticFlags_.size());
        if (cachedCpuInstances_.size() != cpuInstances.size()) {
            cachedCpuInstances_ = cpuInstances;
            sceneFlagsDirty_ = true;
            worklistPagesDirty_ = true;
        } else if (canIncremental) {
            // O(dirtySlots.size()) incremental active-flag update — ZERO 40 MB full-scene scan on 500k edits/selection!
            for (u32 slot : dirtySlots) {
                if (slot >= cpuInstances.size()) continue;
                const u32 oldMeshIdx = cachedCpuInstances_[slot].meshIndex;
                const u32 oldVisBit  = cachedCpuInstances_[slot].flagsAndMaterial & 1u;
                const u8 oldM = classifyInstanceActiveMask(cachedCpuInstances_[slot], materials);
                cachedCpuInstances_[slot] = cpuInstances[slot];
                if (cachedCpuInstances_[slot].meshIndex != oldMeshIdx ||
                    (cachedCpuInstances_[slot].flagsAndMaterial & 1u) != oldVisBit) {
                    worklistPagesDirty_ = true;
                }
                const u8 newM = classifyInstanceActiveMask(cachedCpuInstances_[slot], materials);
                if (oldM != newM) {
                    if ((oldM & 1u) != (newM & 1u)) {
                        if (newM & 1u) ++activeTransCount_;
                        else if (activeTransCount_ > 0u) --activeTransCount_;
                    }
                    if ((oldM & 2u) != (newM & 2u)) {
                        if (newM & 2u) ++activeCutoutCount_;
                        else if (activeCutoutCount_ > 0u) --activeCutoutCount_;
                    }
                    if ((oldM & 4u) != (newM & 4u)) {
                        if (newM & 4u) ++activeCurvCount_;
                        else if (activeCurvCount_ > 0u) --activeCurvCount_;
                    }
                }
            }
            sceneHasActiveTransparent_ = (activeTransCount_ > 0u);
            sceneHasActiveCutout_      = (activeCutoutCount_ > 0u);
            sceneHasActiveCurvature_   = (activeCurvCount_ > 0u);
        } else {
            for (u32 slot : dirtySlots) {
                if (slot < cpuInstances.size()) cachedCpuInstances_[slot] = cpuInstances[slot];
            }
            sceneFlagsDirty_ = true;
            worklistPagesDirty_ = true;
        }
        // Upload ONLY dirty instances (usually 1..100 objects = a few KB!)
        const u64 bytes = static_cast<u64>(dirtySlots.size()) * sizeof(GpuInstanceData);
        auto alloc = ctx_->allocFrameUpload(frameIdx, bytes, 16);
        auto* dst = static_cast<GpuInstanceData*>(alloc.cpu);
        for (size_t i = 0; i < dirtySlots.size(); ++i) {
            dst[i] = cpuInstances[dirtySlots[i]];
        }
        for (size_t i = 0; i < dirtySlots.size(); ++i) {
            cmd->CopyBufferRegion(
                instancesBuf_.resource.Get(),
                static_cast<u64>(dirtySlots[i]) * sizeof(GpuInstanceData),
                alloc.resource,
                alloc.offset + static_cast<u64>(i) * sizeof(GpuInstanceData),
                sizeof(GpuInstanceData));
        }

        auto bb = gpu::Dx12Context::makeBufferBarrier(
            instancesBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_COPY,
            D3D12_BARRIER_SYNC_ALL_SHADING,
            D3D12_BARRIER_ACCESS_COPY_DEST,
            D3D12_BARRIER_ACCESS_SHADER_RESOURCE);
        gpu::Dx12Context::emitBarriers(cmd, {&bb, 1}, {});
    }
}

void VisBufRenderer::refreshSceneActiveFlags(const MaterialSystem* materials) {
    const u64 matRev = materials ? materials->syncedRevision() : 0u;
    if (!sceneFlagsDirty_ && materials == lastFlagsMaterials_ && matRev == sceneFlagsMatRev_) return;

    sceneFlagsDirty_          = false;
    lastFlagsMaterials_       = materials;
    sceneFlagsMatRev_         = matRev;
    activeTransCount_         = 0u;
    activeCutoutCount_        = 0u;
    activeCurvCount_          = 0u;
    sceneHasActiveTransparent_ = false;
    sceneHasActiveCutout_      = false;
    sceneHasActiveCurvature_   = false;
    sceneHasSoftSelection_     = false;
    sceneHasClassifiedEdges_   = false;

    const size_t meshCount = meshStaticFlags_.size();
    cachedMeshMatKind_.assign(meshCount, 0u); // bit0=trans, bit1=cutout
    if (materials) {
        for (size_t m = 0; m < meshCount; ++m) {
            if ((meshStaticFlags_[m] & 1u) != 0u) sceneHasSoftSelection_ = true;
            if ((meshStaticFlags_[m] & 2u) != 0u) sceneHasClassifiedEdges_ = true;
            for (u32 mid : meshMaterialPalettes_[m]) {
                if (materials->isMaterialTransparent(mid)) cachedMeshMatKind_[m] |= 1u;
                if (materials->isMaterialCutout(mid))      cachedMeshMatKind_[m] |= 2u;
            }
        }
    } else {
        for (size_t m = 0; m < meshCount; ++m) {
            if ((meshStaticFlags_[m] & 1u) != 0u) sceneHasSoftSelection_ = true;
            if ((meshStaticFlags_[m] & 2u) != 0u) sceneHasClassifiedEdges_ = true;
        }
    }

    for (const auto& inst : cachedCpuInstances_) {
        const u8 mask = classifyInstanceActiveMask(inst, materials);
        if (mask & 1u) ++activeTransCount_;
        if (mask & 2u) ++activeCutoutCount_;
        if (mask & 4u) ++activeCurvCount_;
    }
    sceneHasActiveTransparent_ = (activeTransCount_ > 0u);
    sceneHasActiveCutout_      = (activeCutoutCount_ > 0u);
    sceneHasActiveCurvature_   = (activeCurvCount_ > 0u);
}

void VisBufRenderer::buildHiZ(ID3D12GraphicsCommandList7* cmd, ViewportTargets& targets) {
    // Transition Depth to SRV and HiZ to UAV
    D3D12_TEXTURE_BARRIER pre[2]{
        gpu::Dx12Context::makeTextureBarrier(
            targets.depthBuf.resource.Get(),
            D3D12_BARRIER_SYNC_DEPTH_STENCIL,
            D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE,
            D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
            D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE,
            D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
        gpu::Dx12Context::makeTextureBarrier(
            targets.hizTex.resource.Get(),
            targets.hizInitialized ? D3D12_BARRIER_SYNC_ALL_SHADING : D3D12_BARRIER_SYNC_NONE,
            D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            targets.hizInitialized ? D3D12_BARRIER_ACCESS_SHADER_RESOURCE : D3D12_BARRIER_ACCESS_NO_ACCESS,
            D3D12_BARRIER_ACCESS_UNORDERED_ACCESS,
            targets.hizInitialized ? D3D12_BARRIER_LAYOUT_SHADER_RESOURCE : D3D12_BARRIER_LAYOUT_COMMON,
            D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS),
    };
    gpu::Dx12Context::emitBarriers(cmd, {}, pre);

    // Mip 0 from Depth Buffer
    cmd->SetPipelineState(psoHizMip0_.Get());
    HizPushConstants push{};
    push.srcSrv    = targets.depthBuf.srvIndex;
    push.dstUav    = targets.hizTex.mipUavIndices[0];
    push.srcWidth  = targets.width;
    push.srcHeight = targets.height;
    push.dstWidth  = targets.hizW;
    push.dstHeight = targets.hizH;
    cmd->SetComputeRoot32BitConstants(0, sizeof(push) / 4, &push, 0);
    cmd->Dispatch((targets.hizW + 7u) / 8u, (targets.hizH + 7u) / 8u, 1u);

    // Downsample remaining mips
    cmd->SetPipelineState(psoHizDownsample_.Get());
    u32 srcW = targets.hizW;
    u32 srcH = targets.hizH;
    for (u32 m = 1; m < targets.hizMips; ++m) {
        auto mipBar = gpu::Dx12Context::makeTextureBarrier(
            targets.hizTex.resource.Get(),
            D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_UNORDERED_ACCESS,
            D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
            D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS,
            D3D12_BARRIER_LAYOUT_SHADER_RESOURCE,
            m - 1);
        gpu::Dx12Context::emitBarriers(cmd, {}, {&mipBar, 1});

        const u32 dstW = std::max(1u, srcW >> 1);
        const u32 dstH = std::max(1u, srcH >> 1);
        push.srcSrv    = targets.hizTex.mipSrvIndices[m - 1];
        push.dstUav    = targets.hizTex.mipUavIndices[m];
        push.srcWidth  = srcW;
        push.srcHeight = srcH;
        push.dstWidth  = dstW;
        push.dstHeight = dstH;
        cmd->SetComputeRoot32BitConstants(0, sizeof(push) / 4, &push, 0);
        cmd->Dispatch((dstW + 7u) / 8u, (dstH + 7u) / 8u, 1u);

        srcW = dstW;
        srcH = dstH;
    }

    // Transition last mip to SRV and Depth back to DEPTH_STENCIL_WRITE
    D3D12_TEXTURE_BARRIER post[2]{
        gpu::Dx12Context::makeTextureBarrier(
            targets.hizTex.resource.Get(),
            D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_SYNC_ALL_SHADING,
            D3D12_BARRIER_ACCESS_UNORDERED_ACCESS,
            D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
            D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS,
            D3D12_BARRIER_LAYOUT_SHADER_RESOURCE,
            targets.hizMips - 1),
        gpu::Dx12Context::makeTextureBarrier(
            targets.depthBuf.resource.Get(),
            D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_SYNC_DEPTH_STENCIL,
            D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
            D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE,
            D3D12_BARRIER_LAYOUT_SHADER_RESOURCE,
            D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE),
    };
    gpu::Dx12Context::emitBarriers(cmd, {}, post);
    targets.hizValid = true;
    targets.hizInitialized = true;
}

void VisBufRenderer::syncLights(ID3D12GraphicsCommandList7* cmd, u32 frameIdx,
                                std::span<const GpuSceneLight> lights, u32 occupied) {
    const u32 count = static_cast<u32>(lights.size());
    const auto fill = studioFillLights(std::max(occupied, count));
    // The empty scene and ordinary studio view need no per-frame light upload.
    if (!count && !activeLightCount_ && studioLightCount_ == fill.size()) return;
    activeLightCount_ = count;
    studioLightCount_ = count + static_cast<u32>(fill.size());
    if (!studioLightCount_) return;
    ensureLightsBuffer(studioLightCount_);

    const u64 bytes = static_cast<u64>(studioLightCount_) * sizeof(GpuSceneLight);
    auto alloc = ctx_->allocFrameUpload(frameIdx, bytes, 16);
    if (count) std::memcpy(alloc.cpu, lights.data(), lights.size_bytes());
    auto* tail = reinterpret_cast<GpuSceneLight*>(alloc.cpu) + count;
    for (const auto& light : fill) {
        const auto l = light.direction.toFloat(), c = light.color.toFloat();
        *tail++ = {{l.x, l.y, l.z, 0}, {c.x, c.y, c.z, 0},
                   {0, static_cast<f32>(light.sharpness), static_cast<f32>(light.energy), 0}};
    }
    cmd->CopyBufferRegion(lightsBuf_.resource.Get(), 0, alloc.resource, alloc.offset, bytes);

    auto bb = gpu::Dx12Context::makeBufferBarrier(
        lightsBuf_.resource.Get(),
        D3D12_BARRIER_SYNC_COPY,
        D3D12_BARRIER_SYNC_ALL_SHADING,
        D3D12_BARRIER_ACCESS_COPY_DEST,
        D3D12_BARRIER_ACCESS_SHADER_RESOURCE);
    gpu::Dx12Context::emitBarriers(cmd, {&bb, 1}, {});
}

void VisBufRenderer::copyColorRegion(ID3D12GraphicsCommandList7* cmd,
                                     ViewportTargets& destination,
                                     u32 dstX,
                                     u32 dstY,
                                     ViewportTargets& srcPane) {
    auto* dstTex = destination.colorTex.resource.Get();
    if (!dstTex || !srcPane.colorTex.valid()) return;
    // Partial pane copies do not initialize an entire placed render target.
    destination.initializeColor(cmd);
    D3D12_TEXTURE_BARRIER pre[2]{
        gpu::Dx12Context::makeTextureBarrier(
            srcPane.colorTex.resource.Get(),
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY,
            D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_SOURCE,
            D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_COPY_SOURCE),
        gpu::Dx12Context::makeTextureBarrier(
            dstTex,
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY,
            D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_DEST,
            D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_COPY_DEST),
    };
    gpu::Dx12Context::emitBarriers(cmd, {}, pre);

    D3D12_TEXTURE_COPY_LOCATION srcLoc{};
    srcLoc.pResource        = srcPane.colorTex.resource.Get();
    srcLoc.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    srcLoc.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION dstLoc{};
    dstLoc.pResource        = dstTex;
    dstLoc.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dstLoc.SubresourceIndex = 0;

    cmd->CopyTextureRegion(&dstLoc, dstX, dstY, 0, &srcLoc, nullptr);

    D3D12_TEXTURE_BARRIER post[2]{
        gpu::Dx12Context::makeTextureBarrier(
            srcPane.colorTex.resource.Get(),
            D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_RENDER_TARGET,
            D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_RENDER_TARGET,
            D3D12_BARRIER_LAYOUT_COPY_SOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET),
        gpu::Dx12Context::makeTextureBarrier(
            dstTex,
            D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_RENDER_TARGET,
            D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_RENDER_TARGET,
            D3D12_BARRIER_LAYOUT_COPY_DEST, D3D12_BARRIER_LAYOUT_RENDER_TARGET),
    };
    gpu::Dx12Context::emitBarriers(cmd, {}, post);
}

bool VisBufRenderer::encodePng(u32 width, u32 height, std::span<const u8> rgba,
                              const std::filesystem::path& path, std::vector<u8>* bytes) {
    if (!width || !height || width > UINT_MAX / 4 || height > rgba.size() / (width * 4u)) return false;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    struct Cleanup { HRESULT hr; ~Cleanup() { if (SUCCEEDED(hr)) CoUninitialize(); } } cleanup{co};
    gpu::ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) return false;
    gpu::ComPtr<IStream> stream;
    if (bytes) {
        if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return false;
    } else {
        gpu::ComPtr<IWICStream> file;
        if (FAILED(factory->CreateStream(&file)) || FAILED(file->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return false;
        stream = std::move(file);
    }
    gpu::ComPtr<IWICBitmapEncoder> encoder;
    gpu::ComPtr<IWICBitmapFrameEncode> image;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppRGBA;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(&image, nullptr)) || FAILED(image->Initialize(nullptr)) ||
        FAILED(image->SetSize(width, height)) || FAILED(image->SetPixelFormat(&fmt))) return false;
    const u32 stride = width * 4u;
    if (fmt == GUID_WICPixelFormat32bppRGBA && height <= UINT_MAX / stride) {
        // WIC takes a non-const pointer for this input buffer.
        if (FAILED(image->WritePixels(height, stride, height * stride, const_cast<u8*>(rgba.data())))) return false;
    } else if (fmt == GUID_WICPixelFormat32bppBGRA || fmt == GUID_WICPixelFormat32bppRGBA) {
        std::vector<u8> row(stride);
        for (u32 y = 0; y < height; ++y) {
            std::copy_n(rgba.data() + size_t(y) * stride, stride, row.data());
            if (fmt == GUID_WICPixelFormat32bppBGRA)
                for (u32 i = 0; i < stride; i += 4) std::swap(row[i], row[i+2]);
            if (FAILED(image->WritePixels(1, stride, stride, row.data()))) return false;
        }
    } else return false;
    if (FAILED(image->Commit()) || FAILED(encoder->Commit())) return false;
    if (!bytes) return true;
    STATSTG stat{};
    if (FAILED(stream->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.HighPart || !stat.cbSize.LowPart ||
        FAILED(stream->Seek({}, STREAM_SEEK_SET, nullptr))) return false;
    bytes->resize(stat.cbSize.LowPart);
    ULONG read = 0;
    return SUCCEEDED(stream->Read(bytes->data(), stat.cbSize.LowPart, &read)) && read == bytes->size();
}

void VisBufRenderer::ensureWorklistPages(u32 instanceCount) {
    if (!worklistPagesDirty_ && cachedPagesInstanceCount_ == instanceCount && !worklistPages_.empty()) {
        return;
    }
    worklistPagesDirty_       = false;
    cachedPagesInstanceCount_ = instanceCount;
    worklistPages_.clear();

    if (instanceCount == 0u) {
        worklistPages_.push_back({0u, 0u, 0u, 0xFFFFFFFFu});
        return;
    }

    const u32 drawCap  = effectiveMaxDrawMeshlets();
    const u32 largeCap = effectiveMaxLargeItems();
    const u32 occCap   = effectiveMaxOccluded();
    const u32 maxSlice = std::max(1u, std::min(drawCap, largeCap * 64u));
    const u32 cachedN  = static_cast<u32>(cachedCpuInstances_.size());
    const u32 meshN    = static_cast<u32>(uploadedMeshDescs_.size());

    bool hasOpen   = false;
    u32  pageStart = 0u;
    u32  curDraw   = 0u;
    u32  curLarge  = 0u;
    u32  curOcc    = 0u;

    for (u32 i = 0u; i < instanceCount; ++i) {
        u32 ml  = 0u;
        u32 lg  = 0u;
        u32 occ = 0u;
        if (i < cachedN) {
            const auto& inst = cachedCpuInstances_[i];
            if ((inst.flagsAndMaterial & 1u) != 0u && inst.meshIndex < meshN) {
                ml = uploadedMeshDescs_[inst.meshIndex].meshletCount;
                if (ml > 0u) {
                    occ = 1u;
                    if (ml > 8u) lg = (ml + 63u) / 64u;
                }
            }
        }

        // Single giant instance that cannot fit into one worklist page -> slice LOD0 meshlets across pages.
        if (ml > drawCap || lg > largeCap) {
            if (hasOpen) {
                worklistPages_.push_back({pageStart, i, 0u, 0xFFFFFFFFu});
                hasOpen = false;
                curDraw = curLarge = curOcc = 0u;
            }
            for (u32 off = 0u; off < ml; off += maxSlice) {
                worklistPages_.push_back({i, i + 1u, off, std::min(maxSlice, ml - off)});
            }
            continue;
        }

        if (hasOpen && (curDraw + ml > drawCap || curLarge + lg > largeCap || curOcc + occ > occCap)) {
            worklistPages_.push_back({pageStart, i, 0u, 0xFFFFFFFFu});
            pageStart = i;
            curDraw   = ml;
            curLarge  = lg;
            curOcc    = occ;
        } else {
            if (!hasOpen) {
                hasOpen   = true;
                pageStart = i;
                curDraw = curLarge = curOcc = 0u;
            }
            curDraw  += ml;
            curLarge += lg;
            curOcc   += occ;
        }
    }

    if (hasOpen) {
        worklistPages_.push_back({pageStart, instanceCount, 0u, 0xFFFFFFFFu});
    }
    if (worklistPages_.empty()) {
        worklistPages_.push_back({0u, instanceCount, 0u, 0xFFFFFFFFu});
    }
}

void VisBufRenderer::renderViewport(ID3D12GraphicsCommandList7* cmd,
                                    u32 frameIdx,
                                    ViewportTargets& targets,
                                    ID3D12Resource* dstBackBuffer,
                                    const ViewportCamera& camera,
                                    Vec3d gpuOrigin,
                                    u32 instanceCount,
                                    ShadingMode mode,
                                    bool enableHiZ,
                                    u32 cursorX,
                                    u32 cursorY,
                                    f32 timeSec,
                                    bool enableAutoLod,
                                    const MaterialSystem* materials,
                                    bool skipShadingAndBlit,
                                    bool writePickAndStats,
                                    const RenderViewportOptions& opts) {
    if (targets.width == 0 || targets.height == 0 || !instancesBuf_.valid()) return;
    targets.initializeColor(cmd);

    auto& prof = ctx_->profiler();
    refreshSceneActiveFlags(materials);

    const bool hasInstances    = (instanceCount > 0u);
    ensureWorklistPages(instanceCount);
    const u32  effDrawCap      = effectiveMaxDrawMeshlets();
    const u32  effLargeCap     = effectiveMaxLargeItems();
    const u32  effOccCap       = effectiveMaxOccluded();
    const bool multiPage       = hasInstances && (worklistPages_.size() > 1u);
    const bool isPureWireOrIso = (mode == ShadingMode::Wireframe || mode == ShadingMode::IsoparmsOnly);
    const bool hasCutout       = hasInstances && sceneHasActiveCutout_;
    const bool doTransLayer    = hasInstances && !skipShadingAndBlit && sceneHasActiveTransparent_ &&
                                 (mode == ShadingMode::Solid || mode == ShadingMode::SolidWire || mode == ShadingMode::SolidIsoparms);
    const u32  opaqueFilter    = doTransLayer ? 1u : 0u;
    const bool disableBgForClassified = sceneHasClassifiedEdges_ &&
                                          (mode == ShadingMode::SolidIsoparms || mode == ShadingMode::SolidWire);
    const bool useBgCapture    = hasInstances && (opts.transformCacheMode == TransformCacheMode::CaptureStationary) &&
                                 !doTransLayer && !skipShadingAndBlit && !isPureWireOrIso && !disableBgForClassified;
    const bool useBgReuse      = hasInstances && (opts.transformCacheMode == TransformCacheMode::ReuseStationary) &&
                                 targets.bgCacheValid && !doTransLayer && !skipShadingAndBlit && !isPureWireOrIso && !disableBgForClassified;

    // Disable Hi-Z occlusion culling in Pure Wire/Isoparms (so back edges draw see-through!) & stationary reuse pass
    const bool effectiveHiZ = hasInstances && enableHiZ && !isPureWireOrIso && !useBgReuse;

    // 1. Pack FrameConstants CBV
    auto cbAlloc = ctx_->allocFrameUpload(frameIdx, sizeof(GpuFrameConstants), 256);
    auto* fc = static_cast<GpuFrameConstants*>(cbAlloc.cpu);
    fc->viewProjCameraRel     = camera.viewProjCameraRel();
    fc->invViewProjCameraRel  = camera.invViewProjCameraRel();
    fc->prevViewProjCameraRel = camera.prevViewProjCameraRel();
    fc->viewCameraRel         = camera.viewCameraRel();
    fc->prevViewCameraRel     = camera.prevViewCameraRel();

    const auto& planes = camera.frustumPlanesCameraRel();
    for (int i = 0; i < 6; ++i) fc->frustumPlanes[i] = planes[i];

    const Vec3f camOff  = camera.cameraOffsetFromGpuOrigin();
    const Vec3f prevOff = camera.prevCameraOffsetFromGpuOrigin();
    fc->cameraOffsetGpuOrigin     = {camOff.x, camOff.y, camOff.z, camera.nearPlane()};
    fc->prevCameraOffsetGpuOrigin = {prevOff.x, prevOff.y, prevOff.z, camera.fovYRad()};

    // Exact Double-precision modulo for infinite Perspective CAD grid phase; exact world coords for Ortho grid/axes
    const Vec3d cw = camera.positionWorld();
    fc->cameraWorldPosFrac = {
        static_cast<f32>(camera.isOrtho() ? cw.x : std::fmod(cw.x, 1000.0)),
        static_cast<f32>(cw.y),
        static_cast<f32>(camera.isOrtho() ? cw.z : std::fmod(cw.z, 1000.0)),
        timeSec
    };

    fc->viewportSize = {
        static_cast<f32>(targets.width),
        static_cast<f32>(targets.height),
        1.0f / static_cast<f32>(targets.width),
        1.0f / static_cast<f32>(targets.height)
    };
    const bool useHiZPass1 = effectiveHiZ && targets.hizValid;
    fc->hizParams = {
        static_cast<f32>(targets.hizW),
        static_cast<f32>(targets.hizH),
        static_cast<f32>(targets.hizMips),
        useHiZPass1 ? 1.0f : 0.0f
    };
    fc->projParams = {
        camera.projReverseZ().m[0],
        camera.projReverseZ().m[5],
        camera.prevProjReverseZ().m[0],
        camera.prevProjReverseZ().m[5]
    };

    fc->counts[0] = instanceCount;
    fc->counts[1] = effDrawCap;
    fc->counts[2] = static_cast<u32>(mode);
    fc->counts[3] = frameIdx;

    fc->bindless0[0] = instancesBuf_.srvIndex;
    fc->bindless0[1] = meshesBuf_.srvIndex;
    fc->bindless0[2] = verticesBuf_.srvIndex;
    fc->bindless0[3] = meshletsBuf_.srvIndex;

    fc->bindless1[0] = meshletVertsBuf_.srvIndex;
    fc->bindless1[1] = meshletTrisBuf_.srvIndex;
    fc->bindless1[2] = targets.hizTex.srvIndex;
    fc->bindless1[3] = targets.visBuf.srvIndex;

    fc->bindless2[0] = targets.depthBuf.srvIndex;
    fc->bindless2[1] = targets.colorTex.uavIndex;
    fc->bindless2[2] = targets.motionTex.uavIndex;
    fc->bindless2[3] = (cursorX & 0xFFFFu) | ((cursorY & 0xFFFFu) << 16u);

    const u32 baseFrameFlags =
        (sceneHasActiveCurvature_ ? 2u : 0u) |
        (sceneHasSoftSelection_ ? 4u : 0u) |
        (opts.hideGrid ? 8u : 0u);

    fc->bindless3[0] = (materials && materials->materialCount() > 0) ? materials->materialsSrv() : kInvalidU32;
    fc->bindless3[1] = meshMatTableBuf_.valid() ? meshMatTableBuf_.srvIndex : kInvalidU32;
    fc->bindless3[2] = materials ? materials->materialCount() : 0u;
    fc->bindless3[3] = baseFrameFlags;

    const u32 dpiFixed = static_cast<u32>(std::clamp(std::lround(std::max(opts.dpiScale, 0.5f) * 256.0f), 128l, 2048l));
    const u32 viewFlags = (camera.isOrtho() ? 1u : 0u) |
                          (static_cast<u32>(camera.viewKind()) << 1u) |
                          (dpiFixed << 16u);
    fc->bindless4[0] = lightsBuf_.valid() ? lightsBuf_.srvIndex : kInvalidU32;
    fc->bindless4[2] = viewFlags;
    fc->bindless4[3] = materials ? materials->envBindingWord() : kInvalidU32;
    fc->bindless4[1] = !skipShadingAndBlit && fc->bindless4[3] == kInvalidU32
        ? studioLightCount_ : activeLightCount_;

    cmd->SetComputeRootConstantBufferView(1, cbAlloc.gpu);
    cmd->SetGraphicsRootConstantBufferView(1, cbAlloc.gpu);
    lastFrameConstantsGpu_ = cbAlloc.gpu;

    // 2. Zero cull counters (48B active page, or 96B active+totals) & synchronize shared cull working buffers
    auto resetCullCounters = [&](bool clearTotals) {
        D3D12_BUFFER_BARRIER preReset[4]{
            gpu::Dx12Context::makeBufferBarrier(
                countersBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY,
                D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_DEST),
            gpu::Dx12Context::makeBufferBarrier(
                drawMeshletsBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
            gpu::Dx12Context::makeBufferBarrier(
                largeItemsBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
            gpu::Dx12Context::makeBufferBarrier(
                occludedListBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
        };
        gpu::Dx12Context::emitBarriers(cmd, preReset, {});
        cmd->CopyBufferRegion(countersBuf_.resource.Get(), 0, zero48Buf_.resource.Get(), 0, clearTotals ? 96u : 48u);
        auto b1 = gpu::Dx12Context::makeBufferBarrier(
            countersBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS);
        gpu::Dx12Context::emitBarriers(cmd, {&b1, 1}, {});
    };
    resetCullCounters(true);

    CullPushConstants cullPush{};
    cullPush.drawMeshletsUav = drawMeshletsBuf_.uavIndex;
    cullPush.largeItemsUav   = largeItemsBuf_.uavIndex;
    cullPush.largeItemsSrv   = largeItemsBuf_.srvIndex;
    cullPush.countersUav     = countersBuf_.uavIndex;
    cullPush.occludedListUav = occludedListBuf_.uavIndex;
    cullPush.occludedListSrv = occludedListBuf_.srvIndex;
    cullPush.indirectArgsUav = indirectArgsBuf_.uavIndex;
    cullPush.passIndex       = 0u;
    cullPush.stageIndex      = 0u;
    cullPush.maxOccluded     = effOccCap;
    cullPush.maxLargeItems   = effLargeCap;
    const bool disableClosedBackfaceCull = isPureWireOrIso || skipShadingAndBlit;
    cullPush.lodFlags        = (isPureWireOrIso ? 2u : (enableAutoLod ? 1u : 0u)) |
                               (disableClosedBackfaceCull ? 32u : 0u);
    cullPush.instStart       = 0u;
    cullPush.instEnd         = instanceCount;
    cullPush.mlSliceStart    = 0u;
    cullPush.mlSliceLimit    = 0xFFFFFFFFu;

    auto dispatchPageInstances = [&](const WorklistPage& pg, u32 lodFlags) {
        cullPush.passIndex    = 0u;
        cullPush.stageIndex   = previewMesh_;
        cullPush.lodFlags     = lodFlags;
        cullPush.instStart    = pg.instStart;
        cullPush.instEnd      = pg.instEnd;
        cullPush.mlSliceStart = pg.mlSliceStart;
        cullPush.mlSliceLimit = pg.mlSliceLimit;
        const u32 n = pg.instEnd > pg.instStart ? (pg.instEnd - pg.instStart) : 0u;
        if (n == 0u) return;
        cmd->SetPipelineState(psoCullInstances_.Get());
        cmd->SetComputeRoot32BitConstants(0, sizeof(cullPush) / 4, &cullPush, 0);
        const u32 groups = (n + 63u) / 64u;
        cmd->Dispatch(std::min(groups, 65535u), (groups + 65534u) / 65535u, 1u);
    };

    auto accumulatePageCounters = [&]() {
        auto bAcc = gpu::Dx12Context::makeBufferBarrier(
            countersBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS);
        gpu::Dx12Context::emitBarriers(cmd, {&bAcc, 1}, {});
        cullPush.stageIndex = 2u;
        cmd->SetPipelineState(psoFinalizeIndirect_.Get());
        cmd->SetComputeRoot32BitConstants(0, sizeof(cullPush) / 4, &cullPush, 0);
        cmd->Dispatch(1u, 1u, 1u);
    };

    const D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<f32>(targets.width), static_cast<f32>(targets.height), 0.0f, 1.0f};
    const D3D12_RECT scissor{0, 0, static_cast<LONG>(targets.width), static_cast<LONG>(targets.height)};
    const D3D12_CPU_DESCRIPTOR_HANDLE visRtv     = ctx_->rtvHeap().cpu(targets.visBuf.rtvIndex);
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv        = ctx_->dsvHeap().cpu(targets.depthBuf.dsvIndex);
    const D3D12_CPU_DESCRIPTOR_HANDLE dsvRo      = ctx_->dsvHeap().cpu(targets.depthRoDsv);
    const D3D12_CPU_DESCRIPTOR_HANDLE colorRtv   = ctx_->rtvHeap().cpu(targets.colorTex.rtvIndex);

    // Helper: finalizes cull indirect args (Stage 0 -> LargeMeshletCull -> Stage 1)
    auto finalizeCullIndirect = [&](u32 passIdx, bool profileMark) {
        cullPush.passIndex  = passIdx;
        cullPush.stageIndex = 0u;

        D3D12_BUFFER_BARRIER bStage0[3]{
            gpu::Dx12Context::makeBufferBarrier(
                countersBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
            gpu::Dx12Context::makeBufferBarrier(
                largeItemsBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE),
            gpu::Dx12Context::makeBufferBarrier(
                indirectArgsBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
        };
        gpu::Dx12Context::emitBarriers(cmd, bStage0, {});

        cmd->SetPipelineState(psoFinalizeIndirect_.Get());
        cmd->SetComputeRoot32BitConstants(0, sizeof(cullPush) / 4, &cullPush, 0);
        cmd->Dispatch(1u, 1u, 1u);

        D3D12_BUFFER_BARRIER bLarge[2]{
            gpu::Dx12Context::makeBufferBarrier(
                indirectArgsBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_EXECUTE_INDIRECT,
                D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_INDIRECT_ARGUMENT),
            gpu::Dx12Context::makeBufferBarrier(
                drawMeshletsBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
        };
        gpu::Dx12Context::emitBarriers(cmd, bLarge, {});

        cmd->SetPipelineState(psoCullLargeMeshlets_.Get());
        cmd->SetComputeRoot32BitConstants(0, sizeof(cullPush) / 4, &cullPush, 0);
        cmd->ExecuteIndirect(cmdSigDispatchCompute_.Get(), 1, indirectArgsBuf_.resource.Get(), passIdx == 0u ? 0u : 48u, nullptr, 0);

        D3D12_BUFFER_BARRIER bStage1[2]{
            gpu::Dx12Context::makeBufferBarrier(
                countersBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
            gpu::Dx12Context::makeBufferBarrier(
                indirectArgsBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_EXECUTE_INDIRECT, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_INDIRECT_ARGUMENT, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
        };
        gpu::Dx12Context::emitBarriers(cmd, bStage1, {});

        cullPush.stageIndex = 1u;
        cmd->SetPipelineState(psoFinalizeIndirect_.Get());
        cmd->SetComputeRoot32BitConstants(0, sizeof(cullPush) / 4, &cullPush, 0);
        cmd->Dispatch(1u, 1u, 1u);

        if (profileMark && passIdx == 0u) prof.mark(cmd, frameIdx, "CullPass1");

        D3D12_BUFFER_BARRIER bDraw[3]{
            gpu::Dx12Context::makeBufferBarrier(
                drawMeshletsBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_DRAW,
                D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE),
            gpu::Dx12Context::makeBufferBarrier(
                countersBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_DRAW,
                D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE),
            gpu::Dx12Context::makeBufferBarrier(
                indirectArgsBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_EXECUTE_INDIRECT,
                D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_INDIRECT_ARGUMENT),
        };
        gpu::Dx12Context::emitBarriers(cmd, bDraw, {});
    };

    auto finishCullAndDrawPass = [&](u32 passIdx, bool clearTargets, u32 passFilter, bool profileMark = true) {
        finalizeCullIndirect(passIdx, profileMark);

        if (clearTargets) {
            const FLOAT clearVis[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            cmd->ClearRenderTargetView(visRtv, clearVis, 0, nullptr);
            cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 0.0f, 0, 0, nullptr);
        }

        cmd->RSSetViewports(1, &vp);
        cmd->RSSetScissorRects(1, &scissor);
        cmd->OMSetRenderTargets(1, &visRtv, FALSE, &dsv);

        const bool bindCutout = hasCutout && (passFilter != 2u);
        if (bindCutout) {
            ensureDeferredPso(1u);
            cmd->SetPipelineState(psoVisBufMeshCutout_.Get());
        } else if (passFilter != 0u) {
            ensureDeferredPso(0u);
            cmd->SetPipelineState(psoVisBufMeshFiltered_.Get());
        } else {
            // Pure Stage 3.9 Ultra-Fast Path (12B VisPrimOut, ZERO material buffer reads!)
            cmd->SetPipelineState(psoVisBufMesh_.Get());
        }

        const u32 meshFlags = passFilter | (bindCutout ? 4u : 0u) | (skipShadingAndBlit ? 8u : 0u);
        VisMeshPushConstants meshPush{drawMeshletsBuf_.srvIndex, countersBuf_.srvIndex, passIdx, meshFlags};
        cmd->SetGraphicsRoot32BitConstants(0, sizeof(meshPush) / 4, &meshPush, 0);
        cmd->ExecuteIndirect(cmdSigDispatchMesh_.Get(), 1, indirectArgsBuf_.resource.Get(), passIdx == 0u ? 16u : 64u, nullptr, 0);
        if (profileMark) prof.mark(cmd, frameIdx, passIdx == 0u ? "VisBufPass1" : "VisBufPass2");
    };

    bool countersCopied = false;
    bool colorInRtv     = false;
    bool depthInReadOnly = false;
    D3D12_CPU_DESCRIPTOR_HANDLE wireDepthDsv{};

    // Helper: Draws exact HTML perspective XZ [-1,1]m guide grid + positive 1m RGB axes (depth-tested when surface is visible).
    // Expects colorTex in UAV/RTV (`colorInRtv`) and depthBuf in SHADER_RESOURCE; restores depthBuf to SHADER_RESOURCE.
    auto emitPerspectiveGuides = [&]() {
        if (skipShadingAndBlit || opts.hideGrid || camera.isOrtho() || !perspGuidesBuf_.valid()) return;
        const auto guides = buildHtmlPerspectiveGuides(gpuOrigin);
        const u64 bytes = sizeof(guides);
        auto ul = ctx_->allocFrameUpload(frameIdx, bytes, 16);
        std::memcpy(ul.cpu, guides.data(), static_cast<size_t>(bytes));

        auto pgPre = gpu::Dx12Context::makeBufferBarrier(
            perspGuidesBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY,
            D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_DEST);
        gpu::Dx12Context::emitBarriers(cmd, {&pgPre, 1}, {});
        cmd->CopyBufferRegion(perspGuidesBuf_.resource.Get(), 0, ul.resource, ul.offset, bytes);

        const bool useSolidDepth = !isPureWireOrIso && (mode != ShadingMode::Off);
        const bool useGuideDepth = useSolidDepth || isPureWireOrIso;
        std::vector<D3D12_TEXTURE_BARRIER> tBars;
        if (!colorInRtv) {
            tBars.push_back(gpu::Dx12Context::makeTextureBarrier(
                targets.colorTex.resource.Get(),
                D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_RENDER_TARGET,
                D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_RENDER_TARGET,
                D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_RENDER_TARGET));
            colorInRtv = true;
        }
        if (useSolidDepth) {
            tBars.push_back(gpu::Dx12Context::makeTextureBarrier(
                targets.depthBuf.resource.Get(),
                D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_DEPTH_STENCIL,
                D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_READ,
                D3D12_BARRIER_LAYOUT_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_READ));
        }
        auto pgPost = gpu::Dx12Context::makeBufferBarrier(
            perspGuidesBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_VERTEX_SHADING,
            D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_SHADER_RESOURCE);
        gpu::Dx12Context::emitBarriers(cmd, {&pgPost, 1}, tBars);

        const D3D12_CPU_DESCRIPTOR_HANDLE* guideDsv = isPureWireOrIso ? &wireDepthDsv : (useSolidDepth ? &dsvRo : nullptr);
        cmd->RSSetViewports(1, &vp);
        cmd->RSSetScissorRects(1, &scissor);
        cmd->OMSetRenderTargets(1, &colorRtv, FALSE, guideDsv);
        cmd->SetPipelineState(useGuideDepth ? psoWorldLinesDepth_.Get() : psoWorldLinesNoDepth_.Get());
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
        WorldLinePushConstants wlPush{perspGuidesBuf_.srvIndex, 18u, 0u, 0u};
        cmd->SetGraphicsRoot32BitConstants(0, sizeof(wlPush) / 4, &wlPush, 0);
        cmd->DrawInstanced(18u, 1u, 0u, 0u);

        if (useSolidDepth) {
            auto dBack = gpu::Dx12Context::makeTextureBarrier(
                targets.depthBuf.resource.Get(),
                D3D12_BARRIER_SYNC_DEPTH_STENCIL, D3D12_BARRIER_SYNC_COMPUTE_SHADING | D3D12_BARRIER_SYNC_PIXEL_SHADING,
                D3D12_BARRIER_ACCESS_DEPTH_STENCIL_READ, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
                D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_READ, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE);
            gpu::Dx12Context::emitBarriers(cmd, {}, {&dBack, 1});
        }
    };

    if (useBgReuse) {
        // Stationary Transform Background Cache REUSE: restore stationary color+depth+vis in ~0.04 ms, then draw ONLY moving objects!
        D3D12_TEXTURE_BARRIER preCopy[6]{
            gpu::Dx12Context::makeTextureBarrier(targets.bgCacheColor.resource.Get(), D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_LAYOUT_COMMON, D3D12_BARRIER_LAYOUT_COPY_SOURCE),
            gpu::Dx12Context::makeTextureBarrier(targets.bgCacheDepth.resource.Get(), D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_LAYOUT_COMMON, D3D12_BARRIER_LAYOUT_COPY_SOURCE),
            gpu::Dx12Context::makeTextureBarrier(targets.bgCacheVis.resource.Get(),   D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_LAYOUT_COMMON, D3D12_BARRIER_LAYOUT_COPY_SOURCE),
            gpu::Dx12Context::makeTextureBarrier(targets.colorTex.resource.Get(),     D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_ACCESS_RENDER_TARGET,       D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_LAYOUT_RENDER_TARGET,       D3D12_BARRIER_LAYOUT_COPY_DEST),
            gpu::Dx12Context::makeTextureBarrier(targets.depthBuf.resource.Get(),     D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE, D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE, D3D12_BARRIER_LAYOUT_COPY_DEST),
            gpu::Dx12Context::makeTextureBarrier(targets.visBuf.resource.Get(),       D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_ACCESS_RENDER_TARGET,       D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_LAYOUT_RENDER_TARGET,       D3D12_BARRIER_LAYOUT_COPY_DEST),
        };
        gpu::Dx12Context::emitBarriers(cmd, {}, preCopy);
        cmd->CopyResource(targets.colorTex.resource.Get(), targets.bgCacheColor.resource.Get());
        cmd->CopyResource(targets.depthBuf.resource.Get(), targets.bgCacheDepth.resource.Get());
        cmd->CopyResource(targets.visBuf.resource.Get(),   targets.bgCacheVis.resource.Get());

        D3D12_TEXTURE_BARRIER postCopy[6]{
            gpu::Dx12Context::makeTextureBarrier(targets.bgCacheColor.resource.Get(), D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_LAYOUT_COPY_SOURCE, D3D12_BARRIER_LAYOUT_COMMON),
            gpu::Dx12Context::makeTextureBarrier(targets.bgCacheDepth.resource.Get(), D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_LAYOUT_COPY_SOURCE, D3D12_BARRIER_LAYOUT_COMMON),
            gpu::Dx12Context::makeTextureBarrier(targets.bgCacheVis.resource.Get(),   D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_LAYOUT_COPY_SOURCE, D3D12_BARRIER_LAYOUT_COMMON),
            gpu::Dx12Context::makeTextureBarrier(targets.colorTex.resource.Get(),     D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_COPY_DEST, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS),
            gpu::Dx12Context::makeTextureBarrier(targets.depthBuf.resource.Get(),     D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_DEPTH_STENCIL,   D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE, D3D12_BARRIER_LAYOUT_COPY_DEST, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE),
            gpu::Dx12Context::makeTextureBarrier(targets.visBuf.resource.Get(),       D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_RENDER_TARGET,   D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_LAYOUT_COPY_DEST, D3D12_BARRIER_LAYOUT_RENDER_TARGET),
        };
        gpu::Dx12Context::emitBarriers(cmd, {}, postCopy);

        // Draw ONLY moving instances over restored depth/vis (paged when scene exceeds 1 worklist)
        const u32 movingFlags = (enableAutoLod ? 1u : 0u) | 2u | 4u; // skipHiZ | onlyMoving
        for (size_t pi = 0; pi < worklistPages_.size(); ++pi) {
            if (pi > 0) resetCullCounters(false);
            dispatchPageInstances(worklistPages_[pi], movingFlags);
            finishCullAndDrawPass(0u, false, 0u, pi == 0);
            if (multiPage) accumulatePageCounters();
        }

        // Shade ONLY moving pixels into restored colorTex
        auto cbMoving = ctx_->allocFrameUpload(frameIdx, sizeof(GpuFrameConstants), 256);
        std::memcpy(cbMoving.cpu, fc, sizeof(GpuFrameConstants));
        static_cast<GpuFrameConstants*>(cbMoving.cpu)->bindless3[3] = baseFrameFlags | 16u; // kFrameFlagTransformBgCache
        cmd->SetComputeRootConstantBufferView(1, cbMoving.gpu);

        D3D12_TEXTURE_BARRIER preMovShade[3]{
            gpu::Dx12Context::makeTextureBarrier(targets.visBuf.resource.Get(),   D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
            gpu::Dx12Context::makeTextureBarrier(targets.depthBuf.resource.Get(), D3D12_BARRIER_SYNC_DEPTH_STENCIL, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
            gpu::Dx12Context::makeTextureBarrier(targets.motionTex.resource.Get(),D3D12_BARRIER_SYNC_ALL,           D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_COMMON, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS),
        };
        gpu::Dx12Context::emitBarriers(cmd, {}, preMovShade);
        cmd->SetPipelineState(psoVisBufShade_.Get());
        cmd->Dispatch((targets.width + 7u) / 8u, (targets.height + 7u) / 8u, 1u);
        cmd->SetComputeRootConstantBufferView(1, cbAlloc.gpu);
        emitPerspectiveGuides();
        prof.mark(cmd, frameIdx, "VisBufShade");
    } else {
        // 3. Pass 1 (+ Pass 2 Hi-Z): Guaranteed-fit paged worklist culling -> Direct MS+PS
        //    Fast path (worklistPages_.size() == 1): zero-overhead single-page 2-pass Hi-Z.
        //    Multi-page path: page 0 runs Pass 1 + Hi-Z + Pass 2; pages 1..N-1 test current-frame Hi-Z directly!
        if (useBgCapture) {
            targets.ensureBgCacheTargets(*ctx_);
            cullPush.lodFlags = (enableAutoLod ? 1u : 0u) | 8u; // onlyStationary
        }
        const u32 basePrimaryLodFlags = cullPush.lodFlags;
        if (!hasInstances) {
            finishCullAndDrawPass(0u, true, opaqueFilter, false);
        } else {
            for (size_t pi = 0; pi < worklistPages_.size(); ++pi) {
                const WorklistPage& pg = worklistPages_[pi];
                if (pi > 0) resetCullCounters(false);
                const u32 pageLodFlags = (pi > 0 && effectiveHiZ) ? (basePrimaryLodFlags | 64u) : basePrimaryLodFlags;
                dispatchPageInstances(pg, pageLodFlags);
                finishCullAndDrawPass(0u, pi == 0, opaqueFilter, pi == 0);

                // 4. Build Hi-Z Pyramid from Depth (Perspective & Orthographic views!)
                if (effectiveHiZ) {
                    buildHiZ(cmd, targets);
                    if (pi == 0) prof.mark(cmd, frameIdx, "HiZBuild1");
                }

                // 5. Pass 2 (Page 0 only): Retest prev-Hi-Z occluded instances against current-frame Hi-Z
                if (pi == 0 && useHiZPass1) {
                    D3D12_BUFFER_BARRIER bPreP2[4]{
                        gpu::Dx12Context::makeBufferBarrier(drawMeshletsBuf_.resource.Get(), D3D12_BARRIER_SYNC_DRAW,            D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
                        gpu::Dx12Context::makeBufferBarrier(largeItemsBuf_.resource.Get(),   D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
                        gpu::Dx12Context::makeBufferBarrier(countersBuf_.resource.Get(),     D3D12_BARRIER_SYNC_DRAW,            D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
                        gpu::Dx12Context::makeBufferBarrier(occludedListBuf_.resource.Get(), D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE),
                    };
                    gpu::Dx12Context::emitBarriers(cmd, bPreP2, {});

                    cullPush.passIndex    = 1u;
                    cullPush.stageIndex   = previewMesh_;
                    cullPush.lodFlags     = basePrimaryLodFlags;
                    cullPush.instStart    = pg.instStart;
                    cullPush.instEnd      = pg.instEnd;
                    cullPush.mlSliceStart = pg.mlSliceStart;
                    cullPush.mlSliceLimit = pg.mlSliceLimit;
                    cmd->SetPipelineState(psoCullInstances_.Get());
                    cmd->SetComputeRoot32BitConstants(0, sizeof(cullPush) / 4, &cullPush, 0);
                    cmd->ExecuteIndirect(cmdSigDispatchCompute_.Get(), 1, indirectArgsBuf_.resource.Get(), 32u, nullptr, 0);
                    finishCullAndDrawPass(1u, false, opaqueFilter, true);

                    buildHiZ(cmd, targets);
                    prof.mark(cmd, frameIdx, "HiZBuild2");
                }
                if (multiPage) accumulatePageCounters();
            }
        }

        // 7. Single-Pass Visibility Buffer Shading + Motion Vectors + World Grid
        if (!skipShadingAndBlit) {
            D3D12_TEXTURE_BARRIER preShade[4]{
                gpu::Dx12Context::makeTextureBarrier(targets.visBuf.resource.Get(),   D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_SYNC_COMPUTE_SHADING | D3D12_BARRIER_SYNC_PIXEL_SHADING, D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
                gpu::Dx12Context::makeTextureBarrier(targets.depthBuf.resource.Get(), D3D12_BARRIER_SYNC_DEPTH_STENCIL, D3D12_BARRIER_SYNC_COMPUTE_SHADING | D3D12_BARRIER_SYNC_PIXEL_SHADING, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
                gpu::Dx12Context::makeTextureBarrier(targets.colorTex.resource.Get(), D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS),
                gpu::Dx12Context::makeTextureBarrier(targets.motionTex.resource.Get(),D3D12_BARRIER_SYNC_ALL,           D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_COMMON, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS),
            };
            gpu::Dx12Context::emitBarriers(cmd, {}, preShade);

            cmd->SetPipelineState(psoVisBufShade_.Get());
            cmd->Dispatch((targets.width + 7u) / 8u, (targets.height + 7u) / 8u, 1u);
            prof.mark(cmd, frameIdx, "VisBufShade");

            if (useBgCapture) {
                // Save stationary shaded color + depth + vis to cache, then draw moving objects on top!
                D3D12_TEXTURE_BARRIER preCap[6]{
                    gpu::Dx12Context::makeTextureBarrier(targets.colorTex.resource.Get(),     D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_COPY_SOURCE),
                    gpu::Dx12Context::makeTextureBarrier(targets.depthBuf.resource.Get(),     D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,  D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE,  D3D12_BARRIER_LAYOUT_COPY_SOURCE),
                    gpu::Dx12Context::makeTextureBarrier(targets.visBuf.resource.Get(),       D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,  D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE,  D3D12_BARRIER_LAYOUT_COPY_SOURCE),
                    gpu::Dx12Context::makeTextureBarrier(targets.bgCacheColor.resource.Get(), D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_LAYOUT_COMMON, D3D12_BARRIER_LAYOUT_COPY_DEST),
                    gpu::Dx12Context::makeTextureBarrier(targets.bgCacheDepth.resource.Get(), D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_LAYOUT_COMMON, D3D12_BARRIER_LAYOUT_COPY_DEST),
                    gpu::Dx12Context::makeTextureBarrier(targets.bgCacheVis.resource.Get(),   D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_LAYOUT_COMMON, D3D12_BARRIER_LAYOUT_COPY_DEST),
                };
                gpu::Dx12Context::emitBarriers(cmd, {}, preCap);
                cmd->CopyResource(targets.bgCacheColor.resource.Get(), targets.colorTex.resource.Get());
                cmd->CopyResource(targets.bgCacheDepth.resource.Get(), targets.depthBuf.resource.Get());
                cmd->CopyResource(targets.bgCacheVis.resource.Get(),   targets.visBuf.resource.Get());
                targets.bgCacheValid = true;

                D3D12_TEXTURE_BARRIER postCap[6]{
                    gpu::Dx12Context::makeTextureBarrier(targets.bgCacheColor.resource.Get(), D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_LAYOUT_COPY_DEST, D3D12_BARRIER_LAYOUT_COMMON),
                    gpu::Dx12Context::makeTextureBarrier(targets.bgCacheDepth.resource.Get(), D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_LAYOUT_COPY_DEST, D3D12_BARRIER_LAYOUT_COMMON),
                    gpu::Dx12Context::makeTextureBarrier(targets.bgCacheVis.resource.Get(),   D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_LAYOUT_COPY_DEST, D3D12_BARRIER_LAYOUT_COMMON),
                    gpu::Dx12Context::makeTextureBarrier(targets.colorTex.resource.Get(),     D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_COPY_SOURCE, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS),
                    gpu::Dx12Context::makeTextureBarrier(targets.depthBuf.resource.Get(),     D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_DEPTH_STENCIL,   D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE, D3D12_BARRIER_LAYOUT_COPY_SOURCE, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE),
                    gpu::Dx12Context::makeTextureBarrier(targets.visBuf.resource.Get(),       D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_RENDER_TARGET,   D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_LAYOUT_COPY_SOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET),
                };
                D3D12_BUFFER_BARRIER bCapReset[2]{
                    gpu::Dx12Context::makeBufferBarrier(drawMeshletsBuf_.resource.Get(), D3D12_BARRIER_SYNC_DRAW, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
                    gpu::Dx12Context::makeBufferBarrier(largeItemsBuf_.resource.Get(),   D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
                };
                gpu::Dx12Context::emitBarriers(cmd, bCapReset, postCap);
                const u32 capMoveFlags = (enableAutoLod ? 1u : 0u) | 2u | 4u; // skipHiZ | onlyMoving
                for (size_t pi = 0; pi < worklistPages_.size(); ++pi) {
                    resetCullCounters(false);
                    dispatchPageInstances(worklistPages_[pi], capMoveFlags);
                    finishCullAndDrawPass(0u, false, 0u, false);
                }

                auto cbMoving = ctx_->allocFrameUpload(frameIdx, sizeof(GpuFrameConstants), 256);
                std::memcpy(cbMoving.cpu, fc, sizeof(GpuFrameConstants));
                static_cast<GpuFrameConstants*>(cbMoving.cpu)->bindless3[3] = baseFrameFlags | 16u;
                cmd->SetComputeRootConstantBufferView(1, cbMoving.gpu);

                D3D12_TEXTURE_BARRIER preM2[2]{
                    gpu::Dx12Context::makeTextureBarrier(targets.visBuf.resource.Get(),   D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_SYNC_COMPUTE_SHADING | D3D12_BARRIER_SYNC_PIXEL_SHADING, D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
                    gpu::Dx12Context::makeTextureBarrier(targets.depthBuf.resource.Get(), D3D12_BARRIER_SYNC_DEPTH_STENCIL, D3D12_BARRIER_SYNC_COMPUTE_SHADING | D3D12_BARRIER_SYNC_PIXEL_SHADING, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
                };
                gpu::Dx12Context::emitBarriers(cmd, {}, preM2);
                cmd->SetPipelineState(psoVisBufShade_.Get());
                cmd->Dispatch((targets.width + 7u) / 8u, (targets.height + 7u) / 8u, 1u);
                cmd->SetComputeRootConstantBufferView(1, cbAlloc.gpu);
            }

            // 7.0 Exact HTML Perspective XZ [-1,1]m guide grid + positive 1m RGB axes (before surface lines, WBOIT & spline cages!)
            if (isPureWireOrIso) {
                targets.ensureWireDepthTarget(*ctx_);
                wireDepthDsv = ctx_->dsvHeap().cpu(targets.wireDepthBuf.dsvIndex);
                cmd->ClearDepthStencilView(wireDepthDsv, D3D12_CLEAR_FLAG_DEPTH, 0.0f, 0, 0, nullptr);
            }
            emitPerspectiveGuides();

            // 7a. Native 1px Hardware Line-List Pass (Pure See-Through Wire/Isoparms OR Solid+Classified Cage Isoparms/Wire!)
            const bool doLineMeshPass = hasInstances && (isPureWireOrIso ||
                ((mode == ShadingMode::SolidIsoparms || mode == ShadingMode::SolidWire) && sceneHasClassifiedEdges_));
            if (doLineMeshPass) {
                if (!colorInRtv) {
                    auto cToRtv = gpu::Dx12Context::makeTextureBarrier(
                        targets.colorTex.resource.Get(),
                        D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_RENDER_TARGET,
                        D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_RENDER_TARGET,
                        D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_RENDER_TARGET);
                    gpu::Dx12Context::emitBarriers(cmd, {}, {&cToRtv, 1});
                    colorInRtv = true;
                }

                if (isPureWireOrIso) ensureDeferredPso(4u);
                ID3D12PipelineState* linePso = isPureWireOrIso ? psoLineMeshSeeThrough_.Get() : psoLineMeshSolidIso_.Get();
                const u32 lineFlags =
                    ((mode == ShadingMode::IsoparmsOnly || mode == ShadingMode::SolidIsoparms) ? 1u : 0u) |
                    (isPureWireOrIso ? 4u : 2u);
                LineMeshPushConstants lp{drawMeshletsBuf_.srvIndex, countersBuf_.srvIndex, 0u, lineFlags};
                if (!multiPage) {
                    cmd->RSSetViewports(1, &vp);
                    cmd->RSSetScissorRects(1, &scissor);
                    cmd->OMSetRenderTargets(1, &colorRtv, FALSE, isPureWireOrIso ? &wireDepthDsv : nullptr);
                    cmd->SetPipelineState(linePso);
                    cmd->SetGraphicsRoot32BitConstants(0, sizeof(lp) / 4, &lp, 0);
                    cmd->ExecuteIndirect(cmdSigDispatchMesh_.Get(), 1, indirectArgsBuf_.resource.Get(), 16u, nullptr, 0);
                    if (useHiZPass1 && !isPureWireOrIso) {
                        lp.passIndex = 1u;
                        cmd->SetGraphicsRoot32BitConstants(0, sizeof(lp) / 4, &lp, 0);
                        cmd->ExecuteIndirect(cmdSigDispatchMesh_.Get(), 1, indirectArgsBuf_.resource.Get(), 64u, nullptr, 0);
                    }
                } else {
                    const u32 lineCullFlags = 2u | (disableClosedBackfaceCull ? 32u : 0u); // skipHiZ
                    for (const WorklistPage& pg : worklistPages_) {
                        resetCullCounters(false);
                        dispatchPageInstances(pg, lineCullFlags);
                        finalizeCullIndirect(0u, false);
                        cmd->RSSetViewports(1, &vp);
                        cmd->RSSetScissorRects(1, &scissor);
                        cmd->OMSetRenderTargets(1, &colorRtv, FALSE, isPureWireOrIso ? &wireDepthDsv : nullptr);
                        cmd->SetPipelineState(linePso);
                        lp.passIndex = 0u;
                        cmd->SetGraphicsRoot32BitConstants(0, sizeof(lp) / 4, &lp, 0);
                        cmd->ExecuteIndirect(cmdSigDispatchMesh_.Get(), 1, indirectArgsBuf_.resource.Get(), 16u, nullptr, 0);
                    }
                }
            }

            // 7b. True Multi-Layer WBOIT Transparency Pass (runs ONLY when scene has active transparent instances!)
            if (doTransLayer) {
                targets.ensureWboitTargets(*ctx_);

                if (writePickAndStats) {
                    auto cbSnap = gpu::Dx12Context::makeBufferBarrier(
                        countersBuf_.resource.Get(),
                        D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY,
                        D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_SOURCE);
                    gpu::Dx12Context::emitBarriers(cmd, {&cbSnap, 1}, {});
                    cmd->CopyBufferRegion(readbackBufs_[frameIdx].resource.Get(), 0, countersBuf_.resource.Get(), multiPage ? 48u : 0u, 48);
                    countersCopied = true;
                }

                // WBOIT targets remain in RENDER_TARGET between frames (matching createTexture2D initial layout);
                // only depthBuf needs SHADER_RESOURCE -> DEPTH_STENCIL_READ!
                auto preWboitDepth = gpu::Dx12Context::makeTextureBarrier(
                    targets.depthBuf.resource.Get(),
                    D3D12_BARRIER_SYNC_COMPUTE_SHADING | D3D12_BARRIER_SYNC_PIXEL_SHADING, D3D12_BARRIER_SYNC_DEPTH_STENCIL,
                    D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_READ,
                    D3D12_BARRIER_LAYOUT_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_READ);
                gpu::Dx12Context::emitBarriers(cmd, {}, {&preWboitDepth, 1});

                const D3D12_CPU_DESCRIPTOR_HANDLE wboitRtvs[2] = {
                    ctx_->rtvHeap().cpu(targets.wboitAccum.rtvIndex),
                    ctx_->rtvHeap().cpu(targets.wboitReveal.rtvIndex)
                };
                const FLOAT clrAccum[4]  = {0.0f, 0.0f, 0.0f, 0.0f};
                const FLOAT clrReveal[4] = {1.0f, 1.0f, 1.0f, 1.0f};
                cmd->ClearRenderTargetView(wboitRtvs[0], clrAccum, 0, nullptr);
                cmd->ClearRenderTargetView(wboitRtvs[1], clrReveal, 0, nullptr);
                ensureDeferredPso(2u);

                // Cull ONLY transparent instances (bit 16 skips 100% of pure-opaque instances!) across all pages
                const u32 transCullFlags = (enableAutoLod ? 1u : 0u) | 2u | 16u;
                VisMeshPushConstants wboitMeshPush{drawMeshletsBuf_.srvIndex, countersBuf_.srvIndex, 0u, 2u};
                for (const WorklistPage& pg : worklistPages_) {
                    resetCullCounters(false);
                    dispatchPageInstances(pg, transCullFlags);
                    finalizeCullIndirect(0u, false);
                    cmd->RSSetViewports(1, &vp);
                    cmd->RSSetScissorRects(1, &scissor);
                    cmd->OMSetRenderTargets(2, wboitRtvs, FALSE, &dsvRo);
                    cmd->SetPipelineState(psoVisBufWboit_.Get());
                    cmd->SetGraphicsRoot32BitConstants(0, sizeof(wboitMeshPush) / 4, &wboitMeshPush, 0);
                    cmd->ExecuteIndirect(cmdSigDispatchMesh_.Get(), 1, indirectArgsBuf_.resource.Get(), 16u, nullptr, 0);
                }

                // Composite multi-layer WBOIT onto colorTex
                if (colorInRtv) {
                    auto cToUav = gpu::Dx12Context::makeTextureBarrier(
                        targets.colorTex.resource.Get(),
                        D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                        D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS,
                        D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS);
                    gpu::Dx12Context::emitBarriers(cmd, {}, {&cToUav, 1});
                    colorInRtv = false;
                }
                D3D12_TEXTURE_BARRIER preComp[2]{
                    gpu::Dx12Context::makeTextureBarrier(targets.wboitAccum.resource.Get(),  D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
                    gpu::Dx12Context::makeTextureBarrier(targets.wboitReveal.resource.Get(), D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
                };
                gpu::Dx12Context::emitBarriers(cmd, {}, preComp);

                WboitCompositePushConstants compPush{targets.wboitAccum.srvIndex, targets.wboitReveal.srvIndex, targets.colorTex.uavIndex, 0u};
                ensureDeferredPso(3u);
                cmd->SetPipelineState(psoWboitComposite_.Get());
                cmd->SetComputeRoot32BitConstants(0, sizeof(compPush) / 4, &compPush, 0);
                cmd->Dispatch((targets.width + 7u) / 8u, (targets.height + 7u) / 8u, 1u);

                // Restore WBOIT textures -> RENDER_TARGET and stamp frontmost transparent visId into visBuf for exact glass picking
                D3D12_TEXTURE_BARRIER postWboit[4]{
                    gpu::Dx12Context::makeTextureBarrier(targets.wboitAccum.resource.Get(),  D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET),
                    gpu::Dx12Context::makeTextureBarrier(targets.wboitReveal.resource.Get(), D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET),
                    gpu::Dx12Context::makeTextureBarrier(targets.visBuf.resource.Get(),      D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET),
                    gpu::Dx12Context::makeTextureBarrier(targets.depthBuf.resource.Get(),    D3D12_BARRIER_SYNC_DEPTH_STENCIL,   D3D12_BARRIER_SYNC_DEPTH_STENCIL, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_READ, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_READ, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE),
                };
                gpu::Dx12Context::emitBarriers(cmd, {}, postWboit);

                ensureDeferredPso(0u);
                if (!multiPage) {
                    cmd->RSSetViewports(1, &vp);
                    cmd->RSSetScissorRects(1, &scissor);
                    cmd->OMSetRenderTargets(1, &visRtv, FALSE, &dsv);
                    cmd->SetPipelineState(psoVisBufMeshFiltered_.Get());
                    cmd->SetGraphicsRoot32BitConstants(0, sizeof(wboitMeshPush) / 4, &wboitMeshPush, 0);
                    cmd->ExecuteIndirect(cmdSigDispatchMesh_.Get(), 1, indirectArgsBuf_.resource.Get(), 16u, nullptr, 0);
                } else {
                    for (const WorklistPage& pg : worklistPages_) {
                        resetCullCounters(false);
                        dispatchPageInstances(pg, transCullFlags);
                        finalizeCullIndirect(0u, false);
                        cmd->RSSetViewports(1, &vp);
                        cmd->RSSetScissorRects(1, &scissor);
                        cmd->OMSetRenderTargets(1, &visRtv, FALSE, &dsv);
                        cmd->SetPipelineState(psoVisBufMeshFiltered_.Get());
                        cmd->SetGraphicsRoot32BitConstants(0, sizeof(wboitMeshPush) / 4, &wboitMeshPush, 0);
                        cmd->ExecuteIndirect(cmdSigDispatchMesh_.Get(), 1, indirectArgsBuf_.resource.Get(), 16u, nullptr, 0);
                    }
                }

                D3D12_TEXTURE_BARRIER postGlassPick[2]{
                    gpu::Dx12Context::makeTextureBarrier(targets.visBuf.resource.Get(),   D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_SYNC_COMPUTE_SHADING | D3D12_BARRIER_SYNC_PIXEL_SHADING, D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
                    gpu::Dx12Context::makeTextureBarrier(targets.depthBuf.resource.Get(), D3D12_BARRIER_SYNC_DEPTH_STENCIL, D3D12_BARRIER_SYNC_COMPUTE_SHADING | D3D12_BARRIER_SYNC_PIXEL_SHADING, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
                };
                gpu::Dx12Context::emitBarriers(cmd, {}, postGlassPick);
            }
        } else {
            D3D12_TEXTURE_BARRIER prePick[2]{
                gpu::Dx12Context::makeTextureBarrier(targets.visBuf.resource.Get(),   D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
                gpu::Dx12Context::makeTextureBarrier(targets.depthBuf.resource.Get(), D3D12_BARRIER_SYNC_DEPTH_STENCIL, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE, D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
            };
            gpu::Dx12Context::emitBarriers(cmd, {}, prePick);
        }
    }

    // 7c. Optional 3D Depth-Tested World Lines (dangling SplinePatch spans, unselected cages & 3D curves)
    if (!skipShadingAndBlit && !opts.worldLines.empty()) {
        const u32 lvCount = static_cast<u32>(opts.worldLines.size()) & ~1u;
        if (lvCount >= 2u) {
            if (!worldLinesBuf_.valid() || worldLinesCap_ < lvCount) {
                ctx_->destroyBuffer(worldLinesBuf_);
                worldLinesCap_ = std::max({lvCount, worldLinesCap_ * 2u, 4096u});
                worldLinesBuf_ = ctx_->createBuffer(
                    static_cast<u64>(worldLinesCap_) * sizeof(WorldLineVertex),
                    D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, L"WorldLinesBuf");
                ctx_->createBufferSrv(worldLinesBuf_, worldLinesCap_, sizeof(WorldLineVertex), false);
            }
            const u64 bytes = static_cast<u64>(lvCount) * sizeof(WorldLineVertex);
            auto ul = ctx_->allocFrameUpload(frameIdx, bytes, 16);
            std::memcpy(ul.cpu, opts.worldLines.data(), static_cast<size_t>(bytes));

            auto wlPre = gpu::Dx12Context::makeBufferBarrier(
                worldLinesBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY,
                D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_DEST);
            gpu::Dx12Context::emitBarriers(cmd, {&wlPre, 1}, {});
            cmd->CopyBufferRegion(worldLinesBuf_.resource.Get(), 0, ul.resource, ul.offset, bytes);

            std::vector<D3D12_TEXTURE_BARRIER> tBars;
            if (!colorInRtv) {
                tBars.push_back(gpu::Dx12Context::makeTextureBarrier(
                    targets.colorTex.resource.Get(),
                    D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_RENDER_TARGET,
                    D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_RENDER_TARGET,
                    D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_RENDER_TARGET));
                colorInRtv = true;
            }
            const bool useSolidWorldDepth = !isPureWireOrIso && (mode != ShadingMode::Off);
            if (useSolidWorldDepth) {
                tBars.push_back(gpu::Dx12Context::makeTextureBarrier(
                    targets.depthBuf.resource.Get(),
                    D3D12_BARRIER_SYNC_COMPUTE_SHADING | D3D12_BARRIER_SYNC_PIXEL_SHADING, D3D12_BARRIER_SYNC_DEPTH_STENCIL,
                    D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_READ,
                    D3D12_BARRIER_LAYOUT_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_READ));
                depthInReadOnly = true;
            }

            auto wlPost = gpu::Dx12Context::makeBufferBarrier(
                worldLinesBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_VERTEX_SHADING,
                D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_SHADER_RESOURCE);
            gpu::Dx12Context::emitBarriers(cmd, {&wlPost, 1}, tBars);

            const D3D12_CPU_DESCRIPTOR_HANDLE* wlDsv =
                isPureWireOrIso ? &wireDepthDsv : (useSolidWorldDepth ? &dsvRo : nullptr);
            cmd->RSSetViewports(1, &vp);
            cmd->RSSetScissorRects(1, &scissor);
            cmd->OMSetRenderTargets(1, &colorRtv, FALSE, wlDsv);
            cmd->SetPipelineState((mode == ShadingMode::Off) ? psoWorldLinesNoDepth_.Get() : psoWorldLinesDepth_.Get());
            cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
            WorldLinePushConstants wlPush{worldLinesBuf_.srvIndex, lvCount, 0u, 0u};
            cmd->SetGraphicsRoot32BitConstants(0, sizeof(wlPush) / 4, &wlPush, 0);
            cmd->DrawInstanced(lvCount, 1u, 0u, 0u);
        }
    }

    // 8. Instant 1-Thread GPU Picking from VisBuf + Depth
    if (depthInReadOnly) {
        auto dToSrv = gpu::Dx12Context::makeTextureBarrier(
            targets.depthBuf.resource.Get(),
            D3D12_BARRIER_SYNC_DEPTH_STENCIL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_DEPTH_STENCIL_READ, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
            D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_READ, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE);
        gpu::Dx12Context::emitBarriers(cmd, {}, {&dToSrv, 1});
        depthInReadOnly = false;
    }
    const bool detachedPick = opts.pickScene && opts.pickWindowId != 0;
    const bool needPick = writePickAndStats || detachedPick;
    if (needPick) {
        auto pb = gpu::Dx12Context::makeBufferBarrier(
            pickResultBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS);
        gpu::Dx12Context::emitBarriers(cmd, {&pb, 1}, {});
        PickPushConstants pickPush{pickResultBuf_.uavIndex, cursorX, cursorY, 0u};
        cmd->SetPipelineState(psoPick_.Get());
        cmd->SetComputeRoot32BitConstants(0, sizeof(pickPush) / 4, &pickPush, 0);
        cmd->Dispatch(1u, 1u, 1u);
    }

    // 9. Copy readbacks (counters + pick) and blit ColorTex -> BackBuffer
    {
        D3D12_BUFFER_BARRIER rbPre[2]{
            gpu::Dx12Context::makeBufferBarrier(
                countersBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY,
                D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_SOURCE),
            gpu::Dx12Context::makeBufferBarrier(
                pickResultBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COPY,
                D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_COPY_SOURCE),
        };
        if (!skipShadingAndBlit) {
            D3D12_TEXTURE_BARRIER postShade[4]{
                gpu::Dx12Context::makeTextureBarrier(
                    targets.colorTex.resource.Get(),
                    colorInRtv ? D3D12_BARRIER_SYNC_RENDER_TARGET : D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COPY,
                    colorInRtv ? D3D12_BARRIER_ACCESS_RENDER_TARGET : D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_COPY_SOURCE,
                    colorInRtv ? D3D12_BARRIER_LAYOUT_RENDER_TARGET : D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_COPY_SOURCE),
                gpu::Dx12Context::makeTextureBarrier(
                    targets.visBuf.resource.Get(),
                    D3D12_BARRIER_SYNC_COMPUTE_SHADING | D3D12_BARRIER_SYNC_PIXEL_SHADING, D3D12_BARRIER_SYNC_RENDER_TARGET,
                    D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_RENDER_TARGET,
                    D3D12_BARRIER_LAYOUT_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET),
                gpu::Dx12Context::makeTextureBarrier(
                    targets.depthBuf.resource.Get(),
                    D3D12_BARRIER_SYNC_COMPUTE_SHADING | D3D12_BARRIER_SYNC_PIXEL_SHADING, D3D12_BARRIER_SYNC_DEPTH_STENCIL,
                    D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE,
                    D3D12_BARRIER_LAYOUT_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE),
                gpu::Dx12Context::makeTextureBarrier(
                    targets.motionTex.resource.Get(),
                    D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_ALL,
                    D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_COMMON,
                    D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_COMMON),
            };
            gpu::Dx12Context::emitBarriers(cmd, {rbPre, needPick ? 2u : 1u}, postShade);
        } else {
            D3D12_TEXTURE_BARRIER postPick[2]{
                gpu::Dx12Context::makeTextureBarrier(
                    targets.visBuf.resource.Get(),
                    D3D12_BARRIER_SYNC_COMPUTE_SHADING | D3D12_BARRIER_SYNC_PIXEL_SHADING, D3D12_BARRIER_SYNC_RENDER_TARGET,
                    D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_RENDER_TARGET,
                    D3D12_BARRIER_LAYOUT_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET),
                gpu::Dx12Context::makeTextureBarrier(
                    targets.depthBuf.resource.Get(),
                    D3D12_BARRIER_SYNC_COMPUTE_SHADING | D3D12_BARRIER_SYNC_PIXEL_SHADING, D3D12_BARRIER_SYNC_DEPTH_STENCIL,
                    D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE,
                    D3D12_BARRIER_LAYOUT_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE),
            };
            gpu::Dx12Context::emitBarriers(cmd, {rbPre, needPick ? 2u : 1u}, postPick);
        }
    }

    targets.visBufValid                = true;
    targets.visBufCamPosWorld          = camera.positionWorld();
    targets.visBufViewCameraRel        = camera.viewCameraRel();
    targets.visBufViewProjCameraRel    = camera.viewProjCameraRel();
    targets.visBufInvViewProjCameraRel = camera.invViewProjCameraRel();
    targets.visBufCamPoseValid         = true;
    if (writePickAndStats) {
        if (!countersCopied) {
            cmd->CopyBufferRegion(readbackBufs_[frameIdx].resource.Get(), 0, countersBuf_.resource.Get(), multiPage ? 48u : 0u, 48);
        }
        cmd->CopyBufferRegion(readbackBufs_[frameIdx].resource.Get(), kMainPickOffset, pickResultBuf_.resource.Get(), 0, sizeof(PickResultCpu));
        readbackWritten_[frameIdx]   = true;
        readbackPageCount_[frameIdx] = static_cast<u32>(worklistPages_.size());
        readbackMeta_[frameIdx]      = {camera.positionWorld(), cursorX, cursorY, opts.pickPaneTag, true};
        lastCullStats_.totalInstances = instanceCount;
    }
    if (needPick && opts.pickScene) {
        if (detachedPick)
            cmd->CopyBufferRegion(readbackBufs_[frameIdx].resource.Get(), kDetachedPickOffset, pickResultBuf_.resource.Get(), 0, sizeof(PickResultCpu));
        auto& samples = navigation_[frameIdx];
        auto& sample = detachedPick ? samples.detached : samples.main;
        sample = {navigationView(*opts.pickScene, camera, opts.pickWindowId, opts.pickPaneTag,
                                 targets.width, targets.height, mode), cursorX, cursorY, true};
    }

    if (!skipShadingAndBlit) {
        if (dstBackBuffer) {
            auto bbToDst = gpu::Dx12Context::makeTextureBarrier(
                dstBackBuffer,
                D3D12_BARRIER_SYNC_NONE, D3D12_BARRIER_SYNC_COPY,
                D3D12_BARRIER_ACCESS_NO_ACCESS, D3D12_BARRIER_ACCESS_COPY_DEST,
                D3D12_BARRIER_LAYOUT_PRESENT, D3D12_BARRIER_LAYOUT_COPY_DEST);
            gpu::Dx12Context::emitBarriers(cmd, {}, {&bbToDst, 1});

            cmd->CopyResource(dstBackBuffer, targets.colorTex.resource.Get());

            D3D12_TEXTURE_BARRIER afterBlit[2]{
                gpu::Dx12Context::makeTextureBarrier(
                    dstBackBuffer,
                    D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_RENDER_TARGET,
                    D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_RENDER_TARGET,
                    D3D12_BARRIER_LAYOUT_COPY_DEST, D3D12_BARRIER_LAYOUT_RENDER_TARGET),
                gpu::Dx12Context::makeTextureBarrier(
                    targets.colorTex.resource.Get(),
                    D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_RENDER_TARGET,
                    D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_RENDER_TARGET,
                    D3D12_BARRIER_LAYOUT_COPY_SOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET),
            };
            gpu::Dx12Context::emitBarriers(cmd, {}, afterBlit);
        } else {
            auto colorBack = gpu::Dx12Context::makeTextureBarrier(
                targets.colorTex.resource.Get(),
                D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_RENDER_TARGET,
                D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_RENDER_TARGET,
                D3D12_BARRIER_LAYOUT_COPY_SOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET);
            gpu::Dx12Context::emitBarriers(cmd, {}, {&colorBack, 1});
        }
        prof.mark(cmd, frameIdx, "PickAndBlit");
    } else {
        prof.mark(cmd, frameIdx, "VisBufPick");
    }
}

VisBufRenderer::NavigationView VisBufRenderer::navigationView(
        const SceneStore& scene, const ViewportCamera& camera, u32 window, u32 pane,
        u32 width, u32 height, ShadingMode mode) const {
    const Vec3d pos = camera.positionWorld();
    Vec3d right{}, up{}, forward{};
    camera.basisFloat64(right, up, forward);
    return {window, pane, width, height, mode,
            {pickGeometryRevision_, scene.structureRevision(), scene.transformRevision(),
             scene.visibilityRevision(), scene.cadGeneratorRevision(), scene.meshPaletteRevision(),
             scene.materialRevision()},
            {pos.x, pos.y, pos.z, right.x, right.y, right.z, up.x, up.y, up.z,
             forward.x, forward.y, forward.z,
             camera.isOrtho() ? -camera.orthoHalfHeight() : camera.fovYRad64(),
             camera.nearPlane(), camera.farPlane()}};
}

void VisBufRenderer::notePickSubmission(u32 frameIdx, u64 fence) {
    navigation_[frameIdx].fence = fence;
    componentFence_ = fence;
}

void VisBufRenderer::stageComponentPicks(ID3D12GraphicsCommandList7* cmd,
                                        const std::array<ViewportTargets*, 4>& panes) {
    // One readback shared by the visible tiles. No allocation for object mode,
    // no frame ring of images, and no copying while the view is changing.
    componentPixels_ = {};
    componentFence_ = 0;
    u64 bytes = 0;
    auto layout = [&](const gpu::GpuTexture& tex, D3D12_PLACED_SUBRESOURCE_FOOTPRINT& dst) {
        const auto desc = tex.resource->GetDesc();
        constexpr u64 mask = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1;
        const u64 offset = (bytes + mask) & ~mask;
        ctx_->device()->GetCopyableFootprints(&desc, 0, 1, offset, &dst, nullptr, nullptr, nullptr);
        bytes = dst.Offset + u64(dst.Footprint.RowPitch) * dst.Footprint.Height;
    };
    for (size_t i = 0; i < panes.size(); ++i) {
        if (!panes[i] || !panes[i]->visBufValid) continue;
        layout(panes[i]->visBuf, componentPixels_[i].ids);
        layout(panes[i]->depthBuf, componentPixels_[i].depth);
    }
    // At most one 4K view of IDs and reverse Z. Larger views retain pixel picking.
    if (!bytes || bytes > 96ull * 1024 * 1024) {
        componentPixels_ = {};
        ctx_->destroyBuffer(componentReadback_);
        return;
    }
    if (componentReadback_.sizeBytes < bytes) {
        ctx_->destroyBuffer(componentReadback_);
        componentReadback_ = ctx_->createBuffer(bytes, D3D12_HEAP_TYPE_READBACK,
            D3D12_RESOURCE_FLAG_NONE, L"ComponentPicking");
    }
    auto copy = [&](const gpu::GpuTexture& tex, const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& footprint,
                    D3D12_BARRIER_LAYOUT state, D3D12_BARRIER_SYNC sync, D3D12_BARRIER_ACCESS access) {
        D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
        src.pResource = tex.resource.Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.pResource = componentReadback_.resource.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint = footprint;
        auto before = gpu::Dx12Context::makeTextureBarrier(src.pResource, D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY,
            D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_SOURCE, state, D3D12_BARRIER_LAYOUT_COPY_SOURCE);
        gpu::Dx12Context::emitBarriers(cmd, {}, {&before, 1});
        cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        auto after = gpu::Dx12Context::makeTextureBarrier(src.pResource, D3D12_BARRIER_SYNC_COPY, sync,
            D3D12_BARRIER_ACCESS_COPY_SOURCE, access, D3D12_BARRIER_LAYOUT_COPY_SOURCE, state);
        gpu::Dx12Context::emitBarriers(cmd, {}, {&after, 1});
    };
    for (size_t i = 0; i < panes.size(); ++i) {
        if (!componentPixels_[i].ids.Footprint.Width) continue;
        copy(panes[i]->visBuf, componentPixels_[i].ids, D3D12_BARRIER_LAYOUT_RENDER_TARGET,
             D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_ACCESS_RENDER_TARGET);
        copy(panes[i]->depthBuf, componentPixels_[i].depth, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE,
             D3D12_BARRIER_SYNC_DEPTH_STENCIL, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE);
    }
}

bool VisBufRenderer::componentPick(const ViewportTargets& targets, u32 pane, u32 x, u32 y, PickResultCpu& out) const {
    out = {};
    if (pane >= componentPixels_.size() || !componentReadback_.mapped || !componentFence_ ||
        !targets.visBufValid || !targets.visBufCamPoseValid) return false;
    const auto& p = componentPixels_[pane];
    if (p.ids.Footprint.Width != targets.width || p.ids.Footprint.Height != targets.height ||
        x >= targets.width || y >= targets.height) return false;
    const u64 done = ctx_->directFence()->GetCompletedValue();
    if (done < componentFence_ || done == UINT64_MAX) return false;

    // Match csPick, including the visibility flag bit and the pixel center.
    const auto* data = static_cast<const u8*>(componentReadback_.mapped);
    u32 ids[2];
    std::memcpy(ids, data + p.ids.Offset + y * p.ids.Footprint.RowPitch + x * sizeof(ids), sizeof(ids));
    const u32 slot = (ids[0] & 0x7fffffffu) - 1u;
    if (slot >= cachedCpuInstances_.size()) return true;
    std::memcpy(&out.depth, data + p.depth.Offset + y * p.depth.Footprint.RowPitch + x * sizeof(f32), sizeof(f32));
    const auto h = targets.visBufInvViewProjCameraRel.mulVec4({
        (f32(x) + 0.5f) * 2.0f / targets.width - 1.0f, 1.0f - (f32(y) + 0.5f) * 2.0f / targets.height,
        out.depth, 1.0f});
    const f32 inv = 1.0f / std::max(std::abs(h.w), 1e-12f);
    out.hitPosCamRel = {h.x * inv, h.y * inv, h.z * inv};
    out.instanceIdx = slot;
    out.entityRaw = cachedCpuInstances_[slot].entityRaw;
    out.meshletAndTri = ids[1];
    out.hitValid = 1;
    return true;
}

bool VisBufRenderer::navigationPick(const SceneStore& scene, const ViewportCamera& camera,
                                    u32 window, u32 pane, u32 width, u32 height, ShadingMode mode,
                                    u32 x, u32 y, PickResultCpu& out) const {
    out = {};
    if (!ctx_ || !uploadedInstanceCount_ || x >= width || y >= height) return false;
    // Never wait for a frame slot on the input path. Only the latest completed
    // result may answer, including an explicit miss on a different surface.
    const u64 done = ctx_->directFence()->GetCompletedValue();
    if (done == UINT64_MAX) return false;
    u32 best = kInvalidU32;
    u64 newest = 0;
    for (u32 i = 0; i < gpu::kFramesInFlight; ++i) {
        const auto& sample = navigation_[i];
        if (sample.fence > newest && sample.fence <= done) {
            best = i;
            newest = sample.fence;
        }
    }
    if (best == kInvalidU32 || !readbackBufs_[best].mapped) return false;
    const auto& sample = window ? navigation_[best].detached : navigation_[best].main;
    if (!sample.recorded || sample.x != x || sample.y != y ||
        sample.view != navigationView(scene, camera, window, pane, width, height, mode)) return false;
    const u32 offset = window ? kDetachedPickOffset : kMainPickOffset;
    std::memcpy(&out, static_cast<const u8*>(readbackBufs_[best].mapped) + offset, sizeof(out));
    return true;
}

void VisBufRenderer::readCompletedReadbacks(u32 frameIdx) {
    if (!readbackWritten_[frameIdx] || !readbackBufs_[frameIdx].mapped) return;
    const auto* c = static_cast<const u32*>(readbackBufs_[frameIdx].mapped);
    lastCullStats_.pass1DrawMeshlets   = c[0];
    lastCullStats_.pass1Instances      = c[1];
    lastCullStats_.occludedRetested    = c[2];
    lastCullStats_.pass2DrawMeshlets   = c[4];
    lastCullStats_.pass2Instances      = c[5];
    lastCullStats_.totalVisMeshlets    = c[0] + c[4];
    lastCullStats_.totalCandMeshlets   = c[7] + c[8];
    lastCullStats_.drawMeshletOverflow = c[9];
    lastCullStats_.largeItemOverflow   = c[10];
    lastCullStats_.occludedOverflow    = c[11];
    lastCullStats_.worklistPages       = std::max(1u, readbackPageCount_[frameIdx]);

    std::memcpy(&lastPick_, static_cast<const u8*>(readbackBufs_[frameIdx].mapped) + kMainPickOffset, sizeof(PickResultCpu));
    lastPickMeta_ = readbackMeta_[frameIdx];
}

bool VisBufRenderer::pickPixelSync(ViewportTargets& targets,
                                   const ViewportCamera& camera,
                                   u32 instanceCount,
                                   u32 cursorX,
                                   u32 cursorY,
                                   PickResultCpu& outPick) {
    outPick = {};
    if (!ctx_ || !targets.visBufValid || !targets.visBuf.valid() || !targets.depthBuf.valid() ||
        !instancesBuf_.valid() || !syncPickReadback_.mapped || instanceCount == 0 ||
        targets.width == 0 || targets.height == 0) {
        return false;
    }
    const u32 cx = std::min(cursorX, targets.width - 1u);
    const u32 cy = std::min(cursorY, targets.height - 1u);

    auto* cmd = ctx_->beginUtilityCommands();

    auto cbAlloc = ctx_->allocUtilityUpload(sizeof(GpuFrameConstants), 256);
    auto* fc = static_cast<GpuFrameConstants*>(cbAlloc.cpu);
    std::memset(fc, 0, sizeof(GpuFrameConstants));
    fc->viewProjCameraRel    = targets.visBufCamPoseValid ? targets.visBufViewProjCameraRel    : camera.viewProjCameraRel();
    fc->invViewProjCameraRel = targets.visBufCamPoseValid ? targets.visBufInvViewProjCameraRel : camera.invViewProjCameraRel();
    fc->viewCameraRel        = targets.visBufCamPoseValid ? targets.visBufViewCameraRel        : camera.viewCameraRel();
    fc->viewportSize         = {
        static_cast<f32>(targets.width),
        static_cast<f32>(targets.height),
        1.0f / static_cast<f32>(targets.width),
        1.0f / static_cast<f32>(targets.height)
    };
    fc->counts[0]    = instanceCount;
    fc->bindless0[0] = instancesBuf_.srvIndex;
    fc->bindless1[3] = targets.visBuf.srvIndex;
    fc->bindless2[0] = targets.depthBuf.srvIndex;
    cmd->SetComputeRootConstantBufferView(1, cbAlloc.gpu);

    D3D12_TEXTURE_BARRIER preTex[2]{
        gpu::Dx12Context::makeTextureBarrier(
            targets.visBuf.resource.Get(),
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
            D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
        gpu::Dx12Context::makeTextureBarrier(
            targets.depthBuf.resource.Get(),
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
            D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
    };
    auto preBuf = gpu::Dx12Context::makeBufferBarrier(
        pickResultBuf_.resource.Get(),
        D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
        D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS);
    gpu::Dx12Context::emitBarriers(cmd, {&preBuf, 1}, preTex);

    PickPushConstants pickPush{pickResultBuf_.uavIndex, cx, cy, 0u};
    cmd->SetPipelineState(psoPick_.Get());
    cmd->SetComputeRoot32BitConstants(0, sizeof(pickPush) / 4, &pickPush, 0);
    cmd->Dispatch(1u, 1u, 1u);

    auto copyBuf = gpu::Dx12Context::makeBufferBarrier(
        pickResultBuf_.resource.Get(),
        D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COPY,
        D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_COPY_SOURCE);
    D3D12_TEXTURE_BARRIER postTex[2]{
        gpu::Dx12Context::makeTextureBarrier(
            targets.visBuf.resource.Get(),
            D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_RENDER_TARGET,
            D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_RENDER_TARGET,
            D3D12_BARRIER_LAYOUT_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET),
        gpu::Dx12Context::makeTextureBarrier(
            targets.depthBuf.resource.Get(),
            D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_DEPTH_STENCIL,
            D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE,
            D3D12_BARRIER_LAYOUT_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE),
    };
    gpu::Dx12Context::emitBarriers(cmd, {&copyBuf, 1}, postTex);
    cmd->CopyBufferRegion(syncPickReadback_.resource.Get(), 0, pickResultBuf_.resource.Get(), 0, sizeof(PickResultCpu));

    ctx_->submitUtilityCommandsSync();
    std::memcpy(&outPick, syncPickReadback_.mapped, sizeof(PickResultCpu));
    return true;
}

VisBufRenderer::ColorRows VisBufRenderer::readbackRowsSync(const gpu::GpuTexture& texture, const D3D12_BOX& box) {
    if (!ctx_ || !texture.valid() || box.left >= box.right || box.top >= box.bottom ||
        box.right > texture.width || box.bottom > texture.height) return {};
    const u32 w = box.right - box.left, h = box.bottom - box.top;
    const bool hdr = texture.format == DXGI_FORMAT_R32G32B32A32_FLOAT;
    if (!hdr && texture.format != DXGI_FORMAT_R8G8B8A8_UNORM) return {};
    const auto layout = hdr ? D3D12_BARRIER_LAYOUT_SHADER_RESOURCE : D3D12_BARRIER_LAYOUT_RENDER_TARGET;
    const auto access = hdr ? D3D12_BARRIER_ACCESS_SHADER_RESOURCE : D3D12_BARRIER_ACCESS_RENDER_TARGET;
    const u32 rowPitch = alignUpU32(w * (hdr ? 16u : 4u), D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
    const u64 totalBytes = static_cast<u64>(rowPitch) * h;

    if (!colorReadbackBuf_.valid() || colorReadbackBuf_.sizeBytes < totalBytes) {
        ctx_->destroyBuffer(colorReadbackBuf_);
        colorReadbackBuf_ = ctx_->createBuffer(totalBytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, L"ColorReadback");
    }

    auto* cmd = ctx_->beginUtilityCommands();
    auto b0 = gpu::Dx12Context::makeTextureBarrier(
        texture.resource.Get(),
        D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY,
        access, D3D12_BARRIER_ACCESS_COPY_SOURCE,
        layout, D3D12_BARRIER_LAYOUT_COPY_SOURCE);
    gpu::Dx12Context::emitBarriers(cmd, {}, {&b0, 1});

    D3D12_TEXTURE_COPY_LOCATION src{};
    src.pResource        = texture.resource.Get();
    src.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION dst{};
    dst.pResource                         = colorReadbackBuf_.resource.Get();
    dst.Type                              = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Offset            = 0;
    dst.PlacedFootprint.Footprint.Format  = texture.format;
    dst.PlacedFootprint.Footprint.Width   = w;
    dst.PlacedFootprint.Footprint.Height  = h;
    dst.PlacedFootprint.Footprint.Depth   = 1;
    dst.PlacedFootprint.Footprint.RowPitch = rowPitch;

    cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);

    auto b1 = gpu::Dx12Context::makeTextureBarrier(
        texture.resource.Get(),
        D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_ALL,
        D3D12_BARRIER_ACCESS_COPY_SOURCE, access,
        D3D12_BARRIER_LAYOUT_COPY_SOURCE, layout);
    gpu::Dx12Context::emitBarriers(cmd, {}, {&b1, 1});

    ctx_->submitUtilityCommandsSync();

    return {static_cast<const u8*>(colorReadbackBuf_.mapped), rowPitch};
}

std::vector<u8> VisBufRenderer::readbackColorRgbaSync(ViewportTargets& targets) {
    const u32 w = targets.width, h = targets.height;
    const auto [srcBytes, rowPitch] = readbackRowsSync(targets.colorTex, {0,0,0,w,h,1});
    if (!srcBytes) return {};
    std::vector<u8> pixels(static_cast<size_t>(w) * h * 4u);
    for (u32 y = 0; y < h; ++y) {
        std::memcpy(pixels.data() + static_cast<size_t>(y) * w * 4u, srcBytes + static_cast<size_t>(y) * rowPitch, w * 4u);
    }
    return pixels;
}

std::vector<EntityId> VisBufRenderer::marqueeSelectSync(ViewportTargets& targets,
                                                        u32 minX,
                                                        u32 minY,
                                                        u32 maxX,
                                                        u32 maxY,
                                                        u32 instanceCount) {
    std::vector<EntityId> results;
    if (!ctx_ || !targets.visBuf.valid() || !instancesBuf_.valid() || instanceCount == 0) return results;
    if (targets.width == 0 || targets.height == 0) return results;

    const u32 x0 = std::min(minX, targets.width - 1u);
    const u32 y0 = std::min(minY, targets.height - 1u);
    const u32 x1 = std::min(maxX, targets.width - 1u);
    const u32 y1 = std::min(maxY, targets.height - 1u);
    if (x0 > x1 || y0 > y1) return results;

    // Each pixel contributes at most one hit, and the bitset admits each
    // instance only once. Utility commands finish synchronously before reuse.
    const u32 wordCount = 1u + (instanceCount - 1u) / 32u;
    const u64 pixels = u64(x1 - x0 + 1u) * (y1 - y0 + 1u);
    const u32 hitCount = static_cast<u32>(std::min<u64>(pixels, instanceCount));
    if (marqueeBitsBuf_.sizeBytes < u64(wordCount) * 4u) {
        const u32 words = (wordCount + 1023u) & ~1023u;
        ctx_->destroyBuffer(marqueeBitsBuf_);
        marqueeBitsBuf_ = ctx_->createBuffer(u64(words) * 4u, D3D12_HEAP_TYPE_DEFAULT,
                                               D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"MarqueeBits");
        ctx_->createBufferUav(marqueeBitsBuf_, words, 4, true);
    }
    if (marqueeOutBuf_.sizeBytes < (u64(hitCount) + 1u) * 4u) {
        const u32 words = (hitCount + 1024u) & ~1023u;
        ctx_->destroyBuffer(marqueeOutBuf_);
        ctx_->destroyBuffer(marqueeReadbackBuf_);
        marqueeOutBuf_ = ctx_->createBuffer(u64(words) * 4u, D3D12_HEAP_TYPE_DEFAULT,
                                              D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"MarqueeOut");
        ctx_->createBufferUav(marqueeOutBuf_, words, 4, false);
        marqueeReadbackBuf_ = ctx_->createBuffer(u64(words) * 4u, D3D12_HEAP_TYPE_READBACK,
                                                  D3D12_RESOURCE_FLAG_NONE, L"MarqueeReadback");
    }

    ensureDeferredPso(5u);
    ensureDeferredPso(6u);
    auto* cmd = ctx_->beginUtilityCommands();

    // Transition VisBuf RENDER_TARGET -> SHADER_RESOURCE and prepare UAVs
    auto visToSrv = gpu::Dx12Context::makeTextureBarrier(
        targets.visBuf.resource.Get(),
        D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
        D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
        D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE);
    D3D12_BUFFER_BARRIER preUav[2]{
        gpu::Dx12Context::makeBufferBarrier(
            marqueeBitsBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
        gpu::Dx12Context::makeBufferBarrier(
            marqueeOutBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
    };
    gpu::Dx12Context::emitBarriers(cmd, preUav, {&visToSrv, 1});

    MarqueePushConstants push{};
    push.visBufSrv      = targets.visBuf.srvIndex;
    push.instancesSrv   = instancesBuf_.srvIndex;
    push.bitsUav        = marqueeBitsBuf_.uavIndex;
    push.outEntitiesUav = marqueeOutBuf_.uavIndex;
    push.minX           = x0;
    push.minY           = y0;
    push.maxX           = x1;
    push.maxY           = y1;
    push.instanceCount  = instanceCount;
    push.maxOut         = hitCount;
    push.wordCount      = wordCount;

    // 1. Clear bitset & output counter
    cmd->SetPipelineState(psoMarqueeClear_.Get());
    cmd->SetComputeRoot32BitConstants(0, sizeof(push) / 4, &push, 0);
    cmd->Dispatch(std::min(65535u, (wordCount + 63u) / 64u), 1u, 1u);

    D3D12_BUFFER_BARRIER midBar[2]{
        gpu::Dx12Context::makeBufferBarrier(
            marqueeBitsBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
        gpu::Dx12Context::makeBufferBarrier(
            marqueeOutBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
    };
    gpu::Dx12Context::emitBarriers(cmd, midBar, {});

    // 2. Scan rectangle pixels in VisBuf and compact unique EntityId::raw handles
    const u32 rectW = x1 - x0 + 1u;
    const u32 rectH = y1 - y0 + 1u;
    cmd->SetPipelineState(psoMarqueeSelect_.Get());
    cmd->SetComputeRoot32BitConstants(0, sizeof(push) / 4, &push, 0);
    cmd->Dispatch((rectW + 7u) / 8u, (rectH + 7u) / 8u, 1u);

    // 3. Copy compacted results to readback & restore VisBuf layout
    auto outToCopy = gpu::Dx12Context::makeBufferBarrier(
        marqueeOutBuf_.resource.Get(),
        D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COPY,
        D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_COPY_SOURCE);
    auto visBack = gpu::Dx12Context::makeTextureBarrier(
        targets.visBuf.resource.Get(),
        D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_RENDER_TARGET,
        D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_RENDER_TARGET,
        D3D12_BARRIER_LAYOUT_SHADER_RESOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET);
    gpu::Dx12Context::emitBarriers(cmd, {&outToCopy, 1}, {&visBack, 1});

    cmd->CopyBufferRegion(marqueeReadbackBuf_.resource.Get(), 0, marqueeOutBuf_.resource.Get(), 0, (u64(hitCount) + 1u) * 4u);

    ctx_->submitUtilityCommandsSync();

    if (marqueeReadbackBuf_.mapped) {
        const auto* words = static_cast<const u32*>(marqueeReadbackBuf_.mapped);
        const u32 count = std::min(words[0], hitCount);
        results.reserve(count);
        for (u32 i = 0; i < count; ++i) {
            results.push_back(EntityId{words[1u + i]});
        }
    }
    return results;
}

} // namespace frame::render
