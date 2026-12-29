#pragma once

#include "core/types.hpp"

#include <array>
#include <cctype>
#include <string_view>
#include <vector>

namespace frame {

enum class Base64Kind { Raw, LegacyShare, ShareV1 };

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
