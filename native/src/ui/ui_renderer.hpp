#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "gpu/dx12_context.hpp"
#include "scene/material.hpp"
#include "ui/svg_icon_atlas.hpp"
#include "ui/text_atlas.hpp"
#include "geometry/ui_field.hpp"

#include <array>
#include <filesystem>
#include <string_view>
#include <vector>

namespace frame::ui {

class UiRenderer {
public:
    static constexpr u32 kInitialQuads = 24576;

    bool init(gpu::Dx12Context& ctx, const std::filesystem::path& shaderDir);
    void shutdown();

    void refreshTextSettings();

    void beginFrame(u32 viewportWidth, u32 viewportHeight, f32 uiScale = 1.0f);
    // Starts an additional window/viewport UI pass within the same frame without overwriting earlier windows' quads!
    void beginSubPass(u32 viewportWidth, u32 viewportHeight, f32 uiScale = 1.0f);

    void pushRect(Vec4f rectPx, Vec4f clipPx, u32 fillRgba8, f32 radiusPx = 0.0f,
                  u32 borderRgba8 = 0, f32 borderWidthPx = 0.0f,
                  bool topOnlyRadius = false, u32 borderTopRgba8 = 0, f32 borderTopWidthPx = 1.0f);

    void pushCheckerRect(Vec4f rectPx, Vec4f clipPx, u32 colorARgba8, u32 colorBRgba8,
                         f32 cellPx, f32 radiusPx = 0.0f);

    void pushTextureRect(Vec4f rectPx, Vec4f clipPx, u32 textureSrv, f32 radiusPx = 0.0f,
                         u32 borderRgba8 = 0, f32 borderWidthPx = 0.0f, u32 tintRgba8 = 0xFFFFFFFFu);

    // Draws an SVG icon centered inside `targetRectPx` at its exact native physical pixel size (no scaling blur!).
    void pushIcon(IconId id, Vec4f targetRectPx, Vec4f clipPx, f32 opacity = 1.0f,
                  u32 tintRgba8 = 0xFFFFFFFFu);

    // Draws an analytic HSL gradient bar (axis: 0=H +-30, 1=S +-50, 2=L +-25)
    void pushHslGradient(Vec4f rectPx, Vec4f clipPx, f32 hDeg, f32 sPct, f32 lPct,
                         u32 axisMode, f32 radiusPx = 3.0f);

    // Draws an analytic 3D PBR Material Sphere Preview (matches index.html renderBaseMatToCanvas!)
    void pushMaterialSphere(Vec4f rectPx, Vec4f clipPx, const MaterialRecord& mat,
                            u32 albedoSrv = kInvalidU32, bool darkPreviewBg = false);

    void pushLine(Vec2f p0Px, Vec2f p1Px, Vec4f clipPx, f32 thicknessPx, u32 colorRgba8);

    void pushTriangle(Vec2f aPx, Vec2f bPx, Vec2f cPx, Vec4f clipPx, u32 colorRgba8);

    void pushField(std::string_view text, FieldState& field, Vec4f rect, Vec4f clip, f32 size, u32 color);
    void pushText(std::string_view utf8, f32 xPx, f32 yPx, Vec4f clipPx,
                  FontKind font, f32 sizePx, u32 colorRgba8);

    // Draws all queued UI quads in 1 instanced DX12 draw call onto dstBackBuffer (which must be in RENDER_TARGET)
    // and optionally transitions dstBackBuffer to PRESENT.
    void render(ID3D12GraphicsCommandList7* cmd,
                u32 frameIdx,
                ID3D12Resource* dstBackBuffer,
                D3D12_CPU_DESCRIPTOR_HANDLE dstRtv,
                bool transitionToPresent = true);

    TextAtlas& textAtlas() { return textAtlas_; }
    SvgIconAtlas&         iconAtlas() { return iconAtlas_; }
    u32 passStart() const { return passStart_; }
    const std::vector<GpuUiQuad>& quads() const { return quads_; }

private:
    gpu::Dx12Context* ctx_ = nullptr;
    TextAtlas textAtlas_;
    SvgIconAtlas         iconAtlas_;
    gpu::ComPtr<ID3D12PipelineState> psoUi_;

    std::array<gpu::GpuBuffer, gpu::kFramesInFlight> quadBuffers_{};
    std::vector<GpuUiQuad> quads_;
    u32 passStart_ = 0;
    u32 systemStripes_=0, stripes_=0;
    u32 viewportW_ = 1;
    u32 viewportH_ = 1;
};

} // namespace frame::ui
