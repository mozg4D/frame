#include "editor/numeric_scrub.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <system_error>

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

f64 numericStepFor(const NumericScrubSpec& spec, f64 curVal) {
    const f64 unit = safeUnit(spec);
    if ((spec.flags & kNumericScrubFlagHasFixedStep) != 0u) return spec.stepFixed / unit;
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
    return std::clamp(scaled, spec.minVal, spec.maxVal) / unit;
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

f64 numericPrecision12(f64 v) {
    if (!std::isfinite(v)) return v;
    if (v == 0.0) return 0.0;
    char buf[64]{};
#if defined(__EMSCRIPTEN__)
    // Preserve -103 KiB Ryu .rodata saving in WASM; glibc/musl snprintf uses "C" locale.
    const int len = std::snprintf(buf, sizeof(buf), "%.12g", v);
    if (len <= 0 || static_cast<size_t>(len) >= sizeof(buf)) return v;
    for (int i = 0; i < len; ++i) {
        if (buf[i] == ',') buf[i] = '.';
    }
    f64 out = v;
    const auto parsed = std::from_chars(buf, buf + len, out);
    return (parsed.ec == std::errc{}) ? ((out == 0.0) ? 0.0 : out) : v;
#else
    // Native exact IEEE-754 formatting (matches JS toPrecision(12) symmetric midpoint rounding, no UCRT lock).
    const auto tc = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::general, 12);
    if (tc.ec != std::errc{}) return v;
    f64 out = v;
    const auto parsed = std::from_chars(buf, tc.ptr, out);
    return (parsed.ec == std::errc{}) ? ((out == 0.0) ? 0.0 : out) : v;
#endif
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
        (hasPrec && (spec.prec < -12 || spec.prec > 12))) {
        return -1;
    }

    constexpr f64 kInvSqrt2 = 0.70710678118654752440;
    const f64 gain = dxDip - dyDip;
    state.accum += isDiag ? (gain * kInvSqrt2) : gain;
    if (!std::isfinite(state.accum)) return -1;

    const f64 rawQ = std::trunc(state.accum / 6.0);
    if (!std::isfinite(rawQ)) return -1;
    const i64 q = (rawQ > 1e12) ? 1000000000000LL : (rawQ < -1e12) ? -1000000000000LL : static_cast<i64>(rawQ);
    if (q == 0) return 0;

    state.accum -= rawQ * 6.0;
    const i64 steps = std::min<i64>(std::abs(q), 10000LL);
    const f64 sign  = (q > 0) ? 1.0 : -1.0;

    for (i64 i = 0; i < steps; ++i) {
        const f64 prevVal = state.value;
        const f64 step = (isDiag || state.value == 0.0) ? state.crossing : numericStepFor(spec, state.value);
        state.crossing = step;
        const f64 next = numericClamp(spec, state.value + sign * step);
        if (!std::isfinite(next)) break;
        const f64 rounded = (isInt || hasPrec) ? numericRound(spec, next) : numericPrecision12(next);
        f64 clamped = numericClamp(spec, rounded);
        if (isInt && std::isfinite(clamped)) {
            const f64 unit     = safeUnit(spec);
            const f64 ceilMin  = std::isfinite(spec.minVal) ? std::ceil(spec.minVal) : spec.minVal;
            const f64 floorMax = std::isfinite(spec.maxVal) ? std::floor(spec.maxVal) : spec.maxVal;
            if (ceilMin <= floorMax) {
                clamped = std::clamp(clamped * unit, ceilMin, floorMax) / unit;
            }
        }
        if (!std::isfinite(clamped)) break;
        state.value = (clamped == 0.0) ? 0.0 : clamped;
        if (state.value == prevVal) break;
    }
    return 1;
}

} // namespace frame::editor
