#pragma once

#include <cstdint>
#include <span>

namespace frame::editor {

// A transient projection of requested objects and their ancestors. One row
// per distinct object. Parent indices refer to this call only, in any order.
inline constexpr uint32_t noParent = UINT32_MAX;
enum class UngroupRole : uint32_t { Ancestor, Group, InvalidTarget };
struct UngroupRow {
    uint32_t parent;
    int32_t order;
    UngroupRole role;
    uint32_t first = noParent, next = noParent; // scratch
};

// Replace each returned group in situ with its direct children in order.
// The concatenation is the new selection. Zero rejects the entire request.
// Output needs one index per row. No allocations, recursion or retained state.
uint32_t planUngroup(std::span<UngroupRow> rows, std::span<uint32_t> output);

} // namespace frame::editor
