#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "editor/parent_edit.hpp"

#include <span>
#include <vector>

namespace frame::editor::convert {

inline constexpr PackedFrame kIdentityPackedFrame{
    1.0, 0.0, 0.0,
    0.0, 1.0, 0.0,
    0.0, 0.0, 1.0,
    0.0, 0.0, 0.0
};

inline constexpr u32 kFlagEnabled        = 1u << 0;
inline constexpr u32 kFlagHasMesh        = 1u << 1;
inline constexpr u32 kFlagHasSpline      = 1u << 2;
inline constexpr u32 kFlagHasQuadPatch   = 1u << 3;
inline constexpr u32 kFlagHasMorphTag    = 1u << 4;
inline constexpr u32 kFlagHasBuildError  = 1u << 5;
inline constexpr u32 kFlagIsFileInstance = 1u << 6;
inline constexpr u32 kFlagHasLocalOrigin = 1u << 7;
inline constexpr u32 kFlagIsEmpty        = 1u << 8;

enum class Status : u32 {
    Ok           = 0u,
    NoOp         = 1u,
    InvalidInput = 2u,
    Unsupported  = 3u,
    RejectMorph  = 4u,
    RejectError  = 5u,
};

enum class ConvertKind : u8 {
    Group       = 0u,
    Mesh        = 1u,
    Instance    = 2u,
    Symmetry    = 3u,
    Cloner      = 4u,
    Light       = 5u,
    Camera      = 6u,
    Spline      = 7u,
    Extrude     = 8u,
    Lathe       = 9u,
    Sweep       = 10u,
    Boolean     = 11u,
    SplinePatch = 12u,
    Target      = 13u,
    Unite       = 14u,
    ParamSolid  = 15u,
    ParamSpline = 16u,
    Plant       = 17u,
    StockAsset  = 18u,
    Unknown     = 255u,
};

enum class ConvertAction : u8 {
    Unsupported           = 0u,
    RejectMorph           = 1u,
    RejectError           = 2u,
    NoOp                  = 3u,
    ParamSplineToSpline   = 4u,
    SolidOrProfileToPatch = 5u,
    PatchToMesh           = 6u,
    BooleanToMesh         = 7u,
    BooleanToSpline       = 8u,
    UniteToMesh           = 9u,
    AssetToMesh           = 10u,
    QuadPatchToPatch      = 11u,
    MeshToPatch           = 12u,
    UnpackInstance        = 13u,
    BakeReplicaGroup      = 14u,
};

enum class RefKind : u32 {
    Instance = 0u,
    Target   = 1u,
    Cloner   = 2u,
    Physics  = 3u,
};

struct SceneNode {
    u32         parent = kInvalidU32; // dense slot 0..N-1 or kInvalidU32 for root
    i32         order  = 0;           // authored sibling order
    ConvertKind kind   = ConvertKind::Unknown;
    u32         flags  = 0u;
};

struct RefEdge {
    u32     ownerSlot  = kInvalidU32;
    u32     targetSlot = kInvalidU32;
    RefKind kind       = RefKind::Instance;
};

struct LiftOp {
    u32  slot           = kInvalidU32;
    u32  destParentSlot = kInvalidU32; // kInvalidU32 for scene root
    bool preserveWorld  = true;
};

struct CleanupOptions {
    u32  ownerSlot                     = kInvalidU32; // surviving generator/anchor slot (excluded as external referrer)
    u32  liftExternalDestSlot          = kInvalidU32; // destination for kept external refs & lifted non-consumed direct children
    u32  liftNestedDestSlot            = kInvalidU32; // destination for surviving children of deleted consumed nodes
    bool removeAllDescendants          = false;       // remove all descendants of ownerSlot
    bool expandConsumedSubtrees        = false;       // expand consumedSlots to include their subtrees
    bool liftNonConsumedDirectChildren = false;       // Extrude/Lathe/Sweep lifts non-consumed direct children to parent
    bool includeOwnerInDelete          = false;       // e.g. replacing Group with new Mesh when requested
    bool soloActive                    = false;
};

struct CleanupPlan {
    std::vector<u8>     keepExternalMask;  // size N: 1 if consumed node is preserved for external refs
    std::vector<LiftOp> liftOps;           // reparent before destruction (world frame preserved)
    std::vector<u32>    deleteOrder;       // strict deepest-first post-order via del::planDelete
    std::vector<u32>    targetFreezeSlots; // surviving active Target owners targeting a deleted slot
    bool                soloExited = false;
};

struct ConvertPlan {
    ConvertAction action = ConvertAction::Unsupported;
    CleanupPlan   cleanup;
};

enum class ConnectStepKind : u8 {
    UnpackInstance      = 0u,
    ConnectReplicaGroup = 1u,
    QuadPatchToPatch    = 2u,
    ConvertSingle       = 3u,
    PassThroughMesh     = 4u,
    MergeSplines        = 5u,
    MergeMeshes         = 6u,
    MergePatches        = 7u,
};

struct ConnectStep {
    ConnectStepKind  kind         = ConnectStepKind::PassThroughMesh;
    ConvertAction    singleAction = ConvertAction::NoOp;
    std::vector<u32> slots; // 1 slot for single ops; >=2 for Merge* (slots[0] = anchor)
};

struct ConnectPlan {
    std::vector<u32>         roots;        // deduplicated top-level antichain roots in request order
    std::vector<ConnectStep> steps;        // deterministic ordered steps
    bool                     allInstances = false;
};

struct LocalOriginBakeResult {
    PackedFrame              ownerLocalMm = kIdentityPackedFrame;
    PackedFrame              ownerPivotMm = kIdentityPackedFrame;
    std::vector<PackedFrame> childLocalsMm;
};

// Pure classification of one target node for Make Editable (scene.convert).
ConvertAction classifyConvert(ConvertKind kind, u32 flags, bool allowPlainMeshRecognize = true) noexcept;

// Whether a node kind is admitted by scene.connect (matches PWA & Desktop contracts).
bool isConnectableKind(ConvertKind kind) noexcept;

// Iterative O(N + E) external-reference preservation, world-frame lifting,
// post-order deletion, Target freezing, and C-26 Solo exit planner.
Status planConsumedCleanup(std::span<const SceneNode> nodes,
                           std::span<const RefEdge> refs,
                           std::span<const u32> consumedSlots,
                           std::span<const u32> soloLiveSlots,
                           const CleanupOptions& options,
                           CleanupPlan& out);

// Unified Make Editable planner (action classification + active descendant error check + cleanup).
Status planConvert(std::span<const SceneNode> nodes,
                   std::span<const RefEdge> refs,
                   u32 targetSlot,
                   std::span<const u32> consumedSlots,
                   std::span<const u32> soloLiveSlots,
                   const CleanupOptions& cleanupOptions,
                   bool allowPlainMeshRecognize,
                   ConvertPlan& out);

// Unified scene.connect multi-target planner (antichain roots, Morph rejection, ordered family steps).
Status planConnect(std::span<const SceneNode> nodes,
                   std::span<const u32> requestedSlots,
                   ConnectPlan& out);

// Exact Float64 mm localOrigin baking for owner local frame, pivot, and surviving direct children.
Status bakeLocalOriginFrame(const PackedFrame& ownerLocalMm,
                            const PackedFrame& ownerPivotMm,
                            const Vec3d& localOriginMm,
                            std::span<const PackedFrame> childLocalsMm,
                            LocalOriginBakeResult& out);

const char* statusCode(Status st) noexcept;
const char* statusMessage(Status st) noexcept;

} // namespace frame::editor::convert
