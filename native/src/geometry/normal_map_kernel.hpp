#pragma once

#include "core/types.hpp"

#include <span>
#include <string_view>
#include <vector>

namespace frame { class JobSystem; }

namespace frame::normal_map {

// Keep the authored decimal settings in Float64. The image kernel narrows once
// per image to match shader arithmetic.
template<class T>
struct NormalMapSettings {
    T strength = T(3);
    T bands[3] = {T(1), T(1), T(0.35)};
    u32 mode = 0; // Luma, ChromaSat, MorphBevel, FeatureRelief
    bool hasRange = false;
    bool hasFeature = false;
    T gamma = T(1);
    T rangeMin = T(0);
    T rangeMax = T(1);
    T feature[4] = {T(0.2), T(0.6), T(8), T(0.03)};
};
using NormalMapPreset = NormalMapSettings<f32>;
using NormalMapRecipe = NormalMapSettings<f64>;

// Matches the first `/tex-<digits>` segment, identical to PWA FrameNormalMaps.settings.
u32 presetIndexFromPath(std::string_view pathHint);

// Resolves one of the 32 built-in FrameNormalMaps recipes (or defaults if unknown).
NormalMapPreset lookupPreset(std::string_view pathHint);

// Resolves by 1-based preset index (1..32). Returns defaults for out-of-range indices.
NormalMapPreset presetByIndex(u32 index);

// Index zero supplies defaults. The public texture keys start at index one.
std::span<const NormalMapRecipe> recipes();

// Computes [2%, 98%] luma (mode!=1) or chroma-sat (mode==1) quantile range on non-transparent pixels.
// Resamples to 128x128 in premultiplied alpha when dimensions differ from 128x128.
void analyzeQuantileRange(std::span<const u8> rgbaPixels,
                          u32 width,
                          u32 height,
                          u32 mode,
                          f32& outLo,
                          f32& outHi);

// Resolves complete FrameNormalMaps settings (preset + 2%/98% range analysis when preset omits range).
NormalMapPreset resolveNormalMapSettings(std::string_view pathHint,
                                         std::span<const u8> rgbaPixels,
                                         u32 width,
                                         u32 height,
                                         f32& outDenoise);

// Quantizes a float32 value to IEEE-754 binary16 precision (matching WebGPU rgba16float intermediates).
f32 quantizeHalf(f32 value);

// Exact multi-band derived normal map generator (OpenGL tangent space: +Y up, RGBA8 output).
// `rgbaPixels` must contain at least `4 * width * height` bytes.
// Writes `4 * width * height` RGBA8 bytes into `outNormalRgba`.
bool generateDerivedNormalMapRgba8(std::span<const u8> rgbaPixels,
                                   u32 width,
                                   u32 height,
                                   std::vector<u8>& outNormalRgba,
                                   f32 strength = 3.0f,
                                   std::string_view pathHint = {},
                                   JobSystem* jobs = nullptr);

} // namespace frame::normal_map
