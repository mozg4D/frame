#include "scene_store_internal.hpp"

namespace frame {

using namespace store_detail;

// =============================================================================
// Undo-Aware Property Mutators & Generator Parameters
// =============================================================================

bool SceneStore::setNameWithUndo(EntityId id, std::string name) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return false;
    if (names_[slot] == name) return false;
    auto op = HistoryEntityMetaOp::make<std::string>(guids_[slot], EntityMetaField::Name, names_[slot], name);
    setName(id, std::move(name));
    HistoryEntry h{};
    h.label = "Rename";
    h.ops.push_back(std::move(op));
    commitHistory(std::move(h));
    return true;
}

bool SceneStore::setVisibleWithUndo(EntityId id, bool visible) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return false;
    const bool cur = (flags_[slot] & kEntityVisible) != 0;
    if (cur == visible) return false;
    auto op = HistoryEntityMetaOp::make<bool>(guids_[slot], EntityMetaField::Visible, cur, visible);
    setVisible(id, visible);
    HistoryEntry h{};
    h.label = visible ? "Show" : "Hide";
    h.ops.push_back(std::move(op));
    commitHistory(std::move(h));
    return true;
}

bool SceneStore::setEnabledWithUndo(EntityId id, bool enabled) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return false;
    const bool cur = (flags_[slot] & kEntityEnabled) != 0;
    if (cur == enabled) return false;
    HistoryEntry h{};
    h.label = enabled ? "Enable" : "Disable";
    // Canonical HTML parity: enabling a Camera disables all other enabled Cameras in the same Undo!
    if (enabled && kinds_[slot] == EntityKind::Camera) {
        for (u32 i = 0; i < count(); ++i) {
            if (i != slot && kinds_[i] == EntityKind::Camera && (flags_[i] & kEntityEnabled) != 0) {
                auto disOp = HistoryEntityMetaOp::make<bool>(guids_[i], EntityMetaField::Enabled, true, false);
                setEnabled(entityIds_[i], false);
                h.ops.push_back(std::move(disOp));
            }
        }
    }
    auto op = HistoryEntityMetaOp::make<bool>(guids_[slot], EntityMetaField::Enabled, cur, enabled);
    setEnabled(id, enabled);
    h.ops.push_back(std::move(op));
    commitHistory(std::move(h));
    return true;
}

bool SceneStore::setVisibleBatchWithUndo(std::span<const std::pair<EntityId, bool>> changes) {
    HistoryEntry h{};
    h.label = "Toggle Visibility";
    for (const auto& [id, target] : changes) {
        const u32 slot = handles_.toDense(id);
        if (slot == kInvalidU32) continue;
        const bool cur = (flags_[slot] & kEntityVisible) != 0;
        if (cur == target) continue;
        auto op = HistoryEntityMetaOp::make<bool>(guids_[slot], EntityMetaField::Visible, cur, target);
        setVisible(id, target);
        h.ops.push_back(std::move(op));
    }
    if (h.ops.empty()) return false;
    commitHistory(std::move(h));
    return true;
}

bool SceneStore::setEnabledBatchWithUndo(std::span<const std::pair<EntityId, bool>> changes) {
    HistoryEntry h{};
    h.label = "Toggle Enable";
    EntityId lastEnabledCam = EntityId::invalid();
    for (const auto& [id, target] : changes) {
        const u32 slot = handles_.toDense(id);
        if (slot == kInvalidU32) continue;
        if (target && kinds_[slot] == EntityKind::Camera) lastEnabledCam = id;
    }
    if (lastEnabledCam.isValid()) {
        for (u32 i = 0; i < count(); ++i) {
            if (entityIds_[i] != lastEnabledCam && kinds_[i] == EntityKind::Camera && (flags_[i] & kEntityEnabled) != 0) {
                auto disOp = HistoryEntityMetaOp::make<bool>(guids_[i], EntityMetaField::Enabled, true, false);
                setEnabled(entityIds_[i], false);
                h.ops.push_back(std::move(disOp));
            }
        }
    }
    for (const auto& [id, target] : changes) {
        const u32 slot = handles_.toDense(id);
        if (slot == kInvalidU32) continue;
        const bool effTarget = (kinds_[slot] == EntityKind::Camera && lastEnabledCam.isValid())
                                   ? (id == lastEnabledCam)
                                   : target;
        const bool cur = (flags_[slot] & kEntityEnabled) != 0;
        if (cur == effTarget) continue;
        auto op = HistoryEntityMetaOp::make<bool>(guids_[slot], EntityMetaField::Enabled, cur, effTarget);
        setEnabled(id, effTarget);
        h.ops.push_back(std::move(op));
    }
    if (h.ops.empty()) return false;
    commitHistory(std::move(h));
    return true;
}

std::vector<SceneStore::EntityMaterialChip> SceneStore::collectEntityMaterialChips(
    EntityId id, std::span<const CanonicalMesh> meshes) const {
    std::vector<EntityMaterialChip> out;
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return out;
    const u32 matSz   = static_cast<u32>(materials_.size());
    const u32 baseMat = materialIds_[slot];
    const bool hasBase = (baseMat != kInvalidU32 && baseMat < matSz);

    // Match hash_codec.cpp exportAuthoredMaterialTags exactly so UI, AI inspect,
    // tag editing, and HASH round-trip share ONE canonical material-tag model.
    if (auto it = materialTags_.find(id.raw); it != materialTags_.end()) {
        const auto& tags = it->second;
        size_t lastUnmasked = tags.size();
        for (size_t t = 0; t < tags.size(); ++t) {
            if (tags[t].materialId < matSz && isUnmaskedMaterialTag(tags[t])) {
                lastUnmasked = t;
            }
        }
        if (lastUnmasked == tags.size() && hasBase) {
            EntityMaterialChip baseChip{};
            baseChip.materialId        = baseMat;
            baseChip.tagIndex          = kInvalidU32;
            baseChip.tagUid            = materials_[baseMat].uid;
            baseChip.isUnmasked        = true;
            baseChip.representsBaseMat = true;
            out.push_back(baseChip);
        }
        for (size_t t = 0; t < tags.size(); ++t) {
            const auto& tg = tags[t];
            if (tg.materialId >= matSz) continue;
            const bool unmasked = isUnmaskedMaterialTag(tg);
            if (unmasked && !hasBase) continue; // Explicit base removal hides stale unmasked tags.
            const bool isBaseSlot = (t == lastUnmasked && hasBase);
            const u32 matId = isBaseSlot ? baseMat : tg.materialId;
            EntityMaterialChip chip{};
            chip.materialId        = matId;
            chip.tagIndex          = static_cast<u32>(t);
            chip.tagUid            = tg.tagUid.isValid() ? tg.tagUid : materials_[matId].uid;
            chip.isUnmasked        = unmasked;
            chip.representsBaseMat = isBaseSlot;
            out.push_back(chip);
        }
        return out;
    }

    if (hasBase) {
        EntityMaterialChip baseChip{};
        baseChip.materialId        = baseMat;
        baseChip.tagIndex          = kInvalidU32;
        baseChip.tagUid            = materials_[baseMat].uid;
        baseChip.isUnmasked        = true;
        baseChip.representsBaseMat = true;
        out.push_back(baseChip);
    }

    const std::span<const CanonicalMesh> meshSpan =
        !meshes.empty()
            ? meshes
            : (canonicalMeshesMut_ ? std::span<const CanonicalMesh>(*canonicalMeshesMut_)
                                   : std::span<const CanonicalMesh>{});
    const u32 mIdx = meshIndices_[slot];
    if (mIdx < meshSpan.size()) {
        for (u32 pm : meshSpan[mIdx].materialPalette) {
            if (pm >= matSz) continue;
            const bool dup = std::any_of(out.begin(), out.end(), [&](const EntityMaterialChip& c) {
                return c.materialId == pm;
            });
            if (!dup) {
                EntityMaterialChip chip{};
                chip.materialId        = pm;
                chip.tagIndex          = kInvalidU32;
                chip.tagUid            = materials_[pm].uid;
                chip.isUnmasked        = false;
                chip.representsBaseMat = false;
                chip.isPaletteFallback = true;
                out.push_back(chip);
            }
        }
    }
    return out;
}

namespace {

struct PropTagMatBinding {
    MaterialFaceTag tag;
    Guid128         matGuid{};
};

std::vector<PropTagMatBinding> capturePropTagBindings(const SceneStore& self,
                                                      const std::vector<MaterialFaceTag>& tags) {
    std::vector<PropTagMatBinding> out;
    out.reserve(tags.size());
    const auto& mats = self.materials();
    for (const auto& t : tags) {
        Guid128 mg{};
        if (t.materialId < mats.size()) mg = mats[t.materialId].uid;
        out.push_back({t, mg});
    }
    return out;
}

std::vector<MaterialFaceTag> resolvePropTagBindings(const SceneStore& self,
                                                    const std::vector<PropTagMatBinding>& bindings) {
    std::vector<MaterialFaceTag> out;
    out.reserve(bindings.size());
    const auto& mats = self.materials();
    for (const auto& b : bindings) {
        MaterialFaceTag t = b.tag;
        if (b.matGuid.isValid()) {
            const u32 resolved = self.findMaterialByGuid(b.matGuid);
            if (resolved != kInvalidU32 && resolved < mats.size()) {
                t.materialId = resolved;
            } else {
                continue;
            }
        } else if (t.materialId != kInvalidU32 && t.materialId >= mats.size()) {
            continue;
        }
        out.push_back(std::move(t));
    }
    return out;
}

std::vector<Guid128> capturePaletteGuids(const SceneStore& self, const std::vector<u32>& pal) {
    std::vector<Guid128> out;
    out.reserve(pal.size());
    const auto& mats = self.materials();
    for (u32 mid : pal) {
        out.push_back((mid < mats.size()) ? mats[mid].uid : Guid128{});
    }
    return out;
}

std::vector<u32> resolvePaletteGuids(const SceneStore& self,
                                     const std::vector<Guid128>& palGuids,
                                     const std::vector<u32>& fallbackPal) {
    std::vector<u32> out;
    out.reserve(palGuids.size());
    const auto& mats = self.materials();
    for (size_t i = 0; i < palGuids.size(); ++i) {
        if (palGuids[i].isValid()) {
            const u32 resolved = self.findMaterialByGuid(palGuids[i]);
            out.push_back((resolved != kInvalidU32 && resolved < mats.size()) ? resolved : 0u);
        } else if (i < fallbackPal.size() && fallbackPal[i] < mats.size()) {
            out.push_back(fallbackPal[i]);
        } else {
            out.push_back(0u);
        }
    }
    return out;
}

} // namespace

bool SceneStore::removeEntityMaterialTagWithUndo(EntityId id, u32 chipIndex) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return false;
    const auto chips = collectEntityMaterialChips(id);
    if (chipIndex >= chips.size()) return false;
    const EntityMaterialChip chip = chips[chipIndex];
    const u32 baseMat = materialIds_[slot];
    const Guid128 g = guids_[slot];

    if (chip.tagIndex == kInvalidU32 && chip.representsBaseMat) {
        const Guid128 beforeBaseGuid = (baseMat < materials_.size()) ? materials_[baseMat].uid : Guid128{};
        setEntityMaterial(id, kInvalidU32);
        HistoryCustomOp cop{};
        cop.approxBytes = 128u;
        cop.sceneUndoFn = [g, baseMat, beforeBaseGuid](SceneStore& self) {
            const EntityId eid = self.findByGuid(g);
            if (!eid.isValid() || !self.isAlive(eid)) return;
            const u32 resolved = beforeBaseGuid.isValid() ? self.findMaterialByGuid(beforeBaseGuid) : baseMat;
            self.setEntityMaterial(eid, (resolved < self.materials().size()) ? resolved : kInvalidU32);
        };
        cop.sceneRedoFn = [g](SceneStore& self) {
            const EntityId eid = self.findByGuid(g);
            if (!eid.isValid() || !self.isAlive(eid)) return;
            self.setEntityMaterial(eid, kInvalidU32);
        };
        commitHistory(HistoryEntry{"Remove Material Tag", {std::move(cop)}});
        return true;
    }
    if (chip.tagIndex != kInvalidU32) {
        auto it = materialTags_.find(id.raw);
        if (it == materialTags_.end() || chip.tagIndex >= it->second.size()) return false;
        auto beforeTags = it->second;
        auto afterTags  = beforeTags;
        afterTags.erase(afterTags.begin() + chip.tagIndex);

        u32 nextBase = baseMat;
        if (chip.representsBaseMat) {
            nextBase = kInvalidU32;
            for (size_t t = afterTags.size(); t > 0; --t) {
                const auto& tg = afterTags[t - 1u];
                if (tg.materialId < materials_.size() && isUnmaskedMaterialTag(tg)) {
                    nextBase = tg.materialId;
                    break;
                }
            }
        }
        const Guid128 beforeBaseGuid = (baseMat < materials_.size()) ? materials_[baseMat].uid : Guid128{};
        const Guid128 afterBaseGuid  = (nextBase < materials_.size()) ? materials_[nextBase].uid : Guid128{};
        auto beforeBindings = capturePropTagBindings(*this, beforeTags);
        auto afterBindings  = capturePropTagBindings(*this, afterTags);

        const u32 origMi = meshIndices_[slot];
        const bool hasMesh = (canonicalMeshesMut_ && origMi < canonicalMeshesMut_->size());
        u32 targetMi = origMi;
        const bool didCow = (hasMesh && isMeshSlotShared(id, origMi, true));
        if (didCow) {
            targetMi = static_cast<u32>(canonicalMeshesMut_->size());
            canonicalMeshesMut_->push_back((*canonicalMeshesMut_)[origMi]);
        }

        auto applyState = [g, origMi, targetMi, hasMesh, didCow](
            SceneStore& self, u32 fallbackBase, const Guid128& baseGuid,
            const std::vector<PropTagMatBinding>& bindings, bool isUndoStep) {
            const EntityId eid = self.findByGuid(g);
            if (!eid.isValid() || !self.isAlive(eid)) return;
            const u32 baseResolved = baseGuid.isValid() ? self.findMaterialByGuid(baseGuid) : fallbackBase;
            self.setEntityMaterial(eid, (baseResolved < self.materials().size()) ? baseResolved : kInvalidU32);
            self.setMaterialTags(eid, resolvePropTagBindings(self, bindings));
            if (hasMesh && self.canonicalMeshesMut_) {
                const u32 desiredMi = isUndoStep ? origMi : targetMi;
                if (didCow && desiredMi < self.canonicalMeshesMut_->size()) {
                    self.setMeshIndex(eid, desiredMi, (*self.canonicalMeshesMut_)[desiredMi].sphere);
                }
                if (!(didCow && isUndoStep)) {
                    const u32 mIdx = self.meshIndices()[self.toDense(eid)];
                    if (mIdx < self.canonicalMeshesMut_->size()) {
                        auto& cm = (*self.canonicalMeshesMut_)[mIdx];
                        cm.materialPalette.clear();
                        cm.triMaterialIds.assign(cm.indices.size() / 3u, 0u);
                        self.applyMaterialTagsToMesh(eid, cm);
                        ++self.meshPaletteRevision_;
                    }
                }
            }
            self.fullGpuUploadPending_ = true;
            ++self.materialRevision_;
        };

        applyState(*this, nextBase, afterBaseGuid, afterBindings, false);
        HistoryCustomOp cop{};
        if (hasMesh) cop.meshLeases.push_back(origMi);
        if (didCow && targetMi != origMi) cop.meshLeases.push_back(targetMi);
        cop.approxBytes = 256u + sizeof(PropTagMatBinding) * (beforeBindings.size() + afterBindings.size());
        cop.sceneUndoFn = [applyState, baseMat, beforeBaseGuid, b = std::move(beforeBindings)](SceneStore& self) {
            applyState(self, baseMat, beforeBaseGuid, b, true);
        };
        cop.sceneRedoFn = [applyState, nextBase, afterBaseGuid, a = std::move(afterBindings)](SceneStore& self) {
            applyState(self, nextBase, afterBaseGuid, a, false);
        };
        commitHistory(HistoryEntry{"Remove Material Tag", {std::move(cop)}});
        return true;
    }
    const u32 origMi = meshIndices_[slot];
    if (chip.isPaletteFallback && canonicalMeshesMut_ && origMi < canonicalMeshesMut_->size()) {
        const u32 targetMat = chip.materialId;
        const auto& origPal = (*canonicalMeshesMut_)[origMi].materialPalette;
        if (std::find(origPal.begin(), origPal.end(), targetMat) == origPal.end()) return false;
        u32 targetMi = origMi;
        const bool didCow = isMeshSlotShared(id, origMi, true);
        if (didCow) {
            targetMi = static_cast<u32>(canonicalMeshesMut_->size());
            canonicalMeshesMut_->push_back((*canonicalMeshesMut_)[origMi]);
            setMeshIndex(id, targetMi, (*canonicalMeshesMut_)[targetMi].sphere);
        }
        auto& cm = (*canonicalMeshesMut_)[targetMi];
        auto beforePal      = cm.materialPalette;
        auto beforePalGuids = capturePaletteGuids(*this, beforePal);
        auto beforeTriMats  = cm.triMaterialIds;
        store_detail::remapOrCompactMeshPalette(cm, [targetMat](u32 m) {
            return (m == targetMat) ? kInvalidU32 : m;
        });
        auto afterPal      = cm.materialPalette;
        auto afterPalGuids = capturePaletteGuids(*this, afterPal);
        auto afterTriMats  = cm.triMaterialIds;
        ++meshPaletteRevision_;
        ++materialRevision_;
        fullGpuUploadPending_ = true;
        HistoryCustomOp cop{};
        cop.meshLeases.push_back(origMi);
        if (didCow && targetMi != origMi) cop.meshLeases.push_back(targetMi);
        cop.sceneUndoFn = [g, origMi, didCow, beforePal, beforePalGuids, beforeTriMats](SceneStore& self) {
            if (self.canonicalMeshesMut_) {
                if (didCow) {
                    if (EntityId eid = self.findByGuid(g); eid.isValid() && origMi < self.canonicalMeshesMut_->size()) {
                        self.setMeshIndex(eid, origMi, (*self.canonicalMeshesMut_)[origMi].sphere);
                    }
                } else if (origMi < self.canonicalMeshesMut_->size()) {
                    (*self.canonicalMeshesMut_)[origMi].materialPalette = resolvePaletteGuids(self, beforePalGuids, beforePal);
                    (*self.canonicalMeshesMut_)[origMi].triMaterialIds  = beforeTriMats;
                    ++self.meshPaletteRevision_;
                }
            }
            ++self.materialRevision_;
            self.fullGpuUploadPending_ = true;
        };
        cop.sceneRedoFn = [g, targetMi, didCow, afterPal, afterPalGuids, afterTriMats](SceneStore& self) {
            if (self.canonicalMeshesMut_ && targetMi < self.canonicalMeshesMut_->size()) {
                if (didCow) {
                    if (EntityId eid = self.findByGuid(g); eid.isValid()) {
                        self.setMeshIndex(eid, targetMi, (*self.canonicalMeshesMut_)[targetMi].sphere);
                    }
                }
                (*self.canonicalMeshesMut_)[targetMi].materialPalette = resolvePaletteGuids(self, afterPalGuids, afterPal);
                (*self.canonicalMeshesMut_)[targetMi].triMaterialIds  = afterTriMats;
                ++self.meshPaletteRevision_;
            }
            ++self.materialRevision_;
            self.fullGpuUploadPending_ = true;
        };
        cop.approxBytes = 128u + vectorHeapBytes(beforeTriMats) + vectorHeapBytes(afterTriMats);
        commitHistory(HistoryEntry{"Remove Material Tag", {std::move(cop)}});
        return true;
    }
    return false;
}

bool SceneStore::replaceEntityMaterialTagWithUndo(EntityId id, u32 chipIndex, u32 newMaterialId) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32 || newMaterialId >= materials_.size()) return false;
    const auto chips = collectEntityMaterialChips(id);
    if (chipIndex >= chips.size()) return false;
    const EntityMaterialChip chip = chips[chipIndex];
    const u32 baseMat = materialIds_[slot];

    if (chip.tagIndex == kInvalidU32 && chip.representsBaseMat) {
        if (baseMat == newMaterialId) return true;
        return setEntityMaterialWithUndo(std::span<const EntityId>(&id, 1u), newMaterialId);
    }
    if (chip.tagIndex != kInvalidU32) {
        auto it = materialTags_.find(id.raw);
        if (it == materialTags_.end() || chip.tagIndex >= it->second.size()) return false;
        if (chip.materialId == newMaterialId && it->second[chip.tagIndex].materialId == newMaterialId) return true;
        const Guid128 g = guids_[slot];
        auto beforeTags = it->second;
        auto afterTags  = beforeTags;
        afterTags[chip.tagIndex].materialId = newMaterialId;

        const u32 nextBase = chip.representsBaseMat ? newMaterialId : baseMat;
        const Guid128 beforeBaseGuid = (baseMat < materials_.size()) ? materials_[baseMat].uid : Guid128{};
        const Guid128 afterBaseGuid  = (nextBase < materials_.size()) ? materials_[nextBase].uid : Guid128{};
        auto beforeBindings = capturePropTagBindings(*this, beforeTags);
        auto afterBindings  = capturePropTagBindings(*this, afterTags);

        const u32 origMi = meshIndices_[slot];
        const bool hasMesh = (canonicalMeshesMut_ && origMi < canonicalMeshesMut_->size());
        u32 targetMi = origMi;
        const bool didCow = (hasMesh && isMeshSlotShared(id, origMi, true));
        if (didCow) {
            targetMi = static_cast<u32>(canonicalMeshesMut_->size());
            canonicalMeshesMut_->push_back((*canonicalMeshesMut_)[origMi]);
        }

        auto applyState = [g, origMi, targetMi, hasMesh, didCow](
            SceneStore& self, u32 fallbackBase, const Guid128& baseGuid,
            const std::vector<PropTagMatBinding>& bindings, bool isUndoStep) {
            const EntityId eid = self.findByGuid(g);
            if (!eid.isValid() || !self.isAlive(eid)) return;
            const u32 baseResolved = baseGuid.isValid() ? self.findMaterialByGuid(baseGuid) : fallbackBase;
            self.setEntityMaterial(eid, (baseResolved < self.materials().size()) ? baseResolved : kInvalidU32);
            self.setMaterialTags(eid, resolvePropTagBindings(self, bindings));
            if (hasMesh && self.canonicalMeshesMut_) {
                const u32 desiredMi = isUndoStep ? origMi : targetMi;
                if (didCow && desiredMi < self.canonicalMeshesMut_->size()) {
                    self.setMeshIndex(eid, desiredMi, (*self.canonicalMeshesMut_)[desiredMi].sphere);
                }
                if (!(didCow && isUndoStep)) {
                    const u32 mIdx = self.meshIndices()[self.toDense(eid)];
                    if (mIdx < self.canonicalMeshesMut_->size()) {
                        auto& cm = (*self.canonicalMeshesMut_)[mIdx];
                        cm.materialPalette.clear();
                        cm.triMaterialIds.assign(cm.indices.size() / 3u, 0u);
                        self.applyMaterialTagsToMesh(eid, cm);
                        ++self.meshPaletteRevision_;
                    }
                }
            }
            self.fullGpuUploadPending_ = true;
            ++self.materialRevision_;
        };

        applyState(*this, nextBase, afterBaseGuid, afterBindings, false);
        HistoryCustomOp cop{};
        if (hasMesh) cop.meshLeases.push_back(origMi);
        if (didCow && targetMi != origMi) cop.meshLeases.push_back(targetMi);
        cop.approxBytes = 256u + sizeof(PropTagMatBinding) * (beforeBindings.size() + afterBindings.size());
        cop.sceneUndoFn = [applyState, baseMat, beforeBaseGuid, b = std::move(beforeBindings)](SceneStore& self) {
            applyState(self, baseMat, beforeBaseGuid, b, true);
        };
        cop.sceneRedoFn = [applyState, nextBase, afterBaseGuid, a = std::move(afterBindings)](SceneStore& self) {
            applyState(self, nextBase, afterBaseGuid, a, false);
        };
        commitHistory(HistoryEntry{"Replace Material Tag", {std::move(cop)}});
        return true;
    }
    return false;
}

bool SceneStore::assignMaskedMaterialWithUndo(EntityId id,
                                              u32 materialId,
                                              std::span<const u32> faceIndices,
                                              std::span<const u32> cellIndices) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32 || materialId >= materials_.size()) return false;
    if (faceIndices.empty() && cellIndices.empty()) {
        return setEntityMaterialWithUndo(std::span<const EntityId>(&id, 1u), materialId);
    }

    const Guid128 g = guids_[slot];
    std::vector<MaterialFaceTag> beforeTags;
    if (auto it = materialTags_.find(id.raw); it != materialTags_.end()) beforeTags = it->second;
    std::vector<MaterialFaceTag> afterTags = beforeTags;

    MaterialFaceTag newTag{};
    newTag.tagUid     = allocateFreshGuid();
    newTag.materialId = materialId;
    if (!faceIndices.empty()) {
        newTag.faceIndices.assign(faceIndices.begin(), faceIndices.end());
        std::sort(newTag.faceIndices.begin(), newTag.faceIndices.end());
        newTag.faceIndices.erase(std::unique(newTag.faceIndices.begin(), newTag.faceIndices.end()), newTag.faceIndices.end());
    }
    if (!cellIndices.empty()) {
        newTag.cellIndices.assign(cellIndices.begin(), cellIndices.end());
        std::sort(newTag.cellIndices.begin(), newTag.cellIndices.end());
        newTag.cellIndices.erase(std::unique(newTag.cellIndices.begin(), newTag.cellIndices.end()), newTag.cellIndices.end());
    }
    afterTags.push_back(std::move(newTag));

    auto beforeBindings = capturePropTagBindings(*this, beforeTags);
    auto afterBindings  = capturePropTagBindings(*this, afterTags);

    const u32 origMi = meshIndices_[slot];
    const bool hasMesh = (canonicalMeshesMut_ && origMi < canonicalMeshesMut_->size());
    u32 targetMi = origMi;
    const bool didCow = (hasMesh && isMeshSlotShared(id, origMi, true));
    std::vector<u32> beforePal;
    std::vector<Guid128> beforePalGuids;
    std::vector<u16> beforeTriMats;
    if (hasMesh) {
        if (didCow) {
            targetMi = static_cast<u32>(canonicalMeshesMut_->size());
            canonicalMeshesMut_->push_back((*canonicalMeshesMut_)[origMi]);
        } else {
            beforePal      = (*canonicalMeshesMut_)[origMi].materialPalette;
            beforePalGuids = capturePaletteGuids(*this, beforePal);
            beforeTriMats  = (*canonicalMeshesMut_)[origMi].triMaterialIds;
        }
    }

    auto applyTags = [g, origMi, targetMi, hasMesh, didCow, beforePal, beforePalGuids, beforeTriMats](
        SceneStore& self, const std::vector<PropTagMatBinding>& bindings, bool isUndoStep) {
        const EntityId eid = self.findByGuid(g);
        if (!eid.isValid() || !self.isAlive(eid)) return;
        auto resolved = resolvePropTagBindings(self, bindings);
        const bool resolvedEmpty = resolved.empty();
        self.setMaterialTags(eid, std::move(resolved));
        if (hasMesh && self.canonicalMeshesMut_) {
            const u32 desiredMi = isUndoStep ? origMi : targetMi;
            if (didCow && desiredMi < self.canonicalMeshesMut_->size()) {
                self.setMeshIndex(eid, desiredMi, (*self.canonicalMeshesMut_)[desiredMi].sphere);
            }
            if (!(didCow && isUndoStep)) {
                const u32 mIdx = self.meshIndices()[self.toDense(eid)];
                if (mIdx < self.canonicalMeshesMut_->size()) {
                    auto& cm = (*self.canonicalMeshesMut_)[mIdx];
                    if (isUndoStep && !didCow && resolvedEmpty && !beforePalGuids.empty()) {
                        cm.materialPalette = resolvePaletteGuids(self, beforePalGuids, beforePal);
                        cm.triMaterialIds  = beforeTriMats;
                    } else {
                        cm.materialPalette.clear();
                        cm.triMaterialIds.assign(cm.indices.size() / 3u, 0u);
                        self.applyMaterialTagsToMesh(eid, cm);
                    }
                    ++self.meshPaletteRevision_;
                }
            }
        }
        self.fullGpuUploadPending_ = true;
        ++self.materialRevision_;
    };

    applyTags(*this, afterBindings, false);
    HistoryCustomOp cop{};
    if (hasMesh) cop.meshLeases.push_back(origMi);
    if (didCow && targetMi != origMi) cop.meshLeases.push_back(targetMi);
    cop.approxBytes = 256u + sizeof(PropTagMatBinding) * (beforeBindings.size() + afterBindings.size()) +
                      vectorHeapBytes(beforeTriMats);
    cop.sceneUndoFn = [applyTags, b = std::move(beforeBindings)](SceneStore& self) { applyTags(self, b, true); };
    cop.sceneRedoFn = [applyTags, a = std::move(afterBindings)](SceneStore& self) { applyTags(self, a, false); };
    commitHistory(HistoryEntry{"Assign Material Mask", {std::move(cop)}});
    return true;
}

bool SceneStore::transferMaterialTagWithUndo(EntityId srcId, u32 srcChipIndex, EntityId dstId, bool copyMode) {
    if (!isAlive(srcId) || !isAlive(dstId) || srcId == dstId) return false;
    const u32 srcSlot = handles_.toDense(srcId);
    const u32 dstSlot = handles_.toDense(dstId);
    const auto srcChips = collectEntityMaterialChips(srcId);
    if (srcChipIndex >= srcChips.size()) return false;
    const EntityMaterialChip chip = srcChips[srcChipIndex];
    const u32 matId = chip.materialId;
    if (matId == kInvalidU32 || matId >= materials_.size()) return false;

    // Canonical HTML semantics: dropping a Material tag onto a different owner assigns it unmasked (copy keeps source; move removes source!)
    HistoryEntry h{};
    h.label = copyMode ? "Copy Material Tag" : "Move Material Tag";
    const u32 dstBeforeMat = materialIds_[dstSlot];
    if (dstBeforeMat != matId) {
        const Guid128 dstG = guids_[dstSlot];
        const Guid128 dstBeforeGuid = (dstBeforeMat < materials_.size()) ? materials_[dstBeforeMat].uid : Guid128{};
        const Guid128 dstAfterGuid  = materials_[matId].uid;
        setEntityMaterial(dstId, matId);
        HistoryCustomOp dstOp{};
        dstOp.approxBytes = 128u;
        dstOp.sceneUndoFn = [dstG, dstBeforeMat, dstBeforeGuid](SceneStore& self) {
            const EntityId eid = self.findByGuid(dstG);
            if (!eid.isValid() || !self.isAlive(eid)) return;
            const u32 r = dstBeforeGuid.isValid() ? self.findMaterialByGuid(dstBeforeGuid) : dstBeforeMat;
            self.setEntityMaterial(eid, (r < self.materials().size()) ? r : kInvalidU32);
        };
        dstOp.sceneRedoFn = [dstG, matId, dstAfterGuid](SceneStore& self) {
            const EntityId eid = self.findByGuid(dstG);
            if (!eid.isValid() || !self.isAlive(eid)) return;
            const u32 r = dstAfterGuid.isValid() ? self.findMaterialByGuid(dstAfterGuid) : matId;
            self.setEntityMaterial(eid, (r < self.materials().size()) ? r : kInvalidU32);
        };
        h.ops.push_back(std::move(dstOp));
    }
    if (!copyMode) {
        const u32 srcBaseMat = materialIds_[srcSlot];
        const Guid128 srcG = guids_[srcSlot];
        if (chip.tagIndex == kInvalidU32 && chip.representsBaseMat) {
            const Guid128 srcBeforeGuid = (srcBaseMat < materials_.size()) ? materials_[srcBaseMat].uid : Guid128{};
            setEntityMaterial(srcId, kInvalidU32);
            HistoryCustomOp srcOp{};
            srcOp.approxBytes = 128u;
            srcOp.sceneUndoFn = [srcG, srcBaseMat, srcBeforeGuid](SceneStore& self) {
                const EntityId eid = self.findByGuid(srcG);
                if (!eid.isValid() || !self.isAlive(eid)) return;
                const u32 r = srcBeforeGuid.isValid() ? self.findMaterialByGuid(srcBeforeGuid) : srcBaseMat;
                self.setEntityMaterial(eid, (r < self.materials().size()) ? r : kInvalidU32);
            };
            srcOp.sceneRedoFn = [srcG](SceneStore& self) {
                const EntityId eid = self.findByGuid(srcG);
                if (!eid.isValid() || !self.isAlive(eid)) return;
                self.setEntityMaterial(eid, kInvalidU32);
            };
            h.ops.push_back(std::move(srcOp));
        } else if (chip.tagIndex != kInvalidU32) {
            auto it = materialTags_.find(srcId.raw);
            if (it != materialTags_.end() && chip.tagIndex < it->second.size()) {
                auto beforeTags = it->second;
                auto afterTags  = beforeTags;
                afterTags.erase(afterTags.begin() + chip.tagIndex);
                u32 nextBase = srcBaseMat;
                if (chip.representsBaseMat) {
                    nextBase = kInvalidU32;
                    for (size_t t = afterTags.size(); t > 0; --t) {
                        const auto& tg = afterTags[t - 1u];
                        if (tg.materialId < materials_.size() && isUnmaskedMaterialTag(tg)) {
                            nextBase = tg.materialId;
                            break;
                        }
                    }
                }
                const Guid128 beforeBaseGuid = (srcBaseMat < materials_.size()) ? materials_[srcBaseMat].uid : Guid128{};
                const Guid128 afterBaseGuid  = (nextBase < materials_.size()) ? materials_[nextBase].uid : Guid128{};
                auto beforeBindings = capturePropTagBindings(*this, beforeTags);
                auto afterBindings  = capturePropTagBindings(*this, afterTags);

                const u32 origMi = meshIndices_[srcSlot];
                const bool hasMesh = (canonicalMeshesMut_ && origMi < canonicalMeshesMut_->size());
                u32 targetMi = origMi;
                const bool didCow = (hasMesh && isMeshSlotShared(srcId, origMi, true));
                if (didCow) {
                    targetMi = static_cast<u32>(canonicalMeshesMut_->size());
                    canonicalMeshesMut_->push_back((*canonicalMeshesMut_)[origMi]);
                }

                auto applySrcState = [srcG, origMi, targetMi, hasMesh, didCow](
                    SceneStore& self, u32 fallbackBase, const Guid128& baseGuid,
                    const std::vector<PropTagMatBinding>& bindings, bool isUndoStep) {
                    const EntityId eid = self.findByGuid(srcG);
                    if (!eid.isValid() || !self.isAlive(eid)) return;
                    const u32 baseResolved = baseGuid.isValid() ? self.findMaterialByGuid(baseGuid) : fallbackBase;
                    self.setEntityMaterial(eid, (baseResolved < self.materials().size()) ? baseResolved : kInvalidU32);
                    self.setMaterialTags(eid, resolvePropTagBindings(self, bindings));
                    if (hasMesh && self.canonicalMeshesMut_) {
                        const u32 desiredMi = isUndoStep ? origMi : targetMi;
                        if (didCow && desiredMi < self.canonicalMeshesMut_->size()) {
                            self.setMeshIndex(eid, desiredMi, (*self.canonicalMeshesMut_)[desiredMi].sphere);
                        }
                        if (!(didCow && isUndoStep)) {
                            const u32 mIdx = self.meshIndices()[self.toDense(eid)];
                            if (mIdx < self.canonicalMeshesMut_->size()) {
                                auto& cm = (*self.canonicalMeshesMut_)[mIdx];
                                cm.materialPalette.clear();
                                cm.triMaterialIds.assign(cm.indices.size() / 3u, 0u);
                                self.applyMaterialTagsToMesh(eid, cm);
                                ++self.meshPaletteRevision_;
                            }
                        }
                    }
                    ++self.materialRevision_;
                    self.fullGpuUploadPending_ = true;
                };

                applySrcState(*this, nextBase, afterBaseGuid, afterBindings, false);
                HistoryCustomOp cop{};
                if (hasMesh) cop.meshLeases.push_back(origMi);
                if (didCow && targetMi != origMi) cop.meshLeases.push_back(targetMi);
                cop.approxBytes = 256u + sizeof(PropTagMatBinding) * (beforeBindings.size() + afterBindings.size());
                cop.sceneUndoFn = [applySrcState, srcBaseMat, beforeBaseGuid, b = std::move(beforeBindings)](SceneStore& self) {
                    applySrcState(self, srcBaseMat, beforeBaseGuid, b, true);
                };
                cop.sceneRedoFn = [applySrcState, nextBase, afterBaseGuid, a = std::move(afterBindings)](SceneStore& self) {
                    applySrcState(self, nextBase, afterBaseGuid, a, false);
                };
                h.ops.push_back(std::move(cop));
            }
        }
    }
    if (h.ops.empty()) return false;
    commitHistory(std::move(h));
    return true;
}

bool SceneStore::setPlantParamsAndNameWithUndo(EntityId id, const plants::PlantParams& p, std::string newName) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return false;
    const plants::PlantParams beforeP = plantParams_.contains(id.raw) ? plantParams_[id.raw] : plants::PlantParams{};
    const bool presetChanged = (beforeP.preset != p.preset);
    std::optional<std::vector<MaterialFaceTag>> beforeTags;
    std::optional<PlantMaterialBinding> beforeBinding;
    if (presetChanged) {
        if (auto tIt = materialTags_.find(id.raw); tIt != materialTags_.end()) beforeTags = tIt->second;
        else beforeTags = std::vector<MaterialFaceTag>{};
        if (auto bIt = plantMatBindings_.find(id.raw); bIt != plantMatBindings_.end()) beforeBinding = bIt->second;
    }
    const std::string beforeName = names_[slot];
    setPlantParams(id, p, false);
    const plants::PlantParams afterP = plantParams_[id.raw];
    if (!newName.empty() && newName != beforeName) setName(id, newName);
    HistoryEntry h{};
    h.label = "Edit Plant";
    if (presetChanged) {
        std::vector<MaterialFaceTag> afterTags;
        if (auto tIt = materialTags_.find(id.raw); tIt != materialTags_.end()) afterTags = tIt->second;
        const Guid128 g = guids_[slot];
        HistoryCustomOp cop{};
        cop.sceneUndoFn = [g, beforeP, beforeTags, beforeBinding](SceneStore& self) {
            const EntityId eid = self.findByGuid(g);
            if (!eid.isValid()) return;
            self.plantParams_[eid.raw] = beforeP;
            if (beforeTags && !beforeTags->empty()) self.materialTags_[eid.raw] = *beforeTags;
            else self.materialTags_.erase(eid.raw);
            if (beforeBinding) self.plantMatBindings_[eid.raw] = *beforeBinding;
            else self.plantMatBindings_.erase(eid.raw);
            self.fullGpuUploadPending_ = true;
            ++self.cadGeneratorRevision_;
            ++self.structureRevision_;
            ++self.materialRevision_;
        };
        cop.sceneRedoFn = [g, afterP, afterTags, beforeBinding](SceneStore& self) {
            const EntityId eid = self.findByGuid(g);
            if (!eid.isValid()) return;
            self.plantParams_[eid.raw] = afterP;
            if (!afterTags.empty()) self.materialTags_[eid.raw] = afterTags;
            else self.materialTags_.erase(eid.raw);
            if (beforeBinding) self.plantMatBindings_[eid.raw] = *beforeBinding;
            else self.plantMatBindings_.erase(eid.raw);
            self.fullGpuUploadPending_ = true;
            ++self.cadGeneratorRevision_;
            ++self.structureRevision_;
            ++self.materialRevision_;
        };
        cop.approxBytes = sizeof(plants::PlantParams) * 2u + plantHeapBytes(beforeP) + plantHeapBytes(afterP) +
                          ((beforeTags ? beforeTags->size() : 0u) + afterTags.size()) * sizeof(MaterialFaceTag) + 128u;
        h.ops.push_back(std::move(cop));
    } else {
        h.ops.push_back(HistoryEntityMetaOp::make<plants::PlantParams>(guids_[slot], EntityMetaField::PlantParams, beforeP, afterP));
    }
    if (!newName.empty() && newName != beforeName) {
        h.ops.push_back(HistoryEntityMetaOp::make<std::string>(guids_[slot], EntityMetaField::Name, beforeName, newName));
    }
    commitHistory(std::move(h));
    return true;
}

bool SceneStore::setEntityMaterialWithUndo(std::span<const EntityId> ids, u32 materialId) {
    HistoryEntry h{};
    h.label = "Assign Material";
    for (EntityId id : ids) {
        const u32 slot = handles_.toDense(id);
        if (slot == kInvalidU32) continue;
        if (materialIds_[slot] == materialId) continue;
        auto op = HistoryEntityMetaOp::make<u32>(guids_[slot], EntityMetaField::MaterialId, materialIds_[slot], materialId);
        setEntityMaterial(id, materialId);
        h.ops.push_back(std::move(op));
    }
    if (h.ops.empty()) return false;
    commitHistory(std::move(h));
    return true;
}

const InstanceParams* SceneStore::instanceParams(EntityId id) const {
    auto it = instanceParams_.find(id.raw);
    return it != instanceParams_.end() ? &it->second : nullptr;
}
const SymmetryParams* SceneStore::symmetryParams(EntityId id) const {
    auto it = symmetryParams_.find(id.raw);
    return it != symmetryParams_.end() ? &it->second : nullptr;
}
const ClonerParams* SceneStore::clonerParams(EntityId id) const {
    auto it = clonerParams_.find(id.raw);
    return it != clonerParams_.end() ? &it->second : nullptr;
}
const LightParams* SceneStore::lightParams(EntityId id) const {
    auto it = lightParams_.find(id.raw);
    return it != lightParams_.end() ? &it->second : nullptr;
}
std::vector<u32> SceneStore::splineSlots() const {
    std::vector<u32> slots;
    if (splineData_.empty()) return slots;
    slots.reserve(splineData_.size());
    const auto splineKind = [](EntityKind k) {
        return k == EntityKind::Spline || k == EntityKind::ParamSpline || k == EntityKind::SplinePatch;
    };
    // Preserve dense order for hit ties and drawing. Assemblies typically
    // have few curves. In curve-heavy scenes a linear scan avoids sorting.
    if (splineData_.size() < count() / 8u) {
        for (const auto& [raw, data] : splineData_) {
            const u32 slot = handles_.toDense(EntityId{raw});
            if (slot != kInvalidU32 && splineKind(kinds_[slot])) slots.push_back(slot);
        }
        std::sort(slots.begin(), slots.end());
    } else {
        for (u32 i = 0; i < count(); ++i)
            if (splineKind(kinds_[i]) && splineData_.contains(entityIds_[i].raw)) slots.push_back(i);
    }
    return slots;
}

const SplineNodeData* SceneStore::splineData(EntityId id) const {
    auto it = splineData_.find(id.raw);
    return it != splineData_.end() ? &it->second : nullptr;
}
SplineNodeData* SceneStore::splineDataMut(EntityId id) {
    auto it = splineData_.find(id.raw);
    if (it == splineData_.end()) return nullptr;
    ++cadGeneratorRevision_;
    return &it->second;
}
const cad::ExtrudeParams* SceneStore::extrudeParams(EntityId id) const {
    auto it = extrudeParams_.find(id.raw);
    return it != extrudeParams_.end() ? &it->second : nullptr;
}
const cad::LatheParams* SceneStore::latheParams(EntityId id) const {
    auto it = latheParams_.find(id.raw);
    return it != latheParams_.end() ? &it->second : nullptr;
}
const cad::SweepParams* SceneStore::sweepParams(EntityId id) const {
    auto it = sweepParams_.find(id.raw);
    return it != sweepParams_.end() ? &it->second : nullptr;
}
const BooleanParams* SceneStore::booleanParams(EntityId id) const {
    auto it = booleanParams_.find(id.raw);
    return it != booleanParams_.end() ? &it->second : nullptr;
}
const CameraParams* SceneStore::cameraParams(EntityId id) const {
    auto it = cameraParams_.find(id.raw);
    return it != cameraParams_.end() ? &it->second : nullptr;
}
const SplinePatchParams* SceneStore::splinePatchParams(EntityId id) const {
    auto it = splinePatchParams_.find(id.raw);
    return it != splinePatchParams_.end() ? &it->second : nullptr;
}
const TargetParams* SceneStore::targetParams(EntityId id) const {
    auto it = targetParams_.find(id.raw);
    return it != targetParams_.end() ? &it->second : nullptr;
}
const cad::UniteParams* SceneStore::uniteParams(EntityId id) const {
    auto it = uniteParams_.find(id.raw);
    return it != uniteParams_.end() ? &it->second : nullptr;
}
const parametric::ParamSolidDesc* SceneStore::paramSolidDesc(EntityId id) const {
    auto it = paramSolidDescs_.find(id.raw);
    return it != paramSolidDescs_.end() ? &it->second : nullptr;
}
const parametric::ParamSplineDesc* SceneStore::paramSplineDesc(EntityId id) const {
    auto it = paramSplineDescs_.find(id.raw);
    return it != paramSplineDescs_.end() ? &it->second : nullptr;
}
const plants::PlantParams* SceneStore::plantParams(EntityId id) const {
    auto it = plantParams_.find(id.raw);
    return it != plantParams_.end() ? &it->second : nullptr;
}
const StockAssetParams* SceneStore::stockAssetParams(EntityId id) const {
    auto it = stockAssetParams_.find(id.raw);
    return it != stockAssetParams_.end() ? &it->second : nullptr;
}

MorphTag* SceneStore::morphTag(EntityId id) {
    auto it = morphTags_.find(id.raw);
    return it != morphTags_.end() ? &it->second : nullptr;
}
const MorphTag* SceneStore::morphTag(EntityId id) const {
    auto it = morphTags_.find(id.raw);
    return it != morphTags_.end() ? &it->second : nullptr;
}
MorphTag& SceneStore::ensureMorphTag(EntityId id) {
    ++cadGeneratorRevision_;
    MorphTag& mt = morphTags_[id.raw];
    if (mt.uid.empty()) mt.uid = allocateFreshGuid().toHex();
    return mt;
}
void SceneStore::removeMorphTag(EntityId id) {
    if (morphTags_.erase(id.raw) > 0) ++cadGeneratorRevision_;
}

SplinePhysicsTag* SceneStore::physicsTag(EntityId id) {
    auto it = physicsTags_.find(id.raw);
    return it != physicsTags_.end() ? &it->second : nullptr;
}
const SplinePhysicsTag* SceneStore::physicsTag(EntityId id) const {
    auto it = physicsTags_.find(id.raw);
    return it != physicsTags_.end() ? &it->second : nullptr;
}
SplinePhysicsTag& SceneStore::ensurePhysicsTag(EntityId id) {
    return physicsTags_[id.raw];
}
void SceneStore::removePhysicsTag(EntityId id) {
    physicsTags_.erase(id.raw);
}

CurvatureTag* SceneStore::curvatureTag(EntityId id) {
    auto it = curvatureTags_.find(id.raw);
    return (it != curvatureTags_.end() && !it->second.empty()) ? &it->second[0] : nullptr;
}
const CurvatureTag* SceneStore::curvatureTag(EntityId id) const {
    auto it = curvatureTags_.find(id.raw);
    return (it != curvatureTags_.end() && !it->second.empty()) ? &it->second[0] : nullptr;
}
std::vector<CurvatureTag>* SceneStore::curvatureTags(EntityId id) {
    auto it = curvatureTags_.find(id.raw);
    return it != curvatureTags_.end() ? &it->second : nullptr;
}
const std::vector<CurvatureTag>* SceneStore::curvatureTags(EntityId id) const {
    auto it = curvatureTags_.find(id.raw);
    return it != curvatureTags_.end() ? &it->second : nullptr;
}
CurvatureTag& SceneStore::ensureCurvatureTag(EntityId id) {
    ++cadGeneratorRevision_;
    auto& vec = curvatureTags_[id.raw];
    if (vec.empty()) vec.emplace_back();
    return vec[0];
}
CurvatureTag& SceneStore::addCurvatureTag(EntityId id, CurvatureTag tag) {
    ++cadGeneratorRevision_;
    auto& vec = curvatureTags_[id.raw];
    vec.push_back(std::move(tag));
    return vec.back();
}
bool SceneStore::removeCurvatureTagAt(EntityId id, u32 tagIdx) {
    auto it = curvatureTags_.find(id.raw);
    if (it == curvatureTags_.end() || tagIdx >= it->second.size()) return false;
    bool earlierHasBackup = false;
    for (u32 bi = 0u; bi < tagIdx; ++bi) {
        if (it->second[bi].hasSourceBackup && !it->second[bi].sourceBackup.positions.empty()) {
            earlierHasBackup = true;
            break;
        }
    }
    CanonicalMesh removedBackup{};
    bool hadBackup = false;
    if (it->second[tagIdx].hasSourceBackup && !it->second[tagIdx].sourceBackup.positions.empty()) {
        removedBackup = std::move(it->second[tagIdx].sourceBackup);
        hadBackup = true;
    }
    it->second.erase(it->second.begin() + static_cast<ptrdiff_t>(tagIdx));
    if (hadBackup && !earlierHasBackup) {
        if (!it->second.empty()) {
            // The earliest CurvatureTag holds the true original pre-retopology mesh; later tags
            // only back up intermediate retopologized outputs. Transfer the true original backup
            // forward to the first remaining tag so removing tags in any order restores cleanly (C-61 / C26-01).
            it->second.front().sourceBackup = std::move(removedBackup);
            it->second.front().hasSourceBackup = true;
        } else if (isAlive(id)) {
            pendingMeshSourceRestores_.push_back(PendingMeshSourceRestore{
                guids_[handles_.toDense(id)],
                std::make_shared<CanonicalMesh>(std::move(removedBackup)),
                true
            });
        }
    }
    if (it->second.empty()) curvatureTags_.erase(it);
    ++cadGeneratorRevision_;
    return true;
}
void SceneStore::removeCurvatureTag(EntityId id) {
    auto it = curvatureTags_.find(id.raw);
    if (it == curvatureTags_.end()) return;
    if (isAlive(id)) {
        for (auto& ct : it->second) {
            if (ct.hasSourceBackup && !ct.sourceBackup.positions.empty()) {
                pendingMeshSourceRestores_.push_back(PendingMeshSourceRestore{
                    guids_[handles_.toDense(id)],
                    std::make_shared<CanonicalMesh>(std::move(ct.sourceBackup)),
                    true
                });
                break;
            }
        }
    }
    curvatureTags_.erase(it);
    ++cadGeneratorRevision_;
}

QuadPatchTag* SceneStore::quadPatchTag(EntityId id) {
    auto it = quadPatchTags_.find(id.raw);
    return it != quadPatchTags_.end() ? &it->second : nullptr;
}
const QuadPatchTag* SceneStore::quadPatchTag(EntityId id) const {
    auto it = quadPatchTags_.find(id.raw);
    return it != quadPatchTags_.end() ? &it->second : nullptr;
}
QuadPatchTag& SceneStore::ensureQuadPatchTag(EntityId id) {
    ++cadGeneratorRevision_;
    return quadPatchTags_[id.raw];
}
void SceneStore::removeQuadPatchTag(EntityId id) {
    auto it = quadPatchTags_.find(id.raw);
    if (it == quadPatchTags_.end()) return;
    if (it->second.hasSourceBackup && it->second.sourceBackup && isAlive(id)) {
        pendingMeshSourceRestores_.push_back(PendingMeshSourceRestore{
            guids_[handles_.toDense(id)],
            it->second.sourceBackup,
            false
        });
    }
    quadPatchTags_.erase(it);
    ++cadGeneratorRevision_;
}

const std::vector<MaterialFaceTag>* SceneStore::materialTags(EntityId id) const {
    auto it = materialTags_.find(id.raw);
    return it != materialTags_.end() ? &it->second : nullptr;
}
void SceneStore::setMaterialTags(EntityId id, std::vector<MaterialFaceTag> tags) {
    if (tags.empty()) materialTags_.erase(id.raw);
    else materialTags_[id.raw] = std::move(tags);
    fullGpuUploadPending_ = true;
    ++materialRevision_;
}

bool SceneStore::remapEntityMaterialFaceTags(EntityId id, std::span<const u32> oldToNewTriMap, u32 newTriCount) {
    auto it = materialTags_.find(id.raw);
    if (it == materialTags_.end() || it->second.empty()) return false;
    bool changed = false;
    const u32 maskByteCount = std::max<u32>(1u, (newTriCount + 7u) / 8u);
    for (auto& tag : it->second) {
        if (tag.faceIndices.empty()) {
            if (tag.authoredFaceMaskBytes > 0u && tag.authoredFaceMaskBytes != maskByteCount) {
                tag.authoredFaceMaskBytes = maskByteCount;
                changed = true;
            }
            continue;
        }
        std::vector<u32> remapped;
        remapped.reserve(tag.faceIndices.size());
        for (u32 oldFi : tag.faceIndices) {
            if (oldFi < oldToNewTriMap.size()) {
                const u32 newFi = oldToNewTriMap[oldFi];
                if (newFi != kInvalidU32 && newFi < newTriCount) {
                    remapped.push_back(newFi);
                }
            }
        }
        std::sort(remapped.begin(), remapped.end());
        remapped.erase(std::unique(remapped.begin(), remapped.end()), remapped.end());
        if (remapped != tag.faceIndices) {
            tag.faceIndices = std::move(remapped);
            // If all masked faces were collapsed/dropped, preserve an explicit empty bitmask
            // rather than silently promoting a masked tag into an unmasked whole-object override!
            if (tag.faceIndices.empty() && tag.cellIndices.empty()) {
                tag.authoredFaceMaskBytes = maskByteCount;
            } else if (tag.authoredFaceMaskBytes > 0u) {
                tag.authoredFaceMaskBytes = maskByteCount;
            }
            changed = true;
        }
    }
    if (changed) {
        fullGpuUploadPending_ = true;
        ++materialRevision_;
    }
    return changed;
}

bool SceneStore::remapEntityMaterialFaceTagsBySourceFaces(EntityId id, std::span<const i32> sourceFaces) {
    auto it = materialTags_.find(id.raw);
    if (it == materialTags_.end() || it->second.empty()) return false;
    bool changed = false;
    const u32 newTriCount   = static_cast<u32>(sourceFaces.size());
    const u32 maskByteCount = newTriCount == 0u ? 0u : std::max<u32>(1u, (newTriCount + 7u) / 8u);
    for (auto& tag : it->second) {
        if (tag.faceIndices.empty()) {
            if (tag.authoredFaceMaskBytes > 0u && tag.authoredFaceMaskBytes != maskByteCount) {
                tag.authoredFaceMaskBytes = maskByteCount;
                changed = true;
            }
            continue;
        }
        std::vector<u32> oldSorted = tag.faceIndices;
        std::sort(oldSorted.begin(), oldSorted.end());
        oldSorted.erase(std::unique(oldSorted.begin(), oldSorted.end()), oldSorted.end());
        std::vector<u32> remapped;
        for (u32 f = 0; f < newTriCount; ++f) {
            const i32 src = sourceFaces[f];
            if (src >= 0 && std::binary_search(oldSorted.begin(), oldSorted.end(), static_cast<u32>(src))) {
                remapped.push_back(f);
            }
        }
        if (remapped != tag.faceIndices || (tag.authoredFaceMaskBytes > 0u && tag.authoredFaceMaskBytes != maskByteCount)) {
            tag.faceIndices = std::move(remapped);
            if (tag.faceIndices.empty() && tag.cellIndices.empty()) {
                tag.authoredFaceMaskBytes = maskByteCount;
            } else if (tag.authoredFaceMaskBytes > 0u) {
                tag.authoredFaceMaskBytes = maskByteCount;
            }
            changed = true;
        }
    }
    if (changed) {
        fullGpuUploadPending_ = true;
        ++materialRevision_;
    }
    return changed;
}

const std::vector<NamedSurfaceDef>* SceneStore::namedSurfaces(EntityId id) const {
    auto it = namedSurfaces_.find(id.raw);
    return it != namedSurfaces_.end() ? &it->second : nullptr;
}

void SceneStore::setNamedSurfaces(EntityId id, std::vector<NamedSurfaceDef> surfaces) {
    if (!isAlive(id)) return;
    if (surfaces.empty()) namedSurfaces_.erase(id.raw);
    else                  namedSurfaces_[id.raw] = std::move(surfaces);
    ++structureRevision_; ++cadStructureRevision_;
}

std::vector<std::string> SceneStore::patchCellKeysForEntity(EntityId id) const {
    std::vector<std::string> keys;
    if (!isAlive(id)) return keys;
    const SplineCageData* cage = nullptr;
    SplineCageData tempCage{};
    if (const auto* sd = splineData(id); sd && !sd->cage.segments.empty()) {
        cage = &sd->cage;
    } else if (kinds_[handles_.toDense(id)] == EntityKind::SplinePatch) {
        std::vector<SplineCageData> inputs;
        for (EntityId ch : childrenOf(id)) collectSplineCagesInGenSpace(id, ch, inputs);
        if (inputs.size() == 1u && !inputs[0].segments.empty()) {
            tempCage = std::move(inputs[0]);
            cage = &tempCage;
        }
    }
    if (!cage) return keys;
    const std::vector<SplineCell> cells = cage->sourceCells.empty() ? resolveSplineCells(*cage) : cage->sourceCells;
    keys.reserve(cells.size());
    for (const auto& cell : cells) {
        std::vector<std::string> edgeIds;
        for (const auto& lp : cell.loops) {
            for (const auto& ref : lp) {
                if (ref.edge < cage->segments.size()) {
                    const std::string& sid = cage->segments[ref.edge].id;
                    edgeIds.push_back(sid.empty() ? ("e" + std::to_string(ref.edge)) : sid);
                }
            }
        }
        std::sort(edgeIds.begin(), edgeIds.end());
        edgeIds.erase(std::unique(edgeIds.begin(), edgeIds.end()), edgeIds.end());
        std::string key;
        for (size_t i = 0; i < edgeIds.size(); ++i) {
            if (i > 0u) key.push_back(',');
            key += edgeIds[i];
        }
        keys.push_back(std::move(key));
    }
    return keys;
}

void SceneStore::resolveMaterialTagCells(EntityId id,
                                         const MaterialFaceTag& tag,
                                         std::vector<u32>& outCells,
                                         std::vector<std::string>* outMissingSurfaces,
                                         std::vector<std::string>* outMissingKeys,
                                         std::vector<u32>* outOutOfRange) const {
    outCells.clear();
    const std::vector<std::string> keys = patchCellKeysForEntity(id);
    std::unordered_map<std::string, u32> keyToIdx;
    keyToIdx.reserve(keys.size());
    for (u32 i = 0; i < static_cast<u32>(keys.size()); ++i) {
        if (!keys[i].empty()) keyToIdx.emplace(keys[i], i);
    }

    std::unordered_set<u32> resolved;
    auto resolveKeyList = [&](const std::vector<std::string>& reqKeys, const std::vector<u32>& reqCells) {
        if (!reqKeys.empty() && !keys.empty()) {
            for (const auto& rk : reqKeys) {
                auto it = keyToIdx.find(rk);
                if (it != keyToIdx.end()) {
                    resolved.insert(it->second);
                } else {
                    // Fallback: strip optional "<32-hex>|" source prefix per edge token
                    std::string stripped;
                    size_t pos = 0;
                    while (pos <= rk.size()) {
                        size_t comma = rk.find(',', pos);
                        std::string_view tok = (comma == std::string::npos) ? std::string_view(rk).substr(pos)
                                                                            : std::string_view(rk).substr(pos, comma - pos);
                        if (size_t bar = tok.find('|'); bar != std::string_view::npos) tok = tok.substr(bar + 1u);
                        if (!stripped.empty()) stripped.push_back(',');
                        stripped.append(tok);
                        if (comma == std::string::npos) break;
                        pos = comma + 1u;
                    }
                    if (auto it2 = keyToIdx.find(stripped); it2 != keyToIdx.end()) {
                        resolved.insert(it2->second);
                    } else if (outMissingKeys) {
                        outMissingKeys->push_back(rk);
                    }
                }
            }
        } else if (!reqCells.empty()) {
            for (u32 ci : reqCells) {
                if (keys.empty() || ci < static_cast<u32>(keys.size())) {
                    resolved.insert(ci);
                } else if (outOutOfRange) {
                    outOutOfRange->push_back(ci);
                }
            }
        }
    };

    std::vector<std::string> surfNames;
    if (!tag.surfaceName.empty()) surfNames.push_back(tag.surfaceName);
    for (const auto& sn : tag.surfaceNames) {
        if (!sn.empty() && std::find(surfNames.begin(), surfNames.end(), sn) == surfNames.end()) surfNames.push_back(sn);
    }
    if (!surfNames.empty()) {
        const auto* nsList = namedSurfaces(id);
        for (const auto& sn : surfNames) {
            const NamedSurfaceDef* found = nullptr;
            if (nsList) {
                for (const auto& def : *nsList) {
                    if (def.name == sn) { found = &def; break; }
                }
            }
            if (!found) {
                if (outMissingSurfaces) outMissingSurfaces->push_back(sn);
            } else {
                resolveKeyList(found->cellKeys, found->cellIndices);
            }
        }
    }
    if (!tag.cellKeys.empty() || !tag.cellIndices.empty()) {
        resolveKeyList(tag.cellKeys, tag.cellIndices);
    }

    outCells.assign(resolved.begin(), resolved.end());
    std::sort(outCells.begin(), outCells.end());
}

std::vector<MaterialDiagnosticWarning> SceneStore::validateMaterials(const std::vector<CanonicalMesh>* meshes,
                                                                     EntityId filterEntity) const {
    std::vector<MaterialDiagnosticWarning> warnings;
    const u32 n = count();
    for (u32 i = 0; i < n; ++i) {
        const EntityId eid = entityIds_[i];
        if (filterEntity.isValid() && eid != filterEntity) continue;
        const std::string eHash = guids_[i].toHex();
        const std::string& eName = names_[i];
        const u32 mi = meshIndices_[i];
        const CanonicalMesh* cm = (meshes && mi < meshes->size()) ? &(*meshes)[mi] : nullptr;
        const size_t triCount = cm ? (cm->indices.size() / 3u) : 0u;
        const std::vector<std::string> cellKeys = patchCellKeysForEntity(eid);

        // 1. Validate named surfaces defined on this entity
        if (const auto* nsList = namedSurfaces(eid)) {
            std::unordered_set<std::string> keySet(cellKeys.begin(), cellKeys.end());
            auto stripKeyPrefix = [](const std::string& rk) -> std::string {
                std::string stripped;
                size_t pos = 0;
                while (pos <= rk.size()) {
                    size_t comma = rk.find(',', pos);
                    std::string_view tok = (comma == std::string::npos) ? std::string_view(rk).substr(pos)
                                                                        : std::string_view(rk).substr(pos, comma - pos);
                    if (size_t bar = tok.find('|'); bar != std::string_view::npos) tok = tok.substr(bar + 1u);
                    if (!stripped.empty()) stripped.push_back(',');
                    stripped.append(tok);
                    if (comma == std::string::npos) break;
                    pos = comma + 1u;
                }
                return stripped;
            };
            for (const auto& def : *nsList) {
                std::vector<std::string> missingK;
                std::vector<u32> badIdx;
                if (!def.cellKeys.empty() && !cellKeys.empty()) {
                    for (const auto& k : def.cellKeys) {
                        if (!keySet.contains(k) && !keySet.contains(stripKeyPrefix(k))) missingK.push_back(k);
                    }
                } else if (!cellKeys.empty()) {
                    for (u32 ci : def.cellIndices) {
                        if (ci >= static_cast<u32>(cellKeys.size())) badIdx.push_back(ci);
                    }
                }
                if (!missingK.empty() || !badIdx.empty()) {
                    MaterialDiagnosticWarning w{};
                    w.entityHash = eHash;
                    w.entityName = eName;
                    w.kind = !missingK.empty() ? "missing-cell-key" : "out-of-range-cell";
                    w.surface = def.name;
                    w.missingKeys = std::move(missingK);
                    w.outOfRangeCells = std::move(badIdx);
                    w.message = "Named surface '" + def.name + "' has unresolved patch cells";
                    warnings.push_back(std::move(w));
                }
            }
        }

        // 2. Validate material tags on this entity
        if (const auto* tags = materialTags(eid)) {
            for (const auto& tag : *tags) {
                const std::string tUid = tag.tagUid.isValid() ? tag.tagUid.toHex() : "";
                if (tag.materialId >= materials_.size()) {
                    MaterialDiagnosticWarning w{};
                    w.entityHash = eHash; w.entityName = eName; w.tagUid = tUid;
                    w.kind = "missing-material";
                    w.message = "Material tag references missing material slot";
                    warnings.push_back(std::move(w));
                    continue;
                }
                const bool hasPersistentCellRef = !tag.surfaceName.empty() || !tag.surfaceNames.empty() ||
                                                  !tag.cellKeys.empty() || !tag.cellIndices.empty();
                if (hasPersistentCellRef) {
                    std::vector<u32> resolvedCells;
                    std::vector<std::string> missSurf, missKeys;
                    std::vector<u32> badCells;
                    resolveMaterialTagCells(eid, tag, resolvedCells, &missSurf, &missKeys, &badCells);
                    for (const auto& ms : missSurf) {
                        MaterialDiagnosticWarning w{};
                        w.entityHash = eHash; w.entityName = eName; w.tagUid = tUid; w.surface = ms;
                        w.kind = "missing-surface";
                        w.message = "Material tag references undefined named surface '" + ms + "'";
                        warnings.push_back(std::move(w));
                    }
                    if (!missKeys.empty()) {
                        MaterialDiagnosticWarning w{};
                        w.entityHash = eHash; w.entityName = eName; w.tagUid = tUid; w.surface = tag.surfaceName;
                        w.kind = "missing-cell-key";
                        w.missingKeys = std::move(missKeys);
                        w.message = "Material tag references patch cell keys missing after rebuild";
                        warnings.push_back(std::move(w));
                    }
                    if (!badCells.empty()) {
                        MaterialDiagnosticWarning w{};
                        w.entityHash = eHash; w.entityName = eName; w.tagUid = tUid; w.surface = tag.surfaceName;
                        w.kind = "out-of-range-cell";
                        w.outOfRangeCells = std::move(badCells);
                        w.message = "Material tag references patch cell indices out of range";
                        warnings.push_back(std::move(w));
                    }
                } else if (!tag.faceIndices.empty() && cm != nullptr) {
                    const u32 expectedBytes = static_cast<u32>((triCount + 7u) / 8u);
                    bool anyOob = false;
                    for (u32 fi : tag.faceIndices) if (fi >= triCount) { anyOob = true; break; }
                    if (anyOob || (tag.authoredFaceMaskBytes != 0u && tag.authoredFaceMaskBytes != expectedBytes)) {
                        MaterialDiagnosticWarning w{};
                        w.entityHash = eHash; w.entityName = eName; w.tagUid = tUid;
                        w.kind = "stale-face-mask";
                        w.message = "Triangle material mask size (" + std::to_string(tag.authoredFaceMaskBytes) +
                                    " B) does not match current mesh (" + std::to_string(expectedBytes) + " B / " +
                                    std::to_string(triCount) + " tris)";
                        warnings.push_back(std::move(w));
                    }
                }
            }
        }
    }
    return warnings;
}

void SceneStore::applyMaterialTagsToMesh(EntityId id, CanonicalMesh& mesh) const {
    auto it = materialTags_.find(id.raw);
    if (it == materialTags_.end() || it->second.empty()) return;
    const size_t triCount = mesh.indices.size() / 3u;
    if (triCount == 0) return;

    bool anyMasked = false;
    for (const auto& t : it->second) {
        if (t.materialId != kInvalidU32 && t.materialId < materials_.size() && !isUnmaskedMaterialTag(t)) {
            anyMasked = true;
            break;
        }
    }
    if (!anyMasked) return;

    if (mesh.triMaterialIds.size() != triCount) mesh.triMaterialIds.assign(triCount, 0u);
    auto findOrAddSlot = [&](u32 matId) -> u16 {
        for (size_t i = 0; i < mesh.materialPalette.size(); ++i) {
            if (mesh.materialPalette[i] == matId) return static_cast<u16>(i + 1u);
        }
        mesh.materialPalette.push_back(matId);
        return static_cast<u16>(mesh.materialPalette.size());
    };

    const bool hasCells = (mesh.triCellIds.size() == triCount);
    for (const auto& tag : it->second) {
        if (tag.materialId == kInvalidU32 || tag.materialId >= materials_.size()) continue;
        if (isUnmaskedMaterialTag(tag)) continue;
        const u16 slot1 = findOrAddSlot(tag.materialId);
        const bool hasPersistentCells = !tag.surfaceName.empty() || !tag.surfaceNames.empty() ||
                                        !tag.cellKeys.empty() || !tag.cellIndices.empty();
        if (hasCells && hasPersistentCells) {
            std::vector<u32> resolved;
            resolveMaterialTagCells(id, tag, resolved);
            std::unordered_set<u32> cellSet(resolved.begin(), resolved.end());
            for (size_t ti = 0; ti < triCount; ++ti) {
                if (cellSet.contains(mesh.triCellIds[ti])) mesh.triMaterialIds[ti] = slot1;
            }
        } else {
            for (u32 fi : tag.faceIndices) {
                if (fi < triCount) mesh.triMaterialIds[fi] = slot1;
            }
        }
    }
}
u32 SceneStore::effectiveMaterialId(EntityId id) const {
    if (!isAlive(id)) return kInvalidU32;
    u32 slot = handles_.toDense(id);
    u32 guard = 0;
    while (slot != kInvalidU32 && slot < materialIds_.size() && guard++ < count()) {
        if (materialIds_[slot] != kInvalidU32 && materialIds_[slot] < materials_.size()) {
            return materialIds_[slot];
        }
        slot = parentSlots_[slot];
    }
    return kInvalidU32;
}

void SceneStore::setInstanceParams(EntityId id, const InstanceParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const InstanceParams before = instanceParams_.contains(id.raw) ? instanceParams_[id.raw] : InstanceParams{};
    kinds_[slot] = EntityKind::Instance;
    instanceParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++structureRevision_; ++cadStructureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<InstanceParams>(guids_[slot], EntityMetaField::InstanceParams, before, p);
        HistoryEntry h{"Edit Instance", {std::move(op)}};
        commitHistory(std::move(h));
    }
}

void SceneStore::setSymmetryParams(EntityId id, const SymmetryParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const SymmetryParams before = symmetryParams_.contains(id.raw) ? symmetryParams_[id.raw] : SymmetryParams{};
    kinds_[slot] = EntityKind::Symmetry;
    symmetryParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++structureRevision_; ++cadStructureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<SymmetryParams>(guids_[slot], EntityMetaField::SymmetryParams, before, p);
        HistoryEntry h{"Edit Symmetry", {std::move(op)}};
        commitHistory(std::move(h));
    }
}

void SceneStore::setClonerParams(EntityId id, const ClonerParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const ClonerParams before = clonerParams_.contains(id.raw) ? clonerParams_[id.raw] : ClonerParams{};
    kinds_[slot] = EntityKind::Cloner;
    clonerParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++structureRevision_; ++cadStructureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<ClonerParams>(guids_[slot], EntityMetaField::ClonerParams, before, p);
        HistoryEntry h{"Edit Cloner", {std::move(op)}};
        commitHistory(std::move(h));
    }
}

void SceneStore::setLightParams(EntityId id, const LightParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const LightParams before = lightParams_.contains(id.raw) ? lightParams_[id.raw] : LightParams{};
    kinds_[slot] = EntityKind::Light;
    lightParams_[id.raw] = p;
    ++lightRevision_;
    ++structureRevision_; ++cadStructureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<LightParams>(guids_[slot], EntityMetaField::LightParams, before, p);
        HistoryEntry h{"Edit Light", {std::move(op)}};
        commitHistory(std::move(h));
    }
}

void SceneStore::restoreSplineDataNoUndo(EntityId id,
                                         const SplineNodeData& d,
                                         EntityKind restoreKind,
                                         const std::optional<parametric::ParamSplineDesc>& restoreParamDesc) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    splineData_[id.raw] = d;
    localSpheres_[slot] = spline_edit::computeCageSphere(d.cage);
    if (restoreKind == EntityKind::ParamSpline && restoreParamDesc.has_value()) {
        kinds_[slot] = EntityKind::ParamSpline;
        paramSplineDescs_[id.raw] = *restoreParamDesc;
    } else if (restoreKind == EntityKind::SplinePatch) {
        kinds_[slot] = EntityKind::SplinePatch;
    } else {
        paramSplineDescs_.erase(id.raw);
        kinds_[slot] = EntityKind::Spline;
    }
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_; ++cadStructureRevision_;
}

void SceneStore::setSplineData(EntityId id, SplineNodeData data, bool recordUndo,
                               std::optional<HistoryCustomOp> selection) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const EntityKind beforeKind = kinds_[slot];
    std::optional<parametric::ParamSplineDesc> beforeParamDesc;
    if (beforeKind == EntityKind::ParamSpline) {
        if (auto pit = paramSplineDescs_.find(id.raw); pit != paramSplineDescs_.end()) {
            beforeParamDesc = pit->second;
        }
        paramSplineDescs_.erase(id.raw);
    }
    if (kinds_[slot] != EntityKind::SplinePatch) kinds_[slot] = EntityKind::Spline;
    // The previous authored cage moves directly to the inverse, or dies here on replay.
    SplineNodeData& d = splineData_[id.raw];
    std::swap(d, data);
    localSpheres_[slot] = spline_edit::computeCageSphere(d.cage);
    // Keep MorphTag synchronized with spline edits: adapt reference in Modelling mode, suspend auto-eval in Edit mode!
    bool adaptedMorph = false;
    Guid128 morphOwnerGuid{};
    MorphTag beforeMorph{}, afterMorph{};
    if (!historyReplay_) {
        const EntityId mOwner = resolveMorphOwner(id);
        if (mOwner.isValid()) {
            if (MorphTag* mt = morphTag(mOwner); mt && mt->isSplineDomain) {
                if (mt->mode == MorphMode::Modelling) {
                    beforeMorph = *mt;
                    mt->adaptSplineReference(d.cage);
                    afterMorph = *mt;
                    morphOwnerGuid = guids_[handles_.toDense(mOwner)];
                    adaptedMorph = true;
                } else if (mt->mode == MorphMode::Edit) {
                    mt->editSession.suspendAutoEval = true;
                }
            }
        }
    }
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_; ++cadStructureRevision_;
    if (recordUndo) {
        const Guid128 ownerGuid = guids_[slot];
        HistoryEntry h{selection ? "Spline Line Cut" : "Edit Spline", {}};
        // Place ParamSpline kind/desc restoration BEFORE SplineData so Undo replays SplineData first,
        // then restores EntityKind::ParamSpline + ParamSplineDesc; Redo removes ParamSplineDesc first,
        // then replays SplineData as EntityKind::Spline (C44-01).
        if (beforeKind == EntityKind::ParamSpline) {
            HistoryCustomOp kop{};
            kop.approxBytes = sizeof(parametric::ParamSplineDesc) + 128u;
            kop.sceneUndoFn = [ownerGuid, beforeParamDesc](SceneStore& self) {
                const EntityId eid = self.findByGuid(ownerGuid);
                if (!eid.isValid() || !self.isAlive(eid)) return;
                const u32 sl = self.handles_.toDense(eid);
                if (sl == kInvalidU32) return;
                self.kinds_[sl] = EntityKind::ParamSpline;
                if (beforeParamDesc) self.paramSplineDescs_[eid.raw] = *beforeParamDesc;
                ++self.cadGeneratorRevision_;
                ++self.structureRevision_;
                self.fullGpuUploadPending_ = true;
            };
            kop.sceneRedoFn = [ownerGuid](SceneStore& self) {
                const EntityId eid = self.findByGuid(ownerGuid);
                if (!eid.isValid() || !self.isAlive(eid)) return;
                const u32 sl = self.handles_.toDense(eid);
                if (sl == kInvalidU32) return;
                self.paramSplineDescs_.erase(eid.raw);
                self.kinds_[sl] = EntityKind::Spline;
                ++self.cadGeneratorRevision_;
                ++self.structureRevision_;
                self.fullGpuUploadPending_ = true;
            };
            h.ops.push_back(std::move(kop));
        }
        h.ops.push_back(HistoryEntityMetaOp::make<SplineNodeData>(ownerGuid, EntityMetaField::SplineData, std::move(data), d));
        if (adaptedMorph && morphOwnerGuid.isValid()) {
            HistoryCustomOp mop{};
            mop.approxBytes = sizeof(MorphTag) * 2u + morphHeapBytes(beforeMorph) + morphHeapBytes(afterMorph) + 128u;
            mop.sceneUndoFn = [morphOwnerGuid, bm = std::move(beforeMorph)](SceneStore& self) {
                const EntityId eid = self.findByGuid(morphOwnerGuid);
                if (eid.isValid() && self.isAlive(eid)) {
                    self.ensureMorphTag(eid) = bm;
                    self.markCadDirty();
                }
            };
            mop.sceneRedoFn = [morphOwnerGuid, am = std::move(afterMorph)](SceneStore& self) {
                const EntityId eid = self.findByGuid(morphOwnerGuid);
                if (eid.isValid() && self.isAlive(eid)) {
                    self.ensureMorphTag(eid) = am;
                    self.markCadDirty();
                }
            };
            h.ops.push_back(std::move(mop));
        }
        if (selection && selection->sceneUndoFn) h.ops.push_back(std::move(*selection));
        commitHistory(std::move(h));
    }
}

void SceneStore::setExtrudeParams(EntityId id, const cad::ExtrudeParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const cad::ExtrudeParams before = extrudeParams_.contains(id.raw) ? extrudeParams_[id.raw] : cad::ExtrudeParams{};
    kinds_[slot] = EntityKind::Extrude;
    extrudeParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_; ++cadStructureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<cad::ExtrudeParams>(guids_[slot], EntityMetaField::ExtrudeParams, before, p);
        HistoryEntry h{"Edit Extrude", {std::move(op)}};
        commitHistory(std::move(h));
    }
}

void SceneStore::setLatheParams(EntityId id, const cad::LatheParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const cad::LatheParams before = latheParams_.contains(id.raw) ? latheParams_[id.raw] : cad::LatheParams{};
    kinds_[slot] = EntityKind::Lathe;
    latheParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_; ++cadStructureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<cad::LatheParams>(guids_[slot], EntityMetaField::LatheParams, before, p);
        HistoryEntry h{"Edit Lathe", {std::move(op)}};
        commitHistory(std::move(h));
    }
}

void SceneStore::setSweepParams(EntityId id, const cad::SweepParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const cad::SweepParams before = sweepParams_.contains(id.raw) ? sweepParams_[id.raw] : cad::SweepParams{};
    kinds_[slot] = EntityKind::Sweep;
    sweepParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_; ++cadStructureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<cad::SweepParams>(guids_[slot], EntityMetaField::SweepParams, before, p);
        HistoryEntry h{"Edit Sweep", {std::move(op)}};
        commitHistory(std::move(h));
    }
}

void SceneStore::setBooleanParams(EntityId id, const BooleanParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const BooleanParams before = booleanParams_.contains(id.raw) ? booleanParams_[id.raw] : BooleanParams{};
    kinds_[slot] = EntityKind::Boolean;
    booleanParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_; ++cadStructureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<BooleanParams>(guids_[slot], EntityMetaField::BooleanParams, before, p);
        HistoryEntry h{"Edit Boolean", {std::move(op)}};
        commitHistory(std::move(h));
    }
}

void SceneStore::setCameraParams(EntityId id, const CameraParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const CameraParams before = cameraParams_.contains(id.raw) ? cameraParams_[id.raw] : CameraParams{};
    kinds_[slot] = EntityKind::Camera;
    cameraParams_[id.raw] = p;
    ++structureRevision_; ++cadStructureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<CameraParams>(guids_[slot], EntityMetaField::CameraParams, before, p);
        commitHistory(HistoryEntry{"Edit Camera", {std::move(op)}});
    } else {
        refreshHistoryTextureBytes();
        if (!historyReplay_) enforceHistoryBudget();
    }
}

void SceneStore::setSplinePatchParams(EntityId id, const SplinePatchParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const SplinePatchParams before = splinePatchParams_.contains(id.raw) ? splinePatchParams_[id.raw] : SplinePatchParams{};
    kinds_[slot] = EntityKind::SplinePatch;
    splinePatchParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_; ++cadStructureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<SplinePatchParams>(guids_[slot], EntityMetaField::SplinePatchParams, before, p);
        commitHistory(HistoryEntry{"Edit SplinePatch", {std::move(op)}});
    }
}

void SceneStore::installTargetParams(EntityId id, const TargetParams& value) {
    kinds_[handles_.toDense(id)] = EntityKind::Target;
    targetParams_[id.raw] = value;
    allTransformsDirty_ = true;
    fullGpuUploadPending_ = true;
    ++transformRevision_;
    ++structureRevision_; ++cadStructureRevision_;
}

void SceneStore::setTargetParams(EntityId id, const TargetParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    if (p.targetGuid.isValid() && !validTargetGraph(id, parentOf(id), p.targetGuid)) return;
    const TargetParams before = targetParams_.contains(id.raw) ? targetParams_[id.raw] : TargetParams{};
    if (kinds_[slot] == EntityKind::Target && before.targetGuid == p.targetGuid) return;
    installTargetParams(id, p);
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<TargetParams>(guids_[slot], EntityMetaField::TargetParams, before, p);
        commitHistory(HistoryEntry{"Edit Target", {std::move(op)}});
    }
}

void SceneStore::setUniteParams(EntityId id, const cad::UniteParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const auto current = uniteParams_.find(id.raw);
    if (kinds_[slot] == EntityKind::Unite && current != uniteParams_.end() && current->second == p) return;
    const cad::UniteParams before = current != uniteParams_.end() ? current->second : cad::UniteParams{};
    kinds_[slot] = EntityKind::Unite;
    uniteParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_; ++cadStructureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<cad::UniteParams>(guids_[slot], EntityMetaField::UniteParams, before, p);
        commitHistory(HistoryEntry{"Edit Unite", {std::move(op)}});
    }
}

void SceneStore::setParamSolidDesc(EntityId id, const parametric::ParamSolidDesc& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const parametric::ParamSolidDesc before = paramSolidDescs_.contains(id.raw) ? paramSolidDescs_[id.raw] : parametric::ParamSolidDesc{};
    kinds_[slot] = EntityKind::ParamSolid;
    paramSolidDescs_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_; ++cadStructureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<parametric::ParamSolidDesc>(guids_[slot], EntityMetaField::ParamSolidDesc, before, p);
        commitHistory(HistoryEntry{"Edit Parametric Solid", {std::move(op)}});
    }
}

void SceneStore::setParamSplineDesc(EntityId id, const parametric::ParamSplineDesc& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const parametric::ParamSplineDesc before = paramSplineDescs_.contains(id.raw) ? paramSplineDescs_[id.raw] : parametric::ParamSplineDesc{};
    kinds_[slot] = EntityKind::ParamSpline;
    paramSplineDescs_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_; ++cadStructureRevision_;
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<parametric::ParamSplineDesc>(guids_[slot], EntityMetaField::ParamSplineDesc, before, p);
        commitHistory(HistoryEntry{"Edit Parametric Spline", {std::move(op)}});
    }
}

void SceneStore::setPlantParams(EntityId id, const plants::PlantParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const plants::PlantParams before = plantParams_.contains(id.raw) ? plantParams_[id.raw] : plants::PlantParams{};
    kinds_[slot] = EntityKind::Plant;
    plants::PlantParams next = p;
    const bool presetChanged = (before.preset != next.preset);
    std::optional<std::vector<MaterialFaceTag>> beforeTags;
    std::optional<PlantMaterialBinding> beforeBinding;
    if (presetChanged) {
        if (auto tIt = materialTags_.find(id.raw); tIt != materialTags_.end()) beforeTags = tIt->second;
        else beforeTags = std::vector<MaterialFaceTag>{};
        if (auto bIt = plantMatBindings_.find(id.raw); bIt != plantMatBindings_.end()) beforeBinding = bIt->second;
        // Switching plant species drops stale species-bound library slots & face tags so
        // duplicated trees never overwrite or inherit the original tree's materials.
        next.librarySlots.clear();
        if (auto bIt = plantMatBindings_.find(id.raw); bIt != plantMatBindings_.end()) {
            if (auto tIt = materialTags_.find(id.raw); tIt != materialTags_.end()) {
                std::erase_if(tIt->second, [&](const MaterialFaceTag& tg) {
                    return tg.materialId == bIt->second.barkMatId || tg.materialId == bIt->second.foliageMatId;
                });
                if (tIt->second.empty()) materialTags_.erase(tIt);
            }
        }
    }
    plantParams_[id.raw] = next;
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_; ++cadStructureRevision_;
    if (presetChanged) ++materialRevision_;
    if (recordUndo) {
        if (presetChanged) {
            std::vector<MaterialFaceTag> afterTags;
            if (auto tIt = materialTags_.find(id.raw); tIt != materialTags_.end()) afterTags = tIt->second;
            const Guid128 g = guids_[slot];
            HistoryCustomOp cop{};
            cop.sceneUndoFn = [g, before, beforeTags, beforeBinding](SceneStore& self) {
                const EntityId eid = self.findByGuid(g);
                if (!eid.isValid()) return;
                self.plantParams_[eid.raw] = before;
                if (beforeTags && !beforeTags->empty()) self.materialTags_[eid.raw] = *beforeTags;
                else self.materialTags_.erase(eid.raw);
                if (beforeBinding) self.plantMatBindings_[eid.raw] = *beforeBinding;
                else self.plantMatBindings_.erase(eid.raw);
                self.fullGpuUploadPending_ = true;
                ++self.cadGeneratorRevision_;
                ++self.structureRevision_;
                ++self.materialRevision_;
            };
            cop.sceneRedoFn = [g, next, afterTags, beforeBinding](SceneStore& self) {
                const EntityId eid = self.findByGuid(g);
                if (!eid.isValid()) return;
                self.plantParams_[eid.raw] = next;
                if (!afterTags.empty()) self.materialTags_[eid.raw] = afterTags;
                else self.materialTags_.erase(eid.raw);
                if (beforeBinding) self.plantMatBindings_[eid.raw] = *beforeBinding;
                else self.plantMatBindings_.erase(eid.raw);
                self.fullGpuUploadPending_ = true;
                ++self.cadGeneratorRevision_;
                ++self.structureRevision_;
                ++self.materialRevision_;
            };
            cop.approxBytes = sizeof(plants::PlantParams) * 2u + plantHeapBytes(before) + plantHeapBytes(next) +
                              ((beforeTags ? beforeTags->size() : 0u) + afterTags.size()) * sizeof(MaterialFaceTag) + 128u;
            commitHistory(HistoryEntry{"Edit Plant", {std::move(cop)}});
        } else {
            auto op = HistoryEntityMetaOp::make<plants::PlantParams>(guids_[slot], EntityMetaField::PlantParams, before, next);
            commitHistory(HistoryEntry{"Edit Plant", {std::move(op)}});
        }
    }
}

void SceneStore::setStockAssetParams(EntityId id, const StockAssetParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const StockAssetParams before = stockAssetParams_.contains(id.raw) ? stockAssetParams_[id.raw] : StockAssetParams{};
    kinds_[slot] = EntityKind::StockAsset;
    stockAssetParams_[id.raw] = p;
    ++structureRevision_; ++cadStructureRevision_;
    if (recordUndo) {
        const Guid128 g = guids_[slot];
        HistoryCustomOp cop{};
        cop.sceneUndoFn = [g, before](SceneStore& self) {
            EntityId eid = self.findByGuid(g);
            if (eid.isValid()) self.setStockAssetParams(eid, before, false);
        };
        cop.sceneRedoFn = [g, p](SceneStore& self) {
            EntityId eid = self.findByGuid(g);
            if (eid.isValid()) self.setStockAssetParams(eid, p, false);
        };
        cop.approxBytes = sizeof(StockAssetParams) * 2u + stockAssetHeapBytes(before) + stockAssetHeapBytes(p) + 64u;
        commitHistory(HistoryEntry{"Edit Stock Asset", {std::move(cop)}});
    }
}

bool SceneStore::applyStockCarColorPreset(EntityId id, const std::string& presetName, bool recordUndo) {
    if (!isAlive(id)) return false;
    const auto presets = parametric::carPaintPresets();
    const parametric::CarPaintPreset* found = nullptr;
    for (const auto& pr : presets) {
        if (presetName == pr.name) { found = &pr; break; }
    }
    if (!found) return false;

    // Locate BOTH body Paint and Seams materials across single-node materialTags, librarySlots,
    // mesh materialPalette, and legacy child-hierarchy subtrees (matching index.html rememberCarFinish).
    u32 paintMatId    = kInvalidU32;
    u32 seamsMatId    = kInvalidU32;
    u32 fallbackMatId = kInvalidU32;
    auto considerMat = [&](u32 mid) {
        if (mid == kInvalidU32 || mid >= materials_.size()) return;
        std::string lower = materials_[mid].name;
        for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (lower == "seams") {
            if (seamsMatId == kInvalidU32) seamsMatId = mid;
            return;
        }
        if (lower.find("paint") != std::string::npos || lower.find("body") != std::string::npos ||
            lower.find("lacquer") != std::string::npos || lower.find("coat") != std::string::npos) {
            if (paintMatId == kInvalidU32) paintMatId = mid;
            return;
        }
        if (fallbackMatId == kInvalidU32 && materials_[mid].opac < 10.0 && mid > 0) {
            fallbackMatId = mid;
        }
    };

    if (const auto* tags = materialTags(id)) {
        for (const auto& tag : *tags) considerMat(tag.materialId);
    }
    StockAssetParams sp = stockAssetParams_.contains(id.raw) ? stockAssetParams_[id.raw] : StockAssetParams{};
    for (const auto& sl : sp.librarySlots) {
        if (auto mug = Guid128::fromHex(sl.materialUid)) {
            if (auto it = materialGuidMap_.find(*mug); it != materialGuidMap_.end()) {
                considerMat(it->second);
            }
        }
    }
    const u32 slot = handles_.toDense(id);
    if (canonicalMeshesMut_ && meshIndices_[slot] < canonicalMeshesMut_->size()) {
        for (u32 mid : (*canonicalMeshesMut_)[meshIndices_[slot]].materialPalette) considerMat(mid);
    }
    for (EntityId eid : subtreeOf(id)) {
        considerMat(effectiveMaterialId(eid));
        if (const auto* subTags = materialTags(eid)) {
            for (const auto& tag : *subTags) considerMat(tag.materialId);
        }
    }
    if (paintMatId == kInvalidU32) paintMatId = fallbackMatId;

    const StockAssetParams beforeSp = sp;
    if (!sp.hasAuthoredCarPaint && paintMatId != kInvalidU32 && paintMatId < materials_.size()) {
        if (sp.preset.empty() || sp.preset == "blue") {
            sp.authoredPaintHsl = {
                static_cast<f32>(materials_[paintMatId].h),
                static_cast<f32>(materials_[paintMatId].s),
                static_cast<f32>(materials_[paintMatId].l),
            };
        }
        sp.hasAuthoredCarPaint = true;
    }
    if (!sp.hasAuthoredCarSeams && seamsMatId != kInvalidU32 && seamsMatId < materials_.size()) {
        if (sp.preset.empty() || sp.preset == "blue") {
            sp.authoredSeamsHsl = {
                static_cast<f32>(materials_[seamsMatId].h),
                static_cast<f32>(materials_[seamsMatId].s),
                static_cast<f32>(materials_[seamsMatId].l),
            };
        }
        sp.hasAuthoredCarSeams = true;
    }
    sp.kind   = "car";
    sp.preset = presetName;
    stockAssetParams_[id.raw] = sp;

    struct MatChange {
        Guid128        uid{};
        u32            fallbackIdx = kInvalidU32;
        MaterialRecord before{};
        MaterialRecord after{};
    };
    const std::vector<EntityId> subIds = subtreeOf(id);
    std::unordered_set<u32> subRaws;
    subRaws.reserve(subIds.size() + 1u);
    subRaws.insert(id.raw);
    for (EntityId eid : subIds) subRaws.insert(eid.raw);

    auto isMaterialSharedOutsideSubtree = [&](u32 mid) -> bool {
        if (mid == kInvalidU32 || mid >= materials_.size()) return false;
        if (isDefaultMaterial(mid)) return true;
        const Guid128 mUid = materials_[mid].uid;
        for (u32 j = 0u; j < count(); ++j) {
            const EntityId ej = entityIds_[j];
            if (subRaws.contains(ej.raw)) continue;
            if (materialIds_[j] == mid) return true;
            if (auto tIt = materialTags_.find(ej.raw); tIt != materialTags_.end()) {
                for (const auto& tg : tIt->second) {
                    if (tg.materialId == mid) return true;
                }
            }
            if (canonicalMeshesMut_ && meshIndices_[j] < canonicalMeshesMut_->size()) {
                for (u32 pm : (*canonicalMeshesMut_)[meshIndices_[j]].materialPalette) {
                    if (pm == mid) return true;
                }
            }
            if (mUid.isValid()) {
                if (auto sIt = stockAssetParams_.find(ej.raw); sIt != stockAssetParams_.end()) {
                    for (const auto& sl : sIt->second.librarySlots) {
                        if (auto sg = Guid128::fromHex(sl.materialUid); sg && *sg == mUid) return true;
                    }
                }
                if (auto pIt = plantParams_.find(ej.raw); pIt != plantParams_.end()) {
                    for (const auto& sl : pIt->second.librarySlots) {
                        if (auto sg = Guid128::fromHex(sl.materialUid); sg && *sg == mUid) return true;
                    }
                }
            }
            if (auto pbIt = plantMatBindings_.find(ej.raw); pbIt != plantMatBindings_.end()) {
                if (pbIt->second.barkMatId == mid || pbIt->second.foliageMatId == mid) return true;
            }
        }
        return false;
    };

    struct AddedMatSnap {
        u32            matIdx = kInvalidU32;
        MaterialRecord rec{};
    };
    struct TagSnap {
        Guid128                      ownerGuid{};
        bool                         hadBefore = false;
        std::vector<MaterialFaceTag> before{};
        std::vector<MaterialFaceTag> after{};
    };
    struct EntMatSnap {
        Guid128 ownerGuid{};
        u32     beforeMat = kInvalidU32;
        u32     afterMat  = kInvalidU32;
    };
    struct MeshPaletteSnap {
        Guid128          ownerGuid{};
        u32              beforeMi = kInvalidU32;
        u32              afterMi  = kInvalidU32;
        std::vector<u32> beforePalette{};
        std::vector<u32> afterPalette{};
    };

    std::vector<AddedMatSnap>    addedMats;
    std::vector<TagSnap>         tagSnaps;
    std::vector<EntMatSnap>      entMatSnaps;
    std::vector<MeshPaletteSnap> meshSnaps;
    std::vector<MatChange>       changes;
    std::unordered_map<u32, u32> cowRemap; // old shared mid -> newly cloned mid

    auto prepareEditableMat = [&](u32 mid) -> u32 {
        if (mid == kInvalidU32 || mid >= materials_.size()) return kInvalidU32;
        if (auto it = cowRemap.find(mid); it != cowRemap.end()) return it->second;
        if (!isMaterialSharedOutsideSubtree(mid)) return mid;
        MaterialRecord copy = materials_[mid];
        copy.uid = allocateFreshGuid();
        const u32 newIdx = addMaterial(copy);
        cowRemap.emplace(mid, newIdx);
        addedMats.push_back({newIdx, copy});
        return newIdx;
    };

    const bool isBlue = (presetName == "blue");
    auto buildTargetMat = [&](u32 srcMid, bool isSeams) -> MaterialRecord {
        MaterialRecord next = materials_[srcMid];
        if (!isSeams) {
            if (isBlue && sp.hasAuthoredCarPaint) {
                next.h = sp.authoredPaintHsl[0];
                next.s = sp.authoredPaintHsl[1];
                next.l = sp.authoredPaintHsl[2];
            } else {
                next.h = found->h;
                next.s = found->s;
                next.l = found->l;
            }
        } else {
            if (isBlue && sp.hasAuthoredCarSeams) {
                next.h = sp.authoredSeamsHsl[0];
                next.s = sp.authoredSeamsHsl[1];
                next.l = sp.authoredSeamsHsl[2];
            } else {
                const f32 bodyL = std::max(sp.authoredPaintHsl[2], 1e-4f);
                const f32 shade = sp.authoredSeamsHsl[2] / bodyL;
                next.h = found->h;
                next.s = found->s;
                next.l = std::clamp(found->l * shade, 0.0f, 100.0f);
            }
        }
        return next;
    };

    auto isColorDiff = [](const MaterialRecord& a, const MaterialRecord& b) {
        return std::abs(a.h - b.h) > 1e-6 || std::abs(a.s - b.s) > 1e-6 || std::abs(a.l - b.l) > 1e-6;
    };
    if (paintMatId != kInvalidU32 && paintMatId < materials_.size()) {
        MaterialRecord target = buildTargetMat(paintMatId, false);
        if (isColorDiff(materials_[paintMatId], target)) {
            const u32 targetMid = prepareEditableMat(paintMatId);
            MatChange mc{};
            mc.fallbackIdx = targetMid;
            mc.before      = materials_[targetMid];
            mc.uid         = mc.before.uid;
            mc.after       = std::move(target);
            mc.after.uid   = mc.uid;
            changes.push_back(std::move(mc));
        }
    }
    if (seamsMatId != kInvalidU32 && seamsMatId < materials_.size() && seamsMatId != paintMatId) {
        MaterialRecord target = buildTargetMat(seamsMatId, true);
        if (isColorDiff(materials_[seamsMatId], target)) {
            const u32 targetMid = prepareEditableMat(seamsMatId);
            MatChange mc{};
            mc.fallbackIdx = targetMid;
            mc.before      = materials_[targetMid];
            mc.uid         = mc.before.uid;
            mc.after       = std::move(target);
            mc.after.uid   = mc.uid;
            changes.push_back(std::move(mc));
        }
    }

    // Rebind Car subtree bindings whenever a shared paint/seams material was COW-cloned.
    if (!cowRemap.empty()) {
        for (auto& sl : sp.librarySlots) {
            if (auto sg = Guid128::fromHex(sl.materialUid)) {
                for (const auto& [oldMid, newMid] : cowRemap) {
                    if (oldMid < materials_.size() && materials_[oldMid].uid == *sg) {
                        sl.materialUid = materials_[newMid].uid.toHex();
                        break;
                    }
                }
            }
        }
        stockAssetParams_[id.raw] = sp;

        for (u32 raw : subRaws) {
            const EntityId eid{raw};
            if (!isAlive(eid)) continue;
            const u32 esl = handles_.toDense(eid);
            const Guid128 eg = guids_[esl];
            if (auto tIt = materialTags_.find(raw); tIt != materialTags_.end()) {
                bool changedTags = false;
                std::vector<MaterialFaceTag> beforeT = tIt->second;
                for (auto& tg : tIt->second) {
                    if (auto rm = cowRemap.find(tg.materialId); rm != cowRemap.end()) {
                        tg.materialId = rm->second;
                        changedTags = true;
                    }
                }
                if (changedTags) {
                    tagSnaps.push_back({eg, true, std::move(beforeT), tIt->second});
                }
            }
            if (auto rm = cowRemap.find(materialIds_[esl]); rm != cowRemap.end()) {
                const u32 oldEm = materialIds_[esl];
                materialIds_[esl] = rm->second;
                entMatSnaps.push_back({eg, oldEm, rm->second});
            }
            if (canonicalMeshesMut_) {
                const u32 mi = meshIndices_[esl];
                if (mi < canonicalMeshesMut_->size()) {
                    const auto& pal = (*canonicalMeshesMut_)[mi].materialPalette;
                    bool hitsPal = false;
                    for (u32 pm : pal) {
                        if (cowRemap.contains(pm)) { hitsPal = true; break; }
                    }
                    if (hitsPal) {
                        const bool miShared = isMeshSlotShared(eid, mi, false);
                        u32 targetMi = mi;
                        if (miShared) {
                            targetMi = cloneMeshIndex(mi);
                            if (targetMi != kInvalidU32) assignMeshIndexSlot(esl, targetMi);
                            else targetMi = mi;
                        }
                        if (targetMi < canonicalMeshesMut_->size()) {
                            std::vector<u32> beforePal = (*canonicalMeshesMut_)[targetMi].materialPalette;
                            for (u32& pm : (*canonicalMeshesMut_)[targetMi].materialPalette) {
                                if (auto rm = cowRemap.find(pm); rm != cowRemap.end()) pm = rm->second;
                            }
                            meshSnaps.push_back({eg, mi, targetMi, std::move(beforePal),
                                                 (*canonicalMeshesMut_)[targetMi].materialPalette});
                        }
                    }
                }
            }
        }
    }

    if (!changes.empty()) {
        if (recordUndo) {
            const Guid128 g = guids_[slot];
            std::vector<MaterialRecord> leaseSrc;
            leaseSrc.reserve(changes.size());
            u64 approxBytes = sizeof(StockAssetParams) * 2u + stockAssetHeapBytes(beforeSp) + stockAssetHeapBytes(sp) + 64u;
            for (const auto& mc : changes) {
                materials_[mc.fallbackIdx] = mc.after;
                leaseSrc.push_back(mc.before);
                approxBytes += sizeof(MaterialRecord) * 2u + stringHeapBytes(mc.before.name) + stringHeapBytes(mc.after.name);
            }
            for (const auto& am : addedMats) approxBytes += sizeof(MaterialRecord) + stringHeapBytes(am.rec.name);
            for (const auto& ts : tagSnaps) approxBytes += (ts.before.size() + ts.after.size()) * sizeof(MaterialFaceTag);
            ++materialRevision_;
            fullGpuUploadPending_ = true;
            HistoryEntry he{};
            he.label = "Car Paint Preset";
            std::sort(addedMats.begin(), addedMats.end(),
                      [](const AddedMatSnap& a, const AddedMatSnap& b) { return a.matIdx < b.matIdx; });
            for (const auto& am : addedMats) {
                if (am.matIdx < materials_.size()) {
                    he.ops.push_back(HistoryMaterialOp{am.matIdx, true, {}, materials_[am.matIdx]});
                }
            }
            HistoryCustomOp cop{};
            cop.textureLeases = materialTextureLeases(leaseSrc);
            for (const auto& ms : meshSnaps) {
                cop.meshLeases.push_back(ms.beforeMi);
                if (ms.afterMi != ms.beforeMi) cop.meshLeases.push_back(ms.afterMi);
            }
            cop.sceneUndoFn = [g, beforeSp, changes, addedMats, tagSnaps, entMatSnaps, meshSnaps](SceneStore& self) {
                if (EntityId eid = self.findByGuid(g); eid.isValid()) self.stockAssetParams_[eid.raw] = beforeSp;
                for (const auto& ts : tagSnaps) {
                    if (EntityId eid = self.findByGuid(ts.ownerGuid); eid.isValid()) {
                        if (ts.hadBefore && !ts.before.empty()) self.materialTags_[eid.raw] = ts.before;
                        else self.materialTags_.erase(eid.raw);
                    }
                }
                for (const auto& em : entMatSnaps) {
                    if (EntityId eid = self.findByGuid(em.ownerGuid); eid.isValid()) {
                        self.materialIds_[self.handles_.toDense(eid)] = em.beforeMat;
                    }
                }
                for (const auto& ms : meshSnaps) {
                    if (EntityId eid = self.findByGuid(ms.ownerGuid); eid.isValid()) {
                        self.assignMeshIndexSlot(self.handles_.toDense(eid), ms.beforeMi);
                        if (self.canonicalMeshesMut_ && ms.beforeMi == ms.afterMi &&
                            ms.beforeMi < self.canonicalMeshesMut_->size()) {
                            (*self.canonicalMeshesMut_)[ms.beforeMi].materialPalette = ms.beforePalette;
                        }
                    }
                }
                for (const auto& mc : changes) {
                    const bool isNewlyAdded = std::any_of(addedMats.begin(), addedMats.end(),
                        [&](const AddedMatSnap& am) { return am.rec.uid == mc.uid; });
                    if (isNewlyAdded) continue;
                    u32 idx = kInvalidU32;
                    if (auto it = self.materialGuidMap_.find(mc.uid); it != self.materialGuidMap_.end()) idx = it->second;
                    else if (mc.fallbackIdx < self.materials_.size()) idx = mc.fallbackIdx;
                    if (idx < self.materials_.size()) self.materials_[idx] = mc.before;
                }
                ++self.materialRevision_;
                self.fullGpuUploadPending_ = true;
            };
            cop.sceneRedoFn = [g, sp, changes, tagSnaps, entMatSnaps, meshSnaps](SceneStore& self) {
                if (EntityId eid = self.findByGuid(g); eid.isValid()) self.stockAssetParams_[eid.raw] = sp;
                for (const auto& mc : changes) {
                    u32 idx = kInvalidU32;
                    if (auto it = self.materialGuidMap_.find(mc.uid); it != self.materialGuidMap_.end()) idx = it->second;
                    else if (mc.fallbackIdx < self.materials_.size()) idx = mc.fallbackIdx;
                    if (idx < self.materials_.size()) self.materials_[idx] = mc.after;
                }
                for (const auto& ts : tagSnaps) {
                    if (EntityId eid = self.findByGuid(ts.ownerGuid); eid.isValid()) {
                        if (!ts.after.empty()) self.materialTags_[eid.raw] = ts.after;
                        else self.materialTags_.erase(eid.raw);
                    }
                }
                for (const auto& em : entMatSnaps) {
                    if (EntityId eid = self.findByGuid(em.ownerGuid); eid.isValid()) {
                        self.materialIds_[self.handles_.toDense(eid)] = em.afterMat;
                    }
                }
                for (const auto& ms : meshSnaps) {
                    if (EntityId eid = self.findByGuid(ms.ownerGuid); eid.isValid()) {
                        self.assignMeshIndexSlot(self.handles_.toDense(eid), ms.afterMi);
                        if (self.canonicalMeshesMut_ && ms.afterMi < self.canonicalMeshesMut_->size()) {
                            (*self.canonicalMeshesMut_)[ms.afterMi].materialPalette = ms.afterPalette;
                        }
                    }
                }
                ++self.materialRevision_;
                self.fullGpuUploadPending_ = true;
            };
            cop.approxBytes = approxBytes;
            he.ops.push_back(std::move(cop));
            commitHistory(std::move(he));
        } else {
            for (const auto& mc : changes) updateMaterial(mc.fallbackIdx, mc.after);
        }
        return true;
    }
    if (recordUndo && beforeSp.preset != sp.preset) {
        const Guid128 g = guids_[slot];
        HistoryCustomOp cop{};
        cop.sceneUndoFn = [g, beforeSp](SceneStore& self) {
            if (EntityId eid = self.findByGuid(g); eid.isValid()) self.stockAssetParams_[eid.raw] = beforeSp;
            ++self.structureRevision_;
        };
        cop.sceneRedoFn = [g, sp](SceneStore& self) {
            if (EntityId eid = self.findByGuid(g); eid.isValid()) self.stockAssetParams_[eid.raw] = sp;
            ++self.structureRevision_;
        };
        cop.approxBytes = sizeof(StockAssetParams) * 2u + stockAssetHeapBytes(beforeSp) + stockAssetHeapBytes(sp) + 64u;
        commitHistory(HistoryEntry{"Car Paint Preset", {std::move(cop)}});
    }
    return true;
}

} // namespace frame
