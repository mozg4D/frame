#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/spline_patch.hpp"

#include <string>
#include <vector>

namespace frame::belt_routing {

enum class BeltSide : u8 {
    Tooth = 0, // Toothed (inner) side contacts roller
    Back  = 1, // Smooth back (outer) side contacts roller
};

struct BeltRollerInput {
    std::string id;
    Vec3d       center{0.0, 0.0, 0.0}; // World mm
    Vec3d       axis{0.0, 1.0, 0.0};   // Rotation axis (normalized internally)
    f64         pitchRadius   = 10.0;  // Effective pitch radius (mm, > 0)
    BeltSide    side          = BeltSide::Tooth;
    i32         wrapSign      = 0;     // 0 = auto, +1 = CCW about +axis, -1 = CW about +axis
    f64         twistAfterDeg = 0.0;   // Twist along outgoing span after this roller (deg)
};

struct BeltSectionSpec {
    f64 width         = 15.0; // Belt width along roller axis (mm)
    f64 backingOffset = 1.38; // Pitch line to smooth back face (mm)
    f64 tipOffset     = 2.42; // Pitch line to tooth tip face (mm)
};

struct BeltRouteInput {
    std::vector<BeltRollerInput> rollers;
    bool                         closed             = false;
    bool                         hasStartAttachment = false;
    Vec3d                        startAttachment{0.0, 0.0, 0.0};
    bool                         hasEndAttachment   = false;
    Vec3d                        endAttachment{0.0, 0.0, 0.0};
    BeltSectionSpec              section{};
    f64                          initialTwistDeg    = 0.0;
    f64                          approxAngleDeg     = 5.0;
};

struct BeltRollerResult {
    std::string id;
    Vec3d       center{};
    Vec3d       axis{};
    f64         pitchRadius  = 0.0;
    BeltSide    side         = BeltSide::Tooth;
    i32         wrapSign     = 1;
    Vec3d       entryPoint{};
    Vec3d       exitPoint{};
    Vec3d       entryRadial{};
    Vec3d       exitRadial{};
    f64         wrapAngleDeg = 0.0;
    f64         arcLengthMm  = 0.0;
};

struct BeltSpanResult {
    std::string fromId;
    std::string toId;
    Vec3d       startPoint{};
    Vec3d       endPoint{};
    Vec3d       direction{};
    f64         lengthMm      = 0.0;
    f64         twistDeg      = 0.0;
    bool        crossed       = false;
    Vec3d       startToothDir{}; // Unit normal pointing toward tooth side at span start
    Vec3d       endToothDir{};   // Unit normal pointing toward tooth side at span end
    Vec3d       startWidthDir{}; // Unit width axis at span start
    Vec3d       endWidthDir{};   // Unit width axis at span end
};

struct BeltRouteResult {
    bool                          ok            = false;
    std::string                   error{};
    bool                          closed        = false;
    f64                           pitchLengthMm = 0.0;
    f64                           totalWrapDeg  = 0.0;
    f64                           totalArcMm    = 0.0;
    f64                           totalSpanMm   = 0.0;
    BeltSectionSpec               section{};
    std::vector<BeltRollerResult> rollers{};
    std::vector<BeltSpanResult>   spans{};
};

// Solves exact common tangents (external/internal + 3D skew/stepped heights) and pulley wrap arcs.
BeltRouteResult solveBeltRoute(const BeltRouteInput& input);

// Builds a cubic Bezier SplineCageData along the exact pitch line (world mm).
bool buildBeltPitchSplineCage(const BeltRouteResult& route,
                              f64 approxAngleDeg,
                              SplineCageData& outCage);

// Builds a 3D ribbon SplineCageData (with quad sourceCells) using `route.section` width,
// backingOffset, tipOffset, and smooth span twists (world mm).
bool buildBeltSurfaceCage(const BeltRouteResult& route,
                          f64 approxAngleDeg,
                          SplineCageData& outCage);

} // namespace frame::belt_routing
