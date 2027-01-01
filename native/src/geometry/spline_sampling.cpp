#include "geometry/spline_sampling.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cfloat>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace frame::spline_sampling {
namespace {

constexpr f64 kInf = std::numeric_limits<f64>::infinity();
constexpr f64 kNaN = std::numeric_limits<f64>::quiet_NaN();

inline bool isFiniteVec(const Vec3d& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline f64 hypot3(const Vec3d& v) {
    return std::hypot(v.x, v.y, v.z);
}

inline f64 angleBetween(const Vec3d& v0, const Vec3d& v1) {
    const f64 n0 = hypot3(v0);
    const f64 n1 = hypot3(v1);
    if (n0 == 0.0 || n1 == 0.0) return 0.0;
    const Vec3d o0{v0.x / n0, v0.y / n0, v0.z / n0};
    const Vec3d a0{v1.x / n1, v1.y / n1, v1.z / n1};
    const Vec3d cr{
        o0.y * a0.z - o0.z * a0.y,
        o0.z * a0.x - o0.x * a0.z,
        o0.x * a0.y - o0.y * a0.x,
    };
    return std::atan2(hypot3(cr), o0.x * a0.x + o0.y * a0.y + o0.z * a0.z);
}

constexpr f64 kInverseTurnTolerance = 1e-10;

struct TurnRate {
    Vec3d a{};
    Vec3d b{};
    Vec3d c{};
    Vec3d d{};
    Vec3d e{};
    bool degenerate = false;
    bool canReverse = false;

    explicit TurnRate(const Vec3d cp[4]) {
        for (i32 k = 0; k < 4; ++k) {
            if (!isFiniteVec(cp[k])) { degenerate = true; return; }
        }
        const Vec3d ha{cp[1].x * 0.5 - cp[0].x * 0.5, cp[1].y * 0.5 - cp[0].y * 0.5, cp[1].z * 0.5 - cp[0].z * 0.5};
        const Vec3d hb{cp[2].x * 0.5 - cp[1].x * 0.5, cp[2].y * 0.5 - cp[1].y * 0.5, cp[2].z * 0.5 - cp[1].z * 0.5};
        const Vec3d hc{cp[3].x * 0.5 - cp[2].x * 0.5, cp[3].y * 0.5 - cp[2].y * 0.5, cp[3].z * 0.5 - cp[2].z * 0.5};
        const f64 maxComp = std::max({
            std::abs(ha.x), std::abs(ha.y), std::abs(ha.z),
            std::abs(hb.x), std::abs(hb.y), std::abs(hb.z),
            std::abs(hc.x), std::abs(hc.y), std::abs(hc.z),
        });
        if (!std::isfinite(maxComp) || maxComp == 0.0) { degenerate = true; return; }
        a = {ha.x / maxComp, ha.y / maxComp, ha.z / maxComp};
        b = {hb.x / maxComp, hb.y / maxComp, hb.z / maxComp};
        c = {hc.x / maxComp, hc.y / maxComp, hc.z / maxComp};
        d = {b.x - a.x, b.y - a.y, b.z - a.z};
        e = {c.x - b.x, c.y - b.y, c.z - b.z};

        // If all velocity controls have a resolved common projection,
        // their convex combinations cannot lose direction to cancellation.
        const Vec3d axis = a + b + c;
        const f64 margin = std::min({dot(a, axis), dot(b, axis), dot(c, axis)});
        canReverse = margin <= 0. || margin * margin <= 3. * dot(axis, axis) * kResolution * kResolution;
    }

    static constexpr f64 kResolution = 8. * DBL_EPSILON / kInverseTurnTolerance;

    bool checkTurn(f64 lo, f64 hi, f64 eps, bool converged, f64& theta) const {
        // Restrict the quadratic velocity to this interval. The middle
        // control follows from its constant second derivative.
        bool sensitive = false;
        const auto velocity = [&](f64 t) {
            const f64 u = 1. - t;
            const Vec3d x = a * (3. * u * u), y = b * (6. * u * t), z = c * (3. * t * t);
            const Vec3d v = x + y + z;
            if (!converged && dot(v, v) <= kResolution * kResolution * (dot(x, x) + dot(y, y) + dot(z, z))) {
                sensitive = true;
            }
            return v;
        };
        const Vec3d p = velocity(lo), r = velocity(hi);
        const Vec3d q = (p + r - (e - d) * (3. * (hi - lo) * (hi - lo))) * .5;
        // Sparse quadrature can miss both peaks of a near reversal. Do
        // not accept a small integral while the controls can turn back.
        if (converged) return dot(p, q) >= 0. && dot(q, r) >= 0. && dot(p, r) >= 0.;
        if (!sensitive) velocity((lo + hi) * .5);
        if (!sensitive || dot(p, p) == 0. || dot(r, r) == 0.) return false;

        // Near cancellation the rate loses relative precision. The arc
        // of the velocity direction lies between its endpoint angle and
        // the two control angles (variation diminishing under subdivision).
        const f64 lower = angleBetween(p, r);
        const f64 upper = angleBetween(p, q) + angleBetween(q, r);
        if (upper >= kPiD || std::abs(upper - lower) > std::max(eps, DBL_EPSILON)) return false;
        theta = lower;
        return true;
    }

    f64 operator()(f64 t) const {
        if (degenerate) return 0.0;
        const f64 u = 1.0 - t;
        const f64 w0 = 3.0 * u * u;
        const f64 w1 = 6.0 * u * t;
        const f64 w2 = 3.0 * t * t;
        const f64 x = w0 * a.x + w1 * b.x + w2 * c.x;
        const f64 y = w0 * a.y + w1 * b.y + w2 * c.y;
        const f64 z = w0 * a.z + w1 * b.z + w2 * c.z;
        const f64 speed2 = x * x + y * y + z * z;
        // A tiny endpoint handle has a direction. Only discard a zero
        // velocity or one lost to cancellation of the Bernstein terms.
        if (speed2 <= 9.0 * DBL_EPSILON) {
            const f64 scale = w0 * hypot3(a) + w1 * hypot3(b) + w2 * hypot3(c);
            const f64 noise = 8.0 * DBL_EPSILON * scale;
            if (speed2 <= noise * noise) return 0.0;
        }
        const f64 dx = 6.0 * (u * d.x + t * e.x);
        const f64 dy = 6.0 * (u * d.y + t * e.y);
        const f64 dz = 6.0 * (u * d.z + t * e.z);
        return std::hypot(y * dz - z * dy, z * dx - x * dz, x * dy - y * dx) / speed2;
    }
};

struct TurnTableEntry {
    f64 t = 0.0;
    f64 theta = 0.0;
    f64 slope = 0.0;
};

f64 turnIntegralVisit(const TurnRate& rate,
                      f64 a, f64 b,
                      f64 left, f64 middle, f64 right,
                      f64 whole, f64 eps,
                      std::vector<TurnTableEntry>* table) {
    const f64 m = (a + b) * 0.5;
    const f64 ml = rate((a + m) * 0.5);
    const f64 mr = rate((m + b) * 0.5);
    const f64 first = (m - a) * (left + 4.0 * ml + middle) / 6.0;
    const f64 last = (b - m) * (middle + 4.0 * mr + right) / 6.0;
    const f64 sum = first + last;
    if (!std::isfinite(sum) || !std::isfinite(whole)) {
        if (table) table->push_back({b, table->back().theta, right});
        return 0.0;
    }
    // A narrow turn near a stationary control can be much smaller than a
    // fixed parameter step. Integrate it until the angular error is resolved
    // or the interval cannot be bisected in Float64.
    bool resolved = std::abs(sum - whole) <= std::max(15.0 * eps, DBL_EPSILON);
    f64 theta = std::max(0.0, sum + (sum - whole) / 15.0);
    if (rate.canReverse && (!resolved || theta < .5 * kPiD)) {
        resolved = rate.checkTurn(a, b, eps, resolved, theta);
    }
    if (resolved || !(a < m && m < b)) {
        if (table) table->push_back({b, table->back().theta + theta, right});
        return theta;
    }
    const f64 t0 = turnIntegralVisit(rate, a, m, left, ml, middle, first, eps * 0.5, table);
    const f64 t1 = turnIntegralVisit(rate, m, b, middle, mr, right, last, eps * 0.5, table);
    return t0 + t1;
}

f64 turnIntegralRate(const TurnRate& rate, f64 lo, f64 hi, f64 left, f64 right, f64 tolerance,
                     std::vector<TurnTableEntry>* table = nullptr) {
    const f64 middle = rate((lo + hi) * 0.5);
    const f64 whole = (hi - lo) * (left + 4.0 * middle + right) / 6.0;
    return turnIntegralVisit(rate, lo, hi, left, middle, right, whole, tolerance, table);
}

f64 splineTurnParameter(const TurnRate& rate,
                        const std::vector<TurnTableEntry>& table,
                        f64 total,
                        f64 target) {
    if (target <= 0.0) return 0.0;
    if (target >= total) return 1.0;
    size_t first = 0;
    size_t last = table.size() - 1;
    while (last - first > 1) {
        const size_t m = (first + last) >> 1;
        if (table[m].theta < target) first = m;
        else last = m;
    }
    const TurnTableEntry& start = table[first];
    const TurnTableEntry& end = table[last];
    f64 lo = start.t;
    f64 hi = end.t;
    f64 t = lo + (hi - lo) * (target - start.theta) / (end.theta - start.theta);
    // Reuse both endpoint evaluations across the quadrature and its Newton step.
    for (;;) {
        const f64 slope = rate(t);
        const f64 error = start.theta + turnIntegralRate(rate, start.t, t, start.slope, slope, kInverseTurnTolerance) - target;
        if (std::abs(error) < kInverseTurnTolerance) return t;
        if (error > 0.0) hi = t;
        else lo = t;
        const f64 next = slope > 1e-12 ? t - error / slope : kNaN;
        t = next > lo && next < hi ? next : (lo + hi) * 0.5;
        if (!(lo < t && t < hi)) return t;
    }
}

struct ChordFit {
    std::vector<f64> ts;
    f64 mean = 0.0;
    f64 cost = kInf;
    f64 error = kInf;
    f64 first = 0.0;
    f64 last = 0.0;
    f64 head = 0.0;
    f64 tail = 0.0;
    f64 excess = kInf;
};

Vec3d cubicUnitTangent(const Vec3d cp[4], f64 t) {
    Vec3d r = cubicDerivative(cp, t);
    f64 s = hypot3(r);
    if (s > 1e-11) return {r.x / s, r.y / s, r.z / s};
    const f64 o = t >= 1.0 ? -1.0 : 1.0;
    for (f64 d = 1e-8; d <= 0.01; d *= 10.0) {
        r = cubicDerivative(cp, std::max(0.0, std::min(1.0, t + o * d)));
        s = hypot3(r);
        if (s > 1e-11) return {r.x / s, r.y / s, r.z / s};
    }
    return {0.0, 0.0, 0.0};
}

struct FitScratch {
    struct Row {
        Vec3d tangent;
        f64 lo, diag, hi, scale, D, L, B, rhs, ones;
    };
    struct Chord {
        Vec3d dir;
        f64 phi, len;
    };
    std::vector<Row> rows;
    std::vector<Chord> current, proposed;
    std::vector<TurnTableEntry> table;
    std::vector<f64> ts, trial;
};

ChordFit balanceChordTurns(const Vec3d cp[4], std::vector<f64> ts, f64 limit, FitScratch& scratch) {
    const size_t m = ts.size(), n = m - 1;
    auto& rows = scratch.rows;
    auto& current = scratch.current;
    auto& proposed = scratch.proposed;
    auto& trialTs = scratch.trial;
    rows.resize(m);
    current.resize(m);
    proposed.resize(m);
    trialTs.resize(m);
    // The solver reads one zero row past each end, even if
    // today's final row was an interior one on the previous curve.
    rows.front() = rows.back() = {};
    current.back().phi = proposed.back().phi = 0.;
    using Chord = FitScratch::Chord;
    const Vec3d start = cubicUnitTangent(cp, 0.0);
    const Vec3d end = cubicUnitTangent(cp, 1.0);
    const f64 startLen = hypot3(start);
    const f64 endLen = hypot3(end);

    auto boundaryAngle = [](const Vec3d& v, f64 vh, const Vec3d& d) -> f64 {
        return vh > 0.0 ? std::acos(std::max(-1.0, std::min(1.0, dot(v, d) / vh))) : 0.0;
    };

    auto measure = [&](const std::vector<f64>& ts, std::vector<Chord>& chords) -> ChordFit {
        ChordFit fit{};
        f64 sum = 0.0;
        f64 mn = kInf;
        f64 mx = 0.0;
        Vec3d previous = cp[0];
        for (size_t i = 1; i <= n; ++i) {
            const Vec3d point = i == n ? cp[3] : cubicPoint(cp, ts[i]);
            const Vec3d v = point - previous;
            previous = point;
            const f64 d = hypot3(v);
            if (!(d > 0.0)) {
                fit.error = kInf;
                fit.cost = kInf;
                fit.excess = kInf;
                return fit;
            }
            chords[i].len = d;
            chords[i].dir = {v.x / d, v.y / d, v.z / d};
            if (i == 1) continue;
            const Vec3d& a = chords[i - 1].dir;
            const Vec3d& b = chords[i].dir;
            const f64 angle = std::atan2(
                std::hypot(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x),
                dot(a, b)
            );
            sum += angle;
            mn = std::min(mn, angle);
            mx = std::max(mx, angle);
            chords[i - 1].phi = angle;
        }
        const f64 mean = std::min(limit, sum / static_cast<f64>(n - 1));
        f64 cost = 0.0;
        for (size_t i = 1; i < n; ++i) {
            const f64 diff = chords[i].phi - mean;
            cost += diff * diff;
        }
        const f64 first = boundaryAngle(start, startLen, chords[1].dir);
        const f64 last = boundaryAngle(end, endLen, chords[n].dir);
        const f64 head = std::max(0.0, first - 0.5 * limit);
        const f64 tail = std::max(0.0, last - 0.5 * limit);
        fit.mean = mean;
        fit.cost = cost + head * head + tail * tail;
        fit.error = std::max({mx - mn, mx - limit, head, tail});
        fit.first = first;
        fit.last = last;
        fit.head = head;
        fit.tail = tail;
        fit.excess = std::max({mx - limit, head, tail});
        return fit;
    };

    ChordFit fit = measure(ts, current);
    f64 damping = fit.error > 0.05 * limit ? 0.02 : 1e-5;

    for (i32 iter = 0; iter < 12 && fit.error > 1e-8 && std::isfinite(fit.error); ++iter) {
        for (size_t i = 1; i < n; ++i) {
            rows[i].tangent = cubicDerivative(cp, ts[i]);
            rows[i].scale = std::min(ts[i] - ts[i - 1], ts[i + 1] - ts[i]);
        }
        for (size_t i = 1; i < n; ++i) {
            const Vec3d& a = current[i].dir;
            const Vec3d& b = current[i + 1].dir;
            const f64 cs = dot(a, b);
            const f64 sn = std::max(1e-12, std::sin(current[i].phi));
            auto left = [&](const Vec3d& v) { return (dot(b, v) - cs * dot(a, v)) / (sn * current[i].len); };
            auto right = [&](const Vec3d& v) { return (cs * dot(b, v) - dot(a, v)) / (sn * current[i + 1].len); };
            rows[i].lo = (i == 1) ? 0.0 : left(rows[i - 1].tangent) * rows[i - 1].scale;
            rows[i].hi = (i == n - 1) ? 0.0 : right(rows[i + 1].tangent) * rows[i + 1].scale;
            rows[i].diag = -(left(rows[i].tangent) + right(rows[i].tangent)) * rows[i].scale;
        }
        f64 delta = 0.0;
        f64 weight = static_cast<f64>(n - 1);
        for (size_t i = 1; i < n; ++i) {
            const f64 a = rows[i - 1].hi;
            const f64 b = rows[i].diag;
            const f64 c = rows[i + 1].lo;
            f64 d = a * a + b * b + c * c + damping * limit * limit;
            f64 r = a * (fit.mean - current[i - 1].phi) + b * (fit.mean - current[i].phi) + c * (fit.mean - current[i + 1].phi);
            f64 h = a + b + c;
            if (i == 1 && fit.head > 0.0) {
                const Vec3d& pt = rows[i].tangent;
                const Vec3d& v = current[1].dir;
                const f64 s = rows[i].scale / (current[1].len * std::max(1e-12, std::sin(fit.first)));
                const f64 g = s * (std::cos(fit.first) * dot(v, pt) - dot(start, pt) / startLen);
                d += g * g;
                r -= g * fit.head;
            }
            if (i == n - 1 && fit.tail > 0.0) {
                const Vec3d& pt = rows[i].tangent;
                const Vec3d& v = current[n].dir;
                const f64 s = rows[i].scale / (current[n].len * std::max(1e-12, std::sin(fit.last)));
                const f64 g = s * (dot(end, pt) / endLen - std::cos(fit.last) * dot(v, pt));
                d += g * g;
                r -= g * fit.tail;
            }
            f64 l = a * rows[i - 1].diag + b * rows[i].lo;
            if (i > 2) {
                const f64 z = rows[i - 1].hi * rows[i - 1].lo;
                rows[i].B = z / rows[i - 2].D;
                d -= rows[i].B * z;
                l -= rows[i - 1].L * z;
                r -= rows[i].B * rows[i - 2].rhs;
                h -= rows[i].B * rows[i - 2].ones;
            }
            rows[i].L = (i > 1) ? l / rows[i - 1].D : 0.0;
            rows[i].D = d - rows[i].L * l;
            rows[i].rhs = r - rows[i].L * rows[i - 1].rhs;
            rows[i].ones = h - rows[i].L * rows[i - 1].ones;
            delta += (rows[i].ones * rows[i].rhs / rows[i].D) + current[i].phi - fit.mean;
            weight -= rows[i].ones * rows[i].ones / rows[i].D;
        }
        const f64 shift = std::min(limit - fit.mean, delta / std::max(1e-12, weight));
        f64 step = 1.0;
        for (size_t i = n - 1; i > 0; --i) {
            const f64 tailTerm = (i + 2 < n) ? rows[i + 2].B * rows[i + 2].rhs : 0.0;
            rows[i].rhs = (rows[i].rhs + shift * rows[i].ones) / rows[i].D - rows[i + 1].L * rows[i + 1].rhs - tailTerm;
            if (std::abs(rows[i].rhs) > 0.45) step = std::min(step, 0.45 / std::abs(rows[i].rhs));
        }
        bool accepted = false;
        for (i32 j = 0; j < 6; ++j, step *= 0.5) {
            trialTs[0] = ts[0];
            trialTs[n] = ts[n];
            for (size_t i = 1; i < n; ++i) trialTs[i] = ts[i] + step * rows[i].rhs * rows[i].scale;
            const ChordFit trial = measure(trialTs, proposed);
            if (trial.cost < fit.cost) {
                ts.swap(trialTs);
                current.swap(proposed);
                fit = trial;
                accepted = true;
                damping = std::max(1e-10, damping * 0.25);
                break;
            }
        }
        if (!accepted) break;
    }
    fit.ts = std::move(ts);
    return fit;
}

bool nearStationarySubdivide(const Vec3d cp[4], f64 angleDeg, const InteriorTurns& turns,
                             std::vector<AdaptiveBreak>& outBreaks) {
    const f64 scale = std::max({
        hypot3(cp[1] - cp[0]),
        hypot3(cp[2] - cp[0]),
        hypot3(cp[3] - cp[0]),
    });
    if (!(scale > 0.0) || (!turns.narrow && std::min(hypot3(cp[1] - cp[0]), hypot3(cp[3] - cp[2])) > 1e-5 * scale)) {
        return false;
    }
    const f64 o = 64.0 * DBL_EPSILON * scale;
    const f64 a = angleDeg * kPiD / 180.0;
    const Vec3d rel[4] = {
        {0.0, 0.0, 0.0},
        cp[1] - cp[0],
        cp[2] - cp[0],
        cp[3] - cp[0],
    };

    struct Item {
        std::array<Vec3d, 4> p;
        f64 a;
        f64 b;
    };
    struct Entry {
        f64 t;
        Vec3d position;
        bool stationary = false;
    };

    std::vector<Entry> l;
    l.push_back({0.0, cp[0]});
    std::vector<Item> stack;
    stack.push_back({{rel[0], rel[1], rel[2], rel[3]}, 0.0, 1.0});
    bool precisionLimited = false;

    while (!stack.empty()) {
        const Item item = stack.back();
        stack.pop_back();
        const auto& sp = item.p;
        Vec3d ds[3];
        size_t dCount = 0;
        for (size_t k = 0; k < 3; ++k) {
            const Vec3d d = sp[k + 1] - sp[k];
            if (hypot3(d) > 0.0) ds[dCount++] = d;
        }
        f64 p = 0.0;
        for (size_t k = 1; k < dCount; ++k) p += angleBetween(ds[k - 1], ds[k]);
        const f64 m = std::max({
            hypot3(sp[1] - sp[0]),
            hypot3(sp[2] - sp[0]),
            hypot3(sp[3] - sp[0]),
        });
        const f64 mid = 0.5 * (item.a + item.b);
        if (p > a && m > o && item.a < mid && mid < item.b) {
            const Vec3d e0 = (sp[0] + sp[1]) * 0.5;
            const Vec3d n0 = (sp[1] + sp[2]) * 0.5;
            const Vec3d r0 = (sp[2] + sp[3]) * 0.5;
            const Vec3d o0 = (e0 + n0) * 0.5;
            const Vec3d a0 = (n0 + r0) * 0.5;
            const Vec3d i0 = (o0 + a0) * 0.5;
            stack.push_back({{i0, a0, r0, sp[3]}, mid, item.b});
            stack.push_back({{sp[0], e0, o0, i0}, item.a, mid});
            continue;
        }
        if (p > a) precisionLimited = true;
        const f64 g = item.b;
        const Vec3d M = (g == 1.0) ? cp[3] : (cubicPoint(rel, g) + cp[0]);
        if (g != 1.0 && hypot3(M - l.back().position) <= o) {
            precisionLimited = true;
        } else {
            if (g == 1.0) {
                while (l.size() > 1 && hypot3(M - l.back().position) <= o) {
                    l.pop_back();
                    precisionLimited = true;
                }
            }
            l.push_back({g, M});
        }
    }

    // Preserve isolated reversals in the precision-sensitive endpoint path.
    // A cusp closer than roundoff to an endpoint has no distinct position.
    for (f64 t : turns.stationary) {
        if (hypot3(cubicDerivative(cp, t)) > o) continue;
        auto next = std::lower_bound(l.begin(), l.end(), t, [](const Entry& e, f64 x) { return e.t < x; });
        const Entry cusp{t, cubicPoint(cp, t), true};
        auto prev = next - 1;
        const bool atPrev = hypot3(prev->position - cusp.position) <= o;
        const bool atNext = hypot3(next->position - cusp.position) <= o;
        if (atPrev && atNext) continue;
        if (atPrev) {
            if (prev != l.begin()) *prev = cusp;
        } else if (atNext) {
            if (next + 1 != l.end()) *next = cusp;
        } else {
            l.insert(next, cusp);
        }
    }
    const u8 flags = static_cast<u8>(kBreakFlagHasPrecisionLimited | (precisionLimited ? kBreakFlagPrecisionLimited : 0u));
    outBreaks.resize(l.size());
    for (size_t i = 0; i < l.size(); ++i) {
        outBreaks[i] = {l[i].t, static_cast<u8>(flags | (l[i].stationary ? kBreakFlagStationary : 0u))};
    }
    return true;
}

} // namespace

bool isStraightCubic(const Vec3d& p0, const Vec3d& p3, const Vec3d& ha, const Vec3d& hb) {
    const f64 s = p3.x - p0.x;
    const f64 o = p3.y - p0.y;
    const f64 a = p3.z - p0.z;
    const f64 i = s * s + o * o + a * a;
    if (!(i > 0.0 && std::isfinite(i))) return false;
    const f64 l = (ha.x * s + ha.y * o + ha.z * a) / i;
    const f64 c = 1.0 + (hb.x * s + hb.y * o + hb.z * a) / i;
    if (l < -1e-12 || c > 1.0 + 1e-12 || l > c + 1e-12) return false;
    const f64 u = 128.0 * DBL_EPSILON;
    const f64 h = u * u * i;
    auto check = [&](const Vec3d& e) -> bool {
        const f64 cx = o * e.z - a * e.y;
        const f64 cy = a * e.x - s * e.z;
        const f64 cz = s * e.y - o * e.x;
        return cx * cx + cy * cy + cz * cz <= h * std::max(i, e.x * e.x + e.y * e.y + e.z * e.z);
    };
    return check(ha) && check(hb);
}

Vec3d cubicPoint(const Vec3d cp[4], f64 t) {
    const f64 a = 1.0 - t;
    const f64 i = a * a;
    const f64 l = t * t;
    return {
        a * i * cp[0].x + 3.0 * i * t * cp[1].x + 3.0 * a * l * cp[2].x + l * t * cp[3].x,
        a * i * cp[0].y + 3.0 * i * t * cp[1].y + 3.0 * a * l * cp[2].y + l * t * cp[3].y,
        a * i * cp[0].z + 3.0 * i * t * cp[1].z + 3.0 * a * l * cp[2].z + l * t * cp[3].z,
    };
}

Vec3d cubicDerivative(const Vec3d cp[4], f64 t) {
    const f64 a = 1.0 - t;
    return {
        3.0 * a * a * (cp[1].x - cp[0].x) + 6.0 * a * t * (cp[2].x - cp[1].x) + 3.0 * t * t * (cp[3].x - cp[2].x),
        3.0 * a * a * (cp[1].y - cp[0].y) + 6.0 * a * t * (cp[2].y - cp[1].y) + 3.0 * t * t * (cp[3].y - cp[2].y),
        3.0 * a * a * (cp[1].z - cp[0].z) + 6.0 * a * t * (cp[2].z - cp[1].z) + 3.0 * t * t * (cp[3].z - cp[2].z),
    };
}

Vec3d cubicTangent(const std::array<Vec3d, 4>& c, f64 t) {
    const Vec3d d = cubicDerivative(c.data(), t);
    if (dot(d, d) > 1e-24) return d;
    if (t <= 1e-12) {
        for (int i = 1; i < 4; ++i) {
            const Vec3d v = c[i] - c[0];
            if (dot(v, v) > 1e-24) return v;
        }
    } else if (t >= 1.0 - 1e-12) {
        for (int i = 2; i >= 0; --i) {
            const Vec3d v = c[3] - c[i];
            if (dot(v, v) > 1e-24) return v;
        }
    } else {
        const Vec3d dd = ((c[2] - c[1] * 2.0 + c[0]) * (1.0 - t) + (c[3] - c[2] * 2.0 + c[1]) * t) * 6.0;
        if (dot(dd, dd) > 1e-24) return dd;
    }
    return c[3] - c[0];
}

f64 normalizeAngleDeg(f64 angleDeg) {
    if (!std::isfinite(angleDeg) || angleDeg == 0.0) return 10.0;
    return std::max(1.0, std::floor(angleDeg + 0.5));
}

f64 splineTurnIntegral(const Vec3d cp[4], f64 lo, f64 hi, f64 tolerance) {
    const TurnRate rate(cp);
    return turnIntegralRate(rate, lo, hi, rate(lo), rate(hi), tolerance);
}

namespace {
template<class Eval>
CubicParameters solveCubic(const std::array<f64, 4>& v, const Eval& at, f64 separation, bool includeStationary) {
    const f64 a = -v[0] + 3.0 * v[1] - 3.0 * v[2] + v[3];
    const f64 b = 3.0 * v[0] - 6.0 * v[1] + 3.0 * v[2];
    const f64 c = 3.0 * (v[1] - v[0]);
    constexpr f64 kEps = 128.0 * std::numeric_limits<f64>::epsilon();
    std::array<f64, 4> cuts{0.};
    size_t nCuts = 1;
    const auto addCut = [&](f64 t) {
        if (t > 0. && t < 1.) cuts[nCuts++] = t;
    };
    const f64 A = 3.0 * a;
    const f64 B = 2.0 * b;
    const f64 C = c;
    if (std::abs(A) < kEps) {
        if (std::abs(B) > kEps) addCut(-C / B);
    } else {
        const f64 d = B * B - 4.0 * A * C;
        if (d >= 0.0) {
            const f64 q = -0.5 * (B + (B < 0.0 ? -1.0 : 1.0) * std::sqrt(d));
            if (q != 0.0) {
                addCut(q / A);
                addCut(C / q);
            } else {
                addCut(-B / (2.0 * A));
            }
        }
    }

    if (nCuts == 3 && cuts[1] > cuts[2]) std::swap(cuts[1], cuts[2]);
    cuts[nCuts++] = 1.;
    CubicParameters out;
    const auto add = [&](f64 t) {
        if (!out.count || t - out.values[out.count - 1] > separation) out.values[out.count++] = t;
    };
    f64 end = v[0];
    for (size_t i = 1; i < nCuts; ++i) {
        f64 lo = cuts[i - 1], hi = cuts[i];
        f64 f = end;
        if (std::abs(f) <= kEps || (includeStationary && i > 1)) add(lo);
        end = at(hi);
        if (!f || !end || (f < 0.) == (end < 0.)) continue;
        if (nCuts == 2 && std::abs(A) <= kEps && std::abs(B) <= kEps) {
            // The affine interpolant is already within evaluation roundoff.
            add(f / (f - end));
            continue;
        }
        for (;;) {
            const f64 mid = (lo + hi) * 0.5;
            if (mid == lo || mid == hi) break;
            const f64 g = at(mid);
            if (!g) { lo = hi = mid; break; }
            if ((f < 0.) != (g < 0.)) {
                hi = mid;
            } else {
                lo = mid;
                f = g;
            }
        }
        add((lo + hi) * 0.5);
    }
    if (std::abs(end) <= kEps) add(1.);
    return out;
}

} // namespace

CubicParameters cubicBernsteinRoots(const std::array<f64, 4>& vIn, f64 separation,
                                    bool includeStationary) {
    const f64 scale = std::max({std::abs(vIn[0]), std::abs(vIn[1]), std::abs(vIn[2]), std::abs(vIn[3])});
    if (!(scale > 0.0) || !std::isfinite(scale)) return {};
    const std::array<f64, 4> v = {vIn[0] / scale, vIn[1] / scale, vIn[2] / scale, vIn[3] / scale};
    auto at = [&](f64 t) -> f64 {
        const f64 s = 1.0 - t;
        return s * s * s * v[0] + 3.0 * s * s * t * v[1] + 3.0 * s * t * t * v[2] + t * t * t * v[3];
    };

    return solveCubic(v, at, separation, includeStationary);
}

InteriorTurns stationaryParameters(const Vec3d cp[4]) {
    InteriorTurns result;
    auto& outRoots = result.stationary;
    const f64 extent = std::max({
        hypot3(cp[1] - cp[0]),
        hypot3(cp[2] - cp[1]),
        hypot3(cp[3] - cp[2]),
    });
    const f64 tolerance = 1e-9 * std::max(1., extent);
    // At a speed minimum the turn radius is |P'|^2 / |P''|. Each
    // acceleration control has length <= 12 * extent. Exclude axes that
    // put the entire velocity hull safely outside a sub-resolution turn.
    const f64 precision = 64. * DBL_EPSILON * extent;
    const f64 cutoff = std::max(tolerance, std::sqrt((4. / 3.) * precision * extent));
    for (i32 axis = 0; axis < 3; ++axis) {
        const f64 a = (axis == 0 ? cp[1].x - cp[0].x : axis == 1 ? cp[1].y - cp[0].y : cp[1].z - cp[0].z);
        const f64 b = (axis == 0 ? cp[2].x - cp[1].x : axis == 1 ? cp[2].y - cp[1].y : cp[2].z - cp[1].z);
        const f64 c = (axis == 0 ? cp[3].x - cp[2].x : axis == 1 ? cp[3].y - cp[2].y : cp[3].z - cp[2].z);
        if (std::min({a, b, c}) > cutoff || std::max({a, b, c}) < -cutoff) return result;
    }
    // Velocity is a quadratic Bezier. Its dot product with acceleration
    // gives the cubic derivative of squared speed, up to a positive factor.
    const Vec3d a = cp[1] - cp[0], b = cp[2] - cp[1], c = cp[3] - cp[2];
    const Vec3d d = b - a, e = c - b;
    std::array<f64, 4> v{dot(a, d), (dot(a, e) + 2. * dot(b, d)) / 3.,
                        (2. * dot(b, e) + dot(c, d)) / 3., dot(c, e)};
    const f64 scale = std::max({std::abs(v[0]), std::abs(v[1]), std::abs(v[2]), std::abs(v[3])});
    if (!(scale > 0.) || !std::isfinite(scale)) return result;
    for (auto& value : v) value /= scale;
    // Keep velocity factored when testing sign near a multiple root.
    const auto velocity = [&](f64 t) {
        const f64 s = 1. - t;
        return (a * s + b * t) * s + (b * s + c * t) * t;
    };
    const auto at = [&](f64 t) { return dot(velocity(t), d * (1. - t) + e * t) / scale; };
    const auto roots = solveCubic(v, at, 0., false);
    const f64 roundoff = 8. * DBL_EPSILON * extent;
    for (size_t i = 0; i < roots.size(); ++i) {
        const f64 t = roots[i];
        if (t <= 0. || t >= 1.) continue;
        const f64 speed = hypot3(velocity(t));
        if (speed > cutoff) continue;
        const f64 lo = i ? roots[i - 1] : 0., hi = i + 1 < roots.size() ? roots[i + 1] : 1.;
        if (at((lo + t) * .5) > 0. || at((t + hi) * .5) < 0.) continue;
        // P' = 3V and P'' = 6D. A nonzero turn too narrow to place
        // distinct samples uses the same precision check as short handles.
        if (speed > roundoff && 3. * speed * speed <= 2. * precision * hypot3(d * (1. - t) + e * t)) {
            result.narrow = true;
        }
        if (3. * speed > tolerance) continue;
        if (!outRoots.empty()) {
            // Cancellation can split a double zero. Distinguish the minima
            // only when the intervening velocity rises above roundoff.
            const f64 mid = (outRoots.back() + t) * .5;
            if (hypot3(velocity(mid)) <= roundoff) {
                outRoots.back() = mid;
                continue;
            }
        }
        outRoots.push_back(t);
    }
    return result;
}

static void fitCubicBreaks(const Vec3d rel[4], f64 angle, std::vector<AdaptiveBreak>& outBreaks, FitScratch& scratch) {
    const auto turns = stationaryParameters(rel);
    const auto& stationary = turns.stationary;
    std::vector<AdaptiveBreak> nearBreaks;
    const bool hasNear = nearStationarySubdivide(rel, angle, turns, nearBreaks);
    if (hasNear && (nearBreaks.size() <= 2 || (nearBreaks[0].flags & kBreakFlagPrecisionLimited) != 0u)) {
        outBreaks = std::move(nearBreaks);
        return;
    }

    const TurnRate rate(rel);

    auto& table = scratch.table;
    table.clear();
    table.push_back({0., 0., rate(0.)});
    const auto append = [&](f64 end) {
        const auto start = table.back();
        if (end > start.t) turnIntegralRate(rate, start.t, end, start.slope, rate(end), 1e-9, &table);
    };
    for (f64 stop : stationary) append(stop);
    append(1.);
    const f64 total = table.back().theta;

    if (hasNear && total > 2.0 * kPiD + 1e-6) {
        outBreaks = std::move(nearBreaks);
        return;
    }

    const f64 limit = angle * kPiD / 180.0;
    const i64 countInit = std::max<i64>(1, static_cast<i64>(std::ceil(total / limit - 1e-10)));
    auto& ts = scratch.ts;
    ts.clear();
    ts.reserve(static_cast<size_t>(countInit) + stationary.size() + 2);
    ts.push_back(0.0);
    for (i64 k = 1; k < countInit; ++k) {
        ts.push_back(splineTurnParameter(rate, table, total, static_cast<f64>(k) * total / static_cast<f64>(countInit)));
    }
    if (!stationary.empty()) {
        // A nearby sampling knot yields to the true stationary parameter.
        // Never coalesce distinct stationary points with one another.
        std::erase_if(ts, [&](f64 t) {
            return t > 0. && std::ranges::any_of(stationary, [&](f64 st) { return std::abs(st - t) < 1e-7; });
        });
        ts.insert(ts.end(), stationary.begin(), stationary.end());
    }
    ts.push_back(1.0);
    std::sort(ts.begin(), ts.end());

    if (stationary.empty() && countInit > 1) {
        ChordFit fit = balanceChordTurns(rel, std::move(ts), limit, scratch);
        i64 count = countInit;
        auto improve = [&](ChordFit&& trial) {
            const bool over = fit.excess > 1e-6;
            const bool trialOver = trial.excess > 1e-6;
            const bool better = (over != trialOver)
                ? !trialOver
                : (over ? trial.excess < fit.excess : trial.error < fit.error);
            if (better) fit = std::move(trial);
        };
        std::vector<f64> seed;
        for (i32 pass = 0; pass < 10 && (fit.excess > 1e-6 || fit.error > (pass < 4 ? 1e-5 : 1e-4)); ++pass) {
            count = pass < 4 ? count + 1 : std::max<i64>(count + 1, static_cast<i64>(std::ceil(static_cast<f64>(count) * 1.12)));
            seed.clear();
            seed.reserve(static_cast<size_t>(count) + 1);
            seed.push_back(0.0);
            for (i64 j = 1; j < count; ++j) {
                seed.push_back(splineTurnParameter(rate, table, total, static_cast<f64>(j) * total / static_cast<f64>(count)));
            }
            seed.push_back(1.0);
            improve(balanceChordTurns(rel, seed, limit, scratch));
            if (fit.error > 0.001 && pass < 3) {
                for (f64 bias : {-0.45, 0.45}) {
                    seed.clear();
                    seed.push_back(0.0);
                    for (i64 j = 1; j < count; ++j) {
                        seed.push_back(splineTurnParameter(rate, table, total, (static_cast<f64>(j) + bias) * total / static_cast<f64>(count)));
                    }
                    seed.push_back(1.0);
                    improve(balanceChordTurns(rel, seed, limit, scratch));
                }
            }
        }
        ts = std::move(fit.ts);
    }

    outBreaks.resize(ts.size());
    for (size_t k = 0; k < ts.size(); ++k) {
        const f64 t = ts[k];
        const bool isStat = std::ranges::find(stationary, t) != stationary.end();
        outBreaks[k] = {t, isStat ? kBreakFlagStationary : static_cast<u8>(0u)};
    }
}

struct AdaptiveBatch::Workspace {
    FitScratch fit;
    std::vector<AdaptiveBreak> breaks;
};

AdaptiveBatch::AdaptiveBatch() = default;
AdaptiveBatch::~AdaptiveBatch() = default;

std::span<const AdaptiveBreak> AdaptiveBatch::sample(const Vec3d cp[4], f64 angleDeg) {
    for (i32 k = 0; k < 4; ++k) {
        if (!isFiniteVec(cp[k])) return {};
    }
    const f64 angle = normalizeAngleDeg(angleDeg);
    const Vec3d h1{cp[1].x * 0.5 - cp[0].x * 0.5, cp[1].y * 0.5 - cp[0].y * 0.5, cp[1].z * 0.5 - cp[0].z * 0.5};
    const Vec3d h2{cp[2].x * 0.5 - cp[0].x * 0.5, cp[2].y * 0.5 - cp[0].y * 0.5, cp[2].z * 0.5 - cp[0].z * 0.5};
    const Vec3d h3{cp[3].x * 0.5 - cp[0].x * 0.5, cp[3].y * 0.5 - cp[0].y * 0.5, cp[3].z * 0.5 - cp[0].z * 0.5};
    const f64 maxC = std::max({
        std::abs(h1.x), std::abs(h1.y), std::abs(h1.z),
        std::abs(h2.x), std::abs(h2.y), std::abs(h2.z),
        std::abs(h3.x), std::abs(h3.y), std::abs(h3.z),
    });
    if (!std::isfinite(maxC) || maxC == 0.0) {
        static constexpr AdaptiveBreak endpoints[] = {{0., kBreakFlagHasPrecisionLimited}, {1., kBreakFlagHasPrecisionLimited}};
        return endpoints;
    }
    const Vec3d rel[4] = {
        {0.0, 0.0, 0.0},
        {h1.x / maxC, h1.y / maxC, h1.z / maxC},
        {h2.x / maxC, h2.y / maxC, h2.z / maxC},
        {h3.x / maxC, h3.y / maxC, h3.z / maxC},
    };

    // Reuse only the knot parameters. Both hosts recompute positions and
    // tangents from the authored Float64 controls, even on a cache hit.
    using Key = std::array<u64, 10>;
    struct Hash {
        size_t operator()(const Key& key) const noexcept {
            u64 h = 0;
            for (u64 v : key) h = std::rotl(h ^ v, 27) * 0x9e3779b97f4a7c15ULL;
            return static_cast<size_t>(h ^ (h >> 32));
        }
    };
    const Key key = std::bit_cast<Key>(std::array{
        angle, rel[1].x, rel[1].y, rel[1].z, rel[2].x, rel[2].y, rel[2].z, rel[3].x, rel[3].y, rel[3].z});
    static thread_local std::unordered_map<Key, std::vector<AdaptiveBreak>, Hash> cache;
    static thread_local size_t bytes = 0;
    if (auto it = cache.find(key); it != cache.end()) return it->second;
    if (!workspace) workspace = std::make_unique<Workspace>();
    auto& outBreaks = workspace->breaks;
    fitCubicBreaks(rel, angle, outBreaks, workspace->fit);
    constexpr size_t budget = 512 * 1024;
    const size_t charge = sizeof(decltype(cache)::value_type) + 4 * sizeof(void*) + outBreaks.size() * sizeof(AdaptiveBreak);
    if (charge <= budget) {
        if (bytes + charge > budget) {
            cache.clear();
            bytes = 0;
        }
        cache.emplace(key, outBreaks);
        bytes += charge;
    }
    return outBreaks;
}

std::span<const AdaptiveBreak> segmentKnots(const Vec3d cp[4], Vec3d ha, Vec3d hb, f64 angleDeg,
                                            AdaptiveBatch& batch) {
    static constexpr AdaptiveBreak endpoints[] = {
        {0., kBreakFlagHasPrecisionLimited}, {1., kBreakFlagHasPrecisionLimited}
    };
    if (!isFiniteVec(cp[0]) || !isFiniteVec(cp[3]) || !isFiniteVec(ha) || !isFiniteVec(hb)) return {};
    if (isStraightCubic(cp[0], cp[3], ha, hb)) return endpoints;
    return batch.sample(cp, angleDeg);
}

bool sampleCubicSegment(const Vec3d& p0,
                        const Vec3d& p3,
                        const Vec3d& ha,
                        const Vec3d& hb,
                        f64 angleDeg,
                        std::vector<SampledCubicPoint>& out) {
    out.clear();
    const Vec3d cp[4] = {p0, p0 + ha, p3 + hb, p3};
    AdaptiveBatch batch;
    const auto breaks = segmentKnots(cp, ha, hb, angleDeg, batch);
    if (breaks.empty()) return false;
    out.resize(breaks.size());
    for (size_t i = 0; i < breaks.size(); ++i) {
        const f64 t = breaks[i].t;
        out[i] = {t, cubicPoint(cp, t), breaks[i].flags};
    }
    return true;
}

bool sampleSplineCagePaths(const SplineCageData& cage,
                           f64 coordScale,
                           std::vector<spline_edit::SampledPolyline>& outPaths) {
    outPaths.clear();
    if (!std::isfinite(coordScale) || coordScale <= 0.0) return false;
    outPaths.resize(cage.sequences.size());
    std::vector<SampledCubicPoint> segSamples;
    for (size_t i = 0; i < cage.sequences.size(); ++i) {
        const auto& seq = cage.sequences[i];
        auto& dst = outPaths[i];
        dst.closed = seq.closed;
        for (u32 segIdx : seq.segments) {
            if (segIdx >= cage.segments.size()) return false;
            const auto& seg = cage.segments[segIdx];
            if (seg.a >= cage.vertices.size() || seg.b >= cage.vertices.size()) return false;
            const Vec3d p0 = cage.vertices[seg.a].pos * coordScale;
            const Vec3d p3 = cage.vertices[seg.b].pos * coordScale;
            const Vec3d ha = seg.ha * coordScale;
            const Vec3d hb = seg.hb * coordScale;
            const f64 angle = segmentAngle(cage, seg);
            if (!sampleCubicSegment(p0, p3, ha, hb, angle, segSamples)) return false;
            dst.points.reserve(dst.points.size() + segSamples.size());
            for (const auto& s : segSamples) dst.points.push_back(s.position);
        }
    }
    return true;
}

void computeOrganicEdgeDensity(f64 dx, f64 dy, f64 dz,
                               f64 ax, f64 ay, f64 az,
                               f64 bx, f64 by, f64 bz,
                               f64 out[kOrganicDensitySteps]) {
    const f64 mx = dx + bx - ax;
    const f64 my = dy + by - ay;
    const f64 mz = dz + bz - az;
    f64 px = 0.0, py = 0.0, pz = 0.0;
    f64 total = 0.0, turn = 0.0;
    f64 tx = ax, ty = ay, tz = az;
    if (tx == 0.0 && ty == 0.0 && tz == 0.0) {
        tx = mx; ty = my; tz = mz;
    }
    f64 turns[kOrganicDensitySteps];
    constexpr f64 invN = 1.0 / static_cast<f64>(kOrganicDensitySteps);
    for (u32 j = 1; j <= kOrganicDensitySteps; ++j) {
        const f64 t = static_cast<f64>(j) * invN;
        const f64 s = 1.0 - t;
        const f64 u = 3.0 * s * s * t;
        const f64 v = 3.0 * s * t * t;
        const f64 w = v + t * t * t;
        const f64 cx = u * ax + v * bx + w * dx;
        const f64 cy = u * ay + v * by + w * dy;
        const f64 cz = u * az + v * bz + w * dz;
        const f64 ddx = cx - px, ddy = cy - py, ddz = cz - pz;
        total += std::sqrt(ddx * ddx + ddy * ddy + ddz * ddz);
        px = cx; py = cy; pz = cz;
        f64 vx = s * s * ax + 2.0 * s * t * mx - t * t * bx;
        f64 vy = s * s * ay + 2.0 * s * t * my - t * t * by;
        f64 vz = s * s * az + 2.0 * s * t * mz - t * t * bz;
        if (j == kOrganicDensitySteps && bx == 0.0 && by == 0.0 && bz == 0.0) {
            vx = mx; vy = my; vz = mz;
        }
        if (vx != 0.0 || vy != 0.0 || vz != 0.0) {
            const f64 ex = ty * vz - tz * vy;
            const f64 ey = tz * vx - tx * vz;
            const f64 ez = tx * vy - ty * vx;
            const f64 sn = std::sqrt(ex * ex + ey * ey + ez * ez);
            turn += std::atan2(sn, tx * vx + ty * vy + tz * vz);
            tx = vx; ty = vy; tz = vz;
        }
        turns[j - 1] = turn;
        out[j - 1] = total;
    }
    const f64 bend = std::min(0.65, turn * 0.5);
    const f64 sc = turn != 0.0 ? bend / turn : 0.0;
    for (u32 j = 0; j < kOrganicDensitySteps; ++j) {
        out[j] = total > 0.0
            ? (1.0 - bend) * out[j] / total + sc * turns[j]
            : static_cast<f64>(j + 1) * invN;
    }
    out[kOrganicDensitySteps - 1] = 1.0;
}

bool packOrganicEdgeDensities(const f32* verts,
                              u32 vertCount,
                              f32* edges,
                              u32 edgeCount,
                              u32 start,
                              u32 end) {
    if (!verts || !edges) return edgeCount == 0u || start >= end;
    if (start >= end) return true;
    if (end > edgeCount) return false;
    f64 tmp[kOrganicDensitySteps];
    for (u32 i = start; i < end; ++i) {
        const size_t k = static_cast<size_t>(i) * 8u;
        const u32 ia = std::bit_cast<u32>(edges[k + 3u]);
        const u32 ib = std::bit_cast<u32>(edges[k + 7u]);
        if (ia >= vertCount || ib >= vertCount) return false;
        const size_t a = static_cast<size_t>(ia) * 4u;
        const size_t b = static_cast<size_t>(ib) * 4u;
        const size_t offset = static_cast<size_t>(edgeCount) * 8u + static_cast<size_t>(i) * kOrganicDensitySteps;
        const f64 dx = static_cast<f64>(verts[b]) - static_cast<f64>(verts[a]);
        const f64 dy = static_cast<f64>(verts[b + 1u]) - static_cast<f64>(verts[a + 1u]);
        const f64 dz = static_cast<f64>(verts[b + 2u]) - static_cast<f64>(verts[a + 2u]);
        const f64 ax = static_cast<f64>(edges[k]);
        const f64 ay = static_cast<f64>(edges[k + 1u]);
        const f64 az = static_cast<f64>(edges[k + 2u]);
        const f64 bx = static_cast<f64>(edges[k + 4u]);
        const f64 by = static_cast<f64>(edges[k + 5u]);
        const f64 bz = static_cast<f64>(edges[k + 6u]);
        const f64 h2 = std::max(ax * ax + ay * ay + az * az, bx * bx + by * by + bz * bz);
        if (h2 <= 1e-12 * (dx * dx + dy * dy + dz * dz)) {
            std::fill_n(edges + offset, kOrganicDensitySteps, 0.0f);
            continue;
        }
        computeOrganicEdgeDensity(dx, dy, dz, ax, ay, az, bx, by, bz, tmp);
        for (u32 j = 0; j < kOrganicDensitySteps; ++j) {
            edges[offset + j] = static_cast<f32>(tmp[j]);
        }
    }
    return true;
}

} // namespace frame::spline_sampling
