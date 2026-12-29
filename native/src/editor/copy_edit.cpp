#include "editor/copy_edit.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace frame::editor::copy {
namespace {

struct GuidHash {
    size_t operator()(const Guid128& g) const noexcept {
        return static_cast<size_t>(g.hi ^ (g.lo * 0x9E3779B97F4A7C15ull));
    }
};

bool isFiniteFrame(const PackedFrame& pf) noexcept {
    for (f64 v : pf) {
        if (!std::isfinite(v)) return false;
    }
    return true;
}

// Build authored-order permutation of `nodes`: authToSlot[auth] = callerSlot, slotToAuth[slot] = auth.
bool buildAuthoredOrder(std::span<const SceneNode> nodes,
                        std::vector<u32>& authToSlot,
                        std::vector<u32>& slotToAuth) {
    const u32 n = static_cast<u32>(nodes.size());
    authToSlot.resize(n);
    slotToAuth.resize(n);
    bool sorted = true;
    for (u32 i = 0; i < n; ++i) {
        authToSlot[i] = i;
        if (nodes[i].parent != kInvalidU32 && nodes[i].parent >= n) return false;
        if (i > 0u && nodes[i - 1u].order > nodes[i].order) sorted = false;
    }
    if (!sorted) {
        std::sort(authToSlot.begin(), authToSlot.end(), [&](u32 a, u32 b) {
            return nodes[a].order != nodes[b].order ? nodes[a].order < nodes[b].order : a < b;
        });
    }
    for (u32 a = 0; a < n; ++a) slotToAuth[authToSlot[a]] = a;
    return true;
}

bool sceneHasEnabledCamera(std::span<const SceneNode> nodes) noexcept {
    for (const auto& nd : nodes) {
        if (nd.kind == NodeKind::Camera && (nd.flags & kFlagEnabled) != 0u) return true;
    }
    return false;
}

bool validateFreshGuids(std::span<const Guid128> freshGuids,
                        u32 needed,
                        const std::unordered_map<Guid128, u32, GuidHash>& existingGuids) {
    if (freshGuids.size() < needed) return false;
    std::unordered_set<Guid128, GuidHash> seen;
    seen.reserve(needed);
    for (u32 i = 0; i < needed; ++i) {
        const Guid128 g = freshGuids[i];
        if (!g.isValid()) return false;
        if (existingGuids.contains(g)) return false;
        if (!seen.insert(g).second) return false;
    }
    return true;
}

// Validate external Target, Instance, and active Cloner links of newly added members
// placed under `dropParent` in `destScene` using the canonical portable graph validators.
bool validateAddedDependencyCycles(std::span<const SceneNode> destScene,
                                   std::span<const ObjectRef> destRefs,
                                   const std::unordered_map<Guid128, u32, GuidHash>& destGuidToSlot,
                                   u32 dropParent,
                                   std::span<const SceneNode> addedSourceNodes,
                                   std::span<const CopyMember> members,
                                   const std::unordered_map<Guid128, u32, GuidHash>& srcGuidToMemberIdx,
                                   std::span<const ObjectRef> addedRefs,
                                   const std::unordered_map<u32, u32>& srcSlotToMemberIdx) {
    if (dropParent == kInvalidU32) return true;
    const u32 dn = static_cast<u32>(destScene.size());
    const u32 mn = static_cast<u32>(members.size());
    const u32 total = dn + mn;

    // 1. Target dependency graph check (editor::validTargetLinks).
    {
        std::vector<TargetRow> tRows(total);
        for (u32 i = 0; i < dn; ++i) {
            tRows[i].parent = (destScene[i].parent != kInvalidU32) ? destScene[i].parent : TargetRow::none;
            tRows[i].object = (destScene[i].kind == NodeKind::Target) ? TargetRow::unbound : TargetRow::none;
        }
        for (const auto& r : destRefs) {
            if (r.kind != RefKind::Target || r.ownerSlot >= dn) continue;
            if (!r.target.isValid()) {
                tRows[r.ownerSlot].object = TargetRow::unbound;
            } else if (auto it = destGuidToSlot.find(r.target); it != destGuidToSlot.end()) {
                tRows[r.ownerSlot].object = it->second;
            }
        }
        for (u32 mi = 0; mi < mn; ++mi) {
            const auto& m = members[mi];
            const auto& src = addedSourceNodes[m.sourceSlot];
            u32 parentIdx = TargetRow::none;
            if (m.rootOrdinal != kInvalidU32) {
                parentIdx = dropParent;
            } else if (src.parent != kInvalidU32) {
                if (auto it = srcSlotToMemberIdx.find(src.parent); it != srcSlotToMemberIdx.end()) {
                    parentIdx = dn + it->second;
                } else if (m.destParent.isValid()) {
                    if (auto dit = destGuidToSlot.find(m.destParent); dit != destGuidToSlot.end()) {
                        parentIdx = dit->second;
                    }
                }
            }
            tRows[dn + mi].parent = parentIdx;
            tRows[dn + mi].object = (src.kind == NodeKind::Target) ? TargetRow::unbound : TargetRow::none;
        }
        for (const auto& r : addedRefs) {
            if (r.kind != RefKind::Target) continue;
            auto mit = srcSlotToMemberIdx.find(r.ownerSlot);
            if (mit == srcSlotToMemberIdx.end()) continue;
            const u32 rowIdx = dn + mit->second;
            if (!r.target.isValid()) {
                tRows[rowIdx].object = TargetRow::unbound;
            } else if (auto iit = srcGuidToMemberIdx.find(r.target); iit != srcGuidToMemberIdx.end()) {
                tRows[rowIdx].object = dn + iit->second;
            } else if (auto dit = destGuidToSlot.find(r.target); dit != destGuidToSlot.end()) {
                tRows[rowIdx].object = dit->second;
            }
        }
        if (!validTargetLinks(tRows)) return false;
    }

    // 2. Replica dependency graph check (Instance + Cloner via editor::validReplicaLinks).
    {
        std::vector<ReplicaRow> rRows(total);
        for (u32 i = 0; i < dn; ++i) {
            rRows[i].parent = (destScene[i].parent != kInvalidU32) ? destScene[i].parent : ReplicaRow::none;
            if (destScene[i].kind == NodeKind::Instance) {
                rRows[i].flags |= ReplicaRow::Independent;
            }
        }
        for (const auto& r : destRefs) {
            if ((r.kind != RefKind::Instance && r.kind != RefKind::ClonerActive && r.kind != RefKind::ClonerDormant) ||
                r.ownerSlot >= dn) continue;
            if (r.kind == RefKind::Instance || r.kind == RefKind::ClonerActive) {
                rRows[r.ownerSlot].flags |= ReplicaRow::Independent;
            }
            if (r.target.isValid()) {
                if (auto it = destGuidToSlot.find(r.target); it != destGuidToSlot.end()) {
                    rRows[r.ownerSlot].source = it->second;
                }
            }
        }
        for (u32 mi = 0; mi < mn; ++mi) {
            const auto& m = members[mi];
            const auto& src = addedSourceNodes[m.sourceSlot];
            u32 parentIdx = ReplicaRow::none;
            if (m.rootOrdinal != kInvalidU32) {
                parentIdx = dropParent;
                rRows[dn + mi].flags |= ReplicaRow::Moved;
            } else if (src.parent != kInvalidU32) {
                if (auto it = srcSlotToMemberIdx.find(src.parent); it != srcSlotToMemberIdx.end()) {
                    parentIdx = dn + it->second;
                } else if (m.destParent.isValid()) {
                    if (auto dit = destGuidToSlot.find(m.destParent); dit != destGuidToSlot.end()) {
                        parentIdx = dit->second;
                    }
                }
            }
            rRows[dn + mi].parent = parentIdx;
            if (src.kind == NodeKind::Instance) {
                rRows[dn + mi].flags |= ReplicaRow::Independent;
            }
        }
        for (const auto& r : addedRefs) {
            if (r.kind != RefKind::Instance && r.kind != RefKind::ClonerActive && r.kind != RefKind::ClonerDormant) continue;
            auto mit = srcSlotToMemberIdx.find(r.ownerSlot);
            if (mit == srcSlotToMemberIdx.end()) continue;
            const u32 rowIdx = dn + mit->second;
            if (r.kind == RefKind::Instance || r.kind == RefKind::ClonerActive) {
                rRows[rowIdx].flags |= ReplicaRow::Independent | ReplicaRow::Bound;
            }
            if (r.target.isValid()) {
                if (auto iit = srcGuidToMemberIdx.find(r.target); iit != srcGuidToMemberIdx.end()) {
                    rRows[rowIdx].source = dn + iit->second;
                } else if (auto dit = destGuidToSlot.find(r.target); dit != destGuidToSlot.end()) {
                    rRows[rowIdx].source = dit->second;
                }
            }
        }
        if (!validReplicaLinks(rRows)) return false;
    }

    return true;
}

bool computeDropRootLocal(std::span<const SceneNode> scene,
                          u32 rootSlot,
                          u32 dropParent,
                          PackedFrame& outLocal,
                          bool& outChanged) {
    outChanged = false;
    const u32 n = static_cast<u32>(scene.size());
    if (rootSlot >= n) return false;
    if (scene[rootSlot].parent == dropParent) {
        outLocal = scene[rootSlot].local;
        return isFiniteFrame(outLocal);
    }

    std::vector<ParentFrame> path;
    auto appendPath = [&](u32 at, bool isOwner) -> bool {
        const size_t start = path.size();
        while (at != kInvalidU32) {
            if (at >= n || path.size() - start >= n) return false;
            const bool cut = !isOwner && scene[at].kind == NodeKind::Cloner;
            const bool absolute = cut || scene[at].resolvedWorld != 0u;
            const PackedFrame frame = cut ? kIdentityPackedFrame : scene[at].local;
            if (!isFiniteFrame(frame)) return false;
            path.push_back({at, absolute ? 1u : 0u, frame});
            isOwner = false;
            at = scene[at].parent;
        }
        return true;
    };

    if (!appendPath(rootSlot, true)) return false;
    const size_t split = path.size();
    if (!appendPath(dropParent, false)) return false;

    const std::span<const ParentFrame> rows(path);
    ParentChange ch{};
    const auto res = changeParent(rows.first(split), rows.subspan(split), ch);
    if (res == ParentResult::Invalid) return false;
    if (res == ParentResult::Unchanged) {
        outLocal = scene[rootSlot].local;
        outChanged = false;
        return true;
    }
    if (!isFiniteFrame(ch.local)) return false;
    outLocal = ch.local;
    outChanged = true;
    return true;
}

} // namespace

Status planClipboardCapture(std::span<const SceneNode> scene,
                            std::span<const u32> selectionSlots,
                            CapturePlan& out) {
    out = CapturePlan{};
    if (selectionSlots.empty()) return Status::NoOp;
    const u32 n = static_cast<u32>(scene.size());
    if (n == 0u) return Status::InvalidInput;

    std::vector<u32> authToSlot, slotToAuth;
    if (!buildAuthoredOrder(scene, authToSlot, slotToAuth)) return Status::InvalidInput;

    std::vector<MoveRow> rows(n);
    for (u32 a = 0; a < n; ++a) {
        const u32 slot = authToSlot[a];
        const u32 par = scene[slot].parent;
        rows[a] = {par == kInvalidU32 ? noParent : slotToAuth[par], RowRole::Still};
    }
    for (u32 s : selectionSlots) {
        if (s >= n) return Status::InvalidInput;
        rows[slotToAuth[s]].role = RowRole::Requested;
    }

    const u32 added = duplicateRows(rows);
    if (added == 0u) return Status::InvalidInput;

    out.installOrder.assign(added, kInvalidU32);
    out.flatRank.assign(added, 0u);
    out.isRootMask.assign(added, 0u);
    out.authoredOrder.reserve(added);

    u32 rank = 0u;
    for (u32 a = 0; a < n; ++a) {
        if (rows[a].role == RowRole::Still) continue;
        const u32 slot = authToSlot[a];
        const u32 instIdx = rows[a].source;
        if (instIdx >= added) return Status::InvalidInput;
        out.authoredOrder.push_back(slot);
        out.installOrder[instIdx] = slot;
        out.flatRank[instIdx] = rank++;
        if (rows[a].root()) {
            out.roots.push_back(slot);
            out.isRootMask[instIdx] = 1u;
        }
    }
    return Status::Ok;
}

Status planDuplicate(std::span<const SceneNode> scene,
                     std::span<const ObjectRef> sceneRefs,
                     std::span<const u32> requestedSlots,
                     std::span<const Guid128> freshGuids,
                     CopyPlan& out) {
    out = CopyPlan{};
    const u32 n = static_cast<u32>(scene.size());
    if (n == 0u || requestedSlots.empty()) return Status::InvalidInput;

    std::vector<u32> authToSlot, slotToAuth;
    if (!buildAuthoredOrder(scene, authToSlot, slotToAuth)) return Status::InvalidInput;

    std::unordered_map<Guid128, u32, GuidHash> existingGuids;
    existingGuids.reserve(n);
    for (u32 i = 0; i < n; ++i) {
        if (scene[i].guid.isValid()) existingGuids.emplace(scene[i].guid, i);
    }

    std::vector<MoveRow> rows(n);
    for (u32 a = 0; a < n; ++a) {
        const u32 slot = authToSlot[a];
        const u32 par = scene[slot].parent;
        rows[a] = {par == kInvalidU32 ? noParent : slotToAuth[par], RowRole::Still};
    }
    for (u32 s : requestedSlots) {
        if (s >= n) return Status::InvalidInput;
        rows[slotToAuth[s]].role = RowRole::Requested;
    }

    const u32 added = duplicateRows(rows);
    if (added == 0u) return Status::InvalidInput;
    if (added >= newGroup - n) return Status::LimitExceeded;
    const bool hasFresh = !freshGuids.empty();
    if (hasFresh && !validateFreshGuids(freshGuids, added, existingGuids)) return Status::InvalidInput;

    out.cut = 0u;
    out.members.resize(added);
    out.authoredMembers.reserve(added);

    std::unordered_map<u32, u32> srcSlotToMemberIdx;
    srcSlotToMemberIdx.reserve(added);
    std::unordered_map<Guid128, Guid128, GuidHash> srcToDestGuid;
    srcToDestGuid.reserve(added);

    // First pass in authored order: assign authoredRank, optional freshGuids, and map GUIDs.
    u32 rank = 0u;
    for (u32 a = 0; a < n; ++a) {
        if (rows[a].role == RowRole::Still) continue;
        const u32 slot = authToSlot[a];
        if (!isFiniteFrame(scene[slot].local)) return Status::InvalidInput;
        const u32 instIdx = rows[a].source;
        if (instIdx >= added) return Status::InvalidInput;
        auto& m = out.members[instIdx];
        m.sourceSlot = slot;
        m.authoredRank = rank++;
        m.sourceGuid = scene[slot].guid;
        m.destGuid = hasFresh ? freshGuids[instIdx] : Guid128{};
        out.authoredMembers.push_back(instIdx);
        srcSlotToMemberIdx.emplace(slot, instIdx);
        if (m.sourceGuid.isValid()) srcToDestGuid.emplace(m.sourceGuid, hasFresh ? m.destGuid : m.sourceGuid);
    }

    // Selection roots and rootOrdinal preserve request order (deduplicated), with primary = first root.
    u32 rootOrd = 0u;
    for (u32 s : requestedSlots) {
        const u32 a = slotToAuth[s];
        if (!rows[a].root()) continue;
        const u32 instIdx = rows[a].source;
        if (out.members[instIdx].rootOrdinal != kInvalidU32) continue;
        out.members[instIdx].rootOrdinal = rootOrd++;
        out.selectedMemberIdx.push_back(instIdx);
    }
    if (!out.selectedMemberIdx.empty()) {
        out.primaryMemberIdx = out.selectedMemberIdx.front();
    }

    // Second pass in authored order for deterministic CameraTransfer + parent/flag assignment.
    CameraTransfer camTransfer{sceneHasEnabledCamera(scene)};
    for (u32 instIdx : out.authoredMembers) {
        auto& m = out.members[instIdx];
        const auto& src = scene[m.sourceSlot];
        u8 fl = src.flags & (kFlagVisible | kFlagEnabled | kFlagFolded);
        if (src.kind == NodeKind::Camera) fl = camTransfer.admit(fl, kFlagEnabled);
        m.destFlags = fl;
        if (src.parent != kInvalidU32) {
            if (auto it = srcSlotToMemberIdx.find(src.parent); it != srcSlotToMemberIdx.end()) {
                const auto& pm = out.members[it->second];
                m.destParent = hasFresh ? pm.destGuid : pm.sourceGuid;
            } else {
                m.destParent = scene[src.parent].guid;
            }
        } else {
            m.destParent = Guid128{};
        }
        m.overrideLocal = false;
        m.destLocal = src.local;
    }

    // Resolve all references owned by copied members.
    for (u32 ri = 0; ri < static_cast<u32>(sceneRefs.size()); ++ri) {
        const auto& ref = sceneRefs[ri];
        if (!srcSlotToMemberIdx.contains(ref.ownerSlot)) continue;
        if (!ref.target.isValid()) {
            out.resolvedRefs.push_back({ri, RefResolution::KeepExternal, Guid128{}});
            continue;
        }
        if (auto it = srcToDestGuid.find(ref.target); it != srcToDestGuid.end()) {
            out.resolvedRefs.push_back({ri, RefResolution::RemapInternal, it->second});
        } else {
            out.resolvedRefs.push_back({ri, RefResolution::KeepExternal, ref.target});
        }
    }

    return Status::Ok;
}

Status planCopyDrop(std::span<const SceneNode> scene,
                    std::span<const ObjectRef> sceneRefs,
                    std::span<const u32> requestedSlots,
                    u32 targetSlot,
                    i32 zone,
                    std::span<const Guid128> freshGuids,
                    CopyPlan& out) {
    out = CopyPlan{};
    const u32 n = static_cast<u32>(scene.size());
    if (n == 0u || requestedSlots.empty() || zone < -1 || zone > 2) return Status::InvalidInput;
    if (zone != 2 && targetSlot >= n) return Status::InvalidDestination;
    if (zone == 2 && targetSlot != kInvalidU32) return Status::InvalidDestination;

    std::vector<u32> authToSlot, slotToAuth;
    if (!buildAuthoredOrder(scene, authToSlot, slotToAuth)) return Status::InvalidInput;

    std::unordered_map<Guid128, u32, GuidHash> existingGuids;
    existingGuids.reserve(n);
    for (u32 i = 0; i < n; ++i) {
        if (scene[i].guid.isValid()) existingGuids.emplace(scene[i].guid, i);
    }

    std::vector<MoveRow> rows(n);
    for (u32 a = 0; a < n; ++a) {
        const u32 slot = authToSlot[a];
        const u32 par = scene[slot].parent;
        rows[a] = {par == kInvalidU32 ? noParent : slotToAuth[par], RowRole::Still};
    }
    for (u32 s : requestedSlots) {
        if (s >= n) return Status::InvalidInput;
        rows[slotToAuth[s]].role = RowRole::Requested;
    }

    const u32 authTarget = (targetSlot == kInvalidU32) ? noParent : slotToAuth[targetSlot];
    const u32 cut = copyRows(rows, authTarget, zone);
    if (cut == noParent) return Status::InvalidDestination;

    u32 added = 0u;
    for (const auto& r : rows) {
        if (r.role != RowRole::Still) ++added;
    }
    if (added == 0u) return Status::InvalidDestination;
    if (added >= newGroup - n) return Status::LimitExceeded;
    const bool hasFresh = !freshGuids.empty();
    if (hasFresh && !validateFreshGuids(freshGuids, added, existingGuids)) return Status::InvalidInput;

    // Determine dropParent in caller's slot indices.
    u32 dropParent = kInvalidU32;
    if (zone == 0) {
        dropParent = targetSlot;
    } else if (zone == -1 || zone == 1) {
        dropParent = scene[targetSlot].parent;
    } else {
        dropParent = kInvalidU32;
    }

    out.cut = cut;
    out.members.resize(added);
    out.authoredMembers.reserve(added);

    std::unordered_map<u32, u32> srcSlotToMemberIdx;
    srcSlotToMemberIdx.reserve(added);
    std::unordered_map<Guid128, Guid128, GuidHash> srcToDestGuid;
    srcToDestGuid.reserve(added);
    std::unordered_map<Guid128, u32, GuidHash> srcGuidToMemberIdx;
    srcGuidToMemberIdx.reserve(added);

    u32 rank = 0u;
    u32 rootOrd = 0u;
    for (u32 a = 0; a < n; ++a) {
        if (rows[a].role == RowRole::Still) continue;
        const u32 slot = authToSlot[a];
        const u32 instIdx = rows[a].source;
        if (instIdx >= added) return Status::InvalidInput;
        auto& m = out.members[instIdx];
        m.sourceSlot = slot;
        m.authoredRank = rank++;
        m.sourceGuid = scene[slot].guid;
        m.destGuid = hasFresh ? freshGuids[instIdx] : Guid128{};
        if (rows[a].root()) {
            m.rootOrdinal = rootOrd++;
            out.selectedMemberIdx.push_back(instIdx);
        }
        out.authoredMembers.push_back(instIdx);
        srcSlotToMemberIdx.emplace(slot, instIdx);
        if (m.sourceGuid.isValid()) {
            srcToDestGuid.emplace(m.sourceGuid, hasFresh ? m.destGuid : m.sourceGuid);
            srcGuidToMemberIdx.emplace(m.sourceGuid, instIdx);
        }
    }

    out.primaryMemberIdx = !out.selectedMemberIdx.empty() ? out.selectedMemberIdx.front() : kInvalidU32;

    const Guid128 dropParentGuid = (dropParent != kInvalidU32) ? scene[dropParent].guid : Guid128{};
    CameraTransfer camTransfer{sceneHasEnabledCamera(scene)};
    for (u32 instIdx : out.authoredMembers) {
        auto& m = out.members[instIdx];
        const auto& src = scene[m.sourceSlot];
        u8 fl = src.flags & (kFlagVisible | kFlagEnabled | kFlagFolded);
        if (src.kind == NodeKind::Camera) fl = camTransfer.admit(fl, kFlagEnabled);
        m.destFlags = fl;
        if (m.rootOrdinal != kInvalidU32) {
            m.destParent = dropParentGuid;
            bool changed = false;
            if (!computeDropRootLocal(scene, m.sourceSlot, dropParent, m.destLocal, changed)) {
                out = CopyPlan{};
                return Status::InvalidDestination;
            }
            m.overrideLocal = changed;
        } else {
            if (src.parent != kInvalidU32) {
                if (auto it = srcSlotToMemberIdx.find(src.parent); it != srcSlotToMemberIdx.end()) {
                    const auto& pm = out.members[it->second];
                    m.destParent = hasFresh ? pm.destGuid : pm.sourceGuid;
                } else {
                    m.destParent = scene[src.parent].guid;
                }
            } else {
                m.destParent = Guid128{};
            }
            m.overrideLocal = false;
            m.destLocal = src.local;
        }
    }

    // Unified external dependency cycle preflight before host mutates anything.
    std::vector<ObjectRef> copiedRefs;
    copiedRefs.reserve(sceneRefs.size());
    for (u32 ri = 0; ri < static_cast<u32>(sceneRefs.size()); ++ri) {
        const auto& ref = sceneRefs[ri];
        if (!srcSlotToMemberIdx.contains(ref.ownerSlot)) continue;
        Guid128 dstTarget = ref.target;
        RefResolution res = RefResolution::KeepExternal;
        if (ref.target.isValid()) {
            if (auto it = srcToDestGuid.find(ref.target); it != srcToDestGuid.end()) {
                dstTarget = it->second;
                res = RefResolution::RemapInternal;
            }
        }
        out.resolvedRefs.push_back({ri, res, dstTarget});
        copiedRefs.push_back(ref);
    }

    if (dropParent != kInvalidU32 &&
        !validateAddedDependencyCycles(scene, sceneRefs, existingGuids, dropParent,
                                       scene, out.members, srcGuidToMemberIdx, copiedRefs, srcSlotToMemberIdx)) {
        out = CopyPlan{};
        return Status::CycleDetected;
    }

    return Status::Ok;
}

u32 resolveUnitePasteParent(std::span<const SceneNode> destScene,
                            std::span<const u32> destSelectedRoots) {
    const u32 n = static_cast<u32>(destScene.size());
    if (n == 0u || destSelectedRoots.empty()) return kInvalidU32;
    const u32 first = destSelectedRoots[0];
    if (first >= n) return kInvalidU32;
    bool allSame = true;
    for (size_t i = 1; i < destSelectedRoots.size(); ++i) {
        if (destSelectedRoots[i] >= n) return kInvalidU32;
        if (destSelectedRoots[i] != first) allSame = false;
    }
    if (allSame && destScene[first].kind == NodeKind::Unite) return first;
    const u32 commonParent = destScene[first].parent;
    if (commonParent == kInvalidU32 || commonParent >= n) return kInvalidU32;
    for (size_t i = 1; i < destSelectedRoots.size(); ++i) {
        const u32 s = destSelectedRoots[i];
        if (destScene[s].parent != commonParent) return kInvalidU32;
    }
    u32 anc = commonParent;
    u32 steps = 0u;
    while (anc != kInvalidU32 && anc < n && steps++ < n) {
        if (destScene[anc].kind == NodeKind::Unite) return commonParent;
        anc = destScene[anc].parent;
    }
    return kInvalidU32;
}

Status planPaste(std::span<const SceneNode> destScene,
                 std::span<const ObjectRef> destRefs,
                 std::span<const u32> destSelectedRoots,
                 std::span<const SceneNode> clipNodes,
                 std::span<const ObjectRef> clipRefs,
                 std::span<const Guid128> freshGuids,
                 const PackedFrame* uniteParentWorldMm,
                 CopyPlan& out) {
    out = CopyPlan{};
    const u32 dn = static_cast<u32>(destScene.size());
    for (u32 i = 0; i < dn; ++i) {
        if (destScene[i].parent != kInvalidU32 && destScene[i].parent >= dn) return Status::InvalidInput;
    }
    if (clipNodes.empty()) {
        out.unitePasteParent = resolveUnitePasteParent(destScene, destSelectedRoots);
        return Status::NoOp;
    }

    const u32 cn = static_cast<u32>(clipNodes.size());
    if (dn >= newGroup || cn >= newGroup - dn) return Status::LimitExceeded;

    // Build destination GUID lookup.
    std::unordered_map<Guid128, u32, GuidHash> destGuids;
    destGuids.reserve(dn);
    for (u32 i = 0; i < dn; ++i) {
        if (destScene[i].guid.isValid()) destGuids.emplace(destScene[i].guid, i);
    }

    // Build authored order & verify clipboard hierarchy acyclicity + parent-first installation order.
    std::vector<u32> clipAuthToSlot, clipSlotToAuth;
    if (!buildAuthoredOrder(clipNodes, clipAuthToSlot, clipSlotToAuth)) return Status::InvalidInput;

    std::vector<MoveRow> clipRows(cn);
    std::unordered_set<Guid128, GuidHash> clipGuidSet;
    clipGuidSet.reserve(cn);
    for (u32 a = 0; a < cn; ++a) {
        const u32 slot = clipAuthToSlot[a];
        if (!isFiniteFrame(clipNodes[slot].local)) return Status::InvalidInput;
        if (clipNodes[slot].guid.isValid()) clipGuidSet.insert(clipNodes[slot].guid);
        const u32 par = clipNodes[slot].parent;
        clipRows[a] = {par == kInvalidU32 ? noParent : clipSlotToAuth[par], RowRole::Requested};
    }

    const u32 added = duplicateRows(clipRows);
    if (added != cn) return Status::InvalidInput;
    const bool hasFresh = !freshGuids.empty();
    if (hasFresh && !validateFreshGuids(freshGuids, cn, destGuids)) return Status::InvalidInput;

    // External reference presence preflight: active Instance, Target, and Object-mode Cloner refs
    // pointing outside the clipboard closure MUST exist in the destination scene.
    for (const auto& ref : clipRefs) {
        if (ref.ownerSlot >= cn) return Status::InvalidInput;
        if (!ref.target.isValid()) continue;
        if (ref.kind == RefKind::Instance || ref.kind == RefKind::Target || ref.kind == RefKind::ClonerActive) {
            if (!clipGuidSet.contains(ref.target) && !destGuids.contains(ref.target)) {
                return Status::MissingExternalRef;
            }
        }
    }

    out.cut = 0u;
    out.members.resize(cn);
    out.authoredMembers.reserve(cn);

    std::unordered_map<u32, u32> clipSlotToMemberIdx;
    clipSlotToMemberIdx.reserve(cn);
    std::unordered_map<Guid128, Guid128, GuidHash> srcToDestGuid;
    srcToDestGuid.reserve(cn);
    std::unordered_map<Guid128, u32, GuidHash> srcGuidToMemberIdx;
    srcGuidToMemberIdx.reserve(cn);

    u32 rank = 0u;
    u32 rootOrd = 0u;
    for (u32 a = 0; a < cn; ++a) {
        const u32 slot = clipAuthToSlot[a];
        const u32 instIdx = clipRows[a].source;
        if (instIdx >= cn) return Status::InvalidInput;
        auto& m = out.members[instIdx];
        m.sourceSlot = slot;
        m.authoredRank = rank++;
        m.sourceGuid = clipNodes[slot].guid;
        m.destGuid = hasFresh ? freshGuids[instIdx] : Guid128{};
        if (clipRows[a].root()) {
            m.rootOrdinal = rootOrd++;
            out.selectedMemberIdx.push_back(instIdx);
        }
        out.authoredMembers.push_back(instIdx);
        clipSlotToMemberIdx.emplace(slot, instIdx);
        if (m.sourceGuid.isValid()) {
            srcToDestGuid.emplace(m.sourceGuid, hasFresh ? m.destGuid : m.sourceGuid);
            srcGuidToMemberIdx.emplace(m.sourceGuid, instIdx);
        }
    }

    out.primaryMemberIdx = !out.selectedMemberIdx.empty() ? out.selectedMemberIdx.front() : kInvalidU32;

    // Resolve clipboard references.
    for (u32 ri = 0; ri < static_cast<u32>(clipRefs.size()); ++ri) {
        const auto& ref = clipRefs[ri];
        Guid128 dstTarget = ref.target;
        RefResolution res = RefResolution::KeepExternal;
        if (ref.target.isValid()) {
            if (auto it = srcToDestGuid.find(ref.target); it != srcToDestGuid.end()) {
                dstTarget = it->second;
                res = RefResolution::RemapInternal;
            }
        }
        out.resolvedRefs.push_back({ri, res, dstTarget});
    }

    // Populate base member metadata (parents & flags before Unite check).
    CameraTransfer camTransfer{sceneHasEnabledCamera(destScene)};
    for (u32 instIdx : out.authoredMembers) {
        auto& m = out.members[instIdx];
        const auto& src = clipNodes[m.sourceSlot];
        u8 fl = src.flags & (kFlagVisible | kFlagEnabled | kFlagFolded);
        if (src.kind == NodeKind::Camera) fl = camTransfer.admit(fl, kFlagEnabled);
        m.destFlags = fl;
        if (m.rootOrdinal == kInvalidU32 && src.parent != kInvalidU32) {
            if (auto it = clipSlotToMemberIdx.find(src.parent); it != clipSlotToMemberIdx.end()) {
                const auto& pm = out.members[it->second];
                m.destParent = hasFresh ? pm.destGuid : pm.sourceGuid;
            } else {
                m.destParent = Guid128{};
            }
        } else {
            m.destParent = Guid128{};
        }
        m.overrideLocal = false;
        m.destLocal = src.local;
    }

    // Unite auto-paste parenting with full Target/Instance/Cloner cycle check + balanced tryInverseAffine.
    u32 uniteCandidate = resolveUnitePasteParent(destScene, destSelectedRoots);
    if (uniteCandidate != kInvalidU32) {
        const bool cycleSafe = validateAddedDependencyCycles(
            destScene, destRefs, destGuids, uniteCandidate,
            clipNodes, out.members, srcGuidToMemberIdx, clipRefs, clipSlotToMemberIdx);
        bool framesOk = cycleSafe;
        const bool parentIsCloner = (destScene[uniteCandidate].kind == NodeKind::Cloner);
        Mat4d invParent = Mat4d::identity();
        if (framesOk && !parentIsCloner) {
            if (!uniteParentWorldMm || !isFiniteFrame(*uniteParentWorldMm) ||
                !Mat4d::tryInverseAffine(unpackLocal(*uniteParentWorldMm), invParent)) {
                framesOk = false;
            }
        }
        std::vector<PackedFrame> rootLocals;
        if (framesOk && !parentIsCloner) {
            rootLocals.resize(rootOrd);
            for (const auto& m : out.members) {
                if (m.rootOrdinal == kInvalidU32) continue;
                const Mat4d localM = Mat4d::mulAffine(invParent, unpackLocal(clipNodes[m.sourceSlot].local));
                PackedFrame packed{};
                if (!packLocal(localM, packed) || !isFiniteFrame(packed)) {
                    framesOk = false;
                    break;
                }
                rootLocals[m.rootOrdinal] = packed;
            }
        }
        if (framesOk) {
            out.unitePasteParent = uniteCandidate;
            const Guid128 uniteGuid = destScene[uniteCandidate].guid;
            for (auto& m : out.members) {
                if (m.rootOrdinal == kInvalidU32) continue;
                m.destParent = uniteGuid;
                if (!parentIsCloner) {
                    m.destLocal = rootLocals[m.rootOrdinal];
                    m.overrideLocal = true;
                }
            }
        } else {
            out.unitePasteParent = kInvalidU32;
            out.uniteParentFellBack = true;
        }
    }

    return Status::Ok;
}

const char* statusCode(Status st) noexcept {
    switch (st) {
    case Status::Ok:
    case Status::NoOp:               return nullptr;
    case Status::MissingExternalRef: return "NOT_FOUND";
    case Status::LimitExceeded:      return "LIMIT_EXCEEDED";
    default:                         return "INVALID_ARGUMENT";
    }
}

const char* statusMessage(Status st) noexcept {
    switch (st) {
    case Status::Ok:                 return "";
    case Status::NoOp:               return "";
    case Status::InvalidInput:       return "Invalid copy or paste input";
    case Status::InvalidDestination: return "Invalid copy destination or singular parent frame";
    case Status::CycleDetected:      return "Copy destination would create a dependency cycle";
    case Status::MissingExternalRef: return "Clipboard references an object absent from this scene";
    case Status::LimitExceeded:      return "Scene object limit exceeded";
    }
    return "Copy failed";
}

} // namespace frame::editor::copy
