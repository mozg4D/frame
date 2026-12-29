#pragma once

#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "io/mesh_io.hpp"
#include "scene/scene_store.hpp"

#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace frame::io {

struct ParsedGltfScene;

// For morph.importSkeleton the selected clip, target and timing are explicit.
// An invalid target requests a new mesh in the same atomic glTF import.
struct GltfSkeletonImport {
    EntityId target = EntityId::invalid();
    size_t skinIndex = 0, animationIndex = 0;
    bool clearExisting = false;
    morph_math::SkeletonSampling timing;
    std::vector<f64> times;
    std::vector<f64> frames;
    size_t firstPose = 0;
};

bool importSkeleton(const ParsedGltfScene& data, const std::string& fallbackName,
                    SceneStore& scene, std::vector<CanonicalMesh>& meshes, JobSystem& jobs,
                    GltfSkeletonImport& request, std::string* error);

// Binary glTF 2.0 (.glb) Importer & Exporter (WASM-clean, zero external JSON/glTF dependencies).
// Frame contract: glTF coordinates are meters, right-handed Y-up, NO axis swap!
bool importGlbBytes(std::span<const u8> bytes,
                    const std::string& fallbackName,
                    SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes,
                    JobSystem& jobs,
                    MeshImportResult& outResult,
                    bool merge = false,
                    std::string* outError = nullptr);

bool loadGlbFile(const std::filesystem::path& path,
                 SceneStore& scene,
                 std::vector<CanonicalMesh>& meshes,
                 JobSystem& jobs,
                 MeshImportResult& outResult,
                 bool merge = false,
                 std::string* outError = nullptr);

struct GltfImageSource {
    std::function<bool(const TextureAssetRecord&, std::vector<u8>&, u32&, u32&)> decode;
    std::function<bool(const Guid128&)> hasAlpha;
};

bool exportSceneToGlbBytes(const SceneStore& scene,
                           std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, const GltfImageSource& source = {}, std::string* error = nullptr);

bool saveGlbFile(const std::filesystem::path& path,
                 const SceneStore& scene,
                 std::span<const CanonicalMesh> meshes,
                 std::string* outError = nullptr, const GltfImageSource& source = {});

} // namespace frame::io
