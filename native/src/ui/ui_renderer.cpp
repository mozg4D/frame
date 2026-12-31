#include "ui/ui_renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace frame::ui {

namespace {
struct UiPushConstants {
    u32 quadsSrv;
    u32 stripes;
    f32 invWidth;
    f32 invHeight;
    u32 baseQuadIdx;
};
} // namespace

void UiRenderer::refreshTextSettings() {
    BOOL enabled=FALSE;
    UINT type=0,order=0;
    systemStripes_=0;
    if (!SystemParametersInfoW(SPI_GETFONTSMOOTHING,0,&enabled,0) || !enabled ||
        !SystemParametersInfoW(SPI_GETFONTSMOOTHINGTYPE,0,&type,0) || type!=FE_FONTSMOOTHINGCLEARTYPE ||
        !SystemParametersInfoW(SPI_GETFONTSMOOTHINGORIENTATION,0,&order,0)) return;
    if (order==FE_FONTSMOOTHINGORIENTATIONRGB) systemStripes_=1;
    if (order==FE_FONTSMOOTHINGORIENTATIONBGR) systemStripes_=2;
}

bool UiRenderer::init(gpu::Dx12Context& ctx, const std::filesystem::path& shaderDir) {
    ctx_ = &ctx;
    refreshTextSettings();
    if (!textAtlas_.init(ctx)) return false;
    if (!iconAtlas_.init(ctx)) return false;

    auto vsBytes = gpu::Dx12Context::loadShaderBinary(shaderDir / "ui_vs.dxil");
    auto psBytes = gpu::Dx12Context::loadShaderBinary(shaderDir / "ui_ps.dxil");

    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature = ctx.globalRootSignature();
    desc.VS = {vsBytes.data(), vsBytes.size()};
    desc.PS = {psBytes.data(), psBytes.size()};

    desc.BlendState.RenderTarget[0].BlendEnable           = TRUE;
    desc.BlendState.RenderTarget[0].SrcBlend              = D3D12_BLEND_ONE;
    desc.BlendState.RenderTarget[0].DestBlend             = D3D12_BLEND_INV_SRC1_COLOR;
    desc.BlendState.RenderTarget[0].BlendOp               = D3D12_BLEND_OP_ADD;
    desc.BlendState.RenderTarget[0].SrcBlendAlpha         = D3D12_BLEND_ONE;
    desc.BlendState.RenderTarget[0].DestBlendAlpha        = D3D12_BLEND_INV_SRC_ALPHA;
    desc.BlendState.RenderTarget[0].BlendOpAlpha          = D3D12_BLEND_OP_ADD;
    desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

    desc.SampleMask                        = UINT_MAX;
    desc.RasterizerState.FillMode          = D3D12_FILL_MODE_SOLID;
    desc.RasterizerState.CullMode          = D3D12_CULL_MODE_NONE;
    desc.RasterizerState.DepthClipEnable   = FALSE;
    desc.DepthStencilState.DepthEnable     = FALSE;
    desc.PrimitiveTopologyType             = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    desc.NumRenderTargets                  = 1;
    desc.RTVFormats[0]                     = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc                        = {1, 0};

    DX_CHECK(ctx.device()->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&psoUi_)));
    psoUi_->SetName(L"PsoNativeUiSdf");

    for (u32 i = 0; i < gpu::kFramesInFlight; ++i) {
        quadBuffers_[i] = ctx.createBuffer(
            static_cast<u64>(kInitialQuads) * sizeof(GpuUiQuad),
            D3D12_HEAP_TYPE_UPLOAD,
            D3D12_RESOURCE_FLAG_NONE,
            L"UiQuadBuffer");
        ctx.createBufferSrv(quadBuffers_[i], kInitialQuads, sizeof(GpuUiQuad), false);
    }

    quads_.reserve(2048);
    return true;
}

void UiRenderer::shutdown() {
    if (!ctx_) return;
    ctx_->waitIdle();
    for (auto& b : quadBuffers_) ctx_->destroyBuffer(b);
    psoUi_.Reset();
    iconAtlas_.shutdown();
    textAtlas_.shutdown();
    ctx_ = nullptr;
}

void UiRenderer::beginFrame(u32 viewportWidth, u32 viewportHeight, f32 uiScale) {
    stripes_=uiScale<1.75f?systemStripes_:0u;
    viewportW_ = std::max(viewportWidth, 1u);
    viewportH_ = std::max(viewportHeight, 1u);
    iconAtlas_.ensureScale(uiScale);
    quads_.clear();
    textAtlas_.beginFrame();
    passStart_ = 0u;
}

void UiRenderer::beginSubPass(u32 viewportWidth, u32 viewportHeight, f32 uiScale) {
    stripes_=uiScale<1.75f?systemStripes_:0u;
    viewportW_ = std::max(viewportWidth, 1u);
    viewportH_ = std::max(viewportHeight, 1u);
    if (quads_.empty()) {
        iconAtlas_.ensureScale(uiScale);
    }
    passStart_ = static_cast<u32>(quads_.size());
}

void UiRenderer::pushRect(Vec4f rectPx, Vec4f clipPx, u32 fillRgba8, f32 radiusPx,
                          u32 borderRgba8, f32 borderWidthPx,
                          bool topOnlyRadius, u32 borderTopRgba8, f32 borderTopWidthPx) {
    GpuUiQuad q{};
    q.rectPx        = rectPx;
    q.uvRect        = {0, 0, 1, 1};
    q.clipRectPx    = clipPx;
    q.colorRgba8    = fillRgba8;
    q.borderRgba8   = borderRgba8;
    q.radiusPx      = radiusPx;
    q.borderWidthPx = borderWidthPx;
    q.kindAndTex    = topOnlyRadius ? 0x100u : 0u;
    q.pad0          = borderTopRgba8;
    std::memcpy(&q.pad1, &borderTopWidthPx, sizeof(f32));
    quads_.push_back(q);
}

void UiRenderer::pushCheckerRect(Vec4f rectPx, Vec4f clipPx, u32 colorARgba8, u32 colorBRgba8,
                                 f32 cellPx, f32 radiusPx) {
    GpuUiQuad q{};
    q.rectPx        = rectPx;
    q.uvRect        = {0, 0, 1, 1};
    q.clipRectPx    = clipPx;
    q.colorRgba8    = colorARgba8;
    q.borderRgba8   = colorBRgba8;
    q.radiusPx      = radiusPx;
    q.borderWidthPx = std::max(cellPx, 4.0f);
    q.kindAndTex    = 8u;
    quads_.push_back(q);
}

void UiRenderer::pushTextureRect(Vec4f rectPx, Vec4f clipPx, u32 textureSrv, f32 radiusPx,
                                 u32 borderRgba8, f32 borderWidthPx, u32 tintRgba8) {
    if (textureSrv == kInvalidU32) return;
    GpuUiQuad q{};
    q.rectPx        = rectPx;
    q.uvRect        = {0, 0, 1, 1};
    q.clipRectPx    = clipPx;
    q.colorRgba8    = tintRgba8;
    q.borderRgba8   = borderRgba8;
    q.radiusPx      = radiusPx;
    q.borderWidthPx = borderWidthPx;
    q.kindAndTex    = 4u | (textureSrv << 8u);
    quads_.push_back(q);
}

void UiRenderer::pushIcon(IconId id, Vec4f targetRectPx, Vec4f clipPx, f32 opacity, u32 tintRgba8) {
    const IconAtlasEntry& e = iconAtlas_.get(id);
    if (!e.valid || iconAtlas_.atlasSrvIndex() == kInvalidU32) return;

    const f32 cx = (targetRectPx.x + targetRectPx.z) * 0.5f;
    const f32 cy = (targetRectPx.y + targetRectPx.w) * 0.5f;
    const f32 x0 = std::floor(cx - e.widthPx * 0.5f);
    const f32 y0 = std::floor(cy - e.heightPx * 0.5f);

    const u32 a = static_cast<u32>(std::clamp(std::lround(((tintRgba8 >> 24) & 0xFFu) * std::clamp(opacity, 0.0f, 1.0f)), 0l, 255l));
    const u32 tint = (tintRgba8 & 0x00FFFFFFu) | (a << 24u);

    GpuUiQuad q{};
    q.rectPx     = {x0, y0, x0 + e.widthPx, y0 + e.heightPx};
    q.uvRect     = e.uvRect;
    q.clipRectPx = clipPx;
    q.colorRgba8 = tint;
    q.kindAndTex = 5u | (iconAtlas_.atlasSrvIndex() << 8u);
    quads_.push_back(q);
}

void UiRenderer::pushHslGradient(Vec4f rectPx, Vec4f clipPx, f32 hDeg, f32 sPct, f32 lPct,
                                 u32 axisMode, f32 radiusPx) {
    GpuUiQuad q{};
    q.rectPx     = rectPx;
    q.uvRect     = {hDeg, sPct, lPct, static_cast<f32>(axisMode)};
    q.clipRectPx = clipPx;
    q.colorRgba8 = 0xFFFFFFFFu;
    q.radiusPx   = radiusPx;
    q.kindAndTex = 6u;
    quads_.push_back(q);
}

void UiRenderer::pushMaterialSphere(Vec4f rectPx, Vec4f clipPx, const MaterialRecord& mat, u32 albedoSrv, bool darkPreviewBg) {
    const u32 r8 = static_cast<u32>(std::clamp(std::lround(mat.rough * 2.55), 0l, 255l));
    const u32 m8 = static_cast<u32>(std::clamp(std::lround(mat.metal * 2.55), 0l, 255l));
    const u32 e8 = static_cast<u32>(std::clamp(std::lround(std::min(mat.emm, 100.0) * 2.55), 0l, 255l));
    const u32 s8 = static_cast<u32>(std::clamp(std::lround(mat.sss * 2.55), 0l, 255l));
    const f32 iorF = static_cast<f32>(std::clamp(mat.ior, 1.0, 4.0));

    GpuUiQuad q{};
    q.rectPx     = rectPx;
    q.uvRect     = {static_cast<f32>(mat.h), static_cast<f32>(mat.s), static_cast<f32>(mat.l), static_cast<f32>(mat.opac)};
    q.clipRectPx = clipPx;
    q.colorRgba8 = 0xFFFFFFFFu;
    q.kindAndTex = 7u | (darkPreviewBg ? 0x100u : 0u);
    q.pad0       = r8 | (m8 << 8u) | (e8 << 16u) | (s8 << 24u);
    std::memcpy(&q.pad1, &iorF, sizeof(f32));
    q.pad2       = albedoSrv;
    quads_.push_back(q);
}

void UiRenderer::pushLine(Vec2f p0Px, Vec2f p1Px, Vec4f clipPx, f32 thicknessPx, u32 colorRgba8) {
    const f32 pad = std::max(thicknessPx * 0.5f, 1.0f) + 2.0f;
    GpuUiQuad q{};
    q.rectPx = {
        std::min(p0Px.x, p1Px.x) - pad,
        std::min(p0Px.y, p1Px.y) - pad,
        std::max(p0Px.x, p1Px.x) + pad,
        std::max(p0Px.y, p1Px.y) + pad
    };
    q.uvRect        = {p0Px.x, p0Px.y, p1Px.x, p1Px.y};
    q.clipRectPx    = clipPx;
    q.colorRgba8    = colorRgba8;
    q.borderWidthPx = thicknessPx;
    q.kindAndTex    = 2u;
    quads_.push_back(q);
}

void UiRenderer::pushTriangle(Vec2f aPx, Vec2f bPx, Vec2f cPx, Vec4f clipPx, u32 colorRgba8) {
    constexpr f32 pad = 2.0f;
    GpuUiQuad q{};
    q.rectPx = {
        std::min({aPx.x, bPx.x, cPx.x}) - pad,
        std::min({aPx.y, bPx.y, cPx.y}) - pad,
        std::max({aPx.x, bPx.x, cPx.x}) + pad,
        std::max({aPx.y, bPx.y, cPx.y}) + pad
    };
    q.uvRect     = {aPx.x, aPx.y, bPx.x, bPx.y};
    q.clipRectPx = clipPx;
    q.colorRgba8 = colorRgba8;
    q.kindAndTex = 3u;
    std::memcpy(&q.pad0, &cPx.x, sizeof(f32));
    std::memcpy(&q.pad1, &cPx.y, sizeof(f32));
    quads_.push_back(q);
}

void UiRenderer::pushField(std::string_view text, FieldState& field, Vec4f rect, Vec4f clip, f32 size, u32 color) {
    drawField(textAtlas_,[&](GpuUiQuad q){
        if ((q.kindAndTex&255u)==1) q.kindAndTex = 1u | (textAtlas_.srv(q.kindAndTex >> 8u) << 8u);
        quads_.push_back(q);
    },field,rect,clip,text,color,size);
}

void UiRenderer::pushText(std::string_view utf8, f32 xPx, f32 yPx, Vec4f clipPx,
                          FontKind font, f32 sizePx, u32 colorRgba8) {
    textAtlas_.text([&](GpuUiQuad q) {
        q.kindAndTex = 1u | (textAtlas_.srv(q.kindAndTex >> 8u) << 8u);
        quads_.push_back(q);
    }, utf8, xPx, yPx, clipPx, font, sizePx, colorRgba8);
}

void UiRenderer::render(ID3D12GraphicsCommandList7* cmd,
                        u32 frameIdx,
                        ID3D12Resource* dstBackBuffer,
                        D3D12_CPU_DESCRIPTOR_HANDLE dstRtv,
                        bool transitionToPresent) {
    textAtlas_.syncToGpu(cmd, frameIdx);
    iconAtlas_.syncToGpu(cmd, frameIdx);

    const u32 totalQuads = static_cast<u32>(quads_.size());
    const u32 passCount  = (totalQuads > passStart_) ? (totalQuads - passStart_) : 0u;
    if (passCount > 0u) {
        auto& buffer = quadBuffers_[frameIdx];
        const auto capacity = static_cast<u32>(buffer.sizeBytes / sizeof(GpuUiQuad));
        if (totalQuads > capacity) {
            const u32 count = std::max(totalQuads, capacity + capacity / 2);
            auto next = ctx_->createBuffer(static_cast<u64>(count) * sizeof(GpuUiQuad),
                D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, L"UiQuadBuffer");
            ctx_->createBufferSrv(next, count, sizeof(GpuUiQuad), false);
            // Earlier passes in this command list still reference the old SRV.
            ctx_->destroyBuffer(buffer);
            buffer = std::move(next);
        }
        auto* dstBytes = static_cast<u8*>(buffer.mapped) + static_cast<size_t>(passStart_) * sizeof(GpuUiQuad);
        std::memcpy(dstBytes, quads_.data() + passStart_, static_cast<size_t>(passCount) * sizeof(GpuUiQuad));

        const D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<f32>(viewportW_), static_cast<f32>(viewportH_), 0.0f, 1.0f};
        const D3D12_RECT sc{0, 0, static_cast<LONG>(viewportW_), static_cast<LONG>(viewportH_)};
        cmd->RSSetViewports(1, &vp);
        cmd->RSSetScissorRects(1, &sc);
        cmd->OMSetRenderTargets(1, &dstRtv, FALSE, nullptr);
        cmd->SetPipelineState(psoUi_.Get());
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        UiPushConstants push{
            quadBuffers_[frameIdx].srvIndex,
            stripes_,
            1.0f / static_cast<f32>(viewportW_),
            1.0f / static_cast<f32>(viewportH_),
            passStart_
        };
        cmd->SetGraphicsRoot32BitConstants(0, sizeof(push) / 4, &push, 0);
        cmd->DrawInstanced(6, passCount, 0, 0);
    }

    if (passStart_ == 0u) {
        ctx_->profiler().mark(cmd, frameIdx, "NativeUI");
    }

    if (transitionToPresent && dstBackBuffer) {
        auto toPresent = gpu::Dx12Context::makeTextureBarrier(
            dstBackBuffer,
            D3D12_BARRIER_SYNC_RENDER_TARGET,
            D3D12_BARRIER_SYNC_NONE,
            D3D12_BARRIER_ACCESS_RENDER_TARGET,
            D3D12_BARRIER_ACCESS_NO_ACCESS,
            D3D12_BARRIER_LAYOUT_RENDER_TARGET,
            D3D12_BARRIER_LAYOUT_PRESENT);
        gpu::Dx12Context::emitBarriers(cmd, {}, {&toPresent, 1});
    }
}

} // namespace frame::ui
