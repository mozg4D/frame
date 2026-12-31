#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/spline_patch.hpp"

#include <array>
#include <string>
#include <utility>
#include <vector>

namespace frame::spline_bevel {

struct BevelArgs {
    bool                     curve = false; // true = vertex bevel, false = 3D cage edge bevel
    f64                      size  = 0.0;
    bool                     round = true;
    std::vector<std::string> vertices; // optional vertex IDs for curve bevel (empty = all)
    std::vector<std::string> edges;    // optional segment IDs for edge bevel (empty = all)
};

struct BevelReport {
    bool curve    = false;
    f64  amount   = 0.0;
    f64  limit    = 0.0;
    u32  vertices = 0;
    u32  edges    = 0;
    u32  faces    = 0;
};

struct BevelResult {
    SplineCageData           data{};
    std::vector<std::string> selection; // populated when curve == true
    BevelReport              report{};
};

// Cubic controls shared by curve and cage bevels.
Vec3d robustCubicTangent(const std::array<Vec3d, 4>& cp, f64 t);
bool splineHandlesDescribeLine(Vec3d a, Vec3d b, Vec3d ha, Vec3d hb, f64 tolerance = 0.0);
std::pair<std::array<Vec3d, 4>, std::array<Vec3d, 4>> cubicSplitAt(const std::array<Vec3d, 4>& cp, f64 t);
std::array<Vec3d, 4> cubicSubsegment(const std::array<Vec3d, 4>& cp, f64 t0 = 0.0, f64 t1 = 1.0);

// Bevel curve vertices or spatial cage edges.
bool bevelCage(const SplineCageData& input,
               const BevelArgs& args,
               BevelResult& outResult,
               std::string* outError = nullptr);

} // namespace frame::spline_bevel
