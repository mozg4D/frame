#include "geometry/boolean_kernel.hpp"
#include "geometry/boolean_kernel_internal.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace frame::cad::boolean_kernel {

namespace {

using namespace detail;

inline f64 nowMs() {
    using Clock = std::chrono::steady_clock;
    return std::chrono::duration<f64, std::milli>(Clock::now().time_since_epoch()).count();
}

using Vec2 = std::array<f64, 2>;
using Cubic2 = std::array<Vec2, 4>;

inline Vec2 mix2(Vec2 a, Vec2 b, f64 t) {
    return {a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t};
}

inline f64 dist2(Vec2 a, Vec2 b) {
    return std::hypot(a[0] - b[0], a[1] - b[1]);
}

inline Vec2 bezValue(const Cubic2& c, f64 t) {
    const f64 s = 1.0 - t;
    const f64 s2 = s * s, t2 = t * t;
    return {
        s2 * s * c[0][0] + 3.0 * s2 * t * c[1][0] + 3.0 * s * t2 * c[2][0] + t2 * t * c[3][0],
        s2 * s * c[0][1] + 3.0 * s2 * t * c[1][1] + 3.0 * s * t2 * c[2][1] + t2 * t * c[3][1]
    };
}

inline Vec2 bezDeriv(const Cubic2& c, f64 t) {
    const f64 s = 1.0 - t;
    return {
        3.0 * (s * s * (c[1][0] - c[0][0]) + 2.0 * s * t * (c[2][0] - c[1][0]) + t * t * (c[3][0] - c[2][0])),
        3.0 * (s * s * (c[1][1] - c[0][1]) + 2.0 * s * t * (c[2][1] - c[1][1]) + t * t * (c[3][1] - c[2][1]))
    };
}

inline Vec2 bezSecond(const Cubic2& c, f64 t) {
    const f64 s = 1.0 - t;
    return {
        6.0 * (s * (c[2][0] - 2.0 * c[1][0] + c[0][0]) + t * (c[3][0] - 2.0 * c[2][0] + c[1][0])),
        6.0 * (s * (c[2][1] - 2.0 * c[1][1] + c[0][1]) + t * (c[3][1] - 2.0 * c[2][1] + c[1][1]))
    };
}

inline std::pair<Cubic2, Cubic2> splitCubic(const Cubic2& c, f64 t) {
    const Vec2 a = mix2(c[0], c[1], t);
    const Vec2 b = mix2(c[1], c[2], t);
    const Vec2 d = mix2(c[2], c[3], t);
    const Vec2 e = mix2(a, b, t);
    const Vec2 f = mix2(b, d, t);
    const Vec2 g = mix2(e, f, t);
    return {{{c[0], a, e, g}}, {{g, f, d, c[3]}}};
}

inline Cubic2 reverseCubic(const Cubic2& c) {
    return {c[3], c[2], c[1], c[0]};
}

Cubic2 sliceCubic(Cubic2 c, f64 a, f64 b) {
    if (b < a) return reverseCubic(sliceCubic(c, b, a));
    if (b < 1.0) c = splitCubic(c, b).first;
    if (a > 0.0) c = splitCubic(c, a / b).second;
    return c;
}

inline std::array<f64, 4> cubicBox(const Cubic2& c) {
    return {
        std::min({c[0][0], c[1][0], c[2][0], c[3][0]}),
        std::min({c[0][1], c[1][1], c[2][1], c[3][1]}),
        std::max({c[0][0], c[1][0], c[2][0], c[3][0]}),
        std::max({c[0][1], c[1][1], c[2][1], c[3][1]})
    };
}

struct Cell2KeyP {
    i64 x = 0;
    i64 y = 0;
    bool operator==(const Cell2KeyP&) const = default;
};

struct Cell2KeyPHash {
    size_t operator()(const Cell2KeyP& k) const noexcept {
        u64 h = static_cast<u64>(k.x) * 0x9E3779B97F4A7C15ULL;
        h ^= static_cast<u64>(k.y) * 0xBF58476D1CE4E5B9ULL + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2);
        return static_cast<size_t>(h);
    }
};

struct AlignResult {
    bool ok = true;
    std::string error;
    std::vector<std::vector<Vec2>> contoursA;
    std::vector<std::vector<Vec2>> contoursB;
    PlanarCurveSource source;
    u32 coincidentPairs = 0;
    u32 addedSamples = 0;
    f64 alignMs = 0.0;
};

AlignResult alignPlanarCurveSamples(const std::vector<std::vector<Vec2>>& contoursA,
                                    const std::vector<std::vector<Vec2>>& contoursB,
                                    const PlanarCurveSource& srcIn) {
    const f64 started = nowMs();
    AlignResult out{};
    out.contoursA = contoursA;
    out.contoursB = contoursB;
    out.source = srcIn;

    const auto& curves = srcIn.curves;
    const size_t N = curves.size();
    for (const auto& c : curves) {
        for (const auto& p : c.cp) {
            if (!std::isfinite(p[0]) || !std::isfinite(p[1])) {
                out.ok = false;
                out.error = "Invalid planar Boolean curve control point";
                return out;
            }
        }
    }
    if (N < 2) {
        out.alignMs = nowMs() - started;
        return out;
    }

    f64 low[2] = {kInf, kInf}, high[2] = {-kInf, -kInf};
    for (const auto& c : curves) {
        for (const auto& p : c.cp) {
            for (int k = 0; k < 2; ++k) {
                if (p[k] < low[k]) low[k] = p[k];
                if (p[k] > high[k]) high[k] = p[k];
            }
        }
    }
    const f64 scale = std::max({high[0] - low[0], high[1] - low[1], 1e-30});
    if (!std::isfinite(scale) || !std::isfinite(low[0]) || !std::isfinite(low[1])) {
        out.ok = false;
        out.error = "Invalid planar Boolean curve bounds";
        return out;
    }
    constexpr f64 eps = 2e-11;

    std::vector<Cubic2> C(N);
    std::vector<std::array<f64, 4>> bounds(N);
    for (size_t i = 0; i < N; ++i) {
        for (int k = 0; k < 4; ++k) {
            C[i][k] = {(curves[i].cp[k][0] - low[0]) / scale, (curves[i].cp[k][1] - low[1]) / scale};
        }
        bounds[i] = cubicBox(C[i]);
    }

    auto parameters = [&](size_t id, Vec2 p) {
        std::vector<f64> found;
        const auto& box = bounds[id];
        if (p[0] < box[0] - eps || p[0] > box[2] + eps || p[1] < box[1] - eps || p[1] > box[3] + eps) return found;
        const auto& c = C[id];
        auto add = [&](f64 t) {
            for (f64 x : found) if (std::abs(x - t) < 1e-9) return;
            found.push_back(t);
        };
        if (dist2(c[0], p) < eps) add(0.0);
        if (dist2(c[3], p) < eps) add(1.0);
        f64 samples[17];
        for (int i = 0; i <= 16; ++i) samples[i] = dist2(bezValue(c, static_cast<f64>(i) / 16.0), p);
        for (int j = 0; j <= 16; ++j) {
            if ((j > 0 && samples[j] > samples[j - 1]) || (j < 16 && samples[j] > samples[j + 1])) continue;
            f64 t = static_cast<f64>(j) / 16.0;
            f64 error = samples[j];
            for (int k = 0; k < 24 && error > eps; ++k) {
                const Vec2 q = bezValue(c, t);
                const Vec2 d = bezDeriv(c, t);
                const Vec2 dd = bezSecond(c, t);
                const f64 x = q[0] - p[0], y = q[1] - p[1];
                const f64 den = d[0] * d[0] + d[1] * d[1] + x * dd[0] + y * dd[1];
                if (std::abs(den) < 1e-30) break;
                const f64 delta = -(x * d[0] + y * d[1]) / den;
                bool ok = false;
                for (f64 f = 1.0; f > 1.0 / 256.0; f *= 0.5) {
                    const f64 u = std::max(0.0, std::min(1.0, t + delta * f));
                    const f64 e = dist2(bezValue(c, u), p);
                    if (e < error) {
                        t = u; error = e; ok = true; break;
                    }
                }
                if (!ok) break;
            }
            if (error < eps) add(t);
        }
        return found;
    };

    struct CoincidentLink {
        size_t other = 0;
        f64 lo = 0.0;
        f64 hi = 0.0;
        f64 alpha = 1.0;
        f64 beta = 0.0;
    };
    std::vector<std::vector<CoincidentLink>> adjacent(N);
    std::vector<size_t> sorted(N);
    std::iota(sorted.begin(), sorted.end(), size_t{0});
    std::stable_sort(sorted.begin(), sorted.end(), [&](size_t a, size_t b) { return bounds[a][0] < bounds[b][0]; });

    u32 pairs = 0;
    for (size_t i = 0; i < N; ++i) {
        const size_t a = sorted[i];
        const auto& A = bounds[a];
        for (size_t j = i + 1; j < N && bounds[sorted[j]][0] <= A[2] + eps; ++j) {
            const size_t b = sorted[j];
            const auto& B = bounds[b];
            if (curves[a].path == curves[b].path || A[3] < B[1] - eps || B[3] < A[1] - eps) continue;
            std::vector<std::pair<f64, f64>> matched;
            for (int tInt : {0, 1}) {
                for (f64 u : parameters(b, C[a][tInt ? 3 : 0])) matched.push_back({static_cast<f64>(tInt), u});
            }
            for (int uInt : {0, 1}) {
                for (f64 t : parameters(a, C[b][uInt ? 3 : 0])) matched.push_back({t, static_cast<f64>(uInt)});
            }
            bool hasBest = false;
            f64 bestTa = 0, bestTb = 0, bestUa = 0, bestUb = 0, bestLen = 0;
            for (size_t p = 0; p < matched.size(); ++p) {
                for (size_t q = p + 1; q < matched.size(); ++q) {
                    const f64 ta = matched[p].first, ua = matched[p].second;
                    const f64 tb = matched[q].first, ub = matched[q].second;
                    if (std::abs(ta - tb) < 1e-9 || std::abs(ua - ub) < 1e-9) continue;
                    const Cubic2 ca = sliceCubic(C[a], ta, tb);
                    const Cubic2 cb = sliceCubic(C[b], ua, ub);
                    bool close = true;
                    for (int k = 0; k < 4; ++k) {
                        if (dist2(ca[k], cb[k]) >= eps * 4.0) { close = false; break; }
                    }
                    if (close && std::abs(tb - ta) > bestLen) {
                        hasBest = true;
                        bestTa = ta; bestTb = tb; bestUa = ua; bestUb = ub;
                        bestLen = std::abs(tb - ta);
                    }
                }
            }
            if (!hasBest) continue;
            const f64 alpha = (bestUb - bestUa) / (bestTb - bestTa);
            const f64 beta = bestUa - alpha * bestTa;
            adjacent[a].push_back({b, std::min(bestTa, bestTb), std::max(bestTa, bestTb), alpha, beta});
            adjacent[b].push_back({a, std::min(bestUa, bestUb), std::max(bestUa, bestUb), 1.0 / alpha, -beta / alpha});
            ++pairs;
        }
    }

    if (pairs == 0) {
        out.alignMs = nowMs() - started;
        return out;
    }

    std::vector<std::vector<f64>> parametersByCurve(N);
    std::vector<std::pair<size_t, f64>> queue;
    auto addParam = [&](size_t id, f64 t) -> bool {
        t = std::max(0.0, std::min(1.0, t));
        auto& values = parametersByCurve[id];
        auto it = std::lower_bound(values.begin(), values.end(), t);
        if (it != values.end() && std::abs(*it - t) < 1e-10) return true;
        if (it != values.begin() && std::abs(*(it - 1) - t) < 1e-10) return true;
        if (queue.size() >= 200000) {
            out.ok = false;
            out.error = "Coincident spline Boolean sample budget exceeded";
            return false;
        }
        values.insert(it, t);
        queue.push_back({id, t});
        return true;
    };

    for (int opIdx = 0; opIdx < 2; ++opIdx) {
        for (const auto& loop : srcIn.edges[opIdx]) {
            for (const auto& e : loop) {
                if (!addParam(e.curve, e.t0) || !addParam(e.curve, e.t1)) return out;
            }
        }
    }
    const size_t initial = queue.size();
    for (size_t id = 0; id < N; ++id) {
        for (const auto& r : adjacent[id]) {
            if (!addParam(id, r.lo) || !addParam(id, r.hi)) return out;
        }
    }
    for (size_t cursor = 0; cursor < queue.size(); ++cursor) {
        const auto [id, t] = queue[cursor];
        for (const auto& r : adjacent[id]) {
            if (t >= r.lo - 1e-10 && t <= r.hi + 1e-10) {
                if (!addParam(r.other, r.alpha * t + r.beta)) return out;
            }
        }
    }

    out.contoursA.clear();
    out.contoursB.clear();
    out.source.edges[0].clear();
    out.source.edges[1].clear();
    for (int operand = 0; operand < 2; ++operand) {
        auto& dstContours = operand == 0 ? out.contoursA : out.contoursB;
        auto& dstEdges = out.source.edges[operand];
        for (const auto& loop : srcIn.edges[operand]) {
            std::vector<Vec2> points;
            std::vector<PlanarEdgeSpan> spans;
            for (const auto& e : loop) {
                std::vector<f64> params;
                for (f64 t : parametersByCurve[e.curve]) {
                    if (t >= e.t0 - 1e-10 && t <= e.t1 + 1e-10) params.push_back(t);
                }
                for (size_t j = 0; j + 1 < params.size(); ++j) {
                    points.push_back(bezValue(curves[e.curve].cp, params[j]));
                    spans.push_back({e.curve, params[j], params[j + 1]});
                }
            }
            dstContours.push_back(std::move(points));
            dstEdges.push_back(std::move(spans));
        }
    }

    std::vector<f64> fine(N);
    for (size_t i = 0; i < N; ++i) fine[i] = curves[i].angle != 0.0 ? curves[i].angle : 10.0;
    for (size_t pass = 0; pass < N; ++pass) {
        bool changed = false;
        for (size_t i = 0; i < N; ++i) {
            for (const auto& e : adjacent[i]) {
                if (fine[e.other] < fine[i]) {
                    fine[i] = fine[e.other];
                    changed = true;
                }
            }
        }
        if (!changed) break;
    }
    for (size_t i = 0; i < N; ++i) out.source.curves[i].angle = fine[i];

    out.coincidentPairs = pairs;
    out.addedSamples = static_cast<u32>(queue.size() - initial);
    out.alignMs = nowMs() - started;
    return out;
}

struct SegTrace {
    u32 curve = 0;
    f64 t0 = 0.0;
    f64 t1 = 0.0;
    std::array<f64, 2> start{};
    std::array<f64, 2> end{};
    bool valid = false;
};

bool planarCurveFragments(const std::vector<std::vector<SegTrace>>& walks,
                          const PlanarCurveSource& source,
                          f64 scale, f64 ox, f64 oy,
                          PlanarBooleanResult& out) {
    const size_t nCurves = source.curves.size();
    std::vector<Cubic2> curves(nCurves);
    size_t maxPath = 0;
    for (size_t i = 0; i < nCurves; ++i) {
        for (int k = 0; k < 4; ++k) {
            curves[i][k] = {(source.curves[i].cp[k][0] - ox) / scale, (source.curves[i].cp[k][1] - oy) / scale};
        }
        if (source.curves[i].path + 1 > maxPath) maxPath = source.curves[i].path + 1;
    }
    std::vector<std::vector<u32>> paths(maxPath);
    for (size_t i = 0; i < nCurves; ++i) {
        const u32 path = source.curves[i].path;
        const u32 pc = source.curves[i].piece;
        if (paths[path].size() <= pc) paths[path].resize(pc + 1, 0);
        paths[path][pc] = static_cast<u32>(i);
    }

    auto cycle = [](i64 t, size_t n) -> size_t {
        const i64 ni = static_cast<i64>(n);
        return static_cast<size_t>(((t % ni) + ni) % ni);
    };
    auto evalPath = [&](const std::vector<u32>& path, f64 t) -> Vec2 {
        const i64 k = static_cast<i64>(std::floor(t));
        const size_t idx = cycle(k, path.size());
        return bezValue(curves[path[idx]], t - static_cast<f64>(k));
    };
    auto derivPath = [&](const std::vector<u32>& path, f64 t) -> Vec2 {
        const i64 k = static_cast<i64>(std::floor(t));
        const size_t idx = cycle(k, path.size());
        return bezDeriv(curves[path[idx]], t - static_cast<f64>(k));
    };
    auto intervalPath = [&](const std::vector<u32>& path, f64 a, f64 b) -> Cubic2 {
        const i64 k = static_cast<i64>(std::floor((a + b) * 0.5));
        const size_t idx = cycle(k, path.size());
        return sliceCubic(curves[path[idx]], a - static_cast<f64>(k), b - static_cast<f64>(k));
    };
    auto windows = [](f64 lo, f64 hi) {
        std::vector<f64> q;
        q.push_back(lo);
        for (f64 k = std::floor(lo) + 1.0; k < hi - 1e-13; k += 1.0) q.push_back(k);
        q.push_back(hi);
        std::vector<std::pair<f64, f64>> w;
        for (size_t i = 0; i + 1 < q.size(); ++i) w.push_back({q[i], q[i + 1]});
        return w;
    };
    auto clampT = [](f64 t, std::array<f64, 2> r) {
        return std::max(r[0], std::min(r[1], t));
    };
    auto limits = [](std::array<f64, 2> r) -> std::array<f64, 2> {
        const f64 a = std::min(r[0], r[1]), b = std::max(r[0], r[1]);
        const f64 pad = std::max(1e-6, (b - a) * 1.5);
        return {a - pad, b + pad};
    };

    u32 refined = 0;
    f64 maxResidual = 0.0;

    struct JuncRes {
        f64 t = 0.0;
        f64 u = 0.0;
        Vec2 p{};
        f64 residual = 0.0;
    };

    auto junction = [&](const std::vector<u32>& c, const std::vector<u32>& d,
                        f64 t, f64 u, std::array<f64, 2> rt, std::array<f64, 2> ru,
                        JuncRes& outJ) -> bool {
        const Vec2 p0 = evalPath(c, t), q0 = evalPath(d, u);
        const f64 d0 = dist2(p0, q0);
        if (d0 <= 2e-12) {
            outJ = {t, u, p0, d0};
            return true;
        }
        const f64 seedT = t, seedU = u;
        auto newton = [&](f64 nt, f64 nu) -> JuncRes {
            Vec2 p = evalPath(c, nt), q = evalPath(d, nu);
            f64 err = dist2(p, q);
            for (int it = 0; it < 40 && err > 2e-12; ++it) {
                const Vec2 a = derivPath(c, nt), b = derivPath(d, nu);
                const f64 fx = p[0] - q[0], fy = p[1] - q[1];
                const f64 det = a[0] * b[1] - a[1] * b[0];
                if (std::abs(det) <= 1e-15 * std::max(1e-30, std::hypot(a[0], a[1]) * std::hypot(b[0], b[1]))) break;
                f64 dt = (-fx * b[1] + fy * b[0]) / det;
                f64 du = (a[0] * fy - a[1] * fx) / det;
                const f64 f = std::min(1.0, 0.25 / std::max({std::abs(dt), std::abs(du), 1e-30}));
                dt *= f; du *= f;
                bool accepted = false;
                for (f64 damping = 1.0; damping >= 1.0 / 1024.0; damping *= 0.5) {
                    const f64 candT = clampT(nt + dt * damping, rt);
                    const f64 candU = clampT(nu + du * damping, ru);
                    const Vec2 np = evalPath(c, candT), nq = evalPath(d, candU);
                    const f64 ne = dist2(np, nq);
                    if (ne < err) {
                        nt = candT; nu = candU; p = np; q = nq; err = ne;
                        accepted = true;
                        break;
                    }
                }
                if (!accepted) break;
            }
            return {nt, nu, p, err};
        };

        JuncRes best = newton(t, u);
        if (best.residual > 2e-10) {
            struct SubNode {
                f64 a = 0, b = 0, s = 0, e = 0;
                Cubic2 cc{};
                Cubic2 dd{};
                int depth = 0;
            };
            std::vector<SubNode> stack;
            for (const auto& [wa, wb] : windows(rt[0], rt[1])) {
                for (const auto& [ws, we] : windows(ru[0], ru[1])) {
                    stack.push_back({wa, wb, ws, we, intervalPath(c, wa, wb), intervalPath(d, ws, we), 0});
                }
            }
            auto cmpFar = [&](const SubNode& x, const SubNode& y) {
                const f64 dx = std::abs((x.a + x.b) * 0.5 - seedT) + std::abs((x.s + x.e) * 0.5 - seedU);
                const f64 dy = std::abs((y.a + y.b) * 0.5 - seedT) + std::abs((y.s + y.e) * 0.5 - seedU);
                return dx > dy; // farthest at front, closest popped from back
            };
            std::stable_sort(stack.begin(), stack.end(), cmpFar);
            int visits = 0;
            while (!stack.empty() && visits++ < 4096) {
                const SubNode n = stack.back();
                stack.pop_back();
                const auto A = cubicBox(n.cc), B = cubicBox(n.dd);
                if (A[2] < B[0] - 2e-12 || B[2] < A[0] - 2e-12 || A[3] < B[1] - 2e-12 || B[3] < A[1] - 2e-12) continue;
                if (n.depth >= 26 || std::max(n.b - n.a, n.e - n.s) < 1e-6) {
                    const JuncRes r = newton((n.a + n.b) * 0.5, (n.s + n.e) * 0.5);
                    if (r.residual < best.residual) best = r;
                    if (best.residual <= 2e-12) break;
                    continue;
                }
                SubNode ch[2];
                if (std::hypot(A[2] - A[0], A[3] - A[1]) >= std::hypot(B[2] - B[0], B[3] - B[1])) {
                    const f64 h = (n.a + n.b) * 0.5;
                    const auto [l, r] = splitCubic(n.cc, 0.5);
                    ch[0] = {n.a, h, n.s, n.e, l, n.dd, n.depth + 1};
                    ch[1] = {h, n.b, n.s, n.e, r, n.dd, n.depth + 1};
                } else {
                    const f64 h = (n.s + n.e) * 0.5;
                    const auto [l, r] = splitCubic(n.dd, 0.5);
                    ch[0] = {n.a, n.b, n.s, h, n.cc, l, n.depth + 1};
                    ch[1] = {n.a, n.b, h, n.e, n.cc, r, n.depth + 1};
                }
                if (cmpFar(ch[1], ch[0])) std::swap(ch[0], ch[1]);
                stack.push_back(ch[0]);
                stack.push_back(ch[1]);
            }
        }
        if (best.residual > 2e-10) {
            out.ok = false;
            out.error = "Spline Boolean: sampled crossing could not be resolved on the source curves";
            return false;
        }
        ++refined;
        if (best.residual > maxResidual) maxResidual = best.residual;
        outJ = best;
        return true;
    };

    out.curveContours.clear();
    for (const auto& walk : walks) {
        struct Run {
            u32 path = 0;
            f64 t0 = 0.0;
            f64 t1 = 0.0;
            std::array<f64, 2> start{};
            std::array<f64, 2> end{};
        };
        std::vector<Run> runs;
        for (const auto& trace : walk) {
            if (!trace.valid) {
                out.ok = false;
                out.error = "Spline Boolean lost curve provenance";
                return false;
            }
            const auto& src = source.curves[trace.curve];
            const u32 path = src.path;
            const f64 k = static_cast<f64>(src.piece);
            Run s{path, k + trace.t0, k + trace.t1, {trace.start[0] + k, trace.start[1] + k}, {trace.end[0] + k, trace.end[1] + k}};
            const f64 Np = static_cast<f64>(paths[path].size());
            if (!runs.empty()) {
                auto& prev = runs.back();
                const f64 offset = prev.path == path ? std::round((prev.t1 - s.t0) / Np) * Np : 0.0;
                if (prev.path == path && std::abs(prev.t1 - s.t0 - offset) < 1e-11 &&
                    (prev.t1 - prev.t0) * (s.t1 - s.t0) > 0.0) {
                    prev.t1 = s.t1 + offset;
                    prev.end = {s.end[0] + offset, s.end[1] + offset};
                    continue;
                }
            }
            runs.push_back(s);
        }
        if (runs.size() > 1) {
            auto& first = runs.front();
            const auto& last = runs.back();
            const f64 Np = static_cast<f64>(paths[first.path].size());
            const f64 offset = std::round((last.t1 - first.t0) / Np) * Np;
            if (first.path == last.path && std::abs(last.t1 - first.t0 - offset) < 1e-11 &&
                (last.t1 - last.t0) * (first.t1 - first.t0) > 0.0) {
                first.t0 = last.t0 - offset;
                first.start = {last.start[0] - offset, last.start[1] - offset};
                runs.pop_back();
            }
        }

        std::vector<f64> signs(runs.size());
        for (size_t i = 0; i < runs.size(); ++i) {
            const f64 diff = runs[i].t1 - runs[i].t0;
            signs[i] = diff > 0.0 ? 1.0 : (diff < 0.0 ? -1.0 : 0.0);
        }

        std::vector<Vec2> joins;
        if (runs.size() == 1) {
            auto& r = runs[0];
            if (std::abs(std::abs(r.t1 - r.t0) - static_cast<f64>(paths[r.path].size())) <= 1e-9) {
                joins.push_back(evalPath(paths[r.path], r.t0));
            } else {
                JuncRes q{};
                if (!junction(paths[r.path], paths[r.path], r.t1, r.t0, limits(r.end), limits(r.start), q)) return false;
                r.t1 = q.t; r.t0 = q.u;
                joins.push_back(q.p);
            }
        } else {
            for (size_t i = 0; i < runs.size(); ++i) {
                auto& a = runs[(i + runs.size() - 1) % runs.size()];
                auto& b = runs[i];
                JuncRes r{};
                if (!junction(paths[a.path], paths[b.path], a.t1, b.t0, limits(a.end), limits(b.start), r)) return false;
                a.t1 = r.t; b.t0 = r.u;
                joins.push_back(r.p);
            }
        }

        std::vector<PlanarCurveFragment> loop;
        for (size_t i = 0; i < runs.size(); ++i) {
            const auto& r = runs[i];
            const auto& path = paths[r.path];
            const bool forward = signs[i] > 0.0;
            if ((r.t1 - r.t0) * signs[i] <= 1e-13) {
                out.ok = false;
                out.error = "Spline Boolean: refined crossing changed the sampled contour topology";
                return false;
            }
            auto cuts = windows(std::min(r.t0, r.t1), std::max(r.t0, r.t1));
            if (!forward) std::reverse(cuts.begin(), cuts.end());
            for (size_t j = 0; j < cuts.size(); ++j) {
                const auto [lo, hi] = cuts[j];
                const i64 k = static_cast<i64>(std::floor((lo + hi) * 0.5));
                const u32 curve = path[cycle(k, path.size())];
                const auto& src = source.curves[curve];
                Cubic2 c = intervalPath(path, lo, hi);
                if (!forward) c = reverseCubic(c);
                const Vec2 a = (j == 0) ? joins[i] : c[0];
                const Vec2 b = (j + 1 == cuts.size()) ? joins[(i + 1) % runs.size()] : c[3];
                for (int axis = 0; axis < 2; ++axis) {
                    c[1][axis] += a[axis] - c[0][axis];
                    c[2][axis] += b[axis] - c[3][axis];
                }
                c[0] = a;
                c[3] = b;
                PlanarCurveFragment frag{};
                for (int p = 0; p < 4; ++p) frag.cp[p] = {c[p][0] * scale + ox, c[p][1] * scale + oy};
                frag.curve = curve;
                frag.t0 = (forward ? lo : hi) - static_cast<f64>(k);
                frag.t1 = (forward ? hi : lo) - static_cast<f64>(k);
                frag.angle = src.angle;
                frag.soft = src.soft;
                loop.push_back(frag);
            }
        }
        if (loop.size() == 1) {
            const PlanarCurveFragment c = loop.back();
            loop.pop_back();
            const auto [a, b] = splitCubic(c.cp, 0.5);
            const f64 tm = (c.t0 + c.t1) * 0.5;
            PlanarCurveFragment f0 = c, f1 = c;
            f0.cp = a; f0.t1 = tm;
            f1.cp = b; f1.t0 = tm;
            loop.push_back(f0);
            loop.push_back(f1);
        }
        if (loop.size() < 2) {
            out.ok = false;
            out.error = "Spline Boolean has a collapsed curve contour";
            return false;
        }
        out.editableSegments += static_cast<u32>(loop.size());
        out.curveContours.push_back(std::move(loop));
    }
    out.refinedJunctions = refined;
    out.maxJunctionResidual = maxResidual * scale;
    return true;
}

} // namespace

PlanarBooleanResult evaluatePlanarBoolean(
    const std::vector<std::vector<std::array<f64, 2>>>& contoursAIn,
    const std::vector<std::vector<std::array<f64, 2>>>& contoursBIn,
    Op op,
    const PlanarCurveSource* curveSourceIn) {

    const f64 started = nowMs();
    PlanarBooleanResult out{};
    out.hasCurveSource = curveSourceIn != nullptr;

    std::vector<std::vector<Vec2>> contoursA = contoursAIn;
    std::vector<std::vector<Vec2>> contoursB = contoursBIn;
    PlanarCurveSource alignedSource{};
    const PlanarCurveSource* curveSource = curveSourceIn;

    if (curveSourceIn) {
        AlignResult aligned = alignPlanarCurveSamples(contoursA, contoursB, *curveSourceIn);
        if (!aligned.ok) {
            out.ok = false;
            out.error = std::move(aligned.error);
            return out;
        }
        contoursA = std::move(aligned.contoursA);
        contoursB = std::move(aligned.contoursB);
        alignedSource = std::move(aligned.source);
        curveSource = &alignedSource;
        out.coincidentPairs = aligned.coincidentPairs;
        out.addedSamples = aligned.addedSamples;
        out.alignMs = aligned.alignMs;
    }

    f64 minx = kInf, miny = kInf, maxx = -kInf, maxy = -kInf;
    size_t total = 0;
    const std::vector<std::vector<Vec2>>* both[2] = {&contoursA, &contoursB};
    for (const auto* loops : both) {
        for (const auto& loop : *loops) {
            if (loop.size() < 3) {
                out.ok = false;
                out.error = "Planar Boolean needs closed contours with at least three points";
                return out;
            }
            total += loop.size();
            if (total > 200000) {
                out.ok = false;
                out.error = "Planar Boolean boundary budget exceeded";
                return out;
            }
            for (const auto& p : loop) {
                if (!std::isfinite(p[0]) || !std::isfinite(p[1])) {
                    out.ok = false;
                    out.error = "Invalid planar Boolean point";
                    return out;
                }
                if (p[0] < minx) minx = p[0];
                if (p[1] < miny) miny = p[1];
                if (p[0] > maxx) maxx = p[0];
                if (p[1] > maxy) maxy = p[1];
            }
        }
    }

    if (total == 0) {
        out.ok = true;
        out.wallMs = nowMs() - started;
        return out;
    }

    const f64 boundsSpanX = maxx - minx;
    const f64 boundsSpanY = maxy - miny;
    const f64 scale = std::max({boundsSpanX, boundsSpanY, 1e-30});
    const f64 ox = minx * 0.5 + maxx * 0.5;
    const f64 oy = miny * 0.5 + maxy * 0.5;
    if (!std::isfinite(scale) || !std::isfinite(ox) || !std::isfinite(oy)) {
        out.ok = false;
        out.error = "Planar Boolean bounds overflow";
        return out;
    }
    constexpr f64 eps = 1e-9;

    struct PlanarEdge {
        f64 ax = 0, ay = 0, bx = 0, by = 0;
        f64 dx = 0, dy = 0, len = 0, l2 = 0;
        f64 loX = 0, hiX = 0, loY = 0, hiY = 0;
        std::vector<f64> cuts;
        int operand = 0;
        bool hasSource = false;
        PlanarEdgeSpan source{};
    };

    std::vector<PlanarEdge> edges;
    std::vector<size_t> byOperand[2];
    for (int operand = 0; operand < 2; ++operand) {
        const auto& loops = *both[operand];
        for (size_t li = 0; li < loops.size(); ++li) {
            const auto& loop = loops[li];
            const size_t n = loop.size();
            if (n < 3) continue;
            std::vector<Vec2> npts(n);
            for (size_t i = 0; i < n; ++i) {
                npts[i] = {(loop[i][0] - ox) / scale, (loop[i][1] - oy) / scale};
            }
            // Compact micro-chord vertices before emitting edges so closed contours never break open.
            std::vector<size_t> kept;
            kept.reserve(n);
            kept.push_back(0);
            for (size_t i = 1; i < n; ++i) {
                const Vec2& prev = npts[kept.back()];
                if (std::hypot(npts[i][0] - prev[0], npts[i][1] - prev[1]) > eps) {
                    kept.push_back(i);
                }
            }
            while (kept.size() >= 2) {
                const Vec2& first = npts[kept.front()];
                const Vec2& last = npts[kept.back()];
                if (std::hypot(last[0] - first[0], last[1] - first[1]) <= eps) {
                    kept.pop_back();
                } else {
                    break;
                }
            }
            if (kept.size() < 3) continue;
            const size_t kn = kept.size();
            for (size_t k = 0; k < kn; ++k) {
                const size_t i0 = kept[k];
                const size_t i1 = kept[(k + 1) % kn];
                const f64 ax = npts[i0][0], ay = npts[i0][1];
                const f64 bx = npts[i1][0], by = npts[i1][1];
                const f64 dx = bx - ax, dy = by - ay;
                const f64 len = std::hypot(dx, dy);
                if (len <= eps) continue;
                PlanarEdge e{};
                e.ax = ax; e.ay = ay; e.bx = bx; e.by = by;
                e.dx = dx; e.dy = dy; e.len = len; e.l2 = len * len;
                e.loX = std::min(ax, bx); e.hiX = std::max(ax, bx);
                e.loY = std::min(ay, by); e.hiY = std::max(ay, by);
                e.cuts = {0.0, 1.0};
                e.operand = operand;
                if (curveSource && li < curveSource->edges[operand].size()) {
                    const auto& row = curveSource->edges[operand][li];
                    if (i0 < row.size()) {
                        const size_t steps = (i1 + n - i0) % n;
                        size_t bestIdx = i0;
                        f64 bestLen = -1.0;
                        bool sameCurve = true;
                        const u32 refCurve = row[i0].curve;
                        f64 spanT0 = row[i0].t0;
                        f64 spanT1 = row[i0].t1;
                        for (size_t s = 0; s < steps; ++s) {
                            const size_t oi = (i0 + s) % n;
                            const size_t ni = (oi + 1) % n;
                            if (oi >= row.size()) { sameCurve = false; continue; }
                            const f64 sl = std::hypot(npts[ni][0] - npts[oi][0], npts[ni][1] - npts[oi][1]);
                            if (sl > bestLen) { bestLen = sl; bestIdx = oi; }
                            if (row[oi].curve != refCurve) sameCurve = false;
                            if (s + 1 == steps) spanT1 = row[oi].t1;
                        }
                        e.hasSource = true;
                        e.source = row[bestIdx];
                        if (sameCurve && steps > 1 && bestIdx < row.size()) {
                            e.source.t0 = spanT0;
                            e.source.t1 = spanT1;
                        }
                    }
                }
                byOperand[operand].push_back(edges.size());
                edges.push_back(std::move(e));
            }
        }
    }

    auto addCut = [](PlanarEdge& e, f64 t) {
        const f64 d = eps / e.len;
        if (t > d && t < 1.0 - d) e.cuts.push_back(t);
    };
    auto cross2 = [](f64 ax, f64 ay, f64 bx, f64 by) { return ax * by - ay * bx; };

    u32 pairTests = 0, intersections = 0;
    std::vector<size_t> sorted(edges.size());
    std::iota(sorted.begin(), sorted.end(), size_t{0});
    std::stable_sort(sorted.begin(), sorted.end(), [&](size_t a, size_t b) { return edges[a].loX < edges[b].loX; });

    for (size_t i = 0; i < sorted.size(); ++i) {
        auto& a = edges[sorted[i]];
        for (size_t j = i + 1; j < sorted.size() && edges[sorted[j]].loX <= a.hiX + eps; ++j) {
            auto& b = edges[sorted[j]];
            if (b.hiY < a.loY - eps || b.loY > a.hiY + eps) continue;
            ++pairTests;
            const f64 den = cross2(a.dx, a.dy, b.dx, b.dy);
            const f64 x = b.ax - a.ax, y = b.ay - a.ay;
            if (std::abs(den) > 1e-12 * a.len * b.len) {
                const f64 t = cross2(x, y, b.dx, b.dy) / den;
                const f64 u = cross2(x, y, a.dx, a.dy) / den;
                if (t >= -eps / a.len && t <= 1.0 + eps / a.len && u >= -eps / b.len && u <= 1.0 + eps / b.len) {
                    addCut(a, t);
                    addCut(b, u);
                    ++intersections;
                }
            } else if (std::abs(cross2(x, y, a.dx, a.dy)) <= eps * a.len &&
                       std::abs(cross2(b.bx - a.ax, b.by - a.ay, a.dx, a.dy)) <= eps * a.len) {
                addCut(a, (x * a.dx + y * a.dy) / a.l2);
                addCut(a, ((b.bx - a.ax) * a.dx + (b.by - a.ay) * a.dy) / a.l2);
                addCut(b, (-x * b.dx - y * b.dy) / b.l2);
                addCut(b, ((a.bx - b.ax) * b.dx + (a.by - b.ay) * b.dy) / b.l2);
            }
        }
    }

    constexpr int B = 192;
    const f64 lowY = (miny - oy) / scale;
    const f64 spanY = ((maxy - miny) / scale) != 0.0 ? ((maxy - miny) / scale) : 1.0;
    auto binY = [&](f64 y) -> int {
        const int b = static_cast<int>(std::floor((y - lowY) / spanY * static_cast<f64>(B)));
        return b < 0 ? 0 : (b >= B ? B - 1 : b);
    };

    std::vector<size_t> bins[2][B];
    for (int opIdx = 0; opIdx < 2; ++opIdx) {
        for (size_t ei : byOperand[opIdx]) {
            const int b0 = binY(edges[ei].loY), b1 = binY(edges[ei].hiY);
            for (int b = b0; b <= b1; ++b) bins[opIdx][b].push_back(ei);
        }
    }

    auto inside = [&](f64 x, f64 y, int opIdx) -> bool {
        bool v = false;
        for (size_t ei : bins[opIdx][binY(y)]) {
            const auto& e = edges[ei];
            if ((e.ay > y) != (e.by > y) && e.hiX >= x - 1e-12 && x < e.ax + (y - e.ay) * e.dx / e.dy) {
                v = !v;
            }
        }
        return v;
    };
    auto resultInside = [&](f64 x, f64 y) -> bool {
        const bool a = inside(x, y, 0), b = inside(x, y, 1);
        if (op == Op::Union) return a || b;
        if (op == Op::Difference) return a && !b;
        return a && b;
    };

    std::vector<Vec2> points;
    std::unordered_map<Cell2KeyP, std::vector<u32>, Cell2KeyPHash> buckets;
    constexpr f64 cell = eps * 4.0;
    auto addVertex = [&](f64 x, f64 y) -> u32 {
        const i64 ix = static_cast<i64>(std::floor(x / cell));
        const i64 iy = static_cast<i64>(std::floor(y / cell));
        i32 id = -1;
        f64 best = cell * cell;
        for (i64 dx = -1; dx <= 1; ++dx) {
            for (i64 dy = -1; dy <= 1; ++dy) {
                auto it = buckets.find({ix + dx, iy + dy});
                if (it == buckets.end()) continue;
                for (u32 i : it->second) {
                    const f64 d = (points[i][0] - x) * (points[i][0] - x) + (points[i][1] - y) * (points[i][1] - y);
                    if (d <= best) {
                        id = static_cast<i32>(i);
                        best = d;
                    }
                }
            }
        }
        if (id >= 0) return static_cast<u32>(id);
        const u32 nid = static_cast<u32>(points.size());
        points.push_back({x, y});
        buckets[{ix, iy}].push_back(nid);
        return nid;
    };

    struct OutSeg {
        u32 a = 0;
        u32 b = 0;
        SegTrace trace{};
    };
    std::vector<OutSeg> segments;
    std::unordered_map<u64, size_t> unique;
    u32 testedSegments = 0;

    for (auto& e : edges) {
        std::sort(e.cuts.begin(), e.cuts.end());
        std::vector<f64> cuts;
        cuts.reserve(e.cuts.size());
        for (f64 t : e.cuts) {
            if (cuts.empty() || t - cuts.back() > eps / e.len) cuts.push_back(t);
        }
        for (size_t i = 0; i + 1 < cuts.size(); ++i) {
            const f64 a = cuts[i], b = cuts[i + 1], len = (b - a) * e.len;
            if (len <= eps) continue;
            ++testedSegments;
            const f64 mx = e.ax + e.dx * (a + b) * 0.5;
            const f64 my = e.ay + e.dy * (a + b) * 0.5;
            const f64 d = std::min(eps * 8.0, len * 0.05);
            const f64 nx = -e.dy / e.len * d, ny = e.dx / e.len * d;
            const bool left = resultInside(mx + nx, my + ny);
            const bool right = resultInside(mx - nx, my - ny);
            if (left == right) continue;
            u32 p = addVertex(e.ax + e.dx * a, e.ay + e.dy * a);
            u32 q = addVertex(e.ax + e.dx * b, e.ay + e.dy * b);
            if (p == q) continue;
            if (!left) std::swap(p, q);
            const u64 k = packUndirected(p, q);
            auto it = unique.find(k);
            if (it != unique.end()) {
                if (segments[it->second].a != p) {
                    out.ok = false;
                    out.error = "Planar Boolean has conflicting coincident boundaries";
                    return out;
                }
                continue;
            }
            unique.emplace(k, segments.size());
            OutSeg seg{p, q, {}};
            if (curveSource) {
                if (!e.hasSource || e.source.curve >= curveSource->curves.size()) {
                    out.ok = false;
                    out.error = "Spline Boolean curve provenance is invalid";
                    return out;
                }
                const f64 ta = e.source.t0 + (e.source.t1 - e.source.t0) * a;
                const f64 tb = e.source.t0 + (e.source.t1 - e.source.t0) * b;
                seg.trace = {
                    e.source.curve,
                    left ? ta : tb,
                    left ? tb : ta,
                    {e.source.t0, e.source.t1},
                    {e.source.t0, e.source.t1},
                    true
                };
            }
            segments.push_back(seg);
        }
    }

    std::vector<std::vector<size_t>> outAdj(points.size());
    std::vector<u32> inCount(points.size(), 0);
    for (size_t i = 0; i < segments.size(); ++i) {
        outAdj[segments[i].a].push_back(i);
        ++inCount[segments[i].b];
    }
    for (size_t i = 0; i < points.size(); ++i) {
        if (inCount[i] != outAdj[i].size()) {
            out.ok = false;
            out.error = "Planar Boolean boundary did not close at vertex " + std::to_string(i);
            return out;
        }
    }

    std::vector<i32> next(segments.size(), -1);
    constexpr f64 tau = 2.0 * 3.14159265358979323846;
    for (size_t i = 0; i < segments.size(); ++i) {
        const u32 a = segments[i].a, b = segments[i].b;
        const Vec2 p = points[a], q = points[b];
        const f64 back = std::atan2(p[1] - q[1], p[0] - q[0]);
        f64 best = kInf;
        i32 chosen = -1;
        for (size_t j : outAdj[b]) {
            const Vec2 r = points[segments[j].b];
            f64 angle = std::fmod(back - std::atan2(r[1] - q[1], r[0] - q[0]) + tau, tau);
            if (angle < 0.0) angle += tau;
            if (angle < best) {
                best = angle;
                chosen = static_cast<i32>(j);
            }
        }
        if (chosen < 0) {
            out.ok = false;
            out.error = "Planar Boolean produced an open contour";
            return out;
        }
        next[i] = chosen;
    }

    std::vector<u8> used(segments.size(), 0);
    std::vector<std::vector<SegTrace>> curveWalks;
    for (size_t seed = 0; seed < segments.size(); ++seed) {
        if (used[seed]) continue;
        size_t i = seed;
        std::vector<Vec2> loop;
        std::vector<SegTrace> traces;
        do {
            if (used[i]) {
                out.ok = false;
                out.error = "Planar Boolean boundary walk is ambiguous";
                return out;
            }
            used[i] = 1;
            loop.push_back(points[segments[i].a]);
            if (curveSource) traces.push_back(segments[i].trace);
            i = static_cast<size_t>(next[i]);
        } while (i != seed);

        std::vector<Vec2> clean;
        const size_t nL = loop.size();
        for (size_t j = 0; j < nL; ++j) {
            const Vec2 a = loop[(j + nL - 1) % nL], b = loop[j], c = loop[(j + 1) % nL];
            const f64 x = b[0] - a[0], y = b[1] - a[1], X = c[0] - b[0], Y = c[1] - b[1];
            if (std::abs(cross2(x, y, X, Y)) > eps * std::min(std::hypot(x, y), std::hypot(X, Y)) ||
                x * X + y * Y < 0.0) {
                clean.push_back(b);
            }
        }
        if (clean.size() < 3) continue;
        f64 area = 0.0;
        for (size_t j = 0; j < clean.size(); ++j) {
            const Vec2 a = clean[j], b = clean[(j + 1) % clean.size()];
            area += a[0] * b[1] - b[0] * a[1];
        }
        if (std::abs(area) <= eps * eps) continue;
        std::vector<Vec2> worldLoop;
        worldLoop.reserve(clean.size());
        for (const auto& p : clean) worldLoop.push_back({p[0] * scale + ox, p[1] * scale + oy});
        out.contours.push_back(std::move(worldLoop));
        if (curveSource) curveWalks.push_back(std::move(traces));
    }

    if (curveSource) {
        if (!planarCurveFragments(curveWalks, *curveSource, scale, ox, oy, out)) return out;
    }

    out.ok = true;
    out.inputEdges = static_cast<u32>(edges.size());
    out.pairTests = pairTests;
    out.intersections = intersections;
    out.testedSegments = testedSegments;
    out.outputContours = static_cast<u32>(out.contours.size());
    u32 outEdges = 0;
    for (const auto& c : out.contours) outEdges += static_cast<u32>(c.size());
    out.outputEdges = outEdges;
    out.tolerance = eps * scale;
    out.wallMs = nowMs() - started;
    return out;
}

} // namespace frame::cad::boolean_kernel
