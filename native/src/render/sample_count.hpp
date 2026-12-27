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

struct PathSampleBatch {
    u32 first;
    u32 count;
    bool saturated;
};

// A short final batch starts after all preceding samples. After the count
// saturates an unlimited viewport can keep varying its seeds, like DLSS.
constexpr PathSampleBatch pathSampleBatch(u32 accumulated, u32 requested, u32 limit, u32 frame, bool progressive) {
    const u32 count = std::clamp(requested, 1u, 16u);
    if (progressive && (limit || accumulated < UINT32_MAX)) {
        const u32 ceiling = limit ? limit : UINT32_MAX;
        const u32 remaining = ceiling - std::min(ceiling, accumulated);
        return {accumulated, std::min(count, remaining), false};
    }
    // Cycle complete RNG ranges without wrapping a sample inside a dispatch.
    const u32 cycle = UINT32_MAX / count;
    return {(frame % cycle) * count, count, progressive};
}

// The pending render label stays below 100 until the output is ready.
constexpr u32 pendingSamplePercent(u32 done, u32 total) {
    return total ? static_cast<u32>(std::min<u64>(99u, static_cast<u64>(done) * 100u / total)) : 0u;
}

} // namespace frame::render
