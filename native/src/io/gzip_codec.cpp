#include "io/gzip_codec.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>

namespace frame::io {

namespace {

template<class F> bool checkedDecode(std::vector<u8>& out, std::string* error, F&& decode) {
    if (error) error->clear();
#if defined(__cpp_exceptions)
    try {
#endif
        if (decode()) return true;
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) {
        if (error) *error = "Deflate allocation failed";
    } catch (const std::length_error&) {
        if (error) *error = "Deflate exceeds addressable storage";
    }
#endif
    out.clear();
    if (error && error->empty()) *error = "Invalid or truncated deflate stream";
    return false;
}

bool canAppend(const std::vector<u8>& out, size_t count, u64 limit, u64 emitted = 0) {
    return count <= out.max_size() - out.size() &&
           (!limit || (emitted <= limit && out.size() <= limit - emitted && count <= limit - emitted - out.size()));
}

constexpr std::array<u32, 256> makeCrc32Table() {
    std::array<u32, 256> table{};
    for (u32 i = 0; i < 256; ++i) {
        u32 c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        table[i] = c;
    }
    return table;
}

constexpr auto kCrc32Table = makeCrc32Table();

u32 updateCrc(u32 crc, std::span<const u8> data) {
    for (u8 b : data) crc = kCrc32Table[(crc ^ b) & 255] ^ (crc >> 8);
    return crc;
}

// RFC 1951 references at most 32 KiB of history. Flush complete windows
// without breaking overlapping matches or relying on the trailer's ISIZE.
struct GzipWindow {
    const GzipConsumer& consume;
    u64 emitted = 0;
    u32 crc = ~0u;

    bool flush(std::vector<u8>& bytes, bool last = false) {
        constexpr size_t window = 32768;
        if (!last && bytes.size() < 2 * window) return true;
        const size_t n = last ? bytes.size() : (bytes.size() / window - 1) * window;
        const auto block = std::span<const u8>(bytes).first(n);
        if (n && !consume(block)) return false;
        crc = updateCrc(crc, block);
        emitted += n;
        if (n < bytes.size()) std::memmove(bytes.data(), bytes.data() + n, bytes.size() - n);
        bytes.resize(bytes.size() - n);
        return true;
    }
};

struct BitReader {
    const u8* data = nullptr;
    size_t    size = 0;
    size_t    pos  = 0;
    u64       bits = 0;
    int       nbits = 0;

    void fill(int need) {
        if (nbits >= need) return;
        // A code requests at most 15 bits. A word fits even with the
        // partial code, and the stored-block reader drains any lookahead.
        if (size - pos >= sizeof(u32)) {
            u32 word;
            std::memcpy(&word, data + pos, sizeof(word));
            if constexpr (std::endian::native == std::endian::big) word = std::byteswap(word);
            bits |= static_cast<u64>(word) << nbits;
            nbits += 32;
            pos += sizeof(word);
            return;
        }
        while (nbits < need && pos < size) {
            bits |= static_cast<u64>(data[pos++]) << nbits;
            nbits += 8;
        }
    }

    bool readBits(int count, u32& out) {
        if (count == 0) {
            out = 0;
            return true;
        }
        fill(count);
        if (nbits < count) return false;
        out = static_cast<u32>(bits & ((1ull << count) - 1ull));
        bits >>= count;
        nbits -= count;
        return true;
    }

    void alignToByte() {
        const int drop = nbits & 7;
        bits >>= drop;
        nbits -= drop;
    }

    bool readAlignedBytes(u8* dst, size_t count) {
        alignToByte();
        size_t copied = 0;
        while (nbits >= 8 && copied < count) {
            dst[copied++] = static_cast<u8>(bits & 0xFFu);
            bits >>= 8;
            nbits -= 8;
        }
        const size_t rem = count - copied;
        if (rem > size - pos) return false;
        if (rem > 0) {
            std::memcpy(dst + copied, data + pos, rem);
            pos += rem;
        }
        return true;
    }

    size_t remainingBytes() const {
        return (size - pos) + static_cast<size_t>(nbits / 8);
    }
};

// Prefix entries and fixed Huffman symbols use at most nine bits.
constexpr u32 reverseCode(u32 code, int length) {
    static constexpr auto reversed = [] {
        std::array<u8, 256> r{};
        for (unsigned i = 1; i < r.size(); ++i)
            r[i] = static_cast<u8>((r[i >> 1] >> 1) | ((i & 1u) << 7));
        return r;
    }();
    return (reversed[code >> 1] | ((code & 1u) << 8)) >> (9 - length);
}

struct HuffmanTree {
    static constexpr int kMaxBits = 15;
    static constexpr int kPrefixBits = 9;
    std::array<u16, 1 << kPrefixBits> prefix{};
    std::array<u16, kMaxBits + 1> counts{};
    std::array<u16, 320>          symbols{};
    u16                           maxLen = 0;

    bool build(std::span<const u8> lengths, bool requireComplete = false) {
        counts.fill(0);
        maxLen = 0;
        for (u8 len : lengths) {
            if (len > kMaxBits) return false;
            if (len > 0) {
                ++counts[len];
                if (len > maxLen) maxLen = len;
            }
        }
        if (maxLen == 0) return true;

        int left = 1;
        for (int len = 1; len <= kMaxBits; ++len) {
            left <<= 1;
            left -= static_cast<int>(counts[len]);
            if (left < 0) return false; // Oversubscribed Huffman tree
        }

        // RFC 1951 permits an incomplete one-symbol literal/distance tree,
        // but no longer incomplete trees.
        if (left > 0 && (requireComplete || !(maxLen == 1 && counts[1] == 1))) return false;
        std::array<u16, kMaxBits + 1> offsets{};
        for (int len = 1; len < kMaxBits; ++len) {
            offsets[len + 1] = static_cast<u16>(offsets[len] + counts[len]);
        }

        for (size_t sym = 0; sym < lengths.size(); ++sym) {
            const u8 len = lengths[sym];
            if (len != 0) {
                const u16 idx = offsets[len]++;
                if (idx >= symbols.size()) return false;
                symbols[idx] = static_cast<u16>(sym);
            }
        }
        // Short canonical codes cover most literals and distances. DEFLATE
        // packs them MSB first in an LSB-first buffer. Replicate suffixes
        // so a single lookup also works near the last byte of a block.
        prefix.fill(0);
        unsigned code = 0, index = 0;
        for (int len = 1; len <= kPrefixBits; ++len) {
            code <<= 1;
            for (unsigned j=0;j<counts[len];++j,++code) {
                unsigned k = reverseCode(code, len);
                const auto entry=static_cast<u16>((symbols[index++]<<4)|len);
                for (;k<prefix.size();k+=1u<<len) prefix[k]=entry;
            }
        }
        return true;
    }

    bool decode(BitReader& br, u16& outSym) const {
        if (maxLen == 0) return false;
        br.fill(kPrefixBits);
        const u16 entry=prefix[br.bits & (prefix.size()-1)];
        if (entry) {
            const int len=entry&15;
            if (br.nbits<len) return false;
            br.nbits-=len;
            br.bits>>=len;
            outSym=entry>>4;
            return true;
        }
        int code  = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= static_cast<int>(maxLen); ++len) {
            u32 bit = 0;
            if (!br.readBits(1, bit)) return false;
            code |= static_cast<int>(bit);
            const int cnt = static_cast<int>(counts[len]);
            if (code - cnt < first) {
                outSym = symbols[static_cast<size_t>(index + (code - first))];
                return true;
            }
            index += cnt;
            first = (first + cnt) << 1;
            code <<= 1;
        }
        return false;
    }
};

constexpr std::array<u16, 29> kLenBase = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};
constexpr std::array<u8, 29> kLenExtra = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};
constexpr std::array<u16, 30> kDistBase = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
};
constexpr std::array<u8, 30> kDistExtra = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};
constexpr std::array<u8, 19> kCodeLenOrder = {
    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
};

bool buildFixedTrees(HuffmanTree& litLen, HuffmanTree& dist) {
    std::array<u8, 288> ll{};
    for (int i = 0; i <= 143; ++i) ll[i] = 8;
    for (int i = 144; i <= 255; ++i) ll[i] = 9;
    for (int i = 256; i <= 279; ++i) ll[i] = 7;
    for (int i = 280; i <= 287; ++i) ll[i] = 8;
    std::array<u8, 32> dd{};
    dd.fill(5);
    return litLen.build(ll) && dist.build(dd);
}

bool inflateBlockHuffman(BitReader& br,
                         const HuffmanTree& litLen,
                         const HuffmanTree& dist,
                         std::vector<u8>& out,
                         u64 maxDecodedBytes,
                         std::string* outError,
                         GzipWindow* window) {
    for (;;) {
        if (window && !window->flush(out)) return false;
        u16 sym = 0;
        if (!litLen.decode(br, sym)) {
            if (outError) *outError = "Invalid deflate literal/length symbol";
            return false;
        }
        if (sym < 256) {
            if (!canAppend(out, 1, maxDecodedBytes, window ? window->emitted : 0)) {
                if (outError) *outError = "Deflate output exceeds available storage";
                return false;
            }
            out.push_back(static_cast<u8>(sym));
        } else if (sym == 256) {
            return true;
        } else {
            const u32 lenIdx = static_cast<u32>(sym) - 257u;
            if (lenIdx >= kLenBase.size()) {
                if (outError) *outError = "Invalid deflate length code";
                return false;
            }
            u32 extra = 0;
            if (!br.readBits(kLenExtra[lenIdx], extra)) {
                if (outError) *outError = "Truncated deflate length extra bits";
                return false;
            }
            const u32 length = static_cast<u32>(kLenBase[lenIdx]) + extra;

            u16 distSym = 0;
            if (!dist.decode(br, distSym) || distSym >= kDistBase.size()) {
                if (outError) *outError = "Invalid deflate distance symbol";
                return false;
            }
            u32 distExtra = 0;
            if (!br.readBits(kDistExtra[distSym], distExtra)) {
                if (outError) *outError = "Truncated deflate distance extra bits";
                return false;
            }
            const u32 distance = static_cast<u32>(kDistBase[distSym]) + distExtra;
            if (distance == 0 || distance > out.size()) {
                if (outError) *outError = "Invalid deflate back-reference distance";
                return false;
            }
            if (!canAppend(out, length, maxDecodedBytes, window ? window->emitted : 0)) {
                if (outError) *outError = "Deflate output exceeds available storage";
                return false;
            }
            const size_t start = out.size();
            out.resize(start + length);
            u8* dst = out.data() + start;
            if (length < sizeof(u64)) {
                for (u32 i = 0; i < length; ++i) dst[i] = (dst - distance)[i];
            } else if (distance == 1) {
                std::memset(dst, dst[-1], length);
            } else {
                // An overlapping run repeats its first distance bytes. Copy
                // only disjoint ranges, doubling the initialized prefix.
                u32 copied = std::min(distance, length);
                std::memcpy(dst, dst - distance, copied);
                while (copied < length) {
                    const u32 next = std::min(copied, length - copied);
                    std::memcpy(dst + copied, dst, next);
                    copied += next;
                }
            }
        }
    }
}

struct BitWriter {
    std::vector<u8>& out;
    u64              bits  = 0;
    int              nbits = 0;

    void writeBits(u32 value, int count) {
        bits |= static_cast<u64>(value) << nbits;
        nbits += count;
        while (nbits >= 8) {
            out.push_back(static_cast<u8>(bits & 0xFFu));
            bits >>= 8;
            nbits -= 8;
        }
    }

    void flushByte() {
        if (nbits > 0) {
            out.push_back(static_cast<u8>(bits & 0xFFu));
            bits  = 0;
            nbits = 0;
        }
    }
};

void writeFixedLitLen(BitWriter& bw, u32 sym) {
    static constexpr auto codes = [] {
        std::array<u16, 288> table{};
        for (u32 i = 0; i < table.size(); ++i) {
            const int len = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            const u32 code = i < 144 ? 0x30 + i : i < 256 ? 0x190 + i - 144 : i < 280 ? i - 256 : 0xC0 + i - 280;
            table[i] = static_cast<u16>((reverseCode(code, len) << 4) | len);
        }
        return table;
    }();
    const u16 item = codes[sym];
    bw.writeBits(item >> 4, item & 15);
}

void writeFixedMatch(BitWriter& bw, u32 length, u32 distance) {
    static constexpr auto lengths = [] {
        std::array<u8, 259> table{};
        for (u32 i = 3, j = 0; i < table.size(); ++i) {
            if (j + 1 < kLenBase.size() && kLenBase[j + 1] <= i) ++j;
            table[i] = static_cast<u8>(j);
        }
        return table;
    }();
    const u32 li = lengths[length];
    writeFixedLitLen(bw, 257u + li);
    if (kLenExtra[li]) bw.writeBits(length - kLenBase[li], kLenExtra[li]);

    // Distance symbols after 0..3 split each power-of-two range in two.
    const u32 d = distance - 1;
    const u32 power = std::bit_width(d) - 1u;
    const u32 di = d < 4 ? d : 2 * power + ((d >> (power - 1)) & 1u);
    bw.writeBits(reverseCode(di, 5), 5);
    if (kDistExtra[di]) bw.writeBits(distance - kDistBase[di], kDistExtra[di]);
}

void appendU32LE(std::vector<u8>& out, u32 v) {
    out.push_back(static_cast<u8>(v & 0xFFu));
    out.push_back(static_cast<u8>((v >> 8) & 0xFFu));
    out.push_back(static_cast<u8>((v >> 16) & 0xFFu));
    out.push_back(static_cast<u8>((v >> 24) & 0xFFu));
}

} // namespace

u32 crc32(std::span<const u8> data) {
    return ~updateCrc(~0u, data);
}

static bool decodeDeflate(std::span<const u8> input, std::vector<u8>& out, u64 maxDecodedBytes,
                          std::string* outError, GzipWindow* window) {
    BitReader br{input.data(), input.size(), 0, 0, 0};

    HuffmanTree fixedLitLen{};
    HuffmanTree fixedDist{};
    bool fixedReady = false;

    for (;;) {
        if (window && !window->flush(out)) return false;
        u32 bfinal = 0, btype = 0;
        if (!br.readBits(1, bfinal) || !br.readBits(2, btype)) {
            if (outError) *outError = "Truncated deflate block header";
            return false;
        }
        if (btype == 0) {
            u8 hdr[4]{};
            if (!br.readAlignedBytes(hdr, 4)) {
                if (outError) *outError = "Truncated stored deflate block";
                return false;
            }
            const u16 len  = static_cast<u16>(hdr[0] | (hdr[1] << 8));
            const u16 nlen = static_cast<u16>(hdr[2] | (hdr[3] << 8));
            if (static_cast<u16>(~len) != nlen) {
                if (outError) *outError = "Corrupt stored deflate length";
                return false;
            }
            if (!canAppend(out, len, maxDecodedBytes, window ? window->emitted : 0)) {
                if (outError) *outError = "Deflate output exceeds available storage";
                return false;
            }
            if (len > br.remainingBytes()) { if (outError) *outError = "Truncated stored deflate data"; return false; }
            const size_t start = out.size();
            out.resize(start + len);
            if (len > 0 && !br.readAlignedBytes(out.data() + start, len)) {
                if (outError) *outError = "Truncated stored deflate data";
                return false;
            }
        } else if (btype == 1) {
            if (!fixedReady) {
                buildFixedTrees(fixedLitLen, fixedDist);
                fixedReady = true;
            }
            if (!inflateBlockHuffman(br, fixedLitLen, fixedDist, out, maxDecodedBytes, outError, window)) {
                return false;
            }
        } else if (btype == 2) {
            u32 hlit = 0, hdist = 0, hclen = 0;
            if (!br.readBits(5, hlit) || !br.readBits(5, hdist) || !br.readBits(4, hclen)) {
                if (outError) *outError = "Truncated dynamic Huffman header";
                return false;
            }
            const u32 numLit  = hlit + 257u;
            const u32 numDist = hdist + 1u;
            const u32 numCode = hclen + 4u;
            if (numLit > 286u || numDist > 32u) {
                if (outError) *outError = "Invalid dynamic Huffman counts";
                return false;
            }

            std::array<u8, 19> codeLens{};
            for (u32 i = 0; i < numCode; ++i) {
                u32 v = 0;
                if (!br.readBits(3, v)) {
                    if (outError) *outError = "Truncated dynamic Huffman code lengths";
                    return false;
                }
                codeLens[kCodeLenOrder[i]] = static_cast<u8>(v);
            }
            HuffmanTree codeTree{};
            if (!codeTree.build(codeLens, true)) {
                if (outError) *outError = "Invalid dynamic Huffman code-length tree";
                return false;
            }

            std::array<u8, 286u + 32u> allLens{};
            u32 idx = 0;
            while (idx < numLit + numDist) {
                u16 sym = 0;
                if (!codeTree.decode(br, sym)) {
                    if (outError) *outError = "Invalid dynamic Huffman length code";
                    return false;
                }
                if (sym < 16) {
                    allLens[idx++] = static_cast<u8>(sym);
                } else {
                    u8 repeatVal = 0;
                    u32 repeatCnt = 0;
                    u32 extra = 0;
                    if (sym == 16) {
                        if (idx == 0 || !br.readBits(2, extra)) return false;
                        repeatVal = allLens[idx - 1];
                        repeatCnt = 3u + extra;
                    } else if (sym == 17) {
                        if (!br.readBits(3, extra)) return false;
                        repeatVal = 0;
                        repeatCnt = 3u + extra;
                    } else if (sym == 18) {
                        if (!br.readBits(7, extra)) return false;
                        repeatVal = 0;
                        repeatCnt = 11u + extra;
                    } else {
                        return false;
                    }
                    if (idx + repeatCnt > numLit + numDist) {
                        if (outError) *outError = "Dynamic Huffman repeat overflow";
                        return false;
                    }
                    for (u32 r = 0; r < repeatCnt; ++r) allLens[idx++] = repeatVal;
                }
            }

            if (allLens[256] == 0) { if (outError) *outError = "Deflate tree has no end-of-block code"; return false; }
            HuffmanTree dynLitLen{};
            HuffmanTree dynDist{};
            if (!dynLitLen.build(std::span<const u8>(allLens.data(), numLit)) ||
                !dynDist.build(std::span<const u8>(allLens.data() + numLit, numDist))) {
                if (outError) *outError = "Invalid dynamic Huffman lit/dist tree";
                return false;
            }
            if (!inflateBlockHuffman(br, dynLitLen, dynDist, out, maxDecodedBytes, outError, window)) {
                return false;
            }
        } else {
            if (outError) *outError = "Invalid deflate block type 3";
            return false;
        }
        if (bfinal) break;
    }

    br.alignToByte();
    if (br.remainingBytes() != 0) { if (outError) *outError = "Trailing deflate data"; return false; }
    return true;
}

static bool decodeGzip(std::span<const u8> input, std::vector<u8>& out, u64 maxDecodedBytes,
                       std::string* outError, GzipWindow* window) {
    return checkedDecode(out, outError, [&]() -> bool {
    out.clear();
    if (input.size() < 18) {
        if (outError) *outError = "Truncated gzip stream";
        return false;
    }
    if (input[0] != 0x1Fu || input[1] != 0x8Bu || input[2] != 0x08u) {
        if (outError) *outError = "Invalid gzip header";
        return false;
    }

    const u8 flg = input[3];
    if (flg & 0xE0u) { if (outError) *outError = "Reserved gzip flags"; return false; }
    const size_t payloadEnd = input.size() - 8;
    size_t at = 10;
    if (flg & 0x04u) { // FEXTRA: XLEN itself and its bytes must precede the trailer.
        if (at > payloadEnd || payloadEnd-at < 2) return false;
        const u16 xlen = static_cast<u16>(input[at] | (input[at + 1] << 8));
        at += 2;
        if (xlen > payloadEnd-at) return false;
        at += xlen;
    }
    auto terminatedHeaderField = [&]() {
        while (at < payloadEnd && input[at]) ++at;
        if (at >= payloadEnd) return false;
        ++at; return true;
    };
    if ((flg & 0x08u) && !terminatedHeaderField()) return false;
    if ((flg & 0x10u) && !terminatedHeaderField()) return false;
    if (flg & 0x02u) { // FHCRC is the low 16 bits of CRC32 over the header.
        if (at > payloadEnd || payloadEnd-at < 2) return false;
        const u16 expected = static_cast<u16>(input[at] | (input[at+1] << 8));
        if (static_cast<u16>(crc32(input.first(at))) != expected) { if (outError) *outError = "Gzip header CRC mismatch"; return false; }
        at += 2;
    }
    if (at >= payloadEnd) {
        if (outError) *outError = "Truncated or oversized gzip header";
        return false;
    }

    const u32 expectedIsize =
        static_cast<u32>(input[input.size() - 4]) |
        (static_cast<u32>(input[input.size() - 3]) << 8) |
        (static_cast<u32>(input[input.size() - 2]) << 16) |
        (static_cast<u32>(input[input.size() - 1]) << 24);
    const u32 expectedCrc =
        static_cast<u32>(input[input.size() - 8]) |
        (static_cast<u32>(input[input.size() - 7]) << 8) |
        (static_cast<u32>(input[input.size() - 6]) << 16) |
        (static_cast<u32>(input[input.size() - 5]) << 24);

    if (maxDecodedBytes && expectedIsize > maxDecodedBytes) {
        if (outError) *outError = "Deflate output exceeds available storage";
        return false;
    }
    // ISIZE is untrusted and modulo 2^32: never reserve its claimed output.
    // Input-proportional small capacity avoids an allocation bomb in the trailer.
    const size_t reserveHint = std::min<size_t>(input.size(), 64u * 1024u);
    out.reserve(std::min<size_t>(expectedIsize, reserveHint));

    if (!decodeDeflate(input.subspan(at, payloadEnd - at), out, maxDecodedBytes, outError, window)) return false;
    if (window && !window->flush(out, true)) return false;
    const u32 actualCrc = window ? ~window->crc : crc32(out);
    if (actualCrc != expectedCrc) {
        if (outError) *outError = "Gzip CRC32 mismatch";
        return false;
    }
    if (static_cast<u32>(window ? window->emitted : out.size()) != expectedIsize) {
        if (outError) *outError = "Gzip ISIZE mismatch";
        return false;
    }
    return true;
    });
}

bool gzipDecompress(std::span<const u8> input, std::vector<u8>& out, u64 maxDecodedBytes, std::string* outError) {
    return decodeGzip(input, out, maxDecodedBytes, outError, nullptr);
}

bool visitGzip(std::span<const u8> input, u64 maxDecodedBytes, const GzipConsumer& consume, std::string* outError) {
    std::vector<u8> history;
    GzipWindow window{consume};
    return consume && decodeGzip(input, history, maxDecodedBytes, outError, &window);
}

static void fixedBlock(std::span<const u8> input, BitWriter& bw, bool last) {
    bw.writeBits(last ? 1u : 0u, 1);
    bw.writeBits(1, 2); // BTYPE = 01 (Fixed Huffman)

    constexpr u32 kHashBits = 14;
    constexpr u32 kHashSize = 1u << kHashBits;
    constexpr u32 kMaxWindow = 32768u;
    constexpr u32 kMaxMatch  = 258u;
    // Deflate distances fit in a 32 KiB window. Subtract modulo 2^32,
    // but index the input at full host width even after 4 GiB.
    std::vector<u32> head(kHashSize, UINT32_MAX);

    auto hash3 = [&](size_t p) -> u32 {
        const u32 v = static_cast<u32>(input[p]) |
                      (static_cast<u32>(input[p + 1]) << 8) |
                      (static_cast<u32>(input[p + 2]) << 16);
        return (v * 2654435761u) >> (32u - kHashBits);
    };

    const size_t n = input.size();
    size_t i = 0;
    while (i < n) {
        u32 bestLen  = 0;
        u32 bestDist = 0;
        if (n - i >= 3) {
            const u32 h = hash3(i);
            const u32 dist = static_cast<u32>(i) - head[h];
            head[h] = static_cast<u32>(i);
            if (dist && dist <= kMaxWindow && dist <= i) {
                const u32 maxL = static_cast<u32>(std::min<size_t>(kMaxMatch, n - i));
                u32 len = 0;
                while (len < maxL && input[i - dist + len] == input[i + len]) ++len;
                if (len >= 3) {
                    bestLen  = len;
                    bestDist = dist;
                }
            }
        }
        if (bestLen >= 3) {
            writeFixedMatch(bw, bestLen, bestDist);
            const size_t end = std::min(i + bestLen, n >= 3 ? n - 2 : 0);
            for (size_t k = i + 1; k < end; ++k) {
                head[hash3(k)] = static_cast<u32>(k);
            }
            i += bestLen;
        } else {
            writeFixedLitLen(bw, input[i]);
            ++i;
        }
    }
    writeFixedLitLen(bw, 256u); // End-of-block
}

static void storedBlock(std::span<const u8> block, std::vector<u8>& out, bool last) {
    out.push_back(last ? 1u : 0u);
    const u32 n = static_cast<u32>(block.size());
    appendU32LE(out, n | (~n << 16));
    out.insert(out.end(), block.begin(), block.end());
}

// Share the compressor with HASH. The PNG stream needs only one stored-block
// window of filtered pixels regardless of width and height.
std::vector<u8> encodeRgbaPng(u32 w, u32 h, std::span<const u8> rgba, bool compress) {
    if (!w || !h || w > INT32_MAX || h > INT32_MAX || u64(w) * h * 4 != rgba.size()) return {};
    const u64 raw = u64(h) + rgba.size();
    std::vector<u8> out{137, 'P', 'N', 'G', 13, 10, 26, 10};
    if (!compress) {
        const u64 overhead = 5 * ((raw + 65534) / 65535) + 63;
        if (overhead > out.max_size() || raw > out.max_size() - overhead) return {};
        out.reserve(static_cast<size_t>(raw + overhead));
    }
    auto put = [&](u32 v) {
        for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<u8>(v >> shift));
    };
    size_t start = 0;
    auto begin = [&](const char* type) {
        start = out.size();
        put(0);
        out.insert(out.end(), type, type + 4);
    };
    auto end = [&] {
        const u32 size = static_cast<u32>(out.size() - start - 8);
        for (int i = 0; i < 4; ++i) out[start + i] = static_cast<u8>(size >> (24 - 8 * i));
        put(crc32(std::span(out).subspan(start + 4)));
    };
    begin("IHDR");
    put(w);
    put(h);
    out.insert(out.end(), {8, 6, 0, 0, 0});
    end();
    begin("IDAT");
    {
        out.insert(out.end(), {0x78, 0x01});
        BitWriter writer{out};
        std::vector<u8> block;
        block.reserve(65535);
        u32 a = 1, b = 0;
        const size_t stride = static_cast<size_t>(w) * 4;
        for (u32 y = 0; y < h; ++y) {
            block.push_back(0);
            auto row = rgba.subspan(y * stride, stride);
            while (!row.empty()) {
                const size_t n = std::min(row.size(), 65535 - block.size());
                block.insert(block.end(), row.begin(), row.begin() + n);
                row = row.subspan(n);
                const bool last = row.empty() && y == h - 1;
                if (block.size() < 65535 && !last) continue;
                for (u8 byte : block) {
                    a = (a + byte) % 65521;
                    b = (b + a) % 65521;
                }
                if (compress) fixedBlock(block, writer, last);
                else storedBlock(block, out, last);
                block.clear();
                // PNG chunks have a 31-bit length. Continue the same zlib stream
                // in a new chunk if there is no room for another deflate block.
                if (!last && out.size() - start > INT32_MAX - 2 * 65535) {
                    end();
                    begin("IDAT");
                }
            }
        }
        writer.flushByte();
        put((b << 16) | a);
    }
    end();
    begin("IEND");
    end();
    return out;
}

static void appendDeflate(std::span<const u8> input, std::vector<u8>& out) {
    // Write into the final buffer. Roll back to the start if stored blocks are smaller.
    const size_t start = out.size();
    BitWriter writer{out};
    fixedBlock(input, writer, true);
    writer.flushByte();

    const size_t storedEstimate = input.size() + ((input.size() / 65535u) + 1u) * 5u;
    if (out.size() - start > storedEstimate) {
        out.resize(start);
        for (size_t at = 0; at < input.size(); at += 65535) {
            const size_t chunk = std::min<size_t>(65535u, input.size() - at);
            storedBlock(input.subspan(at, chunk), out, at + chunk == input.size());
        }
    }
}

bool gzipCompress(std::span<const u8> input, std::vector<u8>& out) {
    out.clear();
    out.reserve(input.size() / 2 + 64);

    // RFC 1952 10-byte gzip header
    static constexpr u8 kGzipHeader[10] = {0x1F, 0x8B, 0x08, 0x00, 0, 0, 0, 0, 0, 0xFF};
    out.insert(out.end(), std::begin(kGzipHeader), std::end(kGzipHeader));
    appendDeflate(input, out);
    appendU32LE(out, crc32(input));
    appendU32LE(out, static_cast<u32>(input.size()));
    return true;
}

bool rawDeflateDecompress(std::span<const u8> input, std::vector<u8>& out, u64 maxDecodedBytes, std::string* outError) {
    return checkedDecode(out, outError, [&] {
        out.clear();
        return decodeDeflate(input, out, maxDecodedBytes, outError, nullptr);
    });
}

void DeflateStream::append(std::span<const u8> input, bool last, std::vector<u8>& out) {
    BitWriter writer{out, bits_, count_};
    fixedBlock(input, writer, last);
    if (last) writer.flushByte();
    bits_ = writer.bits;
    count_ = writer.nbits;
    crc_ = updateCrc(crc_, input);
}

} // namespace frame::io
