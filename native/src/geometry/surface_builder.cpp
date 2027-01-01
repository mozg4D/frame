#include "geometry/planar_triangulation.hpp"
#include "geometry/surface_builder.hpp"
#include "geometry/surface_recognition.hpp"
#include "geometry/mesh_incidence.hpp"
#include "core/expansion_budget.hpp"

#include "geometry/fast_patch_topology.hpp"
#include "geometry/spline_sampling.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numeric>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace frame::surface_builder {

namespace {

constexpr f64 kPi = 3.1415926535897932384626433832795;
constexpr f64 kTwoPi = 6.283185307179586476925286766559;

inline f64 clampD(f64 x, f64 lo, f64 hi) { return std::max(lo, std::min(hi, x)); }
inline f64 c01(f64 x) { return x <= 0.0 ? 0.0 : (x >= 1.0 ? 1.0 : x); }
inline f64 s5(f64 x) { return x <= 0.0 ? 0.0 : (x >= 1.0 ? 1.0 : x * x * x * (x * (6.0 * x - 15.0) + 10.0)); }
inline i32 jsRoundPos(f64 x) {
    if (!std::isfinite(x)) return 0;
    const f64 r = std::floor(x + 0.5);
    if (r <= static_cast<f64>(std::numeric_limits<i32>::min())) return std::numeric_limits<i32>::min();
    if (r >= static_cast<f64>(std::numeric_limits<i32>::max())) return std::numeric_limits<i32>::max();
    return static_cast<i32>(r);
}

inline Vec3d vadd(const Vec3d& a, const Vec3d& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3d vsub(const Vec3d& a, const Vec3d& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3d vmul(const Vec3d& a, f64 s) { return {a.x * s, a.y * s, a.z * s}; }
inline f64 vdot(const Vec3d& a, const Vec3d& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3d vcross(const Vec3d& a, const Vec3d& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline f64 vlen(const Vec3d& a) { return std::hypot(a.x, a.y, a.z); }
inline f64 vdist(const Vec3d& a, const Vec3d& b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); }
inline Vec3d vunit(const Vec3d& a) {
    const f64 l = vlen(a);
    return l > 1e-30 ? vmul(a, 1.0 / l) : Vec3d{0.0, 0.0, 0.0};
}
inline Vec3d vmix(const Vec3d& a, const Vec3d& b, f64 t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}
inline Vec3d vperp(const Vec3d& v, const Vec3d& u) { return vsub(v, vmul(u, vdot(v, u))); }
inline bool samePt(const Vec3d& a, const Vec3d& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
inline bool isFinitePt(const Vec3d& p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }
inline f64 vcomp(const Vec3d& p, int k) { return k == 0 ? p.x : (k == 1 ? p.y : p.z); }

inline f64 vecAngle(f64 ax, f64 ay, f64 az, f64 bx, f64 by, f64 bz) {
    const f64 la = std::sqrt(ax * ax + ay * ay + az * az);
    const f64 lb = std::sqrt(bx * bx + by * by + bz * bz);
    if (la < 1e-18 || lb < 1e-18) return 0.0;
    return std::acos(clampD((ax * bx + ay * by + az * bz) / (la * lb), -1.0, 1.0));
}

void bezInto(const CubicEdge& c, f64 t, f64 out[3]) {
    const auto p = cubicEdgePoint(c, t);
    out[0] = p.x; out[1] = p.y; out[2] = p.z;
}

Vec3d rmfDirection(const CubicEdge& edge, f64 t) {
    const auto tangent = spline_sampling::cubicTangent(edge.cp, t);
    const f64 len = length(tangent);
    return len > 1e-30 ? tangent * (1.0 / len) : Vec3d{};
}

CubicEdge normalizedEdge(const std::array<Vec3d, 4>& c) {
    const f64 h0 = vlen(vsub(c[1], c[0]));
    const f64 h1 = vlen(vsub(c[3], c[2]));
    const f64 ch = vlen(vsub(c[3], c[0]));
    if (ch > 1e-12 && h0 <= 1e-12 * ch && h1 <= 1e-12 * ch) {
        return {c[0], vmix(c[0], c[3], 1.0 / 3.0), vmix(c[0], c[3], 2.0 / 3.0), c[3]};
    }
    return {c};
}

bool translatedPair(const auto& edge, const auto& norm) {
    for (size_t i = 0; i < 2; ++i) {
        const auto& a = edge(i);
        const auto& b = edge(i + 2);
        const Vec3d d = vsub(b[3], a[0]);
        const f64 scale = std::max({norm(d), norm(vsub(a[3], a[0])), 1e-30});
        for (int k = 0; k < 4; ++k) {
            if (norm(vsub(vsub(b[3 - k], a[k]), d)) > 1e-12 * scale) return false;
        }
    }
    return true;
}

bool ruledPair(const auto& edge, const auto& norm, auto& base, std::array<f64, 4>& weights) {
    const auto line = [&](const std::array<Vec3d, 4>& e, std::array<f64, 4>& w) {
        const Vec3d d = vsub(e[3], e[0]);
        const f64 l2 = vdot(d, d);
        if (!(l2 > 1e-24)) return false;
        for (int k = 0; k < 4; ++k) w[k] = vdot(vsub(e[k], e[0]), d) / l2;
        if (w[1] < -1e-12 || w[2] > 1.0 + 1e-12 || w[2] < w[1]) return false;
        const f64 tol = 1e-10 * std::sqrt(l2);
        for (int k = 0; k < 4; ++k) {
            if (norm(vsub(vsub(e[k], e[0]), vmul(d, w[k]))) > tol) return false;
        }
        return true;
    };
    for (u8 i = 0; i < 2; ++i) {
        std::array<f64, 4> a{}, b{};
        const auto& other = edge((i + 3u) % 4u);
        if (!line(edge(i + 1u), a) || !line({other[3], other[2], other[1], other[0]}, b)) continue;
        if (std::equal(a.begin(), a.end(), b.begin(), [](f64 x, f64 y) { return std::abs(x - y) < 1e-10; })) {
            weights = a;
            base = i;
            return true;
        }
    }
    return false;
}

bool isCanonicalOrder(const CubicEdge& c) {
    for (int k = 0; k < 3; ++k) {
        const f64 a = vcomp(c.cp[0], k);
        const f64 b = vcomp(c.cp[3], k);
        if (a != b) return a < b;
    }
    for (int k = 0; k < 3; ++k) {
        const f64 a = vcomp(c.cp[1], k);
        const f64 b = vcomp(c.cp[2], k);
        if (a != b) return a < b;
    }
    return true;
}

SlerpPrep makeSlerpPrep(const Vec3d& aIn, const Vec3d& bIn, const Vec3d* fallback) {
    SlerpPrep p{};
    p.a = vunit(aIn);
    p.b = vunit(bIn);
    const f64 dp = clampD(vdot(p.a, p.b), -1.0, 1.0);
    if (dp > 0.9999999) {
        p.mode = 0u;
        return p;
    }
    if (dp < -0.999999) {
        Vec3d ax = fallback ? vperp(*fallback, p.a) : Vec3d{0.0, 0.0, 0.0};
        if (vlen(ax) < 1e-9) {
            ax = vcross(p.a, std::abs(p.a.x) < 0.8 ? Vec3d{1.0, 0.0, 0.0} : Vec3d{0.0, 1.0, 0.0});
        }
        p.mode = 2u;
        p.ang = kPi;
        p.fallbackAxis = vunit(ax);
        return p;
    }
    p.mode = 1u;
    p.ang = std::acos(dp);
    p.invSin = 1.0 / std::sin(p.ang);
    return p;
}

void slerpInto(const SlerpPrep& p, f64 t, f64 out[3]) {
    if (p.mode == 1u) {
        const f64 w0 = std::sin((1.0 - t) * p.ang) * p.invSin;
        const f64 w1 = std::sin(t * p.ang) * p.invSin;
        out[0] = p.a.x * w0 + p.b.x * w1;
        out[1] = p.a.y * w0 + p.b.y * w1;
        out[2] = p.a.z * w0 + p.b.z * w1;
        return;
    }
    if (p.mode == 0u) {
        const f64 x = p.a.x + (p.b.x - p.a.x) * t;
        const f64 y = p.a.y + (p.b.y - p.a.y) * t;
        const f64 z = p.a.z + (p.b.z - p.a.z) * t;
        const f64 l = std::sqrt(x * x + y * y + z * z);
        if (l > 1e-30) {
            const f64 inv = 1.0 / l;
            out[0] = x * inv; out[1] = y * inv; out[2] = z * inv;
        } else {
            out[0] = out[1] = out[2] = 0.0;
        }
        return;
    }
    const f64 c = std::cos(kPi * t);
    const f64 s = std::sin(kPi * t);
    out[0] = p.a.x * c + p.fallbackAxis.x * s;
    out[1] = p.a.y * c + p.fallbackAxis.y * s;
    out[2] = p.a.z * c + p.fallbackAxis.z * s;
}

void angularScalar(f64 ax, f64 ay, f64 az, f64 bx, f64 by, f64 bz, f64 t, f64 out[3]) {
    const f64 la = std::sqrt(ax * ax + ay * ay + az * az);
    const f64 lb = std::sqrt(bx * bx + by * by + bz * bz);
    if (la > 1e-30) { ax /= la; ay /= la; az /= la; }
    if (lb > 1e-30) { bx /= lb; by /= lb; bz /= lb; }
    const f64 dp = clampD(ax * bx + ay * by + az * bz, -1.0, 1.0);
    if (dp > 0.9999999) {
        const f64 x = ax + (bx - ax) * t;
        const f64 y = ay + (by - ay) * t;
        const f64 z = az + (bz - az) * t;
        const f64 l = std::sqrt(x * x + y * y + z * z);
        const f64 d = l != 0.0 ? l : 1.0;
        out[0] = x / d; out[1] = y / d; out[2] = z / d;
        return;
    }
    if (dp < -0.999999) {
        f64 fx, fy, fz;
        if (std::abs(ax) < 0.8) { fx = 0.0; fy = az; fz = -ay; }
        else { fx = -az; fy = 0.0; fz = ax; }
        f64 fl = std::sqrt(fx * fx + fy * fy + fz * fz);
        if (fl == 0.0) fl = 1.0;
        fx /= fl; fy /= fl; fz /= fl;
        const f64 c = std::cos(kPi * t);
        const f64 s = std::sin(kPi * t);
        out[0] = ax * c + fx * s;
        out[1] = ay * c + fy * s;
        out[2] = az * c + fz * s;
        return;
    }
    const f64 ang = std::acos(dp);
    const f64 inv = 1.0 / std::sin(ang);
    const f64 w0 = std::sin((1.0 - t) * ang) * inv;
    const f64 w1 = std::sin(t * ang) * inv;
    out[0] = ax * w0 + bx * w1;
    out[1] = ay * w0 + by * w1;
    out[2] = az * w0 + bz * w1;
}

inline f64 idealSpeedScalar(f64 cx, f64 cy, f64 cz, f64 dx, f64 dy, f64 dz) {
    const f64 L = std::sqrt(cx * cx + cy * cy + cz * cz);
    if (L < 1e-15) return 0.0;
    f64 dp = (dx * cx + dy * cy + dz * cz) / L;
    if (dp < 0.0) dp = 0.0;
    else if (dp > 1.0) dp = 1.0;
    return (2.0 * L) / (1.0 + dp);
}

inline f64 idealArcSpeed(const Vec3d& cVec, const Vec3d& dUnit) {
    return idealSpeedScalar(cVec.x, cVec.y, cVec.z, dUnit.x, dUnit.y, dUnit.z);
}

inline void hermiteRib(const f64 rib[12], f64 s, f64 out[3]) {
    const f64 s2 = s * s;
    const f64 s3 = s2 * s;
    const f64 h00 = 2.0 * s3 - 3.0 * s2 + 1.0;
    const f64 h10 = s3 - 2.0 * s2 + s;
    const f64 h01 = -2.0 * s3 + 3.0 * s2;
    const f64 h11 = s3 - s2;
    out[0] = h00 * rib[0] + h10 * rib[6] + h01 * rib[3] + h11 * rib[9];
    out[1] = h00 * rib[1] + h10 * rib[7] + h01 * rib[4] + h11 * rib[10];
    out[2] = h00 * rib[2] + h10 * rib[8] + h01 * rib[5] + h11 * rib[11];
}

EdgeRMF buildEdgeRMF(const CubicEdge& rawCurve, u32 N) {
    EdgeRMF out;
    out.rawCurve = rawCurve;
    out.steps = N;
    out.flipped = !isCanonicalOrder(rawCurve);
    CubicEdge c = rawCurve;
    if (out.flipped) std::reverse(c.cp.begin(), c.cp.end());

    std::vector<f64> pts(3 * (N + 1));
    std::vector<f64> T(3 * (N + 1));
    out.R.assign(3 * (N + 1), 0.0);
    out.cum.assign(N + 1, 0.0);

    for (u32 i = 0; i <= N; ++i) {
        const f64 u = static_cast<f64>(i) / static_cast<f64>(N);
        const size_t o = 3u * i;
        bezInto(c, u, pts.data() + o);
        const auto dir = rmfDirection(c, u);
        T[o] = dir.x; T[o + 1] = dir.y; T[o + 2] = dir.z;
        if (i > 0u) {
            const f64 dx = pts[o] - pts[o - 3];
            const f64 dy = pts[o + 1] - pts[o - 2];
            const f64 dz = pts[o + 2] - pts[o - 1];
            out.cum[i] = out.cum[i - 1] + std::sqrt(dx * dx + dy * dy + dz * dz);
        }
    }
    const f64 totalLen = out.cum[N] != 0.0 ? out.cum[N] : 1.0;
    const f64 invTotal = 1.0 / totalLen;
    out.totalLen = totalLen;
    for (u32 i = 0; i <= N; ++i) out.cum[i] *= invTotal;

    const f64 t0x = T[0], t0y = T[1], t0z = T[2];
    f64 r0x, r0y, r0z;
    if (std::abs(t0x) < 0.8) {
        r0x = 1.0 - t0x * t0x; r0y = -t0y * t0x; r0z = -t0z * t0x;
    } else {
        r0x = -t0x * t0y; r0y = 1.0 - t0y * t0y; r0z = -t0z * t0y;
    }
    f64 r0l = std::sqrt(r0x * r0x + r0y * r0y + r0z * r0z);
    if (r0l == 0.0) r0l = 1.0;
    out.R[0] = r0x / r0l; out.R[1] = r0y / r0l; out.R[2] = r0z / r0l;

    for (u32 i = 0; i < N; ++i) {
        const size_t o = 3u * i;
        const size_t n = o + 3u;
        const f64 v1x = pts[n] - pts[o];
        const f64 v1y = pts[n + 1] - pts[o + 1];
        const f64 v1z = pts[n + 2] - pts[o + 2];
        const f64 c1 = v1x * v1x + v1y * v1y + v1z * v1z;
        f64 rLx = out.R[o], rLy = out.R[o + 1], rLz = out.R[o + 2];
        f64 tLx = T[o], tLy = T[o + 1], tLz = T[o + 2];
        if (c1 > 1e-28) {
            const f64 s1 = 2.0 / c1;
            const f64 dr = s1 * (v1x * rLx + v1y * rLy + v1z * rLz);
            const f64 dt = s1 * (v1x * tLx + v1y * tLy + v1z * tLz);
            rLx -= v1x * dr; rLy -= v1y * dr; rLz -= v1z * dr;
            tLx -= v1x * dt; tLy -= v1y * dt; tLz -= v1z * dt;
        }
        const f64 v2x = T[n] - tLx;
        const f64 v2y = T[n + 1] - tLy;
        const f64 v2z = T[n + 2] - tLz;
        const f64 c2 = v2x * v2x + v2y * v2y + v2z * v2z;
        f64 rNx = rLx, rNy = rLy, rNz = rLz;
        if (c2 > 1e-28) {
            const f64 s2 = 2.0 * (v2x * rLx + v2y * rLy + v2z * rLz) / c2;
            rNx -= v2x * s2; rNy -= v2y * s2; rNz -= v2z * s2;
        }
        const f64 tnx = T[n], tny = T[n + 1], tnz = T[n + 2];
        const f64 dp = rNx * tnx + rNy * tny + rNz * tnz;
        rNx -= tnx * dp; rNy -= tny * dp; rNz -= tnz * dp;
        const f64 rl = std::sqrt(rNx * rNx + rNy * rNy + rNz * rNz);
        if (rl > 1e-30) {
            const f64 inv = 1.0 / rl;
            out.R[n] = rNx * inv; out.R[n + 1] = rNy * inv; out.R[n + 2] = rNz * inv;
        } else {
            out.R[n] = out.R[n + 1] = out.R[n + 2] = 0.0;
        }
    }
    return out;
}

EdgeCrossField buildCrossDir(const CubicEdge& curve,
                             const Vec3d& d0Dir,
                             const Vec3d& d1Dir,
                             const Vec3d& fallbackInward,
                             bool allowWorld,
                             u32 rmfN) {
    EdgeCrossField cf{};
    cf.rmf = buildEdgeRMF(curve, rmfN);

    f64 q0[10], q1[10];
    cf.rmf.queryInto(0.0, q0);
    cf.rmf.queryInto(1.0, q1);
    const Vec3d f0t{q0[0], q0[1], q0[2]}, f0r{q0[3], q0[4], q0[5]}, f0s{q0[6], q0[7], q0[8]};
    const Vec3d f1t{q1[0], q1[1], q1[2]}, f1r{q1[3], q1[4], q1[5]}, f1s{q1[6], q1[7], q1[8]};

    cf.g0 = std::acos(clampD(vdot(d0Dir, f0t), -1.0, 1.0));
    cf.g1 = std::acos(clampD(vdot(d1Dir, f1t), -1.0, 1.0));
    const Vec3d n0pRaw = vperp(d0Dir, f0t);
    const Vec3d n1pRaw = vperp(d1Dir, f1t);
    const f64 l0 = vlen(n0pRaw);
    const f64 l1 = vlen(n1pRaw);

    if (l0 > 1e-6 && l1 > 1e-6) {
        const Vec3d n0p = vmul(n0pRaw, 1.0 / l0);
        const Vec3d n1p = vmul(n1pRaw, 1.0 / l1);
        cf.phi0 = std::atan2(vdot(n0p, f0s), vdot(n0p, f0r));
        cf.dPhi = std::atan2(vdot(n1p, f1s), vdot(n1p, f1r)) - cf.phi0;
        while (cf.dPhi > kPi) cf.dPhi -= kTwoPi;
        while (cf.dPhi <= -kPi) cf.dPhi += kTwoPi;
    } else if (l0 > 1e-6) {
        const Vec3d n0p = vmul(n0pRaw, 1.0 / l0);
        cf.phi0 = std::atan2(vdot(n0p, f0s), vdot(n0p, f0r));
    } else if (l1 > 1e-6) {
        const Vec3d n1p = vmul(n1pRaw, 1.0 / l1);
        cf.phi0 = std::atan2(vdot(n1p, f1s), vdot(n1p, f1r));
    } else {
        f64 qm[10];
        cf.rmf.queryInto(0.5, qm);
        const Vec3d fmt{qm[0], qm[1], qm[2]}, fmr{qm[3], qm[4], qm[5]}, fms{qm[6], qm[7], qm[8]};
        Vec3d hint = vperp(vsub(vmix(curve.cp[0], curve.cp[3], 0.5), cubicEdgePoint(curve, 0.5)), fmt);
        if (vlen(hint) < 1e-9) hint = vperp(fallbackInward, fmt);
        if (vlen(hint) > 1e-9) {
            hint = vunit(hint);
            cf.phi0 = std::atan2(vdot(hint, fms), vdot(hint, fmr));
        }
    }

    if (allowWorld && l0 > 1e-6 && l1 > 1e-6) {
        const Vec3d d0B1 = vadd(
            vmul(f1t, std::cos(cf.g0)),
            vmul(vadd(vmul(f1r, std::cos(cf.phi0)), vmul(f1s, std::sin(cf.phi0))), std::sin(cf.g0)));
        const f64 eW = std::acos(clampD(vdot(d0Dir, d1Dir), -1.0, 1.0));
        const f64 eB = std::acos(clampD(vdot(d0B1, d1Dir), -1.0, 1.0));
        if (eB > 1e-6 && eW < 0.35 && eW < 0.45 * eB) {
            cf.wSlerp = makeSlerpPrep(d0Dir, d1Dir, nullptr);
            f64 qTmp[10], wTmp[3];
            f64 minWorldSin = 1.0;
            for (int i = 1; i < 16; ++i) {
                cf.rmf.queryInto(static_cast<f64>(i) / 16.0, qTmp);
                slerpInto(cf.wSlerp, qTmp[9], wTmp);
                const f64 cx = wTmp[1] * qTmp[2] - wTmp[2] * qTmp[1];
                const f64 cy = wTmp[2] * qTmp[0] - wTmp[0] * qTmp[2];
                const f64 cz = wTmp[0] * qTmp[1] - wTmp[1] * qTmp[0];
                const f64 sn = std::hypot(cx, cy, cz);
                if (sn < minWorldSin) minWorldSin = sn;
            }
            if (minWorldSin > 0.15) {
                const f64 ratio = eW / (eB + 1e-12);
                cf.wWorld = (1.0 - s5((ratio - 0.15) / 0.30)) *
                            (1.0 - s5((eW - 0.12) / 0.23)) *
                            s5((minWorldSin - 0.15) / 0.25);
            }
        }
    }

    const f64 s0 = std::sin(cf.g0);
    const f64 s1 = std::sin(cf.g1);
    cf.useCot = (s0 >= 1e-6 && s1 >= 1e-6);
    cf.c0s1 = std::cos(cf.g0) * s1;
    cf.c1s0 = std::cos(cf.g1) * s0;
    cf.s01 = s0 * s1;
    return cf;
}

void lagrange5Into(const std::array<f64, 15>& flat, f64 s, f64 out[3]) {
    const f64 x = 4.0 * s;
    const f64 w0 = (x - 1.0) * (x - 2.0) * (x - 3.0) * (x - 4.0) / 24.0;
    const f64 w1 = -x * (x - 2.0) * (x - 3.0) * (x - 4.0) / 6.0;
    const f64 w2 = x * (x - 1.0) * (x - 3.0) * (x - 4.0) / 4.0;
    const f64 w3 = -x * (x - 1.0) * (x - 2.0) * (x - 4.0) / 6.0;
    const f64 w4 = x * (x - 1.0) * (x - 2.0) * (x - 3.0) / 24.0;
    out[0] = w0 * flat[0] + w1 * flat[3] + w2 * flat[6] + w3 * flat[9] + w4 * flat[12];
    out[1] = w0 * flat[1] + w1 * flat[4] + w2 * flat[7] + w3 * flat[10] + w4 * flat[13];
    out[2] = w0 * flat[2] + w1 * flat[5] + w2 * flat[8] + w3 * flat[11] + w4 * flat[14];
}

// =============================================================================
// SurfaceBuilder helpers
// =============================================================================

f64 triNormalArr(const f64* pos, u32 a, u32 b, u32 c, f64 out[3]) {
    const f64 ax = pos[3 * a], ay = pos[3 * a + 1], az = pos[3 * a + 2];
    const f64 ux = pos[3 * b] - ax, uy = pos[3 * b + 1] - ay, uz = pos[3 * b + 2] - az;
    const f64 vx = pos[3 * c] - ax, vy = pos[3 * c + 1] - ay, vz = pos[3 * c + 2] - az;
    const f64 nx = uy * vz - uz * vy;
    const f64 ny = uz * vx - ux * vz;
    const f64 nz = ux * vy - uy * vx;
    const f64 l = std::sqrt(nx * nx + ny * ny + nz * nz);
    if (l > 1e-24) {
        const f64 inv = 1.0 / l;
        out[0] = nx * inv; out[1] = ny * inv; out[2] = nz * inv;
        return l;
    }
    out[0] = out[1] = out[2] = 0.0;
    return 0.0;
}

f64 minTriSin(const f64* pos, u32 a, u32 b, u32 c) {
    const f64 ax = pos[3 * a], ay = pos[3 * a + 1], az = pos[3 * a + 2];
    const f64 bx = pos[3 * b], by = pos[3 * b + 1], bz = pos[3 * b + 2];
    const f64 cx = pos[3 * c], cy = pos[3 * c + 1], cz = pos[3 * c + 2];
    const f64 ux = bx - ax, uy = by - ay, uz = bz - az;
    const f64 vx = cx - ax, vy = cy - ay, vz = cz - az;
    const f64 wx = cx - bx, wy = cy - by, wz = cz - bz;
    const f64 la = std::sqrt(ux * ux + uy * uy + uz * uz);
    const f64 lb = std::sqrt(vx * vx + vy * vy + vz * vz);
    const f64 lc = std::sqrt(wx * wx + wy * wy + wz * wz);
    if (la < 1e-15 || lb < 1e-15 || lc < 1e-15) return 0.0;
    const f64 nx = uy * vz - uz * vy;
    const f64 ny = uz * vx - ux * vz;
    const f64 nz = ux * vy - uy * vx;
    const f64 a2 = std::sqrt(nx * nx + ny * ny + nz * nz);
    return std::min({a2 / (la * lb), a2 / (la * lc), a2 / (lb * lc)});
}

u32 optimizeInteriorFlips(const f64* pos, const f64* uv, std::vector<u32>& indices, u32 boundaryCount, int maxPasses = 4) {
    if (indices.size() < 6) return 0u;
    const size_t numH = indices.size();
    const size_t numT = numH / 3u;
    auto isBnd = [&](u32 u, u32 v) -> bool {
        if (u >= boundaryCount || v >= boundaryCount) return false;
        const u32 diff = u > v ? u - v : v - u;
        return diff == 1u || (u == 0u && v + 1u == boundaryCount) || (v == 0u && u + 1u == boundaryCount);
    };
    auto opp = geometry::edgeMates(indices);
    std::vector<f64> triN(3u * numT, 0.0);
    std::vector<f64> triA(numT, 0.0);
    std::vector<f64> triS(numT, 0.0);
    auto updateTri = [&](size_t tr) {
        const size_t o = 3u * tr;
        const u32 a = indices[o], b = indices[o + 1], c = indices[o + 2];
        const f64 ax = pos[3 * a], ay = pos[3 * a + 1], az = pos[3 * a + 2];
        const f64 bx = pos[3 * b], by = pos[3 * b + 1], bz = pos[3 * b + 2];
        const f64 cx = pos[3 * c], cy = pos[3 * c + 1], cz = pos[3 * c + 2];
        const f64 ux = bx - ax, uy = by - ay, uz = bz - az;
        const f64 vx = cx - ax, vy = cy - ay, vz = cz - az;
        const f64 wx = cx - bx, wy = cy - by, wz = cz - bz;
        const f64 nx = uy * vz - uz * vy;
        const f64 ny = uz * vx - ux * vz;
        const f64 nz = ux * vy - uy * vx;
        const f64 l = std::sqrt(nx * nx + ny * ny + nz * nz);
        triA[tr] = l;
        if (l > 1e-24) {
            const f64 inv = 1.0 / l;
            triN[o] = nx * inv; triN[o + 1] = ny * inv; triN[o + 2] = nz * inv;
        } else {
            triN[o] = triN[o + 1] = triN[o + 2] = 0.0;
        }
        const f64 la = std::sqrt(ux * ux + uy * uy + uz * uz);
        const f64 lb = std::sqrt(vx * vx + vy * vy + vz * vz);
        const f64 lc = std::sqrt(wx * wx + wy * wy + wz * wz);
        triS[tr] = (la < 1e-15 || lb < 1e-15 || lc < 1e-15) ? 0.0 : std::min({l / (la * lb), l / (la * lc), l / (lb * lc)});
    };
    for (size_t tr = 0; tr < numT; ++tr) updateTri(tr);

    auto uvCross = [&](u32 a, u32 b, u32 c) -> f64 {
        return (uv[2 * b] - uv[2 * a]) * (uv[2 * c + 1] - uv[2 * a + 1]) -
               (uv[2 * b + 1] - uv[2 * a + 1]) * (uv[2 * c] - uv[2 * a]);
    };
    auto nbDot = [&](u32 oh, f64 nx, f64 ny, f64 nz) -> f64 {
        if (oh >= numH) return 1.0;
        const size_t tr = static_cast<size_t>(oh) / 3u;
        if (triA[tr] <= 1e-24) return 1.0;
        const size_t o = 3u * tr;
        return nx * triN[o] + ny * triN[o + 1] + nz * triN[o + 2];
    };

    f64 m1[3], m2[3];
    u32 flips = 0u;
    for (int pass = 0; pass < maxPasses; ++pass) {
        u32 pf = 0u;
        for (size_t h = 0; h < numH; ++h) {
            const u32 oh = opp[h];
            if (oh >= numH || oh < h) continue;
            const size_t t0 = h / 3u, k0 = h % 3u;
            const size_t t1 = static_cast<size_t>(oh) / 3u, k1 = static_cast<size_t>(oh) % 3u;
            const u32 a = indices[t0 * 3u + k0];
            const u32 b = indices[t0 * 3u + (k0 + 1u) % 3u];
            const u32 c = indices[t0 * 3u + (k0 + 2u) % 3u];
            const u32 d = indices[t1 * 3u + (k1 + 2u) % 3u];
            if (a == d || b == c || c == d || isBnd(a, b)) continue;
            if (!(uvCross(a, b, c) > 0.0 && uvCross(b, a, d) > 0.0 &&
                  uvCross(a, d, c) > 1e-14 && uvCross(d, b, c) > 1e-14)) {
                continue;
            }
            const f64 b0 = triNormalArr(pos, a, d, c, m1);
            const f64 b1 = triNormalArr(pos, d, b, c, m2);
            if (b0 <= 1e-15 || b1 <= 1e-15) continue;
            const f64 n1x = triN[3 * t0], n1y = triN[3 * t0 + 1], n1z = triN[3 * t0 + 2];
            const f64 n2x = triN[3 * t1], n2y = triN[3 * t1 + 1], n2z = triN[3 * t1 + 2];
            const f64 m1x = m1[0], m1y = m1[1], m1z = m1[2];
            const f64 m2x = m2[0], m2y = m2[1], m2z = m2[2];
            const size_t h01 = t0 * 3u + (k0 + 1u) % 3u;
            const size_t h02 = t0 * 3u + (k0 + 2u) % 3u;
            const size_t h11 = t1 * 3u + (k1 + 1u) % 3u;
            const size_t h12 = t1 * 3u + (k1 + 2u) % 3u;
            const u32 o01 = opp[h01], o02 = opp[h02], o11 = opp[h11], o12 = opp[h12];
            const f64 oldCos = (triA[t0] > 1e-24 && triA[t1] > 1e-24) ? (n1x * n2x + n1y * n2y + n1z * n2z) : -1.0;
            const f64 newCos = m1x * m2x + m1y * m2y + m1z * m2z;
            const f64 oldMinCos = std::min({oldCos, nbDot(o01, n1x, n1y, n1z), nbDot(o02, n1x, n1y, n1z),
                                            nbDot(o11, n2x, n2y, n2z), nbDot(o12, n2x, n2y, n2z)});
            const f64 newMinCos = std::min({newCos, nbDot(o11, m1x, m1y, m1z), nbDot(o02, m1x, m1y, m1z),
                                            nbDot(o12, m2x, m2y, m2z), nbDot(o01, m2x, m2y, m2z)});
            const f64 oldSin = std::min(triS[t0], triS[t1]);
            const f64 newSin = std::min(minTriSin(pos, a, d, c), minTriSin(pos, d, b, c));
            const bool doFlip =
                (newMinCos > oldMinCos + 0.004 && newSin >= oldSin * 0.45) ||
                (oldCos < 0.7 && newCos > oldCos + 0.05 && newSin >= oldSin * 0.5) ||
                (newSin > oldSin + 0.03 && newMinCos >= oldMinCos - 0.015) ||
                (newCos > oldCos + 0.005 && newMinCos >= oldMinCos - 0.002 && newSin >= oldSin - 0.02);
            if (!doFlip) continue;
            indices[t0 * 3u] = a; indices[t0 * 3u + 1u] = d; indices[t0 * 3u + 2u] = c;
            indices[t1 * 3u] = d; indices[t1 * 3u + 1u] = b; indices[t1 * 3u + 2u] = c;
            opp[t0 * 3u] = o11; if (o11 < numH) opp[o11] = static_cast<u32>(t0 * 3u);
            opp[t0 * 3u + 1u] = static_cast<u32>(t1 * 3u + 2u);
            opp[t1 * 3u + 2u] = static_cast<u32>(t0 * 3u + 1u);
            opp[t0 * 3u + 2u] = o02; if (o02 < numH) opp[o02] = static_cast<u32>(t0 * 3u + 2u);
            opp[t1 * 3u] = o12; if (o12 < numH) opp[o12] = static_cast<u32>(t1 * 3u);
            opp[t1 * 3u + 1u] = o01; if (o01 < numH) opp[o01] = static_cast<u32>(t1 * 3u + 1u);
            updateTri(t0);
            updateTri(t1);
            ++flips;
            ++pf;
        }
        if (pf == 0u) break;
    }
    return flips;
}

template <typename EmitFn>
void stitchStripParam(const u32* A, size_t nA, const f64* tA,
                      const u32* B, size_t nB, const f64* tB,
                      EmitFn&& emit) {
    if (nB == 1u) {
        const u32 c = B[0];
        for (size_t i = 0; i + 1 < nA; ++i) emit(A[i], A[i + 1], c);
        return;
    }
    if (nA == 1u) {
        const u32 c = A[0];
        for (size_t j = 0; j + 1 < nB; ++j) emit(c, B[j + 1], B[j]);
        return;
    }
    size_t i = 0, j = 0;
    while (i + 1 < nA || j + 1 < nB) {
        bool advA = false;
        if (i + 1 == nA) advA = false;
        else if (j + 1 == nB) advA = true;
        else advA = (tA[i] + tA[i + 1]) <= (tB[j] + tB[j + 1]);
        if (advA) {
            emit(A[i], A[i + 1], B[j]);
            ++i;
        } else {
            emit(A[i], B[j + 1], B[j]);
            ++j;
        }
    }
}

f64 sampleMonotone(const std::vector<f64>& arr, f64 f) {
    const f64 x = clampD(f, 0.0, 1.0) * static_cast<f64>(arr.size() - 1);
    const size_t i = std::min(arr.size() - 2, static_cast<size_t>(std::floor(x)));
    return arr[i] + (arr[i + 1] - arr[i]) * (x - static_cast<f64>(i));
}

std::vector<f64> distributeParams(const std::vector<f64>& cdf, u32 K,
                                  const std::vector<f64>* bndA,
                                  const std::vector<f64>* bndB) {
    std::vector<f64> out(K + 1u, 0.0);
    out[0] = 0.0;
    out[K] = 1.0;
    const size_t n = cdf.size() - 1u;
    const f64 total = cdf[n];
    for (u32 k = 1; k < K; ++k) {
        const f64 f = static_cast<f64>(k) / static_cast<f64>(K);
        f64 p = f;
        if (total > 1e-12) {
            const f64 target = f * total;
            size_t lo = 0, hi = n;
            while (hi - lo > 1) {
                const size_t m = (lo + hi) >> 1;
                if (cdf[m] <= target) lo = m;
                else hi = m;
            }
            const f64 d = cdf[hi] - cdf[lo];
            p = (static_cast<f64>(lo) + (d > 1e-15 ? (target - cdf[lo]) / d : 0.0)) / static_cast<f64>(n);
        }
        if (bndA && bndB) {
            p = 0.65 * p + 0.35 * 0.5 * (sampleMonotone(*bndA, f) + sampleMonotone(*bndB, f));
        }
        out[k] = p;
    }
    for (u32 k = 1; k < K; ++k) {
        if (out[k] <= out[k - 1] + 1e-9) {
            out[k] = out[k - 1] + (1.0 - out[k - 1]) / static_cast<f64>(K - k + 1u);
        }
    }
    return out;
}

struct RailPair {
    size_t iA = 0;
    size_t iB = 0;
};

std::vector<RailPair> pairRails(const std::vector<f64>& tA, const std::vector<f64>& tB) {
    const size_t cA = tA.size() - 1u;
    const size_t cB = tB.size() - 1u;
    std::vector<RailPair> pairs;
    if (cA == cB) {
        pairs.reserve(cA + 1u);
        for (size_t i = 0; i <= cA; ++i) pairs.push_back({i, i});
        return pairs;
    }
    pairs.push_back({0, 0});
    size_t i = 0, j = 0;
    while (i < cA || j < cB) {
        if (i == cA) {
            ++j;
            pairs.push_back({i, j});
        } else if (j == cB) {
            ++i;
            pairs.push_back({i, j});
        } else {
            const f64 nA = tA[i + 1], nB = tB[j + 1];
            const f64 step = std::min(nA - tA[i], nB - tB[j]);
            if (std::abs(nA - nB) <= 0.55 * step || (cA - i == cB - j)) {
                ++i; ++j;
                pairs.push_back({i, j});
            } else if (nA < nB) {
                ++i;
                pairs.push_back({i, j});
            } else {
                ++j;
                pairs.push_back({i, j});
            }
        }
    }
    return pairs;
}

bool isFlatConvex(const std::vector<CubicEdge>& edges) {
    if (edges.size() < 3) return false;
    const Vec3d p0 = edges[0].cp[0];
    f64 sc = 1.0;
    for (const auto& e : edges) sc = std::max(sc, vdist(e.cp[0], e.cp[3]));
    bool hasNrm = false;
    Vec3d nrm{};
    f64 nl = 0.0;
    for (size_t i = 1; i + 1 < edges.size() && !hasNrm; ++i) {
        const Vec3d a = vsub(edges[i].cp[0], p0);
        const Vec3d b = vsub(edges[i + 1].cp[0], p0);
        const Vec3d cr = vcross(a, b);
        const f64 l = vlen(cr);
        if (l > 1e-14) {
            nrm = cr;
            nl = l;
            hasNrm = true;
        }
    }
    if (!hasNrm) return false;
    for (const auto& e : edges) {
        const Vec3d d = vsub(e.cp[3], e.cp[0]);
        const f64 dl = vlen(d);
        auto checkPt = [&](const Vec3d& pt) -> bool {
            if (std::abs(vdot(nrm, vsub(pt, p0))) > 1e-12 * nl * sc) return false;
            if (vlen(vcross(d, vsub(pt, e.cp[0]))) > 1e-12 * dl * sc) return false;
            return true;
        };
        for (const auto& pt : e.cp) if (!checkPt(pt)) return false;
    }
    int sgn = 0;
    for (size_t i = 0; i < edges.size(); ++i) {
        const Vec3d a = edges[i].cp[0];
        const Vec3d b = edges[(i + 1) % edges.size()].cp[0];
        const Vec3d c = edges[(i + 2) % edges.size()].cp[0];
        const f64 v = vdot(nrm, vcross(vsub(b, a), vsub(c, b)));
        if (std::abs(v) < 1e-20) return false;
        const int sv = v > 0.0 ? 1 : -1;
        if (sgn != 0) {
            if (sv != sgn) return false;
        } else {
            sgn = sv;
        }
    }
    return true;
}

std::vector<Vec2d> builderDomain(u32 k) {
    if (k == 2u) return {{0.0, 0.0}, {1.0, 0.0}};
    if (k == 3u) return {{0.0, 0.0}, {1.0, 0.0}, {0.0, 1.0}};
    if (k == 4u) return {{0.0, 0.0}, {1.0, 0.0}, {1.0, 1.0}, {0.0, 1.0}};
    std::vector<Vec2d> d(k);
    for (u32 i = 0; i < k; ++i) {
        const f64 ang = -kPi / 2.0 + kTwoPi * static_cast<f64>(i) / static_cast<f64>(k);
        d[i] = {std::cos(ang), std::sin(ang)};
    }
    return d;
}

// =============================================================================
// buildSplineCell helpers
// =============================================================================

inline bool segmentControlPoints(const SplineCageData& cage, u32 segIdx, std::array<Vec3d, 4>& outCp) {
    if (segIdx >= cage.segments.size()) return false;
    const auto& s = cage.segments[segIdx];
    if (s.a >= cage.vertices.size() || s.b >= cage.vertices.size()) return false;
    const Vec3d& pa = cage.vertices[s.a].pos;
    const Vec3d& pb = cage.vertices[s.b].pos;
    outCp = {pa, vadd(pa, s.ha), vadd(pb, s.hb), pb};
    return true;
}

bool orientSurface(const f64* positions, u32 vertCount, u32* indices, u32 triCount,
                   bool closed, OrientSurfaceReport& outReport, std::string* outError) {
    outReport = {};
    if (triCount == 0u || vertCount == 0u || !positions || !indices) {
        if (outError) *outError = "Assembled surface is not conforming";
        return false;
    }

    const f64 ox = static_cast<f64>(positions[0]);
    const f64 oy = static_cast<f64>(positions[1]);
    const f64 oz = static_cast<f64>(positions[2]);

    std::vector<u32> parent(triCount);
    for (u32 i = 0; i < triCount; ++i) parent[i] = i;
    auto findRoot = [&](u32 x) -> u32 {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    };

    std::unordered_map<u64, i64> edgeMap;
    edgeMap.reserve(static_cast<size_t>(triCount) * 2u);
    std::vector<f64> faceVol(triCount, 0.0);

    u32 boundaryEdges = 0u;
    u32 nonManifoldEdges = 0u;
    u32 windingErrors = 0u;
    u32 degenerate = 0u;

    for (u32 n = 0; n < triCount; ++n) {
        const size_t s = static_cast<size_t>(n) * 3u;
        const u32 i0 = indices[s];
        const u32 i1 = indices[s + 1];
        const u32 i2 = indices[s + 2];
        const f64 gx = static_cast<f64>(positions[3u * i0]);
        const f64 gy = static_cast<f64>(positions[3u * i0 + 1u]);
        const f64 gz = static_cast<f64>(positions[3u * i0 + 2u]);
        const f64 vx = static_cast<f64>(positions[3u * i1]);
        const f64 vy = static_cast<f64>(positions[3u * i1 + 1u]);
        const f64 vz = static_cast<f64>(positions[3u * i1 + 2u]);
        const f64 wx = static_cast<f64>(positions[3u * i2]);
        const f64 wy = static_cast<f64>(positions[3u * i2 + 1u]);
        const f64 wz = static_cast<f64>(positions[3u * i2 + 2u]);
        const f64 kx = vx - gx, ky = vy - gy, kz = vz - gz;
        const f64 ex = wx - gx, ey = wy - gy, ez = wz - gz;
        if (std::hypot(ky * ez - kz * ey, kz * ex - kx * ez, kx * ey - ky * ex) < 1e-16) {
            ++degenerate;
        }
        const f64 ax = gx - ox, ay = gy - oy, az = gz - oz;
        const f64 bx = vx - ox, by = vy - oy, bz = vz - oz;
        const f64 cx = wx - ox, cy = wy - oy, cz = wz - oz;
        faceVol[n] = (ax * (by * cz - bz * cy) + ay * (bz * cx - bx * cz) + az * (bx * cy - by * cx)) / 6.0;

        for (u32 e = 0; e < 3u; ++e) {
            const u32 u = indices[s + e];
            const u32 v = indices[s + (e + 1u) % 3u];
            const u64 key = static_cast<u64>(std::min(u, v)) * static_cast<u64>(vertCount) + static_cast<u64>(std::max(u, v));
            auto it = edgeMap.find(key);
            if (it == edgeMap.end()) {
                edgeMap.emplace(key, static_cast<i64>(s + e));
                ++boundaryEdges;
            } else if (it->second < 0) {
                ++nonManifoldEdges;
            } else {
                --boundaryEdges;
                const size_t prevSlot = static_cast<size_t>(it->second);
                it->second = -1;
                if (indices[prevSlot] == u) ++windingErrors;
                const u32 ra = findRoot(n);
                const u32 rb = findRoot(static_cast<u32>(prevSlot / 3u));
                if (ra != rb) parent[rb] = ra;
            }
        }
    }

    if (degenerate || nonManifoldEdges || windingErrors || (closed && boundaryEdges)) {
        if (outError) *outError = "Assembled surface is not conforming";
        return false;
    }

    struct Comp {
        std::vector<u32> faces;
        f64 volume = 0.0;
        f64 bmin[3] = {std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
        f64 bmax[3] = {-std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity()};
    };
    std::unordered_map<u32, size_t> rootToComp;
    std::vector<Comp> comps;
    for (u32 n = 0; n < triCount; ++n) {
        const u32 r = findRoot(n);
        auto it = rootToComp.find(r);
        size_t ci = 0;
        if (it == rootToComp.end()) {
            ci = comps.size();
            rootToComp.emplace(r, ci);
            Comp c;
            comps.push_back(std::move(c));
        } else {
            ci = it->second;
        }
        auto& comp = comps[ci];
        comp.faces.push_back(n);
        comp.volume += faceVol[n];
        for (u32 k = 0; k < 3u; ++k) {
            const size_t vo = static_cast<size_t>(indices[3u * n + k]) * 3u;
            for (int axis = 0; axis < 3; ++axis) {
                const f64 val = static_cast<f64>(positions[vo + axis]);
                comp.bmin[axis] = std::min(comp.bmin[axis], val);
                comp.bmax[axis] = std::max(comp.bmax[axis], val);
            }
        }
    }

    auto pointInsideComp = [&](const Comp& comp, const f64 pt[3]) -> bool {
        if (pt[0] < comp.bmin[0] || pt[0] > comp.bmax[0] ||
            pt[1] < comp.bmin[1] || pt[1] > comp.bmax[1] ||
            pt[2] < comp.bmin[2] || pt[2] > comp.bmax[2]) {
            return false;
        }
        const Vec3d dir{1.0, 0.371390676354, 0.173205080757};
        u32 hits = 0u;
        for (u32 f : comp.faces) {
            const size_t n0 = static_cast<size_t>(indices[3u * f]) * 3u;
            const size_t n1 = static_cast<size_t>(indices[3u * f + 1u]) * 3u;
            const size_t n2 = static_cast<size_t>(indices[3u * f + 2u]) * 3u;
            const Vec3d p0{static_cast<f64>(positions[n0]), static_cast<f64>(positions[n0 + 1]), static_cast<f64>(positions[n0 + 2])};
            const Vec3d h{static_cast<f64>(positions[n1]) - p0.x, static_cast<f64>(positions[n1 + 1]) - p0.y, static_cast<f64>(positions[n1 + 2]) - p0.z};
            const Vec3d e2{static_cast<f64>(positions[n2]) - p0.x, static_cast<f64>(positions[n2 + 1]) - p0.y, static_cast<f64>(positions[n2 + 2]) - p0.z};
            const Vec3d d = vcross(dir, e2);
            const f64 det = vdot(h, d);
            if (std::abs(det) < 1e-12) continue;
            const f64 invDet = 1.0 / det;
            const Vec3d g{pt[0] - p0.x, pt[1] - p0.y, pt[2] - p0.z};
            const f64 u = vdot(g, d) * invDet;
            if (u < 0.0 || u > 1.0) continue;
            const Vec3d q = vcross(g, h);
            const f64 v = vdot(dir, q) * invDet;
            if (v < 0.0 || u + v > 1.0) continue;
            if (vdot(e2, q) * invDet > 1e-9) ++hits;
        }
        return (hits & 1u) == 1u;
    };

    f64 totalVol = 0.0;
    for (size_t ci = 0; ci < comps.size(); ++ci) {
        auto& comp = comps[ci];
        u32 depth = 0u;
        if (closed && comps.size() > 1u) {
            const size_t vo = static_cast<size_t>(indices[3u * comp.faces[0]]) * 3u;
            const f64 pt[3] = {static_cast<f64>(positions[vo]), static_cast<f64>(positions[vo + 1]), static_cast<f64>(positions[vo + 2])};
            for (size_t cj = 0; cj < comps.size(); ++cj) {
                if (cj != ci && pointInsideComp(comps[cj], pt)) {
                    ++depth;
                }
            }
        }
        const int wantSign = (depth & 1u) ? -1 : 1;
        const int volSign = comp.volume > 0.0 ? 1 : (comp.volume < 0.0 ? -1 : 0);
        if (closed && volSign != wantSign) {
            for (u32 f : comp.faces) {
                std::swap(indices[3u * f + 1u], indices[3u * f + 2u]);
            }
            comp.volume = -comp.volume;
        }
        totalVol += comp.volume;
    }

    outReport.boundaryEdges = boundaryEdges;
    outReport.nonManifoldEdges = nonManifoldEdges;
    outReport.windingErrors = windingErrors;
    outReport.degenerate = degenerate;
    outReport.volume = totalVol;
    outReport.components = static_cast<u32>(comps.size());
    return true;
}

} // namespace

// =============================================================================
// Public CubicEdge utilities
// =============================================================================

Vec3d cubicEdgePoint(const CubicEdge& c, f64 t) {
    return spline_sampling::cubicPoint(c.cp.data(), t);
}

// =============================================================================
// EdgeRMF & EdgeCrossField
// =============================================================================

void EdgeRMF::queryInto(f64 t, f64 out[10]) const {
    t = c01(t);
    const f64 tc = flipped ? (1.0 - t) : t;
    const f64 x = tc * static_cast<f64>(steps);
    const u32 i = x >= static_cast<f64>(steps) ? (steps - 1u) : static_cast<u32>(x);
    const f64 a = x - static_cast<f64>(i);
    const size_t o0 = 3u * i;
    const size_t o1 = o0 + 3u;
    const f64 cf = cum[i] + (cum[i + 1] - cum[i]) * a;

    const auto dir = rmfDirection(rawCurve, t);
    const f64 tx = dir.x, ty = dir.y, tz = dir.z;
    out[0] = tx; out[1] = ty; out[2] = tz;
    f64 rx = R[o0] + (R[o1] - R[o0]) * a;
    f64 ry = R[o0 + 1] + (R[o1 + 1] - R[o0 + 1]) * a;
    f64 rz = R[o0 + 2] + (R[o1 + 2] - R[o0 + 2]) * a;
    const f64 dp = rx * tx + ry * ty + rz * tz;
    rx -= tx * dp; ry -= ty * dp; rz -= tz * dp;
    const f64 rl = std::sqrt(rx * rx + ry * ry + rz * rz);
    if (rl > 1e-30) {
        const f64 inv = 1.0 / rl;
        rx *= inv; ry *= inv; rz *= inv;
        out[3] = rx; out[4] = ry; out[5] = rz;
    } else {
        rx = ry = rz = out[3] = out[4] = out[5] = 0.0;
    }
    out[6] = ty * rz - tz * ry;
    out[7] = tz * rx - tx * rz;
    out[8] = tx * ry - ty * rx;
    out[9] = flipped ? (1.0 - cf) : cf;
}

void EdgeCrossField::evalDirInto(f64 t, f64 out[10]) const {
    f64 qBuf[10];
    rmf.queryInto(t, qBuf);
    const f64 tx = qBuf[0], ty = qBuf[1], tz = qBuf[2];
    const f64 rx = qBuf[3], ry = qBuf[4], rz = qBuf[5];
    const f64 sx = qBuf[6], sy = qBuf[7], sz = qBuf[8];
    const f64 f = qBuf[9];
    const f64 phi = phi0 + f * dPhi;
    const f64 cp = std::cos(phi), sp = std::sin(phi);
    const f64 rBx = rx * cp + sx * sp;
    const f64 rBy = ry * cp + sy * sp;
    const f64 rBz = rz * cp + sz * sp;
    f64 cg, sg;
    if (useCot) {
        const f64 num = (1.0 - f) * c0s1 + f * c1s0;
        f64 hyp = std::sqrt(num * num + s01 * s01);
        if (hyp == 0.0) hyp = 1.0;
        cg = num / hyp;
        sg = s01 / hyp;
    } else {
        const f64 g = g0 + f * (g1 - g0);
        cg = std::cos(g);
        sg = std::sin(g);
    }
    const f64 dBx = tx * cg + rBx * sg;
    const f64 dBy = ty * cg + rBy * sg;
    const f64 dBz = tz * cg + rBz * sg;
    out[6] = tx; out[7] = ty; out[8] = tz; out[9] = f;
    if (wWorld <= 1e-12) {
        out[0] = dBx; out[1] = dBy; out[2] = dBz;
        out[3] = rBx; out[4] = rBy; out[5] = rBz;
        return;
    }
    f64 w0[3];
    slerpInto(wSlerp, f, w0);
    const f64 dWx = w0[0], dWy = w0[1], dWz = w0[2];
    const f64 dpT = dWx * tx + dWy * ty + dWz * tz;
    f64 rWx = dWx - tx * dpT;
    f64 rWy = dWy - ty * dpT;
    f64 rWz = dWz - tz * dpT;
    const f64 rWl = std::sqrt(rWx * rWx + rWy * rWy + rWz * rWz);
    if (rWl > 1e-30) {
        const f64 inv = 1.0 / rWl;
        rWx *= inv; rWy *= inv; rWz *= inv;
    } else {
        rWx = rWy = rWz = 0.0;
    }
    if (wWorld >= 1.0 - 1e-12) {
        out[0] = dWx; out[1] = dWy; out[2] = dWz;
        out[3] = rWx; out[4] = rWy; out[5] = rWz;
        return;
    }
    f64 wR[3], wD[3];
    angularScalar(rBx, rBy, rBz, rWx, rWy, rWz, wWorld, wR);
    angularScalar(dBx, dBy, dBz, dWx, dWy, dWz, wWorld, wD);
    const f64 Rx = wR[0], Ry = wR[1], Rz = wR[2];
    const f64 dx = wD[0], dy = wD[1], dz = wD[2];
    const f64 dT = dx * tx + dy * ty + dz * tz;
    const f64 dR = std::max(0.0, dx * Rx + dy * Ry + dz * Rz);
    const f64 px = tx * dT + Rx * dR;
    const f64 py = ty * dT + Ry * dR;
    const f64 pz = tz * dT + Rz * dR;
    const f64 pl = std::sqrt(px * px + py * py + pz * pz);
    if (pl > 1e-12) {
        const f64 inv = 1.0 / pl;
        out[0] = px * inv; out[1] = py * inv; out[2] = pz * inv;
    } else {
        out[0] = Rx; out[1] = Ry; out[2] = Rz;
    }
    out[3] = Rx; out[4] = Ry; out[5] = Rz;
}

// =============================================================================
// SurfacePatch
// =============================================================================

f64 SurfacePatch::mapArcToBez(u32 k, f64 u) const {
    if (k >= arcMaps.size() || arcMaps[k].empty()) return c01(u);
    const auto& s = arcMaps[k];
    u = c01(u);
    size_t lo = 0, hi = s.size() - 1;
    while (hi - lo > 1) {
        const size_t m = (lo + hi) >> 1;
        if (s[m].t <= u) lo = m;
        else hi = m;
    }
    const f64 dt = s[hi].t - s[lo].t;
    return s[lo].bezierT + (s[hi].bezierT - s[lo].bezierT) * (dt != 0.0 ? (u - s[lo].t) / dt : 0.0);
}

void SurfacePatch::quadRibbonInto(u32 sideA, u32 sideB, bool flipAxis, f64 p, f64 rib[12]) const {
    const f64 s = flipAxis ? (1.0 - c01(p)) : c01(p);
    const f64 tA0 = fastPatch ? mapArcToBez(sideA, s) : s;
    const f64 tB0 = fastPatch ? mapArcToBez(sideB, 1.0 - s) : 1.0 - s;
    bezInto(edges[sideA], tA0, rib);
    bezInto(edges[sideB], tB0, rib + 3);
    const f64 cx = rib[3] - rib[0], cy = rib[4] - rib[1], cz = rib[5] - rib[2];
    f64 fA[10], fB[10];
    sides[sideA].crossField.evalDirInto(tA0, fA);
    sides[sideB].crossField.evalDirInto(tB0, fB);
    const auto& tA = quadTaus[sideA];
    const auto& tB = quadTaus[sideB];
    const f64 mA = (tA[0] + fA[9] * (tA[1] - tA[0])) * idealSpeedScalar(cx, cy, cz, fA[0], fA[1], fA[2]);
    const f64 mB = (tB[0] + fB[9] * (tB[1] - tB[0])) * idealSpeedScalar(-cx, -cy, -cz, fB[0], fB[1], fB[2]);
    rib[6] = fA[0] * mA; rib[7] = fA[1] * mA; rib[8] = fA[2] * mA;
    rib[9] = -fB[0] * mB; rib[10] = -fB[1] * mB; rib[11] = -fB[2] * mB;
}

f64 SurfacePatch::triRibbonInto(u32 k, f64 sArc, f64 rib[12]) const {
    const auto& D = triData[k];
    const auto& S = sides[k];
    const f64 s = mapArcToBez(k, sArc);
    bezInto(edges[k], s, rib);
    rib[3] = D.oppV.x; rib[4] = D.oppV.y; rib[5] = D.oppV.z;
    const f64 cx = D.oppV.x - rib[0], cy = D.oppV.y - rib[1], cz = D.oppV.z - rib[2];
    f64 fA[10], vTmp[3];
    S.crossField.evalDirInto(s, fA);
    const f64 f = fA[9];
    const f64 mA = (D.tau0 + f * D.dtau) * idealSpeedScalar(cx, cy, cz, fA[0], fA[1], fA[2]);
    slerpInto(D.arrSlerp, f, vTmp);
    const f64 mB = (D.atau0 + f * D.datau) * idealSpeedScalar(-cx, -cy, -cz, -vTmp[0], -vTmp[1], -vTmp[2]);
    rib[6] = fA[0] * mA; rib[7] = fA[1] * mA; rib[8] = fA[2] * mA;
    rib[9] = vTmp[0] * mB; rib[10] = vTmp[1] * mB; rib[11] = vTmp[2] * mB;
    return s;
}

void SurfacePatch::digonRibbonInto(f64 u, f64 rib[12]) const {
    const f64 t0 = mapArcToBez(0u, u);
    const f64 t1 = mapArcToBez(1u, 1.0 - u);
    bezInto(edges[0], t0, rib);
    bezInto(edges[1], t1, rib + 3);
    const f64 cx = rib[3] - rib[0], cy = rib[4] - rib[1], cz = rib[5] - rib[2];
    f64 fA[10], fB[10];
    sides[0].crossField.evalDirInto(t0, fA);
    sides[1].crossField.evalDirInto(t1, fB);
    f64 cT = cx * fA[6] + cy * fA[7] + cz * fA[8];
    f64 cR = std::max(0.0, cx * fA[3] + cy * fA[4] + cz * fA[5]);
    f64 m = std::hypot(cT, cR);
    f64 d0x, d0y, d0z;
    if (m > 1e-12) {
        const f64 it = cT / m, ir = cR / m;
        d0x = fA[6] * it + fA[3] * ir;
        d0y = fA[7] * it + fA[4] * ir;
        d0z = fA[8] * it + fA[5] * ir;
    } else {
        d0x = fA[3]; d0y = fA[4]; d0z = fA[5];
    }
    cT = -(cx * fB[6] + cy * fB[7] + cz * fB[8]);
    cR = std::max(0.0, -(cx * fB[3] + cy * fB[4] + cz * fB[5]));
    m = std::hypot(cT, cR);
    f64 d1x, d1y, d1z;
    if (m > 1e-12) {
        const f64 it = cT / m, ir = cR / m;
        d1x = fB[6] * it + fB[3] * ir;
        d1y = fB[7] * it + fB[4] * ir;
        d1z = fB[8] * it + fB[5] * ir;
    } else {
        d1x = fB[3]; d1y = fB[4]; d1z = fB[5];
    }
    const f64 m0 = idealSpeedScalar(cx, cy, cz, d0x, d0y, d0z);
    const f64 m1 = idealSpeedScalar(-cx, -cy, -cz, d1x, d1y, d1z);
    rib[6] = d0x * m0; rib[7] = d0y * m0; rib[8] = d0z * m0;
    rib[9] = -d1x * m1; rib[10] = -d1y * m1; rib[11] = -d1z * m1;
}

void SurfacePatch::pentRibbonInto(u32 k, f64 sArc, f64 rib[12]) const {
    const auto& D = pentData[k];
    const auto& S = sides[k];
    const f64 u = c01(sArc);
    const f64 s = mapArcToBez(k, u);
    bezInto(edges[k], s, rib);
    lagrange5Into(D.ptsFlat, u, rib + 3);
    const f64 cx = rib[3] - rib[0], cy = rib[4] - rib[1], cz = rib[5] - rib[2];
    f64 fA[10], vTmp[3];
    S.crossField.evalDirInto(s, fA);
    const f64 f = fA[9];
    const f64 mA = (D.tau0 + f * D.dtau) * idealSpeedScalar(cx, cy, cz, fA[0], fA[1], fA[2]);
    lagrange5Into(D.dirsFlat, f, vTmp);
    const f64 al = std::hypot(vTmp[0], vTmp[1], vTmp[2]);
    f64 ax = 0.0, ay = 0.0, az = 0.0;
    if (al > 1e-30) {
        const f64 inv = 1.0 / al;
        ax = vTmp[0] * inv; ay = vTmp[1] * inv; az = vTmp[2] * inv;
    }
    const f64 mB = (D.atau0 + f * D.datau) * idealSpeedScalar(-cx, -cy, -cz, -ax, -ay, -az);
    rib[6] = fA[0] * mA; rib[7] = fA[1] * mA; rib[8] = fA[2] * mA;
    rib[9] = ax * mB; rib[10] = ay * mB; rib[11] = az * mB;
}

bool SurfacePatch::make(const std::vector<CubicEdge>& rawIn,
                        const SurfacePatchOptions& options,
                        SurfacePatch& out,
                        std::string* outError) {
    out = {};
    const u32 n = static_cast<u32>(rawIn.size());
    if (!supportedSideCount(rawIn.size())) {
        if (outError) *outError = "Supported side count: 2, 3, 4 or 5";
        return false;
    }
    out.n = n;
    out.fastPatch = options.fastPatch;

    for (u32 i = 0; i < n; ++i) {
        const auto& e = rawIn[i];
        for (int k = 0; k < 4; ++k) {
            if (!isFinitePt(e.cp[k])) {
                if (outError) *outError = "Four finite 3D control points required";
                return false;
            }
        }
        if (vlen(vsub(e.cp[3], rawIn[(i + 1u) % n].cp[0])) > 1e-8) {
            if (outError) *outError = "Open boundary";
            return false;
        }
        if (vlen(vsub(e.cp[3], e.cp[0])) < 1e-9) {
            if (outError) *outError = "Degenerate edge";
            return false;
        }
    }

    if (n == 4u) {
        const auto edge = [&](size_t i) -> const auto& { return rawIn[i].cp; };
        out.quadTranslation = translatedPair(edge, vlen);
        if (!out.quadTranslation) {
            out.hasQuadRuled = ruledPair(edge, vlen, out.quadRuledBase, out.quadRuledW);
        }
    }

    if (out.quadTranslation || out.hasQuadRuled) {
        out.edges = rawIn;
    } else {
        out.edges.reserve(n);
        for (const auto& e : rawIn) out.edges.push_back(normalizedEdge(e.cp));
    }

    Vec3d center{0.0, 0.0, 0.0};
    for (u32 i = 0; i < n; ++i) center = vadd(center, out.edges[i].cp[0]);
    center = vmul(center, 1.0 / static_cast<f64>(n));

    const u32 rmfN = options.fastPatch ? fast_patch::kFastRmfSteps : 64u;
    if (!out.quadTranslation && !out.hasQuadRuled) {
        out.sides.resize(n);
        for (u32 k = 0; k < n; ++k) {
            const auto& prev = out.edges[(k + n - 1u) % n];
            const auto& next = out.edges[(k + 1u) % n];
            const Vec3d d0Vec = vmul(spline_sampling::cubicDerivative(prev.cp.data(), 1.0), -1.0);
            const Vec3d d1Vec = spline_sampling::cubicDerivative(next.cp.data(), 0.0);
            const f64 pCh = vlen(vsub(prev.cp[3], prev.cp[0]));
            const f64 nCh = vlen(vsub(next.cp[3], next.cp[0]));
            const bool d0HasLen = vlen(d0Vec) > 1e-12 * pCh;
            const bool d1HasLen = vlen(d1Vec) > 1e-12 * nCh;
            const Vec3d d0Dir = d0HasLen ? vunit(d0Vec) : vunit(vmul(spline_sampling::cubicTangent(prev.cp, 1.0), -1.0));
            const Vec3d d1Dir = d1HasLen ? vunit(d1Vec) : vunit(spline_sampling::cubicTangent(next.cp, 0.0));
            EdgeCrossField cf = buildCrossDir(out.edges[k], d0Dir, d1Dir,
                                              vsub(center, cubicEdgePoint(out.edges[k], 0.5)),
                                              n > 2u, rmfN);
            out.sides[k].d0Vec = d0Vec;
            out.sides[k].d1Vec = d1Vec;
            out.sides[k].d0HasLen = d0HasLen;
            out.sides[k].d1HasLen = d1HasLen;
            out.sides[k].d0Dir = d0Dir;
            out.sides[k].d1Dir = d1Dir;
            out.sides[k].len = cf.rmf.totalLen;
            out.sides[k].crossField = std::move(cf);
        }

        if (n == 4u) {
            out.Lu = 0.5 * (out.sides[0].len + out.sides[2].len);
            out.Lv = 0.5 * (out.sides[1].len + out.sides[3].len);
            for (u32 k = 0; k < 4u; ++k) {
                const auto& S = out.sides[k];
                const auto& opp = out.edges[(k + 2u) % 4u];
                const f64 id0 = idealArcSpeed(vsub(opp.cp[3], out.edges[k].cp[0]), S.d0Dir);
                const f64 id1 = idealArcSpeed(vsub(opp.cp[0], out.edges[k].cp[3]), S.d1Dir);
                out.quadTaus[k][0] = (S.d0HasLen && id0 > 1e-12) ? vlen(S.d0Vec) / id0 : 1.0;
                out.quadTaus[k][1] = (S.d1HasLen && id1 > 1e-12) ? vlen(S.d1Vec) / id1 : 1.0;
            }
        } else if (n == 3u) {
            std::array<f64, 3> smoothCorner{};
            for (u32 vIdx = 0; vIdx < 3u; ++vIdx) {
                const auto& prev = out.edges[(vIdx + 2u) % 3u];
                const auto& next = out.edges[vIdx];
                const f64 c = vdot(vunit(vmul(spline_sampling::cubicTangent(prev.cp, 1.0), -1.0)),
                                   vunit(spline_sampling::cubicTangent(next.cp, 0.0)));
                smoothCorner[vIdx] = c >= -0.92 ? 0.0 : s5((-0.92 - c) / 0.075);
            }
            for (u32 k = 0; k < 3u; ++k) {
                const auto& S = out.sides[k];
                const Vec3d oppV = out.edges[(k + 2u) % 3u].cp[0];
                const Vec3d c0 = vsub(oppV, out.edges[k].cp[0]);
                const Vec3d c1 = vsub(oppV, out.edges[k].cp[3]);
                const f64 id0 = idealArcSpeed(c0, S.d0Dir);
                const f64 id1 = idealArcSpeed(c1, S.d1Dir);
                const f64 tau0 = (S.d0HasLen && id0 > 1e-12) ? vlen(S.d0Vec) / id0 : 1.0;
                const f64 tau1 = (S.d1HasLen && id1 > 1e-12) ? vlen(S.d1Vec) / id1 : 1.0;
                const auto& ePrev = out.edges[(k + 2u) % 3u];
                const auto& eNext = out.edges[(k + 1u) % 3u];
                const Vec3d arr0Vec = vmul(spline_sampling::cubicDerivative(ePrev.cp.data(), 0.0), -1.0);
                const Vec3d arr1Vec = spline_sampling::cubicDerivative(eNext.cp.data(), 1.0);
                const bool a0Has = vlen(arr0Vec) > 1e-12 * vlen(vsub(ePrev.cp[3], ePrev.cp[0]));
                const bool a1Has = vlen(arr1Vec) > 1e-12 * vlen(vsub(eNext.cp[3], eNext.cp[0]));
                const Vec3d arr0Dir = a0Has ? vunit(arr0Vec) : vunit(vmul(spline_sampling::cubicTangent(ePrev.cp, 0.0), -1.0));
                const Vec3d arr1Dir = a1Has ? vunit(arr1Vec) : vunit(spline_sampling::cubicTangent(eNext.cp, 1.0));
                const f64 aid0 = idealArcSpeed(vmul(c0, -1.0), vmul(arr0Dir, -1.0));
                const f64 aid1 = idealArcSpeed(vmul(c1, -1.0), vmul(arr1Dir, -1.0));
                const f64 atau0 = (a0Has && aid0 > 1e-12) ? vlen(arr0Vec) / aid0 : 1.0;
                const f64 atau1 = (a1Has && aid1 > 1e-12) ? vlen(arr1Vec) / aid1 : 1.0;
                const Vec3d oppMid = vsub(oppV, cubicEdgePoint(out.edges[k], 0.5));
                out.triData[k] = {oppV, tau0, tau1, tau1 - tau0, atau0, atau1, atau1 - atau0,
                                  makeSlerpPrep(arr0Dir, arr1Dir, &oppMid)};
            }
            i32 smoothApex = -1;
            f64 maxSC = 0.0;
            for (int i = 0; i < 3; ++i) {
                if (smoothCorner[i] > maxSC) { maxSC = smoothCorner[i]; smoothApex = i; }
            }
            const f64 otherSC = smoothApex >= 0
                ? std::max(smoothCorner[(smoothApex + 1) % 3], smoothCorner[(smoothApex + 2) % 3])
                : 0.0;
            out.smoothApex = smoothApex;
            out.apexBlend = (smoothApex >= 0 && otherSC < 0.2) ? maxSC : 0.0;
            out.oppSide = static_cast<u32>((smoothApex + 1 + 3) % 3);
            out.oppSide1 = (out.oppSide + 1u) % 3u;
        } else if (n == 5u) {
            const auto domain = builderDomain(5u);
            const f64 scaleL = 1.0 / (2.0 * std::sin(kPi / 5.0) * std::cos(kPi / 5.0));
            for (u32 i = 0; i < 5u; ++i) {
                const auto& A = domain[i];
                const auto& B = domain[(i + 1u) % 5u];
                out.pentLines[i] = {(A.y - B.y) * scaleL, (B.x - A.x) * scaleL, (A.x * B.y - B.x * A.y) * scaleL};
            }
            std::array<Vec3d, 5> vertexNormals{};
            for (u32 j = 0; j < 5u; ++j) {
                vertexNormals[j] = vunit(vcross(
                    vunit(spline_sampling::cubicTangent(out.edges[j].cp, 0.0)),
                    vunit(vmul(spline_sampling::cubicTangent(out.edges[(j + 4u) % 5u].cp, 1.0), -1.0))));
            }
            auto aim = [](const Vec3d& cVec, const Vec3d& T, const Vec3d& R) -> Vec3d {
                const f64 cT = vdot(cVec, T);
                const f64 cR = vdot(cVec, R);
                const f64 m = std::hypot(cT, cR);
                return m > 1e-12 ? vadd(vmul(T, cT / m), vmul(R, cR / m)) : R;
            };
            for (u32 k = 0; k < 5u; ++k) {
                const auto& S = out.sides[k];
                const auto& opp0 = out.edges[(k + 3u) % 5u];
                const auto& opp1 = out.edges[(k + 2u) % 5u];
                const Vec3d P0 = opp0.cp[3];
                const Vec3d P1 = cubicEdgePoint(opp0, 0.5);
                const Vec3d P2 = opp0.cp[0];
                const Vec3d P3 = cubicEdgePoint(opp1, 0.5);
                const Vec3d P4 = opp1.cp[0];
                const auto& ePrev = out.edges[(k + 4u) % 5u];
                const auto& eNext = out.edges[(k + 1u) % 5u];
                const Vec3d arr0Vec = vmul(spline_sampling::cubicDerivative(ePrev.cp.data(), 0.0), -1.0);
                const Vec3d arr1Vec = spline_sampling::cubicDerivative(eNext.cp.data(), 1.0);
                const bool a0Has = vlen(arr0Vec) > 1e-12 * vlen(vsub(ePrev.cp[3], ePrev.cp[0]));
                const bool a1Has = vlen(arr1Vec) > 1e-12 * vlen(vsub(eNext.cp[3], eNext.cp[0]));
                const Vec3d D0 = a0Has ? vunit(arr0Vec) : vunit(vmul(spline_sampling::cubicTangent(ePrev.cp, 0.0), -1.0));
                const Vec3d D4 = a1Has ? vunit(arr1Vec) : vunit(spline_sampling::cubicTangent(eNext.cp, 1.0));
                f64 qO0[10], qO1[10];
                out.sides[(k + 3u) % 5u].crossField.evalDirInto(0.5, qO0);
                out.sides[(k + 2u) % 5u].crossField.evalDirInto(0.5, qO1);
                const Vec3d D1 = vmul(aim(vsub(cubicEdgePoint(out.edges[k], 0.25), P1),
                                          {qO0[6], qO0[7], qO0[8]}, {qO0[3], qO0[4], qO0[5]}), -1.0);
                const Vec3d D3 = vmul(aim(vsub(cubicEdgePoint(out.edges[k], 0.75), P3),
                                          {qO1[6], qO1[7], qO1[8]}, {qO1[3], qO1[4], qO1[5]}), -1.0);
                const Vec3d vn = vertexNormals[(k + 3u) % 5u];
                const Vec3d cm = vsub(P2, cubicEdgePoint(out.edges[k], 0.5));
                Vec3d D2 = vlen(vn) > 0.5 ? vunit(vperp(cm, vn)) : vunit(vadd(D0, D4));
                if (vdot(D2, cm) < 0.0) D2 = vmul(D2, -1.0);
                const Vec3d c0 = vsub(P0, out.edges[k].cp[0]);
                const Vec3d c1 = vsub(P4, out.edges[k].cp[3]);
                const f64 id0 = idealArcSpeed(c0, S.d0Dir);
                const f64 id1 = idealArcSpeed(c1, S.d1Dir);
                const f64 tau0 = (S.d0HasLen && id0 > 1e-12) ? vlen(S.d0Vec) / id0 : 1.0;
                const f64 tau1 = (S.d1HasLen && id1 > 1e-12) ? vlen(S.d1Vec) / id1 : 1.0;
                const f64 aid0 = idealArcSpeed(vmul(c0, -1.0), vmul(D0, -1.0));
                const f64 aid1 = idealArcSpeed(vmul(c1, -1.0), vmul(D4, -1.0));
                const f64 atau0 = (a0Has && aid0 > 1e-12) ? vlen(arr0Vec) / aid0 : 1.0;
                const f64 atau1 = (a1Has && aid1 > 1e-12) ? vlen(arr1Vec) / aid1 : 1.0;
                out.pentData[k].ptsFlat = {P0.x, P0.y, P0.z, P1.x, P1.y, P1.z, P2.x, P2.y, P2.z, P3.x, P3.y, P3.z, P4.x, P4.y, P4.z};
                out.pentData[k].dirsFlat = {D0.x, D0.y, D0.z, D1.x, D1.y, D1.z, D2.x, D2.y, D2.z, D3.x, D3.y, D3.z, D4.x, D4.y, D4.z};
                out.pentData[k].tau0 = tau0;
                out.pentData[k].dtau = tau1 - tau0;
                out.pentData[k].atau0 = atau0;
                out.pentData[k].datau = atau1 - atau0;
            }
            out.alphaH = 2.0 / std::cos(kPi / 5.0);
        }
    }
    return true;
}

void SurfacePatch::evaluateInto(f64 u, f64 v, f64 out[3]) const {
    if (quadTranslation) {
        const Vec3d& origin = edges[0].cp[3];
        f64 a[3], b[3];
        bezInto(edges[0], fastPatch ? mapArcToBez(0, u) : u, a);
        bezInto(edges[1], fastPatch ? mapArcToBez(1, v) : v, b);
        out[0] = a[0] + b[0] - origin.x;
        out[1] = a[1] + b[1] - origin.y;
        out[2] = a[2] + b[2] - origin.z;
        return;
    }
    if (hasQuadRuled) {
        const u32 base = quadRuledBase;
        const f64 s = base ? v : u;
        const f64 y = base ? (1.0 - u) : v;
        const f64 ym = 1.0 - y;
        const f64 sc = 3.0 * ym * ym * y * quadRuledW[1] + 3.0 * ym * y * y * quadRuledW[2] + y * y * y;
        f64 a[3], b[3];
        bezInto(edges[base], fastPatch ? mapArcToBez(base, s) : s, a);
        bezInto(edges[base + 2u], fastPatch ? mapArcToBez(base + 2u, 1.0 - s) : 1.0 - s, b);
        out[0] = a[0] + sc * (b[0] - a[0]);
        out[1] = a[1] + sc * (b[1] - a[1]);
        out[2] = a[2] + sc * (b[2] - a[2]);
        return;
    }
    if (n == 4u) {
        if (v <= 1e-14) { bezInto(edges[0], c01(u), out); return; }
        if (u >= 1.0 - 1e-14) { bezInto(edges[1], c01(v), out); return; }
        if (v >= 1.0 - 1e-14) { bezInto(edges[2], 1.0 - c01(u), out); return; }
        if (u <= 1e-14) { bezInto(edges[3], 1.0 - c01(v), out); return; }
        f64 rib[12], rv[3], ru[3];
        quadRibbonInto(0u, 2u, false, u, rib);
        hermiteRib(rib, v, rv);
        quadRibbonInto(3u, 1u, true, v, rib);
        hermiteRib(rib, u, ru);
        const f64 du = Lu * u * (1.0 - u);
        const f64 dv = Lv * v * (1.0 - v);
        const f64 denom = du * du + dv * dv;
        const f64 wv = (du * du) / (denom != 0.0 ? denom : 1.0);
        out[0] = ru[0] + (rv[0] - ru[0]) * wv;
        out[1] = ru[1] + (rv[1] - ru[1]) * wv;
        out[2] = ru[2] + (rv[2] - ru[2]) * wv;
        return;
    }
    if (n == 3u) {
        const f64 b0 = std::max(0.0, 1.0 - u - v);
        const f64 b1 = std::max(0.0, u);
        const f64 b2 = std::max(0.0, v);
        constexpr f64 eps = 1e-13;
        if (b2 <= eps) { const f64 d = b0 + b1; bezInto(edges[0], mapArcToBez(0u, b1 / (d != 0.0 ? d : 1.0)), out); return; }
        if (b0 <= eps) { const f64 d = b1 + b2; bezInto(edges[1], mapArcToBez(1u, b2 / (d != 0.0 ? d : 1.0)), out); return; }
        if (b1 <= eps) { const f64 d = b2 + b0; bezInto(edges[2], mapArcToBez(2u, b0 / (d != 0.0 ? d : 1.0)), out); return; }
        auto evalTri = [&](u32 k, f64 sArc, f64 h, bool useWarp, f64 dst[3]) {
            f64 rib[12];
            const f64 s = triRibbonInto(k, sArc, rib);
            const f64 hw = useWarp ? (h + s * (1.0 - s) * h * (1.0 - h)) : h;
            hermiteRib(rib, hw, dst);
        };
        if (apexBlend >= 1.0 - 1e-9) {
            const f64 bA = oppSide == 0u ? b0 : (oppSide == 1u ? b1 : b2);
            const f64 bB = oppSide1 == 0u ? b0 : (oppSide1 == 1u ? b1 : b2);
            const f64 bS = smoothApex == 0 ? b0 : (smoothApex == 1 ? b1 : b2);
            evalTri(oppSide, bB / (bA + bB), bS, false, out);
            return;
        }
        f64 r0[3], r1[3], r2[3];
        evalTri(0u, b1 / (b0 + b1), b2, true, r0);
        evalTri(1u, b2 / (b1 + b2), b0, true, r1);
        evalTri(2u, b0 / (b2 + b0), b1, true, r2);
        const f64 w0 = b0 * b1 * b0 * b1;
        const f64 w1 = b1 * b2 * b1 * b2;
        const f64 w2 = b2 * b0 * b2 * b0;
        const f64 wSum = w0 + w1 + w2;
        const f64 inv = 1.0 / (wSum != 0.0 ? wSum : 1.0);
        out[0] = (r0[0] * w0 + r1[0] * w1 + r2[0] * w2) * inv;
        out[1] = (r0[1] * w0 + r1[1] * w1 + r2[1] * w2) * inv;
        out[2] = (r0[2] * w0 + r1[2] * w1 + r2[2] * w2) * inv;
        if (apexBlend > 1e-9) {
            const f64 bA = oppSide == 0u ? b0 : (oppSide == 1u ? b1 : b2);
            const f64 bB = oppSide1 == 0u ? b0 : (oppSide1 == 1u ? b1 : b2);
            const f64 bS = smoothApex == 0 ? b0 : (smoothApex == 1 ? b1 : b2);
            evalTri(oppSide, bB / (bA + bB), bS, false, r0);
            out[0] += (r0[0] - out[0]) * apexBlend;
            out[1] += (r0[1] - out[1]) * apexBlend;
            out[2] += (r0[2] - out[2]) * apexBlend;
        }
        return;
    }
    if (n == 2u) {
        if (u <= 0.0) { out[0] = edges[0].cp[0].x; out[1] = edges[0].cp[0].y; out[2] = edges[0].cp[0].z; return; }
        if (u >= 1.0) { out[0] = edges[0].cp[3].x; out[1] = edges[0].cp[3].y; out[2] = edges[0].cp[3].z; return; }
        if (v <= 1e-14) { bezInto(edges[0], mapArcToBez(0u, u), out); return; }
        if (v >= 1.0 - 1e-14) { bezInto(edges[1], mapArcToBez(1u, 1.0 - u), out); return; }
        f64 rib[12];
        digonRibbonInto(c01(u), rib);
        hermiteRib(rib, v, out);
        return;
    }
    if (n == 5u) {
        f64 ds[5];
        for (u32 i = 0; i < 5u; ++i) {
            const auto& L = pentLines[i];
            ds[i] = std::abs(L[0] * u + L[1] * v + L[2]);
        }
        for (u32 i = 0; i < 5u; ++i) {
            if (ds[i] < 1e-12) {
                const f64 dp = ds[(i + 4u) % 5u], dn = ds[(i + 1u) % 5u];
                const f64 dsum = dp + dn;
                bezInto(edges[i], mapArcToBez(i, dp / (dsum != 0.0 ? dsum : 1.0)), out);
                return;
            }
        }
        f64 sumW = 0.0, px = 0.0, py = 0.0, pz = 0.0;
        f64 rib[12], tmp[3];
        for (u32 k = 0; k < 5u; ++k) {
            f64 w = 1.0;
            for (u32 j = 0; j < 5u; ++j) if (j != k) w *= ds[j] * ds[j];
            sumW += w;
            const f64 dp = ds[(k + 4u) % 5u];
            const f64 dn = ds[(k + 1u) % 5u];
            const f64 dsum = dp + dn;
            const f64 s = dp / (dsum != 0.0 ? dsum : 1.0);
            const f64 d2 = ds[(k + 2u) % 5u];
            const f64 d3 = ds[(k + 3u) % 5u];
            const f64 d23 = d2 + d3;
            const f64 denom = ds[k] + alphaH * (d2 * d3) / (d23 != 0.0 ? d23 : 1.0);
            const f64 h = ds[k] / (denom != 0.0 ? denom : 1.0);
            pentRibbonInto(k, s, rib);
            hermiteRib(rib, h, tmp);
            px += tmp[0] * w; py += tmp[1] * w; pz += tmp[2] * w;
        }
        const f64 inv = 1.0 / (sumW != 0.0 ? sumW : 1.0);
        out[0] = px * inv; out[1] = py * inv; out[2] = pz * inv;
    }
}

Vec3d SurfacePatch::evaluate(f64 u, f64 v) const {
    f64 out[3]{};
    evaluateInto(u, v, out);
    return {out[0], out[1], out[2]};
}

// =============================================================================
// SurfaceBuilder::buildCell
// =============================================================================

bool buildSurfaceCell(const SurfaceCellBuildInput& input,
                      SurfaceCellBuildOutput& out,
                      std::string* outError) {
    out = {};
    if (input.angleMax < 1 || input.angleMax > 180) {
        if (outError) *outError = "SurfaceBuilder: angleMax must be an integer in [1,180]";
        return false;
    }
    const u32 f = static_cast<u32>(input.edges.size());
    if (!supportedSideCount(input.edges.size())) {
        if (outError) *outError = "SurfaceBuilder: supported side count is 2, 3, 4 or 5";
        return false;
    }

    if (input.samples.size() != f) {
        if (outError) *outError = "SurfaceBuilder: one sample array per logical side is required";
        return false;
    }

    const auto storageError = [&]() {
        if (outError) *outError = "SurfaceBuilder: tessellation exceeds available memory or mesh indices";
        return false;
    };
    const auto& rawSides = input.samples;
    u64 perimeter = 0;
    for (u32 sideIdx = 0; sideIdx < f; ++sideIdx) {
        const auto& e = input.edges[sideIdx];
        if (!samePt(e.cp[3], input.edges[(sideIdx + 1u) % f].cp[0])) {
            if (outError) *outError = "SurfaceBuilder: adjacent sides must use the same endpoint coordinates";
            return false;
        }
        if (!(vdist(e.cp[0], e.cp[3]) > 1e-9)) {
            if (outError) *outError = "SurfaceBuilder: degenerate chord at side " + std::to_string(sideIdx);
            return false;
        }
        const auto& list = rawSides[sideIdx];
        if (list.size() < 2) {
            if (outError) *outError = "SurfaceBuilder: each side requires both endpoint samples";
            return false;
        }
        perimeter += list.size() - 1;
        if (perimeter > UINT32_MAX / 3u) return storageError();
        for (size_t j = 0; j < list.size(); ++j) {
            const auto& q = list[j];
            if (!std::isfinite(q.t) || q.t < 0.0 || q.t > 1.0 || !isFinitePt(q.p)) {
                if (outError) *outError = "SurfaceBuilder: sample requires native t and finite position (" + std::to_string(sideIdx) + ":" + std::to_string(j) + ")";
                return false;
            }
            if (j && (!(q.t > list[j - 1].t) || samePt(q.p, list[j - 1].p))) {
                if (outError) *outError = "SurfaceBuilder: samples must be strictly ordered and spatially distinct";
                return false;
            }
        }
        if (list.front().t != 0.0 || list.back().t != 1.0) {
            if (outError) *outError = "SurfaceBuilder: sample parameters must include exact 0 and 1";
            return false;
        }
        if (!samePt(list.front().p, e.cp[0]) || !samePt(list.back().p, e.cp[3])) {
            if (outError) *outError = "SurfaceBuilder: sample endpoints disagree with curve endpoints";
            return false;
        }
    }

    SurfacePatch kernel;
    if (!SurfacePatch::make(input.edges, {}, kernel, outError)) return false;
    const auto dom = builderDomain(f);
    if (f != 4u) kernel.arcMaps.resize(f);
    std::vector<std::vector<u32>> ids(f);
    std::vector<u32> counts(f);
    std::vector<f64> outUv, outPos;
    const u32 B = static_cast<u32>(perimeter);
    const u64 sideBytes = sizeof(u32) + (f == 4u ? 0 : sizeof(kernel.arcMaps.front().front()));
    auto heap = ExpansionBudget::forRequest(5 * perimeter * sizeof(f64) + (perimeter + f) * sideBytes);
    if (!heap.reserve(outUv, 2ull * B) || !heap.reserve(outPos, 3ull * B)) return storageError();

    for (u32 k = 0; k < f; ++k) {
        const auto src = rawSides[k];
        counts[k] = static_cast<u32>(src.size() - 1u);
        auto& idList = ids[k];
        if (!heap.reserve(idList, src.size())) return storageError();
        if (f != 4u) {
            auto& arc = kernel.arcMaps[k];
            if (!heap.reserve(arc, src.size())) return storageError();
            f64 distance = 0.0;
            for (size_t i = 0; i < src.size(); ++i) {
                if (i) distance += vdist(src[i].p, src[i - 1].p);
                arc.push_back({distance, src[i].t});
            }
            if (!(distance > 0.0) || !std::isfinite(distance)) {
                if (outError) *outError = "SurfaceBuilder: invalid perimeter side length";
                return false;
            }
            for (auto& q : arc) q.t /= distance;
        }
        for (size_t i = 0; i + 1 < src.size(); ++i) {
            idList.push_back(static_cast<u32>(outUv.size() / 2u));
            const f64 o = f == 4u ? src[i].t : kernel.arcMaps[k][i].t;
            if (f == 2u) {
                outUv.push_back(k ? (1.0 - o) : o);
                outUv.push_back((k ? 1.0 : -1.0) * o * (1.0 - o));
            } else {
                const auto& d0 = dom[k];
                const auto& d1 = dom[(k + 1u) % f];
                outUv.push_back(d0.x + (d1.x - d0.x) * o);
                outUv.push_back(d0.y + (d1.y - d0.y) * o);
            }
            outPos.push_back(src[i].p.x);
            outPos.push_back(src[i].p.y);
            outPos.push_back(src[i].p.z);
        }
    }
    for (u32 k = 0; k < f; ++k) ids[k].push_back(ids[(k + 1u) % f][0]);

    f64 area = 0.0;
    if (f == 2u) {
        f64 acc = 0.0;
        for (size_t i = 0; i < outUv.size(); i += 2) {
            acc += outUv[i] * outUv[(i + 3) % outUv.size()] - outUv[i + 1] * outUv[(i + 2) % outUv.size()];
        }
        area = std::abs(acc) * 0.5;
    }

    bool flat = isFlatConvex(input.edges);
    if (flat) {
        for (u32 k = 0; k < f && flat; ++k) {
            const Vec3d d = vsub(input.edges[k].cp[3], input.edges[k].cp[0]);
            f64 prev = -std::numeric_limits<f64>::infinity();
            for (const auto& q : rawSides[k]) {
                const f64 pr = vdot(vsub(q.p, input.edges[k].cp[0]), d);
                if (!(pr > prev)) { flat = false; break; }
                prev = pr;
            }
        }
    }

    // Tessellate
    const f64 thetaMax = static_cast<f64>(input.angleMax) * kPi / 180.0;
    f64 tmp[3]{};

    std::vector<u32> outIndices;
    std::string method;
    // Euler's formula for a triangulated disk gives the exact output size.
    // The edge pairing hash dies before the five normal/quality doubles per triangle.
    const auto prepareMesh = [&](u64 inside, u64 rows = 0, bool optimize = true) {
        const u64 vertices = B + inside, triangles = B + 2 * inside - 2;
        if (vertices > UINT32_MAX / 3u || triangles > geometry::omitted / 3u) return storageError();
        constexpr u64 rowBytes = sizeof(std::vector<u32>) + sizeof(std::vector<f64>) + 2 * sizeof(size_t);
        const u64 staging = rows * rowBytes + vertices * (sizeof(u32) + sizeof(f64));
        const u64 flips = optimize ? triangles * (3 * sizeof(u32) + 5 * sizeof(f64)) : 0;
        const u64 bytes = staging + flips + vertices * 5 * sizeof(f64) + triangles * 3 * sizeof(u32);
        if (bytes > heap.remaining) heap = ExpansionBudget::forRequest(bytes);
        if (!heap.take(staging + flips) || !heap.reserve(outUv, 2 * vertices) || !heap.reserve(outPos, 3 * vertices) ||
            !heap.reserve(outIndices, 3 * triangles)) return storageError();
        return true;
    };

    const auto prepareRows = [&](size_t count, const auto& subdivisions) {
        u64 inside = 0;
        for (size_t k = 1; k < count; ++k) inside += subdivisions(k) - 1;
        return prepareMesh(inside, count + 1);
    };

    if (flat) {
        if (!prepareMesh(0, 0, false)) return false;
        if (B == 3u) {
            outIndices = {0u, 1u, 2u};
            method = "flat-single";
        } else if (B == 4u) {
            outIndices = {0u, 1u, 2u, 0u, 2u, 3u};
            method = "flat-quad";
        } else {
            std::vector<Vec2d> ring;
            ring.reserve(B);
            for (size_t i = 0; i < B; ++i) ring.push_back({outUv[2*i], outUv[2*i+1]});
            if (!planar::triangulate(ring, {}, outIndices)) {
                if (outError) *outError = "SurfaceBuilder: invalid flat perimeter";
                return false;
            }
            method = "flat-preserved-boundary";
        }
    } else if (f == 4u) {
        const auto& sides = rawSides;
        constexpr int P = 6;
        std::vector<f64> G(3 * (P + 1) * (P + 1));
        for (int j = 0; j <= P; ++j) {
            for (int i = 0; i <= P; ++i) {
                kernel.evaluateInto(static_cast<f64>(i) / P, static_cast<f64>(j) / P, tmp);
                const size_t o = 3u * (j * (P + 1) + i);
                G[o] = tmp[0]; G[o + 1] = tmp[1]; G[o + 2] = tmp[2];
            }
        }
        std::vector<f64> qN(3 * P * P);
        for (int j = 0; j < P; ++j) {
            for (int i = 0; i < P; ++i) {
                const size_t a = 3u * (j * (P + 1) + i);
                const size_t b = a + 3u;
                const size_t c = 3u * ((j + 1) * (P + 1) + i + 1);
                const size_t d = c - 3u;
                const f64 d1x = G[c] - G[a], d1y = G[c + 1] - G[a + 1], d1z = G[c + 2] - G[a + 2];
                const f64 d2x = G[d] - G[b], d2y = G[d + 1] - G[b + 1], d2z = G[d + 2] - G[b + 2];
                const f64 nx = d1y * d2z - d1z * d2y;
                const f64 ny = d1z * d2x - d1x * d2z;
                const f64 nz = d1x * d2y - d1y * d2x;
                f64 l = std::hypot(nx, ny, nz);
                if (l == 0.0) l = 1.0;
                const size_t o = 3u * (j * P + i);
                qN[o] = nx / l; qN[o + 1] = ny / l; qN[o + 2] = nz / l;
            }
        }
        std::array<f64, P> turnU{}, turnV{}, lenU{}, lenV{};
        for (int j = 0; j <= P; ++j) {
            for (int i = 0; i < P; ++i) {
                const size_t a = 3u * (j * (P + 1) + i), b = a + 3u;
                lenU[i] += std::hypot(G[b] - G[a], G[b + 1] - G[a + 1], G[b + 2] - G[a + 2]) / (P + 1);
                if (i > 0) {
                    const size_t p = a - 3u;
                    const f64 ang = vecAngle(G[a] - G[p], G[a + 1] - G[p + 1], G[a + 2] - G[p + 2],
                                             G[b] - G[a], G[b + 1] - G[a + 1], G[b + 2] - G[a + 2]);
                    turnU[i - 1] = std::max(turnU[i - 1], 0.5 * ang);
                    turnU[i] = std::max(turnU[i], 0.5 * ang);
                }
            }
        }
        for (int i = 0; i <= P; ++i) {
            for (int j = 0; j < P; ++j) {
                const size_t a = 3u * (j * (P + 1) + i), b = 3u * ((j + 1) * (P + 1) + i);
                lenV[j] += std::hypot(G[b] - G[a], G[b + 1] - G[a + 1], G[b + 2] - G[a + 2]) / (P + 1);
                if (j > 0) {
                    const size_t p = 3u * ((j - 1) * (P + 1) + i);
                    const f64 ang = vecAngle(G[a] - G[p], G[a + 1] - G[p + 1], G[a + 2] - G[p + 2],
                                             G[b] - G[a], G[b + 1] - G[a + 1], G[b + 2] - G[a + 2]);
                    turnV[j - 1] = std::max(turnV[j - 1], 0.5 * ang);
                    turnV[j] = std::max(turnV[j], 0.5 * ang);
                }
            }
        }
        for (int j = 0; j < P; ++j) {
            for (int i = 0; i < P - 1; ++i) {
                const size_t a = 3u * (j * P + i), b = a + 3u;
                const f64 ang = vecAngle(qN[a], qN[a + 1], qN[a + 2], qN[b], qN[b + 1], qN[b + 2]);
                turnU[i] = std::max(turnU[i], (i == 0 ? 1.0 : 0.5) * ang);
                turnU[i + 1] = std::max(turnU[i + 1], (i + 1 == P - 1 ? 1.0 : 0.5) * ang);
            }
        }
        for (int i = 0; i < P; ++i) {
            for (int j = 0; j < P - 1; ++j) {
                const size_t a = 3u * (j * P + i), b = 3u * ((j + 1) * P + i);
                const f64 ang = vecAngle(qN[a], qN[a + 1], qN[a + 2], qN[b], qN[b + 1], qN[b + 2]);
                turnV[j] = std::max(turnV[j], (j == 0 ? 1.0 : 0.5) * ang);
                turnV[j + 1] = std::max(turnV[j + 1], (j + 1 == P - 1 ? 1.0 : 0.5) * ang);
            }
        }
        f64 sumTU = 0.0, sumTV = 0.0, sumLU = 0.0, sumLV = 0.0;
        for (int i = 0; i < P; ++i) { sumTU += turnU[i]; sumTV += turnV[i]; sumLU += lenU[i]; sumLV += lenV[i]; }
        std::vector<f64> cdfU(P + 1, 0.0), cdfV(P + 1, 0.0);
        for (int i = 0; i < P; ++i) {
            cdfU[i + 1] = cdfU[i] + 0.7 * (turnU[i] / (sumTU != 0.0 ? sumTU : 1.0)) + 0.3 * (lenU[i] / (sumLU != 0.0 ? sumLU : 1.0));
            cdfV[i + 1] = cdfV[i] + 0.7 * (turnV[i] / (sumTV != 0.0 ? sumTV : 1.0)) + 0.3 * (lenV[i] / (sumLV != 0.0 ? sumLV : 1.0));
        }
        const u32 Mu = static_cast<u32>(std::max(1.0, std::ceil(sumTU * 1.15 / thetaMax)));
        const u32 Mv = static_cast<u32>(std::max(1.0, std::ceil(sumTV * 1.15 / thetaMax)));

        std::vector<f64> tB(sides[0].size()), tR(sides[1].size()), tT(sides[2].size()), tL(sides[3].size());
        for (size_t i = 0; i < sides[0].size(); ++i) tB[i] = sides[0][i].t;
        for (size_t i = 0; i < sides[1].size(); ++i) tR[i] = sides[1][i].t;
        for (size_t i = 0; i < sides[2].size(); ++i) tT[i] = 1.0 - sides[2][sides[2].size() - 1 - i].t;
        for (size_t i = 0; i < sides[3].size(); ++i) tL[i] = 1.0 - sides[3][sides[3].size() - 1 - i].t;

        const f64 stepU = sumLU / static_cast<f64>(std::max({1u, counts[0], counts[2]}));
        const f64 stepV = sumLV / static_cast<f64>(std::max({1u, counts[1], counts[3]}));
        const f64 aniso = std::max(stepU / (stepV != 0.0 ? stepV : 1e-12), stepV / (stepU != 0.0 ? stepU : 1e-12));

        auto emit = [&](u32 a, u32 b, u32 c) { outIndices.push_back(a); outIndices.push_back(b); outIndices.push_back(c); };
        const bool canSweepU = (std::max(counts[0], counts[2]) >= Mu || (std::max(counts[0], counts[2]) >= 2u && Mu <= 2u * std::max(counts[0], counts[2])));
        const bool canSweepV = (std::max(counts[1], counts[3]) >= Mv || (std::max(counts[1], counts[3]) >= 2u && Mv <= 2u * std::max(counts[1], counts[3])));

        if (counts[1] == 1u && counts[3] == 1u && Mv <= 1u && Mu <= std::max(counts[0], counts[2])) {
            if (!prepareMesh(0, 0, false)) return false;
            std::vector<u32> rev2(ids[2].rbegin(), ids[2].rend());
            stitchStripParam(ids[0].data(), ids[0].size(), tB.data(), rev2.data(), rev2.size(), tT.data(), emit);
            method = "strip-u";
        } else if (counts[0] == 1u && counts[2] == 1u && Mu <= 1u && Mv <= std::max(counts[1], counts[3])) {
            if (!prepareMesh(0, 0, false)) return false;
            std::vector<u32> rev3(ids[3].rbegin(), ids[3].rend());
            stitchStripParam(ids[1].data(), ids[1].size(), tR.data(), rev3.data(), rev3.size(), tL.data(), emit);
            method = "strip-v";
        } else if (counts[0] == counts[2] && counts[1] == counts[3] && counts[0] >= Mu && counts[1] >= Mv) {
            const u32 nx = counts[0], ny = counts[1];
            if (!prepareMesh(u64(nx - 1u) * (ny - 1u))) return false;
            const u32 V = B + (nx - 1u) * (ny - 1u);
            outUv.resize(2u * V);
            outPos.resize(3u * V);
            u32 vId = B;
            for (u32 j = 1; j < ny; ++j) {
                for (u32 i = 1; i < nx; ++i) {
                    const f64 o = tB[i], a = tL[j], di = tT[i] - o, dj = tR[j] - a;
                    const f64 u = (o + di * a) / (1.0 - di * dj);
                    const f64 v = a + dj * u;
                    outUv[2u * vId] = u; outUv[2u * vId + 1u] = v;
                    kernel.evaluateInto(u, v, tmp);
                    outPos[3u * vId] = tmp[0]; outPos[3u * vId + 1u] = tmp[1]; outPos[3u * vId + 2u] = tmp[2];
                    ++vId;
                }
            }
            auto gId = [&](u32 i, u32 j) -> u32 {
                if (j == 0u) return ids[0][i];
                if (i == nx) return ids[1][j];
                if (j == ny) return ids[2][nx - i];
                if (i == 0u) return ids[3][ny - j];
                return B + (j - 1u) * (nx - 1u) + i - 1u;
            };
            auto d2 = [&](u32 u, u32 v) -> f64 {
                const f64 dx = outPos[3u * u] - outPos[3u * v];
                const f64 dy = outPos[3u * u + 1u] - outPos[3u * v + 1u];
                const f64 dz = outPos[3u * u + 2u] - outPos[3u * v + 2u];
                return dx * dx + dy * dy + dz * dz;
            };
            outIndices.reserve(6u * nx * ny);
            for (u32 j = 0; j < ny; ++j) {
                for (u32 i = 0; i < nx; ++i) {
                    const u32 a = gId(i, j), b = gId(i + 1u, j), c = gId(i + 1u, j + 1u), d = gId(i, j + 1u);
                    if (d2(a, c) <= d2(b, d)) { emit(a, b, c); emit(a, c, d); }
                    else { emit(a, b, d); emit(b, c, d); }
                }
            }
            optimizeInteriorFlips(outPos.data(), outUv.data(), outIndices, B, 4);
            method = "matched-grid";
        } else if (aniso > 2.5 && ((stepU >= stepV && canSweepU) || (stepV > stepU && canSweepV))) {
            const bool sweepU = (stepU >= stepV && canSweepU);
            auto addPt = [&](f64 u, f64 v) -> u32 {
                const u32 id = static_cast<u32>(outUv.size() / 2u);
                outUv.push_back(u); outUv.push_back(v);
                kernel.evaluateInto(u, v, tmp);
                outPos.push_back(tmp[0]); outPos.push_back(tmp[1]); outPos.push_back(tmp[2]);
                return id;
            };
            std::vector<u32> topIds(ids[2].rbegin(), ids[2].rend());
            std::vector<u32> leftIds(ids[3].rbegin(), ids[3].rend());
            const auto& rightIds = ids[1];
            if (sweepU) {
                struct Rail { std::vector<u32> vIds; std::vector<f64> vParams; size_t i0, i2; };
                const auto pairs = pairRails(tB, tT);
                const size_t M = pairs.size() - 1u;
                const auto segments = [&](size_t k) {
                    const auto& p = pairs[k];
                    const f64 at = 0.5 * (tB[p.iA] + tT[p.iB]);
                    const auto count = jsRoundPos(counts[3] + (f64(counts[1]) - counts[3]) * at);
                    return std::max({2u, Mv, static_cast<u32>(count)});
                };
                if (!prepareRows(M, segments)) return false;
                std::vector<Rail> rails;
                rails.reserve(M + 1u);
                for (size_t k = 0; k <= M; ++k) {
                    const size_t i0 = pairs[k].iA, i2 = pairs[k].iB;
                    if (k == 0) rails.push_back({leftIds, tL, i0, i2});
                    else if (k == M) rails.push_back({rightIds, tR, i0, i2});
                    else {
                        const f64 u0 = tB[i0], u1 = tT[i2];
                        const u32 nv = segments(k);
                        std::vector<u32> vIds; std::vector<f64> vParams;
                        vIds.reserve(nv + 1u); vParams.reserve(nv + 1u);
                        vIds.push_back(ids[0][i0]); vParams.push_back(0.0);
                        for (u32 j = 1; j < nv; ++j) {
                            const f64 fr = static_cast<f64>(j) / static_cast<f64>(nv);
                            const f64 vL = sampleMonotone(tL, fr), vR = sampleMonotone(tR, fr);
                            const f64 du = u1 - u0, dv = vR - vL;
                            const f64 u = (u0 + du * vL) / (1.0 - du * dv);
                            const f64 v = vL + dv * u;
                            vIds.push_back(addPt(u, v));
                            vParams.push_back(v);
                        }
                        vIds.push_back(topIds[i2]); vParams.push_back(1.0);
                        rails.push_back({std::move(vIds), std::move(vParams), i0, i2});
                    }
                }
                for (size_t k = 0; k < M; ++k) {
                    const auto& L = rails[k];
                    const auto& R = rails[k + 1];
                    const bool sB = (L.i0 == R.i0);
                    const bool sT = (L.i2 == R.i2);
                    const size_t rs = sB ? 1 : 0, ls = sB ? 1 : 0;
                    const size_t re = sT ? (R.vIds.size() - 1) : R.vIds.size();
                    const size_t le = sT ? (L.vIds.size() - 1) : L.vIds.size();
                    if (sB) emit(L.vIds[0], R.vIds[1], L.vIds[1]);
                    stitchStripParam(R.vIds.data() + rs, re - rs, R.vParams.data() + rs,
                                     L.vIds.data() + ls, le - ls, L.vParams.data() + ls, emit);
                    if (sT) emit(R.vIds[re - 1], R.vIds[re], L.vIds[le - 1]);
                }
            } else {
                struct Rail { std::vector<u32> uIds; std::vector<f64> uParams; size_t j0, j1; };
                const auto pairs = pairRails(tL, tR);
                const size_t M = pairs.size() - 1u;
                const auto segments = [&](size_t k) {
                    const auto& p = pairs[k];
                    const f64 at = 0.5 * (tL[p.iA] + tR[p.iB]);
                    const auto count = jsRoundPos(counts[0] + (f64(counts[2]) - counts[0]) * at);
                    return std::max({2u, Mu, static_cast<u32>(count)});
                };
                if (!prepareRows(M, segments)) return false;
                std::vector<Rail> rails;
                rails.reserve(M + 1u);
                for (size_t k = 0; k <= M; ++k) {
                    const size_t j0 = pairs[k].iA, j1 = pairs[k].iB;
                    if (k == 0) rails.push_back({ids[0], tB, j0, j1});
                    else if (k == M) rails.push_back({topIds, tT, j0, j1});
                    else {
                        const f64 v0 = tL[j0], v1 = tR[j1];
                        const u32 nu = segments(k);
                        std::vector<u32> uIds; std::vector<f64> uParams;
                        uIds.reserve(nu + 1u); uParams.reserve(nu + 1u);
                        uIds.push_back(leftIds[j0]); uParams.push_back(0.0);
                        for (u32 i = 1; i < nu; ++i) {
                            const f64 fr = static_cast<f64>(i) / static_cast<f64>(nu);
                            const f64 uB = sampleMonotone(tB, fr), uT = sampleMonotone(tT, fr);
                            const f64 du = uT - uB, dv = v1 - v0;
                            const f64 u = (uB + du * v0) / (1.0 - du * dv);
                            const f64 v = v0 + dv * u;
                            uIds.push_back(addPt(u, v));
                            uParams.push_back(u);
                        }
                        uIds.push_back(rightIds[j1]); uParams.push_back(1.0);
                        rails.push_back({std::move(uIds), std::move(uParams), j0, j1});
                    }
                }
                for (size_t k = 0; k < M; ++k) {
                    const auto& Bot = rails[k];
                    const auto& Top = rails[k + 1];
                    const bool sL = (Bot.j0 == Top.j0);
                    const bool sR = (Bot.j1 == Top.j1);
                    const size_t bs = sL ? 1 : 0, ts = sL ? 1 : 0;
                    const size_t be = sR ? (Bot.uIds.size() - 1) : Bot.uIds.size();
                    const size_t te = sR ? (Top.uIds.size() - 1) : Top.uIds.size();
                    if (sL) emit(Bot.uIds[0], Bot.uIds[1], Top.uIds[1]);
                    stitchStripParam(Bot.uIds.data() + bs, be - bs, Bot.uParams.data() + bs,
                                     Top.uIds.data() + ts, te - ts, Top.uParams.data() + ts, emit);
                    if (sR) emit(Bot.uIds[be - 1], Bot.uIds[be], Top.uIds[te - 1]);
                }
            }
            optimizeInteriorFlips(outPos.data(), outUv.data(), outIndices, B, 4);
            method = sweepU ? "rail-sweep-u" : "rail-sweep-v";
        } else {
            const u32 capU = static_cast<u32>(std::max<i32>({2, static_cast<i32>(Mu), jsRoundPos(0.5 * (counts[0] + counts[2]))}));
            const u32 capV = static_cast<u32>(std::max<i32>({2, static_cast<i32>(Mv), jsRoundPos(0.5 * (counts[1] + counts[3]))}));
            if (!prepareMesh(u64(capU - 1u) * (capV - 1u))) return false;
            const auto xs = distributeParams(cdfU, capU, &tB, &tT);
            const auto ys = distributeParams(cdfV, capV, &tL, &tR);
            const u32 ixC = capU - 1u, iyC = capV - 1u;
            const u32 V = B + ixC * iyC;
            outUv.resize(2u * V);
            outPos.resize(3u * V);
            u32 vId = B;
            for (u32 j = 0; j < iyC; ++j) {
                for (u32 i = 0; i < ixC; ++i) {
                    const f64 u = xs[i + 1], v = ys[j + 1];
                    outUv[2u * vId] = u; outUv[2u * vId + 1u] = v;
                    kernel.evaluateInto(u, v, tmp);
                    outPos[3u * vId] = tmp[0]; outPos[3u * vId + 1u] = tmp[1]; outPos[3u * vId + 2u] = tmp[2];
                    ++vId;
                }
            }
            auto d2 = [&](u32 u, u32 v) -> f64 {
                const f64 dx = outPos[3u * u] - outPos[3u * v];
                const f64 dy = outPos[3u * u + 1u] - outPos[3u * v + 1u];
                const f64 dz = outPos[3u * u + 2u] - outPos[3u * v + 2u];
                return dx * dx + dy * dy + dz * dz;
            };
            for (u32 j = 0; j + 1 < iyC; ++j) {
                for (u32 i = 0; i + 1 < ixC; ++i) {
                    const u32 a = B + j * ixC + i, b = a + 1u, c = b + ixC, d = a + ixC;
                    if (d2(a, c) <= d2(b, d)) { emit(a, b, c); emit(a, c, d); }
                    else { emit(a, b, d); emit(b, c, d); }
                }
            }
            std::vector<u32> inB(ixC), inR(iyC), inT(ixC), inL(iyC);
            std::vector<f64> tInB(ixC), tInR(iyC), tInT(ixC), tInL(iyC);
            for (u32 i = 0; i < ixC; ++i) {
                inB[i] = B + i; tInB[i] = outUv[2u * inB[i]];
                inT[i] = B + (iyC - 1u) * ixC + (ixC - 1u - i); tInT[i] = 1.0 - outUv[2u * inT[i]];
            }
            for (u32 j = 0; j < iyC; ++j) {
                inR[j] = B + j * ixC + ixC - 1u; tInR[j] = outUv[2u * inR[j] + 1u];
                inL[j] = B + (iyC - 1u - j) * ixC; tInL[j] = 1.0 - outUv[2u * inL[j] + 1u];
            }
            std::vector<f64> sT0(sides[0].size()), sT1(sides[1].size()), sT2(sides[2].size()), sT3(sides[3].size());
            for (size_t i = 0; i < sides[0].size(); ++i) sT0[i] = sides[0][i].t;
            for (size_t i = 0; i < sides[1].size(); ++i) sT1[i] = sides[1][i].t;
            for (size_t i = 0; i < sides[2].size(); ++i) sT2[i] = sides[2][i].t;
            for (size_t i = 0; i < sides[3].size(); ++i) sT3[i] = sides[3][i].t;
            stitchStripParam(ids[0].data(), ids[0].size(), sT0.data(), inB.data(), inB.size(), tInB.data(), emit);
            stitchStripParam(ids[1].data(), ids[1].size(), sT1.data(), inR.data(), inR.size(), tInR.data(), emit);
            stitchStripParam(ids[2].data(), ids[2].size(), sT2.data(), inT.data(), inT.size(), tInT.data(), emit);
            stitchStripParam(ids[3].data(), ids[3].size(), sT3.data(), inL.data(), inL.size(), tInL.data(), emit);
            optimizeInteriorFlips(outPos.data(), outUv.data(), outIndices, B, 4);
            method = "coons-grid";
        }
    } else if (f == 3u) {
        const auto& sides = kernel.arcMaps;
        constexpr int P = 5;
        std::array<std::array<Vec3d, P + 1>, P + 1> grid{};
        for (int j = 0; j <= P; ++j) {
            for (int i = 0; i <= P - j; ++i) {
                kernel.evaluateInto(static_cast<f64>(i) / P, static_cast<f64>(j) / P, tmp);
                grid[j][i] = {tmp[0], tmp[1], tmp[2]};
            }
        }
        std::array<f64, 3> turnSide{0.0, 0.0, 0.0};
        for (int j = 0; j <= P; ++j) {
            f64 s = 0.0;
            for (int i = 1; i < P - j; ++i) {
                const auto &a = grid[j][i - 1], &b = grid[j][i], &c = grid[j][i + 1];
                s += vecAngle(b.x - a.x, b.y - a.y, b.z - a.z, c.x - b.x, c.y - b.y, c.z - b.z);
            }
            turnSide[0] = std::max(turnSide[0], s);
        }
        for (int d = 2; d <= P; ++d) {
            f64 s = 0.0;
            for (int j = 1; j < d; ++j) {
                const int i = d - j;
                const auto &a = grid[j - 1][i + 1], &b = grid[j][i], &c = grid[j + 1][i - 1];
                s += vecAngle(b.x - a.x, b.y - a.y, b.z - a.z, c.x - b.x, c.y - b.y, c.z - b.z);
            }
            turnSide[1] = std::max(turnSide[1], s);
        }
        for (int i = 0; i <= P; ++i) {
            f64 s = 0.0;
            for (int j = 1; j < P - i; ++j) {
                const auto &a = grid[j - 1][i], &b = grid[j][i], &c = grid[j + 1][i];
                s += vecAngle(b.x - a.x, b.y - a.y, b.z - a.z, c.x - b.x, c.y - b.y, c.z - b.z);
            }
            turnSide[2] = std::max(turnSide[2], s);
        }
        std::array<u32, 3> Mside{};
        for (int i = 0; i < 3; ++i) {
            Mside[i] = static_cast<u32>(std::max(1.0, std::ceil(turnSide[i] * 1.15 / thetaMax)));
        }
        const u32 M = std::max({Mside[0], Mside[1], Mside[2]});
        const bool matched = (counts[0] == counts[1] && counts[1] == counts[2]);
        auto emit = [&](u32 a, u32 b, u32 c) { outIndices.push_back(a); outIndices.push_back(b); outIndices.push_back(c); };

        u32 bestApex = 0u;
        f64 bestScore = -1e18;
        for (u32 a = 0; a < 3u; ++a) {
            const u32 b = (a + 1u) % 3u, c = (a + 2u) % 3u;
            const u32 cR = counts[a], cBase = counts[b], cL = counts[c];
            const f64 tR1 = sides[a].size() > 1 ? sides[a][1].t : 1.0;
            const f64 tL1 = 1.0 - (cL >= 1u && cL - 1u < sides[c].size() ? sides[c][cL - 1u].t : 0.0);
            const f64 cluster = std::min(200.0, 1.0 / std::max(0.01, std::min(tR1, tL1)));
            const f64 sc = (cR == cL ? 1000.0 : 0.0) + 10.0 * static_cast<f64>(static_cast<i64>(cR) + cL - cBase) + cluster;
            if (sc > bestScore) { bestScore = sc; bestApex = a; }
        }
        const u32 axA = bestApex, axB = (axA + 1u) % 3u, axC = (axA + 2u) % 3u;
        std::vector<f64> tR(sides[axA].size()), tL(sides[axC].size()), tBase(sides[axB].size());
        for (size_t i = 0; i < sides[axA].size(); ++i) tR[i] = sides[axA][i].t;
        for (size_t i = 0; i < sides[axC].size(); ++i) tL[i] = 1.0 - sides[axC][sides[axC].size() - 1 - i].t;
        for (size_t i = 0; i < sides[axB].size(); ++i) tBase[i] = sides[axB][i].t;

        std::vector<f64> tRSub(tR.begin() + 1, tR.end());
        std::vector<f64> tLSub(tL.begin() + 1, tL.end());
        const auto subPairs = pairRails(tRSub, tLSub);
        std::vector<RailPair> polarPairs;
        polarPairs.reserve(subPairs.size() + 1u);
        polarPairs.push_back({0, 0});
        for (const auto& p : subPairs) polarPairs.push_back({p.iA + 1u, p.iB + 1u});
        const size_t Nrows = polarPairs.size() - 1u;
        const u32 cBase = counts[axB];
        const bool usePolar = Nrows >= std::max(Mside[axA], Mside[axC]) && static_cast<i64>(cBase) >= static_cast<i64>(Mside[axB]) - 1;
        const u32 onesCount = (counts[0] == 1u ? 1u : 0u) + (counts[1] == 1u ? 1u : 0u) + (counts[2] == 1u ? 1u : 0u);

        if (matched && counts[0] == 1u && M == 1u) {
            if (!prepareMesh(0, 0, false)) return false;
            emit(ids[0][0], ids[1][0], ids[2][0]);
            method = "tri-single";
        } else if (M <= 1u && onesCount == 2u) {
            const u32 curved = counts[0] > 1u ? 0u : (counts[1] > 1u ? 1u : 2u);
            const u32 oppV = ids[(curved + 2u) % 3u][0];
            if (!prepareMesh(0, 0, false)) return false;
            for (size_t i = 0; i + 1 < ids[curved].size(); ++i) emit(ids[curved][i], ids[curved][i + 1], oppV);
            method = "tri-fan";
        } else if (usePolar) {
            const auto& rightIds = ids[axA];
            std::vector<u32> leftIds(ids[axC].rbegin(), ids[axC].rend());
            const auto& baseIds = ids[axB];
            auto rFracAt = [&](size_t k) -> f64 {
                const auto& pr = polarPairs[k];
                return std::max(static_cast<f64>(k) / static_cast<f64>(Nrows), 0.5 * (tR[pr.iA] + tL[pr.iB]));
            };
            const auto segments = [&](size_t k) {
                return std::clamp(static_cast<u32>(jsRoundPos(rFracAt(k) * cBase)), 1u, cBase);
            };
            if (!prepareRows(Nrows, segments)) return false;
            struct Row { std::vector<u32> ids; std::vector<f64> ts; size_t iR, iL; };
            std::vector<Row> rows;
            rows.reserve(Nrows + 1u);
            for (size_t k = 0; k <= Nrows; ++k) {
                if (k == 0) rows.push_back({{rightIds[0]}, {0.5}, 0, 0});
                else if (k == Nrows) rows.push_back({baseIds, tBase, counts[axA], counts[axC]});
                else {
                    const size_t iR = polarPairs[k].iA, iL = polarPairs[k].iB;
                    const u32 idR = rightIds[iR], idL = leftIds[iL];
                    const f64 uR = outUv[2u * idR], vR = outUv[2u * idR + 1u];
                    const f64 uL = outUv[2u * idL], vL = outUv[2u * idL + 1u];
                    const u32 mk = segments(k);
                    std::vector<u32> rIds; std::vector<f64> rTs;
                    rIds.reserve(mk + 1u); rTs.reserve(mk + 1u);
                    rIds.push_back(idR); rTs.push_back(0.0);
                    for (u32 j = 1; j < mk; ++j) {
                        const f64 s = static_cast<f64>(j) / static_cast<f64>(mk);
                        const f64 u = uR + (uL - uR) * s, v = vR + (vL - vR) * s;
                        const u32 id = static_cast<u32>(outUv.size() / 2u);
                        outUv.push_back(u); outUv.push_back(v);
                        kernel.evaluateInto(u, v, tmp);
                        outPos.push_back(tmp[0]); outPos.push_back(tmp[1]); outPos.push_back(tmp[2]);
                        rIds.push_back(id); rTs.push_back(s);
                    }
                    rIds.push_back(idL); rTs.push_back(1.0);
                    rows.push_back({std::move(rIds), std::move(rTs), iR, iL});
                }
            }
            for (size_t k = 0; k < Nrows; ++k) {
                const auto& R0 = rows[k];
                const auto& R1 = rows[k + 1];
                if (k == 0) {
                    const u32 apex = R0.ids[0];
                    for (size_t j = 0; j + 1 < R1.ids.size(); ++j) emit(apex, R1.ids[j], R1.ids[j + 1]);
                } else {
                    const bool shR = (R0.iR == R1.iR), shL = (R0.iL == R1.iL);
                    const size_t a0 = shR ? 1 : 0, a1 = shL ? (R0.ids.size() - 1) : R0.ids.size();
                    const size_t b0 = shR ? 1 : 0, b1 = shL ? (R1.ids.size() - 1) : R1.ids.size();
                    if (shR) emit(R0.ids[0], R1.ids[1], R0.ids[1]);
                    stitchStripParam(R1.ids.data() + b0, b1 - b0, R1.ts.data() + b0,
                                     R0.ids.data() + a0, a1 - a0, R0.ts.data() + a0, emit);
                    if (shL) emit(R1.ids[b1 - 1], R1.ids[b1], R0.ids[a1 - 1]);
                }
            }
            optimizeInteriorFlips(outPos.data(), outUv.data(), outIndices, B, 4);
            method = matched ? "tri-matched-lattice" : "tri-polar-lattice";
        } else {
            const u32 K = static_cast<u32>(std::max<i32>({2, static_cast<i32>(M), jsRoundPos(static_cast<f64>(counts[0] + counts[1] + counts[2]) / 3.0)}));
            if (!prepareMesh(K == 2u ? 1u : u64(K - 2u) * (K - 1u) / 2u, K)) return false;
            if (K == 2u) {
                const u32 V = B + 1u;
                outUv.resize(2u * V); outPos.resize(3u * V);
                outUv[2u * B] = 1.0 / 3.0; outUv[2u * B + 1u] = 1.0 / 3.0;
                kernel.evaluateInto(1.0 / 3.0, 1.0 / 3.0, tmp);
                outPos[3u * B] = tmp[0]; outPos[3u * B + 1u] = tmp[1]; outPos[3u * B + 2u] = tmp[2];
                const u32 cId = B;
                const f64 cT = 0.5;
                for (u32 k = 0; k < 3u; ++k) {
                    std::vector<f64> sTk(sides[k].size());
                    for (size_t i = 0; i < sides[k].size(); ++i) sTk[i] = sides[k][i].t;
                    stitchStripParam(ids[k].data(), ids[k].size(), sTk.data(), &cId, 1u, &cT, emit);
                }
                optimizeInteriorFlips(outPos.data(), outUv.data(), outIndices, B, 4);
                method = "tri-lattice-stitch";
            } else {
                const u32 L = K - 3u;
                const u32 V = B + ((L + 1u) * (L + 2u)) / 2u;
                outUv.resize(2u * V); outPos.resize(3u * V);
                std::vector<std::vector<u32>> rows(L + 1u);
                u32 vId = B;
                for (u32 j = 0; j <= L; ++j) {
                    rows[j].resize(L - j + 1u);
                    for (u32 i = 0; i <= L - j; ++i) {
                        const f64 u = static_cast<f64>(i + 1u) / static_cast<f64>(K);
                        const f64 v = static_cast<f64>(j + 1u) / static_cast<f64>(K);
                        outUv[2u * vId] = u; outUv[2u * vId + 1u] = v;
                        kernel.evaluateInto(u, v, tmp);
                        outPos[3u * vId] = tmp[0]; outPos[3u * vId + 1u] = tmp[1]; outPos[3u * vId + 2u] = tmp[2];
                        rows[j][i] = vId++;
                    }
                }
                for (u32 j = 0; j < L; ++j) {
                    for (u32 i = 0; i < L - j; ++i) {
                        emit(rows[j][i], rows[j][i + 1], rows[j + 1][i]);
                        if (i + 1u < L - j) emit(rows[j][i + 1], rows[j + 1][i + 1], rows[j + 1][i]);
                    }
                }
                std::vector<f64> tIn(L + 1u);
                if (L == 0u) tIn[0] = 0.5;
                else for (u32 i = 0; i <= L; ++i) tIn[i] = static_cast<f64>(i + 1u) / static_cast<f64>(K - 1u);
                std::vector<u32> in0 = rows[0];
                std::vector<u32> in1(L + 1u), in2(L + 1u);
                for (u32 j = 0; j <= L; ++j) {
                    in1[j] = rows[j][L - j];
                    in2[j] = rows[L - j][0];
                }
                const std::array<const std::vector<u32>*, 3> ins{&in0, &in1, &in2};
                for (u32 k = 0; k < 3u; ++k) {
                    std::vector<f64> sTk(sides[k].size());
                    for (size_t i = 0; i < sides[k].size(); ++i) sTk[i] = sides[k][i].t;
                    stitchStripParam(ids[k].data(), ids[k].size(), sTk.data(), ins[k]->data(), ins[k]->size(), tIn.data(), emit);
                }
                optimizeInteriorFlips(outPos.data(), outUv.data(), outIndices, B, 4);
                method = "tri-lattice-stitch";
            }
        }
    } else if (f == 2u) {
        const auto& sides = kernel.arcMaps;
        if (!(area > 0.0) || (counts[0] < 2u && counts[1] < 2u)) {
            if (outError) *outError = "SurfaceBuilder: digon boundary approximation needs an interior sample on at least one side";
            return false;
        }
        constexpr int Pu = 5, Pv = 5;
        std::array<std::array<Vec3d, Pu + 1>, Pv + 1> G{};
        for (int j = 0; j <= Pv; ++j) {
            for (int i = 0; i <= Pu; ++i) {
                kernel.evaluateInto(static_cast<f64>(i) / Pu, static_cast<f64>(j) / Pv, tmp);
                G[j][i] = {tmp[0], tmp[1], tmp[2]};
            }
        }
        f64 sumTU = 0.0, sumTV = 0.0;
        for (int j = 0; j <= Pv; ++j) {
            f64 s = 0.0;
            for (int i = 1; i < Pu; ++i) {
                const auto &a = G[j][i - 1], &b = G[j][i], &c = G[j][i + 1];
                s += vecAngle(b.x - a.x, b.y - a.y, b.z - a.z, c.x - b.x, c.y - b.y, c.z - b.z);
            }
            sumTU = std::max(sumTU, s);
        }
        for (int i = 1; i < Pu; ++i) {
            f64 s = 0.0;
            for (int j = 1; j < Pv; ++j) {
                const auto &a = G[j - 1][i], &b = G[j][i], &c = G[j + 1][i];
                s += vecAngle(b.x - a.x, b.y - a.y, b.z - a.z, c.x - b.x, c.y - b.y, c.z - b.z);
            }
            sumTV = std::max(sumTV, s);
        }
        const u32 Mv = static_cast<u32>(std::max(1.0, std::ceil(sumTV * 1.15 / thetaMax)));
        const u32 nu = static_cast<u32>(std::max<i32>({2, static_cast<i32>(std::ceil(sumTU * 1.15 / thetaMax)), jsRoundPos(0.5 * (counts[0] + counts[1]))}));
        if (!prepareMesh(u64(Mv - 1u) * (nu - 1u), u64(Mv) + 1)) return false;
        std::vector<f64> t0(sides[0].size()), t1(sides[1].size());
        for (size_t i = 0; i < sides[0].size(); ++i) t0[i] = sides[0][i].t;
        for (size_t i = 0; i < sides[1].size(); ++i) t1[i] = 1.0 - sides[1][sides[1].size() - 1 - i].t;
        std::vector<u32> rev1(ids[1].rbegin(), ids[1].rend());

        auto emit = [&](u32 a, u32 b, u32 c) { outIndices.push_back(a); outIndices.push_back(b); outIndices.push_back(c); };
        struct Row { std::vector<u32> vIds; std::vector<f64> uParams; };
        std::vector<Row> rows;
        rows.push_back({ids[0], t0});
        if (Mv >= 2u) {
            for (u32 j = 1; j < Mv; ++j) {
                const f64 v = static_cast<f64>(j) / static_cast<f64>(Mv);
                std::vector<u32> vIds; std::vector<f64> uParams;
                vIds.reserve(nu + 1u); uParams.reserve(nu + 1u);
                vIds.push_back(ids[0][0]); uParams.push_back(0.0);
                for (u32 i = 1; i < nu; ++i) {
                    const f64 frac = static_cast<f64>(i) / static_cast<f64>(nu);
                    const f64 u = sampleMonotone(t0, frac) * (1.0 - v) + sampleMonotone(t1, frac) * v;
                    const u32 id = static_cast<u32>(outUv.size() / 2u);
                    outUv.push_back(u); outUv.push_back((2.0 * v - 1.0) * u * (1.0 - u));
                    kernel.evaluateInto(u, v, tmp);
                    outPos.push_back(tmp[0]); outPos.push_back(tmp[1]); outPos.push_back(tmp[2]);
                    vIds.push_back(id); uParams.push_back(u);
                }
                vIds.push_back(ids[0][counts[0]]); uParams.push_back(1.0);
                rows.push_back({std::move(vIds), std::move(uParams)});
            }
        }
        rows.push_back({rev1, t1});
        for (size_t r = 0; r + 1 < rows.size(); ++r) {
            const auto& A = rows[r];
            const auto& B2 = rows[r + 1];
            if (A.vIds.size() == 2 && B2.vIds.size() > 2) {
                const u32 v0 = A.vIds[0], v1 = A.vIds[1];
                for (size_t j = B2.vIds.size() - 2; j >= 1; --j) {
                    emit(v0, j == B2.vIds.size() - 2 ? v1 : B2.vIds[j + 1], B2.vIds[j]);
                }
            } else if (B2.vIds.size() == 2 && A.vIds.size() > 2) {
                const u32 v1 = B2.vIds[1];
                for (size_t i = 0; i + 2 < A.vIds.size(); ++i) emit(A.vIds[i], A.vIds[i + 1], v1);
            } else {
                emit(A.vIds[0], A.vIds[1], B2.vIds[1]);
                stitchStripParam(A.vIds.data() + 1, A.vIds.size() - 2, A.uParams.data() + 1,
                                 B2.vIds.data() + 1, B2.vIds.size() - 2, B2.uParams.data() + 1, emit);
                emit(A.vIds[A.vIds.size() - 2], A.vIds.back(), B2.vIds[B2.vIds.size() - 2]);
            }
        }
        optimizeInteriorFlips(outPos.data(), outUv.data(), outIndices, B, 4);
        method = Mv >= 2u ? "digon-grid" : "digon-strip";
    } else if (f == 5u) {
        const auto& sides = kernel.arcMaps;
        const Vec3d ctr = kernel.evaluate(0.0, 0.0);
        f64 maxRad = 0.0;
        for (u32 s = 0; s < 5u; ++s) {
            const auto& A = dom[s];
            const auto& Bp = dom[(s + 1u) % 5u];
            const Vec2d targets[2] = {{0.5 * (A.x + Bp.x), 0.5 * (A.y + Bp.y)}, {A.x, A.y}};
            for (const auto& tg : targets) {
                Vec3d pts[5];
                pts[0] = ctr;
                for (int r = 1; r <= 4; ++r) {
                    pts[r] = kernel.evaluate(tg.x * r / 4.0, tg.y * r / 4.0);
                }
                f64 tSum = 0.0;
                for (int r = 1; r < 4; ++r) {
                    tSum += vecAngle(pts[r].x - pts[r - 1].x, pts[r].y - pts[r - 1].y, pts[r].z - pts[r - 1].z,
                                     pts[r + 1].x - pts[r].x, pts[r + 1].y - pts[r].y, pts[r + 1].z - pts[r].z);
                }
                maxRad = std::max(maxRad, tSum);
            }
        }
        const f64 avgS = static_cast<f64>(counts[0] + counts[1] + counts[2] + counts[3] + counts[4]) / 5.0;
        const u32 R = static_cast<u32>(std::max<i32>({1, static_cast<i32>(std::ceil(maxRad * 1.15 / thetaMax)), jsRoundPos(avgS * 0.75)}));
        const u64 inside = 1 + 5ull * (R - 1u) * R / 2u;
        if (!prepareMesh(inside, R)) return false;
        const u32 V = B + static_cast<u32>(inside);
        outUv.resize(2u * V); outPos.resize(3u * V);
        outUv[2u * B] = 0.0; outUv[2u * B + 1u] = 0.0;
        outPos[3u * B] = ctr.x; outPos[3u * B + 1u] = ctr.y; outPos[3u * B + 2u] = ctr.z;
        std::vector<std::vector<u32>> rings;
        rings.push_back({B});
        u32 vId = B + 1u;
        for (u32 r = 1; r < R; ++r) {
            const f64 frac = static_cast<f64>(r) / static_cast<f64>(R);
            std::vector<u32> ring;
            ring.reserve(5u * r);
            for (u32 s = 0; s < 5u; ++s) {
                const auto& A = dom[s];
                const auto& Bp = dom[(s + 1u) % 5u];
                for (u32 i = 0; i < r; ++i) {
                    const f64 tt = static_cast<f64>(i) / static_cast<f64>(r);
                    const f64 u = frac * (A.x + (Bp.x - A.x) * tt);
                    const f64 v = frac * (A.y + (Bp.y - A.y) * tt);
                    outUv[2u * vId] = u; outUv[2u * vId + 1u] = v;
                    kernel.evaluateInto(u, v, tmp);
                    outPos[3u * vId] = tmp[0]; outPos[3u * vId + 1u] = tmp[1]; outPos[3u * vId + 2u] = tmp[2];
                    ring.push_back(vId++);
                }
            }
            rings.push_back(std::move(ring));
        }
        auto emit = [&](u32 a, u32 b, u32 c) { outIndices.push_back(a); outIndices.push_back(b); outIndices.push_back(c); };
        if (R == 1u) {
            const u32 cId = B;
            const f64 cT = 0.5;
            for (u32 k = 0; k < 5u; ++k) {
                std::vector<f64> sTk(sides[k].size());
                for (size_t i = 0; i < sides[k].size(); ++i) sTk[i] = sides[k][i].t;
                stitchStripParam(ids[k].data(), ids[k].size(), sTk.data(), &cId, 1u, &cT, emit);
            }
        } else {
            const auto& r1 = rings[1];
            for (u32 s = 0; s < 5u; ++s) emit(B, r1[s], r1[(s + 1u) % 5u]);
            for (u32 r = 1; r + 1 < R; ++r) {
                const auto& inn = rings[r];
                const auto& outR = rings[r + 1];
                for (u32 s = 0; s < 5u; ++s) {
                    const size_t iS = static_cast<size_t>(s) * r;
                    const size_t oS = static_cast<size_t>(s) * (r + 1u);
                    std::vector<u32> inSeg(r + 1u), outSeg(r + 2u);
                    for (u32 i = 0; i <= r; ++i) inSeg[i] = inn[(iS + i) % inn.size()];
                    for (u32 i = 0; i <= r + 1u; ++i) outSeg[i] = outR[(oS + i) % outR.size()];
                    for (u32 i = 0; i < r; ++i) {
                        emit(outSeg[i], outSeg[i + 1], inSeg[i]);
                        emit(outSeg[i + 1], inSeg[i + 1], inSeg[i]);
                    }
                    emit(outSeg[r], outSeg[r + 1], inSeg[r]);
                }
            }
            const auto& last = rings[R - 1u];
            const u32 seg = R - 1u;
            std::vector<f64> tIn(seg + 1u);
            for (u32 i = 0; i <= seg; ++i) tIn[i] = static_cast<f64>(i) / static_cast<f64>(seg);
            for (u32 s = 0; s < 5u; ++s) {
                std::vector<u32> inSeg(seg + 1u);
                for (u32 i = 0; i <= seg; ++i) inSeg[i] = last[(static_cast<size_t>(s) * seg + i) % last.size()];
                std::vector<f64> sTs(sides[s].size());
                for (size_t i = 0; i < sides[s].size(); ++i) sTs[i] = sides[s][i].t;
                stitchStripParam(ids[s].data(), ids[s].size(), sTs.data(), inSeg.data(), inSeg.size(), tIn.data(), emit);
            }
        }
        optimizeInteriorFlips(outPos.data(), outUv.data(), outIndices, B, 4);
        method = "pent-lattice";
    }

    static constexpr const char* kAlgoNames[6] = {
        "", "", "digon-rmf-hybrid", "triangle-rmf-hybrid", "quad-rmf-hybrid", "pentagon-rmf-hybrid"
    };
    out.positions = std::move(outPos);
    out.uv = std::move(outUv);
    out.indices = std::move(outIndices);
    out.boundaryCount = B;
    out.algorithm = kAlgoNames[f];
    out.method = std::move(method);
    out.parameterization = (f == 2u) ? "digon-arc-length-lens" : ((f == 4u) ? "bezier" : "polyline-arc-length");
    return true;
}

// =============================================================================
// classifySurfaceCell
// =============================================================================

bool classifySurfaceCell(const SplineCageData& cage,
                         const cage_resolver::ResolvedCell& fill,
                         ClassifiedQuad& out) {
    out = {};
    if (fill.loops.size() != 1u || fill.loops[0].size() != 4u) return false;
    auto& edges = out.edges;
    for (size_t i = 0; i < 4; ++i) {
        const auto& r = fill.loops[0][i];
        std::array<Vec3d, 4> cp{};
        if (!segmentControlPoints(cage, r.edge, cp)) { out = {}; return false; }
        if (r.reversed) {
            edges[i] = {cp[3], cp[2], cp[1], cp[0]};
        } else {
            edges[i] = cp;
        }
    }

    if (classifyQuad(out, fill.planar)) return true;
    out = {};
    return false;
}

bool classifyQuad(ClassifiedQuad& out, bool planar, f64 (*norm)(Vec3d)) {
    const auto length = [norm](Vec3d p) { return norm ? norm(p) : vlen(p); };
    const auto& edges = out.edges;
    if (planar) {
        std::array<Vec3d, 4> dirs{};
        for (size_t i = 0; i < 4; ++i) {
            dirs[i] = vsub(edges[i][3], edges[i][0]);
            const f64 thresh = std::max(1e-30, vdot(dirs[i], dirs[i])) * 1e-10;
            for (const auto& p : edges[i]) {
                if (length(vcross(vsub(p, edges[i][0]), dirs[i])) > thresh) return false;
            }
        }
        std::array<Vec3d, 4> turns{};
        bool hasNormal = false;
        Vec3d normal{};
        for (size_t i = 0; i < 4; ++i) {
            turns[i] = vcross(dirs[i], dirs[(i + 1) % 4]);
            if (!hasNormal && length(turns[i]) > 1e-16) { normal = turns[i]; hasNormal = true; }
        }
        if (!hasNormal) return false;
        for (size_t i = 0; i < 4; ++i) {
            if (vdot(turns[i], normal) <= 0.0) return false;
        }
        bool allStraight = true;
        for (size_t i = 0; i < 4; ++i) {
            if (!spline_sampling::isStraightCubic(edges[i][0], edges[i][3],
                                                  vsub(edges[i][1], edges[i][0]),
                                                  vsub(edges[i][2], edges[i][3]))) {
                allStraight = false;
                break;
            }
        }
        if (allStraight) {
            out.mode = 1u;
            out.base = 0u;
            out.hasW = true;
            out.w = {0.0, 0.0, 1.0, 1.0};
            out.flat = true;
            return true;
        }
    }

    const auto edge = [&](size_t i) -> const auto& { return edges[i]; };
    if (translatedPair(edge, length)) {
        if (!planar) {
            bool ok = false;
            for (size_t i = 0; i < 2; ++i) {
                const auto& line = edges[i];
                const Vec3d axis = vsub(line[3], line[0]);
                const f64 l2 = vdot(axis, axis);
                if (l2 < 1e-24) continue;
                const f64 sl2 = std::sqrt(l2);
                bool col = true;
                for (const auto& p : line) {
                    const Vec3d d = vsub(p, line[0]);
                    const Vec3d proj = vmul(axis, vdot(d, axis) / l2);
                    if (length(vsub(d, proj)) > sl2 * 1e-11) { col = false; break; }
                }
                if (!col) continue;
                const auto& curve = edges[1 - i];
                const f64 scale = std::max({length(vsub(curve[3], curve[0])), sl2, 1.0});
                bool orth = true;
                for (const auto& p : curve) {
                    if (std::abs(vdot(vsub(p, curve[0]), axis)) > scale * sl2 * 1e-11) {
                        orth = false;
                        break;
                    }
                }
                if (orth) { ok = true; break; }
            }
            if (!ok) return false;
        }
        out.mode = 0u;
        out.base = 0u;
        out.hasW = false;
        out.flat = false;
        return true;
    }

    if (!planar) return false;

    if (!ruledPair(edge, length, out.base, out.w)) return false;
    out.mode = 1u;
    out.hasW = true;
    out.flat = false;
    return true;
}

// =============================================================================
// buildSplineCell & buildSplineSurfaceFull
// =============================================================================

bool buildSplineCell(const SplineCageData& cage,
                     const cage_resolver::ResolvedCell& fill,
                     const BuildSplineCellOptions& options,
                     BuiltSplineCell& out,
                     std::string* outError) {
    out = {};
    if (fill.loops.empty()) {
        if (outError) *outError = "SurfaceBuilder: a cell requires closed boundary loops";
        return false;
    }
    for (const auto& lp : fill.loops) {
        if (lp.size() < 2u) {
            if (outError) *outError = "SurfaceBuilder: a cell requires closed boundary loops";
            return false;
        }
    }

    const i32 defaultAngle = std::max(1, std::min(180, options.angle > 0 ? options.angle : 10));
    struct MergedSide {
        std::array<Vec3d, 4> cp{};
        bool combined = false;
        std::vector<EdgeSamplePoint> samples;
        std::vector<u32> keys;
    };

    // Only a single contour can feed the spatial patch evaluator. Planar
    // contours share the position and ID lists used by triangulation.
    const bool needSides = fill.loops.size() == 1u &&
        (!fill.planar || supportedSideCount(fill.loops.front().size()));
    std::vector<MergedSide> merged;
    if (needSides) merged.reserve(fill.loops.front().size());
    std::vector<std::vector<Vec3d>> lpPos(fill.loops.size());
    std::vector<std::vector<u32>> lpIds(fill.loops.size());
    std::unordered_map<std::string, u32> bMap;
    spline_sampling::AdaptiveBatch batch;
    std::vector<f64> scratch;
    std::vector<spline_sampling::AdaptiveBreak> knotScratch;
    const auto sampledKnots = [&](u32 edge, const std::array<Vec3d, 4>& cp) -> std::span<const spline_sampling::AdaptiveBreak> {
        const auto& seg = cage.segments[edge];
        const f64 angle = seg.approxAngle && std::isfinite(*seg.approxAngle) && *seg.approxAngle > 0.0
            ? std::min(180., *seg.approxAngle) : static_cast<f64>(defaultAngle);
        const u32 divisions = options.refinement ? options.refinement->count(edge) : 0;
        if (!divisions) return spline_sampling::segmentKnots(cp.data(), seg.ha, seg.hb, angle, batch);
        if (u64(divisions) + 1 > ExpansionBudget::available() / (sizeof(EdgeSamplePoint) + sizeof(f64))) return {};
        const auto row = fast_patch::cadEdgeKnots(cp[0], cp[3], seg.ha, seg.hb, angle, divisions, scratch, batch);
        knotScratch.resize(row.size());
        for (size_t k = 0; k < row.size(); ++k) knotScratch[k] = {row[k], 0};
        return knotScratch;
    };
    size_t totalBoundary = 0u;
    for (size_t li = 0; li < fill.loops.size(); ++li) {
        auto& positions = lpPos[li];
        auto& ids = lpIds[li];
        for (const auto& ref : fill.loops[li]) {
            std::array<Vec3d, 4> cp{};
            if (!segmentControlPoints(cage, ref.edge, cp)) {
                if (outError) *outError = "Surface Builder: missing segment " + std::to_string(ref.edge);
                return false;
            }
            const auto& seg = cage.segments[ref.edge];
            const std::vector<EdgeSamplePoint>* authored = nullptr;
            if (options.edgeSamples) {
                const auto it = options.edgeSamples->find(ref.edge);
                if (it != options.edgeSamples->end() && it->second.size() >= 2u) authored = &it->second;
            }
            std::span<const spline_sampling::AdaptiveBreak> knots;
            if (!authored) knots = sampledKnots(ref.edge, cp);
            const size_t count = authored ? authored->size() : knots.size();
            if (count > UINT32_MAX || count < 2) {
                if (outError) *outError = "Surface Builder: invalid sample count for " + seg.id;
                return false;
            }
            const auto& vStartId = cage.vertices[ref.reversed ? seg.b : seg.a].id;
            const auto& vEndId = cage.vertices[ref.reversed ? seg.a : seg.b].id;
            MergedSide* side = needSides ? &merged.emplace_back() : nullptr;
            if (side) {
                side->cp = cp;
                if (ref.reversed) std::reverse(side->cp.begin(), side->cp.end());
                side->samples.reserve(count);
                side->keys.reserve(count);
            }
            for (size_t i = 0; i < count; ++i) {
                const size_t slot = ref.reversed ? count - i - 1 : i;
                EdgeSamplePoint pt;
                if (authored) pt = (*authored)[slot];
                else {
                    const auto& s = knots[slot];
                    pt = {s.t, spline_sampling::cubicPoint(cp.data(), s.t),
                          (s.flags & spline_sampling::kBreakFlagPrecisionLimited) != 0u};
                }
                if (ref.reversed) pt.t = 1.0 - pt.t;
                std::string key;
                if (i == 0) key = "v:" + vStartId;
                else if (i + 1 == count) key = "v:" + vEndId;
                else key = "s:" + seg.id + ":" + std::to_string(slot);
                const auto [it, added] = bMap.try_emplace(key, static_cast<u32>(out.positions.size() / 3u));
                const u32 vIdx = it->second;
                if (added) {
                    if (vIdx == UINT32_MAX) {
                        if (outError) *outError = "Surface Builder: boundary exceeds vertex index range";
                        return false;
                    }
                    out.boundary.emplace_back(std::move(key), vIdx);
                    out.positions.push_back(pt.p.x);
                    out.positions.push_back(pt.p.y);
                    out.positions.push_back(pt.p.z);
                }
                if (side) {
                    side->samples.push_back(pt);
                    side->keys.push_back(vIdx);
                }
                if (i || positions.empty()) {
                    positions.push_back(pt.p);
                    ids.push_back(vIdx);
                }
            }
        }
        if (positions.size() > 1 && vdist(positions.front(), positions.back()) < 1e-8) {
            positions.pop_back();
            ids.pop_back();
        }
        if (positions.size() < 3 || ids.size() > UINT32_MAX - totalBoundary) {
            if (outError) *outError = "Surface Builder: invalid cell boundary";
            return false;
        }
        totalBoundary += ids.size();
    }

    const u32 S = static_cast<u32>(out.positions.size() / 3u);

    // Fast path 1: planar 4-vertex flat quad -> two triangles
    ClassifiedQuad flatCheck{};
    if (fill.planar && lpIds.size() == 1u && lpIds[0].size() == 4u &&
        classifySurfaceCell(cage, fill, flatCheck) && flatCheck.flat) {
        const auto& ids = lpIds[0];
        out.indices = {ids[0], ids[1], ids[2], ids[0], ids[2], ids[3]};
        out.report.builder = "frame-planar";
        out.report.algorithm = "planar-two-triangles";
        out.report.sides = 4u;
        out.report.loops = 1u;
        out.report.holes = 0u;
        out.report.boundary = 4u;
        out.report.interior = 0u;
        out.report.triangles = 2u;
        return true;
    }

    // The planar sweep detects crossing boundaries while forming the mesh.
    if (fill.planar || lpPos.size() > 1u) {
        std::vector<u32> planarIndices;
        fast_patch::PlanarTriangulationStats pStats{};
        std::string planarErr;
        if (fast_patch::triangulatePlanarLoops3D(lpPos, lpIds, planarIndices, &planarErr, &pStats)) {
            out.indices = std::move(planarIndices);
            out.report.builder = "frame-planar";
            out.report.algorithm = "planar-even-odd";
            out.report.sides = fill.sides;
            out.report.loops = static_cast<u32>(lpPos.size());
            out.report.holes = static_cast<u32>(lpPos.size() - 1u);
            out.report.boundary = static_cast<u32>(totalBoundary);
            out.report.interior = 0u;
            out.report.triangles = static_cast<u32>(out.indices.size() / 3u);
            out.report.preservedCollinearSamples = pStats.preservedCollinearSamples;
            out.report.boundaryChordSplits = pStats.boundaryChordSplits;
            return true;
        }
        const auto& hit = pStats.contact;
        if (options.refinement && hit.chords.first != kInvalidU32) {
            const auto control = [&](u32 edge, auto& p) { segmentControlPoints(cage, edge, p); };
            const auto row = [&](u32 edge) {
                std::array<Vec3d, 4> cp;
                control(edge, cp);
                return sampledKnots(edge, cp);
            };
            if (options.refinement->request(hit, fill.loops, row, control)) return false;
        }
        if (!needSides || (options.refinement && fill.planar && hit.chords.first != kInvalidU32)) {
            if (outError) *outError = planarErr.empty() ? "SurfaceBuilder: invalid or intersecting planar contours" : planarErr;
            return false;
        }
    }

    // Nonplanar cell: merge collinear straight spans on outer loop.
    auto canMergeCollinear = [](const MergedSide& a, const MergedSide& b) -> bool {
        const Vec3d n = a.cp[0];
        const Vec3d r = b.cp[3];
        const Vec3d s = vsub(r, n);
        const f64 lenS = vlen(s);
        if (!(lenS > 0.0)) return false;
        if (!(vdot(vsub(a.cp[3], n), vsub(r, b.cp[0])) > 0.0)) return false;
        const f64 thresh = 1e-9 * lenS * lenS;
        for (const auto& pt : a.cp) if (vlen(vcross(vsub(pt, n), s)) > thresh) return false;
        for (const auto& pt : b.cp) if (vlen(vcross(vsub(pt, n), s)) > thresh) return false;
        return true;
    };

    bool didMerge = true;
    while (didMerge && merged.size() > 2u) {
        didMerge = false;
        for (size_t e = 0; e < merged.size(); ++e) {
            const size_t t = (e + 1u) % merged.size();
            if (!canMergeCollinear(merged[e], merged[t])) continue;
            const Vec3d c0 = merged[e].cp[0];
            const Vec3d u3 = merged[t].cp[3];
            const Vec3d fVec = vsub(u3, c0);
            MergedSide d;
            d.cp = {c0, vadd(c0, vmul(fVec, 1.0 / 3.0)), vadd(c0, vmul(fVec, 2.0 / 3.0)), u3};
            d.combined = true;
            d.samples.assign(merged[e].samples.begin(), merged[e].samples.end() - 1);
            d.samples.insert(d.samples.end(), merged[t].samples.begin(), merged[t].samples.end());
            d.keys.assign(merged[e].keys.begin(), merged[e].keys.end() - 1);
            d.keys.insert(d.keys.end(), merged[t].keys.begin(), merged[t].keys.end());
            if (t == 0u) {
                merged.pop_back();
                merged[0] = std::move(d);
            } else {
                merged[e] = std::move(d);
                merged.erase(merged.begin() + static_cast<ptrdiff_t>(t));
            }
            didMerge = true;
            break;
        }
    }

    for (auto& ms : merged) {
        if (ms.combined) {
            const Vec3d c0 = ms.cp[0];
            const Vec3d dVec = vsub(ms.cp[3], c0);
            const f64 d2 = vdot(dVec, dVec);
            for (auto& sp : ms.samples) {
                const f64 s = clampD(d2 != 0.0 ? vdot(vsub(sp.p, c0), dVec) / d2 : 0.0, 0.0, 1.0);
                sp.t = s;
            }
        }
    }

    const u32 q = static_cast<u32>(merged.size());
    if (!supportedSideCount(q)) {
        if (outError) *outError = "SurfaceBuilder: a nonplanar cell requires 2, 3, 4 or 5 curve sides";
        return false;
    }

    i32 cellAngle = defaultAngle;
    for (const auto& ref : fill.loops[0]) {
        const auto& seg = cage.segments[ref.edge];
        if (seg.approxAngle.has_value() && std::isfinite(*seg.approxAngle) && *seg.approxAngle > 0.0) {
            cellAngle = std::min(cellAngle, std::clamp(jsRoundPos(*seg.approxAngle), 1, 180));
        }
    }
    cellAngle = std::max(1, cellAngle);

    SurfaceCellBuildInput buildIn{};
    buildIn.angleMax = cellAngle;
    buildIn.edges.reserve(q);
    buildIn.samples.reserve(q);

    std::vector<u32> vertOrder;
    vertOrder.reserve(S);
    bool anyPrecLimited = false;
    for (u32 si = 0; si < q; ++si) {
        const auto& side = merged[si];
        if (side.keys.back() != merged[(si + 1u) % q].keys.front()) {
            if (outError) *outError = "SurfaceBuilder: conflicting keys at a shared corner";
            return false;
        }
        buildIn.edges.push_back({side.cp});
        buildIn.samples.emplace_back(side.samples);
        for (const auto& sample : side.samples) anyPrecLimited |= sample.precisionLimited;
        vertOrder.insert(vertOrder.end(), side.keys.begin(), side.keys.end() - 1);
    }
    // S counts unique keys; the only shared samples in a disk are its corners.
    if (vertOrder.size() != S) {
        if (outError) *outError = "SurfaceBuilder: one boundary key refers to multiple points within a cell";
        return false;
    }

    SurfaceCellBuildOutput built;
    if (!buildSurfaceCell(buildIn, built, outError)) return false;

    if (built.boundaryCount != vertOrder.size()) {
        if (outError) *outError = "SurfaceBuilder: boundary mapping mismatch";
        return false;
    }
    for (u32 t = 0; t < built.boundaryCount; ++t) {
        const u32 mv = vertOrder[t];
        if (built.positions[3u * t] != out.positions[3u * mv] ||
            built.positions[3u * t + 1u] != out.positions[3u * mv + 1u] ||
            built.positions[3u * t + 2u] != out.positions[3u * mv + 2u]) {
            if (outError) *outError = "SurfaceBuilder: canonical boundary changed";
            return false;
        }
    }

    const u32 totalV = static_cast<u32>(built.positions.size() / 3u);
    vertOrder.reserve(totalV);
    for (u32 t = built.boundaryCount; t < totalV; ++t) {
        const u32 nv = static_cast<u32>(out.positions.size() / 3u);
        vertOrder.push_back(nv);
        out.positions.push_back(built.positions[3u * t]);
        out.positions.push_back(built.positions[3u * t + 1u]);
        out.positions.push_back(built.positions[3u * t + 2u]);
    }
    out.indices.reserve(built.indices.size());
    for (u32 idx : built.indices) out.indices.push_back(vertOrder[idx]);

    out.report.builder = "surface-builder-r12";
    out.report.version = "2.0.0-rmf-hybrid";
    out.report.algorithm = built.algorithm;
    out.report.method = built.method;
    out.report.parameterization = built.parameterization;
    out.report.sides = q;
    out.report.loops = 1u;
    out.report.holes = 0u;
    out.report.boundary = built.boundaryCount;
    out.report.interior = static_cast<u32>(out.positions.size() / 3u) - S;
    out.report.triangles = static_cast<u32>(built.indices.size() / 3u);
    out.report.angleMax = cellAngle;
    out.report.probeBudget = 64;
    out.report.probes = 0u;
    out.report.boundaryPrecisionLimited = anyPrecLimited;
    out.report.underresolved = false;
    out.report.qualityGuaranteed = false;
    out.report.qualityStage = "built";
    return true;
}

bool buildSplineSurfaceFull(const SplineCageData& cage,
                            i32 angle,
                            const cage_resolver::ResolveResult* preResolved,
                            const std::unordered_map<u32, std::vector<EdgeSamplePoint>>* edgeSamples,
                            BuiltSplineSurface& out,
                            std::string* outError,
                            const surface_recognition::SurfaceCheck* preflight) {
    out = {};
    const i32 effAngle = std::max(1, std::min(180, angle > 0 ? angle : (std::isfinite(cage.approxAngle) && cage.approxAngle > 0.0 ? jsRoundPos(cage.approxAngle) : 10)));
    if (preResolved) {
        if (!preflight) out.cells = *preResolved;
    } else {
        cage_resolver::ResolveOptions rOpts{};
        if (!cage_resolver::resolveCage(cage, rOpts, out.cells, outError)) return false;
    }
    const auto& cells = preResolved ? *preResolved : out.cells;
    if (cells.fills.empty()) {
        const char* st = cells.status == cage_resolver::ResolveStatus::ClosedCandidate ? "closed-candidate"
            : (cells.status == cage_resolver::ResolveStatus::SurfaceOpen ? "surface-open" : "unresolved");
        if (outError) *outError = std::string("Surface Builder: cage cells unresolved (") + st + ")";
        return false;
    }

    std::vector<f64> pos64;
    std::vector<u32> idx;
    std::unordered_map<std::string, u32> globalKeyMap;
    if (!preflight) out.fillReports.reserve(cells.fills.size());

    BuildSplineCellOptions cellOpts{};
    cellOpts.angle = effAngle;
    cellOpts.edgeSamples = edgeSamples;
    fast_patch::CadRefinement refinement;
    if (!edgeSamples) cellOpts.refinement = &refinement;

    u32 totalLoops = 0u;
    for (size_t nextCell = 0; nextCell < cells.fills.size();) {
        const auto& fill = cells.fills[nextCell++];
        totalLoops += static_cast<u32>(fill.loops.size());
        BuiltSplineCell cell;
        if (!buildSplineCell(cage, fill, cellOpts, cell, outError)) {
            if (!refinement.pending) return false;
            // Old boundary keys include sample slots. Regenerate both users
            // of each refined edge before welding the surface.
            refinement.pending = false;
            pos64.clear();
            idx.clear();
            globalKeyMap.clear();
            out.fillReports.clear();
            totalLoops = 0;
            nextCell = 0;
            continue;
        }
        const u32 localV = static_cast<u32>(cell.positions.size() / 3u);
        std::vector<u32> remap(localV, 0u);
        std::vector<const std::string*> keyByLocal(localV, nullptr);
        for (const auto& [k, v] : cell.boundary) {
            if (v < localV) keyByLocal[v] = &k;
        }
        for (u32 v = 0; v < localV; ++v) {
            u32 gIdx = kInvalidU32;
            if (keyByLocal[v]) {
                auto it = globalKeyMap.find(*keyByLocal[v]);
                if (it != globalKeyMap.end()) gIdx = it->second;
            }
            if (gIdx == kInvalidU32) {
                gIdx = static_cast<u32>(pos64.size() / 3u);
                pos64.push_back(cell.positions[3u * v]);
                pos64.push_back(cell.positions[3u * v + 1u]);
                pos64.push_back(cell.positions[3u * v + 2u]);
                if (keyByLocal[v]) globalKeyMap.emplace(*keyByLocal[v], gIdx);
            }
            remap[v] = gIdx;
        }
        for (size_t i = 0; i + 2 < cell.indices.size(); i += 3) {
            idx.push_back(remap[cell.indices[i]]);
            idx.push_back(remap[cell.indices[i + 1]]);
            idx.push_back(remap[cell.indices[i + 2]]);
        }
        if (!preflight) out.fillReports.push_back(std::move(cell.report));
    }

    if (idx.empty()) {
        if (outError) *outError = "Surface Builder: no triangles generated";
        return false;
    }

    for (f64 v : pos64) {
        if (!std::isfinite(v) || !std::isfinite(static_cast<f32>(v))) {
            out = {};
            if (outError) *outError = "Surface Builder: vertex coordinates exceed Float32 range";
            return false;
        }
    }

    const bool closed = (cells.status == cage_resolver::ResolveStatus::ClosedCandidate);
    if (!orientSurface(pos64.data(), static_cast<u32>(pos64.size() / 3u),
                          idx.data(), static_cast<u32>(idx.size() / 3u),
                          closed, out.meshValidation, outError)) {
        return false;
    }

    out.triangles = static_cast<u32>(idx.size() / 3u);
    if (preflight) {
        if (preflight->accepts(cage, cells.diagnostics, pos64, idx)) return true;
        if (outError) *outError = "The reconstructed cage does not preserve the mesh topology";
        return false;
    }
    out.positions.resize(pos64.size());
    std::transform(pos64.begin(), pos64.end(), out.positions.begin(), [](f64 v) { return static_cast<f32>(v); });
    out.indices = std::move(idx);
    out.boundarySamples = static_cast<u32>(globalKeyMap.size());
    out.interiorVertices = static_cast<u32>(pos64.size() / 3u) - out.boundarySamples;
    out.loops = totalLoops;
    return true;
}

} // namespace frame::surface_builder
