#include "scene/animation_eval.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace frame::anim {

namespace {

// A Step key holds its outgoing segment. A handle on the preceding
// segment is independent, including the automatic slope at this key.
bool hasIncomingCurve(const AxisKey& key) {
    return key.mode == static_cast<u8>(KeyMode::Soft) ||
        (key.mode == static_cast<u8>(KeyMode::Step) && (key.autoTangent || key.hasTin || key.hasHin));
}

f64 segmentFraction(f64 first, f64 last, f64 frame) {
    const f64 duration = last - first;
    if (!(duration > 0.0)) return 0.0;
    const f64 scale = std::isfinite(duration) ? 1.0 : 0.5;
    return std::clamp((frame * scale - first * scale) /
                      (last * scale - first * scale), 0.0, 1.0);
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

bool segmentControl(const AxisKey* keys, u32 count, u32 segIdx, f64 out8[8]) {
    if (!keys || !out8 || segIdx + 1u >= count) return false;
    const AxisKey& a = keys[segIdx];
    const AxisKey& b = keys[segIdx + 1u];
    const f64 fa = a.frame;
    const f64 fb = b.frame;
    const f64 va = a.value;
    const f64 vb = b.value;
    if (!std::isfinite(fa) || !std::isfinite(fb) || !std::isfinite(va) || !std::isfinite(vb)) {
        for (int i = 0; i < 8; ++i) out8[i] = 0.0;
        return false;
    }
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

    if (finiteSpan && span > 0.0 && (da > span || db > span - da)) {
        const f64 largest = std::max(da, db);
        if (largest > 0.0) {
            const f64 sum = da / largest + db / largest;
            const f64 sc = (span / largest) / sum;
            if (std::isfinite(sc)) {
                da *= sc;
                db *= sc;
                ha *= sc;
                hb *= sc;
            }
        }
    } else if (!finiteSpan) {
        const f64 dtHalf = fb * 0.5 - fa * 0.5;
        const f64 daHalf = da * 0.5;
        const f64 dbHalf = db * 0.5;
        if (dtHalf > 0.0 && (daHalf > dtHalf || dbHalf > dtHalf - daHalf)) {
            const f64 largest = std::max(daHalf, dbHalf);
            if (largest > 0.0) {
                const f64 sum = daHalf / largest + dbHalf / largest;
                const f64 sc = (dtHalf / largest) / sum;
                if (std::isfinite(sc)) {
                    da *= sc;
                    db *= sc;
                    ha *= sc;
                    hb *= sc;
                }
            }
        }
    }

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
    for (int iter = 0; iter < 64; ++iter) {
        const f64 err = evalX(u) - target;
        if (err == 0.0) break;
        if (err < 0.0) lo = u;
        else           hi = u;
        const f64 dx = evalDX(u);
        const f64 cand = (dx > 0.0) ? (u - err / dx) : lo;
        const f64 next = (cand > lo && cand < hi) ? cand : std::midpoint(lo, hi);
        if (next == u) break;
        u = next;
    }
    return u;
}

f64 evalCubicScalar(f64 y0, f64 y1, f64 y2, f64 y3, f64 u) {
    const f64 a = std::lerp(y0, y1, u);
    const f64 b = std::lerp(y1, y2, u);
    const f64 c = std::lerp(y2, y3, u);
    return std::lerp(std::lerp(a, b, u), std::lerp(b, c, u), u);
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

        // The derivative in Bernstein form has the three adjacent differences
        // as coefficients. Normalize before forming the discriminant.
        const auto root = [&](f64 u) {
            if (u > 0 && u < 1) include(evalCubicScalar(p[1], p[3], p[5], p[7], u));
        };
        const f64 scale = std::max({std::abs(p[1]), std::abs(p[3]), std::abs(p[5]), std::abs(p[7])});
        const f64 factor = scale > std::numeric_limits<f64>::max() * .5 ? .5 : 1.;
        const f64 d0 = p[3] * factor - p[1] * factor;
        const f64 d1 = p[5] * factor - p[3] * factor;
        const f64 d2 = p[7] * factor - p[5] * factor;
        const f64 m = std::max({std::abs(d0), std::abs(d1), std::abs(d2)});
        if (!(m > 0)) continue;
        const f64 c = d0 / m, b = 2 * (d1 / m - c), a = c - 2 * (d1 / m) + d2 / m;
        if (a == 0) {
            if (b != 0) root(-c / b);
        } else {
            const f64 disc = b * b - 4 * a * c;
            if (disc < 0) continue;
            const f64 q = -.5 * (b + std::copysign(std::sqrt(disc), b));
            root(q / a);
            if (q != 0) root(c / q);
        }
    }
}

f64 evalCubicSegment(f64 f0, f64 v0, KeyMode mode0, f64 outDt0, f64 outDv0,
                     f64 f1, f64 v1, KeyMode mode1, f64 inDt1, f64 inDv1,
                     f64 targetF) {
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

    const f64 scale = std::isfinite(duration) ? 1.0 : 0.5;
    const f64 dt = f1 * scale - f0 * scale;
    const f64 da = (mode0 == KeyMode::Hard || !std::isfinite(outDt0)) ? 0.0 : std::max(0.0, outDt0) * scale;
    const f64 db = (mode1 == KeyMode::Hard || !std::isfinite(inDt1))  ? 0.0 : std::max(0.0, -inDt1) * scale;
    f64 ha = (mode0 == KeyMode::Hard || !std::isfinite(outDv0)) ? 0.0 : outDv0;
    f64 hb = (mode1 == KeyMode::Hard || !std::isfinite(inDv1))  ? 0.0 : inDv1;

    f64 u1 = 0.0, u2 = 1.0;
    if (da > dt || db > dt - da) {
        const f64 largest = std::max(da, db);
        if (largest > 0.0) {
            const f64 sum = da / largest + db / largest;
            const f64 sc = (dt / largest) / sum;
            if (std::isfinite(sc)) {
                u1 = (da / largest) / sum;
                u2 = 1.0 - (db / largest) / sum;
                ha *= sc;
                hb *= sc;
            }
        }
    } else {
        u1 = da / dt;
        u2 = 1.0 - db / dt;
    }

    const f64 u = solveBezierTime(0.0, u1, u2, 1.0, segmentFraction(f0, f1, targetF));
    const f64 y1 = std::isfinite(v0 + ha) ? (v0 + ha) : v0;
    const f64 y2 = std::isfinite(v1 + hb) ? (v1 + hb) : v1;
    const f64 res = evalCubicScalar(v0, y1, y2, v1, u);
    return std::isfinite(res) ? res : v0;
}

f64 evalTrackAxis(const AxisKey* keys,
                  u32 count,
                  TrackKind kind,
                  f64 minVal,
                  f64 maxVal,
                  f64 baseVal,
                  f64 frame) {
    if (!keys || count == 0u || std::isnan(frame)) {
        return clampTrackOutput(baseVal, kind, minVal, maxVal);
    }
    if (count == 1u || frame <= keys[0].frame) {
        return clampTrackOutput(keys[0].value, kind, minVal, maxVal);
    }
    if (frame >= keys[count - 1u].frame) {
        return clampTrackOutput(keys[count - 1u].value, kind, minVal, maxVal);
    }

    u32 lo = 0u, hi = count - 1u;
    while (hi - lo > 1u) {
        const u32 mid = (lo + hi) >> 1u;
        if (keys[mid].frame <= frame) lo = mid;
        else hi = mid;
    }

    const AxisKey& k0 = keys[lo];
    const AxisKey& k1 = keys[lo + 1u];
    if (kind == TrackKind::Discrete || k0.mode == static_cast<u8>(KeyMode::Step)) {
        return clampTrackOutput(k0.value, kind, minVal, maxVal);
    }
    if (k0.mode == static_cast<u8>(KeyMode::Hard) && k1.mode == static_cast<u8>(KeyMode::Hard)) {
        const f64 v = std::lerp(k0.value, k1.value, segmentFraction(k0.frame, k1.frame, frame));
        return clampTrackOutput(v, kind, minVal, maxVal);
    }

    f64 ctrl[8]{};
    segmentControl(keys, count, lo, ctrl);
    const f64 u = solveBezierTime(ctrl[0], ctrl[2], ctrl[4], ctrl[6], frame);
    const f64 v = evalCubicScalar(ctrl[1], ctrl[3], ctrl[5], ctrl[7], u);
    return clampTrackOutput(v, kind, minVal, maxVal);
}

void evalTrackAxisBatch(const AxisKey* keys,
                        u32 count,
                        TrackKind kind,
                        f64 minVal,
                        f64 maxVal,
                        f64 baseVal,
                        const f64* frames,
                        u32 frameCount,
                        f64* outValues) {
    if (!frames || !outValues) return;
    for (u32 i = 0; i < frameCount; ++i) {
        outValues[i] = evalTrackAxis(keys, count, kind, minVal, maxVal, baseVal, frames[i]);
    }
}

} // namespace frame::anim
