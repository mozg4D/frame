#include "editor/replica_graph.hpp"
#include "editor/profile.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace frame::editor::replica {

namespace {

constexpr u32 kErrNone                   = 0u;
constexpr u32 kErrArrayLengthCap         = 5u;
constexpr u32 kErrFaceIdCap              = 6u;
constexpr u32 kErrRadialCoordNonFinite   = 8u;
constexpr u32 kErrMatrixCoordNonFinite   = 9u;
constexpr u32 kErrInvalidSpec            = 12u;

inline bool isReplicaKind(EntityKind k) noexcept {
    return k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner;
}

inline Mat4d unpackNodeFrame(const PackedFrame& pf) noexcept {
    return Mat4d::unpackAffine(pf.data());
}

inline Mat4d makeMirrorAxisMatrix(u8 axis, f64 offsetMm) noexcept {
    Mat4d m = Mat4d::identity();
    if (axis < 3u) {
        m.m[axis * 5u] = -1.0;
        m.m[12u + axis] = 2.0 * offsetMm;
    }
    return m;
}

} // namespace

bool objectRelativeFrame(std::span<const SceneNode> nodes, u32 source, u32 target, Mat4d& out,
                         std::span<u8> requestedWorlds) {
    const auto parent = [&](u32 slot) {
        const u32 p = nodes[slot].parent;
        return p < nodes.size() && nodes[p].kind == EntityKind::Cloner ? kNone : p;
    };
    const auto local = [&](u32 slot, bool& constrained) {
        const auto& node = nodes[slot];
        constrained = (node.flags & kConstrainedPose) || node.kind == EntityKind::Camera;
        return unpackNodeFrame(node.localMm);
    };
    const auto worlds = [&](Mat4d& from, Mat4d& to) {
        bool ready = true;
        for (const auto slot : {source, target}) {
            if (slot == kNone || !(nodes[slot].flags & kDeferredWorld)) continue;
            if (slot < requestedWorlds.size()) requestedWorlds[slot] = 1;
            ready = false;
        }
        if (!ready) return false;
        from = source == kNone ? Mat4d::identity() : unpackNodeFrame(nodes[source].worldMm);
        to = target == kNone ? Mat4d::identity() : unpackNodeFrame(nodes[target].worldMm);
        return true;
    };
    return solveRelativeFrame(static_cast<u32>(nodes.size()), source, target, out, parent, local, worlds);
}

bool splineOccurrenceFrame(std::span<const SceneNode> nodes, u32 source, u32 target,
                           std::span<const u32> instances, Mat4d& out,
                           std::span<u8> requestedWorlds) {
    const auto relative = [&](u32 from, u32 to, Mat4d& m) {
        return objectRelativeFrame(nodes, from, to, m, requestedWorlds);
    };
    const auto link = [&](size_t i, u32& ref, Mat4d& pivot) {
        if (instances[i] >= nodes.size()) return false;
        ref = nodes[instances[i]].sourceSlot;
        if (ref >= nodes.size()) return false;
        pivot = unpackNodeFrame(nodes[ref].pivotMm);
        return true;
    };
    return solveInstanceFrames(source, target, instances, out, relative, link);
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
    outErrorCode = kErrInvalidSpec;
    return EvalStatus::CapacityOverflow;
}

bool checkReplicaLayout(ReplicaLayout& layout, const ReplicaLayout& addition, u32& error) noexcept {
    if (layout.meshes > kMaxArrayLen || addition.meshes > kMaxArrayLen - layout.meshes ||
        layout.curves > kMaxArrayLen || addition.curves > kMaxArrayLen - layout.curves) {
        error = kErrArrayLengthCap;
        return false;
    }
    if (layout.faces > kMaxFaceId || addition.faces > kMaxFaceId - layout.faces) {
        error = kErrFaceIdCap;
        return false;
    }
    layout.meshes += addition.meshes;
    layout.curves += addition.curves;
    layout.faces += addition.faces;
    error = kErrNone;
    return true;
}

bool planReplicaFamily(ReplicaLayout& layout, const ReplicaLayout& family,
                       u32 count, u32 first, u32 stride, u32& error) noexcept {
    if (first >= stride) { error = kErrInvalidSpec; return false; }
    if (first >= count) { error = kErrNone; return true; }
    const u64 copies = 1u + (count - 1u - first) / stride;
    if (family.meshes > kMaxArrayLen || family.curves > kMaxArrayLen) {
        error = kErrArrayLengthCap;
        return false;
    }
    if (family.faces > kMaxFaceId) { error = kErrFaceIdCap; return false; }
    return checkReplicaLayout(layout, {copies * family.meshes, copies * family.curves, copies * family.faces}, error);
}

bool computeDirtyReplicaClosure(std::span<const DirtyNode> nodes,
                                const DirtyClosureRequest& req,
                                std::vector<u32>& outDirtyReplicaOwners) {
    outDirtyReplicaOwners.clear();
    const u32 n = static_cast<u32>(nodes.size());
    const bool shape = !req.firstPatch.empty();
    const bool visibilityOnly = !shape && req.changedTransformSlots.empty();
    if (shape && (req.firstPatch.size() != n || !req.changedTransformSlots.empty() ||
                  !req.changedVisibilitySlots.empty())) return false;
    const auto scope = req.scope;
    if (!scope.empty() && scope.size() != n) return false;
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
        return std::span<const u32>(childIds).subspan(childOffsets[slot], childOffsets[slot + 1u] - childOffsets[slot]);
    };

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
    directSeeds.reserve(std::min<size_t>(n, req.changedTransformSlots.size() + req.changedVisibilitySlots.size() + req.changedShapes.size()));
    std::vector<u32> sub;
    auto seedDown = [&](std::span<const u32> seeds, u8 childBit) {
        for (u32 s : seeds) {
            if (s >= n) continue;
            if (!affected[s]) directSeeds.push_back(s);
            if (!(affected[s] & childBit)) sub.push_back(s);
            affected[s] |= 1u;
        }
        while (!sub.empty()) {
            const u32 cur = sub.back();
            sub.pop_back();
            for (u32 ch : childrenOf(cur)) {
                if (affected[ch] & childBit) continue;
                if (!affected[ch]) directSeeds.push_back(ch);
                affected[ch] |= childBit;
                sub.push_back(ch);
            }
        }
    };
    seedDown(req.changedTransformSlots, 1u);
    seedDown(req.changedVisibilitySlots, 4u);
    if (!scope.empty()) {
        // Capture authored changes before references propagate to generators.
        std::fill(scope.begin(), scope.end(), u8{0});
        for (const u32 s : directSeeds) scope[s] = 1u;
        for (const u32 s : req.changedVisibilitySlots) {
            if (s >= n) continue;
            for (u32 p = nodes[s].parent; p < n && !(scope[p] & 2u); p = nodes[p].parent)
                scope[p] |= 2u;
        }
    }

    const bool pose = !req.changedTransformSlots.empty() && !scope.empty();
    if (shape || pose) {
        std::fill(req.firstPatch.begin(), req.firstPatch.end(), kNone);
        const auto seed = [&](u32 slot, u8 bit) {
            if (!affected[slot]) directSeeds.push_back(slot);
            affected[slot] = 1;
            if (!scope.empty()) scope[slot] |= bit;
        };
        for (u32 slot : req.changedShapes) {
            if (slot >= n) return false;
            seed(slot, 1);
        }
        auto read = [&](u32 slot) -> ProfileNode {
            const auto& row = nodes[slot];
            const auto source = !row.disabled && row.sourceSlot < n ? row.sourceSlot : kNone;
            return profileInput(row.kind, source, childrenOf(slot));
        };
        for (u32 g = 0; g < n; ++g) {
            const auto& row = nodes[g];
            if (!profileGenerator(row.kind)) continue;
            // A whole moving owner can change the lathe pivot. Otherwise
            // consult only frames reachable along a real input path.
            if (pose && affected[g]) {
                scope[g] |= 8;
                continue;
            }
            if (!visitProfileDependencies(row.kind, childrenOf(g), read, [&](u32 slot, ProfileChange input) {
                if (pose) {
                    if (affected[slot]) scope[g] |= 8;
                    return;
                }
                if (input != ProfileChange::Geometry) return;
                if (affected[slot]) seed(g, 8);
                if (row.kind == EntityKind::SplinePatch && !row.disabled && req.firstPatch[slot] == kNone)
                    req.firstPatch[slot] = g;
            })) return false;
        }
        if (directSeeds.empty()) return true;
    }

    // Build reverse sourceSlot -> dependent owner adjacency in O(N).
    std::vector<u32> revOffsets(static_cast<size_t>(n) + 1u, 0u);
    for (u32 i = 0u; i < n; ++i) {
        const u32 src = nodes[i].sourceSlot;
        if (src < n && (nodes[i].kind == EntityKind::Instance || nodes[i].kind == EntityKind::Cloner)) {
            ++revOffsets[src + 1u];
        }
    }
    for (u32 i = 0u; i < n; ++i) revOffsets[i + 1u] += revOffsets[i];
    std::vector<u32> revEdges(revOffsets.back());
    {
        std::vector<u32> cursor = revOffsets;
        for (u32 i = 0u; i < n; ++i) {
            const u32 src = nodes[i].sourceSlot;
            if (src < n && (nodes[i].kind == EntityKind::Instance || nodes[i].kind == EntityKind::Cloner)) {
                revEdges[cursor[src]++] = i;
            }
        }
    }

    if (visibilityOnly && revEdges.empty() &&
        std::none_of(nodes.begin(), nodes.end(), [](const auto& n) { return n.kind == EntityKind::Cloner; }))
        return true;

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
        if (shape || pose) {
            const auto k = nodes[cur].kind;
            if (!scope.empty() && (k == EntityKind::Boolean || k == EntityKind::Unite)) scope[cur] |= 16;
            if (shape && isReplicaKind(k)) dirtyReplica[cur] = 1;
        }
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
            const bool isObjCloner = (nodes[dep].kind == EntityKind::Cloner);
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
                if (nodes[p].kind == EntityKind::Symmetry || nodes[p].kind == EntityKind::Cloner) {
                    if (!visibilityOnly) {
                        dirtyReplica[p] = 1u;
                    } else if (nodes[p].kind == EntityKind::Cloner && childrenOf(p).size() > 1u &&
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
        if (!dirtyReplica[i]) continue;
        if (!scope.empty()) scope[i] |= 4u;
        outDirtyReplicaOwners.push_back(i);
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
    if (!originMm || !outWords32 || !worldMm.finite() ||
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

bool resolvePickOccurrence(u32 owner, u32 symmetrySource, const Mat4d& occurrenceOrReflection,
                           const Mat4d* sourceWorld, PickResolution& out) noexcept {
    out.isSymmetryOccurrence = symmetrySource != kNone;
    out.selectedSlot = out.isSymmetryOccurrence ? symmetrySource : owner;
    if (!out.isSymmetryOccurrence) {
        out.sourceToOccurrence = Mat4d::identity();
        return owner != kNone;
    }
    if (!occurrenceOrReflection.finite()) return false;
    if (sourceWorld) {
        Mat4d inverse;
        if (!sourceWorld->finite() || !Mat4d::tryInverseAffine(*sourceWorld, inverse)) return false;
        out.sourceToOccurrence = Mat4d::mulAffine(occurrenceOrReflection, inverse);
        return out.sourceToOccurrence.finite();
    }
    out.sourceToOccurrence = occurrenceOrReflection;
    return true;
}

void ReplicaDiagReport::append(bool direct, u32 flags, Guid128 source, u32 vertices, u32 faces,
                               const Mat4d& worldMm, const Mat4d& frame, bool ownerInverse) {
    ++occurrences;
    if (worldMm.determinant3x3() < 0) ++mirrored;
    if (!direct) return;
    const bool isCurve = (flags & kOccCurve) != 0u;
    const bool isVisible = (flags & kOccVisible) != 0u;
    visible += isVisible;
    if (!isCurve) triangles += faces;
    if (count++ < offset || copies.size() >= requested) return;
    const auto local = ownerInverse ? Mat4d::mulAffine(frame, worldMm) : frame;
    copies.push_back({source, vertices, faces, isCurve, isVisible, local.packedAffine(), worldMm.packedAffine()});
}

const char* evalErrorMessage(EvalStatus status, u32 errorCode) noexcept {
    switch (errorCode) {
        case kErrArrayLengthCap:        return "Cloner placements exceed the JavaScript array length";
        case kErrFaceIdCap:             return "Native occurrence faces exceed 32-bit viewport IDs";
        case kErrRadialCoordNonFinite:  return "Cloner radial placement coordinates are not finite";
        case kErrMatrixCoordNonFinite:  return "Cloner matrix placement coordinates are not finite";
        case kErrInvalidSpec:           return "Invalid replica generator specification";
        default: break;
    }
    return status == EvalStatus::Ok ? "" : "Cloner placements exceed available memory or 32-bit viewport IDs";
}

} // namespace frame::editor::replica
