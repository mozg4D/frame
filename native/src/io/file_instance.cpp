#include "io/file_instance.hpp"

#include "core/utf8_path.hpp"
#include "editor/author_contract.hpp"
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
#include <iterator>
#include <map>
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

std::filesystem::path resolvedFilePath(const std::filesystem::path& path) {
    std::error_code ec;
    auto resolved = std::filesystem::weakly_canonical(path, ec);
    if (ec) resolved = path;
    if (resolved.is_relative()) {
        const auto absolute = std::filesystem::absolute(resolved, ec);
        if (!ec) resolved = absolute;
    }
    return resolved.lexically_normal();
}

std::string computeFileContentSig(const std::filesystem::path& path);
using DependencySignatures = std::map<std::string, std::string>;

void recordDependency(DependencySignatures& dependencies, const std::filesystem::path& path) {
    const auto resolved = resolvedFilePath(path);
    const auto key = pathToUtf8(resolved);
    if (!dependencies.contains(key)) dependencies.emplace(key, computeFileContentSig(resolved));
}

std::string hexSignature(u64 hash) {
    static constexpr char hexDigits[] = "0123456789abcdef";
    std::string result(16, '0');
    for (int i = 15; i >= 0; --i) {
        result[static_cast<size_t>(i)] = hexDigits[hash & 0xFu];
        hash >>= 4;
    }
    return result;
}

std::string dependencyVersion(const DependencySignatures& dependencies) {
    if (dependencies.empty()) return {};
    if (dependencies.size() == 1u) return dependencies.begin()->second;
    u64 hash = 14695981039346656037ull;
    const auto mix = [&](std::string_view value) {
        for (const unsigned char c : value) {
            hash ^= c;
            hash *= 1099511628211ull;
        }
        // Paths and signatures cannot contain NUL; frame each field independently.
        hash ^= 0u;
        hash *= 1099511628211ull;
    };
    for (const auto& [path, signature] : dependencies) {
        mix(path);
        mix(signature); // An absent/unreadable dependency is a distinct version too.
    }
    return "dependencies:" + hexSignature(hash);
}

const std::string& observedFileSignature(const std::filesystem::path& path,
                                       DependencySignatures& observed) {
    auto [entry, first] = observed.try_emplace(pathToUtf8(path));
    if (first) entry->second = computeFileContentSig(path);
    return entry->second;
}

std::string dependencyVersion(const std::vector<std::filesystem::path>& paths,
                              DependencySignatures* observed = nullptr) {
    DependencySignatures signatures;
    for (const auto& path : paths) {
        if (observed) signatures.emplace(pathToUtf8(path), observedFileSignature(path, *observed));
        else recordDependency(signatures, path);
    }
    return dependencyVersion(signatures);
}

bool isPathContainedIn(const std::filesystem::path& candidateCanon,
                       const std::filesystem::path& rootCanon) {
    const auto rel = candidateCanon.lexically_relative(rootCanon);
    if (rel.empty() || rel == "." || rel.is_absolute()) return false;
    for (const auto& part : rel) {
        if (part == "..") return false;
    }
    return true;
}

bool resolveContainedRelativePath(const std::filesystem::path& parentDir,
                                  const std::filesystem::path& containmentRoot,
                                  std::string_view relUtf8,
                                  std::filesystem::path& outResolved) {
    if (hasUnsafeRelativePathSyntax(relUtf8, true)) return false;
    const std::filesystem::path relPath = pathFromUtf8(relUtf8);
    if (relPath.is_absolute() || relPath.has_root_name() || relPath.has_root_directory()) {
        return false;
    }
    const std::filesystem::path rootCanon = resolvedFilePath(containmentRoot.empty() ? parentDir : containmentRoot);
    const std::filesystem::path candCanon = resolvedFilePath(parentDir / relPath);
    if (!isPathContainedIn(candCanon, rootCanon)) return false;
    outResolved = candCanon;
    return true;
}

std::filesystem::path computeContainmentRoot(const std::filesystem::path& sceneBaseDir,
                                             const std::filesystem::path& resolvedTopPath) {
    const std::filesystem::path topDir = resolvedFilePath(resolvedTopPath.parent_path());
    if (!sceneBaseDir.empty()) {
        const std::filesystem::path baseCanon = resolvedFilePath(sceneBaseDir);
        if (isPathContainedIn(resolvedTopPath, baseCanon)) return baseCanon;
    }
    return topDir;
}

void collectCompanionDependencies(const std::filesystem::path& path,
                                  const std::filesystem::path& containmentRoot,
                                  DependencySignatures& dependencies) {
    const auto ext = lowerExt(path);
    if (ext == ".obj") {
        // Match importObjText's whole-line mtllib filename (including spaces/UTF-8).
        std::ifstream input(path);
        std::string line;
        while (std::getline(input, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::istringstream fields(line);
            std::string token;
            if (!(fields >> token) || token != "mtllib") continue;
            std::string name;
            std::getline(fields >> std::ws, name);
            std::filesystem::path safeComp;
            if (!name.empty() && resolveContainedRelativePath(path.parent_path(), containmentRoot, name, safeComp)) {
                recordDependency(dependencies, safeComp);
            }
        }
    } else if (ext == ".gltf") {
        // importGltfJsonFile consumes the first buffer URI; it exposes no resource list.
        std::ifstream input(path, std::ios::binary);
        const std::string json{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        const auto buffers = json.find("\"buffers\"");
        const auto uri = buffers == std::string::npos ? std::string::npos : json.find("\"uri\"", buffers);
        const auto start = uri == std::string::npos ? std::string::npos : json.find('"', uri + 5u);
        const auto end = start == std::string::npos ? std::string::npos : json.find('"', start + 1u);
        if (end != std::string::npos) {
            const auto name = json.substr(start + 1u, end - start - 1u);
            std::filesystem::path safeComp;
            if (!name.empty() && name.find("base64,") == std::string::npos &&
                resolveContainedRelativePath(path.parent_path(), containmentRoot, name, safeComp)) {
                recordDependency(dependencies, safeComp);
            }
        }
    }
}

std::vector<u32> importExternalAppearance(const SceneStore& source,
                                         SceneStore& destination,
                                         const std::filesystem::path& sourcePath,
                                         const std::filesystem::path& containmentRoot,
                                         bool runtimeExternal,
                                         DependencySignatures* dependencies = nullptr) {
    std::vector<u32> textures(source.textureAssets().size(), kInvalidU32);
    for (size_t i = 0; i < source.textureAssets().size(); ++i) {
        TextureAssetRecord asset = source.textureAssets()[i];
        if (!asset.path.empty() && !asset.path.starts_with("data:")) {
            const auto baseDir = sourcePath.parent_path();
            std::filesystem::path safePath;
            const bool safeRel = resolveContainedRelativePath(baseDir, containmentRoot, asset.path, safePath);
            if (asset.encodedBytes.empty()) {
                // Path-backed asset from an external source must stay strictly inside containmentRoot.
                if (!safeRel) {
                    asset.path.clear();
                } else {
                    asset.path = pathToUtf8(safePath);
                    if (dependencies) {
                        recordDependency(*dependencies, safePath);
                        // Snapshot path-backed images so same-size/same-mtime replacements
                        // get a new payload identity and do not depend on renderer mtime caches.
                        std::ifstream input(safePath, std::ios::binary);
                        if (input) {
                            asset.encodedBytes.assign(std::istreambuf_iterator<char>(input),
                                                      std::istreambuf_iterator<char>());
                            if (input.bad()) asset.encodedBytes.clear();
                        }
                    }
                }
            } else if (safeRel) {
                asset.path = pathToUtf8(safePath);
            } else {
                // Importers may record a canonical absolute path for already-embedded images.
                // Retain it only if it stays contained within containmentRoot.
                const auto rootCanon = resolvedFilePath(
                    containmentRoot.empty() ? (baseDir.empty() ? std::filesystem::current_path() : baseDir) : containmentRoot);
                const auto assetCanon = resolvedFilePath(pathFromUtf8(asset.path));
                if (isPathContainedIn(assetCanon, rootCanon)) asset.path = pathToUtf8(assetCanon);
                else asset.path.clear();
            }
        }
        for (size_t j = 0; j < destination.textureAssets().size(); ++j) {
            const auto& existing = destination.textureAssets()[j];
            if (existing.path == asset.path && existing.encodedBytes == asset.encodedBytes &&
                existing.width == asset.width && existing.height == asset.height) {
                textures[i] = static_cast<u32>(j);
                break;
            }
        }
        if (textures[i] == kInvalidU32) {
            // External GUIDs are scoped to their document: never overwrite a local
            // asset or another linked file's different payload under the same GUID.
            asset.uid = destination.allocateFreshGuid();
            textures[i] = destination.addTextureAsset(std::move(asset));
        }
    }

    std::vector<u32> materials(source.materials().size(), kInvalidU32);
    for (size_t i = 0; i < source.materials().size(); ++i) {
        MaterialRecord material = source.materials()[i];
        material.isRuntimeExternal = runtimeExternal;
        for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
            const u32 sourceAsset = material.mapAssets[slot];
            material.mapAssets[slot] = sourceAsset < textures.size() ? textures[sourceAsset] : kInvalidU32;
            material.mapGuids[slot] = material.mapAssets[slot] != kInvalidU32
                ? destination.textureAssets()[material.mapAssets[slot]].uid : Guid128{};
        }
        for (size_t j = 0; j < destination.materials().size(); ++j) {
            const auto& existing = destination.materials()[j];
            if (existing.isRuntimeExternal == material.isRuntimeExternal &&
                existing.name == material.name && existing.toParamsArray() == material.toParamsArray() &&
                existing.mapAssets == material.mapAssets && existing.mapGuids == material.mapGuids) {
                materials[i] = static_cast<u32>(j);
                break;
            }
        }
        if (materials[i] == kInvalidU32) {
            material.uid = destination.allocateFreshGuid();
            materials[i] = destination.addMaterial(std::move(material));
        }
    }
    return materials;
}

void remapMeshMaterials(CanonicalMesh& mesh, const std::vector<u32>& materials) {
    for (u32& material : mesh.materialPalette) {
        material = material < materials.size() ? materials[material] : kInvalidU32;
    }
}

bool loadExternalFileAsCombinedMesh(const std::filesystem::path& path,
                                    const std::filesystem::path& containmentRoot,
                                    SceneStore& dstScene,
                                    JobSystem& jobs,
                                    CanonicalMesh& outMesh,
                                    std::unordered_set<std::string>& visitedChain,
                                    DependencySignatures& dependencies,
                                    std::string* outError) {
    const std::string key = pathToUtf8(resolvedFilePath(path));
    if (!visitedChain.insert(key).second) {
        if (outError) *outError = "File Instance include cycle detected: " + pathToUtf8(path.filename());
        return false;
    }
    recordDependency(dependencies, path);
    collectCompanionDependencies(path, containmentRoot, dependencies);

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
        std::filesystem::path childP;
        if (!resolveContainedRelativePath(path.parent_path(), containmentRoot, tip->externalFile, childP)) {
            visitedChain.erase(key);
            if (outError) *outError = "External File Instance path escapes containment directory: " + tip->externalFile;
            return false;
        }
        CanonicalMesh nestedMesh{};
        if (!loadExternalFileAsCombinedMesh(childP, containmentRoot, tmpScene, jobs, nestedMesh, visitedChain, dependencies, outError)) {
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

    std::vector<EvaluatedOccurrence> occs;
    if (!tmpScene.collectEvaluatedOccurrences(occs, false)) {
        visitedChain.erase(key);
        if (outError) *outError = "Could not expand all generators in the referenced scene";
        return false;
    }
    std::vector<mesh_edit::ConnectSource> srcs;
    srcs.reserve(occs.size());
    for (const auto& o : occs) {
        if (o.meshIndex < tmpMeshes.size() && !tmpMeshes[o.meshIndex].indices.empty()) {
            srcs.push_back({&tmpMeshes[o.meshIndex], o.world, o.materialId});
        }
    }
    visitedChain.erase(key);
    outMesh = CanonicalMesh{};
    if (srcs.empty()) {
        // A valid scene with no visible surfaces is a successful empty publication.
        outMesh.name = pathToUtf8(path.stem());
        return true;
    }
    // Deduplicate before Connect allocates its finite face-material palette.
    // dstScene is always temporary here, so a failed Connect still cannot change
    // the live scene; syncExternalInstances publishes appearance after validation.
    const auto materials = importExternalAppearance(tmpScene, dstScene, path, containmentRoot, true, &dependencies);
    for (auto& mesh : tmpMeshes) remapMeshMaterials(mesh, materials);
    for (auto& source : srcs) {
        source.baseMaterialId = source.baseMaterialId < materials.size()
            ? materials[source.baseMaterialId] : kInvalidU32;
    }
    if (!mesh_edit::connectMeshes(srcs, outMesh)) {
        if (outError) *outError = "Failed to combine external geometry: " + pathToUtf8(path.filename());
        return false;
    }
    outMesh.name = pathToUtf8(path.stem());
    return true;
}

// Each file is a separate authoring namespace. Its scene references belong to
// the local file root, even if the host has a record with exactly the same ID.
bool localizeEnvelope(AuthorEnvelope& env, const editor::author::StringMap& owners,
                      const editor::author::StringMap& rootIds, const std::string& fileRoot) {
    for (auto& [id, record] : env.records) {
        if (record.refsJson.empty() && record.rawRefsValue.empty()) continue;
        editor::author::remapAuthorRecordRefsInPlace(record, owners, rootIds, true);
        hash::FrameValue refs;
        if (!hash::decodeFrameValue(record.rawRefsValue, refs) || refs.kind != hash::FrameValue::Kind::Array ||
            refs.arrayVal.size() != record.refsJson.size()) return false;
        bool scoped = false;
        for (size_t i = 0; i < refs.arrayVal.size(); ++i) {
            auto& ref = refs.arrayVal[i];
            auto* owner = ref.findKeyMut("owner");
            if (!owner || owner->kind != hash::FrameValue::Kind::String || owner->strVal != "scene") continue;
            owner->strVal = fileRoot;
            record.refsJson[i].clear();
            if (!editor::author::appendFrameValueJson(ref, record.refsJson[i])) return false;
            scoped = true;
        }
        if (scoped && !hash::encodeFrameValue(refs, record.rawRefsValue)) return false;
    }
    return true;
}

using PendingAuthorData = std::vector<std::pair<Guid128, AuthorEnvelope>>;

bool localizeExternalFileRecursive(const std::filesystem::path& path,
                                   const std::filesystem::path& containmentRoot,
                                   SceneStore& dstScene,
                                   std::vector<CanonicalMesh>& dstMeshes,
                                   JobSystem& jobs,
                                   EntityId dstParent,
                                   std::unordered_set<std::string>& visitedChain,
                                   std::vector<EntityId>& outCreated,
                                   PendingAuthorData& pending,
                                   std::string* outError) {
    const std::string key = pathToUtf8(resolvedFilePath(path));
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

    // Localized materials are authored, but use the same complete appearance
    // comparison and document-scoped texture remapping as runtime imports.
    const auto matRemap = importExternalAppearance(tmpScene, dstScene, path, containmentRoot, false);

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
    const auto freshOwner = [&] {
        Guid128 guid;
        do { guid = dstScene.allocateFreshGuid(); } while (dstScene.authorData().hasReservations(guid));
        return guid;
    };
    for (u32 i = 0; i < tn; ++i) {
        guidMap[tmpScene.guids()[i]] = freshOwner();
    }
    auto remapGuid = [&](Guid128 g) -> Guid128 {
        if (!g.isValid()) return g;
        auto it = guidMap.find(g);
        return (it != guidMap.end()) ? it->second : g;
    };

    editor::author::StringMap owners, rootIds;
    std::string fileRoot;
    const auto stageEnvelope = [&](Guid128 guid, AuthorEnvelope env) {
        if (!localizeEnvelope(env, owners, rootIds, fileRoot)) {
            if (outError) *outError = "Invalid author references in linked file";
            visitedChain.erase(key);
            return false;
        }
        // A scoped owner GUID is longer than "scene". Check the value that
        // would actually be saved. Undo removes this fresh owner as a unit.
        std::string error;
        if (editor::author::validateAuthorCapacity(env, error) != editor::author::AuthorStatus::Ok) {
            if (outError) *outError = std::move(error);
            visitedChain.erase(key);
            return false;
        }
        pending.emplace_back(guid, std::move(env));
        return true;
    };
    if (!tmpScene.authorData().empty()) {
        owners.reserve(guidMap.size());
        for (const auto& [from, to] : guidMap) owners.emplace_back(from.toHex(), to.toHex());
        editor::author::sortStringMap(owners);
        // Match the web file definition. Keep source records inert under their
        // own group instead of merging them into the host's scene or placement.
        EntityCreateDesc root{};
        root.kind = EntityKind::Group;
        root.name = pathToUtf8(path.stem());
        root.parent = dstParent;
        root.guid = freshOwner();
        fileRoot = root.guid.toHex();
        dstParent = dstScene.createEntity(root);
        outCreated.push_back(dstParent);
        if (const auto* env = tmpScene.authorData().find(Guid128{})) {
            rootIds.reserve(env->records.size());
            for (const auto& [id, record] : env->records) rootIds.emplace_back(id, id);
            editor::author::sortStringMap(rootIds);
            if (!stageEnvelope(root.guid, *env)) return false;
        }
    }

    // 5. Recreate every entity locally in dstScene, recursively localizing nested FileInstances!
    std::vector<EntityId> createdBySlot(tn, EntityId::invalid());
    for (u32 slot : order) {
        const EntityId tid = tmpScene.entityIds()[slot];
        EntitySnapshot snap = tmpScene.snapshotEntity(tid);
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
        if (d.kind == EntityKind::Camera && (d.flags & kEntityEnabled) != 0) {
            bool dstHasActiveCam = false;
            const u32 nDst = dstScene.count();
            for (u32 ci = 0; ci < nDst; ++ci) {
                if (dstScene.kinds()[ci] == EntityKind::Camera && (dstScene.flags()[ci] & kEntityEnabled) != 0) {
                    dstHasActiveCam = true;
                    break;
                }
            }
            if (dstHasActiveCam) d.flags &= ~kEntityEnabled;
        }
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

        // Copy tags (morph, physics, curvature, materialTags, namedSurfaces, opaqueObjectParams) & authorData
        if (const MorphTag* mt = tmpScene.morphTag(tid)) {
            MorphTag mtCopy = *mt;
            if (!mtCopy.uid.empty()) mtCopy.uid = dstScene.allocateFreshGuid().toHex();
            dstScene.ensureMorphTag(newEid) = std::move(mtCopy);
        }
        if (const SplinePhysicsTag* ptOrig = tmpScene.physicsTag(tid)) {
            SplinePhysicsTag pt = *ptOrig;
            for (Guid128& cg : pt.colliderEntityGuids) cg = remapGuid(cg);
            dstScene.ensurePhysicsTag(newEid) = std::move(pt);
        }
        if (const auto* ctags = tmpScene.curvatureTags(tid)) {
            for (const auto& ct : *ctags) dstScene.addCurvatureTag(newEid, ct);
        }
        if (const QuadPatchTag* qpt = tmpScene.quadPatchTag(tid)) {
            QuadPatchTag qCopy = *qpt;
            qCopy.hasSourceBackup = false;
            qCopy.sourceBackup.reset();
            qCopy.cachedBvh.reset();
            qCopy.liveCage.reset();
            qCopy.appliedCells = 0u;
            dstScene.ensureQuadPatchTag(newEid) = std::move(qCopy);
        }
        if (const auto* nsurfs = tmpScene.namedSurfaces(tid); nsurfs && !nsurfs->empty()) {
            dstScene.setNamedSurfaces(newEid, *nsurfs);
        }
        if (const auto* opBytes = tmpScene.opaqueObjectParams(tid); opBytes && !opBytes->empty()) {
            dstScene.setOpaqueObjectParams(newEid, *opBytes);
        }
        if (const auto* mtagsOrig = tmpScene.materialTags(tid); mtagsOrig && !mtagsOrig->empty()) {
            std::vector<MaterialFaceTag> mtags = *mtagsOrig;
            for (auto& mt : mtags) {
                mt.tagUid = dstScene.allocateFreshGuid();
                if (mt.materialId < matRemap.size() && matRemap[mt.materialId] != kInvalidU32) {
                    mt.materialId = matRemap[mt.materialId];
                }
            }
            dstScene.setMaterialTags(newEid, std::move(mtags));
        }
        if (snap.hasAuthorData && !stageEnvelope(d.guid, std::move(snap.authorEnvelope))) return false;

        if (isNestedExtFile) {
            std::filesystem::path childP;
            if (!resolveContainedRelativePath(path.parent_path(), containmentRoot, snap.instanceParams.externalFile, childP)) {
                visitedChain.erase(key);
                if (outError) *outError = "External File Instance path escapes containment directory: " + snap.instanceParams.externalFile;
                return false;
            }
            if (!localizeExternalFileRecursive(childP, containmentRoot, dstScene, dstMeshes, jobs, newEid,
                                               visitedChain, outCreated, pending, outError)) {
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
    const auto resolved = resolvedFilePath(p);
    if (!std::filesystem::exists(resolved, ec)) {
        if (outError) *outError = "Missing external file: " + ip->externalFile;
        return false;
    }

    HistoryEntry hist{};
    hist.label = "Make Editable (File Instance)";
    // The placement keeps its GUID, local records and incoming references.
    // Stage the replacement before child creation in history, but keep the
    // live File Instance intact until all recursive reads have succeeded.
    EntitySnapshot group = scene.snapshotEntity(instanceId);
    if (recordUndo) {
        HistoryEntityDeleteOp remove{group};
        for (EntityId child : scene.childrenOf(instanceId)) {
            const u32 cs = scene.toDense(child);
            remove.detachedChildren.push_back(scene.guids()[cs]);
            remove.detachedChildLocals.push_back(scene.localFrames()[cs]);
        }
        hist.ops.emplace_back(std::move(remove));
    }
    group.kind = EntityKind::Group;
    group.hasInstance = false;
    group.instanceParams = {};
    group.meshIndex = kInvalidU32;
    group.localSphere = {};
    group.hasGroupPivot = true;
    group.flags |= kEntitySelected;
    if (recordUndo) {
        hist.ops.push_back(HistoryEntityCreateOp{group});
        for (EntityId child : scene.childrenOf(instanceId)) {
            const u32 cs = scene.toDense(child);
            hist.ops.push_back(HistoryReparentOp{scene.guids()[cs], {}, group.guid,
                                                 scene.localFrames()[cs], scene.localFrames()[cs]});
        }
    }

    const size_t matsBefore   = scene.materials().size();
    const size_t meshesBefore = meshes.size();
    std::unordered_set<Guid128, Guid128Hash> texBeforeUids;
    texBeforeUids.reserve(scene.textureAssets().size());
    for (const auto& ta : scene.textureAssets()) texBeforeUids.insert(ta.uid);

    std::unordered_set<std::string> visitedChain;
    if (!rootScenePath_.empty()) {
        visitedChain.insert(pathToUtf8(resolvedFilePath(rootScenePath_)));
    }

    const auto containmentRoot = computeContainmentRoot(sceneBaseDir, resolved);
    PendingAuthorData pending;
    bool ready = localizeExternalFileRecursive(resolved, containmentRoot, scene, meshes, jobs, instanceId,
                                              visitedChain, outCreated, pending, outError);
    if (ready && !pending.empty()) {
        // All linked files share the document budget. Publishing even a single
        // owner early would leave a reservation after a later read fails.
        std::vector<const AuthorEnvelope*> added;
        added.reserve(pending.size());
        for (const auto& entry : pending) added.push_back(&entry.second);
        std::string error;
        ready = editor::author::preflightAuthorLedger(scene.authorData(), {}, nullptr, added, error)
             == editor::author::AuthorStatus::Ok;
        if (!ready && outError) *outError = std::move(error);
    }
    if (!ready) {
        // Atomically roll back created entities, meshes, imported materials, and added textures on failure (C-17 / C-61).
        for (auto it = outCreated.rbegin(); it != outCreated.rend(); ++it) {
            if (scene.isAlive(*it)) scene.destroyEntity(*it);
        }
        outCreated.clear();
        meshes.resize(meshesBefore);
        while (scene.materials().size() > matsBefore) {
            scene.eraseMaterialAtAndRemap(static_cast<u32>(scene.materials().size() - 1u), &meshes);
        }
        std::vector<Guid128> addedTexUids;
        for (const auto& ta : scene.textureAssets()) {
            if (!texBeforeUids.contains(ta.uid)) addedTexUids.push_back(ta.uid);
        }
        for (auto it = addedTexUids.rbegin(); it != addedTexUids.rend(); ++it) {
            scene.removeTextureAssetByGuid(*it);
        }
        return false;
    }

    for (auto& [guid, envelope] : pending)
        scene.authorData().restoreEnvelope(guid, std::move(envelope));
    if (recordUndo) {
        for (EntityId id : outCreated) hist.ops.emplace_back(HistoryEntityCreateOp{scene.snapshotEntity(id)});
    }

    // Record newly-imported materials BEFORE entity creation ops so Undo removes entities
    // first and prunes added materials second, while Redo restores materials first (C-17).
    if (recordUndo && scene.materials().size() > matsBefore) {
        std::vector<HistoryOp> matOps;
        matOps.reserve(scene.materials().size() - matsBefore);
        for (size_t mi = matsBefore; mi < scene.materials().size(); ++mi) {
            matOps.push_back(HistoryMaterialOp{static_cast<u32>(mi), true, MaterialRecord{}, scene.materials()[mi]});
        }
        hist.ops.insert(hist.ops.begin(), std::make_move_iterator(matOps.begin()), std::make_move_iterator(matOps.end()));
    }

    // Destruction detaches children in world space. Preserve their authored
    // local frames exactly, including existing children and imported roots.
    std::vector<std::pair<EntityId, SceneFrame>> children;
    for (EntityId child : scene.childrenOf(instanceId))
        children.emplace_back(child, scene.localFrames()[scene.toDense(child)]);
    const bool isolated = scene.isEntityIsolated(instanceId);
    scene.destroyEntity(instanceId);
    const EntityId localGroup = scene.restoreEntitySnapshot(group);
    for (const auto& [child, local] : children) {
        scene.reparentEntity(child, localGroup, false, false);
        scene.setLocalTransform(child, local);
    }
    if (isolated && !scene.isIsolated()) scene.setIsolated({&localGroup, 1});
    outCreated.insert(outCreated.begin(), localGroup);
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
    if (p.empty()) return {};
    const auto sz = std::filesystem::file_size(p, ec);
    if (ec) return {};
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    u64 h = 14695981039346656037ull;
    std::uintmax_t readSize = 0;
    char buf[8192];
    while (f.read(buf, sizeof(buf)) || f.gcount() > 0) {
        const std::streamsize n = f.gcount();
        readSize += static_cast<std::uintmax_t>(n);
        for (std::streamsize i = 0; i < n; ++i) {
            h ^= static_cast<u8>(buf[i]);
            h *= 1099511628211ull;
        }
    }
    // Stream every size with bounded memory. Size/mtime cannot detect an in-place
    // replacement, and an interrupted read must never become an accepted version.
    if (f.bad() || readSize != sz) return {};
    return std::to_string(sz) + ":" + hexSignature(h);
}

} // namespace

std::string FileInstanceManager::linkedFileSignature(const std::filesystem::path& path) const {
    const auto resolved = resolvedFilePath(path);
    const auto entry = cache_.find(pathToUtf8(resolved));
    if (entry == cache_.end() || entry->second.dependencyPaths.empty()) return computeFileContentSig(resolved);
    return dependencyVersion(entry->second.dependencyPaths);
}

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
    std::vector<std::string> failures;
    struct SyncResult {
        bool reloaded = false;
        std::string error;
    };
    std::unordered_map<std::string, SyncResult> processed;
    DependencySignatures observed;

    const u32 n = scene.count();
    for (u32 i = 0; i < n; ++i) {
        if (scene.kinds()[i] != EntityKind::Instance) continue;
        const EntityId id = scene.entityIds()[i];
        const auto* ip = scene.instanceParams(id);
        if (!ip || ip->externalFile.empty() || ip->sourceGuid.isValid()) continue;

        std::filesystem::path p = pathFromUtf8(ip->externalFile);
        if (p.is_relative() && !sceneBaseDir.empty()) p = sceneBaseDir / p;
        const auto canon = resolvedFilePath(p);
        const std::string key = pathToUtf8(canon);

        auto& entry = cache_[key];
        auto [resultIt, first] = processed.try_emplace(key);
        auto& result = resultIt->second;
        if (first) {
            std::error_code ec;
            if (!std::filesystem::exists(canon, ec)) {
                result.error = "Missing external file: " + ip->externalFile;
            } else {
                const bool uncached = entry.meshIndex == kInvalidU32 || entry.meshIndex >= meshes.size();
                const std::string curSig = entry.dependencyPaths.empty()
                    ? observedFileSignature(canon, observed) : dependencyVersion(entry.dependencyPaths, &observed);
                const bool needsLoad = uncached || forceReload || curSig != entry.contentSignature;
                if (needsLoad) {
                    CanonicalMesh loaded{};
                    SceneStore appearance;
                    DependencySignatures dependencies;
                    std::unordered_set<std::string> visitedChain;
                    if (!rootScenePath_.empty()) {
                        visitedChain.insert(pathToUtf8(resolvedFilePath(rootScenePath_)));
                    }
                    const auto containmentRoot = computeContainmentRoot(sceneBaseDir, canon);
                    bool ok = loadExternalFileAsCombinedMesh(canon, containmentRoot, appearance, jobs, loaded,
                                                            visitedChain, dependencies, &result.error);
                    if (ok) {
                        for (const auto& [dependency, signature] : dependencies) {
                            if (computeFileContentSig(pathFromUtf8(dependency)) != signature) {
                                result.error = "External dependency changed during load: " + dependency;
                                ok = false;
                                break;
                            }
                        }
                    }
                    if (ok) {
                        // Only a completely validated load may touch live appearance.
                        // Nested failures cannot overwrite last-good textures/materials.
                        const auto materials = importExternalAppearance(appearance, scene, canon, containmentRoot, true);
                        remapMeshMaterials(loaded, materials);
                        const std::string version = dependencyVersion(dependencies);
                        const bool contentChanged = uncached || version != entry.contentSignature;
                        if (entry.dependencyPaths.empty()) {
                            // Opening a root installs its watcher before the first
                            // sync. Discovering that link's dependency graph is not
                            // an on-disk change if its observed root bytes agree.
                            auto watched = watchedParts_.find(key);
                            const auto direct = dependencies.find(key);
                            if (watched != watchedParts_.end() && !watched->second.modified &&
                                direct != dependencies.end() && watched->second.signature == direct->second) {
                                watched->second.signature = version;
                            }
                        }
                        if (uncached) {
                            entry.meshIndex = static_cast<u32>(meshes.size());
                            meshes.push_back(std::move(loaded));
                        } else {
                            meshes[entry.meshIndex] = std::move(loaded);
                        }
                        entry.resolvedPath = canon;
                        entry.dependencyPaths.clear();
                        entry.dependencyPaths.reserve(dependencies.size());
                        for (const auto& dependency : dependencies) {
                            entry.dependencyPaths.push_back(pathFromUtf8(dependency.first));
                        }
                        entry.contentSignature = version;
                        for (const auto& [dependency, signature] : dependencies) observed[dependency] = signature;
                        if (contentChanged) ++entry.revision;
                        entry.localSphere = meshes[entry.meshIndex].sphere;
                        outChangedMeshes.push_back(entry.meshIndex);
                        result.reloaded = true;
                        result.error.clear();
                        anyChanged = true;
                        reloadedNames.push_back(pathToUtf8(canon.filename()));
                        if (outChangedParts && contentChanged) {
                            SyncedPartInfo info{};
                            info.guid     = scene.guids()[i];
                            info.name     = scene.names()[i];
                            info.file     = ip->externalFile;
                            info.version  = version;
                            info.revision = entry.revision;
                            outChangedParts->push_back(std::move(info));
                        }
                    } else if (result.error.empty()) {
                        result.error = "Failed to load: " + pathToUtf8(canon.filename());
                    }
                }
            }
            if (!result.error.empty()) failures.push_back(result.error);
        }
        if (result.error.empty()) scene.clearEntityError(id);
        else scene.setEntityError(id, result.error);

        if (entry.meshIndex != kInvalidU32 && entry.meshIndex < meshes.size()) {
            const u32 slot = scene.toDense(id);
            const auto sphere = scene.localSpheres()[slot];
            if (result.reloaded || scene.meshIndices()[slot] != entry.meshIndex ||
                sphere.x != entry.localSphere.x || sphere.y != entry.localSphere.y ||
                sphere.z != entry.localSphere.z || sphere.r != entry.localSphere.r) {
                // Refresh every alias, including centre-only changes and identical
                // bounds with new geometry, so enclosing generators are invalidated.
                scene.setMeshIndex(id, entry.meshIndex, entry.localSphere);
                anyChanged = true;
            }
        }
    }

    // Prune orphaned runtimeExternal materials replaced during reload so live sync does not leak (C-40).
    if (anyChanged) {
        for (size_t i = scene.materials().size(); i > 0u; --i) {
            const u32 mi = static_cast<u32>(i - 1u);
            if (!scene.materials()[mi].isRuntimeExternal || scene.isDefaultMaterial(mi)) continue;
            if (!scene.isMaterialReferencedLive(mi, &meshes)) {
                scene.eraseMaterialAtAndRemap(mi, &meshes);
            }
        }
    }

    if (outStatus) {
        outStatus->clear();
        for (const auto& failure : failures) {
            if (!outStatus->empty()) *outStatus += "; ";
            *outStatus += failure;
        }
        if (!reloadedNames.empty()) {
            std::string joined;
            for (size_t k = 0; k < reloadedNames.size(); ++k) {
                if (k > 0) joined += ", ";
                joined += reloadedNames[k];
            }
            if (!outStatus->empty()) *outStatus += "; ";
            *outStatus += "Reloaded File Instance: " + joined;
        } else if (outStatus->empty()) {
            *outStatus = anyChanged ? "Updated File Instance bindings" : "No external file changes";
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
           scene.animation().revision() +
           scene.authorData().globalCasGeneration() +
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
    std::unordered_set<std::string> acknowledged;
    for (u32 i = 0; i < scene.count(); ++i) {
        if (scene.kinds()[i] != EntityKind::Instance) continue;
        const EntityId eid = scene.entityIds()[i];
        const auto* ip = scene.instanceParams(eid);
        if (!ip || ip->externalFile.empty() || ip->sourceGuid.isValid()) continue;
        std::filesystem::path p = pathFromUtf8(ip->externalFile);
        if (p.is_relative() && !baseDir.empty()) p = baseDir / p;
        const auto res = resolvedFilePath(p);
        const std::string key = pathToUtf8(res);
        if (auto it = watchedParts_.find(key); it != watchedParts_.end()) {
            if (scene.entityError(eid) || !acknowledged.insert(key).second) continue;
            // Acknowledgement refers to accepted content, never a later disk edit
            // that happened after sync and has not yet been loaded successfully.
            const auto accepted = cache_.find(key);
            if (accepted == cache_.end() || accepted->second.meshIndex == kInvalidU32) continue;
            it->second.signature = accepted->second.contentSignature;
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
        const auto res = resolvedFilePath(p);
        const std::string key = pathToUtf8(res);
        if (watchedParts_.contains(key)) continue;
        WatchedFileRecord rec{};
        rec.resolvedPath = res;
        rec.displayPath  = ip->externalFile;
        rec.signature    = linkedFileSignature(res);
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
    std::unordered_map<std::string, std::string> polledVersions;
    DependencySignatures observed;
    for (u32 i = 0; i < scene.count(); ++i) {
        if (scene.kinds()[i] != EntityKind::Instance) continue;
        const EntityId eid = scene.entityIds()[i];
        const auto* ip = scene.instanceParams(eid);
        if (!ip || ip->externalFile.empty() || ip->sourceGuid.isValid()) continue;
        std::filesystem::path p = pathFromUtf8(ip->externalFile);
        if (p.is_relative() && !baseDir.empty()) p = baseDir / p;
        const auto res = resolvedFilePath(p);
        const std::string key = pathToUtf8(res);
        auto [version, first] = polledVersions.try_emplace(key);
        if (first) {
            const auto cached = cache_.find(key);
            version->second = cached == cache_.end() || cached->second.dependencyPaths.empty()
                ? observedFileSignature(res, observed) : dependencyVersion(cached->second.dependencyPaths, &observed);
        }
        const std::string& curSig = version->second;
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
            if (curSig != it->second.signature) {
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
        const std::string key = pathToUtf8(resolvedFilePath(p));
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
