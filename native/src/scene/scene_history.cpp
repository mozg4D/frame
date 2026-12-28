#include "scene_store_internal.hpp"
#include "editor/author_contract.hpp"
#include "editor/command_service.hpp"
#include "editor/selection.hpp"

namespace frame {

using namespace store_detail;

// =============================================================================
// Unified Chronological Undo / Redo Engine
// =============================================================================

u32 SceneStore::authorReplayLimit(Guid128 owner) const {
    // Skip unrelated entries, including large batches of geometry operations.
    u32 limit = kInvalidU32;
    const auto include = [&](const auto& entries) {
        for (const auto& entry : entries) {
            if (!entry.hasAuthor) continue;
            for (const auto& op : entry.ops)
                if (const auto* edit = std::get_if<HistoryAuthorOp>(&op); edit && edit->owner == owner)
                    limit = std::min(limit, edit->inverseLimit);
        }
    };
    include(undoStack_);
    if (atomic_.active) include(atomic_.entries);
    return limit;
}

void SceneStore::publishAuthorChange(HistoryEntry* history, Guid128 owner, AuthorEnvelope next, u32 inverseLimit) {
    if (!history) {
        authorData_.restoreEnvelope(owner, std::move(next));
        return;
    }
    history->hasAuthor = true;
    auto& op = std::get<HistoryAuthorOp>(history->ops.emplace_back(HistoryAuthorOp{owner, std::move(next), inverseLimit}));
    op.hadEnvelope = authorData_.exchangeEnvelope(owner, op.alternate);
}

void SceneStore::clearHistory() {
    if (atomic_.active) { atomic_.failed = true; return; }
    const bool hadEntries = !undoStack_.empty() || !redoStack_.empty();
    for (const auto& entry : undoStack_) adjustHistoryTextureLeases(entry, false);
    for (const auto& entry : redoStack_) adjustHistoryTextureLeases(entry, false);
    std::vector<HistoryEntry>{}.swap(undoStack_);
    std::vector<HistoryEntry>{}.swap(redoStack_);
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
        if (kinds_[slot] == EntityKind::Group && !groupPivots_[slot] && localPivots_[slot] == SceneFrame{}) {
            frozen.push_back(guids_[slot]);
            groupPivots_[slot] = true;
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
        if (kinds_[slot] == EntityKind::Group && localPivots_[slot] == SceneFrame{}) groupPivots_[slot] = !inverse;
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

void SceneStore::commitTransformDelta(TransformDeltaEntry&& entry) {
    if (entry.items.empty()) return;
    // A gesture commits directly from the UI. Reject the entire delta if any frame is invalid.
    for (const auto& item : entry.items) {
        if (!item.finite()) return;
    }
    // No-op guard (AGENTS.md:23): unchanged gestures must never create Undo or clear Redo!
    entry.items.erase(std::remove_if(entry.items.begin(), entry.items.end(), [](const TransformDeltaEntry::Item& it) {
        return it.affectsPivot ? it.beforePivot == it.afterPivot
                               : it.beforeLocal == it.afterLocal;
    }), entry.items.end());
    if (entry.items.empty()) return;
    // Stamp stable GUIDs so Undo/Redo stays valid even across create/delete cycles!
    for (auto& item : entry.items) {
        if (!item.guid.isValid() && isAlive(item.id)) {
            item.guid = guids_[handles_.toDense(item.id)];
        }
        if (!item.affectsPivot && item.guid.isValid())
            freezeGroupPivots(findByGuid(item.guid), entry.frozenGroupPivots);
    }
    HistoryEntry h{};
    h.label = entry.items[0].affectsPivot ? "Pivot" : "Transform";
    h.ops.push_back(std::move(entry));
    commitHistory(std::move(h));
}

void SceneStore::commitHistory(HistoryEntry&& entry) {
    if (entry.ops.empty()) return;
    prepareHistoryTextureLeases(entry);
    if (atomic_.active) {
        // A producer may record several inverses per command. Keep even the
        // first over-budget inverse until the dispatcher rolls the command back.
        adjustHistoryTextureLeases(entry, true);
        adjustHistoryMeshLeases(entry, true);
        historyBytes_ += entry.approxBytes();
        atomic_.entries.push_back(std::move(entry));
        refreshHistoryTextureBytes();
        enforceHistoryBudget();
        return;
    }
    if (entry.approxBytes() > kMaxHistoryBytes) {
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
    const bool hadRedo = !redoStack_.empty();
    for (const auto& e : redoStack_) {
        historyBytes_ -= std::min(historyBytes_, e.approxBytes());
        adjustHistoryTextureLeases(e, false);
        adjustHistoryMeshLeases(e, false);
    }
    std::vector<HistoryEntry>{}.swap(redoStack_);
    if (hadRedo) ++historyEvictionRevision_;
    if (entry.seq == 0u) entry.seq = nextHistorySeq_++;
    historyBytes_ += entry.approxBytes();
    undoStack_.push_back(std::move(entry));
    refreshHistoryTextureBytes();
    enforceHistoryBudget();
}

void SceneStore::coalesceUndoEntriesSince(UndoMark mark, std::string label) {
    if (atomic_.active || mark.seq == 0u || undoStack_.size() < 2u) return;
    auto it = std::lower_bound(undoStack_.begin(), undoStack_.end(), mark.seq,
        [](const HistoryEntry& e, u64 s) { return e.seq < s; });
    const size_t startIdx = static_cast<size_t>(std::distance(undoStack_.begin(), it));
    if (undoStack_.size() <= startIdx + 1u) return;
    coalesceUndoEntriesSince(static_cast<u32>(startIdx), std::move(label));
}

void SceneStore::coalesceUndoEntriesSince(u32 startDepth, std::string label) {
    if (atomic_.active || undoStack_.size() <= static_cast<size_t>(startDepth) + 1u) return;
    HistoryEntry combined{};
    combined.label = std::move(label);
    combined.seq   = undoStack_[startDepth].seq;
    std::vector<HistoryEntry> absorbed;
    absorbed.reserve(undoStack_.size() - startDepth);
    u64 absorbedBytes = 0u;
    for (size_t i = startDepth; i < undoStack_.size(); ++i) {
        auto& e = undoStack_[i];
        absorbedBytes += e.approxBytes();
        combined.hasAuthor |= e.hasAuthor;
        for (auto& op : e.ops) combined.ops.push_back(std::move(op));
        absorbed.push_back(std::move(e));
    }
    undoStack_.resize(startDepth);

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
    if (atomic_.active || historyReplay_) return false;
    const auto limit = std::min(byteLimit, kMaxHistoryBytes);
    const auto used = historyBytes();
    if (used > limit || calls > (limit - used) / sizeof(HistoryEntry)) return false;
    AtomicBatch batch;
    batch.limit = limit;
#if defined(__cpp_exceptions)
    try {
#endif
        const auto selected = selectionOrder();
        if (selected.size() > (limit - used - calls * sizeof(HistoryEntry)) / sizeof(Guid128)) return false;
        batch.selection.reserve(selected.size());
        for (const auto id : selected) batch.selection.push_back(guids_[handles_.toDense(id)]);
        if (isAlive(primarySelected_)) batch.primary = guids_[handles_.toDense(primarySelected_)];
        batch.entries.reserve(calls);
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) { return false; }
#endif
    batch.active = true;
    atomic_ = std::move(batch);
    return true;
}

bool SceneStore::commitAtomicBatch() {
    if (!atomic_.active || atomic_.failed) return false;
    auto& entries = atomic_.entries;
    if (entries.empty()) { atomic_ = {}; return true; }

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
    const auto used = historyBytes();
    const auto slots = undoStack_.capacity();
    const auto extra = slots == undoStack_.size() ? std::max<size_t>(1, slots / 2) : 0;
    if (used > atomic_.limit || scratch + extra * sizeof(HistoryEntry) > atomic_.limit - used) return false;
#if defined(__cpp_exceptions)
    try {
#endif
        if (extra) undoStack_.reserve(slots + extra);
        if (entries.size() > 1) {
            combined.ops.reserve(ops);
            combined.textureLeases.reserve(leases);
        }
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) { return false; }
#endif
    if (entries.size() == 1) {
        combined.ops = std::move(entries.front().ops);
        combined.textureLeases = std::move(entries.front().textureLeases);
    } else {
        for (auto& entry : entries) {
            for (auto& op : entry.ops) combined.ops.push_back(std::move(op));
            combined.textureLeases.insert(combined.textureLeases.end(), entry.textureLeases.begin(), entry.textureLeases.end());
        }
        // Transfer every lease (including repeated owners) with its reference
        // count. No image can be freed between staging and publication.
    }
    historyBytes_ -= std::min(historyBytes_, stagedBytes);
    atomic_ = {};
    publishHistory(std::move(combined));
    return true;
}

bool SceneStore::rollbackAtomicBatch() {
    if (!atomic_.active) return false;
    u64 stagedBytes = 0;
    for (const auto& entry : atomic_.entries) stagedBytes += entry.approxBytes();
    bool restored = true;
    const auto rollback = editor::replayOrder(atomic_.entries.size(), true);
    for (size_t i = 0; i < rollback.count; ++i) {
        auto& entry = atomic_.entries[rollback.index(i)];
        if (!replayHistory(entry, editor::replayOrder(entry.ops.size(), true))) restored = false;
    }
    std::vector<EntityId> selected(atomic_.selection.size());
    EntityId focus;
    if (editor::writeSelection({atomic_.selection, atomic_.primary}, std::span(selected), focus,
                               EntityId::invalid(), [&](Guid128 id, u32) { return findByGuid(id); }))
        setSelectionWithPrimary(selected, focus);
    else restored = false;
    for (const auto& entry : atomic_.entries) {
        adjustHistoryTextureLeases(entry, false);
        adjustHistoryMeshLeases(entry, false);
    }
    historyBytes_ -= std::min(historyBytes_, stagedBytes);
    atomic_ = {};
    refreshHistoryTextureBytes();
    return restored;
}

void SceneStore::enforceHistoryBudget(const HistoryEntry* protectedTail) {
    if (atomic_.active) {
        if (historyBytes() > atomic_.limit) atomic_.failed = true;
        return;
    }
    // Include unused stack capacity and both branches. Prefer releasing empty
    // slots before discarding another chronological action.
    if (historyBytes() > kMaxHistoryBytes) {
        undoStack_.shrink_to_fit();
        redoStack_.shrink_to_fit();
        historyTextureRefs_.shrink_to_fit();
    }
    auto evictableCount = [&](const std::vector<HistoryEntry>& stack) -> size_t {
        if (stack.empty()) return 0u;
        return (protectedTail && &stack.back() == protectedTail) ? (stack.size() - 1u) : stack.size();
    };
    auto trimStepCap = [&](std::vector<HistoryEntry>& stack) {
        if (stack.size() <= kMaxHistorySteps) return;
        const size_t avail = evictableCount(stack);
        const size_t n = std::min(stack.size() - kMaxHistorySteps, avail);
        if (n == 0u) return;
        for (size_t i = 0; i < n; ++i) {
            const auto& victim = stack[i];
            historyBytes_ -= std::min(historyBytes_, victim.approxBytes());
            adjustHistoryTextureLeases(victim, false);
            adjustHistoryMeshLeases(victim, false);
        }
        stack.erase(stack.begin(), stack.begin() + static_cast<ptrdiff_t>(n));
        if (stack.empty()) std::vector<HistoryEntry>{}.swap(stack);
        if (historyMeshRefs_.empty()) std::unordered_map<u32, HistoryMeshSlotRefs>{}.swap(historyMeshRefs_);
        refreshHistoryTextureBytes();
        ++historyEvictionRevision_;
    };
    trimStepCap(undoStack_);
    trimStepCap(redoStack_);

    while (historyBytes() > kMaxHistoryBytes) {
        std::vector<HistoryEntry>* stack = nullptr;
        if (evictableCount(undoStack_) > 0u) stack = &undoStack_;
        else if (evictableCount(redoStack_) > 0u) stack = &redoStack_;
        if (!stack) {
            // Never cannibalize a just-transferred Undo/Redo entry (C-16).
            if (protectedTail) break;
            clearHistory();
            break;
        }
        const size_t maxEvict = evictableCount(*stack);
        // Free a prefix in one move. A large edit can supersede thousands
        // of small operations. Leave a little room for subsequent edits.
        size_t n = 0;
        const auto target = kMaxHistoryBytes - kMaxHistoryBytes / 128;
        do {
            const auto& victim = (*stack)[n++];
            historyBytes_ -= std::min(historyBytes_, victim.approxBytes());
            adjustHistoryTextureLeases(victim, false);
            adjustHistoryMeshLeases(victim, false);
            if (!victim.textureLeases.empty()) refreshHistoryTextureBytes();
        } while (n < maxEvict && historyBytes() > target &&
                 (historyBytes() > kMaxHistoryBytes || n + 1 < maxEvict));
        stack->erase(stack->begin(), stack->begin() + static_cast<ptrdiff_t>(n));
        if (stack->empty()) std::vector<HistoryEntry>{}.swap(*stack);
        else if (historyBytes() > kMaxHistoryBytes) stack->shrink_to_fit();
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
    if (atomic_.active) return restoreSelection(saved);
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
    std::optional<std::unordered_map<Guid128, bool, Guid128Hash>>      materialPresence;
    size_t materialCount;

    // The same owner can be rebound several times in one atomic edit.
    // Project just its Object GUID. A file binding has no Object endpoint.
    std::optional<std::unordered_map<Guid128, Link, Guid128Hash>> sources;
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
    bool selection(const HistorySelection& saved) const {
        u32 ordinal;
        if (!editor::selectionFocus({saved.ordered, saved.primary}, ordinal)) return false;
        for (const auto guid : saved.ordered) if (!link(guid)) return false;
        return true;
    }

public:
    ReplayProjection(const SceneStore& source, std::span<const HistoryOp> ops)
        : scene(source), materialCount(source.materials().size()) {
        if (ops.size() > 1 && std::any_of(ops.begin(), ops.end(), [](const HistoryOp& op) {
            return std::holds_alternative<editor::InstanceBinding>(op);
        })) sources.emplace();
    }

    bool accept(const HistoryOp& op, bool undo) {
        return std::visit([&](const auto& item) -> bool {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, HistoryEntityCreateOp>) {
                if (!lifetime(item.snap, !undo)) return false;
                if (!undo && !item.prunedPlantMaterials.empty()) {
                    for (const auto& pm : item.prunedPlantMaterials) {
                        if (pm.record.uid.isValid()) {
                            if (!materialPresence) materialPresence.emplace();
                            const bool exists = materialPresence->contains(pm.record.uid)
                                ? (*materialPresence)[pm.record.uid]
                                : (scene.findMaterialByGuid(pm.record.uid) != kInvalidU32);
                            if (!exists) {
                                (*materialPresence)[pm.record.uid] = true;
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
                for (auto child : item.detachedChildren)
                    if (!move(child, undo ? item.snap.guid : Guid128{})) return false;
                return true;
            } else if constexpr (std::is_same_v<T, HistoryBatchDeleteOp>) {
                for (const auto& rec : item.records)
                    if (!lifetime(rec.guid, {}, undo)) return false;
                return true;
            } else if constexpr (std::is_same_v<T, HistoryReparentOp>) {
                const auto current = link(item.edit.owner);
                const auto* next = current ? editor::parentTarget(item.edit, *current, undo) : nullptr;
                return next && (!item.selection || selection(*item.selection)) &&
                       move(item.edit.owner, next->parent);
            } else if constexpr (std::is_same_v<T, HistoryRowsOp>) {
                if (!selection(item.selection)) return false;
                if (item.expandedOwner.isValid() && !link(item.expandedOwner)) return false;
                if (item.placements.empty()) return false;
                for (const auto& p : item.placements)
                    if (!link(p.owner) || (p.neighbor.isValid() && !link(p.neighbor))) return false;
                return true;
            } else if constexpr (std::is_same_v<T, HistoryPositionOp>) {
                return link(item.owner) && editor::validPosition(undo ? item.change.before : item.change.after);
            } else if constexpr (std::is_same_v<T, TransformDeltaEntry>) {
                for (const auto& delta : item.items) {
                    if (delta.guid.isValid()) {
                        if (!link(delta.guid)) return false;
                    } else if (!scene.isAlive(delta.id) || !link(scene.guids()[scene.toDense(delta.id)])) return false;
                }
                return true;
            } else if constexpr (std::is_same_v<T, HistoryEntityMetaOp>) {
                if (const auto* p = std::get_if<MetaBeforeAfter<InstanceParams>>(&item.payload))
                    projectSource(item.entityGuid, undo ? p->before : p->after);
                return link(item.entityGuid).has_value();
            } else if constexpr (std::is_same_v<T, editor::InstanceBinding>) {
                return binding(item, undo);
            } else if constexpr (std::is_same_v<T, HistoryMaterialOp>) {
                auto hasMat = [&](Guid128 uid) -> bool {
                    if (!uid.isValid()) return false;
                    if (materialPresence) {
                        if (auto it = materialPresence->find(uid); it != materialPresence->end()) return it->second;
                    }
                    return scene.findMaterialByGuid(uid) != kInvalidU32;
                };
                if (!item.isAdd) {
                    return (item.afterMat.uid.isValid() && hasMat(item.afterMat.uid)) ||
                           (item.beforeMat.uid.isValid() && hasMat(item.beforeMat.uid)) ||
                           item.materialIndex < materialCount;
                }
                if (undo) {
                    if (!materialCount) return false;
                    if (item.afterMat.uid.isValid()) {
                        if (!hasMat(item.afterMat.uid)) return false;
                        if (!materialPresence) materialPresence.emplace();
                        (*materialPresence)[item.afterMat.uid] = false;
                    } else if (item.materialIndex >= materialCount) {
                        return false;
                    }
                    --materialCount;
                } else {
                    if (item.afterMat.uid.isValid()) {
                        if (hasMat(item.afterMat.uid)) return false;
                        if (!materialPresence) materialPresence.emplace();
                        (*materialPresence)[item.afterMat.uid] = true;
                    }
                    ++materialCount;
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

bool SceneStore::applyHistoryOp(HistoryOp& op, bool isUndo, bool unchanged) {
    bool ok = true;
    std::visit([&](auto& item) {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, TransformDeltaEntry>) {
            for (const auto& ti : item.items) {
                const auto target = ti.guid.isValid() ? findByGuid(ti.guid) :
                                    isAlive(ti.id) ? ti.id : EntityId::invalid();
                if (!target.isValid()) { ok = false; continue; }
                if (ti.affectsPivot) setLocalPivot(target, isUndo ? ti.beforePivot : ti.afterPivot);
                else                 setLocalTransform(target, isUndo ? ti.beforeLocal : ti.afterLocal);
            }
            if (ok) replayGroupPivots(item.frozenGroupPivots, isUndo);
        } else if constexpr (std::is_same_v<T, HistoryEntityCreateOp>) {
            if (isUndo) {
                EntityId id = findByGuid(item.snap.guid);
                if (id.isValid()) {
                    const u32 slot = handles_.toDense(id);
                    if (!atomic_.active) {
                        if (item.snap.meshIndex == kInvalidU32 && meshIndices_[slot] != kInvalidU32) {
                            item.snap.meshIndex = meshIndices_[slot];
                            item.snap.localSphere = localSpheres_[slot];
                            adjustHistoryMeshEntityRef(item.snap.meshIndex, item.snap.guid, true);
                        }
                        if (canonicalMeshesMut_ && item.snap.meshIndex < canonicalMeshesMut_->size()) {
                            const auto& cm = (*canonicalMeshesMut_)[item.snap.meshIndex];
                            if (!cm.materialPalette.empty()) {
                                item.stashedMeshPaletteGuids.clear();
                                item.stashedMeshPaletteGuids.reserve(cm.materialPalette.size());
                                for (u32 pm : cm.materialPalette) {
                                    item.stashedMeshPaletteGuids.push_back(pm < materials_.size() ? materials_[pm].uid : Guid128{});
                                }
                                item.stashedMeshTriMats = cm.triMaterialIds;
                            }
                        }
                    }
                    std::vector<Guid128> plantMatUids;
                    if (auto pit = plantMatBindings_.find(id.raw); pit != plantMatBindings_.end()) {
                        if (!atomic_.active) {
                            item.hasStashedPlantBinding = true;
                            item.stashedPlantBinding    = pit->second;
                            item.stashedBarkMatGuid     = (pit->second.barkMatId < materials_.size()) ? materials_[pit->second.barkMatId].uid : Guid128{};
                            item.stashedFoliageMatGuid  = (pit->second.foliageMatId < materials_.size()) ? materials_[pit->second.foliageMatId].uid : Guid128{};
                        }
                        const auto notePlantMat = [&](u32 mid) {
                            if (mid < materials_.size() && !isDefaultMaterial(mid)) {
                                const Guid128 u = materials_[mid].uid;
                                if (u.isValid() && std::find(plantMatUids.begin(), plantMatUids.end(), u) == plantMatUids.end()) {
                                    plantMatUids.push_back(u);
                                }
                            }
                        };
                        notePlantMat(pit->second.barkMatId);
                        notePlantMat(pit->second.foliageMatId);
                    }
                    destroyEntity(id);
                    item.prunedPlantMaterials.clear();
                    for (const Guid128& u : plantMatUids) {
                        const u32 idx = findMaterialByGuid(u);
                        if (idx < materials_.size() && !isDefaultMaterial(idx) && !isMaterialReferencedLive(idx)) {
                            if (!atomic_.active) {
                                MaterialRecord rec = materials_[idx];
                                captureMaterialTextureGuids(rec);
                                item.prunedPlantMaterials.push_back(StashedPlantMaterial{idx, std::move(rec)});
                            }
                            eraseMaterialAtAndRemap(idx);
                        }
                    }
                }
            } else {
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
            }
        } else if constexpr (std::is_same_v<T, HistoryEntityDeleteOp>) {
            if (isUndo) {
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
            } else {
                EntityId id = findByGuid(item.snap.guid);
                if (id.isValid()) destroyEntity(id);
            }
        } else if constexpr (std::is_same_v<T, HistoryBatchDeleteOp>) {
            if (isUndo) {
                restoreCompactMeshBatch(item.records);
                if (atomic_.active) for (const auto& rec : item.records) if (!findByGuid(rec.guid).isValid()) ok = false;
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
        } else if constexpr (std::is_same_v<T, HistoryEntityMetaOp>) {
            EntityId id = findByGuid(item.entityGuid);
            if (!id.isValid()) { ok = false; return; }
            switch (item.field) {
            case EntityMetaField::Name:
                if (const auto* p = std::get_if<MetaBeforeAfter<std::string>>(&item.payload)) setName(id, isUndo ? p->before : p->after);
                break;
            case EntityMetaField::Visible:
                if (const auto* p = std::get_if<MetaBeforeAfter<bool>>(&item.payload)) setVisible(id, isUndo ? p->before : p->after);
                break;
            case EntityMetaField::Enabled:
                if (const auto* p = std::get_if<MetaBeforeAfter<bool>>(&item.payload)) setEnabled(id, isUndo ? p->before : p->after);
                break;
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
        } else if constexpr (std::is_same_v<T, HistoryLocalizeOp>) {
            ok = applyInstanceLocalization(item, isUndo);
        } else if constexpr (std::is_same_v<T, HistorySelectionOp>) {
            ok = restoreSelection(isUndo ? item.before : item.after);
            if (ok && item.wasCustom.has_value()) writeRowKeys(item.keys, *item.wasCustom, isUndo);
        } else if constexpr (std::is_same_v<T, HistoryMotionOp>) {
            item.exchange(animation_, item.create != isUndo);
        } else if constexpr (std::is_same_v<T, HistoryAuthorOp>) {
            // Only committed actions retire the newly allocated identities.
            if (!atomic_.active) editor::author::exchangeAuthorHistory(authorData_, item.owner, item.alternate);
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

bool SceneStore::undo() {
    return transferHistory(true);
}
bool SceneStore::redo() {
    return transferHistory(false);
}

bool SceneStore::transferHistory(bool isUndo) {
    auto& from = isUndo ? undoStack_ : redoStack_;
    auto& to = isUndo ? redoStack_ : undoStack_;
    if (atomic_.active || historyReplay_ || from.empty()) return false;
    auto& entry = from.back();
    const auto replay = editor::replayOrder(entry.ops.size(), isUndo);
    if (!replay.count) return false;
#if defined(__cpp_exceptions)
    try {
#endif
        ReplayProjection projection(*this, entry.ops);
        for (size_t i = 0; i < replay.count; ++i)
            if (!projection.accept(entry.ops[replay.index(i)], replay.undo)) return false;
        if (to.size() == to.capacity()) to.reserve(to.size() + std::max<size_t>(1, to.size() / 2));
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) { return false; }
#endif
    const u64 beforeBytes = entry.approxBytes();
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
    to.push_back(std::move(entry));
    from.pop_back();
    if (from.empty()) std::vector<HistoryEntry>{}.swap(from);
    refreshHistoryTextureBytes();
    enforceHistoryBudget(&to.back());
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
            std::vector<EntityId> chainIds;
            chainGuids.push_back(cg);
            chainIds.push_back(cid);
            u32 curSlot = handles_.toDense(cid);
            for (u32 depth = 0; curSlot != kInvalidU32 && depth < count(); ++depth) {
                const u32 pSlot = parentSlots_[curSlot];
                if (pSlot == kInvalidU32 || kinds_[pSlot] == EntityKind::Cloner) break;
                chainGuids.push_back(guids_[pSlot]);
                chainIds.push_back(entityIds_[pSlot]);
                curSlot = pSlot;
            }
            const auto inChainGuid = [&](Guid128 g) {
                return std::find(chainGuids.begin(), chainGuids.end(), g) != chainGuids.end();
            };
            const auto inChainId = [&](EntityId id) {
                return std::find(chainIds.begin(), chainIds.end(), id) != chainIds.end();
            };
            // Only preserve if this history entry is NOT an explicit authored transform on this camera or its ancestors.
            bool explicitCameraTransform = false;
            for (const auto& op : entry.ops) {
                if (const auto* td = std::get_if<TransformDeltaEntry>(&op)) {
                    for (const auto& it : td->items) {
                        if (inChainGuid(it.guid) || inChainId(it.id)) { explicitCameraTransform = true; break; }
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
                        if (!atomic_.active && pm.createOp) {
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
            if (atomic_.active && snap) {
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
                if (!id.isValid() || (snap->groupPayload && !atomic_.active &&
                    !saveGroupPayload(*snap, handles_.toDense(id), true))) restored = false;
                else {
                    if (isUndo && create != nullptr) {
                        // Atomic rollback removes unpublished copies. Regular Undo keeps their IDs.
                        if (atomic_.active && snap->hasAuthorData) authorData_.discardOwner(snap->guid);
                        const u32 slot = handles_.toDense(id);
                        if (!atomic_.active) {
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
                            if (!atomic_.active) {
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
            if (const auto* td = std::get_if<TransformDeltaEntry>(&op)) {
                for (const auto& it : td->items) {
                    if (it.guid.isValid()) noteTransformReplay(it.guid);
                    else if (isAlive(it.id)) noteTransformReplay(guids_[handles_.toDense(it.id)]);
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

std::vector<EntityId> SceneStore::selectedRoots() const {
    std::vector<EntityId> out;
    if (selectedCount_ == 0) return out;
    const u32 n = count();
    if (selectedList_.size() == 1u) {
        const u32 s = handles_.toDense(selectedList_[0]);
        if (s != kInvalidU32 && (flags_[s] & kEntitySelected)) {
            out.push_back(selectedList_[0]);
            return out;
        }
    }
    if (!selectedList_.empty() && selectedList_.size() <= (n / 16u) + 16u) {
        std::vector<u32> slots;
        slots.reserve(selectedList_.size());
        for (EntityId sid : selectedList_) {
            const u32 s = handles_.toDense(sid);
            if (s != kInvalidU32 && (flags_[s] & kEntitySelected)) slots.push_back(s);
        }
        if (slots.size() > 1u) std::sort(slots.begin(), slots.end());
        out.reserve(slots.size());
        for (u32 i : slots) {
            bool ancestorSelected = false;
            u32 p = parentSlots_[i];
            u32 guard = 0;
            while (p != kInvalidU32 && p < n && guard++ < n) {
                if (flags_[p] & kEntitySelected) {
                    ancestorSelected = true;
                    break;
                }
                p = parentSlots_[p];
            }
            if (!ancestorSelected) out.push_back(entityIds_[i]);
        }
        return out;
    }
    out.reserve(selectedCount_);
    for (u32 i = 0; i < n; ++i) {
        if (!(flags_[i] & kEntitySelected)) continue;
        bool ancestorSelected = false;
        u32 p = parentSlots_[i];
        u32 guard = 0;
        while (p != kInvalidU32 && p < n && guard++ < n) {
            if (flags_[p] & kEntitySelected) {
                ancestorSelected = true;
                break;
            }
            p = parentSlots_[p];
        }
        if (!ancestorSelected) out.push_back(entityIds_[i]);
    }
    return out;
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
    std::vector<EntityId> out;
    if (selectedCount_ == 0) return out;
    const u32 n = count();
    if (selectedList_.size() == 1u) {
        const u32 s = handles_.toDense(selectedList_[0]);
        if (s != kInvalidU32 && (flags_[s] & kEntitySelected)) {
            out.push_back(selectedList_[0]);
            return out;
        }
    }
    if (!selectedList_.empty() && selectedList_.size() <= (n / 16u) + 16u) {
        std::vector<u32> slots;
        slots.reserve(selectedList_.size());
        for (EntityId sid : selectedList_) {
            const u32 s = handles_.toDense(sid);
            if (s != kInvalidU32 && (flags_[s] & kEntitySelected)) slots.push_back(s);
        }
        if (slots.size() > 1u) std::sort(slots.begin(), slots.end());
        out.reserve(slots.size());
        for (u32 i : slots) {
            bool ancestorSelected = false;
            u32 p = parentSlots_[i];
            u32 guard = 0;
            while (p != kInvalidU32 && p < n && guard++ < n) {
                if (kinds_[p] == EntityKind::Cloner) break;
                if (flags_[p] & kEntitySelected) {
                    ancestorSelected = true;
                    break;
                }
                p = parentSlots_[p];
            }
            if (!ancestorSelected) out.push_back(entityIds_[i]);
        }
        return out;
    }
    out.reserve(selectedCount_);
    for (u32 i = 0; i < n; ++i) {
        if (!(flags_[i] & kEntitySelected)) continue;
        bool ancestorSelected = false;
        u32 p = parentSlots_[i];
        u32 guard = 0;
        while (p != kInvalidU32 && p < n && guard++ < n) {
            if (kinds_[p] == EntityKind::Cloner) break;
            if (flags_[p] & kEntitySelected) {
                ancestorSelected = true;
                break;
            }
            p = parentSlots_[p];
        }
        if (!ancestorSelected) out.push_back(entityIds_[i]);
    }
    return out;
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
