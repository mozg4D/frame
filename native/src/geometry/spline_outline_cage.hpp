#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/spline_outline.hpp"
#include "geometry/spline_patch.hpp"

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace frame::spline_outline_cage {

struct OutlinePlane {
    Vec3d origin{};
    Vec3d normal{};
    Vec3d u{};
    Vec3d v{};
    f64   maxError  = 0.0;
    f64   tolerance = 0.0;
    bool  planar    = false;
    bool  collinear = false;
    bool  hasScale  = false;
    f64   scale     = 1.0;
};

struct ChainEdge {
    std::string id;
    bool        reversed = false;
};

struct SplineChain {
    bool                     closed = false;
    std::vector<ChainEdge>   edges;
    std::vector<std::string> vertices;
};

struct OutlineAnalysis {
    bool                     ok = false;
    std::string              reason;
    std::vector<SplineChain> chains;
    bool                     hasPlane = false;
    OutlinePlane             plane{};
};

struct Frame3D {
    f64   t = 0.0;
    Vec3d P{};
    Vec3d T{};
    Vec3d N{};
    f64   s = 0.0;
};

struct Piece3D {
    std::string          id;
    std::array<Vec3d, 4> cp{};
    bool                 soft = false;
    std::optional<f64>   approxAngle;
    std::string          startVid;
    std::string          endVid;
    std::vector<Frame3D> frames;
};

struct Chain3D {
    bool                     closed = false;
    std::vector<std::string> vertices;
    std::vector<Piece3D>     pieces;
    f64                      arcLength = 0.0;
};

struct PreparedSplineOutline {
    bool                             is3D = false;
    OutlineAnalysis                  analysis{};
    OutlinePlane                     plane{};
    // Planar mode fields
    spline_outline::PreparedOutline  prepared2D{};
    // 3D spatial mode fields
    std::vector<Chain3D>             chains3D;
    f64                              scale = 1.0;
    Vec3d                            referenceNormal{};
};

struct GeneratedComponent {
    bool                     closed = true;
    std::vector<std::string> vertices;
    std::vector<std::string> segments;
    std::vector<std::string> sourceSegments;
};

struct GeneratedInfo {
    std::vector<std::string>        vertices;
    std::vector<std::string>        segments;
    std::vector<GeneratedComponent> components;
};

struct OutlineReport {
    bool                         is3D = false;
    spline_outline::OutlineStats stats2D{};
    // 3D report fields
    std::string                  backend;
    u32                          inputCurves = 0;
    u32                          outputCurves = 0;
    u32                          offsetCurves = 0;
    u32                          joinCurves = 0;
    f64                          maxFitError = 0.0;
    f64                          milliseconds = 0.0;
};

struct OutlineOptions {
    std::optional<Vec3d> normal;
    std::optional<f64>   tolerance;
    std::optional<f64>   fitTolerance;
    bool                 inner = false;
};

struct OutlineApplyResult {
    SplineCageData data{};
    GeneratedInfo  generated{};
    bool           hasPlane = false;
    OutlinePlane   plane{};
    bool           hasReport = false;
    OutlineReport  report{};
};

// Exact port of FrameGeometryKernel `analyzeSplineOutline`.
OutlineAnalysis analyzeSplineOutline(const SplineCageData& data,
                                     const std::vector<std::string>& segmentIds,
                                     const OutlineOptions& options = {});

// Exact port of FrameGeometryKernel `prepareSplineOutlineFlexible` (2D planar or 3D Bishop ribbon).
bool prepareSplineOutlineFlexible(const SplineCageData& data,
                                  const std::vector<std::string>& segmentIds,
                                  const OutlineOptions& options,
                                  PreparedSplineOutline& outPrepared,
                                  std::string* outError = nullptr);

// Exact port of FrameGeometryKernel `prepareSplineOutline` (2D planar only).
bool prepareSplineOutlinePlanar(const SplineCageData& data,
                                const std::vector<std::string>& segmentIds,
                                const OutlineOptions& options,
                                PreparedSplineOutline& outPrepared,
                                std::string* outError = nullptr);

// Exact port of FrameGeometryKernel `applySplineOutline` (accepts optional pre-prepared handle).
bool applySplineOutline(const SplineCageData& data,
                        const std::vector<std::string>& segmentIds,
                        f64 distance,
                        const OutlineOptions& options,
                        const PreparedSplineOutline* cached,
                        OutlineApplyResult& outResult,
                        std::string* outError = nullptr);

// Exact port of FrameGeometryKernel `distribute(positions, indices, count, seed)` (stratified LCG).
bool distributeSurfacePoints(const f32* posPtr,
                             u32 vertCount,
                             const u32* idxPtr,
                             u32 idxCount,
                             u32 count,
                             u32 seed,
                             std::vector<f64>& outSamples6,
                             std::string* outError = nullptr);

} // namespace frame::spline_outline_cage
