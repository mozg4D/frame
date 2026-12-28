#include "editor/ungroup.hpp"
#include "editor/selection.hpp"
#include "core/math.hpp"

#include <algorithm>

namespace frame::editor {

uint32_t editHierarchy(HierarchyOp op, std::span<HierarchyRow> rows,
                       std::span<uint32_t> output, std::span<HierarchyWrite> writes) {
    if (rows.size() >= newGroup || output.size() < rows.size() || writes.size() <= rows.size()) return 0;
    if (op == HierarchyOp::Create) {
        if (rows.size() > 1 || (!rows.empty() && (rows[0].role != HierarchyRole::Context ||
            rows[0].parent != noParent))) return 0;
        writes[0] = {newGroup, rows.empty() ? noParent : 0u, noParent};
        return 1;
    }
    if (rows.empty() || (op != HierarchyOp::Group && op != HierarchyOp::Ungroup)) return 0;
    for (uint32_t i = 0; i < rows.size(); ++i) {
        auto& row = rows[i];
        if (row.parent != noParent && row.parent >= rows.size()) return 0;
        if (row.role != HierarchyRole::Context && row.role != HierarchyRole::Group &&
            !(op == HierarchyOp::Group && row.role == HierarchyRole::Object)) return 0;
        row.first = row.next = noParent;
        output[i] = i;
    }

    // Build sibling chains in authored order independent of request order.
    auto indices = output.first(rows.size());
    std::sort(indices.begin(), indices.end(), [&](uint32_t a, uint32_t b) {
        return rows[a].order != rows[b].order ? rows[a].order < rows[b].order : a < b;
    });
    uint32_t head = noParent;
    for (size_t i = indices.size(); i-- > 0;) {
        auto& row = rows[indices[i]];
        auto& first = row.parent == noParent ? head : rows[row.parent].first;
        row.next = first;
        first = indices[i];
    }

    // An explicitly targeted descendant stays intact inside its lifted
    // branch. Visit even covered paths so a disconnected cycle cannot pass.
    uint32_t visited = 0, count = 0, covering = noParent;
    for (auto at = head; at != noParent;) {
        ++visited;
        if (covering == noParent && rows[at].role != HierarchyRole::Context) {
            output[count++] = covering = at;
        }
        if (rows[at].first != noParent) {
            at = rows[at].first;
            continue;
        }
        while (at != noParent) {
            if (at == covering) covering = noParent;
            if (rows[at].next != noParent) {
                at = rows[at].next;
                break;
            }
            at = rows[at].parent;
        }
    }
    if (visited != rows.size() || !count) return 0;
    uint32_t size = 0;
    if (op == HierarchyOp::Group) {
        // The first Browser row supplies both placement and the local frame.
        const auto first = output[0];
        writes[size++] = {newGroup, rows[first].parent, first};
        for (auto root : output.first(count)) writes[size++] = {root, newGroup, noParent};
    } else {
        for (auto root : output.first(count)) {
            const auto parent = rows[root].parent;
            writes[size++] = {root, noParent, root};
            for (auto child = rows[root].first; child != noParent; child = rows[child].next)
                writes[size++] = {child, parent, root};
        }
    }
    return size;
}

uint32_t duplicateRows(std::span<MoveRow> rows, uint32_t* primary) {
    if (rows.empty() || rows.size() >= newGroup) return 0;
    const auto size = static_cast<uint32_t>(rows.size());
    uint32_t preferred = noParent;
    for (auto& row : rows) {
        if (row.role == RowRole::Primary) {
            if (preferred != noParent) return 0;
            preferred = static_cast<uint32_t>(&row - rows.data());
            row.role = RowRole::Requested;
        }
        if ((row.parent != noParent && row.parent >= size) ||
            (row.role != RowRole::Still && row.role != RowRole::Requested)) return 0;
        row.source = noParent;
    }
    // Thread unfinished paths through source, then unwind from the first
    // resolved ancestor. Completed rows have a final role or the still mark.
    // Issuing indices as we unwind installs parents before children.
    constexpr uint32_t done = noParent - 1;
    const auto moving = [&](uint32_t i) { return i != noParent && rows[i].role != RowRole::Still; };
    uint32_t moved = 0;
    for (uint32_t i = 0; i < size; ++i) {
        uint32_t head = noParent, at = i;
        while (at != noParent && rows[at].source != done && rows[at].role < RowRole::Root) {
            auto& row = rows[at];
            if (row.source != noParent) return 0;
            row.source = head == noParent ? at : head;
            head = at;
            at = row.parent;
        }
        bool covered = moving(at);
        while (head != noParent) {
            auto& row = rows[head];
            if (covered) row.role = RowRole::Descendant;
            else if (row.role == RowRole::Requested) row.role = RowRole::Root;
            covered = moving(head);
            head = row.source == head ? noParent : row.source;
            row.source = covered ? moved++ : done;
        }
    }
    if (primary) *primary = preferred;
    return moved;
}

static uint32_t planDrop(std::span<MoveRow> rows, uint32_t target, int32_t zone, bool copy) {
    if (zone < -1 || zone > 2 ||
        (zone == 2 ? target != noParent : target >= rows.size())) return noParent;
    const auto size = static_cast<uint32_t>(rows.size());
    uint32_t preferred = noParent;
    const auto moved = duplicateRows(rows, &preferred);
    const auto moving = [&](uint32_t i) { return i != noParent && rows[i].role != RowRole::Still; };
    if (!moved || moving(target)) return noParent;
    const auto parent = zone == 2 ? noParent : zone == 0 ? target : rows[target].parent;
    // A drop on the background prepends new objects. Moving existing rows
    // to the background puts them at the end of the document.
    const uint32_t cut = zone == 2 ? (copy ? 0u : size) : target + (zone >= 0);
    uint32_t start = 0;
    if (!copy) for (uint32_t i = 0; i < cut; ++i) if (!moving(i)) ++start;

    // Copies keep every original row. Moves compact the gaps first.
    bool changed = copy;
    uint32_t next = 0, branch = start, first = noParent;
    for (uint32_t i = 0; i < size; ++i) {
        if (!copy) {
            if (next == start) next += moved;
            const auto dest = moving(i) ? branch++ : next++;
            rows[dest].source = i;
            if (i != dest) changed = true;
        }
        if (rows[i].role != RowRole::Root) continue;
        if (first == noParent) first = i;
        if (rows[i].parent != parent) {
            rows[i].parent = parent;
            changed = true;
        }
    }
    if (!changed) return noParent;
    if (copy || preferred == noParent || rows[preferred].role != RowRole::Root) preferred = first;
    rows[preferred].role = RowRole::Primary;
    return cut;
}

bool moveRows(std::span<MoveRow> rows, uint32_t target, int32_t zone) {
    return planDrop(rows, target, zone, false) != noParent;
}

uint32_t copyRows(std::span<MoveRow> rows, uint32_t target, int32_t zone) {
    return planDrop(rows, target, zone, true);
}

bool writeRowOrder(std::span<RowWrite> writes, std::span<RowPlacement> inverse, uint32_t count) {
    if (writes.empty() || writes.size() > count || inverse.size() != writes.size() || count >= newGroup)
        return false;
    for (uint32_t i = 0; i < writes.size(); ++i) {
        auto& w = writes[i];
        if (w.source >= count || (w.destination != noParent && w.destination >= count)) return false;
        w.ordinal = i;
        inverse[i].row = w.source;
    }
    const auto earlier = [](const RowPlacement& a, const RowPlacement& b) { return a.row < b.row; };
    if (!std::is_sorted(inverse.begin(), inverse.end(), earlier))
        std::sort(inverse.begin(), inverse.end(), earlier);
    // Contiguous runs share one following neighbor. Interleaved children
    // need their own anchors even when their parent was the only drag root.
    uint32_t next = count, anchor = noParent;
    for (size_t i = inverse.size(); i-- > 0;) {
        auto& p = inverse[i];
        if (p.row == next) return false;
        if (p.row + 1 != next) anchor = p.row + 1;
        p.neighbor = anchor;
        next = p.row;
    }
    // Resolve stable ties by record order. For each anchor subtract the
    // rows already removed before it and add those already placed.
    const auto before = [](const RowWrite& a, const RowWrite& b) {
        return a.destination == b.destination ? a.ordinal < b.ordinal : a.destination < b.destination;
    };
    if (!std::is_sorted(writes.begin(), writes.end(), before))
        std::sort(writes.begin(), writes.end(), before);
    uint32_t removed = 0, placed = 0;
    for (auto& w : writes) {
        const uint32_t at = w.destination == noParent ? count : w.destination;
        while (removed < inverse.size() && inverse[removed].row < at) ++removed;
        if (removed < inverse.size() && inverse[removed].row == at) return false;
        w.destination = at - removed + placed++;
    }
    return true;
}

bool selectionFocus(SelectionView saved, u32& ordinal) {
    ordinal = kInvalidU32;
    if (saved.ordered.empty()) return !saved.primary.isValid();
    if (!saved.primary.isValid() || saved.ordered.size() >= kInvalidU32) return false;
    for (u32 i = 0; i < saved.ordered.size(); ++i) {
        const auto id = saved.ordered[i];
        if (!id.isValid()) return false;
        if (id != saved.primary) continue;
        if (ordinal != kInvalidU32) return false;
        ordinal = i;
    }
    return ordinal != kInvalidU32;
}

SelectionPlan orderSelection(std::span<SelectionRow> rows, bool toggle) {
    if (rows.empty()) return {};
    const auto focus = rows.front().slot;
    const bool remove = toggle && std::any_of(rows.begin() + 1, rows.end(),
        [focus](const auto& row) { return row.slot == focus; });
    if (remove) {
        const auto end = std::remove_if(rows.begin(), rows.end(),
            [focus](const auto& row) { return row.slot == focus; });
        rows = rows.first(static_cast<size_t>(end - rows.begin()));
        if (rows.empty()) return {};
    }
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
        return a.order != b.order ? a.order < b.order : a.slot < b.slot;
    });
    const auto end = std::unique(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
        return a.slot == b.slot;
    });
    return {static_cast<uint32_t>(end - rows.begin()), remove ? rows.front().slot : focus};
}

Mat4d unpackLocal(const PackedFrame& value) {
    return Mat4d::unpackAffine(value.data());
}

bool packLocal(const Mat4d& m, PackedFrame& value) {
    value = m.packedAffine();
    return std::all_of(value.begin(), value.end(), [](double x) { return std::isfinite(x); });
}

bool placeHierarchy(std::span<const HierarchyRow> rows, std::span<const HierarchyWrite> writes,
                    std::span<HierarchyPose> poses) {
    using Basis = HierarchyBasis;
    const auto n = rows.size();
    if (!n || n >= newGroup || poses.size() != n + 1 || writes.empty() || writes.size() > n + 1) return false;
    for (uint32_t i = 0; i < n; ++i) {
        if (rows[i].parent != noParent && rows[i].parent >= n) return false;
        if (poses[i].basis > Basis::WorldCloner) return false;
        poses[i].marked = 0;
        for (double v : poses[i].local) if (!std::isfinite(v)) return false;
    }
    const auto resolved = [&](uint32_t i) { return poses[i].basis >= Basis::World; };
    const auto inherited = [&](uint32_t p) {
        return p != noParent && (poses[p].basis == Basis::Cloner || poses[p].basis == Basis::WorldCloner)
            ? noParent : p;
    };
    const auto parent = [&](uint32_t i) {
        return resolved(i) ? noParent : inherited(rows[i].parent);
    };
    const auto matrix = [&](uint32_t i) { return unpackLocal(poses[i].local); };

    // The first common ancestor cancels, even when its translation would
    // round away the entire edit. Cache the destination inverse for siblings.
    if (writes.front().node == newGroup) {
        const auto anchor = writes.front().anchor, p = writes.front().parent;
        if (anchor >= n || writes.size() < 2 || writes[1].node != anchor || rows[anchor].parent != p) return false;
        if (!resolved(anchor)) poses.back().local = poses[anchor].local;
        for (double v : poses.back().local) if (!std::isfinite(v)) return false;
        const auto group = unpackLocal(poses.back().local);
        const auto destination = inherited(p);
        for (auto i = destination; i != noParent; i = parent(i)) {
            if (poses[i].marked) return false;
            poses[i].marked = 1;
        }
        uint32_t previous = newGroup;
        Mat4d inverse{};
        for (const auto& w : writes.subspan(1)) {
            if (w.node >= n || w.parent != newGroup || w.anchor != noParent || poses[w.node].marked) return false;
            auto source = matrix(w.node);
            auto common = parent(w.node);
            size_t depth = 0;
            poses[w.node].marked = 2;
            while (common != noParent && poses[common].marked != 1) {
                if (poses[common].marked == 2) return false;
                if (++depth >= n) return false;
                source = Mat4d::mulAffine(matrix(common), source);
                common = parent(common);
            }
            if (common != previous) {
                auto target = group;
                for (auto i = destination; i != common; i = parent(i))
                    target = Mat4d::mulAffine(matrix(i), target);
                if (!Mat4d::tryInverseAffine(target, inverse)) return false;
                for (double v : inverse.m) if (!std::isfinite(v)) return false;
                previous = common;
            }
            const auto local = w.node == anchor && !resolved(anchor)
                ? Mat4d::identity() : Mat4d::mulAffine(inverse, source);
            if (!packLocal(local, poses[w.node].local)) return false;
        }
        return true;
    }

    // Ordinary promotion is exactly one product. A resolved world input
    // needs the new parent's inverse, which is common to this child run.
    uint32_t removed = noParent;
    Mat4d inverse{};
    bool ready = false;
    for (const auto& w : writes) {
        if (w.node >= n || poses[w.node].marked) return false;
        poses[w.node].marked = 1;
        if (w.removes()) {
            if (rows[w.node].role != HierarchyRole::Group || w.parent != noParent) return false;
            removed = w.node;
            ready = false;
            continue;
        }
        if (removed == noParent || w.anchor != removed || rows[w.node].parent != removed ||
            w.parent != rows[removed].parent) return false;
        const bool absolute = resolved(w.node);
        auto local = matrix(w.node);
        if (!absolute) local = Mat4d::mulAffine(matrix(removed), local);
        if (absolute || resolved(removed)) {
            if (!ready) {
                Mat4d target{};
                size_t depth = 0;
                for (auto i = inherited(w.parent); i != noParent; i = parent(i)) {
                    if (++depth > n) return false;
                    target = Mat4d::mulAffine(matrix(i), target);
                }
                if (!Mat4d::tryInverseAffine(target, inverse)) return false;
                for (double v : inverse.m) if (!std::isfinite(v)) return false;
                ready = true;
            }
            local = Mat4d::mulAffine(inverse, local);
        }
        if (!packLocal(local, poses[w.node].local)) return false;
    }
    return true;
}

ParentResult changeParent(std::span<const ParentFrame> source, std::span<const ParentFrame> destination,
                          ParentChange& change) {
    if (source.empty() || source.front().slot == noParent) return ParentResult::Invalid;
    const uint32_t owner = source.front().slot;
    auto validate = [owner](std::span<const ParentFrame> path, bool fromOwner) {
        for (size_t i = 0; i < path.size(); ++i) {
            const auto& row = path[i];
            if (row.slot == noParent || row.absolute > 1 || (row.slot == owner && (!fromOwner || i)))
                return false;
            for (double v : row.local) if (!std::isfinite(v)) return false;
        }
        return true;
    };
    if (!validate(source, true) || !validate(destination, false)) return ParentResult::Invalid;
    const auto before = source.size() > 1 ? source[1].slot : noParent;
    const auto after = destination.empty() ? noParent : destination.front().slot;
    if (before == after) return ParentResult::Unchanged;

    // Remove the common suffix before multiplying. Subtracting two world
    // translations can discard an entire local edit far from the origin.
    auto effective = [](std::span<const ParentFrame> path) {
        for (size_t i = 0; i < path.size(); ++i) if (path[i].absolute) return path.first(i + 1);
        return path;
    };
    source = effective(source);
    destination = effective(destination);
    while (!destination.empty() && source.size() > 1 && source.back().slot == destination.back().slot) {
        source = source.first(source.size() - 1);
        destination = destination.first(destination.size() - 1);
    }
    auto compose = [](std::span<const ParentFrame> path) {
        Mat4d result{};
        for (const auto& row : path) result = Mat4d::mulAffine(unpackLocal(row.local), result);
        return result;
    };
    auto local = compose(source);
    if (!destination.empty()) {
        const auto parent = compose(destination);
        Mat4d inverse{};
        if (!Mat4d::tryInverseAffine(parent, inverse)) return ParentResult::Invalid;
        local = Mat4d::mulAffine(inverse, local);
    }
    PackedFrame packed{};
    if (!packLocal(local, packed)) return ParentResult::Invalid;
    change = {before, after, packed};
    return ParentResult::Changed;
}

} // namespace frame::editor
