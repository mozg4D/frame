#include "render/material_system.hpp"

#include <objbase.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace frame::render {

namespace {

u32 calcMipLevels(u32 w, u32 h) {
    u32 m = 1;
    u32 d = std::max(w, h);
    while (d > 1) {
        d >>= 1;
        ++m;
    }
    return m;
}

std::vector<std::vector<u8>> generateMipChainRgba8(const DecodedImageRgba8& base) {
    std::vector<std::vector<u8>> mips;
    if (base.width == 0 || base.height == 0 || base.pixels.size() < static_cast<size_t>(base.width) * base.height * 4u) {
        return mips;
    }
    const u32 numMips = calcMipLevels(base.width, base.height);
    mips.reserve(numMips);
    mips.push_back(base.pixels);

    u32 prevW = base.width;
    u32 prevH = base.height;
    for (u32 m = 1; m < numMips; ++m) {
        const u32 curW = std::max(1u, prevW >> 1);
        const u32 curH = std::max(1u, prevH >> 1);
        const auto& src = mips.back();
        std::vector<u8> dst(static_cast<size_t>(curW) * curH * 4u);

        for (u32 y = 0; y < curH; ++y) {
            const u32 sy0 = std::min(y * 2u, prevH - 1u);
            const u32 sy1 = std::min(y * 2u + 1u, prevH - 1u);
            for (u32 x = 0; x < curW; ++x) {
                const u32 sx0 = std::min(x * 2u, prevW - 1u);
                const u32 sx1 = std::min(x * 2u + 1u, prevW - 1u);

                const size_t i00 = (static_cast<size_t>(sy0) * prevW + sx0) * 4u;
                const size_t i10 = (static_cast<size_t>(sy0) * prevW + sx1) * 4u;
                const size_t i01 = (static_cast<size_t>(sy1) * prevW + sx0) * 4u;
                const size_t i11 = (static_cast<size_t>(sy1) * prevW + sx1) * 4u;
                const size_t di  = (static_cast<size_t>(y) * curW + x) * 4u;

                for (u32 c = 0; c < 4u; ++c) {
                    const u32 sum = static_cast<u32>(src[i00 + c]) +
                                    static_cast<u32>(src[i10 + c]) +
                                    static_cast<u32>(src[i01 + c]) +
                                    static_cast<u32>(src[i11 + c]) + 2u;
                    dst[di + c] = static_cast<u8>(sum >> 2);
                }
            }
        }
        mips.push_back(std::move(dst));
        prevW = curW;
        prevH = curH;
    }
    return mips;
}

bool readFileBytes(const std::filesystem::path& path, std::vector<u8>& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) return false;
    const auto sz = f.tellg();
    if (sz <= 0) return false;
    out.resize(static_cast<size_t>(sz));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(out.data()), sz);
    return static_cast<bool>(f);
}

} // namespace

bool MaterialSystem::decodeImageBytes(std::span<const u8> encodedBytes, DecodedImageRgba8& outImage) {
    outImage = DecodedImageRgba8{};
    if (encodedBytes.empty()) return false;

    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool didInitCom = (comHr == S_OK || comHr == S_FALSE);

    bool ok = false;
    do {
        gpu::ComPtr<IWICImagingFactory> factory;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) {
            break;
        }

        gpu::ComPtr<IWICStream> stream;
        if (FAILED(factory->CreateStream(&stream))) break;
        if (FAILED(stream->InitializeFromMemory(
                const_cast<BYTE*>(reinterpret_cast<const BYTE*>(encodedBytes.data())),
                static_cast<DWORD>(encodedBytes.size())))) {
            break;
        }

        gpu::ComPtr<IWICBitmapDecoder> decoder;
        if (FAILED(factory->CreateDecoderFromStream(
                stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder))) {
            break;
        }

        gpu::ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, &frame))) break;

        UINT w = 0, h = 0;
        if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) break;

        gpu::ComPtr<IWICFormatConverter> converter;
        if (FAILED(factory->CreateFormatConverter(&converter))) break;
        if (FAILED(converter->Initialize(
                frame.Get(),
                GUID_WICPixelFormat32bppRGBA,
                WICBitmapDitherTypeNone,
                nullptr,
                0.0,
                WICBitmapPaletteTypeCustom))) {
            break;
        }

        outImage.width  = static_cast<u32>(w);
        outImage.height = static_cast<u32>(h);
        outImage.pixels.resize(static_cast<size_t>(w) * h * 4u);
        if (FAILED(converter->CopyPixels(
                nullptr,
                w * 4u,
                static_cast<UINT>(outImage.pixels.size()),
                outImage.pixels.data()))) {
            outImage = DecodedImageRgba8{};
            break;
        }
        ok = true;
    } while (false);

    if (didInitCom) CoUninitialize();
    return ok;
}

bool MaterialSystem::init(gpu::Dx12Context& ctx) {
    ctx_ = &ctx;
    materialCapacity_ = 256;
    materialCount_    = 0;
    syncedRevision_   = 0;

    materialsBuf_ = ctx_->createBuffer(
        static_cast<u64>(materialCapacity_) * sizeof(GpuMaterial),
        D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_FLAG_NONE,
        L"SceneMaterials");
    ctx_->createBufferSrv(materialsBuf_, materialCapacity_, sizeof(GpuMaterial), false);

    // Upload 1 default material at slot 0 so bindless reads are always valid
    GpuMaterial defMat{};
    ctx_->uploadBufferDataSync(materialsBuf_, 0, &defMat, sizeof(GpuMaterial));
    return true;
}

void MaterialSystem::clearTextures() {
    if (!ctx_) return;
    ctx_->waitIdle();
    for (auto& [uid, tex] : texturesByGuid_) {
        ctx_->destroyTexture(tex);
    }
    texturesByGuid_.clear();
    syncedRevision_ = 0;
}

void MaterialSystem::shutdown() {
    if (!ctx_) return;
    clearTextures();
    ctx_->destroyBuffer(materialsBuf_);
    materialCapacity_ = 0;
    materialCount_    = 0;
    ctx_ = nullptr;
}

u32 MaterialSystem::ensureTextureUploaded(const TextureAssetRecord& asset, const std::filesystem::path& assetBaseDir) {
    if (!ctx_) return kInvalidU32;
    if (auto it = texturesByGuid_.find(asset.uid); it != texturesByGuid_.end()) {
        return it->second.srvIndex;
    }

    DecodedImageRgba8 decoded{};
    bool ok = false;
    if (!asset.encodedBytes.empty()) {
        ok = decodeImageBytes(asset.encodedBytes, decoded);
    } else if (!asset.path.empty()) {
        std::filesystem::path p(asset.path);
        if (p.is_relative() && !assetBaseDir.empty()) p = assetBaseDir / p;
        std::vector<u8> diskBytes;
        if (readFileBytes(p, diskBytes)) {
            ok = decodeImageBytes(diskBytes, decoded);
        }
    }
    if (!ok || decoded.width == 0 || decoded.height == 0) {
        return kInvalidU32;
    }

    // Clamp massive textures safely to DX12 16384 limit (all normal 1K..8K textures stay full-res)
    auto mips = generateMipChainRgba8(decoded);
    if (mips.empty()) return kInvalidU32;

    const u32 mipCount = static_cast<u32>(mips.size());
    gpu::GpuTexture tex = ctx_->createTexture2D(
        decoded.width,
        decoded.height,
        DXGI_FORMAT_R8G8B8A8_UNORM,
        D3D12_RESOURCE_FLAG_NONE,
        mipCount,
        nullptr,
        L"MaterialTexture");

    std::vector<std::span<const u8>> mipSpans;
    mipSpans.reserve(mipCount);
    for (const auto& m : mips) mipSpans.emplace_back(m.data(), m.size());
    ctx_->uploadTexture2DMipsSync(tex, mipSpans);

    tex.srvIndex = ctx_->bindlessHeap().allocate();
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format                    = DXGI_FORMAT_R8G8B8A8_UNORM;
    srv.ViewDimension             = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping   = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MostDetailedMip = 0;
    srv.Texture2D.MipLevels       = mipCount;
    ctx_->device()->CreateShaderResourceView(tex.resource.Get(), &srv, ctx_->bindlessHeap().cpu(tex.srvIndex));

    const u32 srvIdx = tex.srvIndex;
    texturesByGuid_.emplace(asset.uid, std::move(tex));
    return srvIdx;
}

u32 MaterialSystem::textureSrvForAsset(const SceneStore& scene, u32 assetIdx) const {
    const auto& assets = scene.textureAssets();
    if (assetIdx >= assets.size()) return kInvalidU32;
    auto it = texturesByGuid_.find(assets[assetIdx].uid);
    return it != texturesByGuid_.end() ? it->second.srvIndex : kInvalidU32;
}

void MaterialSystem::syncFromScene(const SceneStore& scene, const std::filesystem::path& assetBaseDir) {
    if (!ctx_) return;
    const u64 rev = scene.materialRevision();
    if (rev == syncedRevision_) return;

    const auto& assets = scene.textureAssets();
    std::vector<u32> assetSrvs(assets.size(), kInvalidU32);
    for (size_t i = 0; i < assets.size(); ++i) {
        assetSrvs[i] = ensureTextureUploaded(assets[i], assetBaseDir);
    }

    const auto& mats = scene.materials();
    materialCount_ = static_cast<u32>(mats.size());

    if (materialCount_ > materialCapacity_) {
        ctx_->waitIdle();
        ctx_->destroyBuffer(materialsBuf_);
        materialCapacity_ = std::max(materialCount_, materialCapacity_ * 2u);
        materialsBuf_ = ctx_->createBuffer(
            static_cast<u64>(materialCapacity_) * sizeof(GpuMaterial),
            D3D12_HEAP_TYPE_DEFAULT,
            D3D12_RESOURCE_FLAG_NONE,
            L"SceneMaterials");
        ctx_->createBufferSrv(materialsBuf_, materialCapacity_, sizeof(GpuMaterial), false);
    }

    std::vector<GpuMaterial> packed(std::max<u32>(materialCount_, 1u));
    for (u32 i = 0; i < materialCount_; ++i) {
        const MaterialRecord& m = mats[i];
        GpuMaterial gm{};
        const Vec3f linRgb = MaterialRecord::hslToLinear(m.h, m.s, m.l);
        gm.baseColorAndEmissive = {linRgb.x, linRgb.y, linRgb.z, static_cast<f32>(m.emm * 0.01)};
        gm.surfaceParams = {
            static_cast<f32>(std::clamp(m.rough * 0.01, 0.0, 1.0)),
            static_cast<f32>(std::clamp(m.metal * 0.01, 0.0, 1.0)),
            static_cast<f32>(std::clamp(1.0 - m.opac * 0.01, 0.0, 1.0)),
            static_cast<f32>(m.bump * 0.01)
        };
        gm.opticalParams = {
            static_cast<f32>(m.ior),
            static_cast<f32>(std::clamp(m.sss * 0.01, 0.0, 1.0)),
            static_cast<f32>(m.sssRadius),
            static_cast<f32>(std::clamp(m.aoStrength * 0.01, 0.0, 1.0))
        };
        gm.alphaNormalParams = {
            static_cast<f32>(m.alphaMode),
            static_cast<f32>(std::clamp(m.alphaCutoff * 0.01, 0.0, 1.0)),
            static_cast<f32>(m.heightBump * 0.01),
            static_cast<f32>(m.normalY)
        };

        bool anyMap = false;
        for (u32 s = 0; s < 4; ++s) {
            const u32 a0 = m.mapAssets[s];
            const u32 a1 = m.mapAssets[s + 4];
            gm.mapSrv0[s] = (a0 < assetSrvs.size()) ? assetSrvs[a0] : kInvalidU32;
            gm.mapSrv1[s] = (a1 < assetSrvs.size()) ? assetSrvs[a1] : kInvalidU32;
            if (gm.mapSrv0[s] != kInvalidU32 || gm.mapSrv1[s] != kInvalidU32) anyMap = true;
        }
        gm.channels[0] = m.opacityChannel;
        gm.channels[1] = m.roughChannel;
        gm.channels[2] = m.metalChannel;
        gm.channels[3] = m.aoChannel;
        gm.flags[0]    = anyMap ? 1u : 0u;
        packed[i] = gm;
    }

    ctx_->uploadBufferDataSync(materialsBuf_, 0, packed.data(), packed.size() * sizeof(GpuMaterial));
    syncedRevision_ = rev;
}

} // namespace frame::render
