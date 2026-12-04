#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"

namespace frame::uv_tools {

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

// Renders crisp UV wireframe layout template into RGBA8 pixel buffer (suitable for PNG export / uv.renderTemplate)
bool renderUvTemplateRgba(const CanonicalMesh& mesh,
                          u32 width,
                          u32 height,
                          std::vector<u8>& outRgba,
                          bool transparentBg = false);

} // namespace frame::uv_tools
