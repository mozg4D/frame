#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include <optional>

namespace frame { struct SplineCageData; }

namespace frame::uv_tools {

// One entry per cell. Keys and ordered corners travel together so the web
// adapter need not reconstruct either topology or a second UV array.
struct ProjectedLoop {
    std::string key;
    std::vector<Vec2d> uv;
};
using ProjectedPatch = std::vector<ProjectedLoop>;
bool projectMeshUv(std::span<const Vec3f> positions, std::span<const u32> indices,
                   std::span<const Vec2f> uv, bool perCorner, Vec3d origin,
                   std::span<const SplineCageData> patches, std::vector<ProjectedPatch>& out);

// Regenerated CAD surfaces keep their physical 1 m box mapping.
bool projectUvBox(CanonicalMesh& mesh);

// Frame's face-varying authoring methods. A polygon mesh supplies indexed
// Float32 positions. Patch cells supply variable-length Float64 point loops.
enum class UnwrapMethod : u32 { Atlas, Box, Planar, Cylindrical, Spherical, Grid };
struct UvFaces {
    UnwrapMethod method = UnwrapMethod::Atlas;
    u32 axis = 1;
    f64 padding = .01, scale = 1;
    std::span<const Vec3f> positions;
    std::span<const u32> indices;
    std::optional<std::span<const u32>> subset; // Absent selects all. An explicit empty selection writes nothing.
    std::span<const Vec3d> corners;
    std::span<const u32> counts;
};

// Polygon output is always the complete triangle stream. A partial projection
// overwrites only its original face slots. Patch output contains selected loops.
bool projectUvFaces(const UvFaces& faces, std::span<Vec2f> triangles, std::span<Vec2d> cells);

struct LoopStats {
    Vec2d min{}, max{};
    f64 area = 0;
    size_t flipped = 0, outside = 0, islands = 0;
};

// Islands join at matching UV corners regardless of the 3D surface. Polygon
// coordinates can be contiguous or indexed. Optional coverage retains the
// native Float32, non-degenerate triangle area field alongside Float64 uvArea.
bool measureUv(LoopStats& result, std::span<const Vec2f> triangles,
               std::span<const std::span<const Vec2d>> cells, u64 availableBytes,
               std::span<const u32> indices = {}, f32* coverage = nullptr);


// Borrowed UV layout. Mesh corners are indexed on desktop and contiguous
// after a WebGPU readback. Patch counts include empty cells to keep label IDs.
struct UvTemplate {
    u32 width = 1024, height = 1024;
    u32 background = 0xff1f1b19, ink = 0xffd6e25c; // RGBA8, red in low byte
    f64 lineWidth = 0; // 0 uses the viewport-independent default
    bool fill = false, labels = false, patch = false;
    std::span<const Vec2f> points;
    std::span<const u32> indices, counts;
    std::span<const u8> texture;
    u32 textureWidth = 0, textureHeight = 0;
};

bool renderUvTemplate(const UvTemplate& layout, std::vector<u8>& png, u32& elements, u64 availableBytes = SIZE_MAX);

} // namespace frame::uv_tools
