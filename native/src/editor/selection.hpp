#pragma once

#include "core/types.hpp"

#include <span>

namespace frame::editor {

// A history record holds stable identities in selection order. The host
// resolves those identities in the document at this step, which may already
// contain a restored group. A stale UI handle or dense slot is never an ID.
struct SelectionView {
    std::span<const Guid128> ordered;
    Guid128 primary;
};

// Return the primary's ordinal, or kInvalidU32 for an empty selection.
// An unresolved primary invalidates the whole write.
bool selectionFocus(SelectionView saved, u32& ordinal);

// Only publish the caller's scratch after every member has resolved. Both
// adapters consume the same membership and primary, without sorting again.
template<class Handle, class Lookup>
bool writeSelection(SelectionView saved, std::span<Handle> members, Handle& primary, Handle none, Lookup resolve) {
    u32 ordinal;
    if (members.size() != saved.ordered.size() || !selectionFocus(saved, ordinal)) return false;
    for (u32 i = 0; i < members.size(); ++i) {
        const auto id = resolve(saved.ordered[i], i);
        if (id == none) return false;
        members[i] = id;
    }
    primary = ordinal == kInvalidU32 ? none : members[ordinal];
    return true;
}

} // namespace frame::editor
