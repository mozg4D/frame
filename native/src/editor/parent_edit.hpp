#pragma once

#include "scene/scene_frame.hpp"

#include <optional>
#include <span>
#include <string_view>

namespace frame::editor {

// Enabled is an authored flag. A disabled ancestor can hide the active
// camera without surrendering its claim to an incoming camera.
struct CameraTransfer {
    bool occupied = false;
    u8 admit(u8 flags, u8 enabledBit);
};

// Only the identifier belongs to the transfer map. Preserve a pose name,
// including colons in its suffix, and never rewrite a literal parameter.
std::string_view channelReference(std::string_view path);

// Proposed replica graph. Parent -> child and owner -> source edges coexist,
// including children of an Instance. Indices belong to this call only.
struct ReplicaRow {
    static constexpr u32 none = 0xffffffffu;
    enum Flag : u32 {
        Moved = 1,       // new incoming parent edge
        Bound = 2,       // newly assigned or activated source
        Independent = 4 // Instance or Object Cloner
    };
    u32 parent = none, source = none, flags = 0;
    u32 first = none, next = none, work = 0;
};
bool validReplicaLinks(std::span<ReplicaRow> rows);

// Each row is a transform owner. A Target may refer to one object whose
// orientation depends on it. Each owner also depends on its parent.
// Use dense, call-local indices. Both hosts discard this scratch after use.
struct TargetRow {
    static constexpr u32 none = 0xffffffffu, unbound = none - 1;
    u32 parent = none;
    u32 object = none;  // none for ordinary owners, unbound for an empty Target
    u32 first = none, incoming = 0;
};
bool validTargetLinks(std::span<TargetRow> rows);
// Submit enabled bindings in flat authoring order. The last binding to
// each owner wins. Follow incoming from the returned head to evaluate
// dependencies first. The `first` member names the winning Target or none.
// An empty or invalid graph returns none. Discard scratch on failure.
// With a camera slot, object is reused as the effective driver mask.
// Its value is zero for reachable parents and winning Targets including
// the camera itself, or none for rows outside the camera dependencies.
u32 targetOrder(std::span<TargetRow> rows, u32 camera = TargetRow::none);
// Mark the dependencies of distinct sample owners, including locators.
u32 targetOrder(std::span<TargetRow> rows, std::span<const u32> owners);

// Use the evaluated linear map, preserving the authored location of the
// pivot. World origins may be too far away to resolve small local offsets.
struct TargetFreeze {
    PackedFrame local, parent, world;
    std::array<double, 3> pivot;
};
bool freezeTargetLocal(TargetFreeze& row);

// One internal Object binding. Empty GUIDs represent an unbound Instance.
// File links also own resources and remain with the file transaction.
struct InstanceBinding {
    Guid128 owner, before, after;
};
const Guid128* instanceTarget(const InstanceBinding& edit, Guid128 current, bool inverse);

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
// Only GUIDs survive a change of host handle.
struct OwnerLink {
    Guid128 owner, parent;
};
bool writeOwnerLink(std::optional<Guid128>& live, const OwnerLink& row, bool parentPresent, bool insert);

// A view lasts until the adapter publishes the row or moves its name
// into the opposite journal. Selection and Browser folding have other owners.
inline constexpr char defaultGroupName[] = "Group";
inline constexpr char defaultTargetName[] = "Target";
enum class OwnerTransfer : u32 { Create, Capture, Restore };
struct OwnerPayload {
    std::string_view name;
    SceneFrame local, pivot;
    bool visible = true, enabled = true;
    bool hasLocal = false, hasPivot = false;
    bool isTarget = false;
};
bool writeOwnerPayload(OwnerPayload& target, const OwnerPayload& source, OwnerTransfer transfer);

} // namespace frame::editor
