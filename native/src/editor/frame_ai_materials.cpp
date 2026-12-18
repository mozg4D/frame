#include "frame_ai_internal.hpp"

namespace frame::editor::ai_detail {

void registerMaterialsAndPhysics(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state) {
    auto parseStrictJsonIntArray = makeParseStrictJsonIntArray();
    auto readDouble = makeReadDouble();
    auto resolveEntity = makeResolveEntity(scene);
    auto ensureMeshVec = makeEnsureMeshVec(meshes);

    // =========================================================================
    // 5. Materials & Tags (exact Web canonical schemas)
    // =========================================================================
    bus.registerCommand(
        {"material.remove", "Remove material tags from an object (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"tag", ArgType::String, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            if (!scene.setEntityMaterialWithUndo(std::span<const EntityId>(&id, 1), kInvalidU32)) return {false, "Failed to clear material"};
            return {true, "Removed material assignment", id};
        });

    bus.registerCommand(
        {"material.assign", "Assign a material to an entity (or face/cell mask) with Undo",
         {{"id", ArgType::EntityId, true}, {"material", ArgType::String, true},
          {"selection", ArgType::Bool, false}, {"faces", ArgType::Any, false}}},
        [&scene, meshes, state, parseStrictJsonIntArray](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            u32 matId = kInvalidU32;
            if (!resolveMaterialToken(scene, *CommandBus::getArg<std::string>(args, "material"), matId) ||
                matId >= scene.materials().size()) {
                return {false, "Material not found"};
            }
            const bool useSel = CommandBus::getArg<bool>(args, "selection") ? *CommandBus::getArg<bool>(args, "selection") : false;
            const std::string* facesStr = CommandBus::getArg<std::string>(args, "faces");
            const bool hasFacesArg = (facesStr != nullptr);
            if (!useSel && !hasFacesArg) {
                scene.setEntityMaterialWithUndo(std::span<const EntityId>(&id, 1), matId);
                return {true, "Assigned material", id};
            }

            const u32 slot = scene.toDense(id);
            const u32 mi = scene.meshIndices()[slot];
            const size_t triCount = (meshes && mi < meshes->size()) ? ((*meshes)[mi].indices.size() / 3u) : 0u;

            std::vector<u32> maskFaces;
            std::vector<u32> maskCells;
            if (hasFacesArg) {
                std::string_view sv = *facesStr;
                while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
                while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
                std::vector<i64> rawFaces;
                if (sv.size() < 2 || sv.front() != '[' || sv.back() != ']' ||
                    !parseStrictJsonIntArray(sv.substr(1, sv.size() - 2), rawFaces) || rawFaces.empty()) {
                    return {false, "faces must be a non-empty array of valid triangle indices"};
                }
                std::unordered_set<u32> seen;
                for (i64 fi : rawFaces) {
                    if (fi < 0 || static_cast<size_t>(fi) >= triCount) {
                        return {false, "Face index out of range"};
                    }
                    const u32 ufi = static_cast<u32>(fi);
                    if (seen.insert(ufi).second) maskFaces.push_back(ufi);
                }
                std::sort(maskFaces.begin(), maskFaces.end());
            } else {
                if (scene.selectedEntity() != id || state->selectedComponents.empty()) {
                    return {false, "No selected faces or cells on target entity"};
                }
                const SplineNodeData* sd = scene.splineData(id);
                if (!sd && scene.kinds()[slot] == EntityKind::SplinePatch) {
                    for (EntityId ch : scene.childrenOf(id)) {
                        if (const auto* chSd = scene.splineData(ch); chSd && !chSd->cage.sourceCells.empty()) { sd = chSd; break; }
                    }
                }
                bool anyCell = false, anyFace = false;
                std::unordered_set<u32> seen;
                for (const auto& ck : state->selectedComponents) {
                    if (ck.rfind("cell:", 0) == 0) {
                        anyCell = true;
                        const std::string numStr = ck.substr(5);
                        char* ep = nullptr;
                        const long ci = std::strtol(numStr.c_str(), &ep, 10);
                        const size_t cellLimit = sd ? sd->cage.sourceCells.size() : 0u;
                        if (numStr.empty() || !ep || *ep != '\0' || ci < 0 || static_cast<size_t>(ci) >= cellLimit) {
                            return {false, "Selected cell index out of range"};
                        }
                        if (seen.insert(static_cast<u32>(ci)).second) maskCells.push_back(static_cast<u32>(ci));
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
                if (t.faceIndices.empty() && t.cellIndices.empty() && t.authoredFaceMaskBytes == 0u) {
                    hasUnmasked = true;
                    break;
                }
            }
            if (!hasUnmasked && baseMat != kInvalidU32 && baseMat < scene.materials().size()) {
                MaterialFaceTag baseTag{};
                baseTag.tagUid     = scene.allocateFreshGuid();
                baseTag.materialId = baseMat;
                afterTags.insert(afterTags.begin(), std::move(baseTag));
            }
            MaterialFaceTag newTag{};
            newTag.tagUid      = scene.allocateFreshGuid();
            newTag.materialId  = matId;
            newTag.faceIndices = std::move(maskFaces);
            newTag.cellIndices = std::move(maskCells);
            if (!newTag.faceIndices.empty() && triCount > 0u) {
                newTag.authoredFaceMaskBytes = static_cast<u32>((triCount + 7u) / 8u);
            }
            afterTags.push_back(std::move(newTag));

            const Guid128 ownerGuid = scene.guids()[slot];
            auto applyTags = [&scene, meshes, ownerGuid](const std::vector<MaterialFaceTag>& tags) {
                const EntityId eid = scene.findByGuid(ownerGuid);
                if (!eid.isValid() || !scene.isAlive(eid)) return;
                scene.setMaterialTags(eid, tags);
                const u32 sl = scene.toDense(eid);
                const u32 mIdx = scene.meshIndices()[sl];
                if (meshes && mIdx < meshes->size()) {
                    (*meshes)[mIdx].triMaterialIds.clear();
                    (*meshes)[mIdx].materialPalette.clear();
                    scene.applyMaterialTagsToMesh(eid, (*meshes)[mIdx]);
                }
            };

            applyTags(afterTags);
            HistoryCustomOp op{};
            op.approxBytes = sizeof(MaterialFaceTag) * (beforeTags.size() + afterTags.size()) + 256u;
            op.undoFn = [applyTags, b = std::move(beforeTags)]() { applyTags(b); };
            op.redoFn = [applyTags, a = std::move(afterTags)]() { applyTags(a); };
            scene.commitHistory(HistoryEntry{"Assign Material Mask", {std::move(op)}});
            return {true, "Assigned masked material", id};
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
                if (const auto* mts = scene.materialTags(eid))  matCnt  += static_cast<u32>(mts->size());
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
        [&scene](const CommandArgs& args) -> CommandResult {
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
            const std::string* pStr = CommandBus::getArg<std::string>(args, "params");
            SimpleJson pObj{};
            const bool hasParams = (pStr && !pStr->empty());
            if (hasParams) {
                if (!parseSimpleJson(*pStr, pObj) || pObj.k != SimpleJson::K::Obj) {
                    return {false, "params must be a JSON object"};
                }
                if (k == "physics") {
                    if (const SimpleJson* dv = pObj.find("damping")) {
                        if (dv->k != SimpleJson::K::Num || !std::isfinite(dv->n) || dv->n < 0.0 || dv->n > 1.0) {
                            return {false, "damping must be a finite number in [0, 1]"};
                        }
                    }
                    if (const SimpleJson* dm = pObj.find("defaultMass")) {
                        if (dm->k != SimpleJson::K::Num || !std::isfinite(dm->n) || dm->n < 0.0) {
                            return {false, "defaultMass must be >= 0"};
                        }
                    }
                } else if (k == "curvature") {
                    if (const SimpleJson* sv = pObj.find("smooth")) {
                        if (sv->k != SimpleJson::K::Num || !std::isfinite(sv->n) || sv->n < 0.0) {
                            return {false, "smooth must be non-negative"};
                        }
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
            auto restoreTag = [&scene, k](const TagSnap& s) {
                const EntityId eid = scene.findByGuid(s.guid);
                if (!eid.isValid() || !scene.isAlive(eid)) return;
                if (k == "morph") {
                    if (s.morph) scene.ensureMorphTag(eid) = *s.morph;
                    else scene.removeMorphTag(eid);
                } else if (k == "physics") {
                    if (s.physics) scene.ensurePhysicsTag(eid) = *s.physics;
                    else scene.removePhysicsTag(eid);
                } else if (k == "curvature") {
                    scene.removeCurvatureTag(eid);
                    if (s.curvature) {
                        for (const auto& ct : *s.curvature) scene.addCurvatureTag(eid, ct);
                    }
                }
                scene.markCadDirty();
            };

            std::vector<TagSnap> beforeSnaps;
            beforeSnaps.reserve(ids.size());
            for (EntityId id : ids) beforeSnaps.push_back(captureTag(id));

            for (EntityId id : ids) {
                if (k == "morph") {
                    auto& mt = scene.ensureMorphTag(id);
                    mt.enabled = en;
                } else if (k == "physics") {
                    auto& pt = scene.ensurePhysicsTag(id);
                    pt.enabled = en;
                    if (hasParams) {
                        if (const SimpleJson* dv = pObj.find("damping"); dv && dv->k == SimpleJson::K::Num) {
                            pt.damping = std::clamp(dv->n, 0.0, 1.0);
                        }
                        if (const SimpleJson* sv = pObj.find("stiffness"); sv && sv->k == SimpleJson::K::Num) {
                            pt.stretchStiff = std::clamp(sv->n, 0.0, 1.0);
                        }
                        if (const SimpleJson* bv = pObj.find("bendStiffness"); bv && bv->k == SimpleJson::K::Num) {
                            pt.bendStiff = std::clamp(bv->n, 0.0, 1.0);
                        }
                        if (const SimpleJson* fv = pObj.find("followStiffness"); fv && fv->k == SimpleJson::K::Num) {
                            pt.followStiff = std::clamp(fv->n, 0.0, 1.0);
                        }
                        if (const SimpleJson* mv = pObj.find("defaultMass"); mv && mv->k == SimpleJson::K::Num) {
                            pt.vertexMass = mv->n;
                            if (const auto* data = scene.splineData(scene.resolveSplineSource(id))) pt.syncNamedMasses(data->cage);
                        }
                        if (const SimpleJson* iv = pObj.find("substeps"); iv && iv->k == SimpleJson::K::Num) {
                            pt.iterations = static_cast<u32>(std::clamp(std::lround(iv->n), 1l, 32l));
                        }
                        if (const SimpleJson* gv = pObj.find("gravity"); gv && gv->k == SimpleJson::K::Arr && gv->a.size() == 3u) {
                            pt.gravity = Vec3d{gv->a[0].n, gv->a[1].n, gv->a[2].n} * 0.001;
                        }
                    }
                } else if (k == "curvature") {
                    auto& ct = scene.ensureCurvatureTag(id);
                    ct.retopology = en;
                    if (hasParams) {
                        if (const SimpleJson* av = pObj.find("angle"); av && av->k == SimpleJson::K::Num) {
                            ct.angleDeg = std::clamp(av->n, 1.0, 60.0);
                        }
                        if (const SimpleJson* sv = pObj.find("smooth"); sv && sv->k == SimpleJson::K::Num) {
                            ct.smooth = std::max(0.0, sv->n * 0.001);
                        }
                        if (const SimpleJson* dv = pObj.find("deviation"); dv && dv->k == SimpleJson::K::Num) {
                            ct.deviation = std::max(0.0, dv->n * 0.001);
                        }
                        if (const SimpleJson* mv = pObj.find("mode"); mv && mv->k == SimpleJson::K::Str) {
                            ct.mode = (toLowerCopy(mv->s) == "gaussian") ? CurvatureMode::Gaussian : CurvatureMode::Bend;
                        }
                    }
                    scene.markCadDirty();
                }
            }

            std::vector<TagSnap> afterSnaps;
            afterSnaps.reserve(ids.size());
            for (EntityId id : ids) afterSnaps.push_back(captureTag(id));

            HistoryEntry he{};
            he.label = "Set " + k + " Tag";
            HistoryCustomOp op{};
            op.approxBytes = 512u * ids.size();
            op.undoFn = [restoreTag, bs = std::move(beforeSnaps)]() {
                for (const auto& s : bs) restoreTag(s);
            };
            op.redoFn = [restoreTag, as = std::move(afterSnaps)]() {
                for (const auto& s : as) restoreTag(s);
            };
            he.ops.push_back(std::move(op));
            scene.commitHistory(std::move(he));
            return {true, "Updated " + k + " tag", ids[0]};
        });

    // =========================================================================
    // 6. Morph & Physics (exact Web canonical schemas)
    // =========================================================================
    bus.registerCommand(
        {"morph.edit", "Inspect or edit MorphTag poses, mode, weights, interpolation, or reference",
         {{"id", ArgType::EntityId, true}, {"action", ArgType::String, true}, {"name", ArgType::String, false},
          {"pose", ArgType::String, false}, {"mode", ArgType::String, false}, {"values", ArgType::Any, false},
          {"deltas", ArgType::Any, false}, {"regions", ArgType::Any, false}, {"frame", ArgType::Int, false},
          {"min", ArgType::Double, false}, {"max", ArgType::Double, false}, {"interpolation", ArgType::String, false},
          {"nativeCurves", ArgType::Bool, false}, {"groups", ArgType::Any, false}, {"reference", ArgType::Bool, false}}},
        [&scene, meshes, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const std::string act = toLowerCopy(*CommandBus::getArg<std::string>(args, "action"));
            if (act == "inspect") {
                const auto* mt = scene.morphTag(id);
                if (!mt) return {true, "{\"present\":false,\"poses\":[]}", id};
                std::ostringstream oss;
                oss << "{\"present\":true,\"enabled\":" << (mt->enabled ? "true" : "false")
                    << ",\"domain\":" << jsonEscapeStr(mt->isSplineDomain ? "spline" : "polygon")
                    << ",\"mode\":" << jsonEscapeStr(mt->mode == MorphMode::Solve ? "Solve" : (mt->mode == MorphMode::Edit ? "Edit" : "Modelling"))
                    << ",\"hasReference\":" << ((!mt->restCage.vertices.empty() || !mt->restPositions.empty()) ? "true" : "false")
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
            };
            auto captureMorphSnap = [&]() -> MorphSnap {
                MorphSnap s{};
                s.guid = scene.guids()[scene.toDense(id)];
                if (const auto* cur = scene.morphTag(id)) s.tag = *cur;
                s.meshIdx = scene.meshIndices()[scene.toDense(id)];
                if (meshes && s.meshIdx < meshes->size()) s.mesh = (*meshes)[s.meshIdx];
                if (const auto* sd = scene.splineData(id)) s.spline = *sd;
                return s;
            };
            auto restoreMorphSnap = [&scene, meshes](const MorphSnap& s) {
                const EntityId eid = scene.findByGuid(s.guid);
                if (!eid.isValid() || !scene.isAlive(eid)) return;
                if (s.tag) scene.ensureMorphTag(eid) = *s.tag;
                else scene.removeMorphTag(eid);
                if (s.mesh && meshes && s.meshIdx < meshes->size()) {
                    (*meshes)[s.meshIdx] = *s.mesh;
                    scene.setMeshIndex(eid, s.meshIdx, (*meshes)[s.meshIdx].sphere);
                }
                if (s.spline) scene.setSplineData(eid, *s.spline, false);
                scene.markCadDirty();
            };
            auto commitMorphUndo = [&](const MorphSnap& before, const std::string& label) {
                MorphSnap after = captureMorphSnap();
                HistoryEntry he{};
                he.label = label;
                HistoryCustomOp op{};
                op.approxBytes = 1024u;
                op.undoFn = [restoreMorphSnap, b = before]() { restoreMorphSnap(b); };
                op.redoFn = [restoreMorphSnap, a = std::move(after)]() { restoreMorphSnap(a); };
                he.ops.push_back(std::move(op));
                scene.commitHistory(std::move(he));
            };

            const MorphSnap beforeSnap = captureMorphSnap();

            if (act == "addtag" || act == "create" || (act == "add" && !scene.morphTag(id))) {
                const EntityKind ek = scene.kinds()[scene.toDense(id)];
                const EntityId splineSrc = scene.resolveSplineSource(id);
                if (!splineSrc.isValid() && ek != EntityKind::Mesh && ek != EntityKind::Spline && ek != EntityKind::SplinePatch) {
                    return {false, "Morph tag requires a polygon Mesh, Spline, or SplinePatch"};
                }
                auto& mt = scene.ensureMorphTag(id);
                if (splineSrc.isValid()) {
                    if (const auto* sd = scene.splineData(splineSrc)) mt.captureSplineRest(sd->cage);
                } else {
                    const u32 mi = scene.meshIndices()[scene.toDense(id)];
                    if (meshes && mi < meshes->size()) mt.capturePolygonRest((*meshes)[mi]);
                }
                commitMorphUndo(beforeSnap, "Attach Morph Tag");
                return {true, "Attached MorphTag", id};
            }
            auto* mt = scene.morphTag(id);
            if (!mt) return {false, "Entity has no MorphTag"};
            auto resolvePoseIdx = [&](const std::string* tok) -> u32 {
                if (!tok || tok->empty()) return 0u;
                for (u32 i = 0; i < mt->poses.size(); ++i) {
                    if (mt->poses[i].id == *tok || mt->poses[i].name == *tok) return i;
                }
                char* end = nullptr;
                const long v = std::strtol(tok->c_str(), &end, 10);
                if (end && *end == '\0' && v >= 0 && static_cast<size_t>(v) < mt->poses.size()) return static_cast<u32>(v);
                return kInvalidU32;
            };
            const std::string* poseTok = CommandBus::getArg<std::string>(args, "pose");
            if (act == "capturepose" || act == "addpose" || act == "newpose" || act == "add" || act == "capture") {
                const std::string nm = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : ("Pose " + std::to_string(mt->poses.size() + 1));
                const EntityId splineSrc = scene.resolveSplineSource(id);
                if (mt->isSplineDomain && splineSrc.isValid()) {
                    if (const auto* sd = scene.splineData(splineSrc)) mt->addPoseFromSpline(sd->cage, nm);
                } else {
                    const u32 mi = scene.meshIndices()[scene.toDense(id)];
                    if (meshes && mi < meshes->size()) mt->addPoseFromPolygon((*meshes)[mi], nm);
                    else if (const auto* sd = scene.splineData(id)) mt->addPoseFromSpline(sd->cage, nm);
                }
                commitMorphUndo(beforeSnap, "Add Morph Pose");
                return {true, "Captured pose " + nm, id};
            }
            if (act == "setmode" || act == "mode") {
                const auto* modeArg = CommandBus::getArg<std::string>(args, "mode");
                if (!modeArg || modeArg->empty()) return {false, "mode is required (Solve|Edit|Modelling)"};
                const std::string m = toLowerCopy(*modeArg);
                const MorphMode prevMode = mt->mode;
                if (m == "solve" || m == "edit" || m == "modelling" || m == "modeling") {
                    if (prevMode == MorphMode::Modelling && m != "modelling" && m != "modeling") {
                        // Leaving Modelling mode adapts reference rest geometry cleanly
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
                scene.markCadDirty();
                commitMorphUndo(beforeSnap, "Set Morph Mode");
                return {true, "Updated Morph mode", id};
            }
            const u32 idx = resolvePoseIdx(poseTok);
            if (act == "renamepose" || act == "rename") {
                const auto* nm = CommandBus::getArg<std::string>(args, "name");
                const std::string oldName = (idx < mt->poses.size()) ? mt->poses[idx].name : std::string{};
                if (idx >= mt->poses.size() || !nm || !mt->renamePose(idx, *nm)) return {false, "Rename pose failed"};
                scene.animation().renameMorphPoseTracks(scene.guids()[scene.toDense(id)], mt->uid, oldName, *nm);
                commitMorphUndo(beforeSnap, "Rename Morph Pose");
                return {true, "Renamed pose", id};
            }
            if (act == "remove" && (!poseTok || poseTok->empty())) {
                if (mt->editSession.active) scene.exitMorphEditSession(id);
                scene.removeMorphTag(id);
                scene.markCadDirty();
                commitMorphUndo(beforeSnap, "Remove Morph Tag");
                return {true, "Removed MorphTag", id};
            }
            if (act == "deletepose" || act == "delete" || act == "remove") {
                if (idx >= mt->poses.size()) return {false, "Pose not found"};
                const std::string removedName = mt->poses[idx].name;
                scene.animation().removeMorphPoseTracks(scene.guids()[scene.toDense(id)], mt->uid, removedName, idx);
                mt->removePose(idx);
                scene.markCadDirty();
                commitMorphUndo(beforeSnap, "Delete Morph Pose");
                return {true, "Deleted pose", id};
            }
            if (act == "options") {
                if (idx >= mt->poses.size()) return {false, "Pose not found"};
                if (args.contains("min")) mt->poses[idx].minWeight = readDouble(args, "min", mt->poses[idx].minWeight);
                if (args.contains("max")) mt->poses[idx].maxWeight = readDouble(args, "max", mt->poses[idx].maxWeight);
                if (const auto* nc = CommandBus::getArg<bool>(args, "nativeCurves")) mt->poses[idx].nativeCurves = *nc;
                if (const auto* interpArg = CommandBus::getArg<std::string>(args, "interpolation"); interpArg && !interpArg->empty()) {
                    const std::string s = toLowerCopy(*interpArg);
                    if (s == "arc") mt->poses[idx].interp = MorphInterp::Arc;
                    else if (s == "spline") mt->poses[idx].interp = MorphInterp::Spline;
                    else if (s == "linear") mt->poses[idx].interp = MorphInterp::Linear;
                }
                scene.markCadDirty();
                commitMorphUndo(beforeSnap, "Morph Pose Options");
                return {true, "Updated Morph pose options", id};
            }
            if (act == "setweight" || act == "weights" || act == "values" || act == "set") {
                if (const auto* vals = CommandBus::getArg<std::string>(args, "values"); vals && !vals->empty()) {
                    SimpleJson obj{};
                    if (!parseSimpleJson(*vals, obj) || obj.k != SimpleJson::K::Obj) {
                        return {false, "values must be a JSON object mapping pose names to finite numbers"};
                    }
                    std::vector<std::pair<u32, f64>> updates;
                    updates.reserve(obj.o.size());
                    for (const auto& [pk, pv] : obj.o) {
                        if (pv.k != SimpleJson::K::Num || !std::isfinite(pv.n)) {
                            return {false, "Morph weight for '" + pk + "' must be a finite number"};
                        }
                        u32 foundIdx = kInvalidU32;
                        for (u32 i = 0; i < mt->poses.size(); ++i) {
                            if (mt->poses[i].name == pk || mt->poses[i].id == pk) { foundIdx = i; break; }
                        }
                        if (foundIdx == kInvalidU32) return {false, "Unknown morph pose: " + pk};
                        updates.emplace_back(foundIdx, pv.n);
                    }
                    for (const auto& [pi, w] : updates) mt->setPoseWeight(pi, w);
                    scene.markCadDirty();
                    if (meshes) {
                        std::vector<u32> reb;
                        scene.evaluateCadGenerators(*meshes, reb);
                    }
                    commitMorphUndo(beforeSnap, "Set Morph Weights");
                    return {true, "Updated pose weights", id};
                }
                if (idx >= mt->poses.size()) return {false, "Pose not found"};
                mt->setPoseWeight(idx, readDouble(args, "max", mt->poses[idx].weight));
                scene.markCadDirty();
                if (meshes) {
                    std::vector<u32> reb;
                    scene.evaluateCadGenerators(*meshes, reb);
                }
                commitMorphUndo(beforeSnap, "Set Morph Weight");
                return {true, "Updated pose weight", id};
            }
            if (act == "setinterp" || act == "interpolation") {
                const auto* interpArg = CommandBus::getArg<std::string>(args, "interpolation");
                const std::string s = interpArg ? toLowerCopy(*interpArg) : "linear";
                if (s != "linear" && s != "arc" && s != "spline") return {false, "Unknown Morph interpolation: " + s};
                const MorphInterp mi = (s == "arc") ? MorphInterp::Arc : (s == "spline" ? MorphInterp::Spline : MorphInterp::Linear);
                if (idx >= mt->poses.size() || !mt->setPoseInterp(idx, mi)) return {false, "Pose not found"};
                scene.markCadDirty();
                commitMorphUndo(beforeSnap, "Set Morph Interpolation");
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
            std::vector<u8> glbBytes;
            if (const auto* b64 = CommandBus::getArg<std::string>(args, "base64"); b64 && !b64->empty()) {
                if (!decodeBase64Any(*b64, glbBytes) || glbBytes.empty()) {
                    return {false, "Invalid base64 glTF/GLB payload"};
                }
            } else if (const auto* url = CommandBus::getArg<std::string>(args, "url"); url && !url->empty()) {
                std::ifstream ifs(*url, std::ios::binary);
                if (ifs) glbBytes.assign(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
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
                auto& destMeshes = ensureMeshVec();
                if (!id.isValid() || !scene.isAlive(id)) {
                    // Import the baked skinned mesh + MorphTag + tracks directly into scene in 1 Undo
                    const u32 startUndo = scene.undoDepth();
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
                if (bakedEnt.isValid()) {
                    const MorphTag& srcTag = *tmpScene.morphTag(bakedEnt);
                    const Guid128 targetGuid = scene.guids()[scene.toDense(id)];
                    const std::optional<MorphTag> beforeTag = scene.morphTag(id) ? std::optional<MorphTag>(*scene.morphTag(id)) : std::nullopt;
                    auto& dstTag = scene.ensureMorphTag(id);
                    if (const auto* clr = CommandBus::getArg<bool>(args, "clearExisting"); clr && *clr) dstTag.poses.clear();
                    const EntityId splineSrc = scene.resolveSplineSource(id);
                    if (splineSrc.isValid()) {
                        if (const auto* sd = scene.splineData(splineSrc)) {
                            dstTag.captureSplineRest(sd->cage);
                            // Nearest-vertex transfer of baked skeletal pose displacements onto spline cage controls
                            for (const auto& sp : srcTag.poses) {
                                SplineCageData posedCage = sd->cage;
                                for (size_t vi = 0; vi < posedCage.vertices.size(); ++vi) {
                                    const Vec3d vp = posedCage.vertices[vi].pos;
                                    f64 bestD2 = 1e30; Vec3f bestDelta{};
                                    for (size_t rvi = 0; rvi < srcTag.restPositions.size(); ++rvi) {
                                        const Vec3d rp{srcTag.restPositions[rvi].x, srcTag.restPositions[rvi].y, srcTag.restPositions[rvi].z};
                                        const f64 d2 = dot(vp - rp, vp - rp);
                                        if (d2 < bestD2) {
                                            bestD2 = d2;
                                            bestDelta = {};
                                            for (const auto& [di, dd] : sp.deltas) if (di == rvi) { bestDelta = dd; break; }
                                        }
                                    }
                                    posedCage.vertices[vi].pos = posedCage.vertices[vi].pos + Vec3d{bestDelta.x, bestDelta.y, bestDelta.z};
                                }
                                dstTag.addPoseFromSpline(posedCage, sp.name, MorphInterp::Linear);
                            }
                            dstTag.mode = MorphMode::Solve;
                        }
                    } else {
                        dstTag = srcTag;
                        dstTag.mode = MorphMode::Solve;
                    }
                    const MorphTag afterTag = dstTag;
                    HistoryCustomOp op{};
                    op.approxBytes = 1024u;
                    op.undoFn = [&scene, targetGuid, beforeTag]() {
                        if (EntityId e = scene.findByGuid(targetGuid); e.isValid()) {
                            if (beforeTag) scene.ensureMorphTag(e) = *beforeTag;
                            else scene.removeMorphTag(e);
                            scene.markCadDirty();
                        }
                    };
                    op.redoFn = [&scene, targetGuid, afterTag]() {
                        if (EntityId e = scene.findByGuid(targetGuid); e.isValid()) {
                            scene.ensureMorphTag(e) = afterTag;
                            scene.markCadDirty();
                        }
                    };
                    scene.commitHistory(HistoryEntry{"Import Skeleton Morph", {std::move(op)}});
                    scene.markCadDirty();
                    return {true, "{\"poseCount\":" + std::to_string(dstTag.poses.size()) +
                                  ",\"poses\":" + std::to_string(dstTag.poses.size()) +
                                  ",\"domain\":" + jsonEscapeStr(dstTag.isSplineDomain ? "spline" : "polygon") + "}", id};
                }
            }
            if (inspectOnly) {
                const size_t poses = (id.isValid() && scene.isAlive(id) && scene.morphTag(id)) ? scene.morphTag(id)->poses.size() : 0u;
                return {true, "{\"inspectOnly\":true,\"animations\":0,\"skins\":0,\"poses\":" + std::to_string(poses) + "}", id};
            }
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            auto& mt = scene.ensureMorphTag(id);
            if (const auto* clr = CommandBus::getArg<bool>(args, "clearExisting"); clr && *clr) mt.poses.clear();
            const EntityId splineSrc = scene.resolveSplineSource(id);
            if (splineSrc.isValid()) {
                if (const auto* sd = scene.splineData(splineSrc)) mt.captureSplineRest(sd->cage);
            } else {
                const u32 mi = scene.meshIndices()[scene.toDense(id)];
                if (meshes && mi < meshes->size()) mt.capturePolygonRest((*meshes)[mi]);
            }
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
            if (const auto* mStr = CommandBus::getArg<std::string>(args, "masses"); mStr && !mStr->empty()) {
                SimpleJson obj{};
                if (!parseSimpleJson(*mStr, obj) || obj.k != SimpleJson::K::Obj) {
                    return {false, "masses must be a JSON object mapping vertex IDs to non-negative numbers"};
                }
                parsedMasses.reserve(obj.o.size());
                for (const auto& [mk, mv] : obj.o) {
                    if (mv.k != SimpleJson::K::Num || !std::isfinite(mv.n) || mv.n < 0.0) {
                        return {false, "Per-vertex mass for '" + mk + "' must be finite and non-negative"};
                    }
                    parsedMasses.emplace_back(mk, mv.n);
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
            HistoryCustomOp op{};
            op.approxBytes = 512u;
            op.undoFn = [&scene, targetGuid, beforeTag]() {
                if (EntityId eid = scene.findByGuid(targetGuid); eid.isValid()) {
                    if (beforeTag) scene.ensurePhysicsTag(eid) = *beforeTag;
                    else scene.removePhysicsTag(eid);
                }
            };
            op.redoFn = [&scene, targetGuid, afterTag]() {
                if (EntityId eid = scene.findByGuid(targetGuid); eid.isValid()) {
                    scene.ensurePhysicsTag(eid) = afterTag;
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
