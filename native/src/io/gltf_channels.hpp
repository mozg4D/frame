#pragma once

#include "scene/material.hpp"

#include <compare>

namespace frame::gltf_channels {

// Each image uses at most three input textures. A direct link preserves its
// encoded bytes. Other recipes combine decoded RGBA8 pixels in the export copy.
enum Kind : u32 { Direct, ReplaceAlpha, MultiplyAlpha, Orm, Occlusion, FlipGreen, Derive, DeriveFlipped };
struct Image {
    u32 op = Direct;
    std::array<u32, 3> src{kInvalidU32, kInvalidU32, kInvalidU32};
    auto operator<=>(const Image&) const = default;
    u32 kind() const { return op & 15; }
};

struct Plan {
    Image color, metalRough, occlusion, normal;
    u32 alphaMode;
};

inline Plan plan(const MaterialRecord& m, bool cubic, bool autoAlpha) {
    const auto& map = m.mapAssets;
    const auto color = map[kMapColor], opacity = map[kMapOpacity], ao = map[kMapAo];
    const auto rough = map[kMapRough], metal = map[kMapMetal], normal = map[kMapNormal];
    Plan p;
    p.color.src[0] = color;
    if (opacity != kInvalidU32 && !(opacity == color && m.opacityChannel == 3)) {
        const auto mode = color == kInvalidU32 || m.alphaMode == 1 ? ReplaceAlpha : MultiplyAlpha;
        p.color = {mode | (m.opacityChannel << 4), {color, opacity, kInvalidU32}};
    }
    if (rough == kInvalidU32 && metal == kInvalidU32) p.metalRough.src[0] = map[kMapMetalRough];
    else if (rough == metal && m.roughChannel == 1 && m.metalChannel == 2) p.metalRough.src[0] = rough;
    else p.metalRough = {Orm | (m.aoChannel << 4) | (m.roughChannel << 8) | (m.metalChannel << 12), {ao, rough, metal}};
    p.occlusion.src[0] = ao;
    if (ao != kInvalidU32 && m.aoChannel != 0) {
        p.occlusion.op = Occlusion | (m.aoChannel << 4);
        if (p.metalRough.kind() == Orm) p.occlusion = p.metalRough;
    }
    p.normal.src[0] = normal;
    if (normal != kInvalidU32) p.normal.op = (m.normalY == -1) != cubic ? FlipGreen : Direct;
    else if (color != kInvalidU32 && m.bump > 0) {
        p.normal.src[0] = color;
        p.normal.op = cubic ? DeriveFlipped : Derive;
    }
    p.alphaMode = m.alphaMode == 2 ? 2 : opacity != kInvalidU32 || m.opac > 0 ||
        (m.alphaMode != 1 && autoAlpha) || m.alphaMode == 3 ? 3 : 1;
    return p;
}

inline u8 channel(const u8* rgba, u32 index) {
    return index < 4 ? rgba[index] : static_cast<u8>(
        (.299 * rgba[0] + .587 * rgba[1] + .114 * rgba[2]) * rgba[3] / 255 + .5);
}

// Incoming sources are processed in RGB order. A repeated source can fill
// several lanes at once. Initial destination is white, including alpha.
inline void write(u8* out, const u8* in, u32 op, u32 lanes) {
    switch (op & 15) {
    case ReplaceAlpha:
    case MultiplyAlpha:
        if (lanes & 1) {
            std::copy_n(in, 3, out);
            out[3] = (op & 15) == MultiplyAlpha ? in[3] : 255;
        }
        if (lanes & 2) out[3] = static_cast<u8>((out[3] * channel(in, op >> 4) + 127) / 255);
        break;
    case Orm:
    case Occlusion:
        for (u32 k = 0; k < 3; ++k) if (lanes & (1u << k)) out[k] = channel(in, (op >> (4 + 4 * k)) & 15);
        break;
    default:
        std::copy_n(in, 4, out);
        if ((op & 15) == FlipGreen || (op & 15) == DeriveFlipped) out[1] = 255 - out[1];
    }
}

} // namespace frame::gltf_channels
