#include "io/radiance.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <vector>

namespace frame::io {
namespace {

using Bytes = std::span<const u8>;

std::string_view line(Bytes& bytes) {
    if (bytes.empty()) return {};
    const std::string_view data(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    const auto n = data.find('\n');
    auto text = data.substr(0, n);
    bytes = n == data.npos ? Bytes{} : bytes.subspan(n + 1);
    if (text.ends_with('\r')) text.remove_suffix(1);
    return text;
}

std::string_view word(std::string_view& text) {
    const auto first = text.find_first_not_of(" \t");
    if (first == text.npos) return {};
    text.remove_prefix(first);
    const auto part = text.substr(0, text.find_first_of(" \t"));
    text.remove_prefix(part.size());
    return part;
}

bool dimension(std::string_view part, u32 limit, u32& value) {
    if (part.empty()) return false;
    const auto end = part.data() + part.size();
    const auto parsed = std::from_chars(part.data(), end, value);
    return parsed.ec == std::errc{} && parsed.ptr == end && value && value <= limit;
}

// A null row validates and advances over a compressed scanline without expanding it.
bool components(Bytes& bytes, u32 width, u8* row) {
    for (u32 c = 0; c < 4; ++c) {
        for (u32 x = 0; x < width;) {
            if (bytes.empty()) return false;
            const u32 code = bytes.front();
            bytes = bytes.subspan(1);
            const bool repeat = code > 128;
            const u32 n = repeat ? code - 128 : code;
            const u32 stored = repeat ? 1u : n;
            if (!n || n > width - x || stored > bytes.size()) return false;
            if (row) {
                for (u32 i = 0; i < n; ++i)
                    row[(x + i) * 4 + c] = bytes[repeat ? 0 : i];
            }
            bytes = bytes.subspan(stored);
            x += n;
        }
    }
    return true;
}

// Use the center of each output pixel, matching the WebGPU camera sampler.
u32 sourcePixel(u32 dst, u32 input, u32 output) {
    return input == output ? dst : static_cast<u32>((u64(dst) * input + input / 2) / output);
}

bool scanlines(const RadianceImage& image, f32* dst, u32 width, u32 height, f32 ceiling) {
    Bytes bytes = image.rows;
    const u64 rowBytes = u64(image.width) * 4;
    std::vector<u8> scratch;
    u32 written = 0;
    for (u32 y = 0; y < image.height; ++y) {
        if (bytes.size() < 4) return false;
        const bool pending = written < height;
        const u32 outY = pending && image.bottomUp ? height - 1 - written : written;
        const u32 srcY = image.bottomUp ? image.height - 1 - y : y;
        const bool take = pending && sourcePixel(outY, image.height, height) == srcY;
        const u8* row = bytes.data();
        if (image.width <= 0x7fff && row[0] == 2 && row[1] == 2 && row[2] < 128) {
            if ((static_cast<u32>(row[2]) << 8 | row[3]) != image.width) return false;
            bytes = bytes.subspan(4);
            if (take && scratch.empty()) scratch.resize(static_cast<size_t>(rowBytes));
            if (!components(bytes, image.width, take ? scratch.data() : nullptr)) return false;
            row = scratch.data();
        } else {
            if (bytes.size() < rowBytes) return false;
            bytes = bytes.subspan(static_cast<size_t>(rowBytes));
        }
        if (!take) continue;
        f32* out = dst + static_cast<size_t>(outY) * width * 4;
        for (u32 x = 0; x < width; ++x) {
            const u8* p = row + size_t{4} * sourcePixel(x, image.width, width);
            const f32 scale = p[3] ? std::ldexp(1.0f, int(p[3]) - 136) : 0.0f;
            for (u32 c = 0; c < 3; ++c) out[c] = std::min(ceiling, p[c] * scale);
            out[3] = 1.0f;
            out += 4;
        }
        ++written;
    }
    return written == height;
}

} // namespace

std::optional<RadianceImage> inspectRadiance(Bytes bytes, u32 maxWidth, u32 maxHeight) {
    const auto magic = line(bytes);
    if (magic != "#?RADIANCE" && magic != "#?RGBE") return {};
    for (;;) {
        const auto item = line(bytes);
        if (item.empty()) break;
        if (item.starts_with("FORMAT=") && item != "FORMAT=32-bit_rle_rgbe") return {};
    }
    auto size = line(bytes);
    const auto y = word(size);
    u32 w, h;
    if ((y != "-Y" && y != "+Y") || !dimension(word(size), maxHeight, h) ||
        word(size) != "+X" || !dimension(word(size), maxWidth, w) || !word(size).empty())
        return {};
    RadianceImage image{bytes, w, h, y == "+Y"};
    if (!scanlines(image, nullptr, 0, 0, 0)) return {};
    return image;
}

bool decodeRadiance(const RadianceImage& image, std::span<f32> rgba, u32 width, u32 height, f32 ceiling) {
    if (!width || !height || width > image.width || height > image.height ||
        rgba.size() % 4 || rgba.size() / 4 != u64(width) * height)
        return false;
    return scanlines(image, rgba.data(), width, height, ceiling);
}

} // namespace frame::io
