#pragma once

#include "core/types.hpp"

namespace frame::io {

// Borrows the input bytes until decoding completes. Dimensions and all scanline
// lengths have been checked before the caller allocates the destination.
struct RadianceImage {
    std::span<const u8> rows;
    u32 width, height;
    bool bottomUp;
};

std::optional<RadianceImage> inspectRadiance(std::span<const u8> bytes, u32 maxWidth = UINT32_MAX, u32 maxHeight = UINT32_MAX);
bool decodeRadiance(const RadianceImage& image, std::span<f32> rgba, u32 width, u32 height, f32 ceiling);

} // namespace frame::io
