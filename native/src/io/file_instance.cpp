#include "io/file_instance.hpp"

#include "geometry/mesh_edit.hpp"
#include "io/extra_io.hpp"
#include "io/gltf_io.hpp"
#include "io/hash_codec.hpp"
#include "io/mesh_io.hpp"
#include "io/step_io.hpp"

#include <algorithm>
#include <cctype>

namespace frame::io {

namespace {

std::string lowerExt(const std::filesystem::path& p) {
    std::string e = p.extension().string();
    for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e;
}

bool loadExternalFileAsCombinedMesh(const std::filesystem::path& path,
                                    SceneStore& dstScene,
                                    JobSystem& jobs,
                                    CanonicalMesh& outMesh,
                                    std::string* outError) {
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
    if (!ok) return false;

    std::vector<u32> rebuilt;
    tmpScene.evaluateHierarchy(jobs);
    if (tmpScene.hasCadGenerators()) {
        tmpScene.evaluateCadGenerators(tmpMeshes, rebuilt);
        tmpScene.evaluateHierarchy(jobs);
    }

    // Import & deduplicate external file materials into destination SceneStore (multi-material FileInstance parity!)
    std::vector<u32> matRemap(tmpScene.materials().size(), kInvalidU32);
    for (size_t mi = 0; mi < tmpScene.materials().size(); ++mi) {
        const MaterialRecord& srcM = tmpScene.materials()[mi];
        u32 found = kInvalidU32;
        for (size_t di = 0; di < dstScene.materials().size(); ++di) {
            const MaterialRecord& dm = dstScene.materials()[di];
            if (dm.name == srcM.name &&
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
            copyM.uid = dstScene.allocateFreshGuid();
            for (u32 s = 0; s < kMapSlotCount; ++s) {
                copyM.mapAssets[s] = kInvalidU32;
                copyM.mapGuids[s]  = Guid128{};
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
        // Fallback: if file had a single raw mesh with no occurrences
        for (const auto& m : tmpMeshes) {
            if (!m.indices.empty()) srcs.push_back({&m, Mat4d::identity(), kInvalidU32});
        }
    }
    if (srcs.empty()) {
        if (outError) *outError = "External file contained no mesh geometry: " + path.filename().string();
        return false;
    }
    if (!mesh_edit::connectMeshes(srcs, outMesh)) return false;
    outMesh.name = path.stem().string();
    return !outMesh.indices.empty();
}

} // namespace

bool FileInstanceManager::syncExternalInstances(SceneStore& scene,
                                                std::vector<CanonicalMesh>& meshes,
                                                JobSystem& jobs,
                                                const std::filesystem::path& sceneBaseDir,
                                                bool forceReload,
                                                std::vector<u32>& outChangedMeshes,
                                                std::string* outStatus) {
    outChangedMeshes.clear();
    bool anyChanged = false;

    const u32 n = scene.count();
    for (u32 i = 0; i < n; ++i) {
        if (scene.kinds()[i] != EntityKind::Instance) continue;
        const EntityId id = scene.entityIds()[i];
        const auto* ip = scene.instanceParams(id);
        if (!ip || ip->externalFile.empty() || ip->sourceGuid.isValid()) continue;

        std::filesystem::path p(ip->externalFile);
        if (p.is_relative() && !sceneBaseDir.empty()) p = sceneBaseDir / p;
        std::error_code ec;
        std::filesystem::path canon = std::filesystem::weakly_canonical(p, ec);
        if (ec) canon = p;
        const std::string key = canon.string();

        const bool exists = std::filesystem::exists(canon, ec);
        if (!exists) continue;
        const auto writeTime = std::filesystem::last_write_time(canon, ec);
        const bool haveTime  = !ec;

        auto& entry = cache_[key];
        const bool needsLoad =
            forceReload ||
            entry.meshIndex == kInvalidU32 ||
            entry.meshIndex >= meshes.size() ||
            (haveTime && (!entry.hasWriteTime || writeTime != entry.lastWriteTime));

        if (needsLoad) {
            CanonicalMesh loaded{};
            std::string err;
            if (loadExternalFileAsCombinedMesh(canon, scene, jobs, loaded, &err)) {
                if (entry.meshIndex == kInvalidU32 || entry.meshIndex >= meshes.size()) {
                    entry.meshIndex = static_cast<u32>(meshes.size());
                    meshes.push_back(std::move(loaded));
                } else {
                    meshes[entry.meshIndex] = std::move(loaded);
                }
                entry.resolvedPath  = canon;
                entry.lastWriteTime = writeTime;
                entry.hasWriteTime  = haveTime;
                entry.localSphere   = meshes[entry.meshIndex].sphere;
                outChangedMeshes.push_back(entry.meshIndex);
                anyChanged = true;
                if (outStatus) *outStatus = "Reloaded File Instance: " + canon.filename().string();
            }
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

    return anyChanged;
}

} // namespace frame::io
