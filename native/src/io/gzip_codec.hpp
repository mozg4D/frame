#pragma once

#include "core/types.hpp"

#include <functional>
#include <span>
#include <string>
#include <vector>

namespace frame::io {

u32 crc32(std::span<const u8> data);
std::vector<u8> encodeRgbaPng(u32 width, u32 height, std::span<const u8> rgba, bool compress = false);

// Decompresses a standard RFC 1952 gzip stream (supporting stored, fixed Huffman, and dynamic Huffman deflate blocks).
// Returns true on success and appends/fills `out`. Enforces `maxDecodedBytes` if non-zero.
bool gzipDecompress(std::span<const u8> input,
                    std::vector<u8>& out,
                    u64 maxDecodedBytes = 0,
                    std::string* outError = nullptr);

// Delivers borrowed slices. The consumer must discard tentative output on
// failure, since the CRC and uncompressed byte count are checked at the end.
using GzipConsumer = std::function<bool(std::span<const u8>)>;
bool visitGzip(std::span<const u8> input, u64 maxDecodedBytes, const GzipConsumer& consume,
               std::string* outError = nullptr);

// Compresses bytes into a standard RFC 1952 gzip stream (fixed-Huffman LZ77 deflate, or stored blocks if smaller).
bool gzipCompress(std::span<const u8> input, std::vector<u8>& out);

// Raw RFC 1951 deflate inflate/compress (used for ZIP / 3MF archives with zero external deps).
bool rawDeflateDecompress(std::span<const u8> input,
                          std::vector<u8>& out,
                          u64 maxDecodedBytes = 0,
                          std::string* outError = nullptr);

// Output can be consumed between calls. Carry the pending bits and CRC
// across independently encoded RFC 1951 blocks of a single ZIP entry.
class DeflateStream {
public:
    void append(std::span<const u8> input, bool last, std::vector<u8>& out);
    u32 checksum() const { return ~crc_; }
private:
    u64 bits_ = 0;
    int count_ = 0;
    u32 crc_ = ~0u;
};

} // namespace frame::io
