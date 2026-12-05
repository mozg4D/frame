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
#include <unordered_set>

namespace frame::render {

namespace {

u64 computeAssetContentHash(const TextureAssetRecord& asset, const std::filesystem::path& assetBaseDir) {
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
        std::filesystem::path p(asset.path);
        if (p.is_relative() && !assetBaseDir.empty()) p = assetBaseDir / p;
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

MaterialSystem::NormalMapPreset MaterialSystem::lookupNormalMapPreset(std::string_view pathHint) {
    // Exact 32 built-in texture normal map recipes synchronized with index.html FrameNormalMaps!
    NormalMapPreset p{};
    const size_t pos = pathHint.rfind("tex-");
    if (pos == std::string_view::npos || pos + 6 > pathHint.size()) return p;
    const char d0 = pathHint[pos + 4];
    const char d1 = pathHint[pos + 5];
    if (d0 < '0' || d0 > '9' || d1 < '0' || d1 > '9') return p;
    const int idx = (d0 - '0') * 10 + (d1 - '0');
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
    if (colorImg.width == 0 || colorImg.height == 0 ||
        colorImg.pixels.size() < static_cast<size_t>(colorImg.width) * colorImg.height * 4u) {
        return false;
    }
    const u32 w = colorImg.width;
    const u32 h = colorImg.height;
    outNormal.width  = w;
    outNormal.height = h;
    outNormal.pixels.resize(static_cast<size_t>(w) * h * 4u);

    const NormalMapPreset preset = lookupNormalMapPreset(pathHint);
    const bool hasNamedPreset = (pathHint.rfind("tex-") != std::string_view::npos);
    const f32 effStrength = hasNamedPreset ? preset.strength : std::max(strength, 0.1f);

    // 1. Extract raw height channel (Luma for mode 0/2/3, Chroma saturation for mode 1)
    const size_t pxCount = static_cast<size_t>(w) * h;
    std::vector<f32> rawH(pxCount);
    for (size_t i = 0; i < pxCount; ++i) {
        const f32 r = static_cast<f32>(colorImg.pixels[i * 4u + 0]) * (1.0f / 255.0f);
        const f32 g = static_cast<f32>(colorImg.pixels[i * 4u + 1]) * (1.0f / 255.0f);
        const f32 b = static_cast<f32>(colorImg.pixels[i * 4u + 2]) * (1.0f / 255.0f);
        rawH[i] = (preset.mode == 1u)
                      ? (std::max({r, g, b}) - std::min({r, g, b}))
                      : (0.2126f * r + 0.7152f * g + 0.0722f * b);
    }

    // 2. Range normalization (explicit preset range or 2%-98% quantile analysis matching FrameNormalMaps.analyze!)
    f32 rMin = preset.rangeMin;
    f32 rMax = preset.rangeMax;
    if (!preset.hasRange) {
        std::vector<f32> samples;
        const size_t step = std::max<size_t>(1u, pxCount / 16384u);
        samples.reserve(pxCount / step + 1u);
        for (size_t i = 0; i < pxCount; i += step) samples.push_back(rawH[i]);
        std::sort(samples.begin(), samples.end());
        if (!samples.empty()) {
            rMin = samples[std::min(samples.size() - 1u, static_cast<size_t>(samples.size() * 0.02))];
            rMax = samples[std::min(samples.size() - 1u, static_cast<size_t>(samples.size() * 0.98))];
        }
    }
    const f32 invSpan = 1.0f / std::max(rMax - rMin, 1e-4f);

    std::vector<f32> h0(pxCount);
    for (size_t i = 0; i < pxCount; ++i) {
        f32 v = std::clamp((rawH[i] - rMin) * invSpan, 0.0f, 1.0f);
        if (preset.gamma != 1.0f) v = std::pow(v, preset.gamma);
        if (preset.mode >= 2u) {
            // Smooth threshold relief shaping for brick/tile/embossed presets (tex-03, tex-22)
            const f32 lo = preset.feature[0];
            const f32 hi = std::max(lo + 0.05f, preset.feature[1] > lo ? preset.feature[1] : lo + 0.35f);
            const f32 t = std::clamp((v - lo) / (hi - lo), 0.0f, 1.0f);
            v = t * t * (3.0f - 2.0f * t);
        }
        h0[i] = v;
    }

    // 3. Build 2-level separable 3x3 Gaussian blur pyramid for multi-band (fine / mid / coarse) gradients!
    auto boxBlurWrap = [&](const std::vector<f32>& src, u32 radius) -> std::vector<f32> {
        std::vector<f32> tmp(pxCount, 0.0f), dst(pxCount, 0.0f);
        const i32 rad = static_cast<i32>(radius);
        const f32 inv = 1.0f / static_cast<f32>(2 * rad + 1);
        for (u32 y = 0; y < h; ++y) {
            const size_t row = static_cast<size_t>(y) * w;
            for (u32 x = 0; x < w; ++x) {
                f32 s = 0.0f;
                for (i32 k = -rad; k <= rad; ++k) {
                    const u32 cx = static_cast<u32>((static_cast<i32>(x) + k + static_cast<i32>(w)) % static_cast<i32>(w));
                    s += src[row + cx];
                }
                tmp[row + x] = s * inv;
            }
        }
        for (u32 y = 0; y < h; ++y) {
            for (u32 x = 0; x < w; ++x) {
                f32 s = 0.0f;
                for (i32 k = -rad; k <= rad; ++k) {
                    const u32 cy = static_cast<u32>((static_cast<i32>(y) + k + static_cast<i32>(h)) % static_cast<i32>(h));
                    s += tmp[static_cast<size_t>(cy) * w + x];
                }
                dst[static_cast<size_t>(y) * w + x] = s * inv;
            }
        }
        return dst;
    };

    const std::vector<f32> h1 = (preset.bands[1] > 1e-4f || preset.bands[2] > 1e-4f) ? boxBlurWrap(h0, 2u) : std::vector<f32>{};
    const std::vector<f32> h2 = (preset.bands[2] > 1e-4f) ? boxBlurWrap(h1, 4u) : std::vector<f32>{};

    auto scharrGrad = [&](const std::vector<f32>& field, i32 ix, i32 iy, i32 stride, f32& outDx, f32& outDy) {
        auto at = [&](i32 x, i32 y) -> f32 {
            const u32 cx = static_cast<u32>((x % static_cast<i32>(w) + static_cast<i32>(w)) % static_cast<i32>(w));
            const u32 cy = static_cast<u32>((y % static_cast<i32>(h) + static_cast<i32>(h)) % static_cast<i32>(h));
            return field[static_cast<size_t>(cy) * w + cx];
        };
        const f32 tl = at(ix - stride, iy - stride);
        const f32 tc = at(ix,          iy - stride);
        const f32 tr = at(ix + stride, iy - stride);
        const f32 ml = at(ix - stride, iy);
        const f32 mr = at(ix + stride, iy);
        const f32 bl = at(ix - stride, iy + stride);
        const f32 bc = at(ix,          iy + stride);
        const f32 br = at(ix + stride, iy + stride);
        // Rotationally isotropic 3x3 Scharr derivative
        outDx = ((3.0f * tr + 10.0f * mr + 3.0f * br) - (3.0f * tl + 10.0f * ml + 3.0f * bl)) * (1.0f / 16.0f);
        outDy = ((3.0f * bl + 10.0f * bc + 3.0f * br) - (3.0f * tl + 10.0f * tc + 3.0f * tr)) * (1.0f / 16.0f);
    };

    const f32 b0 = preset.bands[0];
    const f32 b1 = preset.bands[1];
    const f32 b2 = preset.bands[2];
    const f32 bandSum = std::max(b0 + b1 + b2, 1e-4f);
    const f32 scale = effStrength / bandSum;

    for (u32 y = 0; y < h; ++y) {
        const i32 iy = static_cast<i32>(y);
        for (u32 x = 0; x < w; ++x) {
            const i32 ix = static_cast<i32>(x);
            f32 dx = 0.0f, dy = 0.0f;
            if (b0 > 1e-4f) { f32 gx, gy; scharrGrad(h0, ix, iy, 1, gx, gy); dx += gx * b0; dy += gy * b0; }
            if (b1 > 1e-4f) { f32 gx, gy; scharrGrad(h1, ix, iy, 2, gx, gy); dx += gx * b1; dy += gy * b1; }
            if (b2 > 1e-4f) { f32 gx, gy; scharrGrad(h2, ix, iy, 4, gx, gy); dx += gx * b2; dy += gy * b2; }

            Vec3f n = normalize(Vec3f{-dx * scale, -dy * scale, 1.0f});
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

    // Synthesize built-in Frame Studio HDRI (128x64) with GGX prefiltered specular + diffuse irradiance mips!
    constexpr u32 kStudioW = 128u;
    constexpr u32 kStudioH = 64u;
    std::vector<f32> studioMip0(static_cast<size_t>(kStudioW) * kStudioH * 4u, 0.0f);
    const Vec3f keyDir  = normalize(Vec3f{ 0.55f, 0.78f,  0.42f});
    const Vec3f rimDir  = normalize(Vec3f{-0.72f, 0.35f, -0.58f});
    const Vec3f topDir  = Vec3f{0.0f, 1.0f, 0.0f};
    for (u32 y = 0; y < kStudioH; ++y) {
        const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(kStudioH);
        const f32 theta = v * 3.14159265f;
        const f32 sinT = std::sin(theta);
        const f32 cosT = std::cos(theta);
        for (u32 x = 0; x < kStudioW; ++x) {
            const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kStudioW);
            const f32 phi = (u - 0.5f) * (2.0f * 3.14159265f);
            const Vec3f d{sinT * std::cos(phi), cosT, sinT * std::sin(phi)};

            const f32 hemi = d.y * 0.5f + 0.5f;
            Vec3f rad = Vec3f{0.10f, 0.11f, 0.13f} * (1.0f - hemi) + Vec3f{0.34f, 0.38f, 0.45f} * hemi;
            // Warm studio key softbox
            const f32 dk = std::max(0.0f, dot(d, keyDir));
            rad = rad + Vec3f{2.60f, 2.45f, 2.25f} * std::pow(dk, 14.0f);
            // Cool studio rim softbox
            const f32 dr = std::max(0.0f, dot(d, rimDir));
            rad = rad + Vec3f{0.95f, 1.15f, 1.55f} * std::pow(dr, 10.0f);
            // Soft overhead cyclorama strip
            const f32 dt = std::max(0.0f, dot(d, topDir));
            rad = rad + Vec3f{0.42f, 0.46f, 0.52f} * std::pow(dt, 4.0f);

            const size_t idx = (static_cast<size_t>(y) * kStudioW + x) * 4u;
            studioMip0[idx + 0] = rad.x;
            studioMip0[idx + 1] = rad.y;
            studioMip0[idx + 2] = rad.z;
            studioMip0[idx + 3] = 1.0f;
        }
    }
    uploadPrefilteredEnvTexture(*ctx_, kStudioW, kStudioH, std::move(studioMip0), studioEnvTex_, L"StudioPrefilteredHdri");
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
    if (envMode_ == 2u && envTex_.valid() && envTex_.srvIndex != kInvalidU32) return envTex_.srvIndex;
    return kInvalidU32; // Default procedural Frame studio dome (DXR analytic backdrop)
}

u32 MaterialSystem::envVisBufBindingWord() const {
    if (envMode_ == 1u) return 0xFFFFFFFEu;
    if (envMode_ == 2u && envTex_.valid() && envTex_.srvIndex != kInvalidU32) return envTex_.srvIndex;
    if (studioEnvTex_.valid() && studioEnvTex_.srvIndex != kInvalidU32) return studioEnvTex_.srvIndex;
    return kInvalidU32;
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

    ctx_->waitIdle();
    uploadPrefilteredEnvTexture(*ctx_, w, h, std::move(rgba32f), envTex_, L"EnvironmentHdriGgx");

    envImagePath_ = path;
    envMode_      = 2u;
    ++envRevision_;
    return true;
}

u32 MaterialSystem::ensureDerivedNormalUploaded(const TextureAssetRecord& asset, const std::filesystem::path& assetBaseDir) {
    if (!ctx_) return kInvalidU32;
    const u64 contentHash = computeAssetContentHash(asset, assetBaseDir);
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
        std::filesystem::path p(asset.path);
        if (p.is_relative() && !assetBaseDir.empty()) p = assetBaseDir / p;
        std::vector<u8> diskBytes;
        if (readFileBytes(p, diskBytes)) ok = decodeImageBytes(diskBytes, colorImg);
    }
    if (!ok) return kInvalidU32;

    DecodedImageRgba8 normImg{};
    if (!generateDerivedNormalMapRgba8(colorImg, normImg, 2.5f, asset.path)) return kInvalidU32;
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
    const u64 contentHash = computeAssetContentHash(asset, assetBaseDir);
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
