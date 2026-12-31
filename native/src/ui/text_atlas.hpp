#pragma once

#include "geometry/ui_paint.hpp"
#include "gpu/dx12_context.hpp"

namespace frame::ui {

// DX12 owns only the texture handles and fence-tracked copies.
class TextAtlas final : public GlyphAtlas {
public:
    bool init(gpu::Dx12Context& ctx);
    void shutdown();
    void syncToGpu(ID3D12GraphicsCommandList7* cmd, u32 frameIdx);
    u32 srv(u32 page);
    u32 atlasSrvIndex() const { return textures_.front().gpu.srvIndex; }
private:
    struct Texture {
        gpu::GpuTexture gpu;
        bool uploaded = false;
    };
    gpu::Dx12Context* ctx_ = nullptr;
    std::vector<Texture> textures_;
    void addPage();
    void upload(Texture& texture, Page& page, ID3D12GraphicsCommandList7* cmd, u32 frameIdx);
};

} // namespace frame::ui
