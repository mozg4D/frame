#pragma once

// The DXR shader evaluates the dome per ray. The WebGPU environment packer
// samples the same sky and panels per texel in Float64 before Float16 upload.
#ifdef __cplusplus
#include "core/math.hpp"
namespace frame::studio {
using StudioScalar = f64;
using StudioColor = Vec3d;
using std::exp;
using std::max;
using std::pow;
inline StudioColor lerp(StudioColor a, StudioColor b, StudioScalar t) { return a * (1 - t) + b * t; }
#else
typedef float StudioScalar;
typedef float3 StudioColor;
#endif

struct FrameStudioPanel {
    StudioColor direction;
    StudioColor color;
    StudioScalar sharpness, energy, halfDegrees, flux;
};

// The first three panels also provide the finite direct emitters.
static const FrameStudioPanel frameStudioPanels[4] = {
    {normalize(StudioColor(-1.0, 0.85, 0.2)),   StudioColor(1.05, 1.01, 0.95), 32.0, 0.95, 6.5,  2.85},
    {normalize(StudioColor(0.75, 0.65, -0.45)), StudioColor(0.92, 0.97, 1.06), 14.0, 0.55, 22.0, 1.25},
    {normalize(StudioColor(0.2, 0.72, 0.95)),   StudioColor(1.00, 1.00, 1.03), 18.0, 0.62, 18.0, 1.45},
    {normalize(StudioColor(-0.4, 0.35, -0.85)), StudioColor(0.96, 0.98, 1.02), 10.0, 0.32, 0.0,  0.0}
};

inline StudioColor frameStudioSky(StudioScalar y) {
    return y >= 0.0
        ? lerp(StudioColor(0.30, 0.31, 0.32), StudioColor(0.22, 0.27, 0.35), pow(y, 0.6))
        : lerp(StudioColor(0.24, 0.24, 0.25), StudioColor(0.055, 0.058, 0.064), pow(-y, 0.55));
}

inline StudioColor frameAddStudioPanels(StudioColor sky, StudioColor dir) {
#ifndef __cplusplus
    [unroll]
#endif
    for (int i = 0; i < 4; ++i) {
        const FrameStudioPanel p = frameStudioPanels[i];
        const StudioScalar cosine = dot(dir, p.direction);
        if (cosine > 0.0) {
            const StudioScalar q = max(0.0, p.sharpness * (1.0 - cosine));
            sky = sky + p.color * (exp(-q * q * 0.45) * p.energy);
        }
    }
    return sky;
}
#ifdef __cplusplus
} // namespace frame::studio
#endif
