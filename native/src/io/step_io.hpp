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

// =============================================================================
// Native ISO 10303-21 STEP (.step / .stp) AP203/AP214/AP242 B-Rep Importer
// 100% portable C++23 (WASM-clean, ZERO external dependencies!)
// Supports:
// - Physical length units (SI_UNIT mm/cm/m, CONVERSION_BASED_UNIT inch -> meters)
// - MANIFOLD_SOLID_BREP, CLOSED_SHELL, OPEN_SHELL, ADVANCED_FACE, FACE_OUTER_BOUND, FACE_BOUND
// - Curves: LINE, CIRCLE, ELLIPSE, B_SPLINE_CURVE_WITH_KNOTS / RATIONAL_B_SPLINE_CURVE (Cox-de Boor!)
// - Surfaces: PLANE (with inner hole bridging & ear-clipping), CYLINDRICAL_SURFACE,
//   CONICAL_SURFACE, SPHERICAL_SURFACE, TOROIDAL_SURFACE, B_SPLINE_SURFACE_WITH_KNOTS / NURBS
// - AP242 TESSELLATED_SHELL / TRIANGULATED_FACE
// - Exact 44° crease normals & logical vertex welding
// =============================================================================

bool importStepBytes(std::span<const u8> bytes,
                     const std::string& name,
                     SceneStore& scene,
                     std::vector<CanonicalMesh>& meshes,
                     JobSystem& jobs,
                     MeshImportResult& outResult,
                     bool merge = false,
                     std::string* outError = nullptr);

bool importStepFile(const std::filesystem::path& path,
                    SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes,
                    JobSystem& jobs,
                    MeshImportResult& outResult,
                    bool merge = false,
                    std::string* outError = nullptr);

// Native ISO 10303-21 STEP AP214 Faceted B-Rep Exporter (physical millimeters, round-trips with importStepBytes!)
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
