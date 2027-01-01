#pragma once

#include "core/types.hpp"
#include "editor/selection.hpp"

#include <span>
#include <vector>

namespace frame::editor::solo {

enum class Status : u32 {
    Ok             = 0u,
    Unchanged      = 1u,
    EmptySelection = 2u,
    InvalidInput   = 3u,
};

// Document-scoped Isolate/Solo state.
// Stores sorted, unique, valid root GUIDs only (never pre-expands descendants).
// VisibilityRow::inherit dynamically flows V::Solo down the hierarchy so newly
// created, duplicated, or reparented children under a soloed parent stay visible.
class SoloState {
public:
    bool active() const noexcept { return active_; }
    size_t rootCount() const noexcept { return roots_.size(); }
    std::span<const Guid128> roots() const noexcept { return roots_; }

    bool hasRoot(Guid128 guid) const noexcept;
    bool clear() noexcept;

    // Set Solo ON/OFF. Enabling with an empty valid selection returns
    // Status::EmptySelection without mutating existing active_ or roots_.
    Status set(bool enabled, std::span<const Guid128> selectedGuids);

    // Interactive UI toggle: if active, clears Solo and returns false;
    // otherwise attempts set(true, selectedGuids) and returns active().
    bool toggle(std::span<const Guid128> selectedGuids);

    // C-26 invariant: while at least one solo root remains live, retain ALL
    // recorded root GUIDs (including deleted ones) so Undo restores deleted
    // soloed objects visible inside active Solo. Exit Solo only when 0 survive.
    // Returns true iff Solo transitioned from active to inactive.
    // Scan whichever side can stream its keys and stop at the first live root.
    template<class Matches>
    bool prune(size_t candidateCount, Matches&& matches) {
        if (!active_) return false;
        for (size_t i = 0; i < candidateCount; ++i) {
            if (matches(i)) return false;
        }
        return clear();
    }

    template<class IsLive>
    bool prune(IsLive&& isLive) {
        return prune(roots_.size(), [&](size_t i) { return isLive(roots_[i]); });
    }

    // Dynamic single-slot Solo membership (walks ancestors with cycle bound).
    bool isSlotInSolo(u32 slot, std::span<const u32> parentSlots,
                      std::span<const Guid128> guids) const noexcept;

private:
    bool                 active_ = false;
    std::vector<Guid128> roots_;
};

// Project effective visibility across rows.
// When guids is empty, preserves caller-supplied V::Solo bits and delegates
// directly to editor::projectVisibility(rows).
// When guids is non-empty, requires guids.size() == rows.size(), sets/clears
// V::Solo per row from solo, and propagates via editor::projectVisibility(rows).
bool projectSoloVisibility(const SoloState& solo,
                           std::span<const Guid128> guids,
                           std::span<editor::VisibilityRow> rows) noexcept;

// Zero-allocation wire-GUID variant for WASM: reads count * 16 packed bytes directly
// without heap allocation so callers never trigger WASM memory.grow mid-call.
bool projectSoloVisibilityBytes(const SoloState& solo,
                                const u8* wireGuids,
                                std::span<editor::VisibilityRow> rows) noexcept;

} // namespace frame::editor::solo
