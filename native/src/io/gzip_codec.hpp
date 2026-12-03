#pragma once

#include "core/types.hpp"

#include <span>
#include <string>
#include <vector>

namespace frame::io {

u32 crc32(std::span<const u8> data);

// Decompresses a standard RFC 1952 gzip stream (supporting stored, fixed Huffman, and dynamic Huffman deflate blocks).
// Returns true on success and appends/fills `out`. Enforces `maxDecodedBytes` if non-zero.
bool gzipDecompress(std::span<const u8> input,
                    std::vector<u8>& out,
                    u64 maxDecodedBytes = 0,
                    std::string* outError = nullptr);

// Compresses bytes into a standard RFC 1952 gzip stream (fixed-Huffman LZ77 deflate, or stored blocks if smaller).
bool gzipCompress(std::span<const u8> input, std::vector<u8>& out);

// Raw RFC 1951 deflate inflate/compress (used for ZIP / 3MF archives with zero external deps).
bool rawDeflateDecompress(std::span<const u8> input,
                          std::vector<u8>& out,
                          u64 maxDecodedBytes = 0,
                          std::string* outError = nullptr);
bool rawDeflateCompress(std::span<const u8> input, std::vector<u8>& out);

} // namespace frame::io
