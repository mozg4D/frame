#pragma once

#include "scene/scene_frame.hpp"

#include <optional>

namespace frame::editor {

// A slot is only valid for a single call. Keep both authored endpoints
// together across deletion, compaction, Undo and Redo.
struct ParentState {
    Guid128 parent;
    SceneFrame local;
};
struct ParentEdit {
    Guid128 owner;
    ParentState before, after;
};

// Preflight against the projected link in a compound transaction. A null
// GUID is a real root link. A missing owner is rejected by the adapter.
const ParentState* parentTarget(const ParentEdit& edit, Guid128 current, bool inverse);
bool writeParent(ParentState& live, const ParentEdit& edit, bool inverse);

// An absent row has no link. A present root has a link to the zero GUID.
// Payloads and handles belong to the host. Only GUIDs survive the journal.
struct GroupRow {
    Guid128 owner, parent;
};
bool writeGroupRow(std::optional<Guid128>& live, const GroupRow& row, bool parentPresent, bool insert);

} // namespace frame::editor
