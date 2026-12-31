#include "ui/text_atlas.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace frame::ui {

bool TextAtlas::init(gpu::Dx12Context& ctx) {
    ctx_ = &ctx;
    addPage();
    return true;
}

u32 TextAtlas::srv(u32 page) {
    while (textures_.size() <= page) addPage();
    return textures_[page].gpu.srvIndex;
}

void TextAtlas::addPage() {
    auto& ctx = *ctx_;
    auto& page = textures_.emplace_back();
    page.gpu = ctx.createTexture2D(
        kAtlasSize, kAtlasSize, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE, 1, nullptr, L"UiGlyphAtlas");

    page.gpu.srvIndex = ctx.bindlessHeap().allocate();
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format                  = DXGI_FORMAT_R8G8B8A8_UNORM;
    srv.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels     = 1;
    ctx.device()->CreateShaderResourceView(page.gpu.resource.Get(), &srv, ctx.bindlessHeap().cpu(page.gpu.srvIndex));

}

void TextAtlas::shutdown() {
    if (ctx_) for (auto& page : textures_) ctx_->destroyTexture(page.gpu);
    textures_.clear();
    clear();
    ctx_ = nullptr;
}

void TextAtlas::syncToGpu(ID3D12GraphicsCommandList7* cmd, u32 frameIdx) {
    auto& atlas = pages();
    for (u32 i=0;i<atlas.size();i++) {
        if (!atlas[i].dirty()) continue;
        srv(i);
        upload(textures_[i], atlas[i], cmd, frameIdx);
    }
}

void TextAtlas::upload(Texture& page, Page& data, ID3D12GraphicsCommandList7* cmd, u32 frameIdx) {
    // Keep the copy width in size_t from the subtraction onward. With two
    // adjacent u32 deltas MSVC /GL forwarded the packed width AND height
    // as the 64-bit memcpy size in the optimized standalone executable.
    const size_t w = size_t(data.x1)-data.x0;
    const u32 h = data.y1-data.y0;
    FRAME_ASSERT_MSG(w <= kAtlasSize && h <= kAtlasSize, "Invalid glyph atlas region");
    const size_t lineBytes=w*kChannels;
    const u32 rowPitch = alignUpU32(u32(lineBytes), D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
    const u64 bytes = static_cast<u64>(rowPitch) * h;
    auto alloc = ctx_->allocFrameUpload(frameIdx, bytes, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
    auto* dstBytes = static_cast<u8*>(alloc.cpu);
    for (u32 y=0;y<h;y++) {
        std::memcpy(dstBytes + static_cast<size_t>(y) * rowPitch,
                    data.pixels.data() + (static_cast<size_t>(data.y0 + y) * kAtlasSize + data.x0)*kChannels, lineBytes);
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
    src.PlacedFootprint.Footprint.Format  = DXGI_FORMAT_R8G8B8A8_UNORM;
    src.PlacedFootprint.Footprint.Width   = u32(w);
    src.PlacedFootprint.Footprint.Height  = h;
    src.PlacedFootprint.Footprint.Depth   = 1;
    src.PlacedFootprint.Footprint.RowPitch = rowPitch;

    D3D12_TEXTURE_COPY_LOCATION dst{};
    dst.pResource        = page.gpu.resource.Get();
    dst.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.SubresourceIndex = 0;

    cmd->CopyTextureRegion(&dst, data.x0, data.y0, 0, &src, nullptr);
    data.clean();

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
