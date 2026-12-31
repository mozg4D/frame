#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/cad_generators.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/spline_patch.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace frame::spline_generators {

enum class GeneratorKind : u8 {
    SplinePatch = 0,
    Extrude     = 1,
    Lathe       = 2,
    Sweep       = 3,
};

struct ExtrudeGenOptions {
    f64  offset         = 0.0;
    f64  startFillet    = 0.0;
    f64  endFillet      = 0.0;
    bool startRound     = false;
    bool endRound       = false;
    bool startCap       = true;
    bool endCap         = true;
};

struct LatheGenOptions {
    f64   angleDeg = 360.0;
    bool  hasAxis  = false;
    Mat4d axis     = Mat4d::identity(); // Column-major 4x4 in mm
};

struct SweepGenOptions {
    bool parallelMovement = false; // false = 'tangent', true = 'parallel'
};

struct GeneratorParams {
    GeneratorKind     kind = GeneratorKind::Extrude;
    ExtrudeGenOptions extrude{};
    LatheGenOptions   lathe{};
    SweepGenOptions   sweep{};
    bool              direct = false; // Request direct planar extrusion fast path if eligible
    bool              resolvePatch = false;
};

// Native scene-metre wrapper parameters (converted x1000 internally for mm parity).
struct CageGenerator {
    SplineShapeType   type = SplineShapeType::Extrude;
    cad::ExtrudeParams extrude{};
    cad::LatheParams   lathe{};
    cad::SweepParams   sweep{};
    Mat4d              latheAxis = Mat4d::identity();
};

enum class SurfaceKindTag : u8 {
    General     = 0,
    Planar      = 1,
    Quad        = 2,
    Translation = 3,
    Ruled       = 4,
};

struct GeneratedQuadDescriptor {
    u8   mode = 0; // 0 = translation, 1 = ruled
    u8   base = 0;
    bool hasW = false;
    std::array<f64, 4> w{};
    bool flat = false;
};

struct GeneratedFace {
    std::string id; // Numeric string for single source, "source:i:j" for merged independent sources
    bool        planar = false;
    bool        hasArea = false;
    bool        omitArea = false;
    u32         sides = 0;
    f64         area = 0;
    std::vector<std::vector<SplineCellEdgeRef>> loops; // Indices into output cage.segments
    SurfaceKindTag surfaceKind = SurfaceKindTag::General;
    bool        generated = false;
    u8          gridKind = 0; // 0 = none, 1 = sweep, 2 = lathe
    bool        hasQuad = false;
    GeneratedQuadDescriptor quad{};
};

struct GeneratedCellPlan {
    bool        present = false;
    bool        sourceClosed = false;
    std::string status; // "closed-candidate", "surface-open", or "" for merged
    std::vector<GeneratedFace> fills;
    std::vector<u32> boundaryEdges;
    std::vector<u32> unusedEdges;
    std::vector<u32> unresolvedBoundary;

    // Diagnostics
    std::string generatedFamily; // "extrude", "lathe", "sweep", or ""
    u32         generatedCells = 0;
    u32         constructionSources = 0;
    u32         independentSources = 1;
    bool        hasSweepRows = false;
    u32         sweepRows = 0;
    bool        hasForcedSelection = false;
    bool        forcedSelection = true;
    std::string planarRule;
    bool        hasGeometricIntersectionCheck = false;
    bool        geometricIntersectionCheck = false;
    std::vector<std::pair<std::string, u32>> knownSurfaceKinds;
};

struct ExtrusionPlan {
    std::vector<f64> positions; // Flat xyz in mm
    std::vector<u8>  isCornerVertex; // 1 = authored spline vertex, 0 = interior curve sample
    std::vector<u8>  isHardCornerVertex; // 1 = non-collinear tangent kink, 0 = smooth C1/G1 or interior sample
    std::vector<u32> indices;   // Triplet indices into positions/3
    std::vector<u32> walls;     // Edge pairs (a, b) into positions/3
    Vec3d            normal{0.0, 0.0, 1.0};
    std::vector<u32> ends;      // Degree-1 vertex indices in source profile
    std::vector<std::array<u32, 2>> ranges; // [startTri, triCount]
    u32              cells = 0;
    u32              token = 0;
    size_t           byteSize = 0;
};

struct DirectExtrusionSurface {
    std::vector<f32> vertices; // Flat xyz (bottom verts followed by top verts)
    std::vector<u32> indices;
    std::vector<u8>  triEdgeFlags; // Per-triangle 3-bit cage seam mask (bit0=bc, bit1=ca, bit2=ab)
    std::vector<u32> patchHardEdges; // Sorted unique hard logical edge pairs [lo0,hi0,...]
    Vec3f            boundsMin{};
    Vec3f            boundsMax{};
    u32              cells = 0;
    u32              vertexCount = 0;
    u32              triCount = 0;
    bool             profileReused = false;
    bool             hasLocalOrigin = false;
    Vec3d            localOriginMm{0.0, 0.0, 0.0};
    f64              buildMs = 0.0;
    u32              independentSources = 1;
};

struct DirectExtrusionResult {
    bool                   ok = false;
    SplineCageData         cage;
    std::vector<SplineCageData> sources;
    DirectExtrusionSurface surface;
    ExtrusionPlan          plan; // Single-source plan for caching (if !reused)
    bool                   hasNewPlan = false;
    u32                    profileToken = 0;
    Vec3d                  delta{};
    std::vector<f64>       parameters; // Populated by buildOrderedExtrusion
};

struct GeneratorOutput {
    SplineCageData              cage;
    bool                        hasSources = false;
    std::vector<SplineCageData> sources;
    GeneratedCellPlan           resolved;

    bool                   hasDirect = false;
    DirectExtrusionSurface directSurface;
    u32                    profileToken = 0;
    bool                   hasNewPlan = false;
    ExtrusionPlan          newPlan;
};

// Shared cage helpers (matching index.html frame-spline-kernel).
struct FittedPlane {
    Vec3d origin{};
    Vec3d normal{0.0, 0.0, 1.0};
    Vec3d u{1.0, 0.0, 0.0};
    Vec3d v{0.0, 1.0, 0.0};
    f64   maxError = 0.0;
    f64   tolerance = 0.0;
    bool  planar = false;
};

FittedPlane fitPlaneNe(std::span<const Vec3d> points);
Vec3d profileNormal(const SplineCageData& cage);
void stripStraightHandles(SplineCageData& cage);
bool validateSplineCage(const SplineCageData& cage, std::string* outError = nullptr);
SplineCageData mergeSplineCages(std::span<const SplineCageData> parts);

// Editable connections retain authored IDs wherever possible. Generated
// sources use stable prefixes instead. Both remap the same indexed cage.
class CageConnection {
public:
    void append(SplineCageData& dst, const SplineCageData& src, const Mat4d& relative);

private:
    std::unordered_set<std::string> vertexIds_, segmentIds_, sequenceIds_;
    u32 nextId_ = 1;
};
bool classifySurfaceCell(const SplineCageData& cage,
                         const std::vector<std::vector<SplineCellEdgeRef>>& loops,
                         bool planar,
                         GeneratedQuadDescriptor& outQuad);

// Generator entry points (all coordinates & parameters in mm, matching PWA kernel).
bool buildExtrusionSurfaceFromPlan(const ExtrusionPlan& plan,
                                   f64 offset,
                                   bool startCap,
                                   bool endCap,
                                   bool reused,
                                   DirectExtrusionSurface& outSurface);

bool buildPlanarExtrusion(const SplineCageData& profile,
                          const ExtrudeGenOptions& opts,
                          const ExtrusionPlan* cachedPlan,
                          DirectExtrusionResult& out,
                          std::string* outError = nullptr);

bool buildOrderedExtrusion(const SplineCageData& profile,
                           const ExtrudeGenOptions& opts,
                           DirectExtrusionResult& out,
                           std::string* outError = nullptr);

bool generateSplineCage(const GeneratorParams& params,
                        std::span<const SplineCageData> inputs,
                        GeneratorOutput& out,
                        std::string* outError = nullptr,
                        const std::vector<const ExtrusionPlan*>* cachedPlans = nullptr);

// Scene-metre wrapper matching former cad::buildPwaCage() (scales inputs x1000, outputs x0.001).
// Populates outCageMeters with transient sourceCells metadata (gridKind/hasPlanar/planar).
// If outPlanarMeters is non-null and direct planar extrusion applies, populates outPlanarMeters instead.
bool buildGeneratorCageMeters(const CageGenerator& generator,
                              std::span<const SplineCageData> inputsMeters,
                              SplineCageData& outCageMeters,
                              std::string* outError = nullptr,
                              CanonicalMesh* outPlanarMeters = nullptr);

} // namespace frame::spline_generators
