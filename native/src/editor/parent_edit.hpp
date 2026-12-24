#pragma once

#include "scene/scene_frame.hpp"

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

} // namespace frame::editor
