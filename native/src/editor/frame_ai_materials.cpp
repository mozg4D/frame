#include "frame_ai_internal.hpp"
#include "editor/morph_edit.hpp"
#include "editor/physics_edit.hpp"
#include "editor/plugin_contract.hpp"
#include "scene/scene_store_internal.hpp"
#include "io/web_io.hpp"

namespace frame::editor::ai_detail {

static void bindMaterialWarnings(CommandResult& result, const char* field,
                                 std::vector<MaterialDiagnosticWarning> warnings, bool full) {
    auto& root = result.value->root;
    reply::field(root, field, reply::array());
    result.value->bind(root, field, std::move(warnings), [full](const auto& w, auto& row) {
        row = reply::record({{"id", w.entityHash}, {"name", w.entityName}, {"kind", w.kind},
            {"tagUid", w.tagUid}, {"surface", w.surface}, {"message", w.message}});
        if (full) {
            reply::field(row, "missingKeys", reply::list(w.missingKeys));
            reply::field(row, "outOfRangeCells", reply::list(w.outOfRangeCells));
        }
    });
}

CommandResult includeMaterialWarnings(CommandResult result, std::vector<MaterialDiagnosticWarning> warnings,
                                      const CommandArgs& args, bool always) {
    const auto* strict = CommandBus::getArg<bool>(args, "strictMaterials");
    if (result.ok && (always || !warnings.empty() || (strict && *strict))) {
        if (!result.value) result = CommandResult::fields({{"message", result.message}});
        bindMaterialWarnings(result, "materialWarnings", std::move(warnings), true);
    }
    return result;
}

static CommandResult materialReport(std::vector<MaterialDiagnosticWarning> warnings, std::string_view owner = {},
                                    size_t objects = 0, size_t tags = 0, size_t surfaces = 0) {
    auto result = CommandResult::fields({{"ok", warnings.empty()}, {"valid", warnings.empty()}});
    auto& root = result.value->root;
    const bool full = owner.empty();
    if (full) {
        reply::field(root, "checkedObjects", objects);
        reply::field(root, "checkedTags", tags);
        reply::field(root, "checkedSurfaces", surfaces);
    } else reply::field(root, "id", owner);
    reply::field(root, "warningCount", warnings.size());
    bindMaterialWarnings(result, "warnings", std::move(warnings), full);
    return result;
}

static auto prepareMorphUndo(SceneStore& scene, EntityId id, std::vector<CanonicalMesh>* meshes,
                             bool clip = false) {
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
    auto captureMorphSnap = [&scene, meshes, id]() -> MorphSnap {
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
    auto restoreMorphSnap = [meshes, clip](SceneStore& self, const MorphSnap& s, bool restoreAnimTracks, bool restoreTimeline) {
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
            if (clip) self.animation().timeline().endFrame = s.timeline.endFrame;
            else self.animation().timeline() = s.timeline;
        }
        self.markCadDirty();
    };
    MorphSnap before = captureMorphSnap();
    return [&scene, captureMorphSnap, restoreMorphSnap, before = std::move(before), clip](const std::string& label) mutable {
        MorphSnap after = captureMorphSnap();
        const bool animChanged = clip || [&]() {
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
}

void registerMaterialsAndPhysics(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state) {
    auto readDouble = makeReadDouble();

    // =========================================================================
    // 5. Materials & Tags (exact Web canonical schemas)
    // =========================================================================
    bus.registerCommand(
        {"material.remove", "Remove material tags from an object (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"tag", ArgType::String, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::ImageDecode, "materialRemove", args);
            }
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const u32 sl = scene.toDense(id);
            const u32 mi = scene.meshIndices()[sl];
            const auto* beforeTags = scene.materialTags(id);
            const bool hadNoTags = (!beforeTags || beforeTags->empty());
            u32 afterBase = scene.materialIds()[sl];
            std::vector<MaterialFaceTag> afterTags;
            const std::string* tagArg = CommandBus::getArg<std::string>(args, "tag");
            if (tagArg && !tagArg->empty()) {
                const auto targetUid = Guid128::fromHex(*tagArg);
                if (!targetUid) return {false, "Invalid material tag UID: " + *tagArg};
                if (beforeTags) afterTags = *beforeTags;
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
                if (afterBase == kInvalidU32 && hadNoTags)
                    return {true, "No material assignment to remove", id};
                afterBase = kInvalidU32;
            }
            const bool clearDirect = hadNoTags && afterTags.empty();
            HistoryEntry history{"Remove Material", {}};
            scene.appendMaterialTagEdit(history, id, afterBase, std::move(afterTags), meshes);
            scene.commitHistory(std::move(history));
            if (!meshes && state->effects) {
                state->effects->emitPostEffect(HostEffectKind::MeshApplyMaterialTags, reply::record({
                    {"id", scene.guids()[sl].toHex()}, {"meshIndex", mi}, {"clearDirectSlots", clearDirect}
                }));
            }
            return {true, "Removed material assignment", id};
        });

    bus.registerCommand(
        {"material.assign", "Assign a material to an entity, explicit triangle faces, persistent patch cells (index or edge-key), named surfaces, or current selection (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"material", ArgType::String, true},
          {"selection", ArgType::Bool, false}, {"faces", ArgType::Any, false},
          {"cells", ArgType::Any, false}, {"surface", ArgType::String, false}, {"surfaces", ArgType::Any, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::ImageDecode, "materialAssign", args);
            }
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
            size_t triCount = 0u;
            if (meshes && mi < meshes->size()) {
                triCount = (*meshes)[mi].indices.size() / 3u;
            } else {
                HostMeshMeta meta{};
                if (scene.resolveMeshMeta(mi, meta)) triCount = meta.triCount;
            }
            const PatchCellIndex index((hasCells || useSel) ? scene.patchCellKeysForEntity(id) : std::vector<std::string>{});
            const auto& entityCellKeys = index.keys;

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
                    return {false, "cells must be a non-empty array of cell indices or canonical cell keys", {}, "INVALID_ARGUMENT"};
                }
                std::vector<material::CellArgItem> items;
                items.reserve(cj.arrayVal.size());
                for (const auto& el : cj.arrayVal) {
                    if ((el.kind == FrameValue::Kind::Int || el.kind == FrameValue::Kind::Double) &&
                        std::isfinite(el.asNumber()) && el.asNumber() >= 0 && el.asNumber() <= UINT32_MAX &&
                        std::trunc(el.asNumber()) == el.asNumber()) {
                        items.push_back({false, static_cast<i64>(el.asNumber()), {}});
                    } else if (el.kind == FrameValue::Kind::String) {
                        items.push_back({true, -1, el.strVal});
                    } else {
                        return {false, "cells elements must be integer cell indices or edge-key strings", {}, "INVALID_ARGUMENT"};
                    }
                }
                std::string cellErr;
                const auto st = material::resolveCellsArgument(index, items, maskCells, maskCellKeys, cellErr);
                if (st != material::Status::Ok) {
                    return {false, cellErr, {}, material::statusErrorCode(st)};
                }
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

            MaterialFaceTag newTag{};
            newTag.materialId   = matId;
            newTag.faceIndices  = std::move(maskFaces);
            newTag.cellIndices  = std::move(maskCells);
            newTag.cellKeys     = std::move(maskCellKeys);
            newTag.surfaceName  = std::move(surfSingle);
            newTag.surfaceNames = std::move(surfList);
            if (!scene.assignMaskedMaterialWithUndo(id, std::move(newTag), meshes))
                return {false, "Invalid material mask or stale patch selection"};
            if (!meshes && state->effects) {
                state->effects->emitPostEffect(HostEffectKind::MeshApplyMaterialTags, reply::record({
                    {"id", scene.guids()[slot].toHex()}, {"meshIndex", mi}
                }));
            }
            return {true, "Assigned masked material", id};
        });

    bus.registerCommand(
        {"material.surfaces", "List, define, delete, or validate persistent named patch surfaces (stored by canonical cell edge-key signatures across tessellation rebuilds and HASH save/open)",
         {{"id", ArgType::EntityId, true}, {"action", ArgType::String, false},
          {"name", ArgType::String, false}, {"cells", ArgType::Any, false}, {"selection", ArgType::Bool, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::ImageDecode, "materialSurfaces", args);
            }
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const std::string action = CommandBus::getArg<std::string>(args, "action") ? *CommandBus::getArg<std::string>(args, "action") : "list";
            if (action != "list" && action != "set" && action != "delete" && action != "validate") {
                return {false, "action must be list, set, delete or validate"};
            }
            const u32 sl = scene.toDense(id);
            const std::string hashHex = scene.guids()[sl].toHex();
            PatchCellIndex index(scene.patchCellKeysForEntity(id));
            auto& cellKeys = index.keys;
            const u32 mi = scene.meshIndices()[sl];
            const CanonicalMesh* cm = (meshes && mi < meshes->size()) ? &(*meshes)[mi] : nullptr;

            auto emitList = [&](const std::vector<u32>* hostSpanPairs = nullptr) {
                struct Span { u32 first = 0, count = 0; };
                std::vector<Span> spans(cellKeys.size());
                if (cm) {
                    for (u32 ti = 0; ti < cm->triCellIds.size(); ++ti) {
                        const u32 ci = cm->triCellIds[ti];
                        if (ci < spans.size() && !spans[ci].count++) spans[ci].first = ti;
                    }
                } else if (hostSpanPairs) {
                    for (size_t i = 0; i < spans.size() && i * 2u + 1u < hostSpanPairs->size(); ++i) {
                        spans[i].first = (*hostSpanPairs)[i * 2u + 0u];
                        spans[i].count = (*hostSpanPairs)[i * 2u + 1u];
                    }
                }
                auto surfaces = reply::array();
                if (const auto* defs = scene.namedSurfaces(id)) {
                    for (const auto& d : *defs) {
                        std::vector<std::string> unres;
                        std::vector<u32> resolved, bad;
                        MaterialFaceTag tag;
                        tag.surfaceName = d.name;
                        scene.resolveMaterialTagCells(id, tag, resolved, nullptr, &unres, &bad, &index);
                        reply::item(surfaces, reply::record({{"name", d.name}, {"cells", reply::list(d.cellIndices)},
                            {"cellKeys", reply::list(d.cellKeys)}, {"resolvedCount", resolved.size()},
                            {"unresolvedKeys", reply::list(unres)}, {"valid", unres.empty() && bad.empty()}}));
                    }
                }
                auto result = CommandResult::fields({{"id", hashHex}, {"cellCount", cellKeys.size()},
                    {"cells", reply::array()}, {"surfaces", std::move(surfaces)}});
                const size_t count = spans.size();
                result.value->view("cells", count, [keys = std::move(cellKeys), spans = std::move(spans)](size_t i, auto& row) {
                    row = reply::record({{"index", i}, {"key", keys[i]}, {"triStart", spans[i].first}, {"triCount", spans[i].count}});
                });
                return result;
            };

            if (action == "list") {
                if (!meshes && !cellKeys.empty() && mi != kInvalidU32 && state->effects) {
                    auto* fx = state->effects;
                    const u32 rSlot = fx->nextRequestSlot();
                    if (const auto* rep = fx->replyFor(rSlot)) {
                        if (rep->ok && rep->blob.size() >= cellKeys.size() * 8u) {
                            std::vector<u32> pairs(cellKeys.size() * 2u);
                            std::memcpy(pairs.data(), rep->blob.data(), pairs.size() * 4u);
                            return emitList(&pairs);
                        }
                        return emitList();
                    }
                    fx->queueRequest(rSlot, HostEffectKind::MeshReadback, reply::record({
                        {"op", "patchCellRanges"}, {"id", hashHex}, {"meshIndex", mi}, {"cellCount", cellKeys.size()}
                    }));
                    return CommandResult::suspendForHostEffects();
                }
                return emitList();
            }
            if (action == "validate") return materialReport(scene.validateMaterials(meshes, id), hashHex);

            const std::string* nameP = CommandBus::getArg<std::string>(args, "name");
            std::string nameErr;
            if (!nameP || !material::validateNamedSurfaceName(*nameP, nameErr)) {
                return {false, nameErr.empty() ? ("name is required for action '" + action + "'") : nameErr, {}, "INVALID_ARGUMENT"};
            }

            std::vector<NamedSurfaceDef> before;
            if (const auto* cur = scene.namedSurfaces(id)) before = *cur;
            std::vector<NamedSurfaceDef> after = before;

            if (action == "delete") {
                const size_t prevSz = after.size();
                std::erase_if(after, [&](const NamedSurfaceDef& d) { return d.name == *nameP; });
                if (after.size() == prevSz) return {false, "Named surface not found: " + *nameP, {}, "NOT_FOUND"};
            } else {
                // action == "set"
                NamedSurfaceDef def{};
                def.name = *nameP;
                const bool useSel = CommandBus::getArg<bool>(args, "selection") ? *CommandBus::getArg<bool>(args, "selection") : false;
                const ValueArgument cellsStr{args, "cells"};
                if (cellsStr) {
                    const auto& cj = cellsStr.value();
                    if (cj.kind != FrameValue::Kind::Array || cj.arrayVal.empty()) {
                        return {false, "cells must be a non-empty array of cell indices or cell keys", {}, "INVALID_ARGUMENT"};
                    }
                    std::vector<material::CellArgItem> items;
                    items.reserve(cj.arrayVal.size());
                    for (const auto& el : cj.arrayVal) {
                        if ((el.kind == FrameValue::Kind::Int || el.kind == FrameValue::Kind::Double) &&
                            std::isfinite(el.asNumber()) && el.asNumber() >= 0 && el.asNumber() <= UINT32_MAX &&
                            std::trunc(el.asNumber()) == el.asNumber()) {
                            items.push_back({false, static_cast<i64>(el.asNumber()), {}});
                        } else if (el.kind == FrameValue::Kind::String) {
                            items.push_back({true, -1, el.strVal});
                        } else {
                            return {false, "cells elements must be integer indices or edge-key strings", {}, "INVALID_ARGUMENT"};
                        }
                    }
                    std::string cellErr;
                    const auto st = material::resolveCellsArgument(index, items, def.cellIndices, def.cellKeys, cellErr);
                    if (st != material::Status::Ok) {
                        return {false, cellErr, {}, material::statusErrorCode(st)};
                    }
                } else if (useSel) {
                    std::unordered_set<u32> seen;
                    if (scene.selectedEntity() != id || state->selectedComponents.empty()) return {false, "No selected cells on target entity"};
                    for (const auto& ck : state->selectedComponents) {
                        const auto pt = comp_sel::parseSplineToken(ck, comp_sel::Mode::Polygon);
                        if (pt.kind == comp_sel::SplineTokenKind::Cell && pt.cellIdx < cellKeys.size()) {
                            if (seen.insert(pt.cellIdx).second) {
                                def.cellIndices.push_back(pt.cellIdx);
                                if (!cellKeys[pt.cellIdx].empty()) def.cellKeys.push_back(cellKeys[pt.cellIdx]);
                            }
                        }
                    }
                    if (def.cellIndices.empty()) return {false, "No valid patch cells selected"};
                    std::sort(def.cellIndices.begin(), def.cellIndices.end());
                } else {
                    return {false, "Specify cells or selection:true when defining a named surface"};
                }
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
            FaceMaterialSlots beforeTriMats;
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
            auto applySurfs = [meshes, state, ownerGuid, origMi, targetMi, didCow,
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
                } else if (state && state->effects) {
                    state->effects->emitPostEffect(HostEffectKind::MeshApplyMaterialTags, reply::record({
                        {"id", ownerGuid.toHex()}, {"meshIndex", self.meshIndices()[self.toDense(eid)]}
                    }));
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
            return emitList();
        });

    bus.registerCommand(
        {"diagnostics.materials", "Validate all material tags, named patch surfaces, and face masks across the scene or a single object before saving",
         {{"id", ArgType::EntityId, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::MeshReadback, "diagnosticsMaterials", args);
            }
            EntityId filter = EntityId::invalid();
            if (const auto* idp = CommandBus::getArg<EntityId>(args, "id"); idp && idp->isValid()) {
                if (!scene.isAlive(*idp)) return {false, "Entity not alive"};
                filter = *idp;
            }
            size_t checkedObjects = 0, checkedTags = 0, checkedSurfaces = 0;
            for (u32 i = 0; i < scene.count(); ++i) {
                const EntityId eid = scene.entityIds()[i];
                if (filter.isValid() && eid != filter) continue;
                ++checkedObjects;
                if (const auto* tags = scene.materialTags(eid)) checkedTags += static_cast<u32>(tags->size());
                if (const auto* ns = scene.namedSurfaces(eid)) checkedSurfaces += static_cast<u32>(ns->size());
            }
            return materialReport(scene.validateMaterials(meshes, filter), {}, checkedObjects, checkedTags, checkedSurfaces);
        });

    bus.registerCommand(
        {"material.texture", "Assign, instance, or remove a texture slot on a non-default material (1 Undo)",
         {{"material", ArgType::String, true}, {"slot", ArgType::String, true}, {"url", ArgType::String, false},
          {"asset", ArgType::String, false}, {"base64", ArgType::String, false}, {"name", ArgType::String, false},
          {"channel", ArgType::String, false}, {"packed", ArgType::Bool, false}, {"remove", ArgType::Bool, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::ImageDecode, "materialTexture", args);
            }
            u32 mid = kInvalidU32;
            if (!resolveMaterialToken(scene, *CommandBus::getArg<std::string>(args, "material"), mid) || mid >= scene.materials().size())
                return {false, "Material not found", {}, "NOT_FOUND"};
            const auto& name = *CommandBus::getArg<std::string>(args, "slot");
            u32 slot = kInvalidU32;
            bool numeric = false;
            if (!material::parseTextureSlot(name, slot, numeric)) {
                return {false, "Unsupported texture slot: " + name, {}, "INVALID_ARGUMENT"};
            }
            const auto* asset = CommandBus::getArg<std::string>(args, "asset");
            const auto* url = CommandBus::getArg<std::string>(args, "url");
            const auto* b64 = CommandBus::getArg<std::string>(args, "base64");
            const auto* channel = CommandBus::getArg<std::string>(args, "channel");
            const auto* rem = CommandBus::getArg<bool>(args, "remove");
            const auto* pack = CommandBus::getArg<bool>(args, "packed");
            const bool remove = rem && *rem;
            const u32 sources = static_cast<u32>(!!asset) + static_cast<u32>(!!url) + static_cast<u32>(!!b64);
            material::TextureEditRequest treq{};
            treq.slot        = slot;
            treq.numeric     = numeric;
            treq.isDefault   = scene.isDefaultMaterial(mid);
            treq.remove      = remove;
            treq.packed      = pack && *pack;
            treq.hasChannel  = (channel != nullptr);
            treq.sourceCount = sources;
            if (!remove && !sources && !channel && !treq.packed) {
                // Preserve the desktop slot query.
                return CommandResult::fields({{"materialId", mid}, {"slot", toLowerCopy(name)}, {"assetId", scene.materials()[mid].mapAssets[slot]}});
            }
            if (channel && !material::parseTextureChannel(*channel, treq.channel)) {
                return {false, "Unsupported texture channel", {}, "INVALID_ARGUMENT"};
            }
            if (treq.packed || slot == kMapAo) {
                treq.hasUv = scene.materialHasUv(mid, meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{});
            }
            {
                MaterialRecord dryRun = scene.materials()[mid];
                bool dummyChanged = false, dummyInitBump = false;
                std::string texErr;
                const auto st = material::planAndApplyTextureEdit(dryRun, treq, dummyChanged, dummyInitBump, texErr);
                if (st != material::Status::Ok) {
                    return {false, texErr, {}, material::statusErrorCode(st)};
                }
            }
            MaterialMapEdit op{};
            op.channel    = treq.hasChannel ? treq.channel : kInvalidU32;
            op.packed     = treq.packed;
            op.uv         = treq.hasUv;
            op.initNormal = !numeric;
            if (remove) {
                scene.clearMaterialMapWithUndo(mid, slot);
            } else {
                u32 aid = kInvalidU32;
                if (asset) {
                    for (u32 i = 0; i < scene.textureAssets().size(); ++i) {
                        if (scene.textureAssets()[i].uid.toHex() == *asset || std::to_string(i) == *asset) { aid = i; break; }
                    }
                    if (aid == kInvalidU32) return {false, "Texture asset not found", {}, "NOT_FOUND"};
                } else {
                    op.load = true;
                    TextureAssetRecord rec;
                    const auto* fileName = CommandBus::getArg<std::string>(args, "name");
                    rec.path = url ? *url : fileName ? *fileName : "embedded.png";
                    if (url && url->empty()) return {false, "Empty texture URL", {}, "INVALID_ARGUMENT"};
                    if (b64 && (!decodeBase64Any(*b64, rec.encodedBytes) || rec.encodedBytes.empty()))
                        return {false, "Invalid base64 texture payload", {}, "INVALID_ARGUMENT"};
                    if (state->viewport.decodeImage) {
                        std::vector<u8> rgba;
                        if (!state->viewport.decodeImage(rec, rgba, rec.width, rec.height))
                            return {false, "Invalid image", {}, "INVALID_ARGUMENT"};
                        op.alpha = slot == kMapColor && MaterialRecord::hasAlpha(rgba);
                    } else if (state->effects) {
                        auto* fx = state->effects;
                        const u32 rSlot = fx->nextRequestSlot();
                        if (const auto* rep = fx->replyFor(rSlot)) {
                            if (!rep->ok) {
                                return {false, rep->errorMessage.empty() ? "Invalid image" : rep->errorMessage,
                                        {}, staticErrorCode(rep->errorCode.empty() ? "INVALID_ARGUMENT" : rep->errorCode)};
                            }
                            rec.width  = static_cast<u32>(rep->data.findKey("width") ? rep->data.findKey("width")->asNumber(0) : 0);
                            rec.height = static_cast<u32>(rep->data.findKey("height") ? rep->data.findKey("height")->asNumber(0) : 0);
                            if (!rep->blob.empty()) rec.encodedBytes = rep->blob;
                            if (const auto* ha = rep->data.findKey("hasAlpha"); ha && ha->kind == FrameValue::Kind::Bool) {
                                op.alpha = (slot == kMapColor) && ha->boolVal;
                            }
                        } else {
                            auto p = reply::record({
                                {"op", "decodeTexture"}, {"slot", toLowerCopy(name)},
                                {"name", rec.path}, {"checkAlpha", slot == kMapColor}
                            });
                            if (url) reply::field(p, "url", *url);
                            fx->queueRequest(rSlot, HostEffectKind::ImageDecode, std::move(p), rec.encodedBytes);
                            return CommandResult::suspendForHostEffects();
                        }
                    }
                    aid = scene.addTextureAsset(std::move(rec));
                }
                scene.setMaterialMapAssetWithUndo(mid, slot, aid, op);
            }
            const auto& material = scene.materials()[mid];
            auto assets = reply::array(kMapSlotCount);
            for (const u32 id : material.mapAssets) {
                if (id < scene.textureAssets().size()) reply::item(assets, scene.textureAssets()[id].uid.toHex());
                else reply::item(assets, nullptr);
            }
            return CommandResult::fields({{"material", material.uid.toHex()}, {"slot", name}, {"assets", std::move(assets)}});
        });

    auto findPluginTagDecl = [state](std::string_view kind, FrameValue& outMeta) -> bool {
        if (!state || !state->plugins) return false;
        for (const auto& pm : state->plugins->all()) {
            if (!pm.enabled) continue;
            const FrameValue* tags = pm.metadata.findKey("tags");
            if (!tags || tags->kind != FrameValue::Kind::Array) continue;
            for (const auto& t : tags->arrayVal) {
                if (t.kind == FrameValue::Kind::String) {
                    if (t.strVal != kind) continue;
                    FrameValue emptyDecl = FrameValue::makeObject();
                    emptyDecl.set("fields", FrameValue::makeObject());
                    std::string err;
                    if (plugin::validatePluginTagDeclaration(emptyDecl, outMeta, err) == plugin::PluginStatus::Ok) {
                        return true;
                    }
                    continue;
                }
                if (t.kind != FrameValue::Kind::Object) continue;
                const FrameValue* kv = t.findKey("kind");
                if (!kv || kv->kind != FrameValue::Kind::String || kv->strVal != kind) continue;
                std::string err;
                if (plugin::validatePluginTagDeclaration(t, outMeta, err) == plugin::PluginStatus::Ok) {
                    return true;
                }
            }
        }
        return false;
    };

    auto readOpaqueAuthoring = [&scene](EntityId eid, FrameValue& outRoot) -> bool {
        outRoot = FrameValue::makeObject();
        const auto* raw = scene.opaqueObjectParams(eid);
        if (!raw || raw->empty()) return true;
        return hash::decodeFrameValue(*raw, outRoot) && outRoot.kind == FrameValue::Kind::Object;
    };

    auto authoringBucket = [](FrameValue& root) -> FrameValue& {
        if (FrameValue* inner = root.findKeyMut("__frameHashOpaqueAuthoring");
            inner && inner->kind == FrameValue::Kind::Object) {
            return *inner;
        }
        return root;
    };

    auto authoringBucketConst = [](const FrameValue& root) -> const FrameValue& {
        if (const FrameValue* inner = root.findKey("__frameHashOpaqueAuthoring");
            inner && inner->kind == FrameValue::Kind::Object) {
            return *inner;
        }
        return root;
    };

    bus.registerCommand(
        {"tag.list", "List available tag kinds and tag summary across the scene", {}},
        [&scene, state](const CommandArgs&) -> CommandResult {
            if (state && state->effects) {
                return suspendForHostEffect(*state, HostEffectKind::PluginRuntimeOp,
                    reply::record({{"op", "tagList"}}));
            }
            u32 morphCnt = 0, physCnt = 0, curvCnt = 0, matCnt = 0;
            for (u32 i = 0; i < scene.count(); ++i) {
                const EntityId eid = scene.entityIds()[i];
                if (scene.morphTag(eid)) ++morphCnt;
                if (scene.physicsTag(eid)) ++physCnt;
                if (const auto* cts = scene.curvatureTags(eid)) curvCnt += static_cast<u32>(cts->size());
                matCnt += static_cast<u32>(scene.collectEntityMaterialChips(eid).size());
            }
            std::vector<std::string> kinds{"morph", "physics", "curvature", "material"};
            if (state && state->plugins) {
                for (const auto& pm : state->plugins->all()) {
                    if (!pm.enabled) continue;
                    for (const auto& tk : pm.tags) {
                        if (std::find(kinds.begin(), kinds.end(), tk) == kinds.end()) kinds.push_back(tk);
                    }
                }
            }
            return CommandResult::fields({{"kinds", reply::list(kinds)},
                {"morph", morphCnt}, {"physics", physCnt}, {"curvature", curvCnt}, {"material", matCnt}});
        });

    bus.registerCommand(
        {"tag.read", "Read detailed state of a tag (kind: morph|physics|curvature or plugin tag) on entities",
         {{"ids", ArgType::EntityList, true}, {"kind", ArgType::String, true}}},
        [&scene, meshes, state, findPluginTagDecl, readOpaqueAuthoring, authoringBucketConst](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::PluginRuntimeOp, "tagRead", args);
            }
            const auto& ids = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            if (ids.empty()) return {false, "ids must not be empty"};
            const std::string rawK = *CommandBus::getArg<std::string>(args, "kind");
            const std::string k = toLowerCopy(rawK);
            const bool isBuiltin = (k == "morph" || k == "physics" || k == "curvature");
            FrameValue plugDecl{};
            const bool isPlugin = !isBuiltin && findPluginTagDecl(rawK, plugDecl);
            if (!isBuiltin && !isPlugin) {
                if (state && state->effects) {
                    return suspendForHostEffect(*state, HostEffectKind::PluginRuntimeOp, reply::record({
                        {"op", "tagRead"}, {"args", commandArgsToFrameValue(scene, args)}
                    }));
                }
                return {false, "Unknown tag kind: " + k};
            }
            for (auto id : ids) if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            auto result = CommandResult::fields({{"kind", isPlugin ? rawK : k}, {"items", reply::array()}}, ids[0]);
            if (isPlugin) {
                std::vector<FrameValue> normalizedItems;
                normalizedItems.reserve(ids.size());
                const FrameValue emptyObj = FrameValue::makeObject();
                for (EntityId id : ids) {
                    FrameValue auth{};
                    if (!readOpaqueAuthoring(id, auth)) return {false, "Invalid object authoring state"};
                    const FrameValue& bucket = authoringBucketConst(auth);
                    FrameValue tagsArr = reply::array();
                    if (const FrameValue* tags = bucket.findKey("tags"); tags && tags->kind == FrameValue::Kind::Array) {
                        for (const auto& t : tags->arrayVal) {
                            if (t.kind != FrameValue::Kind::Object) continue;
                            const FrameValue* tk = t.findKey("kind");
                            if (!tk || tk->kind != FrameValue::Kind::String || tk->strVal != rawK) continue;
                            const FrameValue* tp = t.findKey("params");
                            const FrameValue& inParams = (tp && tp->kind == FrameValue::Kind::Object) ? *tp : emptyObj;
                            FrameValue normParams{};
                            std::string pErr;
                            if (plugin::validatePluginTagParams(plugDecl, inParams, false, normParams, pErr) !=
                                plugin::PluginStatus::Ok) {
                                return {false, pErr.empty() ? "Invalid plugin tag parameters" : pErr};
                            }
                            FrameValue copy = t;
                            copy.set("params", std::move(normParams));
                            reply::item(tagsArr, std::move(copy));
                        }
                    }
                    const bool present = !tagsArr.arrayVal.empty();
                    normalizedItems.push_back(reply::record({{"id", id.raw}, {"present", present}, {"tags", std::move(tagsArr)}}));
                }
                result.value->bind(result.value->root, "items", std::move(normalizedItems), [](const FrameValue& row, auto& item) {
                    item = row;
                });
                return result;
            }
            result.value->bind(result.value->root, "items", ids, [&scene, k](EntityId id, auto& item) {
                if (k == "morph") {
                    if (const auto* t = scene.morphTag(id)) {
                        item = reply::record({{"id", id.raw}, {"present", true}, {"enabled", t->enabled}, {"poses", t->poses.size()}});
                        return;
                    }
                } else if (k == "physics") {
                    if (const auto* t = scene.physicsTag(id)) {
                        item = reply::record({{"id", id.raw}, {"present", true}, {"enabled", t->enabled}, {"damping", t->damping}});
                        return;
                    }
                } else if (const auto* t = scene.curvatureTags(id); t && !t->empty()) {
                    item = reply::record({{"id", id.raw}, {"present", true},
                        {"angleDeg", t->front().angleDeg}, {"retopology", t->front().retopology}});
                    return;
                }
                item = reply::record({{"id", id.raw}, {"present", false}});
            });
            return result;
        });

    bus.registerCommand(
        {"tag.set", "Create, enable, disable, or configure a tag (morph|physics|curvature or plugin tag) on entities",
         {{"ids", ArgType::EntityList, true}, {"kind", ArgType::String, true}, {"enabled", ArgType::Bool, true},
          {"uid", ArgType::String, false}, {"add", ArgType::Bool, false}, {"params", ArgType::Any, false}}},
        [&scene, meshes, state, findPluginTagDecl, readOpaqueAuthoring, authoringBucket, authoringBucketConst](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::PluginRuntimeOp, "tagSet", args);
            }
            const auto& ids = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            if (ids.empty()) return {false, "ids must not be empty"};
            const std::string rawK = *CommandBus::getArg<std::string>(args, "kind");
            const std::string k = toLowerCopy(rawK);
            const bool isBuiltin = (k == "morph" || k == "physics" || k == "curvature");
            FrameValue plugDecl{};
            const bool isPlugin = !isBuiltin && findPluginTagDecl(rawK, plugDecl);
            if (!isBuiltin && !isPlugin) {
                if (state && state->effects) {
                    return suspendForHostEffect(*state, HostEffectKind::PluginRuntimeOp, reply::record({
                        {"op", "tagSet"}, {"args", commandArgsToFrameValue(scene, args)}
                    }));
                }
                return {false, "Unknown tag kind: " + k};
            }
            for (EntityId id : ids) {
                if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            }
            if (!meshes && k == "morph" && state && state->effects) {
                bool needsHostMeshMorph = false;
                for (EntityId id : ids) {
                    if (!scene.resolveSplineSource(id).isValid() && scene.kinds()[scene.toDense(id)] == EntityKind::Mesh) {
                        needsHostMeshMorph = true;
                        break;
                    }
                }
                if (needsHostMeshMorph) {
                    return suspendForHostEffect(*state, HostEffectKind::MorphPolygonOp, reply::record({
                        {"op", "tagSetMorph"}, {"args", commandArgsToFrameValue(scene, args)}
                    }));
                }
            }
            const bool en = *CommandBus::getArg<bool>(args, "enabled");
            const ValueArgument pStr{args, "params"};
            const auto& pObj = pStr.value();
            const bool hasParams = (pStr && !pStr.emptyText());
            if (isPlugin) {
                if (hasParams && pObj.kind != FrameValue::Kind::Object) {
                    return {false, "params must be a JSON object"};
                }
                const auto* uidArg = CommandBus::getArg<std::string>(args, "uid");
                const bool addFlag = CommandBus::getArg<bool>(args, "add") ? *CommandBus::getArg<bool>(args, "add") : false;
                std::vector<EntityId> uniqueIds;
                uniqueIds.reserve(ids.size());
                for (EntityId id : ids) {
                    if (std::find(uniqueIds.begin(), uniqueIds.end(), id) == uniqueIds.end()) uniqueIds.push_back(id);
                }
                std::vector<FrameValue> roots(uniqueIds.size());
                std::vector<plugin::ExistingTagSummary> existing;
                for (u32 ti = 0u; ti < uniqueIds.size(); ++ti) {
                    if (!readOpaqueAuthoring(uniqueIds[ti], roots[ti])) {
                        return {false, "Invalid object authoring state"};
                    }
                    const FrameValue& bucket = authoringBucketConst(roots[ti]);
                    if (const FrameValue* tags = bucket.findKey("tags"); tags && tags->kind == FrameValue::Kind::Array) {
                        for (const auto& t : tags->arrayVal) {
                            if (t.kind != FrameValue::Kind::Object) continue;
                            const FrameValue* tk = t.findKey("kind");
                            const FrameValue* tu = t.findKey("uid");
                            if (!tk || tk->kind != FrameValue::Kind::String) continue;
                            plugin::ExistingTagSummary s{};
                            s.targetIndex = ti;
                            s.kind = tk->strVal;
                            if (tu && tu->kind == FrameValue::Kind::String) s.uid = tu->strVal;
                            s.params = t.findKey("params");
                            existing.push_back(s);
                        }
                    }
                }
                std::vector<plugin::TagTargetPlan> plan;
                std::string planErr;
                const auto st = plugin::planPluginTagSet(
                    plugDecl, rawK, static_cast<u32>(uniqueIds.size()), en, addFlag,
                    uidArg ? std::optional<std::string_view>(*uidArg) : std::nullopt,
                    hasParams ? &pObj : nullptr, existing, plan, planErr);
                if (st != plugin::PluginStatus::Ok) {
                    return {false, planErr, {}, st == plugin::PluginStatus::TagNotFound ? "NOT_FOUND" : "INVALID_ARGUMENT"};
                }
                bool anyChanged = false;
                for (const auto& p : plan) if (p.action != plugin::TagPlanAction::Noop) { anyChanged = true; break; }
                if (!anyChanged) return {true, "Updated " + rawK + " tag", uniqueIds[0]};

                struct OpaqueSnap { Guid128 guid; std::optional<std::vector<u8>> bytes; };
                std::vector<OpaqueSnap> beforeSnaps, afterSnaps;
                std::vector<std::pair<EntityId, std::vector<u8>>> stagedWrites;
                beforeSnaps.reserve(uniqueIds.size());
                afterSnaps.reserve(uniqueIds.size());
                stagedWrites.reserve(uniqueIds.size());
                for (u32 ti = 0u; ti < uniqueIds.size(); ++ti) {
                    const EntityId eid = uniqueIds[ti];
                    const Guid128 guid = scene.guids()[scene.toDense(eid)];
                    const auto* prev = scene.opaqueObjectParams(eid);
                    beforeSnaps.push_back({guid, prev ? std::optional<std::vector<u8>>(*prev) : std::nullopt});
                    const auto& step = plan[ti];
                    if (step.action != plugin::TagPlanAction::Noop) {
                        FrameValue& auth = authoringBucket(roots[ti]);
                        FrameValue* tags = auth.findKeyMut("tags");
                        if (!tags || tags->kind != FrameValue::Kind::Array) {
                            auth.set("tags", FrameValue::makeArray());
                            tags = auth.findKeyMut("tags");
                        }
                        if (step.action == plugin::TagPlanAction::Add) {
                            FrameValue nt = FrameValue::makeObject();
                            nt.objectVal.emplace_back("kind", FrameValue::makeString(rawK));
                            nt.objectVal.emplace_back("uid", FrameValue::makeString(scene.allocateFreshGuid().toHex()));
                            nt.objectVal.emplace_back("params", step.normalizedParams);
                            tags->arrayVal.push_back(std::move(nt));
                        } else if (step.action == plugin::TagPlanAction::Update) {
                            const auto& matched = existing[step.matchedTag];
                            for (auto& t : tags->arrayVal) {
                                if (t.kind != FrameValue::Kind::Object) continue;
                                const FrameValue* tk = t.findKey("kind");
                                const FrameValue* tu = t.findKey("uid");
                                if (tk && tk->kind == FrameValue::Kind::String && tk->strVal == rawK &&
                                    (matched.uid.empty() || (tu && tu->kind == FrameValue::Kind::String && tu->strVal == matched.uid))) {
                                    t.set("params", step.normalizedParams);
                                    break;
                                }
                            }
                        } else if (step.action == plugin::TagPlanAction::Remove) {
                            const bool byUid = uidArg && !uidArg->empty();
                            tags->arrayVal.erase(std::remove_if(tags->arrayVal.begin(), tags->arrayVal.end(), [&](const FrameValue& t) {
                                if (t.kind != FrameValue::Kind::Object) return false;
                                const FrameValue* tk = t.findKey("kind");
                                if (!tk || tk->kind != FrameValue::Kind::String || tk->strVal != rawK) return false;
                                if (!byUid) return true;
                                const FrameValue* tu = t.findKey("uid");
                                return tu && tu->kind == FrameValue::Kind::String && tu->strVal == *uidArg;
                            }), tags->arrayVal.end());
                        }
                        std::vector<u8> encoded;
                        if (!hash::encodeFrameValue(roots[ti], encoded)) return {false, "Failed to encode plugin tag"};
                        afterSnaps.push_back({guid, encoded});
                        stagedWrites.emplace_back(eid, std::move(encoded));
                    } else {
                        afterSnaps.push_back(beforeSnaps.back());
                    }
                }
                for (auto& [eid, encoded] : stagedWrites) {
                    scene.setOpaqueObjectParams(eid, std::move(encoded));
                }
                u64 retainedBytes = 256u;
                for (const auto& s : beforeSnaps) retainedBytes += sizeof(OpaqueSnap) + (s.bytes ? s.bytes->size() : 0u);
                for (const auto& s : afterSnaps)  retainedBytes += sizeof(OpaqueSnap) + (s.bytes ? s.bytes->size() : 0u);
                auto restoreOpaque = [](SceneStore& self, const std::vector<OpaqueSnap>& snaps) {
                    for (const auto& s : snaps) {
                        const EntityId eid = self.findByGuid(s.guid);
                        if (!eid.isValid() || !self.isAlive(eid)) continue;
                        if (s.bytes) self.setOpaqueObjectParams(eid, *s.bytes);
                        else self.setOpaqueObjectParams(eid, {});
                    }
                };
                HistoryEntry he{};
                he.label = "Set " + rawK + " Tag";
                HistoryCustomOp op{};
                op.approxBytes = retainedBytes;
                op.sceneUndoFn = [restoreOpaque, bs = std::move(beforeSnaps)](SceneStore& self) { restoreOpaque(self, bs); };
                op.sceneRedoFn = [restoreOpaque, as = std::move(afterSnaps)](SceneStore& self) { restoreOpaque(self, as); };
                he.ops.push_back(std::move(op));
                scene.commitHistory(std::move(he));
                return {true, "Updated " + rawK + " tag", uniqueIds[0]};
            }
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
                        if (!SplinePhysicsTag::validSubsteps(iv->asNumber(0))) {
                            return {false, "substeps must be a positive uint32"};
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
                        if (sv->kind != FrameValue::Kind::Double || !CurvatureTag::validDistance(sv->dblVal, 0.001)) {
                            return {false, "smooth must be non-negative"};
                        }
                    }
                    if (const FrameValue* av = pObj.findKey("angle")) {
                        if (av->kind != FrameValue::Kind::Double || !CurvatureTag::validAngle(av->dblVal)) {
                            return {false, "angle must be greater than zero and at most 180 degrees"};
                        }
                    }
                    if (const FrameValue* dv = pObj.findKey("deviation")) {
                        if (dv->kind != FrameValue::Kind::Double || !CurvatureTag::validDistance(dv->dblVal, 0.001)) {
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
                        if (const FrameValue* iv = pObj.findKey("substeps")) {
                            pt.iterations = static_cast<u32>(iv->asNumber(0));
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
                            ct.angleDeg = av->dblVal;
                        }
                        if (const FrameValue* sv = pObj.findKey("smooth"); sv && sv->kind == FrameValue::Kind::Double) {
                            ct.smooth = sv->dblVal * 0.001;
                        }
                        if (const FrameValue* dv = pObj.findKey("deviation"); dv && dv->kind == FrameValue::Kind::Double) {
                            ct.deviation = dv->dblVal * 0.001;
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
            if (!meshes && k == "curvature" && state && state->effects) {
                auto ownersArr = reply::array(ids.size());
                for (EntityId id : ids) reply::item(ownersArr, scene.guids()[scene.toDense(id)].toHex());
                state->effects->emitPostEffect(HostEffectKind::CadPublish, reply::record({
                    {"owners", std::move(ownersArr)}, {"forceFullLod", false}
                }));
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
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::MorphPolygonOp, "morphEdit", args);
            }
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const std::string act = toLowerCopy(*CommandBus::getArg<std::string>(args, "action"));

            const auto* reference = CommandBus::getArg<bool>(args, "reference");
            auto tagResult = [id, showReference = reference && *reference](const MorphTag& mt, bool inspect = false, reply::Value solve = {}) {
                const char* mode = mt.mode == MorphMode::Solve ? "Solve" : (mt.mode == MorphMode::Edit ? "Edit" : "Modelling");
                const char* domain = mt.isSplineDomain ? "spline" : "polygon";
                auto params = reply::object(mt.poses.size() + 1);
                reply::field(params, "mode", mode);
                for (const auto& p : mt.poses) reply::field(params, p.name, p.weight);
                auto tag = reply::record({{"uid", mt.uid}, {"kind", "morph"}, {"domain", domain},
                    {"active", mt.activePoseId.empty() ? nullptr : mt.activePoseId.c_str()},
                    {"params", std::move(params)}, {"poses", reply::array()}});
                auto result = inspect ? CommandResult::fields({{"present", true}, {"enabled", mt.enabled},
                    {"domain", domain}, {"mode", mode}, {"hasReference", !mt.restCage.vertices.empty() || !mt.restPositions.empty()},
                    {"tag", std::move(tag)}, {"poses", reply::array()}}, id)
                    : CommandResult::fields({{"tag", std::move(tag)}}, id);
                auto& data = *result.value;
                if (solve.kind == reply::Kind::Object) reply::field(data.root, "result", std::move(solve));
                if (inspect && showReference) {
                    if (mt.isSplineDomain) {
                        bindSplineReply(result, "reference", std::shared_ptr<const SplineCageData>(
                            std::shared_ptr<const SplineCageData>{}, &mt.restCage), true);
                    } else {
                        const auto ref = std::make_shared<const morph_math::ReferenceData>(mt.buildReferenceData());
                        const auto& body = reply::field(data.root, "reference", reply::record({
                            {"vertices", reply::object()}, {"segments", reply::object()}, {"freeHandles", reply::object()}}));
                        data.view(body, "vertices", ref->vertices.size(), [ref](size_t i, auto& row) {
                            row = reply::xyz(splineMillimetres(ref->vertices[i].second));
                        }, [ref](size_t i) { return ref->vertices[i].first; });
                        data.view(body, "segments", ref->segments.size(), [ref](size_t i, auto& row) {
                            const auto& seg = ref->segments[i];
                            row = reply::record({{"id", seg.id}, {"a", seg.a}, {"b", seg.b},
                                {"ha", reply::xyz(seg.ha)}, {"hb", reply::xyz(seg.hb)}});
                        }, [ref](size_t i) { return ref->segments[i].id; });
                    }
                }
                data.view(*data.root.findKey("tag"), "poses", mt.poses.size(), [&mt](size_t i, auto& row) {
                    const auto& p = mt.poses[i];
                    const char* interp = p.interp == MorphInterp::Arc ? "Arc" : (p.interp == MorphInterp::Spline ? "Spline" : "Linear");
                    row = reply::record({{"id", p.id}, {"name", p.name}, {"weight", p.weight}, {"min", p.minWeight},
                        {"max", p.maxWeight}, {"interpolation", interp}, {"nativeCurves", p.nativeCurves},
                        {"keyCount", p.keys.size()}, {"deltaCount", p.deltas.size() + p.handleDeltas.size()},
                        {"groupCount", p.transformGroups.size()}});
                });
                if (inspect) data.view("poses", mt.poses.size(), [&mt](size_t i, auto& row) {
                    const auto& p = mt.poses[i];
                    row = reply::record({{"id", p.id}, {"name", p.name}, {"weight", p.weight}});
                });
                return result;
            };

            if (act == "inspect") {
                const auto* mt = scene.morphTag(id);
                if (!mt) return CommandResult::fields({{"present", false}, {"poses", reply::array()}}, id);
                return tagResult(*mt, true);
            }

            if (!meshes && act != "inspect" && state->effects) {
                const EntityKind ek = scene.kinds()[scene.toDense(id)];
                const EntityId splineSrc = scene.resolveSplineSource(id);
                const auto* existingMt = scene.morphTag(id);
                const bool isPolyAdd = (act == "addtag" || act == "create") && !splineSrc.isValid() && ek == EntityKind::Mesh;
                const bool isPolyExisting = existingMt && !existingMt->isSplineDomain;
                if (isPolyAdd || isPolyExisting) {
                    return suspendForHostEffect(*state, HostEffectKind::MorphPolygonOp, reply::record({
                        {"op", "edit"}, {"args", commandArgsToFrameValue(scene, args)}
                    }));
                }
            }

            auto commitMorphUndo = prepareMorphUndo(scene, id, meshes);
            auto evalNow = [&]() {
                scene.markCadDirty();
                if (meshes) scene.publishCad(*meshes);
                else if (state->effects) {
                    state->effects->emitPostEffect(HostEffectKind::CadPublish, reply::record({
                        {"owners", reply::list(std::array<std::string, 1>{scene.guids()[scene.toDense(id)].toHex()})},
                        {"forceFullLod", false}
                    }));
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
                return tagResult(mt);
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
                std::string err;
                if (morph_edit::validateMorphLimits(mn, mx, &err) != morph_edit::Status::Ok) {
                    return {false, err, {}, "INVALID_ARGUMENT"};
                }
                const std::string nm = CommandBus::getArg<std::string>(args, "name")
                                           ? *CommandBus::getArg<std::string>(args, "name")
                                           : ("Morph " + std::to_string(mt->poses.size() + 1u));
                for (const auto& ex : mt->poses) {
                    if (ex.name == nm) return {false, "Morph name already exists", {}, "INVALID_ARGUMENT"};
                }
                MorphInterp interp = MorphInterp::Arc;
                if (const auto* is = CommandBus::getArg<std::string>(args, "interpolation"); is && !is->empty()) {
                    morph_math::InterpKind ik{};
                    if (!morph_edit::parseInterp(*is, ik)) return {false, "Unknown Morph interpolation: " + *is, {}, "INVALID_ARGUMENT"};
                    interp = (ik == morph_math::InterpKind::Linear) ? MorphInterp::Linear
                           : (ik == morph_math::InterpKind::Spline ? MorphInterp::Spline : MorphInterp::Arc);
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
                return tagResult(*mt);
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
                    return tagResult(*mt);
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
                return tagResult(*mt);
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
                return tagResult(*mt);
            }

            if (act == "solve") {
                if (mt->mode != MorphMode::Solve || mt->poses.empty()) {
                    return tagResult(*mt);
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
                    return tagResult(*mt);
                }
                morph_math::InverseOptions opts{};
                // Keep the API solver in millimetres, including the damping,
                // cost improvement, pivot and restart comparisons.
                opts.tolerance = 1e-6;
                opts.residualScale = 1000.;
                const auto res = morph_math::solveInverse(model, targets, opts);
                if (!mt->commitSolvedWeights(model, res))
                    return {false, res.failure ? res.failure : "Morph result exceeds Float32 display range", {}, "INVALID_ARGUMENT"};
                evalNow();
                commitMorphUndo("Solve Morph");
                return tagResult(*mt, false, reply::record({{"values", reply::list(res.values)},
                    {"iterations", res.iterations}, {"error", res.error}, {"converged", res.converged}, {"active", res.active}}));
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
                    std::vector<std::string> validKeyStorage;
                    validKeyStorage.reserve(ref.vertices.size() + ref.segments.size() * 2u + ref.freeHandles.size() * 2u);
                    for (u32 i = 0; i < ref.vertices.size(); ++i) {
                        vIdxMap.emplace(ref.vertices[i].first, i);
                        validKeyStorage.push_back(working.isSplineDomain ? ("v:" + ref.vertices[i].first) : ref.vertices[i].first);
                    }
                    if (working.isSplineDomain) {
                        for (const auto& e : ref.segments) {
                            validKeyStorage.push_back("ha:" + e.id);
                            validKeyStorage.push_back("hb:" + e.id);
                        }
                        for (const auto& h : ref.freeHandles) {
                            if (h.hasIn)  validKeyStorage.push_back("fi:" + h.vertexId);
                            if (h.hasOut) validKeyStorage.push_back("fo:" + h.vertexId);
                        }
                    }
                    std::unordered_set<std::string_view> validKeys;
                    validKeys.reserve(validKeyStorage.size() * 2u + 1u);
                    for (const auto& s : validKeyStorage) validKeys.emplace(s);
                    std::vector<morph_edit::RawDelta> rawDeltas;
                    rawDeltas.reserve(arr.arrayVal.size());
                    for (const auto& row : arr.arrayVal) {
                        if (row.kind != FrameValue::Kind::Array || row.arrayVal.size() != 2u || row.arrayVal[0].kind != FrameValue::Kind::String ||
                            row.arrayVal[1].kind != FrameValue::Kind::Array || row.arrayVal[1].arrayVal.size() != 3u ||
                            row.arrayVal[1].arrayVal[0].kind != FrameValue::Kind::Double || row.arrayVal[1].arrayVal[1].kind != FrameValue::Kind::Double ||
                            row.arrayVal[1].arrayVal[2].kind != FrameValue::Kind::Double) {
                            return {false, "Invalid sparse delta", {}, "INVALID_ARGUMENT"};
                        }
                        const std::string& rawKey = row.arrayVal[0].strVal;
                        std::string normKey = rawKey;
                        if (working.isSplineDomain && !rawKey.starts_with("v:") && !rawKey.starts_with("ha:") &&
                            !rawKey.starts_with("hb:") && !rawKey.starts_with("fi:") && !rawKey.starts_with("fo:")) {
                            normKey = "v:" + rawKey;
                        }
                        rawDeltas.push_back({std::move(normKey), {
                            row.arrayVal[1].arrayVal[0].dblVal,
                            row.arrayVal[1].arrayVal[1].dblVal,
                            row.arrayVal[1].arrayVal[2].dblVal
                        }});
                    }
                    std::string dErr;
                    if (morph_edit::validateMorphDeltas(validKeys, rawDeltas, &dErr) != morph_edit::Status::Ok) {
                        return {false, dErr, {}, "INVALID_ARGUMENT"};
                    }
                    for (const auto& rd : rawDeltas) {
                        const Vec3f dv{
                            static_cast<f32>(rd.deltaMm.x * 0.001),
                            static_cast<f32>(rd.deltaMm.y * 0.001),
                            static_cast<f32>(rd.deltaMm.z * 0.001),
                        };
                        if (rd.key.starts_with("ha:") || rd.key.starts_with("hb:") ||
                            rd.key.starts_with("fi:") || rd.key.starts_with("fo:")) {
                            p.handleDeltas.emplace_back(rd.key, dv);
                        } else {
                            const std::string mk = morph_math::mathKeyFromRaw(rd.key);
                            const auto vit = vIdxMap.find(mk);
                            if (vit == vIdxMap.end()) return {false, "Unknown Morph delta control: " + rd.key, {}, "INVALID_ARGUMENT"};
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
                        return {false, "Invalid Morph regions", {}, "INVALID_ARGUMENT"};
                    }
                    auto& p = working.poses[idx];
                    const morph_math::ReferenceData ref = working.buildReferenceData();
                    const morph_math::PointMap pts = morph_math::extractPoints(ref);
                    std::vector<std::string> validKeyStorage;
                    validKeyStorage.reserve(pts.ids.size());
                    for (const auto& pid : pts.ids) {
                        const bool isHandle = pid.starts_with("ha:") || pid.starts_with("hb:") ||
                                              pid.starts_with("fi:") || pid.starts_with("fo:");
                        validKeyStorage.push_back((working.isSplineDomain && !isHandle) ? ("v:" + pid) : pid);
                    }
                    std::unordered_set<std::string_view> validKeys;
                    validKeys.reserve(validKeyStorage.size() * 2u + 1u);
                    for (const auto& s : validKeyStorage) validKeys.emplace(s);

                    std::vector<morph_edit::RawRegionInput> rawRegs;
                    rawRegs.reserve(arr.arrayVal.size());
                    for (const auto& rj : arr.arrayVal) {
                        if (rj.kind != FrameValue::Kind::Object) return {false, "Invalid Morph region", {}, "INVALID_ARGUMENT"};
                        const auto* ctrls = rj.findKey("controls");
                        const auto* cen = rj.findKey("center");
                        const auto* ax = rj.findKey("axis");
                        const auto* ang = rj.findKey("angle");
                        if (!ctrls || ctrls->kind != FrameValue::Kind::Array || ctrls->arrayVal.empty() ||
                            !cen || cen->kind != FrameValue::Kind::Array || cen->arrayVal.size() != 3u ||
                            cen->arrayVal[0].kind != FrameValue::Kind::Double || cen->arrayVal[1].kind != FrameValue::Kind::Double || cen->arrayVal[2].kind != FrameValue::Kind::Double ||
                            !ax || ax->kind != FrameValue::Kind::Array || ax->arrayVal.size() != 3u ||
                            ax->arrayVal[0].kind != FrameValue::Kind::Double || ax->arrayVal[1].kind != FrameValue::Kind::Double || ax->arrayVal[2].kind != FrameValue::Kind::Double ||
                            !ang || ang->kind != FrameValue::Kind::Double) {
                            return {false, "Invalid Morph region", {}, "INVALID_ARGUMENT"};
                        }
                        morph_edit::RawRegionInput rr{};
                        rr.controls.reserve(ctrls->arrayVal.size());
                        for (const auto& cv : ctrls->arrayVal) {
                            if (cv.kind != FrameValue::Kind::String) return {false, "Invalid Morph region", {}, "INVALID_ARGUMENT"};
                            std::string s = cv.strVal;
                            if (working.isSplineDomain && !s.starts_with("v:") && !s.starts_with("ha:") &&
                                !s.starts_with("hb:") && !s.starts_with("fi:") && !s.starts_with("fo:"))
                                s = "v:" + s;
                            rr.controls.push_back(std::move(s));
                        }
                        rr.centerMm = {cen->arrayVal[0].dblVal, cen->arrayVal[1].dblVal, cen->arrayVal[2].dblVal};
                        rr.axis     = {ax->arrayVal[0].dblVal, ax->arrayVal[1].dblVal, ax->arrayVal[2].dblVal};
                        rr.angleDeg = ang->dblVal;
                        if (const auto* pos = rj.findKey("position"); pos && pos->kind == FrameValue::Kind::Array && pos->arrayVal.size() == 3u) {
                            if (pos->arrayVal[0].kind != FrameValue::Kind::Double || pos->arrayVal[1].kind != FrameValue::Kind::Double || pos->arrayVal[2].kind != FrameValue::Kind::Double)
                                return {false, "Morph region position must be finite and within Float32 range", {}, "INVALID_ARGUMENT"};
                            rr.hasPosition = true;
                            rr.positionMm = {pos->arrayVal[0].dblVal, pos->arrayVal[1].dblVal, pos->arrayVal[2].dblVal};
                        }
                        if (const auto* scl = rj.findKey("scale"); scl && scl->kind == FrameValue::Kind::Array && scl->arrayVal.size() == 3u) {
                            if (scl->arrayVal[0].kind != FrameValue::Kind::Double || scl->arrayVal[1].kind != FrameValue::Kind::Double || scl->arrayVal[2].kind != FrameValue::Kind::Double)
                                return {false, "Invalid Morph region", {}, "INVALID_ARGUMENT"};
                            rr.hasScale = true;
                            rr.scale = {scl->arrayVal[0].dblVal, scl->arrayVal[1].dblVal, scl->arrayVal[2].dblVal};
                        }
                        if (const auto* rf = rj.findKey("referenceFrame"); rf && rf->kind == FrameValue::Kind::Bool) {
                            rr.referenceFrame = rf->boolVal;
                        }
                        rawRegs.push_back(std::move(rr));
                    }
                    std::string rErr;
                    if (morph_edit::validateMorphRegions(&validKeys, rawRegs, &rErr) != morph_edit::Status::Ok) {
                        return {false, rErr, {}, "INVALID_ARGUMENT"};
                    }

                    const f64 framePct = static_cast<f64>(CommandBus::getArg<i64>(args, "frame") ? *CommandBus::getArg<i64>(args, "frame") : 100);
                    const f64 q = std::lerp(p.minWeight, p.maxWeight, framePct / 100.0);
                    MorphKeyFrame kf{};
                    kf.q = q;
                    for (const auto& rr : rawRegs) {
                        std::vector<std::string> ids;
                        ids.reserve(rr.controls.size());
                        for (const auto& c : rr.controls) ids.push_back(morph_math::mathKeyFromRaw(c));
                        morph_math::RegionTransformInput tr{};
                        tr.hasCenter = true;
                        tr.center = rr.centerMm * 0.001;
                        tr.axis = rr.axis;
                        tr.angleDeg = rr.angleDeg;
                        if (rr.hasPosition) tr.position = rr.positionMm * 0.001;
                        if (rr.hasScale) tr.scale = rr.scale;
                        tr.referenceFrame = rr.referenceFrame;
                        MorphRegionOp reg{};
                        std::string err;
                        if (!morph_math::buildRegion(pts, ids, tr, {}, reg, &err)) {
                            return {false, err.empty() ? "Failed to build Morph region" : err, {}, "INVALID_ARGUMENT"};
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
                    morph_math::PointMap ptsMm = pts;
                    for (auto& pt : ptsMm.pts) pt = pt * 1000.0;
                    std::vector<std::string> validKeyStorage;
                    validKeyStorage.reserve(pts.ids.size());
                    for (const auto& pid : pts.ids) {
                        const bool isHandle = pid.starts_with("ha:") || pid.starts_with("hb:") ||
                                              pid.starts_with("fi:") || pid.starts_with("fo:");
                        validKeyStorage.push_back((working.isSplineDomain && !isHandle) ? ("v:" + pid) : pid);
                    }
                    std::unordered_set<std::string_view> validKeys;
                    validKeys.reserve(validKeyStorage.size() * 2u + 1u);
                    for (const auto& s : validKeyStorage) validKeys.emplace(s);

                    std::vector<morph_edit::RawGroupInput> rawGroups;
                    rawGroups.reserve(arr.arrayVal.size());
                    for (const auto& gj : arr.arrayVal) {
                        if (gj.kind != FrameValue::Kind::Object) return {false, "Invalid Morph transform group", {}, "INVALID_ARGUMENT"};
                        const auto* ctrls = gj.findKey("controls");
                        const auto* axes = gj.findKey("axes");
                        if (!ctrls || ctrls->kind != FrameValue::Kind::Array || ctrls->arrayVal.empty() ||
                            !axes || axes->kind != FrameValue::Kind::Array || axes->arrayVal.size() != 3u) {
                            return {false, "Invalid Morph transform group", {}, "INVALID_ARGUMENT"};
                        }
                        morph_edit::RawGroupInput rg{};
                        auto normKey = [&](const std::string& s) -> std::string {
                            if (working.isSplineDomain && !s.starts_with("v:") && !s.starts_with("ha:") &&
                                !s.starts_with("hb:") && !s.starts_with("fi:") && !s.starts_with("fo:"))
                                return "v:" + s;
                            return s;
                        };
                        for (const auto& cv : ctrls->arrayVal) {
                            if (cv.kind != FrameValue::Kind::String) return {false, "Invalid Morph transform group", {}, "INVALID_ARGUMENT"};
                            rg.controls.push_back(normKey(cv.strVal));
                        }
                        for (size_t a = 0; a < 3u; ++a) {
                            if (axes->arrayVal[a].kind != FrameValue::Kind::String) return {false, "Invalid Morph transform group", {}, "INVALID_ARGUMENT"};
                            rg.axes[a] = normKey(axes->arrayVal[a].strVal);
                        }
                        if (const auto* cv = gj.findKey("center"); cv && cv->kind == FrameValue::Kind::Array && cv->arrayVal.size() == 3u) {
                            if (cv->arrayVal[0].kind != FrameValue::Kind::Double || cv->arrayVal[1].kind != FrameValue::Kind::Double || cv->arrayVal[2].kind != FrameValue::Kind::Double) {
                                return {false, "Morph transform group center must be finite and within Float32 range", {}, "INVALID_ARGUMENT"};
                            }
                            rg.hasCenter = true;
                            rg.centerMm = {cv->arrayVal[0].dblVal, cv->arrayVal[1].dblVal, cv->arrayVal[2].dblVal};
                        }
                        rawGroups.push_back(std::move(rg));
                    }
                    std::string gErr;
                    if (morph_edit::validateMorphGroups(working.isSplineDomain, ptsMm, validKeys, rawGroups, &gErr) != morph_edit::Status::Ok) {
                        return {false, gErr, {}, "INVALID_ARGUMENT"};
                    }
                    std::vector<MorphTransformGroup> builtGroups;
                    builtGroups.reserve(rawGroups.size());
                    for (const auto& rg : rawGroups) {
                        MorphTransformGroup grp{};
                        for (const auto& c : rg.controls) grp.ids.push_back(morph_math::mathKeyFromRaw(c));
                        for (size_t a = 0; a < 3u; ++a) grp.frame.axes[a] = morph_math::mathKeyFromRaw(rg.axes[a]);
                        const Vec3d cen = rg.hasCenter ? (rg.centerMm * 0.001) : *pts.find(grp.frame.axes[0]);
                        std::string err;
                        if (!morph_math::computeAnchor(pts, cen, {}, grp.frame.anchor, &err)) {
                            return {false, err.empty() ? "Invalid Morph transform group" : err, {}, "INVALID_ARGUMENT"};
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
                    const auto index = working.indexPoses();
                    for (const auto& [pk, pv] : obj.objectVal) {
                        if (pv.kind != FrameValue::Kind::Double || !std::isfinite(pv.dblVal)) {
                            return {false, "Morph weight for '" + pk + "' must be a finite number"};
                        }
                        const auto it = index.find(pk);
                        if (it == index.end()) return {false, "Unknown morph pose: " + pk};
                        working.setPoseWeight(it->second, pv.dblVal);
                    }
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
                    return tagResult(*mt);
                }
                if (!working.weightsRepresentable())
                    return {false, "Morph exceeds Float32 display range", {}, "INVALID_ARGUMENT"};
                working.mode = MorphMode::Solve;
                if (mt->editSession.active) scene.exitMorphEditSession(id);
                working.editSession = mt->editSession;
                *mt = std::move(working);
                ++mt->evalRevision;
                evalNow();
                commitMorphUndo("Edit Morph");
                return tagResult(*mt);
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
        [&scene, meshes, state, readDouble](const CommandArgs& args) -> CommandResult {
            const auto* inspect = CommandBus::getArg<bool>(args, "inspectOnly");
            const auto* clear = CommandBus::getArg<bool>(args, "clearExisting");
            const auto* name = CommandBus::getArg<std::string>(args, "name");
            const auto* mode = CommandBus::getArg<std::string>(args, "mode");
            const auto* b64 = CommandBus::getArg<std::string>(args, "base64");
            const auto* url = CommandBus::getArg<std::string>(args, "url");
            const auto* id = CommandBus::getArg<EntityId>(args, "id");
            if (((b64 == nullptr) == (url == nullptr)) || (b64 && b64->empty()) || (url && url->empty()))
                return {false, "Provide exactly one of url or base64", {}, "INVALID_ARGUMENT"};
            if (args.contains("id") && (!id || !scene.isAlive(*id))) return {false, "Skeleton target not found", {}, "NOT_FOUND"};
            if (!meshes && state->effects && !(inspect && *inspect)) {
                return suspendForHostEffect(*state, HostEffectKind::MorphPolygonOp, reply::record({
                    {"op", "importSkeleton"},
                    {"args", commandArgsToFrameValue(scene, args)}
                }));
            }

            io::ParsedGltfScene data{};
            std::string error;
            {
                std::vector<u8> bytes;
                if (b64) {
                    if (!decodeBase64Any(*b64, bytes) || bytes.empty())
                        return {false, "Invalid base64 glTF/GLB payload", {}, "INVALID_ARGUMENT"};
                } else {
                    std::string readErr;
                    if (meshes && state->fileRuntime && state->fileRuntime->readFileBytes(*url, bytes, readErr)) {
                        // loaded via host file runtime
                    } else if (!meshes && state->effects) {
                        auto* fx = state->effects;
                        const u32 slot = fx->nextRequestSlot();
                        if (const auto* rep = fx->replyFor(slot)) {
                            if (!rep->ok) {
                                return {false, rep->errorMessage.empty() ? ("Failed to open glTF/GLB skeleton file: " + *url) : rep->errorMessage,
                                        EntityId::invalid(), staticErrorCode(rep->errorCode)};
                            }
                            bytes = rep->blob;
                        } else {
                            fx->queueRequest(slot, HostEffectKind::SceneFileIo, reply::record({
                                {"op", "readBytes"}, {"url", *url}
                            }));
                            return CommandResult::suspendForHostEffects();
                        }
                    } else {
                        return {false, "Failed to open glTF/GLB skeleton file: " + *url, {}, "NOT_FOUND"};
                    }
                }
                io::GltfDecodeOptions opts{};
                opts.units = 1;
                opts.allowSkeletonOnly = id || (inspect && *inspect);
                if (!io::decodeGltfWeb(bytes, {}, data, &error, opts))
                    return {false, error.empty() ? "Failed to decode glTF skeleton" : error, {}, "INVALID_ARGUMENT"};
            }
            const auto& sk = data.skeletonData;
            if (sk.skins.empty()) return {false, "glTF/GLB contains no skins", {}, "INVALID_ARGUMENT"};
            if (inspect && *inspect) {
                auto skins = reply::array(), anims = reply::array(), sources = reply::array();
                for (const auto& s : sk.skins) {
                    auto joints = reply::array();
                    for (i32 i : s.joints) reply::item(joints, size_t(i) < sk.nodes.size() && !sk.nodes[i].name.empty()
                        ? sk.nodes[i].name : "Node " + std::to_string(i));
                    reply::item(skins, reply::record({{"index", s.index}, {"name", s.name}, {"jointCount", s.joints.size()},
                                                      {"joints", std::move(joints)}}));
                }
                for (const auto& a : sk.animations)
                    reply::item(anims, reply::record({{"index", a.index}, {"name", a.name}, {"duration", a.duration},
                                                      {"channels", a.channels.size()}}));
                for (const auto& sm : sk.skinnedMeshes) {
                    if (size_t(sm.meshIndex) >= data.meshes.size()) continue;
                    const auto& mesh = data.meshes[sm.meshIndex];
                    reply::item(sources, reply::record({{"name", sm.name}, {"skinIndex", sm.skinIndex},
                        {"vertices", mesh.positions.size()/3}, {"triangles", mesh.indices.size()/3}}));
                }
                return CommandResult::fields({{"skins", std::move(skins)}, {"animations", std::move(anims)},
                                              {"skinnedMeshes", std::move(sources)}});
            }

            io::GltfSkeletonImport req;
            req.target = id ? *id : EntityId::invalid();
            const f64 skin = readDouble(args, "skin", 0), clip = readDouble(args, "animation", 0);
            if (!(skin >= 0 && skin < sk.skins.size() && std::floor(skin) == skin &&
                  clip >= 0 && (clip == 0 || clip < sk.animations.size()) && std::floor(clip) == clip))
                return {false, "Invalid skeleton skin or animation index", {}, "INVALID_ARGUMENT"};
            req.skinIndex = static_cast<size_t>(skin);
            req.animationIndex = static_cast<size_t>(clip);
            req.clearExisting = clear && *clear;
            const auto* anim = sk.animations.empty() ? nullptr : &sk.animations[req.animationIndex];
            req.timing.keyframes = !mode || *mode == "keyframes";
            req.timing.duration = anim && anim->duration > 0 ? anim->duration : 1;
            req.timing.samples = readDouble(args, "samples", 0);
            req.timing.fps = readDouble(args, "fps", 60);
            req.timing.frameStart = readDouble(args, "frameStart", 0);
            req.timing.frameEnd = readDouble(args, "frameEnd", -1);
            if (const ValueArgument times{args, "times"}; times) {
                const auto& a = times.value();
                if (a.kind != FrameValue::Kind::Array) return {false, "Invalid skeleton sample times", {}, "INVALID_ARGUMENT"};
                for (const auto& t : a.arrayVal) req.times.push_back(t.asNumber(-1));
            }
            if (id) {
                const auto* quad = scene.quadPatchTag(*id);
                if (quad) return {false, "Morph requires an editable source mesh", {}, "UNSUPPORTED"};
            }
            if (!meshes) {
                if (auto* fx = state->effects) {
                    const u32 slot = fx->nextRequestSlot();
                    if (const auto* rep = fx->replyFor(slot)) {
                        if (!rep->ok) {
                            return {false, rep->errorMessage.empty() ? "Host skeleton import failed" : rep->errorMessage,
                                    EntityId::invalid(), staticErrorCode(rep->errorCode)};
                        }
                        return CommandResult::data(rep->data);
                    }
                    auto params = reply::record({
                        {"op", "importSkeleton"},
                        {"args", commandArgsToFrameValue(scene, args)},
                        {"skin", static_cast<u32>(req.skinIndex)},
                        {"animation", static_cast<u32>(req.animationIndex)}
                    });
                    fx->queueRequest(slot, HostEffectKind::MorphPolygonOp, std::move(params));
                    return CommandResult::suspendForHostEffects();
                }
                return {false, "Host skeleton import unavailable without mesh storage", {}, "UNAVAILABLE"};
            }
            auto& dest = *meshes;
            JobSystem jobs(1);
            auto run = [&] { return io::importSkeleton(data, name ? *name : "skeleton.glb", scene, dest, jobs, req, &error); };
            if (id) {
                auto commit = prepareMorphUndo(scene, *id, meshes, true);
                if (!run()) return {false, error, {}, "INVALID_ARGUMENT"};
                if (meshes) scene.publishCad(*meshes);
                commit("Import Skeleton Morph");
            } else if (!run()) return {false, error, {}, "INVALID_ARGUMENT"};
            const auto& tag = *scene.morphTag(req.target);
            auto poses = reply::array();
            for (size_t i = req.firstPose; i < tag.poses.size(); ++i) {
                const auto& p = tag.poses[i];
                reply::item(poses, reply::record({{"id", p.id}, {"name", p.name},
                                                   {"deltas", p.deltas.size()+p.handleDeltas.size()}}));
            }
            return CommandResult::fields({{"id", scene.guids()[scene.toDense(req.target)].toHex()},
                {"domain", tag.isSplineDomain ? "spline" : "polygon"}, {"mode", req.timing.keyframes ? "keyframes" : "poses"},
                {"animation", anim && !anim->name.empty() ? anim->name.c_str() : nullptr},
                {"duration", req.timing.duration}, {"poseCount", tag.poses.size()-req.firstPose},
                {"poses", std::move(poses)}, {"frames", reply::list(req.frames)}}, req.target);
        });

    auto buildPhysicsInspectResult = [&scene](EntityId id, const SplinePhysicsTag& pt) -> CommandResult {
        const EntityId splineSrc = scene.resolveSplineSource(id);
        const auto* sd = splineSrc.isValid() ? scene.splineData(splineSrc) : nullptr;
        const u32 vCount = sd ? static_cast<u32>(sd->cage.vertices.size()) : static_cast<u32>(pt.restPos.size());
        std::vector<std::string> vertIdStrings;
        std::vector<std::string_view> vertIds;
        vertIdStrings.reserve(vCount);
        vertIds.reserve(vCount);
        for (u32 i = 0u; i < vCount; ++i) {
            if (sd && !sd->cage.vertices[i].id.empty()) vertIdStrings.push_back(sd->cage.vertices[i].id);
            else vertIdStrings.push_back("v" + std::to_string(i));
        }
        for (const auto& s : vertIdStrings) vertIds.push_back(s);
        physics_edit::PhysicsConfigMm cfg{};
        cfg.version     = pt.version;
        cfg.enabled     = pt.enabled;
        cfg.defaultMass = pt.vertexMass;
        if (!pt.namedMasses.empty()) {
            cfg.masses = pt.namedMasses;
        } else if (!pt.vertexMasses.empty()) {
            for (u32 i = 0u; i < std::min<u32>(static_cast<u32>(pt.vertexMasses.size()), vCount); ++i) {
                cfg.masses.emplace_back(vertIdStrings[i], pt.vertexMasses[i]);
            }
        }
        const auto counts = physics_edit::summarizePhysicsCounts(std::optional<physics_edit::PhysicsConfigMm>(cfg), vertIds);
        reply::Value ground;
        if (pt.hasGroundY) reply::assign(ground, pt.groundY * 1000.0);
        return CommandResult::fields({{"id", scene.guids()[scene.toDense(id)].toHex()},
            {"config", hash::physicsConfig(scene, id, pt, 1000.0)},
            {"version", pt.version}, {"enabled", pt.enabled}, {"initialized", pt.initialized},
            {"particles", pt.restPos.size()}, {"vertexCount", counts.vertexCount}, {"dynamicVertices", counts.dynamicVertices},
            {"pinnedVertices", counts.pinnedVertices}, {"step", pt.simStep}, {"kineticEnergy", pt.lastKinetic * 1e6},
            {"maxDisplacement", pt.lastMaxDisp * 1000.0}, {"substeps", pt.iterations},
            {"defaultMass", pt.vertexMass}, {"damping", pt.damping}, {"stiffness", pt.stretchStiff},
            {"bendStiffness", pt.bendStiff}, {"followStiffness", pt.followStiff}, {"groundY", std::move(ground)},
            {"colliders", pt.colliders.size() + pt.colliderEntityGuids.size()},
            {"gravity", reply::xyz(pt.gravity * 1000.0)}}, id);
    };

    bus.registerCommand(
        {"physics.inspect", "Inspect XPBD SplinePhysicsTag particles, constraints, gravity, masses, and colliders",
         {{"id", ArgType::EntityId, true}}},
        [&scene, meshes, state, buildPhysicsInspectResult](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::MeshReadback, "physicsInspect", args);
            }
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            const auto* pt = (id.isValid() && scene.isAlive(id)) ? scene.physicsTag(id) : nullptr;
            if (!pt) return {false, "Entity has no SplinePhysicsTag"};
            return buildPhysicsInspectResult(id, *pt);
        });

    bus.registerCommand(
        {"physics.reset", "Reset XPBD spline physics particles back to rest spline cage",
         {{"id", ArgType::EntityId, false}}},
        [&scene, meshes, state, buildPhysicsInspectResult](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::MorphPolygonOp, "physicsReset", args);
            }
            const auto* idArg = CommandBus::getArg<EntityId>(args, "id");
            if (!idArg || !idArg->isValid()) {
                auto resetIds = reply::array();
                std::vector<std::string> ownersHex;
                for (u32 sl = 0u; sl < scene.count(); ++sl) {
                    const EntityId eid = scene.entityIds()[sl];
                    if (scene.physicsTag(eid)) {
                        const auto h = scene.guids()[sl].toHex();
                        reply::item(resetIds, h);
                        ownersHex.push_back(h);
                    }
                }
                scene.restoreAllSplinePhysicsToRest();
                if (meshes) scene.publishCad(*meshes);
                else if (state->effects && !ownersHex.empty()) {
                    state->effects->emitPostEffect(HostEffectKind::CadPublish, reply::record({
                        {"owners", reply::list(ownersHex)}, {"forceFullLod", false}, {"isPhysicsStep", true}
                    }));
                }
                auto res = CommandResult::fields({{"reset", std::move(resetIds)}});
                res.message = "Physics reset to rest cage";
                return res;
            }
            const EntityId id = *idArg;
            auto* pt = scene.isAlive(id) ? scene.physicsTag(id) : nullptr;
            const EntityId src = scene.resolveSplineSource(id);
            auto* sd = src.isValid() ? scene.splineDataMut(src) : nullptr;
            if (!pt || !sd) return {false, "Entity requires Spline/SplinePatch + SplinePhysicsTag"};
            pt->restoreToRest(sd->cage);
            scene.markCadDirty();
            if (meshes) scene.publishCad(*meshes);
            else if (state->effects) {
                state->effects->emitPostEffect(HostEffectKind::CadPublish, reply::record({
                    {"owners", reply::list(std::array<std::string, 1>{scene.guids()[scene.toDense(id)].toHex()})},
                    {"forceFullLod", false}, {"isPhysicsStep", true}
                }));
            }
            auto res = buildPhysicsInspectResult(id, *pt);
            res.message = "Physics reset to rest cage";
            return res;
        });

    bus.registerCommand(
        {"physics.setMasses", "Set defaultMass or per-vertex masses map on SplinePhysicsTag",
         {{"id", ArgType::EntityId, true}, {"masses", ArgType::Any, false},
          {"defaultMass", ArgType::Double, false}, {"replace", ArgType::Bool, false}}},
        [&scene, meshes, state, readDouble](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::MorphPolygonOp, "physicsSetMasses", args);
            }
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const EntityId splineSrc = scene.resolveSplineSource(id);
            const auto* sd = splineSrc.isValid() ? scene.splineData(splineSrc) : nullptr;
            if (!sd) return {false, "Physics requires a spline cage", {}, "UNSUPPORTED"};

            physics_edit::PhysicsMassPatch patch{};
            if (const auto* rep = CommandBus::getArg<bool>(args, "replace"); rep && *rep) patch.replace = true;
            if (args.contains("defaultMass")) {
                patch.hasDefaultMass = true;
                patch.defaultMass = readDouble(args, "defaultMass", -1.0);
            }
            if (const ValueArgument mStr{args, "masses"}; mStr && !mStr.emptyText()) {
                const auto& obj = mStr.value();
                if (obj.kind != FrameValue::Kind::Object) {
                    return {false, "masses must be a JSON object mapping vertex IDs to non-negative numbers", {}, "INVALID_ARGUMENT"};
                }
                patch.masses.reserve(obj.objectVal.size());
                for (const auto& [mk, mv] : obj.objectVal) {
                    if (mv.kind != FrameValue::Kind::Double) {
                        return {false, "Invalid per-vertex mass for '" + mk + "'", {}, "INVALID_ARGUMENT"};
                    }
                    patch.masses.emplace_back(mk, mv.dblVal);
                }
            }

            std::vector<std::string> vertIdStrings;
            std::vector<std::string_view> vertIds;
            vertIdStrings.reserve(sd->cage.vertices.size());
            vertIds.reserve(sd->cage.vertices.size());
            for (size_t vi = 0; vi < sd->cage.vertices.size(); ++vi) {
                const auto& key = sd->cage.vertices[vi].id;
                vertIdStrings.push_back(key.empty() ? ("v" + std::to_string(vi)) : key);
                vertIds.push_back(vertIdStrings.back());
            }

            const std::optional<SplinePhysicsTag> beforeTag = scene.physicsTag(id) ? std::optional<SplinePhysicsTag>(*scene.physicsTag(id)) : std::nullopt;
            std::optional<physics_edit::PhysicsConfigMm> beforeCfg;
            if (beforeTag.has_value()) {
                physics_edit::PhysicsConfigMm cfg{};
                cfg.version = beforeTag->version;
                cfg.enabled = beforeTag->enabled;
                cfg.defaultMass = beforeTag->vertexMass;
                cfg.gravityMm = beforeTag->gravity * 1000.0;
                cfg.damping = beforeTag->damping;
                cfg.stiffness = beforeTag->stretchStiff;
                cfg.bendStiffness = beforeTag->bendStiff;
                cfg.followStiffness = beforeTag->followStiff;
                cfg.substeps = beforeTag->iterations;
                cfg.hasGroundY = beforeTag->hasGroundY;
                cfg.groundYMm = beforeTag->groundY * 1000.0;
                cfg.colliders = beforeTag->colliders;
                if (!beforeTag->namedMasses.empty()) {
                    cfg.masses = beforeTag->namedMasses;
                } else if (!beforeTag->vertexMasses.empty()) {
                    for (size_t vi = 0; vi < std::min(beforeTag->vertexMasses.size(), vertIds.size()); ++vi) {
                        cfg.masses.emplace_back(std::string(vertIds[vi]), beforeTag->vertexMasses[vi]);
                    }
                }
                beforeCfg = std::move(cfg);
            }

            physics_edit::PhysicsConfigPlan plan{};
            std::string err;
            const auto st = physics_edit::planPhysicsSetMasses(beforeCfg, vertIds, patch, plan, &err);
            if (st == physics_edit::Status::NoOp) {
                return {true, "Updated physics masses", id};
            }
            if (st != physics_edit::Status::Ok) {
                return {false, err, {}, physics_edit::statusErrorCode(st)};
            }

            const Guid128 targetGuid = scene.guids()[scene.toDense(id)];
            auto& pt = scene.ensurePhysicsTag(id);
            pt.vertexMass = plan.next.defaultMass;
            pt.namedMasses = std::move(plan.next.masses);
            if (pt.namedMasses.empty()) pt.vertexMasses.clear();
            else pt.syncNamedMasses(sd->cage);
            const SplinePhysicsTag afterTag = pt;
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
        [&scene, meshes, state, readDouble](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::MorphPolygonOp, "physicsStep", args);
            }
            const EntityId onlyId = CommandBus::getArg<EntityId>(args, "id") ? *CommandBus::getArg<EntityId>(args, "id") : EntityId::invalid();
            const i64 reqSteps = CommandBus::getArg<i64>(args, "steps") ? *CommandBus::getArg<i64>(args, "steps") : 1;
            const f64 dt = readDouble(args, "dt", 1.0 / 60.0);
            if (reqSteps < 1 || reqSteps > TimelineState::maxExactFrame || !(dt > 0) || !std::isfinite(dt))
                return {false, "Expected exact positive steps and finite dt", {}, "INVALID_ARGUMENT"};
            struct Target {
                EntityId id, source;
                std::optional<SplinePhysicsTag> tag;
                std::vector<Vec3d> pose;
            };
            std::vector<Target> targets;
            auto add = [&](EntityId id) {
                const auto* pt = scene.physicsTag(id);
                if (!pt || !pt->enabled) return;
                const EntityId source = scene.resolveSplineSource(id);
                if (source.isValid()) targets.push_back({id, source, {}, {}});
            };
            if (onlyId.isValid()) add(onlyId);
            else for (const auto id : scene.entityIds()) add(id);
            if (targets.empty()) return {false, "No enabled physics spline targets found", {}, "INVALID_ARGUMENT"};
            // A single step already uses scratch storage until success. For
            // interacting targets or multiple frames, preserve only cage state.
            const bool rollback = reqSteps > 1 || targets.size() > 1;
            for (auto& t : targets) {
                const auto* pt = scene.physicsTag(t.id);
                physics_edit::PhysicsStepPlan stepPlan{};
                std::string stepErr;
                const auto stepSt = physics_edit::planPhysicsStep(pt->simStep, pt->enabled, static_cast<f64>(reqSteps), dt, stepPlan, &stepErr);
                if (stepSt != physics_edit::Status::Ok)
                    return {false, stepErr, {}, physics_edit::statusErrorCode(stepSt)};
                if (rollback || !pt->initialized) t.tag = *pt;
                if (!rollback) continue;
                const auto& cage = scene.splineData(t.source)->cage;
                t.pose.reserve(cage.vertices.size() + 2 * cage.segments.size());
                for (const auto& v : cage.vertices) t.pose.push_back(v.pos);
                for (const auto& s : cage.segments) { t.pose.push_back(s.ha); t.pose.push_back(s.hb); }
            }
            std::vector<u32> reb;
            std::vector<Guid128> dirtyOwners;
            PhysicsProgress progress{SceneStore::physicsCheckpoint};
            i64 stepped = 0;
            while (stepped < reqSteps) {
                progress.stationary = targets.size() == 1;
                const bool okStep = meshes
                    ? scene.stepSplinePhysics(dt, *meshes, reb, {}, onlyId, &progress)
                    : scene.stepSplinePhysicsCagesOnly(dt, dirtyOwners, onlyId, &progress);
                if (!okStep) {
                    for (auto& t : targets) {
                        if (t.tag) *scene.physicsTag(t.id) = std::move(*t.tag);
                        if (t.pose.empty()) continue;
                        auto& cage = scene.splineDataMut(t.source)->cage;
                        auto it = t.pose.begin();
                        for (auto& v : cage.vertices) v.pos = *it++;
                        for (auto& s : cage.segments) { s.ha = *it++; s.hb = *it++; }
                    }
                    if (rollback && meshes) scene.evaluateCadGenerators(*meshes, reb);
                    if (progress.cancelled) return {false, "Physics cancelled", {}, "CANCELLED"};
                    return {false, "Invalid physics state or numeric overflow", {}, "INVALID_ARGUMENT"};
                }
                ++stepped;
                if (progress.stationary) {
                    scene.physicsTag(targets.front().id)->simStep += static_cast<u64>(reqSteps - stepped);
                    stepped = reqSteps;
                }
            }
            if (!meshes && state->effects && !dirtyOwners.empty()) {
                auto ownersArr = reply::array(dirtyOwners.size());
                for (const auto& g : dirtyOwners) reply::item(ownersArr, g.toHex());
                state->effects->emitPostEffect(HostEffectKind::CadPublish, reply::record({
                    {"owners", std::move(ownersArr)},
                    {"forceFullLod", false},
                    {"isPhysicsStep", true}
                }));
            }
            if (onlyId.isValid() && scene.isAlive(onlyId)) {
                if (const auto* pt = scene.physicsTag(onlyId))
                    return CommandResult::fields({{"steps", stepped}, {"step", pt->simStep},
                        {"dynamicVertices", pt->lastDynamicVerts}, {"pinnedVertices", pt->lastPinnedVerts},
                        {"kineticEnergy", pt->lastKinetic * 1e6}, {"maxDisplacement", pt->lastMaxDisp * 1000.0}});
            }
            return CommandResult::fields({{"steps", stepped}});
        });
}

} // namespace frame::editor::ai_detail
