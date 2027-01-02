#include "scene_store_internal.hpp"
#include "editor/component_selection.hpp"
#include "editor/mesh_ops_edit.hpp"
#include "geometry/patch_mask.hpp"

namespace frame {

using namespace store_detail;

// =============================================================================
// Undo-Aware Property Mutators & Generator Parameters
// =============================================================================

std::vector<u32> SceneStore::enabledCameraSlots() const {
    std::vector<u32> slots;
    for (const auto& [raw, camera] : cameraParams_) {
        const u32 slot = handles_.toDense(EntityId{raw});
        if (slot != kInvalidU32 && (flags_[slot] & kEntityEnabled)) slots.push_back(slot);
    }
    // Keep dense publication order even after a slot swap or a file with several active Cameras.
    if (slots.size() > 1) std::sort(slots.begin(), slots.end());
    return slots;
}

editor::property::PlanStatus SceneStore::propertyPlan(
        std::span<const PropertyUpdate> changes, editor::property::PropertyBatch& out) const {
    using namespace editor::property;
    std::vector<PropertyRequest> requests;
    requests.reserve(changes.size());
    bool activate = false;
    auto append = [&](u32 s, const PropertyUpdate& change) {
        const u32 before = (flags_[s] & kEntityVisible ? Visible : 0u) |
            (flags_[s] & kEntityEnabled ? Enabled : 0u) | (kinds_[s] == EntityKind::Camera ? Camera : 0u);
        const u32 mask = (change.name ? Name : 0u) | (change.visible ? Visible : 0u) | (change.enabled ? Enabled : 0u);
        const u32 after = (change.visible.value_or(false) ? Visible : 0u) | (change.enabled.value_or(false) ? Enabled : 0u);
        requests.push_back({guids_[s], before, mask, after, names_[s], change.name.value_or(names_[s])});
        activate |= (before & Camera) && (mask & Enabled) && (after & Enabled);
    };
    for (const auto& change : changes) {
        const auto s = handles_.toDense(change.id);
        if (s != kInvalidU32) append(s, change);
    }
    if (activate) for (u32 s : enabledCameraSlots())
        if (std::ranges::none_of(requests, [g = guids_[s]](const auto& row) { return row.owner == g; })) append(s, {});
    return planPropertyEdits(requests, out);
}

bool SceneStore::applyProperties(std::span<const PropertyUpdate> changes, HistoryEntry& history) {
    using namespace editor::property;
    PropertyBatch batch;
    if (propertyPlan(changes, batch) != PlanStatus::Ok) return false;
    if (batch.empty()) return true;
    for (const auto& edit : batch.edits) {
        const auto id = findByGuid(edit.owner);
        if (!id.isValid()) continue;
        const auto slot = handles_.toDense(id);
        if (edit.mask & Name) setName(id, edit.afterName);
        if (edit.mask & Visible) setVisible(id, (edit.afterFlags & Visible) != 0u);
        if (edit.mask & Enabled) publishEnabled(slot, (edit.afterFlags & Enabled) != 0u);
    }
    history.ops.emplace_back(std::move(batch));
    return true;
}

// Camera activation also edits the displaced camera. Preview and program
// writes capture every changed row, including peers outside the gesture.
void SceneStore::setPropertyFlag(EntityId id, bool enable, bool value, FlagChanges* previous) {
    using namespace editor::property;
    const auto slot = handles_.toDense(id);
    if (slot == kInvalidU32 || bool(flags_[slot] & (enable ? kEntityEnabled : kEntityVisible)) == value) return;
    const auto write = [&](u32 s, bool next) {
        if (previous) previous->emplace_back(entityIds_[s], !next);
        if (enable) publishEnabled(s, next);
        else setVisible(entityIds_[s], next);
    };
    if (enable && value && kinds_[slot] == EntityKind::Camera) {
        const PropertyUpdate update{id, {}, {}, true};
        PropertyBatch batch;
        if (propertyPlan({&update, 1}, batch) == PlanStatus::Ok) {
            for (const auto& edit : batch.edits) {
                if (!(edit.mask & Enabled)) continue;
                const auto eid = findByGuid(edit.owner);
                if (eid.isValid()) write(handles_.toDense(eid), (edit.afterFlags & Enabled) != 0u);
            }
        }
    } else write(slot, value);
}

void SceneStore::finishPropertyPaint(bool enable, FlagChanges& previous, bool commit) {
    using namespace editor::property;
    std::vector<PaintRow> rows;
    rows.reserve(previous.size());
    for (const auto& [id, before] : previous) {
        const auto slot = handles_.toDense(id);
        if (slot == kInvalidU32) continue;
        rows.push_back({guids_[slot], before, (flags_[slot] & (enable ? kEntityEnabled : kEntityVisible)) != 0u});
    }
    previous.clear();
    PropertyBatch batch;
    if (!editor::property::finishPropertyPaint(enable, rows, commit, batch) || batch.empty()) return;
    if (commit) {
        HistoryEntry edit;
        edit.label = enable ? "Toggle Enable" : "Toggle Visibility";
        edit.ops.emplace_back(std::move(batch));
        commitHistory(std::move(edit));
    } else {
        for (const auto& edit : batch.edits) {
            const auto id = findByGuid(edit.owner);
            if (!id.isValid()) continue;
            if (enable) publishEnabled(handles_.toDense(id), (edit.afterFlags & Enabled) != 0u);
            else setVisible(id, (edit.afterFlags & Visible) != 0u);
        }
    }
}

static bool changeProperties(SceneStore& scene, std::span<const SceneStore::PropertyUpdate> changes, const char* label) {
    HistoryEntry history{};
    history.label = label;
    if (!scene.applyProperties(changes, history) || history.ops.empty()) return false;
    scene.commitHistory(std::move(history));
    return true;
}

bool SceneStore::setNameWithUndo(EntityId id, std::string name) {
    const PropertyUpdate write{id, name, {}, {}};
    return changeProperties(*this, {&write, 1}, "Rename");
}
bool SceneStore::setVisibleWithUndo(EntityId id, bool visible) {
    const PropertyUpdate write{id, {}, visible, {}};
    return changeProperties(*this, {&write, 1}, visible ? "Show" : "Hide");
}
bool SceneStore::setEnabledWithUndo(EntityId id, bool enabled) {
    const PropertyUpdate write{id, {}, {}, enabled};
    return changeProperties(*this, {&write, 1}, enabled ? "Enable" : "Disable");
}

static bool toggleProperties(SceneStore& scene, std::span<const std::pair<EntityId, bool>> changes, bool enabled) {
    std::vector<SceneStore::PropertyUpdate> writes;
    writes.reserve(changes.size());
    for (const auto& [id, target] : changes) {
        auto& row = writes.emplace_back();
        row.id = id;
        (enabled ? row.enabled : row.visible) = target;
    }
    return changeProperties(scene, writes, enabled ? "Toggle Enable" : "Toggle Visibility");
}
bool SceneStore::setVisibleBatchWithUndo(std::span<const std::pair<EntityId, bool>> changes) {
    return toggleProperties(*this, changes, false);
}
bool SceneStore::setEnabledBatchWithUndo(std::span<const std::pair<EntityId, bool>> changes) {
    return toggleProperties(*this, changes, true);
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
    const std::span<const u32> palette = (mIdx < meshSpan.size())
        ? std::span<const u32>(meshSpan[mIdx].materialPalette)
        : meshMaterialPalette(mIdx);
    for (u32 pm : palette) {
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
    return out;
}

namespace {

struct PropTagMatBinding {
    MaterialFaceTag tag;
    Guid128         matGuid{};
};

std::vector<PropTagMatBinding> capturePropTagBindings(const SceneStore& self,
                                                      std::vector<MaterialFaceTag> tags, u64& bytes) {
    std::vector<PropTagMatBinding> out;
    out.reserve(tags.size());
    const auto& mats = self.materials();
    for (auto& tag : tags) {
        bytes += materialTagHeapBytes(tag);
        const auto guid = tag.materialId < mats.size() ? mats[tag.materialId].uid : Guid128{};
        out.push_back({std::move(tag), guid});
    }
    bytes += vectorHeapBytes(out);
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

void SceneStore::appendMaterialTagEdit(HistoryEntry& history, EntityId id, u32 nextBase,
                                       std::vector<MaterialFaceTag> tags, std::vector<CanonicalMesh>* meshes) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const Guid128 owner = guids_[slot];
    const u32 base = materialIds_[slot];
    const auto guid = [&](u32 mid) { return mid < materials_.size() ? materials_[mid].uid : Guid128{}; };
    HistoryCustomOp op{};
    op.approxBytes = 512;
    std::vector<PropTagMatBinding> before;
    if (auto* previous = materialTags(id)) before = capturePropTagBindings(*this, *previous, op.approxBytes);
    auto after = capturePropTagBindings(*this, std::move(tags), op.approxBytes);
    if (canonicalMeshesMut_) meshes = canonicalMeshesMut_;
    const u32 orig = meshIndices_[slot];
    u32 target = orig;
    struct DirectPalette {
        std::vector<u32> ids;
        std::vector<Guid128> guids;
        FaceMaterialSlots faces;
    } palette;
    if (meshes && orig < meshes->size()) {
        op.meshLeases.push_back(orig);
        // Leases keep storage alive. Only another live or historical owner
        // needs an independent mesh when changing this owner's face slots.
        if (isMeshSlotShared(id, orig, false)) {
            target = static_cast<u32>(meshes->size());
            meshes->push_back((*meshes)[orig]);
            op.meshLeases.push_back(target);
        } else if (before.empty() && !(*meshes)[orig].materialPalette.empty()) {
            // Imported meshes may have direct slots but no authored tags.
            palette.ids = (*meshes)[orig].materialPalette;
            palette.guids = capturePaletteGuids(*this, palette.ids);
            palette.faces = (*meshes)[orig].triMaterialIds;
            op.approxBytes += vectorHeapBytes(palette.ids) + vectorHeapBytes(palette.guids) + vectorHeapBytes(palette.faces);
        }
    }
    auto apply = [owner, orig, target, meshes](SceneStore& self, u32 fallback, Guid128 baseGuid,
        const std::vector<PropTagMatBinding>& bindings, const DirectPalette* undo) {
        const EntityId eid = self.findByGuid(owner);
        if (!eid.isValid() || !self.isAlive(eid)) return;
        const u32 mid = baseGuid.isValid() ? self.findMaterialByGuid(baseGuid) : fallback;
        if (self.materialIds_[self.toDense(eid)] != mid)
            self.setEntityMaterial(eid, mid < self.materials().size() ? mid : kInvalidU32);
        self.setMaterialTags(eid, resolvePropTagBindings(self, bindings));
        auto* live = self.canonicalMeshesMut_ ? self.canonicalMeshesMut_ : meshes;
        if (!live) return;
        if (target != orig) {
            const u32 desired = undo ? orig : target;
            if (desired >= live->size()) return;
            self.setMeshIndex(eid, desired, (*live)[desired].sphere);
            if (undo) return;
        }
        const u32 mi = self.meshIndices_[self.toDense(eid)];
        if (mi >= live->size()) return;
        auto& mesh = (*live)[mi];
        if (undo && !undo->ids.empty()) {
            mesh.materialPalette = resolvePaletteGuids(self, undo->guids, undo->ids);
            mesh.triMaterialIds = undo->faces;
        } else {
            mesh.materialPalette.clear();
            mesh.triMaterialIds.clear();
            self.applyMaterialTagsToMesh(eid, mesh);
        }
    };
    apply(*this, nextBase, guid(nextBase), after, nullptr);
    op.sceneUndoFn = [apply, base, g = guid(base), b = std::move(before), p = std::move(palette)](SceneStore& self) {
        apply(self, base, g, b, &p);
    };
    op.sceneRedoFn = [apply, nextBase, g = guid(nextBase), a = std::move(after)](SceneStore& self) {
        apply(self, nextBase, g, a, nullptr);
    };
    history.ops.push_back(std::move(op));
}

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
        editor::history::MaterialDeltaEdit delta{};
        delta.opKind       = editor::history::MaterialOpKind::AssignBase;
        delta.targetGuid   = g;
        delta.beforeMatUid = beforeBaseGuid;
        delta.beforeMatIdx = baseMat;
        delta.afterMatIdx  = kInvalidU32;
        commitHistory(HistoryEntry{"Remove Material Tag", {std::move(delta)}});
        return true;
    }
    if (chip.tagIndex != kInvalidU32) {
        auto it = materialTags_.find(id.raw);
        if (it == materialTags_.end() || chip.tagIndex >= it->second.size()) return false;
        auto afterTags = it->second;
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
        HistoryEntry h{"Remove Material Tag", {}};
        appendMaterialTagEdit(h, id, nextBase, std::move(afterTags));
        commitHistory(std::move(h));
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

bool SceneStore::replaceEntityMaterialTagWithUndo(EntityId id, u32 chipIndex, u32 newMaterialId, u32* boundId) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32 || newMaterialId >= materials_.size()) return false;
    if (boundId) *boundId = newMaterialId;
    const auto chips = collectEntityMaterialChips(id);
    if (chipIndex >= chips.size()) return false;
    const EntityMaterialChip chip = chips[chipIndex];
    const u32 baseMat = materialIds_[slot];

    if (chip.tagIndex == kInvalidU32 && chip.representsBaseMat) {
        if (baseMat == newMaterialId) return true;
        return setEntityMaterialWithUndo(std::span<const EntityId>(&id, 1u), newMaterialId, boundId);
    }
    if (chip.tagIndex != kInvalidU32) {
        auto it = materialTags_.find(id.raw);
        if (it == materialTags_.end() || chip.tagIndex >= it->second.size()) return false;
        if (chip.materialId == newMaterialId && it->second[chip.tagIndex].materialId == newMaterialId) return true;
        auto afterTags = it->second;
        afterTags[chip.tagIndex].materialId = newMaterialId;

        const u32 nextBase = chip.representsBaseMat ? newMaterialId : baseMat;
        HistoryEntry h{"Replace Material Tag", {}};
        appendMaterialTagEdit(h, id, nextBase, std::move(afterTags));
        commitHistory(std::move(h));
        return true;
    }
    return false;
}

static bool capturePatchMask(MaterialFaceTag&, const CanonicalMesh&, const PatchCellIndex&);

bool SceneStore::assignMaskedMaterialWithUndo(EntityId id,
                                              u32 materialId,
                                              std::span<const u32> faceIndices,
                                              std::span<const u32> cellIndices) {
    if (!faceIndices.empty() || !cellIndices.empty()) id = resolveMaterialSurfaceOwner(id);
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32 || materialId >= materials_.size()) return false;
    if (faceIndices.empty() && cellIndices.empty()) {
        return setEntityMaterialWithUndo(std::span<const EntityId>(&id, 1u), materialId);
    }

    MaterialFaceTag newTag{};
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
    return assignMaskedMaterialWithUndo(id, std::move(newTag), canonicalMeshesMut_);
}

bool SceneStore::assignMaskedMaterialWithUndo(EntityId id, MaterialFaceTag newTag,
                                              std::vector<CanonicalMesh>* meshes) {
    id = resolveMaterialSurfaceOwner(id);
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32 || newTag.materialId >= materials_.size() || isUnmaskedMaterialTag(newTag)) return false;
    if (canonicalMeshesMut_) meshes = canonicalMeshesMut_;
    if (newTag.hasCells() && kinds_[slot] == EntityKind::Extrude && meshes) {
        ensureExtrudeCellMesh(id, *meshes);
    }
    const u32 origMi = meshIndices_[slot];
    const bool hasMesh = meshes && origMi < meshes->size();
    const bool patchKind = hasPatchCellsKind(id);
    if (!newTag.cellIndices.empty() && newTag.cellKeys.empty()) {
        const auto keys = patchCellKeysForEntity(id);
        for (u32 ci : newTag.cellIndices) {
            if (ci >= keys.size() || keys[ci].empty()) return false;
            newTag.cellKeys.push_back(keys[ci]);
        }
    }
    if (hasMesh && !newTag.faceIndices.empty()) {
        const auto& mesh = (*meshes)[origMi];
        const size_t triangles = mesh.indices.size() / 3;
        if (std::ranges::any_of(newTag.faceIndices, [triangles](u32 f) { return f >= triangles; })) return false;
        newTag.authoredFaceMaskBytes = static_cast<u32>((triangles + 7) / 8);
        if (patchKind &&
            !capturePatchMask(newTag, mesh, PatchCellIndex(patchCellKeysForEntity(id))))
            newTag.maskTriangleCount = static_cast<u32>(triangles);
    } else if (!meshes && !newTag.faceIndices.empty()) {
        HostMeshMeta meta{};
        if (!resolveMeshMeta(origMi, meta)) return false;
        const size_t triangles = meta.triCount;
        if (std::ranges::any_of(newTag.faceIndices, [triangles](u32 f) { return f >= triangles; })) return false;
        newTag.authoredFaceMaskBytes = static_cast<u32>((triangles + 7) / 8);
        if (patchKind) newTag.maskTriangleCount = static_cast<u32>(triangles);
    }
    std::vector<MaterialFaceTag> afterTags;
    if (const auto* old = materialTags(id)) afterTags = *old;
    if (materialIds_[slot] < materials_.size() && std::ranges::none_of(afterTags, isUnmaskedMaterialTag)) {
        MaterialFaceTag base{};
        base.tagUid = allocateFreshGuid();
        base.materialId = materialIds_[slot];
        afterTags.insert(afterTags.begin(), std::move(base));
    }
    newTag.tagUid = allocateFreshGuid();
    afterTags.push_back(std::move(newTag));

    const u32 material = afterTags.back().materialId;
    HistoryEntry h{"Assign Material Mask", {}};
    appendMaterialTagEdit(h, id, materialIds_[slot], std::move(afterTags), meshes);
    commitMaterialBinding(std::move(h), material);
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
        editor::history::MaterialDeltaEdit dstOp{};
        dstOp.opKind       = editor::history::MaterialOpKind::AssignBase;
        dstOp.targetGuid   = dstG;
        dstOp.beforeMatUid = dstBeforeGuid;
        dstOp.beforeMatIdx = dstBeforeMat;
        dstOp.afterMatUid  = dstAfterGuid;
        dstOp.afterMatIdx  = matId;
        h.ops.push_back(std::move(dstOp));
    }
    if (!copyMode) {
        const u32 srcBaseMat = materialIds_[srcSlot];
        const Guid128 srcG = guids_[srcSlot];
        if (chip.tagIndex == kInvalidU32 && chip.representsBaseMat) {
            const Guid128 srcBeforeGuid = (srcBaseMat < materials_.size()) ? materials_[srcBaseMat].uid : Guid128{};
            setEntityMaterial(srcId, kInvalidU32);
            editor::history::MaterialDeltaEdit srcOp{};
            srcOp.opKind       = editor::history::MaterialOpKind::AssignBase;
            srcOp.targetGuid   = srcG;
            srcOp.beforeMatUid = srcBeforeGuid;
            srcOp.beforeMatIdx = srcBaseMat;
            srcOp.afterMatIdx  = kInvalidU32;
            h.ops.push_back(std::move(srcOp));
        } else if (chip.tagIndex != kInvalidU32) {
            auto it = materialTags_.find(srcId.raw);
            if (it != materialTags_.end() && chip.tagIndex < it->second.size()) {
                auto afterTags = it->second;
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
                appendMaterialTagEdit(h, srcId, nextBase, std::move(afterTags));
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
        editor::property::PropertyBatch nameBatch;
        const editor::property::PropertyRequest req{guids_[slot], 0u, editor::property::Name, 0u, beforeName, newName};
        if (editor::property::planPropertyEdits({&req, 1}, nameBatch) == editor::property::PlanStatus::Ok && !nameBatch.empty())
            h.ops.emplace_back(std::move(nameBatch));
    }
    commitHistory(std::move(h));
    return true;
}

bool SceneStore::setEntityMaterialWithUndo(std::span<const EntityId> ids, u32 materialId, u32* boundId) {
    if (materialId != kInvalidU32 && materialId >= materials_.size()) return false;
    if (boundId) *boundId = materialId;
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
    const u32 result = commitMaterialBinding(std::move(h), materialId);
    if (boundId) *boundId = result;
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
    pendingSweepPreviews_.erase(id.raw);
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
    if (isAlive(id)) {
        const u32 slot = handles_.toDense(id);
        if (kinds_[slot] == EntityKind::Extrude && extrudeNeedsCellIds(id) && canonicalMeshesMut_) {
            const u32 mi = meshIndices_[slot];
            if (mi < canonicalMeshesMut_->size()) {
                const auto& cm = (*canonicalMeshesMut_)[mi];
                if (!cm.indices.empty() && cm.triCellIds.size() != cm.indices.size() / 3u) {
                    changeCadInput(id, CadChange::Geometry);
                }
            }
        }
    }
    markMeshPaletteDirty();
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
        markMeshPaletteDirty();
    }
    return changed;
}

bool SceneStore::remapEntityMaterialFaceTagsBySourceFaces(EntityId id, std::span<const i32> sourceFaces) {
    auto it = materialTags_.find(id.raw);
    if (it == materialTags_.end() || it->second.empty()) return false;
    bool changed = false;
    const u32 newTriCount   = static_cast<u32>(sourceFaces.size());
    const u32 maskByteCount = newTriCount == 0u ? 0u : std::max<u32>(1u, (newTriCount + 7u) / 8u);
    bool hasMappedSource = false;
    u32 maxNeededOldFace = 0u;
    for (i32 sf : sourceFaces) {
        if (sf >= 0) {
            const u32 u = static_cast<u32>(sf);
            if (!hasMappedSource || u > maxNeededOldFace) {
                maxNeededOldFace = u;
                hasMappedSource = true;
            }
        }
    }
    const size_t oldWordCount = hasMappedSource ? ((static_cast<size_t>(maxNeededOldFace) / 32u) + 1u) : 0u;
    const size_t newWordCount = (static_cast<size_t>(newTriCount) + 31u) / 32u;
    std::vector<u32> oldBits(oldWordCount, 0u);
    std::vector<u32> newBits(newWordCount, 0u);
    for (auto& tag : it->second) {
        if (tag.faceIndices.empty()) {
            if (tag.authoredFaceMaskBytes > 0u && tag.authoredFaceMaskBytes != maskByteCount) {
                tag.authoredFaceMaskBytes = maskByteCount;
                changed = true;
            }
            continue;
        }
        std::vector<u32> remapped;
        if (hasMappedSource && newWordCount > 0u) {
            std::fill(oldBits.begin(), oldBits.end(), 0u);
            for (u32 fi : tag.faceIndices) {
                if (fi <= maxNeededOldFace) oldBits[fi >> 5u] |= (1u << (fi & 31u));
            }
            editor::mesh_ops::remapFaceBitsetMask(oldBits, sourceFaces, newBits);
            editor::comp_sel::visitMaskIndices(newBits, newTriCount, [&](u32 f) { remapped.push_back(f); });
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
        markMeshPaletteDirty();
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

EntityId SceneStore::resolveMaterialSurfaceOwner(EntityId id) const {
    if (!id.isValid() || !isAlive(id)) return EntityId::invalid();
    const u32 slot = handles_.toDense(id);
    if (kinds_[slot] == EntityKind::Spline) {
        const auto* sd = splineData(id);
        if (!sd || !sd->isSurfacePatch) {
            const EntityId p = parentOf(id);
            if (p.isValid() && isAlive(p) && kinds_[handles_.toDense(p)] == EntityKind::SplinePatch) {
                return p;
            }
        }
    }
    return id;
}

bool SceneStore::hasPatchCellsKind(EntityId id) const {
    if (!id.isValid() || !isAlive(id)) return false;
    const EntityKind k = kinds_[handles_.toDense(id)];
    if (k == EntityKind::SplinePatch || k == EntityKind::ParamSolid ||
        k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep) {
        return true;
    }
    if (k == EntityKind::Spline) {
        const auto* sd = splineData(id);
        return sd && sd->isSurfacePatch;
    }
    return false;
}

bool SceneStore::hasPatchMaterialMask(EntityId id) const {
    const auto* tags = materialTags(id);
    return tags && std::ranges::any_of(*tags, [](const auto& tag) {
        return tag.hasCells() || (!tag.faceIndices.empty() && !tag.maskTriangleCount);
    });
}

bool SceneStore::extrudeNeedsCellIds(EntityId id) const {
    if (hasPatchMaterialMask(id)) return true;
    const auto* ns = namedSurfaces(id);
    return ns && !ns->empty();
}

std::vector<std::string> SceneStore::patchCellKeysForEntity(EntityId id) const {
    std::vector<std::string> keys;
    if (!isAlive(id)) return keys;
    const EntityKind k = kinds_[handles_.toDense(id)];
    if (k == EntityKind::SplinePatch || k == EntityKind::Spline) {
        resolvePatchSources(id, nullptr, &keys);
        return keys;
    }
    if (k == EntityKind::ParamSolid) {
        if (const auto* pd = paramSolidDesc(id)) {
            SplineCageData cage{};
            if (parametric::generateParamSolidCage(*pd, cage)) {
                keys = buildCageCellKeys(cage);
            }
        }
        return keys;
    }
    if (k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep) {
        ProfileSurface surface{};
        if (buildGeneratorCage(id, surface, ProfilePurpose::Inspect)) {
            keys = buildCageCellKeys(surface.cage);
        }
        return keys;
    }
    return keys;
}

static bool capturePatchMask(MaterialFaceTag& tag, const CanonicalMesh& mesh, const PatchCellIndex& index) {
    if (tag.faceIndices.empty() || tag.hasCells() || mesh.triCellIds.empty()) return false;
    const auto layout = patch_mask::ranges(mesh.triCellIds, index.keys.size());
    if (layout.empty()) return false;
    std::vector<u8> bits((mesh.triCellIds.size() + 7) / 8);
    if (tag.authoredFaceMaskBytes > bits.size()) return false;
    if (!patch_mask::markFaces(bits, tag.faceIndices, mesh.triCellIds.size())) return false;
    std::vector<u32> cells;
    if (!patch_mask::capture(layout, bits, cells)) return false;
    for (u32 ci : cells) if (index.find(index.keys[ci]) != ci) return false;
    for (u32 ci : cells) tag.cellKeys.push_back(index.keys[ci]);
    tag.cellIndices = std::move(cells);
    std::vector<u32>().swap(tag.faceIndices);
    tag.authoredFaceMaskBytes = 0;
    return true;
}

void SceneStore::bindPatchMasks(EntityId id, const CanonicalMesh& mesh, const PatchCellIndex& index) {
    auto it = materialTags_.find(id.raw);
    if (it == materialTags_.end()) return;
    for (auto& tag : it->second) {
        if (tag.hasCells() || tag.faceIndices.empty() || tag.maskTriangleCount) continue;
        if (!capturePatchMask(tag, mesh, index)) tag.maskTriangleCount = static_cast<u32>(mesh.indices.size() / 3);
    }
}

void SceneStore::resolveMaterialTagCells(EntityId id,
                                         const MaterialFaceTag& tag,
                                         std::vector<u32>& outCells,
                                         std::vector<std::string>* outMissingSurfaces,
                                         std::vector<std::string>* outMissingKeys,
                                         std::vector<u32>* outOutOfRange,
                                         const PatchCellIndex* index) const {
    std::optional<PatchCellIndex> local;
    if (!index) index = &local.emplace(patchCellKeysForEntity(id));

    std::vector<std::vector<std::string_view>> surfKeyViews;
    std::vector<editor::material::NamedSurfaceSpec> surfSpecs;
    if (const auto* nsList = namedSurfaces(id)) {
        surfKeyViews.resize(nsList->size());
        surfSpecs.reserve(nsList->size());
        for (size_t i = 0; i < nsList->size(); ++i) {
            surfKeyViews[i].reserve((*nsList)[i].cellKeys.size());
            for (const auto& k : (*nsList)[i].cellKeys) surfKeyViews[i].emplace_back(k);
            surfSpecs.push_back({(*nsList)[i].name, (*nsList)[i].cellIndices, surfKeyViews[i]});
        }
    }
    std::vector<std::string_view> tagSurfViews, tagKeyViews;
    tagSurfViews.reserve(tag.surfaceNames.size());
    for (const auto& sn : tag.surfaceNames) tagSurfViews.emplace_back(sn);
    tagKeyViews.reserve(tag.cellKeys.size());
    for (const auto& k : tag.cellKeys) tagKeyViews.emplace_back(k);

    editor::material::ResolvedTagCells resolved;
    editor::material::resolveTagCells(*index, surfSpecs, tag.surfaceName, tagSurfViews,
                                      tag.cellIndices, tagKeyViews, resolved);
    outCells = std::move(resolved.cellIndices);
    if (outMissingSurfaces) *outMissingSurfaces = std::move(resolved.missingSurfaces);
    if (outMissingKeys) *outMissingKeys = std::move(resolved.missingKeys);
    if (outOutOfRange) *outOutOfRange = std::move(resolved.outOfRangeCells);
}

std::vector<MaterialDiagnosticWarning> SceneStore::validateMaterials(const std::vector<CanonicalMesh>* meshes,
                                                                     EntityId filterEntity) const {
    struct OwnedObjData {
        std::string                                     hash;
        std::optional<PatchCellIndex>                   index;
        std::vector<std::vector<std::string_view>>      surfKeyViews;
        std::vector<editor::material::NamedSurfaceSpec> surfSpecs;
        std::vector<std::string>                        tagUids;
        std::vector<std::vector<std::string_view>>      tagSurfViews;
        std::vector<std::vector<std::string_view>>      tagKeyViews;
        std::vector<editor::material::DiagnosticTagInput> tagSpecs;
    };
    const u32 n = count();
    std::vector<OwnedObjData> storage;
    std::vector<u32> slots;
    storage.reserve(filterEntity.isValid() ? 1u : n);
    slots.reserve(filterEntity.isValid() ? 1u : n);
    for (u32 i = 0; i < n; ++i) {
        const EntityId eid = entityIds_[i];
        if (filterEntity.isValid() && eid != filterEntity) continue;
        const auto* tags = materialTags(eid);
        const auto* defs = namedSurfaces(eid);
        if (!tags && !defs) continue;
        auto& o = storage.emplace_back();
        slots.push_back(i);
        o.hash = guids_[i].toHex();
        if (defs || (tags && std::ranges::any_of(*tags, &MaterialFaceTag::hasCells))) {
            o.index.emplace(patchCellKeysForEntity(eid));
        }
        if (defs) {
            o.surfKeyViews.resize(defs->size());
            o.surfSpecs.reserve(defs->size());
            for (size_t di = 0; di < defs->size(); ++di) {
                o.surfKeyViews[di].reserve((*defs)[di].cellKeys.size());
                for (const auto& k : (*defs)[di].cellKeys) o.surfKeyViews[di].emplace_back(k);
                o.surfSpecs.push_back({(*defs)[di].name, (*defs)[di].cellIndices, o.surfKeyViews[di]});
            }
        }
        if (tags) {
            const u32 mi = meshIndices_[i];
            const CanonicalMesh* cm = (meshes && mi < meshes->size()) ? &(*meshes)[mi] : nullptr;
            HostMeshMeta hMeta{};
            const bool hasMesh = (cm != nullptr) || (!meshes && resolveMeshMeta(mi, hMeta));
            const size_t triCount = cm ? (cm->indices.size() / 3u) : (hasMesh ? hMeta.triCount : 0u);
            o.tagUids.resize(tags->size());
            o.tagSurfViews.resize(tags->size());
            o.tagKeyViews.resize(tags->size());
            o.tagSpecs.reserve(tags->size());
            for (size_t ti = 0; ti < tags->size(); ++ti) {
                const auto& t = (*tags)[ti];
                o.tagUids[ti] = t.tagUid.isValid() ? t.tagUid.toHex() : "";
                o.tagSurfViews[ti].reserve(t.surfaceNames.size());
                for (const auto& sn : t.surfaceNames) o.tagSurfViews[ti].emplace_back(sn);
                o.tagKeyViews[ti].reserve(t.cellKeys.size());
                for (const auto& k : t.cellKeys) o.tagKeyViews[ti].emplace_back(k);
                bool anyOob = false;
                if (!t.hasCells() && !t.faceIndices.empty() && hasMesh) {
                    for (u32 fi : t.faceIndices) if (fi >= triCount) { anyOob = true; break; }
                }
                editor::material::DiagnosticTagInput dt{};
                dt.tagUid             = o.tagUids[ti];
                dt.validMaterial      = (t.materialId < materials_.size());
                dt.hasPersistentCells = t.hasCells();
                dt.surfaceName        = t.surfaceName;
                dt.surfaceNames       = o.tagSurfViews[ti];
                dt.cellIndices        = t.cellIndices;
                dt.cellKeys           = o.tagKeyViews[ti];
                dt.hasFaceMask        = (!t.hasCells() && !t.faceIndices.empty());
                dt.anyFaceOob         = anyOob;
                dt.maskActualBytes    = t.authoredFaceMaskBytes;
                dt.maskTriangleCount  = t.maskTriangleCount;
                o.tagSpecs.push_back(dt);
            }
        }
    }
    std::vector<editor::material::DiagnosticObjectInput> inputs;
    inputs.reserve(storage.size());
    for (size_t k = 0; k < storage.size(); ++k) {
        const u32 sl = slots[k];
        const u32 mi = meshIndices_[sl];
        const CanonicalMesh* cm = (meshes && mi < meshes->size()) ? &(*meshes)[mi] : nullptr;
        HostMeshMeta hMeta{};
        const bool hasMesh = (cm != nullptr) || (!meshes && resolveMeshMeta(mi, hMeta));
        editor::material::DiagnosticObjectInput inp{};
        inp.entityHash    = storage[k].hash;
        inp.entityName    = names_[sl];
        inp.hasMesh       = hasMesh;
        inp.triangleCount = cm ? static_cast<u32>(cm->indices.size() / 3u) : (hasMesh ? hMeta.triCount : 0u);
        inp.cellIndex     = storage[k].index ? &*storage[k].index : nullptr;
        inp.surfaces      = storage[k].surfSpecs;
        inp.tags          = storage[k].tagSpecs;
        inputs.push_back(inp);
    }
    return editor::material::diagnoseMaterials(inputs).warnings;
}

void SceneStore::applyMaterialTagsToMesh(EntityId id, CanonicalMesh& mesh, const PatchCellIndex* index) const {
    auto it = materialTags_.find(id.raw);
    if (it != materialTags_.end()) applyMaterialTagListToMesh(it->second, mesh, id, index);
}

bool SceneStore::applyMaterialTagListToMesh(std::span<const MaterialFaceTag> tags, CanonicalMesh& mesh,
                                            EntityId id, const PatchCellIndex* index) const {
    const size_t triCount = mesh.indices.size() / 3u;
    if (triCount == 0 || tags.empty()) return true;
    // The last valid whole-object assignment replaces all earlier bindings.
    // Keep the authored list intact for reorder, removal and Undo.
    for (size_t i = tags.size(); i > 0; --i) {
        if (tags[i - 1].materialId >= materials_.size() || !isUnmaskedMaterialTag(tags[i - 1])) continue;
        tags = tags.subspan(i);
        mesh.materialPalette.clear();
        mesh.triMaterialIds.clear();
        break;
    }
    if (tags.empty()) return true;
    if (mesh.triMaterialIds.size() != triCount) mesh.triMaterialIds.assign(triCount, 0u);
    MaterialSlotMap slots;
    for (size_t i = 0; i < mesh.materialPalette.size(); ++i)
        slots.emplace(mesh.materialPalette[i], static_cast<u32>(i + 1));
    std::optional<PatchCellIndex> local;
    std::vector<patch_mask::Range> ranges;
    for (const auto& tag : tags) {
        if (tag.materialId >= materials_.size()) continue;
        const u32 slot1 = mesh.materialSlot(tag.materialId, slots);
        if (!slot1) return false;
        if (tag.hasCells() && id.isValid()) {
            if (mesh.triCellIds.size() != triCount) continue;
            if (!index) index = &local.emplace(patchCellKeysForEntity(id));
            if (ranges.empty()) ranges = patch_mask::ranges(mesh.triCellIds, index->keys.size());
            std::vector<u32> resolved;
            resolveMaterialTagCells(id, tag, resolved, nullptr, nullptr, nullptr, index);
            for (auto cell : resolved) if (cell < ranges.size()) {
                const auto [first, count] = ranges[cell];
                mesh.triMaterialIds.fill(first, count, slot1);
            }
        } else if (!tag.maskTriangleCount || tag.maskTriangleCount == triCount) {
            mesh.triMaterialIds.write(slot1, [&](auto& ids, auto value) {
                for (u32 fi : tag.faceIndices) if (fi < triCount) ids[fi] = value;
            });
        }
    }
    return true;
}
u32 SceneStore::effectiveMaterialId(EntityId id) const {
    if (!isAlive(id)) return kInvalidU32;
    u32 slot = handles_.toDense(id);
    u32 guard = 0;
    while (slot != kInvalidU32 && slot < materialIds_.size() && guard++ < count()) {
        if (materialIds_[slot] != kInvalidU32 && materialIds_[slot] < materials_.size()) {
            return materialIds_[slot];
        }
        // A masked-only assignment is still the owner's own material list.
        // Only a completely unassigned owner can inherit an ancestor's base.
        if (guard == 1) {
            const auto* tags = materialTags(id);
            if (tags && !tags->empty()) return kInvalidU32;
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
    pendingSweepPreviews_.erase(id.raw);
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
    if (!pendingSweepPreviews_.empty()) {
        if (!historyReplay_ && sweepPreviewHistoryRev_ != historyReplayRevision_) clearSweepPreview();
        else pendingSweepPreviews_.erase(id.raw);
    }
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
    ++structureRevision_;
    if (beforeKind != kinds_[slot]) ++cadStructureRevision_;
    changeCadInput(id, CadChange::Geometry);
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
    const EntityKind beforeKind = kinds_[slot];
    kinds_[slot] = EntityKind::Extrude;
    extrudeParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    if (beforeKind != kinds_[slot]) ++cadStructureRevision_;
    changeCadInput(id, CadChange::Geometry);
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
    const EntityKind beforeKind = kinds_[slot];
    kinds_[slot] = EntityKind::Lathe;
    latheParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    if (beforeKind != kinds_[slot]) ++cadStructureRevision_;
    changeCadInput(id, CadChange::Geometry);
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
    const EntityKind beforeKind = kinds_[slot];
    kinds_[slot] = EntityKind::Sweep;
    sweepParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    if (beforeKind != kinds_[slot]) ++cadStructureRevision_;
    changeCadInput(id, CadChange::Geometry);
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
    const EntityKind beforeKind = kinds_[slot];
    kinds_[slot] = EntityKind::SplinePatch;
    splinePatchParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    if (beforeKind != kinds_[slot]) ++cadStructureRevision_;
    changeCadInput(id, CadChange::Geometry);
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
    const EntityKind beforeKind = kinds_[slot];
    kinds_[slot] = EntityKind::ParamSolid;
    paramSolidDescs_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    if (beforeKind != kinds_[slot]) ++cadStructureRevision_;
    changeCadInput(id, CadChange::Geometry);
    if (recordUndo) {
        auto op = HistoryEntityMetaOp::make<parametric::ParamSolidDesc>(guids_[slot], EntityMetaField::ParamSolidDesc, before, p);
        commitHistory(HistoryEntry{"Edit Parametric Solid", {std::move(op)}});
    }
}

void SceneStore::setParamSplineDesc(EntityId id, const parametric::ParamSplineDesc& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const parametric::ParamSplineDesc before = paramSplineDescs_.contains(id.raw) ? paramSplineDescs_[id.raw] : parametric::ParamSplineDesc{};
    const EntityKind beforeKind = kinds_[slot];
    kinds_[slot] = EntityKind::ParamSpline;
    paramSplineDescs_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    if (beforeKind != kinds_[slot]) ++cadStructureRevision_;
    changeCadInput(id, CadChange::Geometry);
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
    for (u32 mid : meshMaterialPalette(meshIndices_[slot])) considerMat(mid);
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
            for (u32 pm : meshMaterialPalette(meshIndices_[j])) {
                if (pm == mid) return true;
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
            } else {
                const u32 mi = meshIndices_[esl];
                const auto palSpan = meshMaterialPalette(mi);
                bool hitsPal = false;
                for (u32 pm : palSpan) {
                    if (cowRemap.contains(pm)) { hitsPal = true; break; }
                }
                if (hitsPal) {
                    std::vector<u32> beforePal(palSpan.begin(), palSpan.end());
                    std::vector<u32> afterPal = beforePal;
                    for (u32& pm : afterPal) {
                        if (auto rm = cowRemap.find(pm); rm != cowRemap.end()) pm = rm->second;
                    }
                    const bool miShared = isMeshSlotShared(eid, mi, false);
                    u32 targetMi = mi;
                    if (miShared) {
                        HostMeshMeta meta{};
                        if (resolveMeshMeta(mi, meta)) {
                            const Vec3d orig = meshLocalOrigin(mi);
                            targetMi = allocHostMeshSlot(meta, afterPal, meta.hasLocalOrigin() ? &orig : nullptr);
                            assignMeshIndexSlot(esl, targetMi);
                        }
                    } else {
                        setHostMeshPalette(targetMi, afterPal);
                    }
                    meshSnaps.push_back({eg, mi, targetMi, std::move(beforePal), std::move(afterPal)});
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
                        } else if (!self.canonicalMeshesMut_ && ms.beforeMi == ms.afterMi) {
                            self.setHostMeshPalette(ms.beforeMi, ms.beforePalette);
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
                        } else if (!self.canonicalMeshesMut_) {
                            self.setHostMeshPalette(ms.afterMi, ms.afterPalette);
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
        commitHistory(HistoryEntry{"Car Paint Preset",
            {HistoryEntityMetaOp::make(g, EntityMetaField::StockAssetParams, beforeSp, sp)}});
    }
    return true;
}

} // namespace frame
