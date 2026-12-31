#pragma once

#include "core/types.hpp"

#include <bit>
#include <cmath>

namespace frame {

// Math.round ties go toward positive infinity. Adding 0.5 first would also
// round the representable value immediately below 0.5 up to one.
inline f64 roundTiesUp(f64 x) noexcept {
    if (!std::isfinite(x) || x == 0.0) return x;
    if (x < 0.0 && x >= -0.5) return -0.0;
    const f64 f = std::floor(x);
    return x - f >= 0.5 ? f + 1.0 : f;
}

// MSVC AVX2 can elide a floating comparison that only changes the sign of zero.
inline f64 canonicalZero(f64 x) noexcept {
    const auto bits = std::bit_cast<u64>(x);
    return std::bit_cast<f64>(bits == (u64{1} << 63) ? u64{0} : bits);
}

} // namespace frame
