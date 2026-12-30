#pragma once

#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "io/gltf_io.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace frame::io {

// =============================================================================
// Extended Industry 3D & Vector CAD I/O (100% WASM-clean, ZERO external deps!)
// Covers remaining Frame Core formats: PLY, VTK, 3MF, SVG (-> editable Spline),
// DXF (-> editable Spline/Mesh), and .gltf JSON (+ external/data-URI .bin + Skins->Morph!)
// =============================================================================

// Shared streaming indexed-mesh writers for PLY (binary LE, uint indices) and VTK (binary BE).
bool writeIndexedMeshHeader(bool vtk, u64 vertices, u64 triangles, std::vector<u8>& outBytes, std::string* outError = nullptr);
void writeIndexedMeshVtkPolygonsHeader(u32 triangles, std::vector<u8>& outBytes);
bool writeIndexedMeshVertices(bool vtk, std::span<const f32> xyz, const f64* world16OrNull,
                              std::vector<u8>& outBytes, std::string* outError = nullptr);
void writeIndexedMeshFaces(bool vtk, std::span<const u32> indices, u32 baseVertex, bool flipWinding,
                           std::vector<u8>& outBytes);

// PLY (ASCII & Binary little-endian)
bool importPlyBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge = false, f64 mmToSceneScale = 0.001, std::string* outError = nullptr);
bool exportSceneToPlyBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, bool binary = true, f64 sceneToMmScale = 1000.0);

// VTK (Legacy ASCII & Binary POLYDATA: POINTS, POLYGONS, TRIANGLE_STRIPS)
bool importVtkBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge = false, f64 mmToSceneScale = 0.001, std::string* outError = nullptr);
bool exportSceneToVtkBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, f64 sceneToMmScale = 1000.0);

// 3MF (ZIP archive + XML 3D/3dmodel.model with physical unit conversion!)
bool import3mfBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge = false, f64 mmToSceneScale = 0.001, std::string* outError = nullptr);
bool exportSceneTo3mfBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, f64 sceneToMmScale = 1000.0);

// SVG (Outlined cubic Bezier paths/shapes + S/T/A arcs & <g transform> -> editable EntityKind::Spline, plus SVG export!)
bool importSvgBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    JobSystem& jobs, MeshImportResult& outResult,
                    bool merge = false, f64 mmToSceneScale = 0.001, std::string* outError = nullptr);
bool exportSceneToSvgBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, f64 sceneToMmScale = 1000.0);

// DXF (ASCII LINE, LWPOLYLINE+BULGE, CIRCLE, ARC, ELLIPSE, SPLINE, 3DFACE -> Spline / Mesh, plus DXF export!)
bool importDxfBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge = false, f64 mmToSceneScale = 0.001, std::string* outError = nullptr);
bool exportSceneToDxfBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, f64 sceneToMmScale = 1000.0);

// glTF 2.0 (.gltf JSON + data-URI/external .bin) + Skeletal Skin/Animation baking into MorphTag & standalone .gltf export!
bool importGltfJsonFile(const std::filesystem::path& path, SceneStore& scene,
                        std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                        bool merge = false, std::string* outError = nullptr);
bool exportSceneToGltfJsonBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                                std::vector<u8>& outBytes, const GltfImageSource& source = {}, std::string* error = nullptr);

// Packages the matching application source, HASH and required local resources.
// Pass the saved Perspective camera; SceneStore does not own viewport poses.
// Missing source/resources return false, never a partial geometry-only player.
bool exportSceneToHtmlPlayerBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                                  std::vector<u8>& outBytes, const std::string& title = "Frame Scene");
bool exportSceneToHtmlPlayerBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                                  std::vector<u8>& outBytes, const std::string& title,
                                  const ViewportCamera* perspectiveCamera,
                                  std::string* outError = nullptr);
bool exportSceneToHtmlPlayerBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                                  std::vector<u8>& outBytes, const std::string& title,
                                  const ViewportCamera* perspectiveCamera,
                                  const std::filesystem::path& sceneBaseDir,
                                  std::string* outError = nullptr);

// With an in-memory payload the path is a label only. Never read sibling resources for it.
bool loadExtraFormatFile(const std::filesystem::path& path, SceneStore& scene,
                         std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                         bool merge = false, f64 mmToSceneScale = 0.001, std::string* outError = nullptr,
                         std::optional<std::span<const u8>> payload = std::nullopt);
bool saveExtraFormatFile(const std::filesystem::path& path, const SceneStore& scene,
                         std::span<const CanonicalMesh> meshes, f64 sceneToMmScale = 1000.0,
                         std::string* outError = nullptr, const GltfImageSource& source = {});

} // namespace frame::io
