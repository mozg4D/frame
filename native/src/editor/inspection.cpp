#include "editor/inspection.hpp"

#include <algorithm>
#include <cmath>

namespace frame::editor {

bool inspectGroups(std::span<InspectionRow> rows) {
    constexpr uint32_t none = UINT32_MAX;
    if (rows.size() >= none) return false;
    const auto n = static_cast<uint32_t>(rows.size());
    for (auto& row : rows) {
        if ((row.parent != none && row.parent >= n) ||
            row.kind > InspectionKind::Target || row.geometry > 1) return false;
        if (row.geometry || inspectionBranch(row.kind)) {
            for (unsigned k = 0; k < 3; ++k) {
                if (!std::isfinite(row.min[k])) return false;
                if (row.geometry && (!std::isfinite(row.max[k]) || row.min[k] > row.max[k])) return false;
            }
            if (!std::isfinite(row.max[0])) return false;
        }
        row.firstSource = row.nextSource = none;
        row.pending = 0;
    }
    // Prepend in reverse order. Excluded inputs still participate in bounds.
    for (uint32_t i = n; i-- > 0;) {
        auto& row = rows[i];
        if (row.parent == none) continue;
        auto& parent = rows[row.parent];
        ++parent.pending;
        // A Target can own direct inputs but never supplies one itself.
        if (inspectionBranch(parent.kind) && row.kind != InspectionKind::Other && row.kind != InspectionKind::Target) {
            row.nextSource = parent.firstSource;
            parent.firstSource = i;
        }
    }
    uint32_t visited = 0;
    for (uint32_t i = 0; i < n; ++i) {
        auto* row = &rows[i];
        while (row->pending == 0) {
            row->pending = none;
            ++visited;
            if (row->parent == none) break;
            auto& parent = rows[row->parent];
            if (row->geometry) {
                if (!parent.geometry) {
                    parent.min = row->min;
                    parent.max = row->max;
                    parent.geometry = 1;
                } else {
                    for (unsigned k = 0; k < 3; ++k) {
                        parent.min[k] = std::min(parent.min[k], row->min[k]);
                        parent.max[k] = std::max(parent.max[k], row->max[k]);
                    }
                }
            }
            --parent.pending;
            row = &parent;
        }
    }
    if (visited != n) return false; // cycle
    for (auto& row : rows) {
        if (!inspectionBranch(row.kind) || row.geometry) continue;
        const double radius = std::max(1e-6, row.max[0] * 12.0);
        for (unsigned k = 0; k < 3; ++k) {
            row.max[k] = row.min[k] + radius;
            row.min[k] -= radius;
            if (!std::isfinite(row.min[k]) || !std::isfinite(row.max[k])) return false;
        }
    }
    return true;
}

} // namespace frame::editor
