#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "gpu/dx12_context.hpp"
#include "ui/text_atlas.hpp"

#include <array>
#include <filesystem>
#include <string_view>
#include <vector>

namespace frame::ui {

// Matches shaders/common.slang UiQuad (80 bytes)
struct GpuUiQuad {
    Vec4f rectPx;       // x0, y0, x1, y1
    Vec4f uvRect;       // u0, v0, u1, v1
    Vec4f clipRectPx;   // x0, y0, x1, y1
    u32   colorRgba8    = 0xFFFFFFFFu;
    u32   borderRgba8   = 0;
    f32   radiusPx      = 0.0f;
    f32   borderWidthPx = 0.0f;
    u32   kindAndTex    = 0; // 0 = Solid/Border SDF Rect, 1 = TextGlyph
    u32   pad0          = 0;
    u32   pad1          = 0;
    u32   pad2          = 0;
};
static_assert(sizeof(GpuUiQuad) == 80);

class UiRenderer {
public:
    static constexpr u32 kMaxQuads = 16384;

    bool init(gpu::Dx12Context& ctx, const std::filesystem::path& shaderDir);
    void shutdown();

    void beginFrame(u32 viewportWidth, u32 viewportHeight);

    void pushRect(Vec4f rectPx, Vec4f clipPx, u32 fillRgba8, f32 radiusPx = 0.0f,
                  u32 borderRgba8 = 0, f32 borderWidthPx = 0.0f);

    void pushTextureRect(Vec4f rectPx, Vec4f clipPx, u32 textureSrv, f32 radiusPx = 0.0f,
                         u32 borderRgba8 = 0, f32 borderWidthPx = 0.0f);

    void pushLine(Vec2f p0Px, Vec2f p1Px, Vec4f clipPx, f32 thicknessPx, u32 colorRgba8);

    void pushTriangle(Vec2f aPx, Vec2f bPx, Vec2f cPx, Vec4f clipPx, u32 colorRgba8);

    void pushText(std::string_view utf8, f32 xPx, f32 yPx, Vec4f clipPx,
                  FontKind font, f32 sizePx, u32 colorRgba8);

    // Draws all queued UI quads in 1 instanced DX12 draw call onto dstBackBuffer (which must be in RENDER_TARGET)
    // and optionally transitions dstBackBuffer to PRESENT.
    void render(ID3D12GraphicsCommandList7* cmd,
                u32 frameIdx,
                ID3D12Resource* dstBackBuffer,
                D3D12_CPU_DESCRIPTOR_HANDLE dstRtv,
                bool transitionToPresent = true);

    DirectWriteTextAtlas& textAtlas() { return textAtlas_; }
    u32 quadCount() const { return static_cast<u32>(quads_.size()); }

private:
    gpu::Dx12Context* ctx_ = nullptr;
    DirectWriteTextAtlas textAtlas_;
    gpu::ComPtr<ID3D12PipelineState> psoUi_;

    std::array<gpu::GpuBuffer, gpu::kFramesInFlight> quadBuffers_{};
    std::vector<GpuUiQuad> quads_;
    u32 viewportW_ = 1;
    u32 viewportH_ = 1;
};

} // namespace frame::ui
