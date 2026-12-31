#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "editor/selection.hpp"
#include "editor/ungroup.hpp"
#include "scene/cloner.hpp"

#include <array>
#include <cmath>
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

inline constexpr u32 kConstrainedPose = 1u << 5;
inline constexpr u32 kDeferredWorld   = 1u << 6;

// A relative-frame query borrows these fixed rows directly from the host.
struct SceneNode {
    u32         parent             = kNone;
    u32         sourceSlot         = kNone;
    u32         flags              = 0u;
    NodeKind    kind               = NodeKind::Other;
    u8          pad_[3]{};
    PackedFrame localMm            = kIdentityPackedFrame; // Authored local affine (mm).
    PackedFrame worldMm            = kIdentityPackedFrame; // Evaluated world affine (mm).
    PackedFrame pivotMm            = kIdentityPackedFrame; // Local pivot (mm).
};

struct SymmetrySpec {
    u8  axisMask     = 1u; // bit0=X, bit1=Y, bit2=Z (0 => 1 identity occurrence).
    u8  primaryAxis  = 0u; // 0=X, 1=Y, 2=Z (legacy offset axis).
    u8  keepOriginal = 1u; // 1 = keep identity copy (PWA canonical), 0 = omit identity when axisMask != 0.
    u8  pad_         = 0u;
    f64 offsetMm     = 0.0;
};

struct ClonerSpec {
    ClonerMode mode = ClonerMode::Grid;
    u32 countX = 1u, countY = 1u, countZ = 1u, count = 1u;
    f64 spacingMm[3]{};
    f64 radiusMm = 0.0, startAngleDeg = 0.0, endAngleDeg = 0.0;
};

struct ReplicaLayout {
    u64 meshes = 0u, curves = 0u, faces = 0u;
};

enum class EvalStatus : u32 { Ok, CapacityOverflow };
enum OccurrenceFlag : u32 { kOccCurve = 1u, kOccVisible = 2u };

struct DirtyNode {
    u32      parent     = kNone;
    u32      sourceSlot = kNone;
    NodeKind kind       = NodeKind::Other;
    u8       pad[3]{};
};

struct DirtyClosureRequest {
    std::span<const u32> changedTransformSlots;
    std::span<const u32> changedVisibilitySlots;
    // Optional visibility output per authoring slot: subtree (1), strict ancestor (2), dirty replica (4).
    std::span<u8> visibilityScope{};
};

struct PickResolution {
    u32         selectedSlot         = kNone;
    bool        isSymmetryOccurrence = false;
    Mat4d       sourceToOccurrence   = Mat4d::identity();
};

struct CofactorMeasure {
    f64  cols9[9]{};
    f64  invariants6[6]{}; // 3 normalized column lengths + 3 pairwise cosines (zeroed below 1e-14).
    bool valid = false;
};

struct DiagCopyRow {
    Guid128     source{};
    u32         vertexCount   = 0u;
    u32         triangleCount = 0u;
    bool        curve         = false;
    bool        visible       = false;
    PackedFrame matrixMm      = kIdentityPackedFrame; // inv(ownerWorldMm) * worldMm
    PackedFrame worldMm       = kIdentityPackedFrame;
};

// Count all occurrences even when a client requests only a page of copies.
// Both adapters feed live rows directly, preserving authored relative frames.
struct ReplicaDiagReport {
    u64                      offset = 0, requested = 0;
    bool                     complete = false;
    void append(bool direct, u32 flags, Guid128 source, u32 vertices, u32 faces,
                const Mat4d& worldMm, const Mat4d& frame, bool ownerInverse);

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

inline bool isFiniteMat4(const Mat4d& m) noexcept {
    for (double v : m.m) if (!std::isfinite(v)) return false;
    return true;
}

// Both SceneStore and borrowed WASM rows supply the same three reads. Aligning
// depths finds the LCA in linear time and constant space, without ever composing
// a shared ancestor (which can be constrained or far outside the local scene).
template<class Parent, class Local, class Worlds>
bool solveRelativeFrame(u32 count, u32 source, u32 target, Mat4d& out,
                        Parent parent, Local local, Worlds worlds) {
    if (source == target) {
        if (source != kNone && source >= count) return false;
        out = Mat4d::identity();
        return true;
    }
    const auto depth = [&](u32 slot, u32& d) {
        while (slot != kNone) {
            if (slot >= count || d == count) return false; // Invalid index or a cycle.
            ++d;
            slot = parent(slot);
        }
        return true;
    };
    u32 a = source, b = target, da = 0, db = 0;
    if (!depth(a, da) || !depth(b, db)) return false;
    Mat4d from = Mat4d::identity(), to = Mat4d::identity();
    bool needWorld = false;
    const auto climb = [&](u32& slot, Mat4d& transform) {
        if (!needWorld) {
            const Mat4d step = local(slot, needWorld);
            if (!needWorld) transform = Mat4d::mulAffine(step, transform);
        }
        slot = parent(slot);
    };
    while (da > db) { climb(a, from); --da; }
    while (db > da) { climb(b, to); --db; }
    while (a != b) { climb(a, from); climb(b, to); }

    if (needWorld && !worlds(from, to)) return false;
    if (!isFiniteMat4(from) || !isFiniteMat4(to)) return false;
    if (target == kNone || (!needWorld && target == a)) {
        out = from;
        return true;
    }
    Mat4d inverse;
    if (!Mat4d::tryInverseAffine(to, inverse)) return false;
    out = Mat4d::mulAffine(inverse, from);
    return isFiniteMat4(out);
}

// An Instance cuts the ordinary parent path. Resolve each intervening segment
// and remove its referenced source pivot exactly once, in nesting order.
template<class Relative, class Link>
bool solveInstanceFrames(u32 source, u32 target, std::span<const u32> path, Mat4d& out,
                         Relative relative, Link link) {
    if (path.empty()) return relative(source, target, out);
    Mat4d acc{}, inversePivot{};
    bool first = true, ready = true;
    const auto append = [&](u32 endpoint) {
        Mat4d step;
        if (!relative(endpoint, target, step)) {
            ready = false; // Continue collecting all deferred worlds in this path.
            return true;
        }
        if (!ready) return true;
        acc = first ? step : Mat4d::mulAffine(acc, Mat4d::mulAffine(inversePivot, step));
        first = false;
        return isFiniteMat4(acc);
    };
    for (size_t i = 0; i < path.size(); ++i) {
        u32 reference = kNone;
        Mat4d pivot;
        if (!link(i, reference, pivot)) return false;
        if (reference == kNone) continue; // Ordinary node in a native profile path.
        if (!append(path[i]) || !Mat4d::tryInverseAffine(pivot, inversePivot)) return false;
        target = reference;
    }
    if (!append(source) || !ready) return false;
    out = acc;
    return true;
}

bool objectRelativeFrame(std::span<const SceneNode> nodes, u32 source, u32 target, Mat4d& out,
                         std::span<u8> requestedWorlds = {});
bool splineOccurrenceFrame(std::span<const SceneNode> nodes, u32 source, u32 target,
                           std::span<const u32> instances, Mat4d& out,
                           std::span<u8> requestedWorlds = {});

// Canonical Symmetry mirror list matching PWA flatMap order.
//    X+Y => [I, My, Mx, My*Mx]; X+Y+Z => [I, Mz, My, Mz*My, Mx, Mz*Mx, My*Mx, Mz*My*Mx].
u32 buildSymmetryMirrors(const SymmetrySpec& spec, Mat4d outMirrors[8]) noexcept;

// Overflow-safe surface cofactor area measure & 6 scale/angle invariants for cache keys.
CofactorMeasure computeSurfaceCofactorMeasure(const Mat4d& worldMm) noexcept;

// Cloner placement count & finiteness preflight + 32-bit array/face-ID layout guard.
EvalStatus checkClonerCapacity(const ClonerSpec& spec, u32& outCount, u32& outErrorCode) noexcept;
bool checkReplicaLayout(ReplicaLayout& layout, const ReplicaLayout& addition, u32& error) noexcept;
// A family is one direct input. Its leaves use the same first index and stride.
bool planReplicaFamily(ReplicaLayout& layout, const ReplicaLayout& family,
                       u32 count, u32 first, u32 stride, u32& error) noexcept;

// Linear O(N + E) dirty-replica transitive closure (replaces O(N*R) JS loop & full Desktop rebuild).
bool computeDirtyReplicaClosure(std::span<const DirtyNode> nodes,
                                const DirtyClosureRequest& req,
                                std::vector<u32>& outDirtyReplicaOwners);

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

// The native host already retains the reflection. The GPU host supplies the
// occurrence and source frames in the same units to derive it here.
bool resolvePickOccurrence(u32 owner, u32 symmetrySource, const Mat4d& occurrenceOrReflection,
                           const Mat4d* sourceWorld, PickResolution& out) noexcept;

// Stable error strings shared across Desktop and WASM/PWA.
const char* evalErrorMessage(EvalStatus status, u32 errorCode) noexcept;

} // namespace frame::editor::replica
