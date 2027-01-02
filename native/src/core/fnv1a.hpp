#pragma once

#include "core/types.hpp"

#include <span>

namespace frame {

inline constexpr u64 kFnv1a64Offset = 14695981039346656037ull;
inline constexpr u64 kFnv1a64Prime  = 1099511628211ull;

inline u64 fnv1a64(std::span<const u8> data, u64 seed = kFnv1a64Offset) noexcept {
    u64 h = seed;
    for (u8 b : data) {
        h ^= static_cast<u64>(b);
        h *= kFnv1a64Prime;
    }
    return h;
}

} // namespace frame
