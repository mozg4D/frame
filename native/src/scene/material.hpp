#pragma once

#include "core/math.hpp"
#include "../../shaders/shared/frame_color.h"
#include "core/types.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <string>
#include <string_view>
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

// ARM and ORM are map tokens. Substrings such as the end of "warm" are ordinary names.
inline bool isPackedMaterialMap(std::string_view name) noexcept {
    constexpr std::string_view separators = "_. -";
    while (!name.empty()) {
        const auto end = name.find_first_of(separators);
        const auto token = name.substr(0, end);
        if (token.size() == 3 && (token[0] == 'A' || token[0] == 'a' || token[0] == 'O' || token[0] == 'o') &&
            (token[1] == 'R' || token[1] == 'r') && (token[2] == 'M' || token[2] == 'm')) return true;
        if (end == name.npos) break;
        name.remove_prefix(end + 1);
    }
    return false;
}

struct MaterialMapEdit {
    u32 channel = kInvalidU32;
    bool packed = false, uv = false, load = false, alpha = false, initNormal = true;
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
//  14:aoStrength (0..100, def 100) 15:heightBump (signed, def 0)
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
    f64 heightBump     = 0.0;   // Signed strength (%)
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

    static bool hasAlpha(std::span<const u8> rgba) {
        for (size_t i = 3; i < rgba.size(); i += 4) if (rgba[i] != 255) return true;
        return false;
    }

    static auto channelField(auto& material, u32 slot) -> decltype(&material.roughChannel) {
        switch (slot) {
        case kMapOpacity: return &material.opacityChannel;
        case kMapRough: return &material.roughChannel;
        case kMapMetal: return &material.metalChannel;
        case kMapAo: return &material.aoChannel;
        default: return nullptr;
        }
    }

    u32 mapChannel(u32 slot) const {
        const auto* field = channelField(*this, slot);
        return field ? *field : kInvalidU32;
    }

    bool setMapChannel(u32 slot, u32 channel) {
        auto* field = channelField(*this, slot);
        if (!field || channel > 4 || *field == channel) return false;
        *field = channel;
        return true;
    }

    u32 textureIndex(u32 slot) const noexcept {
        if (slot >= kMapSlotCount) return kInvalidU32;
        return (slot == kMapRough || slot == kMapMetal) && mapAssets[slot] == kInvalidU32
             ? mapAssets[kMapMetalRough] : mapAssets[slot];
    }

    // WASM supplies local tokens for JS references. Desktop also retains the image UID.
    bool editMap(u32 slot, u32 image, Guid128 guid = {}, MaterialMapEdit op = {}) {
        if (slot >= kMapSlotCount) return false;
        bool changed = false;
        auto set = [&](auto& dst, const auto& src) {
            if (dst != src) { dst = src; changed = true; }
        };
        auto bind = [&](u32 target, u32 asset = kInvalidU32, Guid128 uid = {}) {
            set(mapAssets[target], asset);
            set(mapGuids[target], uid);
        };
        if (image != kInvalidU32 && op.packed) {
            bind(kMapRough, image, guid); set(roughChannel, 1u);
            bind(kMapMetal, image, guid); set(metalChannel, 2u);
            if (op.uv) { bind(kMapAo, image, guid); set(aoChannel, 0u); }
            bind(kMapMetalRough);
            return changed;
        }
        if ((slot == kMapRough || slot == kMapMetal) && mapAssets[kMapMetalRough] != kInvalidU32) {
            for (const u32 target : {kMapRough, kMapMetal}) if (mapAssets[target] == kInvalidU32) {
                bind(target, mapAssets[kMapMetalRough], mapGuids[kMapMetalRough]);
                setMapChannel(target, target == kMapRough ? 1u : 2u);
            }
            bind(kMapMetalRough);
        }
        const bool shared = mapAssets[kMapColor] != kInvalidU32 && mapAssets[kMapColor] == mapAssets[kMapOpacity];
        if (image == kInvalidU32) {
            if (shared && opacityChannel == 3u) {
                if (slot == kMapOpacity) set(alphaMode, 1u);
                if (slot == kMapColor) bind(kMapOpacity);
            }
            bind(slot);
            return changed;
        }
        // A reused image preserves target settings. A fresh load initializes
        // the slot and may link the color alpha without replacing a separate mask.
        if (slot == kMapColor && op.load) {
            set(alphaMode, 0u);
            if (op.alpha && (shared || mapAssets[kMapOpacity] == kInvalidU32)) {
                bind(kMapOpacity, image, guid);
                set(opacityChannel, 3u);
            } else if (shared) bind(kMapOpacity);
        }
        if (slot == kMapNormal && op.initNormal && !bump && (op.load || mapAssets[slot] == kInvalidU32))
            set(bump, 100.);
        if (op.channel == kInvalidU32 && op.load) op.channel = slot == kMapOpacity ? 4u : 0u;
        bind(slot, image, guid);
        return setMapChannel(slot, op.channel) || changed;
    }

    static Vec3f hslToSrgb(f64 hDeg, f64 sPct, f64 lPct) {
        const auto v = color::frameHslToSrgb(hDeg, sPct, lPct);
        return {static_cast<f32>(v.x), static_cast<f32>(v.y), static_cast<f32>(v.z)};
    }
    static Vec3d hslLinearChannels(f64 hDeg, f64 sPct, f64 lPct) {
        const auto v = color::frameHslToSrgb(hDeg, sPct, lPct);
        auto linear = [](f64 c) { return std::pow(std::max(c, 0.), 2.2); };
        return {linear(v.x), linear(v.y), linear(v.z)};
    }
    static Vec3f hslToLinear(f64 hDeg, f64 sPct, f64 lPct) {
        const auto v = hslLinearChannels(hDeg, sPct, lPct);
        return {static_cast<f32>(v.x), static_cast<f32>(v.y), static_cast<f32>(v.z)};
    }

    bool needsRelief() const { return bump != 0. || heightBump != 0.; }

    u32 previewRgba8() const {
        const Vec3f rgb = hslToSrgb(h, s, l);
        const f32 a = static_cast<f32>(1.0 - std::clamp(opac * 0.01, 0.0, 1.0));
        return packRgba8Float(rgb.x, rgb.y, rgb.z, a);
    }

    // The authoring record stores percentages as doubles. The GPU consumes
    // normalized Float32 strengths and an unscaled mean free path in mm.
    static constexpr f64 maxRadius = std::numeric_limits<f32>::max();
    static constexpr f64 minRadius = std::numeric_limits<f32>::denorm_min();
    static constexpr f64 maxStrength = 100.0 * maxRadius;

    struct Scalar {
        f64 MaterialRecord::* member = nullptr;
        f64 min = 0.0;
        f64 max = 100.0;
    };
    static Scalar scalar(std::string_view key) {
        if (key == "h" || key == "hue") return {&MaterialRecord::h, 0, 360};
        if (key == "s" || key == "saturation") return {&MaterialRecord::s};
        if (key == "l" || key == "lightness") return {&MaterialRecord::l};
        if (key == "emm" || key == "emission") return {&MaterialRecord::emm, 0, maxStrength};
        if (key == "rough" || key == "roughness") return {&MaterialRecord::rough};
        if (key == "metal" || key == "metallic") return {&MaterialRecord::metal};
        if (key == "opac" || key == "opacity") return {&MaterialRecord::opac};
        if (key == "bump") return {&MaterialRecord::bump, 0, maxStrength};
        if (key == "heightBump") return {&MaterialRecord::heightBump, -maxStrength, maxStrength};
        if (key == "sss") return {&MaterialRecord::sss};
        if (key == "sssRadius") return {&MaterialRecord::sssRadius, minRadius, maxRadius};
        if (key == "ior") return {&MaterialRecord::ior, 1, 4};
        if (key == "aoStrength") return {&MaterialRecord::aoStrength};
        if (key == "alphaCutoff") return {&MaterialRecord::alphaCutoff};
        return {};
    }
    bool setNumber(std::string_view key, f64 value) {
        if (!std::isfinite(value)) return false;
        if (auto field = scalar(key); field.member) {
            if (value < field.min || value > field.max) return false;
            this->*field.member = value;
            return true;
        }
        if (key == "normalY" && std::abs(value) == 1) { normalY = value; return true; }
        if (std::trunc(value) != value || value < 0 || value > 4) return false;
        const auto index = static_cast<u32>(value);
        if (key == "alphaMode" && index <= 2) alphaMode = index;
        else if (key == "opacityChannel") opacityChannel = index;
        else if (key == "roughChannel") roughChannel = index;
        else if (key == "metalChannel") metalChannel = index;
        else if (key == "aoChannel") aoChannel = index;
        else return false;
        return true;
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

    // Only callers that own the generated placeholder can omit it. An
    // authored UID is meaningful even for a byte-identical first row.
    static bool omitGeneratedDefault(std::string_view label, std::span<const f64> params,
                                     bool mapped, bool referenced, bool animated) {
        return !mapped && !referenced && !animated && label == "Default" &&
               std::ranges::equal(params, MaterialRecord{}.toParamsArray());
    }

    bool omitGeneratedDefault(bool referenced = false, bool animated = false) const {
        const MaterialRecord defaults{};
        return omitGeneratedDefault(name, toParamsArray(),
                                    mapAssets != defaults.mapAssets || mapGuids != defaults.mapGuids, referenced, animated);
    }

    bool applyParamsArray(std::span<const f64> p) {
        auto get = [&](size_t i, f64 def) -> f64 {
            return (i < p.size() && std::isfinite(p[i])) ? p[i] : def;
        };
        const f64 path = get(p.size() == 21u ? 20 : 19, 1.0);
        if (get(3, 0.0) > maxStrength || get(7, 0.0) > maxStrength ||
            std::abs(get(15, 0.0)) > maxStrength || path > maxRadius) return false;
        h              = std::clamp(get(0, 0.0), 0.0, 360.0);
        s              = std::clamp(get(1, 0.0), 0.0, 100.0);
        l              = std::clamp(get(2, 50.0), 0.0, 100.0);
        emm            = std::max(0.0, get(3, 0.0));
        rough          = std::clamp(get(4, 50.0), 0.0, 100.0);
        metal          = std::clamp(get(5, 0.0), 0.0, 100.0);
        opac           = std::clamp(get(6, 0.0), 0.0, 100.0);
        bump           = std::max(0.0, get(7, 0.0));
        opacityChannel = static_cast<u32>(std::round(std::clamp(get(8, 4.0), 0.0, 4.0)));
        roughChannel   = static_cast<u32>(std::round(std::clamp(get(9, 0.0), 0.0, 4.0)));
        metalChannel   = static_cast<u32>(std::round(std::clamp(get(10, 0.0), 0.0, 4.0)));
        aoChannel      = static_cast<u32>(std::round(std::clamp(get(11, 0.0), 0.0, 4.0)));
        alphaMode      = static_cast<u32>(std::round(std::clamp(get(12, 0.0), 0.0, 3.0)));
        alphaCutoff    = std::clamp(get(13, 50.0), 0.0, 100.0);
        aoStrength     = std::clamp(get(14, 100.0), 0.0, 100.0);
        heightBump     = get(15, 0.0);
        normalY        = get(16, 1.0) < 0.0 ? -1.0 : 1.0;
        if (p.size() == 21u) {
            // Legacy 21-slot material record: [0..16, translucency(0..100), ior(1..4), sss(0..100), sssRadius]
            const f64 trans = std::clamp(get(17, 0.0), 0.0, 100.0);
            ior             = std::clamp(get(18, 1.5), 1.0, 4.0);
            sss             = std::clamp(std::max(get(19, 0.0), std::min(100.0, trans * 2.0)), 0.0, 100.0);
        } else {
            ior            = std::clamp(get(17, 1.5), 1.0, 4.0);
            sss            = std::clamp(get(18, 0.0), 0.0, 100.0);
        }
        sssRadius = std::max(minRadius, path);
        return true;
    }
};

// FrameHash treats both legacy placeholder colors as unbound. Explicit
// inline colors and PBR bytes remain usable without a material library.
inline constexpr u32 kUnboundColor = packRgba8(128, 128, 128, 255);
inline constexpr u8 kUnboundRoughness = 115, kUnboundMetallic = 20;
constexpr bool isUnboundAppearance(u32 color, u8 rough, u8 metal, u8 type) {
    return !type && rough == kUnboundRoughness && metal == kUnboundMetallic &&
           (color == kUnboundColor || color == packRgba8(185, 195, 210, 255));
}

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

    // Both hosts bind images after packing the same authored parameters.
    static GpuMaterial from(const MaterialRecord& m) {
        GpuMaterial out;
        const auto rgb = MaterialRecord::hslToLinear(m.h, m.s, m.l);
        auto scalar = [](f64 x) { return static_cast<f32>(x / 100.); };
        out.baseColorAndEmissive = {rgb.x, rgb.y, rgb.z, scalar(m.emm)};
        out.surfaceParams = {scalar(m.rough), scalar(m.metal), static_cast<f32>(1. - m.opac / 100.), scalar(m.bump)};
        out.opticalParams = {static_cast<f32>(m.ior), scalar(m.sss), static_cast<f32>(m.sssRadius), scalar(m.aoStrength)};
        out.alphaNormalParams = {static_cast<f32>(m.alphaMode), scalar(m.alphaCutoff), scalar(m.heightBump), static_cast<f32>(m.normalY)};
        out.channels[0] = m.opacityChannel;
        out.channels[1] = m.roughChannel;
        out.channels[2] = m.metalChannel;
        out.channels[3] = m.aoChannel;
        return out;
    }
};
static_assert(sizeof(GpuMaterial) == 128);

} // namespace frame
