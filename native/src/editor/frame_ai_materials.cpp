#include "frame_ai_internal.hpp"
#include "scene/scene_store_internal.hpp"

namespace frame::editor::ai_detail {

void registerMaterialsAndPhysics(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state) {
    auto readDouble = makeReadDouble();
    auto resolveEntity = makeResolveEntity(scene);
    auto ensureMeshVec = makeEnsureMeshVec(meshes);

    struct TagMatBinding {
        MaterialFaceTag tag;
        Guid128         matGuid{};
    };
    auto captureTagBindings = [](const SceneStore& sc, const std::vector<MaterialFaceTag>& tags) {
        std::vector<TagMatBinding> out;
        out.reserve(tags.size());
        const auto& mats = sc.materials();
        for (const auto& t : tags) {
            Guid128 mg{};
            if (t.materialId < mats.size()) mg = mats[t.materialId].uid;
            out.push_back({t, mg});
        }
        return out;
    };
    auto resolveTagBindings = [](const SceneStore& sc, const std::vector<TagMatBinding>& bindings) {
        std::vector<MaterialFaceTag> out;
        out.reserve(bindings.size());
        for (const auto& b : bindings) {
            MaterialFaceTag t = b.tag;
            if (b.matGuid.isValid()) {
                t.materialId = sc.findMaterialByGuid(b.matGuid);
            }
            out.push_back(std::move(t));
        }
        return out;
    };

    // =========================================================================
    // 5. Materials & Tags (exact Web canonical schemas)
    // =========================================================================
    bus.registerCommand(
        {"material.remove", "Remove material tags from an object (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"tag", ArgType::String, false}}},
        [&scene, meshes, captureTagBindings, resolveTagBindings](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const u32 slot = scene.toDense(id);
            const Guid128 ownerGuid = scene.guids()[slot];
            const u32 beforeBase = scene.materialIds()[slot];
            const Guid128 beforeBaseGuid = (beforeBase < scene.materials().size()) ? scene.materials()[beforeBase].uid : Guid128{};
            std::vector<MaterialFaceTag> beforeTags;
            if (const auto* existing = scene.materialTags(id)) beforeTags = *existing;

            std::vector<MaterialFaceTag> afterTags = beforeTags;
            u32 afterBase = beforeBase;
            const std::string* tagArg = CommandBus::getArg<std::string>(args, "tag");
            if (tagArg && !tagArg->empty()) {
                const auto targetUid = Guid128::fromHex(*tagArg);
                if (!targetUid) return {false, "Invalid material tag UID: " + *tagArg};
                auto it = std::find_if(afterTags.begin(), afterTags.end(),
                    [&](const MaterialFaceTag& t) { return t.tagUid == *targetUid; });
                if (it == afterTags.end()) return {false, "Material tag not found: " + *tagArg};
                const bool removedWasUnmasked = SceneStore::isUnmaskedMaterialTag(*it);
                afterTags.erase(it);
                if (removedWasUnmasked) {
                    afterBase = kInvalidU32;
                    for (const auto& t : afterTags) {
                        if (SceneStore::isUnmaskedMaterialTag(t) && t.materialId < scene.materials().size()) {
                            afterBase = t.materialId;
                        }
                    }
                }
            } else {
                if (beforeBase == kInvalidU32 && beforeTags.empty()) {
                    return {true, "No material assignment to remove", id};
                }
                afterBase = kInvalidU32;
                afterTags.clear();
            }
            const Guid128 afterBaseGuid = (afterBase < scene.materials().size()) ? scene.materials()[afterBase].uid : Guid128{};
            auto beforeBindings = captureTagBindings(scene, beforeTags);
            auto afterBindings  = captureTagBindings(scene, afterTags);

            const u32 origMi = scene.meshIndices()[slot];
            u32 targetMi = origMi;
            const bool didCow = (meshes && origMi < meshes->size() && isMeshSlotShared(scene, id, origMi));
            if (didCow) {
                targetMi = static_cast<u32>(meshes->size());
                meshes->push_back((*meshes)[origMi]);
            }
            // Capture pre-edit direct mesh palette & triMaterialIds so Undo never wipes
            // imported/Plant/Boolean multi-material meshes without materialTags_ (C-119 / C57-02).
            std::vector<u16> beforeTriMats;
            std::vector<Guid128> beforePalGuids;
            std::vector<u32> beforePalFallback;
            if (meshes && origMi < meshes->size()) {
                const auto& cm = (*meshes)[origMi];
                beforeTriMats = cm.triMaterialIds;
                beforePalFallback = cm.materialPalette;
                beforePalGuids.reserve(cm.materialPalette.size());
                for (u32 pm : cm.materialPalette) {
                    beforePalGuids.push_back(pm < scene.materials().size() ? scene.materials()[pm].uid : Guid128{});
                }
            }

            auto applyMatState = [meshes, ownerGuid, origMi, targetMi, didCow, resolveTagBindings,
                                  beforeTriMats = std::move(beforeTriMats),
                                  beforePalGuids = std::move(beforePalGuids),
                                  beforePalFallback = std::move(beforePalFallback)](
                SceneStore& self, u32 fallbackBase, const Guid128& baseGuid,
                const std::vector<TagMatBinding>& bindings, bool isUndoStep) {
                const EntityId eid = self.findByGuid(ownerGuid);
                if (!eid.isValid() || !self.isAlive(eid)) return;
                const u32 baseMat = baseGuid.isValid() ? self.findMaterialByGuid(baseGuid) : fallbackBase;
                self.setEntityMaterial(eid, baseMat);
                self.setMaterialTags(eid, resolveTagBindings(self, bindings));
                auto* liveMeshes = self.canonicalMeshesMut() ? self.canonicalMeshesMut() : meshes;
                if (liveMeshes) {
                    const u32 desiredMi = isUndoStep ? origMi : targetMi;
                    if (didCow && desiredMi < liveMeshes->size()) {
                        self.setMeshIndex(eid, desiredMi, (*liveMeshes)[desiredMi].sphere);
                    }
                    if (!(didCow && isUndoStep)) {
                        const u32 mIdx = self.meshIndices()[self.toDense(eid)];
                        if (mIdx < liveMeshes->size()) {
                            auto& cm = (*liveMeshes)[mIdx];
                            if (isUndoStep && bindings.empty() && !beforeTriMats.empty() && !beforePalGuids.empty()) {
                                cm.triMaterialIds = beforeTriMats;
                                cm.materialPalette.resize(beforePalGuids.size());
                                for (size_t pi = 0; pi < beforePalGuids.size(); ++pi) {
                                    const u32 resolved = beforePalGuids[pi].isValid()
                                        ? self.findMaterialByGuid(beforePalGuids[pi]) : kInvalidU32;
                                    cm.materialPalette[pi] = (resolved != kInvalidU32)
                                        ? resolved
                                        : (pi < beforePalFallback.size() && beforePalFallback[pi] < self.materials().size()
                                               ? beforePalFallback[pi] : 0u);
                                }
                            } else {
                                cm.triMaterialIds.clear();
                                cm.materialPalette.clear();
                                self.applyMaterialTagsToMesh(eid, cm);
                            }
                        }
                    }
                }
                self.markMeshPaletteDirty();
            };

            applyMatState(scene, afterBase, afterBaseGuid, afterBindings, false);
            HistoryCustomOp op{};
            op.approxBytes = sizeof(TagMatBinding) * (beforeBindings.size() + afterBindings.size()) + 512u;
            if (meshes && origMi < meshes->size()) op.meshLeases.push_back(origMi);
            if (didCow && targetMi != origMi) op.meshLeases.push_back(targetMi);
            op.sceneUndoFn = [applyMatState, beforeBase, beforeBaseGuid, b = std::move(beforeBindings)](SceneStore& self) {
                applyMatState(self, beforeBase, beforeBaseGuid, b, true);
            };
            op.sceneRedoFn = [applyMatState, afterBase, afterBaseGuid, a = std::move(afterBindings)](SceneStore& self) {
                applyMatState(self, afterBase, afterBaseGuid, a, false);
            };
            scene.commitHistory(HistoryEntry{"Remove Material", {std::move(op)}});
            return {true, "Removed material assignment", id};
        });

    bus.registerCommand(
        {"material.assign", "Assign a material to an entity, explicit triangle faces, persistent patch cells (index or edge-key), named surfaces, or current selection (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"material", ArgType::String, true},
          {"selection", ArgType::Bool, false}, {"faces", ArgType::Any, false},
          {"cells", ArgType::Any, false}, {"surface", ArgType::String, false}, {"surfaces", ArgType::Any, false}}},
        [&scene, meshes, state, captureTagBindings, resolveTagBindings](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            u32 matId = kInvalidU32;
            if (!resolveMaterialToken(scene, *CommandBus::getArg<std::string>(args, "material"), matId) ||
                matId >= scene.materials().size()) {
                return {false, "Material not found"};
            }
            const bool useSel = CommandBus::getArg<bool>(args, "selection") ? *CommandBus::getArg<bool>(args, "selection") : false;
            const ValueArgument facesStr{args, "faces"};
            const ValueArgument cellsStr{args, "cells"};
            const std::string* surfaceStr  = CommandBus::getArg<std::string>(args, "surface");
            const ValueArgument surfacesStr{args, "surfaces"};
            const bool hasFaces    = (static_cast<bool>(facesStr));
            const bool hasCells    = (static_cast<bool>(cellsStr));
            const bool hasSurfaces = ((surfaceStr && !surfaceStr->empty()) || static_cast<bool>(surfacesStr));
            const int modeCount = (useSel ? 1 : 0) + (hasFaces ? 1 : 0) + (hasCells ? 1 : 0) + (hasSurfaces ? 1 : 0);
            if (modeCount > 1) return {false, "Choose at most one of selection, faces, cells, or surface/surfaces"};
            if (modeCount == 0) {
                scene.setEntityMaterialWithUndo(std::span<const EntityId>(&id, 1), matId);
                return {true, "Assigned material", id};
            }

            const u32 slot = scene.toDense(id);
            const u32 mi = scene.meshIndices()[slot];
            const size_t triCount = (meshes && mi < meshes->size()) ? ((*meshes)[mi].indices.size() / 3u) : 0u;
            const std::vector<std::string> entityCellKeys = scene.patchCellKeysForEntity(id);

            std::vector<u32> maskFaces;
            std::vector<u32> maskCells;
            std::vector<std::string> maskCellKeys;
            std::string surfSingle;
            std::vector<std::string> surfList;

            if (hasFaces) {
                std::vector<i64> rawFaces;
                if (!integerList(facesStr.value(), rawFaces) || rawFaces.empty()) {
                    return {false, "faces must be a non-empty array of valid triangle indices"};
                }
                std::unordered_set<u32> seen;
                for (i64 fi : rawFaces) {
                    if (fi < 0 || static_cast<size_t>(fi) >= triCount) return {false, "Face index out of range"};
                    const u32 ufi = static_cast<u32>(fi);
                    if (seen.insert(ufi).second) maskFaces.push_back(ufi);
                }
                std::sort(maskFaces.begin(), maskFaces.end());
            } else if (hasCells) {
                const auto& cj = cellsStr.value();
                if (cj.kind != FrameValue::Kind::Array || cj.arrayVal.empty()) {
                    return {false, "cells must be a non-empty array of cell indices or canonical cell keys"};
                }
                std::unordered_map<std::string, u32> keyMap;
                for (u32 k = 0; k < static_cast<u32>(entityCellKeys.size()); ++k) {
                    if (!entityCellKeys[k].empty()) keyMap.emplace(entityCellKeys[k], k);
                }
                std::unordered_set<u32> seen;
                for (const auto& el : cj.arrayVal) {
                    if (el.kind == FrameValue::Kind::Double && std::isfinite(el.dblVal) && std::trunc(el.dblVal) == el.dblVal) {
                        const i64 ci = static_cast<i64>(el.dblVal);
                        if (ci < 0 || static_cast<size_t>(ci) >= entityCellKeys.size()) return {false, "Patch cell index out of range"};
                        const u32 uci = static_cast<u32>(ci);
                        if (seen.insert(uci).second) {
                            maskCells.push_back(uci);
                            if (!entityCellKeys[uci].empty()) maskCellKeys.push_back(entityCellKeys[uci]);
                        }
                    } else if (el.kind == FrameValue::Kind::String && !el.strVal.empty()) {
                        auto kit = keyMap.find(el.strVal);
                        if (kit == keyMap.end()) return {false, "Unknown patch cell key: " + el.strVal};
                        if (seen.insert(kit->second).second) {
                            maskCells.push_back(kit->second);
                            maskCellKeys.push_back(el.strVal);
                        }
                    } else {
                        return {false, "cells elements must be integer cell indices or edge-key strings"};
                    }
                }
                std::sort(maskCells.begin(), maskCells.end());
            } else if (hasSurfaces) {
                const auto* defs = scene.namedSurfaces(id);
                auto hasDef = [&](const std::string& name) -> bool {
                    if (!defs) return false;
                    for (const auto& d : *defs) if (d.name == name) return true;
                    return false;
                };
                if (surfaceStr && !surfaceStr->empty()) {
                    if (!hasDef(*surfaceStr)) return {false, "Named surface not found: " + *surfaceStr};
                    surfSingle = *surfaceStr;
                }
                if (surfacesStr) {
                    const auto& sj = surfacesStr.value();
                    if (sj.kind != FrameValue::Kind::Array || sj.arrayVal.empty()) {
                        return {false, "surfaces must be a non-empty array of named surface strings"};
                    }
                    for (const auto& el : sj.arrayVal) {
                        if (el.kind != FrameValue::Kind::String || el.strVal.empty()) return {false, "surfaces elements must be non-empty strings"};
                        if (!hasDef(el.strVal)) return {false, "Named surface not found: " + el.strVal};
                        if (std::find(surfList.begin(), surfList.end(), el.strVal) == surfList.end()) surfList.push_back(el.strVal);
                    }
                    if (surfList.size() == 1u && surfSingle.empty()) {
                        surfSingle = surfList[0];
                        surfList.clear();
                    }
                }
            } else {
                if (scene.selectedEntity() != id || state->selectedComponents.empty()) {
                    return {false, "No selected faces or cells on target entity"};
                }
                bool anyCell = false, anyFace = false;
                std::unordered_set<u32> seen;
                for (const auto& ck : state->selectedComponents) {
                    if (ck.rfind("cell:", 0) == 0) {
                        anyCell = true;
                        const std::string numStr = ck.substr(5);
                        char* ep = nullptr;
                        const long ci = std::strtol(numStr.c_str(), &ep, 10);
                        if (numStr.empty() || !ep || *ep != '\0' || ci < 0 || static_cast<size_t>(ci) >= entityCellKeys.size()) {
                            return {false, "Selected cell index out of range"};
                        }
                        const u32 uci = static_cast<u32>(ci);
                        if (seen.insert(uci).second) {
                            maskCells.push_back(uci);
                            if (!entityCellKeys[uci].empty()) maskCellKeys.push_back(entityCellKeys[uci]);
                        }
                    } else {
                        anyFace = true;
                        char* ep = nullptr;
                        const long fi = std::strtol(ck.c_str(), &ep, 10);
                        if (ck.empty() || !ep || *ep != '\0' || fi < 0 || static_cast<size_t>(fi) >= triCount) {
                            return {false, "Selected face index out of range"};
                        }
                        if (seen.insert(static_cast<u32>(fi)).second) maskFaces.push_back(static_cast<u32>(fi));
                    }
                }
                if (anyCell && anyFace) return {false, "Cannot mix polygon face and spline cell selections"};
                std::sort(maskFaces.begin(), maskFaces.end());
                std::sort(maskCells.begin(), maskCells.end());
                if (maskFaces.empty() && maskCells.empty()) return {false, "No valid selected faces or cells"};
            }

            std::vector<MaterialFaceTag> beforeTags;
            if (const auto* existing = scene.materialTags(id)) beforeTags = *existing;
            std::vector<MaterialFaceTag> afterTags = beforeTags;
            const u32 baseMat = scene.materialIds()[slot];
            bool hasUnmasked = false;
            for (const auto& t : afterTags) {
                if (SceneStore::isUnmaskedMaterialTag(t)) { hasUnmasked = true; break; }
            }
            if (!hasUnmasked && baseMat != kInvalidU32 && baseMat < scene.materials().size()) {
                MaterialFaceTag baseTag{};
                baseTag.tagUid     = scene.allocateFreshGuid();
                baseTag.materialId = baseMat;
                afterTags.insert(afterTags.begin(), std::move(baseTag));
            }
            MaterialFaceTag newTag{};
            newTag.tagUid       = scene.allocateFreshGuid();
            newTag.materialId   = matId;
            newTag.faceIndices  = std::move(maskFaces);
            newTag.cellIndices  = std::move(maskCells);
            newTag.cellKeys     = std::move(maskCellKeys);
            newTag.surfaceName  = std::move(surfSingle);
            newTag.surfaceNames = std::move(surfList);
            if (!newTag.faceIndices.empty() && triCount > 0u) {
                newTag.authoredFaceMaskBytes = static_cast<u32>((triCount + 7u) / 8u);
            }
            afterTags.push_back(std::move(newTag));

            const Guid128 ownerGuid = scene.guids()[slot];
            auto beforeBindings = captureTagBindings(scene, beforeTags);
            auto afterBindings  = captureTagBindings(scene, afterTags);
            const u32 origMi = scene.meshIndices()[slot];
            u32 targetMi = origMi;
            const bool didCow = (meshes && origMi < meshes->size() && isMeshSlotShared(scene, id, origMi));
            if (didCow) {
                targetMi = static_cast<u32>(meshes->size());
                meshes->push_back((*meshes)[origMi]);
            }
            // Capture pre-edit direct mesh palette & triMaterialIds so Undo never wipes
            // imported/Plant/Boolean multi-material meshes without materialTags_ (C-119 / C57-01).
            std::vector<u16> beforeTriMats;
            std::vector<Guid128> beforePalGuids;
            std::vector<u32> beforePalFallback;
            if (meshes && origMi < meshes->size()) {
                const auto& cm = (*meshes)[origMi];
                beforeTriMats = cm.triMaterialIds;
                beforePalFallback = cm.materialPalette;
                beforePalGuids.reserve(cm.materialPalette.size());
                for (u32 pm : cm.materialPalette) {
                    beforePalGuids.push_back(pm < scene.materials().size() ? scene.materials()[pm].uid : Guid128{});
                }
            }
            auto applyTags = [meshes, ownerGuid, origMi, targetMi, didCow, resolveTagBindings,
                              beforeTriMats = std::move(beforeTriMats),
                              beforePalGuids = std::move(beforePalGuids),
                              beforePalFallback = std::move(beforePalFallback)](
                SceneStore& self, const std::vector<TagMatBinding>& bindings, bool isUndoStep) {
                const EntityId eid = self.findByGuid(ownerGuid);
                if (!eid.isValid() || !self.isAlive(eid)) return;
                self.setMaterialTags(eid, resolveTagBindings(self, bindings));
                auto* liveMeshes = self.canonicalMeshesMut() ? self.canonicalMeshesMut() : meshes;
                if (liveMeshes) {
                    const u32 desiredMi = isUndoStep ? origMi : targetMi;
                    if (didCow && desiredMi < liveMeshes->size()) {
                        self.setMeshIndex(eid, desiredMi, (*liveMeshes)[desiredMi].sphere);
                    }
                    if (!(didCow && isUndoStep)) {
                        const u32 mIdx = self.meshIndices()[self.toDense(eid)];
                        if (mIdx < liveMeshes->size()) {
                            auto& cm = (*liveMeshes)[mIdx];
                            if (isUndoStep && bindings.empty() && !beforeTriMats.empty() && !beforePalGuids.empty()) {
                                cm.triMaterialIds = beforeTriMats;
                                cm.materialPalette.resize(beforePalGuids.size());
                                for (size_t pi = 0; pi < beforePalGuids.size(); ++pi) {
                                    const u32 resolved = beforePalGuids[pi].isValid()
                                        ? self.findMaterialByGuid(beforePalGuids[pi]) : kInvalidU32;
                                    cm.materialPalette[pi] = (resolved != kInvalidU32)
                                        ? resolved
                                        : (pi < beforePalFallback.size() && beforePalFallback[pi] < self.materials().size()
                                               ? beforePalFallback[pi] : 0u);
                                }
                            } else {
                                cm.triMaterialIds.clear();
                                cm.materialPalette.clear();
                                self.applyMaterialTagsToMesh(eid, cm);
                            }
                        }
                    }
                }
                self.markMeshPaletteDirty();
            };

            applyTags(scene, afterBindings, false);
            HistoryCustomOp op{};
            op.approxBytes = sizeof(TagMatBinding) * (beforeBindings.size() + afterBindings.size()) + 512u;
            if (meshes && origMi < meshes->size()) op.meshLeases.push_back(origMi);
            if (didCow && targetMi != origMi) op.meshLeases.push_back(targetMi);
            op.sceneUndoFn = [applyTags, b = std::move(beforeBindings)](SceneStore& self) { applyTags(self, b, true); };
            op.sceneRedoFn = [applyTags, a = std::move(afterBindings)](SceneStore& self) { applyTags(self, a, false); };
            scene.commitHistory(HistoryEntry{"Assign Material Mask", {std::move(op)}});
            return {true, "Assigned masked material", id};
        });

    bus.registerCommand(
        {"material.surfaces", "List, define, delete, or validate persistent named patch surfaces (stored by canonical cell edge-key signatures across tessellation rebuilds and HASH save/open)",
         {{"id", ArgType::EntityId, true}, {"action", ArgType::String, false},
          {"name", ArgType::String, false}, {"cells", ArgType::Any, false}, {"selection", ArgType::Bool, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const std::string action = CommandBus::getArg<std::string>(args, "action") ? *CommandBus::getArg<std::string>(args, "action") : "list";
            if (action != "list" && action != "set" && action != "delete" && action != "validate") {
                return {false, "action must be list, set, delete or validate"};
            }
            const u32 sl = scene.toDense(id);
            const std::string hashHex = scene.guids()[sl].toHex();
            const std::vector<std::string> cellKeys = scene.patchCellKeysForEntity(id);
            const u32 mi = scene.meshIndices()[sl];
            const CanonicalMesh* cm = (meshes && mi < meshes->size()) ? &(*meshes)[mi] : nullptr;

            auto emitList = [&]() -> std::string {
                std::ostringstream oss;
                oss << "{\"id\":" << jsonEscapeStr(hashHex)
                    << ",\"cellCount\":" << cellKeys.size()
                    << ",\"cells\":[";
                for (size_t ci = 0; ci < cellKeys.size(); ++ci) {
                    if (ci > 0u) oss << ",";
                    u32 triFirst = 0u, triCnt = 0u;
                    if (cm && !cm->triCellIds.empty()) {
                        bool started = false;
                        for (u32 ti = 0; ti < static_cast<u32>(cm->triCellIds.size()); ++ti) {
                            if (cm->triCellIds[ti] == static_cast<u32>(ci)) {
                                if (!started) { triFirst = ti; started = true; }
                                ++triCnt;
                            }
                        }
                    }
                    oss << "{\"index\":" << ci << ",\"key\":" << jsonEscapeStr(cellKeys[ci])
                        << ",\"triStart\":" << triFirst << ",\"triCount\":" << triCnt << "}";
                }
                oss << "],\"surfaces\":[";
                if (const auto* defs = scene.namedSurfaces(id)) {
                    std::unordered_set<std::string> keySet(cellKeys.begin(), cellKeys.end());
                    auto stripPrefix = [](const std::string& rk) -> std::string {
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
                    for (size_t si = 0; si < defs->size(); ++si) {
                        if (si > 0u) oss << ",";
                        const auto& d = (*defs)[si];
                        std::vector<std::string> unres;
                        u32 resCount = 0u;
                        if (!d.cellKeys.empty() && !cellKeys.empty()) {
                            for (const auto& k : d.cellKeys) {
                                if (keySet.contains(k) || keySet.contains(stripPrefix(k))) ++resCount;
                                else unres.push_back(k);
                            }
                        } else {
                            for (u32 ci : d.cellIndices) {
                                if (ci < cellKeys.size()) ++resCount;
                            }
                        }
                        oss << "{\"name\":" << jsonEscapeStr(d.name) << ",\"cells\":[";
                        for (size_t k = 0; k < d.cellIndices.size(); ++k) { if (k > 0u) oss << ","; oss << d.cellIndices[k]; }
                        oss << "],\"cellKeys\":[";
                        for (size_t k = 0; k < d.cellKeys.size(); ++k) { if (k > 0u) oss << ","; oss << jsonEscapeStr(d.cellKeys[k]); }
                        oss << "],\"resolvedCount\":" << resCount << ",\"unresolvedKeys\":[";
                        for (size_t k = 0; k < unres.size(); ++k) { if (k > 0u) oss << ","; oss << jsonEscapeStr(unres[k]); }
                        oss << "],\"valid\":" << (unres.empty() ? "true" : "false") << "}";
                    }
                }
                oss << "]}";
                return oss.str();
            };

            if (action == "list") return {true, emitList()};

            if (action == "validate") {
                const auto warns = scene.validateMaterials(meshes, id);
                std::ostringstream oss;
                oss << "{\"ok\":" << (warns.empty() ? "true" : "false")
                    << ",\"valid\":" << (warns.empty() ? "true" : "false")
                    << ",\"id\":" << jsonEscapeStr(hashHex)
                    << ",\"warningCount\":" << warns.size() << ",\"warnings\":[";
                for (size_t i = 0; i < warns.size(); ++i) {
                    if (i > 0u) oss << ",";
                    const auto& w = warns[i];
                    oss << "{\"id\":" << jsonEscapeStr(w.entityHash)
                        << ",\"name\":" << jsonEscapeStr(w.entityName)
                        << ",\"kind\":" << jsonEscapeStr(w.kind)
                        << ",\"tagUid\":" << jsonEscapeStr(w.tagUid)
                        << ",\"surface\":" << jsonEscapeStr(w.surface)
                        << ",\"message\":" << jsonEscapeStr(w.message) << "}";
                }
                oss << "]}";
                return {true, oss.str()};
            }

            const std::string* nameP = CommandBus::getArg<std::string>(args, "name");
            if (!nameP || nameP->empty()) return {false, "name is required for action '" + action + "'"};

            std::vector<NamedSurfaceDef> before;
            if (const auto* cur = scene.namedSurfaces(id)) before = *cur;
            std::vector<NamedSurfaceDef> after = before;

            if (action == "delete") {
                const size_t prevSz = after.size();
                std::erase_if(after, [&](const NamedSurfaceDef& d) { return d.name == *nameP; });
                if (after.size() == prevSz) return {false, "Named surface not found: " + *nameP};
            } else {
                // action == "set"
                NamedSurfaceDef def{};
                def.name = *nameP;
                const bool useSel = CommandBus::getArg<bool>(args, "selection") ? *CommandBus::getArg<bool>(args, "selection") : false;
                const ValueArgument cellsStr{args, "cells"};
                std::unordered_map<std::string, u32> keyMap;
                for (u32 k = 0; k < static_cast<u32>(cellKeys.size()); ++k) {
                    if (!cellKeys[k].empty()) keyMap.emplace(cellKeys[k], k);
                }
                std::unordered_set<u32> seen;
                if (cellsStr) {
                    const auto& cj = cellsStr.value();
                    if (cj.kind != FrameValue::Kind::Array || cj.arrayVal.empty()) {
                        return {false, "cells must be a non-empty array of cell indices or cell keys"};
                    }
                    for (const auto& el : cj.arrayVal) {
                        if (el.kind == FrameValue::Kind::Double && std::isfinite(el.dblVal) && std::trunc(el.dblVal) == el.dblVal) {
                            const i64 ci = static_cast<i64>(el.dblVal);
                            if (ci < 0 || static_cast<size_t>(ci) >= cellKeys.size()) return {false, "Cell index out of range"};
                            const u32 uci = static_cast<u32>(ci);
                            if (seen.insert(uci).second) {
                                def.cellIndices.push_back(uci);
                                if (!cellKeys[uci].empty()) def.cellKeys.push_back(cellKeys[uci]);
                            }
                        } else if (el.kind == FrameValue::Kind::String && !el.strVal.empty()) {
                            auto it = keyMap.find(el.strVal);
                            if (it == keyMap.end()) return {false, "Unknown cell key: " + el.strVal};
                            if (seen.insert(it->second).second) {
                                def.cellIndices.push_back(it->second);
                                def.cellKeys.push_back(el.strVal);
                            }
                        } else {
                            return {false, "cells elements must be integer indices or edge-key strings"};
                        }
                    }
                } else if (useSel) {
                    if (scene.selectedEntity() != id || state->selectedComponents.empty()) return {false, "No selected cells on target entity"};
                    for (const auto& ck : state->selectedComponents) {
                        if (ck.rfind("cell:", 0) != 0) continue;
                        const long ci = std::strtol(ck.c_str() + 5, nullptr, 10);
                        if (ci >= 0 && static_cast<size_t>(ci) < cellKeys.size()) {
                            const u32 uci = static_cast<u32>(ci);
                            if (seen.insert(uci).second) {
                                def.cellIndices.push_back(uci);
                                if (!cellKeys[uci].empty()) def.cellKeys.push_back(cellKeys[uci]);
                            }
                        }
                    }
                    if (def.cellIndices.empty()) return {false, "No valid patch cells selected"};
                } else {
                    return {false, "Specify cells or selection:true when defining a named surface"};
                }
                std::sort(def.cellIndices.begin(), def.cellIndices.end());
                bool replaced = false;
                for (auto& existing : after) {
                    if (existing.name == def.name) { existing = std::move(def); replaced = true; break; }
                }
                if (!replaced) after.push_back(std::move(def));
            }

            const Guid128 ownerGuid = scene.guids()[sl];
            const u32 origMi = scene.meshIndices()[sl];
            u32 targetMi = origMi;
            const bool didCow = (meshes && origMi < meshes->size() && isMeshSlotShared(scene, id, origMi));
            if (didCow) {
                targetMi = static_cast<u32>(meshes->size());
                meshes->push_back((*meshes)[origMi]);
            }
            // Preserve direct multi-material mesh palettes when no materialTags_ exist (C-130 / C63-01).
            std::vector<u16> beforeTriMats;
            std::vector<Guid128> beforePalGuids;
            std::vector<u32> beforePalFallback;
            if (meshes && origMi < meshes->size()) {
                const auto& origCm = (*meshes)[origMi];
                beforeTriMats = origCm.triMaterialIds;
                beforePalFallback = origCm.materialPalette;
                beforePalGuids.reserve(origCm.materialPalette.size());
                for (u32 pm : origCm.materialPalette) {
                    beforePalGuids.push_back(pm < scene.materials().size() ? scene.materials()[pm].uid : Guid128{});
                }
            }
            auto applySurfs = [meshes, ownerGuid, origMi, targetMi, didCow,
                               beforeTriMats = std::move(beforeTriMats),
                               beforePalGuids = std::move(beforePalGuids),
                               beforePalFallback = std::move(beforePalFallback)](
                SceneStore& self, const std::vector<NamedSurfaceDef>& s, bool isUndoStep) {
                const EntityId eid = self.findByGuid(ownerGuid);
                if (!eid.isValid() || !self.isAlive(eid)) return;
                self.setNamedSurfaces(eid, s);
                auto* liveMeshes = self.canonicalMeshesMut() ? self.canonicalMeshesMut() : meshes;
                if (liveMeshes) {
                    const u32 desiredMi = isUndoStep ? origMi : targetMi;
                    if (didCow && desiredMi < liveMeshes->size()) {
                        self.setMeshIndex(eid, desiredMi, (*liveMeshes)[desiredMi].sphere);
                    }
                    if (!(didCow && isUndoStep)) {
                        const u32 mIdx = self.meshIndices()[self.toDense(eid)];
                        if (mIdx < liveMeshes->size()) {
                            auto& m = (*liveMeshes)[mIdx];
                            const auto* tags = self.materialTags(eid);
                            if (tags && !tags->empty()) {
                                m.triMaterialIds.clear();
                                m.materialPalette.clear();
                                self.applyMaterialTagsToMesh(eid, m);
                            } else if (!beforeTriMats.empty() && !beforePalGuids.empty()) {
                                m.triMaterialIds = beforeTriMats;
                                m.materialPalette.resize(beforePalGuids.size());
                                for (size_t pi = 0; pi < beforePalGuids.size(); ++pi) {
                                    const u32 resolved = beforePalGuids[pi].isValid()
                                        ? self.findMaterialByGuid(beforePalGuids[pi]) : kInvalidU32;
                                    m.materialPalette[pi] = (resolved != kInvalidU32)
                                        ? resolved
                                        : (pi < beforePalFallback.size() && beforePalFallback[pi] < self.materials().size()
                                               ? beforePalFallback[pi] : 0u);
                                }
                            }
                        }
                    }
                }
                self.markMeshPaletteDirty();
            };
            applySurfs(scene, after, false);
            HistoryCustomOp op{};
            op.approxBytes = 256u * (before.size() + after.size() + 1u);
            if (meshes && origMi < meshes->size()) op.meshLeases.push_back(origMi);
            if (didCow && targetMi != origMi) op.meshLeases.push_back(targetMi);
            op.sceneUndoFn = [applySurfs, b = std::move(before)](SceneStore& self) { applySurfs(self, b, true); };
            op.sceneRedoFn = [applySurfs, a = std::move(after)](SceneStore& self) { applySurfs(self, a, false); };
            scene.commitHistory(HistoryEntry{"Edit Named Surfaces", {std::move(op)}});
            return {true, emitList()};
        });

    bus.registerCommand(
        {"diagnostics.materials", "Validate all material tags, named patch surfaces, and face masks across the scene or a single object before saving",
         {{"id", ArgType::EntityId, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            EntityId filter = EntityId::invalid();
            if (const auto* idp = CommandBus::getArg<EntityId>(args, "id"); idp && idp->isValid()) {
                if (!scene.isAlive(*idp)) return {false, "Entity not alive"};
                filter = *idp;
            }
            const auto warns = scene.validateMaterials(meshes, filter);
            u32 checkedObjects = 0u, checkedTags = 0u, checkedSurfaces = 0u;
            for (u32 i = 0; i < scene.count(); ++i) {
                const EntityId eid = scene.entityIds()[i];
                if (filter.isValid() && eid != filter) continue;
                ++checkedObjects;
                if (const auto* tags = scene.materialTags(eid)) checkedTags += static_cast<u32>(tags->size());
                if (const auto* ns = scene.namedSurfaces(eid)) checkedSurfaces += static_cast<u32>(ns->size());
            }
            std::ostringstream oss;
            oss << "{\"ok\":" << (warns.empty() ? "true" : "false")
                << ",\"valid\":" << (warns.empty() ? "true" : "false")
                << ",\"checkedObjects\":" << checkedObjects
                << ",\"checkedTags\":" << checkedTags
                << ",\"checkedSurfaces\":" << checkedSurfaces
                << ",\"warningCount\":" << warns.size()
                << ",\"warnings\":[";
            for (size_t i = 0; i < warns.size(); ++i) {
                if (i > 0u) oss << ",";
                const auto& w = warns[i];
                oss << "{\"id\":" << jsonEscapeStr(w.entityHash)
                    << ",\"name\":" << jsonEscapeStr(w.entityName)
                    << ",\"kind\":" << jsonEscapeStr(w.kind)
                    << ",\"tagUid\":" << jsonEscapeStr(w.tagUid)
                    << ",\"surface\":" << jsonEscapeStr(w.surface)
                    << ",\"message\":" << jsonEscapeStr(w.message)
                    << ",\"missingKeys\":[";
                for (size_t k = 0; k < w.missingKeys.size(); ++k) { if (k > 0u) oss << ","; oss << jsonEscapeStr(w.missingKeys[k]); }
                oss << "],\"outOfRangeCells\":[";
                for (size_t k = 0; k < w.outOfRangeCells.size(); ++k) { if (k > 0u) oss << ","; oss << w.outOfRangeCells[k]; }
                oss << "]}";
            }
            oss << "]}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"material.texture", "Assign, instance, or remove a texture slot on a non-default material (1 Undo)",
         {{"material", ArgType::String, true}, {"slot", ArgType::String, true}, {"url", ArgType::String, false},
          {"asset", ArgType::String, false}, {"base64", ArgType::String, false}, {"name", ArgType::String, false},
          {"channel", ArgType::String, false}, {"packed", ArgType::Bool, false}, {"remove", ArgType::Bool, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            u32 mid = kInvalidU32;
            if (!resolveMaterialToken(scene, *CommandBus::getArg<std::string>(args, "material"), mid) || mid >= scene.materials().size()) return {false, "Material not found"};
            const std::string slotS = toLowerCopy(*CommandBus::getArg<std::string>(args, "slot"));
            u32 slot = kInvalidU32;
            bool isNumericSlot = false;
            if (slotS == "0") { slot = kMapColor; isNumericSlot = true; }
            else if (slotS == "1") { slot = kMapOpacity; isNumericSlot = true; }
            else if (slotS == "2") { slot = kMapEmission; isNumericSlot = true; }
            else if (slotS == "3") { slot = kMapMetalRough; isNumericSlot = true; }
            else if (slotS == "4") { slot = kMapRough; isNumericSlot = true; }
            else if (slotS == "5") { slot = kMapMetal; isNumericSlot = true; }
            else if (slotS == "6") { slot = kMapNormal; isNumericSlot = true; }
            else if (slotS == "7") { slot = kMapAo; isNumericSlot = true; }
            else if (slotS == "basecolor" || slotS == "color" || slotS == "albedo") slot = kMapColor;
            else if (slotS == "opacity" || slotS == "alpha") slot = kMapOpacity;
            else if (slotS == "emissive" || slotS == "emission") slot = kMapEmission;
            else if (slotS == "metalrough" || slotS == "metalroughness" || slotS == "mr") slot = kMapMetalRough;
            else if (slotS == "roughness" || slotS == "rough") slot = kMapRough;
            else if (slotS == "metalness" || slotS == "metallic" || slotS == "metal") slot = kMapMetal;
            else if (slotS == "normal" || slotS == "bump") slot = kMapNormal;
            else if (slotS == "ao" || slotS == "occlusion") slot = kMapAo;
            if (slot >= kMapSlotCount) return {false, "Unsupported texture slot: " + slotS};

            std::optional<u32> reqChannel;
            if (const auto* chStr = CommandBus::getArg<std::string>(args, "channel"); chStr && !chStr->empty()) {
                const std::string ch = toLowerCopy(*chStr);
                if (ch == "r" || ch == "0") reqChannel = 0u;
                else if (ch == "g" || ch == "1") reqChannel = 1u;
                else if (ch == "b" || ch == "2") reqChannel = 2u;
                else if (ch == "a" || ch == "3") reqChannel = 3u;
                else if (ch == "l" || ch == "luma" || ch == "4") reqChannel = 4u;
                else return {false, "Unsupported texture channel: " + *chStr};
            }
            const bool packedOrm = CommandBus::getArg<bool>(args, "packed") ? *CommandBus::getArg<bool>(args, "packed") : false;

            if (const auto* rem = CommandBus::getArg<bool>(args, "remove"); rem && *rem) {
                if (!scene.clearMaterialMapWithUndo(mid, slot)) return {false, "Cannot modify Default material"};
                return {true, "Cleared texture slot"};
            }

            auto applyTextureBinding = [&](u32 aid) -> CommandResult {
                if (scene.isDefaultMaterial(mid)) return {false, "Default material is immutable"};
                const MaterialRecord before = scene.materials()[mid];
                MaterialRecord after = before;
                const Guid128 aGuid = scene.textureAssets()[aid].uid;
                if (packedOrm) {
                    after.mapAssets[kMapRough]      = aid;
                    after.mapGuids[kMapRough]       = aGuid;
                    after.mapAssets[kMapMetal]      = aid;
                    after.mapGuids[kMapMetal]       = aGuid;
                    after.mapAssets[kMapAo]         = aid;
                    after.mapGuids[kMapAo]          = aGuid;
                    after.mapAssets[kMapMetalRough] = kInvalidU32;
                    after.mapGuids[kMapMetalRough]  = Guid128{};
                    after.roughChannel = 1u; // G
                    after.metalChannel = 2u; // B
                    after.aoChannel    = 0u; // R
                } else {
                    after.mapAssets[slot] = aid;
                    after.mapGuids[slot]  = aGuid;
                    if (reqChannel) {
                        if (slot == kMapOpacity) after.opacityChannel = *reqChannel;
                        else if (slot == kMapRough) after.roughChannel = *reqChannel;
                        else if (slot == kMapMetal) after.metalChannel = *reqChannel;
                        else if (slot == kMapAo) after.aoChannel = *reqChannel;
                    }
                    if (slot == kMapNormal && !isNumericSlot && after.bump == 0.0) {
                        after.bump = 100.0;
                    }
                }
                const bool unchanged = (before.mapAssets == after.mapAssets &&
                                        before.mapGuids == after.mapGuids &&
                                        before.opacityChannel == after.opacityChannel &&
                                        before.roughChannel == after.roughChannel &&
                                        before.metalChannel == after.metalChannel &&
                                        before.aoChannel == after.aoChannel &&
                                        before.bump == after.bump);
                if (!unchanged) {
                    scene.updateMaterialWithUndo(mid, before, after);
                }
                return {true, "Assigned texture to slot " + slotS};
            };

            if (const auto* assetTok = CommandBus::getArg<std::string>(args, "asset"); assetTok && !assetTok->empty()) {
                u32 aid = kInvalidU32;
                for (u32 i = 0; i < scene.textureAssets().size(); ++i) {
                    if (scene.textureAssets()[i].uid.toHex() == *assetTok || std::to_string(i) == *assetTok) { aid = i; break; }
                }
                if (aid == kInvalidU32) return {false, "Texture asset not found"};
                return applyTextureBinding(aid);
            }
            const std::string* url = CommandBus::getArg<std::string>(args, "url");
            const std::string* b64 = CommandBus::getArg<std::string>(args, "base64");
            if ((url && !url->empty()) || (b64 && !b64->empty())) {
                if (scene.isDefaultMaterial(mid)) return {false, "Default material is immutable"};
                TextureAssetRecord rec{};
                rec.uid  = scene.allocateFreshGuid();
                rec.path = (url && !url->empty()) ? *url
                         : (CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : "embedded.png");
                if (b64 && !b64->empty()) {
                    if (!decodeBase64Any(*b64, rec.encodedBytes) || rec.encodedBytes.empty()) {
                        return {false, "Invalid base64 texture payload"};
                    }
                }
                const u32 aid = scene.addTextureAsset(std::move(rec));
                return applyTextureBinding(aid);
            }
            const auto& m = scene.materials()[mid];
            return {true, "{\"materialId\":" + std::to_string(mid) + ",\"slot\":" + jsonEscapeStr(slotS) +
                          ",\"assetId\":" + std::to_string(m.mapAssets[slot]) + "}"};
        });

    bus.registerCommand(
        {"tag.list", "List available tag kinds and tag summary across the scene", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            u32 morphCnt = 0, physCnt = 0, curvCnt = 0, matCnt = 0;
            for (u32 i = 0; i < scene.count(); ++i) {
                const EntityId eid = scene.entityIds()[i];
                if (scene.morphTag(eid)) ++morphCnt;
                if (scene.physicsTag(eid)) ++physCnt;
                if (const auto* cts = scene.curvatureTags(eid)) curvCnt += static_cast<u32>(cts->size());
                matCnt += static_cast<u32>(scene.collectEntityMaterialChips(eid).size());
            }
            std::ostringstream oss;
            oss << "{\"kinds\":[\"morph\",\"physics\",\"curvature\",\"material\"],"
                << "\"morph\":" << morphCnt << ",\"physics\":" << physCnt
                << ",\"curvature\":" << curvCnt << ",\"material\":" << matCnt << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"tag.read", "Read detailed state of a tag (kind: morph|physics|curvature) on entities",
         {{"ids", ArgType::EntityList, true}, {"kind", ArgType::String, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto& ids = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            if (ids.empty()) return {false, "ids must not be empty"};
            const std::string k = toLowerCopy(*CommandBus::getArg<std::string>(args, "kind"));
            std::ostringstream oss;
            oss << "{\"kind\":" << jsonEscapeStr(k) << ",\"items\":[";
            for (size_t i = 0; i < ids.size(); ++i) {
                const EntityId id = ids[i];
                if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
                if (i > 0) oss << ",";
                oss << "{\"id\":" << id.raw;
                if (k == "morph") {
                    const auto* mt = scene.morphTag(id);
                    oss << ",\"present\":" << (mt ? "true" : "false");
                    if (mt) oss << ",\"enabled\":" << (mt->enabled ? "true" : "false") << ",\"poses\":" << mt->poses.size();
                } else if (k == "physics") {
                    const auto* pt = scene.physicsTag(id);
                    oss << ",\"present\":" << (pt ? "true" : "false");
                    if (pt) oss << ",\"enabled\":" << (pt->enabled ? "true" : "false") << ",\"damping\":" << pt->damping;
                } else if (k == "curvature") {
                    const auto* cts = scene.curvatureTags(id);
                    oss << ",\"present\":" << (cts && !cts->empty() ? "true" : "false");
                    if (cts && !cts->empty()) oss << ",\"angleDeg\":" << (*cts)[0].angleDeg << ",\"retopology\":" << ((*cts)[0].retopology ? "true" : "false");
                } else {
                    return {false, "Unknown tag kind: " + k};
                }
                oss << "}";
            }
            oss << "]}";
            return {true, oss.str(), ids[0]};
        });

    bus.registerCommand(
        {"tag.set", "Create, enable, disable, or configure a tag (morph|physics|curvature) on entities",
         {{"ids", ArgType::EntityList, true}, {"kind", ArgType::String, true}, {"enabled", ArgType::Bool, true},
          {"uid", ArgType::String, false}, {"add", ArgType::Bool, false}, {"params", ArgType::Any, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const auto& ids = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            if (ids.empty()) return {false, "ids must not be empty"};
            const std::string k = toLowerCopy(*CommandBus::getArg<std::string>(args, "kind"));
            if (k != "morph" && k != "physics" && k != "curvature") {
                return {false, "Unknown tag kind: " + k};
            }
            for (EntityId id : ids) {
                if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            }
            const bool en = *CommandBus::getArg<bool>(args, "enabled");
            const ValueArgument pStr{args, "params"};
            const auto& pObj = pStr.value();
            const bool hasParams = (pStr && !pStr.emptyText());
            if (hasParams) {
                if (pObj.kind != FrameValue::Kind::Object) {
                    return {false, "params must be a JSON object"};
                }
                if (k == "physics") {
                    if (const FrameValue* dv = pObj.findKey("damping")) {
                        if (dv->kind != FrameValue::Kind::Double || !std::isfinite(dv->dblVal) || dv->dblVal < 0.0 || dv->dblVal > 1.0) {
                            return {false, "damping must be a finite number in [0, 1]"};
                        }
                    }
                    if (const FrameValue* sv = pObj.findKey("stiffness")) {
                        if (sv->kind != FrameValue::Kind::Double || !std::isfinite(sv->dblVal) || sv->dblVal < 0.0 || sv->dblVal > 1.0) {
                            return {false, "stiffness must be a finite number in [0, 1]"};
                        }
                    }
                    if (const FrameValue* bv = pObj.findKey("bendStiffness")) {
                        if (bv->kind != FrameValue::Kind::Double || !std::isfinite(bv->dblVal) || bv->dblVal < 0.0 || bv->dblVal > 1.0) {
                            return {false, "bendStiffness must be a finite number in [0, 1]"};
                        }
                    }
                    if (const FrameValue* fv = pObj.findKey("followStiffness")) {
                        if (fv->kind != FrameValue::Kind::Double || !std::isfinite(fv->dblVal) || fv->dblVal < 0.0 || fv->dblVal > 1.0) {
                            return {false, "followStiffness must be a finite number in [0, 1]"};
                        }
                    }
                    if (const FrameValue* dm = pObj.findKey("defaultMass")) {
                        if (dm->kind != FrameValue::Kind::Double || !std::isfinite(dm->dblVal) || dm->dblVal < 0.0) {
                            return {false, "defaultMass must be >= 0"};
                        }
                    }
                    if (const FrameValue* iv = pObj.findKey("substeps")) {
                        if (iv->kind != FrameValue::Kind::Double || !std::isfinite(iv->dblVal) || iv->dblVal < 1.0) {
                            return {false, "substeps must be a finite number >= 1"};
                        }
                    }
                    if (const FrameValue* gv = pObj.findKey("gravity")) {
                        if (gv->kind != FrameValue::Kind::Array || gv->arrayVal.size() != 3u) {
                            return {false, "gravity must be a 3-element numeric array"};
                        }
                        for (size_t gi = 0u; gi < 3u; ++gi) {
                            if (gv->arrayVal[gi].kind != FrameValue::Kind::Double || !std::isfinite(gv->arrayVal[gi].dblVal)) {
                                return {false, "gravity elements must be finite numbers"};
                            }
                        }
                    }
                } else if (k == "curvature") {
                    if (const FrameValue* sv = pObj.findKey("smooth")) {
                        if (sv->kind != FrameValue::Kind::Double || !std::isfinite(sv->dblVal) || sv->dblVal < 0.0) {
                            return {false, "smooth must be non-negative"};
                        }
                    }
                    if (const FrameValue* av = pObj.findKey("angle")) {
                        if (av->kind != FrameValue::Kind::Double || !std::isfinite(av->dblVal) || av->dblVal <= 0.0) {
                            return {false, "angle must be a positive finite number"};
                        }
                    }
                    if (const FrameValue* dv = pObj.findKey("deviation")) {
                        if (dv->kind != FrameValue::Kind::Double || !std::isfinite(dv->dblVal) || dv->dblVal < 0.0) {
                            return {false, "deviation must be non-negative"};
                        }
                    }
                    if (const FrameValue* mv = pObj.findKey("mode")) {
                        if (mv->kind != FrameValue::Kind::String) {
                            return {false, "Curvature mode must be 'bend' or 'gaussian'", {}, "INVALID_ARGUMENT"};
                        }
                        const std::string mlo = toLowerCopy(mv->strVal);
                        if (mlo != "bend" && mlo != "gaussian") {
                            return {false, "Unknown curvature mode: " + mv->strVal, {}, "INVALID_ARGUMENT"};
                        }
                    }
                }
            }

            if (k == "morph") {
                for (EntityId id : ids) {
                    const EntityKind ek = scene.kinds()[scene.toDense(id)];
                    if (!scene.resolveSplineSource(id).isValid() &&
                        ek != EntityKind::Mesh && ek != EntityKind::Spline && ek != EntityKind::SplinePatch) {
                        return {false, "Morph tag requires a polygon Mesh, Spline, or SplinePatch", {}, "UNSUPPORTED"};
                    }
                }
            } else if (k == "physics") {
                for (EntityId id : ids) {
                    const EntityKind ek = scene.kinds()[scene.toDense(id)];
                    if (!scene.resolveSplineSource(id).isValid() &&
                        ek != EntityKind::Spline && ek != EntityKind::SplinePatch) {
                        return {false, "Physics tag requires a Spline or SplinePatch", {}, "UNSUPPORTED"};
                    }
                }
            }

            struct TagSnap {
                Guid128 guid{};
                std::optional<MorphTag>                  morph;
                std::optional<SplinePhysicsTag>          physics;
                std::optional<std::vector<CurvatureTag>> curvature;
            };
            auto captureTag = [&](EntityId id) -> TagSnap {
                TagSnap s{};
                s.guid = scene.guids()[scene.toDense(id)];
                if (k == "morph") {
                    if (const auto* mt = scene.morphTag(id)) s.morph = *mt;
                } else if (k == "physics") {
                    if (const auto* pt = scene.physicsTag(id)) s.physics = *pt;
                } else if (k == "curvature") {
                    if (const auto* cts = scene.curvatureTags(id)) s.curvature = *cts;
                }
                return s;
            };
            auto restoreTag = [k](SceneStore& self, const TagSnap& s) {
                const EntityId eid = self.findByGuid(s.guid);
                if (!eid.isValid() || !self.isAlive(eid)) return;
                if (k == "morph") {
                    if (s.morph) self.ensureMorphTag(eid) = *s.morph;
                    else self.removeMorphTag(eid);
                } else if (k == "physics") {
                    if (s.physics) self.ensurePhysicsTag(eid) = *s.physics;
                    else self.removePhysicsTag(eid);
                } else if (k == "curvature") {
                    self.removeCurvatureTag(eid);
                    if (s.curvature) {
                        for (const auto& ct : *s.curvature) self.addCurvatureTag(eid, ct);
                    }
                }
                self.markCadDirty();
            };

            std::vector<TagSnap> beforeSnaps;
            beforeSnaps.reserve(ids.size());
            for (EntityId id : ids) beforeSnaps.push_back(captureTag(id));

            bool anyTagChanged = false;
            for (EntityId id : ids) {
                if (k == "morph") {
                    const bool existed = (scene.morphTag(id) != nullptr);
                    const bool prevEn = existed && scene.morphTag(id)->enabled;
                    if (!existed || prevEn != en) anyTagChanged = true;
                    auto& mt = scene.ensureMorphTag(id);
                    if (!existed) {
                        const EntityId splineSrc = scene.resolveSplineSource(id);
                        if (splineSrc.isValid()) {
                            if (const auto* sd = scene.splineData(splineSrc)) mt.captureSplineRest(sd->cage);
                        } else {
                            const u32 mi = scene.meshIndices()[scene.toDense(id)];
                            if (meshes && mi < meshes->size()) mt.capturePolygonRest((*meshes)[mi]);
                        }
                    }
                    mt.enabled = en;
                } else if (k == "physics") {
                    const bool existed = (scene.physicsTag(id) != nullptr);
                    const SplinePhysicsTag prevCopy = existed ? *scene.physicsTag(id) : SplinePhysicsTag{};
                    auto& pt = scene.ensurePhysicsTag(id);
                    pt.enabled = en;
                    if (hasParams) {
                        if (const FrameValue* dv = pObj.findKey("damping"); dv && dv->kind == FrameValue::Kind::Double && std::isfinite(dv->dblVal)) {
                            pt.damping = std::clamp(dv->dblVal, 0.0, 1.0);
                        }
                        if (const FrameValue* sv = pObj.findKey("stiffness"); sv && sv->kind == FrameValue::Kind::Double && std::isfinite(sv->dblVal)) {
                            pt.stretchStiff = std::clamp(sv->dblVal, 0.0, 1.0);
                        }
                        if (const FrameValue* bv = pObj.findKey("bendStiffness"); bv && bv->kind == FrameValue::Kind::Double && std::isfinite(bv->dblVal)) {
                            pt.bendStiff = std::clamp(bv->dblVal, 0.0, 1.0);
                        }
                        if (const FrameValue* fv = pObj.findKey("followStiffness"); fv && fv->kind == FrameValue::Kind::Double && std::isfinite(fv->dblVal)) {
                            pt.followStiff = std::clamp(fv->dblVal, 0.0, 1.0);
                        }
                        if (const FrameValue* mv = pObj.findKey("defaultMass"); mv && mv->kind == FrameValue::Kind::Double && std::isfinite(mv->dblVal)) {
                            pt.vertexMass = mv->dblVal;
                            if (const auto* data = scene.splineData(scene.resolveSplineSource(id))) pt.syncNamedMasses(data->cage);
                        }
                        if (const FrameValue* iv = pObj.findKey("substeps"); iv && iv->kind == FrameValue::Kind::Double && std::isfinite(iv->dblVal)) {
                            pt.iterations = static_cast<u32>(std::clamp(std::round(iv->dblVal), 1.0, 32.0));
                        }
                        if (const FrameValue* gv = pObj.findKey("gravity"); gv && gv->kind == FrameValue::Kind::Array && gv->arrayVal.size() == 3u &&
                            gv->arrayVal[0].kind == FrameValue::Kind::Double && gv->arrayVal[1].kind == FrameValue::Kind::Double && gv->arrayVal[2].kind == FrameValue::Kind::Double &&
                            std::isfinite(gv->arrayVal[0].dblVal) && std::isfinite(gv->arrayVal[1].dblVal) && std::isfinite(gv->arrayVal[2].dblVal)) {
                            pt.gravity = Vec3d{gv->arrayVal[0].dblVal, gv->arrayVal[1].dblVal, gv->arrayVal[2].dblVal} * 0.001;
                        }
                    }
                    if (!existed || pt.enabled != prevCopy.enabled || pt.damping != prevCopy.damping ||
                        pt.stretchStiff != prevCopy.stretchStiff || pt.bendStiff != prevCopy.bendStiff ||
                        pt.followStiff != prevCopy.followStiff || pt.vertexMass != prevCopy.vertexMass ||
                        pt.iterations != prevCopy.iterations || pt.gravity.x != prevCopy.gravity.x ||
                        pt.gravity.y != prevCopy.gravity.y || pt.gravity.z != prevCopy.gravity.z ||
                        pt.vertexMasses != prevCopy.vertexMasses) {
                        anyTagChanged = true;
                    }
                } else if (k == "curvature") {
                    const bool existed = (scene.curvatureTags(id) != nullptr && !scene.curvatureTags(id)->empty());
                    const CurvatureTag prevCopy = existed ? scene.curvatureTags(id)->front() : CurvatureTag{};
                    auto& ct = scene.ensureCurvatureTag(id);
                    ct.retopology = en;
                    if (hasParams) {
                        if (const FrameValue* av = pObj.findKey("angle"); av && av->kind == FrameValue::Kind::Double) {
                            ct.angleDeg = std::clamp(av->dblVal, 1.0, 60.0);
                        }
                        if (const FrameValue* sv = pObj.findKey("smooth"); sv && sv->kind == FrameValue::Kind::Double) {
                            ct.smooth = std::max(0.0, sv->dblVal * 0.001);
                        }
                        if (const FrameValue* dv = pObj.findKey("deviation"); dv && dv->kind == FrameValue::Kind::Double) {
                            ct.deviation = std::max(0.0, dv->dblVal * 0.001);
                        }
                        if (const FrameValue* mv = pObj.findKey("mode"); mv && mv->kind == FrameValue::Kind::String) {
                            ct.mode = (toLowerCopy(mv->strVal) == "gaussian") ? CurvatureMode::Gaussian : CurvatureMode::Bend;
                        }
                    }
                    if (!existed || ct.retopology != prevCopy.retopology || ct.angleDeg != prevCopy.angleDeg ||
                        ct.smooth != prevCopy.smooth || ct.deviation != prevCopy.deviation || ct.mode != prevCopy.mode) {
                        anyTagChanged = true;
                        scene.markCadDirty();
                    }
                }
            }

            if (!anyTagChanged) {
                return {true, "Updated " + k + " tag", ids[0]};
            }

            std::vector<TagSnap> afterSnaps;
            afterSnaps.reserve(ids.size());
            for (EntityId id : ids) afterSnaps.push_back(captureTag(id));

            HistoryEntry he{};
            he.label = "Set " + k + " Tag";
            HistoryCustomOp op{};
            op.approxBytes = 512u * ids.size();
            op.sceneUndoFn = [restoreTag, bs = std::move(beforeSnaps)](SceneStore& self) {
                for (const auto& s : bs) restoreTag(self, s);
            };
            op.sceneRedoFn = [restoreTag, as = std::move(afterSnaps)](SceneStore& self) {
                for (const auto& s : as) restoreTag(self, s);
            };
            he.ops.push_back(std::move(op));
            scene.commitHistory(std::move(he));
            return {true, "Updated " + k + " tag", ids[0]};
        });

    // =========================================================================
    // 6. Morph & Physics (exact Web canonical schemas)
    // =========================================================================
    bus.registerCommand(
        {"morph.edit", "Inspect or edit MorphTag poses, mode, weights, interpolation, regions, solve, or reference",
         {{"id", ArgType::EntityId, true}, {"action", ArgType::String, true}, {"name", ArgType::String, false},
          {"pose", ArgType::String, false}, {"mode", ArgType::String, false}, {"values", ArgType::Any, false},
          {"deltas", ArgType::Any, false}, {"regions", ArgType::Any, false}, {"frame", ArgType::Int, false},
          {"min", ArgType::Double, false}, {"max", ArgType::Double, false}, {"interpolation", ArgType::String, false},
          {"nativeCurves", ArgType::Bool, false}, {"groups", ArgType::Any, false}, {"reference", ArgType::Bool, false}}},
        [&scene, meshes, state, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const std::string act = toLowerCopy(*CommandBus::getArg<std::string>(args, "action"));

            auto formatTagJson = [](const MorphTag& mt) -> std::string {
                std::ostringstream oss;
                oss.precision(15);
                const char* modeStr = (mt.mode == MorphMode::Solve) ? "Solve" : (mt.mode == MorphMode::Edit ? "Edit" : "Modelling");
                oss << "{\"uid\":" << jsonEscapeStr(mt.uid)
                    << ",\"kind\":\"morph\""
                    << ",\"domain\":" << jsonEscapeStr(mt.isSplineDomain ? "spline" : "polygon")
                    << ",\"active\":" << (mt.activePoseId.empty() ? "null" : jsonEscapeStr(mt.activePoseId))
                    << ",\"params\":{\"mode\":" << jsonEscapeStr(modeStr);
                for (const auto& p : mt.poses) {
                    oss << "," << jsonEscapeStr(p.name) << ":" << p.weight;
                }
                oss << "},\"poses\":[";
                for (size_t i = 0; i < mt.poses.size(); ++i) {
                    const auto& p = mt.poses[i];
                    if (i > 0u) oss << ",";
                    const char* interpStr = (p.interp == MorphInterp::Arc) ? "Arc" : (p.interp == MorphInterp::Spline ? "Spline" : "Linear");
                    oss << "{\"id\":" << jsonEscapeStr(p.id)
                        << ",\"name\":" << jsonEscapeStr(p.name)
                        << ",\"weight\":" << p.weight
                        << ",\"min\":" << p.minWeight
                        << ",\"max\":" << p.maxWeight
                        << ",\"interpolation\":" << jsonEscapeStr(interpStr)
                        << ",\"nativeCurves\":" << (p.nativeCurves ? "true" : "false")
                        << ",\"keyCount\":" << p.keys.size()
                        << ",\"deltaCount\":" << (p.deltas.size() + p.handleDeltas.size())
                        << ",\"groupCount\":" << p.transformGroups.size()
                        << "}";
                }
                oss << "]}";
                return oss.str();
            };

            if (act == "inspect") {
                const auto* mt = scene.morphTag(id);
                if (!mt) return {true, "{\"present\":false,\"poses\":[]}", id};
                std::ostringstream oss;
                oss.precision(15);
                oss << "{\"present\":true,\"enabled\":" << (mt->enabled ? "true" : "false")
                    << ",\"domain\":" << jsonEscapeStr(mt->isSplineDomain ? "spline" : "polygon")
                    << ",\"mode\":" << jsonEscapeStr(mt->mode == MorphMode::Solve ? "Solve" : (mt->mode == MorphMode::Edit ? "Edit" : "Modelling"))
                    << ",\"hasReference\":" << ((!mt->restCage.vertices.empty() || !mt->restPositions.empty()) ? "true" : "false")
                    << ",\"tag\":" << formatTagJson(*mt)
                    << ",\"poses\":[";
                for (size_t i = 0; i < mt->poses.size(); ++i) {
                    if (i > 0) oss << ",";
                    oss << "{\"id\":" << jsonEscapeStr(mt->poses[i].id)
                        << ",\"name\":" << jsonEscapeStr(mt->poses[i].name)
                        << ",\"weight\":" << mt->poses[i].weight << "}";
                }
                oss << "]}";
                return {true, oss.str(), id};
            }

            struct MorphSnap {
                Guid128                       guid{};
                std::optional<MorphTag>       tag;
                u32                           meshIdx = kInvalidU32;
                std::optional<CanonicalMesh>  mesh;
                std::optional<SplineNodeData> spline;
                Guid128                       splineOwnerGuid{};
                std::vector<AnimationTrack>   ownerAnimTracks;
                TimelineState                 timeline{};

                u64 retainedBytes() const {
                    u64 bytes = sizeof(*this) + store_detail::vectorHeapBytes(ownerAnimTracks);
                    if (mesh) bytes += canonicalMeshHeapBytes(*mesh);
                    if (tag) bytes += morphTagHeapBytes(*tag);
                    if (spline) bytes += store_detail::splineCageHeapBytes(spline->cage);
                    for (const auto& track : ownerAnimTracks) {
                        bytes += store_detail::vectorHeapBytes(track.keys) + store_detail::stringHeapBytes(track.propertyPath);
                    }
                    return bytes;
                }
            };
            auto captureMorphSnap = [&]() -> MorphSnap {
                MorphSnap s{};
                s.guid = scene.guids()[scene.toDense(id)];
                if (const auto* cur = scene.morphTag(id)) s.tag = *cur;
                s.meshIdx = scene.meshIndices()[scene.toDense(id)];
                if (meshes && s.meshIdx < meshes->size()) s.mesh = (*meshes)[s.meshIdx];
                const EntityId spSrc = scene.resolveSplineSource(id);
                const EntityId spOwner = spSrc.isValid() ? spSrc : id;
                if (spOwner.isValid() && scene.isAlive(spOwner)) {
                    s.splineOwnerGuid = scene.guids()[scene.toDense(spOwner)];
                    if (const auto* sd = scene.splineData(spOwner)) s.spline = *sd;
                }
                for (const auto& tr : scene.animation().tracks()) {
                    if (tr.targetGuid == s.guid) s.ownerAnimTracks.push_back(tr);
                }
                s.timeline = scene.animation().timeline();
                return s;
            };
            auto restoreMorphSnap = [meshes](SceneStore& self, const MorphSnap& s, bool restoreAnimTracks, bool restoreTimeline) {
                const EntityId eid = self.findByGuid(s.guid);
                if (!eid.isValid() || !self.isAlive(eid)) return;
                if (s.tag) self.ensureMorphTag(eid) = *s.tag;
                else self.removeMorphTag(eid);
                if (s.mesh && meshes && s.meshIdx < meshes->size()) {
                    (*meshes)[s.meshIdx] = *s.mesh;
                    self.setMeshIndex(eid, s.meshIdx, (*meshes)[s.meshIdx].sphere);
                }
                if (s.spline && s.splineOwnerGuid.isValid()) {
                    const EntityId spOwner = self.findByGuid(s.splineOwnerGuid);
                    if (spOwner.isValid() && self.isAlive(spOwner)) {
                        self.setSplineData(spOwner, *s.spline, false);
                    }
                }
                if (restoreAnimTracks) {
                    auto& trks = self.animation().tracksMut();
                    std::erase_if(trks, [&](const AnimationTrack& t) { return t.targetGuid == s.guid; });
                    trks.insert(trks.end(), s.ownerAnimTracks.begin(), s.ownerAnimTracks.end());
                }
                if (restoreTimeline) {
                    self.animation().timeline() = s.timeline;
                }
                self.markCadDirty();
            };
            MorphSnap before = captureMorphSnap();
            auto commitMorphUndo = [&](const std::string& label) {
                MorphSnap after = captureMorphSnap();
                const bool animChanged = [&]() {
                    if (before.ownerAnimTracks.size() != after.ownerAnimTracks.size()) return true;
                    for (size_t i = 0u; i < before.ownerAnimTracks.size(); ++i) {
                        if (before.ownerAnimTracks[i].propertyPath != after.ownerAnimTracks[i].propertyPath ||
                            before.ownerAnimTracks[i].channel != after.ownerAnimTracks[i].channel ||
                            before.ownerAnimTracks[i].keys.size() != after.ownerAnimTracks[i].keys.size()) return true;
                    }
                    return false;
                }();
                const bool tlChanged = (before.timeline.startFrame != after.timeline.startFrame ||
                                        before.timeline.endFrame != after.timeline.endFrame ||
                                        before.timeline.currentFrame != after.timeline.currentFrame ||
                                        before.timeline.loop != after.timeline.loop);
                HistoryEntry he{};
                he.label = label;
                HistoryCustomOp op{};
                op.approxBytes = before.retainedBytes() + after.retainedBytes();
                if (before.meshIdx != kInvalidU32) op.meshLeases.push_back(before.meshIdx);
                if (after.meshIdx != kInvalidU32 && after.meshIdx != before.meshIdx) op.meshLeases.push_back(after.meshIdx);
                op.sceneUndoFn = [restoreMorphSnap, b = std::move(before), animChanged, tlChanged](SceneStore& self) {
                    restoreMorphSnap(self, b, animChanged, tlChanged);
                };
                op.sceneRedoFn = [restoreMorphSnap, a = std::move(after), animChanged, tlChanged](SceneStore& self) {
                    restoreMorphSnap(self, a, animChanged, tlChanged);
                };
                he.ops.push_back(std::move(op));
                scene.commitHistory(std::move(he));
            };
            auto evalNow = [&]() {
                scene.markCadDirty();
                if (meshes) {
                    std::vector<u32> reb;
                    scene.evaluateCadGenerators(*meshes, reb);
                }
            };

            if (act == "addtag" || act == "create") {
                const EntityKind ek = scene.kinds()[scene.toDense(id)];
                const EntityId splineSrc = scene.resolveSplineSource(id);
                if (!splineSrc.isValid() && ek != EntityKind::Mesh && ek != EntityKind::Spline && ek != EntityKind::SplinePatch) {
                    return {false, "Morph tag requires a polygon Mesh, Spline, or SplinePatch"};
                }
                auto& mt = scene.ensureMorphTag(id);
                if (mt.uid.empty()) mt.uid = scene.allocateFreshGuid().toHex();
                if (splineSrc.isValid()) {
                    if (const auto* sd = scene.splineData(splineSrc)) mt.captureSplineRest(sd->cage);
                } else {
                    const u32 mi = scene.meshIndices()[scene.toDense(id)];
                    if (meshes && mi < meshes->size()) mt.capturePolygonRest((*meshes)[mi]);
                }
                commitMorphUndo("Attach Morph Tag");
                return {true, "{\"tag\":" + formatTagJson(mt) + "}", id};
            }

            auto* mt = scene.morphTag(id);
            if (!mt) return {false, "Entity has no MorphTag"};

            auto resolvePoseIdx = [&](const std::string* tok) -> u32 {
                if (tok && !tok->empty()) {
                    for (u32 i = 0; i < mt->poses.size(); ++i) {
                        if (mt->poses[i].id == *tok || mt->poses[i].name == *tok) return i;
                    }
                    char* end = nullptr;
                    const long v = std::strtol(tok->c_str(), &end, 10);
                    if (end && *end == '\0' && v >= 0 && static_cast<size_t>(v) < mt->poses.size()) return static_cast<u32>(v);
                    return kInvalidU32;
                }
                if (!mt->activePoseId.empty()) {
                    for (u32 i = 0; i < mt->poses.size(); ++i) {
                        if (mt->poses[i].id == mt->activePoseId) return i;
                    }
                }
                return (mt->activePoseIndex < mt->poses.size()) ? mt->activePoseIndex : (mt->poses.empty() ? kInvalidU32 : 0u);
            };
            const std::string* poseTok = CommandBus::getArg<std::string>(args, "pose");

            if (act == "add" || act == "newpose") {
                const f64 mn = readDouble(args, "min", 0.0);
                const f64 mx = readDouble(args, "max", 1.0);
                if (!std::isfinite(mn) || !std::isfinite(mx) || mx <= mn) {
                    return {false, "Invalid Morph limits"};
                }
                const std::string nm = CommandBus::getArg<std::string>(args, "name")
                                           ? *CommandBus::getArg<std::string>(args, "name")
                                           : ("Morph " + std::to_string(mt->poses.size() + 1u));
                for (const auto& ex : mt->poses) {
                    if (ex.name == nm) return {false, "Morph name already exists"};
                }
                MorphInterp interp = MorphInterp::Arc;
                if (const auto* is = CommandBus::getArg<std::string>(args, "interpolation"); is && !is->empty()) {
                    const std::string lo = toLowerCopy(*is);
                    if (lo == "linear") interp = MorphInterp::Linear;
                    else if (lo == "spline") interp = MorphInterp::Spline;
                    else if (lo == "arc") interp = MorphInterp::Arc;
                    else return {false, "Unknown Morph interpolation: " + *is};
                }
                MorphPose p{};
                p.id = scene.allocateFreshGuid().toHex();
                p.name = nm;
                p.minWeight = mn;
                p.maxWeight = mx;
                p.interp = interp;
                if (const auto* nc = CommandBus::getArg<bool>(args, "nativeCurves")) p.nativeCurves = *nc;
                p.hasKeysField = true;
                MorphKeyFrame k0{};
                k0.q = 0.0;
                p.keys.push_back(std::move(k0));
                mt->poses.push_back(std::move(p));
                mt->activePoseIndex = static_cast<u32>(mt->poses.size() - 1u);
                mt->activePoseId = mt->poses.back().id;
                ++mt->evalRevision;
                commitMorphUndo("Add Morph Pose");
                return {true, "{\"tag\":" + formatTagJson(*mt) + "}", id};
            }

            if (act == "capturepose" || act == "addpose" || act == "capture") {
                const EntityId splineSrc = scene.resolveSplineSource(id);
                if (act == "capture" && !mt->poses.empty()) {
                    const u32 idx = resolvePoseIdx(poseTok);
                    if (idx >= mt->poses.size()) return {false, "Pose not found"};
                    auto& pose = mt->poses[idx];
                    const morph_math::ReferenceData ref = mt->buildReferenceData();
                    morph_math::PointMap target = morph_math::extractPoints(ref);
                    if (mt->isSplineDomain && splineSrc.isValid()) {
                        if (const auto* sd = scene.splineData(splineSrc)) {
                            MorphTag tmpTag = *mt;
                            tmpTag.restCage = sd->cage;
                            target = morph_math::extractPoints(tmpTag.buildReferenceData());
                        }
                    } else {
                        const u32 mi = scene.meshIndices()[scene.toDense(id)];
                        if (meshes && mi < meshes->size()) {
                            const auto& cm = (*meshes)[mi];
                            if (!mt->polygonLogicalAliases.empty()) {
                                for (size_t li = 0; li < mt->polygonLogicalAliases.size() && li < ref.vertices.size(); ++li) {
                                    for (u32 alias : mt->polygonLogicalAliases[li]) {
                                        if (alias < cm.positions.size()) {
                                            const Vec3f& pt = cm.positions[alias];
                                            target.set(ref.vertices[li].first, {pt.x, pt.y, pt.z});
                                            break;
                                        }
                                    }
                                }
                            } else {
                                for (size_t vi = 0; vi < cm.positions.size() && vi < ref.vertices.size(); ++vi) {
                                    const Vec3f& pt = cm.positions[vi];
                                    target.set(ref.vertices[vi].first, {pt.x, pt.y, pt.z});
                                }
                            }
                        }
                    }
                    const f64 q = pose.maxWeight;
                    morph_math::MorphKey captured{};
                    std::string err;
                    if (!morph_math::capturePoseKey(ref, target, q, captured, &err)) {
                        return {false, err.empty() ? "Morph capture failed" : err};
                    }
                    if (pose.keys.empty()) {
                        MorphKeyFrame k0{};
                        k0.q = pose.minWeight;
                        pose.keys.push_back(std::move(k0));
                    }
                    pose.keys.erase(
                        std::remove_if(pose.keys.begin(), pose.keys.end(),
                                       [q](const MorphKeyFrame& k) { return std::abs(k.q - q) <= 1e-9; }),
                        pose.keys.end());
                    pose.keys.push_back(std::move(captured));
                    std::sort(pose.keys.begin(), pose.keys.end(), [](const MorphKeyFrame& a, const MorphKeyFrame& b) { return a.q < b.q; });
                    pose.hasKeysField = true;
                    pose.deltas.clear();
                    pose.handleDeltas.clear();
                    ++mt->evalRevision;
                    commitMorphUndo("Capture Morph Pose");
                    return {true, "{\"tag\":" + formatTagJson(*mt) + "}", id};
                }
                const std::string nm = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : ("Pose " + std::to_string(mt->poses.size() + 1));
                if (mt->isSplineDomain && splineSrc.isValid()) {
                    if (const auto* sd = scene.splineData(splineSrc)) mt->addPoseFromSpline(sd->cage, nm);
                } else {
                    const u32 mi = scene.meshIndices()[scene.toDense(id)];
                    if (meshes && mi < meshes->size()) mt->addPoseFromPolygon((*meshes)[mi], nm);
                    else if (const auto* sd = scene.splineData(id)) mt->addPoseFromSpline(sd->cage, nm);
                }
                mt->activePoseIndex = static_cast<u32>(mt->poses.size() - 1u);
                mt->activePoseId = mt->poses.back().id;
                commitMorphUndo("Add Morph Pose");
                return {true, "{\"tag\":" + formatTagJson(*mt) + "}", id};
            }

            if (act == "setmode" || act == "mode") {
                const auto* modeArg = CommandBus::getArg<std::string>(args, "mode");
                if (!modeArg || modeArg->empty()) return {false, "mode is required (Solve|Edit|Modelling)"};
                const std::string m = toLowerCopy(*modeArg);
                const MorphMode prevMode = mt->mode;
                if (m == "solve" || m == "edit" || m == "modelling" || m == "modeling") {
                    if (prevMode == MorphMode::Modelling && m != "modelling" && m != "modeling") {
                        const EntityId splineSrc = scene.resolveSplineSource(id);
                        if (mt->isSplineDomain && splineSrc.isValid()) {
                            if (const auto* sd = scene.splineData(splineSrc)) mt->adaptSplineReference(sd->cage);
                        } else {
                            const u32 mi = scene.meshIndices()[scene.toDense(id)];
                            if (meshes && mi < meshes->size()) mt->adaptPolygonReference((*meshes)[mi]);
                        }
                    }
                    if (m == "edit") {
                        scene.enterMorphEditSession(id);
                    } else {
                        if (mt->editSession.active) scene.exitMorphEditSession(id);
                        mt->mode = (m == "solve") ? MorphMode::Solve : MorphMode::Modelling;
                    }
                } else {
                    return {false, "Unknown Morph mode: " + *modeArg + " (expected Solve|Edit|Modelling)"};
                }
                evalNow();
                commitMorphUndo("Set Morph Mode");
                return {true, "{\"tag\":" + formatTagJson(*mt) + "}", id};
            }

            if (act == "solve") {
                if (mt->mode != MorphMode::Solve || mt->poses.empty()) {
                    return {true, "{\"tag\":" + formatTagJson(*mt) + "}", id};
                }
                const morph_math::MorphModel model = mt->buildMathModel(-1, 1.0);
                const morph_math::PointMap restPts = morph_math::extractPoints(model.reference);
                morph_math::PointMap observed = restPts;
                const EntityId splineSrc = scene.resolveSplineSource(id);
                if (mt->isSplineDomain && splineSrc.isValid()) {
                    if (const auto* sd = scene.splineData(splineSrc)) {
                        MorphTag tmpTag = *mt;
                        tmpTag.restCage = sd->cage;
                        observed = morph_math::extractPoints(tmpTag.buildReferenceData());
                    }
                } else {
                    const u32 mi = scene.meshIndices()[scene.toDense(id)];
                    if (meshes && mi < meshes->size()) {
                        const auto& cm = (*meshes)[mi];
                        if (!mt->polygonLogicalAliases.empty()) {
                            for (size_t li = 0; li < mt->polygonLogicalAliases.size() && li < model.reference.vertices.size(); ++li) {
                                for (u32 alias : mt->polygonLogicalAliases[li]) {
                                    if (alias < cm.positions.size()) {
                                        const Vec3f& pt = cm.positions[alias];
                                        observed.set(model.reference.vertices[li].first, {pt.x, pt.y, pt.z});
                                        break;
                                    }
                                }
                            }
                        } else {
                            for (size_t vi = 0; vi < cm.positions.size() && vi < model.reference.vertices.size(); ++vi) {
                                const Vec3f& pt = cm.positions[vi];
                                observed.set(model.reference.vertices[vi].first, {pt.x, pt.y, pt.z});
                            }
                        }
                    }
                }
                std::vector<morph_math::InverseTarget> targets;
                std::unordered_set<std::string> seen;
                if (state && !state->selectedComponents.empty()) {
                    for (const auto& c : state->selectedComponents) {
                        std::string k = morph_math::mathKeyFromRaw(c);
                        if (!mt->isSplineDomain && !mt->polygonVertexIds.empty()) {
                            char* ep = nullptr;
                            const long iv = std::strtol(k.c_str(), &ep, 10);
                            if (ep && *ep == '\0' && iv >= 0 && static_cast<size_t>(iv) < mt->polygonVertexIds.size()) {
                                k = mt->polygonVertexIds[static_cast<size_t>(iv)];
                            }
                        }
                        if (const Vec3d* obs = observed.find(k); obs && restPts.contains(k) && seen.insert(k).second) {
                            targets.push_back({k, *obs, 1.0});
                        }
                    }
                }
                if (targets.empty()) {
                    for (size_t i = 0; i < restPts.size(); ++i) {
                        const Vec3d* obs = observed.find(restPts.ids[i]);
                        if (obs && length(*obs - restPts.pts[i]) > 1e-9 && seen.insert(restPts.ids[i]).second) {
                            targets.push_back({restPts.ids[i], *obs, 1.0});
                        }
                    }
                }
                if (targets.empty()) {
                    return {true, "{\"tag\":" + formatTagJson(*mt) + "}", id};
                }
                morph_math::InverseOptions opts{};
                opts.tolerance  = 1e-9; // 1e-6 mm in meters
                opts.damping    = 1e-5;
                opts.iterations = 32u;
                opts.restart    = true;
                const auto res = morph_math::solveInverse(model, targets, opts);
                for (size_t pi = 0; pi < mt->poses.size() && pi < res.values.size(); ++pi) {
                    const f64 mn = mt->poses[pi].minWeight;
                    const f64 mx = mt->poses[pi].maxWeight;
                    const f64 span = (mx > mn) ? (mx - mn) : 1.0;
                    mt->poses[pi].weight = ((res.values[pi] - mn) / span) * 100.0;
                }
                ++mt->evalRevision;
                evalNow();
                commitMorphUndo("Solve Morph");
                std::ostringstream oss;
                oss.precision(15);
                oss << "{\"tag\":" << formatTagJson(*mt)
                    << ",\"result\":{\"values\":[";
                for (size_t i = 0; i < res.values.size(); ++i) {
                    if (i > 0u) oss << ",";
                    oss << res.values[i];
                }
                oss << "],\"iterations\":" << res.iterations
                    << ",\"error\":" << (res.error * 1000.0)
                    << ",\"converged\":" << (res.converged ? "true" : "false")
                    << ",\"active\":" << res.active << "}}";
                return {true, oss.str(), id};
            }

            const u32 idx = resolvePoseIdx(poseTok);
            if (act == "renamepose" || act == "rename") {
                const auto* nm = CommandBus::getArg<std::string>(args, "name");
                const std::string oldName = (idx < mt->poses.size()) ? mt->poses[idx].name : std::string{};
                if (idx >= mt->poses.size() || !nm || !mt->renamePose(idx, *nm)) return {false, "Rename pose failed"};
                scene.animation().renameMorphPoseTracks(scene.guids()[scene.toDense(id)], mt->uid, oldName, *nm);
                commitMorphUndo("Rename Morph Pose");
                return {true, "Renamed pose", id};
            }
            if (act == "remove" && (!poseTok || poseTok->empty())) {
                if (mt->editSession.active) scene.exitMorphEditSession(id);
                scene.removeMorphTag(id);
                evalNow();
                commitMorphUndo("Remove Morph Tag");
                return {true, "Removed MorphTag", id};
            }
            if (act == "deletepose" || act == "delete" || act == "remove") {
                if (idx >= mt->poses.size()) return {false, "Pose not found"};
                const std::string removedName = mt->poses[idx].name;
                scene.animation().removeMorphPoseTracks(scene.guids()[scene.toDense(id)], mt->uid, removedName, idx);
                mt->removePose(idx);
                evalNow();
                commitMorphUndo("Delete Morph Pose");
                return {true, "Deleted pose", id};
            }

            if (act == "set" || act == "key" || act == "options" || act == "setweight" || act == "weights" || act == "values") {
                const bool hasPoseEdit = args.contains("regions") || args.contains("deltas") || args.contains("groups") ||
                                         args.contains("interpolation") || args.contains("nativeCurves") ||
                                         args.contains("min") || args.contains("max") || act == "key" || act == "options";
                if (hasPoseEdit && idx >= mt->poses.size()) return {false, "Add or select a Morph first"};
                if (args.contains("regions") && args.contains("deltas")) return {false, "Choose region keys or sparse deltas"};

                // Stage ALL mutations onto a temporary copy so late validation failures never partially mutate the live MorphTag (C44-03).
                MorphTag working = *mt;
                const bool hadStructuralEdit = args.contains("deltas") || args.contains("regions") || args.contains("groups");
                const bool explicitPoseSel = (poseTok && !poseTok->empty() && idx < working.poses.size());
                if (explicitPoseSel) {
                    working.activePoseIndex = idx;
                    working.activePoseId = working.poses[idx].id;
                }

                if (const ValueArgument dStr{args, "deltas"}; dStr && !dStr.emptyText()) {
                    const auto& arr = dStr.value();
                    if (arr.kind != FrameValue::Kind::Array) {
                        return {false, "Invalid sparse delta array"};
                    }
                    auto& p = working.poses[idx];
                    MorphInterp nextInterp = p.interp;
                    if (const auto* is = CommandBus::getArg<std::string>(args, "interpolation"); is && !is->empty()) {
                        const std::string lo = toLowerCopy(*is);
                        if (lo == "linear") nextInterp = MorphInterp::Linear;
                        else if (lo == "arc") nextInterp = MorphInterp::Arc;
                        else if (lo == "spline") nextInterp = MorphInterp::Spline;
                        else return {false, "Unknown Morph interpolation: " + *is};
                    }
                    p.keys.clear();
                    p.hasKeysField = false;
                    p.curveMeta.clear();
                    p.nativeCurves = false;
                    p.deltas.clear();
                    p.handleDeltas.clear();
                    const morph_math::ReferenceData ref = working.buildReferenceData();
                    std::unordered_map<std::string, u32> vIdxMap;
                    for (u32 i = 0; i < ref.vertices.size(); ++i) vIdxMap.emplace(ref.vertices[i].first, i);
                    for (const auto& row : arr.arrayVal) {
                        if (row.kind != FrameValue::Kind::Array || row.arrayVal.size() != 2u || row.arrayVal[0].kind != FrameValue::Kind::String ||
                            row.arrayVal[1].kind != FrameValue::Kind::Array || row.arrayVal[1].arrayVal.size() != 3u ||
                            row.arrayVal[1].arrayVal[0].kind != FrameValue::Kind::Double || row.arrayVal[1].arrayVal[1].kind != FrameValue::Kind::Double ||
                            row.arrayVal[1].arrayVal[2].kind != FrameValue::Kind::Double) {
                            return {false, "Invalid sparse delta"};
                        }
                        const f64 dx = row.arrayVal[1].arrayVal[0].dblVal;
                        const f64 dy = row.arrayVal[1].arrayVal[1].dblVal;
                        const f64 dz = row.arrayVal[1].arrayVal[2].dblVal;
                        const Vec3f dv{
                            static_cast<f32>(dx * 0.001),
                            static_cast<f32>(dy * 0.001),
                            static_cast<f32>(dz * 0.001),
                        };
                        if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz) ||
                            !std::isfinite(dv.x) || !std::isfinite(dv.y) || !std::isfinite(dv.z) ||
                            std::abs(dv.x) >= 1e30f || std::abs(dv.y) >= 1e30f || std::abs(dv.z) >= 1e30f) {
                            return {false, "Morph delta coordinates must be finite and within Float32 range", {}, "INVALID_ARGUMENT"};
                        }
                        const std::string& keyStr = row.arrayVal[0].strVal;
                        if (keyStr.rfind("ha:", 0) == 0 || keyStr.rfind("hb:", 0) == 0 ||
                            keyStr.rfind("fi:", 0) == 0 || keyStr.rfind("fo:", 0) == 0) {
                            p.handleDeltas.emplace_back(keyStr, dv);
                        } else {
                            std::string mk = morph_math::mathKeyFromRaw(keyStr);
                            auto vit = vIdxMap.find(mk);
                            if (vit == vIdxMap.end()) return {false, "Unknown Morph delta control: " + keyStr};
                            if (!working.isSplineDomain && !working.polygonLogicalAliases.empty() && vit->second < working.polygonLogicalAliases.size()) {
                                for (u32 alias : working.polygonLogicalAliases[vit->second]) p.deltas.emplace_back(alias, dv);
                            } else {
                                p.deltas.emplace_back(vit->second, dv);
                            }
                        }
                    }
                    p.interp = nextInterp;
                    if (nextInterp != MorphInterp::Linear) {
                        // Exact PWA parity: non-Linear sparse deltas are captured into region keys!
                        const morph_math::MorphModel tmpM = working.buildMathModel(static_cast<i32>(idx), 1.0);
                        if (!tmpM.morphs.empty()) {
                            p.keys = tmpM.morphs[0].keys;
                            p.hasKeysField = true;
                            p.deltas.clear();
                            p.handleDeltas.clear();
                        }
                    }
                }

                if (const ValueArgument rStr{args, "regions"}; rStr && !rStr.emptyText()) {
                    const auto& arr = rStr.value();
                    if (arr.kind != FrameValue::Kind::Array) {
                        return {false, "Invalid Morph regions"};
                    }
                    auto& p = working.poses[idx];
                    const morph_math::ReferenceData ref = working.buildReferenceData();
                    const morph_math::PointMap pts = morph_math::extractPoints(ref);
                    const f64 framePct = static_cast<f64>(CommandBus::getArg<i64>(args, "frame") ? *CommandBus::getArg<i64>(args, "frame") : 100);
                    const f64 q = p.minWeight + (framePct / 100.0) * (p.maxWeight - p.minWeight);
                    MorphKeyFrame kf{};
                    kf.q = q;
                    for (const auto& rj : arr.arrayVal) {
                        if (rj.kind != FrameValue::Kind::Object) return {false, "Invalid Morph region"};
                        const auto* ctrls = rj.findKey("controls");
                        const auto* cen = rj.findKey("center");
                        const auto* ax = rj.findKey("axis");
                        const auto* ang = rj.findKey("angle");
                        if (!ctrls || ctrls->kind != FrameValue::Kind::Array || ctrls->arrayVal.empty() ||
                            !cen || cen->kind != FrameValue::Kind::Array || cen->arrayVal.size() != 3u ||
                            cen->arrayVal[0].kind != FrameValue::Kind::Double || cen->arrayVal[1].kind != FrameValue::Kind::Double || cen->arrayVal[2].kind != FrameValue::Kind::Double ||
                            !ax || ax->kind != FrameValue::Kind::Array || ax->arrayVal.size() != 3u ||
                            ax->arrayVal[0].kind != FrameValue::Kind::Double || ax->arrayVal[1].kind != FrameValue::Kind::Double || ax->arrayVal[2].kind != FrameValue::Kind::Double ||
                            !ang || ang->kind != FrameValue::Kind::Double || !std::isfinite(ang->dblVal) || std::abs(ang->dblVal) > 180.0) {
                            return {false, "Invalid Morph region"};
                        }
                        if (!std::isfinite(cen->arrayVal[0].dblVal) || !std::isfinite(cen->arrayVal[1].dblVal) || !std::isfinite(cen->arrayVal[2].dblVal) ||
                            !std::isfinite(static_cast<f32>(cen->arrayVal[0].dblVal * 0.001)) ||
                            !std::isfinite(static_cast<f32>(cen->arrayVal[1].dblVal * 0.001)) ||
                            !std::isfinite(static_cast<f32>(cen->arrayVal[2].dblVal * 0.001)) ||
                            !std::isfinite(ax->arrayVal[0].dblVal) || !std::isfinite(ax->arrayVal[1].dblVal) || !std::isfinite(ax->arrayVal[2].dblVal)) {
                            return {false, "Morph region coordinates must be finite and within Float32 range", {}, "INVALID_ARGUMENT"};
                        }
                        const Vec3d axisV{ax->arrayVal[0].dblVal, ax->arrayVal[1].dblVal, ax->arrayVal[2].dblVal};
                        if (length(axisV) < 1e-12) return {false, "Invalid Morph region"};
                        std::vector<std::string> ids;
                        ids.reserve(ctrls->arrayVal.size());
                        std::unordered_set<std::string> seen;
                        for (const auto& cv : ctrls->arrayVal) {
                            if (cv.kind != FrameValue::Kind::String) return {false, "Invalid Morph region"};
                            const std::string mk = morph_math::mathKeyFromRaw(cv.strVal);
                            if (!pts.contains(mk) || !seen.insert(mk).second) return {false, "Unknown or duplicate Morph region control"};
                            ids.push_back(mk);
                        }
                        morph_math::RegionTransformInput tr{};
                        tr.hasCenter = true;
                        tr.center = {cen->arrayVal[0].dblVal * 0.001, cen->arrayVal[1].dblVal * 0.001, cen->arrayVal[2].dblVal * 0.001};
                        tr.axis = axisV;
                        tr.angleDeg = ang->dblVal;
                        if (const auto* pos = rj.findKey("position"); pos && pos->kind == FrameValue::Kind::Array && pos->arrayVal.size() == 3u) {
                            if (pos->arrayVal[0].kind != FrameValue::Kind::Double || pos->arrayVal[1].kind != FrameValue::Kind::Double || pos->arrayVal[2].kind != FrameValue::Kind::Double ||
                                !std::isfinite(pos->arrayVal[0].dblVal) || !std::isfinite(pos->arrayVal[1].dblVal) || !std::isfinite(pos->arrayVal[2].dblVal) ||
                                !std::isfinite(static_cast<f32>(pos->arrayVal[0].dblVal * 0.001)) ||
                                !std::isfinite(static_cast<f32>(pos->arrayVal[1].dblVal * 0.001)) ||
                                !std::isfinite(static_cast<f32>(pos->arrayVal[2].dblVal * 0.001))) {
                                return {false, "Morph region position must be finite and within Float32 range", {}, "INVALID_ARGUMENT"};
                            }
                            tr.position = {pos->arrayVal[0].dblVal * 0.001, pos->arrayVal[1].dblVal * 0.001, pos->arrayVal[2].dblVal * 0.001};
                        }
                        if (const auto* scl = rj.findKey("scale"); scl && scl->kind == FrameValue::Kind::Array && scl->arrayVal.size() == 3u) {
                            if (scl->arrayVal[0].kind != FrameValue::Kind::Double || scl->arrayVal[1].kind != FrameValue::Kind::Double || scl->arrayVal[2].kind != FrameValue::Kind::Double ||
                                !std::isfinite(scl->arrayVal[0].dblVal) || !std::isfinite(scl->arrayVal[1].dblVal) || !std::isfinite(scl->arrayVal[2].dblVal) ||
                                scl->arrayVal[0].dblVal <= 0.0 || scl->arrayVal[1].dblVal <= 0.0 || scl->arrayVal[2].dblVal <= 0.0 ||
                                !std::isfinite(static_cast<f32>(scl->arrayVal[0].dblVal)) ||
                                !std::isfinite(static_cast<f32>(scl->arrayVal[1].dblVal)) ||
                                !std::isfinite(static_cast<f32>(scl->arrayVal[2].dblVal))) return {false, "Invalid Morph region"};
                            tr.scale = {scl->arrayVal[0].dblVal, scl->arrayVal[1].dblVal, scl->arrayVal[2].dblVal};
                        }
                        if (const auto* rf = rj.findKey("referenceFrame"); rf && rf->kind == FrameValue::Kind::Bool) {
                            tr.referenceFrame = rf->boolVal;
                        }
                        MorphRegionOp reg{};
                        std::string err;
                        if (!morph_math::buildRegion(pts, ids, tr, {}, reg, &err)) {
                            return {false, err.empty() ? "Failed to build Morph region" : err};
                        }
                        kf.regions.push_back(std::move(reg));
                    }
                    p.keys.erase(
                        std::remove_if(p.keys.begin(), p.keys.end(),
                                       [q](const MorphKeyFrame& k) { return std::abs(k.q - q) <= 1e-9; }),
                        p.keys.end());
                    p.keys.push_back(std::move(kf));
                    std::sort(p.keys.begin(), p.keys.end(), [](const MorphKeyFrame& a, const MorphKeyFrame& b) { return a.q < b.q; });
                    p.hasKeysField = true;
                    p.deltas.clear();
                    p.handleDeltas.clear();
                }

                if (const ValueArgument gStr{args, "groups"}; gStr && !gStr.emptyText()) {
                    const auto& arr = gStr.value();
                    if (arr.kind != FrameValue::Kind::Array) {
                        return {false, "Invalid Morph transform groups"};
                    }
                    auto& p = working.poses[idx];
                    const morph_math::ReferenceData ref = working.buildReferenceData();
                    const morph_math::PointMap pts = morph_math::extractPoints(ref);
                    std::vector<MorphTransformGroup> builtGroups;
                    for (const auto& gj : arr.arrayVal) {
                        if (gj.kind != FrameValue::Kind::Object) return {false, "Invalid Morph transform group"};
                        const auto* ctrls = gj.findKey("controls");
                        const auto* axes = gj.findKey("axes");
                        if (!ctrls || ctrls->kind != FrameValue::Kind::Array || ctrls->arrayVal.empty() ||
                            !axes || axes->kind != FrameValue::Kind::Array || axes->arrayVal.size() != 3u) {
                            return {false, "Invalid Morph transform group"};
                        }
                        MorphTransformGroup grp{};
                        for (const auto& cv : ctrls->arrayVal) {
                            if (cv.kind != FrameValue::Kind::String) return {false, "Invalid Morph transform group"};
                            const std::string mk = morph_math::mathKeyFromRaw(cv.strVal);
                            if (!pts.contains(mk)) return {false, "Invalid Morph transform group"};
                            grp.ids.push_back(mk);
                        }
                        Vec3d axPts[3]{};
                        for (size_t a = 0; a < 3u; ++a) {
                            if (axes->arrayVal[a].kind != FrameValue::Kind::String) return {false, "Invalid Morph transform group"};
                            const std::string mk = morph_math::mathKeyFromRaw(axes->arrayVal[a].strVal);
                            const Vec3d* ap = pts.find(mk);
                            if (!ap) return {false, "Invalid Morph transform group"};
                            grp.frame.axes[a] = mk;
                            axPts[a] = *ap;
                        }
                        if (length(cross(axPts[1] - axPts[0], axPts[2] - axPts[0])) < 1e-11) {
                            return {false, "Morph transform axes must not be collinear"};
                        }
                        Vec3d cen = axPts[0];
                        if (const auto* cv = gj.findKey("center"); cv && cv->kind == FrameValue::Kind::Array && cv->arrayVal.size() == 3u) {
                            if (cv->arrayVal[0].kind != FrameValue::Kind::Double || cv->arrayVal[1].kind != FrameValue::Kind::Double || cv->arrayVal[2].kind != FrameValue::Kind::Double ||
                                !std::isfinite(cv->arrayVal[0].dblVal) || !std::isfinite(cv->arrayVal[1].dblVal) || !std::isfinite(cv->arrayVal[2].dblVal) ||
                                !std::isfinite(static_cast<f32>(cv->arrayVal[0].dblVal * 0.001)) ||
                                !std::isfinite(static_cast<f32>(cv->arrayVal[1].dblVal * 0.001)) ||
                                !std::isfinite(static_cast<f32>(cv->arrayVal[2].dblVal * 0.001))) {
                                return {false, "Morph transform group center must be finite and within Float32 range", {}, "INVALID_ARGUMENT"};
                            }
                            cen = {cv->arrayVal[0].dblVal * 0.001, cv->arrayVal[1].dblVal * 0.001, cv->arrayVal[2].dblVal * 0.001};
                        }
                        std::string err;
                        if (!morph_math::computeAnchor(pts, cen, {}, grp.frame.anchor, &err)) {
                            return {false, err.empty() ? "Invalid Morph transform group" : err};
                        }
                        builtGroups.push_back(std::move(grp));
                    }
                    p.transformGroups = std::move(builtGroups);
                }

                if (idx < working.poses.size()) {
                    const f64 nextMin = args.contains("min") ? readDouble(args, "min", working.poses[idx].minWeight) : working.poses[idx].minWeight;
                    const f64 nextMax = args.contains("max") ? readDouble(args, "max", working.poses[idx].maxWeight) : working.poses[idx].maxWeight;
                    if (!std::isfinite(nextMin) || !std::isfinite(nextMax) || nextMax <= nextMin) {
                        return {false, "Invalid Morph limits (max must be > min)"};
                    }
                    working.poses[idx].minWeight = nextMin;
                    working.poses[idx].maxWeight = nextMax;
                    if (const auto* nc = CommandBus::getArg<bool>(args, "nativeCurves")) working.poses[idx].nativeCurves = *nc;
                    if (const auto* interpArg = CommandBus::getArg<std::string>(args, "interpolation"); interpArg && !interpArg->empty()) {
                        const std::string s = toLowerCopy(*interpArg);
                        if (s == "arc") working.poses[idx].interp = MorphInterp::Arc;
                        else if (s == "spline") working.poses[idx].interp = MorphInterp::Spline;
                        else if (s == "linear") working.poses[idx].interp = MorphInterp::Linear;
                        else return {false, "Unknown Morph interpolation: " + *interpArg};
                    }
                }

                if (const ValueArgument vals{args, "values"}; vals && !vals.emptyText()) {
                    const auto& obj = vals.value();
                    if (obj.kind != FrameValue::Kind::Object) {
                        return {false, "values must be a JSON object mapping pose names to finite numbers"};
                    }
                    std::vector<std::pair<u32, f64>> updates;
                    updates.reserve(obj.objectVal.size());
                    for (const auto& [pk, pv] : obj.objectVal) {
                        if (pv.kind != FrameValue::Kind::Double || !std::isfinite(pv.dblVal)) {
                            return {false, "Morph weight for '" + pk + "' must be a finite number"};
                        }
                        u32 foundIdx = kInvalidU32;
                        for (u32 i = 0; i < working.poses.size(); ++i) {
                            if (working.poses[i].name == pk || working.poses[i].id == pk) { foundIdx = i; break; }
                        }
                        if (foundIdx == kInvalidU32) return {false, "Unknown morph pose: " + pk};
                        updates.emplace_back(foundIdx, pv.dblVal);
                    }
                    for (const auto& [pi, w] : updates) working.setPoseWeight(pi, w);
                } else if ((act == "setweight" || act == "weights" || act == "values") && idx < working.poses.size()) {
                    const f64 w = readDouble(args, "max", working.poses[idx].weight);
                    if (!std::isfinite(w)) return {false, "Morph weight must be a finite number", {}, "INVALID_ARGUMENT"};
                    working.setPoseWeight(idx, w);
                }

                bool changed = hadStructuralEdit || mt->editSession.active ||
                               (explicitPoseSel && (working.activePoseIndex != mt->activePoseIndex || working.activePoseId != mt->activePoseId)) ||
                               (working.poses.size() != mt->poses.size());
                if (!changed) {
                    for (size_t i = 0; i < working.poses.size(); ++i) {
                        const auto& a = mt->poses[i];
                        const auto& b = working.poses[i];
                        if (a.weight != b.weight || a.minWeight != b.minWeight || a.maxWeight != b.maxWeight ||
                            a.interp != b.interp || a.nativeCurves != b.nativeCurves) {
                            changed = true;
                            break;
                        }
                    }
                }
                if (!changed) {
                    return {true, "{\"tag\":" + formatTagJson(*mt) + "}", id};
                }
                working.mode = MorphMode::Solve;
                if (mt->editSession.active) scene.exitMorphEditSession(id);
                working.editSession = mt->editSession;
                *mt = std::move(working);
                ++mt->evalRevision;
                evalNow();
                commitMorphUndo("Edit Morph");
                return {true, "{\"tag\":" + formatTagJson(*mt) + "}", id};
            }

            if (act == "setinterp" || act == "interpolation") {
                const auto* interpArg = CommandBus::getArg<std::string>(args, "interpolation");
                const std::string s = interpArg ? toLowerCopy(*interpArg) : "linear";
                if (s != "linear" && s != "arc" && s != "spline") return {false, "Unknown Morph interpolation: " + s};
                const MorphInterp mi = (s == "arc") ? MorphInterp::Arc : (s == "spline" ? MorphInterp::Spline : MorphInterp::Linear);
                if (idx >= mt->poses.size() || !mt->setPoseInterp(idx, mi)) return {false, "Pose not found"};
                evalNow();
                commitMorphUndo("Set Morph Interpolation");
                return {true, "Updated Morph interp", id};
            }
            return {false, "Unknown morph.edit action: " + act};
        });

    bus.registerCommand(
        {"morph.importSkeleton", "Inspect or import skeletal animation poses onto a MorphTag",
         {{"url", ArgType::String, false}, {"base64", ArgType::String, false}, {"name", ArgType::String, false},
          {"id", ArgType::EntityId, false}, {"animation", ArgType::Int, false}, {"skin", ArgType::Int, false},
          {"samples", ArgType::Int, false}, {"fps", ArgType::Double, false}, {"frameStart", ArgType::Int, false},
          {"frameEnd", ArgType::Int, false}, {"mode", ArgType::String, false}, {"times", ArgType::Any, false},
          {"inspectOnly", ArgType::Bool, false}, {"clearExisting", ArgType::Bool, false}}},
        [&scene, meshes, ensureMeshVec, resolveEntity](const CommandArgs& args) -> CommandResult {
            const bool inspectOnly = CommandBus::getArg<bool>(args, "inspectOnly") ? *CommandBus::getArg<bool>(args, "inspectOnly") : false;
            const EntityId id = resolveEntity(args, "id");
            if (id.isValid()) {
                if (!scene.isAlive(id)) return {false, "Entity not alive"};
                if (!inspectOnly) {
                    const EntityKind ek = scene.kinds()[scene.toDense(id)];
                    const EntityId splineSrc = scene.resolveSplineSource(id);
                    if (!splineSrc.isValid() && ek != EntityKind::Mesh && ek != EntityKind::Spline && ek != EntityKind::SplinePatch) {
                        return {false, "Morph tag requires a polygon Mesh, Spline, or SplinePatch", {}, "UNSUPPORTED"};
                    }
                }
            }
            std::vector<u8> glbBytes;
            if (const auto* b64 = CommandBus::getArg<std::string>(args, "base64"); b64 && !b64->empty()) {
                if (!decodeBase64Any(*b64, glbBytes) || glbBytes.empty()) {
                    return {false, "Invalid base64 glTF/GLB payload"};
                }
            } else if (const auto* url = CommandBus::getArg<std::string>(args, "url"); url && !url->empty()) {
                std::ifstream ifs(pathFromUtf8(*url), std::ios::binary);
                if (!ifs) {
                    return {false, "Failed to open glTF/GLB skeleton file: " + *url, {}, "NOT_FOUND"};
                }
                glbBytes.assign(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
                if (glbBytes.empty()) {
                    return {false, "Empty glTF/GLB skeleton file: " + *url, {}, "INVALID_ARGUMENT"};
                }
            }
            if (!glbBytes.empty()) {
                SceneStore tmpScene;
                std::vector<CanonicalMesh> tmpMeshes;
                JobSystem jobs(1);
                io::MeshImportResult res{};
                std::string err;
                const std::string nm = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : "skeleton.glb";
                if (!io::importGlbBytes(glbBytes, nm, tmpScene, tmpMeshes, jobs, res, false, &err)) {
                    return {false, err.empty() ? "Failed to decode glTF/GLB skeleton" : err};
                }
                u32 skinCount = 0u, poseCount = 0u;
                EntityId bakedEnt = EntityId::invalid();
                for (u32 i = 0; i < tmpScene.count(); ++i) {
                    const EntityId e = tmpScene.entityIds()[i];
                    if (const MorphTag* t = tmpScene.morphTag(e); t && !t->poses.empty()) {
                        ++skinCount;
                        if (!bakedEnt.isValid()) { bakedEnt = e; poseCount = static_cast<u32>(t->poses.size()); }
                    }
                }
                const u32 animCount = tmpScene.animation().hasTracks() ? 1u : 0u;
                if (inspectOnly) {
                    return {true, "{\"inspectOnly\":true,\"animations\":" + std::to_string(animCount) +
                                  ",\"skins\":" + std::to_string(skinCount) +
                                  ",\"poses\":" + std::to_string(poseCount) + "}", id};
                }
                if (!bakedEnt.isValid()) {
                    return {false, "glTF/GLB contains no skinned or morph pose animation", {}, "INVALID_ARGUMENT"};
                }
                auto& destMeshes = ensureMeshVec();
                if (!id.isValid() || !scene.isAlive(id)) {
                    // Import the baked skinned mesh + MorphTag + tracks directly into scene in 1 Undo
                    const SceneStore::UndoMark startUndo = scene.undoMark();
                    io::MeshImportResult liveRes{};
                    if (!io::importGlbBytes(glbBytes, nm, scene, destMeshes, jobs, liveRes, true, &err)) {
                        return {false, err.empty() ? "Failed to import glTF skeleton" : err};
                    }
                    EntityId imported = EntityId::invalid();
                    u32 importedPoses = 0u;
                    for (u32 i = scene.count(); i-- > 0;) {
                        const EntityId e = scene.entityIds()[i];
                        if (const MorphTag* t = scene.morphTag(e); t && !t->poses.empty()) {
                            imported = e;
                            importedPoses = static_cast<u32>(t->poses.size());
                            break;
                        }
                    }
                    scene.coalesceUndoEntriesSince(startUndo, "Import Skeleton Morph");
                    return {true, "{\"id\":" + jsonEscapeStr(imported.isValid() ? scene.guids()[scene.toDense(imported)].toHex() : "") +
                                  ",\"poseCount\":" + std::to_string(importedPoses) +
                                  ",\"poses\":" + std::to_string(importedPoses) +
                                  ",\"domain\":\"polygon\"}", imported};
                }
                const MorphTag& srcTag = *tmpScene.morphTag(bakedEnt);
                const Guid128 targetGuid = scene.guids()[scene.toDense(id)];
                const EntityId splineSrc = scene.resolveSplineSource(id);
                const bool clearExisting = (CommandBus::getArg<bool>(args, "clearExisting") && *CommandBus::getArg<bool>(args, "clearExisting"));
                if (!splineSrc.isValid()) {
                    const u32 targetMi = scene.meshIndices()[scene.toDense(id)];
                    if (!meshes || targetMi >= meshes->size()) {
                        return {false, "Target entity has no polygon mesh", {}, "INVALID_ARGUMENT"};
                    }
                    if (srcTag.restPositions.size() != (*meshes)[targetMi].positions.size()) {
                        return {false, "Skeleton/morph GLB vertex count does not match target polygon mesh", {}, "INVALID_ARGUMENT"};
                    }
                }
                const std::optional<MorphTag> beforeTag = scene.morphTag(id) ? std::optional<MorphTag>(*scene.morphTag(id)) : std::nullopt;
                auto& dstTag = scene.ensureMorphTag(id);
                if (clearExisting) dstTag.poses.clear();
                if (splineSrc.isValid()) {
                    if (const auto* sd = scene.splineData(splineSrc)) {
                        dstTag.captureSplineRest(sd->cage);
                        // Nearest-vertex transfer + local rigid polar handle rotation onto spline cage controls
                        const size_t srcCount = srcTag.restPositions.size();
                        for (const auto& sp : srcTag.poses) {
                            SplineCageData posedCage = sd->cage;
                            std::vector<Vec3d> srcDeltas(srcCount, Vec3d{0.0, 0.0, 0.0});
                            for (const auto& [di, dd] : sp.deltas) {
                                if (di < srcCount) srcDeltas[di] = Vec3d{dd.x, dd.y, dd.z};
                            }
                            std::vector<std::array<f64, 4>> vertQuats(posedCage.vertices.size(), {0.0, 0.0, 0.0, 1.0});
                            for (size_t vi = 0; vi < posedCage.vertices.size(); ++vi) {
                                const Vec3d vp = posedCage.vertices[vi].pos;
                                // Find up to 8 nearest source rest vertices for position transfer & local rigid fit
                                std::vector<std::pair<f64, size_t>> nearest;
                                nearest.reserve(srcCount);
                                for (size_t rvi = 0; rvi < srcCount; ++rvi) {
                                    const Vec3d rp{srcTag.restPositions[rvi].x, srcTag.restPositions[rvi].y, srcTag.restPositions[rvi].z};
                                    nearest.emplace_back(dot(vp - rp, vp - rp), rvi);
                                }
                                const size_t kNear = std::min<size_t>(nearest.size(), 8u);
                                if (kNear > 0u) {
                                    std::nth_element(nearest.begin(), nearest.begin() + static_cast<std::ptrdiff_t>(kNear - 1u), nearest.end(),
                                        [](const auto& a, const auto& b) { return a.first < b.first; });
                                    std::sort(nearest.begin(), nearest.begin() + static_cast<std::ptrdiff_t>(kNear),
                                        [](const auto& a, const auto& b) { return a.first < b.first; });
                                    posedCage.vertices[vi].pos = posedCage.vertices[vi].pos + srcDeltas[nearest[0].second];
                                    if (kNear >= 3u) {
                                        morph_math::PointMap restPm, posedPm;
                                        std::vector<std::string> fitIds;
                                        fitIds.reserve(kNear);
                                        for (size_t k = 0; k < kNear; ++k) {
                                            const size_t rvi = nearest[k].second;
                                            const Vec3d rp{srcTag.restPositions[rvi].x, srcTag.restPositions[rvi].y, srcTag.restPositions[rvi].z};
                                            const std::string key = "k" + std::to_string(k);
                                            restPm.set(key, rp);
                                            posedPm.set(key, rp + srcDeltas[rvi]);
                                            fitIds.push_back(key);
                                        }
                                        vertQuats[vi] = morph_math::fitRigid(restPm, posedPm, fitIds).rotation;
                                    }
                                }
                            }
                            for (size_t si = 0; si < posedCage.segments.size(); ++si) {
                                auto& seg = posedCage.segments[si];
                                if (seg.a < vertQuats.size()) seg.ha = morph_math::rotateByQuat(seg.ha, vertQuats[seg.a]);
                                if (seg.b < vertQuats.size()) seg.hb = morph_math::rotateByQuat(seg.hb, vertQuats[seg.b]);
                            }
                            for (size_t fi = 0; fi < posedCage.freeHandles.size(); ++fi) {
                                auto& fh = posedCage.freeHandles[fi];
                                if (fh.vertex < vertQuats.size()) {
                                    if (dot(fh.in,  fh.in)  > 1e-18) fh.in  = morph_math::rotateByQuat(fh.in,  vertQuats[fh.vertex]);
                                    if (dot(fh.out, fh.out) > 1e-18) fh.out = morph_math::rotateByQuat(fh.out, vertQuats[fh.vertex]);
                                }
                            }
                            dstTag.addPoseFromSpline(posedCage, sp.name, MorphInterp::Linear);
                        }
                        dstTag.mode = MorphMode::Solve;
                    }
                } else {
                    const u32 targetMi = scene.meshIndices()[scene.toDense(id)];
                    if (dstTag.isSplineDomain || dstTag.restPositions.size() != (*meshes)[targetMi].positions.size()) {
                        dstTag.capturePolygonRest((*meshes)[targetMi]);
                    }
                    for (const auto& sp : srcTag.poses) dstTag.poses.push_back(sp);
                    dstTag.mode = MorphMode::Solve;
                }
                const MorphTag afterTag = dstTag;
                HistoryCustomOp op{};
                op.approxBytes = 1024u;
                op.sceneUndoFn = [targetGuid, beforeTag](SceneStore& self) {
                    if (EntityId e = self.findByGuid(targetGuid); e.isValid()) {
                        if (beforeTag) self.ensureMorphTag(e) = *beforeTag;
                        else self.removeMorphTag(e);
                        self.markCadDirty();
                    }
                };
                op.sceneRedoFn = [targetGuid, afterTag](SceneStore& self) {
                    if (EntityId e = self.findByGuid(targetGuid); e.isValid()) {
                        self.ensureMorphTag(e) = afterTag;
                        self.markCadDirty();
                    }
                };
                scene.commitHistory(HistoryEntry{"Import Skeleton Morph", {std::move(op)}});
                scene.markCadDirty();
                return {true, "{\"poseCount\":" + std::to_string(dstTag.poses.size()) +
                              ",\"poses\":" + std::to_string(dstTag.poses.size()) +
                              ",\"domain\":" + jsonEscapeStr(dstTag.isSplineDomain ? "spline" : "polygon") + "}", id};
            }
            if (inspectOnly) {
                const size_t poses = (id.isValid() && scene.isAlive(id) && scene.morphTag(id)) ? scene.morphTag(id)->poses.size() : 0u;
                return {true, "{\"inspectOnly\":true,\"animations\":0,\"skins\":0,\"poses\":" + std::to_string(poses) + "}", id};
            }
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const Guid128 targetGuid = scene.guids()[scene.toDense(id)];
            const std::optional<MorphTag> beforeTag = scene.morphTag(id) ? std::optional<MorphTag>(*scene.morphTag(id)) : std::nullopt;
            auto& mt = scene.ensureMorphTag(id);
            if (const auto* clr = CommandBus::getArg<bool>(args, "clearExisting"); clr && *clr) mt.poses.clear();
            const EntityId splineSrc = scene.resolveSplineSource(id);
            if (splineSrc.isValid()) {
                if (const auto* sd = scene.splineData(splineSrc)) mt.captureSplineRest(sd->cage);
            } else {
                const u32 mi = scene.meshIndices()[scene.toDense(id)];
                if (meshes && mi < meshes->size()) mt.capturePolygonRest((*meshes)[mi]);
            }
            const MorphTag afterTag = mt;
            HistoryCustomOp op{};
            op.approxBytes = 1024u;
            op.sceneUndoFn = [targetGuid, beforeTag](SceneStore& self) {
                if (EntityId e = self.findByGuid(targetGuid); e.isValid()) {
                    if (beforeTag) self.ensureMorphTag(e) = *beforeTag;
                    else self.removeMorphTag(e);
                    self.markCadDirty();
                }
            };
            op.sceneRedoFn = [targetGuid, afterTag](SceneStore& self) {
                if (EntityId e = self.findByGuid(targetGuid); e.isValid()) {
                    self.ensureMorphTag(e) = afterTag;
                    self.markCadDirty();
                }
            };
            scene.commitHistory(HistoryEntry{"Import Skeleton Morph", {std::move(op)}});
            scene.markCadDirty();
            return {true, "{\"poses\":" + std::to_string(mt.poses.size()) + "}", id};
        });

    bus.registerCommand(
        {"physics.inspect", "Inspect XPBD SplinePhysicsTag particles, constraints, gravity, masses, and colliders",
         {{"id", ArgType::EntityId, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            const auto* pt = (id.isValid() && scene.isAlive(id)) ? scene.physicsTag(id) : nullptr;
            if (!pt) return {false, "Entity has no SplinePhysicsTag"};
            const EntityId splineSrc = scene.resolveSplineSource(id);
            const u32 vCount = (splineSrc.isValid() && scene.splineData(splineSrc))
                                   ? static_cast<u32>(scene.splineData(splineSrc)->cage.vertices.size())
                                   : static_cast<u32>(pt->restPos.size());
            const auto config = frameValueJson(hash::physicsConfig(scene, id, *pt, 1000.0));
            if (!config) return {false, "Invalid physics configuration"};
            u32 dynamic = 0;
            for (u32 i = 0; i < vCount; ++i)
                dynamic += (i < pt->vertexMasses.size() ? pt->vertexMasses[i] : pt->vertexMass) > 1e-9;
            std::ostringstream oss;
            oss << "{\"config\":" << *config << ",\"version\":" << pt->version
                << ",\"enabled\":" << (pt->enabled ? "true" : "false")
                << ",\"initialized\":" << (pt->initialized ? "true" : "false")
                << ",\"particles\":" << pt->restPos.size()
                << ",\"vertexCount\":" << vCount
                << ",\"dynamicVertices\":" << dynamic
                << ",\"pinnedVertices\":" << (vCount - dynamic)
                << ",\"step\":" << pt->simStep
                << ",\"kineticEnergy\":" << (pt->lastKinetic * 1e6)
                << ",\"maxDisplacement\":" << (pt->lastMaxDisp * 1000.0)
                << ",\"substeps\":" << pt->iterations
                << ",\"defaultMass\":" << pt->vertexMass
                << ",\"damping\":" << pt->damping
                << ",\"stiffness\":" << pt->stretchStiff
                << ",\"bendStiffness\":" << pt->bendStiff
                << ",\"followStiffness\":" << pt->followStiff
                << ",\"groundY\":";
            if (pt->hasGroundY) oss << (pt->groundY * 1000.0);
            else oss << "null";
            oss << ",\"colliders\":" << (pt->colliders.size() + pt->colliderEntityGuids.size())
                << ",\"gravity\":[" << pt->gravity.x * 1000.0 << "," << pt->gravity.y * 1000.0 << "," << pt->gravity.z * 1000.0 << "]}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"physics.reset", "Reset XPBD spline physics particles back to rest spline cage",
         {{"id", ArgType::EntityId, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const auto* idArg = CommandBus::getArg<EntityId>(args, "id");
            if (!idArg || !idArg->isValid()) {
                scene.restoreAllSplinePhysicsToRest();
                if (meshes) { std::vector<u32> reb; scene.evaluateCadGenerators(*meshes, reb); }
                return {true, "Physics reset to rest cage"};
            }
            const EntityId id = *idArg;
            auto* pt = scene.isAlive(id) ? scene.physicsTag(id) : nullptr;
            const EntityId src = scene.resolveSplineSource(id);
            auto* sd = src.isValid() ? scene.splineDataMut(src) : nullptr;
            if (!pt || !sd) return {false, "Entity requires Spline/SplinePatch + SplinePhysicsTag"};
            pt->restoreToRest(sd->cage);
            scene.markCadDirty();
            if (meshes) { std::vector<u32> reb; scene.evaluateCadGenerators(*meshes, reb); }
            return {true, "Physics reset to rest cage", id};
        });

    bus.registerCommand(
        {"physics.setMasses", "Set defaultMass or per-vertex masses map on SplinePhysicsTag",
         {{"id", ArgType::EntityId, true}, {"masses", ArgType::Any, false},
          {"defaultMass", ArgType::Double, false}, {"replace", ArgType::Bool, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            // Validate ALL inputs BEFORE implicitly creating a physics tag or clearing existing pin maps!
            std::optional<f64> newDefaultMass;
            if (args.contains("defaultMass")) {
                const f64 dm = readDouble(args, "defaultMass", -1.0);
                if (!std::isfinite(dm) || dm < 0.0) return {false, "defaultMass must be finite and >= 0"};
                newDefaultMass = dm;
            }
            std::vector<std::pair<std::string, f64>> parsedMasses;
            if (const ValueArgument mStr{args, "masses"}; mStr && !mStr.emptyText()) {
                const auto& obj = mStr.value();
                if (obj.kind != FrameValue::Kind::Object) {
                    return {false, "masses must be a JSON object mapping vertex IDs to non-negative numbers"};
                }
                parsedMasses.reserve(obj.objectVal.size());
                for (const auto& [mk, mv] : obj.objectVal) {
                    if (mv.kind != FrameValue::Kind::Double || !std::isfinite(mv.dblVal) || mv.dblVal < 0.0) {
                        return {false, "Per-vertex mass for '" + mk + "' must be finite and non-negative"};
                    }
                    parsedMasses.emplace_back(mk, mv.dblVal);
                }
            }
            const EntityId splineSrc = scene.resolveSplineSource(id);
            const auto* sd = splineSrc.isValid() ? scene.splineData(splineSrc) : nullptr;
            if (!sd) return {false, "Physics requires a spline cage"};
            if (!parsedMasses.empty()) {
                std::unordered_set<std::string> ids;
                ids.reserve(sd->cage.vertices.size());
                for (size_t vi = 0; vi < sd->cage.vertices.size(); ++vi) {
                    const auto& key = sd->cage.vertices[vi].id;
                    ids.emplace(key.empty() ? "v" + std::to_string(vi) : key);
                }
                for (const auto& [key, mass] : parsedMasses) {
                    if (!ids.contains(key)) return {false, "Unknown spline vertex: " + key};
                }
            }
            const Guid128 targetGuid = scene.guids()[scene.toDense(id)];
            const std::optional<SplinePhysicsTag> beforeTag = scene.physicsTag(id) ? std::optional<SplinePhysicsTag>(*scene.physicsTag(id)) : std::nullopt;

            auto& pt = scene.ensurePhysicsTag(id);
            if (newDefaultMass) pt.vertexMass = *newDefaultMass;
            if (const auto* rep = CommandBus::getArg<bool>(args, "replace"); rep && *rep) {
                pt.namedMasses.clear();
                pt.vertexMasses.clear();
            }
            if (!parsedMasses.empty()) {
                std::unordered_map<std::string, size_t> byId;
                byId.reserve(pt.namedMasses.size() + parsedMasses.size());
                for (size_t i = 0; i < pt.namedMasses.size(); ++i) byId.emplace(pt.namedMasses[i].first, i);
                for (const auto& [key, mv] : parsedMasses) {
                    const auto [it, inserted] = byId.try_emplace(key, pt.namedMasses.size());
                    if (inserted) pt.namedMasses.emplace_back(key, mv);
                    else pt.namedMasses[it->second].second = mv;
                }
            }
            pt.syncNamedMasses(sd->cage);
            const SplinePhysicsTag afterTag = pt;
            const bool changed = !beforeTag.has_value() ||
                                 beforeTag->vertexMass != afterTag.vertexMass ||
                                 beforeTag->namedMasses != afterTag.namedMasses ||
                                 beforeTag->vertexMasses != afterTag.vertexMasses;
            if (!changed) {
                return {true, "Updated physics masses", id};
            }
            HistoryCustomOp op{};
            op.approxBytes = 512u;
            op.sceneUndoFn = [targetGuid, beforeTag](SceneStore& self) {
                if (EntityId eid = self.findByGuid(targetGuid); eid.isValid()) {
                    if (beforeTag) self.ensurePhysicsTag(eid) = *beforeTag;
                    else self.removePhysicsTag(eid);
                }
            };
            op.sceneRedoFn = [targetGuid, afterTag](SceneStore& self) {
                if (EntityId eid = self.findByGuid(targetGuid); eid.isValid()) {
                    self.ensurePhysicsTag(eid) = afterTag;
                }
            };
            scene.commitHistory(HistoryEntry{"Set Physics Masses", {std::move(op)}});
            return {true, "Updated physics masses", id};
        });

    bus.registerCommand(
        {"physics.step", "Advance active XPBD spline physics simulation by N steps",
         {{"id", ArgType::EntityId, false}, {"steps", ArgType::Int, false}, {"dt", ArgType::Double, false}}},
        [&scene, ensureMeshVec, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId onlyId = CommandBus::getArg<EntityId>(args, "id") ? *CommandBus::getArg<EntityId>(args, "id") : EntityId::invalid();
            const i64 reqSteps = CommandBus::getArg<i64>(args, "steps") ? *CommandBus::getArg<i64>(args, "steps") : 1;
            const u32 steps = static_cast<u32>(std::clamp<i64>(reqSteps, 1, 600));
            const f64 dt = std::clamp(readDouble(args, "dt", 1.0 / 60.0), 1e-4, 1.0);
            auto& mv = ensureMeshVec();
            std::vector<u32> reb;
            u32 stepped = 0;
            for (u32 s = 0; s < steps; ++s) {
                if (scene.stepSplinePhysics(dt, mv, reb, {}, onlyId)) ++stepped;
            }
            std::ostringstream oss;
            oss << "{\"steps\":" << stepped;
            if (onlyId.isValid() && scene.isAlive(onlyId)) {
                if (const auto* pt = scene.physicsTag(onlyId)) {
                    oss << ",\"step\":" << pt->simStep
                        << ",\"dynamicVertices\":" << pt->lastDynamicVerts
                        << ",\"pinnedVertices\":" << pt->lastPinnedVerts
                        << ",\"kineticEnergy\":" << (pt->lastKinetic * 1e6)
                        << ",\"maxDisplacement\":" << (pt->lastMaxDisp * 1000.0);
                }
            }
            oss << "}";
            return {true, oss.str()};
        });
}

} // namespace frame::editor::ai_detail
