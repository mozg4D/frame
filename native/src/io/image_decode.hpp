#pragma once

#include "core/types.hpp"

#include <span>
#include <vector>

namespace frame::io {

struct DecodedRgba8 {
    u32             width  = 0;
    u32             height = 0;
    std::vector<u8> pixels; // 4 * width * height RGBA8
};

// Fast signature probes (zero allocations).
bool isPngBytes(std::span<const u8> bytes) noexcept;
bool isBmpBytes(std::span<const u8> bytes) noexcept;

// Portable RFC 2083 PNG decoder -> 8-bit RGBA.
// Supports all color types (0, 2, 3, 4, 6), valid bit depths (1/2/4/8/16),
// PLTE and tRNS chunks, all 5 scanline filters, and non-interlaced + Adam7 images.
// Reuses frame::io::rawDeflateDecompress and enforces maxDim + ExpansionBudget.
bool decodePngRgba8(std::span<const u8> bytes,
                    u32& outW,
                    u32& outH,
                    std::vector<u8>& outRgba,
                    u32 maxDim = 16384u);

// Portable Windows BMP decoder -> 8-bit RGBA.
// Supports uncompressed BI_RGB (24-bit BGR, 32-bit BGRA/BGRX, top-down and bottom-up)
// and 32-bit BI_BITFIELDS / BI_ALPHABITFIELDS with strict bounds + ExpansionBudget checks.
bool decodeBmpRgba8(std::span<const u8> bytes,
                    u32& outW,
                    u32& outH,
                    std::vector<u8>& outRgba,
                    u32 maxDim = 16384u);

} // namespace frame::io
