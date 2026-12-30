#include "geometry/normal_map_kernel.hpp"
#include "core/math.hpp"
#include "core/job_system.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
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

std::span<const NormalMapRecipe> recipes() {
    static constexpr NormalMapRecipe settings[] = {
        {},
        {/* tex-01 */ .strength = 2.1, .bands = {0.65, 1.0, 0.15}},
        {/* tex-02 */ .strength = 0.65, .bands = {1.0, 0.35, 0.0}},
        {/* tex-03 */ .strength = 4.5, .bands = {0.25, 1.1, 0.65}, .mode = 2, .hasFeature = true, .feature = {0.065, 0.604, 6.0, 0.0}},
        {/* tex-04 */ .strength = 2.5, .bands = {0.5, 1.0, 0.35}},
        {/* tex-05 */ .strength = 2.1, .bands = {0.8, 0.8, 0.15}},
        {/* tex-06 */ .strength = 1.3, .bands = {0.7, 0.5, 0.0}},
        {/* tex-07 */ .strength = 0.6, .bands = {0.7, 0.5, 0.0}},
        {/* tex-08 */ .strength = 1.1, .bands = {0.7, 0.8, 0.08}},
        {/* tex-09 */ .strength = 1.6, .bands = {0.5, 0.8, 0.1}},
        {/* tex-10 */ .strength = 1.2, .bands = {0.65, 0.7, 0.05}},
        {/* tex-11 */ .strength = 1.0, .bands = {0.65, 0.7, 0.05}},
        {/* tex-12 */ .strength = 1.1, .bands = {0.6, 0.7, 0.1}},
        {/* tex-13 */ .strength = 1.1, .bands = {0.8, 0.5, 0.0}},
        {/* tex-14 */ .strength = 1.6, .bands = {0.7, 0.7, 0.1}},
        {/* tex-15 */ .strength = 1.1, .bands = {0.6, 0.65, 0.08}},
        {/* tex-16 */ .strength = 1.5, .bands = {0.65, 0.8, 0.1}},
        {/* tex-17 */ .strength = 2.0, .bands = {0.75, 0.7, 0.05}},
        {/* tex-18 */ .strength = 2.1, .bands = {0.6, 0.8, 0.12}, .gamma = 0.8},
        {/* tex-19 */ .strength = 4.5, .bands = {0.08, 0.6, 4.5}},
        {/* tex-20 */ .strength = 2.0, .bands = {0.6, 0.8, 0.15}},
        {/* tex-21 */ .strength = 3.0, .bands = {0.4, 1.1, 0.4}},
        {/* tex-22 */ .strength = 6.0, .bands = {0.0, 1.1, 1.0}, .mode = 3, .hasFeature = true, .feature = {0.2, 0.0, 10.0, 0.05}},
        {/* tex-23 */ .strength = 2.6, .bands = {0.6, 0.9, 0.15}},
        {/* tex-24 */ .strength = 2.2, .bands = {0.5, 0.9, 0.2}},
        {/* tex-25 */ .strength = 2.0, .bands = {0.5, 1.0, 0.2}, .hasRange = true, .rangeMin = 0.63, .rangeMax = 0.76},
        {/* tex-26 */ .strength = 3.4, .bands = {0.45, 1.0, 0.25}, .mode = 1, .hasRange = true, .rangeMin = 0.07, .rangeMax = 0.23},
        {/* tex-27 */ .strength = 2.6, .bands = {0.4, 1.0, 0.15}, .hasRange = true, .rangeMin = 0.55, .rangeMax = 0.72},
        {/* tex-28 */ .strength = 1.5, .bands = {0.5, 0.8, 0.15}},
        {/* tex-29 */ .strength = 2.8, .bands = {0.5, 1.0, 0.25}},
        {/* tex-30 */ .strength = 0.3, .bands = {0.5, 0.3, 0.0}},
        {/* tex-31 */ .strength = 1.8, .bands = {0.6, 0.85, 0.12}, .gamma = 0.65},
        {/* tex-32 */ .strength = 2.7, .bands = {0.5, 1.0, 0.2}},
    };
    return settings;
}

NormalMapPreset presetByIndex(u32 idx) {
    const auto table = recipes();
    const auto& r = table[idx < table.size() ? idx : 0u];
    NormalMapPreset p{};
    p.strength = static_cast<f32>(r.strength);
    p.mode = r.mode;
    p.hasRange = r.hasRange;
    p.hasFeature = r.hasFeature;
    p.gamma = static_cast<f32>(r.gamma);
    p.rangeMin = static_cast<f32>(r.rangeMin);
    p.rangeMax = static_cast<f32>(r.rangeMax);
    for (size_t i = 0; i < 3; ++i) p.bands[i] = static_cast<f32>(r.bands[i]);
    for (size_t i = 0; i < 4; ++i) p.feature[i] = static_cast<f32>(r.feature[i]);
    return p;
}

NormalMapPreset lookupPreset(std::string_view pathHint) {
    return presetByIndex(presetIndexFromPath(pathHint));
}

void analyzeQuantileRange(std::span<const u8> rgbaPixels,
                          u32 width,
                          u32 height,
                          u32 mode,
                          f32& outLo,
                          f32& outHi) {
    outLo = 0.0f;
    outHi = 0.0f;
    if (width == 0u || height == 0u) return;
    const u64 pixelCount = static_cast<u64>(width) * height;
    if (pixelCount > rgbaPixels.size() / 4u) return;

    auto channelVal = [mode](f32 r, f32 g, f32 b) noexcept -> f32 {
        return mode == 1u ? (std::max({r, g, b}) - std::min({r, g, b}))
                          : (0.2126f * r + 0.7152f * g + 0.0722f * b);
    };

    constexpr u32 side = 128u;
    std::vector<f32> samples;
    samples.reserve(side * side);
    if (width == side && height == side) {
        const size_t n = static_cast<size_t>(pixelCount);
        for (size_t i = 0; i < n; ++i) {
            if (rgbaPixels[i * 4u + 3u] == 0u) continue;
            samples.push_back(channelVal(static_cast<f32>(rgbaPixels[i * 4u + 0u]) / 255.0f,
                                         static_cast<f32>(rgbaPixels[i * 4u + 1u]) / 255.0f,
                                         static_cast<f32>(rgbaPixels[i * 4u + 2u]) / 255.0f));
        }
    } else {
        auto colorAt = [&](size_t i) -> Vec3f {
            return {static_cast<f32>(rgbaPixels[i * 4u + 0u]) / 255.0f,
                    static_cast<f32>(rgbaPixels[i * 4u + 1u]) / 255.0f,
                    static_cast<f32>(rgbaPixels[i * 4u + 2u]) / 255.0f};
        };
        for (u32 y = 0; y < side; ++y) {
            const f64 sy = (static_cast<f64>(y) + 0.5) * height / side - 0.5;
            const i64 y0 = static_cast<i64>(std::floor(sy));
            const f32 fy = static_cast<f32>(sy - y0);
            for (u32 x = 0; x < side; ++x) {
                const f64 sx = (static_cast<f64>(x) + 0.5) * width / side - 0.5;
                const i64 x0 = static_cast<i64>(std::floor(sx));
                const f32 fx = static_cast<f32>(sx - x0);
                Vec3f rgb{};
                f32 alpha = 0.0f;
                for (u32 j = 0; j < 2u; ++j) for (u32 i = 0; i < 2u; ++i) {
                    const u32 cx = static_cast<u32>(std::clamp<i64>(x0 + i, 0, static_cast<i64>(width) - 1));
                    const u32 cy = static_cast<u32>(std::clamp<i64>(y0 + j, 0, static_cast<i64>(height) - 1));
                    const size_t at = static_cast<size_t>(cy) * width + cx;
                    const f32 weight = (i ? fx : 1.0f - fx) * (j ? fy : 1.0f - fy);
                    const f32 coverage = static_cast<f32>(rgbaPixels[at * 4u + 3u]) / 255.0f;
                    rgb = rgb + colorAt(at) * (weight * coverage);
                    alpha += weight * coverage;
                }
                if (std::lround(alpha * 255.0f) == 0) continue;
                const auto unpremultiply = [alpha](f32 v) {
                    return static_cast<f32>(std::clamp(std::lround(v * 255.0f / alpha), 0l, 255l)) / 255.0f;
                };
                samples.push_back(channelVal(unpremultiply(rgb.x), unpremultiply(rgb.y), unpremultiply(rgb.z)));
            }
        }
    }
    if (samples.empty()) return;
    std::sort(samples.begin(), samples.end());
    outLo = samples[std::min(samples.size() - 1u, samples.size() * 2u / 100u)];
    outHi = samples[std::min(samples.size() - 1u, samples.size() * 98u / 100u)];
}

NormalMapPreset resolveNormalMapSettings(std::string_view pathHint,
                                         std::span<const u8> rgbaPixels,
                                         u32 width,
                                         u32 height,
                                         f32& outDenoise) {
    outDenoise = 0.85f;
    NormalMapPreset preset = lookupPreset(pathHint);
    if (!preset.hasRange && width > 0u && height > 0u && !rgbaPixels.empty()) {
        f32 lo = 0.0f, hi = 0.0f;
        analyzeQuantileRange(rgbaPixels, width, height, preset.mode, lo, hi);
        preset.rangeMin = lo;
        preset.rangeMax = hi;
        preset.hasRange = true;
    }
    return preset;
}

bool generateDerivedNormalMapRgba8(std::span<const u8> rgbaPixels,
                                   u32 width,
                                   u32 height,
                                   std::vector<u8>& outNormalRgba,
                                   f32 strength,
                                   std::string_view pathHint,
                                   JobSystem* jobs) {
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
    // Dispatch only independent rows. Each pass completes before its inputs
    // become the next pass's outputs. The WASM caller already owns a worker.
    const auto pixels = [&](u32 columns, u32 rows, auto visit) {
        const auto run = [&](u32 first, u32 last) {
            for (u32 y = first; y < last; ++y)
                for (u32 x = 0; x < columns; ++x) visit(x, y);
        };
        const auto grain = std::max(1u, 8192u / columns);
        if (jobs && rows > grain) jobs->parallelFor(rows, grain, run);
        else run(0, rows);
    };
    const auto wrap = [](i64 coordinate, u32 size) -> u32 {
        if (static_cast<u64>(coordinate) < size) return u32(coordinate);
        const i64 r = coordinate % size;
        return u32(r < 0 ? r + size : r);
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
        analyzeQuantileRange(rgbaPixels, w, h, preset.mode, rMin, rMax);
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
        pixels(w, h, [&](u32 x, u32 y) {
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
        });
    }

    if (preset.mode == 2u) {
        // Separable morphology closes lit/shadowed halves before the bevel pass.
        std::vector<Vec2f> scratch(pxCount);
        for (const int morphology : {1, -1}) for (u32 axis = 0; axis < 2; ++axis) {
            pixels(w, h, [&](u32 x, u32 y) {
                f32 value = morphology > 0 ? 0.0f : 1.0f;
                for (i64 k = -3; k <= 3; ++k) {
                    const u32 cx = wrap(static_cast<i64>(x) + (axis == 0 ? k : 0), w);
                    const u32 cy = wrap(static_cast<i64>(y) + (axis == 1 ? k : 0), h);
                    const f32 v = prepared[static_cast<size_t>(cy) * w + cx].x;
                    value = morphology > 0 ? std::max(value, v) : std::min(value, v);
                }
                const size_t at = static_cast<size_t>(y) * w + x;
                scratch[at] = {value, prepared[at].y};
            });
            prepared.swap(scratch);
        }
    }
    if (preset.mode >= 2u) {
        std::vector<Vec2f> nearest(pxCount), scratch(pxCount);
        for (size_t i = 0; i < pxCount; ++i) nearest[i] = prepared[i].x < 0.5f ? Vec2f{0.0f, 0.0f} : Vec2f{60000.0f, 60000.0f};
        const auto distance = [&](u32 step) {
            pixels(w, h, [&](u32 x, u32 y) {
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
            });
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
        const u32 left = wrap(x0, mip.width), top = wrap(y0, mip.height);
        const u32 right = left + 1u == mip.width ? 0 : left + 1u;
        const auto* row0 = mip.pixels.data() + size_t(top) * mip.width;
        const auto* row1 = top + 1u == mip.height ? mip.pixels.data() : row0 + mip.width;
        const Vec2f a = row0[left] * (1.0f - tx) + row0[right] * tx;
        const Vec2f b = row1[left] * (1.0f - tx) + row1[right] * tx;
        return a * (1.0f - ty) + b * ty;
    };
    // Four bilinear taps implement the same low pass for odd and even dimensions.
    for (u32 size = std::min(w, h); size > 1u && pyramid.size() < 6u; size >>= 1u) {
        const HeightMip& source = pyramid.back();
        const u32 mw = std::max(1u, source.width >> 1u), mh = std::max(1u, source.height >> 1u);
        HeightMip mip{mw, mh, std::vector<Vec2f>(static_cast<size_t>(mw) * mh)};
        pixels(mw, mh, [&](u32 x, u32 y) {
            const f32 centerX = (static_cast<f32>(x) + 0.5f) * source.width / mw - 0.5f;
            const f32 centerY = (static_cast<f32>(y) + 0.5f) * source.height / mh - 0.5f;
            Vec2f sum{};
            for (const f32 dy : {-0.75f, 0.75f}) for (const f32 dx : {-0.75f, 0.75f}) sum = sum + bilinear(source, centerX + dx, centerY + dy);
            mip.pixels[static_cast<size_t>(y) * mw + x] = {quantizeHalf(sum.x * 0.25f), quantizeHalf(sum.y * 0.25f)};
        });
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
    pixels(w, h, [&](u32 x, u32 y) {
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
    });
    return true;
}

} // namespace frame::normal_map
