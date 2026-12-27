#pragma once

#include "core/types.hpp"

#include <algorithm>

namespace frame::render {

constexpr u32 sampleBatchCount(u32 total, u32 batchSize) {
    return batchSize ? total / batchSize + (total % batchSize != 0u) : 0u;
}

constexpr u32 addSampleCount(u32 accumulated, u32 increment) {
    return accumulated + std::min<u32>(increment, UINT32_MAX - accumulated);
}

// The pending render label stays below 100 until the output is ready.
constexpr u32 pendingSamplePercent(u32 done, u32 total) {
    return total ? static_cast<u32>(std::min<u64>(99u, static_cast<u64>(done) * 100u / total)) : 0u;
}

} // namespace frame::render
