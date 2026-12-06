#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "gpu/dx12_context.hpp"
#include "ui/svg_icons.hpp"

#include <array>
#include <vector>

namespace frame::ui {

struct IconAtlasEntry {
    Vec4f uvRect{};     // u0, v0, u1, v1 in atlas
    f32   widthPx  = 0; // Exact rasterized physical pixel width
    f32   heightPx = 0; // Exact rasterized physical pixel height
    bool  valid    = false;
};

// Rasterizes every canonical Frame SVG icon from svg_icons.hpp at native physical pixel
// resolution using Windows Direct2D (ID2D1DeviceContext5::CreateSvgDocument) + WIC into
// one DX12 SM 6.6 bindless RGBA8 texture atlas (zero WebView2 / zero CSS scaling).
class SvgIconAtlas {
public:
    static constexpr u32 kAtlasSize = 1024;

    bool init(gpu::Dx12Context& ctx);
    void shutdown();

    // Ensures all icons are rasterized at `scale` (rebuilds once if DPI / UI scale changes).
    void ensureScale(f32 scale);

    // Uploads updated atlas pixels to DX12 bindless texture if dirty.
    void syncToGpu(ID3D12GraphicsCommandList7* cmd, u32 frameIdx);

    const IconAtlasEntry& get(IconId id) const {
        const size_t idx = static_cast<size_t>(id);
        return entries_[idx < entries_.size() ? idx : 0];
    }

    u32 atlasSrvIndex() const { return gpuAtlas_.srvIndex; }
    f32 currentScale() const { return currentScale_; }
    u32 rasterizedCount() const { return rasterizedCount_; }

    // Standalone CPU test helper (verifies Direct2D SVG/gradient rasterization without needing DX12 upload)
    static bool testRasterizeIconCpu(IconId id, f32 scale, u32& outNonZeroPixels, u32* outLitRgbPixels = nullptr);

private:
    bool rebuildAtScale(f32 scale);

    gpu::Dx12Context* ctx_ = nullptr;
    gpu::GpuTexture   gpuAtlas_;
    std::vector<u8>   cpuAtlas_; // kAtlasSize * kAtlasSize * 4 RGBA8
    std::array<IconAtlasEntry, static_cast<size_t>(IconId::Count)> entries_{};

    f32  currentScale_      = 0.0f;
    u32  rasterizedCount_   = 0;
    bool dirty_             = false;
    bool atlasUploadedOnce_ = false;
};

} // namespace frame::ui
