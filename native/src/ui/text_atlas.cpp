#include "ui/text_atlas.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace frame::ui {

bool DirectWriteTextAtlas::init(gpu::Dx12Context& ctx) {
    ctx_ = &ctx;
    DX_CHECK(DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(dwriteFactory_.GetAddressOf())));

    if (!loadSystemFont(L"Segoe UI", fontSans_)) {
        loadSystemFont(L"Arial", fontSans_);
    }
    if (!loadSystemFont(L"Consolas", fontMono_)) {
        if (!loadSystemFont(L"Cascadia Mono", fontMono_)) {
            fontMono_ = fontSans_;
        }
    }
    FRAME_ASSERT_MSG(fontSans_ != nullptr, "Failed to load any system UI font via DirectWrite");

    addPage();
    return true;
}

void DirectWriteTextAtlas::beginFrame() {
    // Reclaim overflow only between frames. Prior draws retain their resources
    // through the context's fence-tracked retirement queue.
    if (pages_.size() <= 8) return;
    for (auto& page : pages_) ctx_->destroyTexture(page.gpu);
    pages_.clear();
    cache_.clear();
    addPage();
}

void DirectWriteTextAtlas::addPage() {
    auto& ctx = *ctx_;
    auto& page = pages_.emplace_back();
    shelfX_ = shelfY_ = 1;
    shelfH_ = 0;
    page.pixels.assign(static_cast<size_t>(kAtlasSize) * kAtlasSize, 0u);
    page.gpu = ctx.createTexture2D(
        kAtlasSize, kAtlasSize, DXGI_FORMAT_R8_UNORM, D3D12_RESOURCE_FLAG_NONE, 1, nullptr, L"UiGlyphAtlas");

    page.gpu.srvIndex = ctx.bindlessHeap().allocate();
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format                  = DXGI_FORMAT_R8_UNORM;
    srv.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels     = 1;
    ctx.device()->CreateShaderResourceView(page.gpu.resource.Get(), &srv, ctx.bindlessHeap().cpu(page.gpu.srvIndex));

}

void DirectWriteTextAtlas::shutdown() {
    if (ctx_) for (auto& page : pages_) ctx_->destroyTexture(page.gpu);
    pages_.clear();
    cache_.clear();
    fontMono_.Reset();
    fontSans_.Reset();
    dwriteFactory_.Reset();
    ctx_ = nullptr;
}

bool DirectWriteTextAtlas::loadSystemFont(const wchar_t* familyName, gpu::ComPtr<IDWriteFontFace>& outFace) {
    gpu::ComPtr<IDWriteFontCollection> coll;
    if (FAILED(dwriteFactory_->GetSystemFontCollection(&coll))) return false;
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (FAILED(coll->FindFamilyName(familyName, &index, &exists)) || !exists) return false;

    gpu::ComPtr<IDWriteFontFamily> family;
    if (FAILED(coll->GetFontFamily(index, &family))) return false;

    gpu::ComPtr<IDWriteFont> font;
    if (FAILED(family->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL, &font))) {
        return false;
    }
    return SUCCEEDED(font->CreateFontFace(&outFace));
}

u32 DirectWriteTextAtlas::nextUtf8(std::string_view s, size_t& pos) {
    if (pos >= s.size()) return 0;
    const u8 c0 = static_cast<u8>(s[pos++]);
    if (c0 < 0x80) return c0;
    if ((c0 & 0xE0) == 0xC0 && pos < s.size()) {
        const u8 c1 = static_cast<u8>(s[pos++]);
        return ((c0 & 0x1Fu) << 6) | (c1 & 0x3Fu);
    }
    if ((c0 & 0xF0) == 0xE0 && pos + 1 < s.size()) {
        const u8 c1 = static_cast<u8>(s[pos++]);
        const u8 c2 = static_cast<u8>(s[pos++]);
        return ((c0 & 0x0Fu) << 12) | ((c1 & 0x3Fu) << 6) | (c2 & 0x3Fu);
    }
    if ((c0 & 0xF8) == 0xF0 && pos + 2 < s.size()) {
        const u8 c1 = static_cast<u8>(s[pos++]);
        const u8 c2 = static_cast<u8>(s[pos++]);
        const u8 c3 = static_cast<u8>(s[pos++]);
        return ((c0 & 0x07u) << 18) | ((c1 & 0x3Fu) << 12) | ((c2 & 0x3Fu) << 6) | (c3 & 0x3Fu);
    }
    return '?';
}

GlyphInfo DirectWriteTextAtlas::rasterizeGlyph(u32 codepoint, FontKind fontKind, u32 sizePx) {
    GlyphInfo g{};
    IDWriteFontFace* face = (fontKind == FontKind::Mono && fontMono_) ? fontMono_.Get() : fontSans_.Get();
    if (!face) return g;

    UINT16 glyphIndex = 0;
    if (FAILED(face->GetGlyphIndices(&codepoint, 1, &glyphIndex))) return g;
    if (glyphIndex == 0 && fontKind == FontKind::Mono && fontSans_ && fontSans_.Get() != face) {
        UINT16 fbIdx = 0;
        if (SUCCEEDED(fontSans_->GetGlyphIndices(&codepoint, 1, &fbIdx)) && fbIdx != 0) {
            face       = fontSans_.Get();
            glyphIndex = fbIdx;
        }
    }

    DWRITE_FONT_METRICS fm{};
    face->GetMetrics(&fm);
    const f32 scale = static_cast<f32>(sizePx) / static_cast<f32>(fm.designUnitsPerEm);

    DWRITE_GLYPH_METRICS gm{};
    if (SUCCEEDED(face->GetDesignGlyphMetrics(&glyphIndex, 1, &gm, FALSE))) {
        g.advanceX = static_cast<f32>(gm.advanceWidth) * scale;
    }

    const FLOAT adv = g.advanceX;
    DWRITE_GLYPH_RUN run{};
    run.fontFace      = face;
    run.fontEmSize    = static_cast<FLOAT>(sizePx);
    run.glyphCount    = 1;
    run.glyphIndices  = &glyphIndex;
    run.glyphAdvances = &adv;

    gpu::ComPtr<IDWriteGlyphRunAnalysis> analysis;
    if (FAILED(dwriteFactory_->CreateGlyphRunAnalysis(
            &run,
            1.0f,
            nullptr,
            DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,
            DWRITE_MEASURING_MODE_NATURAL,
            0.0f,
            0.0f,
            &analysis))) {
        return g;
    }

    RECT bounds{};
    if (FAILED(analysis->GetAlphaTextureBounds(DWRITE_TEXTURE_ALIASED_1x1, &bounds))) {
        // Fallback to ClearType 3x1 texture bounds (standard for NATURAL_SYMMETRIC!)
        if (FAILED(analysis->GetAlphaTextureBounds(DWRITE_TEXTURE_CLEARTYPE_3x1, &bounds))) return g;
    }

    // Prefer ClearType 3x1 averaged to crisp grayscale coverage (smooth subpixel anti-aliasing on DirectWrite!)
    RECT ctBounds{};
    bool useClearType = SUCCEEDED(analysis->GetAlphaTextureBounds(DWRITE_TEXTURE_CLEARTYPE_3x1, &ctBounds)) &&
                        (ctBounds.right > ctBounds.left && ctBounds.bottom > ctBounds.top);
    if (useClearType) bounds = ctBounds;

    const int bw = bounds.right - bounds.left;
    const int bh = bounds.bottom - bounds.top;
    if (bw <= 0 || bh <= 0) return g;

    // Shelf-pack into atlas (start a new page if full)
    if (shelfX_ + static_cast<u32>(bw) + 2 >= kAtlasSize) {
        shelfX_ = 1;
        shelfY_ += shelfH_ + 2;
        shelfH_ = 0;
    }
    if (shelfY_ + static_cast<u32>(bh) + 2 >= kAtlasSize) {
        addPage();
    }
    auto& page = pages_.back();
    g.atlasSrv = page.gpu.srvIndex;

    if (useClearType) {
        std::vector<u8> rgb(static_cast<size_t>(bw) * bh * 3u, 0u);
        if (SUCCEEDED(analysis->CreateAlphaTexture(DWRITE_TEXTURE_CLEARTYPE_3x1, &bounds, rgb.data(), static_cast<UINT32>(rgb.size())))) {
            for (int y = 0; y < bh; ++y) {
                u8* dstRow = &page.pixels[static_cast<size_t>(shelfY_ + y) * kAtlasSize + shelfX_];
                const u8* srcRow = &rgb[static_cast<size_t>(y) * bw * 3u];
                for (int x = 0; x < bw; ++x) {
                    const u32 avg = (static_cast<u32>(srcRow[x * 3 + 0]) +
                                     static_cast<u32>(srcRow[x * 3 + 1]) +
                                     static_cast<u32>(srcRow[x * 3 + 2]) + 1u) / 3u;
                    dstRow[x] = static_cast<u8>(avg);
                }
            }
        }
    } else {
        std::vector<u8> alpha(static_cast<size_t>(bw) * bh, 0u);
        if (SUCCEEDED(analysis->CreateAlphaTexture(DWRITE_TEXTURE_ALIASED_1x1, &bounds, alpha.data(), static_cast<UINT32>(alpha.size())))) {
            for (int y = 0; y < bh; ++y) {
                std::memcpy(&page.pixels[static_cast<size_t>(shelfY_ + y) * kAtlasSize + shelfX_],
                            &alpha[static_cast<size_t>(y) * bw],
                            static_cast<size_t>(bw));
            }
        }
    }

    const f32 inv = 1.0f / static_cast<f32>(kAtlasSize);
    g.u0       = static_cast<f32>(shelfX_) * inv;
    g.v0       = static_cast<f32>(shelfY_) * inv;
    g.u1       = static_cast<f32>(shelfX_ + bw) * inv;
    g.v1       = static_cast<f32>(shelfY_ + bh) * inv;
    g.bearingX = static_cast<f32>(bounds.left);
    g.bearingY = static_cast<f32>(bounds.top);
    g.widthPx  = static_cast<f32>(bw);
    g.heightPx = static_cast<f32>(bh);

    shelfX_ += static_cast<u32>(bw) + 2u;
    shelfH_ = std::max(shelfH_, static_cast<u32>(bh));
    page.dirty = true;
    return g;
}

const GlyphInfo& DirectWriteTextAtlas::getGlyph(u32 codepoint, FontKind font, u32 sizePxInt) {
    sizePxInt = std::clamp(sizePxInt, 8u, 72u);
    const GlyphKey key{codepoint, static_cast<u16>(sizePxInt), static_cast<u8>(font), 0};
    auto it = cache_.find(key);
    if (it != cache_.end()) return it->second;
    GlyphInfo g = rasterizeGlyph(codepoint, font, sizePxInt);
    return cache_.emplace(key, g).first->second;
}

f32 DirectWriteTextAtlas::baselineOffsetPx(FontKind font, f32 sizePx) const {
    const f32 clamped = std::clamp(sizePx, 8.0f, 72.0f);
    const f32 lineH   = lineHeightPx(clamped);
    IDWriteFontFace* face = (font == FontKind::Mono && fontMono_) ? fontMono_.Get() : fontSans_.Get();
    if (!face) return std::round(clamped * 0.86f);
    DWRITE_FONT_METRICS fm{};
    face->GetMetrics(&fm);
    const f32 scale     = clamped / static_cast<f32>(std::max<UINT16>(fm.designUnitsPerEm, 1u));
    const f32 ascentPx  = static_cast<f32>(fm.ascent) * scale;
    const f32 descentPx = static_cast<f32>(fm.descent) * scale;
    return std::round((lineH - (ascentPx + descentPx)) * 0.5f + ascentPx);
}

Vec2f DirectWriteTextAtlas::measureUtf8(std::string_view utf8, FontKind font, f32 sizePx) {
    const u32 sz = static_cast<u32>(std::lround(std::clamp(sizePx, 8.0f, 72.0f)));
    f32 w = 0.0f;
    size_t pos = 0;
    while (pos < utf8.size()) {
        const u32 cp = nextUtf8(utf8, pos);
        if (cp == 0) break;
        const GlyphInfo& g = getGlyph(cp, font, sz);
        w += g.advanceX;
    }
    return {w, lineHeightPx(static_cast<f32>(sz))};
}

void DirectWriteTextAtlas::syncToGpu(ID3D12GraphicsCommandList7* cmd, u32 frameIdx) {
    for (auto& page : pages_) if (page.dirty) upload(page, cmd, frameIdx);
}

void DirectWriteTextAtlas::upload(Page& page, ID3D12GraphicsCommandList7* cmd, u32 frameIdx) {
    page.dirty = false;

    const u32 rowPitch = alignUpU32(kAtlasSize, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
    const u64 bytes = static_cast<u64>(rowPitch) * kAtlasSize;
    auto alloc = ctx_->allocFrameUpload(frameIdx, bytes, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);

    auto* dstBytes = static_cast<u8*>(alloc.cpu);
    for (u32 y = 0; y < kAtlasSize; ++y) {
        std::memcpy(dstBytes + static_cast<size_t>(y) * rowPitch,
                    page.pixels.data() + static_cast<size_t>(y) * kAtlasSize,
                    kAtlasSize);
    }

    auto pre = gpu::Dx12Context::makeTextureBarrier(
        page.gpu.resource.Get(),
        D3D12_BARRIER_SYNC_PIXEL_SHADING,
        D3D12_BARRIER_SYNC_COPY,
        page.uploaded ? D3D12_BARRIER_ACCESS_SHADER_RESOURCE : D3D12_BARRIER_ACCESS_COMMON,
        D3D12_BARRIER_ACCESS_COPY_DEST,
        page.uploaded ? D3D12_BARRIER_LAYOUT_SHADER_RESOURCE : D3D12_BARRIER_LAYOUT_COMMON,
        D3D12_BARRIER_LAYOUT_COPY_DEST);
    gpu::Dx12Context::emitBarriers(cmd, {}, {&pre, 1});

    D3D12_TEXTURE_COPY_LOCATION src{};
    src.pResource                         = alloc.resource;
    src.Type                              = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint.Offset            = alloc.offset;
    src.PlacedFootprint.Footprint.Format  = DXGI_FORMAT_R8_UNORM;
    src.PlacedFootprint.Footprint.Width   = kAtlasSize;
    src.PlacedFootprint.Footprint.Height  = kAtlasSize;
    src.PlacedFootprint.Footprint.Depth   = 1;
    src.PlacedFootprint.Footprint.RowPitch = rowPitch;

    D3D12_TEXTURE_COPY_LOCATION dst{};
    dst.pResource        = page.gpu.resource.Get();
    dst.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.SubresourceIndex = 0;

    cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);

    auto post = gpu::Dx12Context::makeTextureBarrier(
        page.gpu.resource.Get(),
        D3D12_BARRIER_SYNC_COPY,
        D3D12_BARRIER_SYNC_PIXEL_SHADING,
        D3D12_BARRIER_ACCESS_COPY_DEST,
        D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
        D3D12_BARRIER_LAYOUT_COPY_DEST,
        D3D12_BARRIER_LAYOUT_SHADER_RESOURCE);
    gpu::Dx12Context::emitBarriers(cmd, {}, {&post, 1});
    page.uploaded = true;
}

} // namespace frame::ui
