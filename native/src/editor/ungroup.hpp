#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace frame { struct Mat4d; }

namespace frame::editor {

// Transient indices in a projection of targets, ancestor paths and (for
// ungroup) direct children. The host supplies existing sibling order keys.
inline constexpr uint32_t noParent = UINT32_MAX;
inline constexpr uint32_t newGroup = UINT32_MAX - 1;
enum class HierarchyOp : uint32_t { Ungroup = 1, Group = 2, Create = 3, Adopt = 4 };
enum class HierarchyRole : uint32_t { Context, Group, Object, Destination };
struct HierarchyRow {
    uint32_t parent;
    int32_t order;
    HierarchyRole role;
    uint32_t first = noParent, next = noParent; // scratch
};

// Insert a new group before anchor (no anchor = document front). Keep the
// authored row on adoption. Replace a removed group by its ordered children.
// Reading the non-adoption, non-removal edits in order gives the selection.
struct HierarchyWrite {
    uint32_t node, parent, anchor;
    bool removes() const { return node == anchor && node != noParent; }
    bool selects() const { return !removes() && parent != newGroup; }
};

// Scratch needs one index per row. Output needs at most rows.size()+1.
// Create accepts just the requested parent as a context row, or no rows.
// Adopt moves every explicit generator input, including nested inputs.
// Mark its requested parent Destination, or omit that row for the root.
// Placement visits children before their original ancestors. Authoring
// order remains the caller's input order, independent of placement.
// Returns zero on rejection. No recursion, allocation or retained scene.
uint32_t editHierarchy(HierarchyOp op, std::span<HierarchyRow> rows,
                       std::span<uint32_t> roots, std::span<HierarchyWrite> writes);

// Browser moves operate on the complete authored order, which can differ
// from tree preorder. The source index belongs to the destination slot.
// Parent and role always refer to the original row.
// Mark the first requested row in selection order Primary. A changed move
// returns exactly one Primary root, even if the preferred row was covered.
enum class RowRole : uint32_t { Still, Requested, Root, Descendant, Primary };
struct MoveRow {
    uint32_t parent;
    RowRole role;
    uint32_t source = noParent;
    bool root() const { return role == RowRole::Root || role == RowRole::Primary; }
};

// An ordinary duplicate retains each root parent and prepends the selected
// branches in authored order. Return the number of copied rows (zero rejects).
// Each copied source is its parent-first installation index, independent of
// the original row position. Drops additionally consume the preferred row.
uint32_t duplicateRows(std::span<MoveRow> rows, uint32_t* preferred = nullptr);

// Before (-1), first child (0), after (1) or end of document (2).
// A false result leaves the caller's document untouched. Discard scratch.
bool moveRows(std::span<MoveRow> rows, uint32_t target, int32_t zone);
// Copy each covered row in authored order, starting at the returned cut
// (zone 2 prepends). The first copied root owns focus. Source is the installation index.
// noParent rejects the whole drop, including drops inside the source.
uint32_t copyRows(std::span<MoveRow> rows, uint32_t target, int32_t zone);

// Transient authored positions, never tree preorder or a host handle.
// The saved neighbor is the next row outside the entire moving set.
// A missing neighbor is an error. Only noParent denotes the document end.
struct RowPlacement {
    uint32_t row, neighbor;
};
struct RowWrite {
    uint32_t source, destination, ordinal;
};

// Initialize source with a live position and destination with the resolved
// neighbor. Supply noParent for every destination on first capture. On
// success the writes are in output order and the inverse in input order.
// The caller can stream unchanged ranges between these sparse writes.
bool writeRowOrder(std::span<RowWrite> writes, std::span<RowPlacement> inverse, uint32_t count);

// Reinsert withdrawn tracks in their original slots. Sources address the
// live prefix followed by the journal. Walk backwards so both a native
// vector and the browser slot buffer can serve as their own destination.
// Missing trailing neighbors clamp to the end. Return the untouched prefix.
template<class Emit>
std::size_t restoreSlots(std::size_t live, std::size_t saved,
                         std::span<const std::size_t> slots, Emit emit) {
    const auto start = live;
    while (saved) {
        const auto out = live + saved - 1;
        const auto slot = slots.empty() ? out : slots[saved - 1];
        const auto source = live && slot < out ? --live : start + --saved;
        emit(out, source);
    }
    return live;
}

using PackedFrame = std::array<double, 12>;
Mat4d unpackLocal(const PackedFrame& value);
bool packLocal(const Mat4d& m, PackedFrame& value);

// Scratch rows share the projection indices of editHierarchy. A Cloner
// cuts inheritance for its children. A resolved world pose is already in
// document space. A Cloner can itself be constrained. The ABI uses bit 0
// for the cut and bit 1 for a world input. The last row is the new group.
enum class HierarchyBasis : uint32_t { Local, Cloner, World, WorldCloner };
struct HierarchyPose {
    // Adopt still changes the parent link. Skip inverse storage for a
    // coordinate row that remains in the same frame.
    static constexpr uint32_t unchanged = 3;
    HierarchyBasis basis = HierarchyBasis::Local;
    uint32_t marked = 0;
    PackedFrame local{};
};

// Resolve all local writes before a host creates or reparents anything.
// Caller provides the authored anchor in poses.back() only for a World
// anchor, since its ordinary input holds the resolved pose. Discard all
// scratch on failure. No persistent matrices or per-child allocation.
bool placeHierarchy(std::span<const HierarchyRow> rows, std::span<const HierarchyWrite> writes,
                    std::span<HierarchyPose> poses);

// Caller-owned paths start with the moving object and the proposed parent
// respectively. Slots identify live authoring rows for this call only. A
// resolved world frame terminates inheritance but not ancestry validation.
struct ParentFrame {
    uint32_t slot, absolute;
    PackedFrame local;
};
struct ParentChange {
    uint32_t before, after;
    PackedFrame local;
};
enum class ParentResult : uint32_t { Invalid, Unchanged, Changed };
ParentResult changeParent(std::span<const ParentFrame> source, std::span<const ParentFrame> destination,
                          ParentChange& change);

// Row indices refer to the current visible projection. A selection anchor
// lives in the host as an owner ID, so a fold, delete or reorder cannot make
// a subsequent Shift select an unrelated row at the old index.
struct BrowserClick {
    uint32_t first, after;
    uint32_t retain, toggle, setAnchor;
};
BrowserClick browserClick(uint32_t count, uint32_t row, uint32_t anchor,
                          bool shift, bool ctrl, bool selected);

enum class BrowserKey : uint32_t { Up, Down, Home, End, Left, Right };
struct BrowserNavigation {
    enum Action : uint32_t { None, Select, Parent, Child, Fold };
    Action action = None;
    uint32_t row = noParent;
};
BrowserNavigation navigateBrowser(BrowserKey key, uint32_t row, uint32_t count,
                                  bool hasChildren, bool folded);
int32_t browserDropZone(double offset, double height, bool hasChildren);

// Edge drag in device-independent pixels. Keep the first boundary crossed
// until re-entry, so a sideways drop cannot scroll the source panel.
struct BrowserScroll {
    double position;
    uint32_t exit, active;
};
BrowserScroll browserScroll(uint32_t exit, double prevX, double prevY, double x, double y,
                            double width, double height, double elapsed, double position, double maximum);


namespace comp_sel { enum class SetOp : uint8_t; }
struct BrowserMarquee {
    double left, top, right, bottom;
    bool tags;
    static BrowserMarquee clip(double x, double y, double px, double py,
                                double width, double height, bool allowTags);
    bool hits(double x0, double y0, double x1, double y1) const;
    comp_sel::SetOp operation(bool shift, bool ctrl) const;
    struct Span { uint32_t first, after; };
    Span tagRange(double clipRight, double width, double pan, uint32_t count) const;
};

// Resolve object selection in authoring order, independent of request order.
// Replace takes the first request as focus. Toggle takes a clicked row
// followed by the previous selection. The first remaining row gets focus
// if the clicked row was removed. Only the first count slots are published.
struct SelectionRow { uint32_t slot; int32_t order; };
struct SelectionPlan { uint32_t count = 0, primary = noParent; };
SelectionPlan orderSelection(std::span<SelectionRow> rows, bool toggle = false);

} // namespace frame::editor
