#pragma once

#include "core/types.hpp"
#include <vector>

#ifdef FRAME_WASM_MAXIMUM_MEMORY
#include <malloc.h>
#include <unistd.h>
extern "C" unsigned char __heap_base;
#endif

namespace frame {

// A compact source can expand independently of input size. Charge decoded
// storage, checking the byte budget before narrowing counts or allocating.
struct ExpansionBudget {
#ifdef FRAME_WASM_MAXIMUM_MEMORY
    static u64 available() {
        return static_cast<u64>(FRAME_WASM_MAXIMUM_MEMORY) - reinterpret_cast<uintptr_t>(&__heap_base);
    }
#else
    static u64 available();
#endif

    // Query once per expansion. The WASM high-water mark includes reusable
    // free blocks, so only live allocations reduce the remaining capacity.
    static u64 remainingBytes() {
        const u64 capacity = available();
#ifdef FRAME_WASM_MAXIMUM_MEMORY
        const u64 used = mallinfo().uordblks;
        return used < capacity ? capacity - used : 0;
#else
        return capacity;
#endif
    }

    // sbrk(0) bounds the live heap in constant time. Walking the allocator's
    // free lists for every tiny cell can dominate a multi-body tessellation.
    // Ask for the exact reusable space only if this batch might need it.
    static ExpansionBudget forRequest([[maybe_unused]] u64 bytes) {
#ifdef FRAME_WASM_MAXIMUM_MEMORY
        constexpr u64 maximum = FRAME_WASM_MAXIMUM_MEMORY;
        const auto mark = reinterpret_cast<uintptr_t>(sbrk(0));
        if (mark <= maximum && bytes <= maximum - mark) return {maximum - mark};
#endif
        return {remainingBytes()};
    }

    u64 remaining = available();
    bool take(u64 bytes) {
        if (bytes > remaining) return false;
        remaining -= bytes;
        return true;
    }

    template<class T>
    bool reserve(std::vector<T>& out, u64 count) {
        if (count <= out.capacity()) return true;
        if (count > out.max_size() || !take(count * sizeof(T))) return false;
        out.reserve(static_cast<size_t>(count));
        return true;
    }

    // Count the old buffer until reallocation succeeds. Reuse its bytes for
    // subsequent growth, and avoid doubling when only the exact size fits.
    template<class T>
    bool grow(std::vector<T>& out, u64 count) {
        const u64 capacity = out.capacity();
        if (count <= capacity) return true;
        const u64 doubled = capacity * 2;
        if (count < doubled && doubled <= out.max_size() && doubled <= remaining / sizeof(T)) count = doubled;
        if (!reserve(out, count)) return false;
        remaining += capacity * sizeof(T);
        return true;
    }
};

} // namespace frame
