#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "editor/selection.hpp"
#include "editor/ungroup.hpp"
#include "scene/cloner.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace frame::editor::replica {

inline constexpr u32 kNone        = 0xffffffffu;
inline constexpr u32 kMaxArrayLen = 0xffffffffu;
inline constexpr u32 kMaxFaceId   = 0xfffffffeu; // Component selection stores faces+1 in u32.

inline constexpr PackedFrame kIdentityPackedFrame{1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0};

enum class NodeKind : u8 {
    Other        = 0u,
    Group        = 1u,
    Mesh         = 2u,
    Spline       = 3u,
    SplinePatch  = 4u,
    Extrude      = 5u,
    Lathe        = 6u,
    Sweep        = 7u,
    Boolean      = 8u,
    Unite        = 9u,
    Instance     = 10u,
    Symmetry     = 11u,
    Cloner       = 12u,
    Camera       = 13u,
    Target       = 14u,
    Light        = 15u,
    StockOrPlant = 16u,
};

enum NodeFlag : u32 {
    kVisible          = 1u << 0,
    kEnabled          = 1u << 1,
    kSelected         = 1u << 2,
    kHovered          = 1u << 3,
    kSoloMember       = 1u << 4,
    kConstrainedPose  = 1u << 5, // O(1): Camera or active Target-aimed owner.
    kHasMesh          = 1u << 6, // Canonical triangle mesh ready.
    kHasCurve         = 1u << 7, // Bare spline display ready (non-mesh curve).
    kHasError         = 1u << 8, // buildError / splineError / fileError active.
    kCleanEmptyCsg    = 1u << 9, // Boolean/Unite evaluated cleanly to empty (still consumes operands).
    kHasOwnMaterial   = 1u << 10,// Any own material tag (unmasked or masked) blocks source/ancestor inheritance.
    kHasUnmaskedMat   = 1u << 11,// Own unmasked material (inheritable by descendants).
    kExternalFileInst = 1u << 12,// Instance backed by external file (uses own display mesh or file root).
    kPluginKeepVis    = 1u << 13,// Plugin viewport.enabledAffectsVisibility === false.
    kHasSurfaceSource = 1u << 14,// Cloner object target resolves to a surface mesh (vs spline path).
};

struct SceneNode {
    u32         parent             = kNone; // Dense authoring slot or kNone.
    u32         sourceSlot         = kNone; // Instance object/fileRoot slot or Object Cloner target slot.
    u32         clonerSpecIdx      = kNone; // Index into cloners span (for Cloner).
    u32         symmetrySpecIdx    = kNone; // Index into symmetries span (for Symmetry).
    u32         ownMaterialId      = kNone; // kNone if unassigned.
    u32         triangleCount      = 0u;
    u32         vertexCount        = 0u;
    NodeKind    kind               = NodeKind::Other;
    u8          pad_[3]{};
    u32         flags              = 0u;
    PackedFrame localMm            = kIdentityPackedFrame; // Authored local affine (mm).
    PackedFrame worldMm            = kIdentityPackedFrame; // Evaluated world affine (mm).
    PackedFrame pivotMm            = kIdentityPackedFrame; // Local pivot (mm).
    f64         meshLocalOriginMm[3]{0.0, 0.0, 0.0};
};

struct SymmetrySpec {
    u8  axisMask     = 1u; // bit0=X, bit1=Y, bit2=Z (0 => 1 identity occurrence).
    u8  primaryAxis  = 0u; // 0=X, 1=Y, 2=Z (legacy offset axis).
    u8  keepOriginal = 1u; // 1 = keep identity copy (PWA canonical), 0 = omit identity when axisMask != 0.
    u8  pad_         = 0u;
    f64 offsetMm     = 0.0;
};

enum class ClonerSurfaceDist : u8 { Area = 0u, Vertex = 1u, Edge = 2u, Poisson = 3u };

struct ClonerSpec {
    ClonerMode        mode           = ClonerMode::Grid; // Grid(0), Linear(1), Radial(2), Surface(3).
    ClonerSurfaceDist surfaceDist    = ClonerSurfaceDist::Area;
    u8                alignToCircle  = 1u;
    u8                uniformScale   = 1u;
    u8                splineTangent  = 0u;
    u8                hasSplinePath  = 0u;
    u8                pad_[2]{};
    u32               countX         = 3u;
    u32               countY         = 3u;
    u32               countZ         = 3u;
    u32               count          = 5u; // Radial/Object/Linear effective count.
    u32               seed           = 1u;
    u32               externalCount  = 0u; // Precomputed spline-path or async surface sample count.
    f64               spacingMm[3]{100.0, 100.0, 100.0};
    f64               radiusMm       = 100.0;
    f64               startAngleDeg  = 0.0;
    f64               endAngleDeg    = 360.0;
    f64               splineStepMm   = 100.0;
    f64               splineOffsetMm = 0.0;
    f64               poissonRadiusMm = 0.0;
    f64               randomPosMm[3]{0.0, 0.0, 0.0};
    f64               randomAngleDeg[3]{0.0, 0.0, 0.0};
    f64               randomScale[3]{0.0, 0.0, 0.0};
};

// Explicit generator input consumption pair (e.g. Unite operand or spline-generator profile leaf).
struct ConsumedEdge {
    u32 generatorSlot  = kNone;
    u32 childSlot      = kNone; // Direct child (or Unite descendant).
    u32 leafSourceSlot = kNone; // Canonical profile spline slot (or kNone to match any leaf under childSlot).
};

enum class EvalStatus : u32 {
    Ok                 = 0u,
    Disabled           = 1u,
    MissingSource      = 2u, // Non-recoverable: missing/self/descendant Instance or Object Cloner target.
    DependencyCycle    = 3u, // Non-recoverable: cycle in generator/instance graph.
    NonFiniteTransform = 4u, // Non-recoverable: NaN/Inf or singular pivot/relative inverse.
    CapacityOverflow   = 5u, // Recoverable: >0xffffffff placements, >0xfffffffe faces, non-finite span, or OOM.
    SurfaceNotReady    = 6u, // Pending async surface sampler or degenerate target surface.
};

struct OwnerOutcome {
    u32        ownerSlot   = kNone;
    EvalStatus status      = EvalStatus::Ok;
    u32        firstRun    = 0u;
    u32        runCount    = 0u;
    u32        totalCopies = 0u;
    u32        errorCode   = 0u;
    bool       recoverable = false;
};

enum OccurrenceFlag : u32 {
    kOccCurve            = 1u << 0,
    kOccVisible          = 1u << 1,
    kOccOwnerConsumed    = 1u << 2,
    kOccFromSymmetry     = 1u << 3,
    kOccOverrideMatMasks = 1u << 4,
    kOccMirrored         = 1u << 5,
};

struct ReplicaRun {
    u32         ownerSlot           = kNone;
    u32         directSourceSlot    = kNone;
    u32         canonicalSourceSlot = kNone;
    u32         symmetrySourceSlot  = kNone; // Authored source leaf through nested Symmetry (stops at Instance/Cloner).
    u32         materialId          = kNone; // Resolved via own -> source -> nearest unmasked ancestor.
    u32         flags               = 0u;    // OccurrenceFlag bits.
    u32         firstPlacement      = 0u;    // Cloner family `first` (0 for Instance/Symmetry).
    u32         stride              = 1u;    // Cloner active family count (1 for Instance/Symmetry).
    u32         copyCount           = 1u;    // Number of emitted occurrences in this contiguous run.
    u32         symmetryMirrorStart = 0u;    // Starting mirror index (0 or 1 when !keepOriginal).
    PackedFrame sourceRelativeMm    = kIdentityPackedFrame; // Relative frame of leaf inside owner pre-placement.
    PackedFrame symSourceToOccMm    = kIdentityPackedFrame; // Composed world-space reflection prefix (for nested Symmetry).
};

struct EvaluatedOccurrence {
    u32         ownerSlot           = kNone;
    u32         canonicalSourceSlot = kNone;
    u32         symmetrySourceSlot  = kNone;
    u32         materialId          = kNone;
    u32         placementIndex      = 0u;
    u32         flags               = 0u;
    PackedFrame localToOwnerMm      = kIdentityPackedFrame;
    PackedFrame worldMm             = kIdentityPackedFrame;
    PackedFrame symSourceToOccMm    = kIdentityPackedFrame;
};

struct LayoutBudget {
    u64 baseMeshes = 0u;
    u64 baseCurves = 0u;
    u64 baseFaces  = 0u;
    u64 maxBytes   = 0u; // 0 = enforce 32-bit array & face-ID caps only.
};

struct EvalPlan {
    std::vector<u8>           nodeVisibility; // Compact per-node visibility bits (VisibilityRow flags & 0xff + high bits in visibilityRows).
    std::vector<u32>          visibilityFlags;// Full VisibilityRow::flags per node.
    std::vector<u8>           sourceConsumed; // Per-node consumed mask (bit0=mesh, bit1=curve).
    std::vector<OwnerOutcome> outcomes;
    std::vector<ReplicaRun>   runs;
    u64                       totalMeshes = 0u;
    u64                       totalCurves = 0u;
    u64                       totalFaces  = 0u;
};

struct DirtyNode {
    u32      parent     = kNone;
    u32      sourceSlot = kNone;
    u32      flags      = 0u;
    NodeKind kind       = NodeKind::Other;
    u8       pad[3]{};
};

struct DirtyClosureRequest {
    std::span<const u32> changedTransformSlots;
    std::span<const u32> changedVisibilitySlots;
    std::span<const u32> changedGeometrySlots;
    std::span<const u32> changedParamSlots;
};

struct PickResolution {
    u32         selectedSlot         = kNone;
    bool        isSymmetryOccurrence = false;
    PackedFrame sourceToOccMm        = kIdentityPackedFrame;
};

struct CofactorMeasure {
    f64  cols9[9]{};
    f64  invariants6[6]{}; // 3 normalized column lengths + 3 pairwise cosines (zeroed below 1e-14).
    bool valid = false;
};

struct DiagCopyInput {
    u32         ownerSlot      = kNone;
    u32         sourceSlot     = kNone;
    u32         vertexCount    = 0u;
    u32         triangleCount  = 0u;
    u32         flags          = 0u; // kOccCurve | kOccVisible
    PackedFrame worldMm        = kIdentityPackedFrame;
    bool        inOwnerScope   = true;
    bool        isDirectCopy   = true;
};

struct DiagCopyRow {
    u32         sourceSlot    = kNone;
    u32         vertexCount   = 0u;
    u32         triangleCount = 0u;
    bool        curve         = false;
    bool        visible       = false;
    PackedFrame matrixMm      = kIdentityPackedFrame; // inv(ownerWorldMm) * worldMm
    PackedFrame worldMm       = kIdentityPackedFrame;
};

struct ReplicaDiagReport {
    u64                      count       = 0u;
    u64                      visible     = 0u;
    u64                      triangles   = 0u;
    u64                      occurrences = 0u;
    u64                      mirrored    = 0u;
    std::vector<DiagCopyRow> copies;
};

// =============================================================================
// Portable C++23 Operations
// =============================================================================

// 1. Balanced LCA-cancelling relative frame in Float64 mm.
bool objectRelativeFrame(std::span<const SceneNode> nodes,
                         u32 sourceSlot,
                         u32 targetSlot,
                         Mat4d& outRelMm);

// 2. Multi-hop Instance spline occurrence frame (cancels each source pivot once).
bool splineOccurrenceFrame(std::span<const SceneNode> nodes,
                           u32 sourceSlot,
                           u32 targetSlot,
                           std::span<const u32> instanceSlots,
                           Mat4d& outRelMm);

// 3. Canonical Symmetry mirror list matching PWA flatMap order.
//    X+Y => [I, My, Mx, My*Mx]; X+Y+Z => [I, Mz, My, Mz*My, Mx, Mz*Mx, My*Mx, Mz*My*Mx].
u32 buildSymmetryMirrors(const SymmetrySpec& spec, Mat4d outMirrors[8]) noexcept;

// 4. Overflow-safe surface cofactor area measure & 6 scale/angle invariants for cache keys.
CofactorMeasure computeSurfaceCofactorMeasure(const Mat4d& worldMm) noexcept;

// 5. Cloner placement count & finiteness preflight + 32-bit array/face-ID layout guard.
EvalStatus checkClonerCapacity(const ClonerSpec& spec, u32& outCount, u32& outErrorCode) noexcept;
bool checkReplicaLayout(u64 baseMeshes, u64 baseCurves, u64 baseFaces,
                        u64 addMeshes, u64 addCurves, u64 addFaces,
                        u64 maxBytes,
                        u64& outMeshes, u64& outCurves, u64& outFaces,
                        u32& outErrorCode) noexcept;

// 6. Unified generator consumption & VisibilityRow projection.
bool resolveGeneratorConsumption(std::span<const SceneNode> nodes,
                                 std::span<const ConsumedEdge> explicitConsumed,
                                 std::span<const u8> replicaOwnerHasOutput,
                                 bool soloActive,
                                 std::span<u8> outConsumedMask,
                                 std::span<editor::VisibilityRow> outVisibility);

// 7. Linear O(N + E) dirty-replica transitive closure (replaces O(N*R) JS loop & full Desktop rebuild).
bool computeDirtyReplicaClosure(std::span<const DirtyNode> nodes,
                                const DirtyClosureRequest& req,
                                std::vector<u32>& outDirtyReplicaOwners);
bool computeDirtyReplicaClosure(std::span<const SceneNode> nodes,
                                const DirtyClosureRequest& req,
                                std::vector<u32>& outDirtyReplicaOwners);

// 8. Full or scoped replica graph evaluation -> compact source-contiguous ReplicaRuns.
bool evaluateReplicaGraph(std::span<const SceneNode> nodes,
                          std::span<const SymmetrySpec> symmetries,
                          std::span<const ClonerSpec> cloners,
                          std::span<const ConsumedEdge> explicitConsumed,
                          std::span<const u32> requestedOwners,
                          const LayoutBudget& budget,
                          bool soloActive,
                          EvalPlan& outPlan);

// 9. Bounded-slice materialization of a ReplicaRun into Float64 mm matrices (+ optional GPU ObjectFrame packing).
bool materializeRunSlice(const ReplicaRun& run,
                         std::span<const SceneNode> nodes,
                         std::span<const SymmetrySpec> symmetries,
                         std::span<const ClonerSpec> cloners,
                         const ClonerPathPlan* splinePath,
                         const f64* surfaceSamples6,
                         const Mat4d* surfaceTargetWorldMm,
                         u32 sliceOffset,
                         u32 sliceCount,
                         std::span<EvaluatedOccurrence> outOccs);

// Pack one 128-byte WebGPU ObjectFrame (32 x u32/f32) matching writePoseUniform:
// Float64 origin subtraction, balanced invTranspose * sign, packed iso color, posed/generated/highlight flags.
bool packWebGpuObjectFrame(const Mat4d& worldMm,
                           const f64 originMm[3],
                           u32 isoColorRgba8,
                           bool splineGenerated,
                           bool splineHighlightActive,
                           u32 faceBasePlusOne,
                           u32 outWords32[32],
                           Mat4d* outInverseMm = nullptr) noexcept;

// 10. Nested Symmetry pick-through resolution & balanced conjugation.
// When `sourceMeshWorldMm` is supplied (PWA `meshWorldMatrix(source)`), conjugates
// `occ.worldMm * inv(*sourceMeshWorldMm)` via balanced tryInverseAffine; otherwise
// uses the composed `occ.symSourceToOccMm` reflection map directly.
bool resolvePickOccurrence(const EvaluatedOccurrence& occ,
                           std::span<const SceneNode> nodes,
                           PickResolution& out,
                           const Mat4d* sourceMeshWorldMm = nullptr) noexcept;

// 11. Shared diagnostics.replicas projection & balanced relative matrix slicing.
bool sliceReplicaDiagnostics(const Mat4d& ownerWorldMm,
                             std::span<const DiagCopyInput> inputs,
                             i64 offset,
                             i64 limit,
                             ReplicaDiagReport& out,
                             std::string* outError = nullptr);

// 12. Stable error strings shared across Desktop and WASM/PWA.
const char* evalErrorMessage(EvalStatus status, u32 errorCode) noexcept;

} // namespace frame::editor::replica
