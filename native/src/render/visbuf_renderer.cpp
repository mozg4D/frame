#include "render/visbuf_renderer.hpp"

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
};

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
    ctx.destroyTexture(hizTex);
    ctx.destroyTexture(colorTex);
    ctx.destroyTexture(motionTex);
    width = height = hizW = hizH = hizMips = 0;
    hizValid = false;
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
}

// =============================================================================
// VisBufRenderer
// =============================================================================

bool VisBufRenderer::init(gpu::Dx12Context& ctx, const std::filesystem::path& shaderDir) {
    ctx_ = &ctx;
    createPipelines(shaderDir);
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
    ctx_->destroyBuffer(marqueeBitsBuf_);
    ctx_->destroyBuffer(marqueeOutBuf_);
    ctx_->destroyBuffer(marqueeReadbackBuf_);
    for (auto& rb : readbackBufs_) ctx_->destroyBuffer(rb);

    cmdSigDispatchMesh_.Reset();
    cmdSigDispatchCompute_.Reset();
    psoCullInstances_.Reset();
    psoCullLargeMeshlets_.Reset();
    psoFinalizeIndirect_.Reset();
    psoVisBufMesh_.Reset();
    psoVisBufMeshCutout_.Reset();
    psoHizMip0_.Reset();
    psoHizDownsample_.Reset();
    psoVisBufShade_.Reset();
    psoPick_.Reset();
    psoMarqueeClear_.Reset();
    psoMarqueeSelect_.Reset();
    ctx_ = nullptr;
}

void VisBufRenderer::createPipelines(const std::filesystem::path& shaderDir) {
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
    psoMarqueeClear_      = makeComputePso("marquee_clear.dxil",       L"PsoMarqueeClear");
    psoMarqueeSelect_     = makeComputePso("marquee_select.dxil",      L"PsoMarqueeSelect");

    // Direct Mesh Shader + Visibility Buffer Pixel Shader PSO (ZERO Amplification Shader overhead!)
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
    psoDesc.RasterizerState.CullMode          = D3D12_CULL_MODE_NONE; // Closed solids backface-culled via SV_CullPrimitive (det-aware for Symmetry); open CAD sheets remain two-sided!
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

    // Alpha-cutout variant (bound ONLY when scene contains alphaMode==2 Cutout materials, keeping 500k Early-Z 100% pure!)
    auto psCutoutBytes = gpu::Dx12Context::loadShaderBinary(shaderDir / "visbuf_ps_cutout.dxil");
    psoDesc.PS = {psCutoutBytes.data(), psCutoutBytes.size()};
    auto psoCutoutStream = CD3DX12_PIPELINE_STATE_STREAM2(psoDesc);
    D3D12_PIPELINE_STATE_STREAM_DESC cutoutStreamDesc{sizeof(psoCutoutStream), &psoCutoutStream};
    DX_CHECK(dev->CreatePipelineState(&cutoutStreamDesc, IID_PPV_ARGS(&psoVisBufMeshCutout_)));
    psoVisBufMeshCutout_->SetName(L"PsoVisBufDirectMeshShaderCutout");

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

    // 48-byte raw counters buffer
    countersBuf_ = ctx_->createBuffer(
        48, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"CullCounters");
    ctx_->createBufferSrv(countersBuf_, 12, 4, true);
    ctx_->createBufferUav(countersBuf_, 12, 4, true);

    // 80-byte raw ExecuteIndirect args buffer (5 x 16B slots)
    indirectArgsBuf_ = ctx_->createBuffer(
        80, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"IndirectArgs");
    ctx_->createBufferUav(indirectArgsBuf_, 20, 4, true);

    // Static 48-byte zero upload buffer for fast GPU counter reset
    zero48Buf_ = ctx_->createBuffer(48, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, L"Zero48");
    std::memset(zero48Buf_.mapped, 0, 48);

    // 32-byte GPU PickResult buffer
    pickResultBuf_ = ctx_->createBuffer(
        sizeof(PickResultCpu), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"PickResult");
    ctx_->createBufferUav(pickResultBuf_, 1, sizeof(PickResultCpu), false);

    // GPU Marquee selection working buffers (128 KB bitset + 64 KB output + readback)
    const u32 marqueeWords = (kMaxMarqueeInstances + 31u) / 32u;
    marqueeBitsBuf_ = ctx_->createBuffer(
        static_cast<u64>(marqueeWords) * 4ull, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"MarqueeBits");
    ctx_->createBufferUav(marqueeBitsBuf_, marqueeWords, 4, true);

    const u32 marqueeOutCount = kMaxMarqueeResults + 1u;
    marqueeOutBuf_ = ctx_->createBuffer(
        static_cast<u64>(marqueeOutCount) * 4ull, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"MarqueeOut");
    ctx_->createBufferUav(marqueeOutBuf_, marqueeOutCount, 4, false);

    marqueeReadbackBuf_ = ctx_->createBuffer(
        static_cast<u64>(marqueeOutCount) * 4ull, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, L"MarqueeReadback");

    // Per-frame readback buffers (48B counters + 32B pickResult = 80B)
    for (u32 i = 0; i < gpu::kFramesInFlight; ++i) {
        readbackBufs_[i] = ctx_->createBuffer(80, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, L"FrameReadback");
        readbackWritten_[i] = false;
    }

    // Dynamic scene lights buffer (up to 16 GpuSceneLight records)
    lightsBuf_ = ctx_->createBuffer(
        static_cast<u64>(kMaxSceneLights) * sizeof(GpuSceneLight),
        D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_FLAG_NONE,
        L"SceneLights");
    ctx_->createBufferSrv(lightsBuf_, kMaxSceneLights, sizeof(GpuSceneLight), false);
    activeLightCount_ = 0;
}

void VisBufRenderer::uploadMeshes(std::span<const MeshletizedMesh> meshes) {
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

    allDescs.reserve(meshes.size());
    meshVertexBases_.clear();
    meshVertexBases_.reserve(meshes.size());
    for (const auto& m : meshes) {
        GpuMeshDesc d{};
        d.vertexBase          = static_cast<u32>(allVerts.size());
        meshVertexBases_.push_back(d.vertexBase);
        d.meshletBase         = static_cast<u32>(allMeshlets.size());
        d.meshletCount        = m.lod0MeshletCount > 0 ? m.lod0MeshletCount : static_cast<u32>(m.meshlets.size());
        d.meshletVertexBase   = static_cast<u32>(allMlVerts.size());
        d.meshletTriangleBase = static_cast<u32>(allMlTris.size());
        d.totalTriangles      = m.totalTriangles;
        d.lod1MeshletOffset   = m.lod1MeshletOffset;
        d.lod1CountAndFlags   = (m.lod1MeshletCount & 0xFFFFu) |
                                (m.isClosedSolid ? kMeshClosedSolidFlag : 0u) |
                                (m.hasAuthoredUv ? kMeshHasAuthoredUvFlag : 0u) |
                                (m.hasCurvatureMask ? kMeshHasCurvatureMaskFlag : 0u);
        d.matTableBase        = static_cast<u32>(allMatTable.size());
        d.matTableCount       = static_cast<u32>(m.materialTable.size());
        allDescs.push_back(d);

        allVerts.insert(allVerts.end(), m.vertices.begin(), m.vertices.end());
        allMeshlets.insert(allMeshlets.end(), m.meshlets.begin(), m.meshlets.end());
        allMlVerts.insert(allMlVerts.end(), m.meshletVertices.begin(), m.meshletVertices.end());
        allMlTris.insert(allMlTris.end(), m.meshletTriangles.begin(), m.meshletTriangles.end());
        allMatTable.insert(allMatTable.end(), m.materialTable.begin(), m.materialTable.end());
    }

    auto makeAndUpload = [&]<typename T>(gpu::GpuBuffer& buf, const std::vector<T>& vec, const wchar_t* name) {
        const u32 count = std::max<u32>(static_cast<u32>(vec.size()), 1u);
        buf = ctx_->createBuffer(static_cast<u64>(count) * sizeof(T), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, name);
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

void VisBufRenderer::syncInstances(ID3D12GraphicsCommandList7* cmd,
                                   u32 frameIdx,
                                   const std::vector<GpuInstanceData>& cpuInstances,
                                   bool fullUpload,
                                   const std::vector<u32>& dirtySlots) {
    const u32 count = static_cast<u32>(cpuInstances.size());
    uploadedInstanceCount_ = count;
    if (count == 0) return;

    // Grow instance buffer if needed
    if (count > instanceCapacity_) {
        ctx_->waitIdle();
        ctx_->destroyBuffer(instancesBuf_);
        instanceCapacity_ = std::max(count, 65536u);
        instancesBuf_ = ctx_->createBuffer(
            static_cast<u64>(instanceCapacity_) * sizeof(GpuInstanceData),
            D3D12_HEAP_TYPE_DEFAULT,
            D3D12_RESOURCE_FLAG_NONE,
            L"GpuInstances");
        ctx_->createBufferSrv(instancesBuf_, instanceCapacity_, sizeof(GpuInstanceData), false);
        fullUpload = true;
    }

    if (fullUpload) {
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
            D3D12_BARRIER_SYNC_ALL_SHADING,
            D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
            D3D12_BARRIER_ACCESS_UNORDERED_ACCESS,
            targets.hizValid ? D3D12_BARRIER_LAYOUT_SHADER_RESOURCE : D3D12_BARRIER_LAYOUT_COMMON,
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
}

void VisBufRenderer::syncLights(ID3D12GraphicsCommandList7* cmd,
                                u32 frameIdx,
                                std::span<const GpuSceneLight> lights) {
    const u32 count = static_cast<u32>(std::min<size_t>(lights.size(), kMaxSceneLights));
    activeLightCount_ = count;
    if (count == 0 || !lightsBuf_.valid()) return;

    const u64 bytes = static_cast<u64>(count) * sizeof(GpuSceneLight);
    auto alloc = ctx_->allocFrameUpload(frameIdx, bytes, 16);
    std::memcpy(alloc.cpu, lights.data(), static_cast<size_t>(bytes));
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
                                     ID3D12Resource* dstTex,
                                     u32 dstX,
                                     u32 dstY,
                                     ViewportTargets& srcPane) {
    if (!dstTex || !srcPane.colorTex.valid()) return;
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

bool VisBufRenderer::saveRgbaToPngFile(const std::filesystem::path& path, u32 width, u32 height, std::span<const u8> rgba) {
    if (width == 0 || height == 0 || rgba.size() < static_cast<size_t>(width) * height * 4u) return false;
    HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool didInit = SUCCEEDED(coHr);

    bool ok = false;
    {
        gpu::ComPtr<IWICImagingFactory> factory;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) {
            gpu::ComPtr<IWICStream> stream;
            gpu::ComPtr<IWICBitmapEncoder> encoder;
            gpu::ComPtr<IWICBitmapFrameEncode> frame;
            if (SUCCEEDED(factory->CreateStream(&stream)) &&
                SUCCEEDED(stream->InitializeFromFilename(path.wstring().c_str(), GENERIC_WRITE)) &&
                SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
                SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
                SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
                SUCCEEDED(frame->Initialize(nullptr)) &&
                SUCCEEDED(frame->SetSize(width, height))) {
                WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppRGBA;
                if (SUCCEEDED(frame->SetPixelFormat(&fmt))) {
                    // Convert RGBA -> BGRA if WIC encoder negotiates 32bppBGRA
                    if (fmt == GUID_WICPixelFormat32bppBGRA) {
                        std::vector<u8> bgra(static_cast<size_t>(width) * height * 4u);
                        for (size_t i = 0; i < static_cast<size_t>(width) * height; ++i) {
                            bgra[i * 4 + 0] = rgba[i * 4 + 2];
                            bgra[i * 4 + 1] = rgba[i * 4 + 1];
                            bgra[i * 4 + 2] = rgba[i * 4 + 0];
                            bgra[i * 4 + 3] = rgba[i * 4 + 3];
                        }
                        if (SUCCEEDED(frame->WritePixels(height, width * 4u, static_cast<UINT>(bgra.size()), bgra.data())) &&
                            SUCCEEDED(frame->Commit()) &&
                            SUCCEEDED(encoder->Commit())) {
                            ok = true;
                        }
                    } else {
                        std::vector<u8> copy(rgba.begin(), rgba.begin() + static_cast<size_t>(width) * height * 4u);
                        if (SUCCEEDED(frame->WritePixels(height, width * 4u, static_cast<UINT>(copy.size()), copy.data())) &&
                            SUCCEEDED(frame->Commit()) &&
                            SUCCEEDED(encoder->Commit())) {
                            ok = true;
                        }
                    }
                }
            }
        }
    }
    if (didInit) CoUninitialize();
    return ok;
}

void VisBufRenderer::renderViewport(ID3D12GraphicsCommandList7* cmd,
                                    u32 frameIdx,
                                    ViewportTargets& targets,
                                    ID3D12Resource* dstBackBuffer,
                                    const ViewportCamera& camera,
                                    Vec3d /*gpuOrigin*/,
                                    u32 instanceCount,
                                    ShadingMode mode,
                                    bool enableHiZ,
                                    u32 cursorX,
                                    u32 cursorY,
                                    f32 timeSec,
                                    bool enableAutoLod,
                                    const MaterialSystem* materials,
                                    bool skipShadingAndBlit,
                                    bool writePickAndStats) {
    if (targets.width == 0 || targets.height == 0 || !instancesBuf_.valid()) return;

    auto& prof = ctx_->profiler();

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

    // Exact Double-precision modulo for infinite CAD grid phase (zero Float32 jitter!)
    const Vec3d cw = camera.positionWorld();
    fc->cameraWorldPosFrac = {
        static_cast<f32>(std::fmod(cw.x, 1000.0)),
        static_cast<f32>(cw.y),
        static_cast<f32>(std::fmod(cw.z, 1000.0)),
        timeSec
    };

    fc->viewportSize = {
        static_cast<f32>(targets.width),
        static_cast<f32>(targets.height),
        1.0f / static_cast<f32>(targets.width),
        1.0f / static_cast<f32>(targets.height)
    };
    const bool useHiZPass1 = enableHiZ && targets.hizValid && !camera.isOrtho();
    fc->hizParams = {
        static_cast<f32>(targets.hizW),
        static_cast<f32>(targets.hizH),
        static_cast<f32>(targets.hizMips),
        useHiZPass1 ? 1.0f : 0.0f
    };
    fc->projParams = {
        camera.projReverseZ().m[0],
        camera.projReverseZ().m[5],
        camera.projReverseZ().m[0],
        camera.projReverseZ().m[5]
    };

    fc->counts[0] = instanceCount;
    fc->counts[1] = kMaxDrawMeshlets;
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

    fc->bindless3[0] = (materials && materials->materialCount() > 0) ? materials->materialsSrv() : kInvalidU32;
    fc->bindless3[1] = meshMatTableBuf_.valid() ? meshMatTableBuf_.srvIndex : kInvalidU32;
    fc->bindless3[2] = materials ? materials->materialCount() : 0u;
    fc->bindless3[3] = 0u;

    const u32 viewFlags = (camera.isOrtho() ? 1u : 0u) | (static_cast<u32>(camera.viewKind()) << 1u);
    fc->bindless4[0] = lightsBuf_.valid() ? lightsBuf_.srvIndex : kInvalidU32;
    fc->bindless4[1] = activeLightCount_;
    fc->bindless4[2] = viewFlags;
    fc->bindless4[3] = materials ? materials->envBindingWord() : kInvalidU32;

    cmd->SetComputeRootConstantBufferView(1, cbAlloc.gpu);
    cmd->SetGraphicsRootConstantBufferView(1, cbAlloc.gpu);
    lastFrameConstantsGpu_ = cbAlloc.gpu;

    // 2. Zero cull counters (48 bytes)
    {
        auto b0 = gpu::Dx12Context::makeBufferBarrier(
            countersBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY,
            D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_DEST);
        gpu::Dx12Context::emitBarriers(cmd, {&b0, 1}, {});
        cmd->CopyBufferRegion(countersBuf_.resource.Get(), 0, zero48Buf_.resource.Get(), 0, 48);
        auto b1 = gpu::Dx12Context::makeBufferBarrier(
            countersBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS);
        gpu::Dx12Context::emitBarriers(cmd, {&b1, 1}, {});
    }

    // Helper: runs Stage0 Finalize -> LargeMeshletCull (64-lane full waves) -> Stage1 Finalize -> Direct MS+PS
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
    cullPush.maxOccluded     = kMaxOccludedList;
    cullPush.maxLargeItems   = kMaxLargeItems;
    cullPush.lodFlags        = enableAutoLod ? 1u : 0u;

    const bool hasCutout    = materials && materials->hasAlphaCutoutMaterials();
    const bool doTransLayer = !skipShadingAndBlit && materials && materials->hasTransparentMaterials() &&
                              (mode == ShadingMode::Solid || mode == ShadingMode::SolidWire || mode == ShadingMode::SolidIsoparms);
    const u32  opaqueFilter = doTransLayer ? 1u : 0u;

    const D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<f32>(targets.width), static_cast<f32>(targets.height), 0.0f, 1.0f};
    const D3D12_RECT scissor{0, 0, static_cast<LONG>(targets.width), static_cast<LONG>(targets.height)};
    const D3D12_CPU_DESCRIPTOR_HANDLE visRtv = ctx_->rtvHeap().cpu(targets.visBuf.rtvIndex);
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv    = ctx_->dsvHeap().cpu(targets.depthBuf.dsvIndex);

    auto finishCullAndDrawPass = [&](u32 passIdx, bool clearTargets, u32 passFilter, bool profileMark = true) {
        cullPush.passIndex  = passIdx;
        cullPush.stageIndex = 0u;

        // Barrier after csCullInstances -> Stage 0 finalize (prepares LargeMeshlets dispatch & Pass 2 occ dispatch)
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

        // Execute csCullLargeMeshlets for meshes with >8 meshlets (0 groups = free no-op if none!)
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

        // Stage 1 finalize -> Direct DispatchMesh arguments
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

        // Direct MS + PS Visibility Buffer Rasterization (ZERO Amplification Shader!)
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

        if (clearTargets) {
            const FLOAT clearVis[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            cmd->ClearRenderTargetView(visRtv, clearVis, 0, nullptr);
            cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 0.0f, 0, 0, nullptr);
        }

        cmd->RSSetViewports(1, &vp);
        cmd->RSSetScissorRects(1, &scissor);
        cmd->OMSetRenderTargets(1, &visRtv, FALSE, &dsv);
        const bool bindCutout = hasCutout && (passFilter != 2u);
        cmd->SetPipelineState(bindCutout ? psoVisBufMeshCutout_.Get() : psoVisBufMesh_.Get());

        VisMeshPushConstants meshPush{drawMeshletsBuf_.srvIndex, countersBuf_.srvIndex, passIdx, passFilter | (bindCutout ? 4u : 0u)};
        cmd->SetGraphicsRoot32BitConstants(0, sizeof(meshPush) / 4, &meshPush, 0);
        cmd->ExecuteIndirect(cmdSigDispatchMesh_.Get(), 1, indirectArgsBuf_.resource.Get(), passIdx == 0u ? 16u : 64u, nullptr, 0);
        if (profileMark) prof.mark(cmd, frameIdx, passIdx == 0u ? "VisBufPass1" : "VisBufPass2");
    };

    // 3. Pass 1: Frustum + Prev-Hi-Z Instance & Inline Meshlet Culling -> Direct MS+PS
    cmd->SetPipelineState(psoCullInstances_.Get());
    cmd->SetComputeRoot32BitConstants(0, sizeof(cullPush) / 4, &cullPush, 0);
    cmd->Dispatch((instanceCount + 63u) / 64u, 1u, 1u);
    finishCullAndDrawPass(0u, true, opaqueFilter, true);

    // 4. Build Hi-Z Pyramid from Pass 1 Depth (Perspective views only)
    if (enableHiZ && !camera.isOrtho()) {
        buildHiZ(cmd, targets);
        prof.mark(cmd, frameIdx, "HiZBuild1");
    }

    // 5. Pass 2: Retest Hi-Z Occluded Instances against freshly built current-frame Hi-Z (zero popping!)
    if (useHiZPass1) {
        D3D12_BUFFER_BARRIER bPreP2[4]{
            gpu::Dx12Context::makeBufferBarrier(
                drawMeshletsBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_DRAW, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
            gpu::Dx12Context::makeBufferBarrier(
                largeItemsBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
            gpu::Dx12Context::makeBufferBarrier(
                countersBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_DRAW, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
            gpu::Dx12Context::makeBufferBarrier(
                occludedListBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_SHADER_RESOURCE),
        };
        gpu::Dx12Context::emitBarriers(cmd, bPreP2, {});

        cullPush.passIndex  = 1u;
        cullPush.stageIndex = 0u;
        cmd->SetPipelineState(psoCullInstances_.Get());
        cmd->SetComputeRoot32BitConstants(0, sizeof(cullPush) / 4, &cullPush, 0);
        cmd->ExecuteIndirect(cmdSigDispatchCompute_.Get(), 1, indirectArgsBuf_.resource.Get(), 32u, nullptr, 0);
        finishCullAndDrawPass(1u, false, opaqueFilter, true);

        buildHiZ(cmd, targets);
        prof.mark(cmd, frameIdx, "HiZBuild2");
    }

    bool countersCopied = false;

    // 7. Single-Pass Visibility Buffer Shading + Motion Vectors + World Grid (skipped in DXR Render modes, which run Path Tracer instead!)
    if (!skipShadingAndBlit) {
        D3D12_TEXTURE_BARRIER preShade[4]{
            gpu::Dx12Context::makeTextureBarrier(
                targets.visBuf.resource.Get(),
                D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
                D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
            gpu::Dx12Context::makeTextureBarrier(
                targets.depthBuf.resource.Get(),
                D3D12_BARRIER_SYNC_DEPTH_STENCIL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
                D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
            gpu::Dx12Context::makeTextureBarrier(
                targets.colorTex.resource.Get(),
                D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS,
                D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS),
            gpu::Dx12Context::makeTextureBarrier(
                targets.motionTex.resource.Get(),
                D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS,
                D3D12_BARRIER_LAYOUT_COMMON, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS),
        };
        gpu::Dx12Context::emitBarriers(cmd, {}, preShade);

        cmd->SetPipelineState(psoVisBufShade_.Get());
        cmd->Dispatch((targets.width + 7u) / 8u, (targets.height + 7u) / 8u, 1u);
        prof.mark(cmd, frameIdx, "VisBufShade");

        // 7b. Optional Transparent Layer Composite Pass (runs ONLY when scene has glass/transparent materials! Zero cost on 500k opaque!)
        if (doTransLayer) {
            if (writePickAndStats) {
                auto cbSnap = gpu::Dx12Context::makeBufferBarrier(
                    countersBuf_.resource.Get(),
                    D3D12_BARRIER_SYNC_ALL_SHADING, D3D12_BARRIER_SYNC_COPY,
                    D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_COPY_SOURCE);
                gpu::Dx12Context::emitBarriers(cmd, {&cbSnap, 1}, {});
                cmd->CopyBufferRegion(readbackBufs_[frameIdx].resource.Get(), 0, countersBuf_.resource.Get(), 0, 48);
                countersCopied = true;
            }
            // Reset counters & restore visBuf/depthBuf for transparent draw against opaque depth!
            D3D12_BUFFER_BARRIER bTransZero[3]{
                gpu::Dx12Context::makeBufferBarrier(
                    countersBuf_.resource.Get(),
                    D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY,
                    D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_DEST),
                gpu::Dx12Context::makeBufferBarrier(
                    drawMeshletsBuf_.resource.Get(),
                    D3D12_BARRIER_SYNC_DRAW, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                    D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
                gpu::Dx12Context::makeBufferBarrier(
                    largeItemsBuf_.resource.Get(),
                    D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                    D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
            };
            D3D12_TEXTURE_BARRIER tTransDraw[2]{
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
            gpu::Dx12Context::emitBarriers(cmd, bTransZero, tTransDraw);
            cmd->CopyBufferRegion(countersBuf_.resource.Get(), 0, zero48Buf_.resource.Get(), 0, 48);
            auto bCntReady = gpu::Dx12Context::makeBufferBarrier(
                countersBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS);
            gpu::Dx12Context::emitBarriers(cmd, {&bCntReady, 1}, {});

            cullPush.passIndex  = 0u;
            cullPush.stageIndex = 0u;
            cullPush.lodFlags   = (enableAutoLod ? 1u : 0u) | 2u; // bit 1 = skipHiZ for exact frustum-only glass pass
            cmd->SetPipelineState(psoCullInstances_.Get());
            cmd->SetComputeRoot32BitConstants(0, sizeof(cullPush) / 4, &cullPush, 0);
            cmd->Dispatch((instanceCount + 63u) / 64u, 1u, 1u);
            finishCullAndDrawPass(0u, false, 2u, false);

            // Bind transparent-composite CBV (bindless3[3] = 1u) and blend glass over already-shaded opaque colorTex!
            auto cbTrans = ctx_->allocFrameUpload(frameIdx, sizeof(GpuFrameConstants), 256);
            std::memcpy(cbTrans.cpu, fc, sizeof(GpuFrameConstants));
            static_cast<GpuFrameConstants*>(cbTrans.cpu)->bindless3[3] = 1u;
            cmd->SetComputeRootConstantBufferView(1, cbTrans.gpu);

            D3D12_TEXTURE_BARRIER preTransShade[3]{
                gpu::Dx12Context::makeTextureBarrier(
                    targets.visBuf.resource.Get(),
                    D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                    D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
                    D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
                gpu::Dx12Context::makeTextureBarrier(
                    targets.depthBuf.resource.Get(),
                    D3D12_BARRIER_SYNC_DEPTH_STENCIL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                    D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
                    D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
                gpu::Dx12Context::makeTextureBarrier(
                    targets.colorTex.resource.Get(),
                    D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                    D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS,
                    D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS),
            };
            gpu::Dx12Context::emitBarriers(cmd, {}, preTransShade);

            cmd->SetPipelineState(psoVisBufShade_.Get());
            cmd->Dispatch((targets.width + 7u) / 8u, (targets.height + 7u) / 8u, 1u);
            cmd->SetComputeRootConstantBufferView(1, cbAlloc.gpu);
        }
    } else {
        D3D12_TEXTURE_BARRIER prePick[2]{
            gpu::Dx12Context::makeTextureBarrier(
                targets.visBuf.resource.Get(),
                D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
                D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
            gpu::Dx12Context::makeTextureBarrier(
                targets.depthBuf.resource.Get(),
                D3D12_BARRIER_SYNC_DEPTH_STENCIL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
                D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE, D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
                D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE, D3D12_BARRIER_LAYOUT_SHADER_RESOURCE),
        };
        gpu::Dx12Context::emitBarriers(cmd, {}, prePick);
    }

    // 8. Instant 1-Thread GPU Picking from VisBuf + Depth
    {
        auto pb = gpu::Dx12Context::makeBufferBarrier(
            pickResultBuf_.resource.Get(),
            D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COMPUTE_SHADING,
            D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_UNORDERED_ACCESS);
        gpu::Dx12Context::emitBarriers(cmd, {&pb, 1}, {});
    }
    PickPushConstants pickPush{pickResultBuf_.uavIndex, cursorX, cursorY, 0u};
    cmd->SetPipelineState(psoPick_.Get());
    cmd->SetComputeRoot32BitConstants(0, sizeof(pickPush) / 4, &pickPush, 0);
    cmd->Dispatch(1u, 1u, 1u);

    // 9. Copy readbacks (counters + pick) and blit ColorTex -> BackBuffer
    {
        D3D12_BUFFER_BARRIER rbPre[2]{
            gpu::Dx12Context::makeBufferBarrier(
                countersBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_ALL_SHADING, D3D12_BARRIER_SYNC_COPY,
                D3D12_BARRIER_ACCESS_SHADER_RESOURCE, D3D12_BARRIER_ACCESS_COPY_SOURCE),
            gpu::Dx12Context::makeBufferBarrier(
                pickResultBuf_.resource.Get(),
                D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COPY,
                D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_COPY_SOURCE),
        };
        if (!skipShadingAndBlit) {
            D3D12_TEXTURE_BARRIER postShade[4]{
                gpu::Dx12Context::makeTextureBarrier(
                    targets.colorTex.resource.Get(),
                    D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COPY,
                    D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_COPY_SOURCE,
                    D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_COPY_SOURCE),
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
                gpu::Dx12Context::makeTextureBarrier(
                    targets.motionTex.resource.Get(),
                    D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_ALL,
                    D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_COMMON,
                    D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS, D3D12_BARRIER_LAYOUT_COMMON),
            };
            gpu::Dx12Context::emitBarriers(cmd, rbPre, postShade);
        } else {
            D3D12_TEXTURE_BARRIER postPick[2]{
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
            gpu::Dx12Context::emitBarriers(cmd, rbPre, postPick);
        }
    }

    if (writePickAndStats) {
        if (!countersCopied) {
            cmd->CopyBufferRegion(readbackBufs_[frameIdx].resource.Get(), 0,  countersBuf_.resource.Get(), 0, 48);
        }
        cmd->CopyBufferRegion(readbackBufs_[frameIdx].resource.Get(), 48, pickResultBuf_.resource.Get(), 0, 32);
        readbackWritten_[frameIdx] = true;
        lastCullStats_.totalInstances = instanceCount;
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

void VisBufRenderer::readCompletedReadbacks(u32 frameIdx) {
    if (!readbackWritten_[frameIdx] || !readbackBufs_[frameIdx].mapped) return;
    const auto* c = static_cast<const u32*>(readbackBufs_[frameIdx].mapped);
    lastCullStats_.pass1DrawMeshlets = c[0];
    lastCullStats_.pass1Instances    = c[1];
    lastCullStats_.occludedRetested  = c[2];
    lastCullStats_.pass2DrawMeshlets = c[4];
    lastCullStats_.pass2Instances    = c[5];
    lastCullStats_.totalVisMeshlets  = c[0] + c[4];
    lastCullStats_.totalCandMeshlets = c[7] + c[8];

    std::memcpy(&lastPick_, static_cast<const u8*>(readbackBufs_[frameIdx].mapped) + 48, sizeof(PickResultCpu));
}

std::vector<u8> VisBufRenderer::readbackColorRgbaSync(ViewportTargets& targets) {
    ctx_->waitIdle();
    const u32 w = targets.width;
    const u32 h = targets.height;
    const u32 rowPitch = alignUpU32(w * 4u, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
    const u64 totalBytes = static_cast<u64>(rowPitch) * h;

    gpu::GpuBuffer rb = ctx_->createBuffer(totalBytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, L"ColorReadback");

    auto* cmd = ctx_->beginFrameCommands(0);
    auto b0 = gpu::Dx12Context::makeTextureBarrier(
        targets.colorTex.resource.Get(),
        D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_COPY,
        D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COPY_SOURCE,
        D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_COPY_SOURCE);
    gpu::Dx12Context::emitBarriers(cmd, {}, {&b0, 1});

    D3D12_TEXTURE_COPY_LOCATION src{};
    src.pResource        = targets.colorTex.resource.Get();
    src.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION dst{};
    dst.pResource                         = rb.resource.Get();
    dst.Type                              = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Offset            = 0;
    dst.PlacedFootprint.Footprint.Format  = DXGI_FORMAT_R8G8B8A8_UNORM;
    dst.PlacedFootprint.Footprint.Width   = w;
    dst.PlacedFootprint.Footprint.Height  = h;
    dst.PlacedFootprint.Footprint.Depth   = 1;
    dst.PlacedFootprint.Footprint.RowPitch = rowPitch;

    cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);

    auto b1 = gpu::Dx12Context::makeTextureBarrier(
        targets.colorTex.resource.Get(),
        D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_RENDER_TARGET,
        D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_RENDER_TARGET,
        D3D12_BARRIER_LAYOUT_COPY_SOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET);
    gpu::Dx12Context::emitBarriers(cmd, {}, {&b1, 1});

    const u64 fv = ctx_->submitFrameCommands(0);
    ctx_->waitForFenceValue(fv);

    std::vector<u8> pixels(static_cast<size_t>(w) * h * 4u);
    const auto* srcBytes = static_cast<const u8*>(rb.mapped);
    for (u32 y = 0; y < h; ++y) {
        std::memcpy(pixels.data() + static_cast<size_t>(y) * w * 4u, srcBytes + static_cast<size_t>(y) * rowPitch, w * 4u);
    }
    ctx_->destroyBuffer(rb);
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

    const u32 clampedInst = std::min(instanceCount, kMaxMarqueeInstances);
    const u32 wordCount   = (clampedInst + 31u) / 32u;

    ctx_->waitIdle();
    auto* cmd = ctx_->beginFrameCommands(0);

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
    push.instanceCount  = clampedInst;
    push.maxOut         = kMaxMarqueeResults;
    push.wordCount      = wordCount;

    // 1. Clear bitset & output counter
    cmd->SetPipelineState(psoMarqueeClear_.Get());
    cmd->SetComputeRoot32BitConstants(0, sizeof(push) / 4, &push, 0);
    cmd->Dispatch((wordCount + 63u) / 64u, 1u, 1u);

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

    cmd->CopyResource(marqueeReadbackBuf_.resource.Get(), marqueeOutBuf_.resource.Get());

    const u64 fv = ctx_->submitFrameCommands(0);
    ctx_->waitForFenceValue(fv);

    if (marqueeReadbackBuf_.mapped) {
        const auto* words = static_cast<const u32*>(marqueeReadbackBuf_.mapped);
        const u32 count = std::min(words[0], kMaxMarqueeResults);
        results.reserve(count);
        for (u32 i = 0; i < count; ++i) {
            results.push_back(EntityId{words[1u + i]});
        }
    }
    return results;
}

} // namespace frame::render
