#pragma once

#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "scene/scene_store.hpp"

#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace frame::io {

// Scoped IDs for reproducible format-to-HASH conversion. Outside a scope the
// ordinary SceneStore ID allocator remains authoritative. No input is retained.
class ScopedImportIdentity {
public:
    ScopedImportIdentity(u32 format, std::span<const u8> source);
    ~ScopedImportIdentity();
    ScopedImportIdentity(const ScopedImportIdentity&) = delete;
    ScopedImportIdentity& operator=(const ScopedImportIdentity&) = delete;
    ScopedImportIdentity(ScopedImportIdentity&&) = delete;
    ScopedImportIdentity& operator=(ScopedImportIdentity&&) = delete;
private:
    ScopedImportIdentity* previous_ = nullptr;
    u64 hashA_ = 0, hashB_ = 0, ordinal_ = 0;
    friend Guid128 nextImportGuid();
};
Guid128 nextImportGuid();

// Float32 positions can still overflow derived normals or bounding spheres.
// Validate generated metrics before publishing an imported mesh.
bool finiteImportMeshMetrics(const CanonicalMesh& mesh);

struct MeshImportResult {
    u32                   importedEntities  = 0;
    u32                   importedMeshes    = 0;
    u32                   importedMaterials = 0;
    u32                   importedAssets    = 0;
    std::vector<EntityId> rootEntities;
    Aabb3f                worldBounds{};
};

// =============================================================================
// STL (Binary & ASCII) — Frame contract: Z-up <-> Y-up, exact vertex weld, 44° crease normals
// =============================================================================

// Both entry points decode into caller-owned staging vectors. Discard them on
// failure. Scene import requires complete files, web preview accepts partial ASCII.
enum class StlPolicy { CompleteFile, WebImport };
bool decodeStlGeometry(std::span<const u8> bytes, f64 mmToSceneScale, StlPolicy policy,
                       std::vector<Vec3f>& positions, std::vector<u32>& indices, std::string* outError);

bool importStlBytes(std::span<const u8> bytes,
                    const std::string& meshName,
                    SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes,
                    JobSystem& jobs,
                    MeshImportResult& outResult,
                    bool merge = false,
                    f64 mmToSceneScale = 0.001,
                    std::string* outError = nullptr);

bool loadStlFile(const std::filesystem::path& path,
                 SceneStore& scene,
                 std::vector<CanonicalMesh>& meshes,
                 JobSystem& jobs,
                 MeshImportResult& outResult,
                 bool merge = false,
                 f64 mmToSceneScale = 0.001,
                 std::string* outError = nullptr);

// Empty indices mean consecutive corners. Each 50-byte record is in millimetres, Z-up.
bool writeStlTriangles(std::span<const Vec3f> positions, std::span<const u32> indices,
                       const Mat4d& world, f64 sceneToMmScale, std::span<u8> records);

bool exportSceneToStlBytes(const SceneStore& scene,
                           std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes,
                           f64 sceneToMmScale = 1000.0);

bool saveStlFile(const std::filesystem::path& path,
                 const SceneStore& scene,
                 std::span<const CanonicalMesh> meshes,
                 f64 sceneToMmScale = 1000.0,
                 std::string* outError = nullptr);

// =============================================================================
// Wavefront OBJ (+ optional .mtl) — Frame contract: mm units, no axis swap, multi-group + K.faces
// =============================================================================

struct ParsedMtlMaterial {
    std::string name;
    f64 h = 0.0, s = 0.0, l = 50.0;
    f64 rough = 50.0, metal = 0.0, emm = 0.0, opac = 0.0, ior = 1.5;
    u8  alphaMode = 1u; // 1 = opaque, 3 = blend
    std::array<std::string, kMapSlotCount> mapPaths{};
};

void parseMtlText(std::string_view text, std::vector<ParsedMtlMaterial>& out);

bool importObjBytes(std::span<const u8> bytes,
                    const std::string& baseName,
                    const std::filesystem::path& searchDir,
                    SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes,
                    JobSystem& jobs,
                    MeshImportResult& outResult,
                    bool merge = false,
                    f64 mmToSceneScale = 0.001,
                    std::string* outError = nullptr);

bool loadObjFile(const std::filesystem::path& path,
                 SceneStore& scene,
                 std::vector<CanonicalMesh>& meshes,
                 JobSystem& jobs,
                 MeshImportResult& outResult,
                 bool merge = false,
                 f64 mmToSceneScale = 0.001,
                 std::string* outError = nullptr);

bool exportSceneToObjText(const SceneStore& scene,
                          std::span<const CanonicalMesh> meshes,
                          std::string& outObjText,
                          std::string* outMtlText = nullptr,
                          const std::string& mtlFileName = "",
                          f64 sceneToMmScale = 1000.0);

bool saveObjFile(const std::filesystem::path& path,
                 const SceneStore& scene,
                 std::span<const CanonicalMesh> meshes,
                 f64 sceneToMmScale = 1000.0,
                 std::string* outError = nullptr);

} // namespace frame::io
