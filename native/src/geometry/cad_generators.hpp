#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/frame_parametric.hpp"

namespace frame::cad {

struct ExtrudeParams {
    f64   depth              = 0.01;  // Extrusion height (10 mm default matching canonical HTML)
    f64   bevelSize          = 0.0;   // Legacy symmetric cap bevel size (used when start/end bevel < 0)
    f64   startBevelSize     = -1.0;  // Independent start fillet (< 0 falls back to bevelSize)
    f64   endBevelSize       = -1.0;  // Independent end fillet (< 0 falls back to bevelSize)
    bool  startBevelRound    = false; // false = flat chamfer (1 seg), true = rounded quarter-arc
    bool  endBevelRound      = false;
    bool  capStart           = true;
    bool  capEnd             = true;
    parametric::ExactMmEntry exactDepth{}, exactStart{}, exactEnd{};

    f64 offsetMm(f64 scale = 1000) const { return exactDepth.resolve(depth, scale); }
    f64 startMm(f64 scale = 1000) const {
        return startBevelSize < 0 ? bevelSize * scale : exactStart.resolve(startBevelSize, scale);
    }
    f64 endMm(f64 scale = 1000) const {
        return endBevelSize < 0 ? bevelSize * scale : exactEnd.resolve(endBevelSize, scale);
    }
};

struct LatheParams {
    f64 angleDeg = 360.0;
};

struct SweepParams {
    bool parallelMovement = false;
};

} // namespace frame::cad
