#pragma once

#include "core/job_system.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "io/mesh_io.hpp"
#include "scene/scene_store.hpp"

#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace frame::io {

// The portable decoder owns Part 21, B-rep tessellation and assembly placement.
// The scene adapter installs the typed meshes and occurrence transforms.
bool importStepBytes(std::span<const u8> bytes,
                     const std::string& name,
                     SceneStore& scene,
                     std::vector<CanonicalMesh>& meshes,
                     JobSystem& jobs,
                     MeshImportResult& outResult,
                     bool merge = false,
                     std::string* outError = nullptr);

// Write AP214 analytic, spline and faceted representations in millimetres.
bool exportSceneToStepBytes(const SceneStore& scene,
                            std::span<const CanonicalMesh> meshes,
                            std::vector<u8>& outBytes,
                            f64 sceneToMmScale = 1000.0);

bool saveStepFile(const std::filesystem::path& path,
                  const SceneStore& scene,
                  std::span<const CanonicalMesh> meshes,
                  f64 sceneToMmScale = 1000.0,
                  std::string* outError = nullptr);

} // namespace frame::io
