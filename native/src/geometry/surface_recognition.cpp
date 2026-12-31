#include "geometry/surface_recognition.hpp"
#include "core/rounding.hpp"
#include "core/expansion_budget.hpp"
#include "geometry/cage_resolver.hpp"
#include "geometry/spline_bevel.hpp"
#include "geometry/spline_authoring.hpp"
#include "geometry/spline_outline.hpp"
#include "geometry/spline_sampling.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <limits>
#include <numeric>
#include <ratio>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace frame::surface_recognition {

namespace {

constexpr f64 kTau = 2.0 * kPiD;

bool topologyMatches(const SourceTopologyInfo& source, const cage_resolver::ResolveDiagnostics& d) {
    return d.hasComponents && d.components == source.components &&
           d.hasEulerCharacteristic && d.eulerCharacteristic == source.eulerCharacteristic &&
           d.hasUnresolvedBoundary && d.unresolvedBoundary.empty();
}

inline f64 dist3(Vec3d a, Vec3d b) { return length(b - a); }
inline Vec3d unit3(Vec3d v) {
    const f64 l = length(v);
    return l > 0.0 ? (v * (1.0 / l)) : Vec3d{0.0, 0.0, 0.0};
}
inline Vec3d lerp3(Vec3d a, Vec3d b, f64 t) { return a + (b - a) * t; }
inline Vec3d mean3(const std::vector<Vec3d>& pts) {
    Vec3d s{};
    for (const auto& p : pts) s = s + p;
    return pts.empty() ? Vec3d{} : (s * (1.0 / static_cast<f64>(pts.size())));
}
inline f64 toPrecision14(f64 v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.14g", v);
    return std::strtod(buf, nullptr);
}
inline f64 signD(f64 x) {
    return x > 0.0 ? 1.0 : (x < 0.0 ? -1.0 : 0.0);
}
inline f64 wrapTau(f64 x) {
    f64 r = std::fmod(x, kTau);
    if (r < 0.0) r += kTau;
    return r;
}
inline f64 wrapPi(f64 a) {
    return std::atan2(std::sin(a), std::cos(a));
}

// =============================================================================
// Linear algebra & primitive fitters (exact port of createEngineeringRecognition)
// =============================================================================

template <int N>
bool solveNxN(std::array<std::array<f64, N>, N> A, std::array<f64, N> b, std::array<f64, N>& out) {
    std::array<std::array<f64, N + 1>, N> M{};
    for (int i = 0; i < N; ++i) {
        for (int j = 0; j < N; ++j) M[i][j] = A[i][j];
        M[i][N] = b[i];
    }
    for (int j = 0; j < N; ++j) {
        int k = j;
        for (int i = j + 1; i < N; ++i) {
            if (std::abs(M[i][j]) > std::abs(M[k][j])) k = i;
        }
        if (std::abs(M[k][j]) < 1e-14) return false;
        if (k != j) std::swap(M[j], M[k]);
        const f64 v = M[j][j];
        for (int c = j; c <= N; ++c) M[j][c] /= v;
        for (int i = 0; i < N; ++i) {
            if (i == j) continue;
            const f64 f = M[i][j];
            for (int c = j; c <= N; ++c) M[i][c] -= f * M[j][c];
        }
    }
    for (int i = 0; i < N; ++i) out[i] = M[i][N];
    return true;
}

template <int N>
bool leastSquares(const std::vector<std::array<f64, N>>& rows,
                  const std::vector<f64>& vals,
                  std::array<f64, N>& out) {
    if (rows.empty()) return false;
    std::array<std::array<f64, N>, N> A{};
    std::array<f64, N> b{};
    for (size_t k = 0; k < rows.size(); ++k) {
        const auto& r = rows[k];
        const f64 vk = vals[k];
        for (int i = 0; i < N; ++i) {
            b[i] += r[i] * vk;
            for (int j = 0; j < N; ++j) A[i][j] += r[i] * r[j];
        }
    }
    return solveNxN<N>(A, b, out);
}

struct Eig3 { f64 value = 0.0; Vec3d vector{}; };

std::array<Eig3, 3> eigen3(const std::vector<Vec3d>& points, Vec3d center) {
    f64 a[3][3] = {};
    f64 v[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (const auto& p : points) {
        const f64 d[3] = {p.x - center.x, p.y - center.y, p.z - center.z};
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) a[i][j] += d[i] * d[j];
    }
    for (int step = 0; step < 32; ++step) {
        int p = 0, q = 1;
        if (std::abs(a[0][2]) > std::abs(a[p][q])) { p = 0; q = 2; }
        if (std::abs(a[1][2]) > std::abs(a[p][q])) { p = 1; q = 2; }
        if (std::abs(a[p][q]) < 1e-15) break;
        const f64 t = 0.5 * std::atan2(2.0 * a[p][q], a[q][q] - a[p][p]);
        const f64 c = std::cos(t), s = std::sin(t);
        for (int i = 0; i < 3; ++i) {
            const f64 x = a[i][p], y = a[i][q];
            a[i][p] = c * x - s * y;
            a[i][q] = s * x + c * y;
            const f64 u = v[i][p], w = v[i][q];
            v[i][p] = c * u - s * w;
            v[i][q] = s * u + c * w;
        }
        for (int i = 0; i < 3; ++i) {
            const f64 x = a[p][i], y = a[q][i];
            a[p][i] = c * x - s * y;
            a[q][i] = s * x + c * y;
        }
    }
    std::array<Eig3, 3> out = {{
        {a[0][0], unit3({v[0][0], v[1][0], v[2][0]})},
        {a[1][1], unit3({v[0][1], v[1][1], v[2][1]})},
        {a[2][2], unit3({v[0][2], v[1][2], v[2][2]})}
    }};
    std::sort(out.begin(), out.end(), [](const Eig3& x, const Eig3& y) { return x.value < y.value; });
    return out;
}

std::pair<Vec3d, Vec3d> basis3(Vec3d n) {
    const f64 ax = std::abs(n.x), ay = std::abs(n.y), az = std::abs(n.z);
    Vec3d a{0.0, 0.0, 0.0};
    if (ax <= ay && ax <= az) a.x = 1.0;
    else if (ay <= az) a.y = 1.0;
    else a.z = 1.0;
    const Vec3d u = unit3(a - n * dot(a, n));
    return {u, cross(n, u)};
}

Vec3d canonical3(Vec3d n) {
    n = unit3(n);
    const f64 ax = std::abs(n.x), ay = std::abs(n.y), az = std::abs(n.z);
    const f64 dom = (ax >= ay && ax >= az) ? n.x : ((ay >= az) ? n.y : n.z);
    return dom < 0.0 ? (n * -1.0) : n;
}

f64 niceVal(f64 x, f64 t) {
    if (!std::isfinite(x)) return x;
    if (std::abs(x) <= t) return 0.0;
    const f64 start = std::pow(10.0, std::ceil(std::log10(std::max(std::abs(x), t))));
    for (f64 g = start; g >= t * 0.1; g /= 10.0) {
        const f64 steps[2] = {g, g * 0.5};
        for (f64 step : steps) {
            const f64 v = roundTiesUp(x / step) * step;
            if (std::abs(v - x) <= t) return toPrecision14(v);
        }
    }
    return x;
}

Vec3d cleanPoint3(Vec3d p, f64 t) {
    return {niceVal(p.x, t), niceVal(p.y, t), niceVal(p.z, t)};
}

Vec3d cleanAxis3(Vec3d n, f64 span, f64 t) {
    n = canonical3(n);
    const Vec3d axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int i = 0; i < 3; ++i) {
        if (length(cross(n, axes[i])) * span < t) return axes[i];
    }
    return n;
}

struct AngRange { f64 start = 0.0; f64 size = 0.0; f64 gap = 0.0; };

AngRange angularRange(const std::vector<f64>& angles) {
    if (angles.empty()) return {};
    std::vector<f64> a(angles.size());
    for (size_t i = 0; i < angles.size(); ++i) a[i] = wrapTau(angles[i]);
    std::sort(a.begin(), a.end());
    f64 gap = 0.0;
    size_t at = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        const f64 d = (i + 1u < a.size() ? a[i + 1u] : (a[0] + kTau)) - a[i];
        if (d > gap) { gap = d; at = i; }
    }
    return {a[(at + 1u) % a.size()], kTau - gap, gap};
}

enum class ModelKind : u8 { None = 0, Plane, Circle, Sphere, Cylinder, Cone };

struct SurfaceModel {
    ModelKind kind = ModelKind::None;
    // Plane
    Vec3d n{};
    f64   d = 0.0;
    // Circle / Sphere / Cylinder / Cone
    Vec3d center{};
    f64   r = 0.0;
    f64   s = 0.0; // cone slope
    Vec3d axis{};
    Vec3d u{};
    Vec3d v{};
    f64   error = 0.0;
};

std::optional<SurfaceModel> fitPlane(const std::vector<Vec3d>& points, f64 t) {
    if (points.empty()) return std::nullopt;
    const Vec3d c = mean3(points);
    const auto e = eigen3(points, c);
    const Vec3d raw = canonical3(e[0].vector);
    const f64 offset = dot(raw, c);
    auto residual = [&](Vec3d nv, f64 dv) -> f64 {
        f64 err = 0.0;
        for (const auto& p : points) err = std::max(err, std::abs(dot(nv, p) - dv));
        return err;
    };
    const f64 rawError = residual(raw, offset);
    const f64 snap = std::min(t * 0.2, std::max(t * 0.001, rawError));
    const Vec3d n = cleanAxis3(raw, std::sqrt(std::max(0.0, e[2].value) / static_cast<f64>(points.size())) * 4.0, snap);
    const f64 d = niceVal(dot(n, c), snap);
    const f64 err = residual(n, d);
    if (err <= t) {
        SurfaceModel m{}; m.kind = ModelKind::Plane; m.n = n; m.d = d; m.error = err;
        return m;
    }
    if (rawError <= t) {
        SurfaceModel m{}; m.kind = ModelKind::Plane; m.n = raw; m.d = offset; m.error = rawError;
        return m;
    }
    return std::nullopt;
}

std::optional<SurfaceModel> fitCircle(const std::vector<Vec3d>& points, f64 t) {
    if (points.size() < 5u) return std::nullopt;
    const auto pl = fitPlane(points, t);
    if (!pl) return std::nullopt;
    const Vec3d c = mean3(points);
    const auto [u, v] = basis3(pl->n);
    std::vector<std::array<f64, 3>> rows(points.size());
    std::vector<f64> vals(points.size());
    for (size_t i = 0; i < points.size(); ++i) {
        const Vec3d d = points[i] - c;
        const f64 x = dot(d, u), y = dot(d, v);
        rows[i] = {2.0 * x, 2.0 * y, 1.0};
        vals[i] = x * x + y * y;
    }
    std::array<f64, 3> fit{};
    if (!leastSquares<3>(rows, vals, fit)) return std::nullopt;
    const f64 rad2 = fit[2] + fit[0] * fit[0] + fit[1] * fit[1];
    if (!(rad2 > 0.0)) return std::nullopt;
    Vec3d center = cleanPoint3(c + u * fit[0] + v * fit[1], t * 0.2);
    const f64 r = niceVal(std::sqrt(rad2), t * 0.2);
    if (!(r > t * 3.0)) return std::nullopt;
    for (const auto& p : points) {
        if (std::abs(dist3(p, center) - r) > t) return std::nullopt;
    }
    SurfaceModel m{};
    m.kind = ModelKind::Circle;
    m.center = center;
    m.r = r;
    m.n = pl->n;
    m.u = u;
    m.v = v;
    return m;
}

std::optional<SurfaceModel> fitSphere(const std::vector<Vec3d>& points, f64 t) {
    if (points.size() < 12u) return std::nullopt;
    const Vec3d c = mean3(points);
    std::vector<std::array<f64, 4>> rows(points.size());
    std::vector<f64> vals(points.size());
    for (size_t i = 0; i < points.size(); ++i) {
        const Vec3d p = points[i] - c;
        rows[i] = {2.0 * p.x, 2.0 * p.y, 2.0 * p.z, 1.0};
        vals[i] = dot(p, p);
    }
    std::array<f64, 4> s{};
    if (!leastSquares<4>(rows, vals, s)) return std::nullopt;
    const Vec3d off{s[0], s[1], s[2]};
    const f64 rad2 = s[3] + dot(off, off);
    if (!(rad2 > 0.0)) return std::nullopt;
    const Vec3d center = cleanPoint3(c + off, t * 0.2);
    const f64 r = niceVal(std::sqrt(rad2), t * 0.2);
    if (!(r > t * 4.0)) return std::nullopt;
    f64 maxErr = 0.0;
    for (const auto& p : points) {
        const f64 e = std::abs(dist3(p, center) - r);
        if (e > t) return std::nullopt;
        maxErr = std::max(maxErr, e);
    }
    SurfaceModel m{};
    m.kind = ModelKind::Sphere;
    m.center = center;
    m.r = r;
    m.error = maxErr;
    return m;
}

std::optional<SurfaceModel> fitRevolution(const std::vector<Vec3d>& points,
                                          const std::vector<Vec3d>& normals,
                                          f64 t) {
    if (points.size() < 12u || normals.empty()) return std::nullopt;
    const Vec3d origin = mean3(points);
    std::vector<Vec3d> ps(points.size());
    f64 span = 0.0;
    for (size_t i = 0; i < points.size(); ++i) {
        ps[i] = points[i] - origin;
        span = std::max(span, length(ps[i]));
    }
    const auto eigN = eigen3(normals, mean3(normals));
    const std::array<Vec3d, 3> axes = {canonical3(eigN[0].vector), canonical3(eigN[1].vector), canonical3(eigN[2].vector)};

    const size_t count = std::min<size_t>(256u, ps.size());
    std::vector<Vec3d> sample;
    sample.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const size_t start = (i * ps.size()) / count;
        const size_t end   = ((i + 1u) * ps.size()) / count;
        const u32 hash = static_cast<u32>(static_cast<u32>(i + 1u) * 2654435761u);
        sample.push_back(ps[start + (hash % std::max<size_t>(1u, end - start))]);
    }

    std::optional<SurfaceModel> best;
    for (const auto& seed : axes) {
        const auto [u, v] = basis3(seed);
        std::vector<Vec3d> local(sample.size());
        std::vector<std::array<f64, 3>> cRows(sample.size());
        std::vector<f64> cVals(sample.size());
        for (size_t i = 0; i < sample.size(); ++i) {
            const f64 lx = dot(sample[i], u), ly = dot(sample[i], v), lz = dot(sample[i], seed);
            local[i] = {lx, ly, lz};
            cRows[i] = {2.0 * lx, 2.0 * ly, 1.0};
            cVals[i] = lx * lx + ly * ly;
        }
        std::array<f64, 3> f{};
        if (!leastSquares<3>(cRows, cVals, f)) continue;
        std::vector<std::array<f64, 2>> lRows(sample.size());
        std::vector<f64> lVals(sample.size());
        for (size_t i = 0; i < sample.size(); ++i) {
            lRows[i] = {1.0, local[i].z};
            lVals[i] = std::hypot(local[i].x - f[0], local[i].y - f[1]);
        }
        std::array<f64, 2> line{};
        if (!leastSquares<2>(lRows, lVals, line)) continue;

        std::array<f64, 6> x = {f[0], f[1], 0.0, 0.0, line[0], line[1]};
        f64 lambda = 1e-4;

        auto objective = [&](const std::array<f64, 6>& st,
                             std::array<std::array<f64, 6>, 6>* A,
                             std::array<f64, 6>* b) -> f64 {
            const f64 cx = st[0], cy = st[1], tx = st[2], ty = st[3], r = st[4], s = st[5];
            const f64 inv = 1.0 / std::hypot(tx, ty, 1.0);
            const f64 ax = tx * inv, ay = ty * inv;
            const f64 normalizer = 1.0 / std::hypot(1.0, s);
            f64 loss = 0.0;
            for (const auto& p : local) {
                const f64 dx = p.x - cx, dy = p.y - cy;
                const f64 h = dx * ax + dy * ay + p.z * inv;
                const f64 rx = dx - h * ax, ry = dy - h * ay, rz = p.z - h * inv;
                const f64 R = std::hypot(rx, ry, rz);
                const f64 err = (R - r - s * h) * normalizer;
                loss += err * err;
                if (!A) continue;
                const f64 radial = R > span * 1e-14 ? (1.0 / R) : 0.0;
                const f64 tilt = -(h * radial + s) * inv * normalizer;
                const f64 J[6] = {
                    (s * ax - rx * radial) * normalizer,
                    (s * ay - ry * radial) * normalizer,
                    tilt * rx,
                    tilt * ry,
                    -normalizer,
                    -h * normalizer - err * s * normalizer * normalizer
                };
                for (int i = 0; i < 6; ++i) {
                    (*b)[i] -= J[i] * err;
                    for (int j = 0; j < 6; ++j) (*A)[i][j] += J[i] * J[j];
                }
            }
            return loss;
        };

        f64 loss = objective(x, nullptr, nullptr);
        const f64 lossStop = static_cast<f64>(count) * (t * 1e-5) * (t * 1e-5);
        for (int iter = 0; iter < 24 && loss > lossStop; ++iter) {
            std::array<std::array<f64, 6>, 6> A{};
            std::array<f64, 6> b{};
            objective(x, &A, &b);
            for (int i = 0; i < 6; ++i) A[i][i] += lambda * std::max(1.0, A[i][i]);
            std::array<f64, 6> d{};
            if (!solveNxN<6>(A, b, d)) break;
            std::array<f64, 6> nxt{};
            for (int i = 0; i < 6; ++i) nxt[i] = x[i] + d[i];
            const f64 score = objective(nxt, nullptr, nullptr);
            if (score < loss) {
                x = nxt;
                if (loss - score < t * t * 1e-7) break;
                loss = score;
                lambda *= 0.3;
            } else {
                lambda *= 10.0;
            }
        }

        const Vec3d axisRaw = unit3(seed + u * x[2] + v * x[3]);
        SurfaceModel m{};
        m.axis = cleanAxis3(axisRaw, span, t * 0.15);
        m.center = origin + u * x[0] + v * x[1];
        m.r = x[4];
        m.s = x[5];
        if (dot(axisRaw, m.axis) < 0.0) m.s = -m.s;
        const f64 shift = dot(m.center, m.axis);
        m.center = m.center - m.axis * shift;
        m.r -= m.s * shift;
        m.center = cleanPoint3(m.center, t * 0.1);
        if (std::abs(m.s) * span < t * 0.25) m.s = 0.0;
        m.r = niceVal(m.r, t * 0.1);

        f64 maxE = 0.0;
        const f64 nrm = std::hypot(1.0, m.s);
        for (const auto& p : points) {
            const Vec3d d = p - m.center;
            const f64 z = dot(d, m.axis);
            const f64 rad = m.r + m.s * z;
            if (rad < -t) { maxE = std::numeric_limits<f64>::infinity(); break; }
            maxE = std::max(maxE, std::abs(length(d - m.axis * z) - rad) / nrm);
            if (maxE > t) break;
        }
        if (!(maxE <= t)) continue;
        const auto [bu, bv] = basis3(m.axis);
        std::vector<f64> angles(points.size());
        std::unordered_set<i64> buckets;
        for (size_t i = 0; i < points.size(); ++i) {
            const Vec3d d = points[i] - m.center;
            angles[i] = std::atan2(dot(d, bv), dot(d, bu));
            buckets.insert(static_cast<i64>(roundTiesUp(angles[i] * 100.0)));
        }
        const auto spread = angularRange(angles);
        if (spread.size < kPiD / 180.0 || buckets.size() < 3u) continue;
        m.kind = (m.s == 0.0) ? ModelKind::Cylinder : ModelKind::Cone;
        m.u = bu;
        m.v = bv;
        m.error = maxE;
        if (maxE <= t * 0.001) return m;
        if (!best || m.error < best->error) best = m;
    }
    return best;
}

// =============================================================================
// Topology, spatial index, chains, profiles
// =============================================================================

struct TopoFace {
    std::array<u32, 3> vs{};
    Vec3d              normal{};
    f64                area = 0.0;
    std::vector<u32>   neighbors;
    i32                region = -1;
    u32                source = 0;
};

struct TopoEdge {
    u32              a = 0;
    u32              b = 0;
    std::vector<u32> faces;
};

struct TopoBad {
    u32 degenerate  = 0;
    u32 duplicates  = 0;
    u32 nonManifold = 0;
};

struct MeshTopo {
    std::vector<Vec3d>              points;
    std::vector<TopoFace>           faces;
    std::vector<TopoEdge>           edges;
    std::unordered_map<u64, u32>    edgeIndex;
    TopoBad                         bad{};
};

inline u64 edgeKeyU64(u32 a, u32 b) {
    const u32 lo = std::min(a, b), hi = std::max(a, b);
    return (static_cast<u64>(lo) << 32u) | static_cast<u64>(hi);
}

struct PointIndex {
    std::array<std::vector<u32>, 3> sorted;
    const std::vector<Vec3d>* pts = nullptr;

    void build(const std::vector<u32>& ids, const std::vector<Vec3d>& points) {
        pts = &points;
        for (int k = 0; k < 3; ++k) {
            sorted[k] = ids;
            std::sort(sorted[k].begin(), sorted[k].end(), [&](u32 a, u32 b) {
                const f64 va = k == 0 ? points[a].x : (k == 1 ? points[a].y : points[a].z);
                const f64 vb = k == 0 ? points[b].x : (k == 1 ? points[b].y : points[b].z);
                return va < vb;
            });
        }
    }

    size_t bound(int k, f64 value, bool upper) const {
        const auto& row = sorted[k];
        size_t lo = 0, hi = row.size();
        while (lo < hi) {
            const size_t mid = (lo + hi) >> 1u;
            const Vec3d& p = (*pts)[row[mid]];
            const f64 x = k == 0 ? p.x : (k == 1 ? p.y : p.z);
            if (x < value || (upper && x == value)) lo = mid + 1u;
            else hi = mid;
        }
        return lo;
    }

    template <typename Fn>
    void query(Vec3d lo, Vec3d hi, Fn&& visit) const {
        const f64 loA[3] = {lo.x, lo.y, lo.z};
        const f64 hiA[3] = {hi.x, hi.y, hi.z};
        int axis = 0;
        size_t first = 0, last = sorted[0].size();
        for (int k = 0; k < 3; ++k) {
            const size_t a = bound(k, loA[k], false);
            const size_t b = bound(k, hiA[k], true);
            if (b - a < last - first) { axis = k; first = a; last = b; }
        }
        for (size_t i = first; i < last; ++i) {
            const u32 id = sorted[axis][i];
            const Vec3d& p = (*pts)[id];
            if (p.x >= lo.x && p.x <= hi.x && p.y >= lo.y && p.y <= hi.y && p.z >= lo.z && p.z <= hi.z) {
                visit(id, p);
            }
        }
    }
};

bool buildTopology(const f32* posF32,
                   const f64* posF64,
                   u32 vertCount,
                   const u32* idxPtr,
                   u32 idxCount,
                   f64 t,
                   bool repair,
                   MeshTopo& out,
                   std::string* outError) {
    out = MeshTopo{};
    const f64 w = std::max(t * 1e-3, 1e-10);
    const f64 w2 = w * w;
    const f64 invW = 1.0 / w;

    struct I3Hash {
        size_t operator()(const std::array<i64, 3>& k) const noexcept {
            u64 h = static_cast<u64>(k[0]) * 73856093ull ^
                    static_cast<u64>(k[1]) * 19349663ull ^
                    static_cast<u64>(k[2]) * 83492791ull;
            h ^= h >> 33u;
            return static_cast<size_t>(h);
        }
    };
    std::unordered_map<std::array<i64, 3>, std::vector<u32>, I3Hash> buckets;
    std::vector<u32> map(vertCount);
    out.points.reserve(vertCount);

    for (u32 i = 0; i < vertCount; ++i) {
        const f64 x = posF64 ? posF64[i * 3u + 0u] : static_cast<f64>(posF32[i * 3u + 0u]);
        const f64 y = posF64 ? posF64[i * 3u + 1u] : static_cast<f64>(posF32[i * 3u + 1u]);
        const f64 z = posF64 ? posF64[i * 3u + 2u] : static_cast<f64>(posF32[i * 3u + 2u]);
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
            if (outError) *outError = "Mesh has non-finite coordinates";
            return false;
        }
        const i64 cx = static_cast<i64>(std::floor(x * invW));
        const i64 cy = static_cast<i64>(std::floor(y * invW));
        const i64 cz = static_cast<i64>(std::floor(z * invW));
        i32 bestId = -1;
        f64 bestD2 = w2;
        for (i64 dx = -1; dx <= 1; ++dx)
            for (i64 dy = -1; dy <= 1; ++dy)
                for (i64 dz = -1; dz <= 1; ++dz) {
                    auto it = buckets.find({cx + dx, cy + dy, cz + dz});
                    if (it == buckets.end()) continue;
                    for (u32 id : it->second) {
                        const Vec3d& q = out.points[id];
                        const f64 ex = q.x - x, ey = q.y - y, ez = q.z - z;
                        const f64 d2 = ex * ex + ey * ey + ez * ez;
                        if (d2 <= bestD2) { bestD2 = d2; bestId = static_cast<i32>(id); }
                    }
                }
        if (bestId < 0) {
            bestId = static_cast<i32>(out.points.size());
            out.points.push_back({x, y, z});
            buckets[{cx, cy, cz}].push_back(static_cast<u32>(bestId));
        }
        map[i] = static_cast<u32>(bestId);
    }

    const u32 totalIdx = idxPtr ? idxCount : vertCount;
    struct TriKeyHash {
        size_t operator()(const std::array<u32, 3>& k) const noexcept {
            return static_cast<size_t>(k[0] * 73856093u ^ k[1] * 19349663u ^ k[2] * 83492791u);
        }
    };
    std::unordered_set<std::array<u32, 3>, TriKeyHash> seen;
    seen.reserve(totalIdx / 3u + 1u);
    out.faces.reserve(totalIdx / 3u);

    for (u32 i = 0; i < totalIdx - totalIdx % 3u; i += 3u) {
        const u32 r0 = idxPtr ? idxPtr[i] : i;
        const u32 r1 = idxPtr ? idxPtr[i + 1u] : (i + 1u);
        const u32 r2 = idxPtr ? idxPtr[i + 2u] : (i + 2u);
        if (r0 >= vertCount || r1 >= vertCount || r2 >= vertCount) {
            if (outError) *outError = "Mesh index out of range";
            return false;
        }
        const std::array<u32, 3> vs = {map[r0], map[r1], map[r2]};
        const Vec3d nrm = cross(out.points[vs[1]] - out.points[vs[0]], out.points[vs[2]] - out.points[vs[0]]);
        const f64 area = length(nrm) * 0.5;
        if (area < w * w) { ++out.bad.degenerate; continue; }
        std::array<u32, 3> sk = vs;
        std::sort(sk.begin(), sk.end());
        if (!seen.insert(sk).second) { ++out.bad.duplicates; continue; }
        const u32 fIdx = static_cast<u32>(out.faces.size());
        out.faces.push_back({vs, unit3(nrm), area, {}, -1, i / 3u});
        for (int j = 0; j < 3; ++j) {
            const u32 a = vs[j], b = vs[(j + 1) % 3];
            const u64 k = edgeKeyU64(a, b);
            auto it = out.edgeIndex.find(k);
            if (it == out.edgeIndex.end()) {
                const u32 ei = static_cast<u32>(out.edges.size());
                out.edges.push_back({a, b, {fIdx}});
                out.edgeIndex.emplace(k, ei);
            } else {
                out.edges[it->second].faces.push_back(fIdx);
            }
        }
    }

    // Repair open edge T-junctions
    if (repair) {
        std::vector<u32> open;
        std::unordered_set<u32> endSet;
        std::vector<u32> ends;
        for (u32 ei = 0; ei < out.edges.size(); ++ei) {
            if (out.edges[ei].faces.size() == 1u) {
                open.push_back(ei);
                if (endSet.insert(out.edges[ei].a).second) ends.push_back(out.edges[ei].a);
                if (endSet.insert(out.edges[ei].b).second) ends.push_back(out.edges[ei].b);
            }
        }
        std::unordered_map<u64, std::vector<u32>> splits;
        if (!open.empty()) {
            PointIndex near;
            near.build(ends, out.points);
            for (u32 ei : open) {
                const auto& e = out.edges[ei];
                const Vec3d a = out.points[e.a], b = out.points[e.b];
                const Vec3d d = b - a;
                const f64 dd = dot(d, d);
                if (!(dd > 0.0)) continue;
                struct Cut { u32 v; f64 x; };
                std::vector<Cut> cuts;
                const Vec3d qLo{std::min(a.x, b.x) - 2.0 * w, std::min(a.y, b.y) - 2.0 * w, std::min(a.z, b.z) - 2.0 * w};
                const Vec3d qHi{std::max(a.x, b.x) + 2.0 * w, std::max(a.y, b.y) + 2.0 * w, std::max(a.z, b.z) + 2.0 * w};
                near.query(qLo, qHi, [&](u32 id, const Vec3d& p) {
                    if (id == e.a || id == e.b) return;
                    const f64 x = dot(p - a, d) / dd;
                    if (x > 1e-7 && x < 1.0 - 1e-7 && dist3(p, a + d * x) <= w * 2.0) cuts.push_back({id, x});
                });
                if (!cuts.empty()) {
                    std::sort(cuts.begin(), cuts.end(), [](const Cut& c0, const Cut& c1) { return c0.x < c1.x; });
                    std::vector<u32> cv;
                    cv.reserve(cuts.size());
                    for (const auto& c : cuts) cv.push_back(c.v);
                    splits.emplace(edgeKeyU64(e.a, e.b), std::move(cv));
                }
            }
        }
        if (!splits.empty()) {
            std::vector<u32> ix;
            std::vector<u32> sources;
            for (const auto& f : out.faces) {
                std::vector<std::array<u32, 3>> tris = {f.vs};
                for (int j = 0; j < 3; ++j) {
                    const u32 a = f.vs[j], b = f.vs[(j + 1) % 3];
                    auto itS = splits.find(edgeKeyU64(a, b));
                    if (itS == splits.end()) continue;
                    const auto& e = out.edges[out.edgeIndex.at(edgeKeyU64(a, b))];
                    std::vector<u32> path;
                    path.push_back(a);
                    if (e.a == a) path.insert(path.end(), itS->second.begin(), itS->second.end());
                    else path.insert(path.end(), itS->second.rbegin(), itS->second.rend());
                    path.push_back(b);
                    std::vector<std::array<u32, 3>> nextTris;
                    for (const auto& vs : tris) {
                        int pos = -1;
                        for (int k = 0; k < 3; ++k) {
                            if (vs[k] == a && vs[(k + 1) % 3] == b) { pos = k; break; }
                        }
                        if (pos < 0) nextTris.push_back(vs);
                        else {
                            const u32 opp = vs[(pos + 2) % 3];
                            for (size_t pi = 1; pi < path.size(); ++pi) nextTris.push_back({path[pi - 1u], path[pi], opp});
                        }
                    }
                    tris = std::move(nextTris);
                }
                for (const auto& tr : tris) {
                    ix.push_back(tr[0]); ix.push_back(tr[1]); ix.push_back(tr[2]);
                    sources.push_back(f.source);
                }
            }
            std::vector<f64> flatPts(out.points.size() * 3u);
            for (size_t i = 0; i < out.points.size(); ++i) {
                flatPts[i * 3u + 0u] = out.points[i].x;
                flatPts[i * 3u + 1u] = out.points[i].y;
                flatPts[i * 3u + 2u] = out.points[i].z;
            }
            const TopoBad savedBad = out.bad;
            MeshTopo repaired{};
            if (!buildTopology(nullptr, flatPts.data(), static_cast<u32>(out.points.size()),
                               ix.data(), static_cast<u32>(ix.size()), t, false, repaired, outError)) {
                return false;
            }
            for (auto& f : repaired.faces) f.source = sources[f.source];
            repaired.bad.degenerate += savedBad.degenerate;
            repaired.bad.duplicates += savedBad.duplicates;
            repaired.bad.nonManifold += savedBad.nonManifold;
            out = std::move(repaired);
            return true;
        }
    }

    for (const auto& e : out.edges) {
        if (e.faces.size() == 2u) {
            const u32 a = e.faces[0], b = e.faces[1];
            out.faces[a].neighbors.push_back(b);
            out.faces[b].neighbors.push_back(a);
        } else if (e.faces.size() > 2u) {
            ++out.bad.nonManifold;
        }
    }
    return true;
}

struct EdgeChain {
    std::vector<u32> ids;
    bool             closed = false;
};

std::vector<EdgeChain> traceEdgeChains(const MeshTopo& T, const std::vector<u32>& edgeIds) {
    std::vector<u32> vertOrder;
    std::unordered_map<u32, std::vector<u32>> at;
    std::unordered_set<u32> unused(edgeIds.begin(), edgeIds.end());
    for (u32 ei : edgeIds) {
        const auto& e = T.edges[ei];
        for (u32 v : {e.a, e.b}) {
            if (!at.contains(v)) vertOrder.push_back(v);
            at[v].push_back(ei);
        }
    }
    std::vector<EdgeChain> out;
    auto trace = [&](u32 start, u32 e) {
        std::vector<u32> ids = {start};
        u32 v = start;
        while (e != kInvalidU32 && unused.erase(e)) {
            const auto& ed = T.edges[e];
            v = (ed.a == v) ? ed.b : ed.a;
            ids.push_back(v);
            if (v == start || at[v].size() != 2u) break;
            u32 nxt = kInvalidU32;
            for (u32 cand : at[v]) if (unused.contains(cand)) { nxt = cand; break; }
            e = nxt;
        }
        out.push_back({std::move(ids), v == start});
    };
    for (u32 v : vertOrder) {
        const auto& inc = at[v];
        if (inc.size() != 2u) {
            for (u32 ei : inc) if (unused.contains(ei)) trace(v, ei);
        }
    }
    for (u32 ei : edgeIds) {
        if (unused.contains(ei)) trace(T.edges[ei].a, ei);
    }
    return out;
}

SourceTopologyInfo computeClosedMeshTopology(const MeshTopo& T) {
    if (T.edges.size() * 2u != T.faces.size() * 3u) return {};
    std::vector<u8> seen(T.faces.size(), 0u), used(T.points.size(), 0u);
    std::vector<u32> q(T.faces.size());
    u32 components = 0, vertices = 0;
    for (u32 i = 0; i < T.faces.size(); ++i) {
        if (seen[i]) continue;
        ++components;
        seen[i] = 1u;
        q[0] = i;
        u32 end = 1;
        for (u32 pos = 0; pos < end; ++pos) {
            const auto& f = T.faces[q[pos]];
            for (u32 v : f.vs) if (!used[v]) { used[v] = 1u; ++vertices; }
            for (u32 j : f.neighbors) if (!seen[j]) { seen[j] = 1u; q[end++] = j; }
        }
    }
    SourceTopologyInfo info{};
    info.valid = true;
    info.components = components;
    info.eulerCharacteristic = static_cast<i32>(vertices) - static_cast<i32>(T.edges.size()) + static_cast<i32>(T.faces.size());
    return info;
}

struct ProfileSpan {
    u32   a = 0;
    u32   b = 0;
    bool  hasHandles = false;
    Vec3d ha{};
    Vec3d hb{};
};

struct ProfileFit {
    std::vector<Vec3d>       points;
    std::vector<ProfileSpan> spans;
    Vec3d                    center{};
    f64                      r = 0.0;
    f64                      error = 0.0;
    f64                      sampleAngle = 0.0;
    f64                      tolerance = 0.0;
    bool                     freeform = false;
    u32                      first = 0;
};

std::vector<Vec3d> rimCorners(const std::vector<Vec3d>& ps, f64 t) {
    const size_t n = ps.size();
    std::vector<size_t> keep;
    for (size_t i = 0; i < n; ++i) {
        const Vec3d a = ps[(i + n - 1u) % n], p = ps[i], b = ps[(i + 1u) % n];
        const Vec3d u = p - a, v = b - p;
        const f64 bend = length(cross(u, v));
        if (dot(u, v) <= 0.0 || bend > std::min(0.003 * length(u) * length(v), t * 0.002 * dist3(a, b))) {
            keep.push_back(i);
        }
    }
    if (keep.size() < 3u || keep.size() == n) return ps;
    std::vector<Vec3d> out;
    for (size_t j = 0; j < keep.size(); ++j) {
        const size_t a = keep[j];
        const size_t b = (j + 1u < keep.size()) ? keep[j + 1u] : (keep[0] + n);
        const Vec3d d = ps[b % n] - ps[a];
        const f64 l = length(d);
        bool straight = true;
        for (size_t i = a + 1u; i < b && straight; ++i) {
            straight = dot(ps[i % n] - ps[(i - 1u) % n], d) > 0.0 &&
                       length(cross(ps[i % n] - ps[a], d)) <= t * 0.002 * l;
        }
        out.push_back(ps[a]);
        if (!straight) {
            for (size_t i = a + 1u; i < b; ++i) out.push_back(ps[i % n]);
        }
    }
    return out;
}

std::optional<ProfileFit> circularContour(const std::vector<Vec3d>& ps,
                                          Vec3d axis,
                                          f64 t,
                                          f64 cosCorner,
                                          f64 assemblyTol) {
    const auto corners = rimCorners(ps, t);
    if (corners.size() < 16u) return std::nullopt;
    const auto fit = fitCircle(corners, t * 0.015);
    if (!fit) return std::nullopt;
    const Vec3d center = fit->center - axis * dot(fit->center - ps[0], axis);
    const f64 r = fit->r;
    const auto [u, v] = basis3(axis);
    f64 turn = 0.0, err = 0.0;
    const f64 maxStep = std::min(std::acos(cosCorner), kPiD / 8.0) + 1e-5;
    for (size_t i = 0; i < ps.size(); ++i) {
        const Vec3d a = ps[i] - center;
        const Vec3d b = ps[(i + 1u) % ps.size()] - center;
        const Vec3d d = b - a;
        const f64 dd = dot(d, d);
        if (dd == 0.0) return std::nullopt;
        const f64 angle = std::atan2(dot(axis, cross(a, b)), dot(a, b));
        if (std::abs(angle) > maxStep || angle * turn < 0.0) return std::nullopt;
        turn += angle;
        const Vec3d near = a + d * std::clamp(-dot(a, d) / dd, 0.0, 1.0);
        err = std::max({err, std::abs(length(a) - r), std::abs(length(near) - r)});
    }
    err += r * 0.000273;
    if (std::abs(std::abs(turn) - kTau) > 1e-5 || err > std::max(t, std::min(assemblyTol, r * 0.012))) {
        return std::nullopt;
    }
    const std::array<Vec3d, 4> radial = {u, v, u * -1.0, v * -1.0};
    const f64 handle = r * (4.0 / 3.0) * std::tan(kPiD / 8.0);
    ProfileFit pf{};
    pf.points.resize(4);
    pf.spans.resize(4);
    for (u32 a = 0; a < 4u; ++a) {
        pf.points[a] = center + radial[a] * r;
        const u32 b = (a + 1u) % 4u;
        pf.spans[a] = {a, b, true, radial[b] * handle, radial[a] * handle};
    }
    pf.center = center;
    pf.r = r;
    pf.error = err;
    pf.sampleAngle = 360.0 / static_cast<f64>(corners.size());
    pf.tolerance = std::min(t * 0.2, r * 0.005);
    pf.freeform = true;
    return pf;
}

bool buildArcSpans(const std::vector<Vec3d>& path,
                   const SurfaceModel& model,
                   int offset,
                   int n,
                   f64 tolerance,
                   std::vector<ProfileSpan>& outSpans) {
    outSpans.clear();
    std::vector<Vec3d> radial(path.size());
    for (size_t i = 0; i < path.size(); ++i) radial[i] = unit3(path[i] - model.center);
    std::vector<f64> angles(path.size(), 0.0);
    f64 sign = 0.0, gap = 0.0;
    for (size_t i = 1; i < radial.size(); ++i) {
        const f64 d = std::atan2(dot(cross(radial[i - 1u], radial[i]), model.n), dot(radial[i - 1u], radial[i]));
        if (sign * d < 0.0) return false;
        if (d != 0.0) sign = signD(d);
        gap = std::max(gap, std::abs(d));
        angles[i] = angles[i - 1u] + d;
    }
    if (sign == 0.0 || model.r * (1.0 - std::cos(gap * 0.5) + 0.000273) > tolerance) return false;
    for (size_t first = 0; first + 1u < path.size(); ) {
        size_t end = first + 1u;
        while (end + 1u < path.size() && std::abs(angles[end + 1u] - angles[first]) <= kPiD * 0.5 + 1e-6) ++end;
        const f64 h = model.r * (4.0 / 3.0) * std::tan((angles[end] - angles[first]) * 0.25);
        const u32 ia = static_cast<u32>(((offset + static_cast<int>(first)) % n + n) % n);
        const u32 ib = static_cast<u32>(((offset + static_cast<int>(end)) % n + n) % n);
        outSpans.push_back({ia, ib, true, cross(model.n, radial[first]) * h, cross(model.n, radial[end]) * (-h)});
        first = end;
    }
    return true;
}

bool analyticProfile(const std::vector<Vec3d>& ps,
                     f64 t,
                     f64 cosCorner,
                     bool closed,
                     std::vector<ProfileSpan>& outSpans) {
    outSpans.clear();
    const size_t n = ps.size();
    if (n < 2u) return false;
    auto pt = [&](size_t i) -> const Vec3d& { return ps[i % n]; };
    const size_t count = closed ? n : (n - 1u);
    std::vector<size_t> cuts;
    if (!closed) cuts.push_back(0);
    std::vector<f64> lengths(count);
    std::vector<Vec3d> dirs(count);
    for (size_t i = 0; i < count; ++i) {
        const Vec3d d = pt(i + 1u) - pt(i);
        lengths[i] = length(d);
        dirs[i] = unit3(d);
    }
    std::vector<f64> bends(count, 0.0);
    for (size_t i = 0; i < count; ++i) {
        if (i > 0u || closed) bends[i] = length(cross(dirs[(i + count - 1u) % count], dirs[i]));
    }
    for (size_t i = closed ? 0u : 1u; i < count; ++i) {
        const size_t prev = (i + count - 1u) % count;
        const f64 a = lengths[prev], b = lengths[i];
        if (dot(dirs[prev], dirs[i]) < cosCorner || std::max(a, b) > 4.0 * std::min(a, b) ||
            (bends[i] > 1e-4 && ((bends[prev] < 1e-6 && (closed || prev > 0u)) ||
                                 (bends[(i + 1u) % count] < 1e-6 && (closed || i + 1u < count))))) {
            cuts.push_back(i);
        }
    }
    if (!closed) cuts.push_back(n - 1u);
    if (closed && cuts.size() < 2u) return false;
    const size_t intervals = closed ? cuts.size() : (cuts.size() - 1u);
    for (size_t k = 0; k < intervals; ++k) {
        const size_t a = cuts[k];
        const size_t b = (k + 1u < cuts.size()) ? cuts[k + 1u] : (cuts[0] + n);
        std::vector<Vec3d> path;
        path.reserve(b - a + 1u);
        for (size_t j = 0; j <= b - a; ++j) path.push_back(pt(a + j));
        const Vec3d dir = path.back() - path.front();
        const f64 sz = length(dir);
        const f64 fitTol = t * 0.12;
        bool isLine = sz > 0.0;
        if (isLine) {
            for (size_t j = 0; j < path.size(); ++j) {
                if (length(cross(path[j] - path[0], dir)) > sz * t * 0.001 ||
                    (j > 0u && dot(path[j] - path[j - 1u], dir) <= 0.0)) {
                    isLine = false;
                    break;
                }
            }
        }
        if (isLine) {
            outSpans.push_back({static_cast<u32>(a % n), static_cast<u32>(b % n), false, {}, {}});
            continue;
        }
        const auto model = fitCircle(path, fitTol);
        std::vector<ProfileSpan> arcs;
        if (!model || !buildArcSpans(path, *model, static_cast<int>(a), static_cast<int>(n), t * 0.5, arcs)) return false;
        outSpans.insert(outSpans.end(), arcs.begin(), arcs.end());
    }
    return true;
}

std::vector<ProfileSpan> circularRuns(const std::vector<Vec3d>& ps, f64 t, f64 cosCorner) {
    const int n = static_cast<int>(ps.size());
    auto at = [&](int i) -> const Vec3d& { return ps[((i % n) + n) % n]; };
    struct LocCirc { bool valid = false; Vec3d c{}; f64 r = 0.0; Vec3d n{}; f64 bend = 0.0; };
    std::vector<LocCirc> local(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        const Vec3d a = at(i - 1) - ps[i], b = at(i + 1) - ps[i];
        const Vec3d nrm = cross(a, b);
        const f64 nn = dot(nrm, nrm), aa = dot(a, a), bb = dot(b, b);
        if (!(aa * bb > 0.0) || !(nn > 0.0)) continue;
        const f64 bend = std::sqrt(nn / (aa * bb));
        if (!(bend > 0.015) || -dot(a, b) < cosCorner * std::sqrt(aa * bb)) continue;
        const Vec3d offset = (cross(b, nrm) * aa + cross(nrm, a) * bb) * (0.5 / nn);
        local[i] = {true, ps[i] + offset, length(offset), unit3(nrm), bend};
    }
    auto matches = [&](const LocCirc& a, const LocCirc& b) -> bool {
        if (!a.valid || !b.valid || dot(a.n, b.n) < 0.999) return false;
        const f64 r = std::min(a.r, b.r);
        const f64 mb = std::min(a.bend, b.bend);
        const f64 uncertainty = t * 0.001 / (mb * mb);
        return dist3(a.c, b.c) < std::min(r * 0.045, std::max(r * 0.003, uncertainty));
    };
    int start = -1;
    for (int i = 0; i < n; ++i) {
        if (!matches(local[i], local[(i + n - 1) % n])) { start = i; break; }
    }
    if (start < 0) return {};
    std::vector<std::pair<int, int>> runs;
    for (int j = start; j < start + n; ) {
        const int i = j++;
        while (j < start + n && matches(local[(j - 1) % n], local[j % n])) ++j;
        if (j - i >= 3) runs.emplace_back(i - 1, j);
    }
    std::stable_sort(runs.begin(), runs.end(), [](auto a, auto b) { return (a.second - a.first) > (b.second - b.first); });
    std::vector<u8> used(static_cast<size_t>(n), 0u);
    std::vector<ProfileSpan> spans;
    for (auto [a, b] : runs) {
        while (a < b && used[((a % n) + n) % n]) ++a;
        while (b > a && used[(((b - 1) % n) + n) % n]) --b;
        if (b - a < 4) continue;
        std::vector<Vec3d> path;
        path.reserve(static_cast<size_t>(b - a + 1));
        for (int k = 0; k <= b - a; ++k) path.push_back(at(a + k));
        const auto model = fitCircle(path, t * 0.002);
        std::vector<ProfileSpan> arc;
        if (!model || !buildArcSpans(path, *model, a, n, t, arc)) continue;
        spans.insert(spans.end(), arc.begin(), arc.end());
        for (int i = a; i < b; ++i) used[((i % n) + n) % n] = 1u;
    }
    return spans;
}

ProfileFit extrusionProfile(const std::vector<Vec3d>& ps, f64 t, f64 cosCorner) {
    const int n = static_cast<int>(ps.size());
    auto at = [&](int i) -> const Vec3d& { return ps[((i % n) + n) % n]; };
    std::vector<ProfileSpan> analytic;
    if (analyticProfile(ps, t, cosCorner, true, analytic)) {
        bool anyCurved = false;
        for (const auto& s : analytic) if (s.hasHandles) { anyCurved = true; break; }
        if (anyCurved) {
            ProfileFit pf{};
            pf.points = ps;
            pf.spans = std::move(analytic);
            pf.freeform = true;
            pf.tolerance = t * 0.2;
            return pf;
        }
    }
    std::vector<Vec3d> dirs(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) dirs[i] = unit3(at(i + 1) - ps[i]);
    const auto arcs = circularRuns(ps, t, cosCorner);
    std::unordered_set<int> isCorner;
    std::set<int> breakSet;
    for (int i = 0; i < n; ++i) {
        if (dot(dirs[(i + n - 1) % n], dirs[i]) < cosCorner) {
            isCorner.insert(i);
            breakSet.insert(i);
        }
    }
    std::unordered_map<int, ProfileSpan> arcAt;
    for (const auto& s : arcs) {
        breakSet.insert(static_cast<int>(s.a));
        breakSet.insert(static_cast<int>(s.b));
        arcAt[static_cast<int>(s.a)] = s;
    }
    std::vector<int> breaks(breakSet.begin(), breakSet.end());
    if (breaks.empty()) breaks.push_back(0);

    bool freeform = !arcs.empty();
    for (size_t i = 0; i < breaks.size() && !freeform; ++i) {
        const int a = breaks[i];
        const int b = (i + 1u < breaks.size()) ? breaks[i + 1u] : (breaks[0] + n);
        if (b - a < 4) continue;
        const int lenRun = std::min(b - a + 1, n);
        std::vector<Vec3d> run(static_cast<size_t>(lenRun));
        for (int j = 0; j < lenRun; ++j) run[j] = at(a + j);
        const Vec3d d = run.back() - run.front();
        const f64 l = length(d);
        bool notLine = (l == 0.0);
        if (!notLine) {
            for (const auto& p : run) if (length(cross(p - run[0], d)) > l * t * 0.015) { notLine = true; break; }
        }
        if (notLine && !fitCircle(run, t * 0.015)) freeform = true;
    }

    while (arcs.empty() && breaks.size() < 4u && static_cast<int>(breaks.size()) < n) {
        int longest = 0, mid = 0;
        for (size_t i = 0; i < breaks.size(); ++i) {
            const int a = breaks[i];
            const int b = (i + 1u < breaks.size()) ? breaks[i + 1u] : (breaks[0] + n);
            if (b - a > longest) { longest = b - a; mid = ((a + b) / 2) % n; }
        }
        breaks.push_back(mid);
        std::sort(breaks.begin(), breaks.end());
    }

    std::vector<f64> arcLength(static_cast<size_t>(n * 2 + 1), 0.0);
    for (int i = 0; i < n * 2; ++i) arcLength[i + 1] = arcLength[i] + dist3(at(i), at(i + 1));
    const f64 tolerance = std::min(t * 0.2, arcLength[n] * 0.0004);
    std::vector<ProfileSpan> spans;

    auto tangent = [&](int i, bool first) -> Vec3d {
        const int idx = ((i % n) + n) % n;
        if (isCorner.contains(idx)) return dirs[(first ? idx : (idx + n - 1)) % n];
        return unit3(dirs[(idx + n - 1) % n] + dirs[idx]);
    };

    auto fitRec = [&](auto&& self, int a, int b) -> void {
        auto itA = arcAt.find(a % n);
        if (itA != arcAt.end() && static_cast<int>(itA->second.b) == (b % n)) {
            spans.push_back(itA->second);
            return;
        }
        const Vec3d p = at(a), q = at(b);
        const f64 total = arcLength[b] - arcLength[a];
        auto param = [&](int i) -> f64 { return (arcLength[i] - arcLength[a]) / total; };
        bool linear = true;
        for (int i = a + 1; i < b && linear; ++i) {
            linear = dist3(at(i), lerp3(p, q, param(i))) <= tolerance;
        }
        if (linear) {
            spans.push_back({static_cast<u32>(a % n), static_cast<u32>(b % n), false, {}, {}});
            return;
        }
        const int cnt = std::min(32, b - a - 1);
        std::vector<spline_outline::CubicFitSample3D> samples;
        samples.reserve(static_cast<size_t>(cnt));
        for (int j = 1; j <= cnt; ++j) {
            const int i = a + static_cast<int>(roundTiesUp(static_cast<f64>(j * (b - a)) / static_cast<f64>(cnt + 1)));
            samples.push_back({at(i), param(i), 1.0});
        }
        const auto fitRes = spline_outline::fitCubic3D(p, q, tangent(a, true), tangent(b, false), samples, 0, false, {});
        const Vec3d cpArr[4] = {fitRes.cp[0], fitRes.cp[1], fitRes.cp[2], fitRes.cp[3]};
        Vec3d prev = p;
        Vec3d deriv = spline_sampling::cubicDerivative(cpArr, 0.0);
        f64 s = 0.0;
        bool valid = true;
        for (int i = a + 1; i <= b && valid; ++i) {
            const f64 u = param(i);
            const f64 dt = (u - s) / 3.0;
            const Vec3d next = spline_sampling::cubicPoint(cpArr, u);
            const Vec3d d = spline_sampling::cubicDerivative(cpArr, u);
            const Vec3d l = at(i - 1), r = at(i);
            valid = dist3(next, r) <= tolerance &&
                    dist3(prev + deriv * dt, lerp3(l, r, 1.0 / 3.0)) <= tolerance &&
                    dist3(next - d * dt, lerp3(l, r, 2.0 / 3.0)) <= tolerance;
            prev = next; deriv = d; s = u;
        }
        if (valid) {
            spans.push_back({static_cast<u32>(a % n), static_cast<u32>(b % n), true, fitRes.cp[1] - p, fitRes.cp[2] - q});
            return;
        }
        const int mid = (a + b) / 2;
        self(self, a, mid);
        self(self, mid, b);
    };

    for (size_t i = 0; i < breaks.size(); ++i) {
        fitRec(fitRec, breaks[i], (i + 1u < breaks.size()) ? breaks[i + 1u] : (breaks[0] + n));
    }
    ProfileFit pf{};
    pf.points = ps;
    pf.spans = std::move(spans);
    pf.freeform = freeform;
    pf.tolerance = tolerance;
    return pf;
}

bool separateProfiles(const std::vector<ProfileFit>& profiles, Vec3d origin, Vec3d u, Vec3d v) {
    auto project = [&](Vec3d p) -> Vec2d {
        const Vec3d d = p - origin;
        return {dot(d, u), dot(d, v)};
    };
    auto dot2 = [](Vec2d a, Vec2d b) -> f64 { return a.x * b.x + a.y * b.y; };
    auto dist2 = [](Vec2d a, Vec2d b) -> f64 { return std::hypot(b.x - a.x, b.y - a.y); };
    auto unit2 = [](Vec2d a) -> Vec2d {
        const f64 l = std::hypot(a.x, a.y);
        return l > 0.0 ? Vec2d{a.x / l, a.y / l} : Vec2d{0.0, 0.0};
    };

    struct SpanBox {
        size_t profIdx = 0;
        u32    aIdx = 0;
        u32    bIdx = 0;
        Vec2d  start{};
        Vec2d  end{};
        std::vector<Vec2d> support;
        Vec2d  dir{};
        Vec2d  lo{};
        Vec2d  hi{};
    };
    std::vector<SpanBox> spans;
    for (size_t pi = 0; pi < profiles.size(); ++pi) {
        const auto& prof = profiles[pi];
        const size_t n = prof.points.size();
        std::vector<Vec2d> ps(n);
        for (size_t i = 0; i < n; ++i) ps[i] = project(prof.points[i]);
        for (const auto& sp : prof.spans) {
            const Vec2d start = ps[sp.a], end = ps[sp.b];
            const Vec2d dir = unit2({end.x - start.x, end.y - start.y});
            std::vector<Vec2d> support = {start};
            Vec2d prev = start;
            for (size_t i = (sp.a + 1u) % n; ; i = (i + 1u) % n) {
                if (dot2({ps[i].x - prev.x, ps[i].y - prev.y}, dir) <= 0.0) return false;
                support.push_back(ps[i]);
                prev = ps[i];
                if (i == sp.b) break;
            }
            if (sp.hasHandles) {
                const Vec2d h1 = project(prof.points[sp.a] + sp.ha);
                const Vec2d h2 = project(prof.points[sp.b] + sp.hb);
                if (dot2({h1.x - start.x, h1.y - start.y}, dir) < 0.0 ||
                    dot2({h2.x - h1.x, h2.y - h1.y}, dir) < 0.0 ||
                    dot2({end.x - h2.x, end.y - h2.y}, dir) < 0.0) {
                    return false;
                }
                if (dist2(h1, start) > 0.0) support.push_back(h1);
                if (dist2(h2, end) > 0.0) support.push_back(h2);
            }
            Vec2d lo{std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
            Vec2d hi{-std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity()};
            for (const auto& p : support) {
                lo.x = std::min(lo.x, p.x); lo.y = std::min(lo.y, p.y);
                hi.x = std::max(hi.x, p.x); hi.y = std::max(hi.y, p.y);
            }
            spans.push_back({pi, sp.a, sp.b, start, end, std::move(support), dir, lo, hi});
        }
    }
    std::sort(spans.begin(), spans.end(), [](const SpanBox& a, const SpanBox& b) { return a.lo.x < b.lo.x; });
    for (size_t i = 0; i < spans.size(); ++i) {
        for (size_t j = i + 1u; j < spans.size(); ++j) {
            const auto& a = spans[i];
            const auto& b = spans[j];
            if (b.lo.x > a.hi.x) break;
            if (a.lo.y > b.hi.y || a.hi.y < b.lo.y) continue;
            // Exact joint identity check matching JS reference equality on `ps[idx]`.
            bool hasJoint = false;
            bool aIsStart = false, bIsStart = false;
            Vec2d joint{};
            if (a.profIdx == b.profIdx) {
                if (a.aIdx == b.aIdx) { hasJoint = true; aIsStart = true; bIsStart = true; joint = a.start; }
                else if (a.aIdx == b.bIdx) { hasJoint = true; aIsStart = true; bIsStart = false; joint = a.start; }
                else if (a.bIdx == b.aIdx) { hasJoint = true; aIsStart = false; bIsStart = true; joint = a.end; }
                else if (a.bIdx == b.bIdx) { hasJoint = true; aIsStart = false; bIsStart = false; joint = a.end; }
            }
            if (hasJoint) {
                const Vec2d awayA = aIsStart ? a.dir : Vec2d{-a.dir.x, -a.dir.y};
                const Vec2d awayB = bIsStart ? b.dir : Vec2d{-b.dir.x, -b.dir.y};
                const Vec2d axis{awayA.x - awayB.x, awayA.y - awayB.y};
                for (const auto& p : a.support) {
                    if (p.x == joint.x && p.y == joint.y) continue;
                    if (dot2({p.x - joint.x, p.y - joint.y}, axis) <= 0.0) return false;
                }
                for (const auto& p : b.support) {
                    if (p.x == joint.x && p.y == joint.y) continue;
                    if (dot2({p.x - joint.x, p.y - joint.y}, axis) >= 0.0) return false;
                }
            } else {
                const Vec2d axes[3] = {
                    a.dir,
                    b.dir,
                    {(a.start.x + a.end.x) - (b.start.x + b.end.x), (a.start.y + a.end.y) - (b.start.y + b.end.y)}
                };
                auto apart = [&](Vec2d axis) -> bool {
                    f64 lowA = std::numeric_limits<f64>::infinity(), highA = -std::numeric_limits<f64>::infinity();
                    f64 lowB = std::numeric_limits<f64>::infinity(), highB = -std::numeric_limits<f64>::infinity();
                    for (const auto& p : a.support) { const f64 x = dot2(p, axis); lowA = std::min(lowA, x); highA = std::max(highA, x); }
                    for (const auto& p : b.support) { const f64 x = dot2(p, axis); lowB = std::min(lowB, x); highB = std::max(highB, x); }
                    return highA < lowB || highB < lowA;
                };
                bool sep = false;
                for (const auto& d : axes) {
                    if (apart(d) || apart({-d.y, d.x})) { sep = true; break; }
                }
                if (!sep) return false;
            }
        }
    }
    return true;
}

// Helper for building SplineCageData inside recognition routines
struct CageBuilder {
    SplineCageData data{};
    bool           base36Ids = true;

    explicit CageBuilder(u32 angle, bool useBase36 = true) : base36Ids(useBase36) {
        data.version = 2;
        data.nextId = 1;
        data.approxAngle = static_cast<f64>(std::max(1u, angle));
    }

    std::string makeId(char prefix) {
        if (base36Ids) return spline_authoring::nextBase36Id(data.nextId, prefix);
        return std::string(1, prefix) + std::to_string(data.nextId++);
    }

    u32 addVertex(Vec3d p) {
        const u32 idx = static_cast<u32>(data.vertices.size());
        data.vertices.push_back({makeId('v'), p});
        return idx;
    }

    u32 addEdge(u32 a, u32 b, Vec3d ha = {}, Vec3d hb = {}) {
        const std::string qId = makeId('q');
        const std::string sId = makeId('s');
        const u32 sIdx = static_cast<u32>(data.segments.size());
        SplineSegment s{};
        s.id = sId; s.a = a; s.b = b; s.ha = ha; s.hb = hb; s.sequence = qId;
        data.segments.push_back(std::move(s));
        SplineSequence q{};
        q.id = qId; q.closed = false; q.first = a; q.segments = {sIdx};
        data.sequences.push_back(std::move(q));
        return sIdx;
    }
};

std::string cellKeyFromEdgeIds(std::vector<std::vector<std::string>> loops) {
    std::vector<std::string> parts;
    parts.reserve(loops.size());
    for (auto& l : loops) {
        std::sort(l.begin(), l.end());
        std::string s;
        for (size_t i = 0; i < l.size(); ++i) { if (i) s.push_back(','); s += l[i]; }
        parts.push_back(std::move(s));
    }
    std::sort(parts.begin(), parts.end());
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) { if (i) out.push_back('|'); out += parts[i]; }
    return out;
}

// =============================================================================
// 1. translatedSolid (extruded profiles with arbitrary cap holes)
// =============================================================================

bool tryTranslatedSolid(const MeshTopo& T,
                        f64 t,
                        const RecognitionOptions& options,
                        SplineCageData& outData,
                        RecognitionReport& outReport) {
    if (T.bad.duplicates || T.faces.size() < 12u) return false;
    size_t seedIdx = 0;
    for (size_t i = 1; i < T.faces.size(); ++i) {
        if (T.faces[i].area > T.faces[seedIdx].area) seedIdx = i;
    }
    const auto& seed = T.faces[seedIdx];
    const Vec3d origin = T.points[seed.vs[0]];
    const std::array<Vec3d, 4> candAxes = {
        seed.normal,
        unit3(T.points[seed.vs[1]] - T.points[seed.vs[0]]),
        unit3(T.points[seed.vs[2]] - T.points[seed.vs[1]]),
        unit3(T.points[seed.vs[0]] - T.points[seed.vs[2]])
    };
    const f64 precision = t * 0.01;
    const f64 asmTol = options.assemblyTolerance > 0.0 ? options.assemblyTolerance : t;
    const f64 cosCorner = std::cos((options.featureAngle > 0.0 ? options.featureAngle : 28.0) * (kPiD / 180.0));

    for (const auto& rawAxis : candAxes) {
        const Vec3d axis = canonical3(rawAxis);
        std::vector<f64> heights(T.points.size());
        f64 lo = std::numeric_limits<f64>::infinity(), hi = -std::numeric_limits<f64>::infinity();
        for (size_t i = 0; i < T.points.size(); ++i) {
            const f64 h = dot(T.points[i] - origin, axis);
            heights[i] = h;
            lo = std::min(lo, h);
            hi = std::max(hi, h);
        }
        const f64 height = hi - lo;
        if (height < precision * 8.0) continue;

        std::vector<i8> side(T.faces.size(), 0);
        u32 bottoms = 0, tops = 0;
        bool badWall = false;
        for (size_t i = 0; i < T.faces.size(); ++i) {
            const auto& vs = T.faces[i].vs;
            const f64 x = heights[vs[0]], y = heights[vs[1]], z = heights[vs[2]];
            if (std::max({x, y, z}) <= lo + precision) { side[i] = -1; ++bottoms; }
            else if (std::min({x, y, z}) >= hi - precision) { side[i] = 1; ++tops; }
            else if (std::abs(dot(T.faces[i].normal, axis)) > 0.01) { badWall = true; break; }
        }
        if (badWall || !bottoms || !tops) continue;

        std::vector<u32> bottom, top;
        bool badEdge = false;
        for (u32 ei = 0; ei < T.edges.size(); ++ei) {
            const auto& e = T.edges[ei];
            if (e.faces.size() != 2u) { badEdge = true; break; }
            const i8 sa = side[e.faces[0]], sb = side[e.faces[1]];
            if (sa == sb) continue;
            if (sa && sb) { badEdge = true; break; }
            if (sa + sb < 0) bottom.push_back(ei);
            else top.push_back(ei);
        }
        if (badEdge || bottom.empty() || bottom.size() != top.size()) continue;

        const auto loops = traceEdgeChains(T, bottom);
        const auto [u, v] = basis3(axis);
        std::unordered_map<u32, Vec3d> columns;
        struct Contour { std::vector<Vec3d> ps; u32 first = 0; };
        std::vector<Contour> contours;
        bool badLoop = false;
        for (const auto& loop : loops) {
            if (!loop.closed || loop.ids.size() < 4u) { badLoop = true; break; }
            const size_t n = loop.ids.size() - 1u;
            auto cmpPt = [&](u32 a, u32 b) -> bool {
                const Vec3d& p = T.points[a], q = T.points[b];
                if (p.x != q.x) return p.x < q.x;
                if (p.y != q.y) return p.y < q.y;
                return p.z < q.z;
            };
            size_t start = 0;
            for (size_t i = 1; i < n; ++i) if (cmpPt(loop.ids[i], loop.ids[start])) start = i;
            const int dir = cmpPt(loop.ids[(start + 1u) % n], loop.ids[(start + n - 1u) % n]) ? 1 : -1;
            std::vector<Vec3d> ps;
            ps.reserve(n);
            for (size_t i = 0; i < n; ++i) {
                const u32 id = loop.ids[(start + static_cast<size_t>(dir * static_cast<int>(i) + static_cast<int>(n))) % n];
                if (columns.contains(id)) { badLoop = true; break; }
                const Vec3d p = T.points[id] - axis * (heights[id] - lo);
                columns.emplace(id, p);
                ps.push_back(p);
            }
            if (badLoop) break;
            contours.push_back({std::move(ps), loop.ids[start]});
        }
        if (badLoop) continue;

        std::vector<std::optional<ProfileFit>> circFits(contours.size());
        bool allCircular = true;
        for (size_t i = 0; i < contours.size(); ++i) {
            circFits[i] = circularContour(contours[i].ps, axis, t, cosCorner, asmTol);
            if (!circFits[i]) allCircular = false;
        }
        std::vector<ProfileFit> profiles;
        profiles.reserve(contours.size());
        if (allCircular) {
            for (auto& cf : circFits) profiles.push_back(std::move(*cf));
            struct Iv { size_t idx; f64 lo; f64 hi; };
            std::vector<Iv> ivs;
            ivs.reserve(profiles.size());
            for (size_t i = 0; i < profiles.size(); ++i) {
                const f64 x = dot(profiles[i].center - origin, u);
                ivs.push_back({i, x - profiles[i].r - profiles[i].error, x + profiles[i].r + profiles[i].error});
            }
            std::sort(ivs.begin(), ivs.end(), [](const Iv& a, const Iv& b) { return a.lo < b.lo; });
            bool overlap = false;
            for (size_t i = 0; i < ivs.size() && !overlap; ++i) {
                for (size_t j = i + 1u; j < ivs.size() && ivs[j].lo <= ivs[i].hi; ++j) {
                    const auto& a = profiles[ivs[i].idx];
                    const auto& b = profiles[ivs[j].idx];
                    const f64 d = dist3(a.center, b.center);
                    if (std::max(d - a.r - b.r, std::abs(a.r - b.r) - d) <= a.error + b.error) { overlap = true; break; }
                }
            }
            if (overlap) continue;
        } else {
            bool anyFreeform = false;
            for (size_t i = 0; i < contours.size(); ++i) {
                if (circFits[i]) profiles.push_back(std::move(*circFits[i]));
                else profiles.push_back(extrusionProfile(rimCorners(contours[i].ps, t), t, cosCorner));
                if (profiles.back().freeform) anyFreeform = true;
            }
            if (!anyFreeform || !separateProfiles(profiles, origin, u, v)) continue;
        }
        for (size_t i = 0; i < profiles.size(); ++i) profiles[i].first = contours[i].first;

        auto binKey = [](i64 bx, i64 by) -> u64 {
            return (static_cast<u64>(static_cast<u32>(bx)) << 32u) | static_cast<u64>(static_cast<u32>(by));
        };
        auto binCoord = [&](Vec3d p, Vec3d d) -> i64 { return static_cast<i64>(std::floor(dot(p - origin, d) / precision)); };
        std::unordered_map<u64, std::vector<u32>> bins;
        for (const auto& [id, p] : columns) bins[binKey(binCoord(p, u), binCoord(p, v))].push_back(id);
        std::vector<i32> column(T.points.size(), -1);
        for (const auto& [id, _] : columns) column[id] = static_cast<i32>(id);

        auto projectCol = [&](u32 id) -> i32 {
            if (column[id] >= 0) return column[id];
            const Vec3d p = T.points[id] - axis * (heights[id] - lo);
            const i64 bx = binCoord(p, u), by = binCoord(p, v);
            i32 match = -1;
            for (i64 dx = -1; dx <= 1; ++dx)
                for (i64 dy = -1; dy <= 1; ++dy) {
                    auto it = bins.find(binKey(bx + dx, by + dy));
                    if (it == bins.end()) continue;
                    for (u32 c : it->second) {
                        if (dist3(p, columns.at(c)) > precision) continue;
                        if (match >= 0) return -1;
                        match = static_cast<i32>(c);
                    }
                }
            column[id] = match;
            return match;
        };

        struct Band { u32 a, b, baseEi, topEi = kInvalidU32; f64 cover[2] = {0.0, 0.0}; f64 sign = 0.0; };
        std::unordered_map<u64, Band> bands;
        for (u32 ei : bottom) {
            const auto& e = T.edges[ei];
            bands.emplace(edgeKeyU64(e.a, e.b), Band{e.a, e.b, ei, kInvalidU32, {0.0, 0.0}, 0.0});
        }
        std::unordered_map<u32, u32> topVerts;
        bool badTop = false;
        for (u32 ei : top) {
            const auto& e = T.edges[ei];
            const i32 a = projectCol(e.a), b = projectCol(e.b);
            if (a < 0 || b < 0) { badTop = true; break; }
            auto itB = bands.find(edgeKeyU64(static_cast<u32>(a), static_cast<u32>(b)));
            if (itB == bands.end() || itB->second.topEi != kInvalidU32) { badTop = true; break; }
            itB->second.topEi = ei;
            for (const auto& pr : std::array<std::pair<u32, u32>, 2>{{{static_cast<u32>(a), e.a}, {static_cast<u32>(b), e.b}}}) {
                auto itTV = topVerts.find(pr.first);
                if (itTV != topVerts.end() && itTV->second != pr.second) { badTop = true; break; }
                topVerts[pr.first] = pr.second;
            }
            if (badTop) break;
        }
        if (badTop) continue;

        bool badStrip = false;
        for (size_t i = 0; i < T.faces.size(); ++i) {
            if (side[i] != 0) continue;
            const auto& vs = T.faces[i].vs;
            const i32 c[3] = {projectCol(vs[0]), projectCol(vs[1]), projectCol(vs[2])};
            if (c[0] < 0 || c[1] < 0 || c[2] < 0) { badStrip = true; break; }
            const int j = (c[0] == c[1]) ? 0 : ((c[1] == c[2]) ? 1 : ((c[2] == c[0]) ? 2 : -1));
            if (j < 0) { badStrip = true; break; }
            const u32 a = static_cast<u32>(c[j]), b = static_cast<u32>(c[(j + 2) % 3]);
            auto itB = bands.find(edgeKeyU64(a, b));
            if (itB == bands.end()) { badStrip = true; break; }
            auto& band = itB->second;
            const int k = (a == band.a) ? 0 : 1;
            const f64 dz = heights[vs[(j + 1) % 3]] - heights[vs[j]];
            const f64 sgn = signD(k ? -dz : dz);
            if (sgn == 0.0 || (band.sign != 0.0 && sgn != band.sign)) { badStrip = true; break; }
            band.sign = sgn;
            band.cover[k] += std::abs(dz);
        }
        if (badStrip) continue;
        bool badCover = false;
        for (const auto& [_, b] : bands) {
            if (b.topEi == kInvalidU32 || std::abs(b.cover[0] - height) > precision * 3.0 || std::abs(b.cover[1] - height) > precision * 3.0) {
                badCover = true;
                break;
            }
        }
        if (badCover) continue;

        std::vector<u32> owner(T.faces.size(), 0u);
        std::vector<std::vector<std::vector<std::string>>> caps(1); // 1-based
        u32 capCount = 0;
        bool badCap = false;
        for (u32 i = 0; i < T.faces.size(); ++i) {
            if (!side[i] || owner[i]) continue;
            const u32 id = ++capCount;
            caps.emplace_back();
            const f64 sgn = signD(dot(T.faces[i].normal, axis));
            std::vector<u32> q = {i};
            owner[i] = id;
            for (size_t qi = 0; qi < q.size(); ++qi) {
                const auto& f = T.faces[q[qi]];
                if (signD(dot(f.normal, axis)) != sgn) { badCap = true; break; }
                for (u32 k : f.neighbors) {
                    if (side[k] == side[i] && !owner[k]) { owner[k] = id; q.push_back(k); }
                }
            }
            if (badCap) break;
        }
        if (badCap) continue;

        CageBuilder cb(options.angle ? options.angle : 10u, true);
        std::unordered_set<std::string> expected;
        struct CurveCheck { u32 segIdx; f64 tol; };
        std::vector<CurveCheck> curves;
        const Vec3d lift = axis * height;

        auto capOf = [&](u32 ei) -> u32 {
            const auto& e = T.edges[ei];
            return owner[e.faces[0]] ? owner[e.faces[0]] : owner[e.faces[1]];
        };
        std::unordered_map<u32, std::pair<u32, u32>> ends;
        bool badEnds = false;
        for (const auto& [_, b] : bands) {
            const std::pair<u32, u32> pr = {capOf(b.baseEi), capOf(b.topEi)};
            for (u32 id : {b.a, b.b}) {
                auto it = ends.find(id);
                if (it != ends.end() && it->second != pr) { badEnds = true; break; }
                ends[id] = pr;
            }
            if (badEnds) break;
        }
        if (badEnds) continue;

        for (const auto& prof : profiles) {
            std::unordered_map<u32, u32> baseV, lidV, rails;
            for (const auto& sp : prof.spans) {
                const u32 bv = cb.addVertex(prof.points[sp.a]);
                const u32 lv = cb.addVertex(prof.points[sp.a] + lift);
                baseV[sp.a] = bv;
                lidV[sp.a] = lv;
                rails[sp.a] = cb.addEdge(bv, lv);
            }
            std::vector<std::string> lowEdges, highEdges;
            for (const auto& sp : prof.spans) {
                const u32 low = cb.addEdge(baseV[sp.a], baseV[sp.b], sp.ha, sp.hb);
                const u32 high = cb.addEdge(lidV[sp.a], lidV[sp.b], sp.ha, sp.hb);
                if (sp.hasHandles) curves.push_back({low, prof.tolerance * 0.65});
                lowEdges.push_back(cb.data.segments[low].id);
                highEdges.push_back(cb.data.segments[high].id);
                expected.insert(cellKeyFromEdgeIds({{
                    cb.data.segments[low].id,
                    cb.data.segments[high].id,
                    cb.data.segments[rails[sp.a]].id,
                    cb.data.segments[rails[sp.b]].id
                }}));
            }
            const auto [lower, upper] = ends.at(prof.first);
            caps[lower].push_back(std::move(lowEdges));
            caps[upper].push_back(std::move(highEdges));
        }
        bool emptyCap = false;
        for (u32 i = 1; i <= capCount; ++i) {
            if (caps[i].empty()) { emptyCap = true; break; }
            expected.insert(cellKeyFromEdgeIds(caps[i]));
        }
        if (emptyCap) continue;

        auto displayFits = [&](const CurveCheck& cc) -> bool {
            const auto& s = cb.data.segments[cc.segIdx];
            const Vec3d p0 = cb.data.vertices[s.a].pos;
            const Vec3d p3 = cb.data.vertices[s.b].pos;
            const std::array<Vec3d, 4> cp = {p0, p0 + s.ha, p3 + s.hb, p3};
            std::vector<spline_sampling::SampledCubicPoint> samples;
            spline_sampling::sampleCubicSegment(p0, p3, s.ha, s.hb, cb.data.approxAngle, samples);
            for (size_t i = 1; i < samples.size(); ++i) {
                const auto& a = samples[i - 1u];
                const auto& b = samples[i];
                const Vec3d d = b.position - a.position;
                const f64 dd = dot(d, d);
                const auto part = spline_bevel::cubicSubsegment(cp, a.t, b.t);
                for (int k = 1; k <= 2; ++k) {
                    const f64 x = std::clamp(dot(part[k] - a.position, d) / (dd != 0.0 ? dd : 1.0), 0.0, 1.0);
                    if (dist3(part[k], a.position + d * x) > cc.tol) return false;
                }
            }
            return true;
        };
        bool fitOk = true;
        for (;;) {
            bool allFit = true;
            for (const auto& cc : curves) if (!displayFits(cc)) { allFit = false; break; }
            if (allFit) break;
            if (options.angle || cb.data.approxAngle <= 1.0) { fitOk = false; break; }
            cb.data.approxAngle = std::max(1.0, std::floor(cb.data.approxAngle * 0.5));
        }
        if (!fitOk) continue;

        cage_resolver::ResolveResult resolved{};
        if (!cage_resolver::resolveCage(cb.data, cage_resolver::ResolveOptions{}, resolved, nullptr)) continue;
        if (resolved.status != cage_resolver::ResolveStatus::ClosedCandidate ||
            !resolved.diagnostics.vertexManifold ||
            resolved.fills.size() != expected.size()) {
            continue;
        }
        bool matched = true;
        for (const auto& f : resolved.fills) {
            std::vector<std::vector<std::string>> fillLoops;
            for (const auto& l : f.loops) {
                std::vector<std::string> eids;
                for (const auto& r : l) eids.push_back(cb.data.segments[r.edge].id);
                fillLoops.push_back(std::move(eids));
            }
            if (!expected.erase(cellKeyFromEdgeIds(std::move(fillLoops)))) { matched = false; break; }
        }
        if (!matched) continue;

        f64 maxProfTol = 0.0;
        for (const auto& p : profiles) maxProfTol = std::max(maxProfTol, p.tolerance);
        outData = std::move(cb.data);
        outReport = RecognitionReport{};
        outReport.planes = capCount;
        outReport.hasExtrudedContours = true;
        outReport.extrudedContours = static_cast<u32>(profiles.size());
        outReport.profileTolerance = maxProfTol;
        outReport.cylinders = allCircular ? static_cast<u32>(profiles.size()) : 0u;
        return true;
    }
    return false;
}

// =============================================================================
// 2. layeredSolid (planar shoulders + revolved / translated / faceted wall bands)
// =============================================================================

bool tryLayeredSolid(const MeshTopo& T,
                     f64 t,
                     const RecognitionOptions& options,
                     SplineCageData& outData,
                     RecognitionReport& outReport) {
    const f64 precision = t * 0.002;
    const f64 cosCorner = std::cos((options.featureAngle > 0.0 ? options.featureAngle : 28.0) * (kPiD / 180.0));
    const f64 asmTol = options.assemblyTolerance > 0.0 ? options.assemblyTolerance : t;

    struct RankedAxis { Vec3d sum{}; f64 area = 0.0; };
    std::unordered_map<std::string, RankedAxis> ranked;
    for (const auto& f : T.faces) {
        const Vec3d n = canonical3(f.normal);
        const std::string key = std::to_string(static_cast<i64>(roundTiesUp(n.x * 1000.0))) + "," +
                                std::to_string(static_cast<i64>(roundTiesUp(n.y * 1000.0))) + "," +
                                std::to_string(static_cast<i64>(roundTiesUp(n.z * 1000.0)));
        auto& e = ranked[key];
        e.sum = e.sum + n * f.area;
        e.area += f.area;
    }
    std::vector<RankedAxis> rankedList;
    rankedList.reserve(ranked.size());
    for (const auto& [_, r] : ranked) rankedList.push_back(r);
    std::sort(rankedList.begin(), rankedList.end(), [](const RankedAxis& a, const RankedAxis& b) { return a.area > b.area; });
    std::vector<Vec3d> axes;
    for (const auto& r : rankedList) {
        const Vec3d ax = cleanAxis3(r.sum, 1.0, 1e-6);
        bool distinct = true;
        for (const auto& n : axes) if (std::abs(dot(n, ax)) >= 0.9999) { distinct = false; break; }
        if (distinct) axes.push_back(ax);
        if (axes.size() == 3u) break;
    }

    for (const auto& axis : axes) {
        const Vec3d origin = T.points[T.faces[0].vs[0]];
        const auto [u, v] = basis3(axis);
        std::vector<f64> height(T.points.size());
        for (size_t i = 0; i < T.points.size(); ++i) height[i] = dot(T.points[i] - origin, axis);

        std::vector<u8> isCap(T.faces.size(), 0u);
        f64 capMin = std::numeric_limits<f64>::infinity(), capMax = -std::numeric_limits<f64>::infinity();
        for (size_t i = 0; i < T.faces.size(); ++i) {
            const auto& f = T.faces[i];
            const f64 h0 = height[f.vs[0]], h1 = height[f.vs[1]], h2 = height[f.vs[2]];
            if (std::abs(dot(f.normal, axis)) > 1.0 - 1e-7 &&
                std::max({h0, h1, h2}) - std::min({h0, h1, h2}) < precision) {
                isCap[i] = 1u;
                capMin = std::min(capMin, h0);
                capMax = std::max(capMax, h0);
            }
        }
        if (capMax - capMin < precision) continue;

        struct Region {
            std::vector<u32> ids;
            bool             cap = false;
            f64              h = 0.0;
            std::vector<u32> boundary;
            std::vector<std::vector<std::string>> loops;
        };
        std::vector<Region> regions;
        std::vector<i32> owner(T.faces.size(), -1);
        for (u32 i = 0; i < T.faces.size(); ++i) {
            if (owner[i] >= 0) continue;
            const i32 rid = static_cast<i32>(regions.size());
            Region reg{};
            reg.cap = isCap[i] != 0u;
            reg.ids.push_back(i);
            owner[i] = rid;
            for (size_t j = 0; j < reg.ids.size(); ++j) {
                for (u32 k : T.faces[reg.ids[j]].neighbors) {
                    if (owner[k] < 0 && isCap[k] == isCap[i]) { owner[k] = rid; reg.ids.push_back(k); }
                }
            }
            regions.push_back(std::move(reg));
        }

        std::vector<u32> capIdxs, wallIdxs;
        for (u32 i = 0; i < regions.size(); ++i) {
            if (regions[i].cap) capIdxs.push_back(i);
            else wallIdxs.push_back(i);
        }
        if (capIdxs.size() < 2u || wallIdxs.empty()) continue;

        std::vector<std::vector<u32>> faceEdges(T.faces.size());
        bool openEdge = false;
        for (u32 ei = 0; ei < T.edges.size(); ++ei) {
            const auto& e = T.edges[ei];
            if (e.faces.size() < 2u) { openEdge = true; break; }
            const u32 a = e.faces[0], b = e.faces[1];
            faceEdges[a].push_back(ei);
            faceEdges[b].push_back(ei);
            if (owner[a] != owner[b]) {
                regions[owner[a]].boundary.push_back(ei);
                regions[owner[b]].boundary.push_back(ei);
            }
        }
        if (openEdge) continue;

        bool badCapH = false;
        for (u32 ri : capIdxs) {
            auto& r = regions[ri];
            const f64 h = height[T.faces[r.ids[0]].vs[0]];
            for (u32 fi : r.ids) {
                for (u32 vi : T.faces[fi].vs) if (std::abs(height[vi] - h) > precision) { badCapH = true; break; }
                if (badCapH) break;
            }
            if (badCapH) break;
            r.h = h;
        }
        if (badCapH) continue;

        CageBuilder cb(options.angle ? options.angle : 5u, true);
        std::unordered_set<std::string> expected;

        struct RingOut { std::vector<u32> controls; std::vector<std::string> edges; };
        auto buildRing = [&](const std::vector<Vec3d>& ps, const std::vector<ProfileSpan>& spans) -> RingOut {
            RingOut ro{};
            ro.controls.reserve(spans.size());
            ro.edges.reserve(spans.size());
            for (const auto& s : spans) ro.controls.push_back(cb.addVertex(ps[s.a]));
            for (size_t i = 0; i < spans.size(); ++i) {
                const u32 ei = cb.addEdge(ro.controls[i], ro.controls[(i + 1u) % spans.size()], spans[i].ha, spans[i].hb);
                ro.edges.push_back(cb.data.segments[ei].id);
            }
            return ro;
        };
        auto bridgeRings = [&](const RingOut& a, const RingOut& b,
                               const std::function<std::pair<Vec3d, Vec3d>(size_t)>& handles) {
            std::vector<std::string> rails(a.controls.size());
            for (size_t i = 0; i < a.controls.size(); ++i) {
                const auto [ha, hb] = handles(i);
                const u32 ei = cb.addEdge(a.controls[i], b.controls[i], ha, hb);
                rails[i] = cb.data.segments[ei].id;
            }
            for (size_t i = 0; i < rails.size(); ++i) {
                expected.insert(cellKeyFromEdgeIds({{a.edges[i], b.edges[i], rails[i], rails[(i + 1u) % rails.size()]}}));
            }
        };

        u32 revolved = 0, translated = 0, faceted = 0;
        bool wallFailed = false;

        for (u32 wallIdx : wallIdxs) {
            const auto& wall = regions[wallIdx];
            std::unordered_map<u32, u32> incident;
            bool badInc = false;
            for (u32 ei : wall.boundary) {
                const auto& e = T.edges[ei];
                u32 otherCap = kInvalidU32;
                for (u32 fi : e.faces) {
                    if (regions[owner[fi]].cap) { otherCap = static_cast<u32>(owner[fi]); break; }
                }
                if (otherCap == kInvalidU32) { badInc = true; break; }
                for (u32 k : {e.a, e.b}) {
                    auto it = incident.find(k);
                    if (it != incident.end() && it->second != otherCap) { badInc = true; break; }
                    incident[k] = otherCap;
                }
                if (badInc) break;
            }
            if (badInc) { wallFailed = true; break; }
            const auto contours = traceEdgeChains(T, wall.boundary);
            bool badCont = false;
            for (const auto& l : contours) if (!l.closed || l.ids.size() < 4u) { badCont = true; break; }
            if (badCont) { wallFailed = true; break; }

            auto planarWall = [&]() -> bool {
                std::vector<std::vector<u32>> patches;
                std::unordered_map<u32, i32> local;
                std::unordered_set<u32> visitedEdges;
                std::unordered_map<u64, std::vector<u32>> borders;
                std::vector<u64> borderOrder;
                std::unordered_map<u32, u32> degree;
                std::unordered_map<u64, u32> keys;
                std::unordered_map<u32, std::string> emitted;
                auto pairKey = [](i32 a, i32 b) -> u64 {
                    const u32 lo = static_cast<u32>(std::min(a, b)) + 0x40000000u;
                    const u32 hi = static_cast<u32>(std::max(a, b)) + 0x40000000u;
                    return (static_cast<u64>(lo) << 32u) | static_cast<u64>(hi);
                };
                for (u32 i : wall.ids) {
                    if (local.contains(i)) continue;
                    const auto& f = T.faces[i];
                    const Vec3d base = T.points[f.vs[0]];
                    const i32 pid = static_cast<i32>(patches.size());
                    local[i] = pid;
                    patches.emplace_back();
                    std::vector<u32> q = {i};
                    for (size_t j = 0; j < q.size(); ++j) {
                        for (u32 k : T.faces[q[j]].neighbors) {
                            if (static_cast<u32>(owner[k]) == wallIdx && !local.contains(k) &&
                                dot(f.normal, T.faces[k].normal) > 1.0 - 1e-7) {
                                bool coplanar = true;
                                for (u32 vi : T.faces[k].vs) {
                                    if (std::abs(dot(T.points[vi] - base, f.normal)) >= precision) { coplanar = false; break; }
                                }
                                if (coplanar) { local[k] = pid; q.push_back(k); }
                            }
                        }
                    }
                }
                if (static_cast<f64>(patches.size()) > std::max(16.0, static_cast<f64>(wall.ids.size()) * 0.55)) return false;
                for (u32 i : wall.ids) {
                    for (u32 ei : faceEdges[i]) {
                        if (!visitedEdges.insert(ei).second) continue;
                        const auto& e = T.edges[ei];
                        const i32 a = local.contains(e.faces[0]) ? local[e.faces[0]] : (-owner[e.faces[0]] - 1);
                        const i32 b = local.contains(e.faces[1]) ? local[e.faces[1]] : (-owner[e.faces[1]] - 1);
                        if (a == b) continue;
                        const u64 pk = pairKey(a, b);
                        if (!borders.contains(pk)) borderOrder.push_back(pk);
                        borders[pk].push_back(ei);
                        if (a >= 0) patches[a].push_back(ei);
                        if (b >= 0) patches[b].push_back(ei);
                        ++degree[e.a]; ++degree[e.b];
                        keys[edgeKeyU64(e.a, e.b)] = ei;
                    }
                }
                std::unordered_map<u32, u32> vMap;
                auto posOf = [&](u32 i) -> Vec3d {
                    auto it = incident.find(i);
                    return (it != incident.end()) ? (T.points[i] + axis * (regions[it->second].h - height[i])) : T.points[i];
                };
                auto vertOf = [&](u32 i) -> u32 {
                    auto it = vMap.find(i);
                    if (it != vMap.end()) return it->second;
                    const u32 nv = cb.addVertex(posOf(i));
                    vMap.emplace(i, nv);
                    return nv;
                };
                for (u64 pk : borderOrder) {
                    for (const auto& ch : traceEdgeChains(T, borders[pk])) {
                        const auto& ids = ch.ids;
                        size_t start = 0;
                        for (size_t j = 1; j < ids.size(); ++j) {
                            if (j + 1u < ids.size() && degree[ids[j]] == 2u) {
                                const Vec3d a = posOf(ids[start]), b = posOf(ids[j + 1u]), d = b - a;
                                const f64 l = length(d);
                                if (l > 0.0 && dot(posOf(ids[j]) - a, d) > 0.0 && dot(b - posOf(ids[j]), d) > 0.0 &&
                                    length(cross(posOf(ids[j]) - a, d)) < l * precision) {
                                    continue;
                                }
                            }
                            if (ids[start] == ids[j]) return false;
                            const u32 sIdx = cb.addEdge(vertOf(ids[start]), vertOf(ids[j]));
                            const std::string& sid = cb.data.segments[sIdx].id;
                            for (size_t k = start; k < j; ++k) emitted[keys.at(edgeKeyU64(ids[k], ids[k + 1u]))] = sid;
                            start = j;
                        }
                    }
                }
                auto loopEdges = [&](const EdgeChain& ch) -> std::vector<std::string> {
                    std::vector<std::string> out;
                    std::unordered_set<std::string> seen;
                    for (size_t j = 0; j + 1u < ch.ids.size(); ++j) {
                        const auto& sid = emitted.at(keys.at(edgeKeyU64(ch.ids[j], ch.ids[j + 1u])));
                        if (seen.insert(sid).second) out.push_back(sid);
                    }
                    return out;
                };
                for (const auto& border : patches) {
                    const auto loops = traceEdgeChains(T, border);
                    std::vector<std::vector<std::string>> lp;
                    for (const auto& l : loops) {
                        if (!l.closed) return false;
                        lp.push_back(loopEdges(l));
                    }
                    expected.insert(cellKeyFromEdgeIds(std::move(lp)));
                }
                for (const auto& c : contours) {
                    regions[incident.at(c.ids[0])].loops.push_back(loopEdges(c));
                }
                faceted += static_cast<u32>(patches.size());
                return true;
            };

            if (contours.size() != 2u) {
                if (!planarWall()) { wallFailed = true; break; }
                continue;
            }

            struct EndInfo { u32 capIdx; std::vector<Vec3d> ps; };
            std::array<EndInfo, 2> ends{};
            for (int ei = 0; ei < 2; ++ei) {
                const auto& l = contours[ei];
                const u32 capIdx = incident.at(l.ids[0]);
                ends[ei].capIdx = capIdx;
                ends[ei].ps.reserve(l.ids.size() - 1u);
                for (size_t k = 0; k + 1u < l.ids.size(); ++k) {
                    const u32 id = l.ids[k];
                    ends[ei].ps.push_back(T.points[id] + axis * (regions[capIdx].h - height[id]));
                }
            }
            if (regions[ends[0].capIdx].h > regions[ends[1].capIdx].h) std::swap(ends[0], ends[1]);
            const auto& low = ends[0];
            const auto& high = ends[1];
            const f64 h0 = regions[low.capIdx].h, h1 = regions[high.capIdx].h, depth = h1 - h0;
            if (depth <= precision) { wallFailed = true; break; }

            std::vector<u32> ids;
            {
                std::unordered_set<u32> idSet;
                for (u32 fi : wall.ids) for (u32 vi : T.faces[fi].vs) if (idSet.insert(vi).second) ids.push_back(vi);
            }
            auto flatten = [&](Vec3d p, f64 h) -> Vec3d { return p - axis * (h - h0); };

            auto translatedWall = [&]() -> bool {
                for (u32 i : wall.ids) if (std::abs(dot(T.faces[i].normal, axis)) > 0.002) return false;
                const auto& ps = low.ps;
                struct Seg2 { Vec3d p; Vec3d d; f64 dd; };
                std::vector<Seg2> segs(ps.size());
                f64 perimeter = 0.0;
                for (size_t i = 0; i < ps.size(); ++i) {
                    const Vec3d d = ps[(i + 1u) % ps.size()] - ps[i];
                    const f64 dd = dot(d, d);
                    segs[i] = {ps[i], d, dd};
                    perimeter += std::sqrt(dd);
                }
                const f64 tol = std::min(t * 0.15, perimeter * 0.0004);
                const f64 width = std::max(tol * 4.0, perimeter / std::sqrt(static_cast<f64>(ps.size())) / 4.0);
                auto xy = [&](Vec3d p) -> Vec2d { const Vec3d d = p - origin; return {dot(d, u), dot(d, v)}; };
                auto bkey = [](i64 x, i64 y) -> u64 { return (static_cast<u64>(static_cast<u32>(x)) << 32u) | static_cast<u64>(static_cast<u32>(y)); };
                std::unordered_map<u64, std::vector<size_t>> bins;
                for (size_t si = 0; si < segs.size(); ++si) {
                    const Vec2d a = xy(segs[si].p), b = xy(segs[si].p + segs[si].d);
                    const i64 x0 = static_cast<i64>(std::floor((std::min(a.x, b.x) - tol) / width));
                    const i64 x1 = static_cast<i64>(std::floor((std::max(a.x, b.x) + tol) / width));
                    const i64 y0 = static_cast<i64>(std::floor((std::min(a.y, b.y) - tol) / width));
                    const i64 y1 = static_cast<i64>(std::floor((std::max(a.y, b.y) + tol) / width));
                    for (i64 x = x0; x <= x1; ++x)
                        for (i64 y = y0; y <= y1; ++y) bins[bkey(x, y)].push_back(si);
                }
                auto near = [&](Vec3d p) -> bool {
                    const Vec2d q = xy(p);
                    auto it = bins.find(bkey(static_cast<i64>(std::floor(q.x / width)), static_cast<i64>(std::floor(q.y / width))));
                    if (it == bins.end()) return false;
                    for (size_t si : it->second) {
                        const auto& e = segs[si];
                        const f64 s = (e.dd > 0.0) ? std::clamp(dot(p - e.p, e.d) / e.dd, 0.0, 1.0) : 0.0;
                        if (dist3(p, e.p + e.d * s) <= tol) return true;
                    }
                    return false;
                };
                for (u32 i : ids) {
                    if (height[i] < h0 - precision || height[i] > h1 + precision || !near(flatten(T.points[i], height[i]))) return false;
                }
                f64 area = 0.0;
                for (u32 i : wall.ids) {
                    const auto& f = T.faces[i];
                    area += f.area;
                    const Vec3d q0 = flatten(T.points[f.vs[0]], height[f.vs[0]]);
                    const Vec3d q1 = flatten(T.points[f.vs[1]], height[f.vs[1]]);
                    const Vec3d q2 = flatten(T.points[f.vs[2]], height[f.vs[2]]);
                    if (!near((q0 + q1 + q2) * (1.0 / 3.0)) ||
                        !near(lerp3(q0, q1, 0.5)) || !near(lerp3(q1, q2, 0.5)) || !near(lerp3(q2, q0, 0.5))) {
                        return false;
                    }
                }
                if (std::abs(area - perimeter * depth) > std::max(tol * depth, area * 0.003)) return false;
                auto cf = circularContour(ps, axis, t, cosCorner, asmTol);
                ProfileFit prof = cf ? std::move(*cf) : extrusionProfile(rimCorners(ps, t), t, cosCorner);
                if (!separateProfiles({prof}, origin, u, v)) return false;
                std::vector<Vec3d> hiPts(prof.points.size());
                for (size_t k = 0; k < prof.points.size(); ++k) hiPts[k] = prof.points[k] + axis * depth;
                const RingOut a = buildRing(prof.points, prof.spans);
                const RingOut b = buildRing(hiPts, prof.spans);
                bridgeRings(a, b, [](size_t) { return std::pair<Vec3d, Vec3d>{{}, {}}; });
                regions[low.capIdx].loops.push_back(a.edges);
                regions[high.capIdx].loops.push_back(b.edges);
                ++translated;
                return true;
            };

            auto revolvedWall = [&]() -> bool {
                const auto lowFit = circularContour(low.ps, axis, t, cosCorner, asmTol);
                const auto highFit = circularContour(high.ps, axis, t, cosCorner, asmTol);
                if (!lowFit && !highFit) return false;
                const auto& c = lowFit ? *lowFit : *highFit;
                const Vec3d center = flatten(c.center, dot(c.center - origin, axis));
                if (lowFit && highFit && dist3(flatten(highFit->center, h1), center) > t * 0.035) return false;
                struct Polar { f64 r; f64 a; };
                auto polar = [&](Vec3d p) -> Polar {
                    const Vec3d d = p - center;
                    const f64 x = dot(d, u), y = dot(d, v);
                    return {std::hypot(x, y), std::atan2(y, x)};
                };
                struct Sample { u32 id; f64 h; f64 r; f64 a; };
                std::vector<Sample> samples;
                samples.reserve(ids.size());
                for (u32 id : ids) {
                    const auto pl = polar(T.points[id]);
                    samples.push_back({id, height[id], pl.r, pl.a});
                }
                std::sort(samples.begin(), samples.end(), [](const Sample& a, const Sample& b) { return a.h < b.h; });

                auto buildRevolvedRings = [&](const std::vector<Vec3d>& profile, const std::vector<ProfileSpan>& spans) -> bool {
                    const std::array<Vec3d, 4> radial = {u, v, u * -1.0, v * -1.0};
                    const f64 handle = (4.0 / 3.0) * std::tan(kPiD / 8.0);
                    bool allStraight = true;
                    for (const auto& s : spans) if (s.hasHandles) { allStraight = false; break; }
                    const f64 sampleAngle = (!options.angle && lowFit && highFit && allStraight)
                                                ? std::min(8.0, std::floor(std::min(lowFit->sampleAngle, highFit->sampleAngle)))
                                                : 0.0;
                    std::unordered_map<u32, RingOut> rings;
                    auto getLevel = [&](u32 j) -> const RingOut& {
                        auto it = rings.find(j);
                        if (it != rings.end()) return it->second;
                        const f64 r = profile[j].x, h = profile[j].y;
                        const Vec3d o = center + axis * (h - h0);
                        std::vector<Vec3d> ps(4);
                        std::vector<ProfileSpan> arcs(4);
                        for (u32 i = 0; i < 4u; ++i) {
                            ps[i] = o + radial[i] * r;
                            const u32 ni = (i + 1u) % 4u;
                            arcs[i] = {i, ni, true, radial[ni] * (handle * r), radial[i] * (handle * r)};
                        }
                        RingOut row = buildRing(ps, arcs);
                        if (sampleAngle > cb.data.approxAngle) {
                            for (const auto& eid : row.edges) {
                                for (auto& seg : cb.data.segments) {
                                    if (seg.id == eid) { seg.approxAngle = sampleAngle; break; }
                                }
                            }
                        }
                        return rings.emplace(j, std::move(row)).first->second;
                    };
                    for (const auto& s : spans) {
                        const auto& a = getLevel(s.a);
                        const auto& b = getLevel(s.b);
                        bridgeRings(a, b, [&](size_t i) -> std::pair<Vec3d, Vec3d> {
                            if (!s.hasHandles) return {{}, {}};
                            return {radial[i] * s.ha.x + axis * s.ha.y, radial[i] * s.hb.x + axis * s.hb.y};
                        });
                    }
                    regions[low.capIdx].loops.push_back(getLevel(0u).edges);
                    regions[high.capIdx].loops.push_back(getLevel(static_cast<u32>(profile.size() - 1u)).edges);
                    ++revolved;
                    return true;
                };

                auto regularRings = [&]() -> bool {
                    struct Level { f64 first = 0.0; f64 h = 0.0; f64 r = 0.0; std::vector<Sample> samples; };
                    std::vector<Level> levels;
                    std::unordered_map<u32, size_t> where;
                    for (const auto& p : samples) {
                        if (levels.empty() || p.h - levels.back().first > precision) {
                            levels.push_back({p.h, 0.0, 0.0, {}});
                        }
                        auto& l = levels.back();
                        l.h += p.h; l.r += p.r; l.samples.push_back(p);
                        where[p.id] = levels.size() - 1u;
                    }
                    if (levels.size() < 2u) return false;
                    const f64 maxAng = std::acos(cosCorner) + 1e-6;
                    for (auto& l : levels) {
                        l.h /= static_cast<f64>(l.samples.size());
                        l.r /= static_cast<f64>(l.samples.size());
                        if (l.samples.size() < 8u || l.r <= precision) return false;
                        std::vector<f64> angs; angs.reserve(l.samples.size());
                        for (const auto& s : l.samples) angs.push_back(s.a);
                        const f64 gap = angularRange(angs).gap;
                        if (gap > maxAng || l.r * (1.0 - std::cos(gap * 0.5)) > std::max(t, std::min(asmTol, l.r * 0.012))) return false;
                        bool noisy = false;
                        for (const auto& s : l.samples) if (std::abs(s.r - l.r) > t * 0.04) { noisy = true; break; }
                        if (noisy) {
                            auto ord = l.samples;
                            std::sort(ord.begin(), ord.end(), [](const Sample& x, const Sample& y) { return x.a < y.a; });
                            std::vector<Vec3d> oPts; oPts.reserve(ord.size());
                            for (const auto& s : ord) oPts.push_back(T.points[s.id] + axis * (l.h - s.h));
                            const auto fit = circularContour(oPts, axis, t, cosCorner, asmTol);
                            if (!fit || dist3(flatten(fit->center, l.h), center) > t * 0.035) return false;
                            l.r = fit->r;
                        }
                    }
                    levels.front().h = h0;
                    levels.back().h = h1;
                    std::vector<std::array<f64, 2>> strips(levels.size() - 1u, {0.0, 0.0});
                    f64 winding = 0.0;
                    for (u32 i : wall.ids) {
                        const auto& f = T.faces[i];
                        const size_t lv[3] = {where.at(f.vs[0]), where.at(f.vs[1]), where.at(f.vs[2])};
                        const size_t mn = std::min({lv[0], lv[1], lv[2]});
                        const size_t mx = std::max({lv[0], lv[1], lv[2]});
                        if (mx != mn + 1u) return false;
                        const int j = (lv[0] == lv[1]) ? 0 : ((lv[1] == lv[2]) ? 1 : 2);
                        const f64 pa = polar(T.points[f.vs[j]]).a;
                        const f64 qa = polar(T.points[f.vs[(j + 1) % 3]]).a;
                        const f64 da = wrapPi(qa - pa);
                        const f64 dir = signD(da) * (lv[j] == mn ? 1.0 : -1.0);
                        if (dir == 0.0 || (winding != 0.0 && dir != winding)) return false;
                        winding = dir;
                        if (std::abs(da) > maxAng) return false;
                        strips[mn][lv[j] - mn] += da;
                        const f64 third = polar(T.points[f.vs[(j + 2) % 3]]).a;
                        if (std::abs(wrapPi(third - pa)) > maxAng || std::abs(wrapPi(third - qa)) > maxAng) return false;
                    }
                    for (const auto& st : strips) {
                        if (std::abs(std::abs(st[0]) - kTau) > 1e-5 || std::abs(st[0] + st[1]) > 1e-5) return false;
                    }
                    std::vector<Vec3d> profile;
                    profile.reserve(levels.size());
                    for (const auto& l : levels) profile.push_back({l.r, l.h, 0.0});
                    std::vector<ProfileSpan> spans;
                    if (!analyticProfile(profile, t, cosCorner, false, spans)) return false;
                    return buildRevolvedRings(profile, spans);
                };

                auto linearMeridian = [&]() -> bool {
                    const f64 tol = t * 0.035;
                    for (const auto& end : ends) {
                        std::vector<Polar> ring(end.ps.size());
                        for (size_t i = 0; i < end.ps.size(); ++i) ring[i] = polar(end.ps[i]);
                        const f64 radius = ring[0].r;
                        f64 turn = 0.0;
                        for (size_t i = 0; i < ring.size(); ++i) {
                            const f64 da = wrapPi(ring[(i + 1u) % ring.size()].a - ring[i].a);
                            if (da * turn < 0.0 || std::abs(ring[i].r - radius) > tol) return false;
                            turn += da;
                        }
                        if (std::abs(std::abs(turn) - kTau) > 1e-5) return false;
                    }
                    std::vector<Vec3d> profile = {{lowFit ? lowFit->r : polar(low.ps[0]).r, h0, 0.0}};
                    const Vec3d lastPt{highFit ? highFit->r : polar(high.ps[0]).r, h1, 0.0};
                    struct Section { size_t lo, hi; Vec3d a, b; };
                    std::vector<Section> pending{{0, samples.size(), profile.front(), lastPt}};
                    while (!pending.empty()) {
                        const auto [loI, hiI, a, b] = pending.back();
                        pending.pop_back();
                        if (b.y - a.y < precision) return false;
                        const f64 slope = (b.x - a.x) / (b.y - a.y);
                        f64 worst = tol;
                        i64 atIdx = -1;
                        for (size_t j = loI; j < hiI; ++j) {
                            const auto& p = samples[j];
                            const f64 err = std::abs(p.r - a.x - slope * (p.h - a.y));
                            if (err > worst) { worst = err; atIdx = static_cast<i64>(j); }
                        }
                        if (atIdx < 0) { profile.push_back(b); continue; }
                        const auto& p = samples[static_cast<size_t>(atIdx)];
                        const Vec3d mid{p.r, p.h, 0.0};
                        pending.push_back({static_cast<size_t>(atIdx) + 1, hiI, mid, b});
                        pending.push_back({loI, static_cast<size_t>(atIdx), a, mid});
                    }
                    std::unordered_map<u32, Sample> byId;
                    for (const auto& s : samples) byId[s.id] = s;
                    f64 positive = 0.0, negative = 0.0;
                    const f64 maxAng = std::acos(cosCorner);
                    for (u32 i : wall.ids) {
                        const auto& vs = T.faces[i].vs;
                        const Sample ps[3] = {byId.at(vs[0]), byId.at(vs[1]), byId.at(vs[2])};
                        const f64 db = wrapPi(ps[1].a - ps[0].a), dc = wrapPi(ps[2].a - ps[0].a);
                        const f64 sg = (db * (ps[2].h - ps[0].h) - dc * (ps[1].h - ps[0].h)) * 0.5;
                        if (sg > 0.0) positive += sg; else negative -= sg;
                        for (int j = 0; j < 3; ++j) {
                            const auto& p = ps[j];
                            const auto& q = ps[(j + 1) % 3];
                            const f64 da = std::abs(wrapPi(q.a - p.a));
                            if (da > maxAng || std::max(p.r, q.r) * (1.0 - std::cos(da * 0.5)) > t * 0.5) return false;
                            for (size_t k = 1; k + 1u < profile.size(); ++k) {
                                const f64 rk = profile[k].x, hk = profile[k].y;
                                if ((p.h - hk) * (q.h - hk) < 0.0 &&
                                    std::abs(p.r + (q.r - p.r) * (hk - p.h) / (q.h - p.h) - rk) > tol) {
                                    return false;
                                }
                            }
                        }
                    }
                    const f64 domain = kTau * depth;
                    if (std::abs(std::abs(positive - negative) - domain) > domain * 1e-6 ||
                        std::min(positive, negative) > domain * 1e-6) {
                        return false;
                    }
                    std::vector<ProfileSpan> spans;
                    for (u32 i = 0; i + 1u < profile.size(); ++i) spans.push_back({i, i + 1u, false, {}, {}});
                    return buildRevolvedRings(profile, spans);
                };

                auto sectionMeridian = [&]() -> bool {
                    std::unordered_map<u32, Sample> byId;
                    for (const auto& s : samples) byId[s.id] = s;
                    auto median = [](std::vector<f64> a) -> f64 {
                        std::sort(a.begin(), a.end());
                        return a[a.size() >> 1u];
                    };
                    const f64 band = std::min(depth * 0.01, t * 0.4);
                    const f64 budget = std::min(c.r * 0.018, std::max(t * 0.65, std::min(asmTol * 0.27, t * 1.6)));
                    const f64 fitTol = std::min(t * 0.55, budget / 3.0);
                    auto endRadius = [&](const EndInfo& end, const std::optional<ProfileFit>& fit) -> f64 {
                        if (fit) return fit->r;
                        std::vector<Polar> ps(end.ps.size());
                        std::vector<f64> rs(end.ps.size());
                        for (size_t i = 0; i < end.ps.size(); ++i) { ps[i] = polar(end.ps[i]); rs[i] = ps[i].r; }
                        if (ps.size() < 16u) return 0.0;
                        const f64 r = median(rs);
                        for (const auto& p : ps) if (std::abs(p.r - r) > fitTol) return 0.0;
                        f64 total = 0.0;
                        for (size_t i = 0; i < ps.size(); ++i) {
                            const f64 d = wrapPi(ps[(i + 1u) % ps.size()].a - ps[i].a);
                            if (total * d < 0.0 || std::abs(d) > kPiD / 8.0 || r * (1.0 - std::cos(d * 0.5)) > budget) return 0.0;
                            total += d;
                        }
                        return std::abs(std::abs(total) - kTau) < 1e-5 ? r : 0.0;
                    };
                    const f64 bottom = endRadius(low, lowFit);
                    const f64 topR = endRadius(high, highFit);
                    if (bottom == 0.0 || topR == 0.0) return false;

                    struct Crease { f64 h, r, a, span; };
                    std::vector<Crease> creases;
                    std::unordered_set<u32> seenE;
                    for (u32 i : wall.ids) {
                        for (u32 ei : faceEdges[i]) {
                            if (!seenE.insert(ei).second) continue;
                            const auto& e = T.edges[ei];
                            const u32 left = e.faces[0], right = e.faces[1];
                            if (owner[left] != owner[right] || dot(T.faces[left].normal, T.faces[right].normal) >= cosCorner) continue;
                            const auto& a = byId.at(e.a);
                            const auto& b = byId.at(e.b);
                            const f64 h = (a.h + b.h) * 0.5;
                            if (std::abs(a.h - b.h) <= band && h > h0 + band && h < h1 - band) {
                                creases.push_back({h, (a.r + b.r) * 0.5, a.a, std::abs(wrapPi(a.a - b.a))});
                            }
                        }
                    }
                    std::sort(creases.begin(), creases.end(), [](const Crease& a, const Crease& b) { return a.h < b.h; });
                    std::vector<Vec3d> knots = {{bottom, h0, 0.0}};
                    for (size_t i = 0; i < creases.size(); ) {
                        const size_t first = i++;
                        while (i < creases.size() && creases[i].h - creases[first].h <= band) ++i;
                        f64 spanSum = 0.0;
                        std::vector<f64> as, rs, hs;
                        for (size_t j = first; j < i; ++j) {
                            spanSum += creases[j].span;
                            as.push_back(creases[j].a);
                            rs.push_back(creases[j].r);
                            hs.push_back(creases[j].h);
                        }
                        if (spanSum > 0.45 * kTau && angularRange(as).size > kPiD) {
                            knots.push_back({median(rs), median(hs), 0.0});
                        }
                    }
                    knots.push_back({topR, h1, 0.0});

                    struct RadPiece { f64 hi = 0.0; bool isArc = false; f64 a0 = 0, a1 = 0, dr = 0, dh = 0, cr = 0, ch = 0, R = 0, side = 0;
                        f64 radius(f64 h) const {
                            if (!isArc) return a0 + dr * (h - a1) / dh;
                            return cr + side * std::sqrt(std::max(0.0, R * R - (h - ch) * (h - ch)));
                        }
                    };
                    std::vector<Vec3d> profile = {knots[0]};
                    std::vector<ProfileSpan> spans;
                    std::vector<RadPiece> pieces;
                    for (size_t k = 1; k < knots.size(); ++k) {
                        const Vec3d a = knots[k - 1u], b = knots[k];
                        const f64 dr = b.x - a.x, dh = b.y - a.y;
                        if (dh <= band) return false;
                        const auto first = std::ranges::upper_bound(samples, a.y + band, {}, &Sample::h);
                        const auto last = std::lower_bound(first, samples.end(), b.y - band,
                            [](const Sample& p, f64 h) { return p.h < h; });
                        const std::span<const Sample> row(first, last);
                        RadPiece rp{}; rp.hi = b.y; rp.isArc = false; rp.a0 = a.x; rp.a1 = a.y; rp.dr = dr; rp.dh = dh;
                        bool isLin = true;
                        for (const auto& p : row) if (std::abs(p.r - rp.radius(p.h)) > fitTol) { isLin = false; break; }
                        if (isLin) {
                            spans.push_back({static_cast<u32>(profile.size() - 1u), static_cast<u32>(profile.size()), false, {}, {}});
                            profile.push_back(b);
                        } else {
                            const f64 len2 = std::hypot(dr, dh);
                            const f64 nr = dh / len2, nh = -dr / len2;
                            const f64 mr = (a.x + b.x) * 0.5, mh = (a.y + b.y) * 0.5;
                            f64 sum = 0.0, weight = 0.0;
                            for (const auto& p : row) {
                                const f64 x = p.r - mr, y = p.h - mh, z = x * nr + y * nh;
                                sum += z * (x * x + y * y - len2 * len2 * 0.25);
                                weight += 2.0 * z * z;
                            }
                            if (weight == 0.0) return false;
                            const f64 offset = sum / weight;
                            const f64 cr = mr + nr * offset, ch = mh + nh * offset;
                            const f64 R = std::hypot(len2 * 0.5, offset);
                            const f64 sd = signD(a.x - cr);
                            if (sd == 0.0 || signD(b.x - cr) != sd) return false;
                            rp.isArc = true; rp.cr = cr; rp.ch = ch; rp.R = R; rp.side = sd;
                            if (row.size() < 3u) return false;
                            for (const auto& p : row) if (std::abs(p.r - rp.radius(p.h)) > fitTol) return false;
                            const f64 startA = std::atan2(a.y - ch, a.x - cr);
                            const f64 sweep = wrapPi(std::atan2(b.y - ch, b.x - cr) - startA);
                            if (sweep == 0.0 || signD(sweep) != sd) return false;
                            const int nSeg = static_cast<int>(std::ceil(std::abs(sweep) / (kPiD * 0.5)));
                            const f64 step = sweep / static_cast<f64>(nSeg);
                            const f64 hLen = R * (4.0 / 3.0) * std::tan(step * 0.25);
                            for (int j = 0; j < nSeg; ++j) {
                                const f64 x = startA + j * step, y = x + step;
                                const u32 at = static_cast<u32>(profile.size());
                                spans.push_back({at - 1u, at, true,
                                                 {-std::sin(x) * hLen, std::cos(x) * hLen, 0.0},
                                                 {std::sin(y) * hLen, -std::cos(y) * hLen, 0.0}});
                                profile.push_back((j + 1 == nSeg) ? b : Vec3d{cr + R * std::cos(y), ch + R * std::sin(y), 0.0});
                            }
                        }
                        pieces.push_back(rp);
                    }
                    auto checkPt = [&](f64 r, f64 h) -> bool {
                        const auto it = std::ranges::lower_bound(pieces, h, {}, &RadPiece::hi);
                        return std::abs(r - (it == pieces.end() ? pieces.back() : *it).radius(h)) <= budget;
                    };
                    for (const auto& p : samples) {
                        if (p.h < h0 - precision || p.h > h1 + precision || !checkPt(p.r, p.h)) return false;
                    }
                    f64 area = 0.0, fold = 0.0;
                    const f64 maxAng = std::acos(cosCorner);
                    for (u32 i : wall.ids) {
                        const auto& vs = T.faces[i].vs;
                        const Sample ps[3] = {byId.at(vs[0]), byId.at(vs[1]), byId.at(vs[2])};
                        const f64 db = wrapPi(ps[1].a - ps[0].a), dc = wrapPi(ps[2].a - ps[0].a);
                        const f64 sg = (db * (ps[2].h - ps[0].h) - dc * (ps[1].h - ps[0].h)) * 0.5;
                        area += sg; fold += std::abs(sg);
                        const Vec3d cm = (T.points[vs[0]] + T.points[vs[1]] + T.points[vs[2]]) * (1.0 / 3.0);
                        if (!checkPt(polar(cm).r, (ps[0].h + ps[1].h + ps[2].h) / 3.0)) return false;
                        for (int j = 0; j < 3; ++j) {
                            const auto& p = ps[j];
                            const auto& q = ps[(j + 1) % 3];
                            const f64 da = std::abs(wrapPi(p.a - q.a));
                            if (da > maxAng || std::max(p.r, q.r) * (1.0 - std::cos(da * 0.5)) > budget) return false;
                            auto atR = [&](f64 s) -> f64 { return polar(lerp3(T.points[p.id], T.points[q.id], s)).r; };
                            if (!checkPt(atR(0.5), (p.h + q.h) * 0.5)) return false;
                            for (size_t k = 1; k + 1u < knots.size(); ++k) {
                                const f64 hk = knots[k].y;
                                if ((p.h - hk) * (q.h - hk) < 0.0 && !checkPt(atR((hk - p.h) / (q.h - p.h)), hk)) return false;
                            }
                        }
                    }
                    const f64 domain = kTau * depth;
                    if (std::abs(std::abs(area) - domain) > domain * 1e-6 || fold - std::abs(area) > domain * 0.0001) return false;
                    return buildRevolvedRings(profile, spans);
                };

                return regularRings() || linearMeridian() || sectionMeridian();
            };

            if (!revolvedWall() && !translatedWall() && !planarWall()) { wallFailed = true; break; }
        }
        if (wallFailed) continue;
        bool emptyCapLoop = false;
        for (u32 ri : capIdxs) {
            if (regions[ri].loops.empty()) { emptyCapLoop = true; break; }
            expected.insert(cellKeyFromEdgeIds(regions[ri].loops));
        }
        if (emptyCapLoop) continue;

        for (auto& vert : cb.data.vertices) {
            vert.pos.x = static_cast<f64>(static_cast<f32>(vert.pos.x));
            vert.pos.y = static_cast<f64>(static_cast<f32>(vert.pos.y));
            vert.pos.z = static_cast<f64>(static_cast<f32>(vert.pos.z));
        }
        cage_resolver::ResolveResult plan{};
        if (!cage_resolver::resolveCage(cb.data, cage_resolver::ResolveOptions{}, plan, nullptr)) continue;
        if (plan.status != cage_resolver::ResolveStatus::ClosedCandidate ||
            !plan.diagnostics.vertexManifold ||
            plan.fills.size() != expected.size()) {
            continue;
        }
        bool matched = true;
        for (const auto& f : plan.fills) {
            std::vector<std::vector<std::string>> loops;
            for (const auto& l : f.loops) {
                std::vector<std::string> eids;
                for (const auto& r : l) eids.push_back(cb.data.segments[r.edge].id);
                loops.push_back(std::move(eids));
            }
            if (!expected.erase(cellKeyFromEdgeIds(std::move(loops)))) { matched = false; break; }
        }
        if (!matched) continue;

        outData = std::move(cb.data);
        outReport = RecognitionReport{};
        outReport.planes = static_cast<u32>(capIdxs.size()) + faceted;
        outReport.hasRevolvedBands = true;
        outReport.revolvedBands = revolved;
        outReport.hasExtrudedContours = true;
        outReport.extrudedContours = translated;
        return true;
    }
    return false;
}

// =============================================================================
// 3. Multi-component recognizeParts
// =============================================================================

// Reuse the source-to-local table across components. Only vertices
// touched by the preceding part need to be reset.
bool extractSubset(std::span<const u32> input, std::span<const u32> faces, std::span<u32> remap,
                   std::vector<u32>& sources, std::vector<u32>& indices) {
    for (u32 id : sources) remap[id] = kInvalidU32;
    sources.clear();
    indices.clear();
    if (faces.size() > indices.max_size() / 3) return false;
    indices.reserve(faces.size() * 3);
    const size_t count = (input.empty() ? remap.size() : input.size()) / 3;
    for (u32 face : faces) {
        if (face >= count) return false;
        for (size_t k = size_t(face) * 3; k < size_t(face) * 3 + 3; ++k) {
            const u32 old = input.empty() ? static_cast<u32>(k) : input[k];
            if (old >= remap.size()) return false;
            auto& local = remap[old];
            if (local == kInvalidU32) {
                local = static_cast<u32>(sources.size());
                sources.push_back(old);
            }
            indices.push_back(local);
        }
    }
    return true;
}

bool tryRecognizeParts(const MeshTopo& T,
                       const f32* posF32,
                       const f64* posF64,
                       u32 vertCount,
                       const u32* idxPtr,
                       u32 idxCount,
                       const RecognitionOptions& options,
                       RecognitionResult& outResult) {
    std::vector<i32> sheet(T.faces.size(), -1);
    std::vector<std::vector<u32>> sheets;
    for (u32 seed = 0; seed < T.faces.size(); ++seed) {
        if (sheet[seed] >= 0) continue;
        const i32 id = static_cast<i32>(sheets.size());
        std::vector<u32> q = {seed};
        sheet[seed] = id;
        for (size_t j = 0; j < q.size(); ++j) {
            for (u32 k : T.faces[q[j]].neighbors) {
                if (sheet[k] < 0) { sheet[k] = id; q.push_back(k); }
            }
        }
        sheets.push_back(std::move(q));
    }
    if (sheets.size() <= 1u) return false;

    std::vector<u32> parent(sheets.size());
    std::iota(parent.begin(), parent.end(), 0u);
    auto ufRoot = [&](u32 i) -> u32 {
        while (i != parent[i]) { parent[i] = parent[parent[i]]; i = parent[i]; }
        return i;
    };
    auto ufJoin = [&](const std::vector<u32>& ids) {
        if (ids.empty()) return;
        const u32 a = ufRoot(ids[0]);
        for (size_t i = 1; i < ids.size(); ++i) parent[ufRoot(ids[i])] = a;
    };

    struct Use { u32 count = 0; i32 winding = 0; };
    auto incidence = [&](const TopoEdge& edge) -> std::unordered_map<u32, Use> {
        std::unordered_map<u32, Use> uses;
        for (u32 fi : edge.faces) {
            const u32 id = ufRoot(static_cast<u32>(sheet[fi]));
            const auto& vs = T.faces[fi].vs;
            int posA = (vs[0] == edge.a) ? 0 : ((vs[1] == edge.a) ? 1 : 2);
            const i32 sgn = (vs[(posA + 1) % 3] == edge.b) ? 1 : -1;
            auto& u = uses[id];
            ++u.count; u.winding += sgn;
        }
        return uses;
    };

    std::vector<u32> contacts;
    if (T.bad.nonManifold) {
        for (u32 ei = 0; ei < T.edges.size(); ++ei) if (T.edges[ei].faces.size() > 2u) contacts.push_back(ei);
        for (u32 ei : contacts) {
            const auto uses = incidence(T.edges[ei]);
            std::vector<u32> allIds, loose;
            for (const auto& [id, u] : uses) {
                allIds.push_back(id);
                if (u.count != 2u || u.winding != 0) loose.push_back(id);
            }
            if (T.edges[ei].faces.size() % 2u != 0u) ufJoin(allIds);
            else if (loose.size() > 1u) ufJoin(loose);
        }
        std::unordered_map<u32, u32> sourceOwner;
        for (size_t i = 0; i < T.faces.size(); ++i) {
            const u32 src = T.faces[i].source;
            auto it = sourceOwner.find(src);
            if (it == sourceOwner.end()) sourceOwner.emplace(src, static_cast<u32>(sheet[i]));
            else ufJoin({it->second, static_cast<u32>(sheet[i])});
        }
    }
    std::unordered_set<u32> invalidRoots;
    for (u32 ei : contacts) {
        for (const auto& [id, u] : incidence(T.edges[ei])) {
            if (u.count != 2u || u.winding != 0) invalidRoots.insert(id);
        }
    }

    std::vector<u32> queueOrder;
    std::unordered_map<u32, std::vector<u32>> queues;
    for (u32 i = 0; i < sheets.size(); ++i) {
        const u32 id = ufRoot(i);
        if (!queues.contains(id)) queueOrder.push_back(id);
        auto& q = queues[id];
        q.insert(q.end(), sheets[i].begin(), sheets[i].end());
    }
    if (queues.size() <= 1u) return false;
    struct Body { std::vector<u32> queue; Vec3d lo, hi; f64 volume = 0.0; bool invalid = false; };
    std::vector<Body> bodies;
    bodies.reserve(queueOrder.size());
    for (u32 id : queueOrder) {
        auto& q = queues[id];
        Vec3d lo{std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
        Vec3d hi{-std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity()};
        const Vec3d o = T.points[T.faces[q[0]].vs[0]];
        f64 vol = 0.0;
        for (u32 fi : q) {
            const auto& vs = T.faces[fi].vs;
            const Vec3d p0 = T.points[vs[0]], p1 = T.points[vs[1]], p2 = T.points[vs[2]];
            vol += dot(p0 - o, cross(p1 - o, p2 - o));
            for (const auto& p : {p0, p1, p2}) {
                lo.x = std::min(lo.x, p.x); lo.y = std::min(lo.y, p.y); lo.z = std::min(lo.z, p.z);
                hi.x = std::max(hi.x, p.x); hi.y = std::max(hi.y, p.y); hi.z = std::max(hi.z, p.z);
            }
        }
        bodies.push_back({std::move(q), lo, hi, vol, invalidRoots.contains(id)});
    }
    // Opposite windings can represent nested shells. Query only those
    // whose lower corner lies inside this body, keeping original part order.
    std::vector<u32> bySign[2];
    for (u32 i = 0; i < bodies.size(); ++i) {
        if (bodies[i].volume != 0) bySign[bodies[i].volume < 0].push_back(i);
    }
    if (!bySign[0].empty() && !bySign[1].empty()) {
        std::vector<Vec3d> lower;
        lower.reserve(bodies.size());
        for (const auto& b : bodies) lower.push_back(b.lo);
        for (int side = 0; side < 2; ++side) {
            PointIndex other;
            other.build(bySign[1 - side], lower);
            for (u32 i : bySign[side]) {
                auto& a = bodies[i];
                other.query(a.lo, a.hi, [&](u32 j, Vec3d) {
                    auto& b = bodies[j];
                    if (a.hi.x >= b.hi.x && a.hi.y >= b.hi.y && a.hi.z >= b.hi.z)
                        a.invalid = b.invalid = true;
                });
            }
        }
    }

    const u32 faceCount = idxPtr ? (idxCount / 3u) : (vertCount / 3u);
    std::vector<RecognizedPart> parts;
    u32 accepted = 0;

    std::vector<u32> remap(vertCount, kInvalidU32), sources, subIdx;
    std::vector<f64> subVerts;
    RecognitionOptions subOpts = options;
    subOpts.splitParts = false;
    subOpts.requireComplete = true;
    for (auto& body : bodies) {
        if (body.invalid) continue;
        auto& ids = body.queue;
        for (u32& id : ids) id = T.faces[id].source;
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        if (!extractSubset({idxPtr, idxCount}, ids, remap, sources, subIdx)) continue;
        subVerts.clear();
        subVerts.reserve(sources.size() * 3);
        for (u32 id : sources) {
            const size_t k = size_t(id) * 3;
            for (size_t j = k; j < k + 3; ++j) subVerts.push_back(posF64 ? posF64[j] : posF32[j]);
        }
        if (options.hasGroups) {
            subOpts.groups.clear();
            subOpts.groups.reserve(ids.size());
            for (u32 id : ids) subOpts.groups.push_back(options.groups[id]);
        }
        RecognitionResult part{};
        if (!recognizeMesh(nullptr, subVerts.data(), static_cast<u32>(subVerts.size() / 3u),
                           subIdx.data(), static_cast<u32>(subIdx.size()), subOpts, part, nullptr)) {
            continue;
        }
        if (!part.hasData) continue;
        cage_resolver::ResolveResult cand{};
        if (!cage_resolver::resolveCage(part.data, cage_resolver::ResolveOptions{}, cand, nullptr)) continue;
        const auto& d = cand.diagnostics;
        if (!d.vertexManifold ||
            d.components != 1u || !d.unresolvedBoundary.empty()) {
            continue;
        }
        if (part.report.sourceTopology.valid) {
            if (cand.status != cage_resolver::ResolveStatus::ClosedCandidate ||
                !topologyMatches(part.report.sourceTopology, d)) {
                continue;
            }
        } else if (!part.report.hasPlanarLoops || part.report.planarLoops == 0u ||
                   cand.fills.size() != 1u || !cand.fills[0].planar ||
                   cand.fills[0].loops.size() != part.report.planarLoops) {
            continue;
        }
        accepted += static_cast<u32>(ids.size());
        parts.push_back({std::move(part.data), part.report.sourceTopology.valid, std::move(ids)});
    }

    outResult = RecognitionResult{};
    outResult.report.inputTriangles = faceCount;
    outResult.report.hasPartsCounts = true;
    outResult.report.components = static_cast<u32>(bodies.size());
    outResult.report.recognizedComponents = static_cast<u32>(parts.size());
    outResult.report.unrecognizedTriangles = faceCount - accepted;
    if (parts.empty()) {
        outResult.hasParts = false;
        outResult.hasData = false;
        outResult.report.reason = "No component could be reconstructed";
    } else {
        outResult.hasParts = true;
        outResult.parts = std::move(parts);
    }
    return true;
}

} // namespace

bool SurfaceCheck::accepts(const SplineCageData& cage, const cage_resolver::ResolveDiagnostics& diagnostics,
                           std::span<const f64> positions, std::span<const u32> indices) const {
    if (indices.empty()) return false;
    if (!source.valid || topologyMatches(source, diagnostics)) return true;

    // An unused diagonal can make the Euler characteristic unavailable. In
    // that case every original triangle must be present once, in any order.
    if (triangles.empty() || indices.size() % 3 || triangles.size() != indices.size() / 3 ||
        positions.size() % 3 || cage.vertices.size() > UINT32_MAX) return false;
    std::vector<u32> order, ids;
    std::vector<std::array<u32, 3>> expected, actual;
    ExpansionBudget budget{ExpansionBudget::remainingBytes()};
    if (!budget.reserve(order, cage.vertices.size()) || !budget.reserve(ids, positions.size() / 3) ||
        !budget.reserve(expected, triangles.size()) || !budget.reserve(actual, triangles.size())) return false;
    order.resize(cage.vertices.size());
    std::iota(order.begin(), order.end(), u32{0});
    const auto point = [&](u32 id) {
        const auto& p = cage.vertices[id].pos;
        return std::array{p.x, p.y, p.z};
    };
    for (u32 id : order) {
        const auto& p = cage.vertices[id].pos;
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
    }
    std::sort(order.begin(), order.end(), [&](u32 a, u32 b) {
        return point(a) == point(b) ? a > b : point(a) < point(b);
    });
    for (size_t i = 0; i < positions.size(); i += 3) {
        const std::array xyz{positions[i], positions[i + 1], positions[i + 2]};
        const auto it = std::lower_bound(order.begin(), order.end(), xyz,
                                        [&](u32 id, const auto& p) { return point(id) < p; });
        if (it == order.end() || point(*it) != xyz) return false;
        ids.push_back(*it);
    }
    for (size_t i = 0; i < indices.size(); i += 3) {
        auto& triangle = actual.emplace_back();
        for (size_t j = 0; j < 3; ++j) {
            if (indices[i + j] >= ids.size()) return false;
            triangle[j] = ids[indices[i + j]];
        }
        std::sort(triangle.begin(), triangle.end());
    }
    for (auto triangle : triangles) {
        std::sort(triangle.begin(), triangle.end());
        expected.push_back(triangle);
    }
    std::sort(expected.begin(), expected.end());
    std::sort(actual.begin(), actual.end());
    return actual == expected && std::adjacent_find(actual.begin(), actual.end()) == actual.end();
}

bool buildRemainder(u32 vertexCount, std::span<const u32> indices,
                    std::span<const u8> accepted, MeshRemainder& out) {
    out = {};
    const size_t corners = indices.empty() ? vertexCount : indices.size();
    if (corners % 3 || corners > UINT32_MAX || accepted.size() != corners / 3) return false;
    const size_t n = std::count(accepted.begin(), accepted.end(), u8{0});
    if (!n) return true;
    std::vector<u32> remap;
    ExpansionBudget storage{ExpansionBudget::remainingBytes()};
    if (!storage.reserve(remap, vertexCount) || !storage.reserve(out.faces, n) ||
        !storage.reserve(out.sourceVertices, std::min<size_t>(vertexCount, n * 3)) ||
        !storage.reserve(out.indices, n * 3)) return false;
    remap.resize(vertexCount, kInvalidU32);
    for (u32 i = 0; i < accepted.size(); ++i) if (!accepted[i]) out.faces.push_back(i);
    return extractSubset(indices, out.faces, remap, out.sourceVertices, out.indices);
}

bool recognizeMesh(const f32* posF32,
                   const f64* posF64,
                   u32 vertCount,
                   const u32* idxPtr,
                   u32 idxCount,
                   const RecognitionOptions& options,
                   RecognitionResult& outResult,
                   std::string* outError) {
    outResult = RecognitionResult{};
    if ((!posF32 && !posF64) || vertCount == 0u) {
        if (outError) *outError = "Empty mesh";
        return false;
    }
    const auto t0 = std::chrono::steady_clock::now();
    auto elapsedMs = [&]() -> f64 {
        return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    };

    Vec3d lo{std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
    Vec3d hi{-std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity()};
    for (u32 i = 0; i < vertCount; ++i) {
        const f64 x = posF64 ? posF64[i * 3u + 0u] : static_cast<f64>(posF32[i * 3u + 0u]);
        const f64 y = posF64 ? posF64[i * 3u + 1u] : static_cast<f64>(posF32[i * 3u + 1u]);
        const f64 z = posF64 ? posF64[i * 3u + 2u] : static_cast<f64>(posF32[i * 3u + 2u]);
        lo.x = std::min(lo.x, x); lo.y = std::min(lo.y, y); lo.z = std::min(lo.z, z);
        hi.x = std::max(hi.x, x); hi.y = std::max(hi.y, y); hi.z = std::max(hi.z, z);
    }
    const f64 scale = dist3(lo, hi);
    const f64 t = (std::isfinite(options.tolerance) && options.tolerance > 0.0)
                      ? options.tolerance
                      : std::max(scale * 0.003, 1e-7);

    MeshTopo T{};
    if (!buildTopology(posF32, posF64, vertCount, idxPtr, idxCount, t, !options.hasGroups, T, outError)) {
        return false;
    }
    if (T.faces.empty()) {
        if (outError) *outError = "Mesh contains no usable triangles";
        return false;
    }

    if (options.hasGroups && options.groups.size() != (idxPtr ? idxCount : vertCount) / 3u) {
        if (outError) *outError = "Invalid recognition face groups";
        return false;
    }
    if (options.splitParts) {
        RecognitionOptions partOpts = options;
        partOpts.assemblyTolerance = t;
        if (tryRecognizeParts(T, posF32, posF64, vertCount, idxPtr, idxCount, partOpts, outResult)) {
            outResult.report.milliseconds = elapsedMs();
            return true;
        }
    }

    if (T.bad.nonManifold) {
        outResult.hasData = false;
        outResult.report.degenerate = T.bad.degenerate;
        outResult.report.duplicates = T.bad.duplicates;
        outResult.report.nonManifold = T.bad.nonManifold;
        outResult.report.tolerance = t;
        outResult.report.inputTriangles = static_cast<u32>(T.faces.size());
        outResult.report.unrecognizedTriangles = static_cast<u32>(T.faces.size());
        outResult.report.milliseconds = elapsedMs();
        outResult.report.reason = "Mesh has " + std::to_string(T.bad.nonManifold) + " non-manifold edges shared by more than two faces";
        return true;
    }

    const f64 featDeg = (std::isfinite(options.featureAngle) && options.featureAngle > 0.0)
                            ? std::clamp(options.featureAngle, 0.0, 180.0)
                            : 28.0;
    const f64 cosFeature = std::cos(featDeg * (kPiD / 180.0));
    std::vector<std::vector<u32>> smooth;
    if (options.hasGroups) {
        std::vector<i32> gOrder;
        std::unordered_map<i32, std::vector<u32>> grouped;
        for (u32 i = 0; i < T.faces.size(); ++i) {
            const i32 g = options.groups[T.faces[i].source];
            if (g < 0) {
                if (outError) *outError = "Invalid recognition face group";
                return false;
            }
            if (!grouped.contains(g)) gOrder.push_back(g);
            grouped[g].push_back(i);
        }
        for (i32 g : gOrder) smooth.push_back(std::move(grouped[g]));
    }

    const SourceTopologyInfo sourceTopo = computeClosedMeshTopology(T);
    if (sourceTopo.valid) {
        SplineCageData extData{};
        RecognitionReport extRep{};
        if (tryTranslatedSolid(T, t, options, extData, extRep) ||
            tryLayeredSolid(T, t, options, extData, extRep)) {
            extRep.degenerate = T.bad.degenerate;
            extRep.duplicates = T.bad.duplicates;
            extRep.nonManifold = T.bad.nonManifold;
            extRep.sourceTopology = sourceTopo;
            extRep.inputTriangles = static_cast<u32>(T.faces.size());
            extRep.tolerance = t;
            extRep.vertices = static_cast<u32>(extData.vertices.size());
            extRep.segments = static_cast<u32>(extData.segments.size());
            extRep.milliseconds = elapsedMs();
            outResult.hasData = true;
            outResult.data = std::move(extData);
            outResult.report = std::move(extRep);
            return true;
        }
    }

    if (!options.hasGroups) {
        std::vector<u8> visited(T.faces.size(), 0u);
        for (u32 seed = 0; seed < T.faces.size(); ++seed) {
            if (visited[seed]) continue;
            std::vector<u32> ids = {seed};
            visited[seed] = 1u;
            for (size_t k = 0; k < ids.size(); ++k) {
                for (u32 j : T.faces[ids[k]].neighbors) {
                    if (!visited[j] && dot(T.faces[ids[k]].normal, T.faces[j].normal) >= cosFeature) {
                        visited[j] = 1u;
                        ids.push_back(j);
                    }
                }
            }
            smooth.push_back(std::move(ids));
        }
    }

    auto supportVertices = [&](const std::vector<u32>& ids) -> std::vector<u32> {
        std::unordered_set<u32> vs;
        std::vector<u32> out;
        for (u32 i : ids) for (u32 v : T.faces[i].vs) if (vs.insert(v).second) out.push_back(v);
        return out;
    };
    auto supportPoints = [&](const std::vector<u32>& ids) -> std::vector<Vec3d> {
        const auto vs = supportVertices(ids);
        std::vector<Vec3d> pts;
        pts.reserve(vs.size());
        for (u32 v : vs) pts.push_back(T.points[v]);
        return pts;
    };
    auto fitRegionModel = [&](const std::vector<u32>& ids) -> std::optional<SurfaceModel> {
        const auto ps = supportPoints(ids);
        const auto flat = fitPlane(ps, t);
        if (flat && flat->error < t * 0.02) return flat;
        std::vector<Vec3d> fNormals;
        fNormals.reserve(ids.size());
        for (u32 i : ids) fNormals.push_back(T.faces[i].normal);
        const auto round = fitRevolution(ps, fNormals, flat ? (t * 0.1) : t);
        if (round && (!flat || round->error < flat->error * 0.1)) return round;
        if (flat) return flat;
        if (round) return round;
        return fitSphere(ps, t);
    };

    struct SurfRegion {
        std::vector<u32>            ids;
        std::vector<u32>            vs;
        std::optional<SurfaceModel> model;
        std::vector<u32>            boundary;
        bool                        done = false;
    };
    std::vector<SurfRegion> regions;

    auto storeRegion = [&](std::vector<u32> ids, std::optional<SurfaceModel> model) {
        if (ids.empty()) return;
        const i32 rid = static_cast<i32>(regions.size());
        auto vs = supportVertices(ids);
        for (u32 i : ids) T.faces[i].region = rid;
        regions.push_back({std::move(ids), std::move(vs), std::move(model), {}, false});
    };

    auto connectedGroups = [&](const std::vector<u32>& ids) -> std::vector<std::vector<u32>> {
        std::unordered_set<u32> left(ids.begin(), ids.end());
        std::vector<std::vector<u32>> out;
        for (u32 seedCand : ids) {
            if (!left.erase(seedCand)) continue;
            std::vector<u32> grp = {seedCand};
            for (size_t k = 0; k < grp.size(); ++k) {
                for (u32 j : T.faces[grp[k]].neighbors) {
                    if (left.erase(j)) grp.push_back(j);
                }
            }
            out.push_back(std::move(grp));
        }
        return out;
    };

    for (const auto& ids : smooth) {
        const auto model = fitRegionModel(ids);
        if (model) { storeRegion(ids, model); continue; }
        if (options.hasGroups && options.requireComplete) { storeRegion(ids, std::nullopt); continue; }
        std::vector<u32> left = ids;
        // Every successful pass removes its supporting faces. Rank candidate
        // planes against the entire region, including small isolated features.
        while (left.size() >= 8u) {
            const size_t step = std::max<size_t>(1u, left.size() / 64u);
            auto supports = [&](u32 i, Vec3d n, f64 d) -> bool {
                if (std::abs(dot(n, T.faces[i].normal)) <= 0.96) return false;
                for (u32 v : T.faces[i].vs) if (std::abs(dot(n, T.points[v]) - d) > t) return false;
                return true;
            };
            std::vector<u32> best, support;
            for (size_t k = 0; k < left.size(); k += step) {
                const auto& sf = T.faces[left[k]];
                const f64 d = dot(sf.normal, T.points[sf.vs[0]]);
                support.clear();
                for (u32 i : left) if (supports(i, sf.normal, d)) support.push_back(i);
                if (support.size() > best.size()) best.swap(support);
                if (best.size() == left.size()) break;
            }
            if (static_cast<f64>(best.size()) < std::max(4.0, static_cast<f64>(left.size()) * 0.025)) break;
            const auto p = fitPlane(supportPoints(best), t);
            if (!p) break;
            for (auto& g : connectedGroups(best)) storeRegion(std::move(g), p);
            std::unordered_set<u32> used(best.begin(), best.end());
            left.erase(std::remove_if(left.begin(), left.end(), [&](u32 i) { return used.contains(i); }), left.end());
        }
        for (auto& g : connectedGroups(left)) {
            auto gm = fitRegionModel(g);
            storeRegion(std::move(g), std::move(gm));
        }
    }

    // Merge adjacent coplanar planes (even with opposite triangulation winding)
    if (!options.hasGroups) {
        std::vector<u32> parent(regions.size());
        std::iota(parent.begin(), parent.end(), 0u);
        auto ufRoot = [&](u32 i) -> u32 {
            while (parent[i] != i) { parent[i] = parent[parent[i]]; i = parent[i]; }
            return i;
        };
        bool changed = false;
        for (const auto& e : T.edges) {
            if (e.faces.size() != 2u) continue;
            const u32 a = ufRoot(static_cast<u32>(T.faces[e.faces[0]].region));
            const u32 b = ufRoot(static_cast<u32>(T.faces[e.faces[1]].region));
            if (a == b) continue;
            const auto& x = regions[a].model;
            const auto& y = regions[b].model;
            if (x && y && x->kind == ModelKind::Plane && y->kind == ModelKind::Plane &&
                std::abs(dot(x->n, y->n)) > 1.0 - 1e-10) {
                bool onPlane = true;
                for (u32 v : regions[b].vs) {
                    if (std::abs(dot(x->n, T.points[v]) - x->d) >= t * 0.02) { onPlane = false; break; }
                }
                if (onPlane) { parent[b] = a; changed = true; }
            }
        }
        if (changed) {
            std::vector<u32> mOrder;
            std::unordered_map<u32, std::pair<std::vector<u32>, std::optional<SurfaceModel>>> merged;
            for (u32 i = 0; i < regions.size(); ++i) {
                const u32 k = ufRoot(i);
                if (!merged.contains(k)) { mOrder.push_back(k); merged.emplace(k, std::make_pair(std::vector<u32>{}, regions[k].model)); }
                auto& ids = merged[k].first;
                ids.insert(ids.end(), regions[i].ids.begin(), regions[i].ids.end());
            }
            regions.clear();
            for (u32 k : mOrder) storeRegion(std::move(merged[k].first), std::move(merged[k].second));
        }
    }

    for (u32 ei = 0; ei < T.edges.size(); ++ei) {
        const auto& e = T.edges[ei];
        const i32 a = T.faces[e.faces[0]].region;
        if (e.faces.size() == 2u) {
            const i32 b = T.faces[e.faces[1]].region;
            if (a != b) { regions[a].boundary.push_back(ei); regions[b].boundary.push_back(ei); }
        } else {
            std::unordered_set<i32> rs;
            for (u32 fi : e.faces) if (rs.insert(T.faces[fi].region).second) regions[T.faces[fi].region].boundary.push_back(ei);
        }
    }

    // Build boundary spline cage (base-10 IDs matching createEngineeringRecognition general path)
    CageBuilder cb(options.angle ? options.angle : 10u, false);
    struct ArcMeta { Vec3d c; f64 r; Vec3d u; Vec3d v; f64 a; f64 b; };
    std::unordered_map<std::string, ArcMeta> arcModels;
    std::unordered_map<std::string, std::vector<u32>> vertexBuckets;
    std::unordered_set<std::string> edgeSet;

    RecognitionReport report{};
    report.tolerance = t;
    report.inputTriangles = static_cast<u32>(T.faces.size());
    report.sourceTopology = sourceTopo;
    report.degenerate = T.bad.degenerate;
    report.duplicates = T.bad.duplicates;
    report.nonManifold = T.bad.nonManifold;

    auto addVert = [&](Vec3d p) -> u32 {
        const f64 w = t * 0.65;
        const i64 kx = static_cast<i64>(roundTiesUp(p.x / w));
        const i64 ky = static_cast<i64>(roundTiesUp(p.y / w));
        const i64 kz = static_cast<i64>(roundTiesUp(p.z / w));
        for (i64 a = -1; a <= 1; ++a)
            for (i64 b = -1; b <= 1; ++b)
                for (i64 c = -1; c <= 1; ++c) {
                    const std::string key = std::to_string(kx + a) + ":" + std::to_string(ky + b) + ":" + std::to_string(kz + c);
                    auto it = vertexBuckets.find(key);
                    if (it == vertexBuckets.end()) continue;
                    for (u32 id : it->second) {
                        if (dist3(cb.data.vertices[id].pos, p) <= w) return id;
                    }
                }
        Vec3d clean{std::abs(p.x) < 1e-12 ? 0.0 : p.x,
                    std::abs(p.y) < 1e-12 ? 0.0 : p.y,
                    std::abs(p.z) < 1e-12 ? 0.0 : p.z};
        const u32 idx = cb.addVertex(clean);
        const std::string key = std::to_string(kx) + ":" + std::to_string(ky) + ":" + std::to_string(kz);
        vertexBuckets[key].push_back(idx);
        return idx;
    };

    auto addSeg = [&](Vec3d a, Vec3d b, Vec3d ha = {}, Vec3d hb = {}, const ArcMeta* model = nullptr) {
        const u32 va = addVert(a), vb = addVert(b);
        if (va == vb) return;
        const std::string& idA = cb.data.vertices[va].id;
        const std::string& idB = cb.data.vertices[vb].id;
        const bool forward = idA < idB;
        const f64 w = t * 0.65;
        auto qn = [&](f64 x) { return std::to_string(static_cast<i64>(roundTiesUp(x / w))); };
        const Vec3d h0 = forward ? ha : hb;
        const Vec3d h1 = forward ? hb : ha;
        const std::string key = (forward ? (idA + ":" + idB) : (idB + ":" + idA)) + ":" +
                                qn(h0.x) + ":" + qn(h0.y) + ":" + qn(h0.z) + ":" +
                                qn(h1.x) + ":" + qn(h1.y) + ":" + qn(h1.z);
        if (!edgeSet.insert(key).second) return;
        const u32 sIdx = cb.addEdge(va, vb, ha, hb);
        if (model) arcModels.emplace(cb.data.segments[sIdx].id, *model);
    };

    auto addArc = [&](Vec3d c, f64 r, Vec3d u, Vec3d v, f64 a, f64 b) {
        const f64 k = (4.0 / 3.0) * std::tan((b - a) * 0.25) * r;
        auto pt = [&](f64 x) { return c + u * (r * std::cos(x)) + v * (r * std::sin(x)); };
        auto tn = [&](f64 x) { return u * (-std::sin(x)) + v * std::cos(x); };
        const ArcMeta meta{c, r, u, v, a, b};
        addSeg(pt(a), pt(b), tn(a) * k, tn(b) * (-k), &meta);
    };

    auto circleArcs = [&](Vec3d center, f64 r, Vec3d u, Vec3d v, f64 start = 0.0, f64 size = kTau) {
        std::vector<f64> cuts = {start};
        for (f64 a = std::ceil((start + 1e-7) / (kPiD * 0.5)) * (kPiD * 0.5); a < start + size - 1e-7; a += kPiD * 0.5) {
            cuts.push_back(a);
        }
        cuts.push_back(start + size);
        for (size_t i = 1; i < cuts.size(); ++i) addArc(center, r, u, v, cuts[i - 1u], cuts[i]);
    };

    auto circleChain = [&](const std::vector<Vec3d>& ps, const SurfaceModel& c, bool closed) {
        if (closed) { circleArcs(c.center, c.r, c.u, c.v); return; }
        std::vector<f64> angles(ps.size());
        for (size_t i = 0; i < ps.size(); ++i) angles[i] = std::atan2(dot(ps[i] - c.center, c.v), dot(ps[i] - c.center, c.u));
        f64 a = angles[0], b = a;
        for (size_t i = 1; i < angles.size(); ++i) {
            f64 d = angles[i] - angles[i - 1u];
            while (d > kPiD) d -= kTau;
            while (d < -kPiD) d += kTau;
            b += d;
        }
        if (b < a) std::swap(a, b);
        circleArcs(c.center, c.r, c.u, c.v, a, b - a);
    };

    auto lineFit = [&](const std::vector<Vec3d>& ps) -> bool {
        const Vec3d a = ps.front(), b = ps.back(), d = b - a;
        const f64 l = length(d);
        if (!(l > t)) return false;
        for (const auto& p : ps) if (length(cross(p - a, d)) / l > t) return false;
        return true;
    };

    auto fitChain = [&](auto&& self, std::vector<Vec3d> ps, bool closed) -> void {
        if (ps.size() < 2u) return;
        if (closed) {
            ps.pop_back();
            if (const auto m = fitCircle(ps, t)) { circleArcs(m->center, m->r, m->u, m->v); return; }
            size_t far = 1;
            for (size_t i = 1; i < ps.size(); ++i) if (dist3(ps[i], ps[0]) > dist3(ps[far], ps[0])) far = i;
            self(self, std::vector<Vec3d>(ps.begin(), ps.begin() + static_cast<ptrdiff_t>(far + 1u)), false);
            std::vector<Vec3d> tail(ps.begin() + static_cast<ptrdiff_t>(far), ps.end());
            tail.push_back(ps[0]);
            self(self, std::move(tail), false);
            return;
        }
        const auto cand = fitCircle(ps, t);
        const Vec3d chord = ps.back() - ps.front();
        const f64 chLen = length(chord);
        f64 sag = 0.0;
        if (chLen > 0.0) {
            for (const auto& p : ps) sag = std::max(sag, length(cross(p - ps[0], chord)) / chLen);
        }
        bool stable = false;
        if (cand) {
            f64 maxR = 0.0;
            for (const auto& p : ps) maxR = std::max(maxR, std::abs(dist3(p, cand->center) - cand->r));
            stable = maxR < std::max(t * 0.01, sag * 0.01);
        }
        if (lineFit(ps) && !(stable && sag > t * 0.02)) {
            addSeg(cleanPoint3(ps.front(), t * 0.15), cleanPoint3(ps.back(), t * 0.15));
            return;
        }
        const auto m = stable ? cand : fitCircle(ps, t);
        if (m) {
            std::vector<f64> angles(ps.size());
            for (size_t i = 0; i < ps.size(); ++i) angles[i] = std::atan2(dot(ps[i] - m->center, m->v), dot(ps[i] - m->center, m->u));
            f64 a = angles[0], b = a;
            for (size_t i = 1; i < angles.size(); ++i) {
                f64 d = angles[i] - angles[i - 1u];
                while (d > kPiD) d -= kTau;
                while (d < -kPiD) d += kTau;
                b += d;
            }
            if (std::abs(b - a) < kTau + 0.01) {
                if (b < a) std::swap(a, b);
                circleArcs(m->center, m->r, m->u, m->v, a, b - a);
                return;
            }
        }
        if (ps.size() == 2u) { addSeg(ps[0], ps[1]); return; }
        const Vec3d a = ps.front(), d = ps.back() - a;
        const f64 l = length(d);
        size_t at = ps.size() / 2u;
        f64 maxD = 0.0;
        for (size_t i = 1; i + 1u < ps.size(); ++i) {
            const f64 e = l > 0.0 ? (length(cross(ps[i] - a, d)) / l) : dist3(ps[i], a);
            if (e > maxD) { maxD = e; at = i; }
        }
        self(self, std::vector<Vec3d>(ps.begin(), ps.begin() + static_cast<ptrdiff_t>(at + 1u)), false);
        self(self, std::vector<Vec3d>(ps.begin() + static_cast<ptrdiff_t>(at), ps.end()), false);
    };

    auto roundRegion = [&](const SurfRegion& r) -> bool {
        const auto& m = *r.model;
        std::vector<Vec3d> ps;
        ps.reserve(r.vs.size());
        for (u32 i : r.vs) ps.push_back(T.points[i]);
        const auto loops = traceEdgeChains(T, r.boundary);
        std::vector<SurfaceModel> rings;
        if (m.kind == ModelKind::Sphere && r.boundary.empty()) {
            circleArcs(m.center, m.r, {1, 0, 0}, {0, 1, 0});
            circleArcs(m.center, m.r, {1, 0, 0}, {0, 0, 1});
            circleArcs(m.center, m.r, {0, 1, 0}, {0, 0, 1});
            return true;
        }
        for (const auto& loop : loops) {
            if (!loop.closed) return false;
            std::vector<Vec3d> lPts;
            lPts.reserve(loop.ids.size() - 1u);
            for (size_t i = 0; i + 1u < loop.ids.size(); ++i) lPts.push_back(T.points[loop.ids[i]]);
            const auto c = fitCircle(lPts, t * 1.1);
            if (c && (m.kind == ModelKind::Sphere ||
                      (length(cross(c->n, m.axis)) < 1e-4 &&
                       length(cross(c->center - m.center, m.axis)) < t &&
                       std::abs(c->r - m.r - m.s * dot(c->center - m.center, m.axis)) < t))) {
                rings.push_back(*c);
            }
        }
        if (m.kind == ModelKind::Sphere) {
            if (rings.size() != loops.size() || rings.empty() || rings.size() > 2u) {
                if (loops.size() != 1u || !loops[0].closed) return false;
                std::vector<Vec3d> contour;
                for (size_t i = 0; i + 1u < loops[0].ids.size(); ++i) contour.push_back(T.points[loops[0].ids[i]]);
                const size_t cn = contour.size();
                std::vector<size_t> corners;
                const f64 cThresh = std::cos(kPiD / 5.0);
                for (size_t i = 0; i < cn; ++i) {
                    const Vec3d prev = contour[(i + cn - 1u) % cn], p = contour[i], nxt = contour[(i + 1u) % cn];
                    if (dot(unit3(p - prev), unit3(nxt - p)) < cThresh) corners.push_back(i);
                }
                if (corners.size() < 2u || corners.size() > 8u) return false;
                std::vector<std::vector<Vec3d>> pieces;
                for (size_t j = 0; j < corners.size(); ++j) {
                    const size_t a = corners[j], b = corners[(j + 1u) % corners.size()];
                    std::vector<Vec3d> pc;
                    for (size_t k = a; ; k = (k + 1u) % cn) {
                        pc.push_back(contour[k]);
                        if (k == b && pc.size() > 1u) break;
                    }
                    const auto c = fitCircle(pc, t);
                    const f64 d2 = dist3(c ? c->center : Vec3d{}, m.center);
                    if (!c || std::abs(d2 * d2 + c->r * c->r - m.r * m.r) > t * m.r * 3.0) return false;
                    pieces.push_back(std::move(pc));
                }
                for (auto& pc : pieces) fitChain(fitChain, std::move(pc), false);
                return true;
            }
            const Vec3d axis = rings[0].n;
            const auto [u, v] = basis3(axis);
            std::vector<f64> zs;
            for (const auto& c : rings) {
                if (length(cross(c.n, axis)) > 0.01 || length(cross(c.center - m.center, axis)) > t * 2.0) return false;
                zs.push_back(dot(c.center - m.center, axis));
            }
            std::sort(zs.begin(), zs.end());
            f64 z0 = zs.front(), z1 = zs.back();
            if (zs.size() == 1u) {
                f64 sum = 0.0;
                for (const auto& p : ps) sum += dot(p - m.center, axis);
                if (sum / static_cast<f64>(ps.size()) > z0) z1 = m.r; else z0 = -m.r;
            }
            const f64 a0 = std::asin(std::clamp(z0 / m.r, -1.0, 1.0));
            const f64 a1 = std::asin(std::clamp(z1 / m.r, -1.0, 1.0));
            std::vector<f64> levels = {a0};
            if (a0 < 0.0 && a1 > 0.0) levels.push_back(0.0);
            levels.push_back(a1);
            for (f64 a : levels) {
                if (std::abs(std::cos(a)) > 1e-6) {
                    circleArcs(m.center + axis * (m.r * std::sin(a)), m.r * std::cos(a), u, v);
                }
            }
            for (int j = 0; j < 4; ++j) {
                const Vec3d radial = u * std::cos(j * kPiD * 0.5) + v * std::sin(j * kPiD * 0.5);
                for (size_t i = 1; i < levels.size(); ++i) addArc(m.center, m.r, radial, axis, levels[i - 1u], levels[i]);
            }
            return true;
        }

        // Cylinder or cone
        f64 zMin = std::numeric_limits<f64>::infinity(), zMax = -std::numeric_limits<f64>::infinity();
        std::vector<f64> angs;
        angs.reserve(ps.size());
        auto atAng = [&](Vec3d p) -> f64 { return std::atan2(dot(p - m.center, m.v), dot(p - m.center, m.u)); };
        for (const auto& p : ps) {
            const f64 z = dot(p - m.center, m.axis);
            zMin = std::min(zMin, z); zMax = std::max(zMax, z);
            angs.push_back(atAng(p));
        }
        const f64 z0 = niceVal(zMin, t * 0.2), z1 = niceVal(zMax, t * 0.2);
        if (z1 - z0 < t * 3.0) return false;
        const auto range = angularRange(angs);
        const bool full = rings.size() == loops.size() && rings.size() >= 1u && rings.size() <= 2u;
        const f64 start = full ? 0.0 : range.start;
        const f64 size = full ? kTau : range.size;

        auto cylPt = [&](f64 z, f64 a) -> Vec3d {
            const f64 rad = m.r + m.s * z;
            return m.center + m.axis * z + m.u * (rad * std::cos(a)) + m.v * (rad * std::sin(a));
        };

        if (!full) {
            const f64 angleTol = t / std::max(t, m.r + m.s * (z0 + z1) * 0.5);
            std::vector<f64> zValues = {z0, z1};
            std::vector<f64> aValues = {0.0, kPiD * 0.5, kPiD, kPiD * 1.5, kTau};
            for (u32 ei : r.boundary) {
                const auto& e = T.edges[ei];
                const Vec3d pa = T.points[e.a], pb = T.points[e.b];
                const f64 za = dot(pa - m.center, m.axis), zb = dot(pb - m.center, m.axis);
                const f64 aa = wrapTau(atAng(pa)), ab = wrapTau(atAng(pb));
                const f64 da = std::abs(aa - ab), dz = std::abs(za - zb);
                if (dz <= t * 2.0) zValues.push_back((za + zb) * 0.5);
                else if (std::min(da, kTau - da) <= angleTol * 2.0) {
                    f64 a = aa;
                    if (a < angleTol || kTau - a < angleTol) a = 0.0;
                    aValues.push_back(a);
                } else return false;
            }
            auto cluster = [](std::vector<f64>& vals, f64 eps) -> std::vector<f64> {
                std::sort(vals.begin(), vals.end());
                std::vector<std::vector<f64>> groups;
                for (f64 v : vals) {
                    if (!groups.empty() && v - groups.back()[0] <= eps) groups.back().push_back(v);
                    else groups.push_back({v});
                }
                std::vector<f64> out;
                out.reserve(groups.size());
                for (const auto& g : groups) {
                    f64 s = 0.0; for (f64 x : g) s += x;
                    out.push_back(s / static_cast<f64>(g.size()));
                }
                return out;
            };
            auto zs = cluster(zValues, t * 2.0);
            for (f64& z : zs) z = niceVal(z, t * 0.2);
            auto as = cluster(aValues, angleTol * 2.0);
            for (f64& a : as) {
                const f64 cardinal = roundTiesUp(a / (kPiD * 0.5)) * (kPiD * 0.5);
                if (std::abs(a - cardinal) < angleTol) a = cardinal;
            }
            struct TriAZ { std::array<Vec2d, 3> p; };
            std::vector<TriAZ> tris;
            tris.reserve(r.ids.size());
            for (u32 fi : r.ids) {
                const auto& vs = T.faces[fi].vs;
                f64 aa[3] = {wrapTau(atAng(T.points[vs[0]])), wrapTau(atAng(T.points[vs[1]])), wrapTau(atAng(T.points[vs[2]]))};
                if (std::max({aa[0], aa[1], aa[2]}) - std::min({aa[0], aa[1], aa[2]}) > kPiD) {
                    for (int j = 0; j < 3; ++j) if (aa[j] < kPiD) aa[j] += kTau;
                }
                tris.push_back({{{{aa[0], dot(T.points[vs[0]] - m.center, m.axis)},
                                  {aa[1], dot(T.points[vs[1]] - m.center, m.axis)},
                                  {aa[2], dot(T.points[vs[2]] - m.center, m.axis)}}}});
            }
            auto contains = [&](f64 a, f64 z) -> bool {
                for (const auto& tr : tris) {
                    for (f64 shift : {-kTau, 0.0, kTau}) {
                        const Vec2d q{a + shift, z};
                        bool allPos = true, allNeg = true;
                        for (int j = 0; j < 3; ++j) {
                            const Vec2d p0 = tr.p[j], p1 = tr.p[(j + 1) % 3];
                            const f64 sg = (p1.x - p0.x) * (q.y - p0.y) - (p1.y - p0.y) * (q.x - p0.x);
                            if (sg < -1e-9) allPos = false;
                            if (sg >  1e-9) allNeg = false;
                        }
                        if (allPos || allNeg) return true;
                    }
                }
                return false;
            };
            struct Run { size_t i, j, k; };
            std::vector<Run> runs;
            ExpansionBudget storage{ExpansionBudget::remainingBytes()};
            for (size_t i = 0; i + 1u < as.size(); ++i) {
                for (size_t j = 0; j + 1u < zs.size(); ++j) {
                    if (as[i + 1u] - as[i] < angleTol || zs[j + 1u] - zs[j] < t) continue;
                    bool anyIn = false, allIn = true;
                    for (f64 u0 : {0.25, 0.5, 0.75}) {
                        for (f64 v0 : {0.25, 0.5, 0.75}) {
                            const bool c = contains(as[i] * (1.0 - u0) + as[i + 1u] * u0, zs[j] * (1.0 - v0) + zs[j + 1u] * v0);
                            if (c) anyIn = true; else allIn = false;
                        }
                    }
                    if (anyIn && !allIn) return false;
                    if (!allIn) continue;
                    if (!runs.empty() && runs.back().i == i && runs.back().k == j) {
                        runs.back().k = j + 1u;
                    } else {
                        if (!storage.grow(runs, u64(runs.size()) + 1)) return false;
                        runs.push_back({i, j, j + 1u});
                    }
                }
            }
            if (runs.empty()) return false;
            for (const auto& rn : runs) {
                for (f64 z : {zs[rn.j], zs[rn.k]}) {
                    addArc(m.center + m.axis * z, m.r + m.s * z, m.u, m.v, as[rn.i], as[rn.i + 1u]);
                }
                for (f64 a : {as[rn.i], as[rn.i + 1u]}) addSeg(cylPt(zs[rn.j], a), cylPt(zs[rn.k], a));
            }
            return true;
        }

        std::vector<f64> cuts = {start};
        for (f64 a = std::ceil((start + 1e-7) / (kPiD * 0.5)) * (kPiD * 0.5); a < start + size - 1e-7; a += kPiD * 0.5) {
            cuts.push_back(a);
        }
        cuts.push_back(start + size);
        for (f64 h : {z0, z1}) {
            const f64 rad = m.r + m.s * h;
            if (rad > t) circleArcs(m.center + m.axis * h, rad, m.u, m.v, start, size);
        }
        const size_t cutCount = full ? (cuts.size() - 1u) : cuts.size();
        for (size_t ci = 0; ci < cutCount; ++ci) addSeg(cylPt(z0, cuts[ci]), cylPt(z1, cuts[ci]));
        return true;
    };

    for (auto& r : regions) {
        if (r.model && r.model->kind != ModelKind::Plane) {
            if (roundRegion(r)) {
                if (r.model->kind == ModelKind::Sphere) ++report.spheres;
                else if (r.model->kind == ModelKind::Cone) ++report.cones;
                else ++report.cylinders;
                r.done = true;
            } else {
                r.model.reset();
            }
        }
    }

    for (size_t ri = 0; ri < regions.size(); ++ri) {
        auto& r = regions[ri];
        if (r.done) continue;
        if (r.model && r.model->kind == ModelKind::Plane) {
            const auto& m = *r.model;
            std::vector<std::string> gOrder;
            std::unordered_map<std::string, std::vector<u32>> groups;
            for (u32 ei : r.boundary) {
                const auto& e = T.edges[ei];
                bool anyUnknown = false;
                std::vector<i32> rids;
                for (u32 fi : e.faces) {
                    const i32 fr = T.faces[fi].region;
                    if (!regions[fr].model) { anyUnknown = true; break; }
                    rids.push_back(fr);
                }
                if (anyUnknown) continue;
                std::sort(rids.begin(), rids.end());
                std::string key;
                for (size_t k = 0; k < rids.size(); ++k) { if (k) key.push_back(':'); key += std::to_string(rids[k]); }
                if (!groups.contains(key)) gOrder.push_back(key);
                groups[key].push_back(ei);
            }
            for (const auto& gk : gOrder) {
                const auto& grp = groups[gk];
                const SurfaceModel* other = nullptr;
                for (u32 fi : T.edges[grp[0]].faces) {
                    if (static_cast<size_t>(T.faces[fi].region) != ri) {
                        if (regions[T.faces[fi].region].model) other = &*regions[T.faces[fi].region].model;
                        break;
                    }
                }
                for (const auto& loop : traceEdgeChains(T, grp)) {
                    std::vector<Vec3d> ps;
                    ps.reserve(loop.ids.size());
                    for (u32 vi : loop.ids) ps.push_back(T.points[vi] - m.n * (dot(m.n, T.points[vi]) - m.d));
                    std::optional<SurfaceModel> circleModel;
                    if (other && (other->kind == ModelKind::Cylinder || other->kind == ModelKind::Cone) &&
                        length(cross(other->axis, m.n)) < 1e-4) {
                        const f64 z = dot(mean3(ps) - other->center, other->axis);
                        SurfaceModel cm{};
                        cm.kind = ModelKind::Circle;
                        cm.center = other->center + other->axis * z;
                        cm.r = other->r + other->s * z;
                        cm.u = other->u; cm.v = other->v;
                        circleModel = cm;
                    } else if (other && other->kind == ModelKind::Sphere) {
                        const f64 offset = dot(m.n, other->center) - m.d;
                        const f64 r2 = other->r * other->r - offset * offset;
                        if (r2 > 0.0) {
                            const f64 rad = std::sqrt(r2);
                            if (rad > t) {
                                const auto [bu, bv] = basis3(m.n);
                                SurfaceModel cm{};
                                cm.kind = ModelKind::Circle;
                                cm.center = other->center - m.n * offset;
                                cm.r = rad; cm.u = bu; cm.v = bv;
                                circleModel = cm;
                            }
                        }
                    }
                    if (circleModel) circleChain(ps, *circleModel, loop.closed);
                    else fitChain(fitChain, std::move(ps), loop.closed);
                }
            }
            ++report.planes;
        } else {
            report.unrecognizedTriangles += static_cast<u32>(r.ids.size());
        }
    }

    // Source-triangles fallback when some surfaces are unrecognized
    if (report.unrecognizedTriangles > 0u) {
        if (options.requireComplete || report.unrecognizedTriangles == T.faces.size()) {
            report.reason = "Some surfaces could not be reconstructed";
            report.milliseconds = elapsedMs();
            outResult.hasData = false;
            outResult.report = std::move(report);
            return true;
        }
        report.candidateSurfaces = {true, report.planes, report.cylinders, report.cones, report.spheres};
        report.planes = report.cylinders = report.cones = report.spheres = 0u;
        report.fallback = "source-triangles";
        report.retainedTriangles = static_cast<u32>(T.faces.size());

        CageBuilder fb(options.angle ? options.angle : 10u, false);
        ExpansionBudget storage{ExpansionBudget::remainingBytes()};
        std::vector<u32> vIdxMap;
        const u64 maxVertices = std::min<u64>(T.points.size(), u64(T.faces.size()) * 3);
        if (maxVertices + 2 * u64(T.edges.size()) >= UINT32_MAX ||
            !storage.reserve(vIdxMap, T.points.size()) ||
            !storage.reserve(fb.data.vertices, maxVertices) ||
            !storage.reserve(fb.data.segments, T.edges.size()) ||
            !storage.reserve(fb.data.sequences, T.edges.size()) ||
            !storage.reserve(fb.data.sourceCells, T.faces.size()) ||
            !storage.take(u64(T.edges.size()) * sizeof(u32) +
                          u64(T.faces.size()) * (sizeof(std::vector<SplineCellEdgeRef>) + 3 * sizeof(SplineCellEdgeRef)))) {
            if (outError) *outError = "Faceted cage exceeds available storage or spline indices";
            return false;
        }
        vIdxMap.resize(T.points.size(), kInvalidU32);
        for (const auto& f : T.faces) {
            for (u32 vi : f.vs) {
                if (vIdxMap[vi] == kInvalidU32) vIdxMap[vi] = fb.addVertex(T.points[vi]);
            }
        }
        for (const auto& e : T.edges) {
            const u32 va = vIdxMap.at(e.a), vb = vIdxMap.at(e.b);
            const u32 si = fb.addEdge(va, vb);
            if (e.faces.size() == 1u) {
                fb.data.segments[si].hasBoundary = true;
                fb.data.segments[si].boundary = true;
            }
        }
        fb.data.version = 3;
        for (const auto& f : T.faces) {
            auto& loop = fb.data.sourceCells.emplace_back().loops.emplace_back();
            loop.reserve(3);
            for (int k = 0; k < 3; ++k) {
                const u32 a = f.vs[k], b = f.vs[(k + 1) % 3];
                const u32 si = T.edgeIndex.at(edgeKeyU64(a, b));
                loop.push_back({si, T.edges[si].a != a});
            }
        }
        report.vertices = static_cast<u32>(fb.data.vertices.size());
        report.segments = static_cast<u32>(T.edges.size());
        report.milliseconds = elapsedMs();
        outResult.hasData = true;
        outResult.data = std::move(fb.data);
        outResult.report = std::move(report);
        return true;
    }

    // Split arcs and straight segments at interior vertices (T-junction clean-up)
    std::vector<Vec3d> vPts(cb.data.vertices.size());
    std::vector<u32> allVIds(cb.data.vertices.size());
    for (u32 i = 0; i < cb.data.vertices.size(); ++i) { vPts[i] = cb.data.vertices[i].pos; allVIds[i] = i; }
    PointIndex nearV;
    nearV.build(allVIds, vPts);

    const size_t origSegCount = cb.data.segments.size();
    std::vector<u8> segDeleted(origSegCount, 0u);
    for (size_t si = 0; si < origSegCount; ++si) {
        const auto s = cb.data.segments[si];
        const Vec3d a = cb.data.vertices[s.a].pos;
        const Vec3d b = cb.data.vertices[s.b].pos;
        auto itM = arcModels.find(s.id);
        struct Cut { f64 x; f64 angle; Vec3d p; };
        std::vector<Cut> cuts;
        if (itM != arcModels.end()) {
            const auto& m = itM->second;
            const Vec3d n = cross(m.u, m.v);
            const Vec3d ext{
                m.r * std::hypot(m.u.x, m.v.x) + t,
                m.r * std::hypot(m.u.y, m.v.y) + t,
                m.r * std::hypot(m.u.z, m.v.z) + t
            };
            nearV.query(m.c - ext, m.c + ext, [&](u32 id, const Vec3d& p) {
                if (id == s.a || id == s.b) return;
                const Vec3d d = p - m.c;
                if (std::abs(dot(d, n)) > t * 0.3 || std::abs(length(d) - m.r) > t * 0.3) return;
                f64 ang = std::atan2(dot(d, m.v), dot(d, m.u));
                while (ang < m.a - 1e-8) ang += kTau;
                const f64 x = (ang - m.a) / (m.b - m.a);
                if (x > 1e-5 && x < 1.0 - 1e-5) cuts.push_back({x, ang, p});
            });
        } else if (length(s.ha) + length(s.hb) < 1e-10) {
            const Vec3d d = b - a;
            const f64 dd = dot(d, d);
            if (dd > 0.0) {
                const Vec3d qLo{std::min(a.x, b.x) - t * 0.3, std::min(a.y, b.y) - t * 0.3, std::min(a.z, b.z) - t * 0.3};
                const Vec3d qHi{std::max(a.x, b.x) + t * 0.3, std::max(a.y, b.y) + t * 0.3, std::max(a.z, b.z) + t * 0.3};
                nearV.query(qLo, qHi, [&](u32 id, const Vec3d& p) {
                    if (id == s.a || id == s.b) return;
                    const f64 x = dot(p - a, d) / dd;
                    if (x > 1e-5 && x < 1.0 - 1e-5 && dist3(p, a + d * x) < t * 0.3) cuts.push_back({x, 0.0, p});
                });
            }
        }
        if (cuts.empty()) continue;
        std::sort(cuts.begin(), cuts.end(), [](const Cut& x, const Cut& y) { return x.x < y.x; });
        segDeleted[si] = 1u;
        if (itM != arcModels.end()) {
            const auto m = itM->second;
            std::vector<f64> angles = {m.a};
            for (const auto& c : cuts) angles.push_back(c.angle);
            angles.push_back(m.b);
            for (size_t i = 1; i < angles.size(); ++i) {
                if (angles[i] - angles[i - 1u] > 1e-7) addArc(m.c, m.r, m.u, m.v, angles[i - 1u], angles[i]);
            }
        } else {
            std::vector<Vec3d> ps = {a};
            for (const auto& c : cuts) ps.push_back(c.p);
            ps.push_back(b);
            for (size_t i = 1; i < ps.size(); ++i) addSeg(ps[i - 1u], ps[i]);
        }
    }

    // Compact deleted segments & filter sequences
    std::vector<SplineSegment> finalSegs;
    std::vector<u32> oldToNewSeg(cb.data.segments.size(), kInvalidU32);
    for (size_t i = 0; i < cb.data.segments.size(); ++i) {
        if (i < origSegCount && segDeleted[i]) continue;
        oldToNewSeg[i] = static_cast<u32>(finalSegs.size());
        finalSegs.push_back(std::move(cb.data.segments[i]));
    }
    cb.data.segments = std::move(finalSegs);
    std::vector<SplineSequence> finalSeqs;
    for (auto& q : cb.data.sequences) {
        bool allAlive = true;
        for (u32& si : q.segments) {
            if (si >= oldToNewSeg.size() || oldToNewSeg[si] == kInvalidU32) { allAlive = false; break; }
            si = oldToNewSeg[si];
        }
        if (allAlive) finalSeqs.push_back(std::move(q));
    }
    cb.data.sequences = std::move(finalSeqs);

    // Mark open-boundary edges
    std::vector<u32> openEdges;
    for (u32 ei = 0; ei < T.edges.size(); ++ei) if (T.edges[ei].faces.size() == 1u) openEdges.push_back(ei);
    std::vector<SurfaceModel> openCircles;
    if (!openEdges.empty()) {
        for (const auto& ch : traceEdgeChains(T, openEdges)) {
            if (!ch.closed) continue;
            std::vector<Vec3d> cPts;
            for (size_t i = 0; i + 1u < ch.ids.size(); ++i) cPts.push_back(T.points[ch.ids[i]]);
            if (const auto c = fitCircle(cPts, t)) openCircles.push_back(*c);
        }
        for (auto& s : cb.data.segments) {
            const Vec3d a = cb.data.vertices[s.a].pos, b = cb.data.vertices[s.b].pos;
            const Vec3d cp[4] = {a, a + s.ha, b + s.hb, b};
            Vec3d smps[5];
            for (int si = 0; si < 5; ++si) smps[si] = spline_sampling::cubicPoint(cp, static_cast<f64>(si) * 0.25);
            bool onCircle = false;
            for (const auto& c : openCircles) {
                bool ok = true;
                for (const auto& p : smps) {
                    if (std::abs(dot(p - c.center, c.n)) >= t || std::abs(dist3(p, c.center) - c.r) >= t) { ok = false; break; }
                }
                if (ok) { onCircle = true; break; }
            }
            bool onEdges = false;
            if (!onCircle) {
                onEdges = true;
                for (const auto& p : smps) {
                    bool hitAny = false;
                    for (u32 ei : openEdges) {
                        const auto& e = T.edges[ei];
                        const Vec3d ea = T.points[e.a], d = T.points[e.b] - ea;
                        const f64 dd = dot(d, d);
                        if (!(dd > 0.0)) continue;
                        const f64 q = dot(p - ea, d) / dd;
                        if (q < -0.05 || q > 1.05) continue;
                        const auto& rm = regions[T.faces[e.faces[0]].region].model;
                        f64 rad = std::numeric_limits<f64>::infinity();
                        if (rm) {
                            if (rm->kind == ModelKind::Sphere) rad = rm->r;
                            else if (rm->kind == ModelKind::Cylinder || rm->kind == ModelKind::Cone) {
                                rad = std::max(t, rm->r + rm->s * dot(p - rm->center, rm->axis));
                            }
                        }
                        if (dist3(p, ea + d * std::clamp(q, 0.0, 1.0)) <= t + dd / (8.0 * rad)) { hitAny = true; break; }
                    }
                    if (!hitAny) { onEdges = false; break; }
                }
            }
            if (onCircle || onEdges) {
                s.hasBoundary = true;
                s.boundary = true;
            }
        }
    }

    report.regions.reserve(regions.size());
    for (const auto& r : regions) {
        std::string kind = "linear";
        std::optional<f64> err;
        if (r.model) {
            switch (r.model->kind) {
            case ModelKind::Plane:    kind = "plane"; break;
            case ModelKind::Circle:   kind = "circle"; break;
            case ModelKind::Sphere:   kind = "sphere"; break;
            case ModelKind::Cylinder: kind = "cylinder"; break;
            case ModelKind::Cone:     kind = "cone"; break;
            default: break;
            }
            err = r.model->error;
        }
        report.regions.push_back({std::move(kind), static_cast<u32>(r.ids.size()), err});
    }
    if (!options.splitParts && !sourceTopo.valid && regions.size() == 1u && report.planes == 1u) {
        const auto loops = traceEdgeChains(T, openEdges);
        bool allClosed = true;
        for (const auto& l : loops) if (!l.closed) { allClosed = false; break; }
        if (allClosed) {
            report.hasPlanarLoops = true;
            report.planarLoops = static_cast<u32>(loops.size());
        }
    }
    report.vertices = static_cast<u32>(cb.data.vertices.size());
    report.segments = static_cast<u32>(cb.data.segments.size());
    report.milliseconds = elapsedMs();
    outResult.hasData = true;
    outResult.data = std::move(cb.data);
    outResult.report = std::move(report);
    return true;
}

} // namespace frame::surface_recognition
