#pragma once

#include "core/math.hpp"
#include "core/types.hpp"

#include <array>
#include <string>
#include <unordered_map>
#include <vector>

namespace frame::spline_outline {

// Exact 16-point Gauss-Legendre nodes & weights on [0, 1] matching index.html X.gauss.
inline constexpr std::array<std::array<f64, 2>, 16> kGauss16 = {{
    {{0.005299532504175, 0.013576229705877}}, {{0.027712488463384, 0.031126761969324}},
    {{0.067184398806084, 0.047579255841246}}, {{0.122297795822499, 0.062314485627767}},
    {{0.191061877798678, 0.074797994408288}}, {{0.270991611171386, 0.084578259697501}},
    {{0.359198224610371, 0.091301707522462}}, {{0.452493745081181, 0.094725305227534}},
    {{0.547506254918819, 0.094725305227534}}, {{0.640801775389629, 0.091301707522462}},
    {{0.729008388828614, 0.084578259697501}}, {{0.808938122201322, 0.074797994408288}},
    {{0.877702204177501, 0.062314485627767}}, {{0.932815601193916, 0.047579255841246}},
    {{0.972287511536616, 0.031126761969324}}, {{0.994700467495825, 0.013576229705877}},
}};

struct CubicFitSample2D {
    Vec2d p{};
    f64 t = 0.0;
    f64 w = 1.0;
};

struct CubicFitSample3D {
    Vec3d p{};
    f64 t = 0.0;
    f64 w = 1.0;
};

struct CubicFitResult2D {
    std::array<Vec2d, 4> cp{};
    std::array<f64, 2> lengths{};
    f64 maxError = 0.0;
    f64 rmsError = 0.0;
};

struct CubicFitResult3D {
    std::array<Vec3d, 4> cp{};
    std::array<f64, 2> lengths{};
    f64 maxError = 0.0;
    f64 rmsError = 0.0;
};

CubicFitResult2D fitCubic2D(Vec2d p0,
                            Vec2d p3,
                            Vec2d tanA,
                            Vec2d tanB,
                            const std::vector<CubicFitSample2D>& samples,
                            i32 iterations = 6,
                            bool hasSeed = false,
                            std::array<f64, 2> seed = {});

CubicFitResult3D fitCubic3D(Vec3d p0,
                            Vec3d p3,
                            Vec3d tanA,
                            Vec3d tanB,
                            const std::vector<CubicFitSample3D>& samples,
                            i32 iterations = 6,
                            bool hasSeed = false,
                            std::array<f64, 2> seed = {});

// =============================================================================
// FrameOutline (2D planar arrangement & analytic cubic offset)
// =============================================================================

enum class FillRule : u8 {
    Positive = 0,
    EvenOdd = 1,
    NonZero = 2,
};

struct OutlineTrace {
    bool present = false;
    std::string id;
    std::string kind;
    f64 t0 = 0.0;
    f64 t1 = 1.0;
    std::string source;
};

struct OutlinePath {
    std::vector<Vec2d> p;
    std::vector<OutlineTrace> traces;
    bool closed = true;
};

struct OutlineInputCurve {
    std::string id;
    std::array<Vec2d, 4> cp{};
    bool soft = false;
};

struct OutlineInputPath {
    bool closed = true;
    std::vector<OutlineInputCurve> curves;
};

struct OutlineSourceCurve {
    std::string id;
    std::array<Vec2d, 4> cp{};
    bool open = false;
    bool soft = false;
};

struct OutlinePiece {
    std::array<Vec2d, 4> cp{};
    std::array<Vec2d, 4> localCp{};
    std::vector<Vec2d> points;
    bool straight = false;
    std::string source;
    std::string kind;
    bool hasSourceRange = false;
    std::array<f64, 2> sourceRange{0.0, 1.0};
    bool topologyTrimmed = false;
};

struct OutlineLoop {
    std::vector<OutlinePiece> pieces;
    f64 area = 0.0;
    std::vector<Vec2d> polyline;
};

struct OutlineStats {
    u64 disjointGroups = 0;
    u64 inputEdges = 0;
    u64 pairTests = 0;
    u64 crossings = 0;
    u32 fitCompactions = 0;
    u32 fitRefinements = 0;
    u32 inwardHandleShrinks = 0;
    f64 sourceMergeTolerance = 0.0;
    std::string backend;
    u32 inputCurves = 0;
    u32 outputCurves = 0;
    u32 outputContours = 0;
    f64 fitTolerance = 0.0;
    f64 sampleTolerance = 0.0;
    f64 milliseconds = 0.0;
    std::string fixedCubicMethod;
    u32 fixedCubicRefined = 0;
    u32 fixedCubicSnapped = 0;
    f64 fixedCubicProbeError = 0.0;
    u32 fixedCubicRejectedContours = 0;
};

struct PreparedOutline {
    std::vector<OutlineInputPath> paths;
    std::vector<OutlinePath> polylines;
    std::vector<OutlinePath> closed;
    std::unordered_map<std::string, OutlineSourceCurve> source;
    f64 scale = 1.0;
    Vec2d origin{};
    f64 tol = 0.0;
    f64 sampleTolerance = 0.0;
    OutlineStats stats{};

    Vec2d toLocal(Vec2d p) const {
        const f64 inv = 1.0 / scale;
        return {(p.x - origin.x) * inv, (p.y - origin.y) * inv};
    }
    Vec2d toWorld(Vec2d p) const {
        return {origin.x + p.x * scale, origin.y + p.y * scale};
    }
};

struct OutlineResult {
    std::vector<OutlineLoop> loops;
    OutlineStats stats{};
};

struct FlattenedPoint2D {
    Vec2d p{};
    f64 t = 0.0;
};

bool flattenCubic2D(const std::array<Vec2d, 4>& cp,
                    f64 tol,
                    std::vector<FlattenedPoint2D>& out,
                    std::string* outError = nullptr);

bool arrangement(const std::vector<OutlinePath>& paths,
                 FillRule rule,
                 OutlineStats& stats,
                 std::vector<OutlinePath>& outLoops,
                 std::string* outError = nullptr);

bool prepareOutline(const std::vector<OutlineInputPath>& inputPaths,
                    f64 fitTolerance,
                    PreparedOutline& outPrepared,
                    std::string* outError = nullptr);

bool offsetOutline(const PreparedOutline& prepared,
                   f64 distance,
                   f64 miterLimit,
                   OutlineResult& outResult,
                   std::string* outError = nullptr);

std::array<Vec2d, 4> sliceCubic2D(const std::array<Vec2d, 4>& cp, f64 a, f64 b);
Vec2d evalCubic2D(const std::array<Vec2d, 4>& cp, f64 t);
Vec2d tangentCubic2D(const std::array<Vec2d, 4>& cp, f64 t);
f64 polygonArea2D(const std::vector<Vec2d>& pts);

} // namespace frame::spline_outline
