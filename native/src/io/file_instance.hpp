#pragma once

#include "core/job_system.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "scene/scene_store.hpp"

#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace frame::io {

// =============================================================================
// External File Instance Resolver & Live Hot-Reload Manager (WASM-clean!)
// Resolves EntityKind::Instance nodes with non-empty `InstanceParams::externalFile`
// across .hash / .glb / .gltf / .obj / .stl / .ply / .vtk / .3mf / .step / .stp / .svg / .dxf,
// baking evaluated geometry cleanly onto the Instance's cached mesh without mutating sourceGuid!
// =============================================================================

class FileInstanceManager {
public:
    void clear() { cache_.clear(); }
    void setRootScenePath(std::filesystem::path p) { rootScenePath_ = std::move(p); }

    // Resolves any uncached or modified External File Instances in `scene`.
    // If `forceReload` is true, reloads all external files even if timestamp is unchanged.
    // Returns true if at least one mesh was created or updated (filling `outChangedMeshes`).
    bool syncExternalInstances(SceneStore& scene,
                               std::vector<CanonicalMesh>& meshes,
                               JobSystem& jobs,
                               const std::filesystem::path& sceneBaseDir,
                               bool forceReload,
                               std::vector<u32>& outChangedMeshes,
                               std::string* outStatus = nullptr);

private:
    struct CachedFileEntry {
        std::filesystem::path           resolvedPath;
        std::filesystem::file_time_type lastWriteTime{};
        bool                            hasWriteTime = false;
        u32                             meshIndex    = kInvalidU32;
        BoundingSphere4f                localSphere{};
    };

    std::unordered_map<std::string, CachedFileEntry> cache_;
    std::filesystem::path                            rootScenePath_;
};

} // namespace frame::io
