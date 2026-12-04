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

    // Generates tangent-space Sobel normal map from base color luminance (matches FrameNormalMaps!)
    static bool generateDerivedNormalMapRgba8(const DecodedImageRgba8& colorImg,
                                              DecodedImageRgba8& outNormal,
                                              f32 strength = 2.0f);

    // Standalone Radiance .hdr (RGBE + RLE) decoder -> linear RGBA32F equirectangular environment
    static bool decodeRadianceHdrBytes(std::span<const u8> bytes,
                                       u32& outW,
                                       u32& outH,
                                       std::vector<f32>& outRgba32f);

    // Environment dome control: 0 = Default Studio, 1 = Off, 2 = Equirectangular HDRI/Image
    bool loadEnvironmentImage(const std::filesystem::path& path);
    void setEnvironmentMode(u32 mode);
    u32  environmentMode() const { return envMode_; }
    u32  envBindingWord() const; // 0xFFFFFFFF = Default, 0xFFFFFFFE = Off, else bindless Texture2D SRV
    u64  envRevision() const { return envRevision_; }
    const std::filesystem::path& envImagePath() const { return envImagePath_; }

    // Syncs all TextureAssetRecords & MaterialRecords from SceneStore onto GPU when materialRevision changes.
    void syncFromScene(const SceneStore& scene, const std::filesystem::path& assetBaseDir = {});

    // Releases cached textures (e.g. when opening a completely new scene).
    void clearTextures();

    u32 materialsSrv() const { return materialsBuf_.srvIndex; }
    u32 materialCount() const { return materialCount_; }
    u32 decodedTextureCount() const { return static_cast<u32>(texturesByGuid_.size()); }
    bool hasTransparentMaterials() const { return hasTransparentMaterials_; }
    bool hasAlphaCutoutMaterials() const { return hasAlphaCutoutMaterials_; }

    // Returns ResourceDescriptorHeap SRV index for a SceneStore texture asset index (or kInvalidU32 if unavailable)
    u32 textureSrvForAsset(const SceneStore& scene, u32 assetIdx) const;

    // Lazily decodes & uploads a standalone library texture (e.g. built-in textures/*.webp) and caches its SRV
    u32 ensureStandaloneTextureSrv(const std::filesystem::path& path);
    u32 standaloneTextureSrv(const std::string& pathKey) const;

private:
    u32 ensureTextureUploaded(const TextureAssetRecord& asset, const std::filesystem::path& assetBaseDir);
    u32 ensureDerivedNormalUploaded(const TextureAssetRecord& asset, const std::filesystem::path& assetBaseDir);

    gpu::Dx12Context* ctx_ = nullptr;
    gpu::GpuBuffer    materialsBuf_;
    u32               materialCapacity_ = 0;
    u32               materialCount_    = 0;
    u64               syncedRevision_   = 0;
    bool              hasTransparentMaterials_ = false;
    bool              hasAlphaCutoutMaterials_ = false;

    std::unordered_map<Guid128, gpu::GpuTexture, Guid128Hash> texturesByGuid_;
    std::unordered_map<Guid128, u8, Guid128Hash>              textureAlphaKindByGuid_; // 0=Opaque, 1=BinaryCutout, 2=SoftBlend
    std::unordered_map<Guid128, gpu::GpuTexture, Guid128Hash> derivedNormalsByGuid_;
    std::unordered_map<std::string, gpu::GpuTexture>          standaloneTexturesByPath_;

    u32                   envMode_     = 0u; // 0=Default, 1=Off, 2=Image
    u64                   envRevision_ = 1u;
    std::filesystem::path envImagePath_;
    gpu::GpuTexture       envTex_;
};

} // namespace frame::render
