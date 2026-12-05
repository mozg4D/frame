#include "io/file_instance.hpp"

#include "core/utf8_path.hpp"
#include "geometry/mesh_edit.hpp"
#include "io/extra_io.hpp"
#include "io/gltf_io.hpp"
#include "io/hash_codec.hpp"
#include "io/mesh_io.hpp"
#include "io/step_io.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#ifndef __EMSCRIPTEN__
#include <thread>
#endif
#include <unordered_set>

namespace frame::io {

namespace {

std::string lowerExt(const std::filesystem::path& p) {
    std::string e = pathToUtf8(p.extension());
    for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e;
}

bool loadExternalFileAsCombinedMesh(const std::filesystem::path& path,
                                    SceneStore& dstScene,
                                    JobSystem& jobs,
                                    CanonicalMesh& outMesh,
                                    std::unordered_set<std::string>& visitedChain,
                                    std::string* outError) {
    std::error_code ec;
    const std::filesystem::path canon = std::filesystem::weakly_canonical(path, ec);
    const std::string key = ec ? pathToUtf8(path) : pathToUtf8(canon);
    if (!visitedChain.insert(key).second) {
        if (outError) *outError = "File Instance include cycle detected: " + pathToUtf8(path.filename());
        return false;
    }

    SceneStore tmpScene;
    std::vector<CanonicalMesh> tmpMeshes;
    MeshImportResult res{};
    bool ok = false;
    const std::string ext = lowerExt(path);

    if (ext == ".hash") {
        hash::HashDocument doc;
        hash::HashImportResult hr{};
        ok = hash::loadHashFile(path, doc, outError) &&
             hash::importHashToScene(doc, tmpScene, tmpMeshes, jobs, hr, 0.001, nullptr);
    } else if (ext == ".glb") {
        ok = loadGlbFile(path, tmpScene, tmpMeshes, jobs, res, false, outError);
    } else if (ext == ".stl") {
        ok = loadStlFile(path, tmpScene, tmpMeshes, jobs, res, false, 0.001, outError);
    } else if (ext == ".obj") {
        ok = loadObjFile(path, tmpScene, tmpMeshes, jobs, res, false, 0.001, outError);
    } else if (ext == ".step" || ext == ".stp") {
        ok = importStepFile(path, tmpScene, tmpMeshes, jobs, res, false, outError);
    } else {
        ok = loadExtraFormatFile(path, tmpScene, tmpMeshes, jobs, res, false, 0.001, outError);
    }
    if (!ok) {
        visitedChain.erase(key);
        return false;
    }

    // Recursively resolve nested FileInstances inside external .hash scenes (with cycle detection!)
    for (u32 ti = 0; ti < tmpScene.count(); ++ti) {
        if (tmpScene.kinds()[ti] != EntityKind::Instance) continue;
        const EntityId tid = tmpScene.entityIds()[ti];
        const auto* tip = tmpScene.instanceParams(tid);
        if (!tip || tip->externalFile.empty() || tip->sourceGuid.isValid()) continue;
        std::filesystem::path childP(tip->externalFile);
        if (childP.is_relative()) childP = path.parent_path() / childP;
        CanonicalMesh nestedMesh{};
        if (!loadExternalFileAsCombinedMesh(childP, tmpScene, jobs, nestedMesh, visitedChain, outError)) {
            visitedChain.erase(key);
            return false;
        }
        const u32 nIdx = static_cast<u32>(tmpMeshes.size());
        const BoundingSphere4f sp = nestedMesh.sphere;
        tmpMeshes.push_back(std::move(nestedMesh));
        tmpScene.setMeshIndex(tid, nIdx, sp);
    }

    std::vector<u32> rebuilt;
    tmpScene.evaluateHierarchy(jobs);
    if (tmpScene.hasCadGenerators()) {
        tmpScene.evaluateCadGenerators(tmpMeshes, rebuilt);
        tmpScene.evaluateHierarchy(jobs);
    }

    // Preserve external textures in dstScene (deduplicated by GUID/path!)
    std::vector<u32> texRemap(tmpScene.textureAssets().size(), kInvalidU32);
    for (size_t ti = 0; ti < tmpScene.textureAssets().size(); ++ti) {
        TextureAssetRecord copyT = tmpScene.textureAssets()[ti];
        if (!copyT.path.empty()) {
            std::filesystem::path tp(copyT.path);
            if (tp.is_relative()) copyT.path = pathToUtf8(path.parent_path() / tp);
        }
        if (!copyT.uid.isValid()) copyT.uid = dstScene.allocateFreshGuid();
        texRemap[ti] = dstScene.addTextureAsset(std::move(copyT));
    }

    // Import runtime-scoped external materials (isRuntimeExternal = true so they never pollute saved HASH!)
    std::vector<u32> matRemap(tmpScene.materials().size(), kInvalidU32);
    for (size_t mi = 0; mi < tmpScene.materials().size(); ++mi) {
        const MaterialRecord& srcM = tmpScene.materials()[mi];
        u32 found = kInvalidU32;
        for (size_t di = 0; di < dstScene.materials().size(); ++di) {
            const MaterialRecord& dm = dstScene.materials()[di];
            if (dm.name == srcM.name && dm.isRuntimeExternal &&
                std::abs(dm.h - srcM.h) < 1e-2 && std::abs(dm.s - srcM.s) < 1e-2 &&
                std::abs(dm.l - srcM.l) < 1e-2 && std::abs(dm.rough - srcM.rough) < 1e-2 &&
                std::abs(dm.metal - srcM.metal) < 1e-2) {
                found = static_cast<u32>(di);
                break;
            }
        }
        if (found != kInvalidU32) {
            matRemap[mi] = found;
        } else {
            MaterialRecord copyM = srcM;
            copyM.uid               = dstScene.allocateFreshGuid();
            copyM.isRuntimeExternal = true;
            for (u32 s = 0; s < kMapSlotCount; ++s) {
                if (srcM.mapAssets[s] != kInvalidU32 && srcM.mapAssets[s] < texRemap.size()) {
                    copyM.mapAssets[s] = texRemap[srcM.mapAssets[s]];
                    copyM.mapGuids[s]  = dstScene.textureAssets()[copyM.mapAssets[s]].uid;
                } else {
                    copyM.mapAssets[s] = kInvalidU32;
                    copyM.mapGuids[s]  = Guid128{};
                }
            }
            matRemap[mi] = dstScene.addMaterial(std::move(copyM));
        }
    }
    for (auto& tm : tmpMeshes) {
        for (u32& p : tm.materialPalette) {
            if (p < matRemap.size() && matRemap[p] != kInvalidU32) p = matRemap[p];
        }
    }

    std::vector<EvaluatedOccurrence> occs;
    tmpScene.collectEvaluatedOccurrences(occs, false);
    std::vector<mesh_edit::ConnectSource> srcs;
    srcs.reserve(occs.size());
    for (const auto& o : occs) {
        if (o.meshIndex < tmpMeshes.size() && !tmpMeshes[o.meshIndex].indices.empty()) {
            u32 dstMat = kInvalidU32;
            if (o.ownerId.isValid() && tmpScene.isAlive(o.ownerId)) {
                const u32 sm = tmpScene.materialIds()[tmpScene.toDense(o.ownerId)];
                if (sm < matRemap.size()) dstMat = matRemap[sm];
            }
            srcs.push_back({&tmpMeshes[o.meshIndex], o.world, dstMat});
        }
    }
    if (srcs.empty()) {
        for (const auto& m : tmpMeshes) {
            if (!m.indices.empty()) srcs.push_back({&m, Mat4d::identity(), kInvalidU32});
        }
    }
    visitedChain.erase(key);
    if (srcs.empty()) {
        if (outError) *outError = "External file contained no mesh geometry: " + pathToUtf8(path.filename());
        return false;
    }
    if (!mesh_edit::connectMeshes(srcs, outMesh)) return false;
    outMesh.name = pathToUtf8(path.stem());
    return !outMesh.indices.empty();
}

bool localizeExternalFileRecursive(const std::filesystem::path& path,
                                   SceneStore& dstScene,
                                   std::vector<CanonicalMesh>& dstMeshes,
                                   JobSystem& jobs,
                                   EntityId dstParent,
                                   std::unordered_set<std::string>& visitedChain,
                                   std::vector<EntityId>& outCreated,
                                   HistoryEntry& hist,
                                   bool recordUndo,
                                   std::string* outError) {
    std::error_code ec;
    const std::filesystem::path canon = std::filesystem::weakly_canonical(path, ec);
    const std::string key = ec ? pathToUtf8(path) : pathToUtf8(canon);
    if (!visitedChain.insert(key).second) {
        if (outError) *outError = "File Instance include cycle detected: " + pathToUtf8(path.filename());
        return false;
    }

    SceneStore tmpScene;
    std::vector<CanonicalMesh> tmpMeshes;
    MeshImportResult res{};
    bool ok = false;
    const std::string ext = lowerExt(path);

    if (ext == ".hash") {
        hash::HashDocument doc;
        hash::HashImportResult hr{};
        ok = hash::loadHashFile(path, doc, outError) &&
             hash::importHashToScene(doc, tmpScene, tmpMeshes, jobs, hr, 0.001, nullptr);
    } else if (ext == ".glb" || ext == ".gltf") {
        ok = loadGlbFile(path, tmpScene, tmpMeshes, jobs, res, false, outError);
    } else if (ext == ".stl") {
        ok = loadStlFile(path, tmpScene, tmpMeshes, jobs, res, false, 0.001, outError);
    } else if (ext == ".obj") {
        ok = loadObjFile(path, tmpScene, tmpMeshes, jobs, res, false, 0.001, outError);
    } else if (ext == ".step" || ext == ".stp") {
        ok = importStepFile(path, tmpScene, tmpMeshes, jobs, res, false, outError);
    } else {
        ok = loadExtraFormatFile(path, tmpScene, tmpMeshes, jobs, res, false, 0.001, outError);
    }
    if (!ok) {
        visitedChain.erase(key);
        return false;
    }

    // 1. Localize texture assets (resolving relative paths against this external file's directory)
    std::vector<u32> texRemap(tmpScene.textureAssets().size(), kInvalidU32);
    for (size_t ti = 0; ti < tmpScene.textureAssets().size(); ++ti) {
        TextureAssetRecord copyT = tmpScene.textureAssets()[ti];
        if (!copyT.path.empty()) {
            std::filesystem::path tp = pathFromUtf8(copyT.path);
            if (tp.is_relative()) copyT.path = pathToUtf8(path.parent_path() / tp);
        }
        if (!copyT.uid.isValid()) copyT.uid = dstScene.allocateFreshGuid();
        texRemap[ti] = dstScene.addTextureAsset(std::move(copyT));
    }

    // 2. Localize materials as real scene-authored materials (isRuntimeExternal = false!)
    std::vector<u32> matRemap(tmpScene.materials().size(), kInvalidU32);
    for (size_t mi = 0; mi < tmpScene.materials().size(); ++mi) {
        const MaterialRecord& srcM = tmpScene.materials()[mi];
        u32 found = kInvalidU32;
        for (size_t di = 0; di < dstScene.materials().size(); ++di) {
            const MaterialRecord& dm = dstScene.materials()[di];
            if (!dm.isRuntimeExternal && dm.name == srcM.name &&
                std::abs(dm.h - srcM.h) < 1e-2 && std::abs(dm.s - srcM.s) < 1e-2 &&
                std::abs(dm.l - srcM.l) < 1e-2 && std::abs(dm.rough - srcM.rough) < 1e-2 &&
                std::abs(dm.metal - srcM.metal) < 1e-2) {
                found = static_cast<u32>(di);
                break;
            }
        }
        if (found != kInvalidU32) {
            matRemap[mi] = found;
        } else {
            MaterialRecord copyM = srcM;
            copyM.uid               = dstScene.allocateFreshGuid();
            copyM.isRuntimeExternal = false;
            for (u32 s = 0; s < kMapSlotCount; ++s) {
                if (srcM.mapAssets[s] != kInvalidU32 && srcM.mapAssets[s] < texRemap.size()) {
                    copyM.mapAssets[s] = texRemap[srcM.mapAssets[s]];
                    copyM.mapGuids[s]  = dstScene.textureAssets()[copyM.mapAssets[s]].uid;
                } else {
                    copyM.mapAssets[s] = kInvalidU32;
                    copyM.mapGuids[s]  = Guid128{};
                }
            }
            matRemap[mi] = dstScene.addMaterial(std::move(copyM));
        }
    }

    // 3. Copy canonical meshes into dstMeshes (remapping per-face materialPalette indices)
    std::vector<u32> meshRemap(tmpMeshes.size(), kInvalidU32);
    for (size_t mi = 0; mi < tmpMeshes.size(); ++mi) {
        CanonicalMesh cm = std::move(tmpMeshes[mi]);
        for (u32& p : cm.materialPalette) {
            if (p < matRemap.size() && matRemap[p] != kInvalidU32) p = matRemap[p];
        }
        meshRemap[mi] = static_cast<u32>(dstMeshes.size());
        dstMeshes.push_back(std::move(cm));
    }

    // 4. Topological order (parents before children) & fresh GUID map so internal Instance/Target refs stay valid
    const u32 tn = tmpScene.count();
    std::vector<u32> order;
    order.reserve(tn);
    std::vector<u8> vis(tn, 0u);
    auto dfs = [&](auto&& self, u32 slot) -> void {
        if (slot >= tn || vis[slot]) return;
        vis[slot] = 1u;
        const u32 pSlot = tmpScene.parentSlots()[slot];
        if (pSlot != kInvalidU32 && pSlot < tn) self(self, pSlot);
        order.push_back(slot);
    };
    for (u32 i = 0; i < tn; ++i) dfs(dfs, i);

    std::unordered_map<Guid128, Guid128, Guid128Hash> guidMap;
    guidMap.reserve(tn);
    for (u32 i = 0; i < tn; ++i) {
        guidMap[tmpScene.guids()[i]] = dstScene.allocateFreshGuid();
    }
    auto remapGuid = [&](Guid128 g) -> Guid128 {
        if (!g.isValid()) return g;
        auto it = guidMap.find(g);
        return (it != guidMap.end()) ? it->second : g;
    };

    // 5. Recreate every entity locally in dstScene, recursively localizing nested FileInstances!
    std::vector<EntityId> createdBySlot(tn, EntityId::invalid());
    for (u32 slot : order) {
        const EntityId tid = tmpScene.entityIds()[slot];
        const EntitySnapshot snap = tmpScene.snapshotEntity(tid);
        const u32 pSlot = tmpScene.parentSlots()[slot];
        const EntityId resolvedParent = (pSlot != kInvalidU32 && pSlot < tn && createdBySlot[pSlot].isValid())
                                            ? createdBySlot[pSlot]
                                            : dstParent;

        const bool isNestedExtFile = (snap.kind == EntityKind::Instance &&
                                      !snap.instanceParams.externalFile.empty() &&
                                      !snap.instanceParams.sourceGuid.isValid());

        EntityCreateDesc d{};
        d.name              = snap.name;
        d.guid              = remapGuid(snap.guid);
        d.kind              = isNestedExtFile ? EntityKind::Group : snap.kind;
        d.parent            = resolvedParent;
        d.local             = snap.local;
        d.pivot             = snap.pivot;
        d.localSphere       = isNestedExtFile ? BoundingSphere4f{} : snap.localSphere;
        d.colorRgba8        = snap.colorRgba8;
        d.roughness8        = snap.roughness8;
        d.metallic8         = snap.metallic8;
        d.matType           = snap.matType;
        d.flags             = snap.flags;
        d.lightParams       = snap.lightParams;
        d.cameraParams      = snap.cameraParams;
        d.instanceParams    = snap.instanceParams;
        d.symmetryParams    = snap.symmetryParams;
        d.clonerParams      = snap.clonerParams;
        d.targetParams      = snap.targetParams;
        d.extrudeParams     = snap.extrudeParams;
        d.latheParams       = snap.latheParams;
        d.sweepParams       = snap.sweepParams;
        d.booleanParams     = snap.booleanParams;
        d.uniteParams       = snap.uniteParams;
        d.splinePatchParams = snap.splinePatchParams;
        d.paramSolidDesc    = snap.paramSolidDesc;
        d.paramSplineDesc   = snap.paramSplineDesc;
        d.plantParams       = snap.plantParams;
        d.stockAssetParams  = snap.stockAssetParams;
        d.splineData        = snap.splineData;

        if (isNestedExtFile) {
            d.instanceParams = InstanceParams{};
            d.meshIndex      = kInvalidU32;
        } else {
            d.meshIndex = (snap.meshIndex != kInvalidU32 && snap.meshIndex < meshRemap.size())
                              ? meshRemap[snap.meshIndex]
                              : kInvalidU32;
            d.instanceParams.sourceGuid = remapGuid(d.instanceParams.sourceGuid);
            d.clonerParams.targetGuid   = remapGuid(d.clonerParams.targetGuid);
            d.targetParams.targetGuid   = remapGuid(d.targetParams.targetGuid);
        }
        if (snap.materialId != kInvalidU32 && snap.materialId < matRemap.size()) {
            d.materialId = matRemap[snap.materialId];
        } else {
            d.materialId = kInvalidU32;
        }

        const EntityId newEid = dstScene.createEntity(d);
        createdBySlot[slot] = newEid;
        outCreated.push_back(newEid);

        // Copy tags (morph, physics, curvature, materialTags) & authorData
        if (const MorphTag* mt = tmpScene.morphTag(tid)) {
            dstScene.ensureMorphTag(newEid) = *mt;
        }
        if (const SplinePhysicsTag* ptOrig = tmpScene.physicsTag(tid)) {
            SplinePhysicsTag pt = *ptOrig;
            for (Guid128& cg : pt.colliderEntityGuids) cg = remapGuid(cg);
            dstScene.ensurePhysicsTag(newEid) = std::move(pt);
        }
        if (const auto* ctags = tmpScene.curvatureTags(tid)) {
            for (const auto& ct : *ctags) dstScene.addCurvatureTag(newEid, ct);
        }
        if (const auto* mtagsOrig = tmpScene.materialTags(tid); mtagsOrig && !mtagsOrig->empty()) {
            std::vector<MaterialFaceTag> mtags = *mtagsOrig;
            for (auto& mt : mtags) {
                if (mt.materialId < matRemap.size() && matRemap[mt.materialId] != kInvalidU32) {
                    mt.materialId = matRemap[mt.materialId];
                }
            }
            dstScene.setMaterialTags(newEid, std::move(mtags));
        }
        if (const AuthorEnvelope* env = tmpScene.authorData().find(snap.guid)) {
            for (const auto& [rid, recOrig] : env->records) {
                (void)rid;
                AuthorRecord rec = recOrig;
                for (std::string& rf : rec.refsJson) {
                    for (const auto& [oldG, newG] : guidMap) {
                        const std::string oh = oldG.toHex();
                        const std::string nh = newG.toHex();
                        size_t pos = 0;
                        while ((pos = rf.find(oh, pos)) != std::string::npos) {
                            rf.replace(pos, oh.size(), nh);
                            pos += nh.size();
                        }
                    }
                }
                dstScene.authorData().replace(d.guid, std::move(rec));
            }
        }
        if (recordUndo) {
            hist.ops.push_back(HistoryEntityCreateOp{dstScene.snapshotEntity(newEid)});
        }

        if (isNestedExtFile) {
            std::filesystem::path childP = pathFromUtf8(snap.instanceParams.externalFile);
            if (childP.is_relative()) childP = path.parent_path() / childP;
            if (!localizeExternalFileRecursive(childP, dstScene, dstMeshes, jobs, newEid,
                                               visitedChain, outCreated, hist, recordUndo, outError)) {
                visitedChain.erase(key);
                return false;
            }
        }
    }

    visitedChain.erase(key);
    return true;
}

} // namespace

bool FileInstanceManager::localizeFileInstance(SceneStore& scene,
                                               std::vector<CanonicalMesh>& meshes,
                                               JobSystem& jobs,
                                               const std::filesystem::path& sceneBaseDir,
                                               EntityId instanceId,
                                               bool recordUndo,
                                               std::vector<EntityId>& outCreated,
                                               std::string* outError) {
    outCreated.clear();
    if (!instanceId.isValid() || !scene.isAlive(instanceId)) {
        if (outError) *outError = "Instance entity is not alive";
        return false;
    }
    const u32 slot = scene.toDense(instanceId);
    if (scene.kinds()[slot] != EntityKind::Instance) {
        if (outError) *outError = "Entity is not an Instance";
        return false;
    }
    const InstanceParams* ip = scene.instanceParams(instanceId);
    if (!ip || ip->externalFile.empty() || ip->sourceGuid.isValid()) {
        if (outError) *outError = "Instance is not an external File Instance";
        return false;
    }

    std::filesystem::path p = pathFromUtf8(ip->externalFile);
    if (p.is_relative() && !sceneBaseDir.empty()) p = sceneBaseDir / p;
    std::error_code ec;
    const std::filesystem::path canon = std::filesystem::weakly_canonical(p, ec);
    const std::filesystem::path resolved = ec ? p : canon;
    if (!std::filesystem::exists(resolved, ec)) {
        if (outError) *outError = "Missing external file: " + ip->externalFile;
        return false;
    }

    const EntitySnapshot origSnap = scene.snapshotEntity(instanceId);
    const EntityId origParent     = scene.parentOf(instanceId);

    HistoryEntry hist{};
    hist.label = "Make Editable (File Instance)";

    // Create a local Group carrying the FileInstance's exact name, parent, local frame & pivot
    EntityCreateDesc gd{};
    gd.name        = origSnap.name;
    gd.kind        = EntityKind::Group;
    gd.parent      = origParent;
    gd.local       = origSnap.local;
    gd.pivot       = origSnap.pivot;
    gd.colorRgba8  = origSnap.colorRgba8;
    gd.flags       = origSnap.flags;
    const EntityId localGroup = scene.createEntity(gd);
    const Guid128 localGroupGuid = scene.guids()[scene.toDense(localGroup)];
    outCreated.push_back(localGroup);
    if (recordUndo) {
        hist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(localGroup)});
    }

    std::unordered_set<std::string> visitedChain;
    if (!sceneBaseDir.empty() && !rootScenePath_.empty()) {
        std::error_code rec;
        const auto rc = std::filesystem::weakly_canonical(rootScenePath_, rec);
        visitedChain.insert(rec ? pathToUtf8(rootScenePath_) : pathToUtf8(rc));
    }

    if (!localizeExternalFileRecursive(resolved, scene, meshes, jobs, localGroup,
                                       visitedChain, outCreated, hist, recordUndo, outError)) {
        // Roll back created entities on failure
        for (auto it = outCreated.rbegin(); it != outCreated.rend(); ++it) {
            if (scene.isAlive(*it)) scene.destroyEntity(*it);
        }
        outCreated.clear();
        return false;
    }

    // Reparent any existing children of the original Instance onto the new Group, then remove original Instance
    for (EntityId ch : scene.childrenOf(instanceId)) {
        if (recordUndo) {
            const u32 cs = scene.toDense(ch);
            hist.ops.push_back(HistoryReparentOp{scene.guids()[cs], origSnap.guid, localGroupGuid,
                                                 scene.localTransforms()[cs], scene.localTransforms()[cs]});
        }
        scene.reparentEntity(ch, localGroup, false);
    }
    if (recordUndo) {
        hist.ops.push_back(HistoryEntityDeleteOp{origSnap});
    }
    scene.destroyEntity(instanceId);
    scene.selectSingle(localGroup);
    if (recordUndo && !hist.ops.empty()) {
        scene.commitHistory(std::move(hist));
    }

    scene.evaluateHierarchy(jobs);
    if (scene.hasCadGenerators()) {
        std::vector<u32> reb;
        scene.evaluateCadGenerators(meshes, reb);
        scene.evaluateHierarchy(jobs);
    }
    return true;
}

namespace {

std::string computeFileContentSig(const std::filesystem::path& p) {
    std::error_code ec;
    if (p.empty() || !std::filesystem::exists(p, ec)) return "";
    const auto sz = std::filesystem::file_size(p, ec);
    if (ec) return "";
    if (sz <= 32u * 1024u * 1024u) {
        std::ifstream f(p, std::ios::binary);
        if (f) {
            u64 h = 14695981039346656037ull;
            char buf[8192];
            while (f.read(buf, sizeof(buf)) || f.gcount() > 0) {
                const std::streamsize n = f.gcount();
                for (std::streamsize i = 0; i < n; ++i) {
                    h ^= static_cast<u8>(buf[i]);
                    h *= 1099511628211ull;
                }
            }
            static constexpr char kHex[] = "0123456789abcdef";
            std::string hex(16, '0');
            for (int i = 15; i >= 0; --i) { hex[static_cast<size_t>(i)] = kHex[h & 0xFu]; h >>= 4; }
            return std::to_string(sz) + ":" + hex;
        }
    }
    const auto wt = std::filesystem::last_write_time(p, ec);
    if (ec) return std::to_string(sz);
    return std::to_string(sz) + ":" + std::to_string(static_cast<long long>(wt.time_since_epoch().count()));
}

} // namespace

bool FileInstanceManager::syncExternalInstances(SceneStore& scene,
                                                std::vector<CanonicalMesh>& meshes,
                                                JobSystem& jobs,
                                                const std::filesystem::path& sceneBaseDir,
                                                bool forceReload,
                                                std::vector<u32>& outChangedMeshes,
                                                std::string* outStatus,
                                                std::vector<SyncedPartInfo>* outChangedParts) {
    outChangedMeshes.clear();
    if (outChangedParts) outChangedParts->clear();
    bool anyChanged = false;
    std::vector<std::string> reloadedNames;

    const u32 n = scene.count();
    for (u32 i = 0; i < n; ++i) {
        if (scene.kinds()[i] != EntityKind::Instance) continue;
        const EntityId id = scene.entityIds()[i];
        const auto* ip = scene.instanceParams(id);
        if (!ip || ip->externalFile.empty() || ip->sourceGuid.isValid()) continue;

        std::filesystem::path p = pathFromUtf8(ip->externalFile);
        if (p.is_relative() && !sceneBaseDir.empty()) p = sceneBaseDir / p;
        std::error_code ec;
        std::filesystem::path canon = std::filesystem::weakly_canonical(p, ec);
        if (ec) canon = p;
        const std::string key = pathToUtf8(canon);

        const bool exists = std::filesystem::exists(canon, ec);
        if (!exists) {
            scene.setEntityError(id, "Missing external file: " + ip->externalFile);
            continue;
        }
        const auto writeTime = std::filesystem::last_write_time(canon, ec);
        const bool haveTime  = !ec;
        const std::string curSig = computeFileContentSig(canon);

        auto& entry = cache_[key];
        const bool uncached = (entry.meshIndex == kInvalidU32 || entry.meshIndex >= meshes.size());
        const bool sigChanged = !uncached && !curSig.empty() && curSig != entry.contentSignature;
        const bool timeChanged = haveTime && (!entry.hasWriteTime || writeTime != entry.lastWriteTime);
        const bool needsLoad = uncached || sigChanged || (forceReload && sigChanged) || (timeChanged && curSig != entry.contentSignature);

        if (needsLoad) {
            CanonicalMesh loaded{};
            std::unordered_set<std::string> visitedChain;
            if (!sceneBaseDir.empty() && !rootScenePath_.empty()) {
                std::error_code rec;
                const auto rc = std::filesystem::weakly_canonical(rootScenePath_, rec);
                visitedChain.insert(rec ? pathToUtf8(rootScenePath_) : pathToUtf8(rc));
            }
            std::string err;
            if (loadExternalFileAsCombinedMesh(canon, scene, jobs, loaded, visitedChain, &err)) {
                if (entry.meshIndex == kInvalidU32 || entry.meshIndex >= meshes.size()) {
                    entry.meshIndex = static_cast<u32>(meshes.size());
                    meshes.push_back(std::move(loaded));
                } else {
                    meshes[entry.meshIndex] = std::move(loaded);
                }
                entry.resolvedPath     = canon;
                entry.lastWriteTime    = writeTime;
                entry.hasWriteTime     = haveTime;
                entry.contentSignature = curSig;
                entry.revision         = (entry.revision == 0u) ? 1u : (entry.revision + 1u);
                entry.localSphere      = meshes[entry.meshIndex].sphere;
                outChangedMeshes.push_back(entry.meshIndex);
                scene.clearEntityError(id);
                anyChanged = true;
                const std::string fname = pathToUtf8(canon.filename());
                reloadedNames.push_back(fname);
                if (outChangedParts) {
                    SyncedPartInfo info{};
                    info.guid     = scene.guids()[i];
                    info.name     = scene.names()[i];
                    info.file     = ip->externalFile;
                    info.version  = curSig;
                    info.revision = entry.revision;
                    outChangedParts->push_back(std::move(info));
                }
            } else {
                scene.setEntityError(id, err.empty() ? ("Failed to load: " + pathToUtf8(canon.filename())) : err);
                if (outStatus && !err.empty()) *outStatus = err;
            }
        } else {
            // Keep timestamp synchronized when mtime bumped without content changes
            entry.lastWriteTime = writeTime;
            entry.hasWriteTime  = haveTime;
            scene.clearEntityError(id);
        }

        if (entry.meshIndex != kInvalidU32 && entry.meshIndex < meshes.size()) {
            const u32 slot = scene.toDense(id);
            if (scene.meshIndices()[slot] != entry.meshIndex ||
                std::abs(scene.localSpheres()[slot].r - entry.localSphere.r) > 1e-5f) {
                scene.setMeshIndex(id, entry.meshIndex, entry.localSphere);
                anyChanged = true;
            }
        }
    }

    if (outStatus) {
        if (!reloadedNames.empty()) {
            std::string joined;
            for (size_t k = 0; k < reloadedNames.size(); ++k) {
                if (k > 0) joined += ", ";
                joined += reloadedNames[k];
            }
            *outStatus = "Reloaded File Instance: " + joined;
        } else if (!anyChanged) {
            *outStatus = "No external file changes";
        }
    }

    return anyChanged;
}

namespace {

std::string jsonEsc(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2u);
    out.push_back('"');
    for (char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:   out.push_back(c); break;
        }
    }
    out.push_back('"');
    return out;
}

std::string computeFileStamp(const std::filesystem::path& p) {
    return computeFileContentSig(p);
}

u64 computeLocalAuthoringRev(const SceneStore& scene) {
    return scene.structureRevision() +
           scene.transformRevision() +
           scene.materialRevision() +
           scene.visibilityRevision() +
           scene.lightRevision() +
           scene.cadGeneratorRevision() +
           scene.documentation().revision() +
           scene.fields().revision() +
           scene.programs().revision() +
           scene.documentGeneration() * 1315423911ull;
}

} // namespace

bool FileInstanceManager::isLocalDirty(const SceneStore& scene) const {
    return !rootWatchPath_.empty() && hasRootSavedRev_ &&
           (computeLocalAuthoringRev(scene) != rootSavedLocalRev_);
}

void FileInstanceManager::refreshLocalSavedRev(const SceneStore& scene) {
    if (!rootWatchPath_.empty()) {
        rootSavedLocalRev_ = computeLocalAuthoringRev(scene);
        hasRootSavedRev_   = true;
    }
}

void FileInstanceManager::clearModifiedPartsAfterSync(const SceneStore& scene, const std::filesystem::path& rootPath) {
    const std::filesystem::path baseDir = rootPath.empty() ? std::filesystem::path{} : rootPath.parent_path();
    for (u32 i = 0; i < scene.count(); ++i) {
        if (scene.kinds()[i] != EntityKind::Instance) continue;
        const EntityId eid = scene.entityIds()[i];
        const auto* ip = scene.instanceParams(eid);
        if (!ip || ip->externalFile.empty() || ip->sourceGuid.isValid()) continue;
        std::filesystem::path p = pathFromUtf8(ip->externalFile);
        if (p.is_relative() && !baseDir.empty()) p = baseDir / p;
        std::error_code ec;
        const std::filesystem::path canon = std::filesystem::weakly_canonical(p, ec);
        const std::filesystem::path res = ec ? p : canon;
        const std::string key = pathToUtf8(res);
        if (auto it = watchedParts_.find(key); it != watchedParts_.end()) {
            it->second.signature = computeFileStamp(res);
            it->second.modified  = false;
        }
    }
}

void FileInstanceManager::noteRootDocumentEvent(const std::filesystem::path& rootPath,
                                                const std::string& kind,
                                                const SceneStore& scene) {
    rootScenePath_ = rootPath;
    const std::string prev = rootDiskSignature_;
    rootWatchPath_         = pathToUtf8(rootPath);
    rootBaseSignature_     = computeFileStamp(rootPath);
    rootDiskSignature_     = rootBaseSignature_;
    rootExternalDirty_     = false;
    hasRootSavedRev_       = !rootWatchPath_.empty();
    rootSavedLocalRev_     = hasRootSavedRev_ ? computeLocalAuthoringRev(scene) : 0u;

    const std::filesystem::path baseDir = rootPath.empty() ? std::filesystem::path{} : rootPath.parent_path();
    watchedParts_.clear();
    for (u32 i = 0; i < scene.count(); ++i) {
        if (scene.kinds()[i] != EntityKind::Instance) continue;
        const EntityId eid = scene.entityIds()[i];
        const auto* ip = scene.instanceParams(eid);
        if (!ip || ip->externalFile.empty() || ip->sourceGuid.isValid()) continue;
        std::filesystem::path p = pathFromUtf8(ip->externalFile);
        if (p.is_relative() && !baseDir.empty()) p = baseDir / p;
        std::error_code ec;
        const std::filesystem::path canon = std::filesystem::weakly_canonical(p, ec);
        const std::filesystem::path res = ec ? p : canon;
        const std::string key = pathToUtf8(res);
        WatchedFileRecord rec{};
        rec.resolvedPath = res;
        rec.displayPath  = ip->externalFile;
        rec.signature    = computeFileStamp(res);
        rec.revision     = 1u;
        rec.modified     = false;
        rec.entityId     = eid;
        rec.guid         = scene.guids()[i];
        watchedParts_[key] = std::move(rec);
    }

    ProjectChangeEvent ev{};
    ev.cursor          = ++watchCursor_;
    ev.kind            = kind;
    ev.file            = rootWatchPath_.empty() ? "" : pathToUtf8(rootPath.filename());
    ev.previousVersion = prev;
    ev.version         = rootBaseSignature_;
    changeHistory_.push_back(std::move(ev));
    if (changeHistory_.size() > 64u) changeHistory_.erase(changeHistory_.begin());
}

u64 FileInstanceManager::pollProjectChanges(const SceneStore& scene, const std::filesystem::path& rootPath) {
    const std::string rpStr = pathToUtf8(rootPath);
    if (!rpStr.empty() && rpStr != rootWatchPath_) {
        noteRootDocumentEvent(rootPath, "opened", scene);
    }

    // 1. Check root project file
    if (!rootPath.empty()) {
        const std::string curSig = computeFileStamp(rootPath);
        if (!curSig.empty() && curSig != rootDiskSignature_) {
            const std::string prev = rootDiskSignature_;
            rootDiskSignature_ = curSig;
            rootExternalDirty_ = (curSig != rootBaseSignature_);
            ProjectChangeEvent ev{};
            ev.cursor          = ++watchCursor_;
            ev.kind            = "updated";
            ev.file            = pathToUtf8(rootPath.filename());
            ev.previousVersion = prev;
            ev.version         = curSig;
            ev.changedAddresses.push_back(rpStr);
            changeHistory_.push_back(std::move(ev));
            if (changeHistory_.size() > 64u) changeHistory_.erase(changeHistory_.begin());
        }
    }

    // 2. Check every linked FileInstance part independently (tracking per-part revision + object address!)
    const std::filesystem::path baseDir = rootPath.empty() ? std::filesystem::path{} : rootPath.parent_path();
    for (u32 i = 0; i < scene.count(); ++i) {
        if (scene.kinds()[i] != EntityKind::Instance) continue;
        const EntityId eid = scene.entityIds()[i];
        const auto* ip = scene.instanceParams(eid);
        if (!ip || ip->externalFile.empty() || ip->sourceGuid.isValid()) continue;
        std::filesystem::path p = pathFromUtf8(ip->externalFile);
        if (p.is_relative() && !baseDir.empty()) p = baseDir / p;
        std::error_code ec;
        const std::filesystem::path canon = std::filesystem::weakly_canonical(p, ec);
        const std::filesystem::path res = ec ? p : canon;
        const std::string key = pathToUtf8(res);
        const std::string curSig = computeFileStamp(res);
        const Guid128 g = scene.guids()[i];

        auto it = watchedParts_.find(key);
        if (it == watchedParts_.end()) {
            WatchedFileRecord rec{};
            rec.resolvedPath = res;
            rec.displayPath  = ip->externalFile;
            rec.signature    = curSig;
            rec.revision     = 1u;
            rec.modified     = false;
            rec.entityId     = eid;
            rec.guid         = g;
            watchedParts_.emplace(key, std::move(rec));
        } else {
            it->second.entityId = eid;
            it->second.guid     = g;
            if (!curSig.empty() && curSig != it->second.signature) {
                const std::string prev = it->second.signature;
                it->second.signature = curSig;
                ++it->second.revision;
                it->second.modified  = true;

                ProjectChangeEvent ev{};
                ev.cursor          = ++watchCursor_;
                ev.kind            = "linked";
                ev.file            = ip->externalFile;
                ev.previousVersion = prev;
                ev.version         = curSig;
                ev.changedAddresses.push_back(g.toHex());
                changeHistory_.push_back(std::move(ev));
                if (changeHistory_.size() > 64u) changeHistory_.erase(changeHistory_.begin());
            }
        }
    }
    return watchCursor_;
}

std::string FileInstanceManager::formatProjectChangesJson(const SceneStore& scene,
                                                          const std::filesystem::path& rootPath,
                                                          u32 offset,
                                                          u32 limit,
                                                          std::optional<u64> requestedCursor) {
    pollProjectChanges(scene, rootPath);
    const ProjectChangeEvent* ev = nullptr;
    bool missed = false;
    if (requestedCursor.has_value()) {
        for (auto it = changeHistory_.rbegin(); it != changeHistory_.rend(); ++it) {
            if (it->cursor == *requestedCursor) { ev = &(*it); break; }
        }
        if (!ev) missed = true;
    } else if (!changeHistory_.empty()) {
        ev = &changeHistory_.back();
    }

    u32 extCount = 0;
    std::ostringstream partsJson;
    partsJson << "[";
    bool firstPart = true;
    const std::filesystem::path baseDir = rootPath.empty() ? std::filesystem::path{} : rootPath.parent_path();
    for (u32 i = 0; i < scene.count(); ++i) {
        if (scene.kinds()[i] != EntityKind::Instance) continue;
        const EntityId eid = scene.entityIds()[i];
        const auto* ip = scene.instanceParams(eid);
        if (!ip || ip->externalFile.empty() || ip->sourceGuid.isValid()) continue;
        ++extCount;
        std::filesystem::path p = pathFromUtf8(ip->externalFile);
        if (p.is_relative() && !baseDir.empty()) p = baseDir / p;
        std::error_code ec;
        const std::filesystem::path canon = std::filesystem::weakly_canonical(p, ec);
        const std::string key = pathToUtf8(ec ? p : canon);
        const auto wit = watchedParts_.find(key);
        const u64 rev = (wit != watchedParts_.end()) ? wit->second.revision : 1u;
        const std::string sig = (wit != watchedParts_.end()) ? wit->second.signature : "";
        const bool mod = (wit != watchedParts_.end()) ? wit->second.modified : false;
        if (!firstPart) partsJson << ",";
        firstPart = false;
        partsJson << "{\"id\":" << eid.raw
                  << ",\"hash\":" << jsonEsc(scene.guids()[i].toHex())
                  << ",\"name\":" << jsonEsc(scene.names()[i])
                  << ",\"path\":" << jsonEsc(ip->externalFile)
                  << ",\"revision\":" << rev
                  << ",\"version\":" << jsonEsc(sig)
                  << ",\"modified\":" << (mod ? "true" : "false") << "}";
    }
    partsJson << "]";

    auto formatEvent = [&](const ProjectChangeEvent* e) -> std::string {
        if (!e) return "null";
        std::ostringstream o;
        const size_t total = e->changedAddresses.size();
        const size_t start = std::min<size_t>(offset, total);
        const size_t end   = std::min<size_t>(start + limit, total);
        o << "{\"cursor\":" << e->cursor
          << ",\"kind\":" << jsonEsc(e->kind)
          << ",\"file\":" << jsonEsc(e->file)
          << ",\"previousVersion\":" << (e->previousVersion.empty() ? "null" : jsonEsc(e->previousVersion))
          << ",\"version\":" << (e->version.empty() ? "null" : jsonEsc(e->version))
          << ",\"total\":" << total
          << ",\"offset\":" << offset
          << ",\"changes\":[";
        for (size_t k = start; k < end; ++k) {
            if (k > start) o << ",";
            o << "{\"id\":" << jsonEsc(e->changedAddresses[k]) << ",\"action\":\"updated\"}";
        }
        o << "],\"truncated\":" << (end < total ? "true" : "false") << "}";
        return o.str();
    };

    const bool localDirty = !rootPath.empty() && hasRootSavedRev_ &&
                            (computeLocalAuthoringRev(scene) != rootSavedLocalRev_);
    const char* stateStr = rootPath.empty() ? "unbound" : (rootExternalDirty_ ? "conflict" : "current");
    std::ostringstream oss;
    oss << "{\"state\":" << jsonEsc(stateStr)
        << ",\"dirty\":" << (localDirty ? "true" : "false")
        << ",\"rootPath\":" << jsonEsc(pathToUtf8(rootPath))
        << ",\"rootModified\":" << (rootExternalDirty_ ? "true" : "false")
        << ",\"fileInstances\":" << extCount
        << ",\"baseVersion\":" << (rootBaseSignature_.empty() ? "null" : jsonEsc(rootBaseSignature_))
        << ",\"diskVersion\":" << (rootDiskSignature_.empty() ? "null" : jsonEsc(rootDiskSignature_))
        << ",\"cursor\":" << (ev ? ev->cursor : watchCursor_)
        << ",\"latestCursor\":" << watchCursor_
        << ",\"missed\":" << (missed ? "true" : "false")
        << ",\"parts\":" << partsJson.str()
        << ",\"lastChange\":" << formatEvent(ev)
        << ",\"changes\":[";
    if (ev) {
        for (size_t k = 0; k < ev->changedAddresses.size(); ++k) {
            if (k > 0) oss << ",";
            oss << "{\"id\":" << jsonEsc(ev->changedAddresses[k])
                << ",\"file\":" << jsonEsc(ev->file)
                << ",\"kind\":" << jsonEsc(ev->kind) << "}";
        }
    }
    oss << "]}";
    return oss.str();
}

std::string FileInstanceManager::waitForProjectChangeJson(const SceneStore& scene,
                                                          const std::filesystem::path& rootPath,
                                                          u64 afterCursor,
                                                          u32 timeoutMs) {
    const u32 clampedMs = std::min<u32>(timeoutMs, 60000u);
    pollProjectChanges(scene, rootPath);
    if (watchCursor_ > afterCursor) {
        return formatProjectChangesJson(scene, rootPath, 0u, 50u, std::nullopt);
    }
#ifndef __EMSCRIPTEN__
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(clampedMs);
    while (std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        pollProjectChanges(scene, rootPath);
        if (watchCursor_ > afterCursor) break;
    }
#else
    (void)clampedMs;
#endif
    return formatProjectChangesJson(scene, rootPath, 0u, 50u, std::nullopt);
}

} // namespace frame::io
