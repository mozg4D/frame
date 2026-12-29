#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "editor/parent_edit.hpp"
#include "editor/ungroup.hpp"

#include <array>
#include <span>
#include <vector>

namespace frame::editor::copy {

inline constexpr PackedFrame kIdentityPackedFrame{
    1.0, 0.0, 0.0,
    0.0, 1.0, 0.0,
    0.0, 0.0, 1.0,
    0.0, 0.0, 0.0
};

inline constexpr u8 kFlagVisible = 1u << 0;
inline constexpr u8 kFlagEnabled = 1u << 1;
inline constexpr u8 kFlagFolded  = 1u << 2;

enum class Status : u32 {
    Ok                 = 0u,
    NoOp               = 1u, // empty selection on Copy, empty clipboard on Paste
    InvalidInput       = 2u, // bad indices, cycle in source graph, non-finite frames
    InvalidDestination = 3u, // drop inside moving closure, singular drop parent frame
    CycleDetected      = 4u, // BrowserDrop external Target/Instance/Cloner cycle
    MissingExternalRef = 5u, // Paste external Instance/Target/active-Cloner absent in destination
    LimitExceeded      = 6u, // row count overflow (count + added >= newGroup)
};

enum class CopyMode : u32 {
    Duplicate   = 0u, // scene.duplicate, Ctrl+D, Viewport Ctrl-drag
    BrowserDrop = 1u, // Browser Ctrl-drag copy / reparentOrReorderRootsWithUndo(..., copyMode=true)
    Paste       = 2u, // edit.paste, Ctrl+V, cross-tab / HASH clipboard paste
};

enum class RefKind : u32 {
    Instance        = 0u, // InstanceParams::sourceGuid / spline.params.object
    Target          = 1u, // TargetParams::targetGuid / spline.params.object
    ClonerActive    = 2u, // ClonerMode::Surface / params.type === 'object'
    ClonerDormant   = 3u, // non-Surface Cloner retaining targetGuid
    PhysicsCollider = 4u, // PhysicsTag collider / non-blocking auxiliary ref
};

enum class NodeKind : u8 {
    Other    = 0u,
    Camera   = 1u,
    Cloner   = 2u,
    Unite    = 3u,
    Target   = 4u,
    Instance = 5u,
};

enum class RefResolution : u32 {
    RemapInternal = 0u,
    KeepExternal  = 1u,
};

// Lightweight per-node description for source or destination scene graph.
struct SceneNode {
    Guid128     guid{};
    u32         parent        = kInvalidU32; // caller dense slot (0..N-1) or kInvalidU32
    i32         order         = 0;           // authored sibling order key
    NodeKind    kind          = NodeKind::Other;
    u8          flags         = 0u;          // kFlagVisible | kFlagEnabled | kFlagFolded
    u8          resolvedWorld = 0u;          // 1 => local already stores world pose (aimed owner / leveled camera)
    PackedFrame local         = kIdentityPackedFrame;
};

// Outgoing object reference attached to a node in either the live scene or clipboard closure.
struct ObjectRef {
    u32     ownerSlot = kInvalidU32;
    RefKind kind      = RefKind::Instance;
    Guid128 target{};
};

// Clipboard capture plan (used by edit.copy on both hosts).
struct CapturePlan {
    std::vector<u32> roots;         // top-level root slots (antichain, authored order)
    std::vector<u32> authoredOrder; // all captured slots in flat authored order
    std::vector<u32> installOrder;  // all captured slots in strict parent-first order
    std::vector<u32> flatRank;      // flatRank[installIdx] = 0..M-1 rank in authoredOrder
    std::vector<u8>  isRootMask;    // size M (indexed by installIdx): 1 => clear parent, freeze world frame
};

// Planned per-member installation record for Duplicate / BrowserDrop / Paste.
struct CopyMember {
    u32         sourceSlot    = kInvalidU32; // caller dense slot in source scene (Dup/Drop) or clipboard (Paste)
    u32         authoredRank  = 0u;          // 0..M-1 relative authored insertion rank at cut
    u32         rootOrdinal   = kInvalidU32; // kInvalidU32 for descendants; 0..R-1 for copied/pasted roots
    Guid128     sourceGuid{};
    Guid128     destGuid{};
    Guid128     destParent{};
    u8          destFlags     = 0u;          // cleared Selected|Hovered, CameraTransfer-admitted Enabled bit
    bool        overrideLocal = false;       // true when BrowserDrop or Unite Paste computes new local frame
    PackedFrame destLocal     = kIdentityPackedFrame;
};

struct ResolvedRef {
    u32           refIndex   = 0u; // index into caller's sceneRefs / clipRefs
    RefResolution resolution = RefResolution::KeepExternal;
    Guid128       destTarget{};
};

struct CopyPlan {
    u32                      cut                 = 0u;          // authored insertion cut in destination
    u32                      unitePasteParent    = kInvalidU32; // Paste only: winning Unite target slot
    bool                     uniteParentFellBack = false;       // Paste only: Unite rejected for cycle/singularity
    std::vector<CopyMember>  members;                           // strict parent-first installation order (size M)
    std::vector<u32>         authoredMembers;                   // indices into `members` in flat authored order (size M)
    std::vector<ResolvedRef> resolvedRefs;                      // remapped or preserved refs for copied members
    std::vector<u32>         selectedMemberIdx;                 // indices into `members` (copied roots in authored order)
    u32                      primaryMemberIdx    = kInvalidU32; // index into `members` owning primary focus
};

// 1. Clipboard capture (edit.copy): iterative O(N) antichain + parent-first + flat authored ranks.
Status planClipboardCapture(std::span<const SceneNode> scene,
                            std::span<const u32> selectionSlots,
                            CapturePlan& out);

// 2. Duplicate (scene.duplicate / Ctrl+D / Viewport Ctrl-drag).
Status planDuplicate(std::span<const SceneNode> scene,
                     std::span<const ObjectRef> sceneRefs,
                     std::span<const u32> requestedSlots,
                     std::span<const Guid128> freshGuids,
                     CopyPlan& out);

// 3. Browser Ctrl-drag copy drop (duplicateRows / copyRows + external Target/Instance/Cloner cycle check + changeParent).
Status planCopyDrop(std::span<const SceneNode> scene,
                    std::span<const ObjectRef> sceneRefs,
                    std::span<const u32> requestedSlots,
                    u32 targetSlot,
                    i32 zone,
                    std::span<const Guid128> freshGuids,
                    CopyPlan& out);

// 4. Unite auto-paste parent resolution (shared by Desktop & PWA).
u32 resolveUnitePasteParent(std::span<const SceneNode> destScene,
                            std::span<const u32> destSelectedRoots);

// 5. Clipboard paste (edit.paste / Ctrl+V / cross-tab HASH paste).
Status planPaste(std::span<const SceneNode> destScene,
                 std::span<const ObjectRef> destRefs,
                 std::span<const u32> destSelectedRoots,
                 std::span<const SceneNode> clipNodes,
                 std::span<const ObjectRef> clipRefs,
                 std::span<const Guid128> freshGuids,
                 const PackedFrame* uniteParentWorldMm,
                 CopyPlan& out);

const char* statusCode(Status st) noexcept;
const char* statusMessage(Status st) noexcept;

} // namespace frame::editor::copy
