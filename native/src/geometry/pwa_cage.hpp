#pragma once
#include "geometry/cad_generators.hpp"
#include "geometry/spline_edit.hpp"
#include "geometry/rmf_ribbon_plan.hpp"

namespace frame::cad {

struct CageGenerator {
    SplineShapeType type;
    ExtrudeParams extrude{};
    LatheParams lathe{};
    SweepParams sweep{};
    Mat4d latheAxis = Mat4d::identity();
};

// Return the PWA samples in millimetres, including each closing endpoint.
bool samplePwaPaths(const SplineCageData& cage, std::vector<spline_edit::SampledPolyline>& paths);

bool buildPwaCadPlan(const SplineCageData& cage, const SplinePatchOptions& options,
                     RmfRibbonPlan& plan, std::string* error = nullptr);

bool buildPwaProfile(const SplineAuthoringBlob& profile, SplineCageData& output, std::string* error = nullptr);

// Input and output cages are in scene metres. The embedded PWA works in mm.
bool buildPwaCage(const CageGenerator& generator, std::span<const SplineCageData> inputs,
                  SplineCageData& output, std::string* error = nullptr, CanonicalMesh* planar = nullptr);

} // namespace frame::cad
