#pragma once

#include <charconv>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace frame {

// Read a decimal prefix without allocation or locale conversion. Each caller
// applies its own grammar (JSON, numeric fields) and checks the end position.
inline const char* readFiniteDecimal(const char* first, const char* end, double& out) {
    const auto [next, ec] = std::from_chars(first, end, out);
    if (ec == std::errc{}) return std::isfinite(out) ? next : nullptr;
    if (ec != std::errc::result_out_of_range) return nullptr;

    // from_chars reports both overflow and rounding to zero as out of range.
    // Compare the exponent with the position of the first significant digit
    // instead of reparsing a potentially very long mantissa with strtod.
    const bool negative = *first == '-';
    if (negative) ++first;
    std::string_view digits(first, static_cast<std::size_t>(next - first));
    std::int64_t exponent = 0;
    const auto e = digits.find_first_of("eE");
    if (e != digits.npos) {
        const char* p = first + e + 1;
        if (*p == '+') ++p;
        if (std::from_chars(p, next, exponent).ec != std::errc{}) {
            if (*p != '-') return nullptr;
            exponent = INT64_MIN;
        }
        digits = digits.substr(0, e);
    }
    const auto sig = digits.find_first_not_of("0.");
    if (sig != digits.npos) {
        const auto dot = digits.find('.');
        const auto point = dot == digits.npos ? digits.size() : dot;
        if (exponent >= std::int64_t(sig) - std::int64_t(point) + (sig < point)) return nullptr;
    }
    out = negative ? -0.0 : 0.0;
    return next;
}

} // namespace frame
