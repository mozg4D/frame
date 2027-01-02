#pragma once

#include "core/types.hpp"
#include "geometry/normal_map_kernel.hpp"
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

// Direct DX12 SM 6.6 Bindless Material & Texture System.
// Decodes embedded HASH WebP (libwebp), PNG/BMP (portable io::image_decode), and JPEG (portable io::jpeg_decode) images,
// generates full mip chains, binds directly to ResourceDescriptorHeap, and packs SceneStore::materials()
// into a single StructuredBuffer<GpuMaterial>.
class MaterialSystem {
public:
    bool init(gpu::Dx12Context& ctx, JobSystem* jobs = nullptr);
    void shutdown();

    static bool readFileBytes(const std::filesystem::path& path, std::vector<u8>& out);
    bool decodeTexture(const TextureAssetRecord& asset, const std::filesystem::path& base, DecodedImageRgba8& out) const;
    // Image decoder (WebP via libwebp, PNG/BMP via portable io::image_decode, JPEG via portable io::jpeg_decode -> RGBA8)
    static bool decodeImageBytes(std::span<const u8> encodedBytes, DecodedImageRgba8& outImage);

    // Exact FrameNormalMaps 32-preset multi-band derived normal map generator (shared in geometry/normal_map_kernel)
    using NormalMapPreset = frame::normal_map::NormalMapPreset;
    static NormalMapPreset lookupNormalMapPreset(std::string_view pathHint);
    static bool generateDerivedNormalMapRgba8(const DecodedImageRgba8& colorImg,
                                              DecodedImageRgba8& outNormal,
                                              f32 strength = 3.0f,
                                              std::string_view pathHint = {});

    // Standalone Radiance .hdr (RGBE + RLE) decoder -> linear RGBA32F equirectangular environment
    static bool decodeRadianceHdrBytes(std::span<const u8> bytes,
                                       u32& outW,
                                       u32& outH,
                                       std::vector<f32>& outRgba32f,
                                       u32 maxDimension = UINT32_MAX);

    // Environment dome control: 0 = Default Studio, 1 = Off, 2 = Equirectangular HDRI/Image
    bool loadEnvironmentImage(const std::filesystem::path& path);
    bool loadEnvironmentImageFromMemory(std::span<const u8> encodedBytes, const std::filesystem::path& cacheKey);
    void setEnvironmentMode(u32 mode);
    u32  environmentMode() const { return envMode_; }
    u32  envBindingWord() const;       // 0xFFFFFFFF = Default (DXR analytic dome), 0xFFFFFFFE = Off, else HDRI SRV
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
    bool isMaterialTransparent(u32 matId) const { return matId < matKindFlags_.size() && (matKindFlags_[matId] & 1u) != 0u; }
    bool isMaterialCutout(u32 matId) const { return matId < matKindFlags_.size() && (matKindFlags_[matId] & 2u) != 0u; }

    // Returns ResourceDescriptorHeap SRV index for a SceneStore texture asset index (or kInvalidU32 if unavailable)
    u32 textureSrvForAsset(const SceneStore& scene, u32 assetIdx) const;
    bool textureHasAlpha(Guid128 uid) const {
        const auto it = texturesByGuid_.find(uid);
        return it != texturesByGuid_.end() && it->second.hasAlpha;
    }

    // Lazily decodes & uploads a standalone library texture (e.g. built-in textures/*.webp) and caches its SRV
    u32 ensureStandaloneTextureSrv(const std::filesystem::path& path);
    u32 standaloneTextureSrv(const std::string& pathKey) const;

    void setFallbackAssetDir(std::filesystem::path dir) { fallbackAssetDir_ = std::move(dir); }
    const std::filesystem::path& fallbackAssetDir() const { return fallbackAssetDir_; }

private:
    struct Texture {
        gpu::GpuTexture color, normal;
        u64 hash = 0;
        u32 recipe = 0;
        u8 alpha = 0; // Opaque, cutout, blend
        bool hasAlpha = false; // Any non-opaque texel for authoring, including near-opaque pixels.
    };
    void releaseAsset(Texture& texture);
    gpu::GpuTexture uploadImage(DecodedImageRgba8& image, const wchar_t* label, Texture* source = nullptr);
    Texture* ensureTextureUploaded(const TextureAssetRecord&, const std::filesystem::path&, bool derive);

    JobSystem*        jobs_ = nullptr;
    gpu::Dx12Context* ctx_ = nullptr;
    gpu::GpuBuffer    materialsBuf_;
    u32               materialCapacity_ = 0;
    u32               materialCount_    = 0;
    u64               syncedRevision_   = 0;
    std::vector<u8>   matKindFlags_; // bit 0 = transparent, bit 1 = cutout

    std::unordered_map<Guid128, Texture, Guid128Hash> texturesByGuid_;
    std::unordered_map<std::string, gpu::GpuTexture>          standaloneTexturesByPath_;

    u32                   envMode_     = 0u; // 0=Default, 1=Off, 2=Image
    u64                   envRevision_ = 1u;
    std::filesystem::path envImagePath_;
    gpu::GpuTexture       envTex_;
    std::filesystem::path fallbackAssetDir_;
};

} // namespace frame::render
