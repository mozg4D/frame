#include "scene_store_internal.hpp"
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
    groupPivots_[slot] = !undo || op.explicitPivot;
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
                         bool(groupPivots_[slot]), history ? captureSelection() : HistorySelection{}};
    applyInstanceLocalization(op, false);
    if (history) history->ops.emplace_back(std::move(op));
}

bool SceneStore::localizeInstances(std::span<const EntityId> ids, const std::function<bool(EntityId)>& readFile) {
    for (const EntityId id : ids)
        if (!isAlive(id) || !instanceParams(id)) return false;
    const auto roots = distinctRoots(ids);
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

bool SceneStore::isPoseConstrained(EntityId id) const {
    if (!isAlive(id)) return false;
    const u32 slot = handles_.toDense(id);
    if (kinds_[slot] == EntityKind::Camera) return true;
    if (targetParams_.empty()) return false;
    const Guid128& g = guids_[slot];
    for (const auto& [tRaw, tp] : targetParams_) {
        if (tp.targetGuid != g) continue;
        const EntityId tid{tRaw};
        if (isAlive(tid) && (flags_[handles_.toDense(tid)] & kEntityEnabled) != 0) return true;
    }
    return false;
}

Mat4d SceneStore::objectRelativeFrame(EntityId source, EntityId target, bool inMm) const {
    if (source == target) return Mat4d::identity();
    auto localOf = [&](EntityId id) -> Mat4d {
        const u32 s = handles_.toDense(id);
        return inMm ? localTransforms_[s].millimetres() : localTransforms_[s].metres();
    };
    auto worldOf = [&](EntityId id) -> Mat4d {
        if (!id.isValid() || !isAlive(id)) return Mat4d::identity();
        const u32 s = handles_.toDense(id);
        return inMm ? worldTransforms_[s].millimetres() : worldTransforms_[s].metres();
    };
    struct Step {
        Mat4d matrix;
        bool  constrained;
    };
    std::unordered_map<u32, Step> from;
    EntityId cur = source;
    Mat4d mat = Mat4d::identity();
    bool constrained = false;
    u32 guard = 0u;
    const u32 maxSteps = count() + 2u;
    while (cur.isValid() && isAlive(cur) && from.find(cur.raw) == from.end() && guard++ < maxSteps) {
        from.emplace(cur.raw, Step{mat, constrained});
        constrained = constrained || isPoseConstrained(cur);
        mat = Mat4d::mulAffine(localOf(cur), mat);
        cur = transformParentOf(cur);
        if (cur == target && !constrained) return mat;
    }
    from.emplace(EntityId::invalid().raw, Step{mat, constrained});

    cur = target;
    mat = Mat4d::identity();
    constrained = false;
    guard = 0u;
    std::unordered_set<u32> seenTarget;
    while (from.find(cur.raw) == from.end() && cur.isValid() && isAlive(cur) &&
           seenTarget.insert(cur.raw).second && guard++ < maxSteps) {
        constrained = constrained || isPoseConstrained(cur);
        mat = Mat4d::mulAffine(localOf(cur), mat);
        cur = transformParentOf(cur);
    }
    const auto it = from.find(cur.raw);
    if (it == from.end() || constrained || it->second.constrained) {
        return Mat4d::mulAffine(Mat4d::inverseAffine(worldOf(target)), worldOf(source));
    }
    return (cur == target) ? it->second.matrix : Mat4d::mulAffine(Mat4d::inverseAffine(mat), it->second.matrix);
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
        if (!src.isValid() || src == genId || isAncestorOf(src, genId)) return;
        const u32 sSlot = handles_.toDense(src);
        const Mat4d invSrcPivot = Mat4d::inverseAffine(localPivots_[sSlot].metres());
        const size_t beforeCount = outOccurrences.size();
        // Frame contract (AGENTS.md): Referenced root visibility is independent of Instance visibility;
        // hidden descendant groups still prune their subtree.
        collectSubtreeMeshes(src, invSrcPivot, genId, ownerFlags, outOccurrences, &path, false, true, true, src);
        applyGeneratorMaterialPrecedence(beforeCount, outOccurrences.size(), outOccurrences);
        return;
    }

    if (k == EntityKind::Symmetry) {
        const auto* sp = symmetryParams(genId);
        const f64 off  = sp ? sp->offset : 0.0;
        bool useX = sp ? sp->axisX : true;
        bool useY = sp ? sp->axisY : false;
        bool useZ = sp ? sp->axisZ : false;
        if (!useX && !useY && !useZ && sp) {
            if (sp->axis == 0) useX = true;
            else if (sp->axis == 1) useY = true;
            else useZ = true;
        }
        // Build all 2^k simultaneous mirror matrices (X, Y, Z combinations -> 2/4/8 occurrences!)
        std::vector<Mat4d> symLocals{Mat4d::identity()};
        auto expandAxis = [&](u8 ax) {
            const Mat4d m = makeMirrorMatrix(ax, (sp && ax == sp->axis) ? off : 0.0);
            const size_t curN = symLocals.size();
            for (size_t i = 0; i < curN; ++i) {
                symLocals.push_back(Mat4d::mulAffine(m, symLocals[i]));
            }
        };
        if (useX) expandAxis(0);
        if (useY) expandAxis(1);
        if (useZ) expandAxis(2);

        const Mat4d invGenW = Mat4d::inverseAffine(genWorld);
        const size_t beforeSym = outOccurrences.size();
        const auto kids = childSlotsOf(gSlot);
        const size_t startIdx = (sp && !sp->keepOriginal && symLocals.size() > 1) ? 1u : 0u;
        for (size_t si = startIdx; si < symLocals.size(); ++si) {
            const Mat4d mw = (si == 0)
                                 ? Mat4d::identity()
                                 : Mat4d::mulAffine(genWorld, Mat4d::mulAffine(symLocals[si], invGenW));
            for (u32 child : kids) {
                collectSubtreeMeshes(entityIds_[child], symLocals[si], genId, ownerFlags, outOccurrences, &path,
                                     true, true, true, genId, &mw);
                if (!path.ok) return;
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
            return !availableOccurrenceBytes || count * bytes <= availableOccurrenceBytes();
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

        if (cp->mode == ClonerMode::Grid) {
            const u32 gridX = std::max(cp->countX, 1u);
            const u32 gridY = std::max(cp->countY, 1u);
            const u32 gridZ = std::max(cp->countZ, 1u);
            const u64 prodXY = u64(gridX) * gridY;
            if (prodXY > UINT32_MAX / gridZ) {
                path.fail("Cloner placements exceed the 32-bit placement range", true);
                return;
            }
            cloneCount = static_cast<u32>(prodXY * gridZ);
        } else if (cp->mode == ClonerMode::Linear) {
            cloneCount = std::max(cp->countX, 1u);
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
            const Mat4d invGenW = Mat4d::inverseAffine(genWorld);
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
                auto cofMax = [](const Mat4d& world) -> f64 {
                    const Vec3d a0{world.m[0], world.m[1], world.m[2]};
                    const Vec3d a1{world.m[4], world.m[5], world.m[6]};
                    const Vec3d a2{world.m[8], world.m[9], world.m[10]};
                    return std::max({length(cross(a1, a2)), length(cross(a2, a0)), length(cross(a0, a1))});
                };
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
                        const Mat4d invTargetW = Mat4d::inverseAffine(tr.world);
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
                        const Mat4d invTargetW = Mat4d::inverseAffine(tr.world);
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
                    // Stream single-mesh Surface Cloner in bounded stack batches using shared CDF + LCG continuation.
                    const auto& tr = targetRefs[0];
                    const CanonicalMesh& tm = surfMeshes[tr.meshIdx];
                    const u32 vCount = static_cast<u32>(tm.positions.size());
                    const u32 tCount = static_cast<u32>(tm.indices.size() / 3u);
                    f64 cols9[9]{};
                    if (vCount == 0u || tCount == 0u || !buildSurfaceCofactorMeasure(tr.world, cols9)) {
                        path.fail("Object Cloner needs a nondegenerate surface");
                        return;
                    }
                    surfCumAreas.resize(tCount);
                    if (!computeSurfaceSampleAreas(&tm.positions[0].x, vCount, tm.indices.data(), tCount, cols9,
                                                   surfTotalArea, surfCumAreas.data())) {
                        path.fail("Object Cloner needs a nondegenerate surface");
                        return;
                    }
                    singleMeshSurface = true;
                    surfaceLocals = false;
                    cloneCount = maxClones;
                    surfMesh = &tm;
                    surfTargetWorld = tr.world;
                    surfInvTargetWorld = Mat4d::inverseAffine(tr.world);
                    surfInvClonerWorld = invGenW;
                } else if (cp->surfaceDistribution == 0u) {
                    // Multi-mesh Area-Weighted streaming using shared cofactor measure & 3-draw LCG (no maxClones buffer!)
                    multiRefs.reserve(targetRefs.size());
                    for (const auto& tr : targetRefs) {
                        const CanonicalMesh& tm = surfMeshes[tr.meshIdx];
                        const u32 vCount = static_cast<u32>(tm.positions.size());
                        const u32 tCount = static_cast<u32>(tm.indices.size() / 3u);
                        f64 cols9[9]{};
                        if (vCount == 0u || tCount == 0u || !buildSurfaceCofactorMeasure(tr.world, cols9)) continue;
                        const f64 largest = cofMax(tr.world);
                        MultiSurfRef mr{};
                        mr.mesh = &tm;
                        mr.world = tr.world;
                        mr.invWorld = Mat4d::inverseAffine(tr.world);
                        mr.largestCof = largest;
                        mr.cumAreas.resize(tCount);
                        if (!computeSurfaceSampleAreas(&tm.positions[0].x, vCount, tm.indices.data(), tCount, cols9,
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
                        invTargetWorlds[ri] = Mat4d::inverseAffine(tr.world);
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
            } else {
                path.fail("Object Cloner requires a spline or surface");
                return;
            }
        } else { // Radial
            cloneCount = std::max(cp->effectiveRadialOrObjectCount(), 1u);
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
        for (u32 i = 0; i < activeFamilies; ++i) {
            const u32 n = 1 + (cloneCount - 1 - i) / stride;
            const auto& family = families[i];
            if (family.end - family.begin > (UINT32_MAX - total) / n) {
                path.fail("Cloner placements exceed available memory or 32-bit viewport IDs", true);
                return;
            }
            total += (family.end - family.begin) * n;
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
        return !availableOccurrenceBytes || count * bytes <= availableOccurrenceBytes();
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

bool SceneStore::collectEvaluatedOccurrences(std::vector<EvaluatedOccurrence>& outOccurrences,
                                             bool includeSuppressedSelectedSources) const {
    outOccurrences.clear();
    const u32 n = count();
    if (n == 0) return true;
    bool complete = true;

    std::vector<u8> consumed(n, 0);
    std::vector<u8> nestedUnderGen(n, 0);
    if (hasActiveGenerators()) {
        for (u32 i = 0; i < n; ++i) {
            const EntityKind k = kinds_[i];
            if ((flags_[i] & (kEntityVisible | kEntityEnabled)) != (kEntityVisible | kEntityEnabled)) continue;
            if (k == EntityKind::Boolean) {
                if (meshIndices_[i] == kInvalidU32) continue;
                for (EntityId c : childrenOf(entityIds_[i])) {
                    for (EntityId desc : subtreeOf(c)) consumed[handles_.toDense(desc)] = 1;
                }
            } else if (k == EntityKind::Unite) {
                const bool hasTrustedEmptyUnite = (entityError(entityIds_[i]) == nullptr) &&
                    (lastCsgEvalCache_.contains(entityIds_[i].raw) && lastCsgEvalCache_.at(entityIds_[i].raw).kind == 2u);
                if (meshIndices_[i] == kInvalidU32 && !hasTrustedEmptyUnite) continue;
                for (EntityId c : childrenOf(entityIds_[i])) {
                    for (EntityId desc : subtreeOf(c)) consumed[handles_.toDense(desc)] = 1;
                }
            } else if (k == EntityKind::Symmetry || k == EntityKind::Cloner) {
                for (EntityId c : childrenOf(entityIds_[i])) {
                    for (EntityId desc : subtreeOf(c)) nestedUnderGen[handles_.toDense(desc)] = 1;
                }
            }
        }
    }

    std::vector<EvaluatedOccurrence> genOccs;
    for (u32 i = 0; i < n; ++i) {
        if (!isSlotVisibleEffective(i)) continue;
        const EntityKind k = kinds_[i];
        if ((k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner) &&
            (flags_[i] & kEntityEnabled) != 0 && !consumed[i] && !nestedUnderGen[i]) {
            genOccs.clear();
            std::string err;
            bool rec = false;
            if (!collectGeneratorOccurrencesFor(entityIds_[i], genOccs, false, &err, &rec)) {
                complete = false;
                continue;
            }
            if ((k == EntityKind::Symmetry || k == EntityKind::Cloner) && !genOccs.empty()) {
                for (EntityId c : childrenOf(entityIds_[i])) {
                    for (EntityId desc : subtreeOf(c)) consumed[handles_.toDense(desc)] = 1;
                }
            }
            outOccurrences.insert(outOccurrences.end(), genOccs.begin(), genOccs.end());
        }
    }

    for (u32 i = 0; i < n; ++i) {
        if (!isSlotVisibleEffective(i)) continue;
        const EntityKind k = kinds_[i];
        const bool isSolidGen =
            (k == EntityKind::ParamSolid || k == EntityKind::Plant || k == EntityKind::SplinePatch ||
             k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
             k == EntityKind::Boolean || k == EntityKind::Unite || k == EntityKind::Spline);
        if ((k == EntityKind::Mesh || k == EntityKind::StockAsset || (isSolidGen && (flags_[i] & kEntityEnabled) != 0)) &&
            meshIndices_[i] != kInvalidU32) {
            if (consumed[i] && !(includeSuppressedSelectedSources && (flags_[i] & kEntitySelected))) {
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

void SceneStore::collectGpuLights(std::vector<GpuSceneLight>& outLights) const {
    outLights.clear();
    if (lightParams_.empty()) return;
    outLights.reserve(std::min<size_t>(lightParams_.size(), 16u));

    for (const auto& [rawId, lp] : lightParams_) {
        const EntityId id{rawId};
        if (!isAlive(id)) continue;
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
        gl.colorAndIntensity = {lp.color.x, lp.color.y, lp.color.z, std::max(lp.intensity, 0.0f)};
        gl.params            = {std::max(lp.radius, 0.01f), 1.0f, 0.0f, 0.0f};
        outLights.push_back(gl);
    }
}

// =============================================================================
// Floating Origin Rebasing & GPU Instance Packing (500k Zero-Overhead Fast Path!)
// =============================================================================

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
    const u32 matId = effectiveMaterialId(entityIds_[slot]);
    if (matId != kInvalidU32 && matId < materials_.size()) {
        dst.flagsAndMaterial =
            static_cast<u32>(effFlags | kEntityUseMaterialId) |
            ((matId & 0xFFFFFFu) << 8u);
    } else {
        dst.flagsAndMaterial =
            static_cast<u32>(effFlags & ~kEntityUseMaterialId) |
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

    u8 occFlags = static_cast<u8>(occ.flags & ~kEntityEnabled);
    if (occ.overrideMeshMaterialMasks) occFlags |= kGpuInstanceOverrideMeshMats;
    if (!curvatureTags_.empty()) {
        const CurvatureTag* ct = curvatureTag(occ.sourceId);
        if (!ct) ct = curvatureTag(occ.ownerId);
        if (ct) {
            occFlags |= (ct->mode == CurvatureMode::Gaussian) ? kEntityCurvatureGaussian : kEntityCurvatureBend;
        }
    }
    const u32 matId = occ.materialId;
    if (matId != kInvalidU32 && matId < materials_.size()) {
        dst.flagsAndMaterial =
            static_cast<u32>(occFlags | kEntityUseMaterialId) |
            ((matId & 0xFFFFFFu) << 8u);
    } else {
        dst.flagsAndMaterial =
            static_cast<u32>(occFlags & ~kEntityUseMaterialId) |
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

    std::vector<u8> consumed(n, 0);
    std::vector<u8> nestedUnderGen(n, 0);
    for (u32 i = 0; i < n; ++i) {
        const EntityKind k = kinds_[i];
        if ((flags_[i] & (kEntityVisible | kEntityEnabled)) != (kEntityVisible | kEntityEnabled)) continue;
        if (k == EntityKind::Boolean) {
            if (meshIndices_[i] == kInvalidU32) continue;
            for (EntityId c : childrenOf(entityIds_[i])) {
                for (EntityId desc : subtreeOf(c)) consumed[handles_.toDense(desc)] = 1;
            }
        } else if (k == EntityKind::Unite) {
            const bool hasTrustedEmptyUnite = (entityError(entityIds_[i]) == nullptr) &&
                (lastCsgEvalCache_.contains(entityIds_[i].raw) && lastCsgEvalCache_.at(entityIds_[i].raw).kind == 2u);
            if (meshIndices_[i] == kInvalidU32 && !hasTrustedEmptyUnite) continue;
            for (EntityId c : childrenOf(entityIds_[i])) {
                for (EntityId desc : subtreeOf(c)) consumed[handles_.toDense(desc)] = 1;
            }
        } else if (k == EntityKind::Symmetry || k == EntityKind::Cloner) {
            for (EntityId c : childrenOf(entityIds_[i])) {
                for (EntityId desc : subtreeOf(c)) nestedUnderGen[handles_.toDense(desc)] = 1;
            }
        }
    }

    // Per-owner evaluation: a recoverable failure retains only that owner's prior rows
    // while healthy generators and plain meshes continue updating independently.
    std::vector<EvaluatedOccurrence> nextOccs;
    std::vector<EvaluatedOccurrence> genOccs;
    bool anyRetainedFailure = false;
    for (u32 i = 0; i < n; ++i) {
        if (!isSlotVisibleEffective(i)) continue;
        const EntityKind k = kinds_[i];
        if ((k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner) &&
            (flags_[i] & kEntityEnabled) != 0 && !consumed[i] && !nestedUnderGen[i]) {
            const EntityId eid = entityIds_[i];
            genOccs.clear();
            std::string err;
            bool recoverable = false;
            const bool ok = collectGeneratorOccurrencesFor(eid, genOccs, false, &err, &recoverable);
            if (ok) {
                if ((k == EntityKind::Symmetry || k == EntityKind::Cloner) && !genOccs.empty()) {
                    for (EntityId c : childrenOf(eid)) {
                        for (EntityId desc : subtreeOf(c)) consumed[handles_.toDense(desc)] = 1;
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
                            for (EntityId desc : subtreeOf(c)) consumed[handles_.toDense(desc)] = 1;
                        }
                    }
                }
            }
        }
    }

    for (u32 i = 0; i < n; ++i) {
        if (!isSlotVisibleEffective(i)) continue;
        const EntityKind k = kinds_[i];
        const bool isSolidGen =
            (k == EntityKind::ParamSolid || k == EntityKind::Plant || k == EntityKind::SplinePatch ||
             k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
             k == EntityKind::Boolean || k == EntityKind::Unite || k == EntityKind::Spline);
        if ((k == EntityKind::Mesh || k == EntityKind::StockAsset || (isSolidGen && (flags_[i] & kEntityEnabled) != 0)) &&
            meshIndices_[i] != kInvalidU32) {
            if (consumed[i] && !(flags_[i] & kEntitySelected)) continue;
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
                a.materialId != b.materialId || a.colorRgba8 != b.colorRgba8 || a.flags != b.flags ||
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
        if (occ.isSymmetryOccurrence && occ.symmetrySourceId.isValid() && isAlive(occ.symmetrySourceId)) {
            if (outSymOcc) {
                outSymOcc->sourceId    = occ.symmetrySourceId;
                outSymOcc->ownerId     = occ.ownerId;
                outSymOcc->sourceToOcc = occ.sourceToOccurrence;
                outSymOcc->active      = true;
            }
            return occ.symmetrySourceId;
        }
        if (occ.ownerId.isValid() && isAlive(occ.ownerId)) {
            return occ.ownerId;
        }
    }
    return fallbackEntity;
}

} // namespace frame
