#include "render/material_system.hpp"
#include "core/utf8_path.hpp"

#include <objbase.h>
#include <wincodec.h>
#ifdef FRAME_HAS_LIBWEBP
#include <webp/decode.h>
#endif

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <unordered_set>

namespace frame::render {

namespace {

u32 normalMapPresetIndex(std::string_view pathHint) {
    // Match the first /tex-<digits> segment, exactly as FrameNormalMaps.settings.
    // A longer digit run or an unknown first match must not select a later recipe.
    size_t pos = 0;
    while ((pos = pathHint.find("tex-", pos)) != std::string_view::npos) {
        const size_t first = pos + 4;
        if ((pos == 0 || pathHint[pos - 1] == '/') && first < pathHint.size() &&
            pathHint[first] >= '0' && pathHint[first] <= '9') {
            size_t end = first + 1;
            while (end < pathHint.size() && pathHint[end] >= '0' && pathHint[end] <= '9') ++end;
            if (end - first != 2) return 0;
            const u32 index = static_cast<u32>((pathHint[first] - '0') * 10 + pathHint[first + 1] - '0');
            return index >= 1u && index <= 32u ? index : 0u;
        }
        pos = first;
    }
    return 0;
}

// Match the rgba16float intermediates of the Web normal-map compute passes.
// The inputs are finite and bounded (heights <= 1, distance seeds <= 60032).
f32 normalMapHalf(f32 value) {
    const u32 bits = std::bit_cast<u32>(value);
    const u32 sign = bits & 0x80000000u;
    const u32 magnitude = bits & 0x7fffffffu;
    if (magnitude < 0x38800000u) {
        if (magnitude <= 0x33000000u) return std::bit_cast<f32>(sign);
        const u32 shift = 126u - (magnitude >> 23u);
        const u32 mantissa = (magnitude & 0x7fffffu) | 0x800000u;
        const u32 rounded = (mantissa + ((1u << (shift - 1u)) - 1u) + ((mantissa >> shift) & 1u)) >> shift;
        const f32 result = static_cast<f32>(rounded) * (1.0f / 16777216.0f);
        return sign ? -result : result;
    }
    const u32 rounded = (magnitude + 0xfffu + ((magnitude >> 13u) & 1u)) & 0xffffe000u;
    return std::bit_cast<f32>(sign | rounded);
}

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

std::vector<std::vector<u8>> generateMipChainRgba8(const DecodedImageRgba8& base) {
    std::vector<std::vector<u8>> mips;
    if (base.width == 0 || base.height == 0 || base.pixels.size() < static_cast<size_t>(base.width) * base.height * 4u) {
        return mips;
    }
    const u32 numMips = calcMipLevels(base.width, base.height);
    mips.reserve(numMips);

    // Dilate RGB into fully transparent (a == 0) neighbor pixels on mip 0 (leaving alpha strictly 0)
    // so linear texture filtering at cutout foliage/decal borders never bleeds black (0,0,0) fringes.
    std::vector<u8> mip0 = base.pixels;
    bool hasZeroAlpha = false;
    bool hasOpaqueAlpha = false;
    const size_t pxCount = static_cast<size_t>(base.width) * base.height;
    for (size_t i = 0; i < pxCount; ++i) {
        const u8 a = mip0[i * 4u + 3u];
        if (a == 0u) hasZeroAlpha = true;
        else hasOpaqueAlpha = true;
        if (hasZeroAlpha && hasOpaqueAlpha) break;
    }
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
            nextPixels = mip0;
            nextMask   = validMask;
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

                const u32 a00 = src[i00 + 3u];
                const u32 a10 = src[i10 + 3u];
                const u32 a01 = src[i01 + 3u];
                const u32 a11 = src[i11 + 3u];
                const u32 aSum = a00 + a10 + a01 + a11;
                dst[di + 3u] = static_cast<u8>((aSum + 2u) >> 2);

                if (aSum > 0u) {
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

MaterialSystem::NormalMapPreset MaterialSystem::lookupNormalMapPreset(std::string_view pathHint) {
    // Exact 32 built-in texture normal map recipes synchronized with index.html FrameNormalMaps!
    NormalMapPreset p{};
    const u32 idx = normalMapPresetIndex(pathHint);
    switch (idx) {
    case 1:  p.strength = 2.1f; p.bands[0] = 0.65f; p.bands[1] = 1.0f;  p.bands[2] = 0.15f; break;
    case 2:  p.strength = 0.65f;p.bands[0] = 1.0f;  p.bands[1] = 0.35f; p.bands[2] = 0.0f;  break;
    case 3:  p.strength = 4.5f; p.bands[0] = 0.25f; p.bands[1] = 1.1f;  p.bands[2] = 0.65f; p.mode = 2u; p.feature[0] = 0.065f; p.feature[1] = 0.604f; p.feature[2] = 6.0f; p.feature[3] = 0.0f; break;
    case 4:  p.strength = 2.5f; p.bands[0] = 0.5f;  p.bands[1] = 1.0f;  p.bands[2] = 0.35f; break;
    case 5:  p.strength = 2.1f; p.bands[0] = 0.8f;  p.bands[1] = 0.8f;  p.bands[2] = 0.15f; break;
    case 6:  p.strength = 1.3f; p.bands[0] = 0.7f;  p.bands[1] = 0.5f;  p.bands[2] = 0.0f;  break;
    case 7:  p.strength = 0.6f; p.bands[0] = 0.7f;  p.bands[1] = 0.5f;  p.bands[2] = 0.0f;  break;
    case 8:  p.strength = 1.1f; p.bands[0] = 0.7f;  p.bands[1] = 0.8f;  p.bands[2] = 0.08f; break;
    case 9:  p.strength = 1.6f; p.bands[0] = 0.5f;  p.bands[1] = 0.8f;  p.bands[2] = 0.1f;  break;
    case 10: p.strength = 1.2f; p.bands[0] = 0.65f; p.bands[1] = 0.7f;  p.bands[2] = 0.05f; break;
    case 11: p.strength = 1.0f; p.bands[0] = 0.65f; p.bands[1] = 0.7f;  p.bands[2] = 0.05f; break;
    case 12: p.strength = 1.1f; p.bands[0] = 0.6f;  p.bands[1] = 0.7f;  p.bands[2] = 0.1f;  break;
    case 13: p.strength = 1.1f; p.bands[0] = 0.8f;  p.bands[1] = 0.5f;  p.bands[2] = 0.0f;  break;
    case 14: p.strength = 1.6f; p.bands[0] = 0.7f;  p.bands[1] = 0.7f;  p.bands[2] = 0.1f;  break;
    case 15: p.strength = 1.1f; p.bands[0] = 0.6f;  p.bands[1] = 0.65f; p.bands[2] = 0.08f; break;
    case 16: p.strength = 1.5f; p.bands[0] = 0.65f; p.bands[1] = 0.8f;  p.bands[2] = 0.1f;  break;
    case 17: p.strength = 2.0f; p.bands[0] = 0.75f; p.bands[1] = 0.7f;  p.bands[2] = 0.05f; break;
    case 18: p.strength = 2.1f; p.bands[0] = 0.6f;  p.bands[1] = 0.8f;  p.bands[2] = 0.12f; p.gamma = 0.8f; break;
    case 19: p.strength = 4.5f; p.bands[0] = 0.08f; p.bands[1] = 0.6f;  p.bands[2] = 4.5f;  break;
    case 20: p.strength = 2.0f; p.bands[0] = 0.6f;  p.bands[1] = 0.8f;  p.bands[2] = 0.15f; break;
    case 21: p.strength = 3.0f; p.bands[0] = 0.4f;  p.bands[1] = 1.1f;  p.bands[2] = 0.4f;  break;
    case 22: p.strength = 6.0f; p.bands[0] = 0.0f;  p.bands[1] = 1.1f;  p.bands[2] = 1.0f;  p.mode = 3u; p.feature[0] = 0.2f; p.feature[1] = 0.0f; p.feature[2] = 10.0f; p.feature[3] = 0.05f; break;
    case 23: p.strength = 2.6f; p.bands[0] = 0.6f;  p.bands[1] = 0.9f;  p.bands[2] = 0.15f; break;
    case 24: p.strength = 2.2f; p.bands[0] = 0.5f;  p.bands[1] = 0.9f;  p.bands[2] = 0.2f;  break;
    case 25: p.strength = 2.0f; p.bands[0] = 0.5f;  p.bands[1] = 1.0f;  p.bands[2] = 0.2f;  p.hasRange = true; p.rangeMin = 0.63f; p.rangeMax = 0.76f; break;
    case 26: p.strength = 3.4f; p.bands[0] = 0.45f; p.bands[1] = 1.0f;  p.bands[2] = 0.25f; p.mode = 1u; p.hasRange = true; p.rangeMin = 0.07f; p.rangeMax = 0.23f; break;
    case 27: p.strength = 2.6f; p.bands[0] = 0.4f;  p.bands[1] = 1.0f;  p.bands[2] = 0.15f; p.hasRange = true; p.rangeMin = 0.55f; p.rangeMax = 0.72f; break;
    case 28: p.strength = 1.5f; p.bands[0] = 0.5f;  p.bands[1] = 0.8f;  p.bands[2] = 0.15f; break;
    case 29: p.strength = 2.8f; p.bands[0] = 0.5f;  p.bands[1] = 1.0f;  p.bands[2] = 0.25f; break;
    case 30: p.strength = 0.3f; p.bands[0] = 0.5f;  p.bands[1] = 0.3f;  p.bands[2] = 0.0f;  break;
    case 31: p.strength = 1.8f; p.bands[0] = 0.6f;  p.bands[1] = 0.85f; p.bands[2] = 0.12f; p.gamma = 0.65f; break;
    case 32: p.strength = 2.7f; p.bands[0] = 0.5f;  p.bands[1] = 1.0f;  p.bands[2] = 0.2f;  break;
    default: break;
    }
    return p;
}

bool MaterialSystem::generateDerivedNormalMapRgba8(const DecodedImageRgba8& colorImg,
                                                   DecodedImageRgba8& outNormal,
                                                   f32 strength,
                                                   std::string_view pathHint) {
    outNormal = DecodedImageRgba8{};
    const u32 w = colorImg.width;
    const u32 h = colorImg.height;
    const u64 pixelCount = static_cast<u64>(w) * h;
    if (w == 0 || h == 0 || pixelCount > colorImg.pixels.size() / 4u || !std::isfinite(strength)) return false;
    const size_t pxCount = static_cast<size_t>(pixelCount);
    const NormalMapPreset preset = lookupNormalMapPreset(pathHint);
    constexpr f32 denoise = 0.85f; // Shared FrameNormalMaps default; none of the 32 recipes overrides it.
    const f32 scale = normalMapPresetIndex(pathHint) != 0u ? preset.strength : std::max(strength, 0.0f);
    const auto wrap = [](i64 coordinate, u32 size) -> u32 {
        const i64 period = static_cast<i64>(size);
        return static_cast<u32>((coordinate % period + period) % period);
    };
    const auto luma = [](Vec3f c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; };
    const auto channel = [&](Vec3f c) {
        return preset.mode == 1u ? std::max({c.x, c.y, c.z}) - std::min({c.x, c.y, c.z}) : luma(c);
    };
    const auto colorAt = [&](size_t i) -> Vec3f {
        return {static_cast<f32>(colorImg.pixels[i * 4u]) / 255.0f,
                static_cast<f32>(colorImg.pixels[i * 4u + 1u]) / 255.0f,
                static_cast<f32>(colorImg.pixels[i * 4u + 2u]) / 255.0f};
    };

    f32 rMin = preset.rangeMin, rMax = preset.rangeMax;
    if (!preset.hasRange) {
        // FrameNormalMaps.analyze uses a bounded 128x128 RGBA8 image. Resample in
        // premultiplied alpha so hidden RGB cannot contaminate the visible quantiles.
        constexpr u32 side = 128u;
        std::vector<f32> samples;
        samples.reserve(side * side);
        for (u32 y = 0; y < side; ++y) {
            const f64 sy = (static_cast<f64>(y) + 0.5) * h / side - 0.5;
            const i64 y0 = static_cast<i64>(std::floor(sy));
            const f32 fy = static_cast<f32>(sy - y0);
            for (u32 x = 0; x < side; ++x) {
                const f64 sx = (static_cast<f64>(x) + 0.5) * w / side - 0.5;
                const i64 x0 = static_cast<i64>(std::floor(sx));
                const f32 fx = static_cast<f32>(sx - x0);
                Vec3f rgb{};
                f32 alpha = 0.0f;
                for (u32 j = 0; j < 2; ++j) for (u32 i = 0; i < 2; ++i) {
                    const u32 cx = static_cast<u32>(std::clamp<i64>(x0 + i, 0, static_cast<i64>(w) - 1));
                    const u32 cy = static_cast<u32>(std::clamp<i64>(y0 + j, 0, static_cast<i64>(h) - 1));
                    const size_t at = static_cast<size_t>(cy) * w + cx;
                    const f32 weight = (i ? fx : 1.0f - fx) * (j ? fy : 1.0f - fy);
                    const f32 coverage = static_cast<f32>(colorImg.pixels[at * 4u + 3u]) / 255.0f;
                    rgb = rgb + colorAt(at) * (weight * coverage);
                    alpha += weight * coverage;
                }
                if (std::lround(alpha * 255.0f) == 0) continue;
                const auto unpremultiply = [alpha](f32 v) {
                    return static_cast<f32>(std::clamp(std::lround(v * 255.0f / alpha), 0l, 255l)) / 255.0f;
                };
                samples.push_back(channel({unpremultiply(rgb.x), unpremultiply(rgb.y), unpremultiply(rgb.z)}));
            }
        }
        std::sort(samples.begin(), samples.end());
        rMin = samples.empty() ? 0.0f : samples[samples.size() * 2u / 100u];
        rMax = samples.empty() ? 0.0f : samples[samples.size() * 98u / 100u];
    }
    const f32 span = std::max(rMax - rMin, 0.02f);

    struct HeightMip { u32 width, height; std::vector<Vec2f> pixels; };
    std::vector<HeightMip> pyramid;
    pyramid.reserve(6);
    pyramid.push_back({w, h, std::vector<Vec2f>(pxCount)});
    auto& prepared = pyramid.front().pixels;
    {
        std::vector<f32> values(pxCount);
        for (size_t i = 0; i < pxCount; ++i) {
            const f32 t = std::clamp((channel(colorAt(i)) - rMin) / span, 0.0f, 1.0f);
            values[i] = preset.gamma == 1.0f ? t : std::pow(t, preset.gamma);
        }
        for (u32 y = 0; y < h; ++y) for (u32 x = 0; x < w; ++x) {
            const size_t at = static_cast<size_t>(y) * w + x;
            const f32 center = values[at];
            f32 total = 0.0f, sum = 0.0f;
            for (i64 dy = -1; dy <= 1; ++dy) for (i64 dx = -1; dx <= 1; ++dx) {
                const f32 v = values[static_cast<size_t>(wrap(static_cast<i64>(y) + dy, h)) * w + wrap(static_cast<i64>(x) + dx, w)];
                const f32 spatial = static_cast<f32>((dx == 0 ? 2 : 1) * (dy == 0 ? 2 : 1));
                const f32 weight = spatial / (1.0f + 60.0f * (v - center) * (v - center));
                sum += weight * v;
                total += weight;
            }
            f32 value = center * (1.0f - denoise) + (sum / total) * denoise;
            const f32 raw = luma(colorAt(at));
            if (preset.mode == 2u) value = std::abs(raw - preset.feature[1]) > preset.feature[0] ? 1.0f : 0.0f;
            if (preset.mode == 3u) {
                const f32 t = std::clamp((raw - (preset.feature[0] - 0.025f)) / 0.05f, 0.0f, 1.0f);
                value = t * t * (3.0f - 2.0f * t);
            }
            prepared[at] = {normalMapHalf(value), normalMapHalf(raw)};
        }
    }

    if (preset.mode == 2u) {
        // Separable morphology closes lit/shadowed halves before the bevel pass.
        std::vector<Vec2f> scratch(pxCount);
        for (const int morphology : {1, -1}) for (u32 axis = 0; axis < 2; ++axis) {
            for (u32 y = 0; y < h; ++y) for (u32 x = 0; x < w; ++x) {
                f32 value = morphology > 0 ? 0.0f : 1.0f;
                for (i64 k = -3; k <= 3; ++k) {
                    const u32 cx = wrap(static_cast<i64>(x) + (axis == 0 ? k : 0), w);
                    const u32 cy = wrap(static_cast<i64>(y) + (axis == 1 ? k : 0), h);
                    const f32 v = prepared[static_cast<size_t>(cy) * w + cx].x;
                    value = morphology > 0 ? std::max(value, v) : std::min(value, v);
                }
                const size_t at = static_cast<size_t>(y) * w + x;
                scratch[at] = {value, prepared[at].y};
            }
            prepared.swap(scratch);
        }
    }
    if (preset.mode >= 2u) {
        std::vector<Vec2f> nearest(pxCount), scratch(pxCount);
        for (size_t i = 0; i < pxCount; ++i) nearest[i] = prepared[i].x < 0.5f ? Vec2f{0.0f, 0.0f} : Vec2f{60000.0f, 60000.0f};
        const auto distance = [&](u32 step) {
            for (u32 y = 0; y < h; ++y) for (u32 x = 0; x < w; ++x) {
                const size_t at = static_cast<size_t>(y) * w + x;
                Vec2f best = nearest[at];
                f32 bestSquared = best.x * best.x + best.y * best.y;
                for (i64 dy = -1; dy <= 1; ++dy) for (i64 dx = -1; dx <= 1; ++dx) {
                    const i64 ox = dx * step, oy = dy * step;
                    const Vec2f candidate = nearest[static_cast<size_t>(wrap(static_cast<i64>(y) + oy, h)) * w + wrap(static_cast<i64>(x) + ox, w)] + Vec2f{static_cast<f32>(ox), static_cast<f32>(oy)};
                    const f32 squared = candidate.x * candidate.x + candidate.y * candidate.y;
                    if (squared < bestSquared) { best = candidate; bestSquared = squared; }
                }
                scratch[at] = {normalMapHalf(best.x), normalMapHalf(best.y)};
            }
            nearest.swap(scratch);
        };
        u32 firstStep = 1u;
        while (static_cast<f32>(firstStep) < preset.feature[2]) firstStep <<= 1u;
        for (u32 step = firstStep; step != 0u; step >>= 1u) distance(step);
        distance(1u);
        for (size_t i = 0; i < pxCount; ++i) {
            const Vec2f d = nearest[i];
            const f32 distanceFromEdge = std::max(0.0f, std::sqrt(d.x * d.x + d.y * d.y) - 0.5f);
            const f32 bevel = std::sin(std::min(distanceFromEdge / preset.feature[2], 1.0f) * 1.570796327f);
            prepared[i].x = normalMapHalf(bevel * prepared[i].x);
        }
    }

    const auto bilinear = [&](const HeightMip& mip, f32 x, f32 y) -> Vec2f {
        const i64 x0 = static_cast<i64>(std::floor(x)), y0 = static_cast<i64>(std::floor(y));
        const f32 tx = x - static_cast<f32>(x0), ty = y - static_cast<f32>(y0);
        const auto at = [&](i64 px, i64 py) { return mip.pixels[static_cast<size_t>(wrap(py, mip.height)) * mip.width + wrap(px, mip.width)]; };
        const Vec2f a = at(x0, y0) * (1.0f - tx) + at(x0 + 1, y0) * tx;
        const Vec2f b = at(x0, y0 + 1) * (1.0f - tx) + at(x0 + 1, y0 + 1) * tx;
        return a * (1.0f - ty) + b * ty;
    };
    // Four bilinear taps implement the same low pass for odd and even dimensions.
    for (u32 size = std::min(w, h); size > 1u && pyramid.size() < 6u; size >>= 1u) {
        const HeightMip& source = pyramid.back();
        const u32 mw = std::max(1u, source.width >> 1u), mh = std::max(1u, source.height >> 1u);
        HeightMip mip{mw, mh, std::vector<Vec2f>(static_cast<size_t>(mw) * mh)};
        for (u32 y = 0; y < mh; ++y) for (u32 x = 0; x < mw; ++x) {
            const f32 centerX = (static_cast<f32>(x) + 0.5f) * source.width / mw - 0.5f;
            const f32 centerY = (static_cast<f32>(y) + 0.5f) * source.height / mh - 0.5f;
            Vec2f sum{};
            for (const f32 dy : {-0.75f, 0.75f}) for (const f32 dx : {-0.75f, 0.75f}) sum = sum + bilinear(source, centerX + dx, centerY + dy);
            mip.pixels[static_cast<size_t>(y) * mw + x] = {normalMapHalf(sum.x * 0.25f), normalMapHalf(sum.y * 0.25f)};
        }
        pyramid.push_back(std::move(mip));
    }
    const u32 maxLevel = static_cast<u32>(pyramid.size() - 1u);
    const auto gradient = [&](f32 u, f32 v, u32 level) -> Vec2f {
        level = std::min(level, maxLevel);
        const HeightMip& mip = pyramid[level];
        const f32 step = static_cast<f32>(1u << level);
        const f32 du = step / w, dv = step / h;
        const f32 dx = bilinear(mip, (u + du) * mip.width - 0.5f, v * mip.height - 0.5f).x - bilinear(mip, (u - du) * mip.width - 0.5f, v * mip.height - 0.5f).x;
        const f32 dy = bilinear(mip, u * mip.width - 0.5f, (v + dv) * mip.height - 0.5f).x - bilinear(mip, u * mip.width - 0.5f, (v - dv) * mip.height - 0.5f).x;
        return {dx * (0.5f / step), dy * (0.5f / step)};
    };
    outNormal.width = w;
    outNormal.height = h;
    outNormal.pixels.resize(pxCount * 4u);
    for (u32 y = 0; y < h; ++y) for (u32 x = 0; x < w; ++x) {
        const f32 u = (static_cast<f32>(x) + 0.5f) / w, v = (static_cast<f32>(y) + 0.5f) / h;
        const Vec2f g0 = gradient(u, v, 0u), g1 = gradient(u, v, 1u), g3 = gradient(u, v, 3u), g5 = gradient(u, v, 5u);
        Vec2f g = (g0 - g1) * preset.bands[0] + (g1 - g3) * preset.bands[1] + (g3 - g5) * preset.bands[2];
        if (preset.mode >= 2u && preset.feature[3] > 0.0f) {
            const auto raw = [&](i64 px, i64 py) { return pyramid.front().pixels[static_cast<size_t>(wrap(py, h)) * w + wrap(px, w)].y; };
            const Vec2f micro{(raw(static_cast<i64>(x) + 1, y) - raw(static_cast<i64>(x) - 1, y)) * 0.5f,
                              (raw(x, static_cast<i64>(y) + 1) - raw(x, static_cast<i64>(y) - 1)) * 0.5f};
            g = g + micro * preset.feature[3];
        }
        // Image +Y is down; OpenGL tangent +Y is up. Double precision here also
        // keeps a caller-supplied finite large strength from overflowing normalization.
        const f64 nx = -static_cast<f64>(g.x) * scale, ny = static_cast<f64>(g.y) * scale;
        const f64 length = std::hypot(nx, ny, 1.0);
        const Vec3f n{static_cast<f32>(nx / length), static_cast<f32>(ny / length), static_cast<f32>(1.0 / length)};
        const size_t at = (static_cast<size_t>(y) * w + x) * 4u;
        outNormal.pixels[at] = static_cast<u8>(std::clamp(std::lround((n.x * 0.5f + 0.5f) * 255.0f), 0l, 255l));
        outNormal.pixels[at + 1u] = static_cast<u8>(std::clamp(std::lround((n.y * 0.5f + 0.5f) * 255.0f), 0l, 255l));
        outNormal.pixels[at + 2u] = static_cast<u8>(std::clamp(std::lround((n.z * 0.5f + 0.5f) * 255.0f), 0l, 255l));
        outNormal.pixels[at + 3u] = 255u;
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

namespace {

void buildGgxPrefilteredEnvMips(u32 baseW, u32 baseH, std::vector<f32>&& mip0, std::vector<std::vector<f32>>& outMips) {
    const u32 numMips = std::min(calcMipLevels(baseW, baseH), 7u);
    outMips.clear();
    outMips.reserve(numMips);
    outMips.push_back(std::move(mip0));

    // Downsample base into a compact 64x32 reference radiance buffer for fast GGX/irradiance integration
    const u32 refW = std::min(baseW, 64u);
    const u32 refH = std::min(baseH, 32u);
    std::vector<Vec3f> refRad(static_cast<size_t>(refW) * refH);
    const auto& src0 = outMips[0];
    for (u32 y = 0; y < refH; ++y) {
        const u32 sy = std::min(baseH - 1u, (y * baseH) / refH);
        for (u32 x = 0; x < refW; ++x) {
            const u32 sx = std::min(baseW - 1u, (x * baseW) / refW);
            const size_t idx = (static_cast<size_t>(sy) * baseW + sx) * 4u;
            refRad[static_cast<size_t>(y) * refW + x] = {src0[idx + 0], src0[idx + 1], src0[idx + 2]};
        }
    }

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
        std::vector<f32> dst(static_cast<size_t>(curW) * curH * 4u, 0.0f);

        const bool isIrradiance = (m + 1u == numMips);
        const f32 roughness = isIrradiance
                                  ? 1.0f
                                  : std::clamp(static_cast<f32>(m) / static_cast<f32>(std::max(1u, numMips - 2u)), 0.05f, 0.98f);
        const f32 a = roughness * roughness;
        const f32 a2 = a * a;
        const u32 sampleCount = isIrradiance ? 48u : (m <= 2u ? 24u : 32u);

        for (u32 y = 0; y < curH; ++y) {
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
                    const f32 xi1 = static_cast<f32>(s) / static_cast<f32>(sampleCount);
                    const f32 xi2 = radicalInverseVdC(s);
                    const f32 hPhi = 2.0f * 3.14159265f * xi1;
                    if (isIrradiance) {
                        // Cosine-weighted hemisphere diffuse irradiance
                        const f32 r = std::sqrt(xi2);
                        const f32 hZ = std::sqrt(std::max(0.0f, 1.0f - xi2));
                        const Vec3f L = normalize(T * (r * std::cos(hPhi)) + B * (r * std::sin(hPhi)) + N * hZ);
                        acc = acc + sampleRef(L);
                        wSum += 1.0f;
                    } else {
                        // Importance-sampled GGX specular prefilter
                        const f32 cosH = std::sqrt((1.0f - xi2) / std::max(1.0f + (a2 - 1.0f) * xi2, 1e-6f));
                        const f32 sinH = std::sqrt(std::max(0.0f, 1.0f - cosH * cosH));
                        const Vec3f H = normalize(T * (sinH * std::cos(hPhi)) + B * (sinH * std::sin(hPhi)) + N * cosH);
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
                dst[o + 0] = res.x;
                dst[o + 1] = res.y;
                dst[o + 2] = res.z;
                dst[o + 3] = 1.0f;
            }
        }
        outMips.push_back(std::move(dst));
    }
}

void uploadPrefilteredEnvTexture(gpu::Dx12Context& ctx,
                                 u32 w,
                                 u32 h,
                                 std::vector<f32>&& mip0,
                                 gpu::GpuTexture& dstTex,
                                 const wchar_t* debugName) {
    std::vector<std::vector<f32>> fMips;
    buildGgxPrefilteredEnvMips(w, h, std::move(mip0), fMips);
    const u32 numMips = static_cast<u32>(fMips.size());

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

    // The Web procedural dome and its four fill panels, prefiltered for VisBuf IBL.
    // Keep an ambient-only variant: authored lights suppress the default panels.
    constexpr u32 kStudioW = 256u, kStudioH = 128u;
    std::vector<f32> studioMip0(static_cast<size_t>(kStudioW) * kStudioH * 4u, 0.0f);
    std::vector<f32> ambientMip0(studioMip0.size());
    const Vec3f directions[] = {
        normalize(Vec3f{-1.0f, 0.85f, 0.2f}), normalize(Vec3f{0.75f, 0.65f, -0.45f}),
        normalize(Vec3f{0.2f, 0.72f, 0.95f}), normalize(Vec3f{-0.4f, 0.35f, -0.85f})
    };
    const Vec3f colors[] = {{1.05f, 1.01f, 0.95f}, {0.92f, 0.97f, 1.06f}, {1.0f, 1.0f, 1.03f}, {0.96f, 0.98f, 1.02f}};
    const f32 sharpness[] = {32.0f, 14.0f, 18.0f, 10.0f};
    const f32 energy[] = {0.95f, 0.55f, 0.62f, 0.32f};
    for (u32 y = 0; y < kStudioH; ++y) {
        const f32 theta = (static_cast<f32>(y) + 0.5f) * kPiF / kStudioH;
        const f32 sinT = std::sin(theta), cosT = std::cos(theta);
        for (u32 x = 0; x < kStudioW; ++x) {
            const f32 phi = ((static_cast<f32>(x) + 0.5f) / kStudioW - 0.5f) * (2.0f * kPiF);
            const Vec3f d{sinT * std::cos(phi), cosT, sinT * std::sin(phi)};
            const f32 t = std::pow(std::abs(d.y), d.y >= 0.0f ? 0.6f : 0.55f);
            Vec3f rad = d.y >= 0.0f
                ? Vec3f{0.30f, 0.31f, 0.32f} * (1.0f - t) + Vec3f{0.22f, 0.27f, 0.35f} * t
                : Vec3f{0.24f, 0.24f, 0.25f} * (1.0f - t) + Vec3f{0.055f, 0.058f, 0.064f} * t;
            const size_t at = (static_cast<size_t>(y) * kStudioW + x) * 4u;
            ambientMip0[at] = rad.x; ambientMip0[at + 1u] = rad.y; ambientMip0[at + 2u] = rad.z; ambientMip0[at + 3u] = 1.0f;
            for (u32 panel = 0; panel < 4u; ++panel) {
                const f32 cosine = dot(d, directions[panel]);
                if (cosine > 0.0f) {
                    const f32 q = std::max(0.0f, sharpness[panel] * (1.0f - cosine));
                    rad = rad + colors[panel] * (std::exp(-q * q * 0.45f) * energy[panel]);
                }
            }
            studioMip0[at] = rad.x; studioMip0[at + 1u] = rad.y; studioMip0[at + 2u] = rad.z; studioMip0[at + 3u] = 1.0f;
        }
    }
    uploadPrefilteredEnvTexture(*ctx_, kStudioW, kStudioH, std::move(studioMip0), studioEnvTex_, L"StudioPrefilteredHdri");
    uploadPrefilteredEnvTexture(*ctx_, kStudioW, kStudioH, std::move(ambientMip0), studioAmbientEnvTex_, L"StudioAmbientPrefilteredHdri");
    studioHasUserLights_ = false;
    studioLightRevision_ = studioVisibilityRevision_ = studioStructureRevision_ = 0;
    return true;
}

void MaterialSystem::clearTextures() {
    if (!ctx_) return;
    ctx_->waitIdle();
    for (auto& [uid, tex] : texturesByGuid_) {
        ctx_->destroyTexture(tex);
    }
    texturesByGuid_.clear();
    textureHashByGuid_.clear();
    textureAlphaKindByGuid_.clear();
    for (auto& [uid, tex] : derivedNormalsByGuid_) {
        ctx_->destroyTexture(tex);
    }
    derivedNormalsByGuid_.clear();
    derivedNormalHashByGuid_.clear();
    syncedRevision_ = 0;
    studioLightRevision_ = studioVisibilityRevision_ = studioStructureRevision_ = 0;
}

void MaterialSystem::shutdown() {
    if (!ctx_) return;
    clearTextures();
    for (auto& [k, tex] : standaloneTexturesByPath_) {
        ctx_->destroyTexture(tex);
    }
    standaloneTexturesByPath_.clear();
    if (envTex_.valid()) ctx_->destroyTexture(envTex_);
    if (studioEnvTex_.valid()) ctx_->destroyTexture(studioEnvTex_);
    if (studioAmbientEnvTex_.valid()) ctx_->destroyTexture(studioAmbientEnvTex_);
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

u32 MaterialSystem::envVisBufBindingWord() const {
    if (envMode_ == 1u) return 0xFFFFFFFEu;
    if (envMode_ == 2u) return envTex_.valid() && envTex_.srvIndex != kInvalidU32 ? envTex_.srvIndex : 0xFFFFFFFEu;
    const auto& studio = studioHasUserLights_ ? studioAmbientEnvTex_ : studioEnvTex_;
    if (studio.valid() && studio.srvIndex != kInvalidU32) return studio.srvIndex | 0x80000000u;
    return kInvalidU32;
}

bool MaterialSystem::loadEnvironmentImageFromMemory(std::span<const u8> encodedBytes, const std::filesystem::path& cacheKey) {
    if (!ctx_ || encodedBytes.empty()) return false;

    u32 w = 0, h = 0;
    std::vector<f32> rgba32f;
    if (!decodeRadianceHdrBytes(encodedBytes, w, h, rgba32f)) {
        DecodedImageRgba8 img{};
        if (!decodeImageBytes(encodedBytes, img) || img.width == 0 || img.height == 0) return false;
        w = img.width;
        h = img.height;
        rgba32f.resize(static_cast<size_t>(w) * h * 4u);
        for (size_t i = 0; i < static_cast<size_t>(w) * h; ++i) {
            rgba32f[i * 4 + 0] = srgbTextureToLinear(static_cast<f32>(img.pixels[i * 4 + 0]) / 255.0f);
            rgba32f[i * 4 + 1] = srgbTextureToLinear(static_cast<f32>(img.pixels[i * 4 + 1]) / 255.0f);
            rgba32f[i * 4 + 2] = srgbTextureToLinear(static_cast<f32>(img.pixels[i * 4 + 2]) / 255.0f);
            rgba32f[i * 4 + 3] = 1.0f;
        }
    }

    ctx_->waitIdle();
    uploadPrefilteredEnvTexture(*ctx_, w, h, std::move(rgba32f), envTex_, L"EnvironmentHdriGgx");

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

u32 MaterialSystem::ensureDerivedNormalUploaded(const TextureAssetRecord& asset, const std::filesystem::path& assetBaseDir) {
    if (!ctx_) return kInvalidU32;
    // Embedded assets can retain identical bytes while their path selects another recipe.
    const u64 contentHash = (computeAssetContentHash(asset, assetBaseDir, fallbackAssetDir_) ^ normalMapPresetIndex(asset.path)) * 1099511628211ull;
    if (auto it = derivedNormalsByGuid_.find(asset.uid); it != derivedNormalsByGuid_.end()) {
        auto hit = derivedNormalHashByGuid_.find(asset.uid);
        if (hit != derivedNormalHashByGuid_.end() && hit->second == contentHash) {
            return it->second.srvIndex;
        }
        ctx_->waitIdle();
        ctx_->destroyTexture(it->second);
        derivedNormalsByGuid_.erase(it);
        derivedNormalHashByGuid_.erase(asset.uid);
    }

    DecodedImageRgba8 colorImg{};
    bool ok = false;
    if (!asset.encodedBytes.empty()) {
        ok = decodeImageBytes(asset.encodedBytes, colorImg);
    } else if (!asset.path.empty()) {
        const std::filesystem::path p = resolveTextureAssetPath(asset.path, assetBaseDir, fallbackAssetDir_);
        std::vector<u8> diskBytes;
        if (readFileBytes(p, diskBytes)) ok = decodeImageBytes(diskBytes, colorImg);
    }
    if (!ok) return kInvalidU32;

    DecodedImageRgba8 normImg{};
    if (!generateDerivedNormalMapRgba8(colorImg, normImg, 3.0f, asset.path)) return kInvalidU32;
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
    derivedNormalHashByGuid_[asset.uid] = contentHash;
    return srvIdx;
}

u32 MaterialSystem::ensureTextureUploaded(const TextureAssetRecord& asset, const std::filesystem::path& assetBaseDir) {
    if (!ctx_) return kInvalidU32;
    const u64 contentHash = computeAssetContentHash(asset, assetBaseDir, fallbackAssetDir_);
    if (auto it = texturesByGuid_.find(asset.uid); it != texturesByGuid_.end()) {
        auto hit = textureHashByGuid_.find(asset.uid);
        if (hit != textureHashByGuid_.end() && hit->second == contentHash) {
            return it->second.srvIndex;
        }
        // P1-17: Content replaced under existing GUID -> retire stale color & derived normal jointly!
        ctx_->waitIdle();
        ctx_->destroyTexture(it->second);
        texturesByGuid_.erase(it);
        textureHashByGuid_.erase(asset.uid);
        textureAlphaKindByGuid_.erase(asset.uid);
        if (auto dit = derivedNormalsByGuid_.find(asset.uid); dit != derivedNormalsByGuid_.end()) {
            ctx_->destroyTexture(dit->second);
            derivedNormalsByGuid_.erase(dit);
            derivedNormalHashByGuid_.erase(asset.uid);
        }
    }

    DecodedImageRgba8 decoded{};
    bool ok = false;
    if (!asset.encodedBytes.empty()) {
        ok = decodeImageBytes(asset.encodedBytes, decoded);
    } else if (!asset.path.empty()) {
        const std::filesystem::path p = resolveTextureAssetPath(asset.path, assetBaseDir, fallbackAssetDir_);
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
    textureHashByGuid_[asset.uid] = contentHash;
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
    if (studioLightRevision_ != scene.lightRevision() || studioVisibilityRevision_ != scene.visibilityRevision() ||
        studioStructureRevision_ != scene.structureRevision()) {
        std::vector<GpuSceneLight> lights;
        scene.collectGpuLights(lights);
        const bool hasLights = !lights.empty();
        if (hasLights != studioHasUserLights_) { studioHasUserLights_ = hasLights; ++envRevision_; }
        studioLightRevision_ = scene.lightRevision();
        studioVisibilityRevision_ = scene.visibilityRevision();
        studioStructureRevision_ = scene.structureRevision();
    }
    const u64 rev = scene.materialRevision();
    if (rev == syncedRevision_) return;

    const auto& assets = scene.textureAssets();
    // P1-18: Retire GPU cache entries whose TextureAssetRecord was pruned from SceneStore
    std::unordered_set<Guid128, Guid128Hash> liveUids;
    liveUids.reserve(assets.size());
    for (const auto& a : assets) liveUids.insert(a.uid);

    std::vector<Guid128> staleUids;
    for (const auto& [uid, _] : texturesByGuid_) {
        if (!liveUids.contains(uid)) staleUids.push_back(uid);
    }
    for (const auto& [uid, _] : derivedNormalsByGuid_) {
        if (!liveUids.contains(uid)) staleUids.push_back(uid);
    }
    if (!staleUids.empty()) {
        ctx_->waitIdle();
        for (const Guid128& uid : staleUids) {
            if (auto it = texturesByGuid_.find(uid); it != texturesByGuid_.end()) {
                ctx_->destroyTexture(it->second);
                texturesByGuid_.erase(it);
            }
            textureHashByGuid_.erase(uid);
            textureAlphaKindByGuid_.erase(uid);
            if (auto dit = derivedNormalsByGuid_.find(uid); dit != derivedNormalsByGuid_.end()) {
                ctx_->destroyTexture(dit->second);
                derivedNormalsByGuid_.erase(dit);
            }
            derivedNormalHashByGuid_.erase(uid);
        }
    }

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
    matKindFlags_.assign(materialCount_, 0u);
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
        // Reuse a derived OpenGL normal map when no explicit normal map is connected.
        if (gm.mapSrv1[2] == kInvalidU32 && m.mapAssets[kMapColor] < assets.size() &&
            (m.bump > 1e-4 || m.heightBump > 1e-4)) {
            const u32 dSrv = ensureDerivedNormalUploaded(assets[m.mapAssets[kMapColor]], assetBaseDir);
            if (dSrv != kInvalidU32) {
                gm.mapSrv1[2] = dSrv;
                gm.alphaNormalParams.w = 1.0f;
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
        const bool hasTexBlend = (effAlphaMode != 1u) && (effAlphaMode == 3u || gm.mapSrv0[1] != kInvalidU32);
        const bool isTrans  = !isCutout && (m.opac > 0.1 || hasTexBlend);
        if (isTrans)  { hasTransparentMaterials_ = true; matKindFlags_[i] |= 1u; }
        if (isCutout) { hasAlphaCutoutMaterials_ = true; matKindFlags_[i] |= 2u; }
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
