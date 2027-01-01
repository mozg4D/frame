#pragma once

#include "gpu/dx12_context.hpp"

#include <algorithm>
#include <map>
#include <utility>
#include <vector>

namespace frame::render {

struct MeshRange {
    u32 base = 0;
    u32 capacity = 0;
};

// Only the growing slots surrender their ranges. Plan against the remaining
// intervals, with the largest requests placed first to limit fragmentation.
// The incoming row indices must be ordered by mesh slot.
template<class Slot, class Need, class Read, class Place>
bool growMeshRanges(size_t slotCount, std::vector<size_t>& growing, Slot slot,
                    Need need, Read read, Place place, u32& tail) {
    std::vector<MeshRange> occupied;
    occupied.reserve(slotCount);
    size_t omit = 0;
    for (size_t s = 0; s < slotCount; ++s) {
        if (omit < growing.size() && s == slot(growing[omit])) {
            ++omit;
            continue;
        }
        const MeshRange r = read(s);
        if (r.capacity) occupied.push_back(r);
    }
    std::sort(occupied.begin(), occupied.end(), [](auto a, auto b) { return a.base < b.base; });
    tail = 0;
    std::multimap<u32, u32> holes;
    for (auto [base, count] : occupied) {
        if (base > tail) holes.emplace(base - tail, tail);
        tail = base + count;
    }
    std::sort(growing.begin(), growing.end(), [&](size_t a, size_t b) { return need(a) > need(b); });
    for (auto row : growing) {
        const u32 n = need(row);
        auto hole = holes.lower_bound(n);
        if (hole == holes.end()) {
            if (n > UINT32_MAX - tail) return false;
            place(row, MeshRange{tail, n});
            tail += n;
        } else {
            place(row, MeshRange{hole->second, n});
            if (hole->first > n) holes.emplace(hole->first - n, hole->second + n);
            holes.erase(hole);
        }
    }
    return true;
}

// Use the placement granularity already paid for by each geometry stream.
inline u64 meshStorageBytes(u64 elements, u32 stride) {
    constexpr u64 page = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
    const u64 bytes = elements * stride;
    const u64 rounded = (bytes + page / 2 + page - 1) / page * page;
    return std::min<u64>(rounded / stride, UINT32_MAX) * stride;
}

inline void allocateMeshStream(gpu::Dx12Context& ctx, gpu::GpuBuffer& buffer, u64 bytes,
                               u32 stride, bool vertices, const wchar_t* name) {
    auto next = ctx.createBuffer(bytes, D3D12_HEAP_TYPE_DEFAULT,
        vertices ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE, name);
    const auto count = static_cast<u32>(bytes / stride);
    if (vertices) ctx.createBufferUav(next, count, stride);
    ctx.createBufferSrv(next, count, stride, false);
    if (buffer.valid()) {
        ctx.preserveBuffer(buffer, next);
        ctx.destroyBuffer(buffer);
    }
    buffer = std::move(next);
}

} // namespace frame::render
