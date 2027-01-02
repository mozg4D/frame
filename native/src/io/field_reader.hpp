#pragma once

#include "core/decimal.hpp"
#include "core/types.hpp"

#include <bit>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>

namespace frame::io {

// The format reader bounds the byte range first. Never dereference unaligned
// binary fields through a typed pointer (STL records have a 50-byte stride).
template<class T>
T loadField(const u8* bytes, bool littleEndian = true) noexcept {
    T value;
    std::memcpy(&value, bytes, sizeof(T));
    if constexpr (sizeof(T) > 1) {
        if (littleEndian != (std::endian::native == std::endian::little)) {
            using Bits = std::conditional_t<sizeof(T) == 8, u64, std::conditional_t<sizeof(T) == 4, u32, u16>>;
            value = std::bit_cast<T>(std::byteswap(std::bit_cast<Bits>(value)));
        }
    }
    return value;
}

template<class T>
inline void appendField(std::vector<u8>& out, T value, bool littleEndian = true) {
    if constexpr (sizeof(T) > 1) {
        if (littleEndian != (std::endian::native == std::endian::little)) {
            using Bits = std::conditional_t<sizeof(T) == 8, u64, std::conditional_t<sizeof(T) == 4, u32, u16>>;
            value = std::bit_cast<T>(std::byteswap(std::bit_cast<Bits>(value)));
        }
    }
    const size_t at = out.size();
    out.resize(at + sizeof(T));
    std::memcpy(out.data() + at, &value, sizeof(T));
}

constexpr bool isAsciiSpace(char c) {
    return c == ' ' || (c >= '\t' && c <= '\r');
}

constexpr std::string_view trimAscii(std::string_view s) {
    while (!s.empty() && isAsciiSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && isAsciiSpace(s.back())) s.remove_suffix(1);
    return s;
}

constexpr std::string_view nextField(std::string_view& s) {
    while (!s.empty() && isAsciiSpace(s.front())) s.remove_prefix(1);
    size_t n = 0;
    while (n < s.size() && !isAsciiSpace(s[n])) ++n;
    const auto field = s.substr(0, n);
    s.remove_prefix(n);
    return field;
}

constexpr char toLowerAscii(char c) noexcept {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
}

inline std::string toLowerAscii(std::string_view s) {
    std::string out(s.size(), '\0');
    for (size_t i = 0; i < s.size(); ++i) out[i] = toLowerAscii(s[i]);
    return out;
}

constexpr bool equalsIgnoreCase(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (toLowerAscii(a[i]) != toLowerAscii(b[i])) return false;
    }
    return true;
}

// Several file formats allow a leading plus, unlike JSON.
inline const char* readSignedDecimal(const char* first, const char* end, f64& out) {
    if (first == end || (*first == '+' && (++first == end || *first == '-'))) return nullptr;
    return readFiniteDecimal(first, end, out);
}

inline bool parseFieldDecimal(std::string_view field, f64& out) {
    if (field.empty()) return false;
    const char* end = field.data() + field.size();
    return readSignedDecimal(field.data(), end, out) == end;
}

// Only STEP and DXF admit Fortran D exponents. The normal case stays borrowed.
inline bool parseScientificField(std::string_view field, f64& out) {
    const auto pos = field.find_first_of("dD");
    if (pos == field.npos) return parseFieldDecimal(field, out);
    std::string decimal(field);
    decimal[pos] = 'E';
    return parseFieldDecimal(decimal, out);
}

} // namespace frame::io
