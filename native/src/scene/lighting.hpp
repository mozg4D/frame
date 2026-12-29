#pragma once

#include "core/math.hpp"

#include <algorithm>
#include <numbers>
#include <span>

namespace frame {

inline Vec3d lightTemperature(f64 kelvin) {
    const f64 k = std::clamp(kelvin, 1000.0, 40000.0);
    const f64 t = k / 100.0;
    const f64 r = (t <= 66.0) ? 255.0 : 329.6987 * std::pow(t - 60.0, -0.1332048);
    const f64 g = (t <= 66.0) ? (99.4708 * std::log(t) - 161.1196) : (288.1222 * std::pow(t - 60.0, -0.0755148));
    const f64 b = (t >= 66.0) ? 255.0 : (t <= 19.0 ? 0.0 : (138.5177 * std::log(t - 10.0) - 305.0448));
    const f64 norm[3] = {1.0, 0.9923379987829931, 0.9577215677125558};
    const f64 raw[3]  = {r, g, b};
    f64 lin[3]{};
    f64 peak = 1e-6;
    for (int i = 0; i < 3; ++i) {
        lin[i] = std::pow(std::clamp(raw[i], 0.0, 255.0) / 255.0, 2.2) / norm[i];
        peak = std::max(peak, lin[i]);
    }
    return {lin[0] / peak, lin[1] / peak, lin[2] / peak};
}

inline Vec3f kelvinToLinearRgb(f64 kelvin) {
    const auto c = lightTemperature(kelvin);
    return {static_cast<f32>(c.x), static_cast<f32>(c.y), static_cast<f32>(c.z)};
}

struct LightProfile {
    f64 energy, sharpness, halfAngle, flux;
};

inline constexpr f64 lightEnergyScale = std::numbers::pi * 1.8;
inline constexpr f64 lightFluxScale = 1.15;
inline constexpr f64 maxLightIntensity = std::numeric_limits<f32>::max() / (lightEnergyScale * lightFluxScale);
inline constexpr f64 maxLightPercent = 100.0 * maxLightIntensity;

// Scene intensity uses 1 for 100%. Raster lobes and finite solid angle
// emitters have different normalizations in Frame.
inline LightProfile projectLight(f64 intensity, f64 degrees) {
    constexpr auto pi = std::numbers::pi;
    const f64 energy = std::max(0.0, intensity) * lightEnergyScale;
    const f64 half = std::max(0.001, degrees) * pi / 360.0;
    return {energy, std::min(20000., 1.0067 / std::max(1e-6, 1 - std::cos(half))),
            std::clamp(half, 0.004, pi * 0.45), energy * lightFluxScale};
}

// Solid reserves a studio slot for every authored Infinite, even when disabled.
// The path tracer uses its own finite emitters and only counts enabled lights.
struct StudioLobe {
    Vec3d direction;
    f64 sharpness;
    Vec3d color;
    f64 energy;
};
static_assert(sizeof(StudioLobe) == sizeof(f64) * 8);

inline std::span<const StudioLobe> studioFillLights(u32 occupied = 0) {
    static const StudioLobe lights[]{
        {normalize(Vec3d{-1, .8, .1}), 56, {1, 1, 1}, 1.19657},
        {normalize(Vec3d{.7, .65, -.4}), 48, {1, 1, 1}, .62430},
        {normalize(Vec3d{.1, .85, 1}), 64, {1, 1, 1}, .91043},
    };
    return std::span{lights}.subspan(std::min<size_t>(occupied, std::size(lights)));
}

inline Mat4d infiniteLightFrame(u32 count) {
    const auto x = normalize((count & 1u) ? Vec3d{-0.7, -0.5, 0.4} : Vec3d{0.4, -0.65, -1.0});
    const auto z = normalize(cross(x, Vec3d{0,1,0}));
    const auto y = cross(z,x);
    Mat4d m{};
    m.m[0] = x.x; m.m[1] = x.y; m.m[2] = x.z;
    m.m[4] = y.x; m.m[5] = y.y; m.m[6] = y.z;
    m.m[8] = z.x; m.m[9] = z.y; m.m[10] = z.z;
    return m;
}

} // namespace frame
