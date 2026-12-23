#include "editor/ungroup.hpp"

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

} // namespace frame::editor
