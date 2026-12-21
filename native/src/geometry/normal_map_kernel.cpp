#include "geometry/normal_map_kernel.hpp"
#include "core/math.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <utility>

namespace frame::normal_map {

u32 presetIndexFromPath(std::string_view pathHint) {
    // Match the first /tex-<digits> segment, exactly as FrameNormalMaps.settings.
    // A longer digit run or an unknown first match must not select a later recipe.
    size_t pos = 0;
    while ((pos = pathHint.find("tex-", pos)) != std::string_view::npos) {
        const size_t first = pos + 4;
        if ((pos == 0 || pathHint[pos - 1] == '/') && first < pathHint.size() &&
            pathHint[first] >= '0' && pathHint[first] <= '9') {
            size_t end = first + 1;
            while (end < pathHint.size() && pathHint[end] >= '0' && pathHint[end] <= '9') ++end;
            if (end - first != 2) return 0u;
            const u32 index = static_cast<u32>((pathHint[first] - '0') * 10 + pathHint[first + 1] - '0');
            return index >= 1u && index <= 32u ? index : 0u;
        }
        pos = first;
    }
    return 0u;
}

f32 quantizeHalf(f32 value) {
    // Match the rgba16float intermediates of the Web normal-map compute passes.
    // The inputs are finite and bounded (heights <= 1, distance seeds <= 60032).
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

NormalMapPreset presetByIndex(u32 idx) {
    // Authoritative 32 built-in texture normal map recipes shared between Frame.exe and PWA.
    NormalMapPreset p{};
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

NormalMapPreset lookupPreset(std::string_view pathHint) {
    return presetByIndex(presetIndexFromPath(pathHint));
}

std::string presetsJson() {
    auto fmtNum = [](f32 v) -> std::string {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.7g", static_cast<double>(v));
        return std::string(buf);
    };
    const NormalMapPreset def{};
    std::string out = "{";
    for (u32 i = 1u; i <= 32u; ++i) {
        if (i > 1u) out += ",";
        char key[16];
        std::snprintf(key, sizeof(key), "\"tex-%02u\":{", i);
        out += key;
        const NormalMapPreset p = presetByIndex(i);
        out += "\"strength\":" + fmtNum(p.strength);
        out += ",\"bands\":[" + fmtNum(p.bands[0]) + "," + fmtNum(p.bands[1]) + "," + fmtNum(p.bands[2]) + "]";
        if (p.mode != def.mode) out += ",\"mode\":" + std::to_string(p.mode);
        if (p.gamma != def.gamma) out += ",\"gamma\":" + fmtNum(p.gamma);
        if (p.hasRange) {
            out += ",\"range\":[" + fmtNum(p.rangeMin) + "," + fmtNum(p.rangeMax) + "]";
        }
        if (p.feature[0] != def.feature[0] || p.feature[1] != def.feature[1] ||
            p.feature[2] != def.feature[2] || p.feature[3] != def.feature[3]) {
            out += ",\"feature\":[" + fmtNum(p.feature[0]) + "," + fmtNum(p.feature[1]) + "," +
                   fmtNum(p.feature[2]) + "," + fmtNum(p.feature[3]) + "]";
        }
        out += "}";
    }
    out += "}";
    return out;
}

bool generateDerivedNormalMapRgba8(std::span<const u8> rgbaPixels,
                                   u32 width,
                                   u32 height,
                                   std::vector<u8>& outNormalRgba,
                                   f32 strength,
                                   std::string_view pathHint) {
    outNormalRgba.clear();
    const u32 w = width;
    const u32 h = height;
    const u64 pixelCount = static_cast<u64>(w) * h;
    if (w == 0 || h == 0 || pixelCount > rgbaPixels.size() / 4u || !std::isfinite(strength)) return false;
    const size_t pxCount = static_cast<size_t>(pixelCount);
    const u32 presetIdx = presetIndexFromPath(pathHint);
    const NormalMapPreset preset = presetByIndex(presetIdx);
    constexpr f32 denoise = 0.85f; // Shared FrameNormalMaps default; none of the 32 recipes overrides it.
    const f32 scale = presetIdx != 0u ? preset.strength : std::max(strength, 0.0f);
    const auto wrap = [](i64 coordinate, u32 size) -> u32 {
        const i64 period = static_cast<i64>(size);
        return static_cast<u32>((coordinate % period + period) % period);
    };
    const auto luma = [](Vec3f c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; };
    const auto channel = [&](Vec3f c) {
        return preset.mode == 1u ? std::max({c.x, c.y, c.z}) - std::min({c.x, c.y, c.z}) : luma(c);
    };
    const auto colorAt = [&](size_t i) -> Vec3f {
        return {static_cast<f32>(rgbaPixels[i * 4u]) / 255.0f,
                static_cast<f32>(rgbaPixels[i * 4u + 1u]) / 255.0f,
                static_cast<f32>(rgbaPixels[i * 4u + 2u]) / 255.0f};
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
                    const f32 coverage = static_cast<f32>(rgbaPixels[at * 4u + 3u]) / 255.0f;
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
            prepared[at] = {quantizeHalf(value), quantizeHalf(raw)};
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
                scratch[at] = {quantizeHalf(best.x), quantizeHalf(best.y)};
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
            prepared[i].x = quantizeHalf(bevel * prepared[i].x);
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
            mip.pixels[static_cast<size_t>(y) * mw + x] = {quantizeHalf(sum.x * 0.25f), quantizeHalf(sum.y * 0.25f)};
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
    outNormalRgba.resize(pxCount * 4u);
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
        outNormalRgba[at] = static_cast<u8>(std::clamp(std::lround((n.x * 0.5f + 0.5f) * 255.0f), 0l, 255l));
        outNormalRgba[at + 1u] = static_cast<u8>(std::clamp(std::lround((n.y * 0.5f + 0.5f) * 255.0f), 0l, 255l));
        outNormalRgba[at + 2u] = static_cast<u8>(std::clamp(std::lround((n.z * 0.5f + 0.5f) * 255.0f), 0l, 255l));
        outNormalRgba[at + 3u] = 255u;
    }
    return true;
}

} // namespace frame::normal_map
