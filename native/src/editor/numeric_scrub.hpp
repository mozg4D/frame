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

struct NumericScrubState {
    f64 value    = 0.0;
    f64 accum    = 0.0;
    f64 crossing = 1.0;
};

struct alignas(8) NumericScrubAbi {
    f64 minVal;    // 0
    f64 maxVal;    // 8
    f64 stepFixed; // 16
    f64 minStep;   // 24
    f64 unit;      // 32
    f64 dxDip;     // 40
    f64 dyDip;     // 48
    f64 value;     // 56 (in/out)
    f64 accum;     // 64 (in/out)
    f64 crossing;  // 72 (in/out)
    i32 prec;      // 80
    u32 flags;     // 84
};
static_assert(sizeof(NumericScrubAbi) == 88u && alignof(NumericScrubAbi) == 8u);

f64 niceNumericStep(f64 v);
f64 numericStepFor(const NumericScrubSpec& spec, f64 curVal);
f64 numericClamp(const NumericScrubSpec& spec, f64 v);
f64 numericRound(const NumericScrubSpec& spec, f64 v);
f64 numericPrecision12(f64 v);
// Returns 1 if one or more 6-DIP notches stepped, 0 if accum updated without crossing, -1 on invalid inputs.
i32 advanceNumericScrub(const NumericScrubSpec& spec, NumericScrubState& state, f64 dxDip, f64 dyDip);

} // namespace frame::editor
