#include "editor/solo_edit.hpp"

#include <algorithm>

namespace frame::editor::solo {

namespace {

constexpr bool guidLess(const Guid128& a, const Guid128& b) noexcept {
    return a.hi < b.hi || (a.hi == b.hi && a.lo < b.lo);
}

} // namespace

bool SoloState::hasRoot(Guid128 guid) const noexcept {
    if (!active_ || !guid.isValid() || roots_.empty()) return false;
    return std::binary_search(roots_.begin(), roots_.end(), guid, guidLess);
}

bool SoloState::clear() noexcept {
    const bool wasActive = active_;
    active_ = false;
    roots_.clear();
    return wasActive;
}

Status SoloState::set(bool enabled, std::span<const Guid128> selectedGuids) {
    if (!enabled) {
        return clear() ? Status::Ok : Status::Unchanged;
    }
    std::vector<Guid128> next;
    next.reserve(selectedGuids.size());
    for (const Guid128& g : selectedGuids) {
        if (g.isValid()) next.push_back(g);
    }
    if (next.empty()) return Status::EmptySelection;
    std::sort(next.begin(), next.end(), guidLess);
    next.erase(std::unique(next.begin(), next.end()), next.end());
    if (active_ && roots_ == next) return Status::Unchanged;
    active_ = true;
    roots_ = std::move(next);
    return Status::Ok;
}

bool SoloState::toggle(std::span<const Guid128> selectedGuids) {
    if (active_) {
        clear();
        return false;
    }
    (void)set(true, selectedGuids);
    return active_;
}

bool SoloState::isSlotInSolo(u32 slot, std::span<const u32> parentSlots,
                             std::span<const Guid128> guids) const noexcept {
    if (!active_) return true;
    const size_t n = parentSlots.size();
    if (guids.size() != n || slot >= n) return false;
    size_t steps = 0;
    u32 cur = slot;
    while (cur != kInvalidU32) {
        if (cur >= n || steps >= n) return false;
        if (hasRoot(guids[cur])) return true;
        cur = parentSlots[cur];
        ++steps;
    }
    return false;
}

bool projectSoloVisibility(const SoloState& solo,
                           std::span<const Guid128> guids,
                           std::span<editor::VisibilityRow> rows) noexcept {
    using V = editor::VisibilityRow;
    if (!guids.empty()) {
        if (guids.size() != rows.size()) return false;
        if (!solo.active()) {
            for (auto& row : rows) row.flags |= V::Solo;
        } else {
            for (size_t i = 0; i < rows.size(); ++i) {
                if (solo.hasRoot(guids[i])) rows[i].flags |= V::Solo;
                else rows[i].flags &= ~V::Solo;
            }
        }
    }
    return editor::projectVisibility(rows);
}

bool projectSoloVisibilityBytes(const SoloState& solo,
                                const u8* wireGuids,
                                std::span<editor::VisibilityRow> rows) noexcept {
    using V = editor::VisibilityRow;
    if (!solo.active()) {
        for (auto& row : rows) row.flags |= V::Solo;
    } else {
        if (!wireGuids && !rows.empty()) return false;
        for (size_t i = 0; i < rows.size(); ++i) {
            const Guid128 g = Guid128::fromWireBytes(wireGuids + i * 16u);
            if (solo.hasRoot(g)) rows[i].flags |= V::Solo;
            else rows[i].flags &= ~V::Solo;
        }
    }
    return editor::projectVisibility(rows);
}

} // namespace frame::editor::solo
