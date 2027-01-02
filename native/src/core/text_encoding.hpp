#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace frame::unicode {

constexpr int hexDigit(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

// Return the first malformed byte, or the end of a valid UTF-8 sequence.
// XML rejects errors. DXF preserves each valid run and replaces bad bytes.
inline std::size_t validUtf8Prefix(std::string_view text) noexcept {
    const auto* bytes = reinterpret_cast<const unsigned char*>(text.data());
    std::size_t i = 0;
    while (i < text.size()) {
        const auto first = bytes[i];
        if (first < 0x80) { ++i; continue; }
        if (first < 0xc2 || first > 0xf4) break;
        const std::size_t count = first < 0xe0 ? 2 : first < 0xf0 ? 3 : 4;
        if (text.size() - i < count) break;
        const auto second = bytes[i + 1];
        if ((second & 0xc0) != 0x80 || (first == 0xe0 && second < 0xa0) ||
            (first == 0xed && second >= 0xa0) || (first == 0xf0 && second < 0x90) ||
            (first == 0xf4 && second >= 0x90) ||
            (count > 2 && (bytes[i + 2] & 0xc0) != 0x80) ||
            (count > 3 && (bytes[i + 3] & 0xc0) != 0x80)) break;
        i += count;
    }
    return i;
}

// Tag 12 retains isolated UTF-16 units as WTF-8 inside the editor. The wire
// representation is always UTF-8 JSON, with those units escaped individually.
inline void appendCodePoint(std::string& out, std::uint32_t cp) {
    if (cp < 0x80u) { out.push_back(static_cast<char>(cp)); return; }
    if (cp < 0x800u) out.push_back(static_cast<char>(0xc0u | (cp >> 6)));
    else {
        if (cp < 0x10000u) out.push_back(static_cast<char>(0xe0u | (cp >> 12)));
        else {
            out.push_back(static_cast<char>(0xf0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 63u)));
        }
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 63u)));
    }
    out.push_back(static_cast<char>(0x80u | (cp & 63u)));
}

// Called just after the 'u'. Strict consumers and object keys pass no flag.
inline bool readJsonUnit(std::string_view src, std::size_t& at, std::string& out,
                         std::uint32_t* isolated = nullptr, bool replaceIsolated = false) {
    const auto hex = [&](std::uint32_t& value) {
        if (src.size() - at < 4) return false;
        for (unsigned i = 0; i < 4; ++i) {
            const int digit = hexDigit(src[at++]);
            if (digit < 0) return false;
            value = (value << 4) | static_cast<unsigned>(digit);
        }
        return true;
    };
    std::uint32_t cp = 0;
    if (!hex(cp)) return false;
    if (cp >= 0xd800u && cp <= 0xdbffu && src.substr(at, 2) == "\\u") {
        const auto next = at;
        at += 2;
        std::uint32_t lo = 0;
        if (!hex(lo)) return false;
        if (lo >= 0xdc00u && lo <= 0xdfffu) cp = 0x10000u + ((cp - 0xd800u) << 10) + lo - 0xdc00u;
        else at = next;
    }
    if (cp >= 0xd800u && cp <= 0xdfffu) {
        if (replaceIsolated) cp = 0xfffdu;
        else if (isolated) *isolated = 1;
        else return false;
    }
    appendCodePoint(out, cp);
    return true;
}

inline void appendJsonEscaped(std::string& out, std::string_view s) {
    const auto unit = [&](unsigned n) {
        constexpr char hex[] = "0123456789abcdef";
        out += "\\u";
        for (int shift = 12; shift >= 0; shift -= 4) out.push_back(hex[(n >> shift) & 15u]);
    };
    out.push_back('"');
    for (std::size_t i = 0; i < s.size(); ++i) {
        const auto c = static_cast<unsigned char>(s[i]);
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20u) unit(c);
            else if (c == 0xedu && i + 2 < s.size() && (s[i + 1] & 0xe0) == 0xa0 && (s[i + 2] & 0xc0) == 0x80) {
                unit(0xd000u | ((s[i + 1] & 63u) << 6) | (s[i + 2] & 63u));
                i += 2;
            } else out.push_back(s[i]);
        }
    }
    out.push_back('"');
}

inline std::string jsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    appendJsonEscaped(out, s);
    return out;
}

} // namespace frame::unicode

namespace frame {

constexpr bool isAsciiSpace(char c) noexcept {
    return c == ' ' || (c >= '\t' && c <= '\r');
}

constexpr char toLowerAscii(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

inline std::string toLowerAscii(std::string_view s) {
    std::string out(s.size(), '\0');
    for (std::size_t i = 0; i < s.size(); ++i) out[i] = toLowerAscii(s[i]);
    return out;
}

constexpr std::string_view trimAscii(std::string_view s) noexcept {
    while (!s.empty() && isAsciiSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && isAsciiSpace(s.back())) s.remove_suffix(1);
    return s;
}

constexpr bool iequalsAscii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (toLowerAscii(a[i]) != toLowerAscii(b[i])) return false;
    }
    return true;
}

inline std::string hexU64(std::uint64_t v) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(16u, '0');
    for (int i = 15; i >= 0; --i) {
        out[static_cast<std::size_t>(i)] = kHex[v & 0xFu];
        v >>= 4u;
    }
    return out;
}

} // namespace frame
