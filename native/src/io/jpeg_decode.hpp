#pragma once

#include "core/types.hpp"

#include <span>
#include <vector>

namespace frame::io {

// Fast signature probe for JPEG SOI followed by a marker prefix (0xFF 0xD8 0xFF).
bool isJpegBytes(std::span<const u8> bytes) noexcept;

// Portable ITU-T T.81 (ISO/IEC 10918-1) 8-bit JPEG decoder -> 8-bit RGBA.
// Supports Baseline DCT (SOF0), Extended Sequential DCT (SOF1), and Progressive DCT (SOF2),
// 8-bit and 16-bit quantization tables (DQT), DC/AC Huffman tables (DHT), restart intervals
// (DRI/RST0..7), 1-component Grayscale, 3-component YCbCr and Adobe/RGB, 4-component Adobe
// YCCK/CMYK, arbitrary sampling factors (1..4) with smooth upsampling, and strict bounds +
// ExpansionBudget enforcement.
bool decodeJpegRgba8(std::span<const u8> bytes,
                     u32& outW,
                     u32& outH,
                     std::vector<u8>& outRgba,
                     u32 maxDim = 16384u);

} // namespace frame::io
