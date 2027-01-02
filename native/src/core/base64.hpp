#pragma once

#include "core/types.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame {

enum class Base64Kind { Raw, LegacyShare, ShareV1 };

inline std::string encodeBase64(std::span<const u8> bytes,
                                bool url = false,
                                std::string_view prefix = {},
                                u64 maxOutputBytes = std::numeric_limits<u64>::max()) {
    const char* kAlpha = url
        ? "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"
        : "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    const size_t tail = bytes.size() % 3u;
    const size_t tailChars = tail ? (url ? tail + 1u : 4u) : 0u;
    const u64 capacity = std::min<u64>(out.max_size(), maxOutputBytes);
    if (tailChars > capacity || prefix.size() > capacity - tailChars ||
        bytes.size() / 3u > (capacity - tailChars - prefix.size()) / 4u) {
        return {};
    }
    out.reserve(prefix.size() + bytes.size() / 3u * 4u + tailChars);
    out.append(prefix);
    size_t i = 0;
    while (i + 3u <= bytes.size()) {
        const u32 v = (static_cast<u32>(bytes[i]) << 16) |
                      (static_cast<u32>(bytes[i + 1u]) << 8) |
                       static_cast<u32>(bytes[i + 2u]);
        out.push_back(kAlpha[(v >> 18) & 63u]);
        out.push_back(kAlpha[(v >> 12) & 63u]);
        out.push_back(kAlpha[(v >>  6) & 63u]);
        out.push_back(kAlpha[ v        & 63u]);
        i += 3u;
    }
    const size_t rem = bytes.size() - i;
    if (rem == 1u) {
        const u32 v = static_cast<u32>(bytes[i]) << 16;
        out.push_back(kAlpha[(v >> 18) & 63u]);
        out.push_back(kAlpha[(v >> 12) & 63u]);
    } else if (rem == 2u) {
        const u32 v = (static_cast<u32>(bytes[i]) << 16) |
                      (static_cast<u32>(bytes[i + 1u]) << 8);
        out.push_back(kAlpha[(v >> 18) & 63u]);
        out.push_back(kAlpha[(v >> 12) & 63u]);
        out.push_back(kAlpha[(v >>  6) & 63u]);
    }
    if (!url && rem) out.append(3u - rem, '=');
    return out;
}

inline std::string base64Encode(const u8* data, size_t len) {
    return encodeBase64(data && len ? std::span<const u8>(data, len) : std::span<const u8>{});
}

// API payloads and data URIs allow unpadded standard and URL-safe input.
// Scene links additionally validate padding, alphabet and unused bits.
inline bool decodeBase64Any(std::string_view input, std::vector<u8>& outBytes,
                            Base64Kind kind = Base64Kind::Raw) {
    const bool canonical = kind == Base64Kind::ShareV1, raw = kind == Base64Kind::Raw;
    outBytes.clear();
    if (canonical && (input.empty() || input.size() % 4u == 1u)) return false;
    static constexpr auto values = [] {
        std::array<i8, 256> table;
        table.fill(-1);
        constexpr std::string_view digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
        for (size_t i = 0; i < digits.size(); ++i) table[static_cast<u8>(digits[i])] = static_cast<i8>(i);
        table['+'] = 62;
        table['/'] = 63;
        return table;
    }();
    outBytes.reserve(input.size() / 4u * 3u + 2u);
    u32 accum = 0;
    int bits = 0;
    size_t digits = 0, padding = 0;
    for (char c : input) {
        const int v = values[static_cast<u8>(c)];
        if (v < 0 && !canonical) {
            if (raw ? (c == ' ' || c == '\t' || c == '\n' || c == '\r')
                    : std::isspace(static_cast<unsigned char>(c)) != 0) continue;
            if (c == '=' && ++padding <= 2u) continue;
        }
        if (v < 0 || padding || (canonical && (c == '+' || c == '/'))) { outBytes.clear(); return false; }
        accum = (accum << 6) | static_cast<u32>(v);
        bits += 6;
        ++digits;
        if (bits >= 8) {
            bits -= 8;
            outBytes.push_back(static_cast<u8>((accum >> bits) & 0xFFu));
        }
    }
    const bool badPadding = padding && ((digits + padding) % 4u != 0u || (padding == 1u ? bits != 2 : bits != 4));
    // Canonical base64url has zero unused low bits; alternate spellings must
    // not silently replace the scene with a different accepted envelope.
    if (bits == 6 || (!raw && (badPadding || outBytes.empty())) ||
        (canonical && bits && (accum & ((1u << bits) - 1u)))) {
        outBytes.clear();
        return false;
    }
    return true;
}

} // namespace frame
