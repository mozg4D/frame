#pragma once

#include "core/types.hpp"
#include "gpu/dx12_context.hpp"
#include "scene/material.hpp"
#include "scene/scene_store.hpp"

#include <filesystem>
#include <span>
#include <unordered_map>
#include <vector>

namespace frame::render {

struct DecodedImageRgba8 {
    u32             width  = 0;
    u32             height = 0;
    std::vector<u8> pixels; // 4 * width * height RGBA8
};

// Direct DX12 SM 6.6 Bindless Material & WIC Texture System.
// Decodes embedded HASH PNG/JPEG/WebP/BMP images via Windows Imaging Component (zero third-party deps),
// generates full mip chains, binds directly to ResourceDescriptorHeap, and packs SceneStore::materials()
// into a single StructuredBuffer<GpuMaterial>.
class MaterialSystem {
public:
    bool init(gpu::Dx12Context& ctx);
    void shutdown();

    // Standalone WIC image decoder (PNG/JPEG/BMP/WebP/TIFF/GIF from memory bytes -> RGBA8)
    static bool decodeImageBytes(std::span<const u8> encodedBytes, DecodedImageRgba8& outImage);

    // Syncs all TextureAssetRecords & MaterialRecords from SceneStore onto GPU when materialRevision changes.
    void syncFromScene(const SceneStore& scene, const std::filesystem::path& assetBaseDir = {});

    // Releases cached textures (e.g. when opening a completely new scene).
    void clearTextures();

    u32 materialsSrv() const { return materialsBuf_.srvIndex; }
    u32 materialCount() const { return materialCount_; }
    u32 decodedTextureCount() const { return static_cast<u32>(texturesByGuid_.size()); }

    // Returns ResourceDescriptorHeap SRV index for a SceneStore texture asset index (or kInvalidU32 if unavailable)
    u32 textureSrvForAsset(const SceneStore& scene, u32 assetIdx) const;

private:
    u32 ensureTextureUploaded(const TextureAssetRecord& asset, const std::filesystem::path& assetBaseDir);

    gpu::Dx12Context* ctx_ = nullptr;
    gpu::GpuBuffer    materialsBuf_;
    u32               materialCapacity_ = 0;
    u32               materialCount_    = 0;
    u64               syncedRevision_   = 0;

    std::unordered_map<Guid128, gpu::GpuTexture, Guid128Hash> texturesByGuid_;
};

} // namespace frame::render
