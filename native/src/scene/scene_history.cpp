#include "scene_store_internal.hpp"

namespace frame {

using namespace store_detail;

// =============================================================================
// Unified Chronological Undo / Redo Engine
// =============================================================================

void SceneStore::clearHistory() {
    const bool hadEntries = !undoStack_.empty() || !redoStack_.empty();
    for (const auto& entry : undoStack_) adjustHistoryTextureLeases(entry, false);
    for (const auto& entry : redoStack_) adjustHistoryTextureLeases(entry, false);
    std::vector<HistoryEntry>{}.swap(undoStack_);
    std::vector<HistoryEntry>{}.swap(redoStack_);
    std::vector<HistoryTextureRef>{}.swap(historyTextureRefs_);
    historyBytes_ = 0;
    historyTextureBytes_ = 0;
    historyTransformActions_ = 0;
    if (hadEntries) ++historyEvictionRevision_;
}

void SceneStore::commitTransformDelta(TransformDeltaEntry&& entry) {
    if (entry.items.empty()) return;
    // A gesture commits directly from the UI. Reject the entire delta if any frame is invalid.
    for (const auto& item : entry.items) {
        for (const Mat4d* matrix : {&item.beforeLocal, &item.afterLocal, &item.beforePivot, &item.afterPivot})
            for (const f64 value : matrix->m) if (!std::isfinite(value)) return;
    }
    // No-op guard (AGENTS.md:23): unchanged gestures must never create Undo or clear Redo!
    entry.items.erase(std::remove_if(entry.items.begin(), entry.items.end(), [](const TransformDeltaEntry::Item& it) {
        return it.affectsPivot ? mat4EqualBitwise(it.beforePivot, it.afterPivot)
                               : mat4EqualBitwise(it.beforeLocal, it.afterLocal);
    }), entry.items.end());
    if (entry.items.empty()) return;
    // Stamp stable GUIDs so Undo/Redo stays valid even across create/delete cycles!
    for (auto& item : entry.items) {
        if (!item.guid.isValid() && isAlive(item.id)) {
            item.guid = guids_[handles_.toDense(item.id)];
        }
    }
    HistoryEntry h{};
    h.label = entry.items[0].affectsPivot ? "Pivot" : "Transform";
    h.ops.push_back(std::move(entry));
    commitHistory(std::move(h));
}

void SceneStore::commitHistory(HistoryEntry&& entry) {
    if (entry.ops.empty()) return;
    prepareHistoryTextureLeases(entry);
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
    const bool hadRedo = !redoStack_.empty();
    for (const auto& e : redoStack_) {
        historyBytes_ -= std::min(historyBytes_, e.approxBytes());
        historyTransformActions_ -= e.isTransformOnly() ? 1u : 0u;
        adjustHistoryTextureLeases(e, false);
    }
    std::vector<HistoryEntry>{}.swap(redoStack_);
    if (hadRedo) ++historyEvictionRevision_;
    historyBytes_ += entry.approxBytes();
    historyTransformActions_ += entry.isTransformOnly() ? 1u : 0u;
    undoStack_.push_back(std::move(entry));
    refreshHistoryTextureBytes();
    enforceHistoryBudget();
}

void SceneStore::coalesceUndoEntriesSince(u32 startDepth, std::string label) {
    if (undoStack_.size() <= static_cast<size_t>(startDepth) + 1u) return;
    HistoryEntry combined{};
    combined.label = std::move(label);
    for (size_t i = startDepth; i < undoStack_.size(); ++i) {
        auto& e = undoStack_[i];
        historyBytes_ -= std::min(historyBytes_, e.approxBytes());
        historyTransformActions_ -= e.isTransformOnly() ? 1u : 0u;
        adjustHistoryTextureLeases(e, false);
        for (auto& op : e.ops) combined.ops.push_back(std::move(op));
    }
    undoStack_.resize(startDepth);
    refreshHistoryTextureBytes();
    if (!combined.ops.empty()) commitHistory(std::move(combined));
}

SceneStore::AtomicBatchToken SceneStore::beginAtomicBatch() {
    AtomicBatchToken tok{};
    tok.startDepth = static_cast<u32>(undoStack_.size());
    tok.savedRedo  = std::move(redoStack_);
    redoStack_.clear();
    tok.active     = true;
    return tok;
}

void SceneStore::commitAtomicBatch(AtomicBatchToken& token, std::string label) {
    if (!token.active) return;
    token.active = false;
    if (undoStack_.size() > static_cast<size_t>(token.startDepth)) {
        // Release texture leases held by the superseded Redo stack.
        for (const auto& e : token.savedRedo) {
            historyBytes_ -= std::min(historyBytes_, e.approxBytes());
            historyTransformActions_ -= e.isTransformOnly() ? 1u : 0u;
            adjustHistoryTextureLeases(e, false);
        }
        if (!token.savedRedo.empty()) ++historyEvictionRevision_;
        token.savedRedo.clear();
        coalesceUndoEntriesSince(token.startDepth, std::move(label));
        refreshHistoryTextureBytes();
        enforceHistoryBudget();
    } else {
        // No undoable mutations occurred: preserve preexisting Redo stack untouched.
        redoStack_ = std::move(token.savedRedo);
        token.savedRedo.clear();
    }
}

void SceneStore::rollbackAtomicBatch(AtomicBatchToken& token) {
    if (!token.active) return;
    token.active = false;
    suppressHistoryReplayNotice_ = true;
    while (undoStack_.size() > static_cast<size_t>(token.startDepth)) {
        if (!undo()) break;
    }
    suppressHistoryReplayNotice_ = false;
    // Discard temporary entries rolled onto redoStack_ by the rollback undos.
    for (const auto& e : redoStack_) {
        historyBytes_ -= std::min(historyBytes_, e.approxBytes());
        historyTransformActions_ -= e.isTransformOnly() ? 1u : 0u;
        adjustHistoryTextureLeases(e, false);
    }
    redoStack_.clear();
    redoStack_ = std::move(token.savedRedo);
    token.savedRedo.clear();
    refreshHistoryTextureBytes();
    enforceHistoryBudget();
}

void SceneStore::enforceHistoryBudget() {
    // Include unused stack capacity and both branches. Prefer releasing empty
    // slots before discarding another chronological action.
    if (historyBytes() > kMaxHistoryBytes) {
        undoStack_.shrink_to_fit();
        redoStack_.shrink_to_fit();
        historyTextureRefs_.shrink_to_fit();
    }
    while (historyBytes() > kMaxHistoryBytes || historyTransformActions_ > kMaxHistoryTransformActions) {
        const bool bytesExceeded = historyBytes() > kMaxHistoryBytes;
        auto* stack = !undoStack_.empty() ? &undoStack_ : &redoStack_;
        if (stack->empty()) {
            clearHistory();
            break;
        }
        size_t evictIdx = 0;
        if (!bytesExceeded && historyTransformActions_ > kMaxHistoryTransformActions) {
            // Only transform-action cap exceeded: evict the oldest transform-only entry,
            // preserving earlier non-transform (create/delete/topology) history!
            bool found = false;
            for (size_t i = 0; i < undoStack_.size(); ++i) {
                if (undoStack_[i].isTransformOnly()) { stack = &undoStack_; evictIdx = i; found = true; break; }
            }
            if (!found) {
                for (size_t i = 0; i < redoStack_.size(); ++i) {
                    if (redoStack_[i].isTransformOnly()) { stack = &redoStack_; evictIdx = i; found = true; break; }
                }
            }
            if (!found) { historyTransformActions_ = 0u; break; }
        }
        const auto& victim = (*stack)[evictIdx];
        historyBytes_ -= std::min(historyBytes_, victim.approxBytes());
        historyTransformActions_ -= victim.isTransformOnly() ? 1u : 0u;
        adjustHistoryTextureLeases(victim, false);
        stack->erase(stack->begin() + static_cast<ptrdiff_t>(evictIdx));
        if (stack->empty()) std::vector<HistoryEntry>{}.swap(*stack);
        refreshHistoryTextureBytes();
        ++historyEvictionRevision_;
    }
}

void SceneStore::collectLiveMeshSlots(u32 slotCount, std::vector<u8>& outLiveMask) const {
    outLiveMask.assign(slotCount, 0u);
    if (slotCount == 0u) return;
    const u32 n = count();
    for (u32 i = 0; i < n; ++i) {
        const u32 mi = meshIndices_[i];
        if (mi < slotCount) outLiveMask[mi] = 1u;
    }
}

void SceneStore::collectReferencedMeshSlots(u32 slotCount, std::vector<u8>& outReferencedMask) const {
    collectLiveMeshSlots(slotCount, outReferencedMask);
    if (slotCount == 0u) return;
    auto markStack = [&](const std::vector<HistoryEntry>& stack) {
        for (const auto& entry : stack) {
            for (const auto& op : entry.ops) {
                std::visit([&](const auto& item) {
                    using T = std::decay_t<decltype(item)>;
                    if constexpr (std::is_same_v<T, HistoryEntityCreateOp> || std::is_same_v<T, HistoryEntityDeleteOp>) {
                        if (item.snap.meshIndex < slotCount) outReferencedMask[item.snap.meshIndex] = 1u;
                    } else if constexpr (std::is_same_v<T, HistoryBatchDeleteOp>) {
                        for (const auto& rec : item.records) {
                            if (rec.meshIndex < slotCount) outReferencedMask[rec.meshIndex] = 1u;
                        }
                    } else if constexpr (std::is_same_v<T, HistoryEntityMetaOp>) {
                        if (const auto* mb = std::get_if<MetaBeforeAfter<MetaMeshBinding>>(&item.payload)) {
                            if (mb->before.meshIndex < slotCount) outReferencedMask[mb->before.meshIndex] = 1u;
                            if (mb->after.meshIndex < slotCount)  outReferencedMask[mb->after.meshIndex]  = 1u;
                        }
                    } else if constexpr (std::is_same_v<T, HistoryCustomOp>) {
                        for (u32 mi : item.meshLeases) {
                            if (mi < slotCount) outReferencedMask[mi] = 1u;
                        }
                    }
                }, op);
            }
        }
    };
    markStack(undoStack_);
    markStack(redoStack_);
}

bool SceneStore::isMeshSlotReferencedInHistory(u32 meshIdx, Guid128 ignoreSameEntityGuid) const {
    if (meshIdx == kInvalidU32) return false;
    auto scanStack = [&](const std::vector<HistoryEntry>& stack) -> bool {
        for (const auto& entry : stack) {
            for (const auto& op : entry.ops) {
                bool hit = false;
                std::visit([&](const auto& item) {
                    using T = std::decay_t<decltype(item)>;
                    if constexpr (std::is_same_v<T, HistoryEntityCreateOp> || std::is_same_v<T, HistoryEntityDeleteOp>) {
                        if (item.snap.meshIndex == meshIdx &&
                            (!ignoreSameEntityGuid.isValid() || item.snap.guid != ignoreSameEntityGuid)) {
                            hit = true;
                        }
                    } else if constexpr (std::is_same_v<T, HistoryBatchDeleteOp>) {
                        for (const auto& rec : item.records) {
                            if (rec.meshIndex == meshIdx &&
                                (!ignoreSameEntityGuid.isValid() || rec.guid != ignoreSameEntityGuid)) {
                                hit = true;
                                break;
                            }
                        }
                    } else if constexpr (std::is_same_v<T, HistoryEntityMetaOp>) {
                        if (const auto* mb = std::get_if<MetaBeforeAfter<MetaMeshBinding>>(&item.payload)) {
                            if (mb->before.meshIndex == meshIdx || mb->after.meshIndex == meshIdx) hit = true;
                        }
                    } else if constexpr (std::is_same_v<T, HistoryCustomOp>) {
                        for (u32 mi : item.meshLeases) {
                            if (mi == meshIdx) { hit = true; break; }
                        }
                    }
                }, op);
                if (hit) return true;
            }
        }
        return false;
    };
    return scanStack(undoStack_) || scanStack(redoStack_);
}

u32 SceneStore::reclaimUnreferencedMeshes(std::vector<CanonicalMesh>& meshes, std::vector<u32>* outFreeSlots) const {
    std::vector<u8> refMask;
    const u32 n = static_cast<u32>(meshes.size());
    collectReferencedMeshSlots(n, refMask);
    u32 reclaimed = 0u;
    for (u32 i = 0; i < n; ++i) {
        if (refMask[i] == 0u) {
            if (!meshes[i].positions.empty() || !meshes[i].indices.empty() || !meshes[i].name.empty()) {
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

void SceneStore::applyHistoryOp(const HistoryOp& op, bool isUndo) {
    std::visit([&](const auto& item) {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, TransformDeltaEntry>) {
            for (const auto& ti : item.items) {
                EntityId target = isAlive(ti.id) ? ti.id : (ti.guid.isValid() ? findByGuid(ti.guid) : EntityId::invalid());
                if (!target.isValid()) continue;
                if (ti.affectsPivot) setLocalPivot(target, isUndo ? ti.beforePivot : ti.afterPivot);
                else                 setLocalTransform(target, isUndo ? ti.beforeLocal : ti.afterLocal);
            }
        } else if constexpr (std::is_same_v<T, HistoryEntityCreateOp>) {
            if (isUndo) {
                EntityId id = findByGuid(item.snap.guid);
                if (id.isValid()) destroyEntity(id);
            } else {
                if (!findByGuid(item.snap.guid).isValid()) {
                    restoreEntitySnapshot(item.snap);
                }
            }
        } else if constexpr (std::is_same_v<T, HistoryEntityDeleteOp>) {
            if (isUndo) {
                EntityId restored = findByGuid(item.snap.guid);
                if (!restored.isValid()) restored = restoreEntitySnapshot(item.snap);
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
                                                       : Mat4d::mulAffine(Mat4d::inverseAffine(worldTransforms_[rSlot]), worldTransforms_[cs]);
                        }
                    }
                    depthOrderDirty_      = true;
                    allTransformsDirty_   = true;
                    fullGpuUploadPending_ = true;
                    ++structureRevision_;
                    ++transformRevision_;
                }
            } else {
                EntityId id = findByGuid(item.snap.guid);
                if (id.isValid()) destroyEntity(id);
            }
        } else if constexpr (std::is_same_v<T, HistoryBatchDeleteOp>) {
            if (isUndo) {
                restoreCompactMeshBatch(item.records);
            } else {
                std::vector<EntityId> toKill;
                toKill.reserve(item.records.size());
                for (const auto& rec : item.records) {
                    const EntityId id = findByGuid(rec.guid);
                    if (id.isValid()) toKill.push_back(id);
                }
                if (!toKill.empty()) destroyEntitiesBatch(toKill);
            }
        } else if constexpr (std::is_same_v<T, HistoryReparentOp>) {
            EntityId id = findByGuid(item.entityGuid);
            if (!id.isValid()) return;
            const Guid128 targetPGuid = isUndo ? item.beforeParentGuid : item.afterParentGuid;
            EntityId pId = targetPGuid.isValid() ? findByGuid(targetPGuid) : EntityId::invalid();
            const u32 slot = handles_.toDense(id);
            parentSlots_[slot]     = pId.isValid() ? handles_.toDense(pId) : kInvalidU32;
            localTransforms_[slot] = isUndo ? item.beforeLocal : item.afterLocal;
            depthOrderDirty_      = true;
            allTransformsDirty_   = true;
            fullGpuUploadPending_ = true;
            ++structureRevision_;
            ++transformRevision_;
        } else if constexpr (std::is_same_v<T, HistoryEntityMetaOp>) {
            EntityId id = findByGuid(item.entityGuid);
            if (!id.isValid()) return;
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
                    if (!materials_.empty() && item.materialIndex == materials_.size() - 1) {
                        materialGuidMap_.erase(materials_.back().uid);
                        materials_.pop_back();
                        ++materialRevision_;
                    }
                } else {
                    if (findMaterialByGuid(item.afterMat.uid) == kInvalidU32) {
                        addMaterial(item.afterMat);
                    }
                }
            } else {
                updateMaterial(item.materialIndex, isUndo ? item.beforeMat : item.afterMat);
            }
        } else if constexpr (std::is_same_v<T, HistoryCustomOp>) {
            if (isUndo) { if (item.undoFn) item.undoFn(); }
            else        { if (item.redoFn) item.redoFn(); }
            if (!item.textureLeases.empty()) {
                for (auto& material : materials_) resolveMaterialTextureGuids(material);
            }
        }
    }, op);
}

bool SceneStore::undo() {
    if (undoStack_.empty()) return false;
    HistoryEntry entry = std::move(undoStack_.back());
    undoStack_.pop_back();
    if (undoStack_.empty()) std::vector<HistoryEntry>{}.swap(undoStack_);
    // Preserve navigated Camera world frames across non-authored-camera hierarchy/reparent/object-copy Undo
    // (AGENTS.md:57,58: navigated cameras keep their frames; newly restored copied cameras keep authored placement)
    std::vector<std::pair<Guid128, Mat4d>> preservedNavCamWorlds;
    if (!cameraNavRevisions_.empty()) {
        for (const auto& [cg, rev] : cameraNavRevisions_) {
            if (rev == 0u) continue;
            const EntityId cid = findByGuid(cg);
            if (!cid.isValid() || !isAlive(cid)) continue;
            // Only preserve if this history entry is NOT an explicit authored transform on this camera
            bool explicitCameraTransform = false;
            for (const auto& op : entry.ops) {
                if (const auto* td = std::get_if<TransformDeltaEntry>(&op)) {
                    for (const auto& it : td->items) {
                        if (it.guid == cg || it.id == cid) { explicitCameraTransform = true; break; }
                    }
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
        std::vector<EntityId> pendingDestroy;
        for (auto it = entry.ops.rbegin(); it != entry.ops.rend(); ++it) {
            if (const auto* createOp = std::get_if<HistoryEntityCreateOp>(&(*it))) {
                const EntityId id = findByGuid(createOp->snap.guid);
                if (id.isValid()) pendingDestroy.push_back(id);
            } else {
                if (!pendingDestroy.empty()) {
                    destroyEntitiesBatch(pendingDestroy);
                    pendingDestroy.clear();
                }
                applyHistoryOp(*it, true);
            }
        }
        if (!pendingDestroy.empty()) destroyEntitiesBatch(pendingDestroy);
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
        animation_.evaluateIntoScene(*this, animation_.timeline().currentFrame);
    }
    redoStack_.push_back(std::move(entry));
    refreshHistoryTextureBytes();
    enforceHistoryBudget();
    if (!suppressHistoryReplayNotice_) {
        lastHistoryReplayAction_ = "undo";
        ++historyReplayRevision_;
    }
    return true;
}

bool SceneStore::redo() {
    if (redoStack_.empty()) return false;
    HistoryEntry entry = std::move(redoStack_.back());
    redoStack_.pop_back();
    if (redoStack_.empty()) std::vector<HistoryEntry>{}.swap(redoStack_);
    std::vector<std::pair<Guid128, Mat4d>> preservedNavCamWorlds;
    if (!cameraNavRevisions_.empty()) {
        for (const auto& [cg, rev] : cameraNavRevisions_) {
            if (rev == 0u) continue;
            const EntityId cid = findByGuid(cg);
            if (!cid.isValid() || !isAlive(cid)) continue;
            bool explicitCameraTransform = false;
            for (const auto& op : entry.ops) {
                if (const auto* td = std::get_if<TransformDeltaEntry>(&op)) {
                    for (const auto& it : td->items) {
                        if (it.guid == cg || it.id == cid) { explicitCameraTransform = true; break; }
                    }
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
        std::vector<EntityId> pendingDestroy;
        for (const auto& op : entry.ops) {
            if (const auto* delOp = std::get_if<HistoryEntityDeleteOp>(&op)) {
                const EntityId id = findByGuid(delOp->snap.guid);
                if (id.isValid()) pendingDestroy.push_back(id);
            } else {
                if (!pendingDestroy.empty()) {
                    destroyEntitiesBatch(pendingDestroy);
                    pendingDestroy.clear();
                }
                applyHistoryOp(op, false);
            }
        }
        if (!pendingDestroy.empty()) destroyEntitiesBatch(pendingDestroy);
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
        animation_.evaluateIntoScene(*this, animation_.timeline().currentFrame);
    }
    undoStack_.push_back(std::move(entry));
    refreshHistoryTextureBytes();
    enforceHistoryBudget();
    if (!suppressHistoryReplayNotice_) {
        lastHistoryReplayAction_ = "redo";
        ++historyReplayRevision_;
    }
    return true;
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
