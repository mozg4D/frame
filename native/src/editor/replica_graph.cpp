#include "editor/replica_graph.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace frame::editor::replica {

namespace {

constexpr u32 kErrNone                   = 0u;
constexpr u32 kErrInstanceMissingSource  = 1u;
constexpr u32 kErrClonerMissingSource    = 2u;
constexpr u32 kErrDependencyCycle        = 3u;
constexpr u32 kErrNonFiniteTransform     = 4u;
constexpr u32 kErrArrayLengthCap         = 5u;
constexpr u32 kErrFaceIdCap              = 6u;
constexpr u32 kErrMemoryCap              = 7u;
constexpr u32 kErrRadialCoordNonFinite   = 8u;
constexpr u32 kErrMatrixCoordNonFinite   = 9u;
constexpr u32 kErrSplineStepInvalid      = 10u;
constexpr u32 kErrSurfaceMissing         = 11u;
constexpr u32 kErrInvalidSpec            = 12u;

inline bool isReplicaKind(NodeKind k) noexcept {
    return k == NodeKind::Instance || k == NodeKind::Symmetry || k == NodeKind::Cloner;
}

inline bool isSplineGenKind(NodeKind k) noexcept {
    return k == NodeKind::SplinePatch || k == NodeKind::Extrude ||
           k == NodeKind::Lathe || k == NodeKind::Sweep;
}

inline bool isPolygonGenKind(NodeKind k) noexcept {
    return k == NodeKind::Boolean || k == NodeKind::Unite;
}

inline bool isFiniteMat4(const Mat4d& m) noexcept {
    for (double v : m.m) {
        if (!std::isfinite(v)) return false;
    }
    return true;
}

inline Mat4d unpackNodeFrame(const PackedFrame& pf) noexcept {
    return Mat4d::unpackAffine(pf.data());
}

inline Mat4d placedLocalMatrix(const SceneNode& n) noexcept {
    Mat4d m = Mat4d::identity();
    m.m[12] = n.meshLocalOriginMm[0];
    m.m[13] = n.meshLocalOriginMm[1];
    m.m[14] = n.meshLocalOriginMm[2];
    return m;
}

inline bool hasNonZeroOrigin(const f64 o[3]) noexcept {
    return o[0] != 0.0 || o[1] != 0.0 || o[2] != 0.0;
}

inline u32 transformParentOfSlot(std::span<const SceneNode> nodes, u32 slot) noexcept {
    if (slot >= nodes.size()) return kNone;
    const u32 ps = nodes[slot].parent;
    if (ps >= nodes.size() || nodes[ps].kind == NodeKind::Cloner) return kNone;
    return ps;
}

inline Mat4d makeMirrorAxisMatrix(u8 axis, f64 offsetMm) noexcept {
    Mat4d m = Mat4d::identity();
    if (axis < 3u) {
        m.m[axis * 5u] = -1.0;
        m.m[12u + axis] = 2.0 * offsetMm;
    }
    return m;
}

// Build CSR child adjacency once in O(N) preserving dense authoring order.
struct ChildAdjacency {
    std::vector<u32> offsets;
    std::vector<u32> children;

    void build(std::span<const SceneNode> nodes) {
        const u32 n = static_cast<u32>(nodes.size());
        offsets.assign(static_cast<size_t>(n) + 1u, 0u);
        for (u32 i = 0u; i < n; ++i) {
            if (nodes[i].parent < n) ++offsets[nodes[i].parent + 1u];
        }
        for (u32 i = 0u; i < n; ++i) offsets[i + 1u] += offsets[i];
        children.resize(offsets.back());
        std::vector<u32> cursor = offsets;
        for (u32 i = 0u; i < n; ++i) {
            const u32 p = nodes[i].parent;
            if (p < n) children[cursor[p]++] = i;
        }
    }

    std::span<const u32> of(u32 parent) const noexcept {
        if (parent + 1u >= offsets.size()) return {};
        return std::span<const u32>(children).subspan(offsets[parent], offsets[parent + 1u] - offsets[parent]);
    }
};

bool isDescendantOf(const ChildAdjacency& adj, u32 nodeCount, u32 ancestor, u32 candidate) {
    if (ancestor >= nodeCount || candidate >= nodeCount) return false;
    if (ancestor == candidate) return true;
    std::vector<u8> visited(nodeCount, 0u);
    std::vector<u32> stack;
    stack.push_back(ancestor);
    visited[ancestor] = 1u;
    while (!stack.empty()) {
        const u32 cur = stack.back();
        stack.pop_back();
        for (u32 c : adj.of(cur)) {
            if (c == candidate) return true;
            if (c < nodeCount && !visited[c]) {
                visited[c] = 1u;
                stack.push_back(c);
            }
        }
    }
    return false;
}

ClonerParams toClonerParamsMm(const ClonerSpec& s) noexcept {
    ClonerParams p{};
    p.mode                = s.mode;
    p.countX              = std::max(s.countX, 1u);
    p.countY              = std::max(s.countY, 1u);
    p.countZ              = std::max(s.countZ, 1u);
    p.radialOrObjectCount = std::max(s.count, 1u);
    p.spacing             = {s.spacingMm[0], s.spacingMm[1], s.spacingMm[2]};
    p.radius              = s.radiusMm;
    p.startAngleDeg       = s.startAngleDeg;
    p.endAngleDeg         = s.endAngleDeg;
    p.alignToCircle       = s.alignToCircle != 0u;
    p.surfaceDistribution = static_cast<u8>(s.surfaceDist);
    p.poissonRadius       = s.poissonRadiusMm;
    p.randomPos           = {s.randomPosMm[0], s.randomPosMm[1], s.randomPosMm[2]};
    p.randomAngleDeg      = {s.randomAngleDeg[0], s.randomAngleDeg[1], s.randomAngleDeg[2]};
    p.randomScale         = {s.randomScale[0], s.randomScale[1], s.randomScale[2]};
    p.uniformScale        = s.uniformScale != 0u;
    p.seed                = s.seed;
    p.splineStep          = s.splineStepMm;
    p.splineOffset        = s.splineOffsetMm;
    p.splineAlignTangent  = s.splineTangent != 0u;
    return p;
}

u32 findInheritedUnmaskedMaterial(std::span<const SceneNode> nodes, u32 startParent) noexcept {
    u32 cur = startParent;
    u32 guard = 0u;
    const u32 limit = static_cast<u32>(nodes.size()) + 1u;
    while (cur < nodes.size() && guard++ < limit) {
        const auto& n = nodes[cur];
        if ((n.flags & kHasUnmaskedMat) != 0u && n.ownMaterialId != kNone) {
            return n.ownMaterialId;
        }
        cur = n.parent;
    }
    return kNone;
}

} // namespace

bool objectRelativeFrame(std::span<const SceneNode> nodes,
                         u32 sourceSlot,
                         u32 targetSlot,
                         Mat4d& outRelMm) {
    if (sourceSlot == targetSlot) {
        outRelMm = Mat4d::identity();
        return true;
    }
    const u32 n = static_cast<u32>(nodes.size());
    if ((sourceSlot != kNone && sourceSlot >= n) || (targetSlot != kNone && targetSlot >= n)) {
        return false;
    }
    const auto worldFallback = [&]() noexcept -> bool {
        const Mat4d srcW = (sourceSlot < n) ? unpackNodeFrame(nodes[sourceSlot].worldMm) : Mat4d::identity();
        const Mat4d tgtW = (targetSlot < n) ? unpackNodeFrame(nodes[targetSlot].worldMm) : Mat4d::identity();
        if (!isFiniteMat4(srcW) || !isFiniteMat4(tgtW)) return false;
        if (targetSlot == kNone) {
            outRelMm = srcW;
            return true;
        }
        Mat4d invTgt{};
        if (!Mat4d::tryInverseAffine(tgtW, invTgt)) return false;
        outRelMm = Mat4d::mulAffine(invTgt, srcW);
        return isFiniteMat4(outRelMm);
    };

    // Fast path: walk up from sourceSlot toward targetSlot or root using a 64-entry stack
    // buffer with heap vector fallback only for chains > 64 deep.
    struct Step {
        u32   slot;
        Mat4d matrix;
        bool  constrained;
    };
    constexpr size_t kStackCap = 64u;
    Step stackSteps[kStackCap];
    size_t stackCount = 0u;
    std::vector<Step> heapSteps;

    auto pushStep = [&](const Step& st) {
        if (heapSteps.empty() && stackCount < kStackCap) {
            stackSteps[stackCount++] = st;
        } else {
            if (heapSteps.empty()) {
                heapSteps.reserve(kStackCap * 2u);
                heapSteps.insert(heapSteps.end(), stackSteps, stackSteps + stackCount);
            }
            heapSteps.push_back(st);
        }
    };
    auto findStep = [&](u32 slot) noexcept -> const Step* {
        if (heapSteps.empty()) {
            for (size_t i = 0u; i < stackCount; ++i) {
                if (stackSteps[i].slot == slot) return &stackSteps[i];
            }
            return nullptr;
        }
        for (const auto& st : heapSteps) {
            if (st.slot == slot) return &st;
        }
        return nullptr;
    };

    u32 cur = sourceSlot;
    Mat4d mat = Mat4d::identity();
    bool constrained = false;
    u32 guard = 0u;
    const u32 maxSteps = n + 2u;
    while (cur < n && guard++ < maxSteps) {
        if (findStep(cur) != nullptr) return false; // Parent cycle.
        pushStep(Step{cur, mat, constrained});
        constrained = constrained || ((nodes[cur].flags & kConstrainedPose) != 0u) ||
                      (nodes[cur].kind == NodeKind::Camera);
        const Mat4d loc = unpackNodeFrame(nodes[cur].localMm);
        if (!isFiniteMat4(loc)) return false;
        mat = Mat4d::mulAffine(loc, mat);
        cur = transformParentOfSlot(nodes, cur);
        if (cur == targetSlot && !constrained) {
            if (!isFiniteMat4(mat)) return false;
            outRelMm = mat;
            return true;
        }
    }
    if (cur < n) return false; // Cycle exceeded guard.
    pushStep(Step{kNone, mat, constrained});

    // Walk up from targetSlot until intersecting fromSteps (the LCA or kNone).
    cur = targetSlot;
    Mat4d tgtMat = Mat4d::identity();
    bool tgtConstrained = false;
    guard = 0u;
    u32 seenStack[kStackCap];
    size_t seenStackCount = 0u;
    std::vector<u32> seenHeap;
    auto hasSeenTarget = [&](u32 s) noexcept -> bool {
        if (seenHeap.empty()) {
            for (size_t i = 0u; i < seenStackCount; ++i) if (seenStack[i] == s) return true;
            return false;
        }
        return std::find(seenHeap.begin(), seenHeap.end(), s) != seenHeap.end();
    };
    auto pushSeenTarget = [&](u32 s) {
        if (seenHeap.empty() && seenStackCount < kStackCap) {
            seenStack[seenStackCount++] = s;
        } else {
            if (seenHeap.empty()) {
                seenHeap.reserve(kStackCap * 2u);
                seenHeap.insert(seenHeap.end(), seenStack, seenStack + seenStackCount);
            }
            seenHeap.push_back(s);
        }
    };
    const Step* common = findStep(cur);
    while (common == nullptr && cur < n && guard++ < maxSteps) {
        if (hasSeenTarget(cur)) return false;
        pushSeenTarget(cur);
        tgtConstrained = tgtConstrained || ((nodes[cur].flags & kConstrainedPose) != 0u) ||
                         (nodes[cur].kind == NodeKind::Camera);
        const Mat4d loc = unpackNodeFrame(nodes[cur].localMm);
        if (!isFiniteMat4(loc)) return false;
        tgtMat = Mat4d::mulAffine(loc, tgtMat);
        cur = transformParentOfSlot(nodes, cur);
        common = findStep(cur);
    }
    if (common == nullptr) return false;
    if (tgtConstrained || common->constrained) {
        return worldFallback();
    }
    if (cur == targetSlot) {
        if (!isFiniteMat4(common->matrix)) return false;
        outRelMm = common->matrix;
        return true;
    }
    Mat4d invTgt{};
    if (!Mat4d::tryInverseAffine(tgtMat, invTgt)) return false;
    outRelMm = Mat4d::mulAffine(invTgt, common->matrix);
    return isFiniteMat4(outRelMm);
}

bool splineOccurrenceFrame(std::span<const SceneNode> nodes,
                           u32 sourceSlot,
                           u32 targetSlot,
                           std::span<const u32> instanceSlots,
                           Mat4d& outRelMm) {
    if (instanceSlots.empty()) {
        return objectRelativeFrame(nodes, sourceSlot, targetSlot, outRelMm);
    }
    const u32 n = static_cast<u32>(nodes.size());
    if (instanceSlots[0] >= n) return false;
    Mat4d acc{};
    if (!objectRelativeFrame(nodes, instanceSlots[0], targetSlot, acc)) return false;
    for (size_t i = 0u; i < instanceSlots.size(); ++i) {
        const u32 instSlot = instanceSlots[i];
        if (instSlot >= n) return false;
        const u32 refSlot = nodes[instSlot].sourceSlot;
        if (refSlot >= n) return false;
        const u32 nextSlot = (i + 1u < instanceSlots.size()) ? instanceSlots[i + 1u] : sourceSlot;
        Mat4d invPivot{};
        if (!Mat4d::tryInverseAffine(unpackNodeFrame(nodes[refSlot].pivotMm), invPivot)) return false;
        Mat4d stepRel{};
        if (!objectRelativeFrame(nodes, nextSlot, refSlot, stepRel)) return false;
        acc = Mat4d::mulAffine(acc, Mat4d::mulAffine(invPivot, stepRel));
        if (!isFiniteMat4(acc)) return false;
    }
    outRelMm = acc;
    return true;
}

u32 buildSymmetryMirrors(const SymmetrySpec& spec, Mat4d outMirrors[8]) noexcept {
    if (!outMirrors) return 0u;
    Mat4d cur[8];
    Mat4d next[8];
    u32 count = 1u;
    cur[0] = Mat4d::identity();
    // Exact PWA flatMap expansion order:
    //   X: [I, Mx]
    //   X+Y: [I, My, Mx, My*Mx]
    //   X+Y+Z: [I, Mz, My, Mz*My, Mx, Mz*Mx, My*Mx, Mz*My*Mx]
    for (u8 a = 0u; a < 3u; ++a) {
        if ((spec.axisMask & (1u << a)) == 0u) continue;
        const f64 off = (a == spec.primaryAxis) ? spec.offsetMm : 0.0;
        const Mat4d q = makeMirrorAxisMatrix(a, off);
        u32 outN = 0u;
        for (u32 i = 0u; i < count; ++i) {
            next[outN++] = cur[i];
            next[outN++] = Mat4d::mulAffine(q, cur[i]);
        }
        for (u32 i = 0u; i < outN; ++i) cur[i] = next[i];
        count = outN;
    }
    const u32 start = (spec.keepOriginal == 0u && count > 1u) ? 1u : 0u;
    u32 written = 0u;
    for (u32 i = start; i < count; ++i) {
        outMirrors[written++] = cur[i];
    }
    return written;
}

CofactorMeasure computeSurfaceCofactorMeasure(const Mat4d& worldMm) noexcept {
    CofactorMeasure res{};
    if (!buildSurfaceCofactorMeasure(worldMm, res.cols9)) {
        return res;
    }
    const Vec3d c0{res.cols9[0], res.cols9[1], res.cols9[2]};
    const Vec3d c1{res.cols9[3], res.cols9[4], res.cols9[5]};
    const Vec3d c2{res.cols9[6], res.cols9[7], res.cols9[8]};
    const f64 lens[3]{length(c0), length(c1), length(c2)};
    const Vec3d unit[3]{
        lens[0] > 0.0 ? c0 * (1.0 / lens[0]) : Vec3d{0.0, 0.0, 0.0},
        lens[1] > 0.0 ? c1 * (1.0 / lens[1]) : Vec3d{0.0, 0.0, 0.0},
        lens[2] > 0.0 ? c2 * (1.0 / lens[2]) : Vec3d{0.0, 0.0, 0.0},
    };
    res.invariants6[0] = lens[0];
    res.invariants6[1] = lens[1];
    res.invariants6[2] = lens[2];
    for (int i = 0; i < 3; ++i) {
        const f64 d = dot(unit[i], unit[(i + 1) % 3]);
        res.invariants6[3 + i] = (std::abs(d) < 1e-14) ? 0.0 : d;
    }
    res.valid = true;
    return res;
}

EvalStatus checkClonerCapacity(const ClonerSpec& spec, u32& outCount, u32& outErrorCode) noexcept {
    outCount = 0u;
    outErrorCode = kErrNone;
    if (spec.mode == ClonerMode::Grid) {
        const u32 cx = std::max(spec.countX, 1u);
        const u32 cy = std::max(spec.countY, 1u);
        const u32 cz = std::max(spec.countZ, 1u);
        const u64 xy = u64(cx) * u64(cy);
        if (xy > kMaxArrayLen || xy > (u64(kMaxArrayLen) / u64(cz))) {
            outErrorCode = kErrArrayLengthCap;
            return EvalStatus::CapacityOverflow;
        }
        const u32 total = static_cast<u32>(xy * u64(cz));
        const u32 dims[3]{cx, cy, cz};
        for (int a = 0; a < 3; ++a) {
            const f64 span = spec.spacingMm[a] * (static_cast<f64>(dims[a] - 1u) * 0.5);
            if (!std::isfinite(spec.spacingMm[a]) || !std::isfinite(span)) {
                outErrorCode = kErrMatrixCoordNonFinite;
                return EvalStatus::CapacityOverflow;
            }
        }
        outCount = total;
        return EvalStatus::Ok;
    }
    if (spec.mode == ClonerMode::Linear) {
        const u32 cx = std::max(spec.countX, 1u);
        for (int a = 0; a < 3; ++a) {
            const f64 span = spec.spacingMm[a] * static_cast<f64>(cx - 1u);
            if (!std::isfinite(spec.spacingMm[a]) || !std::isfinite(span)) {
                outErrorCode = kErrMatrixCoordNonFinite;
                return EvalStatus::CapacityOverflow;
            }
        }
        outCount = cx;
        return EvalStatus::Ok;
    }
    if (spec.mode == ClonerMode::Radial) {
        const u32 cnt = std::max(spec.count, 1u);
        const f64 arcDeg = spec.endAngleDeg - spec.startAngleDeg;
        const f64 radTotal = static_cast<f64>(cnt) * arcDeg * (3.14159265358979323846 / 180.0);
        if (!std::isfinite(spec.radiusMm) || !std::isfinite(spec.startAngleDeg) ||
            !std::isfinite(spec.endAngleDeg) || !std::isfinite(radTotal)) {
            outErrorCode = kErrRadialCoordNonFinite;
            return EvalStatus::CapacityOverflow;
        }
        outCount = cnt;
        return EvalStatus::Ok;
    }
    // Surface / Spline Object mode
    if (spec.hasSplinePath != 0u) {
        if (!(spec.splineStepMm > 0.0) || !std::isfinite(spec.splineStepMm) || !std::isfinite(spec.splineOffsetMm)) {
            outErrorCode = kErrSplineStepInvalid;
            return EvalStatus::CapacityOverflow;
        }
        outCount = spec.externalCount;
        return EvalStatus::Ok;
    }
    outCount = (spec.externalCount > 0u) ? spec.externalCount : std::max(spec.count, 1u);
    return EvalStatus::Ok;
}

bool checkReplicaLayout(u64 baseMeshes, u64 baseCurves, u64 baseFaces,
                        u64 addMeshes, u64 addCurves, u64 addFaces,
                        u64 maxBytes,
                        u64& outMeshes, u64& outCurves, u64& outFaces,
                        u32& outErrorCode) noexcept {
    outErrorCode = kErrNone;
    if (baseMeshes > kMaxArrayLen || addMeshes > u64(kMaxArrayLen) - baseMeshes ||
        baseCurves > kMaxArrayLen || addCurves > u64(kMaxArrayLen) - baseCurves) {
        outErrorCode = kErrArrayLengthCap;
        return false;
    }
    const u64 nextMeshes = baseMeshes + addMeshes;
    const u64 nextCurves = baseCurves + addCurves;
    if (nextMeshes > kMaxArrayLen || nextCurves > kMaxArrayLen) {
        outErrorCode = kErrArrayLengthCap;
        return false;
    }
    if (baseFaces > kMaxFaceId || addFaces > kMaxFaceId - baseFaces) {
        outErrorCode = kErrFaceIdCap;
        return false;
    }
    const u64 nextFaces = baseFaces + addFaces;
    if (maxBytes > 0u) {
        // Conservative per-occurrence GPU/eval record estimate matching ExpansionBudget checks.
        constexpr u64 kBytesPerOccurrence = 256u;
        const u64 totalOccs = nextMeshes + nextCurves;
        if (totalOccs > maxBytes / kBytesPerOccurrence) {
            outErrorCode = kErrMemoryCap;
            return false;
        }
    }
    outMeshes = nextMeshes;
    outCurves = nextCurves;
    outFaces  = nextFaces;
    return true;
}

bool resolveGeneratorConsumption(std::span<const SceneNode> nodes,
                                 std::span<const ConsumedEdge> explicitConsumed,
                                 std::span<const u8> replicaOwnerHasOutput,
                                 bool soloActive,
                                 std::span<u8> outConsumedMask,
                                 std::span<editor::VisibilityRow> outVisibility) {
    const size_t n = nodes.size();
    if (outConsumedMask.size() != n || outVisibility.size() != n) return false;
    std::fill(outConsumedMask.begin(), outConsumedMask.end(), u8{0u});
    using V = editor::VisibilityRow;

    // 1. Seed VisibilityRow flags identically across Desktop & PWA.
    for (size_t i = 0u; i < n; ++i) {
        const auto& node = nodes[i];
        u32 f = 0u;
        if ((node.flags & kVisible) != 0u) f |= V::Visible;
        if ((node.flags & kEnabled) != 0u) f |= V::Enabled;
        if ((node.flags & kPluginKeepVis) != 0u || isSplineGenKind(node.kind) ||
            node.kind == NodeKind::Symmetry || node.kind == NodeKind::Cloner) {
            f |= V::Pass;
        }
        if (!soloActive || (node.flags & kSoloMember) != 0u) f |= V::Solo;
        if ((f & (V::Visible | V::Enabled)) == (V::Visible | V::Enabled)) {
            if (node.kind == NodeKind::Symmetry || node.kind == NodeKind::Cloner) {
                f |= V::Generate;
                const bool hasOut = (i < replicaOwnerHasOutput.size()) ? (replicaOwnerHasOutput[i] != 0u) : false;
                if (hasOut && (node.flags & kHasError) == 0u) {
                    f |= V::Consume;
                }
            } else if (node.kind == NodeKind::Boolean) {
                if ((node.flags & kHasError) == 0u &&
                    ((node.flags & kHasMesh) != 0u || (node.flags & kCleanEmptyCsg) != 0u)) {
                    f |= V::Consume;
                }
            } else if (node.kind == NodeKind::Unite) {
                // Unite consumes only explicit operand subtrees when explicitConsumed is provided;
                // if no explicit edges are supplied, fall back to child consumption for meshes.
                if ((node.flags & kHasError) == 0u &&
                    ((node.flags & kHasMesh) != 0u || (node.flags & kCleanEmptyCsg) != 0u)) {
                    bool hasExplicit = false;
                    for (const auto& ce : explicitConsumed) {
                        if (ce.generatorSlot == i) { hasExplicit = true; break; }
                    }
                    if (!hasExplicit) f |= V::Consume;
                }
            }
        }
        outVisibility[i] = V{node.parent, f, kInvalidU32};
    }
    if (!editor::projectVisibility(outVisibility)) return false;

    // 2. Apply selective explicit consumption (Unite operands & Spline generator profiles).
    ChildAdjacency adj;
    if (!explicitConsumed.empty()) adj.build(nodes);
    for (const auto& ce : explicitConsumed) {
        if (ce.generatorSlot >= n || ce.childSlot >= n) continue;
        const auto& gen = nodes[ce.generatorSlot];
        if ((outVisibility[ce.generatorSlot].flags & V::Enabled) == 0u || (gen.flags & kHasError) != 0u) continue;
        if (gen.kind == NodeKind::Unite) {
            if ((gen.flags & kHasMesh) == 0u && (gen.flags & kCleanEmptyCsg) == 0u) continue;
            // Unite consumes the operand subtree's meshes (and curves if leafSourceSlot == childSlot).
            std::vector<u32> stack{ce.childSlot};
            std::vector<u8> seen(n, 0u);
            seen[ce.childSlot] = 1u;
            while (!stack.empty()) {
                const u32 cur = stack.back();
                stack.pop_back();
                outConsumedMask[cur] |= 1u; // mesh consumed
                if ((nodes[cur].flags & kHasCurve) == 0u) {
                    outVisibility[cur].flags |= V::Consumed;
                }
                for (u32 ch : adj.of(cur)) {
                    if (ch < n && !seen[ch]) { seen[ch] = 1u; stack.push_back(ch); }
                }
            }
        } else if (isSplineGenKind(gen.kind)) {
            if ((gen.flags & kHasMesh) == 0u) continue;
            // SplinePatch / Extrude / Lathe / Sweep consume only direct child profiles or the
            // direct child Instance itself — never an external Instance's independent stock source!
            if (ce.leafSourceSlot < n && ce.childSlot == ce.leafSourceSlot) {
                outConsumedMask[ce.childSlot] |= 2u;
                outVisibility[ce.childSlot].flags |= V::Consumed;
            }
            if (nodes[ce.childSlot].kind == NodeKind::Spline ||
                (nodes[ce.childSlot].kind == NodeKind::Instance && ce.leafSourceSlot < n)) {
                outConsumedMask[ce.childSlot] |= 2u;
                outVisibility[ce.childSlot].flags |= V::Consumed;
            }
        }
    }

    // 3. Mirror V::Consumed into outConsumedMask for Symmetry/Cloner/Boolean consumed descendants.
    for (size_t i = 0u; i < n; ++i) {
        if ((outVisibility[i].flags & V::Consumed) != 0u) {
            if ((nodes[i].flags & kHasMesh) != 0u) outConsumedMask[i] |= 1u;
            if ((nodes[i].flags & kHasCurve) != 0u) outConsumedMask[i] |= 2u;
        }
    }
    return true;
}

bool computeDirtyReplicaClosure(std::span<const DirtyNode> nodes,
                                const DirtyClosureRequest& req,
                                std::vector<u32>& outDirtyReplicaOwners) {
    outDirtyReplicaOwners.clear();
    const u32 n = static_cast<u32>(nodes.size());
    if (n == 0u) return true;

    // Build compact CSR child adjacency (O(N)) without SceneNode overhead.
    std::vector<u32> childOffsets(static_cast<size_t>(n) + 1u, 0u);
    for (u32 i = 0u; i < n; ++i) {
        if (nodes[i].parent < n) ++childOffsets[nodes[i].parent + 1u];
    }
    for (u32 i = 0u; i < n; ++i) childOffsets[i + 1u] += childOffsets[i];
    std::vector<u32> childIds(childOffsets.back());
    {
        std::vector<u32> cursor = childOffsets;
        for (u32 i = 0u; i < n; ++i) {
            if (nodes[i].parent < n) childIds[cursor[nodes[i].parent]++] = i;
        }
    }
    auto childrenOf = [&](u32 slot) noexcept -> std::span<const u32> {
        return {childIds.data() + childOffsets[slot], childOffsets[slot + 1u] - childOffsets[slot]};
    };

    // Build reverse sourceSlot -> dependent owner adjacency in O(N).
    std::vector<u32> revOffsets(static_cast<size_t>(n) + 1u, 0u);
    for (u32 i = 0u; i < n; ++i) {
        const u32 src = nodes[i].sourceSlot;
        if (src < n && (nodes[i].kind == NodeKind::Instance || nodes[i].kind == NodeKind::Cloner)) {
            ++revOffsets[src + 1u];
        }
    }
    for (u32 i = 0u; i < n; ++i) revOffsets[i + 1u] += revOffsets[i];
    std::vector<u32> revEdges(revOffsets.back());
    {
        std::vector<u32> cursor = revOffsets;
        for (u32 i = 0u; i < n; ++i) {
            const u32 src = nodes[i].sourceSlot;
            if (src < n && (nodes[i].kind == NodeKind::Instance || nodes[i].kind == NodeKind::Cloner)) {
                revEdges[cursor[src]++] = i;
            }
        }
    }

    // Step 1: Collect affected nodes.
    // Bitmask semantics in `affected[u]`:
    //   bit 0 (1u): directly changed slot (or descendant of transform change)
    //   bit 1 (2u): strict ancestor of a directly changed slot (propagated UPWARD only)
    //   bit 2 (4u): strict descendant of a directly visibility-changed slot (propagated DOWNWARD only)
    // Keeping bits 1 and 2 distinct guarantees that toggling a source Group's own visibility
    // marks its descendants with bit 2 (dirtying Object Cloners targeting those descendants)
    // WITHOUT setting bit 1 on the Group itself (preserving Instance root visibility independence).
    std::vector<u8> affected(n, 0u);
    std::vector<u32> directSeeds;
    directSeeds.reserve(req.changedTransformSlots.size() + req.changedVisibilitySlots.size() +
                        req.changedGeometrySlots.size() + req.changedParamSlots.size() + 8u);
    auto markSeed = [&](u32 s, u8 bit) {
        if (s >= n) return;
        const bool wasZero = (affected[s] == 0u);
        affected[s] |= bit;
        if (wasZero) directSeeds.push_back(s);
    };
    auto seedDown = [&](std::span<const u32> seeds, bool propagateChildren, u8 childBit) {
        for (u32 s : seeds) {
            if (s >= n) continue;
            markSeed(s, 1u);
            if (!propagateChildren) continue;
            std::vector<u32> sub{s};
            while (!sub.empty()) {
                const u32 cur = sub.back();
                sub.pop_back();
                for (u32 ch : childrenOf(cur)) {
                    if (ch < n && (affected[ch] & childBit) == 0u) {
                        markSeed(ch, childBit);
                        sub.push_back(ch);
                    }
                }
            }
        }
    };
    seedDown(req.changedTransformSlots, true, 1u);
    seedDown(req.changedVisibilitySlots, true, 4u);
    seedDown(req.changedGeometrySlots, false, 1u);
    seedDown(req.changedParamSlots, false, 1u);

    // Track whether a node was ONLY reached via visibility change (for multi-family Cloner rule).
    const bool visibilityOnly = req.changedTransformSlots.empty() &&
                                req.changedGeometrySlots.empty() &&
                                req.changedParamSlots.empty();

    // Step 2: Upward + reverse-reference BFS in O(N + E).
    std::vector<u8> dirtyReplica(n, 0u);
    std::vector<u8> queuedUp(n, 0u);
    std::vector<u32> upQueue;
    upQueue.reserve(directSeeds.size() * 2u + 8u);
    for (u32 s : directSeeds) {
        queuedUp[s] = 1u;
        upQueue.push_back(s);
        if (isReplicaKind(nodes[s].kind) && !visibilityOnly) {
            dirtyReplica[s] = 1u;
        }
    }

    for (size_t qi = 0u; qi < upQueue.size(); ++qi) {
        const u32 cur = upQueue[qi];
        // Reverse references: Instance / Object Cloner pointing to `cur`.
        const u32 rBeg = revOffsets[cur];
        const u32 rEnd = revOffsets[cur + 1u];
        for (u32 ri = rBeg; ri < rEnd; ++ri) {
            const u32 dep = revEdges[ri];
            if (dep >= n) continue;
            // In visibility-only mode, an Instance's visibility is independent of its source root
            // (and ancestors of its source root), EXCEPT when a strict descendant of the source
            // root was directly toggled (`affected[cur] & 2u`). An Object Cloner targeting `cur`
            // is affected whenever `cur`, any ancestor of `cur`, or any descendant of `cur` changed.
            const bool isObjCloner = (nodes[dep].kind == NodeKind::Cloner);
            if (!visibilityOnly || isObjCloner || (affected[cur] & 2u) != 0u) {
                dirtyReplica[dep] = 1u;
                affected[dep] |= 1u;
                if (!queuedUp[dep]) {
                    queuedUp[dep] = 1u;
                    upQueue.push_back(dep);
                }
            }
        }
        // Parent edge: only nodes with direct/upward changes (bits 0 or 1, or dirtyReplica)
        // propagate upward to parents; pure downward visibility descendants (bit 2 only) must NOT
        // bounce upward and falsely set bit 1 on their own toggled ancestor.
        if (!visibilityOnly || (affected[cur] & 3u) != 0u || dirtyReplica[cur]) {
            const u32 p = nodes[cur].parent;
            if (p < n) {
                if (nodes[p].kind == NodeKind::Symmetry || nodes[p].kind == NodeKind::Cloner) {
                    if (!visibilityOnly) {
                        dirtyReplica[p] = 1u;
                    } else if (nodes[p].kind == NodeKind::Cloner && childrenOf(p).size() > 1u &&
                               (affected[cur] & 2u) != 0u) {
                        // Multi-family Cloner: toggling visibility of a deep descendant (>=2 below Cloner)
                        // changes whether that family has active leaves.
                        dirtyReplica[p] = 1u;
                    }
                }
                const bool hadStrictDesc = (affected[p] & 2u) != 0u;
                affected[p] |= 2u;
                if (!queuedUp[p] || !hadStrictDesc) {
                    queuedUp[p] = 1u;
                    upQueue.push_back(p);
                }
            }
        }
    }

    // Emit in canonical dense authoring order.
    for (u32 i = 0u; i < n; ++i) {
        if (dirtyReplica[i]) outDirtyReplicaOwners.push_back(i);
    }
    return true;
}

bool computeDirtyReplicaClosure(std::span<const SceneNode> nodes,
                                const DirtyClosureRequest& req,
                                std::vector<u32>& outDirtyReplicaOwners) {
    std::vector<DirtyNode> compact(nodes.size());
    for (size_t i = 0u; i < nodes.size(); ++i) {
        compact[i] = DirtyNode{nodes[i].parent, nodes[i].sourceSlot, nodes[i].flags, nodes[i].kind};
    }
    return computeDirtyReplicaClosure(std::span<const DirtyNode>(compact), req, outDirtyReplicaOwners);
}

bool evaluateReplicaGraph(std::span<const SceneNode> nodes,
                          std::span<const SymmetrySpec> symmetries,
                          std::span<const ClonerSpec> cloners,
                          std::span<const ConsumedEdge> explicitConsumed,
                          std::span<const u32> requestedOwners,
                          const LayoutBudget& budget,
                          bool soloActive,
                          EvalPlan& outPlan) {
    outPlan = EvalPlan{};
    const u32 n = static_cast<u32>(nodes.size());
    outPlan.nodeVisibility.assign(n, 0u);
    outPlan.visibilityFlags.assign(n, 0u);
    outPlan.sourceConsumed.assign(n, 0u);
    outPlan.totalMeshes = budget.baseMeshes;
    outPlan.totalCurves = budget.baseCurves;
    outPlan.totalFaces  = budget.baseFaces;
    if (n == 0u) return true;

    ChildAdjacency adj;
    adj.build(nodes);

    // Index explicit consumed edges by (generatorSlot, childSlot, leafSourceSlot) so a
    // mixed-group Instance under SplinePatch/Extrude never falsely consumes non-curve siblings.
    struct ConsumedTriple {
        u32 gen, child, leaf;
        bool operator==(const ConsumedTriple&) const = default;
    };
    struct ConsumedTripleHash {
        size_t operator()(const ConsumedTriple& k) const noexcept {
            u64 h = (u64(k.gen) << 32u) ^ u64(k.child);
            h ^= u64(k.leaf) * 0x9e3779b97f4a7c15ULL;
            return static_cast<size_t>(h ^ (h >> 33u));
        }
    };
    std::unordered_set<ConsumedTriple, ConsumedTripleHash> consumedSet;
    consumedSet.reserve(explicitConsumed.size() * 2u + 8u);
    for (const auto& ce : explicitConsumed) {
        consumedSet.insert(ConsumedTriple{ce.generatorSlot, ce.childSlot, ce.leafSourceSlot});
    }
    auto isConsumedChild = [&](u32 consumer, u32 child, u32 canonicalLeaf, bool isCurveItem) noexcept -> bool {
        if (consumer >= n) return false;
        if (isSplineGenKind(nodes[consumer].kind) && !isCurveItem) return false;
        if (consumedSet.contains(ConsumedTriple{consumer, child, canonicalLeaf})) return true;
        if (consumedSet.contains(ConsumedTriple{consumer, child, kNone})) return true;
        return false;
    };

    // Determine which replica owners to evaluate.
    std::vector<u8> isRequested(n, 0u);
    std::vector<u32> evalOwners;
    if (requestedOwners.empty()) {
        for (u32 i = 0u; i < n; ++i) {
            if (isReplicaKind(nodes[i].kind)) {
                isRequested[i] = 1u;
                evalOwners.push_back(i);
            }
        }
    } else {
        for (u32 r : requestedOwners) {
            if (r < n && isReplicaKind(nodes[r].kind) && !isRequested[r]) {
                isRequested[r] = 1u;
                evalOwners.push_back(r);
            }
        }
    }

    // Internal expanded template occurrence (for intermediate nested generators before final ReplicaRun emission).
    struct LeafItem {
        u32         directSourceSlot    = kNone;
        u32         canonicalSourceSlot = kNone;
        u32         symmetrySourceSlot  = kNone;
        u32         materialId          = kNone;
        u32         flags               = 0u;
        u32         familyRootSlot      = kNone;
        Mat4d       localToOwnerMm      = Mat4d::identity();
        Mat4d       symSourceToOccMm    = Mat4d::identity();
    };

    struct CachedOwner {
        bool                  done        = false;
        bool                  visiting    = false;
        EvalStatus            status      = EvalStatus::Ok;
        u32                   errorCode   = kErrNone;
        bool                  recoverable = false;
        std::vector<LeafItem> items;       // Materialized items ONLY when used as a nested child of another replica owner.
        std::vector<ReplicaRun> runs;      // Compact runs for top-level / direct owner output.
        u64                   addMeshes   = 0u;
        u64                   addCurves   = 0u;
        u64                   addFaces    = 0u;
    };
    std::vector<CachedOwner> cache(n);
    u64 runningMeshes = budget.baseMeshes;
    u64 runningCurves = budget.baseCurves;
    u64 runningFaces  = budget.baseFaces;

    // Resolve effective material for a leaf slot (own -> nearest unmasked ancestor).
    auto leafMaterialOf = [&](u32 slot) noexcept -> u32 {
        if (slot >= n) return kNone;
        if ((nodes[slot].flags & kHasOwnMaterial) != 0u) return nodes[slot].ownMaterialId;
        return findInheritedUnmaskedMaterial(nodes, nodes[slot].parent);
    };

    // Apply replica owner material precedence: own -> source -> nearest unmasked ancestor of owner.
    auto applyMaterialPrecedence = [&](u32 ownerSlot, u32 srcMat, bool& outOverrideMasks) noexcept -> u32 {
        outOverrideMasks = false;
        if ((nodes[ownerSlot].flags & kHasOwnMaterial) != 0u) {
            outOverrideMasks = true;
            return nodes[ownerSlot].ownMaterialId;
        }
        if (srcMat != kNone) return srcMat;
        return findInheritedUnmaskedMaterial(nodes, nodes[ownerSlot].parent);
    };

    // Recursive (depth bounded by replica-owner DAG height with explicit cycle guard) evaluator.
    struct EvalContext {
        std::span<const SceneNode>    nodes;
        std::span<const SymmetrySpec> symmetries;
        std::span<const ClonerSpec>   cloners;
        const ChildAdjacency&         adj;
        std::vector<CachedOwner>&     cache;
        u64&                          runningMeshes;
        u64&                          runningCurves;
        u64&                          runningFaces;
        u64                           maxBytes;
        decltype(isConsumedChild)&    consumedCheck;
        decltype(leafMaterialOf)&     leafMat;
        decltype(applyMaterialPrecedence)& matPrec;

        void failOwner(CachedOwner& co, EvalStatus st, u32 code, bool rec) noexcept {
            co.status = st;
            co.errorCode = code;
            co.recoverable = rec;
            co.runs.clear();
            co.items.clear();
            co.addMeshes = co.addCurves = co.addFaces = 0u;
        }

        // Expand nested owner's runs into flat LeafItems for parent composition.
        bool expandOwnerToItems(u32 ownerSlot, std::vector<LeafItem>& outItems, EvalStatus& outErr, u32& outCode, bool& outRec) {
            const auto& co = cache[ownerSlot];
            if (co.status != EvalStatus::Ok && co.status != EvalStatus::Disabled) {
                outErr = co.status;
                outCode = co.errorCode;
                outRec = co.recoverable;
                return false;
            }
            if (!co.items.empty() || co.runs.empty()) {
                outItems.insert(outItems.end(), co.items.begin(), co.items.end());
                return true;
            }
            // Materialize compact runs of this nested generator into LeafItems (bounded by capacity check).
            u64 totalCount = 0u;
            for (const auto& r : co.runs) {
                if (r.copyCount > kMaxArrayLen - totalCount) {
                    outErr = EvalStatus::CapacityOverflow;
                    outCode = kErrArrayLengthCap;
                    outRec = true;
                    return false;
                }
                totalCount += r.copyCount;
            }
            if (maxBytes > 0u && totalCount > maxBytes / 256u) {
                outErr = EvalStatus::CapacityOverflow;
                outCode = kErrMemoryCap;
                outRec = true;
                return false;
            }
            if (nodes[ownerSlot].kind == NodeKind::Cloner &&
                nodes[ownerSlot].clonerSpecIdx < cloners.size() &&
                cloners[nodes[ownerSlot].clonerSpecIdx].mode == ClonerMode::Surface) {
                outErr = EvalStatus::SurfaceNotReady;
                outCode = kErrSurfaceMissing;
                outRec = false;
                return false;
            }
            std::vector<EvaluatedOccurrence> tmp;
            for (const auto& r : co.runs) {
                tmp.resize(r.copyCount);
                if (!materializeRunSlice(r, nodes, symmetries, cloners, nullptr, nullptr, nullptr, 0u, r.copyCount, tmp)) {
                    outErr = EvalStatus::NonFiniteTransform;
                    outCode = kErrNonFiniteTransform;
                    outRec = false;
                    return false;
                }
                for (const auto& eo : tmp) {
                    LeafItem li{};
                    li.directSourceSlot    = ownerSlot;
                    li.canonicalSourceSlot = eo.canonicalSourceSlot;
                    li.symmetrySourceSlot  = eo.symmetrySourceSlot;
                    li.materialId          = eo.materialId;
                    li.flags               = eo.flags;
                    li.localToOwnerMm      = unpackNodeFrame(eo.localToOwnerMm);
                    li.symSourceToOccMm    = unpackNodeFrame(eo.symSourceToOccMm);
                    outItems.push_back(li);
                }
            }
            return true;
        }

        bool evalOwner(u32 ownerSlot, bool needFlatItems, bool chargeBudget = true) {
            const u32 n = static_cast<u32>(nodes.size());
            auto& co = cache[ownerSlot];
            if (co.visiting) {
                return false; // Caller detects cycle.
            }
            if (co.done) {
                if (needFlatItems && co.items.empty() && !co.runs.empty() && co.status == EvalStatus::Ok) {
                    EvalStatus st = EvalStatus::Ok;
                    u32 code = kErrNone;
                    bool rec = false;
                    if (!expandOwnerToItems(ownerSlot, co.items, st, code, rec)) {
                        failOwner(co, st, code, rec);
                        return false;
                    }
                }
                return co.status == EvalStatus::Ok || co.status == EvalStatus::Disabled;
            }
            co.visiting = true;
            const auto& owner = nodes[ownerSlot];
            if ((owner.flags & kEnabled) == 0u) {
                co.status = EvalStatus::Disabled;
                co.done = true;
                co.visiting = false;
                return true;
            }

            // External File Instance backed by its own display mesh.
            if (owner.kind == NodeKind::Instance && (owner.flags & kExternalFileInst) != 0u &&
                owner.sourceSlot == kNone) {
                if ((owner.flags & kHasMesh) != 0u) {
                    if (chargeBudget) {
                        u64 nextM = 0u, nextC = 0u, nextF = 0u;
                        u32 errCode = kErrNone;
                        if (!checkReplicaLayout(runningMeshes, runningCurves, runningFaces,
                                                1u, 0u, owner.triangleCount, maxBytes,
                                                nextM, nextC, nextF, errCode)) {
                            failOwner(co, EvalStatus::CapacityOverflow, errCode, true);
                            co.done = true;
                            co.visiting = false;
                            return false;
                        }
                        runningMeshes = nextM;
                        runningCurves = nextC;
                        runningFaces  = nextF;
                    }
                    ReplicaRun run{};
                    run.ownerSlot           = ownerSlot;
                    run.directSourceSlot    = ownerSlot;
                    run.canonicalSourceSlot = ownerSlot;
                    run.materialId          = leafMat(ownerSlot);
                    run.flags               = ((owner.flags & kVisible) != 0u ? kOccVisible : 0u);
                    run.copyCount           = 1u;
                    run.sourceRelativeMm    = kIdentityPackedFrame;
                    co.runs.push_back(run);
                    co.addMeshes = 1u;
                    co.addFaces  = owner.triangleCount;
                }
                co.status = EvalStatus::Ok;
                co.done = true;
                co.visiting = false;
                return true;
            }

            // Collect raw source leaves (matching PWA syncReplicas collect() semantics).
            struct CollectedLeaf {
                u32   directSourceSlot    = kNone;
                u32   canonicalSourceSlot = kNone;
                u32   symmetrySourceSlot  = kNone;
                u32   materialId          = kNone;
                u32   flags               = 0u;
                u32   familyRootSlot      = kNone;
                bool  fromNestedReplica   = false;
                Mat4d nestedLocalMm       = Mat4d::identity();
                Mat4d nestedSymPrefixMm   = Mat4d::identity();
            };
            std::vector<CollectedLeaf> collected;
            std::vector<u32> familyOrder;
            const bool isCloner = (owner.kind == NodeKind::Cloner);
            const bool isSym    = (owner.kind == NodeKind::Symmetry);
            const bool isInst   = (owner.kind == NodeKind::Instance);
            const bool multiFamilyCloner = isCloner && adj.of(ownerSlot).size() > 1u;

            auto recordFamily = [&](u32 rootSlot) -> u32 {
                for (u32 fi = 0u; fi < static_cast<u32>(familyOrder.size()); ++fi) {
                    if (familyOrder[fi] == rootSlot) return fi;
                }
                familyOrder.push_back(rootSlot);
                return static_cast<u32>(familyOrder.size() - 1u);
            };

            auto collectSubtree = [&](u32 startSlot, bool ignoreRootGroupVis) -> bool {
                struct Frame { u32 slot; u32 familyRoot; u32 consumer; };
                std::vector<Frame> stack;
                stack.push_back({startSlot, startSlot, kNone});
                while (!stack.empty()) {
                    const Frame fr = stack.back();
                    stack.pop_back();
                    if (fr.slot >= n) continue;
                    const auto& c = nodes[fr.slot];
                    if ((c.flags & kEnabled) == 0u) continue;
                    // Hidden groups prune subtrees (AGENTS.md), except an Instance's direct source root
                    // whose visibility is independent of the Instance.
                    if (c.kind == NodeKind::Group && (c.flags & kVisible) == 0u &&
                        !(ignoreRootGroupVis && fr.slot == startSlot)) {
                        continue;
                    }
                    if (multiFamilyCloner && fr.slot != fr.familyRoot && (c.flags & kVisible) == 0u) continue;

                    if (isReplicaKind(c.kind)) {
                        if (cache[fr.slot].visiting) {
                            failOwner(co, EvalStatus::DependencyCycle, kErrDependencyCycle, false);
                            return false;
                        }
                        if (!evalOwner(fr.slot, true, false)) {
                            failOwner(co, cache[fr.slot].status, cache[fr.slot].errorCode, cache[fr.slot].recoverable);
                            return false;
                        }
                        for (const auto& item : cache[fr.slot].items) {
                            if (fr.consumer != kNone &&
                                consumedCheck(fr.consumer, fr.slot, item.canonicalSourceSlot, (item.flags & kOccCurve) != 0u)) {
                                continue;
                            }
                            recordFamily(fr.familyRoot);
                            CollectedLeaf cl{};
                            cl.directSourceSlot    = fr.slot;
                            cl.canonicalSourceSlot = item.canonicalSourceSlot;
                            cl.symmetrySourceSlot  = item.symmetrySourceSlot;
                            cl.materialId          = item.materialId;
                            cl.flags               = item.flags;
                            cl.familyRootSlot      = fr.familyRoot;
                            cl.fromNestedReplica   = true;
                            cl.nestedLocalMm       = item.localToOwnerMm;
                            cl.nestedSymPrefixMm   = item.symSourceToOccMm;
                            collected.push_back(cl);
                        }
                        continue; // Nested replica generator already consumed its own children.
                    }

                    const bool hasMesh  = (c.flags & kHasMesh) != 0u;
                    const bool hasCurve = !hasMesh && (c.flags & kHasCurve) != 0u;
                    if (hasMesh || hasCurve) {
                        if (fr.consumer == kNone || !consumedCheck(fr.consumer, fr.slot, fr.slot, hasCurve)) {
                            recordFamily(fr.familyRoot);
                            CollectedLeaf cl{};
                            cl.directSourceSlot    = fr.slot;
                            cl.canonicalSourceSlot = fr.slot;
                            cl.materialId          = leafMat(fr.slot);
                            cl.flags               = hasCurve ? kOccCurve : 0u;
                            cl.familyRootSlot      = fr.familyRoot;
                            collected.push_back(cl);
                        }
                    }

                    if (isPolygonGenKind(c.kind) && (hasMesh || (c.flags & kCleanEmptyCsg) != 0u) &&
                        (c.flags & kHasError) == 0u) {
                        continue; // Boolean / Unite consumes its operand children.
                    }
                    const u32 nextConsumer = (hasMesh && (c.flags & kHasError) == 0u && isSplineGenKind(c.kind))
                                                 ? fr.slot
                                                 : (c.kind == NodeKind::Group ? fr.consumer : kNone);
                    const auto kids = adj.of(fr.slot);
                    for (size_t ki = kids.size(); ki > 0u; --ki) {
                        stack.push_back({kids[ki - 1u], fr.familyRoot, nextConsumer});
                    }
                }
                return true;
            };

            u32 referenceSlot = kNone;
            if (isInst) {
                referenceSlot = owner.sourceSlot;
                if (referenceSlot >= n || referenceSlot == ownerSlot || isDescendantOf(adj, n, ownerSlot, referenceSlot)) {
                    failOwner(co, EvalStatus::MissingSource, kErrInstanceMissingSource, false);
                    co.done = true;
                    co.visiting = false;
                    return false;
                }
                if (!collectSubtree(referenceSlot, true)) {
                    co.done = true;
                    co.visiting = false;
                    return false;
                }
            } else {
                for (u32 ch : adj.of(ownerSlot)) {
                    if (!collectSubtree(ch, false)) {
                        co.done = true;
                        co.visiting = false;
                        return false;
                    }
                }
            }

            // Determine placement count & preflight Cloner/Symmetry parameters.
            u32 placementCount = 1u;
            u32 symMirrorStart = 0u;
            Mat4d ownerWorldMm = unpackNodeFrame(owner.worldMm);
            Mat4d invOwnerWorldMm = Mat4d::identity();
            if (isSym) {
                const SymmetrySpec symSpec = (owner.symmetrySpecIdx < symmetries.size())
                                                 ? symmetries[owner.symmetrySpecIdx]
                                                 : SymmetrySpec{};
                Mat4d mirrors[8];
                placementCount = buildSymmetryMirrors(symSpec, mirrors);
                symMirrorStart = (symSpec.keepOriginal == 0u && (symSpec.axisMask & 7u) != 0u) ? 1u : 0u;
                if (!Mat4d::tryInverseAffine(ownerWorldMm, invOwnerWorldMm)) {
                    failOwner(co, EvalStatus::NonFiniteTransform, kErrNonFiniteTransform, false);
                    co.done = true;
                    co.visiting = false;
                    return false;
                }
            } else if (isCloner) {
                if (owner.clonerSpecIdx >= cloners.size()) {
                    failOwner(co, EvalStatus::MissingSource, kErrInvalidSpec, false);
                    co.done = true;
                    co.visiting = false;
                    return false;
                }
                const auto& cSpec = cloners[owner.clonerSpecIdx];
                if (cSpec.mode == ClonerMode::Surface) {
                    const u32 targetSlot = owner.sourceSlot;
                    if (targetSlot >= n || targetSlot == ownerSlot || isDescendantOf(adj, n, ownerSlot, targetSlot)) {
                        failOwner(co, EvalStatus::MissingSource, kErrClonerMissingSource, false);
                        co.done = true;
                        co.visiting = false;
                        return false;
                    }
                    if (isReplicaKind(nodes[targetSlot].kind)) {
                        if (cache[targetSlot].visiting) {
                            failOwner(co, EvalStatus::DependencyCycle, kErrDependencyCycle, false);
                            co.done = true;
                            co.visiting = false;
                            return false;
                        }
                        if (!evalOwner(targetSlot, false, false)) {
                            failOwner(co, cache[targetSlot].status, cache[targetSlot].errorCode, cache[targetSlot].recoverable);
                            co.done = true;
                            co.visiting = false;
                            return false;
                        }
                    }
                }
                u32 capErr = kErrNone;
                const EvalStatus capSt = checkClonerCapacity(cSpec, placementCount, capErr);
                if (capSt != EvalStatus::Ok) {
                    failOwner(co, capSt, capErr, capSt == EvalStatus::CapacityOverflow);
                    co.done = true;
                    co.visiting = false;
                    return false;
                }
            }

            // Compute per-source copy count & preflight total scene layout BEFORE emitting.
            const u32 step = isCloner ? std::max<u32>(static_cast<u32>(familyOrder.size()), 1u) : 1u;
            auto familyIndexOf = [&](u32 rootSlot) noexcept -> u32 {
                if (!isCloner) return 0u;
                for (u32 fi = 0u; fi < static_cast<u32>(familyOrder.size()); ++fi) {
                    if (familyOrder[fi] == rootSlot) return fi;
                }
                return 0u;
            };

            u64 planMeshes = runningMeshes;
            u64 planCurves = runningCurves;
            u64 planFaces  = runningFaces;
            u64 ownerTotalCopies = 0u;
            std::vector<u32> perLeafCount(collected.size(), 0u);
            for (size_t li = 0u; li < collected.size(); ++li) {
                const auto& cl = collected[li];
                const u32 first = familyIndexOf(cl.familyRootSlot);
                const u32 copies = (first < placementCount) ? (1u + (placementCount - 1u - first) / step) : 0u;
                perLeafCount[li] = copies;
                if (copies == 0u) continue;
                if (copies > kMaxArrayLen - ownerTotalCopies) {
                    failOwner(co, EvalStatus::CapacityOverflow, kErrArrayLengthCap, true);
                    co.done = true;
                    co.visiting = false;
                    return false;
                }
                ownerTotalCopies += copies;
                const bool isCurve = (cl.flags & kOccCurve) != 0u;
                const u64 triCount = isCurve ? 0u : u64(nodes[cl.canonicalSourceSlot].triangleCount);
                if (!isCurve && triCount > 0u && copies > (u64(kMaxFaceId) / triCount)) {
                    failOwner(co, EvalStatus::CapacityOverflow, kErrFaceIdCap, true);
                    co.done = true;
                    co.visiting = false;
                    return false;
                }
                u32 layErr = kErrNone;
                if (!checkReplicaLayout(planMeshes, planCurves, planFaces,
                                        isCurve ? 0u : copies, isCurve ? copies : 0u,
                                        isCurve ? 0u : u64(copies) * triCount,
                                        maxBytes, planMeshes, planCurves, planFaces, layErr)) {
                    failOwner(co, EvalStatus::CapacityOverflow, layErr, true);
                    co.done = true;
                    co.visiting = false;
                    return false;
                }
            }

            // Build source-contiguous ReplicaRuns (matches PWA syncReplicas source-outer order!).
            Mat4d invRefPivot = Mat4d::identity();
            if (isInst) {
                if (!Mat4d::tryInverseAffine(unpackNodeFrame(nodes[referenceSlot].pivotMm), invRefPivot)) {
                    failOwner(co, EvalStatus::NonFiniteTransform, kErrNonFiniteTransform, false);
                    co.done = true;
                    co.visiting = false;
                    return false;
                }
            }

            co.runs.reserve(collected.size());
            for (size_t li = 0u; li < collected.size(); ++li) {
                const u32 copies = perLeafCount[li];
                if (copies == 0u) continue;
                const auto& cl = collected[li];
                const u32 srcSlot = cl.directSourceSlot;
                auto sourceFrameTo = [&](u32 targetSlot, Mat4d& outF) noexcept -> bool {
                    Mat4d rel{};
                    if (!objectRelativeFrame(nodes, srcSlot, targetSlot, rel)) return false;
                    if (cl.fromNestedReplica) {
                        outF = Mat4d::mulAffine(rel, cl.nestedLocalMm);
                    } else if (hasNonZeroOrigin(nodes[srcSlot].meshLocalOriginMm)) {
                        outF = Mat4d::mulAffine(rel, placedLocalMatrix(nodes[srcSlot]));
                    } else {
                        outF = rel;
                    }
                    return isFiniteMat4(outF);
                };

                Mat4d relative = Mat4d::identity();
                if (isInst) {
                    Mat4d sf{};
                    if (!sourceFrameTo(referenceSlot, sf)) {
                        failOwner(co, EvalStatus::NonFiniteTransform, kErrNonFiniteTransform, false);
                        co.done = true;
                        co.visiting = false;
                        return false;
                    }
                    relative = Mat4d::mulAffine(invRefPivot, sf);
                } else if (isCloner) {
                    const u32 rootSlot = cl.familyRootSlot;
                    const Mat4d rootW = unpackNodeFrame(nodes[rootSlot].worldMm);
                    const Mat4d rootP = unpackNodeFrame(nodes[rootSlot].pivotMm);
                    const Mat4d cancel = clonerFamilyPivotCanceledFrame(rootW, rootP);
                    Mat4d sf{};
                    if (!sourceFrameTo(rootSlot, sf)) {
                        failOwner(co, EvalStatus::NonFiniteTransform, kErrNonFiniteTransform, false);
                        co.done = true;
                        co.visiting = false;
                        return false;
                    }
                    relative = Mat4d::mulAffine(cancel, sf);
                } else {
                    if (!sourceFrameTo(ownerSlot, relative)) {
                        failOwner(co, EvalStatus::NonFiniteTransform, kErrNonFiniteTransform, false);
                        co.done = true;
                        co.visiting = false;
                        return false;
                    }
                }
                if (!isFiniteMat4(relative)) {
                    failOwner(co, EvalStatus::NonFiniteTransform, kErrNonFiniteTransform, false);
                    co.done = true;
                    co.visiting = false;
                    return false;
                }

                bool overrideMasks = false;
                const u32 resolvedMat = matPrec(ownerSlot, cl.materialId, overrideMasks);

                ReplicaRun run{};
                run.ownerSlot           = ownerSlot;
                run.directSourceSlot    = cl.directSourceSlot;
                run.canonicalSourceSlot = cl.canonicalSourceSlot;
                run.materialId          = resolvedMat;
                run.flags               = (cl.flags & kOccCurve) |
                                          ((owner.flags & kVisible) != 0u ? kOccVisible : 0u) |
                                          (overrideMasks ? kOccOverrideMatMasks : 0u);
                if (isSym) {
                    run.flags |= kOccFromSymmetry;
                    if (cl.fromNestedReplica) {
                        if (nodes[cl.directSourceSlot].kind == NodeKind::Symmetry &&
                            (cl.flags & kOccFromSymmetry) != 0u) {
                            run.symmetrySourceSlot = cl.symmetrySourceSlot;
                            run.symSourceToOccMm   = cl.nestedSymPrefixMm.packedAffine();
                        } else {
                            // Stop at Instance or Cloner inside Symmetry!
                            run.symmetrySourceSlot = cl.directSourceSlot;
                            run.symSourceToOccMm   = kIdentityPackedFrame;
                        }
                    } else {
                        run.symmetrySourceSlot = cl.canonicalSourceSlot;
                        run.symSourceToOccMm   = kIdentityPackedFrame;
                    }
                }
                run.firstPlacement      = familyIndexOf(cl.familyRootSlot);
                run.stride              = step;
                run.copyCount           = copies;
                run.symmetryMirrorStart = symMirrorStart;
                run.sourceRelativeMm    = relative.packedAffine();
                co.runs.push_back(run);
            }

            co.addMeshes = planMeshes - runningMeshes;
            co.addCurves = planCurves - runningCurves;
            co.addFaces  = planFaces  - runningFaces;
            if (chargeBudget) {
                runningMeshes = planMeshes;
                runningCurves = planCurves;
                runningFaces  = planFaces;
            }
            co.status = EvalStatus::Ok;
            co.done = true;
            co.visiting = false;

            if (needFlatItems && !co.runs.empty()) {
                EvalStatus st = EvalStatus::Ok;
                u32 code = kErrNone;
                bool rec = false;
                if (!expandOwnerToItems(ownerSlot, co.items, st, code, rec)) {
                    failOwner(co, st, code, rec);
                    return false;
                }
            }
            return true;
        }
    };

    EvalContext ctx{
        nodes, symmetries, cloners, adj, cache,
        runningMeshes, runningCurves, runningFaces, budget.maxBytes,
        isConsumedChild, leafMaterialOf, applyMaterialPrecedence
    };

    std::vector<u8> ownerHasOutput(n, 0u);
    if (!requestedOwners.empty()) {
        // Preserve consumption state for untouched healthy replica owners during scoped evals.
        for (u32 i = 0u; i < n; ++i) {
            if (!isRequested[i] && isReplicaKind(nodes[i].kind) &&
                (nodes[i].flags & kEnabled) != 0u && (nodes[i].flags & kHasError) == 0u) {
                ownerHasOutput[i] = 1u;
            }
        }
    }
    for (u32 ownerSlot : evalOwners) {
        ctx.evalOwner(ownerSlot, false, true);
        const auto& co = cache[ownerSlot];
        OwnerOutcome oc{};
        oc.ownerSlot   = ownerSlot;
        oc.status      = co.status;
        oc.errorCode   = co.errorCode;
        oc.recoverable = co.recoverable;
        oc.firstRun    = static_cast<u32>(outPlan.runs.size());
        oc.runCount    = static_cast<u32>(co.runs.size());
        u32 totalCopies = 0u;
        for (const auto& r : co.runs) {
            totalCopies += r.copyCount;
            outPlan.runs.push_back(r);
        }
        oc.totalCopies = totalCopies;
        if (co.status == EvalStatus::Ok && totalCopies > 0u) {
            ownerHasOutput[ownerSlot] = 1u;
        }
        outPlan.outcomes.push_back(oc);
    }

    // Resolve consumption & visibility rows with evaluated replica output flags.
    std::vector<editor::VisibilityRow> visRows(n);
    if (!resolveGeneratorConsumption(nodes, explicitConsumed, ownerHasOutput, soloActive,
                                     outPlan.sourceConsumed, visRows)) {
        return false;
    }
    for (u32 i = 0u; i < n; ++i) {
        outPlan.visibilityFlags[i] = visRows[i].flags;
        outPlan.nodeVisibility[i]  = static_cast<u8>(visRows[i].flags & 0xffu);
    }
    // Tag ReplicaRuns with final owner visibility / consumed state.
    for (auto& run : outPlan.runs) {
        const u32 vf = visRows[run.ownerSlot].flags;
        if (editor::VisibilityRow::shown(vf)) run.flags |= kOccVisible;
        else run.flags &= ~kOccVisible;
        if ((vf & (editor::VisibilityRow::Consumed | editor::VisibilityRow::Nested)) != 0u) {
            run.flags |= kOccOwnerConsumed;
        }
    }
    outPlan.totalMeshes = runningMeshes;
    outPlan.totalCurves = runningCurves;
    outPlan.totalFaces  = runningFaces;
    return true;
}

bool materializeRunSlice(const ReplicaRun& run,
                         std::span<const SceneNode> nodes,
                         std::span<const SymmetrySpec> symmetries,
                         std::span<const ClonerSpec> cloners,
                         const ClonerPathPlan* splinePath,
                         const f64* surfaceSamples6,
                         const Mat4d* surfaceTargetWorldMm,
                         u32 sliceOffset,
                         u32 sliceCount,
                         std::span<EvaluatedOccurrence> outOccs) {
    if (run.ownerSlot >= nodes.size() || sliceOffset > run.copyCount ||
        sliceCount > run.copyCount - sliceOffset || outOccs.size() < sliceCount) {
        return false;
    }
    if (sliceCount == 0u) return true;

    const auto& owner = nodes[run.ownerSlot];
    const Mat4d ownerWorldMm = unpackNodeFrame(owner.worldMm);
    const Mat4d relativeMm   = unpackNodeFrame(run.sourceRelativeMm);
    if (!isFiniteMat4(ownerWorldMm) || !isFiniteMat4(relativeMm)) return false;

    Mat4d mirrors[8];
    u32 mirrorCount = 1u;
    mirrors[0] = Mat4d::identity();
    bool symKeepOrig = true;
    Mat4d invOwnerWorldMm = Mat4d::identity();
    const Mat4d innerSymPrefix = unpackNodeFrame(run.symSourceToOccMm);

    if (owner.kind == NodeKind::Symmetry) {
        const SymmetrySpec spec = (owner.symmetrySpecIdx < symmetries.size())
                                      ? symmetries[owner.symmetrySpecIdx]
                                      : SymmetrySpec{};
        symKeepOrig = (spec.keepOriginal != 0u);
        mirrorCount = buildSymmetryMirrors(spec, mirrors);
        if (sliceOffset + sliceCount > mirrorCount) return false;
        if (!Mat4d::tryInverseAffine(ownerWorldMm, invOwnerWorldMm)) return false;
    }

    const bool isCloner = (owner.kind == NodeKind::Cloner);
    ClonerParams cp{};
    u32 clonerTotal = 1u;
    bool surfaceMode = false;
    bool splineMode  = false;
    Mat4d invTargetWorldMm = Mat4d::identity();
    if (isCloner) {
        if (owner.clonerSpecIdx >= cloners.size()) return false;
        const auto& cs = cloners[owner.clonerSpecIdx];
        cp = toClonerParamsMm(cs);
        u32 capErr = kErrNone;
        if (checkClonerCapacity(cs, clonerTotal, capErr) != EvalStatus::Ok) return false;
        if (cs.mode == ClonerMode::Surface) {
            if (cs.hasSplinePath != 0u && splinePath != nullptr) {
                splineMode = true;
                clonerTotal = static_cast<u32>(splinePath->totalPlacements());
            } else if (surfaceSamples6 != nullptr && surfaceTargetWorldMm != nullptr) {
                surfaceMode = true;
                if (!Mat4d::tryInverseAffine(*surfaceTargetWorldMm, invTargetWorldMm) ||
                    !Mat4d::tryInverseAffine(ownerWorldMm, invOwnerWorldMm)) {
                    return false;
                }
            } else {
                return false;
            }
        }
    }

    const u32 stride = std::max(run.stride, 1u);
    const u64 startIndex = u64(run.firstPlacement) + u64(sliceOffset) * u64(stride);
    if (isCloner && (startIndex >= clonerTotal ||
                     (sliceCount - 1u) > (clonerTotal - 1u - startIndex) / u64(stride))) {
        return false;
    }

    ClonerPlacements gen(cp, clonerTotal, static_cast<u32>(startIndex), stride);

    for (u32 k = 0u; k < sliceCount; ++k) {
        const u32 idx = sliceOffset + k;
        const u64 placeIdx = u64(run.firstPlacement) + u64(idx) * u64(stride);
        Mat4d placement = Mat4d::identity();
        if (owner.kind == NodeKind::Symmetry) {
            placement = mirrors[idx];
        } else if (isCloner) {
            if (splineMode) {
                const Mat4d sample = splinePath->sampleFrame(placeIdx);
                placement = gen.next(&sample);
            } else if (surfaceMode) {
                const f64* s = surfaceSamples6 + static_cast<size_t>(k) * 6u;
                const Mat4d sample = surfaceSampleToClonerFrame(
                    *surfaceTargetWorldMm, invTargetWorldMm, invOwnerWorldMm,
                    {s[0], s[1], s[2]}, {s[3], s[4], s[5]});
                placement = gen.next(&sample);
            } else {
                placement = gen.next(nullptr);
            }
        }
        const Mat4d localMm = Mat4d::mulAffine(placement, relativeMm);
        const Mat4d worldMm = Mat4d::mulAffine(ownerWorldMm, localMm);
        if (!isFiniteMat4(localMm) || !isFiniteMat4(worldMm)) return false;

        EvaluatedOccurrence eo{};
        eo.ownerSlot           = run.ownerSlot;
        eo.canonicalSourceSlot = run.canonicalSourceSlot;
        eo.symmetrySourceSlot  = run.symmetrySourceSlot;
        eo.materialId          = run.materialId;
        eo.placementIndex      = static_cast<u32>(placeIdx);
        eo.flags               = run.flags | (worldMm.determinant3x3() < 0.0 ? kOccMirrored : 0u);
        eo.localToOwnerMm      = localMm.packedAffine();
        eo.worldMm             = worldMm.packedAffine();
        if (owner.kind == NodeKind::Symmetry) {
            const Mat4d symWorld = (symKeepOrig && idx == 0u)
                ? Mat4d::identity()
                : Mat4d::mulAffine(ownerWorldMm, Mat4d::mulAffine(placement, invOwnerWorldMm));
            const Mat4d composed = Mat4d::mulAffine(symWorld, innerSymPrefix);
            eo.symSourceToOccMm  = composed.packedAffine();
        } else {
            eo.symSourceToOccMm  = kIdentityPackedFrame;
        }
        outOccs[k] = eo;
    }
    return true;
}

bool packWebGpuObjectFrame(const Mat4d& worldMm,
                           const f64 originMm[3],
                           u32 isoColorRgba8,
                           bool splineGenerated,
                           bool splineHighlightActive,
                           u32 faceBasePlusOne,
                           u32 outWords32[32],
                           Mat4d* outInverseMm) noexcept {
    if (!originMm || !outWords32 || !isFiniteMat4(worldMm) ||
        !std::isfinite(originMm[0]) || !std::isfinite(originMm[1]) || !std::isfinite(originMm[2])) {
        return false;
    }
    Mat4d inv = Mat4d::identity();
    if (!Mat4d::tryInverseAffine(worldMm, inv)) return false;
    if (outInverseMm) *outInverseMm = inv;
    // Scale 3x3 by maxAbs before computing determinant sign so uniform scales around 1e-120
    // never underflow det to 0.0 and zero the normal matrix.
    f64 maxLin = 0.0;
    for (int col = 0; col < 3; ++col) {
        for (int row = 0; row < 3; ++row) {
            maxLin = std::max(maxLin, std::abs(worldMm.m[col * 4 + row]));
        }
    }
    f64 sign = 1.0;
    if (maxLin > 0.0) {
        const f64 invS = 1.0 / maxLin;
        Mat4d scaled = Mat4d::identity();
        for (int col = 0; col < 3; ++col) {
            for (int row = 0; row < 3; ++row) {
                scaled.m[col * 4 + row] = worldMm.m[col * 4 + row] * invS;
            }
        }
        const f64 sdet = scaled.determinant3x3();
        sign = (sdet > 0.0) ? 1.0 : (sdet < 0.0 ? -1.0 : 0.0);
    }

    bool posed = false;
    const Mat4d ident = Mat4d::identity();
    for (int k = 0; k < 16; ++k) {
        if (std::abs(worldMm.m[k] - ident.m[k]) > 1e-12) { posed = true; break; }
    }

    // 128-byte ObjectFrame layout matching index.html writePoseUniform:
    //   f[0..15]      = column-major f32 world matrix with origin subtracted from col 3
    //   f[16 + j*4+i] = inv[i*4 + j] * sign (j=0..2, i=0..2)
    //   u[19]         = packedSurfaceIsoColor
    //   u[28]         = (posed ? 1 : 0) | 2u
    //   u[29]         = splineGenerated ? 1u : 0u
    //   u[30]         = faceBasePlusOne
    //   u[31]         = splineHighlightActive ? 1u : 0u
    f32 f[32]{};
    for (int col = 0; col < 3; ++col) {
        f[col * 4 + 0] = static_cast<f32>(worldMm.m[col * 4 + 0]);
        f[col * 4 + 1] = static_cast<f32>(worldMm.m[col * 4 + 1]);
        f[col * 4 + 2] = static_cast<f32>(worldMm.m[col * 4 + 2]);
        f[col * 4 + 3] = 0.0f;
    }
    f[12] = static_cast<f32>(worldMm.m[12] - originMm[0]);
    f[13] = static_cast<f32>(worldMm.m[13] - originMm[1]);
    f[14] = static_cast<f32>(worldMm.m[14] - originMm[2]);
    f[15] = 1.0f;

    for (int j = 0; j < 3; ++j) {
        for (int i = 0; i < 3; ++i) {
            f[16 + j * 4 + i] = static_cast<f32>(inv.m[i * 4 + j] * sign);
        }
    }
    std::memcpy(outWords32, f, 128u);
    outWords32[19] = isoColorRgba8;
    outWords32[28] = (posed ? 1u : 0u) | 2u;
    outWords32[29] = splineGenerated ? 1u : 0u;
    outWords32[30] = faceBasePlusOne;
    outWords32[31] = splineHighlightActive ? 1u : 0u;
    return true;
}

bool resolvePickOccurrence(const EvaluatedOccurrence& occ,
                           std::span<const SceneNode> nodes,
                           PickResolution& out,
                           const Mat4d* sourceMeshWorldMm) noexcept {
    out = PickResolution{};
    const u32 n = static_cast<u32>(nodes.size());
    if ((occ.flags & kOccFromSymmetry) != 0u && occ.symmetrySourceSlot < n) {
        out.selectedSlot = occ.symmetrySourceSlot;
        out.isSymmetryOccurrence = true;
        if (sourceMeshWorldMm != nullptr) {
            const Mat4d occW = unpackNodeFrame(occ.worldMm);
            Mat4d invSrc{};
            if (isFiniteMat4(*sourceMeshWorldMm) && isFiniteMat4(occW) &&
                Mat4d::tryInverseAffine(*sourceMeshWorldMm, invSrc)) {
                const Mat4d conj = Mat4d::mulAffine(occW, invSrc);
                if (isFiniteMat4(conj)) {
                    out.sourceToOccMm = conj.packedAffine();
                    return true;
                }
            }
            return false;
        }
        out.sourceToOccMm = occ.symSourceToOccMm;
        return true;
    }
    if (occ.ownerSlot < n) {
        out.selectedSlot = occ.ownerSlot;
        out.isSymmetryOccurrence = false;
        out.sourceToOccMm = kIdentityPackedFrame;
        return true;
    }
    return false;
}

bool sliceReplicaDiagnostics(const Mat4d& ownerWorldMm,
                             std::span<const DiagCopyInput> inputs,
                             i64 offset,
                             i64 limit,
                             ReplicaDiagReport& out,
                             std::string* outError) {
    out = ReplicaDiagReport{};
    if (offset < 0 || limit < 0) {
        if (outError) *outError = "Replica offset and limit must be nonnegative";
        return false;
    }
    Mat4d invOwner{};
    const bool hasInv = isFiniteMat4(ownerWorldMm) && Mat4d::tryInverseAffine(ownerWorldMm, invOwner);
    const u64 uOffset = static_cast<u64>(offset);
    const u64 uLimit  = static_cast<u64>(limit);
    u64 directSeen = 0u;
    for (const auto& in : inputs) {
        if (!in.inOwnerScope) continue;
        ++out.occurrences;
        const Mat4d w = unpackNodeFrame(in.worldMm);
        if (w.determinant3x3() < 0.0) ++out.mirrored;
        if (!in.isDirectCopy) continue;
        const bool isCurve = (in.flags & kOccCurve) != 0u;
        const bool isVis   = (in.flags & kOccVisible) != 0u;
        ++out.count;
        if (isVis) ++out.visible;
        if (!isCurve) out.triangles += in.triangleCount;
        if (directSeen++ < uOffset) continue;
        if (out.copies.size() >= uLimit) continue;
        const Mat4d rel = hasInv ? Mat4d::mulAffine(invOwner, w) : w;
        DiagCopyRow row{};
        row.sourceSlot    = in.sourceSlot;
        row.vertexCount   = in.vertexCount;
        row.triangleCount = in.triangleCount;
        row.curve         = isCurve;
        row.visible       = isVis;
        row.matrixMm      = rel.packedAffine();
        row.worldMm       = in.worldMm;
        out.copies.push_back(row);
    }
    return true;
}

const char* evalErrorMessage(EvalStatus status, u32 errorCode) noexcept {
    switch (errorCode) {
        case kErrInstanceMissingSource: return "Instance requires an independent source";
        case kErrClonerMissingSource:   return "Object Cloner requires an independent source";
        case kErrDependencyCycle:       return "Instance dependency cycle";
        case kErrNonFiniteTransform:    return "Cloner occurrence transform is not finite";
        case kErrArrayLengthCap:        return "Cloner placements exceed the JavaScript array length";
        case kErrFaceIdCap:             return "Native occurrence faces exceed 32-bit viewport IDs";
        case kErrMemoryCap:             return "Cloner placements exceed available memory or 32-bit viewport IDs";
        case kErrRadialCoordNonFinite:  return "Cloner radial placement coordinates are not finite";
        case kErrMatrixCoordNonFinite:  return "Cloner matrix placement coordinates are not finite";
        case kErrSplineStepInvalid:     return "Cloner spline Step must be finite and positive and Offset finite";
        case kErrSurfaceMissing:        return "Object Cloner requires a spline or surface";
        case kErrInvalidSpec:           return "Invalid replica generator specification";
        default: break;
    }
    switch (status) {
        case EvalStatus::Ok:                 return "";
        case EvalStatus::Disabled:           return "";
        case EvalStatus::MissingSource:      return "Instance requires an independent source";
        case EvalStatus::DependencyCycle:    return "Instance dependency cycle";
        case EvalStatus::NonFiniteTransform: return "Cloner occurrence transform is not finite";
        case EvalStatus::CapacityOverflow:   return "Cloner placements exceed available memory or 32-bit viewport IDs";
        case EvalStatus::SurfaceNotReady:    return "Object Cloner needs a nondegenerate surface";
    }
    return "Generator evaluation failed";
}

} // namespace frame::editor::replica
