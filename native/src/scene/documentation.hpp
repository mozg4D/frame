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
inline constexpr u32 limit = 1u << 20;
inline constexpr std::string_view divider = "\n\n--- Imported scene documentation ---\n";
enum class Edit : u32 { Conflict, Ok, Split, TooLong };
Edit replacement(Text current, u32 start, u32 end, Text expected, size_t insertedUnits);

struct Search {
    std::vector<u32> starts;
    bool truncated = false;
};
Search search(Text current, Text query);

struct Reference {
    u32 line, start, end;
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
