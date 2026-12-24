#include "editor/ungroup.hpp"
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

bool moveRows(std::span<MoveRow> rows, uint32_t target, int32_t zone) {
    if (rows.empty() || rows.size() >= newGroup || zone < -1 || zone > 2 ||
        (zone == 2 ? target != noParent : target >= rows.size())) return false;
    const auto size = static_cast<uint32_t>(rows.size());
    for (auto& row : rows) {
        if ((row.parent != noParent && row.parent >= size) ||
            (row.role != RowRole::Still && row.role != RowRole::Requested)) return false;
        row.source = noParent;
    }
    // Thread the path through source, then unwind from the first resolved
    // ancestor. Only a completed path has the done mark. No depth limit.
    constexpr uint32_t done = noParent - 1;
    const auto moving = [&](uint32_t i) { return i != noParent && rows[i].role != RowRole::Still; };
    uint32_t moved = 0;
    for (uint32_t i = 0; i < size; ++i) {
        uint32_t head = noParent, at = i;
        while (at != noParent && rows[at].source != done) {
            auto& row = rows[at];
            if (row.source != noParent) return false;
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
            if (covered) ++moved;
            head = row.source == head ? noParent : row.source;
            row.source = done;
        }
    }
    if (!moved || moving(target)) return false;
    const auto parent = zone == 2 ? noParent : zone == 0 ? target : rows[target].parent;
    const uint32_t cut = zone == 2 ? size : target + (zone >= 0);
    uint32_t start = 0;
    for (uint32_t i = 0; i < cut; ++i) if (!moving(i)) ++start;

    // Stable splice of entire branches, including interleaved descendants.
    bool changed = false;
    uint32_t next = 0, branch = start;
    for (uint32_t i = 0; i < size; ++i) {
        if (next == start) next += moved;
        const auto dest = moving(i) ? branch++ : next++;
        rows[dest].source = i;
        if (i != dest) changed = true;
        if (rows[i].role == RowRole::Root && rows[i].parent != parent) {
            rows[i].parent = parent;
            changed = true;
        }
    }
    return changed;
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
        for (const auto& row : path) {
            Mat4d local{};
            for (unsigned c = 0; c < 4; ++c) std::copy_n(row.local.data() + c * 3, 3, local.m + c * 4);
            result = Mat4d::mulAffine(local, result);
        }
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
    for (unsigned c = 0; c < 4; ++c) std::copy_n(local.m + c * 4, 3, packed.data() + c * 3);
    for (double v : packed) if (!std::isfinite(v)) return ParentResult::Invalid;
    change = {before, after, packed};
    return ParentResult::Changed;
}

} // namespace frame::editor
