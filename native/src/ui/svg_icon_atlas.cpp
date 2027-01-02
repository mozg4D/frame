#include "ui/svg_icon_atlas.hpp"
#include "geometry/ui_lcd.hpp"
#include "geometry/ui_svg_raster.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace frame::ui {

bool SvgIconAtlas::init(gpu::Dx12Context& ctx) {
    ctx_ = &ctx;

    gpuAtlas_ = ctx.createTexture2D(
        kAtlasSize * 2u, kAtlasSize, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE, 1, nullptr, L"UiSvgIconAtlas");

    gpuAtlas_.srvIndex = ctx.bindlessHeap().allocate();
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format                  = DXGI_FORMAT_R8G8B8A8_UNORM;
    srv.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels     = 1;
    ctx.device()->CreateShaderResourceView(gpuAtlas_.resource.Get(), &srv, ctx.bindlessHeap().cpu(gpuAtlas_.srvIndex));

    atlasUploadedOnce_ = false;
    currentScale_      = 0.0f;
    ensureScale(1.0f);
    return true;
}

void SvgIconAtlas::shutdown() {
    if (ctx_) ctx_->destroyTexture(gpuAtlas_);
    cpuAtlas_.clear();
    entries_.fill({});
    currentScale_      = 0.0f;
    dirty_             = false;
    atlasUploadedOnce_ = false;
    ctx_               = nullptr;
}

void SvgIconAtlas::ensureScale(f32 scale) {
    scale = std::clamp(scale, 0.5f, 3.0f);
    if (currentScale_ > 0.0f && std::abs(scale - currentScale_) < 0.01f) return;
    if (rebuildAtScale(scale)) {
        currentScale_ = scale;
        dirty_        = true;
    }
}

bool SvgIconAtlas::rebuildAtScale(f32 scale) {
    struct PlacedIcon {
        size_t idx = 0;
        u32    x   = 0;
        u32    y   = 0;
        u32    pw  = 0;
        u32    ph  = 0;
    };

    entries_.fill({});
    constexpr size_t kTotal = static_cast<size_t>(IconId::Count);
    std::array<PlacedIcon, kTotal> placed{};
    size_t placedCount = 0;

    u32 shelfX = 2;
    u32 shelfY = 2;
    u32 shelfH = 0;

    const f32 invAtlas = 1.0f / static_cast<f32>(kAtlasSize);

    for (size_t i = 0; i < kTotal; ++i) {
        const SvgIconSpec& spec = getSvgIconSpec(static_cast<IconId>(i));
        const u32 pw = std::max<u32>(1u, static_cast<u32>(std::ceil(static_cast<f32>(spec.widthDip) * scale)));
        const u32 ph = std::max<u32>(1u, static_cast<u32>(std::ceil(static_cast<f32>(spec.heightDip) * scale)));

        if (shelfX + pw + 2u >= kAtlasSize) {
            shelfX = 2;
            shelfY += shelfH + 2u;
            shelfH = 0;
        }
        if (shelfY + ph + 2u >= kAtlasSize) break;

        placed[placedCount++] = {i, shelfX, shelfY, pw, ph};
        shelfX += pw + 2u;
        shelfH = std::max(shelfH, ph);
    }

    if (placedCount == 0u) return false;

    const u32 usedRows  = std::min(kAtlasSize, shelfY + shelfH + 1u);
    const u32 rawStride = 3u * kAtlasSize * 4u;
    std::vector<u8> rawAtlas(static_cast<size_t>(usedRows) * rawStride, 0u);

    SvgRasterScratch scratch;
    SvgRasterOptions opts{};
    opts.scaleX     = 3.0f * scale;
    opts.scaleY     = scale;
    opts.subpixel3x = true;
    opts.format     = SvgPixelFormat::PremulBgra8;

    u32 count = 0;
    for (size_t pIdx = 0; pIdx < placedCount; ++pIdx) {
        const PlacedIcon& p = placed[pIdx];
        const SvgIconSpec& spec = getSvgIconSpec(static_cast<IconId>(p.idx));
        if (!spec.svgXml) continue;

        u8* dst = rawAtlas.data() + static_cast<size_t>(p.y) * rawStride + static_cast<size_t>(3u * p.x) * 4u;
        if (!rasterizeSvg(spec.svgXml, dst, 3u * p.pw, p.ph, rawStride, scratch, opts)) {
            continue;
        }

        IconAtlasEntry& e = entries_[p.idx];
        e.uvRect = {
            static_cast<f32>(p.x) * invAtlas,
            static_cast<f32>(p.y) * invAtlas,
            static_cast<f32>(p.x + p.pw) * invAtlas,
            static_cast<f32>(p.y + p.ph) * invAtlas
        };
        e.widthPx  = static_cast<f32>(p.pw);
        e.heightPx = static_cast<f32>(p.ph);
        e.valid    = true;
        ++count;
    }

    if (count == 0u) return false;

    cpuAtlas_.resize(static_cast<size_t>(usedRows) * kAtlasSize * 8u);
    packIconRows<true>(rawAtlas.data(), rawStride, cpuAtlas_.data(), usedRows);
    return true;
}

void SvgIconAtlas::syncToGpu(ID3D12GraphicsCommandList7* cmd, u32 frameIdx) {
    if (!dirty_ || !ctx_) return;
    dirty_ = false;

    const u32 srcRowBytes = kAtlasSize * 8u;
    const u32 rows        = static_cast<u32>(cpuAtlas_.size() / srcRowBytes);
    const u32 rowPitch    = alignUpU32(srcRowBytes, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
    const u64 totalBytes  = static_cast<u64>(rowPitch) * rows;

    auto alloc = ctx_->allocFrameUpload(frameIdx, totalBytes, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
    auto* dst  = static_cast<u8*>(alloc.cpu);
    for (u32 y = 0; y < rows; ++y) {
        std::memcpy(dst + static_cast<size_t>(y) * rowPitch,
                    cpuAtlas_.data() + static_cast<size_t>(y) * srcRowBytes,
                    srcRowBytes);
    }

    auto pre = gpu::Dx12Context::makeTextureBarrier(
        gpuAtlas_.resource.Get(),
        D3D12_BARRIER_SYNC_PIXEL_SHADING,
        D3D12_BARRIER_SYNC_COPY,
        atlasUploadedOnce_ ? D3D12_BARRIER_ACCESS_SHADER_RESOURCE : D3D12_BARRIER_ACCESS_COMMON,
        D3D12_BARRIER_ACCESS_COPY_DEST,
        atlasUploadedOnce_ ? D3D12_BARRIER_LAYOUT_SHADER_RESOURCE : D3D12_BARRIER_LAYOUT_COMMON,
        D3D12_BARRIER_LAYOUT_COPY_DEST);
    gpu::Dx12Context::emitBarriers(cmd, {}, {&pre, 1});

    D3D12_TEXTURE_COPY_LOCATION src{};
    src.pResource                          = alloc.resource;
    src.Type                               = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint.Offset             = alloc.offset;
    src.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_R8G8B8A8_UNORM;
    src.PlacedFootprint.Footprint.Width    = 2u * kAtlasSize;
    src.PlacedFootprint.Footprint.Height   = rows;
    src.PlacedFootprint.Footprint.Depth    = 1;
    src.PlacedFootprint.Footprint.RowPitch = rowPitch;

    D3D12_TEXTURE_COPY_LOCATION dstLoc{};
    dstLoc.pResource        = gpuAtlas_.resource.Get();
    dstLoc.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dstLoc.SubresourceIndex = 0;

    cmd->CopyTextureRegion(&dstLoc, 0, 0, 0, &src, nullptr);

    auto post = gpu::Dx12Context::makeTextureBarrier(
        gpuAtlas_.resource.Get(),
        D3D12_BARRIER_SYNC_COPY,
        D3D12_BARRIER_SYNC_PIXEL_SHADING,
        D3D12_BARRIER_ACCESS_COPY_DEST,
        D3D12_BARRIER_ACCESS_SHADER_RESOURCE,
        D3D12_BARRIER_LAYOUT_COPY_DEST,
        D3D12_BARRIER_LAYOUT_SHADER_RESOURCE);
    gpu::Dx12Context::emitBarriers(cmd, {}, {&post, 1});
    atlasUploadedOnce_ = true;
}

bool SvgIconAtlas::testRasterizeIconCpu(IconId id, f32 scale, u32& outNonZeroPixels, u32* outLitRgbPixels) {
    outNonZeroPixels = 0;
    if (outLitRgbPixels) *outLitRgbPixels = 0;

    const SvgIconSpec& spec = getSvgIconSpec(id);
    if (!spec.svgXml) return false;

    const u32 pw = std::max<u32>(1u, static_cast<u32>(std::ceil(static_cast<f32>(spec.widthDip) * scale)));
    const u32 ph = std::max<u32>(1u, static_cast<u32>(std::ceil(static_cast<f32>(spec.heightDip) * scale)));

    std::vector<u8> pixels(static_cast<size_t>(pw) * ph * 4u, 0u);
    SvgRasterOptions opts{};
    opts.scaleX     = scale;
    opts.scaleY     = scale;
    opts.subpixel3x = false;
    opts.format     = SvgPixelFormat::PremulRgba8;

    if (!rasterizeSvg(spec.svgXml, pixels.data(), pw, ph, pw * 4u, opts)) {
        return false;
    }

    for (u32 y = 0; y < ph; ++y) {
        const u8* row = pixels.data() + static_cast<size_t>(y) * pw * 4u;
        for (u32 x = 0; x < pw; ++x) {
            const u8 r = row[x * 4u + 0u];
            const u8 g = row[x * 4u + 1u];
            const u8 b = row[x * 4u + 2u];
            const u8 a = row[x * 4u + 3u];
            if (a > 8u) {
                ++outNonZeroPixels;
                if (outLitRgbPixels && (r > 32u || g > 32u || b > 32u)) ++(*outLitRgbPixels);
            }
        }
    }
    return true;
}

} // namespace frame::ui
