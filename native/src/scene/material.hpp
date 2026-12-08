#pragma once

#include "core/math.hpp"
#include "core/types.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <string>
#include <vector>

namespace frame {

// Canonical Frame map slot order (matches index.html frameMapFields[0..7] byte-for-byte)
enum MaterialMapSlot : u32 {
    kMapColor      = 0,
    kMapOpacity    = 1,
    kMapEmission   = 2,
    kMapMetalRough = 3,
    kMapRough      = 4,
    kMapMetal      = 5,
    kMapNormal     = 6,
    kMapAo         = 7,
    kMapSlotCount  = 8,
};

// Raw texture asset stored inside SceneStore (WASM-clean: holds encoded PNG/JPEG/WebP bytes or path)
struct TextureAssetRecord {
    Guid128         uid{};
    std::string     path;
    std::vector<u8> encodedBytes; // Encoded PNG/JPEG/BMP/WebP bytes from HASH K::image
    u32             width  = 0;   // Optional cached decoded dimensions
    u32             height = 0;
};

// Canonical 20-parameter Frame Material (matches index.html frameMaterialKeys[0..19] & frameMaterialDefaults)
// Keys:
//   0:h (0..360)   1:s (0..100)  2:l (0..100)  3:emm (>=0)
//   4:rough (0..100) 5:metal (0..100) 6:opac (0..100 transparency!) 7:bump (>=0)
//   8:opacityChannel (0..4, def 4) 9:roughChannel (0..4, def 0)
//  10:metalChannel (0..4, def 0)  11:aoChannel (0..4, def 0)
//  12:alphaMode (0..3, def 0)     13:alphaCutoff (0..100, def 50)
//  14:aoStrength (0..100, def 100) 15:heightBump (>=0, def 0)
//  16:normalY (+1/-1, def 1)      17:ior (def 1.5)
//  18:sss (0..100, def 0)         19:sssRadius (def 1.0)
struct MaterialRecord {
    Guid128     uid{};
    std::string name = "Material";

    f64 h              = 0.0;
    f64 s              = 0.0;
    f64 l              = 50.0;
    f64 emm            = 0.0;
    f64 rough          = 50.0;
    f64 metal          = 0.0;
    f64 opac           = 0.0;   // Transparency % (0 = opaque, 100 = fully transparent)
    f64 bump           = 0.0;
    u32 opacityChannel = 4;     // 0=R, 1=G, 2=B, 3=A, 4=Luma*A
    u32 roughChannel   = 0;
    u32 metalChannel   = 0;
    u32 aoChannel      = 0;
    u32 alphaMode      = 0;     // 0=Auto, 1=Opaque, 2=Mask/Cutout, 3=Blend
    f64 alphaCutoff    = 50.0;  // 0..100
    f64 aoStrength     = 100.0; // 0..100
    f64 heightBump     = 0.0;   // >=0
    f64 normalY        = 1.0;   // +1 or -1
    f64 ior            = 1.5;
    f64 sss            = 0.0;   // 0..100
    f64 sssRadius      = 1.0;

    // 8 texture slots (indices into SceneStore::textureAssets(), kInvalidU32 if unbound)
    std::array<u32, kMapSlotCount>     mapAssets{
        kInvalidU32, kInvalidU32, kInvalidU32, kInvalidU32,
        kInvalidU32, kInvalidU32, kInvalidU32, kInvalidU32
    };
    std::array<Guid128, kMapSlotCount> mapGuids{};
    bool                               isRuntimeExternal = false; // FileInstance scoped material (not persisted as scene library!)

    static Vec3f hslToSrgb(f64 hDeg, f64 sPct, f64 lPct) {
        const f64 hh = std::fmod(std::fmod(hDeg, 360.0) + 360.0, 360.0) / 360.0;
        const f64 ss = std::clamp(sPct * 0.01, 0.0, 1.0);
        const f64 ll = std::clamp(lPct * 0.01, 0.0, 1.0);
        auto hue2rgb = [](f64 p, f64 q, f64 t) -> f64 {
            if (t < 0.0) t += 1.0;
            if (t > 1.0) t -= 1.0;
            if (t < 1.0 / 6.0) return p + (q - p) * 6.0 * t;
            if (t < 0.5) return q;
            if (t < 2.0 / 3.0) return p + (q - p) * (2.0 / 3.0 - t) * 6.0;
            return p;
        };
        f64 r = ll, g = ll, b = ll;
        if (ss > 1e-6) {
            const f64 q = ll < 0.5 ? ll * (1.0 + ss) : ll + ss - ll * ss;
            const f64 p = 2.0 * ll - q;
            r = hue2rgb(p, q, hh + 1.0 / 3.0);
            g = hue2rgb(p, q, hh);
            b = hue2rgb(p, q, hh - 1.0 / 3.0);
        }
        return {static_cast<f32>(r), static_cast<f32>(g), static_cast<f32>(b)};
    }

    static Vec3f hslToLinear(f64 hDeg, f64 sPct, f64 lPct) {
        const Vec3f srgb = hslToSrgb(hDeg, sPct, lPct);
        return {
            std::pow(std::max(srgb.x, 0.0f), 2.2f),
            std::pow(std::max(srgb.y, 0.0f), 2.2f),
            std::pow(std::max(srgb.z, 0.0f), 2.2f)
        };
    }

    u32 previewRgba8() const {
        const Vec3f rgb = hslToSrgb(h, s, l);
        const f32 a = static_cast<f32>(1.0 - std::clamp(opac * 0.01, 0.0, 1.0));
        return packRgba8Float(rgb.x, rgb.y, rgb.z, a);
    }

    std::array<f64, 20> toParamsArray() const {
        return {
            h, s, l, emm,
            rough, metal, opac, bump,
            static_cast<f64>(opacityChannel),
            static_cast<f64>(roughChannel),
            static_cast<f64>(metalChannel),
            static_cast<f64>(aoChannel),
            static_cast<f64>(alphaMode),
            alphaCutoff, aoStrength, heightBump,
            normalY, ior, sss, sssRadius
        };
    }

    void applyParamsArray(std::span<const f64> p) {
        auto get = [&](size_t i, f64 def) -> f64 {
            return (i < p.size() && std::isfinite(p[i])) ? p[i] : def;
        };
        h              = std::clamp(get(0, 0.0), 0.0, 360.0);
        s              = std::clamp(get(1, 0.0), 0.0, 100.0);
        l              = std::clamp(get(2, 50.0), 0.0, 100.0);
        emm            = std::max(0.0, get(3, 0.0));
        rough          = std::clamp(get(4, 50.0), 0.0, 100.0);
        metal          = std::clamp(get(5, 0.0), 0.0, 100.0);
        opac           = std::clamp(get(6, 0.0), 0.0, 100.0);
        bump           = std::max(0.0, get(7, 0.0));
        opacityChannel = static_cast<u32>(std::clamp(std::lround(get(8, 4.0)), 0l, 4l));
        roughChannel   = static_cast<u32>(std::clamp(std::lround(get(9, 0.0)), 0l, 4l));
        metalChannel   = static_cast<u32>(std::clamp(std::lround(get(10, 0.0)), 0l, 4l));
        aoChannel      = static_cast<u32>(std::clamp(std::lround(get(11, 0.0)), 0l, 4l));
        alphaMode      = static_cast<u32>(std::clamp(std::lround(get(12, 0.0)), 0l, 3l));
        alphaCutoff    = std::clamp(get(13, 50.0), 0.0, 100.0);
        aoStrength     = std::clamp(get(14, 100.0), 0.0, 100.0);
        heightBump     = std::max(0.0, get(15, 0.0));
        normalY        = get(16, 1.0) < 0.0 ? -1.0 : 1.0;
        if (p.size() == 21u) {
            // Legacy 21-slot material record: [0..16, translucency(0..100), ior(1..4), sss(0..100), sssRadius]
            const f64 trans = std::clamp(get(17, 0.0), 0.0, 100.0);
            ior             = std::clamp(get(18, 1.5), 1.0, 4.0);
            sss             = std::clamp(std::max(get(19, 0.0), std::min(100.0, trans * 2.0)), 0.0, 100.0);
            sssRadius       = std::clamp(get(20, 1.0), 0.001, 1e6);
        } else {
            ior            = std::clamp(get(17, 1.5), 1.0, 4.0);
            sss            = std::clamp(get(18, 0.0), 0.0, 100.0);
            sssRadius      = std::clamp(get(19, 1.0), 0.001, 1e6);
        }
    }
};

// 128-byte (8 x float4) GPU Material record matching shaders/common.slang GpuMaterial byte-for-byte.
struct alignas(16) GpuMaterial {
    Vec4f baseColorAndEmissive{0.5f, 0.5f, 0.5f, 0.0f}; // rgb = linear albedo, w = emissive (emm/100)
    Vec4f surfaceParams{0.5f, 0.0f, 1.0f, 0.0f};        // x = rough, y = metal, z = alpha/opacity (1 - opac/100), w = bump/100
    Vec4f opticalParams{1.5f, 0.0f, 1.0f, 1.0f};        // x = ior, y = sss/100, z = sssRadius, w = aoStrength/100
    Vec4f alphaNormalParams{0.0f, 0.5f, 0.0f, 1.0f};    // x = alphaMode, y = alphaCutoff/100, z = heightBump/100, w = normalY
    u32   mapSrv0[4]{kInvalidU32, kInvalidU32, kInvalidU32, kInvalidU32}; // color, opacity, emission, metalRough
    u32   mapSrv1[4]{kInvalidU32, kInvalidU32, kInvalidU32, kInvalidU32}; // rough, metal, normal, ao
    u32   channels[4]{4u, 0u, 0u, 0u};                                    // opacityCh, roughCh, metalCh, aoCh
    u32   flags[4]{0u, 0u, 0u, 0u};                                       // [0] bit0=hasAnyMap
};
static_assert(sizeof(GpuMaterial) == 128);

} // namespace frame
