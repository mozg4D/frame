#pragma once

#include "core/math.hpp"
#include "core/pure_math.hpp"
#include "core/types.hpp"
#include "scene/scene_frame.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace frame::editor::transform {

// =============================================================================
// Part 1: Portable Affine Math, Coordinate Poses, Deltas, Live Batch & AutoPivot
// All coordinates are canonical Float64 millimetres and degrees.
// =============================================================================

enum class Channel : u32 { Position = 0u, Rotation = 1u, Size = 2u };

enum class Status : u32 {
    Ok                = 0u,
    Unchanged         = 1u,
    InvalidInput      = 2u,
    SingularFrame     = 3u,
    Overflow          = 4u,
    BelowMinimumScale = 5u,
    ZeroThickness     = 6u,
    PivotEditScale    = 7u,
    Cycle             = 8u,
};

inline constexpr u32 kPoseSingleRoot         = 1u << 0;
inline constexpr u32 kPoseWorldSpace         = 1u << 1;
inline constexpr u32 kPoseHasExplicitFrame   = 1u << 2;
inline constexpr u32 kPoseHasOccurrence      = 1u << 3;
inline constexpr u32 kPoseHasRefWorld        = 1u << 4;
inline constexpr u32 kPoseHasLeadOrientation = 1u << 5;
inline constexpr u32 kPoseAllowedFlags       = (1u << 6) - 1u;

inline constexpr u32 kApplyHasPosition     = 1u << 0;
inline constexpr u32 kApplyHasRotation     = 1u << 1;
inline constexpr u32 kApplyHasSize         = 1u << 2;
inline constexpr u32 kApplyEditPivot       = 1u << 3;
inline constexpr u32 kApplyStrictSize      = 1u << 4;
inline constexpr u32 kApplyAllowedFlags    = (1u << 5) - 1u;

inline constexpr u32 kStretchNone          = 0u;
inline constexpr u32 kStretchAxis          = 1u;
inline constexpr u32 kStretchUniform       = 2u;
inline constexpr u32 kStretchAxes3         = 3u;

inline constexpr u32 kDeltaHasPost         = 1u << 0; // WorldDelta::flags
inline constexpr u32 kObjDeltaHasOccurrence = 1u << 0; // ObjectDeltaHeader::flags
inline constexpr u32 kObjDeltaEditPivot     = 1u << 1;
inline constexpr u32 kObjDeltaCheckInvert   = 1u << 2;
inline constexpr u32 kObjDeltaAllowedFlags  = (1u << 3) - 1u;

inline constexpr u32 kRootTarget           = 1u << 0;
inline constexpr u32 kRootChanged          = 1u << 8;

inline constexpr u32 kLiveHasMatrix        = 1u << 0;
inline constexpr u32 kLiveHasPosition      = 1u << 1;
inline constexpr u32 kLiveHasRotation      = 1u << 2;
inline constexpr u32 kLiveHasScale         = 1u << 3;
inline constexpr u32 kLiveAllowedItemFlags = (1u << 4) - 1u;
inline constexpr u32 kLiveUpdated          = 1u << 8;

// Scale floor & display-zero (single source of truth across Desktop and PWA).
f64 minimumScaleSize(f64 restMaxAbs, f64 worldSpanMax) noexcept;
f64 clampNumericScaleTarget(f64 currentSize, f64 requestedSize, f64 minFloor) noexcept;
Status validateApplyScaleAxis(f64 currentSize, f64 requestedSize, f64 minFloor, f64& outFactor) noexcept;
f64 coordDisplayZeroTolerance(Channel channel, Vec3d positionMm, Vec3d sizeMm) noexcept;
f64 clampDisplayZeroValue(f64 value, f64 tolerance) noexcept;

// Exported wrappers for core affine primitives so both Desktop and WASM link into transform_edit.cpp.
Mat4d rigidFrame(const Mat4d& a) noexcept;
Vec3d extractEulerXYZ(const Mat4d& a) noexcept;
Mat4d fromEulerXYZ(Vec3d eulerXYZ) noexcept;
Mat4d applyStretchAbout(const Mat4d& m, Vec3d axisDir, f64 factor, Vec3d pivot) noexcept;
Mat4d applyUniformScaleAbout(const Mat4d& m, f64 factor, Vec3d pivot) noexcept;
bool tryInverseAffine(const Mat4d& a, Mat4d& result) noexcept;

struct alignas(8) CoordPoseRequest {
    PackedFrame leadWorld{};
    PackedFrame leadPivot{};
    PackedFrame explicitFrame{};
    PackedFrame occurrence{};
    PackedFrame refWorld{};
    Vec3d       boundsCenterMm{};
    u32         flags = 0u;
    u32         pad   = 0u;
};
static_assert(sizeof(CoordPoseRequest) == 512 && alignof(CoordPoseRequest) == 8);

struct alignas(8) CoordPose {
    PackedFrame selectionFrame{};
    PackedFrame referenceFrame{};
    PackedFrame basis{};
    Vec3d       positionMm{};
    Vec3d       rotationDeg{};
};
static_assert(sizeof(CoordPose) == 336 && alignof(CoordPose) == 8);

Status computeCoordPose(const CoordPoseRequest& req, CoordPose& out) noexcept;

struct alignas(8) WorldDelta {
    PackedFrame          delta{};
    PackedFrame          postDelta{};
    Vec3d                pivot{};
    std::array<Vec3d, 3> axes{};
    Vec3d                factors{1.0, 1.0, 1.0};
    u32                  stretchKind = kStretchNone;
    u32                  flags       = 0u;
};
static_assert(sizeof(WorldDelta) == 320 && alignof(WorldDelta) == 8);

struct alignas(8) ApplySpec {
    Vec3d positionMm{};
    Vec3d rotationDeg{};
    Vec3d sizeMm{};
    f64   minScaleFloorMm = 0.0;
    u32   flags           = 0u;
    u32   pad             = 0u;
};
static_assert(sizeof(ApplySpec) == 88 && alignof(ApplySpec) == 8);

struct alignas(8) TransformDeltaRequest {
    CoordPose pose{};
    Vec3d     currentSizeMm{};
    ApplySpec spec{};
    f64       value   = 0.0;
    u32       channel = 0u;
    u32       axis    = 0u;
};
static_assert(sizeof(TransformDeltaRequest) == 464 && alignof(TransformDeltaRequest) == 8);

Status buildTransformDelta(const TransformDeltaRequest& req, bool apply, WorldDelta& out) noexcept;

Status buildNumericDelta(const CoordPose& pose, Vec3d currentSizeMm, f64 minScaleFloorMm,
                         Channel channel, u32 axis, f64 value,
                         bool editPivot, bool strictSize, WorldDelta& out) noexcept;

Status buildTransformApplyDelta(const CoordPose& pose, Vec3d currentSizeMm,
                                const ApplySpec& spec, WorldDelta& out) noexcept;

Status conjugateWorldDelta(const WorldDelta& in, const Mat4d& occurrence, WorldDelta& out) noexcept;
Status applyWorldDeltaToWorld(const Mat4d& beforeWorld, const WorldDelta& effectiveDelta, Mat4d& outWorld) noexcept;

struct alignas(8) ObjectDeltaHeader {
    WorldDelta  delta{};
    PackedFrame occurrence{};
    u32         flags = 0u;
    u32         pad   = 0u;
};
static_assert(sizeof(ObjectDeltaHeader) == 424 && alignof(ObjectDeltaHeader) == 8);

struct alignas(8) ObjectDeltaRow {
    u32         txParent = kInvalidU32;
    u32         flags    = 0u;
    PackedFrame local{};
    PackedFrame pivot{};
    PackedFrame world{};
};
static_assert(sizeof(ObjectDeltaRow) == 296 && alignof(ObjectDeltaRow) == 8);

Status planObjectDelta(std::span<ObjectDeltaRow> rows, const ObjectDeltaHeader& header) noexcept;

struct alignas(8) LiveBatchNode {
    u32         txParent = kInvalidU32;
    u32         flags    = 0u;
    PackedFrame local{};
    PackedFrame world{};
};
static_assert(sizeof(LiveBatchNode) == 200 && alignof(LiveBatchNode) == 8);

struct alignas(8) LiveBatchItem {
    u32   nodeIndex = kInvalidU32;
    u32   flags     = 0u;
    f64   matrix[16]{};
    Vec3d positionMm{};
    Vec3d rotationDeg{};
    Vec3d scale{1.0, 1.0, 1.0};
};
static_assert(sizeof(LiveBatchItem) == 208 && alignof(LiveBatchItem) == 8);

Status planLiveBatch(std::span<LiveBatchNode> nodes,
                     std::span<const LiveBatchItem> items,
                     bool worldSpace) noexcept;

struct alignas(8) AutoPivotHeader {
    Vec3d       refOriginMm{};
    Vec3d       boxMinRelMm{};
    Vec3d       boxMaxRelMm{};
    Vec3d       eyeWorldMm{};
    PackedFrame occurrence{};
    Vec3d       outBestWorldMm{};
    u32         hasOccurrence = 0u;
    u32         pad           = 0u;
};
static_assert(sizeof(AutoPivotHeader) == 224 && alignof(AutoPivotHeader) == 8);

struct alignas(8) AutoPivotRow {
    PackedFrame world{};
    PackedFrame pivot{};
    u32         flags = 0u;
    u32         pad   = 0u;
};
static_assert(sizeof(AutoPivotRow) == 200 && alignof(AutoPivotRow) == 8);

Status planAutoPivot(AutoPivotHeader& header, std::span<AutoPivotRow> roots) noexcept;

// =============================================================================
// Part 2: Compact Immutable Bidirectional TransformBatch ("FTB\x01") History
// =============================================================================

inline constexpr u32 kBatchMagic = 0x01425446u; // "FTB\x01" little-endian

enum BatchChannel : u32 {
    Local      = 1u << 0,
    Pivot      = 1u << 1,
    Projection = 1u << 2,
};
inline constexpr u32 kBatchChannelMask = Local | Pivot | Projection;

enum BatchEditFlag : u32 {
    BeforePivotPresent  = 1u << 8,
    AfterPivotPresent   = 1u << 9,
    BeforeProjPresent   = 1u << 10,
    AfterProjPresent    = 1u << 11,
    BeforeLocalIdentity = 1u << 12,
    AfterLocalIdentity  = 1u << 13,
};

enum FrozenFlag : u32 {
    FrozenHasFrame = 1u << 0,
};

enum LiveFlag : u32 {
    AllowLocalDrift = 1u << 0,
};

enum class BatchPlanStatus : u32 {
    Ok           = 0u,
    InvalidInput = 1u,
    NonFinite    = 2u,
};

struct TransformRequest {
    Guid128     owner{};
    u32         mask               = 0u;
    bool        beforePivotPresent = false;
    bool        afterPivotPresent  = false;
    bool        beforeProjPresent  = false;
    bool        afterProjPresent   = false;
    SceneFrame  beforeLocal{};
    SceneFrame  afterLocal{};
    SceneFrame  beforePivot{};
    SceneFrame  afterPivot{};
    PackedFrame beforeProj{1,0,0, 0,1,0, 0,0,1, 0,0,0};
    PackedFrame afterProj{1,0,0, 0,1,0, 0,0,1, 0,0,0};
};

struct FrozenPivot {
    Guid128    owner{};
    bool       hasFrame = false;
    SceneFrame frame{};
};

struct TransformEdit {
    Guid128     owner{};
    u32         mask               = 0u;
    bool        beforePivotPresent = false;
    bool        afterPivotPresent  = false;
    bool        beforeProjPresent  = false;
    bool        afterProjPresent   = false;
    SceneFrame  beforeLocal{};
    SceneFrame  afterLocal{};
    SceneFrame  beforePivot{};
    SceneFrame  afterPivot{};
    PackedFrame beforeProj{1,0,0, 0,1,0, 0,0,1, 0,0,0};
    PackedFrame afterProj{1,0,0, 0,1,0, 0,0,1, 0,0,0};
};

struct TransformBatch {
    std::vector<TransformEdit> edits;
    std::vector<FrozenPivot>   frozenPivots;

    bool empty() const noexcept { return edits.empty(); }
    u32  summaryMask() const noexcept;
    bool touchesLocal() const noexcept { return (summaryMask() & Local) != 0u; }
    bool touchesPivot() const noexcept { return (summaryMask() & Pivot) != 0u; }
    bool touchesProjection() const noexcept { return (summaryMask() & Projection) != 0u; }
    u64  heapBytes() const noexcept;
};

struct TransformState {
    u32         liveFlags    = 0u;
    bool        pivotPresent = true;
    bool        projPresent  = false;
    SceneFrame  local{};
    SceneFrame  pivot{};
    PackedFrame proj{1,0,0, 0,1,0, 0,0,1, 0,0,0};
};

struct TransformTarget {
    Guid128     owner{};
    u32         mask         = 0u;
    bool        pivotPresent = false;
    bool        projPresent  = false;
    SceneFrame  local{};
    SceneFrame  pivot{};
    PackedFrame proj{1,0,0, 0,1,0, 0,0,1, 0,0,0};
};

BatchPlanStatus planTransformBatch(std::span<const TransformRequest> requests,
                                   std::span<const FrozenPivot> frozenPivots,
                                   TransformBatch& out);

bool validTransformEdit(const TransformEdit& edit) noexcept;
bool validFrozenPivot(const FrozenPivot& fp) noexcept;
bool resolveTransformEdit(const TransformEdit& edit, const TransformState& current,
                          bool inverse, TransformTarget& target) noexcept;

bool encodeTransformBatch(const TransformBatch& batch, std::vector<u8>& out);
bool decodeTransformBatch(std::span<const u8> bytes, TransformBatch& out);

} // namespace frame::editor::transform
