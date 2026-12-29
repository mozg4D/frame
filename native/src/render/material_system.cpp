#include "render/material_system.hpp"
#include "core/utf8_path.hpp"
#include "core/job_system.hpp"
#include "core/expansion_budget.hpp"
#include "io/radiance.hpp"

#include <objbase.h>
#include <wincodec.h>
#ifdef FRAME_HAS_LIBWEBP
#include <webp/decode.h>
#endif

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <cstring>
#include <fstream>
#include <unordered_set>

namespace frame::render {

namespace {

f32 srgbTextureToLinear(f32 value) {
    return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
}

std::filesystem::path resolveTextureAssetPath(const std::string& assetPath,
                                              const std::filesystem::path& assetBaseDir,
                                              const std::filesystem::path& fallbackAssetDir) {
    std::filesystem::path p = pathFromUtf8(assetPath);
    if (p.is_absolute()) return p;
    std::error_code ec;
    if (!assetBaseDir.empty()) {
        const auto cand = assetBaseDir / p;
        if (std::filesystem::is_regular_file(cand, ec) && !ec) return cand;
    }
    if (!fallbackAssetDir.empty()) {
        const auto cand = fallbackAssetDir / p;
        if (std::filesystem::is_regular_file(cand, ec) && !ec) return cand;
    }
    return assetBaseDir.empty() ? p : (assetBaseDir / p);
}

u64 computeAssetContentHash(const TextureAssetRecord& asset,
                            const std::filesystem::path& assetBaseDir,
                            const std::filesystem::path& fallbackAssetDir) {
    u64 h = 14695981039346656037ull;
    auto mix = [&](const u8* p, size_t n) {
        for (size_t i = 0; i < n; ++i) { h ^= static_cast<u64>(p[i]); h *= 1099511628211ull; }
    };
    if (!asset.encodedBytes.empty()) {
        const u8 tag = 1u;
        mix(&tag, 1u);
        mix(asset.encodedBytes.data(), asset.encodedBytes.size());
    } else if (!asset.path.empty()) {
        const u8 tag = 2u;
        mix(&tag, 1u);
        mix(reinterpret_cast<const u8*>(asset.path.data()), asset.path.size());
        const std::filesystem::path p = resolveTextureAssetPath(asset.path, assetBaseDir, fallbackAssetDir);
        std::error_code ec;
        const auto sz = std::filesystem::file_size(p, ec);
        if (!ec) mix(reinterpret_cast<const u8*>(&sz), sizeof(sz));
        const auto mt = std::filesystem::last_write_time(p, ec);
        if (!ec) {
            const auto ticks = mt.time_since_epoch().count();
            mix(reinterpret_cast<const u8*>(&ticks), sizeof(ticks));
        }
    }
    return h;
}

u32 calcMipLevels(u32 w, u32 h) {
    u32 m = 1;
    u32 d = std::max(w, h);
    while (d > 1) {
        d >>= 1;
        ++m;
    }
    return m;
}

std::vector<std::vector<u8>> generateMipChainRgba8(DecodedImageRgba8& base, JobSystem* jobs, u8* alpha, bool* linked) {
    std::vector<std::vector<u8>> mips;
    if (base.width == 0 || base.height == 0 || base.pixels.size() < static_cast<size_t>(base.width) * base.height * 4u) {
        return mips;
    }
    const u32 numMips = calcMipLevels(base.width, base.height);
    mips.reserve(numMips);

    // Dilate RGB into fully transparent (a == 0) neighbor pixels on mip 0 (leaving alpha strictly 0)
    // so linear texture filtering at cutout foliage/decal borders never bleeds black (0,0,0) fringes.
    auto mip0 = std::move(base.pixels);
    bool translucent = false, midAlpha = false, hasAlpha = false;
    bool hasZeroAlpha = false;
    bool hasOpaqueAlpha = false;
    const size_t pxCount = static_cast<size_t>(base.width) * base.height;
    for (size_t i = 0; i < pxCount; ++i) {
        const u8 a = mip0[i * 4u + 3u];
        if (a == 0u) hasZeroAlpha = true;
        else hasOpaqueAlpha = true;
        hasAlpha |= a < 255u;
        translucent |= a < 250u;
        midAlpha |= a > 16u && a < 250u;
        if (hasZeroAlpha && hasOpaqueAlpha && (!alpha || midAlpha)) break;
    }
    if (linked) *linked = hasAlpha;
    if (alpha) *alpha = midAlpha ? 2u : translucent ? 1u : 0u;
    if (hasZeroAlpha && hasOpaqueAlpha) {
        std::vector<u8> validMask(pxCount, 0u);
        for (size_t i = 0; i < pxCount; ++i) {
            if (mip0[i * 4u + 3u] > 0u) validMask[i] = 1u;
        }
        std::vector<u8> nextPixels = mip0;
        std::vector<u8> nextMask   = validMask;
        for (int pass = 0; pass < 3; ++pass) {
            bool anyFilled = false;
            for (u32 y = 0; y < base.height; ++y) {
                const u32 y0 = (y > 0u) ? (y - 1u) : 0u;
                const u32 y1 = std::min(y + 1u, base.height - 1u);
                for (u32 x = 0; x < base.width; ++x) {
                    const size_t idx = static_cast<size_t>(y) * base.width + x;
                    if (validMask[idx]) continue;
                    const u32 x0 = (x > 0u) ? (x - 1u) : 0u;
                    const u32 x1 = std::min(x + 1u, base.width - 1u);
                    u32 rSum = 0u, gSum = 0u, bSum = 0u, cnt = 0u;
                    for (u32 ny = y0; ny <= y1; ++ny) {
                        for (u32 nx = x0; nx <= x1; ++nx) {
                            const size_t nIdx = static_cast<size_t>(ny) * base.width + nx;
                            if (!validMask[nIdx]) continue;
                            rSum += mip0[nIdx * 4u + 0u];
                            gSum += mip0[nIdx * 4u + 1u];
                            bSum += mip0[nIdx * 4u + 2u];
                            ++cnt;
                        }
                    }
                    if (cnt > 0u) {
                        nextPixels[idx * 4u + 0u] = static_cast<u8>((rSum + (cnt >> 1)) / cnt);
                        nextPixels[idx * 4u + 1u] = static_cast<u8>((gSum + (cnt >> 1)) / cnt);
                        nextPixels[idx * 4u + 2u] = static_cast<u8>((bSum + (cnt >> 1)) / cnt);
                        nextMask[idx] = 1u;
                        anyFilled = true;
                    }
                }
            }
            mip0.swap(nextPixels);
            validMask.swap(nextMask);
            if (!anyFilled) break;
            if (pass != 2) { nextPixels = mip0; nextMask = validMask; }
        }
    }
    mips.push_back(std::move(mip0));

    u32 prevW = base.width;
    u32 prevH = base.height;
    for (u32 m = 1; m < numMips; ++m) {
        const u32 curW = std::max(1u, prevW >> 1);
        const u32 curH = std::max(1u, prevH >> 1);
        const auto& src = mips.back();
        std::vector<u8> dst(static_cast<size_t>(curW) * curH * 4u);

        const auto downsample = [&](u32 first, u32 last) {
          for (u32 y = first; y < last; ++y) {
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

                const u32 a00 = src[i00 + 3u];
                const u32 a10 = src[i10 + 3u];
                const u32 a01 = src[i01 + 3u];
                const u32 a11 = src[i11 + 3u];
                const u32 aSum = a00 + a10 + a01 + a11;
                dst[di + 3u] = static_cast<u8>((aSum + 2u) >> 2);

                if (aSum > 0u && aSum < 4u * 255u) {
                    // Alpha-weighted RGB downsampling prevents transparent (0,0,0,0) pixels
                    // from darkening cutout foliage across mip levels!
                    for (u32 c = 0; c < 3u; ++c) {
                        const u32 wSum = static_cast<u32>(src[i00 + c]) * a00 +
                                         static_cast<u32>(src[i10 + c]) * a10 +
                                         static_cast<u32>(src[i01 + c]) * a01 +
                                         static_cast<u32>(src[i11 + c]) * a11;
                        dst[di + c] = static_cast<u8>((wSum + (aSum >> 1)) / aSum);
                    }
                } else {
                    for (u32 c = 0; c < 3u; ++c) {
                        const u32 sum = static_cast<u32>(src[i00 + c]) +
                                        static_cast<u32>(src[i10 + c]) +
                                        static_cast<u32>(src[i01 + c]) +
                                        static_cast<u32>(src[i11 + c]) + 2u;
                        dst[di + c] = static_cast<u8>(sum >> 2);
                    }
                }
            }
          }
        };
        const u32 grain = std::max(1u, 16384u / curW);
        if (jobs && curH > grain) jobs->parallelFor(curH, grain, downsample);
        else downsample(0, curH);
        mips.push_back(std::move(dst));
        prevW = curW;
        prevH = curH;
    }
    return mips;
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

MaterialSystem::NormalMapPreset MaterialSystem::lookupNormalMapPreset(std::string_view pathHint) {
    return frame::normal_map::lookupPreset(pathHint);
}

bool MaterialSystem::generateDerivedNormalMapRgba8(const DecodedImageRgba8& colorImg,
                                                   DecodedImageRgba8& outNormal,
                                                   f32 strength,
                                                   std::string_view pathHint) {
    outNormal = DecodedImageRgba8{};
    if (!frame::normal_map::generateDerivedNormalMapRgba8(
            colorImg.pixels, colorImg.width, colorImg.height, outNormal.pixels, strength, pathHint)) {
        return false;
    }
    outNormal.width = colorImg.width;
    outNormal.height = colorImg.height;
    return true;
}

bool MaterialSystem::decodeRadianceHdrBytes(std::span<const u8> bytes,
                                            u32& outW,
                                            u32& outH,
                                            std::vector<f32>& outRgba32f,
                                            u32 limit) {
    outW = outH = 0;
    outRgba32f.clear();
    const auto image = io::inspectRadiance(bytes);
    if (!image) return false;

    const u32 w = std::min(image->width, limit), h = std::min(image->height, limit);
    const u64 pixels = u64(w) * h;
    if (!pixels || pixels > outRgba32f.max_size() / 4 || pixels > ExpansionBudget::available() / (4 * sizeof(f32))) return false;
    outRgba32f.resize(static_cast<size_t>(pixels) * 4);
    if (!io::decodeRadiance(*image, outRgba32f, w, h, std::numeric_limits<f32>::max())) {
        outRgba32f.clear();
        return false;
    }
    outW = w;
    outH = h;
    return true;
}

bool MaterialSystem::readFileBytes(const std::filesystem::path& path, std::vector<u8>& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) return false;
    const auto sz = f.tellg();
    if (sz <= 0 || static_cast<u64>(sz) > std::min<u64>(out.max_size(), ExpansionBudget::available(SIZE_MAX))) return false;
    out.resize(static_cast<size_t>(sz));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(out.data()), sz);
    return static_cast<bool>(f);
}

bool MaterialSystem::decodeTexture(const TextureAssetRecord& asset, const std::filesystem::path& base,
                                   DecodedImageRgba8& out) const {
    if (!asset.encodedBytes.empty()) return decodeImageBytes(asset.encodedBytes, out);
    std::vector<u8> bytes;
    return !asset.path.empty() && readFileBytes(resolveTextureAssetPath(asset.path, base, fallbackAssetDir_), bytes)
        && decodeImageBytes(bytes, out);
}

bool MaterialSystem::decodeImageBytes(std::span<const u8> encodedBytes, DecodedImageRgba8& outImage) {
    outImage = DecodedImageRgba8{};
    if (encodedBytes.empty()) return false;
    auto fits = [](u32 w, u32 h) {
        return w && h && w <= D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION && h <= D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION &&
               u64(w) * h * 4 <= ExpansionBudget::available(SIZE_MAX);
    };

#ifdef FRAME_HAS_LIBWEBP
    // Fast native libwebp path for RIFF/WEBP (works on all Windows machines without Microsoft Store WebP codec!)
    if (encodedBytes.size() >= 12u &&
        std::memcmp(encodedBytes.data(), "RIFF", 4) == 0 &&
        std::memcmp(encodedBytes.data() + 8, "WEBP", 4) == 0) {
        int w = 0, h = 0;
        if (!WebPGetInfo(encodedBytes.data(), encodedBytes.size(), &w, &h) || !fits(w, h)) return false;
        outImage.pixels.resize(static_cast<size_t>(w) * h * 4u);
        if (WebPDecodeRGBAInto(encodedBytes.data(), encodedBytes.size(), outImage.pixels.data(),
                               outImage.pixels.size(), w * 4)) {
            outImage.width = static_cast<u32>(w);
            outImage.height = static_cast<u32>(h);
            return true;
        }
        outImage = {};
    }
#endif

    if (encodedBytes.size() > MAXDWORD) return false;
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
        if (FAILED(frame->GetSize(&w, &h)) || !fits(w, h)) break;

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

namespace {

// The final level provides diffuse irradiance, following the studio roughness profile.
u32 envMipCount(u32 w, u32 h) { return std::min(calcMipLevels(w, h), 7u); }

bool envFitsMemory(u32 w, u32 h, u64 available) {
    // Budget the two separate peaks, converting the base then staging all half mips.
    const u64 base = u64(w) * h * 4 * sizeof(f32);
    const u64 ref = std::min(w, 64u) * std::min(h, 32u) * sizeof(Vec3f);
    u64 staging = 0, mips = 0;
    for (u32 m = envMipCount(w, h); m; --m) {
        const u64 pitch = u64(w) * 4 * sizeof(u16);
        mips += pitch * h;
        staging = alignUp(staging, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT) + alignUp(pitch, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT) * h;
        w = std::max(1u, w >> 1);
        h = std::max(1u, h >> 1);
    }
    return std::max(base + base / 2 + ref, mips + staging) <= available;
}

void buildGgxPrefilteredEnvMips(u32 baseW, u32 baseH, std::vector<f32>&& mip0,
                                std::vector<std::vector<u16>>& outMips, JobSystem* jobs) {
    const u32 numMips = envMipCount(baseW, baseH);
    outMips.resize(numMips);

    // Downsample base into a compact 64x32 reference radiance buffer for fast GGX/irradiance integration
    const u32 refW = std::min(baseW, 64u);
    const u32 refH = std::min(baseH, 32u);
    std::vector<Vec3f> refRad(static_cast<size_t>(refW) * refH);
    for (u32 y = 0; y < refH; ++y) {
        const u32 sy = std::min(baseH - 1u, (y * baseH) / refH);
        for (u32 x = 0; x < refW; ++x) {
            const u32 sx = std::min(baseW - 1u, (x * baseW) / refW);
            const size_t idx = (static_cast<size_t>(sy) * baseW + sx) * 4u;
            refRad[static_cast<size_t>(y) * refW + x] = {mip0[idx], mip0[idx + 1], mip0[idx + 2]};
        }
    }

    // Only the compact reference remains live during filtering.
    auto& base = outMips.front();
    base.resize(mip0.size());
    for (size_t i = 0; i < mip0.size(); ++i) base[i] = floatToHalf(mip0[i]);
    std::vector<f32>().swap(mip0);

    auto sampleRef = [&](Vec3f d) -> Vec3f {
        const f32 phi = std::atan2(d.z, d.x);
        const f32 u = phi * (0.5f / 3.14159265f) + 0.5f;
        const f32 v = std::acos(std::clamp(d.y, -1.0f, 1.0f)) * (1.0f / 3.14159265f);
        const f32 fx = (u - std::floor(u)) * static_cast<f32>(refW);
        const f32 fy = std::clamp(v, 0.0f, 0.9999f) * static_cast<f32>(refH - 1u);
        const u32 x0 = static_cast<u32>(fx) % refW;
        const u32 x1 = (x0 + 1u) % refW;
        const u32 y0 = static_cast<u32>(fy);
        const u32 y1 = std::min(y0 + 1u, refH - 1u);
        const f32 tx = fx - std::floor(fx);
        const f32 ty = fy - std::floor(fy);
        const Vec3f c00 = refRad[static_cast<size_t>(y0) * refW + x0];
        const Vec3f c10 = refRad[static_cast<size_t>(y0) * refW + x1];
        const Vec3f c01 = refRad[static_cast<size_t>(y1) * refW + x0];
        const Vec3f c11 = refRad[static_cast<size_t>(y1) * refW + x1];
        const Vec3f a = c00 * (1.0f - tx) + c10 * tx;
        const Vec3f b = c01 * (1.0f - tx) + c11 * tx;
        return a * (1.0f - ty) + b * ty;
    };

    auto radicalInverseVdC = [](u32 bits) -> f32 {
        bits = (bits << 16u) | (bits >> 16u);
        bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
        bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
        bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
        bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
        return static_cast<f32>(bits) * 2.3283064365386963e-10f;
    };

    u32 curW = baseW, curH = baseH;
    for (u32 m = 1u; m < numMips; ++m) {
        curW = std::max(1u, curW >> 1u);
        curH = std::max(1u, curH >> 1u);
        auto& dst = outMips[m];
        dst.resize(static_cast<size_t>(curW) * curH * 4u);

        const bool isIrradiance = (m + 1u == numMips);
        const f32 roughness = isIrradiance
                                  ? 1.0f
                                  : std::clamp(static_cast<f32>(m) / static_cast<f32>(std::max(1u, numMips - 2u)), 0.05f, 0.98f);
        const f32 a = roughness * roughness;
        const f32 a2 = a * a;
        const u32 sampleCount = isIrradiance ? 48u : (m <= 2u ? 24u : 32u);

        // Each pixel of this mip uses the same local sample directions.
        std::array<Vec3f, 48> directions;
        for (u32 s = 0; s < sampleCount; ++s) {
            const f32 xi1 = static_cast<f32>(s) / static_cast<f32>(sampleCount);
            const f32 xi2 = radicalInverseVdC(s);
            const f32 hPhi = 2.0f * 3.14159265f * xi1;
            const f32 z = isIrradiance ? std::sqrt(std::max(0.0f, 1.0f - xi2))
                : std::sqrt((1.0f - xi2) / std::max(1.0f + (a2 - 1.0f) * xi2, 1e-6f));
            const f32 r = isIrradiance ? std::sqrt(xi2) : std::sqrt(std::max(0.0f, 1.0f - z * z));
            directions[s] = {r * std::cos(hPhi), r * std::sin(hPhi), z};
        }
        auto filter = [&](u32 first, u32 last) {
          for (u32 y = first; y < last; ++y) {
            const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(curH);
            const f32 theta = v * 3.14159265f;
            const f32 sinT = std::sin(theta);
            const f32 cosT = std::cos(theta);
            for (u32 x = 0; x < curW; ++x) {
                const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(curW);
                const f32 phi = (u - 0.5f) * (2.0f * 3.14159265f);
                const Vec3f N{sinT * std::cos(phi), cosT, sinT * std::sin(phi)};
                const Vec3f up = (std::abs(N.y) < 0.999f) ? Vec3f{0.0f, 1.0f, 0.0f} : Vec3f{1.0f, 0.0f, 0.0f};
                const Vec3f T  = normalize(cross(up, N));
                const Vec3f B  = cross(N, T);

                Vec3f acc{0.0f, 0.0f, 0.0f};
                f32 wSum = 0.0f;
                for (u32 s = 0; s < sampleCount; ++s) {
                    const Vec3f d = directions[s];
                    const Vec3f H = normalize(T * d.x + B * d.y + N * d.z);
                    if (isIrradiance) {
                        acc = acc + sampleRef(H);
                        wSum += 1.0f;
                    } else {
                        const Vec3f L = normalize(H * (2.0f * dot(N, H)) - N);
                        const f32 NoL = dot(N, L);
                        if (NoL > 0.0f) {
                            acc = acc + sampleRef(L) * NoL;
                            wSum += NoL;
                        }
                    }
                }
                const Vec3f res = (wSum > 1e-6f) ? (acc * (1.0f / wSum)) : sampleRef(N);
                const size_t o = (static_cast<size_t>(y) * curW + x) * 4u;
                dst[o + 0] = floatToHalf(res.x);
                dst[o + 1] = floatToHalf(res.y);
                dst[o + 2] = floatToHalf(res.z);
                dst[o + 3] = floatToHalf(1.f);
            }
          }
        };
        const u32 grain = std::max(1u, 512u / curW);
        if (jobs && curH > grain) jobs->parallelFor(curH, grain, filter);
        else filter(0, curH);
    }
}

void uploadPrefilteredEnvTexture(gpu::Dx12Context& ctx,
                                 u32 w,
                                 u32 h,
                                 std::vector<f32>&& mip0,
                                 gpu::GpuTexture& dstTex,
                                 const wchar_t* debugName,
                                 JobSystem* jobs) {
    std::vector<std::vector<u16>> halfMips;
    buildGgxPrefilteredEnvMips(w, h, std::move(mip0), halfMips, jobs);
    const u32 numMips = static_cast<u32>(halfMips.size());
    std::vector<std::span<const u8>> mipSpans;
    mipSpans.reserve(numMips);
    for (const auto& mip : halfMips)
        mipSpans.emplace_back(reinterpret_cast<const u8*>(mip.data()), mip.size() * sizeof(u16));

    if (dstTex.valid()) ctx.destroyTexture(dstTex);
    dstTex = ctx.createTexture2D(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_NONE, numMips, nullptr, debugName);
    ctx.uploadTexture2DMipsSync(dstTex, mipSpans);

    dstTex.srvIndex = ctx.bindlessHeap().allocate();
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format                    = DXGI_FORMAT_R16G16B16A16_FLOAT;
    srv.ViewDimension             = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping   = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MostDetailedMip = 0;
    srv.Texture2D.MipLevels       = numMips;
    ctx.device()->CreateShaderResourceView(dstTex.resource.Get(), &srv, ctx.bindlessHeap().cpu(dstTex.srvIndex));
}

} // namespace

bool MaterialSystem::init(gpu::Dx12Context& ctx, JobSystem* jobs) {
    jobs_ = jobs;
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
    for (auto& [uid, texture] : texturesByGuid_) releaseAsset(texture);
    texturesByGuid_.clear();
    // Reopening a document can reuse an image ID with different bytes.
    if (envTex_.valid()) ctx_->destroyTexture(envTex_);
    envImagePath_.clear();
    setEnvironmentMode(0u);
    syncedRevision_ = 0;
}

void MaterialSystem::shutdown() {
    if (!ctx_) return;
    clearTextures();
    for (auto& [k, tex] : standaloneTexturesByPath_) {
        ctx_->destroyTexture(tex);
    }
    standaloneTexturesByPath_.clear();
    ctx_->destroyBuffer(materialsBuf_);
    matKindFlags_.clear();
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
    if (envMode_ == 2u) return envTex_.valid() && envTex_.srvIndex != kInvalidU32 ? envTex_.srvIndex : 0xFFFFFFFEu;
    return kInvalidU32; // Default procedural Frame studio dome (DXR analytic backdrop)
}

bool MaterialSystem::loadEnvironmentImageFromMemory(std::span<const u8> encodedBytes, const std::filesystem::path& cacheKey) {
    if (!ctx_ || encodedBytes.empty()) return false;

    u32 w = 0, h = 0;
    std::vector<f32> rgba32f;
    const auto available = ExpansionBudget::available();
    if (!decodeRadianceHdrBytes(encodedBytes, w, h, rgba32f, D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION)) {
        DecodedImageRgba8 img{};
        if (!decodeImageBytes(encodedBytes, img) || img.width == 0 || img.height == 0) return false;
        w = img.width;
        h = img.height;
        if (u64(w) * h * 4 * sizeof(f32) > ExpansionBudget::available()) return false;
        rgba32f.resize(static_cast<size_t>(w) * h * 4u);
        for (size_t i = 0; i < static_cast<size_t>(w) * h; ++i) {
            rgba32f[i * 4 + 0] = srgbTextureToLinear(static_cast<f32>(img.pixels[i * 4 + 0]) / 255.0f);
            rgba32f[i * 4 + 1] = srgbTextureToLinear(static_cast<f32>(img.pixels[i * 4 + 1]) / 255.0f);
            rgba32f[i * 4 + 2] = srgbTextureToLinear(static_cast<f32>(img.pixels[i * 4 + 2]) / 255.0f);
            rgba32f[i * 4 + 3] = 1.0f;
        }
    }

    if (!envFitsMemory(w, h, available)) return false;
    ctx_->waitIdle();
    uploadPrefilteredEnvTexture(*ctx_, w, h, std::move(rgba32f), envTex_, L"EnvironmentHdriGgx", jobs_);

    envImagePath_ = cacheKey;
    envMode_      = 2u;
    ++envRevision_;
    return true;
}

bool MaterialSystem::loadEnvironmentImage(const std::filesystem::path& path) {
    if (!ctx_ || path.empty()) return false;
    std::vector<u8> diskBytes;
    if (!readFileBytes(path, diskBytes) || diskBytes.empty()) return false;
    return loadEnvironmentImageFromMemory(diskBytes, path);
}

void MaterialSystem::releaseAsset(Texture& texture) {
    if (texture.color.valid()) ctx_->destroyTexture(texture.color);
    if (texture.normal.valid()) ctx_->destroyTexture(texture.normal);
    texture = {};
}

gpu::GpuTexture MaterialSystem::uploadImage(DecodedImageRgba8& image, const wchar_t* label, Texture* source) {
    auto mips = generateMipChainRgba8(image, jobs_, source ? &source->alpha : nullptr, source ? &source->hasAlpha : nullptr);
    if (mips.empty()) return {};
    const u32 levels = static_cast<u32>(mips.size());
    auto tex = ctx_->createTexture2D(image.width, image.height, DXGI_FORMAT_R8G8B8A8_UNORM,
                                     D3D12_RESOURCE_FLAG_NONE, levels, nullptr, label);
    std::vector<std::span<const u8>> spans(mips.begin(), mips.end());
    ctx_->uploadTexture2DMipsSync(tex, spans);
    tex.srvIndex = ctx_->bindlessHeap().allocate();
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels = levels;
    ctx_->device()->CreateShaderResourceView(tex.resource.Get(), &srv, ctx_->bindlessHeap().cpu(tex.srvIndex));
    return tex;
}

MaterialSystem::Texture* MaterialSystem::ensureTextureUploaded(const TextureAssetRecord& asset,
        const std::filesystem::path& base, bool derive) {
    const u64 hash = computeAssetContentHash(asset, base, fallbackAssetDir_);
    const u32 recipe = normal_map::presetIndexFromPath(asset.path);
    auto it = texturesByGuid_.find(asset.uid);
    if (it != texturesByGuid_.end()) {
        auto& live = it->second;
        if (live.hash != hash) {
            ctx_->waitIdle();
            releaseAsset(live);
            texturesByGuid_.erase(it);
        } else if (!derive || (live.normal.valid() && live.recipe == recipe)) return &live;
    }

    DecodedImageRgba8 decoded;
    if (!decodeTexture(asset, base, decoded)) return nullptr;

    auto& live = texturesByGuid_[asset.uid];
    live.hash = hash;
    // Sample original pixels before mip preparation takes ownership of them.
    if (derive) {
        DecodedImageRgba8 map{decoded.width, decoded.height, {}};
        if (live.normal.valid()) {
            ctx_->waitIdle();
            ctx_->destroyTexture(live.normal);
        }
        if (normal_map::generateDerivedNormalMapRgba8(decoded.pixels, decoded.width, decoded.height,
                                                     map.pixels, 3.0f, asset.path, jobs_)) {
            live.normal = uploadImage(map, L"DerivedNormalMap");
            live.recipe = recipe;
        }
    }
    if (!live.color.valid()) live.color = uploadImage(decoded, L"MaterialTexture", &live);
    return &live;
}

u32 MaterialSystem::textureSrvForAsset(const SceneStore& scene, u32 assetIdx) const {
    const auto& assets = scene.textureAssets();
    if (assetIdx >= assets.size()) return kInvalidU32;
    auto it = texturesByGuid_.find(assets[assetIdx].uid);
    return it != texturesByGuid_.end() ? it->second.color.srvIndex : kInvalidU32;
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
    std::vector<u8> bytes;
    DecodedImageRgba8 decoded{};
    gpu::GpuTexture tex{};
    if (readFileBytes(path, bytes) && decodeImageBytes(bytes, decoded))
        tex = uploadImage(decoded, L"LibraryTexture");
    return standaloneTexturesByPath_.emplace(key, std::move(tex)).first->second.srvIndex;
}

void MaterialSystem::syncFromScene(const SceneStore& scene, const std::filesystem::path& assetBaseDir) {
    if (!ctx_) return;
    const u64 rev = scene.materialRevision();
    if (rev == syncedRevision_) return;

    const auto& assets = scene.textureAssets();
    // Release the color and any derived map together when an asset disappears.
    std::unordered_set<Guid128, Guid128Hash> liveUids;
    for (const auto& a : assets) liveUids.insert(a.uid);
    bool idle = false;
    for (auto it = texturesByGuid_.begin(); it != texturesByGuid_.end();) {
        if (liveUids.contains(it->first)) { ++it; continue; }
        if (!idle) { ctx_->waitIdle(); idle = true; }
        releaseAsset(it->second);
        it = texturesByGuid_.erase(it);
    }
    const auto& mats = scene.materials();
    std::vector<u8> derive(assets.size());
    for (const auto& m : mats) {
        const u32 color = m.mapAssets[kMapColor];
        if (color < assets.size() && m.mapAssets[kMapNormal] >= assets.size() &&
            m.needsRelief()) derive[color] = 1;
    }
    std::vector<Texture*> images(assets.size());
    for (size_t i = 0; i < assets.size(); ++i)
        images[i] = ensureTextureUploaded(assets[i], assetBaseDir, derive[i] != 0);
    const auto srvOf = [&](u32 i) {
        return i < images.size() && images[i] ? images[i]->color.srvIndex : kInvalidU32;
    };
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
    matKindFlags_.assign(materialCount_, 0u);
    for (u32 i = 0; i < materialCount_; ++i) {
        const MaterialRecord& m = mats[i];
        GpuMaterial gm = GpuMaterial::from(m);

        bool anyMap = false;
        for (u32 s = 0; s < 4; ++s) {
            const u32 a0 = m.mapAssets[s];
            const u32 a1 = m.mapAssets[s + 4];
            gm.mapSrv0[s] = srvOf(a0);
            gm.mapSrv1[s] = srvOf(a1);
            if (gm.mapSrv0[s] != kInvalidU32 || gm.mapSrv1[s] != kInvalidU32) anyMap = true;
        }
        // Reuse a derived OpenGL normal map when no explicit normal map is connected.
        if (gm.mapSrv1[2] == kInvalidU32 && m.mapAssets[kMapColor] < assets.size() &&
            m.needsRelief()) {
            const auto index = m.mapAssets[kMapColor];
            if (!derive[index]) {
                // An explicit normal image was present but could not be decoded.
                images[index] = ensureTextureUploaded(assets[index], assetBaseDir, true);
                derive[index] = 1;
            }
            const u32 dSrv = images[index] ? images[index]->normal.srvIndex : kInvalidU32;
            if (dSrv != kInvalidU32) {
                gm.mapSrv1[2] = dSrv;
                gm.alphaNormalParams.w = 1.0f;
                anyMap = true;
            }
        }
        // Auto alphaMode (0): auto-link RGBA color texture alpha when present and no separate opacity map overrides it!
        u32 effAlphaMode = m.alphaMode;
        if (effAlphaMode == 0u && gm.mapSrv0[0] != kInvalidU32 && gm.mapSrv0[1] == kInvalidU32 && m.mapAssets[kMapColor] < assets.size()) {
            const Texture* image = images[m.mapAssets[kMapColor]];
            if (image && image->alpha) effAlphaMode = image->alpha + 1u;
        }
        gm.alphaNormalParams.x = static_cast<f32>(effAlphaMode);
        const bool isCutout = (effAlphaMode == 2u) && (gm.mapSrv0[0] != kInvalidU32 || gm.mapSrv0[1] != kInvalidU32);
        const bool hasTexBlend = (effAlphaMode != 1u) && (effAlphaMode == 3u || gm.mapSrv0[1] != kInvalidU32);
        const bool isTrans  = !isCutout && (m.opac > 0.1 || hasTexBlend);
        if (isTrans)  matKindFlags_[i] |= 1u;
        if (isCutout) matKindFlags_[i] |= 2u;
        gm.flags[0]    = (anyMap ? 1u : 0u) | (isTrans ? 2u : 0u) | (isCutout ? 4u : 0u);
        packed[i] = gm;
    }

    ctx_->uploadBufferDataSync(materialsBuf_, 0, packed.data(), packed.size() * sizeof(GpuMaterial));
    syncedRevision_ = rev;
}

} // namespace frame::render
