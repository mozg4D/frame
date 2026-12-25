#include "editor/parent_edit.hpp"

#include <algorithm>
#include <cmath>

namespace frame::editor {

bool freezeTargetLocal(TargetFreeze& row) {
    const auto valid = [](const auto& a) {
        return std::all_of(a.begin(), a.end(), [](double v) { return std::isfinite(v); });
    };
    if (!valid(row.local) || !valid(row.parent) || !valid(row.world) || !valid(row.pivot)) return false;
    Mat4d parent = unpackLocal(row.parent);
    Mat4d world = unpackLocal(row.world);
    const Mat4d local = unpackLocal(row.local);
    // Only the basis changes. Ignore origin terms before inversion to
    // avoid subtracting two large, already rounded world coordinates.
    for (unsigned i = 12; i < 15; ++i) parent.m[i] = world.m[i] = 0.;
    Mat4d inverse{};
    if (!Mat4d::tryInverseAffine(parent, inverse)) return false;
    auto frozen = Mat4d::mulAffine(inverse, world);
    for (unsigned i = 0; i < 3; ++i) {
        double shift = 0.;
        for (unsigned j = 0; j < 3; ++j)
            shift += (local.m[j * 4 + i] - frozen.m[j * 4 + i]) * row.pivot[j];
        frozen.m[12 + i] = shift == 0. ? local.m[12 + i] : local.m[12 + i] + shift;
    }
    PackedFrame result{};
    if (!packLocal(frozen, result)) return false;
    row.local = result;
    return true;
}

static bool solveTargetGraph(std::span<TargetRow> rows, u32* order) {
    using Row = TargetRow;
    if (rows.size() >= Row::unbound) return false;
    const auto size = static_cast<u32>(rows.size());
    // Validate all kinds before overwriting object indices with list links.
    for (auto& row : rows) {
        if (row.parent != Row::none && row.parent >= size) return false;
        if (row.object < Row::unbound &&
            (row.object >= size || rows[row.object].object != Row::none)) return false;
        row.first = Row::none;
        row.incoming = 0;
    }
    for (u32 i = 0; i < size; ++i) {
        auto& row = rows[i];
        if (row.parent != Row::none) ++rows[row.parent].incoming;
        if (row.object < size) {
            auto& head = rows[row.object].first;
            row.object = head;
            head = i;
            ++row.incoming;
        }
    }
    // Drop each source exactly once. A zero count can hold the next ready
    // row, so even a deep chain needs neither recursion nor a second array.
    u32 ready = Row::none;
    auto push = [&](u32 i) {
        rows[i].incoming = ready;
        ready = i;
    };
    for (u32 i = 0; i < size; ++i) if (!rows[i].incoming) push(i);
    u32 visited = 0, head = Row::none;
    while (ready != Row::none) {
        const u32 source = ready;
        auto& row = rows[source];
        ready = row.incoming;
        // Edges point at dependencies. Reverse the completed rows to put
        // every inherited frame and locator before the owner that uses it.
        if (order) {
            row.incoming = head;
            head = source;
        }
        ++visited;
        if (row.parent != Row::none && !--rows[row.parent].incoming) push(row.parent);
        for (u32 i = row.first; i != Row::none; i = rows[i].object) {
            if (!--rows[i].incoming) push(i);
        }
    }
    if (visited != size) return false;
    if (order) *order = head;
    return true;
}

bool validTargetLinks(std::span<TargetRow> rows) {
    return solveTargetGraph(rows, nullptr);
}

u32 targetOrder(std::span<TargetRow> rows) {
    u32 head = TargetRow::none;
    return solveTargetGraph(rows, &head) ? head : TargetRow::none;
}

const ParentState* parentTarget(const ParentEdit& edit, Guid128 current, bool inverse) {
    const auto& source = inverse ? edit.after : edit.before;
    const auto& target = inverse ? edit.before : edit.after;
    if (!edit.owner.isValid() || source.parent != current || current == edit.owner ||
        target.parent == edit.owner || current == target.parent ||
        !source.local.finite() || !target.local.finite()) return nullptr;
    return &target;
}

bool writeParent(ParentState& live, const ParentEdit& edit, bool inverse) {
    const auto* target = parentTarget(edit, live.parent, inverse);
    if (!target) return false;
    live = *target;
    return true;
}

bool writeGroupRow(std::optional<Guid128>& live, const GroupRow& row, bool parentPresent, bool insert) {
    if (!row.owner.isValid() || row.owner == row.parent || (row.parent.isValid() && !parentPresent)) return false;
    if (insert) {
        if (live) return false;
        live = row.parent;
    } else {
        if (!live || *live != row.parent) return false;
        live.reset();
    }
    return true;
}

bool writeOwnerPayload(OwnerPayload& target, const OwnerPayload& source, OwnerTransfer transfer) {
    const bool create = transfer == OwnerTransfer::Create;
    if (!create && transfer != OwnerTransfer::Capture && transfer != OwnerTransfer::Restore) return false;
    // New Targets use their parent's frame. Only wrapping can supply a
    // placement at creation. Hosts still capture Target references.
    if (source.isTarget && (!create || source.hasLocal)) return false;
    if ((!create && !source.name.data()) || (source.hasLocal && !source.local.finite()) ||
        (source.hasPivot && (create || !source.pivot.finite()))) return false;
    // An empty authored name is distinct from an omitted one. Preserve
    // native metre components and the presence of an explicit identity.
    OwnerPayload next{};
    next.isTarget = source.isTarget;
    next.name = source.name.data() ? source.name :
        (source.isTarget ? std::string_view{defaultTargetName} : std::string_view{defaultGroupName});
    if (source.hasLocal) { next.local = source.local; next.hasLocal = true; }
    if (!create) {
        if (source.hasPivot) { next.pivot = source.pivot; next.hasPivot = true; }
        next.visible = source.visible;
        next.enabled = source.enabled;
    }
    target = next;
    return true;
}

} // namespace frame::editor
