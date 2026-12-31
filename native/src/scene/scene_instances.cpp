#include "scene_store_internal.hpp"
#include "core/expansion_budget.hpp"
#include "editor/replica_graph.hpp"
#include "editor/selection.hpp"
#include "geometry/spline_sampling.hpp"
#include <cstring>

namespace frame {

using namespace store_detail;

bool SceneStore::applyInstanceLocalization(const HistoryLocalizeOp& op, bool undo) {
    const auto owner = findByGuid(op.owner);
    if (!isAlive(owner)) return false;
    const u32 slot = handles_.toDense(owner);
    if (undo) {
        instanceParams_[owner.raw] = op.source;
    } else {
        instanceParams_.erase(owner.raw);
    }
    kinds_[slot] = undo ? EntityKind::Instance : EntityKind::Group;
    explicitPivots_[slot] = !undo || op.explicitPivot;
    assignMeshIndexSlot(slot, undo ? op.displayMesh : kInvalidU32);
    localSpheres_[slot] = undo ? op.sphere : BoundingSphere4f{};
    lastGeneratorErrors_.erase(owner.raw);
    markDirtySlot(slot);
    markCadDirty();
    ++structureRevision_;
    ++cadStructureRevision_;
    fullGpuUploadPending_ = true;
    if (undo) return restoreSelection(op.before);
    selectSingle(owner);
    return true;
}

void SceneStore::finishInstanceLocalization(EntityId owner, HistoryEntry* history) {
    const u32 slot = handles_.toDense(owner);
    HistoryLocalizeOp op{guids_[slot], *instanceParams(owner), meshIndices_[slot], localSpheres_[slot],
                         bool(explicitPivots_[slot]), history ? captureSelection() : HistorySelection{}};
    applyInstanceLocalization(op, false);
    if (history) history->ops.emplace_back(std::move(op));
}

bool SceneStore::localizeInstances(std::span<const EntityId> ids, const std::function<bool(EntityId)>& readFile) {
    for (const EntityId id : ids)
        if (!isAlive(id) || !instanceParams(id)) return false;
    const auto roots = distinctRoots({ids.begin(), ids.end()}, false);
    if (roots.empty()) return false;
    const auto unpack = [&](EntityId id) {
        const auto* ip = instanceParams(id);
        if (!ip) return false;
        if (!ip->externalFile.empty()) return readFile(id);
        return ip->sourceGuid.isValid() && !bakeGeneratorToEntities(id, true).empty();
    };
    if (roots.size() == 1u) return unpack(roots.front());

    // Retain the pending Redo branch and all provisional identities until
    // the last placement has succeeded. A surrounding api.batch owns rollback.
    const bool ownBatch = !history_.recording();
    if (ownBatch && !beginAtomicBatch(roots.size() + 1u)) return false;
    for (EntityId id : roots) {
        if (!unpack(id) || atomicBatchFailed()) {
            if (ownBatch) rollbackAtomicBatch();
            return false;
        }
    }
    auto before = captureSelection();
    setSelectionWithPrimary(roots, roots.front());
    HistoryEntry selection;
    selection.ops.emplace_back(HistorySelectionOp{std::move(before), captureSelection()});
    commitHistory(std::move(selection));
    if (!ownBatch) return !atomicBatchFailed();
    if (commitAtomicBatch()) return true;
    rollbackAtomicBatch();
    return false;
}

// The owner keeps its frame. The copied root cancels exactly its source pivot.
// Avoid a parent/world round trip, especially below distant or mirrored parents.
bool InstanceParams::localizeFrame(const Mat4d& sourcePivotMm, Mat4d& localMm) {
    if (!Mat4d::tryInverseAffine(sourcePivotMm, localMm)) return false;
    for (double value : localMm.m) if (!std::isfinite(value)) return false;
    return true;
}

// Each input is omitted (-1), explicitly cleared (0) or supplied (1).
// The ABI carries only presence and intent. Names and paths stay host-owned.
u32 InstanceParams::sourceWrites(i32 object, i32 file) {
    if (object < -1 || object > 1 || file < -1 || file > 1 || (object == 1 && file == 1))
        return Conflict;
    if (object == 1 || file == 1) return Object | File;
    return (object == 0 ? Object : 0u) | (file == 0 ? File : 0u);
}

bool InstanceParams::applySource(const Guid128* object, const std::string* file) {
    const u32 write = sourceWrites(object ? int(object->isValid()) : -1, file ? int(!file->empty()) : -1);
    if (write == Conflict) return false;
    if (write & Object) sourceGuid = object ? *object : Guid128{};
    if (write & File) {
        if (file) externalFile = *file;
        else externalFile.clear();
    }
    return true;
}

// =============================================================================
// LCA-Cancelling Relative Frames (PWA `objectRelativeFrame` parity)
// =============================================================================

EntityId SceneStore::transformParentOf(EntityId id) const {
    if (!isAlive(id)) return EntityId::invalid();
    const u32 ps = parentSlots_[handles_.toDense(id)];
    if (ps == kInvalidU32 || kinds_[ps] == EntityKind::Cloner) return EntityId::invalid();
    return entityIds_[ps];
}

void SceneStore::ensureConstrainedPoseCache() const {
    const u32 n = count();
    if (constrainedPoseCache_.size() == n &&
        constrainedPoseStructRev_ == structureRevision_ &&
        constrainedPoseVisRev_ == visibilityRevision_) {
        return;
    }
    constrainedPoseCache_.assign(n, 0u);
    for (u32 i = 0u; i < n; ++i) {
        if (kinds_[i] == EntityKind::Camera) constrainedPoseCache_[i] = 1u;
    }
    for (const auto& [tRaw, tp] : targetParams_) {
        const EntityId tid{tRaw};
        if (!isAlive(tid) || (flags_[handles_.toDense(tid)] & kEntityEnabled) == 0u) continue;
        const EntityId aimed = findByGuid(tp.targetGuid);
        if (aimed.isValid() && isAlive(aimed)) {
            constrainedPoseCache_[handles_.toDense(aimed)] = 1u;
        }
    }
    constrainedPoseStructRev_ = structureRevision_;
    constrainedPoseVisRev_    = visibilityRevision_;
}

bool SceneStore::isPoseConstrained(EntityId id) const {
    if (!isAlive(id)) return false;
    ensureConstrainedPoseCache();
    const u32 slot = handles_.toDense(id);
    return slot < constrainedPoseCache_.size() && constrainedPoseCache_[slot] != 0u;
}

Mat4d SceneStore::objectRelativeFrame(EntityId source, EntityId target, bool inMm) const {
    if (source == target) return Mat4d::identity();
    ensureConstrainedPoseCache();
    const u32 n = count();
    // Collect only the two ancestor chains (O(depth)) into compact portable replica::SceneNodes.
    std::vector<u32> chainSlots;
    chainSlots.reserve(16u);
    auto appendChain = [&](EntityId start) {
        EntityId cur = start;
        u32 guard = 0u;
        while (cur.isValid() && isAlive(cur) && guard++ < n + 2u) {
            const u32 s = handles_.toDense(cur);
            if (std::find(chainSlots.begin(), chainSlots.end(), s) != chainSlots.end()) break;
            chainSlots.push_back(s);
            cur = transformParentOf(cur);
        }
    };
    appendChain(source);
    appendChain(target);

    auto localIndex = [&](u32 denseSlot) noexcept -> u32 {
        for (u32 i = 0u; i < static_cast<u32>(chainSlots.size()); ++i) {
            if (chainSlots[i] == denseSlot) return i;
        }
        return editor::replica::kNone;
    };

    std::vector<editor::replica::SceneNode> nodes(chainSlots.size());
    for (u32 i = 0u; i < static_cast<u32>(chainSlots.size()); ++i) {
        const u32 s = chainSlots[i];
        auto& rn = nodes[i];
        const u32 ps = parentSlots_[s];
        rn.parent = (ps < n && kinds_[ps] != EntityKind::Cloner) ? localIndex(ps) : editor::replica::kNone;
        rn.kind   = (kinds_[s] == EntityKind::Camera) ? editor::replica::NodeKind::Camera
                  : (kinds_[s] == EntityKind::Cloner) ? editor::replica::NodeKind::Cloner
                                                      : editor::replica::NodeKind::Other;
        if (s < constrainedPoseCache_.size() && constrainedPoseCache_[s] != 0u) {
            rn.flags |= editor::replica::kConstrainedPose;
        }
        rn.localMm = localTransforms_[s].packedMm();
        rn.worldMm = worldTransforms_[s].packedMm();
    }
    const u32 srcIdx = (source.isValid() && isAlive(source)) ? localIndex(handles_.toDense(source)) : editor::replica::kNone;
    const u32 tgtIdx = (target.isValid() && isAlive(target)) ? localIndex(handles_.toDense(target)) : editor::replica::kNone;

    Mat4d relMm = Mat4d::identity();
    if (!editor::replica::objectRelativeFrame(nodes, srcIdx, tgtIdx, relMm)) {
        const Mat4d srcW = (source.isValid() && isAlive(source)) ? worldTransforms_[handles_.toDense(source)].millimetres() : Mat4d::identity();
        const Mat4d tgtW = (target.isValid() && isAlive(target)) ? worldTransforms_[handles_.toDense(target)].millimetres() : Mat4d::identity();
        Mat4d invTgt = Mat4d::identity();
        if (Mat4d::tryInverseAffine(tgtW, invTgt)) relMm = Mat4d::mulAffine(invTgt, srcW);
        else relMm = srcW;
    }
    if (!inMm) {
        relMm.m[12] *= 0.001;
        relMm.m[13] *= 0.001;
        relMm.m[14] *= 0.001;
    }
    return relMm;
}

// =============================================================================
// Generator Evaluation (Instance / Symmetry / Cloner) & Active Scene Lights
// =============================================================================

void SceneStore::collectSubtreeMeshes(EntityId root,
                                      const Mat4d& transformPrefix,
                                      EntityId ownerOverride,
                                      u8 ownerFlagsOverride,
                                      std::vector<EvaluatedOccurrence>& out,
                                      const GeneratorPath* path,
                                      bool fromSymmetry,
                                      bool ignoreRootVisibility,
                                      bool requireEnabled,
                                      EntityId relativeTo,
                                      const Mat4d* worldSymmetryPrefix) const {
    if (!isAlive(root)) return;
    // Hierarchy depth is independent of generator dependencies. Walk ordinary
    // subtrees iteratively in browser order and detect cycles on generator edges.
    const EntityId start = root;
    const Mat4d symWorld = worldSymmetryPrefix ? *worldSymmetryPrefix : transformPrefix;
    std::vector<EntityId> pending;
    do {
        if (!pending.empty()) {
            root = pending.back();
            pending.pop_back();
        }
        const u32 slot = handles_.toDense(root);
        if (!(ignoreRootVisibility && root == start) && (flags_[slot] & kEntityVisible) == 0 && ownerOverride != root) continue;
        if (requireEnabled && (flags_[slot] & kEntityEnabled) == 0) continue;

        const EntityKind k = kinds_[slot];
        const bool isRenderableSolid =
            (k == EntityKind::Mesh || k == EntityKind::StockAsset ||
             k == EntityKind::ParamSolid || k == EntityKind::Plant || k == EntityKind::SplinePatch ||
             k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
             k == EntityKind::Boolean || k == EntityKind::Unite || k == EntityKind::Spline);
        if (isRenderableSolid && meshIndices_[slot] != kInvalidU32) {
            EvaluatedOccurrence occ{};
            occ.ownerId              = ownerOverride.isValid() ? ownerOverride : root;
            occ.sourceId             = root;
            occ.symmetrySourceId     = fromSymmetry ? root : EntityId::invalid();
            const Mat4d leafFrame    = placedEntityWorld(root,
                                           relativeTo.isValid()
                                               ? objectRelativeFrame(root, relativeTo)
                                               : worldTransforms_[slot].metres());
            occ.world                = Mat4d::mulAffine(transformPrefix, leafFrame);
            occ.sourceToOccurrence   = fromSymmetry ? symWorld : Mat4d::identity();
            occ.meshIndex            = meshIndices_[slot];
            occ.materialId           = effectiveMaterialId(root);
            occ.localSphere          = localSpheres_[slot];
            occ.colorRgba8           = colorRgba8_[slot];
            occ.roughness8           = roughness8_[slot];
            occ.metallic8            = metallic8_[slot];
            occ.matType              = matTypes_[slot];
            const u8 srcSelHover     = fromSymmetry ? static_cast<u8>(flags_[slot] & (kEntitySelected | kEntityHovered)) : 0u;
            occ.flags                = static_cast<u8>((ownerFlagsOverride & (kEntityVisible | kEntitySelected | kEntityHovered | kEntityEnabled)) | srcSelHover | kEntityVisible);
            occ.isSymmetryOccurrence = fromSymmetry;
            out.push_back(occ);
            if (k == EntityKind::Boolean || k == EntityKind::Unite) continue; // Consumes operand children!
        } else if (k == EntityKind::Boolean && (flags_[slot] & kEntityEnabled) != 0) {
            if (const auto* br = booleanEvalReport(root); br && br->evaluated && br->empty) {
                continue; // Clean empty Boolean consumes its operand children without leaking them!
            }
        } else if (k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner) {
            std::vector<EvaluatedOccurrence> nested;
            if (!path) {
                const bool okNested = relativeTo.isValid()
                    ? collectGeneratorLocalOccurrencesFor(root, nested, true)
                    : collectGeneratorOccurrencesFor(root, nested, true);
                if (!okNested) return;
            } else {
                for (auto* node = path; node; node = node->parent) {
                    if (node->id == root) { path->fail("Instance dependency cycle"); return; }
                }
                if (relativeTo.isValid()) {
                    expandGeneratorLocal(root, nested, {root, path, path->ok, path->error, path->recoverable}, true);
                } else {
                    expandGenerator(root, nested, {root, path, path->ok, path->error, path->recoverable}, true);
                }
                if (!path->ok) return;
            }
            const Mat4d nestedPrefix = relativeTo.isValid()
                ? Mat4d::mulAffine(transformPrefix, objectRelativeFrame(root, relativeTo))
                : transformPrefix;
            for (auto& no : nested) {
                no.world = Mat4d::mulAffine(nestedPrefix, no.world);
                if (fromSymmetry) {
                    if (k == EntityKind::Symmetry && no.isSymmetryOccurrence) {
                        // Nested Symmetry: compose reflection maps and preserve authored leaf source!
                        no.sourceToOccurrence = Mat4d::mulAffine(symWorld, no.sourceToOccurrence);
                    } else {
                        // Instance or Cloner inside Symmetry: stop at Instance/Cloner owner!
                        no.isSymmetryOccurrence = true;
                        no.symmetrySourceId     = root;
                        no.sourceToOccurrence   = symWorld;
                    }
                } else {
                    no.isSymmetryOccurrence = false;
                    no.symmetrySourceId     = EntityId::invalid();
                    no.sourceToOccurrence   = Mat4d::identity();
                }
                if (ownerOverride.isValid()) {
                    no.ownerId = ownerOverride;
                    const u8 symSel = no.isSymmetryOccurrence ? static_cast<u8>(no.flags & (kEntitySelected | kEntityHovered)) : 0u;
                    no.flags   = static_cast<u8>((ownerFlagsOverride & (kEntitySelected | kEntityHovered)) | symSel | kEntityVisible | kEntityEnabled);
                }
                out.push_back(no);
            }
            continue; // Nested generator already consumed its own children
        }

        const auto children = childSlotsOf(slot);
        for (size_t j = children.size(); j > 0; --j) pending.push_back(entityIds_[children[j - 1]]);
    } while (!pending.empty());
}

bool SceneStore::collectGeneratorLocalOccurrencesFor(EntityId genId,
                                                     std::vector<EvaluatedOccurrence>& out,
                                                     bool ignoreRootVisibility,
                                                     std::string* outError,
                                                     bool* outRecoverable) const {
    const auto before = out.size();
    bool ok = true;
    bool recoverable = false;
    std::string err;
#ifdef __cpp_exceptions
    try {
#endif
        expandGeneratorLocal(genId, out, {genId, nullptr, ok, &err, &recoverable}, ignoreRootVisibility);
#ifdef __cpp_exceptions
    } catch (const std::bad_alloc&) {
        ok = false;
        recoverable = true;
        if (err.empty()) err = "Could not allocate Cloner occurrence storage";
    }
#endif
    if (!ok) {
        out.resize(before);
        if (err.empty()) err = "Generator evaluation failed";
        lastGeneratorErrors_[genId.raw] = err;
        if (outError) *outError = err;
        if (outRecoverable) *outRecoverable = recoverable;
    } else {
        lastGeneratorErrors_.erase(genId.raw);
        if (outError) outError->clear();
        if (outRecoverable) *outRecoverable = false;
    }
    return ok;
}

bool SceneStore::collectGeneratorOccurrencesFor(EntityId genId,
                                                std::vector<EvaluatedOccurrence>& out,
                                                bool ignoreRootVisibility,
                                                std::string* outError,
                                                bool* outRecoverable) const {
    const auto before = out.size();
    if (!collectGeneratorLocalOccurrencesFor(genId, out, ignoreRootVisibility, outError, outRecoverable)) return false;
    if (isAlive(genId) && out.size() > before) {
        const Mat4d genWorld = worldTransforms_[handles_.toDense(genId)].metres();
        for (size_t i = before; i < out.size(); ++i) {
            out[i].world = Mat4d::mulAffine(genWorld, out[i].world);
        }
    }
    return true;
}

void SceneStore::expandGenerator(EntityId genId, std::vector<EvaluatedOccurrence>& outOccurrences,
                                 const GeneratorPath& path, bool ignoreRootVisibility) const {
    const size_t before = outOccurrences.size();
    expandGeneratorLocal(genId, outOccurrences, path, ignoreRootVisibility);
    if (!path.ok || !isAlive(genId) || outOccurrences.size() <= before) return;
    const Mat4d genWorld = worldTransforms_[handles_.toDense(genId)].metres();
    for (size_t i = before; i < outOccurrences.size(); ++i) {
        outOccurrences[i].world = Mat4d::mulAffine(genWorld, outOccurrences[i].world);
    }
}

void SceneStore::expandGeneratorLocal(EntityId genId, std::vector<EvaluatedOccurrence>& outOccurrences,
                                      const GeneratorPath& path, bool ignoreRootVisibility) const {
    if (!isAlive(genId)) return;
    const u32 gSlot = handles_.toDense(genId);
    if ((!ignoreRootVisibility && (flags_[gSlot] & kEntityVisible) == 0) || (flags_[gSlot] & kEntityEnabled) == 0) return;

    const EntityKind k = kinds_[gSlot];
    const Mat4d genWorld = worldTransforms_[gSlot].metres();
    const u8 ownerFlags  = flags_[gSlot];

    // Frame contract (index.html refreshMaterialOwners):
    // Replica owner material precedence: own -> source -> inherited ancestor.
    // An own material tag on Instance/Symmetry/Cloner unconditionally replaces
    // both the source's base material and per-triangle material face masks.
    auto applyGeneratorMaterialPrecedence = [&](size_t beginIdx, size_t endIdx, std::vector<EvaluatedOccurrence>& list) {
        const u32 ownMat = materialIds_[gSlot];
        if (ownMat != kInvalidU32 && ownMat < materials_.size()) {
            for (size_t oi = beginIdx; oi < endIdx; ++oi) {
                list[oi].materialId = ownMat;
                list[oi].overrideMeshMaterialMasks = true;
            }
            return;
        }
        const u32 pSlot = parentSlots_[gSlot];
        const u32 parentMat = (pSlot != kInvalidU32) ? effectiveMaterialId(entityIds_[pSlot]) : kInvalidU32;
        if (parentMat != kInvalidU32 && parentMat < materials_.size()) {
            for (size_t oi = beginIdx; oi < endIdx; ++oi) {
                if (list[oi].materialId != kInvalidU32) continue;
                const auto* srcTags = materialTags(list[oi].sourceId);
                const bool srcHasMasked = srcTags && !srcTags->empty();
                if (!srcHasMasked) list[oi].materialId = parentMat;
            }
        }
    };

    if (k == EntityKind::Instance) {
        const auto* ip = instanceParams(genId);
        if (!ip) return;
        // External File Instance: resolved geometry lives directly on `meshIndices_[gSlot]` keeping sourceGuid clean!
        if (!ip->externalFile.empty() && !ip->sourceGuid.isValid()) {
            if (meshIndices_[gSlot] != kInvalidU32) {
                EvaluatedOccurrence occ{};
                occ.ownerId     = genId;
                occ.sourceId    = genId;
                occ.world       = Mat4d::identity();
                occ.meshIndex   = meshIndices_[gSlot];
                occ.materialId  = effectiveMaterialId(genId);
                occ.localSphere = localSpheres_[gSlot];
                occ.colorRgba8  = colorRgba8_[gSlot];
                occ.roughness8  = roughness8_[gSlot];
                occ.metallic8   = metallic8_[gSlot];
                occ.matType     = matTypes_[gSlot];
                occ.flags       = ownerFlags;
                outOccurrences.push_back(occ);
            }
            return;
        }
        if (!ip->sourceGuid.isValid()) return;
        const EntityId src = findByGuid(ip->sourceGuid);
        if (!src.isValid() || src == genId || isAncestorOf(src, genId)) {
            path.fail("Instance requires an independent source");
            return;
        }
        const u32 sSlot = handles_.toDense(src);
        Mat4d invSrcPivot = Mat4d::identity();
        if (!Mat4d::tryInverseAffine(localPivots_[sSlot].metres(), invSrcPivot)) {
            path.fail("Instance source pivot is singular");
            return;
        }
        const size_t beforeCount = outOccurrences.size();
        // Frame contract (AGENTS.md): Referenced root visibility is independent of Instance visibility;
        // hidden descendant groups still prune their subtree.
        collectSubtreeMeshes(src, invSrcPivot, genId, ownerFlags, outOccurrences, &path, false, true, true, src);
        applyGeneratorMaterialPrecedence(beforeCount, outOccurrences.size(), outOccurrences);
        return;
    }

    if (k == EntityKind::Symmetry) {
        const auto* sp = symmetryParams(genId);
        editor::replica::SymmetrySpec spec{};
        spec.axisMask = static_cast<u8>((sp ? (sp->axisX ? 1u : 0u) : 1u) |
                                        (sp && sp->axisY ? 2u : 0u) |
                                        (sp && sp->axisZ ? 4u : 0u));
        spec.primaryAxis  = sp ? sp->axis : 0u;
        spec.keepOriginal = (!sp || sp->keepOriginal) ? 1u : 0u;
        spec.offsetMm     = sp ? sp->offset * 1000.0 : 0.0;

        Mat4d symLocals[8];
        const u32 symCount = editor::replica::buildSymmetryMirrors(spec, symLocals);
        for (u32 si = 0u; si < symCount; ++si) {
            symLocals[si].m[12] *= 0.001;
            symLocals[si].m[13] *= 0.001;
            symLocals[si].m[14] *= 0.001;
        }

        Mat4d invGenW = Mat4d::identity();
        if (!Mat4d::tryInverseAffine(genWorld, invGenW)) {
            path.fail("Symmetry transform is singular");
            return;
        }
        Mat4d mirrorWorlds[8];
        for (u32 si = 0u; si < symCount; ++si) {
            mirrorWorlds[si] = (spec.keepOriginal && si == 0u)
                ? Mat4d::identity()
                : Mat4d::mulAffine(genWorld, Mat4d::mulAffine(symLocals[si], invGenW));
        }

        // Collect child leaves once in symmetry-local space, then emit source-outer, mirror-inner
        // matching PWA syncReplicas ([A_0..A_k, B_0..B_k]) for contiguous GPU batching & diagnostics parity.
        const size_t beforeSym = outOccurrences.size();
        const auto kids = childSlotsOf(gSlot);
        std::vector<EvaluatedOccurrence> symLeaves;
        for (u32 child : kids) {
            collectSubtreeMeshes(entityIds_[child], Mat4d::identity(), genId, ownerFlags, symLeaves, &path,
                                 true, true, true, genId, nullptr);
            if (!path.ok) return;
        }
        outOccurrences.reserve(outOccurrences.size() + symLeaves.size() * symCount);
        for (const auto& leaf : symLeaves) {
            for (u32 si = 0u; si < symCount; ++si) {
                EvaluatedOccurrence occ = leaf;
                occ.world = Mat4d::mulAffine(symLocals[si], leaf.world);
                occ.sourceToOccurrence = Mat4d::mulAffine(mirrorWorlds[si], leaf.sourceToOccurrence);
                outOccurrences.push_back(occ);
            }
        }
        applyGeneratorMaterialPrecedence(beforeSym, outOccurrences.size(), outOccurrences);
        return;
    }

    if (k == EntityKind::Cloner) {
        const auto* cp = clonerParams(genId);
        if (!cp) return;
        const auto kids = childSlotsOf(gSlot);
        const auto fits = [&](u64 count, size_t bytes) {
            if (count > UINT32_MAX || count > SIZE_MAX / bytes) return false;
            return count * bytes <= ExpansionBudget::available();
        };

        std::vector<Mat4d> cloneLocals;
        u32 cloneCount = 0;
        bool surfaceLocals = false;
        bool singleMeshSurface = false;
        bool multiMeshSurface = false;
        bool splinePathMode = false;
        ClonerPathPlan pathPlan;
        const CanonicalMesh* surfMesh = nullptr;
        std::vector<f64> surfCumAreas;
        f64 surfTotalArea = 0.0;
        Mat4d surfTargetWorld{}, surfInvTargetWorld{}, surfInvClonerWorld{};

        struct MultiSurfRef {
            const CanonicalMesh* mesh = nullptr;
            Mat4d world{};
            Mat4d invWorld{};
            std::vector<f64> cumAreas;
            f64 totalNorm = 0.0;
            f64 largestCof = 0.0;
            f64 cumWorldArea = 0.0;
        };
        std::vector<MultiSurfRef> multiRefs;
        f64 multiTotalArea = 0.0;

        if (cp->mode == ClonerMode::Grid || cp->mode == ClonerMode::Linear || cp->mode == ClonerMode::Radial) {
            editor::replica::ClonerSpec cSpec{};
            cSpec.mode          = cp->mode;
            cSpec.countX        = cp->countX;
            cSpec.countY        = cp->countY;
            cSpec.countZ        = cp->countZ;
            cSpec.count         = cp->effectiveRadialOrObjectCount();
            cSpec.spacingMm[0]  = cp->spacing.x * 1000.0;
            cSpec.spacingMm[1]  = cp->spacing.y * 1000.0;
            cSpec.spacingMm[2]  = cp->spacing.z * 1000.0;
            cSpec.radiusMm      = cp->radius * 1000.0;
            cSpec.startAngleDeg = cp->startAngleDeg;
            cSpec.endAngleDeg   = cp->endAngleDeg;
            u32 capErr = 0u;
            const auto capSt = editor::replica::checkClonerCapacity(cSpec, cloneCount, capErr);
            if (capSt != editor::replica::EvalStatus::Ok) {
                path.fail(editor::replica::evalErrorMessage(capSt, capErr), capSt == editor::replica::EvalStatus::CapacityOverflow);
                return;
            }
        } else if (cp->mode == ClonerMode::Surface) {
            // Never fall through to Radial when targetGuid is empty or invalid.
            const EntityId targetId = cp->targetGuid.isValid() ? findByGuid(cp->targetGuid) : EntityId::invalid();
            if (!targetId.isValid() || targetId == genId || isAncestorOf(genId, targetId)) {
                path.fail("Object Cloner requires an independent source");
                return;
            }
            for (auto* node = &path; node; node = node->parent) {
                if (node->id == targetId && node != &path) {
                    path.fail("Instance dependency cycle");
                    return;
                }
            }
            surfaceLocals = true;
            Mat4d invGenW = Mat4d::identity();
            if (!Mat4d::tryInverseAffine(genWorld, invGenW)) {
                path.fail("Cloner transform is singular");
                return;
            }
            const u32 tSlot = handles_.toDense(targetId);
            const EntityKind tKind = kinds_[tSlot];
            const auto surfMeshes = activeSurfaceClonerMeshes();

            if (tKind == EntityKind::Spline || tKind == EntityKind::ParamSpline) {
                const SplineNodeData* tsd = splineData(targetId);
                if (!tsd || tsd->cage.vertices.empty()) {
                    path.fail("Object Cloner requires a spline or surface");
                    return;
                }
                std::vector<spline_edit::SampledPolyline> pls;
                if (!spline_sampling::sampleSplineCagePaths(tsd->cage, 1000.0, pls)) {
                    path.fail("Object Cloner failed to sample spline path");
                    return;
                }
                Mat4d toGen = objectRelativeFrame(targetId, genId);
                for (int j = 12; j < 15; ++j) toGen.m[j] *= 1000.0;
                const char* err = nullptr;
                if (!pathPlan.reset(cp->splineStep * 1000.0, cp->splineOffset * 1000.0, cp->splineAlignTangent, 0.001, &err)) {
                    path.fail(err ? err : "Cloner spline Step must be finite and positive and Offset finite", true);
                    return;
                }
                std::vector<f64> flat;
                for (const auto& pl : pls) {
                    if (pl.points.size() < 2u) continue;
                    flat.resize(pl.points.size() * 3u);
                    for (size_t pi = 0; pi < pl.points.size(); ++pi) {
                        flat[pi * 3u + 0u] = pl.points[pi].x;
                        flat[pi * 3u + 1u] = pl.points[pi].y;
                        flat[pi * 3u + 2u] = pl.points[pi].z;
                    }
                    if (!pathPlan.addPolyline(flat.data(), static_cast<u32>(pl.points.size()), toGen, pl.closed, &err)) {
                        path.fail(err ? err : "Cloner spline placement path is invalid", true);
                        return;
                    }
                }
                if (pathPlan.totalPlacements() > UINT32_MAX) {
                    path.fail("Cloner placements exceed the 32-bit placement range", true);
                    return;
                }
                splinePathMode = true;
                surfaceLocals = false;
                cloneCount = static_cast<u32>(pathPlan.totalPlacements());
            } else if (!surfMeshes.empty()) {
                struct TargetMeshRef { u32 meshIdx; Mat4d world; Mat4d toGen; };
                std::vector<TargetMeshRef> targetRefs;
                if (meshIndices_[tSlot] < surfMeshes.size() && surfMeshes[meshIndices_[tSlot]].indices.size() >= 3) {
                    targetRefs.push_back({meshIndices_[tSlot], worldTransforms_[tSlot].metres(), objectRelativeFrame(targetId, genId)});
                } else {
                    std::vector<EvaluatedOccurrence> tgtOccs;
                    collectSubtreeMeshes(targetId, Mat4d::identity(), targetId, flags_[tSlot], tgtOccs, &path, false, true, true, targetId);
                    if (!path.ok) return;
                    const Mat4d targetToGen = objectRelativeFrame(targetId, genId);
                    const Mat4d targetWorld = worldTransforms_[tSlot].metres();
                    for (const auto& o : tgtOccs) {
                        if (o.meshIndex < surfMeshes.size() && surfMeshes[o.meshIndex].indices.size() >= 3) {
                            targetRefs.push_back({
                                o.meshIndex,
                                Mat4d::mulAffine(targetWorld, o.world),
                                Mat4d::mulAffine(targetToGen, o.world)
                            });
                        }
                    }
                }
                if (targetRefs.empty()) {
                    path.fail("Object Cloner requires a spline or surface");
                    return;
                }
                if (kids.empty()) return;
                const u32 maxClones = std::max(cp->effectiveRadialOrObjectCount(), 1u);
                const bool isSingleSurface = (targetRefs.size() == 1u && cp->surfaceDistribution == 0u);
                if (cp->surfaceDistribution == 3u &&
                    !fits(maxClones, sizeof(Mat4d) + sizeof(EvaluatedOccurrence) + sizeof(Vec3d))) {
                    path.fail("Cloner placements exceed available memory or 32-bit viewport IDs", true);
                    return;
                }
                if (cp->surfaceDistribution == 1u) {
                    // Vertex mode: exact 64-bit integer quantized keys (no 21-bit periodic wrap at 209.7 m)
                    struct Quant3Key {
                        i64 x, y, z;
                        bool operator==(const Quant3Key&) const = default;
                    };
                    struct Quant3KeyHash {
                        size_t operator()(const Quant3Key& k) const noexcept {
                            auto mix = [](u64 v) -> u64 {
                                v = (v ^ (v >> 30)) * 0xbf58476d1ce4e5b9ULL;
                                v = (v ^ (v >> 27)) * 0x94d049bb133111ebULL;
                                return v ^ (v >> 31);
                            };
                            const u64 h = mix(static_cast<u64>(k.x)) ^
                                          mix(static_cast<u64>(k.y) + 0x9e3779b97f4a7c15ULL) ^
                                          mix(static_cast<u64>(k.z) + 0x517cc1b727220a95ULL);
                            return static_cast<size_t>(h);
                        }
                    };
                    std::unordered_set<Quant3Key, Quant3KeyHash> seenV;
                    for (const auto& tr : targetRefs) {
                        const CanonicalMesh& tm = surfMeshes[tr.meshIdx];
                        Mat4d invTargetW = Mat4d::identity();
                        if (!Mat4d::tryInverseAffine(tr.world, invTargetW)) continue;
                        for (size_t vi = 0; vi < tm.positions.size() && cloneLocals.size() < maxClones; ++vi) {
                            const Vec3d lp{tm.positions[vi].x, tm.positions[vi].y, tm.positions[vi].z};
                            const Vec3d p = tr.toGen.transformPoint(lp);
                            const Quant3Key vk{
                                static_cast<i64>(std::llround(p.x * 1e4)),
                                static_cast<i64>(std::llround(p.y * 1e4)),
                                static_cast<i64>(std::llround(p.z * 1e4))
                            };
                            if (!seenV.insert(vk).second) continue;
                            if (!fits(cloneLocals.size() + 1u, sizeof(Mat4d) + sizeof(EvaluatedOccurrence))) {
                                path.fail("Cloner placements exceed available memory or 32-bit viewport IDs", true);
                                return;
                            }
                            Vec3d ln{0.0, 1.0, 0.0};
                            if (vi < tm.normals.size()) {
                                ln = {tm.normals[vi].x, tm.normals[vi].y, tm.normals[vi].z};
                                if (length(ln) > 1e-9) ln = normalize(ln);
                                else ln = {0.0, 1.0, 0.0};
                            }
                            cloneLocals.push_back(surfaceSampleToClonerFrame(tr.world, invTargetW, invGenW, lp, ln));
                        }
                    }
                    if (cloneLocals.empty()) {
                        path.fail("Object Cloner needs a nondegenerate surface");
                        return;
                    }
                } else if (cp->surfaceDistribution == 2u) {
                    // Edge midpoint mode: exact 64-bit integer quantized keys (no 21-bit periodic wrap at 209.7 m)
                    struct Quant3Key {
                        i64 x, y, z;
                        bool operator==(const Quant3Key&) const = default;
                    };
                    struct Quant3KeyHash {
                        size_t operator()(const Quant3Key& k) const noexcept {
                            auto mix = [](u64 v) -> u64 {
                                v = (v ^ (v >> 30)) * 0xbf58476d1ce4e5b9ULL;
                                v = (v ^ (v >> 27)) * 0x94d049bb133111ebULL;
                                return v ^ (v >> 31);
                            };
                            const u64 h = mix(static_cast<u64>(k.x)) ^
                                          mix(static_cast<u64>(k.y) + 0x9e3779b97f4a7c15ULL) ^
                                          mix(static_cast<u64>(k.z) + 0x517cc1b727220a95ULL);
                            return static_cast<size_t>(h);
                        }
                    };
                    std::unordered_set<Quant3Key, Quant3KeyHash> seenE;
                    for (const auto& tr : targetRefs) {
                        const CanonicalMesh& tm = surfMeshes[tr.meshIdx];
                        Mat4d invTargetW = Mat4d::identity();
                        if (!Mat4d::tryInverseAffine(tr.world, invTargetW)) continue;
                        const size_t tc = tm.indices.size() / 3;
                        for (size_t t = 0; t < tc && cloneLocals.size() < maxClones; ++t) {
                            const u32 idx[3] = {tm.indices[t * 3 + 0], tm.indices[t * 3 + 1], tm.indices[t * 3 + 2]};
                            const Vec3d lpts[3] = {
                                {tm.positions[idx[0]].x, tm.positions[idx[0]].y, tm.positions[idx[0]].z},
                                {tm.positions[idx[1]].x, tm.positions[idx[1]].y, tm.positions[idx[1]].z},
                                {tm.positions[idx[2]].x, tm.positions[idx[2]].y, tm.positions[idx[2]].z},
                            };
                            Vec3d lfn = cross(lpts[1] - lpts[0], lpts[2] - lpts[0]);
                            lfn = (length(lfn) > 1e-12) ? normalize(lfn) : Vec3d{0.0, 1.0, 0.0};
                            for (int e = 0; e < 3 && cloneLocals.size() < maxClones; ++e) {
                                const Vec3d lmid = (lpts[e] + lpts[(e + 1) % 3]) * 0.5;
                                const Vec3d mid = tr.toGen.transformPoint(lmid);
                                const Quant3Key ek{
                                    static_cast<i64>(std::llround(mid.x * 1e4)),
                                    static_cast<i64>(std::llround(mid.y * 1e4)),
                                    static_cast<i64>(std::llround(mid.z * 1e4))
                                };
                                if (!seenE.insert(ek).second) continue;
                                if (!fits(cloneLocals.size() + 1u, sizeof(Mat4d) + sizeof(EvaluatedOccurrence))) {
                                    path.fail("Cloner placements exceed available memory or 32-bit viewport IDs", true);
                                    return;
                                }
                                cloneLocals.push_back(surfaceSampleToClonerFrame(tr.world, invTargetW, invGenW, lmid, lfn));
                            }
                        }
                    }
                    if (cloneLocals.empty()) {
                        path.fail("Object Cloner needs a nondegenerate surface");
                        return;
                    }
                } else if (isSingleSurface) {
                    // Stream single-mesh Surface Cloner in bounded stack batches using cached cofactor CDF + LCG continuation.
                    const auto& tr = targetRefs[0];
                    const CanonicalMesh& tm = surfMeshes[tr.meshIdx];
                    const u32 vCount = static_cast<u32>(tm.positions.size());
                    const u32 tCount = static_cast<u32>(tm.indices.size() / 3u);
                    const auto cof = editor::replica::computeSurfaceCofactorMeasure(tr.world);
                    if (vCount == 0u || tCount == 0u || !cof.valid || !Mat4d::tryInverseAffine(tr.world, surfInvTargetWorld)) {
                        path.fail("Object Cloner needs a nondegenerate surface");
                        return;
                    }
                    // Exact content fingerprint over positions + indices catches in-place vertex drags
                    // and Morph deformations without thrashing on metadata edits (structureRevision_).
                    auto hashMeshGeom = [](const CanonicalMesh& m) noexcept -> u64 {
                        u64 h = 14695981039346656037ULL ^ (static_cast<u64>(m.positions.size()) * 0x9e3779b97f4a7c15ULL);
                        h ^= static_cast<u64>(m.indices.size()) * 0xbf58476d1ce4e5b9ULL;
                        const u32* pWords = reinterpret_cast<const u32*>(m.positions.data());
                        const size_t pCount = m.positions.size() * 3u;
                        for (size_t i = 0u; i < pCount; ++i) {
                            h ^= pWords[i];
                            h *= 1099511628211ULL;
                        }
                        for (u32 idx : m.indices) {
                            h ^= idx;
                            h *= 1099511628211ULL;
                        }
                        return h;
                    };
                    const u64 geomHash = hashMeshGeom(tm);
                    auto matchInv = [&](const SurfaceCdfCacheEntry& e) noexcept {
                        if (e.meshIndex != tr.meshIdx || e.vertexCount != vCount ||
                            e.indexCount != static_cast<u32>(tm.indices.size()) ||
                            e.provenanceId != tm.provenanceId || e.geomHash != geomHash) return false;
                        for (int ci = 0; ci < 6; ++ci) {
                            if (std::abs(e.invariants6[ci] - cof.invariants6[ci]) > 1e-12) return false;
                        }
                        return e.cumAreas.size() == tCount;
                    };
                    const SurfaceCdfCacheEntry* hit = nullptr;
                    for (const auto& e : surfaceCdfCache_) {
                        if (matchInv(e)) { hit = &e; break; }
                    }
                    if (hit) {
                        surfTotalArea = hit->totalArea;
                        surfCumAreas  = hit->cumAreas;
                    } else {
                        surfCumAreas.resize(tCount);
                        if (!computeSurfaceSampleAreas(&tm.positions[0].x, vCount, tm.indices.data(), tCount, cof.cols9,
                                                       surfTotalArea, surfCumAreas.data())) {
                            path.fail("Object Cloner needs a nondegenerate surface");
                            return;
                        }
                        if (surfaceCdfCache_.size() >= 64u) surfaceCdfCache_.erase(surfaceCdfCache_.begin());
                        SurfaceCdfCacheEntry entry{};
                        entry.meshIndex    = tr.meshIdx;
                        entry.vertexCount  = vCount;
                        entry.indexCount   = static_cast<u32>(tm.indices.size());
                        entry.provenanceId = tm.provenanceId;
                        entry.geomHash     = geomHash;
                        std::memcpy(entry.invariants6, cof.invariants6, sizeof(entry.invariants6));
                        entry.totalArea    = surfTotalArea;
                        entry.cumAreas     = surfCumAreas;
                        surfaceCdfCache_.push_back(std::move(entry));
                    }
                    singleMeshSurface = true;
                    surfaceLocals = false;
                    cloneCount = maxClones;
                    surfMesh = &tm;
                    surfTargetWorld = tr.world;
                    surfInvClonerWorld = invGenW;
                } else if (cp->surfaceDistribution == 0u) {
                    // Multi-mesh Area-Weighted streaming using shared cofactor measure & 3-draw LCG (no maxClones buffer!)
                    // Pre-scale all target linear 3x3s by a single global maxAbs so area ratios remain finite at 1e±160.
                    f64 globalLinMax = 0.0;
                    for (const auto& tr : targetRefs) {
                        for (int c = 0; c < 3; ++c) {
                            for (int r = 0; r < 3; ++r) {
                                const f64 v = std::abs(tr.world.m[c * 4 + r]);
                                if (std::isfinite(v) && v > globalLinMax) globalLinMax = v;
                            }
                        }
                    }
                    const f64 invGlobalLin = (globalLinMax > 0.0) ? (1.0 / globalLinMax) : 1.0;
                    auto scaledCofMax = [&](const Mat4d& world) -> f64 {
                        const Vec3d a0{world.m[0] * invGlobalLin, world.m[1] * invGlobalLin, world.m[2] * invGlobalLin};
                        const Vec3d a1{world.m[4] * invGlobalLin, world.m[5] * invGlobalLin, world.m[6] * invGlobalLin};
                        const Vec3d a2{world.m[8] * invGlobalLin, world.m[9] * invGlobalLin, world.m[10] * invGlobalLin};
                        return std::max({length(cross(a1, a2)), length(cross(a2, a0)), length(cross(a0, a1))});
                    };
                    multiRefs.reserve(targetRefs.size());
                    for (const auto& tr : targetRefs) {
                        const CanonicalMesh& tm = surfMeshes[tr.meshIdx];
                        const u32 vCount = static_cast<u32>(tm.positions.size());
                        const u32 tCount = static_cast<u32>(tm.indices.size() / 3u);
                        const auto cof = editor::replica::computeSurfaceCofactorMeasure(tr.world);
                        Mat4d invW{};
                        if (vCount == 0u || tCount == 0u || !cof.valid || !Mat4d::tryInverseAffine(tr.world, invW)) continue;
                        const f64 largest = scaledCofMax(tr.world);
                        MultiSurfRef mr{};
                        mr.mesh = &tm;
                        mr.world = tr.world;
                        mr.invWorld = invW;
                        mr.largestCof = largest;
                        mr.cumAreas.resize(tCount);
                        if (!computeSurfaceSampleAreas(&tm.positions[0].x, vCount, tm.indices.data(), tCount, cof.cols9,
                                                       mr.totalNorm, mr.cumAreas.data())) {
                            continue;
                        }
                        const f64 wArea = mr.totalNorm * largest;
                        if (!(wArea > 0.0) || !std::isfinite(wArea)) continue;
                        multiTotalArea += wArea;
                        mr.cumWorldArea = multiTotalArea;
                        multiRefs.push_back(std::move(mr));
                    }
                    if (!(multiTotalArea > 0.0) || multiRefs.empty()) {
                        path.fail("Object Cloner needs a nondegenerate surface");
                        return;
                    }
                    multiMeshSurface = true;
                    surfaceLocals = false;
                    cloneCount = maxClones;
                    surfInvClonerWorld = invGenW;
                } else {
                    // Poisson Blue-Noise Disk sampling using the same 3-draw LCG & rigid surface frame
                    struct MultiTriRec { u32 refIdx; u32 triIdx; f64 cdf; };
                    std::vector<MultiTriRec> tris;
                    std::vector<Mat4d> invTargetWorlds(targetRefs.size());
                    f64 totalArea = 0.0;
                    for (size_t ri = 0; ri < targetRefs.size(); ++ri) {
                        const auto& tr = targetRefs[ri];
                        if (!Mat4d::tryInverseAffine(tr.world, invTargetWorlds[ri])) continue;
                        const CanonicalMesh& tm = surfMeshes[tr.meshIdx];
                        const u32 tc = static_cast<u32>(tm.indices.size() / 3u);
                        tris.reserve(tris.size() + tc);
                        for (u32 t = 0; t < tc; ++t) {
                            const Vec3d a = tr.world.transformPoint({tm.positions[tm.indices[t * 3 + 0]].x, tm.positions[tm.indices[t * 3 + 0]].y, tm.positions[tm.indices[t * 3 + 0]].z});
                            const Vec3d b = tr.world.transformPoint({tm.positions[tm.indices[t * 3 + 1]].x, tm.positions[tm.indices[t * 3 + 1]].y, tm.positions[tm.indices[t * 3 + 1]].z});
                            const Vec3d c = tr.world.transformPoint({tm.positions[tm.indices[t * 3 + 2]].x, tm.positions[tm.indices[t * 3 + 2]].y, tm.positions[tm.indices[t * 3 + 2]].z});
                            const f64 area = length(cross(b - a, c - a));
                            if (!(area > 0.0) || !std::isfinite(area)) continue;
                            totalArea += area;
                            tris.push_back({static_cast<u32>(ri), t, totalArea});
                        }
                    }
                    if (!(totalArea > 0.0) || tris.empty()) {
                        path.fail("Object Cloner needs a nondegenerate surface");
                        return;
                    }
                    const f64 minDist = cp->poissonRadius > 1e-5
                                            ? cp->poissonRadius
                                            : std::sqrt((0.5 * totalArea) / std::max<f64>(2.0 * maxClones, 1.0));
                    const f64 minDistSq = minDist * minDist;
                    const f64 invCell = 1.0 / std::max(minDist, 1e-12);
                    const u64 maxTrials = u64(maxClones) * 12u;
                    struct Quant3Key {
                        i64 x, y, z;
                        bool operator==(const Quant3Key&) const = default;
                    };
                    struct Quant3KeyHash {
                        size_t operator()(const Quant3Key& k) const noexcept {
                            auto mix = [](u64 v) -> u64 {
                                v = (v ^ (v >> 30)) * 0xbf58476d1ce4e5b9ULL;
                                v = (v ^ (v >> 27)) * 0x94d049bb133111ebULL;
                                return v ^ (v >> 31);
                            };
                            const u64 h = mix(static_cast<u64>(k.x)) ^
                                          mix(static_cast<u64>(k.y) + 0x9e3779b97f4a7c15ULL) ^
                                          mix(static_cast<u64>(k.z) + 0x517cc1b727220a95ULL);
                            return static_cast<size_t>(h);
                        }
                    };
                    std::vector<Vec3d> acceptedPts;
                    acceptedPts.reserve(maxClones);
                    std::vector<u32> gridNext;
                    gridNext.reserve(maxClones);
                    std::unordered_map<Quant3Key, u32, Quant3KeyHash> gridHead;
                    gridHead.reserve(static_cast<size_t>(maxClones) * 2u + 16u);
                    cloneLocals.reserve(maxClones);
                    u32 lcgSeed = cp->seed;
                    auto nextRand01 = [&]() -> f64 {
                        lcgSeed = lcgSeed * 1664525u + 1013904223u;
                        return static_cast<f64>(lcgSeed) / 4294967296.0;
                    };
                    for (u64 trial = 0; trial < maxTrials && cloneLocals.size() < maxClones; ++trial) {
                        const f64 rArea = nextRand01() * totalArea;
                        size_t lo = 0u, hi = tris.size() - 1u;
                        while (lo < hi) {
                            const size_t mid = lo + (hi - lo) / 2u;
                            if (tris[mid].cdf <= rArea) lo = mid + 1u;
                            else hi = mid;
                        }
                        const f64 u = std::sqrt(nextRand01());
                        const f64 v = nextRand01();
                        const f64 w0 = 1.0 - u, w1 = u * (1.0 - v), w2 = u * v;
                        const auto& rec = tris[lo];
                        const auto& tr = targetRefs[rec.refIdx];
                        const CanonicalMesh& tm = surfMeshes[tr.meshIdx];
                        const u32 ia = tm.indices[rec.triIdx * 3u], ib = tm.indices[rec.triIdx * 3u + 1u], ic = tm.indices[rec.triIdx * 3u + 2u];
                        const Vec3d la{tm.positions[ia].x, tm.positions[ia].y, tm.positions[ia].z};
                        const Vec3d lb{tm.positions[ib].x, tm.positions[ib].y, tm.positions[ib].z};
                        const Vec3d lc{tm.positions[ic].x, tm.positions[ic].y, tm.positions[ic].z};
                        const Vec3d lp = la * w0 + lb * w1 + lc * w2;
                        const Vec3d gp = tr.toGen.transformPoint(lp);
                        const i64 qx = static_cast<i64>(std::floor(gp.x * invCell));
                        const i64 qy = static_cast<i64>(std::floor(gp.y * invCell));
                        const i64 qz = static_cast<i64>(std::floor(gp.z * invCell));
                        bool tooClose = false;
                        for (i64 dz = -1; dz <= 1 && !tooClose; ++dz) {
                            for (i64 dy = -1; dy <= 1 && !tooClose; ++dy) {
                                for (i64 dx = -1; dx <= 1; ++dx) {
                                    auto it = gridHead.find({qx + dx, qy + dy, qz + dz});
                                    if (it == gridHead.end()) continue;
                                    for (u32 idx = it->second; idx != kInvalidU32; idx = gridNext[idx]) {
                                        const Vec3d dd = gp - acceptedPts[idx];
                                        if (dot(dd, dd) < minDistSq) { tooClose = true; break; }
                                    }
                                    if (tooClose) break;
                                }
                            }
                        }
                        if (tooClose) continue;
                        const u32 newIdx = static_cast<u32>(acceptedPts.size());
                        acceptedPts.push_back(gp);
                        auto [it, inserted] = gridHead.emplace(Quant3Key{qx, qy, qz}, newIdx);
                        if (inserted) {
                            gridNext.push_back(kInvalidU32);
                        } else {
                            gridNext.push_back(it->second);
                            it->second = newIdx;
                        }
                        Vec3d ln = cross(lb - la, lc - la);
                        ln = (length(ln) > 1e-12) ? normalize(ln) : Vec3d{0.0, 1.0, 0.0};
                        cloneLocals.push_back(surfaceSampleToClonerFrame(tr.world, invTargetWorlds[rec.refIdx], invGenW, lp, ln));
                    }
                }
            } else if (const auto* hs = hostSurfaceSamples(guids_[toDense(genId)]); hs && !hs->locals.empty()) {
                if (kids.empty()) return;
                cloneLocals = hs->locals;
            } else {
                path.fail("Object Cloner requires a spline or surface");
                return;
            }
        } else { // Radial (already validated by checkClonerCapacity above)
        }
        if (surfaceLocals) cloneCount = static_cast<u32>(cloneLocals.size());
        if (kids.empty() || !cloneCount || !path.ok) return;

        // Resolve every enabled family once so all child errors/cycles are caught and stride matches PWA.
        // The PWA batches all placements of a leaf before advancing to the next.
        struct Family { size_t begin, end; };
        std::vector<Family> families;
        std::vector<EvaluatedOccurrence> leaves;
        for (const u32 slot : kids) {
            if (!(flags_[slot] & kEntityEnabled)) continue;
            const size_t begin = leaves.size();
            const Mat4d cancel = clonerFamilyPivotCanceledFrame(worldTransforms_[slot].metres(), localPivots_[slot].metres());
            collectSubtreeMeshes(entityIds_[slot], cancel, genId, ownerFlags,
                                 leaves, &path, false, true, true, entityIds_[slot]);
            if (!path.ok) return;
            if (leaves.size() != begin) families.push_back({begin, leaves.size()});
        }
        if (families.empty()) return;
        applyGeneratorMaterialPrecedence(0u, leaves.size(), leaves);
        const auto stride = static_cast<u32>(families.size());
        const u32 activeFamilies = std::min<u32>(stride, cloneCount);
        u64 total = outOccurrences.size();
        u64 totalCurves = 0u;
        u64 totalFaces = 0u;
        const auto allMeshes = activeSurfaceClonerMeshes();
        for (u32 i = 0; i < activeFamilies; ++i) {
            const u32 n = 1 + (cloneCount - 1 - i) / stride;
            const auto& family = families[i];
            const u64 addMeshes = static_cast<u64>(family.end - family.begin) * u64(n);
            u64 addFaces = 0u;
            if (!allMeshes.empty()) {
                for (size_t j = family.begin; j < family.end; ++j) {
                    const u32 mi = leaves[j].meshIndex;
                    const u64 tc = (mi < allMeshes.size()) ? u64(allMeshes[mi].indices.size() / 3u) : 0u;
                    if (tc > 0u && u64(n) > editor::replica::kMaxFaceId / tc) {
                        path.fail(editor::replica::evalErrorMessage(editor::replica::EvalStatus::CapacityOverflow, 6u), true);
                        return;
                    }
                    addFaces += tc * u64(n);
                }
            } else if (!hostMeshMeta_.empty()) {
                for (size_t j = family.begin; j < family.end; ++j) {
                    HostMeshMeta meta{};
                    const u64 tc = resolveMeshMeta(leaves[j].meshIndex, meta) ? u64(meta.triCount) : 0u;
                    if (tc > 0u && u64(n) > editor::replica::kMaxFaceId / tc) {
                        path.fail(editor::replica::evalErrorMessage(editor::replica::EvalStatus::CapacityOverflow, 6u), true);
                        return;
                    }
                    addFaces += tc * u64(n);
                }
            }
            u32 layErr = 0u;
            if (!editor::replica::checkReplicaLayout(total, totalCurves, totalFaces,
                                                     addMeshes, 0u, addFaces, 0u,
                                                     total, totalCurves, totalFaces, layErr)) {
                path.fail(editor::replica::evalErrorMessage(editor::replica::EvalStatus::CapacityOverflow, layErr), true);
                return;
            }
        }
        if (total > outOccurrences.capacity()) {
            if (total > outOccurrences.max_size() || !fits(total, sizeof(EvaluatedOccurrence) + sizeof(GpuInstanceData))) {
                path.fail("Cloner placements exceed available memory or 32-bit viewport IDs", true);
                return;
            }
            outOccurrences.reserve(static_cast<size_t>(total));
        }
        for (u32 first = 0; first < activeFamilies; ++first) {
            const auto& family = families[first];
            for (size_t j = family.begin; j < family.end; ++j) {
                auto occ = leaves[j];
                ClonerPlacements placements(*cp, cloneCount, first, stride);
                if (singleMeshSurface) {
                    constexpr u32 kSurfaceBatch = 256u;
                    f64 batchSamples[kSurfaceBatch * 6u];
                    u32 surfSeed = lcg32Advance(cp->seed, 3ull * static_cast<u64>(first));
                    const u32 vCount = static_cast<u32>(surfMesh->positions.size());
                    const u32 tCount = static_cast<u32>(surfCumAreas.size());
                    for (u64 i = first; i < cloneCount; ) {
                        const u32 batchCount = static_cast<u32>(std::min<u64>(kSurfaceBatch, 1ull + (cloneCount - 1ull - i) / stride));
                        if (!sampleSurfacePointsLcgContinue(&surfMesh->positions[0].x, vCount, surfMesh->indices.data(),
                                                            surfCumAreas.data(), tCount, surfTotalArea,
                                                            stride, batchCount, surfSeed, batchSamples)) {
                            path.fail("Object Cloner needs a nondegenerate surface");
                            return;
                        }
                        for (u32 bi = 0; bi < batchCount; ++bi) {
                            const size_t o = static_cast<size_t>(bi) * 6u;
                            const Mat4d sampleFrame = surfaceSampleToClonerFrame(
                                surfTargetWorld, surfInvTargetWorld, surfInvClonerWorld,
                                {batchSamples[o + 0], batchSamples[o + 1], batchSamples[o + 2]},
                                {batchSamples[o + 3], batchSamples[o + 4], batchSamples[o + 5]});
                            const auto local = placements.next(&sampleFrame);
                            occ.world = Mat4d::mulAffine(local, leaves[j].world);
                            outOccurrences.push_back(occ);
                        }
                        i += static_cast<u64>(batchCount) * stride;
                    }
                } else if (multiMeshSurface) {
                    u32 surfSeed = lcg32Advance(cp->seed, 3ull * static_cast<u64>(first));
                    const auto [skipMul, skipAdd] = lcg32Jump(3ull * static_cast<u64>(stride - 1u));
                    auto nextRand01 = [&]() -> f64 {
                        surfSeed = surfSeed * 1664525u + 1013904223u;
                        return static_cast<f64>(surfSeed) / 4294967296.0;
                    };
                    for (u64 i = first; i < cloneCount; i += stride) {
                        const f64 rArea = nextRand01() * multiTotalArea;
                        size_t rLo = 0u, rHi = multiRefs.size() - 1u;
                        while (rLo < rHi) {
                            const size_t mid = rLo + (rHi - rLo) / 2u;
                            if (multiRefs[mid].cumWorldArea <= rArea) rLo = mid + 1u;
                            else rHi = mid;
                        }
                        const auto& mr = multiRefs[rLo];
                        const f64 prevArea = rLo > 0u ? multiRefs[rLo - 1u].cumWorldArea : 0.0;
                        const f64 localR = std::max(0.0, (rArea - prevArea) / mr.largestCof);
                        const size_t tCount = mr.cumAreas.size();
                        size_t tLo = 0u, tHi = tCount - 1u;
                        while (tLo < tHi) {
                            const size_t mid = tLo + (tHi - tLo) / 2u;
                            if (mr.cumAreas[mid] <= localR) tLo = mid + 1u;
                            else tHi = mid;
                        }
                        const f64 u = std::sqrt(nextRand01());
                        const f64 v = nextRand01();
                        const f64 w0 = 1.0 - u, w1 = u * (1.0 - v), w2 = u * v;
                        const CanonicalMesh& tm = *mr.mesh;
                        const u32 ia = tm.indices[tLo * 3u], ib = tm.indices[tLo * 3u + 1u], ic = tm.indices[tLo * 3u + 2u];
                        const Vec3d la{tm.positions[ia].x, tm.positions[ia].y, tm.positions[ia].z};
                        const Vec3d lb{tm.positions[ib].x, tm.positions[ib].y, tm.positions[ib].z};
                        const Vec3d lc{tm.positions[ic].x, tm.positions[ic].y, tm.positions[ic].z};
                        const Vec3d lp = la * w0 + lb * w1 + lc * w2;
                        Vec3d ln = cross(lb - la, lc - la);
                        ln = (length(ln) > 1e-12) ? normalize(ln) : Vec3d{0.0, 1.0, 0.0};
                        const Mat4d sampleFrame = surfaceSampleToClonerFrame(mr.world, mr.invWorld, surfInvClonerWorld, lp, ln);
                        const auto local = placements.next(&sampleFrame);
                        occ.world = Mat4d::mulAffine(local, leaves[j].world);
                        outOccurrences.push_back(occ);
                        surfSeed = skipMul * surfSeed + skipAdd;
                    }
                } else if (splinePathMode) {
                    for (u64 i = first; i < cloneCount; i += stride) {
                        const Mat4d sampleFrame = pathPlan.sampleFrame(i);
                        const auto local = placements.next(&sampleFrame);
                        occ.world = Mat4d::mulAffine(local, leaves[j].world);
                        outOccurrences.push_back(occ);
                    }
                } else {
                    for (u64 i = first; i < cloneCount; i += stride) {
                        const auto local = placements.next(surfaceLocals ? &cloneLocals[i] : nullptr);
                        occ.world = Mat4d::mulAffine(local, leaves[j].world);
                        outOccurrences.push_back(occ);
                    }
                }
            }
        }
    }
}

bool SceneStore::validateGeneratorDiagnostic(EntityId genId, std::string* outError) const {
    if (!isAlive(genId)) return true;
    const u32 gSlot = handles_.toDense(genId);
    if ((flags_[gSlot] & (kEntityVisible | kEntityEnabled)) != (kEntityVisible | kEntityEnabled)) {
        lastGeneratorErrors_.erase(genId.raw);
        if (outError) outError->clear();
        return true;
    }
    if (kinds_[gSlot] != EntityKind::Cloner) {
        if (const auto* e = generatorError(genId)) {
            if (outError) *outError = *e;
            return false;
        }
        return true;
    }
    const auto* cp = clonerParams(genId);
    if (!cp) return true;
    auto fail = [&](const std::string& msg) {
        lastGeneratorErrors_[genId.raw] = msg;
        if (outError) *outError = msg;
        return false;
    };
    auto fits = [&](u64 count, size_t bytes) {
        if (count > UINT32_MAX || count > SIZE_MAX / bytes) return false;
        return count * bytes <= ExpansionBudget::available();
    };
    if (cp->mode == ClonerMode::Grid) {
        const u64 xy = u64(std::max(cp->countX, 1u)) * std::max(cp->countY, 1u);
        const u32 z = std::max(cp->countZ, 1u);
        if (xy > UINT32_MAX / z || !fits(xy * z, sizeof(EvaluatedOccurrence) + sizeof(GpuInstanceData))) {
            return fail("Cloner placements exceed available memory or 32-bit viewport IDs");
        }
    } else if (cp->mode == ClonerMode::Linear) {
        if (!fits(std::max(cp->countX, 1u), sizeof(EvaluatedOccurrence) + sizeof(GpuInstanceData))) {
            return fail("Cloner placements exceed available memory or 32-bit viewport IDs");
        }
    } else if (cp->mode == ClonerMode::Radial) {
        if (!fits(std::max(cp->effectiveRadialOrObjectCount(), 1u), sizeof(EvaluatedOccurrence) + sizeof(GpuInstanceData))) {
            return fail("Cloner placements exceed available memory or 32-bit viewport IDs");
        }
    } else if (cp->mode == ClonerMode::Surface) {
        const EntityId targetId = cp->targetGuid.isValid() ? findByGuid(cp->targetGuid) : EntityId::invalid();
        if (!targetId.isValid() || targetId == genId || isAncestorOf(genId, targetId)) {
            return fail("Object Cloner requires an independent source");
        }
        const u32 tSlot = handles_.toDense(targetId);
        const EntityKind tKind = kinds_[tSlot];
        if (tKind == EntityKind::Spline || tKind == EntityKind::ParamSpline) {
            if (!(cp->splineStep > 0.0) || !std::isfinite(cp->splineStep) || !std::isfinite(cp->splineOffset)) {
                return fail("Cloner spline Step must be finite and positive and Offset finite");
            }
        } else {
            const auto surfMeshes = activeSurfaceClonerMeshes();
            bool hasMesh = (meshIndices_[tSlot] < surfMeshes.size() && surfMeshes[meshIndices_[tSlot]].indices.size() >= 3);
            if (!hasMesh && !surfMeshes.empty()) {
                bool ok = true;
                bool rec = false;
                std::string err;
                GeneratorPath gp{targetId, nullptr, ok, &err, &rec};
                std::vector<EvaluatedOccurrence> tgtOccs;
                collectSubtreeMeshes(targetId, Mat4d::identity(), targetId, flags_[tSlot], tgtOccs, &gp, false, true);
                if (!ok) return fail(err.empty() ? "Object Cloner requires an independent source" : err);
                for (const auto& o : tgtOccs) {
                    if (o.meshIndex < surfMeshes.size() && surfMeshes[o.meshIndex].indices.size() >= 3) { hasMesh = true; break; }
                }
            }
            if (!hasMesh) return fail("Object Cloner requires a spline or surface");
            if (cp->surfaceDistribution == 0u || cp->surfaceDistribution == 3u) {
                const u32 maxClones = std::max(cp->effectiveRadialOrObjectCount(), 1u);
                const size_t bytesPer = (cp->surfaceDistribution == 3u)
                                            ? (sizeof(Mat4d) + sizeof(EvaluatedOccurrence) + sizeof(Vec3d))
                                            : (sizeof(EvaluatedOccurrence) + sizeof(GpuInstanceData));
                if (!fits(maxClones, bytesPer)) {
                    return fail("Cloner placements exceed available memory or 32-bit viewport IDs");
                }
            }
        }
    }
    if (const auto* prev = generatorError(genId)) {
        if (outError) *outError = *prev;
        return false;
    }
    return true;
}

std::vector<editor::VisibilityRow> SceneStore::displayRows() const {
    using V = editor::VisibilityRow;
    std::vector<V> rows(count());
    for (u32 i = 0; i < count(); ++i) {
        rows[i] = {parentSlots_[i], localVisibility(i)};
        if ((rows[i].flags & (V::Visible | V::Enabled)) != (V::Visible | V::Enabled)) continue;
        const auto k = kinds_[i];
        if (k == EntityKind::Symmetry || k == EntityKind::Cloner) rows[i].flags |= V::Generate;
        if (k != EntityKind::Boolean && k != EntityKind::Unite) continue;
        const bool emptyUnite = k == EntityKind::Unite && !entityError(entityIds_[i]) &&
            lastCsgEvalCache_.contains(entityIds_[i].raw) && lastCsgEvalCache_.at(entityIds_[i].raw).kind == 2u;
        const bool emptyBool = k == EntityKind::Boolean && !entityError(entityIds_[i]) &&
            booleanEvalReport(entityIds_[i]) != nullptr &&
            booleanEvalReport(entityIds_[i])->evaluated &&
            booleanEvalReport(entityIds_[i])->empty;
        if (meshIndices_[i] != kInvalidU32 || emptyUnite || emptyBool) rows[i].flags |= V::Consume;
    }
    if (!editor::solo::projectSoloVisibility(solo_, guids_, rows)) rows.clear();
    return rows;
}

bool SceneStore::collectEvaluatedOccurrences(std::vector<EvaluatedOccurrence>& outOccurrences,
                                             bool includeSuppressedSelectedSources) const {
    outOccurrences.clear();
    const u32 n = count();
    if (n == 0) return true;
    bool complete = true;

    using V = editor::VisibilityRow;
    auto visibility = displayRows();
    if (visibility.empty()) return false;

    std::vector<EvaluatedOccurrence> genOccs;
    for (u32 i = 0; i < n; ++i) {
        if (!V::shown(visibility[i].flags)) continue;
        const EntityKind k = kinds_[i];
        if ((k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner) &&
            !(visibility[i].flags & (V::Consumed | V::Nested))) {
            genOccs.clear();
            std::string err;
            bool rec = false;
            if (!collectGeneratorOccurrencesFor(entityIds_[i], genOccs, false, &err, &rec)) {
                complete = false;
                continue;
            }
            if ((k == EntityKind::Symmetry || k == EntityKind::Cloner) && !genOccs.empty()) {
                for (EntityId c : childrenOf(entityIds_[i])) {
                    visitSubtree(c, [&](EntityId, u32 slot) { visibility[slot].flags |= V::Consumed; return true; });
                }
            }
            outOccurrences.insert(outOccurrences.end(), genOccs.begin(), genOccs.end());
        }
    }

    for (u32 i = 0; i < n; ++i) {
        if (!V::shown(visibility[i].flags)) continue;
        const EntityKind k = kinds_[i];
        const bool isSolidGen =
            (k == EntityKind::ParamSolid || k == EntityKind::Plant || k == EntityKind::SplinePatch ||
             k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
             k == EntityKind::Boolean || k == EntityKind::Unite || k == EntityKind::Spline);
        if ((k == EntityKind::Mesh || k == EntityKind::StockAsset || (isSolidGen && (flags_[i] & kEntityEnabled) != 0)) &&
            meshIndices_[i] != kInvalidU32) {
            if ((visibility[i].flags & V::Consumed) && !(includeSuppressedSelectedSources && (flags_[i] & kEntitySelected))) {
                continue;
            }
            EvaluatedOccurrence occ{};
            occ.ownerId     = entityIds_[i];
            occ.sourceId    = entityIds_[i];
            occ.world       = placedEntityWorld(entityIds_[i], worldTransforms_[i].metres());
            occ.meshIndex   = meshIndices_[i];
            occ.materialId  = effectiveMaterialId(entityIds_[i]);
            occ.localSphere = localSpheres_[i];
            occ.colorRgba8  = colorRgba8_[i];
            occ.roughness8  = roughness8_[i];
            occ.metallic8   = metallic8_[i];
            occ.matType     = matTypes_[i];
            occ.flags       = flags_[i];
            outOccurrences.push_back(occ);
        }
    }
    return complete;
}

u32 SceneStore::collectGpuLights(std::vector<GpuSceneLight>& outLights) const {
    outLights.clear();
    u32 occupied = 0;
    outLights.reserve(lightParams_.size());

    for (const auto& [rawId, lp] : lightParams_) {
        const EntityId id{rawId};
        if (!isAlive(id)) continue;
        ++occupied;
        const u32 slot = handles_.toDense(id);
        // Frame contract (OP-14.01): Sunlight illumination is gated ONLY on Green Enable
        // (and ancestor enable), NEVER on viewport visibility (hiding the 3D sun helper keeps light ON!).
        if (!isSlotEnabledEffective(slot)) continue;

        const Mat4d& w = worldTransforms_[slot].metres();
        GpuSceneLight gl{};
        if (lp.kind == LightKind::Directional) {
            // Frame contract: Infinite/Directional light emits along local +X, so direction TOWARD light (L) is -localX!
            Vec3d dir = normalize(w.transformVector({-1.0, 0.0, 0.0}));
            gl.posOrDirGpuOrigin = {static_cast<f32>(dir.x), static_cast<f32>(dir.y), static_cast<f32>(dir.z), 0.0f};
        } else {
            const Vec3d p = w.translationVec() - gpuOrigin_;
            gl.posOrDirGpuOrigin = {static_cast<f32>(p.x), static_cast<f32>(p.y), static_cast<f32>(p.z), 1.0f};
        }
        const auto energy = [](f64 x) { return static_cast<f32>(std::clamp(x, 0.0, static_cast<f64>(std::numeric_limits<f32>::max()))); };
        gl.colorAndIntensity = {lp.color.x, lp.color.y, lp.color.z, energy(lp.intensity)};
        const auto profile = projectLight(lp.intensity, lp.radius);
        gl.params = {energy(lp.radius), lp.kind == LightKind::Directional ? energy(profile.sharpness) : 1.0f,
                     energy(profile.energy), energy(profile.flux)};
        outLights.push_back(gl);
    }
    return occupied;
}

// =============================================================================
// Floating Origin Rebasing & GPU Instance Packing (500k Zero-Overhead Fast Path!)
// =============================================================================

u32 SceneStore::packGpuMaterial(u8 flags, u32 material, u32 color, u8 rough, u8 metal, u8 type) const {
    // The generated Default is the same MaterialRecord used for web path
    // tracing. An imported first slot never supplies the unassigned color.
    if (material == kInvalidU32 && isDefaultMaterial(0) && isUnboundAppearance(color, rough, metal, type)) material = 0;
    if (material < materials_.size()) return u32(flags | kEntityUseMaterialId) | (material << 8);
    return u32(flags & ~kEntityUseMaterialId) | (u32(rough) << 8) | (u32(metal) << 16) | (u32(type) << 24);
}

void SceneStore::packGpuSlot(u32 slot, GpuInstanceData& dst) const {
    const Mat4d w = placedEntityWorld(entityIds_[slot], worldTransforms_[slot].metres());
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

    u8 effFlags = isSlotVisibleEffective(slot)
                      ? flags_[slot]
                      : static_cast<u8>(flags_[slot] & ~kEntityVisible);
    effFlags = static_cast<u8>(effFlags & ~kEntityEnabled); // Bit 5 is GPU-only kGpuInstanceOverrideMeshMats.
    if (!curvatureTags_.empty()) {
        if (const CurvatureTag* ct = curvatureTag(entityIds_[slot])) {
            effFlags |= (ct->mode == CurvatureMode::Gaussian) ? kEntityCurvatureGaussian : kEntityCurvatureBend;
        }
    }
    dst.flagsAndMaterial = packGpuMaterial(effFlags, effectiveMaterialId(entityIds_[slot]), dst.colorRgba8,
                                           roughness8_[slot], metallic8_[slot], matTypes_[slot]);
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

    u8 occFlags = static_cast<u8>(occ.flags & ~kEntityEnabled);
    if (occ.overrideMeshMaterialMasks) occFlags |= kGpuInstanceOverrideMeshMats;
    if (!curvatureTags_.empty()) {
        const CurvatureTag* ct = curvatureTag(occ.sourceId);
        if (!ct) ct = curvatureTag(occ.ownerId);
        if (ct) {
            occFlags |= (ct->mode == CurvatureMode::Gaussian) ? kEntityCurvatureGaussian : kEntityCurvatureBend;
        }
    }
    dst.flagsAndMaterial = packGpuMaterial(occFlags, occ.materialId, dst.colorRgba8,
                                           occ.roughness8, occ.metallic8, occ.matType);
    dst.entityRaw = occ.ownerId.raw;
}

bool SceneStore::syncGpuInstances(Vec3d cameraWorldPos,
                                  JobSystem& jobs,
                                  std::vector<GpuInstanceData>& outGpuInstances,
                                  std::vector<u32>& outDirtySlots) {
    outDirtySlots.clear();
    const u32 n = count();

    Vec3d rebaseDeltaMm{};
    if (floatingOrigin_.evaluateViewportRebase(cameraWorldPos * 1000.0, false, rebaseDeltaMm)) {
        gpuOrigin_ = floatingOrigin_.originMm * 0.001;
        fullGpuUploadPending_ = true;
    }

    // Fast path for plain 500k scenes with zero active generators (0 extra allocations, 0 overhead!)
    if (!hasActiveGenerators()) {
        if (!lastEvaluatedOccurrences_.empty()) lastEvaluatedOccurrences_.clear();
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

    // Scoped incremental fast path: when only independent plain leaf meshes moved and no
    // replica/generator owner depends on them (checked via portable computeDirtyReplicaClosure
    // over compact 16-byte DirtyNode rows), repack only those plain occurrences in place without
    // re-expanding untouched 250k Cloners or 562 Instances!
    if (!fullGpuUploadPending_ && !dirtyGpuList_.empty() && !lastEvaluatedOccurrences_.empty() &&
        outGpuInstances.size() == lastEvaluatedOccurrences_.size()) {
        bool canFastPath = true;
        std::vector<u8> dirtyMask(n, 0u);
        u32 uniqueDirtyCount = 0u;
        for (u32 ds : dirtyGpuList_) {
            if (ds >= n) { canFastPath = false; break; }
            if (dirtyMask[ds]) continue;
            dirtyMask[ds] = 1u;
            ++uniqueDirtyCount;
            const EntityKind dk = kinds_[ds];
            const bool isPlainLeaf = (dk == EntityKind::Mesh || dk == EntityKind::StockAsset ||
                                      dk == EntityKind::ParamSolid || dk == EntityKind::Plant);
            if (!isPlainLeaf || !childSlotsOf(ds).empty() || meshIndices_[ds] == kInvalidU32 ||
                !isSlotVisibleEffective(ds)) {
                canFastPath = false;
                break;
            }
            for (u32 cur = ds, guard = 0u; cur < n && guard++ < n + 1u; cur = parentSlots_[cur]) {
                const EntityKind ek = kinds_[cur];
                if (ek == EntityKind::Boolean || ek == EntityKind::Unite ||
                    ek == EntityKind::SplinePatch || ek == EntityKind::Extrude ||
                    ek == EntityKind::Lathe || ek == EntityKind::Sweep ||
                    ek == EntityKind::Instance || ek == EntityKind::Symmetry || ek == EntityKind::Cloner) {
                    canFastPath = false;
                    break;
                }
            }
            if (!canFastPath) break;
        }
        if (canFastPath && uniqueDirtyCount > 0u) {
            std::vector<editor::replica::DirtyNode> graphNodes(n);
            for (u32 i = 0u; i < n; ++i) {
                auto& gn = graphNodes[i];
                gn.parent = parentSlots_[i];
                const EntityKind ek = kinds_[i];
                gn.kind = (ek == EntityKind::Instance) ? editor::replica::NodeKind::Instance
                        : (ek == EntityKind::Symmetry) ? editor::replica::NodeKind::Symmetry
                        : (ek == EntityKind::Cloner)   ? editor::replica::NodeKind::Cloner
                        : (ek == EntityKind::Boolean)  ? editor::replica::NodeKind::Boolean
                        : (ek == EntityKind::Unite)    ? editor::replica::NodeKind::Unite
                                                       : editor::replica::NodeKind::Other;
                if (ek == EntityKind::Instance) {
                    if (const auto* ip = instanceParams(entityIds_[i]); ip && ip->sourceGuid.isValid()) {
                        const EntityId src = findByGuid(ip->sourceGuid);
                        if (src.isValid() && isAlive(src)) gn.sourceSlot = handles_.toDense(src);
                    }
                } else if (ek == EntityKind::Cloner) {
                    if (const auto* cp = clonerParams(entityIds_[i]); cp && cp->mode == ClonerMode::Surface && cp->targetGuid.isValid()) {
                        const EntityId tgt = findByGuid(cp->targetGuid);
                        if (tgt.isValid() && isAlive(tgt)) gn.sourceSlot = handles_.toDense(tgt);
                    }
                }
            }
            std::vector<u32> dirtyReplicaOwners;
            editor::replica::DirtyClosureRequest dreq{};
            dreq.changedTransformSlots = dirtyGpuList_;
            if (editor::replica::computeDirtyReplicaClosure(std::span<const editor::replica::DirtyNode>(graphNodes),
                                                            dreq, dirtyReplicaOwners) &&
                dirtyReplicaOwners.empty()) {
                // Verify every dirty plain leaf is currently present in lastEvaluatedOccurrences_ with matching meshIndex.
                std::vector<std::pair<size_t, u32>> toPatch;
                toPatch.reserve(uniqueDirtyCount);
                std::vector<u8> seenDirty(n, 0u);
                bool meshMismatch = false;
                for (size_t oi = 0u; oi < lastEvaluatedOccurrences_.size(); ++oi) {
                    const auto& occ = lastEvaluatedOccurrences_[oi];
                    if (occ.ownerId != occ.sourceId || !isAlive(occ.ownerId)) continue;
                    const u32 slot = handles_.toDense(occ.ownerId);
                    if (slot < n && dirtyMask[slot]) {
                        if (occ.meshIndex != meshIndices_[slot]) {
                            meshMismatch = true;
                            break;
                        }
                        if (!seenDirty[slot]) {
                            seenDirty[slot] = 1u;
                            toPatch.emplace_back(oi, slot);
                        }
                    }
                }
                if (!meshMismatch && toPatch.size() == uniqueDirtyCount) {
                    for (const auto& [oi, slot] : toPatch) {
                        auto& occ = lastEvaluatedOccurrences_[oi];
                        occ.world       = placedEntityWorld(occ.ownerId, worldTransforms_[slot].metres());
                        occ.materialId  = effectiveMaterialId(occ.ownerId);
                        occ.localSphere = localSpheres_[slot];
                        occ.colorRgba8  = colorRgba8_[slot];
                        occ.roughness8  = roughness8_[slot];
                        occ.metallic8   = metallic8_[slot];
                        occ.matType     = matTypes_[slot];
                        occ.flags       = flags_[slot];
                        packOccurrence(occ, outGpuInstances[oi]);
                        outDirtySlots.push_back(static_cast<u32>(oi));
                    }
                    lastLodViews_.clear();
                    for (u32 ds : dirtyGpuList_) if (ds < n) dirtyGpu_[ds] = 0u;
                    dirtyGpuList_.clear();
                    return false;
                }
            }
        }
    }

    using V = editor::VisibilityRow;
    auto visibility = displayRows();
    if (visibility.empty()) return false;

    // Per-owner evaluation: a recoverable failure retains only that owner's prior rows
    // while healthy generators and plain meshes continue updating independently.
    std::vector<EvaluatedOccurrence> nextOccs;
    std::vector<EvaluatedOccurrence> genOccs;
    bool anyRetainedFailure = false;
    for (u32 i = 0; i < n; ++i) {
        if (!V::shown(visibility[i].flags)) continue;
        const EntityKind k = kinds_[i];
        if ((k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner) &&
            !(visibility[i].flags & (V::Consumed | V::Nested))) {
            const EntityId eid = entityIds_[i];
            genOccs.clear();
            std::string err;
            bool recoverable = false;
            const bool ok = collectGeneratorOccurrencesFor(eid, genOccs, false, &err, &recoverable);
            if (ok) {
                if ((k == EntityKind::Symmetry || k == EntityKind::Cloner) && !genOccs.empty()) {
                    for (EntityId c : childrenOf(eid)) {
                        visitSubtree(c, [&](EntityId, u32 slot) { visibility[slot].flags |= V::Consumed; return true; });
                    }
                }
                nextOccs.insert(nextOccs.end(), genOccs.begin(), genOccs.end());
            } else if (recoverable && !lastEvaluatedOccurrences_.empty()) {
                size_t kept = 0u;
                for (const auto& prev : lastEvaluatedOccurrences_) {
                    if (prev.ownerId == eid) {
                        nextOccs.push_back(prev);
                        ++kept;
                    }
                }
                if (kept > 0u) {
                    anyRetainedFailure = true;
                    if (k == EntityKind::Symmetry || k == EntityKind::Cloner) {
                        for (EntityId c : childrenOf(eid)) {
                            visitSubtree(c, [&](EntityId, u32 slot) { visibility[slot].flags |= V::Consumed; return true; });
                        }
                    }
                }
            }
        }
    }

    for (u32 i = 0; i < n; ++i) {
        if (!V::shown(visibility[i].flags)) continue;
        const EntityKind k = kinds_[i];
        const bool isSolidGen =
            (k == EntityKind::ParamSolid || k == EntityKind::Plant || k == EntityKind::SplinePatch ||
             k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
             k == EntityKind::Boolean || k == EntityKind::Unite || k == EntityKind::Spline);
        if ((k == EntityKind::Mesh || k == EntityKind::StockAsset || (isSolidGen && (flags_[i] & kEntityEnabled) != 0)) &&
            meshIndices_[i] != kInvalidU32) {
            if ((visibility[i].flags & V::Consumed) && !(flags_[i] & kEntitySelected)) continue;
            EvaluatedOccurrence occ{};
            occ.ownerId     = entityIds_[i];
            occ.sourceId    = entityIds_[i];
            occ.world       = placedEntityWorld(entityIds_[i], worldTransforms_[i].metres());
            occ.meshIndex   = meshIndices_[i];
            occ.materialId  = effectiveMaterialId(entityIds_[i]);
            occ.localSphere = localSpheres_[i];
            occ.colorRgba8  = colorRgba8_[i];
            occ.roughness8  = roughness8_[i];
            occ.metallic8   = metallic8_[i];
            occ.matType     = matTypes_[i];
            occ.flags       = flags_[i];
            nextOccs.push_back(occ);
        }
    }

    if (anyRetainedFailure && nextOccs.size() == lastEvaluatedOccurrences_.size()) {
        bool same = true;
        for (size_t i = 0; i < nextOccs.size(); ++i) {
            const auto& a = nextOccs[i];
            const auto& b = lastEvaluatedOccurrences_[i];
            if (a.ownerId != b.ownerId || a.sourceId != b.sourceId || a.meshIndex != b.meshIndex ||
                a.materialId != b.materialId || a.overrideMeshMaterialMasks != b.overrideMeshMaterialMasks ||
                a.colorRgba8 != b.colorRgba8 || a.flags != b.flags ||
                std::memcmp(a.world.m, b.world.m, sizeof(a.world.m)) != 0) {
                same = false;
                break;
            }
        }
        if (same) {
            for (u32 i = 0; i < n; ++i) dirtyGpu_[i] = 0;
            dirtyGpuList_.clear();
            fullGpuUploadPending_ = false;
            return false;
        }
    }

    lastEvaluatedOccurrences_ = std::move(nextOccs);
    lastLodViews_.clear();
    outGpuInstances.resize(lastEvaluatedOccurrences_.size());
    for (size_t i = 0; i < lastEvaluatedOccurrences_.size(); ++i) {
        packOccurrence(lastEvaluatedOccurrences_[i], outGpuInstances[i]);
    }
    for (u32 i = 0; i < n; ++i) dirtyGpu_[i] = 0;
    dirtyGpuList_.clear();
    fullGpuUploadPending_ = false;
    return true;
}

EntityId SceneStore::resolvePickedOccurrence(u32 instanceIdx,
                                             EntityId fallbackEntity,
                                             ActiveSymmetryOccurrence* outSymOcc) const {
    if (outSymOcc) *outSymOcc = {};
    if (hasActiveGenerators() && instanceIdx < lastEvaluatedOccurrences_.size()) {
        const auto& occ = lastEvaluatedOccurrences_[instanceIdx];
        editor::replica::SceneNode mini[2]{};
        editor::replica::EvaluatedOccurrence eOcc{};
        u32 nodeCount = 0u;
        if (occ.ownerId.isValid() && isAlive(occ.ownerId)) {
            const u32 os = handles_.toDense(occ.ownerId);
            mini[0].worldMm = worldTransforms_[os].packedMm();
            eOcc.ownerSlot = 0u;
            nodeCount = 1u;
        }
        if (occ.isSymmetryOccurrence && occ.symmetrySourceId.isValid() && isAlive(occ.symmetrySourceId)) {
            const u32 ss = handles_.toDense(occ.symmetrySourceId);
            mini[nodeCount].worldMm = worldTransforms_[ss].packedMm();
            eOcc.symmetrySourceSlot = nodeCount;
            eOcc.flags |= editor::replica::kOccFromSymmetry;
            ++nodeCount;
        }
        Mat4d occWorldMm = occ.world;
        Mat4d symToOccMm = occ.sourceToOccurrence;
        for (int k = 12; k < 15; ++k) {
            occWorldMm.m[k] *= 1000.0;
            symToOccMm.m[k] *= 1000.0;
        }
        eOcc.worldMm = occWorldMm.packedAffine();
        eOcc.symSourceToOccMm = symToOccMm.packedAffine();

        editor::replica::PickResolution res{};
        if (nodeCount > 0u &&
            editor::replica::resolvePickOccurrence(eOcc, std::span<const editor::replica::SceneNode>(mini, nodeCount), res)) {
            if (res.isSymmetryOccurrence) {
                if (outSymOcc) {
                    Mat4d m = Mat4d::unpackAffine(res.sourceToOccMm.data());
                    for (int k = 12; k < 15; ++k) m.m[k] *= 0.001;
                    outSymOcc->sourceId    = occ.symmetrySourceId;
                    outSymOcc->ownerId     = occ.ownerId;
                    outSymOcc->sourceToOcc = m;
                    outSymOcc->active      = true;
                }
                return occ.symmetrySourceId;
            }
            if (occ.ownerId.isValid() && isAlive(occ.ownerId)) {
                return occ.ownerId;
            }
        }
    }
    return fallbackEntity;
}

} // namespace frame
