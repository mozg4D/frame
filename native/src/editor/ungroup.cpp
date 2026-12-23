#include "editor/ungroup.hpp"

#include <algorithm>

namespace frame::editor {

uint32_t planUngroup(std::span<UngroupRow> rows, std::span<uint32_t> output) {
    if (rows.empty() || rows.size() >= noParent || output.size() < rows.size()) return 0;
    for (uint32_t i = 0; i < rows.size(); ++i) {
        auto& row = rows[i];
        if (row.parent != noParent && row.parent >= rows.size()) return 0;
        if (row.role != UngroupRole::Ancestor && row.role != UngroupRole::Group) return 0;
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
        if (covering == noParent && rows[at].role == UngroupRole::Group) {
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
    return visited == rows.size() ? count : 0;
}

} // namespace frame::editor
