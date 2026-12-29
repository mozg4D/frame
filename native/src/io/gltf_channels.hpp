#pragma once

#include "scene/material.hpp"

#include <compare>

namespace frame::gltf_channels {

// One local projection per shading vertex. Hard seams already have distinct
// normals, and authored UVs remain face-varying at the host boundary.
struct Projection {
    Mat4d inverse, normal;

    bool set(const Mat4d& frame) {
        if (!Mat4d::tryInverseAffine(frame, inverse)) return false;
        const auto lengths = frame.columnLengths();
        const auto scale = std::max({lengths.x, lengths.y, lengths.z});
        if (!(scale > 0) || !std::isfinite(scale)) return false;
        for (u32 i = 0; i < 3; ++i) for (u32 j = 0; j < 3; ++j)
            normal.m[j * 4 + i] = frame.m[i * 4 + j] / scale;
        return true;
    }

    bool uv(Vec3f position, Vec3f direction, Vec2f& out) const {
        const auto q = inverse.transformPoint({position.x, position.y, position.z});
        const auto n = normal.transformVector({direction.x, direction.y, direction.z});
        const auto x = std::abs(n.x), y = std::abs(n.y), z = std::abs(n.z);
        if (x >= y && x >= z) out = {f32((n.x < 0 ? q.z : -q.z) + .5), f32(.5 - q.y)};
        else if (y >= z) out = {f32(q.x + .5), f32((n.y < 0 ? -q.z : q.z) + .5)};
        else out = {f32((n.z < 0 ? -q.x : q.x) + .5), f32(.5 - q.y)};
        return std::isfinite(out.x) && std::isfinite(out.y);
    }
};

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
