#include "editor/convert_edit.hpp"

#include "editor/delete_edit.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace frame::editor::convert {
namespace {

bool isFiniteFrame(const PackedFrame& f) noexcept {
    for (f64 v : f) {
        if (!std::isfinite(v)) return false;
    }
    return true;
}

bool isFiniteVec3(const Vec3d& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

// Validate parent indices and check for parent cycles iteratively in O(N).
bool validateParentGraph(std::span<const SceneNode> nodes) {
    if (nodes.size() >= static_cast<size_t>(kInvalidU32)) return false;
    const u32 n = static_cast<u32>(nodes.size());
    for (u32 i = 0u; i < n; ++i) {
        if (nodes[i].parent != kInvalidU32 && nodes[i].parent >= n) return false;
    }
    std::vector<u8> state(n, 0u); // 0 = unvisited, 1 = visiting, 2 = done
    std::vector<u32> chain;
    for (u32 i = 0u; i < n; ++i) {
        if (state[i] != 0u) continue;
        chain.clear();
        u32 cur = i;
        while (cur != kInvalidU32 && state[cur] == 0u) {
            state[cur] = 1u;
            chain.push_back(cur);
            cur = nodes[cur].parent;
        }
        if (cur != kInvalidU32 && state[cur] == 1u) return false; // cycle!
        for (u32 s : chain) state[s] = 2u;
    }
    return true;
}

bool hasEnabledDescendantError(std::span<const SceneNode> nodes,
                               const std::vector<std::vector<u32>>& children,
                               u32 rootSlot) {
    const u32 n = static_cast<u32>(nodes.size());
    std::vector<u32> stack = children[rootSlot];
    std::vector<u8> visited(n, 0u);
    while (!stack.empty()) {
        const u32 cur = stack.back();
        stack.pop_back();
        if (visited[cur]) continue;
        visited[cur] = 1u;
        if ((nodes[cur].flags & kFlagEnabled) == 0u) continue;
        if ((nodes[cur].flags & kFlagHasBuildError) != 0u) return true;
        for (u32 ch : children[cur]) {
            if (!visited[ch]) stack.push_back(ch);
        }
    }
    return false;
}

void buildChildrenLists(std::span<const SceneNode> nodes, std::vector<std::vector<u32>>& children) {
    const u32 n = static_cast<u32>(nodes.size());
    children.assign(n, {});
    for (u32 i = 0u; i < n; ++i) {
        const u32 p = nodes[i].parent;
        if (p != kInvalidU32 && p < n) children[p].push_back(i);
    }
    for (auto& list : children) {
        if (list.size() > 1u) {
            std::stable_sort(list.begin(), list.end(), [&](u32 a, u32 b) {
                if (nodes[a].order != nodes[b].order) return nodes[a].order < nodes[b].order;
                return a < b;
            });
        }
    }
}

void collectDescendantsIterative(u32 root,
                                 const std::vector<std::vector<u32>>& children,
                                 std::vector<u8>& mask,
                                 std::vector<u32>* outQueue = nullptr) {
    std::vector<u32> stack;
    stack.reserve(children[root].size());
    for (u32 c : children[root]) stack.push_back(c);
    while (!stack.empty()) {
        const u32 cur = stack.back();
        stack.pop_back();
        if (mask[cur]) continue;
        mask[cur] = 1u;
        if (outQueue) outQueue->push_back(cur);
        for (u32 ch : children[cur]) {
            if (!mask[ch]) stack.push_back(ch);
        }
    }
}

} // namespace

ConvertAction classifyConvert(ConvertKind kind, u32 flags, bool allowPlainMeshRecognize) noexcept {
    if ((flags & kFlagHasBuildError) != 0u) return ConvertAction::RejectError;
    switch (kind) {
    case ConvertKind::ParamSpline:
        return ConvertAction::ParamSplineToSpline;
    case ConvertKind::ParamSolid:
    case ConvertKind::Extrude:
    case ConvertKind::Lathe:
    case ConvertKind::Sweep:
        return ConvertAction::SolidOrProfileToPatch;
    case ConvertKind::SplinePatch:
        return ConvertAction::PatchToMesh;
    case ConvertKind::Boolean:
        if ((flags & kFlagHasMesh) != 0u) return ConvertAction::BooleanToMesh;
        if ((flags & kFlagHasSpline) != 0u) return ConvertAction::BooleanToSpline;
        return ConvertAction::NoOp;
    case ConvertKind::Unite:
        return ConvertAction::UniteToMesh;
    case ConvertKind::Plant:
    case ConvertKind::StockAsset:
        return ConvertAction::AssetToMesh;
    case ConvertKind::Instance:
        return ConvertAction::UnpackInstance;
    case ConvertKind::Group:
    case ConvertKind::Cloner:
    case ConvertKind::Symmetry:
        return ConvertAction::BakeReplicaGroup;
    case ConvertKind::Mesh:
        if ((flags & kFlagHasQuadPatch) != 0u) return ConvertAction::QuadPatchToPatch;
        return allowPlainMeshRecognize ? ConvertAction::MeshToPatch : ConvertAction::Unsupported;
    case ConvertKind::Spline:
        return ConvertAction::NoOp;
    case ConvertKind::Light:
    case ConvertKind::Camera:
    case ConvertKind::Target:
    case ConvertKind::Unknown:
    default:
        return ConvertAction::Unsupported;
    }
}

bool isConnectableKind(ConvertKind kind) noexcept {
    switch (kind) {
    case ConvertKind::Group:
    case ConvertKind::Mesh:
    case ConvertKind::Instance:
    case ConvertKind::Symmetry:
    case ConvertKind::Cloner:
    case ConvertKind::Spline:
    case ConvertKind::Extrude:
    case ConvertKind::Lathe:
    case ConvertKind::Sweep:
    case ConvertKind::Boolean:
    case ConvertKind::SplinePatch:
    case ConvertKind::Unite:
    case ConvertKind::ParamSolid:
    case ConvertKind::ParamSpline:
    case ConvertKind::Plant:
    case ConvertKind::StockAsset:
        return true;
    case ConvertKind::Light:
    case ConvertKind::Camera:
    case ConvertKind::Target:
    case ConvertKind::Unknown:
    default:
        return false;
    }
}

Status planConsumedCleanup(std::span<const SceneNode> nodes,
                           std::span<const RefEdge> refs,
                           std::span<const u32> consumedSlots,
                           std::span<const u32> soloLiveSlots,
                           const CleanupOptions& options,
                           CleanupPlan& out) {
    out = {};
    const u32 n = static_cast<u32>(nodes.size());
    if (options.ownerSlot != kInvalidU32 && options.ownerSlot >= n) return Status::InvalidInput;
    if (options.liftExternalDestSlot != kInvalidU32 && options.liftExternalDestSlot >= n) return Status::InvalidInput;
    if (options.liftNestedDestSlot != kInvalidU32 && options.liftNestedDestSlot >= n) return Status::InvalidInput;
    if (!validateParentGraph(nodes)) return Status::InvalidInput;
    for (u32 s : consumedSlots) {
        if (s >= n) return Status::InvalidInput;
    }
    for (u32 s : soloLiveSlots) {
        if (s >= n) return Status::InvalidInput;
    }

    std::vector<std::vector<u32>> children;
    buildChildrenLists(nodes, children);

    // 1. Determine candidate removal mask.
    std::vector<u8> candidateMask(n, 0u);
    if (options.removeAllDescendants && options.ownerSlot != kInvalidU32) {
        if (options.includeOwnerInDelete) candidateMask[options.ownerSlot] = 1u;
        collectDescendantsIterative(options.ownerSlot, children, candidateMask);
    } else {
        for (u32 s : consumedSlots) {
            if (!candidateMask[s]) {
                candidateMask[s] = 1u;
                if (options.expandConsumedSubtrees) {
                    collectDescendantsIterative(s, children, candidateMask);
                }
            }
        }
        if (options.includeOwnerInDelete && options.ownerSlot != kInvalidU32) {
            candidateMask[options.ownerSlot] = 1u;
        }
    }

    // 2. Build outgoing reference adjacency for O(N + E) transitive closure.
    std::vector<std::vector<u32>> outRefs(n);
    for (const RefEdge& r : refs) {
        if (r.ownerSlot < n && r.targetSlot < n) {
            outRefs[r.ownerSlot].push_back(r.targetSlot);
        }
    }

    // 3. Iterative transitive external-reference preservation closure.
    //    Any candidate targeted by a surviving outside node (excluding the converting
    //    generator owner itself when it is being baked) is preserved along with its
    //    candidate subtree and any candidate targets transitively referenced by them.
    out.keepExternalMask.assign(n, 0u);
    std::vector<u32> keepQueue;
    for (const RefEdge& r : refs) {
        if (r.ownerSlot >= n || r.targetSlot >= n) continue;
        if (candidateMask[r.ownerSlot]) continue;
        if (options.ownerSlot != kInvalidU32 && r.ownerSlot == options.ownerSlot) continue;
        if (candidateMask[r.targetSlot] && !out.keepExternalMask[r.targetSlot]) {
            out.keepExternalMask[r.targetSlot] = 1u;
            keepQueue.push_back(r.targetSlot);
        }
    }

    size_t head = 0u;
    std::vector<u8> subVisited(n, 0u);
    while (head < keepQueue.size()) {
        const u32 cur = keepQueue[head++];
        // Keep all descendants of `cur` that were removal candidates in strict O(N + E).
        if (!subVisited[cur]) {
            subVisited[cur] = 1u;
            std::vector<u32> subStack = children[cur];
            while (!subStack.empty()) {
                const u32 ch = subStack.back();
                subStack.pop_back();
                if (subVisited[ch]) continue;
                subVisited[ch] = 1u;
                if (candidateMask[ch] && !out.keepExternalMask[ch]) {
                    out.keepExternalMask[ch] = 1u;
                    keepQueue.push_back(ch);
                }
                for (u32 gc : children[ch]) {
                    if (!subVisited[gc]) subStack.push_back(gc);
                }
            }
        }
        // Keep any removal candidate transitively referenced by `cur`.
        for (u32 target : outRefs[cur]) {
            if (candidateMask[target] && !out.keepExternalMask[target]) {
                out.keepExternalMask[target] = 1u;
                keepQueue.push_back(target);
            }
        }
    }

    // 4. Final destruction mask: candidates minus externally preserved nodes.
    std::vector<u8> destroyMask(n, 0u);
    std::vector<u32> destroySlots;
    for (u32 i = 0u; i < n; ++i) {
        if (candidateMask[i] && !out.keepExternalMask[i]) {
            destroyMask[i] = 1u;
            destroySlots.push_back(i);
        }
    }

    // 5. Compute lift ops (reparent before deletion, preserving world frames).
    std::vector<u8> lifted(n, 0u);
    auto emitLift = [&](u32 slot, u32 destParent) {
        if (lifted[slot] || destroyMask[slot]) return;
        // Guard against lifting onto a node slated for destruction; walk up to surviving ancestor.
        u32 safeDest = destParent;
        while (safeDest != kInvalidU32 && destroyMask[safeDest]) {
            safeDest = nodes[safeDest].parent;
        }
        // Guard against self or descendant cycle after walking up safeDest.
        for (u32 anc = safeDest; anc != kInvalidU32; anc = nodes[anc].parent) {
            if (anc == slot) {
                safeDest = kInvalidU32;
                break;
            }
        }
        if (nodes[slot].parent == safeDest) return;
        lifted[slot] = 1u;
        out.liftOps.push_back({slot, safeDest, true});
    };

    // 5a. Top-level externally preserved nodes lifted out to liftExternalDestSlot.
    for (u32 i = 0u; i < n; ++i) {
        if (!out.keepExternalMask[i]) continue;
        const u32 p = nodes[i].parent;
        const bool parentRemovedOrOwner =
            (p != kInvalidU32 && destroyMask[p]) ||
            (!options.includeOwnerInDelete && options.ownerSlot != kInvalidU32 && p == options.ownerSlot);
        if (parentRemovedOrOwner) {
            emitLift(i, options.liftExternalDestSlot);
        }
    }

    // 5b. Non-consumed direct children of ownerSlot (profile generators).
    if (options.liftNonConsumedDirectChildren && options.ownerSlot != kInvalidU32) {
        for (u32 ch : children[options.ownerSlot]) {
            if (!candidateMask[ch]) {
                emitLift(ch, options.liftExternalDestSlot);
            }
        }
    }

    // 5c. Surviving non-candidate children whose parent is being destroyed.
    for (u32 i = 0u; i < n; ++i) {
        if (candidateMask[i]) continue;
        const u32 p = nodes[i].parent;
        if (p != kInvalidU32 && destroyMask[p]) {
            emitLift(i, options.liftNestedDestSlot);
        }
    }

    // 6. Strict post-order deletion & C-26 Solo exit via shared del::planDelete.
    if (!destroySlots.empty()) {
        std::vector<del::DeleteNode> delNodes(n);
        for (u32 i = 0u; i < n; ++i) {
            delNodes[i] = {nodes[i].parent, nodes[i].order};
        }
        del::DeletePlan delPlan{};
        del::DeleteOptions delOpts{};
        delOpts.deleteSubtrees = false;
        delOpts.soloActive     = options.soloActive;
        const auto dst = del::planDelete(delNodes, destroySlots, {}, kInvalidU32, soloLiveSlots, delOpts, delPlan);
        if (dst != del::Status::Ok && dst != del::Status::NoOp) return Status::InvalidInput;
        out.deleteOrder = std::move(delPlan.deleteOrder);
        out.soloExited  = delPlan.soloExited;
    }

    // 7. Surviving active Target owners aiming at any destroyed slot must freeze before delete.
    std::vector<u8> freezeMask(n, 0u);
    for (const RefEdge& r : refs) {
        if (r.kind != RefKind::Target) continue;
        if (r.ownerSlot >= n || r.targetSlot >= n) continue;
        if (destroyMask[r.ownerSlot] || !destroyMask[r.targetSlot]) continue;
        if (nodes[r.ownerSlot].kind != ConvertKind::Target) continue;
        if ((nodes[r.ownerSlot].flags & kFlagEnabled) == 0u) continue;
        freezeMask[r.ownerSlot] = 1u;
    }
    for (u32 i = 0u; i < n; ++i) {
        if (freezeMask[i]) out.targetFreezeSlots.push_back(i);
    }

    return Status::Ok;
}

Status planConvert(std::span<const SceneNode> nodes,
                   std::span<const RefEdge> refs,
                   u32 targetSlot,
                   std::span<const u32> consumedSlots,
                   std::span<const u32> soloLiveSlots,
                   const CleanupOptions& cleanupOptions,
                   bool allowPlainMeshRecognize,
                   ConvertPlan& out) {
    out = {};
    const u32 n = static_cast<u32>(nodes.size());
    if (targetSlot >= n) return Status::InvalidInput;
    if (!validateParentGraph(nodes)) return Status::InvalidInput;

    const SceneNode& target = nodes[targetSlot];
    out.action = classifyConvert(target.kind, target.flags, allowPlainMeshRecognize);
    if (out.action == ConvertAction::Unsupported) return Status::Unsupported;
    if (out.action == ConvertAction::RejectError) return Status::RejectError;
    if (out.action == ConvertAction::RejectMorph) return Status::RejectMorph;

    // For replica-group bakes (Group / Cloner / Symmetry), reject if any enabled
    // descendant carries an active fileError/splineError (matching PWA bakeCloner).
    if (out.action == ConvertAction::BakeReplicaGroup) {
        std::vector<std::vector<u32>> children;
        buildChildrenLists(nodes, children);
        if (hasEnabledDescendantError(nodes, children, targetSlot)) {
            out.action = ConvertAction::RejectError;
            return Status::RejectError;
        }
    }

    if (out.action == ConvertAction::NoOp) return Status::NoOp;

    CleanupOptions opts = cleanupOptions;
    if (opts.ownerSlot == kInvalidU32) opts.ownerSlot = targetSlot;
    return planConsumedCleanup(nodes, refs, consumedSlots, soloLiveSlots, opts, out.cleanup);
}

Status planConnect(std::span<const SceneNode> nodes,
                   std::span<const u32> requestedSlots,
                   ConnectPlan& out) {
    out = {};
    const u32 n = static_cast<u32>(nodes.size());
    if (requestedSlots.empty()) return Status::InvalidInput;
    if (!validateParentGraph(nodes)) return Status::InvalidInput;

    // Validate all requested slots and deduplicate before building the antichain.
    std::vector<u8> reqMask(n, 0u);
    std::vector<u32> uniqueReq;
    uniqueReq.reserve(requestedSlots.size());
    for (u32 s : requestedSlots) {
        if (s >= n) return Status::InvalidInput;
        if (!reqMask[s]) {
            reqMask[s] = 1u;
            uniqueReq.push_back(s);
        }
    }

    // Filter to top-level antichain roots preserving first-seen request order.
    out.roots.reserve(uniqueReq.size());
    for (u32 s : uniqueReq) {
        bool hasReqAncestor = false;
        for (u32 p = nodes[s].parent; p != kInvalidU32; p = nodes[p].parent) {
            if (reqMask[p]) {
                hasReqAncestor = true;
                break;
            }
        }
        if (!hasReqAncestor) out.roots.push_back(s);
    }
    if (out.roots.empty()) return Status::InvalidInput;

    // Check connectable kinds and build errors on the top-level roots (allows selecting
    // a Group alongside its non-connectable descendants such as a Camera or Light).
    std::vector<std::vector<u32>> children;
    bool builtChildren = false;
    for (u32 r : out.roots) {
        if (!isConnectableKind(nodes[r].kind)) return Status::Unsupported;
        if ((nodes[r].flags & kFlagHasBuildError) != 0u) return Status::RejectError;
        if (nodes[r].kind == ConvertKind::Group || nodes[r].kind == ConvertKind::Cloner ||
            nodes[r].kind == ConvertKind::Symmetry) {
            if (!builtChildren) {
                buildChildrenLists(nodes, children);
                builtChildren = true;
            }
            if (hasEnabledDescendantError(nodes, children, r)) return Status::RejectError;
        }
    }

    out.allInstances = std::all_of(out.roots.begin(), out.roots.end(), [&](u32 r) {
        return nodes[r].kind == ConvertKind::Instance;
    });

    // Partition roots into immediate per-root actions and compatible merge buckets
    // in exact first-seen family order (matching PWA connectObjectsNow).
    enum class Family : u8 { Spline = 0u, Mesh = 1u, Patch = 2u };
    std::vector<Family> familyOrder;
    std::vector<u32> buckets[3];
    auto addBucket = [&](Family f, u32 slot) {
        const size_t idx = static_cast<size_t>(f);
        if (buckets[idx].empty()) familyOrder.push_back(f);
        buckets[idx].push_back(slot);
    };

    for (u32 r : out.roots) {
        const SceneNode& node = nodes[r];
        if ((node.flags & kFlagHasBuildError) != 0u) return Status::RejectError;
        switch (node.kind) {
        case ConvertKind::Instance:
            out.steps.push_back({ConnectStepKind::UnpackInstance, ConvertAction::UnpackInstance, {r}});
            break;
        case ConvertKind::Group:
        case ConvertKind::Cloner:
        case ConvertKind::Symmetry:
            out.steps.push_back({ConnectStepKind::ConnectReplicaGroup, ConvertAction::BakeReplicaGroup, {r}});
            break;
        case ConvertKind::Mesh:
            if ((node.flags & kFlagHasQuadPatch) != 0u) {
                out.steps.push_back({ConnectStepKind::QuadPatchToPatch, ConvertAction::QuadPatchToPatch, {r}});
            } else {
                addBucket(Family::Mesh, r);
            }
            break;
        case ConvertKind::Spline:
        case ConvertKind::ParamSpline:
            addBucket(Family::Spline, r);
            break;
        case ConvertKind::SplinePatch:
            addBucket(Family::Patch, r);
            break;
        default: {
            const ConvertAction act = classifyConvert(node.kind, node.flags, false);
            if (act == ConvertAction::Unsupported) return Status::Unsupported;
            if (act == ConvertAction::RejectError) return Status::RejectError;
            out.steps.push_back({ConnectStepKind::ConvertSingle, act, {r}});
            break;
        }
        }
    }

    for (Family f : familyOrder) {
        const auto& list = buckets[static_cast<size_t>(f)];
        if (list.size() == 1u) {
            const u32 s = list[0];
            if (f == Family::Mesh) {
                out.steps.push_back({ConnectStepKind::PassThroughMesh, ConvertAction::NoOp, {s}});
            } else {
                const ConvertAction act = classifyConvert(nodes[s].kind, nodes[s].flags, false);
                out.steps.push_back({ConnectStepKind::ConvertSingle, act, {s}});
            }
        } else {
            // Multi-item topology merge rejects Morph tags on any operand.
            for (u32 s : list) {
                if ((nodes[s].flags & kFlagHasMorphTag) != 0u) return Status::RejectMorph;
            }
            const ConnectStepKind sk = (f == Family::Spline) ? ConnectStepKind::MergeSplines
                                     : (f == Family::Mesh)   ? ConnectStepKind::MergeMeshes
                                                             : ConnectStepKind::MergePatches;
            out.steps.push_back({sk, ConvertAction::NoOp, list});
        }
    }

    return Status::Ok;
}

Status bakeLocalOriginFrame(const PackedFrame& ownerLocalMm,
                            const PackedFrame& ownerPivotMm,
                            const Vec3d& localOriginMm,
                            std::span<const PackedFrame> childLocalsMm,
                            LocalOriginBakeResult& out) {
    out = {};
    if (!isFiniteFrame(ownerLocalMm) || !isFiniteFrame(ownerPivotMm) || !isFiniteVec3(localOriginMm)) {
        return Status::InvalidInput;
    }
    for (const PackedFrame& cf : childLocalsMm) {
        if (!isFiniteFrame(cf)) return Status::InvalidInput;
    }

    // afterLocal = ownerLocal * T(origin)
    // Linear 3x3 is unchanged; translation shifts by L * origin.
    out.ownerLocalMm = ownerLocalMm;
    out.ownerLocalMm[9]  += ownerLocalMm[0] * localOriginMm.x + ownerLocalMm[3] * localOriginMm.y + ownerLocalMm[6] * localOriginMm.z;
    out.ownerLocalMm[10] += ownerLocalMm[1] * localOriginMm.x + ownerLocalMm[4] * localOriginMm.y + ownerLocalMm[7] * localOriginMm.z;
    out.ownerLocalMm[11] += ownerLocalMm[2] * localOriginMm.x + ownerLocalMm[5] * localOriginMm.y + ownerLocalMm[8] * localOriginMm.z;

    // afterPivot = T(-origin) * ownerPivot
    // Linear 3x3 is unchanged; translation shifts by -origin.
    out.ownerPivotMm = ownerPivotMm;
    out.ownerPivotMm[9]  -= localOriginMm.x;
    out.ownerPivotMm[10] -= localOriginMm.y;
    out.ownerPivotMm[11] -= localOriginMm.z;

    if (!isFiniteFrame(out.ownerLocalMm) || !isFiniteFrame(out.ownerPivotMm)) {
        out = {};
        return Status::InvalidInput;
    }

    out.childLocalsMm.resize(childLocalsMm.size());
    for (size_t i = 0u; i < childLocalsMm.size(); ++i) {
        PackedFrame cf = childLocalsMm[i];
        cf[9]  -= localOriginMm.x;
        cf[10] -= localOriginMm.y;
        cf[11] -= localOriginMm.z;
        if (!isFiniteFrame(cf)) {
            out = {};
            return Status::InvalidInput;
        }
        out.childLocalsMm[i] = cf;
    }

    return Status::Ok;
}

const char* statusCode(Status st) noexcept {
    switch (st) {
    case Status::Ok:
    case Status::NoOp:
        return nullptr;
    case Status::Unsupported:
        return "UNSUPPORTED";
    case Status::RejectError:
        return "COMMAND_FAILED";
    case Status::RejectMorph:
    case Status::InvalidInput:
    default:
        return "INVALID_ARGUMENT";
    }
}

const char* statusMessage(Status st) noexcept {
    switch (st) {
    case Status::Ok:
        return "";
    case Status::NoOp:
        return "Nothing to convert";
    case Status::Unsupported:
        return "Object cannot be converted";
    case Status::RejectMorph:
        return "Finish or remove Morph before changing topology";
    case Status::RejectError:
        return "Object has an active build error";
    case Status::InvalidInput:
    default:
        return "Invalid conversion input";
    }
}

} // namespace frame::editor::convert
