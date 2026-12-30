#include "scene_store_internal.hpp"
#include "editor/author_contract.hpp"
#include "editor/command_service.hpp"
#include "editor/selection.hpp"

#include <utility>

namespace frame {

using namespace store_detail;

// =============================================================================
// Unified Chronological Undo / Redo Engine
// =============================================================================

void SceneStore::publishAuthorChange(HistoryEntry* history, Guid128 owner, AuthorEnvelope next) {
    if (!history) {
        authorData_.restoreEnvelope(owner, std::move(next));
        return;
    }
    history->hasAuthor = true;
    auto& op = std::get<HistoryAuthorOp>(history->ops.emplace_back(HistoryAuthorOp{owner, std::move(next)}));
    op.hadEnvelope = authorData_.exchangeEnvelope(owner, op.alternate);
}

void SceneStore::clearHistory() {
    if (history_.recording()) { history_.failed = true; return; }
    const bool hadEntries = !history_.branch(true).empty() || !history_.branch(false).empty();
    for (const auto& entry : history_.branch(true)) adjustHistoryTextureLeases(entry, false);
    for (const auto& entry : history_.branch(false)) adjustHistoryTextureLeases(entry, false);
    history_.clear();
    std::vector<HistoryTextureRef>{}.swap(historyTextureRefs_);
    std::unordered_map<u32, HistoryMeshSlotRefs>{}.swap(historyMeshRefs_);
    historyBytes_ = 0;
    historyTextureBytes_ = 0;
    if (hadEntries) ++historyEvictionRevision_;
}

// Store both endpoints in their exact storage units. The write changes
// only translation, even if the linear frame has changed independently.
HistoryPositionOp HistoryPositionOp::capture(Guid128 owner, const SceneFrame& before, const SceneFrame& after) {
    const auto translation = [](const SceneFrame& f) {
        return Vec3d{f.values_[9], f.values_[10], f.values_[11]};
    };
    return {owner, {translation(before), translation(after)}, before.metreAxes_, after.metreAxes_};
}

bool HistoryPositionOp::apply(SceneFrame& frame, bool inverse) const {
    auto local = editor::unpackLocal(frame.values_);
    if (!editor::writePosition(local, change, inverse)) return false;
    std::copy_n(local.m + 12, 3, frame.values_.data() + 9);
    frame.metreAxes_ = inverse ? beforeMetres : afterMetres;
    return true;
}

// Moving a branch fixes the implicit origins of its groups, even if the
// move later returns to zero. Keep just the IDs first fixed by this edit.
void SceneStore::freezeGroupPivots(EntityId owner, std::vector<Guid128>& frozen) {
    if (!isAlive(owner) || (owner == frozenGroupRoot_ && frozenGroupRevision_ == structureRevision_)) return;
    const auto root = toDense(owner);
    if (kinds_[root] != EntityKind::Group) return;
    hierarchyWork_.clear();
    hierarchyWork_.push_back(root);
    for (size_t i = 0; i < hierarchyWork_.size(); ++i) {
        const auto slot = hierarchyWork_[i];
        if (kinds_[slot] == EntityKind::Group && !explicitPivots_[slot] && localPivots_[slot] == SceneFrame{}) {
            frozen.push_back(guids_[slot]);
            explicitPivots_[slot] = true;
        }
        if (kinds_[slot] != EntityKind::Cloner) {
            for (auto child : childSlotsOf(slot)) hierarchyWork_.push_back(child);
        }
    }
    frozenGroupRoot_ = owner;
    frozenGroupRevision_ = structureRevision_;
}

void SceneStore::replayGroupPivots(std::span<const Guid128> frozen, bool inverse) {
    if (inverse && !frozen.empty()) frozenGroupRoot_ = EntityId::invalid();
    for (const auto& guid : frozen) {
        const auto target = findByGuid(guid);
        if (!target.isValid()) continue;
        const auto slot = toDense(target);
        // Never overwrite an independent edit to the actual pivot.
        if (kinds_[slot] == EntityKind::Group && localPivots_[slot] == SceneFrame{}) explicitPivots_[slot] = !inverse;
    }
}

void SceneStore::replayFrozenPivots(std::span<const editor::transform::FrozenPivot> frozen, bool inverse) {
    if (inverse && !frozen.empty()) frozenGroupRoot_ = EntityId::invalid();
    for (const auto& fp : frozen) {
        const auto target = findByGuid(fp.owner);
        if (!target.isValid()) continue;
        const auto slot = toDense(target);
        // Soft conditional replay: never overwrite an independent edit to the actual pivot.
        if (kinds_[slot] == EntityKind::Group && localPivots_[slot] == fp.frame) explicitPivots_[slot] = !inverse;
    }
}

bool SceneStore::setObjectPositionMm(EntityId id, u32 axis, f64 value, bool objectSpace, bool recordUndo) {
    if (!isAlive(id)) return false;
    const u32 slot = toDense(id);
    const u32 parent = parentSlots_[slot];
    const auto reference = parent == kInvalidU32 || kinds_[parent] == EntityKind::Cloner
                             ? Mat4d::identity() : liveWorldFrame(parent).millimetres();
    const auto before = localTransforms_[slot];
    auto local = before.millimetres();
    editor::PositionChange edit{};
    const auto result = editor::placePosition(local, reference, localPivots_[slot].millimetres().translationVec(),
                                              axis, value, objectSpace, edit);
    if (result == editor::PositionResult::Invalid) return false;
    if (result == editor::PositionResult::Unchanged) return true;
    if (!editor::writePosition(local, edit, false)) return false;
    editor::PackedFrame packed{};
    if (!editor::packLocal(local, packed)) return false;
    const auto after = before.updatedMm(packed);
    setLocalTransform(id, after);
    livePoseOverridden_.erase(guids_[slot]);
    if (recordUndo) {
        HistoryEntry history{};
        history.label = "Position";
        auto op = HistoryPositionOp::capture(guids_[slot], before, after);
        freezeGroupPivots(id, op.frozenGroupPivots);
        history.ops.emplace_back(std::move(op));
        commitHistory(std::move(history));
    }
    return true;
}

bool SceneStore::appendTransformBatch(HistoryEntry& history, const TransformDeltaEntry& entry, bool freezePivots) {
    using namespace editor::transform;
    if (entry.items.empty()) return false;
    std::vector<TransformRequest> reqs;
    reqs.reserve(entry.items.size());
    for (const auto& item : entry.items) {
        if (!item.finite()) return false;
        Guid128 g = item.guid;
        if (!g.isValid() && isAlive(item.id)) g = guids_[handles_.toDense(item.id)];
        if (!g.isValid()) return false;
        TransformRequest r{};
        r.owner = g;
        if (item.affectsPivot) {
            r.mask               = Pivot;
            r.beforePivotPresent = true;
            r.afterPivotPresent  = true;
            r.beforePivot        = item.beforePivot;
            r.afterPivot         = item.afterPivot;
        } else {
            r.mask        = Local;
            r.beforeLocal = item.beforeLocal;
            r.afterLocal  = item.afterLocal;
        }
        reqs.push_back(r);
    }

    TransformBatch planned;
    if (planTransformBatch(reqs, {}, planned) != BatchPlanStatus::Ok) return false;
    if (planned.empty()) return false;

    std::vector<Guid128> frozenGuids = entry.frozenGroupPivots;
    if (freezePivots) {
        for (const auto& edit : planned.edits) {
            if ((edit.mask & Local) && !(edit.mask & Pivot)) {
                const EntityId id = findByGuid(edit.owner);
                if (id.isValid()) freezeGroupPivots(id, frozenGuids);
            }
        }
    }
    if (!frozenGuids.empty()) {
        std::vector<FrozenPivot> frozen;
        frozen.reserve(frozenGuids.size());
        for (const auto& fg : frozenGuids) {
            if (fg.isValid()) frozen.push_back(FrozenPivot{fg, false, SceneFrame{}});
        }
        if (planTransformBatch(reqs, frozen, planned) != BatchPlanStatus::Ok || planned.empty()) return false;
    }
    for (const auto& edit : planned.edits) {
        if (edit.mask & Local) livePoseOverridden_.erase(edit.owner);
    }
    history.ops.emplace_back(std::move(planned));
    return true;
}

void SceneStore::commitTransformDelta(TransformDeltaEntry&& entry) {
    if (entry.items.empty()) return;
    HistoryEntry h{};
    h.label = entry.items[0].affectsPivot ? "Pivot" : "Transform";
    if (!appendTransformBatch(h, entry, true)) return;
    commitHistory(std::move(h));
}

void SceneStore::commitHistory(HistoryEntry&& entry) {
    if (entry.ops.empty()) return;
    prepareHistoryTextureLeases(entry);
    // Retain every staged inverse, including the edit that first exceeded
    // the batch budget. The dispatcher will replay it before releasing it.
    if (!history_.recording() && entry.approxBytes() > kMaxHistoryBytes) {
        // The edit itself has already succeeded. An unrecordable edit is a
        // history barrier, never permission to exceed the hard memory cap or
        // replay older entries across a state we cannot restore.
        clearHistory();
        entry = {};
        return;
    }
    // A branch may still need an image referenced by the discarded Redo
    // records. Publish the new lease before releasing the old one.
    adjustHistoryTextureLeases(entry, true);
    adjustHistoryMeshLeases(entry, true);
    publishHistory(std::move(entry));
}

void SceneStore::publishHistory(HistoryEntry&& entry) {
    historyBytes_ += entry.approxBytes();
    history_.append(std::move(entry), [&](const auto& discarded) {
        for (const auto& e : discarded) {
            historyBytes_ -= std::min(historyBytes_, e.approxBytes());
            adjustHistoryTextureLeases(e, false);
            adjustHistoryMeshLeases(e, false);
        }
        ++historyEvictionRevision_;
    });
    refreshHistoryTextureBytes();
    enforceHistoryBudget();
}

void SceneStore::coalesceUndoEntriesSince(UndoMark mark, std::string label) {
    const size_t startIdx = history_.since(mark.seq);
    if (history_.depth(true) <= startIdx + 1u) return;
    coalesceUndoEntriesSince(static_cast<u32>(startIdx), std::move(label));
}

void SceneStore::coalesceUndoEntriesSince(u32 startDepth, std::string label) {
    if (history_.recording() || history_.branch(true).size() <= static_cast<size_t>(startDepth) + 1u) return;
    HistoryEntry combined{};
    combined.label = std::move(label);
    combined.seq   = history_.branch(true)[startDepth].seq;
    std::vector<HistoryEntry> absorbed;
    absorbed.reserve(history_.branch(true).size() - startDepth);
    u64 absorbedBytes = 0u;
    for (size_t i = startDepth; i < history_.branch(true).size(); ++i) {
        auto& e = history_.branch(true)[i];
        absorbedBytes += e.approxBytes();
        combined.hasAuthor |= e.hasAuthor;
        for (auto& op : e.ops) combined.ops.push_back(std::move(op));
        absorbed.push_back(std::move(e));
    }
    history_.branch(true).resize(startDepth);

    // Acquire combined texture leases BEFORE releasing absorbed entries' leases (C-19),
    // otherwise history-only textures whose refcount temporarily hits 0 get wiped immediately!
    const bool hasCombined = !combined.ops.empty();
    if (hasCombined) {
        prepareHistoryTextureLeases(combined);
        adjustHistoryTextureLeases(combined, true);
    }
    historyBytes_ -= std::min(historyBytes_, absorbedBytes);
    for (const auto& old : absorbed) {
        adjustHistoryTextureLeases(old, false);
    }
    refreshHistoryTextureBytes();
    if (!hasCombined) return;

    if (combined.approxBytes() > kMaxHistoryBytes) {
        adjustHistoryTextureLeases(combined, false);
        clearHistory();
        return;
    }
    publishHistory(std::move(combined));
}

bool SceneStore::beginAtomicBatch(size_t calls, u64 byteLimit) {
    if (history_.recording() || historyReplay_) return false;
    const auto limit = std::min(byteLimit, kMaxHistoryBytes);
    const auto used = historyBytes();
    if (used > limit || calls > (limit - used) / sizeof(HistoryEntry)) return false;
    HistorySelection selection;
#if defined(__cpp_exceptions)
    try {
#endif
        const auto selected = selectionOrder();
        if (selected.size() > (limit - used - calls * sizeof(HistoryEntry)) / sizeof(Guid128)) return false;
        selection.ordered.reserve(selected.size());
        for (const auto id : selected) selection.ordered.push_back(guids_[handles_.toDense(id)]);
        if (isAlive(primarySelected_)) selection.primary = guids_[handles_.toDense(primarySelected_)];
        if (!history_.begin(calls, limit, used + selection.ordered.capacity() * sizeof(Guid128))) return false;
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) { return false; }
#endif
    batchSelection_ = std::move(selection);
    return true;
}

bool SceneStore::commitAtomicBatch() {
    if (!history_.recording() || history_.failed) return false;
    auto& entries = history_.pending();
    if (entries.empty()) { history_.close(); batchSelection_ = {}; return true; }

    HistoryEntry combined;
    combined.label = "Atomic Batch";
    size_t ops = 0, leases = 0;
    u64 stagedBytes = 0;
    for (const auto& entry : entries) {
        ops += entry.ops.size();
        combined.hasAuthor |= entry.hasAuthor;
        leases += entry.textureLeases.size();
        stagedBytes += entry.approxBytes();
    }
    // Reserve all merge scratch before moving any inverse. A single entry
    // transfers its vectors directly. The old Redo branch is still live.
    const u64 scratch = entries.size() == 1 ? 0 : ops * sizeof(HistoryOp) + leases * sizeof(Guid128);
#if defined(__cpp_exceptions)
    try {
#endif
        if (!history_.prepareCommit(historyBytes(), scratch)) return false;
        if (entries.size() > 1) {
            combined.ops.reserve(ops);
            combined.textureLeases.reserve(leases);
        }
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) { return false; }
#endif
    if (entries.size() == 1) {
        combined.textureLeases = std::move(entries.front().textureLeases);
    } else {
        for (auto& entry : entries) {
            combined.textureLeases.insert(combined.textureLeases.end(), entry.textureLeases.begin(), entry.textureLeases.end());
        }
        // Transfer every lease (including repeated owners) with its reference
        // count. No image can be freed between staging and publication.
    }
    historyBytes_ -= std::min(historyBytes_, stagedBytes);
    history_.combine(combined);
    batchSelection_ = {};
    publishHistory(std::move(combined));
    return true;
}

bool SceneStore::rollbackAtomicBatch() {
    if (!history_.recording()) return false;
    u64 stagedBytes = 0;
    for (const auto& entry : history_.pending()) stagedBytes += entry.approxBytes();
    bool restored = true;
    const auto rollback = history_.rollback();
    for (size_t i = 0; i < rollback.count; ++i) {
        auto& entry = history_.pending()[rollback.index(i)];
        if (!replayHistory(entry, editor::replayOrder(entry.ops.size(), true))) restored = false;
    }
    std::vector<EntityId> selected(batchSelection_.ordered.size());
    EntityId focus;
    if (editor::writeSelection({batchSelection_.ordered, batchSelection_.primary}, std::span(selected), focus,
                               EntityId::invalid(), [&](Guid128 id, u32) { return findByGuid(id); }))
        setSelectionWithPrimary(selected, focus);
    else restored = false;
    for (const auto& entry : history_.pending()) {
        adjustHistoryTextureLeases(entry, false);
        adjustHistoryMeshLeases(entry, false);
    }
    historyBytes_ -= std::min(historyBytes_, stagedBytes);
    history_.close();
    batchSelection_ = {};
    refreshHistoryTextureBytes();
    return restored;
}

void SceneStore::enforceHistoryBudget(const std::vector<HistoryEntry>* protectedBranch) {
    if (history_.recording()) {
        if (historyBytes() > history_.limit) history_.failed = true;
        return;
    }
    // Include unused stack capacity and both branches. Prefer releasing empty
    // slots before discarding another chronological action.
    if (historyBytes() > kMaxHistoryBytes) {
        history_.branch(true).shrink_to_fit();
        history_.branch(false).shrink_to_fit();
        historyTextureRefs_.shrink_to_fit();
    }
    for (;;) {
        const auto cut = history_.cut(historyBytes(), kMaxHistoryBytes, protectedBranch);
        using enum editor::HistoryAction;
        if (cut.action == Keep) break;
        if (cut.action == Blocked) {
            // Never cannibalize a just-transferred Undo/Redo entry (C-16).
            if (!protectedBranch) clearHistory();
            break;
        }
        auto& stack = cut.action == RetireUndo ? history_.branch(true) : history_.branch(false);
        size_t n = 0;
        if (historyTextureRefs_.empty()) {
            std::vector<u64> weights;
            weights.reserve(cut.available);
            for (size_t i = 0; i < cut.available; ++i) weights.push_back(stack[i].approxBytes());
            n = editor::history::computeBudgetEvictionPrefix(weights, cut.available, cut.count,
                                                             historyBytes(), kMaxHistoryBytes, 128u);
            for (size_t i = 0; i < n; ++i) {
                const auto& victim = stack[i];
                historyBytes_ -= std::min(historyBytes_, victim.approxBytes());
                adjustHistoryMeshLeases(victim, false);
            }
        } else {
            // The linked texture charge can fall as an entry releases its last
            // lease. Recheck the actual resident cost while freeing one prefix.
            const auto target = kMaxHistoryBytes - kMaxHistoryBytes / 128;
            do {
                const auto& victim = stack[n++];
                historyBytes_ -= std::min(historyBytes_, victim.approxBytes());
                adjustHistoryTextureLeases(victim, false);
                adjustHistoryMeshLeases(victim, false);
                if (!victim.textureLeases.empty()) refreshHistoryTextureBytes();
            } while (n < cut.count || (n < cut.available && historyBytes() > target &&
                     (historyBytes() > kMaxHistoryBytes || n + 1 < cut.available)));
        }
        history_.retire(cut.action == RetireUndo, n);
        if (historyBytes() > kMaxHistoryBytes) stack.shrink_to_fit();
        if (historyMeshRefs_.empty()) std::unordered_map<u32, HistoryMeshSlotRefs>{}.swap(historyMeshRefs_);
        refreshHistoryTextureBytes();
        ++historyEvictionRevision_;
    }
}

void SceneStore::adjustHistoryMeshEntityRef(u32 mi, Guid128 ownerGuid, bool retain) {
    if (mi == kInvalidU32) return;
    if (retain) {
        auto& s = historyMeshRefs_[mi];
        ++s.totalEntityRefs;
        if (s.multiGuids.ptr) {
            (*s.multiGuids.ptr)[ownerGuid] += 1u;
        } else if (s.singleCount == 0u) {
            s.singleGuid = ownerGuid;
            s.singleCount = 1u;
        } else if (s.singleGuid == ownerGuid) {
            ++s.singleCount;
        } else {
            s.multiGuids.ptr = std::make_unique<std::unordered_map<Guid128, u32, Guid128Hash>>();
            s.multiGuids.ptr->emplace(s.singleGuid, s.singleCount);
            (*s.multiGuids.ptr)[ownerGuid] += 1u;
            s.singleGuid = Guid128{};
            s.singleCount = 0u;
        }
    } else {
        auto it = historyMeshRefs_.find(mi);
        if (it == historyMeshRefs_.end()) return;
        auto& s = it->second;
        if (s.totalEntityRefs > 0u) --s.totalEntityRefs;
        if (s.multiGuids.ptr) {
            auto git = s.multiGuids.ptr->find(ownerGuid);
            if (git != s.multiGuids.ptr->end()) {
                if (git->second > 1u) --git->second;
                else s.multiGuids.ptr->erase(git);
            }
            if (s.multiGuids.ptr->size() == 1u) {
                const auto only = *s.multiGuids.ptr->begin();
                s.singleGuid = only.first;
                s.singleCount = only.second;
                s.multiGuids.ptr.reset();
            } else if (s.multiGuids.ptr->empty()) {
                s.multiGuids.ptr.reset();
                s.singleGuid = Guid128{};
                s.singleCount = 0u;
            }
        } else if (s.singleGuid == ownerGuid && s.singleCount > 0u) {
            --s.singleCount;
            if (s.singleCount == 0u) s.singleGuid = Guid128{};
        }
        if (s.totalEntityRefs == 0u && s.customLeaseRefs == 0u) {
            historyMeshRefs_.erase(it);
        }
    }
}

void SceneStore::adjustHistoryMeshCustomRef(u32 mi, bool retain) {
    if (mi == kInvalidU32) return;
    if (retain) {
        ++historyMeshRefs_[mi].customLeaseRefs;
    } else {
        auto it = historyMeshRefs_.find(mi);
        if (it == historyMeshRefs_.end()) return;
        if (it->second.customLeaseRefs > 0u) --it->second.customLeaseRefs;
        if (it->second.totalEntityRefs == 0u && it->second.customLeaseRefs == 0u) {
            historyMeshRefs_.erase(it);
        }
    }
}

void SceneStore::adjustHistoryMeshLeases(const HistoryEntry& entry, bool retain) {
    for (const auto& op : entry.ops) {
        std::visit([&](const auto& item) {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, HistoryEntityCreateOp> || std::is_same_v<T, HistoryEntityDeleteOp>) {
                if (item.snap.meshIndex != kInvalidU32) {
                    adjustHistoryMeshEntityRef(item.snap.meshIndex, item.snap.guid, retain);
                }
            } else if constexpr (std::is_same_v<T, HistoryBatchDeleteOp>) {
                for (const auto& rec : item.records) {
                    if (rec.meshIndex != kInvalidU32) {
                        adjustHistoryMeshEntityRef(rec.meshIndex, rec.guid, retain);
                    }
                }
            } else if constexpr (std::is_same_v<T, HistoryLocalizeOp>) {
                if (item.displayMesh != kInvalidU32) adjustHistoryMeshEntityRef(item.displayMesh, item.owner, retain);
            } else if constexpr (std::is_same_v<T, HistoryEntityMetaOp>) {
                if (const auto* mb = std::get_if<MetaBeforeAfter<MetaMeshBinding>>(&item.payload)) {
                    if (mb->before.meshIndex != kInvalidU32) {
                        adjustHistoryMeshEntityRef(mb->before.meshIndex, item.entityGuid, retain);
                    }
                    if (mb->after.meshIndex != kInvalidU32) {
                        adjustHistoryMeshEntityRef(mb->after.meshIndex, item.entityGuid, retain);
                    }
                }
            } else if constexpr (std::is_same_v<T, HistoryCustomOp>) {
                for (u32 mi : item.meshLeases) {
                    if (mi != kInvalidU32) adjustHistoryMeshCustomRef(mi, retain);
                }
            }
        }, op);
    }
}

void SceneStore::collectLiveMeshSlots(u32 slotCount, std::vector<u8>& outLiveMask) const {
    outLiveMask.assign(slotCount, 0u);
    if (slotCount == 0u) return;
    const size_t limit = std::min<size_t>(slotCount, liveMeshRefCounts_.size());
    for (size_t i = 0u; i < limit; ++i) {
        if (liveMeshRefCounts_[i] > 0u) outLiveMask[i] = 1u;
    }
}

void SceneStore::collectReferencedMeshSlots(u32 slotCount, std::vector<u8>& outReferencedMask) const {
    collectLiveMeshSlots(slotCount, outReferencedMask);
    if (slotCount == 0u) return;
    for (const auto& [mi, refs] : historyMeshRefs_) {
        (void)refs;
        if (mi < slotCount) outReferencedMask[mi] = 1u;
    }
}

bool SceneStore::isMeshSlotReferencedAnywhere(u32 meshIdx) const {
    return meshIdx != kInvalidU32 &&
           ((meshIdx < liveMeshRefCounts_.size() && liveMeshRefCounts_[meshIdx] > 0u) ||
            historyMeshRefs_.contains(meshIdx));
}

bool SceneStore::isMeshSlotShared(EntityId owner, u32 meshIdx, bool includeCustomLeases) const {
    if (meshIdx == kInvalidU32) return false;
    const u32 slot = (owner.isValid() && isAlive(owner)) ? handles_.toDense(owner) : kInvalidU32;
    const u32 liveCount = (meshIdx < liveMeshRefCounts_.size()) ? liveMeshRefCounts_[meshIdx] : 0u;
    const bool ownerHolds = (slot != kInvalidU32 && meshIndices_[slot] == meshIdx);
    if (liveCount > (ownerHolds ? 1u : 0u)) return true;
    const Guid128 ownerGuid = (slot != kInvalidU32) ? guids_[slot] : Guid128{};
    return isMeshSlotReferencedInHistory(meshIdx, ownerGuid, includeCustomLeases);
}

bool SceneStore::isMeshSlotReferencedInHistory(u32 meshIdx, Guid128 ignoreSameEntityGuid, bool includeCustomLeases) const {
    if (meshIdx == kInvalidU32) return false;
    const auto it = historyMeshRefs_.find(meshIdx);
    if (it == historyMeshRefs_.end()) return false;
    const auto& s = it->second;
    if (includeCustomLeases && s.customLeaseRefs > 0u) return true;
    if (s.totalEntityRefs == 0u) return false;
    if (!ignoreSameEntityGuid.isValid()) return true;
    if (s.multiGuids.ptr) return true;
    return s.singleGuid != ignoreSameEntityGuid;
}

u32 SceneStore::reclaimUnreferencedMeshes(std::vector<CanonicalMesh>& meshes, std::vector<u32>* outFreeSlots) const {
    std::vector<u8> refMask;
    const u32 n = static_cast<u32>(meshes.size());
    collectReferencedMeshSlots(n, refMask);
    u32 reclaimed = 0u;
    for (u32 i = 0; i < n; ++i) {
        if (refMask[i] == 0u) {
            // An empty interior slot can still retain cleared arrays or auxiliary channels.
            if (!meshes[i].name.empty() || canonicalMeshHeapBytes(meshes[i]) != 0u) {
                // Assigning an empty string can keep the old name allocation.
                std::string{}.swap(meshes[i].name);
                meshes[i] = CanonicalMesh{};
                ++reclaimed;
            }
        }
    }
    u32 newSize = n;
    while (newSize > 0u && refMask[newSize - 1u] == 0u) {
        --newSize;
    }
    if (newSize < n) {
        meshes.resize(newSize);
        refMask.resize(newSize);
    }
    if (outFreeSlots) {
        outFreeSlots->clear();
        for (u32 idx = newSize; idx > 0u; --idx) {
            if (refMask[idx - 1u] == 0u) outFreeSlots->push_back(idx - 1u);
        }
    }
    return reclaimed;
}

HistorySelection SceneStore::captureSelection() const {
    HistorySelection result{};
    result.ordered.reserve(selectionOrder().size());
    const auto primary = selectedEntity();
    for (const auto id : selectionOrder()) {
        result.ordered.push_back(guids_[handles_.toDense(id)]);
        if (id == primary) result.primary = result.ordered.back();
    }
    return result;
}

bool SceneStore::restoreSelection(const HistorySelection& saved) {
    std::vector<EntityId> restored(saved.ordered.size());
    EntityId primary;
    if (!editor::writeSelection({saved.ordered, saved.primary}, std::span(restored), primary,
                                EntityId::invalid(), [&](Guid128 id, u32) { return findByGuid(id); })) return false;
    setSelectionWithPrimary(restored, primary);
    return true;
}

bool SceneStore::exchangeSelection(HistorySelection& saved) {
    // Rollback discards staged entries and needs no Redo snapshot.
    if (history_.recording()) return restoreSelection(saved);
    auto live = captureSelection();
    if (!restoreSelection(saved)) return false;
    saved = std::move(live);
    return true;
}

namespace {

// Resolve each dependency at the point where replay consumes it. A group
// can be created, edited and removed within the same entry. Only changed
// links need scratch storage. Ordinary position edits allocate none.
class ReplayProjection {
    const SceneStore& scene;
    using Link = std::optional<Guid128>; // absent entity, root or parent
    struct Projected { Link parent; bool group; };
    std::optional<std::unordered_map<Guid128, Projected, Guid128Hash>> links;
    std::optional<std::unordered_map<Guid128, bool, Guid128Hash>>        materialPresence;
    std::optional<std::unordered_map<Guid128, std::string, Guid128Hash>> materialNames;
    size_t materialCount;
    u64 inverseBytes;
    size_t selected;
    std::optional<std::unordered_map<Guid128, u64, Guid128Hash>> authorSizes;

    void stashMesh(const HistoryEntityCreateOp& item) {
        const auto* meshes = scene.canonicalMeshes();
        if (!meshes) return;
        auto index = item.snap.meshIndex;
        if (index == kInvalidU32) {
            const auto id = scene.findByGuid(item.snap.guid);
            if (!id.isValid()) return;
            index = scene.meshIndices()[scene.toDense(id)];
        }
        if (index >= meshes->size()) return;
        const auto& mesh = (*meshes)[index];
        if (mesh.materialPalette.empty()) return;
        const auto grow = [&]<class T>(const std::vector<T>& saved, size_t count) {
            if (count > saved.capacity()) inverseBytes += (count - saved.capacity()) * sizeof(T);
        };
        grow(item.stashedMeshPaletteGuids, mesh.materialPalette.size());
        const auto& saved = item.stashedMeshTriMats;
        const auto capacity = saved.wide() == mesh.triMaterialIds.wide() ? saved.heapBytes() : 0u;
        if (mesh.triMaterialIds.byteSize() > capacity) inverseBytes += mesh.triMaterialIds.byteSize() - capacity;
    }

    // The same owner can be rebound several times in one atomic edit.
    // Project just its Object GUID. A file binding has no Object endpoint.
    std::optional<std::unordered_map<Guid128, Link, Guid128Hash>> sources;
    struct ProjectedProps {
        u32 flags = 0;
        std::string name;
    };
    std::optional<std::unordered_map<Guid128, ProjectedProps, Guid128Hash>> props;
    void projectProperty(Guid128 owner, u8 entityFlags, std::string_view name) {
        if (!props) return;
        const u32 f = ((entityFlags & kEntityVisible) ? editor::property::Visible : 0u) |
                      ((entityFlags & kEntityEnabled) ? editor::property::Enabled : 0u);
        props->insert_or_assign(owner, ProjectedProps{f, std::string(name)});
    }
    bool propertyBatch(const editor::property::PropertyBatch& batch, bool undo) {
        if (batch.edits.empty()) return false;
        for (const auto& edit : batch.edits) {
            if (!link(edit.owner)) return false;
            editor::property::PropertyTarget target{};
            if (props) {
                auto it = props->find(edit.owner);
                if (it == props->end()) {
                    const auto id = scene.findByGuid(edit.owner);
                    if (!id.isValid()) return false;
                    const u32 sl = scene.toDense(id);
                    const u32 f = ((scene.flags()[sl] & kEntityVisible) ? editor::property::Visible : 0u) |
                                  ((scene.flags()[sl] & kEntityEnabled) ? editor::property::Enabled : 0u);
                    it = props->emplace(edit.owner, ProjectedProps{f, scene.names()[sl]}).first;
                }
                if (!editor::property::resolvePropertyEdit(edit, {it->second.flags, it->second.name}, undo, target))
                    return false;
                const u32 fm = target.mask & editor::property::kFlagMask;
                it->second.flags = (it->second.flags & ~fm) | (target.flags & fm);
                if (target.mask & editor::property::Name) it->second.name.assign(target.name);
            } else {
                const auto id = scene.findByGuid(edit.owner);
                if (!id.isValid()) return false;
                const u32 sl = scene.toDense(id);
                const u32 f = ((scene.flags()[sl] & kEntityVisible) ? editor::property::Visible : 0u) |
                              ((scene.flags()[sl] & kEntityEnabled) ? editor::property::Enabled : 0u);
                if (!editor::property::resolvePropertyEdit(edit, {f, scene.names()[sl]}, undo, target))
                    return false;
            }
        }
        return true;
    }
    struct ProjectedTransform {
        SceneFrame local{};
        SceneFrame pivot{};
    };
    std::optional<std::unordered_map<Guid128, ProjectedTransform, Guid128Hash>> transforms;
    void projectTransform(Guid128 owner, const SceneFrame& local, const SceneFrame& pivot) {
        if (transforms) transforms->insert_or_assign(owner, ProjectedTransform{local, pivot});
    }
    void projectLocal(Guid128 owner, const SceneFrame& local) {
        if (!transforms) return;
        auto it = transforms->find(owner);
        if (it != transforms->end()) {
            it->second.local = local;
        } else {
            const auto id = scene.findByGuid(owner);
            const SceneFrame piv = id.isValid() ? scene.pivotFrames()[scene.toDense(id)] : SceneFrame{};
            transforms->emplace(owner, ProjectedTransform{local, piv});
        }
    }
    bool transformBatch(const editor::transform::TransformBatch& batch, bool undo) {
        using namespace editor::transform;
        if (batch.edits.empty()) return false;
        for (const auto& edit : batch.edits) {
            if (!link(edit.owner)) return false;
            TransformTarget target{};
            if (transforms) {
                auto it = transforms->find(edit.owner);
                if (it == transforms->end()) {
                    const auto id = scene.findByGuid(edit.owner);
                    if (!id.isValid()) return false;
                    const u32 sl = scene.toDense(id);
                    it = transforms->emplace(edit.owner, ProjectedTransform{scene.localFrames()[sl], scene.pivotFrames()[sl]}).first;
                }
                const u32 liveFlags = (scene.isCameraNavigated(edit.owner) ||
                                       scene.animation().entityTrackFingerprint(edit.owner) != 0u ||
                                       scene.isLivePoseOverridden(edit.owner))
                                      ? AllowLocalDrift : 0u;
                const TransformState cur{liveFlags, true, false, it->second.local, it->second.pivot, {1,0,0,0,1,0,0,0,1,0,0,0}};
                if (!resolveTransformEdit(edit, cur, undo, target)) return false;
                if (target.mask & Local) it->second.local = target.local;
                if (target.mask & Pivot) it->second.pivot = target.pivot;
            } else {
                const auto id = scene.findByGuid(edit.owner);
                if (!id.isValid()) return false;
                const u32 sl = scene.toDense(id);
                const u32 liveFlags = (scene.isCameraNavigated(edit.owner) ||
                                       scene.animation().entityTrackFingerprint(edit.owner) != 0u ||
                                       scene.isLivePoseOverridden(edit.owner))
                                      ? AllowLocalDrift : 0u;
                const TransformState cur{liveFlags, true, false, scene.localFrames()[sl], scene.pivotFrames()[sl], {1,0,0,0,1,0,0,0,1,0,0,0}};
                if (!resolveTransformEdit(edit, cur, undo, target)) return false;
            }
        }
        return true;
    }
    void projectSource(Guid128 owner, const InstanceParams& p) {
        if (sources) (*sources)[owner] = p.externalFile.empty() ? Link{p.sourceGuid} : Link{};
    }
    bool binding(const editor::InstanceBinding& edit, bool undo) {
        if (!link(edit.owner) || (edit.before.isValid() && !link(edit.before)) ||
            (edit.after.isValid() && !link(edit.after))) return false;
        if (!sources || !sources->contains(edit.owner)) {
            const auto id = scene.findByGuid(edit.owner);
            const auto* params = id.isValid() ? scene.instanceParams(id) : nullptr;
            if (!params) return false;
            if (!sources) {
                const auto* target = params->externalFile.empty()
                    ? editor::instanceTarget(edit, params->sourceGuid, undo) : nullptr;
                return target && (!target->isValid() || scene.isInstanceLinkValid(id, scene.findByGuid(*target)));
            }
            projectSource(edit.owner, *params);
        }
        auto& current = sources->at(edit.owner);
        const auto* next = current ? editor::instanceTarget(edit, *current, undo) : nullptr;
        if (!next) return false;
        current = *next;
        return true;
    }

    Link link(Guid128 guid) const {
        if (links) {
            const auto it = links->find(guid);
            if (it != links->end()) return it->second.parent;
        }
        const auto id = scene.findByGuid(guid);
        if (!id.isValid()) return {};
        const auto p = scene.parentSlots()[scene.toDense(id)];
        return p == kInvalidU32 ? Guid128{} : scene.guids()[p];
    }
    bool group(Guid128 guid) const {
        if (links) {
            const auto it = links->find(guid);
            if (it != links->end()) return it->second.group;
        }
        const auto id = scene.findByGuid(guid);
        return id.isValid() && scene.kinds()[scene.toDense(id)] == EntityKind::Group;
    }
    void write(Guid128 guid, Link parent, bool isGroup = false) {
        if (!links) links.emplace();
        links->insert_or_assign(guid, Projected{parent, isGroup});
    }
    bool lifetime(Guid128 guid, Guid128 parent, bool restore, bool isGroup = false) {
        auto current = link(guid);
        const bool present = !parent.isValid() || link(parent).has_value();
        if (!editor::writeOwnerLink(current, {guid, parent}, present, restore)) return false;
        write(guid, current, restore && isGroup);
        return true;
    }
    bool lifetime(const EntitySnapshot& snap, bool restore) {
        if (restore && snap.hasInstance) projectSource(snap.guid, snap.instanceParams);
        if (restore) projectProperty(snap.guid, snap.flags, snap.name);
        else if (props) props->erase(snap.guid);
        if (restore) projectTransform(snap.guid, snap.local, snap.pivot);
        else if (transforms) transforms->erase(snap.guid);
        const bool isGroup = snap.kind == EntityKind::Group;
        if (isGroup && !restore && !group(snap.guid)) return false;
        if (snap.groupPayload) {
            if (restore && (!snap.local.finite() || !snap.pivot.finite())) return false;
            if (!restore) {
                const auto id = scene.findByGuid(snap.guid);
                if (id.isValid() && (!scene.localFrames()[scene.toDense(id)].finite() ||
                                     !scene.pivotFrames()[scene.toDense(id)].finite())) return false;
            }
        }
        return lifetime(snap.guid, snap.parentGuid, restore, isGroup);
    }
    bool move(Guid128 guid, Guid128 parent) {
        if (!link(guid)) return false;
        // A stale destination can still exist but now lie below the child.
        for (auto p = parent; p.isValid();) {
            if (p == guid) return false;
            const auto next = link(p);
            if (!next) return false;
            p = *next;
        }
        write(guid, parent, group(guid));
        return true;
    }
    bool selection(const HistorySelection& saved, bool exchange = false) {
        if (exchange) inverseBytes = inverseBytes - vectorHeapBytes(saved.ordered) + selected * sizeof(Guid128);
        selected = saved.ordered.size();
        u32 ordinal;
        if (!editor::selectionFocus({saved.ordered, saved.primary}, ordinal)) return false;
        for (const auto guid : saved.ordered) if (!link(guid)) return false;
        return true;
    }

public:
    u64 bytes() const { return inverseBytes; }
    ReplayProjection(const SceneStore& source, std::span<const HistoryOp> ops, u64 bytes)
        : scene(source), materialCount(source.materials().size()), inverseBytes(bytes),
          selected(source.selectionOrder().size()) {
        if (ops.size() > 1 && std::any_of(ops.begin(), ops.end(), [](const HistoryOp& op) {
            return std::holds_alternative<editor::InstanceBinding>(op);
        })) sources.emplace();
        if (ops.size() > 1 && std::any_of(ops.begin(), ops.end(), [](const HistoryOp& op) {
            return std::holds_alternative<editor::property::PropertyBatch>(op);
        })) props.emplace();
        if (ops.size() > 1 && std::any_of(ops.begin(), ops.end(), [](const HistoryOp& op) {
            return std::holds_alternative<editor::transform::TransformBatch>(op);
        })) transforms.emplace();
    }

    bool accept(const HistoryOp& op, bool undo) {
        return std::visit([&](const auto& item) -> bool {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, HistoryEntityCreateOp>) {
                if (!lifetime(item.snap, !undo)) return false;
                if (undo) stashMesh(item);
                if (!undo && !item.prunedPlantMaterials.empty()) {
                    for (const auto& pm : item.prunedPlantMaterials) {
                        if (pm.record.uid.isValid()) {
                            if (!materialPresence) materialPresence.emplace();
                            const bool exists = materialPresence->contains(pm.record.uid)
                                ? (*materialPresence)[pm.record.uid]
                                : (scene.findMaterialByGuid(pm.record.uid) != kInvalidU32);
                            if (!exists) {
                                (*materialPresence)[pm.record.uid] = true;
                                if (!materialNames) materialNames.emplace();
                                (*materialNames)[pm.record.uid] = pm.record.name;
                                ++materialCount;
                            }
                        } else {
                            ++materialCount;
                        }
                    }
                }
                return true;
            } else if constexpr (std::is_same_v<T, HistoryEntityDeleteOp>) {
                if (!lifetime(item.snap, undo)) return false;
                for (size_t ci = 0; ci < item.detachedChildren.size(); ++ci) {
                    const auto child = item.detachedChildren[ci];
                    if (!move(child, undo ? item.snap.guid : Guid128{})) return false;
                    if (undo && ci < item.detachedChildLocals.size()) projectLocal(child, item.detachedChildLocals[ci]);
                }
                return true;
            } else if constexpr (std::is_same_v<T, HistoryBatchDeleteOp>) {
                for (const auto& rec : item.records) {
                    if (!lifetime(rec.guid, {}, undo)) return false;
                    if (undo) {
                        projectProperty(rec.guid, rec.flags, "");
                        projectTransform(rec.guid, rec.local, SceneFrame{});
                    } else {
                        if (props) props->erase(rec.guid);
                        if (transforms) transforms->erase(rec.guid);
                    }
                }
                return true;
            } else if constexpr (std::is_same_v<T, HistoryReparentOp>) {
                const auto current = link(item.edit.owner);
                const auto* next = current ? editor::parentTarget(item.edit, *current, undo) : nullptr;
                if (!next || (item.selection && !selection(*item.selection, true)) ||
                    !move(item.edit.owner, next->parent)) return false;
                projectLocal(item.edit.owner, next->local);
                return true;
            } else if constexpr (std::is_same_v<T, HistoryRowsOp>) {
                if (!selection(item.selection, true)) return false;
                if (item.expandedOwner.isValid() && !link(item.expandedOwner)) return false;
                if (item.placements.empty()) return false;
                for (const auto& p : item.placements)
                    if (!link(p.owner) || (p.neighbor.isValid() && !link(p.neighbor))) return false;
                return true;
            } else if constexpr (std::is_same_v<T, HistoryPositionOp>) {
                if (!link(item.owner) || !editor::validPosition(undo ? item.change.before : item.change.after)) return false;
                if (transforms) {
                    SceneFrame cur{};
                    if (auto it = transforms->find(item.owner); it != transforms->end()) cur = it->second.local;
                    else if (const auto id = scene.findByGuid(item.owner); id.isValid()) cur = scene.localFrames()[scene.toDense(id)];
                    if (!item.apply(cur, undo)) return false;
                    projectLocal(item.owner, cur);
                }
                return true;
            } else if constexpr (std::is_same_v<T, editor::transform::TransformBatch>) {
                return transformBatch(item, undo);
            } else if constexpr (std::is_same_v<T, HistoryEntityMetaOp>) {
                if (const auto* p = std::get_if<MetaBeforeAfter<InstanceParams>>(&item.payload))
                    projectSource(item.entityGuid, undo ? p->before : p->after);
                return link(item.entityGuid).has_value();
            } else if constexpr (std::is_same_v<T, editor::InstanceBinding>) {
                return binding(item, undo);
            } else if constexpr (std::is_same_v<T, editor::property::PropertyBatch>) {
                return propertyBatch(item, undo);
            } else if constexpr (std::is_same_v<T, HistoryMaterialOp>) {
                auto hasMat = [&](Guid128 uid) -> bool {
                    if (!uid.isValid()) return false;
                    if (materialPresence) {
                        if (auto it = materialPresence->find(uid); it != materialPresence->end()) return it->second;
                    }
                    return scene.findMaterialByGuid(uid) != kInvalidU32;
                };
                if (!item.isAdd) {
                    const bool okMat = (item.afterMat.uid.isValid() && hasMat(item.afterMat.uid)) ||
                                       (item.beforeMat.uid.isValid() && hasMat(item.beforeMat.uid)) ||
                                       item.materialIndex < materialCount;
                    if (okMat) {
                        const auto& targetMat = undo ? item.beforeMat : item.afterMat;
                        if (targetMat.uid.isValid()) {
                            if (!materialNames) materialNames.emplace();
                            (*materialNames)[targetMat.uid] = targetMat.name;
                        }
                    }
                    return okMat;
                }
                if (undo) {
                    if (!materialCount) return false;
                    if (item.afterMat.uid.isValid()) {
                        if (!hasMat(item.afterMat.uid)) return false;
                        if (!materialPresence) materialPresence.emplace();
                        (*materialPresence)[item.afterMat.uid] = false;
                        if (materialNames) materialNames->erase(item.afterMat.uid);
                    } else if (item.materialIndex >= materialCount) {
                        return false;
                    }
                    --materialCount;
                } else {
                    if (item.afterMat.uid.isValid()) {
                        if (hasMat(item.afterMat.uid)) return false;
                        if (!materialPresence) materialPresence.emplace();
                        (*materialPresence)[item.afterMat.uid] = true;
                        if (!materialNames) materialNames.emplace();
                        (*materialNames)[item.afterMat.uid] = item.afterMat.name;
                    }
                    ++materialCount;
                }
                return true;
            } else if constexpr (std::is_same_v<T, HistoryMaterialPruneOp>) {
                const auto& nextMats = undo ? item.beforeMats : item.afterMats;
                if (!materialPresence) materialPresence.emplace();
                if (!materialNames) materialNames.emplace();
                for (const auto& m : item.beforeMats) {
                    if (m.uid.isValid()) (*materialPresence)[m.uid] = false;
                }
                for (const auto& m : item.afterMats) {
                    if (m.uid.isValid()) (*materialPresence)[m.uid] = false;
                }
                for (const auto& m : nextMats) {
                    if (m.uid.isValid()) {
                        (*materialPresence)[m.uid] = true;
                        (*materialNames)[m.uid] = m.name;
                    }
                }
                materialCount = nextMats.size();
                return true;
            } else if constexpr (std::is_same_v<T, editor::history::SelectionEdit>) {
                for (const auto& key : item.keys) if (!link(key.owner)) return false;
                const bool apply = undo ? ((item.modeFlags & editor::history::kSelApplyUndo) != 0u)
                                        : ((item.modeFlags & editor::history::kSelApplyRedo) != 0u);
                if (!apply) return true;
                const HistorySelection sel{undo ? item.beforeOrdered : item.afterOrdered,
                                           undo ? item.beforePrimary : item.afterPrimary};
                return selection(sel);
            } else if constexpr (std::is_same_v<T, editor::history::RowOrderEdit>) {
                for (const auto& key : item.keys) if (!link(key.owner)) return false;
                if ((item.flags & editor::history::kRowOrderHasFold) &&
                    item.foldOwner.isValid() && !link(item.foldOwner)) return false;
                return true;
            } else if constexpr (std::is_same_v<T, editor::history::ParamDeltaEdit>) {
                if (!link(item.owner)) return false;
                return true;
            } else if constexpr (std::is_same_v<T, editor::history::MaterialDeltaEdit>) {
                using K = editor::history::MaterialOpKind;
                if (item.opKind == K::Rename) {
                    if (!item.targetGuid.isValid()) return false;
                    bool exists = false;
                    std::string_view curName;
                    if (materialPresence && materialPresence->contains(item.targetGuid)) {
                        exists = (*materialPresence)[item.targetGuid];
                        if (exists && materialNames && materialNames->contains(item.targetGuid)) {
                            curName = (*materialNames)[item.targetGuid];
                        } else if (exists) {
                            const u32 idx = scene.findMaterialByGuid(item.targetGuid);
                            if (idx != kInvalidU32) curName = scene.materials()[idx].name;
                        }
                    } else {
                        const u32 idx = scene.findMaterialByGuid(item.targetGuid);
                        if (idx != kInvalidU32) { exists = true; curName = scene.materials()[idx].name; }
                    }
                    editor::history::MaterialTarget tgt{};
                    if (editor::history::resolveMaterialDelta(item, {exists, curName}, undo, tgt) != editor::history::Status::Ok) {
                        return false;
                    }
                    if (!materialNames) materialNames.emplace();
                    (*materialNames)[item.targetGuid] = std::string(tgt.name);
                    return true;
                }
                if (item.opKind == K::AssignBase || item.opKind == K::NamedSurface) {
                    return link(item.targetGuid).has_value();
                }
                return true;
            } else if constexpr (std::is_same_v<T, HistoryLocalizeOp>) {
                if (undo) projectSource(item.owner, item.source);
                return link(item.owner).has_value() && (!undo || selection(item.before));
            } else if constexpr (std::is_same_v<T, HistorySelectionOp>) {
                for (const auto& key : item.keys) if (!link(key.guid)) return false;
                return selection(undo ? item.before : item.after);
            } else if constexpr (std::is_same_v<T, HistoryMotionOp>) {
                for (auto owner : item.owners) if (!link(owner)) return false;
                return true;
            } else if constexpr (std::is_same_v<T, HistoryAuthorOp>) {
                // The first swap saves the live envelope. Later edits to the
                // same owner save the preceding projection, never another copy.
                if (!authorSizes) authorSizes.emplace();
                auto [slot, first] = authorSizes->try_emplace(item.owner, 0);
                if (first) {
                    if (const auto* live = scene.authorData().find(item.owner))
                        slot->second = authorEnvelopeHeapBytes(*live);
                }
                const auto next = authorEnvelopeHeapBytes(item.alternate);
                inverseBytes = inverseBytes - next + std::exchange(slot->second, next);
                return !item.owner.isValid() || link(item.owner).has_value();
            } else {
                static_assert(std::is_same_v<T, HistoryCustomOp>);
                // Some selection callbacks are intentionally Undo-only.
                return bool(item.sceneUndoFn) || bool(item.undoFn);
            }
        }, op);
    }
};

} // namespace

// Capture just the active parameter type. Gestures and commands publish the
// same history records, including changes to an automatically assigned name.
static void visitAttributes(const SceneStore& scene, EntityId id, auto&& read) {
    using Field = EntityMetaField;
    switch (scene.kinds()[scene.toDense(id)]) {
    case EntityKind::Light:       read(Field::LightParams, scene.lightParams(id)); break;
    case EntityKind::Cloner:      read(Field::ClonerParams, scene.clonerParams(id)); break;
    case EntityKind::Extrude:     read(Field::ExtrudeParams, scene.extrudeParams(id)); break;
    case EntityKind::Lathe:       read(Field::LatheParams, scene.latheParams(id)); break;
    case EntityKind::Sweep:       read(Field::SweepParams, scene.sweepParams(id)); break;
    case EntityKind::Unite:       read(Field::UniteParams, scene.uniteParams(id)); break;
    case EntityKind::Boolean:     read(Field::BooleanParams, scene.booleanParams(id)); break;
    case EntityKind::Symmetry:    read(Field::SymmetryParams, scene.symmetryParams(id)); break;
    case EntityKind::Camera:      read(Field::CameraParams, scene.cameraParams(id)); break;
    case EntityKind::SplinePatch:
    case EntityKind::Spline:
        if (const auto* p = scene.splinePatchParams(id)) read(Field::SplinePatchParams, p);
        else read(Field::SplineData, scene.splineData(id));
        break;
    case EntityKind::ParamSolid:  read(Field::ParamSolidDesc, scene.paramSolidDesc(id)); break;
    case EntityKind::ParamSpline: read(Field::ParamSplineDesc, scene.paramSplineDesc(id)); break;
    case EntityKind::Plant:       read(Field::PlantParams, scene.plantParams(id)); break;
    case EntityKind::StockAsset:  read(Field::StockAssetParams, scene.stockAssetParams(id)); break;
    case EntityKind::Instance:    read(Field::InstanceParams, scene.instanceParams(id)); break;
    case EntityKind::Target:      read(Field::TargetParams, scene.targetParams(id)); break;
    default: break;
    }
}

std::vector<SceneStore::AttributeEdit> SceneStore::beginAttributes(std::span<const EntityId> ids) const {
    std::vector<AttributeEdit> edits;
    edits.reserve(ids.size());
    for (const auto id : ids) {
        if (!isAlive(id)) continue;
        const auto slot = toDense(id);
        visitAttributes(*this, id, [&]<class T>(EntityMetaField field, const T* p) {
            if (p) edits.push_back({names_[slot], HistoryEntityMetaOp::make(guids_[slot], field, *p, T{})});
        });
    }
    return edits;
}

void SceneStore::finishAttributes(std::vector<AttributeEdit>& edits, const char* label) {
    HistoryEntry entry{};
    for (auto& [name, edit] : edits) {
        const auto guid = edit.entityGuid;
        const auto id = findByGuid(guid);
        if (!isAlive(id)) continue;
        const auto& current = names_[toDense(id)];
        if (name != current) {
            if (label) {
                editor::property::PropertyBatch nameBatch;
                const editor::property::PropertyRequest req{guid, 0u, editor::property::Name, 0u, name, current};
                if (editor::property::planPropertyEdits({&req, 1}, nameBatch) == editor::property::PlanStatus::Ok && !nameBatch.empty())
                    entry.ops.emplace_back(std::move(nameBatch));
            } else setName(id, std::move(name));
        }
        visitAttributes(*this, id, [&]<class T>(EntityMetaField field, const T* p) {
            auto* values = std::get_if<MetaBeforeAfter<T>>(&edit.payload);
            if (!p || !values || field != edit.field) return;
            if constexpr (requires { values->before == *p; }) if (values->before == *p) return;
            if (label) {
                values->after = *p;
                entry.ops.emplace_back(std::move(edit));
            } else {
                HistoryOp op = std::move(edit);
                applyHistoryOp(op, true, false);
            }
        });
    }
    edits.clear();
    if (!entry.ops.empty()) {
        entry.label = label;
        commitHistory(std::move(entry));
    }
}

bool SceneStore::applyHistoryOp(HistoryOp& op, bool isUndo, bool unchanged) {
    bool ok = true;
    std::visit([&](auto& item) {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, editor::transform::TransformBatch>) {
            using namespace editor::transform;
            std::vector<std::pair<EntityId, TransformTarget>> resolved;
            resolved.reserve(item.edits.size());
            for (const auto& edit : item.edits) {
                const auto targetId = findByGuid(edit.owner);
                if (!targetId.isValid()) { ok = false; break; }
                const u32 sl = handles_.toDense(targetId);
                const u32 liveFlags = (isCameraNavigated(edit.owner) ||
                                       animation_.entityTrackFingerprint(edit.owner) != 0u ||
                                       isLivePoseOverridden(edit.owner))
                                      ? AllowLocalDrift : 0u;
                const TransformState cur{liveFlags, true, false, localTransforms_[sl], localPivots_[sl], {1,0,0,0,1,0,0,0,1,0,0,0}};
                TransformTarget tgt{};
                if (!resolveTransformEdit(edit, cur, isUndo, tgt)) { ok = false; break; }
                resolved.emplace_back(targetId, tgt);
            }
            if (ok) {
                for (const auto& [targetId, tgt] : resolved) {
                    if (tgt.mask & Pivot) setLocalPivot(targetId, tgt.pivot);
                    if (tgt.mask & Local) {
                        setLocalTransform(targetId, tgt.local);
                        livePoseOverridden_.erase(tgt.owner);
                    }
                }
                replayFrozenPivots(item.frozenPivots, isUndo);
            }
        } else if constexpr (std::is_same_v<T, HistoryEntityCreateOp>) {
            // replayHistory batches entity removals for the whole transaction.
            if (isUndo) { ok = false; return; }
            if (!item.prunedPlantMaterials.empty()) {
                for (size_t pi = item.prunedPlantMaterials.size(); pi-- > 0;) {
                    const auto& pm = item.prunedPlantMaterials[pi];
                    if (!pm.record.uid.isValid() || findMaterialByGuid(pm.record.uid) == kInvalidU32) {
                        insertMaterialAtAndRemap(pm.originalIndex, pm.record);
                    }
                }
                item.prunedPlantMaterials.clear();
            }
            EntityId restored = findByGuid(item.snap.guid);
            if (!restored.isValid()) {
                restored = restoreEntitySnapshot(item.snap);
                if (!restored.isValid()) ok = false;
            }
            if (restored.isValid()) {
                if (item.hasStashedPlantBinding) {
                    PlantMaterialBinding restoredBind = item.stashedPlantBinding;
                    restoredBind.barkMatId    = item.stashedBarkMatGuid.isValid() ? findMaterialByGuid(item.stashedBarkMatGuid) : kInvalidU32;
                    restoredBind.foliageMatId = item.stashedFoliageMatGuid.isValid() ? findMaterialByGuid(item.stashedFoliageMatGuid) : kInvalidU32;
                    if (restoredBind.barkMatId != kInvalidU32 || restoredBind.foliageMatId != kInvalidU32) {
                        plantMatBindings_[restored.raw] = std::move(restoredBind);
                    }
                }
                if (!item.stashedMeshPaletteGuids.empty() && canonicalMeshesMut_ &&
                    item.snap.meshIndex < canonicalMeshesMut_->size()) {
                    auto& cm = (*canonicalMeshesMut_)[item.snap.meshIndex];
                    cm.materialPalette.resize(item.stashedMeshPaletteGuids.size());
                    for (size_t pi = 0; pi < item.stashedMeshPaletteGuids.size(); ++pi) {
                        const Guid128& pg = item.stashedMeshPaletteGuids[pi];
                        const u32 resolved = pg.isValid() ? findMaterialByGuid(pg) : kInvalidU32;
                        cm.materialPalette[pi] = (resolved != kInvalidU32) ? resolved : 0u;
                    }
                    if (!item.stashedMeshTriMats.empty()) cm.triMaterialIds = item.stashedMeshTriMats;
                    ++meshPaletteRevision_;
                }
            }
        } else if constexpr (std::is_same_v<T, HistoryEntityDeleteOp>) {
            if (!isUndo) { ok = false; return; }
            EntityId restored = findByGuid(item.snap.guid);
            if (!restored.isValid()) restored = restoreEntitySnapshot(item.snap);
            if (!restored.isValid()) ok = false;
            if (restored.isValid()) {
                const u32 rSlot = handles_.toDense(restored);
                for (size_t childIndex = 0; childIndex < item.detachedChildren.size(); ++childIndex) {
                    const Guid128 cGuid = item.detachedChildren[childIndex];
                    EntityId cid = findByGuid(cGuid);
                    if (cid.isValid() && !isAncestorOf(cid, restored)) {
                        const u32 cs = handles_.toDense(cid);
                        parentSlots_[cs] = rSlot;
                        // Exact authored locals are authoritative. Older
                        // external history producers can still omit them.
                        localTransforms_[cs] = childIndex < item.detachedChildLocals.size()
                                                   ? item.detachedChildLocals[childIndex]
                                                   : (kinds_[rSlot] == EntityKind::Cloner)
                                                   ? worldTransforms_[cs]
                                                   : SceneFrame::fromMm(Mat4d::mulAffine(Mat4d::inverseAffine(worldTransforms_[rSlot].millimetres()), worldTransforms_[cs].millimetres()));
                    }
                }
                depthOrderDirty_      = true;
                allTransformsDirty_   = true;
                fullGpuUploadPending_ = true;
                ++structureRevision_; ++cadStructureRevision_;
                ++transformRevision_;
            }
        } else if constexpr (std::is_same_v<T, HistoryBatchDeleteOp>) {
            if (isUndo) {
                restoreCompactMeshBatch(item.records);
                if (history_.recording()) for (const auto& rec : item.records) if (!findByGuid(rec.guid).isValid()) ok = false;
            } else {
                std::vector<EntityId> toKill;
                toKill.reserve(item.records.size());
                for (const auto& rec : item.records) {
                    const EntityId id = findByGuid(rec.guid);
                    if (id.isValid()) toKill.push_back(id);
                }
                if (!toKill.empty()) destroyEntitiesBatch(toKill);
            }
        } else if constexpr (std::is_same_v<T, editor::InstanceBinding>) {
            const auto id = findByGuid(item.owner);
            const auto* current = id.isValid() ? instanceParams(id) : nullptr;
            const auto* next = current && current->externalFile.empty()
                ? editor::instanceTarget(item, current->sourceGuid, isUndo) : nullptr;
            if (!next) { ok = false; return; }
            setInstanceParams(id, InstanceParams{*next, {}}, false);
        } else if constexpr (std::is_same_v<T, HistoryPositionOp>) {
            const auto target = findByGuid(item.owner);
            if (!target.isValid()) { ok = false; return; }
            auto local = localTransforms_[toDense(target)];
            if (!item.apply(local, isUndo)) { ok = false; return; }
            setLocalTransform(target, local);
            replayGroupPivots(item.frozenGroupPivots, isUndo);
        } else if constexpr (std::is_same_v<T, HistoryRowsOp>) {
            ok = exchangeRows(item, isUndo, unchanged);
        } else if constexpr (std::is_same_v<T, HistoryReparentOp>) {
            const auto id = findByGuid(item.edit.owner);
            if (!id.isValid()) { ok = false; return; }
            if (item.selection && !exchangeSelection(*item.selection)) { ok = false; return; }
            ok = installParentFrame(handles_.toDense(id), item.edit, isUndo, true);
        } else if constexpr (std::is_same_v<T, editor::property::PropertyBatch>) {
            for (const auto& edit : item.edits) {
                const EntityId id = findByGuid(edit.owner);
                if (!id.isValid()) { ok = false; return; }
                const u32 slot = handles_.toDense(id);
                const u32 liveFlags = ((flags_[slot] & kEntityVisible) ? editor::property::Visible : 0u) |
                                      ((flags_[slot] & kEntityEnabled) ? editor::property::Enabled : 0u);
                editor::property::PropertyTarget target{};
                if (!editor::property::resolvePropertyEdit(edit, {liveFlags, names_[slot]}, isUndo, target)) {
                    ok = false;
                    return;
                }
                if (target.mask & editor::property::Name) setName(id, std::string(target.name));
                if (target.mask & editor::property::Visible) setVisible(id, (target.flags & editor::property::Visible) != 0u);
                if (target.mask & editor::property::Enabled) publishEnabled(slot, (target.flags & editor::property::Enabled) != 0u);
            }
        } else if constexpr (std::is_same_v<T, HistoryEntityMetaOp>) {
            EntityId id = findByGuid(item.entityGuid);
            if (!id.isValid()) { ok = false; return; }
            switch (item.field) {
            case EntityMetaField::MaterialId:
                if (const auto* p = std::get_if<MetaBeforeAfter<u32>>(&item.payload)) setEntityMaterial(id, isUndo ? p->before : p->after);
                break;
            case EntityMetaField::Color:
                if (const auto* p = std::get_if<MetaBeforeAfter<u32>>(&item.payload)) setColor(id, isUndo ? p->before : p->after);
                break;
            case EntityMetaField::MeshIndex:
                if (const auto* p = std::get_if<MetaBeforeAfter<MetaMeshBinding>>(&item.payload)) {
                    const MetaMeshBinding& mb = isUndo ? p->before : p->after;
                    setMeshIndex(id, mb.meshIndex, mb.sphere);
                }
                break;
            case EntityMetaField::InstanceParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<InstanceParams>>(&item.payload)) setInstanceParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::SymmetryParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<SymmetryParams>>(&item.payload)) setSymmetryParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::ClonerParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<ClonerParams>>(&item.payload)) setClonerParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::LightParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<LightParams>>(&item.payload)) setLightParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::SplineData:
                if (const auto* p = std::get_if<MetaBeforeAfter<SplineNodeData>>(&item.payload)) setSplineData(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::ExtrudeParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<cad::ExtrudeParams>>(&item.payload)) setExtrudeParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::LatheParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<cad::LatheParams>>(&item.payload)) setLatheParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::SweepParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<cad::SweepParams>>(&item.payload)) setSweepParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::BooleanParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<BooleanParams>>(&item.payload)) setBooleanParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::SplinePatchParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<SplinePatchParams>>(&item.payload)) setSplinePatchParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::TargetParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<TargetParams>>(&item.payload)) setTargetParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::CameraParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<CameraParams>>(&item.payload)) setCameraParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::UniteParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<cad::UniteParams>>(&item.payload)) setUniteParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::ParamSolidDesc:
                if (const auto* p = std::get_if<MetaBeforeAfter<parametric::ParamSolidDesc>>(&item.payload)) setParamSolidDesc(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::ParamSplineDesc:
                if (const auto* p = std::get_if<MetaBeforeAfter<parametric::ParamSplineDesc>>(&item.payload)) setParamSplineDesc(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::PlantParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<plants::PlantParams>>(&item.payload)) setPlantParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::StockAssetParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<StockAssetParams>>(&item.payload)) {
                    const auto& stock = isUndo ? p->before : p->after;
                    if (stock.kind == "car") applyStockCarColorPreset(id, stock.preset, false);
                    else setStockAssetParams(id, stock, false);
                }
                break;
            }
        } else if constexpr (std::is_same_v<T, HistoryMaterialOp>) {
            if (item.isAdd) {
                if (isUndo) {
                    const u32 idx = item.afterMat.uid.isValid()
                        ? findMaterialByGuid(item.afterMat.uid)
                        : (item.materialIndex < materials_.size() ? item.materialIndex : kInvalidU32);
                    if (idx < materials_.size()) {
                        eraseMaterialAtAndRemap(idx);
                    } else ok = false;
                } else {
                    if (!item.afterMat.uid.isValid() || findMaterialByGuid(item.afterMat.uid) == kInvalidU32) {
                        insertMaterialAtAndRemap(item.materialIndex, item.afterMat);
                    }
                }
            } else {
                const bool hasGuid = item.afterMat.uid.isValid() || item.beforeMat.uid.isValid();
                u32 idx = item.afterMat.uid.isValid() ? findMaterialByGuid(item.afterMat.uid) : kInvalidU32;
                if (idx == kInvalidU32 && item.beforeMat.uid.isValid()) idx = findMaterialByGuid(item.beforeMat.uid);
                if (idx == kInvalidU32 && !hasGuid) idx = item.materialIndex;
                if (idx < materials_.size()) {
                    updateMaterial(idx, isUndo ? item.beforeMat : item.afterMat);
                } else ok = false;
            }
        } else if constexpr (std::is_same_v<T, HistoryMaterialPruneOp>) {
            ok = applyMaterialPrune(item, isUndo);
        } else if constexpr (std::is_same_v<T, editor::history::SelectionEdit>) {
            const bool apply = isUndo ? ((item.modeFlags & editor::history::kSelApplyUndo) != 0u)
                                      : ((item.modeFlags & editor::history::kSelApplyRedo) != 0u);
            if (apply) {
                const HistorySelection sel{isUndo ? item.beforeOrdered : item.afterOrdered,
                                           isUndo ? item.beforePrimary : item.afterPrimary};
                ok = restoreSelection(sel);
            }
            if (ok && !item.keys.empty()) {
                for (const auto& k : item.keys) {
                    const EntityId eid = findByGuid(k.owner);
                    if (eid.isValid()) {
                        const i32 ord = isUndo ? k.before : k.after;
                        siblingOrders_[handles_.toDense(eid)] = ord;
                        noteSiblingOrder(ord);
                    }
                }
                if (const auto custom = item.wasCustom(); custom.has_value()) {
                    hasCustomSiblingOrder_ = isUndo ? *custom : true;
                }
                ++structureRevision_;
            }
        } else if constexpr (std::is_same_v<T, editor::history::RowOrderEdit>) {
            for (const auto& k : item.keys) {
                const EntityId eid = findByGuid(k.owner);
                if (eid.isValid()) {
                    const i32 ord = isUndo ? k.before : k.after;
                    siblingOrders_[handles_.toDense(eid)] = ord;
                    noteSiblingOrder(ord);
                }
            }
            if (item.flags & editor::history::kRowOrderHasCustom) {
                hasCustomSiblingOrder_ = isUndo ? ((item.flags & editor::history::kRowOrderBeforeCustom) != 0u)
                                                : ((item.flags & editor::history::kRowOrderAfterCustom) != 0u);
            }
            if ((item.flags & editor::history::kRowOrderHasFold) && item.foldOwner.isValid()) {
                if (const EntityId eid = findByGuid(item.foldOwner); eid.isValid()) {
                    folded_[handles_.toDense(eid)] = isUndo ? ((item.flags & editor::history::kRowOrderBeforeFolded) != 0u)
                                                            : ((item.flags & editor::history::kRowOrderAfterFolded) != 0u);
                }
            }
            ++structureRevision_;
            if (hasCadGenerators()) ++cadGeneratorRevision_;
            if (!targetParams_.empty()) {
                allTransformsDirty_ = true;
                ++transformRevision_;
            }
            fullGpuUploadPending_ = true;
        } else if constexpr (std::is_same_v<T, editor::history::ParamDeltaEdit>) {
            if (item.flags & editor::history::kParamHasFieldEntry) {
                const bool hasField = isUndo ? ((item.flags & editor::history::kParamHadBeforeFld) != 0u)
                                             : ((item.flags & editor::history::kParamHasAfterFld) != 0u);
                if (hasField) {
                    FrameFieldEntry fe{};
                    fe.name    = item.fieldName;
                    fe.kind    = isUndo ? item.beforeFieldKind : item.afterFieldKind;
                    fe.strVal  = isUndo ? item.beforeFieldStr  : item.afterFieldStr;
                    fe.numVal  = isUndo ? item.beforeFieldNum  : item.afterFieldNum;
                    fe.boolVal = isUndo ? item.beforeFieldBool : item.afterFieldBool;
                    fields_.write(item.owner, std::move(fe));
                } else {
                    fields_.remove(item.owner, item.fieldName);
                }
            }
            if (item.flags & editor::history::kParamHasName) {
                if (const EntityId eid = findByGuid(item.owner); eid.isValid()) {
                    names_[handles_.toDense(eid)] = isUndo ? item.beforeName : item.afterName;
                    ++structureRevision_;
                } else {
                    ok = false;
                }
            }
        } else if constexpr (std::is_same_v<T, editor::history::MaterialDeltaEdit>) {
            using K = editor::history::MaterialOpKind;
            switch (item.opKind) {
            case K::Rename: {
                const u32 idx = findMaterialByGuid(item.targetGuid);
                if (idx < materials_.size() && !isDefaultMaterial(idx)) {
                    materials_[idx].name = isUndo ? item.beforeName : item.afterName;
                    ++materialRevision_;
                } else {
                    ok = false;
                }
                break;
            }
            case K::AssignBase: {
                const EntityId eid = findByGuid(item.targetGuid);
                if (eid.isValid() && isAlive(eid)) {
                    const Guid128 muid = isUndo ? item.beforeMatUid : item.afterMatUid;
                    const u32 fallback = isUndo ? item.beforeMatIdx : item.afterMatIdx;
                    const u32 resolved = muid.isValid() ? findMaterialByGuid(muid) : fallback;
                    setEntityMaterial(eid, (resolved < materials_.size()) ? resolved : kInvalidU32);
                } else {
                    ok = false;
                }
                break;
            }
            case K::HiddenCards: {
                const bool hide = isUndo ? item.hideBefore : item.hideAfter;
                for (const Guid128& g : item.cardTextureUids) {
                    if (hide) hiddenTextureCards_.insert(g);
                    else hiddenTextureCards_.erase(g);
                }
                for (auto& material : materials_) resolveMaterialTextureGuids(material);
                ++materialRevision_;
                break;
            }
            case K::NamedSurface: {
                const EntityId eid = findByGuid(item.targetGuid);
                if (eid.isValid() && isAlive(eid)) {
                    const bool hasSurf = isUndo ? item.hadSurfaceBefore : item.hasSurfaceAfter;
                    auto& surfs = namedSurfaces_[eid.raw];
                    auto it = std::find_if(surfs.begin(), surfs.end(),
                        [&](const NamedSurfaceDef& s) { return s.name == item.beforeName; });
                    if (!hasSurf) {
                        if (it != surfs.end()) surfs.erase(it);
                    } else {
                        NamedSurfaceDef ns{};
                        ns.name        = item.beforeName;
                        ns.cellIndices = isUndo ? item.beforeCells : item.afterCells;
                        ns.cellKeys    = isUndo ? item.beforeCellKeys : item.afterCellKeys;
                        if (it != surfs.end()) *it = std::move(ns);
                        else surfs.push_back(std::move(ns));
                    }
                    ++materialRevision_;
                    fullGpuUploadPending_ = true;
                } else {
                    ok = false;
                }
                break;
            }
            }
        } else if constexpr (std::is_same_v<T, HistoryLocalizeOp>) {
            ok = applyInstanceLocalization(item, isUndo);
        } else if constexpr (std::is_same_v<T, HistorySelectionOp>) {
            ok = restoreSelection(isUndo ? item.before : item.after);
            if (ok && item.wasCustom.has_value()) writeRowKeys(item.keys, *item.wasCustom, isUndo);
        } else if constexpr (std::is_same_v<T, HistoryMotionOp>) {
            item.exchange(animation_, item.create != isUndo);
        } else if constexpr (std::is_same_v<T, HistoryAuthorOp>) {
            // Only committed actions retire the newly allocated identities.
            if (!history_.recording()) editor::author::exchangeAuthorHistory(authorData_, item.owner, item.alternate);
            else if (item.hadEnvelope) authorData_.exchangeEnvelope(item.owner, item.alternate);
            else authorData_.discardOwner(item.owner);
        } else if constexpr (std::is_same_v<T, HistoryCustomOp>) {
            if (isUndo) {
                if (item.sceneUndoFn) item.sceneUndoFn(*this);
                else if (item.undoFn) item.undoFn();
                else ok = false;
            } else {
                if (item.sceneRedoFn) item.sceneRedoFn(*this);
                else if (item.redoFn) item.redoFn();
            }
            if (!item.textureLeases.empty()) {
                for (auto& material : materials_) resolveMaterialTextureGuids(material);
            }
        }
    }, op);
    return ok;
}

bool SceneStore::applyMaterialPrune(const HistoryMaterialPruneOp& op, bool isUndo) {
    const auto& nextMats       = isUndo ? op.beforeMats : op.afterMats;
    const auto& nextEntMats    = isUndo ? op.beforeEntMats : op.afterEntMats;
    const auto& nextTags       = isUndo ? op.beforeTags : op.afterTags;
    const auto& nextPlantBinds = isUndo ? op.beforePlantBinds : op.afterPlantBinds;
    const auto& nextPals       = isUndo ? op.beforePals : op.afterPals;

    std::vector<Guid128> prevMatUids;
    prevMatUids.reserve(materials_.size());
    for (const auto& m : materials_) prevMatUids.push_back(m.uid);
    const auto extRemap = replaceMaterialsPreservingExternal(nextMats);
    std::unordered_set<u32> touchedSlots;
    for (const Guid128& tg : op.newlyHiddenTex) {
        if (isUndo) hiddenTextureCards_.erase(tg);
        else hiddenTextureCards_.insert(tg);
    }
    for (const auto& [g, mid] : nextEntMats) {
        if (EntityId eid = findByGuid(g); eid.isValid()) {
            const u32 s = handles_.toDense(eid);
            materialIds_[s] = mid;
            touchedSlots.insert(s);
        }
    }
    if (!extRemap.empty()) {
        for (u32 i = 0; i < count(); ++i) {
            if (touchedSlots.contains(i)) continue;
            if (auto it = extRemap.find(materialIds_[i]); it != extRemap.end()) {
                materialIds_[i] = it->second;
                markDirtySlot(i);
            }
        }
    }
    std::unordered_set<u32> touchedTags;
    for (const auto& [g, tgs] : nextTags) {
        if (EntityId eid = findByGuid(g); eid.isValid()) {
            materialTags_[eid.raw] = tgs;
            touchedTags.insert(eid.raw);
        }
    }
    if (!extRemap.empty()) {
        for (auto& [rawId, tgs] : materialTags_) {
            if (touchedTags.contains(rawId)) continue;
            for (auto& tg : tgs) {
                if (auto it = extRemap.find(tg.materialId); it != extRemap.end()) tg.materialId = it->second;
            }
        }
    }
    for (const auto& [g, bind] : nextPlantBinds) {
        if (EntityId eid = findByGuid(g); eid.isValid()) plantMatBindings_[eid.raw] = bind;
    }
    std::unordered_set<u32> restoredMeshes;
    if (canonicalMeshesMut_) {
        bool palChanged = false;
        for (const auto& [mi, pal] : nextPals) {
            if (mi < canonicalMeshesMut_->size()) {
                (*canonicalMeshesMut_)[mi].materialPalette = pal;
                restoredMeshes.insert(mi);
                palChanged = true;
            }
        }
        for (u32 mi = 0; mi < static_cast<u32>(canonicalMeshesMut_->size()); ++mi) {
            if (restoredMeshes.contains(mi)) continue;
            auto& pal = (*canonicalMeshesMut_)[mi].materialPalette;
            if (pal.empty()) continue;
            for (u32& pm : pal) {
                if (pm < prevMatUids.size() && prevMatUids[pm].isValid()) {
                    const u32 resolved = findMaterialByGuid(prevMatUids[pm]);
                    const u32 nextM = (resolved != kInvalidU32) ? resolved : 0u;
                    if (nextM != pm) { pm = nextM; palChanged = true; }
                } else if (pm >= materials_.size()) {
                    pm = 0u; palChanged = true;
                }
            }
            restoredMeshes.insert(mi);
        }
        if (palChanged) ++meshPaletteRevision_;
    }
    if (!extRemap.empty()) remapExternalMaterialReferences(extRemap, &restoredMeshes);
    for (auto& material : materials_) resolveMaterialTextureGuids(material);
    ++materialRevision_;
    fullGpuUploadPending_ = true;
    return true;
}

bool SceneStore::undo() {
    return transferHistory(true);
}
bool SceneStore::redo() {
    return transferHistory(false);
}

bool SceneStore::transferHistory(bool isUndo) {
    const auto replay = history_.plan(isUndo);
    if (historyReplay_ || !replay.count) return false;
    auto& entry = history_.branch(isUndo).back();
    const u64 beforeBytes = entry.approxBytes();
#if defined(__cpp_exceptions)
    try {
#endif
        ReplayProjection projection(*this, entry.ops, beforeBytes);
        for (size_t i = 0; i < replay.count; ++i)
            if (!projection.accept(entry.ops[replay.index(i)], replay.undo)) return false;
        if (editor::historyCut({1, 1}, {}, projection.bytes(), kMaxHistoryBytes).action ==
            editor::HistoryAction::Blocked) return false;
        history_.reserveInverse(isUndo);
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) { return false; }
#endif
    std::vector<Guid128> oldLeases = entry.textureLeases;
    if (!replayHistory(entry, replay)) return false;
    prepareHistoryTextureLeases(entry);
    if (entry.textureLeases != oldLeases) {
        // Retain new leases BEFORE releasing old leases (C-19).
        adjustHistoryTextureLeases(entry, true);
        HistoryEntry releaseTmp{};
        releaseTmp.textureLeases = std::move(oldLeases);
        adjustHistoryTextureLeases(releaseTmp, false);
    }
    const u64 afterBytes = entry.approxBytes();
    historyBytes_ = historyBytes_ - std::min(historyBytes_, beforeBytes) + afterBytes;
    if (!history_.complete(isUndo, entry.seq)) return false;
    refreshHistoryTextureBytes();
    enforceHistoryBudget(&history_.branch(!isUndo));
    lastHistoryReplayAction_ = isUndo ? "undo" : "redo";
    ++historyReplayRevision_;
    return true;
}

bool SceneStore::replayHistory(HistoryEntry& entry, editor::ReplayOrder steps) {
    const bool isUndo = steps.undo;
    bool restored = true;
    // Compare before the entry's own parent and lifetime writes. A
    // combined transaction can have several different sets of live rows.
    // Only reuse the sparse projection for the complete original edit.
    HistoryRowsOp* order = nullptr;
    for (auto& op : entry.ops) if (auto* item = std::get_if<HistoryRowsOp>(&op)) {
        if (item->stepCount == entry.ops.size() && item->placementRevision == structureRevision_) order = item;
        break;
    }
    // Preserve navigated Camera world frames across non-authored-camera hierarchy/reparent/object-copy Undo
    // (AGENTS.md:57,58: navigated cameras keep their frames; newly restored copied cameras keep authored placement)
    std::vector<std::pair<Guid128, Mat4d>> preservedNavCamWorlds;
    if (!cameraNavRevisions_.empty()) {
        for (const auto& [cg, rev] : cameraNavRevisions_) {
            if (rev == 0u) continue;
            const EntityId cid = findByGuid(cg);
            if (!cid.isValid() || !isAlive(cid)) continue;
            // Collect camera and its transform-inheriting ancestor chain (Cloner children ignore Cloner transform).
            std::vector<Guid128> chainGuids;
            chainGuids.push_back(cg);
            u32 curSlot = handles_.toDense(cid);
            for (u32 depth = 0; curSlot != kInvalidU32 && depth < count(); ++depth) {
                const u32 pSlot = parentSlots_[curSlot];
                if (pSlot == kInvalidU32 || kinds_[pSlot] == EntityKind::Cloner) break;
                chainGuids.push_back(guids_[pSlot]);
                curSlot = pSlot;
            }
            const auto inChainGuid = [&](Guid128 g) {
                return std::find(chainGuids.begin(), chainGuids.end(), g) != chainGuids.end();
            };
            // Only preserve if this history entry is NOT an explicit authored transform on this camera or its ancestors.
            bool explicitCameraTransform = false;
            for (const auto& op : entry.ops) {
                if (const auto* tb = std::get_if<editor::transform::TransformBatch>(&op)) {
                    for (const auto& ed : tb->edits) {
                        if ((ed.mask & editor::transform::Local) && inChainGuid(ed.owner)) { explicitCameraTransform = true; break; }
                    }
                } else if (const auto* po = std::get_if<HistoryPositionOp>(&op)) {
                    if (inChainGuid(po->owner)) explicitCameraTransform = true;
                } else if (const auto* rep = std::get_if<HistoryReparentOp>(&op)) {
                    if (inChainGuid(rep->edit.owner)) explicitCameraTransform = true;
                }
                if (explicitCameraTransform) break;
            }
            if (!explicitCameraTransform) {
                preservedNavCamWorlds.emplace_back(cg, computeLiveWorldTransform(handles_.toDense(cid)));
            }
        }
    }
    {
        ScopedHistoryReplay replay(historyReplay_);
        std::unordered_set<Guid128, Guid128Hash> entryAddedMatGuids;
        if (isUndo) {
            for (const auto& op : entry.ops) {
                if (const auto* mop = std::get_if<HistoryMaterialOp>(&op);
                    mop && mop->isAdd && mop->afterMat.uid.isValid()) {
                    entryAddedMatGuids.insert(mop->afterMat.uid);
                }
            }
        }
        std::vector<EntityId> pendingDestroy;
        struct PendingPlantCreatePrune {
            HistoryEntityCreateOp* createOp = nullptr;
            Guid128                matGuid{};
        };
        std::vector<PendingPlantCreatePrune> pendingCreatePlantMats;
        auto flushPendingDestroy = [&]() {
            if (pendingDestroy.empty()) return;
            destroyEntitiesBatch(pendingDestroy);
            pendingDestroy.clear();
            if (!pendingCreatePlantMats.empty()) {
                for (const auto& pm : pendingCreatePlantMats) {
                    const u32 idx = findMaterialByGuid(pm.matGuid);
                    if (idx < materials_.size() && !isDefaultMaterial(idx) && !isMaterialReferencedLive(idx)) {
                        if (!history_.recording() && pm.createOp) {
                            MaterialRecord rec = materials_[idx];
                            captureMaterialTextureGuids(rec);
                            pm.createOp->prunedPlantMaterials.push_back(StashedPlantMaterial{idx, std::move(rec)});
                        }
                        eraseMaterialAtAndRemap(idx);
                    }
                }
                pendingCreatePlantMats.clear();
            }
        };
        for (size_t i = 0; i < steps.count; ++i) {
            auto& op = entry.ops[steps.index(i)];
            auto* create = std::get_if<HistoryEntityCreateOp>(&op);
            auto* remove = std::get_if<HistoryEntityDeleteOp>(&op);
            auto* snap = create ? &create->snap : remove ? &remove->snap : nullptr;
            const bool erase = isUndo ? create != nullptr : remove != nullptr;
            if (!erase) flushPendingDestroy();
            // Stack transfers have already projected the complete entry.
            // Atomic rollback consumes its private entries directly. Resolve
            // the same row transition here without allocating another journal.
            if (history_.recording() && snap) {
                const auto id = findByGuid(snap->guid);
                std::optional<Guid128> live;
                if (isAlive(id)) {
                    const auto parent = parentOf(id);
                    live = isAlive(parent) ? guids_[toDense(parent)] : Guid128{};
                }
                const bool parent = !snap->parentGuid.isValid() || isAlive(findByGuid(snap->parentGuid));
                if (!editor::writeOwnerLink(live, {snap->guid, snap->parentGuid}, parent, !erase)) {
                    restored = false;
                    continue;
                }
            }
            if (erase) {
                const EntityId id = findByGuid(snap->guid);
                if (!id.isValid() || (snap->groupPayload && !history_.recording() &&
                    !saveGroupPayload(*snap, handles_.toDense(id), true))) restored = false;
                else {
                    if (isUndo && create != nullptr) {
                        // Atomic rollback removes unpublished copies. Regular Undo keeps their IDs.
                        if (history_.recording() && snap->hasAuthorData) authorData_.discardOwner(snap->guid);
                        const u32 slot = handles_.toDense(id);
                        if (!history_.recording()) {
                            create->prunedPlantMaterials.clear();
                            if (create->snap.meshIndex == kInvalidU32 && meshIndices_[slot] != kInvalidU32) {
                                create->snap.meshIndex = meshIndices_[slot];
                                create->snap.localSphere = localSpheres_[slot];
                                adjustHistoryMeshEntityRef(create->snap.meshIndex, create->snap.guid, true);
                            }
                            if (canonicalMeshesMut_ && create->snap.meshIndex < canonicalMeshesMut_->size()) {
                                const auto& cm = (*canonicalMeshesMut_)[create->snap.meshIndex];
                                if (!cm.materialPalette.empty()) {
                                    create->stashedMeshPaletteGuids.clear();
                                    create->stashedMeshPaletteGuids.reserve(cm.materialPalette.size());
                                    for (u32 pm : cm.materialPalette) {
                                        create->stashedMeshPaletteGuids.push_back(pm < materials_.size() ? materials_[pm].uid : Guid128{});
                                    }
                                    create->stashedMeshTriMats = cm.triMaterialIds;
                                }
                            }
                        }
                        if (auto pit = plantMatBindings_.find(id.raw); pit != plantMatBindings_.end()) {
                            if (!history_.recording()) {
                                create->hasStashedPlantBinding = true;
                                create->stashedPlantBinding    = pit->second;
                                create->stashedBarkMatGuid     = (pit->second.barkMatId < materials_.size()) ? materials_[pit->second.barkMatId].uid : Guid128{};
                                create->stashedFoliageMatGuid  = (pit->second.foliageMatId < materials_.size()) ? materials_[pit->second.foliageMatId].uid : Guid128{};
                            }
                            const auto notePlantMat = [&](u32 mid) {
                                if (mid < materials_.size() && !isDefaultMaterial(mid)) {
                                    const Guid128 u = materials_[mid].uid;
                                    // If a HistoryMaterialOp{isAdd=true} in the same entry owns this
                                    // material, let that op erase/re-insert it (prevents double-prune
                                    // deadlock on Paste Plant -> Undo, C-114 / C55-01).
                                    if (!u.isValid() || entryAddedMatGuids.contains(u)) return;
                                    auto it = std::find_if(pendingCreatePlantMats.begin(), pendingCreatePlantMats.end(),
                                        [&](const PendingPlantCreatePrune& p) { return p.matGuid == u; });
                                    if (it != pendingCreatePlantMats.end()) {
                                        // Undo iterates in reverse order, so updating createOp attaches
                                        // shared pruned materials to the EARLIEST Plant op in forward Redo order.
                                        it->createOp = create;
                                    } else {
                                        pendingCreatePlantMats.push_back(PendingPlantCreatePrune{create, u});
                                    }
                                }
                            };
                            notePlantMat(pit->second.barkMatId);
                            notePlantMat(pit->second.foliageMatId);
                        }
                    }
                    pendingDestroy.push_back(id);
                }
            } else {
                if (!applyHistoryOp(op, isUndo, order != nullptr)) restored = false;
            }
        }
        flushPendingDestroy();
    }
    for (const auto& [cg, worldM] : preservedNavCamWorlds) {
        const EntityId cid = findByGuid(cg);
        if (!cid.isValid() || !isAlive(cid)) continue;
        const EntityId pId = parentOf(cid);
        Mat4d desiredLocal = worldM;
        if (pId.isValid() && isAlive(pId) && kinds_[handles_.toDense(pId)] != EntityKind::Cloner) {
            desiredLocal = Mat4d::mulAffine(Mat4d::inverseAffine(computeLiveWorldTransform(handles_.toDense(pId))), worldM);
        }
        setLocalTransform(cid, desiredLocal);
    }
    if (animation_.hasTracks()) {
        std::unordered_set<Guid128, Guid128Hash> skipGuids = activeManualAnimOverrideGuids();
        for (const auto& [cg, _] : preservedNavCamWorlds) skipGuids.insert(cg);
        auto noteTransformReplay = [&](Guid128 g) {
            if (!g.isValid()) return;
            skipGuids.insert(g);
            manualAnimOverrideRev_[g] = animation_.entityTrackFingerprint(g);
        };
        for (const auto& op : entry.ops) {
            if (const auto* tb = std::get_if<editor::transform::TransformBatch>(&op)) {
                for (const auto& ed : tb->edits) {
                    if ((ed.mask & editor::transform::Local) && ed.owner.isValid()) noteTransformReplay(ed.owner);
                }
            } else if (const auto* po = std::get_if<HistoryPositionOp>(&op)) {
                if (po->owner.isValid()) noteTransformReplay(po->owner);
            } else if (const auto* rep = std::get_if<HistoryReparentOp>(&op)) {
                if (rep->edit.owner.isValid()) noteTransformReplay(rep->edit.owner);
            }
        }
        animation_.evaluateIntoScene(*this, animation_.timeline().currentFrame, &skipGuids);
    }
    if (order && restored) order->placementRevision = structureRevision_;
    return restored;
}

// =============================================================================
// Selection Queries
// =============================================================================

std::vector<EntityId> SceneStore::selectedEntities() const {
    std::vector<EntityId> out;
    if (selectedCount_ == 0) return out;
    const u32 n = count();
    if (!selectedList_.empty() && selectedList_.size() <= (n / 16u) + 16u) {
        out.reserve(selectedList_.size());
        for (EntityId sid : selectedList_) {
            const u32 s = handles_.toDense(sid);
            if (s != kInvalidU32 && (flags_[s] & kEntitySelected)) out.push_back(sid);
        }
        if (out.size() > 1u) {
            std::sort(out.begin(), out.end(), [&](EntityId a, EntityId b) {
                return handles_.toDense(a) < handles_.toDense(b);
            });
        }
        return out;
    }
    out.reserve(selectedCount_);
    for (u32 i = 0; i < n; ++i) {
        if (flags_[i] & kEntitySelected) out.push_back(entityIds_[i]);
    }
    return out;
}

std::vector<EntityId> SceneStore::distinctRoots(std::vector<EntityId> ids, bool transform) const {
    if (ids.size() < 2) {
        if (!ids.empty() && !isAlive(ids.front())) ids.clear();
        return ids;
    }
    auto slot = [&](EntityId id) { return handles_.toDense(id); };
    const u32 n = count();
    auto parent = [&](u32 i) {
        const u32 p = parentSlots_[i];
        return p >= n || (transform && kinds_[p] == EntityKind::Cloner) ? kInvalidU32 : p;
    };
    auto compact = [&](auto marks) {
        ids.resize(editor::compactRoots(std::span(ids), marks, slot, parent));
    };
    // A small edit in a large document only touches the selected ancestry.
    if (ids.size() < n / 32u) compact(std::unordered_map<u32, u8>{});
    else compact(std::vector<u8>(n));
    return ids;
}

std::vector<EntityId> SceneStore::selectedRoots() const {
    return distinctRoots(selectedEntities(), false);
}

const std::vector<EntityId>& SceneStore::selectedRootsCached() const {
    if (selectedRootsCacheSelRev_ != selectionRevision_ ||
        selectedRootsCacheStructRev_ != structureRevision_) {
        selectedRootsCache_          = selectedRoots();
        selectedRootsCacheSelRev_    = selectionRevision_;
        selectedRootsCacheStructRev_ = structureRevision_;
    }
    return selectedRootsCache_;
}

std::vector<EntityId> SceneStore::selectedTransformRoots() const {
    return distinctRoots(selectedEntities(), true);
}

const std::vector<EntityId>& SceneStore::selectedTransformRootsCached() const {
    if (selectedTransformRootsCacheSelRev_ != selectionRevision_ ||
        selectedTransformRootsCacheStructRev_ != structureRevision_) {
        selectedTransformRootsCache_          = selectedTransformRoots();
        selectedTransformRootsCacheSelRev_    = selectionRevision_;
        selectedTransformRootsCacheStructRev_ = structureRevision_;
    }
    return selectedTransformRootsCache_;
}

EntityId SceneStore::firstEnabledCamera() const {
    if (cameraParams_.empty()) return EntityId::invalid();
    u32 bestSlot = kInvalidU32;
    EntityId bestId = EntityId::invalid();
    for (const auto& [rawId, _] : cameraParams_) {
        const EntityId cid{rawId};
        const u32 slot = handles_.toDense(cid);
        if (slot != kInvalidU32 && kinds_[slot] == EntityKind::Camera &&
            isSlotEnabledEffective(slot) && slot < bestSlot) {
            bestSlot = slot;
            bestId   = cid;
        }
    }
    return bestId;
}

void SceneStore::collectHelperSlots(std::vector<u32>& outSlots) const {
    outSlots.clear();
    const size_t approx = lightParams_.size() + cameraParams_.size() + targetParams_.size();
    if (approx == 0u) return;
    outSlots.reserve(approx);
    auto pushFrom = [&](const auto& map, EntityKind expectedKind) {
        for (const auto& [rawId, _] : map) {
            const u32 slot = handles_.toDense(EntityId{rawId});
            if (slot != kInvalidU32 && kinds_[slot] == expectedKind) {
                outSlots.push_back(slot);
            }
        }
    };
    pushFrom(lightParams_,  EntityKind::Light);
    pushFrom(cameraParams_, EntityKind::Camera);
    pushFrom(targetParams_, EntityKind::Target);
    if (outSlots.size() > 1u) {
        std::sort(outSlots.begin(), outSlots.end());
        outSlots.erase(std::unique(outSlots.begin(), outSlots.end()), outSlots.end());
    }
}

EntityId SceneStore::findByGuid(Guid128 guid) const {
    auto it = guidMap_.find(guid);
    return it != guidMap_.end() ? it->second : EntityId::invalid();
}

} // namespace frame
