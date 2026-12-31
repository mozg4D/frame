#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/spline_patch.hpp"

#include <array>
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
    f64  eyeZ   = 3.2; // Web view frame. Native eye-relative frames use zero.
    f64  nearPlane = 0.01;
    f64  farPlane  = 100.0;
};

struct Proj4 {
    f64 x = 0.0;
    f64 y = 0.0;
    f64 w = 1.0;
    f64 depth = 0.0;
};

inline Proj4 projectPoint(const Projection& c, const Vec3d& p) {
    const auto& m = c.frame;
    const f64 x = p.x, y = p.y, z = p.z;
    const f64 depth = c.eyeZ - (m[2] * x + m[6] * y + m[10] * z + m[14]);
    const f64 w = c.ortho ? 1.0 : depth;
    const f64 hx = c.cx * w + (m[0] * x + m[4] * y + m[8] * z + m[12]) * c.pixels;
    const f64 hy = c.cy * w - (m[1] * x + m[5] * y + m[9] * z + m[13]) * c.pixels;
    return {hx, hy, w, depth};
}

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

// Homogeneous screen-space cut. A miss leaves data empty and changed false.
bool execute(const SplineCageData& input,
             Options options,
             Result& outResult,
             std::string* outError = nullptr);

} // namespace frame::spline_line_cut
