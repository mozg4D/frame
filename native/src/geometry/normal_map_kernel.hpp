#pragma once

#include "core/types.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame::normal_map {

struct NormalMapPreset {
    f32  strength   = 3.0f;
    f32  bands[3]   = {1.0f, 1.0f, 0.35f};
    u32  mode       = 0u; // 0=Luma, 1=ChromaSat, 2=MorphBevel, 3=FeatureRelief
    f32  gamma      = 1.0f;
    bool hasRange   = false;
    f32  rangeMin   = 0.0f;
    f32  rangeMax   = 1.0f;
    f32  feature[4] = {0.2f, 0.6f, 8.0f, 0.03f};
};

// Matches the first `/tex-<digits>` segment, identical to PWA FrameNormalMaps.settings.
u32 presetIndexFromPath(std::string_view pathHint);

// Resolves one of the 32 built-in FrameNormalMaps recipes (or defaults if unknown).
NormalMapPreset lookupPreset(std::string_view pathHint);

// Resolves by 1-based preset index (1..32). Returns defaults for out-of-range indices.
NormalMapPreset presetByIndex(u32 index);

// Authoritative JSON dictionary (`{"tex-01": {...}, ..., "tex-32": {...}}`) for web hydration.
std::string presetsJson();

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
                                   std::string_view pathHint = {});

} // namespace frame::normal_map
