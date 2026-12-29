#pragma once

#include "core/types.hpp"

#ifdef FRAME_WASM_MAXIMUM_MEMORY
extern "C" unsigned char __heap_base;
#endif

namespace frame {

// A compact source can expand independently of input size. Charge decoded
// storage, checking the byte budget before narrowing counts or allocating.
struct ExpansionBudget {
    static constexpr u64 portableBytes = 512ull << 20;
    inline static u64 (*queryBytes)() = nullptr;
    static u64 available([[maybe_unused]] u64 fallback = portableBytes) {
#ifdef FRAME_WASM_MAXIMUM_MEMORY
        return static_cast<u64>(FRAME_WASM_MAXIMUM_MEMORY) - reinterpret_cast<uintptr_t>(&__heap_base);
#else
        const u64 bytes = queryBytes ? queryBytes() : UINT64_MAX;
        return bytes == UINT64_MAX ? fallback : bytes;
#endif
    }

    u64 remaining = portableBytes;
    bool take(u64 bytes) {
        if (bytes > remaining) return false;
        remaining -= bytes;
        return true;
    }
};

} // namespace frame
