#pragma once

#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "io/mesh_io.hpp"
#include "scene/scene_store.hpp"

#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace frame::io {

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

bool exportSceneToGlbBytes(const SceneStore& scene,
                           std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes);

bool saveGlbFile(const std::filesystem::path& path,
                 const SceneStore& scene,
                 std::span<const CanonicalMesh> meshes,
                 std::string* outError = nullptr);

} // namespace frame::io
