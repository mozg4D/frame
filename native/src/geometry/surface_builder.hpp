#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/cage_resolver.hpp"
#include "geometry/spline_patch.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace frame::fast_patch { struct CadRefinement; }
namespace frame::surface_recognition { struct SurfaceCheck; }

namespace frame::surface_builder {

constexpr bool supportedSideCount(std::size_t n) { return n >= 2 && n <= 5; }

struct CubicEdge {
    std::array<Vec3d, 4> cp{};
};

struct ArcMapEntry {
    f64 t = 0.0;
    f64 bezierT = 0.0;
};

struct SurfacePatchOptions {
    bool fastPatch = false; // Match the 16-step compute ribbon tables.
};

struct SlerpPrep {
    u8 mode = 0u; // 0 = near-parallel lerp, 1 = standard slerp, 2 = antiparallel half-turn
    Vec3d a{};
    Vec3d b{};
    f64 ang = 0.0;
    f64 invSin = 0.0;
    Vec3d fallbackAxis{};
};

struct EdgeRMF {
    CubicEdge rawCurve;
    bool flipped = false;
    u32 steps = 64u;
    std::vector<f64> R;   // 3 * (steps + 1)
    std::vector<f64> cum; // steps + 1
    f64 totalLen = 1.0;

    void queryInto(f64 t, f64 out10[10]) const;
};

struct EdgeCrossField {
    EdgeRMF rmf;
    f64 g0 = 0.0;
    f64 g1 = 0.0;
    f64 phi0 = 0.0;
    f64 dPhi = 0.0;
    f64 wWorld = 0.0;
    SlerpPrep wSlerp{};
    bool useCot = false;
    f64 c0s1 = 0.0;
    f64 c1s0 = 0.0;
    f64 s01 = 0.0;

    void evalDirInto(f64 t, f64 out10[10]) const;
};

struct PatchSideData {
    Vec3d d0Vec{};
    Vec3d d1Vec{};
    bool d0HasLen = false;
    bool d1HasLen = false;
    Vec3d d0Dir{};
    Vec3d d1Dir{};
    EdgeCrossField crossField;
    f64 len = 0.0;
};

struct TriRibbonData {
    Vec3d oppV{};
    f64 tau0 = 1.0;
    f64 tau1 = 1.0;
    f64 dtau = 0.0;
    f64 atau0 = 1.0;
    f64 atau1 = 1.0;
    f64 datau = 0.0;
    SlerpPrep arrSlerp{};
};

struct PentRibbonData {
    std::array<f64, 15> ptsFlat{};
    std::array<f64, 15> dirsFlat{};
    f64 tau0 = 1.0;
    f64 dtau = 0.0;
    f64 atau0 = 1.0;
    f64 datau = 0.0;
};

struct SurfacePatch {
    u32 n = 0u;
    bool fastPatch = false;
    std::vector<CubicEdge> edges;
    bool quadTranslation = false;
    bool hasQuadRuled = false;
    u32 quadRuledBase = 0u;
    std::array<f64, 4> quadRuledW{0.0, 0.0, 1.0, 1.0};
    std::vector<std::vector<ArcMapEntry>> arcMaps;
    std::vector<PatchSideData> sides;

    // n == 4
    f64 Lu = 0.0;
    f64 Lv = 0.0;
    std::array<std::array<f64, 2>, 4> quadTaus{};

    // n == 3
    std::array<TriRibbonData, 3> triData{};
    i32 smoothApex = -1;
    f64 apexBlend = 0.0;
    u32 oppSide = 0u;
    u32 oppSide1 = 1u;

    // n == 5
    std::array<std::array<f64, 3>, 5> pentLines{};
    std::array<PentRibbonData, 5> pentData{};
    f64 alphaH = 0.0;

    static bool make(const std::vector<CubicEdge>& rawIn,
                     const SurfacePatchOptions& options,
                     SurfacePatch& out,
                     std::string* outError = nullptr);

    void evaluateInto(f64 u, f64 v, f64 out3[3]) const;
    Vec3d evaluate(f64 u, f64 v) const;

    f64 mapArcToBez(u32 k, f64 u) const;
    void quadRibbonInto(u32 sideA, u32 sideB, bool flipAxis, f64 p, f64 rib[12]) const;
    f64 triRibbonInto(u32 k, f64 sArc, f64 rib[12]) const;
    void digonRibbonInto(f64 u, f64 rib[12]) const;
    void pentRibbonInto(u32 k, f64 sArc, f64 rib[12]) const;
};

Vec3d cubicEdgePoint(const CubicEdge& c, f64 t);

struct EdgeSamplePoint {
    f64 t = 0.0;
    Vec3d p{};
    bool precisionLimited = false;
};

struct SurfaceCellBuildInput {
    std::vector<CubicEdge> edges;
    std::vector<std::span<const EdgeSamplePoint>> samples;
    i32 angleMax = 8;
};

struct SurfaceCellBuildOutput {
    std::vector<f64> positions; // 3 * V
    std::vector<f64> uv;        // 2 * V
    std::vector<u32> indices;   // 3 * T
    u32 boundaryCount = 0u;
    std::string algorithm;
    std::string method;
    std::string parameterization;
};

bool buildSurfaceCell(const SurfaceCellBuildInput& input,
                      SurfaceCellBuildOutput& out,
                      std::string* outError = nullptr);

struct ClassifiedQuad {
    std::array<std::array<Vec3d, 4>, 4> edges{};
    u8 mode = 0u; // 0 = translation, 1 = ruled / flat
    u8 base = 0u;
    bool hasW = false;
    std::array<f64, 4> w{0.0, 0.0, 1.0, 1.0};
    bool flat = false;
};

// Read the four oriented cubic edges and fill their classification in place.
// Generator predicates use the same compensated norm as JS Math.hypot.
bool classifyQuad(ClassifiedQuad& quad, bool planar, f64 (*norm)(Vec3d) = nullptr);
bool classifySurfaceCell(const SplineCageData& cage,
                         const cage_resolver::ResolvedCell& fill,
                         ClassifiedQuad& out);

struct OrientSurfaceReport {
    u32 boundaryEdges = 0u;
    u32 nonManifoldEdges = 0u;
    u32 windingErrors = 0u;
    u32 degenerate = 0u;
    f64 volume = 0.0;
    u32 components = 0u;
};

struct BuildSplineCellOptions {
    i32 angle = 10;
    // Optional pre-sampled edges keyed by segment index in cage.segments.
    const std::unordered_map<u32, std::vector<EdgeSamplePoint>>* edgeSamples = nullptr;
    fast_patch::CadRefinement* refinement = nullptr;
};

struct SplineCellReport {
    std::string builder;    // "frame-planar" or "surface-builder-r12"
    std::string version;    // "2.0.0-rmf-hybrid" when surface-builder-r12
    std::string algorithm;  // "planar-two-triangles", "planar-even-odd", "quad-rmf-hybrid", ...
    std::string method;
    std::string parameterization;
    std::string qualityStage;
    u32 sides = 0u;
    u32 loops = 0u;
    u32 holes = 0u;
    u32 boundary = 0u;
    u32 interior = 0u;
    u32 triangles = 0u;
    u32 preservedCollinearSamples = 0u;
    u32 boundaryChordSplits = 0u;
    i32 angleMax = 10;
    i32 probeBudget = 64;
    u32 probes = 0u;
    bool boundaryPrecisionLimited = false;
    bool limited = false;
    bool underresolved = false;
    bool qualityGuaranteed = false;
};

struct BuiltSplineCell {
    std::vector<f64> positions; // 3 * V
    std::vector<u32> indices;   // 3 * T
    // Canonical boundary key -> local vertex index pairs (in insertion order).
    std::vector<std::pair<std::string, u32>> boundary;
    SplineCellReport report;
};

bool buildSplineCell(const SplineCageData& cage,
                     const cage_resolver::ResolvedCell& fill,
                     const BuildSplineCellOptions& options,
                     BuiltSplineCell& out,
                     std::string* outError = nullptr);

struct BuiltSplineSurface {
    std::vector<f32> positions; // 3 * V
    std::vector<u32> indices;   // 3 * T
    cage_resolver::ResolveResult cells;
    OrientSurfaceReport meshValidation;
    std::vector<SplineCellReport> fillReports;
    u32 boundarySamples = 0u;
    u32 interiorVertices = 0u;
    u32 triangles = 0u;
    u32 loops = 0u;
};

bool buildSplineSurfaceFull(const SplineCageData& cage,
                            i32 angle,
                            const cage_resolver::ResolveResult* preResolved,
                            const std::unordered_map<u32, std::vector<EdgeSamplePoint>>* edgeSamples,
                            BuiltSplineSurface& out,
                            std::string* outError = nullptr,
                            const surface_recognition::SurfaceCheck* preflight = nullptr);

} // namespace frame::surface_builder
