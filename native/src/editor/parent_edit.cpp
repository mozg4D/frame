#include "editor/parent_edit.hpp"

namespace frame::editor {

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

bool writeGroupPayload(GroupPayload& target, const GroupPayload& source, GroupTransfer transfer) {
    const bool create = transfer == GroupTransfer::Create;
    if (!create && transfer != GroupTransfer::Capture && transfer != GroupTransfer::Restore) return false;
    if ((!create && !source.name.data()) || (source.hasLocal && !source.local.finite()) ||
        (source.hasPivot && (create || !source.pivot.finite()))) return false;
    // An empty authored name is distinct from an omitted one. Preserve
    // native metre components and the presence of an explicit identity.
    GroupPayload next{};
    next.name = source.name.data() ? source.name : std::string_view{defaultGroupName};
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
