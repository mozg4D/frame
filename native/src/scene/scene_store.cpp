#include "scene/scene_store.hpp"

#include "geometry/spline_edit.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace frame {

namespace {

bool mat4dAlmostEqual(const Mat4d& a, const Mat4d& b, f64 eps = 1e-11) {
    for (int i = 0; i < 16; ++i) {
        if (std::abs(a.m[i] - b.m[i]) > eps) return false;
    }
    return true;
}

Mat4d makeMirrorMatrix(u8 axis, f64 offset) {
    Vec3d t{0.0, 0.0, 0.0};
    Vec3d s{1.0, 1.0, 1.0};
    if (axis == 0) { s.x = -1.0; t.x = offset; }
    else if (axis == 1) { s.y = -1.0; t.y = offset; }
    else { s.z = -1.0; t.z = offset; }
    return Mat4d::mulAffine(Mat4d::translation(t), Mat4d::mulAffine(Mat4d::scale(s), Mat4d::translation(-t)));
}

} // namespace

u64 HistoryEntry::approxBytes() const {
    u64 total = sizeof(HistoryEntry) + label.size();
    for (const auto& op : ops) {
        std::visit([&](const auto& item) {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, TransformDeltaEntry>) {
                total += item.approxBytes();
            } else if constexpr (std::is_same_v<T, HistoryEntityCreateOp>) {
                total += sizeof(HistoryEntityCreateOp) + item.snap.name.size();
            } else if constexpr (std::is_same_v<T, HistoryEntityDeleteOp>) {
                total += sizeof(HistoryEntityDeleteOp) + item.snap.name.size() + item.detachedChildren.size() * sizeof(Guid128);
            } else if constexpr (std::is_same_v<T, HistoryEntityMetaOp>) {
                total += sizeof(HistoryEntityMetaOp) + item.beforeStr.size() + item.afterStr.size();
            } else if constexpr (std::is_same_v<T, HistoryCustomOp>) {
                total += sizeof(HistoryCustomOp) + item.approxBytes;
            } else {
                total += sizeof(T);
            }
        }, op);
    }
    return total;
}

// =============================================================================
// SceneClipboard
// =============================================================================

bool SceneClipboard::copySelected(const SceneStore& scene) {
    entries_.clear();
    const auto roots = scene.selectedRoots();
    if (roots.empty()) return false;

    std::unordered_set<u32> captured;
    auto captureTree = [&](auto& self, EntityId id, bool isRoot) -> void {
        if (!scene.isAlive(id) || !captured.insert(id.raw).second) return;
        EntitySnapshot snap = scene.snapshotEntity(id);
        if (isRoot) {
            // Preserve world frame for top-level clipboard items so Paste works even if original parent is deleted!
            const u32 s = scene.toDense(id);
            snap.local      = scene.worldTransforms()[s];
            snap.parentGuid = Guid128{};
        }
        entries_.push_back(std::move(snap));
        for (EntityId child : scene.childrenOf(id)) {
            self(self, child, false);
        }
    };

    for (EntityId root : roots) {
        captureTree(captureTree, root, true);
    }
    return !entries_.empty();
}

std::vector<EntityId> SceneClipboard::paste(SceneStore& scene, bool recordUndo) const {
    std::vector<EntityId> newRoots;
    if (entries_.empty()) return newRoots;

    // Remap every captured GUID to a fresh GUID so multiple pastes produce independent hierarchies
    std::unordered_map<Guid128, Guid128, Guid128Hash> guidRemap;
    guidRemap.reserve(entries_.size());
    for (const auto& e : entries_) {
        guidRemap.emplace(e.guid, scene.allocateFreshGuid());
    }

    HistoryEntry hist{};
    hist.label = "Paste";
    std::vector<EntityId> created;
    created.reserve(entries_.size());

    for (const auto& orig : entries_) {
        EntitySnapshot copy = orig;
        copy.guid = guidRemap[orig.guid];
        if (orig.parentGuid.isValid()) {
            if (auto it = guidRemap.find(orig.parentGuid); it != guidRemap.end()) {
                copy.parentGuid = it->second;
            } else {
                copy.parentGuid = Guid128{};
            }
        }
        // Remap internal Instance references if source was also copied
        if (copy.hasInstance && copy.instanceParams.sourceGuid.isValid()) {
            if (auto it = guidRemap.find(copy.instanceParams.sourceGuid); it != guidRemap.end()) {
                copy.instanceParams.sourceGuid = it->second;
            }
        }
        copy.flags &= static_cast<u8>(~(kEntitySelected | kEntityHovered));
        const EntityId nid = scene.restoreEntitySnapshot(copy);
        if (nid.isValid()) {
            created.push_back(nid);
            if (!orig.parentGuid.isValid()) newRoots.push_back(nid);
            if (recordUndo) {
                hist.ops.push_back(HistoryEntityCreateOp{copy});
            }
        }
    }

    if (recordUndo && !hist.ops.empty()) {
        scene.commitHistory(std::move(hist));
    }
    if (!newRoots.empty()) {
        scene.setSelection(newRoots);
    }
    return newRoots;
}

// =============================================================================
// SceneStore Core
// =============================================================================

void SceneStore::reserve(u32 cap) {
    handles_.reserve(cap);
    entityIds_.reserve(cap);
    guids_.reserve(cap);
    kinds_.reserve(cap);
    parentSlots_.reserve(cap);
    depths_.reserve(cap);
    localTransforms_.reserve(cap);
    localPivots_.reserve(cap);
    worldTransforms_.reserve(cap);
    localSpheres_.reserve(cap);
    meshIndices_.reserve(cap);
    materialIds_.reserve(cap);
    colorRgba8_.reserve(cap);
    roughness8_.reserve(cap);
    metallic8_.reserve(cap);
    matTypes_.reserve(cap);
    flags_.reserve(cap);
    dirtyTransform_.reserve(cap);
    dirtyGpu_.reserve(cap);
    names_.reserve(cap);
    guidMap_.reserve(cap);
}

void SceneStore::clear() {
    handles_.clear();
    entityIds_.clear();
    guids_.clear();
    kinds_.clear();
    parentSlots_.clear();
    depths_.clear();
    localTransforms_.clear();
    localPivots_.clear();
    worldTransforms_.clear();
    localSpheres_.clear();
    meshIndices_.clear();
    materialIds_.clear();
    colorRgba8_.clear();
    roughness8_.clear();
    metallic8_.clear();
    matTypes_.clear();
    flags_.clear();
    dirtyTransform_.clear();
    dirtyGpu_.clear();
    names_.clear();
    instanceParams_.clear();
    symmetryParams_.clear();
    clonerParams_.clear();
    lightParams_.clear();
    splineData_.clear();
    extrudeParams_.clear();
    latheParams_.clear();
    sweepParams_.clear();
    booleanParams_.clear();
    animation_.clear();
    cadGeneratorRevision_    = 1;
    lastCadEvalGenRev_       = 0;
    lastCadEvalStructRev_    = 0;
    lastCadEvalTransformRev_ = 0;
    depthOrder_.clear();
    levelOffsets_.clear();
    dirtyTransformList_.clear();
    dirtyGpuList_.clear();
    guidMap_.clear();
    clearMaterials();
    undoStack_.clear();
    redoStack_.clear();
    historyBytes_ = 0;
    primarySelected_ = EntityId::invalid();
    hovered_ = EntityId::invalid();
    selectedCount_ = 0;
    depthOrderDirty_ = true;
    allTransformsDirty_ = true;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    ++transformRevision_;
    ++visibilityRevision_;
    ++lightRevision_;
}

void SceneStore::clearMaterials() {
    materials_.clear();
    textureAssets_.clear();
    materialGuidMap_.clear();
    assetGuidMap_.clear();
    ++materialRevision_;
}

u32 SceneStore::addTextureAsset(TextureAssetRecord asset) {
    if (!asset.uid.isValid()) {
        asset.uid = Guid128::fromSeed(0x4153534554000000ull ^ (nextGuidSeed_++));
    }
    if (auto it = assetGuidMap_.find(asset.uid); it != assetGuidMap_.end()) {
        textureAssets_[it->second] = std::move(asset);
        ++materialRevision_;
        return it->second;
    }
    const u32 idx = static_cast<u32>(textureAssets_.size());
    assetGuidMap_.emplace(asset.uid, idx);
    textureAssets_.push_back(std::move(asset));
    ++materialRevision_;
    return idx;
}

u32 SceneStore::findTextureAssetByGuid(Guid128 guid) const {
    auto it = assetGuidMap_.find(guid);
    return it != assetGuidMap_.end() ? it->second : kInvalidU32;
}

u32 SceneStore::addMaterial(MaterialRecord mat) {
    if (!mat.uid.isValid()) {
        mat.uid = Guid128::fromSeed(0x4D41545249414C00ull ^ (nextGuidSeed_++));
    }
    if (auto it = materialGuidMap_.find(mat.uid); it != materialGuidMap_.end()) {
        materials_[it->second] = std::move(mat);
        ++materialRevision_;
        return it->second;
    }
    const u32 idx = static_cast<u32>(materials_.size());
    materialGuidMap_.emplace(mat.uid, idx);
    materials_.push_back(std::move(mat));
    ++materialRevision_;
    return idx;
}

u32 SceneStore::addMaterialWithUndo(MaterialRecord mat) {
    const u32 idx = addMaterial(std::move(mat));
    HistoryEntry h{};
    h.label = "Add Material";
    h.ops.push_back(HistoryMaterialOp{idx, true, MaterialRecord{}, materials_[idx]});
    commitHistory(std::move(h));
    return idx;
}

void SceneStore::updateMaterial(u32 materialId, const MaterialRecord& mat) {
    if (materialId >= materials_.size()) return;
    const Guid128 oldUid = materials_[materialId].uid;
    materials_[materialId] = mat;
    if (!materials_[materialId].uid.isValid()) materials_[materialId].uid = oldUid;
    ++materialRevision_;
}

void SceneStore::updateMaterialWithUndo(u32 materialId, const MaterialRecord& beforeMat, const MaterialRecord& afterMat) {
    if (materialId >= materials_.size()) return;
    updateMaterial(materialId, afterMat);
    HistoryEntry h{};
    h.label = "Edit Material";
    h.ops.push_back(HistoryMaterialOp{materialId, false, beforeMat, materials_[materialId]});
    commitHistory(std::move(h));
}

u32 SceneStore::findMaterialByGuid(Guid128 guid) const {
    auto it = materialGuidMap_.find(guid);
    return it != materialGuidMap_.end() ? it->second : kInvalidU32;
}

EntityId SceneStore::createEntity(const EntityCreateDesc& desc) {
    const u32 slot = static_cast<u32>(entityIds_.size());
    const EntityId id = handles_.allocate(slot);
    const Guid128 guid = desc.guid.isValid() ? desc.guid : Guid128::fromSeed(nextGuidSeed_++);

    u32 parentSlot = kInvalidU32;
    u16 depth = 0;
    Mat4d initWorld = desc.local;
    if (desc.parent.isValid() && handles_.isAlive(desc.parent)) {
        parentSlot = handles_.toDense(desc.parent);
        depth      = static_cast<u16>(depths_[parentSlot] + 1u);
        initWorld  = Mat4d::mulAffine(worldTransforms_[parentSlot], desc.local);
    }

    EntityKind resolvedKind = desc.kind;
    if (resolvedKind == EntityKind::Mesh && desc.meshIndex == kInvalidU32 &&
        desc.kind == EntityKind::Mesh) {
        // Keep explicit Mesh if requested, or callers pass Group/Light/Instance/Symmetry/Cloner
    }

    entityIds_.push_back(id);
    guids_.push_back(guid);
    kinds_.push_back(resolvedKind);
    parentSlots_.push_back(parentSlot);
    depths_.push_back(depth);
    localTransforms_.push_back(desc.local);
    localPivots_.push_back(desc.pivot);
    worldTransforms_.push_back(initWorld);
    localSpheres_.push_back(desc.localSphere);
    meshIndices_.push_back(desc.meshIndex);
    materialIds_.push_back(desc.materialId);
    colorRgba8_.push_back(desc.colorRgba8);
    roughness8_.push_back(desc.roughness8);
    metallic8_.push_back(desc.metallic8);
    matTypes_.push_back(desc.matType);
    flags_.push_back(desc.flags);
    dirtyTransform_.push_back(1);
    dirtyGpu_.push_back(1);
    names_.push_back(desc.name);

    if (resolvedKind == EntityKind::Instance) {
        instanceParams_[id.raw] = desc.instanceParams;
    } else if (resolvedKind == EntityKind::Symmetry) {
        symmetryParams_[id.raw] = desc.symmetryParams;
    } else if (resolvedKind == EntityKind::Cloner) {
        clonerParams_[id.raw] = desc.clonerParams;
    } else if (resolvedKind == EntityKind::Light) {
        lightParams_[id.raw] = desc.lightParams;
        ++lightRevision_;
    } else if (resolvedKind == EntityKind::Spline) {
        splineData_[id.raw] = desc.splineData;
        ++cadGeneratorRevision_;
    } else if (resolvedKind == EntityKind::Extrude) {
        extrudeParams_[id.raw] = desc.extrudeParams;
        ++cadGeneratorRevision_;
    } else if (resolvedKind == EntityKind::Lathe) {
        latheParams_[id.raw] = desc.latheParams;
        ++cadGeneratorRevision_;
    } else if (resolvedKind == EntityKind::Sweep) {
        sweepParams_[id.raw] = desc.sweepParams;
        ++cadGeneratorRevision_;
    } else if (resolvedKind == EntityKind::Boolean) {
        booleanParams_[id.raw] = desc.booleanParams;
        ++cadGeneratorRevision_;
    }

    if (desc.flags & kEntitySelected) {
        ++selectedCount_;
        primarySelected_ = id;
    }

    guidMap_.emplace(guid, id);
    depthOrderDirty_      = true;
    allTransformsDirty_   = true;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    ++transformRevision_;
    return id;
}

EntityId SceneStore::createEntityWithUndo(const EntityCreateDesc& desc, const std::string& label) {
    const EntityId id = createEntity(desc);
    HistoryEntry h{};
    h.label = label;
    h.ops.push_back(HistoryEntityCreateOp{snapshotEntity(id)});
    commitHistory(std::move(h));
    return id;
}

void SceneStore::destroyEntity(EntityId id) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;

    guidMap_.erase(guids_[slot]);
    instanceParams_.erase(id.raw);
    symmetryParams_.erase(id.raw);
    clonerParams_.erase(id.raw);
    if (lightParams_.erase(id.raw) > 0) ++lightRevision_;
    if (splineData_.erase(id.raw) > 0 || extrudeParams_.erase(id.raw) > 0 ||
        latheParams_.erase(id.raw) > 0 || sweepParams_.erase(id.raw) > 0 ||
        booleanParams_.erase(id.raw) > 0) {
        ++cadGeneratorRevision_;
    }

    if (flags_[slot] & kEntitySelected) {
        if (selectedCount_ > 0) --selectedCount_;
    }
    if (primarySelected_ == id) primarySelected_ = EntityId::invalid();
    if (hovered_ == id) hovered_ = EntityId::invalid();

    const u32 last = static_cast<u32>(entityIds_.size()) - 1u;
    // Detach any children referencing slot (reparent to root preserving their world transform!)
    for (u32 i = 0; i <= last; ++i) {
        if (parentSlots_[i] == slot) {
            parentSlots_[i]     = kInvalidU32;
            localTransforms_[i] = worldTransforms_[i];
        }
    }

    if (slot != last) {
        // Fix up children pointing to `last` before swap-pop
        for (u32 i = 0; i <= last; ++i) {
            if (parentSlots_[i] == last) parentSlots_[i] = slot;
        }
        const EntityId movedId = entityIds_[last];
        entityIds_[slot]       = movedId;
        guids_[slot]           = guids_[last];
        kinds_[slot]           = kinds_[last];
        parentSlots_[slot]     = parentSlots_[last];
        depths_[slot]          = depths_[last];
        localTransforms_[slot] = localTransforms_[last];
        localPivots_[slot]     = localPivots_[last];
        worldTransforms_[slot] = worldTransforms_[last];
        localSpheres_[slot]    = localSpheres_[last];
        meshIndices_[slot]     = meshIndices_[last];
        materialIds_[slot]     = materialIds_[last];
        colorRgba8_[slot]      = colorRgba8_[last];
        roughness8_[slot]      = roughness8_[last];
        metallic8_[slot]       = metallic8_[last];
        matTypes_[slot]        = matTypes_[last];
        flags_[slot]           = flags_[last];
        dirtyTransform_[slot]  = 1;
        dirtyGpu_[slot]        = 1;
        names_[slot]           = std::move(names_[last]);
        handles_.updateDense(movedId, slot);
    }

    entityIds_.pop_back();
    guids_.pop_back();
    kinds_.pop_back();
    parentSlots_.pop_back();
    depths_.pop_back();
    localTransforms_.pop_back();
    localPivots_.pop_back();
    worldTransforms_.pop_back();
    localSpheres_.pop_back();
    meshIndices_.pop_back();
    materialIds_.pop_back();
    colorRgba8_.pop_back();
    roughness8_.pop_back();
    metallic8_.pop_back();
    matTypes_.pop_back();
    flags_.pop_back();
    dirtyTransform_.pop_back();
    dirtyGpu_.pop_back();
    names_.pop_back();

    handles_.free(id);
    if (!primarySelected_.isValid() && selectedCount_ > 0) {
        for (u32 i = 0; i < count(); ++i) {
            if (flags_[i] & kEntitySelected) { primarySelected_ = entityIds_[i]; break; }
        }
    }
    depthOrderDirty_      = true;
    allTransformsDirty_   = true;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    ++transformRevision_;
    ++visibilityRevision_;
}

void SceneStore::markDirtySlot(u32 denseSlot) {
    if (!dirtyGpu_[denseSlot]) {
        dirtyGpu_[denseSlot] = 1;
        dirtyGpuList_.push_back(denseSlot);
    }
}

void SceneStore::setLocalTransform(EntityId id, const Mat4d& local) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    localTransforms_[slot] = local;
    if (!dirtyTransform_[slot]) {
        dirtyTransform_[slot] = 1;
        dirtyTransformList_.push_back(slot);
    }
    markDirtySlot(slot);
    if (kinds_[slot] == EntityKind::Light) ++lightRevision_;
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    ++transformRevision_;
}

void SceneStore::setLocalPivot(EntityId id, const Mat4d& pivot) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    localPivots_[slot] = pivot;
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    ++transformRevision_;
}

void SceneStore::setName(EntityId id, std::string name) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    names_[slot] = std::move(name);
    ++structureRevision_;
}

void SceneStore::setColor(EntityId id, u32 rgba8) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    colorRgba8_[slot] = rgba8;
    markDirtySlot(slot);
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    ++materialRevision_;
}

void SceneStore::setEntityMaterial(EntityId id, u32 materialId) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    materialIds_[slot] = materialId;
    if (materialId < materials_.size()) {
        colorRgba8_[slot] = materials_[materialId].previewRgba8();
    }
    markDirtySlot(slot);
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    ++materialRevision_;
}

void SceneStore::setMeshIndex(EntityId id, u32 meshIndex, BoundingSphere4f localSphere) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    meshIndices_[slot]  = meshIndex;
    localSpheres_[slot] = localSphere;
    markDirtySlot(slot);
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    ++structureRevision_;
}

void SceneStore::setVisible(EntityId id, bool visible) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const bool was = (flags_[slot] & kEntityVisible) != 0;
    if (was == visible) return;
    if (visible) flags_[slot] |= kEntityVisible;
    else flags_[slot] &= static_cast<u8>(~kEntityVisible);
    markDirtySlot(slot);
    if (kinds_[slot] == EntityKind::Light) ++lightRevision_;
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    ++visibilityRevision_;
}

void SceneStore::setEnabled(EntityId id, bool enabled) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const bool was = (flags_[slot] & kEntityEnabled) != 0;
    if (was == enabled) return;
    if (enabled) flags_[slot] |= kEntityEnabled;
    else flags_[slot] &= static_cast<u8>(~kEntityEnabled);
    markDirtySlot(slot);
    if (kinds_[slot] == EntityKind::Light) ++lightRevision_;
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    if (hasCadGenerators()) ++cadGeneratorRevision_;
    ++visibilityRevision_;
    ++structureRevision_;
}

void SceneStore::setSelected(EntityId id, bool selected) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const bool was = (flags_[slot] & kEntitySelected) != 0;
    if (selected) {
        if (!was) ++selectedCount_;
        flags_[slot] |= kEntitySelected;
        primarySelected_ = id;
    } else {
        if (was && selectedCount_ > 0) --selectedCount_;
        flags_[slot] &= static_cast<u8>(~kEntitySelected);
        if (primarySelected_ == id) {
            primarySelected_ = EntityId::invalid();
            if (selectedCount_ > 0) {
                for (u32 i = 0; i < count(); ++i) {
                    if (flags_[i] & kEntitySelected) { primarySelected_ = entityIds_[i]; break; }
                }
            }
        }
    }
    markDirtySlot(slot);
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
}

void SceneStore::toggleSelected(EntityId id) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    setSelected(id, (flags_[slot] & kEntitySelected) == 0);
}

void SceneStore::setSelection(std::span<const EntityId> ids) {
    clearSelection();
    for (EntityId id : ids) {
        if (id.isValid() && isAlive(id)) setSelected(id, true);
    }
}

void SceneStore::setHovered(EntityId id) {
    if (hovered_ == id) return;
    if (hovered_.isValid()) {
        const u32 prev = handles_.toDense(hovered_);
        if (prev != kInvalidU32) {
            flags_[prev] &= static_cast<u8>(~kEntityHovered);
            markDirtySlot(prev);
        }
    }
    hovered_ = id;
    if (hovered_.isValid()) {
        const u32 cur = handles_.toDense(hovered_);
        if (cur != kInvalidU32) {
            flags_[cur] |= kEntityHovered;
            markDirtySlot(cur);
        }
    }
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
}

void SceneStore::clearSelection() {
    if (selectedCount_ == 0 && !primarySelected_.isValid()) return;
    const u32 n = count();
    for (u32 i = 0; i < n; ++i) {
        if (flags_[i] & kEntitySelected) {
            flags_[i] &= static_cast<u8>(~kEntitySelected);
            markDirtySlot(i);
        }
    }
    primarySelected_ = EntityId::invalid();
    selectedCount_ = 0;
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
}

void SceneStore::selectSingle(EntityId id) {
    if (selectedCount_ == 1 && primarySelected_ == id && id.isValid()) {
        const u32 s = handles_.toDense(id);
        if (s != kInvalidU32 && (flags_[s] & kEntitySelected)) return;
    }
    clearSelection();
    if (id.isValid()) setSelected(id, true);
}

// =============================================================================
// Undo-Aware Property Mutators & Generator Parameters
// =============================================================================

bool SceneStore::setNameWithUndo(EntityId id, std::string name) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return false;
    if (names_[slot] == name) return false;
    HistoryEntityMetaOp op{};
    op.entityGuid = guids_[slot];
    op.field      = EntityMetaField::Name;
    op.beforeStr  = names_[slot];
    op.afterStr   = name;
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
    HistoryEntityMetaOp op{};
    op.entityGuid = guids_[slot];
    op.field      = EntityMetaField::Visible;
    op.beforeBool = cur;
    op.afterBool  = visible;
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
    HistoryEntityMetaOp op{};
    op.entityGuid = guids_[slot];
    op.field      = EntityMetaField::Enabled;
    op.beforeBool = cur;
    op.afterBool  = enabled;
    setEnabled(id, enabled);
    HistoryEntry h{};
    h.label = enabled ? "Enable" : "Disable";
    h.ops.push_back(std::move(op));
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
        HistoryEntityMetaOp op{};
        op.entityGuid = guids_[slot];
        op.field      = EntityMetaField::MaterialId;
        op.beforeU32  = materialIds_[slot];
        op.afterU32   = materialId;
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

void SceneStore::setInstanceParams(EntityId id, const InstanceParams& p, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const InstanceParams before = instanceParams_.contains(id.raw) ? instanceParams_[id.raw] : InstanceParams{};
    kinds_[slot] = EntityKind::Instance;
    instanceParams_[id.raw] = p;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    if (recordUndo) {
        HistoryEntityMetaOp op{};
        op.entityGuid = guids_[slot];
        op.field      = EntityMetaField::InstanceParams;
        op.beforeInst = before;
        op.afterInst  = p;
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
    ++structureRevision_;
    if (recordUndo) {
        HistoryEntityMetaOp op{};
        op.entityGuid = guids_[slot];
        op.field      = EntityMetaField::SymmetryParams;
        op.beforeSym  = before;
        op.afterSym   = p;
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
    ++structureRevision_;
    if (recordUndo) {
        HistoryEntityMetaOp op{};
        op.entityGuid   = guids_[slot];
        op.field        = EntityMetaField::ClonerParams;
        op.beforeCloner = before;
        op.afterCloner  = p;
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
    ++structureRevision_;
    if (recordUndo) {
        HistoryEntityMetaOp op{};
        op.entityGuid  = guids_[slot];
        op.field       = EntityMetaField::LightParams;
        op.beforeLight = before;
        op.afterLight  = p;
        HistoryEntry h{"Edit Light", {std::move(op)}};
        commitHistory(std::move(h));
    }
}

void SceneStore::setSplineData(EntityId id, const SplineNodeData& d, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const SplineNodeData before = splineData_.contains(id.raw) ? splineData_[id.raw] : SplineNodeData{};
    kinds_[slot] = EntityKind::Spline;
    splineData_[id.raw] = d;
    localSpheres_[slot] = spline_edit::computeCageSphere(d.cage);
    fullGpuUploadPending_ = true;
    ++cadGeneratorRevision_;
    ++structureRevision_;
    if (recordUndo) {
        HistoryEntityMetaOp op{};
        op.entityGuid   = guids_[slot];
        op.field        = EntityMetaField::SplineData;
        op.beforeSpline = before;
        op.afterSpline  = d;
        HistoryEntry h{"Edit Spline", {std::move(op)}};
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
    ++structureRevision_;
    if (recordUndo) {
        HistoryEntityMetaOp op{};
        op.entityGuid    = guids_[slot];
        op.field         = EntityMetaField::ExtrudeParams;
        op.beforeExtrude = before;
        op.afterExtrude  = p;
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
    ++structureRevision_;
    if (recordUndo) {
        HistoryEntityMetaOp op{};
        op.entityGuid  = guids_[slot];
        op.field       = EntityMetaField::LatheParams;
        op.beforeLathe = before;
        op.afterLathe  = p;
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
    ++structureRevision_;
    if (recordUndo) {
        HistoryEntityMetaOp op{};
        op.entityGuid  = guids_[slot];
        op.field       = EntityMetaField::SweepParams;
        op.beforeSweep = before;
        op.afterSweep  = p;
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
    ++structureRevision_;
    if (recordUndo) {
        HistoryEntityMetaOp op{};
        op.entityGuid    = guids_[slot];
        op.field         = EntityMetaField::BooleanParams;
        op.beforeBoolean = before;
        op.afterBoolean  = p;
        HistoryEntry h{"Edit Boolean", {std::move(op)}};
        commitHistory(std::move(h));
    }
}

// =============================================================================
// Hierarchy, Snapshots, Group, Ungroup, Duplicate, Delete, Rescale, AutoPivot
// =============================================================================

EntityId SceneStore::parentOf(EntityId id) const {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return EntityId::invalid();
    const u32 p = parentSlots_[slot];
    return (p != kInvalidU32 && p < entityIds_.size()) ? entityIds_[p] : EntityId::invalid();
}

std::vector<EntityId> SceneStore::childrenOf(EntityId id) const {
    std::vector<EntityId> out;
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return out;
    const u32 n = count();
    for (u32 i = 0; i < n; ++i) {
        if (parentSlots_[i] == slot) out.push_back(entityIds_[i]);
    }
    return out;
}

std::vector<EntityId> SceneStore::subtreeOf(EntityId root) const {
    std::vector<EntityId> out;
    if (!isAlive(root)) return out;
    std::unordered_set<u32> seen;
    auto visit = [&](auto& self, EntityId id) -> void {
        if (!isAlive(id) || !seen.insert(id.raw).second) return;
        out.push_back(id);
        for (EntityId c : childrenOf(id)) self(self, c);
    };
    visit(visit, root);
    return out;
}

bool SceneStore::isAncestorOf(EntityId candidateAncestor, EntityId node) const {
    if (!candidateAncestor.isValid() || !node.isValid()) return false;
    if (!isAlive(candidateAncestor) || !isAlive(node)) return false;
    if (candidateAncestor == node) return true;
    const u32 ancSlot = handles_.toDense(candidateAncestor);
    u32 cur = parentSlots_[handles_.toDense(node)];
    u32 guard = 0;
    while (cur != kInvalidU32 && cur < entityIds_.size() && guard++ < 512) {
        if (cur == ancSlot) return true;
        cur = parentSlots_[cur];
    }
    return false;
}

EntitySnapshot SceneStore::snapshotEntity(EntityId id) const {
    EntitySnapshot snap{};
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return snap;
    snap.guid        = guids_[slot];
    snap.parentGuid  = (parentSlots_[slot] != kInvalidU32 && parentSlots_[slot] < guids_.size())
                           ? guids_[parentSlots_[slot]]
                           : Guid128{};
    snap.name        = names_[slot];
    snap.kind        = kinds_[slot];
    snap.local       = localTransforms_[slot];
    snap.pivot       = localPivots_[slot];
    snap.meshIndex   = meshIndices_[slot];
    snap.materialId  = materialIds_[slot];
    snap.localSphere = localSpheres_[slot];
    snap.colorRgba8  = colorRgba8_[slot];
    snap.roughness8  = roughness8_[slot];
    snap.metallic8   = metallic8_[slot];
    snap.matType     = matTypes_[slot];
    snap.flags       = flags_[slot];
    if (auto it = instanceParams_.find(id.raw); it != instanceParams_.end()) {
        snap.hasInstance = true; snap.instanceParams = it->second;
    }
    if (auto it = symmetryParams_.find(id.raw); it != symmetryParams_.end()) {
        snap.hasSymmetry = true; snap.symmetryParams = it->second;
    }
    if (auto it = clonerParams_.find(id.raw); it != clonerParams_.end()) {
        snap.hasCloner = true; snap.clonerParams = it->second;
    }
    if (auto it = lightParams_.find(id.raw); it != lightParams_.end()) {
        snap.hasLight = true; snap.lightParams = it->second;
    }
    if (auto it = splineData_.find(id.raw); it != splineData_.end()) {
        snap.hasSpline = true; snap.splineData = it->second;
    }
    if (auto it = extrudeParams_.find(id.raw); it != extrudeParams_.end()) {
        snap.hasExtrude = true; snap.extrudeParams = it->second;
    }
    if (auto it = latheParams_.find(id.raw); it != latheParams_.end()) {
        snap.hasLathe = true; snap.latheParams = it->second;
    }
    if (auto it = sweepParams_.find(id.raw); it != sweepParams_.end()) {
        snap.hasSweep = true; snap.sweepParams = it->second;
    }
    if (auto it = booleanParams_.find(id.raw); it != booleanParams_.end()) {
        snap.hasBoolean = true; snap.booleanParams = it->second;
    }
    return snap;
}

EntityId SceneStore::restoreEntitySnapshot(const EntitySnapshot& snap) {
    EntityCreateDesc d{};
    d.guid        = snap.guid;
    d.name        = snap.name;
    d.kind        = snap.kind;
    d.parent      = snap.parentGuid.isValid() ? findByGuid(snap.parentGuid) : EntityId::invalid();
    d.local       = snap.local;
    d.pivot       = snap.pivot;
    d.meshIndex   = snap.meshIndex;
    d.materialId  = snap.materialId;
    d.localSphere = snap.localSphere;
    d.colorRgba8  = snap.colorRgba8;
    d.roughness8  = snap.roughness8;
    d.metallic8   = snap.metallic8;
    d.matType     = snap.matType;
    d.flags       = static_cast<u8>(snap.flags & ~kEntityHovered);
    if (snap.hasInstance) d.instanceParams = snap.instanceParams;
    if (snap.hasSymmetry) d.symmetryParams = snap.symmetryParams;
    if (snap.hasCloner)   d.clonerParams   = snap.clonerParams;
    if (snap.hasLight)    d.lightParams    = snap.lightParams;
    if (snap.hasSpline)   d.splineData     = snap.splineData;
    if (snap.hasExtrude)  d.extrudeParams  = snap.extrudeParams;
    if (snap.hasLathe)    d.latheParams    = snap.latheParams;
    if (snap.hasSweep)    d.sweepParams    = snap.sweepParams;
    if (snap.hasBoolean)  d.booleanParams  = snap.booleanParams;
    return createEntity(d);
}

bool SceneStore::reparentEntity(EntityId id, EntityId newParent, bool preserveWorldFrame, bool recordUndo) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return false;
    if (newParent.isValid()) {
        if (!isAlive(newParent)) return false;
        if (id == newParent || isAncestorOf(id, newParent)) return false; // Strict cycle rejection!
    }

    const u32 oldParentSlot = parentSlots_[slot];
    const u32 newParentSlot = newParent.isValid() ? handles_.toDense(newParent) : kInvalidU32;
    if (oldParentSlot == newParentSlot) return false;

    const Guid128 entityGuid    = guids_[slot];
    const Guid128 oldParentGuid = (oldParentSlot != kInvalidU32) ? guids_[oldParentSlot] : Guid128{};
    const Guid128 newParentGuid = (newParentSlot != kInvalidU32) ? guids_[newParentSlot] : Guid128{};
    const Mat4d   beforeLocal   = localTransforms_[slot];
    const Mat4d   oldWorld      = worldTransforms_[slot];

    Mat4d afterLocal = beforeLocal;
    if (preserveWorldFrame) {
        if (newParentSlot != kInvalidU32) {
            afterLocal = Mat4d::mulAffine(Mat4d::inverseAffine(worldTransforms_[newParentSlot]), oldWorld);
        } else {
            afterLocal = oldWorld;
        }
    }

    parentSlots_[slot]     = newParentSlot;
    localTransforms_[slot] = afterLocal;
    worldTransforms_[slot] = (newParentSlot != kInvalidU32)
                                 ? Mat4d::mulAffine(worldTransforms_[newParentSlot], afterLocal)
                                 : afterLocal;
    depthOrderDirty_      = true;
    allTransformsDirty_   = true;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    ++transformRevision_;

    if (recordUndo) {
        HistoryEntry h{};
        h.label = "Reparent";
        h.ops.push_back(HistoryReparentOp{entityGuid, oldParentGuid, newParentGuid, beforeLocal, afterLocal});
        commitHistory(std::move(h));
    }
    return true;
}

EntityId SceneStore::groupSelected(const std::string& name, bool recordUndo) {
    const auto roots = selectedRoots();
    if (roots.empty()) return EntityId::invalid();

    // Group inherits first selected root's parent and centers at centroid of selected roots' world pivots
    const u32 firstSlot = handles_.toDense(roots[0]);
    const EntityId groupParent = parentOf(roots[0]);
    Vec3d centroid{0.0, 0.0, 0.0};
    for (EntityId r : roots) {
        const u32 s = handles_.toDense(r);
        const Mat4d pw = Mat4d::mulAffine(worldTransforms_[s], localPivots_[s]);
        centroid = centroid + pw.translationVec();
    }
    centroid = centroid * (1.0 / static_cast<f64>(roots.size()));

    Mat4d groupWorld = Mat4d::translation(centroid);
    Mat4d groupLocal = groupWorld;
    if (groupParent.isValid()) {
        const u32 pSlot = handles_.toDense(groupParent);
        groupLocal = Mat4d::mulAffine(Mat4d::inverseAffine(worldTransforms_[pSlot]), groupWorld);
    }

    EntityCreateDesc gd{};
    gd.name   = name;
    gd.kind   = EntityKind::Group;
    gd.parent = groupParent;
    gd.local  = groupLocal;
    gd.flags  = kEntityVisible | kEntityEnabled;
    const EntityId groupId = createEntity(gd);
    const u32 gSlot = handles_.toDense(groupId);
    worldTransforms_[gSlot] = groupWorld;

    HistoryEntry hist{};
    hist.label = "Group";
    if (recordUndo) {
        hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(groupId)});
    }

    const Guid128 groupGuid = guids_[gSlot];
    const Mat4d invGroupWorld = Mat4d::inverseAffine(groupWorld);
    for (EntityId r : roots) {
        const u32 rs = handles_.toDense(r);
        const Guid128 rGuid = guids_[rs];
        const Guid128 oldPGuid = (parentSlots_[rs] != kInvalidU32) ? guids_[parentSlots_[rs]] : Guid128{};
        const Mat4d beforeLocal = localTransforms_[rs];
        const Mat4d afterLocal  = Mat4d::mulAffine(invGroupWorld, worldTransforms_[rs]);
        parentSlots_[rs]     = gSlot;
        localTransforms_[rs] = afterLocal;
        if (recordUndo) {
            hist.ops.push_back(HistoryReparentOp{rGuid, oldPGuid, groupGuid, beforeLocal, afterLocal});
        }
    }

    (void)firstSlot;
    depthOrderDirty_      = true;
    allTransformsDirty_   = true;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    ++transformRevision_;

    if (recordUndo) commitHistory(std::move(hist));
    selectSingle(groupId);
    return groupId;
}

u32 SceneStore::ungroupSelected(bool recordUndo) {
    const auto roots = selectedRoots();
    if (roots.empty()) return 0;

    HistoryEntry hist{};
    hist.label = "Ungroup";
    std::vector<EntityId> lifted;
    u32 ungroupedCount = 0;

    for (EntityId gid : roots) {
        if (!isAlive(gid)) continue;
        const u32 gSlot = handles_.toDense(gid);
        if (kinds_[gSlot] != EntityKind::Group) continue;

        const EntityId grandParent = parentOf(gid);
        const Guid128  gGuid       = guids_[gSlot];
        const Guid128  gpGuid      = grandParent.isValid() ? guids_[handles_.toDense(grandParent)] : Guid128{};
        const Mat4d    invGpWorld  = grandParent.isValid()
                                         ? Mat4d::inverseAffine(worldTransforms_[handles_.toDense(grandParent)])
                                         : Mat4d::identity();

        const auto kids = childrenOf(gid);
        for (EntityId child : kids) {
            const u32 cs = handles_.toDense(child);
            const Guid128 cGuid = guids_[cs];
            const Mat4d beforeLocal = localTransforms_[cs];
            const Mat4d afterLocal  = grandParent.isValid()
                                          ? Mat4d::mulAffine(invGpWorld, worldTransforms_[cs])
                                          : worldTransforms_[cs];
            parentSlots_[cs]     = grandParent.isValid() ? handles_.toDense(grandParent) : kInvalidU32;
            localTransforms_[cs] = afterLocal;
            lifted.push_back(child);
            if (recordUndo) {
                hist.ops.push_back(HistoryReparentOp{cGuid, gGuid, gpGuid, beforeLocal, afterLocal});
            }
        }

        if (recordUndo) {
            EntitySnapshot gSnap = snapshotEntity(gid);
            gSnap.flags &= static_cast<u8>(~kEntitySelected);
            hist.ops.push_back(HistoryEntityDeleteOp{std::move(gSnap), {}});
        }
        destroyEntity(gid);
        ++ungroupedCount;
    }

    if (ungroupedCount > 0) {
        depthOrderDirty_      = true;
        allTransformsDirty_   = true;
        fullGpuUploadPending_ = true;
        if (recordUndo && !hist.ops.empty()) commitHistory(std::move(hist));
        if (!lifted.empty()) setSelection(lifted);
    }
    return ungroupedCount;
}

std::vector<EntityId> SceneStore::duplicateEntities(std::span<const EntityId> rootIds, bool recordUndo) {
    std::vector<EntityId> newRoots;
    if (rootIds.empty()) return newRoots;

    // Collect full subtrees in parent-before-child order
    std::vector<EntitySnapshot> snaps;
    std::unordered_set<u32> visited;
    auto collect = [&](auto& self, EntityId id) -> void {
        if (!isAlive(id) || !visited.insert(id.raw).second) return;
        snaps.push_back(snapshotEntity(id));
        for (EntityId c : childrenOf(id)) self(self, c);
    };
    for (EntityId id : rootIds) collect(collect, id);
    if (snaps.empty()) return newRoots;

    std::unordered_map<Guid128, Guid128, Guid128Hash> remap;
    remap.reserve(snaps.size());
    for (const auto& s : snaps) remap.emplace(s.guid, allocateFreshGuid());

    std::unordered_set<Guid128, Guid128Hash> rootGuidSet;
    for (EntityId id : rootIds) {
        if (isAlive(id)) rootGuidSet.insert(guids_[handles_.toDense(id)]);
    }

    HistoryEntry hist{};
    hist.label = "Duplicate";

    for (const auto& orig : snaps) {
        EntitySnapshot copy = orig;
        copy.guid = remap[orig.guid];
        if (auto it = remap.find(orig.parentGuid); it != remap.end()) {
            copy.parentGuid = it->second;
        }
        if (copy.hasInstance && copy.instanceParams.sourceGuid.isValid()) {
            if (auto it = remap.find(copy.instanceParams.sourceGuid); it != remap.end()) {
                copy.instanceParams.sourceGuid = it->second;
            }
        }
        copy.flags &= static_cast<u8>(~(kEntitySelected | kEntityHovered));
        const EntityId nid = restoreEntitySnapshot(copy);
        if (nid.isValid()) {
            if (rootGuidSet.contains(orig.guid)) newRoots.push_back(nid);
            if (recordUndo) hist.ops.push_back(HistoryEntityCreateOp{copy});
        }
    }

    if (recordUndo && !hist.ops.empty()) commitHistory(std::move(hist));
    if (!newRoots.empty()) setSelection(newRoots);
    return newRoots;
}

bool SceneStore::deleteEntitiesWithUndo(std::span<const EntityId> ids, bool deleteSubtrees) {
    if (ids.empty()) return false;

    std::vector<EntityId> toDelete;
    std::unordered_set<u32> seen;
    if (deleteSubtrees) {
        // Post-order (children before parents) so Undo restores parents before children!
        auto collectPost = [&](auto& self, EntityId id) -> void {
            if (!isAlive(id) || !seen.insert(id.raw).second) return;
            for (EntityId c : childrenOf(id)) self(self, c);
            toDelete.push_back(id);
        };
        for (EntityId id : ids) collectPost(collectPost, id);
    } else {
        for (EntityId id : ids) {
            if (isAlive(id) && seen.insert(id.raw).second) toDelete.push_back(id);
        }
        // Sort deeper nodes first so parent-child restore order is clean
        std::sort(toDelete.begin(), toDelete.end(), [&](EntityId a, EntityId b) {
            return depths_[handles_.toDense(a)] > depths_[handles_.toDense(b)];
        });
    }

    if (toDelete.empty()) return false;

    HistoryEntry hist{};
    hist.label = "Delete";
    for (EntityId id : toDelete) {
        if (!isAlive(id)) continue;
        EntitySnapshot snap = snapshotEntity(id);
        snap.flags &= static_cast<u8>(~(kEntitySelected | kEntityHovered));
        std::vector<Guid128> detached;
        for (EntityId c : childrenOf(id)) {
            if (isAlive(c)) detached.push_back(guids_[handles_.toDense(c)]);
        }
        destroyEntity(id);
        hist.ops.push_back(HistoryEntityDeleteOp{std::move(snap), std::move(detached)});
    }
    if (!hist.ops.empty()) commitHistory(std::move(hist));
    return true;
}

bool SceneStore::rescaleSelectedOrScene(f64 factor, bool recordUndo) {
    if (!std::isfinite(factor) || factor <= 1e-9) return false;

    std::vector<EntityId> targets;
    const bool hasSelection = (selectedCount_ > 0);
    if (hasSelection) {
        targets = selectedRoots();
    } else {
        // Frame contract: with no selection, scale all roots about world origin and retain empty selection
        for (u32 i = 0; i < count(); ++i) {
            if (parentSlots_[i] == kInvalidU32) targets.push_back(entityIds_[i]);
        }
    }
    if (targets.empty()) return false;

    TransformDeltaEntry delta{};
    delta.items.reserve(targets.size());
    const Mat4d sMat = Mat4d::scale({factor, factor, factor});

    for (EntityId id : targets) {
        const u32 slot = handles_.toDense(id);
        const Mat4d beforeLocal = localTransforms_[slot];
        const Mat4d beforeWorld = worldTransforms_[slot];
        Mat4d afterWorld = beforeWorld;

        if (hasSelection) {
            // Scale about each selected root's world pivot
            const Vec3d pivotW = Mat4d::mulAffine(beforeWorld, localPivots_[slot]).translationVec();
            const Mat4d deltaW = Mat4d::mulAffine(Mat4d::translation(pivotW),
                                                  Mat4d::mulAffine(sMat, Mat4d::translation(-pivotW)));
            afterWorld = Mat4d::mulAffine(deltaW, beforeWorld);
        } else {
            // Scale all roots about world origin (0, 0, 0)
            afterWorld = Mat4d::mulAffine(sMat, beforeWorld);
        }

        const u32 pSlot = parentSlots_[slot];
        const Mat4d afterLocal = (pSlot != kInvalidU32)
                                     ? Mat4d::mulAffine(Mat4d::inverseAffine(worldTransforms_[pSlot]), afterWorld)
                                     : afterWorld;

        setLocalTransform(id, afterLocal);
        delta.items.push_back({id, beforeLocal, afterLocal, localPivots_[slot], localPivots_[slot], false, guids_[slot]});
    }

    if (recordUndo && !delta.items.empty()) {
        HistoryEntry h{};
        h.label = (factor > 1.0) ? "Rescale x10" : "Rescale /10";
        h.ops.push_back(std::move(delta));
        commitHistory(std::move(h));
    }
    return true;
}

bool SceneStore::autoPivotSelected(bool recordUndo) {
    const auto roots = selectedRoots();
    if (roots.empty()) return false;

    TransformDeltaEntry delta{};
    delta.items.reserve(roots.size());

    for (EntityId id : roots) {
        const u32 slot = handles_.toDense(id);
        const Mat4d beforePivot = localPivots_[slot];
        const auto& ls = localSpheres_[slot];
        // Frame contract: Auto Pivot selects farthest corner of local geometry bounds without moving geometry!
        const Vec3d curP = beforePivot.translationVec();
        const f64 r = std::max(static_cast<f64>(ls.r), 0.5);
        const Vec3d corners[2] = {
            {static_cast<f64>(ls.x) - r, static_cast<f64>(ls.y) - r, static_cast<f64>(ls.z) - r},
            {static_cast<f64>(ls.x) + r, static_cast<f64>(ls.y) + r, static_cast<f64>(ls.z) + r}
        };
        const f64 d0 = length(corners[0] - curP);
        const f64 d1 = length(corners[1] - curP);
        const Vec3d chosen = (d0 >= d1) ? corners[0] : corners[1];
        const Mat4d afterPivot = Mat4d::translation(chosen);
        if (mat4dAlmostEqual(beforePivot, afterPivot)) continue;

        setLocalPivot(id, afterPivot);
        delta.items.push_back({id, localTransforms_[slot], localTransforms_[slot], beforePivot, afterPivot, true, guids_[slot]});
    }

    if (delta.items.empty()) return false;
    if (recordUndo) {
        HistoryEntry h{};
        h.label = "Auto Pivot";
        h.ops.push_back(std::move(delta));
        commitHistory(std::move(h));
    }
    return true;
}

std::vector<EntityId> SceneStore::bakeGeneratorToEntities(EntityId genId, bool recordUndo) {
    std::vector<EntityId> baked;
    if (!isAlive(genId)) return baked;
    const u32 gSlot = handles_.toDense(genId);
    const EntityKind k = kinds_[gSlot];

    // Direct CAD surface generator bake (Extrude / Lathe / Sweep / Boolean / SplinePatch) -> standalone Mesh in 1 Undo!
    if ((k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
         k == EntityKind::Boolean || k == EntityKind::Spline) &&
        meshIndices_[gSlot] != kInvalidU32) {
        const EntityId genParent = parentOf(genId);
        const std::string baseName = names_[gSlot].empty() ? "Baked" : names_[gSlot];
        EntityCreateDesc md{};
        md.name        = baseName + "_Editable";
        md.kind        = EntityKind::Mesh;
        md.parent      = genParent;
        md.local       = localTransforms_[gSlot];
        md.pivot       = localPivots_[gSlot];
        md.meshIndex   = meshIndices_[gSlot];
        md.materialId  = materialIds_[gSlot];
        md.localSphere = localSpheres_[gSlot];
        md.colorRgba8  = colorRgba8_[gSlot];
        md.roughness8  = roughness8_[gSlot];
        md.metallic8   = metallic8_[gSlot];
        md.matType     = matTypes_[gSlot];
        md.flags       = kEntityVisible | kEntityEnabled;
        const EntityId eid = createEntity(md);
        baked.push_back(eid);

        HistoryEntry hist{};
        hist.label = "Make Editable";
        if (recordUndo) hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(eid)});

        const bool wasEnabled = (flags_[gSlot] & kEntityEnabled) != 0;
        if (wasEnabled) {
            setEnabled(genId, false);
            if (recordUndo) {
                HistoryEntityMetaOp mop{};
                mop.entityGuid = guids_[gSlot];
                mop.field      = EntityMetaField::Enabled;
                mop.beforeBool = true;
                mop.afterBool  = false;
                hist.ops.push_back(std::move(mop));
            }
        }
        if (recordUndo && !hist.ops.empty()) commitHistory(std::move(hist));
        setSelection(baked);
        return baked;
    }

    if (k != EntityKind::Instance && k != EntityKind::Symmetry && k != EntityKind::Cloner) return baked;

    std::vector<EvaluatedOccurrence> occs;
    collectGeneratorOccurrencesFor(genId, occs, 0);
    if (occs.empty()) return baked;

    const EntityId genParent = parentOf(genId);
    const Mat4d invParentW = genParent.isValid()
                                 ? Mat4d::inverseAffine(worldTransforms_[handles_.toDense(genParent)])
                                 : Mat4d::identity();
    const std::string baseName = names_[gSlot].empty() ? "Baked" : names_[gSlot];

    HistoryEntry hist{};
    hist.label = "Make Editable";

    // Create a Group container for multiple occurrences, or direct mesh for single occurrence
    EntityId containerParent = genParent;
    Mat4d invContainerW = invParentW;
    if (occs.size() > 1) {
        EntityCreateDesc gd{};
        gd.name   = baseName + "_Baked";
        gd.kind   = EntityKind::Group;
        gd.parent = genParent;
        gd.local  = localTransforms_[gSlot];
        gd.flags  = kEntityVisible | kEntityEnabled;
        containerParent = createEntity(gd);
        worldTransforms_[handles_.toDense(containerParent)] = worldTransforms_[gSlot];
        invContainerW = Mat4d::inverseAffine(worldTransforms_[gSlot]);
        baked.push_back(containerParent);
        if (recordUndo) hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(containerParent)});
    }

    for (size_t i = 0; i < occs.size(); ++i) {
        const auto& occ = occs[i];
        EntityCreateDesc md{};
        md.name        = baseName + "_" + std::to_string(i + 1);
        md.kind        = EntityKind::Mesh;
        md.parent      = containerParent;
        md.local       = Mat4d::mulAffine(invContainerW, occ.world);
        md.meshIndex   = occ.meshIndex;
        md.materialId  = occ.materialId;
        md.localSphere = occ.localSphere;
        md.colorRgba8  = occ.colorRgba8;
        md.roughness8  = occ.roughness8;
        md.metallic8   = occ.metallic8;
        md.matType     = occ.matType;
        md.flags       = kEntityVisible | kEntityEnabled;
        const EntityId eid = createEntity(md);
        if (occs.size() == 1) baked.push_back(eid);
        if (recordUndo) hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(eid)});
    }

    // Disable original generator so occurrences don't double-render (Undo re-enables it!)
    const bool wasEnabled = (flags_[gSlot] & kEntityEnabled) != 0;
    if (wasEnabled) {
        setEnabled(genId, false);
        if (recordUndo) {
            HistoryEntityMetaOp mop{};
            mop.entityGuid = guids_[gSlot];
            mop.field      = EntityMetaField::Enabled;
            mop.beforeBool = true;
            mop.afterBool  = false;
            hist.ops.push_back(std::move(mop));
        }
    }

    if (recordUndo && !hist.ops.empty()) commitHistory(std::move(hist));
    if (!baked.empty()) setSelection(baked);
    return baked;
}

// =============================================================================
// Unified Chronological Undo / Redo Engine
// =============================================================================

void SceneStore::clearHistory() {
    undoStack_.clear();
    redoStack_.clear();
    historyBytes_ = 0;
}

void SceneStore::commitTransformDelta(TransformDeltaEntry&& entry) {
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
    for (const auto& e : redoStack_) historyBytes_ -= std::min(historyBytes_, e.approxBytes());
    redoStack_.clear();
    historyBytes_ += entry.approxBytes();
    undoStack_.push_back(std::move(entry));
    while (historyBytes_ > kMaxHistoryBytes && undoStack_.size() > 1) {
        historyBytes_ -= std::min(historyBytes_, undoStack_.front().approxBytes());
        undoStack_.erase(undoStack_.begin());
    }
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
                    for (const Guid128& cGuid : item.detachedChildren) {
                        EntityId cid = findByGuid(cGuid);
                        if (cid.isValid() && !isAncestorOf(cid, restored)) {
                            const u32 cs = handles_.toDense(cid);
                            parentSlots_[cs] = rSlot;
                            // Restore local transform relative to restored parent
                            localTransforms_[cs] = Mat4d::mulAffine(Mat4d::inverseAffine(worldTransforms_[rSlot]), worldTransforms_[cs]);
                        }
                    }
                    depthOrderDirty_      = true;
                    allTransformsDirty_   = true;
                    fullGpuUploadPending_ = true;
                }
            } else {
                EntityId id = findByGuid(item.snap.guid);
                if (id.isValid()) destroyEntity(id);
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
            case EntityMetaField::Name:           setName(id, isUndo ? item.beforeStr : item.afterStr); break;
            case EntityMetaField::Visible:        setVisible(id, isUndo ? item.beforeBool : item.afterBool); break;
            case EntityMetaField::Enabled:        setEnabled(id, isUndo ? item.beforeBool : item.afterBool); break;
            case EntityMetaField::MaterialId:     setEntityMaterial(id, isUndo ? item.beforeU32 : item.afterU32); break;
            case EntityMetaField::Color:          setColor(id, isUndo ? item.beforeU32 : item.afterU32); break;
            case EntityMetaField::MeshIndex:      setMeshIndex(id, isUndo ? item.beforeU32 : item.afterU32, isUndo ? item.beforeSphere : item.afterSphere); break;
            case EntityMetaField::InstanceParams: setInstanceParams(id, isUndo ? item.beforeInst : item.afterInst, false); break;
            case EntityMetaField::SymmetryParams: setSymmetryParams(id, isUndo ? item.beforeSym : item.afterSym, false); break;
            case EntityMetaField::ClonerParams:   setClonerParams(id, isUndo ? item.beforeCloner : item.afterCloner, false); break;
            case EntityMetaField::LightParams:    setLightParams(id, isUndo ? item.beforeLight : item.afterLight, false); break;
            case EntityMetaField::SplineData:     setSplineData(id, isUndo ? item.beforeSpline : item.afterSpline, false); break;
            case EntityMetaField::ExtrudeParams:  setExtrudeParams(id, isUndo ? item.beforeExtrude : item.afterExtrude, false); break;
            case EntityMetaField::LatheParams:    setLatheParams(id, isUndo ? item.beforeLathe : item.afterLathe, false); break;
            case EntityMetaField::SweepParams:    setSweepParams(id, isUndo ? item.beforeSweep : item.afterSweep, false); break;
            case EntityMetaField::BooleanParams:  setBooleanParams(id, isUndo ? item.beforeBoolean : item.afterBoolean, false); break;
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
                    addMaterial(item.afterMat);
                }
            } else {
                updateMaterial(item.materialIndex, isUndo ? item.beforeMat : item.afterMat);
            }
        } else if constexpr (std::is_same_v<T, HistoryCustomOp>) {
            if (isUndo) { if (item.undoFn) item.undoFn(); }
            else        { if (item.redoFn) item.redoFn(); }
        }
    }, op);
}

bool SceneStore::undo() {
    if (undoStack_.empty()) return false;
    HistoryEntry entry = std::move(undoStack_.back());
    undoStack_.pop_back();
    for (auto it = entry.ops.rbegin(); it != entry.ops.rend(); ++it) {
        applyHistoryOp(*it, true);
    }
    redoStack_.push_back(std::move(entry));
    return true;
}

bool SceneStore::redo() {
    if (redoStack_.empty()) return false;
    HistoryEntry entry = std::move(redoStack_.back());
    redoStack_.pop_back();
    for (const auto& op : entry.ops) {
        applyHistoryOp(op, false);
    }
    undoStack_.push_back(std::move(entry));
    return true;
}

// =============================================================================
// Selection Queries
// =============================================================================

std::vector<EntityId> SceneStore::selectedEntities() const {
    std::vector<EntityId> out;
    if (selectedCount_ == 0) return out;
    out.reserve(selectedCount_);
    const u32 n = count();
    for (u32 i = 0; i < n; ++i) {
        if (flags_[i] & kEntitySelected) out.push_back(entityIds_[i]);
    }
    return out;
}

std::vector<EntityId> SceneStore::selectedRoots() const {
    std::vector<EntityId> out;
    if (selectedCount_ == 0) return out;
    out.reserve(selectedCount_);
    const u32 n = count();
    for (u32 i = 0; i < n; ++i) {
        if (!(flags_[i] & kEntitySelected)) continue;
        bool ancestorSelected = false;
        u32 p = parentSlots_[i];
        u32 guard = 0;
        while (p != kInvalidU32 && p < n && guard++ < 512) {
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

EntityId SceneStore::findByGuid(Guid128 guid) const {
    auto it = guidMap_.find(guid);
    return it != guidMap_.end() ? it->second : EntityId::invalid();
}

// =============================================================================
// Parallel Hierarchy Evaluation
// =============================================================================

void SceneStore::rebuildDepthOrder() {
    const u32 n = count();
    depthOrder_.resize(n);
    levelOffsets_.clear();
    if (n == 0) {
        depthOrderDirty_ = false;
        return;
    }

    u16 maxDepth = 0;
    for (u32 i = 0; i < n; ++i) {
        u16 d = 0;
        u32 p = parentSlots_[i];
        while (p != kInvalidU32 && p < n && d < 512) {
            ++d;
            p = parentSlots_[p];
        }
        depths_[i] = d;
        if (d > maxDepth) maxDepth = d;
    }

    std::vector<u32> counts(static_cast<size_t>(maxDepth) + 1u, 0u);
    for (u32 i = 0; i < n; ++i) ++counts[depths_[i]];

    levelOffsets_.resize(static_cast<size_t>(maxDepth) + 2u, 0u);
    for (size_t d = 0; d < counts.size(); ++d) {
        levelOffsets_[d + 1] = levelOffsets_[d] + counts[d];
    }

    std::vector<u32> cursor = levelOffsets_;
    for (u32 i = 0; i < n; ++i) {
        const u16 d = depths_[i];
        depthOrder_[cursor[d]++] = i;
    }

    depthOrderDirty_ = false;
}

u32 SceneStore::evaluateHierarchy(JobSystem& jobs) {
    const u32 n = count();
    if (n == 0) return 0;

    if (depthOrderDirty_) rebuildDepthOrder();

    if (!allTransformsDirty_ && dirtyTransformList_.empty()) {
        return 0;
    }

    const bool doFull = allTransformsDirty_ || dirtyTransformList_.size() > (n / 8u);
    u32 updatedCount = 0;

    const size_t numLevels = levelOffsets_.size() > 1 ? levelOffsets_.size() - 1 : 0;
    if (doFull) {
        for (size_t lv = 0; lv < numLevels; ++lv) {
            const u32 begin = levelOffsets_[lv];
            const u32 end   = levelOffsets_[lv + 1];
            const u32 len   = end - begin;
            if (len == 0) continue;

            if (lv == 0) {
                jobs.parallelFor(len, 4096, [&](u32 a, u32 b) {
                    for (u32 k = a; k < b; ++k) {
                        const u32 slot = depthOrder_[begin + k];
                        worldTransforms_[slot] = localTransforms_[slot];
                        dirtyTransform_[slot] = 0;
                    }
                });
            } else {
                jobs.parallelFor(len, 4096, [&](u32 a, u32 b) {
                    for (u32 k = a; k < b; ++k) {
                        const u32 slot = depthOrder_[begin + k];
                        const u32 parent = parentSlots_[slot];
                        worldTransforms_[slot] = Mat4d::mulAffine(worldTransforms_[parent], localTransforms_[slot]);
                        dirtyTransform_[slot] = 0;
                    }
                });
            }
        }
        updatedCount = n;
        allTransformsDirty_ = false;
        dirtyTransformList_.clear();
        fullGpuUploadPending_ = true;
    } else {
        for (size_t lv = 0; lv < numLevels; ++lv) {
            const u32 begin = levelOffsets_[lv];
            const u32 end   = levelOffsets_[lv + 1];
            for (u32 idx = begin; idx < end; ++idx) {
                const u32 slot = depthOrder_[idx];
                const u32 parent = parentSlots_[slot];
                const bool parentDirty = (parent != kInvalidU32) && (dirtyTransform_[parent] != 0);
                if (dirtyTransform_[slot] || parentDirty) {
                    if (parent == kInvalidU32) {
                        worldTransforms_[slot] = localTransforms_[slot];
                    } else {
                        worldTransforms_[slot] = Mat4d::mulAffine(worldTransforms_[parent], localTransforms_[slot]);
                    }
                    dirtyTransform_[slot] = 2;
                    markDirtySlot(slot);
                    ++updatedCount;
                }
            }
        }
        for (u32 slot : dirtyGpuList_) {
            if (slot < n) dirtyTransform_[slot] = 0;
        }
        for (u32 slot : dirtyTransformList_) {
            if (slot < n) dirtyTransform_[slot] = 0;
        }
        dirtyTransformList_.clear();
        if (updatedCount > 0 && hasActiveGenerators()) fullGpuUploadPending_ = true;
    }

    return updatedCount;
}

// =============================================================================
// Procedural CAD Generator Evaluation (SplinePatch, Extrude, Lathe, Sweep, Boolean)
// =============================================================================

bool SceneStore::evaluateCadGenerators(std::vector<CanonicalMesh>& meshes, std::vector<u32>& outRebuiltMeshIndices) {
    outRebuiltMeshIndices.clear();
    if (!hasCadGenerators()) return false;

    const bool needEval =
        (lastCadEvalGenRev_ != cadGeneratorRevision_) ||
        (lastCadEvalStructRev_ != structureRevision_) ||
        (!booleanParams_.empty() && lastCadEvalTransformRev_ != transformRevision_);
    if (!needEval) return false;

    lastCadEvalGenRev_       = cadGeneratorRevision_;
    lastCadEvalStructRev_    = structureRevision_;
    lastCadEvalTransformRev_ = transformRevision_;

    auto assignGeneratedMesh = [&](EntityId id, CanonicalMesh&& generated) {
        const u32 slot = handles_.toDense(id);
        if (slot == kInvalidU32) return;
        u32 mIdx = meshIndices_[slot];
        if (mIdx == kInvalidU32 || mIdx >= meshes.size()) {
            mIdx = static_cast<u32>(meshes.size());
            meshes.push_back(std::move(generated));
        } else {
            meshes[mIdx] = std::move(generated);
        }
        meshIndices_[slot]  = mIdx;
        localSpheres_[slot] = meshes[mIdx].sphere;
        markDirtySlot(slot);
        fullGpuUploadPending_ = true;
        outRebuiltMeshIndices.push_back(mIdx);
    };

    auto getChildSplineCageInGenSpace = [&](EntityId genId, EntityId childId, SplineCageData& outCage) -> bool {
        const SplineNodeData* sd = splineData(childId);
        if (!sd || sd->cage.vertices.empty()) return false;
        outCage = sd->cage;
        const u32 gSlot = handles_.toDense(genId);
        const u32 cSlot = handles_.toDense(childId);
        const Mat4d rel = Mat4d::mulAffine(Mat4d::inverseAffine(worldTransforms_[gSlot]), worldTransforms_[cSlot]);
        for (auto& v : outCage.vertices) v.pos = rel.transformPoint(v.pos);
        for (auto& s : outCage.segments) {
            s.ha = rel.transformVector(s.ha);
            s.hb = rel.transformVector(s.hb);
        }
        return true;
    };

    // Pass 1: SplinePatch surfaces & Spline->Surface CAD generators (Extrude / Lathe / Sweep)
    const u32 n = count();
    for (u32 i = 0; i < n; ++i) {
        const EntityId id = entityIds_[i];
        if ((flags_[i] & kEntityEnabled) == 0) continue;
        const EntityKind k = kinds_[i];

        if (k == EntityKind::Spline) {
            const SplineNodeData* sd = splineData(id);
            if (sd && sd->isSurfacePatch && !sd->cage.vertices.empty()) {
                CanonicalMesh cm{};
                SplinePatchOptions opts{};
                opts.subdiv = std::clamp(sd->subdiv, 1u, 24u);
                if (evaluateSplinePatch(sd->cage, opts, cm)) {
                    cm.name = names_[i];
                    cm.hasAuthoredUv = !cm.uvs.empty();
                    assignGeneratedMesh(id, std::move(cm));
                }
            }
        } else if (k == EntityKind::Extrude) {
            const cad::ExtrudeParams* ep = extrudeParams(id);
            if (!ep) continue;
            for (EntityId child : childrenOf(id)) {
                SplineCageData cage{};
                if (getChildSplineCageInGenSpace(id, child, cage)) {
                    CanonicalMesh cm{};
                    if (cad::generateExtrude(cage, *ep, cm)) {
                        cm.name = names_[i];
                        assignGeneratedMesh(id, std::move(cm));
                    }
                    break;
                }
            }
        } else if (k == EntityKind::Lathe) {
            const cad::LatheParams* lp = latheParams(id);
            if (!lp) continue;
            for (EntityId child : childrenOf(id)) {
                SplineCageData cage{};
                if (getChildSplineCageInGenSpace(id, child, cage)) {
                    CanonicalMesh cm{};
                    if (cad::generateLathe(cage, *lp, cm)) {
                        cm.name = names_[i];
                        assignGeneratedMesh(id, std::move(cm));
                    }
                    break;
                }
            }
        } else if (k == EntityKind::Sweep) {
            const cad::SweepParams* sp = sweepParams(id);
            if (!sp) continue;
            std::vector<SplineCageData> childCages;
            for (EntityId child : childrenOf(id)) {
                SplineCageData cage{};
                if (getChildSplineCageInGenSpace(id, child, cage)) {
                    childCages.push_back(std::move(cage));
                    if (childCages.size() == 2) break;
                }
            }
            if (childCages.size() == 2) {
                CanonicalMesh cm{};
                if (cad::generateSweep(childCages[0], childCages[1], *sp, cm)) {
                    cm.name = names_[i];
                    assignGeneratedMesh(id, std::move(cm));
                }
            }
        }
    }

    // Pass 2: CSG Boolean generators (can consume Mesh, Extrude, Lathe, Sweep or SplinePatch children!)
    for (u32 i = 0; i < n; ++i) {
        if (kinds_[i] != EntityKind::Boolean) continue;
        if ((flags_[i] & kEntityEnabled) == 0) continue;
        const EntityId id = entityIds_[i];
        const BooleanParams* bp = booleanParams(id);
        if (!bp) continue;

        const Mat4d invGenW = Mat4d::inverseAffine(worldTransforms_[i]);
        std::vector<EntityId> operands;
        for (EntityId child : childrenOf(id)) {
            const u32 cs = handles_.toDense(child);
            if (cs < n && meshIndices_[cs] != kInvalidU32 && meshIndices_[cs] < meshes.size()) {
                operands.push_back(child);
                if (operands.size() == 2) break;
            }
        }
        if (operands.size() == 2) {
            const u32 sA = handles_.toDense(operands[0]);
            const u32 sB = handles_.toDense(operands[1]);
            cad::BooleanInput bi{};
            bi.meshA    = &meshes[meshIndices_[sA]];
            bi.xformA   = Mat4d::mulAffine(invGenW, worldTransforms_[sA]);
            bi.baseMatA = materialIds_[sA];
            bi.meshB    = &meshes[meshIndices_[sB]];
            bi.xformB   = Mat4d::mulAffine(invGenW, worldTransforms_[sB]);
            bi.baseMatB = materialIds_[sB];
            bi.op       = bp->op;

            CanonicalMesh cm{};
            if (cad::computeMeshBoolean(bi, cm)) {
                cm.name = names_[i];
                assignGeneratedMesh(id, std::move(cm));
            }
        }
    }

    return !outRebuiltMeshIndices.empty();
}

// =============================================================================
// Generator Evaluation (Instance / Symmetry / Cloner) & Active Scene Lights
// =============================================================================

void SceneStore::collectSubtreeMeshes(EntityId root,
                                      const Mat4d& transformPrefix,
                                      EntityId ownerOverride,
                                      u8 ownerFlagsOverride,
                                      std::vector<EvaluatedOccurrence>& out,
                                      u32 depth) const {
    if (depth > 8 || !isAlive(root)) return;
    const u32 slot = handles_.toDense(root);
    if ((flags_[slot] & kEntityVisible) == 0 && ownerOverride != root) return;

    const EntityKind k = kinds_[slot];
    const bool isRenderableSolid =
        (k == EntityKind::Mesh ||
         ((k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
           k == EntityKind::Boolean || k == EntityKind::Spline) &&
          (flags_[slot] & kEntityEnabled) != 0));
    if (isRenderableSolid && meshIndices_[slot] != kInvalidU32) {
        EvaluatedOccurrence occ{};
        occ.ownerId     = ownerOverride.isValid() ? ownerOverride : root;
        occ.sourceId    = root;
        occ.world       = Mat4d::mulAffine(transformPrefix, worldTransforms_[slot]);
        occ.meshIndex   = meshIndices_[slot];
        occ.materialId  = materialIds_[slot];
        occ.localSphere = localSpheres_[slot];
        occ.colorRgba8  = colorRgba8_[slot];
        occ.roughness8  = roughness8_[slot];
        occ.metallic8   = metallic8_[slot];
        occ.matType     = matTypes_[slot];
        occ.flags       = static_cast<u8>((ownerFlagsOverride & (kEntityVisible | kEntitySelected | kEntityHovered | kEntityEnabled)) | kEntityVisible);
        out.push_back(occ);
        if (k == EntityKind::Boolean) return; // Boolean consumes its operand children!
    } else if ((k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner) &&
               (flags_[slot] & kEntityEnabled) != 0) {
        std::vector<EvaluatedOccurrence> nested;
        collectGeneratorOccurrencesFor(root, nested, depth + 1);
        for (auto& no : nested) {
            no.world = Mat4d::mulAffine(transformPrefix, no.world);
            if (ownerOverride.isValid()) {
                no.ownerId = ownerOverride;
                no.flags   = static_cast<u8>((ownerFlagsOverride & (kEntitySelected | kEntityHovered)) | kEntityVisible | kEntityEnabled);
            }
            out.push_back(no);
        }
        return; // Nested generator already consumed its own children
    }

    for (EntityId child : childrenOf(root)) {
        collectSubtreeMeshes(child, transformPrefix, ownerOverride, ownerFlagsOverride, out, depth + 1);
    }
}

void SceneStore::collectGeneratorOccurrencesFor(EntityId genId,
                                                std::vector<EvaluatedOccurrence>& outOccurrences,
                                                u32 depth) const {
    if (depth > 8 || !isAlive(genId)) return;
    const u32 gSlot = handles_.toDense(genId);
    if ((flags_[gSlot] & kEntityVisible) == 0 || (flags_[gSlot] & kEntityEnabled) == 0) return;

    const EntityKind k = kinds_[gSlot];
    const Mat4d& genWorld = worldTransforms_[gSlot];
    const u8 ownerFlags   = flags_[gSlot];

    if (k == EntityKind::Instance) {
        const auto* ip = instanceParams(genId);
        if (!ip || !ip->sourceGuid.isValid()) return;
        const EntityId src = findByGuid(ip->sourceGuid);
        if (!src.isValid() || src == genId || isAncestorOf(src, genId)) return;
        const u32 sSlot = handles_.toDense(src);
        // Frame contract: Instance cancels source placement about source pivot!
        const Mat4d srcPivotW = Mat4d::mulAffine(worldTransforms_[sSlot], localPivots_[sSlot]);
        const Mat4d prefix    = Mat4d::mulAffine(genWorld, Mat4d::inverseAffine(srcPivotW));
        collectSubtreeMeshes(src, prefix, genId, ownerFlags, outOccurrences, depth + 1);
        return;
    }

    if (k == EntityKind::Symmetry) {
        const auto* sp = symmetryParams(genId);
        const u8 axis  = sp ? sp->axis : 0u;
        const f64 off  = sp ? sp->offset : 0.0;
        const Mat4d mirrorLocal = makeMirrorMatrix(axis, off);
        // Frame contract: Symmetry reflects authored source frames about its origin WITHOUT subtracting source pivot!
        const Mat4d mirrorWorld = Mat4d::mulAffine(genWorld, Mat4d::mulAffine(mirrorLocal, Mat4d::inverseAffine(genWorld)));
        const auto kids = childrenOf(genId);
        for (EntityId c : kids) {
            if (!sp || sp->keepOriginal) {
                // Original child renders from primary slot unless collecting for bake/export;
                // collectGeneratorOccurrencesFor returns ALL occurrences of this generator!
                collectSubtreeMeshes(c, Mat4d::identity(), genId, ownerFlags, outOccurrences, depth + 1);
            }
            collectSubtreeMeshes(c, mirrorWorld, genId, ownerFlags, outOccurrences, depth + 1);
        }
        return;
    }

    if (k == EntityKind::Cloner) {
        const auto* cp = clonerParams(genId);
        if (!cp) return;
        const auto kids = childrenOf(genId);
        if (kids.empty()) return;

        // Build per-clone local transforms
        std::vector<Mat4d> cloneLocals;
        if (cp->mode == ClonerMode::Grid) {
            const u32 nx = std::clamp(cp->countX, 1u, 64u);
            const u32 ny = std::clamp(cp->countY, 1u, 64u);
            const u32 nz = std::clamp(cp->countZ, 1u, 64u);
            cloneLocals.reserve(static_cast<size_t>(nx) * ny * nz);
            const f64 ox = 0.5 * static_cast<f64>(nx - 1u);
            const f64 oy = 0.5 * static_cast<f64>(ny - 1u);
            const f64 oz = 0.5 * static_cast<f64>(nz - 1u);
            for (u32 y = 0; y < ny; ++y) {
                for (u32 z = 0; z < nz; ++z) {
                    for (u32 x = 0; x < nx; ++x) {
                        cloneLocals.push_back(Mat4d::translation({
                            (static_cast<f64>(x) - ox) * cp->spacing.x,
                            (static_cast<f64>(y) - oy) * cp->spacing.y,
                            (static_cast<f64>(z) - oz) * cp->spacing.z
                        }));
                    }
                }
            }
        } else if (cp->mode == ClonerMode::Linear) {
            const u32 n = std::clamp(cp->countX, 1u, 512u);
            cloneLocals.reserve(n);
            for (u32 i = 0; i < n; ++i) {
                cloneLocals.push_back(Mat4d::translation(cp->spacing * static_cast<f64>(i)));
            }
        } else { // Radial
            const u32 n = std::clamp(cp->countX, 1u, 512u);
            cloneLocals.reserve(n);
            const f64 a0 = cp->startAngleDeg * (kPiD / 180.0);
            const f64 a1 = cp->endAngleDeg * (kPiD / 180.0);
            const f64 span = a1 - a0;
            const bool fullCircle = std::abs(std::abs(span) - 2.0 * kPiD) < 1e-4;
            const f64 denom = (n > 1) ? static_cast<f64>(fullCircle ? n : (n - 1u)) : 1.0;
            for (u32 i = 0; i < n; ++i) {
                const f64 ang = a0 + span * (static_cast<f64>(i) / denom);
                const Vec3d pos{cp->radius * std::cos(ang), 0.0, cp->radius * std::sin(ang)};
                Mat4d m = Mat4d::translation(pos);
                if (cp->alignToCircle) m = Mat4d::mulAffine(m, Mat4d::rotationY(-ang));
                cloneLocals.push_back(m);
            }
        }

        // Alternate across top-level child source families (Frame contract!)
        for (size_t i = 0; i < cloneLocals.size(); ++i) {
            const EntityId src = kids[i % kids.size()];
            const u32 sSlot = handles_.toDense(src);
            const Mat4d srcPivotW = Mat4d::mulAffine(worldTransforms_[sSlot], localPivots_[sSlot]);
            const Mat4d cloneWorld = Mat4d::mulAffine(genWorld, cloneLocals[i]);
            const Mat4d prefix = Mat4d::mulAffine(cloneWorld, Mat4d::inverseAffine(srcPivotW));
            collectSubtreeMeshes(src, prefix, genId, ownerFlags, outOccurrences, depth + 1);
        }
    }
}

void SceneStore::collectEvaluatedOccurrences(std::vector<EvaluatedOccurrence>& outOccurrences,
                                             bool includeSuppressedSelectedSources) const {
    outOccurrences.clear();
    const u32 n = count();
    if (n == 0) return;

    // Identify entities consumed by an active visible Symmetry, Cloner, or Boolean ancestor
    std::vector<u8> consumed(n, 0);
    if (hasActiveGenerators()) {
        for (u32 i = 0; i < n; ++i) {
            if (kinds_[i] != EntityKind::Symmetry && kinds_[i] != EntityKind::Cloner && kinds_[i] != EntityKind::Boolean) continue;
            if ((flags_[i] & (kEntityVisible | kEntityEnabled)) != (kEntityVisible | kEntityEnabled)) continue;
            for (EntityId c : childrenOf(entityIds_[i])) {
                for (EntityId desc : subtreeOf(c)) {
                    consumed[handles_.toDense(desc)] = 1;
                }
            }
        }
    }

    for (u32 i = 0; i < n; ++i) {
        if ((flags_[i] & kEntityVisible) == 0) continue;
        const EntityKind k = kinds_[i];

        const bool isSolidGen =
            (k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
             k == EntityKind::Boolean || k == EntityKind::Spline);
        if ((k == EntityKind::Mesh || (isSolidGen && (flags_[i] & kEntityEnabled) != 0)) &&
            meshIndices_[i] != kInvalidU32) {
            if (consumed[i] && !(includeSuppressedSelectedSources && (flags_[i] & kEntitySelected))) {
                continue;
            }
            EvaluatedOccurrence occ{};
            occ.ownerId     = entityIds_[i];
            occ.sourceId    = entityIds_[i];
            occ.world       = worldTransforms_[i];
            occ.meshIndex   = meshIndices_[i];
            occ.materialId  = materialIds_[i];
            occ.localSphere = localSpheres_[i];
            occ.colorRgba8  = colorRgba8_[i];
            occ.roughness8  = roughness8_[i];
            occ.metallic8   = metallic8_[i];
            occ.matType     = matTypes_[i];
            occ.flags       = flags_[i];
            outOccurrences.push_back(occ);
        } else if ((k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner) &&
                   (flags_[i] & kEntityEnabled) != 0 && !consumed[i]) {
            collectGeneratorOccurrencesFor(entityIds_[i], outOccurrences, 0);
        }
    }
}

void SceneStore::collectGpuLights(std::vector<GpuSceneLight>& outLights) const {
    outLights.clear();
    if (lightParams_.empty()) return;
    outLights.reserve(std::min<size_t>(lightParams_.size(), 16u));

    for (const auto& [rawId, lp] : lightParams_) {
        const EntityId id{rawId};
        if (!isAlive(id)) continue;
        const u32 slot = handles_.toDense(id);
        if ((flags_[slot] & kEntityVisible) == 0 || (flags_[slot] & kEntityEnabled) == 0) continue;

        const Mat4d& w = worldTransforms_[slot];
        GpuSceneLight gl{};
        if (lp.kind == LightKind::Directional) {
            // Frame contract: Infinite/Directional light local +X emits (so direction toward light is -localX or normalized +X)
            Vec3d dir = normalize(w.transformVector({1.0, 0.0, 0.0}));
            gl.posOrDirGpuOrigin = {static_cast<f32>(dir.x), static_cast<f32>(dir.y), static_cast<f32>(dir.z), 0.0f};
        } else {
            const Vec3d p = w.translationVec() - gpuOrigin_;
            gl.posOrDirGpuOrigin = {static_cast<f32>(p.x), static_cast<f32>(p.y), static_cast<f32>(p.z), 1.0f};
        }
        gl.colorAndIntensity = {lp.color.x, lp.color.y, lp.color.z, std::max(lp.intensity, 0.0f)};
        gl.params            = {std::max(lp.radius, 0.01f), 1.0f, 0.0f, 0.0f};
        outLights.push_back(gl);
        if (outLights.size() >= 16u) break;
    }
}

// =============================================================================
// Floating Origin Rebasing & GPU Instance Packing (500k Zero-Overhead Fast Path!)
// =============================================================================

void SceneStore::packGpuSlot(u32 slot, GpuInstanceData& dst) const {
    const Mat4d& w = worldTransforms_[slot];
    dst.localToGpuOrigin = Float3x4::fromWorldCameraRelative(w, gpuOrigin_);

    const BoundingSphere4f ls = localSpheres_[slot];
    const Vec3d wc = w.transformPoint({ls.x, ls.y, ls.z});
    const f32 wr = static_cast<f32>(static_cast<f64>(ls.r) * w.maxAxisScale());
    dst.sphereGpuOrigin = {
        static_cast<f32>(wc.x - gpuOrigin_.x),
        static_cast<f32>(wc.y - gpuOrigin_.y),
        static_cast<f32>(wc.z - gpuOrigin_.z),
        wr
    };

    dst.meshIndex  = meshIndices_[slot];
    dst.colorRgba8 = colorRgba8_[slot];

    const u32 matId = materialIds_[slot];
    if (matId != kInvalidU32 && matId < materials_.size()) {
        dst.flagsAndMaterial =
            static_cast<u32>(flags_[slot] | kEntityUseMaterialId) |
            ((matId & 0xFFFFFFu) << 8u);
    } else {
        dst.flagsAndMaterial =
            static_cast<u32>(flags_[slot] & ~kEntityUseMaterialId) |
            (static_cast<u32>(roughness8_[slot]) << 8) |
            (static_cast<u32>(metallic8_[slot]) << 16) |
            (static_cast<u32>(matTypes_[slot]) << 24);
    }
    dst.entityRaw = entityIds_[slot].raw;
}

void SceneStore::packOccurrence(const EvaluatedOccurrence& occ, GpuInstanceData& dst) const {
    const Mat4d& w = occ.world;
    dst.localToGpuOrigin = Float3x4::fromWorldCameraRelative(w, gpuOrigin_);

    const BoundingSphere4f ls = occ.localSphere;
    const Vec3d wc = w.transformPoint({ls.x, ls.y, ls.z});
    const f32 wr = static_cast<f32>(static_cast<f64>(ls.r) * w.maxAxisScale());
    dst.sphereGpuOrigin = {
        static_cast<f32>(wc.x - gpuOrigin_.x),
        static_cast<f32>(wc.y - gpuOrigin_.y),
        static_cast<f32>(wc.z - gpuOrigin_.z),
        wr
    };

    dst.meshIndex  = occ.meshIndex;
    dst.colorRgba8 = occ.colorRgba8;

    const u32 matId = occ.materialId;
    if (matId != kInvalidU32 && matId < materials_.size()) {
        dst.flagsAndMaterial =
            static_cast<u32>(occ.flags | kEntityUseMaterialId) |
            ((matId & 0xFFFFFFu) << 8u);
    } else {
        dst.flagsAndMaterial =
            static_cast<u32>(occ.flags & ~kEntityUseMaterialId) |
            (static_cast<u32>(occ.roughness8) << 8) |
            (static_cast<u32>(occ.metallic8) << 16) |
            (static_cast<u32>(occ.matType) << 24);
    }
    dst.entityRaw = occ.ownerId.raw;
}

bool SceneStore::syncGpuInstances(Vec3d cameraWorldPos,
                                  JobSystem& jobs,
                                  std::vector<GpuInstanceData>& outGpuInstances,
                                  std::vector<u32>& outDirtySlots) {
    outDirtySlots.clear();
    const u32 n = count();

    const Vec3d dist = cameraWorldPos - gpuOrigin_;
    if (dot(dist, dist) > kRebaseRadius * kRebaseRadius) {
        gpuOrigin_ = cameraWorldPos;
        fullGpuUploadPending_ = true;
    }

    // Fast path for plain 500k scenes with zero active generators (0 extra allocations, 0 overhead!)
    if (!hasActiveGenerators()) {
        if (outGpuInstances.size() != n) {
            outGpuInstances.resize(n);
            fullGpuUploadPending_ = true;
        }

        if (fullGpuUploadPending_) {
            jobs.parallelFor(n, 4096, [&](u32 a, u32 b) {
                for (u32 i = a; i < b; ++i) {
                    packGpuSlot(i, outGpuInstances[i]);
                    dirtyGpu_[i] = 0;
                }
            });
            dirtyGpuList_.clear();
            fullGpuUploadPending_ = false;
            return true;
        }

        if (!dirtyGpuList_.empty()) {
            for (u32 slot : dirtyGpuList_) {
                if (slot < n) {
                    packGpuSlot(slot, outGpuInstances[slot]);
                    dirtyGpu_[slot] = 0;
                    outDirtySlots.push_back(slot);
                }
            }
            dirtyGpuList_.clear();
        }
        return false;
    }

    // Generator-aware path: emit primary slots + evaluated generator occurrences
    if (!fullGpuUploadPending_ && dirtyGpuList_.empty() && !outGpuInstances.empty()) {
        return false;
    }

    std::vector<EvaluatedOccurrence> occs;
    collectEvaluatedOccurrences(occs, true);
    outGpuInstances.resize(occs.size());
    for (size_t i = 0; i < occs.size(); ++i) {
        packOccurrence(occs[i], outGpuInstances[i]);
    }
    for (u32 i = 0; i < n; ++i) dirtyGpu_[i] = 0;
    dirtyGpuList_.clear();
    fullGpuUploadPending_ = false;
    return true;
}

} // namespace frame
