#pragma once

#include "geometry/spline_font.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>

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
    u32   kindAndTex    = 0; // 0=Rect, 1=Text, 2=Line, 3=Tri, 4=TexRect, 5=SvgIcon, 6=HslGrad, 7=MatSphere, 8=Checker
    u32   pad0          = 0;
    u32   pad1          = 0;
    u32   pad2          = 0;
};
static_assert(sizeof(GpuUiQuad) == 80);

// One outline face. FontKind controls spacing only.
enum class FontKind : u8 { Sans, Mono };

struct GlyphInfo {
    u32 page = 0;
    f32 u0 = 0, v0 = 0, u1 = 0, v1 = 0;
    f32 bearingX = 0, bearingY = 0;
    f32 widthPx = 0, heightPx = 0, advanceX = 0;
};

// RGB holds filtered coverage for horizontal subpixels. A is independent
// full-pixel coverage for dense displays and single-source compositors.
// Only a dirty rectangle of a page is ever copied after its first upload.
class GlyphAtlas {
public:
    static constexpr u32 kAtlasSize = 512, kChannels = 4;
    struct Page {
        std::vector<u8> pixels;
        u32 x0 = kAtlasSize, y0 = kAtlasSize, x1 = 0, y1 = 0;
        bool dirty() const { return x0 < x1; }
        void clean() { x0 = y0 = kAtlasSize; x1 = y1 = 0; }
    };
    static f32 lineHeightPx(f32 px) { return std::round(px * (16.f/14)); }
    static f32 baselineOffsetPx(FontKind, f32 px) { return std::round(px * (12.f/14)); }
    static u32 pixelSize(f32 px) { return static_cast<u32>(std::round(std::clamp(px,8.f,72.f))); }
    static f32 monoAdvance(u32 cp,u32 px) {
        if (cp==0x200d || (cp>=0xfe00 && cp<=0xfe0f) || (cp>=0xe0100 && cp<=0xe01ef)) return 0;
        return (spline_font::wideCell(cp)?2.f:cp=='\t'?4.f:1.f)*std::round(f32(px)*8/14);
    }
    static u32 nextUtf8(std::string_view s, size_t& pos) { return spline_font::nextUtf8(s,pos); }

    const GlyphInfo& getGlyph(u32 cp, FontKind font, u32 px);
    Vec2f measureUtf8(std::string_view s, FontKind font, f32 px);
    void clear();
    bool needsSupplement() const { return missingSupplement_; }
    void beginFrame() { if (pages_.size()>8) clear(); }
    std::vector<Page>& pages() { return pages_; }

    template<class Sink>
    void text(Sink&& emit, std::string_view s, f32 x, f32 y, Vec4f clip, FontKind font, f32 size, u32 color) {
        const auto px = pixelSize(size);
        if (s.empty() || y >= clip.w || y + lineHeightPx(f32(px)) <= clip.y || x >= clip.z) return;
        const f32 baseline = std::floor(y + baselineOffsetPx(font,f32(px)));
        x = std::floor(x);
        for (size_t i=0;i<s.size() && x<clip.z;) {
            const auto cp = nextUtf8(s,i);
            if (!cp) break;
            const auto& g = getGlyph(cp,font,px);
            if (g.widthPx && x + g.bearingX + g.widthPx > clip.x) {
                const f32 left = std::floor(x + g.bearingX);
                const f32 top = baseline + g.bearingY;
                GpuUiQuad q{};
                q.rectPx = {left,top,left+g.widthPx,top+g.heightPx};
                q.uvRect = {g.u0,g.v0,g.u1,g.v1};
                q.clipRectPx = clip;
                q.colorRgba8 = color;
                q.kindAndTex = 1u | (g.page<<8u);
                emit(q);
            }
            x += g.advanceX;
        }
    }

private:
    bool missingSupplement_ = false;
    GlyphInfo rasterize(u32 cp, FontKind font, u32 px);
    std::vector<Page> pages_;
    u32 x_ = 1, y_ = 1, h_ = 0;
    std::unordered_map<u32,GlyphInfo> cache_;
};

} // namespace frame::ui
