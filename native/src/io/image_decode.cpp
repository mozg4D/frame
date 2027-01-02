#include "io/image_decode.hpp"

#include "core/expansion_budget.hpp"
#include "io/gzip_codec.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <limits>
#if defined(__cpp_exceptions)
#include <new>
#include <stdexcept>
#endif

namespace frame::io {
namespace {

constexpr std::array<u8, 8> kPngSignature = {0x89u, 0x50u, 0x4Eu, 0x47u, 0x0Du, 0x0Au, 0x1Au, 0x0Au};
constexpr u32 kPngMaxChunkLength = 0x7FFFFFFFu;

constexpr u16 readBe16(const u8* p) noexcept {
    return static_cast<u16>((static_cast<u32>(p[0]) << 8) | static_cast<u32>(p[1]));
}

constexpr u32 readBe32(const u8* p) noexcept {
    return (static_cast<u32>(p[0]) << 24) |
           (static_cast<u32>(p[1]) << 16) |
           (static_cast<u32>(p[2]) << 8)  |
            static_cast<u32>(p[3]);
}

constexpr u16 readLe16(const u8* p) noexcept {
    return static_cast<u16>(static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8));
}

constexpr u32 readLe32(const u8* p) noexcept {
    return static_cast<u32>(p[0]) |
          (static_cast<u32>(p[1]) << 8) |
          (static_cast<u32>(p[2]) << 16) |
          (static_cast<u32>(p[3]) << 24);
}

constexpr i32 readLeI32(const u8* p) noexcept {
    return static_cast<i32>(readLe32(p));
}

constexpr bool checkedAddU64(u64 a, u64 b, u64& out) noexcept {
    if (a > std::numeric_limits<u64>::max() - b) return false;
    out = a + b;
    return true;
}

constexpr bool checkedMulU64(u64 a, u64 b, u64& out) noexcept {
    if (a != 0ull && b > std::numeric_limits<u64>::max() / a) return false;
    out = a * b;
    return true;
}

constexpr u32 makeChunkTag(char a, char b, char c, char d) noexcept {
    return (static_cast<u32>(static_cast<u8>(a)) << 24) |
           (static_cast<u32>(static_cast<u8>(b)) << 16) |
           (static_cast<u32>(static_cast<u8>(c)) << 8)  |
            static_cast<u32>(static_cast<u8>(d));
}

constexpr u32 kTagIHDR = makeChunkTag('I', 'H', 'D', 'R');
constexpr u32 kTagPLTE = makeChunkTag('P', 'L', 'T', 'E');
constexpr u32 kTagtRNS = makeChunkTag('t', 'R', 'N', 'S');
constexpr u32 kTagIDAT = makeChunkTag('I', 'D', 'A', 'T');
constexpr u32 kTagIEND = makeChunkTag('I', 'E', 'N', 'D');

constexpr bool isAsciiLetter(u8 c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

u32 adler32(std::span<const u8> data) noexcept {
    constexpr u32 kMod = 65521u;
    constexpr size_t kNMax = 5552u;
    u32 s1 = 1u;
    u32 s2 = 0u;
    size_t i = 0;
    while (i < data.size()) {
        const size_t n = std::min(kNMax, data.size() - i);
        for (size_t k = 0; k < n; ++k) {
            s1 += data[i + k];
            s2 += s1;
        }
        s1 %= kMod;
        s2 %= kMod;
        i += n;
    }
    return (s2 << 16) | s1;
}

bool decodeZlibStream(std::span<const u8> zbytes, std::vector<u8>& out, u64 expectedBytes) {
    out.clear();
    if (zbytes.size() < 6u) return false;
    const u8 cmf = zbytes[0];
    const u8 flg = zbytes[1];
    if ((cmf & 0x0Fu) != 8u) return false; // CM must be DEFLATE (8)
    if ((cmf >> 4) > 7u) return false;     // CINFO <= 7 (32 KiB window)
    if (((static_cast<u32>(cmf) << 8) | static_cast<u32>(flg)) % 31u != 0u) return false;
    if ((flg & 0x20u) != 0u) return false; // FDICT preset dictionary is forbidden in PNG

    const auto deflatePayload = zbytes.subspan(2u, zbytes.size() - 6u);
    const u32 expectedAdler = readBe32(zbytes.data() + zbytes.size() - 4u);

    // Reserve a modest input-proportional hint so malformed headers cannot force
    // a huge upfront allocation before rawDeflateDecompress detects truncation.
    const u64 hint = std::min<u64>(expectedBytes, std::max<u64>(static_cast<u64>(zbytes.size()) * 4ull, 65536ull));
    if (hint <= out.max_size()) out.reserve(static_cast<size_t>(hint));

    if (!rawDeflateDecompress(deflatePayload, out, expectedBytes, nullptr)) return false;
    if (out.size() != expectedBytes) {
        out.clear();
        return false;
    }
    if (adler32(out) != expectedAdler) {
        out.clear();
        return false;
    }
    return true;
}

u8 paethPredictor(u8 a, u8 b, u8 c) noexcept {
    const int ia = static_cast<int>(a);
    const int ib = static_cast<int>(b);
    const int ic = static_cast<int>(c);
    const int p  = ia + ib - ic;
    const int pa = std::abs(p - ia);
    const int pb = std::abs(p - ib);
    const int pc = std::abs(p - ic);
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

bool unfilterScanline(u8 filterType, u8* cur, const u8* prev, size_t rowStride, u32 filterBpp) noexcept {
    const size_t bpp = std::min<size_t>(filterBpp, rowStride);
    switch (filterType) {
        case 0u: // None
            return true;
        case 1u: // Sub
            for (size_t i = bpp; i < rowStride; ++i) {
                cur[i] = static_cast<u8>(cur[i] + cur[i - filterBpp]);
            }
            return true;
        case 2u: // Up
            if (prev) {
                for (size_t i = 0; i < rowStride; ++i) {
                    cur[i] = static_cast<u8>(cur[i] + prev[i]);
                }
            }
            return true;
        case 3u: // Average
            if (!prev) {
                for (size_t i = bpp; i < rowStride; ++i) {
                    cur[i] = static_cast<u8>(cur[i] + (cur[i - filterBpp] >> 1));
                }
            } else {
                for (size_t i = 0; i < bpp; ++i) {
                    cur[i] = static_cast<u8>(cur[i] + (prev[i] >> 1));
                }
                for (size_t i = bpp; i < rowStride; ++i) {
                    const u32 avg = (static_cast<u32>(cur[i - filterBpp]) + static_cast<u32>(prev[i])) >> 1;
                    cur[i] = static_cast<u8>(cur[i] + avg);
                }
            }
            return true;
        case 4u: // Paeth
            if (!prev) {
                // paethPredictor(a, 0, 0) == a for all a in [0, 255].
                for (size_t i = bpp; i < rowStride; ++i) {
                    cur[i] = static_cast<u8>(cur[i] + cur[i - filterBpp]);
                }
            } else {
                // paethPredictor(0, b, 0) == b for all b in [0, 255].
                for (size_t i = 0; i < bpp; ++i) {
                    cur[i] = static_cast<u8>(cur[i] + prev[i]);
                }
                for (size_t i = bpp; i < rowStride; ++i) {
                    cur[i] = static_cast<u8>(cur[i] + paethPredictor(cur[i - filterBpp], prev[i], prev[i - filterBpp]));
                }
            }
            return true;
        default:
            return false;
    }
}

constexpr u8 sample16To8(u16 v) noexcept {
    return static_cast<u8>(v >> 8);
}

struct PngDecodeContext {
    u32 width = 0;
    u32 height = 0;
    u8 bitDepth = 0;
    u8 colorType = 0;
    u8 channels = 0;
    u8 interlace = 0;
    u32 paletteCount = 0;
    std::array<u8, 256u * 3u> palette{};
    std::array<u8, 256u> paletteAlpha{};
    bool hasTrns = false;
    u16 trnsR = 0;
    u16 trnsG = 0;
    u16 trnsB = 0;
};

bool expandPngRow(const PngDecodeContext& ctx,
                  const u8* src,
                  u32 passW,
                  u8* dstRow,
                  u32 x0,
                  u32 xStep) noexcept {
    const size_t dstStep = static_cast<size_t>(xStep) * 4u;
    u8* dst = dstRow + static_cast<size_t>(x0) * 4u;

    switch (ctx.colorType) {
        case 0u: // Grayscale
            switch (ctx.bitDepth) {
                case 1u:
                    for (u32 x = 0; x < passW; ++x, dst += dstStep) {
                        const u16 raw = static_cast<u16>((src[x >> 3] >> (7u - (x & 7u))) & 1u);
                        const u8 g = raw ? 255u : 0u;
                        dst[0] = g;
                        dst[1] = g;
                        dst[2] = g;
                        dst[3] = (ctx.hasTrns && raw == ctx.trnsR) ? 0u : 255u;
                    }
                    return true;
                case 2u:
                    for (u32 x = 0; x < passW; ++x, dst += dstStep) {
                        const u16 raw = static_cast<u16>((src[x >> 2] >> (6u - 2u * (x & 3u))) & 3u);
                        const u8 g = static_cast<u8>(raw * 85u);
                        dst[0] = g;
                        dst[1] = g;
                        dst[2] = g;
                        dst[3] = (ctx.hasTrns && raw == ctx.trnsR) ? 0u : 255u;
                    }
                    return true;
                case 4u:
                    for (u32 x = 0; x < passW; ++x, dst += dstStep) {
                        const u16 raw = static_cast<u16>((src[x >> 1] >> (4u - 4u * (x & 1u))) & 15u);
                        const u8 g = static_cast<u8>(raw * 17u);
                        dst[0] = g;
                        dst[1] = g;
                        dst[2] = g;
                        dst[3] = (ctx.hasTrns && raw == ctx.trnsR) ? 0u : 255u;
                    }
                    return true;
                case 8u:
                    for (u32 x = 0; x < passW; ++x, dst += dstStep) {
                        const u8 g = src[x];
                        dst[0] = g;
                        dst[1] = g;
                        dst[2] = g;
                        dst[3] = (ctx.hasTrns && static_cast<u16>(g) == ctx.trnsR) ? 0u : 255u;
                    }
                    return true;
                case 16u:
                    for (u32 x = 0; x < passW; ++x, dst += dstStep) {
                        const u16 raw = readBe16(src + static_cast<size_t>(x) * 2u);
                        const u8 g = sample16To8(raw);
                        dst[0] = g;
                        dst[1] = g;
                        dst[2] = g;
                        dst[3] = (ctx.hasTrns && raw == ctx.trnsR) ? 0u : 255u;
                    }
                    return true;
                default:
                    return false;
            }

        case 2u: // Truecolor RGB
            if (ctx.bitDepth == 8u) {
                if (!ctx.hasTrns && x0 == 0u && xStep == 1u) {
                    const u8* s = src;
                    for (u32 x = 0; x < passW; ++x, s += 3, dst += 4) {
                        dst[0] = s[0];
                        dst[1] = s[1];
                        dst[2] = s[2];
                        dst[3] = 255u;
                    }
                    return true;
                }
                for (u32 x = 0; x < passW; ++x, dst += dstStep) {
                    const u8* p = src + static_cast<size_t>(x) * 3u;
                    dst[0] = p[0];
                    dst[1] = p[1];
                    dst[2] = p[2];
                    dst[3] = (ctx.hasTrns &&
                              static_cast<u16>(p[0]) == ctx.trnsR &&
                              static_cast<u16>(p[1]) == ctx.trnsG &&
                              static_cast<u16>(p[2]) == ctx.trnsB) ? 0u : 255u;
                }
                return true;
            }
            if (ctx.bitDepth == 16u) {
                for (u32 x = 0; x < passW; ++x, dst += dstStep) {
                    const u8* p = src + static_cast<size_t>(x) * 6u;
                    const u16 r = readBe16(p);
                    const u16 g = readBe16(p + 2);
                    const u16 b = readBe16(p + 4);
                    dst[0] = sample16To8(r);
                    dst[1] = sample16To8(g);
                    dst[2] = sample16To8(b);
                    dst[3] = (ctx.hasTrns && r == ctx.trnsR && g == ctx.trnsG && b == ctx.trnsB) ? 0u : 255u;
                }
                return true;
            }
            return false;

        case 3u: // Indexed PLTE
            switch (ctx.bitDepth) {
                case 1u:
                    for (u32 x = 0; x < passW; ++x, dst += dstStep) {
                        const u32 idx = (src[x >> 3] >> (7u - (x & 7u))) & 1u;
                        if (idx >= ctx.paletteCount) return false;
                        dst[0] = ctx.palette[idx * 3u + 0u];
                        dst[1] = ctx.palette[idx * 3u + 1u];
                        dst[2] = ctx.palette[idx * 3u + 2u];
                        dst[3] = ctx.paletteAlpha[idx];
                    }
                    return true;
                case 2u:
                    for (u32 x = 0; x < passW; ++x, dst += dstStep) {
                        const u32 idx = (src[x >> 2] >> (6u - 2u * (x & 3u))) & 3u;
                        if (idx >= ctx.paletteCount) return false;
                        dst[0] = ctx.palette[idx * 3u + 0u];
                        dst[1] = ctx.palette[idx * 3u + 1u];
                        dst[2] = ctx.palette[idx * 3u + 2u];
                        dst[3] = ctx.paletteAlpha[idx];
                    }
                    return true;
                case 4u:
                    for (u32 x = 0; x < passW; ++x, dst += dstStep) {
                        const u32 idx = (src[x >> 1] >> (4u - 4u * (x & 1u))) & 15u;
                        if (idx >= ctx.paletteCount) return false;
                        dst[0] = ctx.palette[idx * 3u + 0u];
                        dst[1] = ctx.palette[idx * 3u + 1u];
                        dst[2] = ctx.palette[idx * 3u + 2u];
                        dst[3] = ctx.paletteAlpha[idx];
                    }
                    return true;
                case 8u:
                    for (u32 x = 0; x < passW; ++x, dst += dstStep) {
                        const u32 idx = src[x];
                        if (idx >= ctx.paletteCount) return false;
                        dst[0] = ctx.palette[idx * 3u + 0u];
                        dst[1] = ctx.palette[idx * 3u + 1u];
                        dst[2] = ctx.palette[idx * 3u + 2u];
                        dst[3] = ctx.paletteAlpha[idx];
                    }
                    return true;
                default:
                    return false;
            }

        case 4u: // Grayscale + Alpha
            if (ctx.bitDepth == 8u) {
                for (u32 x = 0; x < passW; ++x, dst += dstStep) {
                    const u8* p = src + static_cast<size_t>(x) * 2u;
                    dst[0] = p[0];
                    dst[1] = p[0];
                    dst[2] = p[0];
                    dst[3] = p[1];
                }
                return true;
            }
            if (ctx.bitDepth == 16u) {
                for (u32 x = 0; x < passW; ++x, dst += dstStep) {
                    const u8* p = src + static_cast<size_t>(x) * 4u;
                    const u8 g = sample16To8(readBe16(p));
                    const u8 a = sample16To8(readBe16(p + 2));
                    dst[0] = g;
                    dst[1] = g;
                    dst[2] = g;
                    dst[3] = a;
                }
                return true;
            }
            return false;

        case 6u: // RGBA
            if (ctx.bitDepth == 8u) {
                if (x0 == 0u && xStep == 1u) {
                    std::memcpy(dst, src, static_cast<size_t>(passW) * 4u);
                    return true;
                }
                for (u32 x = 0; x < passW; ++x, dst += dstStep) {
                    const u8* p = src + static_cast<size_t>(x) * 4u;
                    dst[0] = p[0];
                    dst[1] = p[1];
                    dst[2] = p[2];
                    dst[3] = p[3];
                }
                return true;
            }
            if (ctx.bitDepth == 16u) {
                for (u32 x = 0; x < passW; ++x, dst += dstStep) {
                    const u8* p = src + static_cast<size_t>(x) * 8u;
                    dst[0] = sample16To8(readBe16(p));
                    dst[1] = sample16To8(readBe16(p + 2));
                    dst[2] = sample16To8(readBe16(p + 4));
                    dst[3] = sample16To8(readBe16(p + 6));
                }
                return true;
            }
            return false;

        default:
            return false;
    }
}

struct Adam7Pass {
    u32 x0, y0, xStep, yStep;
};

constexpr std::array<Adam7Pass, 7> kAdam7Passes = {{
    {0u, 0u, 8u, 8u},
    {4u, 0u, 8u, 8u},
    {0u, 4u, 4u, 8u},
    {2u, 0u, 4u, 4u},
    {0u, 2u, 2u, 4u},
    {1u, 0u, 2u, 2u},
    {0u, 1u, 1u, 2u},
}};

bool decodePngImpl(std::span<const u8> bytes,
                   u32& outW,
                   u32& outH,
                   std::vector<u8>& outRgba,
                   u32 maxDim) {
    if (!isPngBytes(bytes)) return false;

    PngDecodeContext ctx{};
    ctx.paletteAlpha.fill(255u);

    bool seenIhdr = false;
    bool hasPlte = false;
    bool seenIdat = false;
    bool finishedIdat = false;
    bool seenIend = false;

    std::vector<std::span<const u8>> idatSpans;
    u64 totalIdatBytes = 0;

    size_t pos = 8u;
    while (pos < bytes.size()) {
        if (bytes.size() - pos < 12u) return false;
        const u32 chunkLen = readBe32(bytes.data() + pos);
        if (chunkLen > kPngMaxChunkLength) return false;
        if (static_cast<size_t>(chunkLen) > bytes.size() - pos - 12u) return false;

        const u8* typeBytes = bytes.data() + pos + 4u;
        for (int i = 0; i < 4; ++i) {
            if (!isAsciiLetter(typeBytes[i])) return false;
        }
        const u32 tag = readBe32(typeBytes);
        const auto chunkPayload = bytes.subspan(pos + 8u, chunkLen);
        const u32 storedCrc = readBe32(bytes.data() + pos + 8u + chunkLen);
        const auto crcSpan = bytes.subspan(pos + 4u, 4u + static_cast<size_t>(chunkLen));

        auto verifyCrc = [&]() -> bool {
            return crc32(crcSpan) == storedCrc;
        };

        if (!seenIhdr) {
            if (tag != kTagIHDR || chunkLen != 13u || !verifyCrc()) return false;
            ctx.width     = readBe32(chunkPayload.data());
            ctx.height    = readBe32(chunkPayload.data() + 4u);
            ctx.bitDepth  = chunkPayload[8];
            ctx.colorType = chunkPayload[9];
            const u8 compression = chunkPayload[10];
            const u8 filter      = chunkPayload[11];
            ctx.interlace        = chunkPayload[12];

            if (ctx.width == 0u || ctx.height == 0u ||
                ctx.width > kPngMaxChunkLength || ctx.height > kPngMaxChunkLength ||
                ctx.width > maxDim || ctx.height > maxDim) {
                return false;
            }
            if (compression != 0u || filter != 0u || ctx.interlace > 1u) return false;

            switch (ctx.colorType) {
                case 0u:
                    if (ctx.bitDepth != 1u && ctx.bitDepth != 2u && ctx.bitDepth != 4u &&
                        ctx.bitDepth != 8u && ctx.bitDepth != 16u) {
                        return false;
                    }
                    ctx.channels = 1u;
                    break;
                case 2u:
                    if (ctx.bitDepth != 8u && ctx.bitDepth != 16u) return false;
                    ctx.channels = 3u;
                    break;
                case 3u:
                    if (ctx.bitDepth != 1u && ctx.bitDepth != 2u && ctx.bitDepth != 4u && ctx.bitDepth != 8u) {
                        return false;
                    }
                    ctx.channels = 1u;
                    break;
                case 4u:
                    if (ctx.bitDepth != 8u && ctx.bitDepth != 16u) return false;
                    ctx.channels = 2u;
                    break;
                case 6u:
                    if (ctx.bitDepth != 8u && ctx.bitDepth != 16u) return false;
                    ctx.channels = 4u;
                    break;
                default:
                    return false;
            }
            seenIhdr = true;
        } else {
            if (tag != kTagIDAT && seenIdat) finishedIdat = true;

            if (tag == kTagIHDR) {
                return false; // Duplicate IHDR
            } else if (tag == kTagPLTE) {
                if (seenIdat || hasPlte || ctx.hasTrns) return false;
                if (ctx.colorType == 0u || ctx.colorType == 4u) return false;
                if (chunkLen == 0u || chunkLen > 768u || (chunkLen % 3u) != 0u) return false;
                if (!verifyCrc()) return false;
                ctx.paletteCount = chunkLen / 3u;
                std::memcpy(ctx.palette.data(), chunkPayload.data(), chunkLen);
                hasPlte = true;
            } else if (tag == kTagtRNS) {
                if (seenIdat || ctx.hasTrns) return false;
                if (ctx.colorType == 4u || ctx.colorType == 6u) return false;
                if (!verifyCrc()) return false;
                if (ctx.colorType == 0u) {
                    if (chunkLen != 2u) return false;
                    ctx.trnsR = readBe16(chunkPayload.data());
                } else if (ctx.colorType == 2u) {
                    if (chunkLen != 6u) return false;
                    ctx.trnsR = readBe16(chunkPayload.data());
                    ctx.trnsG = readBe16(chunkPayload.data() + 2u);
                    ctx.trnsB = readBe16(chunkPayload.data() + 4u);
                } else if (ctx.colorType == 3u) {
                    if (!hasPlte || chunkLen > ctx.paletteCount) return false;
                    if (chunkLen > 0u) std::memcpy(ctx.paletteAlpha.data(), chunkPayload.data(), chunkLen);
                }
                ctx.hasTrns = true;
            } else if (tag == kTagIDAT) {
                if (finishedIdat) return false; // Non-consecutive IDAT chunks
                if (ctx.colorType == 3u && !hasPlte) return false;
                if (!verifyCrc()) return false;
                seenIdat = true;
                if (chunkLen > 0u) {
                    if (!checkedAddU64(totalIdatBytes, chunkLen, totalIdatBytes)) return false;
                    idatSpans.push_back(chunkPayload);
                }
            } else if (tag == kTagIEND) {
                if (!seenIdat || chunkLen != 0u || !verifyCrc()) return false;
                seenIend = true;
                break;
            } else {
                // Unknown critical chunk (uppercase first byte) must be rejected per RFC 2083.
                if ((typeBytes[0] & 0x20u) == 0u) return false;
            }
        }

        pos += 12u + static_cast<size_t>(chunkLen);
    }

    if (!seenIhdr || !seenIdat || !seenIend || idatSpans.empty()) return false;
    if (ctx.colorType == 3u && !hasPlte) return false;

    const u32 bitsPerPixel = static_cast<u32>(ctx.channels) * static_cast<u32>(ctx.bitDepth);
    const u32 filterBpp = std::max<u32>(1u, bitsPerPixel / 8u);

    auto calcRowBytes = [&](u32 w, u64& outRowBytes) -> bool {
        u64 bits = 0;
        if (!checkedMulU64(w, bitsPerPixel, bits)) return false;
        if (!checkedAddU64(bits, 7ull, bits)) return false;
        outRowBytes = bits >> 3;
        return true;
    };

    u64 expectedInflatedBytes = 0;
    if (ctx.interlace == 0u) {
        u64 rb = 0;
        u64 scanline = 0;
        if (!calcRowBytes(ctx.width, rb) || !checkedAddU64(rb, 1ull, scanline) ||
            !checkedMulU64(ctx.height, scanline, expectedInflatedBytes)) {
            return false;
        }
    } else {
        for (const auto& pass : kAdam7Passes) {
            if (ctx.width <= pass.x0 || ctx.height <= pass.y0) continue;
            const u32 passW = (ctx.width - 1u - pass.x0) / pass.xStep + 1u;
            const u32 passH = (ctx.height - 1u - pass.y0) / pass.yStep + 1u;
            u64 rb = 0;
            u64 scanline = 0;
            u64 passBytes = 0;
            if (!calcRowBytes(passW, rb) || !checkedAddU64(rb, 1ull, scanline) ||
                !checkedMulU64(passH, scanline, passBytes) ||
                !checkedAddU64(expectedInflatedBytes, passBytes, expectedInflatedBytes)) {
                return false;
            }
        }
    }

    u64 outPixels = 0;
    u64 outBytes = 0;
    if (!checkedMulU64(ctx.width, ctx.height, outPixels) ||
        !checkedMulU64(outPixels, 4ull, outBytes)) {
        return false;
    }

    const u64 maxVec = outRgba.max_size();
    const u64 budget = ExpansionBudget::available();
    const u64 concatBytes = (idatSpans.size() > 1u) ? totalIdatBytes : 0ull;

    u64 inflatePeak = 0;
    u64 expandPeak = 0;
    if (concatBytes > maxVec || expectedInflatedBytes > maxVec || outBytes > maxVec) return false;
    if (!checkedAddU64(concatBytes, expectedInflatedBytes, inflatePeak) || inflatePeak > budget) return false;
    if (!checkedAddU64(expectedInflatedBytes, outBytes, expandPeak) || expandPeak > budget) return false;

    std::vector<u8> inflated;
    {
        std::vector<u8> idatConcat;
        std::span<const u8> zstream;
        if (idatSpans.size() == 1u) {
            zstream = idatSpans[0];
        } else {
            idatConcat.resize(static_cast<size_t>(totalIdatBytes));
            size_t offset = 0;
            for (const auto span : idatSpans) {
                std::memcpy(idatConcat.data() + offset, span.data(), span.size());
                offset += span.size();
            }
            zstream = idatConcat;
        }
        if (!decodeZlibStream(zstream, inflated, expectedInflatedBytes)) return false;
    }

    outRgba.resize(static_cast<size_t>(outBytes));

    const size_t dstRowStride = static_cast<size_t>(ctx.width) * 4u;
    size_t srcOffset = 0;

    auto decodePass = [&](u32 passW, u32 passH, u32 x0, u32 y0, u32 xStep, u32 yStep) -> bool {
        u64 rb64 = 0;
        if (!calcRowBytes(passW, rb64)) return false;
        const size_t rowStride = static_cast<size_t>(rb64);
        const u8* prevRow = nullptr;
        for (u32 py = 0; py < passH; ++py) {
            const u8 filterType = inflated[srcOffset];
            u8* curRow = inflated.data() + srcOffset + 1u;
            if (!unfilterScanline(filterType, curRow, prevRow, rowStride, filterBpp)) return false;

            const u32 outY = y0 + py * yStep;
            u8* dstRow = outRgba.data() + static_cast<size_t>(outY) * dstRowStride;
            if (!expandPngRow(ctx, curRow, passW, dstRow, x0, xStep)) return false;

            prevRow = curRow;
            srcOffset += 1u + rowStride;
        }
        return true;
    };

    if (ctx.interlace == 0u) {
        if (!decodePass(ctx.width, ctx.height, 0u, 0u, 1u, 1u)) return false;
    } else {
        for (const auto& pass : kAdam7Passes) {
            if (ctx.width <= pass.x0 || ctx.height <= pass.y0) continue;
            const u32 passW = (ctx.width - 1u - pass.x0) / pass.xStep + 1u;
            const u32 passH = (ctx.height - 1u - pass.y0) / pass.yStep + 1u;
            if (!decodePass(passW, passH, pass.x0, pass.y0, pass.xStep, pass.yStep)) return false;
        }
    }

    if (srcOffset != inflated.size()) return false;
    outW = ctx.width;
    outH = ctx.height;
    return true;
}

struct BitfieldChannel {
    u32 mask = 0;
    u32 shift = 0;
    u32 bits = 0;
    u32 maxVal = 0;

    bool init(u32 m) noexcept {
        mask = m;
        if (m == 0u) {
            shift = 0u;
            bits = 0u;
            maxVal = 0u;
            return true;
        }
        shift = static_cast<u32>(std::countr_zero(m));
        const u32 shifted = m >> shift;
        if ((static_cast<u64>(shifted) & (static_cast<u64>(shifted) + 1ull)) != 0ull) return false;
        bits = static_cast<u32>(std::countr_one(shifted));
        maxVal = shifted;
        return bits > 0u;
    }

    u8 extract(u32 px) const noexcept {
        const u32 raw = (px & mask) >> shift;
        if (bits == 8u) return static_cast<u8>(raw);
        if (bits > 8u) return static_cast<u8>(raw >> (bits - 8u));
        return static_cast<u8>((raw * 255u + (maxVal >> 1)) / maxVal);
    }
};

bool decodeBmpImpl(std::span<const u8> bytes,
                   u32& outW,
                   u32& outH,
                   std::vector<u8>& outRgba,
                   u32 maxDim) {
    if (!isBmpBytes(bytes) || bytes.size() < 54u) return false;

    const u32 bfOffBits = readLe32(bytes.data() + 10u);
    const u32 biSize    = readLe32(bytes.data() + 14u);
    if (biSize < 40u || biSize > bytes.size() - 14u) return false;

    const i32 biWidth       = readLeI32(bytes.data() + 18u);
    const i32 biHeight      = readLeI32(bytes.data() + 22u);
    const u16 biPlanes      = readLe16(bytes.data() + 26u);
    const u16 biBitCount    = readLe16(bytes.data() + 28u);
    const u32 biCompression = readLe32(bytes.data() + 30u);

    if (biWidth <= 0 || biHeight == 0 || biHeight == std::numeric_limits<i32>::min()) return false;
    if (biPlanes != 1u) return false;

    const bool topDown = (biHeight < 0);
    const u32 width    = static_cast<u32>(biWidth);
    const u32 height   = topDown ? static_cast<u32>(-biHeight) : static_cast<u32>(biHeight);
    if (width > maxDim || height > maxDim) return false;

    constexpr u32 kBiRgb            = 0u;
    constexpr u32 kBiBitfields      = 3u;
    constexpr u32 kBiAlphaBitfields = 6u;

    if (biCompression == kBiRgb) {
        if (biBitCount != 24u && biBitCount != 32u) return false;
    } else if (biCompression == kBiBitfields || biCompression == kBiAlphaBitfields) {
        if (biBitCount != 32u) return false;
    } else {
        return false;
    }

    u64 minOffBits = 14ull + static_cast<u64>(biSize);
    BitfieldChannel rCh{}, gCh{}, bCh{}, aCh{};
    bool hasAlphaMask = false;

    if (biCompression == kBiBitfields || biCompression == kBiAlphaBitfields) {
        u32 rMask = 0u, gMask = 0u, bMask = 0u, aMask = 0u;
        if (biSize == 40u) {
            const u64 maskBytes = (biCompression == kBiAlphaBitfields) ? 16ull : 12ull;
            if (54ull + maskBytes > bytes.size()) return false;
            rMask = readLe32(bytes.data() + 54u);
            gMask = readLe32(bytes.data() + 58u);
            bMask = readLe32(bytes.data() + 62u);
            if (biCompression == kBiAlphaBitfields) aMask = readLe32(bytes.data() + 66u);
            minOffBits = 54ull + maskBytes;
        } else if (biSize >= 52u) {
            rMask = readLe32(bytes.data() + 54u);
            gMask = readLe32(bytes.data() + 58u);
            bMask = readLe32(bytes.data() + 62u);
            if (biSize >= 56u) aMask = readLe32(bytes.data() + 66u);
        } else {
            return false;
        }

        if (rMask == 0u || gMask == 0u || bMask == 0u) return false;
        if ((rMask & gMask) != 0u || (rMask & bMask) != 0u || (gMask & bMask) != 0u) return false;
        if (aMask != 0u && (aMask & (rMask | gMask | bMask)) != 0u) return false;
        if (!rCh.init(rMask) || !gCh.init(gMask) || !bCh.init(bMask) || !aCh.init(aMask)) return false;
        hasAlphaMask = (aMask != 0u);
    }

    if (static_cast<u64>(bfOffBits) < minOffBits || static_cast<u64>(bfOffBits) > bytes.size()) return false;

    const u64 bytesPerPixel = static_cast<u64>(biBitCount / 8u);
    u64 rawRowBytes = 0;
    u64 srcRowStride = 0;
    u64 srcDataBytes = 0;
    if (!checkedMulU64(width, bytesPerPixel, rawRowBytes) ||
        !checkedAddU64(rawRowBytes, 3ull, srcRowStride)) {
        return false;
    }
    srcRowStride &= ~3ull;
    if (!checkedMulU64(srcRowStride, height, srcDataBytes)) return false;
    if (srcDataBytes > static_cast<u64>(bytes.size() - bfOffBits)) return false;

    u64 outPixels = 0;
    u64 outBytes = 0;
    if (!checkedMulU64(width, height, outPixels) || !checkedMulU64(outPixels, 4ull, outBytes)) return false;
    if (outBytes > outRgba.max_size() || outBytes > ExpansionBudget::available()) return false;

    outRgba.resize(static_cast<size_t>(outBytes));

    const u8* pixelBase = bytes.data() + bfOffBits;
    const size_t dstRowStride = static_cast<size_t>(width) * 4u;

    if (biCompression == kBiRgb && biBitCount == 24u) {
        for (u32 row = 0; row < height; ++row) {
            const u32 dstY = topDown ? row : (height - 1u - row);
            const u8* src = pixelBase + static_cast<size_t>(row) * static_cast<size_t>(srcRowStride);
            u8* dst = outRgba.data() + static_cast<size_t>(dstY) * dstRowStride;
            for (u32 x = 0; x < width; ++x, src += 3, dst += 4) {
                dst[0] = src[2];
                dst[1] = src[1];
                dst[2] = src[0];
                dst[3] = 255u;
            }
        }
    } else if (biCompression == kBiRgb && biBitCount == 32u) {
        u8 alphaOr = 0u;
        for (u32 row = 0; row < height; ++row) {
            const u32 dstY = topDown ? row : (height - 1u - row);
            const u8* src = pixelBase + static_cast<size_t>(row) * static_cast<size_t>(srcRowStride);
            u8* dst = outRgba.data() + static_cast<size_t>(dstY) * dstRowStride;
            for (u32 x = 0; x < width; ++x, src += 4, dst += 4) {
                dst[0] = src[2];
                dst[1] = src[1];
                dst[2] = src[0];
                dst[3] = src[3];
                alphaOr |= src[3];
            }
        }
        // Standard 32-bit BGRX BMPs store 0 in the unused 4th byte of every pixel.
        if (alphaOr == 0u) {
            for (size_t i = 3u; i < outRgba.size(); i += 4u) outRgba[i] = 255u;
        }
    } else {
        for (u32 row = 0; row < height; ++row) {
            const u32 dstY = topDown ? row : (height - 1u - row);
            const u8* src = pixelBase + static_cast<size_t>(row) * static_cast<size_t>(srcRowStride);
            u8* dst = outRgba.data() + static_cast<size_t>(dstY) * dstRowStride;
            for (u32 x = 0; x < width; ++x, src += 4, dst += 4) {
                const u32 px = readLe32(src);
                dst[0] = rCh.extract(px);
                dst[1] = gCh.extract(px);
                dst[2] = bCh.extract(px);
                dst[3] = hasAlphaMask ? aCh.extract(px) : 255u;
            }
        }
    }

    outW = width;
    outH = height;
    return true;
}

} // namespace

bool isPngBytes(std::span<const u8> bytes) noexcept {
    return bytes.size() >= kPngSignature.size() &&
           std::memcmp(bytes.data(), kPngSignature.data(), kPngSignature.size()) == 0;
}

bool isBmpBytes(std::span<const u8> bytes) noexcept {
    return bytes.size() >= 14u && bytes[0] == 'B' && bytes[1] == 'M';
}

bool decodePngRgba8(std::span<const u8> bytes,
                    u32& outW,
                    u32& outH,
                    std::vector<u8>& outRgba,
                    u32 maxDim) {
    outW = 0u;
    outH = 0u;
    outRgba.clear();
#if defined(__cpp_exceptions)
    try {
#endif
        if (decodePngImpl(bytes, outW, outH, outRgba, maxDim)) return true;
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) {
    } catch (const std::length_error&) {
    }
#endif
    outW = 0u;
    outH = 0u;
    outRgba.clear();
    return false;
}

bool decodeBmpRgba8(std::span<const u8> bytes,
                    u32& outW,
                    u32& outH,
                    std::vector<u8>& outRgba,
                    u32 maxDim) {
    outW = 0u;
    outH = 0u;
    outRgba.clear();
#if defined(__cpp_exceptions)
    try {
#endif
        if (decodeBmpImpl(bytes, outW, outH, outRgba, maxDim)) return true;
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) {
    } catch (const std::length_error&) {
    }
#endif
    outW = 0u;
    outH = 0u;
    outRgba.clear();
    return false;
}

} // namespace frame::io
