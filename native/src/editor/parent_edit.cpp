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

} // namespace frame::editor
