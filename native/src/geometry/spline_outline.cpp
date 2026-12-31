#if defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

#include "geometry/spline_outline.hpp"
#include "geometry/incident_rows.hpp"
#include <span>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace frame::spline_outline {
namespace {

constexpr f64 kEps = std::numeric_limits<f64>::epsilon();
constexpr f64 kTau = 6.283185307179586;

inline f64 hypot2(f64 a, f64 b) {
    const f64 ma = std::abs(a);
    const f64 mb = std::abs(b);
    const f64 hi = ma >= mb ? ma : mb;
    if (hi == 0.0) return 0.0;
    const f64 lo = ma >= mb ? mb : ma;
    const f64 r = lo / hi;
    return hi * std::sqrt(1.0 + r * r);
}

inline f64 hypot3(f64 a, f64 b, f64 c) {
    const f64 ma = std::abs(a);
    const f64 mb = std::abs(b);
    const f64 mc = std::abs(c);
    f64 hi = ma >= mb ? ma : mb;
    if (mc > hi) hi = mc;
    if (hi == 0.0) return 0.0;
    if (!std::isfinite(hi)) return std::hypot(a, std::hypot(b, c));
    const f64 r0 = a / hi;
    const f64 r1 = b / hi;
    const f64 r2 = c / hi;
    // Match V8 Neumaier summation order for 3-arg Math.hypot.
    f64 sum = 0.0;
    f64 comp = 0.0;
    const f64 vals[3] = {r0 * r0, r1 * r1, r2 * r2};
    for (int i = 0; i < 3; ++i) {
        const f64 s = vals[i];
        const f64 t = sum + s;
        comp += std::abs(sum) >= std::abs(s) ? (sum - t) + s : (s - t) + sum;
        sum = t;
    }
    return hi * std::sqrt(sum + comp);
}

inline Vec2d add2(Vec2d a, Vec2d b) { return {a.x + b.x, a.y + b.y}; }
inline Vec2d sub2(Vec2d a, Vec2d b) { return {a.x - b.x, a.y - b.y}; }
inline Vec2d mul2(Vec2d a, f64 s) { return {a.x * s, a.y * s}; }
inline f64 dot2(Vec2d a, Vec2d b) { return a.x * b.x + a.y * b.y; }
inline f64 len2(Vec2d a) { return hypot2(a.x, a.y); }
inline Vec2d unit2(Vec2d a) {
    const f64 l = len2(a);
    return l > 1e-30 ? mul2(a, 1.0 / l) : Vec2d{0.0, 0.0};
}
inline Vec2d mix2(Vec2d a, Vec2d b, f64 t) { return add2(mul2(a, 1.0 - t), mul2(b, t)); }
inline f64 dist2(Vec2d a, Vec2d b) { return len2(sub2(a, b)); }

inline std::array<Vec2d, 4> line2(Vec2d a, Vec2d b) { return {a, a, b, b}; }

inline Vec2d deriv2(const std::array<Vec2d, 4>& c, f64 t) {
    const f64 s = 1.0 - t;
    return {
        3.0 * (s * s * (c[1].x - c[0].x) + 2.0 * s * t * (c[2].x - c[1].x) + t * t * (c[3].x - c[2].x)),
        3.0 * (s * s * (c[1].y - c[0].y) + 2.0 * s * t * (c[2].y - c[1].y) + t * t * (c[3].y - c[2].y)),
    };
}

inline Vec2d second2(const std::array<Vec2d, 4>& c, f64 t) {
    return {
        6.0 * ((1.0 - t) * (c[2].x - 2.0 * c[1].x + c[0].x) + t * (c[3].x - 2.0 * c[2].x + c[1].x)),
        6.0 * ((1.0 - t) * (c[2].y - 2.0 * c[1].y + c[0].y) + t * (c[3].y - 2.0 * c[2].y + c[1].y)),
    };
}

inline std::pair<std::array<Vec2d, 4>, std::array<Vec2d, 4>> split2(const std::array<Vec2d, 4>& c, f64 t) {
    const Vec2d a = mix2(c[0], c[1], t);
    const Vec2d b = mix2(c[1], c[2], t);
    const Vec2d d = mix2(c[2], c[3], t);
    const Vec2d e = mix2(a, b, t);
    const Vec2d f = mix2(b, d, t);
    const Vec2d g = mix2(e, f, t);
    return {{{c[0], a, e, g}}, {{g, f, d, c[3]}}};
}

inline OutlineTrace edgeTrace(const OutlineTrace& src, f64 a, f64 b) {
    if (!src.present) return OutlineTrace{};
    OutlineTrace out = src;
    out.t0 = src.t0 + (src.t1 - src.t0) * a;
    out.t1 = src.t0 + (src.t1 - src.t0) * b;
    return out;
}

inline f64 jsSign(f64 v) {
    if (v > 0.0) return 1.0;
    if (v < 0.0) return -1.0;
    return 0.0;
}

inline u64 normF64Bits(f64 v) {
    if (v == 0.0) v = 0.0; // -0.0 -> +0.0 matching JS stringification
    u64 bits = 0;
    std::memcpy(&bits, &v, sizeof(u64));
    return bits;
}

struct Vec2BitsHash {
    size_t operator()(const std::pair<u64, u64>& k) const noexcept {
        u64 h = k.first ^ (k.second + 0x9e3779b97f4a7c15ull + (k.first << 6) + (k.first >> 2));
        h = (h ^ (h >> 30)) * 0xbf58476d1ce4e5b9ull;
        h = (h ^ (h >> 27)) * 0x94d049bb133111ebull;
        return static_cast<size_t>(h ^ (h >> 31));
    }
};

struct I64PairHash {
    size_t operator()(const std::pair<i64, i64>& k) const noexcept {
        u64 a = static_cast<u64>(k.first);
        u64 b = static_cast<u64>(k.second);
        u64 h = a ^ (b + 0x9e3779b97f4a7c15ull + (a << 6) + (a >> 2));
        h = (h ^ (h >> 30)) * 0xbf58476d1ce4e5b9ull;
        return static_cast<size_t>(h ^ (h >> 27));
    }
};

struct U32PairHash {
    size_t operator()(const std::pair<u32, u32>& k) const noexcept {
        u64 x = (static_cast<u64>(k.first) << 32) | static_cast<u64>(k.second);
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
        return static_cast<size_t>(x ^ (x >> 31));
    }
};

template <typename Vec, typename DotFn, typename SubFn, typename AddFn, typename MulFn, typename LenFn, typename ZeroVec>
void fitCubicGeneric(const Vec& p0,
                     const Vec& p3,
                     const Vec& tanA,
                     const Vec& tanB,
                     const std::vector<Vec>& samplePts,
                     const std::vector<f64>& sampleTs,
                     const std::vector<f64>& sampleWs,
                     i32 iterations,
                     bool hasSeed,
                     const std::array<f64, 2>& seed,
                     std::array<Vec, 4>& outCp,
                     std::array<f64, 2>& outLengths,
                     f64& outMaxError,
                     f64& outRmsError,
                     DotFn dotFn,
                     SubFn subFn,
                     AddFn addFn,
                     MulFn mulFn,
                     LenFn lenFn,
                     ZeroVec zeroVec) {
    f64 scale = std::max(lenFn(subFn(p3, p0)), 1e-30);
    for (const auto& q : samplePts) {
        scale = std::max(scale, lenFn(subFn(q, p0)));
    }
    auto divBy = [&](const Vec& v, f64 s) -> Vec {
        Vec out = v;
        if constexpr (requires { out.z; }) { out.x /= s; out.y /= s; out.z /= s; }
        else { out.x /= s; out.y /= s; }
        return out;
    };
    const Vec end = divBy(subFn(p3, p0), scale);
    const size_t n = samplePts.size();
    std::vector<Vec> sp(n);
    std::vector<f64> su(n);
    std::vector<f64> sw(n);
    for (size_t i = 0; i < n; ++i) {
        sp[i] = divBy(subFn(samplePts[i], p0), scale);
        su[i] = sampleTs[i];
        sw[i] = sampleWs[i];
    }

    auto make = [&](f64 a, f64 b) -> std::array<Vec, 4> {
        return {zeroVec, mulFn(tanA, a), subFn(end, mulFn(tanB, b)), end};
    };
    auto evalVal = [&](const std::array<Vec, 4>& cp, f64 t) -> Vec {
        const f64 s = 1.0 - t;
        auto evalComp = [&](f64 c0, f64 c1, f64 c2, f64 c3) {
            return s * s * s * c0 + 3.0 * s * s * t * c1 + 3.0 * s * t * t * c2 + t * t * t * c3;
        };
        Vec out = zeroVec;
        if constexpr (requires { out.z; }) {
            out.x = evalComp(cp[0].x, cp[1].x, cp[2].x, cp[3].x);
            out.y = evalComp(cp[0].y, cp[1].y, cp[2].y, cp[3].y);
            out.z = evalComp(cp[0].z, cp[1].z, cp[2].z, cp[3].z);
        } else {
            out.x = evalComp(cp[0].x, cp[1].x, cp[2].x, cp[3].x);
            out.y = evalComp(cp[0].y, cp[1].y, cp[2].y, cp[3].y);
        }
        return out;
    };
    auto evalDer = [&](const std::array<Vec, 4>& cp, f64 t) -> Vec {
        const f64 s = 1.0 - t;
        return mulFn(addFn(addFn(mulFn(subFn(cp[1], cp[0]), s * s),
                                 mulFn(subFn(cp[2], cp[1]), 2.0 * s * t)),
                           mulFn(subFn(cp[3], cp[2]), t * t)),
                     3.0);
    };
    auto evalSec = [&](const std::array<Vec, 4>& cp, f64 t) -> Vec {
        const f64 s = 1.0 - t;
        const Vec d0 = addFn(subFn(cp[2], mulFn(cp[1], 2.0)), cp[0]);
        const Vec d1 = addFn(subFn(cp[3], mulFn(cp[2], 2.0)), cp[1]);
        return mulFn(addFn(mulFn(d0, s), mulFn(d1, t)), 6.0);
    };

    auto solve = [&](const std::array<Vec, 4>* current) -> std::array<f64, 2> {
        f64 aa = 0.0, ab = 0.0, bb = 0.0, ar = 0.0, br = 0.0;
        for (size_t i = 0; i < n; ++i) {
            const f64 t = su[i];
            const f64 s = 1.0 - t;
            const f64 u = 3.0 * s * s * t;
            const f64 v = -3.0 * s * t * t;
            Vec U = mulFn(tanA, u);
            Vec V = mulFn(tanB, v);
            Vec R = zeroVec;
            if constexpr (requires { R.z; }) {
                R.x = sp[i].x - end.x * t * t * (3.0 - 2.0 * t);
                R.y = sp[i].y - end.y * t * t * (3.0 - 2.0 * t);
                R.z = sp[i].z - end.z * t * t * (3.0 - 2.0 * t);
            } else {
                R.x = sp[i].x - end.x * t * t * (3.0 - 2.0 * t);
                R.y = sp[i].y - end.y * t * t * (3.0 - 2.0 * t);
            }
            if (current) {
                const Vec D = evalDer(*current, t);
                const f64 L = dotFn(D, D);
                if (L > 1e-20) {
                    auto proj = [&](const Vec& W) -> Vec {
                        const f64 f = dotFn(W, D) / L;
                        return subFn(W, mulFn(D, f));
                    };
                    U = proj(U);
                    V = proj(V);
                    R = proj(R);
                }
            }
            const f64 w = sw[i];
            aa += w * dotFn(U, U);
            ab += w * dotFn(U, V);
            bb += w * dotFn(V, V);
            ar += w * dotFn(U, R);
            br += w * dotFn(V, R);
        }
        const f64 det = aa * bb - ab * ab;
        std::array<std::array<f64, 2>, 3> cands{};
        size_t candCount = 2;
        cands[0] = {0.0, std::max(0.0, br / (bb != 0.0 ? bb : 1.0))};
        cands[1] = {std::max(0.0, ar / (aa != 0.0 ? aa : 1.0)), 0.0};
        if (det > 1e-14 * aa * bb) {
            const f64 a = (ar * bb - br * ab) / det;
            const f64 b = (br * aa - ar * ab) / det;
            if (a >= 0.0 && b >= 0.0) cands[candCount++] = {a, b};
        }
        auto energyAB = [&](const std::array<f64, 2>& q) {
            const f64 a = q[0], b = q[1];
            return aa * a * a + 2.0 * ab * a * b + bb * b * b - 2.0 * (ar * a + br * b);
        };
        std::array<f64, 2> best = cands[0];
        f64 bestE = energyAB(best);
        for (size_t i = 1; i < candCount; ++i) {
            const f64 e = energyAB(cands[i]);
            if (e < bestE) {
                best = cands[i];
                bestE = e;
            }
        }
        return best;
    };

    auto project = [&](const std::array<Vec, 4>& cp, const std::vector<f64>& params) -> std::vector<f64> {
        std::vector<f64> out(n);
        for (size_t i = 0; i < n; ++i) {
            f64 u = params[i];
            const f64 lo = i > 0 ? (params[i - 1] + u) * 0.5 : 0.0;
            const f64 hi = (i + 1 < n) ? (u + params[i + 1]) * 0.5 : 1.0;
            for (int iter = 0; iter < 3; ++iter) {
                const Vec r = subFn(evalVal(cp, u), sp[i]);
                const Vec v = evalDer(cp, u);
                const Vec accel = evalSec(cp, u);
                const f64 speed = dotFn(v, v);
                const f64 curv = dotFn(r, accel);
                const f64 num = dotFn(r, v);
                const f64 den = speed + curv;
                if (!(den > 1e-20)) break;
                const f64 next = std::max(lo, std::min(hi, u - num / den));
                if (std::abs(next - u) < 1e-10) break;
                u = next;
            }
            out[i] = u;
        }
        return out;
    };

    auto energy = [&](const std::array<Vec, 4>& cp, const std::vector<f64>& U) -> f64 {
        f64 sum = 0.0;
        for (size_t i = 0; i < n; ++i) {
            const Vec r = subFn(evalVal(cp, U[i]), sp[i]);
            sum += sw[i] * dotFn(r, r);
        }
        return sum;
    };

    std::array<f64, 2> lengths = hasSeed
        ? std::array<f64, 2>{seed[0] / scale, seed[1] / scale}
        : solve(nullptr);
    for (i32 pass = 0; pass < iterations; ++pass) {
        const auto cp = make(lengths[0], lengths[1]);
        const std::vector<f64> parameters = project(cp, su);
        su = parameters;
        const f64 cost = energy(cp, parameters);
        const auto next = solve(&cp);
        const std::array<f64, 2> step{next[0] - lengths[0], next[1] - lengths[1]};
        const f64 limit = std::max({0.1, lengths[0], lengths[1]}) * 0.5;
        f64 fraction = std::min(1.0, limit / std::max({std::abs(step[0]), std::abs(step[1]), 1e-30}));
        bool accepted = false;
        for (int trial = 0; trial < 5; ++trial, fraction *= 0.5) {
            const std::array<f64, 2> cand{lengths[0] + fraction * step[0], lengths[1] + fraction * step[1]};
            const auto curve = make(cand[0], cand[1]);
            const std::vector<f64> U = project(curve, parameters);
            if (energy(curve, U) < cost) {
                lengths = cand;
                su = U;
                accepted = true;
                break;
            }
        }
        if (!accepted) break;
    }

    const auto cp = make(lengths[0], lengths[1]);
    f64 maxError = 0.0;
    f64 sum = 0.0;
    f64 weight = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const Vec r = subFn(evalVal(cp, su[i]), sp[i]);
        const f64 e = dotFn(r, r);
        maxError = std::max(maxError, std::sqrt(e) * scale);
        sum += sw[i] * e;
        weight += sw[i];
    }
    for (int i = 0; i < 4; ++i) {
        outCp[i] = addFn(p0, mulFn(cp[i], scale));
    }
    outLengths = {lengths[0] * scale, lengths[1] * scale};
    outMaxError = maxError;
    outRmsError = scale * std::sqrt(sum / (weight != 0.0 ? weight : 1.0));
}

bool flatEnough(const std::array<Vec2d, 4>& c, f64 tol) {
    const Vec2d d = sub2(c[3], c[0]);
    const f64 l2 = dot2(d, d);
    bool flat = false;
    if (l2 < 1e-28) {
        const f64 mx = std::max({dist2(c[0], c[0]), dist2(c[1], c[0]), dist2(c[2], c[0]), dist2(c[3], c[0])});
        flat = mx <= tol;
    } else {
        const f64 u = dot2(sub2(c[1], c[0]), d) / l2;
        const f64 v = dot2(sub2(c[2], c[0]), d) / l2;
        const f64 mx = std::max(std::abs(cross2(d, sub2(c[1], c[0]))), std::abs(cross2(d, sub2(c[2], c[0]))));
        flat = u >= -1e-12 && v <= 1.0 + 1e-12 && u <= v + 1e-12 && mx <= tol * std::sqrt(l2);
    }
    return flat;
}

bool flatten(const std::array<Vec2d, 4>& cp, f64 tol, std::vector<FlattenedPoint2D>& out,
             std::string* outError, ExpansionBudget heap) {
    out.clear();
    if (!(tol > 0) || !std::isfinite(tol)) {
        if (outError) *outError = "Outline: invalid cubic tolerance";
        return false;
    }
    const auto memoryError = [&] {
        if (outError) *outError = "Outline: curve samples exceed available storage";
        return false;
    };
    if (!heap.reserve(out, 2)) return memoryError();
    out.push_back({cp[0], 0.0});
    struct Arc { std::array<Vec2d, 4> cp; f64 a, b; };
    std::vector<Arc> pending;
    Arc arc{cp, 0.0, 1.0};
    for (;;) {
        if (flatEnough(arc.cp, tol)) {
            if (!heap.grow(out, u64(out.size()) + 1)) return memoryError();
            out.push_back({arc.cp[3], arc.b});
            if (pending.empty()) return true;
            arc = pending.back();
            pending.pop_back();
            continue;
        }
        const f64 m = (arc.a + arc.b) / 2.0;
        if (!(arc.a < m && m < arc.b)) {
            if (outError) *outError = "Outline: cubic interval exceeds floating-point precision";
            return false;
        }
        if (!heap.grow(pending, u64(pending.size()) + 1)) return memoryError();
        const auto q = split2(arc.cp, 0.5);
        pending.push_back({q.second, m, arc.b});
        arc = {q.first, arc.a, m};
    }
}

// Split at the first repeated vertex while keeping the remaining prefix in place.
// A contour with many touching loops needs no recursive copies of its suffix.
void emitSimpleLoops(OutlinePath path, f64 eps, std::vector<OutlinePath>& outLoops) {
    std::unordered_map<std::pair<u64, u64>, size_t, Vec2BitsHash> at;
    const auto key = [&](size_t i) { return std::pair{normF64Bits(path.p[i].x), normF64Bits(path.p[i].y)}; };
    const auto emit = [&](OutlinePath q) {
        if (q.p.size() >= 3 && std::abs(polygonArea2D(q.p)) > eps * eps) outLoops.push_back(std::move(q));
    };
    size_t n = 0;
    for (size_t i = 0; i < path.p.size(); ++i) {
        const auto k = key(i);
        const auto it = at.find(k);
        if (it != at.end()) {
            const size_t begin = it->second;
            OutlinePath loop;
            loop.p.reserve(n - begin);
            loop.traces.reserve(n - begin);
            for (size_t j = begin; j < n; ++j) {
                at.erase(key(j));
                loop.p.push_back(path.p[j]);
                loop.traces.push_back(std::move(path.traces[j]));
            }
            emit(std::move(loop));
            n = begin;
        }
        at.emplace(k, n);
        if (i != n) {
            path.p[n] = path.p[i];
            path.traces[n] = std::move(path.traces[i]);
        }
        ++n;
    }
    path.p.resize(n);
    path.traces.resize(n);
    emit(std::move(path));
}

OutlinePath reversePath(const OutlinePath& q) {
    const size_t n = q.p.size();
    OutlinePath out;
    out.closed = q.closed;
    out.p.assign(q.p.rbegin(), q.p.rend());
    out.traces.resize(n);
    for (size_t i = 0; i < n; ++i) {
        const size_t srcIdx = (n - 2u - i + n) % n;
        if (srcIdx < q.traces.size() && q.traces[srcIdx].present) {
            out.traces[i] = edgeTrace(q.traces[srcIdx], 1.0, 0.0);
        }
    }
    return out;
}

OutlinePath rawOffset(const OutlinePath& loop,
                      f64 delta,
                      f64 miterLimit,
                      const std::unordered_map<std::string, OutlineSourceCurve>* source) {
    const auto& p = loop.p;
    const size_t n = p.size();
    std::vector<Vec2d> normals(n);
    for (size_t i = 0; i < n; ++i) {
        const Vec2d u = unit2(sub2(p[(i + 1) % n], p[i]));
        normals[i] = {u.y, -u.x};
    }
    auto normalAt = [&](const OutlineTrace* trace, bool end, Vec2d fallback) -> Vec2d {
        if (!source || !trace || !trace->present) return fallback;
        auto it = source->find(trace->id);
        if (it == source->end()) return fallback;
        const f64 t = std::max(0.0, std::min(1.0, end ? trace->t1 : trace->t0));
        const f64 dsign = trace->t1 - trace->t0;
        const f64 sg = dsign > 0.0 ? 1.0 : (dsign < 0.0 ? -1.0 : 1.0);
        const Vec2d u = mul2(tangentCubic2D(it->second.cp, t), sg);
        return {u.y, -u.x};
    };

    std::vector<std::vector<Vec2d>> groups(n);
    for (size_t i = 0; i < n; ++i) {
        const size_t prevIdx = (i + n - 1u) % n;
        const OutlineTrace* prev = prevIdx < loop.traces.size() && loop.traces[prevIdx].present ? &loop.traces[prevIdx] : nullptr;
        const OutlineTrace* next = i < loop.traces.size() && loop.traces[i].present ? &loop.traces[i] : nullptr;
        const Vec2d a = normalAt(prev, true, normals[prevIdx]);
        const Vec2d b = normalAt(next, false, normals[i]);
        const f64 si = cross2(a, b);
        const f64 co = std::max(-1.0, std::min(1.0, dot2(a, b)));
        const Vec2d q = p[i];
        const bool smoothSample = prev && next && prev->id == next->id && prev->kind == "curve" &&
                                  next->kind == "curve" && std::abs(prev->t1 - next->t0) < 1e-8;
        auto& g = groups[i];
        if (smoothSample && 1.0 + co > 1e-8) {
            g.push_back(add2(q, mul2(add2(a, b), delta / (1.0 + co))));
        } else if (std::abs(si) < 1e-12 && co > 0.0) {
            g.push_back(add2(q, mul2(b, delta)));
        } else if (si * delta < 0.0) {
            g.push_back(add2(q, mul2(a, delta)));
            g.push_back(q);
            g.push_back(add2(q, mul2(b, delta)));
        } else if (1.0 + co >= 2.0 / (miterLimit * miterLimit)) {
            g.push_back(add2(q, mul2(add2(a, b), delta / (1.0 + co))));
        } else {
            g.push_back(add2(q, mul2(a, delta)));
            g.push_back(add2(q, mul2(b, delta)));
        }
    }

    OutlinePath out;
    out.closed = true;
    for (size_t i = 0; i < n; ++i) {
        const auto& g = groups[i];
        const OutlineTrace* sid = i < loop.traces.size() && loop.traces[i].present ? &loop.traces[i] : nullptr;
        for (size_t j = 0; j < g.size(); ++j) {
            out.p.push_back(g[j]);
            if (j + 1u < g.size()) {
                OutlineTrace tr;
                tr.present = true;
                tr.id = "join:" + (sid ? sid->id : std::to_string(i));
                tr.kind = g.size() == 3u ? "discard" : "join";
                tr.t0 = 0.0;
                tr.t1 = 1.0;
                tr.source = sid ? sid->id : std::string{};
                out.traces.push_back(std::move(tr));
            } else {
                out.traces.push_back(sid ? *sid : OutlineTrace{});
            }
        }
    }
    return out;
}

struct FitSpan {
    std::span<const Vec2d> points;
    Vec2d a, b;
};

bool fitSpan(FitSpan span, f64 tolerance, std::vector<FitSpan>& pending,
             std::vector<OutlinePiece>& out, ExpansionBudget& heap, std::string* outError) {
    const auto P = span.points;
    const auto A = span.a, B = span.b;
    const f64 tol2 = tolerance * tolerance;
    const auto memoryError = [&] {
        if (outError) *outError = "Outline: fitted curves exceed available storage";
        return false;
    };
    auto emit = [&](std::array<Vec2d, 4> cp, bool straight) {
        if (!heap.grow(out, u64(out.size()) + 1) || !heap.take(u64(P.size()) * sizeof(Vec2d))) return memoryError();
        auto& pc = out.emplace_back();
        pc.cp = cp;
        pc.points.assign(P.begin(), P.end());
        pc.straight = straight;
        return true;
    };
    const f64 chord = dist2(P.front(), P.back());
    bool collinear = (P.size() == 2u);
    if (!collinear && chord > 0.0) {
        collinear = true;
        const Vec2d d = sub2(P.back(), P.front());
        for (const auto& pt : P) {
            if (!(std::abs(cross2(d, sub2(pt, P.front()))) <= chord * 1e-13)) {
                collinear = false;
                break;
            }
        }
    }
    if (collinear) return emit(line2(P.front(), P.back()), true);

    const size_t n = P.size();
    ExpansionBudget scratch = heap;
    if (!scratch.take(u64(n) * 2 * sizeof(f64))) return memoryError();
    std::vector<f64> U(n);
    for (size_t i = 1; i < n; ++i) U[i] = U[i - 1] + dist2(P[i], P[i - 1]);
    const f64 total = U.back();
    if (total != 0.0) for (auto& u : U) u /= total;
    f64 error = std::numeric_limits<f64>::infinity();
    size_t splitIndex = n / 2u;

    for (int it = 0; it < 6; ++it) {
        f64 c00 = 0.0, c01 = 0.0, c11 = 0.0, x0 = 0.0, x1 = 0.0;
        for (size_t i = 0; i < n; ++i) {
            const f64 t = U[i];
            const f64 s = 1.0 - t;
            const f64 b0 = s * s * s;
            const f64 b1 = 3.0 * s * s * t;
            const f64 b2 = 3.0 * s * t * t;
            const f64 b3 = t * t * t;
            const Vec2d q = sub2(P[i], add2(mul2(P.front(), b0 + b1), mul2(P.back(), b2 + b3)));
            const Vec2d v = mul2(A, b1);
            const Vec2d w = mul2(B, b2);
            c00 += dot2(v, v);
            c01 += dot2(v, w);
            c11 += dot2(w, w);
            x0 += dot2(v, q);
            x1 += dot2(w, q);
        }
        const f64 det = c00 * c11 - c01 * c01;
        f64 a = det > 1e-25 ? (x0 * c11 - x1 * c01) / det : chord / 3.0;
        f64 b = det > 1e-25 ? (x1 * c00 - x0 * c01) / det : chord / 3.0;
        if (a < chord * 1e-6 || b < chord * 1e-6 || a > total * 2.0 || b > total * 2.0) {
            a = b = chord / 3.0;
        }
        const std::array<Vec2d, 4> cp{P.front(), add2(P.front(), mul2(A, a)), add2(P.back(), mul2(B, b)), P.back()};
        f64 E = 0.0;
        size_t k = 1;
        for (size_t i = 1; i + 1 < n; ++i) {
            const Vec2d d = sub2(evalCubic2D(cp, U[i]), P[i]);
            const f64 e = dot2(d, d);
            if (e > E) {
                E = e;
                k = i;
            }
        }
        if (E <= tol2) {
            std::vector<FlattenedPoint2D> fine;
            if (!flatten(cp, tolerance * 0.4, fine, outError, scratch)) return false;
            size_t j = 0;
            for (const auto& fp : fine) {
                f64 md = std::numeric_limits<f64>::infinity();
                const size_t startK = j >= 2u ? j - 2u : 0u;
                for (size_t kk = startK; kk + 1 < n; ++kk) {
                    const Vec2d v = sub2(P[kk + 1], P[kk]);
                    const f64 l2 = dot2(v, v);
                    const f64 t = std::max(0.0, std::min(1.0, dot2(sub2(fp.p, P[kk]), v) / (l2 != 0.0 ? l2 : 1.0)));
                    const f64 d = dist2(fp.p, add2(P[kk], mul2(v, t)));
                    if (d < md) {
                        md = d;
                        j = kk;
                    } else if (kk > j + 4u) {
                        break;
                    }
                }
                E = std::max(E, md * md);
            }
        }
        if (E < error) {
            error = E;
            splitIndex = k;
        }
        if (E <= tol2) return emit(cp, false);
        std::vector<f64> V = U;
        bool monotone = true;
        for (size_t i = 1; i + 1 < n; ++i) {
            const Vec2d q = evalCubic2D(cp, U[i]);
            const Vec2d d = deriv2(cp, U[i]);
            const Vec2d dd = second2(cp, U[i]);
            const Vec2d v = sub2(q, P[i]);
            const f64 den = dot2(d, d) + dot2(v, dd);
            if (std::abs(den) > 1e-25) {
                V[i] = std::max(0.0, std::min(1.0, U[i] - dot2(v, d) / den));
            }
            if (V[i] <= V[i - 1]) monotone = false;
        }
        if (!monotone) break;
        U = std::move(V);
    }
    const size_t k = std::clamp<size_t>(splitIndex, 1, n - 2);
    const Vec2d mid = unit2(sub2(P[k + 1], P[k - 1]));
    if (!heap.grow(pending, u64(pending.size()) + 2)) return memoryError();
    pending.push_back({P.subspan(k), mid, B});
    pending.push_back({P.first(k + 1), A, mul2(mid, -1.0)});
    return true;
}

bool fitRun(std::span<const Vec2d> points, f64 tolerance, bool hasA, Vec2d a, bool hasB, Vec2d b,
            std::vector<OutlinePiece>& out, std::string* outError, ExpansionBudget heap) {
    if (points.size() < 2) {
        if (outError) *outError = "Outline: curve fitting requires two points";
        return false;
    }
    if (!hasA) a = unit2(sub2(points[1], points[0]));
    if (!hasB) b = unit2(sub2(points[points.size() - 2], points.back()));
    std::vector<FitSpan> pending;
    FitSpan span{points, a, b};
    for (;;) {
        if (!fitSpan(span, tolerance, pending, out, heap, outError)) return false;
        if (pending.empty()) return true;
        span = pending.back();
        pending.pop_back();
    }
}

bool reconstructLoop(const OutlinePath& loop,
                     f64 tolerance,
                     const std::unordered_map<std::string, OutlineSourceCurve>* source,
                     bool& outValid,
                     OutlineLoop& outLoop,
                     std::string* outError, ExpansionBudget sampleHeap) {
    outValid = false;
    outLoop = {};
    const size_t N = loop.p.size();
    if (N < 3u) return true;

    auto sameTrace = [](const OutlineTrace& a, const OutlineTrace& b) -> bool {
        if (!a.present || !b.present) return false;
        return a.kind == b.kind && a.id == b.id &&
               jsSign(a.t1 - a.t0) == jsSign(b.t1 - b.t0) &&
               std::abs(a.t1 - b.t0) < 0.025;
    };

    size_t start = 0;
    for (size_t i = 0; i < N; ++i) {
        if (!sameTrace(loop.traces[(i + N - 1u) % N], loop.traces[i])) {
            start = i;
            break;
        }
    }

    struct Group {
        std::vector<Vec2d> points;
        std::vector<OutlineTrace> traces;
        std::string id;
    };
    std::vector<Group> groups;
    for (size_t k = 0; k < N; ++k) {
        const size_t i = (start + k) % N;
        const OutlineTrace& t = loop.traces[i];
        const OutlineTrace* prev = k > 0 ? &loop.traces[(i + N - 1u) % N] : nullptr;
        if (groups.empty() || !prev || !sameTrace(*prev, t)) {
            Group g;
            g.points.push_back(loop.p[i]);
            g.id = t.present ? t.id : std::string{};
            groups.push_back(std::move(g));
        }
        groups.back().points.push_back(loop.p[(i + 1u) % N]);
        groups.back().traces.push_back(t);
    }
    if (groups.size() == 1u && dist2(groups[0].points.front(), groups[0].points.back()) < 1e-13) {
        Group g = std::move(groups.back());
        groups.pop_back();
        const size_t k = g.points.size() / 2u;
        Group g0;
        g0.id = g.id;
        g0.points.assign(g.points.begin(), g.points.begin() + static_cast<ptrdiff_t>(k + 1));
        g0.traces.assign(g.traces.begin(), g.traces.begin() + static_cast<ptrdiff_t>(k));
        Group g1;
        g1.id = g.id;
        g1.points.assign(g.points.begin() + static_cast<ptrdiff_t>(k), g.points.end());
        g1.traces.assign(g.traces.begin() + static_cast<ptrdiff_t>(k), g.traces.end());
        groups.push_back(std::move(g0));
        groups.push_back(std::move(g1));
    }

    for (const auto& g : groups) {
        const OutlineTrace& first = g.traces.front();
        const OutlineTrace& last = g.traces.back();
        const OutlineSourceCurve* src = nullptr;
        if (source && first.present && !g.id.empty()) {
            auto it = source->find(g.id);
            if (it != source->end()) src = &it->second;
        }
        bool sourceRun = src != nullptr && first.kind != "join" && last.kind != "join";
        if (sourceRun) {
            for (const auto& tr : g.traces) {
                if (!tr.present || tr.id != g.id || tr.kind == "join" || tr.kind == "discard") {
                    sourceRun = false;
                    break;
                }
            }
        }
        bool hasA = false, hasB = false;
        Vec2d a{}, b{};
        if (src && (!first.present || first.kind != "join")) {
            const f64 dsign = first.t1 - first.t0;
            const f64 sign = dsign > 0.0 ? 1.0 : (dsign < 0.0 ? -1.0 : 1.0);
            const f64 t0 = std::max(0.0, std::min(1.0, first.t0));
            const f64 t1 = std::max(0.0, std::min(1.0, last.t1));
            a = mul2(tangentCubic2D(src->cp, t0), sign);
            b = mul2(tangentCubic2D(src->cp, t1), -sign);
            hasA = true;
            hasB = true;
            if (!sourceRun) {
                if (dot2(a, sub2(g.points[1], g.points[0])) <= 0.0) hasA = false;
                if (dot2(b, sub2(g.points[g.points.size() - 2], g.points.back())) <= 0.0) hasB = false;
            }
        }
        const bool exact = src != nullptr && first.present && first.kind == "source" &&
                           first.t0 >= 0.0 && first.t0 <= 1.0 && last.t1 >= 0.0 && last.t1 <= 1.0 &&
                           dist2(g.points.front(), evalCubic2D(src->cp, first.t0)) < 1e-11 &&
                           dist2(g.points.back(), evalCubic2D(src->cp, last.t1)) < 1e-11;
        std::vector<OutlinePiece> fs;
        if (exact) {
            OutlinePiece pc;
            pc.cp = sliceCubic2D(src->cp, first.t0, last.t1);
            pc.points = g.points;
            pc.straight = false;
            fs.push_back(std::move(pc));
        } else if (sourceRun) {
            const auto& P = g.points;
            std::vector<f64> lengths;
            lengths.reserve(P.size());
            lengths.push_back(0.0);
            for (size_t i = 1; i < P.size(); ++i) lengths.push_back(lengths.back() + dist2(P[i], P[i - 1]));
            const f64 total = lengths.back();
            const Vec2d chord = sub2(P.back(), P.front());
            const f64 chordLen = len2(chord);
            const f64 chordDot = dot2(chord, chord);
            bool straight = true;
            for (size_t i = 0; i < P.size(); ++i) {
                if (!(std::abs(cross2(chord, sub2(P[i], P.front()))) <= chordLen * 1e-12 &&
                      (i == 0 || dot2(sub2(P[i], P[i - 1]), chord) >= -1e-12 * chordDot))) {
                    straight = false;
                    break;
                }
            }
            std::array<Vec2d, 4> cp = line2(P.front(), P.back());
            if (!straight && total > 0.0) {
                size_t at = 0;
                std::vector<CubicFitSample2D> samples;
                samples.reserve(kGauss16.size());
                for (const auto& [gt, gw] : kGauss16) {
                    const f64 s = gt * total;
                    while (at + 1 < P.size() - 1 && lengths[at + 1] < s) ++at;
                    const f64 span = lengths[at + 1] - lengths[at];
                    const f64 f = (s - lengths[at]) / (span != 0.0 ? span : 1.0);
                    samples.push_back({mix2(P[at], P[at + 1], f), gt, gw});
                }
                const auto fit = fitCubic2D(P.front(), P.back(), a, {-b.x, -b.y}, samples, 6, false, {});
                cp = fit.cp;
            }
            OutlinePiece pc;
            pc.cp = cp;
            pc.points = P;
            pc.straight = straight;
            fs.push_back(std::move(pc));
        } else {
            if (!fitRun(g.points, tolerance, hasA, a, hasB, b, fs, outError, sampleHeap)) {
                return false;
            }
        }
        for (auto& f : fs) {
            f.source = g.id;
            f.kind = first.present ? first.kind : std::string{};
            f.hasSourceRange = true;
            f.sourceRange = {first.present ? first.t0 : 0.0, last.present ? last.t1 : 1.0};
            outLoop.pieces.push_back(std::move(f));
        }
    }
    outLoop.area = polygonArea2D(loop.p);
    outLoop.polyline = loop.p;
    outValid = true;
    return true;
}

bool crossingPieces(const std::vector<OutlineLoop>& loops,
                    f64 tolerance,
                    std::unordered_map<u32, bool>& outBad,
                    std::vector<std::vector<u32>>& outPieceIds,
                    std::string* outError) {
    ExpansionBudget sampleHeap{ExpansionBudget::remainingBytes()};
    outBad.clear();
    outPieceIds.assign(loops.size(), {});
    struct Seg {
        Vec2d a{};
        Vec2d b{};
        Vec2d d{};
        f64 l = 0.0;
        f64 loX = 0.0, hiX = 0.0, loY = 0.0, hiY = 0.0;
        u32 id = 0;
        size_t seg = 0;
    };
    std::vector<Seg> E;
    u32 id = 0;
    for (size_t li = 0; li < loops.size(); ++li) {
        const auto& pieces = loops[li].pieces;
        outPieceIds[li].resize(pieces.size());
        for (size_t ci = 0; ci < pieces.size(); ++ci, ++id) {
            outPieceIds[li][ci] = id;
            std::vector<FlattenedPoint2D> p;
            if (!flatten(pieces[ci].cp, tolerance, p, outError, sampleHeap)) return false;
            for (size_t i = 0; i + 1 < p.size(); ++i) {
                const Vec2d a = p[i].p;
                const Vec2d b = p[i + 1].p;
                const Vec2d d = sub2(b, a);
                const f64 l = len2(d);
                if (l < 1e-12) continue;
                if (!sampleHeap.grow(E, u64(E.size()) + 1)) {
                    if (outError) *outError = "Outline: crossing samples exceed available storage";
                    return false;
                }
                E.push_back({a, b, d, l, std::min(a.x, b.x), std::max(a.x, b.x), std::min(a.y, b.y), std::max(a.y, b.y), id, i});
            }
        }
    }
    std::stable_sort(E.begin(), E.end(), [](const Seg& a, const Seg& b) { return a.loX < b.loX; });
    constexpr f64 eps = 2e-10;
    for (size_t i = 0; i < E.size(); ++i) {
        const Seg& a = E[i];
        for (size_t j = i + 1; j < E.size() && E[j].loX <= a.hiX + eps; ++j) {
            const Seg& b = E[j];
            if (b.loY > a.hiY + eps || b.hiY < a.loY - eps) continue;
            if (a.id == b.id && (a.seg > b.seg ? a.seg - b.seg : b.seg - a.seg) <= 1u) continue;
            const f64 den = cross2(a.d, b.d);
            if (std::abs(den) < 1e-12 * a.l * b.l) continue;
            const Vec2d q = sub2(b.a, a.a);
            const f64 t = cross2(q, b.d) / den;
            const f64 u = cross2(q, a.d) / den;
            if (t > eps / a.l && t < 1.0 - eps / a.l && u > eps / b.l && u < 1.0 - eps / b.l) {
                outBad[a.id] = true;
                outBad[b.id] = true;
            }
        }
    }
    return true;
}

bool compactInheritedRuns(std::vector<OutlineLoop>& loops,
                          f64 tolerance,
                          const std::unordered_map<std::string, OutlineSourceCurve>* source,
                          f64 mergeTolerance,
                          u32& outRemoved,
                          std::string* outError) {
    outRemoved = 0;
    if (!(std::isfinite(mergeTolerance) && mergeTolerance > 0.0)) return true;
    ExpansionBudget sampleHeap{ExpansionBudget::remainingBytes()};

    auto sameRange = [](const std::array<f64, 2>& a, const std::array<f64, 2>& b) {
        return std::abs(a[0] - b[0]) < 1e-12 && std::abs(a[1] - b[1]) < 1e-12;
    };
    auto compatibleRange = [&](const OutlinePiece& pa, const std::array<f64, 2>& ra, const OutlinePiece& pb) {
        if (!pa.hasSourceRange || !pb.hasSourceRange) return false;
        const auto& rb = pb.sourceRange;
        if (sameRange(ra, rb)) return true;
        const f64 sa = jsSign(ra[1] - ra[0]);
        const f64 sb = jsSign(rb[1] - rb[0]);
        return sa != 0.0 && sa == sb && std::abs(ra[1] - rb[0]) < 0.08;
    };
    auto compatible = [&](const OutlinePiece& pa, const std::array<f64, 2>& ra, const OutlinePiece& pb) {
        return !pa.source.empty() && pa.source == pb.source && pa.kind == pb.kind && pa.kind != "source" &&
               source && source->count(pa.source) > 0 && compatibleRange(pa, ra, pb);
    };

    bool possible = false;
    for (const auto& l : loops) {
        for (size_t i = 0; i + 1 < l.pieces.size(); ++i) {
            if (compatible(l.pieces[i], l.pieces[i].sourceRange, l.pieces[i + 1])) {
                possible = true;
                break;
            }
        }
        if (possible) break;
    }
    if (!possible) return true;

    std::vector<OutlineLoop> candidate = loops;
    u32 removed = 0;
    for (auto& l : candidate) {
        std::vector<OutlinePiece> out;
        out.reserve(l.pieces.size());
        for (size_t i = 0; i < l.pieces.size();) {
            const OutlinePiece& f = l.pieces[i];
            std::array<f64, 2> range = f.sourceRange;
            size_t j = i + 1;
            while (j < l.pieces.size() && compatible(f, range, l.pieces[j])) {
                if (!sameRange(range, l.pieces[j].sourceRange)) {
                    range = {range[0], l.pieces[j].sourceRange[1]};
                }
                ++j;
            }
            if (j - i > 1 && !f.source.empty() && source && source->count(f.source) > 0 && f.hasSourceRange) {
                std::vector<Vec2d> P;
                for (size_t k = i; k < j; ++k) {
                    const auto& pts = l.pieces[k].points;
                    if (P.empty()) P.insert(P.end(), pts.begin(), pts.end());
                    else if (pts.size() > 1) P.insert(P.end(), pts.begin() + 1, pts.end());
                }
                const auto& src = source->at(f.source);
                const f64 dsign = range[1] - range[0];
                const f64 sign = dsign > 0.0 ? 1.0 : (dsign < 0.0 ? -1.0 : 1.0);
                const Vec2d a = mul2(tangentCubic2D(src.cp, range[0]), sign);
                const Vec2d b = mul2(tangentCubic2D(src.cp, range[1]), -sign);
                std::vector<OutlinePiece> fit;
                std::string dummyErr;
                const bool ok = fitRun(P, mergeTolerance, true, a, true, b, fit, &dummyErr, sampleHeap);
                if (ok && fit.size() == 1u && (i > 0 || j < l.pieces.size())) {
                    OutlinePiece merged = std::move(fit[0]);
                    merged.source = f.source;
                    merged.kind = f.kind;
                    merged.hasSourceRange = true;
                    merged.sourceRange = range;
                    out.push_back(std::move(merged));
                    removed += static_cast<u32>(j - i - 1);
                    i = j;
                    continue;
                }
            }
            for (size_t k = i; k < j; ++k) out.push_back(std::move(l.pieces[k]));
            i = j;
        }
        l.pieces = std::move(out);
    }

    if (removed > 0) {
        std::unordered_map<u32, bool> bad;
        std::vector<std::vector<u32>> ids;
        if (!crossingPieces(candidate, std::max(1e-9, tolerance * 0.1), bad, ids, outError)) return false;
        if (!bad.empty()) return true;
    }
    loops = std::move(candidate);
    outRemoved = removed;
    return true;
}

bool fitLoops(const std::vector<OutlinePath>& paths,
              f64 tolerance,
              const std::unordered_map<std::string, OutlineSourceCurve>* source,
              OutlineStats& stats,
              f64 mergeTolerance,
              std::vector<OutlineLoop>& outLoops,
              std::string* outError) {
    ExpansionBudget sampleHeap{ExpansionBudget::remainingBytes()};
    outLoops.clear();
    for (const auto& q : paths) {
        bool valid = false;
        OutlineLoop loop;
        if (!reconstructLoop(q, tolerance, source, valid, loop, outError, sampleHeap)) return false;
        if (valid) outLoops.push_back(std::move(loop));
    }

    u32 refined = 0;
    for (int pass = 0; pass < 12; ++pass) {
        std::unordered_map<u32, bool> bad;
        std::vector<std::vector<u32>> pieceIds;
        if (!crossingPieces(outLoops, std::max(1e-9, tolerance * 0.1), bad, pieceIds, outError)) return false;
        if (bad.empty()) {
            u32 removed = 0;
            if (!compactInheritedRuns(outLoops, tolerance, source, mergeTolerance, removed, outError)) return false;
            stats.fitCompactions = removed;
            stats.fitRefinements = refined;
            stats.inwardHandleShrinks = 0;
            return true;
        }
        if (pass < 3) {
            std::vector<OutlinePiece> records;
            std::vector<OutlinePath> sampled;
            size_t firstAffected = outLoops.size();
            std::vector<OutlineLoop> remaining;
            for (size_t li = 0; li < outLoops.size(); ++li) {
                bool isAffected = false;
                for (u32 pid : pieceIds[li]) {
                    if (bad.count(pid) > 0) {
                        isAffected = true;
                        break;
                    }
                }
                if (!isAffected) {
                    remaining.push_back(std::move(outLoops[li]));
                    continue;
                }
                if (firstAffected == outLoops.size()) firstAffected = remaining.size();
                OutlinePath sp;
                sp.closed = true;
                for (const auto& f : outLoops[li].pieces) {
                    const u32 rid = static_cast<u32>(records.size());
                    const std::string ridStr = std::to_string(rid);
                    records.push_back(f);
                    std::vector<FlattenedPoint2D> ss;
                    if (!flatten(f.cp, std::max(1e-11, tolerance * 0.02), ss, outError, sampleHeap)) return false;
                    for (size_t i = 0; i + 1 < ss.size(); ++i) {
                        sp.p.push_back(ss[i].p);
                        OutlineTrace tr;
                        tr.present = true;
                        tr.id = ridStr;
                        tr.kind = "source";
                        tr.t0 = ss[i].t;
                        tr.t1 = ss[i + 1].t;
                        sp.traces.push_back(std::move(tr));
                    }
                }
                sampled.push_back(std::move(sp));
            }

            std::vector<OutlinePath> cleanedPaths;
            if (!arrangement(sampled, FillRule::Positive, stats, cleanedPaths, outError)) return false;
            std::vector<OutlineLoop> cleaned;
            cleaned.reserve(cleanedPaths.size());
            for (const auto& l : cleanedPaths) {
                struct GroupRec {
                    u32 id = 0;
                    f64 a = 0.0;
                    f64 b = 0.0;
                    Vec2d start{};
                    Vec2d end{};
                };
                std::vector<GroupRec> groups;
                const size_t n = l.p.size();
                size_t startIdx = 0;
                for (size_t i = 0; i < n; ++i) {
                    if (l.traces[i].id != l.traces[(i + n - 1u) % n].id) {
                        startIdx = i;
                        break;
                    }
                }
                for (size_t i = 0; i < n; ++i) {
                    const size_t j = (startIdx + i) % n;
                    const auto& tr = l.traces[j];
                    u32 tid = 0;
                    for (char ch : tr.id) {
                        if (ch >= '0' && ch <= '9') {
                            tid = tid * 10u + static_cast<u32>(ch - '0');
                        }
                    }
                    if (!groups.empty() && groups.back().id == tid && std::abs(groups.back().b - tr.t0) < 1e-8) {
                        groups.back().b = tr.t1;
                        groups.back().end = l.p[(j + 1u) % n];
                    } else {
                        groups.push_back({tid, tr.t0, tr.t1, l.p[j], l.p[(j + 1u) % n]});
                    }
                }
                if (groups.size() == 1u) {
                    GroupRec g = groups.back();
                    groups.pop_back();
                    const f64 m = (g.a + g.b) * 0.5;
                    const Vec2d q = evalCubic2D(records[g.id].cp, m);
                    groups.push_back({g.id, g.a, m, g.start, q});
                    groups.push_back({g.id, m, g.b, q, g.end});
                }
                OutlineLoop cl;
                cl.polyline = l.p;
                cl.area = polygonArea2D(l.p);
                for (const auto& g : groups) {
                    OutlinePiece f = records[g.id];
                    auto cp = sliceCubic2D(f.cp, g.a, g.b);
                    const Vec2d d0 = sub2(g.start, cp[0]);
                    const Vec2d d1 = sub2(g.end, cp[3]);
                    cp[0] = g.start;
                    cp[1] = add2(cp[1], d0);
                    cp[2] = add2(cp[2], d1);
                    cp[3] = g.end;
                    f.cp = cp;
                    f.points = {g.start, g.end};
                    if (f.hasSourceRange) {
                        const f64 r0 = f.sourceRange[0];
                        const f64 r1 = f.sourceRange[1];
                        f.sourceRange = {r0 + (r1 - r0) * g.a, r0 + (r1 - r0) * g.b};
                    }
                    f.topologyTrimmed = true;
                    cl.pieces.push_back(std::move(f));
                }
                cleaned.push_back(std::move(cl));
            }
            remaining.insert(remaining.begin() + static_cast<ptrdiff_t>(firstAffected),
                             std::make_move_iterator(cleaned.begin()),
                             std::make_move_iterator(cleaned.end()));
            outLoops = std::move(remaining);
            ++refined;
            continue;
        }

        u32 changes = 0;
        for (size_t li = 0; li < outLoops.size(); ++li) {
            std::vector<OutlinePiece> nextPieces;
            for (size_t ci = 0; ci < outLoops[li].pieces.size(); ++ci) {
                OutlinePiece& f = outLoops[li].pieces[ci];
                if (!bad.count(pieceIds[li][ci]) || f.points.size() <= 2u) {
                    nextPieces.push_back(std::move(f));
                    continue;
                }
                if (source && !f.source.empty() && source->count(f.source) > 0) {
                    if (outError) *outError = "Outline: this offset cannot preserve its topology with one cubic per source span";
                    return false;
                }
                const size_t k = f.points.size() / 2u;
                const f64 subTol = tolerance * std::pow(0.25, pass + 1);
                for (int half = 0; half < 2; ++half) {
                    std::vector<Vec2d> pts = half == 0
                        ? std::vector<Vec2d>(f.points.begin(), f.points.begin() + static_cast<ptrdiff_t>(k + 1))
                        : std::vector<Vec2d>(f.points.begin() + static_cast<ptrdiff_t>(k), f.points.end());
                    std::vector<OutlinePiece> fitted;
                    if (!fitRun(pts, subTol, false, {}, false, {}, fitted, outError, sampleHeap)) return false;
                    for (auto& q : fitted) {
                        q.source = f.source;
                        q.hasSourceRange = f.hasSourceRange;
                        q.sourceRange = f.sourceRange;
                        nextPieces.push_back(std::move(q));
                    }
                }
                ++changes;
                ++refined;
            }
            outLoops[li].pieces = std::move(nextPieces);
        }
        if (!changes) {
            if (outError) *outError = "Outline: intersecting output is below numerical tolerance";
            return false;
        }
    }
    if (outError) *outError = "Outline: could not preserve the simple contour at working tolerance";
    return false;
}

bool refinePlanarOffsetFixedCubics(const PreparedOutline& P,
                                    OutlineResult& result,
                                    f64 distance,
                                    std::string* outError) {
    if (P.source.empty() || result.loops.empty() || !std::isfinite(distance) ||
        result.stats.fixedCubicMethod == "analytic-normal-equations") {
        return true;
    }
    const f64 delta = distance / P.scale;
    auto addS = [](Vec2d a, Vec2d b, f64 s = 1.0) -> Vec2d { return {a.x + s * b.x, a.y + s * b.y}; };
    auto evalPoint = [&](const OutlinePiece& f, f64 u, Vec2d& out) -> bool {
        if (!f.hasSourceRange) return false;
        auto it = P.source.find(f.source);
        if (it == P.source.end()) return false;
        const auto& src = it->second;
        const f64 a = std::max(0.0, std::min(1.0, f.sourceRange[0]));
        const f64 b = std::max(0.0, std::min(1.0, f.sourceRange[1]));
        const f64 t = a + (b - a) * u;
        const Vec2d T = tangentCubic2D(src.cp, t);
        const f64 dsign = f.sourceRange[1] - f.sourceRange[0];
        const f64 sg = dsign > 0.0 ? 1.0 : (dsign < 0.0 ? -1.0 : 1.0);
        const Vec2d q = evalCubic2D(src.cp, t);
        const f64 d = src.open ? std::abs(delta) : delta;
        out = P.toWorld({q.x + T.y * sg * d, q.y - T.x * sg * d});
        return true;
    };
    auto evalDir = [&](const OutlinePiece& f, bool end, Vec2d& out) -> bool {
        if (!f.hasSourceRange) return false;
        auto it = P.source.find(f.source);
        if (it == P.source.end()) return false;
        const auto& src = it->second;
        const f64 r = end ? f.sourceRange[1] : f.sourceRange[0];
        const Vec2d T = tangentCubic2D(src.cp, std::max(0.0, std::min(1.0, r)));
        const f64 dsign = f.sourceRange[1] - f.sourceRange[0];
        const f64 sg = dsign > 0.0 ? 1.0 : (dsign < 0.0 ? -1.0 : 1.0);
        out = {T.x * sg, T.y * sg};
        return true;
    };

    u32 fitted = 0, snapped = 0;
    f64 maxError = 0.0;
    std::vector<std::vector<std::array<Vec2d, 4>>> original(result.loops.size());
    for (size_t li = 0; li < result.loops.size(); ++li) {
        original[li].resize(result.loops[li].pieces.size());
        for (size_t ci = 0; ci < result.loops[li].pieces.size(); ++ci) {
            original[li][ci] = result.loops[li].pieces[ci].cp;
        }
    }
    const f64 snapTol = std::max(result.stats.fitTolerance > 0.0 ? result.stats.fitTolerance : P.tol * P.scale, P.scale * 8e-6);

    for (auto& loop : result.loops) {
        auto& pieces = loop.pieces;
        const size_t n = pieces.size();
        for (size_t i = 0; i < n; ++i) {
            auto& a = pieces[i];
            auto& b = pieces[(i + 1u) % n];
            if (a.kind == "source" || b.kind == "source") continue;
            Vec2d A{}, B{}, qa{}, qb{};
            if (!evalDir(a, true, A) || !evalDir(b, false, B) || !evalPoint(a, 1.0, qa) || !evalPoint(b, 0.0, qb)) continue;
            if (dot2(A, B) < 1.0 - 1e-8 || dist2(qa, qb) > snapTol || dist2(a.cp[3], qa) > snapTol * 5.0 || dist2(b.cp[0], qb) > snapTol * 5.0) continue;
            const Vec2d q{(qa.x + qb.x) * 0.5, (qa.y + qb.y) * 0.5};
            a.cp[3] = q;
            b.cp[0] = q;
            ++snapped;
        }
        for (auto& f : pieces) {
            if (f.kind == "source" || f.topologyTrimmed) continue;
            Vec2d A{}, B{}, Q0{}, Q1{};
            if (!evalDir(f, false, A) || !evalDir(f, true, B) || !evalPoint(f, 0.0, Q0) || !evalPoint(f, 1.0, Q1)) continue;
            const Vec2d P0 = f.cp[0];
            const Vec2d P3 = f.cp[3];
            const f64 chord = dist2(P3, P0);
            const f64 tol = std::max(snapTol * 6.0, chord * 2e-6);
            const Vec2d v0 = sub2(Q0, P0);
            const Vec2d v1 = sub2(P3, Q1);
            const f64 ext0 = dot2(v0, A);
            const f64 ext1 = dot2(v1, B);
            if (ext0 < -tol || ext1 < -tol || len2(addS(v0, A, -ext0)) > tol * 2.0 || len2(addS(v1, B, -ext1)) > tol * 2.0) continue;
            const auto& src = P.source.at(f.source).cp;
            const Vec2d D = sub2(src[3], src[0]);
            const f64 L = len2(D);
            bool straight = L > 1e-15;
            if (straight) {
                for (int i = 0; i < 4; ++i) {
                    const f64 perp = std::abs(D.x * (src[i].y - src[0].y) - D.y * (src[i].x - src[0].x));
                    if (!(perp < 1e-12 * L && (i == 0 || dot2(sub2(src[i], src[i - 1]), D) >= -1e-12 * L * L))) {
                        straight = false;
                        break;
                    }
                }
            }
            if (straight) {
                f.cp = {P0, addS(P0, sub2(P3, P0), 1.0 / 3.0), addS(P3, sub2(P0, P3), 1.0 / 3.0), P3};
                ++fitted;
                continue;
            }
            const f64 r0 = std::max(0.0, std::min(1.0, f.sourceRange[0]));
            const f64 r1 = std::max(0.0, std::min(1.0, f.sourceRange[1]));
            if (std::abs(r1 - r0) < 1e-12) continue;
            const auto base = sliceCubic2D(src, r0, r1);
            const f64 span = P.scale * (dist2(base[1], base[0]) + dist2(base[2], base[1]) + dist2(base[3], base[2]));
            const f64 e0 = std::max(0.0, ext0);
            const f64 e1 = std::max(0.0, ext1);
            const f64 total = e0 + span + e1;
            if (!(total > 0.0)) continue;
            std::vector<CubicFitSample2D> samples;
            auto push = [&](Vec2d p, f64 s) { samples.push_back({p, s / total, 1.0}); };
            if (ext0 > tol) {
                for (size_t i = 0; i < kGauss16.size(); i += 4) {
                    const f64 gt = kGauss16[i][0];
                    push(addS(P0, A, ext0 * gt), ext0 * gt);
                }
                push(Q0, e0);
            }
            for (const auto& [gt, _] : kGauss16) {
                Vec2d pt{};
                evalPoint(f, gt, pt);
                push(pt, e0 + span * gt);
            }
            if (ext1 > tol) {
                push(Q1, e0 + span);
                for (size_t i = 0; i < kGauss16.size(); i += 4) {
                    const f64 gt = kGauss16[i][0];
                    push(addS(Q1, B, ext1 * gt), e0 + span + ext1 * gt);
                }
            }
            for (auto& q : samples) {
                const f64 u = 2.0 * q.t - 1.0;
                q.w = 1.0 + 3.0 * (u * u);
            }
            const std::array<f64, 2> seed{dist2(base[1], base[0]) * P.scale + e0 / 3.0, dist2(base[3], base[2]) * P.scale + e1 / 3.0};
            const auto fit = fitCubic2D(P0, P3, A, B, samples, 6, true, seed);
            f.cp = fit.cp;
            maxError = std::max(maxError, fit.maxError);
            ++fitted;
        }
    }

    auto checkCrossings = [&](std::unordered_map<u32, bool>& bad, std::vector<std::vector<u32>>& ids) -> bool {
        std::vector<OutlineLoop> localLoops(result.loops.size());
        for (size_t li = 0; li < result.loops.size(); ++li) {
            localLoops[li].pieces.resize(result.loops[li].pieces.size());
            for (size_t ci = 0; ci < result.loops[li].pieces.size(); ++ci) {
                for (int k = 0; k < 4; ++k) {
                    localLoops[li].pieces[ci].cp[k] = P.toLocal(result.loops[li].pieces[ci].cp[k]);
                }
            }
        }
        return crossingPieces(localLoops, std::max(1e-9, P.tol * 0.1), bad, ids, outError);
    };

    std::unordered_map<u32, bool> bad;
    std::vector<std::vector<u32>> ids;
    if (!checkCrossings(bad, ids)) return false;
    u32 rejected = 0;
    for (size_t li = 0; li < result.loops.size(); ++li) {
        bool hasBad = false;
        for (u32 pid : ids[li]) {
            if (bad.count(pid) > 0) {
                hasBad = true;
                break;
            }
        }
        if (hasBad) {
            for (size_t ci = 0; ci < result.loops[li].pieces.size(); ++ci) {
                result.loops[li].pieces[ci].cp = original[li][ci];
            }
            ++rejected;
        }
    }
    if (rejected > 0) {
        if (!checkCrossings(bad, ids)) return false;
        if (!bad.empty()) {
            for (size_t li = 0; li < result.loops.size(); ++li) {
                for (size_t ci = 0; ci < result.loops[li].pieces.size(); ++ci) {
                    result.loops[li].pieces[ci].cp = original[li][ci];
                }
            }
            rejected = static_cast<u32>(result.loops.size());
        }
    }
    result.stats.fixedCubicMethod = "analytic-normal-equations";
    result.stats.fixedCubicRefined = fitted;
    result.stats.fixedCubicSnapped = snapped;
    result.stats.fixedCubicProbeError = maxError;
    result.stats.fixedCubicRejectedContours = rejected;
    return true;
}

} // namespace

Vec2d evalCubic2D(const std::array<Vec2d, 4>& c, f64 t) {
    const f64 s = 1.0 - t;
    return {
        s * s * s * c[0].x + 3.0 * s * s * t * c[1].x + 3.0 * s * t * t * c[2].x + t * t * t * c[3].x,
        s * s * s * c[0].y + 3.0 * s * s * t * c[1].y + 3.0 * s * t * t * c[2].y + t * t * t * c[3].y,
    };
}

Vec2d tangentCubic2D(const std::array<Vec2d, 4>& c, f64 t) {
    Vec2d d = deriv2(c, t);
    if (len2(d) > 1e-13) return unit2(d);
    d = second2(c, t);
    if (t == 1.0) d = mul2(d, -1.0);
    if (len2(d) > 1e-13) return unit2(d);
    d = add2(sub2(c[3], mul2(c[2], 3.0)), sub2(mul2(c[1], 3.0), c[0]));
    return len2(d) > 1e-18 ? unit2(d) : unit2(sub2(c[3], c[0]));
}

std::array<Vec2d, 4> sliceCubic2D(const std::array<Vec2d, 4>& cp, f64 a, f64 b) {
    if (b < a) {
        auto r = sliceCubic2D(cp, b, a);
        std::reverse(r.begin(), r.end());
        return r;
    }
    auto c = cp;
    if (b < 1.0) c = split2(c, b).first;
    if (a > 0.0) c = split2(c, a / b).second;
    return c;
}

f64 polygonArea2D(const std::vector<Vec2d>& pts) {
    const size_t n = pts.size();
    f64 sum = 0.0;
    for (size_t i = 0; i < n; ++i) {
        sum += cross2(pts[i], pts[(i + 1u) % n]);
    }
    return sum * 0.5;
}

CubicFitResult2D fitCubic2D(Vec2d p0,
                            Vec2d p3,
                            Vec2d tanA,
                            Vec2d tanB,
                            const std::vector<CubicFitSample2D>& samples,
                            i32 iterations,
                            bool hasSeed,
                            std::array<f64, 2> seed) {
    std::vector<Vec2d> pts(samples.size());
    std::vector<f64> ts(samples.size());
    std::vector<f64> ws(samples.size());
    for (size_t i = 0; i < samples.size(); ++i) {
        pts[i] = samples[i].p;
        ts[i] = samples[i].t;
        ws[i] = samples[i].w;
    }
    CubicFitResult2D res;
    fitCubicGeneric(p0, p3, tanA, tanB, pts, ts, ws, iterations, hasSeed, seed,
                    res.cp, res.lengths, res.maxError, res.rmsError,
                    [](const Vec2d& a, const Vec2d& b) { return a.x * b.x + a.y * b.y; },
                    [](const Vec2d& a, const Vec2d& b) { return Vec2d{a.x - b.x, a.y - b.y}; },
                    [](const Vec2d& a, const Vec2d& b) { return Vec2d{a.x + b.x, a.y + b.y}; },
                    [](const Vec2d& a, f64 s) { return Vec2d{a.x * s, a.y * s}; },
                    [](const Vec2d& a) { return hypot2(a.x, a.y); },
                    Vec2d{0.0, 0.0});
    return res;
}

CubicFitResult3D fitCubic3D(Vec3d p0,
                            Vec3d p3,
                            Vec3d tanA,
                            Vec3d tanB,
                            const std::vector<CubicFitSample3D>& samples,
                            i32 iterations,
                            bool hasSeed,
                            std::array<f64, 2> seed) {
    std::vector<Vec3d> pts(samples.size());
    std::vector<f64> ts(samples.size());
    std::vector<f64> ws(samples.size());
    for (size_t i = 0; i < samples.size(); ++i) {
        pts[i] = samples[i].p;
        ts[i] = samples[i].t;
        ws[i] = samples[i].w;
    }
    CubicFitResult3D res;
    fitCubicGeneric(p0, p3, tanA, tanB, pts, ts, ws, iterations, hasSeed, seed,
                    res.cp, res.lengths, res.maxError, res.rmsError,
                    [](const Vec3d& a, const Vec3d& b) { return a.x * b.x + a.y * b.y + a.z * b.z; },
                    [](const Vec3d& a, const Vec3d& b) { return Vec3d{a.x - b.x, a.y - b.y, a.z - b.z}; },
                    [](const Vec3d& a, const Vec3d& b) { return Vec3d{a.x + b.x, a.y + b.y, a.z + b.z}; },
                    [](const Vec3d& a, f64 s) { return Vec3d{a.x * s, a.y * s, a.z * s}; },
                    [](const Vec3d& a) { return hypot3(a.x, a.y, a.z); },
                    Vec3d{0.0, 0.0, 0.0});
    return res;
}

bool flattenCubic2D(const std::array<Vec2d, 4>& cp,
                    f64 tol,
                    std::vector<FlattenedPoint2D>& out,
                    std::string* outError) {
    return flatten(cp, tol, out, outError, {ExpansionBudget::remainingBytes()});
}

bool arrangement(const std::vector<OutlinePath>& paths,
                 FillRule rule,
                 OutlineStats& stats,
                 std::vector<OutlinePath>& outLoops,
                 std::string* outError) {
    outLoops.clear();
    if (paths.size() > 1u) {
        struct Box {
            size_t i = 0;
            f64 minX = std::numeric_limits<f64>::infinity();
            f64 minY = std::numeric_limits<f64>::infinity();
            f64 maxX = -std::numeric_limits<f64>::infinity();
            f64 maxY = -std::numeric_limits<f64>::infinity();
        };
        std::vector<Box> boxes(paths.size());
        for (size_t i = 0; i < paths.size(); ++i) {
            boxes[i].i = i;
            for (const auto& p : paths[i].p) {
                boxes[i].minX = std::min(boxes[i].minX, p.x);
                boxes[i].minY = std::min(boxes[i].minY, p.y);
                boxes[i].maxX = std::max(boxes[i].maxX, p.x);
                boxes[i].maxY = std::max(boxes[i].maxY, p.y);
            }
        }
        std::vector<size_t> parent(paths.size());
        for (size_t i = 0; i < paths.size(); ++i) parent[i] = i;
        auto root = [&](size_t i) {
            while (parent[i] != i) {
                parent[i] = parent[parent[i]];
                i = parent[i];
            }
            return i;
        };
        std::vector<size_t> order(paths.size());
        for (size_t i = 0; i < paths.size(); ++i) order[i] = i;
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            return boxes[a].minX < boxes[b].minX;
        });
        for (size_t ii = 0; ii < order.size(); ++ii) {
            const auto& a = boxes[order[ii]];
            for (size_t jj = ii + 1; jj < order.size() && boxes[order[jj]].minX <= a.maxX + 2e-11; ++jj) {
                const auto& b = boxes[order[jj]];
                if (b.minY <= a.maxY + 2e-11 && b.maxY >= a.minY - 2e-11) {
                    parent[root(b.i)] = root(a.i);
                }
            }
        }
        std::unordered_map<size_t, size_t> keyToGroup;
        std::vector<std::vector<OutlinePath>> groups;
        for (size_t i = 0; i < paths.size(); ++i) {
            const size_t r = root(i);
            auto it = keyToGroup.find(r);
            if (it == keyToGroup.end()) {
                keyToGroup.emplace(r, groups.size());
                groups.emplace_back();
                groups.back().push_back(paths[i]);
            } else {
                groups[it->second].push_back(paths[i]);
            }
        }
        if (groups.size() > 1u) {
            stats.disjointGroups += static_cast<u64>(groups.size());
            for (const auto& group : groups) {
                std::vector<OutlinePath> subLoops;
                if (!arrangement(group, rule, stats, subLoops, outError)) return false;
                for (auto& lp : subLoops) outLoops.push_back(std::move(lp));
            }
            return true;
        }
    }

    constexpr f64 eps = 2e-11;
    constexpr size_t B = 192u;
    struct Edge {
        Vec2d a{};
        Vec2d b{};
        Vec2d d{};
        f64 l = 0.0;
        f64 l2 = 0.0;
        f64 loX = 0.0, hiX = 0.0, loY = 0.0, hiY = 0.0;
        std::vector<f64> cuts;
        OutlineTrace trace{};
    };
    const auto memoryError = [&] {
        if (outError) *outError = "Outline: planar topology exceeds available storage";
        return false;
    };
    ExpansionBudget heap{ExpansionBudget::remainingBytes()};
    std::vector<Edge> edges;
    f64 low = std::numeric_limits<f64>::infinity();
    f64 high = -std::numeric_limits<f64>::infinity();
    for (const auto& path : paths) {
        const size_t n = path.p.size();
        for (size_t i = 0; i < n; ++i) {
            const Vec2d a = path.p[i];
            const Vec2d b = path.p[(i + 1u) % n];
            const Vec2d d = sub2(b, a);
            const f64 l = len2(d);
            if (l <= eps) continue;
            Edge e;
            e.a = a;
            e.b = b;
            e.d = d;
            e.l = l;
            e.l2 = l * l;
            e.loX = std::min(a.x, b.x);
            e.hiX = std::max(a.x, b.x);
            e.loY = std::min(a.y, b.y);
            e.hiY = std::max(a.y, b.y);
            if (!heap.grow(edges, u64(edges.size()) + 1) || !heap.take(2 * sizeof(f64))) return memoryError();
            e.cuts = {0.0, 1.0};
            if (i < path.traces.size()) {
                const auto& trace = path.traces[i];
                if (!heap.take(u64(trace.id.size()) + trace.kind.size() + trace.source.size())) return memoryError();
                e.trace = trace;
            }
            edges.push_back(std::move(e));
            low = std::min({low, a.y, b.y});
            high = std::max({high, a.y, b.y});
        }
    }
    if (edges.empty()) return true;
    const f64 spanY = (high - low) != 0.0 ? (high - low) : 1.0;
    auto by = [&](f64 y) -> size_t {
        const f64 raw = std::floor((y - low) / spanY * static_cast<f64>(B));
        if (raw <= 0.0) return 0u;
        if (raw >= static_cast<f64>(B - 1u)) return B - 1u;
        return static_cast<size_t>(raw);
    };
    std::array<std::vector<size_t>, B> bins;
    for (size_t ei = 0; ei < edges.size(); ++ei) {
        const size_t y0 = by(edges[ei].loY);
        const size_t y1 = by(edges[ei].hiY);
        for (size_t y = y0; y <= y1; ++y) {
            if (!heap.grow(bins[y], u64(bins[y].size()) + 1)) return memoryError();
            bins[y].push_back(ei);
        }
    }

    auto filled = [&](i32 w) -> bool {
        if (rule == FillRule::EvenOdd) return (w & 1) != 0;
        if (rule == FillRule::NonZero) return w != 0;
        return w > 0;
    };
    auto sideInside = [&](Vec2d p, Vec2d n, f64 side) -> bool {
        i32 w = 0;
        const f64 round = 32.0 * kEps;
        auto sgn = [](f64 v, f64 d, f64 e) -> f64 { return std::abs(v) > e ? jsSign(v) : jsSign(d); };
        for (size_t ei : bins[by(p.y)]) {
            const Edge& e = edges[ei];
            const f64 margin = round * (std::abs(p.y) + std::abs(e.a.y) + std::abs(e.b.y) + 1.0);
            if (p.y < e.loY - margin || p.y > e.hiY + margin) continue;
            const f64 ex = round * (std::abs(p.x) + std::abs(e.a.x) + std::abs(e.b.x) + 1.0);
            if (e.hiX < p.x - ex) continue;
            const f64 ya = p.y - e.a.y;
            const f64 yb = p.y - e.b.y;
            const f64 a = sgn(ya, side * n.y, margin);
            const f64 b = sgn(yb, side * n.y, margin);
            if (!((a >= 0.0 && b < 0.0) || (b >= 0.0 && a < 0.0))) continue;
            if (e.loX > p.x + ex) {
                w += (a >= 0.0 && b < 0.0) ? 1 : -1;
                continue;
            }
            const f64 v = e.d.x * (p.y - e.a.y) - e.d.y * (p.x - e.a.x);
            const f64 ev = round * (std::abs(e.d.x) * (std::abs(p.y) + std::abs(e.a.y)) +
                                    std::abs(e.d.y) * (std::abs(p.x) + std::abs(e.a.x)) + 1e-30);
            const f64 sg = sgn(v, side * cross2(e.d, n), ev);
            if (a >= 0.0 && b < 0.0 && sg > 0.0) ++w;
            else if (b >= 0.0 && a < 0.0 && sg < 0.0) --w;
        }
        return filled(w);
    };

    auto cutEdge = [&](Edge& e, f64 t) {
        if (t > eps / e.l && t < 1.0 - eps / e.l) {
            if (!heap.grow(e.cuts, u64(e.cuts.size()) + 1)) return false;
            e.cuts.push_back(t);
        }
        return true;
    };
    if (!heap.take(u64(edges.size()) * sizeof(size_t))) return memoryError();
    std::vector<size_t> sorted(edges.size());
    for (size_t i = 0; i < edges.size(); ++i) sorted[i] = i;
    std::stable_sort(sorted.begin(), sorted.end(), [&](size_t a, size_t b) { return edges[a].loX < edges[b].loX; });

    u64 pairs = 0;
    u64 hits = 0;
    for (size_t ii = 0; ii < sorted.size(); ++ii) {
        Edge& a = edges[sorted[ii]];
        for (size_t jj = ii + 1; jj < sorted.size() && edges[sorted[jj]].loX <= a.hiX + eps; ++jj) {
            Edge& b = edges[sorted[jj]];
            if (b.loY > a.hiY + eps || b.hiY < a.loY - eps) continue;
            ++pairs;
            const f64 den = cross2(a.d, b.d);
            const Vec2d q = sub2(b.a, a.a);
            if (std::abs(den) > 1e-13 * a.l * b.l) {
                const f64 t = cross2(q, b.d) / den;
                const f64 u = cross2(q, a.d) / den;
                if (t >= -eps / a.l && t <= 1.0 + eps / a.l && u >= -eps / b.l && u <= 1.0 + eps / b.l) {
                    if (!cutEdge(a, t) || !cutEdge(b, u)) return memoryError();
                    if (t > eps / a.l && t < 1.0 - eps / a.l && u > eps / b.l && u < 1.0 - eps / b.l) ++hits;
                }
            } else if (std::abs(cross2(q, a.d)) <= eps * a.l && std::abs(cross2(sub2(b.b, a.a), a.d)) <= eps * a.l) {
                if (!cutEdge(a, dot2(q, a.d) / a.l2) ||
                    !cutEdge(a, dot2(sub2(b.b, a.a), a.d) / a.l2) ||
                    !cutEdge(b, dot2(sub2(a.a, b.a), b.d) / b.l2) ||
                    !cutEdge(b, dot2(sub2(a.b, b.a), b.d) / b.l2)) return memoryError();
            }
        }
    }

    struct SegOut {
        u32 a = 0;
        u32 b = 0;
        OutlineTrace trace{};
    };
    std::vector<Vec2d> P;
    std::unordered_map<std::pair<i64, i64>, std::vector<u32>, I64PairHash> buckets;
    std::vector<SegOut> segments;
    std::unordered_map<std::pair<u32, u32>, u32, U32PairHash> unique;
    constexpr f64 cell = eps * 4.0;

    auto vertex = [&](Vec2d p) -> u32 {
        if (!P.empty() && P.back().x == p.x && P.back().y == p.y) {
            return static_cast<u32>(P.size() - 1u);
        }
        const i64 ix = static_cast<i64>(std::floor(p.x / cell));
        const i64 iy = static_cast<i64>(std::floor(p.y / cell));
        f64 best = cell * cell;
        i64 id = -1;
        for (i64 x = ix - 1; x <= ix + 1; ++x) {
            for (i64 y = iy - 1; y <= iy + 1; ++y) {
                auto it = buckets.find({x, y});
                if (it == buckets.end()) continue;
                for (u32 k : it->second) {
                    const f64 dx = P[k].x - p.x;
                    const f64 dy = P[k].y - p.y;
                    const f64 d2 = dx * dx + dy * dy;
                    if (d2 < best) {
                        best = d2;
                        id = static_cast<i64>(k);
                    }
                }
            }
        }
        if (id >= 0) return static_cast<u32>(id);
        constexpr u64 vertexBytes = sizeof(decltype(buckets)::value_type) + 4 * sizeof(void*) + 2 * sizeof(u32);
        if (P.size() >= UINT32_MAX || !heap.take(vertexBytes) || !heap.grow(P, u64(P.size()) + 1)) return UINT32_MAX;
        const u32 newId = static_cast<u32>(P.size());
        P.push_back(p);
        buckets[{ix, iy}].push_back(newId);
        return newId;
    };

    for (auto& e : edges) {
        auto& C = e.cuts;
        std::sort(C.begin(), C.end());
        size_t kept = 1;
        for (size_t i = 1; i < C.size(); ++i) {
            if (C[i] - C[i - 1] > eps / e.l) C[kept++] = C[i];
        }
        C.resize(kept);
        for (size_t i = 0; i + 1 < C.size(); ++i) {
            const f64 a = C[i];
            const f64 b = C[i + 1];
            const f64 l = (b - a) * e.l;
            if (l <= eps) continue;
            const Vec2d mid = add2(e.a, mul2(e.d, (a + b) / 2.0));
            const Vec2d n{-e.d.y, e.d.x};
            const bool L = sideInside(mid, n, 1.0);
            const bool R = sideInside(mid, n, -1.0);
            if (L == R) continue;
            u32 u = vertex(add2(e.a, mul2(e.d, a)));
            u32 v = vertex(add2(e.a, mul2(e.d, b)));
            if (u == UINT32_MAX || v == UINT32_MAX) return memoryError();
            if (u == v) continue;
            if (!L) std::swap(u, v);
            const std::pair<u32, u32> key{std::min(u, v), std::max(u, v)};
            auto it = unique.find(key);
            if (it != unique.end()) {
                if (segments[it->second].a != u) {
                    if (outError) *outError = "Outline: inconsistent coincident boundary";
                    return false;
                }
                continue;
            }
            constexpr u64 outputBytes = sizeof(decltype(unique)::value_type) + 4 * sizeof(void*) +
                                        sizeof(Vec2d) + sizeof(OutlineTrace) + sizeof(i32) + sizeof(u8);
            if (segments.size() > INT32_MAX || !heap.grow(segments, u64(segments.size()) + 1) ||
                !heap.take(outputBytes + 2 * (u64(e.trace.id.size()) + e.trace.kind.size() + e.trace.source.size())))
                return memoryError();
            unique.emplace(key, static_cast<u32>(segments.size()));
            segments.push_back({u, v, edgeTrace(e.trace, L ? a : b, L ? b : a)});
        }
    }

    std::vector<u32> offsets, outgoing;
    if (!buildIncidentRows<1>(offsets, outgoing, static_cast<u32>(P.size()), segments.size(),
                              [&](u32 i, u32) { return segments[i].a; }, [](u32 i, u32) { return i; }, heap))
        return memoryError();
    std::vector<u32> incoming(P.size(), 0u);
    for (const auto& s : segments) ++incoming[s.b];
    for (size_t i = 0; i < P.size(); ++i) {
        if (offsets[i + 1] - offsets[i] != incoming[i]) {
            if (outError) *outError = "Outline: numerical gap in planar arrangement";
            return false;
        }
    }

    std::vector<i32> next(segments.size(), -1);
    for (size_t i = 0; i < segments.size(); ++i) {
        const Vec2d a = P[segments[i].a];
        const Vec2d b = P[segments[i].b];
        const f64 back = std::atan2(a.y - b.y, a.x - b.x);
        f64 best = std::numeric_limits<f64>::infinity();
        i32 jj = -1;
        const u32 v = segments[i].b;
        for (u32 k = offsets[v]; k < offsets[v + 1]; ++k) {
            const u32 j = outgoing[k];
            const Vec2d c = P[segments[j].b];
            f64 turn = std::fmod(back - std::atan2(c.y - b.y, c.x - b.x) + kTau, kTau);
            if (turn < 0.0) turn += kTau;
            if (turn < best) {
                best = turn;
                jj = static_cast<i32>(j);
            }
        }
        next[i] = jj;
    }

    std::vector<u8> seen(segments.size(), 0u);
    for (size_t seed = 0; seed < segments.size(); ++seed) {
        if (seen[seed]) continue;
        OutlinePath loop;
        i32 i = static_cast<i32>(seed);
        do {
            if (i < 0 || seen[static_cast<size_t>(i)]) {
                if (outError) *outError = "Outline: ambiguous contour walk";
                return false;
            }
            seen[static_cast<size_t>(i)] = 1u;
            auto& e = segments[static_cast<size_t>(i)];
            loop.p.push_back(P[e.a]);
            loop.traces.push_back(std::move(e.trace));
            i = next[static_cast<size_t>(i)];
        } while (i != static_cast<i32>(seed));
        emitSimpleLoops(std::move(loop), eps, outLoops);
    }

    stats.inputEdges += static_cast<u64>(edges.size());
    stats.pairTests += pairs;
    stats.crossings += hits;
    return true;
}

bool prepareOutline(const std::vector<OutlineInputPath>& inputPaths,
                    f64 fitTolerance,
                    PreparedOutline& outPrepared,
                    std::string* outError) {
    outPrepared = {};
    bool hasAny = false;
    Vec2d lo{std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
    Vec2d hi{-std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity()};
    for (const auto& p : inputPaths) {
        for (const auto& c : p.curves) {
            hasAny = true;
            for (const auto& q : c.cp) {
                if (!std::isfinite(q.x) || !std::isfinite(q.y)) {
                    if (outError) *outError = "Outline: nonfinite curve";
                    return false;
                }
                lo.x = std::min(lo.x, q.x);
                lo.y = std::min(lo.y, q.y);
                hi.x = std::max(hi.x, q.x);
                hi.y = std::max(hi.y, q.y);
            }
        }
    }
    if (!hasAny) {
        if (outError) *outError = "Outline: no curves";
        return false;
    }
    const f64 extent = std::max(hi.x - lo.x, hi.y - lo.y);
    if (!(extent > 0.0) || !std::isfinite(extent)) {
        if (outError) *outError = "Outline: collapsed or overflowing input";
        return false;
    }
    const f64 scale = std::ldexp(1.0, static_cast<int>(std::ceil(std::log2(extent))));
    const Vec2d mid = mix2(lo, hi, 0.5);
    const Vec2d origin{std::floor(mid.x / scale) * scale, std::floor(mid.y / scale) * scale};
    if (!std::isfinite(scale) || !(scale > 0.0) || !std::isfinite(origin.x) || !std::isfinite(origin.y)) {
        outPrepared = {};
        if (outError) *outError = "Outline: bounds overflow";
        return false;
    }
    outPrepared.scale = scale;
    outPrepared.origin = origin;

    outPrepared.paths.reserve(inputPaths.size());
    for (size_t pi = 0; pi < inputPaths.size(); ++pi) {
        const auto& srcPath = inputPaths[pi];
        OutlineInputPath dstPath;
        dstPath.closed = srcPath.closed;
        dstPath.curves.reserve(srcPath.curves.size());
        for (size_t ci = 0; ci < srcPath.curves.size(); ++ci) {
            const auto& c = srcPath.curves[ci];
            OutlineInputCurve q;
            q.id = !c.id.empty() ? c.id : (std::to_string(pi) + ":" + std::to_string(ci));
            q.soft = c.soft;
            for (int k = 0; k < 4; ++k) q.cp[k] = outPrepared.toLocal(c.cp[k]);
            outPrepared.source.emplace(q.id, OutlineSourceCurve{q.id, q.cp, !srcPath.closed, q.soft});
            dstPath.curves.push_back(std::move(q));
        }
        outPrepared.paths.push_back(std::move(dstPath));
    }

    const f64 effFit = fitTolerance > 0.0 ? fitTolerance : scale * 2e-5;
    outPrepared.tol = std::max(2e-8, std::min(1e-4, effFit / scale));
    outPrepared.sampleTolerance = outPrepared.tol * 0.2;

    ExpansionBudget sampleHeap{ExpansionBudget::remainingBytes()};
    std::vector<OutlinePath> closedPolys;
    outPrepared.polylines.reserve(outPrepared.paths.size());
    for (const auto& path : outPrepared.paths) {
        OutlinePath poly;
        poly.closed = path.closed;
        for (const auto& c : path.curves) {
            std::vector<FlattenedPoint2D> ss;
            if (!flatten(c.cp, outPrepared.sampleTolerance, ss, outError, sampleHeap)) return false;
            const u64 samples = ss.size() - 1;
            const u64 retained = c.id.size() + (path.closed ? sizeof(Vec2d) + sizeof(OutlineTrace) + c.id.size() : 0);
            if ((retained && samples > sampleHeap.remaining / retained) || !sampleHeap.take(samples * retained) ||
                !sampleHeap.grow(poly.p, u64(poly.p.size()) + samples + !path.closed) ||
                !sampleHeap.grow(poly.traces, u64(poly.traces.size()) + samples)) {
                if (outError) *outError = "Outline: polyline samples exceed available storage";
                return false;
            }
            for (size_t j = 0; j + 1 < ss.size(); ++j) {
                poly.p.push_back(ss[j].p);
                OutlineTrace tr;
                tr.present = true;
                tr.id = c.id;
                tr.kind = "curve";
                tr.t0 = ss[j].t;
                tr.t1 = ss[j + 1].t;
                poly.traces.push_back(std::move(tr));
            }
        }
        if (!path.closed && !path.curves.empty()) {
            poly.p.push_back(path.curves.back().cp[3]);
        }
        if (path.closed) closedPolys.push_back(poly);
        outPrepared.polylines.push_back(std::move(poly));
    }
    return arrangement(closedPolys, FillRule::EvenOdd, outPrepared.stats, outPrepared.closed, outError);
}

bool offsetOutline(const PreparedOutline& prepared,
                   f64 distance,
                   f64 miterLimit,
                   OutlineResult& outResult,
                   std::string* outError) {
    outResult = {};
    if (!std::isfinite(distance)) {
        if (outError) *outError = "Outline: distance must be finite";
        return false;
    }
    if (!std::isfinite(prepared.scale) || !(prepared.scale > 0.0) ||
        !std::isfinite(prepared.origin.x) || !std::isfinite(prepared.origin.y)) {
        if (outError) *outError = "Outline: invalid prepared bounds";
        return false;
    }
    const f64 effMiter = (std::isfinite(miterLimit) && miterLimit > 0.0) ? miterLimit : 4.0;
    const f64 d = distance / prepared.scale;
    if (!std::isfinite(d)) {
        if (outError) *outError = "Outline: offset overflow";
        return false;
    }
    OutlineStats stats = prepared.stats;

    std::vector<OutlinePath> raw;
    for (const auto& p : prepared.closed) {
        OutlinePath off = rawOffset(p, d, effMiter, &prepared.source);
        if (!(d > 0.0 && polygonArea2D(p.p) < 0.0)) {
            raw.push_back(std::move(off));
            continue;
        }
        const f64 margin = std::max(1e-10, prepared.sampleTolerance * 2.0);
        auto inside = [&](Vec2d q) -> bool {
            i32 w = 0;
            f64 nearest = std::numeric_limits<f64>::infinity();
            const size_t n = p.p.size();
            for (size_t i = 0; i < n; ++i) {
                const Vec2d a = p.p[i];
                const Vec2d b = p.p[(i + 1u) % n];
                const Vec2d v = sub2(b, a);
                const f64 vv = dot2(v, v);
                const f64 s = std::max(0.0, std::min(1.0, dot2(sub2(q, a), v) / (vv != 0.0 ? vv : 1.0)));
                nearest = std::min(nearest, dist2(q, add2(a, mul2(v, s))));
                if (a.y <= q.y && b.y > q.y && cross2(v, sub2(q, a)) > 0.0) ++w;
                else if (a.y > q.y && b.y <= q.y && cross2(v, sub2(q, a)) < 0.0) --w;
            }
            return w != 0 && nearest >= d - margin;
        };
        std::vector<OutlinePath> holeLoops;
        if (!arrangement({reversePath(off)}, FillRule::Positive, stats, holeLoops, outError)) return false;
        for (const auto& l : holeLoops) {
            Vec2d centre{};
            f64 weight = 0.0;
            const size_t n = l.p.size();
            for (size_t i = 0; i < n; ++i) {
                const Vec2d a = l.p[i];
                const Vec2d b = l.p[(i + 1u) % n];
                const f64 w = cross2(a, b);
                centre = add2(centre, mul2(add2(a, b), w));
                weight += 3.0 * w;
            }
            bool keep = false;
            if (std::abs(weight) > 1e-25 && inside(mul2(centre, 1.0 / weight))) {
                keep = true;
            } else {
                for (size_t i = 0; i < n; ++i) {
                    if (inside(mix2(l.p[i], l.p[(i + 1u) % n], 0.5))) {
                        keep = true;
                        break;
                    }
                }
            }
            if (keep) raw.push_back(reversePath(l));
        }
    }

    std::vector<OutlinePath> paths;
    if (std::abs(d) < 1e-13) {
        paths = prepared.closed;
        for (auto& p : paths) {
            for (auto& tr : p.traces) {
                if (tr.present) tr.kind = "source";
            }
        }
    } else {
        if (!arrangement(raw, FillRule::Positive, stats, paths, outError)) return false;
    }

    std::vector<OutlinePath> ribbons;
    for (const auto& p : prepared.polylines) {
        if (p.closed || std::abs(d) < 1e-13) continue;
        const size_t N = p.p.size();
        if (N < 2u) continue;
        std::vector<Vec2d> normals(N - 1u);
        for (size_t i = 0; i + 1 < N; ++i) {
            const Vec2d u = unit2(sub2(p.p[i + 1], p.p[i]));
            normals[i] = {-u.y, u.x};
        }
        std::vector<std::vector<Vec2d>> groups(N);
        for (size_t i = 0; i < N; ++i) {
            if (i == 0 || i == N - 1u) {
                groups[i].push_back(add2(p.p[i], mul2(normals[i ? N - 2u : 0u], d)));
                continue;
            }
            const Vec2d a = normals[i - 1u];
            const Vec2d b = normals[i];
            const f64 co = dot2(a, b);
            const f64 si = cross2(a, b);
            const OutlineTrace* prev = (i - 1u) < p.traces.size() && p.traces[i - 1u].present ? &p.traces[i - 1u] : nullptr;
            const OutlineTrace* next = i < p.traces.size() && p.traces[i].present ? &p.traces[i] : nullptr;
            const bool smoothSample = prev && next && prev->id == next->id && prev->kind == "curve" &&
                                      next->kind == "curve" && std::abs(prev->t1 - next->t0) < 1e-8;
            if (smoothSample && 1.0 + co > 1e-8) {
                groups[i].push_back(add2(p.p[i], mul2(add2(a, b), d / (1.0 + co))));
            } else if (si * d > 0.0) {
                groups[i].push_back(add2(p.p[i], mul2(a, d)));
                groups[i].push_back(p.p[i]);
                groups[i].push_back(add2(p.p[i], mul2(b, d)));
            } else if (1.0 + co >= 2.0 / (effMiter * effMiter)) {
                groups[i].push_back(add2(p.p[i], mul2(add2(a, b), d / (1.0 + co))));
            } else {
                groups[i].push_back(add2(p.p[i], mul2(a, d)));
                groups[i].push_back(add2(p.p[i], mul2(b, d)));
            }
        }
        OutlinePath off;
        for (size_t i = 0; i < N; ++i) {
            for (size_t j = 0; j < groups[i].size(); ++j) {
                off.p.push_back(groups[i][j]);
                if (j + 1u < groups[i].size()) {
                    OutlineTrace tr;
                    tr.present = true;
                    tr.id = "openjoin:" + std::to_string(i);
                    tr.kind = groups[i].size() == 3u ? "discard" : "join";
                    tr.t0 = 0.0;
                    tr.t1 = 1.0;
                    off.traces.push_back(std::move(tr));
                } else {
                    const size_t tIdx = std::min(i, N - 2u);
                    off.traces.push_back(tIdx < p.traces.size() ? p.traces[tIdx] : OutlineTrace{});
                }
            }
        }
        OutlinePath r;
        r.closed = true;
        r.p = p.p;
        for (auto it = off.p.rbegin(); it != off.p.rend(); ++it) r.p.push_back(*it);
        for (const auto& tr : p.traces) {
            OutlineTrace copy = tr;
            if (copy.present) copy.kind = "source";
            r.traces.push_back(std::move(copy));
        }
        r.traces.push_back({true, "endcap", "join", 0.0, 1.0, {}});
        for (size_t i = off.p.size() - 1u; i-- > 0;) {
            r.traces.push_back(edgeTrace(off.traces[i], 1.0, 0.0));
        }
        r.traces.push_back({true, "startcap", "join", 0.0, 1.0, {}});
        if (d < 0.0) r = reversePath(r);
        ribbons.push_back(std::move(r));
    }

    if (!ribbons.empty()) {
        std::vector<OutlinePath> cleanRibbons;
        if (!arrangement(ribbons, FillRule::Positive, stats, cleanRibbons, outError)) return false;
        if (paths.empty()) {
            paths = std::move(cleanRibbons);
        } else {
            paths.insert(paths.end(), std::make_move_iterator(cleanRibbons.begin()), std::make_move_iterator(cleanRibbons.end()));
            std::vector<OutlinePath> combined;
            if (!arrangement(paths, FillRule::Positive, stats, combined, outError)) return false;
            paths = std::move(combined);
        }
    }

    const bool inward = d < 0.0;
    const f64 mergeTolerance = inward
        ? std::max(prepared.tol * 24.0, std::min(std::abs(d) * 0.063, prepared.tol * 172.8))
        : std::max(prepared.tol * 24.0, std::min(std::abs(d) * 0.018, prepared.tol * 72.0));

    if (!fitLoops(paths, prepared.tol, &prepared.source, stats, mergeTolerance, outResult.loops, outError)) {
        return false;
    }
    stats.sourceMergeTolerance = mergeTolerance * prepared.scale;
    u32 outCurves = 0;
    for (auto& l : outResult.loops) {
        for (auto& f : l.pieces) {
            f.localCp = f.cp;
            for (int k = 0; k < 4; ++k) f.cp[k] = prepared.toWorld(f.cp[k]);
        }
        for (auto& q : l.polyline) q = prepared.toWorld(q);
        l.area *= prepared.scale * prepared.scale;
        outCurves += static_cast<u32>(l.pieces.size());
    }
    stats.backend = "offset-analytic-cubic-r48";
    stats.inputCurves = static_cast<u32>(prepared.source.size());
    stats.outputCurves = outCurves;
    stats.outputContours = static_cast<u32>(outResult.loops.size());
    stats.fitTolerance = prepared.tol * prepared.scale;
    stats.sampleTolerance = prepared.sampleTolerance * prepared.scale;
    outResult.stats = std::move(stats);
    if (!refinePlanarOffsetFixedCubics(prepared, outResult, distance, outError)) return false;
    for (const auto& l : outResult.loops) {
        for (const auto& q : l.polyline) {
            if (!std::isfinite(q.x) || !std::isfinite(q.y)) {
                outResult = {};
                if (outError) *outError = "Outline: non-finite output polyline";
                return false;
            }
        }
        for (const auto& f : l.pieces) {
            for (const auto& q : f.cp) {
                if (!std::isfinite(q.x) || !std::isfinite(q.y)) {
                    outResult = {};
                    if (outError) *outError = "Outline: non-finite output curve";
                    return false;
                }
            }
        }
    }
    return true;
}

} // namespace frame::spline_outline
