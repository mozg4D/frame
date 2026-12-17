#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "gpu/dx12_context.hpp"

#include <dwrite_3.h>
#include <wrl/client.h>

#include <cmath>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace frame::ui {

enum class FontKind : u8 {
    Sans = 0, // Segoe UI
    Mono = 1, // Consolas / Cascadia Mono
};

struct GlyphInfo {
    u32 atlasSrv = kInvalidU32;
    f32 u0 = 0.0f, v0 = 0.0f, u1 = 0.0f, v1 = 0.0f;
    f32 bearingX = 0.0f;
    f32 bearingY = 0.0f;
    f32 widthPx  = 0.0f;
    f32 heightPx = 0.0f;
    f32 advanceX = 0.0f;
};

// DirectWrite native Windows glyph rasterizer & dynamic R8 GPU texture atlas.
// Rasterizes crisp physical-pixel glyphs at exact (fontSizeDip * effectiveDpiScale).
class DirectWriteTextAtlas {
public:
    static constexpr u32 kAtlasSize = 1024;

    bool init(gpu::Dx12Context& ctx);
    void shutdown();

    // Exact HTML line-height (`16px` at `14px` font -> round(sizePx * 16/14))
    static f32 lineHeightPx(f32 sizePx) { return std::round(sizePx * (16.0f / 14.0f)); }
    f32 baselineOffsetPx(FontKind font, f32 sizePx) const;

    // Exact width & line height in physical pixels
    Vec2f measureUtf8(std::string_view utf8, FontKind font, f32 sizePx);

    // Ensures glyph is rasterized into CPU atlas and marks dirty for GPU upload
    const GlyphInfo& getGlyph(u32 codepoint, FontKind font, u32 sizePxInt);

    // Uploads dirty atlas bytes to GPU texture if any new glyphs were rasterized this frame
    void syncToGpu(ID3D12GraphicsCommandList7* cmd, u32 frameIdx);

    void beginFrame();
    u32 atlasSrvIndex() const { return pages_.front().gpu.srvIndex; }

    // Decodes next UTF-8 codepoint
    static u32 nextUtf8(std::string_view s, size_t& pos);

private:
    struct GlyphKey {
        u32 codepoint;
        u16 sizePx;
        u8  font;
        u8  pad = 0;
        bool operator==(const GlyphKey&) const = default;
    };
    struct GlyphKeyHash {
        size_t operator()(const GlyphKey& k) const noexcept {
            return (static_cast<size_t>(k.codepoint) * 1315423911ull) ^
                   (static_cast<size_t>(k.sizePx) << 16) ^
                   static_cast<size_t>(k.font);
        }
    };

    bool loadSystemFont(const wchar_t* familyName, gpu::ComPtr<IDWriteFontFace>& outFace);
    GlyphInfo rasterizeGlyph(u32 codepoint, FontKind font, u32 sizePx);

    gpu::Dx12Context*              ctx_ = nullptr;
    gpu::ComPtr<IDWriteFactory>    dwriteFactory_;
    gpu::ComPtr<IDWriteFontFace>   fontSans_;
    gpu::ComPtr<IDWriteFontFace>   fontMono_;

    struct Page {
        gpu::GpuTexture gpu;
        std::vector<u8> pixels;
        bool dirty = true;
        bool uploaded = false;
    };
    std::vector<Page> pages_;
    void addPage();
    void upload(Page& page, ID3D12GraphicsCommandList7* cmd, u32 frameIdx);
    u32                            shelfX_ = 1;
    u32                            shelfY_ = 1;
    u32                            shelfH_ = 0;

    std::unordered_map<GlyphKey, GlyphInfo, GlyphKeyHash> cache_;
};

} // namespace frame::ui
