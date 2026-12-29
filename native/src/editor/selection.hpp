#pragma once

#include "core/types.hpp"

#include <span>

namespace frame::editor {

// Compact in request order, resolving each shared ancestor chain once.
// Unselected nodes store the result of their walk. A selected row covers
// its descendants even when another selected row covers it in turn.
template<class Id, class Marks, class Slot, class Parent>
size_t compactRoots(std::span<Id> ids, Marks& marks, Slot slot, Parent parent) {
    enum Mark : u8 { Unknown, Walking, Free, Covered, Selected, Seen };
    for (Id id : ids) {
        const u32 i = slot(id);
        if (i != kInvalidU32) marks[i] = Selected;
    }
    size_t kept = 0;
    for (Id id : ids) {
        const u32 i = slot(id);
        if (i == kInvalidU32 || marks[i] != Selected) continue;
        marks[i] = Seen;
        const u32 first = parent(i);
        u32 p = first;
        while (p != kInvalidU32 && marks[p] == Unknown) {
            marks[p] = Walking;
            p = parent(p);
        }
        const bool root = p == kInvalidU32 || marks[p] == Free;
        for (p = first; p != kInvalidU32 && marks[p] == Walking; p = parent(p))
            marks[p] = root ? Free : Covered;
        if (root) ids[kept++] = id;
    }
    return kept;
}

// Call-local authoring slots. Project the same ordered hierarchy for the
// virtualized Objects panels. Only an explicit reveal opens ancestor rows.
struct BrowserNode {
    enum Flag : u32 { Folded = 1, Hidden = 2, Reveal = 4, Opened = 8, Visited = 16 };
    u32 parent;
    i32 order;
    u32 flags;
    u32 first = kInvalidU32, next = kInvalidU32;
};
struct BrowserRow {
    u32 denseSlot;
    u32 indent;
    bool hasChildren, expanded;
};
u32 projectBrowser(std::span<BrowserNode> nodes, std::span<BrowserRow> rows);
double revealRow(double scroll, double extent, double top, double height);

// Stock uses the same authoring slots and child links as Objects. Each
// Instance or direct profile contributes at most one link to a consumer.
struct StockRow {
    enum Flag : u32 { Group = 1, Profile = 2, Generator = 4, Instance = 8, Disabled = 16,
                      Walking = 32, Resolved = 64, Listed = 128 };
    u32 flags, source = kInvalidU32;
    u32 firstUse = kInvalidU32, nextUse = kInvalidU32, consumer = kInvalidU32, lastProfile = kInvalidU32;
};
// Input order is retained for explicit roots. Empty and absent are distinct.
u32 projectStock(std::span<BrowserNode> nodes, std::span<StockRow> stock, std::span<BrowserRow> sheets,
                 std::span<const u32> roots, bool discover);

// Carry visibility and enable separately. A disabled generator exposes
// its inputs. A hidden parent always hides the branch. A hidden light
// can still illuminate the scene. Solo membership flows down the path.
struct VisibilityRow {
    enum : u32 { Visible = 1, Enabled = 2, Pass = 4, Solo = 8, Draw = 16, Visiting = 32, Done = 64,
                 Consume = 128, Generate = 256, Consumed = 512, Nested = 1024 };
    u32 parent, flags, link = kInvalidU32;
    static u32 local(u32 flags) {
        return (flags & (Enabled | Solo | Consume | Generate)) |
            (((flags & Visible) && (flags & (Enabled | Pass))) ? Pass : 0u) |
            ((flags & (Visible | Enabled)) == (Visible | Enabled) ? Draw : 0u);
    }
    static u32 inherit(u32 state, u32 ancestor) {
        return ((ancestor & Pass) ? state & (Draw | Pass) : 0u) |
               (state & ancestor & Enabled) | ((state | ancestor) & Solo) |
               (state & (Consume | Generate | Consumed | Nested)) | (ancestor & (Consumed | Nested)) |
               ((ancestor & (Consume | Generate)) << 2);
    }
    static bool shown(u32 state) { return (state & (Draw | Solo)) == (Draw | Solo); }
};
bool projectVisibility(std::span<VisibilityRow> rows);

// Only requested rows and the camera peers of an activation participate.
// Names are borrowed views or request-local string identities. The resulting
// mask describes both the forward write and its complete inverse.
namespace property {
enum Bit : u32 { Visible = 1, Enabled = 2, Name = 4, Camera = 8 };
template<class Text>
struct PropertyWrite {
    u32 slot, before, mask, value;
    Text previous, next;
};
template<class Text>
void projectProperties(std::span<PropertyWrite<Text>> rows) {
    u32 camera = kInvalidU32;
    for (const auto& row : rows)
        if ((row.before & Camera) && (row.mask & row.value & Enabled)) camera = row.slot;
    for (auto& row : rows) {
        if ((row.before & Camera) && camera != kInvalidU32) {
            row.mask |= Enabled;
            if (row.slot == camera) row.value |= Enabled;
            else row.value &= ~Enabled;
        }
        row.mask &= ((row.before ^ row.value) & (Visible | Enabled)) |
                    (row.previous != row.next ? Name : 0u);
    }
}

} // namespace property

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
