#include "scene_store_internal.hpp"
#include "material_aliases.hpp"
#include "editor/selection.hpp"
#include "editor/author_contract.hpp"
#include "editor/animation_edit.hpp"
#include "editor/copy_edit.hpp"

namespace frame {

using namespace store_detail;

u64 canonicalMeshHeapBytes(const CanonicalMesh& mesh) {
    return stringHeapBytes(mesh.name) +
           vectorHeapBytes(mesh.sourceRows.extra) +
           vectorHeapBytes(mesh.positions) +
           vectorHeapBytes(mesh.normals) +
           vectorHeapBytes(mesh.uvs) +
           vectorHeapBytes(mesh.indices) +
           (mesh.patchHardEdges ? vectorHeapBytes(*mesh.patchHardEdges) : 0) +
           vectorHeapBytes(mesh.vertexEdgeFlags) +
           vectorHeapBytes(mesh.vertexSoftWeights) +
           vectorHeapBytes(mesh.triEdgeFlags) +
           vectorHeapBytes(mesh.triCurvatureMask) +
           vectorHeapBytes(mesh.triCellIds) +
           vectorHeapBytes(mesh.triMaterialIds) +
           vectorHeapBytes(mesh.materialPalette);
}

u64 morphTagHeapBytes(const MorphTag& morph) {
    return morphHeapBytes(morph);
}

u64 snapshotHeapBytes(const EntitySnapshot& snap) {
    u64 bytes = stringHeapBytes(snap.name) + splineCageHeapBytes(snap.splineData.cage) +
                patchUvHeapBytes(snap.splinePatchParams.patchUV) + stringHeapBytes(snap.instanceParams.externalFile) +
                cameraHeapBytes(snap.cameraParams) + solidHeapBytes(snap.paramSolidDesc) +
                paramSplineHeapBytes(snap.paramSplineDesc) + plantHeapBytes(snap.plantParams) +
                stockAssetHeapBytes(snap.stockAssetParams) + vectorHeapBytes(snap.opaqueObjectParams) +
                morphHeapBytes(snap.morphTag) + physicsHeapBytes(snap.physicsTag) +
                vectorHeapBytes(snap.materialTags) + vectorHeapBytes(snap.curvatureTags) +
                authorEnvelopeHeapBytes(snap.authorEnvelope);
    for (const auto& tag : snap.materialTags) {
        bytes += materialTagHeapBytes(tag);
    }
    bytes += vectorHeapBytes(snap.namedSurfaces);
    for (const auto& ns : snap.namedSurfaces) {
        bytes += stringHeapBytes(ns.name) + vectorHeapBytes(ns.cellIndices) + vectorHeapBytes(ns.cellKeys);
        for (const auto& k : ns.cellKeys) bytes += stringHeapBytes(k);
    }
    for (const auto& ct : snap.curvatureTags) {
        bytes += vectorHeapBytes(ct.maskedFaces) + canonicalMeshHeapBytes(ct.sourceBackup);
    }
    bytes += vectorHeapBytes(snap.fields);
    for (const auto& fe : snap.fields) {
        bytes += stringHeapBytes(fe.name) + stringHeapBytes(fe.kind) + stringHeapBytes(fe.strVal);
    }
    if (snap.quadPatchTag.sourceBackup) {
        bytes += sizeof(CanonicalMesh) + canonicalMeshHeapBytes(*snap.quadPatchTag.sourceBackup);
    }
    if (snap.quadPatchTag.cachedBvh) {
        bytes += sizeof(cad::QuadPatchGpuBvh) +
                 vectorHeapBytes(snap.quadPatchTag.cachedBvh->nodes) +
                 vectorHeapBytes(snap.quadPatchTag.cachedBvh->tris);
    }
    if (snap.quadPatchTag.liveCage) {
        bytes += sizeof(SplineCageData) + splineCageHeapBytes(*snap.quadPatchTag.liveCage);
    }
    return bytes;
}

u64 HistoryEntry::storageBytes() const {
    return sizeof(HistoryEntry) + stringHeapBytes(label) + vectorHeapBytes(ops) + vectorHeapBytes(textureLeases);
}

u64 HistoryEntry::approxBytes() const {
    // Every vector element occupies sizeof(HistoryOp), even if its active
    // alternative is only a transform. The variant's inline objects must not
    // then be added again: only their separately allocated payload is counted.
    u64 total = storageBytes();
    for (const auto& op : ops) {
        std::visit([&](const auto& item) {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, editor::transform::TransformBatch>) {
                total += item.heapBytes();
            } else if constexpr (std::is_same_v<T, HistoryPositionOp>) {
                total += vectorHeapBytes(item.frozenGroupPivots);
            } else if constexpr (std::is_same_v<T, HistoryEntityCreateOp>) {
                total += snapshotHeapBytes(item.snap) + vectorHeapBytes(item.prunedPlantMaterials) +
                         vectorHeapBytes(item.stashedMeshPaletteGuids) + vectorHeapBytes(item.stashedMeshTriMats);
                for (const auto& pm : item.prunedPlantMaterials) total += stringHeapBytes(pm.record.name);
            } else if constexpr (std::is_same_v<T, HistoryEntityDeleteOp>) {
                total += snapshotHeapBytes(item.snap) + vectorHeapBytes(item.detachedChildren) + vectorHeapBytes(item.detachedChildLocals);
            } else if constexpr (std::is_same_v<T, HistoryMotionOp>) {
                total += item.heapBytes();
            } else if constexpr (std::is_same_v<T, HistoryBatchDeleteOp>) {
                total += vectorHeapBytes(item.records);
            } else if constexpr (std::is_same_v<T, HistoryReparentOp>) {
                if (item.selection) total += vectorHeapBytes(item.selection->ordered);
            } else if constexpr (std::is_same_v<T, HistoryLocalizeOp>) {
                total += stringHeapBytes(item.source.externalFile) + vectorHeapBytes(item.before.ordered);
            } else if constexpr (std::is_same_v<T, HistorySelectionOp>) {
                total += vectorHeapBytes(item.before.ordered) + vectorHeapBytes(item.after.ordered) +
                         vectorHeapBytes(item.keys);
            } else if constexpr (std::is_same_v<T, HistoryRowsOp>) {
                total += vectorHeapBytes(item.keys) + vectorHeapBytes(item.placements) +
                         vectorHeapBytes(item.retired) + vectorHeapBytes(item.selection.ordered);
            } else if constexpr (std::is_same_v<T, editor::property::PropertyBatch>) {
                total += item.heapBytes();
            } else if constexpr (std::is_same_v<T, HistoryEntityMetaOp>) {
                std::visit([&](const auto& pay) {
                    using P = std::decay_t<decltype(pay)>;
                    if constexpr (std::is_same_v<P, MetaBeforeAfter<InstanceParams>>) {
                        total += stringHeapBytes(pay.before.externalFile) + stringHeapBytes(pay.after.externalFile);
                    } else if constexpr (std::is_same_v<P, MetaBeforeAfter<CameraParams>>) {
                        total += cameraHeapBytes(pay.before) + cameraHeapBytes(pay.after);
                    } else if constexpr (std::is_same_v<P, MetaBeforeAfter<SplineNodeData>>) {
                        total += splineCageHeapBytes(pay.before.cage) + splineCageHeapBytes(pay.after.cage);
                    } else if constexpr (std::is_same_v<P, MetaBeforeAfter<SplinePatchParams>>) {
                        total += patchUvHeapBytes(pay.before.patchUV) + patchUvHeapBytes(pay.after.patchUV);
                    } else if constexpr (std::is_same_v<P, MetaBeforeAfter<parametric::ParamSolidDesc>>) {
                        total += solidHeapBytes(pay.before) + solidHeapBytes(pay.after);
                    } else if constexpr (std::is_same_v<P, MetaBeforeAfter<parametric::ParamSplineDesc>>) {
                        total += paramSplineHeapBytes(pay.before) + paramSplineHeapBytes(pay.after);
                    } else if constexpr (std::is_same_v<P, MetaBeforeAfter<plants::PlantParams>>) {
                        total += plantHeapBytes(pay.before) + plantHeapBytes(pay.after);
                    } else if constexpr (std::is_same_v<P, MetaBeforeAfter<StockAssetParams>>) {
                        total += stockAssetHeapBytes(pay.before) + stockAssetHeapBytes(pay.after);
                    }
                }, item.payload);
            } else if constexpr (std::is_same_v<T, HistoryMaterialOp>) {
                total += stringHeapBytes(item.beforeMat.name) + stringHeapBytes(item.afterMat.name);
            } else if constexpr (std::is_same_v<T, HistoryMaterialPruneOp>) {
                total += vectorHeapBytes(item.beforeMats) + vectorHeapBytes(item.afterMats) +
                         vectorHeapBytes(item.beforeEntMats) + vectorHeapBytes(item.afterEntMats) +
                         vectorHeapBytes(item.beforeTags) + vectorHeapBytes(item.afterTags) +
                         vectorHeapBytes(item.beforePlantBinds) + vectorHeapBytes(item.afterPlantBinds) +
                         vectorHeapBytes(item.beforePals) + vectorHeapBytes(item.afterPals) +
                         vectorHeapBytes(item.newlyHiddenTex);
                for (const auto& m : item.beforeMats) total += stringHeapBytes(m.name);
                for (const auto& m : item.afterMats)  total += stringHeapBytes(m.name);
            } else if constexpr (std::is_same_v<T, editor::history::SelectionEdit> ||
                                 std::is_same_v<T, editor::history::RowOrderEdit> ||
                                 std::is_same_v<T, editor::history::ParamDeltaEdit> ||
                                 std::is_same_v<T, editor::history::MaterialDeltaEdit>) {
                total += item.heapBytes();
            } else if constexpr (std::is_same_v<T, HistoryAuthorOp>) {
                total += authorEnvelopeHeapBytes(item.alternate);
            } else if constexpr (std::is_same_v<T, HistoryCustomOp>) {
                total += item.approxBytes + vectorHeapBytes(item.textureLeases) + vectorHeapBytes(item.meshLeases);
            } else if constexpr (std::is_same_v<T, HistoryHostLeaseOp>) {
                total += item.approxBytes;
            }
        }, op);
    }
    return total;
}

u64 HistoryEntry::uiBytes() const noexcept {
    u64 total = 0u;
    for (const auto& op : ops) {
        if (const auto* hl = std::get_if<HistoryHostLeaseOp>(&op)) {
            total += hl->uiBytes;
        }
    }
    return total;
}

u64 HistoryEntry::hostLeaseBytes() const noexcept {
    u64 total = 0u;
    for (const auto& op : ops) {
        if (const auto* hl = std::get_if<HistoryHostLeaseOp>(&op)) {
            total += hl->approxBytes;
        }
    }
    return total;
}

bool HistoryEntry::hasHostLease() const noexcept {
    for (const auto& op : ops) {
        if (std::holds_alternative<HistoryHostLeaseOp>(op)) return true;
    }
    return false;
}

SceneStore::SceneStore() : nextGuidSeed_(initialEntropySeed(this)) {}
SceneStore::~SceneStore() {
    cancelTransfer();
    if (hostLeases_.evictLease) {
        for (const auto& e : history_.branch(true)) evictHostLeases(e);
        for (const auto& e : history_.branch(false)) evictHostLeases(e);
        for (const auto& e : history_.pending()) evictHostLeases(e);
    }
}

bool SceneStore::resolveMeshMeta(u32 meshIndex, HostMeshMeta& out) const noexcept {
    if (canonicalMeshesMut_) {
        if (meshIndex >= canonicalMeshesMut_->size()) return false;
        const auto& cm = (*canonicalMeshesMut_)[meshIndex];
        out = {};
        out.creaseAngleDeg = cm.creaseAngleDeg;
        out.hostHandle     = static_cast<u64>(meshIndex) + 1u;
        out.provenanceId   = cm.provenanceId;
        out.localBounds    = cm.bounds;
        out.sphere         = cm.sphere;
        out.vertexCount    = cm.hasSourceRows()
            ? static_cast<u32>(cm.sourceRows.count)
            : static_cast<u32>(cm.positions.size());
        out.triCount       = static_cast<u32>(cm.indices.size() / 3u);
        out.cellCount      = static_cast<u32>(cm.triCellIds.empty() ? 0u : 1u);
        u32 fl = kHostMeshValid;
        if (cm.hasAuthoredUv) fl |= kHostMeshHasUvs;
        if (!cm.vertexSoftWeights.empty()) fl |= kHostMeshHasColors;
        if (!cm.triEdgeFlags.empty() || !cm.vertexEdgeFlags.empty()) fl |= kHostMeshHasEdgeFlags;
        if (cm.hasCustomUvProjection) fl |= kHostMeshHasCustomUvProj;
        if (!cm.triCellIds.empty()) fl |= kHostMeshHasTriCellIds;
        if (!cm.triMaterialIds.empty()) fl |= kHostMeshHasDirectTriSlots;
        if (cm.patchHardEdges) fl |= kHostMeshHasPatchHardEdges;
        if (cm.hasSourceRows()) fl |= kHostMeshHasSourceRows;
        if (cm.localOrigin.x != 0.0 || cm.localOrigin.y != 0.0 || cm.localOrigin.z != 0.0) fl |= kHostMeshHasLocalOrigin;
        out.flags          = fl;
        out.revision       = 0u;
        out.directTriBytes = static_cast<u32>(std::min<u64>(cm.triMaterialIds.byteSize(), UINT32_MAX));
        return true;
    }
    if (meshIndex < hostMeshMeta_.size() && hostMeshMeta_[meshIndex].valid()) {
        out = hostMeshMeta_[meshIndex];
        return true;
    }
    return false;
}

u32 SceneStore::allocHostMeshSlot(const HostMeshMeta& meta,
                                  std::span<const u32> palette,
                                  const Vec3d* localOrigin) {
    u32 slot = kInvalidU32;
    for (u32 i = 0u; i < hostMeshMeta_.size(); ++i) {
        if (!hostMeshMeta_[i].valid()) { slot = i; break; }
    }
    if (slot == kInvalidU32) {
        slot = static_cast<u32>(hostMeshMeta_.size());
        hostMeshMeta_.push_back({});
    }
    setHostMeshMeta(slot, meta, localOrigin);
    if (!palette.empty()) {
        hostMeshPalettes_[slot].assign(palette.begin(), palette.end());
    } else {
        hostMeshPalettes_.erase(slot);
    }
    return slot;
}

void SceneStore::setHostMeshMeta(u32 meshIndex, const HostMeshMeta& meta, const Vec3d* localOrigin) {
    if (meshIndex == kInvalidU32) return;
    if (meshIndex >= hostMeshMeta_.size()) hostMeshMeta_.resize(static_cast<size_t>(meshIndex) + 1u);
    HostMeshMeta next = meta;
    next.flags |= kHostMeshValid;
    if (localOrigin && (localOrigin->x != 0.0 || localOrigin->y != 0.0 || localOrigin->z != 0.0)) {
        next.flags |= kHostMeshHasLocalOrigin;
        hostMeshLocalOrigins_[meshIndex] = *localOrigin;
    } else {
        next.flags &= ~kHostMeshHasLocalOrigin;
        hostMeshLocalOrigins_.erase(meshIndex);
    }
    hostMeshMeta_[meshIndex] = next;
    ++hostMeshMetaRevision_;
}

void SceneStore::setHostMeshPalette(u32 meshIndex, std::vector<u32> palette) {
    if (meshIndex == kInvalidU32) return;
    if (palette.empty()) hostMeshPalettes_.erase(meshIndex);
    else hostMeshPalettes_[meshIndex] = std::move(palette);
    ++meshPaletteRevision_;
}

void SceneStore::releaseHostMeshSlot(u32 meshIndex) {
    if (meshIndex < hostMeshMeta_.size()) {
        hostMeshMeta_[meshIndex] = {};
    }
    hostMeshPalettes_.erase(meshIndex);
    hostMeshLocalOrigins_.erase(meshIndex);
    ++hostMeshMetaRevision_;
}

Vec3d SceneStore::meshLocalOrigin(u32 meshIndex) const noexcept {
    if (canonicalMeshesMut_) {
        return (meshIndex < canonicalMeshesMut_->size()) ? (*canonicalMeshesMut_)[meshIndex].localOrigin : Vec3d{0.0, 0.0, 0.0};
    }
    if (meshIndex < hostMeshMeta_.size() && hostMeshMeta_[meshIndex].hasLocalOrigin()) {
        if (auto it = hostMeshLocalOrigins_.find(meshIndex); it != hostMeshLocalOrigins_.end()) return it->second;
    }
    return {0.0, 0.0, 0.0};
}

Mat4d SceneStore::meshPlacedFrame(u32 meshIndex, const Mat4d& world) const noexcept {
    const Vec3d origin = meshLocalOrigin(meshIndex);
    if (origin.x == 0.0 && origin.y == 0.0 && origin.z == 0.0) return world;
    Mat4d out = world;
    const Vec3d shift = world.transformVector(origin);
    out.m[12] += shift.x;
    out.m[13] += shift.y;
    out.m[14] += shift.z;
    return out;
}

std::span<const u32> SceneStore::meshMaterialPalette(u32 meshIndex) const noexcept {
    if (canonicalMeshesMut_) {
        return (meshIndex < canonicalMeshesMut_->size())
            ? std::span<const u32>((*canonicalMeshesMut_)[meshIndex].materialPalette)
            : std::span<const u32>{};
    }
    if (auto it = hostMeshPalettes_.find(meshIndex); it != hostMeshPalettes_.end()) {
        return it->second;
    }
    return {};
}

Guid128 SceneStore::allocateFreshGuid() {
    for (;;) {
        const u64 s = splitMix64(nextGuidSeed_++);
        const Guid128 g = Guid128::fromSeed(s);
        if (g.isValid() && !guidMap_.contains(g) && !materialGuidMap_.contains(g) &&
            !assetGuidMap_.contains(g) && !authorData_.hasReservations(g)) {
            return g;
        }
    }
}


// =============================================================================
// SceneClipboard
// =============================================================================

AuthorEnvelope AuthorTransfer::reachable(const SceneStore& scene, std::span<const EntitySnapshot> objects) {
    const auto* root = scene.authorData().find({});
    if (!root) return {};
    editor::author::AuthorClosure closure(root);
    for (const auto& e : objects) if (e.hasAuthorData) closure.include(e.authorEnvelope);
    return closure.selected();
}

AuthorTransferError AuthorTransfer::prepare(SceneStore& scene, hash::FrameValue incoming,
                                            std::span<EntitySnapshot> copies, Scope scope) {
    using namespace editor::author;
    const auto* records = incoming.findKey("records");
    if (records && records->kind == hash::FrameValue::Kind::Object) {
        // HASH admission already checked the expanded form of this old map.
        incoming = authorEnvelopeValue(authorEnvelopeFromValue(incoming));
        records = incoming.findKey("records");
    }
    const bool append = records && !records->arrayVal.empty();
    if (objects.empty() && !append && std::none_of(copies.begin(), copies.end(),
        [](const EntitySnapshot& e) { return e.hasAuthorData; })) return {};
    StringMap ownerMap, rootMap;
    ownerMap.reserve(owners.size());
    for (const auto& [from, to] : owners) ownerMap.emplace_back(from.toHex(), to.toHex());
    sortStringMap(ownerMap);

    std::string error;
    if (append) {
        const auto* current = scene.authorData().find({});
        std::unordered_set<std::string_view> sourceIds;
        sourceIds.reserve(records->arrayVal.size());
        for (const auto& record : records->arrayVal) sourceIds.insert(record.findKey("id")->strVal);
        rootMap.reserve(sourceIds.size());
        for (const auto id : sourceIds) {
            std::string fresh;
            do {
                fresh = scene.allocateFreshGuid().toHex();
            } while (sourceIds.contains(fresh) ||
                     (current && (current->records.contains(fresh) || current->retired.contains(fresh))));
            rootMap.emplace_back(id, std::move(fresh));
        }
        sortStringMap(rootMap);
        hash::FrameValue before = current ? authorEnvelopeValue(*current) : hash::FrameValue{}, after;
        bool hasRoot = false;
        const auto status = mergeAuthorEnvelopes(current ? &before : nullptr, &incoming, ownerMap, rootMap,
                                                 hasRoot, after, error, true);
        if (status != AuthorStatus::Ok) return {statusErrorCode(status), std::move(error)};
        if (hasRoot) root_ = authorEnvelopeFromValue(after);
    }
    std::vector<const AuthorEnvelope*> added;
    added.reserve(objects.size());
    // Snapshot paths can remap in place without a second map of owner payloads.
    // A Duplicate in the current scene keeps its references to the original root.
    const auto stage = [&](AuthorEnvelope& envelope) -> AuthorTransferError {
        const auto status = remapStoredAuthorEnvelope(envelope, ownerMap, rootMap, scope == Scope::Transfer, error);
        if (status != AuthorStatus::Ok) return {statusErrorCode(status), std::move(error)};
        added.push_back(&envelope);
        return {};
    };
    for (auto& [owner, envelope] : objects)
        if (auto failure = stage(envelope); failure.code) return failure;
    for (auto& e : copies) if (e.hasAuthorData)
        if (auto failure = stage(e.authorEnvelope); failure.code) return failure;
    const auto status = preflightAuthorLedger(scene.authorData(), {}, root_ ? &*root_ : nullptr, added, error);
    if (status != AuthorStatus::Ok) return {statusErrorCode(status), std::move(error)};
    return {};
}

void AuthorTransfer::publishRoot(SceneStore& scene, HistoryEntry* history) {
    if (root_) scene.publishAuthorChange(history, {}, std::move(*root_));
}

SceneStore::TransferRows::TransferRows(const SceneStore& scene, size_t count) {
    if (!count) return;
    before_ = scene.captureSelection();
    wasCustom_ = scene.hasCustomSiblingOrder_;
    const i64 available = static_cast<i64>(scene.firstSiblingOrder_) - kInvalidSiblingOrder - 1;
    const i64 rows = static_cast<i64>(count);
    if (available < rows * step_) step_ = 1;
    if (available >= rows) {
        first_ = static_cast<i32>(scene.firstSiblingOrder_ - rows * step_);
        return;
    }
    // Only a crowded prefix needs new keys. Keep its original keys for Undo.
    first_ = kInvalidSiblingOrder + 1;
    i64 last = kInvalidSiblingOrder + rows;
    for (const auto slot : scene.authoredSlots()) {
        const auto prior = scene.siblingOrders_[slot];
        if (prior > last) break;
        displaced_.push_back({scene.guids_[slot], prior, static_cast<i32>(++last)});
    }
}

void SceneStore::TransferRows::publish(SceneStore& scene, std::span<EntityId> roots, HistoryEntry& history) {
    if (roots.empty() || first_ == kInvalidSiblingOrder) return;
    scene.writeRowKeys(displaced_, wasCustom_, false);
    const auto earlier = [&](EntityId a, EntityId b) { return scene.siblingOrderOf(a) < scene.siblingOrderOf(b); };
    if (!std::is_sorted(roots.begin(), roots.end(), earlier)) std::sort(roots.begin(), roots.end(), earlier);
    scene.setSelectionWithPrimary(roots, roots.front());
    auto selection = std::move(*this).takeSelection();
    selection.after = scene.captureSelection();
    history.ops.emplace_back(std::move(selection));
}

editor::CameraTransfer SceneStore::cameraTransfer() const {
    for (const auto& [raw, params] : cameraParams_) {
        const auto slot = handles_.toDense(EntityId{raw});
        if (slot < count() && (flags_[slot] & kEntityEnabled)) return {true};
    }
    return {};
}

namespace {

editor::copy::NodeKind toCopyNodeKind(EntityKind kind) noexcept {
    using NK = editor::copy::NodeKind;
    switch (kind) {
    case EntityKind::Camera:   return NK::Camera;
    case EntityKind::Cloner:   return NK::Cloner;
    case EntityKind::Unite:    return NK::Unite;
    case EntityKind::Target:   return NK::Target;
    case EntityKind::Instance: return NK::Instance;
    default:                   return NK::Other;
    }
}

u8 toCopyFlags(u8 entityFlags, bool folded) noexcept {
    u8 f = 0u;
    if (entityFlags & kEntityVisible) f |= editor::copy::kFlagVisible;
    if (entityFlags & kEntityEnabled) f |= editor::copy::kFlagEnabled;
    if (folded)                       f |= editor::copy::kFlagFolded;
    return f;
}

} // namespace

void SceneStore::fillCopySceneInput(std::vector<editor::copy::SceneNode>& nodes,
                                    std::vector<editor::copy::ObjectRef>& refs) const {
    const u32 n = count();
    nodes.resize(n);
    refs.clear();
    for (u32 s = 0; s < n; ++s) {
        auto& nd = nodes[s];
        nd.guid          = guids_[s];
        nd.parent        = parentSlots_[s];
        nd.order         = siblingOrders_[s];
        nd.kind          = toCopyNodeKind(kinds_[s]);
        nd.flags         = toCopyFlags(flags_[s], folded_[s] != 0u);
        nd.resolvedWorld = 0u;
        nd.local         = localTransforms_[s].packedMm();
    }
    for (const auto& [raw, ip] : instanceParams_) {
        const u32 s = handles_.toDense(EntityId{raw});
        if (s < n && ip.sourceGuid.isValid()) {
            refs.push_back({s, editor::copy::RefKind::Instance, ip.sourceGuid});
        }
    }
    for (const auto& [raw, tp] : targetParams_) {
        const u32 s = handles_.toDense(EntityId{raw});
        if (s < n && tp.targetGuid.isValid()) {
            refs.push_back({s, editor::copy::RefKind::Target, tp.targetGuid});
        }
    }
    for (const auto& [raw, cp] : clonerParams_) {
        const u32 s = handles_.toDense(EntityId{raw});
        if (s < n && cp.targetGuid.isValid()) {
            const auto rk = (cp.mode == ClonerMode::Surface)
                                ? editor::copy::RefKind::ClonerActive
                                : editor::copy::RefKind::ClonerDormant;
            refs.push_back({s, rk, cp.targetGuid});
        }
    }
    for (const auto& [raw, pt] : physicsTags_) {
        const u32 s = handles_.toDense(EntityId{raw});
        if (s >= n) continue;
        for (const auto& cg : pt.colliderEntityGuids) {
            if (cg.isValid()) refs.push_back({s, editor::copy::RefKind::PhysicsCollider, cg});
        }
    }
}

namespace {
MaterialRecord freezeMaterial(const SceneStore& scene, u32 matId,
                              std::unordered_set<Guid128, Guid128Hash>& capturedTextures,
                              std::vector<TextureAssetRecord>& textures) {
    MaterialRecord material = scene.materials()[matId];
    // A generated placeholder follows the destination's own Default.
    // Authored materials always carry a UID, including imported slot zero.
    if (scene.isDefaultMaterial(matId)) material.uid = {};
    for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
        u32 assetIndex = material.mapAssets[slot];
        if (assetIndex >= scene.textureAssets().size() && material.mapGuids[slot].isValid()) {
            assetIndex = scene.findTextureAssetByGuid(material.mapGuids[slot]);
        }
        if (assetIndex >= scene.textureAssets().size()) { material.mapAssets[slot] = kInvalidU32; continue; }
        const auto& asset = scene.textureAssets()[assetIndex];
        material.mapGuids[slot] = asset.uid;
        if (capturedTextures.insert(asset.uid).second) textures.push_back(asset);
    }
    return material;
}
} // namespace

bool MaterialClipboard::capture(const SceneStore& scene, std::span<const u32> slots, bool freezeImages) {
    if (slots.empty()) return false;
    MaterialClipboard next;
    next.rows.reserve(slots.size());
    std::unordered_set<Guid128, Guid128Hash> captured;
    for (const u32 slot : slots) {
        if (slot >= scene.materials().size() || scene.isDefaultMaterial(slot)) continue;
        if (freezeImages) next.rows.push_back(freezeMaterial(scene, slot, captured, next.textures));
        else next.rows.push_back(scene.materials()[slot]);
    }
    if (next.rows.empty()) return false;
    *this = std::move(next);
    return true;
}

bool SceneClipboard::copySelected(const SceneStore& scene) {
    const auto roots = scene.selectedRoots();
    if (roots.empty()) return false; // Non-destructive no-op: preserve prior clipboard!

    std::vector<editor::copy::SceneNode> nodes;
    std::vector<editor::copy::ObjectRef> refs;
    scene.fillCopySceneInput(nodes, refs);
    std::vector<u32> selSlots;
    selSlots.reserve(roots.size());
    for (EntityId id : roots) {
        if (scene.isAlive(id)) selSlots.push_back(scene.toDense(id));
    }
    editor::copy::CapturePlan cap{};
    if (editor::copy::planClipboardCapture(nodes, selSlots, cap) != editor::copy::Status::Ok ||
        cap.installOrder.empty()) {
        return false;
    }

    clear();
    rootCount_ = static_cast<u32>(cap.roots.size());

    std::unordered_set<u32> captured;
    captured.reserve(cap.installOrder.size());
    std::unordered_set<Guid128, Guid128Hash> capturedTextures;
    auto freezeMaterialById = [&](u32 matId) {
        if (matId == kInvalidU32 || matId >= scene.materials().size()) return;
        if (frozenMaterials_.contains(matId)) return;
        frozenMaterials_.emplace(matId, freezeMaterial(scene, matId, capturedTextures, frozenTextures_));
    };

    const std::vector<CanonicalMesh>* srcMeshes = scene.canonicalMeshes();
    entries_.reserve(cap.installOrder.size());
    for (size_t i = 0; i < cap.installOrder.size(); ++i) {
        const u32 s = cap.installOrder[i];
        const EntityId id = scene.entityIds()[s];
        const bool isRoot = cap.isRootMask[i] != 0u;
        captured.insert(id.raw);
        EntitySnapshot snap = scene.snapshotEntity(id);
        snap.siblingOrder = static_cast<i32>(cap.flatRank[i]);
        if (isRoot) {
            // Preserve live world frame for top-level clipboard items even when transforms are dirty!
            snap.local      = scene.liveWorldFrame(s);
            snap.parentGuid = Guid128{};
        }
        // Freeze canonical mesh geometry directly inside SceneClipboard (independent of scene & survives New/Open!)
        if (snap.meshIndex != kInvalidU32) {
            if (srcMeshes && snap.meshIndex < srcMeshes->size()) {
                const u32 frozenKey = static_cast<u32>(frozenMeshes_.size());
                CanonicalMesh frozenCopy = (*srcMeshes)[snap.meshIndex];
                for (u32 pm : frozenCopy.materialPalette) freezeMaterialById(pm);
                frozenMeshes_.emplace(frozenKey, std::move(frozenCopy));
                snap.meshIndex = frozenKey;
            } else if (HostMeshMeta meta{}; scene.resolveMeshMeta(snap.meshIndex, meta)) {
                const u32 frozenKey = static_cast<u32>(frozenHostMeshes_.size());
                FrozenHostMesh fm{};
                fm.meta           = meta;
                const auto pal    = scene.meshMaterialPalette(snap.meshIndex);
                fm.palette.assign(pal.begin(), pal.end());
                for (u32 pm : fm.palette) freezeMaterialById(pm);
                fm.hasLocalOrigin = meta.hasLocalOrigin();
                if (fm.hasLocalOrigin) fm.localOrigin = scene.meshLocalOrigin(snap.meshIndex);
                frozenHostMeshes_.emplace(frozenKey, std::move(fm));
                snap.meshIndex = frozenKey;
            } else {
                const u32 frozenIdx = scene.cloneMeshIndex(snap.meshIndex);
                if (frozenIdx != kInvalidU32) snap.meshIndex = frozenIdx;
            }
        }
        // A Camera can own an image without a material map.
        if (snap.hasCamera) {
            const u32 index = scene.findEnvironmentAsset(snap.cameraParams.envImagePath);
            if (index < scene.textureAssets().size()) {
                const auto& asset = scene.textureAssets()[index];
                if (capturedTextures.insert(asset.uid).second) frozenTextures_.push_back(asset);
            }
        }
        // Freeze assigned (or root-inherited) material appearance AND masked material tags at Copy time!
        const u32 matToFreeze = (snap.materialId != kInvalidU32)
                                    ? snap.materialId
                                    : (isRoot ? scene.effectiveMaterialId(id) : kInvalidU32);
        if (matToFreeze != kInvalidU32 && matToFreeze < scene.materials().size()) {
            snap.materialId = matToFreeze;
            freezeMaterialById(matToFreeze);
        }
        for (const auto& tg : snap.materialTags) {
            freezeMaterialById(tg.materialId);
        }
        if (snap.hasPlantMatBinding) {
            freezeMaterialById(snap.plantMatBinding.barkMatId);
            freezeMaterialById(snap.plantMatBinding.foliageMatId);
        }
        entries_.push_back(std::move(snap));
    }
    frozenRoot_ = AuthorTransfer::reachable(scene, entries_);
    if (scene.animation().hasTracks())
        frozenMotion_.copyFrom(scene.animation(), [&](Guid128 owner) {
            return captured.contains(scene.findByGuid(owner).raw);
        });
    std::sort(frozenTextures_.begin(), frozenTextures_.end(), [&](const auto& a, const auto& b) {
        return scene.findTextureAssetByGuid(a.uid) < scene.findTextureAssetByGuid(b.uid);
    });
    return !entries_.empty();
}

namespace {
struct ClipboardTextures {
    std::unordered_map<std::string, std::string> environmentPathRemap;
    std::unordered_map<Guid128, u32, Guid128Hash> textureRemap;
    std::vector<Guid128> added;

    void bind(const SceneStore& scene, MaterialRecord& mCopy) const {
        for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
            const auto it = textureRemap.find(mCopy.mapGuids[slot]);
            mCopy.mapAssets[slot] = it != textureRemap.end() ? it->second : kInvalidU32;
            if (it != textureRemap.end()) mCopy.mapGuids[slot] = scene.textureAssets()[it->second].uid;
        }
    }
    static void rollback(SceneStore& scene, std::span<const Guid128> ids) {
        for (auto it = ids.rbegin(); it != ids.rend(); ++it) {
            const u32 idx = scene.findTextureAssetByGuid(*it);
            if (idx < scene.textureAssets().size() && !scene.isTextureReferencedLive(idx))
                scene.removeTextureAssetByGuid(*it);
        }
    }
    void restore(SceneStore& scene, std::span<const TextureAssetRecord> textures,
                 std::span<const EntitySnapshot> entries, HistoryEntry* history) {
        // The clipboard owns Copy-time image payloads independently of the source
        // scene's compactable asset table. Reuse an identical live asset, otherwise
        // publish a fresh identity without replacing another owner's texture.
        std::unordered_map<std::string, Guid128> environmentSources;
        for (const auto& entry : entries) {
            if (!entry.hasCamera || entry.cameraParams.envImagePath.empty()) continue;
            for (const auto& asset : textures) {
                if (asset.path == entry.cameraParams.envImagePath) {
                    environmentSources.emplace(asset.path, asset.uid);
                    break;
                }
            }
        }

        for (const auto& asset : textures) {
            const auto environment = environmentSources.find(asset.path);
            const bool cameraImage = environment != environmentSources.end() && environment->second == asset.uid;
            const bool pathConflict = cameraImage && !asset.encodedBytes.empty() &&
                std::any_of(scene.textureAssets().begin(), scene.textureAssets().end(), [&](const auto& live) {
                    return live.path == asset.path && (live.encodedBytes != asset.encodedBytes ||
                           live.width != asset.width || live.height != asset.height);
                });
            u32 index = scene.findTextureAssetByGuid(asset.uid);
            if (index < scene.textureAssets().size()) {
                const auto& live = scene.textureAssets()[index];
                if (!pathConflict && live.path == asset.path && live.encodedBytes == asset.encodedBytes &&
                    live.width == asset.width && live.height == asset.height) {
                    textureRemap.emplace(asset.uid, index);
                    if (cameraImage) environmentPathRemap.emplace(asset.path, live.path);
                    continue;
                }
            }
            TextureAssetRecord restored = asset;
            if (index < scene.textureAssets().size()) restored.uid = {};
            if (pathConflict) {
                do {
                    restored.uid = scene.allocateFreshGuid();
                    const size_t dot = asset.path.find_last_of('.');
                    const size_t slash = asset.path.find_last_of("/\\");
                    const std::string extension = dot != std::string::npos &&
                        (slash == std::string::npos || dot > slash) ? asset.path.substr(dot) : std::string{};
                    restored.path = "frame-clipboard/" + restored.uid.toHex() + extension;
                } while (std::any_of(scene.textureAssets().begin(), scene.textureAssets().end(), [&](const auto& live) {
                    return live.path == restored.path;
                }));
            }
            index = scene.addTextureAsset(std::move(restored));
            if (index < scene.textureAssets().size()) {
                added.push_back(scene.textureAssets()[index].uid);
            }
            textureRemap.emplace(asset.uid, index);
            if (cameraImage) environmentPathRemap.emplace(asset.path, scene.textureAssets()[index].path);
        }
        if (!history || added.empty()) return;
        HistoryCustomOp op{};
        auto payload = std::make_shared<std::vector<TextureAssetRecord>>();
        payload->reserve(added.size());
        for (const auto id : added) {
            const auto& asset = scene.textureAssets()[scene.findTextureAssetByGuid(id)];
            payload->push_back(asset);
            op.approxBytes += vectorHeapBytes(payload->back().encodedBytes) + stringHeapBytes(payload->back().path);
        }
        op.approxBytes += vectorHeapBytes(*payload) + vectorHeapBytes(added);
        op.sceneUndoFn = [ids = added](SceneStore& self) { rollback(self, ids); };
        op.sceneRedoFn = [payload](SceneStore& self) {
            for (const auto& asset : *payload) {
                if (self.findTextureAssetByGuid(asset.uid) == kInvalidU32) self.addTextureAsset(asset);
            }
        };
        history->ops.push_back(std::move(op));
    }
};
} // namespace

std::vector<EntityId> SceneClipboard::paste(SceneStore& scene, bool recordUndo, AuthorTransferError* error) const {
    if (error) *error = {};
    std::vector<EntityId> newRoots;
    if (entries_.empty()) return newRoots;

    // Build portable destination + clipboard inputs and run the single C++23 paste planner.
    std::vector<editor::copy::SceneNode> destNodes;
    std::vector<editor::copy::ObjectRef> destRefs;
    scene.fillCopySceneInput(destNodes, destRefs);

    const auto curSelRoots = scene.selectedRoots();
    std::vector<u32> destSelRoots;
    destSelRoots.reserve(curSelRoots.size());
    for (EntityId id : curSelRoots) {
        if (scene.isAlive(id)) destSelRoots.push_back(scene.toDense(id));
    }

    const u32 cn = static_cast<u32>(entries_.size());
    std::unordered_map<Guid128, u32, Guid128Hash> clipIndex;
    clipIndex.reserve(cn);
    for (u32 i = 0; i < cn; ++i) clipIndex.emplace(entries_[i].guid, i);

    std::vector<editor::copy::SceneNode> clipNodes(cn);
    std::vector<editor::copy::ObjectRef> clipRefs;
    std::vector<Guid128> freshGuids(cn);
    for (u32 i = 0; i < cn; ++i) {
        const auto& e = entries_[i];
        auto& nd = clipNodes[i];
        nd.guid          = e.guid;
        nd.parent        = kInvalidU32;
        if (e.parentGuid.isValid()) {
            if (auto it = clipIndex.find(e.parentGuid); it != clipIndex.end()) nd.parent = it->second;
        }
        nd.order         = e.siblingOrder;
        nd.kind          = toCopyNodeKind(e.kind);
        nd.flags         = toCopyFlags(e.flags, e.folded);
        nd.resolvedWorld = 0u;
        nd.local         = e.local.packedMm();
        freshGuids[i]    = scene.allocateFreshGuid();

        if (e.hasInstance && e.instanceParams.sourceGuid.isValid()) {
            clipRefs.push_back({i, editor::copy::RefKind::Instance, e.instanceParams.sourceGuid});
        }
        if (e.hasTarget && e.targetParams.targetGuid.isValid()) {
            clipRefs.push_back({i, editor::copy::RefKind::Target, e.targetParams.targetGuid});
        }
        if (e.hasCloner && e.clonerParams.targetGuid.isValid()) {
            const auto rk = (e.clonerParams.mode == ClonerMode::Surface)
                                ? editor::copy::RefKind::ClonerActive
                                : editor::copy::RefKind::ClonerDormant;
            clipRefs.push_back({i, rk, e.clonerParams.targetGuid});
        }
        if (e.hasPhysicsTag) {
            for (const auto& cg : e.physicsTag.colliderEntityGuids) {
                if (cg.isValid()) clipRefs.push_back({i, editor::copy::RefKind::PhysicsCollider, cg});
            }
        }
    }

    const u32 uniteCand = editor::copy::resolveUnitePasteParent(destNodes, destSelRoots);
    editor::PackedFrame uniteWorldMm{};
    const editor::PackedFrame* uniteWorldPtr = nullptr;
    if (uniteCand != kInvalidU32 && uniteCand < scene.count()) {
        uniteWorldMm = scene.liveWorldFrame(uniteCand).packedMm();
        uniteWorldPtr = &uniteWorldMm;
    }

    editor::copy::CopyPlan plan{};
    const auto planStatus = editor::copy::planPaste(
        destNodes, destRefs, destSelRoots, clipNodes, clipRefs, freshGuids, uniteWorldPtr, plan);
    if (planStatus == editor::copy::Status::NoOp) return newRoots;
    if (planStatus != editor::copy::Status::Ok) {
        if (error) {
            error->code = editor::copy::statusCode(planStatus);
            error->message = editor::copy::statusMessage(planStatus);
        }
        return {};
    }

    AuthorTransfer author;
    auto& guidRemap = author.owners;
    guidRemap.reserve(plan.members.size());
    for (const auto& m : plan.members) {
        guidRemap.emplace(m.sourceGuid, m.destGuid);
        const auto& e = entries_[m.sourceSlot];
        if (e.hasAuthorData) author.objects.emplace(e.guid, e.authorEnvelope);
    }

    if (auto failure = author.prepare(scene, editor::author::authorEnvelopeValue(frozenRoot_)); failure.code) {
        if (error) *error = std::move(failure);
        return {};
    }

    SceneStore::TransferRows rows(scene, recordUndo ? plan.members.size() : 0);
    HistoryEntry hist{};
    hist.label = "Paste";

    ClipboardTextures installed;
    installed.restore(scene, frozenTextures_, entries_, recordUndo ? &hist : nullptr);

    // Share existing live materials (AGENTS.md:155: Copies share material assets, NEVER duplicate immutable Default!);
    // recreate from frozen snapshot ONLY when the material is absent from the destination scene (deleted / New / Open).
    std::unordered_map<u32, u32> matIdRemap;
    std::vector<Guid128> addedMaterialGuids;
    if (!frozenMaterials_.empty()) {
        std::vector<u32> matKeys;
        matKeys.reserve(frozenMaterials_.size());
        for (const auto& [k, _] : frozenMaterials_) matKeys.push_back(k);
        std::sort(matKeys.begin(), matKeys.end());
        for (u32 origMatId : matKeys) {
            MaterialRecord mCopy = frozenMaterials_.at(origMatId);
            installed.bind(scene, mCopy);
            if (origMatId == 0u && !mCopy.uid.isValid()) {
                const u32 defId = scene.ensureDefaultMaterial();
                matIdRemap.emplace(origMatId, defId);
                continue;
            }
            u32 matchedId = kInvalidU32;
            if (mCopy.uid.isValid()) {
                const u32 byUid = scene.findMaterialByGuid(mCopy.uid);
                if (byUid < scene.materials().size() && !scene.isDefaultMaterial(byUid)) {
                    matchedId = byUid;
                }
            }
            if (matchedId == kInvalidU32) {
                for (u32 mi = 0; mi < scene.materials().size(); ++mi) {
                    if (scene.isDefaultMaterial(mi)) continue;
                    if (materialsMatchAppearance(scene, scene.materials()[mi], mCopy)) {
                        matchedId = mi;
                        break;
                    }
                }
            }
            if (matchedId != kInvalidU32) {
                matIdRemap.emplace(origMatId, matchedId);
                continue;
            }
            mCopy.uid = scene.allocateFreshGuid();
            const u32 newMatId = scene.addMaterial(mCopy);
            matIdRemap.emplace(origMatId, newMatId);
            addedMaterialGuids.push_back(mCopy.uid);
            if (recordUndo) {
                hist.ops.push_back(HistoryMaterialOp{newMatId, true, {}, mCopy});
            }
        }
    }

    HistoryMotionOp::MorphNames morphs;
    std::vector<EntityId> createdByMember(plan.members.size(), EntityId::invalid());
    std::vector<EntityId> createdSoFar;
    createdSoFar.reserve(plan.members.size());
    for (size_t mi = 0; mi < plan.members.size(); ++mi) {
        const auto& member = plan.members[mi];
        const auto& orig = entries_[member.sourceSlot];
        EntitySnapshot copy = orig;
        copy.guid = member.destGuid;
        copy.siblingOrder = rows.key(member.authoredRank);
        copy.parentGuid = member.destParent;
        if (member.overrideLocal) {
            copy.local = SceneFrame::fromMm(member.destLocal);
        }
        // Remap internal object references (Instance, Target, Surface Cloner, PhysicsTag) via object-only guidRemap
        if (copy.hasInstance && copy.instanceParams.sourceGuid.isValid()) {
            if (auto it = guidRemap.find(copy.instanceParams.sourceGuid); it != guidRemap.end()) {
                copy.instanceParams.sourceGuid = it->second;
            }
        }
        if (copy.hasTarget && copy.targetParams.targetGuid.isValid()) {
            if (auto it = guidRemap.find(copy.targetParams.targetGuid); it != guidRemap.end()) {
                copy.targetParams.targetGuid = it->second;
            }
        }
        if (copy.hasCloner && copy.clonerParams.targetGuid.isValid()) {
            if (auto it = guidRemap.find(copy.clonerParams.targetGuid); it != guidRemap.end()) {
                copy.clonerParams.targetGuid = it->second;
            }
        }
        if (copy.hasPhysicsTag) {
            for (auto& cg : copy.physicsTag.colliderEntityGuids) {
                if (auto it = guidRemap.find(cg); it != guidRemap.end()) cg = it->second;
            }
        }
        if (copy.hasAuthorData) copy.authorEnvelope = std::move(author.objects.at(orig.guid));
        // Remap frozen material IDs and regenerate fresh unique MaterialFaceTag::tagUid values!
        if (copy.materialId != kInvalidU32) {
            if (auto mit = matIdRemap.find(copy.materialId); mit != matIdRemap.end()) {
                copy.materialId = mit->second;
            }
        }
        for (auto& tg : copy.materialTags) {
            tg.tagUid = scene.allocateFreshGuid();
            if (auto mit = matIdRemap.find(tg.materialId); mit != matIdRemap.end()) {
                tg.materialId = mit->second;
            }
            editor::material::remapPatchCellKeys(tg.cellKeys, guidRemap);
        }
        for (auto& ns : copy.namedSurfaces) {
            editor::material::remapPatchCellKeys(ns.cellKeys, guidRemap);
        }
        if (copy.hasMorphTag && !copy.morphTag.uid.empty()) {
            copy.morphTag.uid = scene.allocateFreshGuid().toHex();
            if (!frozenMotion_.tracks.empty()) morphs.emplace(orig.guid, std::pair{orig.morphTag.uid, copy.morphTag.uid});
        }
        if (copy.hasPlantMatBinding) {
            if (auto mit = matIdRemap.find(copy.plantMatBinding.barkMatId); mit != matIdRemap.end()) {
                copy.plantMatBinding.barkMatId = mit->second;
            } else {
                copy.plantMatBinding.barkMatId = kInvalidU32;
            }
            if (auto mit = matIdRemap.find(copy.plantMatBinding.foliageMatId); mit != matIdRemap.end()) {
                copy.plantMatBinding.foliageMatId = mit->second;
            } else {
                copy.plantMatBinding.foliageMatId = kInvalidU32;
            }
        }
        if (copy.hasCamera) {
            const auto key = Guid128::fromHex(copy.cameraParams.envImagePath);
            if (key && installed.textureRemap.contains(*key)) {
                copy.cameraParams.envImagePath = scene.textureAssets()[installed.textureRemap.at(*key)].uid.toHex();
            } else if (const auto it = installed.environmentPathRemap.find(copy.cameraParams.envImagePath); it != installed.environmentPathRemap.end()) {
                copy.cameraParams.envImagePath = it->second;
            }
        }
        // Materialize an independent copy of the frozen mesh into destination scene (survives New/Open!)
        if (copy.meshIndex != kInvalidU32) {
            if (auto fit = frozenMeshes_.find(copy.meshIndex); fit != frozenMeshes_.end()) {
                CanonicalMesh meshCopy = fit->second;
                for (u32& pm : meshCopy.materialPalette) {
                    if (auto mit = matIdRemap.find(pm); mit != matIdRemap.end()) pm = mit->second;
                }
                const u32 appended = scene.appendCanonicalMesh(std::move(meshCopy));
                if (appended != kInvalidU32) copy.meshIndex = appended;
                else {
                    const u32 clonedIdx = scene.cloneMeshIndex(copy.meshIndex);
                    if (clonedIdx != kInvalidU32) copy.meshIndex = clonedIdx;
                }
            } else if (auto hfit = frozenHostMeshes_.find(copy.meshIndex); hfit != frozenHostMeshes_.end()) {
                const FrozenHostMesh& fm = hfit->second;
                std::vector<u32> remappedPal = fm.palette;
                for (u32& pm : remappedPal) {
                    if (auto mit = matIdRemap.find(pm); mit != matIdRemap.end()) pm = mit->second;
                }
                const u32 newMi = scene.allocHostMeshSlot(fm.meta, remappedPal,
                    fm.hasLocalOrigin ? &fm.localOrigin : nullptr);
                copy.meshIndex = newMi;
            } else {
                const u32 clonedIdx = scene.cloneMeshIndex(copy.meshIndex);
                if (clonedIdx != kInvalidU32) copy.meshIndex = clonedIdx;
            }
        }
        copy.flags = static_cast<u8>(
            (copy.flags & ~(kEntitySelected | kEntityHovered | kEntityVisible | kEntityEnabled)) |
            ((member.destFlags & editor::copy::kFlagVisible) ? kEntityVisible : 0u) |
            ((member.destFlags & editor::copy::kFlagEnabled) ? kEntityEnabled : 0u));
        const EntityId nid = scene.restoreEntitySnapshot(copy);
        if (!nid.isValid()) {
            // Atomic rollback on mid-loop restore failure: tear down entities without freezing Targets,
            // plus materials, textures, and provisional author reservations.
            scene.destroyEntitiesBatch(createdSoFar, false);
            for (size_t ri = 0; ri <= mi; ++ri) scene.authorData().discardOwner(plan.members[ri].destGuid);
            for (size_t ri = addedMaterialGuids.size(); ri-- > 0;) {
                const u32 mid = scene.findMaterialByGuid(addedMaterialGuids[ri]);
                if (mid < scene.materials().size()) scene.eraseMaterialAtAndRemap(mid);
            }
            ClipboardTextures::rollback(scene, installed.added);
            if (error) {
                error->code = "COMMAND_FAILED";
                error->message = "Paste failed while installing copied hierarchy";
            }
            return {};
        }
        createdByMember[mi] = nid;
        createdSoFar.push_back(nid);
        if (recordUndo) {
            hist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(nid)});
        }
    }

    newRoots.reserve(plan.selectedMemberIdx.size());
    for (u32 idx : plan.selectedMemberIdx) {
        if (idx < createdByMember.size() && createdByMember[idx].isValid()) {
            newRoots.push_back(createdByMember[idx]);
        }
    }

    if (!frozenMotion_.tracks.empty() || !frozenMotion_.points.empty()) {
        auto motion = frozenMotion_;
        motion.publish(scene, guidRemap, morphs);
        if (recordUndo && !motion.owners.empty()) hist.ops.emplace_back(std::move(motion));
    }
    author.publishRoot(scene, recordUndo ? &hist : nullptr);

    if (!recordUndo && !newRoots.empty()) scene.selectObjectRows(newRoots);
    if (recordUndo && !hist.ops.empty()) {
        rows.publish(scene, newRoots, hist);
        scene.commitHistory(std::move(hist));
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
    folded_.reserve(cap);
    explicitPivots_.reserve(cap);
    dirtyTransform_.reserve(cap);
    dirtyGpu_.reserve(cap);
    names_.reserve(cap);
    siblingOrders_.reserve(cap);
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
    liveMeshRefCounts_.clear();
    materialIds_.clear();
    colorRgba8_.clear();
    roughness8_.clear();
    metallic8_.clear();
    matTypes_.clear();
    flags_.clear();
    folded_.clear();
    explicitPivots_.clear();
    frozenGroupRoot_ = EntityId::invalid();
    dirtyTransform_.clear();
    dirtyGpu_.clear();
    names_.clear();
    instanceParams_.clear();
    symmetryParams_.clear();
    clonerParams_.clear();
    lightParams_.clear();
    activeSymOcc_ = {};
    lastEvaluatedOccurrences_.clear();
    siblingOrders_.clear();
    nextSiblingOrder_      = 16;
    firstSiblingOrder_     = 0;
    orderSpacing_          = 16;
    hasCustomSiblingOrder_ = false;
    cameraParams_.clear();
    cameraNavRevisions_.clear();
    livePoseOverridden_.clear();
    manualAnimOverrideRev_.clear();
    evaluatingAnimation_ = false;
    splineData_.clear();
    splinePatchParams_.clear();
    targetParams_.clear();
    extrudeParams_.clear();
    latheParams_.clear();
    sweepParams_.clear();
    booleanParams_.clear();
    uniteParams_.clear();
    paramSolidDescs_.clear();
    paramSplineDescs_.clear();
    plantParams_.clear();
    stockAssetParams_.clear();
    plantMatBindings_.clear();
    morphTags_.clear();
    physicsTags_.clear();
    curvatureTags_.clear();
    quadPatchTags_.clear();
    pendingMeshSourceRestores_.clear();
    materialTags_.clear();
    namedSurfaces_.clear();
    entityErrors_.clear();
    entityMeshLocalOrigin_.clear();
    lastGeneratorErrors_.clear();
    resolvedSplineSummaries_.clear();
    lastLodViews_.clear();
    booleanEvalReports_.clear();
    opaqueObjectParams_.clear();
    doc_.reset();
    authorData_.clear();
    fields_.clear();
    programs_.clear();
    unknownHashRecords_.clear();
    resetViewShading();
    savedDisplayUnit_ = kMillimeters;
    savedActiveViewIndex_ = 0u;
    savedSingleView_ = true;
    savedRescaleUnit_ = kMillimeters;
    savedHashCamera_.clear();
    animation_.clear();
    cadGeneratorRevision_    = 1;
    lastCadEvalGenRev_       = 0;
    lastCadEvalStructRev_    = 0;
    lastCadEvalTransformRev_ = 0;
    pendingAutoLodEntities_.clear();
    lastCsgEvalCache_.clear();
    lastParamSolidCache_.clear();
    meshSlotRev_.clear();
    cadStructureRevision_ = 1;
    profileUsers_.clear();
    pendingCadOwners_.clear();
    dirtyWhileDisabledCad_.clear();
    profileGraphRevision_ = scopedCadRevision_ = 0;
    pendingSweepPreviews_.clear();
    sweepPreviewHistoryRev_ = historyReplayRevision_;
    depthOrder_.clear();
    levelOffsets_.clear();
    childOffsets_.clear();
    childSlots_.clear();
    childIndexRevision_ = 0;
    hierarchyWork_.clear();
    dirtyTransformList_.clear();
    dirtyGpuList_.clear();
    deltaCreatedGuids_.clear();
    deltaDeletedGuids_.clear();
    surfaceCdfCache_.clear();
    hostMeshMeta_.clear();
    hostMeshPalettes_.clear();
    hostMeshLocalOrigins_.clear();
    ++hostMeshMetaRevision_;
    guidMap_.clear();
    clearMaterials();
    cancelTransfer();
    if (history_.recording()) {
        for (const auto& e : history_.pending()) evictHostLeases(e);
        history_.close();
        batchSelection_ = {};
    }
    clearHistory();
    primarySelected_ = EntityId::invalid();
    hovered_ = EntityId::invalid();
    selectedCount_ = 0;
    selectedList_.clear();
    ++selectionRevision_;
    solo_.clear();
    depthOrderDirty_ = true;
    allTransformsDirty_ = true;
    fullGpuUploadPending_ = true;
    gpuOrigin_ = {0.0, 0.0, 0.0};
    floatingOrigin_.reset();
    ++structureRevision_;
    ++cadStructureRevision_;
    ++transformRevision_;
    ++visibilityRevision_;
    ++lightRevision_;
    ++documentGeneration_;
}

void SceneStore::clearMaterials() {
    materials_.clear();
    generatedDefaultMaterial_ = {};
    shelfSelection_.reset();
    textureAssets_.clear();
    materialGuidMap_.clear();
    assetGuidMap_.clear();
    hiddenTextureCards_.clear();
    historyTextureBytes_ = 0;
    ++materialRevision_;
}

Mat4d SceneStore::initialCubicProjectionForWorld(const Mat4d& world) {
    Mat4d linear = world;
    linear.m[12] = 0.0;
    linear.m[13] = 0.0;
    linear.m[14] = 0.0;
    const Mat4d axes = Mat4d::polarDecomposeBasis(linear);
    const Mat4d invLin = Mat4d::inverseAffine(linear);
    return Mat4d::mulAffine(invLin, axes);
}

u32 SceneStore::addTextureAsset(TextureAssetRecord asset) {
    if (!asset.uid.isValid()) {
        asset.uid = allocateFreshGuid();
    }
    hiddenTextureCards_.erase(asset.uid);
    if (auto it = assetGuidMap_.find(asset.uid); it != assetGuidMap_.end()) {
        textureAssets_[it->second] = std::move(asset);
        refreshHistoryTextureBytes();
        if (!historyReplay_) enforceHistoryBudget();
        ++materialRevision_;
        return it->second;
    }
    const u32 idx = static_cast<u32>(textureAssets_.size());
    assetGuidMap_.emplace(asset.uid, idx);
    textureAssets_.push_back(std::move(asset));
    refreshHistoryTextureBytes();
    if (!historyReplay_) enforceHistoryBudget();
    ++materialRevision_;
    return idx;
}

bool SceneStore::removeTextureAssetByGuid(Guid128 guid) {
    if (!guid.isValid()) return false;
    const auto it = assetGuidMap_.find(guid);
    if (it == assetGuidMap_.end()) return false;
    const u32 idx = it->second;
    hiddenTextureCards_.erase(guid);
    if (idx + 1u == textureAssets_.size()) {
        assetGuidMap_.erase(it);
        textureAssets_.pop_back();
    } else {
        for (auto& m : materials_) captureMaterialTextureGuids(m);
        textureAssets_.erase(textureAssets_.begin() + static_cast<ptrdiff_t>(idx));
        assetGuidMap_.clear();
        for (u32 i = 0; i < static_cast<u32>(textureAssets_.size()); ++i) {
            assetGuidMap_[textureAssets_[i].uid] = i;
        }
        for (auto& m : materials_) resolveMaterialTextureGuids(m);
    }
    refreshHistoryTextureBytes();
    ++materialRevision_;
    fullGpuUploadPending_ = true;
    return true;
}

u32 SceneStore::deduplicateOrAddTextureAsset(TextureAssetRecord asset) {
    for (u32 i = 0; i < static_cast<u32>(textureAssets_.size()); ++i) {
        const auto& existing = textureAssets_[i];
        if (!asset.path.empty() && !existing.path.empty() && existing.path == asset.path &&
            (asset.encodedBytes.empty() || existing.encodedBytes.empty() || existing.encodedBytes == asset.encodedBytes)) {
            hiddenTextureCards_.erase(existing.uid);
            return i;
        }
        if (!asset.encodedBytes.empty() && existing.encodedBytes == asset.encodedBytes &&
            (asset.path.empty() || existing.path == asset.path)) {
            hiddenTextureCards_.erase(existing.uid);
            return i;
        }
    }
    return addTextureAsset(std::move(asset));
}

bool SceneStore::isTextureReferencedLive(u32 assetIdx) const {
    if (assetIdx >= textureAssets_.size()) return false;
    const Guid128 guid = textureAssets_[assetIdx].uid;
    for (const auto& mat : materials_) {
        for (u32 s = 0; s < kMapSlotCount; ++s) {
            if (mat.mapAssets[s] == assetIdx || (guid.isValid() && mat.mapGuids[s] == guid)) return true;
        }
    }
    for (const auto& [id, camera] : cameraParams_) {
        if (findEnvironmentAsset(camera.envImagePath) == assetIdx) return true;
    }
    return false;
}

u32 SceneStore::findEnvironmentAsset(std::string_view reference) const {
    if (reference.empty()) return kInvalidU32;
    if (const auto guid = Guid128::fromHex(reference)) {
        const u32 index = findTextureAssetByGuid(*guid);
        if (index != kInvalidU32) return index;
    }
    for (u32 i = 0; i < textureAssets_.size(); ++i)
        if (textureAssets_[i].path == reference) return i;
    return kInvalidU32;
}

u32 SceneStore::findTextureAssetByGuid(Guid128 guid) const {
    auto it = assetGuidMap_.find(guid);
    return it != assetGuidMap_.end() ? it->second : kInvalidU32;
}

u32 SceneStore::ensureDefaultMaterial() {
    if (isDefaultMaterial(0u)) return 0u;
    MaterialRecord def{};
    def.uid  = allocateFreshGuid();
    def.name = MaterialRecord::generatedName;

    if (materials_.empty()) {
        const u32 id = addMaterial(std::move(def));
        generatedDefaultMaterial_ = materials_[id].uid;
        return id;
    }

    spliceMaterialsAndRemap(0, 0, {&def, 1});
    generatedDefaultMaterial_ = def.uid;
    return 0u;
}

bool SceneStore::hasUnusedGeneratedDefault(std::span<const CanonicalMesh> meshes) const {
    if (!isDefaultMaterial(0)) return false;
    const auto& first = materials_.front();
    return first.omitGeneratedDefault(isMaterialReferencedLive(0, meshes),
        std::ranges::any_of(animation_.tracks(), [&](const auto& track) { return track.targetGuid == first.uid; }));
}

u32 SceneStore::addMaterial(MaterialRecord mat) {
    captureMaterialTextureGuids(mat);
    if (!mat.uid.isValid()) {
        mat.uid = allocateFreshGuid();
        // Direct native construction of a placeholder has no UID. An imported
        // or authored UID is always editable, even for an identical first row.
        if (materials_.empty() && mat.omitGeneratedDefault()) generatedDefaultMaterial_ = mat.uid;
    }
    if (auto it = materialGuidMap_.find(mat.uid); it != materialGuidMap_.end()) {
        // An authored replacement owns this UID even if its values match.
        if (generatedDefaultMaterial_ == mat.uid) generatedDefaultMaterial_ = {};
        materials_[it->second] = std::move(mat);
        refreshHistoryTextureBytes();
        if (!historyReplay_) enforceHistoryBudget();
        ++materialRevision_;
        return it->second;
    }
    const u32 idx = static_cast<u32>(materials_.size());
    materialGuidMap_.emplace(mat.uid, idx);
    materials_.push_back(std::move(mat));
    refreshHistoryTextureBytes();
    if (!historyReplay_) enforceHistoryBudget();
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
    if (isDefaultMaterial(materialId)) return; // Frame contract: Default material is strictly immutable!
    const Guid128 oldUid = materials_[materialId].uid;
    materials_[materialId] = mat;
    if (!materials_[materialId].uid.isValid()) materials_[materialId].uid = oldUid;
    captureMaterialTextureGuids(materials_[materialId]);
    materialGuidMap_.erase(oldUid);
    materialGuidMap_[materials_[materialId].uid] = materialId;
    refreshHistoryTextureBytes();
    if (!historyReplay_) enforceHistoryBudget();
    ++materialRevision_;
}

void SceneStore::updateMaterialWithUndo(u32 materialId, const MaterialRecord& beforeMat, const MaterialRecord& afterMat) {
    if (materialId >= materials_.size() || isDefaultMaterial(materialId)) return;
    if (materialsEqualExact(beforeMat, afterMat)) return;
    // Keep the before-image's resources until the new history entry owns its
    // leases; a budget check in updateMaterial must not retire them midway.
    ScopedHistoryReplay pendingHistory(historyReplay_);
    updateMaterial(materialId, afterMat);
    HistoryEntry h{};
    h.label = "Edit Material";
    h.ops.push_back(HistoryMaterialOp{materialId, false, beforeMat, materials_[materialId]});
    commitHistory(std::move(h));
}

MaterialShelfSelection SceneStore::snapshotShelf(std::span<const u32> indices, editor::material::ShelfFocus focus) const {
    const auto uid = [&](u32 slot) { return slot < materials_.size() ? materials_[slot].uid : Guid128{}; };
    MaterialShelfSelection snapshot{uid(focus.active), uid(focus.anchor), {}};
    snapshot.members.reserve(indices.size());
    for (const u32 slot : indices)
        if (slot < materials_.size() && !isDefaultMaterial(slot)) snapshot.members.push_back(uid(slot));
    return snapshot;
}

std::optional<MaterialShelfSelection> SceneStore::takeShelfSelection() {
    auto result = std::move(shelfSelection_);
    shelfSelection_.reset();
    return result;
}

void SceneStore::rememberShelfSelection(HistoryEntry& history, MaterialShelfSelection before, MaterialShelfSelection after) {
    HistoryCustomOp op{};
    op.approxBytes += vectorHeapBytes(before.members) + vectorHeapBytes(after.members);
    op.sceneUndoFn = [before = std::move(before)](SceneStore& self) { self.shelfSelection_ = before; };
    op.sceneRedoFn = [after = std::move(after)](SceneStore& self) { self.shelfSelection_ = after; };
    op.sceneRedoFn(*this);
    history.ops.push_back(std::move(op));
}

u32 SceneStore::insertMaterialCopiesWithUndo(const MaterialClipboard& source, editor::material::ShelfInsert placement,
                                             std::optional<MaterialShelfSelection> selection) {
    if (source.rows.empty() || placement.first > materials_.size() ||
        source.rows.size() > kInvalidU32 - materials_.size()) return kInvalidU32;
    ScopedHistoryReplay pendingHistory(historyReplay_);
    HistoryEntry history{};
    history.label = source.rows.size() == 1 ? "Add Material" : "Add Materials";
    ClipboardTextures installed;
    if (!source.textures.empty()) installed.restore(*this, source.textures, {}, &history);
    auto rows = std::make_shared<std::vector<MaterialRecord>>(source.rows);
    HistoryCustomOp op{};
    op.approxBytes += vectorHeapBytes(*rows);
    for (u32 i = 0; i < rows->size(); ++i) {
        auto& row = (*rows)[i];
        if (!source.textures.empty()) installed.bind(*this, row);
        row.uid = allocateFreshGuid();
        row.isRuntimeExternal = false;
        row.name = placement.name(i);
        captureMaterialTextureGuids(row);
        op.approxBytes += stringHeapBytes(row.name);
    }
    op.textureLeases = materialTextureLeases(*rows);
    op.sceneUndoFn = [rows](SceneStore& self) {
        // A normal undo is one contiguous splice. Resolve by identity so
        // independent rows added after the paste cannot be erased with it.
        for (size_t end = rows->size(); end;) {
            u32 begin = self.findMaterialByGuid((*rows)[--end].uid);
            if (begin == kInvalidU32) continue;
            const u32 after = begin + 1;
            while (end && begin && self.materials_[begin - 1].uid == (*rows)[end - 1].uid) {
                --begin;
                --end;
            }
            self.spliceMaterialsAndRemap(begin, after - begin, {});
        }
    };
    op.sceneRedoFn = [rows, first = placement.first](SceneStore& self) {
        self.spliceMaterialsAndRemap(first, 0, *rows);
    };
    op.sceneRedoFn(*this);
    history.ops.push_back(std::move(op));
    if (selection) {
        MaterialShelfSelection next{rows->front().uid, rows->front().uid, {}};
        next.members.reserve(rows->size());
        for (const auto& row : *rows) next.members.push_back(row.uid);
        rememberShelfSelection(history, std::move(*selection), std::move(next));
    }
    commitHistory(std::move(history));
    return placement.first;
}

bool SceneStore::renameMaterialWithUndo(u32 materialId, std::string newName) {
    if (materialId >= materials_.size()) return false;
    std::string trimmed, err;
    if (editor::material::validateRename(newName, isDefaultMaterial(materialId), trimmed, err) != editor::material::Status::Ok) {
        return false;
    }
    if (materials_[materialId].name == trimmed) return false;
    editor::history::MaterialDeltaEdit delta{};
    delta.opKind     = editor::history::MaterialOpKind::Rename;
    delta.targetGuid = materials_[materialId].uid;
    delta.beforeName = materials_[materialId].name;
    delta.afterName  = trimmed;
    materials_[materialId].name = std::move(trimmed);
    ++materialRevision_;
    HistoryEntry h{};
    h.label = "Rename Material";
    h.ops.push_back(std::move(delta));
    commitHistory(std::move(h));
    return true;
}

u32 SceneStore::assignColorTextureWithUndo(EntityId id, u32 asset, bool alpha) {
    if (!isAlive(id) || asset >= textureAssets_.size()) return kInvalidU32;
    MaterialRecord texture;
    texture.l = 100;
    texture.editMap(kMapColor, asset, textureAssets_[asset].uid, {.load = true, .alpha = alpha});
    u32 mid = kInvalidU32;
    for (u32 i = 0; i < materials_.size(); ++i) {
        if (materials_[i].mapAssets[kMapColor] == asset && materialsMatchAppearance(*this, materials_[i], texture)) {
            mid = i;
            break;
        }
    }
    const UndoMark mark = undoMark();
    if (mid == kInvalidU32) {
        texture.name = "mat" + std::to_string(materials_.size());
        mid = addMaterialWithUndo(std::move(texture));
    }
    setEntityMaterialWithUndo({&id, 1}, mid, &mid);
    coalesceUndoEntriesSince(mark, "Assign Texture");
    return mid;
}

bool SceneStore::materialHasUv(u32 materialId, std::span<const CanonicalMesh> meshes) const {
    if (materialId >= materials_.size()) return false;
    if (meshes.empty() && canonicalMeshesMut_) meshes = *canonicalMeshesMut_;
    for (u32 i = 0; i < count(); ++i) {
        const u32 mi = meshIndices_[i];
        bool meshHasUv = false;
        if (!meshes.empty()) {
            meshHasUv = (mi < meshes.size() && meshes[mi].hasAuthoredUv && !meshes[mi].uvs.empty());
        } else if (HostMeshMeta meta{}; resolveMeshMeta(mi, meta)) {
            meshHasUv = meta.hasUvs();
        }
        if (!meshHasUv) {
            const auto* patch = splinePatchParams(entityIds_[i]);
            if (!patch || !patch->hasPatchUV) continue;
        }
        // As in frameMaterialUV, the first tagged owner defines the UV context.
        for (u32 slot = i, depth = 0; slot < count() && depth++ < count(); slot = parentSlots_[slot]) {
            if (materialIds_[slot] == materialId) return true;
            const auto* tags = materialTags(entityIds_[slot]);
            if (tags) for (const auto& tag : *tags) if (tag.materialId == materialId) return true;
            const auto owner = meshIndices_[slot];
            const auto palette = owner < meshes.size() ? std::span<const u32>(meshes[owner].materialPalette)
                                                       : meshMaterialPalette(owner);
            if (std::find(palette.begin(), palette.end(), materialId) != palette.end()) return true;
            if (!palette.empty() || (tags && !tags->empty()) || materialIds_[slot] < materials_.size()) break;
        }
    }
    return false;
}

bool SceneStore::setMaterialMapAssetWithUndo(u32 materialId, u32 mapSlot, u32 assetIdx, MaterialMapEdit edit) {
    if (materialId >= materials_.size() || isDefaultMaterial(materialId) || mapSlot >= kMapSlotCount || assetIdx >= textureAssets_.size()) return false;
    const MaterialRecord before = materials_[materialId];
    MaterialRecord after = before;
    const Guid128 assignedGuid = textureAssets_[assetIdx].uid;
    if (!after.editMap(mapSlot, assetIdx, assignedGuid, edit)) return true;
    const bool wasHidden = assignedGuid.isValid() && hiddenTextureCards_.contains(assignedGuid);
    if (wasHidden) hiddenTextureCards_.erase(assignedGuid);

    ScopedHistoryReplay pendingHistory(historyReplay_);
    updateMaterial(materialId, after);
    HistoryEntry h{};
    h.label = "Assign Texture Map";
    h.ops.push_back(HistoryMaterialOp{materialId, false, before, materials_[materialId]});
    if (wasHidden) {
        editor::history::MaterialDeltaEdit visOp{};
        visOp.opKind          = editor::history::MaterialOpKind::HiddenCards;
        visOp.hideBefore      = true;
        visOp.hideAfter       = false;
        visOp.cardTextureUids = {assignedGuid};
        h.ops.push_back(std::move(visOp));
    }
    commitHistory(std::move(h));
    return true;
}

bool SceneStore::clearMaterialMapWithUndo(u32 materialId, u32 mapSlot) {
    if (materialId >= materials_.size() || isDefaultMaterial(materialId) || mapSlot >= kMapSlotCount) return false;
    const MaterialRecord before = materials_[materialId];
    MaterialRecord after = before;
    if (!after.editMap(mapSlot, kInvalidU32)) return false;

    ScopedHistoryReplay pendingHistory(historyReplay_);
    updateMaterial(materialId, after);

    // Hide any texture card whose LAST live reference was explicitly cleared (restorable via Undo!).
    std::vector<Guid128> newlyHidden;
    for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
        const u32 ai = before.mapAssets[slot];
        if (ai != after.mapAssets[slot] && ai < textureAssets_.size() && !isTextureReferencedLive(ai)) {
            const Guid128 g = textureAssets_[ai].uid;
            if (g.isValid() && !hiddenTextureCards_.contains(g)) {
                hiddenTextureCards_.insert(g);
                newlyHidden.push_back(g);
            }
        }
    }

    HistoryEntry h{};
    h.label = "Clear Texture Map";
    h.ops.push_back(HistoryMaterialOp{materialId, false, before, materials_[materialId]});
    if (!newlyHidden.empty()) {
        editor::history::MaterialDeltaEdit visOp{};
        visOp.opKind          = editor::history::MaterialOpKind::HiddenCards;
        visOp.hideBefore      = false;
        visOp.hideAfter       = true;
        visOp.cardTextureUids = std::move(newlyHidden);
        h.ops.push_back(std::move(visOp));
    }
    commitHistory(std::move(h));
    return true;
}

u32 SceneStore::findIdenticalMaterial(u32 matId, bool includeDefault) const {
    if (matId >= materials_.size()) return kInvalidU32;
    for (u32 i = 0; i < materials_.size(); ++i) {
        if (i == matId || (!includeDefault && isDefaultMaterial(i))) continue;
        if (materialsMatchAppearance(*this, materials_[i], materials_[matId]) &&
            ((includeDefault && isDefaultMaterial(i)) || isMaterialReferencedLive(i))) return i;
    }
    return kInvalidU32;
}

u32 SceneStore::countMaterialUsers(u32 matId) const {
    if (matId >= materials_.size()) return 0u;
    u32 users = static_cast<u32>(std::ranges::count(materialIds_, matId));
    for (const auto& [rawId, tags] : materialTags_) {
        const u32 slot = handles_.toDense(EntityId{rawId});
        if (slot == kInvalidU32) continue;
        for (const auto& tag : tags) {
            // HASH stores the base both as a tag and in the owner's render slot.
            if (tag.materialId == matId &&
                (materialIds_[slot] != matId || !isUnmaskedMaterialTag(tag))) ++users;
        }
    }
    return users;
}

u32 SceneStore::beginAutoSplitMaterialEdit(u32 matId,
                                           std::span<const EntityId> targetEntities,
                                           std::vector<std::pair<EntityId, u32>>& outBeforeAssigns) {
    outBeforeAssigns.clear();
    if (matId >= materials_.size()) return kInvalidU32;

    std::vector<EntityId> validTargets;
    validTargets.reserve(targetEntities.size());
    for (EntityId eid : targetEntities) {
        if (!isAlive(eid)) continue;
        const u32 sl = handles_.toDense(eid);
        const u32 curM = materialIds_[sl];
        if (curM == matId || (isDefaultMaterial(matId) && curM == kInvalidU32)) {
            validTargets.push_back(eid);
        }
    }

    editor::material::AutoSplitInput splitIn{};
    splitIn.isDefault      = isDefaultMaterial(matId);
    splitIn.hasTargetTag   = !validTargets.empty();
    splitIn.hasTargetOwner = false;
    splitIn.userCount      = countMaterialUsers(matId);
    splitIn.targetCount    = static_cast<u32>(validTargets.size());
    if (!editor::material::shouldAutoSplitMaterial(splitIn)) return kInvalidU32;

    MaterialRecord cloned = materials_[matId];
    cloned.uid  = Guid128{};
    cloned.name = "mat" + std::to_string(materials_.size());
    const u32 tempId = addMaterial(std::move(cloned));
    if (tempId >= materials_.size()) return kInvalidU32;
    if (animation_.hasTracks()) {
        const auto source = materials_[matId].uid;
        HistoryMotionOp motion;
        motion.copyFrom(animation_, [&](Guid128 uid) { return source == uid; });
        motion.publish(*this, {{source, materials_[tempId].uid}}, {});
    }

    for (EntityId eid : validTargets) {
        const u32 sl = handles_.toDense(eid);
        outBeforeAssigns.emplace_back(eid, materialIds_[sl]);
        setEntityMaterial(eid, tempId);
    }
    if (!outBeforeAssigns.empty()) fullGpuUploadPending_ = true;
    ++materialRevision_;
    return tempId;
}

void SceneStore::rollbackAutoSplitMaterialEdit(u32 tempMatId,
                                               std::span<const std::pair<EntityId, u32>> beforeAssigns) {
    for (const auto& [eid, prevMat] : beforeAssigns) {
        if (!isAlive(eid)) continue;
        setEntityMaterial(eid, prevMat);
    }
    if (tempMatId < materials_.size() && !isDefaultMaterial(tempMatId)) {
        if (animation_.hasTracks()) animation_.removeAllTracksFor(materials_[tempMatId].uid);
        materials_.erase(materials_.begin() + tempMatId);
        materialGuidMap_.clear();
        for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
        for (u32 i = 0; i < count(); ++i) {
            if (materialIds_[i] == tempMatId) {
                materialIds_[i] = kInvalidU32;
                markDirtySlot(i);
            } else if (materialIds_[i] != kInvalidU32 && materialIds_[i] > tempMatId) {
                --materialIds_[i];
                markDirtySlot(i);
            }
        }
        for (auto it = materialTags_.begin(); it != materialTags_.end();) {
            auto& tags = it->second;
            for (auto tit = tags.begin(); tit != tags.end();) {
                if (tit->materialId == tempMatId) tit = tags.erase(tit);
                else {
                    if (tit->materialId != kInvalidU32 && tit->materialId > tempMatId) --tit->materialId;
                    ++tit;
                }
            }
            if (tags.empty()) it = materialTags_.erase(it);
            else ++it;
        }
        for (auto& [rawId, bind] : plantMatBindings_) {
            (void)rawId;
            if (bind.barkMatId == tempMatId) bind.barkMatId = kInvalidU32;
            else if (bind.barkMatId != kInvalidU32 && bind.barkMatId > tempMatId) --bind.barkMatId;
            if (bind.foliageMatId == tempMatId) bind.foliageMatId = kInvalidU32;
            else if (bind.foliageMatId != kInvalidU32 && bind.foliageMatId > tempMatId) --bind.foliageMatId;
        }
        if (canonicalMeshesMut_) {
            bool palMod = false;
            for (auto& m : *canonicalMeshesMut_) {
                for (u32& gMid : m.materialPalette) {
                    if (gMid == tempMatId) { gMid = 0u; palMod = true; }
                    else if (gMid != kInvalidU32 && gMid > tempMatId) { --gMid; palMod = true; }
                }
            }
            if (palMod) ++meshPaletteRevision_;
        }
    }
    fullGpuUploadPending_ = true;
    ++materialRevision_;
}

u32 SceneStore::commitAutoSplitMaterialEdit(u32 tempMatId,
                                            u32 origMatId,
                                            std::span<const std::pair<EntityId, u32>> beforeAssigns,
                                            bool rejoin) {
    if (tempMatId >= materials_.size()) return origMatId;

    // Auto-rejoin if edited material matches an existing material (including Default or origMatId!)
    const u32 matchId = rejoin ? findIdenticalMaterial(tempMatId, true) : kInvalidU32;
    if (matchId != kInvalidU32) {
        u32 finalId = (matchId > tempMatId) ? (matchId - 1u) : matchId;
        rollbackAutoSplitMaterialEdit(tempMatId, beforeAssigns);
        if (finalId != origMatId && !beforeAssigns.empty()) {
            std::vector<EntityId> targets;
            targets.reserve(beforeAssigns.size());
            for (const auto& [eid, pm] : beforeAssigns) targets.push_back(eid);
            setEntityMaterialWithUndo(targets, finalId, &finalId);
        }
        return finalId;
    }

    // Material genuinely diverged -> commit ONE unified Undo entry covering split creation + assignment!
    MaterialRecord finalMat = materials_[tempMatId];
    captureMaterialTextureGuids(finalMat);
    std::vector<std::pair<Guid128, u32>> beforeGuidAssigns;
    beforeGuidAssigns.reserve(beforeAssigns.size());
    for (const auto& [eid, prevMat] : beforeAssigns) {
        if (isAlive(eid)) beforeGuidAssigns.emplace_back(guids_[handles_.toDense(eid)], prevMat);
    }

    std::vector<AnimationTrack> splitTracks;
    for (const auto& t : animation_.tracks()) if (t.targetGuid == finalMat.uid) splitTracks.push_back(t);
    HistoryCustomOp cop{};
    cop.approxBytes = sizeof(MaterialRecord) * 2u + stringHeapBytes(finalMat.name) +
                      beforeGuidAssigns.size() * sizeof(decltype(beforeGuidAssigns)::value_type) * 2u + 128u;
    cop.approxBytes += AnimationSystem::trackSnapshotBytes(splitTracks);
    cop.textureLeases = materialTextureLeases(std::span<const MaterialRecord>(&finalMat, 1u));
    cop.sceneUndoFn = [tempMatId, beforeGuidAssigns](SceneStore& self) {
        std::vector<std::pair<EntityId, u32>> live;
        live.reserve(beforeGuidAssigns.size());
        for (const auto& [g, pm] : beforeGuidAssigns) {
            EntityId eid = self.findByGuid(g);
            if (eid.isValid()) live.emplace_back(eid, pm);
        }
        self.rollbackAutoSplitMaterialEdit(tempMatId, live);
    };
    cop.sceneRedoFn = [tempMatId, finalMat, beforeGuidAssigns, splitTracks = std::move(splitTracks)](SceneStore& self) {
        const u32 insertIdx = std::min<u32>(tempMatId, static_cast<u32>(self.materials_.size()));
        MaterialRecord restored = finalMat;
        self.resolveMaterialTextureGuids(restored);
        self.materials_.insert(self.materials_.begin() + insertIdx, std::move(restored));
        if (!splitTracks.empty()) {
            auto& tracks = self.animation_.tracksMut();
            tracks.insert(tracks.end(), splitTracks.begin(), splitTracks.end());
        }
        self.materialGuidMap_.clear();
        for (u32 i = 0; i < self.materials_.size(); ++i) self.materialGuidMap_[self.materials_[i].uid] = i;
        for (u32 i = 0; i < self.count(); ++i) {
            if (self.materialIds_[i] != kInvalidU32 && self.materialIds_[i] >= insertIdx) {
                ++self.materialIds_[i];
                self.markDirtySlot(i);
            }
        }
        for (auto& [rawId, tags] : self.materialTags_) {
            (void)rawId;
            for (auto& tg : tags) {
                if (tg.materialId != kInvalidU32 && tg.materialId >= insertIdx) ++tg.materialId;
            }
        }
        for (auto& [rawId, bind] : self.plantMatBindings_) {
            (void)rawId;
            if (bind.barkMatId != kInvalidU32 && bind.barkMatId >= insertIdx) ++bind.barkMatId;
            if (bind.foliageMatId != kInvalidU32 && bind.foliageMatId >= insertIdx) ++bind.foliageMatId;
        }
        if (self.canonicalMeshesMut_) {
            bool palMod = false;
            for (auto& m : *self.canonicalMeshesMut_) {
                for (u32& gMid : m.materialPalette) {
                    if (gMid != kInvalidU32 && gMid >= insertIdx) { ++gMid; palMod = true; }
                }
            }
            if (palMod) ++self.meshPaletteRevision_;
        }
        for (const auto& [g, pm] : beforeGuidAssigns) {
            (void)pm;
            EntityId eid = self.findByGuid(g);
            if (eid.isValid()) self.setEntityMaterial(eid, insertIdx);
        }
        self.fullGpuUploadPending_ = true;
        ++self.materialRevision_;
    };
    HistoryEntry entry{"Split & Edit Material", {}};
    entry.ops.emplace_back(std::move(cop));
    commitHistory(std::move(entry));
    return tempMatId;
}

// Material renumbering preserves bindings by entity GUID. Mesh palettes and
// triangle assignments are restored separately by the operation that changed them.
static void visitLibraryMaterials(auto& plants, auto& stock, auto&& apply) {
    const auto visit = [&](auto& records) {
        for (auto& [id, params] : records)
            for (auto& slot : params.librarySlots) apply(id, slot);
    };
    visit(plants);
    visit(stock);
}

struct SceneStore::MaterialBindingsSnapshot {
    struct Palette {
        u32 mesh;
        std::vector<u32> slots;
        std::optional<FaceMaterialSlots> faces;
    };
    struct LibraryBinding {
        Guid128 owner;
        std::string slot;
        std::string material;
    };
    Guid128 generatedDefault;
    std::vector<Palette> palettes;
    std::vector<LibraryBinding> library;
    std::vector<MaterialRecord> materials;
    std::vector<std::pair<Guid128, u32>> assignments;
    std::vector<std::pair<Guid128, std::vector<MaterialFaceTag>>> faceTags;
    std::vector<std::pair<Guid128, PlantMaterialBinding>> plantBindings;

    explicit MaterialBindingsSnapshot(const SceneStore& self)
        : generatedDefault(self.generatedDefaultMaterial_), materials(self.materials_) {
        for (auto& material : materials) self.captureMaterialTextureGuids(material);
        assignments.reserve(self.count());
        for (u32 i = 0; i < self.count(); ++i) {
            if (self.materialIds_[i] != kInvalidU32) assignments.emplace_back(self.guids_[i], self.materialIds_[i]);
        }
        faceTags.reserve(self.materialTags_.size());
        for (const auto& [rawId, tags] : self.materialTags_) {
            const EntityId eid{rawId};
            if (self.isAlive(eid)) faceTags.emplace_back(self.guids_[self.handles_.toDense(eid)], tags);
        }
        plantBindings.reserve(self.plantMatBindings_.size());
        for (const auto& [rawId, bind] : self.plantMatBindings_) {
            const EntityId eid{rawId};
            if (self.isAlive(eid)) plantBindings.emplace_back(self.guids_[self.handles_.toDense(eid)], bind);
        }
    }

    u64 historyBytes() const {
        u64 bytes = vectorHeapBytes(materials) + vectorHeapBytes(assignments) +
                    vectorHeapBytes(faceTags) + vectorHeapBytes(plantBindings) + 256u;
        bytes += vectorHeapBytes(palettes) + vectorHeapBytes(library);
        for (const auto& p : palettes) bytes += vectorHeapBytes(p.slots) + (p.faces ? p.faces->heapBytes() : 0);
        for (const auto& binding : library) bytes += stringHeapBytes(binding.slot) + stringHeapBytes(binding.material);
        for (const auto& m : materials) bytes += stringHeapBytes(m.name);
        for (const auto& [g, tags] : faceTags) {
            (void)g;
            bytes += vectorHeapBytes(tags);
            for (const auto& tag : tags) bytes += materialTagHeapBytes(tag);
        }
        return bytes;
    }

    void restore(SceneStore& self) const {
        std::vector<Guid128> previous;
        previous.reserve(self.materials_.size());
        for (const auto& m : self.materials_) previous.push_back(m.uid);
        self.generatedDefaultMaterial_ = generatedDefault;
        const auto extRemap = self.replaceMaterialsPreservingExternal(materials);
        std::vector<std::pair<u32, u32>> extEntMats;
        std::vector<std::pair<u32, std::vector<MaterialFaceTag>>> extFaceTags;
        if (!extRemap.empty()) {
            for (u32 i = 0; i < self.count(); ++i) {
                if (auto it = extRemap.find(self.materialIds_[i]); it != extRemap.end()) {
                    extEntMats.emplace_back(i, it->second);
                }
            }
            for (const auto& [rawId, tags] : self.materialTags_) {
                if (!self.isAlive(EntityId{rawId})) continue;
                std::vector<MaterialFaceTag> remapped;
                for (const auto& tg : tags) {
                    if (auto it = extRemap.find(tg.materialId); it != extRemap.end()) {
                        MaterialFaceTag copy = tg;
                        copy.materialId = it->second;
                        remapped.push_back(std::move(copy));
                    }
                }
                if (!remapped.empty()) extFaceTags.emplace_back(rawId, std::move(remapped));
            }
        }
        for (u32 i = 0; i < self.count(); ++i) { self.materialIds_[i] = kInvalidU32; self.markDirtySlot(i); }
        for (const auto& [g, mid] : assignments) {
            EntityId eid = self.findByGuid(g);
            if (eid.isValid()) {
                const u32 s = self.handles_.toDense(eid);
                self.materialIds_[s] = mid;
                self.markDirtySlot(s);
            }
        }
        for (const auto& [s, mid] : extEntMats) {
            if (s < self.count()) { self.materialIds_[s] = mid; self.markDirtySlot(s); }
        }
        self.materialTags_.clear();
        for (const auto& [g, tags] : faceTags) {
            if (EntityId eid = self.findByGuid(g); eid.isValid()) self.materialTags_[eid.raw] = tags;
        }
        for (auto& [rawId, tags] : extFaceTags) {
            auto& dst = self.materialTags_[rawId];
            for (auto& tag : tags) {
                const auto old = std::find_if(dst.begin(), dst.end(), [&](const auto& t) { return t.tagUid == tag.tagUid; });
                if (old == dst.end()) dst.push_back(std::move(tag));
                else *old = std::move(tag);
            }
        }
        self.plantMatBindings_.clear();
        for (const auto& [g, bind] : plantBindings) {
            if (EntityId eid = self.findByGuid(g); eid.isValid()) self.plantMatBindings_[eid.raw] = bind;
        }
        for (const auto& binding : library) {
            const auto owner = self.findByGuid(binding.owner);
            const auto restoreSlot = [&](auto& records) {
                if (auto it = records.find(owner.raw); it != records.end()) {
                    for (auto& slot : it->second.librarySlots)
                        if (slot.uid == binding.slot) { slot.materialUid = binding.material; break; }
                }
            };
            restoreSlot(self.plantParams_);
            restoreSlot(self.stockAssetParams_);
        }
        // Restore edited palettes exactly. Meshes created after the edit keep
        // their current slots, resolved by material identity across compaction.
        std::unordered_set<u32> restored;
        bool changed = false;
        for (const auto& p : palettes) {
            if (self.canonicalMeshesMut_) {
                if (p.mesh >= self.canonicalMeshesMut_->size()) continue;
                auto& mesh = (*self.canonicalMeshesMut_)[p.mesh];
                mesh.materialPalette = p.slots;
                if (p.faces) mesh.triMaterialIds = *p.faces;
            } else self.hostMeshPalettes_[p.mesh] = p.slots;
            restored.insert(p.mesh);
            changed = true;
        }
        const auto restorePalette = [&](u32 index, auto& slots) {
            if (restored.contains(index)) return;
            for (auto& mid : slots) {
                u32 target = mid;
                if (mid < previous.size() && previous[mid].isValid()) target = self.findMaterialByGuid(previous[mid]);
                if (target >= self.materials_.size()) target = 0;
                if (target != mid) { mid = target; changed = true; }
            }
        };
        if (self.canonicalMeshesMut_) {
            auto& meshes = *self.canonicalMeshesMut_;
            for (u32 i = 0; i < meshes.size(); ++i) restorePalette(i, meshes[i].materialPalette);
        } else for (auto& [i, slots] : self.hostMeshPalettes_) restorePalette(i, slots);
        if (changed) ++self.meshPaletteRevision_;
        self.fullGpuUploadPending_ = true;
        ++self.materialRevision_;
    }
};

u32 SceneStore::deduplicateMaterialIfIdenticalWithUndo(u32 matId) {
    return commitMaterialBinding(HistoryEntry{"Auto-Rejoin Material", {}}, matId);
}

u32 SceneStore::commitMaterialBinding(HistoryEntry entry, u32 matId) {
    // A new binding rejoins an existing one. Leave unbound shelf entries intact.
    const bool bound = !entry.ops.empty();
    const bool canMerge = matId < materials_.size() && !isDefaultMaterial(matId) &&
                          (bound || isMaterialReferencedLive(matId));
    const u32 match = canMerge ? findIdenticalMaterial(matId, !bound || isMaterialReferencedLive(0)) : kInvalidU32;
    if (match == kInvalidU32) {
        if (bound) commitHistory(std::move(entry));
        return matId;
    }
    std::vector<u32> aliases(materials_.size());
    for (u32 i = 0; i < aliases.size(); ++i) aliases[i] = i == matId ? match : i;
    applyMaterialAliasesWithUndo(std::move(aliases), std::move(entry));
    return match > matId ? match - 1 : match;
}

bool SceneStore::deleteMaterialsBatchWithUndo(std::span<const u32> materialIds,
                                               std::optional<MaterialShelfSelection> selection) {
    std::vector<u32> sorted(materialIds.begin(), materialIds.end());
    editor::material::ShelfPick pick;
    pick.count = static_cast<u32>(materials_.size());
    if (isDefaultMaterial(0)) pick.hidden = 0;
    pick.scope = editor::material::ShelfScope::Selected;
    editor::material::selectShelf(pick, sorted, {});
    if (sorted.empty()) return false;

    std::vector<u32> aliases(materials_.size());
    for (u32 i = 0; i < aliases.size(); ++i) aliases[i] = i;
    for (const auto id : sorted) if (!materials_[id].isRuntimeExternal) aliases[id] = kInvalidU32;
    return applyMaterialAliasesWithUndo(std::move(aliases),
        HistoryEntry{sorted.size() > 1 ? "Delete Materials" : "Delete Material", {}}, std::move(selection)) != 0;
}

bool SceneStore::deleteMaterialWithUndo(u32 materialId) {
    return deleteMaterialsBatchWithUndo(std::span<const u32>(&materialId, 1u));
}

bool SceneStore::planShelfCleanup(std::span<const CanonicalMesh> meshes, std::vector<u32>* aliases) const {
    using material_aliases::Use;
    if (meshes.empty() && canonicalMeshesMut_) meshes = *canonicalMeshesMut_;
    const bool hasDefault = isDefaultMaterial(0u);
    if (materials_.size() <= (hasDefault ? 1u : 0u)) return {};

    const u32 origCount = static_cast<u32>(materials_.size());
    std::vector<Use> used(origCount, Use::Unused);
    if (hasDefault) used[0] = Use::Live;
    for (u32 i = 0; i < count(); ++i) {
        const u32 mid = materialIds_[i];
        if (mid < origCount) used[mid] = Use::Live;
    }
    for (const auto& [rawId, tags] : materialTags_) {
        if (!isAlive(EntityId{rawId})) continue;
        for (const auto& tg : tags) {
            if (tg.materialId < origCount) used[tg.materialId] = Use::Live;
        }
    }
    for (const auto& [rawId, bind] : plantMatBindings_) {
        if (!isAlive(EntityId{rawId})) continue;
        if (bind.barkMatId < origCount) used[bind.barkMatId] = Use::Live;
        if (bind.foliageMatId < origCount) used[bind.foliageMatId] = Use::Live;
    }
    for (const auto& m : meshes) {
        for (u32 gMid : m.materialPalette) {
            if (gMid < origCount) used[gMid] = Use::Live;
        }
    }

    for (const auto& [id, palette] : hostMeshPalettes_)
        for (const auto mid : palette) if (mid < origCount) used[mid] = Use::Live;
    visitLibraryMaterials(plantParams_, stockAssetParams_, [&](u32, const auto& slot) {
        if (const auto uid = Guid128::fromHex(slot.materialUid)) {
            const auto mid = findMaterialByGuid(*uid);
            if (mid < origCount) used[mid] = Use::Live;
        }
    });
    for (u32 i = 0; i < origCount; ++i) {
        if (materials_[i].isRuntimeExternal) used[i] = Use::Fixed;
        else if (!aliases && used[i] == Use::Unused) return true;
    }
    if (aliases) aliases->resize(origCount);
    bool changed = false;
    material_aliases::cleanup(origCount, hasDefault ? 0u : kInvalidU32,
        [&](u32 i) { return used[i]; },
        [&](u32 i) { return materials_[i].toParamsArray(); },
        [&](u32 i) {
            u64 key = 0;
            for (const auto index : materials_[i].mapAssets)
                if (index < textureAssets_.size()) key = key * 31 + textureAssets_[index].encodedBytes.size() + 1;
            return key;
        },
        [&](u32 i, u32 j) { return materialBindingsEqual(*this, materials_[i], materials_[j]); },
        [&](u32 i, u32 j, bool drop) {
            if (aliases) (*aliases)[i] = j;
            changed |= drop;
        }, false);
    return changed;
}

u32 SceneStore::cleanupAndDeduplicateMaterialsWithUndo(std::span<CanonicalMesh> meshes) {
    std::vector<u32> aliases;
    if (!planShelfCleanup(meshes, &aliases)) return 0;
    return applyMaterialAliasesWithUndo(std::move(aliases), HistoryEntry{"Cleanup Materials", {}});
}

u32 SceneStore::applyMaterialAliasesWithUndo(std::vector<u32> aliases, HistoryEntry entry,
                                             std::optional<MaterialShelfSelection> selection) {
    const u32 origCount = static_cast<u32>(materials_.size());
    std::vector<MaterialRecord> newMats;
    std::vector<u32> finalRemap(origCount, kInvalidU32);
    for (u32 i = 0; i < origCount; ++i) {
        if (aliases[i] == i) {
            finalRemap[i] = static_cast<u32>(newMats.size());
            newMats.push_back(materials_[i]);
        }
    }
    for (u32 i = 0; i < origCount; ++i) {
        if (aliases[i] < origCount) finalRemap[i] = finalRemap[aliases[i]];
    }

    const u32 removedCount = origCount - static_cast<u32>(newMats.size());
    if (removedCount == 0u) return 0u;
    auto nextDefault = generatedDefaultMaterial_;
    if (newMats.empty()) {
        auto& placeholder = newMats.emplace_back();
        placeholder.name = "Default";
        placeholder.uid = nextDefault = allocateFreshGuid();
    }
    for (auto& material : newMats) captureMaterialTextureGuids(material);

    // Material GUIDs are restored inside this operation, unlike entity keys
    // whose owner must already exist during motion history preflight.
    HistoryMotionOp motion;
    if (animation_.hasTracks()) {
        motion.withdraw(*this, [&](Guid128 uid) {
            const u32 i = findMaterialByGuid(uid);
            return i < aliases.size() && aliases[i] != i;
        });
    }
    MaterialBindingsSnapshot before(*this);
    HistoryCustomOp cop{};
    cop.approxBytes = motion.heapBytes() + vectorHeapBytes(newMats) + vectorHeapBytes(finalRemap);
    for (const auto& material : newMats) cop.approxBytes += stringHeapBytes(material.name);
    cop.textureLeases = materialTextureLeases(before.materials);
    auto apply = [next = std::move(newMats), remap = std::move(finalRemap), nextDefault,
                  removed = std::move(motion.owners)](SceneStore& self, MaterialBindingsSnapshot* saved) {
        if (!saved && !removed.empty())
            std::erase_if(self.animation_.tracksMut(), [&](const auto& t) { return removed.contains(t.targetGuid); });
        // Library slots persist by UID even while the generator is disabled.
        visitLibraryMaterials(self.plantParams_, self.stockAssetParams_, [&](u32 id, auto& slot) {
            const auto uid = Guid128::fromHex(slot.materialUid);
            if (!uid) return;
            const auto old = self.findMaterialByGuid(*uid);
            if (old >= remap.size()) return;
            const auto target = next[remap[old] < next.size() ? remap[old] : 0].uid;
            if (target == *uid) return;
            const auto owner = self.toDense(EntityId{id});
            if (owner >= self.count()) return;
            if (saved) saved->library.push_back({self.guids_[owner], slot.uid, slot.materialUid});
            slot.materialUid = target.toHex();
        });
        self.generatedDefaultMaterial_ = nextDefault;
        const auto ext = self.replaceMaterialsPreservingExternal(next);
        const auto map = [&](u32 old) {
            if (const auto it = ext.find(old); it != ext.end()) return it->second;
            if (old < remap.size()) return remap[old];
            return old < self.materials_.size() ? old : kInvalidU32;
        };
        for (u32 i = 0; i < self.count(); ++i) {
            auto& slot = self.materialIds_[i];
            if (const auto mid = map(slot); mid != slot) { slot = mid; self.markDirtySlot(i); }
        }
        for (auto it = self.materialTags_.begin(); it != self.materialTags_.end();) {
            auto& tags = it->second;
            for (auto& tag : tags) tag.materialId = map(tag.materialId);
            std::erase_if(tags, [](const auto& tag) { return tag.materialId == kInvalidU32; });
            if (tags.empty()) it = self.materialTags_.erase(it);
            else ++it;
        }
        const auto mapSlot = [&](u32 old) { const auto mid = map(old); return mid == kInvalidU32 ? 0u : mid; };
        for (auto& [id, bind] : self.plantMatBindings_) {
            if (bind.barkMatId != kInvalidU32) bind.barkMatId = mapSlot(bind.barkMatId);
            if (bind.foliageMatId != kInvalidU32) bind.foliageMatId = mapSlot(bind.foliageMatId);
        }
        bool changed = false;
        const auto update = [&](u32 index, auto& slots, CanonicalMesh* mesh) {
            bool compact = false, dirty = false;
            for (auto old : slots) {
                const auto mid = map(old);
                compact |= mesh && mid == kInvalidU32;
                dirty |= mid != old;
            }
            if (!dirty && !compact) return;
            if (saved) {
                auto& palette = saved->palettes.emplace_back();
                palette.mesh = index;
                palette.slots = slots;
                if (compact) palette.faces = mesh->triMaterialIds;
            }
            if (compact) store_detail::remapOrCompactMeshPalette(*mesh, map);
            else for (auto& mid : slots) mid = mapSlot(mid);
            changed = true;
        };
        if (self.canonicalMeshesMut_) {
            auto& meshes = *self.canonicalMeshesMut_;
            for (u32 i = 0; i < meshes.size(); ++i) update(i, meshes[i].materialPalette, &meshes[i]);
        } else for (auto& [i, slots] : self.hostMeshPalettes_) update(i, slots, nullptr);
        if (changed) ++self.meshPaletteRevision_;
        self.fullGpuUploadPending_ = true;
        ++self.materialRevision_;
    };

    apply(*this, &before);
    cop.approxBytes += before.historyBytes();
    cop.sceneUndoFn = [before = std::move(before), motion = std::move(motion)](SceneStore& self) {
        before.restore(self);
        if (!motion.tracks.empty()) HistoryMotionOp(motion).exchange(self.animation_, true);
    };
    cop.sceneRedoFn = [apply = std::move(apply)](SceneStore& self) { apply(self, nullptr); };
    entry.ops.emplace_back(std::move(cop));
    if (selection) {
        const auto retained = [&](Guid128 id) {
            return id.isValid() && findMaterialByGuid(id) == kInvalidU32 ? materials_.front().uid : id;
        };
        MaterialShelfSelection next{retained(selection->active), retained(selection->anchor), {}};
        rememberShelfSelection(entry, std::move(*selection), std::move(next));
    }
    commitHistory(std::move(entry));
    return removedCount;
}

bool SceneStore::isMaterialReferencedLive(u32 matIdx, std::span<const CanonicalMesh> meshes) const {
    if (matIdx >= materials_.size()) return false;
    if (meshes.empty() && canonicalMeshesMut_) meshes = *canonicalMeshesMut_;
    const u32 n = count();
    for (u32 i = 0; i < n; ++i) {
        if (materialIds_[i] == matIdx) return true;
        const auto index = meshIndices_[i];
        const auto palette = index < meshes.size() ? std::span<const u32>(meshes[index].materialPalette)
                                                   : meshMaterialPalette(index);
        if (std::find(palette.begin(), palette.end(), matIdx) != palette.end()) return true;
    }
    for (const auto& [rawId, tags] : materialTags_) {
        if (!isAlive(EntityId{rawId})) continue;
        for (const auto& tg : tags) {
            if (tg.materialId == matIdx) return true;
        }
    }
    for (const auto& [rawId, bind] : plantMatBindings_) {
        if (!isAlive(EntityId{rawId})) continue;
        if (bind.barkMatId == matIdx || bind.foliageMatId == matIdx) return true;
    }
    // Preserved slots can still own a material when the generator is disabled.
    const auto uses = [&](const auto& records) {
        for (const auto& [id, params] : records) {
            for (const auto& slot : params.librarySlots) {
                const auto uid = Guid128::fromHex(slot.materialUid);
                if (uid ? *uid == materials_[matIdx].uid : matIdx == 0) return true;
            }
        }
        return false;
    };
    return uses(plantParams_) || uses(stockAssetParams_);
}

std::unordered_map<u32, u32> SceneStore::replaceMaterialsPreservingExternal(const std::vector<MaterialRecord>& targetMats) {
    std::unordered_map<Guid128, u32, Guid128Hash> targetUidIdx;
    targetUidIdx.reserve(targetMats.size());
    for (u32 i = 0; i < static_cast<u32>(targetMats.size()); ++i) {
        if (targetMats[i].uid.isValid()) targetUidIdx.emplace(targetMats[i].uid, i);
    }
    std::vector<MaterialRecord> nextMats = targetMats;
    std::unordered_map<u32, u32> extRemap;
    for (u32 i = 0; i < static_cast<u32>(materials_.size()); ++i) {
        if (!materials_[i].isRuntimeExternal) continue;
        if (materials_[i].uid.isValid()) {
            if (auto it = targetUidIdx.find(materials_[i].uid); it != targetUidIdx.end()) {
                extRemap.emplace(i, it->second);
                continue;
            }
        }
        const u32 newIdx = static_cast<u32>(nextMats.size());
        nextMats.push_back(materials_[i]);
        extRemap.emplace(i, newIdx);
    }
    materials_ = std::move(nextMats);
    for (auto& m : materials_) resolveMaterialTextureGuids(m);
    materialGuidMap_.clear();
    for (u32 i = 0; i < static_cast<u32>(materials_.size()); ++i) {
        if (materials_[i].uid.isValid()) materialGuidMap_[materials_[i].uid] = i;
    }
    return extRemap;
}

void SceneStore::remapExternalMaterialReferences(const std::unordered_map<u32, u32>& extRemap,
                                                 const std::unordered_set<u32>* skipMeshIndices) {
    if (extRemap.empty()) return;
    bool palMod = false;
    if (canonicalMeshesMut_) {
        for (u32 mi = 0; mi < static_cast<u32>(canonicalMeshesMut_->size()); ++mi) {
            if (skipMeshIndices && skipMeshIndices->contains(mi)) continue;
            auto& pal = (*canonicalMeshesMut_)[mi].materialPalette;
            for (u32& gMid : pal) {
                if (auto it = extRemap.find(gMid); it != extRemap.end() && it->second != gMid) {
                    gMid = it->second;
                    palMod = true;
                }
            }
        }
    } else {
        for (auto& [mi, pal] : hostMeshPalettes_) {
            if (skipMeshIndices && skipMeshIndices->contains(mi)) continue;
            for (u32& gMid : pal) {
                if (auto it = extRemap.find(gMid); it != extRemap.end() && it->second != gMid) {
                    gMid = it->second;
                    palMod = true;
                }
            }
        }
    }
    if (palMod) ++meshPaletteRevision_;
}

void SceneStore::eraseMaterialAtAndRemap(u32 removeIdx, std::vector<CanonicalMesh>* meshesOverride) {
    if (removeIdx < materials_.size()) spliceMaterialsAndRemap(removeIdx, 1, {}, meshesOverride);
}

void SceneStore::insertMaterialAtAndRemap(u32 insertIdx, MaterialRecord mat) {
    if (!mat.uid.isValid()) mat.uid = allocateFreshGuid();
    spliceMaterialsAndRemap(insertIdx, 0, {&mat, 1});
}

void SceneStore::spliceMaterialsAndRemap(u32 first, u32 removed, std::span<const MaterialRecord> inserted,
                                         std::vector<CanonicalMesh>* meshesOverride) {
    const auto previous = static_cast<u32>(materials_.size());
    first = std::min(first, previous);
    if (removed > previous - first || inserted.size() > kInvalidU32 - (previous - removed)) return;
    for (u32 i = first; i < first + removed; ++i) materialGuidMap_.erase(materials_[i].uid);
    if (removed) materials_.erase(materials_.begin() + first, materials_.begin() + first + removed);
    if (!inserted.empty()) {
        materials_.insert(materials_.begin() + first, inserted.begin(), inserted.end());
        for (u32 i = first; i < first + inserted.size(); ++i) resolveMaterialTextureGuids(materials_[i]);
    }
    for (u32 i = first; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
    ++materialRevision_;
    if (first == previous) return;
    fullGpuUploadPending_ = true;
    const auto remap = [first, removed, added = static_cast<u32>(inserted.size())](u32 old) {
        if (old < first || old == kInvalidU32) return old;
        return old < first + removed ? kInvalidU32 : old - removed + added;
    };
    for (u32 i = 0; i < count(); ++i) {
        const u32 next = remap(materialIds_[i]);
        if (next != materialIds_[i]) {
            materialIds_[i] = next;
            markDirtySlot(i);
        }
    }
    for (auto it = materialTags_.begin(); it != materialTags_.end();) {
        auto& tags = it->second;
        if (removed) std::erase_if(tags, [&](const auto& tag) {
            return tag.materialId >= first && tag.materialId - first < removed;
        });
        for (auto& tag : tags) tag.materialId = remap(tag.materialId);
        if (tags.empty()) it = materialTags_.erase(it);
        else ++it;
    }
    for (auto& [id, bind] : plantMatBindings_) {
        bind.barkMatId = remap(bind.barkMatId);
        bind.foliageMatId = remap(bind.foliageMatId);
    }
    bool changed = false;
    const auto palette = [&](std::vector<u32>& slots, FaceMaterialSlots* faces) {
        for (u32 i = 0; i < slots.size(); ++i) {
            const u32 next = remap(slots[i]);
            if (next == slots[i]) continue;
            if (next == kInvalidU32 && faces) faces->eraseSlot(i + 1u);
            slots[i] = next == kInvalidU32 ? 0u : next;
            changed = true;
        }
    };
    if (auto* meshes = meshesOverride ? meshesOverride : canonicalMeshesMut_) {
        for (auto& mesh : *meshes) palette(mesh.materialPalette, &mesh.triMaterialIds);
    } else {
        for (auto& [id, slots] : hostMeshPalettes_) palette(slots, nullptr);
    }
    if (changed) ++meshPaletteRevision_;
}

void SceneStore::captureMaterialTextureGuids(MaterialRecord& material) const {
    for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
        const u32 index = material.mapAssets[slot];
        if (index < textureAssets_.size()) material.mapGuids[slot] = textureAssets_[index].uid;
    }
}

void SceneStore::resolveMaterialTextureGuids(MaterialRecord& material) const {
    for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
        const Guid128 guid = material.mapGuids[slot];
        if (guid.isValid()) material.mapAssets[slot] = findTextureAssetByGuid(guid);
        else if (material.mapAssets[slot] < textureAssets_.size()) {
            material.mapGuids[slot] = textureAssets_[material.mapAssets[slot]].uid;
        }
    }
}

std::vector<Guid128> SceneStore::materialTextureLeases(std::span<const MaterialRecord> materials) const {
    std::vector<Guid128> leases;
    for (const auto& material : materials) {
        for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
            const u32 index = material.mapAssets[slot];
            const Guid128 guid = index < textureAssets_.size() ? textureAssets_[index].uid : material.mapGuids[slot];
            if (guid.isValid()) leases.push_back(guid);
        }
    }
    std::sort(leases.begin(), leases.end(), guidLess);
    leases.erase(std::unique(leases.begin(), leases.end()), leases.end());
    return leases;
}

void SceneStore::prepareHistoryTextureLeases(HistoryEntry& entry) const {
    entry.textureLeases.clear();
    const auto appendMaterial = [&](MaterialRecord& material) {
        captureMaterialTextureGuids(material);
        for (const auto guid : material.mapGuids) if (guid.isValid()) entry.textureLeases.push_back(guid);
    };
    const auto appendCamera = [&](const CameraParams& camera) {
        const u32 index = findEnvironmentAsset(camera.envImagePath);
        if (index < textureAssets_.size()) entry.textureLeases.push_back(textureAssets_[index].uid);
    };
    for (auto& op : entry.ops) {
        if (auto* material = std::get_if<HistoryMaterialOp>(&op)) {
            appendMaterial(material->beforeMat);
            appendMaterial(material->afterMat);
        } else if (auto* prune = std::get_if<HistoryMaterialPruneOp>(&op)) {
            for (auto& m : prune->beforeMats) appendMaterial(m);
            for (const auto& tg : prune->newlyHiddenTex) if (tg.isValid()) entry.textureLeases.push_back(tg);
        } else if (auto* matDelta = std::get_if<editor::history::MaterialDeltaEdit>(&op)) {
            if (matDelta->opKind == editor::history::MaterialOpKind::HiddenCards) {
                for (const auto& tg : matDelta->cardTextureUids) if (tg.isValid()) entry.textureLeases.push_back(tg);
            }
        } else if (auto* custom = std::get_if<HistoryCustomOp>(&op)) {
            entry.textureLeases.insert(entry.textureLeases.end(), custom->textureLeases.begin(), custom->textureLeases.end());
        } else if (auto* created = std::get_if<HistoryEntityCreateOp>(&op)) {
            if (created->snap.hasCamera) appendCamera(created->snap.cameraParams);
            for (auto& pm : created->prunedPlantMaterials) appendMaterial(pm.record);
        } else if (auto* deleted = std::get_if<HistoryEntityDeleteOp>(&op)) {
            if (deleted->snap.hasCamera) appendCamera(deleted->snap.cameraParams);
        } else if (auto* meta = std::get_if<HistoryEntityMetaOp>(&op); meta && meta->field == EntityMetaField::CameraParams) {
            if (const auto* camPair = std::get_if<MetaBeforeAfter<CameraParams>>(&meta->payload)) {
                appendCamera(camPair->before);
                appendCamera(camPair->after);
            }
        }
    }
    std::sort(entry.textureLeases.begin(), entry.textureLeases.end(), guidLess);
    entry.textureLeases.erase(std::unique(entry.textureLeases.begin(), entry.textureLeases.end()), entry.textureLeases.end());
}

void SceneStore::adjustHistoryTextureLeases(const HistoryEntry& entry, bool retain) {
    for (const Guid128 guid : entry.textureLeases) {
        auto it = std::lower_bound(historyTextureRefs_.begin(), historyTextureRefs_.end(), guid,
            [](const HistoryTextureRef& ref, Guid128 value) { return guidLess(ref.guid, value); });
        if (retain) {
            if (it != historyTextureRefs_.end() && it->guid == guid) ++it->references;
            else historyTextureRefs_.insert(it, {guid, 1u});
        } else if (it != historyTextureRefs_.end() && it->guid == guid) {
            if (--it->references == 0u) {
                historyTextureRefs_.erase(it);
                const u32 index = findTextureAssetByGuid(guid);
                if (index >= textureAssets_.size()) continue;
                if (!isTextureReferencedLive(index)) {
                    // Release real allocations when history evicts its last
                    // owner. Keep the unreferenced row until explicit prune
                    // compacts indices; retaining its payload would silently
                    // turn the history cap into an unbounded orphan cache.
                    std::vector<u8>{}.swap(textureAssets_[index].encodedBytes);
                    std::string{}.swap(textureAssets_[index].path);
                    ++materialRevision_;
                }
            }
        }
    }
    if (historyTextureRefs_.empty()) std::vector<HistoryTextureRef>{}.swap(historyTextureRefs_);
}

void SceneStore::refreshHistoryTextureBytes() {
    historyTextureBytes_ = 0;
    if (historyTextureRefs_.empty()) return;
    std::vector<u8> live(textureAssets_.size(), 0u);
    for (const auto& material : materials_) {
        for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
            const u32 index = material.mapGuids[slot].isValid()
                                  ? findTextureAssetByGuid(material.mapGuids[slot]) : material.mapAssets[slot];
            if (index < live.size()) live[index] = 1u;
        }
    }
    for (const auto& [id, camera] : cameraParams_) {
        const u32 index = findEnvironmentAsset(camera.envImagePath);
        if (index < live.size()) live[index] = 1u;
    }
    for (const auto& ref : historyTextureRefs_) {
        const u32 index = findTextureAssetByGuid(ref.guid);
        if (index < textureAssets_.size() && !live[index]) {
            const auto& asset = textureAssets_[index];
            // Scene-visible assets belong to the scene. Assets kept solely by
            // Undo/Redo are charged once, independent of the number of leases.
            historyTextureBytes_ += sizeof(TextureAssetRecord) + stringHeapBytes(asset.path) + vectorHeapBytes(asset.encodedBytes);
        }
    }
}

u32 SceneStore::pruneUnusedTextureAssets() {
    if (textureAssets_.empty()) return 0u;
    const u32 orig = static_cast<u32>(textureAssets_.size());
    std::vector<bool> used(orig, false);
    for (auto& mat : materials_) {
        captureMaterialTextureGuids(mat);
        for (u32 ai : mat.mapAssets) {
            if (ai < orig) used[ai] = true;
        }
    }
    for (const auto& [id, camera] : cameraParams_) {
        const u32 index = findEnvironmentAsset(camera.envImagePath);
        if (index < orig) used[index] = true;
    }
    for (const auto& ref : historyTextureRefs_) {
        const u32 index = findTextureAssetByGuid(ref.guid);
        if (index < orig) used[index] = true;
    }
    const u32 removed = static_cast<u32>(std::count(used.begin(), used.end(), false));
    // Nothing may be moved until we know we will publish the compacted table.
    if (removed == 0u) {
        refreshHistoryTextureBytes();
        if (!historyReplay_) enforceHistoryBudget();
        return 0u;
    }
    std::vector<TextureAssetRecord> kept;
    kept.reserve(orig - removed);
    std::vector<u32> remap(orig, kInvalidU32);
    for (u32 i = 0; i < orig; ++i) {
        if (used[i]) {
            remap[i] = static_cast<u32>(kept.size());
            kept.push_back(std::move(textureAssets_[i]));
        }
    }
    textureAssets_ = std::move(kept);
    assetGuidMap_.clear();
    for (u32 i = 0; i < textureAssets_.size(); ++i) assetGuidMap_[textureAssets_[i].uid] = i;
    for (auto& mat : materials_) {
        for (u32& ai : mat.mapAssets) {
            if (ai < orig) ai = remap[ai];
        }
    }
    const auto remapHistoryAssets = [&](std::vector<HistoryEntry>& stack) {
        for (auto& entry : stack) {
            for (auto& op : entry.ops) {
                if (auto* material = std::get_if<HistoryMaterialOp>(&op)) {
                    resolveMaterialTextureGuids(material->beforeMat);
                    resolveMaterialTextureGuids(material->afterMat);
                }
            }
        }
    };
    remapHistoryAssets(history_.branch(true));
    remapHistoryAssets(history_.branch(false));
    remapHistoryAssets(history_.pending());
    refreshHistoryTextureBytes();
    if (!historyReplay_) enforceHistoryBudget();
    ++materialRevision_;
    return removed;
}

u32 SceneStore::localVisibility(u32 slot) const {
    using V = editor::VisibilityRow;
    const auto k = kinds_[slot];
    const bool pass = k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
        k == EntityKind::Boolean || k == EntityKind::Unite || k == EntityKind::SplinePatch ||
        k == EntityKind::Cloner || k == EntityKind::Symmetry;
    return ((flags_[slot] & kEntityVisible) ? V::Visible : 0u) |
        ((flags_[slot] & kEntityEnabled) ? V::Enabled : 0u) | (pass ? V::Pass : 0u) |
        (!solo_.active() || solo_.hasRoot(guids_[slot]) ? V::Solo : 0u);
}

u32 SceneStore::effectiveVisibility(u32 slot) const {
    using V = editor::VisibilityRow;
    if (slot >= count()) return 0;
    u32 state = V::local(localVisibility(slot)), left = count();
    while ((slot = parentSlots_[slot]) != kInvalidU32) {
        if (slot >= count() || !--left) return 0;
        state = V::inherit(state, V::local(localVisibility(slot)));
    }
    return state;
}

bool SceneStore::isSlotVisibleEffective(u32 slot) const {
    return editor::VisibilityRow::shown(effectiveVisibility(slot));
}

bool SceneStore::isSlotEnabledEffective(u32 slot) const {
    return (effectiveVisibility(slot) & editor::VisibilityRow::Enabled) != 0;
}

void SceneStore::markVisibilityDirty(u32 slot) {
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    else if (!fullGpuUploadPending_)
        visitSubtree(entityIds_[slot], [&](EntityId, u32 child) { markDirtySlot(child); return true; });
    ++visibilityRevision_;
}

bool SceneStore::isCameraNavigationOwnedByAnimation(EntityId camId) const {
    if (!isAlive(camId) || animation_.tracks().empty() || kinds_[handles_.toDense(camId)] != EntityKind::Camera)
        return false;
    auto& lock = cameraLock_;
    if (lock.camera == camId && lock.structure == structureRevision_ && lock.visibility == visibilityRevision_ &&
        lock.animation == animation_.revision()) return lock.owned;

    // Only a binding or track change affects ownership. Camera motion and
    // animation playback change transforms without changing this graph.
    TargetGraph graph;
    graph.camera = camId;
    if (!readTargetGraph(graph, true) || graph.rows.empty()) return false;
    std::vector<editor::anim_edit::TimedGraphNode> nodes(graph.rows.size());
    std::unordered_map<Guid128, u32, Guid128Hash> guidToNode;
    guidToNode.reserve(graph.rows.size() * 2u + 1u);
    for (u32 i = 0; i < graph.rows.size(); ++i) {
        const u32 s = handles_.toDense(graph.owners[i]);
        nodes[i].parent = graph.rows[i].parent;
        nodes[i].targetSlot = graph.rows[i].object;
        nodes[i].flags = (kinds_[s] == EntityKind::Camera) ? editor::anim_edit::kGraphNodeCamera : 0u;
        guidToNode.emplace(guids_[s], i);
    }
    static constexpr anim::AxisKey kSentinel{};
    std::vector<editor::anim_edit::TimedGraphAxisTrack> trackRefs;
    for (const auto& tr : animation_.tracks()) {
        if (tr.channel > AnimChannelKind::SclZ || tr.keys.empty()) continue;
        const auto it = guidToNode.find(tr.targetGuid);
        if (it == guidToNode.end()) continue;
        editor::anim_edit::TimedGraphAxisTrack ref{};
        ref.nodeSlot = it->second;
        ref.psrAxis = static_cast<u8>(tr.channel);
        ref.keys = std::span<const anim::AxisKey>(&kSentinel, 1u);
        trackRefs.push_back(ref);
    }
    editor::anim_edit::TimedGraphRequest req{};
    req.mode = editor::anim_edit::TimedGraphMode::CameraLock;
    req.cameraSlot = 0u;
    req.nodes = nodes;
    req.tracks = trackRefs;
    editor::anim_edit::TimedGraphResult res{};
    const bool owned = (editor::anim_edit::evaluateTimedGraph(req, res) == editor::anim_edit::Status::Ok) && res.cameraOwned;
    lock = {camId, structureRevision_, visibilityRevision_, animation_.revision(), owned};
    return owned;
}

editor::solo::Status SceneStore::setSolo(bool enabled, std::span<const EntityId> ids) {
    if (!enabled) {
        const auto st = solo_.set(false, {});
        if (st == editor::solo::Status::Ok) {
            fullGpuUploadPending_ = true;
            ++visibilityRevision_;
        }
        return st;
    }
    std::vector<Guid128> guids;
    guids.reserve(ids.size());
    for (EntityId id : ids) {
        if (id.isValid() && isAlive(id)) guids.push_back(guids_[handles_.toDense(id)]);
    }
    const auto st = solo_.set(true, guids);
    if (st == editor::solo::Status::Ok) {
        fullGpuUploadPending_ = true;
        ++visibilityRevision_;
    }
    return st;
}

bool SceneStore::setIsolated(std::span<const EntityId> ids) {
    std::vector<Guid128> guids;
    guids.reserve(ids.size());
    for (EntityId id : ids) {
        if (id.isValid() && isAlive(id)) guids.push_back(guids_[handles_.toDense(id)]);
    }
    if (guids.empty()) {
        clearIsolate();
        return false;
    }
    (void)setSolo(true, ids);
    return solo_.active();
}

void SceneStore::clearIsolate() {
    (void)setSolo(false, {});
}

bool SceneStore::toggleIsolateSelected() {
    if (solo_.active()) {
        clearIsolate();
        return false;
    }
    const auto sel = selectedEntities();
    if (sel.empty()) return false;
    return setSolo(true, sel) != editor::solo::Status::EmptySelection && solo_.active();
}

u32 SceneStore::findMaterialByGuid(Guid128 guid) const {
    auto it = materialGuidMap_.find(guid);
    return it != materialGuidMap_.end() ? it->second : kInvalidU32;
}

void SceneStore::syncHostOwner(EntityId id, EntityKind kind, i32 order, bool explicitPivot,
                               const SceneFrame& pivot, InstanceParams source, bool clonerSurface) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    bool structural = kinds_[slot] != kind;
    if (structural) {
        bool camera = false, light = false, cad = false;
        dropOwnerData(id, camera, light, cad);
        if (light) ++lightRevision_;
        if (cad) ++cadGeneratorRevision_;
        EntityCreateDesc desc{};
        desc.kind = kinds_[slot] = kind;
        attachOwnerData(id, desc);
        allTransformsDirty_ = true;
    }
    if (order != kInvalidSiblingOrder && siblingOrders_[slot] != order) {
        siblingOrders_[slot] = order;
        noteSiblingOrder(order);
        hasCustomSiblingOrder_ = true;
        structural = true;
    }
    if (kind == EntityKind::Instance) {
        auto& ip = instanceParams_[id.raw];
        structural |= ip.sourceGuid != source.sourceGuid || ip.externalFile != source.externalFile;
        ip = std::move(source);
    } else if (kind == EntityKind::Cloner) {
        auto& cp = clonerParams_[id.raw];
        const auto mode = clonerSurface ? ClonerMode::Surface : ClonerMode::Grid;
        structural |= cp.targetGuid != source.sourceGuid || cp.mode != mode;
        cp.targetGuid = source.sourceGuid;
        cp.mode = mode;
    } else if (kind == EntityKind::Target) {
        auto& ref = targetParams_[id.raw].targetGuid;
        if (ref != source.sourceGuid) {
            ref = source.sourceGuid;
            allTransformsDirty_ = structural = true;
        }
    }
    if (explicitPivots_[slot] != explicitPivot || localPivots_[slot] != pivot) {
        explicitPivots_[slot] = explicitPivot;
        setLocalPivot(id, pivot);
    }
    if (structural) {
        ++structureRevision_;
        ++cadStructureRevision_;
        fullGpuUploadPending_ = true;
    }
}

bool SceneStore::publishHostParents(std::span<const HostParent> rows) {
    // A delta may reverse existing links. Validate the final graph as a unit,
    // then publish without observing an intermediate loop or recomputing poses.
    struct Link { u32 slot, parent; };
    std::vector<Link> changed;
    for (const auto& row : rows) {
        const u32 child = handles_.toDense(row.owner);
        const u32 parent = row.parent.isValid() ? handles_.toDense(findByGuid(row.parent)) : kInvalidU32;
        if (child == kInvalidU32 || (parent == kInvalidU32 && row.parent.isValid())) return false;
        if (parentSlots_[child] != parent) changed.push_back({child, parent});
    }
    if (changed.empty()) return true;
    auto projected = parentSlots_;
    for (const auto& link : changed) projected[link.slot] = link.parent;
    std::vector<u8> mark(projected.size());
    for (const auto& link : changed) {
        u32 cur = link.slot;
        while (cur != kInvalidU32 && !mark[cur]) {
            mark[cur] = 1;
            cur = projected[cur];
        }
        if (cur != kInvalidU32 && mark[cur] == 1) return false;
        for (cur = link.slot; cur != kInvalidU32 && mark[cur] == 1; cur = projected[cur]) mark[cur] = 2;
    }
    for (const auto& link : changed)
        publishParentFrame(link.slot, link.parent, localTransforms_[link.slot], true);
    return true;
}

void SceneStore::dropOwnerData(EntityId id, bool& camera, bool& light, bool& cad) {
    const auto erase = [&](auto& table) { return !table.empty() && table.erase(id.raw) != 0; };
    erase(instanceParams_);
    erase(symmetryParams_);
    erase(clonerParams_);
    camera |= erase(cameraParams_);
    erase(targetParams_);
    erase(stockAssetParams_);
    erase(plantMatBindings_);
    erase(morphTags_);
    erase(physicsTags_);
    erase(curvatureTags_);
    erase(quadPatchTags_);
    erase(materialTags_);
    erase(namedSurfaces_);
    erase(entityErrors_);
    erase(entityMeshLocalOrigin_);
    erase(lastGeneratorErrors_);
    erase(resolvedSplineSummaries_);
    erase(booleanEvalReports_);
    erase(opaqueObjectParams_);
    erase(lastCsgEvalCache_);
    erase(lastParamSolidCache_);
    erase(pendingSweepPreviews_);
    erase(dirtyWhileDisabledCad_);
    light |= erase(lightParams_);
    // A Patch can own both its cage and generator parameters. Erase every component.
    cad |= erase(splineData_);
    cad |= erase(splinePatchParams_);
    cad |= erase(extrudeParams_);
    cad |= erase(latheParams_);
    cad |= erase(sweepParams_);
    cad |= erase(booleanParams_);
    cad |= erase(uniteParams_);
    cad |= erase(paramSolidDescs_);
    cad |= erase(paramSplineDescs_);
    cad |= erase(plantParams_);
}

void SceneStore::attachOwnerData(EntityId id, const EntityCreateDesc& desc) {
    const auto resolvedKind = desc.kind;
    if (resolvedKind == EntityKind::Instance) {
        instanceParams_[id.raw] = desc.instanceParams;
    } else if (resolvedKind == EntityKind::Symmetry) {
        symmetryParams_[id.raw] = desc.symmetryParams;
    } else if (resolvedKind == EntityKind::Cloner) {
        clonerParams_[id.raw] = desc.clonerParams;
    } else if (resolvedKind == EntityKind::Light) {
        lightParams_[id.raw] = desc.lightParams;
        ++lightRevision_;
    } else if (resolvedKind == EntityKind::Camera) {
        cameraParams_[id.raw] = desc.cameraParams;
    } else if (resolvedKind == EntityKind::Spline) {
        splineData_[id.raw] = desc.splineData;
        ++cadGeneratorRevision_;
    } else if (resolvedKind == EntityKind::SplinePatch) {
        splinePatchParams_[id.raw] = desc.splinePatchParams;
        if (!desc.splineData.cage.vertices.empty()) splineData_[id.raw] = desc.splineData;
        ++cadGeneratorRevision_;
    } else if (resolvedKind == EntityKind::Target) {
        targetParams_[id.raw] = desc.targetParams;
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
    } else if (resolvedKind == EntityKind::Unite) {
        uniteParams_[id.raw] = desc.uniteParams;
        ++cadGeneratorRevision_;
    } else if (resolvedKind == EntityKind::ParamSolid) {
        paramSolidDescs_[id.raw] = desc.paramSolidDesc;
        ++cadGeneratorRevision_;
    } else if (resolvedKind == EntityKind::ParamSpline) {
        paramSplineDescs_[id.raw] = desc.paramSplineDesc;
        ++cadGeneratorRevision_;
    } else if (resolvedKind == EntityKind::Plant) {
        plantParams_[id.raw] = desc.plantParams;
        ++cadGeneratorRevision_;
    } else if (resolvedKind == EntityKind::StockAsset) {
        stockAssetParams_[id.raw] = desc.stockAssetParams;
    }
}

EntityId SceneStore::createEntity(const EntityCreateDesc& desc, Insert insert) {
    if (!isAuthoredKind(desc.kind)) return EntityId::invalid();
    const u32 slot = static_cast<u32>(entityIds_.size());
    const EntityId id = handles_.allocate(slot);
    const Guid128 guid = (desc.guid.isValid() && !guidMap_.contains(desc.guid)) ? desc.guid : allocateFreshGuid();

    u32 parentSlot = kInvalidU32;
    u32 depth = 0;
    auto initWorld = desc.local;
    if (desc.parent.isValid() && handles_.isAlive(desc.parent)) {
        parentSlot = handles_.toDense(desc.parent);
        depth      = depths_[parentSlot] + 1u;
        // Frame contract: direct children of a Cloner are input links whose authored world frames do not inherit Cloner transform!
        initWorld  = (kinds_[parentSlot] == EntityKind::Cloner)
                         ? desc.local
                         : SceneFrame::compose(worldTransforms_[parentSlot], desc.local);
    }

    const EntityKind resolvedKind = desc.kind;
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
    adjustLiveMeshRef(desc.meshIndex, +1);
    if (canonicalMeshesMut_ && desc.meshIndex < canonicalMeshesMut_->size() &&
        (*canonicalMeshesMut_)[desc.meshIndex].hasLocalOrigin()) {
        entityMeshLocalOrigin_[id.raw] = (*canonicalMeshesMut_)[desc.meshIndex].localOrigin;
    }
    materialIds_.push_back(desc.materialId);
    colorRgba8_.push_back(desc.colorRgba8);
    roughness8_.push_back(desc.roughness8);
    metallic8_.push_back(desc.metallic8);
    matTypes_.push_back(desc.matType);
    flags_.push_back(desc.flags);
    folded_.push_back(desc.folded);
    explicitPivots_.push_back(desc.hasExplicitPivot || desc.pivot != SceneFrame{});
    dirtyTransform_.push_back(1);
    dirtyGpu_.push_back(1);
    names_.push_back(desc.name);
    i32 assignedOrder = desc.siblingOrder;
    // Authoring commands insert new owners above the existing rows. File
    // readers, procedural children and snapshot replay retain explicit order.
    if (insert == Insert::Front && assignedOrder == kInvalidSiblingOrder) {
        if (firstSiblingOrder_ > kInvalidSiblingOrder + 16) assignedOrder = firstSiblingOrder_ - 16;
        else if (firstSiblingOrder_ > kInvalidSiblingOrder + 1) assignedOrder = firstSiblingOrder_ - 1;
        hasCustomSiblingOrder_ = true;
    }
    if (assignedOrder == kInvalidSiblingOrder) {
        assignedOrder = nextSiblingOrder_;
        nextSiblingOrder_ += 16;
    } else if (assignedOrder >= nextSiblingOrder_) {
        nextSiblingOrder_ = assignedOrder + 16;
    }
    noteSiblingOrder(assignedOrder);
    siblingOrders_.push_back(assignedOrder);

    attachOwnerData(id, desc);

    if (desc.flags & kEntitySelected) {
        ++selectedCount_;
        selectedList_.push_back(id);
        primarySelected_ = id;
        ++selectionRevision_;
    }

    guidMap_.emplace(guid, id);
    if (deltaTrackEnabled_) deltaCreatedGuids_.push_back(guid);
    depthOrderDirty_      = true;
    allTransformsDirty_   = true;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    ++cadStructureRevision_;
    ++transformRevision_;
    if (resolvedKind == EntityKind::Camera) {
        refreshHistoryTextureBytes();
        if (!historyReplay_) enforceHistoryBudget();
    }
    return id;
}

EntityId SceneStore::createEntityWithUndo(const EntityCreateDesc& desc, const std::string& label) {
    auto beforeSel = captureSelection();
    const EntityId id = createEntity(desc);
    const Guid128 createdGuid = isAlive(id) ? guids_[handles_.toDense(id)] : Guid128{};
    const bool createdSelected = (desc.flags & kEntitySelected) != 0u;
    HistoryEntry h{};
    h.label = label;
    h.ops.push_back(HistoryEntityCreateOp{snapshotEntity(id)});
    if (createdGuid.isValid()) {
        editor::history::SelectionEdit selOp{};
        selOp.modeFlags     = static_cast<u8>(editor::history::kSelApplyUndo |
                                              (createdSelected ? editor::history::kSelApplyRedo : 0u));
        selOp.beforeOrdered = std::move(beforeSel.ordered);
        selOp.beforePrimary = beforeSel.primary;
        if (createdSelected) {
            selOp.afterOrdered = {createdGuid};
            selOp.afterPrimary = createdGuid;
        }
        h.ops.push_back(std::move(selOp));
    }
    commitHistory(std::move(h));
    return id;
}

void SceneStore::refreshLastCreateUndoSnapshot(EntityId id, std::span<const EntityId> inputs) {
    // scene.create moves explicit inputs to the tail in argument order. The
    // order determines e.g. which Cloner family gets the first placement.
    std::vector<editor::history::RowOrderKey> changes;
    if (isAlive(id) && !inputs.empty()) {
        std::unordered_set<u32> seen;
        for (EntityId child : inputs) {
            if (parentOf(child) != id || !seen.insert(child.raw).second) continue;
            const u32 s = handles_.toDense(child);
            changes.push_back({guids_[s], siblingOrders_[s], nextSiblingOrder_});
            siblingOrders_[s] = nextSiblingOrder_;
            nextSiblingOrder_ += 16;
        }
        if (!changes.empty()) { ++structureRevision_; ++cadStructureRevision_; }
    }
    auto& entries = history_.writable();
    if (!isAlive(id) || entries.empty()) return;
    const Guid128 g = guids_[handles_.toDense(id)];
    auto& top = entries.back();
    for (auto& op : top.ops) {
        if (auto* cop = std::get_if<HistoryEntityCreateOp>(&op); cop && cop->snap.guid == g) {
            const u64 beforeBytes = top.approxBytes();
            const u32 oldSnapMi = cop->snap.meshIndex;
            HistoryEntry previousLeases;
            previousLeases.textureLeases = top.textureLeases;
            cop->snap = snapshotEntity(id);
            if (cop->snap.meshIndex != oldSnapMi) {
                if (cop->snap.meshIndex != kInvalidU32) adjustHistoryMeshEntityRef(cop->snap.meshIndex, cop->snap.guid, true);
                if (oldSnapMi != kInvalidU32) adjustHistoryMeshEntityRef(oldSnapMi, cop->snap.guid, false);
            }
            if (!changes.empty()) {
                editor::history::RowOrderEdit order{};
                order.keys = std::move(changes);
                top.ops.push_back(std::move(order));
            }
            prepareHistoryTextureLeases(top);
            adjustHistoryTextureLeases(top, true);
            adjustHistoryTextureLeases(previousLeases, false);
            historyBytes_ -= std::min(historyBytes_, beforeBytes);
            historyBytes_ += top.approxBytes();
            refreshHistoryTextureBytes();
            enforceHistoryBudget();
            break;
        }
    }
}

void SceneStore::destroyEntity(EntityId id, bool freezeTargetOwner) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;

    // Frame contract (AGENTS.md / W4C-04): deleting an active Target freezes the
    // constrained owner's evaluated affine pose into its authored local frame
    // (direct destruction outside history replay; callers that already froze via
    // freezeTargetsForRemovedEntities pass freezeTargetOwner=false, C-66).
    if (freezeTargetOwner && !historyReplay_ && !targetParams_.empty()) {
        TransformDeltaEntry freezeDelta{};
        const EntityId one[1] = {id};
        if (freezeTargetsForRemovedEntities(one, freezeDelta)) {
            for (const auto& item : freezeDelta.items) setLocalTransform(item.id, item.afterLocal);
        }
    }

    if (!morphTags_.empty()) {
        if (auto mit = morphTags_.find(id.raw); mit != morphTags_.end() && mit->second.editSession.active) {
            exitMorphEditSession(id);
        }
    }

    const Guid128 doomedGuid = guids_[slot];
    if (deltaTrackEnabled_) deltaDeletedGuids_.push_back(doomedGuid);
    guidMap_.erase(doomedGuid);
    authorData_.eraseOwner(doomedGuid);
    fields_.eraseOwner(doomedGuid);
    bool removedCamera = false, removedLight = false, removedCad = false;
    dropOwnerData(id, removedCamera, removedLight, removedCad);
    if (removedLight) ++lightRevision_;
    if (removedCad) ++cadGeneratorRevision_;

    if (flags_[slot] & kEntitySelected) {
        if (selectedCount_ > 0) --selectedCount_;
        std::erase(selectedList_, id);
        ++selectionRevision_;
    }
    if (primarySelected_ == id) primarySelected_ = EntityId::invalid();
    if (hovered_ == id) hovered_ = EntityId::invalid();
    // Retain deleted entity's GUID in SoloState while other soloed entities
    // remain alive so Undo restores its visibility in Solo mode (C-26). Exit Solo only
    // when zero isolated entities remain live.
    solo_.prune([&](Guid128 ig) { return guidMap_.contains(ig); });

    const u32 last = static_cast<u32>(entityIds_.size()) - 1u;
    // Detach any children referencing slot (reparent to root preserving live world transform!)
    std::vector<std::pair<u32, SceneFrame>> detachedChildren;
    for (u32 i = 0; i <= last; ++i) {
        if (parentSlots_[i] == slot) {
            detachedChildren.emplace_back(i, liveWorldFrame(i));
        }
    }
    for (const auto& [ci, wf] : detachedChildren) {
        parentSlots_[ci]     = kInvalidU32;
        localTransforms_[ci] = wf;
    }

    adjustLiveMeshRef(meshIndices_[slot], -1);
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
        folded_[slot]          = folded_[last];
        explicitPivots_[slot]     = explicitPivots_[last];
        dirtyTransform_[slot]  = 1;
        dirtyGpu_[slot]        = 1;
        names_[slot]           = std::move(names_[last]);
        siblingOrders_[slot]   = siblingOrders_[last];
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
    folded_.pop_back();
    explicitPivots_.pop_back();
    dirtyTransform_.pop_back();
    dirtyGpu_.pop_back();
    names_.pop_back();
    siblingOrders_.pop_back();

    handles_.free(id);
    if (!primarySelected_.isValid() && selectedCount_ > 0) {
        if (!selectedList_.empty()) {
            primarySelected_ = selectedList_.front();
        } else {
            for (u32 i = 0; i < count(); ++i) {
                if (flags_[i] & kEntitySelected) { primarySelected_ = entityIds_[i]; break; }
            }
        }
    }
    depthOrderDirty_      = true;
    allTransformsDirty_   = true;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    ++cadStructureRevision_;
    ++transformRevision_;
    ++visibilityRevision_;
    if (removedCamera) {
        refreshHistoryTextureBytes();
        if (!historyReplay_) enforceHistoryBudget();
    }
}

void SceneStore::destroyEntitiesBatch(std::span<const EntityId> ids, bool freezeTargetOwners) {
    const u32 n = count();
    if (ids.empty() || n == 0u) return;
    if (ids.size() == 1u) {
        destroyEntity(ids[0], freezeTargetOwners);
        return;
    }

    std::vector<u8> doomed(n, 0u);
    u32 doomedCount = 0u;
    for (EntityId id : ids) {
        const u32 slot = handles_.toDense(id);
        if (slot < n && !doomed[slot]) {
            doomed[slot] = 1u;
            if (deltaTrackEnabled_) deltaDeletedGuids_.push_back(guids_[slot]);
            ++doomedCount;
        }
    }
    if (doomedCount == 0u) return;

    // Preserve Target-freeze contract for any surviving owner constrained by a deleted enabled Target
    if (freezeTargetOwners && !historyReplay_ && !targetParams_.empty()) {
        TransformDeltaEntry freezeDelta{};
        if (freezeDeletedTargets(ids, doomed, freezeDelta)) {
            for (const auto& item : freezeDelta.items) setLocalTransform(item.id, item.afterLocal);
        }
    }

    // Exit any active MorphEditSession on doomed entities before erasing morphTags_ so saved timeline restores (C14-05b)
    if (!morphTags_.empty()) {
        for (u32 slot = 0u; slot < n; ++slot) {
            if (!doomed[slot]) continue;
            const EntityId eid = entityIds_[slot];
            if (auto mit = morphTags_.find(eid.raw); mit != morphTags_.end() && mit->second.editSession.active) {
                exitMorphEditSession(eid);
            }
        }
    }

    // O(N) full-wipe fast path (e.g. Ctrl+A -> Delete on 500,000 objects: <5 ms instead of minutes!)
    if (doomedCount == n) {
        for (u32 i = 0u; i < n; ++i) {
            authorData_.eraseOwner(guids_[i]);
            fields_.eraseOwner(guids_[i]);
            handles_.free(entityIds_[i]);
        }
        const bool removedCamera = !cameraParams_.empty();
        const bool removedLight  = !lightParams_.empty();
        const bool removedCad    = !splineData_.empty() || !splinePatchParams_.empty() ||
                                   !extrudeParams_.empty() || !latheParams_.empty() ||
                                   !sweepParams_.empty() || !booleanParams_.empty() ||
                                   !uniteParams_.empty() || !paramSolidDescs_.empty() ||
                                   !paramSplineDescs_.empty() || !plantParams_.empty();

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
    liveMeshRefCounts_.clear();
        materialIds_.clear();
        colorRgba8_.clear();
        roughness8_.clear();
        metallic8_.clear();
        matTypes_.clear();
        flags_.clear();
        folded_.clear();
        explicitPivots_.clear();
        frozenGroupRoot_ = EntityId::invalid();
        dirtyTransform_.clear();
        dirtyGpu_.clear();
        names_.clear();
        siblingOrders_.clear();
        guidMap_.clear();

        instanceParams_.clear();
        symmetryParams_.clear();
        clonerParams_.clear();
        cameraParams_.clear();
        cameraNavRevisions_.clear();
        manualAnimOverrideRev_.clear();
        targetParams_.clear();
        stockAssetParams_.clear();
        plantMatBindings_.clear();
        morphTags_.clear();
        physicsTags_.clear();
        curvatureTags_.clear();
        quadPatchTags_.clear();
        materialTags_.clear();
    namedSurfaces_.clear();
        entityErrors_.clear();
        lastGeneratorErrors_.clear();
        resolvedSplineSummaries_.clear();
        entityMeshLocalOrigin_.clear();
        booleanEvalReports_.clear();
        opaqueObjectParams_.clear();
        lightParams_.clear();
        splineData_.clear();
        splinePatchParams_.clear();
        extrudeParams_.clear();
        latheParams_.clear();
        sweepParams_.clear();
        booleanParams_.clear();
        uniteParams_.clear();
        paramSolidDescs_.clear();
        paramSplineDescs_.clear();
        plantParams_.clear();
        lastCsgEvalCache_.clear();
        lastParamSolidCache_.clear();
        meshSlotRev_.clear();
        surfaceCdfCache_.clear();
        cadStructureRevision_ = 1;
        profileUsers_.clear();
        pendingCadOwners_.clear();
        dirtyWhileDisabledCad_.clear();
        profileGraphRevision_ = scopedCadRevision_ = 0;
        pendingSweepPreviews_.clear();
        sweepPreviewHistoryRev_ = historyReplayRevision_;

        selectedList_.clear();
        selectedCount_   = 0u;
        primarySelected_ = EntityId::invalid();
        hovered_         = EntityId::invalid();
        activeSymOcc_    = {};
        lastEvaluatedOccurrences_.clear();
        solo_.clear();
        dirtyTransformList_.clear();
        dirtyGpuList_.clear();
        depthOrder_.clear();
        levelOffsets_.clear();
        childOffsets_.clear();
        childSlots_.clear();
        childIndexRevision_ = 0u;

        depthOrderDirty_      = true;
        allTransformsDirty_   = true;
        fullGpuUploadPending_ = true;
        ++selectionRevision_;
        ++structureRevision_;
        ++cadStructureRevision_;
        ++transformRevision_;
        ++visibilityRevision_;
        if (removedLight) ++lightRevision_;
        if (removedCad)   ++cadGeneratorRevision_;
        if (removedCamera) {
            refreshHistoryTextureBytes();
            if (!historyReplay_) enforceHistoryBudget();
        }
        return;
    }

    // General O(N) subset compaction (zero O(N^2) child scans or per-entity std::erase!)
    // Compute live world frames for all detached surviving children BEFORE clearing parent links
    // so simultaneously frozen Targets or dirty ancestor poses are preserved accurately (C-07).
    std::vector<std::pair<u32, SceneFrame>> detachedSurviving;
    for (u32 i = 0u; i < n; ++i) {
        if (!doomed[i] && parentSlots_[i] < n && doomed[parentSlots_[i]]) {
            detachedSurviving.emplace_back(i, liveWorldFrame(i));
        }
    }
    for (const auto& [ci, wf] : detachedSurviving) {
        parentSlots_[ci]     = kInvalidU32;
        localTransforms_[ci] = wf;
    }

    bool removedCamera = false;
    bool removedLight  = false;
    bool removedCad    = false;
    bool removedSel    = false;
    for (u32 i = 0u; i < n; ++i) {
        if (!doomed[i]) continue;
        const EntityId id = entityIds_[i];
        const Guid128 dg = guids_[i];
        guidMap_.erase(dg);
        authorData_.eraseOwner(dg);
        fields_.eraseOwner(dg);
        dropOwnerData(id, removedCamera, removedLight, removedCad);
        if (flags_[i] & kEntitySelected) removedSel = true;
        if (primarySelected_ == id) primarySelected_ = EntityId::invalid();
        if (hovered_ == id) hovered_ = EntityId::invalid();
        if (activeSymOcc_.active && (activeSymOcc_.sourceId == id || activeSymOcc_.ownerId == id)) {
            activeSymOcc_ = {};
        }
        handles_.free(id);
    }
    solo_.prune([&](Guid128 ig) { return guidMap_.contains(ig); });

    std::vector<u32> oldToNew(n, kInvalidU32);
    u32 write = 0u;
    for (u32 read = 0u; read < n; ++read) {
        if (doomed[read]) {
            adjustLiveMeshRef(meshIndices_[read], -1);
            continue;
        }
        oldToNew[read] = write;
        if (write != read) {
            entityIds_[write]       = entityIds_[read];
            guids_[write]           = guids_[read];
            kinds_[write]           = kinds_[read];
            parentSlots_[write]     = parentSlots_[read];
            depths_[write]          = depths_[read];
            localTransforms_[write] = localTransforms_[read];
            localPivots_[write]     = localPivots_[read];
            worldTransforms_[write] = worldTransforms_[read];
            localSpheres_[write]    = localSpheres_[read];
            meshIndices_[write]     = meshIndices_[read];
            materialIds_[write]     = materialIds_[read];
            colorRgba8_[write]      = colorRgba8_[read];
            roughness8_[write]      = roughness8_[read];
            metallic8_[write]       = metallic8_[read];
            matTypes_[write]        = matTypes_[read];
            flags_[write]           = flags_[read];
            folded_[write]          = folded_[read];
            explicitPivots_[write]     = explicitPivots_[read];
            names_[write]           = std::move(names_[read]);
            siblingOrders_[write]   = siblingOrders_[read];
        }
        ++write;
    }

    entityIds_.resize(write);
    guids_.resize(write);
    kinds_.resize(write);
    parentSlots_.resize(write);
    depths_.resize(write);
    localTransforms_.resize(write);
    localPivots_.resize(write);
    worldTransforms_.resize(write);
    localSpheres_.resize(write);
    meshIndices_.resize(write);
    materialIds_.resize(write);
    colorRgba8_.resize(write);
    roughness8_.resize(write);
    metallic8_.resize(write);
    matTypes_.resize(write);
    flags_.resize(write);
    folded_.resize(write);
    explicitPivots_.resize(write);
    dirtyTransform_.assign(write, 1u);
    dirtyGpu_.assign(write, 1u);
    names_.resize(write);
    siblingOrders_.resize(write);

    for (u32 i = 0u; i < write; ++i) {
        handles_.updateDense(entityIds_[i], i);
        if (parentSlots_[i] < n) parentSlots_[i] = oldToNew[parentSlots_[i]];
    }

    if (removedSel) {
        std::vector<EntityId> keptSel;
        keptSel.reserve(selectedList_.size());
        for (EntityId sid : selectedList_) {
            const u32 s = handles_.toDense(sid);
            if (s < write && (flags_[s] & kEntitySelected)) keptSel.push_back(sid);
        }
        selectedList_  = std::move(keptSel);
        selectedCount_ = static_cast<u32>(selectedList_.size());
        if (!primarySelected_.isValid() && !selectedList_.empty()) {
            primarySelected_ = selectedList_.front();
        }
        ++selectionRevision_;
    }

    dirtyTransformList_.clear();
    dirtyGpuList_.clear();
    depthOrderDirty_      = true;
    allTransformsDirty_   = true;
    fullGpuUploadPending_ = true;
    ++structureRevision_;
    ++cadStructureRevision_;
    ++transformRevision_;
    ++visibilityRevision_;
    if (removedLight) ++lightRevision_;
    if (removedCad)   ++cadGeneratorRevision_;
    if (removedCamera) {
        refreshHistoryTextureBytes();
        if (!historyReplay_) enforceHistoryBudget();
    }
}

void SceneStore::markDirtySlot(u32 denseSlot) {
    if (!dirtyGpu_[denseSlot]) {
        dirtyGpu_[denseSlot] = 1;
        dirtyGpuList_.push_back(denseSlot);
    }
}

Mat4d SceneStore::objectFrameMm(u32 slot, bool objectSpace) const {
    const auto pivot = localPivots_[slot].millimetres();
    const auto parent = parentSlots_[slot];
    if (!objectSpace || parent == kInvalidU32 || kinds_[parent] == EntityKind::Cloner)
        return Mat4d::mulAffine(liveWorldFrame(slot).millimetres(), pivot);

    // Remove the common origin before composition, as in placePosition.
    auto basis = liveWorldFrame(parent).millimetres();
    basis.m[12] = basis.m[13] = basis.m[14] = 0.;
    const auto inverse = Mat4d::inverseAffine(Mat4d::polarDecomposeBasis(basis));
    const auto local = Mat4d::mulAffine(localTransforms_[slot].millimetres(), pivot);
    return Mat4d::mulAffine(Mat4d::mulAffine(inverse, basis), local);
}

void SceneStore::setLocalTransform(EntityId id, const SceneFrame& local) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    localTransforms_[slot] = local;
    if (!evaluatingAnimation_ && !historyReplay_) {
        if (animation_.hasTracks()) {
            manualAnimOverrideRev_[guids_[slot]] = animation_.entityTrackFingerprint(guids_[slot]);
        } else {
            manualAnimOverrideRev_.erase(guids_[slot]);
        }
    }
    if (!dirtyTransform_[slot]) {
        dirtyTransform_[slot] = 1;
        dirtyTransformList_.push_back(slot);
    }
    markDirtySlot(slot);
    if (kinds_[slot] == EntityKind::Light) ++lightRevision_;
    // Moving a Target (or an ancestor of a Target) must dirty the constrained owner so evaluateHierarchy
    // recomputes its authored world matrix before reapplying the Target constraint!
    if (!targetParams_.empty()) {
        for (const auto& [rawId, tp] : targetParams_) {
            const EntityId tid{rawId};
            if (!isAlive(tid) || !tp.targetGuid.isValid()) continue;
            if (tid == id || isAncestorOf(id, tid)) {
                const EntityId ownerId = findByGuid(tp.targetGuid);
                if (ownerId.isValid()) {
                    const u32 oSlot = handles_.toDense(ownerId);
                    if (oSlot != kInvalidU32 && !dirtyTransform_[oSlot]) {
                        dirtyTransform_[oSlot] = 1;
                        dirtyTransformList_.push_back(oSlot);
                    }
                }
            }
        }
    }
    changeCadInput(id, CadChange::Local);
    ++transformRevision_;
}

void SceneStore::setLocalPivot(EntityId id, const SceneFrame& pivot) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    localPivots_[slot] = pivot;
    if (kinds_[slot] == EntityKind::Group) frozenGroupRoot_ = EntityId::invalid();
    if (!dirtyTransform_[slot]) {
        dirtyTransform_[slot] = 1;
        dirtyTransformList_.push_back(slot);
    }
    if (!targetParams_.empty()) allTransformsDirty_ = true;
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    changeCadInput(id, CadChange::Pivot);
    ++transformRevision_;
}

void SceneStore::setName(EntityId id, std::string name) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    // Move assignment of a short string can retain the previous allocation.
    // Return that storage to the temporary before history captures the name.
    names_[slot].swap(name);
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
    if (auto it = materialTags_.find(id.raw); it != materialTags_.end()) {
        for (auto& tag : it->second) if (isUnmaskedMaterialTag(tag)) tag.materialId = materialId;
    }
    // Preserve the owner's inline appearance behind an explicit binding.
    // Removing a tag or replaying Undo must expose that color again.
    markDirtySlot(slot);
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    ++materialRevision_;
}

void SceneStore::adjustLiveMeshRef(u32 mi, i32 delta) {
    if (mi == kInvalidU32 || delta == 0) return;
    if (delta > 0) {
        if (mi >= liveMeshRefCounts_.size()) liveMeshRefCounts_.resize(static_cast<size_t>(mi) + 1u, 0u);
        liveMeshRefCounts_[mi] += static_cast<u32>(delta);
    } else {
        const u32 dec = static_cast<u32>(-delta);
        if (mi < liveMeshRefCounts_.size()) {
            liveMeshRefCounts_[mi] = (liveMeshRefCounts_[mi] > dec) ? (liveMeshRefCounts_[mi] - dec) : 0u;
            if (!liveMeshRefCounts_[mi] && !surfaceCdfCache_.empty()) surfaceCdfCache_.erase(mi);
        }
    }
}

void SceneStore::assignMeshIndexSlot(u32 slot, u32 newMi) {
    if (slot >= meshIndices_.size()) return;
    const u32 oldMi = meshIndices_[slot];
    if (oldMi != newMi) {
        adjustLiveMeshRef(oldMi, -1);
        meshIndices_[slot] = newMi;
        adjustLiveMeshRef(newMi, +1);
    }
    if (slot < entityIds_.size()) {
        const u32 rawId = entityIds_[slot].raw;
        if (canonicalMeshesMut_ && newMi < canonicalMeshesMut_->size() &&
            (*canonicalMeshesMut_)[newMi].hasLocalOrigin()) {
            entityMeshLocalOrigin_[rawId] = (*canonicalMeshesMut_)[newMi].localOrigin;
        } else if (!entityMeshLocalOrigin_.empty()) {
            entityMeshLocalOrigin_.erase(rawId);
        }
    }
}

void SceneStore::setMeshIndex(EntityId id, u32 meshIndex, BoundingSphere4f localSphere) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    assignMeshIndexSlot(slot, meshIndex);
    if (meshIndex != kInvalidU32) {
        ++meshSlotRev_[meshIndex];
        if (!surfaceCdfCache_.empty()) surfaceCdfCache_.erase(meshIndex);
    }
    localSpheres_[slot] = localSphere;
    markDirtySlot(slot);
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    ++structureRevision_;
    ++cadStructureRevision_;
}

void SceneStore::updateLocalSphere(EntityId id, BoundingSphere4f localSphere) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const BoundingSphere4f& cur = localSpheres_[slot];
    if (cur.x == localSphere.x && cur.y == localSphere.y &&
        cur.z == localSphere.z && cur.r == localSphere.r) {
        return;
    }
    localSpheres_[slot] = localSphere;
    markDirtySlot(slot);
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
}

bool SceneStore::isFolded(EntityId id) const {
    const u32 slot = handles_.toDense(id);
    return slot != kInvalidU32 && folded_[slot];
}

bool SceneStore::setFolded(EntityId id, bool folded) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32 || folded_[slot] == folded) return false;
    folded_[slot] = folded;
    return true;
}

void SceneStore::setVisible(EntityId id, bool visible) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const bool was = (flags_[slot] & kEntityVisible) != 0;
    if (was == visible) return;
    if (visible) flags_[slot] |= kEntityVisible;
    else flags_[slot] &= static_cast<u8>(~kEntityVisible);
    markVisibilityDirty(slot);
}

void SceneStore::setEnabled(EntityId id, bool enabled) {
    setPropertyFlag(id, true, enabled);
}

void SceneStore::publishEnabled(u32 slot, bool enabled) {
    const auto id = entityIds_[slot];
    const EntityKind k = kinds_[slot];
    const bool wasEnabled = (flags_[slot] & kEntityEnabled) != 0u;
    const bool hasProfileGens =
        !splinePatchParams_.empty() || !extrudeParams_.empty() ||
        !latheParams_.empty() || !sweepParams_.empty();

    std::vector<u32> affectedProfileOwners;
    bool profileFallback = false;
    auto addUniqueProfileOwner = [&](u32 ownerRaw) {
        if (std::find(affectedProfileOwners.begin(), affectedProfileOwners.end(), ownerRaw) ==
            affectedProfileOwners.end()) {
            affectedProfileOwners.push_back(ownerRaw);
        }
    };

    // Inspect profile dependencies BEFORE clearing kEntityEnabled on an Instance,
    // because profileNode(slot) stops resolving disabled Instances.
    if (!enabled && wasEnabled && k == EntityKind::Instance && hasProfileGens) {
        if (!ensureProfileUsers()) {
            profileFallback = true;
        } else {
            const auto [first, end] = profileUsers_.equal_range(id.raw);
            for (auto it = first; it != end; ++it) addUniqueProfileOwner(it->second.owner);
            const u32 p = parentSlots_[slot];
            if (p < count() && editor::profileGenerator(kinds_[p])) {
                addUniqueProfileOwner(entityIds_[p].raw);
            }
        }
    }

    if (enabled) flags_[slot] |= kEntityEnabled;
    else flags_[slot] &= static_cast<u8>(~kEntityEnabled);
    markVisibilityDirty(slot);

    if (k == EntityKind::Light) {
        ++lightRevision_;
        return;
    }
    if (!lightParams_.empty()) {
        for (const auto& [lRaw, _] : lightParams_) {
            const EntityId lid{lRaw};
            if (isAlive(lid) && isAncestorOf(id, lid)) {
                ++lightRevision_;
                break;
            }
        }
    }
    if (k == EntityKind::Camera) return;
    if (k == EntityKind::Target) {
        EntityId ownerId = EntityId::invalid();
        if (auto it = targetParams_.find(id.raw); it != targetParams_.end() && it->second.targetGuid.isValid()) {
            ownerId = findByGuid(it->second.targetGuid);
            if (ownerId.isValid()) {
                const u32 oSlot = handles_.toDense(ownerId);
                if (oSlot != kInvalidU32) {
                    if (!dirtyTransform_[oSlot]) {
                        dirtyTransform_[oSlot] = 1;
                        dirtyTransformList_.push_back(oSlot);
                    }
                    markDirtySlot(oSlot);
                }
            }
        }
        ++transformRevision_;
        if (hasCadGenerators() && ownerId.isValid()) {
            changeCadInput(ownerId, CadChange::Local);
        }
        return;
    }

    if (!hasCadGenerators()) return;

    const bool isPatchSpline = (k == EntityKind::Spline) && [&]() {
        const auto* sd = splineData(id);
        return sd && sd->isSurfacePatch;
    }();
    const bool isCadSurfaceKind =
        k == EntityKind::SplinePatch || k == EntityKind::Extrude ||
        k == EntityKind::Lathe || k == EntityKind::Sweep ||
        k == EntityKind::ParamSolid || k == EntityKind::Plant ||
        k == EntityKind::Boolean || k == EntityKind::Unite ||
        isPatchSpline;
    if (isCadSurfaceKind) {
        if (!enabled) {
            clearEntityError(id);
        } else {
            const bool needsRebuild =
                meshIndices_[slot] == kInvalidU32 ||
                dirtyWhileDisabledCad_.contains(id.raw) ||
                (k == EntityKind::SplinePatch && !resolvedSplineSummaries_.contains(id.raw));
            if (needsRebuild) queueScopedCadOwner(id);
        }
    }

    if (hasProfileGens) {
        if (k == EntityKind::Instance) {
            if (!enabled) {
                if (!affectedProfileOwners.empty()) profileGraphRevision_ = 0;
            } else {
                const u32 p = parentSlots_[slot];
                bool maySupplyProfile = (p < count() && editor::profileGenerator(kinds_[p]));
                if (!maySupplyProfile) {
                    if (const auto* ip = instanceParams(id); ip && ip->sourceGuid.isValid()) {
                        const EntityId src = findByGuid(ip->sourceGuid);
                        if (isAlive(src)) {
                            const EntityKind sk = kinds_[handles_.toDense(src)];
                            maySupplyProfile = (sk == EntityKind::Spline || sk == EntityKind::ParamSpline ||
                                                sk == EntityKind::Group || sk == EntityKind::Instance);
                        }
                    }
                }
                if (maySupplyProfile) {
                    profileGraphRevision_ = 0;
                    if (!ensureProfileUsers()) {
                        profileFallback = true;
                    } else {
                        const auto [first, end] = profileUsers_.equal_range(id.raw);
                        for (auto it = first; it != end; ++it) addUniqueProfileOwner(it->second.owner);
                        if (p < count() && editor::profileGenerator(kinds_[p])) {
                            addUniqueProfileOwner(entityIds_[p].raw);
                        }
                    }
                }
            }
        } else if (k == EntityKind::Spline || k == EntityKind::ParamSpline) {
            if (!ensureProfileUsers()) {
                profileFallback = true;
            } else {
                const auto [first, end] = profileUsers_.equal_range(id.raw);
                for (auto it = first; it != end; ++it) addUniqueProfileOwner(it->second.owner);
                const u32 p = parentSlots_[slot];
                if (p < count() && editor::profileGenerator(kinds_[p])) {
                    addUniqueProfileOwner(entityIds_[p].raw);
                }
                if (!affectedProfileOwners.empty()) profileGraphRevision_ = 0;
            }
        }
    }

    std::vector<u32> csgSeeds;
    csgSeeds.push_back(slot);
    if (profileFallback) {
        profileGraphRevision_ = 0;
        ++cadStructureRevision_;
        ++cadGeneratorRevision_;
    } else {
        for (u32 ownerRaw : affectedProfileOwners) {
            const EntityId ownerId{ownerRaw};
            if (!isAlive(ownerId)) continue;
            const u32 oSlot = handles_.toDense(ownerId);
            if ((flags_[oSlot] & kEntityEnabled) != 0u) {
                queueScopedCadOwner(ownerId);
                csgSeeds.push_back(oSlot);
            } else {
                dirtyWhileDisabledCad_.insert(ownerRaw);
            }
        }
    }

    if (!booleanParams_.empty() || !uniteParams_.empty()) {
        std::vector<u32> depCsgSlots;
        collectDependentCsgOwners(csgSeeds, false, depCsgSlots);
        for (u32 csgSlot : depCsgSlots) {
            const EntityId csgId = entityIds_[csgSlot];
            if ((flags_[csgSlot] & kEntityEnabled) != 0u) {
                queueScopedCadOwner(csgId);
            } else {
                dirtyWhileDisabledCad_.insert(csgId.raw);
            }
        }
    }
}

void SceneStore::setSelected(EntityId id, bool selected) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const bool was = (flags_[slot] & kEntitySelected) != 0;
    if (selected) {
        if (!was) {
            ++selectedCount_;
            selectedList_.push_back(id);
            ++selectionRevision_;
        }
        flags_[slot] |= kEntitySelected;
        primarySelected_ = id;
    } else {
        if (was) {
            if (selectedCount_ > 0) --selectedCount_;
            std::erase(selectedList_, id);
            ++selectionRevision_;
        }
        flags_[slot] &= static_cast<u8>(~kEntitySelected);
        if (primarySelected_ == id) {
            primarySelected_ = selectedList_.empty() ? EntityId::invalid() : selectedList_.front();
        }
    }
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
}

void SceneStore::toggleSelected(EntityId id) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    setSelected(id, (flags_[slot] & kEntitySelected) == 0);
}

void SceneStore::setSelection(std::span<const EntityId> ids) {
    clearSelection();
    if (ids.empty()) return;
    selectedList_.reserve(ids.size());
    bool anyAdded = false;
    for (EntityId id : ids) {
        const u32 slot = handles_.toDense(id);
        if (slot == kInvalidU32) continue;
        if ((flags_[slot] & kEntitySelected) == 0u) {
            flags_[slot] |= kEntitySelected;
            ++selectedCount_;
            selectedList_.push_back(id);
            anyAdded = true;
        }
        primarySelected_ = id;
    }
    if (anyAdded) {
        ++selectionRevision_;
        if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    }
}

void SceneStore::setSelectionWithPrimary(std::span<const EntityId> ids, EntityId primary) {
    setSelection(ids);
    if (primary.isValid()) {
        const u32 slot = handles_.toDense(primary);
        if (slot != kInvalidU32 && (flags_[slot] & kEntitySelected) != 0u) {
            primarySelected_ = primary;
        }
    }
}

void SceneStore::setHovered(EntityId id) {
    if (hovered_ == id) return;
    if (hovered_.isValid()) {
        const u32 prev = handles_.toDense(hovered_);
        if (prev != kInvalidU32) {
            flags_[prev] &= static_cast<u8>(~kEntityHovered);
        }
    }
    hovered_ = id;
    if (hovered_.isValid()) {
        const u32 cur = handles_.toDense(hovered_);
        if (cur != kInvalidU32) {
            flags_[cur] |= kEntityHovered;
        }
    }
}

void SceneStore::clearSelection() {
    activeSymOcc_ = {};
    if (selectedCount_ == 0 && !primarySelected_.isValid() && selectedList_.empty()) return;
    const u32 n = count();
    if (!selectedList_.empty() && selectedList_.size() <= (n / 8u) + 16u) {
        for (EntityId sid : selectedList_) {
            const u32 s = handles_.toDense(sid);
            if (s != kInvalidU32 && (flags_[s] & kEntitySelected)) {
                flags_[s] &= static_cast<u8>(~kEntitySelected);
            }
        }
    } else {
        for (u32 i = 0; i < n; ++i) {
            if (flags_[i] & kEntitySelected) {
                flags_[i] &= static_cast<u8>(~kEntitySelected);
            }
        }
    }
    selectedList_.clear();
    primarySelected_ = EntityId::invalid();
    selectedCount_ = 0;
    ++selectionRevision_;
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
}

void SceneStore::selectSingle(EntityId id) {
    activeSymOcc_ = {};
    if (selectedCount_ == 1 && primarySelected_ == id && id.isValid()) {
        const u32 s = handles_.toDense(id);
        if (s != kInvalidU32 && (flags_[s] & kEntitySelected)) {
            ++selectionRevision_;
            return;
        }
    }
    clearSelection();
    if (id.isValid()) setSelected(id, true);
}

} // namespace frame
