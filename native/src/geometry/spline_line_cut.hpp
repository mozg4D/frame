#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/spline_patch.hpp"

#include <array>
#include <span>
#include <string>
#include <vector>

namespace frame::spline_line_cut {

struct Projection {
    std::array<f64, 16> frame = {
        1.0, 0.0, 0.0, 0.0,
        0.0, 1.0, 0.0, 0.0,
        0.0, 0.0, 1.0, 0.0,
        0.0, 0.0, 0.0, 1.0
    };
    f64  cx     = 0.0;
    f64  cy     = 0.0;
    f64  pixels = 1.0;
    bool ortho  = true;
    f64  near   = 0.01;
    f64  far    = 100.0;
};

struct Hit {
    std::string segmentId;
    f64         t = 0.0;
    std::string vertexId; // empty when interior hit
    u32         index = 0; // index into Plan::points
};

struct Bridge {
    u32 a     = 0;
    u32 b     = 0;
    u32 probe = 0;
};

struct Plan {
    std::vector<Vec3d>       points;
    std::vector<Hit>         hits;
    std::vector<Bridge>      bridges;
    std::vector<std::string> holeEdges;
};

struct Options {
    Projection               projection{};
    std::vector<Vec2d>       line;
    bool                     hasSegmentsFilter = false;
    std::vector<std::string> segments;
    bool                     hasCellsFilter    = false;
    std::vector<u32>         cells;
    bool                     planOnly          = false;
    bool                     hasPlan           = false;
    Plan                     plan{};
    bool                     hasVisible        = false;
    std::vector<u8>          visible;
    bool                     hasMotionFrames   = false;
    f64                      unitsPerMm        = 1.0;
};

struct Result {
    bool                     planOnly = false;
    Plan                     plan{};
    SplineCageData           data{};
    std::vector<std::string> vertices;
    std::vector<std::string> segments;
    bool                     changed = false;
};

// Exact base-36 ID generator matching index.html `(prefix + (next++).toString(36))`.
std::string nextBase36Id(u32& nextCounter, char prefix);

// Exact cubic Bernstein root solver on [0, 1] matching index.html `frameSplineLineCut::roots`.
std::vector<f64> cubicBernsteinRoots(const std::array<f64, 4>& v);

// Plans and/or applies Spline Line Cut matching index.html `frameSplineLineCut` 1:1.
bool execute(const SplineCageData& input,
             const Options& options,
             Result& outResult,
             std::string* outError = nullptr);

// Convenience adapter for 3D world-space cut segment + view direction (used by Frame.exe).
u32 executeWorldCut(SplineCageData& cage,
                    Vec3d cutA,
                    Vec3d cutB,
                    Vec3d viewDir,
                    std::span<const u32> allowedSegments = {},
                    bool allowCellBridges = true);

} // namespace frame::spline_line_cut
