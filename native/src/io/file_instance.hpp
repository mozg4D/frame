#pragma once

#include "core/job_system.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "scene/scene_store.hpp"

#include <deque>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace frame::io {

struct FileUpdate;

// =============================================================================
// External File Instance Resolver & Live Hot-Reload Manager (WASM-clean!)
// Resolves EntityKind::Instance nodes with non-empty `InstanceParams::externalFile`
// across .hash / .glb / .gltf / .obj / .stl / .ply / .vtk / .3mf / .step / .stp / .svg / .dxf,
// baking evaluated geometry cleanly onto the Instance's cached mesh without mutating sourceGuid!
// =============================================================================

class FileInstanceManager {
public:
    void clear() { cache_.clear(); }
    void pruneDeadMeshSlots(std::span<const u8> aliveSlotMask) {
        std::erase_if(cache_, [&](const auto& kv) {
            const u32 mi = kv.second.meshIndex;
            return mi != kInvalidU32 && (mi >= aliveSlotMask.size() || aliveSlotMask[mi] == 0u);
        });
    }
    const std::filesystem::path& rootScenePath() const { return rootScenePath_; }
    void setRootScenePath(std::filesystem::path p) { rootScenePath_ = std::move(p); }

    struct SyncedPartInfo {
        Guid128     guid{};
        std::string name;
        std::string file;
        std::string version;
        u64         revision = 1u;
    };

    // Resolves any uncached or modified External File Instances in `scene`.
    // If `forceReload` is true, reloads all external files even if content signature is unchanged,
    // while `outChangedParts` reports ONLY files whose content or transitive resources
    // actually changed (or were newly loaded). Canonical aliases share one load per call.
    // Returns true if at least one mesh was created or updated (filling `outChangedMeshes`).
    bool syncExternalInstances(SceneStore& scene,
                               std::vector<CanonicalMesh>& meshes,
                               JobSystem& jobs,
                               const std::filesystem::path& sceneBaseDir,
                               bool forceReload,
                               std::vector<u32>& outChangedMeshes,
                               std::string* outStatus = nullptr,
                               std::vector<SyncedPartInfo>* outChangedParts = nullptr);

    FileUpdate refresh(SceneStore& scene, std::vector<CanonicalMesh>& meshes, JobSystem& jobs, bool verify);

    bool makeInstancesEditable(SceneStore& scene, std::vector<CanonicalMesh>& meshes, JobSystem& jobs,
                               const std::filesystem::path& sceneBaseDir, std::span<const EntityId> ids,
                               std::string& error);

    // Recursively localizes an external FileInstance into real editable child entities,
    // materials, textures and parameters under a Group in ONE Undo transaction (BUG-C003).
    bool localizeFileInstance(SceneStore& scene,
                              std::vector<CanonicalMesh>& meshes,
                              JobSystem& jobs,
                              const std::filesystem::path& sceneBaseDir,
                              EntityId instanceId,
                              bool recordUndo,
                              std::vector<EntityId>& outCreated,
                              std::string* outError = nullptr);

    // Project-file & linked-part observable change cursor / bounded wait (BUG-C002).
    void noteRootDocumentEvent(const std::filesystem::path& rootPath,
                               const std::string& kind,
                               const SceneStore& scene);
    u64  pollProjectChanges(const SceneStore& scene, const std::filesystem::path& rootPath);
    u64  latestWatchCursor() const { return watchCursor_; }
    bool isRootExternalDirty() const { return rootExternalDirty_; }
    bool isLocalDirty(const SceneStore& scene) const;
    void refreshLocalSavedRev(const SceneStore& scene);
    void clearModifiedPartsAfterSync(const SceneStore& scene, const std::filesystem::path& rootPath);
    const std::string& rootBaseSignature() const { return rootBaseSignature_; }
    const std::string& rootDiskSignature() const { return rootDiskSignature_; }
    hash::FrameValue projectChanges(const SceneStore& scene, const std::filesystem::path& rootPath,
                                    size_t offset = 0, size_t limit = SIZE_MAX,
                                    std::optional<u64> requestedCursor = std::nullopt);
    hash::FrameValue waitForProjectChange(const SceneStore& scene, const std::filesystem::path& rootPath,
                                          u64 afterCursor, u64 timeoutMs);

private:
    struct CachedFileEntry {
        std::filesystem::path           resolvedPath;
        // Accepted dependency graph, including this file, nested links and companion
        // resources. Failed refreshes retain it together with the last complete mesh.
        std::vector<std::filesystem::path> dependencyPaths;
        std::string                     contentSignature;
        u64                             revision     = 0u;
        u32                             meshIndex    = kInvalidU32;
        BoundingSphere4f                localSphere{};
    };

    std::string linkedFileSignature(const std::filesystem::path& path) const;

    struct WatchedFileRecord {
        std::filesystem::path           resolvedPath;
        std::string                     displayPath;
        std::string                     signature;
        u64                             revision = 1u;
        bool                            modified = false;
        EntityId                        entityId = EntityId::invalid();
        Guid128                         guid{};
    };

    struct ProjectChangeEvent {
        u64         cursor = 0u;
        std::string kind;
        std::string file;
        std::string previousVersion;
        std::string version;
        std::vector<std::string> changedAddresses;
        size_t bytes() const {
            size_t n = sizeof(*this) + kind.capacity() + file.capacity() + previousVersion.capacity() + version.capacity();
            for (const auto& a : changedAddresses) n += sizeof(a) + a.capacity();
            return n;
        }
    };

    std::unordered_map<std::string, CachedFileEntry>   cache_;
    std::filesystem::path                              rootScenePath_;
    u64                                                watchCursor_ = 0u;
    std::string                                        rootWatchPath_;
    std::string                                        rootBaseSignature_;
    std::string                                        rootDiskSignature_;
    bool                                               rootExternalDirty_ = false;
    u64                                                rootSavedLocalRev_ = 0u;
    bool                                               hasRootSavedRev_   = false;
    std::unordered_map<std::string, WatchedFileRecord> watchedParts_;
    std::deque<ProjectChangeEvent> changeHistory_;
    size_t changeBytes_ = 0;
    void remember(ProjectChangeEvent&& event);
};

struct FileUpdate {
    std::vector<FileInstanceManager::SyncedPartInfo> parts;
    std::vector<u32> meshes;
    std::string message;
    bool published = false;
};

} // namespace frame::io
