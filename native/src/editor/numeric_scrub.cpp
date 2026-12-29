#include "editor/numeric_scrub.hpp"

#include <algorithm>
#include <cmath>

namespace frame::editor {

namespace {

inline f64 jsRound(f64 x) {
    if (!std::isfinite(x) || std::abs(x) >= 4503599627370496.0) return x;
    const f64 f = std::floor(x);
    const f64 r = (x - f >= 0.5) ? (f + 1.0) : f;
    return (r == 0.0) ? 0.0 : r;
}

inline f64 safeUnit(const NumericScrubSpec& spec) {
    return (std::isfinite(spec.unit) && spec.unit > 0.0) ? spec.unit : 1.0;
}

} // namespace

f64 niceNumericStep(f64 v) {
    if (!std::isfinite(v) || std::abs(v) < 1e-9) return 1.0;
    return std::pow(10.0, std::floor(std::log10(std::abs(v))) - 1.0);
}

f64 numericStepFor(const NumericScrubSpec& spec, f64 curVal, bool keyboard, bool shift, bool alt) {
    const f64 unit = safeUnit(spec);
    const bool fixed = (spec.flags & kNumericScrubFlagHasFixedStep) != 0u;
    if (keyboard) {
        const f64 step = fixed ? spec.stepFixed / unit : 1.0;
        return step * (shift ? 10.0 : alt && !(spec.flags & kNumericScrubFlagInt) ? .1 : 1.0);
    }
    if (fixed) return spec.stepFixed / unit;
    if ((spec.flags & kNumericScrubFlagInt) != 0u) {
        return std::max(1.0, jsRound(niceNumericStep(curVal) * unit)) / unit;
    }
    const f64 precFloor = ((spec.flags & kNumericScrubFlagHasPrec) != 0u)
                              ? (std::pow(10.0, -static_cast<f64>(spec.prec)) / unit)
                              : 0.0;
    return std::max({spec.minStep / unit, precFloor, niceNumericStep(curVal)});
}

f64 numericClamp(const NumericScrubSpec& spec, f64 v) {
    const f64 unit = safeUnit(spec);
    const f64 scaled = v * unit;
    if (!std::isfinite(scaled)) return std::numeric_limits<f64>::quiet_NaN();
    if (scaled < spec.minVal) return spec.minVal / unit;
    if (scaled > spec.maxVal) return spec.maxVal / unit;
    return v == 0 ? 0.0 : v;
}

f64 numericRound(const NumericScrubSpec& spec, f64 v) {
    const f64 unit = safeUnit(spec);
    const f64 scaled = v * unit;
    if ((spec.flags & kNumericScrubFlagInt) != 0u) return jsRound(scaled) / unit;
    if ((spec.flags & kNumericScrubFlagHasPrec) == 0u) return v;
    const f64 power = std::pow(10.0, static_cast<f64>(spec.prec));
    if (!std::isfinite(scaled * power)) return v;
    return (jsRound(scaled * power) / power) / unit;
}

f64 numericEdit(const NumericScrubSpec& spec, f64 value, bool quantize) {
    value = numericClamp(spec, value);
    if (!std::isfinite(value)) return value;
    if (spec.flags & kNumericScrubFlagInt) {
        const f64 lo = std::ceil(spec.minVal), hi = std::floor(spec.maxVal), unit = safeUnit(spec);
        if (lo > hi) return std::numeric_limits<f64>::quiet_NaN();
        return std::clamp(jsRound(value * unit), lo, hi) / unit;
    }
    return quantize && (spec.flags & kNumericScrubFlagHasPrec) ? numericClamp(spec, numericRound(spec, value)) : value;
}

// Decimal ticks such as 0.1 are exact integer subdivisions of one unit.
// Keep the original Float64 when it is off that grid.
static f64 shiftNumeric(f64 value, f64 step, f64 ticks) {
    if (step == 0) return value;
    const f64 scale = std::round(1 / step);
    if (scale >= 1 && std::isfinite(scale) && step == 1 / scale) {
        const f64 at = std::round(value * scale);
        if (std::abs(at) <= 0x1p53 && at / scale == value) return (at + ticks) / scale;
        return value + ticks / scale;
    }
    return std::fma(ticks, step, value);
}

i32 advanceNumericScrub(const NumericScrubSpec& spec, NumericScrubState& state, f64 dxDip, f64 dyDip) {
    const bool hasFixed = (spec.flags & kNumericScrubFlagHasFixedStep) != 0u;
    const bool hasPrec  = (spec.flags & kNumericScrubFlagHasPrec) != 0u;
    const bool isInt    = (spec.flags & kNumericScrubFlagInt) != 0u;
    const bool isDiag   = (spec.flags & kNumericScrubFlagDiagonal) != 0u;

    if (!std::isfinite(spec.unit) || spec.unit <= 0.0 ||
        !std::isfinite(dxDip) || !std::isfinite(dyDip) ||
        !std::isfinite(state.value) || !std::isfinite(state.accum) || !std::isfinite(state.crossing) || !(state.crossing > 0.0) ||
        std::isnan(spec.minVal) || std::isnan(spec.maxVal) || spec.minVal > spec.maxVal ||
        (hasFixed && (!std::isfinite(spec.stepFixed) || spec.stepFixed < 0.0)) ||
        !std::isfinite(spec.minStep) || spec.minStep < 0.0 ||
        !std::isfinite(state.travel) || !std::isfinite(state.origin) ||
        (state.travel != 0 && (!(state.originStep > 0) || !std::isfinite(state.originStep))) ||
        (hasPrec && !isInt && !(std::pow(10.0, static_cast<f64>(spec.prec)) > 0))) {
        return -1;
    }

    constexpr f64 kInvSqrt2 = 0.70710678118654752440;
    // Re-evaluate from the turn, not a previously rounded field. One move
    // and a series of coalesced moves therefore reach the same value.
    const f64 gain = isDiag ? kInvSqrt2 : 1.0, dx = dxDip - dyDip;
    if (!dx) return 0;
    const bool restart = state.travel == 0 || std::signbit(dx) != std::signbit(state.travel);
    const f64 travel = (restart ? state.accum / gain : state.travel) + dx;
    if (!std::isfinite(travel)) return -1;
    const f64 total = travel * gain;
    const f64 count = std::trunc(total / 6);
    const f64 oldCount = restart ? 0 : std::trunc(state.travel * gain / 6);
    if (restart) {
        state.origin = state.value;
        state.originStep = state.crossing;
    }
    state.travel = travel;
    state.accum = std::fmod(total, 6);
    if (count == oldCount) return 0;

    const f64 sign = count > 0 ? 1 : -1;
    state.value = state.origin;
    state.crossing = state.originStep;
    f64 remaining = std::abs(count);
    const f64 initial = state.origin * spec.unit;
    bool first = initial < spec.minVal || initial > spec.maxVal ||
                 ((isInt || hasPrec) && numericEdit(spec, state.origin, true) != state.origin) ||
                 (!isDiag && (!hasFixed || (state.origin == 0 && state.originStep != spec.stepFixed / spec.unit)));
    while (remaining > 0) {
        const f64 value = state.value, magnitude = std::abs(value);
        const f64 step = isDiag || value == 0 ? state.crossing : numericStepFor(spec, value);
        state.crossing = step;
        f64 run = first ? 1.0 : remaining;
        first = false;
        if (run > 1 && !isDiag && !hasFixed) {
            // The logarithmic increment changes only on decade boundaries.
            if (magnitude < 1e-9) run = 1;
            else {
                const f64 exponent = std::floor(std::log10(magnitude));
                const f64 edge = std::pow(10.0, exponent + (sign * value > 0 ? 1 : 0));
                run = std::clamp(std::floor(std::abs(edge - magnitude) / step), 1.0, remaining);
            }
        }
        f64 raw = shiftNumeric(value, step, run * sign);
        if (!std::isfinite(raw * spec.unit)) {
            // Keep the last whole notch representable in both coordinate systems.
            const f64 limit = std::copysign(std::numeric_limits<f64>::max() / std::max(1.0, spec.unit), sign);
            const f64 fits = std::floor((limit - value) / (sign * step));
            run = std::isfinite(fits) ? fits : std::floor((limit / step - value / step) * sign);
            if (!(run >= 1 && run <= remaining)) break;
            raw = std::fma(run, sign * step, value);
        }
        const f64 next = numericEdit(spec, raw, true);
        if (!std::isfinite(next) || next == value) break;
        state.value = next;
        remaining -= run;
    }
    return 1;
}

} // namespace frame::editor
