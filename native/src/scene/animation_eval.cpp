#include "scene/animation_eval.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace frame::anim {

f64 relativeTime(f64 first, f64 last, f64 frame) {
    if (!(last > first)) return 0.;
    const f64 duration = last - first, offset = frame - first;
    if (std::isfinite(duration) && std::isfinite(offset)) return offset / duration;
    // Half-scale both differences only when subtracting would overflow.
    return (frame * .5 - first * .5) / (last * .5 - first * .5);
}

f64 segmentFraction(f64 first, f64 last, f64 frame) {
    return std::clamp(relativeTime(first, last, frame), 0., 1.);
}

namespace {

// A Step key holds its outgoing segment. A handle on the preceding
// segment is independent, including the automatic slope at this key.
bool hasIncomingCurve(const AxisKey& key) {
    return key.mode == static_cast<u8>(KeyMode::Soft) ||
        (key.mode == static_cast<u8>(KeyMode::Step) && (key.autoTangent || key.hasTin || key.hasHin));
}

// JS-compatible Math.round for integer track clamping.
f64 roundInteger(f64 x) {
    if (!std::isfinite(x)) return x;
    if (x >= -0.5 && x < 0.0) return -0.0;
    const f64 fl = std::floor(x);
    return (x - fl >= 0.5) ? (fl + 1.0) : fl;
}

f64 clampTrackOutput(f64 v, TrackKind kind, f64 minVal, f64 maxVal) {
    if (std::isnan(v)) return std::isfinite(minVal) ? minVal : 0.0;
    if (kind == TrackKind::Integer) v = roundInteger(v);
    if (v < minVal) v = minVal;
    if (v > maxVal) v = maxVal;
    return v;
}

} // namespace

f64 autoSlopeFritschButland(f64 fPrev, f64 vPrev, f64 fCur, f64 vCur, f64 fNext, f64 vNext) {
    const f64 dtPrev = fCur - fPrev;
    const f64 dtNext = fNext - fCur;
    if (!(dtPrev > 0.0) || !(dtNext > 0.0)) return 0.0;
    const f64 dvPrev = vCur - vPrev;
    const f64 dvNext = vNext - vCur;
    if (!((dvPrev > 0.0 && dvNext > 0.0) || (dvPrev < 0.0 && dvNext < 0.0))) return 0.0;

    if (std::isfinite(dtPrev) && std::isfinite(dtNext) &&
        std::isfinite(dvPrev) && std::isfinite(dvNext)) {
        const f64 left  = dvPrev / dtPrev;
        const f64 right = dvNext / dtNext;
        if (std::isfinite(left) && std::isfinite(right) && left * right > 0.0) {
            const f64 w1 = 2.0 * dtNext + dtPrev;
            const f64 w2 = dtNext + 2.0 * dtPrev;
            const f64 denom = w1 / left + w2 / right;
            if (std::isfinite(denom) && denom != 0.0) {
                const f64 s = (w1 + w2) / denom;
                if (std::isfinite(s)) return s;
            }
        }
    }

    // Overflow-safe scaled Fritsch-Butland fallback for extreme frame/value scales.
    const bool tOverflow = !std::isfinite(dtPrev) || !std::isfinite(dtNext);
    const f64 prev = tOverflow ? (fCur * 0.5 - fPrev * 0.5) : dtPrev;
    const f64 next = tOverflow ? (fNext * 0.5 - fCur * 0.5) : dtNext;
    const f64 timeScale = std::max(prev, next);
    const bool vOverflow = !std::isfinite(dvPrev) || !std::isfinite(dvNext);
    const f64 dpv = vOverflow ? (vCur * 0.5 - vPrev * 0.5) : dvPrev;
    const f64 dnv = vOverflow ? (vNext * 0.5 - vCur * 0.5) : dvNext;
    const f64 valScale = std::max(std::abs(dpv), std::abs(dnv));
    if (!(timeScale > 0.0) || !(valScale > 0.0)) return 0.0;

    const f64 p = prev / timeScale;
    const f64 q = next / timeScale;
    const f64 a = std::abs(dpv) / valScale;
    const f64 b = std::abs(dnv) / valScale;
    const f64 w1 = 2.0 * q + p;
    const f64 w2 = q + 2.0 * p;
    const f64 denom = w1 * p * b + w2 * q * a;
    if (!(denom > 0.0)) return 0.0;
    const f64 sign = (dpv > 0.0) ? 1.0 : -1.0;
    const f64 ratio = (3.0 * (p + q) * a * b) / denom;
    const f64 scaleFactor = (vOverflow == tOverflow)
                                ? (valScale / timeScale)
                                : (vOverflow ? (valScale / timeScale) * 2.0 : (valScale / timeScale) * 0.5);
    const f64 s = sign * ratio * scaleFactor;
    return std::isfinite(s) ? s : 0.0;
}

void autoTangentsFritschButland(f64 fPrev, f64 vPrev, f64 fCur, f64 vCur, f64 fNext, f64 vNext,
                                bool hasPrev, bool hasNext,
                                f64& outInDt, f64& outInDv, f64& outOutDt, f64& outOutDv) {
    const f64 dtPrev = hasPrev ? (fCur - fPrev) : 0.0;
    const f64 dtNext = hasNext ? (fNext - fCur) : 0.0;
    const f64 thirdPrev = !hasPrev ? 0.0
        : (std::isfinite(dtPrev) ? dtPrev / 3.0 : fCur / 3.0 - fPrev / 3.0);
    const f64 thirdNext = !hasNext ? 0.0
        : (std::isfinite(dtNext) ? dtNext / 3.0 : fNext / 3.0 - fCur / 3.0);
    outInDt  = -thirdPrev;
    outInDv  = 0.0;
    outOutDt = thirdNext;
    outOutDv = 0.0;

    if (!hasPrev || !hasNext || !(dtPrev > 0.0) || !(dtNext > 0.0)) return;
    const f64 dvPrev = vCur - vPrev;
    const f64 dvNext = vNext - vCur;
    if (!((dvPrev > 0.0 && dvNext > 0.0) || (dvPrev < 0.0 && dvNext < 0.0))) return;

    const bool tOverflow = !std::isfinite(dtPrev) || !std::isfinite(dtNext);
    const f64 prev = tOverflow ? (fCur * 0.5 - fPrev * 0.5) : dtPrev;
    const f64 next = tOverflow ? (fNext * 0.5 - fCur * 0.5) : dtNext;
    const f64 timeScale = std::max(prev, next);
    const bool vOverflow = !std::isfinite(dvPrev) || !std::isfinite(dvNext);
    const f64 dpv = vOverflow ? (vCur * 0.5 - vPrev * 0.5) : dvPrev;
    const f64 dnv = vOverflow ? (vNext * 0.5 - vCur * 0.5) : dvNext;
    const f64 valScale = std::max(std::abs(dpv), std::abs(dnv));
    if (!(timeScale > 0.0) || !(valScale > 0.0)) return;

    const f64 p = prev / timeScale;
    const f64 q = next / timeScale;
    const f64 a = std::abs(dpv) / valScale;
    const f64 b = std::abs(dnv) / valScale;
    const f64 w1 = 2.0 * q + p;
    const f64 w2 = q + 2.0 * p;
    const f64 denom = w1 * p * b + w2 * q * a;
    if (!(denom > 0.0)) return;

    // Exact handle delta = slope * (dt / 3) without forming intermediate slope (overflow-safe!).
    // For equal intervals (p == q), (p+q)*b*p / (w1*p*b + w2*q*a) == (2/3)*b / (a+b).
    const f64 kIn  = ((p + q) * b * p) / denom;
    const f64 kOut = ((p + q) * a * q) / denom;
    outInDv  = -(vOverflow ? (dpv * kIn * 2.0) : (dvPrev * kIn));
    outOutDv =  (vOverflow ? (dnv * kOut * 2.0) : (dvNext * kOut));
}

f64 keySecantSlope(const AxisKey* keys, u32 count, u32 idx) {
    if (!keys || count < 2u || idx >= count) return 0.0;
    const u32 a = (idx > 0u) ? (idx - 1u) : 0u;
    const u32 b = (idx + 1u < count) ? (idx + 1u) : (count - 1u);
    if (a == b) return 0.0;
    const f64 df = keys[b].frame - keys[a].frame;
    if (!(df > 0.0)) return 0.0;
    const f64 slope = (keys[b].value - keys[a].value) / df;
    return std::isfinite(slope) ? slope : 0.0;
}

namespace {

struct Handles {
    f64 da = 0, ha = 0, db = 0, hb = 0;
};

// Resolve the packed track's optional and automatic handles. The native
// track stores this result directly on its keys. Both use the same limiter.
Handles resolveHandles(const AxisKey* keys, u32 count, u32 segIdx) {
    const AxisKey& a = keys[segIdx];
    const AxisKey& b = keys[segIdx + 1u];
    const f64 fa = a.frame;
    const f64 fb = b.frame;
    const f64 va = a.value;
    const f64 vb = b.value;
    const f64 span = fb - fa;
    const bool finiteSpan = std::isfinite(span);
    const f64 thirdSpan = finiteSpan ? (span / 3.0) : (fb / 3.0 - fa / 3.0);

    const bool hardA = (a.mode != static_cast<u8>(KeyMode::Soft));
    const bool hardB = !hasIncomingCurve(b);
    const bool autoA = (a.autoTangent != 0u);
    const bool autoB = (b.autoTangent != 0u);

    f64 da = hardA ? 0.0 : (autoA ? thirdSpan : (a.hasTout ? (std::isfinite(a.tout) ? std::max(0.0, a.tout) : 0.0) : thirdSpan));
    const bool incomingStep = b.mode == static_cast<u8>(KeyMode::Step);
    f64 db = 0.0;
    if (!hardB) {
        if (autoB || (!b.hasTin && !incomingStep)) db = thirdSpan;
        else if (b.hasTin && std::isfinite(b.tin)) db = std::max(0.0, b.tin);
    }

    f64 ha = 0.0;
    if (!hardA) {
        if (autoA) {
            if (segIdx > 0u && segIdx + 1u < count) {
                f64 inDt = 0.0, inDv = 0.0, outDt = 0.0, outDv = 0.0;
                autoTangentsFritschButland(keys[segIdx - 1u].frame, keys[segIdx - 1u].value,
                                           fa, va, fb, vb, true, true,
                                           inDt, inDv, outDt, outDv);
                ha = outDv;
            }
        } else if (a.hasHout) {
            ha = a.hout;
        } else {
            ha = keySecantSlope(keys, count, segIdx) * da;
        }
    }
    if (!std::isfinite(ha)) ha = 0.0;

    f64 hb = 0.0;
    if (!hardB) {
        if (autoB) {
            if (segIdx + 2u < count) {
                f64 inDt = 0.0, inDv = 0.0, outDt = 0.0, outDv = 0.0;
                autoTangentsFritschButland(fa, va, fb, vb,
                                           keys[segIdx + 2u].frame, keys[segIdx + 2u].value,
                                           true, true, inDt, inDv, outDt, outDv);
                hb = inDv;
            }
        } else if (b.hasHin) {
            hb = b.hin;
        } else if (!incomingStep) {
            hb = -keySecantSlope(keys, count, segIdx + 1u) * db;
        }
    }
    if (!std::isfinite(hb)) hb = 0.0;

    return {da, ha, db, hb};
}

// Return normalized time controls without adding short handles to large
// absolute frame numbers. The curve editor also needs the limited deltas.
void limitHandles(f64 fa, f64 fb, Handles& h, f64& u1, f64& u2) {
    const f64 scale = std::isfinite(fb - fa) ? 1.0 : 0.5;
    const f64 dt = fb * scale - fa * scale;
    const f64 da = h.da * scale, db = h.db * scale;
    u1 = 0.0;
    u2 = 1.0;
    if (!(dt > 0.0)) return;
    if (da > dt || db > dt - da) {
        const f64 largest = std::max(da, db);
        const f64 sum = da / largest + db / largest;
        const f64 sc = (dt / largest) / sum;
        u1 = (da / largest) / sum;
        u2 = 1.0 - (db / largest) / sum;
        h.da *= sc;
        h.db *= sc;
        h.ha *= sc;
        h.hb *= sc;
    } else {
        u1 = da / dt;
        u2 = 1.0 - db / dt;
    }
}

} // namespace

bool curveHandles(const AxisKey* keys, u32 count, u32 index, const CurveChange& change, CurveHandles& result) {
    if (!keys || index >= count) return false;
    const AxisKey& key = keys[index];
    if (key.mode > static_cast<u8>(KeyMode::Step) || !std::isfinite(key.frame)) return false;
    result = {};
    if (change.op == CurveOp::Hard) return true;
    if (change.op == CurveOp::Soft) {
        result.mode = KeyMode::Soft;
        result.automatic = true;
        return true;
    }

    result.mode = static_cast<KeyMode>(key.mode);
    result.automatic = key.autoTangent != 0;
    const bool soft = result.mode == KeyMode::Soft;
    const bool incoming = soft || result.mode == KeyMode::Step;
    const bool needsSpan = change.op != CurveOp::Read;
    f64 left = std::numeric_limits<f64>::infinity(), right = left;
    if (index && (needsSpan || incoming)) {
        auto h = resolveHandles(keys, count, index - 1);
        f64 u1, u2;
        limitHandles(keys[index - 1].frame, key.frame, h, u1, u2);
        left = std::max(0.0, key.frame - keys[index - 1].frame - h.da);
        if (incoming) result.in = {-h.db, h.hb};
    } else if (incoming && key.hasTin) {
        result.in = {-key.tin, key.hasHin ? key.hin : 0.0};
    }
    if (index + 1 < count && (needsSpan || soft)) {
        auto h = resolveHandles(keys, count, index);
        f64 u1, u2;
        limitHandles(key.frame, keys[index + 1].frame, h, u1, u2);
        right = std::max(0.0, keys[index + 1].frame - key.frame - h.db);
        if (soft) result.out = {h.da, h.ha};
    } else if (soft && key.hasTout) {
        result.out = {key.tout, key.hasHout ? key.hout : 0.0};
    }
    if (change.op == CurveOp::Read) return true;
    const auto length = [](Handle v) { return std::hypot(v.time, v.value); };
    const auto inverse = [](Handle v) { return Handle{-v.time, -v.value}; };

    if (change.op == CurveOp::Equal) {
        const f64 a = length(result.in), b = length(result.out);
        if (a == 0 && b == 0) return false;
        Handle dir;
        if (change.side < 0 && b) dir = result.out;
        else if (change.side > 0 && a) dir = inverse(result.in);
        else {
            dir = {(b ? result.out.time / b : 0) - (a ? result.in.time / a : 0),
                   (b ? result.out.value / b : 0) - (a ? result.in.value / a : 0)};
        }
        if (length(dir) < 1e-12) dir = b ? result.out : inverse(result.in);
        const f64 mag = length(dir);
        if (!(mag > 0)) return false;
        if (dir.time < 0) dir = inverse(dir);
        dir = {dir.time / mag, dir.value / mag};
        f64 reach = a * 0.5 + b * 0.5;
        if (dir.time > 0) reach = std::min(reach, std::min(left, right) / dir.time);
        result.out = {dir.time * reach, dir.value * reach};
        result.in = inverse(result.out);
    } else if (change.op == CurveOp::Drag && change.side != 0) {
        const f64 fx = change.pixelsPerFrame, fy = change.pixelsPerValue;
        if (!(fx > 0 && fy > 0 && std::isfinite(fx) && std::isfinite(fy))) return false;
        const bool out = change.side > 0;
        auto& selected = out ? result.out : result.in;
        auto& opposite = out ? result.in : result.out;
        const Handle old = selected;
        const auto constrain = [&](Handle v, bool rightSide) -> Handle {
            const f64 x = rightSide ? std::clamp(v.time, 0.0, right) : std::clamp(v.time, -left, 0.0);
            if (x == v.time) return v;
            // Preserve screen length when a handle reaches the neighboring tangent.
            const f64 dx = std::abs(v.time) * fx, limit = std::abs(x) * fx;
            const f64 remaining = std::sqrt(std::max(0.0, dx - limit)) * std::sqrt(dx + limit);
            const f64 y = std::hypot(v.value, remaining / fy);
            return {x, std::copysign(y, v.value == 0 ? old.value : v.value)};
        };
        selected = constrain(change.target, out);
        if (!change.independent && length(old) > 1e-12 && length(selected) > 1e-12) {
            const f64 norm = std::hypot(old.time * fx, old.value * fy);
            const f64 ax = old.time * fx / norm, ay = old.value * fy / norm;
            const f64 bx = selected.time * fx / norm, by = selected.value * fy / norm;
            const f64 re = bx * ax + by * ay, im = by * ax - bx * ay;
            const f64 x = opposite.time * fx, y = opposite.value * fy;
            opposite = constrain({(x * re - y * im) / fx, (x * im + y * re) / fy}, !out);
        }
    } else return false;

    if (!std::isfinite(result.in.time) || !std::isfinite(result.in.value) ||
        !std::isfinite(result.out.time) || !std::isfinite(result.out.value)) return false;
    result.mode = result.in == Handle{} && result.out == Handle{} ? KeyMode::Hard : KeyMode::Soft;
    result.automatic = false;
    return true;
}

bool segmentControl(const AxisKey* keys, u32 count, u32 segIdx, f64 out8[8], f64* unitTimes) {
    if (!keys || !out8 || count < 2u || segIdx >= count - 1u) return false;
    const f64 fa = keys[segIdx].frame, fb = keys[segIdx + 1u].frame;
    const f64 va = keys[segIdx].value, vb = keys[segIdx + 1u].value;
    if (!std::isfinite(fa) || !std::isfinite(fb) || !std::isfinite(va) || !std::isfinite(vb)) {
        std::fill_n(out8, 8, 0.0);
        return false;
    }
    Handles handles = resolveHandles(keys, count, segIdx);
    f64 u1, u2;
    limitHandles(fa, fb, handles, u1, u2);
    if (unitTimes) {
        unitTimes[0] = u1;
        unitTimes[1] = u2;
    }
    const auto& [da, ha, db, hb] = handles;
    out8[0] = fa;
    out8[1] = va;
    out8[2] = std::isfinite(fa + da) ? (fa + da) : fa;
    out8[3] = std::isfinite(va + ha) ? (va + ha) : va;
    out8[4] = std::isfinite(fb - db) ? (fb - db) : fb;
    out8[5] = std::isfinite(vb + hb) ? (vb + hb) : vb;
    out8[6] = fb;
    out8[7] = vb;
    return true;
}

SegmentHull segmentHull(const AxisKey* keys, u32 count, u32 index, TrackKind kind) {
    if (!keys || count < 2 || index >= count - 1) return {};
    const auto mode = static_cast<KeyMode>(keys[index].mode);
    if (kind == TrackKind::Discrete || mode == KeyMode::Step) return {KeyMode::Step};
    const auto& a = keys[index];
    const auto& b = keys[index + 1];
    if (mode == KeyMode::Hard && b.mode == static_cast<u8>(KeyMode::Hard))
        return {mode, a.frame, b.frame, 0, 1, {a.value, a.value, b.value, b.value}};
    f64 p[8], times[2];
    if (!segmentControl(keys, count, index, p, times)) return {};
    return {KeyMode::Soft, p[0], p[6], times[0], times[1], {p[1], p[3], p[5], p[7]}};
}

namespace {
f64 solveUnitTime(f64 u1, f64 u2, f64 target) {
    if (target <= 0.0) return 0.0;
    if (target >= 1.0) return 1.0;
    auto evalX = [&](f64 u) -> f64 {
        const f64 m = 1.0 - u;
        return 3.0 * m * m * u * u1 + 3.0 * m * u * u * u2 + u * u * u;
    };
    auto evalDX = [&](f64 u) -> f64 {
        const f64 m = 1.0 - u;
        return 3.0 * m * m * u1 + 6.0 * m * u * (u2 - u1) + 3.0 * u * u * (1.0 - u2);
    };

    f64 lo = 0.0, hi = 1.0;
    if (target < 1e-8) {
        hi = std::min(1.0, std::cbrt(target) * (1.0 + 8.0 * std::numeric_limits<f64>::epsilon()));
        if (evalX(hi) < target) hi = 1.0;
    }
    f64 u = target;
    f64 previousError = std::numeric_limits<f64>::infinity();
    for (;;) {
        const f64 err = evalX(u) - target;
        if (err == 0.0) break;
        if (err < 0.0) lo = u;
        else           hi = u;
        const f64 dx = evalDX(u);
        const f64 cand = (dx > 0.0) ? (u - err / dx) : lo;
        // Only accept Newton while it improves the residual. Otherwise
        // halve the bracket. An endpoint midpoint means the roots are
        // bracketed by adjacent representable parameters.
        const f64 next = cand > lo && cand < hi && std::abs(err) < previousError ?
            cand : std::midpoint(lo, hi);
        if (!(lo < next && next < hi))
            return std::abs(evalX(lo) - target) <= std::abs(evalX(hi) - target) ? lo : hi;
        previousError = std::abs(err);
        u = next;
    }
    return u;
}
} // namespace

f64 solveBezierTime(f64 x0, f64 x1, f64 x2, f64 x3, f64 targetF) {
    if (targetF <= x0) return 0.0;
    if (targetF >= x3) return 1.0;
    const f64 duration = x3 - x0;
    if (!(duration > 0.0)) return 0.0;

    // Solve in unit time [0, 1] so extreme offsets and subnormal spans keep full precision.
    const f64 scale = std::isfinite(duration) ? 1.0 : 0.5;
    const f64 dt = x3 * scale - x0 * scale;
    const f64 u1 = std::clamp((x1 * scale - x0 * scale) / dt, 0.0, 1.0);
    const f64 u2 = std::clamp((x2 * scale - x0 * scale) / dt, 0.0, 1.0);
    const f64 target = segmentFraction(x0, x3, targetF);
    return solveUnitTime(u1, u2, target);
}

f64 evalCubicScalar(f64 y0, f64 y1, f64 y2, f64 y3, f64 u) {
    const f64 a = std::lerp(y0, y1, u);
    const f64 b = std::lerp(y1, y2, u);
    const f64 c = std::lerp(y2, y3, u);
    return std::lerp(std::lerp(a, b, u), std::lerp(b, c, u), u);
}

u32 cubicExtrema(const std::array<f64, 4>& v, f64 (&roots)[2]) noexcept {
    // The derivative in Bernstein form has the three adjacent differences
    // as coefficients. Normalize before forming the discriminant.
    u32 count = 0;
    const auto root = [&](f64 t) { if (t > 0 && t < 1) roots[count++] = t; };
    const f64 scale = std::max({std::abs(v[0]), std::abs(v[1]), std::abs(v[2]), std::abs(v[3])});
    const f64 factor = scale > std::numeric_limits<f64>::max() * .5 ? .5 : 1.;
    const f64 d0 = v[1] * factor - v[0] * factor;
    const f64 d1 = v[2] * factor - v[1] * factor;
    const f64 d2 = v[3] * factor - v[2] * factor;
    const f64 m = std::max({std::abs(d0), std::abs(d1), std::abs(d2)});
    if (!(m > 0)) return 0;
    const f64 c = d0 / m, b = 2 * (d1 / m - c), a = c - 2 * (d1 / m) + d2 / m;
    if (a == 0) {
        if (b != 0) root(-c / b);
    } else {
        const f64 disc = b * b - 4 * a * c;
        if (disc < 0) return 0;
        const f64 q = -.5 * (b + std::copysign(std::sqrt(disc), b));
        root(q / a);
        if (q != 0) root(c / q);
    }
    return count;
}

void extendAxisValueBounds(const AxisKey* keys, u32 count, bool keysOnly, f64& lo, f64& hi) {
    const auto include = [&](f64 v) {
        if (std::isfinite(v)) { lo = std::min(lo, v); hi = std::max(hi, v); }
    };
    for (u32 i = 0; i < count; ++i) {
        include(keys[i].value);
        if (keysOnly || i == 0 || keys[i - 1].mode == static_cast<u8>(KeyMode::Step) ||
            (keys[i - 1].mode != static_cast<u8>(KeyMode::Soft) && !hasIncomingCurve(keys[i]))) continue;
        f64 p[8]{};
        if (!segmentControl(keys, count, i - 1, p)) continue;
        if (p[3] >= lo && p[3] <= hi && p[5] >= lo && p[5] <= hi) continue;

        f64 roots[2];
        const u32 n = cubicExtrema({p[1], p[3], p[5], p[7]}, roots);
        for (u32 j = 0; j < n; ++j) include(evalCubicScalar(p[1], p[3], p[5], p[7], roots[j]));
    }
}

f64 evalCubicSegment(f64 f0, f64 v0, KeyMode mode0, f64 outDt0, f64 outDv0,
                     f64 f1, f64 v1, KeyMode mode1, f64 inDt1, f64 inDv1,
                     f64 targetF, SegmentTime* time) {
    if (!std::isfinite(f0) || !std::isfinite(f1) || !std::isfinite(v0) || !std::isfinite(v1) ||
        !std::isfinite(targetF)) {
        return std::isfinite(v0) ? v0 : 0.0;
    }
    const f64 duration = f1 - f0;
    if (!(duration > 0.0)) return v0;
    if (mode0 == KeyMode::Step) return v0;
    if (mode0 == KeyMode::Hard && mode1 == KeyMode::Hard) {
        return std::lerp(v0, v1, segmentFraction(f0, f1, targetF));
    }

    Handles h{
        mode0 == KeyMode::Hard || !std::isfinite(outDt0) ? 0.0 : std::max(0.0, outDt0),
        mode0 == KeyMode::Hard || !std::isfinite(outDv0) ? 0.0 : outDv0,
        mode1 == KeyMode::Hard || !std::isfinite(inDt1)  ? 0.0 : std::max(0.0, -inDt1),
        mode1 == KeyMode::Hard || !std::isfinite(inDv1)  ? 0.0 : inDv1
    };
    f64 u1, u2;
    limitHandles(f0, f1, h, u1, u2);
    const f64 target = segmentFraction(f0, f1, targetF);
    f64 u;
    if (time && time->first == u1 && time->second == u2 && time->target == target) {
        u = time->parameter;
    } else {
        u = solveUnitTime(u1, u2, target);
        if (time) *time = {u1, u2, target, u};
    }
    const f64 y1 = std::isfinite(v0 + h.ha) ? (v0 + h.ha) : v0;
    const f64 y2 = std::isfinite(v1 + h.hb) ? (v1 + h.hb) : v1;
    const f64 res = evalCubicScalar(v0, y1, y2, v1, u);
    return std::isfinite(res) ? res : v0;
}

f64 evalAxisSegment(const AxisKey* keys, u32 count, u32 lo, f64 frame, SegmentTime* time) {
    if (!keys || count < 2 || lo >= count - 1) return std::numeric_limits<f64>::quiet_NaN();
    const AxisKey& k0 = keys[lo];
    const AxisKey& k1 = keys[lo + 1];
    const auto left = static_cast<KeyMode>(k0.mode), right = static_cast<KeyMode>(k1.mode);
    // Resolved keys already carry both tangents in the native layout.
    const bool resolved = (left != KeyMode::Soft || (!k0.autoTangent && k0.hasTout && k0.hasHout)) &&
                          (right == KeyMode::Hard || (!k1.autoTangent && k1.hasTin && k1.hasHin));
    const auto h = resolved ? Handles{k0.tout, k0.hout, k1.tin, k1.hin}
                            : resolveHandles(keys, count, lo);
    return evalCubicSegment(k0.frame, k0.value, left, h.da, h.ha,
                            k1.frame, k1.value, right, -h.db, h.hb, frame, time);
}

f64 evalTrackAxis(const AxisKey* keys,
                  u32 count,
                  TrackKind kind,
                  f64 minVal,
                  f64 maxVal,
                  f64 baseVal,
                  f64 frame, SegmentTime* time) {
    const auto [first, last] = sampleInterval(std::span(keys, keys ? count : 0u), frame);
    if (!keys || first == count) return clampTrackOutput(baseVal, kind, minVal, maxVal);
    const auto lo = static_cast<u32>(first);
    const AxisKey& k0 = keys[lo];
    if (first == last || kind == TrackKind::Discrete)
        return clampTrackOutput(k0.value, kind, minVal, maxVal);
    return clampTrackOutput(evalAxisSegment(keys, count, lo, frame, time), kind, minVal, maxVal);
}

} // namespace frame::anim
