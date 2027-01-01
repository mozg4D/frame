#pragma once

// Authoring, interchange, browser overlays and DX12 shaders share these
// formulas. The CPU keeps authored channels in double precision.
#ifdef __cplusplus
#include "core/math.hpp"
namespace frame::color {
using ColorScalar = f64;
using ColorTriple = Vec3d;
using ColorKey = u32;
using std::abs;
using std::clamp;
using std::fmod;
using std::max;
using std::min;
#else
typedef float ColorScalar;
typedef float3 ColorTriple;
typedef uint ColorKey;
#endif

inline ColorScalar frameHslChannel(ColorScalar h, ColorScalar l, ColorScalar a, ColorScalar offset) {
    const ColorScalar k = fmod(offset + h / 30.0, 12.0);
    return l - a * clamp(min(k - 3.0, 9.0 - k), -1.0, 1.0);
}

inline ColorTriple frameHslToSrgb(ColorScalar hue, ColorScalar saturation, ColorScalar lightness) {
    const ColorScalar h = hue < 0.0 ? fmod(hue, 360.0) + 360.0 : hue;
    const ColorScalar l = clamp(lightness / 100.0, 0.0, 1.0);
    const ColorScalar a = clamp(saturation / 100.0, 0.0, 1.0) * min(l, 1.0 - l);
    return ColorTriple(frameHslChannel(h, l, a, 0.0), frameHslChannel(h, l, a, 8.0), frameHslChannel(h, l, a, 4.0));
}

inline ColorTriple frameSrgbToHsl(ColorScalar r, ColorScalar g, ColorScalar b) {
    const ColorScalar hi = max(r, max(g, b)), lo = min(r, min(g, b));
    const ColorScalar delta = hi - lo, l = (hi + lo) * 0.5;
    if (delta == 0.0) return ColorTriple(0.0, 0.0, l * 100.0);
    const ColorScalar hue = hi == r ? (g - b) / delta + (g < b ? 6.0 : 0.0)
                          : hi == g ? (b - r) / delta + 2.0 : (r - g) / delta + 4.0;
    // Subtract each channel from white separately to keep near-white chroma.
    const ColorScalar range = l > 0.5 ? (1.0 - hi) + (1.0 - lo) : hi + lo;
    return ColorTriple(hue * 60.0, range > 0.0 ? (delta / range) * 100.0 : 0.0, l * 100.0);
}

static const ColorScalar kFrameOrthoMajorShade = 0.28 * (20.0 / 29.0);
static const ColorTriple kFrameSurfaceCageColor = ColorTriple(0.18095, 0.3542, 0.4158);
static const ColorTriple kFrameTintLuma = ColorTriple(0.2126, 0.7152, 0.0722);

inline ColorTriple frameTintRange(ColorTriple c) {
    return ColorTriple(clamp(c.x, 0.0, 1.0), clamp(c.y, 0.0, 1.0), clamp(c.z, 0.0, 1.0));
}

inline ColorTriple framePartTint(ColorTriple hsl, ColorKey seed) {
    ColorScalar hue = hsl.x;
    if (hsl.y * (1.0 - abs(hsl.z / 50.0 - 1.0)) <= 2.0) {
        seed = (seed ^ (seed >> 16u)) * 0x85ebca6bu;
        hue = ColorScalar((seed ^ (seed >> 13u)) % 360u);
    }
    const ColorTriple rgb = frameHslToSrgb(hue, 100.0, 50.0);
    const ColorScalar spread = 0.14;
    const ColorScalar base = kFrameOrthoMajorShade + 0.09 - spread * dot(rgb, kFrameTintLuma);
    return frameTintRange(ColorTriple(base, base, base) + rgb * spread);
}

inline ColorTriple frameSelectedLineTint(ColorTriple c) {
    const ColorScalar l = dot(c, kFrameTintLuma);
    const ColorScalar v = l + 0.28;
    return frameTintRange(ColorTriple(v, v, v) + (c - ColorTriple(l, l, l)) * 2.4);
}

#ifdef __cplusplus
} // namespace frame::color
#endif
