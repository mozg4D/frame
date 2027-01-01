#pragma once

#ifdef __cplusplus
#include "core/math.hpp"
namespace frame::render {
using SampleId = u32;
using JitterPx = Vec2f;
#else
#include "shared/frame_viewport_math.slang"
typedef uint SampleId;
typedef float2 JitterPx;

// Two independently shifted R2 dimensions. Keep the fractional part in
// unsigned fixed point so large sample numbers retain subpixel precision.
inline float2 frameBlueR2(uint2 p, uint sampleIdx, uint salt) {
    float2 shift = float2(frameIgn(p, salt), frameIgn(p.yx, salt + 19u));
    uint2 phase = (sampleIdx + 1u) * uint2(0xc13fa9a9u, 0x91e10da6u);
    return frac(shift + float2(phase >> 8u) * (1.0f / 16777216.0f));
}
#endif

// The primary ray and the Streamline motion input use the same pixel offset.
inline float frameHalton(SampleId i, SampleId base) {
    float weight = 1.0f, value = 0.0f;
    while (i != 0u) {
        weight /= float(base);
        value += weight * float(i % base);
        i /= base;
    }
    return value;
}

inline JitterPx frameStreamlineJitter(SampleId frameIndex) {
    const SampleId phase = (frameIndex & 15u) + 1u;
    return JitterPx(frameHalton(phase, 2u) - 0.5f, frameHalton(phase, 3u) - 0.5f);
}

#ifdef __cplusplus
} // namespace frame::render
#endif
