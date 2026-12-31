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


enum class UvProjectionKind : u8 {
    SmartUnwrap = 0,
    Box,
    PlanarX,
    PlanarY,
    PlanarZ,
    PlanarBestFit,
    Cylindrical,
    Spherical,
};

inline const char* uvProjectionLabel(UvProjectionKind k) {
    switch (k) {
    case UvProjectionKind::SmartUnwrap:   return "Smart";
    case UvProjectionKind::Box:           return "Box";
    case UvProjectionKind::PlanarX:       return "PlanX";
    case UvProjectionKind::PlanarY:       return "PlanY";
    case UvProjectionKind::PlanarZ:       return "PlanZ";
    case UvProjectionKind::PlanarBestFit: return "Planar";
    case UvProjectionKind::Cylindrical:   return "Cyl";
    case UvProjectionKind::Spherical:     return "Sph";
    }
    return "Smart";
}

struct UvUnwrapParams {
    f32  angleLimitDeg    = 62.0f; // Chart segmentation crease limit
    f32  islandMargin     = 0.012f; // Normalized [0..1] padding between packed islands
    bool normalizeDensity = true;
};

struct UvTransformParams {
    Vec2f offset{0.0f, 0.0f};
    Vec2f scale{1.0f, 1.0f};
    f32   rotationDeg = 0.0f;
    bool  flipU       = false;
    bool  flipV       = false;
};

struct UvDiagnostics {
    u32   triCount        = 0;
    u32   islandCount     = 0;
    u32   flippedTris     = 0;
    u32   degenerateTris  = 0;
    f32   uvCoverage      = 0.0f; // Total positive UV triangle area inside [0,1]^2
    f32   avgTexelDensity = 0.0f; // sqrt(uvArea / worldArea)
    Vec2f uvMin{0.0f, 0.0f};
    Vec2f uvMax{1.0f, 1.0f};
    bool  hasAuthoredUv   = false;
};

// Frame 1000mm (1.0m) physical cubic/box UV projection (splits UV seams cleanly with 44° creases)
bool projectUvBox(CanonicalMesh& mesh, f32 cubeSize = 1.0f);

// Planar projection along axis (0=X, 1=Y, 2=Z, 3=Area-Weighted Best Fit) normalized to [0.02..0.98]
bool projectUvPlanar(CanonicalMesh& mesh, u8 axisOrBestFit = 3);

// Cylindrical / Spherical projections around axis (0=X, 1=Y, 2=Z) with automatic wrap-seam repair
bool projectUvCylindrical(CanonicalMesh& mesh, u8 axis = 1);
bool projectUvSpherical(CanonicalMesh& mesh, u8 axis = 1);

// Angle-based Smart UV Unwrap + Minimum-Area Island Orientation + Zero-Overlap Shelf Packing into [0,1]^2
bool unwrapUvSmart(CanonicalMesh& mesh, const UvUnwrapParams& params = {});

// Dispatches any UvProjectionKind uniformly
bool applyUvProjection(CanonicalMesh& mesh, UvProjectionKind kind, const UvUnwrapParams& unwrapParams = {});

// Offset / scale / rotate / flip existing authored UVs
bool transformUv(CanonicalMesh& mesh, const UvTransformParams& params);

// Computes UV island count, flipped/degenerate tris, coverage and texel density
UvDiagnostics computeUvDiagnostics(const CanonicalMesh& mesh);

// Interactive UV Editor support: island segmentation, point picking, selection transform & re-pack!
struct UvIslandInfo {
    std::vector<u32> vertices; // Unique vertex indices in mesh.uvs
    std::vector<u32> tris;     // Triangle indices belonging to this UV island
    Vec2f            uvMin{};
    Vec2f            uvMax{};
    Vec2f            centroid{};
};

std::vector<UvIslandInfo> computeUvIslands(const CanonicalMesh& mesh);

// Returns index into `islands` containing UV point `uv` (exact triangle hit or nearest within tolUv), or kInvalidU32
u32 pickUvIsland(const CanonicalMesh& mesh,
                 std::span<const UvIslandInfo> islands,
                 Vec2f uv,
                 f32 tolUv = 0.03f);

// Transforms UV vertices belonging to `vertIndices` (or all UVs if empty) around their selection centroid!
bool transformUvSelection(CanonicalMesh& mesh,
                          std::span<const u32> vertIndices,
                          const UvTransformParams& params);

// Re-packs existing UV islands tightly into [0,1]^2 preserving their shapes & relative texel density!
bool packUvIslands(CanonicalMesh& mesh, f32 margin = 0.012f);

// Applies a local 1000mm (1.0m) Cubic UV Projection matrix (`K::projection` 12-Float64 contract) to mesh UVs
// and persists `mesh.uvProjectionMatrix` + `mesh.hasCustomUvProjection = true` (reflected live in VisBuf & DXR!).
bool applyCubicBoxProjection(CanonicalMesh& mesh, const Mat4d& localBoxMatrix);

// Frame's face-varying authoring methods. A polygon mesh supplies indexed
// Float32 positions. Patch cells supply variable-length Float64 point loops.
enum class UnwrapMethod : u32 { Atlas, Box, Planar, Cylindrical, Spherical, Grid };
struct UvFaces {
    UnwrapMethod method = UnwrapMethod::Atlas;
    u32 axis = 1;
    f64 padding = .01, scale = 1;
    std::span<const Vec3f> positions;
    std::span<const u32> indices, subset;
    std::span<const Vec3d> corners;
    std::span<const u32> counts;
};

bool projectUvFaces(const UvFaces& faces, std::span<Vec2f> triangles, std::span<Vec2d> cells);

struct LoopStats {
    Vec2d min{}, max{};
    f64 area = 0;
    size_t flipped = 0, outside = 0, islands = 0;
};

bool measureUv(LoopStats& result, std::span<const Vec2f> triangles,
               std::span<const std::span<const Vec2d>> cells, u64 availableBytes);
bool transformUvPoints(std::span<Vec2d> points, Vec2d scale, Vec2d translate, f64 degrees,
                       std::optional<Vec2d> pivot, bool normalize, f64 padding);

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

bool renderUvTemplateRgba(const CanonicalMesh& mesh,
                          u32 width,
                          u32 height,
                          std::vector<u8>& outRgba,
                          bool transparentBg = false);

} // namespace frame::uv_tools
