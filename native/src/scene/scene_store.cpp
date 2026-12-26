#include "scene_store_internal.hpp"

namespace frame {

using namespace store_detail;

u64 canonicalMeshHeapBytes(const CanonicalMesh& mesh) {
    return stringHeapBytes(mesh.name) +
           vectorHeapBytes(mesh.positions) +
           vectorHeapBytes(mesh.normals) +
           vectorHeapBytes(mesh.uvs) +
           vectorHeapBytes(mesh.indices) +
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
        bytes += vectorHeapBytes(tag.faceIndices) + vectorHeapBytes(tag.cellIndices);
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

u64 HistoryEntry::approxBytes() const {
    // Every vector element occupies sizeof(HistoryOp), even if its active
    // alternative is only a transform. The variant's inline objects must not
    // then be added again: only their separately allocated payload is counted.
    u64 total = sizeof(HistoryEntry) + stringHeapBytes(label) + vectorHeapBytes(ops) + vectorHeapBytes(textureLeases);
    for (const auto& op : ops) {
        std::visit([&](const auto& item) {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, TransformDeltaEntry>) {
                total += vectorHeapBytes(item.items) + vectorHeapBytes(item.frozenGroupPivots);
            } else if constexpr (std::is_same_v<T, HistoryPositionOp>) {
                total += vectorHeapBytes(item.frozenGroupPivots);
            } else if constexpr (std::is_same_v<T, HistoryEntityCreateOp>) {
                total += snapshotHeapBytes(item.snap) + vectorHeapBytes(item.prunedPlantMaterials) +
                         vectorHeapBytes(item.stashedMeshPaletteGuids) + vectorHeapBytes(item.stashedMeshTriMats);
                for (const auto& pm : item.prunedPlantMaterials) total += stringHeapBytes(pm.record.name);
            } else if constexpr (std::is_same_v<T, HistoryEntityDeleteOp>) {
                total += snapshotHeapBytes(item.snap) + vectorHeapBytes(item.detachedChildren) + vectorHeapBytes(item.detachedChildLocals);
            } else if constexpr (std::is_same_v<T, HistoryBatchDeleteOp>) {
                total += vectorHeapBytes(item.records);
            } else if constexpr (std::is_same_v<T, HistoryReparentOp>) {
                if (item.selection) total += vectorHeapBytes(item.selection->ordered);
            } else if constexpr (std::is_same_v<T, HistoryRowsOp>) {
                total += vectorHeapBytes(item.keys) + vectorHeapBytes(item.placements) +
                         vectorHeapBytes(item.retired) + vectorHeapBytes(item.selection.ordered);
            } else if constexpr (std::is_same_v<T, HistoryEntityMetaOp>) {
                std::visit([&](const auto& pay) {
                    using P = std::decay_t<decltype(pay)>;
                    if constexpr (std::is_same_v<P, MetaBeforeAfter<std::string>>) {
                        total += stringHeapBytes(pay.before) + stringHeapBytes(pay.after);
                    } else if constexpr (std::is_same_v<P, MetaBeforeAfter<InstanceParams>>) {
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
                    }
                }, item.payload);
            } else if constexpr (std::is_same_v<T, HistoryMaterialOp>) {
                total += stringHeapBytes(item.beforeMat.name) + stringHeapBytes(item.afterMat.name);
            } else if constexpr (std::is_same_v<T, HistoryCustomOp>) {
                total += item.approxBytes + vectorHeapBytes(item.textureLeases) + vectorHeapBytes(item.meshLeases);
            }
        }, op);
    }
    return total;
}

SceneStore::SceneStore() : nextGuidSeed_(initialEntropySeed(this)) {}

Guid128 SceneStore::allocateFreshGuid() {
    for (u32 guard = 0; guard < 1024u; ++guard) {
        const u64 s = splitMix64(nextGuidSeed_++);
        const Guid128 g = Guid128::fromSeed(s);
        if (g.isValid() && !guidMap_.contains(g) && !materialGuidMap_.contains(g) && !assetGuidMap_.contains(g)) {
            return g;
        }
    }
    return Guid128::fromSeed(splitMix64(nextGuidSeed_++));
}


// =============================================================================
// SceneClipboard
// =============================================================================

bool SceneClipboard::copySelected(const SceneStore& scene) {
    entries_.clear();
    frozenMeshes_.clear();
    frozenMaterials_.clear();
    frozenTextures_.clear();
    frozenRootAuthorRecords_.clear();
    const auto roots = scene.selectedRoots();
    if (roots.empty()) return false;

    std::unordered_set<u32> captured;
    std::unordered_set<Guid128, Guid128Hash> capturedTextures;
    auto freezeMaterialById = [&](u32 matId) {
        if (matId == kInvalidU32 || matId >= scene.materials().size()) return;
        if (frozenMaterials_.contains(matId)) return;
        MaterialRecord material = scene.materials()[matId];
        for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
            u32 assetIndex = material.mapAssets[slot];
            if (assetIndex >= scene.textureAssets().size() && material.mapGuids[slot].isValid()) {
                assetIndex = scene.findTextureAssetByGuid(material.mapGuids[slot]);
            }
            if (assetIndex >= scene.textureAssets().size()) continue;
            const auto& asset = scene.textureAssets()[assetIndex];
            material.mapGuids[slot] = asset.uid;
            if (capturedTextures.insert(asset.uid).second) frozenTextures_.push_back(asset);
        }
        frozenMaterials_.emplace(matId, std::move(material));
    };

    const std::vector<CanonicalMesh>* srcMeshes = scene.canonicalMeshes();
    struct CaptureFrame {
        EntityId id;
        bool     isRoot;
    };
    std::vector<CaptureFrame> captureStack;
    captureStack.reserve(roots.size());
    for (size_t ri = roots.size(); ri-- > 0;) captureStack.push_back({roots[ri], true});
    while (!captureStack.empty()) {
        const auto [id, isRoot] = captureStack.back();
        captureStack.pop_back();
        if (!scene.isAlive(id) || !captured.insert(id.raw).second) continue;
        EntitySnapshot snap = scene.snapshotEntity(id);
        if (isRoot) {
            // Preserve world frame for top-level clipboard items so Paste works even if original parent is deleted!
            const u32 s = scene.toDense(id);
            snap.local      = scene.worldFrames()[s];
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
            } else {
                const u32 frozenIdx = scene.cloneMeshIndex(snap.meshIndex);
                if (frozenIdx != kInvalidU32) snap.meshIndex = frozenIdx;
            }
        }
        // Camera environments may reference an embedded asset by path without
        // a material map. Preserve that payload across source prune/New/Open.
        if (snap.hasCamera && !snap.cameraParams.envImagePath.empty()) {
            for (const auto& asset : scene.textureAssets()) {
                if (asset.path != snap.cameraParams.envImagePath) continue;
                if (capturedTextures.insert(asset.uid).second) frozenTextures_.push_back(asset);
                break;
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
        const auto kids = scene.childrenOf(id);
        for (size_t ki = kids.size(); ki-- > 0;) {
            captureStack.push_back({kids[ki], false});
        }
    }
    // Capture transitive root authorData records referencing any copied entity GUID
    // or referenced by copied entities / other kept root records (fixed-point closure).
    if (const AuthorEnvelope* rootEnv = scene.authorData().find(Guid128{})) {
        auto extractSceneRecordRefId = [](std::string_view rj) -> std::string {
            const bool isSceneOwner = (rj.find("\"owner\":\"scene\"") != std::string_view::npos) ||
                                      (rj.find("\"owner\": \"scene\"") != std::string_view::npos);
            if (!isSceneOwner) return {};
            const bool isRecordKind = (rj.find("\"kind\":\"record\"") != std::string_view::npos) ||
                                      (rj.find("\"kind\": \"record\"") != std::string_view::npos);
            if (!isRecordKind) return {};
            size_t p = rj.find("\"id\"");
            if (p == std::string_view::npos) return {};
            p = rj.find(':', p + 4u);
            if (p == std::string_view::npos) return {};
            ++p;
            while (p < rj.size() && (rj[p] == ' ' || rj[p] == '\t' || rj[p] == '\r' || rj[p] == '\n')) ++p;
            if (p >= rj.size() || rj[p] != '"') return {};
            const size_t q = rj.find('"', p + 1u);
            if (q == std::string_view::npos) return {};
            return std::string(rj.substr(p + 1u, q - (p + 1u)));
        };
        std::unordered_set<std::string> copiedHex;
        for (const auto& e : entries_) copiedHex.insert(e.guid.toHex());
        std::unordered_set<std::string> keepRootIds;
        std::vector<std::string> queue;
        auto addRootId = [&](const std::string& rid) {
            if (!rid.empty() && rootEnv->records.contains(rid) && keepRootIds.insert(rid).second) {
                queue.push_back(rid);
            }
        };
        for (const auto& [recId, rec] : rootEnv->records) {
            for (const auto& rj : rec.refsJson) {
                for (const auto& h : copiedHex) {
                    if (rj.find(h) != std::string::npos) { addRootId(recId); break; }
                }
                if (keepRootIds.contains(recId)) break;
            }
        }
        for (const auto& e : entries_) {
            if (!e.hasAuthorData) continue;
            for (const auto& [rid, rec] : e.authorEnvelope.records) {
                (void)rid;
                for (const auto& rj : rec.refsJson) {
                    addRootId(extractSceneRecordRefId(rj));
                }
            }
        }
        for (size_t qi = 0; qi < queue.size(); ++qi) {
            const auto it = rootEnv->records.find(queue[qi]);
            if (it == rootEnv->records.end()) continue;
            for (const auto& rj : it->second.refsJson) {
                addRootId(extractSceneRecordRefId(rj));
            }
        }
        std::vector<std::string> orderedIds(keepRootIds.begin(), keepRootIds.end());
        std::sort(orderedIds.begin(), orderedIds.end());
        for (const auto& rid : orderedIds) {
            frozenRootAuthorRecords_.push_back(rootEnv->records.at(rid));
        }
    }
    std::sort(frozenTextures_.begin(), frozenTextures_.end(), [&](const auto& a, const auto& b) {
        return scene.findTextureAssetByGuid(a.uid) < scene.findTextureAssetByGuid(b.uid);
    });
    return !entries_.empty();
}

std::vector<EntityId> SceneClipboard::paste(SceneStore& scene, bool recordUndo) const {
    std::vector<EntityId> newRoots;
    if (entries_.empty()) return newRoots;

    // Remap every captured GUID to a fresh GUID so multiple pastes produce independent hierarchies
    std::unordered_map<Guid128, Guid128, Guid128Hash> guidRemap;
    std::unordered_map<std::string, std::string> hexGuidRemap;
    guidRemap.reserve(entries_.size());
    for (const auto& e : entries_) {
        const Guid128 fresh = scene.allocateFreshGuid();
        guidRemap.emplace(e.guid, fresh);
        hexGuidRemap.emplace(e.guid.toHex(), fresh.toHex());
    }

    // Reject pasting an Instance whose external source object is absent from the destination scene (AGENTS.md:227)
    for (const auto& e : entries_) {
        if (e.hasInstance && e.instanceParams.sourceGuid.isValid()) {
            if (!guidRemap.contains(e.instanceParams.sourceGuid) &&
                !scene.findByGuid(e.instanceParams.sourceGuid).isValid()) {
                return newRoots;
            }
        }
    }

    // Unite paste parenting rule (index.html:35446-35461):
    // If a single Unite is selected, or all selected roots share a parent inside a Unite ancestor,
    // parent pasted roots under that target while preserving clipboard world poses!
    EntityId unitePasteTarget = EntityId::invalid();
    {
        const auto curSelRoots = scene.selectedRoots();
        if (curSelRoots.size() == 1u && scene.isAlive(curSelRoots[0]) &&
            scene.kinds()[scene.toDense(curSelRoots[0])] == EntityKind::Unite) {
            unitePasteTarget = curSelRoots[0];
        } else if (!curSelRoots.empty()) {
            EntityId commonParent = scene.parentOf(curSelRoots[0]);
            bool sameParent = commonParent.isValid();
            for (size_t i = 1; i < curSelRoots.size() && sameParent; ++i) {
                if (scene.parentOf(curSelRoots[i]) != commonParent) sameParent = false;
            }
            if (sameParent) {
                for (EntityId anc = commonParent; anc.isValid() && scene.isAlive(anc); anc = scene.parentOf(anc)) {
                    if (scene.kinds()[scene.toDense(anc)] == EntityKind::Unite) {
                        unitePasteTarget = commonParent;
                        break;
                    }
                }
            }
        }
    }
    if (unitePasteTarget.isValid()) {
        // Never allow Unite auto-parenting to create a Target or Instance cycle (C-06 / C2-06).
        for (const auto& e : entries_) {
            if (e.hasTarget && e.targetParams.targetGuid.isValid() && !guidRemap.contains(e.targetParams.targetGuid)) {
                const EntityId tgtObj = scene.findByGuid(e.targetParams.targetGuid);
                if (tgtObj.isValid() &&
                    (tgtObj == unitePasteTarget || scene.isAncestorOf(tgtObj, unitePasteTarget) ||
                     !scene.validTargetGraph(EntityId::invalid(), unitePasteTarget, e.targetParams.targetGuid))) {
                    unitePasteTarget = EntityId::invalid();
                    break;
                }
            }
            if (e.hasInstance && e.instanceParams.sourceGuid.isValid() && !guidRemap.contains(e.instanceParams.sourceGuid)) {
                const EntityId srcObj = scene.findByGuid(e.instanceParams.sourceGuid);
                if (srcObj.isValid() && !scene.isInstanceLinkValid(EntityId::invalid(), srcObj, unitePasteTarget)) {
                    unitePasteTarget = EntityId::invalid();
                    break;
                }
            }
        }
    }
    const Guid128 unitePasteParentGuid = unitePasteTarget.isValid()
                                             ? scene.guids()[scene.toDense(unitePasteTarget)]
                                             : Guid128{};
    const bool uniteParentIsCloner = unitePasteTarget.isValid() &&
                                     scene.kinds()[scene.toDense(unitePasteTarget)] == EntityKind::Cloner;
    const Mat4d invUniteParentWorld = (unitePasteTarget.isValid() && !uniteParentIsCloner)
                                          ? Mat4d::inverseAffine(scene.liveWorldFrame(scene.toDense(unitePasteTarget)).millimetres())
                                          : Mat4d::identity();

    std::vector<Guid128> beforeSelGuids;
    for (EntityId sid : scene.selectedEntities()) {
        if (scene.isAlive(sid)) beforeSelGuids.push_back(scene.guids()[scene.toDense(sid)]);
    }

    HistoryEntry hist{};
    hist.label = "Paste";

    // The clipboard owns Copy-time image payloads independently of the source
    // scene's compactable asset table. Reuse an identical live asset, otherwise
    // publish a fresh identity without replacing another owner's texture.
    std::unordered_map<std::string, Guid128> environmentSources;
    for (const auto& entry : entries_) {
        if (!entry.hasCamera || entry.cameraParams.envImagePath.empty()) continue;
        for (const auto& asset : frozenTextures_) {
            if (asset.path == entry.cameraParams.envImagePath) {
                environmentSources.emplace(asset.path, asset.uid);
                break;
            }
        }
    }
    std::unordered_map<std::string, std::string> environmentPathRemap;
    std::unordered_map<Guid128, u32, Guid128Hash> textureRemap;
    std::vector<TextureAssetRecord> addedTextures;
    for (const auto& asset : frozenTextures_) {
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
        if (recordUndo && index < scene.textureAssets().size()) {
            addedTextures.push_back(scene.textureAssets()[index]);
        }
        textureRemap.emplace(asset.uid, index);
        if (cameraImage) environmentPathRemap.emplace(asset.path, scene.textureAssets()[index].path);
    }
    if (recordUndo && !addedTextures.empty()) {
        HistoryCustomOp texOp{};
        u64 texBytes = 256u;
        for (const auto& ta : addedTextures) {
            texBytes += sizeof(TextureAssetRecord) + ta.encodedBytes.capacity() + ta.path.capacity();
        }
        texOp.approxBytes = texBytes;
        texOp.sceneUndoFn = [addedTextures](SceneStore& self) {
            for (const auto& ta : addedTextures) {
                const u32 idx = self.findTextureAssetByGuid(ta.uid);
                if (idx < self.textureAssets().size() && !self.isTextureReferencedLive(idx)) {
                    self.removeTextureAssetByGuid(ta.uid);
                }
            }
        };
        texOp.sceneRedoFn = [addedTextures](SceneStore& self) {
            for (const auto& ta : addedTextures) {
                if (self.findTextureAssetByGuid(ta.uid) == kInvalidU32) {
                    self.addTextureAsset(ta);
                }
            }
        };
        hist.ops.push_back(std::move(texOp));
    }

    // Share existing live materials (AGENTS.md:155: Copies share material assets, NEVER duplicate immutable Default!);
    // recreate from frozen snapshot ONLY when the material is absent from the destination scene (deleted / New / Open).
    std::unordered_map<u32, u32> matIdRemap;
    if (!frozenMaterials_.empty()) {
        std::vector<u32> matKeys;
        matKeys.reserve(frozenMaterials_.size());
        for (const auto& [k, _] : frozenMaterials_) matKeys.push_back(k);
        std::sort(matKeys.begin(), matKeys.end());
        for (u32 origMatId : matKeys) {
            MaterialRecord mCopy = frozenMaterials_.at(origMatId);
            for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
                const auto it = textureRemap.find(mCopy.mapGuids[slot]);
                mCopy.mapAssets[slot] = it != textureRemap.end() ? it->second : kInvalidU32;
                if (it != textureRemap.end()) mCopy.mapGuids[slot] = scene.textureAssets()[it->second].uid;
            }
            if (origMatId == 0u && mCopy.name == "Default") {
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
                    if (materialsMatchAppearance(scene.materials()[mi], mCopy)) {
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
            if (recordUndo) {
                hist.ops.push_back(HistoryMaterialOp{newMatId, true, {}, mCopy});
            }
        }
    }

    // Pre-allocate canonical 32-hex IDs for cloned scene-root AuthorData records
    // so both entity records and inter-record root refs remap in one pass (C-147).
    std::unordered_map<std::string, std::string> rootIdRemap;
    if (!frozenRootAuthorRecords_.empty()) {
        const AuthorEnvelope* curRoot = scene.authorData().find(Guid128{});
        std::unordered_set<std::string> usedRootIds;
        usedRootIds.reserve(frozenRootAuthorRecords_.size());
        for (const auto& rec : frozenRootAuthorRecords_) {
            std::string freshId;
            do {
                freshId = scene.allocateFreshGuid().toHex();
            } while ((curRoot && (curRoot->records.contains(freshId) || curRoot->retired.contains(freshId))) ||
                     usedRootIds.contains(freshId));
            usedRootIds.insert(freshId);
            rootIdRemap.emplace(rec.id, std::move(freshId));
        }
    }
    auto remapAuthorRefEntry = [&](std::string rj) -> std::string {
        const bool isSceneOwner = (rj.find("\"owner\":\"scene\"") != std::string::npos) ||
                                  (rj.find("\"owner\": \"scene\"") != std::string::npos);
        if (isSceneOwner) {
            size_t p = rj.find("\"id\"");
            if (p != std::string::npos) {
                p = rj.find(':', p + 4u);
                if (p != std::string::npos) {
                    ++p;
                    while (p < rj.size() && (rj[p] == ' ' || rj[p] == '\t' || rj[p] == '\r' || rj[p] == '\n')) ++p;
                    if (p < rj.size() && rj[p] == '"') {
                        const size_t q = rj.find('"', p + 1u);
                        if (q != std::string::npos) {
                            const std::string oldId = rj.substr(p + 1u, q - (p + 1u));
                            if (auto it = rootIdRemap.find(oldId); it != rootIdRemap.end()) {
                                rj.replace(p + 1u, q - (p + 1u), it->second);
                            }
                        }
                    }
                }
            }
            return rj;
        }
        return remapGuidHexInText(std::move(rj), hexGuidRemap);
    };

    std::vector<EntityId> created;
    created.reserve(entries_.size());

    for (const auto& orig : entries_) {
        EntitySnapshot copy = orig;
        copy.guid = guidRemap[orig.guid];
        copy.siblingOrder = kInvalidSiblingOrder;
        if (orig.parentGuid.isValid()) {
            if (auto it = guidRemap.find(orig.parentGuid); it != guidRemap.end()) {
                copy.parentGuid = it->second;
            } else {
                copy.parentGuid = Guid128{};
            }
        } else if (unitePasteParentGuid.isValid()) {
            copy.parentGuid = unitePasteParentGuid;
            if (!uniteParentIsCloner) {
                copy.local = SceneFrame::fromMm(Mat4d::mulAffine(invUniteParentWorld, orig.local.millimetres()));
            }
        }
        // Remap internal object references (Instance, Target, Surface Cloner, AuthorData) via object-only guidRemap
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
        if (copy.hasAuthorData) {
            for (auto& [rid, rec] : copy.authorEnvelope.records) {
                (void)rid;
                for (auto& rj : rec.refsJson) rj = remapAuthorRefEntry(std::move(rj));
                if (!rec.refsJson.empty()) rec.rawRefsValue.clear();
            }
        }
        // Remap frozen material IDs and regenerate fresh unique MaterialFaceTag::tagUid values!
        if (copy.materialId != kInvalidU32) {
            if (auto mit = matIdRemap.find(copy.materialId); mit != matIdRemap.end()) {
                copy.materialId = mit->second;
                if (copy.materialId < scene.materials().size()) {
                    copy.colorRgba8 = scene.materials()[copy.materialId].previewRgba8();
                }
            }
        }
        for (auto& tg : copy.materialTags) {
            tg.tagUid = scene.allocateFreshGuid();
            if (auto mit = matIdRemap.find(tg.materialId); mit != matIdRemap.end()) {
                tg.materialId = mit->second;
            }
        }
        if (copy.hasMorphTag && !copy.morphTag.uid.empty()) {
            copy.morphTag.uid = scene.allocateFreshGuid().toHex();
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
            if (const auto it = environmentPathRemap.find(copy.cameraParams.envImagePath); it != environmentPathRemap.end()) {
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
            } else {
                const u32 clonedIdx = scene.cloneMeshIndex(copy.meshIndex);
                if (clonedIdx != kInvalidU32) copy.meshIndex = clonedIdx;
            }
        }
        copy.flags &= static_cast<u8>(~(kEntitySelected | kEntityHovered));
        // Enforce Camera mutual-exclusivity on Paste (C-50): at most 1 enabled Camera in scene!
        if (copy.kind == EntityKind::Camera && (copy.flags & kEntityEnabled) != 0u) {
            bool hasEnabledCam = false;
            for (u32 ci = 0; ci < scene.count(); ++ci) {
                if (scene.kinds()[ci] == EntityKind::Camera && (scene.flags()[ci] & kEntityEnabled) != 0u) {
                    hasEnabledCam = true;
                    break;
                }
            }
            if (hasEnabledCam) copy.flags &= static_cast<u8>(~kEntityEnabled);
        }
        const EntityId nid = scene.restoreEntitySnapshot(copy);
        if (nid.isValid()) {
            created.push_back(nid);
            if (!orig.parentGuid.isValid()) newRoots.push_back(nid);
            if (recordUndo) {
                hist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(nid)});
            }
        }
    }

    // Clone transitive root authorData closure with fresh root IDs and remapped object references
    if (!frozenRootAuthorRecords_.empty()) {
        const AuthorEnvelope* curRoot = scene.authorData().find(Guid128{});
        const bool hadBeforeRoot = (curRoot != nullptr);
        const AuthorEnvelope beforeRootEnv = hadBeforeRoot ? *curRoot : AuthorEnvelope{};
        bool anyRootAdded = false;
        for (const auto& rec : frozenRootAuthorRecords_) {
            AuthorRecord cloned = rec;
            cloned.id = rootIdRemap.at(rec.id);
            for (auto& rj : cloned.refsJson) rj = remapAuthorRefEntry(std::move(rj));
            if (!cloned.refsJson.empty()) cloned.rawRefsValue.clear();
            std::string err;
            if (scene.authorData().replace(Guid128{}, cloned, std::nullopt, &err)) {
                anyRootAdded = true;
            }
        }
        if (recordUndo && anyRootAdded) {
            const AuthorEnvelope afterRootEnv = *scene.authorData().find(Guid128{});
            HistoryCustomOp adOp{};
            adOp.approxBytes = 256u + store_detail::authorEnvelopeHeapBytes(beforeRootEnv) +
                               store_detail::authorEnvelopeHeapBytes(afterRootEnv);
            adOp.sceneUndoFn = [hadBeforeRoot, beforeRootEnv](SceneStore& self) {
                if (hadBeforeRoot) self.authorData().restoreEnvelope(Guid128{}, beforeRootEnv);
                else self.authorData().eraseOwner(Guid128{});
            };
            adOp.sceneRedoFn = [afterRootEnv](SceneStore& self) {
                self.authorData().restoreEnvelope(Guid128{}, afterRootEnv);
            };
            hist.ops.push_back(std::move(adOp));
        }
    }

    if (!newRoots.empty()) {
        scene.setSelection(newRoots);
    }
    if (recordUndo && !hist.ops.empty()) {
        std::vector<Guid128> afterSelGuids;
        for (EntityId sid : newRoots) {
            if (scene.isAlive(sid)) afterSelGuids.push_back(scene.guids()[scene.toDense(sid)]);
        }
        HistoryCustomOp selOp{};
        selOp.approxBytes = (beforeSelGuids.size() + afterSelGuids.size()) * sizeof(Guid128) + 64u;
        selOp.sceneUndoFn = [beforeSelGuids](SceneStore& self) {
            std::vector<EntityId> ids;
            for (const Guid128& g : beforeSelGuids) {
                const EntityId eid = self.findByGuid(g);
                if (eid.isValid() && self.isAlive(eid)) ids.push_back(eid);
            }
            self.setSelection(ids);
        };
        selOp.sceneRedoFn = [afterSelGuids](SceneStore& self) {
            std::vector<EntityId> ids;
            for (const Guid128& g : afterSelGuids) {
                const EntityId eid = self.findByGuid(g);
                if (eid.isValid() && self.isAlive(eid)) ids.push_back(eid);
            }
            self.setSelection(ids);
        };
        hist.ops.push_back(std::move(selOp));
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
    groupPivots_.reserve(cap);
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
    groupPivots_.clear();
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
    extrudeDefaultPivotSet_.clear();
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
    booleanEvalReports_.clear();
    opaqueObjectParams_.clear();
    doc_.reset();
    authorData_.clear();
    fields_.clear();
    programs_.clear();
    unknownHashRecords_.clear();
    savedShadingMode_ = 2u; // Solid+Isoparms default
    savedViewShadings_ = {2u, 4u, 4u, 4u};
    savedDisplayUnit_ = 2u; // Millimeters default
    savedActiveViewIndex_ = 0u;
    savedSingleView_ = true;
    savedRescaleUnit_ = 2u;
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
    depthOrder_.clear();
    levelOffsets_.clear();
    childOffsets_.clear();
    childSlots_.clear();
    childIndexRevision_ = 0;
    hierarchyWork_.clear();
    dirtyTransformList_.clear();
    dirtyGpuList_.clear();
    guidMap_.clear();
    clearMaterials();
    clearHistory();
    primarySelected_ = EntityId::invalid();
    hovered_ = EntityId::invalid();
    selectedCount_ = 0;
    selectedList_.clear();
    ++selectionRevision_;
    isolated_ = false;
    isolatedEntityGuids_.clear();
    depthOrderDirty_ = true;
    allTransformsDirty_ = true;
    fullGpuUploadPending_ = true;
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
    const std::string& path = textureAssets_[assetIdx].path;
    if (!path.empty()) {
        for (const auto& [rawId, cam] : cameraParams_) {
            (void)rawId;
            if (cam.environment == "image" && cam.envImagePath == path) return true;
        }
    }
    return false;
}

void SceneStore::setTextureCardHidden(Guid128 guid, bool hidden) {
    if (!guid.isValid()) return;
    if (hidden) hiddenTextureCards_.insert(guid);
    else hiddenTextureCards_.erase(guid);
    ++materialRevision_;
}

u32 SceneStore::findTextureAssetByGuid(Guid128 guid) const {
    auto it = assetGuidMap_.find(guid);
    return it != assetGuidMap_.end() ? it->second : kInvalidU32;
}

u32 SceneStore::ensureDefaultMaterial() {
    if (isDefaultMaterial(0u)) return 0u;
    MaterialRecord def{};
    def.uid  = allocateFreshGuid();
    def.name = "Default";
    def.h = 0.0; def.s = 0.0; def.l = 50.0;
    def.emm = 0.0; def.rough = 50.0; def.metal = 0.0;
    def.opac = 0.0; def.bump = 0.0;
    def.ior = 1.5; def.sss = 0.0; def.sssRadius = 1.0;

    if (materials_.empty()) {
        const u32 id = addMaterial(std::move(def));
        generatedDefaultMaterial_ = materials_[id].uid;
        return id;
    }

    materials_.insert(materials_.begin(), std::move(def));
    generatedDefaultMaterial_ = materials_.front().uid;
    materialGuidMap_.clear();
    for (u32 i = 0; i < static_cast<u32>(materials_.size()); ++i) {
        materialGuidMap_[materials_[i].uid] = i;
    }
    for (u32 i = 0; i < count(); ++i) {
        if (materialIds_[i] != kInvalidU32) {
            ++materialIds_[i];
            markDirtySlot(i);
        }
    }
    for (auto& [rawId, tags] : materialTags_) {
        (void)rawId;
        for (auto& tg : tags) {
            if (tg.materialId != kInvalidU32) ++tg.materialId;
        }
    }
    for (auto& [rawId, bind] : plantMatBindings_) {
        (void)rawId;
        if (bind.barkMatId != kInvalidU32) ++bind.barkMatId;
        if (bind.foliageMatId != kInvalidU32) ++bind.foliageMatId;
    }
    if (canonicalMeshesMut_) {
        for (auto& m : *canonicalMeshesMut_) {
            for (u32& gMid : m.materialPalette) {
                if (gMid != kInvalidU32) ++gMid;
            }
        }
    }
    fullGpuUploadPending_ = true;
    ++materialRevision_;
    ++meshPaletteRevision_;
    return 0u;
}

bool SceneStore::hasUnusedHierarchyDefault() const {
    if (!generatedDefaultMaterial_.isValid() || materials_.empty()) return false;
    const auto& first = materials_.front();
    if (first.uid != generatedDefaultMaterial_ || first.name != "Default") return false;

    // Mesh palettes and generator slots can use implicit library entries.
    // Only groups and Targets have no implicit geometry bindings here.
    if (!plantMatBindings_.empty()) return false;
    for (const auto& entry : materialTags_) {
        for (const auto& tag : entry.second) if (tag.materialId == 0u) return false;
    }
    for (size_t i = 0; i < kinds_.size(); ++i) {
        if ((kinds_[i] != EntityKind::Group && kinds_[i] != EntityKind::Target) ||
            meshIndices_[i] != kInvalidU32 || materialIds_[i] == 0u) return false;
    }
    const MaterialRecord defaults{};
    return first.toParamsArray() == defaults.toParamsArray() &&
           first.mapAssets == defaults.mapAssets && first.mapGuids == defaults.mapGuids;
}

u32 SceneStore::addMaterial(MaterialRecord mat) {
    captureMaterialTextureGuids(mat);
    if (!mat.uid.isValid()) {
        mat.uid = allocateFreshGuid();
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

u32 SceneStore::duplicateMaterialWithUndo(u32 materialId) {
    if (materialId >= materials_.size()) return kInvalidU32;
    MaterialRecord copy = materials_[materialId];
    copy.uid  = Guid128{};
    copy.name = copy.name + " Copy";
    return addMaterialWithUndo(std::move(copy));
}

bool SceneStore::renameMaterialWithUndo(u32 materialId, std::string newName) {
    if (materialId >= materials_.size() || newName.empty()) return false;
    if (isDefaultMaterial(materialId)) return false;
    if (materials_[materialId].name == newName) return false;
    const MaterialRecord before = materials_[materialId];
    MaterialRecord after = before;
    after.name = std::move(newName);
    updateMaterialWithUndo(materialId, before, after);
    return true;
}

bool SceneStore::setMaterialMapAssetWithUndo(u32 materialId, u32 mapSlot, u32 assetIdx) {
    if (materialId >= materials_.size() || isDefaultMaterial(materialId) || mapSlot >= kMapSlotCount || assetIdx >= textureAssets_.size()) return false;
    const MaterialRecord before = materials_[materialId];
    MaterialRecord after = before;
    const bool unpackingMr = (mapSlot == kMapRough || mapSlot == kMapMetal) && before.mapAssets[kMapMetalRough] != kInvalidU32;
    if (!unpackingMr &&
        before.mapAssets[mapSlot] == assetIdx &&
        before.mapGuids[mapSlot] == textureAssets_[assetIdx].uid) {
        return true;
    }
    if (unpackingMr) {
        const u32 mrIdx = before.mapAssets[kMapMetalRough];
        const Guid128 mrGuid = (mrIdx < textureAssets_.size()) ? textureAssets_[mrIdx].uid : before.mapGuids[kMapMetalRough];
        if (after.mapAssets[kMapRough] == kInvalidU32) {
            after.mapAssets[kMapRough] = mrIdx;
            after.mapGuids[kMapRough]  = mrGuid;
            after.roughChannel         = 1u;
        }
        if (after.mapAssets[kMapMetal] == kInvalidU32) {
            after.mapAssets[kMapMetal] = mrIdx;
            after.mapGuids[kMapMetal]  = mrGuid;
            after.metalChannel         = 2u;
        }
        after.mapAssets[kMapMetalRough] = kInvalidU32;
        after.mapGuids[kMapMetalRough]  = Guid128{};
    }
    if (mapSlot == kMapNormal && before.mapAssets[kMapNormal] == kInvalidU32 && before.bump <= 0.0) {
        after.bump = 100.0;
    }
    after.mapAssets[mapSlot] = assetIdx;
    after.mapGuids[mapSlot]  = textureAssets_[assetIdx].uid;
    const Guid128 assignedGuid = textureAssets_[assetIdx].uid;
    const bool wasHidden = assignedGuid.isValid() && hiddenTextureCards_.contains(assignedGuid);
    if (wasHidden) hiddenTextureCards_.erase(assignedGuid);

    ScopedHistoryReplay pendingHistory(historyReplay_);
    updateMaterial(materialId, after);
    HistoryEntry h{};
    h.label = "Assign Texture Map";
    h.ops.push_back(HistoryMaterialOp{materialId, false, before, materials_[materialId]});
    if (wasHidden) {
        HistoryCustomOp visOp{};
        visOp.approxBytes = 64u;
        visOp.sceneUndoFn = [assignedGuid](SceneStore& self) { self.hiddenTextureCards_.insert(assignedGuid); ++self.materialRevision_; };
        visOp.sceneRedoFn = [assignedGuid](SceneStore& self) { self.hiddenTextureCards_.erase(assignedGuid); ++self.materialRevision_; };
        h.ops.push_back(std::move(visOp));
    }
    commitHistory(std::move(h));
    return true;
}

bool SceneStore::clearMaterialMapWithUndo(u32 materialId, u32 mapSlot) {
    if (materialId >= materials_.size() || isDefaultMaterial(materialId) || mapSlot >= kMapSlotCount) return false;
    const MaterialRecord before = materials_[materialId];
    const bool backedByMr = (mapSlot == kMapRough || mapSlot == kMapMetal) &&
                            before.mapAssets[mapSlot] == kInvalidU32 &&
                            before.mapAssets[kMapMetalRough] != kInvalidU32;
    if (before.mapAssets[mapSlot] == kInvalidU32 && !backedByMr) return false;

    MaterialRecord after = before;
    std::vector<u32> clearedAssets;
    auto noteCleared = [&](u32 ai) {
        if (ai < textureAssets_.size() &&
            std::find(clearedAssets.begin(), clearedAssets.end(), ai) == clearedAssets.end()) {
            clearedAssets.push_back(ai);
        }
    };

    if ((mapSlot == kMapRough || mapSlot == kMapMetal) && before.mapAssets[kMapMetalRough] != kInvalidU32) {
        const u32 mrIdx = before.mapAssets[kMapMetalRough];
        const Guid128 mrGuid = (mrIdx < textureAssets_.size()) ? textureAssets_[mrIdx].uid : before.mapGuids[kMapMetalRough];
        noteCleared(mrIdx);
        if (after.mapAssets[kMapRough] == kInvalidU32) {
            after.mapAssets[kMapRough] = mrIdx;
            after.mapGuids[kMapRough]  = mrGuid;
            after.roughChannel         = 1u;
        }
        if (after.mapAssets[kMapMetal] == kInvalidU32) {
            after.mapAssets[kMapMetal] = mrIdx;
            after.mapGuids[kMapMetal]  = mrGuid;
            after.metalChannel         = 2u;
        }
        after.mapAssets[kMapMetalRough] = kInvalidU32;
        after.mapGuids[kMapMetalRough]  = Guid128{};
    }

    const bool sharedColorAlpha =
        before.mapAssets[kMapColor] != kInvalidU32 &&
        before.mapAssets[kMapOpacity] == before.mapAssets[kMapColor] &&
        before.opacityChannel == 3u;
    noteCleared(after.mapAssets[mapSlot]);
    after.mapAssets[mapSlot] = kInvalidU32;
    after.mapGuids[mapSlot]  = Guid128{};

    if (mapSlot == kMapOpacity && sharedColorAlpha) {
        after.alphaMode = 1u; // Explicit clear of shared color alpha keeps color RGB opaque.
    } else if (mapSlot == kMapColor && sharedColorAlpha) {
        noteCleared(after.mapAssets[kMapOpacity]);
        after.mapAssets[kMapOpacity] = kInvalidU32;
        after.mapGuids[kMapOpacity]  = Guid128{};
    }

    ScopedHistoryReplay pendingHistory(historyReplay_);
    updateMaterial(materialId, after);

    // Hide any texture card whose LAST live reference was explicitly cleared (restorable via Undo!).
    std::vector<Guid128> newlyHidden;
    for (u32 ai : clearedAssets) {
        if (ai < textureAssets_.size() && !isTextureReferencedLive(ai)) {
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
        HistoryCustomOp visOp{};
        visOp.approxBytes = 64u + vectorHeapBytes(newlyHidden);
        visOp.textureLeases = newlyHidden;
        visOp.sceneUndoFn = [newlyHidden](SceneStore& self) {
            for (const Guid128& g : newlyHidden) self.hiddenTextureCards_.erase(g);
            ++self.materialRevision_;
        };
        visOp.sceneRedoFn = [newlyHidden](SceneStore& self) {
            for (const Guid128& g : newlyHidden) self.hiddenTextureCards_.insert(g);
            ++self.materialRevision_;
        };
        h.ops.push_back(std::move(visOp));
    }
    commitHistory(std::move(h));
    return true;
}

bool SceneStore::setMaterialMapChannelWithUndo(u32 materialId, u32 mapSlot, u8 channel) {
    if (materialId >= materials_.size() || isDefaultMaterial(materialId)) return false;
    if (channel > 4u) return false;
    const MaterialRecord before = materials_[materialId];
    MaterialRecord after = before;
    bool changed = false;
    if (mapSlot == kMapOpacity && after.opacityChannel != channel) { after.opacityChannel = channel; changed = true; }
    else if (mapSlot == kMapRough && after.roughChannel != channel) { after.roughChannel = channel; changed = true; }
    else if (mapSlot == kMapMetal && after.metalChannel != channel) { after.metalChannel = channel; changed = true; }
    else if (mapSlot == kMapAo && after.aoChannel != channel) { after.aoChannel = channel; changed = true; }
    if (!changed) return false;
    updateMaterialWithUndo(materialId, before, after);
    return true;
}


u32 SceneStore::findIdenticalMaterial(u32 matId, bool includeDefault) const {
    if (matId >= materials_.size()) return kInvalidU32;
    const u32 start = includeDefault ? 0u : 1u;
    for (u32 i = start; i < materials_.size(); ++i) {
        if (i == matId) continue;
        if (materialRecordsEquivalent(materials_[i], materials_[matId])) return i;
    }
    return kInvalidU32;
}

u32 SceneStore::countMaterialUsers(u32 matId) const {
    if (matId >= materials_.size()) return 0u;
    u32 users = 0u;
    for (u32 i = 0; i < count(); ++i) {
        if (materialIds_[i] == matId) ++users;
    }
    for (const auto& [rawId, tags] : materialTags_) {
        for (const auto& tg : tags) {
            if (tg.materialId == matId) ++users;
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

    const bool mustSplitDefault = isDefaultMaterial(matId);
    const u32  totalUsers       = countMaterialUsers(matId);
    const bool sharedWithOthers = !validTargets.empty() && (totalUsers > static_cast<u32>(validTargets.size()));
    if (!mustSplitDefault && !sharedWithOthers) return kInvalidU32;

    MaterialRecord cloned = materials_[matId];
    cloned.uid  = Guid128{};
    cloned.name = "mat" + std::to_string(materials_.size());
    const u32 tempId = addMaterial(std::move(cloned));

    for (EntityId eid : validTargets) {
        const u32 sl = handles_.toDense(eid);
        outBeforeAssigns.emplace_back(eid, materialIds_[sl]);
        materialIds_[sl] = tempId;
        markDirtySlot(sl);
    }
    if (!outBeforeAssigns.empty()) fullGpuUploadPending_ = true;
    ++materialRevision_;
    return tempId;
}

void SceneStore::rollbackAutoSplitMaterialEdit(u32 tempMatId,
                                               std::span<const std::pair<EntityId, u32>> beforeAssigns) {
    for (const auto& [eid, prevMat] : beforeAssigns) {
        if (!isAlive(eid)) continue;
        const u32 sl = handles_.toDense(eid);
        materialIds_[sl] = prevMat;
        markDirtySlot(sl);
    }
    if (tempMatId < materials_.size() && !isDefaultMaterial(tempMatId)) {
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
                                            std::span<const std::pair<EntityId, u32>> beforeAssigns) {
    if (tempMatId >= materials_.size()) return origMatId;

    // Auto-rejoin if edited material matches an existing material (including Default or origMatId!)
    const u32 matchId = findIdenticalMaterial(tempMatId, true);
    if (matchId != kInvalidU32) {
        const u32 finalId = (matchId > tempMatId) ? (matchId - 1u) : matchId;
        rollbackAutoSplitMaterialEdit(tempMatId, beforeAssigns);
        if (finalId != origMatId && !beforeAssigns.empty()) {
            std::vector<EntityId> targets;
            targets.reserve(beforeAssigns.size());
            for (const auto& [eid, pm] : beforeAssigns) targets.push_back(eid);
            setEntityMaterialWithUndo(targets, finalId);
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

    HistoryCustomOp cop{};
    cop.approxBytes = sizeof(MaterialRecord) * 2u + stringHeapBytes(finalMat.name) +
                      beforeGuidAssigns.size() * sizeof(decltype(beforeGuidAssigns)::value_type) * 2u + 128u;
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
    cop.sceneRedoFn = [tempMatId, finalMat, beforeGuidAssigns](SceneStore& self) {
        const u32 insertIdx = std::min<u32>(tempMatId, static_cast<u32>(self.materials_.size()));
        MaterialRecord restored = finalMat;
        self.resolveMaterialTextureGuids(restored);
        self.materials_.insert(self.materials_.begin() + insertIdx, std::move(restored));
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
            if (eid.isValid()) {
                const u32 sl = self.handles_.toDense(eid);
                self.materialIds_[sl] = insertIdx;
                self.markDirtySlot(sl);
            }
        }
        self.fullGpuUploadPending_ = true;
        ++self.materialRevision_;
    };
    commitHistory(HistoryEntry{"Split & Edit Material", {std::move(cop)}});
    return tempMatId;
}

u32 SceneStore::deduplicateMaterialIfIdenticalWithUndo(u32 matId) {
    if (matId >= materials_.size() || isDefaultMaterial(matId)) return matId;
    const u32 matchId = findIdenticalMaterial(matId, true);
    if (matchId == kInvalidU32) return matId;

    const u32 finalId = (matchId > matId) ? (matchId - 1u) : matchId;
    auto beforeMats = materials_;
    for (auto& material : beforeMats) captureMaterialTextureGuids(material);
    std::vector<std::pair<Guid128, u32>> beforeAssigns;
    beforeAssigns.reserve(count());
    for (u32 i = 0; i < count(); ++i) {
        if (materialIds_[i] != kInvalidU32) beforeAssigns.emplace_back(guids_[i], materialIds_[i]);
    }
    std::vector<std::pair<Guid128, std::vector<MaterialFaceTag>>> beforeFaceTags;
    beforeFaceTags.reserve(materialTags_.size());
    for (const auto& [rawId, tags] : materialTags_) {
        const EntityId eid{rawId};
        if (isAlive(eid)) beforeFaceTags.emplace_back(guids_[handles_.toDense(eid)], tags);
    }
    std::vector<std::pair<Guid128, PlantMaterialBinding>> beforePlantBinds;
    beforePlantBinds.reserve(plantMatBindings_.size());
    for (const auto& [rawId, bind] : plantMatBindings_) {
        const EntityId eid{rawId};
        if (isAlive(eid)) beforePlantBinds.emplace_back(guids_[handles_.toDense(eid)], bind);
    }
    std::vector<std::pair<u32, std::vector<u32>>> beforeMeshPalettes;
    if (canonicalMeshesMut_) {
        for (u32 mi = 0; mi < static_cast<u32>(canonicalMeshesMut_->size()); ++mi) {
            if (!(*canonicalMeshesMut_)[mi].materialPalette.empty()) {
                beforeMeshPalettes.emplace_back(mi, (*canonicalMeshesMut_)[mi].materialPalette);
            }
        }
    }

    auto applyMerge = [this](u32 removeIdx, u32 targetAfterRemove) {
        if (removeIdx >= materials_.size()) return;
        materials_.erase(materials_.begin() + removeIdx);
        materialGuidMap_.clear();
        for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
        auto remapIdx = [&](u32 mid) -> u32 {
            if (mid == kInvalidU32) return kInvalidU32;
            if (mid == removeIdx) return targetAfterRemove;
            return (mid > removeIdx) ? (mid - 1u) : mid;
        };
        for (u32 i = 0; i < count(); ++i) {
            const u32 nm = remapIdx(materialIds_[i]);
            if (nm != materialIds_[i]) {
                materialIds_[i] = nm;
                markDirtySlot(i);
            }
        }
        for (auto& [rawId, tags] : materialTags_) {
            (void)rawId;
            for (auto& tg : tags) tg.materialId = remapIdx(tg.materialId);
        }
        for (auto& [rawId, bind] : plantMatBindings_) {
            (void)rawId;
            bind.barkMatId    = remapIdx(bind.barkMatId);
            bind.foliageMatId = remapIdx(bind.foliageMatId);
        }
        if (canonicalMeshesMut_) {
            bool palMod = false;
            for (auto& m : *canonicalMeshesMut_) {
                for (u32& gMid : m.materialPalette) {
                    const u32 nm = remapIdx(gMid);
                    if (nm != gMid) { gMid = nm; palMod = true; }
                }
            }
            if (palMod) ++meshPaletteRevision_;
        }
        fullGpuUploadPending_ = true;
        ++materialRevision_;
    };

    applyMerge(matId, finalId);
    HistoryCustomOp cop{};
    cop.approxBytes = vectorHeapBytes(beforeMats) + vectorHeapBytes(beforeAssigns) +
                      vectorHeapBytes(beforeFaceTags) + vectorHeapBytes(beforePlantBinds) + 256u;
    for (const auto& m : beforeMats) cop.approxBytes += stringHeapBytes(m.name);
    for (const auto& [g, tags] : beforeFaceTags) {
        (void)g;
        cop.approxBytes += vectorHeapBytes(tags);
        for (const auto& tag : tags) cop.approxBytes += vectorHeapBytes(tag.faceIndices) + vectorHeapBytes(tag.cellIndices);
    }
    cop.textureLeases = materialTextureLeases(beforeMats);
    cop.sceneUndoFn = [beforeMats = std::move(beforeMats), beforeAssigns = std::move(beforeAssigns),
                       beforeFaceTags = std::move(beforeFaceTags), beforePlantBinds = std::move(beforePlantBinds),
                       beforeMeshPalettes = std::move(beforeMeshPalettes)](SceneStore& self) {
        const auto extRemap = self.replaceMaterialsPreservingExternal(beforeMats);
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
        for (const auto& [g, mid] : beforeAssigns) {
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
        for (const auto& [g, tags] : beforeFaceTags) {
            if (EntityId eid = self.findByGuid(g); eid.isValid()) self.materialTags_[eid.raw] = tags;
        }
        for (auto& [rawId, tags] : extFaceTags) {
            auto& dst = self.materialTags_[rawId];
            dst.insert(dst.end(), std::make_move_iterator(tags.begin()), std::make_move_iterator(tags.end()));
        }
        self.plantMatBindings_.clear();
        for (const auto& [g, bind] : beforePlantBinds) {
            if (EntityId eid = self.findByGuid(g); eid.isValid()) self.plantMatBindings_[eid.raw] = bind;
        }
        std::unordered_set<u32> restoredMeshes;
        if (self.canonicalMeshesMut_ && !beforeMeshPalettes.empty()) {
            for (const auto& [mi, pal] : beforeMeshPalettes) {
                if (mi < self.canonicalMeshesMut_->size()) {
                    (*self.canonicalMeshesMut_)[mi].materialPalette = pal;
                    restoredMeshes.insert(mi);
                }
            }
            ++self.meshPaletteRevision_;
        }
        if (!extRemap.empty()) self.remapExternalMaterialReferences(extRemap, &restoredMeshes);
        self.fullGpuUploadPending_ = true;
        ++self.materialRevision_;
    };
    cop.sceneRedoFn = [matId, finalId](SceneStore& self) {
        if (matId >= self.materials_.size()) return;
        self.materials_.erase(self.materials_.begin() + matId);
        self.materialGuidMap_.clear();
        for (u32 i = 0; i < self.materials_.size(); ++i) self.materialGuidMap_[self.materials_[i].uid] = i;
        auto remapIdx = [&](u32 mid) -> u32 {
            if (mid == kInvalidU32) return kInvalidU32;
            if (mid == matId) return finalId;
            return (mid > matId) ? (mid - 1u) : mid;
        };
        for (u32 i = 0; i < self.count(); ++i) {
            const u32 nm = remapIdx(self.materialIds_[i]);
            if (nm != self.materialIds_[i]) { self.materialIds_[i] = nm; self.markDirtySlot(i); }
        }
        for (auto& [rawId, tags] : self.materialTags_) {
            (void)rawId;
            for (auto& tg : tags) tg.materialId = remapIdx(tg.materialId);
        }
        for (auto& [rawId, bind] : self.plantMatBindings_) {
            (void)rawId;
            bind.barkMatId    = remapIdx(bind.barkMatId);
            bind.foliageMatId = remapIdx(bind.foliageMatId);
        }
        if (self.canonicalMeshesMut_) {
            bool palMod = false;
            for (auto& m : *self.canonicalMeshesMut_) {
                for (u32& gMid : m.materialPalette) {
                    const u32 nm = remapIdx(gMid);
                    if (nm != gMid) { gMid = nm; palMod = true; }
                }
            }
            if (palMod) ++self.meshPaletteRevision_;
        }
        self.fullGpuUploadPending_ = true;
        ++self.materialRevision_;
    };
    commitHistory(HistoryEntry{"Auto-Rejoin Material", {std::move(cop)}});
    return finalId;
}

bool SceneStore::deleteMaterialsBatchWithUndo(std::span<const u32> materialIds) {
    std::vector<u32> sorted;
    sorted.reserve(materialIds.size());
    for (u32 mid : materialIds) {
        if (mid < materials_.size() && !isDefaultMaterial(mid)) sorted.push_back(mid);
    }
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
    if (sorted.empty() || sorted.size() >= materials_.size()) return false;

    const u32 origCount = static_cast<u32>(materials_.size());
    std::vector<bool> removing(origCount, false);
    for (u32 mid : sorted) removing[mid] = true;

    std::vector<u32> remap(origCount, kInvalidU32);
    std::vector<MaterialRecord> afterMats;
    afterMats.reserve(origCount - sorted.size());
    for (u32 i = 0; i < origCount; ++i) {
        if (!removing[i]) {
            remap[i] = static_cast<u32>(afterMats.size());
            afterMats.push_back(materials_[i]);
        }
    }
    for (auto& m : afterMats) captureMaterialTextureGuids(m);

    auto beforeMats = materials_;
    for (auto& m : beforeMats) captureMaterialTextureGuids(m);
    std::vector<std::pair<Guid128, u32>> beforeAssigns;
    beforeAssigns.reserve(count());
    for (u32 i = 0; i < count(); ++i) {
        if (materialIds_[i] != kInvalidU32) beforeAssigns.emplace_back(guids_[i], materialIds_[i]);
    }
    std::vector<std::pair<Guid128, std::vector<MaterialFaceTag>>> beforeFaceTags;
    beforeFaceTags.reserve(materialTags_.size());
    for (const auto& [rawId, tags] : materialTags_) {
        const EntityId eid{rawId};
        if (isAlive(eid)) beforeFaceTags.emplace_back(guids_[handles_.toDense(eid)], tags);
    }
    std::vector<std::pair<Guid128, PlantMaterialBinding>> beforePlantBinds;
    beforePlantBinds.reserve(plantMatBindings_.size());
    for (const auto& [rawId, bind] : plantMatBindings_) {
        const EntityId eid{rawId};
        if (isAlive(eid)) beforePlantBinds.emplace_back(guids_[handles_.toDense(eid)], bind);
    }
    std::vector<std::pair<u32, std::vector<u32>>> beforeMeshPalettes;
    std::vector<std::pair<u32, std::vector<u16>>> beforeMeshTris;
    if (canonicalMeshesMut_) {
        for (u32 mi = 0; mi < static_cast<u32>(canonicalMeshesMut_->size()); ++mi) {
            if (!(*canonicalMeshesMut_)[mi].materialPalette.empty()) {
                beforeMeshPalettes.emplace_back(mi, (*canonicalMeshesMut_)[mi].materialPalette);
                beforeMeshTris.emplace_back(mi, (*canonicalMeshesMut_)[mi].triMaterialIds);
            }
        }
    }

    auto applyBatch = [this](const std::vector<MaterialRecord>& nextMats, const std::vector<u32>& idxRemap) {
        materials_ = nextMats;
        for (auto& m : materials_) resolveMaterialTextureGuids(m);
        materialGuidMap_.clear();
        for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
        for (u32 i = 0; i < count(); ++i) {
            if (materialIds_[i] < idxRemap.size()) {
                materialIds_[i] = idxRemap[materialIds_[i]];
                markDirtySlot(i);
            }
        }
        for (auto it = materialTags_.begin(); it != materialTags_.end();) {
            auto& tags = it->second;
            for (auto tit = tags.begin(); tit != tags.end();) {
                if (tit->materialId < idxRemap.size() && idxRemap[tit->materialId] == kInvalidU32) {
                    tit = tags.erase(tit);
                } else {
                    if (tit->materialId < idxRemap.size()) tit->materialId = idxRemap[tit->materialId];
                    ++tit;
                }
            }
            if (tags.empty()) it = materialTags_.erase(it);
            else ++it;
        }
        for (auto& [rawId, bind] : plantMatBindings_) {
            (void)rawId;
            if (bind.barkMatId < idxRemap.size()) {
                bind.barkMatId = (idxRemap[bind.barkMatId] == kInvalidU32) ? 0u : idxRemap[bind.barkMatId];
            }
            if (bind.foliageMatId < idxRemap.size()) {
                bind.foliageMatId = (idxRemap[bind.foliageMatId] == kInvalidU32) ? 0u : idxRemap[bind.foliageMatId];
            }
        }
        if (canonicalMeshesMut_) {
            bool palMod = false;
            for (auto& m : *canonicalMeshesMut_) {
                if (store_detail::remapOrCompactMeshPalette(m, [&](u32 oldM) {
                        return (oldM < idxRemap.size()) ? idxRemap[oldM] : oldM;
                    })) {
                    palMod = true;
                }
            }
            if (palMod) ++meshPaletteRevision_;
        }
        fullGpuUploadPending_ = true;
        ++materialRevision_;
    };

    applyBatch(afterMats, remap);

    HistoryCustomOp cop{};
    cop.approxBytes = vectorHeapBytes(beforeMats) + vectorHeapBytes(afterMats) + vectorHeapBytes(beforeAssigns) +
                      vectorHeapBytes(beforeFaceTags) + vectorHeapBytes(beforePlantBinds) + 256u;
    for (const auto& m : beforeMats) cop.approxBytes += stringHeapBytes(m.name);
    for (const auto& [g, tags] : beforeFaceTags) {
        (void)g;
        cop.approxBytes += vectorHeapBytes(tags);
        for (const auto& tag : tags) cop.approxBytes += vectorHeapBytes(tag.faceIndices) + vectorHeapBytes(tag.cellIndices);
    }
    cop.textureLeases = materialTextureLeases(beforeMats);
    cop.sceneUndoFn = [beforeMats = std::move(beforeMats), beforeAssigns = std::move(beforeAssigns),
                       beforeFaceTags = std::move(beforeFaceTags), beforePlantBinds = std::move(beforePlantBinds),
                       beforeMeshPalettes = std::move(beforeMeshPalettes), beforeMeshTris = std::move(beforeMeshTris)](SceneStore& self) {
        std::vector<Guid128> prevMatUids;
        prevMatUids.reserve(self.materials_.size());
        for (const auto& m : self.materials_) prevMatUids.push_back(m.uid);
        const auto extRemap = self.replaceMaterialsPreservingExternal(beforeMats);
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
        for (const auto& [g, mid] : beforeAssigns) {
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
        for (const auto& [g, tags] : beforeFaceTags) {
            if (EntityId eid = self.findByGuid(g); eid.isValid()) self.materialTags_[eid.raw] = tags;
        }
        for (auto& [rawId, tags] : extFaceTags) {
            auto& dst = self.materialTags_[rawId];
            dst.insert(dst.end(), std::make_move_iterator(tags.begin()), std::make_move_iterator(tags.end()));
        }
        self.plantMatBindings_.clear();
        for (const auto& [g, bind] : beforePlantBinds) {
            if (EntityId eid = self.findByGuid(g); eid.isValid()) self.plantMatBindings_[eid.raw] = bind;
        }
        std::unordered_set<u32> restoredMeshes;
        if (self.canonicalMeshesMut_) {
            bool palChanged = false;
            for (size_t k = 0; k < beforeMeshPalettes.size(); ++k) {
                const u32 mi = beforeMeshPalettes[k].first;
                if (mi < self.canonicalMeshesMut_->size()) {
                    (*self.canonicalMeshesMut_)[mi].materialPalette = beforeMeshPalettes[k].second;
                    (*self.canonicalMeshesMut_)[mi].triMaterialIds  = beforeMeshTris[k].second;
                    restoredMeshes.insert(mi);
                    palChanged = true;
                }
            }
            // Also remap any meshes allocated AFTER the delete (e.g. COW/Plant rebuild) by material UID (C59-03).
            for (u32 mi = 0; mi < static_cast<u32>(self.canonicalMeshesMut_->size()); ++mi) {
                if (restoredMeshes.contains(mi)) continue;
                auto& pal = (*self.canonicalMeshesMut_)[mi].materialPalette;
                if (pal.empty()) continue;
                for (u32& pm : pal) {
                    if (pm < prevMatUids.size() && prevMatUids[pm].isValid()) {
                        const u32 resolved = self.findMaterialByGuid(prevMatUids[pm]);
                        const u32 nextM = (resolved != kInvalidU32) ? resolved : 0u;
                        if (nextM != pm) { pm = nextM; palChanged = true; }
                    } else if (pm >= self.materials_.size()) {
                        pm = 0u; palChanged = true;
                    }
                }
                restoredMeshes.insert(mi);
            }
            if (palChanged) ++self.meshPaletteRevision_;
        }
        if (!extRemap.empty()) self.remapExternalMaterialReferences(extRemap, &restoredMeshes);
        self.fullGpuUploadPending_ = true;
        ++self.materialRevision_;
    };
    cop.sceneRedoFn = [afterMats = std::move(afterMats), remap = std::move(remap)](SceneStore& self) {
        const auto extRemap = self.replaceMaterialsPreservingExternal(afterMats);
        auto mapIdx = [&](u32 oldM) -> u32 {
            if (auto it = extRemap.find(oldM); it != extRemap.end()) return it->second;
            if (oldM < remap.size()) return remap[oldM];
            return oldM;
        };
        for (u32 i = 0; i < self.count(); ++i) {
            const u32 nm = mapIdx(self.materialIds_[i]);
            if (nm != self.materialIds_[i]) {
                self.materialIds_[i] = nm;
                self.markDirtySlot(i);
            }
        }
        for (auto it = self.materialTags_.begin(); it != self.materialTags_.end();) {
            auto& tags = it->second;
            for (auto tit = tags.begin(); tit != tags.end();) {
                const u32 nm = mapIdx(tit->materialId);
                if (nm == kInvalidU32) tit = tags.erase(tit);
                else { tit->materialId = nm; ++tit; }
            }
            if (tags.empty()) it = self.materialTags_.erase(it);
            else ++it;
        }
        for (auto& [rawId, bind] : self.plantMatBindings_) {
            (void)rawId;
            if (bind.barkMatId != kInvalidU32) {
                const u32 nm = mapIdx(bind.barkMatId);
                bind.barkMatId = (nm == kInvalidU32) ? 0u : nm;
            }
            if (bind.foliageMatId != kInvalidU32) {
                const u32 nm = mapIdx(bind.foliageMatId);
                bind.foliageMatId = (nm == kInvalidU32) ? 0u : nm;
            }
        }
        if (self.canonicalMeshesMut_) {
            bool palMod = false;
            for (auto& m : *self.canonicalMeshesMut_) {
                if (store_detail::remapOrCompactMeshPalette(m, mapIdx)) {
                    palMod = true;
                }
            }
            if (palMod) ++self.meshPaletteRevision_;
        }
        self.fullGpuUploadPending_ = true;
        ++self.materialRevision_;
    };
    commitHistory(HistoryEntry{sorted.size() > 1 ? "Delete Materials" : "Delete Material", {std::move(cop)}});
    return true;
}

bool SceneStore::deleteMaterialWithUndo(u32 materialId) {
    if (materialId >= materials_.size() || materials_.size() <= 1u) return false;
    if (materialId == 0 && materials_[0].name == "Default") return false;
    return deleteMaterialsBatchWithUndo(std::span<const u32>(&materialId, 1u));
}

u32 SceneStore::cleanupAndDeduplicateMaterialsWithUndo(std::span<CanonicalMesh> meshes) {
    const bool hasDefault = isDefaultMaterial(0u);
    if (materials_.size() <= (hasDefault ? 1u : 0u)) return 0u;

    auto matsEqual = [](const MaterialRecord& a, const MaterialRecord& b) -> bool {
        const auto pa = a.toParamsArray();
        const auto pb = b.toParamsArray();
        for (size_t i = 0; i < pa.size(); ++i) {
            if (std::abs(pa[i] - pb[i]) > 1e-4) return false;
        }
        return a.mapAssets == b.mapAssets;
    };

    const u32 origCount = static_cast<u32>(materials_.size());
    const u32 firstMutable = hasDefault ? 1u : 0u;
    std::vector<u32> dedupRemap(origCount);
    for (u32 i = 0; i < origCount; ++i) dedupRemap[i] = i;

    for (u32 i = firstMutable; i < origCount; ++i) {
        for (u32 j = firstMutable; j < i; ++j) {
            if (dedupRemap[j] == j && matsEqual(materials_[i], materials_[j])) {
                dedupRemap[i] = j;
                break;
            }
        }
    }

    // Collect all materials referenced by entities, face tags, OR CanonicalMesh::materialPalette!
    std::vector<bool> used(origCount, false);
    if (hasDefault) used[0] = true;
    for (u32 i = 0; i < count(); ++i) {
        const u32 mid = materialIds_[i];
        if (mid < origCount) used[dedupRemap[mid]] = true;
    }
    for (const auto& [rawId, tags] : materialTags_) {
        if (!isAlive(EntityId{rawId})) continue;
        for (const auto& tg : tags) {
            if (tg.materialId < origCount) used[dedupRemap[tg.materialId]] = true;
        }
    }
    for (const auto& [rawId, bind] : plantMatBindings_) {
        if (!isAlive(EntityId{rawId})) continue;
        if (bind.barkMatId < origCount) used[dedupRemap[bind.barkMatId]] = true;
        if (bind.foliageMatId < origCount) used[dedupRemap[bind.foliageMatId]] = true;
    }
    for (const auto& m : meshes) {
        for (u32 gMid : m.materialPalette) {
            if (gMid < origCount) used[dedupRemap[gMid]] = true;
        }
    }

    std::vector<MaterialRecord> newMats;
    std::vector<u32> finalRemap(origCount, kInvalidU32);
    for (u32 i = 0; i < origCount; ++i) {
        if (dedupRemap[i] == i && used[i]) {
            finalRemap[i] = static_cast<u32>(newMats.size());
            newMats.push_back(materials_[i]);
        }
    }
    for (u32 i = 0; i < origCount; ++i) {
        if (finalRemap[i] == kInvalidU32) finalRemap[i] = finalRemap[dedupRemap[i]];
    }

    const u32 removedCount = origCount - static_cast<u32>(newMats.size());
    if (removedCount == 0u) return 0u;

    auto beforeMats = materials_;
    for (auto& material : beforeMats) captureMaterialTextureGuids(material);
    std::vector<std::pair<Guid128, u32>> beforeEntMats;
    beforeEntMats.reserve(count());
    for (u32 i = 0; i < count(); ++i) {
        if (materialIds_[i] != kInvalidU32) beforeEntMats.emplace_back(guids_[i], materialIds_[i]);
    }
    std::vector<std::pair<Guid128, std::vector<MaterialFaceTag>>> beforeFaceTags;
    beforeFaceTags.reserve(materialTags_.size());
    for (const auto& [rawId, tags] : materialTags_) {
        const EntityId eid{rawId};
        if (isAlive(eid)) beforeFaceTags.emplace_back(guids_[handles_.toDense(eid)], tags);
    }
    std::vector<std::pair<Guid128, PlantMaterialBinding>> beforePlantBinds;
    beforePlantBinds.reserve(plantMatBindings_.size());
    for (const auto& [rawId, bind] : plantMatBindings_) {
        const EntityId eid{rawId};
        if (isAlive(eid)) beforePlantBinds.emplace_back(guids_[handles_.toDense(eid)], bind);
    }
    std::vector<std::pair<u32, std::vector<u32>>> beforeMeshPalettes;
    std::vector<std::pair<u32, std::vector<u32>>> afterMeshPalettes;

    auto applyRemap = [&](const std::vector<MaterialRecord>& targetMats, const std::vector<u32>& remap) {
        materials_ = targetMats;
        for (auto& m : materials_) resolveMaterialTextureGuids(m);
        materialGuidMap_.clear();
        for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
        for (u32 i = 0; i < count(); ++i) {
            if (materialIds_[i] < remap.size()) {
                materialIds_[i] = remap[materialIds_[i]];
                markDirtySlot(i);
            }
        }
        for (auto& [rawId, tags] : materialTags_) {
            (void)rawId;
            for (auto& tg : tags) {
                if (tg.materialId < remap.size()) tg.materialId = remap[tg.materialId];
            }
        }
        for (auto& [rawId, bind] : plantMatBindings_) {
            (void)rawId;
            if (bind.barkMatId < remap.size()) bind.barkMatId = remap[bind.barkMatId];
            if (bind.foliageMatId < remap.size()) bind.foliageMatId = remap[bind.foliageMatId];
        }
        for (u32 mi = 0; mi < meshes.size(); ++mi) {
            auto& pal = meshes[mi].materialPalette;
            bool palChanged = false;
            std::vector<u32> oldPal;
            for (u32& gMid : pal) {
                if (gMid < remap.size() && remap[gMid] != gMid) {
                    if (!palChanged) { oldPal = pal; palChanged = true; }
                    gMid = remap[gMid];
                }
            }
            if (palChanged) {
                beforeMeshPalettes.emplace_back(mi, std::move(oldPal));
                afterMeshPalettes.emplace_back(mi, pal);
            }
        }
        fullGpuUploadPending_ = true;
        ++materialRevision_;
        if (!afterMeshPalettes.empty()) ++meshPaletteRevision_;
    };

    for (auto& material : newMats) captureMaterialTextureGuids(material);
    applyRemap(newMats, finalRemap);

    HistoryCustomOp cop{};
    cop.approxBytes = vectorHeapBytes(beforeMats) + vectorHeapBytes(newMats) + vectorHeapBytes(beforeEntMats) +
                      vectorHeapBytes(beforeFaceTags) + vectorHeapBytes(beforePlantBinds) +
                      vectorHeapBytes(finalRemap) + vectorHeapBytes(beforeMeshPalettes) + vectorHeapBytes(afterMeshPalettes) + 256u;
    for (const auto& material : beforeMats) cop.approxBytes += stringHeapBytes(material.name);
    for (const auto& material : newMats) cop.approxBytes += stringHeapBytes(material.name);
    for (const auto& [index, palette] : beforeMeshPalettes) cop.approxBytes += vectorHeapBytes(palette);
    for (const auto& [index, palette] : afterMeshPalettes) cop.approxBytes += vectorHeapBytes(palette);
    for (const auto& [g, tags] : beforeFaceTags) {
        (void)g;
        cop.approxBytes += vectorHeapBytes(tags);
        for (const auto& tag : tags) cop.approxBytes += vectorHeapBytes(tag.faceIndices) + vectorHeapBytes(tag.cellIndices);
    }
    cop.textureLeases = materialTextureLeases(beforeMats);
    cop.sceneUndoFn = [beforeMats = std::move(beforeMats), beforeEntMats = std::move(beforeEntMats),
                       beforeFaceTags = std::move(beforeFaceTags), beforePlantBinds = std::move(beforePlantBinds),
                       beforeMeshPalettes = std::move(beforeMeshPalettes)](SceneStore& self) {
        std::vector<Guid128> prevMatUids;
        prevMatUids.reserve(self.materials_.size());
        for (const auto& m : self.materials_) prevMatUids.push_back(m.uid);
        const auto extRemap = self.replaceMaterialsPreservingExternal(beforeMats);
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
        for (const auto& [g, mid] : beforeEntMats) {
            if (EntityId eid = self.findByGuid(g); eid.isValid()) {
                const u32 s = self.handles_.toDense(eid);
                self.materialIds_[s] = mid;
                self.markDirtySlot(s);
            }
        }
        for (const auto& [s, mid] : extEntMats) {
            if (s < self.count()) { self.materialIds_[s] = mid; self.markDirtySlot(s); }
        }
        self.materialTags_.clear();
        for (const auto& [g, tags] : beforeFaceTags) {
            if (EntityId eid = self.findByGuid(g); eid.isValid()) self.materialTags_[eid.raw] = tags;
        }
        for (auto& [rawId, tags] : extFaceTags) {
            auto& dst = self.materialTags_[rawId];
            dst.insert(dst.end(), std::make_move_iterator(tags.begin()), std::make_move_iterator(tags.end()));
        }
        self.plantMatBindings_.clear();
        for (const auto& [g, bind] : beforePlantBinds) {
            if (EntityId eid = self.findByGuid(g); eid.isValid()) self.plantMatBindings_[eid.raw] = bind;
        }
        std::unordered_set<u32> restoredMeshes;
        if (self.canonicalMeshesMut_) {
            bool palChanged = false;
            for (const auto& [mi, pal] : beforeMeshPalettes) {
                if (mi < self.canonicalMeshesMut_->size()) {
                    (*self.canonicalMeshesMut_)[mi].materialPalette = pal;
                    restoredMeshes.insert(mi);
                    palChanged = true;
                }
            }
            // Also remap meshes allocated AFTER cleanup (e.g. COW/Plant rebuild) by material UID (C59-01).
            for (u32 mi = 0; mi < static_cast<u32>(self.canonicalMeshesMut_->size()); ++mi) {
                if (restoredMeshes.contains(mi)) continue;
                auto& pal = (*self.canonicalMeshesMut_)[mi].materialPalette;
                if (pal.empty()) continue;
                for (u32& pm : pal) {
                    if (pm < prevMatUids.size() && prevMatUids[pm].isValid()) {
                        const u32 resolved = self.findMaterialByGuid(prevMatUids[pm]);
                        const u32 nextM = (resolved != kInvalidU32) ? resolved : 0u;
                        if (nextM != pm) { pm = nextM; palChanged = true; }
                    } else if (pm >= self.materials_.size()) {
                        pm = 0u; palChanged = true;
                    }
                }
                restoredMeshes.insert(mi);
            }
            if (palChanged) ++self.meshPaletteRevision_;
        }
        if (!extRemap.empty()) self.remapExternalMaterialReferences(extRemap, &restoredMeshes);
        self.fullGpuUploadPending_ = true;
        ++self.materialRevision_;
    };
    cop.sceneRedoFn = [newMats = std::move(newMats), finalRemap = std::move(finalRemap),
                       afterMeshPalettes = std::move(afterMeshPalettes)](SceneStore& self) {
        std::vector<Guid128> prevMatUids;
        prevMatUids.reserve(self.materials_.size());
        for (const auto& m : self.materials_) prevMatUids.push_back(m.uid);
        const auto extRemap = self.replaceMaterialsPreservingExternal(newMats);
        auto mapIdx = [&](u32 oldM) -> u32 {
            if (auto it = extRemap.find(oldM); it != extRemap.end()) return it->second;
            if (oldM < finalRemap.size()) return finalRemap[oldM];
            if (oldM < prevMatUids.size() && prevMatUids[oldM].isValid()) {
                const u32 resolved = self.findMaterialByGuid(prevMatUids[oldM]);
                if (resolved != kInvalidU32) return resolved;
            }
            return oldM < self.materials_.size() ? oldM : 0u;
        };
        for (u32 i = 0; i < self.count(); ++i) {
            const u32 nm = mapIdx(self.materialIds_[i]);
            if (nm != self.materialIds_[i]) {
                self.materialIds_[i] = nm;
                self.markDirtySlot(i);
            }
        }
        for (auto& [rawId, tags] : self.materialTags_) {
            (void)rawId;
            for (auto& tg : tags) tg.materialId = mapIdx(tg.materialId);
        }
        for (auto& [rawId, bind] : self.plantMatBindings_) {
            (void)rawId;
            if (bind.barkMatId != kInvalidU32) {
                const u32 nm = mapIdx(bind.barkMatId);
                bind.barkMatId = (nm == kInvalidU32) ? 0u : nm;
            }
            if (bind.foliageMatId != kInvalidU32) {
                const u32 nm = mapIdx(bind.foliageMatId);
                bind.foliageMatId = (nm == kInvalidU32) ? 0u : nm;
            }
        }
        std::unordered_set<u32> restoredMeshes;
        if (self.canonicalMeshesMut_) {
            bool palChanged = false;
            for (const auto& [mi, pal] : afterMeshPalettes) {
                if (mi < self.canonicalMeshesMut_->size()) {
                    (*self.canonicalMeshesMut_)[mi].materialPalette = pal;
                    restoredMeshes.insert(mi);
                    palChanged = true;
                }
            }
            // Remap ALL remaining meshes (including those re-allocated after Undo) so no palette goes OOB (C59-01/seed-28).
            for (u32 mi = 0; mi < static_cast<u32>(self.canonicalMeshesMut_->size()); ++mi) {
                if (restoredMeshes.contains(mi)) continue;
                auto& pal = (*self.canonicalMeshesMut_)[mi].materialPalette;
                if (pal.empty()) continue;
                for (u32& pm : pal) {
                    const u32 nm = mapIdx(pm);
                    const u32 safeM = (nm != kInvalidU32 && nm < self.materials_.size()) ? nm : 0u;
                    if (safeM != pm) { pm = safeM; palChanged = true; }
                }
                restoredMeshes.insert(mi);
            }
            if (palChanged) ++self.meshPaletteRevision_;
        }
        if (!extRemap.empty()) self.remapExternalMaterialReferences(extRemap, &restoredMeshes);
        self.fullGpuUploadPending_ = true;
        ++self.materialRevision_;
    };
    commitHistory(HistoryEntry{"Cleanup Materials", {std::move(cop)}});
    return removedCount;
}

bool SceneStore::isMaterialReferencedLive(u32 matIdx, const std::vector<CanonicalMesh>* meshesOverride) const {
    if (matIdx >= materials_.size()) return false;
    const std::vector<CanonicalMesh>* meshesPtr = meshesOverride ? meshesOverride : canonicalMeshesMut_;
    const u32 n = count();
    for (u32 i = 0; i < n; ++i) {
        if (materialIds_[i] == matIdx) return true;
        if (meshesPtr && meshIndices_[i] < meshesPtr->size()) {
            for (u32 pm : (*meshesPtr)[meshIndices_[i]].materialPalette) {
                if (pm == matIdx) return true;
            }
        }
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
    return false;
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
    if (extRemap.empty() || !canonicalMeshesMut_) return;
    bool palMod = false;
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
    if (palMod) ++meshPaletteRevision_;
}

void SceneStore::eraseMaterialAtAndRemap(u32 removeIdx, std::vector<CanonicalMesh>* meshesOverride) {
    if (removeIdx >= materials_.size()) return;
    materials_.erase(materials_.begin() + static_cast<ptrdiff_t>(removeIdx));
    materialGuidMap_.clear();
    for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
    auto remapIdx = [removeIdx](u32 mid) -> u32 {
        if (mid == kInvalidU32) return kInvalidU32;
        if (mid == removeIdx) return kInvalidU32;
        return (mid > removeIdx) ? (mid - 1u) : mid;
    };
    for (u32 i = 0; i < count(); ++i) {
        const u32 nm = remapIdx(materialIds_[i]);
        if (nm != materialIds_[i]) {
            materialIds_[i] = nm;
            markDirtySlot(i);
        }
    }
    for (auto it = materialTags_.begin(); it != materialTags_.end();) {
        auto& tags = it->second;
        for (auto tit = tags.begin(); tit != tags.end();) {
            if (tit->materialId == removeIdx) tit = tags.erase(tit);
            else {
                if (tit->materialId != kInvalidU32 && tit->materialId > removeIdx) --tit->materialId;
                ++tit;
            }
        }
        if (tags.empty()) it = materialTags_.erase(it);
        else ++it;
    }
    for (auto& [rawId, bind] : plantMatBindings_) {
        (void)rawId;
        bind.barkMatId    = remapIdx(bind.barkMatId);
        bind.foliageMatId = remapIdx(bind.foliageMatId);
    }
    std::vector<CanonicalMesh>* meshesPtr = meshesOverride ? meshesOverride : canonicalMeshesMut_;
    if (meshesPtr) {
        bool palMod = false;
        for (auto& m : *meshesPtr) {
            for (size_t pi = 0; pi < m.materialPalette.size(); ++pi) {
                const u32 oldM = m.materialPalette[pi];
                if (oldM == removeIdx) {
                    const u16 slotNum = static_cast<u16>(pi + 1u);
                    for (u16& tm : m.triMaterialIds) {
                        if (tm == slotNum) tm = 0u;
                    }
                    m.materialPalette[pi] = 0u;
                    palMod = true;
                } else if (oldM != kInvalidU32 && oldM > removeIdx) {
                    --m.materialPalette[pi];
                    palMod = true;
                }
            }
        }
        if (palMod) ++meshPaletteRevision_;
    }
    ++materialRevision_;
    fullGpuUploadPending_ = true;
}

void SceneStore::insertMaterialAtAndRemap(u32 insertIdx, MaterialRecord mat) {
    resolveMaterialTextureGuids(mat);
    const u32 clamped = std::min<u32>(insertIdx, static_cast<u32>(materials_.size()));
    if (clamped == materials_.size()) {
        addMaterial(std::move(mat));
        return;
    }
    if (!mat.uid.isValid()) mat.uid = allocateFreshGuid();
    materials_.insert(materials_.begin() + static_cast<ptrdiff_t>(clamped), std::move(mat));
    materialGuidMap_.clear();
    for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
    for (u32 i = 0; i < count(); ++i) {
        if (materialIds_[i] != kInvalidU32 && materialIds_[i] >= clamped) {
            ++materialIds_[i];
            markDirtySlot(i);
        }
    }
    for (auto& [rawId, tags] : materialTags_) {
        (void)rawId;
        for (auto& tg : tags) {
            if (tg.materialId != kInvalidU32 && tg.materialId >= clamped) ++tg.materialId;
        }
    }
    for (auto& [rawId, bind] : plantMatBindings_) {
        (void)rawId;
        if (bind.barkMatId != kInvalidU32 && bind.barkMatId >= clamped) ++bind.barkMatId;
        if (bind.foliageMatId != kInvalidU32 && bind.foliageMatId >= clamped) ++bind.foliageMatId;
    }
    if (canonicalMeshesMut_) {
        bool palMod = false;
        for (auto& m : *canonicalMeshesMut_) {
            for (u32& gMid : m.materialPalette) {
                if (gMid != kInvalidU32 && gMid >= clamped) {
                    ++gMid;
                    palMod = true;
                }
            }
        }
        if (palMod) ++meshPaletteRevision_;
    }
    ++materialRevision_;
    fullGpuUploadPending_ = true;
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
        if (camera.environment != "image" || camera.envImagePath.empty()) return;
        for (const auto& asset : textureAssets_) {
            if (asset.path == camera.envImagePath) entry.textureLeases.push_back(asset.uid);
        }
    };
    for (auto& op : entry.ops) {
        if (auto* material = std::get_if<HistoryMaterialOp>(&op)) {
            appendMaterial(material->beforeMat);
            appendMaterial(material->afterMat);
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
                bool live = false;
                for (const auto& material : materials_) {
                    for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
                        if (material.mapAssets[slot] == index || material.mapGuids[slot] == guid) {
                            live = true;
                            break;
                        }
                    }
                    if (live) break;
                }
                if (!live) {
                    for (const auto& [id, camera] : cameraParams_) {
                        if (camera.environment == "image" && !camera.envImagePath.empty() &&
                            camera.envImagePath == textureAssets_[index].path) {
                            live = true;
                            break;
                        }
                    }
                }
                if (!live) {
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
        if (camera.environment != "image" || camera.envImagePath.empty()) continue;
        for (size_t index = 0; index < textureAssets_.size(); ++index) {
            if (textureAssets_[index].path == camera.envImagePath) live[index] = 1u;
        }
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
        if (camera.environment != "image" || camera.envImagePath.empty()) continue;
        for (u32 i = 0; i < orig; ++i) if (textureAssets_[i].path == camera.envImagePath) used[i] = true;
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
    remapHistoryAssets(undoStack_);
    remapHistoryAssets(redoStack_);
    remapHistoryAssets(atomic_.entries);
    refreshHistoryTextureBytes();
    if (!historyReplay_) enforceHistoryBudget();
    ++materialRevision_;
    return removed;
}

bool SceneStore::isSlotVisibleEffective(u32 denseSlot) const {
    if (denseSlot >= flags_.size()) return false;
    bool inIsolated = !isolated_;
    u32 cur = denseSlot;
    u32 guard = 0;
    while (cur != kInvalidU32 && cur < entityIds_.size() && guard++ < count()) {
        if ((flags_[cur] & kEntityVisible) == 0) return false;
        if (isolated_ && isolatedEntityGuids_.contains(guids_[cur])) inIsolated = true;
        cur = parentSlots_[cur];
    }
    return inIsolated;
}

bool SceneStore::isSlotEnabledEffective(u32 denseSlot) const {
    if (denseSlot >= flags_.size()) return false;
    u32 cur = denseSlot;
    u32 guard = 0;
    while (cur != kInvalidU32 && cur < entityIds_.size() && guard++ < count()) {
        if ((flags_[cur] & kEntityEnabled) == 0u) return false;
        cur = parentSlots_[cur];
    }
    return true;
}

bool SceneStore::isCameraNavigationOwnedByAnimation(EntityId camId) const {
    if (!camId.isValid() || !isAlive(camId) || !animation_.hasTracks()) return false;
    const u32 camSlot = handles_.toDense(camId);
    if (camSlot >= kinds_.size() || kinds_[camSlot] != EntityKind::Camera) return false;

    auto entityHasPsrTrack = [&](Guid128 g) -> bool {
        if (!g.isValid()) return false;
        for (const auto& tr : animation_.tracks()) {
            if (tr.targetGuid != g || tr.keys.empty()) continue;
            const u8 ch = static_cast<u8>(tr.channel);
            if (ch <= static_cast<u8>(AnimChannelKind::SclZ)) return true;
        }
        return false;
    };
    auto chainHasPsrTrack = [&](u32 startSlot) -> bool {
        u32 cur = startSlot;
        u32 guard = 0;
        while (cur != kInvalidU32 && cur < entityIds_.size() && guard++ < count()) {
            if (entityHasPsrTrack(guids_[cur])) return true;
            const u32 p = parentSlots_[cur];
            if (p != kInvalidU32 && p < kinds_.size() && kinds_[p] == EntityKind::Cloner) break;
            cur = p;
        }
        return false;
    };

    if (chainHasPsrTrack(camSlot)) return true;

    const Guid128 camGuid = guids_[camSlot];
    for (const auto& [rawTid, tp] : targetParams_) {
        const EntityId tid{rawTid};
        if (!isAlive(tid) || !tp.targetGuid.isValid()) continue;
        if (tp.targetGuid != camGuid) continue;
        const u32 tSlot = handles_.toDense(tid);
        if (tSlot >= flags_.size() || (flags_[tSlot] & kEntityEnabled) == 0u) continue;
        if (chainHasPsrTrack(tSlot)) return true;
    }
    return false;
}

bool SceneStore::setIsolated(std::span<const EntityId> ids) {
    isolatedEntityGuids_.clear();
    for (EntityId id : ids) {
        if (id.isValid() && isAlive(id)) isolatedEntityGuids_.insert(guids_[handles_.toDense(id)]);
    }
    isolated_ = !isolatedEntityGuids_.empty();
    fullGpuUploadPending_ = true;
    ++visibilityRevision_;
    return isolated_;
}

void SceneStore::clearIsolate() {
    if (!isolated_ && isolatedEntityGuids_.empty()) return;
    isolated_ = false;
    isolatedEntityGuids_.clear();
    fullGpuUploadPending_ = true;
    ++visibilityRevision_;
}

bool SceneStore::toggleIsolateSelected() {
    if (isolated_) {
        clearIsolate();
        return false;
    }
    const auto sel = selectedRoots();
    if (sel.empty()) return false;
    return setIsolated(sel);
}

u32 SceneStore::findMaterialByGuid(Guid128 guid) const {
    auto it = materialGuidMap_.find(guid);
    return it != materialGuidMap_.end() ? it->second : kInvalidU32;
}

EntityId SceneStore::createEntity(const EntityCreateDesc& desc, Insert insert) {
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
    groupPivots_.push_back(resolvedKind == EntityKind::Group && (desc.hasExplicitPivot || desc.pivot != SceneFrame{}));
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

    if (resolvedKind == EntityKind::Instance) {
        instanceParams_[id.raw] = desc.instanceParams;
    } else if (resolvedKind == EntityKind::Symmetry) {
        SymmetryParams sp = desc.symmetryParams;
        if (!sp.axisX && !sp.axisY && !sp.axisZ) {
            if (sp.axis == 0) sp.axisX = true;
            else if (sp.axis == 1) sp.axisY = true;
            else sp.axisZ = true;
        }
        symmetryParams_[id.raw] = sp;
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
        if (desc.hasExplicitPivot) extrudeDefaultPivotSet_.insert(id.raw);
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

    if (desc.flags & kEntitySelected) {
        ++selectedCount_;
        selectedList_.push_back(id);
        primarySelected_ = id;
        ++selectionRevision_;
    }

    guidMap_.emplace(guid, id);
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
    std::vector<Guid128> beforeSelGuids;
    for (EntityId sid : selectedEntities()) {
        if (isAlive(sid)) beforeSelGuids.push_back(guids_[handles_.toDense(sid)]);
    }
    const EntityId id = createEntity(desc);
    const Guid128 createdGuid = isAlive(id) ? guids_[handles_.toDense(id)] : Guid128{};
    const bool createdSelected = (desc.flags & kEntitySelected) != 0u;
    HistoryEntry h{};
    h.label = label;
    h.ops.push_back(HistoryEntityCreateOp{snapshotEntity(id)});
    if (createdGuid.isValid()) {
        HistoryCustomOp selOp{};
        selOp.approxBytes = (beforeSelGuids.size() + 1u) * sizeof(Guid128) + 64u;
        selOp.sceneUndoFn = [beforeSelGuids](SceneStore& self) {
            std::vector<EntityId> ids;
            for (const Guid128& g : beforeSelGuids) {
                const EntityId eid = self.findByGuid(g);
                if (eid.isValid() && self.isAlive(eid)) ids.push_back(eid);
            }
            self.setSelection(ids);
        };
        if (createdSelected) {
            selOp.sceneRedoFn = [createdGuid](SceneStore& self) {
                const EntityId eid = self.findByGuid(createdGuid);
                if (eid.isValid() && self.isAlive(eid)) self.selectSingle(eid);
            };
        }
        h.ops.push_back(std::move(selOp));
    }
    commitHistory(std::move(h));
    return id;
}

void SceneStore::refreshLastCreateUndoSnapshot(EntityId id, std::span<const EntityId> inputs) {
    // scene.create moves explicit inputs to the tail in argument order. The
    // order determines e.g. which Cloner family gets the first placement.
    struct Change { Guid128 guid; i32 before, after; };
    std::shared_ptr<std::vector<Change>> changes;
    if (isAlive(id) && !inputs.empty()) {
        std::unordered_set<u32> seen;
        changes = std::make_shared<std::vector<Change>>();
        for (EntityId child : inputs) {
            if (parentOf(child) != id || !seen.insert(child.raw).second) continue;
            const u32 s = handles_.toDense(child);
            changes->push_back({guids_[s], siblingOrders_[s], nextSiblingOrder_});
            siblingOrders_[s] = nextSiblingOrder_;
            nextSiblingOrder_ += 16;
        }
        if (!changes->empty()) { ++structureRevision_; ++cadStructureRevision_; }
    }
    auto& entries = atomic_.active ? atomic_.entries : undoStack_;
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
            if (changes && !changes->empty()) {
                auto restore = [changes](SceneStore& self, bool redo) {
                    for (const auto& change : *changes) {
                        const u32 s = self.handles_.toDense(self.findByGuid(change.guid));
                        if (s != kInvalidU32) self.siblingOrders_[s] = redo ? change.after : change.before;
                    }
                    ++self.structureRevision_;
                };
                HistoryCustomOp order{};
                order.approxBytes = vectorHeapBytes(*changes) + 2 * sizeof(restore) + 64;
                order.sceneUndoFn = [restore](SceneStore& self) { restore(self, false); };
                order.sceneRedoFn = [restore](SceneStore& self) { restore(self, true); };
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
    if (freezeTargetOwner && !historyReplay_ && (flags_[slot] & kEntityEnabled) != 0) {
        if (auto tit = targetParams_.find(id.raw); tit != targetParams_.end() && tit->second.targetGuid.isValid()) {
            const EntityId ownerId = findByGuid(tit->second.targetGuid);
            if (ownerId.isValid() && ownerId != id && !isAncestorOf(ownerId, id)) {
                const u32 ownerSlot = handles_.toDense(ownerId);
                if (ownerSlot != kInvalidU32) {
                    const u32 pSlot = parentSlots_[ownerSlot];
                    const bool parentInherits = (pSlot != kInvalidU32 && kinds_[pSlot] != EntityKind::Cloner);
                    const Mat4d ownerW = computeLiveWorldTransform(ownerSlot);
                    const Mat4d frozenLocal = parentInherits
                        ? Mat4d::mulAffine(Mat4d::inverseAffine(computeLiveWorldTransform(pSlot)), ownerW)
                        : ownerW;
                    localTransforms_[ownerSlot] = frozenLocal;
                    if (!dirtyTransform_[ownerSlot]) {
                        dirtyTransform_[ownerSlot] = 1;
                        dirtyTransformList_.push_back(ownerSlot);
                    }
                    markDirtySlot(ownerSlot);
                }
            }
        }
    }

    if (!morphTags_.empty()) {
        if (auto mit = morphTags_.find(id.raw); mit != morphTags_.end() && mit->second.editSession.active) {
            exitMorphEditSession(id);
        }
    }

    const Guid128 doomedGuid = guids_[slot];
    guidMap_.erase(doomedGuid);
    authorData_.eraseOwner(doomedGuid);
    fields_.eraseOwner(doomedGuid);
    if (!instanceParams_.empty())        instanceParams_.erase(id.raw);
    if (!symmetryParams_.empty())        symmetryParams_.erase(id.raw);
    if (!clonerParams_.empty())          clonerParams_.erase(id.raw);
    const bool removedCamera = !cameraParams_.empty() && (cameraParams_.erase(id.raw) != 0u);
    if (!targetParams_.empty())          targetParams_.erase(id.raw);
    if (!stockAssetParams_.empty())      stockAssetParams_.erase(id.raw);
    if (!plantMatBindings_.empty())      plantMatBindings_.erase(id.raw);
    if (!extrudeDefaultPivotSet_.empty()) extrudeDefaultPivotSet_.erase(id.raw);
    if (!morphTags_.empty())             morphTags_.erase(id.raw);
    if (!physicsTags_.empty())           physicsTags_.erase(id.raw);
    if (!curvatureTags_.empty())         curvatureTags_.erase(id.raw);
    if (!quadPatchTags_.empty())         quadPatchTags_.erase(id.raw);
    if (!materialTags_.empty())          materialTags_.erase(id.raw);
    if (!namedSurfaces_.empty())         namedSurfaces_.erase(id.raw);
    if (!entityErrors_.empty())          entityErrors_.erase(id.raw);
    if (!entityMeshLocalOrigin_.empty()) entityMeshLocalOrigin_.erase(id.raw);
    if (!lastGeneratorErrors_.empty())   lastGeneratorErrors_.erase(id.raw);
    if (!resolvedSplineSummaries_.empty()) resolvedSplineSummaries_.erase(id.raw);
    if (!booleanEvalReports_.empty())    booleanEvalReports_.erase(id.raw);
    if (!opaqueObjectParams_.empty())    opaqueObjectParams_.erase(id.raw);
    if (!lastCsgEvalCache_.empty())      lastCsgEvalCache_.erase(id.raw);
    if (!lastParamSolidCache_.empty())   lastParamSolidCache_.erase(id.raw);
    if (!lightParams_.empty() && lightParams_.erase(id.raw) > 0) ++lightRevision_;
    if ((!splineData_.empty() && splineData_.erase(id.raw) > 0) ||
        (!splinePatchParams_.empty() && splinePatchParams_.erase(id.raw) > 0) ||
        (!extrudeParams_.empty() && extrudeParams_.erase(id.raw) > 0) ||
        (!latheParams_.empty() && latheParams_.erase(id.raw) > 0) ||
        (!sweepParams_.empty() && sweepParams_.erase(id.raw) > 0) ||
        (!booleanParams_.empty() && booleanParams_.erase(id.raw) > 0) ||
        (!uniteParams_.empty() && uniteParams_.erase(id.raw) > 0) ||
        (!paramSolidDescs_.empty() && paramSolidDescs_.erase(id.raw) > 0) ||
        (!paramSplineDescs_.empty() && paramSplineDescs_.erase(id.raw) > 0) ||
        (!plantParams_.empty() && plantParams_.erase(id.raw) > 0)) {
        ++cadGeneratorRevision_;
    }

    if (flags_[slot] & kEntitySelected) {
        if (selectedCount_ > 0) --selectedCount_;
        std::erase(selectedList_, id);
        ++selectionRevision_;
    }
    if (primarySelected_ == id) primarySelected_ = EntityId::invalid();
    if (hovered_ == id) hovered_ = EntityId::invalid();
    // Retain deleted entity's GUID in isolatedEntityGuids_ while other soloed entities
    // remain alive so Undo restores its visibility in Solo mode (C-26). Exit Solo only
    // when zero isolated entities remain live.
    if (isolated_) {
        bool anyLiveIsolated = false;
        for (const Guid128& ig : isolatedEntityGuids_) {
            if (guidMap_.contains(ig)) { anyLiveIsolated = true; break; }
        }
        if (!anyLiveIsolated) {
            isolated_ = false;
            isolatedEntityGuids_.clear();
        }
    }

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
        groupPivots_[slot]     = groupPivots_[last];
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
    groupPivots_.pop_back();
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

void SceneStore::destroyEntitiesBatch(std::span<const EntityId> ids) {
    const u32 n = count();
    if (ids.empty() || n == 0u) return;
    if (ids.size() == 1u) {
        destroyEntity(ids[0]);
        return;
    }

    std::vector<u8> doomed(n, 0u);
    u32 doomedCount = 0u;
    for (EntityId id : ids) {
        const u32 slot = handles_.toDense(id);
        if (slot < n && !doomed[slot]) {
            doomed[slot] = 1u;
            ++doomedCount;
        }
    }
    if (doomedCount == 0u) return;

    // Preserve Target-freeze contract for any surviving owner constrained by a deleted enabled Target
    if (!historyReplay_ && !targetParams_.empty()) {
        for (u32 slot = 0u; slot < n; ++slot) {
            if (!doomed[slot] || (flags_[slot] & kEntityEnabled) == 0u) continue;
            const EntityId id = entityIds_[slot];
            auto tit = targetParams_.find(id.raw);
            if (tit == targetParams_.end() || !tit->second.targetGuid.isValid()) continue;
            const EntityId ownerId = findByGuid(tit->second.targetGuid);
            if (!ownerId.isValid() || ownerId == id || isAncestorOf(ownerId, id)) continue;
            const u32 ownerSlot = handles_.toDense(ownerId);
            if (ownerSlot < n && !doomed[ownerSlot]) {
                const u32 pSlot = parentSlots_[ownerSlot];
                const bool parentInherits = (pSlot < n && !doomed[pSlot] && kinds_[pSlot] != EntityKind::Cloner);
                const Mat4d frozenLocal = parentInherits
                    ? Mat4d::mulAffine(Mat4d::inverseAffine(worldTransforms_[pSlot].metres()), worldTransforms_[ownerSlot].metres())
                    : worldTransforms_[ownerSlot].metres();
                localTransforms_[ownerSlot] = frozenLocal;
                if (!dirtyTransform_[ownerSlot]) {
                    dirtyTransform_[ownerSlot] = 1u;
                    dirtyTransformList_.push_back(ownerSlot);
                }
                markDirtySlot(ownerSlot);
            }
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
        groupPivots_.clear();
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
        extrudeDefaultPivotSet_.clear();
        morphTags_.clear();
        physicsTags_.clear();
        curvatureTags_.clear();
        quadPatchTags_.clear();
        materialTags_.clear();
    namedSurfaces_.clear();
        entityErrors_.clear();
        lastGeneratorErrors_.clear();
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
    cadStructureRevision_ = 1;

        selectedList_.clear();
        selectedCount_   = 0u;
        primarySelected_ = EntityId::invalid();
        hovered_         = EntityId::invalid();
        activeSymOcc_    = {};
        lastEvaluatedOccurrences_.clear();
        isolated_        = false;
        isolatedEntityGuids_.clear();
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
    const bool hasInst   = !instanceParams_.empty();
    const bool hasSym    = !symmetryParams_.empty();
    const bool hasCloner = !clonerParams_.empty();
    const bool hasCam    = !cameraParams_.empty();
    const bool hasTgt    = !targetParams_.empty();
    const bool hasStock  = !stockAssetParams_.empty();
    const bool hasPMB    = !plantMatBindings_.empty();
    const bool hasExtPiv = !extrudeDefaultPivotSet_.empty();
    const bool hasMorph  = !morphTags_.empty();
    const bool hasPhys   = !physicsTags_.empty();
    const bool hasCurv   = !curvatureTags_.empty();
    const bool hasQP     = !quadPatchTags_.empty();
    const bool hasMatTag = !materialTags_.empty();
    const bool hasNamedS = !namedSurfaces_.empty();
    const bool hasErr    = !entityErrors_.empty();
    const bool hasGenErr = !lastGeneratorErrors_.empty();
    const bool hasOpaque = !opaqueObjectParams_.empty();
    const bool hasLight  = !lightParams_.empty();
    const bool hasSpline = !splineData_.empty();
    const bool hasSP     = !splinePatchParams_.empty();
    const bool hasExt    = !extrudeParams_.empty();
    const bool hasLathe  = !latheParams_.empty();
    const bool hasSweep  = !sweepParams_.empty();
    const bool hasBool   = !booleanParams_.empty();
    const bool hasUnite  = !uniteParams_.empty();
    const bool hasPSol   = !paramSolidDescs_.empty();
    const bool hasPSpl   = !paramSplineDescs_.empty();
    const bool hasPlant  = !plantParams_.empty();
    const bool hasCsgCache = !lastCsgEvalCache_.empty();

    for (u32 i = 0u; i < n; ++i) {
        if (!doomed[i]) continue;
        const EntityId id = entityIds_[i];
        const Guid128 dg = guids_[i];
        guidMap_.erase(dg);
        authorData_.eraseOwner(dg);
        fields_.eraseOwner(dg);
        if (hasInst)   instanceParams_.erase(id.raw);
        if (hasSym)    symmetryParams_.erase(id.raw);
        if (hasCloner) clonerParams_.erase(id.raw);
        if (hasCam    && cameraParams_.erase(id.raw) > 0u) removedCamera = true;
        if (hasTgt)    targetParams_.erase(id.raw);
        if (hasStock)  stockAssetParams_.erase(id.raw);
        if (hasPMB)    plantMatBindings_.erase(id.raw);
        if (hasExtPiv) extrudeDefaultPivotSet_.erase(id.raw);
        if (hasMorph)  morphTags_.erase(id.raw);
        if (hasPhys)   physicsTags_.erase(id.raw);
        if (hasCurv)   curvatureTags_.erase(id.raw);
        if (hasQP)     quadPatchTags_.erase(id.raw);
        if (hasMatTag) materialTags_.erase(id.raw);
        if (hasNamedS) namedSurfaces_.erase(id.raw);
        if (hasErr)    entityErrors_.erase(id.raw);
        if (hasGenErr) lastGeneratorErrors_.erase(id.raw);
        if (hasOpaque) opaqueObjectParams_.erase(id.raw);
        if (hasCsgCache) lastCsgEvalCache_.erase(id.raw);
        if (!lastParamSolidCache_.empty()) lastParamSolidCache_.erase(id.raw);
        if (hasLight  && lightParams_.erase(id.raw) > 0u) removedLight = true;
        if ((hasSpline && splineData_.erase(id.raw) > 0u) ||
            (hasSP     && splinePatchParams_.erase(id.raw) > 0u) ||
            (hasExt    && extrudeParams_.erase(id.raw) > 0u) ||
            (hasLathe  && latheParams_.erase(id.raw) > 0u) ||
            (hasSweep  && sweepParams_.erase(id.raw) > 0u) ||
            (hasBool   && booleanParams_.erase(id.raw) > 0u) ||
            (hasUnite  && uniteParams_.erase(id.raw) > 0u) ||
            (hasPSol   && paramSolidDescs_.erase(id.raw) > 0u) ||
            (hasPSpl   && paramSplineDescs_.erase(id.raw) > 0u) ||
            (hasPlant  && plantParams_.erase(id.raw) > 0u)) {
            removedCad = true;
        }
        if (flags_[i] & kEntitySelected) removedSel = true;
        if (primarySelected_ == id) primarySelected_ = EntityId::invalid();
        if (hovered_ == id) hovered_ = EntityId::invalid();
        if (activeSymOcc_.active && (activeSymOcc_.sourceId == id || activeSymOcc_.ownerId == id)) {
            activeSymOcc_ = {};
        }
        handles_.free(id);
    }
    if (isolated_) {
        bool anyLiveIsolated = false;
        for (const Guid128& ig : isolatedEntityGuids_) {
            if (guidMap_.contains(ig)) { anyLiveIsolated = true; break; }
        }
        if (!anyLiveIsolated) {
            isolated_ = false;
            isolatedEntityGuids_.clear();
        }
    }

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
            groupPivots_[write]     = groupPivots_[read];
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
    groupPivots_.resize(write);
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
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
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
    // Moving a descendant of a non-CSG CAD generator (SplinePatch/Extrude/Lathe/Sweep) or any
    // Instance chain / Group-in-Instance feeding one immediately dirties CAD evaluation (BUG-C025 / U4-11).
    // Boolean/Unite track operand transforms directly via transformRevision_ and CsgEvalCacheEntry (U4-03 / U4-07).
    if (hasCadGenerators()) {
        auto isNonCsg = [](EntityKind k) {
            return k == EntityKind::SplinePatch || k == EntityKind::Extrude ||
                   k == EntityKind::Lathe || k == EntityKind::Sweep;
        };
        std::vector<u32> queue;
        std::unordered_set<u32> seen;
        queue.push_back(slot);
        seen.insert(slot);
        bool affectsCad = false;
        for (size_t qi = 0; qi < queue.size() && !affectsCad; ++qi) {
            const u32 s = queue[qi];
            const u32 p = parentSlots_[s];
            if (p != kInvalidU32 && p < kinds_.size()) {
                if (isNonCsg(kinds_[p])) { affectsCad = true; break; }
                if (seen.insert(p).second) queue.push_back(p);
            }
            if (!instanceParams_.empty()) {
                const Guid128 g = guids_[s];
                for (const auto& [instRaw, ip] : instanceParams_) {
                    if (ip.sourceGuid != g) continue;
                    const u32 is = handles_.toDense(EntityId{instRaw});
                    if (is != kInvalidU32 && seen.insert(is).second) queue.push_back(is);
                }
            }
        }
        if (affectsCad) ++cadGeneratorRevision_;
    }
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
    if (hasCadGenerators()) {
        auto isNonCsgCadKind = [](EntityKind k) {
            return k == EntityKind::SplinePatch || k == EntityKind::Extrude ||
                   k == EntityKind::Lathe || k == EntityKind::Sweep;
        };
        bool dirtyCad = (kinds_[slot] == EntityKind::Lathe);
        if (!dirtyCad) {
            std::vector<u32> queue;
            std::unordered_set<u32> seen;
            queue.push_back(slot);
            seen.insert(slot);
            for (size_t qi = 0; qi < queue.size() && !dirtyCad; ++qi) {
                const u32 s = queue[qi];
                const u32 p = parentSlots_[s];
                if (p != kInvalidU32 && p < kinds_.size()) {
                    if (isNonCsgCadKind(kinds_[p])) { dirtyCad = true; break; }
                    if (seen.insert(p).second) queue.push_back(p);
                }
                if (!instanceParams_.empty()) {
                    const Guid128 g = guids_[s];
                    for (const auto& [instRaw, ip] : instanceParams_) {
                        if (ip.sourceGuid != g) continue;
                        const u32 is = handles_.toDense(EntityId{instRaw});
                        if (is != kInvalidU32 && seen.insert(is).second) queue.push_back(is);
                    }
                }
            }
        }
        if (dirtyCad) ++cadGeneratorRevision_;
    }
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
    if (materialId < materials_.size()) {
        colorRgba8_[slot] = materials_[materialId].previewRgba8();
    }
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
    if (meshIndex != kInvalidU32) ++meshSlotRev_[meshIndex];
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
    markDirtySlot(slot);
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    ++visibilityRevision_;
}

void SceneStore::setEnabled(EntityId id, bool enabled) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return;
    const bool was = (flags_[slot] & kEntityEnabled) != 0;
    if (was == enabled) return;
    // Camera mutual-exclusivity invariant: at most one Camera may be enabled at any time (C-15.2 / C6-03 / C29-04).
    if (enabled && kinds_[slot] == EntityKind::Camera) {
        for (u32 i = 0; i < count(); ++i) {
            if (i != slot && kinds_[i] == EntityKind::Camera && (flags_[i] & kEntityEnabled) != 0) {
                flags_[i] &= static_cast<u8>(~kEntityEnabled);
                markDirtySlot(i);
            }
        }
    }
    if (enabled) flags_[slot] |= kEntityEnabled;
    else flags_[slot] &= static_cast<u8>(~kEntityEnabled);
    markDirtySlot(slot);
    if (kinds_[slot] == EntityKind::Light) ++lightRevision_;
    if (kinds_[slot] == EntityKind::Target) {
        if (auto it = targetParams_.find(id.raw); it != targetParams_.end() && it->second.targetGuid.isValid()) {
            const EntityId ownerId = findByGuid(it->second.targetGuid);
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
    }
    if (hasActiveGenerators()) fullGpuUploadPending_ = true;
    if (hasCadGenerators()) ++cadGeneratorRevision_;
    ++visibilityRevision_;
    ++structureRevision_;
    ++cadStructureRevision_;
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
