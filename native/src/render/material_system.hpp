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

    // Exact FrameNormalMaps 32-preset multi-band derived normal map generator (synchronized with index.html!)
    struct NormalMapPreset {
        f32  strength   = 3.0f;
        f32  bands[3]   = {1.0f, 1.0f, 0.35f};
        u32  mode       = 0u; // 0=Luma, 1=ChromaSat, 2=MorphBevel, 3=FeatureRelief
        f32  gamma      = 1.0f;
        bool hasRange   = false;
        f32  rangeMin   = 0.0f;
        f32  rangeMax   = 1.0f;
        f32  feature[4] = {0.2f, 0.6f, 8.0f, 0.03f};
    };
    static NormalMapPreset lookupNormalMapPreset(std::string_view pathHint);
    static bool generateDerivedNormalMapRgba8(const DecodedImageRgba8& colorImg,
                                              DecodedImageRgba8& outNormal,
                                              f32 strength = 3.0f,
                                              std::string_view pathHint = {});

    // Standalone Radiance .hdr (RGBE + RLE) decoder -> linear RGBA32F equirectangular environment
    static bool decodeRadianceHdrBytes(std::span<const u8> bytes,
                                       u32& outW,
                                       u32& outH,
                                       std::vector<f32>& outRgba32f);

    // Environment dome control: 0 = Default Studio, 1 = Off, 2 = Equirectangular HDRI/Image
    bool loadEnvironmentImage(const std::filesystem::path& path);
    bool loadEnvironmentImageFromMemory(std::span<const u8> encodedBytes, const std::filesystem::path& cacheKey);
    void setEnvironmentMode(u32 mode);
    u32  environmentMode() const { return envMode_; }
    u32  envBindingWord() const;       // 0xFFFFFFFF = Default (DXR analytic dome), 0xFFFFFFFE = Off, else HDRI SRV
    u32  envVisBufBindingWord() const; // Studio SRV | 0x80000000, 0xFFFFFFFE = Off, else image HDRI SRV
    u64  envRevision() const { return envRevision_; }
    const std::filesystem::path& envImagePath() const { return envImagePath_; }

    // Syncs all TextureAssetRecords & MaterialRecords from SceneStore onto GPU when materialRevision changes.
    void syncFromScene(const SceneStore& scene, const std::filesystem::path& assetBaseDir = {});

    // Releases cached textures (e.g. when opening a completely new scene).
    void clearTextures();

    u32  materialsSrv() const { return materialsBuf_.srvIndex; }
    u32  materialCount() const { return materialCount_; }
    u64  syncedRevision() const { return syncedRevision_; }
    u32  decodedTextureCount() const { return static_cast<u32>(texturesByGuid_.size()); }
    bool hasTransparentMaterials() const { return hasTransparentMaterials_; }
    bool hasAlphaCutoutMaterials() const { return hasAlphaCutoutMaterials_; }
    bool isMaterialTransparent(u32 matId) const { return matId < matKindFlags_.size() && (matKindFlags_[matId] & 1u) != 0u; }
    bool isMaterialCutout(u32 matId) const { return matId < matKindFlags_.size() && (matKindFlags_[matId] & 2u) != 0u; }

    // Returns ResourceDescriptorHeap SRV index for a SceneStore texture asset index (or kInvalidU32 if unavailable)
    u32 textureSrvForAsset(const SceneStore& scene, u32 assetIdx) const;

    // Lazily decodes & uploads a standalone library texture (e.g. built-in textures/*.webp) and caches its SRV
    u32 ensureStandaloneTextureSrv(const std::filesystem::path& path);
    u32 standaloneTextureSrv(const std::string& pathKey) const;

    void setFallbackAssetDir(std::filesystem::path dir) { fallbackAssetDir_ = std::move(dir); }
    const std::filesystem::path& fallbackAssetDir() const { return fallbackAssetDir_; }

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
    std::vector<u8>   matKindFlags_; // bit 0 = transparent, bit 1 = cutout

    std::unordered_map<Guid128, gpu::GpuTexture, Guid128Hash> texturesByGuid_;
    std::unordered_map<Guid128, u64, Guid128Hash>             textureHashByGuid_;
    std::unordered_map<Guid128, u8, Guid128Hash>              textureAlphaKindByGuid_; // 0=Opaque, 1=BinaryCutout, 2=SoftBlend
    std::unordered_map<Guid128, gpu::GpuTexture, Guid128Hash> derivedNormalsByGuid_;
    std::unordered_map<Guid128, u64, Guid128Hash>             derivedNormalHashByGuid_;
    std::unordered_map<std::string, gpu::GpuTexture>          standaloneTexturesByPath_;

    u32                   envMode_     = 0u; // 0=Default, 1=Off, 2=Image
    u64                   envRevision_ = 1u;
    std::filesystem::path envImagePath_;
    gpu::GpuTexture       envTex_;
    gpu::GpuTexture       studioEnvTex_; // Built-in GGX-prefiltered Studio dome and panels
    gpu::GpuTexture       studioAmbientEnvTex_; // Same dome without panels when authored lights are present
    bool                  studioHasUserLights_ = false;
    u64                   studioLightRevision_ = 0;
    u64                   studioVisibilityRevision_ = 0;
    u64                   studioStructureRevision_ = 0;
    std::filesystem::path fallbackAssetDir_;
};

} // namespace frame::render
