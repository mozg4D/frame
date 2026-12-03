#include "scene/scene_store.hpp"

#include <algorithm>
#include <cmath>

namespace frame {

void SceneStore::reserve(u32 cap) {
    handles_.reserve(cap);
    entityIds_.reserve(cap);
    guids_.reserve(cap);
    parentSlots_.reserve(cap);
    depths_.reserve(cap);
    localTransforms_.reserve(cap);
    localPivots_.reserve(cap);
    worldTransforms_.reserve(cap);
    localSpheres_.reserve(cap);
    meshIndices_.reserve(cap);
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
    parentSlots_.clear();
    depths_.clear();
    localTransforms_.clear();
    localPivots_.clear();
    worldTransforms_.clear();
    localSpheres_.clear();
    meshIndices_.clear();
    colorRgba8_.clear();
    roughness8_.clear();
    metallic8_.clear();
    matTypes_.clear();
    flags_.clear();
    dirtyTransform_.clear();
    dirtyGpu_.clear();
    names_.clear();
    depthOrder_.clear();
    levelOffsets_.clear();
    dirtyTransformList_.clear();
    dirtyGpuList_.clear();
    guidMap_.clear();
    undoStack_.clear();
    redoStack_.clear();
    historyBytes_ = 0;
    primarySelected_ = EntityId::invalid();
    hovered_ = EntityId::invalid();
    depthOrderDirty_ = true;
    allTransformsDirty_ = true;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    ++transformRevision_;
}

EntityId SceneStore::createEntity(const EntityCreateDesc& desc) {
    const u32 slot = static_cast<u32>(entityIds_.size());
    const EntityId id = handles_.allocate(slot);
    const Guid128 guid = desc.guid.isValid() ? desc.guid : Guid128::fromSeed(nextGuidSeed_++);

    u32 parentSlot = kInvalidU32;
    u16 depth = 0;
    if (desc.parent.isValid() && handles_.isAlive(desc.parent)) {
        parentSlot = handles_.toDense(desc.parent);
        depth = static_cast<u16>(depths_[parentSlot] + 1u);
    }

    entityIds_.push_back(id);
    guids_.push_back(guid);
    parentSlots_.push_back(parentSlot);
    depths_.push_back(depth);
    localTransforms_.push_back(desc.local);
    localPivots_.push_back(desc.pivot);
    worldTransforms_.push_back(desc.local);
    localSpheres_.push_back(desc.localSphere);
    meshIndices_.push_back(desc.meshIndex);
    colorRgba8_.push_back(desc.colorRgba8);
    roughness8_.push_back(desc.roughness8);
    metallic8_.push_back(desc.metallic8);
    matTypes_.push_back(desc.matType);
    flags_.push_back(desc.flags);
    dirtyTransform_.push_back(1);
    dirtyGpu_.push_back(1);
    names_.push_back(desc.name);

    guidMap_.emplace(guid, id);
    depthOrderDirty_ = true;
    allTransformsDirty_ = true;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    ++transformRevision_;
    return id;
}

void SceneStore::destroyEntity(EntityId id) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;

    guidMap_.erase(guids_[slot]);
    if (primarySelected_ == id) primarySelected_ = EntityId::invalid();
    if (hovered_ == id) hovered_ = EntityId::invalid();

    const u32 last = static_cast<u32>(entityIds_.size()) - 1u;
    // Detach any children referencing slot (reparent to root)
    for (u32 i = 0; i <= last; ++i) {
        if (parentSlots_[i] == slot) parentSlots_[i] = kInvalidU32;
    }

    if (slot != last) {
        // Fix up children pointing to `last` before swap-pop
        for (u32 i = 0; i <= last; ++i) {
            if (parentSlots_[i] == last) parentSlots_[i] = slot;
        }
        const EntityId movedId = entityIds_[last];
        entityIds_[slot]       = movedId;
        guids_[slot]           = guids_[last];
        parentSlots_[slot]     = parentSlots_[last];
        depths_[slot]          = depths_[last];
        localTransforms_[slot] = localTransforms_[last];
        localPivots_[slot]     = localPivots_[last];
        worldTransforms_[slot] = worldTransforms_[last];
        localSpheres_[slot]    = localSpheres_[last];
        meshIndices_[slot]     = meshIndices_[last];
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
    parentSlots_.pop_back();
    depths_.pop_back();
    localTransforms_.pop_back();
    localPivots_.pop_back();
    worldTransforms_.pop_back();
    localSpheres_.pop_back();
    meshIndices_.pop_back();
    colorRgba8_.pop_back();
    roughness8_.pop_back();
    metallic8_.pop_back();
    matTypes_.pop_back();
    flags_.pop_back();
    dirtyTransform_.pop_back();
    dirtyGpu_.pop_back();
    names_.pop_back();

    handles_.free(id);
    depthOrderDirty_ = true;
    allTransformsDirty_ = true;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    ++transformRevision_;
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
    ++transformRevision_;
}

void SceneStore::setLocalPivot(EntityId id, const Mat4d& pivot) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    localPivots_[slot] = pivot;
}

void SceneStore::setColor(EntityId id, u32 rgba8) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    colorRgba8_[slot] = rgba8;
    markDirtySlot(slot);
}

void SceneStore::setVisible(EntityId id, bool visible) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    if (visible) flags_[slot] |= kEntityVisible;
    else flags_[slot] &= static_cast<u8>(~kEntityVisible);
    markDirtySlot(slot);
}

void SceneStore::setSelected(EntityId id, bool selected) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    if (selected) {
        flags_[slot] |= kEntitySelected;
        primarySelected_ = id;
    } else {
        flags_[slot] &= static_cast<u8>(~kEntitySelected);
        if (primarySelected_ == id) primarySelected_ = EntityId::invalid();
    }
    markDirtySlot(slot);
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
}

void SceneStore::clearSelection() {
    const u32 n = count();
    for (u32 i = 0; i < n; ++i) {
        if (flags_[i] & kEntitySelected) {
            flags_[i] &= static_cast<u8>(~kEntitySelected);
            markDirtySlot(i);
        }
    }
    primarySelected_ = EntityId::invalid();
}

void SceneStore::selectSingle(EntityId id) {
    if (primarySelected_ == id && id.isValid()) {
        const u32 s = handles_.toDense(id);
        if (s != kInvalidU32 && (flags_[s] & kEntitySelected)) return;
    }
    clearSelection();
    if (id.isValid()) setSelected(id, true);
}

void SceneStore::commitTransformDelta(TransformDeltaEntry&& entry) {
    if (entry.items.empty()) return;
    for (const auto& e : redoStack_) historyBytes_ -= std::min(historyBytes_, e.approxBytes());
    redoStack_.clear();
    historyBytes_ += entry.approxBytes();
    undoStack_.push_back(std::move(entry));
    while (historyBytes_ > kMaxHistoryBytes && undoStack_.size() > 1) {
        historyBytes_ -= std::min(historyBytes_, undoStack_.front().approxBytes());
        undoStack_.erase(undoStack_.begin());
    }
}

bool SceneStore::undo() {
    if (undoStack_.empty()) return false;
    TransformDeltaEntry entry = std::move(undoStack_.back());
    undoStack_.pop_back();
    for (const auto& item : entry.items) {
        setLocalTransform(item.id, item.beforeLocal);
    }
    redoStack_.push_back(std::move(entry));
    return true;
}

bool SceneStore::redo() {
    if (redoStack_.empty()) return false;
    TransformDeltaEntry entry = std::move(redoStack_.back());
    redoStack_.pop_back();
    for (const auto& item : entry.items) {
        setLocalTransform(item.id, item.afterLocal);
    }
    undoStack_.push_back(std::move(entry));
    return true;
}

EntityId SceneStore::findByGuid(Guid128 guid) const {
    auto it = guidMap_.find(guid);
    return it != guidMap_.end() ? it->second : EntityId::invalid();
}

void SceneStore::rebuildDepthOrder() {
    const u32 n = count();
    depthOrder_.resize(n);
    levelOffsets_.clear();
    if (n == 0) {
        depthOrderDirty_ = false;
        return;
    }

    // Recompute exact depth (handles reparenting/destruction safely)
    u16 maxDepth = 0;
    for (u32 i = 0; i < n; ++i) {
        u16 d = 0;
        u32 p = parentSlots_[i];
        while (p != kInvalidU32 && d < 512) {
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

    // Fast path: if only a small subset moved and there are no deep hierarchies (or sparse update),
    // propagate dirty flags top-down by depth level.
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
        // Sparse propagation: level 0 updates listed roots; deeper levels check parent dirty bit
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
                    dirtyTransform_[slot] = 2; // Keep marked for children in deeper levels this frame
                    markDirtySlot(slot);
                    ++updatedCount;
                }
            }
        }
        // Clear dirty flags after full level pass
        for (u32 slot : dirtyGpuList_) {
            if (slot < n) dirtyTransform_[slot] = 0;
        }
        for (u32 slot : dirtyTransformList_) {
            if (slot < n) dirtyTransform_[slot] = 0;
        }
        dirtyTransformList_.clear();
    }

    return updatedCount;
}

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
    dst.flagsAndMaterial =
        static_cast<u32>(flags_[slot]) |
        (static_cast<u32>(roughness8_[slot]) << 8) |
        (static_cast<u32>(metallic8_[slot]) << 16) |
        (static_cast<u32>(matTypes_[slot]) << 24);
    dst.entityRaw = entityIds_[slot].raw;
}

bool SceneStore::syncGpuInstances(Vec3d cameraWorldPos,
                                  JobSystem& jobs,
                                  std::vector<GpuInstanceData>& outGpuInstances,
                                  std::vector<u32>& outDirtySlots) {
    outDirtySlots.clear();
    const u32 n = count();

    // Check Floating Origin rebase threshold (zero PCIe traffic during normal orbit/pan/zoom!)
    const Vec3d dist = cameraWorldPos - gpuOrigin_;
    if (dot(dist, dist) > kRebaseRadius * kRebaseRadius) {
        gpuOrigin_ = cameraWorldPos;
        fullGpuUploadPending_ = true;
    }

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
        return true; // Full upload required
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
    return false; // Incremental or zero upload!
}

} // namespace frame
