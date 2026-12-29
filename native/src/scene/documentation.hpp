#pragma once

#include "core/types.hpp"

#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace frame::doc {

// The public document uses UTF-16 indices, including HASH tag 12. Hosts own
// storage, version tokens and lookups in their live object tables.
using Text = std::span<const u16>;
inline constexpr size_t limit = UINT32_MAX; // shared UTF-16 offset representation
inline constexpr std::string_view divider = "\n\n--- Imported scene documentation ---\n";
enum class Edit : u32 { Conflict, Ok, Split, TooLong };
Edit replacement(Text current, u32 start, u32 end, Text expected, size_t insertedUnits);

std::vector<u32> search(Text current, Text query);

struct Reference {
    size_t line, start, end;
    std::optional<Guid128> id;
};
// Reference offsets index the supplied view. The grammar is ASCII so desktop
// can slice the original bytes and web can slice the original UTF-16 string.
std::vector<Reference> references(Text text);
std::vector<Reference> references(std::string_view text);
const char* referenceStatus(bool valid, size_t owners);

enum class Append : u32 { Reject, Skip, First, Join };
Append admission(size_t currentUnits, size_t incomingUnits);
} // namespace frame::doc

// Projected into the synchronous editor in the detached document window.
// Offsets use each host's native string units. The budget includes patch metadata.
namespace frame::doc::history {
inline constexpr int docEditKind(std::string_view type, bool boundary) {
    if (type == "insertText" && !boundary) return 1;
    if (type == "deleteContentBackward") return 2;
    if (type == "deleteContentForward") return 3;
    return 0;
}
inline constexpr bool joinDocEdits(int kind, int previous, double elapsed, i64 start, i64 erased, i64 added, i64 anchor, i64 before, i64 after) {
    if (!kind || kind != previous || elapsed < 0 || elapsed > 1000) return false;
    if (kind == 1) return !erased && !before && start == anchor + after;
    if (added || after) return false;
    return kind == 2 ? start + erased == anchor : start == anchor;
}
inline constexpr i64 docPatchBytes(i64 payload) { return 192 + payload; }
inline constexpr i64 docHistoryBudget() { return 8 * 1024 * 1024; }
inline constexpr bool trimDocEdits(i64 bytes, i64 entries, i64 budget) {
    return bytes > budget && entries > 1;
}
} // namespace frame::doc::history
