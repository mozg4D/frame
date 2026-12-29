#pragma once

#include "core/types.hpp"
#include <limits>

namespace frame::editor {

inline constexpr u32 kNumericScrubFlagInt          = 1u << 0;
inline constexpr u32 kNumericScrubFlagDiagonal     = 1u << 1;
inline constexpr u32 kNumericScrubFlagHasFixedStep = 1u << 2;
inline constexpr u32 kNumericScrubFlagHasPrec      = 1u << 3;

struct NumericScrubSpec {
    f64 minVal    = -std::numeric_limits<f64>::infinity();
    f64 maxVal    =  std::numeric_limits<f64>::infinity();
    f64 stepFixed =  0.0;
    f64 minStep   =  1e-6;
    f64 unit      =  1.0;
    i32 prec      =  0;
    u32 flags     =  0u;
};

struct alignas(8) NumericScrubState {
    f64 value    = 0.0;
    f64 accum    = 0.0;
    f64 crossing = 1.0;
    // Relative to the latest direction change. Never persisted with the field.
    f64 origin = 0.0, originStep = 1.0, travel = 0.0;
};

static_assert(sizeof(NumericScrubState) == 6 * sizeof(f64));

f64 niceNumericStep(f64 v);
f64 numericStepFor(const NumericScrubSpec& spec, f64 curVal, bool keyboard = false,
                   bool shift = false, bool alt = false);
f64 numericEdit(const NumericScrubSpec& spec, f64 value, bool quantize);
f64 numericClamp(const NumericScrubSpec& spec, f64 v);
f64 numericRound(const NumericScrubSpec& spec, f64 v);
// Returns 1 if one or more 6-DIP notches stepped, 0 if accum updated without crossing, -1 on invalid inputs.
i32 advanceNumericScrub(const NumericScrubSpec& spec, NumericScrubState& state, f64 dxDip, f64 dyDip);

} // namespace frame::editor
