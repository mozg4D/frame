#include "io/jpeg_decode.hpp"

#include "core/expansion_budget.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#if defined(__cpp_exceptions)
#include <new>
#include <stdexcept>
#endif

namespace frame::io {
namespace {

constexpr int kFastHuffBits = 10;
constexpr size_t kFastHuffSize = static_cast<size_t>(1u) << kFastHuffBits;

// ITU-T T.81 Figure A.6 zig-zag scan index -> natural row-major 8x8 index.
constexpr std::array<u8, 64> kZigZag = {
     0,  1,  8, 16,  9,  2,  3, 10,
    17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34,
    27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36,
    29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46,
    53, 60, 61, 54, 47, 55, 62, 63
};

constexpr u16 readBe16(const u8* p) noexcept {
    return static_cast<u16>((static_cast<u32>(p[0]) << 8) | static_cast<u32>(p[1]));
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

constexpr u8 clampU8(i32 v) noexcept {
    if (v <= 0) return 0u;
    if (v >= 255) return 255u;
    return static_cast<u8>(v);
}

constexpr i32 clampI64ToI32(i64 v, i32 lo, i32 hi) noexcept {
    if (v < static_cast<i64>(lo)) return lo;
    if (v > static_cast<i64>(hi)) return hi;
    return static_cast<i32>(v);
}

constexpr i16 clampI64ToI16(i64 v) noexcept {
    return static_cast<i16>(clampI64ToI32(v, -32768, 32767));
}

// ITU-T T.81 Figure F.12: extend n-bit magnitude value to signed coefficient.
constexpr i32 extendSign(u32 v, int n) noexcept {
    const u32 vt = 1u << (n - 1);
    return v < vt ? (static_cast<i32>(v) - static_cast<i32>((1u << n) - 1u))
                  : static_cast<i32>(v);
}

struct HuffmanTable {
    bool valid = false;
    i32 numValues = 0;
    std::array<u16, kFastHuffSize> fast{}; // (len << 8) | symbol; 0 => not in fast table
    std::array<i32, 17> maxCode{};         // index 1..16; -1 => no codes of that length
    std::array<i32, 17> valOffset{};       // index 1..16; values[code + valOffset[len]]
    std::array<u8, 256> values{};

    bool build(const u8 counts[16], const u8* symData, u32 symCount) noexcept {
        if (symCount > 256u) return false;
        fast.fill(0u);
        maxCode.fill(-1);
        valOffset.fill(0);
        numValues = static_cast<i32>(symCount);
        if (symCount > 0u) {
            std::memcpy(values.data(), symData, symCount);
        }

        u32 code = 0u;
        u32 idx = 0u;
        for (int len = 1; len <= 16; ++len) {
            const u32 count = counts[len - 1];
            if (count > 0u) {
                if (code + count > (1u << len)) return false;
                if (idx + count > symCount) return false;
                maxCode[static_cast<size_t>(len)] = static_cast<i32>(code + count - 1u);
                valOffset[static_cast<size_t>(len)] = static_cast<i32>(idx) - static_cast<i32>(code);
                if (len <= kFastHuffBits) {
                    const u32 shift = static_cast<u32>(kFastHuffBits - len);
                    const u32 span = 1u << shift;
                    for (u32 j = 0u; j < count; ++j) {
                        const u16 entry = static_cast<u16>((static_cast<u32>(len) << 8) | values[idx + j]);
                        const u32 base = (code + j) << shift;
                        for (u32 k = 0u; k < span; ++k) {
                            fast[base + k] = entry;
                        }
                    }
                }
                idx += count;
                code += count;
            }
            code <<= 1;
        }
        valid = true;
        return true;
    }
};

struct BitReader {
    const u8* data = nullptr;
    size_t pos = 0;
    size_t end = 0;
    u64 bitBuf = 0;
    int bitCount = 0;
    u8 marker = 0;
    bool hitEof = false;

    BitReader(std::span<const u8> bytes, size_t startPos) noexcept
        : data(bytes.data()), pos(startPos), end(bytes.size()) {}

    void refill() noexcept {
        while (bitCount <= 56 && marker == 0u && pos < end) {
            const u8 b = data[pos++];
            if (b != 0xFFu) {
                bitBuf |= static_cast<u64>(b) << (56 - bitCount);
                bitCount += 8;
                continue;
            }
            if (pos >= end) {
                hitEof = true;
                break;
            }
            u8 next = data[pos++];
            if (next == 0x00u) {
                bitBuf |= static_cast<u64>(0xFFu) << (56 - bitCount);
                bitCount += 8;
                continue;
            }
            while (next == 0xFFu && pos < end) {
                next = data[pos++];
            }
            if (next == 0xFFu || next == 0x00u) {
                hitEof = true;
                break;
            }
            marker = next;
            break;
        }
    }

    i32 decodeHuff(const HuffmanTable& t) noexcept {
        if (bitCount < kFastHuffBits) refill();
        if (bitCount >= kFastHuffBits) {
            const u32 peek = static_cast<u32>(bitBuf >> (64 - kFastHuffBits));
            const u16 entry = t.fast[peek];
            if (entry != 0u) {
                const int len = static_cast<int>(entry >> 8);
                bitBuf <<= len;
                bitCount -= len;
                return static_cast<i32>(entry & 0xFFu);
            }
        }
        u32 code = 0u;
        for (int len = 1; len <= 16; ++len) {
            if (bitCount < 1) {
                refill();
                if (bitCount < 1) return -1;
            }
            code = (code << 1) | static_cast<u32>(bitBuf >> 63);
            bitBuf <<= 1;
            --bitCount;
            if (static_cast<i32>(code) <= t.maxCode[static_cast<size_t>(len)]) {
                const i32 idx = static_cast<i32>(code) + t.valOffset[static_cast<size_t>(len)];
                if (idx < 0 || idx >= t.numValues) return -1;
                return static_cast<i32>(t.values[static_cast<size_t>(idx)]);
            }
        }
        return -1;
    }

    // Read n bits (1 <= n <= 16). Returns -1 on premature EOF / marker.
    i32 receiveBits(int n) noexcept {
        if (bitCount < n) {
            refill();
            if (bitCount < n) return -1;
        }
        const u32 val = static_cast<u32>(bitBuf >> (64 - n));
        bitBuf <<= n;
        bitCount -= n;
        return static_cast<i32>(val);
    }

    bool consumeRestartMarker(u8 expectedRst) noexcept {
        bitBuf = 0;
        bitCount = 0;
        if (marker == 0u) {
            if (pos >= end || data[pos] != 0xFFu) return false;
            while (pos < end && data[pos] == 0xFFu) ++pos;
            if (pos >= end) {
                hitEof = true;
                return false;
            }
            const u8 next = data[pos++];
            if (next == 0x00u) return false;
            marker = next;
        }
        const u8 expected = static_cast<u8>(0xD0u + (expectedRst & 7u));
        if (marker != expected) return false;
        marker = 0u;
        return true;
    }

    // Position the outer byte cursor cleanly at the next 0xFF <marker> after a scan.
    size_t finishScan() const noexcept {
        if (marker != 0u) {
            // Invariant from refill(): data[pos - 1] == marker and data[pos - 2] == 0xFF.
            return pos >= 2u ? (pos - 2u) : pos;
        }
        size_t p = pos;
        while (p < end) {
            if (data[p] != 0xFFu) {
                ++p;
                continue;
            }
            size_t q = p + 1u;
            while (q < end && data[q] == 0xFFu) ++q;
            if (q >= end) return p;
            if (data[q] == 0x00u) {
                // Skip stuffed 0xFF 0x00 trailing entropy byte.
                p = q + 1u;
                continue;
            }
            return p;
        }
        return end;
    }
};

// Exact 13-bit Loeffler-Ligtenberg-Moschytz (IJG islow) 8x8 integer IDCT.
// Inputs are natural-order dequantized coefficients already clamped to [-8192, 8191].
// Writes 8x8 u8 samples to dst with row stride dstStride.
void idct8x8(const i32 in[64], u8* dst, size_t dstStride) noexcept {
    constexpr int kConstBits = 13;
    constexpr int kPass1Bits = 2;
    constexpr i32 kFix0_298631336 = 2446;
    constexpr i32 kFix0_390180644 = 3196;
    constexpr i32 kFix0_541196100 = 4433;
    constexpr i32 kFix0_765366865 = 6270;
    constexpr i32 kFix0_899976223 = 7373;
    constexpr i32 kFix1_175875602 = 9633;
    constexpr i32 kFix1_501321110 = 12299;
    constexpr i32 kFix1_847759065 = 15137;
    constexpr i32 kFix1_961570560 = 16069;
    constexpr i32 kFix2_053119869 = 16819;
    constexpr i32 kFix2_562915447 = 20995;
    constexpr i32 kFix3_072711026 = 25172;

    auto descale = [](i32 x, int n) noexcept -> i32 {
        return (x + (1 << (n - 1))) >> n;
    };

    i32 ws[64];

    // Pass 1: process columns.
    for (int col = 0; col < 8; ++col) {
        const i32 d0 = in[0 * 8 + col];
        const i32 d1 = in[1 * 8 + col];
        const i32 d2 = in[2 * 8 + col];
        const i32 d3 = in[3 * 8 + col];
        const i32 d4 = in[4 * 8 + col];
        const i32 d5 = in[5 * 8 + col];
        const i32 d6 = in[6 * 8 + col];
        const i32 d7 = in[7 * 8 + col];

        if ((d1 | d2 | d3 | d4 | d5 | d6 | d7) == 0) {
            const i32 dc = clampI64ToI32(static_cast<i64>(d0) * (1 << kPass1Bits), -16384, 16383);
            ws[0 * 8 + col] = dc;
            ws[1 * 8 + col] = dc;
            ws[2 * 8 + col] = dc;
            ws[3 * 8 + col] = dc;
            ws[4 * 8 + col] = dc;
            ws[5 * 8 + col] = dc;
            ws[6 * 8 + col] = dc;
            ws[7 * 8 + col] = dc;
            continue;
        }

        const i32 z1e = (d2 + d6) * kFix0_541196100;
        const i32 tmp2e = z1e + d6 * (-kFix1_847759065);
        const i32 tmp3e = z1e + d2 * kFix0_765366865;
        const i32 tmp0e = (d0 + d4) * (1 << kConstBits);
        const i32 tmp1e = (d0 - d4) * (1 << kConstBits);

        const i32 tmp10 = tmp0e + tmp3e;
        const i32 tmp13 = tmp0e - tmp3e;
        const i32 tmp11 = tmp1e + tmp2e;
        const i32 tmp12 = tmp1e - tmp2e;

        i32 tmp0 = d7;
        i32 tmp1 = d5;
        i32 tmp2 = d3;
        i32 tmp3 = d1;

        i32 z1 = tmp0 + tmp3;
        i32 z2 = tmp1 + tmp2;
        i32 z3 = tmp0 + tmp2;
        i32 z4 = tmp1 + tmp3;
        const i32 z5 = (z3 + z4) * kFix1_175875602;

        tmp0 *= kFix0_298631336;
        tmp1 *= kFix2_053119869;
        tmp2 *= kFix3_072711026;
        tmp3 *= kFix1_501321110;
        z1 *= -kFix0_899976223;
        z2 *= -kFix2_562915447;
        z3 *= -kFix1_961570560;
        z4 *= -kFix0_390180644;

        z3 += z5;
        z4 += z5;

        tmp0 += z1 + z3;
        tmp1 += z2 + z4;
        tmp2 += z2 + z3;
        tmp3 += z1 + z4;

        constexpr int kShift1 = kConstBits - kPass1Bits;
        ws[0 * 8 + col] = clampI64ToI32(descale(tmp10 + tmp3, kShift1), -16384, 16383);
        ws[7 * 8 + col] = clampI64ToI32(descale(tmp10 - tmp3, kShift1), -16384, 16383);
        ws[1 * 8 + col] = clampI64ToI32(descale(tmp11 + tmp2, kShift1), -16384, 16383);
        ws[6 * 8 + col] = clampI64ToI32(descale(tmp11 - tmp2, kShift1), -16384, 16383);
        ws[2 * 8 + col] = clampI64ToI32(descale(tmp12 + tmp1, kShift1), -16384, 16383);
        ws[5 * 8 + col] = clampI64ToI32(descale(tmp12 - tmp1, kShift1), -16384, 16383);
        ws[3 * 8 + col] = clampI64ToI32(descale(tmp13 + tmp0, kShift1), -16384, 16383);
        ws[4 * 8 + col] = clampI64ToI32(descale(tmp13 - tmp0, kShift1), -16384, 16383);
    }

    // Pass 2: process rows.
    constexpr int kShift2 = kConstBits + kPass1Bits + 3;
    for (int row = 0; row < 8; ++row) {
        const i32* r = ws + row * 8;
        u8* outRow = dst + static_cast<size_t>(row) * dstStride;
        const i32 d0 = r[0];
        const i32 d1 = r[1];
        const i32 d2 = r[2];
        const i32 d3 = r[3];
        const i32 d4 = r[4];
        const i32 d5 = r[5];
        const i32 d6 = r[6];
        const i32 d7 = r[7];

        if ((d1 | d2 | d3 | d4 | d5 | d6 | d7) == 0) {
            const u8 v = clampU8(descale(d0, kPass1Bits + 3) + 128);
            std::memset(outRow, v, 8u);
            continue;
        }

        const i32 z1e = (d2 + d6) * kFix0_541196100;
        const i32 tmp2e = z1e + d6 * (-kFix1_847759065);
        const i32 tmp3e = z1e + d2 * kFix0_765366865;
        const i32 tmp0e = (d0 + d4) * (1 << kConstBits);
        const i32 tmp1e = (d0 - d4) * (1 << kConstBits);

        const i32 tmp10 = tmp0e + tmp3e;
        const i32 tmp13 = tmp0e - tmp3e;
        const i32 tmp11 = tmp1e + tmp2e;
        const i32 tmp12 = tmp1e - tmp2e;

        i32 tmp0 = d7;
        i32 tmp1 = d5;
        i32 tmp2 = d3;
        i32 tmp3 = d1;

        i32 z1 = tmp0 + tmp3;
        i32 z2 = tmp1 + tmp2;
        i32 z3 = tmp0 + tmp2;
        i32 z4 = tmp1 + tmp3;
        const i32 z5 = (z3 + z4) * kFix1_175875602;

        tmp0 *= kFix0_298631336;
        tmp1 *= kFix2_053119869;
        tmp2 *= kFix3_072711026;
        tmp3 *= kFix1_501321110;
        z1 *= -kFix0_899976223;
        z2 *= -kFix2_562915447;
        z3 *= -kFix1_961570560;
        z4 *= -kFix0_390180644;

        z3 += z5;
        z4 += z5;

        tmp0 += z1 + z3;
        tmp1 += z2 + z4;
        tmp2 += z2 + z3;
        tmp3 += z1 + z4;

        outRow[0] = clampU8(descale(tmp10 + tmp3, kShift2) + 128);
        outRow[7] = clampU8(descale(tmp10 - tmp3, kShift2) + 128);
        outRow[1] = clampU8(descale(tmp11 + tmp2, kShift2) + 128);
        outRow[6] = clampU8(descale(tmp11 - tmp2, kShift2) + 128);
        outRow[2] = clampU8(descale(tmp12 + tmp1, kShift2) + 128);
        outRow[5] = clampU8(descale(tmp12 - tmp1, kShift2) + 128);
        outRow[3] = clampU8(descale(tmp13 + tmp0, kShift2) + 128);
        outRow[4] = clampU8(descale(tmp13 - tmp0, kShift2) + 128);
    }
}

enum class ColorSpace : u8 {
    Grayscale,
    YCbCr,
    Rgb,
    Cmyk,
    Ycck,
};

struct ComponentInfo {
    u8 id = 0;
    u8 h = 1;
    u8 v = 1;
    u8 tq = 0;
    u32 compW = 0;       // Visible sampled width: ceil(width * h / maxH)
    u32 compH = 0;       // Visible sampled height: ceil(height * v / maxV)
    u32 scanBlocksX = 0; // Blocks horizontally in a non-interleaved scan
    u32 scanBlocksY = 0; // Blocks vertically in a non-interleaved scan
    u32 allocBlocksX = 0;// mcuCols * h
    u32 allocBlocksY = 0;// mcuRows * v
    u32 stride = 0;      // allocBlocksX * 8
    bool seenInScan = false;
};

struct JpegDecoder {
    u32 width = 0;
    u32 height = 0;
    u32 maxH = 1;
    u32 maxV = 1;
    u32 mcuPixelW = 8;
    u32 mcuPixelH = 8;
    u32 mcuCols = 0;
    u32 mcuRows = 0;
    u8 numComponents = 0;
    bool seenSof = false;
    bool isProgressive = false;
    bool hasJfif = false;
    bool hasAdobe = false;
    u8 adobeTransform = 0;
    u16 restartInterval = 0;

    std::array<ComponentInfo, 4> comps{};
    std::array<bool, 4> quantValid{};
    std::array<std::array<u16, 64>, 4> quantTables{}; // Stored in zig-zag order 0..63
    std::array<HuffmanTable, 4> dcTables{};
    std::array<HuffmanTable, 4> acTables{};

    // Progressive coefficient storage: zig-zag order [64 * (by * allocBlocksX + bx) + k].
    std::array<std::vector<i16>, 4> coeffPlanes{};
    bool coeffAllocated = false;

    // Multi-scan sequential sample planes (only allocated if SOF0/SOF1 has Ns < numComponents).
    std::array<std::vector<u8>, 4> samplePlanes{};
    bool samplePlanesAllocated = false;

    // Tracks whether single-scan streaming baseline already populated outRgba.
    bool streamedOutput = false;

    ColorSpace detectColorSpace() const noexcept {
        if (numComponents == 1u) return ColorSpace::Grayscale;
        if (numComponents == 3u) {
            if (hasAdobe) {
                if (adobeTransform == 0u) return ColorSpace::Rgb;
                return ColorSpace::YCbCr;
            }
            if (comps[0].id == 'R' && comps[1].id == 'G' && comps[2].id == 'B') {
                return ColorSpace::Rgb;
            }
            return ColorSpace::YCbCr;
        }
        // 4 components
        if (hasAdobe && adobeTransform == 2u) return ColorSpace::Ycck;
        return ColorSpace::Cmyk;
    }

    // Upsample a single component row for output scanline y using a row lookup callback.
    // Returns a pointer to width bytes (either directly into the plane or into scratch).
    template <typename RowGetter>
    const u8* upsampleRow(u32 c, u32 y, std::vector<u8>& scratch, RowGetter&& getRow) const noexcept {
        const ComponentInfo& comp = comps[c];
        const u32 ch = comp.h;
        const u32 cv = comp.v;
        const u32 cw = comp.compW;
        const u32 chPix = comp.compH;

        if (ch == maxH && cv == maxV) {
            return getRow(c, y);
        }

        u8* dst = scratch.data();

        // Fast path: 1x2 vertical only (4:4:0)
        if (ch == maxH && maxV == cv * 2u) {
            const u32 cy = y >> 1;
            const u32 odd = y & 1u;
            const u32 cyAdj = odd ? std::min(cy + 1u, chPix - 1u) : (cy > 0u ? cy - 1u : 0u);
            const u8* cur = getRow(c, cy);
            const u8* adj = getRow(c, cyAdj);
            const u32 bias = odd ? 2u : 1u;
            for (u32 x = 0u; x < width; ++x) {
                dst[x] = static_cast<u8>((3u * cur[x] + adj[x] + bias) >> 2);
            }
            return dst;
        }

        // Fast path: 2x1 horizontal only (4:2:2)
        if (maxH == ch * 2u && cv == maxV) {
            const u8* cur = getRow(c, y);
            if (cw == 1u) {
                dst[0] = cur[0];
                if (width > 1u) dst[1] = cur[0];
                return dst;
            }
            u32 prev = cur[0];
            u32 mid = cur[0];
            for (u32 j = 0u; j < cw; ++j) {
                const u32 next = (j + 1u < cw) ? cur[j + 1u] : mid;
                const u32 x0 = j * 2u;
                dst[x0] = static_cast<u8>((3u * mid + prev + 1u) >> 2);
                if (x0 + 1u < width) {
                    dst[x0 + 1u] = static_cast<u8>((3u * mid + next + 2u) >> 2);
                }
                prev = mid;
                mid = next;
            }
            return dst;
        }

        // Fast path: 2x2 separable triangle filter (4:2:0)
        if (maxH == ch * 2u && maxV == cv * 2u) {
            const u32 cy = y >> 1;
            const u32 odd = y & 1u;
            const u32 cyAdj = odd ? std::min(cy + 1u, chPix - 1u) : (cy > 0u ? cy - 1u : 0u);
            const u8* cur = getRow(c, cy);
            const u8* adj = getRow(c, cyAdj);
            if (cw == 1u) {
                const u8 v = static_cast<u8>((3u * cur[0] + adj[0] + 2u) >> 2);
                dst[0] = v;
                if (width > 1u) dst[1] = v;
                return dst;
            }
            u32 vPrev = 3u * cur[0] + adj[0];
            u32 vCur = vPrev;
            for (u32 j = 0u; j < cw; ++j) {
                const u32 vNext = (j + 1u < cw) ? (3u * cur[j + 1u] + adj[j + 1u]) : vCur;
                const u32 x0 = j * 2u;
                dst[x0] = static_cast<u8>((3u * vCur + vPrev + 8u) >> 4);
                if (x0 + 1u < width) {
                    dst[x0 + 1u] = static_cast<u8>((3u * vCur + vNext + 7u) >> 4);
                }
                vPrev = vCur;
                vCur = vNext;
            }
            return dst;
        }

        // General exact rational bilinear upsampling for arbitrary (h, v) in 1..4.
        const i64 denomY = static_cast<i64>(2u * maxV);
        const i64 numY = static_cast<i64>(2u * y + 1u) * static_cast<i64>(cv) - static_cast<i64>(maxV);
        u32 cy0 = 0u;
        u32 cy1 = 0u;
        u32 wy = 0u;
        if (numY > 0) {
            const i64 q = numY / denomY;
            const i64 r = numY % denomY;
            if (q >= static_cast<i64>(chPix - 1u)) {
                cy0 = cy1 = chPix - 1u;
                wy = 0u;
            } else {
                cy0 = static_cast<u32>(q);
                cy1 = cy0 + 1u;
                wy = static_cast<u32>(r);
            }
        }
        const u8* row0 = getRow(c, cy0);
        const u8* row1 = (wy != 0u) ? getRow(c, cy1) : row0;

        const i64 denomX = static_cast<i64>(2u * maxH);
        const u32 wy0 = static_cast<u32>(denomY) - wy;
        const u32 denomXY = static_cast<u32>(denomX * denomY);
        const u32 halfXY = denomXY >> 1;

        for (u32 x = 0u; x < width; ++x) {
            const i64 numX = static_cast<i64>(2u * x + 1u) * static_cast<i64>(ch) - static_cast<i64>(maxH);
            u32 cx0 = 0u;
            u32 cx1 = 0u;
            u32 wx = 0u;
            if (numX > 0) {
                const i64 q = numX / denomX;
                const i64 r = numX % denomX;
                if (q >= static_cast<i64>(cw - 1u)) {
                    cx0 = cx1 = cw - 1u;
                    wx = 0u;
                } else {
                    cx0 = static_cast<u32>(q);
                    cx1 = cx0 + 1u;
                    wx = static_cast<u32>(r);
                }
            }
            const u32 wx0 = static_cast<u32>(denomX) - wx;
            const u32 s0 = wx0 * row0[cx0] + wx * row0[cx1];
            const u32 s1 = wx0 * row1[cx0] + wx * row1[cx1];
            dst[x] = static_cast<u8>((wy0 * s0 + wy * s1 + halfXY) / denomXY);
        }
        return dst;
    }

    void convertRowToRgba8(ColorSpace cs,
                           const u8* const compRows[4],
                           u8* dstRgba) const noexcept {
        switch (cs) {
            case ColorSpace::Grayscale: {
                const u8* y = compRows[0];
                for (u32 x = 0u; x < width; ++x, dstRgba += 4) {
                    const u8 v = y[x];
                    dstRgba[0] = v;
                    dstRgba[1] = v;
                    dstRgba[2] = v;
                    dstRgba[3] = 255u;
                }
                break;
            }
            case ColorSpace::YCbCr: {
                const u8* py = compRows[0];
                const u8* pcb = compRows[1];
                const u8* pcr = compRows[2];
                for (u32 x = 0u; x < width; ++x, dstRgba += 4) {
                    const i32 y = static_cast<i32>(py[x]);
                    const i32 cb = static_cast<i32>(pcb[x]) - 128;
                    const i32 cr = static_cast<i32>(pcr[x]) - 128;
                    dstRgba[0] = clampU8(y + ((91881 * cr + 32768) >> 16));
                    dstRgba[1] = clampU8(y + ((-22554 * cb - 46802 * cr + 32768) >> 16));
                    dstRgba[2] = clampU8(y + ((116130 * cb + 32768) >> 16));
                    dstRgba[3] = 255u;
                }
                break;
            }
            case ColorSpace::Rgb: {
                const u8* pr = compRows[0];
                const u8* pg = compRows[1];
                const u8* pb = compRows[2];
                for (u32 x = 0u; x < width; ++x, dstRgba += 4) {
                    dstRgba[0] = pr[x];
                    dstRgba[1] = pg[x];
                    dstRgba[2] = pb[x];
                    dstRgba[3] = 255u;
                }
                break;
            }
            case ColorSpace::Cmyk: {
                // Adobe inverted CMYK (255 = no ink, 0 = full ink).
                const u8* pc = compRows[0];
                const u8* pm = compRows[1];
                const u8* py = compRows[2];
                const u8* pk = compRows[3];
                for (u32 x = 0u; x < width; ++x, dstRgba += 4) {
                    const u32 k = pk[x];
                    dstRgba[0] = static_cast<u8>((static_cast<u32>(pc[x]) * k + 127u) / 255u);
                    dstRgba[1] = static_cast<u8>((static_cast<u32>(pm[x]) * k + 127u) / 255u);
                    dstRgba[2] = static_cast<u8>((static_cast<u32>(py[x]) * k + 127u) / 255u);
                    dstRgba[3] = 255u;
                }
                break;
            }
            case ColorSpace::Ycck: {
                // Adobe YCCK: YCbCr encodes (C_ink, M_ink, Y_ink); K is inverted (255 = no ink).
                const u8* py = compRows[0];
                const u8* pcb = compRows[1];
                const u8* pcr = compRows[2];
                const u8* pk = compRows[3];
                for (u32 x = 0u; x < width; ++x, dstRgba += 4) {
                    const i32 y = static_cast<i32>(py[x]);
                    const i32 cb = static_cast<i32>(pcb[x]) - 128;
                    const i32 cr = static_cast<i32>(pcr[x]) - 128;
                    const u32 cInv = 255u - clampU8(y + ((91881 * cr + 32768) >> 16));
                    const u32 mInv = 255u - clampU8(y + ((-22554 * cb - 46802 * cr + 32768) >> 16));
                    const u32 yInv = 255u - clampU8(y + ((116130 * cb + 32768) >> 16));
                    const u32 kInv = pk[x];
                    dstRgba[0] = static_cast<u8>((cInv * kInv + 127u) / 255u);
                    dstRgba[1] = static_cast<u8>((mInv * kInv + 127u) / 255u);
                    dstRgba[2] = static_cast<u8>((yInv * kInv + 127u) / 255u);
                    dstRgba[3] = 255u;
                }
                break;
            }
        }
    }

    bool parseDqt(std::span<const u8> seg) noexcept {
        size_t p = 0;
        if (seg.empty()) return false;
        while (p < seg.size()) {
            const u8 pqTq = seg[p++];
            const u8 pq = pqTq >> 4;
            const u8 tq = pqTq & 0x0Fu;
            if (pq > 1u || tq > 3u) return false;
            const size_t need = (pq == 0u) ? 64u : 128u;
            if (seg.size() - p < need) return false;
            auto& qt = quantTables[tq];
            if (pq == 0u) {
                for (size_t i = 0; i < 64u; ++i) qt[i] = seg[p + i];
            } else {
                for (size_t i = 0; i < 64u; ++i) qt[i] = readBe16(seg.data() + p + i * 2u);
            }
            quantValid[tq] = true;
            p += need;
        }
        return true;
    }

    bool parseDht(std::span<const u8> seg) noexcept {
        size_t p = 0;
        if (seg.empty()) return false;
        while (p < seg.size()) {
            if (seg.size() - p < 17u) return false;
            const u8 tcTh = seg[p++];
            const u8 tc = tcTh >> 4;
            const u8 th = tcTh & 0x0Fu;
            if (tc > 1u || th > 3u) return false;
            const u8* counts = seg.data() + p;
            p += 16u;
            u32 total = 0u;
            for (int i = 0; i < 16; ++i) total += counts[i];
            if (total > 256u || seg.size() - p < total) return false;
            HuffmanTable& dst = (tc == 0u) ? dcTables[th] : acTables[th];
            if (!dst.build(counts, seg.data() + p, total)) return false;
            p += total;
        }
        return true;
    }

    bool parseSof(u8 marker, std::span<const u8> seg, u32 maxDim) noexcept {
        if (seenSof) return false;
        if (seg.size() < 6u) return false;
        const u8 precision = seg[0];
        if (precision != 8u) return false;

        height = readBe16(seg.data() + 1u);
        width = readBe16(seg.data() + 3u);
        numComponents = seg[5];
        if (width == 0u || height == 0u || width > maxDim || height > maxDim) return false;
        if (numComponents != 1u && numComponents != 3u && numComponents != 4u) return false;
        if (seg.size() != 6u + static_cast<size_t>(numComponents) * 3u) return false;

        maxH = 1u;
        maxV = 1u;
        for (u32 c = 0u; c < numComponents; ++c) {
            const u8 id = seg[6u + c * 3u];
            const u8 hv = seg[7u + c * 3u];
            const u8 tq = seg[8u + c * 3u];
            u8 h = hv >> 4;
            u8 v = hv & 0x0Fu;
            if (h == 0u || h > 4u || v == 0u || v > 4u || tq > 3u) return false;
            for (u32 prev = 0u; prev < c; ++prev) {
                if (comps[prev].id == id) return false;
            }
            // ITU-T T.81 A.2.2: single-component images always encode 1 block per MCU.
            if (numComponents == 1u) {
                h = 1u;
                v = 1u;
            }
            comps[c].id = id;
            comps[c].h = h;
            comps[c].v = v;
            comps[c].tq = tq;
            comps[c].seenInScan = false;
            if (h > maxH) maxH = h;
            if (v > maxV) maxV = v;
        }

        mcuPixelW = maxH * 8u;
        mcuPixelH = maxV * 8u;
        mcuCols = (width + mcuPixelW - 1u) / mcuPixelW;
        mcuRows = (height + mcuPixelH - 1u) / mcuPixelH;

        for (u32 c = 0u; c < numComponents; ++c) {
            ComponentInfo& ci = comps[c];
            ci.compW = static_cast<u32>((static_cast<u64>(width) * ci.h + maxH - 1ull) / maxH);
            ci.compH = static_cast<u32>((static_cast<u64>(height) * ci.v + maxV - 1ull) / maxV);
            ci.scanBlocksX = (ci.compW + 7u) / 8u;
            ci.scanBlocksY = (ci.compH + 7u) / 8u;
            ci.allocBlocksX = mcuCols * ci.h;
            ci.allocBlocksY = mcuRows * ci.v;
            ci.stride = ci.allocBlocksX * 8u;
        }

        isProgressive = (marker == 0xC2u);
        seenSof = true;
        return true;
    }

    bool calcStripScratchBytes(u64& outBytes) const noexcept {
        u64 total = 0;
        for (u32 c = 0u; c < numComponents; ++c) {
            const u64 rowsPerStrip = static_cast<u64>(comps[c].v) * 8ull;
            u64 stripBytes = 0;
            u64 compTotal = 0;
            // Two alternating MCU-row strips + 1 saved previous boundary row + 1 upsample scratch row.
            if (!checkedMulU64(comps[c].stride, rowsPerStrip * 2ull + 1ull, stripBytes) ||
                !checkedAddU64(stripBytes, width, compTotal) ||
                !checkedAddU64(total, compTotal, total)) {
                return false;
            }
        }
        outBytes = total;
        return true;
    }

    bool allocateProgressiveCoeffs(u64 outRgbaBytes) {
        if (coeffAllocated) return true;
        u64 coeffBytes = 0;
        std::array<u64, 4> counts{};
        for (u32 c = 0u; c < numComponents; ++c) {
            u64 blocks = 0;
            u64 elems = 0;
            u64 bytes = 0;
            if (!checkedMulU64(comps[c].allocBlocksX, comps[c].allocBlocksY, blocks) ||
                !checkedMulU64(blocks, 64ull, elems) ||
                !checkedMulU64(elems, sizeof(i16), bytes) ||
                elems > coeffPlanes[c].max_size() ||
                !checkedAddU64(coeffBytes, bytes, coeffBytes)) {
                return false;
            }
            counts[c] = elems;
        }
        u64 stripBytes = 0;
        u64 peak = 0;
        if (!calcStripScratchBytes(stripBytes) ||
            !checkedAddU64(coeffBytes, outRgbaBytes, peak) ||
            !checkedAddU64(peak, stripBytes, peak) ||
            peak > ExpansionBudget::available()) {
            return false;
        }
        for (u32 c = 0u; c < numComponents; ++c) {
            coeffPlanes[c].assign(static_cast<size_t>(counts[c]), static_cast<i16>(0));
        }
        coeffAllocated = true;
        return true;
    }

    bool allocateSamplePlanes(u64 outRgbaBytes) {
        if (samplePlanesAllocated) return true;
        u64 planeBytes = 0;
        std::array<u64, 4> sizes{};
        for (u32 c = 0u; c < numComponents; ++c) {
            u64 rows = 0;
            u64 bytes = 0;
            if (!checkedMulU64(comps[c].allocBlocksY, 8ull, rows) ||
                !checkedMulU64(comps[c].stride, rows, bytes) ||
                bytes > samplePlanes[c].max_size() ||
                !checkedAddU64(planeBytes, bytes, planeBytes)) {
                return false;
            }
            sizes[c] = bytes;
        }
        u64 rowScratch = static_cast<u64>(width) * numComponents;
        u64 peak = 0;
        if (!checkedAddU64(planeBytes, outRgbaBytes, peak) ||
            !checkedAddU64(peak, rowScratch, peak) ||
            peak > ExpansionBudget::available()) {
            return false;
        }
        for (u32 c = 0u; c < numComponents; ++c) {
            samplePlanes[c].assign(static_cast<size_t>(sizes[c]), static_cast<u8>(0u));
        }
        samplePlanesAllocated = true;
        return true;
    }

    bool decodeBaselineBlock(BitReader& br,
                             u32 compIdx,
                             const HuffmanTable& dcTab,
                             const HuffmanTable& acTab,
                             i32& dcPred,
                             u8* dst,
                             size_t dstStride) const noexcept {
        i32 block[64]{};
        const auto& qt = quantTables[comps[compIdx].tq];

        const i32 dcSym = br.decodeHuff(dcTab);
        if (dcSym < 0 || dcSym > 15) return false;
        i32 dcDiff = 0;
        if (dcSym > 0) {
            const i32 bits = br.receiveBits(dcSym);
            if (bits < 0) return false;
            dcDiff = extendSign(static_cast<u32>(bits), dcSym);
        }
        dcPred = clampI64ToI32(static_cast<i64>(dcPred) + dcDiff, -32768, 32767);
        block[0] = clampI64ToI32(static_cast<i64>(dcPred) * static_cast<i64>(qt[0]), -8192, 8191);

        int k = 1;
        while (k < 64) {
            const i32 rs = br.decodeHuff(acTab);
            if (rs < 0) return false;
            const int r = rs >> 4;
            const int s = rs & 0x0F;
            if (s == 0) {
                if (r == 0) break; // EOB
                if (r == 15) {
                    k += 16;
                    if (k > 64) return false;
                    continue;
                }
                return false;
            }
            k += r;
            if (k >= 64) return false;
            const i32 bits = br.receiveBits(s);
            if (bits < 0) return false;
            const i32 val = extendSign(static_cast<u32>(bits), s);
            block[kZigZag[static_cast<size_t>(k)]] = clampI64ToI32(static_cast<i64>(val) * static_cast<i64>(qt[static_cast<size_t>(k)]), -8192, 8191);
            ++k;
        }

        idct8x8(block, dst, dstStride);
        return true;
    }

    struct RollingStripBuffers {
        std::array<std::vector<u8>, 4> stripA{};
        std::array<std::vector<u8>, 4> stripB{};
        std::array<std::vector<u8>, 4> prevRow{};
        std::array<std::vector<u8>, 4> upsampleScratch{};
        bool useAAsCur = true;

        void init(const JpegDecoder& dec) {
            for (u32 c = 0u; c < dec.numComponents; ++c) {
                const size_t stripSize = static_cast<size_t>(dec.comps[c].stride) * (static_cast<size_t>(dec.comps[c].v) * 8u);
                stripA[c].resize(stripSize);
                stripB[c].resize(stripSize);
                prevRow[c].resize(dec.comps[c].stride);
                if (dec.comps[c].h != dec.maxH || dec.comps[c].v != dec.maxV) {
                    upsampleScratch[c].resize(dec.width);
                }
            }
            useAAsCur = true;
        }

        std::array<std::vector<u8>, 4>& cur() noexcept { return useAAsCur ? stripA : stripB; }
        std::array<std::vector<u8>, 4>& next() noexcept { return useAAsCur ? stripB : stripA; }
        void swapStrips() noexcept { useAAsCur = !useAAsCur; }
    };

    void emitMcuRowFromStrips(u32 my,
                              bool hasNextStrip,
                              RollingStripBuffers& sb,
                              ColorSpace cs,
                              std::vector<u8>& outRgba) const noexcept {
        const auto& curStrips = sb.cur();
        const auto& nextStrips = sb.next();
        const u32 yStart = my * mcuPixelH;
        const u32 yEnd = std::min(height, yStart + mcuPixelH);

        auto getRow = [&](u32 c, u32 cy) noexcept -> const u8* {
            const ComponentInfo& ci = comps[c];
            const u32 stripRows = ci.v * 8u;
            const u32 baseRow = my * stripRows;
            if (cy < baseRow) {
                return sb.prevRow[c].data();
            }
            const u32 rel = cy - baseRow;
            if (rel < stripRows) {
                return curStrips[c].data() + static_cast<size_t>(rel) * ci.stride;
            }
            if (hasNextStrip) {
                return nextStrips[c].data();
            }
            return curStrips[c].data() + static_cast<size_t>(stripRows - 1u) * ci.stride;
        };

        const size_t dstRowBytes = static_cast<size_t>(width) * 4u;
        for (u32 y = yStart; y < yEnd; ++y) {
            const u8* compRows[4]{};
            for (u32 c = 0u; c < numComponents; ++c) {
                compRows[c] = upsampleRow(c, y, sb.upsampleScratch[c], getRow);
            }
            convertRowToRgba8(cs, compRows, outRgba.data() + static_cast<size_t>(y) * dstRowBytes);
        }

        // Save bottom row of cur strip for the next MCU row's top vertical upsample boundary.
        for (u32 c = 0u; c < numComponents; ++c) {
            const ComponentInfo& ci = comps[c];
            const u32 lastRel = ci.v * 8u - 1u;
            std::memcpy(sb.prevRow[c].data(),
                        curStrips[c].data() + static_cast<size_t>(lastRel) * ci.stride,
                        ci.stride);
        }
    }

    bool decodeBaselineStreaming(BitReader& br,
                                 u32 ns,
                                 const u32 scanComp[4],
                                 const u8 scanTd[4],
                                 const u8 scanTa[4],
                                 u64 outRgbaBytes,
                                 std::vector<u8>& outRgba) {
        u64 stripBytes = 0;
        u64 peak = 0;
        if (!calcStripScratchBytes(stripBytes) ||
            !checkedAddU64(outRgbaBytes, stripBytes, peak) ||
            peak > ExpansionBudget::available()) {
            return false;
        }

        outRgba.resize(static_cast<size_t>(outRgbaBytes));
        RollingStripBuffers sb;
        sb.init(*this);

        std::array<i32, 4> dcPred{};
        const u64 totalMcus = static_cast<u64>(mcuCols) * static_cast<u64>(mcuRows);
        u64 mcuIndex = 0;
        u32 mcusUntilRestart = restartInterval;
        u8 nextRst = 0u;

        auto decodeMcuRowInto = [&](std::array<std::vector<u8>, 4>& dstStrips) -> bool {
            for (u32 mx = 0u; mx < mcuCols; ++mx) {
                for (u32 s = 0u; s < ns; ++s) {
                    const u32 c = scanComp[s];
                    const ComponentInfo& ci = comps[c];
                    const HuffmanTable& dcTab = dcTables[scanTd[s]];
                    const HuffmanTable& acTab = acTables[scanTa[s]];
                    for (u32 vy = 0u; vy < ci.v; ++vy) {
                        for (u32 hx = 0u; hx < ci.h; ++hx) {
                            const size_t bx = static_cast<size_t>(mx) * ci.h + hx;
                            u8* blockDst = dstStrips[c].data() +
                                           static_cast<size_t>(vy * 8u) * ci.stride + bx * 8u;
                            if (!decodeBaselineBlock(br, c, dcTab, acTab, dcPred[c], blockDst, ci.stride)) {
                                return false;
                            }
                        }
                    }
                }
                ++mcuIndex;
                if (restartInterval > 0u) {
                    --mcusUntilRestart;
                    if (mcusUntilRestart == 0u && mcuIndex < totalMcus) {
                        if (!br.consumeRestartMarker(nextRst)) return false;
                        nextRst = static_cast<u8>((nextRst + 1u) & 7u);
                        dcPred.fill(0);
                        mcusUntilRestart = restartInterval;
                    }
                }
            }
            return true;
        };

        const ColorSpace cs = detectColorSpace();
        if (!decodeMcuRowInto(sb.cur())) return false;
        for (u32 my = 0u; my < mcuRows; ++my) {
            const bool hasNext = (my + 1u < mcuRows);
            if (hasNext && !decodeMcuRowInto(sb.next())) return false;
            emitMcuRowFromStrips(my, hasNext, sb, cs, outRgba);
            sb.swapStrips();
        }
        streamedOutput = true;
        return true;
    }

    bool decodeSequentialScanToPlanes(BitReader& br,
                                      u32 ns,
                                      const u32 scanComp[4],
                                      const u8 scanTd[4],
                                      const u8 scanTa[4],
                                      u64 outRgbaBytes) {
        if (!allocateSamplePlanes(outRgbaBytes)) return false;

        std::array<i32, 4> dcPred{};
        u32 mcusUntilRestart = restartInterval;
        u8 nextRst = 0u;

        if (ns == 1u) {
            const u32 c = scanComp[0];
            const ComponentInfo& ci = comps[c];
            const HuffmanTable& dcTab = dcTables[scanTd[0]];
            const HuffmanTable& acTab = acTables[scanTa[0]];
            const u64 totalBlocks = static_cast<u64>(ci.scanBlocksX) * static_cast<u64>(ci.scanBlocksY);
            u64 blockIndex = 0;

            for (u32 by = 0u; by < ci.scanBlocksY; ++by) {
                for (u32 bx = 0u; bx < ci.scanBlocksX; ++bx) {
                    u8* dst = samplePlanes[c].data() +
                              static_cast<size_t>(by * 8u) * ci.stride + static_cast<size_t>(bx) * 8u;
                    if (!decodeBaselineBlock(br, c, dcTab, acTab, dcPred[c], dst, ci.stride)) {
                        return false;
                    }
                    ++blockIndex;
                    if (restartInterval > 0u) {
                        --mcusUntilRestart;
                        if (mcusUntilRestart == 0u && blockIndex < totalBlocks) {
                            if (!br.consumeRestartMarker(nextRst)) return false;
                            nextRst = static_cast<u8>((nextRst + 1u) & 7u);
                            dcPred.fill(0);
                            mcusUntilRestart = restartInterval;
                        }
                    }
                }
            }
            return true;
        }

        const u64 totalMcus = static_cast<u64>(mcuCols) * static_cast<u64>(mcuRows);
        u64 mcuIndex = 0;
        for (u32 my = 0u; my < mcuRows; ++my) {
            for (u32 mx = 0u; mx < mcuCols; ++mx) {
                for (u32 s = 0u; s < ns; ++s) {
                    const u32 c = scanComp[s];
                    const ComponentInfo& ci = comps[c];
                    const HuffmanTable& dcTab = dcTables[scanTd[s]];
                    const HuffmanTable& acTab = acTables[scanTa[s]];
                    for (u32 vy = 0u; vy < ci.v; ++vy) {
                        const u32 by = my * ci.v + vy;
                        for (u32 hx = 0u; hx < ci.h; ++hx) {
                            const u32 bx = mx * ci.h + hx;
                            u8* dst = samplePlanes[c].data() +
                                      static_cast<size_t>(by * 8u) * ci.stride + static_cast<size_t>(bx) * 8u;
                            if (!decodeBaselineBlock(br, c, dcTab, acTab, dcPred[c], dst, ci.stride)) {
                                return false;
                            }
                        }
                    }
                }
                ++mcuIndex;
                if (restartInterval > 0u) {
                    --mcusUntilRestart;
                    if (mcusUntilRestart == 0u && mcuIndex < totalMcus) {
                        if (!br.consumeRestartMarker(nextRst)) return false;
                        nextRst = static_cast<u8>((nextRst + 1u) & 7u);
                        dcPred.fill(0);
                        mcusUntilRestart = restartInterval;
                    }
                }
            }
        }
        return true;
    }

    bool decodeProgressiveScan(BitReader& br,
                               u32 ns,
                               const u32 scanComp[4],
                               const u8 scanTd[4],
                               const u8 scanTa[4],
                               u8 ss,
                               u8 se,
                               u8 ah,
                               u8 al,
                               u64 outRgbaBytes) {
        if (!allocateProgressiveCoeffs(outRgbaBytes)) return false;

        std::array<i32, 4> dcPred{};
        u32 eobRun = 0u;
        u32 mcusUntilRestart = restartInterval;
        u8 nextRst = 0u;

        // 1. Progressive DC scan (Ss == 0, Se == 0): interleaved or non-interleaved.
        if (ss == 0u) {
            const i32 scale = 1 << al;
            auto decodeDcBlock = [&](u32 c, u32 bx, u32 by, u8 td) noexcept -> bool {
                const size_t offset = (static_cast<size_t>(by) * comps[c].allocBlocksX + bx) * 64u;
                i16& dcCoeff = coeffPlanes[c][offset];
                if (ah == 0u) {
                    const i32 sym = br.decodeHuff(dcTables[td]);
                    if (sym < 0 || sym > 15) return false;
                    i32 diff = 0;
                    if (sym > 0) {
                        const i32 bits = br.receiveBits(sym);
                        if (bits < 0) return false;
                        diff = extendSign(static_cast<u32>(bits), sym);
                    }
                    dcPred[c] = clampI64ToI32(static_cast<i64>(dcPred[c]) + diff, -32768, 32767);
                    dcCoeff = clampI64ToI16(static_cast<i64>(dcPred[c]) * scale);
                } else {
                    const i32 bit = br.receiveBits(1);
                    if (bit < 0) return false;
                    if (bit != 0) {
                        // Two's-complement point transform refinement for DC (ITU-T T.81 G.1.2.1).
                        dcCoeff = clampI64ToI16(static_cast<i64>(dcCoeff) + scale);
                    }
                }
                return true;
            };

            if (ns == 1u) {
                const u32 c = scanComp[0];
                const ComponentInfo& ci = comps[c];
                const u64 totalBlocks = static_cast<u64>(ci.scanBlocksX) * static_cast<u64>(ci.scanBlocksY);
                u64 blockIndex = 0;
                for (u32 by = 0u; by < ci.scanBlocksY; ++by) {
                    for (u32 bx = 0u; bx < ci.scanBlocksX; ++bx) {
                        if (!decodeDcBlock(c, bx, by, scanTd[0])) return false;
                        ++blockIndex;
                        if (restartInterval > 0u) {
                            --mcusUntilRestart;
                            if (mcusUntilRestart == 0u && blockIndex < totalBlocks) {
                                if (!br.consumeRestartMarker(nextRst)) return false;
                                nextRst = static_cast<u8>((nextRst + 1u) & 7u);
                                dcPred.fill(0);
                                mcusUntilRestart = restartInterval;
                            }
                        }
                    }
                }
                return true;
            }

            const u64 totalMcus = static_cast<u64>(mcuCols) * static_cast<u64>(mcuRows);
            u64 mcuIndex = 0;
            for (u32 my = 0u; my < mcuRows; ++my) {
                for (u32 mx = 0u; mx < mcuCols; ++mx) {
                    for (u32 s = 0u; s < ns; ++s) {
                        const u32 c = scanComp[s];
                        const ComponentInfo& ci = comps[c];
                        for (u32 vy = 0u; vy < ci.v; ++vy) {
                            const u32 by = my * ci.v + vy;
                            for (u32 hx = 0u; hx < ci.h; ++hx) {
                                const u32 bx = mx * ci.h + hx;
                                if (!decodeDcBlock(c, bx, by, scanTd[s])) return false;
                            }
                        }
                    }
                    ++mcuIndex;
                    if (restartInterval > 0u) {
                        --mcusUntilRestart;
                        if (mcusUntilRestart == 0u && mcuIndex < totalMcus) {
                            if (!br.consumeRestartMarker(nextRst)) return false;
                            nextRst = static_cast<u8>((nextRst + 1u) & 7u);
                            dcPred.fill(0);
                            mcusUntilRestart = restartInterval;
                        }
                    }
                }
            }
            return true;
        }

        // 2. Progressive AC scan (Ss > 0, always non-interleaved: Ns == 1).
        const u32 c = scanComp[0];
        const ComponentInfo& ci = comps[c];
        const HuffmanTable& acTab = acTables[scanTa[0]];
        const u64 totalBlocks = static_cast<u64>(ci.scanBlocksX) * static_cast<u64>(ci.scanBlocksY);
        const i32 p1 = 1 << al;
        const i32 m1 = -p1;
        u64 blockIndex = 0;

        for (u32 by = 0u; by < ci.scanBlocksY; ++by) {
            for (u32 bx = 0u; bx < ci.scanBlocksX; ++bx) {
                i16* block = coeffPlanes[c].data() +
                             (static_cast<size_t>(by) * ci.allocBlocksX + bx) * 64u;

                if (ah == 0u) {
                    // AC First scan (ITU-T T.81 Figure G.6)
                    if (eobRun > 0u) {
                        --eobRun;
                    } else {
                        int k = ss;
                        while (k <= static_cast<int>(se)) {
                            const i32 rs = br.decodeHuff(acTab);
                            if (rs < 0) return false;
                            const int r = rs >> 4;
                            const int s = rs & 0x0F;
                            if (s == 0) {
                                if (r == 15) {
                                    k += 16;
                                    if (k > static_cast<int>(se) + 1) return false;
                                } else {
                                    eobRun = 1u << r;
                                    if (r > 0) {
                                        const i32 extra = br.receiveBits(r);
                                        if (extra < 0) return false;
                                        eobRun += static_cast<u32>(extra);
                                    }
                                    --eobRun;
                                    break;
                                }
                            } else {
                                k += r;
                                if (k > static_cast<int>(se)) return false;
                                const i32 bits = br.receiveBits(s);
                                if (bits < 0) return false;
                                const i32 val = extendSign(static_cast<u32>(bits), s);
                                block[k] = clampI64ToI16(static_cast<i64>(val) * p1);
                                ++k;
                            }
                        }
                    }
                } else {
                    // AC Refinement scan (ITU-T T.81 Figure G.7)
                    auto refineCoeff = [&](i16& coeff) noexcept -> bool {
                        const i32 bit = br.receiveBits(1);
                        if (bit < 0) return false;
                        if (bit != 0) {
                            coeff = clampI64ToI16(static_cast<i64>(coeff) + (coeff > 0 ? p1 : m1));
                        }
                        return true;
                    };

                    int k = ss;
                    if (eobRun == 0u) {
                        while (k <= static_cast<int>(se)) {
                            const i32 rs = br.decodeHuff(acTab);
                            if (rs < 0) return false;
                            int r = rs >> 4;
                            const int s = rs & 0x0F;
                            i32 newVal = 0;

                            if (s != 0) {
                                if (s != 1) return false;
                                const i32 signBit = br.receiveBits(1);
                                if (signBit < 0) return false;
                                newVal = (signBit != 0) ? p1 : m1;
                            } else if (r != 15) {
                                eobRun = 1u << r;
                                if (r > 0) {
                                    const i32 extra = br.receiveBits(r);
                                    if (extra < 0) return false;
                                    eobRun += static_cast<u32>(extra);
                                }
                                break;
                            }

                            // Advance past r zero coefficients (16 for ZRL when s == 0, r == 15),
                            // refining any previously non-zero coefficients encountered along the way.
                            bool placed = false;
                            while (k <= static_cast<int>(se)) {
                                if (block[k] != 0) {
                                    if (!refineCoeff(block[k])) return false;
                                } else {
                                    if (r == 0) {
                                        if (s != 0) {
                                            block[k] = static_cast<i16>(newVal);
                                        }
                                        placed = true;
                                        ++k;
                                        break;
                                    }
                                    --r;
                                }
                                ++k;
                            }
                            if (!placed) return false;
                        }
                    }

                    if (eobRun > 0u) {
                        while (k <= static_cast<int>(se)) {
                            if (block[k] != 0) {
                                if (!refineCoeff(block[k])) return false;
                            }
                            ++k;
                        }
                        --eobRun;
                    }
                }

                ++blockIndex;
                if (restartInterval > 0u) {
                    --mcusUntilRestart;
                    if (mcusUntilRestart == 0u && blockIndex < totalBlocks) {
                        if (!br.consumeRestartMarker(nextRst)) return false;
                        nextRst = static_cast<u8>((nextRst + 1u) & 7u);
                        eobRun = 0u;
                        mcusUntilRestart = restartInterval;
                    }
                }
            }
        }
        return true;
    }

    bool parseSosAndDecode(std::span<const u8> bytes,
                           std::span<const u8> seg,
                           size_t entropyStart,
                           u64 outRgbaBytes,
                           std::vector<u8>& outRgba,
                           size_t& outNextPos) {
        if (!seenSof || seg.size() < 4u) return false;
        const u8 ns = seg[0];
        if (ns == 0u || ns > numComponents || ns > 4u) return false;
        if (seg.size() != 1u + static_cast<size_t>(ns) * 2u + 3u) return false;

        u32 scanComp[4]{};
        u8 scanTd[4]{};
        u8 scanTa[4]{};
        bool usedComp[4]{};

        for (u32 s = 0u; s < ns; ++s) {
            const u8 cs = seg[1u + s * 2u];
            const u8 tdTa = seg[2u + s * 2u];
            const u8 td = tdTa >> 4;
            const u8 ta = tdTa & 0x0Fu;
            if (td > 3u || ta > 3u) return false;

            u32 compIdx = numComponents;
            for (u32 c = 0u; c < numComponents; ++c) {
                if (comps[c].id == cs) {
                    compIdx = c;
                    break;
                }
            }
            if (compIdx >= numComponents || usedComp[compIdx]) return false;
            usedComp[compIdx] = true;
            scanComp[s] = compIdx;
            scanTd[s] = td;
            scanTa[s] = ta;
        }

        const u8 ss = seg[1u + static_cast<size_t>(ns) * 2u];
        const u8 se = seg[2u + static_cast<size_t>(ns) * 2u];
        const u8 ahAl = seg[3u + static_cast<size_t>(ns) * 2u];
        const u8 ah = ahAl >> 4;
        const u8 al = ahAl & 0x0Fu;

        if (!isProgressive) {
            if (ss != 0u || se != 63u || ah != 0u || al != 0u) return false;
            for (u32 s = 0u; s < ns; ++s) {
                if (!quantValid[comps[scanComp[s]].tq]) return false;
                if (!dcTables[scanTd[s]].valid || !acTables[scanTa[s]].valid) return false;
            }
        } else {
            if (ss > se || se > 63u || ah > 13u || al > 13u) return false;
            if (ah != 0u && ah != al + 1u) return false;
            if (ss == 0u) {
                if (se != 0u) return false;
                if (ah == 0u) {
                    for (u32 s = 0u; s < ns; ++s) {
                        if (!dcTables[scanTd[s]].valid) return false;
                    }
                }
            } else {
                if (ns != 1u) return false;
                if (!acTables[scanTa[0]].valid) return false;
            }
        }

        BitReader br(bytes, entropyStart);

        bool ok = false;
        if (isProgressive) {
            ok = decodeProgressiveScan(br, ns, scanComp, scanTd, scanTa, ss, se, ah, al, outRgbaBytes);
        } else if (ns == numComponents && !samplePlanesAllocated && !streamedOutput) {
            ok = decodeBaselineStreaming(br, ns, scanComp, scanTd, scanTa, outRgbaBytes, outRgba);
        } else {
            if (streamedOutput) return false; // Duplicate full scan in sequential JPEG
            ok = decodeSequentialScanToPlanes(br, ns, scanComp, scanTd, scanTa, outRgbaBytes);
        }

        if (!ok) return false;
        for (u32 s = 0u; s < ns; ++s) comps[scanComp[s]].seenInScan = true;
        outNextPos = br.finishScan();
        return true;
    }

    bool finalizeProgressiveOutput(u64 outRgbaBytes, std::vector<u8>& outRgba) {
        for (u32 c = 0u; c < numComponents; ++c) {
            if (!quantValid[comps[c].tq]) return false;
        }
        outRgba.resize(static_cast<size_t>(outRgbaBytes));
        RollingStripBuffers sb;
        sb.init(*this);

        auto idctMcuRowInto = [&](u32 my, std::array<std::vector<u8>, 4>& dstStrips) noexcept {
            i32 block[64];
            for (u32 c = 0u; c < numComponents; ++c) {
                const ComponentInfo& ci = comps[c];
                const auto& qt = quantTables[ci.tq];
                const i16* cPlane = coeffPlanes[c].data();
                u8* strip = dstStrips[c].data();
                for (u32 vy = 0u; vy < ci.v; ++vy) {
                    const u32 by = my * ci.v + vy;
                    for (u32 bx = 0u; bx < ci.allocBlocksX; ++bx) {
                        const i16* src = cPlane + (static_cast<size_t>(by) * ci.allocBlocksX + bx) * 64u;
                        for (size_t k = 0; k < 64u; ++k) {
                            block[kZigZag[k]] = clampI64ToI32(static_cast<i64>(src[k]) * static_cast<i64>(qt[k]), -8192, 8191);
                        }
                        u8* dst = strip + static_cast<size_t>(vy * 8u) * ci.stride + static_cast<size_t>(bx) * 8u;
                        idct8x8(block, dst, ci.stride);
                    }
                }
            }
        };

        const ColorSpace cs = detectColorSpace();
        idctMcuRowInto(0u, sb.cur());
        for (u32 my = 0u; my < mcuRows; ++my) {
            const bool hasNext = (my + 1u < mcuRows);
            if (hasNext) idctMcuRowInto(my + 1u, sb.next());
            emitMcuRowFromStrips(my, hasNext, sb, cs, outRgba);
            sb.swapStrips();
        }
        return true;
    }

    bool finalizeSamplePlanesOutput(u64 outRgbaBytes, std::vector<u8>& outRgba) const {
        outRgba.resize(static_cast<size_t>(outRgbaBytes));
        std::array<std::vector<u8>, 4> upsampleScratch{};
        for (u32 c = 0u; c < numComponents; ++c) {
            if (comps[c].h != maxH || comps[c].v != maxV) {
                upsampleScratch[c].resize(width);
            }
        }
        auto getRow = [&](u32 c, u32 cy) noexcept -> const u8* {
            return samplePlanes[c].data() + static_cast<size_t>(cy) * comps[c].stride;
        };
        const ColorSpace cs = detectColorSpace();
        const size_t dstRowBytes = static_cast<size_t>(width) * 4u;
        for (u32 y = 0u; y < height; ++y) {
            const u8* compRows[4]{};
            for (u32 c = 0u; c < numComponents; ++c) {
                compRows[c] = upsampleRow(c, y, upsampleScratch[c], getRow);
            }
            convertRowToRgba8(cs, compRows, outRgba.data() + static_cast<size_t>(y) * dstRowBytes);
        }
        return true;
    }
};

bool decodeJpegImpl(std::span<const u8> bytes,
                    u32& outW,
                    u32& outH,
                    std::vector<u8>& outRgba,
                    u32 maxDim) {
    if (!isJpegBytes(bytes)) return false;

    JpegDecoder dec{};
    u64 outRgbaBytes = 0;
    bool seenEoi = false;
    bool seenAnyScan = false;

    size_t pos = 2u; // Past SOI (0xFF 0xD8)
    while (pos < bytes.size()) {
        if (bytes[pos] != 0xFFu) return false;
        while (pos < bytes.size() && bytes[pos] == 0xFFu) ++pos;
        if (pos >= bytes.size()) return false;

        const u8 marker = bytes[pos++];
        if (marker == 0x00u) return false;
        if (marker == 0xD9u) { // EOI
            seenEoi = true;
            break;
        }
        if (marker == 0xD8u) return false; // Unexpected duplicate SOI
        if (marker == 0x01u || (marker >= 0xD0u && marker <= 0xD7u)) {
            // TEM or stray trailing RST marker between scans.
            continue;
        }

        if (bytes.size() - pos < 2u) return false;
        const u16 segLen = readBe16(bytes.data() + pos);
        if (segLen < 2u || static_cast<size_t>(segLen) > bytes.size() - pos) return false;
        const auto seg = bytes.subspan(pos + 2u, static_cast<size_t>(segLen) - 2u);
        pos += static_cast<size_t>(segLen);

        switch (marker) {
            case 0xC0u: // SOF0 Baseline DCT
            case 0xC1u: // SOF1 Extended Sequential DCT
            case 0xC2u: // SOF2 Progressive DCT
            {
                if (!dec.parseSof(marker, seg, maxDim)) return false;
                u64 pixels = 0;
                if (!checkedMulU64(dec.width, dec.height, pixels) ||
                    !checkedMulU64(pixels, 4ull, outRgbaBytes) ||
                    outRgbaBytes > outRgba.max_size() ||
                    outRgbaBytes > ExpansionBudget::available()) {
                    return false;
                }
                break;
            }
            case 0xC3u: case 0xC5u: case 0xC6u: case 0xC7u:
            case 0xC9u: case 0xCAu: case 0xCBu:
            case 0xCDu: case 0xCEu: case 0xCFu:
                // Lossless, hierarchical, or arithmetic-coded SOF: unsupported.
                return false;
            case 0xC4u: // DHT
                if (!dec.parseDht(seg)) return false;
                break;
            case 0xDBu: // DQT
                if (!dec.parseDqt(seg)) return false;
                break;
            case 0xDDu: // DRI
                if (seg.size() != 2u) return false;
                dec.restartInterval = readBe16(seg.data());
                break;
            case 0xE0u: // APP0 (JFIF)
                if (seg.size() >= 5u && std::memcmp(seg.data(), "JFIF\0", 5u) == 0) {
                    dec.hasJfif = true;
                }
                break;
            case 0xEEu: // APP14 (Adobe)
                if (seg.size() >= 12u && std::memcmp(seg.data(), "Adobe", 5u) == 0) {
                    dec.hasAdobe = true;
                    dec.adobeTransform = seg[11];
                }
                break;
            case 0xDAu: // SOS
            {
                size_t nextPos = pos;
                if (!dec.parseSosAndDecode(bytes, seg, pos, outRgbaBytes, outRgba, nextPos)) {
                    return false;
                }
                seenAnyScan = true;
                pos = nextPos;
                break;
            }
            default:
                // Skip APPn, COM, and other auxiliary markers cleanly.
                break;
        }
    }

    if (!dec.seenSof || !seenAnyScan || !seenEoi) return false;
    for (u32 c = 0u; c < dec.numComponents; ++c) {
        if (!dec.comps[c].seenInScan) return false;
    }

    if (dec.isProgressive) {
        if (!dec.finalizeProgressiveOutput(outRgbaBytes, outRgba)) return false;
    } else if (!dec.streamedOutput) {
        if (!dec.samplePlanesAllocated || !dec.finalizeSamplePlanesOutput(outRgbaBytes, outRgba)) return false;
    }

    outW = dec.width;
    outH = dec.height;
    return true;
}

} // namespace

bool isJpegBytes(std::span<const u8> bytes) noexcept {
    return bytes.size() >= 3u && bytes[0] == 0xFFu && bytes[1] == 0xD8u && bytes[2] == 0xFFu;
}

bool decodeJpegRgba8(std::span<const u8> bytes,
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
        if (decodeJpegImpl(bytes, outW, outH, outRgba, maxDim)) return true;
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
