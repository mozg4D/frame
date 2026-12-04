#include "render/material_system.hpp"

#include <objbase.h>
#include <wincodec.h>
#ifdef FRAME_HAS_LIBWEBP
#include <webp/decode.h>
#endif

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

u16 floatToHalf(f32 f) {
    u32 x = 0;
    std::memcpy(&x, &f, 4);
    const u32 sign = (x >> 16) & 0x8000u;
    const i32 exp  = static_cast<i32>((x >> 23) & 0xFFu) - 127;
    u32 mant       = x & 0x7FFFFFu;
    if (exp > 15) return static_cast<u16>(sign | 0x7BFFu); // Clamp huge HDR values cleanly below Inf
    if (exp < -14) return static_cast<u16>(sign);
    return static_cast<u16>(sign | (static_cast<u32>(exp + 15) << 10) | (mant >> 13));
}

} // namespace

bool MaterialSystem::generateDerivedNormalMapRgba8(const DecodedImageRgba8& colorImg,
                                                   DecodedImageRgba8& outNormal,
                                                   f32 strength) {
    outNormal = DecodedImageRgba8{};
    if (colorImg.width == 0 || colorImg.height == 0 ||
        colorImg.pixels.size() < static_cast<size_t>(colorImg.width) * colorImg.height * 4u) {
        return false;
    }
    const u32 w = colorImg.width;
    const u32 h = colorImg.height;
    outNormal.width  = w;
    outNormal.height = h;
    outNormal.pixels.resize(static_cast<size_t>(w) * h * 4u);

    auto lumaAt = [&](i32 x, i32 y) -> f32 {
        const u32 cx = static_cast<u32>((x % static_cast<i32>(w) + static_cast<i32>(w)) % static_cast<i32>(w));
        const u32 cy = static_cast<u32>((y % static_cast<i32>(h) + static_cast<i32>(h)) % static_cast<i32>(h));
        const size_t i = (static_cast<size_t>(cy) * w + cx) * 4u;
        return (0.299f * static_cast<f32>(colorImg.pixels[i + 0]) +
                0.587f * static_cast<f32>(colorImg.pixels[i + 1]) +
                0.114f * static_cast<f32>(colorImg.pixels[i + 2])) * (1.0f / 255.0f);
    };

    const f32 k = std::max(strength, 0.1f);
    for (u32 y = 0; y < h; ++y) {
        const i32 iy = static_cast<i32>(y);
        for (u32 x = 0; x < w; ++x) {
            const i32 ix = static_cast<i32>(x);
            // 3x3 Sobel luminance height gradient
            const f32 tl = lumaAt(ix - 1, iy - 1);
            const f32 tc = lumaAt(ix,     iy - 1);
            const f32 tr = lumaAt(ix + 1, iy - 1);
            const f32 ml = lumaAt(ix - 1, iy);
            const f32 mr = lumaAt(ix + 1, iy);
            const f32 bl = lumaAt(ix - 1, iy + 1);
            const f32 bc = lumaAt(ix,     iy + 1);
            const f32 br = lumaAt(ix + 1, iy + 1);

            const f32 dx = (tr + 2.0f * mr + br) - (tl + 2.0f * ml + bl);
            const f32 dy = (bl + 2.0f * bc + br) - (tl + 2.0f * tc + tr);
            Vec3f n = normalize(Vec3f{-dx * k, -dy * k, 1.0f});
            const size_t di = (static_cast<size_t>(y) * w + x) * 4u;
            outNormal.pixels[di + 0] = static_cast<u8>(std::clamp(std::lround((n.x * 0.5f + 0.5f) * 255.0f), 0l, 255l));
            outNormal.pixels[di + 1] = static_cast<u8>(std::clamp(std::lround((n.y * 0.5f + 0.5f) * 255.0f), 0l, 255l));
            outNormal.pixels[di + 2] = static_cast<u8>(std::clamp(std::lround((n.z * 0.5f + 0.5f) * 255.0f), 0l, 255l));
            outNormal.pixels[di + 3] = 255u;
        }
    }
    return true;
}

bool MaterialSystem::decodeRadianceHdrBytes(std::span<const u8> bytes,
                                            u32& outW,
                                            u32& outH,
                                            std::vector<f32>& outRgba32f) {
    outW = outH = 0;
    outRgba32f.clear();
    if (bytes.size() < 16) return false;

    size_t pos = 0;
    auto readLine = [&]() -> std::string {
        std::string line;
        while (pos < bytes.size()) {
            const char c = static_cast<char>(bytes[pos++]);
            if (c == '\n') break;
            if (c != '\r') line.push_back(c);
        }
        return line;
    };

    const std::string magic = readLine();
    if (magic.rfind("#?RADIANCE", 0) != 0 && magic.rfind("#?RGBE", 0) != 0) return false;

    while (pos < bytes.size()) {
        const std::string line = readLine();
        if (line.empty()) break;
    }
    const std::string resLine = readLine();
    int h = 0, w = 0;
    if (std::sscanf(resLine.c_str(), "-Y %d +X %d", &h, &w) != 2 &&
        std::sscanf(resLine.c_str(), "+Y %d +X %d", &h, &w) != 2) {
        return false;
    }
    if (w <= 0 || h <= 0 || w > 16384 || h > 8192) return false;

    outW = static_cast<u32>(w);
    outH = static_cast<u32>(h);
    outRgba32f.resize(static_cast<size_t>(outW) * outH * 4u, 0.0f);
    std::vector<u8> scanline(static_cast<size_t>(outW) * 4u);

    auto rgbeToFloat = [](u8 r, u8 g, u8 b, u8 e, f32* dst) {
        if (e == 0) {
            dst[0] = dst[1] = dst[2] = 0.0f;
            dst[3] = 1.0f;
            return;
        }
        const f32 sc = std::ldexp(1.0f, static_cast<int>(e) - (128 + 8));
        dst[0] = (static_cast<f32>(r) + 0.5f) * sc;
        dst[1] = (static_cast<f32>(g) + 0.5f) * sc;
        dst[2] = (static_cast<f32>(b) + 0.5f) * sc;
        dst[3] = 1.0f;
    };

    for (u32 y = 0; y < outH; ++y) {
        if (pos + 4 > bytes.size()) return false;
        const bool newRle = (bytes[pos] == 2 && bytes[pos + 1] == 2 &&
                             ((static_cast<u32>(bytes[pos + 2]) << 8) | bytes[pos + 3]) == outW);
        if (newRle) {
            pos += 4;
            for (u32 ch = 0; ch < 4; ++ch) {
                u32 x = 0;
                while (x < outW) {
                    if (pos >= bytes.size()) return false;
                    const u8 code = bytes[pos++];
                    if (code > 128) {
                        const u32 run = static_cast<u32>(code - 128);
                        if (pos >= bytes.size() || x + run > outW) return false;
                        const u8 val = bytes[pos++];
                        for (u32 k = 0; k < run; ++k) scanline[(x++) * 4u + ch] = val;
                    } else {
                        const u32 run = static_cast<u32>(code);
                        if (run == 0 || pos + run > bytes.size() || x + run > outW) return false;
                        for (u32 k = 0; k < run; ++k) scanline[(x++) * 4u + ch] = bytes[pos++];
                    }
                }
            }
            for (u32 x = 0; x < outW; ++x) {
                rgbeToFloat(scanline[x * 4u + 0], scanline[x * 4u + 1],
                            scanline[x * 4u + 2], scanline[x * 4u + 3],
                            &outRgba32f[(static_cast<size_t>(y) * outW + x) * 4u]);
            }
        } else {
            // Uncompressed RGBE scanline
            if (pos + static_cast<size_t>(outW) * 4u > bytes.size()) return false;
            for (u32 x = 0; x < outW; ++x) {
                rgbeToFloat(bytes[pos], bytes[pos + 1], bytes[pos + 2], bytes[pos + 3],
                            &outRgba32f[(static_cast<size_t>(y) * outW + x) * 4u]);
                pos += 4;
            }
        }
    }
    return true;
}

bool MaterialSystem::decodeImageBytes(std::span<const u8> encodedBytes, DecodedImageRgba8& outImage) {
    outImage = DecodedImageRgba8{};
    if (encodedBytes.empty()) return false;

#ifdef FRAME_HAS_LIBWEBP
    // Fast native libwebp path for RIFF/WEBP (works on all Windows machines without Microsoft Store WebP codec!)
    if (encodedBytes.size() >= 12u &&
        std::memcmp(encodedBytes.data(), "RIFF", 4) == 0 &&
        std::memcmp(encodedBytes.data() + 8, "WEBP", 4) == 0) {
        int w = 0, h = 0;
        u8* rgba = WebPDecodeRGBA(encodedBytes.data(), encodedBytes.size(), &w, &h);
        if (rgba && w > 0 && h > 0) {
            outImage.width  = static_cast<u32>(w);
            outImage.height = static_cast<u32>(h);
            const size_t nBytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
            outImage.pixels.assign(rgba, rgba + nBytes);
            WebPFree(rgba);
            return true;
        }
        if (rgba) WebPFree(rgba);
    }
#endif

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
    textureAlphaKindByGuid_.clear();
    for (auto& [uid, tex] : derivedNormalsByGuid_) {
        ctx_->destroyTexture(tex);
    }
    derivedNormalsByGuid_.clear();
    syncedRevision_ = 0;
}

void MaterialSystem::shutdown() {
    if (!ctx_) return;
    clearTextures();
    for (auto& [k, tex] : standaloneTexturesByPath_) {
        ctx_->destroyTexture(tex);
    }
    standaloneTexturesByPath_.clear();
    if (envTex_.valid()) ctx_->destroyTexture(envTex_);
    ctx_->destroyBuffer(materialsBuf_);
    materialCapacity_ = 0;
    materialCount_    = 0;
    ctx_ = nullptr;
}

void MaterialSystem::setEnvironmentMode(u32 mode) {
    const u32 clamped = std::min(mode, 2u);
    if (envMode_ != clamped) {
        envMode_ = clamped;
        ++envRevision_;
    }
}

u32 MaterialSystem::envBindingWord() const {
    if (envMode_ == 1u) return 0xFFFFFFFEu; // Environment OFF
    if (envMode_ == 2u && envTex_.valid() && envTex_.srvIndex != kInvalidU32) return envTex_.srvIndex;
    return kInvalidU32; // Default procedural Frame studio dome
}

bool MaterialSystem::loadEnvironmentImage(const std::filesystem::path& path) {
    if (!ctx_ || path.empty()) return false;
    std::vector<u8> diskBytes;
    if (!readFileBytes(path, diskBytes) || diskBytes.empty()) return false;

    u32 w = 0, h = 0;
    std::vector<f32> rgba32f;
    if (!decodeRadianceHdrBytes(diskBytes, w, h, rgba32f)) {
        DecodedImageRgba8 img{};
        if (!decodeImageBytes(diskBytes, img) || img.width == 0 || img.height == 0) return false;
        w = img.width;
        h = img.height;
        rgba32f.resize(static_cast<size_t>(w) * h * 4u);
        for (size_t i = 0; i < static_cast<size_t>(w) * h; ++i) {
            rgba32f[i * 4 + 0] = std::pow(static_cast<f32>(img.pixels[i * 4 + 0]) / 255.0f, 2.2f);
            rgba32f[i * 4 + 1] = std::pow(static_cast<f32>(img.pixels[i * 4 + 1]) / 255.0f, 2.2f);
            rgba32f[i * 4 + 2] = std::pow(static_cast<f32>(img.pixels[i * 4 + 2]) / 255.0f, 2.2f);
            rgba32f[i * 4 + 3] = 1.0f;
        }
    }

    const u32 numMips = calcMipLevels(w, h);
    std::vector<std::vector<f32>> fMips;
    fMips.reserve(numMips);
    fMips.push_back(std::move(rgba32f));
    u32 prevW = w, prevH = h;
    for (u32 m = 1; m < numMips; ++m) {
        const u32 curW = std::max(1u, prevW >> 1);
        const u32 curH = std::max(1u, prevH >> 1);
        const auto& src = fMips.back();
        std::vector<f32> dst(static_cast<size_t>(curW) * curH * 4u);
        for (u32 y = 0; y < curH; ++y) {
            const u32 sy0 = std::min(y * 2u, prevH - 1u);
            const u32 sy1 = std::min(y * 2u + 1u, prevH - 1u);
            for (u32 x = 0; x < curW; ++x) {
                const u32 sx0 = std::min(x * 2u, prevW - 1u);
                const u32 sx1 = std::min(x * 2u + 1u, prevW - 1u);
                for (u32 c = 0; c < 4u; ++c) {
                    dst[(static_cast<size_t>(y) * curW + x) * 4u + c] = 0.25f * (
                        src[(static_cast<size_t>(sy0) * prevW + sx0) * 4u + c] +
                        src[(static_cast<size_t>(sy0) * prevW + sx1) * 4u + c] +
                        src[(static_cast<size_t>(sy1) * prevW + sx0) * 4u + c] +
                        src[(static_cast<size_t>(sy1) * prevW + sx1) * 4u + c]);
                }
            }
        }
        fMips.push_back(std::move(dst));
        prevW = curW;
        prevH = curH;
    }

    std::vector<std::vector<u8>> halfMips(numMips);
    std::vector<std::span<const u8>> mipSpans;
    mipSpans.reserve(numMips);
    for (u32 m = 0; m < numMips; ++m) {
        const auto& fm = fMips[m];
        halfMips[m].resize(fm.size() * 2u);
        auto* hDst = reinterpret_cast<u16*>(halfMips[m].data());
        for (size_t i = 0; i < fm.size(); ++i) hDst[i] = floatToHalf(fm[i]);
        mipSpans.emplace_back(halfMips[m].data(), halfMips[m].size());
    }

    ctx_->waitIdle();
    if (envTex_.valid()) ctx_->destroyTexture(envTex_);

    envTex_ = ctx_->createTexture2D(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_NONE, numMips, nullptr, L"EnvironmentHdri");
    ctx_->uploadTexture2DMipsSync(envTex_, mipSpans);

    envTex_.srvIndex = ctx_->bindlessHeap().allocate();
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format                    = DXGI_FORMAT_R16G16B16A16_FLOAT;
    srv.ViewDimension             = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping   = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MostDetailedMip = 0;
    srv.Texture2D.MipLevels       = numMips;
    ctx_->device()->CreateShaderResourceView(envTex_.resource.Get(), &srv, ctx_->bindlessHeap().cpu(envTex_.srvIndex));

    envImagePath_ = path;
    envMode_      = 2u;
    ++envRevision_;
    return true;
}

u32 MaterialSystem::ensureDerivedNormalUploaded(const TextureAssetRecord& asset, const std::filesystem::path& assetBaseDir) {
    if (!ctx_) return kInvalidU32;
    if (auto it = derivedNormalsByGuid_.find(asset.uid); it != derivedNormalsByGuid_.end()) {
        return it->second.srvIndex;
    }

    DecodedImageRgba8 colorImg{};
    bool ok = false;
    if (!asset.encodedBytes.empty()) {
        ok = decodeImageBytes(asset.encodedBytes, colorImg);
    } else if (!asset.path.empty()) {
        std::filesystem::path p(asset.path);
        if (p.is_relative() && !assetBaseDir.empty()) p = assetBaseDir / p;
        std::vector<u8> diskBytes;
        if (readFileBytes(p, diskBytes)) ok = decodeImageBytes(diskBytes, colorImg);
    }
    if (!ok) return kInvalidU32;

    DecodedImageRgba8 normImg{};
    if (!generateDerivedNormalMapRgba8(colorImg, normImg, 2.5f)) return kInvalidU32;
    auto mips = generateMipChainRgba8(normImg);
    if (mips.empty()) return kInvalidU32;

    const u32 mipCount = static_cast<u32>(mips.size());
    gpu::GpuTexture tex = ctx_->createTexture2D(
        normImg.width, normImg.height, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE, mipCount, nullptr, L"DerivedNormalMap");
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
    derivedNormalsByGuid_.emplace(asset.uid, std::move(tex));
    return srvIdx;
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

    // Detect RGBA alpha profile for Auto alphaMode (0=Opaque, 1=BinaryCutout, 2=SoftBlend)
    u8 alphaKind = 0u;
    {
        bool anyTransparent = false;
        bool anyMidAlpha    = false;
        const size_t pxCount = static_cast<size_t>(decoded.width) * decoded.height;
        const size_t step = std::max<size_t>(1, pxCount / 65536u);
        for (size_t i = 0; i < pxCount; i += step) {
            const u8 a = decoded.pixels[i * 4u + 3u];
            if (a < 250u) {
                anyTransparent = true;
                if (a > 16u) anyMidAlpha = true;
            }
        }
        if (anyTransparent) alphaKind = anyMidAlpha ? 2u : 1u;
    }
    textureAlphaKindByGuid_[asset.uid] = alphaKind;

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

u32 MaterialSystem::standaloneTextureSrv(const std::string& pathKey) const {
    auto it = standaloneTexturesByPath_.find(pathKey);
    return it != standaloneTexturesByPath_.end() ? it->second.srvIndex : kInvalidU32;
}

u32 MaterialSystem::ensureStandaloneTextureSrv(const std::filesystem::path& path) {
    if (!ctx_ || path.empty()) return kInvalidU32;
    const std::string key = path.string();
    if (auto it = standaloneTexturesByPath_.find(key); it != standaloneTexturesByPath_.end()) {
        return it->second.srvIndex;
    }
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) {
        standaloneTexturesByPath_.emplace(key, gpu::GpuTexture{});
        return kInvalidU32;
    }
    const std::streamsize sz = f.tellg();
    if (sz <= 0 || sz > 64 * 1024 * 1024) {
        standaloneTexturesByPath_.emplace(key, gpu::GpuTexture{});
        return kInvalidU32;
    }
    f.seekg(0, std::ios::beg);
    std::vector<u8> bytes(static_cast<size_t>(sz));
    if (!f.read(reinterpret_cast<char*>(bytes.data()), sz)) {
        standaloneTexturesByPath_.emplace(key, gpu::GpuTexture{});
        return kInvalidU32;
    }
    DecodedImageRgba8 decoded{};
    if (!decodeImageBytes(bytes, decoded) || decoded.width == 0 || decoded.height == 0) {
        standaloneTexturesByPath_.emplace(key, gpu::GpuTexture{});
        return kInvalidU32;
    }
    auto mips = generateMipChainRgba8(decoded);
    if (mips.empty()) {
        standaloneTexturesByPath_.emplace(key, gpu::GpuTexture{});
        return kInvalidU32;
    }
    const u32 mipCount = static_cast<u32>(mips.size());
    gpu::GpuTexture tex = ctx_->createTexture2D(
        decoded.width, decoded.height, DXGI_FORMAT_R8G8B8A8_UNORM,
        D3D12_RESOURCE_FLAG_NONE, mipCount, nullptr, L"LibraryTexture");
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
    standaloneTexturesByPath_.emplace(key, std::move(tex));
    return srvIdx;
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
    hasTransparentMaterials_ = false;
    hasAlphaCutoutMaterials_ = false;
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
        // Auto-derive Sobel normal map from base color texture when bump/heightBump > 0 and no explicit normal map is set!
        if (gm.mapSrv1[2] == kInvalidU32 && m.mapAssets[kMapColor] < assets.size() &&
            (m.bump > 1e-4 || m.heightBump > 1e-4)) {
            const u32 dSrv = ensureDerivedNormalUploaded(assets[m.mapAssets[kMapColor]], assetBaseDir);
            if (dSrv != kInvalidU32) {
                gm.mapSrv1[2] = dSrv;
                anyMap = true;
            }
        }
        // Auto alphaMode (0): auto-link RGBA color texture alpha when present and no separate opacity map overrides it!
        u32 effAlphaMode = m.alphaMode;
        if (effAlphaMode == 0u && gm.mapSrv0[0] != kInvalidU32 && gm.mapSrv0[1] == kInvalidU32 && m.mapAssets[kMapColor] < assets.size()) {
            if (auto ait = textureAlphaKindByGuid_.find(assets[m.mapAssets[kMapColor]].uid); ait != textureAlphaKindByGuid_.end()) {
                if (ait->second == 1u)      effAlphaMode = 2u; // Binary alpha -> Cutout
                else if (ait->second == 2u) effAlphaMode = 3u; // Soft alpha -> Blend
            }
        }
        gm.alphaNormalParams.x = static_cast<f32>(effAlphaMode);
        const bool isCutout = (effAlphaMode == 2u) && (gm.mapSrv0[0] != kInvalidU32 || gm.mapSrv0[1] != kInvalidU32);
        const bool isTrans  = !isCutout && (effAlphaMode != 1u) &&
                              (m.opac > 0.5 || effAlphaMode == 3u || gm.mapSrv0[1] != kInvalidU32);
        if (isTrans)  hasTransparentMaterials_ = true;
        if (isCutout) hasAlphaCutoutMaterials_ = true;
        gm.channels[0] = m.opacityChannel;
        gm.channels[1] = m.roughChannel;
        gm.channels[2] = m.metalChannel;
        gm.channels[3] = m.aoChannel;
        gm.flags[0]    = (anyMap ? 1u : 0u) | (isTrans ? 2u : 0u) | (isCutout ? 4u : 0u);
        packed[i] = gm;
    }

    ctx_->uploadBufferDataSync(materialsBuf_, 0, packed.data(), packed.size() * sizeof(GpuMaterial));
    syncedRevision_ = rev;
}

} // namespace frame::render
